"""Shared base map for the Radar and Lightning firmwares: coast, lakes, state and country lines, towns.

Everything is in miles east/north of Portland, Maine, on a flat (equirectangular) projection that the
firmwares and the companions share, so radar grids and strikes line up with the lines.

  Layer 0  OpenStreetMap coastline around Casco Bay (ODbL, via Overpass), for the close views
  Layer 1  Natural Earth 10m coastline (public domain), for the wide views
  Layer 2  Natural Earth 10m lakes
  Layer 3  Natural Earth 10m state and province lines
  Layer 4  Natural Earth 10m country lines

Run: uv run python -m sensecap.wxmap        (writes firmware/wxmap.h; downloads are cached in logs/basemap/)
"""
import json
import math

import httpx

from . import FIRMWARE, LOGS

LAT0, LON0 = 43.66, -70.26                     # Portland, Maine
MI_LAT = 69.05
MI_LON = 69.172 * math.cos(math.radians(LAT0))
UA = {"User-Agent": "sensecap-wxmap/0.1"}
CACHE = LOGS / "basemap"

# Wide box: the 400 mi lightning view plus a margin. Close box: the OSM detail.
WIDE_X, WIDE_Y = 430, 345
CLOSE = (42.78, -71.80, 44.56, -68.60)          # south, west, north, east

NE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/{}.geojson"
NE_LAYERS = [("ne_10m_coastline", 1, 0.30), ("ne_10m_lakes", 2, 0.25),
             ("ne_10m_admin_1_states_provinces_lines", 3, 0.40), ("ne_10m_admin_0_boundary_lines_land", 4, 0.40)]

# Places: (name, lat, lon, tier). Tier 0 shows only in the close views, 1 in the middle ones, 2 always,
# 9 never drawn (used only to name where a strike or echo is).
PLACES = [
    ("PORTLAND", 43.661, -70.255, 2),
    ("LEWISTON", 44.100, -70.215, 1), ("AUGUSTA", 44.311, -69.780, 1), ("BRUNSWICK", 43.914, -69.966, 0),
    ("BIDDEFORD", 43.493, -70.453, 0), ("SANFORD", 43.439, -70.774, 0), ("BATH", 43.911, -69.821, 0),
    ("ROCKLAND", 44.104, -69.109, 0), ("BRIDGTON", 44.055, -70.713, 0), ("WINDHAM", 43.800, -70.410, 9),
    ("GORHAM", 43.680, -70.444, 9), ("SACO", 43.501, -70.443, 9), ("KENNEBUNK", 43.384, -70.544, 0),
    ("YORK", 43.162, -70.648, 9), ("FREEPORT", 43.857, -70.103, 9), ("NAPLES", 43.972, -70.609, 9),
    ("CONWAY", 43.979, -71.120, 0), ("RUMFORD", 44.554, -70.551, 9), ("NORWAY", 44.214, -70.544, 9),
    ("WATERVILLE", 44.552, -69.632, 9), ("BOOTHBAY", 43.852, -69.628, 9), ("DAMARISCOTTA", 44.033, -69.519, 9),
    ("PORTSMOUTH", 43.072, -70.763, 1), ("DOVER NH", 43.198, -70.874, 9), ("ROCHESTER NH", 43.304, -70.976, 0),
    ("BANGOR", 44.801, -68.778, 1), ("BAR HARBOR", 44.388, -68.204, 1), ("BELFAST", 44.426, -69.006, 9),
    ("SKOWHEGAN", 44.765, -69.719, 9), ("FARMINGTON", 44.671, -70.151, 9), ("BETHEL", 44.404, -70.790, 9),
    ("RANGELEY", 44.966, -70.643, 9), ("GREENVILLE", 45.460, -69.590, 9), ("MILLINOCKET", 45.657, -68.710, 9),
    ("HOULTON", 46.126, -67.840, 9), ("PRESQUE ISLE", 46.681, -68.016, 1), ("CALAIS", 45.188, -67.278, 9),
    ("MACHIAS", 44.715, -67.461, 9), ("ELLSWORTH", 44.543, -68.419, 9), ("JACKMAN", 45.626, -70.256, 9),
    ("CONCORD NH", 43.208, -71.538, 1), ("MANCHESTER NH", 42.995, -71.455, 9), ("NASHUA", 42.765, -71.468, 9),
    ("LACONIA", 43.528, -71.470, 9), ("KEENE", 42.934, -72.278, 9), ("LEBANON NH", 43.642, -72.252, 9),
    ("BERLIN NH", 44.469, -71.185, 9), ("LITTLETON NH", 44.306, -71.770, 9), ("MT WASHINGTON", 44.270, -71.303, 9),
    ("BURLINGTON", 44.476, -73.212, 1), ("MONTPELIER", 44.260, -72.575, 9), ("RUTLAND", 43.611, -72.973, 9),
    ("BRATTLEBORO", 42.851, -72.558, 9), ("ST JOHNSBURY", 44.420, -72.015, 9), ("NEWPORT VT", 44.937, -72.205, 9),
    ("BOSTON", 42.360, -71.059, 2), ("WORCESTER", 42.263, -71.802, 9), ("SPRINGFIELD MA", 42.101, -72.590, 9),
    ("PITTSFIELD", 42.450, -73.245, 9), ("LOWELL", 42.633, -71.316, 9), ("GLOUCESTER", 42.616, -70.662, 9),
    ("CAPE COD", 41.700, -70.300, 9), ("PROVINCETOWN", 42.052, -70.186, 9), ("NANTUCKET", 41.283, -70.099, 9),
    ("MARTHAS VINEYARD", 41.390, -70.620, 9), ("PROVIDENCE", 41.824, -71.413, 1), ("HARTFORD", 41.764, -72.685, 1),
    ("NEW HAVEN", 41.308, -72.928, 9), ("NEW LONDON", 41.356, -72.100, 9), ("NEW YORK", 40.713, -74.006, 2),
    ("ALBANY", 42.653, -73.756, 2), ("SYRACUSE", 43.049, -76.147, 1), ("UTICA", 43.101, -75.233, 9),
    ("BINGHAMTON", 42.099, -75.918, 9), ("ROCHESTER NY", 43.157, -77.616, 1), ("BUFFALO", 42.886, -78.878, 9),
    ("PLATTSBURGH", 44.699, -73.453, 9), ("LAKE PLACID", 44.280, -73.980, 9), ("WATERTOWN NY", 43.975, -75.911, 9),
    ("POUGHKEEPSIE", 41.700, -73.921, 9), ("SCRANTON", 41.409, -75.662, 9), ("PHILADELPHIA", 39.953, -75.165, 1),
    ("ALLENTOWN", 40.608, -75.490, 9), ("HARRISBURG", 40.273, -76.887, 9), ("WILLIAMSPORT", 41.241, -77.001, 9),
    ("TRENTON", 40.221, -74.756, 9), ("ATLANTIC CITY", 39.364, -74.423, 9), ("LONG ISLAND", 40.850, -73.000, 9),
    ("MONTREAL", 45.502, -73.567, 2), ("QUEBEC CITY", 46.814, -71.208, 2), ("SHERBROOKE", 45.404, -71.893, 1),
    ("TROIS RIVIERES", 46.343, -72.543, 9), ("OTTAWA", 45.421, -75.697, 1), ("KINGSTON ON", 44.231, -76.486, 9),
    ("RIMOUSKI", 48.449, -68.524, 9), ("GASPE", 48.831, -64.487, 9), ("SAGUENAY", 48.428, -71.068, 9),
    ("EDMUNDSTON", 47.373, -68.325, 9), ("FREDERICTON", 45.964, -66.643, 1), ("SAINT JOHN", 45.273, -66.063, 1),
    ("MONCTON", 46.088, -64.778, 9), ("HALIFAX", 44.649, -63.575, 2), ("YARMOUTH NS", 43.837, -66.117, 9),
    ("CHARLOTTETOWN", 46.238, -63.131, 9), ("GULF OF MAINE", 43.000, -68.500, 9), ("GEORGES BANK", 41.700, -67.700, 9),
]


def xy(lat: float, lon: float) -> tuple[float, float]:
    """Miles east, north of Portland."""
    return (lon - LON0) * MI_LON, (lat - LAT0) * MI_LAT


def latlon(x: float, y: float) -> tuple[float, float]:
    return LAT0 + y / MI_LAT, LON0 + x / MI_LON


def bearing_name(dx: float, dy: float) -> str:
    deg = math.degrees(math.atan2(dx, dy)) % 360
    return ["N", "NE", "E", "SE", "S", "SW", "W", "NW"][int((deg + 22.5) // 45) % 8]


def place(x: float, y: float, within: float = 40) -> str:
    """'NEAR CONCORD NH', '20 MI SE OF BOSTON', or '' when nothing named is close."""
    best, bd = None, 1e9
    for name, la, lo, _ in PLACES:
        px_, py_ = xy(la, lo)
        d = math.hypot(x - px_, y - py_)
        if d < bd:
            best, bd = (name, px_, py_), d
    if not best or bd > within:
        return ""
    name, px_, py_ = best
    if bd < 8:
        return f"NEAR {name}"
    return f"{round(bd / 5) * 5:.0f} MI {bearing_name(x - px_, y - py_)} OF {name}"


# ---- building the header ----------------------------------------------------------------------
def _get(url: str, name: str, data: dict | None = None) -> bytes:
    CACHE.mkdir(parents=True, exist_ok=True)
    f = CACHE / name
    if f.exists():
        return f.read_bytes()
    with httpx.Client(headers=UA, timeout=300, follow_redirects=True) as h:
        r = h.post(url, data=data) if data else h.get(url)
        r.raise_for_status()
        f.write_bytes(r.content)
        return r.content


def _dp(pts, tol):
    if len(pts) < 3:
        return pts
    keep = [False] * len(pts)
    keep[0] = keep[-1] = True
    stack = [(0, len(pts) - 1)]
    while stack:
        a, b = stack.pop()
        (ax, ay), (bx, by) = pts[a], pts[b]
        dx, dy = bx - ax, by - ay
        ln = math.hypot(dx, dy)
        best, bi = 0.0, -1
        for i in range(a + 1, b):
            qx, qy = pts[i]
            d = abs(dy * (qx - ax) - dx * (qy - ay)) / ln if ln > 1e-9 else math.hypot(qx - ax, qy - ay)
            if d > best:
                best, bi = d, i
        if best > tol:
            keep[bi] = True
            stack += [(a, bi), (bi, b)]
    return [p for p, k in zip(pts, keep) if k]


def _clip(pts, inside):
    """Splits a line into the pieces inside the box (keeping one point past each edge)."""
    out, cur = [], []
    for i, p in enumerate(pts):
        if inside(p):
            if not cur and i > 0:
                cur.append(pts[i - 1])
            cur.append(p)
        elif cur:
            cur.append(p)
            out.append(cur)
            cur = []
    if cur:
        out.append(cur)
    return [c for c in out if len(c) >= 2]


def _lines(geom) -> list[list]:
    t, c = geom["type"], geom["coordinates"]
    if t == "LineString":
        return [c]
    if t == "MultiLineString":
        return c
    if t == "Polygon":
        return c
    if t == "MultiPolygon":
        return [ring for poly in c for ring in poly]
    return []


def make():
    runs = []   # (layer, [(x, y), ...])
    wide = lambda p: abs(p[0]) <= WIDE_X and abs(p[1]) <= WIDE_Y
    for name, layer, tol in NE_LAYERS:
        gj = json.loads(_get(NE.format(name), name + ".geojson"))
        for f in gj["features"]:
            props = f.get("properties") or {}
            if layer == 2 and (props.get("scalerank") or props.get("SCALERANK") or 0) > 9:
                continue
            if layer == 3 and (props.get("adm0_a3") or props.get("ADM0_A3")) not in ("USA", "CAN"):
                continue
            for line in _lines(f["geometry"]):
                pts = [xy(lat, lon) for lon, lat, *_ in line]
                for piece in _clip(pts, wide):
                    s = _dp(piece, tol)
                    if len(s) >= 2 and not (layer == 2 and sum(math.dist(s[i], s[i + 1]) for i in range(len(s) - 1)) < 6):
                        runs.append((layer, s))

    s_, w_, n_, e_ = CLOSE
    q = f'[out:json][timeout:180];way["natural"="coastline"]({s_},{w_},{n_},{e_});out geom;'
    coast = json.loads(_get("https://overpass-api.de/api/interpreter", "osm_coast_casco.json", {"data": q}))
    for w in coast["elements"]:
        g = w.get("geometry") or []
        pts = [xy(p["lat"], p["lon"]) for p in g]
        if len(pts) < 2:
            continue
        length = sum(math.dist(pts[i], pts[i + 1]) for i in range(len(pts) - 1))
        if g[0] == g[-1] and length < 0.6:
            continue
        s = _dp(pts, 0.08)
        if len(s) >= 2:
            runs.append((0, s))

    runs.sort(key=lambda r: r[0])
    flat, table = [], []
    for layer, pts in runs:
        q_ = []
        for x, y in pts:
            v = (round(x * 10), round(y * 10))
            if not q_ or q_[-1] != v:
                q_.append(v)
        if len(q_) < 2:
            continue
        table.append((len(flat) // 2, len(q_), layer))
        flat += [c for p in q_ for c in p]

    out = ["// Generated by companion/sensecap/wxmap.py. Do not edit.",
           "// Base map for the Radar and Lightning firmwares, in 1/10 mi east/north of Portland, Maine",
           f"// (equirectangular: {MI_LON:.4f} mi per degree of longitude, {MI_LAT} per degree of latitude).",
           "// Layer 0 OSM coastline, Casco Bay area (ODbL). Layers 1-4 Natural Earth 10m (public domain):",
           "// coastline, lakes, state/province lines, country lines.",
           "#pragma once", "#include <cstdint>", "", "namespace wxmap {", "",
           "struct Run { uint32_t start; uint16_t count; uint8_t layer; };",
           "struct Town { const char *name; int16_t x, y; uint8_t tier; };", "",
           f"static const int16_t PTS[{len(flat)}] = {{"]
    for i in range(0, len(flat), 24):
        out.append("  " + ",".join(map(str, flat[i:i + 24])) + ",")
    out += ["};", f"static const Run RUNS[{len(table)}] = {{"]
    for i in range(0, len(table), 6):
        out.append("  " + " ".join(f"{{{a},{b},{c}}}," for a, b, c in table[i:i + 6]))
    out += ["};", f"static const int NRUNS = {len(table)};", ""]
    towns = [(n, *xy(la, lo), t) for n, la, lo, t in PLACES if t < 9]
    out.append(f"static const Town TOWNS[{len(towns)}] = {{")
    for n, x, y, t in towns:
        out.append(f'  {{"{n}", {round(x * 10)}, {round(y * 10)}, {t}}},')
    out += ["};", f"static const int NTOWNS = {len(towns)};", "", "}  // namespace wxmap", ""]
    (FIRMWARE / "wxmap.h").write_text("\n".join(out), encoding="utf-8")
    counts = {}
    for _, n, layer in table:
        counts[layer] = counts.get(layer, 0) + n
    print(f"wrote firmware/wxmap.h: {len(flat) // 2} points in {len(table)} runs, by layer {counts}, {len(towns)} towns")


if __name__ == "__main__":
    make()
