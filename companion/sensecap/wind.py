"""Feeds the Wind firmware (wind.yaml): the 10 m wind field over a set of regions, from Maine to Alaska.

Source (free, no key): Open-Meteo forecast API (open-meteo.com), hourly wind speed, direction and gusts at
10 m. Open-Meteo data is CC BY 4.0 and the free API is for non-commercial use, under 10,000 calls a day; a
request for many points counts once per point, so each region is a coarse 16x14 grid (224 points). Only the
region on the screen is fetched, when it is first shown and then every three hours while it stays up: about
1,800 point-calls a day on one region, a few hundred more for each other region looked at. The answers are
cached per region in logs/wind_cache.json, and the hours shown are re-cut from the cache as time passes.

Regions (flat projection, see flowmap.py; base maps are drawn here and sent to the screen): see REGIONS.
Forecast steps: now, +3, +6, +12, +24 hours (times are the PC's local time).

Lines sent to the `set_wind` action (tab-separated), one call each:
  base    view  row  rle              map classes, run-length coded, whole rows (see flowmap.py)
  places  view  x,y,side,home,name;...
  view    view  name
  slot    step  label                 "NOW 4 PM", "+6 H  10 PM", "+24 H  SAT 4 PM"
  field   view  step  hex             per node: east mph + 128, north mph + 128, gust mph (two hex chars each)
  meta    view  step  line1  line2    "PORTLAND 12 MPH SW G 25" / "STRONGEST 48 MPH 180 MI SE OF HALIFAX"
  info    status                      "OPEN-METEO", "OLD DATA", "WAITING" (first fetch pending) or "NO DATA"
The screen's View text sensor reports the region on screen ("v<index>"), so that one is fetched.

Run: uv run python -m sensecap.wind [--host sensecap-wind.local] [--print] [--once] [--view N] [--dump lines.txt]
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

UA = {"User-Agent": "sensecap-wind/0.2"}
API = "https://api.open-meteo.com/v1/forecast"
CACHE = LOGS / "wind_cache.json"
MAP_H, CELL = 420, 30
GW, GH = 480 // CELL, MAP_H // CELL
MAX_VIEWS = 16                    # slots in the firmware (FLOW_NV in wind.h)


class Region:
    """A view plus the point named on the bottom line ("PORTLAND 12 MPH SW")."""

    def __init__(self, view: View, home: tuple[str, float, float]):
        self.view, self.home = view, home


def _v(name, lat, lon, half, places=None):
    return View(name, lat, lon, half, 480, MAP_H, places)


PORTLAND = ("PORTLAND", 43.66, -70.26)
REGIONS = [
    Region(_v("150 MI", 43.66, -70.26, 150), PORTLAND),
    Region(_v("NORTHEAST", 43.66, -70.26, 400), PORTLAND),
    Region(_v("N ATLANTIC", 42.0, -62.0, 1300), PORTLAND),
    Region(_v("BANGOR", 44.80, -68.78, 100), ("BANGOR", 44.801, -68.778)),
    Region(_v("BURLINGTON", 44.48, -73.21, 100, [
        ("BURLINGTON", 44.476, -73.212), ("PLATTSBURGH", 44.70, -73.45), ("MONTPELIER", 44.26, -72.58),
        ("ST ALBANS", 44.81, -73.08), ("MIDDLEBURY", 44.02, -73.17), ("STOWE", 44.47, -72.69),
        ("LAKE PLACID", 44.28, -73.98), ("MONTREAL", 45.50, -73.57), ("RUTLAND", 43.61, -72.97),
        ("ST-JEAN", 45.31, -73.26), ("ST JOHNSBURY", 44.42, -72.02), ("NEWPORT VT", 44.94, -72.21)]),
        ("BURLINGTON", 44.476, -73.212)),
    Region(_v("MT WASHINGTON", 44.27, -71.30, 45), ("MT WASHINGTON", 44.270, -71.303)),
    Region(_v("GREAT LAKES", 45.0, -84.5, 450, [
        ("BUFFALO", 42.89, -78.88), ("CHICAGO", 41.88, -87.63), ("DETROIT", 42.33, -83.05),
        ("TORONTO", 43.65, -79.38), ("CLEVELAND", 41.50, -81.69), ("MILWAUKEE", 43.04, -87.91),
        ("SAULT STE MARIE", 46.50, -84.35), ("THUNDER BAY", 48.38, -89.25), ("DULUTH", 46.79, -92.10),
        ("MARQUETTE", 46.54, -87.40), ("TRAVERSE CITY", 44.76, -85.62), ("GREEN BAY", 44.51, -88.01),
        ("SUDBURY", 46.49, -80.99), ("ERIE", 42.13, -80.09)]), ("BUFFALO", 42.89, -78.88)),
    Region(_v("NEWFOUNDLAND", 48.5, -59.0, 400, [
        ("ST JOHN'S", 47.56, -52.71), ("CORNER BROOK", 48.95, -57.95), ("GANDER", 48.95, -54.61),
        ("SYDNEY NS", 46.14, -60.19), ("HALIFAX", 44.65, -63.58), ("SEPT-ILES", 50.21, -66.38),
        ("GASPE", 48.83, -64.48), ("GOOSE BAY", 53.32, -60.42), ("BLANC-SABLON", 51.43, -57.13),
        ("CHARLOTTETOWN", 46.24, -63.13), ("MAGDALEN IS", 47.38, -61.86), ("SABLE ISLAND", 43.93, -59.91)]),
        ("ST JOHN'S", 47.56, -52.71)),
    Region(_v("HUDSON BAY", 59.0, -84.0, 600, [
        ("CHURCHILL", 58.77, -94.17), ("IQALUIT", 63.75, -68.52), ("RANKIN INLET", 62.81, -92.09),
        ("MOOSONEE", 51.27, -80.64), ("INUKJUAK", 58.45, -78.10), ("CORAL HARBOUR", 64.14, -83.16),
        ("KUUJJUARAPIK", 55.28, -77.75), ("ARVIAT", 61.11, -94.06), ("THOMPSON", 55.74, -97.86)]),
        ("CHURCHILL", 58.77, -94.17)),
    Region(_v("PRAIRIES", 51.0, -109.0, 400, [
        ("LETHBRIDGE", 49.69, -112.84), ("CALGARY", 51.05, -114.07), ("EDMONTON", 53.55, -113.49),
        ("REGINA", 50.45, -104.62), ("SASKATOON", 52.13, -106.67), ("MEDICINE HAT", 50.04, -110.68),
        ("BANFF", 51.18, -115.57), ("GREAT FALLS", 47.50, -111.30), ("MINOT", 48.23, -101.30),
        ("BILLINGS", 45.78, -108.50), ("BRANDON", 49.85, -99.95)]), ("LETHBRIDGE", 49.69, -112.84)),
    Region(_v("WYOMING", 42.8, -107.5, 300, [
        ("CASPER", 42.87, -106.31), ("CHEYENNE", 41.14, -104.82), ("LARAMIE", 41.31, -105.59),
        ("ROCK SPRINGS", 41.59, -109.20), ("CODY", 44.53, -109.06), ("JACKSON", 43.48, -110.76),
        ("DENVER", 39.74, -104.99), ("BILLINGS", 45.78, -108.50), ("RAPID CITY", 44.08, -103.23),
        ("SALT LAKE CITY", 40.76, -111.89), ("RAWLINS", 41.79, -107.24)]), ("CASPER", 42.87, -106.31)),
    Region(_v("PACIFIC NW", 46.3, -122.0, 250, [
        ("HOOD RIVER", 45.71, -121.52), ("SEATTLE", 47.61, -122.33), ("PORTLAND OR", 45.52, -122.68),
        ("ASTORIA", 46.19, -123.83), ("VANCOUVER", 49.28, -123.12), ("VICTORIA", 48.43, -123.37),
        ("YAKIMA", 46.60, -120.51), ("SPOKANE", 47.66, -117.43), ("EUGENE", 44.05, -123.09),
        ("BEND", 44.06, -121.31), ("NEWPORT", 44.64, -124.05), ("ABERDEEN", 46.98, -123.82),
        ("MT RAINIER", 46.85, -121.76)]), ("HOOD RIVER", 45.71, -121.52)),
    Region(_v("SF BAY", 37.6, -122.3, 150, [
        ("SAN FRANCISCO", 37.77, -122.42), ("SAN JOSE", 37.34, -121.89), ("SACRAMENTO", 38.58, -121.49),
        ("MONTEREY", 36.60, -121.89), ("SANTA CRUZ", 36.97, -122.03), ("PT REYES", 38.07, -122.88),
        ("OAKLAND", 37.80, -122.27), ("NAPA", 38.30, -122.29), ("STOCKTON", 37.96, -121.29),
        ("FARALLONES", 37.70, -123.00)]), ("SAN FRANCISCO", 37.77, -122.42)),
    Region(_v("SO CAL", 34.0, -118.2, 180, [
        ("LOS ANGELES", 34.05, -118.24), ("SAN DIEGO", 32.72, -117.16), ("SANTA BARBARA", 34.42, -119.70),
        ("PALM SPRINGS", 33.83, -116.55), ("SAN BERNARDINO", 34.11, -117.29), ("BAKERSFIELD", 35.37, -119.02),
        ("LANCASTER", 34.70, -118.14), ("TIJUANA", 32.51, -117.04), ("CATALINA", 33.39, -118.42),
        ("VENTURA", 34.27, -119.23), ("TEHACHAPI", 35.13, -118.45)]), ("LOS ANGELES", 34.05, -118.24)),
    Region(_v("ALASKA", 61.5, -151.0, 800, [
        ("ANCHORAGE", 61.22, -149.90), ("FAIRBANKS", 64.84, -147.72), ("JUNEAU", 58.30, -134.42),
        ("NOME", 64.50, -165.41), ("BETHEL", 60.79, -161.76), ("KODIAK", 57.79, -152.41),
        ("DUTCH HARBOR", 53.89, -166.54), ("KOTZEBUE", 66.90, -162.60), ("PRUDHOE BAY", 70.25, -148.34),
        ("VALDEZ", 61.13, -146.35), ("KING SALMON", 58.69, -156.66), ("WHITEHORSE", 60.72, -135.06),
        ("SITKA", 57.05, -135.33)]), ("ANCHORAGE", 61.22, -149.90)),
    Region(_v("ANCHORAGE", 61.2, -150.0, 200, [
        ("ANCHORAGE", 61.22, -149.90), ("WASILLA", 61.58, -149.44), ("TALKEETNA", 62.32, -150.11),
        ("SEWARD", 60.10, -149.44), ("HOMER", 59.64, -151.55), ("KENAI", 60.55, -151.26),
        ("VALDEZ", 61.13, -146.35), ("WHITTIER", 60.77, -148.68), ("GLENNALLEN", 62.11, -145.55),
        ("DENALI", 63.07, -151.00)]), ("ANCHORAGE", 61.22, -149.90)),
]
assert len(REGIONS) <= MAX_VIEWS
VIEWS = [r.view for r in REGIONS]
STEPS = [0, 3, 6, 12, 24]
HOURS = 28
REFRESH = 3 * 3600
RETRY = 600
PER_MINUTE = 500                  # point-calls; Open-Meteo allows 600 a minute
DIRS = ["N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"]
# boxes the firmware keeps for its own text: status line, legend
TAKEN = [(0, 0, 480, 28), (300, MAP_H - 34, 180, 34)]


def nodes(view: View) -> list[tuple[float, float]]:
    return [view.latlon(CELL / 2 + CELL * i, CELL / 2 + CELL * j) for j in range(GH) for i in range(GW)]


class Budget:
    """Keeps the point-calls of the last minute under PER_MINUTE."""

    def __init__(self):
        self.calls: list[tuple[float, int]] = []

    async def take(self, n: int):
        while True:
            now = time.time()
            self.calls = [(t, k) for t, k in self.calls if now - t < 60]
            if sum(k for _, k in self.calls) + n <= PER_MINUTE or not self.calls:
                self.calls.append((now, n))
                return
            await asyncio.sleep(max(1.0, 60 - (now - self.calls[0][0])))


async def fetch_points(http: httpx.AsyncClient, pts: list[tuple[float, float]], budget: Budget) -> dict:
    """Hourly speed, direction and gust for each point: arrays [point][hour], plus the hour epochs."""
    out = {"time": None, "spd": [], "dir": [], "gust": []}
    for a in range(0, len(pts), 100):
        chunk = pts[a:a + 100]
        await budget.take(len(chunk))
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
    """Per-region forecasts, keyed by region name: {"fetched", "time", "spd", "dir", "gust"}; the last point of
    each is the region's home point."""

    def __init__(self):
        self.data: dict[str, dict] = {}
        self.tried: dict[str, float] = {}
        try:
            js = json.loads(CACHE.read_text())
            if js.get("version") == 2:
                self.data = js["regions"]
        except (OSError, ValueError, AttributeError, KeyError):
            pass

    def has(self, v: int) -> bool:
        return VIEWS[v].name in self.data

    def fresh(self, v: int) -> bool:
        d = self.data.get(VIEWS[v].name)
        return bool(d) and time.time() - d.get("fetched", 0) < REFRESH

    def usable(self, v: int) -> bool:
        """True while the region's cache still reaches 20 hours ahead of now."""
        try:
            return self.data[VIEWS[v].name]["time"][-1] >= time.time() + 20 * 3600
        except (KeyError, IndexError, TypeError):
            return False

    def due(self, v: int) -> bool:
        return not self.fresh(v) and time.time() - self.tried.get(VIEWS[v].name, 0) > RETRY

    async def refresh(self, http: httpx.AsyncClient, v: int, budget: Budget) -> bool:
        r = REGIONS[v]
        self.tried[r.view.name] = time.time()
        try:
            d = await fetch_points(http, nodes(r.view) + [r.home[1:]], budget)
            d["fetched"] = time.time()
            self.data[r.view.name] = d
            LOGS.mkdir(exist_ok=True)
            CACHE.write_text(json.dumps({"version": 2, "regions": self.data}))
            log.info("wind field fetched: %s, %d points", r.view.name, len(d["spd"]))
            return True
        except Exception as exc:
            log.info("Open-Meteo unreachable (%s): %s", r.view.name, exc)
            return False

    def hour0(self, v: int) -> int:
        """Index of the current hour in the region's cached series."""
        t = self.data[VIEWS[v].name]["time"]
        return max(0, min(len(t) - 1, int((time.time() - t[0] + 1800) // 3600)))

    def grid(self, v: int, step: int):
        """(speed, from-direction, gust) arrays for the nodes of a view at a forecast step, and the epoch."""
        d = self.data[VIEWS[v].name]
        k = min(len(d["time"]) - 1, self.hour0(v) + STEPS[step])
        n = GW * GH
        col = lambda key: np.array([row[k] for row in d[key][:n]], dtype=np.float32)
        return col("spd"), col("dir"), col("gust"), d["time"][k]

    def home(self, v: int, step: int):
        d = self.data[VIEWS[v].name]
        k = min(len(d["time"]) - 1, self.hour0(v) + STEPS[step])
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
    if view.places is not None:
        cands = view.places
    else:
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
    hs, hd, hg = store.home(v, step)
    home = REGIONS[v].home[0]
    name = DIRS[int((hd + 11.25) // 22.5) % 16]
    line1 = f"{home} {hs:.0f} MPH {name}" if hs >= 1 else f"{home} CALM"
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
    for i, r in enumerate(REGIONS):
        v = r.view
        out += base_lines(i, raster(v))
        out.append(places_line(i, labels(v, TAKEN, home=r.home[0])))
        out.append(f"view\t{i}\t{v.name}")
    return out


def live_lines(store: Store, shown: int, loading: bool = False) -> list[str]:
    """Slot labels from the region on screen, then every cached region's fields and lines (on screen first).
    loading: a fetch for the region on screen is pending, so an empty region shows WAITING, not NO DATA."""
    out = []
    order = [shown] + [v for v in range(len(REGIONS)) if v != shown]
    have = [v for v in order if store.has(v)]
    if have:
        for s in range(len(STEPS)):
            out.append(f"slot\t{s}\t{slot_label(s, store.grid(have[0], s)[3])}")
    for v in have:
        for s in range(len(STEPS)):
            out.append(field_line(store, v, s))
            out.append("meta\t%d\t%d\t%s\t%s" % ((v, s) + meta_lines(store, v, s)))
    if not store.has(shown):
        status = "WAITING" if loading else "NO DATA"
    else:
        status = "OPEN-METEO" if store.usable(shown) else "OLD DATA"
    out.append(f"info\t{status}")
    return out


def line_key(ln: str) -> str:
    """What a line updates on the screen, so an unchanged line isn't sent again: "field\t3\t0", "slot\t2", "info"
    (the status is a single value, so its key must not include it)."""
    f = ln.split("\t")
    return "\t".join(f[:3 if f[0] in ("field", "meta") else 1 if f[0] == "info" else 2])


class WindScreen(Screen):
    """Screen that also follows the firmware's View text sensor ("v<index>": the region on screen)."""

    def __init__(self, *a):
        super().__init__(*a)
        self.fresh = False
        self.shown = 0
        self.changed = asyncio.Event()

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        key = next((e.key for e in entities if isinstance(e, TextSensorInfo) and e.object_id == "view"), None)

        def on_state(st):
            if isinstance(st, TextSensorState) and st.key == key and not st.missing_state:
                try:
                    v = int(st.state.lstrip("v"))
                except ValueError:
                    return
                if 0 <= v < len(REGIONS) and v != self.shown:
                    self.shown = v
                    log.info("on screen: %s", VIEWS[v].name)
                    self.changed.set()

        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else f" (no {self.action} action: other firmware?)")
        self.connected.set()
        self.fresh = True
        self.changed.set()


async def run(args):
    screen = None if args.print else WindScreen(args.host, "set_wind", "sensecap-wind")
    if screen:
        await screen.start()
    store = Store()
    budget = Budget()
    static = await asyncio.to_thread(static_lines)
    sent: dict[str, str] = {}
    task = None
    async with httpx.AsyncClient() as http:
        while True:
            shown = screen.shown if screen else args.view
            # fetch the region on screen in the background, so the screen keeps what it has meanwhile
            if store.due(shown) and not (task and not task.done()):
                task = asyncio.create_task(store.refresh(http, shown, budget))
                if not screen:
                    await task
            live = live_lines(store, shown, store.due(shown) or bool(task and not task.done()))
            if not screen:
                print("----", time.strftime("%H:%M:%S"))
                for ln in static + live:
                    print(ln if len(ln) <= 150 else f"{ln[:150]}...   [{len(ln)} chars]")
                print(f"largest message {max(len(x) for x in static + live)} chars, {len(static + live)} lines,"
                      f" {sum(len(x) for x in static)} chars of maps")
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
                    key = line_key(ln)
                    if sent.get(key) != ln and await screen.send(ln):
                        sent[key] = ln
                        await asyncio.sleep(0.05)
            # wake on a new region on screen, a finished fetch, or after 30 s
            screen.changed.clear()
            waiter = asyncio.ensure_future(screen.changed.wait())
            waits = [waiter] + ([task] if task and not task.done() else [])
            await asyncio.wait(waits, timeout=30, return_when=asyncio.FIRST_COMPLETED)
            waiter.cancel()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-wind.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--dump", help="with --print: also write every full line to this file")
    ap.add_argument("--view", type=int, default=0, help="with --print: the region to fetch")
    args = ap.parse_args()
    setup_logging("wind", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
