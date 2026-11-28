"""Feeds the Race Tracker firmware (racetracker.yaml): whatever long race is on right now.

A small framework: every race is a Source. A source knows its schedule (name, dates, course) and, when it
has a public feed, returns the fleet with positions and standings. The screen always gets the live races,
then the next ones to start (countdown), then the most recent finished one (podium).

Sources
  YB        YB Tracking race viewer (yb.tl), the tracker used by most ocean races and rallies. Reads the
            same public JSON the web viewer loads: /JSON/<race>/RaceSetup (fleet, course), /JSON/<race>/
            leaderboard (rank, distance to finish, 24 h run) and /API3/Race/<race>/GetPositions?n=1
            (latest fix). No key. YB publishes no API terms; race data belongs to each organiser. Polled
            every 15 minutes at most, for personal display only.
  Iditarod  iditarod.com/race/<year>/standings/ (public checkpoint standings table). Mushers are placed at
            their last checkpoint (coordinates approximate); between checkpoints the place is an estimate.
  Schedule  A race with no usable public feed: name, start, course outline only (countdown on the screen).
            Sydney Hobart, The Ocean Race, Yukon Quest and the Tour de France are schedule-only: their
            trackers are proprietary (Geovoile / own viewers / ASO live timing) with terms that forbid reuse.
  Weather   Open-Meteo forecast + marine API at the leader's position (CC BY 4.0, non-commercial use).
  Sun, Moon computed here (buoys.py).
Add more YB races without editing code: logs/racetracker_races.json = ["slug", ...].

Messages to the `set_racetracker` action (tab-separated lines; empty field = missing; several messages):
  now   unix
  races id,id,...                 the races on the screen, in order
  race  id name kind(S sail, M mushing, C cycling) state(L live, U upcoming, F finished) start_unix end_unix
        total(nm, or miles for M/C) source age_min when_text place_text
  win   id lat0 lat1 lon0 lon1 lat0 lat1 lon0 lon1     course window, then fleet window (lon may pass 180)
  crs   id "lat,lon lat,lon ..."
  wx    id wind_kt wind_dir gust_kt wave_m wave_s wave_dir temp_c cloud_pct wcode vis_km sun_el moon_el
        moon_phase where_text
  pod   id place name detail
  cmp   id index rank short full boat flag lat lon sog cog to_go gap run24 status(R racing, F finished,
        X retired, S resting) age_min note
  end   id count

Run: uv run python -m sensecap.racetracker [--host sensecap-racetracker.local] [--print] [--once]
     uv run python -m sensecap.racetracker --make-map > ../firmware/racetracker_map.h
"""
import argparse
import asyncio
import html
import json
import logging
import math
import re
import time
from datetime import datetime, timezone

import httpx

from . import LOGS
from .buoys import moon_pos, sun_pos
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.racetracker")

UA = {"User-Agent": "sensecap-racetracker/0.1"}
YB = "https://yb.tl"
METEO = "https://api.open-meteo.com/v1/forecast"
MARINE = "https://marine-api.open-meteo.com/v1/marine"
CACHE = LOGS / "racetracker_cache.json"
EXTRA = LOGS / "racetracker_races.json"
LIVE_EVERY, IDLE_EVERY, SETUP_EVERY, WX_EVERY, SEND_EVERY = 900.0, 6 * 3600.0, 6 * 3600.0, 1800.0, 60.0
MAX_COMPS, MAX_RACES, CHUNK = 120, 6, 12
NM = 1852.0


def utc(y, mo, d, h=0, mi=0) -> float:
    return datetime(y, mo, d, h, mi, tzinfo=timezone.utc).timestamp()


def num(v):
    try:
        f = float(v)
    except (TypeError, ValueError):
        return None
    return None if math.isnan(f) else f


def f(v, nd=1) -> str:
    return "" if v is None else f"{v:.{nd}f}"


def gc_nm(a_lat, a_lon, b_lat, b_lon) -> float:
    p1, p2 = math.radians(a_lat), math.radians(b_lat)
    h = math.sin((p2 - p1) / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(math.radians(b_lon - a_lon) / 2) ** 2
    return 2 * 3440.065 * math.asin(min(1.0, math.sqrt(h)))


def bearing(a_lat, a_lon, b_lat, b_lon) -> float:
    p1, p2, dl = math.radians(a_lat), math.radians(b_lat), math.radians(b_lon - a_lon)
    return math.degrees(math.atan2(math.sin(dl) * math.cos(p2),
                                   math.cos(p1) * math.sin(p2) - math.sin(p1) * math.cos(p2) * math.cos(dl))) % 360


def short_name(name: str, person: bool, limit: int = 14) -> str:
    n = clean(name, 60).upper()
    n = re.sub(r"\s*\(.*?\)", "", n).strip()
    if person:
        parts = n.split()
        if len(parts) >= 2:
            n = f"{parts[0][0]}. {' '.join(parts[1:])}"
            if len(n) > limit:
                n = f"{parts[0][0]}. {parts[-1]}"
    return n[:limit].rstrip()


# ---- where on Earth -----------------------------------------------------------------------------------
LANDMARKS = [
    ("CAPE FINISTERRE", 42.9, -9.3), ("THE CANARY ISLANDS", 28.1, -15.4), ("CAPE VERDE", 16.0, -24.0),
    ("THE AZORES", 38.5, -28.0), ("MADEIRA", 32.7, -17.0), ("BERMUDA", 32.3, -64.8), ("ST LUCIA", 14.0, -61.0),
    ("ANTIGUA", 17.1, -61.8), ("GRENADA", 12.1, -61.7), ("BARBADOS", 13.1, -59.6), ("RECIFE", -8.1, -34.9),
    ("ST HELENA", -15.9, -5.7), ("TRISTAN DA CUNHA", -37.1, -12.3), ("CAPE TOWN", -33.9, 18.4),
    ("THE CAPE OF GOOD HOPE", -34.4, 18.5), ("CAPE AGULHAS", -34.8, 20.0), ("THE CROZET ISLANDS", -46.4, 51.8),
    ("THE KERGUELEN ISLANDS", -49.3, 69.5), ("ST PAUL ISLAND", -38.7, 77.5), ("MAURITIUS", -20.2, 57.5),
    ("CAPE LEEUWIN", -34.4, 115.1), ("HOBART", -42.9, 147.3), ("SYDNEY", -33.9, 151.2),
    ("STEWART ISLAND", -47.0, 167.8), ("AUCKLAND", -36.8, 174.8), ("THE CHATHAM ISLANDS", -44.0, -176.5),
    ("POINT NEMO", -48.9, -123.4), ("TAHITI", -17.7, -149.4), ("EASTER ISLAND", -27.1, -109.4),
    ("CAPE HORN", -56.0, -67.3), ("THE FALKLAND ISLANDS", -51.7, -59.0), ("RIO DE JANEIRO", -22.9, -43.2),
    ("HAWAII", 21.3, -157.9), ("SAN FRANCISCO", 37.8, -122.5), ("NEWPORT", 41.5, -71.3), ("HALIFAX", 44.6, -63.6),
    ("NEWFOUNDLAND", 47.6, -52.7), ("ICELAND", 64.1, -21.9), ("THE FASTNET ROCK", 51.4, -9.6),
    ("LAND'S END", 50.1, -5.7), ("USHANT", 48.5, -5.1), ("GIBRALTAR", 36.1, -5.4), ("MALTA", 35.9, 14.5),
    ("LES SABLES D'OLONNE", 46.5, -1.8), ("PUERTO RICO", 18.4, -66.1), ("PANAMA", 9.0, -79.5),
]
BOXES = [       # name, lat0, lat1, lon0, lon1 (first match wins)
    ("CARIBBEAN SEA", 9, 22, -89, -61.5), ("MEDITERRANEAN", 30, 46, -5.5, 36), ("BAY OF BISCAY", 43.3, 48.5, -10, -1),
    ("TASMAN SEA", -47, -30, 147, 172), ("BASS STRAIT", -41, -38, 143.5, 149), ("GULF OF MEXICO", 18, 31, -98, -81),
    ("NORTH SEA", 51, 61, -3, 9), ("ENGLISH CHANNEL", 48.5, 51, -6, 2),
]
ROSE = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"]


def ocean(lat: float, lon: float) -> str:
    for name, a, b, c, d in BOXES:
        if a <= lat <= b and c <= lon <= d:
            return name
    if lat < -40:
        return "SOUTHERN OCEAN"
    if -70 <= lon < 20 or (lat > 0 and -100 < lon < -70) or (lat > 30 and 20 <= lon < 30):
        return "NORTH ATLANTIC" if lat >= 0 else "SOUTH ATLANTIC"
    if 20 <= lon < 120 and lat < 30 or (120 <= lon < 147 and lat < -10):
        return "INDIAN OCEAN"
    return "NORTH PACIFIC" if lat >= 0 else "SOUTH PACIFIC"


def near(lat: float, lon: float) -> str:
    return min(LANDMARKS, key=lambda m: gc_nm(lat, lon, m[1], m[2]))[0].removeprefix("THE ")


def where(lat: float, lon: float) -> str:
    name, la, lo = min(LANDMARKS, key=lambda m: gc_nm(lat, lon, m[1], m[2]))
    d = gc_nm(lat, lon, la, lo)
    if d < 25:
        return f"{ocean(lat, lon)}, OFF {name}"
    return f"{ocean(lat, lon)}, {round(d, -1 if d > 100 else 0):,.0f} NM {ROSE[int((bearing(la, lo, lat, lon) + 22.5) // 45) % 8]} OF {name}"


# ---- sources ------------------------------------------------------------------------------------------
class Source:
    """One race. Subclasses fill self.race (see blank()) in fetch(); the base class is schedule-only."""
    feed = "SCHEDULE"

    def __init__(self, rid, name, kind, start, end, total, when, place, course):
        self.id, self.name, self.kind, self.start, self.end = rid, name, kind, start, end
        self.total, self.when, self.place, self.course = total, when, place, course
        self.race = None
        self.fetched = 0.0

    def blank(self) -> dict:
        now = time.time()
        return {"id": self.id, "name": self.name, "kind": self.kind, "start": self.start, "end": self.end,
                "state": "U" if now < self.start else "F" if now > self.end else "L", "total": self.total,
                "when": self.when, "place": self.place, "course": self.course, "comps": [], "podium": [],
                "src": self.feed, "at": now}

    def due(self, now: float) -> bool:
        live = self.race and self.race["state"] == "L"
        soon = self.race and self.race["state"] == "U" and self.start - now < 86400
        return now - self.fetched > (LIVE_EVERY if live or soon else IDLE_EVERY)

    async def fetch(self, http: httpx.AsyncClient):
        self.race = self.blank()
        if self.race["state"] == "L":       # under way, but nothing public to read
            self.race["src"] = "NO FEED"


class YBSource(Source):
    feed = "YB"

    def __init__(self, slug: str, name: str = "", person: bool = False, kind: str = "S"):
        super().__init__(slug, name or slug.upper(), kind, 0, 0, None, "", "", [])
        self.slug, self.person, self.setup, self.setup_at, self.known = slug, person, None, 0.0, False

    async def get(self, http, path):
        r = await http.get(f"{YB}{path}", headers=UA, timeout=40)
        r.raise_for_status()
        return json.loads(r.content.decode("utf-8", "replace"))

    async def fetch(self, http):
        now = time.time()
        if not self.setup or now - self.setup_at > SETUP_EVERY:
            try:
                self.setup = await self.get(http, f"/JSON/{self.slug}/RaceSetup")
                self.setup_at, self.known = now, True
            except (httpx.HTTPError, ValueError) as exc:
                if not self.setup:
                    log.info("yb %s: not published (%s)", self.slug, type(exc).__name__)
                    self.race = None
                    return
        s = self.setup
        self.start, self.end = float(s.get("start") or 0), float(s.get("stop") or 0)
        if not self.name or self.name == self.slug.upper():
            self.name = clean(s.get("title") or self.slug, 26).upper()
        nodes = [(n["lat"], n["lon"]) for n in (s.get("course") or {}).get("nodes") or []]
        step = max(1, math.ceil(len(nodes) / 90))
        self.course = nodes[::step] + ([nodes[-1]] if nodes and (len(nodes) - 1) % step else [])
        dist = (s.get("course") or {}).get("distance")
        self.total = dist / 1.852 if dist else None
        race = self.blank()
        if nodes:
            a, b = nodes[0], nodes[-1]
            race["place"] = f"{near(*a)} TO {near(*b)}" if gc_nm(*a, *b) > 60 else f"AROUND THE WORLD, {near(*a)}"
        race["when"] = datetime.fromtimestamp(self.start, timezone.utc).strftime("%d %b %Y").upper().lstrip("0")
        if race["state"] == "U" and self.start - now > 86400:
            self.race = race
            return
        try:
            board = await self.get(http, f"/JSON/{self.slug}/leaderboard")
            await asyncio.sleep(1.5)
            pos = await self.get(http, f"/API3/Race/{self.slug}/GetPositions?n=1")
        except (httpx.HTTPError, ValueError) as exc:
            log.info("yb %s: %s", self.slug, exc)
            if self.race:
                return
            board, pos = {"tags": []}, {"teams": []}
        tags = {t["id"]: t.get("name", "") for t in s.get("tags") or []}
        main = max((t for t in board.get("tags", []) if "previous" not in tags.get(t["id"], "").lower()),
                   key=lambda t: len(t.get("teams") or []), default={"teams": []})
        teams = {t["id"]: t for t in s.get("teams") or []}
        fix = {t["marker"]: (t.get("positions") or [None])[0] for t in pos.get("teams", [])}
        comps = []
        for row in main.get("teams") or []:
            t, p = teams.get(row["id"]), fix.get(row["id"])
            if not t or not p:
                continue
            person = self.person or not t.get("captain")
            boat = t.get("owner") if person else t.get("model")
            status = "F" if row.get("finished") else "R" if (row.get("status") or t.get("status")) == "RACING" and row.get("started", True) else "X"
            el = next((row[k] for k in ("elapsedFormatted", "eElapsedRFormatted", "cElapsedFormatted")
                       if row.get(k) and row[k] != "-"), "") if status == "F" else ""
            comps.append({"rank": row.get("rankR") or 999, "short": short_name(t["name"], person),
                          "full": clean(t["name"], 28).upper(), "boat": clean(boat or t.get("model") or "", 24).upper(),
                          "flag": clean(t.get("flag") or "", 3).upper(), "lat": p["latitude"], "lon": p["longitude"],
                          "sog": num(p.get("sogKnots")), "cog": num(p.get("cog")),
                          "dtf": row["dtf"] / NM if row.get("dtf") is not None else num(p.get("dtfNm")),
                          "d24": row["d24"] / NM if row.get("d24") else None, "status": status,
                          "age": (now - p["gpsAtMillis"] / 1000) / 60, "note": clean(el, 14).upper()})
        order = {"F": 0, "R": 1, "X": 2}
        comps.sort(key=lambda c: (order[c["status"]], c["rank"] if c["status"] != "X" else 0,
                                  c["dtf"] if c["dtf"] is not None else 9e9))
        racing = [c for c in comps if c["status"] == "R"]
        if race["state"] == "L" and comps and not racing and any(c["status"] == "F" for c in comps):
            race["state"] = "F"
        lead = comps[0]["dtf"] if comps and comps[0]["dtf"] is not None else None
        for i, c in enumerate(comps):
            c["rank"] = i + 1 if c["status"] != "X" else 0
            c["gap"] = c["dtf"] - lead if lead is not None and c["dtf"] is not None and c["status"] == "R" and i else None
        race["comps"] = comps
        race["podium"] = [(i + 1, c["short"], c["note"] or c["boat"]) for i, c in enumerate(comps[:3]) if c["status"] == "F"]
        self.race = race


# Iditarod checkpoints: name, lat, lon, trail mile (approximate). Odd years run the southern route.
IDITAROD_HEAD = [("WILLOW", 61.75, -150.05, 0), ("YENTNA", 61.73, -150.68, 42), ("SKWENTNA", 61.96, -151.19, 72),
                 ("FINGER LAKE", 61.99, -152.67, 112), ("RAINY PASS", 62.09, -152.72, 142), ("ROHN", 62.29, -153.37, 177),
                 ("NIKOLAI", 63.01, -154.37, 252), ("MCGRATH", 62.95, -155.59, 300), ("TAKOTNA", 62.99, -156.06, 318),
                 ("OPHIR", 63.14, -156.52, 341)]
IDITAROD_NORTH = [("CRIPPLE", 63.70, -156.95, 414), ("RUBY", 64.74, -155.49, 484), ("GALENA", 64.74, -156.93, 534),
                  ("NULATO", 64.72, -158.10, 571), ("KALTAG", 64.33, -158.72, 618)]
IDITAROD_SOUTH = [("IDITAROD", 62.54, -158.09, 421), ("SHAGELUK", 62.68, -159.56, 476), ("ANVIK", 62.65, -160.21, 501),
                  ("GRAYLING", 62.90, -160.07, 519), ("EAGLE ISLAND", 63.63, -159.40, 581), ("KALTAG", 64.33, -158.72, 641)]
IDITAROD_COAST = [("UNALAKLEET", 63.87, -160.79, 85), ("SHAKTOOLIK", 64.33, -161.15, 125), ("KOYUK", 64.93, -161.16, 175),
                  ("ELIM", 64.62, -162.26, 223), ("GOLOVIN", 64.54, -163.03, 251), ("WHITE MOUNTAIN", 64.68, -163.41, 269),
                  ("SAFETY", 64.47, -164.63, 324), ("NOME", 64.50, -165.41, 346)]


def cells(row: str) -> list[str]:
    return [html.unescape(re.sub(r"<[^>]+>", "", c)).strip() for c in re.findall(r"<t[dh].*?</t[dh]>", row, re.S)]


class IditarodSource(Source):
    feed = "IDITAROD.COM"

    def __init__(self, year: int, start: float):
        mid = IDITAROD_SOUTH if year % 2 else IDITAROD_NORTH
        self.cps = IDITAROD_HEAD + mid + [(n, la, lo, mid[-1][3] + m) for n, la, lo, m in IDITAROD_COAST]
        super().__init__(f"iditarod{year}", f"IDITAROD {year}", "M", start, start + 16 * 86400, self.cps[-1][3],
                         datetime.fromtimestamp(start, timezone.utc).strftime("%d %b %Y").upper().lstrip("0"),
                         "WILLOW TO NOME, ALASKA", [(la, lo) for _, la, lo, _ in self.cps])
        self.year = year

    def cp(self, name: str):
        key = re.sub(r"[^A-Z]", "", name.upper())
        return next((c for c in self.cps if re.sub(r"[^A-Z]", "", c[0]) == key), None)

    async def fetch(self, http):
        race = self.blank()
        if race["state"] == "U":
            self.race = race
            return
        try:
            r = await http.get(f"https://iditarod.com/race/{self.year}/standings/", headers=UA, timeout=40,
                               follow_redirects=True)
            r.raise_for_status()
        except httpx.HTTPError as exc:
            log.info("iditarod %d: %s", self.year, exc)
            if not self.race:
                self.race = race
            return
        now, comps, done = time.time(), [], 0
        for table in re.findall(r"<table.*?</table>", r.text, re.S):
            rows = [cells(x) for x in re.findall(r"<tr.*?</tr>", table, re.S)]
            if not rows or "Musher" not in rows[0]:
                continue
            final = "Total Race Time" in rows[0]
            if final and done:               # a second finishers table is another class (expedition)
                continue
            for c in rows[2:]:
                if len(c) < 6 or not c[1]:
                    continue
                name = re.sub(r"\s*\(r\)", "", c[1])
                cp = self.cp(c[3]) or self.cps[0]
                status = "F" if final else "X" if c[-1] in ("Scratched", "Withdrawn", "Disqualified") else "R"
                lat, lon, mile, note, sog = cp[1], cp[2], cp[3], cp[0], None
                if final:
                    note = re.sub(r"(\d+)d (\d+)h (\d+)m.*", r"\1D \2H \3M", c[6])
                    sog, done = num(c[7]), done + 1
                elif status == "R":
                    out = c[6] if len(c) > 6 else ""
                    if out:                      # on the trail: estimated toward the next checkpoint
                        i = self.cps.index(cp)
                        nxt = self.cps[min(i + 1, len(self.cps) - 1)]
                        try:
                            t = datetime.strptime(f"{self.year}/{out}", "%Y/%m/%d %H:%M:%S").replace(
                                tzinfo=timezone.utc).timestamp() + 9 * 3600
                        except ValueError:
                            t = now
                        leg = max(1.0, nxt[3] - cp[3])
                        k = max(0.0, min(0.95, (now - t) / 3600 * 6.5 / leg))
                        lat, lon, mile = lat + (nxt[1] - lat) * k, lon + (nxt[2] - lon) * k, mile + leg * k
                        note, sog = f">{nxt[0]}"[:14], 6.5
                    else:
                        status = "S"
                comps.append({"rank": int(c[0]) if c[0].isdigit() else 0, "short": short_name(name, True),
                              "full": clean(name, 28).upper(), "boat": f"BIB {c[2]}", "flag": "", "lat": lat, "lon": lon,
                              "sog": sog, "cog": None, "dtf": self.total - mile, "d24": None, "status": status,
                              "age": None, "note": note, "dogs": c[5]})
        order = {"F": 0, "R": 1, "S": 1, "X": 2}
        comps.sort(key=lambda c: (order[c["status"]], c["rank"] or 999, c["dtf"]))
        lead = comps[0]["dtf"] if comps else None
        for i, c in enumerate(comps):
            c["rank"] = i + 1 if c["status"] != "X" else 0
            c["gap"] = c["dtf"] - lead if i and c["status"] in "RS" else None
            if c.get("dogs"):
                c["boat"] += f"  {c['dogs']} DOGS"
        if comps and all(c["status"] in "FX" for c in comps):
            race["state"] = "F"
        race["comps"] = comps
        race["podium"] = [(i + 1, c["short"], c["note"]) for i, c in enumerate(comps[:3]) if c["status"] == "F"]
        self.race = race


def sources() -> list[Source]:
    out: list[Source] = [
        YBSource("ggr2026", "GOLDEN GLOBE RACE", person=True),
        YBSource("arc2026", "ARC 2026"),
        YBSource("arcplus2026", "ARC+ 2026"),
        # published by YB shortly before each start; skipped until then
        YBSource("c6002027", "CARIBBEAN 600"), YBSource("fastnet2027", "ROLEX FASTNET RACE"),
        YBSource("arc2027", "ARC 2027"), YBSource("nb2028", "NEWPORT BERMUDA"),
        IditarodSource(2026, utc(2026, 3, 8, 23)),
        IditarodSource(2027, utc(2027, 3, 7, 23)),
        Source("hobart2026", "SYDNEY HOBART", "S", utc(2026, 12, 26, 2), utc(2026, 12, 31, 12), 628, "26 DEC 2026",
               "SYDNEY TO HOBART", [(-33.86, 151.30), (-35.5, 150.9), (-37.5, 150.4), (-39.5, 149.6), (-41.5, 148.7),
                                    (-43.25, 148.05), (-43.2, 147.6), (-42.89, 147.34)]),
        Source("oceanrace2027", "THE OCEAN RACE", "S", utc(2027, 1, 17, 13), utc(2027, 2, 24), 14000, "17 JAN 2027",
               "LEG 1 ALICANTE TO AUCKLAND", [(38.34, -0.48), (36.0, -5.6), (30, -15), (15, -27), (0, -28), (-20, -30),
                                              (-36, -15), (-42, 15), (-45, 50), (-47, 90), (-48, 130), (-47, 160),
                                              (-36, 176), (-36.84, 174.77)]),
        Source("yukonquest2027", "YUKON QUEST", "M", utc(2027, 2, 6, 19), utc(2027, 2, 13), 450, "6 FEB 2027",
               "WHITEHORSE TO DAWSON CITY", [(60.72, -135.05), (61.48, -135.78), (62.10, -136.29), (62.82, -136.58),
                                             (63.35, -137.4), (64.06, -139.43)]),
        Source("tdf2027", "TOUR DE FRANCE", "C", utc(2027, 7, 2, 11), utc(2027, 7, 25, 18), 2100, "2 JUL 2027",
               "EDINBURGH TO PARIS", [(55.95, -3.19), (54.89, -2.93), (53.41, -2.98), (51.48, -3.18), (50.9, 1.4),
                                      (48.86, 2.35)]),
    ]
    try:
        have = {s.id for s in out}
        out += [YBSource(str(x)) for x in json.loads(EXTRA.read_text(encoding="utf-8")) if str(x) not in have]
    except (OSError, ValueError):
        pass
    return out


# ---- weather at the leader -----------------------------------------------------------------------------
async def weather(http: httpx.AsyncClient, lat: float, lon: float, sea: bool) -> dict:
    out = {}
    try:
        r = await http.get(METEO, headers=UA, timeout=30, params={
            "latitude": f"{lat:.2f}", "longitude": f"{lon:.2f}", "wind_speed_unit": "kn",
            "current": "temperature_2m,wind_speed_10m,wind_direction_10m,wind_gusts_10m,cloud_cover,weather_code,visibility"})
        c = r.json()["current"]
        out = {"wind": num(c.get("wind_speed_10m")), "wdir": num(c.get("wind_direction_10m")),
               "gust": num(c.get("wind_gusts_10m")), "temp": num(c.get("temperature_2m")),
               "cloud": num(c.get("cloud_cover")), "wcode": num(c.get("weather_code")),
               "vis": (num(c.get("visibility")) or 0) / 1000 or None}
        if sea:
            r = await http.get(MARINE, headers=UA, timeout=30, params={
                "latitude": f"{lat:.2f}", "longitude": f"{lon:.2f}", "current": "wave_height,wave_period,wave_direction"})
            c = r.json()["current"]
            out.update(wave=num(c.get("wave_height")), wper=num(c.get("wave_period")), wvdir=num(c.get("wave_direction")))
    except (httpx.HTTPError, KeyError, ValueError) as exc:
        log.info("weather: %s", exc)
    return out


# ---- the feed ------------------------------------------------------------------------------------------
class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http, self.sources, self.wx = http, sources(), {}
        try:
            self.saved = json.loads(CACHE.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            self.saved = {}

    async def poll(self, force: bool = False):
        now, changed = time.time(), False
        for s in self.sources:
            if not (force or s.due(now)):
                continue
            s.fetched = now
            try:
                await s.fetch(self.http)
            except Exception as exc:        # one bad source must not stop the others
                log.warning("%s: %s", s.id, exc)
            if s.race is None and s.id in self.saved and isinstance(s, YBSource) and s.known:
                s.race = self.saved[s.id]
            changed = True
            await asyncio.sleep(1.0 if s.feed != "SCHEDULE" else 0)
        for r in self.shown():
            lead = next((c for c in r["comps"] if c["status"] in "RS"), None)
            w = self.wx.get(r["id"])
            if r["state"] == "L" and lead and (not w or now - w["at"] > WX_EVERY):
                w = await weather(self.http, lead["lat"], lead["lon"], r["kind"] == "S")
                w.update(at=now, lat=lead["lat"], lon=lead["lon"])
                self.wx[r["id"]] = w
        if changed:
            LOGS.mkdir(exist_ok=True)
            CACHE.write_text(json.dumps({s.id: s.race for s in self.sources if s.race}), encoding="utf-8")

    def shown(self) -> list[dict]:
        rs = [s.race for s in self.sources if s.race]
        live = sorted((r for r in rs if r["state"] == "L"), key=lambda r: (not r["comps"], r["start"]))
        nxt = sorted((r for r in rs if r["state"] == "U"), key=lambda r: r["start"])
        past = sorted((r for r in rs if r["state"] == "F" and r["podium"]), key=lambda r: -r["end"])
        live = live[:MAX_RACES - 2]
        return live + nxt[:max(1, MAX_RACES - 1 - len(live))][:3] + past[:1]


def window(pts: list[tuple[float, float]], ref_lon: float, pad: float, min_span: float):
    if not pts:
        return None
    lons = [ref_lon + ((lo - ref_lon + 540) % 360 - 180) for _, lo in pts]
    lats = [la for la, _ in pts]
    la0, la1, lo0, lo1 = min(lats), max(lats), min(lons), max(lons)
    if lo1 - lo0 > 300:
        mid = 180.0 if abs(ref_lon) > 150 else 0.0
        return max(-72.0, la0 - 8), min(72.0, la1 + 8), mid - 180, mid + 180
    k = max(0.3, math.cos(math.radians((la0 + la1) / 2)))
    span_la, span_lo = max(la1 - la0, min_span), max(lo1 - lo0, min_span / k)
    cla, clo = (la0 + la1) / 2, (lo0 + lo1) / 2
    return (max(-88.0, cla - span_la / 2 * (1 + pad)), min(88.0, cla + span_la / 2 * (1 + pad)),
            clo - span_lo / 2 * (1 + pad), clo + span_lo / 2 * (1 + pad))


def build(feed: Feed) -> tuple[list[str], list[dict]]:
    now = time.time()
    races = feed.shown()
    msgs = [f"now\t{now:.0f}\nraces\t{','.join(r['id'] for r in races)}"]
    for r in races:
        comps = r["comps"][:MAX_COMPS]
        active = [c for c in comps if c["status"] in "RS"] or comps
        ref = active[0]["lon"] if active else (r["course"][0][1] if r["course"] else 0.0)
        cw = window(r["course"] + [(c["lat"], c["lon"]) for c in active], ref, 0.16, 2.0) or (-60, 60, -180, 180)
        fw = window([(c["lat"], c["lon"]) for c in active], ref, 0.30, 3.0 if r["kind"] == "S" else 1.0) or cw
        lines = ["\t".join(["race", r["id"], r["name"], r["kind"], r["state"], f"{r['start']:.0f}", f"{r['end']:.0f}",
                            f(r["total"], 0), r["src"], f((now - r["at"]) / 60, 0), r["when"], clean(r["place"], 38)]),
                 "\t".join(["win", r["id"]] + [f(v, 2) for v in cw + fw]),
                 "\t".join(["crs", r["id"], " ".join(f"{la:.2f},{lo:.2f}" for la, lo in r["course"])])]
        w = feed.wx.get(r["id"])
        if w and r["state"] == "L":
            sun_el, _ = sun_pos(now, w["lat"], w["lon"])
            moon_el, _, phase = moon_pos(now, w["lat"], w["lon"])
            if r["kind"] == "S":
                place = where(w["lat"], w["lon"])
            else:
                lead = active[0]
                place = f"{'AT ' if lead['status'] == 'S' else ''}{lead['note']}, ALASKA"
            lines.append("\t".join(["wx", r["id"], f(w.get("wind"), 0), f(w.get("wdir"), 0), f(w.get("gust"), 0),
                                    f(w.get("wave")), f(w.get("wper")), f(w.get("wvdir"), 0), f(w.get("temp")),
                                    f(w.get("cloud"), 0), f(w.get("wcode"), 0), f(w.get("vis"), 0), f(sun_el),
                                    f(moon_el), f(phase, 3), clean(place, 60)]))
        for place, name, detail in r["podium"]:
            lines.append("\t".join(["pod", r["id"], str(place), name, detail]))
        msgs.append("\n".join(lines))
        for i in range(0, len(comps), CHUNK):
            msgs.append("\n".join("\t".join(
                ["cmp", r["id"], str(i + k), str(c["rank"]), c["short"], c["full"], c["boat"], c["flag"],
                 f(c["lat"], 3), f(c["lon"], 3), f(c["sog"]), f(c["cog"], 0), f(c["dtf"]), f(c["gap"]), f(c["d24"], 0),
                 c["status"], f(None if c["age"] is None else c["age"] + (now - r["at"]) / 60, 0), c["note"]])
                for k, c in enumerate(comps[i:i + CHUNK])))
        msgs.append(f"end\t{r['id']}\t{len(comps)}")
    return msgs, races


# ---- land mask for racetracker_map.h -------------------------------------------------------------------
def make_map():
    """Prints LAND[]: a 2160x1080 equirectangular bit mask from Natural Earth 1:50m land (public domain)."""
    from PIL import Image, ImageDraw
    W, H, base = 2160, 1080, LOGS / "basemap"
    url = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"

    def load(name):
        p = base / name
        if not p.exists():
            base.mkdir(parents=True, exist_ok=True)
            p.write_bytes(httpx.get(url + name, headers=UA, timeout=120).content)
        return json.loads(p.read_text(encoding="utf-8"))

    img = Image.new("1", (W, H), 0)
    d = ImageDraw.Draw(img)

    def polys(fc):
        for ft in fc["features"]:
            g = ft["geometry"]
            for poly in (g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]]):
                yield ft, poly

    def xy(ring):
        return [((lo + 180) / 360 * W, (90 - la) / 180 * H) for lo, la in ring]

    for _, poly in polys(load("ne_50m_land.geojson")):
        d.polygon(xy(poly[0]), fill=1)
        for hole in poly[1:]:
            d.polygon(xy(hole), fill=0)
    for ft, poly in polys(load("ne_50m_lakes.geojson")):
        if (ft["properties"].get("scalerank") or 9) <= 1:
            d.polygon(xy(poly[0]), fill=0)
    data = img.tobytes()
    print("#pragma once")
    print("// Natural Earth 1:50m land minus the largest lakes (public domain); 2160x1080 bits, MSB first,")
    print("// row 0 at 90 N, column 0 at 180 W. Made by: python -m sensecap.racetracker --make-map")
    print(f"static const int LAND_W = {W}, LAND_H = {H};")
    print(f"static const uint8_t LAND[{len(data)}] = {{")
    for i in range(0, len(data), 40):
        print(",".join(str(b) for b in data[i:i + 40]) + ",")
    print("};")


# ---- main loop -----------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_racetracker", "sensecap-racetracker")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        await feed.poll(force=True)
        last_sent = 0.0
        while True:
            await feed.poll()
            if time.time() - last_sent >= SEND_EVERY:
                msgs, races = build(feed)
                if screen:
                    ok = True
                    for m in msgs:
                        ok = ok and await screen.send(m)
                    if ok:
                        last_sent = time.time()
                        log.info("sent %s", ", ".join(f"{r['id']}:{r['state']}:{len(r['comps'])}" for r in races))
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print("\n====\n".join(msgs))
                    last_sent = time.time()
                    if args.once:
                        return
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-racetracker.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="print the land mask for firmware/racetracker_map.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("racetracker", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
