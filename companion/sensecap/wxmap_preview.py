"""Draws firmware/wxmap.h onto a PIL image the way radar.h / lightning.h do, for previews on the PC."""
import re

from PIL import ImageDraw

from . import FIRMWARE

COAST, LAKE, STATE, COUNTRY = (79, 138, 120), (63, 111, 130), (60, 78, 100), (96, 112, 134)
_data = None


def load():
    global _data
    if _data is None:
        src = (FIRMWARE / "wxmap.h").read_text(encoding="utf-8")
        pts = list(map(int, re.search(r"PTS\[\d+\] = \{(.*?)\};", src, re.S).group(1).replace("\n", "").strip(",").split(",")))
        runs = [tuple(map(int, m)) for m in re.findall(r"\{(\d+),(\d+),(\d+)\}", re.search(r"RUNS\[\d+\] = \{(.*?)\};", src, re.S).group(1))]
        towns = [(n, int(x), int(y), int(t)) for n, x, y, t in re.findall(r'\{"([^"]+)", (-?\d+), (-?\d+), (\d)\}', src)]
        _data = (pts, runs, towns)
    return _data


def draw_map(im, ppm: float, cx: float, cy: float, towns: bool = True):
    pts, runs, tw = load()
    d = ImageDraw.Draw(im)
    mpp = 1 / ppm
    for start, count, layer in runs:
        if layer == 0 and mpp >= 0.45 or layer == 1 and mpp < 0.45:
            continue
        col = (COAST, COAST, LAKE, STATE, COUNTRY)[layer]
        xy = [(cx + pts[(start + i) * 2] / 10 * ppm, cy - pts[(start + i) * 2 + 1] / 10 * ppm) for i in range(count)]
        d.line(xy, fill=col, width=1)
    if not towns:
        return
    for name, x, y, tier in tw:
        if tier == 0 and mpp >= 0.45 or tier == 1 and mpp >= 1.5:
            continue
        sx, sy = cx + x / 10 * ppm, cy - y / 10 * ppm
        if name == "PORTLAND":
            d.ellipse([sx - 4, sy - 4, sx + 4, sy + 4], outline=(255, 255, 255))
            d.text((sx + 7, sy - 6), name, fill=(255, 255, 255))
        else:
            d.rectangle([sx - 1, sy - 1, sx + 1, sy + 1], fill=(138, 155, 176))
            d.text((sx + 5, sy - 6), name, fill=(138, 155, 176))
