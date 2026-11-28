"""Spectate public nine-line games on OGS. Between live games, replay recorded ones."""

import argparse
import asyncio
import json
import logging
import random
from pathlib import Path

import httpx
import websockets

from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.gotv")
BASE = "https://online-go.com/api/v1"
SOCKET = "wss://wsp.online-go.com"
ARCHIVE = Path(__file__).with_name("data") / "gotv_archive.json"
FILES = "ABCDEFGHJ"


def neighbors(p):
    x, y = p % 9, p // 9
    if x:
        yield p - 1
    if x < 8:
        yield p + 1
    if y:
        yield p - 9
    if y < 8:
        yield p + 9


def chain(board, p):
    seen, todo, free = {p}, [p], set()
    while todo:
        here = todo.pop()
        for other in neighbors(here):
            if board[other] == ".":
                free.add(other)
            elif board[other] == board[p] and other not in seen:
                seen.add(other)
                todo.append(other)
    return seen, free


def positions(moves):
    """Reconstruct the actual position and prisoners after each recorded play or pass."""
    board, taken, recent = ["."] * 81, [0, 0], []
    yield "".join(board), -1, 0, 0, ""
    for i, (x, y) in enumerate(moves):
        side = i % 2
        stone, enemy = "BW"[side], "WB"[side]
        p = -1
        if x == y == -1:
            label = "PASS"
        else:
            if not (0 <= x < 9 and 0 <= y < 9) or board[y * 9 + x] != ".":
                raise ValueError("Unexpected move in nine-line record")
            p = y * 9 + x
            board[p] = stone
            for n in neighbors(p):
                if board[n] != enemy:
                    continue
                group, free = chain(board, n)
                if not free:
                    taken[side] += len(group)
                    for point in group:
                        board[point] = "."
            group, free = chain(board, p)
            if not free:
                taken[1 - side] += len(group)
                for point in group:
                    board[point] = "."
            label = FILES[x] + str(9 - y)
        recent.append(label)
        yield "".join(board), p, *taken, " ".join(recent[-6:])


def unpack(detail):
    g = detail["gamedata"]
    if (
        (g["width"], g["height"], g.get("handicap", 0)) != (9, 9, 0)
        or g.get("rengo")
        or (g.get("initial_player", "black") != "black" or any(g.get("initial_state", {}).values()))
    ):
        raise ValueError("Not an ordinary nine-line game")
    winner = "B" if detail.get("white_lost") else "W" if detail.get("black_lost") else ""
    return {
        "id": detail["id"],
        "black": g["players"]["black"]["username"],
        "white": g["players"]["white"]["username"],
        "rules": g["rules"],
        "komi": g["komi"],
        "outcome": (detail.get("outcome") or "") if detail.get("ended") else "",
        "winner": winner,
        "moves": [m[:2] for m in g["moves"]],
        "phase": g.get("phase", "play"),
        "ended": bool(detail.get("ended")),
    }


def field(value, limit, fallback="-"):
    # The on-device bitmap font supports Latin capitals/digits and a small punctuation set.
    return clean(str(value), limit).encode("ascii", "ignore").decode().upper() or fallback


def message(g, mode, i, pos, final=False):
    board, last, cb, cw, recent = pos
    outcome = field(g["outcome"], 20) if final and g.get("outcome") else ""
    if outcome and g.get("winner"):
        outcome = g["winner"] + " + " + outcome
    return "\t".join(
        map(
            str,
            [
                "go",
                mode,
                g["id"],
                field(g["black"], 22, "BLACK"),
                field(g["white"], 22, "WHITE"),
                field(g["rules"], 18),
                g["komi"],
                i,
                last,
                1 + i % 2,
                board,
                cb,
                cw,
                outcome,
                recent,
                g.get("phase", "play"),
            ],
        )
    )


async def discover(previous):
    async with asyncio.timeout(12):
        async with websockets.connect(SOCKET, open_timeout=7, close_timeout=1, max_size=2**21) as ws:
            for start in (0, 100):
                seq = start + 1
                await ws.send(
                    json.dumps(
                        [
                            "gamelist/query",
                            {
                                "list": "live",
                                "sort_by": "rank",
                                "where": {},
                                "from": start,
                                "limit": 100,
                                "channel": "",
                            },
                            seq,
                        ]
                    )
                )
                while True:
                    packet = json.loads(await ws.recv())
                    if packet[0] == seq:
                        break
                rows = packet[1].get("results", [])
                matches = [
                    g
                    for g in rows
                    if g["width"] == g["height"] == 9
                    and g["phase"] == "play"
                    and not any(g.get(k) for k in ("private", "paused", "rengo", "handicap"))
                    and g["id"] != previous
                ]
                # Prefer games that are just opening while still following each one to its end.
                if matches:
                    return min(matches, key=lambda g: abs(g.get("move_number", 0) - 12))["id"]
                if len(rows) < 100:
                    break
    return None


async def live(client, gid, emit, once):
    previous = None
    while True:
        response = await client.get(f"{BASE}/games/{gid}")
        response.raise_for_status()
        g = unpack(response.json())
        states = list(positions(g["moves"]))
        last = len(states) - 1
        # First tune-in and undos use an authoritative full board. Catch up short bursts in order.
        first = last
        if previous is not None and g["moves"][: len(previous)] == previous:
            first = min(last, max(len(previous) + 1, last - 5))
        for i in range(first, last + 1):
            await emit(message(g, "LIVE", i, states[i], final=g["ended"] and i == last))
            if i < last:
                await asyncio.sleep(0.4)
        if once or g["ended"]:
            if g["ended"] and not once:
                await asyncio.sleep(7)
            return
        previous = g["moves"]
        await asyncio.sleep(6)


async def run(args):
    screen = None if args.print else Screen(args.host, "set_gotv", "sensecap-gotv")
    if screen:
        await screen.start()
        if args.once:
            await asyncio.wait_for(screen.connected.wait(), 30)
    archive = json.loads(ARCHIVE.read_text(encoding="utf8"))
    random.shuffle(archive)
    slot = 0

    async def emit(line):
        if args.print:
            print(line, flush=True)
        else:
            await screen.send(line)

    prior = None
    async with httpx.AsyncClient(timeout=10, headers={"User-Agent": "SenseCAP-GoTV/1.0"}) as client:
        while True:
            if not args.archive:
                try:
                    gid = await discover(prior)
                    if gid:
                        prior = gid
                        await live(client, gid, emit, args.once)
                        if args.once:
                            return
                        continue
                except (
                    OSError,
                    TimeoutError,
                    httpx.HTTPError,
                    websockets.WebSocketException,
                    ValueError,
                    KeyError,
                    TypeError,
                ) as e:
                    log.info("OGS unavailable: %s", e)
            g = archive[slot % len(archive)]
            slot += 1
            for i, pos in enumerate(positions(g["moves"])):
                final = i == len(g["moves"])
                await emit(message(g, "REPLAY", i, pos, final=final))
                if args.once:
                    return
                await asyncio.sleep(6 if final else 2.4)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--host", default="sensecap-gotv.local")
    p.add_argument("--print", action="store_true")
    p.add_argument("--once", action="store_true")
    p.add_argument("--archive", action="store_true")
    args = p.parse_args()
    setup_logging("gotv")
    asyncio.run(run(args))


if __name__ == "__main__":
    main()
