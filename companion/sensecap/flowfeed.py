"""Shared PC side for the firmwares built on firmware/flowfw.h (Ocean Currents, Jet Stream, Fronts, Swell, Smoke).

They work like Wind (wind.py): a set of regions, each drawn once as a base map (flowmap.py) and sent to the
screen, a coarse 16x14 grid of forecast points per region from Open-Meteo, and a handful of forecast steps. Only
the region on the screen is fetched, when it is first shown and then every few hours while it stays up; the
answers are cached per region in logs/<id>_cache.json and the hours shown are re-cut from the cache as time
passes. Each firmware module defines a Feed subclass: its regions, steps, what to fetch, and how a step becomes
the three bytes per node of a `field` line and the two text lines of a `meta` line.

Lines sent to the firmware's action (tab-separated), one call each:
  base    view  row  rle              map classes, run-length coded (see flowmap.py)
  places  view  x,y,side,home,name;...
  view    view  name
  slot    step  label                 "NOW  4 PM", "+6 H  10 PM", "+24 H  SAT 4 PM"
  field   view  step  hex             per node: three bytes, meaning set by the feed
  meta    view  step  line1  line2  class    class = colour of line1 on the firmware's ramp (0..7)
  info    status
The screen's View text sensor reports the region on screen ("v<index>"), so that one is fetched.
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
from .flowmap import WATER, View, base_lines, hexgrid, labels, places_line, raster
from .wind import Budget, line_key, where

MAP_H, CELL = 420, 30
GW, GH = 480 // CELL, MAP_H // CELL
N = GW * GH
MAX_VIEWS = 16
FORECAST = "https://api.open-meteo.com/v1/forecast"
MARINE = "https://marine-api.open-meteo.com/v1/marine"
AIR = "https://air-quality-api.open-meteo.com/v1/air-quality"
DIRS = ["N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"]
TAKEN = [(0, 0, 480, 28), (300, MAP_H - 34, 180, 34)]
RETRY = 600


class Region:
    """A view plus the point named on the bottom line. `wrap`: the view crosses the 180th meridian."""

    def __init__(self, view: View, home: tuple[str, float, float], wrap: bool = False):
        self.view, self.home, self.wrap = view, home, wrap


def view(name, lat, lon, half, places=None):
    return View(name, lat, lon, half, 480, MAP_H, places)


def dir_name(deg: float) -> str:
    return DIRS[int((deg % 360 + 11.25) // 22.5) % 16]


def nodes(v: View) -> list[tuple[float, float]]:
    return [v.latlon(CELL / 2 + CELL * i, CELL / 2 + CELL * j) for j in range(GH) for i in range(GW)]


def node_xy(i: int) -> tuple[float, float]:
    return CELL / 2 + CELL * (i % GW), CELL / 2 + CELL * (i // GW)


def wet_nodes(grid: np.ndarray) -> np.ndarray:
    """Per node: True when any pixel of its 30x30 cell is open water on the base map."""
    g = grid[:GH * CELL, :GW * CELL].reshape(GH, CELL, GW, CELL)
    return (g == WATER).any(axis=(1, 3)).reshape(-1)


def wet_centres(grid: np.ndarray) -> np.ndarray:
    """Per node: True when the node's own pixel is water (for picking maxima at sea)."""
    return np.array([grid[int(y), int(x)] == WATER for x, y in (node_xy(i) for i in range(N))])


def fill(a: np.ndarray, ok: np.ndarray, rounds: int = 40) -> np.ndarray:
    """Fills the nodes where `ok` is False (or the value is NaN) from their good neighbours, spreading inward,
    so particles near a coast keep moving smoothly. Nodes no good value reaches become 0."""
    g = np.where(ok & np.isfinite(a), a, np.nan).reshape(GH, GW).astype(np.float64)
    for _ in range(rounds):
        bad = np.isnan(g)
        if not bad.any():
            break
        p = np.pad(g, 1, constant_values=np.nan)
        stack = np.stack([p[1 + dy:GH + 1 + dy, 1 + dx:GW + 1 + dx]
                          for dy in (-1, 0, 1) for dx in (-1, 0, 1) if dx or dy])
        cnt = np.isfinite(stack).sum(axis=0)
        avg = np.where(cnt > 0, np.nansum(stack, axis=0) / np.maximum(cnt, 1), np.nan)
        g = np.where(bad, avg, g)
    return np.nan_to_num(g, nan=0.0).reshape(-1)


def wrap_lon(lon: float) -> float:
    return (lon + 180.0) % 360.0 - 180.0


async def om_fetch(http: httpx.AsyncClient, url: str, pts: list[tuple[float, float]], budget: Budget,
                   params: dict, keys: list[str], ua: str) -> dict:
    """One hourly series per point and key from an Open-Meteo API, 100 points a request: {"time": [...],
    key: [[point][hour]]}, missing values kept as None."""
    out: dict = {"time": None, **{k: [] for k in keys}}
    for a in range(0, len(pts), 100):
        chunk = pts[a:a + 100]
        await budget.take(len(chunk))
        r = await http.get(url, headers={"User-Agent": ua}, timeout=90, params={
            "latitude": ",".join(f"{la:.3f}" for la, _ in chunk),
            "longitude": ",".join(f"{wrap_lon(lo):.3f}" for _, lo in chunk),
            "hourly": ",".join(keys), "timeformat": "unixtime", **params})
        r.raise_for_status()
        js = r.json()
        for loc in js if isinstance(js, list) else [js]:
            h = loc["hourly"]
            out["time"] = out["time"] or h["time"]
            for k in keys:
                out[k].append(h.get(k) or [None] * len(h["time"]))
        await asyncio.sleep(1)
    return out


def arr(rows, k: int, n: int | None = None) -> np.ndarray:
    """Column k of a [point][hour] list as floats, None as NaN."""
    return np.array([r[k] if k < len(r) and r[k] is not None else np.nan for r in rows[:n]], dtype=np.float64)


def uv(speed: np.ndarray, deg: np.ndarray, towards: bool) -> tuple[np.ndarray, np.ndarray]:
    """East and north components of a speed and a compass direction ("from" for wind and waves, "towards"
    for currents)."""
    r = np.radians(deg)
    s = 1.0 if towards else -1.0
    return s * speed * np.sin(r), s * speed * np.cos(r)


def byte(a, lo=-127, hi=127, add=128) -> np.ndarray:
    return (np.clip(np.round(np.nan_to_num(a, nan=0.0)), lo, hi) + add).astype(np.uint8)


def classify(x: float, breaks) -> int:
    c = 0
    while c < len(breaks) and x >= breaks[c]:
        c += 1
    return c


def first_fit(opts: list[str], limit: int = 38) -> str:
    return next((o for o in opts if len(o) <= limit), opts[-1][:limit]).strip()


class Feed:
    """What one firmware shows. Subclasses set the class attributes and the three methods below."""
    id = ""                     # firmware id: host sensecap-<id>, action set_<id>, cache logs/<id>_cache.json
    regions: list[Region] = []
    steps = [0, 3, 6, 12, 24]
    hours = 30                  # hours fetched; the cache stays usable while it still covers the last step
    refresh = 3 * 3600
    ocean = False               # land nodes are filled from the sea and left out of maxima
    status = "OPEN-METEO"
    max_views = MAX_VIEWS       # FLOW_NV in the firmware

    def __init__(self):
        self.log = logging.getLogger(f"sensecap.{self.id}")
        self._grids: dict[int, np.ndarray] = {}

    @property
    def views(self) -> list[View]:
        return [r.view for r in self.regions]

    def grid_of(self, v: int) -> np.ndarray:
        if v not in self._grids:
            r = self.regions[v]
            self._grids[v] = raster(r.view, wrap=r.wrap)
        return self._grids[v]

    async def fetch(self, http: httpx.AsyncClient, pts: list[tuple[float, float]], budget: Budget) -> dict:
        """{"time": [...], key: [[point][hour]]} for the region's nodes plus its home point (last)."""
        raise NotImplementedError

    def field(self, v: int, g: dict[str, np.ndarray]) -> tuple:
        """Three uint8 arrays (one value per node) for a `field` line."""
        raise NotImplementedError

    def meta(self, v: int, g: dict[str, np.ndarray], home: dict[str, float]) -> tuple[str, str, int]:
        """Bottom lines and the colour class of the first."""
        raise NotImplementedError


class Store:
    """Per-region forecasts, keyed by region name: {"fetched", "time", <keys>}; the last point is the home."""

    def __init__(self, feed: Feed, load: bool = True):
        self.feed = feed
        self.cache = LOGS / f"{feed.id}_cache.json"
        self.data: dict[str, dict] = {}
        self.tried: dict[str, float] = {}
        if load:
            try:
                js = json.loads(self.cache.read_text())
                if js.get("version") == 1:
                    self.data = js["regions"]
            except (OSError, ValueError, AttributeError, KeyError):
                pass

    def name(self, v: int) -> str:
        return self.feed.regions[v].view.name

    def has(self, v: int) -> bool:
        return self.name(v) in self.data

    def fresh(self, v: int) -> bool:
        d = self.data.get(self.name(v))
        return bool(d) and time.time() - d.get("fetched", 0) < self.feed.refresh

    def usable(self, v: int) -> bool:
        try:
            return self.data[self.name(v)]["time"][-1] >= time.time() + self.feed.steps[-1] * 3600
        except (KeyError, IndexError, TypeError):
            return False

    def due(self, v: int) -> bool:
        return not self.fresh(v) and time.time() - self.tried.get(self.name(v), 0) > RETRY

    async def refresh(self, http: httpx.AsyncClient, v: int, budget: Budget) -> bool:
        r = self.feed.regions[v]
        self.tried[r.view.name] = time.time()
        try:
            d = await self.feed.fetch(http, nodes(r.view) + [r.home[1:]], budget)
            d["fetched"] = time.time()
            self.data[r.view.name] = d
            LOGS.mkdir(exist_ok=True)
            self.cache.write_text(json.dumps({"version": 1, "regions": self.data}))
            self.feed.log.info("fetched %s", r.view.name)
            return True
        except Exception as exc:
            self.feed.log.info("Open-Meteo unreachable (%s): %s", r.view.name, exc)
            return False

    def index(self, v: int, step: int) -> int:
        t = self.data[self.name(v)]["time"]
        h0 = max(0, min(len(t) - 1, int((time.time() - t[0] + 1800) // 3600)))
        return min(len(t) - 1, h0 + self.feed.steps[step])

    def epoch(self, v: int, step: int) -> int:
        return self.data[self.name(v)]["time"][self.index(v, step)]

    def grid(self, v: int, step: int) -> dict[str, np.ndarray]:
        d, k = self.data[self.name(v)], self.index(v, step)
        return {key: arr(rows, k, N) for key, rows in d.items() if isinstance(rows, list) and key != "time"}

    def home(self, v: int, step: int) -> dict[str, float]:
        d, k = self.data[self.name(v)], self.index(v, step)
        return {key: float(arr(rows[-1:], k)[0]) for key, rows in d.items()
                if isinstance(rows, list) and key != "time" and len(rows) > N}


def slot_label(hours: int, step: int, epoch: int) -> str:
    lt = time.localtime(epoch)
    hour = time.strftime("%I %p", lt).lstrip("0")
    if step == 0:
        return f"NOW  {hour}"
    day = "" if lt.tm_yday == time.localtime().tm_yday else time.strftime("%a ", lt).upper()
    return f"+{hours} H  {day}{hour}"


def field_line(feed: Feed, store: Store, v: int, step: int) -> str:
    return f"field\t{v}\t{step}\t{hexgrid(*feed.field(v, store.grid(v, step)))}"


def meta_line(feed: Feed, store: Store, v: int, step: int) -> str:
    l1, l2, c = feed.meta(v, store.grid(v, step), store.home(v, step))
    return f"meta\t{v}\t{step}\t{l1}\t{l2}\t{c}"


def static_lines(feed: Feed) -> list[str]:
    out = []
    for i, r in enumerate(feed.regions):
        out += base_lines(i, feed.grid_of(i))
        out.append(places_line(i, labels(r.view, TAKEN, home=r.home[0])))
        out.append(f"view\t{i}\t{r.view.name}")
    return out


def live_lines(feed: Feed, store: Store, shown: int, loading: bool = False) -> list[str]:
    out = []
    order = [shown] + [v for v in range(len(feed.regions)) if v != shown]
    have = [v for v in order if store.has(v)]
    if have:
        for s, h in enumerate(feed.steps):
            out.append(f"slot\t{s}\t{slot_label(h, s, store.epoch(have[0], s))}")
    for v in have:
        for s in range(len(feed.steps)):
            out.append(field_line(feed, store, v, s))
            out.append(meta_line(feed, store, v, s))
    if not store.has(shown):
        status = "WAITING" if loading else "NO DATA"
    else:
        status = feed.status if store.usable(shown) else "OLD DATA"
    out.append(f"info\t{status}")
    return out


def strongest(feed: Feed, v: int, values: np.ndarray) -> int:
    """Node with the largest value, at sea for ocean feeds."""
    a = np.nan_to_num(values.astype(np.float64), nan=-1e9)
    if feed.ocean:
        a = np.where(wet_centres(feed.grid_of(v)), a, -1e9)
    return int(np.argmax(a))


def where_node(feed: Feed, v: int, i: int) -> str:
    """'NEAR X' / '60 MI NE OF X' for a node. On ocean feeds a home point out at sea ("GULF STREAM") is left out
    of the places measured from."""
    x, y = node_xy(i)
    r = feed.regions[v]
    vw = r.view
    hx, hy = (int(c) for c in vw.px(r.home[1], r.home[2]))
    at_sea = 0 <= hx < vw.w and 0 <= hy < vw.h and feed.grid_of(v)[hy, hx] == WATER
    if feed.ocean and at_sea and vw.places is not None:
        vw = View(vw.name, vw.lat0, vw.lon0, vw.half, vw.w, vw.h, [p for p in vw.places if p[0] != r.home[0]])
    return where(vw, x, y)


class FlowScreen(Screen):
    """Screen that also follows the firmware's View text sensor ("v<index>": the region on screen)."""

    def __init__(self, feed: Feed, host: str):
        super().__init__(host, f"set_{feed.id}", f"sensecap-{feed.id}")
        self.feed = feed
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
                if 0 <= v < len(self.feed.regions) and v != self.shown:
                    self.shown = v
                    self.feed.log.info("on screen: %s", self.feed.regions[v].view.name)
                    self.changed.set()

        self.client.subscribe_states(on_state)
        self.feed.log.info("connected to screen%s", "" if self.service else f" (no {self.action} action)")
        self.connected.set()
        self.fresh = True
        self.changed.set()


async def run(feed: Feed, args):
    screen = None if args.print else FlowScreen(feed, args.host)
    if screen:
        await screen.start()
    store = Store(feed)
    budget = Budget()
    static = await asyncio.to_thread(static_lines, feed)
    sent: dict[str, str] = {}
    task = None
    async with httpx.AsyncClient() as http:
        while True:
            shown = screen.shown if screen else args.view
            if store.due(shown) and not (task and not task.done()):
                task = asyncio.create_task(store.refresh(http, shown, budget))
                if not screen:
                    await task
            live = live_lines(feed, store, shown, store.due(shown) or bool(task and not task.done()))
            if not screen:
                print("----", time.strftime("%H:%M:%S"))
                for ln in static + live:
                    if ln.startswith("base"):
                        continue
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
            screen.changed.clear()
            waiter = asyncio.ensure_future(screen.changed.wait())
            waits = [waiter] + ([task] if task and not task.done() else [])
            await asyncio.wait(waits, timeout=30, return_when=asyncio.FIRST_COMPLETED)
            waiter.cancel()


def main(feed: Feed):
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default=f"sensecap-{feed.id}.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--dump", help="with --print: also write every full line to this file")
    ap.add_argument("--view", type=int, default=0, help="with --print: the region to fetch")
    args = ap.parse_args()
    setup_logging(feed.id, console=not args.print)
    try:
        asyncio.run(run(feed, args))
    except KeyboardInterrupt:
        pass


def miles_between(v: View, i: int, j: int) -> float:
    (x0, y0), (x1, y1) = node_xy(i), node_xy(j)
    return math.hypot(x1 - x0, y1 - y0) / v.k
