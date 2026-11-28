"""Feeds the Moosehead firmware (moosehead.yaml): Moosehead Lake at Rockwood, Maine, looking at Mount Kineo.

Sources (all free, no key; town-level coordinates for Rockwood):
  Open-Meteo forecast   current weather (temperature, dew point, wind, gusts, cloud by level, visibility,
                        precipitation, snowfall, snow depth, weather code), the last 24 hours and today's
                        sunrise and sunset, every 15 min.
  Open-Meteo archive    daily mean temperature since 1 August, once a day, for the ice model.
  Brookfield Renewable  safewaters.com: Moosehead Lake elevation, East and West Outlet flow, Brassua Dam
                        release (the Moose River into the lake), every 30 min.
  NOAA SWPC             planetary Kp index, every 15 min.
  Sun and moon          computed here.
USGS has no live gauge on the lake, the Moose River or East Outlet (01039000 ended 1925, 01041000 ended 1982).
No free live ice status exists for Moosehead, so the ice is a model, marked EST on the screen:
  A slow water temperature follows the daily mean air temperature (25 day lag, never below 0 C). Once it is
  under 1.5 C, freezing degree-days (thaws subtract half) add up; at 105 the lake is called frozen. Ice then
  thickens by Stefan's law (2.8 cm per root degree-day) and melts 0.4 cm per thawing degree-day; ice-out is
  when it reaches zero. The constants were fitted on the winters 2019-2026 so the average matches Moosehead's typical dates
  (ice-in around 30 December, ice-out around 5 May, about two feet of ice in March); the season line counts days to those typical dates.

Lines sent to the `set_moosehead` action (tab-separated, metric unless noted, empty field = missing):
  sky   sun_el sun_az moon_el moon_az moon_phase(0 new .5 full) unix_time
  now   day_of_year month day minute_of_day sunrise_min sunset_min
  wx    temp_c wind_ms gust_ms wind_dir cloud cloud_low cloud_mid cloud_high vis_m precip_mm snowfall_cm
        snow_depth_m wcode ceiling_m rain_3h_mm snow_24h_cm
  lake  state(O open, F freezing, I ice, B breaking up) ice_cm ice_frac water_c level_ft full_ft east_cfs
        west_cfs moose_cfs
  life  loons moose pontoons shuttle plane(0 away for the winter, 1 tied down, 2 flying) anglers sleds shacks
        groomer fireworks aurora(0-100) stars(0-100) milky_way leaf(0-1) colour(0-1) kp
  txt   ice_line season_line foliage_word

Run: uv run python -m sensecap.moosehead [--host sensecap-moosehead.local] [--print] [--once]
     uv run python -m sensecap.moosehead --make-map > ../firmware/moosehead_map.h
"""
import argparse
import asyncio
import json
import logging
import math
import re
import sys
import time
from datetime import date, datetime, timedelta, timezone

import httpx

from . import LOGS
from .buoys import moon_pos, sun_pos
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.moosehead")

UA = {"User-Agent": "sensecap-moosehead/0.1"}
METEO = "https://api.open-meteo.com/v1/forecast"
ARCHIVE = "https://archive-api.open-meteo.com/v1/archive"
SAFEWATERS = "https://www.safewaters.com/"
KP_URL = "https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json"
CACHE = LOGS / "moosehead_cache.json"
LAT, LON = 45.68, -69.74                 # Rockwood, town level
METEO_EVERY, LAKE_EVERY, KP_EVERY, SEND_EVERY = 900.0, 1800.0, 900.0, 60.0
FULL_POND_FT = 1029.0
KINEO_RISE_M = 232.0                     # summit above the lake
ICE_IN_TYP, ICE_OUT_TYP = (12, 30), (5, 5)
LAG_DAYS, PRE_FDD, STEFAN, MELT = 25.0, 105.0, 2.8, 0.4


# ---- ice model ------------------------------------------------------------------------------------
def ice_model(days: list[tuple[str, float]]) -> dict:
    """days: (iso date, mean air temp C) from 1 August on. Returns the lake state on the last day."""
    tw, state, pre, h, ice_in, ice_out = 20.0, "O", 0.0, 0.0, None, None
    for iso, t in days:
        month = int(iso[5:7])
        if state == "O":
            tw = max(0.0, tw + (t - tw) / LAG_DAYS)
            if tw < 1.5 and month in (11, 12, 1, 2, 3):
                pre = max(0.0, pre + (-t if t < 0 else -0.5 * t))
                if pre >= PRE_FDD:
                    state, ice_in, h, pre = "I", iso, 5.0, 0.0
            else:
                pre = 0.0
        else:
            if t < 0:
                h += STEFAN * STEFAN * (-t) / (2 * h)
            else:
                h -= MELT * t
            if h <= 0:
                state, ice_out, h, tw = "O", iso, 0.0, 1.0
    frac = 0.0
    shown = state
    if state == "I":
        frac = 1.0
        if h < 12 and int(days[-1][0][5:7]) in (4, 5, 6):
            shown, frac = "B", max(0.15, h / 12)
    elif pre > PRE_FDD * 0.4:
        shown, frac = "F", min(0.6, (pre / PRE_FDD - 0.4))
    return {"state": shown, "ice_cm": round(h, 1), "frac": round(frac, 2), "water_c": round(tw, 1),
            "ice_in": ice_in, "ice_out": ice_out}


def days_until(today: date, md: tuple[int, int]) -> int:
    d = date(today.year, *md)
    if d < today:
        d = date(today.year + 1, *md)
    return (d - today).days


def foliage(today: date) -> tuple[float, float, str]:
    """Leaf cover (0-1), autumn colour (0-1) and a word, by date, for the hardwoods around Moosehead."""
    n = today.timetuple().tm_yday

    def ramp(a, b):
        return min(1.0, max(0.0, (n - a) / (b - a)))
    if n < 128 or n >= 305:
        return 0.0, 0.0, "BARE"
    if n < 152:                               # 8 May - 1 June: leaf-out
        return ramp(128, 152), 0.0, "LEAF-OUT"
    if n < 255:                               # to 12 September
        return 1.0, 0.0, "GREEN"
    colour = ramp(255, 277)                   # peak around 4 October
    leaf = 1.0 - ramp(281, 305)               # down by 1 November
    word = "TURNING" if colour < 0.7 else ("PEAK COLOR" if leaf > 0.75 else "PAST PEAK")
    return leaf, colour, word


# ---- fetching -------------------------------------------------------------------------------------
class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.meteo: dict = {}
        self.lake: dict = {}
        self.kp: float | None = None
        self.daily: dict[str, float] = {}      # iso date -> mean temp
        self.daily_day = ""
        self.meteo_at = self.lake_at = self.kp_at = 0.0
        try:
            c = json.loads(CACHE.read_text(encoding="utf-8"))
            self.meteo, self.lake, self.kp = c.get("meteo", {}), c.get("lake", {}), c.get("kp")
            self.daily, self.daily_day = c.get("daily", {}), c.get("daily_day", "")
        except (OSError, ValueError):
            pass

    async def _json(self, url: str, params: dict | None = None):
        r = await self.http.get(url, params=params, headers=UA, timeout=30)
        r.raise_for_status()
        return r.json()

    async def poll(self, force=False):
        now = time.time()
        changed = False
        if force or now - self.meteo_at >= METEO_EVERY:
            self.meteo_at = now
            try:
                j = await self._json(METEO, {
                    "latitude": LAT, "longitude": LON, "timezone": "America/New_York", "wind_speed_unit": "ms",
                    "current": "temperature_2m,dew_point_2m,wind_speed_10m,wind_gusts_10m,wind_direction_10m,"
                               "cloud_cover,cloud_cover_low,cloud_cover_mid,cloud_cover_high,visibility,"
                               "precipitation,snowfall,snow_depth,weather_code",
                    "hourly": "precipitation,snowfall", "past_hours": 24, "forecast_hours": 1,
                    "daily": "sunrise,sunset,temperature_2m_mean", "past_days": 10, "forecast_days": 1})
                self.meteo = {"current": j.get("current") or {}, "hourly": j.get("hourly") or {},
                              "daily": j.get("daily") or {}, "utc_offset": j.get("utc_offset_seconds", -18000)}
                changed = True
            except Exception as exc:
                log.warning("Open-Meteo failed: %s", exc)
        today = self.local_now().date().isoformat()
        if self.meteo and (force or self.daily_day != today):
            try:
                await self._history(self.local_now().date())
                self.daily_day = today
                changed = True
            except Exception as exc:
                log.warning("Open-Meteo archive failed: %s", exc)
        if force or now - self.lake_at >= LAKE_EVERY:
            self.lake_at = now
            try:
                r = await self.http.get(SAFEWATERS, headers=UA, timeout=30, follow_redirects=True)
                r.raise_for_status()
                got = read_safewaters(r.text)
                if got:
                    self.lake = got | {"t": now}
                    changed = True
            except Exception as exc:
                log.warning("safewaters failed: %s", exc)
        if force or now - self.kp_at >= KP_EVERY:
            self.kp_at = now
            try:
                rows = await self._json(KP_URL)
                last = rows[-1]
                self.kp = float(last["Kp"] if isinstance(last, dict) else last[1])
                changed = True
            except Exception as exc:
                log.warning("Kp failed: %s", exc)
        if changed:
            try:
                LOGS.mkdir(exist_ok=True)
                CACHE.write_text(json.dumps({"meteo": self.meteo, "lake": self.lake, "kp": self.kp,
                                             "daily": self.daily, "daily_day": self.daily_day}), encoding="utf-8")
            except OSError:
                pass

    def local_now(self) -> datetime:
        off = self.meteo.get("utc_offset", -18000) if self.meteo else -18000
        return datetime.now(timezone.utc).astimezone(timezone(timedelta(seconds=off))).replace(tzinfo=None)

    async def _history(self, today: date):
        start = date(today.year if today.month >= 8 else today.year - 1, 8, 1)
        self.daily = {k: v for k, v in self.daily.items() if k >= start.isoformat()}
        end = today - timedelta(days=6)                      # the archive runs a few days behind
        have = sorted(k for k in self.daily if k <= end.isoformat())
        first = date.fromisoformat(have[-1]) + timedelta(days=1) if have else start
        if first <= end:
            j = await self._json(ARCHIVE, {"latitude": LAT, "longitude": LON, "timezone": "America/New_York",
                                           "start_date": first.isoformat(), "end_date": end.isoformat(),
                                           "daily": "temperature_2m_mean"})
            d = j.get("daily") or {}
            for iso, t in zip(d.get("time", []), d.get("temperature_2m_mean", [])):
                if t is not None:
                    self.daily[iso] = t
        d = self.meteo.get("daily") or {}                    # the newest days from the forecast model
        for iso, t in zip(d.get("time", []), d.get("temperature_2m_mean", [])):
            if t is not None and iso <= today.isoformat():
                self.daily[iso] = t


def read_safewaters(html: str) -> dict:
    """Brookfield's page carries every facility's readings as JSON; pick Moosehead and Brassua."""
    def metrics(slug: str) -> dict[str, float]:
        m = re.search(r'"facility_slug":"%s".*?"matrices":\[(.*?)\]' % re.escape(slug), html, re.S)
        out = {}
        if m:
            for mid, val in re.findall(r'"metric_id":"([^"]+)".*?"value":"([-\d.]+)"', m.group(1), re.S):
                out[mid] = float(val)
        return out
    out = {}
    for mid, v in metrics("moosehead-east-west-outlet").items():
        if mid.endswith(".ELEV"):
            out["level_ft"] = v
        elif "FLW_WEST" in mid:
            out["west_cfs"] = v
        elif "FLW_SPL" in mid:
            out["east_cfs"] = v
    for mid, v in metrics("brassua").items():
        if "FLW" in mid:
            out["moose_cfs"] = v
    if not 1000 < out.get("level_ft", 0) < 1040:
        out.pop("level_ft", None)
    return out


# ---- what is out on the lake ----------------------------------------------------------------------
def life(local: datetime, wx: dict, ice: dict, sun_el: float, sun_az: float, moon_el: float, phase: float,
         kp: float | None) -> dict:
    m, d, hr = local.month, local.day, local.hour + local.minute / 60
    n = local.timetuple().tm_yday
    wind, gust = wx.get("wind") or 0.0, wx.get("gust") or 0.0
    cloud, vis = wx.get("cloud") or 0.0, wx.get("vis") or 20000.0
    wet = (wx.get("precip") or 0) > 0.05 or (wx.get("snowfall") or 0) > 0
    storm = (wx.get("wcode") or 0) >= 95
    is_open = ice["state"] == "O"
    day = sun_el > 0
    fair = day and not wet and not storm and wind < 8 and vis > 6000
    ceil = wx.get("ceil")
    out = dict.fromkeys(("loons", "moose", "pontoons", "shuttle", "plane", "anglers", "sleds", "shacks", "groomer",
                         "fireworks", "aurora", "stars", "milky"), 0)
    if is_open and 121 <= n <= 320 and wind < 9:
        out["loons"] = 2 if 135 <= n <= 290 else 1
    morning = hr < 12
    if is_open and 135 <= n <= 300 and morning and -6 <= sun_el <= 9 and vis > 3000 and wind < 7:
        out["moose"] = 1
    if is_open and fair and 160 <= n <= 258 and 9 <= hr <= 19.5 and (wx.get("temp") or 0) > 14:
        out["pontoons"] = 2 if cloud < 60 and wind < 5 else 1
    if is_open and 145 <= n <= 285 and 8 <= hr < 17 and not storm and wind < 11 and vis > 1500:
        out["shuttle"] = 1
    if is_open and 125 <= n <= 300:
        flyable = (day and not wet and not storm and wind < 9 and gust < 13 and vis > 8000
                   and (ceil is None or ceil > 450) and 7 <= hr <= 19.5)
        out["plane"] = 2 if flyable else 1
    if is_open and 125 <= n <= 273 and not storm and wind < 6 and vis > 2500 and (5 <= hr < 9.5 or 16.5 <= hr < 20.5) \
            and sun_el > -4:
        out["anglers"] = 1
    thick = ice["ice_cm"] if ice["state"] in ("I", "B") else 0.0
    if ice["state"] == "I" and thick >= 15 and (m <= 3 or m == 12):
        out["shacks"] = 5 if thick >= 25 else 2
    if ice["state"] == "I" and thick >= 20 and (wx.get("snow_depth") or 0) >= 0.05 and vis > 800 and not storm:
        out["sleds"] = 2 if 8 <= hr <= 22 else (1 if hr <= 1 else 0)
        if (hr >= 19 or hr < 5) and ((wx.get("snow_24h") or 0) >= 2 or local.weekday() in (3, 4, 5)):
            out["groomer"] = 1
    if m == 7 and d == 4 and 20.75 <= hr <= 22.25 and sun_el < -4 and not storm:
        out["fireworks"] = 1
    dark = sun_el < -12
    clear = max(0.0, 1 - cloud / 70) if vis > 5000 else 0.0
    moonlight = max(0.0, math.sin(math.radians(max(moon_el, 0)))) * (1 - abs(phase - 0.5) * 2) ** 1.5 \
        if moon_el > 0 else 0.0
    if sun_el < -6:
        depth = min(1.0, (-6 - sun_el) / 10)
        out["stars"] = round(100 * depth * clear * (1 - 0.6 * moonlight))
    if dark and cloud <= 20 and moonlight < 0.08 and vis > 10000:
        out["milky"] = 1
    if dark and cloud <= 30 and vis > 10000 and kp is not None and kp >= 5:
        out["aurora"] = round(min(100, 35 + (kp - 5) * 22) * (1 - 0.5 * moonlight))
    return out


def build(feed: Feed) -> str:
    now = time.time()
    local = feed.local_now()
    today = local.date()
    c = feed.meteo.get("current") or {}
    sel, saz = sun_pos(now, LAT, LON)
    mel, maz, ph = moon_pos(now, LAT, LON)

    def hm(iso):
        try:
            t = datetime.fromisoformat(iso)
            return t.hour * 60 + t.minute
        except (TypeError, ValueError):
            return None
    dly = feed.meteo.get("daily") or {}
    rise = set_ = None
    for iso, r, s in zip(dly.get("time", []), dly.get("sunrise", []), dly.get("sunset", [])):
        if iso == today.isoformat():
            rise, set_ = hm(r), hm(s)

    hourly = feed.meteo.get("hourly") or {}
    stamp = local.strftime("%Y-%m-%dT%H:%M")
    past = [(p or 0, s or 0) for t, p, s in zip(hourly.get("time", []), hourly.get("precipitation", []),
                                                hourly.get("snowfall", [])) if t <= stamp]
    rain_3h = sum(p for p, s in past[-3:] if s == 0)
    snow_24h = sum(s for _, s in past[-24:])

    temp, dew = c.get("temperature_2m"), c.get("dew_point_2m")
    low = c.get("cloud_cover_low")
    ceil = None
    if temp is not None and dew is not None and low is not None and low >= 70:
        ceil = max(70.0, 125.0 * (temp - dew))
        if ceil > 1500:
            ceil = None
    wx = {"temp": temp, "wind": c.get("wind_speed_10m"), "gust": c.get("wind_gusts_10m"),
          "dir": c.get("wind_direction_10m"), "cloud": c.get("cloud_cover"), "low": low,
          "mid": c.get("cloud_cover_mid"), "high": c.get("cloud_cover_high"), "vis": c.get("visibility"),
          "precip": c.get("precipitation"), "snowfall": c.get("snowfall"), "snow_depth": c.get("snow_depth"),
          "wcode": c.get("weather_code"), "ceil": ceil, "rain_3h": rain_3h, "snow_24h": snow_24h}

    days = sorted(feed.daily.items())
    ice = ice_model(days) if days else {"state": "O", "ice_cm": 0.0, "frac": 0.0, "water_c": None,
                                        "ice_in": None, "ice_out": None}
    lk = feed.lake if feed.lake and now - feed.lake.get("t", 0) < 6 * 3600 else {}
    lf = life(local, wx, ice, sel, saz, mel, ph, feed.kp)
    leaf, colour, word = foliage(today)

    if ice["state"] == "I":
        ice_line = f"ICE {ice['ice_cm'] / 2.54:.0f} IN EST"
    elif ice["state"] == "B":
        ice_line = f"ICE BREAKING UP {ice['ice_cm'] / 2.54:.0f} IN EST"
    elif ice["state"] == "F":
        ice_line = "ICE FORMING EST"
    elif ice["ice_out"] and (today - date.fromisoformat(ice["ice_out"])).days <= 45:
        n = (today - date.fromisoformat(ice["ice_out"])).days
        ice_line = f"ICE OUT {n} DAY{'' if n == 1 else 'S'} AGO EST" if n else "ICE OUT TODAY EST"
    else:
        ice_line = "OPEN WATER"
    if ice["state"] in ("I", "B"):
        season = f"ICE-OUT TYP {days_until(today, ICE_OUT_TYP)} DAYS"
    else:
        season = f"ICE-IN TYP {days_until(today, ICE_IN_TYP)} DAYS"

    def f(v, nd=1):
        return "" if v is None else f"{v:.{nd}f}"
    lines = [
        f"sky\t{sel:.2f}\t{saz:.1f}\t{mel:.2f}\t{maz:.1f}\t{ph:.3f}\t{int(now)}",
        "now\t" + "\t".join(f(v, 0) for v in (today.timetuple().tm_yday, today.month, today.day,
                                              local.hour * 60 + local.minute, rise, set_)),
        "wx\t" + "\t".join([f(wx["temp"]), f(wx["wind"]), f(wx["gust"]), f(wx["dir"], 0), f(wx["cloud"], 0),
                            f(wx["low"], 0), f(wx["mid"], 0), f(wx["high"], 0), f(wx["vis"], 0), f(wx["precip"], 2),
                            f(wx["snowfall"], 2), f(wx["snow_depth"], 2), f(wx["wcode"], 0), f(ceil, 0),
                            f(rain_3h, 1), f(snow_24h, 1)]),
        "lake\t" + "\t".join([ice["state"], f(ice["ice_cm"]), f(ice["frac"], 2), f(ice["water_c"]),
                              f(lk.get("level_ft"), 2), f(FULL_POND_FT), f(lk.get("east_cfs"), 0),
                              f(lk.get("west_cfs"), 0), f(lk.get("moose_cfs"), 0)]),
        "life\t" + "\t".join(str(lf[k]) for k in ("loons", "moose", "pontoons", "shuttle", "plane", "anglers",
                                                  "sleds", "shacks", "groomer", "fireworks", "aurora", "stars",
                                                  "milky")) + f"\t{leaf:.2f}\t{colour:.2f}\t{f(feed.kp, 2)}",
        f"txt\t{ice_line}\t{season}\t{word}",
    ]
    return "\n".join(lines)


# ---- the lake outline for moosehead_map.h ---------------------------------------------------------
# Map view: 160 px wide, equirectangular. Kept in step with moosehead.h.
MAP_LAT0, MAP_LON0, MAP_DEG_PER_PX = 45.6725, -69.6715, 0.0036
MAP_CX, MAP_CY = 74, 71


def map_xy(lat: float, lon: float) -> tuple[float, float]:
    k = math.cos(math.radians(MAP_LAT0))
    return MAP_CX + (lon - MAP_LON0) * k / MAP_DEG_PER_PX, MAP_CY - (lat - MAP_LAT0) / MAP_DEG_PER_PX


def make_map():
    """Prints moosehead_map.h: Moosehead Lake's shore and islands from OpenStreetMap (ODbL) via Overpass."""
    q = ('[out:json][timeout:120];(relation["natural"="water"]["name"="Moosehead Lake"](45.3,-70.0,46.0,-69.3);'
         'way["natural"="water"]["name"="Moosehead Lake"](45.3,-70.0,46.0,-69.3););out geom;')
    els = None
    with httpx.Client(headers=UA, timeout=150) as h:
        for url in ("https://overpass-api.de/api/interpreter", "https://overpass.private.coffee/api/interpreter",
                    "https://overpass.kumi.systems/api/interpreter"):
            try:
                r = h.post(url, data={"data": q})
                r.raise_for_status()
                els = r.json()["elements"]
                if els:
                    break
            except (httpx.HTTPError, ValueError) as exc:
                print(f"// {url}: {exc}", file=sys.stderr)
    if not els:
        raise SystemExit("all Overpass servers failed")
    ways = []
    for el in els:
        if el["type"] == "way" and el.get("geometry"):
            ways.append(el["geometry"])
        for mem in el.get("members", []):
            if mem.get("geometry"):
                ways.append(mem["geometry"])
    lats = [p["lat"] for g in ways for p in g]
    lons = [p["lon"] for g in ways for p in g]
    print(f"// bounds {min(lats):.3f}..{max(lats):.3f}, {min(lons):.3f}..{max(lons):.3f}", file=sys.stderr)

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
        if g[0] == g[-1] and length < 3:        # islands under a pixel across
            continue
        sp = dp(pts, 0.3)
        if len(sp) < 2:
            continue
        runs.append((len(pts_out), len(sp)))
        pts_out += sp
    print("// Moosehead Lake shore and islands for moosehead.h. Generated by")
    print("//   uv run python -m sensecap.moosehead --make-map > ../firmware/moosehead_map.h")
    print("// Map data (c) OpenStreetMap contributors, ODbL (https://www.openstreetmap.org/copyright),")
    print("// fetched through Overpass and simplified to 0.3 px; units 1/8 pixel of the 160 px map view.")
    print("#pragma once")
    print("#include <cstdint>")
    print("namespace moosehead {")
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
    print("}  // namespace moosehead")


# ---- main loop -------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_moosehead", "sensecap-moosehead")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        await feed.poll(force=True)
        last_sent = 0.0
        while True:
            await feed.poll()
            if time.time() - last_sent >= SEND_EVERY:
                msg = build(feed)
                if screen:
                    if await screen.send(msg):
                        last_sent = time.time()
                        log.info("sent: %s", msg.splitlines()[-1].replace("\t", " | "))
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print(msg)
                    last_sent = time.time()
                    if args.once:
                        return
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-moosehead.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="print firmware/moosehead_map.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("moosehead", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
