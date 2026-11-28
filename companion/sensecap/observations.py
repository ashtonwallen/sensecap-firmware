"""Deliver dated snapshots to the active firmware and replay them after reconnects."""
import argparse
import asyncio
import json
import logging
import os
import time

import httpx

from . import LOGS
from .common import Screen, setup_logging


def main(name, fetch, interval):
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default=f"sensecap-{name}.local")
    parser.add_argument("--print", action="store_true", help="print one snapshot and exit")
    parser.add_argument("--once", action="store_true", help="publish one snapshot and exit")
    args = parser.parse_args()
    setup_logging(name)

    async def run():
        screen = None if args.print else Screen(args.host, f"set_{name}", f"sensecap-{name}")
        if screen:
            await screen.start()
        async with httpx.AsyncClient(timeout=35, follow_redirects=True,
                                     headers={"User-Agent": f"SenseCAP-{name}/1.0"}) as http:
            messages, due, fetched, sent_service = [], 0, 0, None
            # The ocean and ice packets contain their own observation dates. A cached
            # replay remains useful on a disconnected morning. DSN links expire in minutes.
            archive = LOGS / (name + "_snapshot.json") if interval >= 3600 else None
            cached = False
            if archive and screen:
                try:
                    saved = json.loads(archive.read_text(encoding="utf-8"))
                    if isinstance(saved, list) and all(isinstance(s, str) for s in saved):
                        messages, cached = saved, True
                except (OSError, ValueError):
                    pass
            while True:
                now = time.monotonic()
                if now >= due:
                    try:
                        messages = await fetch(http)
                        fetched = time.monotonic()
                        due = fetched + interval
                        cached = False
                        sent_service = None
                    except Exception:
                        if args.once or args.print:
                            raise
                        logging.getLogger(name).exception("Source update failed")
                        due = time.monotonic() + min(120, interval)
                    else:
                        if archive:
                            try:
                                tmp = archive.with_suffix(f".{os.getpid()}.tmp")
                                tmp.write_text(json.dumps(messages), encoding="utf-8")
                                tmp.replace(archive)
                            except OSError:
                                logging.getLogger(name).warning("Snapshot cache unavailable")
                if args.print:
                    for msg in messages:
                        print(msg)
                    return
                service = screen.service
                if service is None:
                    sent_service = None
                elif messages and service is not sent_service and (archive or now - fetched < interval):
                    if cached:
                        logging.getLogger(name).info("Delivering last dated snapshot")
                    for message in messages:
                        if not await screen.send(message):
                            break
                    else:
                        sent_service = service
                        if args.once:
                            return
                await asyncio.sleep(min(3, interval))

    asyncio.run(run())
