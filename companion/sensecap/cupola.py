"""Feeds the Cupola firmware (cupola.yaml): the view down from the International Space Station right now.

Sources (all free, no key):
  CelesTrak GP     the ISS elements as a TLE (CATNR 25544), shared with iss.py through logs/iss_tle_iss.txt and
                   fetched at most every 8 h. Orbit by skyfield (SGP4) through iss.py's Sky.
  NOAA GMGSI       Global Mosaic of Geostationary Satellite Imagery, longwave infrared, hourly, about 8 km:
                   https://noaa-gmgsi-pds.s3.amazonaws.com/GMGSI_LW/  (NOAA Open Data Dissemination, public
                   domain). Cloud here is "colder than the clear ground or sea nearby", so high and deep cloud
                   shows well and low warm cloud (marine stratus, fog) is under-read. Covers 72 S to 72 N.
  NOAA GOES-19 GLM lightning flashes (noaa-goes19 on AWS, public domain) through lightning.py's parser, polled
                   only while the station is over the Americas (the instrument's field of view).
  NOAA SWPC        planetary Kp index: https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json
                   (public domain).
  Natural Earth    (public domain) for the names: countries, states and provinces, geographic regions, seas.
                   --make-map also bakes its land, the Natural Earth II shaded-relief colours and the
                   populated places into firmware/cupola_map.h.

Messages to the `set_cupola` action (tab-separated lines; empty field = missing):
  now   unix_time
  src   LIVE|OLD TLE  tle_age_h
  trk   t0 step  "lat,lon,alt_km ..."      ground track from 60 s ago to 11 min ahead
  spd   speed_kmh
  sun   sub_lat sub_lon  next(R sunrise, S sunset) epoch  lit_now(0/1)
  lbl   text                                what is below
  nxt   text epoch                          what is coming and when it is reached
  pass  kind(V visible, N any) start_epoch max_el start_dir end_dir when_text     next pass over Portland
  kp    value
  home  lat lon name
  orb   t0 step  "lat,lon,lit ..."          one orbit, for the world map (own message, every 5 min)
  cld   id lat0 lon0 dlat dlon rows cols age_min    cloud patch header; lat0/lon0 = centre of the top-left cell
  c     id row chars                        one row, one character per cell: '0' (clear) .. '?' (deep cloud)
  fl    "delay_s,lat,lon ..."               lightning flashes to play back with their real spacing

Run: uv run python -m sensecap.cupola [--host sensecap-cupola.local] [--print] [--once]
     uv run python -m sensecap.cupola --make-map   (writes firmware/cupola_map.h)
"""
import argparse
import asyncio
import base64
import json
import logging
import math
import re
import time
from datetime import datetime, timedelta, timezone

import httpx
import numpy as np

from . import FIRMWARE, LOGS
from .common import Screen, clean, setup_logging
from .iss import LAT, LON, TLE_EVERY, TLE_SOURCES, Sky, parse_tle, pass_when, subsolar, sun_unit

log = logging.getLogger("sensecap.cupola")

UA = {"User-Agent": "sensecap-cupola/0.1"}
DIR = LOGS / "cupola"
NE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"
NE_RASTER = "https://naciscdn.org/naturalearth/50m/raster/NE2_50M_SR_W.zip"
GMGSI = "https://noaa-gmgsi-pds.s3.amazonaws.com"
KP_URL = "https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json"
R_EARTH = 6371.0
CORE_EVERY, CLOUD_EVERY, ORB_EVERY, KP_EVERY, GLM_EVERY, PASS_EVERY = 30.0, 45.0, 300.0, 900.0, 20.0, 1800.0
PATCH, CELL = 128, 0.4                       # cloud patch: cells a side, degrees of latitude per cell
DIRS16 = ["N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"]
DIRS8 = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"]
SHORT = {"UNITED STATES OF AMERICA": "UNITED STATES", "DEM. REP. CONGO": "DR CONGO", "CENTRAL AFRICAN REP.": "C.A.R.",
         "DOMINICAN REP.": "DOMINICAN REPUBLIC", "BOSNIA AND HERZ.": "BOSNIA", "PAPUA NEW GUINEA": "PAPUA NEW GUINEA",
         "FR. S. ANTARCTIC LANDS": "KERGUELEN", "FALKLAND IS.": "FALKLAND ISLANDS", "SOLOMON IS.": "SOLOMON ISLANDS",
         "EQ. GUINEA": "EQUATORIAL GUINEA", "W. SAHARA": "WESTERN SAHARA", "S. SUDAN": "SOUTH SUDAN",
         "UNITED ARAB EMIRATES": "U.A.E.", "FR. POLYNESIA": "FRENCH POLYNESIA", "N. CYPRUS": "CYPRUS",
         "RUSSIAN FEDERATION": "RUSSIA", "CZECHIA": "CZECHIA", "SOUTH GEORGIA AND THE ISLANDS": "SOUTH GEORGIA"}


def up(s, limit=40) -> str:
    s = clean(str(s or ""), 80).upper()
    s = re.sub(r"[^A-Z0-9 .,:\-+/'()]", "", s)
    return s[:limit].rstrip()


def geojson(name: str) -> dict:
    """A Natural Earth layer, kept in logs/cupola/."""
    DIR.mkdir(parents=True, exist_ok=True)
    path = DIR / f"{name}.geojson"
    if not path.exists():
        with httpx.Client(headers=UA, timeout=120, follow_redirects=True) as h:
            r = h.get(NE + name + ".geojson")
            r.raise_for_status()
            path.write_bytes(r.content)
    return json.loads(path.read_text(encoding="utf-8"))


def polygons(fc):
    for f in fc["features"]:
        g = f["geometry"]
        if not g:
            continue
        for poly in (g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]] if g["type"] == "Polygon" else []):
            yield f, poly


def prop(f, key):
    p = f["properties"]
    return p.get(key, p.get(key.upper(), p.get(key.lower())))


def haversine(lat1, lon1, lat2, lon2):
    """km; lat2/lon2 may be arrays."""
    p1, p2 = np.radians(lat1), np.radians(lat2)
    a = np.sin((p2 - p1) / 2) ** 2 + np.cos(p1) * np.cos(p2) * np.sin(np.radians(lon2 - lon1) / 2) ** 2
    return 2 * R_EARTH * np.arcsin(np.sqrt(np.clip(a, 0, 1)))


def bearing(lat1, lon1, lat2, lon2) -> float:
    p1, p2, dl = math.radians(lat1), math.radians(lat2), math.radians(lon2 - lon1)
    return math.degrees(math.atan2(math.sin(dl) * math.cos(p2),
                                   math.cos(p1) * math.sin(p2) - math.sin(p1) * math.cos(p2) * math.cos(dl))) % 360


# ---- names: what is below ---------------------------------------------------------------------------
class Names:
    """Quarter-degree rasters of country, state, region and sea ids drawn from Natural Earth."""
    W, H = 1440, 720

    def __init__(self):
        from PIL import Image, ImageDraw

        def raster(layer, name_of, keep=lambda f: True, big_first=True):
            fc = geojson(layer)
            names, items = [""], []
            for f, poly in polygons(fc):
                if not keep(f):
                    continue
                nm = name_of(f)
                if not nm:
                    continue
                xs = [p[0] for p in poly[0]]
                ys = [p[1] for p in poly[0]]
                items.append(((max(xs) - min(xs)) * (max(ys) - min(ys)), nm, poly))
            items.sort(key=lambda t: -t[0] if big_first else t[0])
            img = Image.new("I", (self.W, self.H), 0)
            d = ImageDraw.Draw(img)
            ids = {}
            for _, nm, poly in items:
                i = ids.setdefault(nm, len(ids) + 1)
                if i == len(names):
                    names.append(nm)
                d.polygon([((lo + 180) * 4, (90 - la) * 4) for lo, la in poly[0]], fill=i)
            return np.asarray(img, dtype=np.int32), names

        def country(f):
            n = up(prop(f, "NAME"))
            return SHORT.get(n, n)

        self.country, self.country_names = raster("ne_50m_admin_0_countries", country)
        self.state, self.state_names = raster("ne_50m_admin_1_states_provinces", lambda f: up(prop(f, "name")))
        skip = {"Continent", "Isthmus", "Geoarea", "Coast"}
        self.region, self.region_names = raster(
            "ne_50m_geography_regions_polys", lambda f: up(prop(f, "NAME")),
            keep=lambda f: prop(f, "FEATURECLA") not in skip and (prop(f, "SCALERANK") or 9) <= 4)
        self.sea, self.sea_names = raster("ne_50m_geography_marine_polys", lambda f: up(prop(f, "name")))
        ys, xs = np.nonzero(self.country[::2, ::2])
        self.land_lat, self.land_lon = 90 - (ys * 2 + 0.5) / 4, (xs * 2 + 0.5) / 4 - 180
        self.land_id = self.country[::2, ::2][ys, xs]
        self.land_state = self.state[::2, ::2][ys, xs]

    def cell(self, lat, lon):
        return min(self.H - 1, max(0, int((90 - lat) * 4))), int((lon + 180) * 4) % self.W

    def is_land(self, lat, lon) -> bool:
        y, x = self.cell(lat, lon)
        return bool(self.country[y, x])

    def key(self, lat, lon):
        """Something that changes when the place does: country (land) or sea (water)."""
        y, x = self.cell(lat, lon)
        c = int(self.country[y, x])
        return ("L", self.country_names[c]) if c else ("W", self.sea_names[int(self.sea[y, x])])

    def below(self, lat, lon) -> str:
        y, x = self.cell(lat, lon)
        c = int(self.country[y, x])
        if c:
            country = self.country_names[c]
            region = self.region_names[int(self.region[y, x])]
            state = self.state_names[int(self.state[y, x])]
            if country not in ("UNITED STATES", "CANADA", "AUSTRALIA"):
                state = ""
            the = "THE " if region and re.search(r"DESERT|MOUNTAINS|PLAIN|PLATEAU|BASIN|RANGE|ALPS|ANDES|HIMALAYA|STEPPE|"
                                                 r"SAHARA|OUTBACK|PENINSULA|HIGHLANDS|SAHEL|PAMPAS|TUNDRA|ISLANDS|"
                                                 r"GREAT|ROCKY|LOWLAND|ALTIPLANO", region) and not region.startswith("THE ") else ""
            second = state or country
            lines = []
            if region and second and region != second:
                lines += [f"OVER {the}{region}, {second}", f"OVER {the}{region}"]
            elif region:
                lines.append(f"OVER {the}{region}")
            if state and country:
                lines.append(f"OVER {state}, {country}")
            lines.append(f"OVER {country or 'LAND'}")
            return next((ln for ln in lines if len(ln) <= 39), lines[-1][:39])
        sea = self.sea_names[int(self.sea[y, x])] or "OPEN OCEAN"
        d = haversine(lat, lon, self.land_lat, self.land_lon)
        i = int(np.argmin(d))
        mi = float(d[i]) * 0.621371
        st = self.state_names[int(self.land_state[i])]
        land = st if st and self.country_names[int(self.land_id[i])] in ("UNITED STATES", "CANADA", "AUSTRALIA")             else self.country_names[int(self.land_id[i])]
        short = sea.replace("NORTH ", "N ").replace("SOUTH ", "S ")
        if mi < 60:
            tail = f", OFF {land}"
        else:
            mi = round(mi, -1) if mi < 1000 else round(mi, -2)
            way = DIRS8[int((bearing(self.land_lat[i], self.land_lon[i], lat, lon) + 22.5) // 45) % 8]
            tail = f", {mi:,.0f} MI {way} OF {land}"
        for s in (sea, sea.replace("ATLANTIC OCEAN", "ATLANTIC").replace("PACIFIC OCEAN", "PACIFIC"),
                  short.replace("ATLANTIC OCEAN", "ATLANTIC").replace("PACIFIC OCEAN", "PACIFIC")):
            if len(s + tail) <= 39:
                return s + tail
        return (short.replace("ATLANTIC OCEAN", "ATLANTIC").replace("PACIFIC OCEAN", "PACIFIC") + tail)[:39].rstrip(" ,.")

    def coming(self, pts) -> tuple[str, float] | None:
        """pts: (t, lat, lon) ahead. The first change of country or sea, as (text, epoch)."""
        k0 = self.key(pts[0][1], pts[0][2])
        run = None
        for t, la, lo in pts[1:]:
            k = self.key(la, lo)
            if k == k0 or not k[1]:
                run = None
                continue
            if run and run[0] == k:                 # hold for two samples so slivers don't count
                kind, name = k
                if kind == "L":
                    return (f"COAST OF {name}" if k0[0] == "W" else name), run[1]
                return name, run[1]
            run = (k, t)
        return None


# ---- cloud: NOAA GMGSI longwave mosaic -------------------------------------------------------------
class Clouds:
    """The newest hourly mosaic as cloud levels 0..15 on a 0.2 degree grid, 72 N to 72 S."""
    STEP = 0.2

    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.level: np.ndarray | None = None
        self.valid = 0.0                    # unix time of the image
        self.checked = 0.0
        self.key = ""
        self.npz = DIR / "cloud.npz"
        try:
            d = np.load(self.npz)
            self.level, self.valid, self.key = d["level"], float(d["valid"]), str(d["key"])
        except (OSError, ValueError, KeyError):
            pass

    async def newest(self) -> str | None:
        now = datetime.now(timezone.utc)
        for h in (now, now - timedelta(hours=1), now - timedelta(hours=2), now - timedelta(hours=3)):
            r = await self.http.get(f"{GMGSI}/", params={"list-type": "2", "prefix": f"GMGSI_LW/{h:%Y/%m/%d/%H}/"},
                                    headers=UA, timeout=30)
            r.raise_for_status()
            keys = re.findall(r"<Key>([^<]+\.nc)</Key>", r.text)
            if keys:
                return sorted(keys)[-1]
        return None

    @staticmethod
    def reduce(blob: bytes) -> tuple[np.ndarray, float]:
        import io

        import h5py
        from PIL import Image
        with h5py.File(io.BytesIO(blob), "r") as f:
            count = f["data"][0].astype(np.float32)
            lat = f["lat"][:, 0].astype(np.float64)
            lon0, lon1 = float(f["lon"][0, 1]), float(f["lon"][0, 2])
            valid = float(f["time"][0])
        bad = (count <= 0) | (count > 255)
        temp = np.where(count > 176, 418.0 - count, (660.0 - count) / 2.0)        # GVAR count to kelvin
        temp[bad] = np.nan
        step = Clouds.STEP
        lats = 72 - (np.arange(int(144 / step)) + 0.5) * step
        lons = -180 + (np.arange(int(360 / step)) + 0.5) * step
        rows = np.clip(np.searchsorted(-lat, -lats), 1, len(lat) - 2)
        cols = (np.round((lons - lon0) / (lon1 - lon0)).astype(int) + 1) % count.shape[1]
        acc = [temp[np.ix_(np.clip(rows + dr, 0, len(lat) - 1), (cols + dc) % count.shape[1])]
               for dr in (-1, 0, 1) for dc in (-1, 0, 1)]
        t = np.nanmean(np.stack(acc), axis=0)
        # the clear-sky temperature nearby: the warm end of each 6 degree block, smoothed, with a floor
        b = 30
        blocks = t[: t.shape[0] // b * b, : t.shape[1] // b * b].reshape(t.shape[0] // b, b, t.shape[1] // b, b)
        warm = np.nanpercentile(blocks, 92, axis=(1, 3))
        warm = np.where(np.isnan(warm), 280.0, warm).astype(np.float32)
        ref = np.asarray(Image.fromarray(warm).resize((t.shape[1], t.shape[0]), Image.BICUBIC))
        floor = 276.0 - 30.0 * np.sin(np.radians(lats)) ** 2
        ref = np.maximum(ref, floor[:, None])
        cold = np.clip((ref - t - 5.0) / 42.0, 0, 1)
        deep = np.clip((238.0 - t) / 30.0, 0, 1) * 0.5
        lvl = np.clip(np.maximum(cold, 0) ** 0.8 + deep, 0, 1)
        lvl = np.where(np.isnan(t), 0, lvl)
        return np.round(lvl * 15).astype(np.uint8), valid

    async def poll(self):
        if time.time() - self.checked < 600:
            return
        self.checked = time.time()
        try:
            key = await self.newest()
            if not key or key == self.key:
                return
            r = await self.http.get(f"{GMGSI}/{key}", headers=UA, timeout=120)
            r.raise_for_status()
            self.level, self.valid = await asyncio.to_thread(self.reduce, r.content)
            self.key = key
            DIR.mkdir(parents=True, exist_ok=True)
            np.savez_compressed(self.npz, level=self.level, valid=self.valid, key=key)
            log.info("cloud mosaic %s (%.0f min old)", key.rsplit("/", 1)[-1][:48], (time.time() - self.valid) / 60)
        except Exception as exc:
            log.info("cloud mosaic failed: %s", exc)

    def patch(self, lat_c: float, lon_c: float, pid: int) -> list[str]:
        """Messages for a PATCH x PATCH window centred on a point, eight rows a message."""
        if self.level is None or time.time() - self.valid > 4 * 3600:
            return []
        dlat = CELL
        dlon = CELL / max(0.35, math.cos(math.radians(lat_c)))
        lat0 = lat_c + dlat * (PATCH - 1) / 2
        lon0 = lon_c - dlon * (PATCH - 1) / 2
        lats = lat0 - dlat * np.arange(PATCH)
        lons = lon0 + dlon * np.arange(PATCH)
        gy = (72 - lats) / self.STEP - 0.5
        gx = ((lons + 180) % 360) / self.STEP - 0.5
        y0 = np.clip(np.floor(gy).astype(int), 0, self.level.shape[0] - 2)
        fy = np.clip(gy - y0, 0, 1)[:, None]
        x0 = np.floor(gx).astype(int)
        fx = (gx - x0)[None, :]
        n = self.level.shape[1]
        lv = self.level.astype(np.float32)
        a = lv[np.ix_(y0, x0 % n)] * (1 - fx) + lv[np.ix_(y0, (x0 + 1) % n)] * fx
        b = lv[np.ix_(y0 + 1, x0 % n)] * (1 - fx) + lv[np.ix_(y0 + 1, (x0 + 1) % n)] * fx
        cells = np.clip(np.round(a * (1 - fy) + b * fy), 0, 15).astype(np.uint8)
        cells[(lats > 72) | (lats < -72), :] = 0
        head = (f"cld\t{pid}\t{lat0:.3f}\t{lon0:.3f}\t{dlat:.4f}\t{dlon:.4f}\t{PATCH}\t{PATCH}"
                f"\t{(time.time() - self.valid) / 60:.0f}")
        rows = [f"c\t{pid}\t{i}\t" + bytes(cells[i] + 48).decode("ascii") for i in range(PATCH)]
        return ["\n".join(([head] if i == 0 else []) + rows[i:i + 8]) for i in range(0, PATCH, 8)]


# ---- lightning: GOES-19 GLM, only over the Americas ------------------------------------------------------
class Flashes:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.seen: set[str] = set()
        self.at = 0.0

    @staticmethod
    def in_view(lat: float, lon: float) -> bool:
        return abs(lat) < 56 and -135 < lon < -15

    async def poll(self, lat: float, lon: float) -> list[tuple[float, float, float]]:
        from .lightning import BUCKET, PREFIX, parse, start_of
        if time.time() - self.at < GLM_EVERY or not self.in_view(lat, lon):
            return []
        self.at = time.time()
        now = datetime.now(timezone.utc)
        keys = []
        try:
            for h in {(now - timedelta(seconds=90)).replace(minute=0, second=0, microsecond=0),
                      now.replace(minute=0, second=0, microsecond=0)}:
                r = await self.http.get(f"{BUCKET}/", params={
                    "list-type": "2", "prefix": f"{PREFIX}/{h:%Y}/{h.timetuple().tm_yday:03d}/{h:%H}/"},
                    headers=UA, timeout=20)
                r.raise_for_status()
                keys += re.findall(r"<Key>([^<]+\.nc)</Key>", r.text)
        except Exception as exc:
            log.info("GLM listing failed: %s", exc)
            return []
        new = sorted(k for k in keys if k not in self.seen and start_of(k) >= time.time() - 120)[-3:]
        out = []
        for k in new:
            self.seen.add(k)
            try:
                r = await self.http.get(f"{BUCKET}/{k}", headers=UA, timeout=60)
                r.raise_for_status()
                out += await asyncio.to_thread(parse, r.content)
            except Exception as exc:
                log.debug("GLM %s failed: %s", k, exc)
        self.seen = {k for k in self.seen if start_of(k) >= time.time() - 900}
        if not out:
            return []
        arr = np.array(out)
        near = haversine(lat, lon, arr[:, 1], arr[:, 2]) < 2600
        return [tuple(r) for r in arr[near]]


# ---- the feed -------------------------------------------------------------------------------------
class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.sky = Sky()
        self.names = Names()
        self.clouds = Clouds(http)
        self.flashes = Flashes(http)
        self.tle_at = self.kp_at = self.pass_at = 0.0
        self.kp: float | None = None
        self.next_pass: dict | None = None
        self.patch_id = 0

    async def tle(self):
        """The ISS elements from the cache iss.py keeps; fetch only that one when it is stale."""
        if time.time() - self.tle_at < 3600 and self.sky.iss:
            return
        self.tle_at = time.time()
        path = LOGS / "iss_tle_iss.txt"
        age = time.time() - path.stat().st_mtime if path.exists() else 1e9
        if age > TLE_EVERY:
            try:
                r = await self.http.get(TLE_SOURCES["iss"], headers=UA, timeout=30)
                r.raise_for_status()
                if parse_tle(r.text):
                    LOGS.mkdir(exist_ok=True)
                    path.write_text(r.text, encoding="utf-8")
                elif path.exists():
                    path.touch()
            except Exception as exc:
                log.info("TLE failed: %s", exc)
        try:
            self.sky.load({"iss": parse_tle(path.read_text(encoding="utf-8"))})
        except OSError:
            pass

    async def poll_kp(self):
        if time.time() - self.kp_at < KP_EVERY:
            return
        self.kp_at = time.time()
        try:
            r = await self.http.get(KP_URL, headers=UA, timeout=20)
            r.raise_for_status()
            rows = r.json()
            last = rows[-1]
            self.kp = float(last["Kp"] if isinstance(last, dict) else last[1])
        except Exception as exc:
            log.info("Kp failed: %s", exc)

    def positions(self, us):
        t = self.sky.T(us)
        geo = self.sky.iss.at(t)
        lat, lon = self.sky.wgs84.latlon_of(geo)
        hgt = self.sky.wgs84.height_of(geo).km
        r = geo.position.km
        s = sun_unit(t)
        rs = np.sum(r * s, axis=0)
        lit = (rs > 0) | (np.linalg.norm(r - rs * s, axis=0) > R_EARTH)
        return lat.degrees, lon.degrees, hgt, lit, geo

    def _passes(self, now: float):
        ps = self.sky.passes(self.sky.iss, now - 600, now + 10 * 86400, step=10)
        upcoming = [p for p in ps if p["set"] > now]
        nxt = next((dict(p, kind="V") for p in upcoming if p["visible"] and p["end"] > now), None)
        if nxt is None:
            nxt = next((dict(p, kind="N") for p in upcoming if p["max_el_all"] >= 10), None)
        self.next_pass = nxt

    async def refresh(self):
        await self.tle()
        await self.poll_kp()
        await self.clouds.poll()
        now = time.time()
        if self.sky.iss and (now - self.pass_at > PASS_EVERY or (self.next_pass and now > self.next_pass["set"])):
            self.pass_at = now
            await asyncio.to_thread(self._passes, now)

    def core(self) -> tuple[str, tuple[float, float]]:
        now = time.time()
        lines = [f"now\t{now:.1f}"]
        if not self.sky.iss:
            return "\n".join(lines + ["src\tNO DATA\t"]), (0.0, 0.0)
        age = self.sky.tle_age_h()
        lines.append(f"src\t{'LIVE' if age < 72 else 'OLD TLE'}\t{age:.0f}")
        us = np.arange(now - 60, now + 661, 15)
        lat, lon, hgt, lit, geo = self.positions(us)
        lines.append(f"trk\t{us[0]:.1f}\t15\t" + " ".join(f"{a:.3f},{o:.3f},{h:.0f}" for a, o, h in zip(lat, lon, hgt)))
        i0 = 4
        lines.append(f"spd\t{float(np.linalg.norm(geo.velocity.km_per_s[:, i0])) * 3600:.0f}")
        # orbital sunrise / sunset
        us2 = np.arange(now, now + 100 * 60, 10)
        la2, lo2, _, lit2, _ = self.positions(us2)
        flip = np.nonzero(lit2 != lit2[0])[0]
        dec, slon = subsolar(self.sky.T(now))
        ev = f"{'R' if not lit2[0] else 'S'}\t{us2[flip[0]]:.0f}" if len(flip) else "\t"
        lines.append(f"sun\t{dec:.2f}\t{slon:.2f}\t{ev}\t{int(lit2[0])}")
        lines.append(f"lbl\t{self.names.below(float(la2[0]), float(lo2[0]))}")
        nxt = self.names.coming([(float(t), float(a), float(o)) for t, a, o in zip(us2[:270:2], la2[:270:2], lo2[:270:2])])
        lines.append(f"nxt\t{nxt[0][:28]}\t{nxt[1]:.0f}" if nxt else "nxt\t\t")
        p = self.next_pass
        if p:
            lines.append(f"pass\t{p['kind']}\t{p['start']:.0f}\t{p['max_el']:.0f}\t{p['start_dir']}\t{p['end_dir']}"
                         f"\t{pass_when(p['start'])}")
        else:
            lines.append("pass\t\t\t\t\t\t")
        lines.append(f"kp\t{self.kp:.2f}" if self.kp is not None else "kp\t")
        lines.append(f"home\t{LAT:.2f}\t{LON:.2f}\tPORTLAND")
        return "\n".join(lines), (float(lat[i0 + 4]), float(lon[i0 + 4]))       # where it will be in a minute

    def orbit(self) -> str:
        now = time.time()
        us = np.arange(now - 48 * 60, now + 96 * 60 + 1, 90)
        lat, lon, _, lit, _ = self.positions(us)
        return f"orb\t{us[0]:.0f}\t90\t" + " ".join(f"{a:.1f},{o:.1f},{int(l)}" for a, o, l in zip(lat, lon, lit))

    def cloud_msgs(self, ahead: tuple[float, float]) -> list[str]:
        self.patch_id = self.patch_id % 99 + 1
        return self.clouds.patch(ahead[0], ahead[1], self.patch_id)

    async def flash_msg(self) -> str | None:
        if not self.sky.iss:
            return None
        lat, lon, *_ = self.positions(np.array([time.time()]))
        fl = await self.flashes.poll(float(lat[0]), float(lon[0]))
        if not fl:
            return None
        fl = sorted(fl)[-60:]
        t0 = fl[0][0]
        return "fl\t" + " ".join(f"{t - t0:.1f},{la:.2f},{lo:.2f}" for t, la, lo in fl)


# ---- the baked map ---------------------------------------------------------------------------------
def make_map():
    """Writes firmware/cupola_map.h: land mask, relief colours, cities and feature names (Natural Earth)."""
    import io
    import zipfile

    from PIL import Image, ImageDraw, ImageEnhance
    Image.MAX_IMAGE_PIXELS = None
    DIR.mkdir(parents=True, exist_ok=True)
    tif = DIR / "NE2_50M_SR_W" / "NE2_50M_SR_W.tif"
    if not tif.exists():
        with httpx.Client(headers=UA, timeout=600, follow_redirects=True) as h:
            zipfile.ZipFile(io.BytesIO(h.get(NE_RASTER).content)).extractall(DIR)
    MW, MH, CW, CH = 3600, 1800, 1440, 720

    # land mask at 0.05 degrees, minus the big lakes
    big = Image.new("L", (MW * 2, MH * 2), 0)
    d = ImageDraw.Draw(big)

    def xy(ring, w):
        return [((lo + 180) / 360 * w, (90 - la) / 180 * w / 2) for lo, la in ring]

    for _, poly in polygons(geojson("ne_50m_land")):
        d.polygon(xy(poly[0], MW * 2), fill=255)
        for hole in poly[1:]:
            d.polygon(xy(hole, MW * 2), fill=0)
    for f, poly in polygons(geojson("ne_50m_lakes")):
        if (prop(f, "scalerank") or 9) <= 1 and "Eyre" not in (prop(f, "name") or ""):
            d.polygon(xy(poly[0], MW * 2), fill=0)
    mask = np.asarray(big.resize((MW, MH), Image.BOX)) >= 128
    frac = np.asarray(big.resize((CW, CH), Image.BOX)).astype(np.float32) / 255.0
    land_c = frac > 0.04

    # colours: Natural Earth II averaged over the land part of each quarter-degree cell
    src = Image.open(tif).convert("RGB")
    m_full = big.resize(src.size, Image.BILINEAR)
    rgb = np.asarray(src, dtype=np.float32)
    mf = np.asarray(m_full, dtype=np.float32)[:, :, None] / 255.0 + 1e-3
    num = np.stack([np.asarray(Image.fromarray(rgb[:, :, k] * mf[:, :, 0]).resize((CW, CH), Image.BOX)) for k in range(3)], -1)
    den = np.asarray(Image.fromarray(mf[:, :, 0]).resize((CW, CH), Image.BOX))[:, :, None]
    col = np.clip(num / den, 0, 255).astype(np.uint8)
    del rgb, mf
    img = Image.fromarray(col)
    img = ImageEnhance.Color(img).enhance(1.55)          # the paper-map pastels, pushed toward what the eye sees
    img = ImageEnhance.Contrast(img).enhance(1.25)
    col = np.asarray(img).astype(np.float32)
    lum = col.mean(axis=2, keepdims=True)
    snow = np.clip((lum - 205) / 30, 0, 1)                # keep ice white
    dark = 255.0 * (col / 255.0) ** 1.5                  # forests go dark, deserts stay tan
    col = np.clip(dark * (1 - snow) + (col + 20) * snow, 0, 255).astype(np.uint8)
    land_px = col[land_c]
    q = Image.fromarray(land_px.reshape(1, -1, 3)).quantize(240, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    pal = np.array(q.getpalette()[:240 * 3], dtype=np.uint8).reshape(-1, 3)
    idx = np.zeros((CH, CW), dtype=np.uint8)
    idx[land_c] = np.asarray(q).reshape(-1) + 16
    # water cells: 15 at the coast fading to 0 offshore (a stand-in for the shelf, not real depth)
    dist = np.where(land_c, 0, 99).astype(np.int32)
    for k in range(1, 9):
        near = np.zeros_like(land_c)
        cur = dist < k
        for dy, dx in ((0, 1), (0, -1), (1, 0), (-1, 0)):
            near |= np.roll(cur, (dy, dx), axis=(0, 1))
        dist[(dist == 99) & near] = k
    idx[~land_c] = np.clip(17 - dist[~land_c] * 2, 0, 15).astype(np.uint8)

    def packbits(a: bytes) -> bytes:
        out, i, n = bytearray(), 0, len(a)
        while i < n:
            j = i
            while j + 1 < n and a[j + 1] == a[i] and j - i < 127:
                j += 1
            if j > i:
                out += bytes([257 - (j - i + 1), a[i]])
                i = j + 1
                continue
            j = i
            while j + 1 < n and j - i < 127 and not (j + 2 < n and a[j + 1] == a[j + 2]):
                j += 1
            if j + 1 >= n:
                j = n - 1
            out += bytes([j - i]) + a[i:j + 1]
            i = j + 1
        return bytes(out)

    def runs(bits: np.ndarray) -> bytes:
        flat = bits.reshape(-1).astype(np.int8)
        edges = np.nonzero(np.diff(flat))[0] + 1
        lens = np.diff(np.concatenate([[0], edges, [flat.size]]))
        out = bytearray()
        if flat[0]:
            out.append(0)                                # runs start with water
        for v in lens:
            v = int(v)
            while v >= 128:
                out.append((v & 127) | 128)
                v >>= 7
            out.append(v)
        return bytes(out)

    def b64(name: str, data: bytes) -> list[str]:
        s = base64.b64encode(data).decode("ascii")
        return [f"static const uint32_t {name}_LEN = {len(data)};", f"static const char {name}[] ="] + \
               [f'  "{s[i:i + 116]}"' for i in range(0, len(s), 116)] + ["  ;"]

    # cities
    places = geojson("ne_10m_populated_places_simple")["features"]
    cities = []
    for f in places:
        p = f["properties"]
        pop = p.get("pop_max") or 0
        if pop < 100_000:
            continue
        cls = 0 if pop < 250_000 else 1 if pop < 1_000_000 else 2 if pop < 3_000_000 else 3 if pop < 8_000_000 else 4
        named = pop >= 1_500_000 or (pop >= 400_000 and (p.get("adm0cap") or p.get("worldcity")))
        cities.append((p["latitude"], p["longitude"], cls, up(p.get("nameascii") or p["name"], 16) if named else "", pop))
    cities.sort(key=lambda c: -c[0])
    blob = bytearray(b"\0")

    def name_off(s: str) -> int:
        if not s:
            return 0
        o = len(blob)
        blob.extend(s.encode("ascii") + b"\0")
        return o

    city_rows = [f"  {{{round(la * 100)},{round(lo * 100)},{cls},{min(255, int(pop / 100_000))},{name_off(nm)}}},"
                 for la, lo, cls, nm, pop in cities]
    band = [0] * 182
    for b in range(182):
        band[b] = sum(1 for c in cities if 90 - c[0] < b)
    # features: regions and seas by a point inside them, capes and islands
    feats = []
    skip = {"Continent", "Isthmus", "Geoarea", "Coast"}
    seen = set()
    for layer, kind, key, maxrank in (("ne_50m_geography_regions_polys", 0, "NAME", 3),
                                      ("ne_50m_geography_marine_polys", 1, "name", 3)):
        best = {}
        for f, poly in polygons(geojson(layer)):
            if prop(f, "FEATURECLA") in skip or (prop(f, "SCALERANK") or 0) > maxrank or prop(f, "featurecla") == "ocean":
                continue
            ring = np.array(poly[0])
            area = float(np.ptp(ring[:, 0]) * np.ptp(ring[:, 1]))
            nm = up(prop(f, key), 20)
            if nm and area > best.get(nm, (0,))[0]:
                best[nm] = (area, float(ring[:, 1].mean()), float(ring[:, 0].mean()), prop(f, "SCALERANK") or 0)
        for nm, (area, la, lo, rank) in best.items():
            if nm not in seen and area > 4:
                seen.add(nm)
                feats.append((la, lo, kind, rank, nm))
    for f in geojson("ne_10m_geography_regions_points")["features"]:
        p = f["properties"]
        if (p.get("scalerank") or 9) <= 3 and p.get("featurecla") in ("cape", "island", "island group"):
            lo, la = f["geometry"]["coordinates"][:2]
            nm = up(p.get("name"), 20)
            if nm and nm not in seen:
                seen.add(nm)
                feats.append((la, lo, 2, p.get("scalerank") or 0, nm))
    feat_rows = [f"  {{{round(la * 100)},{round(lo * 100)},{kind},{rank},{name_off(nm)}}}," for la, lo, kind, rank, nm in feats]

    out = ["// Baked by: python -m sensecap.cupola --make-map. Natural Earth (public domain): 1:50m land minus big lakes,",
           "// Natural Earth II shaded-relief colours, populated places, geographic regions and marine areas.",
           f"// CUP_MASK: {MW}x{MH} land bits as run lengths (LEB128, water first). CUP_COL: {CW}x{CH} palette indices,",
           "// PackBits; 0..15 are water (15 at the coast), 16..255 land colours from CUP_PAL. Both base64.",
           f"static const int CUP_MW = {MW}, CUP_MH = {MH}, CUP_CW = {CW}, CUP_CH = {CH};",
           "static const uint8_t CUP_PAL[240 * 3] = {"]
    flat = [str(int(v)) for v in pal.reshape(-1)]
    flat += ["0"] * (720 - len(flat))
    out += ["  " + ",".join(flat[i:i + 30]) + "," for i in range(0, 720, 30)] + ["};"]
    out += b64("CUP_MASK", runs(mask))
    out += b64("CUP_COL", packbits(idx.tobytes()))
    out += ["struct CupPlace { int16_t lat, lon; uint8_t cls, pop; uint16_t name; };   // 1/100 degree; pop in 100,000s",
            f"static const int CUP_NCITY = {len(cities)};", "static const CupPlace CUP_CITY[] = {"] + city_rows + ["};"]
    out += ["// first city at or south of each whole degree, counting down from 90 N",
            "static const uint16_t CUP_BAND[182] = {" + ",".join(map(str, band)) + "};"]
    out += ["// kind 0 land region, 1 sea, 2 cape or island; pop holds the Natural Earth scale rank",
            f"static const int CUP_NFEAT = {len(feats)};", "static const CupPlace CUP_FEAT[] = {"] + feat_rows + ["};"]
    s = blob.decode("ascii")
    out += ["static const char CUP_NAMES[] ="]
    out += ['  "' + s[i:i + 100].replace("\0", "\\0") + '"' for i in range(0, len(s), 100)] + ["  ;"]
    (FIRMWARE / "cupola_map.h").write_text("\n".join(out) + "\n", encoding="ascii", newline="\n")
    print(f"cupola_map.h: mask {len(runs(mask))} B, colours {len(packbits(idx.tobytes()))} B, {len(cities)} cities, "
          f"{len(feats)} features, names {len(blob)} B")
    Image.fromarray(np.concatenate([np.zeros((16, 3), np.uint8), pal])[idx]).save(DIR / "map_preview.png")


# ---- main loop -------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_cupola", "sensecap-cupola")
    if screen:
        await screen.start()

    async def out(msgs: list[str]) -> bool:
        if screen:
            ok = True
            for m in msgs:
                ok = await screen.send(m) and ok
            return ok
        for m in msgs:
            print(m if len(m) < 2500 else m[:2500] + " ...")
            print("====")
        return True

    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        core_at = cloud_at = orb_at = 0.0
        while True:
            await feed.refresh()
            now = time.time()
            if now - core_at >= CORE_EVERY:
                msg, ahead = feed.core()
                if await out([msg]):
                    core_at = now
                    if now - orb_at >= ORB_EVERY and feed.sky.iss and await out([feed.orbit()]):
                        orb_at = now
                    if now - cloud_at >= CLOUD_EVERY and feed.sky.iss:
                        msgs = feed.cloud_msgs(ahead)
                        if not args.print:
                            await out(msgs)
                        elif msgs:
                            print(msgs[0][:400] + " ...\n==== (%d cloud messages)" % len(msgs))
                        cloud_at = now
                    if screen:
                        log.info("sent: %s", msg.split("lbl\t", 1)[-1].split("\n", 1)[0])
            fl = await feed.flash_msg()
            if fl:
                await out([fl])
            if args.print and args.once:
                return
            await asyncio.sleep(2)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-cupola.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="write firmware/cupola_map.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("cupola", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
