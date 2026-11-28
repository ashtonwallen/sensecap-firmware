"""Feeds the Fire Lookout firmware (lookout.yaml): wildfires, smoke and fire weather for five lookout regions.

Sources (all free, no key):
  NIFC WFIGS            current wildland fire incident locations (ArcGIS feature service, US Government open
                        data): name, state, acres, percent contained. Fires of 100 acres or more, not out and not
                        fully contained, are the ones counted and drawn.
  CWFIS (NRCan)         Canadian Wildland Fire Information System WFS: fire perimeters built from satellite
                        hotspots (m3_polygons_current, those still growing in the last 3 days) and the fire
                        weather stations' Canadian FWI (Open Government Licence - Canada).
  NOAA HMS              Hazard Mapping System smoke polygons (KML, public domain): smoke seen from satellite,
                        light / medium / heavy. Used for the map and for smoke aloft over the tower.
  Open-Meteo            weather (temperature, humidity, wind, cloud, weather code, snow depth, daily rain) and
                        air quality (PM2.5, US AQI; CAMS model) at each tower (CC BY 4.0).
  Sun and moon          computed here.
Measured or reported: fire names, sizes, containment and positions (agency reports; Canadian ones are satellite
perimeters with no name or containment), HMS smoke outlines (analyst-drawn from satellite), Quebec FWI when its
stations report in season. Modelled: weather and PM2.5 / AQI. Estimated here (shown as EST): visual range, from
PM2.5 (about 870 / PM2.5 km, capped by the weather visibility), and fire danger outside Canada, from the Fosberg
fire weather index (temperature, humidity, wind) scaled by days since rain of 0.1 inch; it is not NFDRS.
Bearings and distances are from each region's lookout point (a region-level position, not a tower's coordinates).

Each message to the `set_lookout` action is tab-separated lines (metric, empty field = missing):
  sky  unix_time moon_phase us_fires us_acres canada_fires
  big  rank name state acres contained_pct                       (the ten largest, with the sky line)
  rg   id name kind lat lon heading sun_el sun_az moon_el moon_az month temp_c rh wind_ms gust_ms wdir cloud
       wcode vis_km pm25 aqi smoke_aloft(0-3) danger(0-4) danger_src(E est, F Canadian FWI) fwi rain_days
       snow_cm closed(0/1) lightning(0 none, 1 thunderstorm, 2 dry) fires_in_range weather_text
  fr   id k name state bearing dist_km acres contained_pct lat lon   (nearest first, after its rg line)
  sm   id 24 24 digits                                               (HMS smoke density over the region's map)
One message carries the sky and big lines, then one message per region.

Run: uv run python -m sensecap.lookout [--host sensecap-lookout.local] [--print] [--once]
     uv run python -m sensecap.lookout --make-map   (prints the map arrays for firmware/lookout_map.h)
"""
import argparse
import asyncio
import json
import logging
import math
import re
import time
from datetime import datetime, timedelta, timezone
from zoneinfo import ZoneInfo

import httpx

from . import LOGS
from .buoys import moon_pos, sun_pos
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.lookout")

UA = {"User-Agent": "sensecap-lookout/0.1"}
WFIGS = "https://services3.arcgis.com/T4QMspbfLg3qTGWY/arcgis/rest/services/WFIGS_Incident_Locations_Current/FeatureServer/0/query"
CWFIS = "https://cwfis.cfs.nrcan.gc.ca/geoserver/public/ows"
HMS = "https://satepsanone.nesdis.noaa.gov/pub/FIRE/web/HMS/Smoke_Polygons/KML/{y}/{m:02d}/hms_smoke{y}{m:02d}{d:02d}.kml"
METEO = "https://api.open-meteo.com/v1/forecast"
AIR = "https://air-quality-api.open-meteo.com/v1/air-quality"
CACHE = LOGS / "lookout_cache.json"
FIRE_EVERY, SMOKE_EVERY, METEO_EVERY, SEND_EVERY = 900.0, 1800.0, 900.0, 60.0
MAP_SPAN, GRID = 3.4, 24             # kept in step with lookout.h
RANGE_KM, COLUMN_KM = 240.0, 200.0

# id, name, kind, lat, lon (region level), default heading, time zone, months the towers are shut
REGIONS = [
    ("maine", "MAINE NORTH WOODS", "M", 45.5, -69.7, 20, "America/New_York", (11, 12, 1, 2, 3, 4)),
    ("sierra", "SIERRA NEVADA", "S", 37.5, -119.6, 75, "America/Los_Angeles", (11, 12, 1, 2, 3, 4)),
    ("rockies", "NORTHERN ROCKIES", "R", 47.5, -114.0, 60, "America/Denver", (10, 11, 12, 1, 2, 3, 4, 5)),
    ("quebec", "QUEBEC BOREAL", "Q", 49.8, -74.4, 350, "America/Toronto", (10, 11, 12, 1, 2, 3, 4)),
]
WX_TEXT = {0: "CLEAR", 1: "FAIR", 2: "PARTLY CLOUDY", 3: "OVERCAST", 45: "FOG", 48: "FREEZING FOG", 51: "DRIZZLE",
           53: "DRIZZLE", 55: "DRIZZLE", 61: "RAIN", 63: "RAIN", 65: "HEAVY RAIN", 66: "FREEZING RAIN",
           67: "FREEZING RAIN", 71: "SNOW", 73: "SNOW", 75: "HEAVY SNOW", 77: "SNOW GRAINS", 80: "SHOWERS",
           81: "SHOWERS", 82: "SHOWERS", 85: "SNOW SHOWERS", 86: "SNOW SHOWERS", 95: "THUNDERSTORM",
           96: "THUNDERSTORM", 99: "THUNDERSTORM"}


def bearing_dist(lat1, lon1, lat2, lon2) -> tuple[float, float]:
    """Initial bearing (degrees true) and great-circle distance (km) from point 1 to point 2."""
    p1, p2, dl = math.radians(lat1), math.radians(lat2), math.radians(lon2 - lon1)
    a = math.sin((p2 - p1) / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    dist = 6371.0 * 2 * math.asin(min(1.0, math.sqrt(a)))
    brg = math.degrees(math.atan2(math.sin(dl) * math.cos(p2),
                                  math.cos(p1) * math.sin(p2) - math.sin(p1) * math.cos(p2) * math.cos(dl)))
    return brg % 360, dist


def offset(lat, lon, brg, km) -> tuple[float, float]:
    d, b, p1 = km / 6371.0, math.radians(brg), math.radians(lat)
    p2 = math.asin(math.sin(p1) * math.cos(d) + math.cos(p1) * math.sin(d) * math.cos(b))
    l2 = math.radians(lon) + math.atan2(math.sin(b) * math.sin(d) * math.cos(p1), math.cos(d) - math.sin(p1) * math.sin(p2))
    return math.degrees(p2), math.degrees(l2)


def fosberg(temp_c: float, rh: float, wind_ms: float) -> float:
    """Fosberg fire weather index (0 to about 100) from temperature, humidity and wind."""
    t, u = temp_c * 1.8 + 32, wind_ms * 2.23694
    if rh < 10:
        m = 0.03229 + 0.281073 * rh - 0.000578 * rh * t
    elif rh <= 50:
        m = 2.22749 + 0.160107 * rh - 0.01478 * t
    else:
        m = 21.0606 + 0.005565 * rh * rh - 0.00035 * rh * t - 0.483199 * rh
    x = max(0.0, min(30.0, m)) / 30
    eta = 1 - 2 * x + 1.5 * x * x - 0.5 * x ** 3
    return eta * math.sqrt(1 + u * u) / 0.3002


def danger_est(temp_c, rh, wind_ms, rain_days, snow_cm, raining) -> int:
    if temp_c is None or rh is None or wind_ms is None:
        return -1
    if (snow_cm or 0) > 2 or raining:
        return 0
    idx = fosberg(temp_c, rh, wind_ms) * max(0.55, min(1.6, 0.55 + 0.075 * (rain_days if rain_days is not None else 5)))
    return 0 if idx < 10 else 1 if idx < 20 else 2 if idx < 32 else 3 if idx < 45 else 4


def in_poly(lon, lat, ring) -> bool:
    inside = False
    j = len(ring) - 1
    for i in range(len(ring)):
        xi, yi, xj, yj = ring[i][0], ring[i][1], ring[j][0], ring[j][1]
        if (yi > lat) != (yj > lat) and lon < (xj - xi) * (lat - yi) / (yj - yi) + xi:
            inside = not inside
        j = i
    return inside


def parse_hms(kml: str) -> list[dict]:
    """Smoke polygons: {d: 1 light, 2 medium, 3 heavy, ring: [(lon, lat)...], box}."""
    out = []
    for pm in re.findall(r"<Placemark>(.*?)</Placemark>", kml, flags=re.S):
        m = re.search(r"Density:\s*(\w+)", pm)
        d = {"light": 1, "medium": 2, "heavy": 3}.get(m.group(1).lower(), 1) if m else 1
        c = re.search(r"<coordinates>(.*?)</coordinates>", pm, flags=re.S)
        if not c:
            continue
        ring = []
        for tok in c.group(1).split():
            parts = tok.split(",")
            if len(parts) >= 2:
                ring.append((float(parts[0]), float(parts[1])))
        if len(ring) >= 3:
            xs, ys = [p[0] for p in ring], [p[1] for p in ring]
            out.append({"d": d, "ring": ring, "box": (min(xs), min(ys), max(xs), max(ys))})
    return out


def smoke_at(polys: list[dict], lon: float, lat: float) -> int:
    best = 0
    for p in polys:
        b = p["box"]
        if p["d"] > best and b[0] <= lon <= b[2] and b[1] <= lat <= b[3] and in_poly(lon, lat, p["ring"]):
            best = p["d"]
    return best


class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.fires: list[dict] = []     # {name, state, lat, lon, acres, cont, mod}
        self.ca_count: int | None = None
        self.smoke: list[dict] = []
        self.fwi: list[dict] = []       # Canadian stations {lat, lon, fwi}
        self.meteo: dict[str, dict] = {}
        self.air: dict[str, dict] = {}
        self.fire_at = self.smoke_at = self.meteo_at = 0.0
        self.fires_ok = False
        try:
            c = json.loads(CACHE.read_text(encoding="utf-8"))
            self.fires, self.ca_count, self.fwi = c.get("fires", []), c.get("ca_count"), c.get("fwi", [])
            self.meteo, self.air, self.fires_ok = c.get("meteo", {}), c.get("air", {}), bool(c.get("fires"))
            self.smoke = [dict(p, ring=[tuple(x) for x in p["ring"]], box=tuple(p["box"])) for p in c.get("smoke", [])]
        except (OSError, ValueError, KeyError):
            pass

    def places(self) -> list[tuple]:
        """The four fixed regions and the lookout point for the most active fire."""
        out = list(REGIONS)
        cand = [f for f in self.fires if f["state"] != "CAN"]
        if cand:
            now = time.time()
            fresh = [f for f in cand if now - (f.get("mod") or 0) < 5 * 86400] or cand
            top = max(fresh, key=lambda f: f["acres"] * (1 - (f["cont"] or 0) / 100))
            lat, lon = offset(top["lat"], top["lon"], 225, 45)
            tz = "America/Anchorage" if top["state"] == "AK" else "America/Los_Angeles" if lon < -114 else \
                "America/Denver" if lon < -102 else "America/Chicago" if lon < -87 else "America/New_York"
            name = clean(f"NEAR {top['name']}, {top['state']}", 30).upper()
            out.append(("active", name, "A", round(lat, 2), round(lon, 2), 30, tz, (12, 1, 2)))
        return out

    async def poll(self, force=False):
        now = time.time()
        changed = False
        if force or now - self.fire_at >= FIRE_EVERY:
            self.fire_at = now
            try:
                r = await self.http.get(WFIGS, params={
                    "where": "IncidentTypeCategory='WF' AND IncidentSize>=100 AND FireOutDateTime IS NULL AND "
                             "(PercentContained<100 OR PercentContained IS NULL)",
                    "outFields": "IncidentName,IncidentSize,PercentContained,POOState,ModifiedOnDateTime_dt",
                    "outSR": 4326, "resultRecordCount": 2000, "f": "json"}, headers=UA, timeout=40)
                r.raise_for_status()
                fires = []
                for ft in r.json().get("features", []):
                    a, g = ft.get("attributes") or {}, ft.get("geometry") or {}
                    if g.get("x") is None or not a.get("IncidentSize"):
                        continue
                    name = clean(re.sub(r"^\d+\s+", "", a.get("IncidentName") or "UNNAMED"), 22).upper()
                    fires.append({"name": name, "state": (a.get("POOState") or "US-").split("-")[-1], "lat": g["y"],
                                  "lon": g["x"], "acres": float(a["IncidentSize"]), "cont": a.get("PercentContained"),
                                  "mod": (a.get("ModifiedOnDateTime_dt") or 0) / 1000})
                ca = [f for f in self.fires if f["state"] == "CAN"]
                self.fires = fires + ca
                self.fires_ok = True
                changed = True
                log.info("WFIGS: %d fires of 100+ acres not contained", len(fires))
            except Exception as exc:
                log.warning("WFIGS failed: %s", exc)
            try:
                since = (datetime.now(timezone.utc) - timedelta(days=3)).strftime("%Y-%m-%dT%H:%M:%SZ")
                r = await self.http.get(CWFIS, params={
                    "service": "WFS", "version": "1.0.0", "request": "GetFeature", "typeName": "public:m3_polygons_current",
                    "outputFormat": "application/json", "srsName": "EPSG:4326", "maxFeatures": 400,
                    "CQL_FILTER": f"lastdate AFTER {since}"}, headers=UA, timeout=60)
                r.raise_for_status()
                ca = []
                for ft in r.json().get("features", []):
                    g, a = ft.get("geometry") or {}, ft.get("properties") or {}
                    ring = g.get("coordinates", [[]])[0] if g.get("type") == "Polygon" else \
                        (g.get("coordinates") or [[[]]])[0][0] if g.get("type") == "MultiPolygon" else []
                    if not ring or (a.get("area") or 0) * 2.471 < 100:
                        continue
                    ca.append({"name": "HOTSPOT FIRE", "state": "CAN", "lat": sum(p[1] for p in ring) / len(ring),
                               "lon": sum(p[0] for p in ring) / len(ring), "acres": a["area"] * 2.471, "cont": None,
                               "mod": now})
                self.fires = [f for f in self.fires if f["state"] != "CAN"] + ca
                self.ca_count = len(ca)
                changed = True
                r = await self.http.get(CWFIS, params={
                    "service": "WFS", "version": "1.0.0", "request": "GetFeature", "typeName": "public:firewx_stns_current",
                    "outputFormat": "application/json", "propertyName": "lat,lon,fwi,prov"}, headers=UA, timeout=60)
                r.raise_for_status()
                self.fwi = [{"lat": p["lat"], "lon": p["lon"], "fwi": p["fwi"]} for p in
                            (ft["properties"] for ft in r.json().get("features", [])) if p.get("fwi") is not None]
                log.info("CWFIS: %d growing fires, %d stations with FWI", len(ca), len(self.fwi))
            except Exception as exc:
                log.warning("CWFIS failed: %s", exc)
        if force or now - self.smoke_at >= SMOKE_EVERY:
            self.smoke_at = now
            for back in (0, 1):
                day = datetime.now(timezone.utc) - timedelta(days=back)
                try:
                    r = await self.http.get(HMS.format(y=day.year, m=day.month, d=day.day), headers=UA, timeout=60)
                    if r.status_code == 404:
                        continue
                    r.raise_for_status()
                    self.smoke = parse_hms(r.text)
                    changed = True
                    log.info("HMS smoke %s: %d polygons", day.date(), len(self.smoke))
                    break
                except Exception as exc:
                    log.warning("HMS smoke failed: %s", exc)
        if force or now - self.meteo_at >= METEO_EVERY:
            self.meteo_at = now
            places = self.places()
            lat, lon = ",".join(str(p[3]) for p in places), ",".join(str(p[4]) for p in places)
            try:
                r = await self.http.get(METEO, params={
                    "latitude": lat, "longitude": lon, "wind_speed_unit": "ms", "timezone": "UTC",
                    "current": "temperature_2m,relative_humidity_2m,wind_speed_10m,wind_gusts_10m,wind_direction_10m,"
                               "cloud_cover,weather_code,visibility,precipitation,snow_depth",
                    "hourly": "weather_code,precipitation", "forecast_hours": 4,
                    "daily": "precipitation_sum", "past_days": 30, "forecast_days": 1}, headers=UA, timeout=40)
                r.raise_for_status()
                j = r.json()
                for p, loc in zip(places, j if isinstance(j, list) else [j]):
                    self.meteo[p[0]] = {"current": loc.get("current") or {}, "hourly": loc.get("hourly") or {},
                                        "daily": loc.get("daily") or {}, "lat": p[3], "lon": p[4]}
                r = await self.http.get(AIR, params={"latitude": lat, "longitude": lon, "current": "pm2_5,us_aqi"},
                                        headers=UA, timeout=40)
                r.raise_for_status()
                j = r.json()
                for p, loc in zip(places, j if isinstance(j, list) else [j]):
                    self.air[p[0]] = dict(loc.get("current") or {}, lat=p[3], lon=p[4])
                changed = True
            except Exception as exc:
                log.warning("Open-Meteo failed: %s", exc)
        if changed:
            try:
                LOGS.mkdir(exist_ok=True)
                CACHE.write_text(json.dumps({"fires": self.fires, "ca_count": self.ca_count, "fwi": self.fwi,
                                             "meteo": self.meteo, "air": self.air, "smoke": self.smoke}), encoding="utf-8")
            except OSError:
                pass


def f(v, nd=1):
    if v is None:
        return ""
    if isinstance(v, str):
        return v
    return f"{v:.{nd}f}"


def build(feed: Feed) -> tuple[list[str], list[dict]]:
    now = time.time()
    _, _, phase = moon_pos(now, REGIONS[0][3], REGIONS[0][4])
    us = [x for x in feed.fires if x["state"] != "CAN"]
    head = [f"sky\t{int(now)}\t{phase:.3f}\t{len(us) if feed.fires_ok else ''}\t"
            f"{f(sum(x['acres'] for x in us), 0) if feed.fires_ok else ''}\t{f(feed.ca_count, 0)}"]
    for k, x in enumerate(sorted(feed.fires, key=lambda x: -x["acres"])[:10]):
        head.append(f"big\t{k}\t{x['name']}\t{x['state']}\t{x['acres']:.0f}\t{f(x['cont'], 0)}")
    msgs, recs = ["\n".join(head)], []
    for rid, name, kind, lat, lon, heading, tz, shut in feed.places():
        m = feed.meteo.get(rid) or {}
        air = feed.air.get(rid) or {}
        if abs(m.get("lat", lat) - lat) > 0.05 or abs(m.get("lon", lon) - lon) > 0.05:
            m = {}                       # the most active fire has moved since the weather was fetched
        if abs(air.get("lat", lat) - lat) > 0.05 or abs(air.get("lon", lon) - lon) > 0.05:
            air = {}
        cur, daily, hourly = m.get("current") or {}, m.get("daily") or {}, m.get("hourly") or {}
        local = datetime.fromtimestamp(now, ZoneInfo(tz))
        temp, rh, wind = cur.get("temperature_2m"), cur.get("relative_humidity_2m"), cur.get("wind_speed_10m")
        wcode = cur.get("weather_code")
        snow_cm = (cur.get("snow_depth") or 0) * 100 if cur else None
        rain = [v for v in (daily.get("precipitation_sum") or []) if v is not None]
        rain_days = next((k for k, v in enumerate(reversed(rain)) if v >= 2.5), len(rain)) if rain else None
        raining = (cur.get("precipitation") or 0) > 0.2
        closed = local.month in shut or (snow_cm or 0) > 5
        # fire danger: the Canadian FWI where a station near the Quebec tower reports one, otherwise estimated
        danger, dsrc, fwi = danger_est(temp, rh, wind, rain_days, snow_cm, raining), "E", None
        if kind == "Q" and feed.fwi:
            near = min(feed.fwi, key=lambda s: bearing_dist(lat, lon, s["lat"], s["lon"])[1])
            if bearing_dist(lat, lon, near["lat"], near["lon"])[1] < 200:
                fwi, dsrc = near["fwi"], "F"
                danger = 0 if fwi < 5 else 1 if fwi < 10 else 2 if fwi < 20 else 3 if fwi < 30 else 4
        # thunder now or in the next few hours; dry if little rain comes with it
        codes, pr = hourly.get("weather_code") or [], hourly.get("precipitation") or []
        thunder = [k for k, c in enumerate(codes) if c is not None and c >= 95] or ([0] if (wcode or 0) >= 95 else [])
        lightning = 0
        if thunder:
            lightning = 2 if max((pr[k] or 0) for k in thunder if k < len(pr)) < 2.5 and (rh or 100) < 60 else 1
        # visual range from fine smoke, capped by fog or precipitation
        pm, aqi = air.get("pm2_5"), air.get("us_aqi")
        vis_km = min(250.0, 870.0 / max(3.5, pm)) if pm is not None else None
        wvis = cur.get("visibility")
        if wvis is not None and wvis < 20000:
            vis_km = min(vis_km or 250.0, wvis / 1000)
        # fires seen from here
        near = []
        for x in feed.fires:
            brg, dist = bearing_dist(lat, lon, x["lat"], x["lon"])
            if abs(x["lat"] - lat) <= MAP_SPAN and abs(x["lon"] - lon) <= MAP_SPAN * 1.35 / math.cos(math.radians(lat)):
                near.append((dist, brg, x))
        near.sort(key=lambda t: t[0])
        in_range = [t for t in near if t[0] <= RANGE_KM]
        if in_range and in_range[0][0] <= COLUMN_KM:
            heading = round(in_range[0][1] - 14) % 360        # face the nearest smoke, a little off centre
        sel, saz = sun_pos(now, lat, lon)
        mel, maz, _ = moon_pos(now, lat, lon)
        vals = [rid, name, kind, f(lat, 2), f(lon, 2), f(heading, 0), f(sel, 2), f(saz, 1), f(mel, 2), f(maz, 1),
                str(local.month), f(temp), f(rh, 0), f(wind), f(cur.get("wind_gusts_10m")), f(cur.get("wind_direction_10m"), 0),
                f(cur.get("cloud_cover"), 0), f(wcode, 0), f(vis_km), f(pm), f(aqi, 0), str(smoke_at(feed.smoke, lon, lat)),
                "" if danger < 0 else str(danger), dsrc, f(fwi), f(rain_days, 0), f(snow_cm), "1" if closed else "0",
                str(lightning), str(len(in_range)), WX_TEXT.get(int(wcode), "") if wcode is not None else ""]
        lines = ["rg\t" + "\t".join(vals)]
        for k, (dist, brg, x) in enumerate(near[:12]):
            lines.append(f"fr\t{rid}\t{k}\t{x['name']}\t{x['state']}\t{brg:.0f}\t{dist:.0f}\t{x['acres']:.0f}\t"
                         f"{f(x['cont'], 0)}\t{x['lat']:.2f}\t{x['lon']:.2f}")
        span_lon = MAP_SPAN * (240 / 2) / ((240 - 34) / 2) / math.cos(math.radians(lat))
        grid = ""
        for gy in range(GRID):
            for gx in range(GRID):
                grid += str(smoke_at(feed.smoke, lon - span_lon + (gx + 0.5) * 2 * span_lon / GRID,
                                     lat + MAP_SPAN - (gy + 0.5) * 2 * MAP_SPAN / GRID))
        lines.append(f"sm\t{rid}\t{GRID}\t{GRID}\t{grid}")
        msgs.append("\n".join(lines))
        recs.append({"id": rid, "fires": len(in_range), "pm": pm, "danger": danger})
    return msgs, recs


def make_map():
    """Prints LOOKOUT_PTS / LOOKOUT_RUNS for firmware/lookout_map.h."""
    from .vistamap import line_map
    line_map("LOOKOUT", ["North America for the Fire Lookout map: Natural Earth 1:50m coastline and lakes (kind 0) and",
                         "country, state and province lines (kind 1); public domain. Points are longitude, latitude in",
                         "1/100 degree; runs are start, count, kind. Made by: python -m sensecap.lookout --make-map"],
             [("ne_50m_coastline", 0), ("ne_50m_lakes", 0), ("ne_50m_admin_1_states_provinces_lines", 1),
              ("ne_50m_admin_0_boundary_lines_land", 1)], [(-170.0, 22.0, -50.0, 72.0, 0)], 0.05)


async def run(args):
    screen = None if args.print else Screen(args.host, "set_lookout", "sensecap-lookout")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        await feed.poll(force=True)
        if "active" not in feed.meteo and len(feed.places()) > len(REGIONS):
            feed.meteo_at = 0            # the most active fire is only known after the first fire poll
            await feed.poll()
        last_sent = 0.0
        while True:
            await feed.poll()
            if time.time() - last_sent >= SEND_EVERY:
                msgs, recs = build(feed)
                if screen:
                    ok = True
                    for m in msgs:
                        ok = ok and await screen.send(m)
                    if ok:
                        last_sent = time.time()
                        log.info("sent %d regions", len(recs))
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print("\n====\n".join(msgs))
                    last_sent = time.time()
                    if args.once:
                        return
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-lookout.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="print the map arrays for firmware/lookout_map.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("lookout", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
