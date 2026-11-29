"""Feeds the Atlantic Crossing firmware (atlantic.yaml): the airliners crossing the North Atlantic right now.

Aircraft: adsb.fi open data (https://opendata.adsb.fi/api/v2/lat/<lat>/lon/<lon>/dist/<nm>, no key, at most
250 nm a query and one query a second). The ocean is covered by a ring of 250 nm circles over the gateways
(Maine to Labrador, Iceland, Ireland to Iberia, the Azores) and a few over the open ocean, one query every
5 s, so the whole set comes round about every 70 s. Volunteer receivers do not reach mid-ocean: an aircraft
last seen heading out is carried along its great circle (towards its destination when the route is known,
else along its last track) at its last ground speed and marked as estimated until it is heard again or the
estimate reaches land. Nothing is shown that was not actually heard on the way out.
Routes and airlines: adsbdb.com by callsign, through the same cached lookup planes.py uses
(own cache logs/atlantic_lookup.json, seeded from the Plane Spotter one).
Tracks: the day's NAT track message from the FAA's public NOTAM page when it can be read; otherwise one
typical corridor each way, sent marked TYPICAL.
Jet stream: Open-Meteo forecast API, 250 hPa wind on a 5 degree grid, every 3 h (free, no key, CC BY 4.0).

Messages to the `set_atlantic` action are tab-separated lines in chunks of about 3 kB; sets start with
`b <kind>` and end with `e <kind>`: p planes, n strip notes, k tracks, w wind, h the 24 h history.
  clock unix_time utc_offset_s
  p  hex callsign airline type orig orig_name dest dest_name lat lon track gs_kt alt_ft est(0/1) unseen_min
     water_min eta_min eta_place tail_kt dir(E/W) ocean(0/1)
  n  kind hex title detail right
  k  letter dir(E/W) kind(TODAY/TYPICAL) lat,lon;lat,lon;...
  w  lat0 lon0 step n_lat n_lon | wr speed:from_deg,...        (one wr line per latitude, south first)
  h  last_bin_unix bin_s | hr east,west;east,west;...           (oldest first; -1 = not recorded)

Run: uv run python -m sensecap.atlantic [--host sensecap-atlantic.local] [--print] [--once]
     uv run python -m sensecap.atlantic --make-map   (rewrites firmware/atlantic_map.h; Natural Earth land)
"""
import argparse
import asyncio
import json
import logging
import math
import re
import time

import httpx

from . import FIRMWARE, LOGS
from . import planes
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.atlantic")
UA = {"User-Agent": "sensecap-atlantic/0.1"}
ADSBFI = "https://opendata.adsb.fi/api/v2/lat/{}/lon/{}/dist/250"
NAT_URL = "https://www.notams.faa.gov/common/nat.html"
METEO = "https://api.open-meteo.com/v1/forecast"
STATE, TIDE, LOOKUP = LOGS / "atlantic_state.json", LOGS / "atlantic_tide.json", LOGS / "atlantic_lookup.json"
QUERY_EVERY, SEND_EVERY, CHUNK, BIN = 5.0, 60.0, 3000, 600
# query circles: the gateways every round, one of the open-ocean ones each round
GATES = [(44.5, -66.5), (46.5, -59.5), (48.5, -54.0), (52.5, -57.0), (42.0, -62.0), (64.0, -22.0), (53.0, -11.0),
         (57.5, -9.5), (49.0, -9.0), (44.5, -10.5), (38.5, -28.0), (41.0, -70.0), (51.5, -3.0)]
OPEN = [(50.0, -30.0), (55.0, -38.0), (45.0, -42.0), (50.0, -45.0), (55.0, -22.0), (47.0, -20.0), (60.5, -44.0)]
BOX = (36.0, 68.0, -74.0, 1.0)
AIRLINES = {"BAW": "BRITISH AIRWAYS", "AAL": "AMERICAN", "UAL": "UNITED", "DAL": "DELTA", "VIR": "VIRGIN ATLANTIC",
            "AFR": "AIR FRANCE", "DLH": "LUFTHANSA", "KLM": "KLM", "EIN": "AER LINGUS", "ACA": "AIR CANADA",
            "ICE": "ICELANDAIR", "SAS": "SAS", "IBE": "IBERIA", "TAP": "TAP", "SWR": "SWISS", "FDX": "FEDEX",
            "UPS": "UPS", "JBU": "JETBLUE", "WJA": "WESTJET", "TSC": "AIR TRANSAT", "AUA": "AUSTRIAN",
            "BEL": "BRUSSELS", "FIN": "FINNAIR", "THY": "TURKISH", "UAE": "EMIRATES", "QTR": "QATAR",
            "ETD": "ETIHAD", "AIC": "AIR INDIA", "ELY": "EL AL", "LOT": "LOT", "NOZ": "NORSE", "CLX": "CARGOLUX",
            "GTI": "ATLAS AIR", "BCS": "DHL", "DHK": "DHL", "CFG": "CONDOR", "EWG": "EUROWINGS", "AZA": "ITA",
            "ITY": "ITA", "AEA": "AIR EUROPA", "RCH": "US AIR FORCE", "CJT": "CARGOJET", "PIA": "PIA"}
# heaviest first: maximum take-off weight, tonnes
HEAVY = {"A388": (575, "AIRBUS A380"), "A124": (402, "ANTONOV 124"), "B748": (448, "BOEING 747-8"),
         "B744": (397, "BOEING 747-400"), "A346": (368, "AIRBUS A340-600"), "B77W": (351, "BOEING 777-300ER"),
         "B77L": (347, "BOEING 777F"), "C5M": (381, "C-5 GALAXY"), "A35K": (319, "AIRBUS A350-1000"),
         "B772": (297, "BOEING 777-200"), "A359": (283, "AIRBUS A350-900"), "MD11": (286, "MD-11"),
         "C17": (265, "C-17"), "B78X": (254, "BOEING 787-10"), "B789": (254, "BOEING 787-9"),
         "A339": (251, "AIRBUS A330-900"), "A333": (242, "AIRBUS A330-300"), "A332": (242, "AIRBUS A330-200"),
         "B788": (228, "BOEING 787-8"), "B764": (204, "BOEING 767-400"), "B763": (187, "BOEING 767-300"),
         "B762": (179, "BOEING 767-200"), "B752": (116, "BOEING 757-200"), "A21N": (101, "AIRBUS A321NEO"),
         "B39M": (88, "BOEING 737 MAX 9"), "B38M": (82, "BOEING 737 MAX 8")}
TYPICAL = [("E", [(49, -50), (51, -40), (52, -30), (52, -20), (51, -15)]),
           ("W", [(56, -15), (58, -20), (59, -30), (58, -40), (56, -50)])]


def text(s, limit=30) -> str:
    s = clean(str(s or ""), 200).upper()
    return re.sub(r"[^A-Z0-9 .,:!?\-+/'%()]", "", s).strip()[:limit].rstrip()


# ---- the sphere ------------------------------------------------------------------------------------------
def gc_nm(a, b) -> float:
    la1, lo1, la2, lo2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    h = math.sin((la2 - la1) / 2) ** 2 + math.cos(la1) * math.cos(la2) * math.sin((lo2 - lo1) / 2) ** 2
    return 2 * 3440.065 * math.asin(math.sqrt(min(1.0, h)))


def bearing(a, b) -> float:
    la1, lo1, la2, lo2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    y = math.sin(lo2 - lo1) * math.cos(la2)
    x = math.cos(la1) * math.sin(la2) - math.sin(la1) * math.cos(la2) * math.cos(lo2 - lo1)
    return math.degrees(math.atan2(y, x)) % 360


def step(lat, lon, brg, nm) -> tuple[float, float, float]:
    """Along a great circle: the new place and the track there."""
    if nm <= 0:
        return lat, lon, brg
    d, la, lo, b = nm / 3440.065, math.radians(lat), math.radians(lon), math.radians(brg)
    la2 = math.asin(math.sin(la) * math.cos(d) + math.cos(la) * math.sin(d) * math.cos(b))
    lo2 = lo + math.atan2(math.sin(b) * math.sin(d) * math.cos(la), math.cos(d) - math.sin(la) * math.sin(la2))
    lat2, lon2 = math.degrees(la2), (math.degrees(lo2) + 540) % 360 - 180
    return lat2, lon2, (bearing((lat2, lon2), (lat, lon)) + 180) % 360


def west_edge(lat) -> float:
    return -69.0 if lat < 43.5 else -60.5 if lat < 47 else -52.7 if lat < 52 else -55.7 if lat < 60 else -64.0


def east_edge(lat) -> float:
    return -9.3 if lat < 43.5 else -4.6 if lat < 48 else -5.6 if lat < 51 else -10.2 if lat < 55.5 else -7.5 if lat < 59 else -2.0


def over_ocean(lat, lon) -> bool:
    return 36 <= lat <= 68 and west_edge(lat) < lon < east_edge(lat)


def coast_name(lat, east: bool) -> str:
    if east:
        return "IBERIA" if lat < 43.5 else "FRANCE" if lat < 48 else "CORNWALL" if lat < 51 else "IRELAND" if lat < 55.5 else "SCOTLAND"
    return "NEW ENGLAND" if lat < 43.5 else "NOVA SCOTIA" if lat < 47 else "NEWFOUNDLAND" if lat < 52 else "LABRADOR"


# ---- lookups, wind, tracks -------------------------------------------------------------------------------
class Lookup(planes.Lookup):
    """planes.py's adsbdb lookup with its own cache file, seeded from the Plane Spotter one."""

    def __init__(self, http):
        super().__init__(http)
        try:
            mine = json.loads(LOOKUP.read_text(encoding="utf-8"))
            for kind in ("route", "aircraft"):
                self.cache[kind].update(mine.get(kind, {}))
        except (OSError, ValueError):
            pass

    def save(self):
        try:
            LOGS.mkdir(exist_ok=True)
            LOOKUP.write_text(json.dumps(self.cache), encoding="utf-8")
            self.dirty = False
        except OSError as exc:
            log.warning("cache save failed: %s", exc)


class Wind:
    LAT0, LON0, STEP, NLAT, NLON = 35, -75, 5, 7, 16

    def __init__(self):
        self.spd: list[list[float]] = []
        self.frm: list[list[float]] = []
        self.at = 0.0

    async def refresh(self, http):
        if time.time() - self.at < 3 * 3600:
            return
        self.at = time.time() - 3 * 3600 + 600          # on failure: again in ten minutes
        pts = [(self.LAT0 + i * self.STEP, self.LON0 + j * self.STEP) for i in range(self.NLAT) for j in range(self.NLON)]
        try:
            r = await http.get(METEO, headers=UA, timeout=40, params={
                "latitude": ",".join(str(p[0]) for p in pts), "longitude": ",".join(str(p[1]) for p in pts),
                "hourly": "wind_speed_250hPa,wind_direction_250hPa", "forecast_hours": 1, "wind_speed_unit": "kn"})
            r.raise_for_status()
            rows = r.json()
            spd = [float(x["hourly"]["wind_speed_250hPa"][0] or 0) for x in rows]
            frm = [float(x["hourly"]["wind_direction_250hPa"][0] or 0) for x in rows]
            self.spd = [spd[i * self.NLON:(i + 1) * self.NLON] for i in range(self.NLAT)]
            self.frm = [frm[i * self.NLON:(i + 1) * self.NLON] for i in range(self.NLAT)]
            self.at = time.time()
            log.info("jet stream: strongest %.0f kt", max(spd))
        except Exception as exc:
            log.info("wind not refreshed (%s)", type(exc).__name__)

    def tail(self, lat, lon, track) -> float | None:
        """Wind component along an aircraft's track (kt, + behind it), from the nearest grid point."""
        if not self.spd:
            return None
        i = min(self.NLAT - 1, max(0, round((lat - self.LAT0) / self.STEP)))
        j = min(self.NLON - 1, max(0, round((lon - self.LON0) / self.STEP)))
        return self.spd[i][j] * math.cos(math.radians(self.frm[i][j] + 180 - track))

    def rows(self) -> list[str]:
        if not self.spd:
            return []
        out = [f"w\t{self.LAT0}\t{self.LON0}\t{self.STEP}\t{self.NLAT}\t{self.NLON}"]
        for s, f in zip(self.spd, self.frm):
            out.append("wr\t" + ",".join(f"{a:.0f}:{b:.0f}" for a, b in zip(s, f)))
        return out


def parse_nat(page: str) -> list[tuple[str, str, list]]:
    """Tracks from a NAT track message: (letter, E/W, [(lat, lon)]). Only the lat/long waypoints are kept."""
    body = re.sub(r"<[^>]+>", "\n", page)
    out = []
    lines = [ln.strip() for ln in body.splitlines()]
    for i, ln in enumerate(lines):
        m = re.match(r"^([A-Z]) ((?:[A-Z0-9/]+ ?){3,})$", ln)
        if not m:
            continue
        pts = []
        for tok in m.group(2).split():
            c = re.fullmatch(r"(\d{2})(\d{2})?/(\d{2})(\d{2})?", tok)
            if c:
                pts.append((int(c.group(1)) + int(c.group(2) or 0) / 60, -(int(c.group(3)) + int(c.group(4) or 0) / 60)))
        if len(pts) < 2:
            continue
        after = " ".join(lines[i + 1:i + 4])
        east = re.search(r"EAST LVLS\s+(\S+)", after)
        d = "E" if east and east.group(1) != "NIL" else "W"
        out.append((m.group(1), d, pts))
    return out


class Tracks:
    def __init__(self):
        self.tracks: list[tuple[str, str, list]] = []
        self.kind = "TYPICAL"
        self.at = 0.0

    async def refresh(self, http):
        if time.time() - self.at < 3600:
            return
        self.at = time.time()
        try:
            r = await http.get(NAT_URL, headers=UA, timeout=20, follow_redirects=True)
            r.raise_for_status()
            got = parse_nat(r.text)
            if got:
                self.tracks, self.kind = got, "TODAY"
                log.info("NAT tracks: %s", " ".join(t[0] for t in got))
                return
        except Exception as exc:
            log.info("NAT track message not read (%s)", type(exc).__name__)
        if self.kind != "TODAY" or time.time() - self.at > 18 * 3600:
            self.tracks, self.kind = [("", d, p) for d, p in TYPICAL], "TYPICAL"

    def rows(self) -> list[str]:
        return [f"k\t{letter}\t{d}\t{self.kind}\t" + ";".join(f"{la:.2f},{lo:.2f}" for la, lo in pts)
                for letter, d, pts in self.tracks]

    def nearest(self, lat, lon, east: bool) -> str:
        if self.kind != "TODAY":
            return ""
        best, name = 40.0, ""
        for letter, d, pts in self.tracks:
            if (d == "E") != east:
                continue
            for a, b in zip(pts, pts[1:]):
                for k in range(6):
                    q = (a[0] + (b[0] - a[0]) * k / 5, a[1] + (b[1] - a[1]) * k / 5)
                    dist = gc_nm((lat, lon), q)
                    if dist < best:
                        best, name = dist, letter
        return name


# ---- the aircraft -----------------------------------------------------------------------------------------
class Ocean:
    def __init__(self, http):
        self.http = http
        self.look = Lookup(http)
        self.wind, self.tracks = Wind(), Tracks()
        self.ac: dict[str, dict] = {}
        self.tide: dict[str, list] = {}
        self.round = 0
        self.ok_at = 0.0
        self.sets: dict[str, list[str]] = {}
        try:
            saved = json.loads(STATE.read_text(encoding="utf-8"))
            self.ac = {h: a for h, a in saved.items() if time.time() - a.get("t", 0) < 6 * 3600}
        except (OSError, ValueError):
            pass
        try:
            self.tide = json.loads(TIDE.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            pass

    def save(self):
        try:
            LOGS.mkdir(exist_ok=True)
            STATE.write_text(json.dumps(self.ac), encoding="utf-8")
            TIDE.write_text(json.dumps(self.tide), encoding="utf-8")
        except OSError:
            pass

    async def query(self, lat, lon) -> bool:
        try:
            r = await self.http.get(ADSBFI.format(lat, lon), headers=UA, timeout=20)
            if r.status_code == 429:
                log.info("adsb.fi asks to slow down")
                await asyncio.sleep(60)
                return False
            r.raise_for_status()
            rows = r.json().get("aircraft") or r.json().get("ac") or []
        except Exception as exc:
            log.debug("adsb.fi failed: %s", exc)
            return False
        now = time.time()
        self.ok_at = now
        for raw in rows:
            p = planes.from_readsb(raw, now)
            if p:
                self.take(p, now)
        return True

    def route_of(self, a: dict) -> dict:
        r = self.look.route(a["cs"]) if a.get("cs") else {}
        if not r:
            return {}
        o, d = r.get("orig_ll") or [None, None], r.get("dest_ll") or [None, None]
        if None in o or None in d:
            return {}
        # adsbdb routes go stale: keep one only if it crosses the ocean the way the aircraft is flying
        east = a.get("east", 20 <= a["track"] <= 160)
        if not ((o[1] < -50 and d[1] > -15) if east else (o[1] > -15 and d[1] < -50)):
            return {}
        return r

    def take(self, p: dict, now: float):
        lat, lon, trk = p["lat"], p["lon"], p["track"] or 0
        if not (BOX[0] <= lat <= BOX[1] and BOX[2] <= lon <= BOX[3]) or p["ground"]:
            return
        east, west = 35 <= trk <= 145, 215 <= trk <= 325
        known = self.ac.get(p["hex"])
        cruising = (p["alt"] or 0) >= 24000 and (p["gs"] or 0) >= 280 and (east or west)
        ocean = over_ocean(lat, lon)
        if not known:
            # worth following: over the water, or at the gateway and heading out
            if not cruising:
                return
            if p["callsign"]:
                self.look.want("route", p["callsign"])
            # the European side is full of flights that only skirt the ocean: there, wait for a route that crosses
            crossing = bool(self.route_of({"cs": p["callsign"], "track": trk}))
            if not ((east and lon < -50) or (ocean and lon < -11.5) or (crossing and (ocean or lon > -15))):
                return
            known = self.ac[p["hex"]] = {"first": now, "out": now if ocean else None}
            if ocean:                             # first heard already out at sea: reckon the minutes since the coast
                edge = west_edge(lat) if east else east_edge(lat)
                known["before"] = abs(lon - edge) * 60 * math.cos(math.radians(lat)) / max(250, p["gs"] or 450) * 60
        elif not cruising and not ocean:
            known["done"] = True                  # descending over land: the crossing is over
        if ocean and not known.get("out"):
            known["out"] = now
        known.update(cs=p["callsign"], lat=lat, lon=lon, track=trk, gs=p["gs"] or known.get("gs", 450),
                     alt=p["alt"] or known.get("alt", 0), t=p["pos_time"], type=p["type"] or known.get("type", ""),
                     east=east if (east or west) else known.get("east", True))
        if p["callsign"]:
            self.look.want("route", p["callsign"])

    def now_at(self, a: dict, now: float) -> tuple[float, float, float]:
        """Where an aircraft is now: its last report carried forward along its great circle."""
        nm = a["gs"] * max(0.0, now - a["t"]) / 3600
        r = self.route_of(a)
        brg = a["track"]
        if r and now - a["t"] > 120:
            brg = bearing((a["lat"], a["lon"]), r["dest_ll"])
        return step(a["lat"], a["lon"], brg, nm)

    def landfall(self, a, lat, lon, trk) -> tuple[int | None, str]:
        """Minutes until the great circle ahead leaves the ocean, and the coast it meets."""
        if not over_ocean(lat, lon):
            return None, ""
        r = self.route_of(a)
        la, lo, b = lat, lon, trk
        for i in range(1, 100):
            if r:
                b = bearing((la, lo), r["dest_ll"])
            la, lo, b = step(la, lo, b, a["gs"] * 5 / 60)
            if not 36 <= la <= 68:
                return None, ""                   # it leaves the map before it reaches a coast
            if not over_ocean(la, lo):
                return i * 5, coast_name(la, lo > -30)
        return None, ""

    def build(self):
        now = time.time()
        rows, live_n = [], 0
        for h, a in list(self.ac.items()):
            age = now - a["t"]
            lat, lon, trk = self.now_at(a, now)
            ocean = over_ocean(lat, lon)
            est = age > 150
            # an estimate ends at land, an aircraft that never went out ends when it is lost, and all end in time
            if age > 7 * 3600 or (est and not ocean) or (a.get("done") and not ocean and age > 60) \
                    or not (BOX[0] <= lat <= BOX[1] and BOX[2] <= lon <= BOX[3]):
                del self.ac[h]
                continue
            r = self.route_of(a)
            cs = text(a.get("cs"), 8) or h.upper()
            airline = text(r.get("airline"), 20) or AIRLINES.get(cs[:3], "")
            water = (now - a["out"]) / 60 + a.get("before", 0) if a.get("out") else None
            eta, place = self.landfall(a, lat, lon, trk)
            tail = self.wind.tail(lat, lon, trk)
            v = {"hex": h, "cs": cs, "airline": airline, "type": text(a.get("type"), 4),
                 "orig": text(r.get("orig"), 4), "orig_name": text(r.get("orig_name"), 14),
                 "dest": text(r.get("dest"), 4), "dest_name": text(r.get("dest_name"), 14),
                 "lat": lat, "lon": lon, "track": trk, "gs": a["gs"], "alt": a["alt"], "est": est, "age": age,
                 "water": water, "eta": eta, "place": place, "tail": tail, "east": a["east"], "ocean": ocean,
                 "nat": self.tracks.nearest(lat, lon, a["east"]) if ocean else ""}
            live_n += not est
            rows.append(v)
        rows.sort(key=lambda v: (v["est"], v["lon"]))
        rows = rows[:400]
        self.sets["p"] = ["\t".join([
            "p", v["hex"], v["cs"], v["airline"], v["type"], v["orig"], v["orig_name"], v["dest"], v["dest_name"],
            f"{v['lat']:.3f}", f"{v['lon']:.3f}", f"{v['track']:.0f}", f"{v['gs']:.0f}", f"{v['alt']:.0f}",
            "1" if v["est"] else "0", f"{v['age'] / 60:.0f}", "" if v["water"] is None else f"{v['water']:.0f}",
            "" if v["eta"] is None else str(v["eta"]), v["place"], "" if v["tail"] is None else f"{v['tail']:.0f}",
            "E" if v["east"] else "W", "1" if v["ocean"] else "0"]) for v in rows]

        sea = [v for v in rows if v["ocean"]]
        notes = []
        heard = [v for v in sea if not v["est"]]
        if heard:
            f = max(heard, key=lambda v: v["gs"])
            how = "WITH THE JET" if (f["tail"] or 0) >= 50 else f"FL{f['alt'] / 100:.0f}"
            notes.append(("FASTEST", f["hex"], f["cs"], how, f"{f['gs']:.0f} KT"))
        for place in ("IRELAND", "NEWFOUNDLAND", "NOVA SCOTIA", "SCOTLAND"):
            due = [v for v in sea if v["place"] == place and v["eta"] is not None]
            if due:
                d = min(due, key=lambda v: v["eta"])
                notes.append((f"NEXT TO REACH {place}", d["hex"], d["cs"],
                              ("ESTIMATED  " if d["est"] else "") + (d["airline"] or d["type"]), f"{d['eta']} MIN"))
        big = [v for v in sea if v["type"] in HEAVY]
        if big:
            b = max(big, key=lambda v: HEAVY[v["type"]][0])
            notes.append(("BIGGEST CROSSING", b["hex"], HEAVY[b["type"]][1], b["airline"], b["cs"]))
        on = [v["nat"] for v in sea if v["nat"]]
        if on:
            top = max(set(on), key=on.count)
            notes.append(("BUSIEST TRACK", "", f"TRACK {top}", "NAT TRACK MESSAGE", f"{on.count(top)} AIRCRAFT"))
        self.sets["n"] = ["\t".join(("n",) + n) for n in notes]
        self.sets["k"] = self.tracks.rows()
        self.sets["w"] = self.wind.rows()

        # the east-west tide: ten-minute bins, kept for a day
        b = int(now // BIN)
        cur = self.tide.setdefault(str(b), [0, 0])
        cur[0] = max(cur[0], sum(1 for v in sea if v["east"]))
        cur[1] = max(cur[1], len(sea) - sum(1 for v in sea if v["east"]))
        self.tide = {k: v for k, v in self.tide.items() if int(k) > b - 144}
        cells = [self.tide.get(str(k)) for k in range(b - 143, b + 1)]
        self.sets["h"] = [f"h\t{(b + 1) * BIN}\t{BIN}", "hr\t" + ";".join("-1,-1" if c is None else f"{c[0]},{c[1]}" for c in cells)]
        log.info("%d aircraft followed, %d heard, %d over the ocean", len(rows), live_n, len(sea))

    def messages(self, kind) -> list[str]:
        offset = -time.altzone if time.localtime().tm_isdst > 0 else -time.timezone
        ok = "1" if time.time() - self.ok_at < 300 else "0"
        rows = [f"clock\t{int(time.time())}\t{offset}\t{ok}", f"b\t{kind}"] + self.sets.get(kind, []) + [f"e\t{kind}"]
        out, part, size = [], [], 0
        for row in rows:
            if part and size + len(row) > CHUNK:
                out.append("\n".join(part))
                part, size = [], 0
            part.append(row)
            size += len(row) + 1
        out.append("\n".join(part))
        return out


# ---- map data for the firmware ----------------------------------------------------------------------------
# Oblique stereographic centred mid-ocean: conformal, and great circles through the middle are near straight.
PHI0, LAM0 = math.radians(50.0), math.radians(-35.0)
TOP, STRIP_Y = 26, 384
VIEW_BOX = [[(40.3, -74.6), (47.5, 1.5), (64.5, -23.0), (37.5, -30.0)],
            [(41.3, -72.5), (54.5, -56.0), (48.0, -47.0), (41.5, -57.0), (54.0, -68.0)],
            [(47.5, -24.0), (59.5, -6.0), (50.0, 0.5), (47.0, -5.0), (59.0, -20.0)]]
PLACES = [("BOSTON", 42.36, -71.01, 7), ("PORTLAND ME", 43.65, -70.31, 2), ("NEW YORK", 40.64, -73.78, 1),
          ("HALIFAX", 44.88, -63.51, 3), ("GANDER", 48.94, -54.57, 3), ("ST JOHN'S", 47.62, -52.75, 2),
          ("GOOSE BAY", 53.32, -60.43, 3), ("MONTREAL", 45.47, -73.74, 2), ("KEFLAVIK", 63.99, -22.61, 1),
          ("SHANNON", 52.70, -8.92, 5), ("DUBLIN", 53.42, -6.27, 4), ("LONDON", 51.47, -0.45, 5),
          ("PARIS", 49.01, 2.55, 1), ("AZORES", 38.76, -27.09, 1), ("GLASGOW", 55.87, -4.43, 4),
          ("PRESTWICK", 55.51, -4.59, 0), ("BREST", 48.45, -4.42, 4), ("BANGOR", 44.81, -68.83, 2),
          ("LISBON", 38.77, -9.13, 1), ("NARSARSUAQ", 61.16, -45.43, 1)]


def stereo(lat, lon):
    la, dl = math.radians(lat), math.radians(lon) - LAM0
    k = 2 / (1 + math.sin(PHI0) * math.sin(la) + math.cos(PHI0) * math.cos(la) * math.cos(dl))
    return k * math.cos(la) * math.sin(dl), k * (math.cos(PHI0) * math.sin(la) - math.sin(PHI0) * math.cos(la) * math.cos(dl))


def make_map():
    from PIL import Image, ImageDraw
    from .amtrak import ne
    land = ne("ne_50m_land")
    views, masks = [], []
    for box in VIEW_BOX:
        pts = [stereo(la, lo) for la, lo in box]
        xs, ys = [p[0] for p in pts], [p[1] for p in pts]
        k = min(464 / (max(xs) - min(xs)), (STRIP_Y - TOP - 16) / (max(ys) - min(ys)))
        views.append((k, 240 - (max(xs) + min(xs)) / 2 * k, (TOP + STRIP_Y) / 2 + (max(ys) + min(ys)) / 2 * k))
    for k, ox, oy in views:
        im = Image.new("1", (480, 480), 0)
        d = ImageDraw.Draw(im)
        for f in land["features"]:
            g = f["geometry"]
            for poly in (g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]]):
                ring = poly[0]
                if not any(15 < la < 85 and -110 < lo < 40 for lo, la in ring):
                    continue
                pts = []
                for lo, la in ring:
                    x, y = stereo(max(-20, la), max(-150, min(100, lo)))
                    pts.append((ox + x * k, oy - y * k))
                d.polygon(pts, fill=1)
        px = im.load()
        masks.append([sum((1 << b) for b in range(8) if px[bx * 8 + b, y]) for y in range(TOP, STRIP_Y) for bx in range(60)])
    out = ["// Written by `python -m sensecap.atlantic --make-map`: do not edit.",
           "// Land: Natural Earth 1:50m (public domain), in an oblique stereographic projection centred 50N 35W.",
           "#pragma once", "#include <cstdint>", "namespace atlantic {",
           f"static const float ST_PHI0 = {PHI0:.8f}f, ST_LAM0 = {LAM0:.8f}f;",
           "struct MapView { float k, ox, oy; };",
           "static const MapView MAPVIEW[3] = {" + ", ".join(f"{{{k:.3f}f, {ox:.3f}f, {oy:.3f}f}}" for k, ox, oy in views) + "};",
           "struct Place { const char *name; float lat, lon; uint8_t where; };   // where: bit per view",
           "static const Place PLACES[] = {"]
    out += [f'  {{"{n}", {la}f, {lo}f, {w}}},' for n, la, lo, w in PLACES if w]
    out.append("};")
    out.append("static const uint8_t LAND[3][%d] = {" % len(masks[0]))
    for m in masks:
        out.append("{")
        out += [",".join(str(b) for b in m[i:i + 60]) + "," for i in range(0, len(m), 60)]
        out.append("},")
    out += ["};", "}  // namespace atlantic", ""]
    (FIRMWARE / "atlantic_map.h").write_text("\n".join(out), encoding="utf-8")
    print("wrote atlantic_map.h", sum(len(x) for x in out) // 1000, "kB")


async def run(args):
    screen = None if args.print else Screen(args.host, "set_atlantic", "sensecap-atlantic")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        sea = Ocean(http)
        worker = asyncio.create_task(sea.look.worker())
        linked, last_send, i, rounds = None, 0.0, 0, 0
        try:
            while True:
                await sea.wind.refresh(http)
                await sea.tracks.refresh(http)
                circles = GATES + [OPEN[rounds % len(OPEN)]]
                await sea.query(*circles[i])
                i += 1
                if i >= len(circles):
                    i, rounds = 0, rounds + 1
                    sea.save()
                due = time.time() - last_send >= SEND_EVERY and (rounds or (i >= 8 and not args.once))
                fresh = []
                if due:
                    last_send = time.time()
                    sea.build()
                    fresh = list("pnkwh")
                if screen and screen.service is not linked and sea.sets:
                    linked, fresh = screen.service, list("pnkwh")
                for kind in fresh:
                    for msg in sea.messages(kind):
                        if screen:
                            if not await screen.send(msg):
                                linked = None
                                break
                        else:
                            print(msg)
                            print("====")
                if not screen and args.once and fresh:
                    if args.settle:                 # give adsbdb time so the sample shows routes
                        for _ in range(args.settle):
                            await asyncio.sleep(1)
                        sea.build()
                        print("\n====\n".join(m for k in "pn" for m in sea.messages(k)))
                    sea.save()
                    return
                await asyncio.sleep(QUERY_EVERY)
        finally:
            worker.cancel()
            sea.look.save()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-atlantic.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one round of every circle, one update, exit")
    ap.add_argument("--settle", type=int, default=0, help="with --once: seconds to wait for route lookups, then print again")
    ap.add_argument("--make-map", action="store_true", help="rewrite firmware/atlantic_map.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("atlantic", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
