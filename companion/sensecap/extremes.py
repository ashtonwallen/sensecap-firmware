"""Feeds the Extremes firmware (extremes.yaml): live weather at nine of the harshest places on Earth, and the
hottest, coldest, windiest and wettest places reporting right now.

Sources (all free, no key):
  aviationweather.gov   NOAA / NWS Aviation Weather Center (US Government, public domain). The data API gives the
                        latest METARs for the South Pole (NZSP), Utqiagvik (PABR) and In Salah (DAUI); the bulk
                        cache file metars.cache.csv.gz (every airport report in the world from the last hour or
                        so, about 5,000 stations, one download every 10 minutes) is ranked for the "right now"
                        board, and stations.cache.json.gz (weekly) names them.
  api.weather.gov       NWS station DEVC1, the Furnace Creek visitor centre in Death Valley (public domain).
  Open-Meteo            forecast API (CC BY 4.0, free for non-commercial use): the model at Vostok, Oymyakon,
                        Mawsynram, Cape Denison and the Drake Passage, where nothing reports openly, and cloud and
                        precipitation everywhere; the marine API for the Drake Passage swell; the archive API
                        (ERA5), once, for each place's monthly normals 2015-2024; and once an hour the model at a
                        fixed list of about ninety candidate places for the board (see CANDIDATES).
  NOAA SWPC             planetary K index (public domain), for the aurora.
  Sun and moon          computed here for each place.
Which is which: a place marked O has its temperature and wind from a real station report; M is the model, and the
screen says MODEL. On the board, airports are observed and candidate places are model values.
Limits of the board: METARs only come from airports, crowded in North America and Europe, so the true hottest
or coldest spot is often somewhere with no airport; the candidate list fills in the famous ones but is not the
whole planet. Rain rates are only reported by US airports (the hourly remark), so everywhere else "wettest" is
the model at the candidate places. It is the wettest, hottest, coldest and windiest of what can be seen for
free this hour, not a certified world record.

Each message to the `set_extremes` action is tab-separated lines (metric, empty field = missing):
  sky  unix_time kp
  pl   id name kind lat lon source(O M) age_min temp_c feels_c wind_ms gust_ms wdir precip_mm_h cloud_pct wcode
       vis_m sun_el sun_az moon_el moon_az moon_phase local_min month day_of_year wave_m wave_s snow_cm claim
       record weather_text
  yr   id hi,hi,...  lo,lo,...  pr,pr,...     monthly normal high and low (tenths C) and precipitation (mm)
  rec  cat(H C W R) rank name country lat lon value source temp_c wind_ms wdir cloud_pct precip_mm_h wcode
       sun_el sun_az local_min biome(I ice, D desert, T tropics, L land) month
One message carries the sky line and the board, then one message per place.

Run: uv run python -m sensecap.extremes [--host sensecap-extremes.local] [--print] [--once]
     uv run python -m sensecap.extremes --make-map   (prints the map arrays for firmware/extremes_map.h)
"""
import argparse
import asyncio
import csv
import gzip
import io
import json
import logging
import math
import re
import time
from datetime import datetime, timedelta, timezone
from zoneinfo import ZoneInfo

import httpx

from . import LOGS
from .buoys import moon_pos, sun_pos
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.extremes")

UA = {"User-Agent": "sensecap-extremes/0.1"}
AWC = "https://aviationweather.gov/"
NWS = "https://api.weather.gov/stations/DEVC1/observations"
METEO = "https://api.open-meteo.com/v1/forecast"
MARINE = "https://marine-api.open-meteo.com/v1/marine"
ARCHIVE = "https://archive-api.open-meteo.com/v1/archive"
KP = "https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json"
CACHE = LOGS / "extremes_cache.json"
NORMALS = LOGS / "extremes_normals.json"
NAMES = LOGS / "extremes_stations.json"
OBS_EVERY, METEO_EVERY, BULK_EVERY, CAND_EVERY, SEND_EVERY = 600.0, 900.0, 600.0, 3600.0, 60.0
KT = 0.514444

# id, name, kind, lat, lon, elevation m (None = the model's own), time zone, station (None = model), claim, record
PLACES = [
    ("pole", "SOUTH POLE", "P", -90.0, 0.0, 2835, "Antarctica/McMurdo", "NZSP", "SIX MONTHS OF NIGHT", "RECORD LOW -117*F  JUN 23 1982"),
    ("vostok", "VOSTOK", "V", -78.464, 106.837, 3488, "Antarctica/Vostok", None, "COLDEST PLACE MEASURED", "-128.6*F (-89.2*C)  JUL 21 1983"),
    ("dv", "DEATH VALLEY", "D", 36.462, -116.867, -58, "America/Los_Angeles", "DEVC1", "HOTTEST PLACE MEASURED", "134*F (56.7*C)  JUL 10 1913"),
    ("utq", "UTQIAGVIK", "U", 71.2906, -156.7886, None, "America/Anchorage", "PABR", "NORTHERNMOST US TOWN", "NO SUNRISE NOV 18 TO JAN 23"),
    ("sahara", "IN SALAH", "S", 27.251, 2.512, None, "Africa/Algiers", "DAUI", "HEART OF THE SAHARA", "JULY AFTERNOONS NEAR 115*F"),
    ("oym", "OYMYAKON", "O", 63.4628, 142.7866, 745, "Asia/Ust-Nera", None, "COLDEST INHABITED PLACE", "-90*F (-67.7*C)  FEB 6 1933"),
    ("maw", "MAWSYNRAM", "M", 25.2975, 91.5826, 1400, "Asia/Kolkata", None, "WETTEST PLACE", "467 IN OF RAIN IN A NORMAL YEAR"),
    ("denison", "CAPE DENISON", "C", -67.009, 142.661, 10, "Antarctica/DumontDUrville", None, "WINDIEST COAST", "KATABATIC GALES OFF THE ICE CAP"),
    ("drake", "DRAKE PASSAGE", "W", -58.5, -63.0, 0, "America/Punta_Arenas", None, "ROUGHEST SEA", "NO LAND AT THIS LATITUDE"),
]
# Places with no airport report that belong on a board of extremes: name, country, lat, lon (model values).
CANDIDATES = [
    ("VOSTOK", "AQ", -78.46, 106.84), ("DOME FUJI", "AQ", -77.32, 39.70), ("DOME ARGUS", "AQ", -80.37, 77.37),
    ("DOME C", "AQ", -75.10, 123.33), ("SOUTH POLE", "AQ", -90.0, 0.0), ("CAPE DENISON", "AQ", -67.01, 142.66),
    ("SUMMIT CAMP", "GL", 72.58, -38.46), ("OYMYAKON", "RU", 63.46, 142.79), ("VERKHOYANSK", "RU", 67.55, 133.39),
    ("EUREKA", "CA", 79.99, -85.93), ("SNAG", "CA", 62.37, -140.40), ("PROSPECT CREEK", "US", 66.81, -150.64),
    ("ULAANBAATAR", "MN", 47.92, 106.92), ("DENALI", "US", 63.07, -151.01), ("MT WASHINGTON", "US", 44.27, -71.30),
    ("DEATH VALLEY", "US", 36.46, -116.87), ("DALLOL", "ET", 14.24, 40.30), ("LUT DESERT", "IR", 30.60, 59.07),
    ("KEBILI", "TN", 33.70, 8.97), ("TIMBUKTU", "ML", 16.77, -3.01), ("WADI HALFA", "SD", 21.80, 31.35),
    ("JACOBABAD", "PK", 28.28, 68.44), ("MITRIBAH", "KW", 29.82, 47.35), ("BASRA", "IQ", 30.51, 47.78),
    ("AHVAZ", "IR", 31.32, 48.67), ("TURPAN", "CN", 42.95, 89.19), ("MARBLE BAR", "AU", -21.17, 119.75),
    ("OODNADATTA", "AU", -27.55, 135.45), ("BIRDSVILLE", "AU", -25.90, 139.35), ("MEXICALI", "MX", 32.62, -115.45),
    ("RIVADAVIA", "AR", -24.17, -62.88), ("VREDENDAL", "ZA", -31.67, 18.50), ("AOULEF", "DZ", 26.97, 1.08),
    ("BILMA", "NE", 18.69, 12.92), ("ATACAMA", "CL", -24.5, -69.25), ("EL AZIZIA", "LY", 32.53, 13.02),
    ("MAWSYNRAM", "IN", 25.30, 91.58), ("CHERRAPUNJI", "IN", 25.27, 91.73), ("TUTUNENDO", "CO", 5.75, -76.53),
    ("QUIBDO", "CO", 5.69, -76.66), ("DEBUNDSCHA", "CM", 4.10, 8.98), ("MT WAIALEALE", "US", 22.07, -159.50),
    ("BIG BOG MAUI", "US", 20.73, -156.09), ("MILFORD SOUND", "NZ", -44.67, 167.93), ("CROPP RIVER", "NZ", -43.07, 170.97),
    ("BERGEN", "NO", 60.39, 5.32), ("KETCHIKAN", "US", 55.34, -131.65), ("HENDERSON LAKE", "CA", 49.10, -125.03),
    ("YAKUSHIMA", "JP", 30.34, 130.51), ("BAGUIO", "PH", 16.41, 120.60), ("MONROVIA", "LR", 6.30, -10.80),
    ("CONAKRY", "GN", 9.51, -13.71), ("BUENAVENTURA", "CO", 3.88, -77.03), ("PADANG", "ID", -0.95, 100.35),
    ("KUCHING", "MY", 1.55, 110.34), ("LAE", "PG", -6.73, 147.00), ("MT BELLENDEN KER", "AU", -17.26, 145.85),
    ("EMEI SHAN", "CN", 29.52, 103.33), ("MUMBAI", "IN", 19.08, 72.88), ("AGUMBE", "IN", 13.50, 75.09),
    ("SITTWE", "MM", 20.15, 92.90), ("DHAKA", "BD", 23.81, 90.41), ("BELEM", "BR", -1.46, -48.50),
    ("MANAUS", "BR", -3.12, -60.02), ("PUERTO MONTT", "CL", -41.47, -72.94), ("LLORO", "CO", 5.50, -76.53),
    ("TORSHAVN", "FO", 62.01, -6.77), ("FREETOWN", "SL", 8.48, -13.23), ("DOUALA", "CM", 4.05, 9.70),
    ("HILO", "US", 19.72, -155.09), ("POHNPEI", "FM", 6.88, 158.22), ("SUVA", "FJ", -18.14, 178.44),
    ("COMMONWEALTH BAY", "AQ", -66.9, 142.67), ("CAPE HORN", "CL", -55.98, -67.27), ("KERGUELEN", "TF", -49.35, 70.22),
    ("MACQUARIE ISLAND", "AU", -54.50, 158.94), ("HEARD ISLAND", "AU", -53.10, 73.51), ("DRAKE PASSAGE", "XX", -58.5, -63.0),
    ("BOUVET ISLAND", "NO", -54.42, 3.36), ("ST PAUL ISLAND", "US", 57.12, -170.28), ("WELLINGTON", "NZ", -41.29, 174.78),
    ("BARROW ISLAND", "AU", -20.79, 115.41), ("PATAGONIA STEPPE", "AR", -49.3, -70.0), ("CAIRNGORM", "GB", 57.12, -3.64),
    ("ZUGSPITZE", "DE", 47.42, 10.98), ("RANKIN INLET", "CA", 62.81, -92.09), ("THULE", "GL", 76.53, -68.70),
    ("NORTH POLE", "XX", 89.9, 0.0), ("ALERT", "CA", 82.50, -62.35), ("DIKSON", "RU", 73.51, 80.55),
]
WX_TEXT = {0: "CLEAR", 1: "FAIR", 2: "PARTLY CLOUDY", 3: "OVERCAST", 45: "FOG", 48: "FREEZING FOG", 51: "DRIZZLE",
           53: "DRIZZLE", 55: "DRIZZLE", 56: "FREEZING DRIZZLE", 57: "FREEZING DRIZZLE", 61: "LIGHT RAIN", 63: "RAIN",
           65: "HEAVY RAIN", 66: "FREEZING RAIN", 67: "FREEZING RAIN", 71: "LIGHT SNOW", 73: "SNOW", 75: "HEAVY SNOW",
           77: "SNOW GRAINS", 80: "SHOWERS", 81: "SHOWERS", 82: "DOWNPOUR", 85: "SNOW SHOWERS", 86: "SNOW SHOWERS",
           95: "THUNDERSTORM", 96: "THUNDERSTORM", 99: "THUNDERSTORM"}
CUR = "temperature_2m,apparent_temperature,wind_speed_10m,wind_gusts_10m,wind_direction_10m,precipitation,cloud_cover,weather_code,snow_depth,visibility,relative_humidity_2m"


def num(v, default=None):
    try:
        x = float(v)
        return x if math.isfinite(x) else default
    except (TypeError, ValueError):
        return default


def feels_like(t, wind_ms, rh=None):
    """Wind chill when cold and windy, heat index when hot and humid, else the air temperature (C)."""
    if t is None:
        return None
    v = (wind_ms or 0) * 3.6
    if t <= 10 and v > 4.8:
        return 13.12 + 0.6215 * t - 11.37 * v ** 0.16 + 0.3965 * t * v ** 0.16
    if t >= 27 and rh is not None:
        tf = t * 1.8 + 32
        hi = (-42.379 + 2.04901523 * tf + 10.14333127 * rh - 0.22475541 * tf * rh - 6.83783e-3 * tf * tf
              - 5.481717e-2 * rh * rh + 1.22874e-3 * tf * tf * rh + 8.5282e-4 * tf * rh * rh - 1.99e-6 * tf * tf * rh * rh)
        return max(t, (hi - 32) / 1.8)
    return t


def rh_from(t, td):
    if t is None or td is None:
        return None
    return 100 * math.exp(17.625 * td / (243.04 + td)) / math.exp(17.625 * t / (243.04 + t))


def metar_wx(wx: str) -> tuple[int | None, str]:
    """An Open-Meteo style code and a plain label from a METAR weather string."""
    s = wx or ""
    heavy, light = "+" in s, "-" in s
    if "TS" in s:
        return 95, "THUNDERSTORM"
    if "FZRA" in s or "FZDZ" in s:
        return 66, "FREEZING RAIN"
    if re.search(r"(?<!BL)(?<!DR)SN|SG|PL", s):
        return (75 if heavy else 71 if light else 73), ("HEAVY SNOW" if heavy else "LIGHT SNOW" if light else "SNOW")
    if "RA" in s:
        return (65 if heavy else 61 if light else 63), ("HEAVY RAIN" if heavy else "LIGHT RAIN" if light else "RAIN")
    if "DZ" in s:
        return 53, "DRIZZLE"
    if "FZFG" in s:
        return 48, "FREEZING FOG"
    if "FG" in s:
        return 45, "FOG"
    for key, word in (("BLSN", "BLOWING SNOW"), ("DRSN", "DRIFTING SNOW"), ("IC", "ICE CRYSTALS"), ("SS", "SANDSTORM"),
                      ("DS", "DUST STORM"), ("BLSA", "BLOWING SAND"), ("DRSA", "DRIFTING SAND"), ("BLDU", "BLOWING DUST"),
                      ("DU", "DUST"), ("SA", "SAND"), ("HZ", "HAZE"), ("BR", "MIST"), ("FU", "SMOKE")):
        if key in s:
            return None, word
    return None, ""


def metar_cloud(raw: str) -> float | None:
    body = raw.split(" RMK")[0]
    if re.search(r"\b(CAVOK|SKC|CLR|NSC|NCD)\b", body):
        return 0.0
    covers = re.findall(r"\b(FEW|SCT|BKN|OVC|VV)\d{3}", body)
    if not covers:
        return None
    return max({"FEW": 20.0, "SCT": 45.0, "BKN": 80.0, "OVC": 100.0, "VV": 100.0}[c] for c in covers)


def biome(lat, temp, rh, month):
    if temp is not None and (temp < -12 or abs(lat) > 72):
        return "I"
    if temp is not None and temp > 30 and (rh is None or rh < 30):
        return "D"
    if abs(lat) < 24 and (temp is None or temp > 16):
        return "T" if rh is None or rh >= 30 else "D"
    return "L"


class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.obs: dict[str, dict] = {}       # place id -> {t, temp, wind, gust, wdir, cloud, wcode, text, vis, rh}
        self.meteo: dict[str, dict] = {}     # place id -> Open-Meteo current
        self.marine: dict = {}
        self.cand: list[dict] = []           # candidate places, model
        self.bulk: list[dict] = []           # airports, observed
        self.names: dict[str, list] = {}
        self.normals: dict[str, dict] = {}
        self.kp = None
        self.obs_at = self.meteo_at = self.bulk_at = self.cand_at = 0.0
        for path, attr in ((NORMALS, "normals"), (NAMES, "names")):
            try:
                setattr(self, attr, json.loads(path.read_text(encoding="utf-8")))
            except (OSError, ValueError):
                pass
        try:
            c = json.loads(CACHE.read_text(encoding="utf-8"))
            self.obs, self.meteo, self.marine = c.get("obs", {}), c.get("meteo", {}), c.get("marine", {})
            self.cand, self.bulk, self.kp = c.get("cand", []), c.get("bulk", []), c.get("kp")
        except (OSError, ValueError):
            pass

    async def get(self, url, **params):
        r = await self.http.get(url, params=params or None, headers=UA, timeout=60)
        r.raise_for_status()
        return r

    async def poll_obs(self):
        ids = [p[7] for p in PLACES if p[7] and p[7] != "DEVC1"]
        try:
            r = await self.get(AWC + "api/data/metar", ids=",".join(ids), format="json", hours=9)
            seen = set()
            for m in sorted(r.json(), key=lambda m: -m["obsTime"]):
                pid = next((p[0] for p in PLACES if p[7] == m["icaoId"]), None)
                if not pid or pid in seen:
                    continue
                seen.add(pid)
                raw = m.get("rawOb") or ""
                code, text = metar_wx(m.get("wxString") or "")
                vis = m.get("visib")
                vis = None if isinstance(vis, str) or vis is None or vis >= 6 else vis * 1609.34
                wdir = m.get("wdir") if isinstance(m.get("wdir"), (int, float)) else None
                self.obs[pid] = {"t": m["obsTime"], "temp": m.get("temp"), "wind": (m.get("wspd") or 0) * KT,
                                 "gust": m["wgst"] * KT if m.get("wgst") else None, "wdir": wdir,
                                 "cloud": metar_cloud(raw), "wcode": code, "text": text, "vis": vis,
                                 "rh": rh_from(m.get("temp"), m.get("dewp"))}
            log.info("METAR: %s", ", ".join(f"{k} {int((time.time() - v['t']) / 60)} min" for k, v in self.obs.items()))
        except Exception as exc:
            log.warning("METAR failed: %s", exc)
        try:
            r = await self.get(NWS, limit=3)
            for ft in r.json().get("features", []):
                p = ft["properties"]
                t = (p.get("temperature") or {}).get("value")
                if t is None:
                    continue
                kmh = lambda k: (p.get(k) or {}).get("value")
                self.obs["dv"] = {"t": datetime.fromisoformat(p["timestamp"]).timestamp(), "temp": t,
                                  "wind": (kmh("windSpeed") or 0) / 3.6, "gust": (kmh("windGust") or 0) / 3.6 or None,
                                  "wdir": kmh("windDirection"), "cloud": None, "wcode": None, "text": "", "vis": None,
                                  "rh": kmh("relativeHumidity")}
                break
        except Exception as exc:
            log.warning("Furnace Creek failed: %s", exc)

    async def poll_meteo(self):
        try:
            r = await self.get(METEO, latitude=",".join(str(p[3]) for p in PLACES), longitude=",".join(str(p[4]) for p in PLACES),
                               current=CUR, wind_speed_unit="ms", timezone="UTC")
            for p, loc in zip(PLACES, r.json()):
                self.meteo[p[0]] = loc.get("current") or {}
        except Exception as exc:
            log.warning("Open-Meteo failed: %s", exc)
        try:
            d = next(p for p in PLACES if p[0] == "drake")
            r = await self.get(MARINE, latitude=d[3], longitude=d[4], current="wave_height,wave_period,wave_direction")
            self.marine = r.json().get("current") or {}
        except Exception as exc:
            log.warning("marine failed: %s", exc)
        try:
            r = await self.get(KP)
            rows = r.json()
            last = rows[-1]
            self.kp = num(last["Kp"] if isinstance(last, dict) else last[1])
        except Exception as exc:
            log.warning("Kp failed: %s", exc)

    async def poll_candidates(self):
        try:
            r = await self.get(METEO, latitude=",".join(str(c[2]) for c in CANDIDATES), longitude=",".join(str(c[3]) for c in CANDIDATES),
                               current=CUR, wind_speed_unit="ms", timezone="UTC")
            out = []
            for c, loc in zip(CANDIDATES, r.json()):
                cur = loc.get("current") or {}
                out.append({"name": c[0], "cc": c[1], "lat": c[2], "lon": c[3], "src": "M", "temp": cur.get("temperature_2m"),
                            "wind": cur.get("wind_speed_10m"), "wdir": cur.get("wind_direction_10m"),
                            "cloud": cur.get("cloud_cover"), "rain": (cur.get("precipitation") or 0) * 4,
                            "wcode": cur.get("weather_code"), "rh": cur.get("relative_humidity_2m")})
            self.cand = out
            log.info("candidates: %d places from the model", len(out))
        except Exception as exc:
            log.warning("candidates failed: %s", exc)

    async def poll_bulk(self):
        try:
            if not self.names or time.time() - self.names.get("_at", [0])[0] > 7 * 86400:
                r = await self.get(AWC + "data/cache/stations.cache.json.gz")
                st = json.loads(gzip.decompress(r.content)) if r.content[:2] == b"\x1f\x8b" else r.json()
                self.names = {s["icaoId"]: [s.get("site") or "", s.get("country") or ""] for s in st if s.get("icaoId")}
                self.names["_at"] = [time.time()]
                NAMES.write_text(json.dumps(self.names), encoding="utf-8")
            r = await self.get(AWC + "data/cache/metars.cache.csv.gz")
            data = gzip.decompress(r.content) if r.content[:2] == b"\x1f\x8b" else r.content
            lines = data.decode("utf-8", "replace").splitlines()
            start = next(i for i, ln in enumerate(lines) if ln.startswith("raw_text"))
            now = time.time()
            out = []
            for row in csv.DictReader(io.StringIO("\n".join(lines[start:]))):
                try:
                    t = datetime.fromisoformat(row["observation_time"].replace("Z", "+00:00")).timestamp()
                except ValueError:
                    continue
                temp, lat, lon = num(row["temp_c"]), num(row["latitude"]), num(row["longitude"])
                if now - t > 5400 or lat is None or lon is None or row.get("maintenance_indicator_on") == "TRUE":
                    continue
                wind, dew = num(row["wind_speed_kt"]), num(row["dewpoint_c"])
                if temp is not None and not -75 <= temp <= 56:
                    temp = None
                if wind is not None and wind > 110:
                    wind = None
                raw = row["raw_text"]
                code, _ = metar_wx(row.get("wx_string") or "")
                rain = num(row.get("precip_in"))
                site, cc = self.names.get(row["station_id"], [row["station_id"], ""])
                out.append({"name": site or row["station_id"], "cc": cc, "lat": lat, "lon": lon, "src": "O", "temp": temp,
                            "wind": wind * KT if wind is not None else None, "wdir": num(row["wind_dir_degrees"]),
                            "cloud": metar_cloud(raw), "rain": rain * 25.4 if rain and rain < 6 else None, "wcode": code,
                            "rh": rh_from(temp, dew)})
            if len(out) > 500:
                self.bulk = out
            log.info("world METARs: %d stations within the last 90 minutes", len(out))
        except Exception as exc:
            log.warning("bulk METAR failed: %s", exc)

    async def load_normals(self):
        """Monthly normals from ERA5 (2015-2024), fetched once per place and kept in logs/."""
        for p in PLACES:
            if p[0] in self.normals:
                continue
            try:
                r = await self.get(ARCHIVE, latitude=p[3], longitude=p[4], start_date="2015-01-01", end_date="2024-12-31",
                                   daily="temperature_2m_max,temperature_2m_min,precipitation_sum", timezone="UTC")
                d = r.json()["daily"]
                hi, lo, pr = [[] for _ in range(12)], [[] for _ in range(12)], [0.0] * 12
                for day, a, b, c in zip(d["time"], d["temperature_2m_max"], d["temperature_2m_min"], d["precipitation_sum"]):
                    m = int(day[5:7]) - 1
                    if a is not None:
                        hi[m].append(a)
                    if b is not None:
                        lo[m].append(b)
                    pr[m] += (c or 0) / 10.0
                self.normals[p[0]] = {"hi": [sum(x) / len(x) for x in hi], "lo": [sum(x) / len(x) for x in lo], "pr": pr}
                NORMALS.write_text(json.dumps(self.normals), encoding="utf-8")
                log.info("normals for %s", p[1])
                await asyncio.sleep(1)
            except Exception as exc:
                log.warning("normals for %s failed: %s", p[1], exc)

    async def poll(self, force=False):
        now = time.time()
        changed = False
        if force or now - self.obs_at >= OBS_EVERY:
            self.obs_at, changed = now, True
            await self.poll_obs()
        if force or now - self.meteo_at >= METEO_EVERY:
            self.meteo_at, changed = now, True
            await self.poll_meteo()
        if force or now - self.bulk_at >= BULK_EVERY:
            self.bulk_at, changed = now, True
            await self.poll_bulk()
        if (force and not self.cand) or now - self.cand_at >= CAND_EVERY:
            self.cand_at, changed = now, True
            await self.poll_candidates()
        if changed:
            try:
                LOGS.mkdir(exist_ok=True)
                CACHE.write_text(json.dumps({"obs": self.obs, "meteo": self.meteo, "marine": self.marine, "cand": self.cand,
                                             "bulk": self.bulk, "kp": self.kp}), encoding="utf-8")
            except OSError:
                pass


def f(v, nd=1):
    if v is None:
        return ""
    if isinstance(v, str):
        return v
    return f"{v:.{nd}f}"


def short_name(site: str) -> str:
    s = re.split(r"[/,(]", site)[0]
    s = re.sub(r"\b(Intl|International|Arpt|Airport|Rgnl|Regional|Muni|Municipal|Fld|Field|AFB|AB|NAS|Aerodrome|Mncpl)\b\.?", "", s, flags=re.I)
    return clean(s, 40).upper().strip(" -")[:16].strip()


def plausible(r: dict, rows: list[dict], key: str) -> bool:
    """A lone airport far out of line with every station around it is a bad report, not a record."""
    near = sorted(o[key] for o in rows if o is not r and o.get(key) is not None and abs(o["lat"] - r["lat"]) < 2.5
                  and abs((o["lon"] - r["lon"] + 180) % 360 - 180) < 3.5)
    if len(near) < 3:
        return True
    mid = near[len(near) // 2]
    return abs(r[key] - mid) <= 12 if key == "temp" else not (r[key] > 18 and mid < 5)


def board(feed: Feed, now: float) -> list[str]:
    """Top five each: hottest, coldest, windiest, wettest."""
    rows = feed.bulk + feed.cand
    lines = []
    for cat, key, rev, floor in (("H", "temp", True, None), ("C", "temp", False, None), ("W", "wind", True, 1.0), ("R", "rain", True, 0.2)):
        best: list[dict] = []
        for r in sorted((r for r in rows if r.get(key) is not None and (floor is None or r[key] >= floor)),
                        key=lambda r: r[key], reverse=rev):
            if r["src"] == "O" and key != "rain" and not plausible(r, rows, key):
                continue
            # one entry per neighbourhood, and an observation beats the model at the same spot
            if any(abs(r["lat"] - b["lat"]) < 1.5 and abs((r["lon"] - b["lon"] + 180) % 360 - 180) < 3 for b in best):
                continue
            best.append(r)
            if len(best) == 5:
                break
        for i, r in enumerate(best):
            sel, saz = sun_pos(now, r["lat"], r["lon"])
            solar = datetime.fromtimestamp(now, timezone.utc) + timedelta(hours=r["lon"] / 15)
            month = solar.month
            lines.append("\t".join(["rec", cat, str(i + 1), short_name(r["name"]), r["cc"] or "", f(r["lat"], 2), f(r["lon"], 2),
                                    f(r[key], 1), r["src"], f(r.get("temp")), f(r.get("wind")), f(r.get("wdir"), 0),
                                    f(r.get("cloud"), 0), f(r.get("rain"), 1), f(r.get("wcode"), 0), f(sel, 1), f(saz, 0),
                                    str(solar.hour * 60 + solar.minute), biome(r["lat"], r.get("temp"), r.get("rh"), month), str(month)]))
    return lines


def build(feed: Feed) -> tuple[list[str], list[dict]]:
    now = time.time()
    msgs = ["\n".join([f"sky\t{int(now)}\t{f(feed.kp, 2)}"] + board(feed, now))]
    recs = []
    for pid, name, kind, lat, lon, elev, tz, station, claim, record in PLACES:
        cur = feed.meteo.get(pid) or {}
        o = feed.obs.get(pid)
        if o and now - o["t"] > (9 * 3600 if pid == "pole" else 3 * 3600):
            o = None
        temp, wind, gust = cur.get("temperature_2m"), cur.get("wind_speed_10m"), cur.get("wind_gusts_10m")
        wdir, cloud, wcode = cur.get("wind_direction_10m"), cur.get("cloud_cover"), cur.get("weather_code")
        rain = (cur.get("precipitation") or 0) * 4 if cur else None
        vis, rh = cur.get("visibility"), cur.get("relative_humidity_2m")
        if vis is not None and vis >= 10000:
            vis = None                  # the model stops counting at a few tens of km: treat that as clear air
        feels = cur.get("apparent_temperature")
        text = WX_TEXT.get(int(wcode), "") if wcode is not None else ""
        src, age = "M", None
        if o and o.get("temp") is not None:
            src, age = "O", (now - o["t"]) / 60
            temp, wind, gust = o["temp"], o["wind"], o["gust"]
            wdir = o["wdir"] if o["wdir"] is not None else wdir
            cloud = o["cloud"] if o["cloud"] is not None else cloud
            vis = o["vis"] if o["vis"] is not None else vis
            rh = o["rh"] if o["rh"] is not None else rh
            if o["wcode"] is not None:
                wcode = o["wcode"]
            elif o["cloud"] is not None:        # the station saw no weather: believe its sky over the model's
                wcode = 0 if cloud < 15 else 1 if cloud < 35 else 2 if cloud < 70 else 3
            text = o["text"] or (WX_TEXT.get(int(wcode), "") if wcode is not None else "")
            feels = feels_like(temp, wind, rh)
        if temp is None:
            continue
        local = datetime.fromtimestamp(now, ZoneInfo(tz))
        sel, saz = sun_pos(now, max(-89.9, lat), lon)
        mel, maz, phase = moon_pos(now, max(-89.9, lat), lon)
        wave = feed.marine if kind == "W" else {}
        if kind == "W" and wave.get("wave_height") is not None:
            record = f"SWELL {wave['wave_height'] * 3.281:.0f} FT EVERY {wave.get('wave_period') or 0:.0f} S"
        vals = [pid, name, kind, f(lat, 3), f(lon, 3), src, f(age, 0), f(temp), f(feels), f(wind), f(gust), f(wdir, 0), f(rain, 2),
                f(cloud, 0), f(wcode, 0), f(vis, 0), f(sel, 2), f(saz, 1), f(mel, 2), f(maz, 1), f(phase, 3),
                str(local.hour * 60 + local.minute), str(local.month), str(local.timetuple().tm_yday),
                f(wave.get("wave_height"), 1), f(wave.get("wave_period"), 1), f((cur.get("snow_depth") or 0) * 100, 0),
                claim, record, clean(text, 22)]
        lines = ["pl\t" + "\t".join(vals)]
        n = feed.normals.get(pid)
        if n:
            lines.append(f"yr\t{pid}\t" + "\t".join(",".join(str(round(v * (10 if k != "pr" else 1))) for v in n[k]) for k in ("hi", "lo", "pr")))
        msgs.append("\n".join(lines))
        recs.append({"id": pid, "temp": temp, "src": src})
    return msgs, recs


# ---- the map for extremes.h -------------------------------------------------------------------
# The whole world, equirectangular, 240x120 px (1.5 degrees a pixel). Kept in step with extremes.h.
NE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"


def make_map():
    """Prints MAP_PTS / MAP_RUNS for extremes_map.h from Natural Earth 1:110m (public domain)."""
    raw = LOGS / "ne_110m_coastline.geojson"
    if not raw.exists():
        LOGS.mkdir(exist_ok=True)
        with httpx.Client(headers=UA, timeout=300, follow_redirects=True) as h:
            raw.write_bytes(h.get(NE + "ne_110m_coastline.geojson").content)
    pts_out, runs = [], []
    for ft in json.loads(raw.read_text(encoding="utf-8"))["features"]:
        g = ft["geometry"]
        parts = [g["coordinates"]] if g["type"] == "LineString" else g["coordinates"]
        for line in parts:
            pts = [((lon + 180) / 1.5, (90 - lat) / 1.5) for lon, lat in line]
            out = [pts[0]]
            for p in pts[1:-1]:
                if math.dist(p, out[-1]) >= 1.0:
                    out.append(p)
            out.append(pts[-1])
            if len(out) < 3 and math.dist(out[0], out[-1]) < 1.5:
                continue
            runs.append((len(pts_out), len(out)))
            pts_out.extend(out)
    print("#pragma once")
    print("// Natural Earth 1:110m coastline (public domain), simplified; units 1/8 map pixel on a 240x120 world")
    print("// (1.5 degrees a pixel, 180 W at the left). Runs: start, count.")
    print("// Made by: python -m sensecap.extremes --make-map")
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
    screen = None if args.print else Screen(args.host, "set_extremes", "sensecap-extremes")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        await feed.poll(force=True)
        await feed.load_normals()
        last_sent, normals_at = 0.0, time.time()
        while True:
            await feed.poll()
            if len(feed.normals) < len(PLACES) and time.time() - normals_at > 900:
                normals_at = time.time()
                await feed.load_normals()
            if time.time() - last_sent >= SEND_EVERY:
                msgs, recs = build(feed)
                if screen:
                    ok = True
                    for m in msgs:
                        ok = ok and await screen.send(m)
                    if ok:
                        last_sent = time.time()
                        log.info("sent %d places", len(recs))
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print("\n====\n".join(msgs))
                    last_sent = time.time()
                    if args.once:
                        return
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-extremes.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="print the map arrays for firmware/extremes_map.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("extremes", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
