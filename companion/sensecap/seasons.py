"""Feeds the Seasons firmware (seasons.yaml): research cameras of the PhenoCam Network, each playing its past year as
a timelapse of one midday picture per week, oldest first.

  Site lists     phenocam.nau.edu/api/cameras/ (position, elevation, vegetation, UTC offset, description and the
                 site's own acknowledgment) and /api/roilists/ (each camera's greenness files), both kept a week.
  Greenness      /data/archive/<site>/ROI/<site>_<veg>_<n>_1day.csv: one row per day with that day's midday picture
                 (the file name), the mean colour of the camera's region of interest at midday and gcc_90, the
                 green share of that region. Only the last 115 KB is asked for (an HTTP range, a little over 400
                 days), at most every three days.
  Pictures       /data/archive/<site>/<YYYY>/<MM>/<file>.jpg. A file never changes, so each is downloaded once and
                 kept on disk for good (the Fetcher cache), and so are the prepared frames made from it.

The year: 52 target days a week apart, ending on the last Sunday the greenness file has. For each one the PC looks
at the midday pictures within three days (six when none of those is any good). The first choice is the one whose
region brightness is closest to the site's usual brightness for that time of year; it is downloaded and measured:
brightness, clipped highlights, colour (an infrared or grey frame has almost none), contrast, sharpness and haze.
Each is compared with the site's own median over the year, so a foggy, rain-spotted, snow-blinded or dark frame
is swapped for the best neighbour when one is better. Weeks with nothing usable are left out.

Steady framing: every chosen frame is compared with the median edge map of the year by phase correlation. Small
shifts (a bumped camera) are cancelled by moving the crop. A site whose camera clearly moved for part of the year,
or which has fewer than 40 usable weeks, is left out until a later rebuild finds a steady year.

Frames go to the screen as JPEGs (about 30 to 40 KB each; the screen decodes them with the ESP32-S3's ROM JPEG
decoder), so a whole year fits in its memory. The PC sends the site on screen first, from the frame being shown
onwards, then the site that comes next. Each frame carries its date, the greenness at that time (for the curve on
the strip) and the season in words.

Being gentle with phenocam.nau.edu: one request at a time with a short gap after each (longer for sites nobody is
looking at), and a growing pause after errors. The site on screen and the next ones are built first; the rest are
filled in afterwards in the background. Each site's picks are kept on disk and the year is rebuilt about every three
days, so a new week appears soon after the greenness file has it; only new weeks need new pictures.

Data use: PhenoCam imagery and data are CC BY 4.0; each card credits the PhenoCam Network and carries the site's
own acknowledgment (www.phenocam.nau.edu/webcam/fairuse_statement/).

Run: uv run python -m sensecap.seasons [--host sensecap-seasons.local] [--once [--save DIR] [--sites a,b]]
"""
from __future__ import annotations

import argparse
import asyncio
import datetime as dt
import hashlib
import io
import json
import math
import re
import time
import zlib
from dataclasses import dataclass
from pathlib import Path

import httpx
import numpy as np
from PIL import Image, ImageFilter

from . import picrelay
from .common import clean, setup_logging
from .openocean import sun_elevation
from .picrelay import CACHE, UA, Fetcher, PicScreen, Shot, card_lines, fit, pack6, screen_text

log = picrelay.log

PC = "https://phenocam.nau.edu"
LIST_AGE = 7 * 86400       # camera and ROI lists
KEEP = 10 ** 9             # an archive picture never changes
CSV_AGE = 3 * 86400        # the greenness file, and how often a year is rebuilt
TAIL = 115000              # bytes of a 1-day greenness file asked for (a little over 400 days)
WEEKS = 52
NEAR, WIDE = 3, 6          # days either side of a target day looked at first, then when nothing there is good
MIN_WEEKS = 36             # fewer usable weeks than this: the site is left out
GAP = 0.6                  # seconds between requests while building the site on screen and the next ones
GAP_IDLE = 2.0             # ... and for the background fill
OVERLAY = 0.09             # the camera's own caption lines across the top of each picture
MAX_CROP = 0.22
JPEG_MAX = 40000           # bytes per frame
CHUNK = 24000              # payload characters per message (as picrelay)
CREDIT = "PHENOCAM NETWORK, CC BY 4.0"
FRAME_VER = "f2"           # part of the prepared-frame cache key

# ---- the sites ---------------------------------------------------------------------------------------------
# group, site name, strip/list name (at most 21 characters, so the strip has room for the curve), place,
# elevation override in metres (None: from the camera list).
SITES = [
    ("ne", "bbc7", "BARTLETT FOREST", "BARTLETT, NEW HAMPSHIRE", None),
    ("ne", "NEON.D01.BART.DP1.00033", "BARTLETT TOWER TOP", "BARTLETT, NEW HAMPSHIRE", None),
    ("ne", "ashburnham", "ASHBURNHAM FOREST", "ASHBURNHAM, MASSACHUSETTS", None),
    ("ne", "harvardfarmnorth", "HARVARD FARM", "PETERSHAM, MASSACHUSETTS", None),
    ("ne", "NEON.D01.HARV.DP1.00033", "HARVARD FOREST TOWER", "PETERSHAM, MASSACHUSETTS", None),
    ("ne", "witnesstree", "THE WITNESS TREE", "HARVARD FOREST, MASS.", None),
    ("ne", "cmarshhighsaltmarsh", "PLUM ISLAND MARSH", "ROWLEY, MASSACHUSETTS", None),
    ("ne", "tidmarshplymouth", "TIDMARSH BOG", "PLYMOUTH, MASSACHUSETTS", None),
    ("ne", "bostonu", "CHARLES RIVER", "BOSTON, MASSACHUSETTS", None),
    ("ne", "thompsonfarmfluxtower", "THOMPSON FARM", "DURHAM, NEW HAMPSHIRE", None),
    ("east", "shenandoah", "PINNACLES OVERLOOK", "SHENANDOAH N.P., VIRGINIA", None),
    ("east", "montmegmsj", "MONT MEGANTIC", "QUEBEC, CANADA", None),
    ("east", "lacclair", "LAC CLAIR", "QUEBEC, CANADA", None),
    ("east", "missouriozarks", "MISSOURI OZARKS", "ASHLAND, MISSOURI", None),
    ("east", "NEON.D05.UNDE.DP1.00033", "UNDERC FOREST", "UPPER PENINSULA, MICHIGAN", None),
    ("east", "coweeta", "COWEETA FOREST", "OTTO, NORTH CAROLINA", None),
    ("west", "glees", "GLACIER LAKES", "SNOWY RANGE, WYOMING", None),
    ("west", "snodgrass5", "SNODGRASS MOUNTAIN", "CRESTED BUTTE, COLORADO", None),
    ("west", "snodgrass1", "SNODGRASS ASPENS", "CRESTED BUTTE, COLORADO", None),
    ("west", "butte", "SUMMIT VALLEY", "BUTTE, MONTANA", None),
    ("grass", "NEON.D06.KONZ.DP1.00033", "KONZA PRAIRIE", "MANHATTAN, KANSAS", None),
    ("grass", "jasperridge", "JASPER RIDGE", "WOODSIDE, CALIFORNIA", None),
    ("grass", "sedgwick1", "SEDGWICK RESERVE", "SANTA YNEZ VALLEY, CALIF.", None),
    ("grass", "coaloilpoint1", "COAL OIL POINT", "SANTA BARBARA, CALIFORNIA", None),
    ("grass", "uiefprairie2", "ILLINOIS PRAIRIE", "URBANA, ILLINOIS", None),
    ("desert", "arsgreatbasinltar098", "REYNOLDS CREEK", "OWYHEE MOUNTAINS, IDAHO", None),
    ("desert", "kendall", "KENDALL GRASSLAND", "WALNUT GULCH, ARIZONA", None),
    ("desert", "mexchurin", "EL CHURI RANCH", "SONORA, MEXICO", None),
    ("tundra", "NEON.D19.HEAL.DP1.00033", "HEALY", "ALASKA RANGE FOOTHILLS", None),
    ("tundra", "NEON.D19.BONA.DP1.00033", "CARIBOU CREEK", "POKER FLAT, ALASKA", None),
    ("tundra", "bnzrichfen", "BONANZA CREEK FEN", "FAIRBANKS, ALASKA", None),
    ("crops", "mead1", "MEAD CORNFIELD", "MEAD, NEBRASKA", None),
    ("crops", "humnokericea", "HUMNOKE RICE FIELD", "HUMNOKE, ARKANSAS", None),
    ("crops", "stevensonoaks001", "OJAI VINEYARD", "OJAI, CALIFORNIA", None),
    ("crops", "hollandrice", "HOLLAND TRACT RICE", "SACRAMENTO DELTA, CALIF.", None),
    ("world", "gscheidegg", "GSCHEIDEGG TREE LINE", "STYRIA, AUSTRIA", None),
    ("world", "it25matschf6", "MATSCH VALLEY FOREST", "SOUTH TYROL, ITALY", None),
    ("world", "pineta", "VALLE DE PINETA", "PYRENEES, SPAIN", None),
    ("world", "rullybgs", "RULLY VINEYARD", "BURGUNDY, FRANCE", None),
    ("world", "siljansfors3", "SILJANSFORS FOREST", "MORA, SWEDEN", None),
    ("world", "laudernz01", "LAUDER", "CENTRAL OTAGO, N.Z.", None),
    ("world", "swisscanopycrane2n", "SWISS CANOPY CRANE", "HOLSTEIN, SWITZERLAND", None),
]

GROUPS = [
    ("ne", "NEW ENGLAND", 0x6FA86A), ("east", "EASTERN FORESTS", 0x4E9A5A),
    ("west", "WESTERN MOUNTAINS", 0x5A8FC8), ("grass", "GRASSLAND & PRAIRIE", 0xC8B45A),
    ("desert", "DESERTS", 0xD6884A), ("tundra", "ALASKA", 0xB4C6D6),
    ("crops", "FARMS & VINEYARDS", 0x8FC04A), ("world", "REST OF THE WORLD", 0xC87AA0),
]

VEG = {"DB": "DECIDUOUS FOREST", "EN": "EVERGREEN CONIFERS", "EB": "EVERGREEN BROADLEAF", "DN": "DECIDUOUS CONIFERS",
       "MX": "MIXED FOREST", "GR": "GRASSLAND", "SH": "SHRUBLAND", "AG": "FARMLAND", "WL": "WETLAND",
       "TN": "TUNDRA", "NV": "BARE GROUND", "RF": "FARMLAND", "UN": "", "XX": ""}


@dataclass
class Site:
    group: str
    id: str
    name: str
    place: str
    elev: int | None
    lat: float = 0.0
    lon: float = 0.0
    utc: float = 0.0
    veg: str = ""
    desc: str = ""
    ack: str = ""
    facing: str = ""


# ---- names and dates ---------------------------------------------------------------------------------------
def file_time(name: str, utc_offset: float) -> int | None:
    """Unix time of 'site_2026_11_28_153144.jpg' (the name is the site's local standard time)."""
    m = re.search(r"_(\d{4})_(\d\d)_(\d\d)_(\d\d)(\d\d)(\d\d)\.jpg$", name or "")
    if not m:
        return None
    y, mo, d, h, mi, s = map(int, m.groups())
    try:
        local = dt.datetime(y, mo, d, h, mi, s, tzinfo=dt.timezone.utc).timestamp()
    except ValueError:
        return None
    return int(local - utc_offset * 3600)


def file_day(name: str) -> dt.date | None:
    m = re.search(r"_(\d{4})_(\d\d)_(\d\d)_\d{6}\.jpg$", name or "")
    try:
        return dt.date(*map(int, m.groups())) if m else None
    except ValueError:
        return None


def archive_url(site: str, name: str) -> str:
    m = re.search(r"_(\d{4})_(\d\d)_\d\d_\d{6}\.jpg$", name)
    return f"{PC}/data/archive/{site}/{m.group(1)}/{m.group(2)}/{name}"


def day_max_sun(lat: float, lon: float, local_day: dt.date, utc_offset: float) -> float:
    """Highest sun of a local standard day, sampled every 20 minutes."""
    t0 = dt.datetime(local_day.year, local_day.month, local_day.day, tzinfo=dt.timezone.utc).timestamp()
    t0 -= utc_offset * 3600
    return max(sun_elevation(lat, lon, t0 + k * 1200) for k in range(72))


def last_sunday(day: dt.date) -> dt.date:
    return day - dt.timedelta(days=(day.weekday() + 1) % 7)


def week_targets(anchor: dt.date, n: int = WEEKS) -> list[dt.date]:
    """n days a week apart ending on anchor, oldest first."""
    return [anchor - dt.timedelta(days=7 * (n - 1 - k)) for k in range(n)]


# ---- greenness ---------------------------------------------------------------------------------------------
GCC_COLS = ("date,year,doy,image_count,midday_filename,midday_r,midday_g,midday_b,midday_gcc,midday_rcc,r_mean,"
            "r_std,g_mean,g_std,b_mean,b_std,gcc_mean,gcc_std,gcc_50,gcc_75,gcc_90,rcc_mean,rcc_std,rcc_50,rcc_75,"
            "rcc_90,max_solar_elev,snow_flag,outlierflag_gcc_mean,outlierflag_gcc_50,outlierflag_gcc_75,"
            "outlierflag_gcc_90").split(",")


@dataclass
class Row:
    day: dt.date
    midday: str          # file name or ""
    bright: float        # mean of the midday picture's ROI r, g, b (0 when unknown)
    gcc: float | None    # gcc_90, None when missing or flagged


def parse_gcc(text: str, cols: list[str] | None = None) -> list[Row]:
    """Rows of a 1-day or 3-day summary file, or of its tail (a cut first line and comment lines are skipped)."""
    cols = cols or GCC_COLS
    ix = {c: k for k, c in enumerate(cols)}
    out = []
    for ln in text.splitlines():
        if not re.match(r"\d{4}-\d\d-\d\d,", ln):
            continue
        p = ln.split(",")
        if len(p) < len(cols):
            continue
        try:
            day = dt.date.fromisoformat(p[ix["date"]])
        except ValueError:
            continue

        def num(c):
            try:
                v = float(p[ix[c]])
                return None if math.isnan(v) else v
            except (KeyError, ValueError):
                return None
        mf = p[ix["midday_filename"]]
        rgb = [num(c) for c in ("midday_r", "midday_g", "midday_b")]
        g = num("gcc_90")
        if num("outlierflag_gcc_90") == 1:
            g = None
        out.append(Row(day, mf if mf.endswith(".jpg") else "", sum(rgb) / 3 if None not in rgb else 0.0, g))
    return out


def smooth_gcc(rows: list[Row], days: int = 4) -> dict[dt.date, float]:
    """Median gcc_90 over +-days around each day that has at least two values nearby."""
    vals = {r.day: r.gcc for r in rows if r.gcc is not None}
    if not vals:
        return {}
    out = {}
    d, d1 = min(vals), max(vals)
    while d <= d1:
        near = [vals[d + dt.timedelta(days=k)] for k in range(-days, days + 1) if d + dt.timedelta(days=k) in vals]
        if len(near) >= 2:
            out[d] = float(np.median(near))
        d += dt.timedelta(days=1)
    return out


def gcc_range(sm: dict[dt.date, float], first: dt.date, last: dt.date) -> tuple[float, float] | None:
    """The year's low and high greenness (3rd and 97th percentiles), or None when the year is too flat."""
    v = [g for d, g in sm.items() if first <= d <= last]
    if len(v) < 30:
        return None
    lo, hi = float(np.percentile(v, 3)), float(np.percentile(v, 97))
    return (lo, hi) if hi - lo >= 0.012 else None


def gcc_state(sm: dict[dt.date, float], day: dt.date, rng: tuple[float, float] | None):
    """(where the greenness is on that day between the year's low and high, 0..1; change over the two weeks
    before, same units), or None."""
    if not rng:
        return None

    def near(d):
        for k in range(0, 6):
            for dd in (d - dt.timedelta(days=k), d + dt.timedelta(days=k)):
                if dd in sm:
                    return sm[dd]
        return None
    now, before = near(day), near(day - dt.timedelta(days=14))
    if now is None:
        return None
    lo, hi = rng
    return (now - lo) / (hi - lo), ((now - before) / (hi - lo)) if before is not None else 0.0


SEASONS_N = ["MIDWINTER", "LATE WINTER", "EARLY SPRING", "SPRING", "LATE SPRING", "EARLY SUMMER", "MIDSUMMER",
             "LATE SUMMER", "EARLY AUTUMN", "AUTUMN", "LATE AUTUMN", "EARLY WINTER"]   # January .. December


def season_words(lat: float, day: dt.date, veg: str, g: tuple[float, float] | None,
                 polar_night: bool = False) -> str:
    """'LATE AUTUMN, TREES BARE': the season by date and hemisphere, then what the plants are doing."""
    m = day.month - 1
    if lat < 0:
        m = (m + 6) % 12
    base = SEASONS_N[m]
    if abs(lat) < 15:
        base = "TROPICS, NO WINTER"
    if polar_night:
        return f"{base}, POLAR NIGHT"
    if not g or veg in ("EN", "EB"):
        return base
    rel, trend = g
    if rel < 0.2:
        what = {"DB": "TREES BARE", "DN": "TREES BARE", "AG": "FIELDS BARE"}.get(veg, "PLANTS DORMANT")
    elif rel >= 0.85 and trend > -0.08:
        what = "FULL LEAF" if veg in ("DB", "DN") else "AT ITS GREENEST"
    elif trend > 0.05:
        what = "LEAVES COMING OUT" if veg in ("DB", "DN") else "GREENING UP"
    elif trend < -0.05:
        what = "LEAVES TURNING" if veg in ("DB", "DN") and base.endswith("AUTUMN") else "BROWNING"
    else:
        what = "PAST PEAK GREEN" if base.endswith(("SUMMER", "AUTUMN")) else "GREEN"
    return f"{base}, {what}"


# ---- judging a picture -------------------------------------------------------------------------------------
THUMB = (128, 96)


def features(im: Image.Image) -> tuple[dict, np.ndarray]:
    """Measurements of one archive picture (below the caption lines) and a 128 x 96 grey thumbnail."""
    im = im.convert("RGB")
    w, h = im.size
    im = im.crop((0, round(h * OVERLAY), w, h))
    sw = 320
    small = im.resize((sw, max(8, round(sw * im.height / im.width))), Image.BILINEAR)
    a = np.asarray(small, dtype=np.float32)
    lum = a[..., 0] * 0.299 + a[..., 1] * 0.587 + a[..., 2] * 0.114
    lap = np.abs(4 * lum[1:-1, 1:-1] - lum[:-2, 1:-1] - lum[2:, 1:-1] - lum[1:-1, :-2] - lum[1:-1, 2:])
    low = a[a.shape[0] // 3:]                               # below the sky, mostly
    f = {
        "w": w, "h": h,
        "lum": float(lum.mean()),
        "clip": float((lum >= 250).mean()),
        "dark": float((lum < 18).mean()),
        "chroma": float((a.max(axis=2) - a.min(axis=2)).mean()),
        "contrast": float(np.percentile(lum, 95) - np.percentile(lum, 5)),
        "sharp": float(lap.mean()),
        "haze": float(low.min(axis=2).mean() / max(1.0, low.mean())),
    }
    thumb = np.asarray(im.convert("L").resize(THUMB, Image.BILINEAR), dtype=np.uint8)
    return f, thumb


def site_stats(fs: list[dict]) -> dict:
    keys = ("lum", "contrast", "sharp", "haze", "chroma")
    return {k: float(np.median([f[k] for f in fs])) for k in keys} if fs else {}


def local_stats(near: dict, overall: dict) -> dict:
    """The medians of the weeks around a target, held within reach of the whole year's: snow or leaves change
    contrast and haze a little, but a month of iced-over lens must not become the standard."""
    if not near or not overall:
        return near or overall
    out = dict(near)
    out["sharp"] = max(near["sharp"], 0.7 * overall["sharp"])
    out["contrast"] = max(near["contrast"], 0.6 * overall["contrast"])
    out["haze"] = min(near["haze"], overall["haze"] + 0.1)
    return out


def quality(f: dict, st: dict) -> float:
    """0 (unusable) .. 1 (a clear, well exposed frame for this site)."""
    if f["chroma"] < 4 or f["lum"] < 35 or f["dark"] > 0.5:
        return 0.0                                          # infrared, grey or dark
    q = 1.0
    if st:
        q *= min(1.0, f["sharp"] / max(1e-3, 0.75 * st["sharp"]))
        q *= min(1.0, f["contrast"] / max(1e-3, 0.7 * st["contrast"]))
        q *= max(0.0, min(1.0, 1 - (f["haze"] - st["haze"] - 0.06) * 4))
    lum = f["lum"]
    if lum < 60:
        q *= max(0.0, 1 - (60 - lum) / 40)
    elif lum > 195:
        q *= max(0.0, 1 - (lum - 195) / 40)
    q *= max(0.0, 1 - max(0.0, f["clip"] - 0.04) * 3)
    return float(q)


def usual_brightness(rows: list[Row]) -> dict[dt.date, float]:
    """The median region brightness over +-15 days around each day."""
    b = [(r.day, r.bright) for r in rows if r.bright and r.midday]
    out = {}
    for d, _ in b:
        out[d] = float(np.median([v for dd, v in b if abs((dd - d).days) <= 15]))
    return out


def candidates(rows: list[Row], target: dt.date, span: int, usual: dict[dt.date, float]) -> list[Row]:
    """The midday pictures within span days of target, best first by what the greenness file already tells:
    distance from the target day and how far the region's brightness is from the site's usual."""
    out = []
    for r in rows:
        k = abs((r.day - target).days)
        if not r.midday or k > span or (r.bright and r.bright < 25):
            continue
        u = usual.get(r.day)
        pen = 0.35 * k + (4 * abs(math.log(max(r.bright, 1) / u)) if u and r.bright else 1.0)
        pen += 0.5 if r.gcc is None else 0.0
        out.append((pen, r))
    return [r for _, r in sorted(out, key=lambda t: t[0])]


# ---- steady framing ----------------------------------------------------------------------------------------
def _edges(t: np.ndarray) -> np.ndarray:
    a = t.astype(np.float32)
    gx = np.zeros_like(a)
    gy = np.zeros_like(a)
    gx[:, 1:-1] = a[:, 2:] - a[:, :-2]
    gy[1:-1] = a[2:] - a[:-2]
    e = np.hypot(gx, gy)
    e = e - e.mean()
    return e / (e.std() + 1e-6)


_WIN = np.outer(np.hanning(THUMB[1]), np.hanning(THUMB[0])).astype(np.float32)


def shift_of(a: np.ndarray, ref: np.ndarray) -> tuple[float, float, float]:
    """(dx, dy, peak): how far edge map a is moved against ref, in thumbnail pixels, by phase correlation.
    peak is high for the same view and small for an unrelated one."""
    A = np.fft.fft2(a * _WIN)
    B = np.fft.fft2(ref * _WIN)
    R = A * np.conj(B)
    R /= np.abs(R) + 1e-9
    r = np.fft.ifft2(R).real
    y, x = np.unravel_index(int(np.argmax(r)), r.shape)
    peak = float(r[y, x])
    h, w = r.shape
    dy = y - h if y > h // 2 else y
    dx = x - w if x > w // 2 else x
    return float(dx), float(dy), peak


TRUST_PEAK = 0.12          # weaker edge matches than this (flooded fields, open water) say nothing about a shift


def shifted(shift: tuple[float, float]) -> bool:
    """A frame whose view sits more than 5 px of 128 away from the year's usual view."""
    return abs(shift[0]) > 5 or abs(shift[1]) > 5


def off_view(shift: tuple[float, float], peak: float, med_peak: float, looks_ok: bool = True) -> bool:
    """A frame to leave out of the year: shifted, or hardly matching the usual view while also looking poor
    (fog, ice or a drop on the lens). A weak match alone is kept, since a desert turning green or a field being
    harvested changes the picture's edges a lot without the camera moving."""
    return shifted(shift) or (peak < 0.35 * med_peak and not looks_ok)


def steadiness(thumbs: list[np.ndarray], looks_ok: list[bool] | None = None
               ) -> tuple[list[tuple[float, float]], list[float], bool]:
    """Per frame (dx, dy) against the year's median edge map and its correlation peak, and whether the camera
    clearly moved for a stretch of the year: four or more frames in a row that look fine on their own but sit
    more than 5 px away from the usual view."""
    if not thumbs:
        return [], [], False
    looks_ok = looks_ok or [True] * len(thumbs)
    edges = [_edges(t) for t in thumbs]
    ref = np.median(np.stack(edges), axis=0)
    out, peaks = [], []
    for e in edges:
        dx, dy, p = shift_of(e, ref)
        out.append((dx, dy) if p >= TRUST_PEAK else (0.0, 0.0))   # a match this weak gives no usable shift
        peaks.append(p)
    run = best = 0
    for k in range(len(thumbs)):
        if shifted(out[k]):
            run = run + 1 if looks_ok[k] else run
        else:
            run = 0
        best = max(best, run)
    return out, peaks, best >= 4


# ---- frames for the screen ---------------------------------------------------------------------------------
BAYER4 = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]], dtype=np.int32)


def prepare(im: Image.Image, dx: float = 0.0, dy: float = 0.0, margin: float = 0.0) -> bytes:
    """The archive picture cut and fitted to the picture area, as a baseline JPEG of at most JPEG_MAX bytes.
    dx, dy (fractions of the width and height) move the crop to cancel a small camera shift."""
    crop = (margin + dx, OVERLAY + margin + dy, 1 - margin + dx, 1 - margin + dy)
    crop = (max(0.0, crop[0]), max(0.0, crop[1]), min(1.0, crop[2]), min(1.0, crop[3]))
    rgb = fit(im, MAX_CROP, crop)
    pic = Image.fromarray((np.clip(rgb, 0, 1) * 255 + 0.5).astype(np.uint8))
    # Busy scenes (marsh grass, bare twigs) can stay too big at low quality; a light blur then gets them under.
    for src, steps in ((pic, (88, 84, 80, 76, 72, 68, 62, 56, 50, 44)),
                       (pic.filter(ImageFilter.GaussianBlur(0.7)), (60, 52, 44, 36, 30))):
        for q in steps:
            b = io.BytesIO()
            src.save(b, "JPEG", quality=q, subsampling=2, optimize=True, progressive=False)
            if b.tell() <= JPEG_MAX:
                return b.getvalue()
    return b.getvalue()


def device_view(jpeg: bytes) -> Image.Image:
    """What the panel shows: the decoded JPEG with the screen's 4x4 ordered dither down to RGB565."""
    a = np.asarray(Image.open(io.BytesIO(jpeg)).convert("RGB"), dtype=np.int32)
    h, w, _ = a.shape
    t = BAYER4[np.arange(h)[:, None] % 4, np.arange(w)[None, :] % 4]
    r = np.minimum(255, a[..., 0] + t // 2) >> 3
    g = np.minimum(255, a[..., 1] + t // 4) >> 2
    b = np.minimum(255, a[..., 2] + t // 2) >> 3
    return Image.fromarray(np.stack([r * 255 // 31, g * 255 // 63, b * 255 // 31], axis=2).astype(np.uint8))


@dataclass
class Frame:
    file: str
    day: dt.date
    jpeg: bytes
    id: int
    gcc: int             # 0..254 on the year's scale, 255 unknown
    season: str


@dataclass
class Year:
    yid: int
    frames: list[Frame]
    anchor: dt.date


def frame_lines(slot: int, y: Year) -> list[str]:
    """The year block: the header, one line per frame (id, date at noon UTC, greenness, season), the end."""
    out = [f"y\t{slot}\t{y.yid:08x}\t{len(y.frames)}"]
    for k, f in enumerate(y.frames):
        noon = int(dt.datetime(f.day.year, f.day.month, f.day.day, 12, tzinfo=dt.timezone.utc).timestamp())
        out.append(f"yf\t{slot}\t{k}\t{f.id:08x}\t{noon}\t{f.gcc}\t{screen_text(f.season, 37)}")
    out.append(f"ye\t{slot}")
    return out


def frame_messages(slot: int, k: int, f: Frame) -> list[str]:
    """One frame's JPEG in messages: 'j slot frame id offset total', a newline, then the packed bytes."""
    text = pack6(f.jpeg)
    step = CHUNK // 4 * 4
    return [f"j\t{slot}\t{k}\t{f.id:08x}\t{off // 4 * 3}\t{len(f.jpeg)}\n" + text[off: off + step]
            for off in range(0, len(text), step)]


def parse_report(s: str) -> dict:
    """The screen's View text: 'cur f<frame> n<next> d<decode ms> k<free KB> [p] s<slot>:<yid>:<bits hex> ...'."""
    out = {"cur": None, "frame": 0, "next": None, "decode": 0, "free": 0, "paused": False, "years": {}}
    parts = (s or "").split()
    if not parts or not parts[0].isdigit():
        return out
    out["cur"] = int(parts[0])
    for p in parts[1:]:
        if p == "p":
            out["paused"] = True
        elif p[0] in "fndk" and p[1:].lstrip("-").isdigit():
            out[{"f": "frame", "n": "next", "d": "decode", "k": "free"}[p[0]]] = int(p[1:])
        elif p.startswith("s") and p.count(":") == 2:
            a, yid, bits = p[1:].split(":")
            try:
                v = int(bits, 16) if bits else 0
                n = len(bits) * 4
                out["years"][int(a)] = (int(yid, 16), {k for k in range(n) if v >> (n - 1 - k) & 1})
            except ValueError:
                pass
    if out["next"] is not None and out["next"] < 0:
        out["next"] = None
    return out


# ---- polite HTTP -------------------------------------------------------------------------------------------
class Polite:
    """Stands in for the httpx client in the Fetcher: one request at a time, a short gap after each, and a
    growing pause (10 s doubling up to 10 minutes) after errors and 429/5xx answers."""

    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.lock = asyncio.Lock()
        self.ready = 0.0
        self.pause = 0.0
        self.gap = GAP
        self.count = 0

    async def get(self, url, **kw):
        async with self.lock:
            wait = self.ready - time.time()
            if wait > 0:
                await asyncio.sleep(wait)
            self.count += 1
            try:
                r = await self.http.get(url, **kw)
            except Exception:
                self._fail()
                raise
            if r.status_code == 429 or r.status_code >= 500:
                self._fail(r.headers.get("retry-after"))
            else:
                self.pause = 0.0
                self.ready = time.time() + self.gap
            return r

    def _fail(self, retry_after: str | None = None):
        self.pause = min(600.0, max(10.0, self.pause * 2))
        try:
            self.pause = max(self.pause, min(3600.0, float(retry_after or 0)))
        except ValueError:
            pass
        self.ready = time.time() + self.pause
        log.info("phenocam: pausing %d s", self.pause)


# ---- the source --------------------------------------------------------------------------------------------
def _clean_desc(s: str) -> str:
    s = re.sub(r"\s+", " ", s or "").strip().rstrip(".")
    s = re.sub(r"^NEON Site - D\d\d \(([^)]*)\) ", r"NEON \1 site: ", s)
    return s


def _elev_line(m: int | None) -> str:
    if m is None:
        return ""
    return f"ELEVATION {round(m * 3.28084):,} FT ({m:,} M)"


def _fname(site: str) -> str:
    return re.sub(r"[^\w.-]", "_", site)


class Seasons:
    name = "seasons"
    title = "SEASONS"

    def __init__(self, only: set[str] | None = None):
        rows = [s for k, _, _ in GROUPS for s in SITES if s[0] == k and (not only or s[1] in only)]
        self.sites = [Site(*s) for s in rows]
        self.slots = [s.id for s in self.sites]
        self.groups, first = [], 0
        for k, name, colour in GROUPS:
            n = sum(1 for s in self.sites if s.group == k)
            if n:
                self.groups.append((name, colour, first, n))
                first += n
        self.dir = CACHE / "seasons"
        for sub in ("years", "frames", "thumbs"):
            (self.dir / sub).mkdir(parents=True, exist_ok=True)
        self.feat_p = self.dir / "features.json"
        try:
            self.feats: dict[str, dict] = json.loads(self.feat_p.read_text())
        except (OSError, ValueError):
            self.feats = {}
        self.feat_dirty = 0
        self.meta_at = 0.0
        self.rois: dict[str, list[dict]] = {}
        self.years: dict[int, Year] = {}
        self.status: dict[int, str] = {}      # "ok", "moved", "short", "nodata"
        self.built_at: dict[int, float] = {}

    def group_of(self, i: int) -> int:
        return next(gi for gi, (_, _, f, n) in enumerate(self.groups) if f <= i < f + n)

    def ring(self, cur: int) -> list[int]:
        """cur, then the rest of its group alternately forwards and backwards, then every other site."""
        _, _, first, n = self.groups[self.group_of(cur)]
        out = [cur]
        for d in range(1, n):
            for j in (first + (cur - first + d) % n, first + (cur - first - d) % n):
                if j not in out:
                    out.append(j)
        return out + [j for j in range(len(self.sites)) if j not in out]

    # ---- lists ---------------------------------------------------------------------------------------------
    async def meta(self, f: Fetcher):
        if self.meta_at and time.time() - self.meta_at < 3600:
            return
        cams = await f.json(f"{PC}/api/cameras/", LIST_AGE, format="json", active="true", limit=2000)
        by = {c["Sitename"]: c for c in cams.get("results", [])}
        for s in self.sites:
            c = by.get(s.id)
            if not c:
                log.info("%s: not in the camera list", s.id)
                continue
            m = c.get("sitemetadata") or {}
            s.lat, s.lon, s.utc = float(c["Lat"]), float(c["Lon"]), float(c.get("utc_offset") or 0)
            if s.elev is None and c.get("Elev") is not None:
                s.elev = int(c["Elev"])
            s.veg = m.get("primary_veg_type") or ""
            s.desc = _clean_desc(m.get("site_description") or "")
            ack = re.sub(r"\s+", " ", m.get("site_acknowledgements") or "").strip()
            s.ack = " ".join(x for x in re.split(r"(?<=[.!?])\s+", ack) if "http" not in x and "www." not in x)
            s.facing = m.get("camera_orientation") or ""
        rois = await f.json(f"{PC}/api/roilists/", LIST_AGE, format="json", limit=3000)
        self.rois = {}
        for r in rois.get("results", []):
            self.rois.setdefault(r["site"], []).append(r)
        self.meta_at = time.time()

    async def _tail(self, f: Fetcher, url: str) -> str | None:
        """The last TAIL bytes of a greenness file, at most every CSV_AGE (kept on disk)."""
        p = f.dir / ("tail1-" + hashlib.sha1(url.encode()).hexdigest()[:16] + ".csv")
        if p.exists() and time.time() - p.stat().st_mtime < CSV_AGE:
            return p.read_text(encoding="utf-8", errors="replace")
        try:
            r = await f.http.get(url, timeout=40, headers={"User-Agent": UA, "Range": f"bytes=-{TAIL}",
                                                            "Accept-Encoding": "identity"})
            if r.status_code in (200, 206):
                p.write_text(r.text, encoding="utf-8")
                return r.text
            log.info("%s: HTTP %d", url, r.status_code)
        except Exception as exc:
            log.info("%s: %s", url, exc)
        return p.read_text(encoding="utf-8", errors="replace") if p.exists() else None

    async def greenness(self, f: Fetcher, s: Site) -> list[Row]:
        """About 400 days of daily rows: the newest current ROI of the site's own vegetation type (any type when
        it has none), plus the one before it when the newest one started less than 400 days ago."""
        cutoff = (dt.date.today() - dt.timedelta(days=60)).isoformat()
        rois = [r for r in self.rois.get(s.id, [])
                if (r.get("last_date") or "") >= cutoff and r.get("one_day_summary")]
        own = [r for r in rois if r.get("roitype") == s.veg] or rois
        own.sort(key=lambda r: r.get("first_date") or "", reverse=True)
        use = own[:1]
        if use and (use[0].get("first_date") or "") > (dt.date.today() - dt.timedelta(days=400)).isoformat():
            use += [r for r in own[1:] if r.get("roitype") == use[0].get("roitype")][:1]
        rows: dict[dt.date, Row] = {}
        for r in reversed(use):   # the older ROI first, so the newer one wins where they overlap
            for row in parse_gcc(await self._tail(f, r["one_day_summary"]) or ""):
                rows[row.day] = row
        return [rows[k] for k in sorted(rows)]

    # ---- pictures and their measurements -------------------------------------------------------------------
    def _thumb_p(self, name: str):
        return self.dir / "thumbs" / (name[:-4] + ".npy")

    async def measure(self, f: Fetcher, s: Site, name: str) -> dict | None:
        got = self.feats.get(name)
        if got is not None and (got.get("bad") or self._thumb_p(name).exists()):
            return None if got.get("bad") else got
        try:
            im, _, _ = await f.image(archive_url(s.id, name), KEEP)
        except Exception as exc:
            log.info("%s: %s", name, exc)
            if isinstance(exc, httpx.HTTPStatusError) and exc.response.status_code == 404:
                self.feats[name] = {"bad": True}
            return None
        ft, thumb = await asyncio.to_thread(features, im)
        np.save(self._thumb_p(name), thumb)
        self.feats[name] = ft
        self.feat_dirty += 1
        if self.feat_dirty >= 20:
            self.save_feats()
        return ft

    def save_feats(self):
        self.feat_p.write_text(json.dumps(self.feats))
        self.feat_dirty = 0

    async def frame_jpeg(self, f: Fetcher, s: Site, name: str, dx: float, dy: float, margin: float) -> bytes | None:
        key = hashlib.sha1(f"{name}|{dx:.4f}|{dy:.4f}|{margin:.3f}|{FRAME_VER}".encode()).hexdigest()[:20]
        p = self.dir / "frames" / f"{key}.jpg"
        if p.exists() and p.stat().st_size <= JPEG_MAX:
            return p.read_bytes()
        try:
            im, _, _ = await f.image(archive_url(s.id, name), KEEP)
        except Exception as exc:
            log.info("%s: %s", name, exc)
            return None
        b = await asyncio.to_thread(prepare, im, dx, dy, margin)
        p.write_bytes(b)
        return b

    # ---- building a year -----------------------------------------------------------------------------------
    def _saved(self, s: Site) -> dict:
        try:
            return json.loads((self.dir / "years" / f"{_fname(s.id)}.json").read_text())
        except (OSError, ValueError):
            return {}

    def needs_build(self, i: int) -> bool:
        return i not in self.built_at or time.time() - self.built_at[i] > CSV_AGE

    async def build(self, f: Fetcher, i: int):
        """Picks (or extends) site i's year and makes its frames. Sets self.years[i] and self.status[i]."""
        await self.meta(f)
        s = self.sites[i]
        if not s.lat and not s.lon:
            self.status[i], self.built_at[i] = "nodata", time.time()
            return
        rows = await self.greenness(f, s)
        have = [r for r in rows if r.midday]
        if not have:
            self.status[i], self.built_at[i] = "nodata", time.time()
            log.info("%s: no greenness rows", s.id)
            return
        anchor = last_sunday(have[-1].day)
        targets = week_targets(anchor)
        saved = self._saved(s)
        picks: dict[str, str] = {t: v for t, v in (saved.get("picks") or {}).items()
                                 if dt.date.fromisoformat(t) >= targets[0]}
        usual = usual_brightness([r for r in rows if r.day >= targets[0] - dt.timedelta(days=20)])
        # First pass: the best candidate by the greenness file for each week not picked yet.
        todo: dict[dt.date, list[Row]] = {}
        firsts = []
        for t in targets:
            if t.isoformat() in picks:
                continue
            c = candidates(rows, t, WIDE, usual)
            todo[t] = c
            near = [r for r in c if abs((r.day - t).days) <= NEAR] or c
            if near:
                ft = await self.measure(f, s, near[0].midday)
                if ft:
                    firsts.append((near[0].day, ft))
        # The site's medians from everything chosen or first-choice this year, overall and around each week
        # (haze and contrast change with the seasons: snow, leaves).
        chosen = [(file_day(n), self.feats[n]) for n in picks.values()
                  if n in self.feats and not self.feats[n].get("bad")]
        pool = [(d, x) for d, x in chosen + firsts if d and x["chroma"] >= 4 and x["lum"] >= 35]
        st_all = site_stats([x for _, x in pool]) or saved.get("stats") or {}
        # Second pass: keep the first choice when it is good, else look at its neighbours.
        for t, c in todo.items():
            near_f = [x for d, x in pool if abs((d - t).days) <= 35]
            st = local_stats(site_stats(near_f), st_all) if len(near_f) >= 4 else st_all
            best, best_q, tried = None, -1.0, 0
            for r in c:
                if tried >= 5 or best_q >= 0.85:
                    break
                if abs((r.day - t).days) > NEAR and best_q >= 0.6:
                    break
                ft = await self.measure(f, s, r.midday)
                tried += 1
                if not ft:
                    continue
                q = quality(ft, st) - 0.02 * abs((r.day - t).days)
                if q > best_q:
                    best, best_q = r.midday, q
            if best and best_q >= 0.3:
                picks[t.isoformat()] = best
        self.save_feats()
        weeks = [t for t in targets if t.isoformat() in picks]
        names = [picks[t.isoformat()] for t in weeks]
        # Steady framing.
        thumbs = []
        for n in names:
            try:
                thumbs.append(np.load(self._thumb_p(n)))
            except OSError:
                thumbs.append(None)
        keep = [k for k, t in enumerate(thumbs) if t is not None and t.shape == (THUMB[1], THUMB[0])]
        names, weeks = [names[k] for k in keep], [weeks[k] for k in keep]
        looks = [quality(self.feats.get(n) or {"chroma": 0, "lum": 0, "dark": 1}, st_all) >= 0.5 for n in names]
        shifts, peaks, moved = steadiness([thumbs[k] for k in keep], looks)
        med_peak = float(np.median(peaks)) if peaks else 0.0
        ok = [k for k in range(len(names)) if not off_view(shifts[k], peaks[k], med_peak, looks[k])]   # off frames go
        status = "moved" if moved else "short" if len(ok) < MIN_WEEKS else "ok"
        # A shift of 3 px or more (of 128) on at least three frames is a bumped camera: those frames are moved
        # back. Smaller ones are noise in the measurement and left alone.
        moved_k = {k for k in ok if max(abs(shifts[k][0]), abs(shifts[k][1])) >= 3}
        align = len(moved_k) >= 3
        (self.dir / "years" / f"{_fname(s.id)}.json").write_text(json.dumps(
            {"anchor": anchor.isoformat(), "picks": picks, "stats": st_all, "status": status,
             "shifts": {names[k]: [shifts[k][0], shifts[k][1], round(peaks[k], 3)] for k in range(len(names))},
             "built": time.time()}, indent=0))
        if status != "ok":
            log.info("%s: left out (%s, %d weeks)", s.id, status, len(names))
            self.status[i], self.built_at[i] = status, time.time()
            self.years.pop(i, None)
            return
        # Frames.
        sm = smooth_gcc(rows)
        rng = gcc_range(sm, targets[0], anchor)
        frames = []
        for k in ok:
            n = names[k]
            dx, dy = (shifts[k][0] / THUMB[0], shifts[k][1] / THUMB[1]) if align and k in moved_k else (0.0, 0.0)
            jpeg = await self.frame_jpeg(f, s, n, dx, dy, 0.04 if align else 0.0)
            if not jpeg:
                continue
            day = file_day(n) or weeks[k]
            g = gcc_state(sm, day, rng)
            g8 = int(round(min(1.0, max(0.0, g[0])) * 254)) if g else 255
            polar = day_max_sun(s.lat, s.lon, day, s.utc) < 1.5
            frames.append(Frame(n, day, jpeg, zlib.crc32(jpeg) or 1, g8, season_words(s.lat, day, s.veg, g, polar)))
        if len(frames) < MIN_WEEKS:
            self.status[i], self.built_at[i] = "short", time.time()
            self.years.pop(i, None)
            log.info("%s: left out (short, %d frames)", s.id, len(frames))
            return
        yid = zlib.crc32(",".join(f"{x.id:08x}{x.gcc}{x.season}" for x in frames).encode()) or 1
        self.years[i] = Year(yid, frames, anchor)
        self.status[i], self.built_at[i] = "ok", time.time()
        log.info("%s: year of %d frames to %s (%d KB, %s)", s.id, len(frames), anchor,
                 sum(len(x.jpeg) for x in frames) // 1024, "aligned" if align else "steady")

    # ---- captions ------------------------------------------------------------------------------------------
    def card(self, i: int) -> list[tuple[str, str]]:
        """Card rows: title, place, vegetation, elevation, the frame's date (A) and season (Z), both filled in by
        the screen, then the site's description and acknowledgment, and the credit."""
        s = self.sites[i]
        body = s.desc + (f". The camera faces {s.facing}." if s.facing and s.facing not in ("UP", "None") else ".")
        if s.ack:
            body += " " + s.ack
        subs = [x for x in (s.place, VEG.get(s.veg, ""), _elev_line(s.elev)) if x] + ["@DATE", "@SEASON"]
        rows = card_lines(Shot(None, s.id, s.name, title=s.name, subs=subs, body=body, credit=CREDIT,
                               age_line=False))
        return [("A", "") if t == "@DATE" else ("Z", "") if t == "@SEASON" else (k, t) for k, t in rows]

    def meta_blocks(self) -> list[tuple[str, list[str]]]:
        head = [f"n\t{len(self.sites)}\t{clean(self.title, 24)}"]
        head += [f"g\t{gi}\t{first}\t{count}\t{colour:06x}\t{screen_text(name, 20)}"
                 for gi, (name, colour, first, count) in enumerate(self.groups)]
        out = [("head", head)]
        for i, s in enumerate(self.sites):
            if self.status.get(i) != "ok":
                continue
            b = [f"m\t{i}\t{screen_text(s.name, 26)}\t{screen_text(s.place, 30)}\t0\t0\tP", f"cb\t{i}"]
            b += [f"c\t{i}\t{k}\t{t}" for k, t in self.card(i)]
            out.append((str(i), b))
        return out


# ---- the relay ---------------------------------------------------------------------------------------------
class Relay:
    def __init__(self, src: Seasons):
        self.src = src
        self.rep = parse_report("")
        self.report_at = 0.0
        self.sent_at: dict[tuple[int, int, int], float] = {}
        self.year_sent: dict[int, float] = {}
        self.stats: list[tuple[int, float]] = []   # (bytes, seconds) of sent frames

    def on_report(self, s: str):
        r = parse_report(s)
        if r["cur"] is None:
            return
        if r["cur"] != self.rep["cur"] and 0 <= r["cur"] < len(self.src.sites):
            log.info("on screen: %s", self.src.slots[r["cur"]])
        if r["decode"] and r["decode"] != self.rep.get("decode"):
            log.info("the screen decoded a frame in %d ms", r["decode"])
        self.rep, self.report_at = r, time.time()

    def wanted(self) -> list[int]:
        """Sites to build first: on screen, the next one, then the rest of the group and everything else."""
        n = len(self.src.sites)
        cur = self.rep["cur"] if self.rep["cur"] is not None and 0 <= self.rep["cur"] < n else 0
        order = self.src.ring(cur)
        nxt = self.rep["next"]
        if nxt is not None and 0 <= nxt < n and nxt != cur:
            order = [cur, nxt] + [j for j in order if j not in (cur, nxt)]
        return order

    def next_send(self) -> tuple[str, int, int] | None:
        """('year', slot, 0) when the screen lacks a wanted year's list, ('frame', slot, k) for a frame, or None.
        The site on screen comes first, from the frame being shown onwards, then the next site from its start."""
        now = time.time()
        cur, nxt = self.rep["cur"], self.rep["next"]
        for slot in (cur, nxt):
            if slot is None or slot not in self.src.years:
                continue
            y = self.src.years[slot]
            held = self.rep["years"].get(slot)
            if not held or held[0] != y.yid:
                if now - self.year_sent.get(slot, 0) > 8:
                    return ("year", slot, 0)
                continue
            n = len(y.frames)
            order = list(range(n))
            if slot == cur:
                f0 = max(0, min(n - 1, self.rep["frame"]))
                order = list(range(f0, n)) + list(range(0, f0))
            for k in order:
                if k in held[1]:
                    continue
                fr = y.frames[k]
                if now - self.sent_at.get((slot, k, fr.id), 0) < 6:
                    continue
                if slot != cur and self.rep["free"] * 1024 < len(fr.jpeg) + 300_000:
                    break                                  # the screen's memory is for the site on screen
                return ("frame", slot, k)
        return None


async def _builder(src: Seasons, relay: Relay, f: Fetcher, polite: Polite):
    """Builds years one site at a time, the most wanted first; switches when the screen moves to a site that
    has no year yet."""
    while True:
        order = relay.wanted()
        todo = [i for i in order if src.needs_build(i)]
        if not todo:
            await asyncio.sleep(30)
            continue
        i = todo[0]
        polite.gap = GAP if i in order[:3] else GAP_IDLE
        task = asyncio.create_task(src.build(f, i))
        while not task.done():
            await asyncio.sleep(1)
            w = relay.wanted()
            top = [j for j in w[:2] if j not in src.years and src.needs_build(j)]
            if top and i not in w[:3]:
                task.cancel()                              # the screen is waiting for another site
                log.info("pausing %s for %s", src.slots[i], src.slots[top[0]])
                break
            polite.gap = GAP if i in w[:3] else GAP_IDLE
        try:
            await task
        except asyncio.CancelledError:
            pass
        except Exception as exc:
            log.warning("%s: %s", src.slots[i], exc)
            src.built_at[i] = time.time() - CSV_AGE + 1800  # try again in half an hour
            src.status.setdefault(i, "nodata")


async def run(src: Seasons, args):
    relay = Relay(src)
    async with httpx.AsyncClient(limits=httpx.Limits(max_connections=2), headers={"User-Agent": UA}) as http:
        polite = Polite(http)
        f = Fetcher(polite, src.name)
        if args.once:
            await _once(src, f, args)
            return
        screen = PicScreen(args.host, src.name, relay.on_report)
        await screen.start()
        builder = asyncio.create_task(_builder(src, relay, f, polite))
        sent: dict[str, str] = {}
        full_at = clock_at = 0.0
        try:
            while True:
                now = time.time()
                if not screen.service:
                    sent = {}
                    await asyncio.sleep(1)
                    continue
                if now - full_at > 1800:
                    sent, full_at = {}, now
                blocks = [(k, "\n".join(b)) for k, b in src.meta_blocks()]
                new = [(k, t) for k, t in blocks if sent.get(k) != t]
                if new and new[0][0] != "head":
                    new.insert(0, blocks[0])
                if new or now - clock_at > 300:
                    lines = [f"clock\t{int(now)}"] + [ln for _, t in new for ln in t.split("\n")]
                    if all([await screen.send(m) for m in picrelay._chunks(lines)]):
                        sent.update(new)
                        clock_at = now
                job = relay.next_send() if now - relay.report_at < 60 else None
                if not job:
                    await asyncio.sleep(0.25)
                    continue
                kind, slot, k = job
                y = src.years[slot]
                if kind == "year":
                    for m in picrelay._chunks(frame_lines(slot, y)):
                        await screen.send(m)
                    relay.year_sent[slot] = time.time()
                    await asyncio.sleep(0.3)
                    continue
                fr = y.frames[k]
                t0 = time.time()
                ok = True
                for m in frame_messages(slot, k, fr):
                    if not await screen.send(m):
                        ok = False
                        break
                relay.sent_at[(slot, k, fr.id)] = time.time()
                if ok:
                    relay.stats.append((len(fr.jpeg), time.time() - t0))
                    if len(relay.stats) % 25 == 0:
                        b = sum(x for x, _ in relay.stats[-25:])
                        sec = sum(x for _, x in relay.stats[-25:])
                        log.info("sent 25 frames: %.1f KB and %.2f s each (%.0f KB/s)", b / 25 / 1024, sec / 25,
                                 b / 1024 / max(sec, 1e-3))
        finally:
            builder.cancel()


async def _once(src: Seasons, f: Fetcher, args):
    out = Path(args.save) if args.save else None
    if out:
        out.mkdir(parents=True, exist_ok=True)
    stream: list[str] = []
    for i, s in enumerate(src.sites):
        t0 = time.time()
        try:
            await src.build(f, i)
        except Exception as exc:
            print(f"# {i} {s.id}: failed: {exc}")
            continue
        y = src.years.get(i)
        if not y:
            print(f"# {i} {s.id}: {src.status.get(i)}")
            continue
        kb = [len(x.jpeg) / 1024 for x in y.frames]
        print(f"# {i} {s.id}: {len(y.frames)} frames {y.frames[0].day} to {y.frames[-1].day}, "
              f"{np.mean(kb):.1f} KB avg ({max(kb):.1f} max), {time.time() - t0:.0f} s", flush=True)
        if out:
            tw, th, cols = 160, 150, 13
            sheet = Image.new("RGB", (cols * tw, (len(y.frames) + cols - 1) // cols * th), (16, 18, 22))
            for k, x in enumerate(y.frames):
                im = device_view(x.jpeg)
                im.thumbnail((tw - 4, th - 4))
                sheet.paste(im, (k % cols * tw + 2, k // cols * th + 2))
            sheet.save(out / f"seasons_{i:02d}_{_fname(s.id)}.jpg", quality=85)
            if not stream:
                stream.append("\n".join([f"clock\t{int(time.time())}"]
                                        + [ln for _, b in src.meta_blocks() for ln in b] + frame_lines(i, y)))
                stream += frame_messages(i, 0, y.frames[0])
    print("\n".join(ln for _, b in src.meta_blocks() for ln in b))
    if out and stream:
        (out / "seasons.txt").write_text("\n====\n".join(stream), encoding="ascii", newline="\n")
        print(f"# saved to {out}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-seasons.local")
    ap.add_argument("--print", action="store_true", help="same as --once")
    ap.add_argument("--once", action="store_true", help="build every year once, print, exit")
    ap.add_argument("--save", help="with --once: write a contact sheet per site and the message stream here")
    ap.add_argument("--sites", help="with --once: only these sites (comma separated PhenoCam names)")
    args = ap.parse_args()
    args.once = args.once or args.print
    setup_logging("seasons", console=True)
    only = set(args.sites.split(",")) if args.sites and args.once else None
    try:
        asyncio.run(run(Seasons(only), args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
