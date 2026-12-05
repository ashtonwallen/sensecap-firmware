"""Renders what a flowfw.h firmware (currents, jetstream, fronts, swell, smoke) would show, from the feed's cache.

Mirrors flow.h / flowfw.h and each firmware's particle style closely enough to judge colours, speeds and
crest spacing: base map classes and labels, particles stepped for a few seconds of frames with the trail fade,
the top line, the legend and the bottom strip, using the screen's own 5x7 font from pixels.h.

Run (after `python -m sensecap.<id> --print --once --view N` has filled logs/<id>_cache.json):
  uv run python tools/flow_preview.py <id> [--view N] [--step S] [--frames 160] [--out file.png]
"""
import argparse
import importlib
import math
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sensecap import FIRMWARE, LOGS  # noqa: E402
from sensecap import flowfeed as ff  # noqa: E402
from sensecap.flowmap import labels  # noqa: E402

W, MAP_H, CELL, GW, GH = 480, ff.MAP_H, ff.CELL, ff.GW, ff.GH
COL = [0x050D18, 0x172229, 0x5C9C8A, 0x2F5870, 0x33465A, 0x5A6C84, 0x222F3A]


def rgb(h):
    return np.array([(h >> 16) & 255, (h >> 8) & 255, h & 255], dtype=np.float32)


# ---- the 5x7 font -------------------------------------------------------------------------------------------
def _font():
    src = (FIRMWARE / "pixels.h").read_text(encoding="utf-8")
    body = src[src.index("static const uint8_t G[][7]"):]
    rows = [list(map(int, m.split(","))) for m in re.findall(r"\{([\d, ]+)\}", body[:body.index("};")])]
    order = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:!?-+/'%*()><#"
    return {ch: rows[i] for i, ch in enumerate(order) if i < len(rows)}


FONT = _font()


def text(img, x, y, s, col, sc=1):
    c = rgb(col) if isinstance(col, int) else col
    for i, ch in enumerate(s.upper()):
        g = FONT.get(ch, FONT[" "])
        for r in range(7):
            for k in range(5):
                if g[r] & (16 >> k):
                    x0, y0 = x + (i * 6 + k) * sc, y + r * sc
                    if 0 <= x0 < img.shape[1] and 0 <= y0 < img.shape[0]:
                        img[y0:y0 + sc, x0:x0 + sc] = c


def tw(s, sc):
    return len(s) * 6 * sc - sc if s else 0


# ---- per-firmware styles (mirrors of the .h files) ------------------------------------------------------------
def kfun(scale, unit, power):
    return lambda spu: scale * np.power((np.floor(np.minimum(spu, 255)) + 0.5) * unit, power) / (np.floor(np.minimum(spu, 255)) + 0.5)


def classes(x, breaks):
    return np.searchsorted(np.asarray(breaks, dtype=np.float32), x, side="right")


STYLES = {
    "currents": dict(unit=0.05, breaks=[0.2, 0.4, 0.7, 1.0, 1.5, 2.2, 3.0], k=kfun(1.0, 0.05, 0.6), still=0.03,
                     cls="speed", sea=True, gamma=1.3, decay=1, marks={2: ".4", 4: "1", 6: "2.2"}, legend_unit="MPH"),
    "jetstream": dict(unit=2.0, breaks=[50, 70, 90, 110, 130, 150, 180], k=kfun(0.09, 2.0, 0.7), still=3,
                      cls="speed", gamma=1.35, decay=1, marks={2: "70", 4: "110", 6: "150"}, legend_unit="MPH"),
    "fronts": dict(unit=1.0, breaks=[5, 20, 32, 45, 58, 70, 82], k=kfun(0.2, 1.0, 0.7), still=0.5, cls="temp",
                   gamma=1.3, decay=1, marks={2: "20", 4: "45", 6: "70"}, legend_unit="*F"),
    "smoke": dict(unit=1.0, k=kfun(0.2, 1.0, 0.7), still=0.5, cls="pick", gamma=1.2, decay=1,
                  marks={1: "9", 2: "20", 3: "35", 4: "55", 6: "DUST"}, legend_unit=""),
    "swell": dict(breaks=[1, 2, 3, 5, 8, 12, 18], cls="crest", sea=True, gamma=1.2, decay=5, particles=350,
                  marks={1: "1", 3: "3", 5: "8", 7: "18"}, legend_unit="FT"),
}


def sample(f, x, y):
    fx = np.clip((x - CELL / 2) / CELL, 0, GW - 1.001)
    fy = np.clip((y - CELL / 2) / CELL, 0, GH - 1.001)
    i, j = fx.astype(int), fy.astype(int)
    tx, ty = fx - i, fy - j
    k = j * GW + i
    out = []
    for a in f:
        out.append(a[k] * (1 - tx) * (1 - ty) + a[k + 1] * tx * (1 - ty) + a[k + GW] * (1 - tx) * ty
                   + a[k + GW + 1] * tx * ty)
    return out


def pick(a, x, y, phase):
    fx = np.clip((x - CELL / 2) / CELL, 0, GW - 1.001)
    fy = np.clip((y - CELL / 2) / CELL, 0, GH - 1.001)
    i, j = fx.astype(int), fy.astype(int)
    i = i + (fx - i > ((phase & 15) + 0.5) / 16)
    j = j + (fy - j > ((phase >> 4) + 0.5) / 16)
    return a[j * GW + i]


class Sim:
    def __init__(self, st, field, cls_grid, rng):
        self.st, self.cls, self.rng = st, cls_grid, rng
        raw = np.frombuffer(bytes.fromhex(field), dtype=np.uint8).reshape(-1, 3).astype(np.float32)
        self.u, self.v, self.a = raw[:, 0] - 128, raw[:, 1] - 128, raw[:, 2]
        self.n = st.get("particles", 2600)
        self.x = np.zeros(self.n)
        self.y = np.zeros(self.n)
        self.age = np.zeros(self.n, int)
        self.life = np.zeros(self.n, int)
        self.bright = np.zeros(self.n, int)
        self.phase = np.zeros(self.n, int)
        self.trail = np.zeros((MAP_H, W), np.uint8)
        self.parity = 0

    def wet(self, x, y):
        ix, iy = x.astype(int), y.astype(int)
        ok = (ix >= 0) & (iy >= 0) & (ix < W) & (iy < MAP_H)
        out = np.zeros(len(x), bool)
        out[ok] = self.cls[iy[ok], ix[ok]] == 0
        return out

    def mark(self, x, y, t):
        x, y = x.astype(int), y.astype(int)
        ok = (x >= 0) & (y >= 0) & (x < W) & (y < MAP_H)
        x, y, t = x[ok], y[ok], t[ok]
        old = self.trail[y, x]
        keep = (old & 31) <= (t & 31)
        self.trail[y[keep], x[keep]] = t[keep]

    def spawn(self, m):
        k = int(m.sum())
        self.x[m] = self.rng.random(k) * W
        self.y[m] = self.rng.random(k) * MAP_H
        self.age[m] = 0
        r = self.rng.integers(0, 2 ** 31, k)
        crest = self.st["cls"] == "crest"
        self.life[m] = (70 + r % 120) if crest else (50 + r % 110)
        lo = r & 3
        self.bright[m] = np.where(lo == 0, 31, np.where(lo == 1, 26 if crest else 25, 21 if crest else 19))
        self.phase[m] = (r >> 8) & 255
        if self.st.get("sea"):
            bad = m.copy()
            bad[m] = ~self.wet(self.x[m], self.y[m])
            self.life[bad] = 4
            self.age[bad] = 4

    def step(self):
        st = self.st
        dead = self.age >= self.life
        self.spawn(dead)
        live = ~dead
        if st["cls"] == "crest":
            return self.step_crest(live)
        x, y = self.x[live], self.y[live]
        su, sv, sa = sample((self.u, self.v, self.a), x, y)
        spu = np.hypot(su, sv)
        if st["cls"] == "speed":
            c = classes(spu * st["unit"], st["breaks"])
        elif st["cls"] == "temp":
            c = classes(sa - 60, st["breaks"])
        else:
            c = pick(self.a, x, y, self.phase[live]).astype(int) & 7
        k = st["k"](spu)
        still = spu * st["unit"] < st["still"]
        dx, dy = np.where(still, 0, su * k), np.where(still, 0, -sv * k)
        ok = np.ones(len(x), bool)
        if st.get("sea"):
            ok = self.wet(x, y)
        age, life = self.age[live], self.life[live]
        b = self.bright[live].copy()
        b = np.where(age < 6, b * (age + 1) // 7, b)
        left = life - age
        b = np.where(left < 10, b * left // 10, b)
        b = np.maximum(b, 2)
        t = ((c & 7) << 5 | b).astype(np.uint8)
        nx, ny = x + dx, y + dy
        steps = np.clip(np.maximum(np.abs(nx.astype(int) - x.astype(int)), np.abs(ny.astype(int) - y.astype(int))), 1, 12)
        for s in range(1, 13):
            m = ok & (steps >= s)
            if not m.any():
                break
            fr = s / steps[m]
            self.mark(x[m].astype(int) + (nx[m].astype(int) - x[m].astype(int)) * fr,
                      y[m].astype(int) + (ny[m].astype(int) - y[m].astype(int)) * fr, t[m])
        idx = np.flatnonzero(live)
        self.x[idx], self.y[idx] = nx, ny
        self.age[idx] = np.where(ok, age + 1, life)
        off = (nx < -2) | (ny < -2) | (nx >= W + 2) | (ny >= MAP_H + 2)
        self.age[idx[off]] = life[off]

    def step_crest(self, live):
        x, y = self.x[live], self.y[live]
        su, sv, sa = sample((self.u, self.v, self.a), x, y)
        m = np.hypot(su, sv)
        ok = (m >= 6) & (sa >= 1) & self.wet(x, y)
        idx = np.flatnonzero(live)
        self.age[idx[~ok]] = self.life[idx[~ok]]
        idx, x, y, su, sv, sa, m = idx[ok], x[ok], y[ok], su[ok], sv[ok], sa[ok], m[ok]
        period, ux, uy, feet = m / 6, su / m, -sv / m, sa * 0.328
        c = classes(feet, self.st["breaks"])
        gap, hl = 8 + 1.5 * period, 8 + np.minimum(16, feet * 1.2)
        age, life = self.age[idx], self.life[idx]
        b = self.bright[idx].copy()
        b = np.where(age < 8, b * (age + 1) // 9, b)
        left = life - age
        b = np.where(left < 12, b * left // 12, b)
        for k in range(3):
            cx, cy = x - ux * gap * k, y - uy * gap * k
            h = hl - k * 1.5
            bk = b * (4 - k) // 4
            for t in range(-24, 25):
                mm = np.abs(t) <= h.astype(int)
                e = t / (h + 1)
                bow = 0.25 * h * e * e
                px_, py_ = cx + -uy * t - ux * bow, cy + ux * t - uy * bow
                bt = (bk * (1 - e * e)).astype(int)
                mm &= (bt >= 2) & self.wet(px_, py_)
                if mm.any():
                    self.mark(px_[mm], py_[mm], ((c[mm] & 7) << 5 | bt[mm]).astype(np.uint8))
        self.x[idx], self.y[idx] = x + ux * 0.045 * period, y + uy * 0.045 * period
        self.age[idx] = age + 1
        nx, ny = self.x[idx], self.y[idx]
        off = (nx < -2) | (ny < -2) | (nx >= W + 2) | (ny >= MAP_H + 2)
        self.age[idx[off]] = life[off]

    def fade(self):
        d = self.st["decay"]
        rows = self.trail[self.parity::2]
        b = rows & 31
        rows[:] = np.where(b > d, rows - d, 0)
        self.parity ^= 1


def render(fid, v, step, frames, out):
    mod = importlib.import_module(f"sensecap.{fid}")
    feed = mod.FEED
    st = STYLES[fid]
    store = ff.Store(feed)
    if not store.has(v):
        sys.exit(f"no cached data for {feed.regions[v].view.name}: run python -m sensecap.{fid} --print --once --view {v}")
    grid = feed.grid_of(v)
    line = ff.field_line(feed, store, v, step).split("\t")[3]
    meta = ff.meta_line(feed, store, v, step).split("\t")
    sim = Sim(st, line, grid, np.random.default_rng(1))
    for _ in range(frames):
        sim.step()
        sim.fade()
    ramp = [rgb(h) for h in mod.RAMP]
    pal = [rgb(h) for h in COL]
    img = np.zeros((480, 480, 3), np.float32)
    img[:MAP_H] = np.array(pal)[np.clip(grid, 0, 6)]
    # labels
    r = feed.regions[v]
    for x, y, side, home, name in labels(r.view, ff.TAKEN, home=r.home[0]):
        if y < 9 or y >= MAP_H - 9:
            continue
        col = 0xFFFFFF if home else 0x8A9BB0
        w = tw(name, 2)
        tx = x - 7 - w if side else x + 8
        if home:
            for a in range(32):
                an = a * 0.19635
                xx, yy = x + round(math.cos(an) * 6), y + round(math.sin(an) * 6)
                img[yy, xx] = rgb(col)
            img[y - 2:y + 3, x - 2:x + 3] = rgb(col)
        else:
            img[y - 1:y + 2, x - 1:x + 2] = rgb(0x02060A)
            img[y, x] = rgb(col)
        text(img, tx + 1, y - 6, name, 0x02060A, 2)
        text(img, tx, y - 7, name, col, 2)
    # legend
    x0, y0, sw = 306, MAP_H - 30, 19
    img[y0:MAP_H - 2, x0:W - 4] *= 0.25
    for c in range(8):
        img[y0 + 5:y0 + 10, x0 + 8 + c * sw:x0 + 8 + c * sw + sw - 1] = ramp[c]
    for m, s in st["marks"].items():
        text(img, x0 + 8 + m * sw - tw(s, 1) // 2, y0 + 14, s, 0x8A9BB0, 1)
    if st["legend_unit"]:
        text(img, W - 6 - tw(st["legend_unit"], 1), y0 + 14, st["legend_unit"], 0x50627A, 1)
    # trails over sea and land pixels only
    t = sim.trail
    on = (t > 0) & (grid <= 1)
    bb = (t & 31).astype(np.float32) / 31
    tt = np.power(bb, st["gamma"])
    cc = (t >> 5).astype(int)
    rc = np.array(ramp)[cc]
    base = img[:MAP_H]
    base[on] = base[on] + (rc[on] - base[on]) * tt[on][:, None]
    # top line and strip
    slot = ff.slot_label(feed.steps[step], step, store.epoch(v, step))
    text(img, 9, 9, slot, 0x02060A, 2)
    text(img, 8, 8, slot, 0xEEF2F6 if step == 0 else 0xFFB547, 2)
    vn = r.view.name
    text(img, W - 8 - tw(vn, 2) + 1, 9, vn, 0x02060A, 2)
    text(img, W - 8 - tw(vn, 2), 8, vn, 0xEEF2F6, 2)
    img[MAP_H:] = rgb(0x0D1925)
    img[MAP_H] = rgb(0x233649)
    ns = len(feed.steps)
    sw2 = (W - 24) / ns
    for i in range(ns):
        col = (0xEEF2F6 if step == 0 else 0xFFB547) if i == step else 0x1B2D40
        img[MAP_H + 5:MAP_H + 9, 12 + int(i * sw2) + 1:12 + int(i * sw2) + int(sw2) - 1] = rgb(col)
    c1 = int(meta[5]) if len(meta) > 5 else 0
    l1col = ramp[c1] + (rgb(0xEEF2F6) - ramp[c1]) * 0.35
    text(img, 12, MAP_H + 15, meta[3][:25], l1col, 3)
    text(img, 12, MAP_H + 42, meta[4][:38], 0x8A9BB0, 2)
    out = Path(out or LOGS / "previews" / f"{fid}_v{v}_s{step}.png")
    out.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).save(out)
    print(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("id")
    ap.add_argument("--view", type=int, default=0)
    ap.add_argument("--step", type=int, default=0)
    ap.add_argument("--frames", type=int, default=160)
    ap.add_argument("--out")
    a = ap.parse_args()
    render(a.id, a.view, a.step, a.frames, a.out)


if __name__ == "__main__":
    main()
