"""Feeds the Air Quality firmware (airquality.yaml): PM2.5 from PurpleAir sensors and official AirNow monitors.

Sources:
  PurpleAir (api.purpleair.com, PURPLEAIR_API_KEY): outdoor sensors in the region's box. PurpleAir charges points
    per field and per sensor returned, so the data call asks for four fields only (pm2.5_cf_1_a, pm2.5_cf_1_b,
    humidity, last_seen) and names and positions come from a separate call once a day. The home region is polled
    every 10 minutes; another region only while it is on screen, at an interval that keeps the estimated spend
    under POINTS_PER_DAY (default 30,000; AIRQ_POINTS_PER_DAY overrides). Readings are corrected with the US EPA
    formula for PurpleAir (Barkjohn et al. 2021, extended for smoke in 2022): cf_1 averaged over the two channels,
    channels that disagree are dropped.
  AirNow (airnowapi.org, AIRNOW_API_KEY): hourly NowCast PM2.5 and ozone with their AQI from official monitors,
    including temporary smoke monitors, every 20 minutes for the home region and the region on screen.
AQI: US EPA breakpoints as revised in 2024 (Good is 0-9.0 ug/m3).

History: every poll is kept for seven hours (logs/airquality_cache.json), so the screen can step back to 1, 2, 3
and 6 hours ago. Sensors closer than 7 px on the map are merged into one dot (median).

Lines sent to the `set_airquality` action (tab-separated), one call each:
  base    view  row  rle               map classes (see flowmap.py)
  places  view  x,y,side,home,name;...
  view    view  name
  step    view  step  label            "NOW  4:10 PM", "2 H AGO  2:10 PM"
  pts     view  x,y,kind,n,name;...    kind 0 PurpleAir, 1 AirNow; n sensors merged
  det     view  text;text;...          one detail line per dot
  val     view  step  hex              per dot: PM2.5 x10 (4 hex, FFFF none), AQI (3 hex, FFF none)
  aqi     view  step  aqi  param  site official AQI at the AirNow monitor nearest the region's home point
  meta    view  step  line1  line2
  info    status                       "PURPLEAIR AIRNOW", "AIRNOW ONLY", "OLD DATA", "WAITING", "NO KEY", "NO DATA"
The screen's View text sensor reports the region on screen ("v<index>").

Run: uv run python -m sensecap.airquality [--host sensecap-airquality.local] [--print] [--once] [--view N]
     [--png preview.png]
"""
import argparse
import asyncio
import datetime as dt
import json
import logging
import math
import os
import re
import statistics
import time

import httpx

from . import LOGS
from .common import Screen, clean, setup_logging
from .flowmap import View, base_lines, labels, places_line, raster
from .keys import key
from .wxmap import PLACES, bearing_name

log = logging.getLogger("sensecap.airquality")

PA_API = "https://api.purpleair.com/v1/sensors"
AN_API = "https://www.airnowapi.org/aq/data/"
CACHE = LOGS / "airquality_cache.json"
MAP_H = 420
MAX_DOTS = 360                      # MAXD in airquality.h
STEPS = [0, 1, 2, 3, 6]             # hours ago
KEEP = 7 * 3600 + 1800
PA_EVERY = 600                      # never more often than this, any region
AN_EVERY = 1200
REGISTRY_EVERY = 86400            # the home region's names and positions; other regions weekly
REGISTRY_WIDE = 7 * 86400
POINTS_PER_DAY = int(os.environ.get("AIRQ_POINTS_PER_DAY", "30000"))
DATA_FIELDS = "pm2.5_cf_1_a,pm2.5_cf_1_b,humidity,last_seen"
REG_FIELDS = "name,latitude,longitude"
# boxes the firmware keeps for its own text: official AQI, region and time, legend
TAKEN = [(0, 0, 250, 86), (290, 0, 190, 64), (290, MAP_H - 34, 190, 34)]


def _v(name, lat, lon, half, places=None):
    return View(name, lat, lon, half, 480, MAP_H, places)


class Region:
    def __init__(self, view: View, home: tuple[str, float, float]):
        self.view, self.home = view, home


PORTLAND = ("PORTLAND", 43.661, -70.255)
REGIONS = [
    Region(_v("SOUTHERN MAINE", 43.62, -70.40, 42), PORTLAND),
    Region(_v("MAINE", 44.95, -69.20, 175), ("PORTLAND", 43.661, -70.255)),
    Region(_v("NEW ENGLAND", 43.10, -71.20, 270), ("BOSTON", 42.360, -71.059)),
    Region(_v("BOSTON", 42.36, -71.10, 28, [
        ("BOSTON", 42.360, -71.059), ("CAMBRIDGE", 42.373, -71.110), ("QUINCY", 42.253, -71.002),
        ("LYNN", 42.467, -70.949), ("NEWTON", 42.337, -71.209), ("WALTHAM", 42.376, -71.236),
        ("SALEM", 42.519, -70.897), ("BRAINTREE", 42.207, -71.000), ("DEDHAM", 42.242, -71.166),
        ("WOBURN", 42.479, -71.152), ("FRAMINGHAM", 42.279, -71.416), ("HULL", 42.302, -70.908)]),
        ("BOSTON", 42.360, -71.059)),
    Region(_v("NEW YORK", 40.73, -73.95, 32, [
        ("MANHATTAN", 40.776, -73.971), ("BROOKLYN", 40.650, -73.950), ("QUEENS", 40.728, -73.795),
        ("BRONX", 40.845, -73.865), ("NEWARK", 40.736, -74.172), ("STATEN IS", 40.580, -74.150),
        ("YONKERS", 40.931, -73.899), ("JERSEY CITY", 40.718, -74.043), ("JFK", 40.641, -73.778),
        ("PATERSON", 40.917, -74.172), ("ELIZABETH", 40.664, -74.211)]), ("MANHATTAN", 40.776, -73.971)),
    Region(_v("MONTREAL", 45.52, -73.62, 35, [
        ("MONTREAL", 45.502, -73.567), ("LAVAL", 45.570, -73.692), ("LONGUEUIL", 45.531, -73.518),
        ("DORVAL", 45.448, -73.742), ("ST-JEROME", 45.780, -74.003), ("CHATEAUGUAY", 45.381, -73.749),
        ("REPENTIGNY", 45.742, -73.450), ("BOUCHERVILLE", 45.591, -73.436), ("TERREBONNE", 45.700, -73.647)]),
        ("MONTREAL", 45.502, -73.567)),
]
VIEWS = [r.view for r in REGIONS]
HOME = 0

# ---- AQI ---------------------------------------------------------------------------------------------
# (conc low, conc high, AQI low, AQI high); PM2.5 24-hour, US EPA 2024 revision
PM25_BP = [(0.0, 9.0, 0, 50), (9.1, 35.4, 51, 100), (35.5, 55.4, 101, 150), (55.5, 125.4, 151, 200),
           (125.5, 225.4, 201, 300), (225.5, 325.4, 301, 500)]
CATS = ["", "GOOD", "MODERATE", "UNHEALTHY FOR SOME", "UNHEALTHY", "VERY UNHEALTHY", "HAZARDOUS"]


def aqi_pm25(pm: float | None) -> int | None:
    """US AQI for a PM2.5 concentration in ug/m3 (truncated to 0.1 as EPA does); above the table it stays 500."""
    if pm is None or pm != pm:
        return None
    c = math.floor(max(0.0, pm) * 10) / 10
    for lo, hi, alo, ahi in PM25_BP:
        if c <= hi:
            c = max(c, lo)
            return round((ahi - alo) / (hi - lo) * (c - lo) + alo)
    return 500


def category(aqi: int | None) -> int:
    if aqi is None:
        return 0
    return 1 if aqi <= 50 else 2 if aqi <= 100 else 3 if aqi <= 150 else 4 if aqi <= 200 else 5 if aqi <= 300 else 6


def epa_correct(cf1: float, rh: float | None) -> float:
    """US EPA correction for PurpleAir PM2.5 (cf_1, A and B averaged), Barkjohn et al. 2022 extension:
    the 2021 US-wide linear fit below 570 ug/m3 raw, a quadratic above 611, blended in between."""
    rh = 50.0 if rh is None else rh
    low = 0.524 * cf1 - 0.0862 * rh + 5.75
    high = 4.21e-4 * cf1 * cf1 + 0.392 * cf1 + 3.44
    if cf1 < 570:
        out = low
    elif cf1 < 611:
        w = 0.0244 * cf1 - 13.9
        out = w * high + (1 - w) * low
    else:
        out = high
    return max(0.0, out)


def combine_channels(a: float | None, b: float | None) -> float | None:
    """Mean of the two laser channels, or None when they disagree (EPA's check: more than 5 ug/m3 apart and more
    than 70% of their mean) or neither reads. A sensor with one channel uses it."""
    vals = [x for x in (a, b) if x is not None and x == x and 0 <= x < 2000]       # above 2000: a fault
    if not vals:
        return None
    if len(vals) == 2:
        d = abs(vals[0] - vals[1])
        if d > 5 and d / (sum(vals) / 2) > 0.7:
            return None
    return sum(vals) / len(vals)


def parse_purpleair(js: dict) -> dict[str, dict]:
    """PurpleAir /v1/sensors answer -> {sensor_index: {cf, rh, seen, pm, aqi, a, b}} (corrected)."""
    fields = js.get("fields") or []
    idx = {f: i for i, f in enumerate(fields)}
    out = {}
    for row in js.get("data") or []:
        g = lambda f: row[idx[f]] if f in idx and idx[f] < len(row) else None
        a, b, rh = g("pm2.5_cf_1_a"), g("pm2.5_cf_1_b"), g("humidity")
        cf = combine_channels(a, b)
        if cf is None:
            continue
        pm = epa_correct(cf, rh)
        out[str(g("sensor_index"))] = {"pm": round(pm, 1), "aqi": aqi_pm25(pm), "a": a, "b": b, "rh": rh,
                                       "seen": g("last_seen")}
    return out


def parse_airnow(rows: list) -> dict[str, dict]:
    """AirNow /aq/data rows -> {site code: {name, agency, lat, lon, hours: {utc hour: {param: (value, aqi)}}}}."""
    out: dict[str, dict] = {}
    for r in rows or []:
        try:
            code = str(r.get("FullAQSCode") or r.get("IntlAQSCode") or f"{r['Latitude']},{r['Longitude']}")
            site = out.setdefault(code, {"name": clean(r.get("SiteName") or "", 40), "lat": r["Latitude"],
                                         "lon": r["Longitude"], "agency": agency(r.get("AgencyName") or ""),
                                         "hours": {}})
            param = "PM2.5" if r.get("Parameter") in ("PM2.5", "PM25") else "OZONE" if r.get("Parameter") == "OZONE" \
                else None
            aqi = r.get("AQI")
            if param is None or aqi is None or aqi < 0:
                continue
            site["hours"].setdefault(r["UTC"], {})[param] = (r.get("Value"), int(aqi))
        except (KeyError, TypeError, ValueError):
            continue
    return out


_AGENCIES = {"maine dept. of environmental protection": "MAINE DEP",
             "new hampshire dept. of environmental services": "NH DES",
             "massachusetts dept. of environmental protection": "MASS DEP",
             "vermont dept. of environmental conservation": "VT DEC",
             "rhode island dept. of environmental management": "RI DEM",
             "connecticut dept. of energy and environmental protection": "CT DEEP",
             "new york dept. of environmental conservation": "NYS DEC"}


def agency(name: str) -> str:
    n = name.strip().lower()
    if n in _AGENCIES:
        return _AGENCIES[n]
    a = re.sub(r"\b(dept|department)\.?\b", "DEPT", name, flags=re.I)
    return clean(a, 26).upper()


# ---- keys and requests -------------------------------------------------------------------------------
def _key(name: str) -> str | None:
    """The key's first word (the Keyring's .env may carry a comment after it on the same line)."""
    v = key(name)
    return v.split()[0] if v and v.split() else None


def _safe(exc: Exception) -> str:
    """An error message with any API key taken out (AirNow's key travels in the URL)."""
    s = str(exc)
    s = re.sub(r"(API_KEY=)[^&\s'\"]+", r"\1...", s, flags=re.I)
    for k in ("AIRNOW_API_KEY", "PURPLEAIR_API_KEY"):
        v = _key(k)
        if v:
            s = s.replace(v, "...")
    return s[:200]


class Store:
    """Polls, history and the PurpleAir registry, per region (keyed by view name)."""

    def __init__(self):
        self.reg: dict[str, dict] = {}      # view -> {"t": time, "sensors": {id: [name, lat, lon]}}
        self.pa: dict[str, list] = {}       # view -> [[time, {id: reading}], ...]
        self.an: dict[str, dict] = {}       # view -> {"t": time, "sites": parse_airnow()}
        self.spent: list[tuple[float, int]] = []
        self.tried: dict[str, float] = {}
        self.pa_key, self.an_key = _key("PURPLEAIR_API_KEY"), _key("AIRNOW_API_KEY")
        try:
            js = json.loads(CACHE.read_text())
            if js.get("version") == 1:
                self.reg, self.pa, self.an = js["reg"], js["pa"], js["an"]
                self.spent = [tuple(x) for x in js.get("spent", [])]
        except (OSError, ValueError, KeyError, TypeError):
            pass

    def save(self):
        LOGS.mkdir(exist_ok=True)
        CACHE.write_text(json.dumps({"version": 1, "reg": self.reg, "pa": self.pa, "an": self.an,
                                     "spent": self.spent}))

    # PurpleAir points: the estimate is (fields + 1) per row, about what the account showed in testing
    def spent_today(self) -> int:
        now = time.time()
        self.spent = [(t, p) for t, p in self.spent if now - t < 86400]
        return sum(p for _, p in self.spent)

    def pa_cost(self, v: int) -> int:
        rows = len(self.reg.get(VIEWS[v].name, {}).get("sensors", {})) or 60
        return rows * (len(DATA_FIELDS.split(",")) + 1) + 1

    def pa_due(self, v: int) -> bool:
        if not self.pa_key:
            return False
        name = VIEWS[v].name
        last = max([t for t, _ in self.pa.get(name, [])] + [self.tried.get("pa" + name, 0)])
        now = time.time()
        if now - last < PA_EVERY:
            return False
        cost = self.pa_cost(v)
        if v == HOME:
            return self.spent_today() + cost <= POINTS_PER_DAY
        # other regions share what the home region leaves, spread over the day
        home_day = self.pa_cost(HOME) * 86400 / PA_EVERY
        spare = max(0.0, POINTS_PER_DAY - home_day)
        every = max(PA_EVERY, cost * 86400 / spare) if spare > 0 else 1e12
        return now - last >= every and self.spent_today() + cost <= POINTS_PER_DAY

    def an_due(self, v: int) -> bool:
        name = VIEWS[v].name
        last = max(self.an.get(name, {}).get("t", 0), self.tried.get("an" + name, 0))
        return bool(self.an_key) and time.time() - last >= AN_EVERY

    async def fetch_pa(self, http: httpx.AsyncClient, v: int) -> bool:
        view = VIEWS[v]
        self.tried["pa" + view.name] = time.time()
        s, w, n, e = view.bbox(pad=10)
        box = {"nwlng": round(w, 4), "nwlat": round(n, 4), "selng": round(e, 4), "selat": round(s, 4),
               "location_type": 0, "max_age": 3600}
        hdr = {"X-API-Key": self.pa_key}
        try:
            reg = self.reg.get(view.name)
            if not reg or time.time() - reg["t"] > (REGISTRY_EVERY if v == HOME else REGISTRY_WIDE):
                r = await http.get(PA_API, headers=hdr, timeout=60, params={"fields": REG_FIELDS, **box,
                                                                             "max_age": 86400})
                r.raise_for_status()
                js = r.json()
                i = {f: k for k, f in enumerate(js["fields"])}
                sensors = {str(row[i["sensor_index"]]): [clean(row[i["name"]] or "", 30), row[i["latitude"]],
                                                         row[i["longitude"]]] for row in js["data"]
                           if row[i["latitude"]] is not None}
                self.reg[view.name] = {"t": time.time(), "sensors": sensors}
                self.spent.append((time.time(), len(sensors) * 4 + 1))
            r = await http.get(PA_API, headers=hdr, timeout=60, params={"fields": DATA_FIELDS, **box})
            r.raise_for_status()
            js = r.json()
            data = parse_purpleair(js)
            self.spent.append((time.time(), len(js.get("data") or []) * (len(DATA_FIELDS.split(",")) + 1) + 1))
            t = float(js.get("data_time_stamp") or time.time())
            hist = [h for h in self.pa.get(view.name, []) if t - h[0] < KEEP and h[0] != t]
            hist.append([t, data])
            self.pa[view.name] = hist
            known = self.reg[view.name]["sensors"]
            if sum(1 for k in data if k not in known) > max(3, len(known) // 20):   # many new: names next poll
                self.reg[view.name]["t"] = 0
            self.save()
            log.info("PurpleAir %s: %d sensors, about %d points today", view.name, len(data), self.spent_today())
            return True
        except Exception as exc:
            log.info("PurpleAir unreachable (%s): %s", view.name, _safe(exc))
            return False

    async def fetch_an(self, http: httpx.AsyncClient, v: int) -> bool:
        view = VIEWS[v]
        self.tried["an" + view.name] = time.time()
        s, w, n, e = view.bbox(pad=10)
        now = dt.datetime.now(dt.timezone.utc)
        params = {"startDate": (now - dt.timedelta(hours=8)).strftime("%Y-%m-%dT%H"),
                  "endDate": now.strftime("%Y-%m-%dT%H"), "parameters": "PM25,OZONE",
                  "BBOX": f"{w:.4f},{s:.4f},{e:.4f},{n:.4f}", "dataType": "B", "format": "application/json",
                  "verbose": "1", "monitorType": "2", "includerawconcentrations": "0", "API_KEY": self.an_key}
        try:
            r = await http.get(AN_API, params=params, timeout=60)
            r.raise_for_status()
            rows = r.json()
            if not isinstance(rows, list):
                raise ValueError("unexpected answer")
            self.an[view.name] = {"t": time.time(), "sites": parse_airnow(rows)}
            self.save()
            log.info("AirNow %s: %d sites", view.name, len(self.an[view.name]["sites"]))
            return True
        except Exception as exc:
            log.info("AirNow unreachable (%s): %s", view.name, _safe(exc))
            return False

    def has(self, v: int) -> bool:
        return bool(self.pa.get(VIEWS[v].name)) or bool(self.an.get(VIEWS[v].name, {}).get("sites"))


# ---- what the screen gets ----------------------------------------------------------------------------
def snapshot_times(store: Store, v: int, now: float) -> list[float | None]:
    """For each step, the time of the PurpleAir poll that stands for it (closest to now - h within 25 min)."""
    hist = store.pa.get(VIEWS[v].name, [])
    out = []
    for h in STEPS:
        target = now - h * 3600
        best = min(hist, key=lambda x: abs(x[0] - target), default=None)
        tol = 86400 if h == 0 else 1500           # a region read seldom shows its last reading as of then
        out.append(best[0] if best and abs(best[0] - target) <= tol else None)
    return out


def an_hours(store: Store, v: int) -> list[str | None]:
    """For each step, the AirNow hour (UTC 'YYYY-MM-DDTHH:00') it shows: the latest hour, then h hours before."""
    sites = store.an.get(VIEWS[v].name, {}).get("sites", {})
    hours = sorted({h for s in sites.values() for h in s["hours"]})
    if not hours:
        return [None] * len(STEPS)
    last = dt.datetime.strptime(hours[-1], "%Y-%m-%dT%H:%M")
    if (dt.datetime.now(dt.timezone.utc).replace(tzinfo=None) - last).total_seconds() > 4 * 3600:
        return [None] * len(STEPS)
    out = []
    for h in STEPS:
        k = (last - dt.timedelta(hours=h)).strftime("%Y-%m-%dT%H:%M")
        out.append(k if k in hours else None)
    return out


def build_dots(store: Store, v: int, now: float):
    """Dots for a region: [(x, y, kind, members, name)] plus, per step, [(pm, aqi)] per dot and detail lines."""
    view = VIEWS[v]
    reg = store.reg.get(view.name, {}).get("sensors", {})
    times = snapshot_times(store, v, now)
    snaps = {t: d for t, d in store.pa.get(view.name, [])}
    ids = sorted({k for t in times if t for k in snaps[t] if k in reg})
    pts = []
    for k in ids:
        name, la, lo = reg[k]
        x, y = view.px(la, lo)
        if 4 <= x < 476 and 4 <= y < MAP_H - 4:
            pts.append((x, y, k, name))
    # merge sensors closer than 7 px: greedy, the first one in a cell keeps its place
    groups: list[list] = []
    for x, y, k, name in pts:
        for g in groups:
            if (g[0] - x) ** 2 + (g[1] - y) ** 2 < 49:
                g[2].append(k)
                break
        else:
            groups.append([x, y, [k], name])
    an_sites = store.an.get(view.name, {}).get("sites", {})
    hrs = an_hours(store, v)
    dots, vals, dets = [], [[] for _ in STEPS], []
    for x, y, members, name in groups:
        dots.append((int(round(x)), int(round(y)), 0, len(members), name.upper() if len(members) == 1 else
                     f"{len(members)} SENSORS {where(view, x, y)}"))
        for s, t in enumerate(times):
            got = [snaps[t][m]["pm"] for m in members if t and m in snaps[t]]
            pm = statistics.median(got) if got else None
            vals[s].append((pm, aqi_pm25(pm)))
        last = snaps[times[0]] if times[0] else {}
        if len(members) == 1 and members[0] in last:
            r = last[members[0]]
            raw = "/".join(f"{c:.1f}" for c in (r["a"], r["b"]) if c is not None)
            age = max(0, int((now - (r["seen"] or now)) // 60))
            rh = f"  RH {r['rh']:.0f}%" if r["rh"] is not None else ""
            dets.append(f"CF1 {raw}{rh}  {age} MIN AGO")
        else:
            got = sorted(last[m]["pm"] for m in members if m in last)
            dets.append(f"MEDIAN OF {len(got)}  {got[0]:.1f} TO {got[-1]:.1f}" if got else "NO RECENT READING")
    for code, site in an_sites.items():
        x, y = view.px(site["lat"], site["lon"])
        if not (6 <= x < 474 and 6 <= y < MAP_H - 6) or not any("PM2.5" in hh for hh in site["hours"].values()):
            continue
        dots.append((int(round(x)), int(round(y)), 1, 1, site["name"].upper()))
        for s, h in enumerate(hrs):
            got = site["hours"].get(h, {}).get("PM2.5") if h else None
            vals[s].append((got[0], got[1]) if got else (None, None))
        oz = site["hours"].get(hrs[0], {}).get("OZONE") if hrs[0] else None
        dets.append(f"{site['agency']}  NOWCAST" + (f"  OZONE AQI {oz[1]}" if oz else ""))
    # keep the most telling dots when there are too many: AirNow first, then the highest readings
    if len(dots) > MAX_DOTS:
        order = sorted(range(len(dots)), key=lambda i: (dots[i][2] != 1, -(vals[0][i][0] or -1)))[:MAX_DOTS]
        order.sort()
        dots = [dots[i] for i in order]
        dets = [dets[i] for i in order]
        vals = [[vs[i] for i in order] for vs in vals]
    return dots, vals, dets, times, hrs


def near(view: View, x: float, y: float, within: float | None = None) -> str:
    """Name of the nearest town to a map pixel ('GORHAM'), or '' when none is within `within` miles."""
    lat, lon = view.latlon(x, y)
    cands = view.places if view.places is not None else [(n, la, lo) for n, la, lo, _ in PLACES]
    best, bd = "", 1e9
    for name, la, lo in cands:
        d = math.hypot((lon - lo) * 69.172 * math.cos(math.radians(la)), (lat - la) * 69.05)
        if d < bd:
            best, bd = name, d
    lim = within if within is not None else 1e9
    return best if bd <= lim else ""


def where(view: View, x: float, y: float) -> str:
    lat, lon = view.latlon(x, y)
    cands = view.places if view.places is not None else [(n, la, lo) for n, la, lo, _ in PLACES]
    best, bd, bv = None, 1e9, (0.0, 0.0)
    for name, la, lo in cands:
        dx = (lon - lo) * 69.172 * math.cos(math.radians(la))
        dy = (lat - la) * 69.05
        d = math.hypot(dx, dy)
        if d < bd:
            best, bd, bv = name, d, (dx, dy)
    if best is None:
        return ""
    if bd < max(4.0, view.half / 12):
        return f"NEAR {best}"
    return f"{round(bd):.0f} MI {bearing_name(*bv)} OF {best}"


def official(store: Store, v: int, hrs: list) -> list[tuple]:
    """Per step: (aqi, param, site) at the AirNow monitor nearest the region's home point; the AQI is the higher
    of its PM2.5 and ozone, as AirNow reports it."""
    r = REGIONS[v]
    sites = store.an.get(r.view.name, {}).get("sites", {})
    hla, hlo = r.home[1], r.home[2]
    ranked = sorted(sites.values(), key=lambda s: (s["lat"] - hla) ** 2 + ((s["lon"] - hlo) * 0.72) ** 2)
    out = []
    for h in hrs:
        got = None
        for s in ranked[:4]:                     # the nearest monitor reporting that hour
            vals = dict(s["hours"].get(h, {})) if h else {}
            if vals and h:                       # a pollutant late for this hour: its value of the hour before
                t = dt.datetime.strptime(h, "%Y-%m-%dT%H:%M")
                for back in (1, 2):
                    prev = s["hours"].get((t - dt.timedelta(hours=back)).strftime("%Y-%m-%dT%H:%M"), {})
                    for k, x in prev.items():
                        vals.setdefault(k, x)
            if vals:
                param, (val, aqi) = max(vals.items(), key=lambda kv: kv[1][1])
                got = (aqi, param, s["name"].upper())
                break
        out.append(got)
    return out


def clock(t: float) -> str:
    return time.strftime("%I:%M %p", time.localtime(t)).lstrip("0")


def step_label(s: int, t: float | None, now: float | None = None) -> str:
    if t is None:
        return "NOW" if s == 0 else f"{STEPS[s]} H AGO"
    if s == 0:
        now = now or time.time()
        if now - t <= 2400:
            return f"NOW  {clock(t)}"
        day = time.strftime("%a ", time.localtime(t)).upper() if now - t > 12 * 3600 else ""
        return f"AS OF {day}{clock(t)}"
    return f"{STEPS[s]} H AGO  {clock(t)}"


def meta_lines(view: View, dots, vals_s) -> tuple[str, str]:
    pa = [(p, i) for i, (p, a) in enumerate(vals_s) if p is not None and dots[i][2] == 0]
    every = [(p, i) for i, (p, a) in enumerate(vals_s) if p is not None]
    if not every:
        return "NO READINGS", ""
    use = pa or every
    med = statistics.median(p for p, _ in use)
    line1 = f"MEDIAN {med:.1f}  AQI {aqi_pm25(med)}"
    p, i = max(every)
    w = near(view, dots[i][0], dots[i][1])
    n = sum(dots[k][3] for _, k in pa)
    count = f"{n} SENSORS" if pa else f"{len(every)} MONITORS"
    opts = [f"{count}  HIGH {p:.0f} {w}", f"{count}  HIGH {p:.0f}", f"HIGH {p:.0f} {w}"]
    return line1, next((o for o in opts if len(o) <= 28), opts[-1][:28])


def hexvals(vals_s) -> str:
    out = []
    for pm, aqi in vals_s:
        p = 0xFFFF if pm is None else min(0xFFFE, int(round(pm * 10)))
        a = 0xFFF if aqi is None else min(0xFFE, int(aqi))
        out.append(f"{p:04X}{a:03X}")
    return "".join(out)


def static_lines() -> list[str]:
    out = []
    for i, r in enumerate(REGIONS):
        v = r.view
        out += base_lines(i, raster(v))
        out.append(places_line(i, labels(v, TAKEN, home=r.home[0])))
        out.append(f"view\t{i}\t{v.name}")
    return out


def view_lines(store: Store, v: int, now: float) -> list[str]:
    view = VIEWS[v]
    dots, vals, dets, times, hrs = build_dots(store, v, now)
    out = ["pts\t%d\t%s" % (v, ";".join(f"{x},{y},{k},{n},{clean(nm, 40).replace(';', ',')}"
                                        for x, y, k, n, nm in dots))]
    out.append(f"det\t{v}\t" + ";".join(clean(d, 60).replace(";", ",") for d in dets))
    off = official(store, v, hrs)
    for s in range(len(STEPS)):
        t = times[s]
        if t is None and hrs[s]:
            t = dt.datetime.strptime(hrs[s], "%Y-%m-%dT%H:%M").replace(tzinfo=dt.timezone.utc).timestamp()
        out.append(f"step\t{v}\t{s}\t{step_label(s, t, now)}")
        out.append(f"val\t{v}\t{s}\t{hexvals(vals[s])}")
        o = off[s]
        out.append(f"aqi\t{v}\t{s}\t" + ("\t\t" if not o else f"{o[0]}\t{o[1]}\t{clean(o[2], 34)}"))
        out.append("meta\t%d\t%d\t%s\t%s" % ((v, s) + meta_lines(view, dots, vals[s])))
    return out


def status(store: Store, shown: int, loading: bool) -> str:
    if not store.pa_key and not store.an_key:
        return "NO KEY"
    if not store.has(shown):
        return "WAITING" if loading else "NO DATA"
    hist = store.pa.get(VIEWS[shown].name, [])
    fresh_pa = hist and time.time() - hist[-1][0] < 86400
    fresh_an = any(an_hours(store, shown))
    if fresh_pa and fresh_an:
        return "PURPLEAIR AIRNOW"
    if fresh_an:
        return "AIRNOW ONLY"
    if fresh_pa:
        return "PURPLEAIR ONLY"
    return "OLD DATA"


def line_key(ln: str) -> str:
    f = ln.split("\t")
    n = {"info": 1, "pts": 2, "det": 2, "view": 2, "places": 2}.get(f[0], 3)
    return "\t".join(f[:n])


class AqScreen(Screen):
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


async def poll(store: Store, http: httpx.AsyncClient, shown: int):
    for v in dict.fromkeys([HOME, shown]):
        if store.pa_due(v):
            await store.fetch_pa(http, v)
        if store.an_due(v):
            await store.fetch_an(http, v)


async def run(args):
    screen = None if args.print else AqScreen(args.host, "set_airquality", "sensecap-airquality")
    if screen:
        await screen.start()
    store = Store()
    if not store.pa_key:
        log.info("no PURPLEAIR_API_KEY: AirNow monitors only")
    static = await asyncio.to_thread(static_lines)
    sent: dict[str, str] = {}
    task = None
    async with httpx.AsyncClient(headers={"User-Agent": "sensecap-airquality/0.1"}) as http:
        while True:
            shown = screen.shown if screen else args.view
            if not (task and not task.done()):
                task = asyncio.create_task(poll(store, http, shown))
                if not screen:
                    await task
            now = time.time()
            live = []
            for v in range(len(REGIONS)):
                if store.has(v):
                    live += view_lines(store, v, now)
            live.append(f"info\t{status(store, shown, bool(task and not task.done()))}")
            if not screen:
                print("----", time.strftime("%H:%M:%S"))
                for ln in static + live:
                    print(ln if len(ln) <= 160 else f"{ln[:160]}...   [{len(ln)} chars]")
                print(f"largest message {max(len(x) for x in static + live)} chars, {len(static + live)} lines;"
                      f" PurpleAir points spent in the last 24 h (estimate): {store.spent_today()}")
                if args.png:
                    from .airquality_preview import render
                    render(static + live, args.view, args.png, step=args.step, card=args.card)
                    print("preview:", args.png)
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
                    k = line_key(ln)
                    if sent.get(k) != ln and await screen.send(ln):
                        sent[k] = ln
                        await asyncio.sleep(0.05)
            screen.changed.clear()
            waiter = asyncio.ensure_future(screen.changed.wait())
            waits = [waiter] + ([task] if task and not task.done() else [])
            await asyncio.wait(waits, timeout=60, return_when=asyncio.FIRST_COMPLETED)
            waiter.cancel()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-airquality.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--view", type=int, default=0, help="with --print: the region to fetch")
    ap.add_argument("--png", help="with --print: also draw what the screen would show into this PNG")
    ap.add_argument("--step", type=int, default=0, help="with --png: the step shown")
    ap.add_argument("--card", type=int, default=-1, help="with --png: the dot whose card is open")
    args = ap.parse_args()
    setup_logging("airquality", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
