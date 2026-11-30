"""Feeds the Fire Watch firmware (firewatch.yaml) through the shared picture relay (picrelay.py): wildfires in the
United States and Canada as they look from satellites, with PC-drawn maps of the last day's heat detections and one
picture per large active fire.

  Detections    NASA FIRMS active fire CSVs, the public 24-hour files for the US and Canada from VIIRS on NOAA-20
                and NOAA-21: firms.modaps.eosdis.nasa.gov/data/active_fire/noaa-2{0,1}-viirs-c2/csv/
                J{1,2}_VIIRS_C2_{USA_contiguous_and_Hawaii,Canada}_24h.csv. No key is needed for these files (the
                FIRMS area API needs a MAP_KEY and is not used). Each satellite passes about twice a day. The Suomi
                NPP file has been empty since 2026-11-12, so it is not asked for. A detection is a 375 m pixel that
                was hotter than its surroundings: wildfires, but also farm and prescribed burns, gas flares and
                some industry. NASA data are free to use; FIRMS asks to be credited.
  Incidents     NIFC WFIGS current wildland fire incident locations (ArcGIS feature service on services3.arcgis.com,
                WFIGS_Incident_Locations_Current, US government open data): name, state, acres, percent contained,
                discovery time. "Active" here means a wildfire that is not declared out, is less than 100% contained
                and whose record changed in the last 30 days.
  Perimeters    NIFC WFIGS_Interagency_Perimeters_Current (same service), matched to incidents by IRWIN id.
  Canada        CWFIS (Natural Resources Canada) WFS layer public:m3_polygons_current: fire perimeters built from
                satellite hotspots, with first and last detection dates and area. They have no names or
                containment. A perimeter whose last detection is within three days counts as active. Open
                Government Licence - Canada.
  Imagery       NASA GIBS WMS (gibs.earthdata.nasa.gov, no key). Under the fire: the newest clear Harmonized
                Landsat Sentinel-2 scene (HLS, 30 m) from the last 30 days, otherwise the clearest VIIRS true color
                day (NOAA-20 or NOAA-21, 250 m) from the last four. In the corner: a GOES-East or GOES-West GeoColor
                view of the wider area, the newest 10-minute frame GIBS has (it runs about an hour behind). NASA
                imagery is free to use with credit; Landsat is USGS, Sentinel-2 is Copernicus (free and open); GOES
                is NOAA (public domain), GeoColor developed by CIRA.
  Weather       Open-Meteo current wind, gusts, humidity and temperature at each fire shown (CC BY 4.0), modelled.
  Maps          Natural Earth land, lakes and borders (public domain), the copies other firmwares keep in logs/.
  Not used      HPWREN, AlertWildfire and ALERTCalifornia cameras (automatic retrieval or reuse is restricted).

Slots: three maps (US West, US East, Canada and Alaska), a Maine and New England map with up to two fires there,
the twelve largest active fires, and up to four fires discovered in the last 24 hours. Fewer fires than slots: the
unused slots stay hidden, a slot that had a fire and lost it shows a plain notice, and the first slot of a group
with nothing in it says so.

Polling: incidents, perimeters and detections every 20 minutes, Canada every 30, weather every 30 minutes; the
picture on screen is redrawn every 10 minutes (a new GOES frame), the others hourly.

Run: uv run python -m sensecap.firewatch [--host sensecap-firewatch.local] [--print] [--once [--save DIR]]
"""
from __future__ import annotations

import asyncio
import csv
import datetime as dt
import hashlib
import io
import json
import math
import re
import time
from dataclasses import dataclass, field

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

from . import LOGS, picrelay
from .picrelay import AREA_H, AREA_W, UA, Fetcher, Shot, Source

FIRMS = "https://firms.modaps.eosdis.nasa.gov/data/active_fire/"
FIRMS_FILES = [f"{FIRMS}noaa-20-viirs-c2/csv/J1_VIIRS_C2_{a}_24h.csv" for a in ("USA_contiguous_and_Hawaii", "Canada")] + \
              [f"{FIRMS}noaa-21-viirs-c2/csv/J2_VIIRS_C2_{a}_24h.csv" for a in ("USA_contiguous_and_Hawaii", "Canada")]
ARC = "https://services3.arcgis.com/T4QMspbfLg3qTGWY/arcgis/rest/services/"
WFIGS_POINTS = ARC + "WFIGS_Incident_Locations_Current/FeatureServer/0/query"
WFIGS_PERIMS = ARC + "WFIGS_Interagency_Perimeters_Current/FeatureServer/0/query"
CWFIS = "https://cwfis.cfs.nrcan.gc.ca/geoserver/public/ows"
GIBS = "https://gibs.earthdata.nasa.gov/wms/epsg4326/best/wms.cgi"
METEO = "https://api.open-meteo.com/v1/forecast"
NE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"

DATA_AGE = 1200           # incidents, perimeters, detections
CANADA_AGE = 1800
WX_AGE = 1800
KEEP = 10 ** 9            # a dated image never changes
N_BIG, N_NEW, N_NE = 12, 4, 2
STALE_PIC = 20 * 86400    # a fire's satellite picture is marked STALE after this (clear days are rare in winter)
HLS_DAYS = 30             # how far back to look for a clear Landsat or Sentinel-2 scene
ACTIVE_DAYS = 30          # an incident record untouched for longer is not counted as active
BIG_ACRES = 100
HA = 2.47105              # acres per hectare
NEW_ENGLAND = {"ME", "NH", "VT", "MA", "RI", "CT"}

STATES = {
    "AL": "ALABAMA", "AK": "ALASKA", "AZ": "ARIZONA", "AR": "ARKANSAS", "CA": "CALIFORNIA", "CO": "COLORADO",
    "CT": "CONNECTICUT", "DE": "DELAWARE", "FL": "FLORIDA", "GA": "GEORGIA", "HI": "HAWAII", "ID": "IDAHO",
    "IL": "ILLINOIS", "IN": "INDIANA", "IA": "IOWA", "KS": "KANSAS", "KY": "KENTUCKY", "LA": "LOUISIANA",
    "ME": "MAINE", "MD": "MARYLAND", "MA": "MASSACHUSETTS", "MI": "MICHIGAN", "MN": "MINNESOTA",
    "MS": "MISSISSIPPI", "MO": "MISSOURI", "MT": "MONTANA", "NE": "NEBRASKA", "NV": "NEVADA",
    "NH": "NEW HAMPSHIRE", "NJ": "NEW JERSEY", "NM": "NEW MEXICO", "NY": "NEW YORK", "NC": "NORTH CAROLINA",
    "ND": "NORTH DAKOTA", "OH": "OHIO", "OK": "OKLAHOMA", "OR": "OREGON", "PA": "PENNSYLVANIA",
    "RI": "RHODE ISLAND", "SC": "SOUTH CAROLINA", "SD": "SOUTH DAKOTA", "TN": "TENNESSEE", "TX": "TEXAS",
    "UT": "UTAH", "VT": "VERMONT", "VA": "VIRGINIA", "WA": "WASHINGTON", "WV": "WEST VIRGINIA",
    "WI": "WISCONSIN", "WY": "WYOMING", "PR": "PUERTO RICO", "DC": "DISTRICT OF COLUMBIA",
}


# ---- slots and groups ---------------------------------------------------------------------------------------
# Maps: key, title, lon west, lon east, lat south, lat north, standard parallels (Lambert conformal conic).
MAPS = {
    "map-west": ("US WEST", -125.0, -101.5, 30.8, 49.4, (33.0, 45.0)),
    "map-east": ("US EAST", -101.5, -66.8, 24.3, 48.6, (33.0, 45.0)),
    "map-canada": ("CANADA AND ALASKA", -166.0, -53.0, 41.5, 70.0, (49.0, 77.0)),
    "map-ne": ("MAINE AND NEW ENGLAND", -73.8, -66.8, 40.9, 47.5, (42.0, 46.0)),
}
GROUPS = [  # name, colour, slot keys
    ("MAPS", 0xD8C8B0, ["map-west", "map-east", "map-canada"]),
    ("MAINE + NEW ENGLAND", 0x6FA8D8, ["map-ne"] + [f"ne-{k + 1}" for k in range(N_NE)]),
    ("LARGEST FIRES", 0xE8763A, [f"big-{k + 1}" for k in range(N_BIG)]),
    ("NEW IN 24 HOURS", 0xF0C040, [f"new-{k + 1}" for k in range(N_NEW)]),
]
SLOTS = [k for _, _, keys in GROUPS for k in keys]
FIRST, _f = [], 0
for _, _, _keys in GROUPS:
    FIRST.append(_f)
    _f += len(_keys)
GROUP_OF = [gi for gi, (_, _, keys) in enumerate(GROUPS) for _ in keys]


# ---- data ---------------------------------------------------------------------------------------------------
@dataclass
class Det:
    lat: float
    lon: float
    t: int          # unix time of the satellite pass
    frp: float      # fire radiative power, MW


@dataclass
class Fire:
    id: str
    name: str                 # cleaned, upper case, without "FIRE"
    region: str               # "COLORADO", "CANADA"
    code: str                 # "CO", "CAN"
    lat: float
    lon: float
    acres: float | None
    contained: float | None
    discovered: int           # unix, 0 unknown
    modified: int
    rings: list = field(default_factory=list)   # perimeter rings [(lon, lat), ...]
    perim_t: int = 0          # when the perimeter was mapped
    country: str = "US"


def parse_firms(text: str) -> list[Det]:
    """FIRMS VIIRS CSV rows as detections (low-confidence ones are kept: FIRMS shows them too)."""
    out = []
    for r in csv.DictReader(io.StringIO(text)):
        try:
            d, hm = r["acq_date"], r["acq_time"].zfill(4)
            t = dt.datetime(int(d[:4]), int(d[5:7]), int(d[8:10]), int(hm[:2]), int(hm[2:]), tzinfo=dt.timezone.utc)
            out.append(Det(float(r["latitude"]), float(r["longitude"]), int(t.timestamp()), float(r.get("frp") or 0)))
        except (KeyError, ValueError, TypeError, AttributeError):
            continue   # a cut or malformed row
    return out


def merge_dets(lists: list[list[Det]], now: float, window: int = 24 * 3600) -> list[Det]:
    """One list from several files (the US and Canada files overlap near the border), newer than window."""
    seen, out = set(), []
    for ls in lists:
        for d in ls:
            k = (round(d.lat, 4), round(d.lon, 4), d.t)
            if k in seen or now - d.t > window:
                continue
            seen.add(k)
            out.append(d)
    return out


def clean_name(raw: str) -> str:
    """'0449 PORCUPINE RIDGE' -> 'PORCUPINE RIDGE'; 'BEE HAVEN (2) (24-06)' -> 'BEE HAVEN'; 'Aspen Acres Fire' ->
    'ASPEN ACRES'."""
    s = re.sub(r"^\s*\d+\s+", "", raw or "")
    s = re.sub(r"\([^)]*\d[^)]*\)", "", s)
    s = re.sub(r"\s+", " ", s).strip().upper()
    s = re.sub(r"\s+FIRE$", "", s)
    return picrelay.screen_text(s, 40) or "UNNAMED"


def fire_title(f: Fire) -> str:
    if f.country == "CA":
        return f.name
    return f.name if re.search(r"\b(COMPLEX|FIRE|FIRES)$", f.name) else f.name + " FIRE"


def parse_incidents(js: dict) -> list[Fire]:
    out = []
    for ft in js.get("features") or []:
        a, g = ft.get("attributes") or {}, ft.get("geometry") or {}
        if g.get("x") is None or a.get("FireOutDateTime"):
            continue
        code = (a.get("POOState") or "US-").split("-")[-1].upper()
        out.append(Fire(
            id=str(a.get("IrwinID") or a.get("UniqueFireIdentifier") or a.get("IncidentName")),
            name=clean_name(a.get("IncidentName") or ""), region=STATES.get(code, code), code=code,
            lat=float(g["y"]), lon=float(g["x"]),
            acres=float(a["IncidentSize"]) if a.get("IncidentSize") is not None else None,
            contained=float(a["PercentContained"]) if a.get("PercentContained") is not None else None,
            discovered=int((a.get("FireDiscoveryDateTime") or 0) / 1000),
            modified=int((a.get("ModifiedOnDateTime_dt") or 0) / 1000)))
    return out


def parse_perimeters(js: dict) -> dict[str, tuple[list, int]]:
    """IRWIN id -> (rings of (lon, lat), unix time the perimeter was mapped)."""
    out = {}
    for ft in js.get("features") or []:
        a, g = ft.get("attributes") or {}, ft.get("geometry") or {}
        rings = [[(float(x), float(y)) for x, y in r] for r in g.get("rings") or [] if len(r) >= 3]
        if a.get("attr_IrwinID") and rings:
            out[str(a["attr_IrwinID"])] = (rings, int((a.get("poly_DateCurrent") or 0) / 1000))
    return out


def _iso(s: str) -> int:
    try:
        return int(dt.datetime.fromisoformat(s.replace("Z", "+00:00")).timestamp())
    except (AttributeError, ValueError):
        return 0


def parse_canada(js: dict, now: float, days: float = 3) -> list[Fire]:
    """CWFIS satellite perimeters whose last hotspot is within `days` (area in hectares)."""
    out = []
    for ft in js.get("features") or []:
        p, g = ft.get("properties") or {}, ft.get("geometry") or {}
        last, first = _iso(p.get("lastdate") or ""), _iso(p.get("firstdate") or "")
        if not last or now - last > days * 86400:
            continue
        polys = g.get("coordinates") or []
        polys = [polys] if g.get("type") == "Polygon" else polys
        rings = [[(float(x), float(y)) for x, y, *_ in poly[0]] for poly in polys if poly and len(poly[0]) >= 3]
        if not rings:
            continue
        pts = [pt for r in rings for pt in r]
        lon = sum(p_[0] for p_ in pts) / len(pts)
        lat = sum(p_[1] for p_ in pts) / len(pts)
        ns, ew = ("N", "W")
        out.append(Fire(id=f"cwfis-{round(lat, 3)}-{round(lon, 3)}-{first}",
                        name=f"FIRE AT {abs(lat):.1f}{ns} {abs(lon):.1f}{ew}", region="CANADA", code="CAN",
                        lat=lat, lon=lon, acres=float(p.get("area") or 0) * HA, contained=None, discovered=first,
                        modified=last, rings=rings, perim_t=last, country="CA"))
    return out


def is_active(f: Fire, now: float) -> bool:
    if f.country == "CA":
        return True     # parse_canada already kept only perimeters still growing
    if f.contained is not None and f.contained >= 100:
        return False
    return now - f.modified < ACTIVE_DAYS * 86400


def pick_big(fires: list[Fire], now: float, n: int = N_BIG) -> list[Fire]:
    act = [f for f in fires if is_active(f, now) and (f.acres or 0) >= BIG_ACRES]
    return sorted(act, key=lambda f: -(f.acres or 0))[:n]


def pick_new(fires: list[Fire], now: float, n: int = N_NEW) -> list[Fire]:
    new = [f for f in fires if f.discovered and 0 <= now - f.discovered <= 24 * 3600
           and (f.country == "CA" or f.contained is None or f.contained < 100)]
    return sorted(new, key=lambda f: (-(f.acres or 0), -f.discovered))[:n]


def pick_ne(fires: list[Fire], now: float, n: int = N_NE) -> list[Fire]:
    ne = [f for f in fires if f.code in NEW_ENGLAND and is_active(f, now)]
    return sorted(ne, key=lambda f: -(f.acres or 0))[:n]


def fire_box(f: Fire, min_half_km: float = 9.0) -> tuple[float, float, float, float]:
    """(west, south, east, north) around the perimeter (or the point), padded, at least min_half_km each way,
    shaped to the picture area (square pixels in plain longitude/latitude)."""
    if f.rings:
        xs = [p[0] for r in f.rings for p in r]
        ys = [p[1] for r in f.rings for p in r]
        cx, cy = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2
        hw = (max(xs) - min(xs)) / 2 * 1.35
        hh = (max(ys) - min(ys)) / 2 * 1.35
    else:
        cx, cy, hw, hh = f.lon, f.lat, 0.0, 0.0
    k = math.cos(math.radians(cy))
    hh = max(hh, min_half_km / 111.0)
    hw = max(hw, min_half_km / (111.0 * k))
    # square pixels: lon span * k / lat span = AREA_W / AREA_H
    if hw * k / hh > AREA_W / AREA_H:
        hh = hw * k * AREA_H / AREA_W
    else:
        hw = hh * AREA_W / AREA_H / k
    return cx - hw, cy - hh, cx + hw, cy + hh


def dets_in(box, dets: list[Det], pad: float = 0.0) -> list[Det]:
    w, s, e, n = box
    return [d for d in dets if w - pad <= d.lon <= e + pad and s - pad <= d.lat <= n + pad]


def dets_near(f: Fire, dets: list[Det], km: float = 3.0) -> list[Det]:
    """Detections inside the perimeter's box padded by km, or within 8 km of the point without a perimeter."""
    k = math.cos(math.radians(f.lat))
    if f.rings:
        xs = [p[0] for r in f.rings for p in r]
        ys = [p[1] for r in f.rings for p in r]
        pl, pa = km / (111 * k), km / 111
        return [d for d in dets if min(xs) - pl <= d.lon <= max(xs) + pl and min(ys) - pa <= d.lat <= max(ys) + pa]
    return [d for d in dets if math.hypot((d.lon - f.lon) * 111 * k, (d.lat - f.lat) * 111) <= 8.0]


def fmt_int(v: float) -> str:
    return f"{round(v):,}"


def size_line(acres: float | None) -> str:
    if acres is None:
        return "SIZE NOT REPORTED"
    km2 = acres / 247.105
    k = f"{km2:.2f}" if km2 < 1 else f"{km2:.1f}" if km2 < 10 else fmt_int(km2)
    a = f"{acres:.1f}" if acres < 10 else fmt_int(acres)
    if km2 < 0.01:
        k = "UNDER 0.01"
    return f"{a} ACRE{'S' if acres != 1 else ''} ({k} SQ KM)"


def day_str(t: int) -> str:
    d = dt.datetime.fromtimestamp(t, dt.timezone.utc)
    return f"{d:%b} {d.day}, {d.year}".upper()


def hm_str(t: int) -> str:
    d = dt.datetime.fromtimestamp(t, dt.timezone.utc)
    return f"{d:%b} {d.day} {d:%H:%M} UTC".upper()


COMPASS = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"]


def weather_lines(cur: dict | None) -> list[str]:
    """Card lines from Open-Meteo's current block (mph, Fahrenheit)."""
    if not cur or cur.get("wind_speed_10m") is None:
        return []
    mph = round(cur["wind_speed_10m"])
    w = "WIND CALM" if mph < 1 else f"WIND {COMPASS[int(((cur.get('wind_direction_10m') or 0) + 22.5) // 45) % 8]} {mph} MPH"
    g = cur.get("wind_gusts_10m")
    if g is not None and round(g) >= mph + 3:
        w += f", GUSTS {round(g)}"
    out = [w]
    parts = []
    if cur.get("relative_humidity_2m") is not None:
        parts.append(f"HUMIDITY {round(cur['relative_humidity_2m'])}%")
    if cur.get("temperature_2m") is not None:
        parts.append(f"{round(cur['temperature_2m'])}°F")
    if parts:
        out.append(", ".join(parts))
    return out


# ---- drawing ------------------------------------------------------------------------------------------------
S2 = 2                        # pictures are drawn at twice the size and scaled down by the relay
CW, CH = AREA_W * S2, AREA_H * S2
_FONTS: dict[int, ImageFont.ImageFont] = {}


def font(size: int):
    if size not in _FONTS:
        try:
            _FONTS[size] = ImageFont.load_default(size=size)
        except TypeError:
            _FONTS[size] = ImageFont.load_default()
    return _FONTS[size]


def _outlined(d: ImageDraw.ImageDraw, xy, text, size, fill, anchor="la", halo=(0, 0, 0)):
    d.text(xy, text, font=font(size), fill=fill, anchor=anchor, stroke_width=max(2, size // 9), stroke_fill=halo)


def glow_layer(size, pts: list[tuple[float, float, float]], core=(255, 236, 170), glow=(255, 110, 20)) -> np.ndarray:
    """Additive glowing dots: (x, y, strength 0..1). Returns float RGB 0..1 to add to the picture."""
    w, h = size
    a = Image.new("L", size, 0)
    b = Image.new("L", size, 0)
    da, db = ImageDraw.Draw(a), ImageDraw.Draw(b)
    for x, y, s in pts:
        r = 7 + 5 * s
        da.ellipse([x - r, y - r, x + r, y + r], fill=int(150 + 105 * s))
        rc = 2.2 + 1.6 * s
        db.ellipse([x - rc, y - rc, x + rc, y + rc], fill=255)
    ga = np.asarray(a.filter(ImageFilter.GaussianBlur(9)), dtype=np.float32) / 255
    gb = np.asarray(b.filter(ImageFilter.GaussianBlur(1.2)), dtype=np.float32) / 255
    out = ga[:, :, None] * (np.array(glow, dtype=np.float32) / 255) * 1.6 + gb[:, :, None] * (np.array(core) / 255)
    return out


def add_light(im: Image.Image, light: np.ndarray) -> Image.Image:
    a = np.asarray(im.convert("RGB"), dtype=np.float32) / 255
    return Image.fromarray((np.clip(a + light, 0, 1) * 255).astype(np.uint8))


class LCC:
    """Lambert conformal conic on a sphere, x east and y north in Earth radii."""

    def __init__(self, lon0, lat0, p1, p2):
        f1, f2, f0 = map(math.radians, (p1, p2, lat0))
        self.n = math.log(math.cos(f1) / math.cos(f2)) / math.log(math.tan(math.pi / 4 + f2 / 2) /
                                                                    math.tan(math.pi / 4 + f1 / 2))
        self.F = math.cos(f1) * math.tan(math.pi / 4 + f1 / 2) ** self.n / self.n
        self.r0 = self.F / math.tan(math.pi / 4 + f0 / 2) ** self.n
        self.lon0 = lon0

    def __call__(self, lon, lat):
        lon, lat = np.asarray(lon, dtype=np.float64), np.asarray(lat, dtype=np.float64)
        r = self.F / np.tan(math.pi / 4 + np.radians(np.clip(lat, -85, 89.5)) / 2) ** self.n
        t = self.n * np.radians(lon - self.lon0)
        return r * np.sin(t), self.r0 - r * np.cos(t)


_GEO: dict[str, list] = {}


def _geojson(name: str) -> dict:
    path = LOGS / f"{name}.geojson"
    if not path.exists():
        import httpx
        with httpx.Client(headers={"User-Agent": UA}, timeout=180, follow_redirects=True) as h:
            r = h.get(NE + f"{name}.geojson")
            r.raise_for_status()
            path.write_bytes(r.content)
    return json.loads(path.read_text(encoding="utf-8"))


def geo_parts(name: str) -> list[np.ndarray]:
    """Every outer ring (polygons) or line (lines) of a Natural Earth layer as an (n, 2) lon/lat array."""
    if name not in _GEO:
        out = []
        for f in _geojson(name)["features"]:
            g = f.get("geometry") or {}
            t, c = g.get("type"), g.get("coordinates") or []
            if t == "Polygon":
                out.append(np.array(c[0])[:, :2])
            elif t == "MultiPolygon":
                out += [np.array(p[0])[:, :2] for p in c]
            elif t == "LineString":
                out.append(np.array(c)[:, :2])
            elif t == "MultiLineString":
                out += [np.array(p)[:, :2] for p in c]
        _GEO[name] = [a for a in out if len(a) >= 2]
    return _GEO[name]


def _box_filter(parts, w, s, e, n, pad=3.0):
    return [a for a in parts if a[:, 0].max() >= w - pad and a[:, 0].min() <= e + pad
            and a[:, 1].max() >= s - pad and a[:, 1].min() <= n + pad]


BG = (8, 11, 16)
SEA = (13, 22, 33)
LAND = (44, 44, 41)
LAND_EDGE = (78, 76, 70)
LINE = (70, 70, 66)
BORDER = (104, 100, 92)
INK = (236, 232, 222)
DIM = (160, 156, 146)
FIRE_RING = (255, 244, 230)


@dataclass
class MapFire:
    name: str
    lat: float
    lon: float
    acres: float | None


def draw_map(key: str, dets: list[Det], fires: list[MapFire], now: float, detail: bool = False) -> Image.Image:
    """A Lambert map of the region: land, lakes, borders, every detection of the last 24 hours as a glowing dot
    (newer ones brighter), and active named fires over 100 acres as rings labelled with their size."""
    title, w0, e0, s0, n0, (p1, p2) = MAPS[key]
    proj = LCC((w0 + e0) / 2, (s0 + n0) / 2, p1, p2)
    top, bottom = 34 * S2, CH - 40 * S2
    # the region's outline, sampled along its edges, sets the scale
    edge_lon = np.concatenate([np.linspace(w0, e0, 40), np.full(40, e0), np.linspace(e0, w0, 40), np.full(40, w0)])
    edge_lat = np.concatenate([np.full(40, s0), np.linspace(s0, n0, 40), np.full(40, n0), np.linspace(n0, s0, 40)])
    ex, ey = proj(edge_lon, edge_lat)
    x0, x1, y0, y1 = ex.min(), ex.max(), ey.min(), ey.max()
    sc = min((CW - 8 * S2) / (x1 - x0), (bottom - top) / (y1 - y0))
    ox = (CW - (x1 - x0) * sc) / 2 - x0 * sc
    oy = top + (bottom - top - (y1 - y0) * sc) / 2 + y1 * sc

    def xy(lon, lat):
        x, y = proj(lon, lat)
        return ox + x * sc, oy - y * sc

    im = Image.new("RGB", (CW, CH), SEA)
    d = ImageDraw.Draw(im)
    res = "10m" if detail else "50m"
    for a in _box_filter(geo_parts(f"ne_{res}_land"), w0, s0, e0, n0, 8):
        X, Y = xy(a[:, 0], a[:, 1])
        d.polygon(list(zip(X.tolist(), Y.tolist())), fill=LAND, outline=LAND_EDGE)
    for a in _box_filter(geo_parts(f"ne_{res}_lakes"), w0, s0, e0, n0):
        X, Y = xy(a[:, 0], a[:, 1])
        d.polygon(list(zip(X.tolist(), Y.tolist())), fill=SEA, outline=LAND_EDGE)
    for name, colour, width in ((f"ne_{res}_admin_1_states_provinces_lines", LINE, S2),
                                ("ne_50m_admin_0_boundary_lines_land", BORDER, 2 * S2)):
        for a in _box_filter(geo_parts(name), w0, s0, e0, n0):
            X, Y = xy(a[:, 0], a[:, 1])
            d.line(list(zip(X.tolist(), Y.tolist())), fill=colour, width=width)
    # detections
    pts = []
    inside = [q for q in dets if w0 - 1 <= q.lon <= e0 + 1 and s0 - 1 <= q.lat <= n0 + 1]
    if inside:
        X, Y = xy(np.array([q.lon for q in inside]), np.array([q.lat for q in inside]))
        for q, x, y in zip(inside, X, Y):
            if 0 <= x < CW and top <= y < bottom:
                age = max(0.0, min(1.0, (now - q.t) / 86400))
                pts.append((float(x), float(y), 1.0 - 0.75 * age))
    im = add_light(im, glow_layer(im.size, pts))
    d = ImageDraw.Draw(im)
    # named fires: rings, labels placed where they do not overlap
    taken: list[tuple[float, float, float, float]] = []
    rings = []
    for fz in sorted(fires, key=lambda z: -(z.acres or 0)):
        if not (w0 <= fz.lon <= e0 and s0 <= fz.lat <= n0):
            continue
        x, y = (float(v) for v in xy(fz.lon, fz.lat))
        r = (9 + min(10, math.sqrt((fz.acres or 0) / 1000) * 2)) * S2 / 2 + 4
        d.ellipse([x - r, y - r, x + r, y + r], outline=(0, 0, 0), width=5)
        d.ellipse([x - r, y - r, x + r, y + r], outline=FIRE_RING, width=3)
        taken.append((x - r, y - r, x + r, y + r))   # labels keep off every ring
        rings.append((fz, x, y, r))
    shown = len(rings)
    for fz, x, y, r in rings[:9]:
        label = f"{fz.name} {fmt_int(fz.acres)} AC" if fz.acres else fz.name
        fs = 13 * S2
        tw = d.textlength(label, font=font(fs))
        spots = [(x + r + 6, y, "lm"), (x - r - 6, y, "rm"), (x, y - r - 6, "md"), (x, y + r + 6, "ma")]
        for dy in (1.4, -1.4, 2.8, -2.8):   # crowded: slide the label up or down beside its ring
            spots += [(x + r + 6, y + dy * fs, "lm"), (x - r - 6, y + dy * fs, "rm")]
        for lx, ly, anc in spots:
            bx0 = lx if anc == "lm" else lx - tw if anc == "rm" else lx - tw / 2
            by0 = ly - fs / 2 if anc in ("lm", "rm") else ly - fs if anc == "md" else ly
            rect = (bx0 - 4, by0 - 4, bx0 + tw + 4, by0 + fs + 4)
            if rect[0] < 4 or rect[2] > CW - 4 or rect[1] < top or rect[3] > bottom:
                continue
            if any(not (rect[2] < t[0] or rect[0] > t[2] or rect[3] < t[1] or rect[1] > t[3]) for t in taken):
                continue
            taken.append(rect)
            _outlined(d, (lx, ly), label, fs, INK, anchor=anc)
            break
    # header and legend
    d.rectangle([0, 0, CW, top - 1], fill=BG)
    d.rectangle([0, bottom, CW, CH], fill=BG)
    d.text((14 * S2, 8 * S2), title, font=font(17 * S2), fill=INK)
    d.text((CW - 14 * S2, 10 * S2), "LAST 24 HOURS", font=font(13 * S2), fill=DIM, anchor="ra")
    ly = bottom + 12 * S2
    lg = glow_layer((CW, CH), [(20 * S2, ly + 7 * S2, 1.0)])
    im = add_light(im, lg)
    d = ImageDraw.Draw(im)
    d.text((30 * S2, ly), "SATELLITE HEAT DETECTION", font=font(12 * S2), fill=DIM)
    x2 = 30 * S2 + d.textlength("SATELLITE HEAT DETECTION", font=font(12 * S2)) + 24 * S2
    d.ellipse([x2, ly + 1 * S2, x2 + 12 * S2, ly + 13 * S2], outline=FIRE_RING, width=3)
    d.text((x2 + 18 * S2, ly), "ACTIVE FIRE OVER 100 ACRES", font=font(12 * S2), fill=DIM)
    if not shown:
        msg = "NO ACTIVE NAMED FIRES OVER 100 ACRES"
        _outlined(d, (CW / 2, top + 14 * S2), msg, 14 * S2, (255, 214, 150), anchor="ma")
    return im


def message_picture(head: str, lines: list[str]) -> Image.Image:
    """A plain notice for a slot with nothing to show: a heading and a few lines, no artwork."""
    im = Image.new("RGB", (CW, CH), BG)
    d = ImageDraw.Draw(im)
    y = CH * 0.36
    d.text((CW / 2, y), head, font=font(24 * S2), fill=INK, anchor="ma")
    y += 44 * S2
    for ln in lines:
        d.text((CW / 2, y), ln, font=font(14 * S2), fill=DIM, anchor="ma")
        y += 24 * S2
    return im


def _scale_bar(d: ImageDraw.ImageDraw, box, x, y):
    """Miles and kilometres along the bottom-left of a fire picture."""
    w, s, e, n = box
    km_per_px = (e - w) * 111.32 * math.cos(math.radians((s + n) / 2)) / CW
    target = CW * 0.22 * km_per_px * 0.621371
    mi = next(v for v in (0.5, 1, 2, 5, 10, 20, 50, 100, 200) if v >= target * 0.6)
    px = mi / 0.621371 / km_per_px
    d.rectangle([x - 4, y - 6, x + px + 4, y + 8], fill=None)
    d.line([(x, y), (x + px, y)], fill=(0, 0, 0), width=9)
    d.line([(x, y), (x + px, y)], fill=INK, width=4)
    for xx in (x, x + px):
        d.line([(xx, y - 8), (xx, y + 8)], fill=INK, width=3)
    lab = f"{mi:g} MI  ({mi / 0.621371:.0f} KM)" if mi >= 2 else f"{mi:g} MI  ({mi / 0.621371:.1f} KM)"
    _outlined(d, (x, y - 14), lab, 12 * S2, INK, anchor="ld")


def compose_fire(base: Image.Image | None, base_label: str, box, f: Fire, dets: list[Det], now: float,
                 inset: Image.Image | None, inset_label: str, inset_box) -> Image.Image:
    """The fire picture: the satellite view (or a dark field when there is none), the perimeter, the last day's
    detections, a scale bar, and the GOES inset of the wider area in the top right."""
    w, s, e, n = box
    im = base.convert("RGB").resize((CW, CH), Image.LANCZOS) if base is not None else Image.new("RGB", (CW, CH), (24, 24, 22))

    def xy(lon, lat):
        return (lon - w) / (e - w) * CW, (n - lat) / (n - s) * CH

    d = ImageDraw.Draw(im)
    for r in f.rings:
        pts = [xy(*p) for p in r]
        d.line(pts + [pts[0]], fill=(0, 0, 0), width=8, joint="curve")
    for r in f.rings:
        pts = [xy(*p) for p in r]
        d.line(pts + [pts[0]], fill=(255, 92, 40), width=4, joint="curve")
    pts = []
    for q in dets:
        x, y = xy(q.lon, q.lat)
        if -20 <= x <= CW + 20 and -20 <= y <= CH + 20:
            age = max(0.0, min(1.0, (now - q.t) / 86400))
            pts.append((x, y, 1.0 - 0.7 * age))
    if pts:
        im = add_light(im, glow_layer(im.size, pts))
    if not f.rings and not pts:   # no perimeter and nothing detected: mark the reported point
        d = ImageDraw.Draw(im)
        x, y = xy(f.lon, f.lat)
        for col, wd in (((0, 0, 0), 7), ((255, 92, 40), 3)):
            d.ellipse([x - 16, y - 16, x + 16, y + 16], outline=col, width=wd)
    d = ImageDraw.Draw(im)
    _outlined(d, (12 * S2, 10 * S2), base_label, 12 * S2, INK, anchor="la")
    _scale_bar(d, box, 14 * S2, CH - 14 * S2)
    if inset is not None:
        iw, ih = 150 * S2, 140 * S2
        x0, y0 = CW - iw - 10 * S2, 10 * S2
        ins = inset.convert("RGB").resize((iw, ih), Image.LANCZOS)
        di = ImageDraw.Draw(ins)
        if inset_box:
            iw_, is_, ie_, in_ = inset_box
            bx0, bx1 = (w - iw_) / (ie_ - iw_) * iw, (e - iw_) / (ie_ - iw_) * iw
            by0, by1 = (in_ - n) / (in_ - is_) * ih, (in_ - s) / (in_ - is_) * ih
            di.rectangle([bx0, by0, bx1, by1], outline=(255, 92, 40), width=3)
        im.paste(ins, (x0, y0))
        d.rectangle([x0 - 2, y0 - 2, x0 + iw + 1, y0 + ih + 1], outline=(0, 0, 0), width=2)
        d.rectangle([x0 - 4, y0 - 4, x0 + iw + 3, y0 + ih + 3], outline=(200, 196, 186), width=2)
        _outlined(d, (x0 + iw, y0 + ih + 8), inset_label, 11 * S2, INK, anchor="ra")
    return im


# ---- the source ---------------------------------------------------------------------------------------------
def pass_time(day: dt.date, lon: float, local: float = 13.5) -> int:
    """About when a daytime pass crosses this longitude on that UTC date: VIIRS at 13:30 local solar time,
    Landsat and Sentinel-2 at about 10:30."""
    hours = local - lon / 15.0
    return int(dt.datetime(day.year, day.month, day.day, tzinfo=dt.timezone.utc).timestamp() + hours * 3600)


def nodata_share(im: Image.Image) -> float:
    """Share of a GIBS picture that is empty (pure black: outside the swaths or not processed yet)."""
    g = np.asarray(im.convert("L").resize((96, 90)), dtype=np.uint8)
    return float((g <= 2).mean())


def cloud_share(im: Image.Image) -> float:
    """Share of a picture that is bright and colourless: cloud (or snow)."""
    a = np.asarray(im.convert("RGB").resize((96, 90)), dtype=np.int16)
    return float(((a.mean(axis=2) > 165) & (a.max(axis=2) - a.min(axis=2) < 32)).mean())


class FireWatch(Source):
    name = "firewatch"
    title = "FIRE WATCH"
    slots = SLOTS
    groups = [(name, colour, FIRST[gi], len(keys)) for gi, (name, colour, keys) in enumerate(GROUPS)]

    def __init__(self):
        self.cur = 0
        self.fires: list[Fire] = []       # US incidents (all not out) plus active Canadian perimeters
        self.canada: list[Fire] = []
        self.dets: list[Det] = []
        self.data_at = self.canada_at = self.wx_at = 0.0
        self.data_ok = self.canada_ok = self.dets_ok = False
        self.lists: dict[str, list[Fire]] = {"big": [], "new": [], "ne": []}
        self.wx: dict[str, dict] = {}
        self.goes: dict[str, int] = {}    # satellite -> newest frame found
        self.goes_checked: dict[str, float] = {}
        self.filled: set[int] = set()
        self.pruned = 0.0
        self.lock = asyncio.Lock()

    # ---- relay hooks ---------------------------------------------------------------------------------------
    def interval(self, i, on_screen):
        if on_screen:
            return 600
        return 1800 if GROUP_OF[i] == GROUP_OF[self.cur] else 3600

    def _ring(self, cur):
        g = GROUP_OF[cur]
        first, n = FIRST[g], len(GROUPS[g][2])
        out = [cur]
        for dd in range(1, n):
            for j in (first + (cur - first + dd) % n, first + (cur - first - dd) % n):
                if j not in out:
                    out.append(j)
        return out

    def order(self, cur):
        return self._ring(cur)

    def on_view(self, cur):
        self.cur = cur
        return self._ring(cur)[1:3]

    def _fire_of(self, i: int) -> Fire | None:
        key = SLOTS[i]
        if "-" not in key or key.startswith("map"):
            return None
        kind, k = key.split("-")
        ls = self.lists.get(kind, [])
        return ls[int(k) - 1] if int(k) - 1 < len(ls) else None

    def card_subs(self, i):
        f = self._fire_of(i)
        if not f:
            return []
        return weather_lines(self.wx.get(f.id))

    async def tick(self, f: Fetcher):
        await self._refresh(f)

    # ---- data ----------------------------------------------------------------------------------------------
    async def _refresh(self, f: Fetcher):
        async with self.lock:
            now = time.time()
            if now - self.data_at >= DATA_AGE:
                self.data_at = now
                await self._load_us(f, now)
            if now - self.canada_at >= CANADA_AGE:
                self.canada_at = now
                await self._load_canada(f, now)
            allf = self.fires + self.canada
            self.lists = {"big": pick_big(allf, now), "new": pick_new(allf, now), "ne": pick_ne(allf, now)}
            if now - self.wx_at >= WX_AGE or any(x.id not in self.wx for ls in self.lists.values() for x in ls):
                self.wx_at = now
                await self._weather(f)
            self._prune(f)

    async def _load_us(self, f: Fetcher, now: float):
        try:
            js = await f.json(WFIGS_POINTS, DATA_AGE - 60, where="IncidentTypeCategory='WF' AND FireOutDateTime IS NULL",
                              outFields="IncidentName,POOState,IncidentSize,PercentContained,FireDiscoveryDateTime,"
                                        "ModifiedOnDateTime_dt,IrwinID,UniqueFireIdentifier,FireOutDateTime",
                              outSR="4326", resultRecordCount="2000", f="json")
            fires = parse_incidents(js)
            try:
                pj = await f.json(WFIGS_PERIMS, DATA_AGE - 60, where="1=1", outFields="attr_IrwinID,poly_DateCurrent",
                                  returnGeometry="true", outSR="4326", geometryPrecision="4",
                                  maxAllowableOffset="0.0008", resultRecordCount="2000", f="json")
                per = parse_perimeters(pj)
            except Exception as exc:
                picrelay.log.info("perimeters: %s", exc)
                per = {}
            for x in fires:
                if x.id in per:
                    x.rings, x.perim_t = per[x.id]
            self.fires = fires
            self.data_ok = True
            picrelay.log.info("WFIGS: %d incidents not out, %d active, %d with perimeters", len(fires),
                              sum(is_active(x, now) for x in fires), sum(bool(x.rings) for x in fires))
        except Exception as exc:
            picrelay.log.warning("WFIGS: %s", exc)
        lists = []
        for url in FIRMS_FILES:
            try:
                body, _ = await f.get(url, DATA_AGE - 60)
                lists.append(parse_firms(body.decode("utf-8", "replace")))
            except Exception as exc:
                picrelay.log.info("FIRMS %s: %s", url.rsplit("/", 1)[-1], exc)
        if lists:
            self.dets = merge_dets(lists, now)
            self.dets_ok = True
            picrelay.log.info("FIRMS: %d detections in the last 24 hours", len(self.dets))

    async def _load_canada(self, f: Fetcher, now: float):
        since = dt.datetime.fromtimestamp(now - 3 * 86400, dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
        try:
            js = await f.json(CWFIS, CANADA_AGE - 60, service="WFS", version="1.0.0", request="GetFeature",
                              typeName="public:m3_polygons_current", outputFormat="application/json",
                              srsName="EPSG:4326", maxFeatures="500", CQL_FILTER=f"lastdate AFTER {since}")
            self.canada = parse_canada(js, now)
            self.canada_ok = True
            picrelay.log.info("CWFIS: %d growing perimeters", len(self.canada))
        except Exception as exc:
            picrelay.log.warning("CWFIS: %s", exc)

    async def _weather(self, f: Fetcher):
        fires = {x.id: x for ls in self.lists.values() for x in ls}
        if not fires:
            return
        ids = list(fires)
        try:
            r = await f.http.get(METEO, params={
                "latitude": ",".join(f"{fires[k].lat:.3f}" for k in ids),
                "longitude": ",".join(f"{fires[k].lon:.3f}" for k in ids),
                "current": "temperature_2m,relative_humidity_2m,wind_speed_10m,wind_direction_10m,wind_gusts_10m",
                "wind_speed_unit": "mph", "temperature_unit": "fahrenheit"}, timeout=40)
            r.raise_for_status()
            js = r.json()
            js = js if isinstance(js, list) else [js]
            for k, row in zip(ids, js):
                if row.get("current"):
                    self.wx[k] = row["current"]
        except Exception as exc:
            picrelay.log.info("Open-Meteo: %s", exc)

    def _prune(self, f: Fetcher):
        """Dated imagery piles up: drop cache files untouched for a week, once a day."""
        if time.time() - self.pruned < 86400:
            return
        self.pruned = time.time()
        cutoff = time.time() - 7 * 86400
        for p in f.dir.glob("*.*"):
            try:
                if p.suffix in (".bin", ".json") and p.stat().st_mtime < cutoff:
                    p.unlink()
            except OSError:
                pass

    # ---- imagery -------------------------------------------------------------------------------------------
    @staticmethod
    def _wms(layer: str, box, w: int, h: int, when: str | None) -> dict:
        west, south, east, north = box
        p = {"SERVICE": "WMS", "REQUEST": "GetMap", "VERSION": "1.3.0", "LAYERS": layer, "STYLES": "",
             "CRS": "EPSG:4326", "BBOX": f"{south:.5f},{west:.5f},{north:.5f},{east:.5f}", "WIDTH": str(w),
             "HEIGHT": str(h), "FORMAT": "image/jpeg"}
        if when:
            p["TIME"] = when
        return p

    async def _imagery(self, f: Fetcher, box) -> tuple[Image.Image, str, int] | None:
        """The satellite view under the fire: (image, label, approximate time).

        First choice: the newest clear Harmonized Landsat Sentinel-2 scene (30 m) from the last 30 days, which
        GIBS has about three days after the pass; then the least cloudy of the partly cloudy ones. Otherwise the
        clearest VIIRS true color day (250 m) from the last four, newer ones preferred. Clouds are judged crudely (bright, colourless pixels), so snow counts as
        cloud too."""
        today = dt.datetime.now(dt.timezone.utc).date()
        lon = (box[0] + box[2]) / 2
        now = time.time()
        fallback = None   # the least cloudy HLS scene that is not clear, used before a cloudy VIIRS day
        for back in range(1, HLS_DAYS + 1):
            day = today - dt.timedelta(days=back)
            for sat, layer in (("SENTINEL-2", "HLS_S30_Nadir_BRDF_Adjusted_Reflectance"),
                               ("LANDSAT", "HLS_L30_Nadir_BRDF_Adjusted_Reflectance")):
                try:
                    im, _, _ = await f.image(GIBS, 6 * 3600 if back <= 6 else KEEP,
                                             **self._wms(layer, box, AREA_W, AREA_H, day.isoformat()))
                except Exception as exc:
                    picrelay.log.info("GIBS %s %s: %s", layer, day, exc)
                    continue
                nd = nodata_share(im)
                if nd > 0.08:
                    continue
                cl = cloud_share(im)
                got = (im, f"{sat} (HLS), {day:%b} {day.day}".upper(), pass_time(day, lon, 10.5))
                if nd < 0.02 and cl < 0.12:
                    return got
                if cl < 0.35 and (fallback is None or cl + nd < fallback[1]):
                    fallback = (got, cl + nd)
        if fallback:
            return fallback[0]
        best = None
        for back in range(0, 4):
            day = today - dt.timedelta(days=back)
            if pass_time(day, lon) > now - 2 * 3600:
                continue   # the day's pass over here has not happened or is not processed yet
            for sat, layer in (("NOAA-20", "VIIRS_NOAA20_CorrectedReflectance_TrueColor"),
                               ("NOAA-21", "VIIRS_NOAA21_CorrectedReflectance_TrueColor")):
                try:
                    im, _, _ = await f.image(GIBS, 3600 if back == 0 else KEEP,
                                             **self._wms(layer, box, AREA_W, AREA_H, day.isoformat()))
                except Exception as exc:
                    picrelay.log.info("GIBS %s %s: %s", layer, day, exc)
                    continue
                nd = nodata_share(im)
                if nd > 0.3:
                    continue
                score = cloud_share(im) + nd + 0.08 * back
                if best is None or score < best[3]:
                    best = (im, f"{sat} VIIRS, {day:%b} {day.day}".upper(), pass_time(day, lon), score)
        return best[:3] if best else None

    async def _goes_time(self, f: Fetcher, sat: str) -> int | None:
        """The newest GOES GeoColor frame GIBS has for this satellite (frames are every 10 minutes, about an hour
        behind, with gaps; a missing frame comes back black). Looked for at most every 10 minutes."""
        now = time.time()
        if now - self.goes_checked.get(sat, 0) < 600:
            return self.goes.get(sat)
        self.goes_checked[sat] = now
        known = self.goes.get(sat, 0)
        t0 = int(now) // 600 * 600 - 1800
        for k in range(18):
            t = t0 - k * 600
            if t <= known:
                break
            when = dt.datetime.fromtimestamp(t, dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
            try:
                r = await f.http.get(GIBS, params=self._wms(f"GOES-{sat}_ABI_GeoColor", (-101, 37, -99, 39), 8, 8, when),
                                     timeout=30)
                im = Image.open(io.BytesIO(r.content))
                if np.asarray(im.convert("L")).mean() > 3:
                    self.goes[sat] = t
                    break
            except Exception as exc:
                picrelay.log.info("GOES-%s %s: %s", sat, when, exc)
                break
        return self.goes.get(sat)

    async def _goes_inset(self, f: Fetcher, lat: float, lon: float):
        sat = "West" if lon < -106 else "East"
        t = await self._goes_time(f, sat)
        if not t:
            return None, "", None
        k = math.cos(math.radians(lat))
        hh = 1.6
        hw = hh * 150 / 140 / k
        box = (lon - hw, lat - hh, lon + hw, lat + hh)
        when = dt.datetime.fromtimestamp(t, dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
        try:
            im, _, _ = await f.image(GIBS, KEEP, **self._wms(f"GOES-{sat}_ABI_GeoColor", box, 300, 280, when))
        except Exception as exc:
            picrelay.log.info("GOES inset: %s", exc)
            return None, "", None
        d = dt.datetime.fromtimestamp(t, dt.timezone.utc)
        return im, f"GOES-{sat.upper()} {d:%H:%M} UTC", box

    # ---- pictures ------------------------------------------------------------------------------------------
    async def fetch(self, f: Fetcher, i: int):
        await self._refresh(f)
        key = SLOTS[i]
        if key.startswith("map"):
            return await self._map(key)
        kind, k = key.split("-")
        k = int(k) - 1
        ls = self.lists.get(kind, [])
        if not self.data_ok:
            return None
        if k < len(ls):
            self.filled.add(i)
            return await self._fire(f, ls[k], kind, k)
        if k == 0 and kind in ("big", "new"):
            return self._nothing(kind)
        if i in self.filled:
            return self._emptied(kind, k)
        return None

    def _shot(self, im: Image.Image, slot: str, **kw) -> Shot:
        key = f"{slot}-{hashlib.sha1(im.tobytes()).hexdigest()[:12]}"
        return Shot(im, key, max_crop=0.0, linear=False, **kw)

    async def _map(self, key: str) -> Shot:
        now = time.time()
        allf = self.fires + self.canada
        big = [MapFire(x.name, x.lat, x.lon, x.acres) for x in allf if is_active(x, now) and (x.acres or 0) >= BIG_ACRES]
        im = await asyncio.to_thread(draw_map, key, self.dets, big, now, key == "map-ne")
        title, w0, e0, s0, n0, _ = MAPS[key]
        n_det = sum(w0 <= q.lon <= e0 and s0 <= q.lat <= n0 for q in self.dets)
        here = sorted([z for z in big if w0 <= z.lon <= e0 and s0 <= z.lat <= n0], key=lambda z: -(z.acres or 0))
        subs = [f"{fmt_int(n_det)} HEAT DETECTION{'S' if n_det != 1 else ''} IN 24 HOURS" if self.dets_ok
                else "DETECTIONS NOT LOADED YET"]
        if here:
            subs.append(f"{len(here)} ACTIVE FIRE{'S' if len(here) != 1 else ''} OVER 100 ACRES")
            subs.append(f"LARGEST: {here[0].name}"[:37])
            subs.append(size_line(here[0].acres))
        else:
            subs.append("NO ACTIVE NAMED FIRES OVER 100 ACRES")
        if key == "map-ne":
            small = [x for x in self.fires if x.code in NEW_ENGLAND and is_active(x, now) and (x.acres or 0) < BIG_ACRES]
            if small:
                subs.append(f"{len(small)} SMALLER ACTIVE FIRE{'S' if len(small) != 1 else ''} LISTED")
        newest = max((q.t for q in self.dets), default=0)
        if newest:
            subs.append(f"LAST PASS {hm_str(newest)}")
        body = ("Glowing dots are places a VIIRS satellite saw unusual heat in the last 24 hours, brighter when newer. "
                "They include farm and prescribed burns, gas flares and some industry, not only wildfires. Rings are "
                "wildfires over 100 acres that are not fully contained. Drawn on this PC.")
        if key == "map-canada":
            body = body.replace("Rings are wildfires over 100 acres", "Rings are US wildfires over 100 acres and "
                                "Canadian fires still growing in the last three days,")
        if not self.data_ok:
            subs.insert(0, "FIRE LIST NOT LOADED YET")
        return self._shot(im, key, name=title, place="LAST 24 HOURS", taken=int(newest or now), style="A",
                          stale_after=6 * 3600, title=title, subs=subs, body=body,
                          credit="NASA FIRMS, NIFC WFIGS, CWFIS, NATURAL EARTH")

    def _nothing(self, kind: str) -> Shot:
        now = int(time.time())
        if kind == "new":
            head, sub = "NO NEW FIRES", ["NO WILDFIRE IN THE US OR CANADA LISTS", "WAS DISCOVERED IN THE LAST 24 HOURS"]
            title, body = "NO NEW FIRES", ("Neither the NIFC incident list nor the Canadian satellite perimeters have a "
                                           "wildfire discovered in the last 24 hours. This is checked every 20 minutes.")
        else:
            head, sub = "NO LARGE ACTIVE FIRES", ["NO WILDFIRE OVER 100 ACRES IN THE US", "OR CANADA IS STILL ACTIVE"]
            title, body = "NO LARGE ACTIVE FIRES", ("No wildfire over 100 acres in the NIFC list is less than fully "
                                                    "contained, and no Canadian satellite perimeter has grown in "
                                                    "three days. This is checked every 20 minutes.")
        im = message_picture(head, sub)
        return self._shot(im, f"{kind}-none", name=title, place="", taken=now, style="A", title=title,
                          subs=[f"CHECKED {hm_str(now)}"], body=body, credit="NIFC WFIGS, CWFIS", age_line=False)

    def _emptied(self, kind: str, k: int) -> Shot:
        now = int(time.time())
        n = len(self.lists.get(kind, []))
        grp = {"big": "LARGEST FIRES", "new": "NEW IN 24 HOURS", "ne": "NEW ENGLAND"}[kind]
        im = message_picture("NO FIRE IN THIS PLACE NOW", [f"{grp} HAS {n} FIRE{'S' if n != 1 else ''} NOW,",
                                                           "FEWER THAN WHEN THIS LIST STARTED"])
        return self._shot(im, f"{kind}-{k}-empty", name="NO FIRE NOW", place="", taken=now, style="A",
                          title="NO FIRE IN THIS PLACE", subs=[f"{grp}: {n} NOW"],
                          body="A fire that was listed here has dropped off the list (contained, declared out, or "
                               "no longer among the largest).", credit="NIFC WFIGS, CWFIS", age_line=False)

    async def _fire(self, f: Fetcher, fire: Fire, kind: str, k: int) -> Shot:
        now = time.time()
        box = fire_box(fire)
        near = dets_near(fire, self.dets)
        view_dets = dets_in(box, self.dets, 0.05)
        got = await self._imagery(f, box)
        inset, inset_label, inset_box = await self._goes_inset(f, (box[1] + box[3]) / 2, (box[0] + box[2]) / 2)
        if got:
            base, label, taken = got
        else:
            base, label, taken = None, "NO CLEAR SATELLITE DAY", int(now)
        im = await asyncio.to_thread(compose_fire, base, label, box, fire, view_dets, now, inset, inset_label, inset_box)
        subs = [fire.region if fire.country == "US" else "CANADA, SATELLITE PERIMETER", size_line(fire.acres)]
        if fire.country == "US":
            subs.append(f"{fire.contained:.0f}% CONTAINED" if fire.contained is not None else "CONTAINMENT NOT REPORTED")
            if fire.discovered:
                subs.append(f"STARTED {day_str(fire.discovered)}")
        elif fire.discovered:
            subs.append(f"FIRST SEEN {day_str(fire.discovered)}")
        nd = len(near)
        subs.append(f"{nd} SATELLITE DETECTION{'S' if nd != 1 else ''} IN 24 HOURS" if nd else
                    "NO SATELLITE DETECTIONS IN 24 HOURS")
        parts = [f"Satellite view: {label.title().replace('Viirs', 'VIIRS').replace('Noaa', 'NOAA').replace('Hls', 'HLS')}."
                 if got else "No recent satellite picture covers this fire."]
        if fire.rings:
            parts.append(f"Orange line: the mapped perimeter ({day_str(fire.perim_t).title()})." if fire.perim_t
                         else "Orange line: the mapped perimeter.")
        elif not view_dets:
            parts.append("Ring: the reported location.")
        parts.append("Glowing dots: heat detections in the last 24 hours. Wind and humidity are model values for now.")
        if inset is not None:
            parts.append("Inset: the wider area from GOES, with the view outlined.")
        rank = {"big": f"#{k + 1} BY SIZE", "new": "NEW TODAY", "ne": "NEW ENGLAND"}[kind]
        credit = ("NIFC WFIGS, NASA FIRMS AND GIBS, NOAA GOES, OPEN-METEO" if fire.country == "US"
                  else "CWFIS (NRCAN), NASA FIRMS AND GIBS, NOAA GOES, OPEN-METEO")
        return self._shot(im, f"{kind}-{k}-{fire.id}",
                          name=fire.name[:26], place=f"{fire.code} {rank}"[:30] if fire.country == "US" else rank,
                          taken=taken, style="A", stale_after=STALE_PIC, title=fire_title(fire), subs=subs,
                          body=" ".join(parts), credit=credit)


def main():
    picrelay.run_main(FireWatch())


if __name__ == "__main__":
    main()
