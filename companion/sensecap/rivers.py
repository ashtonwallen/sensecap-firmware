"""Feeds the Rivers firmware (rivers.yaml): Maine river gauges right now.

Sources (all free, no key):
  USGS Water Services  https://waterservices.usgs.gov/nwis/iv   discharge, gage height and water temperature
                       (where the gauge has it) for the last 7 days, every 15 min; provisional data.
                       https://waterservices.usgs.gov/nwis/stat daily flow percentiles for each day of the
                       year (the "normal" the scene compares against), cached for a week.
  NOAA NWPS            https://api.water.noaa.gov/nwps/v1/gauges/<usgs id>  flood stages, flood category and
                       the forecast crest where the River Forecast Center issues one, every 30 min.
  Open-Meteo           air temperature, cloud, weather code, precipitation, snow depth, wind and the mean
                       temperature of the last 7 days (for river ice) at each gauge, every 15 min.
  Sun and moon         computed here for the middle of Maine.

Lines sent to the `set_rivers` action (tab-separated, empty field = missing):
  sky  sun_el sun_az moon_el moon_az moon_phase unix_time day_of_year utc_offset_s
  g    id name place kind(F falls, R rapids, D dam, B bend) lat lon heading wild age_min flow_cfs stage_ft
       water_c pct_of_median class(0 much below .. 4 much above) change_6h_pct ice_flag air_c cloud_pct wcode
       precip_mm snow_cm wind_kmh mean7_c action_ft minor_ft flood_cat crest_ft crest_in_h unusual
       p10 p25 p50 p75 p90
  h    id flow every 2 h for 7 days, oldest first (comma separated, empty = gap)
  n    id p25 for each of the 8 days ; p75 ; p50 (comma separated, three groups split by ';')
One message per gauge plus one for the sky.

Run: uv run python -m sensecap.rivers [--host sensecap-rivers.local] [--print] [--once]
     uv run python -m sensecap.rivers --make-map   (rewrites firmware/river_paths.h: Maine outline and river lines)
"""
import argparse
import asyncio
import json
import logging
import math
import time
from datetime import datetime, timedelta
from zoneinfo import ZoneInfo

import httpx

from . import FIRMWARE, LOGS
from .buoys import moon_pos, sun_pos
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.rivers")
UA = {"User-Agent": "sensecap-rivers/0.2"}
USGS = "https://waterservices.usgs.gov/nwis"
NWPS = "https://api.water.noaa.gov/nwps/v1/gauges"
METEO = "https://api.open-meteo.com/v1/forecast"
CACHE = LOGS / "rivers_cache.json"
MAINE = ZoneInfo("America/New_York")
SEND_EVERY = 300

# id, river, place, scene, way the camera looks (upstream, degrees), north woods (moose country)
GAUGES = [
    ("01064140", "PRESUMPSCOT", "WEST FALMOUTH", "F", 315, 0),
    ("01066000", "SACO", "CORNISH", "B", 300, 0),
    ("01059000", "ANDROSCOGGIN", "AUBURN", "F", 0, 0),
    ("01054500", "ANDROSCOGGIN", "RUMFORD", "F", 270, 0),
    ("01049265", "KENNEBEC", "NORTH SIDNEY", "B", 10, 0),
    ("01046500", "KENNEBEC", "BINGHAM", "D", 0, 0),
    ("01042500", "KENNEBEC", "THE FORKS", "R", 20, 1),
    ("01047000", "CARRABASSETT", "NORTH ANSON", "R", 270, 0),
    ("01048000", "SANDY", "MERCER", "B", 250, 0),
    ("01034500", "PENOBSCOT", "WEST ENFIELD", "D", 0, 0),
    ("01029500", "E BR PENOBSCOT", "GRINDSTONE", "F", 350, 1),
    ("01031500", "PISCATAQUIS", "DOVER-FOXCROFT", "R", 270, 0),
    ("01011000", "ALLAGASH", "ALLAGASH", "R", 190, 1),
    ("01014000", "ST. JOHN", "FORT KENT", "B", 260, 1),
    ("01017000", "AROOSTOOK", "WASHBURN", "B", 270, 1),
    ("01018500", "ST. CROIX", "VANCEBORO", "D", 340, 1),
    ("01022500", "NARRAGUAGUS", "CHERRYFIELD", "R", 0, 0),
]
IDS = [g[0] for g in GAUGES]


def fmt(v, digits=1):
    if v is None or (isinstance(v, float) and not math.isfinite(v)):
        return ""
    return f"{v:.{digits}f}".rstrip("0").rstrip(".") if digits else str(round(v))


class Feed:
    def __init__(self, http):
        self.http = http
        self.sites = {}          # id -> {"lat", "lon", "flow": [(t, v)], "stage": [...], "temp": [...], "ice": bool}
        self.weather = {}        # id -> dict
        self.flood = {}          # id -> dict
        self.stats = {}          # id -> {"MM-DD": [p10, p25, p50, p75, p90]}
        self.static = {}         # id -> {"lid", "action", "minor", "forecast"}
        self.due = {"iv": 0, "wx": 0, "nwps": 0}

    async def get(self, url, **params):
        r = await self.http.get(url, params=params, headers=UA, timeout=60)
        r.raise_for_status()
        return r

    async def load_static(self):
        """Daily percentiles and flood stages: slow to change, so kept on disk for a week."""
        try:
            saved = json.loads(CACHE.read_text(encoding="utf-8"))
            if time.time() - saved["at"] < 7 * 86400 and set(saved["stats"]) >= set(IDS):
                self.stats, self.static = saved["stats"], saved["static"]
                return
        except (OSError, ValueError, KeyError):
            pass
        for i in range(0, len(IDS), 10):          # the statistics service takes ten sites at a time
            r = await self.get(USGS + "/stat/", format="rdb", sites=",".join(IDS[i:i + 10]), statReportType="daily",
                               statTypeCd="p10,p25,p50,p75,p90", parameterCd="00060")
            cols = None
            for line in r.text.splitlines():
                if line.startswith("#") or not line.strip():
                    continue
                cells = line.split("\t")
                if cols is None:
                    cols = cells
                    continue
                row = dict(zip(cols, cells))
                if not row.get("month_nu", "").isdigit():
                    continue
                vals = []
                for k in ("p10_va", "p25_va", "p50_va", "p75_va", "p90_va"):
                    try:
                        vals.append(float(row[k]))
                    except (KeyError, ValueError):
                        vals.append(None)
                self.stats.setdefault(row["site_no"], {})[f"{int(row['month_nu']):02d}-{int(row['day_nu']):02d}"] = vals
        for sid in IDS:
            try:
                d = (await self.get(f"{NWPS}/{sid}")).json()
                cat = d.get("flood", {}).get("categories", {})
                stage = lambda k: (cat.get(k, {}).get("stage") if (cat.get(k, {}).get("stage") or -1) > 0 else None)
                self.static[sid] = {"lid": d.get("lid", ""), "action": stage("action"), "minor": stage("minor"),
                                    "forecast": bool(d.get("pedts", {}).get("forecast"))}
            except (httpx.HTTPError, ValueError):
                self.static[sid] = {"lid": "", "action": None, "minor": None, "forecast": False}
        try:
            LOGS.mkdir(exist_ok=True)
            CACHE.write_text(json.dumps({"at": time.time(), "stats": self.stats, "static": self.static}), encoding="utf-8")
        except OSError:
            pass

    async def readings(self):
        r = await self.get(USGS + "/iv/", format="json", sites=",".join(IDS), parameterCd="00060,00065,00010", period="P7D")
        sites = {}
        for ts in r.json()["value"]["timeSeries"]:
            sid = ts["sourceInfo"]["siteCode"][0]["value"]
            code = ts["variable"]["variableCode"][0]["value"]
            loc = ts["sourceInfo"]["geoLocation"]["geogLocation"]
            s = sites.setdefault(sid, {"lat": loc["latitude"], "lon": loc["longitude"], "flow": [], "stage": [],
                                       "temp": [], "ice": False})
            key = {"00060": "flow", "00065": "stage", "00010": "temp"}.get(code)
            rows = ts["values"][0]["value"] if ts["values"] else []
            if not key or not rows:
                continue
            if key == "flow":
                s["ice"] = "Ice" in (rows[-1].get("qualifiers") or [])
            for v in rows:
                try:
                    val = float(v["value"])
                except (TypeError, ValueError):
                    continue
                if val > -99999:
                    s[key].append((datetime.fromisoformat(v["dateTime"]).timestamp(), val))
        self.sites = sites

    async def weather_now(self):
        ids = [s for s in IDS if s in self.sites]
        if not ids:
            raise ValueError("no gauges yet")
        r = await self.get(METEO, latitude=",".join(f"{self.sites[s]['lat']:.2f}" for s in ids),
                           longitude=",".join(f"{self.sites[s]['lon']:.2f}" for s in ids),
                           current="temperature_2m,cloud_cover,weather_code,precipitation,wind_speed_10m,snow_depth",
                           daily="temperature_2m_mean", past_days=7, forecast_days=1, timezone="auto")
        data = r.json()
        for sid, d in zip(ids, data if isinstance(data, list) else [data]):
            c = d.get("current", {})
            means = [v for v in d.get("daily", {}).get("temperature_2m_mean", []) if v is not None]
            self.weather[sid] = {"air": c.get("temperature_2m"), "cloud": c.get("cloud_cover"), "code": c.get("weather_code"),
                                 "precip": c.get("precipitation"), "wind": c.get("wind_speed_10m"),
                                 "snow": None if c.get("snow_depth") is None else c["snow_depth"] * 100,
                                 "mean7": sum(means) / len(means) if means else None}

    async def floods(self):
        for sid in IDS:
            st = self.static.get(sid, {})
            if not st.get("lid"):
                continue
            try:
                d = (await self.get(f"{NWPS}/{sid}")).json()
                out = {"cat": (d.get("status", {}).get("observed", {}).get("floodCategory") or "").upper()}
                if st.get("forecast"):
                    f = (await self.get(f"{NWPS}/{sid}/stageflow/forecast")).json().get("data") or []
                    now, best = time.time(), None
                    for p in f:
                        t = datetime.fromisoformat(p["validTime"].replace("Z", "+00:00")).timestamp()
                        if now < t < now + 96 * 3600 and (p.get("primary") or -1) > 0 and (best is None or p["primary"] > best[0]):
                            best = (p["primary"], (t - now) / 3600)
                    if best:
                        out["crest"], out["crest_h"] = best
                self.flood[sid] = out
            except (httpx.HTTPError, ValueError, KeyError) as exc:
                log.warning("NWPS %s: %s", sid, exc)

    async def poll(self, force=False):
        if not self.stats:
            await self.load_static()
        for key, job, every in (("iv", self.readings, 900), ("wx", self.weather_now, 900), ("nwps", self.floods, 1800)):
            if not force and time.monotonic() < self.due[key]:
                continue
            try:
                await job()
                self.due[key] = time.monotonic() + every
            except (httpx.HTTPError, ValueError, KeyError, TypeError) as exc:
                log.warning("%s unavailable: %s", key, exc)
                self.due[key] = time.monotonic() + 30


def build(feed: Feed) -> list[str]:
    now = time.time()
    local = datetime.now(MAINE)
    sun_el, sun_az = sun_pos(now, 45.0, -69.3)
    moon_el, moon_az, phase = moon_pos(now, 45.0, -69.3)
    out = [f"sky\t{sun_el:.1f}\t{sun_az:.0f}\t{moon_el:.1f}\t{moon_az:.0f}\t{phase:.3f}\t{int(now)}\t{local.timetuple().tm_yday}"
           f"\t{int(local.utcoffset().total_seconds())}"]
    days = [(local - timedelta(days=7 - i)).strftime("%m-%d") for i in range(8)]
    for sid, name, place, kind, heading, wild in GAUGES:
        s = feed.sites.get(sid)
        if not s:
            continue
        flow, stage, temp = s["flow"], s["stage"], s["temp"]
        last = flow[-1] if flow and now - flow[-1][0] < 6 * 3600 else None
        st_last = stage[-1] if stage and now - stage[-1][0] < 6 * 3600 else None
        t_last = temp[-1] if temp and now - temp[-1][0] < 6 * 3600 else None
        stamp = max([x[0] for x in (last, st_last) if x], default=None)
        stats = feed.stats.get(sid, {})
        today = stats.get(days[-1]) or [None] * 5
        pct = cls = change = None
        if last and today[2]:
            pct = 100 * last[1] / today[2]
            cls = sum(1 for i, lim in enumerate(today) if i != 2 and lim is not None and last[1] > lim)
        if last:
            past = [v for t, v in flow if last[0] - 7.5 * 3600 < t < last[0] - 5.5 * 3600]
            if past and past[0] > 0:
                change = 100 * (last[1] - past[0]) / past[0]
        w, st, fl = feed.weather.get(sid, {}), feed.static.get(sid, {}), feed.flood.get(sid, {})
        cat = fl.get("cat", "")
        cat = cat if cat in ("ACTION", "MINOR", "MODERATE", "MAJOR") else ""
        unusual = (abs(math.log2(max(pct, 1) / 100)) if pct else 0) + min(abs(change or 0) / 25, 2)
        unusual += {"ACTION": 1.5, "MINOR": 3, "MODERATE": 4, "MAJOR": 5}.get(cat, 0) + (0.5 if s["ice"] else 0)
        crest = fl.get("crest") if st_last and fl.get("crest") and fl["crest"] > st_last[1] + 0.3 else None
        out.append("\t".join(["g", sid, name, place, kind, f"{s['lat']:.3f}", f"{s['lon']:.3f}", str(heading), str(wild),
                              fmt((now - stamp) / 60, 0) if stamp else "", fmt(last[1] if last else None, 1),
                              fmt(st_last[1] if st_last else None, 2), fmt(t_last[1] if t_last else None, 1), fmt(pct, 0),
                              "" if cls is None else str(cls), fmt(change, 0), "1" if s["ice"] else "0", fmt(w.get("air"), 1),
                              fmt(w.get("cloud"), 0), fmt(w.get("code"), 0), fmt(w.get("precip"), 1), fmt(w.get("snow"), 0),
                              fmt(w.get("wind"), 0), fmt(w.get("mean7"), 1), fmt(st.get("action"), 1), fmt(st.get("minor"), 1),
                              cat, fmt(crest, 1), fmt(fl.get("crest_h") if crest else None, 0), f"{unusual:.2f}"]
                             + [fmt(v, 0 if (v or 0) >= 100 else 1) for v in today]))
        # seven days of flow, one value every two hours
        end = now // 7200 * 7200 + 7200
        bins = [[] for _ in range(84)]
        for t, v in flow:
            k = 83 - int((end - t) // 7200)
            if 0 <= k < 84:
                bins[k].append(v)
        hist = ",".join(fmt(sum(b) / len(b), 0 if sum(b) / len(b) >= 100 else 1) if b else "" for b in bins)
        band = lambda i: ",".join(fmt((stats.get(d) or [None] * 5)[i], 0) for d in days)
        out[-1] += f"\nh\t{sid}\t{hist}\nn\t{sid}\t{band(1)};{band(3)};{band(2)}"
    return out


# ---- map data for the firmware ------------------------------------------------------------------------
MAP_LAT0, MAP_LON0, MAP_PPD = 47.50, -69.05, 30.2        # top of the map, centre meridian, pixels per degree latitude
MAP_KX = math.cos(math.radians(45.2))


def map_xy(lat, lon):
    return 76 + (lon - MAP_LON0) * MAP_PPD * MAP_KX, 3 + (MAP_LAT0 - lat) * MAP_PPD


def thin(pts, tol):
    keep = [False] * len(pts)
    keep[0] = keep[-1] = True
    stack = [(0, len(pts) - 1)]
    while stack:
        a, b = stack.pop()
        (ax, ay), (bx, by) = pts[a], pts[b]
        dx, dy = bx - ax, by - ay
        ll = dx * dx + dy * dy or 1e-9
        worst, at = 0, -1
        for i in range(a + 1, b):
            t = max(0, min(1, ((pts[i][0] - ax) * dx + (pts[i][1] - ay) * dy) / ll))
            d = math.hypot(pts[i][0] - ax - t * dx, pts[i][1] - ay - t * dy)
            if d > worst:
                worst, at = d, i
        if worst > tol:
            keep[at] = True
            stack += [(a, at), (at, b)]
    return [p for p, k in zip(pts, keep) if k]


def make_map():
    """Maine outline (US Census cartographic boundary) and each gauge's river, up and down stream (USGS NLDI,
    NHDPlus mainstems), in 1/8 pixel of the 160-pixel map."""
    http = httpx.Client(headers=UA, timeout=90, follow_redirects=True)
    q = http.get("https://tigerweb.geo.census.gov/arcgis/rest/services/TIGERweb/State_County/MapServer/0/query",
                 params={"where": "STUSAB='ME'", "outFields": "NAME", "f": "geojson", "maxAllowableOffset": "0.002",
                         "outSR": "4326"}).json()
    geom = q["features"][0]["geometry"]
    rings = geom["coordinates"] if geom["type"] == "Polygon" else [r for poly in geom["coordinates"] for r in poly]
    rings = [thin([map_xy(lat, lon) for lon, lat in r], 0.3) for r in rings if len(r) > 30]
    out = ["// Maine outline (US Census cartographic boundary) and the gauges' rivers (USGS NLDI / NHDPlus mainstems,",
           "// up and down stream of each gauge), written by `python -m sensecap.rivers --make-map`.",
           "// Units: 1/8 pixel of the 160-pixel map. Each run: first point, count (rivers also carry the gauge id).",
           "#pragma once", "#include <cstdint>", "namespace rivers {",
           f"static const float MAP_LAT0 = {MAP_LAT0}f, MAP_LON0 = {MAP_LON0}f, MAP_PPD = {MAP_PPD}f, MAP_KX = {MAP_KX:.4f}f;",
           "struct RiverRun { const char *id; uint16_t first, count; };"]
    cell = lambda p: f"{{{round(p[0] * 8)},{round(p[1] * 8)}}}"

    def table(name, runs, with_id):
        pts, rows = [], []
        for sid, r in runs:
            rows.append(f'{{"{sid}",{len(pts)},{len(r)}}}' if with_id else f"{{{len(pts)},{len(r)}}}")
            pts += r
        out.append(f"static const int16_t {name}[][2] = {{")
        cells = [cell(p) for p in pts]
        out.extend("  " + ",".join(cells[i:i + 12]) + "," for i in range(0, len(cells), 12))
        out.append("};")
        out.append(f"static const {'RiverRun' if with_id else 'uint16_t'} {name}_RUNS[]{'' if with_id else '[2]'} = {{")
        out.extend("  " + ",".join(rows[i:i + 6]) + "," for i in range(0, len(rows), 6))
        out.append("};")
        print(name, len(pts), "points")

    table("STATE", [("", r) for r in rings], False)
    runs = []
    for sid, *_ in GAUGES:
        for mode, dist in (("UM", 400), ("DM", 500)):
            fc = http.get(f"https://api.water.usgs.gov/nldi/linked-data/nwissite/USGS-{sid}/navigation/{mode}/flowlines",
                          params={"distance": dist}).json()
            line = []
            for f in fc.get("features", []):
                seg = f["geometry"]["coordinates"]
                line += [map_xy(lat, lon) for lon, lat in seg]
            if len(line) > 1:
                runs.append((sid, thin(line, 0.25)))
            time.sleep(0.5)
    table("RIVER", runs, True)
    out += ["}  // namespace rivers", ""]
    (FIRMWARE / "river_paths.h").write_text("\n".join(out), encoding="utf-8")


# ---- main loop ----------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_rivers", "sensecap-rivers")
    if screen:
        await screen.start()
    async with httpx.AsyncClient(follow_redirects=True) as http:
        feed = Feed(http)
        last_sent, linked = 0.0, None
        while True:
            await feed.poll()
            if screen and screen.service is not linked:
                linked, last_sent = screen.service, 0.0
            if time.time() - last_sent >= SEND_EVERY and feed.sites:
                msgs = build(feed)
                if screen:
                    ok = True
                    for m in msgs:
                        ok = ok and await screen.send(m)
                    if ok:
                        last_sent = time.time()
                        log.info("sent %d gauges", len(msgs) - 1)
                    else:
                        linked = None
                else:
                    print("\n====\n".join(msgs))
                    if args.once:
                        return
                    last_sent = time.time()
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-rivers.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="rewrite firmware/river_paths.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("rivers", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
