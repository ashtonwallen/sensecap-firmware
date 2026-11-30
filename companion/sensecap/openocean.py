"""Feeds the Open Ocean firmware (openocean.yaml) through the shared picture relay (picrelay.py): NOAA BuoyCAM
pictures from buoys far out at sea, grouped by ocean, each with that buoy's own wind, waves and temperatures, plus
two PC-drawn maps of every camera buoy coloured by its wave height.

  BuoyCAM list   www.ndbc.noaa.gov/buoycams.php (JSON: id, name, lat, lng, img), asked for every 10 minutes. The
                 image file name carries the camera code and the time: Z20A_2026_11_30_0010.jpg.
  Pictures       www.ndbc.noaa.gov/images/buoycam/<file>, a 2880 x 300 strip of six 480 x 270 views around the
                 horizon above a caption band. About hourly, in daylight only (the night files are black). A file
                 never changes, so each is downloaded once and kept in the disk cache.
  Conditions     www.ndbc.noaa.gov/data/realtime2/<STATION>.txt, newest rows first. Only the first 4 KB is asked
                 for (an HTTP range: the last few hours), at most once every 50 minutes per buoy.
  Maps           Natural Earth 1:50m land (public domain), downloaded once into logs/ like the other map firmwares.

Choosing the picture: each of the six views gets a simple score (brightness, contrast, fine detail, a straight
horizon across the frame, little glare). Views that are dark, flat or featureless are unusable. The two best
usable views are stacked (480 x 540, fitted to the picture area); with only one, it is shown alone. When the
newest strip has no usable view (night, or a camera that is fouled or broken), the last good strip from that
buoy is kept. After a restart at night the PC looks back for it: it works out from the sun's height at the buoy
which recent hours were daylight and asks for those files (at most four tries per buoy per pass). Buoys that
never give a usable view stay hidden on the screen.

Places in plain words ("230 MILES EAST OF CAPE COD") come from the nearest of about 120 coastal places listed
below, in statute miles, with an eight-point compass direction.

The picture time is in the file name; STALE after 20 hours (most buoys are dark at night, up to about 18 hours in
an Alaskan winter). Credits: NOAA National Data Buoy Center (public domain).

Run: uv run python -m sensecap.openocean [--host sensecap-openocean.local] [--print] [--once [--save DIR]]
"""
from __future__ import annotations

import asyncio
import datetime as dt
import hashlib
import json
import math
import re
import time
from dataclasses import dataclass

import httpx
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

from . import LOGS, picrelay
from .picrelay import AREA_H, AREA_W, CACHE, UA, Fetcher, Shot, Source

NDBC = "https://www.ndbc.noaa.gov"
NE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"
LIST_AGE = 600            # the camera list
OBS_AGE = 50 * 60         # a buoy's realtime2 readings
MAP_EVERY = 1800
KEEP = 10 ** 9            # a picture file never changes: keep it
STALE = 20 * 3600
LOOKBACK = 30             # hours to look back for a daylight picture after a restart
TRIES = 4                 # file requests per buoy per pass while looking back
GOOD_Q = 3.4              # a strip whose two best views score this well on average is not worth replacing

# ---- stations ----------------------------------------------------------------------------------------------
# The BuoyCAM list on 2026-11-29 (83 buoys): id, short name for the strip and card, lat, lon. Buoys added to the
# live list later are put in a group by position and named from the list.
STATIONS = [
    ("44027", "JONESPORT", 44.284, -67.301), ("44007", "PORTLAND", 43.525, -70.140),
    ("44013", "BOSTON", 42.346, -70.651), ("44020", "NANTUCKET SOUND", 41.497, -70.283),
    ("44011", "GEORGES BANK", 41.088, -66.546), ("44008", "NANTUCKET", 40.500, -69.254),
    ("44065", "NEW YORK HARBOR", 40.368, -73.701), ("44025", "LONG ISLAND", 40.258, -73.175),
    ("44009", "DELAWARE BAY", 38.460, -74.692), ("44014", "VIRGINIA BEACH", 36.603, -74.837),
    ("41025", "DIAMOND SHOALS", 35.026, -75.380),
    ("41013", "FRYING PAN SHOALS", 33.436, -77.764), ("41004", "EDISTO", 32.502, -79.099),
    ("41010", "CANAVERAL EAST", 28.860, -78.478), ("41009", "CANAVERAL", 28.508, -80.185),
    ("41048", "WEST BERMUDA", 31.878, -69.722), ("41049", "SOUTH BERMUDA", 27.505, -62.271),
    ("41047", "NE BAHAMAS", 27.557, -71.480), ("41046", "EAST BAHAMAS", 23.840, -68.340),
    ("41044", "NE ST. MARTIN", 21.582, -58.630), ("41043", "NE PUERTO RICO", 21.083, -64.853),
    ("41040", "NORTH EQUATORIAL ONE", 14.568, -53.037), ("41041", "NORTH EQUATORIAL TWO", 14.259, -46.052),
    ("42020", "CORPUS CHRISTI", 26.970, -96.679), ("42035", "GALVESTON", 29.235, -94.410),
    ("42002", "WEST GULF", 25.950, -93.780), ("42055", "BAY OF CAMPECHE", 22.140, -94.112),
    ("42001", "MID GULF", 25.922, -89.638), ("42039", "PENSACOLA", 28.768, -86.024),
    ("42036", "WEST TAMPA", 28.500, -84.505), ("42003", "EAST GULF", 25.925, -85.616),
    ("42056", "YUCATAN BASIN", 19.820, -84.980), ("42057", "WESTERN CARIBBEAN", 16.975, -81.578),
    ("42058", "CENTRAL CARIBBEAN", 14.114, -75.949), ("42060", "CARIBBEAN VALLEY", 16.428, -63.210),
    ("46086", "SAN CLEMENTE BASIN", 32.504, -118.029), ("46047", "TANNER BANK", 32.418, -119.535),
    ("46025", "SANTA MONICA BASIN", 33.765, -119.077), ("46069", "SOUTH SANTA ROSA", 33.657, -120.227),
    ("46053", "EAST SANTA BARBARA", 34.246, -119.842), ("46054", "WEST SANTA BARBARA", 34.274, -120.468),
    ("46028", "CAPE SAN MARTIN", 35.763, -121.900), ("46042", "MONTEREY", 36.787, -122.408),
    ("46026", "SAN FRANCISCO", 37.750, -122.838), ("46013", "BODEGA BAY", 38.235, -123.317),
    ("46059", "WEST CALIFORNIA", 38.067, -129.895), ("46014", "POINT ARENA", 39.225, -123.980),
    ("46022", "EEL RIVER", 40.716, -124.540), ("46006", "SOUTHEAST PAPA", 40.730, -137.420),
    ("46027", "ST. GEORGE REEF", 41.840, -124.382), ("46002", "WEST OREGON", 42.560, -130.523),
    ("46015", "PORT ORFORD", 42.754, -124.839), ("46050", "STONEWALL BANK", 44.679, -124.535),
    ("46089", "TILLAMOOK", 45.928, -125.815), ("46005", "WEST WASHINGTON", 46.147, -131.077),
    ("46029", "COLUMBIA RIVER BAR", 46.148, -124.508), ("46041", "CAPE ELIZABETH", 47.351, -124.741),
    ("46087", "NEAH BAY", 48.493, -124.727), ("46088", "NEW DUNGENESS", 48.332, -123.179),
    ("46084", "CAPE EDGECUMBE", 56.614, -136.040), ("46083", "FAIRWEATHER GROUND", 58.276, -138.024),
    ("46085", "MID GULF OF ALASKA", 55.840, -142.895), ("46001", "WEST GULF OF ALASKA", 56.296, -148.027),
    ("46061", "SEAL ROCKS", 60.231, -146.840), ("46060", "WEST ORCA BAY", 60.571, -146.795),
    ("46081", "PRINCE WILLIAM SOUND", 60.802, -148.283), ("46076", "CAPE CLEARE", 59.508, -148.005),
    ("46080", "PORTLOCK BANK", 57.910, -150.129), ("46078", "ALBATROSS BANK", 55.561, -152.599),
    ("46077", "SHELIKOF STRAIT", 57.869, -154.211), ("46066", "SOUTH KODIAK", 52.776, -154.992),
    ("46075", "SHUMAGIN ISLANDS", 53.930, -160.763), ("46073", "SOUTHEAST BERING SEA", 54.985, -171.874),
    ("46072", "CENTRAL ALEUTIANS", 51.645, -172.145), ("46035", "CENTRAL BERING SEA", 57.034, -177.468),
    ("46071", "WESTERN ALEUTIANS", 51.035, 179.808), ("46070", "SOUTHWEST BERING SEA", 55.048, 175.246),
    ("51101", "NORTHWEST HAWAII TWO", 24.340, -162.073), ("51001", "NORTHWEST HAWAII ONE", 24.475, -162.030),
    ("51000", "NORTH HAWAII", 23.534, -153.752), ("51003", "WEST HAWAII", 19.151, -160.617),
    ("51002", "SOUTHWEST HAWAII", 17.070, -157.755), ("51004", "SOUTHEAST HAWAII", 17.504, -152.197),
]

# Buoys to leave out by hand. Empty: on 2026-11-29 every camera that sent a picture had at least one usable view
# (a few have five dead views; the quality check shows the one that works).
EXCLUDE: set[str] = set()

# Groups: key, picker name, stripe colour. The maps come last.
GROUPS = [
    ("ne", "NEW ENGLAND", 0x5A8FC8), ("ma", "MID-ATLANTIC", 0x4E9FB0), ("se", "SOUTHEAST COAST", 0x3FB39A),
    ("oa", "OPEN ATLANTIC", 0x2F6FB0), ("gm", "GULF OF MEXICO", 0xD6A04A), ("ca", "CARIBBEAN", 0x2FC4C0),
    ("cal", "CALIFORNIA", 0xE0864A), ("pnw", "PACIFIC NORTHWEST", 0x6FA86A), ("ak", "GULF OF ALASKA", 0x9AB8D8),
    ("ber", "BERING SEA", 0xB4C6D6), ("hi", "HAWAII", 0x58C88A), ("map", "MAPS", 0xD8D2C4),
]


def region(lat: float, lon: float) -> str:
    """The group a buoy belongs to, from its position."""
    if lon > 0:
        lon -= 360
    if lon < -140 and lat < 32:
        return "hi"
    if lat > 50 and lon < -130:
        return "ber" if lon < -158 else "ak"
    if lon < -110:
        return "pnw" if lat >= 42 else "cal"
    if lon < -80.5 and lat < 21.8 or -90 < lon < -60 and lat < 18.5:
        return "ca"
    if lon < -81 and lat >= 21.8:
        return "gm"
    if lat > 40.4 and lon > -72:
        return "ne"
    if 34.5 < lat <= 41.5 and -77 < lon <= -72:
        return "ma"
    if 24 < lat <= 34.5 and -82 < lon < -76:
        return "se"
    return "oa"


# ---- places in plain words -----------------------------------------------------------------------------------
PLACES = [
    ("EASTPORT", 44.90, -66.98), ("JONESPORT", 44.53, -67.60), ("BAR HARBOR", 44.39, -68.20),
    ("PORTLAND", 43.66, -70.25), ("PORTSMOUTH", 43.07, -70.71), ("CAPE ANN", 42.64, -70.60),
    ("BOSTON", 42.36, -71.05), ("CAPE COD", 41.67, -69.94), ("NANTUCKET", 41.28, -70.10),
    ("MARTHA'S VINEYARD", 41.35, -70.75), ("BLOCK ISLAND", 41.17, -71.58), ("MONTAUK POINT", 41.07, -71.86),
    ("NEW YORK HARBOR", 40.47, -74.00), ("ATLANTIC CITY", 39.36, -74.42), ("CAPE MAY", 38.93, -74.96),
    ("OCEAN CITY, MD", 38.33, -75.08), ("VIRGINIA BEACH", 36.85, -75.98), ("CAPE HATTERAS", 35.22, -75.53),
    ("CAPE LOOKOUT", 34.62, -76.53), ("CAPE FEAR", 33.84, -77.96), ("MYRTLE BEACH", 33.69, -78.89),
    ("CHARLESTON", 32.75, -79.87), ("SAVANNAH", 32.02, -80.85), ("JACKSONVILLE", 30.33, -81.40),
    ("DAYTONA BEACH", 29.21, -81.02), ("CAPE CANAVERAL", 28.39, -80.60), ("WEST PALM BEACH", 26.71, -80.03),
    ("MIAMI", 25.76, -80.13), ("KEY WEST", 24.55, -81.80), ("NASSAU", 25.06, -77.35),
    ("SAN SALVADOR", 24.05, -74.50), ("GRAND TURK", 21.47, -71.14), ("BERMUDA", 32.30, -64.78),
    ("SAN JUAN", 18.47, -66.11), ("ST. MARTIN", 18.07, -63.05), ("ANTIGUA", 17.12, -61.85),
    ("GUADELOUPE", 16.25, -61.55), ("MONTSERRAT", 16.74, -62.19), ("MARTINIQUE", 14.64, -61.02),
    ("BARBADOS", 13.10, -59.62), ("SANTO DOMINGO", 18.47, -69.89), ("KINGSTON, JAMAICA", 17.93, -76.79),
    ("NEGRIL, JAMAICA", 18.27, -78.35), ("GRAND CAYMAN", 19.30, -81.38), ("COZUMEL", 20.42, -86.92),
    ("HAVANA", 23.14, -82.36), ("ARUBA", 12.52, -70.03), ("CARTAGENA", 10.39, -75.51),
    ("NAPLES, FLORIDA", 26.14, -81.80), ("TAMPA BAY", 27.60, -82.75), ("APALACHICOLA", 29.72, -84.98),
    ("PENSACOLA", 30.33, -87.30), ("MOBILE BAY", 30.23, -88.03), ("SOUTHWEST PASS", 28.93, -89.43),
    ("CAMERON, LOUISIANA", 29.77, -93.33), ("GALVESTON", 29.30, -94.79), ("CORPUS CHRISTI", 27.60, -97.20),
    ("BROWNSVILLE", 26.07, -97.15), ("TAMPICO", 22.25, -97.85), ("VERACRUZ", 19.20, -96.13),
    ("CAMPECHE", 19.85, -90.53), ("PROGRESO", 21.28, -89.66), ("CANCUN", 21.16, -86.85),
    ("SAN DIEGO", 32.70, -117.24), ("SAN CLEMENTE ISLAND", 32.90, -118.50), ("SANTA CATALINA", 33.38, -118.42),
    ("LOS ANGELES", 33.72, -118.27), ("SANTA MONICA", 34.01, -118.50), ("SANTA BARBARA", 34.40, -119.69),
    ("SANTA ROSA ISLAND", 33.95, -120.10), ("POINT CONCEPTION", 34.45, -120.47), ("MORRO BAY", 35.37, -120.86),
    ("BIG SUR", 36.27, -121.81), ("MONTEREY", 36.60, -121.89), ("SANTA CRUZ", 36.96, -122.02),
    ("SAN FRANCISCO", 37.81, -122.48), ("BODEGA BAY", 38.31, -123.05), ("POINT ARENA", 38.95, -123.74),
    ("CAPE MENDOCINO", 40.44, -124.41), ("EUREKA", 40.80, -124.16), ("CRESCENT CITY", 41.75, -124.20),
    ("PORT ORFORD", 42.74, -124.50), ("COOS BAY", 43.37, -124.32), ("NEWPORT, OREGON", 44.63, -124.06),
    ("TILLAMOOK", 45.50, -123.95), ("COLUMBIA RIVER", 46.25, -124.06), ("GRAYS HARBOR", 46.91, -124.12),
    ("CAPE FLATTERY", 48.38, -124.72), ("PORT ANGELES", 48.12, -123.43), ("VICTORIA, B.C.", 48.42, -123.37),
    ("KETCHIKAN", 55.34, -131.64), ("CAPE OMMANEY", 56.16, -134.66), ("SITKA", 57.05, -135.33),
    ("CAPE EDGECUMBE", 56.99, -135.86), ("CROSS SOUND", 58.15, -136.50), ("YAKUTAT", 59.55, -139.73),
    ("CORDOVA", 60.54, -145.76), ("HINCHINBROOK ISLAND", 60.38, -146.60), ("VALDEZ", 61.13, -146.35),
    ("WHITTIER", 60.77, -148.68), ("SEWARD", 60.10, -149.44), ("HOMER", 59.64, -151.55),
    ("KODIAK", 57.79, -152.41), ("CHIGNIK", 56.30, -158.40), ("SAND POINT", 55.34, -160.50),
    ("COLD BAY", 55.20, -162.72), ("DUTCH HARBOR", 53.89, -166.54), ("ST. PAUL ISLAND", 57.13, -170.28),
    ("ATKA", 52.20, -174.20), ("ADAK", 51.86, -176.66), ("AMCHITKA ISLAND", 51.50, 179.00),
    ("ATTU", 52.93, 173.18), ("ST. MATTHEW ISLAND", 60.40, -172.70), ("NUNIVAK ISLAND", 60.00, -166.20),
    ("HONOLULU", 21.30, -157.86), ("HILO", 19.72, -155.08), ("KONA", 19.64, -155.99),
    ("KAUAI", 22.05, -159.50),
]
DIRS = ["NORTH", "NORTHEAST", "EAST", "SOUTHEAST", "SOUTH", "SOUTHWEST", "WEST", "NORTHWEST"]
DIRS_SHORT = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"]
MILE_R = 3958.8


def distance_bearing(lat1, lon1, lat2, lon2) -> tuple[float, float]:
    """Statute miles and the bearing (degrees from north) from point 1 to point 2."""
    p1, p2 = math.radians(lat1), math.radians(lat2)
    dl = math.radians(lon2 - lon1)
    a = math.sin((p2 - p1) / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    d = 2 * MILE_R * math.asin(min(1.0, math.sqrt(a)))
    y = math.sin(dl) * math.cos(p2)
    x = math.cos(p1) * math.sin(p2) - math.sin(p1) * math.cos(p2) * math.cos(dl)
    return d, (math.degrees(math.atan2(y, x)) + 360) % 360


def _round_miles(d: float) -> int:
    if d < 30:
        return max(1, round(d))
    if d < 100:
        return int(5 * round(d / 5))
    return int(10 * round(d / 10))


def place_words(lat: float, lon: float, short: bool = False) -> str:
    """'230 MILES EAST OF CAPE COD' from the nearest listed place (short: '230 MI E OF CAPE COD')."""
    best = min(PLACES, key=lambda p: distance_bearing(p[1], p[2], lat, lon)[0])
    d, b = distance_bearing(best[1], best[2], lat, lon)
    k = int((b + 22.5) // 45) % 8
    if d < 2:
        return f"AT {best[0]}"
    m = _round_miles(d)
    if short:
        return f"{m} MI {DIRS_SHORT[k]} OF {best[0]}"
    return f"{m} MILE{'S' if m != 1 else ''} {DIRS[k]} OF {best[0]}"


# ---- realtime2 readings ------------------------------------------------------------------------------------
FIELDS = ("WDIR", "WSPD", "GST", "WVHT", "DPD", "MWD", "PRES", "ATMP", "WTMP", "PTDY")


@dataclass
class Obs:
    t: int                       # unix time of the newest row
    v: dict[str, float]          # newest value of each field within 3 hours of that row
    at: dict[str, int]           # when each value was read


def parse_realtime2(text: str, window: int = 3 * 3600) -> Obs | None:
    """The newest reading of each field from an NDBC realtime2 .txt file (or its first few KB: a cut last line
    is ignored). Missing values are 'MM'."""
    lines = text.splitlines()
    if not lines or not lines[0].startswith("#"):
        return None
    head = lines[0].lstrip("#").split()
    rows = []
    for ln in lines[1:]:
        if ln.startswith("#"):
            continue
        parts = ln.split()
        if len(parts) != len(head):
            continue   # a cut line at the end of a range request
        rows.append(dict(zip(head, parts)))
    if not rows:
        return None

    def when(r) -> int:
        y, mo, d, h, mi = (int(r[k]) for k in ("YY", "MM", "DD", "hh", "mm"))
        return int(dt.datetime(y, mo, d, h, mi, tzinfo=dt.timezone.utc).timestamp())

    try:
        t0 = when(rows[0])
    except (KeyError, ValueError):
        return None
    v, at = {}, {}
    for r in rows:
        try:
            t = when(r)
        except (KeyError, ValueError):
            continue
        if t0 - t > window:
            break
        for k in FIELDS:
            if k in v or r.get(k, "MM") in ("MM", ""):
                continue
            try:
                v[k], at[k] = float(r[k]), t
            except ValueError:
                pass
    return Obs(t0, v, at)


def compass16(deg: float) -> str:
    pts = ["N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"]
    return pts[int((deg % 360 + 11.25) // 22.5) % 16]


def condition_lines(o: Obs | None) -> list[str]:
    """Plain lines for the card: feet, miles per hour, degrees Fahrenheit, inches of mercury."""
    if not o:
        return []
    v, out = o.v, []
    if "WVHT" in v:
        ft = v["WVHT"] * 3.28084
        s = f"WAVES {ft:.1f} FT" if ft < 10 else f"WAVES {ft:.0f} FT"
        if "DPD" in v:
            s += f", {v['DPD']:.0f} S APART"
        if "MWD" in v:
            s += f", FROM {compass16(v['MWD'])}"
        out.append(s)
    if "WSPD" in v:
        mph = v["WSPD"] * 2.23694
        s = "WIND CALM" if mph < 1 else f"WIND {compass16(v['WDIR']) + ' ' if 'WDIR' in v else ''}{mph:.0f} MPH"
        if "GST" in v and v["GST"] * 2.23694 >= mph + 3:
            s += f", GUSTS {v['GST'] * 2.23694:.0f}"
        out.append(s)
    temps = []
    if "ATMP" in v:
        temps.append(f"AIR {v['ATMP'] * 9 / 5 + 32:.0f}°F")
    if "WTMP" in v:
        temps.append(f"WATER {v['WTMP'] * 9 / 5 + 32:.0f}°F")
    if temps:
        out.append(", ".join(temps))
    if "PRES" in v:
        s = f"PRESSURE {v['PRES'] * 0.0295300:.2f} IN"
        if "PTDY" in v and abs(v["PTDY"]) >= 0.5:
            s += ", RISING" if v["PTDY"] > 0 else ", FALLING"
        elif "PTDY" in v:
            s += ", STEADY"
        out.append(s)
    if out:
        d = dt.datetime.fromtimestamp(o.t, dt.timezone.utc)
        out.append(f"BUOY READINGS AT {d:%H:%M} UTC")
    return out


# ---- the sun (for finding the last daylight picture) ------------------------------------------------------
def sun_elevation(lat: float, lon: float, unix: float) -> float:
    """Degrees above the horizon (a low-precision almanac formula, good to a fraction of a degree)."""
    d = unix / 86400 - 10957.5                      # days since J2000.0
    g = math.radians((357.529 + 0.98560028 * d) % 360)
    q = (280.459 + 0.98564736 * d) % 360
    lam = math.radians(q + 1.915 * math.sin(g) + 0.020 * math.sin(2 * g))
    eps = math.radians(23.439 - 0.00000036 * d)
    ra = math.atan2(math.cos(eps) * math.sin(lam), math.cos(lam))
    dec = math.asin(math.sin(eps) * math.sin(lam))
    gmst = (280.46061837 + 360.98564736629 * d) % 360
    ha = math.radians(gmst + lon) - ra
    la = math.radians(lat)
    return math.degrees(math.asin(math.sin(la) * math.sin(dec) + math.cos(la) * math.cos(dec) * math.cos(ha)))


# ---- looking at the six views ------------------------------------------------------------------------------
VIEW_W, VIEW_H = 480, 270


@dataclass
class View:
    k: int
    mean: float
    std: float
    detail: float
    horizon: float         # share of columns on one straight line (0..1)
    glare: float
    score: float
    ok: bool


def views_of(strip: Image.Image) -> list[Image.Image]:
    w = strip.width // 6
    h = min(strip.height, round(w * 9 / 16))
    return [strip.crop((k * w, 0, (k + 1) * w, h)).convert("RGB") for k in range(6)]


def rate_view(im: Image.Image, k: int = 0) -> View:
    g = np.asarray(im.convert("L").resize((192, 108), Image.BILINEAR), dtype=np.float32)
    mean, std = float(g.mean()), float(g.std())
    blur = np.asarray(Image.fromarray(g.astype(np.uint8)).filter(ImageFilter.GaussianBlur(2)), dtype=np.float32)
    detail = float(np.abs(g - blur)[8:-8, 8:-8].mean())
    glare = float((g > 248).mean())
    # Horizon: in each column the row where brightness changes most (on a blurred copy); a real horizon puts
    # most columns on one straight, nearly level line.
    s = np.asarray(Image.fromarray(g.astype(np.uint8)).resize((96, 54), Image.BILINEAR)
                   .filter(ImageFilter.GaussianBlur(1)), dtype=np.float32)
    dy = np.abs(np.diff(s, axis=0))[3:-3]
    rows = dy.argmax(axis=0) + 3
    strength = float(np.median(dy.max(axis=0)))
    xs = np.arange(len(rows))
    slope, icpt = np.polyfit(xs, rows, 1)
    inl = float((np.abs(rows - (slope * xs + icpt)) <= 2.5).mean())
    horizon = inl if strength > 4 and abs(slope) < 0.35 else 0.0
    score = (min(std, 55) / 55 * 2 + min(detail, 5) / 5 + 1.6 * horizon - 4 * glare
             - (2.5 if mean < 45 else 0) - (2.0 if mean > 225 else 0))
    ok = mean >= 40 and mean <= 235 and std >= 12 and glare < 0.25 and detail >= 1.4 and (horizon >= 0.55 or detail > 2.2)
    return View(k, mean, std, detail, horizon, glare, score, ok)


def pick_views(strip: Image.Image) -> tuple[list[int], list[View]]:
    """The views to show (best first, at most two) and every view's rating. Empty when none is usable."""
    vs = views_of(strip)
    rated = [rate_view(v, k) for k, v in enumerate(vs)]
    good = sorted((r for r in rated if r.ok), key=lambda r: r.score, reverse=True)
    return [r.k for r in good[:2]], rated


def strip_quality(ks: list[int], rated: list[View]) -> float:
    """Mean score of the views shown (a single view counts a little less)."""
    if not ks:
        return -9.0
    sc = [rated[k].score for k in ks]
    return sum(sc) / len(sc) - (0.5 if len(sc) == 1 else 0.0)


def compose(strip: Image.Image, ks: list[int]) -> Image.Image:
    """The chosen views stacked, best on top."""
    vs = views_of(strip)
    out = Image.new("RGB", (vs[0].width, vs[0].height * len(ks)))
    for n, k in enumerate(ks):
        out.paste(vs[k], (0, n * vs[0].height))
    return out


def file_time(name: str) -> tuple[str, int] | None:
    """('Z20A', unix) from 'Z20A_2026_11_30_0010.jpg'."""
    m = re.fullmatch(r"(\w+?)_(\d{4})_(\d\d)_(\d\d)_(\d\d)(\d\d)\.jpg", name or "")
    if not m:
        return None
    y, mo, d, h, mi = map(int, m.groups()[1:])
    return m.group(1), int(dt.datetime(y, mo, d, h, mi, tzinfo=dt.timezone.utc).timestamp())


def file_name(prefix: str, unix: int) -> str:
    d = dt.datetime.fromtimestamp(unix, dt.timezone.utc)
    return f"{prefix}_{d:%Y_%m_%d_%H%M}.jpg"


# ---- maps --------------------------------------------------------------------------------------------------
_FONTS: dict[int, ImageFont.ImageFont] = {}


def _font(size: int):
    if size not in _FONTS:
        try:
            _FONTS[size] = ImageFont.load_default(size=size)
        except TypeError:
            _FONTS[size] = ImageFont.load_default()
    return _FONTS[size]


def _land() -> list[list[tuple[float, float]]]:
    path = LOGS / "ne_50m_land.geojson"
    if not path.exists():
        with httpx.Client(headers={"User-Agent": UA}, timeout=120, follow_redirects=True) as h:
            r = h.get(NE + "ne_50m_land.geojson")
            r.raise_for_status()
            path.write_bytes(r.content)
    geo = json.loads(path.read_text(encoding="utf-8"))
    rings = []
    for f in geo["features"]:
        g = f["geometry"]
        polys = g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]]
        for poly in polys:
            rings.append([(x, y) for x, y in poly[0]])
    return rings


# Wave height colours, feet.
WAVE_BANDS = [(3, (70, 130, 200), "UNDER 3"), (6, (60, 180, 170), "3-6"), (10, (230, 200, 80), "6-10"),
              (15, (240, 140, 60), "10-15"), (999, (230, 70, 70), "15+")]

MAPS = [  # title, lon west, lon east, lat south, lat north (longitudes may run below -180)
    ("PACIFIC", -186.0, -114.0, 14.5, 63.0),
    ("ATLANTIC AND GULF", -99.0, -44.0, 11.5, 46.5),
]


def wave_colour(ft: float | None):
    if ft is None:
        return (120, 128, 138)
    return next(c for lim, c, _ in WAVE_BANDS if ft < lim)


def draw_map(which: int, buoys: list[tuple[str, float, float, float | None, bool]],
             land: list[list[tuple[float, float]]]) -> Image.Image:
    """Every camera buoy in this half of the map as a dot coloured by wave height (grey: no reading). A ring
    marks buoys whose picture is from the last 3 hours. buoys: (id, lat, lon, wave_ft, fresh)."""
    title, w0, e0, s0, n0 = MAPS[which]
    W, H = AREA_W, AREA_H
    bg, ink, dim = (10, 22, 36), (232, 238, 244), (150, 165, 182)
    im = Image.new("RGB", (W, H), bg)
    d = ImageDraw.Draw(im)
    top, bottom = 34, H - 46
    lat0 = math.radians((s0 + n0) / 2)
    sx = (W - 16) / ((e0 - w0) * math.cos(lat0))
    sy = (bottom - top) / (n0 - s0)
    s = min(sx, sy)
    mw, mh = (e0 - w0) * math.cos(lat0) * s, (n0 - s0) * s
    ox, oy = (W - mw) / 2, top + (bottom - top - mh) / 2

    def xy(lon, lat):
        return ox + (lon - w0) * math.cos(lat0) * s, oy + (n0 - lat) * s

    d.rectangle([ox, oy, ox + mw, oy + mh], fill=(12, 34, 58))
    landc, edge = (74, 82, 78), (118, 128, 122)
    for ring in land:
        xs = [p[0] for p in ring]
        for shift in (0, -360):
            if max(xs) + shift < w0 - 5 or min(xs) + shift > e0 + 5:
                continue
            ys = [p[1] for p in ring]
            if max(ys) < s0 - 5 or min(ys) > n0 + 5:
                continue
            pts = [xy(x + shift, y) for x, y in ring]
            if len(pts) >= 3:
                d.polygon(pts, fill=landc, outline=edge)
    # Graticule labels every 10 degrees along the edges, faint.
    for lat in range(int(math.ceil(s0 / 10) * 10), int(n0) + 1, 10):
        y = xy(w0, lat)[1]
        d.line([(ox, y), (ox + mw, y)], fill=(24, 48, 74))
        d.text((ox + 3, y - 12), f"{lat}N", font=_font(10), fill=(90, 110, 130))
    for lon in range(int(math.ceil(w0 / 10) * 10), int(e0) + 1, 10):
        x = xy(lon, n0)[0]
        d.line([(x, oy), (x, oy + mh)], fill=(24, 48, 74))
    im.paste(Image.new("RGB", (W, top), bg), (0, 0))
    im.paste(Image.new("RGB", (W, H - int(oy + mh) - 1), bg), (0, int(oy + mh) + 1))
    d.rectangle([0, 0, ox - 1, H], fill=bg)
    d.rectangle([ox + mw + 1, 0, W, H], fill=bg)
    shown = 0
    for sid, lat, lon, ft, fresh in buoys:
        if lon > 0:
            lon -= 360
        if not (w0 <= lon <= e0 and s0 <= lat <= n0):
            continue
        x, y = xy(lon, lat)
        c = wave_colour(ft)
        if fresh:
            d.ellipse([x - 8, y - 8, x + 8, y + 8], outline=(235, 240, 245), width=2)
        d.ellipse([x - 5, y - 5, x + 5, y + 5], fill=c, outline=(10, 16, 24))
        shown += 1
    d.text((14, 9), f"{title} CAMERA BUOYS", font=_font(16), fill=ink)
    d.text((W - 14, 9), "WAVE HEIGHT, FT", font=_font(13), fill=dim, anchor="ra")
    x = 16
    y = H - 34
    for lim, c, label in WAVE_BANDS + [(0, (120, 128, 138), "NO READING")]:
        d.ellipse([x, y + 2, x + 11, y + 13], fill=c)
        d.text((x + 16, y), label, font=_font(12), fill=dim)
        x += 22 + d.textlength(label, font=_font(12)) + 10
    d.ellipse([16, H - 16, 28, H - 4], outline=(235, 240, 245), width=2)
    d.text((34, H - 17), "RING: PICTURE FROM THE LAST 3 HOURS", font=_font(11), fill=dim)
    return im


# ---- the source --------------------------------------------------------------------------------------------
def _when(t: int) -> str:
    d = dt.datetime.fromtimestamp(t, dt.timezone.utc)
    return f"{d:%b} {d.day}, {d:%H:%M} UTC".upper()


@dataclass
class Buoy:
    id: str
    name: str
    lat: float
    lon: float
    group: str


def build_buoys(live: list[dict] | None) -> list[Buoy]:
    """The known stations plus any new ones from the live list, in group order (known order inside a group)."""
    known = {s[0]: s for s in STATIONS}
    out = [Buoy(sid, name, lat, lon, region(lat, lon)) for sid, name, lat, lon in STATIONS]
    for c in live or []:
        sid = str(c.get("id") or "")
        if not sid or sid in known or c.get("lat") is None:
            continue
        name = re.split(r"\s+-\s+|\s+\d+\s*NM\b", str(c.get("name") or sid))[0].strip().upper() or sid
        out.append(Buoy(sid, name[:20], float(c["lat"]), float(c["lng"]), region(float(c["lat"]), float(c["lng"]))))
    order = [g[0] for g in GROUPS]
    out = [b for b in out if b.id not in EXCLUDE]
    return sorted(out, key=lambda b: order.index(b.group))


def _live_list() -> list[dict] | None:
    """The BuoyCAM list at startup (slots are fixed for the run), or the copy saved last time."""
    path = CACHE / "openocean" / "buoycams.json"
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        r = httpx.get(f"{NDBC}/buoycams.php", headers={"User-Agent": UA}, timeout=30)
        r.raise_for_status()
        data = r.json()
        path.write_text(json.dumps(data))
        return data
    except Exception as exc:
        picrelay.log.info("buoycams.php at startup: %s", exc)
        try:
            return json.loads(path.read_text())
        except (OSError, ValueError):
            return None


class OpenOcean(Source):
    name = "openocean"
    title = "OPEN OCEAN"

    def __init__(self, live: list[dict] | None = None):
        self.buoys = build_buoys(live)
        self.slots = [b.id for b in self.buoys] + ["map-pacific", "map-atlantic"]
        keys = [g[0] for g in GROUPS]
        counts = {k: sum(b.group == k for b in self.buoys) for k in keys}
        counts["map"] = 2
        self.groups, first = [], 0
        for k, name, colour in GROUPS:
            if counts[k]:
                self.groups.append((name, colour, first, counts[k]))
            first += counts[k]
        self.group_of = [next(gi for gi, (_, _, f, n) in enumerate(self.groups) if f <= i < f + n)
                         for i in range(len(self.slots))]
        self.obs: dict[str, Obs] = {}
        self.obs_at: dict[str, float] = {}
        self.fresh: dict[str, int] = {}          # station -> time of the picture shown
        self.state_p = CACHE / "openocean" / "lastgood.json"
        self.state_p.parent.mkdir(parents=True, exist_ok=True)
        try:
            self.state = json.loads(self.state_p.read_text())
        except (OSError, ValueError):
            self.state = {}                       # station -> {prefix, good, taken, k, tried}
        self.cur = 0
        self.land = None
        self.rated: dict[str, tuple[float, list[int]]] = {}
        self.looked: set[str] = set()             # stations already looked back for in this run

    def _save(self):
        self.state_p.write_text(json.dumps(self.state, indent=0))

    # ---- relay hooks ---------------------------------------------------------------------------------------
    def interval(self, i, on_screen):
        return 600 if on_screen else 1800

    def _ring(self, cur):
        _, _, first, n = self.groups[self.group_of[cur]]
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

    def card_subs(self, i):
        if i >= len(self.buoys):
            return []
        return condition_lines(self.obs.get(self.buoys[i].id))

    async def tick(self, f: Fetcher):
        """Keeps the readings of the buoy on screen current between picture fetches."""
        if self.cur < len(self.buoys):
            await self._readings(f, self.buoys[self.cur].id)

    # ---- data ----------------------------------------------------------------------------------------------
    async def _readings(self, f: Fetcher, sid: str):
        if time.time() - self.obs_at.get(sid, 0) < OBS_AGE:
            return
        self.obs_at[sid] = time.time()
        try:
            r = await f.http.get(f"{NDBC}/data/realtime2/{sid}.txt", timeout=30,
                                 headers={"User-Agent": UA, "Range": "bytes=0-4095", "Accept-Encoding": "identity"})
            if r.status_code in (200, 206):
                o = parse_realtime2(r.text[:8192])
                if o:
                    self.obs[sid] = o
            else:
                picrelay.log.info("%s realtime2: HTTP %d", sid, r.status_code)
        except Exception as exc:
            picrelay.log.info("%s realtime2: %s", sid, exc)

    async def _strip(self, f: Fetcher, name: str) -> Image.Image | None:
        try:
            im, _, _ = await f.image(f"{NDBC}/images/buoycam/{name}", KEEP)
            return im
        except Exception as exc:
            picrelay.log.info("%s: %s", name, exc)
            return None

    async def _rate(self, f: Fetcher, name: str) -> tuple[float, list[int]] | None:
        """(quality, views) for a strip file, cached by name; None when the file is missing."""
        if name in self.rated:
            return self.rated[name]
        im = await self._strip(f, name)
        if im is None:
            return None
        ks, rated = pick_views(im)
        self.rated[name] = (strip_quality(ks, rated), ks)
        return self.rated[name]

    async def _good(self, f: Fetcher, b: Buoy) -> tuple[str, int, list[int]] | None:
        """The strip to show: (file, taken, views). The newest usable strip replaces the one shown when it looks
        good, when the old one is more than four hours older, or when it is at least as good. When the strip
        shown is dim (dusk, or nothing yet after a restart), the daylight hours before it are looked through
        for a better one, a few files per pass."""
        cams = await f.json(f"{NDBC}/buoycams.php", LIST_AGE)
        cam = next((c for c in cams if str(c.get("id")) == b.id), None)
        st = self.state.setdefault(b.id, {})
        seen = st.setdefault("seen", [])

        def take(name, t, q, ks):
            st.update(good=name, taken=t, q=q, k=ks)

        cur = file_time((cam or {}).get("img") or "")
        if cur and cam["img"] not in seen:
            prefix, t = cur
            st["prefix"] = prefix
            r = await self._rate(f, cam["img"])
            if r is not None:
                seen.append(cam["img"])
                q, ks = r
                if ks and (not st.get("good") or q >= GOOD_Q or q >= st.get("q", 0)
                           or t - st.get("taken", 0) > 4 * 3600):
                    take(cam["img"], t, q, ks)
        # Look back through daylight hours: up to LOOKBACK hours with nothing shown, otherwise up to six hours
        # before the strip shown, for one that looks better.
        if st.get("prefix") and b.id not in self.looked and (not st.get("good") or st.get("q", 0) < GOOD_Q):
            end = int(st["taken"]) if st.get("good") else int(time.time()) // 3600 * 3600 + 3600
            span = 6 if st.get("good") else LOOKBACK
            tries, finished = 0, True
            for h in range(1, span + 1):
                t = (end // 3600 - h) * 3600
                if sun_elevation(b.lat, b.lon, t + 600) < 4:
                    continue
                for mm in (10, 0):
                    name = file_name(st["prefix"], t + mm * 60)
                    if name in seen:
                        continue
                    if tries >= TRIES:
                        finished = False
                        break
                    tries += 1
                    seen.append(name)
                    r = await self._rate(f, name)
                    if r is None:
                        continue      # no file at this minute
                    q, ks = r
                    if ks and q > st.get("q", -99) + 0.3:
                        take(name, t + mm * 60, q, ks)
                    break             # one file per hour
                if not finished or st.get("q", 0) >= GOOD_Q:
                    break
            if finished or st.get("q", 0) >= GOOD_Q:
                self.looked.add(b.id)
        st["seen"] = seen[-120:]
        self._save()
        if st.get("good"):
            return st["good"], int(st["taken"]), list(st["k"])
        return None

    async def fetch(self, f: Fetcher, i: int):
        if i >= len(self.buoys):
            return await self._map(f, i - len(self.buoys))
        b = self.buoys[i]
        await self._readings(f, b.id)
        got = await self._good(f, b)
        if not got:
            return None
        name, taken, ks = got
        im = await self._strip(f, name)
        if im is None:
            return None
        self.fresh[b.id] = taken
        pic = compose(im, ks)
        place = place_words(b.lat, b.lon)
        two = len(ks) == 2
        body = ("The buoy's camera takes six views around the horizon about once an hour in daylight. "
                + ("These are the two clearest." if two else "This is the clearest."))
        return Shot(pic, name, f"{b.name} {b.id}", place_words(b.lat, b.lon, short=True)[:30], taken=taken,
                    style="A", stale_after=STALE, title=f"{b.name}, BUOY {b.id}",
                    subs=[place if len(place) <= 37 else place_words(b.lat, b.lon, short=True),
                          f"PHOTO {_when(taken)}"],
                    body=body, credit="NOAA NATIONAL DATA BUOY CENTER", max_crop=0.18 if two else 0.3)

    async def _map(self, f: Fetcher, which: int):
        if self.land is None:
            self.land = await asyncio.to_thread(_land)
        now = time.time()
        rows = []
        for b in self.buoys:
            o = self.obs.get(b.id)
            ft = o.v["WVHT"] * 3.28084 if o and "WVHT" in o.v and now - o.at["WVHT"] < 6 * 3600 else None
            rows.append((b.id, b.lat, b.lon, ft, now - self.fresh.get(b.id, 0) < 3 * 3600))
        im = draw_map(which, rows, self.land)
        title = MAPS[which][0]
        n_in = [r for r in rows if region(r[1], r[2]) in (("hi", "ak", "ber", "cal", "pnw") if which == 0
                                                          else ("ne", "ma", "se", "oa", "gm", "ca"))]
        waves = [r[3] for r in n_in if r[3] is not None]
        subs = [f"{len(n_in)} CAMERA BUOYS, {len(waves)} WITH WAVES"]
        if waves:
            top = max(n_in, key=lambda r: r[3] if r[3] is not None else -1)
            nm = next(b.name for b in self.buoys if b.id == top[0])
            subs.append(f"HIGHEST {top[3]:.0f} FT AT {nm}"[:37])
        key = f"map{which}-{hashlib.sha1(im.tobytes()).hexdigest()[:12]}"
        body = ("Every NOAA camera buoy on this side of the continent, colored by its latest wave height. A white "
                "ring marks buoys whose picture was taken in the last three hours. Drawn on this PC.")
        return Shot(im, key, f"{title} MAP", "", taken=int(now), style="A", title=f"{title} BUOYS",
                    subs=subs, body=body, credit="NOAA NDBC, NATURAL EARTH", max_crop=0.0, linear=False)


def main():
    picrelay.run_main(OpenOcean(_live_list()))


if __name__ == "__main__":
    main()
