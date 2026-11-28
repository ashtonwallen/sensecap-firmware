"""Feeds the Buoys firmware (buoys.yaml): live readings from the Gulf of Maine buoys and light stations.

Sources (all free, no key):
  NDBC realtime2   https://www.ndbc.noaa.gov/data/realtime2/<id>.txt  (wind, waves, pressure, temps, vis)
                   and <id>.spec where the buoy has it (swell and wind sea separately), every 10 min.
  Open-Meteo       cloud cover, weather code, visibility and precipitation at each station, every 15 min.
  Sun and moon     computed here for Portland.
The NERACOOS buoys report wave height and period but no direction: the direction is borrowed from the
nearest buoy that has one. Light stations and the harbour have no wave sensor: the open-sea stations
take waves from the nearest buoy, the harbour gets fetch-limited chop from its own wind.

Lines sent to the `set_buoys` action (tab-separated, metric, empty field = missing):
  sky  sun_el sun_az moon_el moon_az moon_phase(0 new .5 full) unix_time
  st   id name kind(B buoy, L light, H harbour) lat lon age_min wvht dpd mwd swh swp swd wwh wwp wwd
       wspd gst wdir atmp wtmp pres ptdy vis_nmi cloud_pct wcode precip_mm wave_from
Order: the station list below (44007 Portland first).

Run: uv run python -m sensecap.buoys [--host sensecap-buoys.local] [--print] [--once]
     uv run python -m sensecap.buoys --make-map   (prints the Gulf of Maine coastline arrays for buoys.h)
"""
import argparse
import asyncio
import json
import logging
import math
import time
from datetime import datetime, timezone

import httpx

from . import LOGS
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.buoys")

UA = {"User-Agent": "sensecap-buoys/0.1"}
NDBC = "https://www.ndbc.noaa.gov/data/realtime2"
METEO = "https://api.open-meteo.com/v1/forecast"
CACHE = LOGS / "buoys_cache.json"
NDBC_EVERY, METEO_EVERY, SEND_EVERY = 600.0, 900.0, 60.0
HOME_LAT, HOME_LON = 43.66, -70.26

# id, name, kind, lat, lon
STATIONS = [
    ("44007", "PORTLAND", "B", 43.525, -70.140),
    ("CASM1", "PORTLAND HARBOR", "H", 43.656, -70.246),
    ("44030", "WESTERN MAINE SHELF", "B", 43.179, -70.426),
    ("44032", "CENTRAL MAINE SHELF", "B", 43.715, -69.355),
    ("44033", "PENOBSCOT BAY", "B", 44.055, -68.996),
    ("MISM1", "MATINICUS ROCK", "L", 43.784, -68.855),
    ("MDRM1", "MOUNT DESERT ROCK", "L", 43.969, -68.128),
    ("44034", "EASTERN MAINE SHELF", "B", 44.103, -68.112),
    ("44027", "JONESPORT", "B", 44.284, -67.301),
    ("44037", "JORDAN BASIN", "B", 43.497, -67.876),
    ("IOSN3", "ISLES OF SHOALS", "L", 42.967, -70.623),
    ("44098", "JEFFREYS LEDGE", "B", 42.800, -70.169),
    ("44029", "MASSACHUSETTS BAY", "B", 42.523, -70.566),
    ("44013", "BOSTON", "B", 42.346, -70.651),
]
SPEC = {"44007", "44098", "44013", "44027"}       # buoys with a .spec file (swell / wind sea split)
COMPASS = {d: i * 22.5 for i, d in enumerate(
    "N NNE NE ENE E ESE SE SSE S SSW SW WSW W WNW NW NNW".split())}
FIELDS = ["wvht", "dpd", "mwd", "swh", "swp", "swd", "wwh", "wwp", "wwd", "wspd", "gst", "wdir",
          "atmp", "wtmp", "pres", "ptdy", "vis", "cloud", "wcode", "precip"]


def num(s):
    try:
        v = float(s)
    except (TypeError, ValueError):
        return None
    return None if math.isnan(v) else v


def km(a_lat, a_lon, b_lat, b_lon) -> float:
    return math.hypot((a_lat - b_lat) * 111.3, (a_lon - b_lon) * 111.3 * math.cos(math.radians(a_lat)))


# ---- NDBC -------------------------------------------------------------------------------------
def parse_rows(text: str) -> tuple[list[str], list[dict]]:
    lines = [ln for ln in text.splitlines() if ln.strip()]
    if not lines or not lines[0].startswith("#"):
        return [], []
    head = lines[0].lstrip("#").split()
    rows = []
    for ln in lines[2:]:
        parts = ln.split()
        if len(parts) < len(head):
            continue
        row = dict(zip(head, parts))
        try:
            row["_t"] = datetime(int(row["YY"]), int(row["MM"]), int(row["DD"]), int(row["hh"]), int(row["mm"]),
                                 tzinfo=timezone.utc).timestamp()
        except (KeyError, ValueError):
            continue
        rows.append(row)
    return head, rows


def latest(rows: list[dict], col: str, max_age_s: float, now: float):
    """Newest value of a column that isn't MM, within max_age_s."""
    for r in rows:
        if now - r["_t"] > max_age_s:
            break
        v = r.get(col)
        if v is None or v == "MM":
            continue
        if col in ("SwD", "WWD"):
            return COMPASS.get(v)
        if col == "STEEPNESS":
            return v
        return num(v)
    return None


def read_station(txt: str, spec: str | None, now: float) -> dict:
    _, rows = parse_rows(txt)
    out: dict = {k: None for k in FIELDS}
    if not rows:
        out["age"] = None
        return out
    h3, h6 = 3 * 3600, 6 * 3600
    out["wspd"] = latest(rows, "WSPD", h3, now)
    out["gst"] = latest(rows, "GST", h3, now)
    out["wdir"] = latest(rows, "WDIR", h3, now)
    out["wvht"] = latest(rows, "WVHT", h3, now)
    out["dpd"] = latest(rows, "DPD", h3, now)
    out["mwd"] = latest(rows, "MWD", h3, now)
    out["atmp"] = latest(rows, "ATMP", h6, now)
    out["wtmp"] = latest(rows, "WTMP", h6, now)
    out["pres"] = latest(rows, "PRES", h3, now)
    out["ptdy"] = latest(rows, "PTDY", h3, now)
    out["vis"] = latest(rows, "VIS", h3, now)
    if out["ptdy"] is None and out["pres"] is not None:
        # three-hour tendency from the file itself
        newest = next((r for r in rows if r.get("PRES") not in (None, "MM")), None)
        if newest:
            old = next((r for r in rows if newest["_t"] - r["_t"] >= 3 * 3600 - 600 and r.get("PRES") != "MM"), None)
            if old and newest["_t"] - old["_t"] <= 4 * 3600:
                out["ptdy"] = round(float(newest["PRES"]) - float(old["PRES"]), 1)
    if spec:
        _, srows = parse_rows(spec)
        for k, col in (("swh", "SwH"), ("swp", "SwP"), ("swd", "SwD"), ("wwh", "WWH"), ("wwp", "WWP"),
                       ("wwd", "WWD")):
            out[k] = latest(srows, col, h3, now)
    newest = next((r for r in rows if any(r.get(c, "MM") != "MM" for c in ("WSPD", "WVHT", "PRES", "WTMP"))), None)
    out["age"] = (now - newest["_t"]) / 60 if newest else None
    return out


# ---- sun and moon ---------------------------------------------------------------------------------
def sun_pos(t: float, lat: float, lon: float) -> tuple[float, float]:
    """Sun elevation and azimuth in degrees (NOAA low-precision formulas)."""
    d = t / 86400.0 + 2440587.5 - 2451545.0
    g = math.radians((357.529 + 0.98560028 * d) % 360)
    q = (280.459 + 0.98564736 * d) % 360
    L = math.radians((q + 1.915 * math.sin(g) + 0.020 * math.sin(2 * g)) % 360)
    e = math.radians(23.439 - 0.00000036 * d)
    ra = math.atan2(math.cos(e) * math.sin(L), math.cos(L))
    dec = math.asin(math.sin(e) * math.sin(L))
    return _altaz(t, ra, dec, lat, lon)


def _altaz(t, ra, dec, lat, lon):
    d = t / 86400.0 + 2440587.5 - 2451545.0
    gmst = math.radians((280.46061837 + 360.98564736629 * d) % 360)
    ha = gmst + math.radians(lon) - ra
    la = math.radians(lat)
    el = math.asin(math.sin(la) * math.sin(dec) + math.cos(la) * math.cos(dec) * math.cos(ha))
    az = math.atan2(-math.sin(ha) * math.cos(dec), math.cos(la) * math.sin(dec) - math.sin(la) * math.cos(dec) * math.cos(ha))
    return math.degrees(el), math.degrees(az) % 360


def moon_pos(t: float, lat: float, lon: float) -> tuple[float, float, float]:
    """Moon elevation, azimuth (degrees) and phase (0 new, 0.5 full); good to about a degree."""
    d = t / 86400.0 + 2440587.5 - 2451545.0
    L = math.radians((218.316 + 13.176396 * d) % 360)
    M = math.radians((134.963 + 13.064993 * d) % 360)
    F = math.radians((93.272 + 13.229350 * d) % 360)
    lam = L + math.radians(6.289) * math.sin(M)
    beta = math.radians(5.128) * math.sin(F)
    e = math.radians(23.439)
    ra = math.atan2(math.sin(lam) * math.cos(e) - math.tan(beta) * math.sin(e), math.cos(lam))
    dec = math.asin(math.sin(beta) * math.cos(e) + math.cos(beta) * math.sin(e) * math.sin(lam))
    el, az = _altaz(t, ra, dec, lat, lon)
    el -= 0.95 * math.cos(math.radians(el))     # parallax, roughly
    phase = ((t - 947182440) / 86400.0 / 29.530588853) % 1.0   # from the new moon of 2000-01-06 18:14 UTC
    return el, az, phase


# ---- fetching -------------------------------------------------------------------------------------
class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.ndbc: dict[str, dict] = {}
        self.meteo: dict[str, dict] = {}
        self.ndbc_at = self.meteo_at = 0.0
        try:
            c = json.loads(CACHE.read_text(encoding="utf-8"))
            self.ndbc, self.meteo = c.get("ndbc", {}), c.get("meteo", {})
            # cached readings get older while we were away; refetch now
        except (OSError, ValueError):
            pass

    async def _get(self, url: str) -> str | None:
        try:
            r = await self.http.get(url, headers=UA, timeout=20)
            if r.status_code == 200:
                return r.text
        except Exception as exc:
            log.debug("%s failed: %s", url, exc)
        return None

    async def poll(self, force=False):
        now = time.time()
        changed = False
        if force or now - self.ndbc_at >= NDBC_EVERY:
            self.ndbc_at = now
            sem = asyncio.Semaphore(4)

            async def one(sid):
                async with sem:
                    txt = await self._get(f"{NDBC}/{sid}.txt")
                    spec = await self._get(f"{NDBC}/{sid}.spec") if sid in SPEC else None
                    return sid, txt, spec

            got = await asyncio.gather(*(one(s[0]) for s in STATIONS))
            ok = 0
            for sid, txt, spec in got:
                if txt:
                    rec = read_station(txt, spec, now)
                    rec["t"] = now
                    self.ndbc[sid] = rec
                    ok += 1
            log.info("NDBC: %d of %d stations", ok, len(STATIONS))
            changed = True
        if force or now - self.meteo_at >= METEO_EVERY:
            self.meteo_at = now
            params = {
                "latitude": ",".join(str(s[3]) for s in STATIONS),
                "longitude": ",".join(str(s[4]) for s in STATIONS),
                "current": "cloud_cover,weather_code,visibility,precipitation",
                "timezone": "UTC",
            }
            try:
                r = await self.http.get(METEO, params=params, headers=UA, timeout=20)
                r.raise_for_status()
                j = r.json()
                j = j if isinstance(j, list) else [j]
                for s, loc in zip(STATIONS, j):
                    c = loc.get("current") or {}
                    self.meteo[s[0]] = {"cloud": c.get("cloud_cover"), "wcode": c.get("weather_code"),
                                        "vis_m": c.get("visibility"), "precip": c.get("precipitation")}
                changed = True
            except Exception as exc:
                log.warning("Open-Meteo failed: %s", exc)
        if changed:
            try:
                LOGS.mkdir(exist_ok=True)
                CACHE.write_text(json.dumps({"ndbc": self.ndbc, "meteo": self.meteo}), encoding="utf-8")
            except OSError:
                pass


def fetch_chop(wspd: float | None) -> tuple[float, float]:
    """Fetch-limited harbour chop (about 3 km of fetch): height m, period s."""
    u = wspd or 0.0
    return round(min(1.2, 0.0016 * u * u + 0.02 * u), 2), round(max(1.2, min(3.5, 0.9 + 0.13 * u)), 1)


def build(feed: Feed) -> tuple[str, list[dict]]:
    now = time.time()
    recs = []
    for sid, name, kind, lat, lon in STATIONS:
        d = dict(feed.ndbc.get(sid) or {k: None for k in FIELDS})
        if d.get("t"):
            # age of the reading now, not when it was fetched
            if d.get("age") is not None:
                d["age"] = d["age"] + (now - d["t"]) / 60
        m = feed.meteo.get(sid) or {}
        d["cloud"], d["wcode"], d["precip"] = m.get("cloud"), m.get("wcode"), m.get("precip")
        if d.get("vis") is None and m.get("vis_m") is not None:
            d["vis"] = round(m["vis_m"] / 1852, 2)
        d.update(id=sid, name=name, kind=kind, lat=lat, lon=lon, wave_from="")
        recs.append(d)

    # waves where the station has none
    with_dir = [r for r in recs if r["kind"] == "B" and (r.get("mwd") is not None or r.get("swd") is not None)]
    with_wave = [r for r in recs if r["kind"] == "B" and r.get("wvht") is not None]
    for r in recs:
        if r["kind"] == "H":
            h, p = fetch_chop(r.get("wspd"))
            r.update(wvht=h, dpd=p, mwd=r.get("wdir"), swh=0.0, swp=None, swd=None, wwh=h, wwp=p, wwd=r.get("wdir"))
            continue
        if r.get("wvht") is None and with_wave:
            src = min(with_wave, key=lambda b: km(r["lat"], r["lon"], b["lat"], b["lon"]))
            for k in ("wvht", "dpd", "mwd", "swh", "swp", "swd", "wwh", "wwp", "wwd"):
                r[k] = src.get(k)
            r["wave_from"] = src["id"]
        if r.get("mwd") is None and with_dir:
            src = min(with_dir, key=lambda b: km(r["lat"], r["lon"], b["lat"], b["lon"]))
            r["mwd"] = src.get("mwd") if src.get("mwd") is not None else src.get("swd")
            if r.get("swd") is None and src.get("swd") is not None and r.get("swh") is None:
                r["swd"], r["wwd"] = src.get("swd"), src.get("wwd")

    sel, saz = sun_pos(now, HOME_LAT, HOME_LON)
    mel, maz, ph = moon_pos(now, HOME_LAT, HOME_LON)
    lines = [f"sky\t{sel:.2f}\t{saz:.1f}\t{mel:.2f}\t{maz:.1f}\t{ph:.3f}\t{int(now)}"]

    def f(v, nd=1):
        if v is None:
            return ""
        if isinstance(v, str):
            return v
        return f"{v:.{nd}f}"

    for r in recs:
        vals = [r["id"], r["name"], r["kind"], f(r["lat"], 3), f(r["lon"], 3), f(r.get("age"), 0),
                f(r.get("wvht"), 2), f(r.get("dpd"), 1), f(r.get("mwd"), 0), f(r.get("swh"), 2), f(r.get("swp"), 1),
                f(r.get("swd"), 0), f(r.get("wwh"), 2), f(r.get("wwp"), 1), f(r.get("wwd"), 0), f(r.get("wspd"), 1),
                f(r.get("gst"), 1), f(r.get("wdir"), 0), f(r.get("atmp"), 1), f(r.get("wtmp"), 1), f(r.get("pres"), 1),
                f(r.get("ptdy"), 1), f(r.get("vis"), 2), f(r.get("cloud"), 0), f(r.get("wcode"), 0),
                f(r.get("precip"), 1), r["wave_from"]]
        lines.append("st\t" + "\t".join(vals))
    return "\n".join(lines), recs


# ---- the coastline for buoys.h ------------------------------------------------------------------
# Map view: 240x240 px, equirectangular around the Gulf of Maine. Kept in step with buoys.h.
MAP_LAT0, MAP_LON0, MAP_DEG_PER_PX = 43.35, -68.85, 0.0165   # centre and latitude degrees per pixel


def map_xy(lat: float, lon: float) -> tuple[float, float]:
    k = math.cos(math.radians(MAP_LAT0))
    return 120 + (lon - MAP_LON0) * k / MAP_DEG_PER_PX, 120 - (lat - MAP_LAT0) / MAP_DEG_PER_PX


def make_map():
    """Prints MAP_PTS / MAP_RUNS for buoys.h: OpenStreetMap coastline (ODbL) via Overpass."""
    lat_span = 120 * MAP_DEG_PER_PX
    lon_span = lat_span / math.cos(math.radians(MAP_LAT0))
    s, n = MAP_LAT0 - lat_span - 0.1, MAP_LAT0 + lat_span + 0.1
    w, e = MAP_LON0 - lon_span - 0.1, MAP_LON0 + lon_span + 0.1
    q = f'[out:json][timeout:280];way["natural"="coastline"]({s:.2f},{w:.2f},{n:.2f},{e:.2f});out geom;'
    ways = None
    with httpx.Client(headers=UA, timeout=320) as h:
        for url in ("https://overpass-api.de/api/interpreter", "https://overpass.private.coffee/api/interpreter",
                    "https://overpass.kumi.systems/api/interpreter"):
            try:
                r = h.post(url, data={"data": q})
                r.raise_for_status()
                ways = [el["geometry"] for el in r.json()["elements"] if el.get("geometry")]
                break
            except (httpx.HTTPError, ValueError) as exc:
                print(f"// {url}: {exc}", file=__import__("sys").stderr)
    if ways is None:
        raise SystemExit("all Overpass servers failed")

    def dp(pts, tol):
        keep = [False] * len(pts)
        keep[0] = keep[-1] = True
        stack = [(0, len(pts) - 1)]
        while stack:
            a, b = stack.pop()
            (ax, ay), (bx, by) = pts[a], pts[b]
            dx, dy = bx - ax, by - ay
            ln = math.hypot(dx, dy)
            best, bi = 0.0, -1
            for i in range(a + 1, b):
                px_, py_ = pts[i]
                dd = abs(dy * (px_ - ax) - dx * (py_ - ay)) / ln if ln > 1e-9 else math.hypot(px_ - ax, py_ - ay)
                if dd > best:
                    best, bi = dd, i
            if best > tol:
                keep[bi] = True
                stack += [(a, bi), (bi, b)]
        return [p for p, k in zip(pts, keep) if k]

    pts_out, runs = [], []
    for g in ways:
        pts = [map_xy(p["lat"], p["lon"]) for p in g]
        length = sum(math.dist(pts[i], pts[i + 1]) for i in range(len(pts) - 1))
        if g[0] == g[-1] and length < 4:       # islands smaller than ~1 px across
            continue
        sp = dp(pts, 0.45)
        if len(sp) < 2:
            continue
        runs.append((len(pts_out), len(sp)))
        pts_out += sp
    print("// OpenStreetMap coastline (ODbL), simplified to 0.45 px; units 1/8 map pixel (240x240 view).")
    print(f"static const int16_t MAP_PTS[{len(pts_out) * 2}] = {{")
    flat = [str(round(v * 8)) for p in pts_out for v in p]
    for i in range(0, len(flat), 20):
        print("  " + ",".join(flat[i:i + 20]) + ",")
    print("};")
    print(f"static const uint16_t MAP_RUNS[{len(runs) * 2}] = {{")
    flat = [str(v) for r in runs for v in r]
    for i in range(0, len(flat), 24):
        print("  " + ",".join(flat[i:i + 24]) + ",")
    print("};")


# ---- main loop -------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_buoys", "sensecap-buoys")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        await feed.poll(force=True)
        last_sent = 0.0
        while True:
            await feed.poll()
            if time.time() - last_sent >= SEND_EVERY:
                msg, recs = build(feed)
                if screen:
                    if await screen.send(msg):
                        last_sent = time.time()
                        log.info("sent %d stations", len(recs))
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print(msg)
                    last_sent = time.time()
                    if args.once:
                        return
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-buoys.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="print the coastline arrays for firmware/buoys.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("buoys", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
