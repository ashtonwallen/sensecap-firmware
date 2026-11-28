"""Feeds the Migration firmware (migration.yaml): nocturnal bird migration over Maine and the Northeast.

BirdCast's dashboard has no documented public API and its pages give no permission for automated use, so this
does not touch it. The numbers here are this companion's own estimate from NEXRAD, the same way radar
ornithology does it, and far cruder than BirdCast's models:
  Reflectivity   Iowa Environmental Mesonet RIDGE single-site base reflectivity (N0B, lowest tilt, palette
                 index * 0.5 - 32.5 dBZ), KGYX and seven neighbours.
  What is a bird NOAA/NWS hydrometeor classification (NCEP opengeo WMS, <site>_bdhc): only "biological" pixels
                 count. If that layer is down, a shape test instead (weak, close-in echoes with nothing far out).
  Heading/speed  A sine fit around the radar (VAD) to NOAA base velocity (NCEP opengeo WMS, <site>_sr_bvel),
                 decoded through the layer's own legend, so the speed is approximate.
  How many       dBZ -> reflectivity (eta = 10^((dBZ + 13.37) / 10) cm2/km3 at S band) -> birds/km3 at 11 cm2 a
                 bird; the lowest beam climbs with range, so rings 20-120 km out give a height profile, summed
                 to birds per km2 and a mean flight height. Times the land area of the region shown.
Only counted when the sun is more than 6 degrees down; daytime "biological" echoes are mostly insects.
Both sources are free, keyless US government / university services. Season dates and species lists are a
fixed table for southern Maine written into this file (general knowledge, not a live feed).

Kept in logs/: migration_night.json (tonight's samples), migration_history.json (one line per night; first
run fills this season from IEM's N0B archive, one image per night near 11 PM, with --backfill).

Views (maps drawn here, see flowmap.py; 480x330):  0 Cumberland County   1 Maine   2 Northeast
Lines sent to the `set_migration` action (tab-separated), one call each:
  base / places / view      as in wind.py
  field  view  hex          per node: east mph + 128, north mph + 128, density 0..255
  meta   view  mode  headline  line2  level     mode L live, R replay of the last big night, Q quiet, D day
  night  label  hex  now  ticks  peak           tonight's (or last night's) curve, 48 values; now 0..47 or -1
  ctx    index  label  text                     season lines the screen cuts between; "ctx n" first
  info   status  time

Run: uv run python -m sensecap.migration [--host sensecap-migration.local] [--print] [--once] [--backfill]
     [--dump lines.txt]
"""
import argparse
import asyncio
import io
import json
import logging
import math
import re
import time
from datetime import date, datetime, timedelta, timezone

import httpx
import numpy as np
from PIL import Image

from . import LOGS
from .common import Screen, setup_logging
from .flowmap import View, base_lines, hexgrid, labels, places_line, raster

log = logging.getLogger("sensecap.migration")
UA = {"User-Agent": "sensecap-migration/0.1"}
IEM = "https://mesonet.agron.iastate.edu/data/gis/images/4326/ridge/{s}/N0B_0.{ext}"
IEM_ARCHIVE = "https://mesonet.agron.iastate.edu/archive/data/{d:%Y/%m/%d}/GIS/ridge/{s}/N0B/"
NCEP = "https://opengeo.ncep.noaa.gov/geoserver/{s}/ows"
NIGHT_FILE, HISTORY_FILE = LOGS / "migration_night.json", LOGS / "migration_history.json"

HOME = (43.66, -70.26)
MAP_H, CELL = 330, 30
GW, GH = 480 // CELL, MAP_H // CELL
# name, centre, half-width in miles, land area in km2, radars that speak for it
VIEWS = [View("CUMBERLAND COUNTY", 43.80, -70.33, 34, 480, MAP_H),
         View("MAINE", 45.25, -69.05, 205, 480, MAP_H),
         View("NORTHEAST", 43.6, -72.3, 330, 480, MAP_H)]
AREA = [2163.0, 79883.0, 327000.0]
OVER = ["THE COUNTY", "MAINE", "THE NORTHEAST"]
RADARS = {"GYX": (43.8913, -70.2565), "CBW": (46.0392, -67.8066), "BOX": (41.9558, -71.1370),
          "CXX": (44.5110, -73.1664), "ENX": (42.5865, -74.0640), "OKX": (40.8655, -72.8639),
          "BGM": (42.1997, -75.9847), "TYX": (43.7558, -75.6800)}
SPEAKS = [("GYX",), ("GYX", "CBW"), tuple(RADARS)]
COUNTY_STATES = [("23",), ("23",), ()]
TAKEN = [(0, 0, 480, 28)]

RCS, BETA = 11.0, 13.37
RINGS = np.arange(20, 121, 5)
QUIET_VID = 3.0                       # birds per km2 below which the night is called quiet
DIRS = ["N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"]
BI, GC = (156, 156, 156), (118, 118, 118)

# ---- season table (southern Maine; general knowledge, not a feed) ---------------------------------
SPRING, FALL = ((3, 1), (6, 10)), ((8, 1), (11, 15))
PEAK = {"SPRING": "MAY 10-25", "FALL": "SEP 5 - OCT 5"}
TYPICAL = {"SPRING": 30.0, "FALL": 205.0}        # usual heading, degrees
MOVING = {  # (month, half) -> species likely moving
    (3, 0): ["RED-WINGED BLACKBIRD", "COMMON GRACKLE", "KILLDEER"],
    (3, 1): ["AMERICAN WOODCOCK", "SONG SPARROW", "EASTERN PHOEBE", "FOX SPARROW"],
    (4, 0): ["TREE SWALLOW", "HERMIT THRUSH", "PINE WARBLER", "GOLDEN-CROWNED KINGLET"],
    (4, 1): ["YELLOW-RUMPED WARBLER", "PALM WARBLER", "WHITE-THROATED SPARROW", "RUBY-CROWNED KINGLET"],
    (5, 0): ["BLACK-AND-WHITE WARBLER", "OVENBIRD", "BALTIMORE ORIOLE", "GRAY CATBIRD"],
    (5, 1): ["BLACKPOLL WARBLER", "SCARLET TANAGER", "RED-EYED VIREO", "SWAINSON'S THRUSH"],
    (6, 0): ["BLACKPOLL WARBLER", "ALDER FLYCATCHER", "COMMON NIGHTHAWK"],
    (8, 0): ["YELLOW WARBLER", "LEAST SANDPIPER", "BOBOLINK"],
    (8, 1): ["AMERICAN REDSTART", "COMMON NIGHTHAWK", "SEMIPALMATED SANDPIPER", "BARN SWALLOW"],
    (9, 0): ["MAGNOLIA WARBLER", "RED-EYED VIREO", "SWAINSON'S THRUSH", "NORTHERN PARULA"],
    (9, 1): ["BLACKPOLL WARBLER", "GRAY-CHEEKED THRUSH", "YELLOW-RUMPED WARBLER", "PALM WARBLER"],
    (10, 0): ["WHITE-THROATED SPARROW", "HERMIT THRUSH", "RUBY-CROWNED KINGLET", "DARK-EYED JUNCO"],
    (10, 1): ["DARK-EYED JUNCO", "FOX SPARROW", "AMERICAN ROBIN", "GOLDEN-CROWNED KINGLET"],
    (11, 0): ["AMERICAN TREE SPARROW", "SNOW BUNTING", "COMMON LOON", "FOX SPARROW"],
}
WINTERING = ["COMMON EIDER", "LONG-TAILED DUCK", "PURPLE SANDPIPER", "HARLEQUIN DUCK", "COMMON LOON",
             "SNOW BUNTING", "AMERICAN TREE SPARROW", "DARK-EYED JUNCO", "SNOWY OWL", "COMMON REDPOLL",
             "BOHEMIAN WAXWING", "RAZORBILL", "RED-BREASTED MERGANSER", "ICELAND GULL"]
SUMMERING = ["BLACKBURNIAN WARBLER", "HERMIT THRUSH", "COMMON LOON", "PIPING PLOVER", "ATLANTIC PUFFIN",
             "OVENBIRD", "BOBOLINK", "COMMON TERN"]


# ---- sun ----------------------------------------------------------------------------------------
def sun_alt(t: float, lat: float = HOME[0], lon: float = HOME[1]) -> float:
    """Sun altitude in degrees (good to a fraction of a degree)."""
    d = t / 86400.0 - 10957.5                       # days from J2000
    g = math.radians((357.529 + 0.98560028 * d) % 360)
    q = (280.459 + 0.98564736 * d) % 360
    lam = math.radians(q + 1.915 * math.sin(g) + 0.020 * math.sin(2 * g))
    e = math.radians(23.439 - 0.00000036 * d)
    ra = math.atan2(math.cos(e) * math.sin(lam), math.cos(lam))
    dec = math.asin(math.sin(e) * math.sin(lam))
    gmst = (18.697374558 + 24.06570982441908 * d) % 24
    ha = math.radians(gmst * 15 + lon) - ra
    la = math.radians(lat)
    return math.degrees(math.asin(math.sin(la) * math.sin(dec) + math.cos(la) * math.cos(dec) * math.cos(ha)))


def crossing(t0: float, t1: float, level: float = -0.83) -> float | None:
    """The time between t0 and t1 when the sun crosses `level`, to the minute."""
    a = sun_alt(t0) - level
    t = t0
    while t < t1:
        b = sun_alt(t + 60) - level
        if (a < 0) != (b < 0):
            return t + 30
        a, t = b, t + 60
    return None


def night_of(t: float) -> tuple[date, float, float]:
    """The night this moment belongs to (or the coming one, by day): its date, sunset and sunrise epochs."""
    lt = datetime.fromtimestamp(t)
    noon = lt.replace(hour=12, minute=0, second=0, microsecond=0)
    if lt.hour < 12 and sun_alt(t) < -0.83:
        noon -= timedelta(days=1)                   # small hours: last evening's night
    elif lt.hour < 12:
        pass                                        # morning: tonight is still ahead
    n0 = noon.timestamp()
    return noon.date(), crossing(n0, n0 + 43200) or n0 + 6 * 3600, crossing(n0 + 43200, n0 + 86400) or n0 + 18 * 3600


def clock(t: float) -> str:
    return time.strftime("%I:%M %p", time.localtime(t)).lstrip("0")


def big(n: float) -> str:
    """A bird count the way a person would say it: 412,000 or 1.2 MILLION."""
    if n >= 1e6:
        return f"{n / 1e6:.1f} MILLION"
    if n >= 10000:
        return f"{round(n, -3):,.0f}"
    if n >= 1000:
        return f"{round(n, -2):,.0f}"
    return f"{round(n, -1):,.0f}"


def short(n: float) -> str:
    return f"{n / 1e6:.1f}M" if n >= 1e6 else f"{n / 1e3:.0f}K" if n >= 1000 else f"{n:.0f}"


# ---- one radar ----------------------------------------------------------------------------------
class Radar:
    def __init__(self, site: str):
        self.site, (self.lat, self.lon) = site, RADARS[site]
        self.wld = None
        self.result: dict | None = None

    def geometry(self, shape):
        dx, _, _, dy, x0, y0 = self.wld
        lon = x0 + dx * np.arange(shape[1])
        lat = y0 + dy * np.arange(shape[0])
        X = (lon[None, :] - self.lon) * 111.32 * math.cos(math.radians(self.lat))
        Y = (lat[:, None] - self.lat) * 110.57
        return np.hypot(X, Y), (np.degrees(np.arctan2(X, Y)) + 360) % 360

    def crop(self, half_km: float, shape):
        dx, _, _, dy, x0, y0 = self.wld
        hx = half_km / (111.32 * math.cos(math.radians(self.lat))) / dx
        hy = half_km / 110.57 / abs(dy)
        cx, cy = (self.lon - x0) / dx, (self.lat - y0) / dy
        c0, c1 = max(0, int(cx - hx)), min(shape[1], int(cx + hx))
        r0, r1 = max(0, int(cy - hy)), min(shape[0], int(cy + hy))
        bbox = (x0 + dx * c0 - dx / 2, y0 + dy * r1 - dy / 2, x0 + dx * c1 - dx / 2, y0 + dy * r0 - dy / 2)
        return (slice(r0, r1), slice(c0, c1)), bbox


def analyse(dbz: np.ndarray, rng: np.ndarray, bio: np.ndarray | None, rain: np.ndarray | None) -> dict:
    """Birds per km2, mean height (km) and how trustworthy, from one lowest-tilt image."""
    echo = dbz > -30
    if bio is None:
        # shape test: precipitation is strong somewhere or reaches far out; a bird bloom does neither
        near = (rng > 20) & (rng < 120)
        far = (rng > 160) & (rng < 240)
        strong = np.count_nonzero(echo & near & (dbz >= 30)) / max(1, np.count_nonzero(echo & near))
        farcov = np.count_nonzero(echo & far) / max(1, np.count_nonzero(far))
        if strong > 0.03 or farcov > 0.12:
            return {"vid": None, "alt": None, "rain": True}
        bio = echo & (dbz < 30)
        rain = np.zeros_like(echo)
    eta = np.where(bio & echo, 10 ** ((dbz + BETA) / 10.0), 0.0) / RCS          # birds per km3
    vid, mom, wet, tot = 0.0, 0.0, 0, 0
    h = lambda r: r * math.sin(math.radians(0.5)) + r * r / (2 * 8495.0)
    for r0 in RINGS:
        ring = (rng >= r0) & (rng < r0 + 5)
        ok = ring & ~rain
        tot += np.count_nonzero(ring)
        wet += np.count_nonzero(ring & rain)
        if np.count_nonzero(ok) < 20:
            continue
        dens = float(eta[ok].mean())
        dh = h(r0 + 5) - h(r0)
        vid += dens * dh
        mom += dens * dh * h(r0 + 2.5)
    if wet / max(1, tot) > 0.12:                    # precipitation over the radar: no honest count
        return {"vid": None, "alt": None, "rain": True}
    return {"vid": vid, "alt": mom / vid if vid > 0 else None, "rain": False}


class Fetcher:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.vel_lut: tuple[np.ndarray, np.ndarray] | None = None

    async def get(self, url: str, **params) -> httpx.Response:
        r = await self.http.get(url, params=params or None, headers=UA, timeout=45)
        r.raise_for_status()
        return r

    async def legend(self):
        """Colour -> knots for the base velocity layer, read off its legend bar (labels are evenly spaced)."""
        r = await self.get(NCEP.format(s="kgyx"), service="WMS", version="1.1.1", request="GetLegendGraphic",
                           format="image/png", layer="kgyx_sr_bvel")
        a = np.array(Image.open(io.BytesIO(r.content)).convert("RGB")).astype(int)
        marks = [-100, -80, -60, -45, -20, 0, 20, 45, 60, 80, 100]
        xs = 32 + 45.5 * np.arange(11)
        cols, vals = [], []
        for x in range(36, a.shape[1] - 8):
            cols.append(a[6, x])
            vals.append(float(np.interp(x, xs, marks)))
        self.vel_lut = (np.array(cols), np.array(vals))

    async def wms(self, site: str, layer: str, bbox, size) -> np.ndarray:
        r = await self.get(NCEP.format(s=f"k{site.lower()}"), SERVICE="WMS", REQUEST="GetMap", VERSION="1.1.1",
                           LAYERS=f"k{site.lower()}_{layer}", STYLES="", SRS="EPSG:4326",
                           BBOX=",".join(f"{v:.5f}" for v in bbox), WIDTH=size[1], HEIGHT=size[0],
                           FORMAT="image/png", TRANSPARENT="true")
        if not r.headers.get("content-type", "").startswith("image/"):
            raise ValueError(r.text[:120])
        return np.array(Image.open(io.BytesIO(r.content)).convert("RGBA")).astype(int)

    def knots(self, rgb: np.ndarray) -> np.ndarray:
        cols, vals = self.vel_lut
        d = ((rgb[:, None, :] - cols[None, :, :]) ** 2).sum(axis=2)
        k = d.argmin(axis=1)
        return np.where(d[np.arange(len(k)), k] < 900, vals[k], np.nan)

    async def radar(self, rad: Radar, with_velocity: bool) -> dict | None:
        try:
            if rad.wld is None:
                rad.wld = [float(x) for x in (await self.get(IEM.format(s=rad.site, ext="wld"))).text.split()]
            meta = (await self.get(IEM.format(s=rad.site, ext="json"))).json()["meta"]
            valid = datetime.strptime(meta["valid"], "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc).timestamp()
            if time.time() - valid > 2400:
                return None
            idx = np.array(Image.open(io.BytesIO((await self.get(IEM.format(s=rad.site, ext="png"))).content)))
        except Exception as exc:
            log.info("%s reflectivity unavailable: %s", rad.site, exc)
            return None
        win, bbox = rad.crop(250, idx.shape)
        rng_full, az_full = rad.geometry(idx.shape)
        rng, az = rng_full[win], az_full[win]
        dbz = np.where(idx[win] > 0, idx[win] * 0.5 - 32.5, -99.0)
        bio = rain = None
        try:
            hc = await self.wms(rad.site, "bdhc", bbox, dbz.shape)
            seen = hc[..., 3] > 0
            is_ = lambda c: seen & (abs(hc[..., 0] - c[0]) < 6) & (abs(hc[..., 1] - c[1]) < 6) & (abs(hc[..., 2] - c[2]) < 6)
            bio = is_(BI)
            rain = seen & ~bio & ~is_(GC)
        except Exception as exc:
            log.info("%s classification unavailable, using the shape test: %s", rad.site, exc)
        out = analyse(dbz, rng, bio, rain)
        out.update(site=rad.site, t=valid, dir=None, spd=None, classified=bio is not None)
        if with_velocity and out["vid"] and out["vid"] >= QUIET_VID and bio is not None:
            try:
                if self.vel_lut is None:
                    await self.legend()
                vel = await self.wms(rad.site, "sr_bvel", bbox, dbz.shape)
                m = bio & (vel[..., 3] > 0) & (rng > 25) & (rng < 90)
                if np.count_nonzero(m) > 400:
                    kt = self.knots(vel[m][:, :3])
                    good = ~np.isnan(kt)
                    a = np.radians(az[m][good])
                    A = np.stack([np.sin(a), np.cos(a), np.ones_like(a)], axis=1)
                    (u, v, _), *_ = np.linalg.lstsq(A, kt[good], rcond=None)
                    # every 30-degree sector must have data, or the fit is a guess
                    if len(np.unique((np.degrees(a) // 30).astype(int))) >= 10:
                        out["dir"] = float(math.degrees(math.atan2(u, v)) % 360)
                        out["spd"] = float(math.hypot(u, v) * 1.151)
            except Exception as exc:
                log.info("%s velocity unavailable: %s", rad.site, exc)
        return out

    async def archive(self, site: str, night: date) -> float | None:
        """Birds per km2 near 11 PM local on a past night, from IEM's archive; None for rain or no data."""
        target = datetime(night.year, night.month, night.day, tzinfo=timezone.utc) + timedelta(days=1, hours=3)
        base = IEM_ARCHIVE.format(d=target, s=site)
        names = re.findall(rf'href="({site}_N0B_(\d{{12}})\.png)"', (await self.get(base)).text)
        if not names:
            return None
        name, stamp = min(names, key=lambda n: abs(datetime.strptime(n[1], "%Y%m%d%H%M").replace(
            tzinfo=timezone.utc) - target))
        if abs(datetime.strptime(stamp, "%Y%m%d%H%M").replace(tzinfo=timezone.utc) - target) > timedelta(hours=1):
            return None
        idx = np.array(Image.open(io.BytesIO((await self.get(base + name)).content)))
        rad = Radar(site)
        rad.wld = [float(x) for x in (await self.get(base + name[:-3] + "wld")).text.split()]
        rng, _ = rad.geometry(idx.shape)
        return analyse(np.where(idx > 0, idx * 0.5 - 32.5, -99.0), rng, None, None)["vid"]


# ---- state kept between runs ----------------------------------------------------------------------
def load(path, default):
    try:
        return json.loads(path.read_text())
    except (OSError, ValueError):
        return default


def save(path, obj):
    LOGS.mkdir(exist_ok=True)
    path.write_text(json.dumps(obj))


def season(d: date) -> str | None:
    md = (d.month, d.day)
    return "SPRING" if SPRING[0] <= md <= SPRING[1] else "FALL" if FALL[0] <= md <= FALL[1] else None


def season_start(d: date) -> date:
    """First day of the migration season this date is in or last saw."""
    for y in (d.year, d.year - 1):
        for s in (FALL, SPRING):
            start = date(y, *s[0])
            if start <= d:
                return start
    return d


async def backfill(fetch: Fetcher, history: dict, today: date):
    start = season_start(today)
    d, n = start, 0
    while d < today:
        key = d.isoformat()
        if key not in history and season(d):
            try:
                vid = await fetch.archive("GYX", d)
            except Exception as exc:
                log.info("archive %s: %s", key, exc)
                vid = None
            history[key] = {"vid": vid, "src": "archive"}
            n += 1
            await asyncio.sleep(0.4)
        d += timedelta(days=1)
    if n:
        save(HISTORY_FILE, history)
        log.info("history: filled %d nights from the IEM archive", n)


def last_big(history: dict) -> tuple[str, dict] | None:
    nights = sorted((k, v) for k, v in history.items() if v.get("vid"))
    if not nights:
        return None
    recent = [kv for kv in nights if kv[0] >= (date.today() - timedelta(days=200)).isoformat()] or nights
    top = max(v["vid"] for _, v in recent)
    bar = max(20.0, 0.4 * top)
    for k, v in reversed(recent):
        if v["vid"] >= bar:
            return k, v
    return None


# ---- what to show -----------------------------------------------------------------------------------
def compass(deg: float) -> str:
    return DIRS[int((deg + 11.25) // 22.5) % 16]


def region(results: dict, v: int) -> dict | None:
    """The radars that speak for a view, blended: birds per km2, heading, speed, height."""
    rs = [results[s] for s in SPEAKS[v] if results.get(s) and results[s]["vid"] is not None]
    if not rs:
        return None
    vid = float(np.mean([r["vid"] for r in rs]))
    w = [(r["vid"], r) for r in rs if r["dir"] is not None]
    out = {"vid": vid, "dir": None, "spd": None, "alt": None, "n": len(rs)}
    if w:
        u = sum(k * r["spd"] * math.sin(math.radians(r["dir"])) for k, r in w) / sum(k for k, _ in w)
        n = sum(k * r["spd"] * math.cos(math.radians(r["dir"])) for k, r in w) / sum(k for k, _ in w)
        out["dir"], out["spd"] = math.degrees(math.atan2(u, n)) % 360, math.hypot(u, n)
    alts = [(r["vid"], r["alt"]) for r in rs if r["alt"] and r["vid"] > 0]
    if alts:
        out["alt"] = sum(k * a for k, a in alts) / sum(k for k, _ in alts)
    return out


def field_line(v: int, results: dict, fallback: tuple[float, float, float] | None) -> str:
    """Per node: where the birds are heading and how thick they are, blended between radars by distance."""
    view = VIEWS[v]
    u, w, a = (np.zeros(GW * GH) for _ in range(3))
    live = [r for r in results.values() if r and r["vid"] is not None]
    for k in range(GW * GH):
        lat, lon = view.latlon(CELL / 2 + CELL * (k % GW), CELL / 2 + CELL * (k // GW))
        if fallback:
            deg, spd, vid = fallback
        else:
            ws, uu, nn, vv, wd = 0.0, 0.0, 0.0, 0.0, 0.0
            for r in live:
                rl, ro = RADARS[r["site"]]
                d = math.hypot((lon - ro) * 80.0, (lat - rl) * 111.0)
                wt = 1.0 / (d * d + 2500.0)
                ws += wt
                vv += wt * r["vid"]
                if r["dir"] is not None:
                    wd += wt
                    uu += wt * r["spd"] * math.sin(math.radians(r["dir"]))
                    nn += wt * r["spd"] * math.cos(math.radians(r["dir"]))
            vid = vv / ws if ws else 0.0
            if wd:
                deg, spd = math.degrees(math.atan2(uu, nn)), math.hypot(uu / wd, nn / wd)
            else:
                deg, spd = 0.0, 0.0
        u[k] = spd * math.sin(math.radians(deg))
        w[k] = spd * math.cos(math.radians(deg))
        a[k] = 255 * min(1.0, math.sqrt(max(0.0, vid) / 400.0))
    return f"field\t{v}\t{hexgrid(np.clip(np.round(u), -127, 127) + 128, np.clip(np.round(w), -127, 127) + 128, a)}"


def level(vid: float) -> int:
    """0..7 for the particle count and colour: 0 nothing, 7 a huge night."""
    return 0 if vid < QUIET_VID else int(min(7, 1 + math.log2(vid / QUIET_VID) * 0.9))


def context(today: date, history: dict, sunset: float, sunrise: float) -> list[tuple[str, str]]:
    out = []
    s = season(today)
    half = (today.month, 0 if today.day <= 15 else 1)
    if s:
        end = date(today.year, *(SPRING if s == "SPRING" else FALL)[1])
        out.append((f"{s} MIGRATION", f"PEAK {PEAK[s]}  ENDS IN {(end - today).days} DAYS"))
        names = MOVING.get(half) or MOVING.get((today.month, 0)) or []
        for i in range(0, len(names), 2):
            out.append(("LIKELY MOVING NOW", ", ".join(names[i:i + 2])[:38]))
    else:
        nxt = min((date(y, *st[0]), nm) for y in (today.year, today.year + 1)
                  for st, nm in ((SPRING, "SPRING"), (FALL, "FALL")) if date(y, *st[0]) > today)
        out.append(("BETWEEN SEASONS", f"{nxt[1]} MIGRATION IN {(nxt[0] - today).days} DAYS"))
        out.append((f"{nxt[1]} PEAK", PEAK[nxt[1]]))
        here = WINTERING if today.month in (11, 12, 1, 2) else SUMMERING
        k = today.toordinal() % len(here)
        pick = [here[(k + i) % len(here)] for i in range(4)]
        for i in range(0, 4, 2):
            out.append(("WINTERING HERE NOW" if here is WINTERING else "NESTING HERE NOW", ", ".join(pick[i:i + 2])[:38]))
    lb = last_big(history)
    if lb:
        d = date.fromisoformat(lb[0])
        out.append(("LAST BIG NIGHT", f"{d:%b} {d.day}  {big(lb[1]['vid'] * AREA[0])} OVER THE COUNTY".upper()[:38]))
    nights = [v["vid"] for k, v in history.items() if v.get("vid") is not None and k >= season_start(today).isoformat()]
    if len(nights) >= 5:
        out.append(("THIS SEASON", f"{sum(1 for x in nights if x >= 20)} BUSY NIGHTS OF {len(nights)} SEEN"))
    out.append(("TONIGHT", f"SUNSET {clock(sunset)}  SUNRISE {clock(sunrise)}"))
    return out[:8]


def night_line(night: dict, sunset: float, sunrise: float, now: float, label: str) -> str:
    bins = np.zeros(48)
    span = max(1.0, sunrise - sunset)
    for t, vid in night.get("samples", []):
        k = int((t - sunset) / span * 48)
        if 0 <= k < 48 and vid is not None:
            bins[k] = max(bins[k], vid)
    top = max(float(bins.max()), 40.0)
    pos = int((now - sunset) / span * 48)
    peak = ""
    if bins.max() >= QUIET_VID:
        k = int(bins.argmax())
        peak = f"PEAK {short(bins.max() * AREA[0])} {clock(sunset + (k + 0.5) / 48 * span)}"
    # hour marks: bin and label for every second hour of the night
    ticks, t = [], (int(sunset) // 3600 + 1) * 3600
    while t < sunrise:
        h = time.localtime(t).tm_hour
        if h % 2 == 0:
            ticks.append(f"{int((t - sunset) / span * 48)}:{(h % 12) or 12}")
        t += 3600
    return "\t".join(["night", label, hexgrid(np.round(bins / top * 255)), str(pos if 0 <= pos < 48 else -1),
                      ",".join(ticks), peak])


def build(results: dict, night: dict, history: dict, now: float, status: str) -> list[str]:
    nd, sunset, sunrise = night_of(now)
    dark = sun_alt(now) < -6
    lines = []
    lb = last_big(history)
    for v in range(3):
        reg = region(results, v) if dark else None
        fb = None
        if reg and reg["vid"] >= QUIET_VID:
            n = reg["vid"] * AREA[v]
            head = f"{big(n)} BIRDS ALOFT"
            bits = []
            if reg["dir"] is not None:
                bits.append(f"HEADING {compass(reg['dir'])}  {reg['spd']:.0f} MPH")
            if reg["alt"]:
                bits.append(f"{round(reg['alt'] * 3281, -2):,.0f} FT")
            line2 = "  ".join(bits) or f"OVER {OVER[v]}"
            mode, lvl = "L", level(reg["vid"])
            if reg["dir"] is None:                 # numbers but no fit: drift the usual way for the season
                s = season(nd) or ("FALL" if nd.month >= 7 else "SPRING")
                fb = (TYPICAL[s], 22.0, reg["vid"])
        else:
            if not dark:
                mode, head = "D", "DAYLIGHT"
                line2 = f"BIRDS FLY AFTER DARK  SUNSET {clock(sunset)}" if now < sunset else "BIRDS FLY AFTER DARK"
            elif reg is None:
                mode, head = "Q", ("PRECIP ON RADAR" if any(r and r.get("rain") for r in results.values()) else "NO RADAR")
                line2 = "CAN'T COUNT BIRDS RIGHT NOW"
            else:
                mode, head, line2 = "Q", "QUIET NIGHT", "NO MIGRATION ON RADAR"
            lvl = 0
            if lb:                                  # ghost streams: the last big night again, dim
                d = date.fromisoformat(lb[0])
                s = season(d) or "FALL"
                fb = (lb[1].get("dir") or TYPICAL[s], lb[1].get("spd") or 22.0, lb[1]["vid"])
                mode = "R" if mode == "Q" else mode
                lvl = level(lb[1]["vid"])
        lines.append(field_line(v, results if not fb else {}, fb))
        lines.append(f"meta\t{v}\t{mode}\t{head[:25]}\t{line2[:38]}\t{lvl}")
    s0, s1, label, at = night.get("sunset", sunset), night.get("sunrise", sunrise), "TONIGHT", now
    if night.get("date") != nd.isoformat():
        label, at = "LAST NIGHT", -1e9              # by day: the night that just ended
    lines.append(night_line(night, s0, s1, at, label))
    ctx = context(nd, history, sunset, sunrise)
    lb_day = f"{date.fromisoformat(lb[0]):%b} {date.fromisoformat(lb[0]).day}".upper() if lb else ""
    lines.append("replay\t" + lb_day)
    lines.append(f"ctx\tn\t{len(ctx)}")
    lines += [f"ctx\t{i}\t{a}\t{b}" for i, (a, b) in enumerate(ctx)]
    lines.append(f"info\t{status}\t{clock(now)}")
    return lines


def static_lines() -> list[str]:
    out = []
    for i, v in enumerate(VIEWS):
        out += base_lines(i, raster(v, COUNTY_STATES[i]))
        out.append(places_line(i, labels(v, TAKEN)))
        out.append(f"view\t{i}\t{v.name}")
    return out


class MigScreen(Screen):
    def __init__(self, *a):
        super().__init__(*a)
        self.fresh = False

    async def _connected(self):
        await super()._connected()
        self.fresh = True


async def run(args):
    screen = None if args.print else MigScreen(args.host, "set_migration", "sensecap-migration")
    if screen:
        await screen.start()
    static = await asyncio.to_thread(static_lines)
    history = load(HISTORY_FILE, {})
    night = load(NIGHT_FILE, {})
    radars = {s: Radar(s) for s in RADARS}
    results: dict = {}
    sent: dict[str, str] = {}
    polled = {"GYX": 0.0, "rest": 0.0}
    status = "WAITING"
    async with httpx.AsyncClient() as http:
        fetch = Fetcher(http)
        if args.backfill or (screen and not history):
            await backfill(fetch, history, date.today())
        while True:
            now = time.time()
            nd, sunset, sunrise = night_of(now)
            dark = sun_alt(now) < -6
            if night.get("date") != nd.isoformat() and (dark or now > sunset):
                if night.get("samples"):            # close the old night: keep its curve and its peak
                    best = max(night["samples"], key=lambda s: s[1] or 0)
                    if best[1] is not None:
                        history[night["date"]] = {"vid": best[1], "src": "live", "dir": night.get("dir"),
                                                  "spd": night.get("spd")}
                        save(HISTORY_FILE, history)
                night = {"date": nd.isoformat(), "sunset": sunset, "sunrise": sunrise, "samples": []}
            if dark:
                if now - polled["GYX"] >= 600:
                    polled["GYX"] = now
                    results["GYX"] = await fetch.radar(radars["GYX"], True)
                    r = results["GYX"]
                    status = "NEXRAD EST" if r else "NO RADAR"
                    if r and r["vid"] is not None:
                        night["samples"].append([now, r["vid"]])
                        if r["dir"] is not None and r["vid"] >= max(s[1] or 0 for s in night["samples"]):
                            night["dir"], night["spd"] = r["dir"], r["spd"]
                        save(NIGHT_FILE, night)
                    elif r:
                        night["samples"].append([now, None])
                    log.info("KGYX %s", {k: (round(x, 1) if isinstance(x, float) else x) for k, x in (r or {}).items()})
                if now - polled["rest"] >= 1800:
                    polled["rest"] = now
                    for s in RADARS:
                        if s != "GYX":
                            results[s] = await fetch.radar(radars[s], True)
                            await asyncio.sleep(1)
            else:
                results.clear()
                status = "NEXRAD EST"
            live = build(results, night, history, now, status)
            if not screen:
                print("----", time.strftime("%H:%M:%S"))
                for ln in static + live:
                    print(ln if len(ln) <= 150 else f"{ln[:150]}...   [{len(ln)} chars]")
                for s, r in results.items():
                    print("#", s, {k: (round(x, 2) if isinstance(x, float) else x) for k, x in (r or {}).items()})
                print(f"largest message {max(len(x) for x in static + live)} chars; history {len(history)} nights")
                if args.dump:
                    with open(args.dump, "w", encoding="utf-8") as f:
                        f.write("\n".join(static + live) + "\n")
                if args.once:
                    return
                await asyncio.sleep(600)
                continue
            if screen.service:
                if screen.fresh:
                    screen.fresh = False
                    sent.clear()
                    for ln in static:
                        await screen.send(ln)
                        await asyncio.sleep(0.15)
                for ln in live:
                    p = ln.split("\t")
                    key = "\t".join(p[:2]) if p[0] in ("field", "meta", "ctx") else p[0]
                    if sent.get(key) != ln and await screen.send(ln):
                        sent[key] = ln
                        await asyncio.sleep(0.05)
            await asyncio.sleep(30)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-migration.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--backfill", action="store_true", help="fill this season's nights from the IEM archive first")
    ap.add_argument("--dump", help="with --print: also write every full line to this file")
    args = ap.parse_args()
    setup_logging("migration", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
