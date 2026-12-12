"""Street Walk: Mapillary street-level image sequences played on the SenseCAP Indicator as a slow walk, ride or
drive, one still frame every few seconds (cuts only), with a small route map in the corner and a band below the
picture: the road, the town, the date the picture was taken and the Mapillary contributor's name.

Places (the screen's hold menu, same order as PLACES in firmware/streetwalk.h): RANDOM, then fixed places from
Maine to New Zealand. RANDOM picks a region at random from a curated list of road and city spots around the
world. For each place the PC asks Mapillary's Graph API v4 (graph.mapillary.com, key MAPILLARY_ACCESS_TOKEN) for
the images in a small box around one of the place's seed points (no 360 pictures, taken since 2017), keeps the
sequences with many images in the box, loads the best one whole and walks it in order:

  - frames are picked by distance along the route (closer for walks than for drives), so stops are skipped;
    frames whose camera looks sideways or back are dropped, and so are very dark or blurry ones
  - a sequence must have enough frames left, look forward, and pass a brightness and sharpness check on three
    small thumbnails before it is used
  - when it ends, another sequence near its end (or a new RANDOM pick) follows

The pictures are thumb_1024_url images (Mapillary, CC BY-SA 4.0), fitted to 480 x 384 and dithered; the route
map (OpenStreetMap's standard tiles, kept on disk for a month) is drawn into the picture's top right corner on the PC. The road and
town come from OpenStreetMap's Nominatim (reverse geocoding, at most one request a second, cached on disk).

Device protocol: firmware/picture.h's lines and chunks (6 slots used as a ring), plus "go<TAB>slot" to show a
slot. The screen reports picture.h's "cur cN slot:id ..." plus " p<place> t<taps> f<next swipes> b<back
swipes>"; the PC follows the counters: tap skips a stretch ahead, swipe left the next sequence, swipe right the
one before, a new place from the menu starts there.

Run from companion/:  uv run python -m sensecap.streetwalk [--host sensecap-streetwalk.local]
                      uv run python -m sensecap.streetwalk --frames DIR --place 3 --n 6   (frames as PNGs)
"""
from __future__ import annotations

import argparse
import asyncio
import json
import logging
import math
import random
import time
import zlib
from dataclasses import dataclass, field
from pathlib import Path

import httpx
import numpy as np
from PIL import Image, ImageDraw

from . import LOGS
from .common import setup_logging
from .keys import key
from .picrelay import CHUNK_CHARS, PicScreen, fit, pack6, preview, quantise, screen_text
from .pxpreview import glyphs

log = logging.getLogger("sensecap.streetwalk")

NAME = "streetwalk"
TITLE = "STREET WALK"
UA = "sensecap-streetwalk/0.1"
GRAPH = "https://graph.mapillary.com"
NOMINATIM = "https://nominatim.openstreetmap.org/reverse"
TILES = "https://tile.openstreetmap.org/{z}/{x}/{y}.png"
CACHE = LOGS / NAME

RING = 6                     # picture.h slots used as a ring (PIC_MAXSLOT in streetwalk.h)
PIC_W, PIC_H = 480, 384      # the picture; the band with the text is the 96 rows below (drawn by the screen)
INSET, INSET_X, INSET_Y = 132, 480 - 132 - 8, 8
PACE_S = 4.0                 # seconds per frame
SKIP_FRAMES = 25             # a tap jumps this many frames ahead
MIN_FRAMES = 40              # a sequence needs this many picked frames to be used
GOOD_FRAMES = 150            # long enough to stop looking for a longer one
SINCE = "2017-01-01T00:00:00Z"
FIELDS_BOX = "id,sequence,captured_at,is_pano,camera_type,width,height,quality_score"
FIELDS_SEQ = ("id,captured_at,geometry,compass_angle,computed_compass_angle,is_pano,camera_type,width,height,"
              "quality_score,creator")


# ---- places --------------------------------------------------------------------------------------------
@dataclass
class Place:
    name: str                                   # the menu's name (upper case, at most 18 characters)
    label: str                                  # fallback road / place text
    seeds: list[tuple[float, float]]            # (lon, lat) points on the roads or streets worth seeing
    r: float = 0.04                             # half size of the box asked around a seed, degrees (area < 0.01)


PLACES: list[Place] = [
    Place("RANDOM", "", []),
    Place("MAINE COAST", "Maine coast", [(-70.21, 43.58), (-70.235, 43.61), (-70.44, 43.345), (-69.07, 44.205),
                                         (-69.11, 44.10), (-69.20, 44.02), (-67.99, 44.38)]),
    Place("ACADIA LOOP ROAD", "Park Loop Road", [(-68.20, 44.33), (-68.19, 44.36), (-68.24, 44.33),
                                                 (-68.25, 44.37)], 0.03),
    Place("PORTLAND OLD PORT", "Old Port, Portland", [(-70.254, 43.657), (-70.258, 43.655), (-70.249, 43.66)], 0.012),
    Place("MOOSEHEAD LAKE", "Moosehead Lake", [(-69.59, 45.46), (-69.64, 45.53), (-69.72, 45.64), (-69.55, 45.36)]),
    Place("BOSTON", "Boston", [(-71.06, 42.355), (-71.075, 42.35), (-71.05, 42.365), (-71.09, 42.345)], 0.02),
    Place("MANHATTAN", "Manhattan", [(-73.985, 40.755), (-73.99, 40.73), (-74.005, 40.715), (-73.965, 40.775),
                                     (-73.975, 40.76)], 0.02),
    Place("ROUTE 66", "Route 66", [(-114.38, 35.03), (-115.70, 34.56), (-113.90, 35.30), (-112.19, 35.29),
                                   (-110.14, 35.03), (-106.65, 35.08)]),
    Place("BIG SUR", "Highway 1, Big Sur", [(-121.85, 36.30), (-121.90, 36.37), (-121.78, 36.23),
                                            (-121.63, 36.10), (-121.47, 35.92)]),
    Place("BLUE RIDGE PARKWAY", "Blue Ridge Parkway", [(-81.80, 36.10), (-81.70, 36.18), (-82.30, 35.75),
                                                       (-79.30, 37.75), (-80.40, 36.80)]),
    Place("ICELAND RING ROAD", "Ring Road", [(-19.00, 63.43), (-16.20, 64.05), (-18.40, 63.45),
                                                      (-20.20, 63.55), (-14.70, 64.60), (-21.00, 64.40)]),
    Place("SCOTTISH HIGHLANDS", "Scottish Highlands", [(-4.97, 56.66), (-5.10, 56.68), (-5.50, 57.27),
                                                       (-4.75, 56.80), (-5.80, 57.40)]),
    Place("SWISS ALPS PASS", "Swiss Alps", [(8.40, 46.57), (8.33, 46.56), (8.45, 46.73), (8.60, 46.63),
                                            (9.80, 46.42)]),
    Place("AMSTERDAM CANALS", "Amsterdam", [(4.888, 52.372), (4.885, 52.365), (4.895, 52.368), (4.880, 52.378)], 0.012),
    Place("PARIS", "Paris", [(2.32, 48.86), (2.35, 48.855), (2.295, 48.87), (2.34, 48.885)], 0.02),
    Place("TOKYO", "Tokyo", [(139.70, 35.66), (139.77, 35.71), (139.765, 35.67), (139.70, 35.69)], 0.02),
    Place("KYOTO", "Kyoto", [(135.77, 35.00), (135.78, 34.995), (135.73, 35.02), (135.76, 35.01)], 0.02),
    Place("NORWAY FJORDS", "Norway", [(7.20, 62.10), (7.66, 62.45), (6.90, 61.10), (5.00, 60.70), (7.10, 61.60)]),
    Place("NZ SOUTH ISLAND", "New Zealand", [(168.00, -44.80), (168.55, -44.95), (169.15, -44.70),
                                             (170.10, -43.70), (171.40, -42.80)]),
]
RANDOM = 0

# RANDOM: (lon, lat, spread in degrees) spots with roads and Mapillary coverage on six continents. A pick moves a
# random distance up to the spread from the spot, then asks for the box around it.
RANDOM_REGIONS: list[tuple[float, float, float]] = [
    (-70.25, 43.66, 0.6), (-68.8, 44.8, 0.5), (-71.1, 42.36, 0.3), (-72.6, 44.3, 0.5), (-73.95, 40.75, 0.2),
    (-75.16, 39.95, 0.3), (-77.03, 38.9, 0.3), (-79.4, 43.7, 0.3), (-73.57, 45.5, 0.3), (-71.2, 46.8, 0.3),
    (-84.39, 33.75, 0.3), (-90.07, 29.95, 0.2), (-97.74, 30.27, 0.3), (-104.99, 39.74, 0.4), (-105.9, 35.7, 0.5),
    (-111.9, 40.76, 0.3), (-112.1, 36.1, 0.6), (-115.2, 36.15, 0.3), (-118.3, 34.05, 0.4), (-122.42, 37.77, 0.2),
    (-122.33, 47.61, 0.3), (-123.1, 49.28, 0.3), (-121.5, 44.0, 0.8), (-150.0, 61.2, 0.5), (-155.5, 19.6, 0.5),
    (-99.13, 19.43, 0.3), (-74.08, 4.6, 0.3), (-77.04, -12.05, 0.3), (-70.65, -33.45, 0.3), (-58.4, -34.6, 0.3),
    (-46.63, -23.55, 0.3), (-43.2, -22.9, 0.3), (-71.5, -41.1, 0.6),
    (-0.13, 51.5, 0.3), (-2.6, 51.45, 0.4), (-3.2, 55.95, 0.3), (-6.26, 53.35, 0.3), (-9.0, 53.3, 0.6),
    (2.35, 48.86, 0.3), (4.9, 52.37, 0.3), (4.4, 51.2, 0.3), (6.96, 50.94, 0.3), (8.68, 50.11, 0.3),
    (11.58, 48.14, 0.3), (13.4, 52.52, 0.3), (16.37, 48.21, 0.3), (14.42, 50.09, 0.3), (19.04, 47.5, 0.3),
    (21.0, 52.23, 0.3), (24.94, 60.17, 0.3), (18.07, 59.33, 0.3), (10.75, 59.91, 0.3), (12.57, 55.68, 0.3),
    (8.54, 47.37, 0.4), (7.45, 46.95, 0.5), (11.25, 43.77, 0.4), (12.5, 41.9, 0.3), (9.19, 45.46, 0.3),
    (-3.7, 40.42, 0.3), (2.17, 41.39, 0.3), (-9.14, 38.72, 0.3), (-5.98, 37.39, 0.3), (23.73, 37.98, 0.3),
    (28.98, 41.01, 0.3), (-21.9, 64.14, 0.5), (14.5, 46.05, 0.3), (15.98, 45.81, 0.3), (26.1, 44.43, 0.3),
    (139.7, 35.68, 0.3), (135.5, 34.69, 0.3), (141.35, 43.06, 0.3), (130.4, 33.59, 0.3), (127.0, 37.55, 0.3),
    (121.5, 25.05, 0.3), (103.85, 1.3, 0.15), (100.5, 13.75, 0.3), (106.7, 10.78, 0.3), (77.2, 28.6, 0.3),
    (72.88, 19.08, 0.3), (55.27, 25.2, 0.3), (34.78, 32.08, 0.3), (31.24, 30.04, 0.2),
    (18.42, -33.92, 0.4), (28.05, -26.2, 0.3), (36.82, -1.29, 0.3), (-7.6, 33.57, 0.3), (3.38, 6.52, 0.3),
    (151.2, -33.87, 0.4), (144.96, -37.81, 0.4), (153.03, -27.47, 0.3), (115.86, -31.95, 0.3),
    (174.76, -36.85, 0.3), (172.64, -43.53, 0.4), (168.66, -45.03, 0.4),
]


# ---- pure helpers (tested) -----------------------------------------------------------------------------
def dist_m(a: tuple[float, float], b: tuple[float, float]) -> float:
    """Metres between two (lon, lat) points (equirectangular; fine for neighbouring frames)."""
    k = math.cos(math.radians((a[1] + b[1]) / 2))
    return math.hypot((b[0] - a[0]) * k, b[1] - a[1]) * 111_195.0


def bearing(a: tuple[float, float], b: tuple[float, float]) -> float:
    """Compass bearing from a to b in degrees."""
    k = math.cos(math.radians((a[1] + b[1]) / 2))
    return math.degrees(math.atan2((b[0] - a[0]) * k, b[1] - a[1])) % 360


def angle_diff(a: float, b: float) -> float:
    return abs((a - b + 180) % 360 - 180)


def lonlat(im: dict) -> tuple[float, float]:
    c = im["geometry"]["coordinates"]
    return float(c[0]), float(c[1])


def heading(im: dict) -> float | None:
    v = im.get("computed_compass_angle", im.get("compass_angle"))
    return None if v is None else float(v)


def usable_camera(im: dict) -> bool:
    """Flat, landscape pictures only: no 360 / spherical ones, no portrait phone shots."""
    if im.get("is_pano"):
        return False
    if im.get("camera_type") not in (None, "perspective", "fisheye", "brown"):
        return False
    w, h = im.get("width") or 0, im.get("height") or 0
    return not (w and h and h >= w)


def candidates(images: list[dict], now: float | None = None, min_count: int = 30) -> list[tuple[str, float, int]]:
    """Sequences in a box answer, best first: (sequence id, score, images in the box). Score grows with the
    number of usable images, how recent they are and Mapillary's quality score."""
    now = now or time.time()
    by: dict[str, list[dict]] = {}
    for im in images:
        if im.get("sequence") and usable_camera(im):
            by.setdefault(im["sequence"], []).append(im)
    out = []
    for seq, ims in by.items():
        if len(ims) < min_count:
            continue
        age_y = (now - max(i.get("captured_at", 0) for i in ims) / 1000) / (365.25 * 86400)
        q = [i["quality_score"] for i in ims if i.get("quality_score") is not None]
        qs = sum(q) / len(q) if q else 0.5
        score = len(ims) * (0.4 + 0.6 * math.exp(-max(0.0, age_y) / 6)) * (0.5 + qs)
        out.append((seq, score, len(ims)))
    out.sort(key=lambda t: -t[1])
    return out


def travel_spacing(images: list[dict]) -> tuple[str, float]:
    """('walk' | 'ride' | 'drive', metres between shown frames) from the median speed between captures."""
    sp = []
    for a, b in zip(images, images[1:]):
        dt = (b["captured_at"] - a["captured_at"]) / 1000
        if 0.2 < dt < 60:
            sp.append(dist_m(lonlat(a), lonlat(b)) / dt)
    v = sorted(sp)[len(sp) // 2] if sp else 5.0
    if v < 2.5:
        return "walk", 6.0
    if v < 8:
        return "ride", 12.0
    return "drive", 25.0


def pick_frames(images: list[dict], spacing: float | None = None) -> list[dict]:
    """The frames to show, in order: usable cameras, at least `spacing` metres apart (stops collapse to one
    frame), looking within 60 degrees of the direction of travel."""
    ims = [i for i in images if usable_camera(i) and i.get("geometry")]
    if len(ims) < 3:
        return []
    if spacing is None:
        spacing = travel_spacing(ims)[1]
    out, last = [], None
    for k, im in enumerate(ims):
        p = lonlat(im)
        if last is not None and dist_m(last, p) < spacing:
            continue
        # direction of travel: towards a point a little further on (or from one before, at the end)
        j = k + 1
        while j < len(ims) - 1 and dist_m(p, lonlat(ims[j])) < 4:
            j += 1
        a, b = (p, lonlat(ims[j])) if j < len(ims) and dist_m(p, lonlat(ims[j])) >= 2 else (
            (lonlat(ims[k - 1]), p) if k else (p, p))
        h = heading(im)
        if a != b and h is not None and angle_diff(h, bearing(a, b)) > 60:
            continue
        out.append(im)
        last = p
    return out


def look(img: Image.Image) -> tuple[float, float]:
    """(mean brightness 0..1, sharpness): sharpness is the variance of a Laplacian on a 256 px grey copy."""
    g = img.convert("L")
    g.thumbnail((256, 256))
    a = np.asarray(g, dtype=np.float32)
    lap = a[1:-1, 1:-1] * 4 - a[:-2, 1:-1] - a[2:, 1:-1] - a[1:-1, :-2] - a[1:-1, 2:]
    return float(a.mean() / 255), float(lap.var())


def looks_ok(img: Image.Image, dark: float = 0.13, blur: float = 40.0) -> bool:
    b, s = look(img)
    return b >= dark and s >= blur


US_STATES = {
    "ALABAMA": "AL", "ALASKA": "AK", "ARIZONA": "AZ", "ARKANSAS": "AR", "CALIFORNIA": "CA", "COLORADO": "CO",
    "CONNECTICUT": "CT", "DELAWARE": "DE", "FLORIDA": "FL", "GEORGIA": "GA", "HAWAII": "HI", "IDAHO": "ID",
    "ILLINOIS": "IL", "INDIANA": "IN", "IOWA": "IA", "KANSAS": "KS", "KENTUCKY": "KY", "LOUISIANA": "LA",
    "MAINE": "ME", "MARYLAND": "MD", "MASSACHUSETTS": "MA", "MICHIGAN": "MI", "MINNESOTA": "MN",
    "MISSISSIPPI": "MS", "MISSOURI": "MO", "MONTANA": "MT", "NEBRASKA": "NE", "NEVADA": "NV", "NEW HAMPSHIRE": "NH",
    "NEW JERSEY": "NJ", "NEW MEXICO": "NM", "NEW YORK": "NY", "NORTH CAROLINA": "NC", "NORTH DAKOTA": "ND",
    "OHIO": "OH", "OKLAHOMA": "OK", "OREGON": "OR", "PENNSYLVANIA": "PA", "RHODE ISLAND": "RI",
    "SOUTH CAROLINA": "SC", "SOUTH DAKOTA": "SD", "TENNESSEE": "TN", "TEXAS": "TX", "UTAH": "UT", "VERMONT": "VT",
    "VIRGINIA": "VA", "WASHINGTON": "WA", "WEST VIRGINIA": "WV", "WISCONSIN": "WI", "WYOMING": "WY",
    "DISTRICT OF COLUMBIA": "DC"}
ROAD_WORDS = {"STREET": "ST", "AVENUE": "AVE", "BOULEVARD": "BLVD", "ROAD": "RD", "HIGHWAY": "HWY",
              "DRIVE": "DR", "PARKWAY": "PKWY", "LANE": "LN", "PLACE": "PL", "TERRACE": "TER", "COURT": "CT",
              "NORTH": "N", "SOUTH": "S", "EAST": "E", "WEST": "W", "NORTHEAST": "NE", "NORTHWEST": "NW",
              "SOUTHEAST": "SE", "SOUTHWEST": "SW", "MOUNT": "MT", "SAINT": "ST"}
ROAD_MAX, PLACE_MAX = 25, 25   # what fits the band: the road at 3x, the place at 2x beside the date


def shorten_road(road: str) -> str:
    """Common words abbreviated, from the end, until the road name fits the band."""
    w = road.split()
    for k in range(len(w) - 1, -1, -1):
        if len(" ".join(w)) <= ROAD_MAX:
            break
        w[k] = ROAD_WORDS.get(w[k], w[k])
    return " ".join(w)[:ROAD_MAX]


def place_text(addr: dict, fallback: str = "") -> tuple[str, str]:
    """(road, place) from a Nominatim address: 'OCEAN HOUSE ROAD', 'CAPE ELIZABETH, MAINE' or 'VIK, ICELAND'.
    Names the screen font can't draw (Japanese, for example) fall back to the next field."""
    def ok(s) -> str:
        t = screen_text(s or "", 60)
        return t if sum(c.isalnum() for c in t) >= 2 else ""

    road = ""
    for k in ("road", "pedestrian", "footway", "path", "cycleway", "square", "neighbourhood", "suburb"):
        road = ok(addr.get(k))
        if road:
            break
    town = ""
    for k in ("village", "town", "city", "hamlet", "municipality", "suburb", "city_district", "county"):
        town = ok(addr.get(k))
        if town:
            break
    cc = addr.get("country_code")
    if cc in ("us", "gb"):          # Maine, California; Scotland, Wales
        region = ok(addr.get("state"))
    else:
        region = ok(addr.get("country")) or ok(addr.get("state"))
    town, region = town.upper(), region.upper()
    place = ", ".join(x for x in (town, region) if x)
    if len(place) > PLACE_MAX and cc == "us" and region in US_STATES:
        place = f"{town}, {US_STATES[region]}"
    if len(place) > PLACE_MAX:
        place = town[:PLACE_MAX]
    return (shorten_road((road or screen_text(fallback, 40)).upper()),
            (place or screen_text(fallback, PLACE_MAX)).upper()[:PLACE_MAX])


def local_unix(ms: int, lon: float) -> int:
    """The capture time moved to the place's solar time (the screen shows the date from it, as if UTC)."""
    return int(ms / 1000 + round(lon / 15) * 3600)


# ---- the route map -------------------------------------------------------------------------------------
def merc(lon: float, lat: float, z: int) -> tuple[float, float]:
    n = 256 * 2 ** z
    lat = max(-85.0, min(85.0, lat))
    s = math.sin(math.radians(lat))
    return (lon + 180) / 360 * n, (0.5 - math.log((1 + s) / (1 - s)) / (4 * math.pi)) * n


def map_zoom(points: list[tuple[float, float]], size: int = INSET, pad: int = 14) -> int:
    """The closest zoom (10..17) at which the whole route fits the map with a margin."""
    for z in range(17, 9, -1):
        xs, ys = zip(*(merc(lo, la, z) for lo, la in points))
        if max(xs) - min(xs) <= size - 2 * pad and max(ys) - min(ys) <= size - 2 * pad:
            return z
    return 10


def _glyph_text(d: ImageDraw.ImageDraw, x: int, y: int, s: str, fill):
    g = glyphs()
    for i, ch in enumerate(s.upper()):
        rows = g.get(ch, g[" "])
        for r in range(7):
            for k in range(5):
                if rows[r] & (16 >> k):
                    d.point((x + i * 6 + k, y + r), fill=fill)


@dataclass
class RouteMap:
    """The map under the route, drawn once per sequence; frame() adds the route and where the frame is."""
    base: Image.Image
    z: int
    ox: float
    oy: float
    pts: list[tuple[float, float]]

    def xy(self, p: tuple[float, float]) -> tuple[float, float]:
        x, y = merc(p[0], p[1], self.z)
        return x - self.ox, y - self.oy

    def frame(self, k: int, head: float | None) -> Image.Image:
        im = self.base.copy()
        d = ImageDraw.Draw(im)
        xy = [self.xy(p) for p in self.pts]
        if len(xy) > 1:
            d.line(xy, fill=(52, 72, 150), width=3, joint="curve")
            if k > 0:
                d.line(xy[: k + 1], fill=(214, 28, 92), width=4, joint="curve")
        x, y = xy[min(k, len(xy) - 1)]
        if head is not None:   # a short tick the way the camera looks
            a = math.radians(head)
            d.line([(x, y), (x + 11 * math.sin(a), y - 11 * math.cos(a))], fill=(20, 24, 30), width=3)
        d.ellipse((x - 5, y - 5, x + 5, y + 5), fill=(20, 24, 30))
        d.ellipse((x - 3, y - 3, x + 3, y + 3), fill=(255, 255, 255))
        d.rectangle((0, 0, INSET - 1, INSET - 1), outline=(12, 14, 18), width=2)
        return im


def route_base(points: list[tuple[float, float]], tiles: dict[tuple[int, int, int], Image.Image | None],
               z: int) -> RouteMap:
    xs, ys = zip(*(merc(lo, la, z) for lo, la in points))
    cx, cy = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2
    ox, oy = cx - INSET / 2, cy - INSET / 2
    base = Image.new("RGB", (INSET, INSET), (214, 218, 222))
    for tx in range(int(ox // 256), int((ox + INSET) // 256) + 1):
        for ty in range(int(oy // 256), int((oy + INSET) // 256) + 1):
            t = tiles.get((z, tx, ty))
            if t is not None:
                base.paste(t.convert("RGB"), (round(tx * 256 - ox), round(ty * 256 - oy)))
    d = ImageDraw.Draw(base)
    credit = "(C) OPENSTREETMAP"
    d.rectangle((2, INSET - 12, 2 + 6 * len(credit) + 2, INSET - 3), fill=(242, 239, 233))
    _glyph_text(d, 4, INSET - 11, credit, (70, 76, 88))
    return RouteMap(base, z, ox, oy, list(points))


def tiles_for(points: list[tuple[float, float]], z: int) -> list[tuple[int, int, int]]:
    xs, ys = zip(*(merc(lo, la, z) for lo, la in points))
    cx, cy = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2
    ox, oy = cx - INSET / 2, cy - INSET / 2
    n = 2 ** z
    return [(z, tx % n, ty) for tx in range(int(ox // 256), int((ox + INSET) // 256) + 1)
            for ty in range(int(oy // 256), int((oy + INSET) // 256) + 1) if 0 <= ty < n]


# ---- frames for the screen -----------------------------------------------------------------------------
@dataclass
class Frame:
    image_id: str
    data: bytes                 # RGB565 little-endian, PIC_W x PIC_H
    shown: np.ndarray
    road: str
    place: str
    taken: int
    user: str

    @property
    def pid(self) -> int:
        return zlib.crc32(self.data) or 1


def compose(photo: Image.Image, inset: Image.Image | None) -> np.ndarray:
    """The photo filled to 480 x 384 (dithered), with the route map pasted in undithered. The bottom 8% is cut
    first: dashcams put their speed and time stamps there, and the car's bonnet."""
    rgb = fit(photo, max_crop=0.4, crop=(0, 0, 1, 0.92), area=(PIC_W, PIC_H))
    h, w, _ = rgb.shape
    if (w, h) != (PIC_W, PIC_H):   # a very narrow or wide picture: centre it on black
        full = np.zeros((PIC_H, PIC_W, 3), dtype=rgb.dtype)
        full[(PIC_H - h) // 2:(PIC_H - h) // 2 + h, (PIC_W - w) // 2:(PIC_W - w) // 2 + w] = rgb
        rgb = full
    q = quantise(rgb, "fs")
    if inset is not None:
        a = np.asarray(inset.convert("RGB"), dtype=np.uint16)
        m = (a[:, :, 0] >> 3 << 11) | (a[:, :, 1] >> 2 << 5) | (a[:, :, 2] >> 3)
        q[INSET_Y:INSET_Y + INSET, INSET_X:INSET_X + INSET] = m
    return q


def frame_lines(slot: int, f: Frame) -> list[str]:
    return [f"m\t{slot}\t{f.road[:26]}\t{f.place[:30]}\t{f.taken}\t0\tD", f"cb\t{slot}",
            f"c\t{slot}\tC\t{screen_text(f.user, 40).upper()}"]


def picture_messages(slot: int, f: Frame) -> list[str]:
    text = pack6(f.data)
    step = CHUNK_CHARS // 4 * 4
    return [f"p\t{slot}\t{f.pid:08x}\t0\t0\t{PIC_W}\t{PIC_H}\t{off // 4 * 3}\t{len(f.data)}\n" + text[off: off + step]
            for off in range(0, len(text), step)]


def parse_report(s: str) -> dict:
    """picture.h's report plus Street Walk's counters, as a dict: cur, have {slot: id}, p, t, f, b."""
    out: dict = {"have": {}}
    parts = s.split()
    if not parts or not parts[0].lstrip("-").isdigit():
        return out
    out["cur"] = int(parts[0])
    for w in parts[1:]:
        if ":" in w:
            a, b = w.split(":", 1)
            try:
                out["have"][int(a)] = int(b, 16)
            except ValueError:
                pass
        elif w[:1] in "ptfb" and w[1:].isdigit():
            out[w[0]] = int(w[1:])
    return out


def counter_delta(old: int | None, new: int | None) -> int:
    """Presses since the last report (the screen counts mod 256)."""
    if old is None or new is None:
        return 0
    return (new - old) % 256


# ---- network -------------------------------------------------------------------------------------------
class Api:
    """Mapillary, Nominatim and map tiles, with small JSON caches under logs/streetwalk/."""

    def __init__(self, http: httpx.AsyncClient, token: str):
        self.http = http
        self.token = token
        CACHE.mkdir(parents=True, exist_ok=True)
        (CACHE / "tiles").mkdir(exist_ok=True)
        self.geo_p = CACHE / "geocode.json"
        try:
            self.geo = json.loads(self.geo_p.read_text())
        except (OSError, ValueError):
            self.geo = {}
        self.geo_at = 0.0

    async def graph(self, path: str, **params) -> dict:
        r = await self.http.get(f"{GRAPH}/{path}", params=params, timeout=60,
                                headers={"Authorization": f"OAuth {self.token}"})
        r.raise_for_status()
        return r.json()

    async def _cached(self, name: str, max_age: float, make):
        p = CACHE / name
        if p.exists() and time.time() - p.stat().st_mtime < max_age:
            try:
                return json.loads(p.read_text())
            except ValueError:
                pass
        data = await make()
        p.write_text(json.dumps(data))
        return data

    async def box(self, lon: float, lat: float, r: float) -> list[dict]:
        r = min(r, 0.049)
        bbox = f"{lon - r:.5f},{lat - r:.5f},{lon + r:.5f},{lat + r:.5f}"

        async def make():
            d = await self.graph("images", bbox=bbox, limit=2000, fields=FIELDS_BOX, is_pano="false",
                                 start_captured_at=SINCE)
            return d.get("data", [])
        return await self._cached(f"box_{bbox.replace(',', '_')}.json", 7 * 86400, make)

    async def sequence(self, seq: str) -> list[dict]:
        async def make():
            d = await self.graph("images", sequence_ids=seq, limit=2000, fields=FIELDS_SEQ)
            return sorted(d.get("data", []), key=lambda i: i.get("captured_at", 0))
        return await self._cached(f"seq_{seq}.json", 30 * 86400, make)

    async def thumbs(self, ids: list[str], size: int = 1024) -> dict[str, str]:
        """Image id -> thumbnail URL (signed, expires in days, so not cached)."""
        out = {}
        f = f"thumb_{size}_url"
        for k in range(0, len(ids), 40):
            d = await self.graph("", ids=",".join(ids[k:k + 40]), fields=f"id,{f}")
            out.update({i: v[f] for i, v in d.items() if isinstance(v, dict) and v.get(f)})
        return out

    async def image(self, url: str) -> Image.Image:
        r = await self.http.get(url, timeout=40)
        r.raise_for_status()
        im = Image.open(__import__("io").BytesIO(r.content))
        im.load()
        return im

    async def reverse(self, lon: float, lat: float) -> dict:
        k = f"{lat:.4f},{lon:.4f}"
        if k in self.geo:
            return self.geo[k]
        wait = self.geo_at + 1.1 - time.time()
        if wait > 0:
            await asyncio.sleep(wait)
        self.geo_at = time.time()
        try:
            r = await self.http.get(NOMINATIM, params={"format": "jsonv2", "lat": f"{lat:.5f}", "lon": f"{lon:.5f}",
                                                       "zoom": 17, "addressdetails": 1},
                                    headers={"Accept-Language": "en"}, timeout=30)
            r.raise_for_status()
            addr = r.json().get("address", {})
        except Exception as exc:
            log.info("reverse geocode: %s", exc)
            return {}
        self.geo[k] = addr
        self.geo_p.write_text(json.dumps(self.geo))
        return addr

    async def tile(self, z: int, x: int, y: int) -> Image.Image | None:
        p = CACHE / "tiles" / f"{z}_{x}_{y}.png"
        if not p.exists() or time.time() - p.stat().st_mtime > 30 * 86400:
            try:
                r = await self.http.get(TILES.format(z=z, x=x, y=y), timeout=30)
                r.raise_for_status()
                p.write_bytes(r.content)
            except Exception as exc:
                log.info("tile %d/%d/%d: %s", z, x, y, exc)
                if not p.exists():
                    return None
        try:
            return Image.open(p).convert("RGB")
        except OSError:
            p.unlink(missing_ok=True)
            return None


# ---- the walk ------------------------------------------------------------------------------------------
@dataclass
class Route:
    seq: str
    place: int
    frames: list[dict]
    mode: str
    pos: int = 0
    user: str = ""
    map: RouteMap | None = None
    geo: list[tuple[str, str] | None] = field(default_factory=list)


class Walk:
    """Chooses sequences and makes the frames; knows nothing about the screen."""

    def __init__(self, api: Api, rng: random.Random | None = None):
        self.api = api
        self.rng = rng or random.Random()
        self.place = RANDOM
        self.route: Route | None = None
        self.history: list[tuple[int, str, int]] = []      # (place, sequence, position) gone back to by swipe right
        self.seen: set[str] = set()
        self.bad: set[str] = set()
        self.urls: dict[str, str] = {}
        self.ahead: tuple[tuple[int, str], Route] | None = None   # the next route, found while this one plays
        self.state_p = CACHE / "state.json"

    # -- remembering where we were
    def save(self):
        if self.route:
            try:
                st = json.loads(self.state_p.read_text())
            except (OSError, ValueError):
                st = {}
            st[str(self.route.place)] = {"seq": self.route.seq, "pos": self.route.pos}
            st["place"] = self.route.place
            self.state_p.write_text(json.dumps(st))

    def resume_point(self, place: int) -> tuple[str, int] | None:
        try:
            st = json.loads(self.state_p.read_text()).get(str(place))
            return (st["seq"], int(st["pos"])) if st else None
        except (OSError, ValueError, KeyError):
            return None

    # -- choosing a sequence
    async def _box_candidates(self, lon: float, lat: float, r: float) -> list[str]:
        try:
            ims = await self.api.box(lon, lat, r)
        except Exception as exc:
            log.info("box %.3f,%.3f: %s", lon, lat, exc)
            return []
        c = [s for s, _, _ in candidates(ims) if s not in self.bad]
        fresh = [s for s in c if s not in self.seen]
        return fresh or c

    async def plan(self, seq: str) -> tuple[list[dict], str, list[dict]] | None:
        """(images, travel mode, frames to show) when the sequence is long enough and looks ahead, else None
        (and remembered as bad). Only the sequence's metadata is read (cached for a month)."""
        try:
            ims = await self.api.sequence(seq)
        except Exception as exc:
            log.info("sequence %s: %s", seq, exc)
            return None
        mode, spacing = travel_spacing([i for i in ims if i.get("geometry")] or ims)
        frames = pick_frames(ims, spacing)
        geo = [lonlat(i) for i in ims if usable_camera(i) and i.get("geometry")]
        expected = sum(dist_m(a, b) for a, b in zip(geo, geo[1:])) / spacing   # frames if every one looked ahead
        if len(frames) < MIN_FRAMES or len(frames) < 0.4 * expected:
            log.info("sequence %s: %d frames of %d (%.0f expected), skipped", seq, len(frames), len(ims), expected)
            self.bad.add(seq)
            return None
        return ims, mode, frames

    async def looks_good(self, seq: str, frames: list[dict]) -> bool:
        """Three small thumbnails from the sequence: bright and sharp enough?"""
        probe = [frames[len(frames) // 6], frames[len(frames) // 2], frames[5 * len(frames) // 6]]
        try:
            urls = await self.api.thumbs([f["id"] for f in probe], 256)
            looks = [look(await self.api.image(urls[f["id"]])) for f in probe if f["id"] in urls]
        except Exception as exc:
            log.info("sequence %s thumbnails: %s", seq, exc)
            return False
        if not looks or sum(b < 0.13 for b, _ in looks) >= 2 or sorted(s for _, s in looks)[len(looks) // 2] < 40:
            log.info("sequence %s: too dark or blurry %s", seq, [(round(b, 2), round(s)) for b, s in looks])
            self.bad.add(seq)
            return False
        return True

    async def load(self, seq: str, place: int, pos: int = 0, planned=None) -> Route | None:
        """The sequence as a Route when it is good enough to show, else None."""
        planned = planned or await self.plan(seq)
        if not planned or not await self.looks_good(seq, planned[2]):
            return None
        ims, mode, frames = planned
        user = (ims[0].get("creator") or {}).get("username", "")
        rt = Route(seq, place, frames, mode, min(max(0, pos), len(frames) - 1), user)
        rt.geo = [None] * len(frames)
        await self._make_map(rt)
        log.info("route %s (%s): %s, %d frames, %s, %s", PLACES[place].name, seq, mode, len(frames), user,
                 time.strftime("%Y-%m-%d", time.gmtime(frames[0]["captured_at"] / 1000)))
        return rt

    async def _make_map(self, rt: Route):
        pts = [lonlat(f) for f in rt.frames]
        z = map_zoom(pts)
        tiles = {t: await self.api.tile(*t) for t in tiles_for(pts, z)}
        # tiles_for wraps x at the antimeridian; route_base asks by unwrapped x, so give both
        n = 2 ** z
        for (zz, tx, ty), im in list(tiles.items()):
            for k in (-1, 1):
                tiles.setdefault((zz, tx + k * n, ty), im)
        rt.map = route_base(pts, tiles, z)

    async def pick_place(self, place: int, near: tuple[float, float] | None = None) -> Route | None:
        """A good sequence for the place (near a point when given): the longest of the best few candidates in a
        box around a seed, trying more boxes while the longest found is short."""
        P = PLACES[place]
        options: list[tuple[int, str, tuple]] = []      # (frames, sequence, plan)
        tried: set[str] = set()
        for attempt in range(8):
            if near and attempt < 2:
                lon, lat, r = near[0], near[1], 0.03
            elif place == RANDOM:
                lo, la, sp = self.rng.choice(RANDOM_REGIONS)
                lon = lo + self.rng.uniform(-sp, sp)
                lat = la + self.rng.uniform(-sp, sp) * 0.7
                r = 0.04
            else:
                lon, lat = self.rng.choice(P.seeds)
                r = P.r
            for seq in (await self._box_candidates(lon, lat, r))[:4]:
                if seq in tried:
                    continue
                tried.add(seq)
                plan = await self.plan(seq)
                if plan:
                    options.append((len(plan[2]), seq, plan))
            options.sort(key=lambda o: -o[0])
            while options and (options[0][0] >= GOOD_FRAMES or attempt >= 2):
                n, seq, plan = options.pop(0)
                rt = await self.load(seq, place, 0, plan)
                if rt:
                    return rt
        return None

    async def prefetch(self) -> None:
        """Finds the route after this one while this one plays (used by next_route at the end)."""
        if not self.route:
            return
        key = (self.place, self.route.seq)
        near = lonlat(self.route.frames[-1]) if self.place != RANDOM else None
        rt = await self.pick_place(self.place, near)
        if rt and self.route and (self.place, self.route.seq) == key:
            self.ahead = (key, rt)

    async def start(self, place: int, resume: bool = True) -> Route | None:
        self.place = place
        rt = None
        if resume and (rp := self.resume_point(place)):
            rt = await self.load(rp[0], place, rp[1])
        rt = rt or await self.pick_place(place)
        if rt:
            if self.route:
                self.history.append((self.route.place, self.route.seq, self.route.pos))
            self.route = rt
            self.seen.add(rt.seq)
            self.save()
        return rt

    async def next_route(self, near_end: bool = False) -> Route | None:
        rt = None
        if near_end and self.ahead and self.route and self.ahead[0] == (self.place, self.route.seq):
            rt = self.ahead[1]
        self.ahead = None
        if not rt:
            near = lonlat(self.route.frames[-1]) if (near_end and self.route and self.place != RANDOM) else None
            rt = await self.pick_place(self.place, near)
        if rt:
            if self.route:
                self.history.append((self.route.place, self.route.seq, self.route.pos))
                del self.history[:-20]
            self.route = rt
            self.seen.add(rt.seq)
            self.save()
        return rt

    async def previous_route(self) -> Route | None:
        while self.history:
            place, seq, pos = self.history.pop()
            rt = await self.load(seq, place, pos)
            if rt:
                self.place = place
                self.route = rt
                self.save()
                return rt
        return None

    def skip(self, n: int = SKIP_FRAMES) -> bool:
        """Jump ahead; False when that runs past the end."""
        if not self.route:
            return False
        if self.route.pos + n >= len(self.route.frames):
            return False
        self.route.pos += n
        return True

    # -- making a frame
    async def _where(self, rt: Route, k: int) -> tuple[str, str]:
        """Road and town for frame k: asked every ~12 frames, reused in between."""
        k0 = k - k % 12
        if rt.geo[k0] is None:
            addr = await self.api.reverse(*lonlat(rt.frames[k0]))
            rt.geo[k0] = place_text(addr, PLACES[rt.place].label or "")
        return rt.geo[k0]

    async def frame(self) -> Frame | None:
        """The frame at the route's position, moving past ones that can't be loaded or are too dark."""
        rt = self.route
        while rt and rt.pos < len(rt.frames):
            f = rt.frames[rt.pos]
            if f["id"] not in self.urls:
                ids = [x["id"] for x in rt.frames[rt.pos: rt.pos + 20]]
                try:
                    self.urls.update(await self.api.thumbs(ids, 1024))
                except Exception as exc:
                    log.info("thumbnail urls: %s", exc)
                    return None
            url = self.urls.get(f["id"])
            try:
                photo = await self.api.image(url) if url else None
            except Exception as exc:
                log.info("image %s: %s", f["id"], exc)
                self.urls.pop(f["id"], None)
                photo = None
            if photo is None or not looks_ok(photo, 0.08, 15.0):
                rt.pos += 1
                continue
            road, place = await self._where(rt, rt.pos)
            inset = rt.map.frame(rt.pos, heading(f)) if rt.map else None
            q = await asyncio.to_thread(compose, photo, inset)
            data = q.astype("<u2").tobytes()
            lo = lonlat(f)[0]
            return Frame(f["id"], data, q, road, place, local_unix(f["captured_at"], lo),
                         rt.user or (f.get("creator") or {}).get("username", ""))
        return None


# ---- talking to the screen -----------------------------------------------------------------------------
class Player:
    def __init__(self, walk: Walk, screen: PicScreen | None):
        self.walk = walk
        self.screen = screen
        self.rep: dict = {"have": {}}
        self.rep_at = 0.0
        self.counts: dict[str, int | None] = {"t": None, "f": None, "b": None}
        self.events: list[str] = []
        self.next_slot = 0
        self.shown_at = 0.0
        self.head_at = 0.0
        self.connects = -1
        self.ahead_task: asyncio.Task | None = None

    def on_view(self, s: str):
        r = parse_report(s)
        if "cur" not in r:
            return
        self.rep, self.rep_at = r, time.time()
        for k, ev in (("t", "skip"), ("f", "next"), ("b", "back")):
            if k in r:
                n = counter_delta(self.counts[k], r[k])
                self.counts[k] = r[k]
                self.events += [ev] * min(n, 3)
        if "p" in r and r["p"] < len(PLACES) and r["p"] != self.walk.place:
            self.events.append(f"place{r['p']}")

    async def send(self, text: str) -> bool:
        return bool(self.screen) and await self.screen.send(text)

    async def header(self):
        if await self.send(f"clock\t{int(time.time())}\nn\t{RING}\t{TITLE}"):
            self.head_at = time.time()

    async def push(self, f: Frame) -> bool:
        """Sends the frame to the next ring slot and shows it once it is there (and the pace allows)."""
        slot = self.next_slot
        if not await self.send("\n".join(frame_lines(slot, f))):
            return False
        for m in picture_messages(slot, f):
            if not await self.send(m):
                return False
            if self.events:
                return False
        t0 = time.time()
        while self.rep["have"].get(slot) != f.pid:
            if time.time() - t0 > 15 or self.events:
                return False
            await asyncio.sleep(0.1)
        while time.time() - self.shown_at < PACE_S:
            if self.events:
                return False
            await asyncio.sleep(0.1)
        if not await self.send(f"go\t{slot}"):
            return False
        self.shown_at = time.time()
        self.next_slot = (slot + 1) % RING
        return True

    async def handle(self) -> None:
        """Acts on the newest touches (place changes first)."""
        evs, self.events = self.events, []
        w = self.walk
        places = [e for e in evs if e.startswith("place")]
        if places:
            p = int(places[-1][5:])
            log.info("place: %s", PLACES[p].name)
            await w.start(p, resume=p != w.place)
            return
        for e in evs:
            if e == "skip":
                if not w.skip():
                    await w.next_route(near_end=True)
            elif e == "next":
                await w.next_route()
            elif e == "back":
                if not await w.previous_route():
                    await w.next_route()
        self.shown_at = 0.0   # show the new frame as soon as it is there

    async def run(self):
        w = self.walk
        while True:
            if self.screen and not self.screen.service:
                await asyncio.sleep(1)
                continue
            if self.screen and self.screen.connects != self.connects:
                self.connects = self.screen.connects
                self.counts = {k: None for k in self.counts}
                self.rep_at = 0.0
                await self.header()
            if self.screen and time.time() - self.rep_at > 30:   # wait for the screen's report (its place)
                await asyncio.sleep(0.5)
                if time.time() - self.rep_at > 30:
                    continue
            if time.time() - self.head_at > 300:
                await self.header()
            if self.events:
                await self.handle()
            if w.route is None:
                p = self.rep.get("p", w.place)
                if not await w.start(p if 0 <= p < len(PLACES) else RANDOM):
                    log.warning("no route found for %s; trying again in a minute", PLACES[w.place].name)
                    await asyncio.sleep(60)
                continue
            f = await w.frame()
            if f is None:
                if w.route.pos >= len(w.route.frames):
                    log.info("route ended")
                    if not await w.next_route(near_end=True):
                        await asyncio.sleep(20)
                else:
                    await asyncio.sleep(5)
                continue
            if await self.push(f):
                w.route.pos += 1
                if w.route.pos % 10 == 0:
                    w.save()
                left = len(w.route.frames) - w.route.pos
                if left < 30 and not w.ahead and (self.ahead_task is None or self.ahead_task.done()):
                    self.ahead_task = asyncio.create_task(w.prefetch())


async def run(args):
    token = key("MAPILLARY_ACCESS_TOKEN")
    if not token:
        raise SystemExit("MAPILLARY_ACCESS_TOKEN is not set (see companion/sensecap/keys.py)")
    async with httpx.AsyncClient(headers={"User-Agent": UA}, limits=httpx.Limits(max_connections=4)) as http:
        walk = Walk(Api(http, token))
        if args.frames:
            await save_frames(walk, args)
            return
        player = Player(walk, None)
        screen = PicScreen(args.host, NAME, player.on_view)
        player.screen = screen
        await screen.start()
        await player.run()


async def save_frames(walk: Walk, args):
    """--frames DIR: a few frames of one place as PNGs (what the picture area shows) plus their message text."""
    out = Path(args.frames)
    out.mkdir(parents=True, exist_ok=True)
    rt = await walk.start(args.place, resume=False)
    if not rt:
        raise SystemExit("no route found")
    if args.skip:
        rt.pos = min(len(rt.frames) - 1, args.skip)
    meta = {"place": PLACES[args.place].name, "seq": rt.seq, "mode": rt.mode, "frames": len(rt.frames),
            "user": rt.user, "shots": []}
    for k in range(args.n):
        f = await walk.frame()
        if not f:
            break
        slot = k % RING
        preview(f.shown).save(out / f"frame_{k}.png")
        (out / f"frame_{k}.txt").write_text("\n".join(["clock\t%d" % time.time(), f"n\t{RING}\t{TITLE}"]
                                                      + frame_lines(slot, f)) + "\n====\n"
                                            + "\n====\n".join(picture_messages(slot, f)), encoding="ascii")
        meta["shots"].append({"slot": slot, "id": f.image_id, "road": f.road, "place": f.place,
                              "taken": f.taken, "user": f.user, "pos": rt.pos})
        print(f"{k}: {f.image_id} {f.road} | {f.place} | {time.strftime('%Y-%m-%d', time.gmtime(f.taken))} | {f.user}")
        rt.pos += args.step
    (out / "frames.json").write_text(json.dumps(meta, indent=1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default=f"sensecap-{NAME}.local")
    ap.add_argument("--frames", help="write a few frames of --place to this folder instead of running")
    ap.add_argument("--place", type=int, default=1)
    ap.add_argument("--n", type=int, default=4)
    ap.add_argument("--step", type=int, default=1, help="with --frames: frames between saved ones")
    ap.add_argument("--skip", type=int, default=0, help="with --frames: start this many frames in")
    args = ap.parse_args()
    setup_logging(NAME, console=True)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
