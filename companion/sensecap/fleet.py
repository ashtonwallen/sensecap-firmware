"""Feeds the Research Fleet firmware (fleet.yaml): where research ships, icebreakers and ocean robots last
reported, and what they are doing where a feed says so.

Every source is public, keyless and asked gently (each at most every 20 minutes, most far less often). A
position is shown with the time the ship itself reported it; nothing is extrapolated.
  German fleet (Polarstern, Sonne, Maria S. Merian, Heincke, Alkor, Meteor, E. M. Borgese): AWI O2A data web
    service (dashboard.awi.de), expedition names from registry.o2a-data.de.
  French fleet: Flotte Oceanographique Francaise (localisation.flotteoceanographique.fr).
  Spanish fleet: UTM-CSIC datahub (datahub.utm.csic.es).
  RRS Sir David Attenborough: British Antarctic Survey geoserver. RRS James Cook and Discovery: the daily report
    embedded in noc.ac.uk's ships page (with the expedition and what the ship is doing).
  NOAA ships and some US academic ships: SAMOS underway data on NOAA CoastWatch ERDDAP, about a day behind.
    NOAA Ship Okeanos Explorer: NOAA Ocean Exploration's live position layer (with its cruise).
  Atlantis and Neil Armstrong: WHOI's ship KML (no time in the file: sent as time unknown).
  Investigator and Nuyina: IMOS ship-of-opportunity tracks on the AODN geoserver (daily files).
  US academic fleet, Healy and others in range of shore receivers: aisstream.io AIS by MMSI (see seafeed.py; the
    key is read at run time from Situation Room's config and never copied, printed or logged). The MMSI list is
    R2R's public vessel table; a fix only counts when the name in the AIS message matches.
  Falkor (too): no public position; the latest cruise title from Schmidt Ocean Institute's cruise list.
  Saildrones: NOAA PMEL ERDDAP (CC0). Gliders: IOOS Glider DAC ERDDAP. Argo floats (faint background layer):
    Ifremer ERDDAP through oceanprofiles.py's query.
  Sea-ice extent: NSIDC Sea Ice Index daily extent images (G02135), both poles, resampled to a 1 x 2 degree grid.
  Conditions at each vessel: Open-Meteo marine and forecast models (CC BY 4.0) - a model, not a measurement.
Missions are only what a feed gives; otherwise the screen says MISSION NOT PUBLISHED. The identity table (IDENT)
is hand-written general knowledge about each ship.

Lines sent to the `set_fleet` action (tab-separated, chunked):
  clock unix
  ice   N|S  hex bitmap: 40 rows of 1 degree from the pole side 89.5 down, 180 columns of 2 degrees from 180 W
  a     points "lat,lon;..." of Argo floats that surfaced in the last 10 days (whole degrees)
  b f | v key name kind lat_e4 lon_e4 report_unix sog_x10 cog length ice source operator port purpose mission
        conditions("wave_dm:wind_kn:wind_from:sea_c:air_c:cloud" or "-") | t key "lat_e2,lon_e2;..." | e f
  kind: R research ship, I icebreaker, F fisheries survey, D drill ship, U uncrewed surface vessel, G glider

Run: uv run python -m sensecap.fleet [--host sensecap-fleet.local] [--print] [--once]
     uv run python -m sensecap.fleet --make-map   (writes firmware/fleet_map.h from Natural Earth)
"""
import argparse
import asyncio
import csv
import datetime as dt
import html
import io
import json
import logging
import math
import re
import time
import unicodedata
from urllib.parse import quote

import httpx

from . import FIRMWARE, LOGS
from .arcticice import BASE as NSIDC_NORTH
from .common import Screen, setup_logging
from .oceanprofiles import query as argo_query
from .seafeed import AIS_TYPES, AIS_URL, Fleet, ais_key, c_array, chunks, rle, text

log = logging.getLogger("sensecap.fleet")
UA = {"User-Agent": "sensecap-companion/0.1"}
STATE = LOGS / "fleet_state.json"
R2R = LOGS / "fleet_r2r.json"
AIS_CACHE = LOGS / "fleet_ships.json"
HOME = (43.66, -70.26)          # Portland, Maine
KEEP_DAYS, TRACK_DAYS, TRACK_PTS, SEND_EVERY = 14, 6, 12, 120
METEO = "https://api.open-meteo.com/v1/forecast"
MARINE = "https://marine-api.open-meteo.com/v1/marine"
COAST = "https://coastwatch.pfeg.noaa.gov/erddap/tabledap/"
PMEL = "https://data.pmel.noaa.gov/pmel/erddap/tabledap/"
DAC = "https://gliders.ioos.us/erddap/tabledap/"

# name, operator, kind, length m, home port, what it is for
_I = [
    ("Ronald H. Brown", "NOAA, USA", "R", 83, "CHARLESTON SC", "GLOBAL OCEAN AND CLIMATE RESEARCH"),
    ("Okeanos Explorer", "NOAA, USA", "R", 68, "NEWPORT RI", "DEEP-SEA EXPLORATION AND MAPPING"),
    ("Oscar Dyson", "NOAA, USA", "F", 64, "KODIAK AK", "FISHERIES SURVEYS, ALASKA"),
    ("Henry B. Bigelow", "NOAA, USA", "F", 64, "NEWPORT RI", "FISHERIES SURVEYS, NORTHEAST US"),
    ("Pisces", "NOAA, USA", "F", 64, "PASCAGOULA MS", "FISHERIES SURVEYS, SOUTHEAST US AND GULF"),
    ("Bell M. Shimada", "NOAA, USA", "F", 64, "NEWPORT OR", "FISHERIES SURVEYS, US WEST COAST"),
    ("Reuben Lasker", "NOAA, USA", "F", 64, "SAN DIEGO CA", "FISHERIES SURVEYS, EASTERN PACIFIC"),
    ("Oregon II", "NOAA, USA", "F", 52, "PASCAGOULA MS", "FISHERIES SURVEYS, GULF AND ATLANTIC"),
    ("Gordon Gunter", "NOAA, USA", "F", 68, "PASCAGOULA MS", "FISHERIES AND MARINE MAMMAL SURVEYS"),
    ("Oscar Elton Sette", "NOAA, USA", "F", 68, "HONOLULU HI", "FISHERIES AND ECOSYSTEM SURVEYS, PACIFIC"),
    ("Nancy Foster", "NOAA, USA", "R", 57, "CHARLESTON SC", "COASTAL RESEARCH AND MARINE SANCTUARIES"),
    ("Thomas Jefferson", "NOAA, USA", "R", 63, "NORFOLK VA", "HYDROGRAPHIC SURVEY FOR NAUTICAL CHARTS"),
    ("Rainier", "NOAA, USA", "R", 70, "NEWPORT OR", "HYDROGRAPHIC SURVEY FOR NAUTICAL CHARTS"),
    ("Fairweather", "NOAA, USA", "R", 70, "KETCHIKAN AK", "HYDROGRAPHIC SURVEY FOR NAUTICAL CHARTS"),
    ("Ferdinand R. Hassler", "NOAA, USA", "R", 38, "NEW CASTLE NH", "COASTAL SEAFLOOR MAPPING"),
    ("Roger Revelle", "SCRIPPS, USA", "R", 83, "SAN DIEGO CA", "GLOBAL OCEANOGRAPHY"),
    ("Sally Ride", "SCRIPPS, USA", "R", 73, "SAN DIEGO CA", "OCEAN-CLASS GENERAL OCEANOGRAPHY"),
    ("Robert Gordon Sproul", "SCRIPPS, USA", "R", 38, "SAN DIEGO CA", "COASTAL OCEANOGRAPHY"),
    ("Atlantis", "WHOI, USA", "R", 84, "WOODS HOLE MA", "CARRIES THE DEEP SUBMERSIBLE ALVIN"),
    ("Neil Armstrong", "WHOI, USA", "R", 73, "WOODS HOLE MA", "OCEAN-CLASS GENERAL OCEANOGRAPHY"),
    ("Thomas G. Thompson", "UNIV. OF WASHINGTON, USA", "R", 84, "SEATTLE WA", "GLOBAL OCEANOGRAPHY"),
    ("Kilo Moana", "UNIV. OF HAWAII, USA", "R", 57, "HONOLULU HI", "TWIN-HULL OCEANOGRAPHY AND MAPPING"),
    ("Atlantic Explorer", "BIOS, BERMUDA", "R", 51, "ST GEORGE'S", "SARGASSO SEA TIME SERIES"),
    ("Sikuliaq", "UNIV. OF ALASKA, USA", "R", 80, "SEWARD AK", "ICE-CAPABLE ARCTIC OCEANOGRAPHY"),
    ("Marcus G. Langseth", "LAMONT-DOHERTY, USA", "R", 71, "", "SEISMIC IMAGING OF THE SEAFLOOR"),
    ("Endeavor", "UNIV. OF RHODE ISLAND, USA", "R", 56, "NARRAGANSETT RI", "GENERAL OCEANOGRAPHY"),
    ("Hugh R. Sharp", "UNIV. OF DELAWARE, USA", "R", 46, "LEWES DE", "COASTAL OCEANOGRAPHY"),
    ("Pelican", "LUMCON, USA", "R", 35, "COCODRIE LA", "GULF COASTAL OCEANOGRAPHY"),
    ("Healy", "US COAST GUARD", "I", 128, "SEATTLE WA", "ARCTIC RESEARCH ICEBREAKER"),
    ("Polar Star", "US COAST GUARD", "I", 122, "SEATTLE WA", "HEAVY ICEBREAKER, ANTARCTIC RESUPPLY"),
    ("Nathaniel B. Palmer", "US ANTARCTIC PROGRAM", "I", 94, "", "ANTARCTIC RESEARCH ICEBREAKER"),
    ("Falkor (too)", "SCHMIDT OCEAN INSTITUTE", "R", 111, "", "PHILANTHROPIC RESEARCH SHIP WITH AN ROV"),
    ("Polarstern", "AWI, GERMANY", "I", 118, "BREMERHAVEN", "POLAR RESEARCH AND SUPPLY ICEBREAKER"),
    ("Heincke", "AWI, GERMANY", "R", 55, "BREMERHAVEN", "NORTH SEA AND NORTH ATLANTIC RESEARCH"),
    ("Maria S. Merian", "GERMANY", "R", 95, "ROSTOCK", "ICE-MARGIN AND ATLANTIC OCEANOGRAPHY"),
    ("Sonne", "GERMANY", "R", 116, "WILHELMSHAVEN", "DEEP-SEA RESEARCH, PACIFIC AND INDIAN OCEAN"),
    ("Meteor", "GERMANY", "R", 98, "HAMBURG", "ATLANTIC OCEANOGRAPHY"),
    ("Alkor", "GEOMAR, GERMANY", "R", 55, "KIEL", "BALTIC AND NORTH SEA RESEARCH"),
    ("Elisabeth Mann Borgese", "IOW, GERMANY", "R", 57, "ROSTOCK", "BALTIC SEA RESEARCH"),
    ("Mya II", "AWI, GERMANY", "R", 21, "SYLT", "WADDEN SEA RESEARCH"),
    ("Pourquoi Pas ?", "IFREMER, FRANCE", "R", 107, "", "DEEP-SEA RESEARCH WITH SUBMERSIBLES"),
    ("L'Atalante", "IFREMER, FRANCE", "R", 85, "", "GEOSCIENCE AND OCEANOGRAPHY"),
    ("Thalassa", "IFREMER, FRANCE", "F", 74, "", "FISHERIES AND OCEANOGRAPHY"),
    ("Marion Dufresne", "TAAF / IFREMER, FRANCE", "R", 120, "LA REUNION", "SOUTHERN OCEAN RESEARCH AND ISLAND SUPPLY"),
    ("Antea", "IFREMER, FRANCE", "R", 35, "", "TROPICAL COASTAL RESEARCH"),
    ("L'Europe", "IFREMER, FRANCE", "R", 30, "", "MEDITERRANEAN COASTAL RESEARCH"),
    ("Thalia", "IFREMER, FRANCE", "R", 25, "", "COASTAL RESEARCH"),
    ("Tethys II", "CNRS / IFREMER, FRANCE", "R", 25, "", "MEDITERRANEAN COASTAL RESEARCH"),
    ("Cotes de la Manche", "CNRS / IFREMER, FRANCE", "R", 25, "", "CHANNEL AND ATLANTIC COASTAL RESEARCH"),
    ("Hesperides", "SPANISH NAVY / CSIC", "R", 83, "CARTAGENA", "POLAR AND OCEAN RESEARCH"),
    ("Sarmiento de Gamboa", "CSIC, SPAIN", "R", 71, "VIGO", "ATLANTIC OCEANOGRAPHY AND GEOPHYSICS"),
    ("Odon de Buen", "IEO-CSIC, SPAIN", "R", 85, "", "GLOBAL OCEANOGRAPHY AND FISHERIES"),
    ("Sir David Attenborough", "BRITISH ANTARCTIC SURVEY", "I", 129, "", "POLAR RESEARCH AND STATION SUPPLY"),
    ("James Cook", "NOC, UK", "R", 90, "SOUTHAMPTON", "GLOBAL OCEANOGRAPHY"),
    ("Discovery", "NOC, UK", "R", 100, "SOUTHAMPTON", "GLOBAL OCEANOGRAPHY"),
    ("Investigator", "CSIRO, AUSTRALIA", "R", 94, "HOBART", "OCEAN, ATMOSPHERE AND SEAFLOOR RESEARCH"),
    ("Nuyina", "AAD, AUSTRALIA", "I", 160, "HOBART", "ANTARCTIC RESEARCH AND RESUPPLY ICEBREAKER"),
    ("Tangaroa", "NIWA, NEW ZEALAND", "R", 70, "WELLINGTON", "DEEP-WATER FISHERIES AND OCEAN RESEARCH"),
]


def norm(name: str) -> str:
    n = unicodedata.normalize("NFKD", str(name).lower())
    n = re.sub(r"[^a-z0-9]", "", n)
    return re.sub(r"^(noaaship|rrs|rsv|uscgc|rv)(?=.{4})", "", n)


IDENT = {norm(r[0]): r for r in _I}
AWI = {"polarstern": ("vessel:polarstern:hydrins_1:latitude", "vessel:polarstern:hydrins_1:longitude",
                      "vessel:polarstern:hydrins_1:speed", "vessel:polarstern:hydrins_1:heading"),
       "heincke": ("vessel:heincke:saab_100655-c1:latitude", "vessel:heincke:saab_100655-c1:longitude"),
       "mariasmerian": ("vessel:maria_s_merian:poslat", "vessel:maria_s_merian:poslon",
                        "vessel:maria_s_merian:speed_over_ground", "vessel:maria_s_merian:course"),
       "sonne": ("vessel:sonne:poslat", "vessel:sonne:poslon", "vessel:sonne:speed_over_ground", "vessel:sonne:course"),
       "alkor": ("vessel:alkor:poslat", "vessel:alkor:poslon", "vessel:alkor:speedkn", "vessel:alkor:course"),
       "meteor": ("vessel:meteor:poslat", "vessel:meteor:poslon"),
       "elisabethmannborgese": ("vessel:emb:lat", "vessel:emb:lon")}
AWI_PREFIX = (("PS", "polarstern"), ("SO", "sonne"), ("MSM", "mariasmerian"), ("HE", "heincke"), ("AL", "alkor"),
              ("EMB", "elisabethmannborgese"), ("M", "meteor"))


def iso(s: str) -> float:
    s = s.strip().replace("Z", "+00:00")
    s = re.sub(r"([+-]\d\d)(\d\d)$", r"\1:\2", s)
    d = dt.datetime.fromisoformat(s)
    return (d if d.tzinfo else d.replace(tzinfo=dt.UTC)).timestamp()


def km(a_lat, a_lon, b_lat, b_lon) -> float:
    p1, p2, dl = math.radians(a_lat), math.radians(b_lat), math.radians(b_lon - a_lon)
    a = math.sin((p2 - p1) / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    return 6371 * 2 * math.asin(math.sqrt(min(1, a)))


def fix(name, lat, lon, t, src, sog=None, cog=None, mission="", kind=None, op=None, track=None, purpose=None, length=None):
    lat, lon = float(lat), float(lon)
    if lon > 180:
        lon -= 360
    if not (-90 <= lat <= 90 and -180 <= lon <= 180) or (abs(lat) < 0.01 and abs(lon) < 0.01):
        return None
    return {"key": norm(name), "name": name, "lat": lat, "lon": lon, "t": float(t or 0), "src": src,
            "sog": None if sog is None or not math.isfinite(float(sog)) else float(sog),
            "cog": None if cog is None or not math.isfinite(float(cog)) else float(cog) % 360,
            "mission": mission, "kind": kind, "op": op, "track": track, "purpose": purpose, "length": length}


# ---- sources: each returns a list of fixes (or raises) ----------------------------------------------------
async def csv_rows(http, url):
    r = await http.get(url, headers=UA, timeout=90)
    r.raise_for_status()
    rows = list(csv.DictReader(io.StringIO(r.text)))
    return rows[1:]                     # ERDDAP's second heading row gives units


def erddap(base, dataset, *parts):
    return base + dataset + ".csv?" + quote("&".join(parts), safe="&=,():-~")


async def src_awi(http):
    out = []
    missions = {}
    today = dt.datetime.now(dt.UTC).date()
    try:
        r = await http.get("https://registry.o2a-data.de/rest/v2/missions", headers=UA, timeout=60,
                           params={"hits": 20, "where": f"startDate<={today + dt.timedelta(days=1)} and endDate>={today}"})
        for m in r.raise_for_status().json().get("records", []):
            for prefix, key in AWI_PREFIX:
                if re.match(prefix + r"\d", m.get("name", "")):
                    missions[key] = f"{m['name']} {m.get('description') or ''}".strip()
                    break
    except Exception as exc:
        log.info("AWI missions: %s", type(exc).__name__)
    begin = (dt.datetime.now(dt.UTC) - dt.timedelta(hours=96)).strftime("%Y-%m-%dT%H:00:00")
    for key, sensors in AWI.items():
        try:
            r = await http.get("https://dashboard.awi.de/data/rest/data", headers=UA, timeout=60, follow_redirects=True,
                               params=[("sensors", s) for s in sensors] + [("beginDate", begin), ("aggregate", "hour"),
                                                                           ("aggregateFunctions", "MEAN"), ("format", "application/json")])
            rows = [d for d in r.raise_for_status().json().get("data", []) if d[1] is not None and d[2] is not None]
        except Exception as exc:
            log.info("AWI %s: %s", key, type(exc).__name__)
            continue
        if not rows:
            continue
        last = rows[-1]
        track = [(iso(d[0]), d[1], d[2]) for d in rows[::8]]
        f = fix(IDENT[key][0], last[1], last[2], iso(last[0]) + 1800, "AWI", last[3] if len(last) > 3 else None,
                last[4] if len(last) > 4 else None, missions.get(key, ""), track=track)
        if f:
            out.append(f)
        await asyncio.sleep(1)
    return out


async def src_ifremer(http):
    r = await http.get("https://localisation.flotteoceanographique.fr/api/v2/positions", headers=UA, timeout=60)
    out = []
    for f in r.raise_for_status().json().get("features", []):
        p, (lon, lat) = f["properties"], f["geometry"]["coordinates"][:2]
        out.append(fix(p["vessel"]["name"], lat, lon, iso(p["date"]), "IFREMER"))
    return out


async def src_utm(http):
    out = []
    for code, name in (("HES", "Hesperides"), ("SDG", "Sarmiento de Gamboa"), ("ODB", "Odon de Buen")):
        r = await http.get(f"https://datahub.utm.csic.es/ws/getPoint/{code}/JSON/", headers=UA, timeout=40)
        j = json.loads(r.raise_for_status().text)
        p, (lon, lat) = j["properties"], j["geometry"]["coordinates"][:2]
        t = dt.datetime.strptime(p["date"], "%Y/%m/%d %H:%M:%S").replace(tzinfo=dt.UTC).timestamp()
        out.append(fix(name, lat, lon, t, "UTM-CSIC", p.get("sog") or None, p.get("cog") or None))
    return out


async def src_bas(http):
    r = await http.get("https://geoserver1.web.bas.ac.uk/geoserver/cats/wfs", headers=UA, timeout=60, params={
        "service": "WFS", "version": "2.0.0", "request": "GetFeature", "typeNames": "cats:vessels_latest_cats",
        "outputFormat": "application/json"})
    best = None
    for f in r.raise_for_status().json().get("features", []):
        p = f["properties"]
        if "attenborough" in (p.get("name") or "").lower() and (best is None or p["datetime_utc"] > best["datetime_utc"]):
            best = p
    return [fix("Sir David Attenborough", best["lat"], best["lon"], iso(best["datetime_utc"]), "BAS", best.get("speed"),
                best.get("heading"))] if best else []


async def src_samos(http):
    rows = await csv_rows(http, erddap(COAST, "allDatasets", "datasetID,title,maxTime", 'datasetID=~"fsu.*nrt"'))
    out, now = [], time.time()
    for row in rows:
        m = re.search(r"(?:NOAA Ship|Research Ship|R/V) (.+?) Underway", row["title"])
        if not m or not row["maxTime"] or now - iso(row["maxTime"]) > KEEP_DAYS * 86400:
            continue
        try:
            data = await csv_rows(http, erddap(COAST, row["datasetID"], "time,latitude,longitude,platformSpeed,platformCourse",
                                               "time>=max(time)-20minutes"))
        except Exception as exc:
            log.info("SAMOS %s: %s", row["datasetID"], type(exc).__name__)
            continue
        data = [d for d in data if d["latitude"] not in ("", "NaN") and d["longitude"] not in ("", "NaN")]
        if data:
            d = data[-1]
            sp = float(d["platformSpeed"]) * 1.94384 if d["platformSpeed"] not in ("", "NaN") else None
            out.append(fix(m.group(1), d["latitude"], d["longitude"], iso(d["time"]), "SAMOS",
                           sp if sp is None or sp < 40 else None, d["platformCourse"] if d["platformCourse"] not in ("", "NaN") else None))
        await asyncio.sleep(1.5)
    return out


async def src_okeanos(http):
    r = await http.get("https://services2.arcgis.com/C8EMgrsFcRFL6LrL/arcgis/rest/services/Okeanos_Explorer_Position/"
                       "FeatureServer/0/query", headers=UA, timeout=40, params={"where": "1=1", "outFields": "*", "outSR": 4326, "f": "json"})
    a = r.raise_for_status().json()["features"][0]["attributes"]
    cruise = (a.get("cruiseID") or "").strip()
    return [fix("Okeanos Explorer", a["lat"], a["lon"], a["dateTime"] / 1000, "NOAA OER", a.get("sog"), a.get("cog"),
                "IN PORT" if str(a.get("IN_PORT")) == "1" or cruise.lower() == "in port" else f"CRUISE {cruise}" if cruise else "")]


async def src_aodn(http):
    since = (dt.datetime.now(dt.UTC) - dt.timedelta(days=KEEP_DAYS)).strftime("%Y-%m-%dT00:00:00Z")
    r = await http.get("https://geoserver-123.aodn.org.au/geoserver/ows", headers=UA, timeout=90, params={
        "service": "WFS", "version": "1.1.0", "request": "GetFeature", "outputFormat": "application/json", "maxFeatures": 60,
        "typeName": "imos:soop_asf_mt_trajectory_map", "cql_filter": f"time_coverage_end > '{since}'"})
    best: dict[str, dict] = {}
    for f in r.raise_for_status().json().get("features", []):
        p = f["properties"]
        if p["vessel_name"] not in best or p["time_coverage_end"] > best[p["vessel_name"]]["properties"]["time_coverage_end"]:
            best[p["vessel_name"]] = f
    out = []
    for name, f in best.items():
        g, p = f["geometry"], f["properties"]
        pts = [g["coordinates"]] if g["type"] == "Point" else g["coordinates"] if g["type"] == "LineString" else g["coordinates"][-1]
        t = iso(p["time_coverage_end"])
        cruise = (p.get("cruise_id") or "").strip()
        track = [(t - 86400 * (1 - k / max(1, len(pts) - 1)), q[1], q[0]) for k, q in enumerate(pts)][::max(1, len(pts) // 4)]
        out.append(fix(name, pts[-1][1], pts[-1][0], t, "IMOS", mission="" if cruise.lower() in ("", "unknown") else f"VOYAGE {cruise}",
                       track=track))
    return out


async def src_whoi(http):
    out = []
    for file, name in (("Atlantis", "Atlantis"), ("Armstrong", "Neil Armstrong")):
        head = b""
        async with http.stream("GET", f"https://www.whoi.edu/cms/maps/{file}.kml", headers=UA, timeout=60) as r:
            r.raise_for_status()
            async for part in r.aiter_bytes():      # the position is the first placemark; the rest is the old track
                head += part
                if len(head) > 6000:
                    break
        m = re.search(rb"<Point>\s*<coordinates>\s*(-?[\d.]+),(-?[\d.]+)", head)
        if m:
            out.append(fix(name, float(m.group(2)), float(m.group(1)), 0, "WHOI"))
    return out


async def src_noc(http):
    r = await http.get("https://www.noc.ac.uk/our-work/ships-and-expeditions", headers=UA, timeout=60)
    m = re.search(r'data-geojson="([^"]+)"', r.raise_for_status().text)
    out = []
    if not m:
        return out
    data = json.loads(html.unescape(m.group(1)))
    for key, name in (("1", "Discovery"), ("2", "James Cook")):
        feats = data.get(key) or {}
        feats = feats.get("features", feats) if isinstance(feats, dict) else feats
        pts = [f for f in feats if isinstance(f, dict) and (f.get("geometry") or {}).get("type") == "Point"]
        if not pts:
            continue
        f = max(pts, key=lambda f: f["properties"].get("created", ""))
        p, (lon, lat) = f["properties"], f["geometry"]["coordinates"][:2]
        t = dt.datetime.strptime(p["created"], "%Y-%m-%d %H:%M:%S").replace(tzinfo=dt.UTC).timestamp()
        words = " ".join(w for w in (p.get("expedition") or "", p.get("status") or "") if w and w.lower() != "none")
        out.append(fix(name, lat, lon, t, "NOC", mission=words))
    return out


async def src_saildrone(http):
    since = (dt.datetime.now(dt.UTC) - dt.timedelta(days=KEEP_DAYS)).strftime("%Y-%m-%dT00:00:00Z")
    rows = await csv_rows(http, erddap(PMEL, "allDatasets", "datasetID,title,maxTime", 'datasetID=~"sd.*"', f"maxTime>={since}"))
    out = []
    for row in rows:
        try:
            data = await csv_rows(http, erddap(PMEL, row["datasetID"], "time,latitude,longitude,speed_over_ground_mean,"
                                               "course_over_ground_mean", "time>=max(time)-6hours"))
        except Exception as exc:
            log.info("saildrone %s: %s", row["datasetID"], type(exc).__name__)
            continue
        data = [d for d in data if d["latitude"] not in ("", "NaN")]
        num = re.match(r"sd(\d+)", row["datasetID"])
        if data and num:
            d = data[-1]
            sp = float(d["speed_over_ground_mean"]) * 1.94384 if d["speed_over_ground_mean"] not in ("", "NaN") else None
            title = re.sub(r"(?i)saildrone|\bsd[ -]?\d+\b|near.real.time|,? *(nrt|data|1.minute|hourly).*$", " ", row["title"])
            out.append(fix(f"Saildrone {num.group(1)}", d["latitude"], d["longitude"], iso(d["time"]), "NOAA PMEL", sp,
                           d["course_over_ground_mean"] if d["course_over_ground_mean"] not in ("", "NaN") else None,
                           mission=title, kind="U", op="SAILDRONE / NOAA PMEL", length=7,
                           purpose="WIND-POWERED, SOLAR SENSORS, NO CREW"))
        await asyncio.sleep(1.5)
    return out


class Gliders:
    """One small query per glider, a few each round; a glider is asked again only when the DAC has newer data."""

    def __init__(self):
        self.seen: dict[str, float] = {}        # dataset -> maxTime already fetched
        self.have: dict[str, dict] = {}

    async def __call__(self, http):
        since = (dt.datetime.now(dt.UTC) - dt.timedelta(days=4)).strftime("%Y-%m-%dT00:00:00Z")
        rows = await csv_rows(http, erddap(DAC, "allDatasets", "datasetID,institution,maxTime", f"maxTime>={since}"))
        todo = [r for r in rows if "delayed" not in r["datasetID"] and iso(r["maxTime"]) > self.seen.get(r["datasetID"], 0) + 5400]
        todo.sort(key=lambda r: self.seen.get(r["datasetID"], 0))
        for row in todo[:14]:
            ds = row["datasetID"]
            try:
                data = await csv_rows(http, erddap(DAC, ds, "time,latitude,longitude", 'orderByMax("time")'))
            except Exception as exc:
                log.info("glider %s: %s", ds, type(exc).__name__)
                self.seen[ds] = time.time()
                continue
            self.seen[ds] = iso(row["maxTime"])
            if data and data[-1]["latitude"] not in ("", "NaN"):
                d, name = data[-1], ds.split("-")[0]
                m = re.search(r"-(\d{4})(\d\d)(\d\d)T", ds)
                since_words = f"AT SEA SINCE {int(m.group(3))} {dt.date(2000, int(m.group(2)), 1):%b} {m.group(1)}".upper() if m else ""
                f = fix(f"Glider {name}", d["latitude"], d["longitude"], iso(d["time"]), "IOOS DAC", mission=since_words, kind="G",
                        op=text(row["institution"], 80)[:26].strip(), length=2, purpose="DIVES AND CLIMBS ON BUOYANCY, NO PROPELLER")
                if f:
                    self.have[f["key"]] = f
            await asyncio.sleep(1.2)
        now = time.time()
        self.have = {k: f for k, f in self.have.items() if now - f["t"] < 5 * 86400}
        return list(self.have.values())


async def falkor_mission(http) -> str:
    r = await http.get("https://schmidtocean.org/wp-json/openvdm/v1/cruises", headers=UA, timeout=90)
    today = dt.datetime.now(dt.UTC).strftime("%y%m%d")
    for c in r.raise_for_status().json():
        m = re.match(r"FKt(\d{6})", c.get("cruise_id") or "")
        if m and m.group(1) <= today:
            return f"{c['cruise_id']} {html.unescape(c.get('title') or '')}"
    return ""


async def r2r_mmsi(http) -> dict[int, dict]:
    """MMSI -> identity for the US academic fleet, from R2R's public vessel table (kept a month in logs/)."""
    try:
        if time.time() - R2R.stat().st_mtime < 30 * 86400:
            return {int(k): v for k, v in json.loads(R2R.read_text(encoding="utf-8")).items()}
    except (OSError, ValueError):
        pass
    out = {}
    try:
        r = await http.get("https://service.rvdata.us/api/vessel/", headers=UA, timeout=120)
        for v in r.raise_for_status().json().get("data", []):
            mmsi = str(v.get("mmsi_number") or "").strip()
            if mmsi.isdigit() and len(mmsi) == 9 and str(v.get("is_active")).lower() in ("1", "true"):
                out[int(mmsi)] = {"name": v.get("name") or v.get("short_name"), "op": v.get("operator_name") or "",
                                  "length": v.get("length")}
        LOGS.mkdir(exist_ok=True)
        R2R.write_text(json.dumps(out), encoding="utf-8")
    except Exception as exc:
        log.info("R2R vessel table: %s", type(exc).__name__)
    return out


async def ais_by_mmsi(fleet: Fleet, mmsis: list[int]):
    """seafeed.ais_loop, but asking for a list of ships anywhere instead of everything in a box."""
    import websockets

    if not ais_key() or not mmsis:
        log.info("no aisstream key or no MMSI list: no AIS")
        return
    wait = 20
    while True:
        try:
            async with websockets.connect(AIS_URL, open_timeout=60, ping_interval=30, max_size=2**20) as ws:
                await ws.send(json.dumps({"APIKey": ais_key(), "FilterMessageTypes": AIS_TYPES,
                                          "BoundingBoxes": [[[-90, -180], [90, 180]]],
                                          "FiltersShipMMSI": [str(m) for m in mmsis[:50]]}))
                log.info("AIS stream connected (%d ships asked for)", min(50, len(mmsis)))
                fleet.connected = True
                started = time.time()
                async for raw in ws:
                    try:
                        m = json.loads(raw)
                        if m.get("error"):
                            log.info("AIS stream refused the subscription")
                            wait = 120
                            break
                        fleet.handle(m)
                    except (ValueError, TypeError, AttributeError):
                        pass
                    if time.time() - started > 120:
                        wait = 20
        except asyncio.CancelledError:
            raise
        except Exception as exc:
            log.info("AIS stream closed (%s)", type(exc).__name__)
        fleet.connected = False
        await asyncio.sleep(wait)
        wait = min(300, wait * 2)


# ---- sea ice ------------------------------------------------------------------------------------------------
def ice_bitmap(png: bytes, south: bool) -> str:
    """NSIDC's daily extent picture (25 km polar stereographic grid, one pixel a cell) -> 40 x 180 bits as hex."""
    import numpy as np
    from PIL import Image

    rgb = np.asarray(Image.open(io.BytesIO(png)).convert("RGB"), dtype=np.int16)
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    white = ((r > 208) & (g > 208) & (b > 208)).astype(np.uint8)
    near = sum(np.roll(np.roll(white, dy, 0), dx, 1) for dy in (-1, 0, 1) for dx in (-1, 0, 1))   # of 9: bridges the graticule
    ox, oy, x0, y0 = (12, 88, 3950.0, 4350.0) if south else (16, 29, 3850.0, 5850.0)
    w, h = (316, 332) if south else (304, 448)
    bits = bytearray(900)
    scale = 6378.273 * (1 + math.sin(math.radians(70)))
    for row in range(40):
        lat = 89.5 - row
        rad = scale * math.tan(math.radians((90 - lat) / 2))
        for col in range(180):
            lon = math.radians(-179 + col * 2 + (0 if south else 45))
            x, y = rad * math.sin(lon), (rad if south else -rad) * math.cos(lon)
            cx, cy = int((x + x0) / 25), int((y0 - y) / 25)
            if 0 <= cx < w and 0 <= cy < h and near[oy + cy, ox + cx] >= 4:
                bits[(row * 180 + col) // 8] |= 1 << ((row * 180 + col) % 8)
    return bits.hex()


def in_ice(bitmaps: dict, lat: float, lon: float) -> bool:
    hexs = bitmaps.get("S" if lat < 0 else "N")
    row, col = int(89.5 - abs(lat) + 0.5), int((lon + 180) / 2) % 180
    if not hexs or not 0 <= row < 40:
        return False
    return bool(bytes.fromhex(hexs)[(row * 180 + col) // 8] >> ((row * 180 + col) % 8) & 1)


async def src_ice(http) -> dict:
    out = {}
    for hemi, letter in (("north", "N"), ("south", "S")):
        base = NSIDC_NORTH.replace("/north/", f"/{hemi}/")
        for back in range(1, 6):
            day = dt.datetime.now(dt.UTC).date() - dt.timedelta(days=back)
            r = await http.get(f"{base}/images/{day.year}/{day:%m_%b}/{letter}_{day:%Y%m%d}_extn_v4.0.png", headers=UA, timeout=60)
            if r.status_code == 200 and len(r.content) > 5000:
                out[letter] = ice_bitmap(r.content, letter == "S")
                break
    return out


# ---- state ----------------------------------------------------------------------------------------------------
class State:
    def __init__(self, http):
        self.http = http
        self.fix: dict[str, dict] = {}
        self.tracks: dict[str, list] = {}
        self.cond: dict[str, dict] = {}
        self.ice: dict[str, str] = {}
        self.argo: list = []
        self.falkor = ""
        self.counts: dict[str, int] = {}
        self.mmsi: dict[int, dict] = {}
        self.ais = Fleet(AIS_CACHE, self.on_ais)
        gliders = Gliders()
        # name, coroutine, seconds between runs
        self.sources = [("awi", src_awi, 1200), ("ifremer", src_ifremer, 1200), ("utm", src_utm, 1200), ("bas", src_bas, 1200),
                        ("okeanos", src_okeanos, 1200), ("noc", src_noc, 7200), ("whoi", src_whoi, 3600),
                        ("aodn", src_aodn, 10800), ("samos", src_samos, 10800), ("saildrone", src_saildrone, 3600),
                        ("gliders", gliders, 1800)]
        self.due = {name: 0.0 for name, _, _ in self.sources} | {"ice": 0.0, "argo": 0.0, "falkor": 0.0, "cond": 0.0}
        try:
            c = json.loads(STATE.read_text(encoding="utf-8"))
            self.fix, self.tracks, self.cond = c.get("fix", {}), c.get("tracks", {}), c.get("cond", {})
            self.ice, self.argo, self.falkor = c.get("ice", {}), c.get("argo", []), c.get("falkor", "")
            gliders.have = {k: f for k, f in self.fix.items() if f.get("kind") == "G"}
            gliders.seen = c.get("gliders_seen", {})
        except (OSError, ValueError):
            pass
        self.gliders = gliders

    def save(self):
        try:
            LOGS.mkdir(exist_ok=True)
            STATE.write_text(json.dumps({"fix": self.fix, "tracks": self.tracks, "cond": self.cond, "ice": self.ice,
                                         "argo": self.argo, "falkor": self.falkor, "gliders_seen": self.gliders.seen}), encoding="utf-8")
        except OSError:
            pass
        self.ais.save()

    def take(self, f: dict | None):
        if not f:
            return
        old = self.fix.get(f["key"])
        if old and old["t"] > f["t"] and f["src"] != old["src"]:
            if f.get("mission") and not old.get("mission"):
                old["mission"] = f["mission"]
            return
        if old and not f.get("mission") and old.get("mission") and old["src"] != f["src"]:
            f["mission"] = old["mission"]
        track = f.pop("track", None)
        self.fix[f["key"]] = f
        tr = self.tracks.setdefault(f["key"], [])
        for t, la, lo in (track or []) + ([(f["t"], f["lat"], f["lon"])] if f["t"] else []):
            if not tr or (t > tr[-1][0] and km(tr[-1][1], tr[-1][2], la, lo) > 8):
                tr.append([round(t), round(la, 2), round(lo - 360 if lo > 180 else lo, 2)])
        now = time.time()
        tr[:] = [p for p in tr if now - p[0] < TRACK_DAYS * 86400]
        while len(tr) > TRACK_PTS:                     # thin the older half
            del tr[1 + (len(tr) // 2) % 2:len(tr) // 2:2]
            if len(tr) > TRACK_PTS:
                del tr[1]

    def on_ais(self, s, *_):
        who = self.mmsi.get(s["mmsi"])
        heard = norm(s.get("name") or "")
        if not who or not heard or not (norm(who["name"]) in heard or heard in norm(who["name"])):
            return                                      # only when the ship says the name we expect
        self.take(fix(who["name"], s["lat"], s["lon"], s["t"], "AIS", s.get("sog"), s.get("cog"), op=text(who.get("op"), 26),
                      length=who.get("length")))

    async def poll(self):
        now = time.time()
        for name, fn, every in self.sources:
            if now < self.due[name]:
                continue
            self.due[name] = now + every
            try:
                got = [f for f in await fn(self.http) if f]
                for f in got:
                    self.take(f)
                self.counts[name] = len(got)
                log.info("%s: %d vessels", name, len(got))
            except Exception as exc:
                self.counts[name] = 0
                self.due[name] = now + min(every, 1800)
                log.info("%s failed: %s", name, type(exc).__name__)
        if now >= self.due["falkor"]:
            self.due["falkor"] = now + 86400
            try:
                self.falkor = await falkor_mission(self.http)
            except Exception as exc:
                log.info("Schmidt cruise list: %s", type(exc).__name__)
        if self.falkor and "falkortoo" in self.fix:
            self.fix["falkortoo"]["mission"] = self.falkor
        if now >= self.due["ice"]:
            self.due["ice"] = now + 12 * 3600
            try:
                self.ice = await src_ice(self.http) or self.ice
            except Exception as exc:
                log.info("NSIDC: %s", type(exc).__name__)
        if now >= self.due["argo"]:
            self.due["argo"] = now + 6 * 3600
            try:
                async with httpx.AsyncClient(timeout=180, headers=UA) as slow:      # a big answer from a slow server
                    rows = await argo_query(slow, ["platform_number,time,latitude,longitude", "time>=now-10days",
                                               'orderByMax("platform_number,time")'])
                cells = {(round(float(r["latitude"])), round(float(r["longitude"]))) for r in rows
                         if r["latitude"] not in ("", "NaN") and r["longitude"] not in ("", "NaN")}
                self.argo = sorted(cells)
                log.info("argo: %d floats in %d cells", len(rows), len(cells))
            except Exception as exc:
                self.due["argo"] = now + 1800
                log.info("Argo: %s", type(exc).__name__)
        cut = now - KEEP_DAYS * 86400
        self.fix = {k: f for k, f in self.fix.items() if f["t"] == 0 or f["t"] > cut}
        self.tracks = {k: v for k, v in self.tracks.items() if k in self.fix}
        if now >= self.due["cond"] or any(k not in self.cond for k in self.fix):
            if now >= self.due["cond"] - 7200 + 600:        # new arrivals wait for at most ten minutes
                self.due["cond"] = now + 7200
                await self.conditions()

    async def conditions(self):
        keys = sorted(self.fix)
        for i in range(0, len(keys), 50):
            part = keys[i:i + 50]
            where = {"latitude": ",".join(f"{self.fix[k]['lat']:.2f}" for k in part),
                     "longitude": ",".join(f"{self.fix[k]['lon']:.2f}" for k in part), "timezone": "UTC"}
            try:
                r = await self.http.get(MARINE, headers=UA, timeout=60, params=where | {
                    "current": "wave_height,wave_period,wave_direction,sea_surface_temperature"})
                sea = r.raise_for_status().json()
                r = await self.http.get(METEO, headers=UA, timeout=60, params=where | {
                    "current": "wind_speed_10m,wind_direction_10m,temperature_2m,cloud_cover", "wind_speed_unit": "kn"})
                met = r.raise_for_status().json()
            except Exception as exc:
                log.info("Open-Meteo: %s", type(exc).__name__)
                return
            sea, met = (sea if isinstance(sea, list) else [sea]), (met if isinstance(met, list) else [met])
            for k, s, m in zip(part, sea, met):
                s, m = s.get("current") or {}, m.get("current") or {}
                self.cond[k] = {"hs": s.get("wave_height"), "per": s.get("wave_period"), "wdir": s.get("wave_direction"),
                                "sst": s.get("sea_surface_temperature"), "wind": m.get("wind_speed_10m"),
                                "wfrom": m.get("wind_direction_10m"), "air": m.get("temperature_2m"), "cloud": m.get("cloud_cover")}
            await asyncio.sleep(1)
        self.cond = {k: v for k, v in self.cond.items() if k in self.fix}
        log.info("conditions for %d vessels", len(self.cond))

    def lines(self) -> list[str]:
        now = time.time()
        out = [f"clock\t{int(now)}"]
        for letter in "NS":
            if self.ice.get(letter):
                out.append(f"ice\t{letter}\t{self.ice[letter]}")
        pts = self.argo[::max(1, math.ceil(len(self.argo) / 1500))]
        for i in range(0, len(pts), 180):
            out.append(("a0" if i == 0 else "a") + "\t" + ";".join(f"{la},{lo}" for la, lo in pts[i:i + 180]))
        out.append("b\tf")
        order = sorted(self.fix.values(), key=lambda f: km(*HOME, f["lat"], f["lon"]))
        for f in order[:220]:
            ident = IDENT.get(f["key"])
            name = text(ident[0] if ident else f["name"], 24)
            op = text(ident[1] if ident else f.get("op") or "", 26)
            kind = f.get("kind") or (ident[2] if ident else "R")
            length = ident[3] if ident else f.get("length") or 0
            try:
                length = int(float(length))
            except (TypeError, ValueError):
                length = 0
            c = self.cond.get(f["key"])

            def n(v, mul=1.0):
                return "" if v is None else str(round(v * mul))
            cond = ":".join([n(c.get("hs"), 10), n(c.get("wind")), n(c.get("wfrom")), n(c.get("sst")), n(c.get("air")),
                             n(c.get("cloud")), n(c.get("per")), n(c.get("wdir"))]) if c else "-"
            out.append("v\t" + "\t".join([
                f["key"][:24], name, kind, str(round(f["lat"] * 1e4)), str(round(f["lon"] * 1e4)), str(int(f["t"])),
                "-1" if f.get("sog") is None else str(round(f["sog"] * 10)), "-1" if f.get("cog") is None else str(round(f["cog"])),
                str(length), "1" if in_ice(self.ice, f["lat"], f["lon"]) else "0", f["src"], op,
                text(ident[4] if ident else "", 20), text(ident[5] if ident else f.get("purpose") or "", 44),
                text(f.get("mission"), 60), cond]))
            tr = self.tracks.get(f["key"]) or []
            if len(tr) > 1:
                out.append(f"t\t{f['key'][:24]}\t" + ";".join(f"{round(p[1] * 100)},{round(p[2] * 100)}" for p in tr[-TRACK_PTS:]))
        out.append("e\tf")
        return out


# ---- maps for fleet_map.h ------------------------------------------------------------------------------------
NE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"
MAP_W, MAP_H = 480, 358
# The projections here must match proj() in fleet.h.
VIEWS = {
    "WORLD": lambda la, lo: ((lo + 180) * 480 / 360, 14 + (84 - la) * 1.95),
    "NATL": lambda la, lo: ((lo + 84) * 6.0, (66.5 - la) * 8.3),
    "GOM": lambda la, lo: ((lo + 72.2) * 46.0, (46.7 - la) * 63.0),
    "ARCTIC": lambda la, lo: (240 + 179 * math.tan(math.radians((90 - la) / 2)) / math.tan(math.radians(21)) * math.sin(math.radians(lo + 70)),
                              179 + 179 * math.tan(math.radians((90 - la) / 2)) / math.tan(math.radians(21)) * math.cos(math.radians(lo + 70))),
    "ANTARCTIC": lambda la, lo: (240 + 179 * math.tan(math.radians((90 + la) / 2)) / math.tan(math.radians(21)) * math.sin(math.radians(lo)),
                                 179 - 179 * math.tan(math.radians((90 + la) / 2)) / math.tan(math.radians(21)) * math.cos(math.radians(lo))),
}


def make_map():
    import numpy as np
    from PIL import Image, ImageDraw

    def land(res, layer="land"):
        path = LOGS / f"ne_{res}_{layer}.geojson"
        if not path.exists():
            with httpx.Client(headers=UA, timeout=180, follow_redirects=True) as h:
                path.write_bytes(h.get(f"{NE}ne_{res}_{layer}.geojson").raise_for_status().content)
        return json.loads(path.read_text(encoding="utf-8"))["features"]

    o = ["// Generated by: uv run python -m sensecap.fleet --make-map", "// Land: Natural Earth (public domain), 1:110m for the world, 1:50m and 1:10m for the closer views.",
         "#pragma once", "#include <cstdint>", "namespace fleet {"]
    for name, fn in VIEWS.items():
        feats = land("110m" if name == "WORLD" else "10m" if name == "GOM" else "50m")
        if name in ("WORLD", "ANTARCTIC"):          # the ice shelves are not sea
            feats = feats + land("50m", "antarctic_ice_shelves_polys")
        ss = 3
        img = Image.new("L", (MAP_W * ss, MAP_H * ss), 0)
        d = ImageDraw.Draw(img)
        for f in feats:
            g = f["geometry"]
            for poly in (g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]]):
                for k, ring in enumerate(poly):
                    if name == "ARCTIC" and max(p[1] for p in ring) < 35 or name == "ANTARCTIC" and min(p[1] for p in ring) > -30:
                        continue
                    pts = []
                    for lo, la in ring:
                        if name == "ARCTIC":
                            la = max(la, 20)
                        elif name == "ANTARCTIC":
                            la = min(la, -15)
                            if la < -89.9:              # Natural Earth closes Antarctica along the bottom edge of the map
                                continue
                        x, y = fn(la, lo)
                        pts.append((max(-3000, min(3000, x * ss)), max(-3000, min(3000, y * ss))))
                    if len(pts) >= 3:
                        d.polygon(pts, fill=0 if k else 1)
        mask = (np.asarray(img, dtype=np.uint8).reshape(MAP_H, ss, MAP_W, ss).sum(axis=(1, 3)) * 2 >= ss * ss).astype(np.uint8)
        o.append(c_array(f"LAND_{name}", rle(mask)))
        Image.fromarray(mask * 255).save(LOGS / f"fleet_mask_{name.lower()}.png")
    o.append("}  // namespace fleet")
    (FIRMWARE / "fleet_map.h").write_text("\n".join(o) + "\n", encoding="utf-8")
    print("fleet_map.h written")


# ---- main loop ------------------------------------------------------------------------------------------
async def run(args):
    async with httpx.AsyncClient(follow_redirects=True) as http:
        state = State(http)
        state.mmsi = await r2r_mmsi(http)
        screen = None if args.print else Screen(args.host, "set_fleet", "sensecap-fleet")
        if screen:
            await screen.start()
        ais = asyncio.create_task(ais_by_mmsi(state.ais, sorted(state.mmsi)))
        started, sent = time.time(), 0.0
        try:
            while True:
                await state.poll()
                if args.once and ais_key() and state.mmsi and time.time() - started < args.wait and not ais.done():
                    await asyncio.sleep(1)
                    continue
                if time.time() - sent >= SEND_EVERY or args.once:
                    sent = time.time()
                    msgs = chunks(state.lines())
                    if screen:
                        for m in msgs:
                            if not await screen.send(m):
                                sent = time.time() - SEND_EVERY + 10      # not connected yet: try again shortly
                                break
                            await asyncio.sleep(0.08)
                    else:
                        print("----", time.strftime("%H:%M:%S"), "AIS connected" if state.ais.connected else "no AIS stream",
                              f"{state.ais.heard} messages", state.counts)
                        print("\n".join(msgs))
                    state.save()
                if args.once:
                    return
                await asyncio.sleep(10)
        finally:
            ais.cancel()
            state.save()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-fleet.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: ask every source once, print, exit")
    ap.add_argument("--wait", type=float, default=45, help="seconds to listen to AIS with --once")
    ap.add_argument("--make-map", action="store_true", help="write firmware/fleet_map.h")
    args = ap.parse_args()
    if args.once:
        args.print = True
    setup_logging("fleet", console=not args.print or args.make_map)
    if args.make_map:
        make_map()
        return
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
