"""Feeds the Amtrak firmware (amtrak.yaml): every Amtrak, VIA Rail and Brightline train running right now.

Live: Amtraker (https://api-v3.amtraker.com/v3/trains and /v3/stations, free, no key; it republishes the
operators' own train trackers), polled once a minute.
Routes: the operators' public GTFS feeds (Amtrak's is the copy downeaster.py already keeps in logs/; VIA Rail
and Brightline are cached beside it, refreshed monthly). The shapes give each train its heading along the
track and its miles along the route; they are cached, simplified, in logs/amtrak_shapes.json.

Messages to the `set_amtrak` action are tab-separated lines in chunks of about 3 kB. Every set starts with
`b <kind>` and ends with `e <kind>`; kinds are t (trains), n (strip notes), s (station boards), r (route stops
of the long-distance trains, for the follow view).
  clock unix_time utc_offset_s
  t  id num name provider(A/V/B) lat lon heading_deg mph late_min state(A active, P not left yet) long_distance
     orig dest mi_done mi_total day days last_stop last_time near  stop|sched|est (up to three next stops)
  n  kind train_id title detail right
  s  station_code time late_min kind(A arrival, D departure) name num place
  r  train_id seq name mi sched actual state(D departed, S in the station, E ahead) late_min
late_min is empty when the feed has no estimate. Times are station local time ("7:15A").

Run: uv run python -m sensecap.amtrak [--host sensecap-amtrak.local] [--print] [--once]
     uv run python -m sensecap.amtrak --make-map   (rewrites firmware/amtrak_map.h)
Map: land, lakes and borders from Natural Earth (public domain); tracks from the three GTFS feeds.
"""
import argparse
import asyncio
import csv
import datetime as dt
import io
import json
import logging
import math
import re
import time
import zipfile
from zoneinfo import ZoneInfo

import httpx

from . import FIRMWARE, LOGS
from .common import Screen, clean, setup_logging
from .downeaster import GTFS_FILE as AMTRAK_GTFS, GTFS_URL as AMTRAK_GTFS_URL

log = logging.getLogger("sensecap.amtrak")
UA = {"User-Agent": "sensecap-amtrak/0.1"}
API = "https://api-v3.amtraker.com/v3"
GTFS = {"A": (AMTRAK_GTFS, AMTRAK_GTFS_URL),
        "V": (LOGS / "amtrak_via_gtfs.zip", "https://www.viarail.ca/sites/all/files/gtfs/viarail.zip"),
        "B": (LOGS / "amtrak_brightline_gtfs.zip", "http://feed.gobrightline.com/bl_gtfs.zip")}
SHAPES_FILE = LOGS / "amtrak_shapes.json"
STATIONS_FILE = LOGS / "amtrak_stations.json"
NE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"
POLL_EVERY, CHUNK = 60.0, 3000
PROVIDER = {"Amtrak": "A", "Via": "V", "Brightline": "B"}
LONG = {"California Zephyr", "Empire Builder", "Southwest Chief", "Lake Shore Limited", "Sunset Limited",
        "Texas Eagle", "Coast Starlight", "City of New Orleans", "Crescent", "Cardinal", "Floridian",
        "Silver Meteor", "Silver Star", "Capitol Limited", "Palmetto", "Auto Train", "Canadian", "Ocean"}
# stations with a dot on the map and a board: code, short name, where (1 national, 2 corridor, 3 both)
MAJOR = [("SEA", "SEATTLE", 1), ("PDX", "PORTLAND OR", 1), ("SAC", "SACRAMENTO", 1), ("EMY", "EMERYVILLE", 1),
         ("LAX", "LOS ANGELES", 1), ("SLC", "SALT LAKE", 1), ("DEN", "DENVER", 1), ("ABQ", "ALBUQUERQUE", 1),
         ("SAS", "SAN ANTONIO", 1), ("HOS", "HOUSTON", 1), ("DAL", "DALLAS", 1), ("KCY", "KANSAS CITY", 1),
         ("STL", "ST LOUIS", 1), ("MSP", "ST PAUL", 1), ("CHI", "CHICAGO", 1), ("MEM", "MEMPHIS", 1),
         ("NOL", "NEW ORLEANS", 1), ("ATL", "ATLANTA", 1), ("JAX", "JACKSONVILLE", 1), ("MIA", "MIAMI", 1),
         ("WAS", "WASHINGTON", 3), ("NYP", "NEW YORK", 3),
         ("BOS", "BOSTON", 3), ("POR", "PORTLAND ME", 2), ("VAN", "VANCOUVER", 1), ("JASP", "JASPER", 1),
         ("WNPG", "WINNIPEG", 1), ("TRTO", "TORONTO", 1), ("MTRL", "MONTREAL", 1), ("HLFX", "HALIFAX", 1),
         ("BAL", "BALTIMORE", 2), ("WIL", "WILMINGTON", 2), ("PHL", "PHILADELPHIA", 2), ("TRE", "TRENTON", 2),
         ("NWK", "NEWARK", 2), ("STM", "STAMFORD", 2), ("NHV", "NEW HAVEN", 2), ("NLC", "NEW LONDON", 2),
         ("PVD", "PROVIDENCE", 2), ("SPG", "SPRINGFIELD", 2), ("ALB", "ALBANY", 2), ("HAR", "HARRISBURG", 2),
         ("HFD", "HARTFORD", 2), ("BON", "BOSTON NORTH", 2), ("BRK", "BRUNSWICK", 2)]
TOP, STRIP_Y = 26, 384


def text(s, limit=30) -> str:
    s = clean(str(s or ""), 200).upper().replace("&", "AND")
    s = re.sub(r"[^A-Z0-9 .,:!?\-+/'%()]", "", s).strip()
    s = re.sub(r" UNION( STATION)?$", "", s)
    return s[:limit].rstrip()


def miles(a, b) -> float:
    la1, lo1, la2, lo2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    h = math.sin((la2 - la1) / 2) ** 2 + math.cos(la1) * math.cos(la2) * math.sin((lo2 - lo1) / 2) ** 2
    return 2 * 3958.8 * math.asin(math.sqrt(min(1.0, h)))


def bearing(a, b) -> float:
    la1, lo1, la2, lo2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    y = math.sin(lo2 - lo1) * math.cos(la2)
    x = math.cos(la1) * math.sin(la2) - math.sin(la1) * math.cos(la2) * math.cos(lo2 - lo1)
    return math.degrees(math.atan2(y, x)) % 360


def when(iso: str | None, tz: str | None = None) -> dt.datetime | None:
    if not iso:
        return None
    try:
        t = dt.datetime.fromisoformat(iso.replace("Z", "+00:00"))
        return t.astimezone(ZoneInfo(tz)) if tz else t
    except (ValueError, KeyError):
        return None


def hm(t: dt.datetime | None) -> str:
    return f"{t.hour % 12 or 12}:{t.minute:02d}{'A' if t.hour < 12 else 'P'}" if t else ""


def late_words(m: int) -> str:
    if m < 60:
        return f"{m} MIN LATE"
    return f"{m // 60} H {m % 60:02d} M LATE"


# ---- routes: where the track goes -----------------------------------------------------------------------
def dp(pts, tol):
    """Douglas-Peucker on (x, y) points; returns the kept indexes."""
    keep = [False] * len(pts)
    keep[0] = keep[-1] = True
    stack = [(0, len(pts) - 1)]
    while stack:
        a, b = stack.pop()
        ax, ay, bx, by = *pts[a], *pts[b]
        dx, dy = bx - ax, by - ay
        ll = dx * dx + dy * dy or 1e-12
        worst, at = 0.0, -1
        for i in range(a + 1, b):
            t = max(0.0, min(1.0, ((pts[i][0] - ax) * dx + (pts[i][1] - ay) * dy) / ll))
            d = math.hypot(pts[i][0] - ax - t * dx, pts[i][1] - ay - t * dy)
            if d > worst:
                worst, at = d, i
        if worst > tol:
            keep[at] = True
            stack += [(a, at), (at, b)]
    return [i for i, k in enumerate(keep) if k]


def read_gtfs(path) -> tuple[dict, dict]:
    """(train number -> shape id, shape id -> [(lat, lon)]) for the rail trips of one feed."""
    with zipfile.ZipFile(path) as z:
        def rows(name):
            return csv.DictReader(io.TextIOWrapper(z.open(name), encoding="utf-8-sig"))
        rail = {r["route_id"] for r in rows("routes.txt") if r.get("route_type") == "2"}
        nums = {r["trip_short_name"].strip(): r["shape_id"] for r in rows("trips.txt")
                if r["route_id"] in rail and r.get("shape_id")}
        want = set(nums.values())
        raw: dict[str, list] = {s: [] for s in want}
        for r in rows("shapes.txt"):
            if r["shape_id"] in raw:
                raw[r["shape_id"]].append((int(r["shape_pt_sequence"]), float(r["shape_pt_lat"]), float(r["shape_pt_lon"])))
    shapes = {}
    for sid, pts in raw.items():
        pts.sort()
        shapes[sid] = [(la, lo) for _, la, lo in pts]
    return nums, shapes


def fetch_gtfs(h: httpx.Client, days=30):
    for prov, (path, url) in GTFS.items():
        if path.exists() and time.time() - path.stat().st_mtime < days * 86400:
            continue
        try:
            r = h.get(url, timeout=180, follow_redirects=True)
            r.raise_for_status()
            LOGS.mkdir(exist_ok=True)
            path.write_bytes(r.content)
            log.info("timetable %s downloaded (%d kB)", prov, len(r.content) // 1000)
        except Exception as exc:
            log.info("timetable %s download failed (%s)", prov, type(exc).__name__)


class Routes:
    """Simplified shapes by provider and train number, with miles along each."""

    def __init__(self):
        self.nums: dict[str, str] = {}      # "A:5" -> shape key
        self.shapes: dict[str, list] = {}   # shape key -> [(lat, lon)]
        self.cum: dict[str, list] = {}
        self.memo: dict[tuple, float] = {}

    def load(self):
        newest = max((p.stat().st_mtime for p, _ in GTFS.values() if p.exists()), default=0)
        try:
            d = json.loads(SHAPES_FILE.read_text(encoding="utf-8"))
            if d.get("built", 0) < newest:
                raise ValueError("stale")
        except (OSError, ValueError):
            with httpx.Client(headers=UA) as h:
                fetch_gtfs(h)
            d = {"built": time.time(), "nums": {}, "shapes": {}}
            for prov, (path, _) in GTFS.items():
                if not path.exists():
                    continue
                try:
                    nums, shapes = read_gtfs(path)
                except (OSError, KeyError, ValueError, zipfile.BadZipFile) as exc:
                    log.info("timetable %s unreadable (%s)", prov, exc)
                    continue
                for sid, pts in shapes.items():
                    if len(pts) < 2:
                        continue
                    k = math.cos(math.radians(pts[0][0]))
                    idx = dp([(lo * k, la) for la, lo in pts], 0.0012)        # about 130 m
                    d["shapes"][f"{prov}:{sid}"] = [[round(pts[i][0], 5), round(pts[i][1], 5)] for i in idx]
                for num, sid in nums.items():
                    d["nums"][f"{prov}:{num}"] = f"{prov}:{sid}"
            try:
                SHAPES_FILE.write_text(json.dumps(d), encoding="utf-8")
            except OSError:
                pass
            log.info("routes: %d shapes for %d train numbers", len(d["shapes"]), len(d["nums"]))
        self.nums, self.shapes = d["nums"], d["shapes"]
        for key, pts in self.shapes.items():
            c = [0.0]
            for a, b in zip(pts, pts[1:]):
                c.append(c[-1] + miles(a, b))
            self.cum[key] = c

    @staticmethod
    def snap(pts, cum, lat, lon) -> tuple[float, float, int]:
        """(miles along, miles off the line, segment) of the nearest point of a polyline."""
        k = math.cos(math.radians(lat))
        best = (1e18, 0.0, 0)
        px_, py_ = lon * k, lat
        for i in range(len(pts) - 1):
            ax, ay, bx, by = pts[i][1] * k, pts[i][0], pts[i + 1][1] * k, pts[i + 1][0]
            dx, dy = bx - ax, by - ay
            ll = dx * dx + dy * dy
            t = 0.0 if ll == 0 else max(0.0, min(1.0, ((px_ - ax) * dx + (py_ - ay) * dy) / ll))
            d = (ax + dx * t - px_) ** 2 + (ay + dy * t - py_) ** 2
            if d < best[0]:
                best = (d, cum[i] + (cum[i + 1] - cum[i]) * t, i)
        return best[1], math.sqrt(best[0]) * 69.0, best[2]

    def line_for(self, prov: str, num: str, stops: list) -> tuple[str, list, list]:
        """The shape of a train, or the straight chain of its stations when the feed has none that fits."""
        key = self.nums.get(f"{prov}:{num}")
        if key and key in self.shapes and stops:
            pts, cum = self.shapes[key], self.cum[key]
            ends = (stops[0], stops[-1])
            if all(self.station_mile(key, pts, cum, s)[1] < 12 for s in ends):
                return key, pts, cum
        pts = [(s[1], s[2]) for s in stops]
        cum = [0.0]
        for a, b in zip(pts, pts[1:]):
            cum.append(cum[-1] + miles(a, b))
        return "", pts, cum

    def station_mile(self, key, pts, cum, stop) -> tuple[float, float]:
        if not key:
            m, off, _ = self.snap(pts, cum, stop[1], stop[2])
            return m, off
        got = self.memo.get((key, stop[0]))
        if got is None:
            m, off, _ = self.snap(pts, cum, stop[1], stop[2])
            got = self.memo[(key, stop[0])] = (m, off)
        return got


# ---- live trains -----------------------------------------------------------------------------------------
class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.routes = Routes()
        self.stations: dict[str, dict] = {}
        self.stations_at = 0.0
        self.sets: dict[str, list[str]] = {}
        self.polls = 0
        self.ok = False

    async def get_stations(self):
        if self.stations and time.time() - self.stations_at < 86400:
            return
        try:
            if not STATIONS_FILE.exists() or time.time() - STATIONS_FILE.stat().st_mtime > 7 * 86400:
                r = await self.http.get(f"{API}/stations", headers=UA, timeout=40)
                r.raise_for_status()
                STATIONS_FILE.write_bytes(r.content)
        except Exception as exc:
            log.info("station list not refreshed (%s)", type(exc).__name__)
        try:
            self.stations = json.loads(STATIONS_FILE.read_text(encoding="utf-8"))
            self.stations_at = time.time()
        except (OSError, ValueError):
            pass

    def place(self, code: str) -> str:
        s = self.stations.get(code) or {}
        city = text(s.get("city") or s.get("name") or code, 16)
        return f"{city} {text(s.get('state'), 2)}".strip()

    def one(self, t: dict, now: dt.datetime) -> dict | None:
        prov = PROVIDER.get(t.get("provider"), "A")
        st = t.get("stations") or []
        if not st or t.get("trainState") not in ("Active", "Predeparture"):
            return None
        stops = []
        for s in st:
            info = self.stations.get(s.get("code")) or {}
            if info.get("lat") is not None and info.get("lon") is not None:
                stops.append((s["code"], info["lat"], info["lon"]))
        if len(stops) < 2:
            return None
        pre = t["trainState"] == "Predeparture"
        lat, lon = t.get("lat"), t.get("lon")
        if pre or lat is None or lon is None:
            lat, lon = stops[0][1], stops[0][2]
        num = re.sub(r"^[vb]", "", str(t.get("trainNum") or ""))
        nxt_i = next((i for i, s in enumerate(st) if s.get("status") not in ("Departed",)), None)
        last = next((s for s in reversed(st) if s.get("status") == "Departed"), None)
        late = None
        ref = st[nxt_i] if nxt_i is not None else last
        if ref:
            a = when(ref.get("arr") or ref.get("dep"))
            sa = when(ref.get("schArr") or ref.get("schDep"))
            if a and sa:
                late = round((a - sa).total_seconds() / 60)
        key, pts, cum = self.routes.line_for(prov, num, stops)
        m0 = self.routes.station_mile(key, pts, cum, stops[0])[0]
        m1 = self.routes.station_mile(key, pts, cum, stops[-1])[0]
        m, off, seg = Routes.snap(pts, cum, lat, lon)
        sign = 1 if m1 >= m0 else -1
        a, b = pts[seg], pts[min(seg + 1, len(pts) - 1)]
        head = bearing(a, b) if sign > 0 else bearing(b, a)
        total = abs(m1 - m0)
        done = 0.0 if pre else max(0.0, min(total, (m - m0) * sign))
        first, final = st[0], st[-1]
        d0, d1 = when(first.get("schDep"), first.get("tz")), when(final.get("schArr"), final.get("tz"))
        days = (d1.date() - d0.date()).days + 1 if d0 and d1 else 1
        day = min(days, max(1, (now.astimezone(d0.tzinfo).date() - d0.date()).days + 1)) if d0 else 1
        near = min(stops, key=lambda s: miles((lat, lon), (s[1], s[2])))
        name = t.get("routeName") or ""
        nexts = []
        for s in (st[nxt_i:nxt_i + 3] if nxt_i is not None else []):
            arrive = s is not first
            sch = when(s.get("schArr" if arrive else "schDep"), s.get("tz"))
            est = when(s.get("arr" if arrive else "dep"), s.get("tz"))
            nexts.append(f"{text(s.get('name'), 16)}|{hm(sch)}|{hm(est)}")
        return {
            "id": text(t.get("trainID"), 14), "num": text(num, 6), "name": text(name.replace("Northest", "Northeast"), 22),
            "prov": prov, "lat": lat, "lon": lon, "head": head, "mph": float(t.get("velocity") or 0),
            "late": late, "pre": pre, "ld": name in LONG, "orig": text(t.get("origName"), 18),
            "dest": text(t.get("destName"), 18), "done": done, "total": total, "day": day, "days": days,
            "last": text((last or {}).get("name"), 16), "last_time": hm(when((last or {}).get("dep"), (last or {}).get("tz"))),
            "near": ("AT " if pre else "NEAR ") + self.place(near[0]), "nexts": nexts, "st": st, "stops": stops,
            "line": (key, pts, cum, m0, sign), "raw": t,
        }

    async def poll(self) -> bool:
        await self.get_stations()
        if not self.routes.shapes:
            await asyncio.to_thread(self.routes.load)
        try:
            r = await self.http.get(f"{API}/trains", headers=UA, timeout=30)
            r.raise_for_status()
            data = r.json()
        except Exception as exc:
            log.info("Amtraker unreachable (%s)", type(exc).__name__)
            self.ok = False
            return False
        now = dt.datetime.now().astimezone()
        trains = [v for group in data.values() for t in group if (v := self.one(t, now))]
        self.ok = True
        self.polls += 1
        self.build(trains, now)
        log.info("%d trains", len(trains))
        return True

    def build(self, trains: list[dict], now: dt.datetime):
        def late_s(v):
            return "" if v["late"] is None else str(v["late"])
        self.sets["t"] = ["\t".join([
            "t", v["id"], v["num"], v["name"], v["prov"], f"{v['lat']:.4f}", f"{v['lon']:.4f}", f"{v['head']:.0f}",
            f"{v['mph']:.0f}", late_s(v), "P" if v["pre"] else "A", "1" if v["ld"] else "0", v["orig"], v["dest"],
            f"{v['done']:.0f}", f"{v['total']:.0f}", str(v["day"]), str(v["days"]), v["last"], v["last_time"],
            v["near"]] + v["nexts"]) for v in trains]

        # strip notes
        notes = []
        run = [v for v in trains if not v["pre"]]

        def label(v):
            return f"{v['name']} {v['num']}"
        if run:
            worst = max(run, key=lambda v: v["late"] or 0)
            if (worst["late"] or 0) >= 10:
                notes.append(("LATEST", worst["id"], label(worst), worst["near"], late_words(worst["late"])))
            fast = max(run, key=lambda v: v["mph"])
            if fast["mph"] >= 20:
                notes.append(("FASTEST", fast["id"], label(fast), fast["near"], f"{fast['mph']:.0f} MPH"))
            far = max(run, key=lambda v: v["total"])
            notes.append(("LONGEST JOURNEY", far["id"], label(far), f"{far['done']:.0f} OF {far['total']:.0f} MILES",
                          f"DAY {far['day']} OF {far['days']}"))
        boards = self.boards(trains, now)
        for codes, city in ((("BOS", "BON"), "BOSTON"), (("POR",), "PORTLAND ME")):
            for kind, word in (("D", "NEXT DEPARTURE"), ("A", "NEXT ARRIVAL")):
                rows = sorted(r for c in codes for r in boards.get(c, []) if r[3] == kind)
                if rows:
                    _, t_hm, late, _, name, num, place, tid = rows[0]
                    state = "ON TIME" if late is None or late < 5 else f"{late} MIN LATE"
                    notes.append((f"{city} {word}", tid, f"{name} {num}", f"{'TO' if kind == 'D' else 'FROM'} {place}",
                                  f"{t_hm} {state}"))
        self.sets["n"] = ["\t".join(("n",) + n) for n in notes]

        major = {c for c, _, _ in MAJOR}
        self.sets["s"] = ["\t".join(["s", c, r[1], "" if r[2] is None else str(r[2]), r[3], r[4], r[5], r[6]])
                          for c in boards if c in major for r in sorted(boards[c])[:6]]

        if self.polls % 3 == 1 or "r" not in self.sets:
            rows = []
            for v in sorted((v for v in trains if v["ld"]), key=lambda v: v["name"])[:44]:
                key, pts, cum, m0, sign = v["line"]
                coords = {s[0]: s for s in v["stops"]}
                st = [s for s in v["st"] if s.get("code") in coords]
                if len(st) > 46:                                     # the firmware draws at most 46 stops
                    step = (len(st) - 1) / 45
                    st = [st[round(i * step)] for i in range(46)]
                for i, s in enumerate(st):
                    mi = max(0.0, (self.routes.station_mile(key, pts, cum, coords[s["code"]])[0] - m0) * sign)
                    arrive = i > 0
                    sch = when(s.get("schArr" if arrive else "schDep"), s.get("tz"))
                    act = when(s.get("arr" if arrive else "dep"), s.get("tz"))
                    state = {"Departed": "D", "Station": "S"}.get(s.get("status"), "E")
                    late = "" if not (sch and act) else str(round((act - sch).total_seconds() / 60))
                    rows.append("\t".join(["r", v["id"], str(i), text(s.get("name"), 15), f"{mi:.0f}", hm(sch), hm(act),
                                           state, late]))
            self.sets["r"] = rows

    def boards(self, trains, now) -> dict[str, list]:
        """station code -> [(sort time, time, late, A/D, train name, number, other end, train id)]"""
        out: dict[str, list] = {}
        for v in trains:
            st = v["st"]
            for i, s in enumerate(st):
                if s.get("status") == "Departed":
                    continue
                arrive = i == len(st) - 1
                sch = when(s.get("schArr" if arrive else "schDep"), s.get("tz"))
                est = when(s.get("arr" if arrive else "dep"), s.get("tz")) or sch
                if not est or est < now - dt.timedelta(minutes=2):
                    continue
                if not arrive and sch and est < sch:          # a train early into a station still leaves on time
                    est = sch
                late = round((est - sch).total_seconds() / 60) if sch else None
                out.setdefault(s["code"], []).append((est.timestamp(), hm(est), late, "A" if arrive else "D", v["name"],
                                                      v["num"], v["orig"] if arrive else v["dest"], v["id"]))
        return out

    def messages(self, kind) -> list[str]:
        offset = int(dt.datetime.now().astimezone().utcoffset().total_seconds())
        rows = [f"clock\t{int(time.time())}\t{offset}", f"b\t{kind}"] + self.sets.get(kind, []) + [f"e\t{kind}"]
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
# Albers equal-area conic for North America; the firmware has the same numbers (amtrak_map.h).
P1, P2, P0, L0 = (math.radians(v) for v in (29.5, 45.5, 38.0, -96.0))
AN = (math.sin(P1) + math.sin(P2)) / 2
AC = math.cos(P1) ** 2 + 2 * AN * math.sin(P1)
AR0 = math.sqrt(AC - 2 * AN * math.sin(P0)) / AN


def albers(lat, lon):
    rho = math.sqrt(max(0.0, AC - 2 * AN * math.sin(math.radians(lat)))) / AN
    th = AN * (math.radians(lon) - L0)
    return rho * math.sin(th), AR0 - rho * math.cos(th)


def fit(box, y0, y1, pad=8):
    """A view (scale px per unit, x offset, y offset) that shows a lat/lon box in the map area."""
    pts = [albers(la, lo) for la, lo in box]
    xs, ys = [p[0] for p in pts], [p[1] for p in pts]
    k = min((480 - 2 * pad) / (max(xs) - min(xs)), (y1 - y0 - 2 * pad) / (max(ys) - min(ys)))
    ox = 240 - (max(xs) + min(xs)) / 2 * k
    oy = (y0 + y1) / 2 + (max(ys) + min(ys)) / 2 * k
    return k, ox, oy


VIEW_BOX = [[(24.9, -81.0), (48.6, -124.6), (32.5, -117.2), (44.7, -63.4), (54.0, -100.0), (44.9, -67.0)],
            [(38.75, -77.3), (43.95, -70.0), (42.4, -70.6), (40.2, -77.2), (43.95, -74.0)]]


def ne(name: str) -> dict:
    path = LOGS / f"{name}.geojson"
    if not path.exists():
        with httpx.Client(headers=UA, timeout=120, follow_redirects=True) as h:
            r = h.get(NE + f"{name}.geojson")
            r.raise_for_status()
            path.write_bytes(r.content)
    return json.loads(path.read_text(encoding="utf-8"))


def lines_of(geo: dict):
    for f in geo["features"]:
        g = f["geometry"]
        if not g:
            continue
        parts = g["coordinates"] if g["type"].startswith("Multi") else [g["coordinates"]]
        if "Polygon" in g["type"]:
            parts = [ring for poly in parts for ring in poly]
        for part in parts:
            yield f["properties"], part


def make_map():
    from PIL import Image, ImageDraw
    with httpx.Client(headers=UA) as h:
        fetch_gtfs(h)
    views = [fit(VIEW_BOX[0], TOP, STRIP_Y), fit(VIEW_BOX[1], TOP, STRIP_Y)]
    scales = ("50m", "10m")

    def to_px(v, lat, lon):
        k, ox, oy = views[v]
        x, y = albers(lat, lon)
        return ox + x * k, oy - y * k

    def runs_in_view(v, pts, tol=0.35, margin=24):
        """Projected runs of a lat/lon line that are on the screen, simplified, in 1/8 px."""
        out, cur = [], []
        for la, lo in pts:
            if not (5 < la < 75 and -170 < lo < -40):
                x, y = 9999, 9999
            else:
                x, y = to_px(v, la, lo)
            if -margin < x < 480 + margin and TOP - margin < y < STRIP_Y + margin:
                cur.append((x, y))
            else:
                if len(cur) > 1:
                    out.append(cur)
                cur = []
        if len(cur) > 1:
            out.append(cur)
        res = []
        for run in out:
            kept = [run[i] for i in dp(run, tol)]
            if len(kept) > 1 and sum(math.hypot(b[0] - a[0], b[1] - a[1]) for a, b in zip(kept, kept[1:])) > 1.5:
                res.append([(round(x * 8), round(y * 8)) for x, y in kept])
        return res

    masks, borders, tracks = [], [], []
    feeds = {}
    for prov, (path, _) in GTFS.items():
        feeds[prov] = read_gtfs(path)[1] if path.exists() else {}
    for v in range(2):
        land, lakes = ne(f"ne_{scales[v]}_land"), ne(f"ne_{scales[v]}_lakes")
        im = Image.new("1", (480, 480), 0)
        d = ImageDraw.Draw(im)
        for geo, fill in ((land, 1), (lakes, 0)):
            for f in geo["features"]:
                g = f["geometry"]
                polys = g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]]
                for poly in polys:
                    for ri, ring in enumerate(poly):
                        if not any(5 < la < 75 and -170 < lo < -40 for lo, la in ring):
                            continue
                        if fill == 0 and (f["properties"].get("scalerank") or 0) > (1 if v == 0 else 4):
                            continue
                        pts = [to_px(v, max(2, min(80, la)), max(-179, min(-20, lo))) for lo, la in ring]
                        d.polygon(pts, fill=(fill if ri == 0 else 1 - fill))
        px = im.load()
        rows = []
        for y in range(TOP, STRIP_Y):
            for bx in range(60):
                rows.append(sum((1 << b) for b in range(8) if px[bx * 8 + b, y]))
        masks.append(rows)
        bl = []
        for name, keep in ((f"ne_{'50m' if v == 0 else '10m'}_admin_1_states_provinces_lines",
                            lambda p: (p.get("adm0_a3") or p.get("ADM0_A3")) in ("USA", "CAN")),
                           ("ne_50m_admin_0_boundary_lines_land", lambda p: True)):
            for props, part in lines_of(ne(name)):
                if keep(props):
                    bl += runs_in_view(v, [(la, lo) for lo, la in part], 0.5, 4)
        borders.append(bl)
        # tracks: longest shapes first, and only the stretches no earlier shape has already drawn
        taken: set[tuple[int, int]] = set()
        tr = []
        for prov in "AVB":
            for sid, pts in sorted(feeds[prov].items(), key=lambda kv: -len(kv[1])):
                for run in runs_in_view(v, pts, 0.3, 8):
                    mine, part = set(), []
                    for a, b in zip(run, run[1:]):
                        n = max(1, int(math.hypot(b[0] - a[0], b[1] - a[1]) / 8))
                        cells = {(int((a[0] + (b[0] - a[0]) * i / n) / 12), int((a[1] + (b[1] - a[1]) * i / n) / 12))
                                 for i in range(n + 1)}
                        fresh = any(c not in taken for c in cells)
                        mine |= cells
                        if fresh:
                            if not part:
                                part = [a]
                            part.append(b)
                        elif part:
                            tr.append((prov, part))
                            part = []
                    if part:
                        tr.append((prov, part))
                    taken |= mine
        tracks.append(tr)

    try:
        stations = json.loads(STATIONS_FILE.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        stations = httpx.get(f"{API}/stations", headers=UA, timeout=40).json()
        STATIONS_FILE.write_text(json.dumps(stations), encoding="utf-8")

    out = ["// Written by `python -m sensecap.amtrak --make-map`: do not edit.",
           "// Land, lakes and borders: Natural Earth (public domain). Tracks: GTFS shapes published by Amtrak,",
           "// VIA Rail Canada and Brightline. Station places: Amtraker.",
           "#pragma once", "#include <cstdint>", "namespace amtrak {",
           f"static const float ALB_N = {AN:.8f}f, ALB_C = {AC:.8f}f, ALB_R0 = {AR0:.8f}f, ALB_L0 = {L0:.8f}f;",
           "struct MapView { float k, ox, oy; };",
           "static const MapView MAPVIEW[2] = {" + ", ".join(f"{{{k:.3f}f, {ox:.3f}f, {oy:.3f}f}}" for k, ox, oy in views) + "};",
           "struct MapRun { uint16_t first, count; uint8_t kind; };   // kind: tracks 0 Amtrak, 1 VIA, 2 Brightline",
           "struct MajorStop { const char *code, *name; float lat, lon; uint8_t where; };"]
    for v in range(2):
        out.append(f"static const uint8_t LAND{v}[] = {{")
        m = masks[v]
        out += [",".join(str(b) for b in m[i:i + 60]) + "," for i in range(0, len(m), 60)]
        out.append("};")
        for label, runs in (("BORDER", [(0, r) for r in borders[v]]), ("TRACK", [("AVB".index(p), r) for p, r in tracks[v]])):
            pts, idx = [], []
            for kind, r in runs:
                idx.append((len(pts), len(r), kind))
                pts += r
            out.append(f"static const int16_t {label}{v}_PT[][2] = {{")
            out += [",".join(f"{{{x},{y}}}" for x, y in pts[i:i + 12]) + "," for i in range(0, len(pts), 12)]
            out.append("};")
            out.append(f"static const MapRun {label}{v}_RUN[] = {{" + ",".join(f"{{{a},{n},{k}}}" for a, n, k in idx) + "};")
            print(f"view {v} {label}: {len(idx)} runs, {len(pts)} points")
    out.append("static const MajorStop MAJOR[] = {")
    for code, name, where in MAJOR:
        s = stations.get(code)
        if s:
            out.append(f'  {{"{code}", "{name}", {s["lat"]:.4f}f, {s["lon"]:.4f}f, {where}}},')
        else:
            print("no such station:", code)
    out += ["};", "}  // namespace amtrak", ""]
    (FIRMWARE / "amtrak_map.h").write_text("\n".join(out), encoding="utf-8")
    print("wrote amtrak_map.h", sum(len(line) for line in out) // 1000, "kB")


async def run(args):
    screen = None if args.print else Screen(args.host, "set_amtrak", "sensecap-amtrak")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        linked, last_poll, sent_r = None, 0.0, None
        while True:
            fresh = []
            if time.time() - last_poll >= POLL_EVERY:
                last_poll = time.time()
                if await feed.poll():
                    fresh = ["t", "n", "s"] + (["r"] if feed.sets.get("r") is not sent_r else [])
                    sent_r = feed.sets.get("r")
            if screen and screen.service is not linked and feed.sets:      # just (re)connected: send every set
                linked = screen.service
                fresh = [k for k in "tnsr" if k in feed.sets]
            for kind in fresh:
                for msg in feed.messages(kind):
                    if screen:
                        if not await screen.send(msg):
                            linked = None
                            break
                    else:
                        print(msg)
                        print("====")
            if not screen and args.once and feed.polls:
                return
            await asyncio.sleep(1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-amtrak.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update of every set and exit")
    ap.add_argument("--make-map", action="store_true", help="rewrite firmware/amtrak_map.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("amtrak", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
