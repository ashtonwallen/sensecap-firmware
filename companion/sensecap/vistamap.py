"""Map arrays for the scene firmwares that include firmware/vista.h (lookout, iceout, volcano).

Natural Earth vectors (public domain, naturalearthdata.com) are fetched once into logs/ and printed as C arrays:
line maps as longitude / latitude in 1/100 degree with runs of (start, count, kind), and a world land mask as
bits. Each companion's --make-map calls these and the output is saved as firmware/<name>_map.h.
"""
import json
import math

import httpx

from . import LOGS

NE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"
UA = {"User-Agent": "sensecap-screen/0.1"}


def natural_earth(name: str) -> list:
    raw = LOGS / f"{name}.geojson"
    if not raw.exists():
        LOGS.mkdir(exist_ok=True)
        with httpx.Client(headers=UA, timeout=300, follow_redirects=True) as h:
            r = h.get(NE + name + ".geojson")
            r.raise_for_status()
            raw.write_bytes(r.content)
    return json.loads(raw.read_text(encoding="utf-8"))["features"]


def _parts(g: dict) -> list:
    return {"LineString": [g["coordinates"]], "MultiLineString": g["coordinates"], "Polygon": g["coordinates"],
            "MultiPolygon": [r for p in g["coordinates"] for r in p]}.get(g["type"], [])


def line_map(prefix: str, comment: list[str], layers: list[tuple[str, int]], boxes: list[tuple], tol: float):
    """layers: (Natural Earth file, kind). boxes: (lon0, lat0, lon1, lat1, kind_offset) kept areas."""
    pts_out, runs = [], []
    for name, kind in layers:
        for ft in natural_earth(name):
            if not ft["geometry"]:
                continue
            for line in _parts(ft["geometry"]):
                for lon0, lat0, lon1, lat1, off in boxes:
                    run = []
                    for c in list(line) + [None]:
                        if c is not None and lon0 <= c[0] <= lon1 and lat0 <= c[1] <= lat1:
                            if not run or math.dist(c[:2], run[-1]) >= tol:
                                run.append(c[:2])
                            continue
                        if len(run) > 1:
                            runs.append((len(pts_out), len(run), kind + off))
                            pts_out.extend(run)
                        run = []
    print("#pragma once")
    for c in comment:
        print("// " + c)
    print(f"static const int16_t {prefix}_PTS[{len(pts_out) * 2}] = {{")
    flat = [str(round(v * 100)) for p in pts_out for v in p]
    for i in range(0, len(flat), 20):
        print("  " + ",".join(flat[i:i + 20]) + ",")
    print("};")
    print(f"static const uint16_t {prefix}_RUNS[{len(runs) * 3}] = {{")
    flat = [str(v) for r in runs for v in r]
    for i in range(0, len(flat), 24):
        print("  " + ",".join(flat[i:i + 24]) + ",")
    print("};")


def land_mask(prefix: str, comment: list[str], w: int, h: int, lat_top: float, lat_bottom: float):
    """A w x h equirectangular land mask (longitude -180..180), one bit per pixel, rows top to bottom."""
    from PIL import Image, ImageDraw
    img = Image.new("1", (w, h), 0)
    d = ImageDraw.Draw(img)

    def xy(c):
        return (c[0] + 180) / 360 * w, (lat_top - c[1]) / (lat_top - lat_bottom) * h

    for ft in natural_earth("ne_110m_land"):
        g = ft["geometry"]
        polys = [g["coordinates"]] if g["type"] == "Polygon" else g["coordinates"]
        for poly in polys:
            d.polygon([xy(c) for c in poly[0]], fill=1)
            for hole in poly[1:]:
                d.polygon([xy(c) for c in hole], fill=0)
    data = img.tobytes()
    print("#pragma once")
    for c in comment:
        print("// " + c)
    print(f"static const int {prefix}_W = {w}, {prefix}_H = {h};")
    print(f"static const uint8_t {prefix}_BITS[{len(data)}] = {{")
    for i in range(0, len(data), 30):
        print("  " + ",".join(str(b) for b in data[i:i + 30]) + ",")
    print("};")
