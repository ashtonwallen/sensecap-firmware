"""Feeds the Night Lights firmware (nightlights.yaml): the last week's nights from orbit, place by place.

Two NOAA satellites cross every place at about half past one in the morning with a camera (VIIRS) that can see by
moonlight. NASA's Global Imagery Browse Services (gibs.earthdata.nasa.gov, no key) serve each night four to fifteen
hours later. From there come, for each place:

  VIIRS_NOAA20/NOAA21_DayNightBand_At_Sensor_Radiance    brightness, as a grey scale with known units (nW/cm2/sr)
  VIIRS_NOAA20/NOAA21_DayNightBand_AtSensor_M15          the same with infrared in its blue channel: cold cloud tops
  VIIRS_NOAA21_GapFilled_BRDF_Corrected_DayNightBand_Radiance    lights with moonlight and cloud taken off, made daily
  VIIRS_Black_Marble, VIIRS_Night_Lights                 the yearly map of 2016

How a night is graded. The moon's phase and height at the time of the pass say how bright a white cloud can be, which
turns brightness into "how white is it" and keeps nights of full and new moon alike. What is brighter than moonlight
allows, or lies where the cloud-free map has lights, is electric light (or fire, or lightning); the rest is moonlit
cloud, land and sea. Each picture is therefore two planes of 480 x 480 bytes, lights and moonlight, which the screen
colors gold and blue. When there is little or no moon, cloud from the infrared is added to the second plane.

Which night. NASA's index of satellite passes (cmr.earthdata.nasa.gov, no key either) lists when each satellite crossed
and what it covered. GIBS lays the passes of a UTC day over each other, the one nearest to overhead on top, so the index
tells whose pass a place shows, its time to the minute, and where the edge between two passes runs. Of the two
satellites the one with the least of such an edge in view is taken, and each side of an edge is graded by its own
moonlight. A night with a gap in it is skipped, and so are nights that don't get dark (summer far from the equator).
Until a pass has reached GIBS, its picture shows an older one over the same ground, or none. The index can't tell, so a
small picture of the whole Earth is compared with it.

What goes to the screen and back is described at the top of firmware/nightlights.h.

Run: uv run python -m sensecap.nightlights [--host sensecap-nightlights.local]
     ... --dump DIR [--place KEY ...]    writes the messages for tools/nightlights_preview.py instead
     ... --make-font                     rewrites firmware/nightlights_font.h
"""
from __future__ import annotations

import argparse
import asyncio
import bisect
import datetime as dt
import io
import json
import logging
import math
import time
import zlib
from dataclasses import dataclass, field
from pathlib import Path

import httpx
import numpy as np
from PIL import Image
from scipy import ndimage

from . import LOGS
from .common import setup_logging
from .picrelay import UA, PicScreen, pack6

log = logging.getLogger("sensecap.nightlights")
WMS = "https://gibs.earthdata.nasa.gov/wms/epsg4326/best/wms.cgi"
INDEX = "https://cmr.earthdata.nasa.gov/search/granules.json"
CACHE = LOGS / "nightlights"
S = 480
VERSION = 1                  # of the grading: a new number leaves the old cache behind
NIGHTS = 7                   # nights shown
LOOK_BACK = 11               # days searched for them
CHECKED = 5                  # of those, the ones whose pictures may still be incomplete
SATS = {"NOAA20": ("VJ102DNB", "VJ102DNB_NRT"), "NOAA21": ("VJ202DNB", "VJ202DNB_NRT")}      # and their names in the index
MAPS_DAYS = 3                # the cloud-free map is fetched again after this
DARK = -12.0                 # the sun must be this many degrees under the horizon


# ---- places -----------------------------------------------------------------------------------------------------------
GROUPS = [("CITIES", 0xFFC46B), ("RIVERS AND COASTS", 0x5FC8FF), ("BORDERS", 0xFF7A6B), ("FISHING FLEETS", 0x6BE0B0),
          ("OIL AND GAS", 0xFF9A3C), ("CLOUD AND STORM", 0xB8C6E6), ("WIDE VIEWS", 0xC79BFF)]


@dataclass(frozen=True)
class Place:
    key: str
    name: str
    group: int
    lat: float
    lon: float
    km: int                  # across
    fact: str

    @property
    def box(self) -> tuple[float, float, float, float]:
        """West, south, east, north: a square on the ground at the middle."""
        h = self.km / 222.4
        w = h / math.cos(math.radians(self.lat))
        return self.lon - w, self.lat - h, self.lon + w, self.lat + h


PLACES = [
    Place("tokyo", "TOKYO", 0, 35.6, 139.7, 340,
          "Greater Tokyo, about 37 million people. The dark patch is Tokyo Bay."),
    Place("la", "LOS ANGELES", 0, 33.8, -117.9, 340,
          "Los Angeles, with San Diego at lower right and dark mountains behind the coast."),
    Place("chicago", "CHICAGO", 0, 41.9, -87.7, 420,
          "Lake Michigan is the dark shape. The small towns stand on a square grid of farm roads."),
    Place("newyork", "NEW YORK", 0, 40.4, -74.2, 480,
          "Philadelphia at lower left, Long Island to the right of New York."),
    Place("mexico", "MEXICO CITY", 0, 19.5, -99.1, 420,
          "Mexico City in its high valley, with Toluca, Cuernavaca and Puebla round it."),
    Place("saopaulo", "SAO PAULO", 0, -23.1, -45.9, 560,
          "Sao Paulo left of the middle, Rio de Janeiro at the right edge."),
    Place("london", "LONDON", 0, 51.9, -0.6, 420,
          "London right of the middle, Birmingham and Manchester at upper left."),
    Place("madrid", "MADRID", 0, 40.4, -3.7, 480,
          "Madrid on the high plain of central Spain."),
    Place("moscow", "MOSCOW", 0, 55.75, 37.6, 480,
          "Moscow and the main roads that run out from it."),
    Place("istanbul", "ISTANBUL", 0, 40.8, 29.3, 420,
          "Istanbul, between the Black Sea and the Sea of Marmara."),
    Place("dubai", "DUBAI", 0, 24.9, 54.9, 420,
          "Abu Dhabi, Dubai and Sharjah along the coast, and lit roads across the desert."),
    Place("shanghai", "SHANGHAI", 0, 31.2, 120.6, 480,
          "Shanghai and the Yangtze delta. The dark circle is Lake Tai."),
    Place("hongkong", "HONG KONG", 0, 22.7, 113.7, 340,
          "Guangzhou, Shenzhen, Hong Kong and Macau, round the mouth of the Pearl River."),
    Place("johannesburg", "JOHANNESBURG", 0, -26.1, 28.1, 420,
          "Johannesburg and Pretoria, on the high plain of South Africa."),
    Place("nile", "NILE", 1, 27.5, 31.5, 1100,
          "Nearly everyone in Egypt lives along the river. Cairo and the delta are at the top."),
    Place("delta", "NILE DELTA", 1, 30.3, 31.3, 380,
          "Cairo at the foot of the delta, the Suez Canal at the right."),
    Place("ganges", "GANGES PLAIN", 1, 26.2, 82.5, 900,
          "Towns and villages of the plain, below the dark Himalaya."),
    Place("italy", "ITALY", 1, 41.3, 13.2, 1250,
          "Coasts, the Po plain and the towns of the Apennines. Corsica and Sardinia at the left."),
    Place("po", "PO VALLEY", 1, 44.8, 9.9, 520,
          "Milan and Turin on the plain, and thin lines of light in the valleys of the Alps."),
    Place("florida", "FLORIDA", 1, 27.2, -81.4, 820,
          "Miami at lower right, Tampa and Orlando in the middle. The Everglades are dark."),
    Place("java", "JAVA", 1, -7.3, 110.2, 1000,
          "Jakarta at the left, Surabaya at the right."),
    Place("taiwan", "TAIWAN", 1, 23.5, 120.6, 520,
          "Taipei at the top of the island, and the coast of China at upper left."),
    Place("aegean", "AEGEAN SEA", 1, 38.2, 25.2, 720,
          "Athens at the left, Izmir at the right, and the islands between them."),
    Place("korea", "KOREA", 2, 37.0, 127.5, 800,
          "Pyongyang is the one bright spot in North Korea. A line of lights marks the border."),
    Place("indpak", "INDIA AND PAKISTAN", 2, 29.8, 73.0, 950,
          "The long thin line is the border, which India lights with floodlights."),
    Place("hispaniola", "HISPANIOLA", 2, 18.5, -70.9, 700,
          "The Dominican Republic, at the right, has far more light than Haiti at the left."),
    Place("lowc", "LOW COUNTRIES", 2, 50.6, 4.6, 560,
          "The Netherlands, Belgium and the Ruhr, with Paris at the bottom."),
    Place("gibraltar", "SPAIN AND MOROCCO", 2, 35.9, -5.2, 620,
          "Spain above, Morocco below, and the Strait of Gibraltar between them."),
    Place("ukraine", "UKRAINE", 2, 49.0, 31.5, 920,
          "Kyiv, Odesa and the rest of Ukraine. Compare the nights with the map of 2016."),
    Place("levant", "LEVANT", 2, 32.4, 35.6, 560,
          "Tel Aviv and Beirut on the coast, Amman and Damascus inland."),
    Place("seajapan", "SEA OF JAPAN", 3, 37.2, 133.0, 1050,
          "Squid boats work here with bright lamps, between Korea and Japan."),
    Place("thai", "GULF OF THAILAND", 3, 10.3, 101.3, 950,
          "Dots on the gulf are fishing boats and gas platforms. Bangkok is at the top."),
    Place("argentine", "ARGENTINE SEA", 3, -45.0, -62.0, 1000,
          "The bright patch at sea is a fleet of squid boats, largest from December to May."),
    Place("yellow", "YELLOW SEA", 3, 33.6, 123.0, 900,
          "China at the left, South Korea at the right, and boats between them."),
    Place("gulf", "PERSIAN GULF", 4, 27.0, 50.6, 950,
          "Kuwait, Bahrain and Qatar. Single bright dots are often gas flares."),
    Place("bakken", "NORTH DAKOTA", 4, 47.9, -102.3, 620,
          "The cloud of small dots is oil wells. Many of them burn off gas."),
    Place("permian", "PERMIAN BASIN", 4, 31.7, -102.6, 560,
          "The two clouds of dots are oil wells, in the Delaware and Midland basins."),
    Place("siberia", "WEST SIBERIA", 4, 61.3, 74.5, 660,
          "Gas flares at the oil fields round Surgut and Nizhnevartovsk."),
    Place("northsea", "NORTH SEA", 4, 57.2, 2.2, 700,
          "Dots far from land are oil and gas platforms. Norway at upper right, Scotland at left."),
    Place("niger", "NIGER DELTA", 4, 5.6, 6.2, 520,
          "Gas flares in the delta, and platforms off the coast."),
    Place("natl", "NORTH ATLANTIC", 5, 47.0, -35.0, 1000,
          "Open ocean, where storms move from left to right. Moonlight shows the cloud."),
    Place("amazon", "AMAZON BASIN", 5, -4.0, -60.5, 1350,
          "Manaus is the largest light in the forest. Bright dashes in cloud can be lightning."),
    Place("darwin", "NORTH AUSTRALIA", 5, -14.0, 132.0, 1300,
          "Bright dashes in cloud can be lightning. Most storms come from November to April."),
    Place("iceland", "ICELAND", 5, 64.9, -18.9, 620,
          "Reykjavik at lower left. Around midsummer it doesn't get dark enough for a picture."),
    Place("gulfmex", "GULF COAST", 5, 28.5, -91.5, 1200,
          "Houston at the left, New Orleans right of the middle, oil platforms at sea."),
    Place("europe", "EUROPE", 6, 46.8, 8.0, 2400,
          "From Ireland to Poland, and down to Sicily."),
    Place("useast", "EASTERN US", 6, 36.8, -81.5, 2000,
          "From the Great Lakes to the Gulf Coast."),
    Place("india", "INDIA", 6, 20.8, 79.0, 2400,
          "Delhi at the top, Mumbai at the left, Kolkata at the right."),
    Place("japan", "JAPAN", 6, 35.6, 137.0, 1500,
          "Osaka, Nagoya and Tokyo in a line. South Korea is at the left edge."),
    Place("seasia", "SOUTHEAST ASIA", 6, 11.0, 103.0, 2300,
          "Bangkok, Ho Chi Minh City and Hanoi, and fishing boats in the seas between."),
]


# ---- sun and moon ------------------------------------------------------------------------------------------------------
@dataclass(frozen=True)
class Sky:
    sun: float               # degrees over the horizon
    moon: float
    lit: float               # share of the moon's face that is lit
    waxing: bool
    light: float             # moonlight on the ground, 1 = full moon straight overhead


def sky(t: float, lat, lon) -> Sky:
    """Sun and moon at a place, or an array of places, good to about half a degree (the largest terms of their
    motion, after Meeus)."""
    r = math.radians
    d = t / 86400 - 10957.5
    g, q = r(357.529 + 0.98560028 * d), 280.459 + 0.98564736 * d
    sun_lon = r(q + 1.915 * math.sin(g) + 0.020 * math.sin(2 * g))
    m, f, e = r(134.963 + 13.064993 * d), r(93.272 + 13.229350 * d), r(297.850 + 12.190749 * d)
    moon_lon = r(218.316 + 13.176396 * d + 6.289 * math.sin(m) + 1.274 * math.sin(2 * e - m) + 0.658 * math.sin(2 * e)
                 + 0.214 * math.sin(2 * m) - 0.186 * math.sin(g) - 0.114 * math.sin(2 * f))
    moon_lat = r(5.128 * math.sin(f) + 0.281 * math.sin(m + f) + 0.278 * math.sin(m - f) + 0.173 * math.sin(2 * e - f))
    here, eps = np.radians(lat), r(23.439)

    def height(lo, la):
        ra = math.atan2(math.sin(lo) * math.cos(eps) - math.tan(la) * math.sin(eps), math.cos(lo))
        dec = math.asin(math.sin(la) * math.cos(eps) + math.cos(la) * math.sin(eps) * math.sin(lo))
        h = np.radians((280.46061837 + 360.98564736629 * d) % 360 + lon) - ra
        return np.degrees(np.arcsin(np.sin(here) * math.sin(dec) + np.cos(here) * math.cos(dec) * np.cos(h)))
    apart = math.acos(max(-1.0, min(1.0, math.cos(moon_lat) * math.cos(moon_lon - sun_lon))))
    phase = math.degrees(math.pi - apart)             # 0 at full moon
    up = height(moon_lon, moon_lat)
    # how moonlight falls off with phase: Krisciunas and Schaefer 1991
    light = 10 ** (-0.4 * (0.026 * phase + 4e-9 * phase ** 4)) * np.maximum(0.0, np.sin(np.radians(up)))
    return Sky(height(sun_lon, 0.0), up, (1 + math.cos(r(phase))) / 2, math.sin(moon_lon - sun_lon) > 0, light)


# ---- whose pass ----------------------------------------------------------------------------------------------------------
@dataclass
class Pass:
    """One satellite's crossing of a place: pieces of six minutes in the index, joined."""
    t: float                 # middle, Unix time
    inner: np.ndarray        # for a grid over the place: how far inside the strip it lies, radians; below 0 outside
    starts: list[int]        # of its pieces


def unit(lat, lon) -> np.ndarray:
    a, b = np.radians(lat), np.radians(lon)
    return np.stack([np.cos(a) * np.cos(b), np.cos(a) * np.sin(b), np.sin(a)], -1)


def grid(p: Place, n: int) -> tuple[np.ndarray, np.ndarray]:
    w, s, e, no = p.box
    at = (np.arange(n) + 0.5) / n
    return np.meshgrid(no + (s - no) * at, w + (e - w) * at, indexing="ij")


def strip_depth(corners: np.ndarray, points: np.ndarray) -> np.ndarray:
    """How far points lie inside a piece of a satellite's strip, measured from its two long sides; -1 off its ends.
    The index gives four corners in order, the first two across the strip."""
    c = unit(corners[:4, 0], corners[:4, 1])
    middle = c.sum(0)
    out = []
    for a, b in ((0, 1), (1, 2), (2, 3), (3, 0)):
        side = np.cross(c[a], c[b])
        side /= max(np.linalg.norm(side), 1e-9)
        out.append(np.arcsin(np.clip(points @ side, -1, 1)) * (1 if side @ middle > 0 else -1))
    return np.where((out[0] > -0.004) & (out[2] > -0.004), np.minimum(out[1], out[3]), -1.0)


def read_pieces(entries: list) -> dict[int, list[np.ndarray]]:
    """Start time -> corners of each piece in the index's answer, in order. Daytime ones, which the pictures of the
    night leave out, are left out here. Most are listed twice, as a quick and a final version."""
    out = {}
    for g in entries:
        try:
            if g.get("day_night_flag") == "DAY":
                continue
            start = int(dt.datetime.fromisoformat(g["time_start"].replace("Z", "+00:00")).timestamp())
            corners = [np.array(ring[0].split(), float).reshape(-1, 2) for ring in g["polygons"]]
        except (KeyError, TypeError, ValueError, IndexError, AttributeError):
            continue
        if corners and all(len(c) >= 4 for c in corners):
            out.setdefault(start, corners)
    return dict(sorted(out.items()))


def read_passes(entries: list, points: np.ndarray, dark=lambda t: True) -> list[Pass]:
    """The index's answer for one satellite as crossings in order of time. `dark` leaves out those in daylight, for
    pieces that are partly day."""
    out: list[Pass] = []
    for start, corners in read_pieces(entries).items():
        depth = np.max([strip_depth(c, points) for c in corners], axis=0)
        if depth.max() <= 0 or not dark(start + 180):
            continue
        if out and start - out[-1].starts[-1] < 900:
            last = out[-1]
            last.t = float(np.average([last.t, start + 180], weights=[(last.inner > 0).sum(), (depth > 0).sum()]))
            last.inner = np.maximum(last.inner, depth)
            last.starts.append(start)
        else:
            out.append(Pass(start + 180, depth, [start]))
    return out


def arrived(entries: list, there: np.ndarray) -> dict[int, bool | None]:
    """Which pieces of a day the picture of that day has: pieces come in over hours and not in order, and until one is
    there, an older pass over the same ground shows in its place. `there`: which of the 180 x 360 degree cells of the
    Earth the picture covers. A piece is judged by the cells that are its own, in the dark and under no other pass.
    None where it has too few, as at the end of a day, which goes over the same ground as the start."""
    lat = np.arange(75, -65, -1) - 0.5
    la, lo = (a.ravel() for a in np.meshgrid(lat, np.arange(-180, 180) + 0.5, indexing="ij"))
    points = unit(la, lo)
    here = there[np.floor(90 - lat).astype(int)].ravel()
    inside = {t: np.max([strip_depth(c, points) for c in cs], axis=0) for t, cs in read_pieces(entries).items()}
    out = {}
    for t, d in inside.items():
        # the pieces before and after it in the same orbit overlap it a little: no matter
        others = np.any([e > -0.01 for u, e in inside.items() if abs(u - t) >= 900] or [np.zeros(len(points), bool)], axis=0)
        own = np.flatnonzero((d > 0.03) & ~others)
        own = own[sky(t + 180, la[own], lo[own]).sun < DARK - 3] if len(own) else own
        out[t] = bool(here[own].mean() > 0.9) if len(own) >= 12 else None
    return out


def missing_pieces(got: dict[int, bool | None]) -> set[int]:
    """The pieces that aren't there. One that couldn't be judged counts as there when the nearest ones before and after
    it that could be are."""
    times = sorted(got)
    known = [t for t in times if got[t] is not None]
    out = {t for t in known if not got[t]}
    for t in times:
        if got[t] is None:
            k = bisect.bisect(known, t)
            if k == len(known) or not got[known[k]] or k and not got[known[k - 1]]:
                out.add(t)
    return out


@dataclass
class View:
    """What one satellite's picture of a UTC day shows of a place."""
    day: dt.date
    sat: str
    t: float                 # of the pass that fills most of it
    share: float             # of the view that pass fills
    depths: np.ndarray | None = None     # of every pass of the day over the place, and ...
    times: tuple = ()                    # ... their times
    sure: bool = True        # False: the index was out of reach and the time is the usual one

    def night(self, lon: float) -> int:
        return night_number(self.t, lon)


def night_number(t: float, lon: float) -> int:
    """Days since 1970 of the morning a night leads to, by the sun at that longitude."""
    return int((t + lon * 240 + 6 * 3600) // 86400)


def views(passes: list[Pass], sat: str, side: int, missing=frozenset()) -> list[View]:
    """What each UTC day's picture shows, by the rule that the pass nearest to overhead is on top. A day with a pass
    still missing that would show is left out."""
    out = []
    for d in sorted({p.starts[-1] // 86400 for p in passes}):
        mine = [p for p in passes if p.starts[-1] // 86400 == d]
        depth = np.stack([p.inner for p in mine])
        top = depth.argmax(0)
        if (depth.max(0) <= 0).mean() > 0.03:
            continue
        shares = np.bincount(top, minlength=len(mine)) / top.size
        k = int(shares.argmax())
        if any(s > 0.02 and missing.intersection(p.starts) for s, p in zip(shares, mine)):
            continue
        times = tuple(p.t for p in mine)
        # the other side of an edge may be a day away from this one: twice as bad as 100 minutes
        far = sum(s for s, t in zip(shares, times) if abs(t - times[k]) > 4 * 3600)
        out.append(View(dt.date(1970, 1, 1) + dt.timedelta(d), sat, times[k], float(shares[k] - far),
                        depth.reshape(len(mine), side, side).astype(np.float32), times))
    return out


def usual_views(lon: float, now: float) -> list[View]:
    """Without the index: both satellites cross at about half past one by the sun."""
    out = []
    for back in range(LOOK_BACK):
        d = int(now // 86400) - back
        t = d * 86400 + (1.5 - lon / 15) % 24 * 3600
        if now - t > 6 * 3600:
            out += [View(dt.date(1970, 1, 1) + dt.timedelta(d), sat, t, 1.0, sure=False) for sat in SATS]
    return out


def best_views(found: list[View], lon: float) -> dict[int, list[View]]:
    """For each night the pictures that show it, best first."""
    nights: dict[int, list[View]] = {}
    for v in found:
        nights.setdefault(v.night(lon), []).append(v)
    return {n: sorted(vs, key=lambda v: (-round(v.share, 1), v.sat != "NOAA21")) for n, vs in nights.items()}


# ---- brightness -----------------------------------------------------------------------------------------------------------
# The grey scale of the brightness pictures, from GIBS's own table for them (straight lines between these points keep
# within 1.2 percent of it). It ends at 38; the picture with infrared goes on, by doublings, to about 100.
GREYS = (0, 7, 37, 64, 83, 100, 115, 129, 148, 167, 185, 205, 224, 244, 255)
NANOWATTS = (0, 0.05, 0.65, 1.45, 2.25, 3.15, 4.15, 5.35, 7.35, 10.05, 13.3, 18.15, 24.2, 32.65, 38.6)
SCALE = np.interp(np.arange(256), GREYS, NANOWATTS).astype(np.float32)
# The yearly map has no units. These are the medians of today's map for each of its greys over Belgium and Korea, where
# the lights have changed little.
GREYS_2016 = (0, 5, 30, 55, 80, 105, 130, 155, 180, 205, 230, 250, 255)
NANOWATTS_2016 = (0, 1.5, 2.9, 4.1, 5.3, 6.4, 7.6, 8.8, 10.3, 12.3, 16, 24, 40)
WHITE = 50.0                 # brightness of white cloud under a full moon straight overhead, measured over six nights
GLOW = 0.5                   # of cloud without a moon: airglow and starlight
TOP = 110.0


def pool(a: np.ndarray, w: np.ndarray | None = None) -> np.ndarray:
    """A square plane averaged down to 480 x 480, weighted by w."""
    k = a.shape[0] // S
    if k <= 1:
        return a
    def box(x):
        return x.reshape(S, k, S, k).sum((1, 3))
    return box(a) / (k * k) if w is None else box(a * w) / np.maximum(box(w), 1e-6)


def blur(a: np.ndarray, s: float) -> np.ndarray:
    return ndimage.gaussian_filter(a, s, mode="nearest")


def step(a: float, b: float, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


@dataclass
class Lights:
    """What a place looks like without cloud."""
    now: np.ndarray          # nW
    then: np.ndarray         # 2016, nW
    land: np.ndarray         # the yearly map's ground, 0..1
    day: int = 0             # of the daily map, days since 1970


def read_lights(today: np.ndarray, nights2016: np.ndarray, marble: np.ndarray) -> Lights:
    """From the three maps as RGB(A) arrays."""
    old = nights2016[..., 0].astype(np.float32)
    grey = pool(old)
    r = pool(np.maximum(0, SCALE[today[..., 0]] - 0.45))
    m = marble[..., :3].astype(np.float32)
    # Lights on the yearly picture are orange to white over ground that is blue: red says how much light there is.
    orange = pool(m[..., 0])
    ground = ndimage.percentile_filter(orange[::4, ::4], 30, size=15, mode="nearest")
    ground = ndimage.zoom(ground, S / ground.shape[0], order=1, mode="nearest", grid_mode=True)
    dim = np.clip((orange - ground - 12) / 60, 0, 1) * 1.6
    then = np.maximum(pool(np.interp(old, GREYS_2016, NANOWATTS_2016).astype(np.float32)), dim)
    # The daily map has speckle over dark ground: faint values count only where there is more than that.
    now = r * np.maximum(step(0.5, 1.6, r), step(4, 25, grey))
    now += np.where(r > 34, (pool(m.mean(-1)) / 255) ** 3 * 60, 0)
    blue = pool(m[..., 2])
    lit = blur(np.maximum(now, then), 2)
    w = 1 / (1 + (lit * 4) ** 2)
    land = np.minimum(blue, blur(blue * w, 6) / np.maximum(blur(w, 6), 1e-3))
    return Lights(now, then, np.clip((land - 14) / 75, 0, 1))


def moonlight_over(p: Place, v: View) -> np.ndarray:
    """Moonlight for each pixel, at the time of the pass it shows."""
    lat, lon = grid(p, 24)
    def spread(t):
        return ndimage.zoom(sky(t, lat, lon).light, S / 24, order=1, mode="nearest", grid_mode=True).astype(np.float32)
    if v.depths is None or v.share > 0.995:
        return spread(v.t)
    k = S / v.depths.shape[-1]
    owner = np.stack([ndimage.zoom(d, k, order=1, mode="nearest", grid_mode=True) for d in v.depths]).argmax(0)
    out = np.zeros((S, S), np.float32)
    for i in np.unique(owner):                        # within a few pixels of the edge the brighter of both sides counts
        out = np.maximum(out, ndimage.binary_dilation(owner == i, iterations=4) * spread(v.times[i]))
    return out


def as_bright_as_seen(r: np.ndarray, expected: np.ndarray, moonlight: np.ndarray) -> np.ndarray:
    """Snow under cloud, twilight or haze can outshine the moon's estimate, and an edge between passes can lie a little
    off: raises the estimate to what is seen wherever something wide (so not a light) is brighter than it allows."""
    n, k = S // 8, 8
    white = WHITE * moonlight + GLOW
    beyond = (r - 2.5 * spread_light(expected)) / white
    wide = np.median(beyond.reshape(n, k, n, k).transpose(0, 2, 1, 3).reshape(n, n, k * k), axis=-1)
    over = ndimage.percentile_filter(wide, 88, size=7, mode="nearest") / 0.92
    over = ndimage.zoom(blur(np.clip(over, 1, 8), 1.5), k, order=1, mode="nearest", grid_mode=True)
    return (white * over - GLOW) / WHITE


def spread_light(expected: np.ndarray) -> np.ndarray:
    """Town light as cloud above it scatters it."""
    return blur(expected, 4) * 0.55 + blur(expected, 12) * 0.35 + blur(expected, 30) * 0.1


def separate(r: np.ndarray, expected: np.ndarray, moonlight) -> tuple[np.ndarray, np.ndarray]:
    """Splits brightness into electric light and moonlit ground and cloud, both in nW."""
    white = WHITE * moonlight + GLOW
    likely = np.maximum(blur(expected, 1.2), spread_light(expected))
    share = likely / (likely + 0.3 * white)
    # Lights no map knows: boats, flares, lightning. Small, and well above what is round them.
    above = r - ndimage.percentile_filter(r, 40, size=7, mode="nearest")
    share = np.maximum(share, step(0.8 + 0.55 * white, 2.0 + 0.95 * white, above))
    w = (1 - share) ** 2
    under = np.minimum(np.minimum(r, blur(r * w, 10) / np.maximum(blur(w, 10), 1e-4)), white)
    lights = np.maximum(np.maximum(0, r - under) * share, r - 1.1 * white)
    return np.maximum(lights, 0), np.maximum(0, r - np.maximum(lights, 0))


def light_tone(nw: np.ndarray) -> np.ndarray:
    return np.clip(np.log1p(nw / 0.7) / math.log1p(TOP / 0.7), 0, 1)


def moon_tone(nw: np.ndarray, infrared: np.ndarray, moonlight) -> np.ndarray:
    """Cloud, land and sea, 0..1: whiteness under the moon, dimmer on dark nights, which borrow cloud from infrared."""
    strength = 0.30 + 0.70 * np.clip(moonlight / 0.45, 0, 1) ** 0.38
    c = np.clip((nw - 0.12) / (WHITE * moonlight + GLOW), 0, 1.1)
    c = blur(c, 0.5 + 1.2 * (1 - float(np.mean(strength)))) ** 0.72        # the darker the night, the more noise
    clear = float(np.percentile(infrared, 12))
    cold = np.clip((infrared - clear - 12) / (235 - clear), 0, 1) ** 1.1
    return np.clip(c * strength + (1 - strength) * 0.62 * blur(cold, 0.7) * (1 - 0.5 * c), 0, 1)


def planes(light: np.ndarray, moon: np.ndarray) -> np.ndarray:
    """The two planes as the screen takes them, interleaved: what light covers needs no moonlight."""
    moon = moon * (1 - light) ** 0.8
    return (np.stack([light, moon], -1) * 255 + 0.5).astype(np.uint8)


def read_night(grey: np.ndarray, m15: np.ndarray) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Brightness in nW, share of each pixel that has data, and infrared (0 warm .. 255 cold), from the two pictures."""
    have = (grey[..., 3] > 127).astype(np.float32)
    r = SCALE[grey[..., 0]]
    k = grey.shape[0] // m15.shape[0]
    red = m15[..., 0].astype(np.float32).repeat(k, 0).repeat(k, 1)
    r = np.where(grey[..., 0] >= 250, np.clip(2.4 * 2 ** ((red - 48) / 37.5), 38, TOP), r)
    return pool(r, have), pool(have), pool(m15[..., 2].astype(np.float32))


def grade(grey: np.ndarray, m15: np.ndarray, lights: Lights, moonlight: np.ndarray) -> np.ndarray:
    r, have, infrared = read_night(grey, m15)
    if have.min() < 0.5:                              # a few lost pixels: from their neighbours
        w = np.where(have < 0.5, 0, 1).astype(np.float32)
        r = np.where(w > 0, r, blur(r * w, 3) / np.maximum(blur(w, 3), 1e-3))
    moonlight = as_bright_as_seen(r, lights.now, moonlight)
    a, b = separate(r, lights.now, moonlight)
    return planes(light_tone(a), moon_tone(b, infrared, moonlight))


def grade_map(nw: np.ndarray, land: np.ndarray) -> np.ndarray:
    return planes(light_tone(nw), 0.05 + 0.34 * land)


# What the screen makes of the planes (nightlights.h has the same two ramps); here for previews.
GOLD = ((0, 0, 0), (51, 19, 3), (140, 64, 11), (224, 128, 36), (255, 194, 92), (255, 237, 184), (255, 255, 247))
BLUE = ((2, 3, 8), (8, 12, 27), (22, 32, 57), (48, 66, 102), (92, 115, 153), (153, 176, 207), (217, 232, 247))


def colors(p: np.ndarray) -> np.ndarray:
    def ramp(stops, v):
        at = np.linspace(0, 255, len(stops))
        return np.stack([np.interp(v, at, [s[k] for s in stops]) for k in range(3)], -1)
    return np.clip(ramp(GOLD, p[..., 0]) + ramp(BLUE, p[..., 1]), 0, 255).astype(np.uint8)


# ---- NASA ----------------------------------------------------------------------------------------------------------------
class SourceDown(Exception):
    pass


def store(f: Path, a: np.ndarray):
    part = f.with_suffix(".part")
    with part.open("wb") as out:
        np.savez_compressed(out, a=a)
    part.replace(f)


def load(f: Path) -> np.ndarray:
    with np.load(f) as z:
        return z["a"]


def read_maps(f: Path) -> Lights:
    with np.load(f) as z:
        return Lights(*(z[k].astype(np.float32) for k in ("now", "then", "land")), int(z["day"]))


class Shop:
    """Fetches from NASA, grades, and remembers on disk what it made."""

    def __init__(self, http: httpx.AsyncClient, cache: Path = CACHE):
        self.http, self.dir = http, cache
        self.net = asyncio.Semaphore(2)               # the map server fails now and then when asked for more at once
        self.hands = asyncio.Semaphore(1)
        self.lights: dict[str, Lights] = {}
        self.index: dict[str, tuple[float, list[View]]] = {}
        self.gaps: dict[tuple[str, int], float] = {}      # place and time of passes whose picture had a hole -> when

    async def picture(self, p: Place | None, layer: str, day: dt.date, size: int, png: bool = True) -> np.ndarray:
        """A layer over a place, or the whole Earth, as an RGBA array. The server reports trouble as an XML page with
        status 200."""
        box = p.box if p else (-180, -90, 180, 90)
        ask = {"SERVICE": "WMS", "REQUEST": "GetMap", "VERSION": "1.1.1", "LAYERS": layer, "SRS": "EPSG:4326",
               "BBOX": ",".join(f"{v:.4f}" for v in box), "WIDTH": size, "HEIGHT": size if p else size // 2, "TIME": day.isoformat(),
               "FORMAT": "image/png" if png else "image/jpeg", **({"TRANSPARENT": "TRUE"} if png else {})}
        last = ""
        for wait in (0, 2, 6, 15):
            await asyncio.sleep(wait)
            async with self.net:
                try:
                    r = await self.http.get(WMS, params=ask, timeout=60)
                except httpx.HTTPError as exc:
                    last = type(exc).__name__
                    continue
            if r.status_code == 200 and r.headers.get("content-type", "").startswith("image/"):
                try:
                    return np.asarray(Image.open(io.BytesIO(r.content)).convert("RGBA"))
                except OSError:
                    last = "broken picture"
                    continue
            last = f"status {r.status_code}"
        raise SourceDown(f"{layer} {day} for {p.key if p else 'the Earth'}: {last}")

    def path(self, p: Place, name: str) -> Path:
        # a place that is framed anew starts a new folder
        d = self.dir / f"v{VERSION}" / f"{p.key}-{zlib.crc32(repr(p.box).encode()) & 0xFFFF:04x}"
        d.mkdir(parents=True, exist_ok=True)
        return d / name

    async def maps(self, p: Place) -> Lights:
        """The cloud-free maps of a place, fetched again every few days; old ones do when NASA doesn't answer."""
        f = self.path(p, "maps.npz")
        fresh = f.exists() and time.time() - f.stat().st_mtime < MAPS_DAYS * 86400
        if p.key in self.lights and fresh:
            return self.lights[p.key]
        try:
            if fresh:
                m = read_maps(f)
            else:
                m = await self.fetch_maps(p)
                np.savez_compressed(f, now=m.now.astype(np.float16), then=m.then.astype(np.float16),
                                    land=m.land.astype(np.float16), day=m.day)
        except SourceDown:
            if not f.exists():
                raise
            m = read_maps(f)
        while len(self.lights) > 4:
            self.lights.pop(next(iter(self.lights)))
        self.lights[p.key] = m
        return m

    async def fetch_maps(self, p: Place) -> Lights:
        year = dt.date(2016, 1, 1)
        old = [await self.picture(p, layer, year, 2 * S) for layer in ("VIIRS_Night_Lights", "VIIRS_Black_Marble")]
        for back in range(2, 8):                      # made two days late, and not every day for every place
            day = dt.datetime.fromtimestamp(time.time() - back * 86400, dt.timezone.utc).date()
            try:
                a = await self.picture(p, "VIIRS_NOAA21_GapFilled_BRDF_Corrected_DayNightBand_Radiance", day, 2 * S)
            except SourceDown:
                continue
            if (a[..., 3] > 127).mean() > 0.97:
                async with self.hands:
                    m = await asyncio.to_thread(read_lights, a, *old)
                m.day = (day - dt.date(1970, 1, 1)).days
                return m
        raise SourceDown(f"no cloud-free map for {p.key}")

    async def ask_index(self, sats, since: dt.datetime, until: str, box=None) -> list:
        ask = [("short_name[]", x) for sat in sats for x in SATS[sat]] + [
            ("temporal", f"{since:%Y-%m-%dT%H:%M:%SZ},{until}"), ("page_size", 2000), ("sort_key", "start_date")]
        if box:
            ask.append(("bounding_box", ",".join(f"{v:.3f}" for v in box)))
        async with self.net:
            r = await self.http.get(INDEX, params=ask, timeout=60)
        r.raise_for_status()
        return r.json()["feed"]["entry"]

    async def arrived(self, sat: str, day: dt.date) -> dict[int, bool | None]:
        """Which pieces of a day its pictures have. Looked at again every hour until they are all there."""
        f = self.dir / f"v{VERSION}" / f"pieces-{sat}-{day}.json"
        start = dt.datetime(day.year, day.month, day.day, tzinfo=dt.timezone.utc)
        now = time.time()
        age = (now - start.timestamp()) / 86400
        try:
            asked, full, got = json.loads(f.read_text(encoding="utf-8"))
            if full or now - asked < 3600:
                return {int(t): v for t, v in got.items()}
        except (OSError, ValueError, TypeError, AttributeError):
            pass
        entries = await self.ask_index([sat], start, f"{day}T23:59:59Z")
        a = await self.picture(None, f"VIIRS_{sat}_DayNightBand_At_Sensor_Radiance", day, 360)
        async with self.hands:
            got = await asyncio.to_thread(arrived, entries, a[..., 3] > 127)
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_text(json.dumps([now, age > 1.3 and False not in got.values(), got]), encoding="utf-8")
        return got

    async def passes(self, p: Place) -> list[View]:
        """What the last days' pictures show of a place, asked of the index every half hour."""
        now = time.time()
        if p.key in self.index and now - self.index[p.key][0] < 1800:
            return self.index[p.key][1]
        today = dt.datetime.fromtimestamp(now, dt.timezone.utc)
        since = (today - dt.timedelta(LOOK_BACK)).replace(hour=0, minute=0, second=0)
        found = []
        try:
            entries = await self.ask_index(SATS, since, "", p.box)
            lat, lon = grid(p, 60)
            points = unit(lat.ravel(), lon.ravel())
            for sat in SATS:
                # the quick version is filed under another name, so the satellite is told by its data set
                mine = [g for g in entries if {"NOAA20": "JPSS1", "NOAA21": "JPSS2"}[sat] in str(g.get("dataset_id"))]
                crossings = read_passes(mine, points, lambda t: sky(t, p.lat, p.lon).sun < DARK)
                # days further back are taken to be complete
                days = await asyncio.gather(*(self.arrived(sat, (today - dt.timedelta(back)).date()) for back in range(CHECKED)))
                got = {t: v for d in days for t, v in d.items()}
                found += views(crossings, sat, 60, missing_pieces(got))
        except (httpx.HTTPError, SourceDown, KeyError, TypeError, ValueError) as exc:
            log.warning("index of passes for %s: %s", p.key, type(exc).__name__)
            found = []
        f = self.path(p, "passes.json")
        if found:
            f.write_text(json.dumps([[v.day.isoformat(), v.sat, v.t, v.share] for v in found]), encoding="utf-8")
        else:
            try:                                      # the last good answer, then a guess
                found = [View(dt.date.fromisoformat(d), sat, t, share) for d, sat, t, share in
                         json.loads(f.read_text(encoding="utf-8"))]
            except (OSError, ValueError):
                found = []
            found += [v for v in usual_views(p.lon, now) if not found or v.t > max(x.t for x in found) + 12 * 3600]
        self.index[p.key] = (now, found)
        return found

    def night_file(self, p: Place, v: View) -> Path:
        return self.path(p, f"{v.night(p.lon)}_{v.sat}_{int(v.t) // 60}.npz")

    async def night(self, p: Place, v: View) -> np.ndarray | None:
        """The planes of one night, or None when its picture has a gap."""
        f = self.night_file(p, v)
        if f.exists():
            return load(f)
        lights = await self.maps(p)
        size = 2 * S if p.km <= 1500 else 4 * S       # the pictures' own pixels are 500 m, and the server skips, not averages
        grey = await self.picture(p, f"VIIRS_{v.sat}_DayNightBand_At_Sensor_Radiance", v.day, size)
        if (grey[..., 3] > 127).mean() < 0.985:
            return None
        m15 = await self.picture(p, f"VIIRS_{v.sat}_DayNightBand_AtSensor_M15", v.day, S, png=False)
        async with self.hands:
            out = await asyncio.to_thread(lambda: grade(grey, m15, lights, moonlight_over(p, v)))
        store(f, out)
        return out


# ---- what a place shows --------------------------------------------------------------------------------------------------
DAYS, MONTHS = "MON TUE WED THU FRI SAT SUN".split(), "JAN FEB MAR APR MAY JUN JUL AUG SEP OCT NOV DEC".split()
NIGHT, MAP, OLD_MAP = 0, 1, 2


@dataclass
class Frame:
    """One picture of a place, and the words that go with it."""
    code: int                # tells pictures of a place apart: minute of the pass, day of the map, 1 for the old map
    kind: int
    t: int
    short: str
    long: str
    info: str                # lines split by |
    lit: int = 0             # percent of the moon's face
    waxing: bool = False
    height: int = 0          # of the moon, degrees
    view: View | None = None


def day_words(d: int) -> tuple[str, str]:
    """Weekday, and month with day, of a day number."""
    day = dt.date(1970, 1, 1) + dt.timedelta(d)
    return DAYS[day.weekday()], f"{MONTHS[day.month - 1]} {day.day}"


def night_frame(p: Place, v: View) -> Frame:
    s = sky(v.t, p.lat, p.lon)
    week, date = day_words(v.night(p.lon))
    when = dt.datetime.fromtimestamp(v.t, dt.timezone.utc)
    lit, up = round(s.lit * 100), round(float(s.moon))
    moon = f"Moon {lit}% lit, {up} degrees high" if up > 0 else "Moon below the horizon"
    return Frame(int(v.t // 60), NIGHT, int(v.t), week, f"{week} {date}",
                 f"{v.sat[:4]}-{v.sat[4:]}, {'' if v.sure else 'about '}{when:%H:%M} UTC on {when:%b} {when.day}|{moon}",
                 lit, s.waxing, up, v)


def map_frames(m: Lights) -> list[Frame]:
    """The two maps, except where they would be black: on the open sea."""
    if (m.then > 1).mean() < 0.0005:
        return []
    date = day_words(m.day)[1]
    return [Frame(m.day, MAP, m.day * 86400, "MAP", f"MAP WITHOUT CLOUD|{date}", f"Map of {date.capitalize()}|Moonlight and cloud taken off"),
            Frame(1, OLD_MAP, 0, "2016", "MAP WITHOUT CLOUD|2016", "Map of 2016|Moonlight and cloud taken off")]


def pick_nights(found: list[View], lon: float, skip=frozenset(), want: int = NIGHTS, least: float = 0.75) -> list[View]:
    """The newest nights, oldest first. One with the edge of a pass across it is taken only as the newest, or when there
    are too few whole ones; below `least` it isn't taken at all."""
    whole, cut = [], []
    for n, vs in sorted(best_views(found, lon).items(), reverse=True):
        v = next((v for v in vs if int(v.t) not in skip and v.share >= least), None)
        if v:
            (whole if v.share >= 0.85 or not (whole or cut) else cut).append(v)
    return sorted((whole + cut)[:want], key=lambda v: v.t)


def play_order(frames: list[Frame]) -> list[int]:
    """The newest night, the maps, then from the oldest night on: also the order to send them in."""
    nights = [i for i, f in enumerate(frames) if f.kind == NIGHT]
    return nights[-1:] + [i for i, f in enumerate(frames) if f.kind != NIGHT] + nights[:-1]


async def plan(shop: Shop, p: Place, nights: int = NIGHTS) -> list[Frame]:
    lights = await shop.maps(p)
    # a hole may have been filled in since
    skip = {t for (key, t), seen in shop.gaps.items() if key == p.key and time.time() - seen < 3 * 3600}
    return [night_frame(p, v) for v in pick_nights(await shop.passes(p), p.lon, skip, nights, 0.75 if p.km < 1900 else 0.55)] + map_frames(lights)


async def paint(shop: Shop, p: Place, f: Frame) -> np.ndarray | None:
    """A frame's planes; None for a night with a gap, which is remembered and not planned again."""
    if f.view:
        a = await shop.night(p, f.view)
        if a is None:
            shop.gaps[p.key, int(f.view.t)] = time.time()
        return a
    m = await shop.maps(p)
    return grade_map(m.now if f.kind == MAP else m.then, m.land)


# ---- messages -------------------------------------------------------------------------------------------------------------
PIECE = 9000                 # bytes of a picture in one message; 12 KB as text
AHEAD = 2                    # pieces on the way at most: the screen takes all that are in line before it looks at touches


def places_message() -> str:
    return "\n".join(["P\t" + "|".join(f"{name}#{color:06X}" for name, color in GROUPS)] +
                     [f"{p.group}\t{p.name}" for p in PLACES])


def set_message(seq: int, place: int, frames: list[Frame], note: str = "") -> str:
    p = PLACES[place]
    return "\n".join([f"L\t{seq}\t{place}\t{note}\t{p.km:,} km across\t{p.fact}"] +
                     [f"{f.code}\t{f.kind}\t{f.t}\t{f.short}\t{f.long}\t{f.info}\t{f.lit}\t{int(f.waxing)}\t{f.height}"
                      for f in frames])


def status_message(place: int, note: str = "") -> str:
    return f"S\t{int(time.time())}\t{place}\t{note}"


def picture_messages(seq: int, i: int, planes: np.ndarray) -> list[str]:
    raw = planes.tobytes()
    return [f"D\t{seq}\t{i}\t{at}\t{len(raw)}\n{pack6(raw[at:at + PIECE])}" for at in range(0, len(raw), PIECE)]


@dataclass
class Report:
    """What the screen says it wants and holds."""
    want: int = -1
    next: int = -1
    boot: str = ""
    slots: int = 0
    pieces: int = 0          # taken in since it started
    held: dict[int, int] = field(default_factory=dict)      # set number -> a bit for each picture it has

    @classmethod
    def read(cls, text: str) -> "Report | None":
        r = cls()
        try:
            for w in text.split():
                k, v = w[0], w[1:]
                if k == "v":
                    r.want = int(v)
                elif k == "n":
                    r.next = int(v)
                elif k == "k":
                    r.boot = v
                elif k == "c":
                    r.slots = int(v)
                elif k == "g":
                    r.pieces = int(v)
                elif k == "s":
                    seq, mask = v.split(":")
                    r.held[int(seq)] = int(mask, 16)
        except ValueError:
            return None
        return r if r.boot and 0 <= r.want < len(PLACES) and -1 <= r.next < len(PLACES) else None


# ---- feeding the screen ---------------------------------------------------------------------------------------------------
class Feed:
    """Prepares the place on the screen and the one after it, and sends what the screen doesn't have."""

    def __init__(self, screen, shop: Shop):
        self.screen, self.shop = screen, shop
        self.report: Report | None = None
        self.changed = asyncio.Event()
        self.plans: dict[int, tuple[float, list[Frame]]] = {}
        self.ready: dict[int, set[int]] = {}          # place -> codes whose planes are on disk
        self.retry: dict[int, float] = {}             # place -> not before this time
        self.trouble: dict[int, str] = {}
        self.seq = int(time.time()) % 1000000
        self.sets: dict[int, tuple[int, list[Frame], str]] = {}      # place -> number, frames, note as sent
        self.session = ("", 0)

    def on_view(self, text: str):
        r = Report.read(text)
        if r:
            self.report = r
            self.changed.set()

    def nights(self) -> int:
        """Nights that fit, leaving room for the two maps and the start of the next place."""
        return max(1, min(NIGHTS, self.report.slots - 4)) if self.report else NIGHTS

    # -- preparing
    async def prepare_one(self, place: int) -> bool:
        """The next piece of work for a place; False when there is none."""
        now, p = time.time(), PLACES[place]
        if now < self.retry.get(place, 0):
            return False
        at, frames = self.plans.get(place, (0.0, []))
        try:
            if now - at > 1800 or not frames:
                frames = await plan(self.shop, p, self.nights())
                self.plans[place] = (now, frames)
                # a view that was given up on may come back with the next answer of the index
                self.ready[place] = self.ready.get(place, set()) & {f.code for f in frames}
                self.trouble.pop(place, None)
                return True
            for i in play_order(frames):
                f = frames[i]
                if f.code in self.ready.setdefault(place, set()):
                    continue
                if await paint(self.shop, p, f) is None:
                    log.info("%s: %s has a gap", p.name, f.long)
                    self.plans[place] = (at, await plan(self.shop, p, self.nights()))
                else:
                    self.ready[place].add(f.code)
                self.trouble.pop(place, None)
                return True
        except SourceDown as exc:
            log.warning("source: %s", exc)
            self.retry[place] = now + 60
            self.trouble[place] = "NO SOURCE"
            self.changed.set()
        return False

    def ahead(self) -> list[int]:
        r = self.report
        return [x for x in dict.fromkeys((r.want, r.next)) if x >= 0] if r else []

    async def prepare(self):
        while True:
            busy = False
            for place in self.ahead():
                try:
                    busy = await self.prepare_one(place)
                except Exception:
                    log.exception("preparing %s", PLACES[place].name)
                    self.retry[place] = time.time() + 120
                if busy:
                    self.changed.set()
                    break
            if not busy:
                await asyncio.sleep(1)

    # -- sending
    async def say(self, text: str):
        if not await self.screen.send(text):
            raise ConnectionError

    async def send_one(self) -> bool:
        """Sends the one thing the screen needs most; False when it has everything that is ready."""
        r = self.report
        room = r.slots
        for place in self.ahead():
            if place not in self.plans:
                continue
            frames = self.plans[place][1]
            nights = any(f.kind == NIGHT for f in frames)
            note = self.trouble.get(place, "" if nights else "NO DARK NIGHTS")
            was = self.sets.get(place)
            if not was or was[0] not in r.held or [f.code for f in was[1]] != [f.code for f in frames] or was[2] != note:
                if was and was[0] not in r.held and time.time() - self.sent_at < 2 and was[2] == note:
                    return False                      # its answer is on the way
                self.seq += 1
                self.sets[place] = (self.seq, frames, note)
                self.sent_at = time.time()
                await self.say(set_message(self.seq, place, frames, note))
                return True
            seq, held = was[0], r.held[was[0]]
            for i in play_order(frames)[:max(0, room)]:
                if held >> i & 1 or frames[i].code not in self.ready.get(place, ()):
                    continue
                planes = await paint(self.shop, PLACES[place], frames[i])
                if planes is None:
                    continue
                t0, before = time.time(), self.report.pieces
                for n, m in enumerate(picture_messages(seq, i, planes)):
                    for _ in range(40):
                        if n - (self.report.pieces - before) < AHEAD:
                            break
                        await asyncio.sleep(0.025)
                    await self.say(m)
                    if self.report.want != place and self.report.want != r.want:
                        return True                   # another place was asked for meanwhile
                for _ in range(30):
                    if self.report.held.get(seq, 0) >> i & 1:
                        log.info("sent %s, %s in %.1f s", PLACES[place].name, frames[i].long, time.time() - t0)
                        break
                    await asyncio.sleep(0.1)
                return True
            room -= len(frames)
        return False

    sent_at = 0.0

    async def run(self):
        work = asyncio.create_task(self.prepare())
        told = 0.0
        note = ""
        try:
            while True:
                self.changed.clear()
                r = self.report
                if r and self.screen.connected.is_set():
                    try:
                        if self.session != (r.boot, self.screen.connects):
                            self.sets.clear()
                            await self.say(places_message())
                            self.session, told = (r.boot, self.screen.connects), 0.0
                        now_note = self.trouble.get(r.want, "") if r.want not in self.plans else ""
                        if time.time() - told > 60 or now_note != note:
                            await self.say(status_message(r.want, now_note))
                            told, note = time.time(), now_note
                        if await self.send_one():
                            continue
                    except ConnectionError:
                        self.session = ("", 0)
                        await asyncio.sleep(1)
                try:
                    await asyncio.wait_for(self.changed.wait(), 1)
                except asyncio.TimeoutError:
                    pass
        finally:
            work.cancel()


def tidy(cache: Path = CACHE, now: float | None = None):
    """Forgets nights that are no longer shown, and gradings of an older version."""
    today = int((now or time.time()) // 86400)
    for d in cache.glob("v*"):
        for f in d.glob("*/*.*"):
            first = f.name.split("_")[0]
            if d.name != f"v{VERSION}" or f.suffix == ".part" or first.isdigit() and int(first) < today - LOOK_BACK - 2:
                f.unlink(missing_ok=True)
        for f in d.glob("pieces-*.json"):
            if d.name != f"v{VERSION}" or f.stem[-10:] < (dt.date(1970, 1, 1) + dt.timedelta(today - LOOK_BACK - 2)).isoformat():
                f.unlink(missing_ok=True)


async def serve(args):
    screen = PicScreen(args.host, "nightlights", lambda text: feed.on_view(text))
    async with httpx.AsyncClient(headers={"User-Agent": UA}) as http:
        feed = Feed(screen, Shop(http))
        await screen.start()
        run = asyncio.create_task(feed.run())
        try:
            while not run.done():
                await asyncio.to_thread(tidy)
                await asyncio.wait([run], timeout=6 * 3600)
            await run
        finally:
            run.cancel()


async def dump(args):
    """Every message for some places, as files: PLACE-set.txt, then PLACE-0.txt and so on in the order of sending."""
    out = Path(args.dump)
    out.mkdir(parents=True, exist_ok=True)
    (out / "places.txt").write_text(places_message(), encoding="utf-8", newline="\n")
    async with httpx.AsyncClient(headers={"User-Agent": UA}) as http:
        shop = Shop(http)
        for seq, key in enumerate(args.place or ["nile", "korea"], 1):
            place = next(i for i, p in enumerate(PLACES) if p.key == key)
            while True:
                frames = await plan(shop, PLACES[place])
                done = [(i, await paint(shop, PLACES[place], frames[i])) for i in play_order(frames)]
                if all(a is not None for _, a in done):
                    break
            (out / f"{key}-set.txt").write_text(set_message(seq, place, frames), encoding="utf-8", newline="\n")
            for n, (i, a) in enumerate(done):
                (out / f"{key}-{n}.txt").write_text("\0".join(picture_messages(seq, i, a)), encoding="utf-8", newline="\n")
            print(key, len(frames))


# ---- lettering --------------------------------------------------------------------------------------------------------------
CAPS = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:-+/%()'"
SMALL_LETTERS = "abcdefghijklmnopqrstuvwxyz"
FONTS = [("BIG", 36, 700, CAPS), ("MID", 22, 600, CAPS), ("SMALL", 17, 600, CAPS + SMALL_LETTERS), ("TINY", 14, 600, CAPS)]


def make_font():
    """firmware/nightlights_font.h: the lettering (Inter, as ESPHome caches it for the other firmwares)."""
    from PIL import ImageDraw, ImageFont

    from . import FIRMWARE

    def rows(values, per):
        return "\n".join("  " + ",".join(str(v) for v in values[i:i + per]) + "," for i in range(0, len(values), per))
    out = ["// Made by: python -m sensecap.nightlights --make-font",
           "// The Inter typeface (SIL Open Font License 1.1), 4 bits a pixel, a row starting on a new byte.",
           "#pragma once", "#include <cstdint>", "namespace nightlights {",
           "struct Glyph {\n  uint16_t at;\n  uint8_t w, h;\n  int8_t x, y;\n  uint8_t step;\n};",
           f'static const char NL_CHARS[] = "{CAPS + SMALL_LETTERS}";',
           f"static const int NL_CAPS = {len(CAPS)};  // the larger sizes have only these"]
    for name, size, weight, chars in FONTS:
        font = ImageFont.truetype(str(FIRMWARE / f".esphome/font/Inter@{weight}@False@v1.ttf"), size)
        glyphs, data = [], []
        for ch in chars:
            x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")
            w, h = (max(0, x1 - x0), max(0, y1 - y0)) if ch != " " else (0, 0)
            im = Image.new("L", (w + 1, h or 1))
            ImageDraw.Draw(im).text((-x0, -y0), ch, fill=255, font=font, anchor="ls")
            a = (np.asarray(im)[:h, :w].astype(int) * 15 + 127) // 255
            across = round(font.getlength("0" if ch.isdigit() else ch))      # figures of one width don't jiggle
            x0 += round((across - font.getlength(ch)) / 2)
            glyphs.append(f"{{{len(data)},{w},{h},{x0 if w else 0},{y0 if w else 0},{across}}}")
            for r in a:
                r = list(r) + [0] * (w % 2)
                data += [int(r[i]) << 4 | int(r[i + 1]) for i in range(0, len(r), 2)]
        out.append(f"static const uint8_t NL_BITS_{name}[] = {{\n{rows(data, 32)}\n}};")
        out.append(f"static const Glyph NL_FONT_{name}[] = {{\n{rows(glyphs, 6)}\n}};")
    out.append("}  // namespace nightlights")
    (FIRMWARE / "nightlights_font.h").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-nightlights.local")
    ap.add_argument("--dump", help="write the messages for some places to this folder instead of sending them")
    ap.add_argument("--place", nargs="+", choices=[p.key for p in PLACES])
    ap.add_argument("--make-font", action="store_true")
    args = ap.parse_args()
    if args.make_font:
        return make_font()
    setup_logging("nightlights", console=True)
    try:
        asyncio.run(dump(args) if args.dump else serve(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
