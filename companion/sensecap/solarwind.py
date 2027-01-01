"""Feeds the Solar Wind firmware (solarwind.yaml): the wind measured at L1, timed to when it reaches Earth.

Sources (NOAA Space Weather Prediction Center, no key; US government data, free to reuse), all on
https://services.swpc.noaa.gov:
  products/geospace/propagated-solar-wind-1-hour.json   every minute: speed (km/s), protons per cubic centimetre,
      temperature (K) and field (nT, GSM) from whichever spacecraft NOAA is using at L1, with the time NOAA works out
      each parcel reaches Earth, 25 to 60 minutes later
  products/geospace/propagated-solar-wind.json          the same for the last 7 days, at the start and then twice a day
  json/rtsw/rtsw_wind_1m.json and rtsw_mag_1m.json      the measurements themselves (rows with active true), used
      every 5 minutes when the first file stops; the arrival time is then 1.5 million km at the measured speed
  json/planetary_k_index_1m.json, products/noaa-planetary-k-index.json   Kp estimated each minute, and every 3 hours
  products/noaa-scales.json                             NOAA's storm scales now (G, S and R, 0 to 5)
  json/goes/primary/integral-electrons-1-day.json       electrons over 2 MeV at GOES, for the outer radiation belt

Everything is averaged into 3-minute slots numbered by arrival time (unix time // 180), so the newest slots lie ahead
of now: that wind has been measured but is still on its way.

Lines sent to set_solarwind (tab separated):
  t  unix  utc_offset_s           the clock
  h  first_slot  hex              14 bytes a slot: speed km/s, density x100, temperature / 100 K, Bx, By, Bz x10
                                  (signed), 2 bytes each, then Kp x10 (255 unknown) and the minutes from L1 to Earth,
                                  a byte each; speed 0 means no data
  s  kp_x100  G  R  S  electrons  the present state; -1 unknown
  i  text                         status: "" or "NOAA OFFLINE"

Run: uv run python -m sensecap.solarwind [--host sensecap-solarwind.local] [--print] [--once] [--dump FILE]
"""
import argparse
import asyncio
import json
import logging
import math
import struct
import time
from datetime import datetime, timezone

import httpx

from . import LOGS
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.solarwind")

BASE = "https://services.swpc.noaa.gov/"
HOUR = "products/geospace/propagated-solar-wind-1-hour.json"
WEEK = "products/geospace/propagated-solar-wind.json"
RTSW_WIND, RTSW_MAG = "json/rtsw/rtsw_wind_1m.json", "json/rtsw/rtsw_mag_1m.json"
KP_MIN, KP_3H = "json/planetary_k_index_1m.json", "products/noaa-planetary-k-index.json"
SCALES, ELECTRONS = "products/noaa-scales.json", "json/goes/primary/integral-electrons-1-day.json"
UA = "SenseCAP-solarwind/1.0 (+https://github.com/ashtonwallen/sensecap-firmware)"
EVERY = {HOUR: 60, KP_MIN: 300, SCALES: 300, ELECTRONS: 600, KP_3H: 1800, WEEK: 12 * 3600}
CACHE = LOGS / "solarwind_cache.json"

SLOT = 180                      # seconds
SPAN = 7 * 86400 // SLOT        # slots kept
CHUNK = 200                     # slots in one message: 5.6 KB of hex; 25 KB did not fit in the screen's free RAM
DAY = 520                       # slots sent first to a screen that has just connected: its 24-hour strip
L1_KM = 1.5e6
LATE = 900                      # no newer measurement for this long: try the raw files as well


def unix(tag: str) -> float | None:
    """NOAA's time tags come with a T or a space, with or without a Z; all are UTC."""
    try:
        return datetime.fromisoformat(str(tag).replace("Z", "").strip()).replace(tzinfo=timezone.utc).timestamp()
    except ValueError:
        return None


def num(x) -> float | None:
    try:
        v = float(x)
    except (TypeError, ValueError):
        return None
    return v if math.isfinite(v) else None


def good(v, n, t, bx, by, bz) -> bool:
    """Instrument dropouts come as nulls or as wild numbers; either way the minute is left out."""
    if None in (v, n, t, bx, by, bz):
        return False
    return 150 < v < 3000 and 0 <= n < 400 and 1e3 < t < 2e7 and max(abs(bx), abs(by), abs(bz)) < 300


def propagated(rows: list) -> dict[int, tuple]:
    """{measured unix time: (arrival, v, n, T, bx, by, bz)} from a propagated-solar-wind file (first row: names)."""
    out = {}
    if not isinstance(rows, list) or len(rows) < 2 or not isinstance(rows[0], list):
        return out
    at = {name: i for i, name in enumerate(rows[0])}
    need = ["time_tag", "propagated_time_tag", "speed", "density", "temperature", "bx", "by", "bz"]
    if any(k not in at for k in need):
        return out
    for r in rows[1:]:
        if not isinstance(r, list) or len(r) < len(rows[0]):
            continue
        t, arrive = unix(r[at["time_tag"]]), unix(r[at["propagated_time_tag"]])
        vals = [num(r[at[k]]) for k in need[2:]]
        if t and arrive and 0 < arrive - t < 3 * 3600 and good(*vals):
            out[int(t)] = (arrive, *vals)
    return out


def measured(wind: list, mag: list) -> dict[int, tuple]:
    """The same from the raw one-minute files, with a plain arrival time: 1.5 million km at the measured speed."""
    field = {}
    for r in mag if isinstance(mag, list) else []:
        if isinstance(r, dict) and r.get("active"):
            field[r.get("time_tag")] = [num(r.get(k)) for k in ("bx_gsm", "by_gsm", "bz_gsm")]
    out = {}
    for r in wind if isinstance(wind, list) else []:
        if not isinstance(r, dict) or not r.get("active") or r.get("time_tag") not in field:
            continue
        t = unix(r["time_tag"])
        vals = [num(r.get(k)) for k in ("proton_speed", "proton_density", "proton_temperature")] + field[r["time_tag"]]
        if t and good(*vals):
            out[int(t)] = (t + L1_KM / vals[0], *vals)
    return out


def slots(samples: dict[int, tuple]) -> dict[int, list[float]]:
    """Averages per 3-minute slot of arrival time: the six values, then the minutes on the way from L1."""
    sums: dict[int, list[float]] = {}
    for t, (arrive, *vals) in samples.items():
        s = sums.setdefault(int(arrive // SLOT), [0.0] * 8)
        for i, x in enumerate((*vals, (arrive - t) / 60, 1)):
            s[i] += x
    return {k: [x / s[7] for x in s[:7]] for k, s in sums.items()}


def kp_series(three_hour: list, minute: list) -> list[tuple[float, float, float]]:
    """(from, to, Kp), later entries win: the 3-hour values, then the running estimates."""
    out = []
    for r in three_hour if isinstance(three_hour, list) else []:
        t, k = (unix(r.get("time_tag")), num(r.get("Kp"))) if isinstance(r, dict) else (None, None)
        if t and k is not None and 0 <= k <= 9:
            out.append((t, t + 3 * 3600, k))
    for r in minute if isinstance(minute, list) else []:
        t, k = (unix(r.get("time_tag")), num(r.get("estimated_kp"))) if isinstance(r, dict) else (None, None)
        if t and k is not None and 0 <= k <= 9:
            out.append((t, t + 60, k))
    return out


def kp_slots(series: list[tuple[float, float, float]]) -> dict[int, float]:
    out = {}
    for a, b, k in series:
        for s in range(int(a // SLOT), int((b - 1) // SLOT) + 1):
            out[s] = k
    return out


def scales_now(d) -> tuple[int, int, int]:
    """(G, R, S), -1 where missing."""
    now = d.get("0", {}) if isinstance(d, dict) else {}

    def one(k):
        v = num((now.get(k) or {}).get("Scale")) if isinstance(now.get(k) or {}, dict) else None
        return int(v) if v is not None and 0 <= v <= 5 else -1
    return one("G"), one("R"), one("S")


def electrons_now(rows) -> float:
    """Newest flux of electrons over 2 MeV at GOES (particles per cm2, s and sr), -1 when unknown."""
    best = (0.0, -1.0)
    for r in rows if isinstance(rows, list) else []:
        if isinstance(r, dict) and r.get("energy") == ">=2 MeV":
            t, f = unix(r.get("time_tag")), num(r.get("flux"))
            if t and f is not None and f >= 0:
                best = max(best, (t, f))
    return best[1]


def pack(avg: dict[int, list[float]], kp: dict[int, float], first: int, count: int) -> str:
    def u(x):
        return max(0, min(65535, round(x)))

    def s(x):
        return max(-32767, min(32767, round(x * 10)))
    b = bytearray()
    for k in range(first, first + count):
        q = kp.get(k)
        a = avg.get(k) or [0.0] * 7
        b += struct.pack(">HHHhhhBB", u(a[0]), u(a[1] * 100), u(a[2] / 100), s(a[3]), s(a[4]), s(a[5]),
                         255 if q is None else round(q * 10), min(255, u(a[6])))
    return b.hex()


class Feed:
    def __init__(self):
        self.samples: dict[int, tuple] = {}
        self.raw: dict[str, object] = {}        # newest parsed body per path
        self.head: dict[str, dict] = {}         # validators for conditional requests
        self.due: dict[str, float] = {}
        self.fails = 0
        self.week_at = 0.0

    # ---- cache: lets a restart start from the last week instead of downloading it again ----
    def load(self, path=CACHE, now: float | None = None):
        now = now or time.time()
        try:
            d = json.loads(path.read_text(encoding="utf-8"))
            self.samples = {int(k): tuple(v) for k, v in d["samples"].items() if len(v) == 7}
            self.raw.update({k: v for k, v in d["raw"].items() if k in (KP_3H, KP_MIN, SCALES, ELECTRONS)})
            self.week_at = float(d["week_at"])
        except (OSError, ValueError, KeyError, TypeError, AttributeError):
            self.samples, self.week_at = {}, 0.0
        self.trim(now)
        newest = max(self.samples, default=0)
        # the one-hour file closes a gap of up to an hour; after a longer one the week is fetched again
        self.due[WEEK] = self.week_at + EVERY[WEEK] if now - newest < 3000 else 0

    def save(self, path=CACHE):
        try:
            tmp = path.with_suffix(".tmp")
            tmp.write_text(json.dumps({"samples": self.samples, "week_at": self.week_at,
                                       "raw": {k: self.raw[k] for k in (KP_3H, KP_MIN, SCALES, ELECTRONS)
                                               if k in self.raw}}), encoding="utf-8")
            tmp.replace(path)
        except OSError as exc:
            log.warning("cache not written: %s", exc)

    def trim(self, now: float):
        self.samples = {t: v for t, v in self.samples.items() if v[0] > now - SPAN * SLOT and t <= now + 600}

    # ---- fetching ----
    async def get(self, http: httpx.AsyncClient, path: str):
        """Parsed JSON, or None when it has not changed."""
        r = await http.get(BASE + path, headers={"User-Agent": UA, **self.head.get(path, {})}, timeout=60)
        if r.status_code == 304:
            return None
        r.raise_for_status()
        d = r.json()
        self.head[path] = {h: r.headers[k] for h, k in (("If-None-Match", "etag"), ("If-Modified-Since", "last-modified"))
                           if k in r.headers}
        return d

    async def refresh(self, http: httpx.AsyncClient, now: float | None = None) -> bool:
        """Fetches whatever is due. True when something new came in."""
        now = now or time.time()
        new = False
        for path in (HOUR, WEEK, KP_MIN, SCALES, KP_3H, ELECTRONS):
            if now < self.due.get(path, 0):
                continue
            try:
                d = await self.get(http, path)
                self.due[path] = now + EVERY[path]
                if path == HOUR:
                    self.fails = 0
                if path == WEEK:
                    self.week_at = now
                if d is None:
                    continue
                new = True
                if path in (HOUR, WEEK):
                    self.samples.update(propagated(d))
                else:
                    self.raw[path] = d
            except (httpx.HTTPError, ValueError) as exc:
                log.warning("%s: %s", path, exc or type(exc).__name__)
                self.due[path] = now + (60 if path == HOUR else 300)
                self.fails += path == HOUR
        if now - max(self.samples, default=0) > LATE and now >= self.due.get(RTSW_WIND, 0):
            self.due[RTSW_WIND] = now + 300
            try:
                wind, mag = await self.get(http, RTSW_WIND), await self.get(http, RTSW_MAG)
                self.raw[RTSW_WIND] = wind if wind is not None else self.raw.get(RTSW_WIND)
                self.raw[RTSW_MAG] = mag if mag is not None else self.raw.get(RTSW_MAG)
                found = measured(self.raw[RTSW_WIND], self.raw[RTSW_MAG])
                fresh = {t: v for t, v in found.items() if t not in self.samples}
                self.samples.update(fresh)
                new = new or bool(fresh)
            except (httpx.HTTPError, ValueError) as exc:
                log.warning("raw files: %s", exc or type(exc).__name__)
        self.trim(now)
        return new

    # ---- lines ----
    def clock(self, now: float) -> str:
        return f"t\t{int(now)}\t{int(datetime.fromtimestamp(now).astimezone().utcoffset().total_seconds())}"

    def state(self) -> list[str]:
        est = [r for r in self.raw.get(KP_MIN) or [] if isinstance(r, dict) and num(r.get("estimated_kp")) is not None]
        kp = round(num(est[-1]["estimated_kp"]) * 100) if est else -1
        if kp < 0 and (three := kp_series(self.raw.get(KP_3H) or [], [])):
            kp = round(three[-1][2] * 100)
        g, r, s = scales_now(self.raw.get(SCALES))
        status = "NOAA OFFLINE" if self.fails >= 5 else ""
        return [f"s\t{kp}\t{g}\t{r}\t{s}\t{electrons_now(self.raw.get(ELECTRONS)):.0f}", f"i\t{status}"]

    def history(self, last: int | None = None) -> list[str]:
        """`h` lines, newest first so the picture starts right away; `last`: only that many of the newest slots."""
        avg = slots(self.samples)
        if not avg:
            return []
        kp = kp_slots(kp_series(self.raw.get(KP_3H) or [], self.raw.get(KP_MIN) or []))
        end = max(avg) + 1
        first = max(min(avg), end - (last or SPAN))
        out = []
        while end > first:
            a = max(first, end - CHUNK)
            out.append(f"h\t{a}\t{pack(avg, kp, a, end - a)}")
            end = a
        return out


async def run(args):
    feed = Feed()
    feed.load()
    screen = None if args.print else Screen(args.host, "set_solarwind", "sensecap-solarwind")
    if screen:
        await screen.start()
    full_at, service, saved = 0.0, None, 0.0
    async with httpx.AsyncClient(follow_redirects=True) as http:
        while True:
            now = time.time()
            if screen and screen.service is not service:
                service, full_at = screen.service, 0.0
                if service and feed.samples:       # what is on disk first, then whatever NOAA has new
                    await screen.send("\n".join([feed.clock(now), *feed.state()]))
                    for ln in feed.history(DAY):
                        await screen.send(ln)
            new = await feed.refresh(http)
            now = time.time()
            if new and now - saved > 900:
                feed.save()
                saved = now
            head = "\n".join([feed.clock(now), *feed.state()])
            whole = now - full_at > 6 * 3600
            lines = [head, *feed.history(None if whole else 40)]
            if not screen:
                for ln in lines:
                    print(ln if len(ln) < 200 else f"{ln[:200]}...   [{len(ln)} chars]")
                if args.dump:
                    with open(args.dump, "w", encoding="utf-8", newline="\n") as f:
                        f.write("\n".join(lines) + "\n")
                if args.once:
                    feed.save()
                    return
            elif service:
                sent = [await screen.send(ln) for ln in lines]
                if whole and all(sent):
                    full_at = now
                    log.info("sent %d slots", len(slots(feed.samples)))
            for _ in range(60):                     # a new connection is served at once
                await asyncio.sleep(1)
                if screen and screen.service is not service and screen.service:
                    break


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-solarwind.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--dump", help="with --print: also write every full line to this file")
    args = ap.parse_args()
    setup_logging("solarwind", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
