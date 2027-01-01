"""The model behind the Galaxy Collisions firmware, in two forms: an exact port of the published code, and the quicker
method the screen uses. galaxies_pack.py and the tests check the second against the first.

This is a modified translation of JSPAM, "Software for simulating interacting galaxies using a restricted three-body
approximation" (https://github.com/jfwallin/JSPAM, folder archive, the code the Galaxy Zoo: Mergers applet ran).
  Fortran version: Copyright 2008 John Wallin, Copyright 1987, 1989 Starchild Software.
  Java version: Copyright 2008 Anthony Holincheck. Licensed under the Academic Free License version 3.0.
Changes made here: translated to Python with numpy, all stars at once, and a second, quicker method added.

Units: 15 kiloparsecs (48,900 light years), 1e11 Suns, and so 86.6 million years. x points west and y north on the sky;
the first galaxy stays at the middle. Every star feels both galaxies, and no star pulls on anything."""
import math
from dataclasses import dataclass

import numpy as np

KPC, MYR = 15.0, 86.594          # one unit of length and of time
LIGHT_YEARS = KPC * 3261.56
NTABLE, H = 10000, 0.02          # entries in the table of the pull; the published time step


@dataclass
class Params:
    """One line of JSPAM's archive/data.txt."""
    r: tuple          # where the second galaxy is today, and how it moves
    v: tuple
    mass: tuple
    size: tuple       # radius of each disc
    phi: tuple        # degrees
    theta: tuple
    start: float      # when the run begins (today = 0); 0 = not given
    half: float       # half the width of the published picture
    name: str

    @property
    def t0(self):
        return self.start


def read_params(line: str) -> Params:
    head, start, half, name = line.split()
    f = [float(x) for x in head.split(",")]
    if len(f) < 14:
        raise ValueError("too few numbers")
    return Params(tuple(f[0:3]), tuple(f[3:6]), (f[6], f[7]), (f[8], f[9]), (f[10], f[11]), (f[12], f[13]),
                  float(start), float(half), name.removeprefix("SDSS_"))


def erf(z: float) -> float:      # the published code's own approximation
    t = 1 / (1 + 0.5 * abs(z))
    c = (-1.26551223, 1.00002368, 0.37409196, 0.09678418, -0.18628806, 0.27886807, -1.13520398, 1.48851587, -0.82215223,
         0.17087277)
    p = 0.0
    for k in reversed(c):
        p = p * t + k
    a = 1 - t * math.exp(-z * z + p)
    return a if z >= 0 else -a


def build_tables():
    """The pull of a galaxy of mass 1 (disc, halo and bulge), with the density and spread of speeds for the friction.
    Gives (pull, density, spread), each by distance in steps of 0.001; beyond 10 the last value is used."""
    nmax, rc, pi = 2000, 10.0, math.pi
    q = 1 / rc
    alpha = 1 / (1 - math.sqrt(pi) * q * math.exp(q * q) * (1 - erf(q)))
    rad = np.zeros(NTABLE)
    rad[:nmax] = np.cumsum(np.full(nmax, 1.0 / (nmax // 2))) * rc
    r = rad[:nmax]
    dr = r[1] - r[0]
    x = r / rc
    halo = alpha / (2 * math.sqrt(pi) ** 3) * (np.exp(-x * x) / (x * x + q * q)) / rc ** 3
    m_halo = np.cumsum(halo * 4 * pi * r * r * dr) * 5.8
    m_disc = np.cumsum(4 * pi * np.exp(-r) / (8 * pi) * r * r * dr)
    bulge = np.cumsum(4 * pi * np.exp(-r * r / 0.04) * r * r * dr)
    m_bulge = bulge * (0.3333 / bulge[-1])
    total = m_halo + m_disc + m_bulge
    pull = total / (r * r + 0.1 * (rad[50] - r))
    new_mass = r * r * pull
    rho = new_mass / (4 * pi * r * r * dr)
    step = r[-1] / nmax
    spread = np.empty(nmax)
    for j in range(nmax):
        rr = r[j] + step * np.arange(1, nmax - j + 1)
        spread[j] = np.sum(rho[j:] * new_mass[j:] / (rr * rr) * step) / rho[j]
    far = rad[nmax - 1] + dr * np.arange(NTABLE - nmax)
    n = NTABLE - nmax
    return (np.concatenate([pull, total[-1] / (far * far)]) / 7.13333 * 100,
            np.concatenate([rho, np.zeros(n)]) / 7.13333 * 1000,
            np.concatenate([spread, np.full(n, 1e-6)]) / 7.13333 * 100)


PULL, RHO, SPREAD = build_tables()
LNL = 0.001                      # strength of the friction, as in Galaxy Zoo: Mergers


def index(r):
    return np.minimum((np.asarray(r) * 1000.0 + 1).astype(np.int64), NTABLE) - 1


def friction(p: Params, r: float, speed: float) -> float:
    """What slows the second galaxy, and with it its stars: multiply by a velocity."""
    k = int(index(r))
    x = speed / SPREAD[k]
    c1 = erf(x) - 2 * x / math.sqrt(math.pi) * math.exp(-x * x) if x < 26 else 1.0
    return c1 * 4 * math.pi * p.mass[1] * LNL / (speed * speed) * RHO[k] / speed


# ---- the published method ----------------------------------------------------------------------------------------------
def companion_rate(p: Params, s, back: bool):
    """Rate of change of the second galaxy's place and velocity. back: with time running backwards."""
    r, v = s[:3], s[3:]
    d, speed = float(np.sqrt(r @ r)), float(np.sqrt(v @ v))
    a = -(p.mass[0] + p.mass[1]) * PULL[index(d)]
    c = friction(p, d, speed)
    return np.concatenate([v, a * r / d + (c if back else -c) * v])


def rk4(f, s, h):
    a = f(s)
    b = f(s + a * h * 0.5)
    c = f(s + b * h * 0.5)
    d = f(s + c * h)
    return s + (a + 2 * b + 2 * c + d) * h / 6


def start_of(p: Params, t0: float):
    """Runs the second galaxy back from today to t0. Gives its place and velocity then."""
    s = np.array([*p.r, *(-x for x in p.v)])
    t = 0.0
    while t0 < t:
        s = rk4(lambda q: companion_rate(p, q, True), s, H)
        t = (((t + H / 6) + H / 3) + H / 3) + H / 6 - 2 * H    # rounded as there, or some runs start a step off
    return np.concatenate([s[:3], -s[3:]])


def inner_radius(size: float) -> float:
    return max(min(0.05, 0.1 * size), 0.075 * size)


def disc(p: Params, which: int, n: int, rng) -> np.ndarray:
    """Stars on circles in a tilted disc, as the published code lays them out, odd corners and all."""
    size, rin = p.size[which], inner_radius(p.size[which])
    nring, per = 25, 10
    dr = (size - rin) / 250
    cum = np.cumsum(np.full(nring, (per - 1) / 250))
    ring = np.maximum(np.searchsorted(cum, rng.random(n), side="left") - 1, 0)
    r1, r2 = (ring * per + 1) * dr + rin, (ring + 1) * per * dr + rin
    r = np.sort(r1 + rng.random(n) * (r2 - r1))
    return place(p, which, r, 2 * math.pi * rng.random(n))


def place(p: Params, which: int, r, angle) -> np.ndarray:
    speed = np.sqrt(p.mass[which] * PULL[index(r)] * r)
    st, ct = np.sin(angle), np.cos(angle)
    x, y, vx, vy = ct * r, st * r, -speed * st, speed * ct
    a, b = math.radians(p.theta[which]), math.radians(p.phi[which])
    out = np.empty((len(r), 6))
    for k, (u, w) in enumerate([(x, y), (vx, vy)]):
        u2, z = u * math.cos(a), -u * math.sin(a)
        out[:, 3 * k] = u2 * math.cos(b) - w * math.sin(b)
        out[:, 3 * k + 1] = u2 * math.sin(b) + w * math.cos(b)
        out[:, 3 * k + 2] = z
    return out


def star_rate(p: Params, s, n1: int):
    """s: all stars, then the second galaxy as the last row."""
    x, v, c, cv = s[:, :3], s[:, 3:], s[-1, :3], s[-1, 3:]
    d1 = np.sqrt((x * x).sum(1))
    off = x - c
    d2 = np.sqrt((off * off).sum(1))
    dc = d1[-1]
    a1 = -p.mass[0] * PULL[index(d1)] / d1
    a2 = -p.mass[1] * PULL[index(d2)]
    d2[-1] = 1.0
    a3 = -p.mass[1] * PULL[index(dc)] / dc         # the first galaxy is pulled too, and the frame goes with it
    acc = a1[:, None] * x + (a2 / d2)[:, None] * off + a3 * c
    acc[n1:] -= friction(p, float(dc), float(np.sqrt(cv @ cv))) * v[n1:]
    return np.concatenate([v, acc], 1)


def run_published(p: Params, stars: np.ndarray, companion, n1: int, t0: float, each=None) -> np.ndarray:
    s = np.concatenate([stars, [companion]])
    for k in range(int(abs(t0) / H)):
        if each:
            each(k, s)
        s = rk4(lambda q: star_rate(p, q, n1), s, H)
    return s


def setup(p: Params, n: int, rng=None, t0=None):
    """Stars of both galaxies at the start, where the second one is then, and how many belong to the first."""
    rng = rng or np.random.default_rng(1)
    t0 = p.t0 if t0 is None else t0
    n1 = int(p.mass[0] / (p.mass[0] + p.mass[1]) * n)
    n2 = int(p.mass[1] / (p.mass[0] + p.mass[1]) * n)
    c = start_of(p, t0)
    return np.concatenate([disc(p, 0, n1, rng), disc(p, 1, n2, rng) + c]), c, n1


# ---- the quick method, as galaxies.h does it ---------------------------------------------------------------------------
# Leapfrog: the velocities are half a step ahead of the places, so a step is one look at the pull instead of four, and
# between two steps a star moves in a straight line, which the drawing uses. The pull over the distance comes from a
# table of straight pieces by the square of the distance (32 to a doubling), so no roots or divisions are needed.
LOW, PER, OCTAVES = -14, 32, 26  # from 2^-14 to 2^12


def build_pieces():
    edge = np.array([2.0 ** (LOW + k // PER) * (1 + k % PER / PER) for k in range(PER * OCTAVES + 1)])
    r = np.sqrt(edge)
    at = np.minimum(np.maximum(r * 1000 - 0.5, 0), NTABLE - 1)      # the middle of each step of the published table
    g = np.interp(at, np.arange(NTABLE), PULL) / r
    slope = np.diff(g) / np.diff(edge)
    return (g[:-1] - slope * edge[:-1]).astype(np.float32), slope.astype(np.float32)


PIECE_A, PIECE_B = build_pieces()


def over_r(r2):
    """The pull of a galaxy of mass 1 over the distance, from the square of the distance."""
    k = (np.maximum(r2, np.float32(2.0 ** LOW)).astype(np.float32).view(np.int32) >> 18) - ((127 + LOW) << 5)
    k = np.minimum(k, PER * OCTAVES - 1)
    return PIECE_A[k] + PIECE_B[k] * r2


def orbit(p: Params, t0: float):
    """The second galaxy at every published step from t0 to today: place, and the friction on its stars."""
    s = start_of(p, t0)
    out = []
    for _ in range(int(abs(t0) / H) + 1):
        out.append((*s[:3], friction(p, math.sqrt(s[:3] @ s[:3]), math.sqrt(s[3:] @ s[3:]))))
        s = rk4(lambda q: companion_rate(p, q, False), s, H)
    return np.array(out, np.float32)


def run_quick(p: Params, stars: np.ndarray, n1: int, t0: float, each=None) -> np.ndarray:
    path = orbit(p, t0)
    x, v = stars[:, :3].astype(np.float32), stars[:, 3:].astype(np.float32)
    m1, m2, h = np.float32(p.mass[0]), np.float32(p.mass[1]), np.float32(H)

    def kick(k, by):
        c, rub = path[k, :3], path[k, 3]
        off = x - c
        g1, g2 = m1 * over_r((x * x).sum(1)), m2 * over_r((off * off).sum(1))
        g3 = m2 * over_r(np.array([c @ c], np.float32))[0]
        v[:] -= by * ((g1 + g2)[:, None] * x - g2[:, None] * c + g3 * c)
        v[n1:] *= 1 - by * rub

    kick(0, h / 2)
    for k in range(1, len(path)):
        if each:
            each(k - 1, x, v)
        x += h * v
        kick(k, h)
    return np.concatenate([x, v], 1)
