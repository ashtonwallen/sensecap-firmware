"""Feeds the Seasons firmware (seasons.yaml) through the shared picture relay (picrelay.py): research cameras of the
PhenoCam Network that photograph forests, fields, grasslands, deserts, tundra and crops every half hour, the latest
daylight picture from each, plus a PC-composed "year" picture for some of them made from one midday picture per month.

  Site lists     phenocam.nau.edu/api/cameras/ (position, elevation, vegetation, UTC offset, description and the
                 site's own acknowledgment) and /api/roilists/ (each camera's greenness series files), both asked for
                 once a week.
  Day pages      /webcam/browse/<site>/<YYYY>/<MM>/<DD>/ lists that day's pictures as
                 /data/archive/<site>/<YYYY>/<MM>/<site>_<YYYY>_<MM>_<DD>_<HHMMSS>.jpg. The time in the name is the
                 site's local standard time (utc_offset in the camera list). Infrared frames are separate files with
                 _IR_ in the name and are never used.
  Pictures       the archive files themselves. A file never changes, so each is downloaded once and kept.
  Greenness      /data/archive/<site>/ROI/<site>_<veg>_<n>_3day.csv: one row per three days with the midday picture's
                 file name and gcc_90, the green share of the camera's region of interest. Only the last 60 KB is
                 asked for (an HTTP range: about the last year and a half), at most once a day.

Latest daylight picture: while the sun is up at a site, /data/latest/<site>.jpg (aged by its Last-Modified time)
is taken when the sun was at least 8 degrees up then (lower near the poles in winter) and it is neither dark nor an
infrared-looking grey frame; a copy is kept on disk, so after sunset the last daylight picture stays. The day pages
are only filled in the next day, so they are used when nothing is kept yet (a first start at night): the newest
daylight picture of yesterday, or of the last day that had daylight, up to 40 days back in the polar night. When
the sun has not been up since the picture shown, nothing is asked for.

Year picture: twelve midday pictures from the greenness file, one per month over the past year (the one nearest the
15th, bright ones first; the newest for this month), in a 3 x 4 grid from the oldest month at the top left to this
month at the bottom right, above that year's greenness curve. (Twelve vertical slices of the same view were tried
too: striking for a deciduous forest, but no single month could be read, so the grid was kept.)

Season in plain words: the season by date and hemisphere, plus what the plants are doing from the greenness curve
(where it sits between the year's low and high and which way it is going).

Polling: the picture on screen at most every 45 minutes, the others every 6 hours, and never at night. Year pictures
are rebuilt at most once a day. Data use: PhenoCam imagery and data are CC BY 4.0; each card credits the PhenoCam
Network and carries the site's own acknowledgment (www.phenocam.nau.edu/webcam/fairuse_statement/).

Run: uv run python -m sensecap.seasons [--host sensecap-seasons.local] [--print] [--once [--save DIR]]
"""
from __future__ import annotations

import calendar
import datetime as dt
import hashlib
import io
import json
import math
import re
import time
from dataclasses import dataclass

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from . import picrelay
from .openocean import sun_elevation
from .picrelay import AREA_H, AREA_W, CACHE, UA, Fetcher, Shot, Source

PC = "https://phenocam.nau.edu"
LIST_AGE = 7 * 86400       # camera and ROI lists
KEEP = 10 ** 9             # an archive picture never changes
ON_SCREEN = 45 * 60        # the picture on screen
OTHERS = 6 * 3600          # everything else
YEAR_AGE = 86400           # greenness files and year pictures
TAIL = 60000               # bytes of a greenness file asked for
SUN_OK = 8.0               # degrees: a daylight picture
STALE = 30 * 3600
CREDIT = "PHENOCAM NETWORK, CC BY 4.0"

# ---- the sites ---------------------------------------------------------------------------------------------
# Chosen on 2026-11-29 from the 617 cameras that had sent pictures that week, by looking at each one's latest
# thumbnail and then the prepared pictures, keeping the ones with a real view (no close-ups of ground plots or
# canopy, no fouled lenses, no rooftops filling the frame). Left out after looking: proctor (a roof fills a third
# of the view), Toolik and Utqiagvik (flat snow in the polar night), the Hubbard Brook year (months missing).
# group, site name, strip/list name, place, year picture, elevation override in metres (None: from the list).
SITES = [
    ("ne", "howland1", "HOWLAND FOREST", "HOWLAND, MAINE", True, None),
    ("ne", "bbc7", "BARTLETT FOREST", "BARTLETT, NEW HAMPSHIRE", True, None),
    ("ne", "NEON.D01.BART.DP1.00033", "BARTLETT TOWER TOP", "BARTLETT, NEW HAMPSHIRE", True, None),
    ("ne", "hubbardbrook", "HUBBARD BROOK", "NORTH WOODSTOCK, N.H.", False, None),
    ("ne", "proctor2", "PROCTOR MAPLE CENTER", "UNDERHILL, VERMONT", False, None),
    ("ne", "ashburnham", "ASHBURNHAM FOREST", "ASHBURNHAM, MASSACHUSETTS", True, None),
    ("ne", "harvardfarmnorth", "HARVARD FARM", "PETERSHAM, MASSACHUSETTS", True, None),
    ("ne", "NEON.D01.HARV.DP1.00033", "HARVARD FOREST TOWER", "PETERSHAM, MASSACHUSETTS", True, None),
    ("ne", "witnesstree", "THE WITNESS TREE", "HARVARD FOREST, MASS.", True, None),
    ("ne", "cmarshhighsaltmarsh", "PLUM ISLAND MARSH", "ROWLEY, MASSACHUSETTS", True, None),
    ("ne", "tidmarshplymouth", "TIDMARSH CRANBERRY BOG", "PLYMOUTH, MASSACHUSETTS", False, None),
    ("ne", "bostonu", "CHARLES RIVER", "BOSTON, MASSACHUSETTS", False, None),
    ("east", "NEON.D07.GRSM.DP1.00033", "GREAT SMOKY MOUNTAINS", "TENNESSEE", True, None),
    ("east", "shenandoah", "PINNACLES OVERLOOK", "SHENANDOAH N.P., VIRGINIA", True, None),
    ("east", "montmegmsj", "MONT MEGANTIC", "QUEBEC, CANADA", False, None),
    ("east", "lacclair", "LAC CLAIR", "QUEBEC, CANADA", False, None),
    ("east", "NEON.D02.SCBI.DP1.00033", "BLUE RIDGE FOOTHILLS", "FRONT ROYAL, VIRGINIA", False, None),
    ("east", "missouriozarks", "MISSOURI OZARKS", "ASHLAND, MISSOURI", False, None),
    ("east", "NEON.D05.UNDE.DP1.00033", "UNDERC FOREST", "UPPER PENINSULA, MICHIGAN", False, None),
    ("east", "huyckpreserveny", "HUYCK PRESERVE", "RENSSELAERVILLE, NEW YORK", False, None),
    ("west", "NEON.D12.YELL.DP1.00033", "YELLOWSTONE", "YELLOWSTONE N.P., WYOMING", False, None),
    ("west", "NEON.D10.RMNP.DP1.00033", "ROCKY MOUNTAIN N.P.", "COLORADO", False, None),
    ("west", "glees", "GLACIER LAKES", "SNOWY RANGE, WYOMING", False, None),
    ("west", "nevconness1", "MOUNT CONNESS", "SIERRA NEVADA, CALIFORNIA", False, None),
    ("west", "nevcanspg4a", "SNAKE RANGE SUBALPINE", "GREAT BASIN, NEVADA", False, None),
    ("west", "snodgrass5", "SNODGRASS MOUNTAIN", "CRESTED BUTTE, COLORADO", False, None),
    ("west", "flagstaffchimneysprings", "PONDEROSA PINES", "FLAGSTAFF, ARIZONA", False, None),
    ("west", "NEON.D17.TEAK.DP1.00033", "LOWER TEAKETTLE", "SIERRA NEVADA, CALIFORNIA", False, None),
    ("west", "sagehen", "SAGEHEN CREEK", "TRUCKEE, CALIFORNIA", False, None),
    ("grass", "NEON.D06.KONZ.DP1.00033", "KONZA PRAIRIE", "MANHATTAN, KANSAS", True, None),
    ("grass", "NEON.D10.CPER.DP1.00033", "CENTRAL PLAINS RANGE", "NUNN, COLORADO", False, None),
    ("grass", "NEON.D09.NOGP.DP1.00033", "NORTHERN GREAT PLAINS", "MANDAN, NORTH DAKOTA", False, None),
    ("grass", "NEON.D11.OAES.DP1.00033", "KLEMME RANGE", "WESTERN OKLAHOMA", False, None),
    ("grass", "segaarboretummeadow", "ARBORETUM MEADOW", "FLAGSTAFF, ARIZONA", False, None),
    ("grass", "jasperridge", "JASPER RIDGE", "WOODSIDE, CALIFORNIA", False, None),
    ("grass", "sedgwick1", "SEDGWICK RESERVE", "SANTA YNEZ VALLEY, CALIF.", False, None),
    ("grass", "coaloilpoint1", "COAL OIL POINT", "SANTA BARBARA, CALIFORNIA", False, None),
    ("desert", "castlevalley", "CASTLE VALLEY", "NEAR MOAB, UTAH", False, 1454),
    ("desert", "segasoapcreek", "VERMILION CLIFFS", "MARBLE CANYON, ARIZONA", False, None),
    ("desert", "NEON.D13.MOAB.DP1.00033", "MOAB", "SOUTHEASTERN UTAH", False, None),
    ("desert", "arsgreatbasinltar098", "REYNOLDS CREEK", "OWYHEE MOUNTAINS, IDAHO", False, None),
    ("desert", "bmgre", "HAT TANK", "SONORAN DESERT, ARIZONA", False, None),
    ("desert", "kendall", "KENDALL GRASSLAND", "WALNUT GULCH, ARIZONA", False, None),
    ("desert", "luckyhills", "LUCKY HILLS", "TOMBSTONE, ARIZONA", False, None),
    ("desert", "mexchurin", "EL CHURI RANCH", "SONORA, MEXICO", False, None),
    ("tundra", "NEON.D19.HEAL.DP1.00033", "HEALY", "ALASKA RANGE FOOTHILLS", False, None),
    ("tundra", "NEON.D13.NIWO.DP1.00033", "NIWOT RIDGE", "FRONT RANGE, COLORADO", False, None),
    ("tundra", "NEON.D19.BONA.DP1.00033", "CARIBOU CREEK", "POKER FLAT, ALASKA", False, None),
    ("tundra", "bnzrichfen", "BONANZA CREEK FEN", "FAIRBANKS, ALASKA", False, None),
    ("tundra", "bigtraillake", "BIG TRAIL LAKE", "FAIRBANKS, ALASKA", False, None),
    ("crops", "mead1", "MEAD CORNFIELD", "MEAD, NEBRASKA", True, None),
    ("crops", "humnokericea", "HUMNOKE RICE FIELD", "HUMNOKE, ARKANSAS", False, None),
    ("crops", "stevensonoaks001", "OJAI VINEYARD", "OJAI, CALIFORNIA", False, None),
    ("crops", "doverdesaltmarsh", "ST. JONES SALT MARSH", "DOVER, DELAWARE", False, None),
    ("crops", "gcesapelo", "SAPELO ISLAND MARSH", "SAPELO ISLAND, GEORGIA", False, None),
    ("crops", "brackishimpoundment", "BRACKISH IMPOUNDMENT", "SOUTH CAROLINA COAST", False, None),
    ("crops", "norriepoint", "NORRIE POINT", "HUDSON RIVER, NEW YORK", False, None),
    ("crops", "richmondbrackishmarsh", "FRASER RIVER MARSH", "RICHMOND, BRITISH COLUMBIA", False, None),
    ("world", "gscheidegg", "GSCHEIDEGG TREE LINE", "STYRIA, AUSTRIA", False, None),
    ("world", "it25matschf6", "MATSCH VALLEY FOREST", "SOUTH TYROL, ITALY", False, None),
    ("world", "pineta", "VALLE DE PINETA", "PYRENEES, SPAIN", False, None),
    ("world", "eslm2", "MAJADAS DEHESA", "EXTREMADURA, SPAIN", False, None),
    ("world", "rullybgs", "RULLY VINEYARD", "BURGUNDY, FRANCE", False, None),
    ("world", "siljansfors3", "SILJANSFORS FOREST", "MORA, SWEDEN", False, None),
    ("world", "laselva2", "LA SELVA RAINFOREST", "COSTA RICA", False, None),
    ("world", "mbayfireplot", "MONKEY BAY SAVANNA", "BELIZE", False, None),
    ("world", "ileret", "ILERET", "TURKANA BASIN, KENYA", False, None),
    ("world", "laudernz01", "LAUDER", "CENTRAL OTAGO, NEW ZEALAND", False, None),
    ("world", "silverplains", "SILVER PLAINS", "TASMANIA, AUSTRALIA", False, None),
    ("world", "omorapeatland", "OMORA PEATLAND", "NAVARINO ISLAND, CHILE", False, None),
    ("world", "alercecosteroforest", "ALERCE COSTERO FOREST", "LOS RIOS, CHILE", False, None),
]

GROUPS = [
    ("ne", "MAINE & NEW ENGLAND", 0x6FA86A), ("east", "EASTERN FORESTS", 0x4E9A5A),
    ("west", "WESTERN MOUNTAINS", 0x5A8FC8), ("grass", "GRASSLAND & PRAIRIE", 0xC8B45A),
    ("desert", "DESERTS", 0xD6884A), ("tundra", "TUNDRA & ARCTIC", 0xB4C6D6),
    ("crops", "CROPS & WETLANDS", 0x8FC04A), ("world", "REST OF THE WORLD", 0xC87AA0),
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
    year: bool
    elev: int | None
    lat: float = 0.0
    lon: float = 0.0
    utc: float = 0.0
    veg: str = ""
    desc: str = ""
    ack: str = ""
    facing: str = ""


# ---- time and the sun --------------------------------------------------------------------------------------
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


def archive_url(site: str, name: str) -> str:
    m = re.search(r"_(\d{4})_(\d\d)_\d\d_\d{6}\.jpg$", name)
    return f"{PC}/data/archive/{site}/{m.group(1)}/{m.group(2)}/{name}"


def day_max_sun(lat: float, lon: float, local_day: dt.date, utc_offset: float) -> float:
    """Highest sun of a local standard day, sampled every 20 minutes."""
    t0 = dt.datetime(local_day.year, local_day.month, local_day.day, tzinfo=dt.timezone.utc).timestamp()
    t0 -= utc_offset * 3600
    return max(sun_elevation(lat, lon, t0 + k * 1200) for k in range(72))


def sun_threshold(day_max: float) -> float:
    """Sun height that counts as daylight on a day whose sun gets to day_max (lower near the poles in winter)."""
    return SUN_OK if day_max >= SUN_OK + 4 else max(0.5, day_max - 3)


def daylight_between(lat: float, lon: float, t0: float, t1: float, need: float = 2.0) -> bool:
    """Was the sun at least `need` degrees up at some point between t0 and t1 (every 20 minutes)?"""
    t = t0 + 600
    while t < t1:
        if sun_elevation(lat, lon, t) >= need:
            return True
        t += 1200
    return False


def browse_files(page: str, site: str) -> list[str]:
    """The RGB picture names on a day page, oldest first (infrared frames left out)."""
    pat = re.compile(r"/data/archive/" + re.escape(site) + r"/\d{4}/\d\d/(" + re.escape(site)
                     + r"_\d{4}_\d\d_\d\d_\d{6}\.jpg)")
    return sorted({n for n in pat.findall(page) if "_IR_" not in n})


def looks_daylit(im: Image.Image) -> bool:
    """Not dark, not blown out, and not an infrared-looking grey frame."""
    a = np.asarray(im.convert("RGB").resize((96, 72)), dtype=np.float32)
    lum = (a[..., 0] * 0.299 + a[..., 1] * 0.587 + a[..., 2] * 0.114).mean()
    chroma = (a.max(axis=2) - a.min(axis=2)).mean()
    return 40 <= lum <= 235 and chroma >= 4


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
    """Rows of a 3-day summary file, or of its tail (a cut first line and comment lines are skipped)."""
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


def gcc_state(rows: list[Row], today: dt.date) -> tuple[float, float] | None:
    """(where the greenness is now between the past year's low and high, 0..1; trend over the last two weeks in
    the same units). None when the newest value is more than 20 days old or the year is too flat to say."""
    yr = [r for r in rows if r.gcc is not None and 0 <= (today - r.day).days <= 365]
    if len(yr) < 30 or (today - yr[-1].day).days > 20:
        return None
    v = np.array([r.gcc for r in yr])
    lo, hi = np.percentile(v, 5), np.percentile(v, 95)
    if hi - lo < 0.012:
        return None
    now = float(np.median(v[-3:]))
    before = float(np.median(v[-8:-4])) if len(v) >= 8 else now
    return (now - lo) / (hi - lo), (now - before) / (hi - lo)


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


# ---- the year picture --------------------------------------------------------------------------------------
_FONTS: dict[int, ImageFont.ImageFont] = {}


def _font(size: int):
    if size not in _FONTS:
        try:
            _FONTS[size] = ImageFont.load_default(size=size)
        except TypeError:
            _FONTS[size] = ImageFont.load_default()
    return _FONTS[size]


def year_months(today: dt.date) -> list[tuple[int, int]]:
    """The twelve (year, month) pairs ending with this month."""
    out = []
    y, m = today.year, today.month
    for _ in range(12):
        out.append((y, m))
        y, m = (y, m - 1) if m > 1 else (y - 1, 12)
    return out[::-1]


def pick_monthly(rows: list[Row], today: dt.date) -> list[Row | None]:
    """One midday picture per month: the one nearest the 15th (the newest for this month), bright ones first."""
    out = []
    for y, m in year_months(today):
        cand = [r for r in rows if r.midday and r.day.year == y and r.day.month == m]
        good = [r for r in cand if r.bright >= 60] or [r for r in cand if r.bright >= 30] or cand
        if not good:
            out.append(None)
        elif (y, m) == (today.year, today.month):
            out.append(good[-1])
        else:
            out.append(min(good, key=lambda r: abs(r.day.day - 15)))
    return out


OVERLAY = 0.09      # the camera's own caption lines across the top of each picture
BAND = 84           # the greenness curve under the pictures
MONTH_W = AREA_W // 12
CELL_W, CELL_H = AREA_W // 3, (AREA_H - BAND) // 4


def _cover(im: Image.Image, w: int, h: int, anchor: float = 0.5) -> Image.Image:
    """Cut the caption lines off the top, then scale and crop to fill w x h (anchor: where the crop sits
    vertically, 0 top .. 1 bottom)."""
    im = im.convert("RGB")
    im = im.crop((0, round(im.height * OVERLAY), im.width, im.height))
    s = max(w / im.width, h / im.height)
    r = im.resize((max(w, round(im.width * s)), max(h, round(im.height * s))), Image.LANCZOS)
    x, y = (r.width - w) // 2, round((r.height - h) * anchor)
    return r.crop((x, y, x + w, y + h))


def draw_curve(d: ImageDraw.ImageDraw, months: list[tuple[int, int]], rows: list[Row], today: dt.date,
               top: int, bot: int):
    """The year's greenness on a twelve-month scale across the screen, with month letters under it."""
    W = AREA_W
    d.rectangle([0, top, W, bot], fill=(16, 20, 18))
    y0, m0 = months[0]
    start = dt.date(y0, m0, 1)
    ctop, cbot = top + 16, bot - 20

    def xof(day: dt.date) -> float:
        k = (day.year - y0) * 12 + day.month - m0
        return (k + (day.day - 1) / calendar.monthrange(day.year, day.month)[1]) * MONTH_W

    pts = [(xof(r.day), r.gcc) for r in rows if r.gcc is not None and start <= r.day <= today]
    if len(pts) >= 4:
        v = np.array([p[1] for p in pts])
        lo, hi = float(np.percentile(v, 1)), float(np.percentile(v, 99))
        if hi - lo < 0.01:
            lo, hi = lo - 0.005, hi + 0.005
        xy = [(x, cbot - (min(max(g, lo), hi) - lo) / (hi - lo) * (cbot - ctop)) for x, g in pts]
        d.polygon(xy + [(xy[-1][0], cbot), (xy[0][0], cbot)], fill=(34, 58, 36))
        d.line(xy, fill=(120, 214, 110), width=2)
        x, y = xy[-1]
        d.ellipse([x - 3, y - 3, x + 3, y + 3], fill=(240, 244, 220))
    else:
        d.text((W // 2, (ctop + cbot) // 2), "NO GREENNESS DATA THIS YEAR", font=_font(12), fill=(130, 140, 130),
               anchor="mm")
    d.text((4, top + 2), "GREENNESS", font=_font(11), fill=(110, 150, 104))
    for k, (y, m) in enumerate(months):
        cx = k * MONTH_W + MONTH_W // 2
        d.text((cx, bot - 16), calendar.month_abbr[m][0], font=_font(13), fill=(200, 208, 196), anchor="ma")
        if m == 1 and k:
            d.line([(k * MONTH_W, ctop), (k * MONTH_W, bot - 2)], fill=(70, 80, 72))   # new year


def compose_year(pics: list[Image.Image | None], months: list[tuple[int, int]], rows: list[Row],
                 today: dt.date) -> Image.Image:
    """Twelve monthly pictures in a 3 x 4 grid (oldest top left, this month bottom right), each labelled with
    its month, over the year's greenness curve."""
    im = Image.new("RGB", (AREA_W, AREA_H), (16, 20, 18))
    d = ImageDraw.Draw(im)
    for k, p in enumerate(pics):
        x, y = k % 3 * CELL_W, k // 3 * CELL_H
        y_, m = months[k]
        label = calendar.month_abbr[m].upper() + (f" {y_}" if k == 0 or m == 1 else "")
        if p is None:
            d.rectangle([x, y, x + CELL_W - 1, y + CELL_H - 1], fill=(36, 40, 38))
            d.text((x + CELL_W // 2, y + CELL_H // 2), "NO PICTURE", font=_font(12), fill=(130, 140, 130),
                   anchor="mm")
        else:
            im.paste(_cover(p, CELL_W, CELL_H, 0.3), (x, y))
        tw = d.textlength(label, font=_font(13))
        d.rectangle([x, y + CELL_H - 18, x + tw + 9, y + CELL_H - 1], fill=(16, 20, 18))
        d.text((x + 5, y + CELL_H - 16), label, font=_font(13), fill=(236, 240, 228))
    for k in range(1, 3):
        d.line([(k * CELL_W - 1, 0), (k * CELL_W - 1, 4 * CELL_H - 1)], fill=(16, 20, 18), width=2)
    for k in range(1, 4):
        d.line([(0, k * CELL_H - 1), (AREA_W, k * CELL_H - 1)], fill=(16, 20, 18), width=2)
    draw_curve(d, months, rows, today, 4 * CELL_H, AREA_H - 1)
    return im


# ---- the source --------------------------------------------------------------------------------------------
def _clean_desc(s: str) -> str:
    s = re.sub(r"\s+", " ", s or "").strip().rstrip(".")
    s = re.sub(r"^NEON Site - D\d\d \(([^)]*)\) ", r"NEON \1 site: ", s)
    return s


def _when_local(t: int, utc_offset: float) -> str:
    d = dt.datetime.fromtimestamp(t + utc_offset * 3600, dt.timezone.utc)
    h = d.hour % 12 or 12
    return f"{d:%b} {d.day}, {h}:{d:%M} {'AM' if d.hour < 12 else 'PM'} LOCAL".upper()


def _elev_line(m: int | None) -> str:
    if m is None:
        return ""
    return f"ELEVATION {round(m * 3.28084):,} FT ({m:,} M)"


class Seasons(Source):
    name = "seasons"
    title = "SEASONS"

    def __init__(self):
        self.sites = [Site(*s) for s in SITES]
        self.slots, self.kind, self.site_of, counts = [], [], [], {}
        for k, _, _ in GROUPS:
            for si, s in enumerate(self.sites):
                if s.group != k:
                    continue
                for kind in (("now", "year") if s.year else ("now",)):
                    self.slots.append(f"{s.id}:{kind}")
                    self.kind.append(kind)
                    self.site_of.append(si)
                    counts[k] = counts.get(k, 0) + 1
        self.groups, first = [], 0
        for k, name, colour in GROUPS:
            if counts.get(k):
                self.groups.append((name, colour, first, counts[k]))
                first += counts[k]
        self.group_of = [next(gi for gi, (_, _, f, n) in enumerate(self.groups) if f <= i < f + n)
                         for i in range(len(self.slots))]
        self.state_p = CACHE / "seasons" / "latest.json"
        self.state_p.parent.mkdir(parents=True, exist_ok=True)
        try:
            self.state = json.loads(self.state_p.read_text())
        except (OSError, ValueError):
            self.state = {}
        self.meta_at = 0.0
        self.rois: dict[str, list[dict]] = {}
        self.gcc: dict[str, tuple[float, list[Row]]] = {}
        self.cur = 0

    def _save(self):
        self.state_p.write_text(json.dumps(self.state, indent=0))

    # ---- relay hooks ---------------------------------------------------------------------------------------
    def interval(self, i, on_screen):
        if self.kind[i] == "year":
            return 6 * 3600
        return ON_SCREEN if on_screen else OTHERS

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

    async def tick(self, f: Fetcher):
        await self._meta(f)

    # ---- lists ---------------------------------------------------------------------------------------------
    async def _meta(self, f: Fetcher):
        if self.meta_at and time.time() - self.meta_at < 3600:
            return
        cams = await f.json(f"{PC}/api/cameras/", LIST_AGE, format="json", active="true", limit=2000)
        by = {c["Sitename"]: c for c in cams.get("results", [])}
        for s in self.sites:
            c = by.get(s.id)
            if not c:
                picrelay.log.info("%s: not in the camera list", s.id)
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

    async def _text(self, f: Fetcher, url: str, max_age: float) -> str | None:
        try:
            body, _ = await f.get(url, max_age)
            return body.decode("utf-8", "replace")
        except Exception as exc:
            picrelay.log.info("%s: %s", url, exc)
            return None

    async def _tail(self, f: Fetcher, url: str) -> str | None:
        """The last TAIL bytes of a greenness file, at most once a day (kept on disk like the Fetcher's cache)."""
        p = f.dir / ("tail-" + hashlib.sha1(url.encode()).hexdigest()[:16] + ".csv")
        if p.exists() and time.time() - p.stat().st_mtime < YEAR_AGE:
            return p.read_text(encoding="utf-8", errors="replace")
        try:
            r = await f.http.get(url, timeout=40, headers={"User-Agent": UA, "Range": f"bytes=-{TAIL}",
                                                            "Accept-Encoding": "identity"})
            if r.status_code in (200, 206):
                p.write_text(r.text, encoding="utf-8")
                return r.text
            picrelay.log.info("%s: HTTP %d", url, r.status_code)
        except Exception as exc:
            picrelay.log.info("%s: %s", url, exc)
        return p.read_text(encoding="utf-8", errors="replace") if p.exists() else None

    async def _greenness(self, f: Fetcher, s: Site) -> list[Row]:
        """The past year and a half of 3-day rows: the newest current ROI of the site's own vegetation type (any
        type when it has none), plus the ROI before it when the newest one started less than a year ago."""
        got = self.gcc.get(s.id)
        if got and time.time() - got[0] < 3600:
            return got[1]
        cutoff = (dt.date.today() - dt.timedelta(days=400)).isoformat()
        rois = [r for r in self.rois.get(s.id, []) if (r.get("last_date") or "") >= cutoff
                and r.get("three_day_summary")]
        own = [r for r in rois if r.get("roitype") == s.veg] or rois
        own.sort(key=lambda r: r.get("first_date") or "", reverse=True)
        use = own[:1]
        if use and (use[0].get("first_date") or "") > (dt.date.today() - dt.timedelta(days=365)).isoformat():
            use += [r for r in own[1:] if r.get("roitype") == use[0].get("roitype")][:1]
        rows: dict[dt.date, Row] = {}
        for r in reversed(use):   # the older ROI first, so the newer one wins where they overlap
            text = await self._tail(f, r["three_day_summary"])
            for row in parse_gcc(text or ""):
                rows[row.day] = row
        out = [rows[k] for k in sorted(rows)]
        self.gcc[s.id] = (time.time(), out)
        return out

    # ---- latest daylight picture --------------------------------------------------------------------------
    async def _try_files(self, f: Fetcher, s: Site, names: list[str], after: int, tries: int = 3):
        """The newest daylight picture among names (newest first): (name, taken, image) or None."""
        n = 0
        for name in names:
            t = file_time(name, s.utc)
            if t is None or t <= after:
                continue
            if n >= tries:
                break
            n += 1
            try:
                im, _, _ = await f.image(archive_url(s.id, name), KEEP)
            except Exception as exc:
                picrelay.log.info("%s: %s", name, exc)
                continue
            if looks_daylit(im):
                return name, t, im
            picrelay.log.info("%s: not a daylight picture", name)
        return None

    async def _latest(self, f: Fetcher, s: Site):
        """{src, file, taken}: the newest daylight picture. Today's pictures only show up as /data/latest/<site>.jpg
        (the day pages are filled in the next day), so that file is asked for while the sun is up and a daylight
        copy is kept on disk. With nothing kept (a first start at night), the day pages are looked through."""
        st = self.state.get(s.id) or {}
        now = time.time()
        have = bool(st.get("taken"))
        if have and not daylight_between(s.lat, s.lon, max(st.get("checked", 0), st["taken"]), now):
            st["checked"] = now          # the sun has not been up since: nothing new can exist
            return st
        today = dt.datetime.fromtimestamp(now + s.utc * 3600, dt.timezone.utc).date()
        try:
            body, meta = await f.get(f"{PC}/data/latest/{s.id}.jpg", 10 * 60)
            t = int(meta.get("last_modified") or 0)
            if t > st.get("taken", 0) and sun_elevation(s.lat, s.lon, t) >= sun_threshold(day_max_sun(
                    s.lat, s.lon, dt.datetime.fromtimestamp(t + s.utc * 3600, dt.timezone.utc).date(), s.utc)):
                im = Image.open(io.BytesIO(body))
                im.load()
                if looks_daylit(im):
                    self._kept(s).write_bytes(body)
                    st = {"src": "latest", "file": "", "taken": t}
                    have = True
        except Exception as exc:
            picrelay.log.info("%s latest: %s", s.id, exc)
        if not have:
            found, looked = None, 0
            for back in range(1, 41):
                day = today - dt.timedelta(days=back)
                top = day_max_sun(s.lat, s.lon, day, s.utc)
                if top < 1.5:
                    continue          # polar night: no daylight that day
                looked += 1
                if looked > 3:
                    break
                url = f"{PC}/webcam/browse/{s.id}/{day:%Y/%m/%d}/"
                page = await self._text(f, url, 6 * 3600 if back == 1 else KEEP)
                if not page:
                    continue
                need = sun_threshold(top)
                names = [n for n in reversed(browse_files(page, s.id))
                         if sun_elevation(s.lat, s.lon, file_time(n, s.utc) or 0) >= need]
                found = await self._try_files(f, s, names, 0)
                if found:
                    break
            if not found:
                # Last resort: the newest midday picture in the greenness file.
                rows = await self._greenness(f, s)
                found = await self._try_files(f, s, [r.midday for r in reversed(rows) if r.midday][:6], 0)
            if found:
                st = {"src": "archive", "file": found[0], "taken": found[1]}
        if st.get("taken"):
            st["checked"] = now
            self.state[s.id] = st
            self._save()
            return st
        return None

    def _kept(self, s: Site):
        d = CACHE / "seasons" / "kept"
        d.mkdir(parents=True, exist_ok=True)
        return d / (re.sub(r"[^\w.-]", "_", s.id) + ".jpg")

    async def _image(self, f: Fetcher, s: Site, st: dict) -> Image.Image:
        if st.get("src") == "latest":
            im = Image.open(self._kept(s))
            im.load()
            return im
        im, _, _ = await f.image(archive_url(s.id, st["file"]), KEEP)
        return im

    # ---- fetch ---------------------------------------------------------------------------------------------
    async def fetch(self, f: Fetcher, i: int):
        await self._meta(f)
        s = self.sites[self.site_of[i]]
        if not s.lat and not s.lon:
            return None
        if self.kind[i] == "year":
            return await self._year(f, s)
        st = await self._latest(f, s)
        if not st:
            return None
        im = await self._image(f, s, st)
        now_local = dt.datetime.fromtimestamp(time.time() + s.utc * 3600, dt.timezone.utc).date()
        rows = await self._greenness(f, s)
        polar = day_max_sun(s.lat, s.lon, now_local, s.utc) < 1.5
        season = season_words(s.lat, now_local, s.veg, gcc_state(rows, now_local), polar)
        subs = [s.place, VEG.get(s.veg, ""), _elev_line(s.elev), season, f"PHOTO {_when_local(st['taken'], s.utc)}"]
        body = s.desc + (f". The camera faces {s.facing}." if s.facing and s.facing not in ("UP", "None") else ".")
        if s.ack:
            body += " " + s.ack
        return Shot(im, f"{s.id}-{st['taken']}", s.name, s.place, taken=int(st["taken"]), style="A", stale_after=STALE,
                    title=s.name, subs=[x for x in subs if x], body=body, credit=CREDIT, max_crop=0.22,
                    crop=(0, OVERLAY, 1, 1))

    async def _year(self, f: Fetcher, s: Site):
        rows = await self._greenness(f, s)
        if not rows:
            return None
        today = dt.datetime.fromtimestamp(time.time() + s.utc * 3600, dt.timezone.utc).date()
        months = year_months(today)
        picks = pick_monthly(rows, today)
        pics = []
        for r in picks:
            im = None
            if r:
                try:
                    im, _, _ = await f.image(archive_url(s.id, r.midday), KEEP)
                except Exception as exc:
                    picrelay.log.info("%s: %s", r.midday, exc)
            pics.append(im)
        if sum(p is not None for p in pics) < 8:
            picrelay.log.info("%s: only %d monthly pictures", s.id, sum(p is not None for p in pics))
            return None
        pic = compose_year(pics, months, rows, today)
        key = "year-" + hashlib.sha1(("|".join(r.midday if r else "-" for r in picks)
                                      + str(rows[-1].day)).encode()).hexdigest()[:16]
        y0, m0 = months[0]
        span = f"{calendar.month_abbr[m0]} {y0} TO {calendar.month_abbr[today.month]} {today.year}".upper()
        g = [r for r in rows if r.gcc is not None and (today - r.day).days <= 365]
        subs = [s.place, span]
        if g:
            top = max(g, key=lambda r: r.gcc)
            subs.append(f"GREENEST AROUND {calendar.month_abbr[top.day.month].upper()} {top.day.day}")
        subs.append(season_words(s.lat, today, s.veg, gcc_state(rows, today)))
        body = ("One midday picture from each month of the past year, oldest at the top left, this month at the "
                "bottom right. The curve below is greenness, the green share of the camera's view as the PhenoCam "
                "Network measures it every three days.")
        taken = max((file_time(r.midday, s.utc) or 0) for r in picks if r)
        return Shot(pic, key, f"{s.name} YEAR", span[:30], taken=taken, style="P", title=f"{s.name}, THE YEAR",
                    subs=subs, body=body, credit=CREDIT, age_line=False, max_crop=0.0, linear=False)


def main():
    picrelay.run_main(Seasons())


if __name__ == "__main__":
    main()
