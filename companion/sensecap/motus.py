"""Feeds the Motus firmware (motus.yaml): tagged birds, bats and insects heard by the Motus Wildlife Tracking System's
radio towers, over Maine, the Gulf of Maine and the Maritimes, New England, the Bay of Fundy, Delaware Bay and the
Atlantic flyway.

Motus (motus.org) is run by Birds Canada. Everything here is the public part of it, with no login:

LIVE  The Explore Data dashboard (motus.org/dashboard) reads its tables from a public CDN:
        https://motus.b-cdn.net/data/dashboard/<table>.json?page=N   {"status","page","results":[...]}
          stations          stationID, stationName, latitude, longitude, station_status (2 active, 1 inactive)
          station/recent    stationID, date ("YYYY-MM-DD HH:MM:SS", the station's latest data)
          species           speciesID, english, scientific, group
          projects          projectID, name, shortName
          tagDeployments    tagDeployID, speciesID, projectID, tsStart, deployLatitude/deployLongitude
        https://motus.b-cdn.net/data/binary/tagVisits.bin?maxGapSeconds=86400
          big-endian: int16 n, n x (int32 stationID, float64 lat, float64 lon); then per tag deployment
          int32 tagDeployID, int16 nStations, per station int32 stationID, int16 nTimes, nTimes/2 x (int32 begin,
          int32 end): every (filtered) visit of every tag to every station, the dashboard's "tracks".
      Detections only show up there after Motus has processed the receivers' uploads, which can take from hours
      (internet-connected CTT stations) to weeks (manual uploads, Lotek tags).
ARCHIVE  When the live tables can't be read (in December 2026 the whole Motus website is offline while Birds
      Canada upgrades its security, and those URLs answer 404), the screen shows an archive instead, fetched once
      and kept: the same dashboard tables as the Internet Archive saved them (stations January 2026, station/recent
      July 2025), and the sample tables the dashboard's author published with its source code
      (github.com/leberrigan/motusDashboard, May 2022: species, projects, tag deployments and 75,000 tower-to-tower
      tracks from 2013 to 2022). The screen says ARCHIVE and gives the dates.

Polling: the live tables are tried every 6 hours (tagVisits and station/recent) or every day (the rest); after a
failure, again in 3 hours. Everything is cached in logs/motus_cache/.

Tracks: a tag's visits in time order; two visits at different towers make a hop, drawn as a straight line. As on
the dashboard, hops that imply more than 130 km/h, more than 40 km between overlapping visits, or more than 30
days in between are left out (the visits stay).

Lines sent to the `set_motus` action (tab-separated):
  base / places / view     map views as in fishing.py (view: index, name, miles per pixel x100)
  sel   view               the lines that follow are for this view (clears the previous one)
  win   w  label  dates    windows 0..3: 7 DAYS, 30 DAYS, 12 MONTHS, ALL YEARS, ending at the anchor
  tw    start  x,y,state,last,name;...       towers: state bit 0 active, bit 1 heard something in the last 7 days;
                                             last: month or day of the tower's latest data; x, y may be off
                                             the map for the far end of a track
  an    start  name|class|project|tagged;... animals (class 1..7, see CLASSES)
  hop   start  animal,from,to,level,miles,dur,when;...   level 0 last day, 1 week, 2 month, 3 year, 4 older
  vis   start  tower,animal,level,hop,when;...           detections, newest first (hop -1 if none)
  strip line1  line2  line3                 bottom strip: counts, the latest species, where and when
  info  status  asof                         status LIVE, ARCHIVE, WAITING, NO DATA
The screen's View text sensor reports the region on screen ("v<index>").

Run: uv run python -m sensecap.motus [--host sensecap-motus.local] [--print] [--once] [--view N]
"""
import argparse
import asyncio
import csv
import datetime as dt
import gzip
import io
import json
import logging
import math
import re
import struct
import time

import httpx
import numpy as np

from . import LOGS
from .common import Screen, clean, setup_logging
from .flowmap import View, base_lines, labels, places_line, raster

log = logging.getLogger("sensecap.motus")

UA = "sensecap-motus/0.1"
CDN = "https://motus.b-cdn.net/data/"
LIVE_TABLES = ["stations", "station/recent", "species", "projects", "tagDeployments"]
VISITS_URL = CDN + "binary/tagVisits.bin?maxGapSeconds=86400"
PAGE = 250_000
WB = "http://web.archive.org/web/"
GH = "https://raw.githubusercontent.com/leberrigan/motusDashboard/d8b0ac7395463743d65af91acb112d6a88ba579d/data/"
ARCHIVE = {
    "stations.json": WB + "20260109072341id_/https://motus.b-cdn.net/data/dashboard/stations.json",
    "recent.json": WB + "20250721122210id_/https://motus.b-cdn.net/data/dashboard/station/recent.json",
    "species.csv": GH + "API_species.csv",
    "projects.csv": GH + "API_projects.csv",
    "tags.csv": GH + "API_tag_deployments.csv",
    "tracks.csv": GH + "API_tracks.csv",
    "stationtags.json": WB + "20250721122208id_/https://motus.b-cdn.net/data/dashboard/stationTags.json",
}
CACHE = LOGS / "motus_cache"
FAST, SLOW, RETRY = 6 * 3600, 24 * 3600, 3 * 3600

MAP_H = 420
DAY = 86400
LEVELS = [DAY, 7 * DAY, 30 * DAY, 365 * DAY]          # level k: within LEVELS[k] of the anchor; 4 older
WINDOWS = [("7 DAYS", 1), ("30 DAYS", 2), ("12 MONTHS", 3), ("ALL YEARS", 4)]   # label, highest level shown
MAX_TOWERS, MAX_HOPS, MAX_VIS, MAX_ANIMALS = 900, 700, 900, 500
MAX_KMH, MAX_SIMUL_KM, MAX_GAP = 130, 40, 30 * DAY

CLASSES = ["", "SHOREBIRDS", "SONGBIRDS", "SEABIRDS", "OWLS AND HAWKS", "BATS", "INSECTS", "OTHER"]
_KEYS = {
    1: "SANDPIPER PLOVER KNOT DUNLIN YELLOWLEGS TURNSTONE WHIMBREL CURLEW GODWIT DOWITCHER SANDERLING PHALAROPE "
       "OYSTERCATCHER WILLET KILLDEER WOODCOCK SNIPE STILT AVOCET RUFF SURFBIRD",
    3: "TERN GULL PETREL SHEARWATER PUFFIN GUILLEMOT MURRE RAZORBILL GANNET KITTIWAKE SKIMMER EIDER SCOTER LOON "
       "CORMORANT JAEGER SKUA AUK FULMAR PELICAN ALBATROSS",
    4: "OWL HAWK FALCON KESTREL MERLIN EAGLE OSPREY HARRIER KITE VULTURE GOSHAWK",
    5: "BAT",
    6: "MONARCH DARNER DRAGONFLY BUTTERFLY MOTH BEE SADDLEBAGS GLIDER",
    2: "WARBLER THRUSH SPARROW VIREO FLYCATCHER SWALLOW MARTIN KINGLET WREN BOBOLINK BLACKBIRD GRACKLE ORIOLE "
       "TANAGER GROSBEAK BUNTING FINCH JUNCO TOWHEE CATBIRD MOCKINGBIRD THRASHER VEERY ROBIN BLUEBIRD CHICKADEE "
       "NUTHATCH CREEPER PIPIT LONGSPUR LARK WAXWING STARLING REDSTART OVENBIRD YELLOWTHROAT WATERTHRUSH CHAT "
       "DICKCISSEL MEADOWLARK COWBIRD PEWEE PHOEBE KINGBIRD SHRIKE JAY CROW RAVEN SISKIN REDPOLL CROSSBILL "
       "SNOW BUNTING",
}
KEYWORDS = {c: set(v.split()) for c, v in _KEYS.items()}


def species_class(name: str, group: str = "") -> int:
    g = (group or "").upper()
    if g.startswith("BAT"):
        return 5
    if g in ("ODONATA", "BUTTERFL", "INSECTS", "LEPIDOPT", "INSECT", "MOTHS", "BEES"):
        return 6
    words = set(re.findall(r"[A-Z]+", (name or "").upper()))
    words |= {w[:-1] for w in words if w.endswith("S")}
    for c in (5, 6, 1, 3, 4, 2) if g not in ("BIRDS", "") else (1, 3, 4, 2, 5, 6):
        if words & KEYWORDS[c]:
            return c
    if g in ("MAMMALS",):
        return 7
    return 7


def screen_text(s: str, limit: int = 24) -> str:
    """Upper case with only what pixels.h's font has."""
    s = clean(s, 200).upper()
    s = re.sub(r"[^A-Z0-9 .,:!?\-+/'%()#]", " ", s)
    s = re.sub(r"\s+", " ", s).strip()
    return s[:limit].rstrip()


def km(lat1, lon1, lat2, lon2):
    p1, p2 = math.radians(lat1), math.radians(lat2)
    a = math.sin((p2 - p1) / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(math.radians(lon2 - lon1) / 2) ** 2
    return 12742 * math.asin(min(1.0, math.sqrt(a)))


# ---- regions ----------------------------------------------------------------------------------------
def _v(name, lat, lon, half, places=None):
    return View(name, lat, lon, half, 480, MAP_H, places)


ME_PLACES = [("PORTLAND", 43.661, -70.255), ("BANGOR", 44.801, -68.778), ("AUGUSTA", 44.311, -69.780),
             ("BAR HARBOR", 44.388, -68.204), ("ROCKLAND", 44.104, -69.109), ("MACHIAS", 44.715, -67.461),
             ("PRESQUE ISLE", 46.681, -68.016), ("MOOSEHEAD", 45.66, -69.70), ("RANGELEY", 44.966, -70.643),
             ("MILLINOCKET", 45.657, -68.710), ("FORT KENT", 47.258, -68.589)]
GOM_PLACES = [("PORTLAND", 43.661, -70.255), ("HALIFAX", 44.649, -63.575), ("SAINT JOHN", 45.273, -66.063),
              ("BOSTON", 42.360, -71.059), ("BANGOR", 44.801, -68.778), ("YARMOUTH", 43.837, -66.117),
              ("MONCTON", 46.088, -64.778), ("CHARLOTTETOWN", 46.238, -63.131), ("SABLE ISLAND", 43.93, -59.91),
              ("SYDNEY", 46.136, -60.194), ("FREDERICTON", 45.964, -66.643)]
NE_PLACES = [("PORTLAND", 43.661, -70.255), ("BOSTON", 42.360, -71.059), ("PROVIDENCE", 41.824, -71.413),
             ("HARTFORD", 41.764, -72.685), ("BURLINGTON", 44.476, -73.212), ("CONCORD", 43.208, -71.538),
             ("BANGOR", 44.801, -68.778), ("ALBANY", 42.653, -73.757), ("NANTUCKET", 41.283, -70.099),
             ("BAR HARBOR", 44.388, -68.204), ("MONTPELIER", 44.260, -72.575), ("NEW YORK", 40.713, -74.006)]
FUNDY_PLACES = [("SAINT JOHN", 45.273, -66.063), ("MONCTON", 46.088, -64.778), ("WOLFVILLE", 45.091, -64.364),
                ("DIGBY", 44.622, -65.758), ("GRAND MANAN", 44.69, -66.82), ("TRURO", 45.365, -63.280),
                ("SACKVILLE", 45.896, -64.368), ("ALMA", 45.600, -64.948), ("EASTPORT", 44.906, -66.990),
                ("PARRSBORO", 45.405, -64.326)]
DEL_PLACES = [("CAPE MAY", 38.935, -74.906), ("LEWES", 38.774, -75.139), ("DOVER", 39.158, -75.524),
              ("WILMINGTON", 39.739, -75.540), ("ATLANTIC CITY", 39.364, -74.423), ("MILLVILLE", 39.402, -75.039),
              ("REHOBOTH", 38.721, -75.076), ("PHILADELPHIA", 39.952, -75.165)]
FLYWAY_PLACES = [("PORTLAND", 43.661, -70.255), ("HALIFAX", 44.649, -63.575), ("NEW YORK", 40.713, -74.006),
                 ("CAPE HATTERAS", 35.25, -75.53), ("JACKSONVILLE", 30.33, -81.66), ("CHARLESTON", 32.78, -79.93),
                 ("WASHINGTON", 38.907, -77.037), ("BERMUDA", 32.30, -64.78), ("MIAMI", 25.76, -80.19),
                 ("QUEBEC CITY", 46.814, -71.208)]
VIEWS = [
    _v("MAINE", 45.25, -69.10, 190, ME_PLACES),
    _v("GULF OF MAINE", 44.40, -65.60, 330, GOM_PLACES),
    _v("NEW ENGLAND", 43.20, -71.20, 250, NE_PLACES),
    _v("BAY OF FUNDY", 45.15, -65.10, 95, FUNDY_PLACES),
    _v("DELAWARE BAY", 39.15, -75.05, 55, DEL_PLACES),
    _v("ATLANTIC FLYWAY", 36.60, -72.50, 880, FLYWAY_PLACES),
]
TAKEN = [(0, 0, 250, 50), (250, 0, 230, 64), (0, MAP_H - 26, 480, 26)]


# ---- data ------------------------------------------------------------------------------------------
class Data:
    """Everything the views are made from, from either source."""

    def __init__(self, mode: str):
        self.mode = mode                      # "live" or "archive"
        self.stations: dict[int, tuple[str, float, float, int]] = {}    # id: name, lat, lon, status
        self.recent: dict[int, int] = {}                                 # id: unix time of latest data
        self.species: dict[int, tuple[str, int]] = {}                    # id: name, class
        self.projects: dict[int, str] = {}
        self.tags: dict[int, tuple[int, int, float, float, int]] = {}    # tagDeployID: species, project, lat, lon, ts
        self.visits = np.zeros((0, 4), dtype=np.int64)                   # tag, station, begin, end
        self.hops = np.zeros((0, 6), dtype=np.int64)                     # tag, from, to, depart, arrive, metres
        self.asof = ""
        self.stations_asof = ""

    def build_hops(self):
        """Keeps the tags of a known species (the rest are mostly test tags and beacons), then makes the hops."""
        known = [t for t, v in self.tags.items() if v[0] in self.species]
        if len(self.visits):
            self.visits = self.visits[np.isin(self.visits[:, 0], known)]
        self.hops = make_hops(self.visits, self.stations)


def make_hops(visits: np.ndarray, stations: dict) -> np.ndarray:
    """Hops between consecutive visits of each tag at different stations, filtered as the dashboard does."""
    if not len(visits):
        return np.zeros((0, 6), dtype=np.int64)
    order = np.lexsort((visits[:, 3], visits[:, 2], visits[:, 0]))
    v = visits[order]
    out = []
    for i in range(1, len(v)):
        a, b = v[i - 1], v[i]
        if a[0] != b[0] or a[1] == b[1]:
            continue
        sa, sb = stations.get(int(a[1])), stations.get(int(b[1]))
        if not sa or not sb:
            continue
        d = km(sa[1], sa[2], sb[1], sb[2])
        gap = int(b[2] - a[3])
        if gap <= 0:
            if d > MAX_SIMUL_KM:
                continue
        elif d / (gap / 3600) > MAX_KMH and d > MAX_SIMUL_KM:
            continue
        if gap > MAX_GAP or d < 3:
            continue
        out.append((a[0], a[1], b[1], a[3], b[2], int(d * 1000)))
    return np.array(out, dtype=np.int64).reshape(-1, 6)


def parse_visits_bin(buf: bytes) -> tuple[dict[int, tuple[float, float]], np.ndarray]:
    """tagVisits.bin (see the module notes): station positions and visits (tag, station, begin, end)."""
    i = 0
    (n,) = struct.unpack_from(">h", buf, i)
    i += 2
    pos = {}
    for _ in range(n):
        sid, la, lo = struct.unpack_from(">idd", buf, i)
        i += 20
        pos[sid] = (la, lo)
    rows = []
    end = len(buf)
    while i + 6 <= end:
        tag, ns = struct.unpack_from(">ih", buf, i)
        i += 6
        for _ in range(ns):
            sid, nt = struct.unpack_from(">ih", buf, i)
            i += 6
            k = nt // 2
            if k:
                t = np.frombuffer(buf, dtype=">i4", count=2 * k, offset=i).reshape(k, 2)
                for b0, b1 in t:
                    rows.append((tag, sid, int(b0), int(b1)))
            i += 8 * k
    return pos, np.array(rows, dtype=np.int64).reshape(-1, 4)


def _unix(s) -> int:
    try:
        return int(dt.datetime.strptime(str(s)[:19], "%Y-%m-%d %H:%M:%S").replace(tzinfo=dt.timezone.utc).timestamp())
    except ValueError:
        return 0


def _num(x, cast=float, default=None):
    try:
        if x in (None, "", "NULL", "NA"):
            return default
        return cast(float(x)) if cast is int else cast(x)
    except (TypeError, ValueError):
        return default


def read_stations(rows: list) -> dict:
    out = {}
    for r in rows:
        la, lo, sid = _num(r.get("latitude")), _num(r.get("longitude")), _num(r.get("stationID"), int)
        if la is None or lo is None or sid is None:
            continue
        out[sid] = (screen_text(r.get("stationName") or f"STATION {sid}", 22), la, lo,
                    _num(r.get("station_status"), int, 1))
    return out


def read_species(rows: list) -> dict:
    out = {}
    for r in rows:
        sid = _num(r.get("speciesID"), int)
        if sid is None:
            continue
        name = r.get("english") or r.get("scientific") or ""
        name = re.sub(r"\s*\(.*?\)", "", name)          # "Savannah Sparrow (Ipswich)" -> "Savannah Sparrow"
        if "/" in name:                                   # "Leach's/Townsend's/Ainley's Storm-Petrel" -> the first
            parts = name.split("/")
            name = parts[0] if " " in parts[0] else f"{parts[0]} {parts[-1].split()[-1]}"
        out[sid] = (screen_text(name, 30) or "UNKNOWN SPECIES", species_class(name, r.get("group") or ""))
    return out


def read_projects(rows: list) -> dict:
    out = {}
    for r in rows:
        pid = _num(r.get("projectID"), int)
        if pid is not None:
            out[pid] = screen_text(r.get("name") or r.get("shortName") or f"PROJECT {pid}", 40)
    return out


def read_tags(rows: list) -> dict:
    out = {}
    for r in rows:
        tid = _num(r.get("tagDeployID"), int)
        if tid is None:
            continue
        la = _num(r.get("deployLatitude", r.get("lat")))
        lo = _num(r.get("deployLongitude", r.get("lon")))
        out[tid] = (_num(r.get("speciesID"), int, 0), _num(r.get("projectID"), int, 0),
                    la if la is not None else float("nan"), lo if lo is not None else float("nan"),
                    _num(r.get("tsStart"), int, 0))
    return out


def merge_visits(v: np.ndarray, gap: int = DAY) -> np.ndarray:
    """Joins a tag's back-to-back visits to the same station (less than `gap` apart) into one."""
    if not len(v):
        return v
    v = v[np.lexsort((v[:, 3], v[:, 2], v[:, 0]))]
    out = [list(v[0])]
    for r in v[1:]:
        o = out[-1]
        if r[0] == o[0] and r[1] == o[1] and r[2] - o[3] <= gap:
            o[3] = max(o[3], r[3])
        else:
            out.append(list(r))
    return np.array(out, dtype=np.int64).reshape(-1, 4)


def archive_visits(rows: list) -> np.ndarray:
    """The 2022 sample tracks (tagDeployId, ts1, ts2, station1, station2) as visits at both ends."""
    out = set()
    for r in rows:
        tag, t1, t2 = _num(r.get("tagDeployId"), int), _num(r.get("ts1"), int), _num(r.get("ts2"), int)
        s1, s2 = _num(r.get("station1"), int), _num(r.get("station2"), int)
        if None in (tag, t1, t2, s1, s2):
            continue
        out.add((tag, s1, t1, t1))
        out.add((tag, s2, t2, t2))
    return merge_visits(np.array(sorted(out), dtype=np.int64).reshape(-1, 4))


def _json_results(raw: bytes) -> list:
    if raw[:2] == b"\x1f\x8b":
        raw = gzip.decompress(raw)
    js = json.loads(raw)
    if isinstance(js, dict):
        if js.get("status") not in (None, "success"):
            raise ValueError(f"status {js.get('status')}")
        return js.get("results") or []
    return js


def _csv_rows(raw: bytes) -> list:
    return list(csv.DictReader(io.StringIO(raw.decode("utf-8", "replace"))))


def month_label(t: int) -> str:
    return dt.datetime.fromtimestamp(t, dt.timezone.utc).strftime("%b %Y").upper() if t else ""


def load_archive(files: dict[str, bytes]) -> Data:
    d = Data("archive")
    d.stations = read_stations(_json_results(files["stations.json"]))
    d.recent = {int(r["stationID"]): _unix(r.get("date")) for r in _json_results(files["recent.json"])
                if r.get("stationID") is not None}
    d.species = read_species(_csv_rows(files["species.csv"]))
    d.projects = read_projects(_csv_rows(files["projects.csv"]))
    d.tags = read_tags(_csv_rows(files["tags.csv"]))
    for r in _json_results(files["stationtags.json"]):     # species of tags deployed after the 2022 sample
        t, sp = _num(r.get("tag_deploy_id"), int), _num(r.get("species_id"), int)
        if t is not None and sp and t not in d.tags:
            d.tags[t] = (sp, 0, float("nan"), float("nan"), 0)
    d.visits = archive_visits(_csv_rows(files["tracks.csv"]))
    d.build_hops()
    last = int(d.visits[:, 3].max()) if len(d.visits) else 0
    d.asof = f"TRACKS TO {month_label(last)}"
    d.stations_asof = "TOWERS JAN 2026"
    return d


def load_live(tables: dict[str, list], visits_bin: bytes) -> Data:
    d = Data("live")
    d.stations = read_stations(tables["stations"])
    d.recent = {int(r["stationID"]): _unix(r.get("date")) for r in tables["station/recent"]
                if r.get("stationID") is not None}
    d.species = read_species(tables["species"])
    d.projects = read_projects(tables["projects"])
    d.tags = read_tags(tables["tagDeployments"])
    pos, d.visits = parse_visits_bin(visits_bin)
    for sid, (la, lo) in pos.items():                    # stations the table lacks still get a place
        if sid not in d.stations:
            d.stations[sid] = (f"STATION {sid}", la, lo, 1)
    d.build_hops()
    d.asof = "MOTUS"
    return d


# ---- the lines for one view ------------------------------------------------------------------------
def fmt_when(t: int, live: bool, now: float) -> str:
    x = dt.datetime.fromtimestamp(t)
    if live and now - t < 300 * DAY:
        return f"{x.strftime('%b').upper()} {x.day} {x.strftime('%H:%M')}"
    return f"{x.strftime('%b').upper()} {x.day} {x.year}"


def fmt_dur(s: int) -> str:
    if s < 3600:
        return f"{max(1, round(s / 60))} MIN"
    if s < 2 * DAY:
        return f"{round(s / 3600)} H"
    return f"{round(s / DAY)} DAYS"


def date_range(a: int, b: int) -> str:
    fa, fb = dt.datetime.fromtimestamp(a), dt.datetime.fromtimestamp(b)
    m = lambda x: x.strftime("%b").upper()
    if fa.year != fb.year:
        return f"{m(fa)} {fa.year} - {m(fb)} {fb.year}"
    if fa.month == fb.month:
        return f"{m(fa)} {fa.day} - {fb.day} {fb.year}"
    return f"{m(fa)} {fa.day} - {m(fb)} {fb.day} {fb.year}"


def level_of(t: int, anchor: int) -> int:
    age = anchor - t
    for k, span in enumerate(LEVELS):
        if age <= span:
            return k
    return 4


def _items(tag: str, items: list[str], per: int = 150) -> list[str]:
    return [f"{tag}\t{i}\t" + ";".join(items[i:i + per]) for i in range(0, len(items), per)] if items else []


def spread(rows: list, cap: int, recent) -> list:
    """Newest first: the recent rows (up to most of `cap`), then older ones picked evenly through the years so the
    ALL YEARS window shows the whole record."""
    new = [r for r in rows if recent(r)][: cap * 2 // 3]
    old = [r for r in rows if not recent(r)]
    room = cap - len(new)
    if len(old) > room > 0:
        step = len(old) / room
        old = [old[int(i * step)] for i in range(room)]
    return new + old[:max(0, room)]


def last_label(t: int, live: bool, now: float) -> str:
    if not t:
        return ""
    x = dt.datetime.fromtimestamp(t)
    if live and now - t < 300 * DAY:
        return f"{x.strftime('%b').upper()} {x.day}"
    return f"{x.strftime('%b').upper()} {x.year}"


def view_lines(d: Data, v: int, now: float | None = None) -> list[str]:
    now = time.time() if now is None else now
    view = VIEWS[v]
    live = d.mode == "live"
    pad = 8

    def xy(sid):
        s = d.stations[sid]
        x, y = view.px(s[1], s[2])
        return int(round(x)), int(round(y))

    def on_map(x, y):
        return -pad <= x < 480 + pad and -pad <= y < MAP_H + pad

    inview = {sid for sid in d.stations if on_map(*xy(sid))}
    vis = d.visits[np.isin(d.visits[:, 1], list(inview))] if len(d.visits) and inview else d.visits[:0]
    anchor = int(now) if live else (int(vis[:, 3].max()) if len(vis) else int(now))

    # hops that touch the map: an end on it, or a line crossing it
    hops = []
    s, w, n, e = view.bbox(pad=20)
    for h in d.hops:
        a, b = int(h[1]), int(h[2])
        if a in inview or b in inview:
            hops.append(h)
            continue
        la1, lo1, la2, lo2 = d.stations[a][1], d.stations[a][2], d.stations[b][1], d.stations[b][2]
        if min(la1, la2) < n and max(la1, la2) > s and min(lo1, lo2) < e and max(lo1, lo2) > w:
            if any(s < la1 + (la2 - la1) * f < n and w < lo1 + (lo2 - lo1) * f < e for f in np.linspace(0, 1, 17)):
                hops.append(h)
    hops.sort(key=lambda h: -int(h[4]))
    hops = spread(hops, MAX_HOPS, lambda h: level_of(int(h[4]), anchor) <= 3)
    vis_rows = spread(sorted(vis.tolist(), key=lambda r: -r[3]), MAX_VIS, lambda r: level_of(r[3], anchor) <= 3)

    # towers: those on the map (active first), then the far ends of hops
    recent_at = {int(r[1]) for r in vis_rows if level_of(r[3], anchor) <= 1}
    on = sorted(inview, key=lambda sid: (d.stations[sid][3] != 2, sid not in recent_at, sid))
    need = {int(h[1]) for h in hops} | {int(h[2]) for h in hops} | {int(r[1]) for r in vis_rows}
    towers = [sid for sid in on if sid in need] + [sid for sid in on if sid not in need]
    towers = towers[:MAX_TOWERS]
    towers += sorted(need - set(towers))
    tix = {sid: i for i, sid in enumerate(towers)}

    # animals
    tags_used = []
    seen = set()
    for t in [int(h[0]) for h in hops] + [int(r[0]) for r in vis_rows]:
        if t not in seen:
            seen.add(t)
            tags_used.append(t)
    tags_used = tags_used[:MAX_ANIMALS]
    aix = {t: i for i, t in enumerate(tags_used)}

    def animal_item(t):
        sp, pr, la, lo, ts = d.tags.get(t, (0, 0, float("nan"), float("nan"), 0))
        name, cls = d.species.get(sp, ("UNKNOWN SPECIES", 7))
        proj = d.projects.get(pr, f"PROJECT {pr}" if pr else "")
        tagged = ""
        if not math.isnan(la) and not math.isnan(lo):
            tagged = f"{abs(la):.1f}{'N' if la >= 0 else 'S'} {abs(lo):.1f}{'W' if lo < 0 else 'E'}"
        if ts:
            tagged = (month_label(ts) + "  " + tagged).strip()
        return f"{name}|{cls}|{proj[:40]}|{tagged}".replace(";", ",")

    out = [f"sel\t{v}"]
    for wi, (label, top) in enumerate(WINDOWS):
        if top < 4:
            a = anchor - LEVELS[top]
        else:
            a = min([int(r[2]) for r in vis_rows] + [anchor])
        out.append(f"win\t{wi}\t{label}\t{date_range(a, anchor)}")
    tw_items = []
    for sid in towers:
        name, la, lo, st = d.stations[sid]
        x, y = xy(sid)
        x, y = max(-9999, min(9999, x)), max(-9999, min(9999, y))
        state = (1 if st == 2 else 0) | (2 if sid in recent_at else 0)
        tw_items.append(f"{x},{y},{state},{last_label(d.recent.get(sid, 0), live, now)},{name.replace(';', ',')}")
    out += _items("tw", tw_items)
    out += _items("an", [animal_item(t) for t in tags_used])
    hop_items, hop_key = [], {}
    for h in hops:
        t, a, b, t0, t1, m = (int(x) for x in h)
        if t not in aix or a not in tix or b not in tix:
            continue
        hop_key[(t, b, t1)] = len(hop_items)
        hop_items.append(f"{aix[t]},{tix[a]},{tix[b]},{level_of(t1, anchor)},{round(m / 1609.34)},"
                         f"{fmt_dur(max(0, t1 - t0))},{fmt_when(t1, live, now)}")
    out += _items("hop", hop_items)
    vis_items = []
    for t, sid, t0, t1 in vis_rows:
        if t not in aix or sid not in tix:
            continue
        hk = hop_key.get((t, sid, t0), -1)
        vis_items.append(f"{tix[sid]},{aix[t]},{level_of(t1, anchor)},{hk},{fmt_when(t1, live, now)}")
    out += _items("vis", vis_items)
    out.append("strip\t" + "\t".join(strip_lines(d, vis_rows, anchor, live, now)))
    return out


def strip_lines(d: Data, vis_rows: list, anchor: int, live: bool, now: float) -> tuple[str, str, str]:
    day = sum(1 for r in vis_rows if anchor - r[3] <= DAY)
    week = sum(1 for r in vis_rows if anchor - r[3] <= 7 * DAY)
    line1 = f"LAST DAY {day}   LAST WEEK {week}" if live else \
        f"DAY {day}  WEEK {week}  TO {fmt_when(anchor, False, now)}"
    if not vis_rows:
        return line1, "NO DETECTIONS", ""
    t, sid, t0, t1 = vis_rows[0]
    sp = d.tags.get(t, (0,))[0]
    name, cls = d.species.get(sp, ("UNKNOWN SPECIES", 7))
    return line1, f"{cls}|{name}", f"{d.stations[sid][0]}  {fmt_when(t1, live, now)}"


def static_lines() -> list[str]:
    out = []
    for i, v in enumerate(VIEWS):
        out += base_lines(i, raster(v))
        out.append(places_line(i, labels(v, list(TAKEN), home="PORTLAND")))
        out.append(f"view\t{i}\t{v.name}\t{round(100 / v.k)}")
    return out


# ---- fetching and caching --------------------------------------------------------------------------
class Store:
    def __init__(self):
        CACHE.mkdir(parents=True, exist_ok=True)
        (CACHE / "archive").mkdir(exist_ok=True)
        self.data: Data | None = None
        self.state = self._load_state()
        self.version = 0

    def _load_state(self) -> dict:
        try:
            return json.loads((CACHE / "state.json").read_text())
        except (OSError, ValueError):
            return {}

    def _save_state(self):
        (CACHE / "state.json").write_text(json.dumps(self.state))

    async def _get(self, http, url: str, timeout: float = 120) -> bytes:
        r = await http.get(url, timeout=timeout, follow_redirects=True)
        r.raise_for_status()
        return r.content

    async def _table(self, http, table: str) -> list:
        rows, page = [], 1
        while True:
            res = _json_results(await self._get(http, f"{CDN}dashboard/{table}.json?page={page}"))
            rows += res
            if len(res) < PAGE:
                return rows
            page += 1

    def live_due(self) -> bool:
        st = self.state
        if time.time() - st.get("live_tried", 0) < (RETRY if st.get("live_failed") else 0):
            return False
        return time.time() - st.get("live_ok", 0) > FAST

    async def refresh_live(self, http) -> bool:
        self.state["live_tried"] = time.time()
        try:
            slow = time.time() - self.state.get("tables_ok", 0) > SLOW or not (CACHE / "live_tables.json.gz").exists()
            tables = {}
            if not slow:
                tables = json.loads(gzip.decompress((CACHE / "live_tables.json.gz").read_bytes()))
            for t in LIVE_TABLES if slow else ["station/recent"]:
                tables[t] = await self._table(http, t)
            vb = await self._get(http, VISITS_URL, timeout=300)
            d = await asyncio.to_thread(load_live, tables, vb)
            if not d.stations or not len(d.visits):
                raise ValueError("empty tables")
            (CACHE / "live_tables.json.gz").write_bytes(gzip.compress(json.dumps(tables).encode()))
            (CACHE / "live_visits.bin").write_bytes(vb)
            now = time.time()
            self.state.update(live_ok=now, live_failed=False, **({"tables_ok": now} if slow else {}))
            self._save_state()
            self.data, self.version = d, self.version + 1
            log.info("Motus live: %d stations, %d visits, %d hops", len(d.stations), len(d.visits), len(d.hops))
            return True
        except Exception as exc:
            self.state["live_failed"] = True
            self._save_state()
            log.info("Motus dashboard data not available: %s", str(exc)[:160])
            return False

    def load_cached_live(self) -> bool:
        try:
            if time.time() - self.state.get("live_ok", 0) > 14 * DAY:
                return False
            tables = json.loads(gzip.decompress((CACHE / "live_tables.json.gz").read_bytes()))
            d = load_live(tables, (CACHE / "live_visits.bin").read_bytes())
        except (OSError, ValueError, KeyError, struct.error):
            return False
        self.data, self.version = d, self.version + 1
        return True

    async def ensure_archive(self, http) -> bool:
        files = {}
        for name, url in ARCHIVE.items():
            p = CACHE / "archive" / name
            if not p.exists():
                try:
                    p.write_bytes(await self._get(http, url, timeout=300))
                    await asyncio.sleep(2)                                   # gentle on the archive
                except Exception as exc:
                    log.info("archive %s not available: %s", name, str(exc)[:160])
                    return False
            files[name] = p.read_bytes()
        try:
            d = await asyncio.to_thread(load_archive, files)
        except Exception as exc:
            log.info("archive unreadable: %s", str(exc)[:160])
            return False
        self.data, self.version = d, self.version + 1
        log.info("Motus archive: %d stations, %d visits, %d hops", len(d.stations), len(d.visits), len(d.hops))
        return True


def status(store: Store) -> tuple[str, str]:
    d = store.data
    if not d:
        return "WAITING", ""
    if d.mode == "live":
        return "LIVE", ""
    return "ARCHIVE", d.asof


class MotusScreen(Screen):
    def __init__(self, *a):
        super().__init__(*a)
        self.fresh = False
        self.shown = 0
        self.changed = asyncio.Event()

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        k = next((e.key for e in entities if isinstance(e, TextSensorInfo) and e.object_id == "view"), None)

        def on_state(st):
            if isinstance(st, TextSensorState) and st.key == k and not st.missing_state:
                try:
                    v = int(st.state.lstrip("v"))
                except ValueError:
                    return
                if 0 <= v < len(VIEWS) and v != self.shown:
                    self.shown = v
                    log.info("on screen: %s", VIEWS[v].name)
                    self.changed.set()

        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else f" (no {self.action} action: other firmware?)")
        self.connected.set()
        self.fresh = True
        self.changed.set()


async def run(args):
    screen = None if args.print else MotusScreen(args.host, "set_motus", "sensecap-motus")
    if screen:
        await screen.start()
    store = Store()
    static = await asyncio.to_thread(static_lines)
    sent: tuple | None = None
    async with httpx.AsyncClient(headers={"User-Agent": UA}) as http:
        await asyncio.to_thread(store.load_cached_live)
        while True:
            if store.live_due():
                await store.refresh_live(http)
            if store.data is None:
                await store.ensure_archive(http)
            st, asof = status(store)
            info = f"info\t{st}\t{asof}"
            shown = screen.shown if screen else args.view
            if not screen:
                lines = static + (view_lines(store.data, shown) if store.data else []) + [info]
                for ln in lines:
                    print(ln if len(ln) <= 160 else f"{ln[:160]}...   [{len(ln)} chars]")
                print(f"largest {max(len(x) for x in lines)} chars, {len(lines)} lines, "
                      f"{sum(len(x) for x in lines if not x.startswith('base'))} chars besides the maps")
                if args.once:
                    return
                await asyncio.sleep(3600)
                continue
            if screen.service:
                if screen.fresh:
                    screen.fresh, sent = False, None
                    for ln in static:
                        await screen.send(ln)
                        await asyncio.sleep(0.15)
                key_now = (shown, store.version)
                if store.data and key_now != sent:
                    for ln in await asyncio.to_thread(view_lines, store.data, shown):
                        await screen.send(ln)
                        await asyncio.sleep(0.05)
                    sent = key_now
                await screen.send(info)
            screen.changed.clear()
            waiter = asyncio.ensure_future(screen.changed.wait())
            await asyncio.wait([waiter], timeout=600)
            waiter.cancel()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-motus.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--view", type=int, default=0, help="with --print: the region")
    args = ap.parse_args()
    setup_logging("motus", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
