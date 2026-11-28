"""Feeds the Harbor firmware (harbor.yaml): the ships really in Casco Bay, on a radar scope.

Ships: aisstream.io over a websocket, using the key Situation Room already has (read at run time from its
config, never copied, printed or logged). Names, types, sizes and destinations are cached in
logs/harbor_ships.json, since static data only comes every few minutes.
Ferries: Casco Bay Lines boats are picked out by name. Their arrivals and departures at the island landings
are worked out from AIS (kept in logs/harbor_ferries.json); the timetable comes from Casco Bay Lines' own
GTFS feed (https://gtfs.remix.com/Casco_Bay_Lines_Portland_ME_USA.zip, cached in logs/, refreshed weekly).

Positions are nautical miles east/north of the scope centre (Portland Harbor, between the ferry terminal
and Peaks Island).

Lines sent to the `set_harbor` action (tab-separated):
  src  <AIS|NO DATA|NO KEY>  count
  fer  next_time  next_label  last_time  last_label
  sh   mmsi name kind x_nm y_nm sog_kn cog_deg age_s lvl dest length_m status line2 dist_nm
kind: F ferry, P passenger, T tanker, C cargo, G tug/work, H fishing, S sailing, Y pleasure, X special
(pilot, rescue, law, military), U unknown. lvl: 1 Casco Bay Lines ferry or big ship, 0 other.

Run: uv run python -m sensecap.harbor [--host sensecap-harbor.local] [--print] [--once]
     uv run python -m sensecap.harbor --make-map   (prints the map arrays for firmware/harbor.h)
"""
import argparse
import asyncio
import csv
import datetime as dt
import io
import json
import logging
import math
import time
import zipfile
from collections import deque
from pathlib import Path

import httpx

from . import LOGS
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.harbor")

LAT0, LON0 = 43.6560, -70.2240          # scope centre: Portland Harbor
KLAT = math.cos(math.radians(LAT0))
RANGES = (2, 5, 12)
R_PX = 172                               # scope radius on the screen
AIS_URL = "wss://stream.aisstream.io/v0/stream"
AIS_CONFIG = Path(r"D:\Projects\Apps\situation-room\data\config.json")
BOX = [[43.45, -70.40], [43.80, -69.90]]
UA = {"User-Agent": "sensecap-harbor/0.1"}
GTFS_URL = "https://gtfs.remix.com/Casco_Bay_Lines_Portland_ME_USA.zip"
GTFS_FILE = LOGS / "harbor_cbl_gtfs.zip"
CACHE = LOGS / "harbor_ships.json"
FERRY_LOG = LOGS / "harbor_ferries.json"
MAX_SHIPS = 40
MAX_NM = 14.0
STALE_S = 20 * 60
SEND_EVERY = 10.0

CBL_BOATS = {"MACHIGONNE II", "MACHIGONNE", "WABANAKI", "MAQUOIT II", "AUCOCISCO III", "BAY MIST", "BATTERY STEELE",
             "ISLAND ROMANCE", "ISLAND HOLIDAY"}
BLOCK_BOAT = {"MACH": ("MACHIGONNE II", "BATTERY STEELE"), "WABA": ("WABANAKI",), "MAQU": ("MAQUOIT II",),
              "AUCO": ("AUCOCISCO III",)}
# ferry landings: name, lat, lon, radius nm
LANDINGS = [("PORTLAND", 43.6566, -70.2481, 0.20), ("PEAKS", 43.6555, -70.2001, 0.15),
            ("LT DIAMOND", 43.6629, -70.2097, 0.12), ("GT DIAMOND", 43.6706, -70.1995, 0.12),
            ("DIAMOND CV", 43.6848, -70.1914, 0.12), ("LONG", 43.6915, -70.1646, 0.15),
            ("CHEBEAGUE", 43.7163, -70.1261, 0.15), ("CLIFF", 43.6950, -70.1099, 0.15),
            ("BAILEY", 43.7300, -69.9935, 0.20)]
NAV_STATUS = {0: "UNDER WAY", 1: "AT ANCHOR", 2: "NOT UNDER COMMAND", 3: "RESTRICTED", 4: "DRAUGHT LIMITED",
              5: "MOORED", 6: "AGROUND", 7: "FISHING", 8: "SAILING", 14: "AIS SART"}
KIND_NAME = {"F": "FERRY", "P": "PASSENGER", "T": "TANKER", "C": "CARGO", "G": "TUG", "H": "FISHING",
             "S": "SAILING", "Y": "PLEASURE", "X": "SPECIAL", "U": "VESSEL"}


def xy(lat: float, lon: float) -> tuple[float, float]:
    return (lon - LON0) * 60 * KLAT, (lat - LAT0) * 60


def text(s, limit=40) -> str:
    """Upper-case ASCII the 5x7 screen font can draw."""
    import re
    s = clean(str(s or "").replace("&", "+").replace("_", " ").replace("@", " "), limit).upper()
    return re.sub(r"\s+", " ", re.sub(r"[^A-Z0-9 .,:!?\-+/'%()<>]", "", s)).strip()


def hm(t: dt.datetime | None) -> str:
    if not t:
        return ""
    h = t.hour % 12 or 12
    return f"{h}:{t.minute:02d}"


def ais_key() -> str | None:
    try:
        return json.loads(AIS_CONFIG.read_text(encoding="utf-8")).get("aisstreamKey") or None
    except (OSError, ValueError):
        return None


# ---- what a ship is ----------------------------------------------------------------------------
def kind_of(s: dict) -> tuple[str, str]:
    """(kind letter, type words for the card)."""
    name = (s.get("name") or "").upper()
    code = s.get("type_code")
    length = s.get("length") or 0
    if " ".join(name.split()) in CBL_BOATS:
        return "F", "CASCO BAY LINES"
    if code is None or code == 0:
        if "PILOT" in name:
            return "X", "PILOT"
        if "USCG" in name or "COAST GUARD" in name:
            return "X", "COAST GUARD"
        if name.startswith("TUG ") or name.endswith(" TUG") or "MCALLISTER" in name or "MORAN" in name:
            return "G", "TUG"
        return "U", "UNKNOWN TYPE"
    if 60 <= code <= 69:
        if "FERRY" in name or name.startswith("ISLANDER"):
            return "F", "FERRY"
        return "P", "CRUISE SHIP" if length >= 120 else "PASSENGER"
    if 80 <= code <= 89:
        return "T", "TANKER"
    if 70 <= code <= 79:
        return "C", "CARGO"
    if code in (31, 32):
        return "G", "TUG"
    if code == 52:
        return "G", "TUG"
    if code == 33:
        return "G", "DREDGER"
    if code == 30:
        return "H", "FISHING"
    if code == 36:
        return "S", "SAILING"
    if code == 37:
        return "Y", "PLEASURE"
    if code == 50:
        return "X", "PILOT"
    if code == 51:
        return "X", "SEARCH + RESCUE"
    if code == 55:
        return "X", "LAW ENFORCEMENT"
    if code == 35:
        return "X", "MILITARY"
    if code in (53, 54, 58):
        return "G", {53: "PORT TENDER", 54: "ANTI POLLUTION", 58: "MEDICAL"}[code]
    if 40 <= code <= 49:
        return "P", "HIGH SPEED CRAFT"
    if 20 <= code <= 29:
        return "U", "WING IN GROUND"
    return "U", "VESSEL"


def landing_at(lat: float, lon: float) -> str | None:
    x, y = xy(lat, lon)
    for name, la, lo, r in LANDINGS:
        lx, ly = xy(la, lo)
        if math.hypot(x - lx, y - ly) <= r:
            return name
    return None


def heading_to(s: dict) -> str | None:
    """The landing a moving ferry is pointed at (within 25 degrees of its course), nearest first."""
    if s.get("cog") is None or (s.get("sog") or 0) < 3:
        return None
    x, y = xy(s["lat"], s["lon"])
    best = None
    for name, la, lo, _ in LANDINGS:
        lx, ly = xy(la, lo)
        d = math.hypot(lx - x, ly - y)
        if d < 0.15:
            continue
        brg = math.degrees(math.atan2(lx - x, ly - y)) % 360
        off = abs((brg - s["cog"] + 180) % 360 - 180)
        if off < 20 and (best is None or off < best[0]):
            best = (off, name)
    return best[1] if best else None


# ---- Casco Bay Lines timetable -----------------------------------------------------------------
class Timetable:
    def __init__(self):
        self.trips: dict[str, dict] = {}
        self.first_stop: dict[str, tuple[str, int]] = {}   # trip -> (stop_id, departure seconds)
        self.services: dict[str, dict] = {}
        self.exceptions: dict[tuple[str, str], int] = {}
        self.stops: dict[str, str] = {}
        self.loaded_at = 0.0

    async def refresh(self, http: httpx.AsyncClient):
        try:
            fresh = GTFS_FILE.exists() and time.time() - GTFS_FILE.stat().st_mtime < 7 * 86400
        except OSError:
            fresh = False
        if not fresh:
            try:
                r = await http.get(GTFS_URL, headers=UA, timeout=30, follow_redirects=True)
                r.raise_for_status()
                LOGS.mkdir(exist_ok=True)
                GTFS_FILE.write_bytes(r.content)
                log.info("ferry timetable downloaded (%d KB)", len(r.content) // 1024)
            except Exception as exc:
                log.info("ferry timetable download failed (%s)", type(exc).__name__)
        if GTFS_FILE.exists() and GTFS_FILE.stat().st_mtime > self.loaded_at:
            self.load()

    def load(self):
        try:
            with zipfile.ZipFile(GTFS_FILE) as z:
                def rows(name):
                    if name not in z.namelist():
                        return []
                    return list(csv.DictReader(io.TextIOWrapper(z.open(name), encoding="utf-8-sig")))
                self.trips = {r["trip_id"]: r for r in rows("trips.txt")}
                self.services = {r["service_id"]: r for r in rows("calendar.txt")}
                self.exceptions = {(r["service_id"], r["date"]): int(r["exception_type"]) for r in rows("calendar_dates.txt")}
                self.stops = {r["stop_id"]: r for r in rows("stops.txt")}
                first: dict[str, tuple[int, str, int]] = {}
                for r in rows("stop_times.txt"):
                    seq = int(r["stop_sequence"])
                    if r["trip_id"] not in first or seq < first[r["trip_id"]][0]:
                        h, m, s = (int(v) for v in r["departure_time"].split(":"))
                        first[r["trip_id"]] = (seq, r["stop_id"], h * 3600 + m * 60 + s)
                self.first_stop = {t: (v[1], v[2]) for t, v in first.items()}
            self.loaded_at = time.time()
        except (OSError, zipfile.BadZipFile, KeyError, ValueError) as exc:
            log.info("ferry timetable unreadable (%s)", exc)

    def runs(self, day: dt.date, sid: str) -> bool:
        key = day.strftime("%Y%m%d")
        ex = self.exceptions.get((sid, key))
        if ex is not None:
            return ex == 1
        c = self.services.get(sid)
        if not c or not (c["start_date"] <= key <= c["end_date"]):
            return False
        return c[("monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday")[day.weekday()]] == "1"

    def departures(self, now: dt.datetime) -> list[tuple[dt.datetime, str, str, str]]:
        """(time, from stop name, label, block) for yesterday..tomorrow's service days, sorted."""
        out = []
        for back in (-1, 0, 1):
            day = now.date() + dt.timedelta(days=back)
            base = dt.datetime.combine(day, dt.time()).replace(tzinfo=now.tzinfo)
            for tid, t in self.trips.items():
                if tid not in self.first_stop or not self.runs(day, t["service_id"]):
                    continue
                stop, secs = self.first_stop[tid]
                when = base + dt.timedelta(seconds=secs)
                st = self.stops.get(stop, {})
                parent = st.get("parent_station") or stop
                frm = "PORTLAND" if parent == "1" or stop == "1" else text(st.get("stop_name", ""), 16).replace(" ISLAND", "")
                head = t.get("trip_headsign", "")
                label = ("PEAKS" if "Peaks" in head else "DOWN BAY" if "Down Bay" in head else
                         "INNER BAY" if "Inner Bay" in head else "PORTLAND" if "Portland" in head else text(head, 12))
                out.append((when, frm, label, t.get("block_id", "")))
        out.sort()
        return out


# ---- ships ---------------------------------------------------------------------------------------
class Ships:
    def __init__(self):
        self.ships: dict[int, dict] = {}
        self.connected = self.ever_connected = False
        self.known: dict[str, dict] = {}
        self.events: list[dict] = []
        try:
            self.known = json.loads(CACHE.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            pass
        try:
            self.events = json.loads(FERRY_LOG.read_text(encoding="utf-8"))[-40:]
        except (OSError, ValueError):
            pass

    def save(self):
        for mmsi, s in self.ships.items():
            keep = {k: s[k] for k in ("name", "type_code", "length", "dest", "callsign") if s.get(k) not in (None, "")}
            if keep:
                self.known[str(mmsi)] = keep
        try:
            LOGS.mkdir(exist_ok=True)
            CACHE.write_text(json.dumps(self.known), encoding="utf-8")
            FERRY_LOG.write_text(json.dumps(self.events[-40:]), encoding="utf-8")
        except OSError:
            pass

    def handle(self, m: dict):
        meta = m.get("MetaData") or {}
        mmsi = meta.get("MMSI")
        if not mmsi:
            return
        s = self.ships.get(mmsi)
        if s is None:
            s = self.ships[mmsi] = {"mmsi": mmsi, **self.known.get(str(mmsi), {})}
        if (meta.get("ShipName") or "").strip() and not s.get("name"):
            s["name"] = meta["ShipName"].strip()
        msg = m.get("Message") or {}
        pos = (msg.get("PositionReport") or msg.get("StandardClassBPositionReport")
               or msg.get("ExtendedClassBPositionReport"))
        if pos:
            lat, lon = pos.get("Latitude", meta.get("latitude")), pos.get("Longitude", meta.get("longitude"))
            if lat is None or lon is None or abs(lat) > 90 or abs(lon) > 180:
                return
            s.update(lat=lat, lon=lon, sog=pos.get("Sog"), cog=pos.get("Cog"), t=time.time())
            if "NavigationalStatus" in pos:
                s["status"] = pos["NavigationalStatus"]
            if msg.get("ExtendedClassBPositionReport"):
                e = msg["ExtendedClassBPositionReport"]
                if e.get("Type"):
                    s["type_code"] = e["Type"]
                if (e.get("Name") or "").strip():
                    s["name"] = e["Name"].strip()
            self.ferry_step(s)
        st = msg.get("ShipStaticData")
        if st:
            dim = st.get("Dimension") or {}
            if st.get("Type"):
                s["type_code"] = st["Type"]
            ln = (dim.get("A") or 0) + (dim.get("B") or 0)
            if ln:
                s["length"] = ln
            for src, dst in (("Name", "name"), ("Destination", "dest"), ("CallSign", "callsign")):
                if (st.get(src) or "").strip():
                    s[dst] = st[src].strip()
        sd = msg.get("StaticDataReport")
        if sd:
            a, b = sd.get("ReportA") or {}, sd.get("ReportB") or {}
            if a.get("Valid") and (a.get("Name") or "").strip():
                s["name"] = a["Name"].strip()
            if b.get("Valid"):
                if b.get("ShipType"):
                    s["type_code"] = b["ShipType"]
                if (b.get("CallSign") or "").strip():
                    s["callsign"] = b["CallSign"].strip()
                dim = b.get("Dimension") or {}
                ln = (dim.get("A") or 0) + (dim.get("B") or 0)
                if ln:
                    s["length"] = ln

    def ferry_step(self, s: dict):
        """Arrivals and departures of Casco Bay Lines boats at the landings."""
        if kind_of(s)[1] != "CASCO BAY LINES":
            return
        here = landing_at(s["lat"], s["lon"])
        sog = s.get("sog") or 0
        prev = s.get("at")
        if here and sog < 2.5 and prev != here:
            s["at"] = here
            self.event(s, "ARR", here)
        elif prev and (here != prev) and sog > 3:
            s["at"] = None
            self.event(s, "DEP", prev)

    def event(self, s: dict, what: str, where: str):
        e = {"t": time.time(), "boat": text(s.get("name"), 20), "what": what, "where": where}
        if self.events and self.events[-1]["boat"] == e["boat"] and self.events[-1]["what"] == what \
                and self.events[-1]["where"] == where and e["t"] - self.events[-1]["t"] < 600:
            return
        self.events.append(e)
        self.events = self.events[-40:]
        log.info("ferry %s %s %s", e["boat"], what, where)

    def build(self, tt: Timetable, label: str) -> tuple[str, list[dict]]:
        now = time.time()
        local = dt.datetime.now().astimezone()
        deps = tt.departures(local) if tt.trips else []
        rows = []
        for mmsi, s in list(self.ships.items()):
            age = now - s.get("t", 0)
            if age > STALE_S:
                if age > 3 * STALE_S:
                    self.ships.pop(mmsi, None)
                continue
            if s.get("lat") is None:
                continue
            x, y = xy(s["lat"], s["lon"])
            dist = math.hypot(x, y)
            if dist > MAX_NM:
                continue
            kind, words = kind_of(s)
            cbl = words == "CASCO BAY LINES"
            length = int(s.get("length") or 0)
            big = kind in "TC" or (kind == "P" and length >= 60) or kind == "X"
            lvl = 1 if cbl or big else 0
            sog = s.get("sog") or 0.0
            if sog >= 102.2:
                sog = 0.0
            cog = s.get("cog")
            if cog is None or cog >= 360:
                cog = 0.0
            name = text(s.get("name"), 20) or f"MMSI {mmsi}"
            line2 = words
            if cbl:
                at = landing_at(s["lat"], s["lon"])
                to = heading_to(s)
                nxt = next((d for d in deps if d[0].timestamp() > now - 60 and d[3] in BLOCK_BOAT
                            and name in BLOCK_BOAT[d[3]]), None)
                if at and sog < 2.5:
                    line2 = f"AT {at}"
                elif to:
                    line2 = f"TO {to}"
                if nxt and (at or not to):
                    line2 += f"  NEXT {hm(nxt[0])}"
            status = NAV_STATUS.get(s.get("status"), "")
            dest = text(s.get("dest"), 20)
            moving = sog > 0.5
            rank = (-lvl, not cbl, not moving, dist)
            rows.append((rank, dict(mmsi=mmsi, name=name, kind=kind, x=x, y=y, sog=sog, cog=cog, age=age, lvl=lvl,
                                    dest=dest, length=length, status=status, line2=text(line2, 30), dist=dist,
                                    words=words)))
        rows.sort(key=lambda r: r[0])
        ships = [r[1] for r in rows[:MAX_SHIPS]]
        out = [f"src\t{label}\t{len(ships)}"]
        # ferry movements: next departure from Portland, last seen movement (else last scheduled)
        nxt = next((d for d in deps if d[0].timestamp() > now and d[1] == "PORTLAND"), None)
        last = self.events[-1] if self.events and now - self.events[-1]["t"] < 6 * 3600 else None
        if last:
            lt = dt.datetime.fromtimestamp(last["t"]).astimezone()
            last_txt = f"{last['what']} {last['where']}"
            last_time = hm(lt)
        else:
            prev = [d for d in deps if d[0].timestamp() <= now and d[1] == "PORTLAND"]
            last_time, last_txt = (hm(prev[-1][0]), "DEP PORTLAND") if prev else ("", "")
        out.append("fer\t" + "\t".join([hm(nxt[0]) if nxt else "", nxt[2] if nxt else "", last_time,
                                         text(last_txt, 30)]))
        for s in ships:
            out.append("sh\t" + "\t".join([
                str(s["mmsi"]), s["name"], s["kind"], f"{s['x']:.3f}", f"{s['y']:.3f}", f"{s['sog']:.1f}",
                f"{s['cog']:.0f}", f"{s['age']:.0f}", str(s["lvl"]), s["dest"], str(s["length"]), s["status"],
                s["line2"], f"{s['dist']:.2f}"]))
        return "\n".join(out), ships


async def ais_loop(state: Ships):
    import websockets

    key = ais_key()
    if not key:
        log.info("no aisstream key in Situation Room's config: no ships")
        return
    sub = json.dumps({"APIKey": key, "BoundingBoxes": [BOX],
                      "FilterMessageTypes": ["PositionReport", "ShipStaticData", "StandardClassBPositionReport",
                                             "ExtendedClassBPositionReport", "StaticDataReport"]})
    del key
    while True:
        try:
            async with websockets.connect(AIS_URL, open_timeout=60, ping_interval=30, max_size=2**20) as ws:
                await ws.send(sub)
                state.connected = state.ever_connected = True
                log.info("AIS stream connected")
                async for raw in ws:
                    try:
                        m = json.loads(raw)
                        if m.get("error"):
                            log.info("AIS stream refused the subscription")
                            break
                        state.handle(m)
                    except (ValueError, TypeError, AttributeError):
                        pass
        except Exception as exc:
            log.info("AIS stream closed (%s)", type(exc).__name__)
        state.connected = False
        await asyncio.sleep(30)


# ---- the map for harbor.h ------------------------------------------------------------------------
def make_map():
    """Prints the land masks (one per range), ferry routes and place names for harbor.h.

    Land comes from the OpenStreetMap coastline (Overpass), which keeps land on the left of each way:
    the coast is drawn into a fine raster, the raster is split into regions, and each region is land or
    water by a vote of points just left (land) and right (water) of every coastline segment.
    """
    q = '[out:json][timeout:180];way["natural"="coastline"](43.38,-70.58,43.93,-69.83);out geom;'
    with httpx.Client(headers=UA, timeout=240) as h:
        ways = [w["geometry"] for w in overpass(h, q, LOGS / "harbor_coast.json")]
        gtfs = h.get(GTFS_URL, follow_redirects=True).content
    ways = [[xy(p["lat"], p["lon"]) for p in g] for g in ways]

    print("// ---- map data (generated by: uv run python -m sensecap.harbor --make-map) ----")
    print("// Land from the OpenStreetMap coastline (ODbL), one run-length mask per range: for each scope row,")
    print("// the number of edges, then the x of each edge (water/land toggles, starting on water).")
    for ri, rng in enumerate(RANGES):
        rows = land_rows(ways, rng)
        flat = []
        for edges in rows:
            flat.append(len(edges))
            flat += edges
        print(f"static const uint16_t LAND{ri}[{len(flat)}] = {{")
        for i in range(0, len(flat), 24):
            print("  " + ",".join(map(str, flat[i:i + 24])) + ",")
        print("};")

    # ferry routes from the Casco Bay Lines GTFS shapes, simplified
    with zipfile.ZipFile(io.BytesIO(gtfs)) as z:
        shp: dict[str, list] = {}
        for r in csv.DictReader(io.TextIOWrapper(z.open("shapes.txt"), encoding="utf-8-sig")):
            shp.setdefault(r["shape_id"], []).append((int(r["shape_pt_sequence"]), float(r["shape_pt_lat"]),
                                                      float(r["shape_pt_lon"])))
    segs: set[tuple] = set()
    for pts in shp.values():
        pts.sort()
        line = dp([xy(la, lo) for _, la, lo in pts], 0.03)
        for a, b in zip(line, line[1:]):
            k = tuple(round(v * 1000) for v in (*a, *b))
            if k[:2] != k[2:] and k not in segs and (k[2], k[3], k[0], k[1]) not in segs:
                segs.add(k)
    flat = [str(v) for s in sorted(segs) for v in s]
    print("// Casco Bay Lines routes (GTFS shapes), segments x0,y0,x1,y1 in 1/1000 nm from the centre.")
    print(f"static const int16_t ROUTES[{len(flat)}] = {{")
    for i in range(0, len(flat), 20):
        print("  " + ",".join(flat[i:i + 20]) + ",")
    print("};")

    places = [("PORTLAND", 43.6595, -70.2610, 7), ("S PORTLAND", 43.6385, -70.2600, 3), ("PEAKS", 43.6600, -70.1930, 3),
              ("CUSHING", 43.6470, -70.1960, 1), ("HOUSE I", 43.6460, -70.2140, 1), ("GT DIAMOND", 43.6745, -70.1990, 3),
              ("LONG I", 43.6900, -70.1560, 6), ("CHEBEAGUE", 43.7290, -70.0950, 6), ("CLIFF I", 43.6930, -70.1020, 6),
              ("BAILEY", 43.7350, -69.9890, 4), ("FALMOUTH", 43.7250, -70.2750, 4), ("CAPE ELIZ", 43.5640, -70.2050, 4),
              ("PORTLAND HEAD", 43.6231, -70.2078, 2), ("HALFWAY ROCK", 43.6557, -70.0368, 4),
              ("RAM I", 43.6316, -70.1872, 2), ("FORT GORGES", 43.6624, -70.2223, 1), ("BUG LIGHT", 43.6550, -70.2350, 1),
              ("YARMOUTH", 43.7990, -70.1860, 4), ("HARPSWELL", 43.7600, -70.0200, 4)]
    print("// Place names: x, y in 1/1000 nm, ranges shown (bit 0 = 2 nm, 1 = 5 nm, 2 = 12 nm), name.")
    print("struct Place { int16_t x, y; uint8_t ranges; const char *name; };")
    print("static const Place PLACES[] = {")
    for name, la, lo, mask in places:
        x, y = xy(la, lo)
        print(f'  {{{round(x * 1000)}, {round(y * 1000)}, {mask}, "{name}"}},')
    print("};")
    print("// Ferry landings: x, y in 1/1000 nm.")
    print("static const int16_t LANDINGS[][2] = {")
    print("  " + ", ".join(f"{{{round(xy(la, lo)[0] * 1000)}, {round(xy(la, lo)[1] * 1000)}}}" for _, la, lo, _ in LANDINGS))
    print("};")


def overpass(h: httpx.Client, query: str, cache: Path) -> list:
    """Overpass elements, cached in logs/ (the public server sometimes answers busy: retried)."""
    try:
        return json.loads(cache.read_text(encoding="utf-8"))["elements"]
    except (OSError, ValueError, KeyError):
        pass
    for attempt in range(5):
        r = h.post("https://overpass-api.de/api/interpreter", data={"data": query})
        if r.status_code == 200 and r.text.lstrip().startswith("{"):
            LOGS.mkdir(exist_ok=True)
            cache.write_text(r.text, encoding="utf-8")
            return r.json()["elements"]
        time.sleep(20 * (attempt + 1))
    raise SystemExit(f"Overpass kept failing (HTTP {r.status_code})")


def dp(pts, tol):
    if len(pts) < 3:
        return pts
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
            d = abs(dy * (px_ - ax) - dx * (py_ - ay)) / ln if ln > 1e-9 else math.hypot(px_ - ax, py_ - ay)
            if d > best:
                best, bi = d, i
        if best > tol:
            keep[bi] = True
            stack += [(a, bi), (bi, b)]
    return [p for p, k in zip(pts, keep) if k]


def land_rows(ways, rng: float) -> list[list[int]]:
    """Land mask of the scope at this range: for each of the 2*R_PX rows, the x of each water/land edge."""
    from PIL import Image, ImageDraw

    ss = 3
    n = 2 * R_PX * ss
    k = R_PX / rng * ss                     # raster px per nm

    def to_px(p):
        return (R_PX * ss + p[0] * k, R_PX * ss - p[1] * k)

    img = Image.new("L", (n, n), 0)
    d = ImageDraw.Draw(img)
    lim = rng * 1.6
    for w in ways:
        if all(abs(x) > lim or abs(y) > lim for x, y in w):
            continue
        d.line([to_px(p) for p in w], fill=1, width=1)
    line = img.tobytes()
    # regions of non-coast pixels
    comp = [0] * (n * n)
    cid = 0
    for start in range(n * n):
        if line[start] or comp[start]:
            continue
        cid += 1
        comp[start] = cid
        q = deque([start])
        while q:
            i = q.popleft()
            x, y = i % n, i // n
            for j in (i - 1 if x else -1, i + 1 if x < n - 1 else -1, i - n if y else -1, i + n if y < n - 1 else -1):
                if j >= 0 and not line[j] and not comp[j]:
                    comp[j] = cid
                    q.append(j)
    votes: dict[int, int] = {}
    for w in ways:
        for a, b in zip(w, w[1:]):
            ax, ay = to_px(a)
            bx, by = to_px(b)
            dx, dy = bx - ax, by - ay
            ln = math.hypot(dx, dy)
            if ln < 1.5:
                continue
            # screen y points down, so the geographic left of (dx, dy) is (dy, -dx) on screen
            for t in (0.25, 0.5, 0.75):
                mx, my = ax + dx * t, ay + dy * t
                for side, sgn in ((1, 1), (-1, -1)):
                    for off in (1.6, 3.0):
                        px_, py_ = int(mx + sgn * dy / ln * off), int(my - sgn * dx / ln * off)
                        if 0 <= px_ < n and 0 <= py_ < n:
                            c = comp[py_ * n + px_]
                            if c:
                                votes[c] = votes.get(c, 0) + (1 if side == 1 else -1)  # +1 land, -1 water
                                break
    land = [False] * (cid + 1)
    for c, v in votes.items():
        land[c] = v > 0
    rows = []
    for Y in range(2 * R_PX):
        edges, cur = [], False
        for X in range(2 * R_PX):
            cnt = 0
            for yy in range(ss):
                base = (Y * ss + yy) * n + X * ss
                for xx in range(ss):
                    i = base + xx
                    cnt += 1 if (line[i] or land[comp[i]]) else 0
            is_land = cnt >= 5
            if is_land != cur:
                edges.append(X)
                cur = is_land
        rows.append(edges)
    return rows


# ---- main loop -----------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_harbor", "sensecap-harbor")
    if screen:
        await screen.start()
    state = Ships()
    tt = Timetable()
    have_key = ais_key() is not None
    ais = asyncio.create_task(ais_loop(state))
    started = saved_at = time.time()
    tt_at = 0.0
    async with httpx.AsyncClient() as http:
        try:
            while True:
                if time.time() - tt_at > 6 * 3600:
                    tt_at = time.time()
                    await tt.refresh(http)
                if args.once and time.time() - started < args.wait and not ais.done():
                    await asyncio.sleep(1)
                    continue
                label = "NO KEY" if not have_key else ("AIS" if state.connected else "NO DATA")
                msg, ships = state.build(tt, label)
                if screen:
                    if await screen.send(msg):
                        log.debug("sent %d ships", len(ships))
                else:
                    print("----", time.strftime("%H:%M:%S"), label)
                    print(msg)
                if time.time() - saved_at > 300 or args.once:
                    state.save()
                    saved_at = time.time()
                if args.once:
                    return
                await asyncio.sleep(SEND_EVERY)
        finally:
            ais.cancel()
            state.save()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-harbor.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: collect ships for --wait seconds, print once, exit")
    ap.add_argument("--wait", type=float, default=60)
    ap.add_argument("--make-map", action="store_true", help="print the map arrays for firmware/harbor.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    if args.once:
        args.print = True
    setup_logging("harbor", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
