"""Feeds the Wind firmware (wind.yaml): the 10 m wind field over New England and the North Atlantic.

Source (free, no key): Open-Meteo forecast API (open-meteo.com), hourly wind speed, direction and gusts at
10 m. Open-Meteo data is CC BY 4.0 and the free API is for non-commercial use, under 10,000 calls a day; a
request for many points counts once per point, so each view is a coarse 16x14 grid (224 points) fetched every
three hours and spaced a minute apart: about 5,400 point-calls a day. The answers are cached in
logs/wind_cache.json, and the hours shown are re-cut from the cache as time passes.

Views (flat projection, see flowmap.py; base maps are drawn here and sent to the screen):
  0  150 mi either side of Portland, Maine     1  Northeast, 400 mi     2  North Atlantic, 1300 mi
Forecast steps: now, +3, +6, +12, +24 hours.

Lines sent to the `set_wind` action (tab-separated), one call each:
  base    view  row  rle              map classes, run-length coded, whole rows (see flowmap.py)
  places  view  x,y,side,home,name;...
  view    view  name
  slot    step  label                 "NOW 4 PM", "+6 H  10 PM", "+24 H  SAT 4 PM"
  field   view  step  hex             per node: east mph + 128, north mph + 128, gust mph (two hex chars each)
  meta    view  step  line1  line2    "PORTLAND 12 MPH SW G 25" / "STRONGEST 48 MPH 180 MI SE OF HALIFAX"
  info    status                      "OPEN-METEO" or "NO DATA"

Run: uv run python -m sensecap.wind [--host sensecap-wind.local] [--print] [--once] [--dump lines.txt]
"""
import argparse
import asyncio
import json
import logging
import math
import time

import httpx
import numpy as np

from . import LOGS
from .common import Screen, setup_logging
from .flowmap import FAR_PLACES, View, base_lines, hexgrid, labels, places_line, raster
from .wxmap import PLACES, bearing_name

log = logging.getLogger("sensecap.wind")
UA = {"User-Agent": "sensecap-wind/0.1"}
API = "https://api.open-meteo.com/v1/forecast"
CACHE = LOGS / "wind_cache.json"
HOME = (43.66, -70.26)
MAP_H, CELL = 420, 30
GW, GH = 480 // CELL, MAP_H // CELL
VIEWS = [View("150 MI", HOME[0], HOME[1], 150, 480, MAP_H),
         View("NORTHEAST", HOME[0], HOME[1], 400, 480, MAP_H),
         View("N ATLANTIC", 42.0, -62.0, 1300, 480, MAP_H)]
STEPS = [0, 3, 6, 12, 24]
HOURS = 28
REFRESH = 3 * 3600
DIRS = ["N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"]
# boxes the firmware keeps for its own text: status line, legend
TAKEN = [(0, 0, 480, 28), (300, MAP_H - 34, 180, 34)]


def nodes(view: View) -> list[tuple[float, float]]:
    return [view.latlon(CELL / 2 + CELL * i, CELL / 2 + CELL * j) for j in range(GH) for i in range(GW)]


async def fetch_points(http: httpx.AsyncClient, pts: list[tuple[float, float]]) -> dict:
    """Hourly speed, direction and gust for each point: arrays [point][hour], plus the hour epochs."""
    out = {"time": None, "spd": [], "dir": [], "gust": []}
    for a in range(0, len(pts), 100):
        chunk = pts[a:a + 100]
        r = await http.get(API, headers=UA, timeout=60, params={
            "latitude": ",".join(f"{la:.3f}" for la, _ in chunk),
            "longitude": ",".join(f"{lo:.3f}" for _, lo in chunk),
            "hourly": "wind_speed_10m,wind_direction_10m,wind_gusts_10m", "wind_speed_unit": "mph",
            "forecast_hours": HOURS, "timeformat": "unixtime"})
        r.raise_for_status()
        js = r.json()
        for loc in js if isinstance(js, list) else [js]:
            h = loc["hourly"]
            out["time"] = out["time"] or h["time"]
            out["spd"].append([x or 0 for x in h["wind_speed_10m"]])
            out["dir"].append([x or 0 for x in h["wind_direction_10m"]])
            out["gust"].append([x or 0 for x in h["wind_gusts_10m"]])
        await asyncio.sleep(1)
    return out


class Store:
    def __init__(self):
        self.data: dict = {}
        try:
            self.data = json.loads(CACHE.read_text())
        except (OSError, ValueError):
            pass

    def fresh(self) -> bool:
        return bool(self.data) and time.time() - self.data.get("fetched", 0) < REFRESH

    def usable(self) -> bool:
        """True while the cache still reaches 24 hours ahead of now (to within a few hours)."""
        try:
            return self.data["views"][0]["time"][-1] >= time.time() + 20 * 3600
        except (KeyError, IndexError, TypeError):
            return False

    async def refresh(self, http: httpx.AsyncClient) -> bool:
        try:
            views = []
            for i, v in enumerate(VIEWS):
                pts = nodes(v) + ([HOME] if i == 0 else [])
                views.append(await fetch_points(http, pts))
                if i < len(VIEWS) - 1:
                    await asyncio.sleep(60)        # stay far under 600 points a minute
            self.data = {"fetched": time.time(), "views": views}
            LOGS.mkdir(exist_ok=True)
            CACHE.write_text(json.dumps(self.data))
            log.info("wind field fetched: %d points", sum(len(v["spd"]) for v in views))
            return True
        except Exception as exc:
            log.info("Open-Meteo unreachable: %s", exc)
            return False

    def hour0(self) -> int:
        """Index of the current hour in the cached series."""
        t = self.data["views"][0]["time"]
        now = time.time()
        return max(0, min(len(t) - 1, int((now - t[0] + 1800) // 3600)))

    def grid(self, v: int, step: int):
        """(speed, from-direction, gust) arrays for the nodes of a view at a forecast step, and the epoch."""
        d = self.data["views"][v]
        k = min(len(d["time"]) - 1, self.hour0() + STEPS[step])
        n = GW * GH
        col = lambda key: np.array([row[k] for row in d[key][:n]], dtype=np.float32)
        return col("spd"), col("dir"), col("gust"), d["time"][k]

    def home(self, step: int):
        d = self.data["views"][0]
        k = min(len(d["time"]) - 1, self.hour0() + STEPS[step])
        return d["spd"][-1][k], d["dir"][-1][k], d["gust"][-1][k]


def slot_label(step: int, epoch: int) -> str:
    lt = time.localtime(epoch)
    hour = time.strftime("%I %p", lt).lstrip("0")
    if step == 0:
        return f"NOW  {hour}"
    day = "" if lt.tm_yday == time.localtime().tm_yday else time.strftime("%a ", lt).upper()
    return f"+{STEPS[step]} H  {day}{hour}"


def where(view: View, x: float, y: float) -> str:
    """'NEAR HALIFAX' or '180 MI SE OF HALIFAX' for a map pixel."""
    lat, lon = view.latlon(x, y)
    cands = FAR_PLACES if view.half > 600 else [(n, la, lo) for n, la, lo, _ in PLACES]
    best, bd, bv = None, 1e9, (0.0, 0.0)
    for name, la, lo in cands:
        dx = (lon - lo) * 69.172 * math.cos(math.radians(la))
        dy = (lat - la) * 69.05
        d = math.hypot(dx, dy)
        if d < bd:
            best, bd, bv = name, d, (dx, dy)
    if best is None:
        return ""
    near = 10 if view.half < 600 else 40
    if bd < near:
        return f"NEAR {best}"
    unit = 5 if view.half < 600 else 10
    return f"{round(bd / unit) * unit:.0f} MI {bearing_name(*bv)} OF {best}"


def meta_lines(store: Store, v: int, step: int) -> tuple[str, str]:
    spd, _, gust, _ = store.grid(v, step)
    hs, hd, hg = store.home(step)
    name = DIRS[int((hd + 11.25) // 22.5) % 16]
    line1 = f"PORTLAND {hs:.0f} MPH {name}" if hs >= 1 else "PORTLAND CALM"
    if hg >= hs + 5 and len(line1) + len(f" G {hg:.0f}") <= 25:
        line1 += f" G {hg:.0f}"
    i = int(np.argmax(spd))
    x, y = CELL / 2 + CELL * (i % GW), CELL / 2 + CELL * (i // GW)
    w = where(VIEWS[v], x, y)
    opts = [f"STRONGEST {spd[i]:.0f} MPH G {gust[i]:.0f}  {w}", f"STRONGEST {spd[i]:.0f} MPH  {w}",
            f"MAX {spd[i]:.0f} MPH  {w}", f"MAX {spd[i]:.0f}  {w}", f"STRONGEST {spd[i]:.0f} MPH G {gust[i]:.0f}",
            f"STRONGEST {spd[i]:.0f} MPH"]
    line2 = next(o for o in opts if len(o) <= 38)
    return line1, line2.strip()


def field_line(store: Store, v: int, step: int) -> str:
    spd, dr, gust, _ = store.grid(v, step)
    rad = np.radians(dr)
    u = np.clip(np.round(-spd * np.sin(rad)), -127, 127) + 128
    w = np.clip(np.round(-spd * np.cos(rad)), -127, 127) + 128
    return f"field\t{v}\t{step}\t{hexgrid(u, w, np.clip(np.round(gust), 0, 255))}"


def static_lines() -> list[str]:
    """Base maps, labels and view names: sent once per connection."""
    out = []
    for i, v in enumerate(VIEWS):
        out += base_lines(i, raster(v))
        out.append(places_line(i, labels(v, TAKEN)))
        out.append(f"view\t{i}\t{v.name}")
    return out


def live_lines(store: Store, ok: bool) -> list[str]:
    out = []
    if store.data:
        for s in range(len(STEPS)):
            out.append(f"slot\t{s}\t{slot_label(s, store.grid(0, s)[3])}")
        for v in range(len(VIEWS)):
            for s in range(len(STEPS)):
                out.append(field_line(store, v, s))
                out.append("meta\t%d\t%d\t%s\t%s" % ((v, s) + meta_lines(store, v, s)))
    out.append(f"info\t{'OPEN-METEO' if ok and store.data else 'NO DATA'}")
    return out


class WindScreen(Screen):
    def __init__(self, *a):
        super().__init__(*a)
        self.fresh = False

    async def _connected(self):
        await super()._connected()
        self.fresh = True


async def run(args):
    screen = None if args.print else WindScreen(args.host, "set_wind", "sensecap-wind")
    if screen:
        await screen.start()
    store = Store()
    static = await asyncio.to_thread(static_lines)
    sent: dict[str, str] = {}
    tried = 0.0
    task = None
    shown = store.data.get("fetched")
    async with httpx.AsyncClient() as http:
        while True:
            if not store.fresh() and time.time() - tried > 600 and not (task and not task.done()):
                tried = time.time()
                # fetch in the background so the screen gets the cached map at once (a refresh takes ~2 min)
                task = asyncio.create_task(store.refresh(http))
                if not screen:
                    await task
            ok = store.usable()
            live = live_lines(store, ok)
            if not screen:
                print("----", time.strftime("%H:%M:%S"))
                for ln in static + live:
                    print(ln if len(ln) <= 150 else f"{ln[:150]}...   [{len(ln)} chars]")
                print(f"largest message {max(len(x) for x in static + live)} chars, {len(static + live)} lines")
                if args.dump:
                    with open(args.dump, "w", encoding="utf-8") as f:
                        f.write("\n".join(static + live) + "\n")
                if args.once:
                    return
                await asyncio.sleep(600)
                continue
            if screen.service:
                if screen.fresh:
                    screen.fresh = False
                    sent.clear()
                    for ln in static:
                        await screen.send(ln)
                        await asyncio.sleep(0.15)
                for ln in live:
                    key = "\t".join(ln.split("\t")[:3 if ln.startswith(("field", "meta")) else 2])
                    if sent.get(key) != ln and await screen.send(ln):
                        sent[key] = ln
                        await asyncio.sleep(0.05)
            for _ in range(30):            # wake early when a background fetch lands
                await asyncio.sleep(1)
                if store.data.get("fetched") != shown:
                    break
            shown = store.data.get("fetched")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-wind.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--dump", help="with --print: also write every full line to this file")
    args = ap.parse_args()
    setup_logging("wind", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
