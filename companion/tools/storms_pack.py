"""Packs the storms for the Famous Storms firmware: firmware/storms/storms.bin (weather and base maps) and
firmware/storms_index.h (names, times, tracks, notes, places).

From the ERA5 cut-outs of storms_fetch.py, every hour is resampled onto the map's own grid (a node every 6 pixels):
  u, v   10 m wind to the right and up the screen, in steps of 0.38 m/s (+128)
  r, s   rain and snow (as water), 40 * sqrt(mm an hour)
  p      sea-level pressure, 1.6 steps a hPa from 890 hPa
Precipitation is what fell in the hour before, so each value is the mean of the hours either side.

The five fields are cut into blocks of 8 x 8 nodes x 8 hours, turned into frequencies (a 3-D cosine transform, as in
a JPEG with time as the third side), rounded, and coded with an adaptive binary range coder (LZMA's). That holds the
wind to about 0.3 m/s and makes a storm about a thirtieth of its size. storms.h undoes it in the same order.

From companion/:  uv run python tools/storms_pack.py"""
import re
import sys
import zlib
from datetime import timedelta
from pathlib import Path

import numpy as np
from scipy.fft import dctn, idctn
from scipy.ndimage import gaussian_filter, map_coordinates

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from sensecap import FIRMWARE, LOGS  # noqa: E402
from storms_list import MAP_H, MAP_W, STORMS  # noqa: E402

CELL, GX, GY, ORG_X, ORG_Y = 6, 88, 72, -21, -9   # the grid starts a little off the map, so streams can blow in
WIND, RAIN, P0, PSTEP = 0.38, 40.0, 890.0, 1.6
Q = {"u": 4.0, "v": 4.0, "r": 9.0, "s": 9.0, "p": 3.0}
SLOPE = 0.05                                      # how much coarser the fine detail is kept
CH = "uvrsp"
SCAN = sorted(((t, y, x) for t in range(8) for y in range(8) for x in range(8)), key=lambda k: (sum(k), k))


# ---- range coder (LZMA's, 11-bit probabilities) -------------------------------------------------------------------
class Coder:
    def __init__(self):
        self.low, self.range, self.cache, self.pending, self.out = 0, 0xFFFFFFFF, 0, 1, bytearray()
        self.p = {}

    def bit(self, ctx, b):
        p = self.p.get(ctx, 1024)
        bound = (self.range >> 11) * p
        if b:
            self.low += bound
            self.range -= bound
            self.p[ctx] = p - (p >> 5)
        else:
            self.range = bound
            self.p[ctx] = p + ((2048 - p) >> 5)
        while self.range < 1 << 24:
            self.range = (self.range << 8) & 0xFFFFFFFF
            self._shift()

    def raw(self, b):
        self.range >>= 1
        if b:
            self.low += self.range
        while self.range < 1 << 24:
            self.range = (self.range << 8) & 0xFFFFFFFF
            self._shift()

    def _shift(self):
        if self.low < 0xFF000000 or self.low > 0xFFFFFFFF:
            carry = self.low >> 32
            self.out.append((self.cache + carry) & 255)
            self.out.extend([(255 + carry) & 255] * (self.pending - 1))
            self.pending, self.cache = 0, (self.low >> 24) & 255
        self.pending += 1
        self.low = (self.low << 8) & 0xFFFFFFFF

    def done(self) -> bytes:
        for _ in range(5):
            self._shift()
        return bytes(self.out[1:])                 # the first byte is always 0

    def number(self, ctx, n):
        """n >= 1: how many bits it has (each an adaptive choice), then the bits below the top one."""
        k = n.bit_length() - 1
        for i in range(k):
            self.bit((*ctx, min(i, 11)), 1)
        self.bit((*ctx, min(k, 11)), 0)
        for i in range(k - 1, -1, -1):
            if i == k - 1:
                self.bit((*ctx, 12 + min(k, 11)), n >> i & 1)
            else:
                self.raw(n >> i & 1)


def code_fields(f: dict[str, np.ndarray]) -> tuple[bytes, dict]:
    """f[ch] = bytes [hour, GY, GX]. Returns the stream and the decoded fields, for checking."""
    co, out = Coder(), {}
    hours = f["u"].shape[0]
    chunks = -(-hours // 8)
    quant = {}
    k = np.add.outer(np.add.outer(np.arange(8), np.arange(8)), np.arange(8))
    for ch in CH:
        a = f[ch].astype(np.float64) - 128
        a = np.concatenate([a, np.repeat(a[-1:], chunks * 8 - hours, 0)])
        b = a.reshape(chunks, 8, GY // 8, 8, GX // 8, 8).transpose(0, 2, 4, 1, 3, 5)
        step = Q[ch] * (1 + SLOPE * k)
        c = dctn(b, axes=(3, 4, 5), norm="ortho") / step
        q = np.where(np.abs(c) < 0.62, 0, np.round(c)).astype(int)   # a wide dead zone: tiny ripples aren't worth a bit
        quant[ch] = q
        r = idctn(q * step, axes=(3, 4, 5), norm="ortho").transpose(0, 3, 1, 4, 2, 5).reshape(-1, GY, GX)
        out[ch] = np.clip(np.round(r[:hours]) + 128, 0, 255).astype(np.uint8)
    scan = np.array([t * 64 + y * 8 + x for t, y, x in SCAN])
    for n in range(chunks):
        for c, ch in enumerate(CH):
            for by in range(GY // 8):
                left = 0
                for bx in range(GX // 8):
                    block = quant[ch][n, by, bx].reshape(-1).copy()
                    block[0], left = block[0] - left, block[0]        # the mean, as a change from the block before
                    line = block[scan]
                    nz = np.flatnonzero(line)
                    last = int(nz[-1]) + 1 if len(nz) else 0
                    co.number(("L", c), last + 1)
                    small = np.minimum(np.abs(block), 2).tolist()
                    for i, v in enumerate(line[:last].tolist()):
                        t, y, x = SCAN[i]
                        j = t * 64 + y * 8 + x
                        near = ((small[j - 64] if t else 0) + (small[j - 8] if y else 0) + (small[j - 1] if x else 0))
                        if i < last - 1:
                            co.bit(("Z", c, min(t + y + x, 7), near), int(v != 0))
                        if v:
                            co.raw(int(v < 0))
                            co.number(("M", c, 0 if i == 0 else 1 + min(near, 3)), abs(v))
    return co.done(), out


def code_map(g: np.ndarray) -> bytes:
    """The base map: each pixel is the one to its left, or the one above, or something else."""
    co = Coder()
    h, w = g.shape
    up = [0] * (w + 2)
    for row in g.tolist():
        a, now = 0, [0] * (w + 2)
        for x, v in enumerate(row, 1):
            b, c, d = up[x], up[x - 1], up[x + 1]
            ctx = a * 8 + (a == b) * 4 + (b == c) * 2 + (b == d)
            co.bit(("S", ctx), int(v != a))
            if v != a:
                other = 1
                if a != b:
                    co.bit(("U", a), int(v != b))
                    other = v != b
                if other:
                    n = 1
                    for i in (2, 1, 0):
                        co.bit(("V", a, n), v >> i & 1)
                        n = n * 2 + (v >> i & 1)
            a = now[x] = v
        up = now
    return co.done()


# ---- weather -------------------------------------------------------------------------------------------------------
def load(st):
    return np.load(LOGS / "storms" / f"{st.id}.npz")


def resample(st, d) -> dict[str, np.ndarray]:
    at = [[st.latlon(ORG_X + CELL * i, ORG_Y + CELL * j) for i in range(GX)] for j in range(GY)]
    la, lo = np.array(at)[..., 0], np.array(at)[..., 1]
    rc = [(float(d["lat0"]) - la) * 4, (lo - float(d["lon0"])) * 4]

    def samp(a):
        return np.stack([map_coordinates(x, rc, order=1, mode="nearest") for x in a])
    # which way north points on the screen at each node
    def pos(dla):
        return np.array([[st.xy(la[j, i] + dla, lo[j, i])[:2] for i in range(GX)] for j in range(GY)])
    n = pos(0.01) - pos(0)
    nx, ny = n[..., 0] / np.hypot(*n.transpose(2, 0, 1)), -n[..., 1] / np.hypot(*n.transpose(2, 0, 1))
    u, v = samp(d["u"]), samp(d["v"])
    rain = np.clip(d["r"] - d["s"], 0, None) * 1000
    snow = np.clip(d["s"], 0, None) * 1000

    def water(a):
        a = np.clip(samp(gaussian_filter(a, (0, 0.5, 0.5))), 0, None)
        a = (a[:-1] + a[1:]) / 2
        return np.where(a < 0.02, 0, a)
    byte = lambda a: np.clip(np.round(a), 0, 255).astype(np.uint8)  # noqa: E731
    return {"u": byte((u * ny + v * nx)[:-1] / WIND + 128), "v": byte((v * ny - u * nx)[:-1] / WIND + 128),
            "r": byte(np.sqrt(water(rain)) * RAIN), "s": byte(np.sqrt(water(snow)) * RAIN),
            "p": byte((samp(gaussian_filter(d["p"], (0, 0.7, 0.7)))[:-1] / 100 - P0) * PSTEP)}


def track(st, d):
    """Follows the low from its seed hour both ways. Returns [(x, y, hPa, mph) or None] per hour: where it is on the
    screen, its pressure, and the strongest wind within 600 miles of it."""
    seed_h, seed_la, seed_lo = st.seed
    first, last = st.low if st.low else (0, st.hours - 1)
    p = gaussian_filter(d["p"][:-1] / 100, (0, 0.8, 0.8))
    lat0, lon0 = float(d["lat0"]), float(d["lon0"])
    la = lat0 - np.arange(p.shape[1])[:, None] / 4
    lo = lon0 + np.arange(p.shape[2])[None, :] / 4
    out = [None] * st.hours

    def find(h, a, b, reach):
        dist = np.hypot(la - a, (lo - b) * np.cos(np.radians(a)))
        cost = np.where(dist < reach, p[h] + st.pull * dist, 9e9)
        j, i = np.unravel_index(cost.argmin(), cost.shape)
        j, i = min(max(j, 1), p.shape[1] - 2), min(max(i, 1), p.shape[2] - 2)

        def off(m, c, q):                          # the bottom of a parabola through three points
            e = m - 2 * c + q
            return 0 if e <= 1e-6 else float(np.clip((m - q) / (2 * e), -0.5, 0.5))
        raw = d["p"][h, max(0, j - 2):j + 3, max(0, i - 2):i + 3].min() / 100
        return (lat0 - (j + off(p[h, j - 1, i], p[h, j, i], p[h, j + 1, i])) / 4,
                lon0 + (i + off(p[h, j, i - 1], p[h, j, i], p[h, j, i + 1])) / 4, float(raw))
    pos = {seed_h: find(seed_h, seed_la, seed_lo, 3)}
    for way, end in ((1, last), (-1, first)):
        a, b = pos[seed_h][:2]
        va = vb = 0.0
        for h in range(seed_h + way, end + way, way):
            n = find(h, a + va * 0.7, b + vb * 0.7, st.reach)
            va, vb = 0.6 * va + 0.4 * (n[0] - a), 0.6 * vb + 0.4 * (n[1] - b)
            a, b = n[:2]
            pos[h] = n
    hs = sorted(pos)
    ll = np.array([pos[h] for h in hs])
    smooth = np.column_stack([gaussian_filter(ll[:, k], 1.5, mode="nearest") for k in (0, 1)] + [ll[:, 2]])
    for h, (a, b, m) in zip(hs, smooth):
        x, y, _ = st.xy(a, b)
        near = np.hypot(la - a, (lo - b) * np.cos(np.radians(a))) < 600 / 69
        out[h] = (x, y, float(m), float((np.hypot(d["u"][h], d["v"][h]) * near).max() * 2.23694))
    return out


# ---- base map --------------------------------------------------------------------------------------------------------
def base_map(st) -> np.ndarray:
    from PIL import Image, ImageDraw

    from sensecap.flowmap import COAST, LAKE, LAND, NATION, STATE, WATER, _geo, _lines, _rings
    res = "50m" if st.half >= 700 else "10m"
    img = Image.new("L", (MAP_W, MAP_H), WATER)
    draw = ImageDraw.Draw(img)

    def project(ring):
        """Screen points, or None when nothing of it is within 35 degrees: far shapes turn inside out on this map."""
        a = np.radians(np.asarray(ring, float)[:, :2])
        b, c = np.radians(st.lat), a[:, 0] - np.radians(st.lon)
        cosd = np.sin(b) * np.sin(a[:, 1]) + np.cos(b) * np.cos(a[:, 1]) * np.cos(c)
        if cosd.max() < 0.82:
            return None
        k = 2 / np.maximum(1e-3, 1 + cosd) * 3958.8 * (MAP_W / 2) / st.half
        x = MAP_W / 2 + k * np.cos(a[:, 1]) * np.sin(c)
        y = MAP_H / 2 - k * (np.cos(b) * np.sin(a[:, 1]) - np.sin(b) * np.cos(a[:, 1]) * np.cos(c))
        if x.max() < -4 or x.min() > MAP_W + 4 or y.max() < -4 or y.min() > MAP_H + 4:
            return None
        return list(zip(x.tolist(), y.tolist()))
    coast, shores = [], []
    for kind, fill, hole, keep in (("land", LAND, WATER, coast), ("lakes", WATER, LAND, shores)):
        for f in _geo(f"ne_{res}_{kind}"):
            for outer, holes in _rings(f["geometry"]):
                p = project(outer)
                if not p:
                    continue
                xs, ys = zip(*p)
                small = 3 if kind == "lakes" else 1.5
                if max(xs) - min(xs) < small and max(ys) - min(ys) < small:
                    continue
                draw.polygon(p, fill=fill)
                keep.append(p)
                for h in holes:
                    q = project(h)
                    if q:
                        draw.polygon(q, fill=hole)
                        keep.append(q)
    for name, cls in ((f"ne_{res}_admin_1_states_provinces_lines", STATE),
                      (f"ne_{res}_admin_0_boundary_lines_land", NATION)):
        for f in _geo(name):
            who = {str(v) for k, v in (f.get("properties") or {}).items() if k.lower() == "adm0_a3"}
            if cls == STATE and res == "10m" and not who & {"USA", "CAN", "AUS"}:
                continue                           # the detailed file has every county and department in the world
            for ln in _lines(f["geometry"]):
                p = project(ln)
                if p:
                    draw.line(p, fill=cls)
    for sets, cls in ((shores, LAKE), (coast, COAST)):
        for p in sets:
            draw.line(p + p[:1], fill=cls)
    return np.array(img, np.uint8)


# ---- the two files ---------------------------------------------------------------------------------------------------
def place_labels(st, places) -> list[tuple]:
    """(x, y, side, bright, name) for the names that fit: side 0 writes to the right of the dot, 1 to the left."""
    boxes = [(0, 0, 352, 52), (380, 0, 100, 44)]     # the texts at the top
    out = []
    for name, la, lo in places:
        bright = name.startswith("*")
        name = name.lstrip("*")
        x, y = (round(v) for v in st.xy(la, lo)[:2])
        w = len(name) * 12 - 2
        for side, bx in ((0, x + 8), (1, x - 8 - w)):
            b = (bx, y - 8, w, 17)
            if (b[0] < 3 or b[0] + w > MAP_W - 3 or y < 8 or y > MAP_H - 10
                    or any(b[0] < o[0] + o[2] and o[0] < b[0] + b[2] and b[1] < o[1] + o[3] and o[1] < b[1] + b[3]
                           for o in boxes)):
                continue
            boxes += [b, (x - 4, y - 4, 9, 9)]
            out.append((x, y, side, int(bright), name))
            break
        else:
            print(f"  {st.id}: no room for {name}")
    return out


def note_hour(st, when: str) -> float:
    md, h = when.split(" ")
    t = st.t0.replace(month=int(md[:2]), day=int(md[3:5]), hour=0) + timedelta(hours=float(h))
    return (t - st.t0).total_seconds() / 3600


ALPHABET = re.compile(r"[A-Z0-9 .,:!?\-+/'%*()]*$")       # what the screen's font can draw


def check(text: str, most: int) -> str:
    if not ALPHABET.match(text) or len(text) > most:
        raise SystemExit(f"bad text ({len(text)}/{most}): {text}")
    return text


def main():
    from storms_list import TEXT
    blob, rows, total = bytearray(), [], 0
    for st in STORMS:
        d, tx = load(st), TEXT[st.id]
        if d["p"].shape[0] != st.hours + 1:
            raise SystemExit(f"{st.id}: run storms_fetch.py again")
        f = resample(st, d)
        wx, back = code_fields(f)
        bm = code_map(base_map(st))
        err = {c: float(np.abs(back[c].astype(int) - f[c]).std()) for c in CH}
        tr = track(st, d)
        low = min((q[2], h) for h, q in enumerate(tr) if q)
        top = float(np.hypot(d["u"], d["v"]).max()) * 2.23694
        print(f"{st.id:13} {st.hours:3} h  map {len(bm):6}  weather {len(wx):6}  low {low[0]:.0f} at hour {low[1]}, "
              f"top wind {top:.0f} mph, errors " + " ".join(f"{c} {e:.2f}" for c, e in err.items()), flush=True)
        at = len(blob)
        blob += bm + wx
        total += st.hours
        v = st.id
        out = []
        out.append(f"static const int16_t T_{v}[] = {{" + ",".join(
            f"{round(q[0] * 10)},{round(q[1] * 10)},{round(q[2] * 10)},{round(q[3])}" if q else "0,0,0,0" for q in tr) + "};")
        notes = [(round(note_hour(st, w) * 10), check(s, 38)) for w, s in tx.notes]
        if any(not 0 <= h < st.hours * 10 for h, _ in notes) or notes != sorted(notes):
            raise SystemExit(f"{v}: notes outside the storm or out of order: {notes}")
        out.append(f"static const Note N_{v}[] = {{" + ", ".join(f'{{{h}, "{s}"}}' for h, s in notes) + "};")
        labs = place_labels(st, tx.places)
        out.append(f"static const Place L_{v}[] = {{" + ", ".join(
            f'{{{x}, {y}, {s}, {b}, "{check(n, 16)}"}}' for x, y, s, b, n in labs) + "};")
        facts = ", ".join(f'"{check(s.replace("{low}", f"{low[0]:.0f}"), 32)}"' for s in tx.facts)
        day0 = (st.t0.replace(hour=0) - st.t0.replace(year=1970, month=1, day=1, hour=0)).days
        rows.append((out, f'    {{"{v}", "{check(tx.name, 24)}", "{check(tx.zone[1], 4)}", {tx.zone[0]}, {st.t0.year}, '
                          f"{day0 * 24 + st.t0.hour}, {st.hours}, {at}, {len(bm)}, {at + len(bm)}, {len(wx)}, T_{v}, N_{v}, "
                          f"{len(notes)}, L_{v}, {len(labs)}, {{{facts}}}}},"))
    (FIRMWARE / "storms").mkdir(exist_ok=True)
    (FIRMWARE / "storms" / "storms.bin").write_bytes(blob)
    h = ["// Made by companion/tools/storms_pack.py from storms_list.py: don't edit by hand.",
         "// Weather: ERA5 (Copernicus Climate Change Service). Map: Natural Earth.", "#pragma once", "#include <cstdint>",
         "namespace storms {",
         "struct Note { int16_t at; const char *text; };                  // hours * 10 from the start",
         "struct Place { int16_t x, y; uint8_t side, bright; const char *name; };",
         "struct Storm {",
         "  const char *id, *name, *zone;      // zone: the clock's name, tz hours from UTC",
         "  int tz, year;",
         "  int32_t start;                     // hours since 1970 UTC",
         "  int hours;",
         "  uint32_t map_at, map_len, wx_at, wx_len;  // in storms.bin",
         "  const int16_t *track;              // x * 10, y * 10, hPa * 10, mph per hour; hPa 0 = no low",
         "  const Note *notes;", "  int nnotes;", "  const Place *places;", "  int nplaces;", "  const char *facts[5];", "};",
         f"static const int NSTORMS = {len(rows)}, MAX_HOURS = {max(s.hours for s in STORMS)};",
         f"static const int CELL = {CELL}, GX = {GX}, GY = {GY}, ORG_X = {ORG_X}, ORG_Y = {ORG_Y};",
         f"static const float WIND = {WIND}f, RAIN = {RAIN}f, P0 = {P0}f, PSTEP = {PSTEP}f, SLOPE = {SLOPE}f;",
         "static const float QUANT[5] = {" + ", ".join(f"{Q[c]}f" for c in CH) + "};   // u, v, rain, snow, pressure",
         f"static const uint32_t BIN_SIZE = {len(blob)}, BIN_CRC = 0x{zlib.crc32(bytes(blob)):08X}u;"]
    for out, _ in rows:
        h += out
    h += ["static const Storm STORMS[NSTORMS] = {"] + [r for _, r in rows] + ["};", "}  // namespace storms", ""]
    (FIRMWARE / "storms_index.h").write_text("\n".join(h), encoding="utf-8", newline="\n")
    print(f"{total} hours, {len(blob) / 1024:.0f} KB")


if __name__ == "__main__":
    main()
