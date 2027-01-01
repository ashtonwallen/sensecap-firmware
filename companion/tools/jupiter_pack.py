"""Makes the map and the winds inside the Jupiter firmware from Hubble's two newest maps of the planet.
From companion/:  uv run --with scipy --with opencv-python-headless python tools/jupiter_pack.py

What it does:
  1. Downloads the OPAL programme's Jupiter maps of 11-12 December 2025 (MAST, CC BY 4.0) to logs/jupiter, once: two
     whole turns of the planet, 9 h 25 min apart, 10 pixels a degree, and the published wind table used as a check.
  2. Measures the winds from the two maps: first how far each latitude slid from one to the other, then what is left
     over from place to place, then how far the rings of the Great Red Spot and of Oval BA turned.
  3. Grades the first map for the screen: brightness and local contrast, and one factor for all colour.
  4. Writes firmware/jupiter/jupiter.bin, firmware/jupiter_data.h and firmware/jupiter_font.h.
The maps are laid out with north up, east to the right; column 0 is System III longitude 0."""
import io
import sys
import time
import urllib.request
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sensecap import FIRMWARE, LOGS  # noqa: E402
from sensecap.picrelay import UA  # noqa: E402

CACHE = LOGS / "jupiter"
OPAL = "https://archive.stsci.edu/missions/hlsp/opal/cycle32/jupiter/hlsp_opal_hst_wfc3-uvis_jupiter-2025"
FILES = {
    "a.tif": OPAL + "a_f395n-f502n-f631n_v1_globalmap.tif", "b.tif": OPAL + "b_f395n-f502n-f631n_v1_globalmap.tif",
    "a.f631n.fits": OPAL + "a_f631n_v1_globalmap.fits", "b.f631n.fits": OPAL + "b_f631n_v1_globalmap.fits",
    "a.f395n.fits": OPAL + "a_f395n_v1_globalmap.fits", "b.f395n.fits": OPAL + "b_f395n_v1_globalmap.fits",
    "winds.txt": "https://atmos.nmsu.edu/planetary_datasets/hstimages.txt",
}
HOURS = 33894 / 3600                     # between the two maps (readme: 07:24:09 and 16:49:03 UT)
W, H = 3600, 1800
LAT = 90 - (np.arange(H) + .5) / 10      # planetographic, as in the maps
EQ, POL = 71492e3, 66854e3               # metres, the readme's
E2 = 1 - (POL / EQ) ** 2
_s = np.sin(np.radians(LAT))
EAST = EQ * np.cos(np.radians(LAT)) / np.sqrt(1 - E2 * _s * _s) * np.radians(1)   # metres in a degree of longitude
NORTH = EQ * (1 - E2) / (1 - E2 * _s * _s) ** 1.5 * np.radians(1)                 # and of latitude

# The planet is carried in strips, each at one steady speed, cut where the wind is strongest against its neighbours.
CUTS = [38.5, 33.5, 28.5, 21.0, 12.0, -10.2, -29.0, -37.4, -46.5]                  # latitudes, north to south
SPEEDS = [0.0, .08, -.05, .33, -.02, .28, -.0073, .0283, .02, .03]                # degrees of longitude an hour
CUT_HALF = .8                            # degrees either side over which one strip fades into the next
# Two vortices whose rings were timed: centre (pixels of the first map) and half axes (pixels)
SPOT = (382.3, 1126.9, 59.2, 41.8)
OVAL = (1472.2, 1236.8, 28.8, 20.1)

# Sizes the firmware counts on: a turn is 2^24, the winds and colours are 512 columns round, rows 180/512 of a degree.
COLS, ROWS = 512, 512
WIND_TOP, WIND_ROWS = 56, 400            # to 70 degrees
TINT_TOP, TINT_ROWS = 28, 456            # to 80 degrees
TINT_STRIDE = COLS + 16                  # the first columns again at the end, so a pair can be read across the seam
WIND_STEP = .5 / 127                     # degrees an hour in one step of a wind byte
FULL_TOP, FULL_ROWS = 496, 904           # rows of the big map kept at full size: 40.4 N to 50 S
MID_W, MID_TOP, MID_ROWS = 1440, 40, 640
TILE = 64                                # the small eddies: 64 x 64 nodes over 45 degrees
WEIGHTS = np.array([.114, .587, .299], np.float32)   # blue, green, red to brightness


def fetch():
    CACHE.mkdir(parents=True, exist_ok=True)
    for name, url in FILES.items():
        p = CACHE / name
        if p.exists():
            continue
        print("fetching", url)
        with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": UA}), timeout=120) as r:
            p.write_bytes(r.read())
        time.sleep(1)


def read_fits(path: Path) -> np.ndarray:
    raw, at, head = path.read_bytes(), 0, {}
    done = False
    while not done:
        for k in range(36):
            card = raw[at + k * 80:at + k * 80 + 80].decode("ascii")
            if card[8] == "=":
                head[card[:8].strip()] = card[10:].split("/")[0].strip()
            done |= card.startswith("END ")
        at += 2880
    shape = int(head["NAXIS2"]), int(head["NAXIS1"])
    kind = {-32: ">f4", -64: ">f8", 16: ">i2"}[int(head["BITPIX"])]
    return np.frombuffer(raw, kind, shape[0] * shape[1], at).reshape(shape).astype(np.float32)


def published() -> np.ndarray:
    """Garcia-Melendo and Sanchez-Lavega (Icarus 152, 2001): latitude and wind in m/s."""
    rows = []
    for line in (CACHE / "winds.txt").read_text(encoding="latin-1").splitlines():
        try:
            v = [float(x) for x in line.split()]
        except ValueError:
            continue
        if len(v) >= 3 and abs(v[0]) < 90:
            rows.append((v[0], v[2]))
    a = np.array(sorted(rows))
    return np.interp(LAT[::-1], a[:, 0], a[:, 1], left=0, right=0)[::-1]


# ---- the winds --------------------------------------------------------------------------------------------------------
def measure_winds():
    """Degrees an hour east and north at every pixel, and the mean east wind of every row."""
    import cv2
    from scipy.ndimage import gaussian_filter, gaussian_filter1d, map_coordinates, median_filter
    mode = ("nearest", "wrap")

    def detail(name):
        y = np.asarray(Image.open(CACHE / name)).astype(np.float32) @ np.array([.35, .45, .2], np.float32)
        return gaussian_filter(y, (.7, 1), mode=mode) - gaussian_filter(y, (4, 25), mode=mode)
    a, b = detail("a.tif"), detail("b.tif")

    # How far each row slid: the shift that matches the two maps best.
    smooth = lambda x: gaussian_filter1d(x, 2.5, axis=0)  # noqa: E731
    c = np.fft.irfft(np.fft.rfft(b, axis=1) * np.conj(np.fft.rfft(a, axis=1)), n=W, axis=1)
    c = smooth(c) / (np.sqrt(smooth((a * a).sum(1)) * smooth((b * b).sum(1)))[:, None] + 1)
    c = np.roll(c, W // 2, 1)[:, W // 2 - 80:W // 2 + 81]
    k, good, r = np.clip(c.argmax(1), 1, 159), c.max(1), np.arange(H)
    bend = (c[r, k - 1] - c[r, k + 1]) / (2 * (c[r, k - 1] - 2 * c[r, k] + c[r, k + 1]) - 1e-9)
    jet = (k - 80 + bend) / 10 * EAST / HOURS / 3600             # m/s
    pub = published()
    m = (abs(LAT) < 55) & (good > .5)
    print(f"jets against the published profile within 55 degrees: correlation {np.corrcoef(jet[m], pub[m])[0, 1]:.3f}, "
          f"middle difference {np.median(abs(jet[m] - pub[m])):.1f} m/s, offset {np.median(jet[m] - pub[m]):.1f} m/s")
    # Where the match is poor (near the poles) the published wind stands in, 4 m/s lower like the rest.
    jet = np.where((good < .5) | (abs(jet - pub + 4) > 45) | (abs(LAT) > 66), pub - 4, jet)
    jet = gaussian_filter1d(median_filter(jet, 7), 2.5) * np.clip((80 - abs(LAT)) / 10, 0, 1)
    row = jet * 3600 / EAST                                      # degrees an hour

    # What is left once every row is slid back: eddies, and the way round the vortices.
    spread = lambda x: np.sqrt(gaussian_filter(x * x, (12, 40), mode=mode)) + 1.5  # noqa: E731
    pad = 256
    wide = lambda x: np.pad(np.clip(128 + x / spread(x) * 45, 0, 255), ((0, 0), (pad, pad)), mode="wrap").astype(np.float32)  # noqa: E731,E501
    yy, xx = np.mgrid[0:H, 0:W + 2 * pad].astype(np.float32)
    slid = np.clip(xx + (row * HOURS * 10)[:, None].astype(np.float32), 0, W + 2 * pad - 1)
    top, end = 100, 1700
    a8 = wide(a)[top:end].astype(np.uint8)
    b8 = np.clip(cv2.remap(wide(b), slid, yy, cv2.INTER_CUBIC), 0, 255)[top:end].astype(np.uint8)
    f = np.zeros(a8.shape + (2,), np.float32)
    for win, levels in ((31, 2), (21, 1), (15, 0)):
        f = cv2.calcOpticalFlowFarneback(a8, b8, f, .5, levels, win, 5, 7, 1.5,
                                         cv2.OPTFLOW_USE_INITIAL_FLOW | cv2.OPTFLOW_FARNEBACK_GAUSSIAN)
        f = np.stack([cv2.medianBlur(np.clip(f[..., i], -22, 22), 5) for i in (0, 1)], -1)
    yy, xx = np.mgrid[0:end - top, 0:a8.shape[1]].astype(np.float32)

    def match(f):
        w, z = cv2.remap(b8.astype(np.float32), xx + f[..., 0], yy + f[..., 1], cv2.INTER_LINEAR), a8.astype(np.float32)
        g = lambda v: cv2.GaussianBlur(v, (0, 0), 9)  # noqa: E731
        mw, mz = g(w), g(z)
        return ((g(w * z) - mw * mz) / np.sqrt((g(w * w) - mw ** 2) * (g(z * z) - mz ** 2) + 1))[:, pad:-pad]
    sure = np.zeros((H, W), np.float32)
    sure[top:end] = np.clip(match(f), 0, 1)
    print(f"the two maps agree locally: {np.median(match(f * 0)):.2f} with the jets alone, {np.median(sure[top:end]):.2f} with the eddies")
    move = np.zeros((H, W, 2), np.float32)
    move[top:end] = f[:, pad:-pad]
    sure = sure ** 2 + 1e-3
    fade = np.clip((68 - abs(LAT)) / 6, 0, 1)[:, None]
    fade = fade * fade * (3 - 2 * fade)
    g = lambda x: gaussian_filter(x, 3.5, mode=mode)  # noqa: E731
    norm = g(sure)
    east = row[:, None] + g(move[..., 0] * .1 / HOURS * sure) / norm * fade
    north = -g(move[..., 1] * .1 / HOURS * sure) / norm * fade

    # The insides of the two vortices are too plain for that. Their rings are turned against each other instead.
    maps = {k: read_fits(CACHE / k) for k in FILES if k.endswith(".fits")}
    th = np.arange(720) * 2 * np.pi / 720

    def turned(vortex, move_x, rho):
        """Degrees anticlockwise that a ring at rho of the radius turned between the maps, per filter, and the match."""
        cx, cy, ax, ay = vortex
        out = []
        for filt in ("f631n", "f395n"):
            lines = []
            for name, x0 in (("a", cx), ("b", cx + move_x)):
                o = sum(map_coordinates(maps[f"{name}.{filt}.fits"], [cy + (rho + d) * ay * np.sin(th), x0 + (rho + d) * ax * np.cos(th)], order=1)
                        for d in (-.03, 0, .03))
                lines.append(o - gaussian_filter1d(o, 70, mode="wrap"))
            k = np.fft.irfft(np.fft.rfft(lines[1]) * np.conj(np.fft.rfft(lines[0])))
            k = np.roll(k / np.sqrt((lines[0] ** 2).sum() * (lines[1] ** 2).sum()), 360)[120:600]
            out.append((-(int(k.argmax()) - 240) / 2, float(k.max())))
        return out
    for name, vortex, move_x in (("Great Red Spot", SPOT, -.7), ("Oval BA", OVAL, 2.8)):
        print(name, "ring: degrees turned in 9.4 h (match), red and violet filter")
        print("  " + "  ".join(f"{rho:.2f}: " + "/".join(f"{d:.0f}({q:.2f})" for d, q in turned(vortex, move_x, rho)) for rho in np.arange(.15, 1.5, .1)))

    def put_vortex(vortex, radii, degrees, drift, r0, r1):
        """A smooth fit to those, blended into the field between r0 and r1 of the radius."""
        nonlocal east, north
        cx, cy, ax, ay = vortex[0], vortex[1], vortex[2] / 10, vortex[3] / 10
        yy, xx = np.mgrid[0:H, 0:W]
        dx, dy = (xx - cx) / 10, -(yy - cy) / 10
        r = np.hypot(dx / ax, dy / ay)
        om = np.radians(np.interp(r, radii, degrees)) / HOURS
        k = np.clip((r1 - r) / (r1 - r0), 0, 1)
        k = k * k * (3 - 2 * k)
        east, north = east * (1 - k) + k * (drift - om * dy * ax / ay), north * (1 - k) + k * (om * dx * ay / ax)
    put_vortex(SPOT, [0, .65, .85, .95, 1.05, 1.15, 1.25, 1.35, 1.5], [46, 48, 41, 29, 18, 13, 9, 4, 1], SPEEDS[6], 1.2, 1.5)
    put_vortex(OVAL, [0, .3, .5, .85, 1.0, 1.2, 1.4, 1.6], [30, 60, 105, 105, 45, 16, 7, 2], SPEEDS[7], 1.1, 1.5)
    return east, north, row


def tidy(east, north):
    """The winds on the chip's grid, with no sources or sinks: what a stream function can carry, and the jets."""
    import cv2
    from scipy.linalg import solve_banded
    small = lambda x: cv2.resize(x.astype(np.float32), (COLS, ROWS), interpolation=cv2.INTER_AREA)  # noqa: E731
    e, n = small(east), small(north)
    hx, hy = 360 / COLS, 180 / ROWS
    area = cv2.resize((EAST * NORTH).astype(np.float32)[:, None], (1, ROWS), interpolation=cv2.INTER_AREA)[:, 0]
    area = np.maximum(area / area.max(), .05)[:, None]
    jets = e.mean(1, keepdims=True)
    a, b = area * (e - jets), area * n
    want = np.fft.rfft(np.gradient(a, hy, axis=0) + (np.roll(b, -1, 1) - np.roll(b, 1, 1)) / (2 * hx), axis=1)
    psi = np.zeros_like(want)
    for k in range(1, want.shape[1]):
        m = np.zeros((3, ROWS))
        m[0, 1:] = m[2, :-1] = 1 / hy ** 2
        m[1] = -2 / hy ** 2 - (2 - 2 * np.cos(2 * np.pi * k / COLS)) / hx ** 2
        psi[:, k] = solve_banded((1, 1), m, want[:, k])
    psi = np.fft.irfft(psi, n=COLS, axis=1)
    return np.gradient(psi, hy, axis=0) / area, (np.roll(psi, -1, 1) - np.roll(psi, 1, 1)) / (2 * hx) / area, jets[:, 0]


def eddy_tiles():
    """Two patterns of small whirls, about 7 degrees across, that the chip slides over each other. Made up: they only
    keep one pass of the clouds from looking like the last."""
    rng, k = np.random.default_rng(5), np.fft.fftfreq(TILE, 1 / TILE)
    kx, ky = np.meshgrid(k, k)
    r = np.hypot(kx, ky)
    amp = np.where(r > 0, np.exp(-((r - 6) / 2.5) ** 2) / np.maximum(r, 1), 0)
    out = []
    for _ in range(2):
        f = np.fft.fft2(np.fft.ifft2(np.fft.fft2(rng.normal(size=(TILE, TILE))) * amp).real)
        uv = np.stack([np.fft.ifft2(1j * ky * f).real, np.fft.ifft2(1j * kx * f).real], -1)
        out.append(np.clip(np.round(uv / uv.std() * 36), -127, 127).astype(np.int8))
    return np.stack(out)


# ---- the picture ---------------------------------------------------------------------------------------------------------
def blur(x, sx, sy=None):
    import cv2
    p = cv2.copyMakeBorder(x, 0, 0, 300, 300, cv2.BORDER_WRAP)
    return cv2.GaussianBlur(p, (0, 0), sigmaX=sx, sigmaY=sy or sx, borderType=cv2.BORDER_REPLICATE)[:, 300:-300]


def grade():
    """Hubble's map (blue, green, red) as the screen should show it. The colours are the map's own: only brightness is
    curved, fine and middling detail lifted, and all colour raised by one factor."""
    import cv2
    x = cv2.imread(str(CACHE / "a.tif")).astype(np.float32)
    for top in (True, False):            # beyond the last seen row, near the poles, the mean colour of that row goes on
        edge = 62 if top else H - 1 - 82
        fill = np.median(x[edge], axis=0)
        x[:edge] = fill if top else x[:edge]
        if not top:
            x[edge:] = fill
    # Two of Hubble's pictures meet at column 2911, and the clouds of the equator had moved on in between. The step in
    # brightness is spread over 6 degrees to either side.
    there = np.interp(np.arange(H), [840, 870, 960, 990], [0, 1, 1, 0])[:, None]
    step = cv2.GaussianBlur(x[:, 2915:2920].mean(1) - x[:, 2903:2908].mean(1), (0, 0), sigmaX=.01, sigmaY=3) * there
    for side, cols in ((.5, np.arange(2851, 2911)), (-.5, np.arange(2911, 2971))):
        x[:, cols] += side * step[:, None] * np.clip(1 - abs(cols - 2910.5) / 60, 0, 1)[None, :, None]
    for c in range(2907, 2916):              # the join itself is a few columns wide
        x[:, c] += ((x[:, 2906] * (2916 - c) + x[:, 2916] * (c - 2906)) / 10 - x[:, c]) * there
    x *= np.array([1.0, .985, 1.015], np.float32)          # the brightest zones a touch warmer than the filters make them
    y = x @ WEIGHTS
    tint = x - y[..., None]
    soft = lambda d, m: m * np.tanh(d / m)  # noqa: E731
    fine, mid = blur(y, .7), blur(y, 2.2)
    out = np.clip((y - 45) / 167, 0, 1.15) ** .95 * 228 + 8 + soft((fine - mid) * 1.8, 34) + soft((mid - blur(y, 16, 9)) * .75, 34)
    out = np.where(out > 215, 215 + 38 * np.tanh((out - 215) / 38), out)
    # The maps are brightened towards the poles to undo the shading of the disk, and too much at the very edge.
    out *= 1 - .2 * np.clip((abs(LAT) - 64) / 16, 0, 1)[:, None] ** 1.5
    k = np.clip(out / np.maximum(y, 20), .75, 1.3)
    return np.clip(out[..., None] + tint * 1.28 * k[..., None], 0, 255)


def jpeg(y, quality):
    b = io.BytesIO()
    Image.fromarray(np.round(np.clip(y, 0, 255)).astype(np.uint8)).save(b, "JPEG", quality=quality, optimize=True)
    return b.getvalue()


def planes(g):
    import cv2
    y = g @ WEIGHTS
    full = jpeg(y[FULL_TOP:FULL_TOP + FULL_ROWS], 88)
    mid = cv2.resize(y, (MID_W, MID_W // 2), interpolation=cv2.INTER_AREA)
    # Towards the poles the globe squeezes the map sideways; blurred to match, it doesn't flicker as it turns.
    for r in range(MID_W // 2):
        squeeze = 1 / max(.12, np.cos(np.radians(90 - (r + .5) * 180 / (MID_W // 2))))
        if squeeze > 1.5:
            mid[r:r + 1] = blur(mid[r:r + 1], (squeeze - 1.3) * .55, .01)
    small = cv2.resize(g, (COLS, ROWS), interpolation=cv2.INTER_AREA)
    grey = small @ WEIGHTS
    tint = np.stack([np.clip(np.round(small[..., 2] - grey), -127, 127), np.clip(np.round(small[..., 0] - grey), -127, 127)], -1)
    base = np.round(cv2.resize(blur(y, 8), (COLS, ROWS), interpolation=cv2.INTER_AREA)).astype(np.uint8)
    three = np.concatenate([(tint + 128).astype(np.uint8), base[..., None]], -1)[TINT_TOP:TINT_TOP + TINT_ROWS]
    three = np.pad(three, ((0, 0), (0, TINT_STRIDE - COLS), (0, 0)), mode="wrap").transpose(0, 2, 1)     # a row of each by turns
    return full, jpeg(mid[MID_TOP:MID_TOP + MID_ROWS], 90), three


# ---- lettering ------------------------------------------------------------------------------------------------------------
def write_font():
    chars = "".join(map(chr, range(32, 127))) + "\u00b0\u00d7"     # degree and times signs, as 127 and 128

    def rows(values, per):
        return "\n".join("  " + ",".join(str(v) for v in values[i:i + per]) + "," for i in range(0, len(values), per))
    out = ["// Made by: python tools/jupiter_pack.py",
           "// The Inter typeface (SIL Open Font License 1.1), characters 32 to 126, then the degree and times signs, 4 bits a",
           "// pixel, a row starting on a new byte.", "#pragma once", "#include <cstdint>", "namespace jupiter {",
           "struct Glyph {\n  uint16_t at;\n  uint8_t w, h;\n  int8_t x, y;\n  uint8_t step;\n};"]
    for name, size, weight in (("BIG", 29, 700), ("MID", 19, 600), ("SMALL", 16, 500)):
        font = ImageFont.truetype(str(FIRMWARE / f".esphome/font/Inter@{weight}@False@v1.ttf"), size)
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
        out.append(f"static const uint8_t BITS_{name}[] = {{\n{rows(data, 32)}\n}};")
        out.append(f"static const Glyph FONT_{name}[] = {{\n{rows(glyphs, 6)}\n}};")
    out.append("}  // namespace jupiter")
    (FIRMWARE / "jupiter_font.h").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")


def main():
    fetch()
    east, north, row = measure_winds()
    e, n, jets = tidy(east, north)
    wind = np.clip(np.round(np.stack([e, n], -1) / WIND_STEP), -127, 127)
    wind = (wind + 128).astype(np.uint8)
    lat = 90 - (np.arange(ROWS) + .5) * 180 / ROWS
    strength = np.sqrt((n ** 2).mean(1))
    strength = np.convolve(np.pad(strength, 15, mode="edge"), np.ones(31) / 31, "valid") * np.clip((72 - abs(lat)) / 8, 0, 1)
    tiles = eddy_tiles()
    both = np.sqrt(2 * (tiles.astype(float) ** 2).mean())
    gain = np.clip(np.round(.6 * strength / WIND_STEP / both * 1024), 0, 255).astype(int)     # in 1/1024
    full, mid, tint = planes(grade())
    parts = {"WIND": np.pad(wind, ((0, 0), (0, 1), (0, 0)), mode="wrap")[WIND_TOP:WIND_TOP + WIND_ROWS].tobytes(), "TINT": tint.tobytes(), "EDDY": (tiles.astype(np.int16) + 128).astype(np.uint8).tobytes(), "MID": mid, "FULL": full}
    at, blob, index = 0, b"", []
    for name, data in parts.items():
        data += b"\0" * (-len(data) % 16)
        index.append(f"static const uint32_t {name}_AT = {at}, {name}_LEN = {len(data)};")
        at, blob = at + len(data), blob + data
    (FIRMWARE / "jupiter").mkdir(exist_ok=True)
    (FIRMWARE / "jupiter/jupiter.bin").write_bytes(blob)

    mph = 2.23694
    speed = lambda a, b: max(((row * EAST / 3600)[i] * mph, LAT[i]) for i in range(H) if a <= LAT[i] <= b)  # noqa: E731
    spot_w, spot_h = 2 * SPOT[2] / 10 * EAST[1127] / 1609.34, 2 * SPOT[3] / 10 * NORTH[1127] / 1609.34
    oval_w = 2 * OVAL[2] / 10 * EAST[1236] / 1609.34
    rim = np.radians(41) / HOURS / 3600 * .85 * np.sqrt((spot_w ** 2 + spot_h ** 2) / 8) * 1609.34 * mph
    facts = {"SPOT_WIDE": spot_w, "SPOT_TALL": spot_h, "SPOT_HOURS": 360 / 47 * HOURS, "SPOT_MPH": rim, "OVAL_WIDE": oval_w,
             "NORTH_JET_MPH": speed(15, 35)[0], "NORTH_JET_LAT": speed(15, 35)[1],
             "EQ_N_MPH": speed(3, 12)[0], "EQ_N_LAT": speed(3, 12)[1], "EQ_S_MPH": speed(-12, -3)[0], "EQ_S_LAT": speed(-12, -3)[1]}
    num = lambda v, f: "  " + ",\n  ".join(", ".join(format(x, f) for x in v[i:i + 16]) for i in range(0, len(v), 16))  # noqa: E731
    turn = lambda deg: round(deg / 360 * (1 << 24))  # noqa: E731
    h = ["// Made by: python tools/jupiter_pack.py", "// Where things are in jupiter/jupiter.bin, and the winds' numbers. A whole turn is 2^24.",
         "#pragma once", "#include <cstdint>", "namespace jupiter {", *index,
         f"static const int COLS = {COLS}, WIND_TOP = {WIND_TOP}, WIND_ROWS = {WIND_ROWS}, TINT_TOP = {TINT_TOP}, TINT_ROWS = {TINT_ROWS}, TINT_STRIDE = {TINT_STRIDE};",
         f"static const int FULL_W = {W}, FULL_TOP = {FULL_TOP}, FULL_ROWS = {FULL_ROWS}, MID_W = {MID_W}, MID_TOP = {MID_TOP}, MID_ROWS = {MID_ROWS};",
         f"static const float WIND_STEP = {WIND_STEP:.7f}f;  // degrees an hour in one step of a wind byte",
         f"static const int STRIPS = {len(SPEEDS)};",
         f"static const float STRIP_SPEED[] = {{{', '.join(f'{v}f' for v in SPEEDS)}}};  // degrees an hour",
         f"static const float STRIP_CUT[] = {{{', '.join(f'{v}f' for v in CUTS)}}};  // latitude between two strips",
         f"static const float CUT_HALF = {CUT_HALF}f;",
         "struct Vortex {\n  int32_t x, y, a, b;  // centre (y from the north pole down) and half axes\n};",
         "static const Vortex VORTEX[] = {" + ", ".join(f"{{{turn(v[0] / 10)}, {turn(v[1] / 10)}, {turn(v[2] / 10)}, {turn(v[3] / 10)}}}" for v in (SPOT, OVAL)) + "};",
         "// Measured on the maps, for the facts card: miles, hours, miles an hour, degrees",
         "static const float " + ", ".join(f"{k} = {v:.1f}f" for k, v in facts.items()) + ";",
         "// The jets: mean east wind of each row, in 1/256 steps",
         f"static const int16_t JET[] = {{\n{num([round(float(v) / WIND_STEP * 256) for v in jets], 'd')}}};",
         "// Strength of the small added eddies, in 1/1024: six tenths of the measured north-south wind of the latitude",
         f"static const uint8_t EDDY_GAIN[] = {{\n{num(list(gain), 'd')}}};", "}  // namespace jupiter"]
    (FIRMWARE / "jupiter_data.h").write_text("\n".join(h) + "\n", encoding="utf-8", newline="\n")
    write_font()
    print({k: len(v) for k, v in parts.items()}, "total", len(blob))
    print({k: round(float(v), 1) for k, v in facts.items()})


if __name__ == "__main__":
    main()
