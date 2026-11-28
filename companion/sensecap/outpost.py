"""Outpost companion: real numbers for the console firmware (outpost.yaml), which runs fine without them.

The firmware plays five remote stations on its own. With this running, some readouts quietly carry true values
(a small lit pip beside the label says so):
  this PC      CPU and GPU load -> reactor / generator output and thermal; memory -> the reservoir or tank;
               disk -> cargo or stores; network rate -> comms activity and how often the log gets link traffic
  ISS          the next pass over Portland, Maine -> a CONTACT on the docking scope and the sonar, with a countdown
  weather      Portland, Maine (city level) -> external conditions, and the wind that blows the Arctic snow
  Kp           the planetary index -> aurora and the radiation readout
  sun          today's sunrise and sunset -> watch changes and daylight

Sources (free, no key), cached in logs/outpost/:
  psutil and nvidia-smi on this PC (nothing leaves the local network)
  Open-Meteo   https://api.open-meteo.com  current weather and today's sunrise/sunset, every 10 min
  NOAA SWPC    planetary K index, every 15 min
  CelesTrak    the ISS elements through the cache iss.py keeps (logs/iss_tle_iss.txt, at most every 8 h);
               passes by skyfield (SGP4) through iss.py's Sky

Lines sent to the `set_outpost` action (tab-separated):
  now   unix  tz_offset_s
  pc    cpu%  gpu%  mem%  disk%  up_kbps  down_kbps  temp_c       (every 2 s)
  wx    temp_c  wind_kmh  gust_kmh  dir_deg  hpa  humidity%  cloud%  snow_cm  code
  sun   sunrise_epoch  sunset_epoch
  kp    value
  pass  kind  start_epoch  end_epoch  max_el  from  to             kind V visible, N any pass

    uv run python -m sensecap.outpost                    (send to sensecap-outpost.local)
    uv run python -m sensecap.outpost --print --once     (print one update and exit)
"""
import argparse
import asyncio
import json
import logging
import subprocess
import time
from datetime import datetime

import httpx
import psutil

from . import LOGS
from .common import Screen, setup_logging
from .iss import LAT, LON, TLE_EVERY, TLE_SOURCES, Sky, parse_tle

log = logging.getLogger("sensecap.outpost")
UA = {"User-Agent": "sensecap-outpost/0.1"}
DIR = LOGS / "outpost"
METEO = "https://api.open-meteo.com/v1/forecast"
KP_URL = "https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json"
FAST, SLOW = 2.0, 30.0
WX_EVERY, KP_EVERY, PASS_EVERY = 600.0, 900.0, 1800.0


def gpu() -> tuple[float, float] | None:
    """GPU load % and temperature; None without an NVIDIA card."""
    try:
        out = subprocess.run(["nvidia-smi", "--query-gpu=utilization.gpu,temperature.gpu", "--format=csv,noheader,nounits"],
                             capture_output=True, text=True, timeout=5,
                             creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout
        a, b = [float(x) for x in out.strip().splitlines()[0].split(",")]
        return a, b
    except Exception:
        return None


def cpu_temp() -> float:
    try:
        temps = psutil.sensors_temperatures()          # Linux/macOS only
    except AttributeError:
        return -1
    for name in ("coretemp", "k10temp", "zenpower", "cpu_thermal"):
        if temps.get(name):
            return max(t.current for t in temps[name])
    return -1


class Machine:
    def __init__(self):
        psutil.cpu_percent()
        self.net, self.net_t = psutil.net_io_counters(), time.time()
        self.gpu: tuple[float, float] | None = None
        self.gpu_at = 0.0

    def line(self) -> str:
        now = time.time()
        if now - self.gpu_at > 4:
            self.gpu, self.gpu_at = gpu(), now
        cpu = psutil.cpu_percent()
        mem = psutil.virtual_memory().percent
        used = total = 0
        for part in psutil.disk_partitions(all=False):
            if "cdrom" in part.opts or not part.fstype:
                continue
            try:
                du = psutil.disk_usage(part.mountpoint)
            except OSError:
                continue
            used, total = used + du.used, total + du.total
        disk = 100 * used / total if total else 0
        io = psutil.net_io_counters()
        dt = max(0.2, now - self.net_t)
        up = max(0, (io.bytes_sent - self.net.bytes_sent) * 8 / 1000 / dt)
        down = max(0, (io.bytes_recv - self.net.bytes_recv) * 8 / 1000 / dt)
        self.net, self.net_t = io, now
        g, temp = self.gpu if self.gpu else (cpu, cpu_temp())
        return f"pc\t{cpu:.0f}\t{g:.0f}\t{mem:.0f}\t{disk:.0f}\t{up:.0f}\t{down:.0f}\t{temp:.0f}"


def cached(name: str, max_age: float):
    path = DIR / name
    try:
        if time.time() - path.stat().st_mtime < max_age:
            return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        pass
    return None


def store(name: str, data):
    DIR.mkdir(parents=True, exist_ok=True)
    (DIR / name).write_text(json.dumps(data), encoding="utf-8")


class World:
    """Weather, Kp and the next ISS pass; each keeps its last good value when a fetch fails."""

    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.wx: dict | None = None
        self.kp: float | None = None
        self.next_pass: dict | None = None
        self.sky: Sky | None = None
        self.wx_at = self.kp_at = self.pass_at = self.tle_at = 0.0

    async def weather(self):
        if time.time() - self.wx_at < WX_EVERY:
            return
        self.wx_at = time.time()
        data = cached("weather.json", WX_EVERY)
        if data is None:
            try:
                r = await self.http.get(METEO, headers=UA, timeout=20, params={
                    "latitude": LAT, "longitude": LON, "timezone": "auto", "timeformat": "unixtime", "forecast_days": 1,
                    "wind_speed_unit": "kmh",
                    "current": "temperature_2m,relative_humidity_2m,wind_speed_10m,wind_gusts_10m,wind_direction_10m,"
                               "surface_pressure,cloud_cover,snowfall,weather_code",
                    "daily": "sunrise,sunset"})
                r.raise_for_status()
                data = r.json()
                store("weather.json", data)
            except Exception as exc:
                log.info("weather failed: %s", exc)
                return
        self.wx = data

    async def kp_index(self):
        if time.time() - self.kp_at < KP_EVERY:
            return
        self.kp_at = time.time()
        rows = cached("kp.json", KP_EVERY)
        if rows is None:
            try:
                r = await self.http.get(KP_URL, headers=UA, timeout=20)
                r.raise_for_status()
                rows = r.json()
                store("kp.json", rows[-4:])
            except Exception as exc:
                log.info("Kp failed: %s", exc)
                return
        try:
            last = rows[-1]
            self.kp = float(last["Kp"] if isinstance(last, dict) else last[1])
        except (KeyError, IndexError, TypeError, ValueError):
            pass

    async def iss_pass(self):
        """The next pass over Portland from the elements iss.py caches; fetched here only when that file is stale."""
        now = time.time()
        if now - self.tle_at > 3600 or self.sky is None or self.sky.iss is None:
            self.tle_at = now
            path = LOGS / "iss_tle_iss.txt"
            age = now - path.stat().st_mtime if path.exists() else 1e9
            if age > TLE_EVERY:
                try:
                    r = await self.http.get(TLE_SOURCES["iss"], headers=UA, timeout=30)
                    r.raise_for_status()
                    if parse_tle(r.text):
                        LOGS.mkdir(exist_ok=True)
                        path.write_text(r.text, encoding="utf-8")
                    elif path.exists():
                        path.touch()
                except Exception as exc:
                    log.info("TLE failed: %s", exc)
            try:
                if self.sky is None:
                    self.sky = await asyncio.to_thread(Sky)
                self.sky.load({"iss": parse_tle(path.read_text(encoding="utf-8"))})
            except Exception as exc:
                log.info("no ISS elements: %s", exc)
                return
        if not self.sky or not self.sky.iss:
            return
        if now - self.pass_at < PASS_EVERY and not (self.next_pass and now > self.next_pass["set"]):
            return
        self.pass_at = now
        ps = await asyncio.to_thread(self.sky.passes, self.sky.iss, now - 600, now + 3 * 86400, 10)
        upcoming = [p for p in ps if p["set"] > now and p["max_el_all"] >= 10]
        self.next_pass = upcoming[0] if upcoming else None

    async def refresh(self):
        await self.weather()
        await self.kp_index()
        await self.iss_pass()

    def lines(self) -> list[str]:
        out = []
        if self.wx:
            try:
                c = self.wx["current"]
                out.append("wx\t%.1f\t%.0f\t%.0f\t%.0f\t%.0f\t%.0f\t%.0f\t%.1f\t%d" % (
                    c["temperature_2m"], c["wind_speed_10m"], c.get("wind_gusts_10m") or c["wind_speed_10m"],
                    c["wind_direction_10m"], c["surface_pressure"], c["relative_humidity_2m"], c["cloud_cover"],
                    c.get("snowfall") or 0, c.get("weather_code") or 0))
                d = self.wx["daily"]
                if datetime.fromtimestamp(d["sunrise"][0]).date() == datetime.now().date():
                    out.append(f"sun\t{d['sunrise'][0]:.0f}\t{d['sunset'][0]:.0f}")
            except (KeyError, IndexError, TypeError):
                pass
        if self.kp is not None:
            out.append(f"kp\t{self.kp:.1f}")
        p = self.next_pass
        if p and p["set"] > time.time():
            # the scope shows the whole time above 10 degrees for a pass nobody could see, the visible part otherwise
            out.append("pass\t%s\t%.0f\t%.0f\t%.0f\t%s\t%s" % (
                "V" if p["visible"] else "N", p["start"], p["end"], p["max_el"], p["start_dir"], p["end_dir"]))
        else:
            out.append("pass")
        return out


async def run(args):
    screen = None if args.print else Screen(args.host, "set_outpost", "sensecap-outpost")
    if screen:
        await screen.start()
    pc = Machine()
    await asyncio.sleep(1.0)
    async with httpx.AsyncClient() as http:
        world = World(http)
        slow_at, sent = 0.0, 0
        while True:
            t0 = time.time()
            await world.refresh()
            tz = datetime.now().astimezone().utcoffset()
            msg = [f"now\t{time.time():.0f}\t{int(tz.total_seconds()) if tz else 0}", pc.line()]
            slow = time.time() - slow_at >= SLOW
            if slow:
                msg += world.lines()
            text = "\n".join(msg)
            if screen:
                if await screen.send(text):
                    sent += 1
                    if slow:
                        slow_at = time.time()
                    if sent % 900 == 1:
                        log.info("sending (%d so far)", sent)
            else:
                print("----", time.strftime("%H:%M:%S"))
                print(text)
                if args.once:
                    return
                slow_at = time.time()
            await asyncio.sleep(max(0.2, FAST - (time.time() - t0)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-outpost.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    args = ap.parse_args()
    setup_logging("outpost", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
