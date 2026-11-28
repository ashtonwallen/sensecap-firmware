"""Feeds the ISS firmware (iss.yaml): where the space station is, when it next passes visibly over
Portland, Maine, and which other bright satellites (and fresh Starlink trains) pass over soon.

Sources (free, no key):
  CelesTrak GP elements as TLE: the ISS (CATNR 25544), the `visual` group (~150 brightest objects) and
  `starlink` (only fresh launches still bunched up as a train are used). Fetched at most every 8 h, cached in logs/iss_tle_*.txt.
  Crew: corquaid's people-in-space JSON (GitHub Pages), every 12 h, cached in logs/iss_crew.json.
Orbits: skyfield (SGP4) here on the PC. The Sun comes from a low-precision formula, so no ephemeris
download. Visible = satellite sunlit, Sun 6 deg or more below Portland's horizon, satellite 10 deg up.

Lines sent to the `set_iss` action (tab-separated; the last field of track/path/sat is a space-separated
point list):
  now   epoch                                       PC clock, unix seconds
  src   <LIVE|OLD TLE|NO DATA>  tle_age_h
  iss   lat lon alt_km speed_kmh lit el az range_km mag sun_alt          (every 2 s)
  sun   sub_lat sub_lon
  crew  count expedition
  track t0 step  "lat,lon,lit ..."                  ground track, one orbit back and one ahead
  pass  kind start end max_el start_dir end_dir mag when_text            next visible pass (kind V),
        or the next pass of any kind when none is visible within 10 days (kind N)
  path  <now|next>  t0 step  "az,el,v ..."          sky path; v 2 visible, 1 sunlit in a bright sky, 0 shadow
  sats  count
  sat   name kind start end max_el start_dir end_dir when_text t0 step "az,el,v ..."   kind V bright, T train
`now` and `iss` come every 2 s; the rest every 30 s.

Run: uv run python -m sensecap.iss [--host sensecap-iss.local] [--print] [--once]
     uv run python -m sensecap.iss --make-map   (prints the world land mask for iss.h)
"""
import argparse
import asyncio
import json
import logging
import math
import re
import time
from datetime import datetime, timezone
from zoneinfo import ZoneInfo

import httpx
import numpy as np

from . import LOGS
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.iss")

LAT, LON, ELEV_M = 43.66, -70.26, 20          # Portland, Maine
TZ = ZoneInfo("America/New_York")
UA = {"User-Agent": "sensecap-iss/0.1"}
GP = "https://celestrak.org/NORAD/elements/gp.php"
TLE_SOURCES = {"iss": f"{GP}?CATNR=25544&FORMAT=tle", "visual": f"{GP}?GROUP=visual&FORMAT=tle",
               "starlink": f"{GP}?GROUP=starlink&FORMAT=tle"}
CREW_URL = "https://corquaid.github.io/international-space-station-APIs/JSON/people-in-space.json"
TLE_EVERY, CREW_EVERY = 8 * 3600, 12 * 3600
FAST_EVERY, FULL_EVERY, PASS_EVERY, SATS_EVERY = 2.0, 30.0, 600.0, 600.0
ISS_STD_MAG = -1.8          # at 1000 km, half lit (McCants convention)
R_EARTH = 6371.0
SAT_WINDOW_H = 6
MAX_SATS = 4
DIRS = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"]


def text(s, limit=40) -> str:
    s = clean(str(s or "").replace("&", "+").replace("_", " "), limit).upper()
    return re.sub(r"[^A-Z0-9 .,:!?\-+/'%()<>]", "", s)


def compass(az: float) -> str:
    return DIRS[int((az % 360) / 45 + 0.5) % 8]


def when_text(epoch: float) -> str:
    d = datetime.fromtimestamp(epoch, TZ)
    today = datetime.now(TZ).date()
    hm = d.strftime("%I:%M %p").lstrip("0")
    return hm if d.date() == today else f"{d.strftime('%a').upper()} {hm}"


def pass_when(epoch: float) -> str:
    """The pass line always names the day; at most 13 characters so it clears the countdown."""
    d = datetime.fromtimestamp(epoch, TZ)
    now = datetime.now(TZ)
    hm = d.strftime("%I:%M%p").lstrip("0")
    if d.date() == now.date():
        return f"TODAY {hm}"
    if (d - now).total_seconds() < 86400:
        return f"{d.strftime('%a').upper()} {d.strftime('%I:%M %p').lstrip('0')}"
    return f"{d.strftime('%a').upper()} {d.day} {hm}"


# ---- the Sun (Astronomical Almanac low-precision formula, ~0.01 deg) -------------------------------
def sun_unit(t) -> np.ndarray:
    """Unit vector to the Sun in the equatorial frame of date (close enough to GCRS for shadows)."""
    d = np.asarray(t.ut1) - 2451545.0
    g = np.radians((357.529 + 0.98560028 * d) % 360)
    q = (280.459 + 0.98564736 * d) % 360
    lam = np.radians(q + 1.915 * np.sin(g) + 0.020 * np.sin(2 * g))
    eps = np.radians(23.439 - 0.00000036 * d)
    return np.array([np.cos(lam), np.cos(eps) * np.sin(lam), np.sin(eps) * np.sin(lam)])


def subsolar(t) -> tuple[float, float]:
    s = sun_unit(t)
    dec = math.degrees(math.asin(s[2]))
    ra = math.degrees(math.atan2(s[1], s[0]))
    lon = (ra - float(t.gmst) * 15 + 540) % 360 - 180
    return dec, lon


# ---- TLEs -------------------------------------------------------------------------------------------
def parse_tle(txt: str) -> list[tuple[str, str, str]]:
    lines = [ln.rstrip() for ln in txt.splitlines() if ln.strip()]
    out = []
    for i in range(len(lines) - 2):
        if lines[i + 1].startswith("1 ") and lines[i + 2].startswith("2 ") and not lines[i].startswith(("1 ", "2 ")):
            out.append((lines[i].strip(), lines[i + 1], lines[i + 2]))
    return out


async def fetch_tles(http: httpx.AsyncClient, force: bool = False) -> dict[str, list]:
    out = {}
    for key, url in TLE_SOURCES.items():
        path = LOGS / f"iss_tle_{key}.txt"
        age = time.time() - path.stat().st_mtime if path.exists() else 1e9
        if age > TLE_EVERY or force:
            try:
                r = await http.get(url, headers=UA, timeout=30)
                r.raise_for_status()
                if parse_tle(r.text):
                    LOGS.mkdir(exist_ok=True)
                    path.write_text(r.text, encoding="utf-8")
                    log.info("TLEs %s: %d objects", key, len(parse_tle(r.text)))
                else:
                    log.info("TLEs %s: CelesTrak said %r; keeping the cache", key, r.text[:80])
                    if path.exists():
                        path.touch()     # don't ask again until the next window
            except Exception as exc:
                log.info("TLEs %s failed: %s", key, exc)
        try:
            out[key] = parse_tle(path.read_text(encoding="utf-8"))
        except OSError:
            out[key] = []
    return out


async def fetch_crew(http: httpx.AsyncClient) -> tuple[int, int]:
    path = LOGS / "iss_crew.json"
    age = time.time() - path.stat().st_mtime if path.exists() else 1e9
    if age > CREW_EVERY:
        try:
            r = await http.get(CREW_URL, headers=UA, timeout=20)
            r.raise_for_status()
            d = r.json()
            path.write_text(json.dumps(d), encoding="utf-8")
        except Exception as exc:
            log.info("crew lookup failed: %s", exc)
            if path.exists():
                path.touch()
    try:
        d = json.loads(path.read_text(encoding="utf-8"))
        return sum(1 for p in d.get("people", []) if p.get("iss")), int(d.get("iss_expedition") or 0)
    except (OSError, ValueError):
        return 0, 0


# ---- orbit math ---------------------------------------------------------------------------------------
class Sky:
    def __init__(self):
        from skyfield.api import load, wgs84
        self.ts = load.timescale()
        self.wgs84 = wgs84
        self.here = wgs84.latlon(LAT, LON, elevation_m=ELEV_M)
        self.iss = None
        self.others: list[tuple[str, str, object]] = []   # (name, kind, satellite)

    def load(self, tles: dict[str, list]):
        from skyfield.api import EarthSatellite
        iss = tles.get("iss") or [t for t in tles.get("visual", []) if t[1][2:7] == "25544"]
        self.iss = EarthSatellite(iss[0][1], iss[0][2], "ISS", self.ts) if iss else None
        others = []
        for name, l1, l2 in tles.get("visual", []):
            if l1[2:7] == "25544":
                continue
            others.append((self.nice(name), "V", EarthSatellite(l1, l2, name, self.ts)))
        # Starlink trains: in one of the newest launches, 8 or more satellites still within 1500 km of
        # each other (they spread around the orbit within days of launch).
        groups: dict[str, list] = {}
        for name, l1, l2 in tles.get("starlink", []):
            if name.startswith("STARLINK"):
                groups.setdefault(l1[9:14], []).append((l1, l2))
        now = self.ts.now()
        for launch in sorted(groups, key=lambda k: (int(k[:2]) + (1900 if int(k[:2]) > 56 else 2000), k))[-30:]:
            members = groups[launch]
            if len(members) < 8:
                continue
            sats = [EarthSatellite(l1, l2, f"train {launch}", self.ts) for l1, l2 in members]
            pos = np.array([s.at(now).position.km for s in sats])
            near = (np.linalg.norm(pos[:, None, :] - pos[None, :, :], axis=2) < 1500).sum(axis=1)
            if near.max() >= 8:
                others.append(("STARLINK TRAIN", "T", sats[int(np.argmax(near))]))
        self.others = others
        log.info("tracking ISS%s + %d others (%d Starlink trains)", "" if self.iss else " (missing)",
                 len(others), sum(1 for o in others if o[1] == "T"))

    @staticmethod
    def nice(name: str) -> str:
        n = name.upper().replace(" DEB", "").strip()
        n = {"CSS (TIANHE)": "TIANGONG", "HST": "HUBBLE"}.get(n, n)
        return text(n, 16)

    def T(self, u):
        """Skyfield time(s) for unix time(s). Offsets are added to one UTC calendar instant, so the
        result matches unix time (ts.utc(1970, ..., seconds) would be off by the leap seconds)."""
        arr = np.atleast_1d(np.asarray(u, dtype=float))
        d = datetime.fromtimestamp(float(arr[0]), timezone.utc)
        sec = d.second + d.microsecond / 1e6 + (arr - arr[0])
        t = self.ts.utc(d.year, d.month, d.day, d.hour, d.minute, sec)
        return t if np.ndim(u) else self.ts.utc(d.year, d.month, d.day, d.hour, d.minute, float(sec[0]))

    def tle_age_h(self) -> float:
        if not self.iss:
            return 1e9
        return (self.ts.now() - self.iss.epoch) * 24

    def state(self, sat, t):
        """Vectorized: alt, az, range, sunlit, sun altitude at Portland, magnitude."""
        geo = sat.at(t)
        r = geo.position.km
        s = sun_unit(t)
        rs = np.sum(r * s, axis=0)
        perp = np.linalg.norm(r - rs * s, axis=0)
        lit = (rs > 0) | (perp > R_EARTH)
        obs = self.here.at(t).position.km
        sun_alt = np.degrees(np.arcsin(np.sum(obs * s, axis=0) / np.linalg.norm(obs, axis=0)))
        alt, az, dist = (sat - self.here).at(t).altaz()
        to_obs = obs - r
        rng = np.linalg.norm(to_obs, axis=0)
        cos_ph = np.sum(s * to_obs, axis=0) / rng
        frac = np.clip((1 + cos_ph) / 2, 1e-4, 1)
        mag = ISS_STD_MAG - 15.75 + 2.5 * np.log10(rng ** 2 / frac)
        return alt.degrees, az.degrees, dist.km, lit, sun_alt, mag

    def passes(self, sat, t0: float, t1: float, step: float = 5.0, min_el: float = 10.0) -> list[dict]:
        """Passes above the horizon between two unix times, each sampled every `step` seconds."""
        ta, tb = self.T(t0), self.T(t1)
        try:
            times, events = sat.find_events(self.here, ta, tb, altitude_degrees=0.0)
        except Exception:
            return []
        spans, rise = [], None
        for t, e in zip(times, events):
            u = t.utc_datetime().timestamp()
            if e == 0:
                rise = u
            elif e == 2:
                spans.append((rise if rise is not None else t0, u))
                rise = None
        if rise is not None:
            spans.append((rise, t1))
        out = []
        for a, b in spans:
            if b - a < 30:
                continue
            us = np.arange(a, b + step / 2, step)
            t = self.T(us)
            el, az, dist, lit, sun_alt, mag = self.state(sat, t)
            v = np.where(lit & (sun_alt < -6) & (el >= min_el), 2, np.where(lit, 1, 0))
            p = {"rise": a, "set": b, "t": us, "el": el, "az": az, "v": v, "mag": mag, "dist": dist}
            vis = np.nonzero(v == 2)[0]
            p["max_el_all"] = float(el.max())
            if len(vis):
                i0, i1 = vis[0], vis[-1]
                p.update(visible=True, start=float(us[i0]), end=float(us[i1]), max_el=float(el[vis].max()),
                         start_dir=compass(az[i0]), end_dir=compass(az[i1]), mag=float(mag[vis].min()))
            else:
                k = int(np.argmax(el))
                p.update(visible=False, start=a, end=b, max_el=float(el[k]), start_dir=compass(az[0]),
                         end_dir=compass(az[-1]), mag=99.0)
            out.append(p)
        return out

    def ground_track(self, now: float) -> str:
        us = np.arange(now - 95 * 60, now + 95 * 60 + 1, 60)
        t = self.T(us)
        geo = self.iss.at(t)
        lat, lon = self.wgs84.latlon_of(geo)
        r = geo.position.km
        s = sun_unit(t)
        rs = np.sum(r * s, axis=0)
        lit = (rs > 0) | (np.linalg.norm(r - rs * s, axis=0) > R_EARTH)
        pts = " ".join(f"{a:.1f},{o:.1f},{int(l)}" for a, o, l in zip(lat.degrees, lon.degrees, lit))
        return f"track\t{int(us[0])}\t60\t{pts}"

    def iss_now(self, now: float) -> str:
        t = self.T(now)
        geo = self.iss.at(t)
        lat, lon = self.wgs84.latlon_of(geo)
        hgt = self.wgs84.height_of(geo).km
        speed = float(np.linalg.norm(geo.velocity.km_per_s)) * 3600
        el, az, dist, lit, sun_alt, mag = self.state(self.iss, t)
        return (f"iss\t{lat.degrees:.2f}\t{lon.degrees:.2f}\t{hgt:.0f}\t{speed:.0f}\t{int(lit)}\t{el:.1f}\t{az:.1f}"
                f"\t{dist:.0f}\t{mag:.1f}\t{sun_alt:.1f}")


def path_points(p: dict, step: int) -> tuple[int, int, str]:
    k = max(1, int(round(step / (p["t"][1] - p["t"][0]))) if len(p["t"]) > 1 else 1)
    idx = list(range(0, len(p["t"]), k))
    if idx[-1] != len(p["t"]) - 1:
        idx.append(len(p["t"]) - 1)
    pts = " ".join(f"{p['az'][i]:.0f},{max(0.0, p['el'][i]):.1f},{int(p['v'][i])}" for i in idx)
    return int(p["t"][0]), int(p["t"][1] - p["t"][0]) * k, pts


# ---- the feeder ---------------------------------------------------------------------------------------
class Feeder:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.sky = Sky()
        self.tle_at = self.crew_at = self.pass_at = self.sats_at = 0.0
        self.crew = (0, 0)
        self.next_pass: dict | None = None
        self.now_pass: dict | None = None
        self.sats: list[tuple[str, str, dict]] = []

    async def refresh(self):
        now = time.time()
        if now - self.tle_at > 3600 or not self.sky.iss:
            self.tle_at = now
            self.sky.load(await fetch_tles(self.http))
            self.pass_at = self.sats_at = 0
        if now - self.crew_at > 3600:
            self.crew_at = now
            self.crew = await fetch_crew(self.http)
        if not self.sky.iss:
            return
        ended = (self.next_pass and now > self.next_pass["set"]) or (self.now_pass and now > self.now_pass["set"])
        if now - self.pass_at > PASS_EVERY or ended or (self.next_pass is None):
            self.pass_at = now
            await asyncio.to_thread(self._iss_passes, now)
        if now - self.sats_at > SATS_EVERY:
            self.sats_at = now
            await asyncio.to_thread(self._sat_passes, now)

    def _iss_passes(self, now: float):
        ps = self.sky.passes(self.sky.iss, now - 900, now + 10 * 86400)
        self.now_pass = next((p for p in ps if p["rise"] <= now <= p["set"]), None)
        upcoming = [p for p in ps if p["set"] > now]
        self.next_pass = next((p for p in upcoming if p["visible"] and p["end"] > now), None)
        if self.next_pass is None:
            nxt = next((p for p in upcoming if p["rise"] > now), None)
            self.next_pass = dict(nxt, kind="N") if nxt else None
        else:
            self.next_pass = dict(self.next_pass, kind="V")

    def _sat_passes(self, now: float):
        found = []
        for name, kind, sat in self.sky.others:
            for p in self.sky.passes(sat, now - 600, now + SAT_WINDOW_H * 3600, step=10, min_el=10):
                if p["visible"] and p["end"] > now and p["max_el"] >= (20 if kind == "T" else 25):
                    found.append((name, kind, p))
        found.sort(key=lambda f: f[2]["start"])
        trains = [f for f in found if f[1] == "T"][:1]       # a train always makes the list
        rest = [f for f in found if f[1] != "T"]
        self.sats = sorted(trains + rest[:MAX_SATS - len(trains)], key=lambda f: f[2]["start"])

    def fast_lines(self) -> list[str]:
        now = time.time()
        lines = [f"now\t{now:.1f}"]
        if self.sky.iss:
            lines.append(self.sky.iss_now(now))
        return lines

    def full_lines(self) -> list[str]:
        now = time.time()
        age = self.sky.tle_age_h()
        src = "NO DATA" if not self.sky.iss else ("OLD TLE" if age > 72 else "LIVE")
        lines = [f"now\t{now:.1f}", f"src\t{src}\t{min(age, 9999):.0f}"]
        if not self.sky.iss:
            return lines
        lines.append(self.sky.iss_now(now))
        t = self.sky.T(now)
        lines.append("sun\t%.2f\t%.2f" % subsolar(t))
        lines.append(f"crew\t{self.crew[0]}\t{self.crew[1]}")
        lines.append(self.sky.ground_track(now))
        p = self.next_pass
        if p:
            lines.append(f"pass\t{p['kind']}\t{p['start']:.0f}\t{p['end']:.0f}\t{p['max_el']:.0f}\t{p['start_dir']}"
                         f"\t{p['end_dir']}\t{p['mag']:.1f}\t{pass_when(p['start'])}")
            t0, st, pts = path_points(p, 10)
            lines.append(f"path\tnext\t{t0}\t{st}\t{pts}")
        else:
            lines.append("pass\tX\t0\t0\t0\t\t\t99\t")
        if self.now_pass and self.now_pass is not p and self.now_pass["set"] > now:
            t0, st, pts = path_points(self.now_pass, 10)
            lines.append(f"path\tnow\t{t0}\t{st}\t{pts}")
        elif self.now_pass and self.now_pass["set"] > now:
            lines.append("path\tnow\tsame")
        else:
            lines.append("path\tnow\tnone")
        lines.append(f"sats\t{len(self.sats)}")
        for name, kind, sp in self.sats:
            t0, st, pts = path_points(sp, 20)
            lines.append(f"sat\t{name}\t{kind}\t{sp['start']:.0f}\t{sp['end']:.0f}\t{sp['max_el']:.0f}\t{sp['start_dir']}"
                         f"\t{sp['end_dir']}\t{when_text(sp['start'])}\t{t0}\t{st}\t{pts}")
        return lines


# ---- world land mask for iss.h ----------------------------------------------------------------------
def make_map():
    """Prints LAND[] for iss.h: a 480x240 equirectangular bit mask from Natural Earth 1:50m (public domain)."""
    from PIL import Image, ImageDraw
    base = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"
    W, H = 480, 240
    with httpx.Client(headers=UA, timeout=120) as h:
        land = h.get(base + "ne_50m_land.geojson").json()
        lakes = h.get(base + "ne_50m_lakes.geojson").json()
    img = Image.new("1", (W, H), 0)
    d = ImageDraw.Draw(img)

    def xy(ring):
        return [((lo + 180) / 360 * W, (90 - la) / 180 * H) for lo, la in ring]

    def polys(fc):
        for f in fc["features"]:
            g = f["geometry"]
            for poly in (g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]]):
                yield f, poly

    for _, poly in polys(land):
        d.polygon(xy(poly[0]), fill=1)
        for hole in poly[1:]:
            d.polygon(xy(hole), fill=0)
    for f, poly in polys(lakes):
        if (f["properties"].get("scalerank") or 9) <= 2:      # only the big ones show at this scale
            d.polygon(xy(poly[0]), fill=0)
    data = img.tobytes()          # 1-bit rows, MSB first, 60 bytes per row
    print("// Natural Earth 1:50m land minus big lakes (public domain); 480x240 bits, MSB first.")
    print(f"static const uint8_t LAND[{len(data)}] = {{")
    for i in range(0, len(data), 30):
        print("  " + ",".join(f"0x{b:02x}" for b in data[i:i + 30]) + ",")
    print("};")


# ---- main loop -----------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_iss", "sensecap-iss")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        feed = Feeder(http)
        last_full = 0.0
        while True:
            t_loop = time.time()
            try:
                await feed.refresh()
            except Exception as exc:
                log.warning("refresh failed: %s", exc)
            full = time.time() - last_full >= FULL_EVERY
            lines = feed.full_lines() if full else feed.fast_lines()
            msg = "\n".join(lines)
            if screen:
                if await screen.send(msg):
                    if full:
                        last_full = time.time()
                        p = feed.next_pass
                        log.info("sent full update (%d bytes); next pass %s", len(msg),
                                 when_text(p["start"]) if p else "none")
            else:
                print("----", time.strftime("%H:%M:%S"), f"{len(msg)} bytes")
                print(msg if full else msg)
                if full:
                    last_full = time.time()
                if args.once:
                    return
            await asyncio.sleep(max(0.2, FAST_EVERY - (time.time() - t_loop)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-iss.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one full update and exit")
    ap.add_argument("--make-map", action="store_true", help="print the land mask for firmware/iss.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("iss", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
