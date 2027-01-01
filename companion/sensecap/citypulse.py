"""Feeds the City Pulse firmware (citypulse.yaml): a city's buses, trams, trains, metros and ferries as moving lights
whose trails draw the street map, live and as a replay of up to the last 24 hours.

Sources, none of which needs a key or an account:
  Helsinki   HSL high-frequency positioning, MQTT over TLS at mqtt.hsl.fi:8883 (CC BY 4.0). While Helsinki is on the
             screen this asks only for the messages in which a vehicle has moved on by about 50 to 100 metres, and for
             doors opening and requests for a green light. The rest of the time the same positions come from HSL's
             GTFS-realtime file every 15 seconds, a seventh of the traffic.
  Others     GTFS-realtime VehiclePositions, every 15 to 30 seconds (the table CITIES says where and under which terms).

What happens to a position: the recorder of its city joins it to the vehicle's path (in metres from the middle of the
city), every quarter of an hour the paths are thinned to the points that matter and written to disk as a chunk, and for
the screen each chunk is turned into pixels. While a city is on the screen its newest positions go out as short live
chunks a few seconds long. firmware/citypulse.h describes the format and plays it.

Files: logs/citypulse_history/<city>/<start>.npz, a quarter of an hour each, the last 24 recorded hours of every city.
data/citypulse_<city>.npz is a recorded stretch that stands in until there are two hours of history. Every city is
recorded while this firmware is on the screen.

Run: uv run python -m sensecap.citypulse [--host H]
  --print --once [--view N] [--hours H] [--dump FILE]   write the messages for one view instead of sending them
  --ago S         with that: as if the recording ended S seconds from now, to try out the live picture
  --no-fetch      use only what is on disk (--history DIR: somewhere else)
  --seed HOURS    make data/citypulse_<city>.npz from the newest hours of the history
  --bake          rebuild firmware/citypulse_font.h and the table of views in it (Inter, as ESPHome caches it)
"""
from __future__ import annotations

import argparse
import asyncio
import json
import logging
import math
import os
import re
import ssl
import struct
import time
import zipfile
from collections import OrderedDict, deque
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
from zoneinfo import ZoneInfo

import httpx
import numpy as np

from . import FIRMWARE, LOGS
from .common import setup_logging
from .picrelay import PicScreen, pack6, screen_text

log = logging.getLogger("sensecap.citypulse")

UA = {"User-Agent": "SenseCAP-citypulse/1.0 (+https://github.com/ashtonwallen/sensecap-firmware)"}
HISTORY = LOGS / "citypulse_history"
DATA = Path(__file__).parent / "data"

BUS, TRAM, TRAIN, METRO, FERRY = range(5)
DOORS, GREEN = 0, 1           # short flashes on the live picture: doors opening, a request for a green light
LOOPS = [0, 3, 12, 24]        # hours replayed, by the screen's setting
CHUNK = 900                   # seconds in a finished chunk
KEEP = 24 * 3600              # recorded time kept for each city
KEEP_DAYS = 8                 # and how old it may get
PART = 8400                   # payload bytes a message, 11 KB as text: the screen holds it in internal RAM
MAX_BYTES = 4_200_000         # data for one view at most
FAST = 50.0                   # m/s; anything quicker is a wrong position
WIDE = (22.0, 600.0)          # metres a path may be off (beside, along) on views WIDE_KM across or more: under half a pixel
WIDE_KM = 18
PARKED = 300                  # a vehicle that stands still longer than this is no longer shown


# ---- cities ------------------------------------------------------------------------------------------------
@dataclass(frozen=True)
class City:
    key: str
    zone: str                 # label of the clock
    tz: str
    lat: float
    lon: float
    url: str                  # GTFS-realtime VehiclePositions
    every: float              # seconds between requests
    lag: float                # positions are complete this many seconds after the fact
    kind: object = None       # (route, vehicle) -> kind
    line: object = str        # route -> what the public calls it
    mqtt: bool = False
    step: int = 10            # seconds in a live chunk; divides CHUNK


@dataclass(frozen=True)
class View:
    name: str
    city: str
    lat: float
    lon: float
    km: float                 # across the 480 pixels


def _num(s: str) -> int:
    d = "".join(c for c in s if c.isdigit())
    return int(d) if d else -1


def hsl_line(route: str) -> str:
    """HSL's route ids begin with a digit for the area and fill up with zeros: 2533 is the 533, 1006T the 6T. Those of
    trains and the metro end in the line's letter: 3001I is the I, 31M1 the M1."""
    rail = re.fullmatch(r"3\d+([A-Z]\d?)", route)
    return rail[1] if rail else route[1:].lstrip("0") or route


HSL_OPERATORS = {40: TRAM, 50: METRO, 60: FERRY, 90: TRAIN}


def hsl_kind(route: str, vehicle: str) -> int:
    return HSL_OPERATORS.get(_num(vehicle.split("/")[0]), BUS)


def ttc_kind(route: str, vehicle: str) -> int:
    return TRAM if 4400 <= _num(vehicle) <= 4999 and vehicle.isdigit() else BUS     # the streetcars' numbers


def mbta_kind(route: str, vehicle: str) -> int:
    if route in ("Red", "Orange", "Blue"):
        return METRO
    return TRAM if route.startswith(("Green", "Mattapan")) else TRAIN if route.startswith("CR-") else \
        FERRY if route.startswith("Boat") else BUS


def seq_kind(route: str, vehicle: str) -> int:
    r = route.split("-")[0]
    if r.startswith("F") and r[1:].isdigit() or r.startswith("NHAM") or r.startswith("SYDS"):
        return FERRY
    return TRAM if r.startswith("L") and r[1:].isdigit() or r == "GLKN" else \
        TRAIN if len(r) == 4 and r.isalpha() and r.isupper() else BUS


CITIES = {c.key: c for c in (
    City("helsinki", "HELSINKI", "Europe/Helsinki", 60.205, 24.93, "https://realtime.hsl.fi/realtime/vehicle-positions/v2/hsl",
         15, 12, hsl_kind, hsl_line, mqtt=True, step=5),
    City("toronto", "TORONTO", "America/Toronto", 43.72, -79.39, "https://bustime.ttc.ca/gtfsrt/vehicles", 20, 95, ttc_kind),
    City("tokyo", "TOKYO", "Asia/Tokyo", 35.69, 139.76, "https://api-public.odpt.org/api/v4/gtfs/realtime/ToeiBus", 30, 150),
    City("brisbane", "BRISBANE", "Australia/Brisbane", -27.47, 153.03,
         "https://gtfsrt.api.translink.com.au/api/realtime/SEQ/VehiclePositions", 30, 90, seq_kind, lambda r: r.split("-")[0]),
    City("boston", "BOSTON", "America/New_York", 42.35, -71.08, "https://cdn.mbta.com/realtime/VehiclePositions.pb", 15, 40,
         mbta_kind, lambda r: r.removeprefix("CR-")),
)}

VIEWS = [
    View("HELSINKI", "helsinki", 60.222, 24.925, 27),
    View("HELSINKI CENTRE", "helsinki", 60.185, 24.945, 9.5),
    View("TORONTO", "toronto", 43.715, -79.385, 36),
    View("TOKYO", "tokyo", 35.69, 139.755, 22),
    View("BRISBANE", "brisbane", -27.472, 153.03, 26),
    View("BOSTON", "boston", 42.345, -71.085, 20),
]


def metres(city: City, lat, lon):
    """East and north of the city's middle. Over 40 km the Earth's curve moves nothing by a pixel."""
    return (lon - city.lon) * 111320 * math.cos(math.radians(city.lat)), (lat - city.lat) * 110950


def window(v: View) -> tuple[float, float, float]:
    """A view's middle in its city's metres, and pixels a metre."""
    x, y = metres(CITIES[v.city], v.lat, v.lon)
    return x, y, 480 / (v.km * 1000)


# ---- GTFS-realtime -----------------------------------------------------------------------------------------
def fields(b: bytes):
    """(field number, value) pairs of a protobuf message; nested messages and strings stay bytes."""
    i, n = 0, len(b)

    def varint():
        nonlocal i
        v = s = 0
        while True:
            c = b[i]
            i += 1
            v |= (c & 127) << s
            s += 7
            if c < 128:
                return v
            if s > 63:
                raise ValueError("bad varint")
    while i < n:
        k = varint()
        t = k & 7
        if t == 0:
            v = varint()
        elif t in (1, 2, 5):
            size = 8 if t == 1 else 4 if t == 5 else varint()
            v = b[i:i + size]
            i += size
            if i > n:
                raise ValueError("cut short")
        else:
            raise ValueError(f"wire type {t}")
        yield k >> 3, v


@dataclass
class Fix:
    vehicle: str
    route: str
    t: float
    lat: float
    lon: float
    bearing: float | None = None


def _float(v) -> float:
    return struct.unpack("<f", v)[0]


def positions(b: bytes) -> tuple[float, list[Fix]]:
    """When a GTFS-realtime feed was made, and the vehicles in it that say where they are."""
    try:
        return _positions(b)
    except (IndexError, struct.error, TypeError, AttributeError) as exc:
        raise ValueError(f"not a GTFS-realtime feed ({type(exc).__name__})") from exc


def _positions(b: bytes) -> tuple[float, list[Fix]]:
    head, out = 0, []
    for k, v in fields(b):
        if k == 1:
            head = next((x for a, x in fields(v) if a == 3), 0)
        if k != 2:
            continue
        ent = dict(fields(v))
        if 4 not in ent:
            continue
        car = dict(fields(ent[4]))
        if 2 not in car:
            continue
        pos, trip, who = dict(fields(car[2])), dict(fields(car.get(1, b""))), dict(fields(car.get(8, b"")))
        lat, lon = _float(pos.get(1, b"")), _float(pos.get(2, b""))
        if not (-90 < lat < 90 and -180 <= lon <= 180) or (lat == 0 and lon == 0):
            continue
        name = who.get(1) or who.get(2) or ent.get(1, b"")
        out.append(Fix(name.decode("utf-8", "replace"), trip.get(5, b"").decode("utf-8", "replace"),
                       float(car.get(5) or head), lat, lon, _float(pos[3]) if 3 in pos else None))
    return float(head), out


# ---- HSL's MQTT ---------------------------------------------------------------------------------------------
class Mqtt:
    """Just enough of MQTT 3.1.1 to listen: connect, subscribe, read messages, stay alive."""

    def __init__(self, host: str, port: int = 8883, alive: int = 60):
        self.host, self.port, self.alive = host, port, alive
        self.r = self.w = None

    @staticmethod
    def packet(kind: int, body: bytes) -> bytes:
        n, size = len(body), b""
        while True:
            n, d = n >> 7, n & 127
            size += bytes([d | (128 if n else 0)])
            if not n:
                return bytes([kind]) + size + body

    @staticmethod
    def text(s: str) -> bytes:
        b = s.encode()
        return struct.pack(">H", len(b)) + b

    async def open(self, topics: list[str]):
        self.r, self.w = await asyncio.wait_for(
            asyncio.open_connection(self.host, self.port, ssl=ssl.create_default_context()), 20)
        name = f"sensecap-citypulse-{os.getpid()}-{int(time.time()) % 100000}"
        self.w.write(self.packet(0x10, self.text("MQTT") + bytes([4, 2]) + struct.pack(">H", self.alive) + self.text(name)))
        kind, body = await asyncio.wait_for(self.read(), 20)
        if kind >> 4 != 2 or len(body) < 2 or body[1]:
            raise ConnectionError(f"refused ({body[1] if len(body) > 1 else '?'})")
        self.w.write(self.packet(0x82, struct.pack(">H", 1) + b"".join(self.text(t) + b"\0" for t in topics)))
        await self.w.drain()

    async def read(self) -> tuple[int, bytes]:
        kind = (await self.r.readexactly(1))[0]
        n = s = 0
        while True:
            c = (await self.r.readexactly(1))[0]
            n |= (c & 127) << s
            s += 7
            if c < 128:
                break
            if s > 21:
                raise ConnectionError("bad length")
        return kind, await self.r.readexactly(n) if n else b""

    async def messages(self):
        """(topic, payload) until the connection fails."""
        asked = time.monotonic()
        while True:
            kind, body = await asyncio.wait_for(self.read(), self.alive)
            if time.monotonic() - asked > self.alive / 2:
                asked = time.monotonic()
                self.w.write(b"\xc0\0")
                await self.w.drain()
            if kind >> 4 == 3 and len(body) > 2:
                n = struct.unpack(">H", body[:2])[0]
                skip = 2 if kind & 6 else 0        # a packet number, only when the quality of service isn't 0
                yield body[2:2 + n].decode("utf-8", "replace"), body[2 + n + skip:]

    def close(self):
        if self.w:
            self.w.close()


HSL_TOPICS = [f"/hfp/v2/journey/ongoing/vp/+/+/+/+/+/+/+/+/{k}/#" for k in range(4)] + \
             ["/hfp/v2/journey/ongoing/doo/#", "/hfp/v2/journey/ongoing/tlr/#"]
HSL_KINDS = {"bus": BUS, "ubus": BUS, "robot": BUS, "tram": TRAM, "train": TRAIN, "metro": METRO, "ferry": FERRY}


def hsl_message(rec: "Recorder", topic: str, payload: bytes, now: float):
    """One message of HSL's feed into the recorder."""
    part = topic.split("/")
    try:
        event, mode, vehicle = part[5], part[6], f"{int(part[7])}/{int(part[8])}"
        v = next(iter(json.loads(payload).values()))
        lat, lon, t = float(v["lat"]), float(v["long"]), float(v["tsi"])
    except (ValueError, KeyError, IndexError, TypeError, StopIteration, AttributeError):
        return                                  # some vehicles send no position for a while
    if t > now + 30 or t < now - 600:
        return
    if event == "vp":
        late = v.get("dl")
        rec.add(vehicle, HSL_KINDS.get(mode, BUS), t, lat, lon, str(v.get("desi") or ""), part[11] if len(part) > 11 else "",
                v.get("hdg"), -late if isinstance(late, (int, float)) else None)
    else:
        rec.flash(t, lat, lon, DOORS if event == "doo" else GREEN)


# ---- paths -------------------------------------------------------------------------------------------------
class Track:
    """One vehicle's recent path: points (time, metres east, metres north), None between stretches that don't join."""
    __slots__ = ("kind", "line", "dest", "late", "pts", "seen", "bearing", "sent")

    def __init__(self, kind: int):
        self.kind, self.line, self.dest, self.late = kind, "", "", None
        self.pts: list[tuple[float, float, float] | None] = []
        self.seen = 0.0                          # last heard of, which may be after its last point
        self.bearing: float | None = None
        self.sent: tuple | None = None           # where the live picture has it: (view, until, x, y)


def bend(a, b, ba: float | None, bb: float | None, gap: float) -> list[tuple[float, float, float]]:
    """Points between two positions far apart, along a curve that leaves and arrives in the vehicle's own directions, so
    that corners aren't cut. Nothing when a direction is missing or doesn't fit."""
    dx, dy = b[1] - a[1], b[2] - a[2]
    d = math.hypot(dx, dy)
    if ba is None or bb is None or d < 60 or d > 900 or gap < 4:
        return []
    ax, ay, bx, by = (math.sin(math.radians(ba)), math.cos(math.radians(ba)), math.sin(math.radians(bb)), math.cos(math.radians(bb)))
    if ax * dx + ay * dy < 0.1 * d or bx * dx + by * dy < 0.1 * d:
        return []
    out, n = [], min(12, int(d / 40))
    for k in range(1, n):
        u = k / n
        h1, h2, h3, h4 = 2 * u**3 - 3 * u**2 + 1, u**3 - 2 * u**2 + u, 3 * u**2 - 2 * u**3, u**3 - u**2
        out.append((a[0] + gap * u, a[1] * h1 + b[1] * h3 + d * (ax * h2 + bx * h4), a[2] * h1 + b[2] * h3 + d * (ay * h2 + by * h4)))
    return out


class Recorder:
    """Joins one city's positions into paths."""

    def __init__(self, city: City):
        self.city = city
        self.tracks: dict[str, Track] = {}
        self.events: deque = deque(maxlen=4000)  # (time, x, y, which)
        self.reach = max((v.km for v in VIEWS if v.city == city.key), default=30) * 700   # a little past the widest view
        self.heard = 0.0                         # when anything last arrived, by this PC's clock
        self.spans: list[list[float]] = []       # stretches without a long silence: start, end
        self.closed = 0                          # finished chunks reach up to here
        self.saved = 0                           # and the unfinished one on disk up to here

    def hear(self, now: float):
        """Something arrived. After a long silence, as when the PC slept, a new stretch begins: the time between is left
        out of the replay instead of showing a city without traffic."""
        if not self.spans or now - self.heard > 240:
            self.spans.append([now - min(60, self.city.lag / 2), now])      # the first answer holds positions of very different ages
        self.heard = self.spans[-1][1] = now

    def add(self, vehicle: str, kind: int, t: float, lat: float, lon: float, line: str = "", dest: str = "",
            bearing: float | None = None, late: float | None = None):
        x, y = metres(self.city, lat, lon)
        if max(abs(x), abs(y)) > self.reach:
            return
        k = self.tracks.get(vehicle)
        if k is None or k.kind != kind:
            k = self.tracks[vehicle] = Track(kind)
        if line:
            k.line = line
        if dest:
            k.dest = dest
        k.late = late
        last = k.pts[-1] if k.pts else None
        if last is None:
            k.pts.append((t, x, y))
        else:
            gap = t - last[0]
            if gap <= 0:
                return
            d = math.hypot(x - last[1], y - last[2])
            if d < 12:                           # standing, or GPS noise
                k.seen = t
                return
            still = k.seen                       # heard standing there until then
            if d < 250 and t - still > 40:       # a feed that only reports movement says nothing at a long stop
                still = t - max(5.0, d / 8)
            if d / max(1.0, t - max(still, last[0])) > FAST:
                if t - k.seen < 120 and gap < 120:
                    return                       # one wild position; if the vehicle is really there the next one fits
                k.pts.append(None)
            elif gap > 240 and not (d < 400 and gap < 1800):
                k.pts.append(None)
            else:
                if still > last[0] + 1:
                    k.pts.append((still, last[1], last[2]))
                    last = k.pts[-1]
                k.pts += bend(last, (t, x, y), k.bearing, bearing, t - last[0])
            k.pts.append((t, x, y))
        k.seen, k.bearing = t, bearing

    def flash(self, t: float, lat: float, lon: float, which: int):
        self.events.append((t, *metres(self.city, lat, lon), which))

    def forget(self, before: float):
        """Drops what is older, keeping two points before: paths can still be cut there, and it shows that they moved."""
        for name, k in list(self.tracks.items()):
            i = next((i for i, p in enumerate(k.pts) if p and p[0] >= before), len(k.pts))
            if i >= len(k.pts) and k.seen < before - 600:
                del self.tracks[name]
            elif i > 2:
                del k.pts[:i - 2]

    def cut(self, a: float, b: float, rough: tuple[float, float] = (8.0, 120.0)) -> "Chunk":
        """Everything that moves between two moments, each path thinned to the points that matter: `rough` is how far
        in metres the thinned path may run beside the real one and how far a vehicle may be ahead or behind on it."""
        out, main = [], []
        for name, k in list(self.tracks.items()):        # copies: positions keep arriving while this runs in a thread
            part: list = []
            runs = []
            for p in k.pts + [None]:
                if p is None:
                    if part:
                        runs.append(part)
                    part = []
                else:
                    part.append(p)
            for j, r in enumerate(runs):
                if len(r) < 2:                   # hasn't moved yet: most of these are parked in a depot
                    continue
                end = stop = r[-1][0]
                if j == len(runs) - 1:           # standing still now, or silent: it waits a little, then disappears
                    end = stop + 60 if k.seen - stop > PARKED else max(k.seen, stop) + 100
                end = min(end, b)
                if r[0][0] >= b or end <= a:
                    continue
                p = np.array(r if r[-1][0] >= end else r + [(end, r[-1][1], r[-1][2])])
                t0, t1 = max(a, p[0, 0]), min(b, p[-1, 0])
                if t1 <= t0:
                    continue
                mid = p[(p[:, 0] > t0) & (p[:, 0] < t1)]
                ends = [[t, np.interp(t, p[:, 0], p[:, 1]), np.interp(t, p[:, 0], p[:, 2])] for t in (t0, t1)]
                q = np.concatenate([ends[:1], mid, ends[1:]])
                for s in moving(q):
                    s = s[thin(s, *rough)]
                    out.append((name, k.kind, k.line, k.dest, s))
                    if b - a >= 300:
                        main.append(thin(s, *WIDE))
        return Chunk.make(a, b, out, main)


def moving(q: np.ndarray) -> list[np.ndarray]:
    """Splits a path at stops longer than PARKED, leaving a minute of standing at each end."""
    hold = np.flatnonzero((np.diff(q[:, 0]) > PARKED) & (np.hypot(np.diff(q[:, 1]), np.diff(q[:, 2])) < 15))
    out, rest = [], q
    for i in hold[::-1]:
        a, b = rest[:i + 1], rest[i + 1:]
        head, tail = a[-1].copy(), b[0].copy()
        head[0] += 60
        tail[0] -= 60
        if len(b) > 1:
            out.append(np.concatenate([[tail], b]))
        rest = np.concatenate([a, [head]]) if len(a) > 1 else a
    if len(rest) > 1:
        out.append(rest)
    return out


def thin(p: np.ndarray, off: float, lag: float) -> np.ndarray:
    """Which points of a path matter (Douglas-Peucker with a second, looser limit along the path)."""
    n = len(p)
    keep = np.zeros(n, bool)
    keep[[0, -1]] = True
    todo = [(0, n - 1)]
    while todo:
        i, j = todo.pop()
        if j - i < 2:
            continue
        m = p[i + 1:j]
        d = p[j, 1:] - p[i, 1:]
        r = m[:, 1:] - p[i, 1:]
        size = float(d @ d)
        u = np.clip(r @ d / size, 0, 1) if size > 1 else np.zeros(len(m))
        side = np.hypot(*(r - u[:, None] * d).T)
        w = (m[:, 0] - p[i, 0]) / max(1e-3, p[j, 0] - p[i, 0])
        along = np.hypot(*(r - w[:, None] * d).T)
        bad = np.maximum(side / off, along / lag)
        k = int(bad.argmax())
        if bad[k] > 1:
            k += i + 1
            keep[k] = True
            todo += [(i, k), (k, j)]
    return keep


@dataclass
class Chunk:
    """The paths of one stretch of time."""
    t0: int
    dur: int
    n: np.ndarray                                # points of each path
    kind: np.ndarray
    who: list[list[str]]                         # vehicle, line, destination
    t: np.ndarray                                # tenths of a second from t0
    x: np.ndarray                                # 2 m steps from the middle of the city
    y: np.ndarray
    main: np.ndarray | None = None               # the points that matter even on a wide view

    @property
    def end(self) -> int:
        return self.t0 + self.dur

    @staticmethod
    def make(a: float, b: float, paths: list, main: list | None = None) -> "Chunk":
        pts = np.concatenate([p[4] for p in paths]) if paths else np.zeros((0, 3))
        return Chunk(int(a), int(round(b - a)), np.array([len(p[4]) for p in paths], "u2"), np.array([p[1] for p in paths], "u1"),
                     [[p[0], p[2], p[3]] for p in paths], np.clip(np.round((pts[:, 0] - a) * 10), 0, 65535).astype("u2"),
                     np.clip(np.round(pts[:, 1] / 2), -32000, 32000).astype("i2"),
                     np.clip(np.round(pts[:, 2] / 2), -32000, 32000).astype("i2"), np.concatenate(main) if main else None)

    def arrays(self, tag: str = "") -> dict:
        """For a file. Differences pack into half the room of the places themselves."""
        who = np.frombuffer(json.dumps(self.who, ensure_ascii=False, separators=(",", ":")).encode(), "u1")
        return {tag + "span": np.array([self.t0, self.dur]), tag + "n": self.n, tag + "kind": self.kind, tag + "who": who,
                **{tag + k: np.diff(v, prepend=v.dtype.type(0)) for k, v in (("t", self.t), ("x", self.x), ("y", self.y))},
                tag + "main": np.ones(len(self.t), bool) if self.main is None else self.main}

    @staticmethod
    def read(z, tag: str = "") -> "Chunk":
        t0, dur = (int(v) for v in z[tag + "span"])
        c = Chunk(t0, dur, z[tag + "n"], z[tag + "kind"], json.loads(z[tag + "who"].tobytes()),
                  *(np.cumsum(z[tag + k], dtype=z[tag + k].dtype) for k in "txy"), z[tag + "main"])
        if not (len(c.n) == len(c.kind) == len(c.who) and len(c.t) == len(c.x) == len(c.y) == len(c.main) == int(c.n.sum()) and dur > 0):
            raise ValueError("sizes don't match")
        return c


class History:
    """One city's finished chunks on disk and in memory, oldest first."""

    def __init__(self, city: City, folder: Path = HISTORY, seed: Path | None = None):
        self.dir = folder / city.key
        self.chunks: dict[int, Chunk] = {}
        for p in sorted(self.dir.glob("*.npz")):
            try:
                with np.load(p) as z:
                    c = Chunk.read(z)
                self.chunks[c.t0] = c
            except (OSError, ValueError, KeyError, EOFError, zipfile.BadZipFile):
                log.warning("unreadable chunk %s", p.name)
        self.seed: list[Chunk] = []
        seed = seed or DATA / f"citypulse_{city.key}.npz"
        if seed.exists():
            try:
                with np.load(seed) as z:
                    self.seed = [Chunk.read(z, f"{i}_") for i in range(int(z["count"]))]
            except (OSError, ValueError, KeyError, zipfile.BadZipFile):
                log.warning("unreadable %s", seed.name)
        self.prune()

    def prune(self, now: float | None = None):
        left, old = KEEP, (now or time.time()) - KEEP_DAYS * 86400
        for t in sorted(self.chunks, reverse=True):
            left -= self.chunks[t].dur
            if left < 0 or t < old:
                del self.chunks[t]
                (self.dir / f"{t}.npz").unlink(missing_ok=True)

    @property
    def end(self) -> int:
        return max((c.end for c in self.chunks.values()), default=0)

    def write(self, c: Chunk):
        self.dir.mkdir(parents=True, exist_ok=True)
        part = self.dir / f"{c.t0}.part"
        with open(part, "wb") as f:
            np.savez_compressed(f, **c.arrays())
        part.replace(self.dir / f"{c.t0}.npz")

    def add(self, c: Chunk):
        self.write(c)
        self.chunks[c.t0] = c
        self.prune()

    def save_seed(self, hours: float, path: Path):
        """The newest hours as the recorded stretch that comes with this program: only the points that matter on a wide
        view, which halves the file and puts nothing more than a pixel off on a close one."""
        out, left = [], hours * 3600
        for t in sorted(self.chunks, reverse=True):
            if left <= 0:
                break
            out.insert(0, self.chunks[t])
            left -= self.chunks[t].dur
        arrays = {"count": np.array(len(out))}
        for i, c in enumerate(out):
            if c.main is not None:
                own = np.repeat(np.arange(len(c.n)), c.n)[c.main]
                c = Chunk(c.t0, c.dur, np.bincount(own, minlength=len(c.n)).astype("u2"), c.kind, c.who, c.t[c.main], c.x[c.main],
                          c.y[c.main])
            arrays |= c.arrays(f"{i}_")
        np.savez_compressed(path, **arrays)

    def last(self, hours: float) -> list[Chunk]:
        """The newest `hours` of recorded time, oldest first; the recorded stretch that comes with this program while
        there isn't much."""
        have = [self.chunks[t] for t in sorted(self.chunks)]
        if sum(c.dur for c in have) < 7200 and self.seed:
            first = have[0].t0 if have else math.inf
            have = [c for c in self.seed if c.end <= first] + have
        out, left = [], hours * 3600
        for c in reversed(have):
            if left <= 0:
                break
            out.insert(0, c)
            left -= c.dur
        return out


# ---- what goes to the screen -----------------------------------------------------------------------------------
EDGE = 24                     # pixels beyond the screen that are still sent


@dataclass
class Piece:
    """A chunk as one view draws it."""
    t0: int
    dur: int
    unit: int                 # milliseconds in a time step
    data: bytes               # paths, then flashes
    paths: int
    flashes: int
    count: int                # vehicles in the picture halfway through
    live: bool
    who: list[list]           # for each path: kind, vehicle, line, destination
    metres: float = 1.0       # in a pixel

    @property
    def key(self) -> tuple[int, int]:
        return self.t0, self.dur

    @property
    def end(self) -> int:
        return self.t0 + self.dur


def encode(c: Chunk, v: View, unit: int = 4000, live: bool = False, events=()) -> Piece:
    """Paths as 8 bytes of start (x, y in eighths of a pixel, time in steps, kind, number of steps) and 3 bytes a step
    (time, x, y). Places are rounded before they are subtracted, so errors don't add up."""
    cx, cy, s = window(v)
    owner = np.repeat(np.arange(len(c.n)), c.n)
    use = c.main if c.main is not None and v.km >= WIDE_KM else slice(None)
    owner = owner[use]
    X = np.round(((c.x[use].astype(float) * 2 - cx) * s + 240) * 8).astype(int)
    Y = np.round((240 - (c.y[use].astype(float) * 2 - cy) * s) * 8).astype(int)
    T = np.round(c.t[use] * (100 / unit)).astype(int)
    i = np.flatnonzero(owner[:-1] == owner[1:]) if len(owner) else np.zeros(0, int)
    lo, hi = -EDGE * 8, (480 + EDGE) * 8
    out = ((X[i] < lo) & (X[i + 1] < lo)) | ((X[i] > hi) & (X[i + 1] > hi)) | ((Y[i] < lo) & (Y[i + 1] < lo)) | ((Y[i] > hi) & (Y[i + 1] > hi))
    i = i[~out]
    who, data, runs = [], b"", 0
    if len(i):
        dx, dy, dt = X[i + 1] - X[i], Y[i + 1] - Y[i], T[i + 1] - T[i]
        m = np.maximum.reduce([-(-abs(dx) // 127), -(-abs(dy) // 127), -(-dt // 255), np.ones(len(i), int)])
        r = np.repeat(np.arange(len(i)), m)                       # the edge each step belongs to
        k = np.arange(len(r)) - np.repeat(np.cumsum(m) - m, m)     # and its number within the edge
        w0, w1 = k / m[r], (k + 1) / m[r]
        step = np.stack([np.round(d[r] * w1).astype(int) - np.round(d[r] * w0).astype(int) for d in (dt, dx, dy)], 1)
        fresh = np.r_[True, (np.diff(i) != 1) | (owner[i[1:]] != owner[i[:-1]])]   # edges that start a path
        first = np.zeros(len(r), bool)
        first[(np.cumsum(m) - m)[fresh]] = True
        start = np.maximum.accumulate(np.where(first, np.arange(len(r)), 0))
        first |= (np.arange(len(r)) - start) % 255 == 0
        at = np.flatnonzero(first)
        size = np.diff(np.r_[at, len(r)])
        e = i[r[at]]
        head = np.zeros(len(at), np.dtype([("x", "<i2"), ("y", "<i2"), ("t", "<u2"), ("kind", "u1"), ("n", "u1")]))
        head["x"] = X[e] + np.round(dx[r[at]] * w0[at])
        head["y"] = Y[e] + np.round(dy[r[at]] * w0[at])
        head["t"] = T[e] + np.round(dt[r[at]] * w0[at])
        head["kind"], head["n"] = c.kind[owner[e]], size
        offs = np.arange(len(at)) * 8 + at * 3
        buf = np.zeros(len(at) * 8 + len(r) * 3, "u1")
        buf[(offs[:, None] + np.arange(8)).ravel()] = head.view("u1")
        sp = np.repeat(offs + 8, size) + (np.arange(len(r)) - np.repeat(at, size)) * 3
        buf[sp], buf[sp + 1], buf[sp + 2] = step[:, 0], step[:, 1] & 255, step[:, 2] & 255
        data, runs = buf.tobytes(), len(at)
        who = [[int(c.kind[o]), *c.who[o]] for o in owner[e]]
        half = c.dur * 500 // unit
        begin, finish = T[i], T[i + 1]
        now_ = (begin <= half) & (finish > half)
        w = (half - begin) / np.maximum(1, finish - begin)
        px, py = X[i] + dx * w, Y[i] + dy * w
        count = int((now_ & (px >= 0) & (py >= 0) & (px < 3840) & (py < 3840)).sum())
    else:
        count = 0
    sparks = []
    for t, x, y, which in events:
        px, py = ((x - cx) * s + 240) * 8, (240 - (y - cy) * s) * 8
        if 0 <= px < 3840 and 0 <= py < 3840 and c.t0 <= t < c.end:
            sparks.append(struct.pack("<HhhB", int((t - c.t0) * 1000 / unit), int(px), int(py), which))
    return Piece(c.t0, c.dur, unit, data + b"".join(sparks), runs, len(sparks), count, live, who, 1 / s)


def piece_messages(view: int, p: Piece) -> list[str]:
    head = f"C\t{view}\t{p.t0}\t{p.dur}\t{p.unit}\t{int(p.live)}\t{p.count}\t{p.paths}\t{p.flashes}\t{len(p.data)}"
    return [f"{head}\t{i}\t{pack6(p.data[i:i + PART])}" for i in range(0, max(1, len(p.data)), PART)]


def live_piece(rec: Recorder, v: View, vi: int, a: int, b: int) -> Piece:
    """The newest seconds. Each vehicle goes on from where the last piece left it, even if later news has corrected that,
    so nothing jumps."""
    c = rec.cut(a, b, (4.0, 8.0))
    cx, cy, s = window(v)
    at = 0
    seen = set()
    for n, who in zip(c.n, c.who):
        k = rec.tracks.get(who[0])
        if k and who[0] not in seen:
            if k.sent and k.sent[0] == vi and k.sent[1] == a and c.t[at] == 0:
                c.x[at], c.y[at] = k.sent[2], k.sent[3]
            e = at + int(n) - 1
            k.sent = (vi, b, c.x[e], c.y[e]) if c.t[e] >= (b - a) * 10 - 1 else None
            seen.add(who[0])
        at += int(n)
    ev = [e for e in list(rec.events) if a <= e[0] < b]
    return encode(c, v, 50, True, ev)


# ---- the screen's side of the conversation --------------------------------------------------------------------
@dataclass
class Report:
    """What the screen says about itself: 'v0 l3 m4700 b9f n97 k1798796700:900:12:431'."""
    view: int = 0
    loop: int = 3
    room: int = 0             # KB free for chunks
    boot: str = ""
    held: int = -1
    tap: tuple | None = None  # start and length of the chunk, path in it, seconds into it

    @staticmethod
    def read(text: str) -> "Report | None":
        r = Report()
        try:
            for w in text.split():
                c, v = w[0], w[1:]
                if c == "v":
                    r.view = int(v)
                elif c == "l":
                    r.loop = int(v)
                elif c == "m":
                    r.room = int(v)
                elif c == "b":
                    r.boot = v
                elif c == "n":
                    r.held = int(v)
                elif c == "k":
                    a, b, i, s = v.split(":")
                    r.tap = (int(a), int(b), int(i), int(s))
        except (ValueError, IndexError):
            return None
        return r if 0 <= r.view < len(VIEWS) and 0 <= r.loop < len(LOOPS) else None


KIND_NAMES = ["BUS", "TRAM", "TRAIN", "METRO", "FERRY"]


def card(p: Piece, tap: tuple, rec: Recorder, now: float) -> str | None:
    """The card of a tapped vehicle: line, where to, how fast it is going and, where the city says so, how late it is."""
    if not 0 <= tap[2] < len(p.who):
        return None
    kind, vehicle, line, dest = p.who[tap[2]]
    facts = []
    kmh = speed(p, tap[2], tap[3])
    if kmh is not None:
        facts.append(f"{kmh / 1.609:.0f} MPH" if kmh >= 2 else "STANDING")
    k = rec.tracks.get(vehicle)
    if p.live and k and k.late is not None and now - k.seen < 120:
        m = round(k.late / 60)
        facts.append("ON TIME" if not m else f"{abs(m)} MIN {'LATE' if m > 0 else 'EARLY'}")
    return "\t".join(["T", screen_text(f"{KIND_NAMES[kind]} {line}", 22).upper(), screen_text(dest, 26).upper(), "   ".join(facts)])


def speed(p: Piece, path: int, at: float) -> float | None:
    """km/h over the 24 seconds around a moment, None when the path is too short to tell."""
    o = 0
    for _ in range(path):
        o += 8 + 3 * p.data[o + 7]
    x, y, t, _, n = struct.unpack_from("<hhHBB", p.data, o)
    pts = [(t, x, y)]
    for j in range(n):
        dt, dx, dy = struct.unpack_from("<Bbb", p.data, o + 8 + 3 * j)
        t, x, y = t + dt, x + dx, y + dy
        pts.append((t, x, y))
    a = np.array(pts, float)
    a[:, 0] *= p.unit / 1000
    lo, hi = max(a[0, 0], at - 12), min(a[-1, 0], at + 12)
    if hi - lo < 2:
        return None
    dx, dy = (float(np.interp(hi, a[:, 0], a[:, j]) - np.interp(lo, a[:, 0], a[:, j])) for j in (1, 2))
    return math.hypot(dx, dy) / 8 * p.metres / (hi - lo) * 3.6


class Player:
    """Keeps one screen up to date with the view it shows."""

    def __init__(self, recs: dict[str, Recorder], hists: dict[str, History]):
        self.recs, self.hists = recs, hists
        self.ready: OrderedDict[tuple, Piece] = OrderedDict()      # finished chunks as pixels, by view and start
        self.sent: OrderedDict[tuple, Piece] = OrderedDict()       # what the screen was given lately, for the cards
        self.held: dict[tuple[int, int], Piece] = {}               # chunks the screen has
        self.where: tuple = ()
        self.live_to = 0          # the live picture has been sent up to here
        self.joined = 0           # this is where the last joined-up live chunk ends
        self.begin = 0            # and this where the finished chunks end

    def start(self, rep: Report):
        """Another view, or a screen that has forgotten everything."""
        self.where, self.held, self.live_to, self.joined, self.begin = (rep.view, rep.boot), {}, 0, 0, 0
        for k in list(self.recs[VIEWS[rep.view].city].tracks.values()):
            k.sent = None

    def room(self, rep: Report) -> int:
        return min(MAX_BYTES, rep.room * 1024 - 400_000) if rep.room else MAX_BYTES

    def wanted(self, rep: Report) -> list[Chunk]:
        """Finished chunks for the replay. Without a replay the last twelve hours still draw the map."""
        return self.hists[VIEWS[rep.view].city].last(LOOPS[rep.loop] or 12)

    def piece(self, view: int, c: Chunk) -> Piece:
        key = (view, c.t0)
        if key not in self.ready:
            self.ready[key] = encode(c, VIEWS[view])
            while len(self.ready) > 800:
                self.ready.popitem(last=False)
        self.ready.move_to_end(key)
        return self.ready[key]

    def finished(self, rep: Report) -> tuple[list[Piece], int]:
        """Finished chunks that fit, newest first, and the start of the oldest."""
        out, size = [], 0
        for c in reversed(self.wanted(rep)):
            p = self.piece(rep.view, c)
            size += len(p.data)
            if size > self.room(rep):
                break
            out.append(p)
        return out, out[-1].t0 if out else 0

    def live(self, rep: Report, now: float) -> list[Piece]:
        """Live chunks that are due. The first after a start, one every two minutes and one whenever a quarter of an hour
        is finished cover everything since the last finished chunk: they replace the short ones, which would fill the
        screen's memory. The last kind has to arrive before the finished chunk, which throws out what it overlaps."""
        v = VIEWS[rep.view]
        city, rec, hist = CITIES[v.city], self.recs[v.city], self.hists[v.city]
        if not rec.spans:
            return []
        step = city.step
        upto = int((min(now, rec.heard + 60) - city.lag) // step) * step
        out = []
        if not self.live_to or upto - self.live_to > 60:
            begin = max(hist.end, int(rec.spans[-1][0] // step) * step, upto - 2 * CHUNK)
            if begin >= upto:
                return []
            out.append(encode(rec.cut(begin, upto), v, 4000, True))
            self.live_to = self.joined = upto
            self.begin = hist.end
            return out
        while self.live_to + step <= upto:
            out.append(live_piece(rec, v, rep.view, self.live_to, self.live_to + step))
            self.live_to += step
        begin = max([c.end for c in hist.chunks.values() if c.end <= self.live_to], default=0)
        if self.live_to - self.joined >= 120 or begin != self.begin:
            first = max(begin, min((p.t0 for p in [*self.held.values(), *out] if p.live), default=self.live_to))
            if first < self.live_to:
                out.append(encode(rec.cut(first, self.live_to), v, 4000, True))
            self.joined, self.begin = self.live_to, begin
        return out

    def gave(self, view: int, p: Piece):
        """The screen has this chunk now, and has dropped the live ones inside it; a finished chunk also takes those
        that reach beyond its end."""
        for k, q in list(self.held.items()):
            if q.live and (p.t0 <= q.t0 and q.end <= p.end if p.live else p.t0 - 60 < q.t0 < p.end):
                del self.held[k]
        self.held[p.key] = p
        self.sent[(view, *p.key)] = p
        while len(self.sent) > 400:
            self.sent.popitem(last=False)


def close(rec: Recorder, hist: History, now: float):
    """Turns every quarter of an hour that is over into a finished chunk. Every three minutes the one under way goes to
    disk too, for this program may be stopped at any time."""
    if not rec.spans:
        return
    upto = int(now - rec.city.lag - 30)
    if not rec.closed:
        rec.closed = int(rec.spans[0][0] // CHUNK) * CHUNK
    while rec.closed + CHUNK <= upto:
        for c in stretches(rec, hist, rec.closed + CHUNK):
            hist.add(c)
        rec.closed += CHUNK
    if upto - max(rec.saved, rec.closed) >= 180:
        rec.saved = upto
        for c in stretches(rec, hist, upto):
            hist.write(c)
    rec.forget(rec.closed - 120)


def stretches(rec: Recorder, hist: History, upto: int) -> list[Chunk]:
    """What was recorded since the last finished chunk, in pieces where there was a silence."""
    out, free = [], max(rec.closed, hist.end)
    for a, b in rec.spans:
        a, b = max(int(a), free), min(int(b) + 100, upto)
        if b - a >= 60:
            out.append(rec.cut(a, b))
            free = b
    return out


def status_message(view: int, rec: Recorder, now: float, fetching: bool) -> str:
    """Clock, how far behind the live picture runs, and a word when there is something wrong."""
    v = VIEWS[view]
    city = CITIES[v.city]
    off = int(datetime.fromtimestamp(now, ZoneInfo(city.tz)).utcoffset().total_seconds())
    quiet = now - rec.heard if rec.heard else None
    state = ""
    if quiet is None:
        state = "LOADING" if fetching else "NO ANSWER FROM " + city.zone
    elif quiet > 180:
        state = f"NO DATA FOR {int(quiet // 60)} MIN" if quiet < 7200 else f"NO DATA FOR {int(quiet // 3600)} H"
    return f"I\t{view}\t{now:.1f}\t{city.lag + city.step + 2:.0f}\t{off}\t{state}"


def places_message(recs: dict[str, Recorder], now: float) -> str:
    """Vehicles out and about in every view now, and the local time there, for the list of cities."""
    out = []
    for v in VIEWS:
        rec, city = recs[v.city], CITIES[v.city]
        cx, cy, s = window(v)
        n = -1
        if rec.heard and now - rec.heard < 300:
            n = sum(1 for k in rec.tracks.values() if len(k.pts) > 1 and k.pts[-1] and now - k.pts[-1][0] < PARKED + city.lag
                    and abs(k.pts[-1][1] - cx) * s < 240 and abs(k.pts[-1][2] - cy) * s < 240)
        off = int(datetime.fromtimestamp(now, ZoneInfo(city.tz)).utcoffset().total_seconds())
        out.append(f"{n}:{off}")
    return "N\t" + ",".join(out)


# ---- listening ---------------------------------------------------------------------------------------------
def take(rec: Recorder, fixes: list[Fix], now: float) -> int:
    """A GTFS-realtime answer into the recorder; the number of positions that were new enough to use."""
    city, n = rec.city, 0
    for f in fixes:
        if now - 900 < f.t <= now + 30:
            n += 1
            rec.add(f.vehicle, city.kind(f.route, f.vehicle) if city.kind else BUS, f.t, f.lat, f.lon,
                    city.line(f.route) if f.route else "", "", f.bearing)
    return n


async def poll(rec: Recorder, http: httpx.AsyncClient, pause: asyncio.Event | None = None):
    """Asks for a city's positions over and over, more slowly after failures. `pause` is set while MQTT delivers them."""
    city, fails, etag, new = rec.city, 0, "", 0.0
    while True:
        if pause and pause.is_set():
            await asyncio.sleep(2)
            continue
        t = time.time()
        try:
            r = await http.get(city.url, headers={"If-None-Match": etag} if etag else {})
            if r.status_code != 304:
                r.raise_for_status()
                etag = r.headers.get("etag", "")
                made, fixes = positions(r.content)
                # late at night there may be no vehicle at all, which is not a fault while the feed itself is new
                if not take(rec, fixes, time.time()) and made < time.time() - 900:
                    raise ValueError("nothing newer than 15 minutes")
                new = time.time()
            if time.time() - new > 900:
                raise ValueError("unchanged for 15 minutes")
            rec.hear(time.time())
            fails = 0
        except (httpx.HTTPError, ValueError) as exc:
            fails += 1
            if fails in (1, 5, 50):
                log.warning("%s: %s %s", city.key, type(exc).__name__, str(exc)[:160])
        await asyncio.sleep(max(2.0, city.every * min(20, 2 ** fails if fails else 1) - (time.time() - t)))


async def listen(rec: Recorder, wanted: asyncio.Event, live: asyncio.Event):
    """HSL's message stream while `wanted`; `live` is set when it delivers."""
    fails = 0
    while True:
        await wanted.wait()
        feed = Mqtt("mqtt.hsl.fi")
        try:
            await feed.open(HSL_TOPICS)
            log.info("listening to mqtt.hsl.fi")
            async for topic, payload in feed.messages():
                rec.hear(time.time())
                hsl_message(rec, topic, payload, rec.heard)
                fails = 0
                live.set()
                if not wanted.is_set():
                    break
        except (OSError, ConnectionError, asyncio.TimeoutError, asyncio.IncompleteReadError, ssl.SSLError) as exc:
            fails += 1
            log.warning("mqtt.hsl.fi: %s %s", type(exc).__name__, str(exc)[:160])
        finally:
            live.clear()
            feed.close()
        if fails:
            await asyncio.sleep(min(300, 5 * 2 ** fails))


# ---- the loop ----------------------------------------------------------------------------------------------
async def run(args):
    rep, changed, seen_tap = Report(view=args.view), asyncio.Event(), None
    rep.loop = max((i for i, h in enumerate(LOOPS) if h <= args.hours), default=3)

    def on_view(text: str):
        nonlocal rep
        r = Report.read(text)
        if r:
            if (r.view, r.loop, r.boot, r.tap) != (rep.view, rep.loop, rep.boot, rep.tap):
                changed.set()
            rep = r

    recs = {k: Recorder(c) for k, c in CITIES.items()}
    hists = await asyncio.to_thread(lambda: {k: History(c, Path(args.history)) for k, c in CITIES.items()})
    play = Player(recs, hists)
    if args.once:
        return dump(play, rep, args)
    wanted, live = asyncio.Event(), asyncio.Event()
    screen = PicScreen(args.host, "citypulse", on_view)
    await screen.start()
    async with httpx.AsyncClient(headers=UA, timeout=25, follow_redirects=True) as http:
        tasks = [] if args.no_fetch else [asyncio.create_task(poll(r, http, live if r.city.mqtt else None)) for r in recs.values()]
        tasks += [asyncio.create_task(listen(recs["helsinki"], wanted, live))] if not args.no_fetch else []
        try:
            await serve(screen, play, lambda: rep, changed, wanted, tasks)
        finally:
            for t in tasks:
                t.cancel()


async def serve(screen: PicScreen, play: Player, report, changed: asyncio.Event, wanted: asyncio.Event, tasks: list):
    connects, seen_tap, told, closed = 0, None, {}, 0.0

    async def send(p: Piece, v: int) -> bool:
        for m in piece_messages(v, p):
            if not await screen.send(m):
                return False
        play.gave(v, p)
        return True

    while True:
        now, rep = time.time(), report()
        v = rep.view
        rec = play.recs[VIEWS[v].city]
        for t in tasks:
            if t.done():
                t.result()                           # a mistake in a reader should be seen, not swallowed
        if now - closed > 5:
            closed = now
            for k, r in play.recs.items():
                await asyncio.to_thread(close, r, play.hists[k], now)
        if screen.service and rep.boot and CITIES[VIEWS[v].city].mqtt:
            wanted.set()
        else:
            wanted.clear()
        if screen.service and rep.boot:
            if screen.connects != connects or play.where != (v, rep.boot):      # say everything again
                connects, told = screen.connects, {}
                play.start(rep)
            changed.clear()
            if now - told.get("I", 0) > 15:
                told["I"] = now
                await screen.send(status_message(v, rec, now, now - told.setdefault("first", now) < 30))
            if now - told.get("N", 0) > 20:
                told["N"] = now
                await screen.send(places_message(play.recs, now))
            if rep.tap and rep.tap != seen_tap:
                seen_tap = rep.tap
                p = play.sent.get((v, *rep.tap[:2]))
                text = card(p, rep.tap, rec, now) if p else None
                if text:
                    await screen.send(text)
            for p in await asyncio.to_thread(play.live, rep, now):
                await send(p, v)
            todo, oldest = await asyncio.to_thread(play.finished, rep)
            if oldest and told.get("L") != (oldest, rep.loop):
                told["L"] = (oldest, rep.loop)
                await screen.send(f"L\t{v}\t{oldest}")
                play.held = {k: p for k, p in play.held.items() if p.end > oldest}
            missing = [p for p in todo if p.key not in play.held]
            # a few at a time, so the live picture goes on while a day loads
            for p in missing[:3]:
                if changed.is_set():
                    break
                await asyncio.sleep(0.03 if await send(p, v) else 1)
            if missing:
                if len(missing) <= 3:
                    log.info("%s: screen has %d chunks, %d KB; it reports %d and %d KB free", VIEWS[v].name, len(play.held),
                             sum(len(p.data) for p in play.held.values()) // 1024, rep.held, rep.room)
                continue
            if rep.held >= 0 and rep.held < len(play.held) - 3:
                told.setdefault("short", now)
                if now - told["short"] > 90:         # some were lost on the way
                    log.info("screen holds %d of %d chunks; sending again", rep.held, len(play.held))
                    play.held, told["short"] = {}, now
            else:
                told.pop("short", None)
        try:
            await asyncio.wait_for(changed.wait(), 1.0)
        except asyncio.TimeoutError:
            pass


def dump(play: Player, rep: Report, args):
    """--print --once: what would be sent, whole to a file (messages split by a line of ====) and in short here."""
    v, now = rep.view, time.time()
    rec = play.recs[VIEWS[v].city]
    todo, oldest = play.finished(rep)
    if args.ago is not None and todo:
        now = rec.heard = todo[0].end - args.ago + rec.city.lag + rec.city.step + 2
    msgs = [status_message(v, rec, now, True), places_message(play.recs, now), f"L\t{v}\t{oldest}"]
    for p in todo:
        msgs += piece_messages(v, p)
        print(time.strftime("%a %H:%M", time.gmtime(p.t0)), f"{p.dur / 60:5.1f} min {p.paths:5d} paths {len(p.data):7d} bytes {p.count:5d} vehicles")
    if args.dump:
        Path(args.dump).write_text("\n====\n".join(msgs) + "\n", encoding="utf-8", newline="\n")
    print(f"{VIEWS[v].name}: {len(todo)} chunks, {sum(len(p.data) for p in todo) // 1024} KB, largest message {max(map(len, msgs))} characters")


# ---- baking the lettering ------------------------------------------------------------------------------------
CHARS = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:-+/'()%"


def bake():
    """firmware/citypulse_font.h: the names of the views and the lettering."""
    from PIL import Image, ImageDraw, ImageFont
    out = ["// Made by `python -m sensecap.citypulse --bake`; do not edit. The views, in the companion's order, and the Inter",
           "// typeface (SIL Open Font License 1.1) in three sizes: cover 0 to 15, two pixels a byte, the left one low.",
           "#pragma once", "#include <cstdint>", "", "namespace citypulse {", "struct Place {", "  const char *name, *zone;", "};",
           f"static const int NV = {len(VIEWS)};", "static const Place PLACES[NV] = {"]
    out += [f'    {{"{v.name}", "{CITIES[v.city].zone}"}},' for v in VIEWS]
    out += ["};", "struct Glyph {", "  uint16_t at;     // offset of its rows", "  uint8_t w, adv;  // pixels drawn, pixels to the next", "};",
            "struct Font {", "  uint8_t h;", "  const Glyph *glyphs;", "  const uint8_t *bits;", "};", f'static const char FONT_CHARS[] = "{CHARS}";']
    for name, weight, size in (("SMALL", 600, 17), ("MID", 700, 23), ("BIG", 700, 38)):
        ft = ImageFont.truetype(str(FIRMWARE / f".esphome/font/Inter@{weight}@False@v1.ttf"), size)
        top, bottom = ft.getbbox("H")[1] - 1, ft.getbbox("Q,(")[3] + 1
        h, bits, gl = bottom - top, [], []
        wide = max(math.ceil(ft.getlength(c)) for c in "0123456789")
        for c in CHARS:
            adv = wide if c.isdigit() else round(size * 0.32) if c == " " else max(3, round(ft.getlength(c)))      # digits keep their place as they change
            im = Image.new("L", (adv + 2, h))
            ImageDraw.Draw(im).text(((adv - ft.getlength(c)) / 2 if c.isdigit() else 0, -top), c, font=ft, fill=255)
            px = np.round(np.asarray(im, float) / 17).astype(int)
            px = np.pad(px, ((0, 0), (0, px.shape[1] % 2)))
            gl.append(f"{{{len(bits)},{px.shape[1]},{adv}}}")
            bits += (px[:, ::2] | px[:, 1::2] << 4).ravel().tolist()
        out += [f"static const uint8_t {name}_BITS[] = {{"] + [",".join(map(str, bits[i:i + 50])) + "," for i in range(0, len(bits), 50)] + ["};"]
        out += [f"static const Glyph {name}_GLYPHS[] = {{{', '.join(gl)}}};", f"static const Font {name} = {{{h}, {name}_GLYPHS, {name}_BITS}};"]
        print(f"font {name}: {h} high, {len(bits)} bytes")
    (FIRMWARE / "citypulse_font.h").write_text("\n".join(out + ["}  // namespace citypulse", ""]), encoding="utf-8", newline="\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-citypulse.local")
    ap.add_argument("--print", action="store_true", help="with --once: show the messages instead of sending them")
    ap.add_argument("--once", action="store_true")
    ap.add_argument("--view", type=int, default=0)
    ap.add_argument("--hours", type=float, default=24)
    ap.add_argument("--dump")
    ap.add_argument("--ago", type=float, help="with --dump: as if the recording ended so many seconds from now")
    ap.add_argument("--no-fetch", action="store_true")
    ap.add_argument("--history", default=str(HISTORY), help="folder of chunks")
    ap.add_argument("--bake", action="store_true")
    ap.add_argument("--seed", type=float, metavar="HOURS")
    args = ap.parse_args()
    if args.bake:
        return bake()
    if args.seed:
        for k, c in CITIES.items():
            History(c, Path(args.history)).save_seed(args.seed, DATA / f"citypulse_{k}.npz")
        return None
    setup_logging("citypulse", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
