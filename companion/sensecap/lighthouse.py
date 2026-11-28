"""Feeds the Lighthouse firmware: Portland weather and the ships really in Casco Bay.

Weather: Open-Meteo (no key), every 10 minutes.
Ships: aisstream.io over a websocket, using the key Situation Room already has (read at run time from
its config, never copied or logged). Each ship is placed in the firmware's view from Portland Head
Light looking out to sea: x01 runs from north-west (left) round through east to south-south-west
(right), y01 from the horizon (far, 0) to the near water (1).

Lines sent to the `set_sea` action:
  wx <TAB> tempF code is_day wind_mph wind_dir visibility_m sunrise_min sunset_min
  ships <TAB> count
  ship <TAB> mmsi name type x01 y01 vx01_per_min vy01_per_min speed_kn

Run: uv run python -m sensecap.lighthouse [--host sensecap-lighthouse.local] [--print] [--once]
"""
import argparse
import asyncio
import json
import logging
import math
import time
from pathlib import Path

import httpx

from . import LOGS
from .coastwx import weather_line
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.lighthouse")
AIS_URL = "wss://stream.aisstream.io/v0/stream"
AIS_CONFIG = Path(r"D:\Projects\Apps\situation-room\data\config.json")
BOX = [[43.45, -70.40], [43.75, -69.95]]           # Casco Bay and the Portland approaches
VIEW_LAT, VIEW_LON = 43.6231, -70.2078             # Portland Head Light
FOV_START, FOV_SPAN = 315.0, 245.0                 # bearings shown, left to right
NEAR_KM, FAR_KM = 0.3, 25.0
MAX_SHIPS = 14
STALE_S = 20 * 60
CACHE = LOGS / "lighthouse_ships.json"  # names/types seen before (static data comes only every 6 min)


def ais_key() -> str | None:
    try:
        return json.loads(AIS_CONFIG.read_text(encoding="utf-8")).get("aisstreamKey") or None
    except (OSError, ValueError):
        return None


def ship_type(code: int | None, length: float) -> str:
    if code is None:
        return "boat"
    if code == 30:
        return "fishing"
    if code in (31, 32, 52):
        return "tug"
    if code == 36:
        return "sailing"
    if 60 <= code <= 69:
        return "passenger" if length >= 100 else "ferry"
    if 70 <= code <= 79:
        return "cargo"
    if 80 <= code <= 89:
        return "tanker"
    return "boat"


def project(lat: float, lon: float) -> tuple[float, float] | None:
    """Ship position -> (x01, y01) in the firmware's view, or None when outside it."""
    dy = (lat - VIEW_LAT) * 111.32
    dx = (lon - VIEW_LON) * 111.32 * math.cos(math.radians(VIEW_LAT))
    dist = math.hypot(dx, dy)
    bearing = math.degrees(math.atan2(dx, dy)) % 360
    x01 = ((bearing - FOV_START) % 360) / FOV_SPAN
    if x01 > 1:
        return None
    d = min(max(dist, NEAR_KM), FAR_KM)
    y01 = 1 - math.log(d / NEAR_KM) / math.log(FAR_KM / NEAR_KM)
    return x01, y01


class Ships:
    def __init__(self):
        self.ships: dict[int, dict] = {}
        self.connected = False
        self.ever_connected = False
        self.error = None
        self.known: dict[str, dict] = {}
        try:
            self.known = json.loads(CACHE.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            pass

    def save_known(self):
        for mmsi, s in self.ships.items():
            if s.get("type_code") is not None or s.get("name"):
                self.known[str(mmsi)] = {k: s[k] for k in ("name", "type_code", "length") if s.get(k) is not None}
        try:
            LOGS.mkdir(exist_ok=True)
            CACHE.write_text(json.dumps(self.known), encoding="utf-8")
        except OSError:
            pass

    def handle(self, m: dict):
        if m.get("error"):
            self.error = str(m["error"])[:80]
            return
        meta = m.get("MetaData") or {}
        mmsi = meta.get("MMSI")
        if not mmsi:
            return
        s = self.ships.get(mmsi)
        if s is None:
            s = self.ships[mmsi] = {"mmsi": mmsi, **self.known.get(str(mmsi), {})}
        if meta.get("ShipName", "").strip():
            s.setdefault("name", meta["ShipName"].strip())
        msg = m.get("Message") or {}
        pos = msg.get("PositionReport") or msg.get("StandardClassBPositionReport")
        if pos:
            s.update(lat=pos.get("Latitude", meta.get("latitude")), lon=pos.get("Longitude", meta.get("longitude")),
                     sog=pos.get("Sog"), cog=pos.get("Cog"), t=time.time())
        st = msg.get("ShipStaticData")
        if st:
            dim = st.get("Dimension") or {}
            s["type_code"] = st.get("Type")
            s["length"] = (dim.get("A") or 0) + (dim.get("B") or 0)
            if (st.get("Name") or "").strip():
                s["name"] = st["Name"].strip()

    def batch(self) -> str:
        now = time.time()
        rows = []
        for mmsi, s in list(self.ships.items()):
            if now - s.get("t", 0) > STALE_S:
                if now - s.get("t", now) > 3 * STALE_S:
                    self.ships.pop(mmsi, None)
                continue
            if s.get("lat") is None or s.get("lon") is None:
                continue
            p = project(s["lat"], s["lon"])
            if not p:
                continue
            sog = s.get("sog") or 0.0
            if sog >= 102.2:
                sog = 0.0
            cog = s.get("cog")
            vx = vy = 0.0
            if sog > 0.3 and cog is not None and cog < 360:
                km = sog * 1.852 / 60  # one minute ahead
                lat2 = s["lat"] + km * math.cos(math.radians(cog)) / 111.32
                lon2 = s["lon"] + km * math.sin(math.radians(cog)) / (111.32 * math.cos(math.radians(s["lat"])))
                p2 = project(lat2, lon2)
                if p2:
                    vx, vy = p2[0] - p[0], p2[1] - p[1]
            name = clean(s.get("name") or "", 20).upper().replace("\t", " ") or f"MMSI {mmsi}"
            rows.append((sog <= 0.5, -p[1], mmsi, name, ship_type(s.get("type_code"), s.get("length") or 0), p, vx, vy, sog))
        rows.sort()  # moving first, then nearest
        out = [f"ships\t{min(len(rows), MAX_SHIPS)}"]
        for _, _, mmsi, name, typ, p, vx, vy, sog in rows[:MAX_SHIPS]:
            out.append(f"ship\t{mmsi}\t{name}\t{typ}\t{p[0]:.4f}\t{p[1]:.4f}\t{vx:.5f}\t{vy:.5f}\t{sog:.1f}")
        return "\n".join(out)


async def ais_loop(state: Ships):
    import websockets

    key = ais_key()
    if not key:
        log.info("no aisstream key in Situation Room's config: ships off (the screen shows its own boats)")
        return
    sub = json.dumps({"APIKey": key, "BoundingBoxes": [BOX],
                      "FilterMessageTypes": ["PositionReport", "ShipStaticData", "StandardClassBPositionReport"]})
    while True:
        try:
            async with websockets.connect(AIS_URL, open_timeout=60, ping_interval=30, max_size=2**20) as ws:
                await ws.send(sub)
                state.connected = state.ever_connected = True
                log.info("AIS stream connected")
                async for raw in ws:
                    try:
                        state.handle(json.loads(raw))
                    except (ValueError, TypeError):
                        pass
        except Exception as exc:
            log.info("AIS stream closed (%s)", type(exc).__name__)
        state.connected = False
        await asyncio.sleep(30)


async def run(args):
    screen = None if args.print else Screen(args.host, "set_sea", "sensecap-lighthouse")
    if screen:
        await screen.start()
    state = Ships()
    ais = asyncio.create_task(ais_loop(state))
    wx, wx_at, wx_sent = None, 0.0, False
    started = saved_at = time.time()
    async with httpx.AsyncClient() as http:
        while True:
            if time.time() - wx_at > 600 or wx is None and time.time() - wx_at > 60:
                wx_at = time.time()
                line = await weather_line(http)
                if line:
                    wx, wx_sent = line, False
            if args.once and time.time() - started < args.wait and not ais.done():
                await asyncio.sleep(1)
                continue
            parts = []
            if wx and not wx_sent:
                parts.append(wx)
            if state.ever_connected:
                parts.append(state.batch())
            text = "\n".join(parts)
            if text:
                if screen:
                    ok = await screen.send(text)
                    if ok and wx and not wx_sent:
                        wx_sent = True
                else:
                    print("----", time.strftime("%H:%M:%S"), "AIS", "connected" if state.connected else "not connected")
                    print(text)
                    wx_sent = True
            if time.time() - saved_at > 300 or args.once:
                state.save_known()
                saved_at = time.time()
            if args.once:
                ais.cancel()
                return
            await asyncio.sleep(15)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-lighthouse.local")
    ap.add_argument("--print", action="store_true", help="print what would be sent instead of sending")
    ap.add_argument("--once", action="store_true", help="with --print: collect ships for --wait seconds, print once, exit")
    ap.add_argument("--wait", type=float, default=45)
    args = ap.parse_args()
    if args.once:
        args.print = True
    setup_logging("lighthouse", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
