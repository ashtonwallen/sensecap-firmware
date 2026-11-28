"""Replay July 9, 2023 RoboCup Soccer Simulation 2D finals-stage match logs.

Source: https://archive.robocup.info/Soccer/Simulation/2D/logs/RoboCup/2023/Finals/
The packaged championship contains the same sampled positions as the converter.
"""

import argparse
import asyncio
import gzip
import hashlib
import io
import logging
import os
import re
import zlib
from dataclasses import dataclass
from pathlib import Path

import httpx

from . import LOGS
from .common import Screen, setup_logging

log = logging.getLogger("robotsoccer")
ARCHIVE = "archive.robocup.info/Soccer/Simulation/2D/logs/RoboCup/2023/Finals/"
BUNDLED = Path(__file__).with_name("robotsoccer_2023_final.gz")
SAMPLE = 51
MAX_BYTES = 26 * 1024 * 1024
MAX_PACKED = 4500 * SAMPLE


@dataclass(frozen=True)
class Match:
    name: str
    left: str
    right: str
    stage: str
    source_hash: str
    packed_hash: str


MATCHES = (
    Match(
        "20230709123628-HELIOS2023_1-vs-CYRUS_0",
        "HELIOS2023",
        "CYRUS",
        "FINAL",
        "49a98f91b70b28ac9c4ac0409055227bf8c12f9244e50cfd34f99a45cc507f8a",
        "21b092270a95877eb9509f1aff6510f2f7f2e62e54e76b99ad08667e0c94007c",
    ),
    Match(
        "20230709122152-CYRUS_3-vs-YuShan2023_0",
        "CYRUS",
        "YuShan2023",
        "FINALS ROUND",
        "89e0386de578d79e5de5482d8160407af8d2f227749761b8d8fda8f0f49030b5",
        "ae7a77796403e72fcefe5e54a2a33cbf58e33697357e5c10b0e8f3f2032d26c1",
    ),
    Match(
        "20230709120904-Oxsy_1-vs-YuShan2023_3",
        "Oxsy",
        "YuShan2023",
        "FINALS ROUND",
        "2eab16119cf337545260ed34b2d47ef542b1028742ce5e18bcc3e2aa4aab6aff",
        "da3102dd949a7c3850f63395e93d2f86d41e21f4b0a2cc68cf74bc26d2e8e166",
    ),
)
BALL = re.compile(rb"\(show (\d+) \(\(b\) ([^ ]+) ([^ ]+) ")
PLAYER = re.compile(rb"\(\(([lr]) (\d+)\) \d+ (0x[\da-fA-F]+) ([^ ]+) ([^ ]+) ")
MODES = (
    b"before_kick_off",
    b"play_on",
    b"kick_off",
    b"kick_in",
    b"free_kick",
    b"goal_kick",
    b"corner_kick",
    b"offside",
    b"foul_charge",
    b"goal",
    b"time_over",
)


def phase(value):
    base, _, suffix = value.rpartition(b"_")
    side = {b"l": 1, b"r": 2}.get(suffix, 0)
    name = base if side else value
    return (MODES.index(name) if name in MODES else 11) + side * 32


def point(x, y):
    return (max(0, min(226, 113 + round(2 * float(x)))), max(0, min(150, 75 + round(2 * float(y)))))


def convert(raw, match):
    if hashlib.sha256(raw).hexdigest() != match.source_hash:
        raise ValueError("Unexpected RoboCup match checksum")
    lines = io.BytesIO(raw)
    if lines.readline().strip() != b"ULG6":
        raise ValueError("Unsupported game log format")
    params = lines.readline()
    if not all(item in params for item in (b"(simulator_step 100)", b"(half_time 300)")):
        raise ValueError("Unexpected game clock")
    result = bytearray()
    score, mode, shows = (0, 0), 0, 0
    for line in lines:
        if line.startswith(b"(playmode "):
            mode = phase(line.rstrip().rstrip(b")").split()[-1])
        elif line.startswith(b"(team "):
            _, _, left, right, a, b = line.rstrip().rstrip(b")").split()
            if left.decode() != match.left or right.decode() != match.right:
                raise ValueError("Unexpected teams")
            score = int(a), int(b)
        elif line.startswith(b"(show "):
            shows += 1
            # Retain duplicate clock cycles during stoppages; player positions
            # can keep changing while the official match clock is stopped.
            if shows % 2 == 0 and mode != 10:
                continue
            ball = BALL.match(line)
            if not ball:
                raise ValueError("Missing ball")
            clock = int(ball[1])
            coords = bytearray([255]) * 46
            coords[:2] = point(ball[2], ball[3])
            for player in PLAYER.finditer(line):
                side, shirt, state, x, y = player.groups()
                n = int(shirt)
                if not 1 <= n <= 11:
                    raise ValueError("Unexpected shirt number")
                if int(state, 16) & 1:
                    slot = n if side == b"l" else n + 11
                    coords[2 * slot : 2 * slot + 2] = point(x, y)
            result.extend(clock.to_bytes(2, "little") + bytes((*score, mode)) + coords)
    if not 2 * SAMPLE <= len(result) <= MAX_PACKED or result[-SAMPLE + 4] != 10:
        raise ValueError("Incomplete match")
    return bytes(result)


def valid_packed(data, match):
    return len(data) <= MAX_PACKED and hashlib.sha256(data).hexdigest() == match.packed_hash


def read_bundle():
    with gzip.open(BUNDLED, "rb") as stream:
        data = stream.read(MAX_PACKED + 1)
    if not valid_packed(data, MATCHES[0]):
        raise ValueError("Damaged packaged championship replay")
    return data


async def download(client, match):
    # The historical archive also serves plain HTTP when its TLS certificate
    # expires. Verify the exact uncompressed log against the pinned digest.
    tail = ARCHIVE + match.name + ".rcg.gz"
    for scheme in ("https", "http"):
        try:
            async with (
                asyncio.timeout(35),
                client.stream(
                    "GET", f"{scheme}://{tail}", headers={"Accept-Encoding": "gzip"}
                ) as reply,
            ):
                reply.raise_for_status()
                wire = bytearray()
                async for part in reply.aiter_raw(64 * 1024):
                    if len(wire) + len(part) > MAX_BYTES:
                        raise ValueError("Oversized match download")
                    wire.extend(part)
            break
        except (httpx.HTTPError, TimeoutError):
            if scheme == "http":
                raise
    if wire.startswith(b"\x1f\x8b"):
        with gzip.GzipFile(fileobj=io.BytesIO(wire)) as stream:
            raw = stream.read(MAX_BYTES + 1)
        if len(raw) > MAX_BYTES:
            raise ValueError("Oversized expanded match")
    else:
        raw = bytes(wire)
    data = await asyncio.to_thread(convert, raw, match)
    if not valid_packed(data, match):
        raise ValueError("Unexpected converted match checksum")
    return data


async def load_match(client, index, cache):
    match = MATCHES[index]
    path = cache / (match.name + ".replay")
    try:
        with path.open("rb") as stream:
            cached = stream.read(MAX_PACKED + 1)
        if valid_packed(cached, match):
            return cached
    except OSError:
        pass
    if index == 0:
        try:
            return read_bundle()
        except (OSError, ValueError, EOFError, zlib.error):
            log.warning("Packaged championship unavailable; fetching its source")
    data = await download(client, match)
    tmp = path.with_suffix(f".{os.getpid()}.tmp")
    try:
        cache.mkdir(exist_ok=True, parents=True)
        tmp.write_bytes(data)
        tmp.replace(path)
    except OSError:
        log.warning("Could not cache %s", match.name)
    return data


def packets(index, data):
    match = MATCHES[index]
    yield f"B\t{index}\t{match.left}\t{match.right}\t{match.stage}\t{len(data) // SAMPLE}"
    for offset in range(0, len(data), 36 * SAMPLE):
        yield f"D\t{index}\t{offset // SAMPLE}\t{data[offset : offset + 36 * SAMPLE].hex()}"
    yield f"E\t{index}"


async def run(args):
    screen = None if args.print else Screen(args.host, "set_robotsoccer", "sensecap-robotsoccer")
    if screen:
        await screen.start()
    cache = LOGS / "robotsoccer_replays"
    async with httpx.AsyncClient(
        timeout=12, headers={"User-Agent": "SenseCAP-RobotSoccer/1.0"}
    ) as client:
        library = {}

        async def gather_matches():
            for i, match in enumerate(MATCHES):
                if i in library:
                    continue
                try:
                    library[i] = await load_match(client, i, cache)
                except (httpx.HTTPError, OSError, ValueError, EOFError, zlib.error) as e:
                    log.warning("Replay unavailable for %s: %s", match.name, e)

        if args.print:
            await gather_matches()
            for i, data in sorted(library.items()):
                match = MATCHES[i]
                print(
                    f"{match.left} {data[-SAMPLE + 2]}-{data[-SAMPLE + 3]} {match.right} / "
                    f"{len(data) // SAMPLE} samples / RoboCup 2023 {match.stage}"
                )
            if not library:
                raise SystemExit("No verified replays available")
            return
        loading = asyncio.create_task(gather_matches())
        sent = set()
        previous = None
        unavailable_sent = False
        retry_at = 0
        try:
            while True:
                service = screen.service
                if service is not previous:
                    sent.clear()
                    previous = service
                    unavailable_sent = False
                if service is not None:
                    for i in sorted(library.keys() - sent):
                        for packet in packets(i, library[i]):
                            if screen.service is not service or not await screen.send(packet):
                                break
                            await asyncio.sleep(0.05)
                        else:
                            sent.add(i)
                if loading.done():
                    await loading
                    if args.once and library and service is not None and sent == library.keys():
                        return
                    if not library and service is not None:
                        if args.once:
                            raise RuntimeError("No verified replays available")
                        if not unavailable_sent:
                            unavailable_sent = await screen.send("STATUS\tMATCH ARCHIVE UNAVAILABLE")
                    if len(library) < len(MATCHES):
                        now = asyncio.get_running_loop().time()
                        if not retry_at:
                            retry_at = now + 300
                        elif now >= retry_at:
                            loading = asyncio.create_task(gather_matches())
                            retry_at = 0
                await asyncio.sleep(1)
        finally:
            loading.cancel()
            await asyncio.gather(loading, return_exceptions=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="sensecap-robotsoccer.local")
    parser.add_argument("--once", action="store_true", help="publish all available matches once")
    parser.add_argument(
        "--print", action="store_true", help="list verified match results without a screen"
    )
    args = parser.parse_args()
    setup_logging("robotsoccer")
    asyncio.run(run(args))


if __name__ == "__main__":
    main()
