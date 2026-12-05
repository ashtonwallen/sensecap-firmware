"""Feeds the Fishing Fleet firmware (fishing.yaml): recent apparent fishing effort from Global Fishing Watch.

Source: Global Fishing Watch API v3 (gateway.api.globalfishingwatch.org, GFW_API_TOKEN), non-commercial use,
"Powered by Global Fishing Watch". Fishing effort is estimated by GFW from AIS: hours a vessel spent apparently
fishing, per grid cell (0.01 degree for the close regions, 0.1 degree for the wide ones), by gear type. The public
data runs a few days (about 96 hours) behind, so every window here ends on the last day that has data, and the
screen shows those dates.

Per region, when it is first shown and then every 12 hours while it stays up (the data changes once a day):
  1. 4Wings report, public-global-fishing-effort, DAILY by GEARTYPE, last 35 days: the heat layers
  2. 4Wings report grouped by VESSEL_ID (whole region) for each window: the vessels, their gear and hours
  3. Events, public-global-fishing-events, for the 30-day window: where each listed vessel fished
That is about 5 requests per region per refresh against a limit of 50,000 a day. Answers are cached in
logs/fishing_cache/.

Windows: LAST DAY, 7 DAYS and 30 DAYS, each ending on the last day with data.
Gear classes: 1 trawlers, 2 dredges, 3 longlines, 4 pots and traps, 5 nets and seines, 6 other or unknown.

Lines sent to the `set_fishing` action (tab-separated):
  base     view  row  rle                 map classes (see flowmap.py)
  places   view  x,y,side,home,name;...
  grounds  view  x,y,name;...             fishing grounds, labelled on the water
  view     view  name  miles_per_px_x100
  sel      view                            the heat, vessel and event lines that follow are for this view
  win      w  label  dates                 "7 DAYS"  "NOV 25 - DEC 1"
  scale    w  h0_x100  hmax_x100            level L (1..15) stands for h0 * (exp(L / 15 * ln(1 + hmax / h0)) - 1)
  heat     w  class  row  rle              levels 0..15 in 2 px cells (240 x 210), '.' 0, 'A'..'O' 1..15
  meta     w  filter  line1  line2         filter 0 all gear, 1..6 one class
  ves      w  name|flag|class|hours|days;...   vessels, most hours first
  evs      w  vessel,x,y;...               fishing event positions of the listed vessels
  info     status                          "GLOBAL FISHING WATCH", "OLD DATA", "WAITING", "NO KEY", "NO DATA"
The screen's View text sensor reports the region on screen ("v<index>").

Run: uv run python -m sensecap.fishing [--host sensecap-fishing.local] [--print] [--once] [--view N] [--png out.png]
"""
import argparse
import asyncio
import datetime as dt
import json
import logging
import math
import re
import time

import httpx
import numpy as np

from . import LOGS
from .common import Screen, clean, setup_logging
from .flowmap import View, base_lines, labels, places_line, raster
from .keys import key

log = logging.getLogger("sensecap.fishing")

API = "https://gateway.api.globalfishingwatch.org/v3"
EFFORT = "public-global-fishing-effort:latest"
EVENTS = "public-global-fishing-events:latest"
CACHE = LOGS / "fishing_cache"
MAP_H, CELL = 420, 2
GW, GH = 480 // CELL, MAP_H // CELL
DAYS = 35
REFRESH = 12 * 3600
RETRY = 1800
WINDOWS = [("LAST DAY", 1), ("7 DAYS", 7), ("30 DAYS", 30)]
CLASSES = ["", "TRAWLERS", "DREDGES", "LONGLINES", "POTS AND TRAPS", "NETS AND SEINES", "OTHER GEAR"]
GEAR = {"trawlers": 1, "dredge_fishing": 2, "drifting_longlines": 3, "set_longlines": 3, "pots_and_traps": 4,
        "set_gillnets": 5, "driftnets": 5, "purse_seines": 5, "tuna_purse_seines": 5, "other_purse_seines": 5,
        "other_seines": 5, "seiners": 5, "gillnets": 5}
MAX_VESSELS = 40
MAX_EVENTS = 1500
TAKEN = [(0, 0, 230, 50), (270, 0, 210, 50), (0, MAP_H - 26, 480, 26)]


def gear_class(name: str | None) -> int:
    return GEAR.get((name or "").lower(), 6)


class Region:
    def __init__(self, view: View, grounds: list[tuple[str, float, float]], home: str = "PORTLAND"):
        self.view, self.grounds, self.home = view, grounds, home
        self.res = "HIGH" if view.half <= 160 else "LOW"


def _v(name, lat, lon, half, places=None):
    return View(name, lat, lon, half, 480, MAP_H, places)


GOM_GROUNDS = [("GEORGES BANK", 41.45, -67.55), ("JEFFREYS LEDGE", 42.85, -70.20), ("STELLWAGEN", 42.33, -70.30),
               ("CASHES LEDGE", 42.90, -68.95), ("PLATTS BANK", 43.17, -69.65), ("JORDAN BASIN", 43.55, -67.75),
               ("BROWNS BANK", 42.60, -65.95), ("GREAT SOUTH CHANNEL", 41.55, -69.30),
               ("WILKINSON BASIN", 42.45, -69.75), ("GEORGES BASIN", 42.35, -67.25),
               ("NANTUCKET SHOALS", 40.95, -69.75), ("GRAND MANAN", 44.55, -66.85)]
GOM_PORTS = [("PORTLAND", 43.661, -70.255), ("GLOUCESTER", 42.616, -70.662), ("NEW BEDFORD", 41.636, -70.934),
             ("ROCKLAND", 44.104, -69.109), ("BAR HARBOR", 44.388, -68.204), ("YARMOUTH NS", 43.837, -66.117),
             ("SAINT JOHN", 45.273, -66.063)]
REGIONS = [
    Region(_v("GULF OF MAINE", 42.70, -68.30, 150, GOM_PORTS), GOM_GROUNDS),
    Region(_v("MAINE COAST", 43.55, -69.30, 70), [
        ("JEFFREYS LEDGE", 42.95, -70.25), ("PLATTS BANK", 43.17, -69.65), ("CASCO BAY", 43.68, -70.05),
        ("PENOBSCOT BAY", 44.15, -68.90), ("MONHEGAN", 43.76, -69.32), ("TANTA", 43.40, -69.10),
        ("SAGADAHOC", 43.70, -69.80)]),
    Region(_v("GEORGES BANK", 41.55, -67.70, 95, [("CHATHAM", 41.682, -69.960), ("NANTUCKET", 41.283, -70.099),
                                                  ("YARMOUTH NS", 43.837, -66.117)]), [
        ("NORTHEAST PEAK", 41.85, -66.75), ("CULTIVATOR SHOAL", 41.60, -68.15), ("CORNER RISE", 40.45, -66.40),
        ("GREAT SOUTH CHANNEL", 41.40, -69.20), ("GEORGES BASIN", 42.30, -67.30), ("HAGUE LINE", 42.05, -67.00),
        ("SOUTH FLANK", 40.95, -67.40)]),
    Region(_v("S NEW ENGLAND", 40.95, -70.60, 125, [
        ("NEW BEDFORD", 41.636, -70.934), ("POINT JUDITH", 41.364, -71.481), ("MONTAUK", 41.036, -71.954),
        ("NANTUCKET", 41.283, -70.099), ("CHATHAM", 41.682, -69.960), ("PROVIDENCE", 41.824, -71.413),
        ("BOSTON", 42.360, -71.059), ("MARTHAS VINEYARD", 41.39, -70.62)]), [
        ("NANTUCKET SHOALS", 40.95, -69.75), ("COX LEDGE", 41.05, -71.10), ("HUDSON CANYON", 39.55, -72.40),
        ("GREAT SOUTH CHANNEL", 41.40, -69.20), ("SHELF EDGE", 39.90, -70.20)], "NEW BEDFORD"),
    Region(_v("GRAND BANKS", 45.80, -50.50, 330, [
        ("ST JOHN'S", 47.56, -52.71), ("ST PIERRE", 46.78, -56.17), ("HALIFAX", 44.65, -63.58),
        ("SYDNEY NS", 46.14, -60.19), ("GANDER", 48.95, -54.61)]), [
        ("GRAND BANK", 45.40, -50.80), ("FLEMISH CAP", 47.00, -45.00), ("TAIL OF THE BANK", 43.30, -50.30),
        ("NOSE OF THE BANK", 46.80, -48.30), ("GREEN BANK", 45.30, -55.00), ("ST PIERRE BANK", 45.80, -56.20),
        ("SABLE BANK", 43.80, -60.50), ("BANQUEREAU", 44.40, -58.20)], "ST JOHN'S"),
    Region(_v("NORTH SEA", 56.00, 3.00, 330, [
        ("ABERDEEN", 57.15, -2.09), ("BERGEN", 60.39, 5.32), ("ESBJERG", 55.47, 8.45), ("IJMUIDEN", 52.46, 4.61),
        ("PETERHEAD", 57.51, -1.78), ("HULL", 53.74, -0.33), ("SKAGEN", 57.72, 10.58), ("LERWICK", 60.15, -1.15),
        ("HANSTHOLM", 57.12, 8.62), ("LOWESTOFT", 52.48, 1.75)]), [
        ("DOGGER BANK", 54.80, 2.30), ("FISHER BANKS", 57.00, 5.50), ("FLADEN GROUND", 58.30, 0.50),
        ("SILVER PIT", 54.10, 1.40), ("GERMAN BIGHT", 54.30, 7.50), ("VIKING BANK", 60.10, 2.60),
        ("BROWN BANK", 52.60, 3.30), ("NORWEGIAN TRENCH", 58.40, 4.80)], "PETERHEAD"),
]
VIEWS = [r.view for r in REGIONS]


# ---- requests -------------------------------------------------------------------------------------
def _token() -> str | None:
    v = key("GFW_API_TOKEN")
    return v.split()[0] if v and v.split() else None


def _safe(exc: Exception) -> str:
    s = str(exc)
    t = _token()
    if t:
        s = s.replace(t, "...")
    return re.sub(r"Bearer\s+\S+", "Bearer ...", s)[:200]


def _poly(view: View) -> dict:
    s, w, n, e = view.bbox(pad=6)
    return {"type": "Polygon", "coordinates": [[[w, s], [e, s], [e, n], [w, n], [w, s]]]}


def _entries(js: dict) -> list:
    """4Wings report answer: the rows of the first dataset."""
    ent = js.get("entries") or []
    if ent and isinstance(ent[0], dict):
        vals = list(ent[0].values())
        return vals[0] if vals and isinstance(vals[0], list) else []
    return []


async def _report(http, hdr, view: View, params: dict) -> list:
    geo = {"type": "FeatureCollection", "features": [{"type": "Feature", "properties": {}, "geometry": _poly(view)}]}
    for attempt in range(4):
        r = await http.post(f"{API}/4wings/report", headers=hdr, timeout=180,
                            params={"datasets[0]": EFFORT, "format": "JSON", **params}, json={"geojson": geo})
        if r.status_code == 429 and attempt < 3:          # one report at a time per user: wait for ours
            await asyncio.sleep(15)
            continue
        r.raise_for_status()
        return _entries(r.json())
    return []


async def fetch_region(http: httpx.AsyncClient, token: str, r: Region) -> dict:
    hdr = {"Authorization": f"Bearer {token}"}
    end = dt.date.today() + dt.timedelta(days=1)
    start = end - dt.timedelta(days=DAYS)
    rows = await _report(http, hdr, r.view, {"spatial-resolution": r.res, "temporal-resolution": "DAILY",
                                             "group-by": "GEARTYPE", "date-range": f"{start},{end}"})
    cells = [[x["date"], x.get("geartype"), round(float(x["hours"]), 3), x["lat"], x["lon"]] for x in rows
             if x.get("hours")]
    last = max((c[0] for c in cells), default=None)
    out = {"fetched": time.time(), "res": r.res, "cells": cells, "last": last, "vessels": {}, "events": []}
    if not last:
        return out
    last_d = dt.date.fromisoformat(last)
    for wi, (_, days) in enumerate(WINDOWS):
        a, b = last_d - dt.timedelta(days=days - 1), last_d + dt.timedelta(days=1)
        vs = await _report(http, hdr, r.view, {"temporal-resolution": "ENTIRE", "group-by": "VESSEL_ID",
                                               "spatial-aggregation": "true", "date-range": f"{a},{b}"})
        out["vessels"][str(wi)] = [
            {"id": v.get("vesselId"), "name": clean(v.get("shipName") or v.get("mmsi") or "UNKNOWN", 24).upper(),
             "flag": (v.get("flag") or "").upper()[:3], "gear": (v.get("geartype") or "").lower(),
             "hours": round(float(v.get("hours") or 0), 1), "from": (v.get("entryTimestamp") or "")[:10],
             "to": (v.get("exitTimestamp") or "")[:10]}
            for v in sorted(vs, key=lambda v: -float(v.get("hours") or 0))[:MAX_VESSELS]]
    a = last_d - dt.timedelta(days=29)
    body = {"datasets": [EVENTS], "startDate": str(a), "endDate": str(last_d + dt.timedelta(days=1)),
            "geometry": _poly(r.view)}
    off = 0
    while off < MAX_EVENTS:
        resp = await http.post(f"{API}/events", headers=hdr, timeout=120, params={"offset": off, "limit": 500},
                               json=body)
        resp.raise_for_status()
        js = resp.json()
        for e in js.get("entries") or []:
            try:
                out["events"].append([e["vessel"]["id"], e["start"][:10], e["end"][:10], e["position"]["lat"],
                                      e["position"]["lon"]])
            except (KeyError, TypeError):
                continue
        nxt = js.get("nextOffset")
        if not nxt or nxt <= off or not js.get("entries"):
            break
        off = nxt
    return out


class Store:
    def __init__(self):
        self.data: dict[str, dict] = {}
        self.tried: dict[str, float] = {}
        self.token = _token()
        CACHE.mkdir(parents=True, exist_ok=True)
        for r in REGIONS:
            try:
                d = json.loads((CACHE / f"{_slug(r.view.name)}.json").read_text())
                if d.get("version") == 1:
                    self.data[r.view.name] = d
            except (OSError, ValueError):
                pass

    def has(self, v: int) -> bool:
        return bool(self.data.get(VIEWS[v].name, {}).get("last"))

    def due(self, v: int) -> bool:
        d = self.data.get(VIEWS[v].name)
        fresh = d and time.time() - d.get("fetched", 0) < REFRESH
        return bool(self.token) and not fresh and time.time() - self.tried.get(VIEWS[v].name, 0) > RETRY

    async def refresh(self, http, v: int) -> bool:
        r = REGIONS[v]
        self.tried[r.view.name] = time.time()
        try:
            d = await fetch_region(http, self.token, r)
            d["version"] = 1
            self.data[r.view.name] = d
            (CACHE / f"{_slug(r.view.name)}.json").write_text(json.dumps(d))
            log.info("GFW %s: %d cells to %s, %d vessels, %d events", r.view.name, len(d["cells"]), d["last"],
                     len(d["vessels"].get("1", [])), len(d["events"]))
            return True
        except Exception as exc:
            log.info("Global Fishing Watch unreachable (%s): %s", r.view.name, _safe(exc))
            return False


def _slug(s: str) -> str:
    return re.sub(r"[^a-z0-9]+", "_", s.lower()).strip("_")


# ---- layers ---------------------------------------------------------------------------------------
def window_dates(last: str, days: int) -> tuple[dt.date, dt.date]:
    b = dt.date.fromisoformat(last)
    return b - dt.timedelta(days=days - 1), b


def date_label(a: dt.date, b: dt.date) -> str:
    f = lambda d: d.strftime("%b ").upper() + str(d.day)
    if a == b:
        return f(b)
    if a.month == b.month:
        return f"{f(a)} - {b.day}"
    return f"{f(a)} - {f(b)}"


def grids(view: View, cells: list, res: str, a: dt.date, b: dt.date) -> np.ndarray:
    """Hours per 2 px map cell and gear class for one window: array [7, GH, GW] (index 0 unused). Each data cell is
    spread over the map cells its footprint covers."""
    g = np.zeros((7, GH, GW), dtype=np.float64)
    step = 0.01 if res == "HIGH" else 0.1
    lo, hi = a.isoformat(), b.isoformat()
    for date, gear, hours, lat, lon in cells:
        if not (lo <= date <= hi):
            continue
        x0, y0 = view.px(lat + step / 2, lon - step / 2)
        x1, y1 = view.px(lat - step / 2, lon + step / 2)
        i0, i1 = int(math.floor(x0 / CELL)), int(math.floor((x1 - 1e-6) / CELL))
        j0, j1 = int(math.floor(y0 / CELL)), int(math.floor((y1 - 1e-6) / CELL))
        i0, i1, j0, j1 = max(0, i0), min(GW - 1, i1), max(0, j0), min(GH - 1, j1)
        if i0 > i1 or j0 > j1:
            continue
        g[gear_class(gear), j0:j1 + 1, i0:i1 + 1] += hours / ((i1 - i0 + 1) * (j1 - j0 + 1))
    return g


def scale_for(g: np.ndarray) -> tuple[float, float]:
    """(h0, hmax) for the log levels: hmax near the top of the busiest cells, h0 a fiftieth of it."""
    tot = g[1:].sum(axis=0)
    nz = tot[tot > 0]
    if nz.size == 0:
        return 0.01, 1.0
    hmax = max(float(np.percentile(nz, 99)), 0.05)
    return hmax / 50, hmax


def levels(h: np.ndarray, h0: float, hmax: float, halo: int = 5) -> np.ndarray:
    """Log levels 0..15 per cell, plus a faint halo (a cell's busiest neighbour less `halo`) so thin tracks of
    effort stay visible on the screen."""
    from scipy.ndimage import maximum_filter
    lv = np.ceil(15 * np.log1p(h / h0) / math.log1p(hmax / h0))
    lv = np.clip(lv, 0, 15)
    lv[h <= 0] = 0
    if halo:
        lv = np.maximum(lv, maximum_filter(lv, size=3, mode="constant") - halo)
    return np.clip(lv, 0, 15).astype(np.uint8)


def hours_of(level: int, h0: float, hmax: float) -> float:
    return h0 * (math.exp(level / 15 * math.log1p(hmax / h0)) - 1) if level > 0 else 0.0


def rle_levels(a: np.ndarray) -> str:
    flat = a.reshape(-1)
    if not flat.any():
        return f"{flat.size}."
    change = np.flatnonzero(np.diff(flat)) + 1
    starts = np.concatenate([[0], change])
    ends = np.concatenate([change, [len(flat)]])
    out = []
    for s, t in zip(starts, ends):
        v = int(flat[s])
        c = "." if v == 0 else chr(64 + v)
        k = int(t - s)
        out.append(c if k == 1 else f"{k}{c}")
    return "".join(out)


def heat_lines(w: int, cls: int, lv: np.ndarray, limit: int = 20000) -> list[str]:
    out, row = [], 0
    while row < GH:
        n = GH - row
        while True:
            code = rle_levels(lv[row:row + n])
            if len(code) <= limit or n == 1:
                break
            n = max(1, n // 2)
        out.append(f"heat\t{w}\t{cls}\t{row}\t{code}")
        row += n
    return out


def fmt_hours(h: float) -> str:
    return f"{h:,.0f}" if h >= 10 else f"{h:.1f}"


def meta_lines(g: np.ndarray, vessels: list, flt: int) -> tuple[str, str]:
    tot = g[1:].sum()
    if flt:
        h = g[flt].sum()
        n = sum(1 for v in vessels if gear_class(v["gear"]) == flt)
        line1 = f"{fmt_hours(h)} H  {CLASSES[flt]}"
        share = f"{h / tot * 100:.0f}% OF ALL" if tot > 0 else ""
        line2 = f"{n} VESSEL{'S' if n != 1 else ''}  {share}" if n else share
        if h <= 0:
            line1, line2 = f"NO {CLASSES[flt]}", "IN THIS WINDOW"
        return line1, line2
    if tot <= 0:
        return "NO FISHING SEEN", "IN THIS WINDOW"
    line1 = f"{fmt_hours(tot)} FISHING HOURS"
    parts = sorted(((g[c].sum(), c) for c in range(1, 7)), reverse=True)
    share = "  ".join(f"{CLASSES[c].split()[0]} {h / tot * 100:.0f}%" for h, c in parts[:2] if h > 0)
    n = f"{len(vessels)}{'+' if len(vessels) >= MAX_VESSELS else ''} VESSELS"
    opts = [f"{n}  {share}", f"{n}  " + share.split("  ")[0], n]
    return line1, next(o for o in opts if len(o) <= 27)


def vessel_item(v: dict) -> str:
    try:
        days = date_label(dt.date.fromisoformat(v["from"]), dt.date.fromisoformat(v["to"]))
    except ValueError:
        days = ""
    name = clean(v["name"], 22).replace("|", "/").replace(";", ",")
    return f"{name}|{v['flag']}|{gear_class(v['gear'])}|{v['hours']:.0f}|{days}"


def region_lines(store: Store, v: int) -> list[str]:
    """Everything for the region on screen: windows, heat layers, strip lines, vessels and events."""
    r = REGIONS[v]
    d = store.data[r.view.name]
    out = [f"sel\t{v}"]
    by_vessel_events: dict[str, list] = {}
    for e in d["events"]:
        by_vessel_events.setdefault(e[0], []).append(e)
    for w, (name, days) in enumerate(WINDOWS):
        a, b = window_dates(d["last"], days)
        out.append(f"win\t{w}\t{name}\t{date_label(a, b)}")
        g = grids(r.view, d["cells"], d["res"], a, b)
        h0, hmax = scale_for(g)
        out.append(f"scale\t{w}\t{round(h0 * 100)}\t{round(hmax * 100)}")
        for c in range(1, 7):
            out += heat_lines(w, c, levels(g[c], h0, hmax))
        vessels = d["vessels"].get(str(w), [])
        for flt in range(7):
            out.append("meta\t%d\t%d\t%s\t%s" % ((w, flt) + meta_lines(g, vessels, flt)))
        out.append(f"ves\t{w}\t" + ";".join(vessel_item(x) for x in vessels))
        evs = []
        lo, hi = a.isoformat(), b.isoformat()
        for i, x in enumerate(vessels):
            for _, s, e, la, lo_ in by_vessel_events.get(x["id"], []):
                if e >= lo and s <= hi:
                    px_, py_ = r.view.px(la, lo_)
                    if 0 <= px_ < 480 and 0 <= py_ < MAP_H:
                        evs.append(f"{i},{int(px_)},{int(py_)}")
        out.append(f"evs\t{w}\t" + ";".join(evs[:600]))
    return out


def grounds_line(v: int) -> str:
    r = REGIONS[v]
    items = []
    for name, la, lo in r.grounds:
        x, y = r.view.px(la, lo)
        w = len(name) * 6 * 1
        if 4 + w / 2 < x < 476 - w / 2 and 54 < y < MAP_H - 34:
            items.append(f"{int(x)},{int(y)},{name}")
    return f"grounds\t{v}\t" + ";".join(items)


def static_lines() -> list[str]:
    out = []
    for i, r in enumerate(REGIONS):
        v = r.view
        taken = list(TAKEN)
        for name, la, lo in r.grounds:          # keep town names off the ground names
            x, y = v.px(la, lo)
            taken.append((int(x - len(name) * 3 - 4), int(y - 6), len(name) * 6 + 8, 12))
        out += base_lines(i, raster(v))
        out.append(places_line(i, labels(v, taken, home=r.home)))
        out.append(grounds_line(i))
        out.append(f"view\t{i}\t{v.name}\t{round(100 / v.k)}")
    return out


def status(store: Store, shown: int, loading: bool) -> str:
    if not store.token:
        return "NO KEY"
    if not store.has(shown):
        return "WAITING" if loading else "NO DATA"
    d = store.data[VIEWS[shown].name]
    return "GLOBAL FISHING WATCH" if time.time() - d["fetched"] < 3 * 86400 else "OLD DATA"


class FishScreen(Screen):
    def __init__(self, *a):
        super().__init__(*a)
        self.fresh = False
        self.shown = 0
        self.changed = asyncio.Event()

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        k = next((e.key for e in entities if isinstance(e, TextSensorInfo) and e.object_id == "view"), None)

        def on_state(st):
            if isinstance(st, TextSensorState) and st.key == k and not st.missing_state:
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
    screen = None if args.print else FishScreen(args.host, "set_fishing", "sensecap-fishing")
    if screen:
        await screen.start()
    store = Store()
    static = await asyncio.to_thread(static_lines)
    task = None
    sent_region: tuple | None = None
    async with httpx.AsyncClient(headers={"User-Agent": "sensecap-fishing/0.1"}) as http:
        while True:
            shown = screen.shown if screen else args.view
            if store.due(shown) and not (task and not task.done()):
                task = asyncio.create_task(store.refresh(http, shown))
                if not screen:
                    await task
            loading = bool(task and not task.done())
            info = f"info\t{status(store, shown, loading)}"
            if not screen:
                lines = static + (await asyncio.to_thread(region_lines, store, shown) if store.has(shown) else [])
                lines.append(info)
                print("----", time.strftime("%H:%M:%S"))
                for ln in lines:
                    print(ln if len(ln) <= 160 else f"{ln[:160]}...   [{len(ln)} chars]")
                print(f"largest message {max(len(x) for x in lines)} chars, {len(lines)} lines,"
                      f" {sum(len(x) for x in lines if not x.startswith('base'))} chars besides the maps")
                if args.png:
                    from .fishing_preview import render
                    render(lines, args.view, args.png, window=args.window, flt=args.filter, vessel=args.vessel,
                           listing=args.list)
                    print("preview:", args.png)
                if args.once:
                    return
                await asyncio.sleep(3600)
                continue
            if screen.service:
                if screen.fresh:
                    screen.fresh, sent_region = False, None
                    for ln in static:
                        await screen.send(ln)
                        await asyncio.sleep(0.15)
                key_now = (shown, store.data.get(VIEWS[shown].name, {}).get("fetched"))
                if store.has(shown) and key_now != sent_region:
                    for ln in await asyncio.to_thread(region_lines, store, shown):
                        await screen.send(ln)
                        await asyncio.sleep(0.05)
                    sent_region = key_now
                await screen.send(info)
            screen.changed.clear()
            waiter = asyncio.ensure_future(screen.changed.wait())
            waits = [waiter] + ([task] if task and not task.done() else [])
            await asyncio.wait(waits, timeout=120, return_when=asyncio.FIRST_COMPLETED)
            waiter.cancel()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-fishing.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--view", type=int, default=0, help="with --print: the region to fetch")
    ap.add_argument("--png", help="with --print: also draw what the screen would show into this PNG")
    ap.add_argument("--window", type=int, default=1, help="with --png: 0 last day, 1 seven days, 2 thirty days")
    ap.add_argument("--filter", type=int, default=0, help="with --png: gear class shown (0 all)")
    ap.add_argument("--vessel", type=int, default=-1, help="with --png: the vessel whose card is open")
    ap.add_argument("--list", action="store_true", help="with --png: the vessel list")
    args = ap.parse_args()
    setup_logging("fishing", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
