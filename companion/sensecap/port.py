"""Feeds the Container Port firmware (port.yaml): a big container port from above, drawn from real AIS.

Ships: aisstream.io, ONE websocket (see seafeed.py; the key is read at run time from Situation Room's config and
never copied, printed or logged). Only the port on screen is streamed: its terminal chart and its anchorage
(two boxes). Every 10 minutes all the ports' boxes are streamed for one minute on the same socket so each
port's berth history keeps going while it is off screen. The service may throttle; static data (name, type,
size, destination) is cached in logs/port_ships.json.

What is real: every ship, its position, heading, length and beam (the hull is drawn at its AIS size, centred
from the antenna offsets), whether it is alongside (stopped inside the terminal chart and not reporting "at
anchor"), at anchor (stopped in the anchorage box) or under way, and when that began as far as this companion
saw it (kept in logs/port_state.json). Estimated: TEU, from length alone (0.00032 x length^3, rounded, sent as
EST). AIS has no "came from": the card shows the declared destination only.
Berth history: ships alongside per half hour for 48 hours, kept in logs/port_history.json ("-" = not heard).

Lines sent to the `set_port` action (tab-separated, in chunks of about 3 kB):
  clock unix
  pt    port alongside anchored under_way utc_offset_s
  arr   name unix        dep  name unix        big  name length_m teu        wait  name since_unix
  h     port  then one field of 96 characters: 0-9 a-z for 0..35 ships alongside, "-" for not heard
  b s port | s mmsi lat_e5 lon_e5 heading sog kind length beam state since arrived name flag dest | e s
state: A alongside, N at anchor, U under way, M small craft and tugs.

Run: uv run python -m sensecap.port [--host sensecap-port.local] [--print] [--once] [--port N]
     uv run python -m sensecap.port --make-map   (writes firmware/port_map.h)
"""
import argparse
import asyncio
import datetime as dt
import json
import logging
import math
import time
from zoneinfo import ZoneInfo

from . import FIRMWARE, LOGS
from .common import Screen, setup_logging
from .seafeed import (Chart, Fleet, ais_key, ais_loop, bbox, c_array, chunks, dp, flag, in_box, kind_of, land_mask,
                      overpass, poly_mask, rle, text)

log = logging.getLogger("sensecap.port")
CACHE = LOGS / "port_ships.json"
STATE = LOGS / "port_state.json"
HISTORY = LOGS / "port_history.json"
SAMPLE_EVERY, SAMPLE_S = 600, 60
STALE_S = 30 * 60
MAX_SHIPS = 110

# key, name, centre lat, lon, pixels per nm, time zone, anchorage box (south, west, north, east),
# yard grid angle (degrees), anchorage inset corner on the chart (x, y)
PORTS = [
    ("rot", "ROTTERDAM", 51.9535, 4.027, 135.0, "Europe/Amsterdam", (51.85, 3.25, 52.25, 3.95), 20, (312, 6)),
    ("lalb", "LA LONG BEACH", 33.745, -118.235, 100.0, "America/Los_Angeles", (33.55, -118.30, 33.705, -118.00), 0, (312, 268)),
    ("nynj", "NEW YORK NJ", 40.682, -74.150, 150.0, "America/New_York", (40.40, -74.12, 40.66, -73.70), 35, (312, 268)),
    ("sgp", "SINGAPORE", 1.275, 103.772, 130.0, "Asia/Singapore", (1.13, 103.60, 1.245, 104.05), 25, (6, 268)),
]
# Terminal names drawn on the chart: port index, name, lat, lon (OpenStreetMap's terminal areas where it names them)
TERMINALS = [
    (0, "ECT DELTA", 51.9521, 4.0559), (0, "DELTA 2", 51.9566, 4.0383), (0, "APM MV2", 51.9535, 4.0127),
    (0, "RWG", 51.9540, 3.9920),
    (1, "PIER 300", 33.7381, -118.2568), (1, "PIER 400", 33.7275, -118.2475), (1, "TRAPAC", 33.7641, -118.2722),
    (1, "PIER T", 33.7545, -118.2340), (1, "MIDDLE HARBOR", 33.7515, -118.2090), (1, "PIER J", 33.7385, -118.1915),
    (2, "PORT NEWARK", 40.6960, -74.1500), (2, "ELIZABETH", 40.6670, -74.1600), (2, "NEWARK BAY", 40.6800, -74.1260),
    (3, "PASIR PANJANG", 1.2800, 103.7700),
]
CHARTS = [Chart("pt_" + p[0], p[1], p[2], p[3], p[4]) for p in PORTS]
BOXES = [c.box(0.03) for c in CHARTS]


def teu(length: float) -> int:
    return int(round(0.00032 * length ** 3, -2)) if length >= 90 else 0


def hull_centre(s: dict) -> tuple[float, float, float]:
    """(lat, lon, heading) of the middle of the hull: AIS gives the antenna and its distances to bow and side."""
    hdg = s.get("hdg")
    if hdg is None:
        hdg = s.get("last_hdg") if s.get("sog", 0) < 0.5 and s.get("last_hdg") is not None else (s.get("cog") or 0.0)
    else:
        s["last_hdg"] = hdg
    fwd = (s.get("bow") or 0) - (s.get("length") or 0) / 2 if s.get("bow") else 0.0
    stb = (s.get("beam") or 0) / 2 - (s.get("port") or 0) if s.get("port") else 0.0
    h = math.radians(hdg)
    north, east = fwd * math.cos(h) - stb * math.sin(h), fwd * math.sin(h) + stb * math.cos(h)
    return (s["lat"] + north / 111320.0, s["lon"] + east / (111320.0 * math.cos(math.radians(s["lat"]))), hdg)


class State:
    def __init__(self):
        self.fleet = Fleet(CACHE)
        self.view = 0
        self.sampling_until = 0.0
        self.next_sample = time.time() + 5
        self.last_tick = time.time()
        self.listened = [0.0] * len(PORTS)
        self.track: dict[str, dict[str, dict]] = {}       # port key -> mmsi -> {state, since, arrived, name}
        self.events: dict[str, list] = {}                 # port key -> [[unix, name, "arr" or "dep"]]
        self.hist: dict[str, dict[str, int]] = {}
        try:
            j = json.loads(STATE.read_text(encoding="utf-8"))
            self.track, self.events = j.get("track", {}), j.get("events", {})
        except (OSError, ValueError):
            pass
        try:
            self.hist = json.loads(HISTORY.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            pass

    def boxes(self):
        now = time.time()
        if now >= self.next_sample:
            self.next_sample = now + SAMPLE_EVERY
            self.sampling_until = now + SAMPLE_S
        if now < self.sampling_until:
            return BOXES + [p[6] for p in PORTS]
        return [BOXES[self.view], PORTS[self.view][6]]

    def classify(self, i: int, s: dict) -> str | None:
        """A alongside, N at anchor, U under way, M small craft; None when the ship is not this port's."""
        port, chart = PORTS[i], CHARTS[i]
        kind, _ = kind_of(s)
        big = (s.get("length") or 0) >= 60 or kind in "CT"
        inside = chart.inside(s["lat"], s["lon"], 4)
        if not big:
            return "M" if inside else None
        stopped = s["sog"] < 0.5
        if inside and stopped and s.get("status") != 1:
            return "A"
        if (in_box(s, port[6]) and s["sog"] < 0.8) or (inside and stopped):
            return "N"
        return "U" if inside else None

    def tick(self):
        now = time.time()
        step, self.last_tick = now - self.last_tick, now
        sampling = now < self.sampling_until
        for i, port in enumerate(PORTS):
            if not (sampling or i == self.view) or not self.fleet.connected:
                continue
            self.listened[i] += step
            tr = self.track.setdefault(port[0], {})
            ev = self.events.setdefault(port[0], [])
            alongside = 0
            for s in self.fleet.ships.values():
                if s.get("lat") is None or now - s["t"] > STALE_S:
                    continue
                st = self.classify(i, s)
                key = str(s["mmsi"])
                old = tr.get(key)
                if st in (None, "M"):
                    if old and old["state"] == "A" and st is None:
                        ev.append([int(now), old.get("name", ""), "dep"])
                    if old:
                        tr.pop(key, None)
                    continue
                name = text(s.get("name"), 20) or f"MMSI {s['mmsi']}"
                if not old or old["state"] != st:
                    # a ship first heard already at the quay or at anchor has been there an unknown time: since 0
                    rec = {"state": st, "since": int(s["t"]) if old or st == "U" else 0, "name": name,
                           "arrived": (old or {}).get("arrived", 0)}
                    if st == "A":
                        if old:                                 # seen coming in, so this is an arrival
                            ev.append([int(s["t"]), name, "arr"])
                            rec["arrived"] = int(s["t"])
                    elif old and old["state"] == "A" and st == "U":
                        ev.append([int(s["t"]), name, "dep"])
                    tr[key] = rec
                else:
                    old["name"] = name
                tr[key]["seen"] = int(s["t"])
                alongside += st == "A"
            for key in [k for k, r in tr.items() if now - r.get("seen", 0) > 6 * 3600]:
                tr.pop(key, None)                               # gone quiet: sailed unseen, or the receiver dropped it
            del ev[:-20]
            if self.listened[i] >= 45:
                h = self.hist.setdefault(port[0], {})
                b = str(int(now // 1800))
                h[b] = max(h.get(b, 0), alongside)

    def save(self):
        self.fleet.save()
        old = str(int(time.time() // 1800) - 96 * 3)
        for k in self.hist:
            self.hist[k] = {b: v for b, v in self.hist[k].items() if b > old}
        try:
            STATE.write_text(json.dumps({"track": self.track, "events": self.events}), encoding="utf-8")
            HISTORY.write_text(json.dumps(self.hist), encoding="utf-8")
        except OSError:
            pass

    def lines(self) -> list[str]:
        now = time.time()
        i = self.view
        port = PORTS[i]
        tr = self.track.get(port[0], {})
        rows = []
        for s in self.fleet.ships.values():
            if s.get("lat") is None or now - s["t"] > STALE_S:
                continue
            st = self.classify(i, s)
            if st:
                rows.append((("A", "U", "N", "M").index(st), -(s.get("length") or 0), s, st))
        rows.sort(key=lambda r: r[:2])
        rows = rows[:MAX_SHIPS]
        cnt = {k: sum(1 for r in rows if r[3] == k) for k in "ANU"}
        off = int(dt.datetime.now(ZoneInfo(port[5])).utcoffset().total_seconds())
        out = [f"clock\t{int(now)}", f"pt\t{i}\t{cnt['A']}\t{cnt['N']}\t{cnt['U']}\t{off}"]
        ev = self.events.get(port[0], [])
        for what in ("arr", "dep"):
            e = next((e for e in reversed(ev) if e[2] == what), None)
            if e:
                out.append(f"{what}\t{e[1]}\t{e[0]}")

        def nm(s):
            return text(s.get("name"), 20) or f"MMSI {s['mmsi']}"
        big = max((r for r in rows if r[3] in "AN" and r[2].get("length")), key=lambda r: r[2]["length"], default=None)
        if big:
            out.append(f"big\t{nm(big[2])}\t{int(big[2]['length'])}\t{teu(big[2]['length'])}")
        waits = [(tr[str(r[2]['mmsi'])]["since"], nm(r[2])) for r in rows
                 if r[3] == "N" and tr.get(str(r[2]["mmsi"]), {}).get("since")]
        if waits:
            since, name = min(waits)
            out.append(f"wait\t{name}\t{since}")
        b = int(now // 1800)
        hist = self.hist.get(port[0], {})
        out.append(f"h\t{i}\t" + "".join(
            "-" if str(k) not in hist else "0123456789abcdefghijklmnopqrstuvwxyz"[min(35, hist[str(k)])]
            for k in range(b - 95, b + 1)))
        out.append(f"b\ts\t{i}")
        for _, _, s, st in rows:
            lat, lon, hdg = hull_centre(s)
            rec = tr.get(str(s["mmsi"]), {})
            kind, _ = kind_of(s)
            out.append("s\t" + "\t".join([
                str(s["mmsi"]), str(round(lat * 1e5)), str(round(lon * 1e5)), f"{hdg:.0f}", f"{s['sog']:.1f}", kind,
                str(int(s.get("length") or 0)), str(int(s.get("beam") or 0)), st, str(rec.get("since", 0)),
                str(rec.get("arrived", 0)), nm(s), flag(s["mmsi"]), text(s.get("dest"), 20)]))
        out.append("e\ts")
        return out


# ---- the charts for port_map.h ---------------------------------------------------------------------------
def make_map():
    o = ["// Generated by: uv run python -m sensecap.port --make-map",
         "// Quays, basins and terminal areas: OpenStreetMap (ODbL): coastline, water areas, industrial and port",
         "// land use, piers and quays.",
         "#pragma once", "#include <cstdint>", "namespace port {",
         "struct Port { const char *name; float lat, lon, ppn; const uint16_t *land, *term; const int16_t *quay; int nquay;",
         "              float yard_deg; int16_t inset_x, inset_y; };",
         "struct Terminal { uint8_t port; const char *name; float lat, lon; };"]
    rows = []
    for i, (p, ch) in enumerate(zip(PORTS, CHARTS)):
        land = land_mask(ch, water_polys=True)
        box = ch.box(0.1)
        b = bbox(box)
        els = overpass(f'[out:json][timeout:180];(way["landuse"~"industrial|port|harbour"]{b};'
                       f'relation["landuse"~"industrial|port|harbour"]{b};way["man_made"~"pier|quay"]{b};'
                       f'way["industrial"="port"]{b};relation["industrial"="port"]{b};);out geom tags;', f"term_{ch.key}")
        term = poly_mask(ch, [e for e in els if (e.get("tags") or {}).get("man_made") not in ("pier", "quay")]) & land
        names = sorted({(e.get("tags") or {}).get("name", "") for e in els} - {""})
        print(p[0], "land", round(float(land.mean()), 2), "terminal", round(float(term.mean()), 2), "| named:", "; ".join(names)[:600])
        quay = []
        for e in els:
            if (e.get("tags") or {}).get("man_made") in ("pier", "quay") and e.get("geometry"):
                pts = dp([ch.xy(q["lat"], q["lon"]) for q in e["geometry"]], 0.6)
                pts = [(round(x), round(y)) for x, y in pts if -100 < x < 580 and -100 < y < 460]
                if len(pts) >= 2 and any(0 <= x < 480 and 0 <= y < 358 for x, y in pts):
                    quay += [len(pts)] + [v for q in pts for v in q]
        o.append(c_array(f"LAND{i}", rle(land)))
        o.append(c_array(f"TERM{i}", rle(term)))
        o.append(c_array(f"QUAY{i}", quay, "int16_t"))
        rows.append(f'  {{"{p[1]}", {p[2]}f, {p[3]}f, {float(p[4])}f, LAND{i}, TERM{i}, QUAY{i}, {len(quay)}, {float(p[7])}f, '
                    f'{p[8][0]}, {p[8][1]}}},')
    o.append("static const Port PORTS[] = {\n" + "\n".join(rows) + "\n};")
    o.append("static const Terminal TERMINALS[] = {\n" + "\n".join(
        f'  {{{t[0]}, "{t[1]}", {t[2]}f, {t[3]}f}},' for t in TERMINALS) + "\n};")
    o.append("}  // namespace port")
    (FIRMWARE / "port_map.h").write_text("\n".join(o) + "\n", encoding="utf-8")
    print("port_map.h written")


# ---- main loop -------------------------------------------------------------------------------------------
class PortScreen(Screen):
    """Screen that also follows the firmware's View text sensor (the port on screen)."""

    def __init__(self, host: str, on_view):
        super().__init__(host, "set_port", "sensecap-port")
        self.on_view = on_view

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        key = next((e.key for e in entities if isinstance(e, TextSensorInfo) and e.object_id == "view"), None)

        def on_state(st):
            if isinstance(st, TextSensorState) and st.key == key and not st.missing_state:
                self.on_view(st.state)

        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else " (no set_port action: other firmware?)")
        self.connected.set()


async def run(args):
    state = State()
    state.view = max(0, min(len(PORTS) - 1, args.port))

    def on_view(v: str):
        if v.isdigit() and int(v) < len(PORTS) and int(v) != state.view:
            state.view = int(v)
            log.info("on screen: %s", PORTS[state.view][0])

    screen = None if args.print else PortScreen(args.host, on_view)
    if screen:
        await screen.start()
    ais = asyncio.create_task(ais_loop(state.fleet, state.boxes))
    started = saved = time.time()
    try:
        while True:
            state.tick()
            if args.once and ais_key() and time.time() - started < args.wait and not ais.done():
                await asyncio.sleep(1)
                continue
            state.fleet.prune(2 * 3600)
            msgs = chunks(state.lines())
            if screen:
                for m in msgs:
                    if not await screen.send(m):
                        break
                    await asyncio.sleep(0.05)
            else:
                print("----", time.strftime("%H:%M:%S"), "connected" if state.fleet.connected else "no stream",
                      f"{state.fleet.heard} messages")
                print("\n".join(msgs))
            if time.time() - saved > 300 or args.once:
                state.save()
                saved = time.time()
            if args.once:
                return
            for _ in range(10):
                await asyncio.sleep(1)
                state.tick()
    finally:
        ais.cancel()
        state.save()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-port.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: listen for --wait seconds, print once, exit")
    ap.add_argument("--wait", type=float, default=75)
    ap.add_argument("--port", type=int, default=0, help="port to start on (0 Rotterdam, 1 LA/Long Beach, 2 NY/NJ, 3 Singapore)")
    ap.add_argument("--make-map", action="store_true", help="write firmware/port_map.h")
    args = ap.parse_args()
    if args.once:
        args.print = True
    setup_logging("port", console=not args.print or args.make_map)
    if args.make_map:
        make_map()
        return
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
