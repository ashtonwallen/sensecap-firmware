"""Feeds the Downeaster firmware (downeaster.yaml): Amtrak Downeaster trains between Brunswick and Boston.

Live: Amtraker (https://api-v3.amtraker.com/v3/trains, free, no key; it republishes Amtrak's own train
tracker), polled once a minute. Timetable: Amtrak's public GTFS (https://content.amtrak.com/content/gtfs/GTFS.zip),
cached in logs/ and refreshed weekly; only the Downeaster is kept from it.

Train positions are sent as statute miles along the line from Brunswick (Boston is about 144); the firmware
has the same track baked in and moves trains along it between updates.

Lines sent to the `set_downeaster` action (tab-separated):
  src  <LIVE|NO DATA>  count
  tr   num dir mi mph age_s late_min next_code next_eta state orig dest last_code last_time orig_time dest_eta
  up   num dir from_code time to_code               (next trains not yet running)
  st   code served n1 t1 l1 n2 t2 l2 s1 t1 l1 s2 t2 l2   (next two each way: train, time, minutes late or -)
  pb   dir num sched est status                       (Portland board, up to four each way)
dir: N to Brunswick, S to Boston. state: RUN, STOP (at a station), PRE (not left yet).

Run: uv run python -m sensecap.downeaster [--host sensecap-downeaster.local] [--print] [--once]
     uv run python -m sensecap.downeaster --make-map   (prints the map arrays for firmware/downeaster.h)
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

import httpx

from . import LOGS
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.downeaster")

UA = {"User-Agent": "sensecap-downeaster/0.1"}
AMTRAKER = "https://api-v3.amtraker.com/v3/trains"
GTFS_URL = "https://content.amtrak.com/content/gtfs/GTFS.zip"
GTFS_FILE = LOGS / "downeaster_gtfs.zip"
POLL_EVERY, SEND_EVERY = 60.0, 20.0

# line order, Brunswick first; Old Orchard Beach is seasonal
STATIONS = [("BRK", "BRUNSWICK", 43.911388, -69.965541), ("FRE", "FREEPORT", 43.855035, -70.102358),
            ("POR", "PORTLAND", 43.654097, -70.291258), ("ORB", "OLD ORCHARD", 43.514326, -70.376225),
            ("SAO", "SACO", 43.496191, -70.449139), ("WEM", "WELLS", 43.320836, -70.612192),
            ("DOV", "DOVER", 43.197968, -70.878361), ("DHM", "DURHAM", 43.139328, -70.936013),
            ("EXR", "EXETER", 42.98102, -70.9587), ("HHL", "HAVERHILL", 42.773297, -71.086375),
            ("WOB", "WOBURN", 42.517358, -71.143823), ("BON", "BOSTON", 42.366235, -71.061122)]
NAME = {c: n for c, n, _, _ in STATIONS}

# map projection (screen px), shared with downeaster.h through --make-map
LAT_TOP, LAT_BOT, Y_TOP, Y_BOT = 43.98, 42.30, 44, 344
K_LAT = (Y_BOT - Y_TOP) / (LAT_TOP - LAT_BOT)
K_LON = K_LAT * math.cos(math.radians((LAT_TOP + LAT_BOT) / 2))
LON_MID, X_MID = -70.56, 236


def to_px(lat: float, lon: float) -> tuple[float, float]:
    return X_MID + (lon - LON_MID) * K_LON, Y_TOP + (LAT_TOP - lat) * K_LAT


def miles(a, b) -> float:
    la1, lo1, la2, lo2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    h = math.sin((la2 - la1) / 2) ** 2 + math.cos(la1) * math.cos(la2) * math.sin((lo2 - lo1) / 2) ** 2
    return 2 * 3958.8 * math.asin(math.sqrt(min(1.0, h)))


def hm(t: dt.datetime | None) -> str:
    if not t:
        return ""
    return f"{t.hour % 12 or 12}:{t.minute:02d}"


def text(s, limit=30) -> str:
    import re
    s = clean(str(s or ""), limit).upper()
    return re.sub(r"[^A-Z0-9 .,:!?\-+/'%()<>]", "", s)


def parse_ts(s: str | None) -> dt.datetime | None:
    if not s:
        return None
    try:
        return dt.datetime.fromisoformat(s)
    except ValueError:
        return None


# ---- timetable ------------------------------------------------------------------------------------
class Timetable:
    """Downeaster trips from Amtrak's GTFS: number, direction, stop times (seconds into the service day)."""

    def __init__(self):
        self.trips: list[dict] = []
        self.services: dict[str, dict] = {}
        self.exceptions: dict[tuple[str, str], int] = {}
        self.shape: list[tuple[float, float]] = []     # Brunswick -> Boston
        self.cum: list[float] = []
        self.loaded_at = 0.0

    async def refresh(self, http: httpx.AsyncClient):
        try:
            fresh = GTFS_FILE.exists() and time.time() - GTFS_FILE.stat().st_mtime < 7 * 86400
        except OSError:
            fresh = False
        if not fresh:
            try:
                r = await http.get(GTFS_URL, headers=UA, timeout=120, follow_redirects=True)
                r.raise_for_status()
                LOGS.mkdir(exist_ok=True)
                GTFS_FILE.write_bytes(r.content)
                log.info("Amtrak timetable downloaded (%d MB)", len(r.content) // 1_000_000)
            except Exception as exc:
                log.info("Amtrak timetable download failed (%s)", type(exc).__name__)
        if GTFS_FILE.exists() and GTFS_FILE.stat().st_mtime > self.loaded_at:
            await asyncio.to_thread(self.load)

    def load(self):
        try:
            with zipfile.ZipFile(GTFS_FILE) as z:
                def rows(name):
                    if name not in z.namelist():
                        return
                    yield from csv.DictReader(io.TextIOWrapper(z.open(name), encoding="utf-8-sig"))
                route = next(r["route_id"] for r in rows("routes.txt") if r.get("route_long_name") == "Downeaster")
                trips = {r["trip_id"]: r for r in rows("trips.txt") if r["route_id"] == route}
                self.services = {r["service_id"]: r for r in rows("calendar.txt")}
                self.exceptions = {(r["service_id"], r["date"]): int(r["exception_type"])
                                   for r in rows("calendar_dates.txt")}
                times: dict[str, list] = {t: [] for t in trips}
                for r in rows("stop_times.txt"):
                    if r["trip_id"] in times:
                        def secs(v):
                            h, m, s = (int(x) for x in v.split(":"))
                            return h * 3600 + m * 60 + s
                        times[r["trip_id"]].append((int(r["stop_sequence"]), r["stop_id"], secs(r["arrival_time"]),
                                                    secs(r["departure_time"])))
                shape_ids = {t["shape_id"] for t in trips.values()}
                shapes: dict[str, list] = {s: [] for s in shape_ids}
                for r in rows("shapes.txt"):
                    if r["shape_id"] in shapes:
                        shapes[r["shape_id"]].append((int(r["shape_pt_sequence"]), float(r["shape_pt_lat"]),
                                                      float(r["shape_pt_lon"])))
            self.trips = []
            for tid, t in trips.items():
                st = sorted(times[tid])
                self.trips.append({"num": t["trip_short_name"], "service": t["service_id"],
                                   "dir": "S" if st and st[0][1] != "BON" else "N",
                                   "stops": [(s[1], s[2], s[3]) for s in st]})
            best = max(shapes.values(), key=len)
            best.sort()
            pts = [(la, lo) for _, la, lo in best]
            if miles(pts[0], (43.911, -69.966)) > miles(pts[-1], (43.911, -69.966)):
                pts.reverse()
            self.shape = pts
            self.cum = [0.0]
            for a, b in zip(pts, pts[1:]):
                self.cum.append(self.cum[-1] + miles(a, b))
            self.loaded_at = time.time()
            log.info("timetable: %d Downeaster trips, line %.1f mi", len(self.trips), self.cum[-1])
        except (OSError, zipfile.BadZipFile, KeyError, ValueError, StopIteration) as exc:
            log.info("Amtrak timetable unreadable (%s)", exc)

    def runs(self, day: dt.date, sid: str) -> bool:
        key = day.strftime("%Y%m%d")
        ex = self.exceptions.get((sid, key))
        if ex is not None:
            return ex == 1
        c = self.services.get(sid)
        if not c or not (c["start_date"] <= key <= c["end_date"]):
            return False
        return c[("monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday")[day.weekday()]] == "1"

    def runs_on(self, now: dt.datetime) -> list[dict]:
        """Trips of yesterday, today and tomorrow with real datetimes at each stop."""
        out = []
        for back in (-1, 0, 1):
            day = now.date() + dt.timedelta(days=back)
            base = dt.datetime.combine(day, dt.time()).replace(tzinfo=now.tzinfo)
            for t in self.trips:
                if self.runs(day, t["service"]):
                    out.append({**t, "day": day, "at": {c: (base + dt.timedelta(seconds=a), base + dt.timedelta(seconds=d))
                                                         for c, a, d in t["stops"]}})
        return out

    def mile_of(self, lat: float, lon: float) -> float:
        """Miles from Brunswick of the closest point on the line."""
        if not self.shape:
            return 0.0
        k = math.cos(math.radians(lat))
        best, bm = 1e9, 0.0
        for i, (a, b) in enumerate(zip(self.shape, self.shape[1:])):
            ax, ay, bx, by = a[1] * k, a[0], b[1] * k, b[0]
            px_, py_ = lon * k, lat
            dx, dy = bx - ax, by - ay
            ll = dx * dx + dy * dy
            t = 0.0 if ll == 0 else max(0.0, min(1.0, ((px_ - ax) * dx + (py_ - ay) * dy) / ll))
            d = (ax + dx * t - px_) ** 2 + (ay + dy * t - py_) ** 2
            if d < best:
                best, bm = d, self.cum[i] + (self.cum[i + 1] - self.cum[i]) * t
        return bm


def station_miles(tt: Timetable) -> dict[str, float]:
    return {c: tt.mile_of(la, lo) for c, _, la, lo in STATIONS}


# ---- live trains -----------------------------------------------------------------------------------
async def fetch_live(http: httpx.AsyncClient) -> list[dict] | None:
    try:
        r = await http.get(AMTRAKER, headers=UA, timeout=20)
        r.raise_for_status()
        data = r.json()
    except Exception as exc:
        log.info("Amtraker unreachable (%s)", type(exc).__name__)
        return None
    return [t for v in data.values() for t in v if t.get("routeName") == "Downeaster"]


def live_view(t: dict, tt: Timetable, smi: dict[str, float], now: dt.datetime) -> dict:
    st = t.get("stations") or []
    nxt = next((s for s in st if s.get("status") != "Departed"), None)
    last = next((s for s in reversed(st) if s.get("status") == "Departed"), None)
    late = 0
    if nxt:
        a, sa = parse_ts(nxt.get("arr") or nxt.get("dep")), parse_ts(nxt.get("schArr") or nxt.get("schDep"))
        if a and sa:
            late = round((a - sa).total_seconds() / 60)
    elif last:
        a, sa = parse_ts(last.get("dep")), parse_ts(last.get("schDep"))
        if a and sa:
            late = round((a - sa).total_seconds() / 60)
    dest = t.get("destCode") or ""
    direction = "N" if dest in ("BRK", "FRE", "POR") else "S"
    mph = float(t.get("velocity") or 0)
    lat, lon = t.get("lat"), t.get("lon")
    mi = tt.mile_of(lat, lon) if lat is not None and lon is not None else smi.get(t.get("origCode"), 0)
    state = "RUN"
    if t.get("trainState") == "Predeparture":
        state, mph = "PRE", 0
        mi = smi.get(t.get("origCode"), mi)
    elif mph < 2 and any(abs(mi - m) < 0.6 for m in smi.values()):
        state = "STOP"
    seen = parse_ts(t.get("lastValTS"))
    age = max(0, (now - seen).total_seconds()) if seen else 0
    first, final = (st[0] if st else {}), (st[-1] if st else {})
    return {
        "num": str(t.get("trainNum")), "dir": direction, "mi": mi, "mph": mph, "age": age, "late": late,
        "next": (nxt or {}).get("code", ""), "next_eta": hm(parse_ts((nxt or {}).get("arr") or (nxt or {}).get("dep"))),
        "state": state, "orig": t.get("origCode", ""), "dest": dest,
        "last": (last or {}).get("code", ""), "last_time": hm(parse_ts((last or {}).get("dep"))),
        "orig_time": hm(parse_ts(first.get("schDep"))),
        "dest_eta": hm(parse_ts(final.get("arr") or final.get("schArr"))),
        "origin_day": (parse_ts(first.get("schDep")) or now).date(),
        "stations": {s.get("code"): s for s in st},
    }


def late_text(n: int) -> str:
    return "0" if n <= 0 else str(n)


def build(tt: Timetable, live: list[dict] | None, live_ok: bool) -> str:
    now = dt.datetime.now().astimezone()
    smi = station_miles(tt)
    trains = [live_view(t, tt, smi, now) for t in (live or []) if t.get("trainState") in ("Active", "Predeparture")]
    trains.sort(key=lambda v: (v["state"] == "PRE", v["mi"]))
    by_key = {(v["num"], v["origin_day"]): v for v in trains}
    runs = tt.runs_on(now) if tt.trips else []

    def live_for(run):
        first = run["stops"][0][0]
        return by_key.get((run["num"], run["at"][first][1].date()))

    out = [f"src\t{'LIVE' if live_ok else 'NO DATA'}\t{len(trains)}"]
    for v in trains:
        out.append("tr\t" + "\t".join([v["num"], v["dir"], f"{v['mi']:.2f}", f"{v['mph']:.0f}", f"{v['age']:.0f}",
                                        str(v["late"]), v["next"], v["next_eta"], v["state"], v["orig"], v["dest"],
                                        v["last"], v["last_time"], v["orig_time"], v["dest_eta"]]))
    # next trains not yet running, from their first stop
    running = {(v["num"], v["origin_day"]) for v in trains}
    ups = []
    for run in runs:
        first, final = run["stops"][0][0], run["stops"][-1][0]
        dep = run["at"][first][1]
        if dep > now and (run["num"], dep.date()) not in running:
            ups.append((dep, run["num"], run["dir"], first, final))
    ups.sort()
    for dep, num, d, first, final in ups[:4]:
        out.append(f"up\t{num}\t{d}\t{first}\t{hm(dep)}\t{final}")

    # each station: next two arrivals each way
    served = {c for run in runs if run["day"] == now.date() for c in run["at"]}
    for code, _, _, _ in STATIONS:
        cells = [code, "1" if code in served else "0"]
        for d in ("N", "S"):
            items = []
            for run in runs:
                if run["dir"] != d or code not in run["at"]:
                    continue
                sched = run["at"][code][0]
                lv = live_for(run)
                est, late = sched, None
                if lv:
                    s = lv["stations"].get(code) or {}
                    if s.get("status") == "Departed":
                        continue
                    est = parse_ts(s.get("arr") or s.get("dep")) or sched
                    late = lv["late"]
                if est < now - dt.timedelta(minutes=1):
                    continue
                items.append((est, run["num"], sched, late))
            items.sort()
            for _, num, sched, late in items[:2]:
                cells += [num, hm(sched), "-" if late is None else late_text(late)]
            for _ in range(2 - min(2, len(items))):
                cells += ["", "", ""]
        out.append("st\t" + "\t".join(cells))

    # Portland board
    for d in ("S", "N"):
        rows = []
        for run in runs:
            if run["dir"] != d or "POR" not in run["at"]:
                continue
            sched = run["at"]["POR"][1]
            lv = live_for(run)
            est, status = sched, "SCHEDULED"
            if lv:
                s = lv["stations"].get("POR") or {}
                est = parse_ts(s.get("dep") or s.get("arr")) or sched
                if s.get("status") == "Departed":
                    if est < now - dt.timedelta(minutes=3):
                        continue
                    status = "DEPARTED"
                elif lv["state"] == "STOP" and abs(lv["mi"] - smi.get("POR", -9)) < 0.6:
                    status = "BOARDING"
                else:
                    late = round((est - sched).total_seconds() / 60)
                    status = "ON TIME" if late <= 0 else f"LATE {late}"
            elif sched < now - dt.timedelta(minutes=1):
                continue
            rows.append((sched, run["num"], est, status))
        rows.sort()
        for sched, num, est, status in rows[:4]:
            out.append(f"pb\t{d}\t{num}\t{hm(sched)}\t{hm(est)}\t{status}")
    return "\n".join(out)


# ---- the map for downeaster.h ------------------------------------------------------------------------
def make_map():
    """Prints the coastline, track and stations for downeaster.h (screen pixels)."""
    from .harbor import dp, overpass

    q = '[out:json][timeout:240];way["natural"="coastline"](42.15,-71.30,44.25,-68.85);out geom;'
    tt = Timetable()
    if not GTFS_FILE.exists():
        with httpx.Client(headers=UA, timeout=180, follow_redirects=True) as h:
            LOGS.mkdir(exist_ok=True)
            GTFS_FILE.write_bytes(h.get(GTFS_URL).content)
    tt.load()
    with httpx.Client(headers=UA, timeout=300) as h:
        ways = [w["geometry"] for w in overpass(h, q, LOGS / "downeaster_coast.json")]

    pts_out, runs = [], []
    for g in ways:
        pts = [to_px(p["lat"], p["lon"]) for p in g]
        length = sum(math.dist(pts[i], pts[i + 1]) for i in range(len(pts) - 1))
        if length < 4:
            continue
        s = dp(pts, 0.7)
        if len(s) < 2:
            continue
        runs.append((len(pts_out), len(s)))
        pts_out += s
    print("// ---- map data (generated by: uv run python -m sensecap.downeaster --make-map) ----")
    print("// OpenStreetMap coastline (ODbL), simplified to 0.7 px; screen pixels.")
    flat = [str(round(v)) for p in pts_out for v in p]
    print(f"static const int16_t COAST[{len(flat)}] = {{")
    for i in range(0, len(flat), 24):
        print("  " + ",".join(flat[i:i + 24]) + ",")
    print("};")
    flat = [str(v) for r in runs for v in r]
    print(f"static const uint16_t COAST_RUNS[{len(flat)}] = {{")
    for i in range(0, len(flat), 24):
        print("  " + ",".join(flat[i:i + 24]) + ",")
    print("};")

    # the track: Brunswick -> Boston, screen px * 4 and miles * 100
    line = [to_px(la, lo) for la, lo in tt.shape]
    idx = simplify_idx(line, 0.4)
    print("// The Downeaster line from Amtrak's GTFS shape: x, y in 1/4 px, and miles from Brunswick * 100.")
    print(f"static const int16_t TRACK[{len(idx) * 2}] = {{")
    flat = [str(round(v * 4)) for i in idx for v in line[i]]
    for i in range(0, len(flat), 24):
        print("  " + ",".join(flat[i:i + 24]) + ",")
    print("};")
    print(f"static const uint16_t TRACK_MI[{len(idx)}] = {{")
    flat = [str(round(tt.cum[i] * 100)) for i in idx]
    for i in range(0, len(flat), 24):
        print("  " + ",".join(flat[i:i + 24]) + ",")
    print("};")
    print("// Stations, Brunswick first: code, name, miles * 100, label on the left (1) or right (0).")
    print("struct Station { const char *code, *name; uint16_t mi; uint8_t left; };")
    print("static const Station STATIONS[] = {")
    right = {"BRK", "ORB", "DOV", "WOB", "BON", "HHL", "EXR"}
    for code, name, la, lo in STATIONS:
        print(f'  {{"{code}", "{name}", {round(tt.mile_of(la, lo) * 100)}, {0 if code in right else 1}}},')
    print("};")
    print("// State names: x, y.")
    print('static const struct { int16_t x, y; const char *name; } STATES[] = {')
    for name, la, lo in (("MAINE", 44.05, -70.95), ("NEW HAMPSHIRE", 43.66, -71.60), ("MASSACHUSETTS", 42.55, -71.85),
                         ("GULF OF MAINE", 42.95, -69.95)):
        x, y = to_px(la, lo)
        print(f'  {{{round(x)}, {round(y)}, "{name}"}},')
    print("};")


def simplify_idx(pts, tol):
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
            d = abs(dy * (pts[i][0] - ax) - dx * (pts[i][1] - ay)) / ln if ln > 1e-9 else math.dist(pts[i], pts[a])
            if d > best:
                best, bi = d, i
        if best > tol:
            keep[bi] = True
            stack += [(a, bi), (bi, b)]
    return [i for i, k in enumerate(keep) if k]


# ---- main loop -----------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_downeaster", "sensecap-downeaster")
    if screen:
        await screen.start()
    tt = Timetable()
    live, live_ok, polled, tt_at = None, False, 0.0, 0.0
    async with httpx.AsyncClient() as http:
        while True:
            if time.time() - tt_at > 6 * 3600:
                tt_at = time.time()
                await tt.refresh(http)
            if time.time() - polled >= POLL_EVERY:
                polled = time.time()
                got = await fetch_live(http)
                if got is not None:
                    live, live_ok = got, True
                else:
                    live_ok = False
            msg = build(tt, live, live_ok)
            if screen:
                await screen.send(msg)
            else:
                print("----", time.strftime("%H:%M:%S"))
                print(msg)
                if args.once:
                    return
            await asyncio.sleep(SEND_EVERY)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-downeaster.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="print the map arrays for firmware/downeaster.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    if args.once:
        args.print = True
    setup_logging("downeaster", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
