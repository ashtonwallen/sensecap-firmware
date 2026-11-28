"""Feeds the MBTA Live firmware (mbta.yaml): Boston subway and commuter rail right now.

Source: MBTA V3 API (https://api-v3.mbta.com, MassDOT developer licence). No key: 20 requests a minute are
allowed, this uses about 8 (vehicles every 12 s, subway predictions every 45 s, commuter rail predictions
every 60 s, alerts every 2 min, first trains every 10 min while service is thin).

Messages to the `set_mbta` action are tab-separated lines, split into chunks of about 3 kB. Every set starts
with `b <kind>` and ends with `e <kind>`; kinds are v (vehicles), p (predictions), a (alerts), f (first trains).
  clock unix_time utc_offset_s
  v   id line lat lon dir status(S stopped, I incoming, T in transit) stop dest label mph cars seats late_min
      revenue(1/0)
  p   stop_id line dir seconds_1 seconds_2 dest          (stop_id without "place-"; seconds from now)
  a   line effect severity stop_ids(comma separated, may be empty = whole line) header
  f   line dir unix_time dest                            (first scheduled departures of the coming morning)

Run: uv run python -m sensecap.mbta [--host sensecap-mbta.local] [--print] [--once]
     uv run python -m sensecap.mbta --make-map   (rewrites firmware/mbta_tracks.h from the API's shapes and stops)
"""
import argparse
import asyncio
import logging
import math
import time
from datetime import datetime, timedelta
from zoneinfo import ZoneInfo

import httpx

from . import FIRMWARE
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.mbta")
API = "https://api-v3.mbta.com"
UA = {"User-Agent": "sensecap-mbta/0.2"}
BOSTON = ZoneInfo("America/New_York")
SUBWAY = ["Red", "Mattapan", "Orange", "Blue", "Green-B", "Green-C", "Green-D", "Green-E"]
RAIL = ["CR-Fairmount", "CR-Fitchburg", "CR-Worcester", "CR-Franklin", "CR-Greenbush", "CR-Haverhill",
        "CR-Kingston", "CR-Lowell", "CR-Needham", "CR-Newburyport", "CR-Providence", "CR-NewBedford"]
LINES = SUBWAY + RAIL
SHORT = {"Red": "RED", "Mattapan": "MATTAPAN", "Orange": "ORANGE", "Blue": "BLUE", "Green-B": "GREEN B",
         "Green-C": "GREEN C", "Green-D": "GREEN D", "Green-E": "GREEN E", "CR-Fairmount": "FAIRMOUNT",
         "CR-Fitchburg": "FITCHBURG", "CR-Worcester": "WORCESTER", "CR-Franklin": "FRANKLIN",
         "CR-Greenbush": "GREENBUSH", "CR-Haverhill": "HAVERHILL", "CR-Kingston": "KINGSTON",
         "CR-Lowell": "LOWELL", "CR-Needham": "NEEDHAM", "CR-Newburyport": "NEWBURYPORT",
         "CR-Providence": "PROVIDENCE", "CR-NewBedford": "FALL RIVER"}
DRAWN = {"DELAY", "SUSPENSION", "SHUTTLE", "DETOUR", "STOP_CLOSURE", "STATION_CLOSURE", "SERVICE_CHANGE",
         "CANCELLATION", "NO_SERVICE", "SNOW_ROUTE", "STOP_MOVE", "SCHEDULE_CHANGE"}
SEATS = {"MANY_SEATS_AVAILABLE": "MANY SEATS", "FEW_SEATS_AVAILABLE": "FEW SEATS", "EMPTY": "EMPTY",
         "STANDING_ROOM_ONLY": "STANDING", "CRUSHED_STANDING_ROOM_ONLY": "CRUSH", "FULL": "FULL",
         "NOT_ACCEPTING_PASSENGERS": "NOT BOARDING"}
STATUS = {"STOPPED_AT": "S", "INCOMING_AT": "I", "IN_TRANSIT_TO": "T"}
CHUNK = 3000


def rel(item, name):
    return ((item.get("relationships", {}).get(name, {}).get("data") or {}).get("id") or "")


def stamp(iso):
    return datetime.fromisoformat(iso).timestamp() if iso else None


def name_of(text, limit=22):
    text = clean(text, 60).upper().replace(" STREET", " ST").replace(" AVENUE", " AVE").replace(" SQUARE", " SQ")
    text = text.replace("GOVERNMENT CENTER", "GOVT CTR").replace(" CENTER", " CTR")
    return text[:limit].strip()


class Feed:
    def __init__(self, http):
        self.http = http
        self.parent = {}        # platform stop id -> station id without "place-"
        self.sets = {}          # kind -> list of rows
        self.due = {"v": 0, "p": 0, "c": 0, "a": 0, "f": 0}
        self.late = {}          # trip id -> minutes late (commuter rail)
        self.rail_rows, self.subway_rows = [], []
        self.revenue = 0

    async def get(self, path, **params):
        r = await self.http.get(API + path, params=params, headers=UA, timeout=30)
        r.raise_for_status()
        return r.json()

    async def load_stops(self):
        data = await self.get("/stops", **{"filter[route_type]": "0,1,2", "fields[stop]": "name"})
        for s in data["data"]:
            self.parent[s["id"]] = (rel(s, "parent_station") or s["id"]).removeprefix("place-")

    def station(self, stop_id):
        return self.parent.get(stop_id, stop_id.removeprefix("place-"))

    async def vehicles(self):
        data = await self.get("/vehicles", **{"filter[route_type]": "0,1,2", "include": "trip,stop",
                                              "fields[trip]": "headsign,name", "fields[stop]": "name"})
        inc = {(r["type"], r["id"]): r["attributes"] for r in data.get("included", [])}
        now, rows, revenue = time.time(), [], 0
        for item in data["data"]:
            a, line = item["attributes"], rel(item, "route")
            if line not in LINES or a.get("latitude") is None:
                continue
            if now - (stamp(a.get("updated_at")) or 0) > 900:
                continue
            trip_id = rel(item, "trip")
            trip = inc.get(("trip", trip_id), {})
            stop = inc.get(("stop", rel(item, "stop")), {})
            cars = a.get("carriages") or []
            seats = a.get("occupancy_status") or next((c.get("occupancy_status") for c in cars
                                                       if c.get("occupancy_status") in SEATS), None)
            rail = line.startswith("CR-")
            label = (trip.get("name") if rail else a.get("label")) or item["id"]
            mph = "" if a.get("speed") is None else str(round(a["speed"] * 2.237))
            late = self.late.get(trip_id)
            rev = a.get("revenue") != "NON_REVENUE"
            revenue += rev and not rail
            rows.append("\t".join(["v", clean(item["id"], 16), line, f"{a['latitude']:.5f}", f"{a['longitude']:.5f}",
                                   str(a.get("direction_id") or 0), STATUS.get(a.get("current_status"), "T"),
                                   name_of(stop.get("name")), name_of(trip.get("headsign")),
                                   clean(str(label), 14).upper(), mph, str(len(cars)) if cars else "",
                                   SEATS.get(seats, ""), "" if late is None else str(late), "1" if rev else "0"]))
        self.revenue = revenue
        self.sets["v"] = rows

    def _arrivals(self, data, lines, rail):
        inc = {(r["type"], r["id"]): r["attributes"] for r in data.get("included", [])}
        now, table, late = time.time(), {}, {}
        for p in data["data"]:
            a, line, trip_id = p["attributes"], rel(p, "route"), rel(p, "trip")
            t = stamp(a.get("arrival_time") or a.get("departure_time"))
            if line not in lines or t is None or a.get("schedule_relationship") in ("SKIPPED", "CANCELLED"):
                continue
            if rail and trip_id not in late:
                sched = inc.get(("schedule", rel(p, "schedule")), {})
                st = stamp(sched.get("arrival_time") or sched.get("departure_time"))
                if st is not None:
                    late[trip_id] = round((t - st) / 60)
            if t < now - 20 or t > now + 5400:
                continue
            if a.get("departure_time") is None:
                continue                       # the end of the line: nothing to board
            dest = name_of(inc.get(("trip", trip_id), {}).get("headsign"), 16)
            key = (self.station(rel(p, "stop")), line, a.get("direction_id") or 0, dest)
            table.setdefault(key, []).append(int(t - now))
        rows = []
        for (stop, line, d, dest), times in table.items():
            times.sort()
            times = [t for i, t in enumerate(times) if i == 0 or t - times[i - 1] > 45]   # one train, two platforms
            rows.append("\t".join(["p", stop, line, str(d), str(times[0]), str(times[1]) if len(times) > 1 else "", dest]))
        return rows, late

    async def predictions(self):
        data = await self.get("/predictions", **{
            "filter[route]": ",".join(SUBWAY), "include": "trip", "fields[trip]": "headsign",
            "fields[prediction]": "arrival_time,departure_time,direction_id,schedule_relationship"})
        self.subway_rows, _ = self._arrivals(data, SUBWAY, False)
        self.sets["p"] = self.subway_rows + self.rail_rows

    async def rail(self):
        data = await self.get("/predictions", **{
            "filter[route]": ",".join(RAIL), "include": "trip,schedule", "fields[trip]": "headsign",
            "fields[schedule]": "arrival_time,departure_time",
            "fields[prediction]": "arrival_time,departure_time,direction_id,schedule_relationship"})
        self.rail_rows, self.late = self._arrivals(data, RAIL, True)
        self.sets["p"] = self.subway_rows + self.rail_rows

    async def alerts(self):
        data = await self.get("/alerts", **{"filter[route_type]": "0,1,2", "filter[datetime]": "NOW"})
        rows = []
        for item in sorted(data["data"], key=lambda i: -i["attributes"].get("severity", 0)):
            a = item["attributes"]
            if a.get("effect") not in DRAWN or a.get("severity", 0) < 3:
                continue
            by_line = {}
            for e in a.get("informed_entity", []):
                if e.get("route") in LINES:
                    stops = by_line.setdefault(e["route"], [])
                    s = self.station(e["stop"]) if e.get("stop") else None
                    if s and s not in stops:
                        stops.append(s)
            for line, stops in by_line.items():
                rows.append("\t".join(["a", line, a["effect"].replace("_", " "), str(a.get("severity", 0)),
                                       ",".join(stops[:40]), clean(a.get("header") or "", 110).upper()]))
        self.sets["a"] = rows[:24]

    async def first_trains(self):
        day = (datetime.now(BOSTON) + timedelta(hours=3)).date().isoformat()   # the coming morning's service day
        data = await self.get("/schedules", **{
            "filter[route]": ",".join(SUBWAY), "filter[date]": day, "filter[stop_sequence]": "first",
            "filter[max_time]": "07:30", "sort": "departure_time", "include": "trip",
            "fields[trip]": "headsign", "fields[schedule]": "departure_time,direction_id", "page[limit]": "400"})
        inc = {r["id"]: r["attributes"] for r in data.get("included", []) if r["type"] == "trip"}
        best = {}
        for s in data["data"]:
            t = stamp(s["attributes"].get("departure_time"))
            key = (rel(s, "route"), s["attributes"].get("direction_id") or 0)
            if t and t > time.time() and (key not in best or t < best[key][0]):
                best[key] = (t, name_of(inc.get(rel(s, "trip"), {}).get("headsign"), 18))
        self.sets["f"] = ["\t".join(["f", line, str(d), str(int(t)), dest])
                          for (line, d), (t, dest) in sorted(best.items(), key=lambda kv: kv[1][0])]

    async def poll(self) -> list[str]:
        """Runs whatever is due; returns the kinds that have fresh rows."""
        if not self.parent:
            await self.load_stops()
        hour = datetime.now(BOSTON).hour
        plan = [("c", self.rail, 60, "p"), ("p", self.predictions, 45, "p"), ("a", self.alerts, 120, "a"),
                ("v", self.vehicles, 12, "v")]
        fresh = []
        for key, job, every, kind in plan:
            if time.monotonic() < self.due[key]:
                continue
            try:
                await job()
                self.due[key] = time.monotonic() + every
                if kind not in fresh:
                    fresh.append(kind)
            except (httpx.HTTPError, ValueError, KeyError, TypeError) as exc:
                log.warning("%s unavailable: %s", key, exc)
                self.due[key] = time.monotonic() + (65 if "429" in str(exc) else 20)
        thin = "v" in self.sets and self.revenue < 25 and (hour >= 23 or hour < 7)
        if thin and time.monotonic() >= self.due["f"]:
            try:
                await self.first_trains()
                self.due["f"] = time.monotonic() + 600
                fresh.append("f")
            except (httpx.HTTPError, ValueError, KeyError, TypeError) as exc:
                log.warning("first trains unavailable: %s", exc)
                self.due["f"] = time.monotonic() + 65
        elif not thin and self.sets.get("f"):
            self.sets["f"] = []
            self.due["f"] = 0
            fresh.append("f")
        return fresh

    def messages(self, kind) -> list[str]:
        offset = int(datetime.now(BOSTON).utcoffset().total_seconds())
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


# ---- map data for the firmware ------------------------------------------------------------------------
LAT0, LON0, UNIT = 42.2, -71.2, 5e-5          # header coordinates: 1/20000 degree from here
KEY_SUBWAY = ["Park Street", "North Station", "South Station", "Alewife", "Harvard", "Braintree", "Ashmont",
              "Mattapan", "Forest Hills", "Oak Grove", "Wonderland", "Airport", "Riverside", "Boston College",
              "Cleveland Circle", "Heath Street", "Union Square", "Medford/Tufts", "Kenmore", "JFK/UMass",
              "Quincy Center", "Back Bay", "Ruggles", "Davis", "Sullivan Square", "Maverick", "Kendall/MIT"]
KEY_RAIL = ["North Station", "South Station", "Worcester", "Lowell", "Haverhill", "Newburyport", "Rockport",
            "Wachusett", "Providence", "Wickford Junction", "Stoughton", "Forge Park/495", "Foxboro",
            "Needham Heights", "Greenbush", "Kingston", "Fall River Depot", "New Bedford", "Framingham", "Salem",
            "Fitchburg", "Brockton", "Middleborough/Lakeville", "Readville", "Beverly", "Anderson/Woburn",
            "Reading", "Attleboro", "Route 128"]


def decode(poly):
    pts, lat, lon, i = [], 0, 0, 0
    while i < len(poly):
        for which in (0, 1):
            shift = result = 0
            while True:
                b = ord(poly[i]) - 63
                i += 1
                result |= (b & 31) << shift
                shift += 5
                if b < 32:
                    break
            d = ~(result >> 1) if result & 1 else result >> 1
            if which == 0:
                lat += d
            else:
                lon += d
        pts.append((lat / 1e5, lon / 1e5))
    return pts


def metres(p):
    return (p[1] - LON0) * 111320 * math.cos(math.radians(42.35)), (p[0] - LAT0) * 111320


def simplify(pts, tol):
    xy = [metres(p) for p in pts]
    keep = [False] * len(pts)
    keep[0] = keep[-1] = True
    stack = [(0, len(pts) - 1)]
    while stack:
        a, b = stack.pop()
        ax, ay, bx, by = *xy[a], *xy[b]
        dx, dy = bx - ax, by - ay
        ll = dx * dx + dy * dy or 1e-9
        worst, at = 0, -1
        for i in range(a + 1, b):
            t = max(0, min(1, ((xy[i][0] - ax) * dx + (xy[i][1] - ay) * dy) / ll))
            d = math.hypot(xy[i][0] - ax - t * dx, xy[i][1] - ay - t * dy)
            if d > worst:
                worst, at = d, i
        if worst > tol:
            keep[at] = True
            stack += [(a, at), (at, b)]
    return [p for p, k in zip(pts, keep) if k]


def along(path_xy, cum, p):
    """Distance along the path (m) of the point nearest to p, and how far off it is."""
    best = (1e18, 0)
    for i in range(len(path_xy) - 1):
        ax, ay, bx, by = *path_xy[i], *path_xy[i + 1]
        dx, dy = bx - ax, by - ay
        ll = dx * dx + dy * dy or 1e-9
        t = max(0, min(1, ((p[0] - ax) * dx + (p[1] - ay) * dy) / ll))
        d = math.hypot(p[0] - ax - t * dx, p[1] - ay - t * dy)
        if d < best[0]:
            best = (d, cum[i] + t * math.sqrt(ll))
    return best[1], best[0]


def coast_arrays():
    """Coastline and the Charles and Mystic rivers from OpenStreetMap (ODbL): a detailed set for the subway
    maps and a coarse one for the commuter rail map. Each run: first point, count."""
    url = "https://overpass-api.de/api/interpreter"
    q = ('[out:json][timeout:170];(way["natural"="coastline"](41.4,-72.0,42.95,-70.4);'
         'way["natural"="water"]["name"~"^(Charles River|Mystic River|Fort Point Channel|Chelsea River)"]'
         '(42.30,-71.20,42.43,-70.98);'
         'relation["natural"="water"]["name"~"^(Charles River|Mystic River)"](42.30,-71.20,42.43,-70.98););out geom;')
    with httpx.Client(headers=UA, timeout=200) as h:
        r = h.post(url, data={"data": q})
        r.raise_for_status()
        els = r.json()["elements"]
    ways = []
    for e in els:
        if e["type"] == "way":
            ways.append([(g["lat"], g["lon"]) for g in e["geometry"]])
        else:
            ways += [[(g["lat"], g["lon"]) for g in m["geometry"]] for m in e.get("members", []) if m.get("geometry")]
    out = []
    for name, tol, box, least in (("COAST", 10, (42.17, -71.30, 42.47, -70.93), 150),
                                  ("SHORE", 110, (41.4, -72.0, 42.95, -70.4), 2500)):
        pts, runs = [], []
        for w in ways:
            w = [p for p in w if box[0] <= p[0] <= box[2] and box[1] <= p[1] <= box[3]]
            if len(w) < 2:
                continue
            xy = [metres(p) for p in w]
            if sum(math.dist(a, b) for a, b in zip(xy, xy[1:])) < least:
                continue
            s = simplify(w, tol)
            runs.append((len(pts), len(s)))
            pts += s
        q16 = lambda v, o: max(-32767, min(32767, round((v - o) / UNIT)))
        out.append(f"// OpenStreetMap coastline and rivers (ODbL), simplified to {tol} m.")
        out.append(f"static const int16_t {name}[][2] = {{")
        cells = [f"{{{q16(p[0], LAT0)},{q16(p[1], LON0)}}}" for p in pts]
        out += ["  " + ",".join(cells[i:i + 10]) + "," for i in range(0, len(cells), 10)]
        out += ["};", f"static const uint16_t {name}_RUNS[][2] = {{"]
        cells = [f"{{{a},{n}}}" for a, n in runs]
        out += ["  " + ",".join(cells[i:i + 12]) + "," for i in range(0, len(cells), 12)]
        out.append("};")
        print(name, len(pts), "points", len(runs), "runs")
    return out


def make_map():
    http = httpx.Client(headers=UA, timeout=40)

    def get(path, **params):
        r = http.get(API + path, params=params)
        r.raise_for_status()
        time.sleep(3.2)                          # stay under the keyless limit
        return r.json()

    routes = {r["id"]: r["attributes"] for r in get("/routes", **{"filter[type]": "0,1,2"})["data"]}
    stops, order, paths = {}, [], []            # id -> record; ids in table order; (line index, points, [(s, stop)])
    for li, line in enumerate(LINES):
        members = []
        for s in get("/stops", **{"filter[route]": line})["data"]:
            a = s["attributes"]
            if s["id"] not in stops:
                stops[s["id"]] = {"name": a["name"], "lat": a["latitude"], "lon": a["longitude"], "lines": 0}
                order.append(s["id"])
            stops[s["id"]]["lines"] |= 1 << li
            members.append(s["id"])
        data = get("/route_patterns", **{"filter[route]": line, "filter[canonical]": "true",
                                         "filter[direction_id]": "0", "include": "representative_trip.shape"})
        inc = {(r["type"], r["id"]): r for r in data["included"]}
        for pat in data["data"]:
            trip = inc[("trip", rel(pat, "representative_trip"))]
            pts = simplify(decode(inc[("shape", rel(trip, "shape"))]["attributes"]["polyline"]),
                           25 if line.startswith("CR-") else 6)
            xy = [metres(p) for p in pts]
            cum = [0.0]
            for a, b in zip(xy, xy[1:]):
                cum.append(cum[-1] + math.hypot(b[0] - a[0], b[1] - a[1]))
            on = []
            for sid in members:
                s, off = along(xy, cum, metres((stops[sid]["lat"], stops[sid]["lon"])))
                if off < 250:
                    on.append((s, sid))
            on.sort()
            paths.append((li, pts, on, pat["attributes"]["name"]))
    q = lambda v, o: round((v - o) / UNIT)
    out = ["// MBTA line geometry and stations, written by `python -m sensecap.mbta --make-map` from the MBTA V3 API",
           "// (route pattern shapes and stops; MassDOT developer licence). Coordinates: 1/20000 degree from",
           f"// {LAT0} N, {-LON0} W. PSTOPS lists each path's stations in order with their distance along it (m).",
           "#pragma once", "#include <cstdint>", "namespace mbta {",
           "struct Line { const char *id, *name, *to0, *to1; uint32_t rgb; uint8_t rail; };",
           "struct Path { uint8_t line; uint16_t first, count, sfirst, scount; };",
           "struct Stop { const char *id, *name; int16_t lat, lon; uint32_t lines; uint8_t key; };  // key: 1 subway map, 2 rail map",
           "struct PStop { uint16_t stop; float s; };",
           "static const Line LINES[] = {"]
    for line in LINES:
        r = routes[line]
        d = [name_of(x, 20) for x in r["direction_destinations"]]
        colour = int(r["color"], 16)
        out.append(f'  {{"{line}", "{SHORT[line]}", "{d[0]}", "{d[1]}", 0x{colour:06X}, {int(line.startswith("CR-"))}}},')
    out += ["};", "static const int16_t TRACK[][2] = {"]
    first, table, sfirst, srows = 0, [], 0, []
    for li, pts, on, name in paths:
        out.append(f"  // {name}")
        cells = [f"{{{q(p[0], LAT0)},{q(p[1], LON0)}}}" for p in pts]
        out += ["  " + ",".join(cells[i:i + 10]) + "," for i in range(0, len(cells), 10)]
        table.append(f"  {{{li}, {first}, {len(pts)}, {sfirst}, {len(on)}}},")
        srows += [f"{{{order.index(sid)},{s:.0f}}}" for s, sid in on]
        first += len(pts)
        sfirst += len(on)
    out += ["};", "static const Path PATHS[] = {"] + table + ["};", "static const PStop PSTOPS[] = {"]
    out += ["  " + ",".join(srows[i:i + 8]) + "," for i in range(0, len(srows), 8)]
    out += ["};", "static const Stop STOPS[] = {"]
    for sid in order:
        s = stops[sid]
        key = (1 if s["name"] in KEY_SUBWAY else 0) | (2 if s["name"] in KEY_RAIL else 0)
        out.append(f'  {{"{sid.removeprefix("place-")}", "{name_of(s["name"])}", {q(s["lat"], LAT0)}, {q(s["lon"], LON0)}, '
                   f'0x{s["lines"]:X}, {key}}},')
    out += ["};"] + coast_arrays() + ["}  // namespace mbta", ""]
    (FIRMWARE / "mbta_tracks.h").write_text("\n".join(out), encoding="utf-8")
    print(f"{len(paths)} paths, {first} points, {len(order)} stations")


# ---- main loop ----------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_mbta", "sensecap-mbta")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        linked = None
        while True:
            fresh = await feed.poll()
            if screen and screen.service is not linked:        # just (re)connected: send every set
                linked = screen.service
                fresh = [k for k in "apfv" if k in feed.sets]
            for kind in sorted(fresh, key="apfv".index):
                for msg in feed.messages(kind):
                    if screen:
                        if not await screen.send(msg):
                            linked = None
                            break
                    else:
                        print(msg)
                        print("====")
            if not screen and args.once:
                return
            await asyncio.sleep(1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-mbta.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update of every set and exit")
    ap.add_argument("--make-map", action="store_true", help="rewrite firmware/mbta_tracks.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("mbta", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
