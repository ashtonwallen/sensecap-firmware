"""Deliver timestamped observations for MBTA, river gauges and seismic traces."""
import argparse
import asyncio
import logging
import time

import httpx

from .common import Screen, setup_logging


def main(name, fetch, period):
    parser = argparse.ArgumentParser(description=fetch.__doc__)
    parser.add_argument("--host", default=f"sensecap-{name}.local")
    parser.add_argument("--print", action="store_true")
    parser.add_argument("--once", action="store_true", help="print one snapshot and exit")
    args = parser.parse_args()
    printing = args.print or args.once
    setup_logging(name, console=not printing)

    async def run():
        screen = None if printing else Screen(args.host, f"set_{name}", f"sensecap-{name}")
        if screen:
            await screen.start()
        snapshot = ""
        next_poll = 0
        async with httpx.AsyncClient(timeout=30, follow_redirects=True,
                                     headers={"User-Agent": f"SenseCAP-{name}/1.0"}) as client:
            while True:
                if time.monotonic() >= next_poll:
                    try:
                        snapshot = await fetch(client)
                        next_poll = time.monotonic() + period
                    except (httpx.HTTPError, ValueError, KeyError, TypeError, OSError) as exc:
                        logging.getLogger(name).warning("Feed unavailable: %s", exc)
                        next_poll = time.monotonic() + min(period, 90)
                message = f"clock\t{int(time.time())}\n" + snapshot
                if printing:
                    print(message)
                    if args.once:
                        return
                elif screen.connected.is_set():
                    await screen.send(message)
                await asyncio.sleep(min(period, 15))

    try:
        asyncio.run(run())
    except KeyboardInterrupt:
        pass
