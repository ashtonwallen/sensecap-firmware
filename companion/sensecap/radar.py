"""Feeds the Radar firmware (radar.yaml): an hour of NEXRAD reflectivity around Portland, Maine, with precip type.

Sources (free, no key):
  Reflectivity  Iowa Environmental Mesonet NEXRAD base reflectivity composite (N0Q, 0.005 deg, every 5 min),
                cut to each view through IEM's time-enabled WMS. The PNG colours map one to one onto IEM's
                N0Q palette, so they turn back into dBZ (index * 0.5 - 32.5).
  Type          NOAA/NCEP MRMS precipitation type (RIDGE II PCPN_TYP, 1 km, every 2 min) from the NCEP
                opengeo WMS: snow, hail, everything else rain. MRMS has no mixed-precip class.
Frames are cached in logs/radar/ so a restart doesn't fetch the hour again.

Each view is a 240x210 grid of 2x2-pixel cells over the 480x420 map, on the flat projection of wxmap.py:
  view 0  60 mi either side of Portland (0.5 mi cells)     view 1  250 mi (2.1 mi cells)
Cell value: 0 empty, else type * 8 + level, type 0 rain, 1 snow, 2 hail, level 1..7 by dBZ
(10, 20, 30, 38, 45, 50, 57). Sent as text, row by row, run-length coded: an optional count, then one
character, '.' for empty or chr(64 + value). The screen takes at most 32 KiB per call, so a frame whose
code runs long is sent as several pieces of whole rows (the first one, row 0, clears the frame).

Lines sent to the `set_radar` action (tab-separated), one call each:
  meta   latest_epoch  epochs(comma, oldest first)  labels(comma)  summary  detail  kind(R/S/H/N/-)  status
  frame  view  epoch  row  rle                  rows from `row` on; a big frame comes in several pieces
summary is like "RAIN 12 MI NW, MOVING E"; detail like "25 MPH  ARRIVES 5:40 PM".

Run: uv run python -m sensecap.radar [--host sensecap-radar.local] [--print] [--once] [--preview out.png]
"""
import argparse
import asyncio
import io
import json
import logging
import math
import time
from datetime import datetime, timezone
from pathlib import Path

import httpx
import numpy as np
from PIL import Image

from . import LOGS
from .common import Screen, setup_logging
from .wxmap import LAT0, LON0, MI_LAT, MI_LON, bearing_name, latlon

log = logging.getLogger("sensecap.radar")

UA = {"User-Agent": "sensecap-radar/0.1"}
IEM_LATEST = "https://mesonet.agron.iastate.edu/data/gis/images/4326/USCOMP/n0q_0.json"
IEM_PALETTE = "https://mesonet.agron.iastate.edu/data/gis/images/4326/USCOMP/n0q_0.png"
IEM_WMS = "https://mesonet.agron.iastate.edu/cgi-bin/wms/nexrad/n0q-t.cgi"
NCEP_WMS = "https://opengeo.ncep.noaa.gov/geoserver/conus/ows"
CACHE = LOGS / "radar"

GW, GH = 240, 210                       # cells; 2x2 pixels each on a 480x420 map
HALF = [60.0, 250.0]                    # half-width of each view in miles
STEP, FRAMES = 300, 13                  # 5 min, one hour inclusive
LEVELS = [10, 20, 30, 38, 45, 50, 57]
CHECK_EVERY, SEND_EVERY = 60, 10
TYPE_NAME = {0: "RAIN", 1: "SNOW", 2: "HAIL"}


def ppm(view: int) -> float:
    return 240.0 / HALF[view]


def bbox(view: int) -> tuple[float, float, float, float]:
    k = ppm(view)
    (s, w), (n, e) = latlon(-240 / k, -210 / k), latlon(240 / k, 210 / k)
    return w, s, e, n


def label(epoch: int) -> str:
    return time.strftime("%I:%M %p", time.localtime(epoch)).lstrip("0")


def iso(epoch: int) -> str:
    return datetime.fromtimestamp(epoch, timezone.utc).strftime("%Y-%m-%dT%H:%M:00Z")


# ---- fetching ----------------------------------------------------------------------------------
class Fetcher:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.lut = None
        self.sem = asyncio.Semaphore(4)

    async def palette(self):
        """IEM N0Q palette as a colour -> index table (fetched once, ~5 MB, then kept in logs/radar)."""
        f = CACHE / "n0q_palette.json"
        try:
            pal = json.loads(f.read_text())
        except (OSError, ValueError):
            r = await self.http.get(IEM_PALETTE, headers=UA, timeout=120)
            r.raise_for_status()
            pal = Image.open(io.BytesIO(r.content)).getpalette()[:768]
            CACHE.mkdir(parents=True, exist_ok=True)
            f.write_text(json.dumps(pal))
        keys = np.array([(pal[i * 3] << 16) | (pal[i * 3 + 1] << 8) | pal[i * 3 + 2] for i in range(256)])
        order = np.argsort(keys)
        self.lut = (keys[order], order)

    async def latest(self) -> int:
        r = await self.http.get(IEM_LATEST, headers=UA, timeout=20)
        r.raise_for_status()
        v = r.json()["meta"]["valid"]
        return int(datetime.strptime(v, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc).timestamp())

    async def _png(self, url: str, params: dict) -> np.ndarray:
        async with self.sem:
            for attempt in range(3):
                try:
                    r = await self.http.get(url, params=params, headers=UA, timeout=45)
                    r.raise_for_status()
                    if not r.headers.get("content-type", "").startswith("image/"):
                        raise ValueError(r.text[:200])
                    return np.array(Image.open(io.BytesIO(r.content)).convert("RGBA"))
                except Exception as exc:
                    if attempt == 2:
                        raise
                    log.debug("retry %s: %s", url, exc)
                    await asyncio.sleep(3)

    async def dbz(self, view: int, epoch: int) -> np.ndarray:
        w, s, e, n = bbox(view)
        a = await self._png(IEM_WMS, {
            "SERVICE": "WMS", "REQUEST": "GetMap", "VERSION": "1.1.1", "LAYERS": "nexrad-n0q-wmst", "STYLES": "",
            "SRS": "EPSG:4326", "BBOX": f"{w:.4f},{s:.4f},{e:.4f},{n:.4f}", "WIDTH": GW * 2, "HEIGHT": GH * 2,
            "FORMAT": "image/png", "TRANSPARENT": "true", "TIME": iso(epoch)})
        key = (a[..., 0].astype(np.int64) << 16) | (a[..., 1].astype(np.int64) << 8) | a[..., 2]
        keys, order = self.lut
        pos = np.clip(np.searchsorted(keys, key), 0, 255)
        idx = np.where((keys[pos] == key) & (a[..., 3] > 0), order[pos], 0)
        d = np.where(idx > 0, idx * 0.5 - 32.5, -99.0)
        return d.reshape(GH, 2, GW, 2).max(axis=(1, 3))

    async def ptype(self, view: int, epoch: int) -> np.ndarray | None:
        """-1 no precip flagged, 0 rain, 1 snow, 2 hail; None if MRMS isn't available for that time."""
        w, s, e, n = bbox(view)
        try:
            a = await self._png(NCEP_WMS, {
                "SERVICE": "WMS", "REQUEST": "GetMap", "VERSION": "1.1.1", "LAYERS": "conus_pcpn_typ", "STYLES": "",
                "SRS": "EPSG:4326", "BBOX": f"{w:.4f},{s:.4f},{e:.4f},{n:.4f}", "WIDTH": GW * 2, "HEIGHT": GH * 2,
                "FORMAT": "image/png", "TRANSPARENT": "true", "TIME": iso(epoch - epoch % 120)})
        except Exception as exc:
            log.info("precip type unavailable: %s", exc)
            return None
        r, g, b, al = (a[..., i].astype(int) for i in range(4))
        t = np.full(r.shape, 0, np.int8)
        t[(abs(r - 200) < 12) & (abs(g - 200) < 12) & (abs(b - 200) < 12)] = 1      # snow (grey)
        t[(r > 110) & (b > 110) & (g < 90)] = 2                                      # hail (purple)
        t[al == 0] = -1
        # a 2x2 block: snow or hail if any of it says so, else rain if any precip, else none
        t4 = t.reshape(GH, 2, GW, 2)
        out = np.where((t4 == 1).any(axis=(1, 3)), 1, np.where((t4 == 0).any(axis=(1, 3)), 0, -1))
        out = np.where((t4 == 2).any(axis=(1, 3)), 2, out)
        return out.astype(np.int8)

    async def frame(self, view: int, epoch: int) -> np.ndarray:
        d, t = await asyncio.gather(self.dbz(view, epoch), self.ptype(view, epoch))
        lvl = np.zeros(d.shape, np.uint8)
        for i, th in enumerate(LEVELS):
            lvl[d >= th] = i + 1
        if t is None:
            typ = np.zeros(d.shape, np.int8)
            keep = lvl >= 2
        else:
            typ = np.where(t < 0, 0, t)
            keep = (lvl >= 1) & ((t >= 0) | (lvl >= 2))   # weak echoes only where MRMS sees precip
        return np.where(keep, typ.astype(np.uint8) * 8 + lvl, 0).astype(np.uint8)


# ---- frame store ---------------------------------------------------------------------------------
class Store:
    def __init__(self, fetch: Fetcher):
        self.fetch = fetch
        self.frames: dict[tuple[int, int], np.ndarray] = {}
        self.latest = 0
        self.ok = False
        CACHE.mkdir(parents=True, exist_ok=True)

    def epochs(self) -> list[int]:
        return [self.latest - k * STEP for k in range(FRAMES - 1, -1, -1)] if self.latest else []

    async def refresh(self) -> bool:
        """Fetches whatever frames of the last hour are missing. True if anything new arrived."""
        try:
            latest = await self.fetch.latest()
        except Exception as exc:
            log.info("IEM unreachable: %s", exc)
            self.ok = bool(self.latest) and time.time() - self.latest < 1800
            return False
        latest -= latest % STEP
        changed = latest != self.latest
        self.latest = latest
        want = [(v, e) for e in reversed(self.epochs()) for v in (0, 1) if (v, e) not in self.frames]
        for v, e in list(want):
            f = CACHE / f"v{v}_{e}.npy"
            if f.exists():
                try:
                    self.frames[(v, e)] = np.load(f)
                    want.remove((v, e))
                except (OSError, ValueError):
                    pass

        async def one(v, e):
            try:
                g = await self.fetch.frame(v, e)
            except Exception as exc:
                log.info("frame %s view %d failed: %s", iso(e), v, exc)
                return False
            self.frames[(v, e)] = g
            np.save(CACHE / f"v{v}_{e}.npy", g)
            return True

        got = await asyncio.gather(*(one(v, e) for v, e in want))
        keep = set(self.epochs())
        for k in [k for k in self.frames if k[1] not in keep]:
            del self.frames[k]
        for f in CACHE.glob("v*_*.npy"):
            try:
                if int(f.stem.split("_")[1]) < self.latest - 2 * 3600:
                    f.unlink()
            except (ValueError, OSError):
                pass
        self.ok = (0, latest) in self.frames
        if want:
            log.info("radar %s: fetched %d of %d frames", label(latest), sum(got), len(want))
        return changed or any(got)


# ---- what it means for Portland -----------------------------------------------------------------
def cell_xy(view: int):
    """Miles east/north of Portland for each cell centre."""
    k = ppm(view)
    xs = (np.arange(GW) * 2 + 1 - 240) / k
    ys = (210 - (np.arange(GH) * 2 + 1)) / k
    return np.meshgrid(xs, ys)


def echoes(g: np.ndarray) -> np.ndarray:
    lvl, typ = g & 7, g >> 3
    return (lvl >= 2) | ((lvl >= 1) & (typ == 1))


def _shift(a: np.ndarray, b: np.ndarray, R: int) -> tuple[float, int, int]:
    """Best (score, dx, dy) moving field a onto b by whole cells, by normalised cross-correlation."""
    a, b = a.astype(np.float32), b.astype(np.float32)
    H, W = a.shape
    best = (-1.0, 0, 0)
    for dy in range(-R, R + 1):
        for dx in range(-R, R + 1):
            A = a[max(0, -dy):H + min(0, -dy), max(0, -dx):W + min(0, -dx)]
            B = b[max(0, dy):H + min(0, dy), max(0, dx):W + min(0, dx)]
            A, B = A - A.mean(), B - B.mean()
            s = float((A * B).sum() / math.sqrt(float((A * A).sum() * (B * B).sum()) + 1e-9))
            if s > best[0]:
                best = (s, dx, dy)
    return best


def motion(store: Store) -> tuple[float, float] | None:
    """Echo motion in mph (east, north), from the 250 mi view within 200 mi of Portland.

    Matches now against an hour ago, and checks that the last half hour agrees."""
    e = store.latest
    now, h1, h05 = (store.frames.get((1, e - k * STEP)) for k in (0, 12, 6))
    if now is None or (h1 is None and h05 is None):
        return None
    X, Y = cell_xy(1)
    near = np.hypot(X, Y) < 200
    if np.count_nonzero(echoes(now) & near) < 60:
        return None
    rows, cols = np.flatnonzero(near.any(axis=1)), np.flatnonzero(near.any(axis=0))
    crop = (slice(rows[0], rows[-1] + 1), slice(cols[0], cols[-1] + 1))
    cell = 2 / ppm(1)
    got = []
    for old, mins, R in ((h1, 60, 36), (h05, 30, 18)):
        if old is None:
            continue
        s, dx, dy = _shift((old & 7)[crop], (now & 7)[crop], R)
        if s >= 0.35:
            got.append((dx * cell * 60 / mins, -dy * cell * 60 / mins))
    if not got:
        return None
    if len(got) == 2 and math.dist(got[0], got[1]) > 15:
        return None
    return got[0]


def summarize(store: Store) -> tuple[str, str, str]:
    e = store.latest
    loc, reg = store.frames.get((0, e)), store.frames.get((1, e))
    if loc is None or reg is None:
        return "WAITING FOR RADAR", "", "-"
    mv = motion(store)
    hit = None
    for view, g in ((0, loc), (1, reg)):
        m = echoes(g)
        if m.any():
            X, Y = cell_xy(view)
            d = np.where(m, np.hypot(X, Y), 1e9)
            j, i = np.unravel_index(np.argmin(d), d.shape)
            hit = (float(d[j, i]), float(X[j, i]), float(Y[j, i]), int(g[j, i] >> 3), int(g[j, i] & 7))
            break
    if hit is None:
        return "NO PRECIP WITHIN 200 MI", "", "N"
    dist, x, y, typ, lvl = hit
    name = TYPE_NAME[typ]
    strength = "HEAVY " if lvl >= (4 if typ == 1 else 5) else ("LIGHT " if lvl <= (1 if typ == 1 else 2) else "")
    moving = ""
    speed = 0.0
    if mv:
        speed = math.hypot(*mv)
        moving = "STEADY" if speed < 5 else f"MOVING {bearing_name(*mv)}"
    if dist < 2:
        summary = f"{strength}{name} HERE"
    else:
        summary = f"{name} {dist:.0f} MI {bearing_name(x, y)}"
    if moving:
        summary += f", {moving}"
    detail = []
    if mv and speed >= 5:
        detail.append(f"{speed:.0f} MPH")
        when = timing(store, mv, here=dist < 2)
        if when:
            detail.append(when)
    return summary, "  ".join(detail), "RSH"[typ]


def timing(store: Store, mv: tuple[float, float], here: bool) -> str:
    """When the echoes reach (or leave) Portland if they keep moving the same way, up to 3 h out."""
    e = store.latest
    for view in (0, 1):
        g = store.frames.get((view, e))
        X, Y = cell_xy(view)
        m = echoes(g)
        pts = np.stack([X[m], Y[m]], axis=1)
        for mins in range(5, 181, 5):
            off = np.array(mv) * mins / 60
            q = pts + off
            near = (np.hypot(q[:, 0], q[:, 1]) < (1.5 if view == 0 else 3)).any() if len(q) else False
            if here and not near:
                return f"ENDS {label(int(e + mins * 60))}" if view == 0 or mins > 50 else ""
            if not here and near:
                return f"ARRIVES {label(int(e + mins * 60))}"
        if here:
            return ""
    return ""


# ---- encoding ----------------------------------------------------------------------------------
def rle(g: np.ndarray) -> str:
    flat = g.reshape(-1)
    out = []
    i, n = 0, len(flat)
    change = np.flatnonzero(np.diff(flat)) + 1
    starts = np.concatenate([[0], change])
    ends = np.concatenate([change, [n]])
    for s, t in zip(starts, ends):
        v = int(flat[s])
        c = "." if v == 0 else chr(64 + v)
        k = int(t - s)
        out.append(c if k == 1 else f"{k}{c}")
    return "".join(out)


def pieces(v: int, e: int, g: np.ndarray, limit: int = 24000) -> list[str]:
    """frame lines for one grid, split on row boundaries so each stays under the screen's message limit."""
    out, row = [], 0
    while row < GH:
        n = GH - row
        while True:
            code = rle(g[row:row + n])
            if len(code) <= limit or n == 1:
                break
            n = max(1, n // 2)
        out.append(f"frame	{v}	{e}	{row}	{code}")
        row += n
    return out


def meta_line(store: Store, summary: str, detail: str, kind: str) -> str:
    eps = [e for e in store.epochs() if (0, e) in store.frames or (1, e) in store.frames]
    status = "NEXRAD" if store.ok else "NO DATA"
    return "\t".join(["meta", str(store.latest), ",".join(map(str, eps)), ",".join(label(e) for e in eps),
                      summary, detail, kind, status])


class RadarScreen(Screen):
    """Screen that remembers when it (re)connected, so every frame gets sent again."""

    def __init__(self, *a):
        super().__init__(*a)
        self.fresh = False

    async def _connected(self):
        await super()._connected()
        self.fresh = True


# ---- preview ------------------------------------------------------------------------------------
RAIN = [0x0E4D2A, 0x1F8A3B, 0x3BC24A, 0xE6DC3C, 0xFF9A2E, 0xF03C3C, 0xE347E6]
SNOW = [0x1C3566, 0x2A5CA6, 0x4A8EE0, 0x7CC0FF, 0xB8E2FF, 0xE8F6FF, 0xFFFFFF]
HAIL = [0x9A3FD0, 0xB04FE0, 0xC860F0, 0xE070FF, 0xF090FF, 0xFFB0FF, 0xFFFFFF]


def preview(store: Store, path: str):
    """A rough picture of both views of the latest frame, for checking without the screen."""
    from .wxmap_preview import draw_map
    img = Image.new("RGB", (960, 420), (8, 19, 31))
    for view in (0, 1):
        g = store.frames.get((view, store.latest))
        a = np.zeros((420, 480, 3), np.uint8)
        a[:] = (8, 19, 31)
        if g is not None:
            for v in np.unique(g):
                if v == 0:
                    continue
                pal = (RAIN, SNOW, HAIL)[min(2, v >> 3)]
                c = pal[(v & 7) - 1]
                m = np.kron(g == v, np.ones((2, 2), bool))
                a[m] = ((c >> 16) & 255, (c >> 8) & 255, c & 255)
        im = Image.fromarray(a)
        draw_map(im, ppm(view), 240, 210)
        img.paste(im, (view * 480, 0))
    img.save(path)


# ---- main loop ----------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else RadarScreen(args.host, "set_radar", "sensecap-radar")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        fetch = Fetcher(http)
        await fetch.palette()
        store = Store(fetch)
        sent: set[tuple[int, int]] = set()
        summary, detail, kind = "WAITING FOR RADAR", "", "-"
        checked = 0.0
        meta_sent = ""
        while True:
            if time.time() - checked >= CHECK_EVERY:
                checked = time.time()
                if await store.refresh() or not store.ok:
                    summary, detail, kind = summarize(store)
                    log.info("%s | %s", summary, detail)
            if not screen:
                print("----", time.strftime("%H:%M:%S"))
                print(meta_line(store, summary, detail, kind))
                for e in reversed(store.epochs()[-3:]):
                    for v in (0, 1):
                        if (v, e) in store.frames:
                            s = rle(store.frames[(v, e)])
                            g = store.frames[(v, e)]
                            print(f"frame\t{v}\t{e}\t0\t{s[:90]}{'...' if len(s) > 90 else ''}   "
                                  f"[{len(s)} chars, {np.count_nonzero(g)} cells]")
                sizes = [len(p) for (v, e), g in store.frames.items() for p in pieces(v, e, g)]
                print(f"frames held: {len(store.frames)}, largest message {max(sizes, default=0)} chars")
                if args.preview:
                    preview(store, args.preview)
                    print("preview written to", args.preview)
                if args.once:
                    return
                await asyncio.sleep(CHECK_EVERY)
                continue
            if screen.service:
                if screen.fresh:
                    screen.fresh = False
                    sent.clear()
                    meta_sent = ""
                m = meta_line(store, summary, detail, kind)
                if m != meta_sent and await screen.send(m):
                    meta_sent = m
                for e in reversed(store.epochs()):
                    for v in (0, 1):
                        g = store.frames.get((v, e))
                        if g is None or (v, e) in sent:
                            continue
                        ok = True
                        for line in pieces(v, e, g):
                            ok = ok and await screen.send(line)
                            await asyncio.sleep(0.15)
                        if ok:
                            sent.add((v, e))
                sent &= set(store.frames)
            await asyncio.sleep(SEND_EVERY)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-radar.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--preview", help="with --print: also draw the latest frame of both views to this PNG")
    args = ap.parse_args()
    setup_logging("radar", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
