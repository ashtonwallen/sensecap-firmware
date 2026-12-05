"""Base maps drawn on the PC for the Wind and Migration firmwares (firmware/flow.h).

Those two firmwares show views that the vector map in wxmap.h doesn't reach (the North Atlantic) or doesn't
have (land fill, county lines), so the PC rasterises each view once and sends it as a run-length coded grid of
classes, one per screen pixel:
  0 water   1 land   2 coast   3 lake shore   4 state/province line   5 country line   6 county line
plus the town labels, already placed so they don't overlap. Projection: flat (equirectangular) about the
view's own centre.

Sources (cached in logs/basemap/): Natural Earth 10m and 50m land, lakes and boundary lines (public domain);
US counties from the Census Bureau cartographic boundary files (public domain), through the plotly/datasets
GeoJSON copy.
"""
import json
import math

import numpy as np
from PIL import Image, ImageDraw

from .wxmap import NE, PLACES, _get

COUNTIES = "https://raw.githubusercontent.com/plotly/datasets/master/geojson-counties-fips.json"
WATER, LAND, COAST, LAKE, STATE, NATION, COUNTY = range(7)

# Extra names for the widest views: (name, lat, lon)
FAR_PLACES = [
    ("PORTLAND", 43.661, -70.255), ("BOSTON", 42.360, -71.059), ("NEW YORK", 40.713, -74.006),
    ("HALIFAX", 44.649, -63.575), ("MONTREAL", 45.502, -73.567), ("WASHINGTON", 38.907, -77.037),
    ("CAPE HATTERAS", 35.25, -75.53), ("BERMUDA", 32.30, -64.78), ("ST JOHN'S", 47.56, -52.71),
    ("TORONTO", 43.65, -79.38), ("CHICAGO", 41.88, -87.63), ("CHARLESTON", 32.78, -79.93),
    ("SABLE ISLAND", 43.93, -59.91), ("GOOSE BAY", 53.32, -60.42), ("QUEBEC CITY", 46.814, -71.208),
    ("ATLANTA", 33.75, -84.39), ("JACKSONVILLE", 30.33, -81.66), ("SEPT-ILES", 50.21, -66.38),
]


# the few that get a label on the widest views; the rest only name where the wind is
FAR_SHOWN = ("PORTLAND", "HALIFAX", "NEW YORK", "BERMUDA", "ST JOHN'S", "CAPE HATTERAS", "GOOSE BAY", "CHICAGO",
             "JACKSONVILLE")


class View:
    """One still view: a centre, the miles from it to the left/right edge, and the map size in pixels."""

    def __init__(self, name: str, lat0: float, lon0: float, half_mi: float, w: int = 480, h: int = 420,
                 places: list[tuple[str, float, float]] | None = None):
        """`places`: the view's own town labels (name, lat, lon), most important first; None uses the New
        England list (PLACES) or, on the widest views, FAR_PLACES."""
        self.name, self.lat0, self.lon0, self.half, self.w, self.h = name, lat0, lon0, half_mi, w, h
        self.places = places
        self.k = (w / 2) / half_mi                               # pixels per mile
        self.mi_lon = 69.172 * math.cos(math.radians(lat0))

    def px(self, lat, lon):
        return ((lon - self.lon0) * self.mi_lon * self.k + self.w / 2,
                self.h / 2 - (lat - self.lat0) * 69.05 * self.k)

    def latlon(self, x, y):
        return (self.lat0 + (self.h / 2 - y) / self.k / 69.05,
                self.lon0 + (x - self.w / 2) / self.k / self.mi_lon)

    def miles(self, x, y):
        """Miles east, north of the view centre."""
        return (x - self.w / 2) / self.k, (self.h / 2 - y) / self.k

    def bbox(self, pad: float = 0.0):
        n, w = self.latlon(-pad, -pad)
        s, e = self.latlon(self.w + pad, self.h + pad)
        return s, w, n, e


def _geo(name: str) -> list:
    return json.loads(_get(NE.format(name), name + ".geojson"))["features"]


def _rings(geom):
    """(outer, holes) for every polygon of a geometry."""
    if not geom:
        return
    if geom["type"] == "Polygon":
        yield geom["coordinates"][0], geom["coordinates"][1:]
    elif geom["type"] == "MultiPolygon":
        for p in geom["coordinates"]:
            yield p[0], p[1:]


def _lines(geom):
    if not geom:
        return
    if geom["type"] == "LineString":
        yield geom["coordinates"]
    elif geom["type"] == "MultiLineString":
        yield from geom["coordinates"]
    else:
        for outer, holes in _rings(geom):
            yield outer
            yield from holes


def _proj(view: View, ring):
    a = np.asarray(ring, dtype=np.float64)[:, :2]
    x = (a[:, 0] - view.lon0) * view.mi_lon * view.k + view.w / 2
    y = view.h / 2 - (a[:, 1] - view.lat0) * 69.05 * view.k
    return np.clip(x, -20000, 20000), np.clip(y, -20000, 20000)


def _visible(view: View, x, y, pad=4):
    return x.max() >= -pad and x.min() <= view.w + pad and y.max() >= -pad and y.min() <= view.h + pad


def _shifts(view: View, ring, wrap: bool):
    """The ring projected as is and, with `wrap`, also moved a turn east and west (views across 180°)."""
    yield _proj(view, ring)
    if wrap:
        for off in (-360.0, 360.0):
            a = np.asarray(ring, dtype=np.float64)[:, :2].copy()
            a[:, 0] += off
            yield _proj(view, a)


def raster(view: View, counties: tuple[str, ...] = (), wrap: bool = False) -> np.ndarray:
    """The class grid for a view. `counties`: state FIPS prefixes whose county lines to draw. `wrap`: also draw
    land, lakes and borders a turn of longitude away, for views that cross the 180th meridian."""
    wide = view.half > 600
    res = "50m" if wide else "10m"
    img = Image.new("L", (view.w, view.h), WATER)
    d = ImageDraw.Draw(img)
    coast = []
    for f in _geo(f"ne_{res}_land"):
        for outer, holes in _rings(f["geometry"]):
            for k, (x, y) in enumerate(_shifts(view, outer, wrap)):
                if not _visible(view, x, y):
                    continue
                d.polygon(list(zip(x.tolist(), y.tolist())), fill=LAND)
                coast.append((x, y))
                for hole in holes:
                    hx, hy = list(_shifts(view, hole, wrap))[k]
                    if _visible(view, hx, hy):
                        d.polygon(list(zip(hx.tolist(), hy.tolist())), fill=WATER)
                        coast.append((hx, hy))
    shores = []
    for f in _geo(f"ne_{res}_lakes"):
        for outer, holes in _rings(f["geometry"]):
            for k, (x, y) in enumerate(_shifts(view, outer, wrap)):
                if not _visible(view, x, y) or (x.max() - x.min() < 3 and y.max() - y.min() < 3):
                    continue
                d.polygon(list(zip(x.tolist(), y.tolist())), fill=WATER)
                shores.append((x, y))
                for hole in holes:
                    hx, hy = list(_shifts(view, hole, wrap))[k]
                    if _visible(view, hx, hy):
                        d.polygon(list(zip(hx.tolist(), hy.tolist())), fill=LAND)

    def stroke(sets, cls):
        for x, y in sets:
            d.line(list(zip(x.tolist(), y.tolist())), fill=cls, width=1)

    if counties:
        cs = []
        for f in json.loads(_get(COUNTIES, "us_counties.geojson"))["features"]:
            if str(f.get("id", "")).startswith(counties):
                for ln in _lines(f["geometry"]):
                    x, y = _proj(view, ln)
                    if _visible(view, x, y):
                        cs.append((x, y))
        land = np.array(img) == LAND
        stroke(cs, COUNTY)
        a = np.array(img)
        a[(a == COUNTY) & ~land] = WATER            # county lines only over land
        img = Image.fromarray(a)
        d = ImageDraw.Draw(img)
    for name, cls in ((f"ne_{res}_admin_1_states_provinces_lines", STATE),
                      (f"ne_{res}_admin_0_boundary_lines_land", NATION)):
        sets = []
        for f in _geo(name):
            for ln in _lines(f["geometry"]):
                for x, y in _shifts(view, ln, wrap):
                    if _visible(view, x, y):
                        sets.append((x, y))
        stroke(sets, cls)
    stroke(shores, LAKE)
    stroke(coast, COAST)
    return np.array(img, dtype=np.uint8)


def labels(view: View, taken: list[tuple[int, int, int, int]] = (), home: str = "PORTLAND",
           max_tier: int | None = None) -> list[tuple[int, int, int, int, str]]:
    """Town labels that fit: (x, y, side, home, name); side 0 = text right of the dot, 1 = left.
    `taken` are boxes (x, y, w, h) to keep clear."""
    if view.places is not None:
        cands = list(view.places)
    elif view.half > 600:
        cands = [(n, la, lo) for n, la, lo in FAR_PLACES if n in FAR_SHOWN]
    else:
        mpp = 1 / view.k
        tier = max_tier if max_tier is not None else (0 if mpp < 0.3 else 1 if mpp < 1.2 else 2)
        cands = [(n, la, lo) for n, la, lo, t in PLACES if tier <= t <= 2 or (tier == 0 and t == 9 and mpp < 0.2)]
    cands.sort(key=lambda c: c[0] != home)
    boxes = [tuple(b) for b in taken]
    out = []

    def hits(b):
        return any(b[0] < o[0] + o[2] and o[0] < b[0] + b[2] and b[1] < o[1] + o[3] and o[1] < b[1] + b[3]
                   for o in boxes)

    for name, la, lo in cands:
        x, y = (int(round(v)) for v in view.px(la, lo))
        if not (6 <= x < view.w - 6 and 6 <= y < view.h - 6):
            continue
        w = len(name) * 12 + 2
        for side, bx in ((0, x + 7), (1, x - 7 - w)):
            b = (bx, y - 8, w, 17)
            if b[0] < 2 or b[0] + b[2] > view.w - 2 or b[1] < 2 or b[1] + b[3] > view.h - 2 or hits(b):
                continue
            boxes += [b, (x - 4, y - 4, 9, 9)]
            out.append((x, y, side, int(name == home), name))
            break
    return out


def rle(g: np.ndarray) -> str:
    flat = g.reshape(-1)
    change = np.flatnonzero(np.diff(flat)) + 1
    starts = np.concatenate([[0], change])
    ends = np.concatenate([change, [len(flat)]])
    out = []
    for s, t in zip(starts, ends):
        v = int(flat[s])
        c = "." if v == 0 else chr(64 + v)
        k = int(t - s)
        out.append(c if k == 1 else f"{k}{c}")
    return "".join(out)


def base_lines(v: int, g: np.ndarray, limit: int = 24000) -> list[str]:
    """`base` lines for one view, split on whole rows so each stays under the screen's message limit."""
    out, row, rows = [], 0, g.shape[0]
    while row < rows:
        n = rows - row
        while True:
            code = rle(g[row:row + n])
            if len(code) <= limit or n == 1:
                break
            n = max(1, n // 2)
        out.append(f"base\t{v}\t{row}\t{code}")
        row += n
    return out


def places_line(v: int, labs) -> str:
    return f"places\t{v}\t" + ";".join(f"{x},{y},{s},{h},{n}" for x, y, s, h, n in labs)


def hexgrid(*arrays) -> str:
    """Interleaves byte grids cell by cell as hex (two characters per value)."""
    a = np.stack([np.asarray(x).reshape(-1) for x in arrays], axis=1).astype(np.uint8)
    return a.tobytes().hex().upper()
