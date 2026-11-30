"""Feeds the Mars Postcards firmware (marspostcards.yaml) through the shared picture relay (picrelay.py): the newest
raw pictures from NASA's Perseverance and Curiosity rovers, grouped by camera, and a map of where each rover is.

  Perseverance  mars.nasa.gov/rss/api/?feed=raw_images&category=mars2020 (the raw image site's JSON feed), one
                query per camera group: search=|MCZ_LEFT|MCZ_RIGHT ..., extended=sample_type::full, order=sol desc.
                Fields used: imageid, sol, camera.instrument, sample_type, extended.dimension and subframeRect,
                date_taken_utc, date_taken_mars (the rover's local mean solar time), date_received, credit,
                image_files.large (the 1200 px JPEG).
  Curiosity     mars.nasa.gov/api/v1/raw_image_items/?condition_1=msl:mission&condition_2=<INSTRUMENTS>:instrument:in
                &extended=thumbnail::sample_type::noteq. Fields used: imageid, sol, instrument, extended.sample_type,
                date_taken, date_received, image_credit, url. Curiosity's feed has no local time, so it is worked out
                from date_taken with the Mars24 formulas at the landing site's longitude (137.4417 E); checked
                against the sol numbers in the feed.
  Maps          the MMGIS layers behind NASA's "Where is the rover" pages, no key: mars.nasa.gov/mmgis-maps/
                {M20,MSL}/Layers/json/{M20,MSL}_traverse.json (drive lines) and _waypoints.json (end-of-drive
                positions with sol, elevation and total distance). Drawn on this PC.

Picking pictures, per group: the newest listing pages (up to three of 100, until three sols are covered), full
frames only (no thumbnails, downsampled or tiny frames, nothing under 800 px wide or with an odd shape), one copy
of each exposure (the colour product when the feed has both), and a preference for frames that cover the whole
sensor. Candidates are downloaded in order of that score and looked at: frames that are mostly black, washed out
or flat (calibration and dark frames) are dropped, grey frames wait behind colour ones in the colour groups, and
a frame too close in time (one burst) or too alike in a 16 x 16 thumbnail to one already picked is skipped.
Downloads are capped per pass and cached for good (an image never changes); cache files older than two weeks
are deleted once a day.

Each group's listing is asked for at most every 30 minutes (older pages every 3 hours, the maps every 6 hours);
new sols arrive about once a day.

Credits: NASA/JPL-Caltech, with ASU (Mastcam-Z), MSSS (Curiosity Mastcam and MAHLI), LANL/CNES (SuperCam and
ChemCam) as the feeds give them. NASA raw images are public domain.

Run: uv run python -m sensecap.marspostcards [--host sensecap-marspostcards.local] [--print] [--once [--save DIR]]
"""
from __future__ import annotations

import asyncio
import datetime as dt
import hashlib
import math
import re
import time
from dataclasses import dataclass

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

from . import picrelay
from .picrelay import AREA_H, AREA_W, Fetcher, Shot, Source

M2020 = "https://mars.nasa.gov/rss/api/"
MSL = "https://mars.nasa.gov/api/v1/raw_image_items/"
MMGIS = "https://mars.nasa.gov/mmgis-maps"

LISTING_AGE = 1800        # seconds between asks for a group's newest page
OLDER_PAGES_AGE = 3 * 3600
MAP_AGE = 6 * 3600
KEEP = 10 ** 9            # an image file never changes: keep it

# Rovers: short name for the strip, full name, landing longitude (east) that local time is reckoned at, and the
# Mars sol date (MSD) count the rover's sol 0 starts from (sol = floor(MSD + lon/360) - K).
ROVERS = {
    "m2020": ("PERCY", "PERSEVERANCE", 77.45088, 52304, "Jezero crater"),
    "msl": ("CURIOSITY", "CURIOSITY", 137.4417, 49269, "Gale crater"),
}

# Camera in plain words for each instrument code.
CAMS = {
    "MCZ_LEFT": "MASTCAM-Z LEFT", "MCZ_RIGHT": "MASTCAM-Z RIGHT",
    "NAVCAM_LEFT": "NAVCAM LEFT", "NAVCAM_RIGHT": "NAVCAM RIGHT",
    "FRONT_HAZCAM_LEFT_A": "FRONT HAZCAM LEFT", "FRONT_HAZCAM_RIGHT_A": "FRONT HAZCAM RIGHT",
    "REAR_HAZCAM_LEFT": "REAR HAZCAM LEFT", "REAR_HAZCAM_RIGHT": "REAR HAZCAM RIGHT",
    "SUPERCAM_RMI": "SUPERCAM MICRO-IMAGER", "SHERLOC_WATSON": "WATSON CLOSE-UP CAMERA",
    "MAST_LEFT": "MASTCAM LEFT, 34 MM", "MAST_RIGHT": "MASTCAM RIGHT, 100 MM",
    "NAV_LEFT_B": "NAVCAM LEFT", "NAV_RIGHT_B": "NAVCAM RIGHT",
    "FHAZ_LEFT_B": "FRONT HAZCAM LEFT", "FHAZ_RIGHT_B": "FRONT HAZCAM RIGHT",
    "RHAZ_LEFT_B": "REAR HAZCAM LEFT", "RHAZ_RIGHT_B": "REAR HAZCAM RIGHT",
    "CHEMCAM_RMI": "CHEMCAM MICRO-IMAGER", "MAHLI": "MAHLI HAND LENS CAMERA",
}


@dataclass
class Group:
    key: str
    name: str             # picker name (17 characters fit)
    colour: int
    rover: str            # "m2020", "msl" or "map"
    query: str            # m2020: the search string; msl: instruments for condition_2
    n: int                # slots
    colour_first: bool    # grey frames only when there are not enough colour ones
    about: str            # the camera in a sentence or two, for the card


GROUPS = [
    Group("pmcz", "PERCY MASTCAM-Z", 0xE07A3C, "m2020", "|MCZ_LEFT|MCZ_RIGHT", 6, True,
          "Mastcam-Z is the pair of zoom color cameras on Perseverance's mast, its main eyes for scenery and "
          "for choosing rock targets."),
    Group("pnav", "PERCY NAVCAM", 0xD9A45A, "m2020", "|NAVCAM_LEFT|NAVCAM_RIGHT", 4, True,
          "The navigation cameras on Perseverance's mast take wide views for planning drives and for "
          "the end-of-drive panoramas."),
    Group("phaz", "PERCY HAZCAMS", 0xB8654A, "m2020",
          "|FRONT_HAZCAM_LEFT_A|FRONT_HAZCAM_RIGHT_A|REAR_HAZCAM_LEFT|REAR_HAZCAM_RIGHT", 3, False,
          "The hazard cameras sit low on Perseverance's body, front and back, with fisheye views of the "
          "ground the wheels and the arm work on."),
    Group("pscam", "PERCY SUPERCAM", 0xE8C15A, "m2020", "|SUPERCAM_RMI", 3, True,
          "SuperCam's Remote Micro-Imager is a telescope camera on the mast. It shows the small spots, "
          "metres away, that SuperCam's laser studies."),
    Group("pwat", "PERCY WATSON", 0xC98A6A, "m2020", "|SHERLOC_WATSON", 3, True,
          "WATSON, part of SHERLOC on the robotic arm, takes color close-ups of rock surfaces from a few "
          "centimetres away, and sometimes of the rover itself."),
    Group("cmast", "CURIOSITY MASTCAM", 0x4F9FD8, "msl", "MAST_LEFT,MAST_RIGHT", 6, True,
          "Mastcam is Curiosity's pair of color science cameras on the mast: a 34 mm lens on the left and a "
          "100 mm telephoto on the right."),
    Group("cnav", "CURIOSITY NAVCAM", 0x7FB7C9, "msl", "NAV_LEFT_B,NAV_RIGHT_B", 4, False,
          "The black-and-white navigation cameras on Curiosity's mast take wide views for planning drives."),
    Group("chaz", "CURIOSITY HAZCAMS", 0x5C8AA8, "msl", "FHAZ_LEFT_B,FHAZ_RIGHT_B,RHAZ_LEFT_B,RHAZ_RIGHT_B", 3,
          False,
          "The black-and-white hazard cameras sit low on Curiosity's body, front and back, with fisheye "
          "views of the ground around the wheels and the arm."),
    Group("cccam", "CURIOSITY CHEMCAM", 0x9CC3E0, "msl", "CHEMCAM_RMI", 3, False,
          "ChemCam's Remote Micro-Imager is a black-and-white telescope camera on the mast. It shows the "
          "small spots that ChemCam's laser zaps to read what the rock is made of."),
    Group("cmahli", "CURIOSITY MAHLI", 0x6FA88E, "msl", "MAHLI", 3, True,
          "MAHLI, the Mars Hand Lens Imager on Curiosity's arm, takes color close-ups of rock and sand "
          "grains, and the rover's selfies."),
    Group("map", "WHERE THEY ARE", 0xD8D2C4, "map", "", 2, False, ""),
]
SLOTS = [f"{g.key}{k}" for g in GROUPS for k in range(g.n)]
FIRST = [sum(x.n for x in GROUPS[:gi]) for gi in range(len(GROUPS))]
GROUP_OF = [gi for gi, g in enumerate(GROUPS) for _ in range(g.n)]


# ---- Mars time (Mars24, Allison and McEwen 2000) -------------------------------------------------------
def msd(unix: float) -> float:
    """Mars sol date for a unix time (TT - UTC taken as 69.184 s)."""
    jd_tt = unix / 86400 + 2440587.5 + 69.184 / 86400
    return (jd_tt - 2451545.0 - 4.5) / 1.0274912517 + 44796.0 - 0.0009626


def lmst(unix: float, lon_east: float) -> str:
    """Local mean solar time, "HH:MM", at a longitude."""
    h = (msd(unix) + lon_east / 360) % 1 * 24
    m = int(round(h * 60)) % 1440
    return f"{m // 60:02d}:{m % 60:02d}"


def sol_of(unix: float, rover: str) -> int:
    _, _, lon, k, _ = ROVERS[rover]
    return math.floor(msd(unix) + lon / 360) - k


def sol_noon(sol: int, rover: str) -> int:
    """Unix time of local noon on a rover's sol."""
    _, _, lon, k, _ = ROVERS[rover]
    m = sol + k + 0.5 - lon / 360
    jd_tt = (m - 44796.0 + 0.0009626) * 1.0274912517 + 4.5 + 2451545.0
    return int((jd_tt - 2440587.5 - 69.184 / 86400) * 86400)


def _iso(s: str) -> int:
    d = dt.datetime.fromisoformat(s.replace("Z", "+00:00"))
    return int((d if d.tzinfo else d.replace(tzinfo=dt.timezone.utc)).timestamp())


# ---- one raw image, from either feed --------------------------------------------------------------------
@dataclass
class Pic:
    id: str
    rover: str
    inst: str
    sol: int
    taken: int
    received: int
    lmst: str
    url: str
    w: int = 0            # 0 when the feed does not say (Curiosity): known after download
    h: int = 0
    cover: float = 1.0    # share of the sensor the frame covers (Perseverance), 1 when unknown
    colour: bool | None = None   # the feed's hint; the pixels decide
    credit: str = ""
    exposure: str = ""    # same exposure, other product: one key
    seq: str = ""         # the imaging sequence (one mosaic or burst), for variety
    bayer: bool = False   # a raw colour mosaic sent as grey: binned 2 x 2 into colour on this PC


def sequence(iid: str) -> str:
    """The sequence id inside an image id: ZCAM10058, NCAM00500, CCAM07084, ...; MSSS ids (Curiosity Mastcam,
    MAHLI) carry it after the sol and camera: 5086MR110323 020 2602675 C00."""
    m = re.match(r"^\d{4}(M[LRH])(\d{6})", iid)
    if m:
        return m.group(1)[:1] + m.group(2)
    m = re.search(r"([A-Z]{4}\d{5})", iid)
    return m.group(1) if m else iid


def _nums(s) -> list[int]:
    return [int(v) for v in re.findall(r"-?\d+", str(s or ""))]


def m2020_pic(x: dict) -> Pic | None:
    """A Perseverance feed item as a Pic, or None for thumbnails and things that are not pictures."""
    if (x.get("sample_type") or "").lower() != "full":
        return None
    inst = (x.get("camera") or {}).get("instrument", "")
    ext = x.get("extended") or {}
    dims = _nums(ext.get("dimension"))
    if len(dims) < 2:
        return None
    w, h = dims[:2]
    sub = _nums(ext.get("subframeRect"))
    sensor = {"NAVCAM": (5120, 3840), "HAZCAM": (5120, 3840), "MCZ": (1648, 1200), "WATSON": (1648, 1200),
              "SUPERCAM": (2048, 2048)}
    full = next((v for k, v in sensor.items() if k in inst), None)
    cover = 1.0
    if full and len(sub) >= 4:
        cover = min(1.0, (sub[2] * sub[3]) / (full[0] * full[1]))
    m = re.search(r"M(\d\d):(\d\d)", x.get("date_taken_mars") or "")
    taken = _iso(x["date_taken_utc"])
    iid = x.get("imageid", "")
    parts = iid.split("_")
    product = parts[3][-3:] if len(parts) > 3 else ""
    # The same exposure comes as a raw (ECM, grey Bayer mosaic) and a colour (EBY) product, and often as both eyes.
    exposure = f"{inst.split('_')[0]}:{parts[2] if len(parts) > 2 else iid}:{parts[4] if len(parts) > 4 else ''}"
    files = x.get("image_files") or {}
    url = files.get("large") or files.get("full_res") or ""
    if not url:
        return None
    return Pic(iid, "m2020", inst, int(x["sol"]), taken, _iso(x.get("date_received") or x["date_taken_utc"]),
               f"{m.group(1)}:{m.group(2)}" if m else lmst(taken, ROVERS["m2020"][2]), url, w, h, cover,
               True if product == "EBY" else None, x.get("credit") or "NASA/JPL-Caltech", exposure, sequence(iid))


def msl_pic(x: dict) -> Pic | None:
    """A Curiosity feed item as a Pic, or None for thumbnails and downsampled copies."""
    st = ((x.get("extended") or {}).get("sample_type") or "").lower()
    if st not in ("full", "subframe") or x.get("is_thumbnail"):
        return None
    url = x.get("https_url") or x.get("url") or ""
    if not url or not x.get("date_taken"):
        return None
    taken = _iso(x["date_taken"])
    inst = x.get("instrument", "")
    colour = False if inst.startswith(("NAV", "FHAZ", "RHAZ", "CHEMCAM")) else None
    iid = x.get("imageid", "")
    # MSSS cameras send each frame as a raw Bayer mosaic (C00), and some also as a decoded colour JPEG (E01).
    bayer = inst.startswith(("MAST", "MAHLI")) and bool(re.search(r"C00_", iid))
    if re.search(r"E01_", iid):
        colour = True
    return Pic(iid, "msl", inst, int(x["sol"]), taken, _iso(x.get("date_received") or x["date_taken"]),
               lmst(taken, ROVERS["msl"][2]), url, colour=colour, credit=x.get("image_credit") or "NASA/JPL-Caltech",
               exposure=f"{inst}:{iid[:22]}", seq=sequence(iid), bayer=bayer)


def candidates(pics: list[Pic]) -> list[Pic]:
    """Hard rules and one product per exposure, then the order to look at them in: the best frame of each
    imaging sequence first (newer sols and better frames first), then the second best of each, and so on."""
    keep: dict[str, Pic] = {}
    for p in pics:
        if p.w and (p.w < 800 or p.h < 400 or not 0.6 <= p.w / p.h <= 2.2):
            continue
        old = keep.get(p.exposure)
        # Prefer the colour product, then the left eye, then the bigger frame.
        rank = (p.colour is True, "LEFT" in p.inst, p.w * p.h)
        if not old or rank > (old.colour is True, "LEFT" in old.inst, old.w * old.h):
            keep[p.exposure] = p
    sols = sorted({p.sol for p in keep.values()}, reverse=True)
    age = {s: i for i, s in enumerate(sols)}

    def score(p: Pic) -> float:
        s = 1.0 if (p.colour is True or p.bayer) else 0.0
        s += 1.0 if p.cover >= 0.9 else (0.5 if p.cover >= 0.45 else 0.0)
        if p.w:
            s += 0.5 if 1.1 <= p.w / p.h <= 1.6 else 0.0
            s += 0.5 if p.w >= 1200 else 0.0
        return s - 0.6 * age[p.sol]

    by_seq: dict[str, list[Pic]] = {}
    for p in sorted(keep.values(), key=lambda p: (score(p), p.taken), reverse=True):
        by_seq.setdefault(f"{p.sol}:{p.seq}", []).append(p)
    out = []
    for rank in range(max((len(v) for v in by_seq.values()), default=0)):
        out += [v[rank] for v in by_seq.values() if rank < len(v)]
    return out


def debayer(im: Image.Image) -> Image.Image:
    """A raw RGGB mosaic sent as a grey JPEG, binned 2 x 2 into a colour picture of half the size. Left alone
    when the four phases look alike (not a mosaic after all)."""
    a = np.asarray(im.convert("L"), dtype=np.float32)
    h, w = a.shape[0] // 2 * 2, a.shape[1] // 2 * 2
    a = a[:h, :w]
    r, g1, g2, b = a[0::2, 0::2], a[0::2, 1::2], a[1::2, 0::2], a[1::2, 1::2]
    m = max(float(a.mean()), 1.0)
    if abs(float(r.mean()) - float(b.mean())) / m < 0.06:
        return im
    rgb = np.stack([r, (g1 + g2) / 2, b], axis=2)
    rgb *= 255 / max(float(np.percentile(rgb, 99.7)), 1.0)
    return Image.fromarray(np.clip(rgb, 0, 255).astype(np.uint8))


# ---- looking at a picture -------------------------------------------------------------------------------
@dataclass
class Look:
    ok: bool              # not mostly black, washed out or flat
    colour: bool
    thumb: np.ndarray     # 16 x 16 normalised grey, for likeness
    w: int                # the frame as sent (before any debayering)
    h: int


def look(im: Image.Image, size: tuple[int, int] | None = None) -> Look:
    w, h = size or im.size
    small = np.asarray(im.convert("RGB").resize((64, 64), Image.BILINEAR), dtype=np.float32)
    grey = small @ np.array([0.299, 0.587, 0.114], dtype=np.float32)
    dark = float((grey < 18).mean())
    mean, std = float(grey.mean()), float(grey.std())
    chroma = float((small.max(axis=2) - small.min(axis=2)).mean())
    # Likeness from the middle 60 %, so the round field of the micro-imagers or a vignette does not make all
    # frames look the same.
    t = np.asarray(Image.fromarray(grey[13:51, 13:51].astype(np.uint8)).resize((16, 16), Image.BILINEAR),
                   dtype=np.float32)
    t = (t - t.mean()) / max(float(t.std()), 1.0)
    # Fine detail in the middle: sky and sun frames, flats and out-of-focus frames have almost none.
    g = im.convert("L").resize((128, 128), Image.BILINEAR)
    a, b = np.asarray(g, dtype=np.float32), np.asarray(g.filter(ImageFilter.GaussianBlur(2)), dtype=np.float32)
    detail = float(np.abs(a[19:109, 19:109] - b[19:109, 19:109]).mean())
    ok = dark < 0.5 and 22 < mean < 238 and std > 7 and detail > 1.5
    return Look(ok, chroma > 7, t, w, h)


def alike(a: np.ndarray, b: np.ndarray) -> bool:
    return float(np.abs(a - b).mean()) < 0.4


def choose(cands: list[Pic], looks: dict[str, Look], n: int, colour_first: bool, burst: int = 90) -> list[Pic]:
    """Up to n pictures from candidates already looked at (in their order), newest first. First one per imaging
    sequence, then more from the same sequences; never two taken within `burst` seconds or alike. In the colour
    groups grey frames only fill what colour ones cannot."""
    picked: list[Pic] = []

    def fits(p: Pic, lk: Look) -> bool:
        return all(abs(q.taken - p.taken) >= burst and not alike(looks[q.id].thumb, lk.thumb) for q in picked)

    usable = []
    for p in cands:
        lk = looks.get(p.id)
        if lk and lk.ok and lk.w >= 800 and lk.h >= 400 and 0.6 <= lk.w / lk.h <= 2.2:
            usable.append((p, lk))
    tiers = [[x for x in usable if x[1].colour], [x for x in usable if not x[1].colour]] if colour_first else [usable]
    for tier in tiers:
        for one_per_seq in (True, False):
            for p, lk in tier:
                if len(picked) >= n:
                    break
                if p in picked or (one_per_seq and any(q.seq == p.seq and q.sol == p.sol for q in picked)):
                    continue
                if fits(p, lk):
                    picked.append(p)
    return sorted(picked, key=lambda p: p.taken, reverse=True)


# ---- traverse maps --------------------------------------------------------------------------------------
MARS_R = 3389.5   # km

_FONTS: dict[int, ImageFont.ImageFont] = {}


def _font(size: int):
    if size not in _FONTS:
        try:
            _FONTS[size] = ImageFont.load_default(size=size)
        except TypeError:
            _FONTS[size] = ImageFont.load_default()
    return _FONTS[size]


def _lines(geo: dict) -> list[list[tuple[float, float]]]:
    out = []
    for f in geo.get("features") or []:
        g = f.get("geometry") or {}
        cs = g.get("coordinates") or []
        if g.get("type") == "LineString":
            out.append([(c[0], c[1]) for c in cs])
        elif g.get("type") == "MultiLineString":
            out += [[(c[0], c[1]) for c in part] for part in cs]
    return [ln for ln in out if len(ln) >= 2]


def draw_map(rover: str, traverse: dict, waypoints: dict, recent_sols: int = 60) -> tuple[Image.Image, dict]:
    """The whole drive as a line from dim to bright with where the rover is now, a close-up of the last
    `recent_sols` sols in the emptiest corner, a scale bar, and the elevation along the drive below. Returns the
    picture and facts for the card."""
    short, full, _, _, place = ROVERS[rover]
    lines = _lines(traverse)
    # Waypoints with no total distance are re-localisations at the same spot: positions only.
    wps = [f["properties"] for f in waypoints.get("features") or []
           if (f.get("properties") or {}).get("lon") is not None and (f["properties"].get("dist_total_m") or 0) > 0]
    wps.sort(key=lambda p: p["dist_total_m"])
    last = wps[-1]
    lat0 = math.radians(last["lat"])

    def km(lon, lat):
        return (math.radians(lon - last["lon"]) * math.cos(lat0) * MARS_R, math.radians(lat - last["lat"]) * MARS_R)

    W, H = AREA_W, AREA_H
    bg, ink, dim, grid = (22, 16, 14), (236, 226, 210), (150, 132, 118), (36, 28, 25)
    im = Image.new("RGB", (W, H), bg)
    d = ImageDraw.Draw(im)
    prof_h = 92
    box = (16, 38, W - 16, H - prof_h - 34)          # the map
    pts = [km(*p) for ln in lines for p in ln] + [km(p["lon"], p["lat"]) for p in wps]

    def frame(points, rect, pad=0.06):
        xs, ys = [p[0] for p in points], [p[1] for p in points]
        bw, bh = rect[2] - rect[0], rect[3] - rect[1]
        span = max(max(xs) - min(xs), (max(ys) - min(ys)) * bw / bh, 1e-3) * (1 + 2 * pad)
        sc = bw / span
        cx, cy = (max(xs) + min(xs)) / 2, (max(ys) + min(ys)) / 2
        return lambda x, y: ((rect[0] + rect[2]) / 2 + (x - cx) * sc, (rect[1] + rect[3]) / 2 - (y - cy) * sc), sc

    to_px, s = frame(pts, box, 0.03)

    def xy(lon, lat):
        return to_px(*km(lon, lat))

    # A faint grid, so the scale reads at a glance.
    step = next(v for v in (0.5, 1, 2, 5, 10, 20) if v * s >= 40)
    x0, y0 = to_px(0, 0)
    for k in range(-60, 61):
        X, Y = x0 + k * step * s, y0 + k * step * s
        if box[0] <= X <= box[2]:
            d.line([(X, box[1]), (X, box[3])], fill=grid)
        if box[1] <= Y <= box[3]:
            d.line([(box[0], Y), (box[2], Y)], fill=grid)

    def drive(dr, f, width):
        n = len(lines)
        for i, ln in enumerate(lines):
            t = i / max(n - 1, 1)
            dr.line([f(*p) for p in ln], fill=(int(110 + 130 * t), int(52 + 80 * t), int(30 + 20 * t)), width=width,
                    joint="curve")

    drive(d, xy, 3)
    sx, sy = xy(wps[0]["lon"], wps[0]["lat"])
    d.rectangle([sx - 4, sy - 4, sx + 4, sy + 4], outline=ink, width=2)
    lw = d.textlength("LANDED", font=_font(13))
    lx = sx + 9 if sx + 9 + lw < W - 8 else sx - 9 - lw
    d.text((lx, sy - 8), "LANDED", font=_font(13), fill=dim)
    px_, py_ = xy(last["lon"], last["lat"])

    # The close-up of the last sols, in the corner with the least drive in it.
    recent = [p for p in wps if p.get("sol", 0) > last.get("sol", 0) - recent_sols]
    iw, ih = 168, 150
    corners = [(box[0], box[1]), (box[2] - iw, box[1]), (box[0], box[3] - ih), (box[2] - iw, box[3] - ih)]
    drawn = [xy(*p) for ln in lines for p in ln[::3]] + [(px_, py_)] * 50

    def busy(c):
        return sum(c[0] - 12 <= x <= c[0] + iw + 12 and c[1] - 12 <= y <= c[1] + ih + 12 for x, y in drawn)

    ix, iy = min(corners, key=busy)
    if len(recent) >= 2:
        inset = Image.new("RGB", (iw, ih), (30, 22, 19))
        di = ImageDraw.Draw(inset)
        rpts = [km(p["lon"], p["lat"]) for p in recent]
        ipx, isc = frame(rpts + [(rpts[-1][0] + 0.05, rpts[-1][1] + 0.05), (rpts[-1][0] - 0.05, rpts[-1][1] - 0.05)],
                         (10, 24, iw - 10, ih - 22), 0.12)
        drive(di, lambda lon, lat: ipx(*km(lon, lat)), 2)
        for q in rpts:   # the stops (straight lines between them would cut corners the drive did not)
            X, Y = ipx(*q)
            di.ellipse([X - 2, Y - 2, X + 2, Y + 2], fill=(250, 244, 230))
        X, Y = ipx(*rpts[-1])
        di.ellipse([X - 7, Y - 7, X + 7, Y + 7], outline=(255, 255, 255), width=2)
        di.ellipse([X - 3, Y - 3, X + 3, Y + 3], fill=(255, 196, 120))
        di.text((8, 6), f"LAST {recent_sols} SOLS", font=_font(12), fill=ink)
        m = next(v for v in (10, 20, 50, 100, 200, 500, 1000, 2000) if v / 1000 * isc >= 30)
        bl = m / 1000 * isc
        di.line([(10, ih - 10), (10 + bl, ih - 10)], fill=ink, width=2)
        di.text((16 + bl, ih - 17), f"{m} M" if m < 1000 else f"{m // 1000} KM", font=_font(11), fill=dim)
        di.rectangle([0, 0, iw - 1, ih - 1], outline=(90, 72, 62))
        im.paste(inset, (int(ix), int(iy)))
        # A thin leader from the close-up to where the rover is on the big map.
        cxn = min(max(px_, ix), ix + iw)
        cyn = min(max(py_, iy), iy + ih)
        if abs(cxn - px_) + abs(cyn - py_) > 20:
            d.line([(px_, py_), (cxn, cyn)], fill=(90, 72, 62), width=1)
    d.ellipse([px_ - 11, py_ - 11, px_ + 11, py_ + 11], outline=(255, 255, 255), width=2)
    d.ellipse([px_ - 5, py_ - 5, px_ + 5, py_ + 5], fill=(255, 196, 120))

    # Title and scale bar.
    d.text((14, 10), f"{full}, {place.upper()}", font=_font(16), fill=ink)
    d.text((W - 14, 10), f"SOL {last.get('sol')}", font=_font(16), fill=dim, anchor="ra")
    bx, by = box[0] + 2, box[3] + 14
    d.line([(bx, by), (bx + step * s, by)], fill=ink, width=2)
    d.line([(bx, by - 4), (bx, by + 4)], fill=ink, width=2)
    d.line([(bx + step * s, by - 4), (bx + step * s, by + 4)], fill=ink, width=2)
    d.text((bx + step * s + 8, by - 8), f"{step:g} KM, GRID THE SAME", font=_font(12), fill=dim)
    d.text((W - 14, by - 8), "NORTH UP", font=_font(12), fill=dim, anchor="ra")

    # Elevation along the drive.
    el = [(p["dist_total_m"], p["elev_geoid"]) for p in wps if p.get("elev_geoid") not in (None, -9999.0)]
    t0, t1, l0, l1 = H - prof_h + 4, H - 24, 76, W - 14
    d.line([(14, t0 - 10), (W - 14, t0 - 10)], fill=(48, 38, 34))
    if len(el) >= 2:
        dmax = max(e[0] for e in el)
        lo, hi = min(e[1] for e in el), max(e[1] for e in el)
        hi = hi if hi > lo else lo + 1
        pp = [(l0 + (l1 - l0) * e[0] / dmax, t1 - (t1 - t0) * (e[1] - lo) / (hi - lo)) for e in el]
        d.polygon(pp + [(pp[-1][0], t1), (pp[0][0], t1)], fill=(64, 40, 30))
        d.line(pp, fill=(220, 140, 80), width=2)
        d.ellipse([pp[-1][0] - 4, pp[-1][1] - 4, pp[-1][0] + 4, pp[-1][1] + 4], fill=(255, 196, 120))
        d.text((l0 - 8, t0 - 6), f"{hi:,.0f} M", font=_font(12), fill=dim, anchor="ra")
        d.text((l0 - 8, t1 - 8), f"{lo:,.0f} M", font=_font(12), fill=dim, anchor="ra")
        d.text((l0, H - 18), "ELEVATION ALONG THE DRIVE", font=_font(12), fill=dim)
        d.text((W - 14, H - 18), f"{dmax / 1000:.1f} KM DRIVEN", font=_font(12), fill=dim, anchor="ra")
    facts = {"sol": last.get("sol"), "km": last["dist_total_m"] / 1000, "lat": last["lat"], "lon": last["lon"],
             "elev": last.get("elev_geoid"), "recent_sols": recent_sols,
             "recent_m": last["dist_total_m"] - recent[0]["dist_total_m"] if recent else 0}
    return im, facts


# ---- the source -----------------------------------------------------------------------------------------
def _when(t: int) -> str:
    d = dt.datetime.fromtimestamp(t, dt.timezone.utc)
    return f"{d:%b} {d.day} {d.year}, {d:%H:%M} UTC".upper()


def ago(seconds: float) -> str:
    s = max(0, int(seconds))
    if s < 90 * 60:
        return f"{max(1, round(s / 60))} MIN AGO"
    if s < 48 * 3600:
        return f"{round(s / 3600)} H AGO"
    return f"{s // 86400} DAYS AGO"


class MarsPostcards(Source):
    name = "marspostcards"
    title = "MARS POSTCARDS"
    slots = SLOTS
    groups = [(g.name, g.colour, FIRST[gi], g.n) for gi, g in enumerate(GROUPS)]

    def __init__(self):
        self.cur = 0
        self.sel: dict[str, list[Pic]] = {}
        self.sel_at: dict[str, float] = {}
        self.looks: dict[str, Look] = {}
        self.maps: dict[str, tuple[Image.Image, dict, int]] = {}
        self.maps_at = 0.0
        self.received: dict[int, int] = {}      # slot -> when its picture reached Earth
        self.pruned = 0.0
        self.lock = asyncio.Lock()

    # ---- the relay's hooks -----------------------------------------------------------------------------
    def interval(self, i, on_screen):
        return 900 if on_screen else 1800

    def _ring(self, cur):
        g = GROUP_OF[cur]
        first, n = FIRST[g], GROUPS[g].n
        out = [cur]
        for d in range(1, n):
            for j in (first + (cur - first + d) % n, first + (cur - first - d) % n):
                if j not in out:
                    out.append(j)
        return out

    def order(self, cur):
        return self._ring(cur)

    def on_view(self, cur):
        self.cur = cur
        return self._ring(cur)[1:3]

    def card_subs(self, i):
        t = self.received.get(i)
        return [f"REACHED EARTH {ago(time.time() - t)}"] if t else []

    # ---- listings ---------------------------------------------------------------------------------------
    async def _listing(self, f: Fetcher, g: Group) -> list[Pic]:
        """The group's newest 100 frames (every 30 minutes), then whole older sols until three sols are covered:
        Perseverance's feed takes sol=N; Curiosity's takes "sol at most N"."""
        if g.rover == "m2020":
            q = dict(feed="raw_images", category="mars2020", feedtype="json", search=g.query,
                     extended="sample_type::full,")
            d = await f.json(M2020, LISTING_AGE - 60, num="100", page="0", order="sol desc", **q)
            pics = [p for p in map(m2020_pic, d.get("images") or []) if p]
            if not pics:
                return []
            newest = max(p.sol for p in pics)
            for sol in range(newest, newest - 8, -1):
                if len({p.sol for p in pics}) >= 3 or sol < 0:
                    break
                d = await f.json(M2020, OLDER_PAGES_AGE if sol == newest else 4 * OLDER_PAGES_AGE, sol=str(sol), **q)
                pics += [p for p in map(m2020_pic, d.get("images") or []) if p]
        else:
            q = dict(order="sol desc,date_taken desc", per_page="100", page="0", condition_1="msl:mission",
                     condition_2=f"{g.query}:instrument:in", extended="thumbnail::sample_type::noteq")
            d = await f.json(MSL, LISTING_AGE - 60, **q)
            items = d.get("items") or []
            pics = [p for p in map(msl_pic, items) if p]
            for _ in range(2):
                sols = {x["sol"] for x in items if "sol" in x}
                if not sols or len({p.sol for p in pics}) >= 3:
                    break
                d = await f.json(MSL, OLDER_PAGES_AGE, condition_3=f"{min(sols) - 1}:sol:lte", **q)
                items = d.get("items") or []
                pics += [p for p in map(msl_pic, items) if p]
        seen, out = set(), []
        for p in pics:
            if p.id not in seen:
                seen.add(p.id)
                out.append(p)
        return out

    async def _select(self, f: Fetcher, g: Group):
        if time.time() - self.sel_at.get(g.key, 0) < LISTING_AGE - 60 and g.key in self.sel:
            return
        async with self.lock:
            if time.time() - self.sel_at.get(g.key, 0) < LISTING_AGE - 60 and g.key in self.sel:
                return
            self.sel_at[g.key] = time.time()
            self._prune(f)
            cands = candidates(await self._listing(f, g))
            budget = 4 * g.n + 4
            for p in cands:
                if p.id not in self.looks:
                    if budget <= 0:
                        continue
                    budget -= 1
                    try:
                        im, size = await self._load(f, p)
                    except Exception as exc:
                        picrelay.log.info("%s: %s", p.id, exc)
                        continue
                    self.looks[p.id] = look(im, size)
                got = choose(cands, self.looks, g.n, g.colour_first)
                if len(got) >= g.n and (not g.colour_first or all(self.looks[q.id].colour for q in got)):
                    break
            picked = choose(cands, self.looks, g.n, g.colour_first)
            if picked or g.key not in self.sel:
                self.sel[g.key] = picked
            picrelay.log.info("%s: %d candidates, %d looked at, %d picked (sols %s)", g.key, len(cands),
                              sum(p.id in self.looks for p in cands), len(picked),
                              ", ".join(str(s) for s in sorted({p.sol for p in picked}, reverse=True)))

    def _prune(self, f: Fetcher):
        """Cached raw images pile up (a few MB a day): drop files untouched for two weeks, once a day."""
        if time.time() - self.pruned < 86400:
            return
        self.pruned = time.time()
        cutoff = time.time() - 14 * 86400
        for p in f.dir.glob("*.*"):
            try:
                if p.suffix in (".bin", ".json") and p.stat().st_mtime < cutoff:
                    p.unlink()
            except OSError:
                pass

    # ---- fetching ---------------------------------------------------------------------------------------
    @staticmethod
    async def _load(f: Fetcher, p: Pic) -> tuple[Image.Image, tuple[int, int]]:
        """The picture (a Bayer mosaic turned into colour) and the frame's size as sent."""
        im, _, _ = await f.image(p.url, KEEP)
        size = im.size
        if p.bayer and im.mode == "L":
            im = debayer(im)
        return im, size

    async def fetch(self, f: Fetcher, i: int):
        gi = GROUP_OF[i]
        g, k = GROUPS[gi], i - FIRST[gi]
        if g.rover == "map":
            return await self._map(f, i, ["m2020", "msl"][k])
        await self._select(f, g)
        picked = self.sel.get(g.key) or []
        if k >= len(picked):
            return None
        p = picked[k]
        im, _ = await self._load(f, p)
        self.received[i] = p.received
        short, full, *_ = ROVERS[p.rover]
        cam = CAMS.get(p.inst, p.inst.replace("_", " "))
        lk = self.looks.get(p.id)
        kind = "COLOR" if lk and lk.colour else "BLACK AND WHITE"
        sub_cam = f"{cam}, {kind}" if len(cam) + len(kind) + 2 <= 37 else cam
        body = g.about + " This is the raw frame as it came down from Mars, before the science team processes it."
        if p.bayer and im.mode == "RGB":
            body += " The color comes from the camera's raw color mosaic, combined on this PC."
        rmi = "RMI" in p.inst
        return Shot(im, p.id, f"{short} SOL {p.sol}, {p.lmst}", full, taken=p.taken, style="A",
                    title=f"{full}, SOL {p.sol}",
                    subs=[sub_cam, f"MARS LOCAL TIME {p.lmst}", f"TAKEN {_when(p.taken)}"],
                    body=body, credit=p.credit.upper(), max_crop=0.04 if rmi else 0.2)

    async def _map(self, f: Fetcher, i: int, rover: str):
        code = "M20" if rover == "m2020" else "MSL"
        trav = await f.json(f"{MMGIS}/{code}/Layers/json/{code}_traverse.json", MAP_AGE)
        wps = await f.json(f"{MMGIS}/{code}/Layers/json/{code}_waypoints.json", MAP_AGE)
        im, facts = draw_map(rover, trav, wps)
        short, full, _, _, place = ROVERS[rover]
        key = f"{rover}-map-{facts['sol']}-{hashlib.sha1(im.tobytes()).hexdigest()[:12]}"
        self.received.pop(i, None)
        ns = "N" if facts["lat"] >= 0 else "S"
        subs = [f"{facts['km']:.2f} KM DRIVEN SINCE LANDING",
                f"{abs(facts['lat']):.4f} {ns}, {facts['lon']:.4f} E"]
        if facts.get("elev") not in (None, -9999.0):
            subs.append(f"{facts['elev']:,.0f} M ELEVATION")
        body = (f"Where {full.title()} stopped at the end of its last mapped drive, on sol {facts['sol']}, in "
                f"{place}. The orange line is the whole drive since landing, darker the older it is; the "
                f"close-up shows the last {facts['recent_sols']} sols ({facts['recent_m']:,.0f} m), with a white "
                "dot at each stop. Drawn on this PC from the rover team's published drive positions, which run a "
                "few days behind the pictures.")
        return Shot(im, key, f"{short} ROUTE, SOL {facts['sol']}", full, taken=sol_noon(int(facts["sol"]), rover),
                    style="A", title=f"WHERE {short} IS", subs=subs, body=body,
                    credit="MAP DRAWN FROM NASA/JPL-CALTECH MMGIS DATA", max_crop=0.0, linear=False)


def main():
    picrelay.run_main(MarsPostcards())


if __name__ == "__main__":
    main()
