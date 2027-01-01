"""Makes firmware/slimemold_data.h (the maps of the Slime Mold firmware) and firmware/slimemold_font.h (its lettering).
From companion/:  uv run --with pillow --with numpy python tools/slimemold_pack.py [--look DIR]
--look also writes a picture of every map. Downloads go to logs/slimemold once; about a minute.

All of it is Natural Earth (public domain): coasts and borders, lakes, cities, railways, and the Interstates from its
roads. Tokyo's cities are typed in, as Natural Earth has only nine there. Lines are Natural Earth's own, drawn for maps at
1:10 million, so small bends are smoothed away and minor lines are missing."""
import json
import math
import sys
import urllib.request
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sensecap import FIRMWARE, LOGS  # noqa: E402

STORE = LOGS / "slimemold"
UA = "sensecap-slimemold/0.1"
SOURCE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/{}.geojson"
SIZE = 480                      # pixels across a map
CELLS = 240                     # the grid the slime lives on
FINE = 4                        # drawn this many times larger, then shrunk

TOKYO = """Tokyo 139.767 35.681 9|Yokohama 139.622 35.466 8|Chiba 140.113 35.613 6|Hachioji 139.339 35.656 5|Odawara 139.155 35.256 3
Atami 139.078 35.104 2|Mishima 138.911 35.126 3|Fuji 138.651 35.151 3|Kofu 138.569 35.667 5|Omiya 139.624 35.906 5
Kumagaya 139.390 36.140 3|Takasaki 139.013 36.322 5|Maebashi 139.073 36.383 4|Kiryu 139.330 36.411 2|Oyama 139.806 36.313 3
Utsunomiya 139.898 36.559 6|Nikko 139.620 36.747 2|Mito 140.477 36.371 5|Hitachi 140.645 36.590 2|Tsuchiura 140.206 36.079 3
Kashima 140.645 35.965 2|Narita 140.319 35.777 3|Choshi 140.827 35.729 3|Katsuura 140.312 35.153 2|Mobara 140.304 35.427 2
Kisarazu 139.926 35.382 3|Tateyama 139.862 34.997 3|Yokosuka 139.671 35.284 4|Chichibu 139.085 35.990 2|Karuizawa 138.635 36.343 2
Nasu 140.020 36.930 2|Otsuki 138.940 35.610 2|Atsugi 139.365 35.443 3|Ito 139.100 34.975 2|Kashiwa 139.971 35.862 4"""

# name, centre, width in km, who (country codes), where the writing goes, how many cities and how far apart
# (cells), the lowest rank of line that counts. `skip` drops places that spoil a map or can't be reached.
MAPS = [
    dict(id="tokyo", name="TOKYO REGION", at=(139.78, 35.63, 248), who=["JPN"], title="BR", places=TOKYO, rank=10),
    dict(id="britain", name="GREAT BRITAIN", at=(-1.5, 54.75, 1060), who=["GBR"], title="TR", n=32, gap=11, rank=8,
         skip=["Belfast", "Londonderry", "Lerwick", "Kirkwall", "Stornoway", "Ballymena", "Omagh", "Armagh"]),
    dict(id="iberia", name="SPAIN AND PORTUGAL", at=(-3.1, 38.9, 1170), who=["ESP", "PRT"], title="BR", n=34, gap=13, rank=8,
         skip=["Palma", "Ibiza", "Ceuta", "Melilla", "Arrecife"]),
    dict(id="italy", name="ITALY", at=(12.2, 41.9, 1250), who=["ITA", "SMR", "VAT"], title="BL", n=32, gap=10, rank=8,
         skip=["Cagliari", "Sassari", "Olbia", "Vatican City", "San Marino", "Messina"]),
    dict(id="usa", name="UNITED STATES", at=(-96.3, 34.9, 4760), who=["USA"], title="BL", n=42, gap=12, rank=99, roads=True,
         skip=["Honolulu", "Anchorage"]),
    dict(id="germany", name="GERMANY", at=(12.4, 51.2, 960), who=["DEU"], title="BR", n=34, gap=13, rank=8),
    dict(id="france", name="FRANCE", at=(0.1, 47.8, 1250), who=["FRA"], title="TL", n=36, gap=13, rank=7,
         skip=["Ajaccio", "Bastia"]),
    dict(id="ireland", name="IRELAND", at=(-6.3, 54.05, 600), who=["IRL", "GBR"], title="TR", n=24, gap=12, rank=10, skip=["Muineachan"], box=(-11, 51, -5.35, 55.6)),
    dict(id="india", name="INDIA", at=(82.3, 22.6, 3350), who=["IND"], title="BR", n=40, gap=12, rank=8,
         skip=["Port Blair", "Kavaratti", "Srinagar", "Leh"]),
    dict(id="safrica", name="SOUTH AFRICA", at=(24.9, -28.0, 1780), who=["ZAF", "LSO"], title="TL", n=30, gap=13, rank=9),
]


def layer(name: str) -> list:
    path = STORE / f"{name}.geojson"
    if not path.exists():
        STORE.mkdir(parents=True, exist_ok=True)
        with urllib.request.urlopen(urllib.request.Request(SOURCE.format(name), headers={"User-Agent": UA}), timeout=120) as r:
            path.write_bytes(r.read())
    return json.loads(path.read_text(encoding="utf-8"))["features"]


def projection(lon0: float, lat0: float, km: float):
    """Lambert's equal-area projection about the middle of the map, in pixels."""
    p0, k = math.radians(lat0), SIZE / km * 6371.0

    def to(c):
        p, l = math.radians(c[1]), math.radians(c[0] - lon0)
        q = k * math.sqrt(2 / max(1e-6, 1 + math.sin(p0) * math.sin(p) + math.cos(p0) * math.cos(p) * math.cos(l)))
        return (SIZE / 2 + q * math.cos(p) * math.sin(l),
                SIZE / 2 - q * (math.cos(p0) * math.sin(p) - math.sin(p0) * math.cos(p) * math.cos(l)))
    return to


def rings(feature) -> list:
    g = feature["geometry"]
    return [g["coordinates"]] if g["type"] == "Polygon" else g["coordinates"]


def close(points, at, reach: float) -> bool:
    a = np.asarray(points, float)[:, :2]
    wide = reach / math.cos(math.radians(at[1]))
    return bool((np.abs(a[:, 0] - at[0]) < wide).any() and a[:, 0].min() - wide < at[0] < a[:, 0].max() + wide
                and a[:, 1].min() - reach < at[1] < a[:, 1].max() + reach)


def paint(shapes, to, at, reach) -> np.ndarray:
    """Polygons as a mask, FINE times larger than the screen."""
    im = Image.new("L", (SIZE * FINE, SIZE * FINE))
    d = ImageDraw.Draw(im)
    far = 70
    for shape in shapes:
        for poly in rings(shape):
            if not close(poly[0], at, reach):
                continue
            for k, ring in enumerate(poly):
                pts = [tuple(FINE * v for v in to(c)) for c in ring if abs(c[0] - at[0]) < far and abs(c[1] - at[1]) < far]
                if len(pts) > 2:
                    d.polygon(pts, fill=0 if k else 255)
    return np.asarray(im) > 127


def cells(mask: np.ndarray, size: int = CELLS) -> np.ndarray:
    """How much of each cell is covered, 0..15."""
    k = mask.shape[0] // size
    return np.round(mask.reshape(size, k, size, k).mean((1, 3)) * 15).astype(int)


def biggest(grid: np.ndarray, seeds) -> np.ndarray:
    """The part of a True/False grid joined to the first seed that is on it."""
    from collections import deque
    out = np.zeros_like(grid)
    for x, y in seeds:
        if grid[y, x]:
            break
    todo = deque([(y, x)])
    out[y, x] = True
    while todo:
        y, x = todo.popleft()
        for v, u in ((y + 1, x), (y - 1, x), (y, x + 1), (y, x - 1)):
            if 0 <= v < grid.shape[0] and 0 <= u < grid.shape[1] and grid[v, u] and not out[v, u]:
                out[v, u] = True
                todo.append((v, u))
    return out


def runs(grid: np.ndarray) -> list:
    """Values 0..15 as bytes: value << 4 | length - 1."""
    flat, out, i = grid.ravel(), [], 0
    while i < len(flat):
        j = i
        while j < len(flat) and j - i < 16 and flat[j] == flat[i]:
            j += 1
        out.append(int(flat[i]) << 4 | (j - i - 1))
        i = j
    return out


def thin_out(points, tolerance=0.45) -> list:
    """Douglas and Peucker's line simplification."""
    if len(points) < 3:
        return points
    a, b = np.array(points[0]), np.array(points[-1])
    p = np.array(points[1:-1])
    d = b - a
    n = np.hypot(*d)
    off = np.abs(d[0] * (p[:, 1] - a[1]) - d[1] * (p[:, 0] - a[0])) / n if n > 1e-9 else np.hypot(*(p - a).T)
    k = int(off.argmax())
    if off[k] < tolerance:
        return [points[0], points[-1]]
    return thin_out(points[:k + 2], tolerance)[:-1] + thin_out(points[k + 1:], tolerance)


def line_strings(feature) -> list:
    g = feature["geometry"]
    return [g["coordinates"]] if g["type"] == "LineString" else g["coordinates"]


def choose_cities(m, pop, to, ground) -> list:
    """(x, y, size 0..3, name) in pixels: the largest first, none closer than `gap` cells to a larger one."""
    found = []
    if "places" in m:
        for part in m["places"].replace("\n", "|").split("|"):
            name, lon, lat, size = part.rsplit(" ", 3)
            found.append((float(size), name, *to((float(lon), float(lat)))))
    else:
        for f in pop:
            p = f["properties"]
            x, y = to(f["geometry"]["coordinates"])
            if p["ADM0_A3"] not in m["who"] or p["NAMEASCII"] in m.get("skip", []):
                continue
            found.append((p["POP_MAX"], "Nuremberg" if p["NAMEASCII"] == "Nurnberg" else p["NAMEASCII"], x, y))
    found.sort(key=lambda c: -c[0])
    out = []
    for rank, name, x, y in found:
        # a harbour city can lie just off the grid's coast: move it to the nearest ground
        cx, cy = x / 2, y / 2
        ys, xs = np.nonzero(ground)
        if not (4 < x < SIZE - 4 and 4 < y < SIZE - 4):
            continue
        d = np.hypot(xs + .5 - cx, ys + .5 - cy)
        k = int(d.argmin())
        if d[k] > 4:
            continue
        if not ground[int(cy), int(cx)]:
            x, y = 2 * xs[k] + 1, 2 * ys[k] + 1
        if any(math.hypot(x - o[0], y - o[1]) < 2 * m.get("gap", 0) for o in out):
            continue
        out.append((x, y, rank, name.upper()))
        if len(out) == m.get("n", 99):
            break
    n = len(out)
    return [(x, y, 3 if i == 0 else 2 if i < n * .22 else 1 if i < n * .55 else 0, name) for i, (x, y, _, name) in enumerate(out)]


def build(m, data) -> dict:
    lon, lat, km = m["at"]
    to, reach = projection(lon, lat, km), km / 111 * .75
    land = paint(data["land"], to, (lon, lat), reach) & ~paint(data["lakes"], to, (lon, lat), reach)
    who = paint([f for f in data["countries"] if f["properties"]["ADM0_A3"] in m["who"]], to, (lon, lat), reach)
    if "box" in m:
        a, b = to((m["box"][0], (m["box"][1] + m["box"][3]) / 2)), to((m["box"][2], (m["box"][1] + m["box"][3]) / 2))
        who[:, :max(0, int(a[0] * FINE))] = False
        who[:, int(b[0] * FINE):] = False
    ours = cells(land & who)
    ground = ours >= 8
    ground[:2], ground[-2:], ground[:, :2], ground[:, -2:] = False, False, False, False
    seeds = [(int(x / 2), int(y / 2)) for x, y, *_ in choose_cities(dict(m, gap=0, n=5), data["pop"], to, ground)]
    main = biggest(ground, seeds)
    near = np.zeros_like(main)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            near |= np.roll(main, (dy, dx), (0, 1))
    grow = np.where(near, ours, 0)
    grow[~main & (grow >= 8)] = 7
    rest = np.where(grow > 0, 0, cells(land))
    cities = choose_cities(m, data["pop"], to, main)
    lines, total = [], 0
    source = data["roads"] if m.get("roads") else data["rails"]
    for f in source:
        if f["properties"]["scalerank"] > m["rank"]:
            continue
        for s in line_strings(f):
            if not close(s, (lon, lat), reach):
                continue
            part = []
            for c in s:
                x, y = to(c)
                inside = 0 <= x < SIZE and 0 <= y < SIZE and near[int(y / 2), int(x / 2)]
                if inside:
                    part.append((x, y))
                if not inside or c is s[-1]:
                    if len(part) > 1:
                        q = thin_out(part)
                        lines.append([(round(a * 8), round(b * 8)) for a, b in q])
                        total += sum(math.dist(u, v) for u, v in zip(part, part[1:]))
                    part = []
    return dict(m, grow=grow, rest=rest, cities=cities, lines=lines, total=total * km / SIZE, main=main)


def write_data(maps):
    def rows(values, per):
        return "\n".join("  " + ",".join(str(v) for v in values[i:i + per]) + "," for i in range(0, len(values), per))
    out = ["// Made by: python tools/slimemold_pack.py from Natural Earth (public domain). See there.", "#pragma once",
           "#include <cstdint>", "namespace slimemold {",
           "struct City {\n  uint16_t x, y;  // tenths of a pixel\n  uint8_t size;   // 3 = the largest, where the slime starts\n"
           "  const char *name;\n};",
           "struct Map {\n  const char *id, *name, *lines_name;\n  float km;             // across the 480 pixels\n"
           "  const char *title;    // the corner for the writing\n  const City *city;\n  uint8_t cities;\n"
           "  const uint8_t *grow, *rest;  // where it can grow, and other land: 240 x 240 in runs, value 0-15 << 4 | length - 1\n"
           "  const int16_t *line;  // eighths of a pixel: how many points, then x, y of each; 0 ends\n};"]
    size = 0
    for m in maps:
        i = m["id"]
        out.append(f"static const City CITY_{i}[] = {{\n" + "\n".join(
            f"  {{{int(x * 10)}, {int(y * 10)}, {s}, \"{n}\"}}," for x, y, s, n in m["cities"]) + "\n};")
        for key in ("grow", "rest"):
            r = runs(m[key])
            size += len(r)
            out.append(f"static const uint8_t {key.upper()}_{i}[] = {{\n{rows(r, 40)}\n}};")
        flat = []
        for q in m["lines"]:
            flat += [len(q)] + [v for p in q for v in p]
        size += 2 * len(flat)
        out.append(f"static const int16_t LINE_{i}[] = {{\n{rows(flat + [0], 30)}\n}};")
    out.append("static const Map MAPS[] = {")
    for m in maps:
        i = m["id"]
        out.append(f"  {{\"{i}\", \"{m['name']}\", \"{'INTERSTATES' if m.get('roads') else 'RAILWAYS'}\", {m['at'][2]}, \"{m['title']}\", CITY_{i}, "
                   f"{len(m['cities'])}, GROW_{i}, REST_{i}, LINE_{i}}},")
    out += ["};", f"static const int NMAPS = {len(maps)};", "}  // namespace slimemold"]
    (FIRMWARE / "slimemold_data.h").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")
    print("slimemold_data.h:", size, "bytes of maps")


def write_font():
    chars = "".join(map(chr, range(32, 127)))

    def rows(values, per):
        return "\n".join("  " + ",".join(str(v) for v in values[i:i + per]) + "," for i in range(0, len(values), per))
    out = ["// Made by: python tools/slimemold_pack.py",
           "// The Inter typeface (SIL Open Font License 1.1), characters 32 to 126, 4 bits a pixel, a row starting on a new byte.",
           "#pragma once", "#include <cstdint>", "namespace slimemold {",
           "struct Glyph {\n  uint16_t at;\n  uint8_t w, h;\n  int8_t x, y;\n  uint8_t step;\n};"]
    for name, px, weight in (("BIG", 27, 700), ("MID", 19, 600), ("SMALL", 15, 600)):
        font = ImageFont.truetype(str(FIRMWARE / f".esphome/font/Inter@{weight}@False@v1.ttf"), px)
        glyphs, data = [], []
        for ch in chars:
            x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")
            w, h = (max(0, x1 - x0), max(0, y1 - y0)) if ch != " " else (0, 0)
            im = Image.new("L", (w + 1, h or 1))
            ImageDraw.Draw(im).text((-x0, -y0), ch, fill=255, font=font, anchor="ls")
            a = (np.asarray(im)[:h, :w].astype(int) * 15 + 127) // 255
            glyphs.append(f"{{{len(data)},{w},{h},{x0 if w else 0},{y0 if w else 0},{round(font.getlength(ch))}}}")
            for r in a:
                r = list(r) + [0] * (w % 2)
                data += [int(r[i]) << 4 | int(r[i + 1]) for i in range(0, len(r), 2)]
        out.append(f"static const uint8_t BITS_{name}[] = {{\n{rows(data, 40)}\n}};")
        out.append(f"static const Glyph FONT_{name}[] = {{\n{rows(glyphs, 8)}\n}};")
    out.append("}  // namespace slimemold")
    (FIRMWARE / "slimemold_font.h").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")


def look(m, folder: Path):
    im = np.zeros((CELLS, CELLS, 3), np.uint8)
    im[...] = (8, 12, 22)
    im[m["rest"] >= 8] = (22, 24, 26)
    im[m["main"]] = (48, 52, 40)
    pic = Image.fromarray(im).resize((960, 960), 0)
    d = ImageDraw.Draw(pic)
    for q in m["lines"]:
        d.line([(a / 4, b / 4) for a, b in q], fill=(120, 210, 255), width=2)
    for x, y, s, n in m["cities"]:
        d.ellipse([2 * x - 4 - 2 * s, 2 * y - 4 - 2 * s, 2 * x + 4 + 2 * s, 2 * y + 4 + 2 * s], outline=(255, 120, 80), width=2)
        d.text((2 * x + 10, 2 * y - 6), n, fill=(255, 255, 255))
    d.text((8, 8), f"{m['name']} {len(m['cities'])} cities, lines {m['total']:.0f} km, a cell {m['at'][2] / CELLS:.1f} km", fill=(255, 255, 0))
    pic.save(folder / f"{m['id']}.png")


def main():
    layers = dict(land="ne_10m_land", lakes="ne_10m_lakes", countries="ne_10m_admin_0_countries",
                  pop="ne_10m_populated_places", rails="ne_10m_railroads", more="ne_10m_railroads_north_america", roads="ne_10m_roads")
    for name in ("ne_10m_land", "ne_10m_lakes"):        # other firmwares' tools have fetched these already
        if not (STORE / f"{name}.geojson").exists() and (LOGS / f"{name}.geojson").exists():
            (STORE / f"{name}.geojson").write_bytes((LOGS / f"{name}.geojson").read_bytes())
    data = {k: layer(v) for k, v in layers.items()}
    data["rails"] += data.pop("more")
    data["lakes"] = [f for f in data["lakes"] if (f["properties"].get("scalerank") or 0) <= 2]
    data["roads"] = [f for f in data["roads"] if f["properties"].get("sov_a3") == "USA" and f["properties"].get("level") == "Interstate"
                     and f["properties"].get("type") == "Major Highway"]
    maps = [build(m, data) for m in MAPS]
    write_data(maps)
    write_font()
    for m in maps:
        print(f"{m['id']:11} {len(m['cities'])} cities, {m['main'].mean():.0%} of the picture, lines {m['total']:.0f} km in {len(m['lines'])} pieces")
    if "--look" in sys.argv:
        folder = Path(sys.argv[sys.argv.index("--look") + 1])
        folder.mkdir(parents=True, exist_ok=True)
        for m in maps:
            look(m, folder)


if __name__ == "__main__":
    main()
