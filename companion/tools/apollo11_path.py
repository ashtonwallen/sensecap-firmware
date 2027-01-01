"""Where Apollo 11 was at every moment: the numbers behind the Apollo 11 firmware's distance, speed, map and window.

The Apollo 11 Mission Report (NASA MSC-00171, table 7-II) gives position and velocity at the moments that mattered:
each engine burn, docking, separation. Between two of them nothing pushed the spacecraft but gravity, so the path is
solved for: fly from one known position under the pull of the Earth (with its bulge), the Moon and the Sun, and find
the departing velocity that arrives at the next known position on time. The velocities in the table were not used for
that, which makes them the check: run this file to see how far off they are (from companion/):
  uv run python tools/apollo11_path.py
Positions of the Moon and the Sun are JPL's DE421 (logs/apollo11/src/de421.bsp)."""
import sys
from functools import lru_cache
from pathlib import Path

import numpy as np
from scipy.integrate import solve_ivp
from scipy.interpolate import PchipInterpolator
from scipy.optimize import least_squares
from skyfield.api import load, load_file, wgs84

CACHE = Path(__file__).resolve().parents[2] / "logs/apollo11"
GM_E, GM_M, GM_S = 398600.4418, 4902.800, 1.32712440018e11
RE, RM, J2 = 6378.14, 1737.4, 1.08263e-3
NM, FT = 1.852, 0.0003048
DAY = 86400.0


def hms(s: str) -> float:
    h, m, x = s.split(":")
    return int(h) * 3600 + int(m) * 60 + float(x)


# time, body, latitude N, longitude E, altitude in nautical miles, speed ft/s, flight path angle, heading E of N
TABLE = {
    "tli_on": ("2:44:16.2", "E", -5.03, 172.55, 105.8, 25562, 0.02, 57.75),
    "tli": ("2:50:13.2", "E", 9.98, -164.84, 180.6, 35546, 7.37, 60.07),
    "csm_sep": ("3:17:04.6", "E", 31.16, -88.76, 4110.9, 24456.8, 46.24, 95.10),
    "dock": ("3:24:03.1", "E", 30.18, -81.71, 5317.6, 22662.5, 44.94, 99.57),
    "evasive": ("4:40:04.7", "E", 21.16, -68.46, 16627.3, 14663.0, 64.25, 113.74),
    "mcc_on": ("26:44:58.7", "E", 5.99, -11.16, 109475.3, 5025.0, 77.05, 120.88),
    "mcc": ("26:45:01.8", "E", 6.00, -11.17, 109477.2, 5010.0, 76.88, 120.87),
    "loi_on": ("75:49:50.4", "M", -1.57, -169.58, 86.7, 8250.0, -9.99, -62.80),
    "loi": ("75:55:48.0", "M", 0.16, 167.13, 60.1, 5479.0, -0.20, -66.89),
    "loi2_on": ("80:11:36.8", "M", -0.02, 170.09, 61.8, 5477.3, -0.49, -66.55),
    "loi2": ("80:11:53.5", "M", -0.02, 169.16, 61.6, 5338.3, 0.32, -66.77),
    "undock": ("100:12:00", "M", 1.11, 116.21, 62.9, 5333.8, 0.16, -89.13),
    "sep": ("100:40:01.9", "M", 1.05, 31.41, 62.5, 5332.2, -0.16, -106.90),
    "dock2": ("128:03:00", "M", 1.18, 67.31, 60.6, 5341.5, 0.16, -87.63),
    "jett": ("130:09:31.2", "M", 1.10, 41.85, 61.6, 5335.9, 0.15, -97.81),
    "tei_on": ("135:23:42.3", "M", -0.16, 164.02, 52.4, 5376.0, -0.03, -62.77),
    "tei": ("135:26:13.7", "M", 0.50, 154.02, 58.1, 8589.0, 5.13, -62.60),
    "mcc2_on": ("150:29:57.4", "E", -13.16, -37.79, 169087.2, 4075.0, -80.34, 129.30),
    "mcc2": ("150:30:07.4", "E", -13.16, -37.83, 169080.6, 4074.0, -80.41, 129.30),
    "sm_sep": ("194:49:12.7", "E", -35.09, 122.54, 1778.3, 29615.5, -35.26, 69.27),
    "entry": ("195:03:05.7", "E", -3.19, 171.96, 65.8, 36194.4, -6.48, 50.18),
}
INSERTION = ("0:11:49.3", 32.67, -52.69)  # into Earth orbit
SPLASH = ("195:18:35", 13.30, -169.15)
TRANQUILITY = (0.674, 23.473)  # where Eagle stands, degrees north and east on the Moon

ts = load.timescale()
T0 = ts.ut1(1969, 7, 16, 13, 32, 0)   # range zero, the start of the mission clock
_eph = None


def eph():
    global _eph
    if _eph is None:
        _eph = load_file(str(CACHE / "src/de421.bsp"))
    return _eph


def at(t):
    return ts.tt_jd(T0.tt + np.asarray(t) / DAY)


@lru_cache(None)
def _splines():
    """Moon and Sun from the Earth's centre, as smooth curves over the mission (the ephemeris is slow to ask)."""
    from scipy.interpolate import CubicSpline
    t = np.arange(-7200.0, 200 * 3600.0, 600.0)
    e, ti = eph(), at(t)
    earth = e["earth"].at(ti).position.km
    return (CubicSpline(t, (e["moon"].at(ti).position.km - earth).T),
            CubicSpline(t, (e["sun"].at(ti).position.km - earth).T))


def moon(t):
    return _splines()[0](t)


def moon_v(t):
    return _splines()[0](t, 1)


def sun(t):
    return _splines()[1](t)


def moon_axes(t):
    """Rotation from the Moon's own axes (x to the middle of the near side, z north) to the sky's (IAU 2009)."""
    d = at(t).tdb - 2451545.0
    e = np.radians([125.045 - 0.0529921 * d, 250.089 - 0.1059842 * d, 260.008 + 13.0120009 * d,
                    176.625 + 13.3407154 * d, 357.529 + 0.9856003 * d, 311.589 + 26.4057084 * d,
                    134.963 + 13.0649930 * d, 276.617 + 0.3287146 * d, 34.226 + 1.7484877 * d,
                    15.134 - 0.1589763 * d, 119.743 + 0.0036096 * d, 239.961 + 0.1643573 * d,
                    25.053 + 12.9590088 * d])
    s, c, cent = np.sin(e), np.cos(e), d / 36525
    ra = 269.9949 + 0.0031 * cent - 3.8787 * s[0] - 0.1204 * s[1] + 0.0700 * s[2] - 0.0172 * s[3] + 0.0072 * s[5] \
        - 0.0052 * s[9] + 0.0043 * s[12]
    de = 66.5392 + 0.0130 * cent + 1.5419 * c[0] + 0.0239 * c[1] - 0.0278 * c[2] + 0.0068 * c[3] - 0.0029 * c[5] \
        + 0.0009 * c[6] + 0.0008 * c[9] - 0.0009 * c[12]
    w = 38.3213 + 13.17635815 * d - 1.4e-12 * d * d + 3.5610 * s[0] + 0.1208 * s[1] - 0.0642 * s[2] + 0.0158 * s[3] \
        + 0.0252 * s[4] - 0.0066 * s[5] - 0.0047 * s[6] - 0.0046 * s[7] + 0.0028 * s[8] + 0.0052 * s[9] \
        + 0.0040 * s[10] + 0.0019 * s[11] - 0.0044 * s[12]
    ra, de, w = np.radians([ra, de, w])

    def rz(a):
        return np.array([[np.cos(a), -np.sin(a), 0], [np.sin(a), np.cos(a), 0], [0, 0, 1]])

    def rx(a):
        return np.array([[1, 0, 0], [0, np.cos(a), -np.sin(a)], [0, np.sin(a), np.cos(a)]])
    return rz(ra + np.pi / 2) @ rx(np.pi / 2 - de) @ rz(w)


def unit(v):
    return v / np.linalg.norm(v)


def ball(lat, lon):
    la, lo = np.radians(lat), np.radians(lon)
    return np.array([np.cos(la) * np.cos(lo), np.cos(la) * np.sin(lo), np.sin(la)])


def state(key):
    """A row of the table as time, position and velocity from its body's centre, km and km/s in the sky's axes."""
    when, body, lat, lon, alt, v, gamma, head = TABLE[key]
    t = hms(when)
    if body == "E":
        p = wgs84.latlon(lat, lon, elevation_m=alt * NM * 1000).at(at(t))
        r = p.position.km
        north = np.array(at(t).M.T @ [0, 0, 1.0])
    else:
        m = moon_axes(t)
        r = m @ (ball(lat, lon) * (RM + alt * NM))
        north = np.array([0, 0, 1.0])   # the report counts headings from the Earth's north even at the Moon
    up = unit(r)
    east = unit(np.cross(north, up))
    nn = np.cross(up, east)
    g, a = np.radians(gamma), np.radians(head)
    vel = v * FT * (np.sin(g) * up + np.cos(g) * (np.cos(a) * nn + np.sin(a) * east))
    return t, r, vel


def pull(t, y):
    """Gravity on the spacecraft, seen from the Earth's centre."""
    r, m, s = y[:3], moon(t), sun(t)
    d = np.linalg.norm(r)
    a = -GM_E * r / d**3
    z = r[2] / d
    k = 1.5 * J2 * GM_E * RE**2 / d**5
    a += k * r * (5 * z * z - np.array([1, 1, 3.0]))
    for body, gm in ((m, GM_M), (s, GM_S)):
        q = r - body
        a += -gm * (q / np.linalg.norm(q) ** 3 + body / np.linalg.norm(body) ** 3)
    return np.concatenate([y[3:], a])


def fly(t0, r0, v0, t1, dense=False):
    return solve_ivp(pull, (t0, t1), np.concatenate([r0, v0]), method="DOP853", rtol=1e-10, atol=1e-6,
                     dense_output=dense)


def leg(a, b):
    """Solve from row a to row b: returns the solution and the misses against the table's velocities, in ft/s."""
    t0, r0, v0 = state(a)
    t1, r1, v1 = state(b)
    if TABLE[a][1] == "M":
        r0, v0 = r0 + moon(t0), v0 + moon_v(t0)
    if TABLE[b][1] == "M":
        r1, v1 = r1 + moon(t1), v1 + moon_v(t1)
    v = v0.copy()
    fit = least_squares(lambda x: fly(t0, r0, x, t1).y[:3, -1] - r1, v, x_scale=1e-3, diff_step=1e-7, xtol=1e-14,
                        ftol=1e-14, gtol=1e-14)
    sol = fly(t0, r0, fit.x, t1, dense=True)
    return sol.sol, (np.linalg.norm(fit.x - v0) / FT, np.linalg.norm(sol.y[3:, -1] - v1) / FT, np.linalg.norm(fit.fun))


LEGS = [("tli", "csm_sep"), ("csm_sep", "evasive"), ("evasive", "mcc_on"), ("mcc", "loi_on"), ("tei", "mcc2_on"),
        ("mcc2", "entry")]
# Columbia round the Moon: the longitude under it at known moments (the table), and how many whole turns lie between.
ROUND = ["loi2", "undock", "sep", "dock2", "jett", "tei_on"]
LUNAR_TURN = 118.63 * 60      # one turn, from the longitudes above
LUNAR_ALT = 60.5 * NM
# The climb, seconds and nautical miles: how high, and how far over the ground. Through the speed of sound, the greatest air
# pressure and the engine cutoffs from the launch table of SP-4029; between those, smooth, and within a few miles of the
# distances Public Affairs read out. The return: heights from the Mission Report's entry table.
CLIMB = [(0, 0), (10, 0.06), (20, 0.25), (30, 0.66), (45, 1.75), (66.3, 4.236), (83, 7.326), (100, 11.6), (120, 17.9),
         (135.2, 23.76), (156, 33.3), (161.6, 35.70), (168, 38.4), (200, 51.5), (240, 65), (300, 80), (360, 90), (420, 97.5), (460.6, 100.39),
         (548.2, 101.14), (620, 102.2), (699.3, 103.2), (709.3, 103.18)]
ACROSS = [(0, 0), (13, 0), (30, 0.06), (50, 0.42), (66.3, 1.05), (83, 2.98), (100, 7.2), (120, 15.6), (135.2, 25.07),
          (156, 44.25), (161.6, 50.53), (168, 58.35), (200, 98.6), (260, 181.5), (320, 279), (390, 419), (460.6, 599.1), (548.2, 873.9), (620, 1130),
          (699.3, 1422), (709.3, 1461)]
FALL = [(0, 65.8), (60, 42), (100, 31), (180, 30), (260, 33), (340, 26), (420, 15), (541, 4.0), (600, 1.6), (929, 0)]


def date_axes(t=100 * 3600.0):
    """Turns the sky's axes to the Earth's own pole of July 1969, so north is straight up the z axis."""
    return at(t).M


def spin(t):
    """The Earth's turn: the angle of Greenwich, radians, in the axes of date_axes."""
    return np.radians(at(t).gast * 15)


@lru_cache
def _smooth(points):
    return PchipInterpolator(*zip(*points))


class Path:
    """Apollo 11 at any second of the mission: place(t) gives km and km/s from the Earth's centre, in the sky's axes."""

    def __init__(self):
        self.legs = []
        for a, b in LEGS:
            f, check = leg(a, b)
            self.legs.append((hms(TABLE[a][0]), hms(TABLE[b][0]), f, (a, b) + check))
        self.turns = self._turns()

    def _turns(self):
        out, rate = [], 360 / LUNAR_TURN + np.degrees(2.6617e-6)
        for k in ROUND:
            t, lon = hms(TABLE[k][0]), TABLE[k][4 - 1]
            if out:
                t0, l0 = out[-1]
                lon -= 360 * round((lon - l0 + rate * (t - t0)) / 360)
            out.append((t, lon))
        return out

    def _earth_orbit(self, t):
        """Parking orbit: round and level at 103 to 106 miles, from the insertion point to where the S-IVB relit."""
        h0, la, lo = INSERTION
        t0, t1 = hms(h0), hms(TABLE["tli_on"][0])
        a = unit(wgs84.latlon(la, lo).at(at(t0)).position.km)
        b = unit(state("tli_on")[1])
        n = unit(np.cross(a, b))
        if n[2] < 0:
            n = -n
        ang = np.arctan2(np.dot(np.cross(a, b), n), np.dot(a, b)) % (2 * np.pi) + 2 * np.pi
        w = ang / (t1 - t0)
        k = w * (t - t0)
        r = RE - 3 + (103 + 2.8 * (t - t0) / (t1 - t0)) * NM
        side = np.cross(n, a)
        return r * (np.cos(k) * a + np.sin(k) * side), r * w * (-np.sin(k) * a + np.cos(k) * side)

    def _between(self, t, t0, t1, a, b, heights):
        """Climb and return: along the great circle between two places on the turning Earth."""
        x = (t - t0) / (t1 - t0)
        if t0 < 60:
            h, f = float(_smooth(tuple(CLIMB))(t - t0)) * NM, float(_smooth(tuple(ACROSS))(t - t0)) / ACROSS[-1][1]
        else:
            h = np.interp(t - t0, [p[0] for p in heights], [p[1] for p in heights]) * NM
            f = 1 - (1 - x) ** 2.4                       # slow at the end
        p, q = ball(*a), ball(*b)
        g = np.arccos(np.clip(p @ q, -1, 1))
        u = (np.sin((1 - f) * g) * p + np.sin(f * g) * q) / np.sin(g)
        lat, lon = np.degrees(np.arcsin(u[2])), np.degrees(np.arctan2(u[1], u[0]))
        return wgs84.latlon(lat, lon, elevation_m=h * 1000).at(at(t)).position.km

    def lunar(self, t):
        """Longitude under Columbia, latitude, height in km, while it circles the Moon."""
        if t < hms(TABLE["loi2_on"][0]):
            t0, r, v = state("loi")
            mu, tt = GM_M, min(t, hms(TABLE["loi2_on"][0]))
            s = solve_ivp(lambda _, y: np.concatenate([y[3:], -mu * y[:3] / np.linalg.norm(y[:3]) ** 3]),
                          (t0, max(tt, t0 + 1)), np.concatenate([r, v]), rtol=1e-9, atol=1e-6)
            q = moon_axes(t).T @ s.y[:3, -1]
            return np.degrees(np.arctan2(q[1], q[0])), np.degrees(np.arcsin(q[2] / np.linalg.norm(q))), \
                np.linalg.norm(q) - RM
        lon = np.interp(t, [p[0] for p in self.turns], [p[1] for p in self.turns])
        return (lon + 180) % 360 - 180, 1.2 * np.cos(np.radians(lon - 74)), LUNAR_ALT

    def round_moon(self, t):
        return hms(TABLE["loi"][0]) <= t < hms(TABLE["tei_on"][0])

    def place(self, t):
        if t <= 0:
            return wgs84.latlon(28.608, -80.604).at(at(t)).position.km
        ins = hms(INSERTION[0])
        if t < ins:
            return self._between(t, 0, ins, (28.608, -80.604), INSERTION[1:], CLIMB)
        if t < hms(TABLE["tli_on"][0]):
            return self._earth_orbit(t)[0]
        if t < hms(TABLE["tli"][0]):          # the burn itself: six minutes, blended
            t0, t1 = hms(TABLE["tli_on"][0]), hms(TABLE["tli"][0])
            return hermite(t, t0, self._earth_orbit(t0 - .01), t1, state("tli")[1:])
        if self.round_moon(t):
            lon, lat, alt = self.lunar(t)
            return moon(t) + moon_axes(t) @ (ball(lat, lon) * (RM + alt))
        for a, b, f, _ in self.legs:
            if a <= t <= b:
                return f(t)[:3]
        for k0, k1 in (("mcc_on", "mcc"), ("loi_on", "loi"), ("tei_on", "tei"), ("mcc2_on", "mcc2")):
            t0, t1 = hms(TABLE[k0][0]), hms(TABLE[k1][0])
            if t0 <= t <= t1:
                s0, s1 = state(k0)[1:], state(k1)[1:]
                if TABLE[k0][1] == "M":
                    return moon(t) + hermite(t, t0, s0, t1, s1)
                return hermite(t, t0, s0, t1, s1)
        t0, t1 = hms(TABLE["entry"][0]), hms(SPLASH[0])
        return self._between(min(t, t1), t0, t1, TABLE["entry"][2:4], SPLASH[1:], FALL)


def hermite(t, t0, a, t1, b):
    h, x = t1 - t0, (t - t0) / (t1 - t0)
    return ((1 + 2 * x) * (1 - x) ** 2 * a[0] + x * (1 - x) ** 2 * h * a[1] + x * x * (3 - 2 * x) * b[0]
            + x * x * (x - 1) * h * b[1])


def main():
    p = Path()
    for *_, (a, b, m0, m1, miss) in p.legs:
        print(f"{a:>8} -> {b:<8} departing velocity off by {m0:6.1f} ft/s, arriving by {m1:6.1f} ft/s"
              f" (table: {TABLE[a][5]:.0f}, {TABLE[b][5]:.0f}); position miss {miss * 1000:.0f} m")
    print("Columbia round the Moon:", [(round(t / 3600, 2), round(x / 360, 3)) for t, x in p.turns],
          [f"{(t1 - t0) / (x0 - x1) * 360 / 60:.2f} min" for (t0, x0), (t1, x1) in zip(p.turns, p.turns[1:])])
    heard(p)


def heard(p):
    """The distances and speeds Public Affairs read out during the flight, against the path."""
    import html
    import re
    txt = (CACHE / "src/a11transcript_pao.html").read_text(encoding="latin1")
    txt = re.sub(r"\s+", " ", html.unescape(re.sub(r"<[^>]+>", " ", txt)))
    off = []
    for m in re.finditer(r"Apollo Control,?(?: at)? (\d+) hours?,?(?: and)? (\d+) minutes?(.{0,330})", txt):
        t = int(m[1]) * 3600 + int(m[2]) * 60
        d = re.search(r"(\d\d?\d?,\d{3}) nautical miles(?: out)?(?: away)? from (?:the )?[Ee]arth", m[3])
        d = d or re.search(r"distance from (?:the )?[Ee]arth (?:is |now |is now )?(\d\d?\d?,\d{3})", m[3])
        if d and not p.round_moon(t):
            said = float(d[1].replace(",", ""))
            mine = (np.linalg.norm(p.place(t)) - RE) / NM
            off.append((t / 3600, said, mine))
    for t, said, mine in off:
        print(f"  {t:7.2f} h  said {said:9,.0f} nmi  path {mine:9,.0f}  {mine - said:+7.0f}")
    print(len(off), "readings; median miss", np.median([abs(a[2] - a[1]) for a in off]))


if __name__ == "__main__":
    sys.exit(main())
