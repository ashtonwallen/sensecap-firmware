"""Feeds the Straits firmware (straits.yaml): the world's shipping choke points, live from AIS.

Ships: aisstream.io, ONE websocket (see seafeed.py; the key is read at run time from Situation Room's config and
never copied, printed or logged). Only the strait on screen is streamed (the firmware says which through its
View text sensor). Every 10 minutes all eight boxes are streamed for one minute on the same socket: that light
sample keeps the world map's counts and each strait's transit tally going while it is off screen. aisstream's
receivers are volunteers' shore stations, so some straits are thin or silent; a strait with fewer than four
ships after a sample is sent as sparse and the screen says SPARSE AIS.
Transits: a ship is counted when the line between two of its fixes crosses the strait's gate line; hourly
counts each way are kept in logs/straits_transits.json (hours never listened to are sent as "-").
Static data (name, type, size, destination) is cached in logs/straits_ships.json.

Lines sent to the `set_straits` action (tab-separated, in chunks of about 3 kB):
  clock  unix
  st     strait count sparse a_per_hour b_per_hour tankers utc_offset_s
  big    name words length_m flag dest          fast  name words knots
  w      count x8  sparse_flags  sampled_unix   (world map)
  h      strait  then 24 hours oldest first, each "a:b" or "-"
  b s strait | s mmsi lat_e5 lon_e5 sog cog kind length age_s name flag beam draught dest eta words | e s

Run: uv run python -m sensecap.straits [--host sensecap-straits.local] [--print] [--once] [--strait N]
     uv run python -m sensecap.straits --make-map   (writes firmware/straits_map.h)
"""
import argparse
import asyncio
import datetime as dt
import json
import logging
import math
import time
from zoneinfo import ZoneInfo

import httpx

from . import FIRMWARE, LOGS
from .common import Screen, setup_logging
from .seafeed import (MAP_H, MAP_W, Chart, Fleet, ais_key, ais_loop, bbox, c_array, chunks, dp, flag, in_box, kind_of,
                      land_mask, overpass, rle, text)

log = logging.getLogger("sensecap.straits")
UA = {"User-Agent": "sensecap-straits/0.1"}
CACHE = LOGS / "straits_ships.json"
TRANSITS = LOGS / "straits_transits.json"
NE_LAND = LOGS / "ne_110m_land.geojson"
NE_URL = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/ne_110m_land.geojson"
SAMPLE_EVERY, SAMPLE_S = 600, 60
MAX_SHIPS = 150
STALE_S = 15 * 60

# key, name, centre lat, lon, pixels per nm, time zone, gate A, gate B, direction when crossing to the left of
# A->B, the other direction
STRAITS = [
    ("dover", "DOVER STRAIT", 51.03, 1.50, 11.5, "Europe/London", (51.14, 1.37), (50.87, 1.58), "NE", "SW"),
    ("gib", "GIBRALTAR", 35.97, -5.55, 11.0, "Europe/Madrid", (36.01, -5.61), (35.85, -5.55), "E", "W"),
    ("bos", "BOSPHORUS", 41.10, 29.06, 18.0, "Europe/Istanbul", (41.10, 29.02), (41.10, 29.10), "N", "S"),
    ("sgp", "SINGAPORE STRAIT", 1.20, 103.85, 10.0, "Asia/Singapore", (1.25, 103.80), (1.05, 103.80), "E", "W"),
    ("hormuz", "HORMUZ", 26.45, 56.35, 4.7, "Asia/Dubai", (26.38, 56.45), (26.95, 56.25), "IN", "OUT"),
    ("suez", "SUEZ", 29.85, 32.55, 14.0, "Africa/Cairo", (29.93, 32.50), (29.93, 32.62), "N", "S"),
    ("panama", "PANAMA CANAL", 9.12, -79.745, 8.7, "America/Panama", (9.10, -79.95), (9.10, -79.55), "N", "S"),
    ("oresund", "ORESUND", 55.80, 12.78, 10.0, "Europe/Copenhagen", (55.95, 12.50), (55.95, 12.90), "N", "S"),
]
CHARTS = [Chart("st_" + s[0], s[1], s[2], s[3], s[4]) for s in STRAITS]
BOXES = [c.box(0.03) for c in CHARTS]


def crossed(a, b, p, q) -> int:
    """+1 when the move p->q crosses the gate a->b to its left, -1 to its right, 0 when it does not cross.
    Points are (lat, lon); the straits are small enough for plane geometry."""
    k = math.cos(math.radians(a[0]))
    ax, ay, bx, by = a[1] * k, a[0], b[1] * k, b[0]
    px, py, qx, qy = p[1] * k, p[0], q[1] * k, q[0]

    def side(ox, oy, ux, uy, vx, vy):
        return (ux - ox) * (vy - oy) - (uy - oy) * (vx - ox)
    d1, d2 = side(ax, ay, bx, by, px, py), side(ax, ay, bx, by, qx, qy)
    d3, d4 = side(px, py, qx, qy, ax, ay), side(px, py, qx, qy, bx, by)
    if (d1 > 0) == (d2 > 0) or (d3 > 0) == (d4 > 0):
        return 0
    return 1 if d2 > 0 else -1


class State:
    def __init__(self):
        self.fleet = Fleet(CACHE, self.on_fix)
        self.view = 0
        self.sampling_until = 0.0
        self.next_sample = time.time() + 5         # a first sample straight away fills the world map
        self.sampled_at = 0.0
        self.counts = [0] * len(STRAITS)
        self.sparse = [0] * len(STRAITS)
        self.listened = [0.0] * len(STRAITS)       # seconds each strait has been streamed, this run
        self.last_tick = time.time()
        self.hist: dict[str, dict[str, list]] = {}
        self.recent: list[tuple[float, int, int]] = []   # (time, strait, +1 or -1)
        self.last_cross: dict[tuple[int, int], float] = {}
        try:
            self.hist = json.loads(TRANSITS.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            pass

    def boxes(self):
        now = time.time()
        if now >= self.next_sample:
            self.next_sample = now + SAMPLE_EVERY
            self.sampling_until = now + SAMPLE_S
        return BOXES if now < self.sampling_until else [BOXES[self.view]]

    def tick(self):
        """Books the listening time and, at the end of a sample, the counts."""
        now = time.time()
        step, self.last_tick = now - self.last_tick, now
        sampling = now < self.sampling_until
        if self.fleet.connected:
            hour = str(int(now // 3600))
            for i, s in enumerate(STRAITS):
                if sampling or i == self.view:
                    self.listened[i] += step
                    self.hist.setdefault(s[0], {}).setdefault(hour, [0, 0])
        for i in range(len(STRAITS)):
            if sampling or i == self.view or not self.sampled_at:
                n = sum(1 for s in self.fleet.ships.values() if in_box(s, BOXES[i]) and now - s["t"] < STALE_S)
                self.counts[i] = n
                self.sparse[i] = 1 if n < 4 and self.listened[i] >= 50 else 0
        if not sampling and self.sampling_until and self.sampled_at < self.sampling_until:
            self.sampled_at = self.sampling_until
            log.info("sample: " + ", ".join(f"{s[0]} {c}" for s, c in zip(STRAITS, self.counts)))

    def on_fix(self, s, plat, plon, pt):
        if plat is None or s["t"] - pt > 45 * 60 or (plat == s["lat"] and plon == s["lon"]):
            return
        for i, st in enumerate(STRAITS):
            if not in_box(s, BOXES[i]):
                continue
            if math.hypot(s["lat"] - plat, s["lon"] - plon) > 0.4:
                return
            d = crossed(st[6], st[7], (plat, plon), (s["lat"], s["lon"]))
            if d and s["t"] - self.last_cross.get((s["mmsi"], i), 0) > 2 * 3600:
                self.last_cross[(s["mmsi"], i)] = s["t"]
                self.recent.append((s["t"], i, d))
                h = self.hist.setdefault(st[0], {}).setdefault(str(int(s["t"] // 3600)), [0, 0])
                h[0 if d > 0 else 1] += 1
                log.info("transit %s %s %s", st[0], st[8] if d > 0 else st[9], text(s.get("name"), 20) or s["mmsi"])
            return

    def save(self):
        self.fleet.save()
        old = str(int(time.time() // 3600) - 24 * 8)
        for k in self.hist:
            self.hist[k] = {h: v for h, v in self.hist[k].items() if h > old}
        try:
            TRANSITS.write_text(json.dumps(self.hist), encoding="utf-8")
        except OSError:
            pass

    def lines(self) -> list[str]:
        now = time.time()
        i = self.view
        st, chart = STRAITS[i], CHARTS[i]
        self.recent = [r for r in self.recent if now - r[0] < 3600]
        rows = []
        for s in self.fleet.ships.values():
            age = now - s.get("t", 0)
            if age > STALE_S or s.get("lat") is None or not chart.inside(s["lat"], s["lon"], 6):
                continue
            kind, words = kind_of(s)
            rows.append((s["sog"] < 0.5, -(s.get("length") or 0), s, kind, words, age))
        rows.sort(key=lambda r: r[:2])
        rows = rows[:MAX_SHIPS]
        off = int(dt.datetime.now(ZoneInfo(st[5])).utcoffset().total_seconds())
        a = sum(1 for r in self.recent if r[1] == i and r[2] > 0)
        b = sum(1 for r in self.recent if r[1] == i and r[2] < 0)
        out = [f"clock\t{int(now)}",
               f"st\t{i}\t{len(rows)}\t{self.sparse[i]}\t{a}\t{b}\t{sum(1 for r in rows if r[3] == 'T')}\t{off}"]

        def nm(s):
            return text(s.get("name"), 20) or f"MMSI {s['mmsi']}"
        big = max((r for r in rows if r[2].get("length")), key=lambda r: r[2]["length"], default=None)
        if big:
            s = big[2]
            out.append("big\t" + "\t".join([nm(s), big[4], str(int(s["length"])), flag(s["mmsi"]), text(s.get("dest"), 20)]))
        fast = max((r for r in rows if 1 <= r[2]["sog"] < 60), key=lambda r: r[2]["sog"], default=None)
        if fast:
            out.append("fast\t" + "\t".join([nm(fast[2]), fast[4], f"{fast[2]['sog']:.1f}"]))
        out.append("w\t" + "\t".join(str(c) for c in self.counts) + "\t" + "".join(str(v) for v in self.sparse)
                   + f"\t{int(self.sampled_at)}")
        hour = int(now // 3600)
        hist = self.hist.get(st[0], {})
        out.append(f"h\t{i}\t" + "\t".join(
            (lambda v: f"{v[0]}:{v[1]}" if v else "-")(hist.get(str(h))) for h in range(hour - 23, hour + 1)))
        out.append(f"b\ts\t{i}")
        for _, _, s, kind, words, age in rows:
            out.append("s\t" + "\t".join([
                str(s["mmsi"]), str(round(s["lat"] * 1e5)), str(round(s["lon"] * 1e5)), f"{s['sog']:.1f}",
                f"{s['cog'] if s.get('cog') is not None else (s.get('hdg') or 0):.0f}", kind,
                str(int(s.get("length") or 0)), f"{age:.0f}", nm(s), flag(s["mmsi"]), str(int(s.get("beam") or 0)),
                f"{s.get('draught') or 0:.1f}", text(s.get("dest"), 20), s.get("eta") or "", words]))
        out.append("e\ts")
        return out


# ---- the charts for straits_map.h -----------------------------------------------------------------------
def world_mask():
    """Land on a 480-wide plate carree world, 0.75 degrees a pixel, latitude 85 N at chart row 55."""
    import numpy as np
    from PIL import Image, ImageDraw

    if not NE_LAND.exists():
        with httpx.Client(headers=UA, timeout=120, follow_redirects=True) as h:
            NE_LAND.write_bytes(h.get(NE_URL).raise_for_status().content)
    img = Image.new("L", (MAP_W * 2, MAP_H * 2), 0)
    d = ImageDraw.Draw(img)
    for f in json.loads(NE_LAND.read_text(encoding="utf-8"))["features"]:
        g = f["geometry"]
        for poly in (g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]]):
            for k, ring in enumerate(poly):
                d.polygon([tuple(2 * v for v in world_xy(la, lo)) for lo, la in ring], fill=0 if k else 1)
    return (np.asarray(img, dtype=np.uint8).reshape(MAP_H, 2, MAP_W, 2).sum(axis=(1, 3)) >= 2).astype(np.uint8)


def world_xy(lat, lon):
    return (lon + 180) * MAP_W / 360, 55 + (85 - lat) * MAP_W / 360


def tss(chart: Chart) -> list[int]:
    """Traffic separation scheme from OpenSeaMap seamark tags: [kind, n, x0, y0, ...] per piece, chart pixels.
    kind 0 a line or boundary, 1 a separation zone (closed), 2 a lane (its direction of travel)."""
    box = chart.box(0.1)
    q = (f'[out:json][timeout:120];(way["seamark:type"~"^separation"]{bbox(box)};'
         f'relation["seamark:type"~"^separation"]{bbox(box)};);out geom;')
    flat, n = [], 0
    try:
        els = overpass(q, f"tss_{chart.key}", tries=2, timeout=120)
    except SystemExit as exc:                    # the chart is still worth having without its lanes
        log.info("%s: no traffic separation data (%s)", chart.key, exc)
        els = []
    for el in els:
        kind = (el.get("tags") or {}).get("seamark:type", "")
        geoms = [el.get("geometry")] if el["type"] == "way" else [m.get("geometry") for m in el.get("members", [])]
        for g in geoms:
            if not g:
                continue
            pts = dp([chart.xy(p["lat"], p["lon"]) for p in g], 0.7)
            pts = [(round(x), round(y)) for x, y in pts if -200 < x < 680 and -200 < y < 560]
            if len(pts) < 2 or not any(0 <= x < MAP_W and 0 <= y < MAP_H for x, y in pts):
                continue
            k = 1 if "zone" in kind and pts[0] == pts[-1] else 2 if "lane" in kind else 0
            flat += [k, len(pts)] + [v for p in pts for v in p]
            n += 1
    log.info("%s: %d traffic separation pieces", chart.key, n)
    return flat


def make_map():
    o = ["// Generated by: uv run python -m sensecap.straits --make-map",
         "// Coasts: OpenStreetMap coastline (ODbL). Traffic separation schemes: OpenSeaMap seamark tags in",
         "// OpenStreetMap (ODbL). World: Natural Earth 1:110m land (public domain).",
         "#pragma once", "#include <cstdint>", "namespace straits {",
         "struct Strait { const char *name; float lat, lon, ppn; const uint16_t *land; const int16_t *tss; int ntss;",
         "                float ga_lat, ga_lon, gb_lat, gb_lon; const char *da, *db; };"]
    rows = []
    for i, (st, ch) in enumerate(zip(STRAITS, CHARTS)):
        o.append(c_array(f"LAND{i}", rle(land_mask(ch, water_polys=st[0] == "panama"))))
        t = tss(ch)
        o.append(c_array(f"TSS{i}", t, "int16_t"))
        rows.append(f'  {{"{st[1]}", {st[2]}f, {st[3]}f, {float(st[4])}f, LAND{i}, TSS{i}, {len(t)}, {st[6][0]}f, {st[6][1]}f, '
                    f'{st[7][0]}f, {st[7][1]}f, "{st[8]}", "{st[9]}"}},')
    o.append("static const Strait STRAITS[] = {\n" + "\n".join(rows) + "\n};")
    o.append(c_array("WORLD", rle(world_mask())))
    o.append("}  // namespace straits")
    (FIRMWARE / "straits_map.h").write_text("\n".join(o) + "\n", encoding="utf-8")
    print("straits_map.h written")


# ---- main loop ------------------------------------------------------------------------------------------
class StraitsScreen(Screen):
    """Screen that also follows the firmware's View text sensor (the strait on screen)."""

    def __init__(self, host: str, on_view):
        super().__init__(host, "set_straits", "sensecap-straits")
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
        log.info("connected to screen%s", "" if self.service else " (no set_straits action: other firmware?)")
        self.connected.set()


async def run(args):
    state = State()
    state.view = max(0, min(len(STRAITS) - 1, args.strait))

    def on_view(v: str):
        if v.isdigit() and int(v) < len(STRAITS) and int(v) != state.view:
            state.view = int(v)
            log.info("on screen: %s", STRAITS[state.view][0])

    screen = None if args.print else StraitsScreen(args.host, on_view)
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
            state.fleet.prune(3600)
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
    ap.add_argument("--host", default="sensecap-straits.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: listen for --wait seconds, print once, exit")
    ap.add_argument("--wait", type=float, default=75)
    ap.add_argument("--strait", type=int, default=1, help="strait to start on (0 Dover .. 7 Oresund)")
    ap.add_argument("--make-map", action="store_true", help="write firmware/straits_map.h")
    args = ap.parse_args()
    if args.once:
        args.print = True
    setup_logging("straits", console=not args.print or args.make_map)
    if args.make_map:
        make_map()
        return
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
