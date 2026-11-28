"""Argo floats in the western North Atlantic: where each last surfaced, and what it measured.

An Argo float drifts about 1000 m down, sinks to 2000 m, then rises measuring temperature and salinity,
and reports by satellite from the surface, usually every 10 days. So "live" here means: every float at its
latest reported position, how long ago it reported, its drift track, and its latest profile next to the
one before.

Source: Argo GDAC through Ifremer's public ERDDAP (https://erddap.ifremer.fr, dataset ArgoFloats).
One small index query every 30 minutes; a float's profiles are downloaded once, when a new cycle appears,
and kept in logs/oceanprofiles_cache.json (which also feeds the screen when ERDDAP is unreachable).

Messages sent through set_oceanprofiles (tab separated lines); the screen swaps on "end":
  begin  epoch  count
  float  wmo  lat  lon  epoch  cycle  period_s  miles  compass  sst_c100  thermocline_m  prev_epoch
  track  lat,lon;lat,lon;...            older positions, oldest first
  cur    depth:temp:sal,...             metres, 0.01 C, 0.01 PSU (-1 = none), shallow to deep
  prev   depth:temp:sal,...
  end

Run: python -m sensecap.oceanprofiles [--host sensecap-oceanprofiles.local] [--print] [--once]
     python -m sensecap.oceanprofiles --make-map <etopo.csv> > firmware/oceanprofiles_map.h
"""
import asyncio
import csv
import io
import json
import logging
import math
import statistics
import sys
import time
from datetime import UTC, datetime, timedelta
from urllib.parse import quote

from . import LOGS
from .observations import main

log = logging.getLogger("sensecap.oceanprofiles")

URL = "https://erddap.ifremer.fr/erddap/tabledap/ArgoFloats.csv"
CACHE = LOGS / "oceanprofiles_cache.json"
WEST, EAST, SOUTH, NORTH = -77.0, -41.0, 32.5, 50.0     # the map in firmware/oceanprofiles_map.h
HOME = (43.66, -70.26)                                   # Portland, Maine
INDEX_DAYS, ACTIVE_DAYS, MAX_FLOATS, MAX_POINTS, TRACK = 60, 16, 48, 40, 7
COMPASS = ("N", "NE", "E", "SE", "S", "SW", "W", "NW")


async def query(http, expressions):
    r = await http.get(URL + "?" + quote("&".join(expressions), safe="&=,():-"))
    r.raise_for_status()
    records = csv.DictReader(io.StringIO(r.text))
    next(records, None)  # ERDDAP's second heading gives measurement units
    return list(records)


def epoch(stamp):
    return int(datetime.fromisoformat(stamp.replace("Z", "+00:00")).timestamp())


def measurement(row, name):
    for field in (name + "_adjusted", name):
        if row[field + "_qc"].strip() in ("1", "2"):
            value = float(row[field])
            if math.isfinite(value):
                return value
    return None


def depth_m(pressure, latitude):
    # UNESCO 1983 pressure-to-depth equation (Fofonoff & Millard), pressure in dbar.
    sin2 = math.sin(math.radians(latitude)) ** 2
    gravity = 9.780318 * (1 + (.0052788 + .0000236 * sin2) * sin2) + .000001092 * pressure
    numerator = (((-1.82e-15 * pressure + 2.279e-10) * pressure - 2.2512e-5) * pressure + 9.72659) * pressure
    return round(numerator / gravity)


def curve(rows):
    """One profile as [[depth, temp*100, sal*100], ...], thinned with more points near the surface."""
    by_depth = {}
    for row in rows:
        p, t, s = measurement(row, "pres"), measurement(row, "temp"), measurement(row, "psal")
        if p is None or t is None or not 0 <= p <= 6000 or not -3.5 <= t <= 40:
            continue
        sal = round(s * 100) if s is not None and 20 <= s <= 42 else -1
        by_depth[depth_m(p, float(row["latitude"]))] = (round(t * 100), sal)
    points = sorted(by_depth.items())
    if len(points) < 3 or points[-1][0] < 100:
        return []
    bins = {}
    for z, (t, s) in points:
        bins.setdefault(round((MAX_POINTS - 1) * math.sqrt(z / points[-1][0])), [z, t, s])
    bins[MAX_POINTS - 1] = [points[-1][0], *points[-1][1]]
    return [bins[k] for k in sorted(bins)]


def thermocline(points):
    """Depth of the steepest temperature drop between 10 and 1000 m (0 = none worth marking)."""
    best, depth = 0.8, 0          # at least 0.8 C per 100 m
    for (z0, t0, _), (z1, t1, _) in zip(points, points[2:]):
        if z0 < 10 or z1 > 1000 or z1 - z0 < 5:
            continue
        slope = (t0 - t1) / (z1 - z0)
        if slope > best:
            best, depth = slope, (z0 + z1) // 2
    return depth


def from_home(lat, lon):
    p1, p2, dl = math.radians(HOME[0]), math.radians(lat), math.radians(lon - HOME[1])
    a = math.sin((p2 - p1) / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    miles = 3958.8 * 2 * math.asin(math.sqrt(a))
    bearing = math.degrees(math.atan2(math.sin(dl) * math.cos(p2),
                                      math.cos(p1) * math.sin(p2) - math.sin(p1) * math.cos(p2) * math.cos(dl)))
    return round(miles), COMPASS[round(bearing % 360 / 45) % 8]


class State:
    def __init__(self):
        self.index, self.profiles = [], {}
        try:
            saved = json.loads(CACHE.read_text(encoding="utf-8"))
            self.index, self.profiles = saved["index"], saved["profiles"]
        except (OSError, ValueError, KeyError):
            pass

    def save(self):
        try:
            LOGS.mkdir(exist_ok=True)
            tmp = CACHE.with_suffix(".tmp")
            tmp.write_text(json.dumps({"index": self.index, "profiles": self.profiles}), encoding="utf-8")
            tmp.replace(CACHE)
        except OSError:
            log.warning("cache not saved")


async def load_profiles(http, state, wmo, cycles):
    variables = ("cycle_number,latitude,pres,pres_qc,temp,temp_qc,psal,psal_qc,pres_adjusted,pres_adjusted_qc,"
                 "temp_adjusted,temp_adjusted_qc,psal_adjusted,psal_adjusted_qc")
    rows = await query(http, [variables, f'platform_number="{wmo}"', f"cycle_number>={min(cycles)}",
                              f"cycle_number<={max(cycles)}", 'direction="A"'])
    for c in cycles:
        state.profiles[f"{wmo}:{c}"] = curve([r for r in rows if int(r["cycle_number"]) == c])


async def fetch(http):
    global STATE
    STATE = STATE or State()
    state, now = STATE, time.time()
    since = (datetime.now(UTC) - timedelta(days=INDEX_DAYS)).strftime("%Y-%m-%dT00:00:00Z")
    try:
        rows = await query(http, ["platform_number,cycle_number,time,latitude,longitude", f"latitude>={SOUTH}",
                                  f"latitude<={NORTH}", f"longitude>={WEST}", f"longitude<={EAST}",
                                  f"time>={since}", 'direction="A"', "distinct()"])
        state.index = [[r["platform_number"], int(r["cycle_number"]), epoch(r["time"]), round(float(r["latitude"]), 3),
                        round(float(r["longitude"]), 3)] for r in rows if r["platform_number"].isdecimal()]
    except Exception as exc:
        if not state.index:
            raise
        log.warning("index unavailable, showing the saved one: %s", exc)

    floats = {}
    for row in sorted(state.index, key=lambda r: r[2]):
        floats.setdefault(row[0], []).append(row)
    chosen = sorted((f for f in floats.values() if now - f[-1][2] < ACTIVE_DAYS * 86400),
                    key=lambda f: -f[-1][2])[:MAX_FLOATS]

    missing = [(f[-1][0], [r[1] for r in f[-2:]]) for f in chosen
               if any(f"{r[0]}:{r[1]}" not in state.profiles for r in f[-2:])]
    for start in range(0, len(missing), 2):                     # two at a time, with a breath between
        results = await asyncio.gather(*(load_profiles(http, state, w, c) for w, c in missing[start:start + 2]),
                                       return_exceptions=True)
        for (w, _), result in zip(missing[start:start + 2], results):
            if isinstance(result, Exception):
                log.warning("profile for %s not loaded: %s", w, result)
        await asyncio.sleep(0.4)
    wanted = {f"{r[0]}:{r[1]}" for f in chosen for r in f[-2:]}
    state.profiles = {k: v for k, v in state.profiles.items() if k in wanted}
    state.save()
    if missing:
        log.info("loaded profiles for %d floats", len(missing))

    messages, block = [f"begin\t{int(now)}\t{len(chosen)}"], []
    for f in chosen:
        wmo, cycle, when, lat, lon = f[-1]
        gaps = [b[2] - a[2] for a, b in zip(f, f[1:])]
        period = min(15 * 86400, max(43200, statistics.median(gaps[-4:]))) if gaps else 10 * 86400
        cur = state.profiles.get(f"{wmo}:{cycle}") or []
        prev = (state.profiles.get(f"{wmo}:{f[-2][1]}") or []) if len(f) > 1 else []
        miles, compass = from_home(lat, lon)
        sst = cur[0][1] if cur and cur[0][0] <= 15 else -9999
        lines = [f"float\t{wmo}\t{lat:.3f}\t{lon:.3f}\t{when}\t{cycle}\t{int(period)}\t{miles}\t{compass}\t{sst}"
                 f"\t{thermocline(cur)}\t{f[-2][2] if prev else 0}"]
        if len(f) > 1:
            lines.append("track\t" + ";".join(f"{r[3]:.2f},{r[4]:.2f}" for r in f[-TRACK - 1:-1]))
        for key, points in (("cur", cur), ("prev", prev)):
            if points:
                lines.append(key + "\t" + ",".join(f"{z}:{t}:{s}" for z, t, s in points))
        block.append("\n".join(lines))
        if len(block) == 3:
            messages.append("\n".join(block))
            block = []
    messages.append("\n".join(block + ["end"]))
    return messages


def make_map(path):
    """Print firmware/oceanprofiles_map.h from an ETOPO csv (latitude,longitude,altitude) covering the map."""
    grid = {}
    with open(path, encoding="utf-8") as fh:
        for row in list(csv.reader(fh))[2:]:
            grid[(round((float(row[0]) - 32) * 15), round((float(row[1]) + 77.5) * 15))] = float(row[2])   # 4 arc-minute cells
    W, H = 480, 312
    runs = []
    for y in range(H):
        lat = NORTH - (y + .5) / H * (NORTH - SOUTH)
        last, count = None, 0
        for x in range(W):
            lon = WEST + (x + .5) / W * (EAST - WEST)
            alt = grid[(round((lat - 32) * 15), round((lon + 77.5) * 15))]
            cls = 0 if alt >= 0 else 1 if alt >= -200 else 2 if alt >= -2000 else 3 if alt >= -4000 else 4
            if cls != last and count:
                runs.append(last << 12 | count)
                count = 0
            last, count = cls, count + 1
        runs.append(last << 12 | count)
    print("// Western North Atlantic, 77 W to 41 W and 32.5 N to 50 N, 480x312, as runs along each row:")
    print("// class << 12 | length; class 0 land, 1 shelf (to 200 m), 2 slope (to 2000 m), 3 deep, 4 below 4000 m.")
    print("// From NOAA ETOPO1 (public domain). Made by: python -m sensecap.oceanprofiles --make-map etopo.csv")
    print("#pragma once\n#include <cstdint>\nnamespace oceanprofiles {")
    print(f"static const uint16_t MAP_RUNS[{len(runs)}] = {{")
    for i in range(0, len(runs), 20):
        print("  " + ",".join(str(v) for v in runs[i:i + 20]) + ",")
    print("};\n}  // namespace oceanprofiles")


STATE = None

if __name__ == "__main__":
    if "--make-map" in sys.argv:
        make_map(sys.argv[sys.argv.index("--make-map") + 1])
    else:
        main("oceanprofiles", fetch, 1800)
