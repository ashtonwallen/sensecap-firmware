"""Feeds the Ice Out firmware (iceout.yaml): ice on five lakes, from freeze-up to ice-out.

Sources (all free, no key):
  Open-Meteo            daily mean air temperature since 1 August (archive API, then the forecast model for the
                        newest days), current weather and snow depth at each lake (CC BY 4.0).
  NOAA GLERL            Great Lakes daily average ice concentration (CoastWatch Great Lakes text files, US
                        Government, public domain): Lake Superior's ice cover, this season and the 1973-2025 mean.
  USGS                  Hodgkins, G.A., 2010, Historical ice-out dates for 29 lakes in New England, 1807-2008:
                        USGS Open-File Report 2010-1214 (public domain). The Moosehead, Rangeley and Sebago tables
                        are baked in below.
  NWS Burlington        Lake Champlain closing dates, 1816 on (weather.gov/btv/lakeclose, US Government, public
                        domain), baked in below as fetched in November 2026.
  Sun and moon          computed here.
What is measured and what is not: Lake Superior's cover is measured (satellite ice charts); the ice-out and
closing history is recorded. Ice thickness, cover on the other four lakes, this winter's ice-in and ice-out
days and the typical ice-in are estimates (shown as EST) from the degree-day model in moosehead.py: the lake
cools with a lag, freezes after enough freezing degree-days, thickens by Stefan's law and melts by thawing
degree-days. Its constants are set per lake here; against the recorded ice-out days of 1999-2008 the model's
mean error was about 2 days on Moosehead, Rangeley and Sebago, and on Champlain it closed in the same five
winters the record shows. Lake Superior's thickness is for sheltered bay ice near the Apostle Islands and has not
been checked against a record. No thickness here is a measurement: never go on ice because of this screen.

Each message to the `set_iceout` action is tab-separated lines (metric, empty field = missing):
  sky  unix_time moon_phase
  lk   id name kind lat lon sun_el sun_az moon_el moon_az month doy temp_c wind_ms wdir cloud wcode snow_cm
       stage(O open, F freezing, I ice, L late ice, B breaking up, X ice-out day) ice_cm frac(0..1) cover_pct
       cover_src(M measured, E est) ice_in_doy ice_days out_doy typ_in_doy typ_in_src(E est, R record) typ_out_doy
       early_doy early_year late_doy late_year derby(0/1) ship(0 none, 1 under way, 2 locked in) steam(0/1)
       water_c weekend(0/1) hour weather_text
  h1 / h2 / h3   id text          the history lines for the chart view
  ih   id v,v,...   ice thickness, cm, one a day from 1 October
  tm   id v,v,...   daily mean air temperature, tenths of a degree C, from 1 October
  cv / ca   id v,v,...   Lake Superior cover per cent from 1 October: this season, and the 1973-2025 mean
One message carries the sky line, then one message per lake.

Run: uv run python -m sensecap.iceout [--host sensecap-iceout.local] [--print] [--once]
     uv run python -m sensecap.iceout --make-map   (prints the map arrays for firmware/iceout_map.h)
"""
import argparse
import asyncio
import json
import logging
import statistics
import time
from datetime import date, datetime, timedelta, timezone
from zoneinfo import ZoneInfo

import httpx

from . import LOGS
from . import moosehead as mh
from .buoys import moon_pos, sun_pos
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.iceout")

UA = {"User-Agent": "sensecap-iceout/0.1"}
METEO = "https://api.open-meteo.com/v1/forecast"
ARCHIVE = "https://archive-api.open-meteo.com/v1/archive"
GLERL = "https://apps.glerl.noaa.gov/coastwatch/webdata/statistic/ice/dat/"
CACHE = LOGS / "iceout_cache.json"
METEO_EVERY, GLERL_EVERY, SEND_EVERY = 900.0, 6 * 3600.0, 60.0
CLIM_YEARS = 10

# id, name, kind, lat, lon (lake level), time zone, model constants (lag days, freeze-up degree-days, melt cm per
# thawing degree-day), record key
LAKES = [
    ("sebago", "SEBAGO LAKE", "S", 43.85, -70.55, "America/New_York", (25.0, 230.0, 0.65)),
    ("moosehead", "MOOSEHEAD LAKE", "M", 45.60, -69.70, "America/New_York", (25.0, 105.0, 0.80)),
    ("rangeley", "RANGELEY LAKE", "R", 44.95, -70.70, "America/New_York", (35.0, 80.0, 0.65)),
    ("champlain", "LAKE CHAMPLAIN", "C", 44.50, -73.30, "America/New_York", (60.0, 260.0, 0.50)),
    ("superior", "LAKE SUPERIOR", "U", 46.85, -90.80, "America/Chicago", (25.0, 105.0, 0.80)),
]

# Recorded day of year, one value per year from the first year given: 0 = no record, -1 = the lake did not
# ice over completely (Sebago) or did not close (Champlain).
RECORDS = {
    # Moosehead Lake ice-out, 1848-2008 (USGS OFR 2010-1214, table 13)
    "moosehead": (1848, [
        121, 132, 129, 134, 138, 131, 140, 137, 130, 132, 133, 134, 132, 132, 138, 138, 127, 124, 131, 139,
        139, 130, 124, 133, 132, 136, 146, 144, 144, 126, 149, 134, 127, 129, 138, 133, 129, 136, 122, 133,
        143, 120, 129, 134, 125, 138, 121, 126, 129, 128, 124, 127, 131, 119, 118, 118, 131, 122, 133, 134,
        132, 135, 110, 133, 129, 122, 135, 121, 125, 134, 121, 123, 135, 112, 121, 130, 130, 118, 138, 115,
        133, 128, 125, 114, 126, 124, 124, 130, 123, 130, 119, 137, 138, 119, 125, 138, 135, 104, 126, 133,
        125, 113, 127, 119, 121, 114, 122, 124, 136, 122, 122, 129, 127, 137, 138, 127, 128, 127, 126, 128,
        116, 133, 136, 134, 143, 125, 136, 132, 122, 126, 135, 121, 123, 117, 133, 122, 127, 123, 118, 111,
        124, 132, 127, 122, 134, 128, 131, 122, 126, 131, 117, 120, 121, 124, 110, 127, 122, 130, 109, 132,
        128]),
    # Rangeley Lake ice-out, 1880-2008 (USGS OFR 2010-1214, table 19)
    "rangeley": (1880, [
        134, 136, 144, 136, 134, 136, 124, 137, 142, 120, 129, 134, 130, 137, 122, 127, 131, 133, 125, 128,
        136, 124, 118, 117, 135, 125, 133, 139, 131, 132, 109, 131, 130, 124, 141, 119, 129, 137, 123, 123,
        140, 104, 124, 129, 131, 119, 138, 119, 134, 130, 126, 116, 127, 127, 125, 131, 125, 131, 119, 134,
        140, 116, 125, 140, 132, 104, 122, 133, 122, 114, 128, 122, 123, 114, 126, 120, 136, 121, 127, 128,
        125, 135, 137, 127, 127, 129, 137, 130, 116, 132, 135, 135, 144, 124, 135, 132, 119, 127, 137, 121,
        126, 120, 133, 126, 125, 130, 117, 111, 126, 131, 125, 121, 133, 122, 128, 125, 130, 133, 113, 123,
        121, 126, 115, 126, 124, 127, 113, 131, 125]),
    # Sebago Lake ice-out, 1807-2008 (USGS OFR 2010-1214, table 21)
    "sebago": (1807, [
        127, 0, 0, 0, 0, 122, 0, 0, 0, 121, 0, 0, 119, 116, 119, 102, 113, 108, 106, 108, 0, 0, 0, 0, 0, 0,
        0, 104, 0, 0, 121, 0, 0, 110, 119, 110, 122, 108, 114, 104, 0, 0, 119, 0, 110, 125, 110, 0, 117,
        118, 104, 106, 0, 0, 0, 119, 118, 0, 0, 108, 116, 0, 0, 0, 95, 125, 121, 127, 126, 122, 113, 102,
        125, 104, 114, 109, 119, 117, 116, 115, 121, 129, 102, 114, 113, 102, 124, 109, 111, 112, 112, 103,
        117, 116, 105, 89, 87, 114, 115, 112, 120, 116, 105, 93, 119, 114, 99, 110, 102, 109, 114, 116, 91,
        114, 87, 104, 112, 107, 94, 120, 105, 99, 100, 97, 102, 73, 100, 110, 107, 87, -1, 92, 113, 124,
        102, 98, 107, 115, 91, 85, -1, 94, -1, 107, -1, 106, -1, 103, 0, 97, 99, 96, 96, 0, -1, 100, 105,
        107, 104, 92, 100, 99, 111, 113, 122, 122, 100, 101, 88, 94, 94, 104, 85, 102, 76, 111, 76, 107, 73,
        90, 88, 92, 100, 95, -1, 87, 109, 110, 77, 95, 104, -1, -1, 89, 114, -1, 114, 100, 107, 84, 113, 112]),
    # Lake Champlain closing (iced over), 1816-2026 (NWS Burlington, weather.gov/btv/lakeclose)
    "champlain": (1816, [
        40, 29, 33, 63, 34, 15, 24, 38, 22, 40, 32, 21, -1, 31, 0, 0, 37, 33, 44, 10, 27, 15, 33, 25, 25,
        49, -1, 47, 25, 34, 41, 46, 44, 38, -1, 32, 18, 28, 28, 35, 22, 15, 43, 11, 33, 23, 36, 35, 48, 17,
        30, 20, 7, 19, 56, 24, 8, 29, 32, 16, 33, 15, 29, 29, 33, 16, 56, 26, 8, 29, 19, 8, 22, 38, 52, 27,
        45, 15, 85, 39, 48, 31, 30, 32, 59, 32, 30, 24, 19, 22, 38, 25, 34, 40, 42, 18, 26, 41, 42, 51, 51,
        27, 24, -1, 18, 57, 24, 28, 50, 20, 40, 63, 70, 37, 30, 42, -1, -1, 30, 30, 26, 71, 63, 27, 26, 32,
        36, 49, 40, 25, 52, 54, 26, -1, 57, 41, -1, -1, -1, 40, -1, -1, 43, 40, -1, 27, 47, 39, -1, -1, 38,
        44, 47, 61, 21, 33, 41, 51, -1, -1, -1, 16, 36, 42, -1, 14, 28, -1, -1, -1, 41, 49, -1, 53, -1, -1,
        -1, 38, 23, -1, 36, -1, -1, -1, -1, 61, -1, 46, 27, 67, -1, 61, -1, -1, -1, -1, -1, -1, 43, 47, -1,
        -1, -1, 67, -1, -1, -1, -1, -1, -1, 44]),
}

WX_TEXT = {0: "CLEAR", 1: "FAIR", 2: "PARTLY CLOUDY", 3: "OVERCAST", 45: "FOG", 48: "FREEZING FOG", 51: "DRIZZLE",
           53: "DRIZZLE", 55: "DRIZZLE", 56: "FREEZING DRIZZLE", 57: "FREEZING DRIZZLE", 61: "RAIN", 63: "RAIN",
           65: "HEAVY RAIN", 66: "FREEZING RAIN", 67: "FREEZING RAIN", 71: "SNOW", 73: "SNOW", 75: "HEAVY SNOW",
           77: "SNOW GRAINS", 80: "SHOWERS", 81: "SHOWERS", 82: "SHOWERS", 85: "SNOW SHOWERS", 86: "SNOW SHOWERS",
           95: "THUNDERSTORM", 96: "THUNDERSTORM", 99: "THUNDERSTORM"}
MON = ["JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"]


def doy(d: date) -> int:
    return (d - date(d.year, 1, 1)).days + 1


def doy_text(n: float) -> str:
    d = date(2001, 1, 1) + timedelta(days=round(n) - 1)
    return f"{MON[d.month - 1]} {d.day}"


def record(key: str) -> dict | None:
    """Typical (median of the last 30 recorded years), earliest and latest day of year from a baked table."""
    if key not in RECORDS:
        return None
    first, vals = RECORDS[key]
    got = {first + i: v for i, v in enumerate(vals) if v > 0}
    last30 = [got[y] for y in sorted(got)[-30:]]
    lo, hi = min(got, key=got.get), max(got, key=got.get)
    return {"typ": statistics.median(last30), "early": got[lo], "early_y": lo, "late": got[hi], "late_y": hi,
            "first": min(got), "last": max(got), "n": len(got), "never": sum(1 for v in vals if v < 0),
            "years": len([v for v in vals if v != 0])}


def lake_ice(days: list[tuple[str, float]], consts: tuple) -> dict:
    """moosehead.ice_model with this lake's constants."""
    keep = (mh.LAG_DAYS, mh.PRE_FDD, mh.MELT)
    mh.LAG_DAYS, mh.PRE_FDD, mh.MELT = consts
    try:
        return mh.ice_model(days)
    finally:
        mh.LAG_DAYS, mh.PRE_FDD, mh.MELT = keep


def season_start(today: date) -> date:
    return date(today.year if today.month >= 8 else today.year - 1, 8, 1)


class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.meteo: dict[str, dict] = {}
        self.daily: dict[str, dict[str, float]] = {}     # lake -> iso date -> mean temp, this season
        self.daily_day = ""
        self.clim: dict[str, float] = {}                 # lake -> typical model ice-in, day of year
        self.clim_out: dict[str, float] = {}
        self.clim_month = ""
        self.glerl: dict = {}                            # {"season": {iso: pct}, "avg": {"MM-DD": pct}}
        self.meteo_at = self.glerl_at = 0.0
        try:
            c = json.loads(CACHE.read_text(encoding="utf-8"))
            self.meteo, self.daily, self.daily_day = c.get("meteo", {}), c.get("daily", {}), c.get("daily_day", "")
            self.clim, self.clim_out, self.clim_month = c.get("clim", {}), c.get("clim_out", {}), c.get("clim_month", "")
            self.glerl = c.get("glerl", {})
        except (OSError, ValueError):
            pass

    async def _json(self, url: str, params: dict):
        r = await self.http.get(url, params=params, headers=UA, timeout=90)
        r.raise_for_status()
        j = r.json()
        return j if isinstance(j, list) else [j]

    async def poll(self, force=False):
        now = time.time()
        changed = False
        lat, lon = ",".join(str(k[3]) for k in LAKES), ",".join(str(k[4]) for k in LAKES)
        if force or now - self.meteo_at >= METEO_EVERY:
            self.meteo_at = now
            try:
                j = await self._json(METEO, {
                    "latitude": lat, "longitude": lon, "timezone": "UTC", "wind_speed_unit": "ms",
                    "current": "temperature_2m,wind_speed_10m,wind_direction_10m,cloud_cover,weather_code,snow_depth",
                    "daily": "temperature_2m_mean", "past_days": 10, "forecast_days": 1})
                for k, loc in zip(LAKES, j):
                    self.meteo[k[0]] = {"current": loc.get("current") or {}, "daily": loc.get("daily") or {}}
                changed = True
            except Exception as exc:
                log.warning("Open-Meteo failed: %s", exc)
        today = datetime.now(timezone.utc).date()
        if self.meteo and (force or self.daily_day != today.isoformat()):
            try:
                await self._history(today, lat, lon)
                self.daily_day = today.isoformat()
                changed = True
            except Exception as exc:
                log.warning("Open-Meteo archive failed: %s", exc)
        if self.clim_month != today.strftime("%Y-%m") or not self.clim:
            try:
                await self._climatology(today, lat, lon)
                self.clim_month = today.strftime("%Y-%m")
                changed = True
            except Exception as exc:
                log.warning("Open-Meteo archive (typical years) failed: %s", exc)
        if force or now - self.glerl_at >= GLERL_EVERY:
            self.glerl_at = now
            try:
                y0 = season_start(today).year
                season: dict[str, float] = {}
                r = await self.http.get(f"{GLERL}g{y0}_{y0 + 1}_ice.dat", headers=UA, timeout=60)
                if r.status_code == 200:
                    for line in r.text.splitlines():
                        p = line.split()
                        if len(p) >= 3 and p[0].isdigit() and p[1].isdigit():
                            season[(date(int(p[0]), 1, 1) + timedelta(days=int(p[1]) - 1)).isoformat()] = float(p[2])
                avg = dict(self.glerl.get("avg") or {})
                if not avg:
                    r = await self.http.get(f"{GLERL}avg_ice_s_1973-2025.dat", headers=UA, timeout=60)
                    r.raise_for_status()
                    for line in r.text.splitlines():
                        p = line.split()
                        if len(p) == 2 and "-" in p[0] and p[1] != "nan":
                            m = MON.index(p[0][:3].upper()) + 1
                            avg[f"{m:02d}-{int(p[0][4:]):02d}"] = float(p[1])
                self.glerl = {"season": season, "avg": avg}
                changed = True
                log.info("GLERL: %d days this season", len(season))
            except Exception as exc:
                log.warning("GLERL failed: %s", exc)
        if changed:
            try:
                LOGS.mkdir(exist_ok=True)
                CACHE.write_text(json.dumps({"meteo": self.meteo, "daily": self.daily, "daily_day": self.daily_day,
                                             "clim": self.clim, "clim_out": self.clim_out, "clim_month": self.clim_month,
                                             "glerl": self.glerl}), encoding="utf-8")
            except OSError:
                pass

    async def _history(self, today: date, lat: str, lon: str):
        start = season_start(today)
        end = today - timedelta(days=6)                      # the archive runs a few days behind
        have = sorted(k for k in (self.daily.get(LAKES[0][0]) or {}) if start.isoformat() <= k <= end.isoformat())
        first = date.fromisoformat(have[-1]) + timedelta(days=1) if have else start
        for k in LAKES:
            self.daily[k[0]] = {d: v for d, v in (self.daily.get(k[0]) or {}).items() if d >= start.isoformat()}
        if first <= end:
            j = await self._json(ARCHIVE, {"latitude": lat, "longitude": lon, "timezone": "UTC", "start_date": first.isoformat(),
                                           "end_date": end.isoformat(), "daily": "temperature_2m_mean"})
            for k, loc in zip(LAKES, j):
                d = loc.get("daily") or {}
                for iso, t in zip(d.get("time", []), d.get("temperature_2m_mean", [])):
                    if t is not None:
                        self.daily[k[0]][iso] = t
        for k in LAKES:                                      # the newest days from the forecast model
            d = (self.meteo.get(k[0]) or {}).get("daily") or {}
            for iso, t in zip(d.get("time", []), d.get("temperature_2m_mean", [])):
                if t is not None and iso <= today.isoformat():
                    self.daily[k[0]][iso] = t

    async def _climatology(self, today: date, lat: str, lon: str):
        """The model's ice-in and ice-out day over the last ten winters: the typical dates where no record exists."""
        y1 = season_start(today).year
        j = await self._json(ARCHIVE, {"latitude": lat, "longitude": lon, "timezone": "UTC", "start_date": f"{y1 - CLIM_YEARS}-08-01",
                                       "end_date": f"{y1}-07-31", "daily": "temperature_2m_mean"})
        for k, loc in zip(LAKES, j):
            d = loc.get("daily") or {}
            rows = [(iso, t) for iso, t in zip(d.get("time", []), d.get("temperature_2m_mean", [])) if t is not None]
            ins, outs = [], []
            for y in range(y1 - CLIM_YEARS, y1):
                res = lake_ice([r for r in rows if f"{y}-08-01" <= r[0] <= f"{y + 1}-07-31"], k[6])
                if res["ice_in"]:
                    n = doy(date.fromisoformat(res["ice_in"]))
                    ins.append(n + 365 if n < 200 else n)        # January counts on from December
                if res["ice_out"]:
                    outs.append(doy(date.fromisoformat(res["ice_out"])))
            if len(ins) >= CLIM_YEARS // 2:
                self.clim[k[0]] = (statistics.median(ins) - 1) % 365 + 1
            else:
                self.clim.pop(k[0], None)
            if len(outs) >= CLIM_YEARS // 2:
                self.clim_out[k[0]] = statistics.median(outs)
            else:
                self.clim_out.pop(k[0], None)
        log.info("typical ice-in (model): %s", {k: doy_text(v) for k, v in self.clim.items()})


def f(v, nd=1):
    if v is None:
        return ""
    if isinstance(v, str):
        return v
    return f"{v:.{nd}f}"


def third_weekend_of_february(d: date) -> bool:
    if d.month != 2 or d.weekday() < 5:
        return False
    sat = d if d.weekday() == 5 else d - timedelta(days=1)
    return 15 <= sat.day <= 21


def build(feed: Feed) -> tuple[list[str], list[dict]]:
    now = time.time()
    _, _, phase = moon_pos(now, LAKES[0][3], LAKES[0][4])
    msgs, recs = [f"sky\t{int(now)}\t{phase:.3f}"], []
    for lid, name, kind, lat, lon, tz, consts in LAKES:
        local = datetime.fromtimestamp(now, ZoneInfo(tz))
        today = local.date()
        cur = (feed.meteo.get(lid) or {}).get("current") or {}
        start = season_start(today)
        days = sorted((d, t) for d, t in (feed.daily.get(lid) or {}).items() if start.isoformat() <= d <= today.isoformat())
        oct1 = date(start.year, 10, 1)
        # the model, day by day, for the chart and for this winter's dates
        series, ice_in, ice_out, peak = [], None, None, 0.0
        res = {"state": "O", "ice_cm": 0.0, "frac": 0.0, "water_c": None, "ice_in": None, "ice_out": None}
        for n in range(len(days)):
            if days[n][0] < oct1.isoformat() and n < len(days) - 1:
                continue
            res = lake_ice(days[:n + 1], consts)
            if days[n][0] >= oct1.isoformat():
                series.append((days[n][0], res["ice_cm"], days[n][1]))
            peak = max(peak, res["ice_cm"])
        ice_in, ice_out = res["ice_in"], res["ice_out"]
        temp = cur.get("temperature_2m")
        stage, ice_cm, frac = res["state"], res["ice_cm"], res["frac"]
        last5 = [t for _, t in days[-5:]]
        if stage == "I" and today.month in (3, 4, 5, 6) and peak > 0 and (ice_cm < 0.7 * peak or (last5 and sum(last5) / len(last5) > 2)):
            stage = "L"                                       # grey, candled ice
        if stage == "I" and today.month in (3, 4, 5, 6) and ice_cm < 14:
            stage, frac = "B", max(0.15, ice_cm / 14)
        if ice_out and (today - date.fromisoformat(ice_out)).days <= 2 and today.month in (2, 3, 4, 5, 6):
            stage = "X"
        if stage == "I":
            frac = 1.0
        # ice cover: measured on Superior, the model's elsewhere
        cover, cover_src = frac * 100, "E"
        season, avg = (feed.glerl.get("season") or {}), (feed.glerl.get("avg") or {})
        if kind == "U" and season:
            newest = max(season)
            if (today - date.fromisoformat(newest)).days <= 10:
                cover, cover_src = season[newest], "M"
        rec = record(lid)
        typ_in, typ_in_src = feed.clim.get(lid), "E"
        typ_out = early = late = early_y = late_y = None
        hist = []
        if kind == "C":
            typ_in, typ_in_src = rec["typ"], "R"
            typ_out = feed.clim_out.get(lid)
            hist = [f"TYPICAL CLOSING {doy_text(rec['typ'])} WHEN IT CLOSES",
                    f"EARLIEST {doy_text(rec['early'])} {rec['early_y']} LATEST {doy_text(rec['late'])} {rec['late_y']}",
                    f"NOT CLOSED IN {rec['never']} OF {rec['years']} WINTERS NWS"]
            early, early_y, late, late_y = rec["early"], rec["early_y"], rec["late"], rec["late_y"]
        elif rec:
            typ_out, early, early_y, late, late_y = rec["typ"], rec["early"], rec["early_y"], rec["late"], rec["late_y"]
            hist = [f"TYPICAL ICE-OUT {doy_text(rec['typ'])}",
                    f"EARLIEST {doy_text(early)} {early_y} LATEST {doy_text(late)} {late_y}",
                    f"USGS RECORD {rec['first']}-{rec['last']}" + (f" NO FULL ICE {rec['never']} YRS" if rec["never"] else "")]
        else:
            typ_out = feed.clim_out.get(lid)
            pk = max(avg, key=avg.get) if avg else None
            hist = [f"TYPICAL PEAK COVER {avg[pk]:.0f}% {doy_text(doy(date(2001, int(pk[:2]), int(pk[3:]))))}" if pk else "",
                    "COVER MEASURED GLERL 1973-2025 MEAN", "BAY ICE THICKNESS AND DATES EST"]
        ice_days = (today - date.fromisoformat(ice_in)).days if ice_in and not ice_out else None
        in_doy = doy(date.fromisoformat(ice_in)) if ice_in else None
        out_doy = doy(date.fromisoformat(ice_out)) if ice_out else None
        # the ore boats: under way until the Soo Locks shut (15 January) and from 25 March, if the lake is open
        ship = 0
        if kind == "U":
            shut = (today.month == 1 and today.day > 15) or today.month == 2 or (today.month == 3 and today.day < 25)
            ship = 0 if shut else 2 if cover >= 30 and stage == "I" else 1
        derby = third_weekend_of_february(today) and stage == "I" and ice_cm >= 20
        steam = stage in ("O", "F") and temp is not None and temp < -8 and (res["water_c"] or 0) >= 0
        sel, saz = sun_pos(now, lat, lon)
        mel, maz, _ = moon_pos(now, lat, lon)
        wcode = cur.get("weather_code")
        vals = [lid, name, kind, f(lat, 2), f(lon, 2), f(sel, 2), f(saz, 1), f(mel, 2), f(maz, 1), str(today.month),
                str(doy(today)), f(temp), f(cur.get("wind_speed_10m")), f(cur.get("wind_direction_10m"), 0),
                f(cur.get("cloud_cover"), 0), f(wcode, 0), f((cur.get("snow_depth") or 0) * 100 if cur else None), stage,
                f(ice_cm), f(frac, 2), f(cover, 0), cover_src, f(in_doy, 0), f(ice_days, 0), f(out_doy, 0), f(typ_in, 0),
                typ_in_src, f(typ_out, 0), f(early, 0), f(early_y, 0), f(late, 0), f(late_y, 0), "1" if derby else "0",
                str(ship), "1" if steam else "0", f(res["water_c"]), "1" if today.weekday() >= 5 else "0", str(local.hour),
                WX_TEXT.get(int(wcode), "") if wcode is not None else ""]
        lines = ["lk\t" + "\t".join(vals)]
        lines += [f"h{i + 1}\t{lid}\t{h}" for i, h in enumerate(hist)]
        by_day = {d: (h, t) for d, h, t in series}
        n_days = min(250, (today - oct1).days + 1)
        ih, tm, cv, ca = [], [], [], []
        for n in range(max(0, n_days)):
            d = (oct1 + timedelta(days=n)).isoformat()
            h, t = by_day.get(d, (None, None))
            ih.append("" if h is None else str(round(h)))
            tm.append("" if t is None else str(round(t * 10)))
            cv.append("" if d not in season else str(round(season[d])))
        lines += [f"ih\t{lid}\t{','.join(ih)}", f"tm\t{lid}\t{','.join(tm)}"]
        if kind == "U":
            for n in range(250):
                d = oct1 + timedelta(days=n)
                v = avg.get(f"{d.month:02d}-{d.day:02d}")
                ca.append("" if v is None else str(round(v)))
            lines += [f"cv\t{lid}\t{','.join(cv)}", f"ca\t{lid}\t{','.join(ca)}"]
        msgs.append("\n".join(lines))
        recs.append({"id": lid, "stage": stage, "ice_cm": ice_cm, "ice_in": ice_in, "ice_out": ice_out})
    return msgs, recs


def make_map():
    """Prints ICEOUT_PTS / ICEOUT_RUNS for firmware/iceout_map.h."""
    from .vistamap import line_map
    line_map("ICEOUT", ["New England and Lake Champlain, with Lake Superior as an inset, for the Ice Out map: Natural Earth",
                        "1:10m coastline and lakes (kind 0) and state and province lines (kind 1); the inset's are kinds",
                        "2 and 3. Public domain. Points are longitude, latitude in 1/100 degree; runs are start, count,",
                        "kind. Made by: python -m sensecap.iceout --make-map"],
             [("ne_10m_coastline", 0), ("ne_10m_lakes", 0), ("ne_10m_admin_1_states_provinces_lines", 1)],
             [(-76.5, 42.3, -66.5, 47.8, 0), (-93.0, 46.0, -84.0, 49.3, 2)], 0.02)


async def run(args):
    screen = None if args.print else Screen(args.host, "set_iceout", "sensecap-iceout")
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
                        log.info("sent %d lakes: %s", len(recs), " ".join(f"{r['id']}={r['stage']}" for r in recs))
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print("\n====\n".join(msgs))
                    last_sent = time.time()
                    if args.once:
                        return
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-iceout.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="print the map arrays for firmware/iceout_map.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("iceout", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
