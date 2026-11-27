"""Claude Code / Codex session roster, shared with Perch.

Perch's bridge owns the event logic (D:\\Projects\\Simulations\\Perch\\bridge\\perch_bridge.py).
Halo's Claude hooks and Perch's Codex hook send to UDP 47616; whichever feeder is running listens.
"""
import asyncio
import sys
from pathlib import Path

PERCH_BRIDGE = Path(r"D:\Projects\Simulations\Perch\bridge")
sys.path.insert(0, str(PERCH_BRIDGE))
import perch_bridge  # noqa: E402

PORT = perch_bridge.PORT


async def listen():
    roster = perch_bridge.Roster()
    loop = asyncio.get_running_loop()
    await loop.create_datagram_endpoint(lambda: perch_bridge.Feed(roster), local_addr=("127.0.0.1", PORT))

    async def poll_runwatch():  # who's waiting on you / has an unread reply, from Runwatch
        while True:
            roster.set_board(await asyncio.to_thread(perch_bridge.read_runwatch))
            await asyncio.sleep(perch_bridge.RUNWATCH_EVERY)

    asyncio.ensure_future(poll_runwatch())
    return roster


def rows(roster) -> list[tuple[str, str, str]]:
    """(source, name, state) per session, most urgent first."""
    roster.expire()
    out = []
    for line in roster.payload().splitlines():
        f = line.split("\t")
        if len(f) >= 4:
            out.append((f[1], f[2], f[3]))
    return out
