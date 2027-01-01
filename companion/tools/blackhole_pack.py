"""Traces the light round the black holes of the Black Hole firmware and packs what the screen looks up:
firmware/blackhole/blackhole.bin, firmware/blackhole_data.h (where each part starts) and firmware/blackhole_font.h.

  uv run python tools/blackhole_pack.py          (from companion/; about two minutes, needs clang++ on PATH)

Lengths are in units of G M / c^2, times in G M / c^3.

  1. A hole that doesn't spin (Schwarzschild). Every light path lies in a plane and depends only on how wide it passes
     (b), so one table does for every tilt: 1 / r along the path for each b and each angle round the hole, and the time
     the light still needs. These are Luminet's isoradial curves (1979) as numbers. The screen works out its picture from
     it in a fraction of a second, which is what lets a finger tilt the disk.
  2. Holes that spin (Kerr). There is no such shortcut, so blackhole_trace.cpp follows every pixel's ray for a few fixed
     tilts, and where each meets the disk is stored every few pixels along each row: these places change smoothly.
  3. Disks: orbital speed, temperature (Page and Thorne 1974) and brightness by distance. For M87* and Sagittarius A*
     there is no thin disk: a glow that fades outwards instead, seen at a wavelength of 1.3 mm.
  4. The sky: the Yale Bright Star Catalogue and NASA's Milky Way background (Deep Star Maps 2020).
  5. The Event Horizon Telescope's two pictures, in grey, and the colours they were published in.
Downloads are kept in logs/blackhole."""
import gzip
import hashlib
import subprocess
import sys
import urllib.request
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy.ndimage import gaussian_filter, map_coordinates, zoom
from scipy.spatial import cKDTree

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sensecap import FIRMWARE, LOGS  # noqa: E402

CACHE = LOGS / "blackhole"
OUT = FIRMWARE / "blackhole"
SOURCES = {
    "bsc5.dat.gz": "http://tdc-www.harvard.edu/catalogs/bsc5.dat.gz",
    "milkyway_gal_print.jpg": "https://assets.science.nasa.gov/content/dam/science/cds/svs/a000000/a004800/a004851/"
                              "milkyway_2020_4k_gal_print.jpg",
    "m87_eht.jpg": "https://cdn.eso.org/images/publicationjpg/eso1907a.jpg",
    "sgra_eht.jpg": "https://cdn.eso.org/images/screen/eso2208-eht-mwa.jpg",
}
TAU = 2 * np.pi
N = 480                        # the screen
CAMERA = 40.0                  # the camera's distance
BC = 27 ** .5                  # light passing closer than this falls in
NB, NPSI, WARP, BMAX = 256, 193, .01, 24.0   # the table for a hole at rest: b by the logarithm of its distance from BC
PSI_STEP = 3 * np.pi / (NPSI - 1)
U_LOW, U_SPAN = -.05, 1.65     # 1 / r is stored in this range
T_SPAN = 256.0
NRING, NPHI, RINGS = 128, 256, 126   # the disk's pattern; the edge of a disk is at ring 126, one short of the last
COVER = 2.5                    # a disk this much less than solid still hides all that is behind it


# ---- a hole at rest ---------------------------------------------------------------------------------------------------
def warp(b):
    return np.sign(b - BC) * np.log1p(abs(b - BC) / WARP)


def unwarp(t):
    return BC + np.sign(t) * WARP * np.expm1(abs(t))


def rest_table(r0=CAMERA, sub=24):
    """1 / r and the time still to go, for each b (rows) and angle from the line to the camera (columns); and the angle
    at which each ray leaves for good (0 for those that fall in)."""
    b = unwarp(np.linspace(warp(0), warp(BMAX), NB))
    b[0] = .03                 # straight in: the angle jumps, which a table can't show
    u0, h = 1 / r0, PSI_STEP / sub

    def slope(u, v, t):
        return v, -u + 3 * u * u, 1 / (b * np.maximum(u, .01) ** 2 * np.maximum(1 - 2 * u, 1e-3))
    u, v, t = np.full(NB, u0), np.sqrt(1 / b ** 2 - u0 ** 2 * (1 - 2 * u0)), np.zeros(NB)
    us, ts, away = [u], [t], np.zeros(NB)
    done = np.zeros(NB, bool)                       # in the hole, or far outside on the way out: it stays there
    for i in range((NPSI - 1) * sub):
        k1 = slope(u, v, t)
        k2 = slope(u + h / 2 * k1[0], v + h / 2 * k1[1], 0)
        k3 = slope(u + h / 2 * k2[0], v + h / 2 * k2[1], 0)
        k4 = slope(u + h * k3[0], v + h * k3[1], 0)
        nu, nv, nt = (x + h / 6 * (p + 2 * q + 2 * r + s) for x, p, q, r, s in zip((u, v, t), k1, k2, k3, k4))
        gone = (u > 0) & (nu <= 0) & ~done
        away = np.where(gone, (i + u / np.maximum(u - nu, 1e-12)) * h, away)
        u, v, t = np.where(done, u, np.clip(nu, -.04, 1.55)), np.where(done, v, nv), np.where(done, t, nt)
        done |= (u >= 1.55) | (u <= -.04)
        if (i + 1) % sub == 0:
            us.append(u), ts.append(t)
    return b, np.array(us).T, np.minimum(np.array(ts).T, T_SPAN - 1), away


# ---- a hole that spins ------------------------------------------------------------------------------------------------
def isco(a):
    """The innermost orbit that holds."""
    z1 = 1 + (1 - a * a) ** (1 / 3) * ((1 + a) ** (1 / 3) + (1 - a) ** (1 / 3))
    z2 = (3 * a * a + z1 * z1) ** .5
    return 3 + z2 - ((3 - z1) * (3 + z1 + 2 * z2)) ** .5


def build_tracer():
    exe = CACHE / ("trace.exe" if sys.platform == "win32" else "trace")
    src = Path(__file__).with_name("blackhole_trace.cpp")
    if not exe.exists() or exe.stat().st_mtime < src.stat().st_mtime:
        exe.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(["clang++", "-O2", "-std=c++17", "-o", str(exe), str(src)], check=True)
        exe.with_suffix(".cpp.sha").write_bytes(hashlib.sha1(src.read_bytes()).digest())
    return exe


def trace(spin, tilt, x, y, r0=CAMERA):
    """The rays through tangents x (right) and y (up), tilt in degrees from the spin axis: 16 numbers each, see
    blackhole_trace.cpp."""
    p = np.stack([np.ravel(x), np.ravel(y)], -1).astype(float)
    exe, args = build_tracer(), [repr(float(spin)), repr(float(r0)), repr(float(np.radians(tilt)))]
    kept = CACHE / f"rays_{hashlib.sha1(exe.with_suffix('.cpp.sha').read_bytes() + ' '.join(args).encode() + p.tobytes()).hexdigest()[:16]}.npy"
    if not kept.exists():
        r = subprocess.run([str(exe), *args], input=p.tobytes(), capture_output=True, check=True)
        if len(p) < 50000:
            return np.frombuffer(r.stdout).reshape(np.shape(x) + (16,))
        np.save(kept, np.frombuffer(r.stdout))       # the big ones take a while
    return np.load(kept).reshape(np.shape(x) + (16,))


def gas(r, a):
    """Circular orbits down to the innermost one; inside it the gas falls in freely with what it had there. Gives
    u^t, u^phi and u^r."""
    ri = isco(a)
    R = np.maximum(r, ri)
    ut = (1 + a / R ** 1.5) / np.sqrt(1 - 3 / R + 2 * a / R ** 1.5)
    uph = ut / (R ** 1.5 + a)
    q = np.sqrt(1 - 3 / ri + 2 * a / ri ** 1.5)
    E, L = (1 - 2 / ri + a / ri ** 1.5) / q, ri ** .5 * (1 - 2 * a / ri ** 1.5 + a * a / ri ** 2) / q
    D = r * r - 2 * r + a * a
    P = E * (r * r + a * a) - a * L
    ut1 = ((r * r + a * a) * P / D + a * (L - a * E)) / r ** 2
    uph1 = (a * P / D + (L - a * E)) / r ** 2
    ur1 = -np.sqrt(np.maximum(P * P - D * (r * r + (L - a * E) ** 2), 0)) / r ** 2
    inside = r < ri
    return np.where(inside, ut1, ut), np.where(inside, uph1, uph), np.where(inside, ur1, 0)


def slow_gas(r, a, share=.75):
    """The thick, hot gas of M87* and Sagittarius A*, which pressure and magnetic fields hold back: it gets this share of
    the way from being dragged along by the hole to a free orbit. An estimate, in the middle of what simulations give."""
    ut, uph, _ = gas(r, a)
    gtp, gpp = -2 * a / r, r * r + a * a + 2 * a * a / r
    drag = -gtp / gpp
    om = drag + share * (uph / ut - drag)
    ut = 1 / np.sqrt(np.maximum(1 - 2 / r - 2 * om * gtp - om * om * gpp, 1e-6))
    return ut, om * ut, 0 * r


def shift(r, lam, pr, a, flow=gas):
    """Received over sent frequency, for the gas at r and light with that lambda and p_r."""
    ut, uph, ur = flow(r, a)
    return 1 / (ut - lam * uph - pr * ur)


def flux(r, a):
    """The light a thin disk gives off at r, Page and Thorne 1974 (15n), up to a constant."""
    x, x0, third = np.sqrt(r), np.sqrt(isco(a)), np.arccos(a) / 3
    roots = 2 * np.cos(third - np.pi / 3), 2 * np.cos(third + np.pi / 3), -2 * np.cos(third)
    f = x - x0 - 1.5 * a * np.log(x / x0)
    for i in range(3):
        p, q, s = roots[i], roots[(i + 1) % 3], roots[(i + 2) % 3]
        if abs(p) > 1e-9:
            f = f - 3 * (p - a) ** 2 / (p * (p - q) * (p - s)) * np.log((x - p) / (x0 - p))
    return np.maximum(f, 0) / (x ** 4 * (x ** 3 - 3 * x + 2 * a))


# ---- disks --------------------------------------------------------------------------------------------------------------
def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


class Disk:
    """A disk from r_in to r_out, its rings evenly spaced in the square root of r."""
    def __init__(self, name, spin, r_out, r_in=None, glow=None):
        self.name, self.a, self.r_in, self.r_out = name, spin, r_in or isco(spin), r_out
        self.flow = slow_gas if glow else gas
        self.glow = glow          # M87* and Sagittarius A*: brightness by r instead of a thin disk

    def ring(self, r):
        s, e = self.r_in ** .5, self.r_out ** .5
        return (np.sqrt(np.maximum(r, .01)) - s) / (e - s) * RINGS

    def radius(self, k):
        s, e = self.r_in ** .5, self.r_out ** .5
        return (s + (e - s) * np.asarray(k, float) / RINGS) ** 2

    def rows(self):
        """Per ring: turns in a time of 2 pi; temperature, 1 at its highest; the film's brightness; how solid it is."""
        r = self.radius(np.arange(NRING))
        ut, uph, _ = self.flow(r, self.a)
        if self.glow:
            return np.stack([uph / ut, np.zeros(NRING), self.glow(r), np.zeros(NRING)])
        edge = smooth(self.r_in, self.r_in * 1.09, r) * (1 - smooth(self.r_out * .6, self.r_out, r))
        f = flux(np.maximum(r, self.r_in * 1.0001), self.a)
        rs = np.geomspace(self.r_in * 1.001, self.r_out, 4000)
        heat = (f / flux(rs, self.a).max() + .01) ** .25
        return np.stack([uph / ut, heat, (self.r_in / r) ** 1.5 * edge, edge])


REST = Disk("REST", 0.0, 17.0)
SPIN = Disk("SPIN", .998, 13.0)
M87 = Disk("M87", .94, 12.0, 1.45, lambda r: 1.6 * (2 / r) ** 2.2 * (1 - smooth(6, 12, r)) * smooth(1.3, 4.5, r))
SGRA = Disk("SGRA", .94, 12.0, 1.45, lambda r: 1.6 * (2 / r) ** 2.2 * (1 - smooth(6, 12, r)) * smooth(1.3, 4.0, r))
DISKS = [REST, SPIN, M87, SGRA]


class Shot:
    """A fixed view of a spinning hole: pixels to one unit of the tangent, and the camera's roll."""
    def __init__(self, disk, tilt, scale, roll=0., cx=0., cy=0., camera=CAMERA):
        self.disk, self.tilt, self.scale, self.roll, self.cx, self.cy = disk, tilt, scale, np.radians(roll), cx, cy
        self.camera = camera

    def rays(self, px, py):
        """Where pixel centres (px, py) look: tangents right and up, before the roll."""
        x, y = (np.asarray(px) + .5 - N / 2 - self.cx) / self.scale, -(np.asarray(py) + .5 - N / 2 - self.cy) / self.scale
        c, s = np.cos(self.roll), np.sin(self.roll)
        return x * c + y * s, -x * s + y * c

    def trace(self, px, py):
        return trace(self.disk.a, self.tilt, *self.rays(px, py), self.camera)


# The film's tilt is 86.56 degrees (James, von Tunzelmann, Franklin and Thorne 2015). M87*: its jet points 17 degrees from
# us at position angle 288, and the hole turns clockwise (EHT 2019, paper V), so the camera looks from below and the
# brighter side falls south. Sagittarius A*: clockwise too, seen from at most 50 degrees off its axis; 30 is a guess.
EHT_PX = 20                    # M87* and Sagittarius A*: pixels to one G M / c^2, seen from so far that it's the same all over
SHOTS = [Shot(SPIN, 82, 800, cx=-14), Shot(SPIN, 62, 800, cx=-14), Shot(SPIN, 25, 720, cx=-6),
         Shot(M87, 163, EHT_PX * 1000, roll=108, camera=1000.), Shot(SGRA, 150, EHT_PX * 1000, roll=40, camera=1000.)]


def crossings(hit, shot, layer):
    """Ring, pattern angle in turns (as seen now, so with the time the light took), and received over sent frequency."""
    d, a = shot.disk, shot.disk.a
    r, phi, pr, late = (hit[..., layer * 4 + i] for i in range(4))
    here = r > 0
    r = np.where(here, r, 50.)
    safe = np.maximum(r, 1 + np.sqrt(1 - a * a) + .02)
    ut, uph, _ = d.flow(safe, a)
    g = shift(safe, hit[..., 12], np.where(here, pr, 0), a, d.flow)
    turn = (phi + uph / ut * (late - shot.camera)) / TAU
    return np.where(here, d.ring(r), 999.), turn, g


def pack_shot(shot):
    """Spans of each row where the disk is met, and nodes along them every 8 pixels (4 for light that went round the back).
    Returns rows of spans, nodes of four uint16: ring * 512, turn * 65536, shift * 16384, share of light let through."""
    px, py = np.meshgrid(np.arange(N + 1) - .5, np.arange(N + 1))      # the pixels' left sides, and the last one's right
    hit = shot.trace(px, py)
    solid = shot.disk.rows()[3]
    spans, nodes, first = [], [], []
    layers = [crossings(hit, shot, n) for n in range(2)]
    see = 1 - np.clip(COVER * np.interp(layers[0][0], np.arange(NRING), solid, right=0, left=0), 0, 1)
    see[(layers[0][0] < 0) | (layers[0][0] > RINGS)] = 1
    for y in range(N):
        first.append(len(spans))
        for n in (1, 0):                                      # what lies behind comes first
            ring, turn, g = (v[y] for v in layers[n])
            inside = (ring >= 0) & (ring <= RINGS)
            edge = np.flatnonzero(np.diff(np.r_[0, (inside[:-1] & inside[1:]).astype(int), 0]))
            for x0, x1 in zip(edge[::2], edge[1::2]):
                step = 8 >> n
                xs = [x0, *range((x0 // step + 1) * step, x1, step), x1]
                spans.append((x0, x1, len(nodes), step))
                for x in xs:
                    nodes.append((int(ring[x] * 512), int(round(turn[x] * 65536)) & 65535, min(65535, int(g[x] * 16384)),
                                  int((see[y, x] if n else 1.0) * 65535)))
    first.append(len(spans))
    sp = np.zeros(len(spans), dtype=[("x0", "<i2"), ("x1", "<i2"), ("node", "<u4")])
    for i, (x0, x1, at, step) in enumerate(spans):
        sp[i] = (x0, x1, at | step << 24)
    print(f"  {shot.disk.name} {shot.tilt}: {len(spans)} spans, {len(nodes)} nodes")
    return np.array(first, "<u4"), sp, np.array(nodes, "<u2"), hit


def photon_ring(shot, hit):
    """Light that went right round the hole, as a line too thin for a pixel: for every pixel near the shadow's edge the
    share of it covered, from 9 x 9 rays. Rows of x, y, share, ring * 2, shift * 64, and what the disk in front lets by."""
    dark = hit[:N, :N, 13] == 0
    near = np.zeros_like(dark)
    for dy in range(-2, 3):
        for dx in range(-2, 3):
            near |= np.roll(np.roll(dark, dy, 0), dx, 1) != dark
    ys, xs = np.nonzero(near)
    o = (np.arange(9) + .5) / 9 - .5
    ox, oy = np.meshgrid(o, o)
    sub = shot.trace(xs[:, None] + ox.ravel(), ys[:, None] + oy.ravel())
    ring, _, g = crossings(sub, shot, 2)
    on = (ring >= 0) & (ring <= RINGS)
    share = on.mean(1)
    keep = share > .01
    w = np.where(on, 1., 0)
    k = (np.where(on, ring, 0) * w).sum(1) / np.maximum(w.sum(1), 1)
    gg = (np.where(on, g, 0) * w).sum(1) / np.maximum(w.sum(1), 1)
    solid = shot.disk.rows()[3]
    see = np.ones(len(xs))
    for n in range(2):
        rr = crossings(sub, shot, n)[0]
        see *= np.where((rr >= 0) & (rr <= RINGS), 1 - np.clip(COVER * np.interp(rr, np.arange(NRING), solid), 0, 1), 1).mean(1)
    out = np.zeros(keep.sum(), dtype=[("x", "<u2"), ("y", "<u2"), ("share", "u1"), ("ring", "u1"), ("g", "u1"), ("see", "u1")])
    for name, v in (("x", xs), ("y", ys), ("share", share * 255), ("ring", k * 2), ("g", np.minimum(gg * 64, 255)), ("see", see * 255)):
        out[name] = v[keep]
    return out


# ---- the sky --------------------------------------------------------------------------------------------------------------
SKY_L, SKY_B, SKY_ROLL = 20.0, -10.0, 32.0   # galactic longitude and latitude straight behind the hole, and the sky's lean
MW_W, MW_H, MW_B = 1024, 256, 45.0           # the Milky Way's picture: all round, to 45 degrees either side


def fetch():
    from sensecap.picrelay import UA
    CACHE.mkdir(parents=True, exist_ok=True)
    for name, url in SOURCES.items():
        if not (CACHE / name).exists():
            with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": UA}), timeout=60) as r:
                (CACHE / name).write_bytes(r.read())


def stars():
    """Every star of the catalogue: galactic direction, magnitude, colour index."""
    rows = []
    for line in gzip.open(CACHE / "bsc5.dat.gz").read().decode("latin-1").splitlines():
        try:
            rows.append((float(line[90:96]), float(line[96:102]), float(line[102:107]), float(line[109:114] or .4)))
        except ValueError:
            if line[102:107].strip():
                rows.append((float(line[90:96]), float(line[96:102]), float(line[102:107]), .4))
    return np.array(sorted(rows, key=lambda s: s[2]))


def sky_frame(l=SKY_L, b=SKY_B, roll=SKY_ROLL):
    """Rows: right, up and away from the camera, in galactic x, y, z."""
    l, b, w = np.radians(l), np.radians(b), np.radians(roll)
    away = np.array([np.cos(b) * np.cos(l), np.cos(b) * np.sin(l), np.sin(b)])
    right = np.array([np.sin(l), -np.cos(l), 0])      # longitude grows to the left, as we see it from inside
    up = np.cross(right, away)
    return np.stack([right * np.cos(w) + up * np.sin(w), up * np.cos(w) - right * np.sin(w), away])


def leaves(hit, shot):
    """The direction each ray comes from (right, up, away), and whether there is one."""
    th, ph, t = hit[..., 14], hit[..., 15], np.radians(shot.tilt)
    v = np.stack([np.sin(th) * np.cos(ph), np.sin(th) * np.sin(ph), np.cos(th)], -1)     # the camera is at phi = 0
    right, up = np.array([0, 1., 0]), np.array([-np.cos(t), 0, np.sin(t)])
    away = -np.array([np.sin(t), 0, np.cos(t)])
    c, s = np.cos(shot.roll), np.sin(shot.roll)
    return v @ np.stack([right * c - up * s, right * s + up * c, away], 1), hit[..., 13] > 0


def star_images(shot, hit, cat):
    """Where each star is seen past a spinning hole, by looking for it among the directions of the pixels' corners."""
    v, free = leaves(hit, shot)
    F = sky_frame()
    d = np.stack([np.cos(np.radians(cat[:, 1])) * np.cos(np.radians(cat[:, 0])),
                  np.cos(np.radians(cat[:, 1])) * np.sin(np.radians(cat[:, 0])), np.sin(np.radians(cat[:, 1]))], -1) @ F.T
    a, b, c, e = v[:-1, :-1], v[:-1, 1:], v[1:, :-1], v[1:, 1:]
    ok = free[:-1, :-1] & free[:-1, 1:] & free[1:, :-1] & free[1:, 1:]
    mid = (a + b + c + e) / 4
    size = np.max([np.linalg.norm(q - mid, axis=-1) for q in (a, b, c, e)], 0)
    hole = ~free
    for _ in range(8):                                  # not right beside the hole, where the sky comes round again and again
        hole = hole | np.roll(hole, 1, 0) | np.roll(hole, -1, 0) | np.roll(hole, 1, 1) | np.roll(hole, -1, 1)
    ok &= (size < .08) & ~hole[:-1, :-1]
    ys, xs = np.nonzero(ok)
    tree = cKDTree(d)
    got = []
    near = tree.query_ball_point(mid[ys, xs], size[ys, xs] * 1.02)
    plain = 1 / shot.scale ** 2
    for y, x, ids in zip(ys, xs, near):
        for i in ids:
            m = np.stack([b[y, x] - a[y, x], c[y, x] - a[y, x], -d[i]], 1)
            try:
                s, t, k = np.linalg.solve(m, -a[y, x])
            except np.linalg.LinAlgError:
                continue
            if k > 0 and 0 <= s < 1 and 0 <= t < 1:
                area = np.linalg.norm(np.cross(m[:, 0], m[:, 1]))
                got.append((x + s - .5, y + t, cat[i, 2] - 2.5 * np.log10(min(40, plain / max(area, 1e-12))), cat[i, 3], i))
    best = []                  # close to the hole a star is drawn out into a line of hits: keep its brightest
    for g in sorted((g for g in got if g[2] < 7.2), key=lambda g: g[2]):
        if not any(g[4] == h[4] and abs(g[0] - h[0]) + abs(g[1] - h[1]) < 40 for h in best):
            best.append(g)
    got = np.array(best)
    out = np.zeros(len(got), dtype=[("x", "<u2"), ("y", "<u2"), ("mag", "i1"), ("bv", "i1"), ("pad", "<u2")])
    out["x"], out["y"] = got[:, 0] * 64, got[:, 1] * 64
    out["mag"], out["bv"] = np.clip(got[:, 2] * 16, -127, 127), np.clip(got[:, 3] * 50, -100, 127)
    print(f"  {len(out)} stars")
    return out


def sky_grid(shot, hit_at):
    """For the Milky Way behind a spinning hole: galactic direction (right, up, away; int16) every 8 pixels."""
    px, py = np.meshgrid(np.arange(61) * 8, np.arange(61) * 8)
    v, free = leaves(hit_at(px, py), shot)
    return (np.where(free[..., None], v, 0) * 32767).round().astype("<i2")


def milky_way():
    """Brightness of the Milky Way with its grain smoothed away, and its tint at a quarter of the size."""
    a = np.asarray(Image.open(CACHE / "milkyway_gal_print.jpg").convert("RGB")).astype(float) / 255
    a = np.roll(a[:, ::-1], MW_W // 2, 1)     # column 0 is longitude 0, and longitude grows to the right
    rows = slice(256 - MW_H // 2, 256 + MW_H // 2)
    a = np.stack([gaussian_filter(a[..., c], (1.1, 1.1), mode="wrap") for c in range(3)], -1)[rows] ** 1.6
    grey = a @ [.3, .55, .15]
    floor = np.percentile(grey, 45)
    grey = np.maximum(0, grey - floor)
    fade = smooth(0, .25, np.linspace(0, 1, MW_H)) * smooth(0, .25, np.linspace(1, 0, MW_H))
    grey *= fade[:, None]
    grey = ((grey / np.percentile(grey, 99.9)) ** .75).clip(0, 1)
    tint = np.stack([zoom(gaussian_filter(a[..., c], 4, mode="wrap"), (1 / 8, 1 / 8), order=1) for c in range(3)], -1)
    tint = tint / np.maximum(tint.max(-1, keepdims=True), 1e-6)
    return (grey * 255).round().astype(np.uint8), (tint * 255).round().astype(np.uint8)


# ---- pattern of the disk, the two photographs ------------------------------------------------------------------------------
def pattern(seed):
    """Streaks along the orbits with a slight trailing lean, NRING x NPHI, the same all the way round: a spread of 32
    about 128. What lies near the sides of r is not joined up, as the disk isn't."""
    rng = np.random.default_rng(seed)
    out = np.zeros((NRING * 2, NPHI))
    fr, fp = np.fft.fftfreq(NRING * 2) * NRING * 2, np.fft.fftfreq(NPHI) * NPHI
    for mr, mp, w in ((9, 3.5, .9), (22, 7, 1.), (46, 12, .85), (90, 20, .5)):   # waves across the rings, round them
        keep = np.exp(-.5 * ((fr[:, None] / mr) ** 2 + (fp[None] / mp) ** 2)) * (abs(fr[:, None]) > 2)
        q = np.real(np.fft.ifft2(np.fft.fft2(rng.normal(size=out.shape)) * keep))
        out += w * q / q.std()
    out = out[:NRING]
    k = np.arange(NRING)[:, None]
    lean = map_coordinates(out, [np.broadcast_to(k, out.shape), (np.arange(NPHI)[None] + .75 * k)], order=1, mode="grid-wrap")
    lean = (lean - lean.mean(1, keepdims=True) * .7) / lean.std()
    return np.clip(np.round(128 + 32 * lean), 0, 255).astype(np.uint8)


def dots(size, seed):
    """Thresholds 0 to 255 in a square, every level spread out evenly (white noise with its slow part taken out)."""
    rng = np.random.default_rng(seed)
    w = rng.random((size, size))
    for _ in range(12):
        w = w - gaussian_filter(w, 1.5, mode="wrap")
        w = np.argsort(np.argsort(w.ravel())).reshape(w.shape) / w.size
    return (w * 255).astype(np.uint8)


PHOTO = 160


def photo(name, middle, ring_px, ring):
    """A published picture in grey, PHOTO x PHOTO for the whole screen, scaled so that its ring is as wide as the
    model's: `ring_px` across in the file, `ring` units of G M / c^2 by the published sizes."""
    im = np.asarray(Image.open(CACHE / name).convert("RGB")).astype(float)
    step = ring_px / (ring * EHT_PX) * N / PHOTO                       # pixels of the file to one of ours
    im = np.stack([gaussian_filter(im[..., c], step / 2) for c in range(3)], -1)
    yy, xx = np.meshgrid(*[(np.arange(PHOTO) + .5 - PHOTO / 2) * step + m for m in middle[::-1]], indexing="ij")
    return np.stack([map_coordinates(im[..., c], [yy, xx], order=1, mode="nearest") for c in range(3)], -1)


def photos():
    """Both pictures as numbers 0 to 255 along their common colour scale, and that scale."""
    a = photo("m87_eht.jpg", (2000, 1135), 560, 42 / 3.8)
    b = photo("sgra_eht.jpg", (620, 640), 560, 51.8 / 4.8)
    both = np.concatenate([a.reshape(-1, 3), b.reshape(-1, 3)])
    light = both.sum(1)
    order = np.argsort(light)
    cuts = np.linspace(0, light.max(), 65)
    scale = np.array([both[order][np.searchsorted(light[order], lo):max(np.searchsorted(light[order], lo) + 20,
                      np.searchsorted(light[order], hi))].mean(0) for lo, hi in zip(cuts[:-1], cuts[1:])])
    scale[0] = 0
    grey = [np.clip(p.sum(-1) / light.max() * 255, 0, 255).round().astype(np.uint8) for p in (a, b)]
    return grey, np.clip(np.stack([gaussian_filter(scale[:, c], 1) for c in range(3)], -1), 0, 255).round().astype(np.uint8)


# ---- lettering ------------------------------------------------------------------------------------------------------------
def write_font():
    chars = "".join(map(chr, range(32, 127))) + "\u00b0"

    def rows(values, per):
        return "\n".join("  " + ",".join(str(v) for v in values[i:i + per]) + "," for i in range(0, len(values), per))
    out = ["// Made by: python tools/blackhole_pack.py",
           "// The Inter typeface (SIL Open Font License 1.1), characters 32 to 126, then the degree sign, 4 bits a pixel, a",
           "// row starting on a new byte.", "#pragma once", "#include <cstdint>", "namespace blackhole {",
           "struct Glyph {\n  uint16_t at;\n  uint8_t w, h;\n  int8_t x, y;\n  uint8_t step;\n};"]
    for name, size, weight in (("BIG", 27, 600), ("SMALL", 18, 500)):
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
    out.append("}  // namespace blackhole")
    (FIRMWARE / "blackhole_font.h").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")


# ---- all together -----------------------------------------------------------------------------------------------------------
def lens_by_angle(away, b):
    """How far from the middle (as a tangent) light is seen that left at each angle, from straight ahead past the hole
    (pi) to once round the back: even steps from 1.2 to 6.6."""
    out = away > 0
    tan = np.tan(np.arcsin(np.clip(b[out] * np.sqrt(1 - 2 / CAMERA) / CAMERA, 0, .999)))
    angle = away[out]
    o = np.argsort(angle)
    return np.interp(np.linspace(1.2, 6.6, 512), angle[o], tan[o]).astype("<f4")


def main():
    fetch()
    parts = {}
    b, u, t, away = rest_table()
    parts["REST_U"] = ((u - U_LOW) / U_SPAN * 65535).round().clip(0, 65535).astype("<u2")
    parts["REST_T"] = (t / T_SPAN * 65535).round().astype("<u2")
    parts["REST_AWAY"] = away.astype("<f4")
    parts["SEEN_AT"] = lens_by_angle(away, b)
    parts["RINGS"] = np.stack([d.rows() for d in DISKS]).astype("<f4")
    parts["PATTERN"] = np.stack([pattern(s) for s in (11, 12, 13)])
    parts["DOTS"], parts["NOISE"] = dots(64, 5), np.stack([dots(32, 6), dots(32, 7)])
    grey, tint = milky_way()
    parts["MILKY"], parts["MILKY_TINT"] = grey, tint
    cat = stars()
    d = np.radians(cat[:, :2])
    v = np.stack([np.cos(d[:, 1]) * np.cos(d[:, 0]), np.cos(d[:, 1]) * np.sin(d[:, 0]), np.sin(d[:, 1])], -1)
    parts["STARS"] = np.concatenate([(v * 32767).round().astype("<i2").view(np.uint8).reshape(-1, 6),
                                     np.clip(cat[:, 2:3] * 16, -127, 127).astype(np.int8).view(np.uint8),
                                     np.clip(cat[:, 3:4] * 50, -100, 127).astype(np.int8).view(np.uint8)], 1)
    (m87, sgra), scale = photos()
    parts["PHOTO_M87"], parts["PHOTO_SGRA"], parts["EHT_COLOURS"] = m87, sgra, scale
    shots = []
    for i, s in enumerate(SHOTS):
        first, spans, nodes, hit = pack_shot(s)
        parts[f"SHOT{i}_ROWS"], parts[f"SHOT{i}_SPANS"], parts[f"SHOT{i}_NODES"] = first, spans, nodes
        ring = photon_ring(s, hit)
        parts[f"SHOT{i}_RING"] = ring
        sky = np.zeros(0, "<u2")
        if s.disk is SPIN:
            sky = star_images(s, hit, cat)
            parts[f"SHOT{i}_SKY"] = sky_grid(s, s.trace)
        parts[f"SHOT{i}_STARS"] = sky
        shots.append((s, len(nodes), len(spans), len(ring), len(sky)))

    at, blob, index = 0, [], []
    for name, a in parts.items():
        raw = a.tobytes()
        raw += b"\0" * (-len(raw) % 16)
        index.append(f"static const uint32_t {name}_AT = {at};")
        at, blob = at + len(raw), blob + [raw]
    OUT.mkdir(exist_ok=True)
    (OUT / "blackhole.bin").write_bytes(b"".join(blob))

    def f(x):
        return f"{float(x):.7g}f" if "." in f"{float(x):.7g}" or "e" in f"{float(x):.7g}" else f"{float(x):.7g}.0f"
    head = ["// Made by: python tools/blackhole_pack.py", "// Where each part of blackhole/blackhole.bin starts, and the numbers it was made with.",
            "#pragma once", "#include <cstdint>", "namespace blackhole {", *index,
            f"static const float CAMERA = {f(CAMERA)}, WARP_EPS = {f(WARP)}, WARP_LOW = {f(warp(0))}, WARP_STEP = {f((warp(BMAX) - warp(0)) / (NB - 1))};",
            f"static const int NB = {NB}, NPSI = {NPSI}, NSTAR = {len(cat)}, PHOTO = {PHOTO};",
            f"static const float U_LOW = {f(U_LOW)}, U_SPAN = {f(U_SPAN)}, T_SPAN = {f(T_SPAN)};",
            f"static const float SKY_L = {f(SKY_L)}, SKY_B = {f(SKY_B)}, SKY_ROLL = {f(SKY_ROLL)}, MW_B = {f(MW_B)};",
            "struct DiskData {\n  float spin, r_in, r_out;\n};",
            f"static const DiskData DISKS[{len(DISKS)}] = {{" + ", ".join(f"{{{f(d.a)}, {f(d.r_in)}, {f(d.r_out)}}}" for d in DISKS) + "};",
            "struct ShotData {\n  uint8_t disk, tilt;\n  float scale;\n  int cx, cy, nodes, spans, rings, stars;\n  uint32_t rows_at, spans_at, nodes_at, ring_at, sky_at, stars_at;\n};",
            f"static const ShotData SHOTS[{len(shots)}] = {{"]
    for i, (s, nn, ns, nr, nsky) in enumerate(shots):
        sky_at = f"SHOT{i}_SKY_AT" if s.disk is SPIN else "0"
        head.append(f"    {{{DISKS.index(s.disk)}, {round(s.tilt)}, {f(s.scale)}, {round(s.cx)}, {round(s.cy)}, {nn}, {ns}, {nr}, {nsky}, "
                    f"SHOT{i}_ROWS_AT, SHOT{i}_SPANS_AT, SHOT{i}_NODES_AT, SHOT{i}_RING_AT, {sky_at}, SHOT{i}_STARS_AT}},")
    head += ["};", "}  // namespace blackhole"]
    (FIRMWARE / "blackhole_data.h").write_text("\n".join(head) + "\n", encoding="utf-8", newline="\n")
    write_font()
    print(f"{at:,} bytes")


if __name__ == "__main__":
    main()
