"""Feeds the Tides firmware (tides.yaml): the tide at five wharves from Boston to the Bay of Fundy.

Sources (all free, no key):
  NOAA CO-OPS      https://api.tidesandcurrents.noaa.gov/api/prod/datagetter  (US Government, public domain)
                   water_level (6-minute observations), predictions (15-minute and high/low), and
                   water_temperature, air_temperature, wind, air_pressure where the station has them.
  DFO / CHS IWLS   https://api-iwls.dfo-mpo.gc.ca/api/v1  for Saint John NB (wlo observed, wlp predicted,
                   wlp-hilo). Canadian Hydrographic Service licence: not for profit, not for navigation.
                   This product is not to be used for navigation. The incorporation of the Data in this
                   product does not constitute an endorsement or an approval of this product by the Canadian
                   Hydrographic Service, the Department of Fisheries and Oceans or His Majesty the King in
                   Right of Canada.
  NDBC realtime2   water temperature for Boston from buoy 44013 (the tide station has no sensor).
  Open-Meteo       cloud, weather code, visibility, precipitation, and wind / air temperature where the
                   station has none; the last week's mean air temperature (for harbour ice).
  Sun and moon     computed here for each station.
Heights are above each station's chart datum (MLLW in the US, chart datum in Canada).

Each message to the `set_tides` action is tab-separated lines (metric, empty field = missing):
  sky  unix_time moon_phase(0 new .5 full)
  st   id name kind(P Portland, B Bar Harbor, E Eastport, S Boston, F Fundy) lat lon age_min obs_m pred_m
       rate_m_per_h next1(H/L) next1_min next1_m next2 next2_min next2_m day_low_m day_high_m low_all_m
       high_all_m mean_range_m wtmp atmp wspd gst wdir pres cloud_pct wcode precip_mm vis_m ice(0..1)
       sun_el sun_az moon_el moon_az now_min sunrise_min sunset_min moonrise_min moonset_min
  cp   id step_min cm,cm,...     predicted curve from local midnight
  co   id step_min cm,cm,...     observed on the same grid, up to now (empty = no reading)
One message carries the sky line, then one message per station (st + cp + co).

Run: uv run python -m sensecap.tides [--host sensecap-tides.local] [--print] [--once]
     uv run python -m sensecap.tides --make-map   (prints the coastline arrays for tides.h)
"""
import argparse
import asyncio
import json
import logging
import math
import time
from datetime import datetime, timedelta, timezone
from zoneinfo import ZoneInfo

import httpx

from . import LOGS
from .buoys import moon_pos, sun_pos
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.tides")

UA = {"User-Agent": "sensecap-tides/0.1"}
COOPS = "https://api.tidesandcurrents.noaa.gov/api/prod/datagetter"
IWLS = "https://api-iwls.dfo-mpo.gc.ca/api/v1/stations"
NDBC = "https://www.ndbc.noaa.gov/data/realtime2"
METEO = "https://api.open-meteo.com/v1/forecast"
CACHE = LOGS / "tides_cache.json"
LEVEL_EVERY, PRED_EVERY, METEO_EVERY, SEND_EVERY = 360.0, 3 * 3600.0, 900.0, 60.0
STEP = 15                                   # curve step, minutes

# id, name, kind, lat, lon, time zone, source (N NOAA, C Canada), extra
STATIONS = [
    ("8418150", "PORTLAND", "P", 43.658, -70.244, "America/New_York", "N", ""),
    ("8413320", "BAR HARBOR", "B", 44.392, -68.204, "America/New_York", "N", ""),
    ("8410140", "EASTPORT", "E", 44.905, -66.983, "America/New_York", "N", ""),
    ("8443970", "BOSTON", "S", 42.354, -71.050, "America/New_York", "N", "44013"),
    ("00065", "SAINT JOHN", "F", 45.255, -66.060, "America/Moncton", "C", "5cebf1df3d0f4a073c4bbc24"),
]


def num(s):
    try:
        v = float(s)
    except (TypeError, ValueError):
        return None
    return None if math.isnan(v) else v


def gmt(s: str) -> float:
    return datetime.strptime(s, "%Y-%m-%d %H:%M").replace(tzinfo=timezone.utc).timestamp()


def iso(s: str) -> float:
    return datetime.fromisoformat(s.replace("Z", "+00:00")).timestamp()


def day_start(tz: str, now: float) -> float:
    d = datetime.fromtimestamp(now, ZoneInfo(tz))
    return d.replace(hour=0, minute=0, second=0, microsecond=0).timestamp()


def extremes(series: list[tuple[float, float]]) -> list[tuple[float, float, str]]:
    """Highs and lows of an evenly sampled curve (parabola through the turning point)."""
    out = []
    for i in range(1, len(series) - 1):
        (t0, a), (t1, b), (t2, c) = series[i - 1], series[i], series[i + 1]
        if (b > a and b >= c) or (b < a and b <= c):
            den = a - 2 * b + c
            off = 0.5 * (a - c) / den if abs(den) > 1e-9 else 0.0
            out.append((t1 + off * (t2 - t1), b - 0.25 * (a - c) * off, "H" if b > a else "L"))
    return out


class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.d: dict[str, dict] = {s[0]: {} for s in STATIONS}   # per station: obs, pred, hilo, met, wx
        self.level_at = self.pred_at = self.meteo_at = 0.0
        try:
            c = json.loads(CACHE.read_text(encoding="utf-8"))
            for k, v in c.items():
                if k in self.d:
                    self.d[k] = v
        except (OSError, ValueError):
            pass

    async def _json(self, url: str, params: dict | None = None):
        try:
            r = await self.http.get(url, params=params, headers=UA, timeout=30)
            if r.status_code == 200:
                return r.json()
            log.debug("%s -> %s", url, r.status_code)
        except Exception as exc:
            log.debug("%s failed: %s", url, exc)
        return None

    async def _coops(self, sid: str, product: str, **kw):
        p = {"application": "sensecap", "format": "json", "time_zone": "gmt", "units": "metric", "station": sid,
             "product": product, **kw}
        if product in ("water_level", "predictions"):
            p["datum"] = "MLLW"
        j = await self._json(COOPS, p)
        if not j or "error" in j:
            return None
        return j.get("data") or j.get("predictions")

    # ---- water levels: observed ----------------------------------------------------------------
    async def _levels(self, st, now: float):
        sid, src, extra = st[0], st[6], st[7]
        rec = self.d[sid]
        if src == "N":
            rows = await self._coops(sid, "water_level", range=30)
            if rows:
                rec["obs"] = [(gmt(r["t"]), num(r["v"])) for r in rows if num(r["v"]) is not None]
            met = rec.setdefault("met", {})
            for prod, keys in (("water_temperature", ("wtmp",)), ("air_temperature", ("atmp",)),
                               ("wind", ("wspd", "gst", "wdir")), ("air_pressure", ("pres",))):
                rows = await self._coops(sid, prod, date="latest")
                r = rows[-1] if rows else None
                fresh = r is not None and now - gmt(r["t"]) < 3 * 3600
                if prod == "wind":
                    vals = (num(r.get("s")), num(r.get("g")), num(r.get("d"))) if fresh else (None, None, None)
                else:
                    vals = (num(r.get("v")),) if fresh else (None,)
                for k, v in zip(keys, vals):
                    met[k] = v
            if extra and met.get("wtmp") is None:           # water temperature from the nearby buoy
                try:
                    r = await self.http.get(f"{NDBC}/{extra}.txt", headers=UA, timeout=20)
                    lines = [ln.split() for ln in r.text.splitlines() if ln and not ln.startswith("#")]
                    head = r.text.splitlines()[0].lstrip("#").split()
                    i = head.index("WTMP")
                    met["wtmp"] = next((num(ln[i]) for ln in lines[:12] if ln[i] != "MM"), None)
                except Exception as exc:
                    log.debug("NDBC %s failed: %s", extra, exc)
        else:
            a = datetime.fromtimestamp(now - 30 * 3600, timezone.utc).strftime("%Y-%m-%dT%H:%M:00Z")
            b = datetime.fromtimestamp(now + 600, timezone.utc).strftime("%Y-%m-%dT%H:%M:00Z")
            rows = await self._json(f"{IWLS}/{extra}/data", {"time-series-code": "wlo", "from": a, "to": b,
                                                             "resolution": "FIVE_MINUTES"})
            if isinstance(rows, list) and rows:
                rec["obs"] = [(iso(r["eventDate"]), r["value"]) for r in rows if r.get("value") is not None]

    # ---- water levels: predicted ---------------------------------------------------------------
    async def _preds(self, st, now: float):
        sid, tz, src, extra = st[0], st[5], st[6], st[7]
        rec = self.d[sid]
        t0 = day_start(tz, now) - 86400
        if src == "N":
            d0 = datetime.fromtimestamp(t0, timezone.utc)
            rows = await self._coops(sid, "predictions", interval="15", begin_date=d0.strftime("%Y%m%d"), range=96)
            if rows:
                rec["pred"] = [(gmt(r["t"]), float(r["v"])) for r in rows]
            rows = await self._coops(sid, "predictions", interval="hilo", begin_date=d0.strftime("%Y%m%d"),
                                     range=31 * 24)
            if rows:
                rec["hilo"] = [(gmt(r["t"]), float(r["v"]), r["type"]) for r in rows]
        else:
            f = lambda t: datetime.fromtimestamp(t, timezone.utc).strftime("%Y-%m-%dT%H:%M:00Z")
            rows = await self._json(f"{IWLS}/{extra}/data", {"time-series-code": "wlp", "from": f(t0 - 3600),
                                                             "to": f(t0 + 4 * 86400), "resolution": "FIFTEEN_MINUTES"})
            if isinstance(rows, list) and rows:
                rec["pred"] = [(iso(r["eventDate"]), r["value"]) for r in rows]
            rows = await self._json(f"{IWLS}/{extra}/data", {"time-series-code": "wlp-hilo", "from": f(t0),
                                                             "to": f(t0 + 30 * 86400)})
            if isinstance(rows, list) and len(rows) > 3:
                pts = [(iso(r["eventDate"]), r["value"]) for r in rows]
                rec["hilo"] = [(t, v, "H" if v > pts[i - 1 if i else 1][1] else "L") for i, (t, v) in enumerate(pts)]
            elif rec.get("pred"):
                rec["hilo"] = extremes(rec["pred"])

    async def poll(self, force=False):
        now = time.time()
        changed = False
        if force or now - self.pred_at >= PRED_EVERY:
            self.pred_at = now
            await asyncio.gather(*(self._preds(s, now) for s in STATIONS))
            log.info("predictions: %d of %d stations", sum(1 for s in STATIONS if self.d[s[0]].get("pred")), len(STATIONS))
            changed = True
        if force or now - self.level_at >= LEVEL_EVERY:
            self.level_at = now
            await asyncio.gather(*(self._levels(s, now) for s in STATIONS))
            ok = sum(1 for s in STATIONS if (self.d[s[0]].get("obs") or [(0, 0)])[-1][0] > now - 3600)
            log.info("water levels: %d of %d stations current", ok, len(STATIONS))
            changed = True
        if force or now - self.meteo_at >= METEO_EVERY:
            self.meteo_at = now
            params = {
                "latitude": ",".join(str(s[3]) for s in STATIONS),
                "longitude": ",".join(str(s[4]) for s in STATIONS),
                "current": "temperature_2m,wind_speed_10m,wind_gusts_10m,wind_direction_10m,cloud_cover,"
                           "weather_code,visibility,precipitation,pressure_msl",
                "daily": "temperature_2m_mean", "past_days": 7, "forecast_days": 1,
                "wind_speed_unit": "ms", "timezone": "UTC",
            }
            j = await self._json(METEO, params)
            if j:
                for s, loc in zip(STATIONS, j if isinstance(j, list) else [j]):
                    c = loc.get("current") or {}
                    week = [v for v in (loc.get("daily") or {}).get("temperature_2m_mean", []) if v is not None]
                    self.d[s[0]]["wx"] = {"atmp": c.get("temperature_2m"), "wspd": c.get("wind_speed_10m"),
                                          "gst": c.get("wind_gusts_10m"), "wdir": c.get("wind_direction_10m"),
                                          "cloud": c.get("cloud_cover"), "wcode": c.get("weather_code"),
                                          "vis": c.get("visibility"), "precip": c.get("precipitation"),
                                          "pres": c.get("pressure_msl"),
                                          "week": sum(week) / len(week) if week else None}
                changed = True
            else:
                log.warning("Open-Meteo failed")
        if changed:
            try:
                LOGS.mkdir(exist_ok=True)
                CACHE.write_text(json.dumps(self.d), encoding="utf-8")
            except OSError:
                pass


def interp(series, t: float):
    """Linear interpolation in a time-sorted list of (t, v); None outside it or across a gap over 40 min."""
    if not series or t < series[0][0] or t > series[-1][0]:
        return None
    lo, hi = 0, len(series) - 1
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if series[mid][0] <= t:
            lo = mid
        else:
            hi = mid
    (t0, a), (t1, b) = series[lo][:2], series[hi][:2]
    if t1 - t0 > 2400:
        return None
    return a if t1 == t0 else a + (b - a) * (t - t0) / (t1 - t0)


def crossings(fn, t0: float, limit: float):
    """Local minutes of the day when fn(t) - limit goes positive (rise) and negative (set)."""
    rise = sets = None
    prev = fn(t0) - limit
    for m in range(5, 1441, 5):
        cur = fn(t0 + m * 60) - limit
        if prev <= 0 < cur and rise is None:
            rise = m - 5 + 5 * (-prev) / (cur - prev)
        if prev > 0 >= cur and sets is None:
            sets = m - 5 + 5 * prev / (prev - cur)
        prev = cur
    return rise, sets


def f(v, nd=1):
    if v is None:
        return ""
    if isinstance(v, str):
        return v
    return f"{v:.{nd}f}"


def build(feed: Feed) -> tuple[list[str], list[dict]]:
    now = time.time()
    _, _, phase = moon_pos(now, STATIONS[0][3], STATIONS[0][4])
    msgs = [f"sky\t{int(now)}\t{phase:.3f}"]
    recs = []
    for sid, name, kind, lat, lon, tz, _src, _extra in STATIONS:
        rec = feed.d.get(sid) or {}
        obs_s = [tuple(x) for x in rec.get("obs") or []]
        pred_s = [tuple(x) for x in rec.get("pred") or []]
        hilo = [tuple(x) for x in rec.get("hilo") or []]
        met, wx = rec.get("met") or {}, rec.get("wx") or {}
        t0 = day_start(tz, now)
        pred = interp(pred_s, now)
        obs = age = None
        if obs_s and now - obs_s[-1][0] < 3600:
            obs, age = obs_s[-1][1], (now - obs_s[-1][0]) / 60
        rate = None
        if obs is not None:
            back = interp(obs_s, obs_s[-1][0] - 1800)
            if back is not None:
                rate = (obs - back) * 2
        if rate is None and pred is not None:
            a, b = interp(pred_s, now - 900), interp(pred_s, now + 900)
            if a is not None and b is not None:
                rate = (b - a) * 2
        nxt = [h for h in hilo if h[0] > now][:2]
        today = [h for h in hilo if t0 <= h[0] < t0 + 86400]
        lows, highs = [h[1] for h in today if h[2] == "L"], [h[1] for h in today if h[2] == "H"]
        ranges = [abs(hilo[i + 1][1] - hilo[i][1]) for i in range(len(hilo) - 1)]
        d = {"id": sid, "name": name, "obs": obs, "pred": pred, "rate": rate, "age": age,
             "lo": min(lows) if lows else None, "hi": max(highs) if highs else None,
             "lo_all": min((h[1] for h in hilo), default=None), "hi_all": max((h[1] for h in hilo), default=None),
             "mean_range": sum(ranges) / len(ranges) if ranges else None}
        for k in ("wtmp", "atmp", "wspd", "gst", "wdir", "pres"):
            d[k] = met.get(k) if met.get(k) is not None else wx.get(k)
        d["wtmp"] = met.get("wtmp")
        week = wx.get("week")
        ice = 0.0
        if week is not None and week < -3 and (d["wtmp"] is None or d["wtmp"] < 3):
            ice = min(1.0, (-3 - week) / 6) * (1.0 if d["wtmp"] is None else min(1.0, (3 - d["wtmp"]) / 3))
        sel, saz = sun_pos(now, lat, lon)
        mel, maz, _ = moon_pos(now, lat, lon)
        rise, sets = crossings(lambda t: sun_pos(t, lat, lon)[0], t0, -0.833)
        mrise, msets = crossings(lambda t: moon_pos(t, lat, lon)[0], t0, 0.125)
        vals = [sid, name, kind, f(lat, 3), f(lon, 3), f(age, 0), f(obs, 3), f(pred, 3), f(rate, 3)]
        for i in range(2):
            vals += [nxt[i][2], f((nxt[i][0] - t0) / 60, 0), f(nxt[i][1], 3)] if i < len(nxt) else ["", "", ""]
        vals += [f(d["lo"], 3), f(d["hi"], 3), f(d["lo_all"], 3), f(d["hi_all"], 3), f(d["mean_range"], 3),
                 f(d["wtmp"]), f(d["atmp"]), f(d["wspd"]), f(d["gst"]), f(d["wdir"], 0), f(d["pres"]),
                 f(wx.get("cloud"), 0), f(wx.get("wcode"), 0), f(wx.get("precip")), f(wx.get("vis"), 0), f(ice, 2),
                 f(sel, 2), f(saz, 1), f(mel, 2), f(maz, 1), f((now - t0) / 60, 0), f(rise, 0), f(sets, 0),
                 f(mrise, 0), f(msets, 0)]
        n = 24 * 60 // STEP + 1
        cp = [interp(pred_s, t0 + i * STEP * 60) for i in range(n)]
        co = [interp(obs_s, t0 + i * STEP * 60) if t0 + i * STEP * 60 <= now else None for i in range(n)]
        while co and co[-1] is None:
            co.pop()
        cm = lambda v: "" if v is None else str(round(v * 100))
        msgs.append("st\t" + "\t".join(vals) + f"\ncp\t{sid}\t{STEP}\t" + ",".join(cm(v) for v in cp) +
                    f"\nco\t{sid}\t{STEP}\t" + ",".join(cm(v) for v in co))
        recs.append(d)
    return msgs, recs


# ---- the coastline for tides.h ------------------------------------------------------------------
# Map view: 240x240 px, equirectangular, Boston to the Bay of Fundy. Kept in step with tides.h.
MAP_LAT0, MAP_LON0, MAP_DEG_PER_PX = 43.85, -68.55, 0.0165   # centre and latitude degrees per pixel


def map_xy(lat: float, lon: float) -> tuple[float, float]:
    k = math.cos(math.radians(MAP_LAT0))
    return 120 + (lon - MAP_LON0) * k / MAP_DEG_PER_PX, 120 - (lat - MAP_LAT0) / MAP_DEG_PER_PX


def make_map():
    """Prints MAP_PTS / MAP_RUNS for tides.h: OpenStreetMap coastline (ODbL) via Overpass."""
    import sys
    lat_span = 120 * MAP_DEG_PER_PX
    lon_span = lat_span / math.cos(math.radians(MAP_LAT0))
    s, n = MAP_LAT0 - lat_span - 0.1, MAP_LAT0 + lat_span + 0.1
    w, e = MAP_LON0 - lon_span - 0.1, MAP_LON0 + lon_span + 0.1
    q = f'[out:json][timeout:280];way["natural"="coastline"]({s:.2f},{w:.2f},{n:.2f},{e:.2f});out geom;'
    ways = None
    raw = LOGS / "tides_coast.json"
    if raw.exists():
        ways = json.loads(raw.read_text(encoding="utf-8"))
    else:
        with httpx.Client(headers=UA, timeout=320) as h:
            for url in ("https://overpass-api.de/api/interpreter", "https://overpass.private.coffee/api/interpreter",
                        "https://overpass.kumi.systems/api/interpreter"):
                try:
                    r = h.post(url, data={"data": q})
                    r.raise_for_status()
                    ways = [[(p["lat"], p["lon"]) for p in el["geometry"]] for el in r.json()["elements"]
                            if el.get("geometry")]
                    LOGS.mkdir(exist_ok=True)
                    raw.write_text(json.dumps(ways), encoding="utf-8")
                    break
                except (httpx.HTTPError, ValueError) as exc:
                    print(f"// {url}: {exc}", file=sys.stderr)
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
        pts = [map_xy(lat, lon) for lat, lon in g]
        if all(not (-8 <= x <= 248 and -8 <= y <= 248) for x, y in pts):
            continue
        length = sum(math.dist(pts[i], pts[i + 1]) for i in range(len(pts) - 1))
        if list(g[0]) == list(g[-1]) and length < 5:       # islands smaller than a pixel or two across
            continue
        sp = dp(pts, 0.5)
        if len(sp) < 2:
            continue
        runs.append((len(pts_out), len(sp)))
        pts_out += sp
    print("// OpenStreetMap coastline (ODbL, (c) OpenStreetMap contributors), simplified to 0.5 px;")
    print("// units 1/8 map pixel (240x240 view). Made by: python -m sensecap.tides --make-map")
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
    screen = None if args.print else Screen(args.host, "set_tides", "sensecap-tides")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        await feed.poll(force=True)
        last_sent = 0.0
        while True:
            await feed.poll()
            if time.time() - last_sent >= SEND_EVERY:
                msgs, recs = build(feed)
                if screen:
                    ok = True
                    for m in msgs:
                        ok = ok and await screen.send(m)
                    if ok:
                        last_sent = time.time()
                        log.info("sent %d stations", len(recs))
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print("\n====\n".join(msgs))
                    last_sent = time.time()
                    if args.once:
                        return
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-tides.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="print the coastline arrays for firmware/tides.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("tides", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
