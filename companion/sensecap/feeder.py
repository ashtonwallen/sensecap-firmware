"""Feeds the Feeder firmware: which feeder birds are being seen around Portland, Maine this month,
and the weather there.

Birds: iNaturalist research-grade bird observations within 40 km over the last 30 days (no key),
hourly. Only species the firmware can draw are sent, most-seen first; the firmware picks visitors
weighted by these counts. Weather: Open-Meteo, every 10 minutes.

Lines sent to the `set_birds` action:
  wx <TAB> tempF code is_day wind_mph wind_dir visibility_m sunrise_min sunset_min
  birds <TAB> count
  bird <TAB> common name <TAB> observations

Run: uv run python -m sensecap.feeder [--host sensecap-feeder.local] [--print] [--once]
"""
import argparse
import asyncio
import logging
import time
from datetime import date, timedelta

import httpx

from .coastwx import LAT, LON, weather_line
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.feeder")
INAT = "https://api.inaturalist.org/v1/observations/species_counts"
# Must match the `key` names in firmware/feeder.h (matched as lowercase substrings).
FEEDER_BIRDS = [
    "black-capped chickadee", "tufted titmouse", "blue jay", "northern cardinal", "american goldfinch",
    "white-breasted nuthatch", "red-breasted nuthatch", "downy woodpecker", "hairy woodpecker",
    "red-bellied woodpecker", "dark-eyed junco", "mourning dove", "house finch", "purple finch",
    "american robin", "house sparrow", "white-throated sparrow", "song sparrow", "american tree sparrow",
    "pine siskin", "redpoll", "red-winged blackbird", "common grackle", "european starling",
    "eastern bluebird", "carolina wren",
]


async def bird_lines(http: httpx.AsyncClient) -> list[str] | None:
    params = {
        "taxon_id": 3, "lat": LAT, "lng": LON, "radius": 40,
        "d1": (date.today() - timedelta(days=30)).isoformat(),
        "quality_grade": "research", "verifiable": "true", "per_page": 200, "locale": "en",
    }
    try:
        r = await http.get(INAT, params=params, timeout=30,
                           headers={"User-Agent": "sensecap-feeder/0.1 (personal desk display)"})
        r.raise_for_status()
        results = r.json().get("results") or []
    except Exception as exc:
        log.warning("iNaturalist fetch failed: %s", exc)
        return None
    found = []
    for res in results:
        name = ((res.get("taxon") or {}).get("preferred_common_name") or "").strip()
        low = name.lower()
        if name and any(k in low for k in FEEDER_BIRDS):
            found.append((int(res.get("count") or 0), clean(name, 40)))
    found.sort(reverse=True)
    return [f"birds\t{len(found[:24])}"] + [f"bird\t{n}\t{c}" for c, n in found[:24]]


async def run(args):
    screen = None if args.print else Screen(args.host, "set_birds", "sensecap-feeder")
    if screen:
        await screen.start()
    birds, birds_at = None, 0.0
    wx, wx_at = None, 0.0
    last_sent = 0.0
    async with httpx.AsyncClient() as http:
        while True:
            changed = False
            if time.time() - birds_at > (3600 if birds else 120):
                birds_at = time.time()
                b = await bird_lines(http)
                if b:
                    birds, changed = b, True
            if time.time() - wx_at > (600 if wx else 60):
                wx_at = time.time()
                w = await weather_line(http)
                if w:
                    wx, changed = w, True
            text = "\n".join(([wx] if wx else []) + (birds or []))
            if text and (changed or time.time() - last_sent > 600):
                if screen:
                    if await screen.send(text):
                        last_sent = time.time()
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print(text)
                    last_sent = time.time()
            if args.once:
                return
            # retry soon while the screen hasn't taken it yet
            await asyncio.sleep(30 if time.time() - last_sent > 600 else 60)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-feeder.local")
    ap.add_argument("--print", action="store_true", help="print what would be sent instead of sending")
    ap.add_argument("--once", action="store_true", help="with --print: print once and exit")
    args = ap.parse_args()
    if args.once:
        args.print = True
    setup_logging("feeder", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
