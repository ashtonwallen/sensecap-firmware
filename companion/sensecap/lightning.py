"""Feeds the Lightning firmware (lightning.yaml): lightning around Portland, Maine, over the last hour.

Source: NOAA GOES-19 (GOES-East) Geostationary Lightning Mapper, Level 2 flashes (GLM-L2-LCFA), from the
NOAA Open Data Dissemination bucket on AWS (s3://noaa-goes19, public, no key). One ~250 KB netCDF file per
20 s (about 45 MB an hour), usually on the bucket 20-40 s after it ends. GLM sees total lightning (cloud and
ground) from orbit, at about 8 km, so each "strike" here is a GLM flash. Only good-quality flashes are kept.
Blitzortung was the first choice, but its operators don't allow third-party apps to read their servers
without permission, so it isn't used.

Flashes within 450 mi are kept for an hour (logs/lightning_cache.json, so restarts don't fetch it again);
the last one within 300 mi is remembered for the quiet screen (logs/lightning_last.json).

Lines sent to the `set_lightning` action (tab-separated):
  src      <GLM|NO DATA>  data_age_s
  spark    counts50  counts150  counts400       strikes per minute, 60 each, oldest first, comma-separated
  last     <time label>  <where>                 the last strike within 300 mi (may be days ago), or "-"
  nearest  id  <where>                           place name for the nearest recent strike
  s        id,x,y,age;id,x,y,age;...             x/y miles east/north of Portland, age seconds; newest first

Run: uv run python -m sensecap.lightning [--host sensecap-lightning.local] [--print] [--once] [--demo]
     [--preview out.png]
"""
import argparse
import asyncio
import io
import json
import logging
import math
import random
import re
import time
from datetime import datetime, timedelta, timezone

import h5py
import httpx
import numpy as np

from . import LOGS
from .common import Screen, setup_logging
from .wxmap import bearing_name, place, xy

log = logging.getLogger("sensecap.lightning")

UA = {"User-Agent": "sensecap-lightning/0.1"}
BUCKET = "https://noaa-goes19.s3.amazonaws.com"
PREFIX = "GLM-L2-LCFA"
KEEP_MI, QUIET_MI, WINDOW = 450, 300, 3600
MAX_SEND, MAX_CHARS = 900, 26000
POLL_EVERY = 20
CACHE = LOGS / "lightning_cache.json"
LAST = LOGS / "lightning_last.json"
RANGES = (50, 150, 400)


def start_of(key: str) -> float:
    """Scan start time from a GOES file name (..._sYYYYDDDHHMMSSt_...)."""
    m = re.search(r"_s(\d{4})(\d{3})(\d{2})(\d{2})(\d{2})(\d)_", key)
    y, doy, h, mi, s, tenth = map(int, m.groups())
    return (datetime(y, 1, 1, tzinfo=timezone.utc) + timedelta(days=doy - 1, hours=h, minutes=mi, seconds=s)).timestamp() + tenth / 10


def _scaled(v) -> np.ndarray:
    a = v[()]
    if v.attrs.get("_Unsigned", b"") in (b"true", "true"):
        a = a.astype(np.int64) & 0xFFFF
    sf, off = v.attrs.get("scale_factor"), v.attrs.get("add_offset")
    a = a.astype(np.float64)
    if sf is not None:
        a = a * float(np.ravel(sf)[0])
    if off is not None:
        a = a + float(np.ravel(off)[0])
    return a


def parse(blob: bytes) -> list[tuple[float, float, float]]:
    """(epoch, lat, lon) of each good-quality flash in one GLM file."""
    with h5py.File(io.BytesIO(blob), "r") as f:
        if f["flash_lat"].shape[0] == 0:
            return []
        start = f.attrs["time_coverage_start"]
        start = start.decode() if isinstance(start, bytes) else str(start)
        t0 = datetime.strptime(start[:19], "%Y-%m-%dT%H:%M:%S").replace(tzinfo=timezone.utc).timestamp()
        lat, lon = f["flash_lat"][()], f["flash_lon"][()]
        dt = _scaled(f["flash_time_offset_of_first_event"])
        q = f["flash_quality_flag"][()]
    return [(t0 + float(d), float(a), float(o)) for a, o, d, qq in zip(lat, lon, dt, q) if qq == 0]


class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.seen: set[str] = set()
        self.flashes: list[dict] = []          # {id, t, x, y}
        self.next_id = 1
        self.newest_end = 0.0
        self.last = None                        # {t, x, y}
        self.sem = asyncio.Semaphore(6)
        self.load()

    def load(self):
        try:
            d = json.loads(CACHE.read_text(encoding="utf-8"))
            cut = time.time() - WINDOW - 300
            self.flashes = [f for f in d["flashes"] if f["t"] >= cut]
            self.seen = {k for k in d["seen"] if start_of(k) >= cut}
            self.next_id = d.get("next_id", 1)
            self.newest_end = d.get("newest_end", 0.0)
        except (OSError, ValueError, KeyError):
            pass
        try:
            self.last = json.loads(LAST.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            self.last = None

    def save(self):
        LOGS.mkdir(exist_ok=True)
        CACHE.write_text(json.dumps({"flashes": self.flashes, "seen": sorted(self.seen), "next_id": self.next_id,
                                     "newest_end": self.newest_end}), encoding="utf-8")
        if self.last:
            LAST.write_text(json.dumps(self.last), encoding="utf-8")

    async def keys(self, hour: datetime) -> list[str]:
        prefix = f"{PREFIX}/{hour:%Y}/{hour.timetuple().tm_yday:03d}/{hour:%H}/"
        r = await self.http.get(f"{BUCKET}/", params={"list-type": "2", "prefix": prefix}, headers=UA, timeout=20)
        r.raise_for_status()
        return re.findall(r"<Key>([^<]+\.nc)</Key>", r.text)

    async def fetch(self, key: str) -> list[tuple[float, float, float]] | None:
        async with self.sem:
            try:
                r = await self.http.get(f"{BUCKET}/{key}", headers=UA, timeout=60)
                r.raise_for_status()
                return await asyncio.to_thread(parse, r.content)
            except Exception as exc:
                log.debug("GLM %s failed: %s", key, exc)
                return None

    async def poll(self) -> int:
        """Fetches new GLM files from the last hour. Returns how many flashes were added."""
        now = datetime.now(timezone.utc)
        keys = []
        for h in (now - timedelta(hours=1), now):
            try:
                keys += await self.keys(h.replace(minute=0, second=0, microsecond=0))
            except Exception as exc:
                log.info("GLM listing failed: %s", exc)
        cut = time.time() - WINDOW - 30
        new = sorted(k for k in keys if k not in self.seen and start_of(k) >= cut)
        results = await asyncio.gather(*(self.fetch(k) for k in new))
        added = 0
        for k, res in zip(new, results):
            if res is None:
                continue
            self.seen.add(k)
            self.newest_end = max(self.newest_end, start_of(k) + 20)
            for t, lat, lon in res:
                x, y = xy(lat, lon)
                d = math.hypot(x, y)
                if d > KEEP_MI:
                    continue
                self.flashes.append({"id": self.next_id, "t": round(t, 2), "x": round(x, 2), "y": round(y, 2)})
                self.next_id += 1
                added += 1
                if d <= QUIET_MI and (not self.last or t > self.last["t"]):
                    self.last = {"t": t, "x": x, "y": y}
        self.flashes = [f for f in self.flashes if f["t"] >= time.time() - WINDOW]
        self.flashes.sort(key=lambda f: f["t"])
        self.seen = {k for k in self.seen if start_of(k) >= cut - 600}
        if new:
            log.info("GLM: %d files, %d flashes within %d mi (%d held)", len(new), added, KEEP_MI, len(self.flashes))
            self.save()
        return added

    def ok(self) -> bool:
        return time.time() - self.newest_end < 240


class Demo:
    """A made-up storm for checking the screen: a cell 13 mi WSW drifting toward Portland, plus a far one."""

    def __init__(self):
        self.t0 = time.time()
        self.flashes = []
        self.next_id = 10_000_000
        now = time.time()
        for k in range(int(WINDOW / 6)):
            self.add(now - WINDOW + k * 6)

    def add(self, t):
        age = (time.time() - t) / 60
        cx, cy = -32 + 0.5 * (40 - age), -10 + 0.15 * (40 - age)    # ~30 mph toward ENE, 13 mi WSW now
        for _ in range(random.choice((0, 1, 1, 2))):
            self.flashes.append({"id": self.next_id, "t": t, "x": cx + random.gauss(0, 4), "y": cy + random.gauss(0, 3)})
            self.next_id += 1
        if random.random() < 0.6:
            self.flashes.append({"id": self.next_id, "t": t, "x": -180 + random.gauss(0, 12), "y": -120 + random.gauss(0, 9)})
            self.next_id += 1

    def tick(self):
        now = time.time()
        last = max((f["t"] for f in self.flashes), default=now - 6)
        while last + 6 <= now:
            last += 6
            self.add(last)
        self.flashes = [f for f in self.flashes if f["t"] >= now - WINDOW]


def tlabel(t: float, with_day: bool) -> str:
    lt = time.localtime(t)
    s = time.strftime("%I:%M %p", lt).lstrip("0")
    return f"{time.strftime('%b', lt).upper()} {lt.tm_mday} {s}" if with_day else s


def where(x: float, y: float) -> str:
    d = math.hypot(x, y)
    s = f"{d:.0f} MI {bearing_name(x, y)}"
    p = place(x, y)
    return f"{s}, {p}" if p else s


def build(feed: Feed, demo: Demo | None) -> tuple[str, list[dict]]:
    now = time.time()
    fl = list(feed.flashes) + (demo.flashes if demo else [])
    fl.sort(key=lambda f: -f["t"])
    for f in fl:
        f["d"] = math.hypot(f["x"], f["y"])
    lines = [f"src\t{'GLM' if feed.ok() or demo else 'NO DATA'}\t{max(0, now - feed.newest_end):.0f}"]
    spark = []
    for r in RANGES:
        c = [0] * 60
        for f in fl:
            m = int((now - f["t"]) // 60)
            if 0 <= m < 60 and f["d"] <= r:
                c[59 - m] += 1
        spark.append(",".join(map(str, c)))
    lines.append("spark\t" + "\t".join(spark))
    last = feed.last
    for f in fl:   # the demo counts too
        if f["d"] <= QUIET_MI and (not last or f["t"] > last["t"]):
            last = {"t": f["t"], "x": f["x"], "y": f["y"]}
    if last:
        lines.append(f"last\t{tlabel(last['t'], now - last['t'] > 18 * 3600)}\t{where(last['x'], last['y'])}")
    else:
        lines.append("last\t-\t-")
    recent = [f for f in fl if f["d"] <= QUIET_MI and now - f["t"] <= 900] or [f for f in fl if f["d"] <= QUIET_MI]
    if recent:
        n = min(recent, key=lambda f: f["d"])
        lines.append(f"nearest\t{n['id']}\t{place(n['x'], n['y'])}")
    # what goes to the screen: everything close, then the newest of the rest
    send = [f for f in fl if f["d"] <= 60]
    rest = [f for f in fl if f["d"] > 60]
    budget = MAX_CHARS - sum(len(x) + 1 for x in lines) - 4      # the screen takes at most 32 KiB per call
    keep = []
    for f in (send + rest)[:MAX_SEND]:
        item = f"{f['id']},{f['x']:.1f},{f['y']:.1f},{max(0, now - f['t']):.0f}"
        if budget - len(item) - 1 < 0:
            break
        budget -= len(item) + 1
        keep.append((f["t"], item))
    keep.sort(key=lambda k: -k[0])
    lines.append("s\t" + ";".join(item for _, item in keep))
    return "\n".join(lines), fl


def preview(fl: list[dict], path: str):
    from PIL import Image, ImageDraw
    from .wxmap_preview import draw_map
    img = Image.new("RGB", (1440, 380), (8, 19, 31))
    now = time.time()
    for i, r in enumerate(RANGES):
        im = Image.new("RGB", (480, 380), (8, 19, 31))
        k = 240 / r
        d = ImageDraw.Draw(im)
        for rr in {50: (10, 30, 50), 150: (30, 75, 150), 400: (100, 200, 300, 400)}[r]:
            d.ellipse([240 - rr * k, 190 - rr * k, 240 + rr * k, 190 + rr * k], outline=(27, 45, 64))
        draw_map(im, k, 240, 190)
        for f in sorted(fl, key=lambda f: f["t"]):
            age = (now - f["t"]) / 60
            c = (255, 255, 255) if age < 1 else (255, 228, 92) if age < 5 else (255, 154, 60) if age < 15 \
                else (240, 80, 60) if age < 30 else (110, 50, 120)
            sx, sy = 240 + f["x"] * k, 190 - f["y"] * k
            d.rectangle([sx - 1, sy - 1, sx + 1, sy + 1], fill=c)
        img.paste(im, (i * 480, 0))
    img.save(path)


async def run(args):
    screen = None if args.print else Screen(args.host, "set_lightning", "sensecap-lightning")
    if screen:
        await screen.start()
    demo = Demo() if args.demo else None
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        while True:
            await feed.poll()
            if demo:
                demo.tick()
            msg, fl = build(feed, demo)
            if screen:
                if await screen.send(msg):
                    log.debug("sent %d strikes", len(fl))
            else:
                print("----", time.strftime("%H:%M:%S"), f"{len(feed.flashes)} GLM flashes within {KEEP_MI} mi held")
                for line in msg.split("\n"):
                    print(line if len(line) < 400 else line[:400] + f"... [{len(line)} chars]")
                if args.preview:
                    preview(fl, args.preview)
                    print("preview written to", args.preview)
                if args.once:
                    return
            await asyncio.sleep(POLL_EVERY)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-lightning.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--demo", action="store_true", help="add a made-up storm near Portland, for checking the screen")
    ap.add_argument("--preview", help="with --print: draw the strikes in all three ranges to this PNG")
    args = ap.parse_args()
    setup_logging("lightning", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
