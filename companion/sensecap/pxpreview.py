"""Helpers to draw, on the PC, roughly what a pixels.h firmware shows: its 5x7 font (read from
firmware/pixels.h), RGB565-ish colours and the run-length base maps of flowmap.py. Used for preview PNGs only."""
import re

import numpy as np
from PIL import Image

from . import FIRMWARE

_glyphs: dict[str, list[int]] | None = None
_ORDER = [" "] + [chr(c) for c in range(65, 91)] + [str(d) for d in range(10)] + list(".,:!?-+/'%*()><#")


def glyphs() -> dict[str, list[int]]:
    global _glyphs
    if _glyphs is None:
        src = (FIRMWARE / "pixels.h").read_text(encoding="utf-8")
        body = src[src.index("static const uint8_t G[][7]"):]
        rows = re.findall(r"\{(\d+), (\d+), (\d+), (\d+), (\d+), (\d+), (\d+)\}", body)
        _glyphs = {ch: list(map(int, r)) for ch, r in zip(_ORDER, rows)}
    return _glyphs


def rgb(h: int) -> tuple[int, int, int]:
    return (h >> 16) & 255, (h >> 8) & 255, h & 255


class Canvas:
    def __init__(self, w=480, h=480, fill=0x000000):
        self.a = np.zeros((h, w, 3), dtype=np.uint8)
        self.a[:] = rgb(fill)
        self.w, self.h = w, h

    def rect(self, x, y, w, h, c):
        x0, y0, x1, y1 = max(0, x), max(0, y), min(self.w, x + w), min(self.h, y + h)
        if x1 > x0 and y1 > y0:
            self.a[y0:y1, x0:x1] = rgb(c) if isinstance(c, int) else c

    def darken(self, x, y, w, h):
        x0, y0, x1, y1 = max(0, x), max(0, y), min(self.w, x + w), min(self.h, y + h)
        self.a[y0:y1, x0:x1] //= 4

    def put(self, x, y, c):
        if 0 <= x < self.w and 0 <= y < self.h:
            self.a[y, x] = rgb(c) if isinstance(c, int) else c

    def disc(self, cx, cy, r, c):
        for j in range(-r, r + 1):
            for i in range(-r, r + 1):
                if i * i + j * j <= r * r + r // 2:
                    self.put(cx + i, cy + j, c)

    def text(self, x, y, s, c, sc=1):
        g = glyphs()
        for i, ch in enumerate(str(s).upper()):
            rows = g.get(ch, g[" "])
            for r in range(7):
                for k in range(5):
                    if rows[r] & (16 >> k):
                        self.rect(x + (i * 6 + k) * sc, y + r * sc, sc, sc, c)

    @staticmethod
    def tw(s, sc):
        return len(s) * 6 * sc - sc if s else 0

    def save(self, path):
        Image.fromarray(self.a).save(path)


def decode_rle(code: str, w: int = 480) -> np.ndarray:
    vals, cnt = [], 0
    for ch in code:
        if ch.isdigit():
            cnt = cnt * 10 + int(ch)
            continue
        vals += [0 if ch == "." else ord(ch) - 64] * (cnt or 1)
        cnt = 0
    a = np.array(vals, dtype=np.uint8)
    return a[: len(a) - len(a) % w].reshape(-1, w)


def base_map(lines: list[str], view: int, map_h: int) -> np.ndarray:
    g = np.zeros((map_h, 480), dtype=np.uint8)
    for ln in lines:
        f = ln.split("\t")
        if f[0] == "base" and int(f[1]) == view:
            part = decode_rle(f[3])
            r = int(f[2])
            g[r:r + part.shape[0]] = part[: map_h - r]
    return g


def places(lines: list[str], view: int):
    for ln in lines:
        f = ln.split("\t")
        if f[0] == "places" and int(f[1]) == view and len(f) > 2 and f[2]:
            for item in f[2].split(";"):
                x, y, side, home, name = item.split(",", 4)
                yield int(x), int(y), int(side), int(home), name


def draw_base(cv: Canvas, lines, view, map_h, pal: list[int], dot=0x8A9BB0, home=0xEEF2F6, label=0x8A9BB0):
    g = base_map(lines, view, map_h)
    lut = np.array([rgb(c) for c in pal], dtype=np.uint8)
    cv.a[:map_h] = lut[np.minimum(g, 6)]
    for x, y, side, hm, name in places(lines, view):
        cv.rect(x - 1, y - 1, 3, 3, home if hm else dot)
        w = cv.tw(name, 2)
        tx = x - 7 - w if side else x + 7
        cv.text(tx + 1, y - 6, name, 0x02060A, 2)
        cv.text(tx, y - 7, name, home if hm else label, 2)
