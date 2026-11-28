"""Feeds the Village firmware with the real weather in Portland, Maine.

Open-Meteo current conditions (no key), every 10 minutes, sent as one line:
    wx<TAB><temp F><TAB><WMO code><TAB><wind mph><TAB><is_day>
The firmware shows clear weather when nothing has arrived for 3 hours.
Run: uv run python -m sensecap.village [--host sensecap-village.local] [--print]
"""
import argparse
import asyncio
import logging
import time

import httpx

from .common import Screen, setup_logging

log = logging.getLogger("sensecap.village")
LAT, LON = 43.66, -70.26
URL = "https://api.open-meteo.com/v1/forecast"
EVERY = 600


async def fetch(http: httpx.AsyncClient) -> str | None:
    params = {
        "latitude": LAT,
        "longitude": LON,
        "current": "temperature_2m,weather_code,is_day,wind_speed_10m",
        "temperature_unit": "fahrenheit",
        "wind_speed_unit": "mph",
        "timezone": "America/New_York",
    }
    try:
        r = await http.get(URL, params=params, timeout=20)
        r.raise_for_status()
        cur = r.json()["current"]
        return "wx\t{:.1f}\t{}\t{:.1f}\t{}".format(
            float(cur["temperature_2m"]), int(cur["weather_code"]), float(cur["wind_speed_10m"]), int(cur["is_day"]))
    except Exception as exc:
        log.warning("weather fetch failed: %s", exc)
        return None


async def run(args):
    screen = None if args.print else Screen(args.host, "set_weather", "sensecap-village")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        line, fetched = None, 0.0
        while True:
            if line is None or time.time() - fetched >= EVERY:
                new = await fetch(http)
                if new:
                    line, fetched = new, time.time()
            sent = False
            if line and screen:
                sent = await screen.send(line)
                if sent:
                    log.info("sent %s", line.replace("\t", " "))
            elif line:
                print(time.strftime("%H:%M:%S"), repr(line))
                if args.once:
                    return
                sent = True
            # retry sooner while the screen isn't taking it
            await asyncio.sleep(EVERY if sent else 15)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-village.local")
    ap.add_argument("--print", action="store_true", help="print the line instead of sending it")
    ap.add_argument("--once", action="store_true", help="with --print: fetch once and exit")
    args = ap.parse_args()
    setup_logging("village", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
