"""Feeds the Departures firmware (departures.yaml): one split-flap board for every way out of Portland, Maine.

Trains   Amtrak Downeaster at Portland: timetable from Amtrak's GTFS and live times from Amtraker, both through
         downeaster.py's own code. Real delays; SCHEDULED until the train is running.
Ferries  Casco Bay Lines timetable (their GTFS, through harbor.py, with the gate), and the real moment a boat
         leaves or reaches the terminal from AIS when harbor.py's stream has a key (aisstream.io, the key
         Situation Room already has). No live delay exists for ferries: rows say SCHEDULED, AT PIER, DEPARTED.
Flights  There is no free keyless airline schedule, so nothing here comes from one. Aircraft are watched
         around the Jetport (the local plane service at http://127.0.0.1:8074 and adsb.fi open data within
         15 nm, one request every 15 s): one seen leaving the runway is DEPARTED, one seen landing is LANDED,
         one moving on the ground is TAXIING. Destinations and airlines come from adsbdb.com by callsign
         (cached in logs/departures_lookup.json) and are used only when the route starts or ends at PWM.
         Every sighting goes into logs/departures_flights.json (14 days). A callsign seen on the same weekday
         in the past two weeks, or on three of the last seven days, gives a row at its usual time marked
         EXPECTED; it becomes TAXIING or DEPARTED only when the aircraft is seen. Until something has been
         learned the board says LEARNING FLIGHTS. Gates are not published anywhere free: none are shown.
Buses    Not included (no free schedule feed was found for Concord Coach or Greyhound).

Lines sent to the `set_departures` action (tab-separated, chunks of about 3 kB, between `b r` and `e r`):
  clock unix_time utc_offset_s
  r  key board(D departures, A arrivals) mode(A air, R rail, F ferry) unix_time time place carrier status
     tone(G good, A late, R cancelled, D done or not live, W plain) detail_1 detail_2 detail_3

Run: uv run python -m sensecap.departures [--host sensecap-departures.local] [--print] [--once]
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
import statistics
import time
import zipfile

import httpx

from . import LOGS
from . import downeaster, harbor, planes
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.departures")
UA = {"User-Agent": "sensecap-departures/0.1"}
ADSBFI = f"https://opendata.adsb.fi/api/v2/lat/{planes.LAT0}/lon/{planes.LON0}/dist/15"
FLIGHTS, LOOKUP = LOGS / "departures_flights.json", LOGS / "departures_lookup.json"
NET_EVERY, SVC_EVERY, RAIL_EVERY, SEND_EVERY, CHUNK = 15.0, 5.0, 60.0, 20.0, 3000
KEEP_DAYS, LINGER = 14, 20 * 60
CITY = {"PHILADELPHIA": "PHILA", "WASHINGTON": "WASHINGTON", "NEW YORK": "NEW YORK", "CHARLOTTE": "CHARLOTTE",
        "FORT LAUDERDALE": "FT LAUDERD", "MINNEAPOLIS": "MINNEAPOLIS", "ST. PETERSBURG": "ST PETE"}
AIRLINE_WORDS = (" AIR LINES", " AIRLINES", " AIRWAYS", " AIRLINE")


def text(s, limit=40) -> str:
    s = clean(str(s or ""), 200).upper()
    return re.sub(r"[^A-Z0-9 .,:!?\-+/'%()]", "", s).strip()[:limit].rstrip()


def hm(t: dt.datetime | None) -> str:
    return f"{t.hour % 12 or 12}:{t.minute:02d}{'A' if t.hour < 12 else 'P'}" if t else ""


def row(key, board, mode, at: dt.datetime | None, place, carrier, status, tone, *detail, shown: dt.datetime | None = None):
    return {"key": key, "board": board, "mode": mode, "at": at.timestamp() if at else 2 ** 31 - 1,
            "time": hm(shown or at), "place": text(place, 11), "carrier": text(carrier, 10), "status": text(status, 10),
            "tone": tone, "detail": [text(d, 38) for d in detail][:3]}


# ---- trains ------------------------------------------------------------------------------------------------
class Rail:
    def __init__(self, http):
        self.http = http
        self.tt = downeaster.Timetable()
        self.live: list[dict] | None = None
        self.at = 0.0

    async def poll(self):
        if time.time() - self.at < RAIL_EVERY:
            return
        self.at = time.time()
        await self.tt.refresh(self.http)
        self.live = await downeaster.fetch_live(self.http)

    def rows(self, now: dt.datetime) -> list[dict]:
        if not self.tt.trips:
            return []
        smi = downeaster.station_miles(self.tt)
        views = {}
        for t in self.live or []:
            if t.get("trainState") in ("Active", "Predeparture", "Completed"):
                v = downeaster.live_view(t, self.tt, smi, now)
                v["msg"] = f"{t.get('statusMsg') or ''} {' '.join(str(a) for a in t.get('alerts') or [])}".upper()
                views[(v["num"], v["origin_day"])] = v
        out = []
        for run in self.tt.runs_on(now):
            if "POR" not in run["at"]:
                continue
            first, final = run["stops"][0][0], run["stops"][-1][0]
            lv = views.get((run["num"], run["at"][first][1].date()))
            s = (lv or {}).get("stations", {}).get("POR") or {}
            for board, idx, other in (("D", 1, final), ("A", 0, first)):
                if other == "POR":
                    continue
                sched = run["at"]["POR"][idx]
                est = downeaster.parse_ts(s.get("dep" if board == "D" else "arr")) or sched
                late = round((est - sched).total_seconds() / 60)
                gone = s.get("status") == "Departed" or (board == "A" and s.get("status") == "Station")
                if gone and (now - est).total_seconds() > LINGER:
                    continue
                if not gone and (est < now - dt.timedelta(minutes=30) or sched > now + dt.timedelta(hours=14)):
                    continue
                if lv and "CANCEL" in lv["msg"]:
                    status, tone = "CANCELLED", "R"
                elif gone:
                    status, tone = ("DEPARTED" if board == "D" else "ARRIVED"), "D"
                elif not lv:
                    status, tone = "SCHEDULED", "W"
                elif board == "D" and s.get("status") == "Station":
                    status, tone = "BOARDING", "G"
                elif late >= 5:
                    status, tone = f"DELAYED {late}", "A"
                else:
                    status, tone = "ON TIME", "G"
                name = downeaster.NAME.get(other, other)
                where = f"{'TO' if board == 'D' else 'FROM'} {name}"
                times = f"SCHEDULED {hm(sched)}" + (f"  EXPECTED {hm(est)}" if lv and not gone else f"  ACTUAL {hm(est)}" if gone else "")
                out.append(row(f"R{run['num']}{board}{sched:%d}", board, "R", est if gone else sched, name, f"AMTRAK {run['num']}",
                               status, tone, f"AMTRAK DOWNEASTER {run['num']} {where}", times,
                               "AMTRAK TRACKER, LIVE" if lv else "AMTRAK TIMETABLE", shown=sched))
        return out


# ---- ferries -----------------------------------------------------------------------------------------------
class Ferries:
    def __init__(self, http):
        self.http = http
        self.tt = harbor.Timetable()
        self.ships = harbor.Ships()
        self.ends: dict[str, tuple] = {}     # trip -> (first stop, departure s, last stop, arrival s)
        self.loaded = 0.0
        self.at = 0.0

    async def poll(self):
        if time.time() - self.at < 3600:
            return
        self.at = time.time()
        await self.tt.refresh(self.http)
        if self.tt.loaded_at != self.loaded:
            self.loaded = self.tt.loaded_at
            try:
                with zipfile.ZipFile(harbor.GTFS_FILE) as z:
                    ends: dict[str, list] = {}
                    for r in csv.DictReader(io.TextIOWrapper(z.open("stop_times.txt"), encoding="utf-8-sig")):
                        def secs(v):
                            h, m, s = (int(x) for x in v.split(":"))
                            return h * 3600 + m * 60 + s
                        seq, e = int(r["stop_sequence"]), ends.setdefault(r["trip_id"], [None, None])
                        if e[0] is None or seq < e[0][0]:
                            e[0] = (seq, r["stop_id"], secs(r["departure_time"]))
                        if e[1] is None or seq > e[1][0]:
                            e[1] = (seq, r["stop_id"], secs(r["arrival_time"]))
                    self.ends = {t: (e[0][1], e[0][2], e[1][1], e[1][2]) for t, e in ends.items()}
            except (OSError, KeyError, ValueError, zipfile.BadZipFile) as exc:
                log.info("ferry stop times unreadable (%s)", exc)

    def is_terminal(self, stop: str) -> bool:
        return stop == "1" or (self.tt.stops.get(stop, {}).get("parent_station") == "1")

    def rows(self, now: dt.datetime) -> list[dict]:
        out = []
        events = [e for e in self.ships.events if e["where"] == "PORTLAND"]
        at_pier = {text(s.get("name"), 20) for s in self.ships.ships.values() if s.get("at") == "PORTLAND"}
        ais = self.ships.connected
        for back in (-1, 0, 1):
            day = now.date() + dt.timedelta(days=back)
            base = dt.datetime.combine(day, dt.time()).replace(tzinfo=now.tzinfo)
            for tid, t in self.tt.trips.items():
                if tid not in self.ends or not self.tt.runs(day, t["service_id"]):
                    continue
                s0, dep, s1, arr = self.ends[tid]
                boats = harbor.BLOCK_BOAT.get(t.get("block_id", ""), ())
                run = text(t.get("trip_short_name") or t.get("trip_headsign"), 22)
                for board, stop, secs, what in (("D", s0, dep, "DEP"), ("A", s1, arr, "ARR")):
                    if not self.is_terminal(stop):
                        continue
                    when = base + dt.timedelta(seconds=secs)
                    if when > now + dt.timedelta(hours=14) or when < now - dt.timedelta(minutes=45):
                        continue
                    seen = next((e for e in events if e["what"] == what and abs(e["t"] - when.timestamp()) < 12 * 60
                                 and (not boats or e["boat"] in boats)), None)
                    if seen:
                        if now.timestamp() - seen["t"] > LINGER:
                            continue
                        status, tone = ("DEPARTED" if board == "D" else "ARRIVED"), "D"
                        src = f"SEEN ON AIS {hm(dt.datetime.fromtimestamp(seen['t']).astimezone())}  {seen['boat']}"
                    elif when < now - dt.timedelta(minutes=3):
                        continue                                  # time has passed and nothing was seen: say nothing
                    elif board == "D" and any(b in at_pier for b in boats) and (when - now).total_seconds() < 20 * 60:
                        status, tone, src = "AT PIER", "G", "BOAT SEEN AT THE TERMINAL ON AIS"
                    else:
                        status, tone = "SCHEDULED", "W"
                        src = "TIMETABLE, AIS WATCHING" if ais else "TIMETABLE ONLY, NO AIS"
                    gate = text(self.tt.stops.get(stop, {}).get("stop_name"), 12)
                    nums = "/".join(re.findall(r"\d", gate)) if gate.startswith("GATE") else ""
                    gate = f"GATE {nums}" if nums else ""
                    place = {"PK": "PEAKS ISL", "DB": "DOWN BAY", "IB": "DIAMONDS"}.get(t.get("route_id", ""), "ISLANDS")
                    out.append(row(f"F{board}{when:%d%H%M}{t.get('block_id', '')}", board, "F", when, place,
                                   "CASCO BAY" if not gate else f"CBL {gate}" if len(gate) < 7 else f"CBL G {nums}", status, tone,
                                   f"CASCO BAY LINES  {run}", f"{gate}  {' OR '.join(boats)}".strip(), src))
        return out


# ---- flights -----------------------------------------------------------------------------------------------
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
        except OSError:
            pass


class Flights:
    AIRLINER = re.compile(r"^[A-Z]{3}\d{1,4}[A-Z]{0,2}$")

    def __init__(self, http):
        self.http = http
        self.look = Lookup(http)
        self.seen: dict[str, dict] = {}       # hex -> what the aircraft has been doing
        self.events: list[dict] = []          # {"cs", "kind" D/A, "t", "type"}
        self.net_at = self.svc_at = 0.0
        self.heard = 0.0
        try:
            self.events = [e for e in json.loads(FLIGHTS.read_text(encoding="utf-8"))
                           if time.time() - e["t"] < KEEP_DAYS * 86400]
        except (OSError, ValueError, KeyError):
            pass

    def save(self):
        try:
            LOGS.mkdir(exist_ok=True)
            FLIGHTS.write_text(json.dumps(self.events), encoding="utf-8")
        except OSError:
            pass

    async def poll(self):
        now = time.time()
        got = []
        if now - self.svc_at >= SVC_EVERY:
            self.svc_at = now
            try:
                d = (await self.http.get(planes.PLANESVC, timeout=3)).json()
                got += d.get("aircraft") or []
            except Exception:
                pass
        if now - self.net_at >= NET_EVERY:
            self.net_at = now
            try:
                r = await self.http.get(ADSBFI, headers=UA, timeout=10)
                if r.status_code == 429:
                    self.net_at = now + 120
                else:
                    got += r.json().get("aircraft") or r.json().get("ac") or []
                    self.heard = now
            except Exception as exc:
                log.debug("adsb.fi failed: %s", exc)
        for raw in got:
            p = planes.from_readsb(raw, now)
            if p and self.AIRLINER.match(p["callsign"]):
                self.watch(p, now)
        for h, a in list(self.seen.items()):
            # last heard low and descending at the field, then silent: it landed
            if a["state"] == "air" and a.get("short_final") and now - a["t"] > 90:
                self.event(a, "A", a["short_final"])
                a["state"] = "landed"
            if now - a["t"] > 1800:
                del self.seen[h]

    def watch(self, p: dict, now: float):
        x, y = planes.xy(p["lat"], p["lon"])
        dist = math.hypot(x, y)
        agl = (p["alt"] or 0) - planes.FIELD_FT
        on_field = (p["ground"] or agl < 150) and dist < 1.8
        a = self.seen.get(p["hex"])
        if a is None:
            a = self.seen[p["hex"]] = {"cs": p["callsign"], "state": "ground" if on_field else "air", "first": now,
                                       "type": p["type"]}
            # first heard already climbing out of the field: it has just left
            if not on_field and dist < 4 and agl < 2500 and (p["vr"] or 0) > 500 and (p["gs"] or 0) > 100:
                self.event(a, "D", now)
                a["state"] = "left"
        if a["cs"] != p["callsign"]:                 # the same airframe on its next flight
            a.update(cs=p["callsign"], state="ground" if on_field else "air", short_final=None)
        a.update(t=now, gs=p["gs"] or 0, type=p["type"] or a.get("type", ""))
        if a["state"] == "ground" and not on_field and agl > 400 and dist < 12:
            self.event(a, "D", now)
            a["state"] = "left"
        elif a["state"] == "air":
            if on_field:
                self.event(a, "A", now)
                a["state"] = "landed"
            else:
                a["short_final"] = now if (agl < 800 and dist < 3 and (p["vr"] or 0) < -200) else None
        self.look.want("route", p["callsign"])

    def event(self, a: dict, kind: str, t: float):
        if any(e["cs"] == a["cs"] and e["kind"] == kind and abs(e["t"] - t) < 3 * 3600 for e in self.events):
            return
        self.events.append({"cs": a["cs"], "kind": kind, "t": t, "type": a.get("type", "")})
        self.events = [e for e in self.events if time.time() - e["t"] < KEEP_DAYS * 86400]
        log.info("flight %s %s", a["cs"], "departed" if kind == "D" else "landed")
        self.save()

    def route(self, cs: str, kind: str) -> tuple[str, str, str]:
        """(place for the board, airline, full place) when adsbdb's route really starts or ends at Portland."""
        r = self.look.route(cs)
        if not r:
            self.look.want("route", cs)
            return "", "", ""
        if kind == "D" and r.get("orig") == "PWM":
            name, code = r.get("dest_name"), r.get("dest")
        elif kind == "A" and r.get("dest") == "PWM":
            name, code = r.get("orig_name"), r.get("orig")
        else:
            return "", text(r.get("airline"), 24), ""
        name = text(name, 24)
        return CITY.get(name, name[:11]), text(r.get("airline"), 24), f"{name} {code}"

    def rows(self, now: dt.datetime) -> list[dict]:
        out = []
        ts = now.timestamp()
        today = now.date()

        def local(t):
            return dt.datetime.fromtimestamp(t).astimezone()

        def flight_row(cs, kind, at, status, tone, why):
            place, airline, full = self.route(cs, kind)
            short = airline
            for w in AIRLINE_WORDS:
                short = short.replace(w, "")
            where = f"{'TO' if kind == 'D' else 'FROM'} {full}" if full else "ROUTE NOT KNOWN"
            return row(f"A{kind}{cs}{at:%d}", kind, "A", at, place or "NOT KNOWN", cs, status, tone,
                       f"{short or 'AIRLINE NOT KNOWN'}  {cs}", where, why)

        done = set()
        for e in self.events:                        # what was really seen in the last minutes
            if ts - e["t"] < LINGER:
                done.add((e["cs"], e["kind"]))
                out.append(flight_row(e["cs"], e["kind"], local(e["t"]), "DEPARTED" if e["kind"] == "D" else "LANDED", "D",
                                      "SEEN BY RADIO"))
        taxi = {a["cs"] for a in self.seen.values() if a["state"] == "ground" and a.get("gs", 0) > 3 and ts - a["t"] < 60}
        # the learned timetable: where a callsign has been seen before at this time of the week
        by: dict[tuple, list] = {}
        for e in self.events:
            d = local(e["t"])
            if d.date() != today or ts - e["t"] > 3 * 3600:
                by.setdefault((e["cs"], e["kind"]), []).append(d)
        for (cs, kind), seen in by.items():
            if (cs, kind) in done:
                continue
            same = [d for d in seen if d.weekday() == today.weekday() and d.date() != today]
            week = [d for d in seen if 0 < (today - d.date()).days <= 7]
            use = same or (week if len({d.date() for d in week}) >= 3 else [])
            if not use:
                continue
            minute = round(statistics.median(d.hour * 60 + d.minute for d in use) / 5) * 5
            at = dt.datetime.combine(today, dt.time()).replace(tzinfo=now.tzinfo) + dt.timedelta(minutes=minute)
            if any(e["cs"] == cs and e["kind"] == kind and abs(e["t"] - at.timestamp()) < 3 * 3600 for e in self.events):
                continue                              # already happened today
            if at < now - dt.timedelta(minutes=60) or at > now + dt.timedelta(hours=14):
                continue
            moving = kind == "D" and cs in taxi
            out.append(flight_row(cs, kind, at, "TAXIING" if moving else "EXPECTED", "G" if moving else "W",
                                  f"EXPECTED FROM {len(use)} PAST DAY{'S' if len(use) != 1 else ''}, NOT A SCHEDULE"))
            done.add((cs, kind))
        for a in self.seen.values():                  # moving on the ground with no usual time yet
            if a["cs"] in taxi and (a["cs"], "D") not in done and ts - a["first"] < 2400:
                out.append(flight_row(a["cs"], "D", now, "TAXIING", "G", "SEEN BY RADIO ON THE GROUND"))
        days = len({local(e["t"]).date() for e in self.events})
        for board in "DA":
            if not any(r["board"] == board for r in out):
                out.append(row(f"L{board}", board, "A", None, "LEARNING", "FLIGHTS", f"DAY {min(KEEP_DAYS, days + 1)}/{KEEP_DAYS}",
                               "D", "FLIGHTS ARE LEARNED BY WATCHING", "THE JETPORT FOR TWO WEEKS",
                               "NO AIRLINE SCHEDULE IS USED"))
        return out


# ---- the board ---------------------------------------------------------------------------------------------
class Board:
    def __init__(self, http):
        self.rail, self.ferries, self.flights = Rail(http), Ferries(http), Flights(http)

    async def poll(self):
        await self.rail.poll()
        await self.ferries.poll()
        await self.flights.poll()

    def messages(self) -> list[str]:
        now = dt.datetime.now().astimezone()
        rows = self.rail.rows(now) + self.ferries.rows(now) + self.flights.rows(now)
        rows.sort(key=lambda r: (r["at"], r["key"]))
        lines = [f"clock\t{int(time.time())}\t{int(now.utcoffset().total_seconds())}", "b\tr"]
        for board in "DA":
            for r in [r for r in rows if r["board"] == board][:36]:
                lines.append("\t".join(["r", r["key"], board, r["mode"], f"{r['at']:.0f}", r["time"], r["place"], r["carrier"],
                                        r["status"], r["tone"]] + r["detail"]))
        lines.append("e\tr")
        out, part, size = [], [], 0
        for line in lines:
            if part and size + len(line) > CHUNK:
                out.append("\n".join(part))
                part, size = [], 0
            part.append(line)
            size += len(line) + 1
        out.append("\n".join(part))
        return out


async def run(args):
    screen = None if args.print else Screen(args.host, "set_departures", "sensecap-departures")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        board = Board(http)
        tasks = [asyncio.create_task(board.flights.look.worker()), asyncio.create_task(harbor.ais_loop(board.ferries.ships))]
        last_send, linked, started = 0.0, None, time.time()
        try:
            while True:
                await board.poll()
                due = time.time() - last_send >= SEND_EVERY or (screen and screen.service is not linked)
                if args.once and time.time() - started < args.settle:
                    due = False
                if due:
                    last_send = time.time()
                    if screen:
                        linked = screen.service
                    for msg in board.messages():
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
        finally:
            for t in tasks:
                t.cancel()
            board.flights.look.save()
            board.flights.save()
            board.ferries.ships.save()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-departures.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--settle", type=int, default=20, help="with --once: seconds to watch before printing")
    args = ap.parse_args()
    setup_logging("departures", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
