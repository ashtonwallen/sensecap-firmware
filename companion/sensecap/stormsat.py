"""Feeds the Storm Satellite firmware (stormsat.yaml): loops of the last hours from weather satellites.

  Live sectors   NOAA points GOES-19 (75 W) and GOES-18 (137 W) at two small squares each, where the weather is dangerous,
                 and photographs them every minute. NOAA/NESDIS/STAR publishes every picture at
                 cdn.star.nesdis.noaa.gov/GOES19/ABI/MESO/M1/GEOCOLOR/2027..._GOES19-ABI-MESO-GEOCOLOR-38N-75W-1000x1000.jpg
                 (year, day of the year, hour, minute and second in UTC, then the middle of the square). When NOAA stops a
                 sector its pictures stay there, so the last loop can still be shown, marked as stopped.
  Fixed views    Sectors and the full disk from the same place, every 5 or 10 minutes. "Users are free to use the images
                 ... as long as credit is given to the NOAA / NESDIS Center for Satellite Applications and Research."
  Europe, Africa EUMETSAT's Meteosat-12 from EUMETView (view.eumetsat.int), every 10 minutes: "Core" data under CC BY 4.0.
  West Pacific   Japan's Himawari-9 from NASA GIBS (gibs.earthdata.nasa.gov), every 10 minutes: infrared, and for the color
                 view its red-light picture by day over the infrared by night.

Each picture is prepared once: NOAA's lines, labels, logo and caption come off (stormsat_map.py), it is cut square to
480 x 480, infrared gets this screen's own colors, and two JPEGs (top and bottom half) go to logs/stormsat/. A loop is
144 pictures: 2.4 hours of a live sector, 12 hours at 5 minutes, a day at 10; LONG takes every third or second one.
The newest goes to the screen first and the loop grows backwards from it; then each new picture as it is published.

Only the place on the screen is followed. The directory lists of NOAA's server are large (600 KB packed), so they are
read once and the next names are worked out from the last; a list is read again when that fails, at most every 5 minutes.

Run: uv run python -m sensecap.stormsat [--host sensecap-stormsat.local]
     ... --dump DIR [--place KEY] [--infrared] [--long] [--count N]   writes the messages for stormsat_preview.py instead
     ... --make-font                                                 rewrites firmware/stormsat_font.h
"""
from __future__ import annotations

import argparse
import asyncio
import datetime as dt
import functools
import io
import logging
import math
import random
import re
import shutil
import struct
import time
from dataclasses import dataclass, field
from pathlib import Path

import httpx
import numpy as np
from PIL import Image
from scipy import ndimage

from . import FIRMWARE
from . import stormsat_map as sm
from .common import setup_logging
from .picrelay import UA, PicScreen, pack6, screen_text

log = logging.getLogger("sensecap.stormsat")
STAR = "https://cdn.star.nesdis.noaa.gov"
EUM = "https://view.eumetsat.int/geoserver"
GIBS = "https://gibs.earthdata.nasa.gov"
SLOT = 40960                 # bytes for a picture, as in stormsat.h
COUNT = 144                  # pictures in a loop
CHUNK = 12000                # payload characters per message: the board receives each one in its small internal RAM
VERSION = 3                  # of how pictures are prepared: a new number leaves the old cache behind
KEEP_DAYS = 3
COLOR, INFRARED = 0, 1


# ---- places -------------------------------------------------------------------------------------------------------------
@dataclass(frozen=True)
class Place:
    key: str
    name: str                # live sectors are named after where they are
    kind: str                # "live", "sector", "disk", "eum", "gibs"
    sat: int = 0
    path: str = ""
    size: str = ""
    step: int = 600          # seconds between pictures
    box: tuple = ()          # square of the source picture that is shown: x, y, side; metres (EPSG:3857) for web maps
    miles: int = 0           # across


PLACES = [
    Place("e1", "", "live", 19, "MESO/M1", "1000x1000", 60, (108, 40, 890)),
    Place("e2", "", "live", 19, "MESO/M2", "1000x1000", 60, (108, 40, 890)),
    Place("w1", "", "live", 18, "MESO/M1", "1000x1000", 60, (108, 40, 890)),
    Place("w2", "", "live", 18, "MESO/M2", "1000x1000", 60, (108, 40, 890)),
    Place("ne", "NORTHEAST", "sector", 19, "SECTOR/ne", "1200x1200", 300, (110, 0, 1082)),
    Place("eus", "EAST COAST", "sector", 19, "SECTOR/eus", "1000x1000", 300, (108, 30, 890)),
    Place("ga", "GULF COAST", "sector", 19, "SECTOR/ga", "1000x1000", 300, (108, 30, 890)),
    Place("car", "CARIBBEAN", "sector", 19, "SECTOR/car", "1000x1000", 600, (108, 40, 890)),
    Place("taw", "TROPICAL ATLANTIC", "sector", 19, "SECTOR/taw", "1800x1080", 600, (640, 0, 1040)),
    Place("nsa", "AMAZON", "sector", 19, "SECTOR/nsa", "1800x1080", 600, (260, 0, 1040)),
    Place("wus", "WEST COAST", "sector", 18, "SECTOR/wus", "1000x1000", 600, (108, 40, 890)),
    Place("np", "NORTH PACIFIC", "sector", 18, "SECTOR/np", "1800x1080", 600, (400, 0, 1040)),
    Place("ak", "ALASKA", "sector", 18, "SECTOR/ak", "1000x1000", 600, (108, 76, 890)),
    Place("eur", "EUROPE", "eum", box=(-2200000, 4000000, 5600000)),
    Place("afr", "CENTRAL AFRICA", "eum", box=(-400000, -2800000, 4800000)),
    Place("wpac", "WEST PACIFIC", "gibs", box=(12300000, -900000, 5400000)),
    Place("fde", "AMERICAS", "disk", 19, "FD", "678x678", 600, (-9, -9, 696)),
    Place("fdw", "PACIFIC", "disk", 18, "FD", "678x678", 600, (-9, -9, 696)),
]
SAT_LON = {19: -75.0, 18: -137.0}
BAND_DIR = {COLOR: "GEOCOLOR", INFRARED: "13"}
EUM_LAYER = {COLOR: "rgb_geocolour", INFRARED: "ir105_hrfi"}
AHI_IR, AHI_RED = "Himawari_AHI_Band13_Clean_Infrared", "Himawari_AHI_Band3_Red_Visible_1km"

# Names for a square about 500 miles wide, by the nearest of these middles.
REGIONS = [
    (45, -69, "MAINE"), (43.5, -72, "NEW ENGLAND"), (42.5, -76, "NEW YORK"), (39, -75.5, "MID-ATLANTIC"),
    (39, -81, "APPALACHIANS"), (35.5, -79, "CAROLINAS"), (33, -83.5, "GEORGIA"),
    (28, -81.5, "FLORIDA"), (33, -87, "ALABAMA"), (32.5, -90, "MISSISSIPPI"), (31, -92.5, "LOUISIANA"),
    (36, -87, "TENNESSEE"), (38, -85.5, "KENTUCKY"), (40.5, -83.5, "OHIO VALLEY"), (40, -89, "ILLINOIS"),
    (43.5, -84.5, "MICHIGAN"), (44.5, -89.5, "WISCONSIN"), (46, -94.5, "MINNESOTA"), (42, -93.5, "IOWA"),
    (38.5, -92.5, "MISSOURI"), (35, -92.5, "ARKANSAS"), (35.5, -97.5, "OKLAHOMA"), (38.5, -98.5, "KANSAS"),
    (41.5, -99.5, "NEBRASKA"), (45, -100.5, "DAKOTAS"), (32.5, -97, "NORTH TEXAS"), (28.5, -98, "SOUTH TEXAS"),
    (32, -102.5, "WEST TEXAS"), (34.5, -106, "NEW MEXICO"), (39, -105.5, "COLORADO"), (43, -107.5, "WYOMING"),
    (47, -109.5, "MONTANA"), (44, -114.5, "IDAHO"), (39.5, -111.5, "UTAH"), (34, -111.7, "ARIZONA"),
    (39.5, -117, "NEVADA"), (34.5, -118, "SOUTHERN CALIFORNIA"), (38.5, -121.5, "NORTHERN CALIFORNIA"),
    (44, -121.5, "OREGON"), (47.5, -121, "WASHINGTON STATE"), (37, -127, "OFF CALIFORNIA"), (46, -129, "OFF THE NORTHWEST"),
    (37, -70, "OFF THE EAST COAST"), (32, -75, "OFF THE CAROLINAS"), (41, -65, "GEORGES BANK"), (44.5, -63, "NOVA SCOTIA"),
    (48, -54, "NEWFOUNDLAND"), (48, -66, "GULF OF ST LAWRENCE"), (47, -75, "QUEBEC"), (48, -85, "LAKE SUPERIOR"),
    (51, -94, "WESTERN ONTARIO"), (52, -105, "CANADIAN PRAIRIES"), (52, -121, "BRITISH COLUMBIA"), (58, -85, "HUDSON BAY"),
    (26, -90, "GULF OF MEXICO"), (28, -87, "GULF OF MEXICO"), (23, -94, "GULF OF MEXICO"), (20, -89.5, "YUCATAN"),
    (19, -98, "CENTRAL MEXICO"), (26, -104, "NORTHERN MEXICO"), (26, -112, "BAJA CALIFORNIA"), (16, -96, "SOUTHERN MEXICO"),
    (14, -88, "CENTRAL AMERICA"), (9.5, -82, "PANAMA"), (22, -79, "CUBA"), (25, -76, "BAHAMAS"), (18.5, -71, "HISPANIOLA"),
    (18, -66, "PUERTO RICO"), (15, -61, "LESSER ANTILLES"), (15, -75, "CARIBBEAN SEA"), (16, -83, "WESTERN CARIBBEAN"),
    (32, -65, "BERMUDA"), (30, -55, "CENTRAL ATLANTIC"), (26, -42, "CENTRAL ATLANTIC"), (38, -45, "NORTH ATLANTIC"),
    (48, -35, "NORTH ATLANTIC"), (38, -28, "AZORES"), (15, -45, "TROPICAL ATLANTIC"), (12, -33, "TROPICAL ATLANTIC"),
    (15, -23, "CAPE VERDE"), (5, -40, "TROPICAL ATLANTIC"), (22, -60, "WESTERN ATLANTIC"), (60, -40, "GREENLAND"),
    (7, -66, "VENEZUELA"), (4, -73, "COLOMBIA"), (-1, -78.5, "ECUADOR"), (-10, -76, "PERU"), (-4, -62, "AMAZON"),
    (-15, -48, "BRAZIL"), (-8, -38, "NORTHEAST BRAZIL"), (-17, -65, "BOLIVIA"), (-27, -53, "SOUTHERN BRAZIL"),
    (-34, -63, "ARGENTINA"), (-34, -72, "CHILE"), (-48, -70, "PATAGONIA"), (-35, -45, "SOUTH ATLANTIC"),
    (61, -150, "SOUTHERN ALASKA"), (65, -152, "INTERIOR ALASKA"), (56, -147, "GULF OF ALASKA"), (57, -134, "ALASKA PANHANDLE"),
    (53, -170, "ALEUTIANS"), (58, -175, "BERING SEA"), (70, -155, "ARCTIC ALASKA"), (45, -145, "NORTH PACIFIC"),
    (42, -160, "NORTH PACIFIC"), (48, -165, "NORTH PACIFIC"), (30, -140, "EASTERN PACIFIC"), (20, -130, "EASTERN PACIFIC"),
    (14, -110, "EASTERN PACIFIC"), (15, -120, "EASTERN PACIFIC"), (21, -157, "HAWAII"), (17, -148, "EAST OF HAWAII"),
    (18, -166, "WEST OF HAWAII"), (28, -160, "NORTH OF HAWAII"), (5, -150, "CENTRAL PACIFIC"), (8, -170, "CENTRAL PACIFIC"),
    (-9, -140, "MARQUESAS"), (-17, -149, "TAHITI"), (-9, -147, "SOUTH PACIFIC"), (-20, -160, "COOK ISLANDS"),
    (-14, -171, "SAMOA"), (-18, 178, "FIJI"), (-30, -140, "SOUTH PACIFIC"), (-28, -109, "EASTER ISLAND"),
]


def region(lat: float, lon: float) -> str:
    def far(r):
        d = (r[1] - lon + 180) % 360 - 180
        return (r[0] - lat) ** 2 + (d * math.cos(math.radians(lat))) ** 2
    return min(REGIONS, key=far)[2]


def parse_centre(text: str) -> tuple[float, float] | None:
    """'38N-75W' -> (38.0, -75.0); NOAA writes 999S-999W when it doesn't know."""
    m = re.fullmatch(r"(\d+)([NS])-(\d+)([EW])", text or "")
    if not m or int(m[1]) > 90 or int(m[3]) > 180:
        return None
    return float(m[1]) * (1 if m[2] == "N" else -1), float(m[3]) * (1 if m[4] == "E" else -1)


# ---- what each source has --------------------------------------------------------------------------------------------------
@dataclass(frozen=True)
class Frame:
    t: int                   # Unix time of the picture
    name: str = ""           # NOAA's file name
    centre: str = ""         # of a live sector


def stamp(text: str) -> int:
    """NOAA's YYYYDDDHHMM or YYYYDDDHHMMSS as Unix time."""
    d = dt.datetime.strptime(text[:11], "%Y%j%H%M").replace(tzinfo=dt.timezone.utc)
    return int(d.timestamp()) + int(text[11:13] or 0)


def unstamp(t: int, seconds: bool) -> str:
    return dt.datetime.fromtimestamp(t, dt.timezone.utc).strftime("%Y%j%H%M%S" if seconds else "%Y%j%H%M")


def parse_listing(html: str, size: str) -> list[Frame]:
    """The pictures of one size in a directory list, oldest first."""
    out = {}
    for name, when, rest in re.findall(r'href="((\d{13}|\d{11})_([^"/]*?)-' + re.escape(size) + r'\.jpg)"', html):
        m = re.search(r"-(\d+[NS]-\d+[EW])$", rest)
        try:
            t = stamp(when)
        except ValueError:
            continue
        out[t] = Frame(t, name, m[1] if m else "")
    return [out[t] for t in sorted(out)]


def next_names(frames: list[Frame], step: int) -> list[str]:
    """What the picture after the newest is probably called. A live sector's second of the minute differs now and then
    by two or three; the ones seen lately come first, most usual first."""
    last = frames[-1]
    when, rest = last.name.split("_", 1)
    if len(when) == 11:
        return [f"{unstamp(last.t + step, False)}_{rest}"]
    minute = last.t // 60 * 60 + step
    recent = [f.t % 60 for f in frames[-60:]]
    return [f"{unstamp(minute + s, True)}_{rest}" for s in sorted(set(recent), key=lambda s: -recent.count(s))[:4]]


def newest_run(frames: list[Frame], at_least: int = 15) -> list[Frame]:
    """The pictures of a live sector since it was last moved; while those are still few, the ones before the move."""
    runs: list[list[Frame]] = []
    for f in frames:
        if not runs or runs[-1][-1].centre != f.centre:
            runs.append([])
        runs[-1].append(f)
    return next((r for r in reversed(runs) if len(r) >= at_least), runs[-1] if runs else [])


def plan(frames: list[Frame], step: int, every: int, count: int) -> list[Frame]:
    """The pictures of a loop, newest first: every one, or one in `every` by the clock, so that the choice doesn't
    change when a new picture comes. Pictures from before a gap of more than two hours are left out."""
    out: list[Frame] = []
    for f in reversed(frames):
        if round(f.t / step) % every:
            continue
        if out and out[-1].t - f.t > max(7200, 3 * step * every):
            break
        out.append(f)
        if len(out) == count:
            break
    return out


class SourceDown(Exception):
    pass


class Feed:
    """The pictures a source has of one place in one band."""
    LIST_AGE = 300           # a list is read at most this often

    def __init__(self, place: Place, band: int, http: httpx.AsyncClient):
        self.place, self.band, self.http = place, band, http
        self.frames: list[Frame] = []
        self.listed = 0.0
        self.tried = 0.0
        self.lag = 30.0          # seconds from the picture's time to when it's worth asking for it

    @property
    def base(self) -> str:
        return f"{STAR}/GOES{self.place.sat}/ABI/{self.place.path}/{BAND_DIR[self.band]}/"

    async def _text(self, url: str) -> str:
        try:
            r = await self.http.get(url)
            r.raise_for_status()
            return r.text
        except httpx.HTTPError as exc:
            raise SourceDown(f"{type(exc).__name__} {url}") from exc

    async def refresh(self, age: float = LIST_AGE):
        """Reads the whole list, unless that was done less than `age` seconds ago."""
        if self.frames and time.time() - self.listed < age:
            return
        p, self.listed = self.place, time.time()
        if p.kind in ("live", "sector", "disk"):
            found = await asyncio.to_thread(parse_listing, await self._text(self.base), p.size)
        elif p.kind == "eum":
            layer = EUM_LAYER[self.band]
            found = times_eum(await self._text(f"{EUM}/mtg_fd/{layer}/ows?service=WMS&version=1.3.0&request=GetCapabilities"), layer)
        else:
            day = dt.datetime.fromtimestamp(time.time(), dt.timezone.utc).date()
            found = []
            for layer in [AHI_IR] + ([AHI_RED] if self.band == COLOR else []):
                text = await self._text(f"{GIBS}/wmts/epsg3857/best/1.0.0/{layer}/default/GoogleMapsCompatible_Level"
                                        f"{6 if layer == AHI_IR else 7}/all/{day - dt.timedelta(days=3)}--{day}T23:59:59Z.xml")
                got = times_gibs(text)
                found = [f for f in found if f in set(got)] if found else got
        if not found:
            raise SourceDown(f"no pictures listed for {p.key}")
        self.frames = found

    async def poll(self) -> list[Frame]:
        """Pictures published since the last call."""
        last, p, now = self.frames[-1], self.place, time.time()
        if now < last.t + p.step + self.lag or now - self.tried < (12 if p.step == 60 else 30):
            return []
        self.tried = now
        if last.name and now < last.t + 6 * p.step + 300:
            for name in next_names(self.frames, p.step):
                try:
                    r = await self.http.head(self.base + name)
                except httpx.HTTPError as exc:
                    raise SourceDown(str(exc)) from exc
                if r.status_code == 200:
                    f = Frame(stamp(name.split("_")[0]), name, last.centre)
                    self.frames = self.frames[1:] + [f]
                    self.tried, self.lag = 0, max(30.0, min(3600.0, now - f.t - 60))   # a minute sooner next time
                    return [f]
            if now < last.t + 3 * p.step + 120:
                return []
        quiet = now - last.t
        await self.refresh(self.LIST_AGE if quiet < 3600 else 1200)         # a stopped sector is asked less often
        return [f for f in self.frames if f.t > last.t]


def times_eum(xml: str, layer: str) -> list[Frame]:
    """The last three days of picture times from a WMS capabilities document ('first/last/PT10M')."""
    m = re.search(r'<Dimension[^>]*name="time"[^>]*>([^<]*)<', xml)
    ends = re.findall(r"/(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d)[.\dZ]*/PT10M", m[1]) if m else []
    if not ends:
        return []
    last = int(dt.datetime.fromisoformat(ends[-1] + "+00:00").timestamp()) // 600 * 600
    return [Frame(t) for t in range(last - 3 * 86400, last + 1, 600)]


def times_gibs(xml: str) -> list[Frame]:
    """Picture times from a WMTS DescribeDomains answer: a list of 'first/last/PT10M' and single times."""
    m = re.search(r"<Domain>([^<]*)</Domain>", xml)
    out = set()
    for part in (m[1].split(",") if m else []):
        t = [int(dt.datetime.fromisoformat(x.replace("Z", "+00:00")).timestamp()) for x in part.split("/")[:2] if "T" in x]
        if t:
            out.update(range(t[0], t[-1] + 1, 600))
    return [Frame(t) for t in sorted(out)]


# ---- preparing a picture -----------------------------------------------------------------------------------------------------
@dataclass
class Kit:
    """What every picture of one view needs: NOAA's lines to take off, and our own to put on."""
    mask: np.ndarray | None = None
    lines: bytes = b""
    miles: int = 0


def pack_lines(strength: np.ndarray) -> bytes:
    """Map lines as the firmware takes them: where each row starts, then x | strength << 9. The faintest go first when
    there are too many for a slot."""
    room, a = (SLOT - 962) // 2, strength.copy()
    for weak in range(1, 15):
        if np.count_nonzero(a) <= room:
            break
        a[a <= weak] = 0
    ys, xs = np.nonzero(a)
    starts = np.r_[0, np.cumsum(np.bincount(ys, minlength=480))].astype("<u2")
    return starts.tobytes() + (xs | a[ys, xs].astype(int) << 9).astype("<u2").tobytes()


def _steps(g: np.ndarray, stops: list[tuple[int, int]]) -> np.ndarray:
    at = [s[0] for s in stops]
    return np.stack([np.interp(g, at, [s[1] >> k & 255 for s in stops]) for k in (16, 8, 0)], -1)


# Infrared comes in two codings. NOAA's and NASA's goes from black (hot) through grey to light grey at about -30 C, then
# cyan, dark blue, green, yellow, red and black as it gets colder; EUMETSAT's is grey all the way. Both are turned back
# into degrees first, then get one palette here: the sea dark blue, high cloud white, the coldest storm tops in color.
# The degrees are only as good as reading colors allows, so no numbers are shown.
NOAA_COLDS = [(-31, 0x00FFFF), (-52, 0x000068), (-60, 0x00FF00), (-67, 0xFFFF00), (-75, 0xFF0000), (-82, 0x000000)]
PALETTE = [(-90, 0xFFF3C0), (-82, 0xFFB64A), (-75, 0xFF6A6A), (-68, 0xC656D6), (-61, 0x6A5CE6), (-55, 0x3FA4EA),
           (-49, 0xA4E4F4), (-42, 0xF6F9FC), (-31, 0xC6D3E3), (-18, 0x7C95B8), (-5, 0x35537F), (8, 0x142A4B),
           (20, 0x0A1730), (35, 0x03060F)]


@functools.cache
def _cold_table() -> np.ndarray:
    """Degrees for each of NOAA's cold colors, 32 steps a channel: the nearest point on the way through NOAA_COLDS."""
    t = np.arange(-82, -31 + 0.1, 0.25)
    way = _steps(-t, [(-d, c) for d, c in NOAA_COLDS]).astype(np.float32)
    at = (np.stack(np.meshgrid(*[np.arange(32)] * 3, indexing="ij"), -1).reshape(-1, 3) * 8 + 4).astype(np.float32)
    best = np.concatenate([((part[:, None] - way) ** 2).sum(-1).argmin(1) for part in np.split(at, 32)])
    return t[best].reshape(32, 32, 32).astype(np.float32)


def degrees(a: np.ndarray, kind: str) -> np.ndarray:
    """The temperature (C, roughly) behind an infrared picture."""
    f = a.astype(np.float32)
    grey = f.mean(-1)
    if kind == "eum":
        return 35 - 0.45 * grey
    warm = 50 - 0.4 * np.minimum(grey, 203)
    q = a >> 3
    cold = _cold_table()[q[..., 0], q[..., 1], q[..., 2]]
    spread = f.max(-1) - f.min(-1)
    out = np.where(spread > 48, cold, warm)
    # nearly black beside red is colder still, not hot ground
    red = ndimage.binary_dilation((f[..., 0] > 110) & (f[..., 1] < 70) & (f[..., 2] < 70), iterations=4)
    return ndimage.median_filter(np.where(red & (spread <= 48) & (grey < 90), -82, out), 3)


def paint_infrared(t: np.ndarray) -> np.ndarray:
    return np.clip(_steps(t, PALETTE) + 0.5, 0, 255).astype(np.uint8)


def resize(t: np.ndarray, box: tuple | None = None) -> np.ndarray:
    """A plane of numbers, to the screen's size."""
    return np.asarray(Image.fromarray(t.astype(np.float32)).resize((480, 480), Image.LANCZOS, box=box))


def sun_up(t: int, lat: np.ndarray, lon: np.ndarray) -> np.ndarray:
    """Sine of the sun's height (good to about a degree)."""
    d = t / 86400 - 10957.5
    g = math.radians((357.529 + 0.98560028 * d) % 360)
    q = (280.459 + 0.98564736 * d) % 360
    ecl = math.radians(q + 1.915 * math.sin(g) + 0.020 * math.sin(2 * g))
    eps = math.radians(23.439)
    dec = math.asin(math.sin(eps) * math.sin(ecl))
    ra = math.atan2(math.cos(eps) * math.sin(ecl), math.cos(ecl))
    ha = math.radians((280.46061837 + 360.98564736629 * d) % 360) + np.radians(lon) - ra
    la = np.radians(lat)
    return np.sin(la) * math.sin(dec) + np.cos(la) * math.cos(dec) * np.cos(ha)


def day_and_night(red: np.ndarray, temp: np.ndarray, t: int, box: tuple) -> np.ndarray:
    """Himawari in the manner of NOAA's GeoColor: the red-light picture where the sun is up, infrared where it isn't."""
    n = red.shape[0]
    lon = (box[0] + (np.arange(n) + 0.5) / n * box[2]) / sm.RE
    lat = 2 * np.arctan(np.exp((box[1] + box[2] - (np.arange(n) + 0.5) / n * box[2]) / sm.RE)) - math.pi / 2
    up = sun_up(t, np.degrees(lat)[:, None], np.degrees(lon)[None, :])
    day = np.clip((up - 0.03) / 0.22, 0, 1)[..., None]
    r = red.astype(np.float32).mean(-1) / 255
    r = np.clip(r / np.clip(up + 0.25, 0.45, 1), 0, 1) ** 0.8
    lit = _steps(r * 255, [(0, 0x04101C), (30, 0x0A2A40), (80, 0x4A6273), (150, 0xB2BCC4), (230, 0xFAFAF8)])
    dark = _steps(-temp, [(-16, 0x05070F), (-2, 0x1A2438), (14, 0x5F7290), (30, 0xB4BBC6), (55, 0xE4E6EA)])
    return (lit * day + dark * (1 - day)).astype(np.uint8)


def prepare(place: Place, band: int, t: int, raws: list[bytes], mask: np.ndarray | None) -> np.ndarray:
    """The source's picture(s) as the 480 x 480 picture for the screen."""
    pics = [np.asarray(Image.open(io.BytesIO(r)).convert("RGB")) for r in raws]
    if min(int(a.max()) for a in pics) < 40:      # listed, but not filled in yet
        raise ValueError("empty picture")
    a = pics[0]
    if place.kind == "gibs" and band == COLOR:
        return day_and_night(np.asarray(Image.fromarray(pics[1]).resize((480, 480), Image.LANCZOS)),
                             resize(degrees(a, "gibs")), t, place.box)
    if place.kind in ("eum", "gibs"):
        return paint_infrared(resize(degrees(a, place.kind))) if band == INFRARED else \
            np.asarray(Image.fromarray(a).resize((480, 480), Image.LANCZOS))
    want = tuple(int(v) for v in place.size.split("x"))
    if (a.shape[1], a.shape[0]) != want:
        raise ValueError(f"picture is {a.shape[1]} x {a.shape[0]}, not {place.size}")
    if mask is not None:
        a = sm.take_off(a, mask)
    x, y, side = place.box
    if place.kind != "disk":
        box = (x, y, x + side, y + side)
        return paint_infrared(resize(degrees(a, "noaa"), box)) if band == INFRARED else \
            np.asarray(Image.fromarray(a).resize((480, 480), Image.LANCZOS, box=box))
    n = a.shape[0]                                # only the Earth, on black, with a little room round it
    if band == INFRARED:
        a = paint_infrared(degrees(a, "noaa"))
    yy, xx = np.mgrid[0:n, 0:n] + 0.5 - n / 2
    a = a * np.clip(n / 2 - 1 - np.hypot(xx, yy), 0, 1)[..., None]
    a[int(n * 0.974):] = 0                        # the caption
    page = Image.new("RGB", (side, side))
    page.paste(Image.fromarray(a.astype(np.uint8)), (-x, -y))
    return np.asarray(page.resize((480, 480), Image.LANCZOS))


def _ramp(start: float, end: float, low: float) -> np.ndarray:
    """1 for each row up to `start`, falling smoothly to `low` at `end`; as in stormsat.h."""
    t = np.clip((np.arange(480) - start) / (end - start), 0, 1)
    return 1 - (1 - low) * t * t * (3 - 2 * t)


# The picture is darker behind the lettering at the top and the bottom. Done here because it is the same for every
# picture, and multiplying every pixel would cost the board a picture or two a second.
BANDS = (_ramp(96, 8, 0.42) * _ramp(372, 470, 0.34))[:, None, None]


def encode(a: np.ndarray) -> bytes:
    """Two JPEGs, as good as fits in a slot: their lengths (16 bits each), top half, bottom half."""
    halves = [Image.fromarray(a[:240]), Image.fromarray(a[240:])]

    def at(q):
        out = []
        for h in halves:
            b = io.BytesIO()
            h.save(b, "JPEG", quality=q, subsampling=2, optimize=True)
            out.append(b.getvalue())
        return out
    lo, hi, best = 20, 88, None
    while lo <= hi:
        q = (lo + hi + 1) // 2
        two = at(q)
        if 4 + len(two[0]) + len(two[1]) <= SLOT:
            best, lo = two, q + 1
        else:
            hi = q - 1
    if best is None:
        raise ValueError("picture does not fit")
    return struct.pack("<HH", len(best[0]), len(best[1])) + best[0] + best[1]


# ---- the workshop: fetches, prepares, remembers -----------------------------------------------------------------------------------
class Shop:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.nets = {"noaa": asyncio.Semaphore(4), "other": asyncio.Semaphore(3)}
        self.hands = asyncio.Semaphore(2)        # pictures being prepared at once
        self.kits: dict[tuple, Kit] = {}

    def folder(self, place: Place, band: int, centre: str) -> Path:
        d = sm.CACHE / f"{place.key}-{'ci'[band]}{'-' + centre if centre else ''}-v{VERSION}"
        d.mkdir(parents=True, exist_ok=True)
        return d

    def urls(self, place: Place, band: int, f: Frame) -> list[str]:
        if f.name:
            return [f"{STAR}/GOES{place.sat}/ABI/{place.path}/{BAND_DIR[band]}/{f.name}"]
        x, y, side = place.box
        when = dt.datetime.fromtimestamp(f.t, dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
        ask = (f"service=WMS&version=1.3.0&request=GetMap&styles=&crs=EPSG:3857&width=720&height=720"
               f"&bbox={x},{y},{x + side},{y + side}&time={when}")
        if place.kind == "eum":
            return [f"{EUM}/wms?{ask}&format=image/jpeg&layers=mtg_fd:{EUM_LAYER[band]}"]
        g = f"{GIBS}/wms/epsg3857/best/wms.cgi?{ask}"
        return [f"{g}&format=image/png&layers={AHI_IR}"] + ([f"{g}&format=image/jpeg&layers={AHI_RED}"] if band == COLOR else [])

    async def raw(self, url: str) -> bytes:
        async with self.nets["noaa" if url.startswith(STAR) else "other"]:
            for attempt in range(2):
                try:
                    r = await self.http.get(url)
                    r.raise_for_status()
                    if not r.headers.get("content-type", "").startswith("image/"):
                        raise httpx.HTTPError("not a picture")
                    return r.content
                except httpx.HTTPError as exc:
                    if attempt:
                        raise SourceDown(f"{type(exc).__name__} {url}") from exc
                    await asyncio.sleep(1.5)
        raise AssertionError

    async def kit(self, place: Place, band: int, frames: list[Frame]) -> Kit:
        """Made from the pictures themselves the first time a view is shown, then kept."""
        centre = frames[-1].centre
        key = (place.key, band, centre)
        if key in self.kits:
            return self.kits[key]
        f = self.folder(place, band, centre) / "kit.npz"
        if f.exists():
            z = np.load(f)
            k = Kit(z["mask"] if z["mask"].size else None, z["lines"].tobytes(), int(z["miles"]))
        else:
            pics: list[np.ndarray] = []
            if place.kind in ("live", "sector") or (place.kind == "disk" and band == INFRARED):
                # spread over hours or days, so that the clouds differ and only the lines stay
                picks = frames[::-1][::max(1, min(len(frames), 3 * 86400 // place.step) // 12)][:12]
                jobs = [asyncio.create_task(self.raw(self.urls(place, band, p)[0])) for p in picks]
                # old pictures can take NOAA's server half a minute; eight are enough to start with
                _, late = await asyncio.wait(jobs, timeout=8)
                while late and len(jobs) - len(late) < 8:
                    _, late = await asyncio.wait(late, return_when=asyncio.FIRST_COMPLETED)
                for j in late:
                    j.cancel()
                got = await asyncio.gather(*jobs, return_exceptions=True)
                raws = [g for g in got if isinstance(g, bytes)]
                if not raws:
                    raise SourceDown("no pictures")
                async with self.hands:
                    pics = await asyncio.to_thread(lambda: [np.asarray(Image.open(io.BytesIO(r)).convert("RGB")) for r in raws])
            async with self.hands:
                k = await asyncio.to_thread(make_kit, place, band, centre, pics)
            np.savez_compressed(f, mask=k.mask if k.mask is not None else np.zeros(0, bool), lines=np.frombuffer(k.lines, np.uint8),
                                miles=k.miles)
        self.kits[key] = k
        return k

    async def picture(self, place: Place, band: int, f: Frame, kit: Kit) -> bytes:
        p = self.folder(place, band, f.centre) / f"{f.t}.bin"
        if p.exists():
            return p.read_bytes()
        raws = [await self.raw(u) for u in self.urls(place, band, f)]
        async with self.hands:
            data = await asyncio.to_thread(lambda: encode((prepare(place, band, f.t, raws, kit.mask) * BANDS + 0.5).astype(np.uint8)))
        p.write_bytes(data)
        return data


def make_kit(place: Place, band: int, centre: str, pics: list[np.ndarray]) -> Kit:
    x, y, side = place.box
    if place.kind in ("eum", "gibs"):
        proj = sm.Mercator(x, y, x + side, y + side, 480)
        mid = 2 * math.atan(math.exp((y + side / 2) / sm.RE)) - math.pi / 2
        return Kit(None, pack_lines(sm.overlay(proj, (0, 0, 480))), round(side * math.cos(mid) / 1609.34 / 50) * 50)
    if place.kind == "disk":
        n = int(place.size.split("x")[0])
        edge = 0.151872                   # the full disk is 5424 x 56 microradians across
        proj = sm.Fixed(SAT_LON[place.sat], -edge, edge, 2 * edge / n)
        return Kit(sm.still_lines(pics, True) if pics else None, pack_lines(sm.overlay(proj, place.box, disk=True)))
    mask = sm.still_lines(pics, band == INFRARED)
    at = parse_centre(centre)
    if place.kind == "live":              # its lines include a grid, labels and roads: ours go on instead
        lines, miles = b"", 0
        if at:
            proj, fit = sm.locate(mask, SAT_LON[place.sat], *at, sm.KM, True)
            log.info("%s %s: lines fit %.1f", place.key, centre, fit)
            if fit > 8:
                lines = pack_lines(sm.overlay(proj, place.box))
                ends = proj.back(x, y + side / 2), proj.back(x + side, y + side / 2)
                if all(ends):
                    miles = round(sm.distance(*ends[0], *ends[1]) / 10) * 10
        return Kit(mask, lines, miles)
    im = Image.fromarray(mask.astype(np.uint8) * 255).resize((480, 480), Image.BOX, box=(x, y, x + side, y + side))
    return Kit(mask, pack_lines(np.clip(np.asarray(im).astype(int) * 15 // 200, 0, 15).astype(np.uint8)), place.miles)


# ---- words --------------------------------------------------------------------------------------------------------------------
def local(t: float) -> dt.datetime:
    return dt.datetime.fromtimestamp(t).astimezone()


def day_text(t: float) -> str:
    d = local(t)
    return f"{d:%b} {d.day}".upper()


def every_text(step: int) -> str:
    return "EVERY MINUTE" if step == 60 else f"EVERY {step // 60} MIN"


def sat_text(p: Place) -> str:
    return {"eum": "EUMETSAT METEOSAT-12", "gibs": "HIMAWARI-9"}.get(p.kind, f"GOES-{p.sat}")


def stopped(p: Place, newest: int, now: float) -> bool:
    return now - newest > (1800 if p.kind == "live" else 3 * 3600)


def facts(p: Place, kit: Kit, frames: list[Frame], moved: bool) -> list[str]:
    """moved: the list goes back to before the sector was pointed here, so its first picture says since when."""
    who = {"eum": "EUMETSAT METEOSAT-12, CC BY 4.0", "gibs": "HIMAWARI-9, JMA AND NASA GIBS"}.get(p.kind, f"NOAA GOES-{p.sat}")
    out = [f"{who}, 22,236 MILES UP" if p.kind not in ("eum", "gibs") else who]
    if kit.miles:
        out.append(f"{kit.miles:,} MILES ACROSS")
    if p.kind == "live" and moved:
        out.append(f"NOAA SECTOR {p.path[-1]}, HERE SINCE {day_text(frames[0].t)}")
    out.append("A PICTURE " + every_text(p.step))
    return [screen_text(s, 44) for s in out]


# ---- messages -----------------------------------------------------------------------------------------------------------------
def pieces(loop: int, kind: str, t: int, data: bytes) -> list[str]:
    text = pack6(data)
    return [f"D\t{loop}\t{kind}\t{t}\t{off // 4 * 3}\t{len(data)}\n" + text[off:off + CHUNK] for off in range(0, len(text), CHUNK)]


def status_message(loop: int, state: int, text: str = "") -> str:
    now = time.time()
    return f"S\t{loop}\t{state}\t{text}\t{int(now)}\t{int(local(now).utcoffset().total_seconds())}"


def loop_message(loop: int, want: tuple[int, int, int], p: Place, name: str, step: int, count: int, state: int, lines: list[str]) -> str:
    sub = sat_text(p) + (f", SECTOR {p.path[-1]}" if p.kind == "live" else "")
    return "\t".join(["L", str(loop), *map(str, want), str(step), str(count), name, sub, str(state), "", "|".join(lines)])


@dataclass
class Row:
    """A place as the menu lists it."""
    name: str
    sub: str
    stopped: bool = False


def places_message(rows: list[Row]) -> str:
    return "P\n" + "\n".join(f"{int(p.kind == 'live')}\t{r.name}\t{r.sub}\t{int(r.stopped)}" for p, r in zip(PLACES, rows))


# ---- the relay -----------------------------------------------------------------------------------------------------------------
@dataclass
class Report:
    """The screen's View report: what it wants and what it has."""
    want: tuple[int, int, int] | None = None
    boot: int = 0
    slots: int = 0
    loop: int = 0
    held: int = 0
    received: int = 0
    event: asyncio.Event = field(default_factory=asyncio.Event)

    def take(self, text: str):
        v = {w[0]: int(w[1:]) for w in text.split() if w[1:].isdigit()}
        if not {"v", "b", "n", "k", "c", "l", "g", "a"} <= v.keys():
            return
        self.want = (v["v"] if v["v"] < len(PLACES) else 0, v["b"] & 1, v["n"] & 1)
        self.boot, self.slots, self.loop, self.held, self.received = v["k"], v["c"], v["l"], v["g"], v["a"]
        self.event.set()


class Stale(Exception):
    """The loop on the screen has to be sent again (the sector moved, the screen restarted or lost some)."""


class Relay:
    AHEAD = 3                # pictures on their way to the screen at once

    def __init__(self, screen, http: httpx.AsyncClient):
        self.screen, self.http = screen, http
        self.report = Report()
        self.shop = Shop(http)
        self.feeds: dict[tuple[str, int], Feed] = {}
        self.rows = [Row(p.name or f"GOES-{p.sat} SECTOR {p.path[-1]}", every_text(p.step)) for p in PLACES]
        self.rows_sent: list[Row] | None = None
        self.loop = random.randrange(1, 10 ** 6)
        self.count = COUNT
        self.base = self.sent = 0                 # the screen's count of pictures when counting began, and ours since

    def feed(self, p: Place, band: int) -> Feed:
        return self.feeds.setdefault((p.key, band), Feed(p, band, self.http))

    async def send(self, text: str):
        if not await self.screen.send(text):
            raise ConnectionError("screen not connected")

    def name(self, p: Place, f: Frame) -> str:
        if p.kind != "live":
            return p.name
        at = parse_centre(f.centre)
        return region(*at) if at else f"GOES-{p.sat} SECTOR {p.path[-1]}"

    async def set_row(self, p: Place, newest: Frame):
        off = stopped(p, newest.t, time.time())
        row = Row(self.name(p, newest), f"STOPPED {day_text(newest.t)}" if off else every_text(p.step), off)
        self.rows[PLACES.index(p)] = row
        await self.send_rows()

    async def send_rows(self):
        if self.rows != self.rows_sent:
            await self.send(places_message(self.rows))
            self.rows_sent = list(self.rows)

    async def watch_sectors(self):
        """Where NOAA's four live sectors are and whether they still run, for the menu: every half hour."""
        while True:
            for p in PLACES:
                if p.kind != "live":
                    continue
                f = self.feed(p, COLOR)
                try:
                    if not (f.frames and time.time() - f.frames[-1].t < 600):
                        await f.refresh(1500)
                    run = newest_run(f.frames)
                    if self.screen.connected.is_set():
                        await self.set_row(p, run[-1])
                except (SourceDown, ConnectionError) as exc:
                    log.info("sector %s: %s", p.key, exc)
            await asyncio.sleep(1800)

    async def give(self, loop: int, f: Frame, data: bytes):
        """Sends a picture once the screen has taken all but the last few."""
        end = time.time() + 6
        while self.sent - (self.report.received - self.base) >= self.AHEAD:
            self.report.event.clear()
            try:
                await asyncio.wait_for(self.report.event.wait(), max(0.05, end - time.time()))
            except asyncio.TimeoutError:          # one got lost: count from here
                self.base, self.sent = self.report.received, 0
                break
        for m in pieces(loop, "f", f.t, data):
            await self.send(m)
        self.sent += 1

    async def play(self, want: tuple[int, int, int]):
        """Sends one loop and keeps it up to date until cancelled."""
        t0, boot = time.time(), self.report.boot
        p, band = PLACES[want[0]], want[1]
        every = 1 if not want[2] else 3 if p.kind == "live" else 2
        feed, count = self.feed(p, band), min(self.count, self.report.slots - 1)
        await feed.refresh()
        run = newest_run(feed.frames) if p.kind == "live" else feed.frames
        todo = plan(run, p.step, every, count)
        kit = await self.shop.kit(p, band, run)
        self.loop += 1
        loop, newest = self.loop, run[-1]
        state = int(stopped(p, newest.t, time.time()))
        await self.set_row(p, newest)
        await self.send(loop_message(loop, want, p, self.name(p, newest), p.step * every, len(todo) if state else count, state,
                                     facts(p, kit, run, run[0] != feed.frames[0])))
        await self.send(status_message(loop, state))
        for m in pieces(loop, "m", 0, kit.lines) if len(kit.lines) >= 962 else []:
            await self.send(m)
        self.base, self.sent = self.report.received, 0
        sent, size, tasks = 0, 0, []
        later: dict[Frame, int] = {}              # pictures listed but not there yet, and how often they were tried
        try:
            for i, f in enumerate(todo):
                while len(tasks) <= i + 8 and len(tasks) < len(todo):
                    tasks.append(asyncio.create_task(self.shop.picture(p, band, todo[len(tasks)], kit)))
                try:
                    data = await tasks[i]
                except (SourceDown, ValueError, OSError) as exc:
                    log.info("skipped %s: %s", f.name or f.t, exc)
                    if len(later) < 20:
                        later[f] = 1
                    continue
                await self.give(loop, f, data)
                sent, size = sent + 1, size + len(data)
                if sent == 1:
                    log.info("%s: first picture after %.1f s", self.rows[want[0]].name, time.time() - t0)
        finally:
            for t in tasks:
                t.cancel()
        if not sent:
            raise SourceDown("no picture could be fetched")
        log.info("%s: %d pictures, %.1f MB, in %.0f s", self.rows[want[0]].name, sent, size / 1e6, time.time() - t0)
        told, down, settle, again = time.time(), False, time.time(), time.time() + 300
        while True:
            await asyncio.sleep(3)
            now = time.time()
            if not self.screen.connected.is_set():        # the screen keeps its loop; go on from here when it is back
                settle = now
                continue
            if self.report.boot != boot or (now - settle > 20 and self.report.loop == loop and self.report.held < min(sent, count) - 2):
                raise Stale
            try:
                fresh, down = await feed.poll(), False
            except SourceDown as exc:
                if not down:
                    log.info("source: %s", exc)
                fresh, down = [], True
            if later and now > again:
                f = min(later, key=later.get)
                again, fresh = now + 120, [*fresh, f]
            for f in fresh:
                if p.kind == "live" and f.centre != newest.centre:
                    if newest_run(feed.frames)[-1].centre != newest.centre:
                        raise Stale
                    continue
                newest = max(newest, f, key=lambda g: g.t)
                if round(f.t / p.step) % every:
                    continue
                try:
                    await self.give(loop, f, await self.shop.picture(p, band, f, kit))
                    sent, settle = sent + 1, time.time()
                    later.pop(f, None)
                except (SourceDown, ValueError, OSError) as exc:
                    log.info("skipped %s: %s", f.name or f.t, exc)
                    later[f] = later.get(f, 0) + 1
                    if later[f] > 6:
                        del later[f]
            off = int(stopped(p, newest.t, now))
            if fresh or off != state or now - told > 60:
                told, state = now, off
                try:
                    # a source that fails for a minute is no news; the age on the screen shows it
                    await self.send(status_message(loop, 2 if down and now - newest.t > 3 * p.step + 600 else state))
                    await self.set_row(p, newest)
                except ConnectionError:
                    told = 0

    async def run(self):
        job: asyncio.Task | None = None
        key = failed = None
        watch = asyncio.create_task(self.watch_sectors())
        tidy_at, retry_at = 0.0, 0.0
        try:
            while True:
                if time.time() > tidy_at:
                    tidy_at = time.time() + 6 * 3600
                    await asyncio.to_thread(tidy)
                want = self.report.want
                now_key = (want, self.report.boot) if want else None
                if job and job.done():
                    exc = job.exception() if not job.cancelled() else None
                    job, wait = None, 0
                    if isinstance(exc, SourceDown):
                        log.info("source: %s", exc)
                        wait = 30
                        await self.screen.send(status_message(0, 2, "NO SOURCE"))
                    elif isinstance(exc, Stale):
                        log.info("sending the loop again")
                    elif isinstance(exc, ConnectionError):
                        wait = 2
                    elif exc:
                        log.error("loop failed", exc_info=exc)
                        wait = 30
                    failed, key, retry_at = key, None, time.time() + wait
                if now_key != key and self.screen.connected.is_set() and (now_key != failed or time.time() >= retry_at):
                    if job:
                        job.cancel()
                        await asyncio.gather(job, return_exceptions=True)
                    key = now_key
                    await self.screen.send(status_message(0, 0))
                    self.rows_sent = None                 # the list goes along with every new loop
                    job = asyncio.create_task(self.play(want))
                    job.add_done_callback(lambda _: self.report.event.set())
                self.report.event.clear()
                if job and job.done():
                    continue
                try:
                    await asyncio.wait_for(self.report.event.wait(), 1)
                except asyncio.TimeoutError:
                    pass
        finally:
            watch.cancel()
            if job:
                job.cancel()


def tidy():
    """Forgets pictures older than KEEP_DAYS (a stopped sector's stay while they are being shown)."""
    old = time.time() - KEEP_DAYS * 86400
    for d in sm.CACHE.glob("*-v*"):
        if not d.is_dir():
            continue
        if not d.name.endswith(f"-v{VERSION}"):
            shutil.rmtree(d, ignore_errors=True)
            continue
        for p in d.glob("*.bin"):
            try:
                if p.stat().st_mtime < old:
                    p.unlink()
            except OSError:
                pass


def client() -> httpx.AsyncClient:
    return httpx.AsyncClient(headers={"User-Agent": UA}, timeout=httpx.Timeout(60, connect=15), follow_redirects=True)


async def serve(args):
    async with client() as http:
        relay = Relay(None, http)
        relay.screen = PicScreen(args.host, "stormsat", relay.report.take)
        await relay.screen.start()
        await relay.run()


# ---- for the preview, and the lettering --------------------------------------------------------------------------------------------
async def dump(args):
    """Writes what would be sent for one loop to a folder, a file per message."""
    out = Path(args.dump)
    out.mkdir(parents=True, exist_ok=True)
    p = next(q for q in PLACES if q.key == args.place)
    want = (PLACES.index(p), int(args.infrared), int(args.long))
    async with client() as http:
        r = Relay(None, http)
        r.report.slots = COUNT + 1
        msgs: list[str] = []

        class Paper:
            connected, connects = asyncio.Event(), 1

            async def send(self, text):
                msgs.append(text)
                r.report.received = r.sent
                return True
        r.screen = Paper()
        for q in PLACES[:4]:
            f = r.feed(q, COLOR)
            await f.refresh()
            await r.set_row(q, newest_run(f.frames)[-1])
        r.count = args.count
        job = asyncio.create_task(r.play(want))
        n, still = 0, 0
        while not job.done() and still < 30:      # until nothing has come for 15 seconds: some may not be there yet
            await asyncio.sleep(0.5)
            pictures = sum(m.startswith("D") and "\tf\t" in m[:20] for m in msgs)
            n, still = pictures, still + 1 if pictures == n and n else 0
        if job.done() and job.exception():
            raise job.exception()
        job.cancel()
    for i, m in enumerate(msgs):
        (out / f"{i:04d}.txt").write_text(m, encoding="utf-8", newline="\n")
    print(len(msgs), "messages,", sum(map(len, msgs)) // 1024, "KB")


FONT_CHARS = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:+-/%'"
FONTS = [("BIG", 34, 700), ("MID", 25, 700), ("SMALL", 17, 600), ("TINY", 13, 600)]


def make_font():
    """firmware/stormsat_font.h: the lettering (Inter, as ESPHome caches it for the other firmwares)."""
    from PIL import ImageDraw, ImageFont

    def rows(values, per):
        return "\n".join("  " + ",".join(str(v) for v in values[i:i + per]) + "," for i in range(0, len(values), per))
    out = ["// Made by: python -m sensecap.stormsat --make-font",
           "// The Inter typeface (SIL Open Font License 1.1), 4 bits a pixel, a row starting on a new byte.",
           "#pragma once", "#include <cstdint>", "namespace stormsat {",
           "struct Glyph {\n  uint16_t at;\n  uint8_t w, h;\n  int8_t x, y;\n  uint8_t step;\n};",
           f'static const char SS_CHARS[] = "{FONT_CHARS}";']
    for name, size, weight in FONTS:
        font = ImageFont.truetype(str(FIRMWARE / f".esphome/font/Inter@{weight}@False@v1.ttf"), size)
        glyphs, data = [], []
        for ch in FONT_CHARS:
            x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")
            w, h = (max(0, x1 - x0), max(0, y1 - y0)) if ch != " " else (0, 0)
            im = Image.new("L", (w + 1, h or 1))
            ImageDraw.Draw(im).text((-x0, -y0), ch, fill=255, font=font, anchor="ls")
            a = (np.asarray(im)[:h, :w].astype(int) * 15 + 127) // 255
            step = round(font.getlength("0" if ch.isdigit() else ch))  # figures of one width don't jiggle
            x0 += round((step - font.getlength(ch)) / 2)
            glyphs.append(f"{{{len(data)},{w},{h},{x0 if w else 0},{y0 if w else 0},{step}}}")
            for r in a:
                r = list(r) + [0] * (w % 2)
                data += [int(r[i]) << 4 | int(r[i + 1]) for i in range(0, len(r), 2)]
        out.append(f"static const uint8_t SS_BITS_{name}[] = {{\n{rows(data, 32)}\n}};")
        out.append(f"static const Glyph SS_FONT_{name}[] = {{\n{rows(glyphs, 6)}\n}};")
    out.append("}  // namespace stormsat")
    (FIRMWARE / "stormsat_font.h").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-stormsat.local")
    ap.add_argument("--dump", help="write one loop's messages to this folder instead of sending them")
    ap.add_argument("--place", default="e1", choices=[p.key for p in PLACES])
    ap.add_argument("--infrared", action="store_true")
    ap.add_argument("--long", action="store_true")
    ap.add_argument("--count", type=int, default=COUNT)
    ap.add_argument("--make-font", action="store_true")
    args = ap.parse_args()
    if args.make_font:
        return make_font()
    setup_logging("stormsat", console=True)
    try:
        asyncio.run(dump(args) if args.dump else serve(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
