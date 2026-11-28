"""New England drum recorder. Backfill once via FDSN, then listen to EarthScope SeedLink."""
import asyncio
from datetime import UTC, datetime, timedelta
import logging
import math
import statistics
import struct
import time

import httpx
import websockets
from websockets.exceptions import WebSocketException

from .transit_feeds import main

ARCHIVE = "https://service.earthscope.org/fdsnws/dataselect/1/query"
STREAM = "wss://rtserve.earthscope.org/seedlink"
ROW_SECONDS = 600
BINS = 150
ROWS = 6
log = logging.getLogger(__name__)


def signed(value, bits):
    return value - (1 << bits) if value & (1 << (bits - 1)) else value


def waveform(packet):
    """Decode the 1 Hz IU.HRV.00.LHZ stream's big-endian miniSEED 2 Steim records."""
    if len(packet) < 520 or packet[:2] != b"SL":
        return []
    rec = packet[8:]
    if rec[8:20] != b"HRV  00LHZIU":
        return []
    year, day, hour, minute, sec, _, fraction, count, rate, multiplier = struct.unpack_from(">HHBBBBHHhh", rec, 20)
    if (rate, multiplier) != (1, 1) or not count:
        return []
    data_at, block = struct.unpack_from(">HH", rec, 44)
    encoding = 0
    correction_us = 0 if rec[36] & 2 else struct.unpack_from(">i", rec, 40)[0] * 100
    while 48 <= block <= len(rec) - 8:
        kind, tail = struct.unpack_from(">HH", rec, block)
        if kind == 1000:
            encoding, order = rec[block + 4:block + 6]
            if order != 1:
                return []
        elif kind == 1001:
            correction_us += struct.unpack_from("b", rec, block + 5)[0]
        if tail <= block:
            break
        block = tail
    if encoding not in (10, 11) or data_at < 48 or (len(rec) - data_at) % 64:
        return []
    start = datetime(year, 1, 1, tzinfo=UTC) + timedelta(days=day - 1, hours=hour, minutes=minute,
                        seconds=sec, microseconds=fraction * 100 + correction_us)
    stamp = round(start.timestamp())
    first, last = struct.unpack_from(">ii", rec, data_at + 4)
    values = [first]
    first_difference = True
    for i in range(data_at, len(rec), 64):
        words = struct.unpack_from(">16I", rec, i)
        for j in range(3 if i == data_at else 1, 16):
            control = words[0] >> (30 - 2 * j) & 3
            word = words[j]
            if not control:
                continue
            if encoding == 10:
                n, bits = ((4, 8), (2, 16), (1, 32))[control - 1]
            elif control == 1:
                n, bits = 4, 8
            else:
                layout = {(2, 1): (1, 30), (2, 2): (2, 15), (2, 3): (3, 10),
                          (3, 0): (5, 6), (3, 1): (6, 5), (3, 2): (7, 4)}
                if (control, word >> 30) not in layout:
                    return []
                n, bits = layout[control, word >> 30]
            for k in reversed(range(n)):
                if first_difference:
                    first_difference = False  # connects to the previous record
                    continue
                if len(values) < count:
                    delta = signed((word >> (k * bits)) & ((1 << bits) - 1), bits)
                    values.append(values[-1] + delta)
    if len(values) != count or values[-1] != last:
        return []
    return [(stamp + j, v) for j, v in enumerate(values)]


def geocsv(body):
    values = []
    for line in body.splitlines():
        if line[:1].isdigit():
            stamp, value = line.split(",", 1)
            values.append((round(datetime.fromisoformat(stamp.strip()).timestamp()), int(value)))
    return values


def drum(samples, now):
    start = (now // ROW_SECONDS - ROWS + 1) * ROW_SECONDS
    window = {ts: v for ts, v in samples.items() if start <= ts <= now}
    if not window:
        return "empty"
    center = statistics.median(window.values())
    offsets = sorted(abs(v - center) for v in window.values())
    scale = max(1, math.ceil(offsets[int(.995 * (len(offsets) - 1))]))
    lines = [f"wave\t{start}\t{max(window)}\t{scale}"]
    def encode(value):
        return max(1, min(255, round((value - center) * 127 / scale) + 128))
    for row in range(ROWS):
        envelope = bytearray()
        for col in range(BINS):
            ts = start + row * ROW_SECONDS + col * 4
            values = [window[t] for t in range(ts, ts + 4) if t in window]
            envelope.extend((encode(min(values)), encode(max(values))) if values else (0, 0))
        lines.append(f"row\t{row}\t{envelope.hex()}")
    return "\n".join(lines)


class Recorder:
    def __init__(self):
        self.samples = {}
        self.stream = None
        self.last_seed = 0

    async def listen(self):
        while True:
            try:
                async with websockets.connect(STREAM, subprotocols=["SeedLink3.1"], ping_interval=None,
                                              open_timeout=20, close_timeout=5) as socket:
                    for command in ("STATION HRV IU", "SELECT 00LHZ.D", "DATA"):
                        await socket.send((command + "\r").encode())
                        if (await asyncio.wait_for(socket.recv(), 15)).strip() != b"OK":
                            raise ValueError("SeedLink selection failed")
                    await socket.send(b"END\r")
                    while True:
                        packet = await asyncio.wait_for(socket.recv(), 600)
                        self.samples.update(waveform(packet))
            except (OSError, ValueError, TimeoutError, WebSocketException) as exc:
                log.warning("SeedLink disconnected: %s", exc)
                await asyncio.sleep(30)

    async def fetch(self, client):
        """Show time-aligned 1 Hz vertical ground-motion counts at Harvard, Massachusetts."""
        now = int(time.time())
        if self.stream is None:
            self.stream = asyncio.create_task(self.listen())
        # One archive request fills the drum on startup. SeedLink supplies subsequent observations.
        if not self.last_seed or (not self.samples and now - self.last_seed > 900):
            self.last_seed = now
            try:
                start = datetime.fromtimestamp(now - 3600, UTC).strftime("%Y-%m-%dT%H:%M:%S")
                end = datetime.fromtimestamp(now, UTC).strftime("%Y-%m-%dT%H:%M:%S")
                r = await client.get(ARCHIVE, params=dict(net="IU", sta="HRV", loc="00", cha="LHZ",
                                     starttime=start, endtime=end, format="geocsv"), timeout=45)
                r.raise_for_status()
                self.samples.update(geocsv(r.text))
            except (OSError, ValueError, httpx.HTTPError) as exc:
                log.warning("Archive backfill unavailable: %s", exc)
        self.samples = {t: v for t, v in self.samples.items() if t >= now - 3700}
        return drum(self.samples, int(time.time()))


if __name__ == "__main__":
    main("seismograph", Recorder().fetch, 12)
