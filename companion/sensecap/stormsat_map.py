"""Where things are on a satellite picture, for Storm Satellite (stormsat.py): the projections, the coast and border
lines drawn over the pictures, and taking NOAA's own lines, labels and grid off them.

NOAA's pictures are cut from the satellite's fixed grid (an angle per pixel, seen from 35,786 km up), but the cut's
exact place is not in the file. locate() finds it: NOAA draws coasts, borders and a 5-degree grid on its pictures in
pure white, so the same lines drawn here are slid over them until they fit. Lines: Natural Earth (public domain)."""
from __future__ import annotations

import json
import math
from dataclasses import dataclass

import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from scipy import ndimage, signal

from . import LOGS

SIZE = 480
CACHE = LOGS / "stormsat"
KM = 28e-6                                  # a kilometre below the satellite, as an angle (radians)
RE, RP, HSAT = 6378137.0, 6356752.31414, 42164160.0
COAST, COUNTRY, STATE, LAKE = 1, 2, 3, 4


# ---- projections: to(lat, lon) -> x, y on the source picture; points out of sight are NaN -----------------------------
@dataclass(frozen=True)
class Fixed:
    """The GOES fixed grid: pixel (0, 0) looks along the angles (left, top)."""
    sat_lon: float
    left: float
    top: float
    step: float

    def to(self, lat, lon):
        la, lo = np.radians(np.asarray(lat, float)), np.radians(np.asarray(lon, float) - self.sat_lon)
        c = np.arctan((RP / RE) ** 2 * np.tan(la))
        r = RP / np.sqrt(1 - (1 - (RP / RE) ** 2) * np.cos(c) ** 2)
        sx, sy, sz = HSAT - r * np.cos(c) * np.cos(lo), -r * np.cos(c) * np.sin(lo), r * np.sin(c)
        seen = HSAT * (HSAT - sx) >= sy ** 2 + (RE / RP) ** 2 * sz ** 2
        x = np.arcsin(-sy / np.sqrt(sx ** 2 + sy ** 2 + sz ** 2))
        y = np.arctan2(sz, sx)
        return (np.where(seen, (x - self.left) / self.step, np.nan),
                np.where(seen, (self.top - y) / self.step, np.nan))

    def back(self, px: float, py: float) -> tuple[float, float] | None:
        """The latitude and longitude at a pixel, or None in space."""
        x, y = self.left + px * self.step, self.top - py * self.step
        q = (RE / RP) ** 2
        a = math.sin(x) ** 2 + math.cos(x) ** 2 * (math.cos(y) ** 2 + q * math.sin(y) ** 2)
        b = -2 * HSAT * math.cos(x) * math.cos(y)
        d = b * b - 4 * a * (HSAT ** 2 - RE ** 2)
        if d < 0:
            return None
        r = (-b - math.sqrt(d)) / (2 * a)
        sx, sy, sz = r * math.cos(x) * math.cos(y), -r * math.sin(x), r * math.cos(x) * math.sin(y)
        return (math.degrees(math.atan(q * sz / math.hypot(HSAT - sx, sy))),
                (self.sat_lon - math.degrees(math.atan2(sy, HSAT - sx)) + 180) % 360 - 180)


@dataclass(frozen=True)
class Mercator:
    """EPSG:3857, the web-map projection; box in metres, size in pixels."""
    west: float
    south: float
    east: float
    north: float
    size: int

    def to(self, lat, lon):
        k = math.pi * RE / 180
        x = np.asarray(lon, float) * k
        y = np.log(np.tan(np.pi / 4 + np.radians(np.clip(np.asarray(lat, float), -85, 85)) / 2)) * RE
        return ((x - self.west) / (self.east - self.west) * self.size,
                (self.north - y) / (self.north - self.south) * self.size)


def distance(lat1: float, lon1: float, lat2: float, lon2: float) -> float:
    """Miles between two places."""
    a, b, d = math.radians(lat1), math.radians(lat2), math.radians(lon2 - lon1)
    return 3958.8 * math.acos(max(-1, min(1, math.sin(a) * math.sin(b) + math.cos(a) * math.cos(b) * math.cos(d))))


# ---- lines -----------------------------------------------------------------------------------------------------------
_lines: list[tuple[int, np.ndarray]] | None = None


def lines() -> list[tuple[int, np.ndarray]]:
    """(kind, [[lon, lat], ...]) for coasts, big lakes, country and state lines; kept in one file after the first time."""
    global _lines
    if _lines is not None:
        return _lines
    f = CACHE / "lines.npz"
    if not f.exists():
        from .wxmap import NE, _get
        kinds, counts, pts = [], [], []
        for name, kind in (("ne_10m_coastline", COAST), ("ne_10m_lakes", LAKE),
                           ("ne_10m_admin_0_boundary_lines_land", COUNTRY),
                           ("ne_10m_admin_1_states_provinces_lines", STATE)):
            for ft in json.loads(_get(NE.format(name), name + ".geojson"))["features"]:
                g, p = ft["geometry"], ft["properties"]
                if g is None or (kind == LAKE and p.get("scalerank", 9) > 2):
                    continue
                if kind == STATE and (p.get("adm0_a3") or p.get("ADM0_A3")) not in ("USA", "CAN", "MEX", "AUS", "BRA"):
                    continue
                for c in {"LineString": lambda c: [c], "MultiLineString": lambda c: c, "Polygon": lambda c: c,
                          "MultiPolygon": lambda c: [r for q in c for r in q]}[g["type"]](g["coordinates"]):
                    a = np.array(c, float)[:, :2]
                    a = a[np.r_[True, np.abs(np.diff(np.round(a, 2), axis=0)).max(1) > 0]]   # 1 km is plenty
                    if len(a) > 1:
                        kinds.append(kind), counts.append(len(a)), pts.append(a.astype("f4"))
        CACHE.mkdir(parents=True, exist_ok=True)
        np.savez_compressed(f, kinds=np.array(kinds), counts=np.array(counts), pts=np.concatenate(pts))
    z = np.load(f)
    _lines = list(zip(z["kinds"].tolist(), np.split(z["pts"], np.cumsum(z["counts"])[:-1])))
    return _lines


def _grid_lines(every: int = 5) -> list[np.ndarray]:
    t = np.arange(-180, 180.1, 0.5)
    u = np.arange(-80, 80.1, 0.5)
    return [np.stack([t, np.full_like(t, la)], 1) for la in range(-80, 81, every)] + \
           [np.stack([np.full_like(u, lo), u], 1) for lo in range(-180, 180, every)]


def draw(proj, size: tuple[int, int], what: dict[int, int], width: int, scale: float = 1, offset=(0, 0),
         grid: bool = False) -> Image.Image:
    """A black picture with the lines in it, each kind in its own brightness."""
    im = Image.new("L", size)
    d = ImageDraw.Draw(im)
    todo = [(what[k], p) for k, p in lines() if k in what] + ([(255, p) for p in _grid_lines()] if grid else [])
    for v, p in sorted(todo, key=lambda q: q[0]):
        x, y = proj.to(p[:, 1], p[:, 0])
        x, y = (x - offset[0]) * scale, (y - offset[1]) * scale
        ok = np.isfinite(x) & np.isfinite(y)
        ok &= (x > -200) & (x < size[0] + 200) & (y > -200) & (y < size[1] + 200)
        if not ok.any():
            continue
        for run in np.split(np.arange(len(p)), np.flatnonzero(np.diff(ok.astype(int))) + 1):
            if ok[run[0]] and len(run) > 1:
                d.line(list(zip(x[run].tolist(), y[run].tolist())), fill=v, width=width, joint="curve")
    return im


def overlay(proj, box: tuple[float, float, float], disk: bool = False) -> np.ndarray:
    """Line strength 0..15 for each pixel of the screen; box is the square of the source picture shown (x, y, side)."""
    k = 4
    what = {COAST: 170, LAKE: 110, COUNTRY: 110} if disk else {COAST: 255, LAKE: 190, COUNTRY: 200, STATE: 130}
    im = draw(proj, (SIZE * k, SIZE * k), what, 4 if disk else 5, SIZE * k / box[2], box[:2])
    a = np.asarray(im.resize((SIZE, SIZE), Image.BOX), float)
    return np.clip(np.rint(a * 15 / 200), 0, 15).astype(np.uint8)


def locate(mask: np.ndarray, sat_lon: float, lat: float, lon: float, step: float, grid: bool, reach: int = 160):
    """The Fixed grid of a picture from the mask of its white lines: where the same lines, drawn for a picture centred
    on lat, lon, fit best. Returns (projection, how clear the fit is; over about 8 it can be trusted)."""
    h, w = mask.shape
    zero = Fixed(sat_lon, 0, 0, step)
    cx, cy = (float(v) for v in zero.to(lat, lon))
    guess = Fixed(sat_lon, (cx - w / 2) * step, -(cy - h / 2) * step, step)
    want = draw(guess, (w + 2 * reach, h + 2 * reach), {COAST: 255, LAKE: 255, COUNTRY: 255, STATE: 255}, 2,
                offset=(-reach, -reach), grid=grid)
    t = np.asarray(want.filter(ImageFilter.GaussianBlur(1.2)), float)
    m = ndimage.gaussian_filter(mask.astype(float), 1.2)
    c = signal.fftconvolve(t - t.mean(), (m - m.mean())[::-1, ::-1], mode="valid")
    y, x = np.unravel_index(np.argmax(c), c.shape)
    dx, dy = int(x) - reach, int(y) - reach
    return Fixed(sat_lon, guess.left + dx * step, guess.top - dy * step, step), float((c.max() - c.mean()) / c.std())


# ---- NOAA's white lines -------------------------------------------------------------------------------------------------
def still_lines(frames: list[np.ndarray], infrared: bool = False) -> np.ndarray:
    """Mask of the lines and labels NOAA drew, from pictures (uint8 RGB) spread over hours: what stays put while the
    clouds move, is thin, and is white (on infrared also the blue grid)."""
    mid = np.stack([np.median(np.stack([f[..., c] for f in frames]), axis=0) for c in range(3)], -1).astype(np.uint8)
    low = mid.min(-1)
    top = low.astype(int) - ndimage.grey_opening(low, size=(7, 7))
    core = (low >= 205) & (top >= 22)
    if infrared:
        blur = np.stack([np.asarray(Image.fromarray(mid[..., c]).filter(ImageFilter.MedianFilter(9)))
                         for c in range(3)], -1)
        off = np.abs(mid.astype(int) - blur).max(-1)
        core |= off >= 45
        top = np.maximum(top, off)
    near = ndimage.binary_dilation(core)
    mask = core | (near & (top >= 12))
    return ndimage.binary_dilation(mask) if infrared else mask    # JPEG smears the blue a pixel further


def take_off(im: np.ndarray, mask: np.ndarray) -> np.ndarray:
    """The picture with the masked pixels filled in from their neighbours, from the edges inwards."""
    out = im.astype(np.float32)
    left = mask.copy()
    known = ~mask
    h, w = mask.shape
    for _ in range(14):
        ys, xs = np.nonzero(left)
        if not len(ys):
            break
        s, n = np.zeros((len(ys), 3), np.float32), np.zeros(len(ys), np.float32)
        for dy, dx, k in ((0, 1, 2), (0, -1, 2), (1, 0, 2), (-1, 0, 2), (1, 1, 1), (1, -1, 1), (-1, 1, 1), (-1, -1, 1)):
            y, x = np.clip(ys + dy, 0, h - 1), np.clip(xs + dx, 0, w - 1)
            q = known[y, x] * k
            s += out[y, x] * q[:, None]
            n += q
        ok = n > 0
        out[ys[ok], xs[ok]] = s[ok] / n[ok, None]
        known[ys[ok], xs[ok]] = True
        left[ys[ok], xs[ok]] = False
    return np.clip(out + 0.5, 0, 255).astype(np.uint8)
