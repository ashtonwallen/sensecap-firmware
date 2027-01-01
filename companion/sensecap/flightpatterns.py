"""Feeds the Flight Patterns firmware (flightpatterns.yaml): every airliner over a region as a moving light whose
trail draws the air routes, live and as a replay of up to the last 24 hours.

Aircraft: OpenSky Network, https://opensky-network.org/api/states/all, without an account (research and
non-commercial use; cite https://opensky-network.org). An address gets 400 credits a day and any area over 400
square degrees costs 4, the same as the whole world, so each request takes the whole world and every region on the
screen is cut from it. Steady pace: one every 20 minutes, 288 credits a day. A start without recent history takes
three closer together so that there is something to join up. The allowance left, which every answer states, slows
this down or stops it well before it runs out, and a restart never asks sooner than the pace allows.

Between two snapshots a plane follows a smooth curve through its two positions, headings and speeds. Take-offs and
landings between snapshots are joined to the likely airport. A plane that flies out of reach of the receivers over the
sea is carried on along its great circle, drawn dim, until it is heard again (then the gap is filled along the great
circle) or for LOST_SEA. After the newest snapshot planes glide on by their own heading and speed.

The geometry is worked out here. The screen gets, for each slice of time between two snapshots, one 12-byte piece of
curve per plane, already in pixels; firmware/flightpatterns.h describes the format and plays it.

Files: logs/flightpatterns_history/<time>.npz (one per snapshot, 25 hours), logs/flightpatterns_quota.json.
Airports: OurAirports (public domain). Coastlines: Natural Earth (public domain). Font: B612 (SIL OFL 1.1).

Run: uv run python -m sensecap.flightpatterns [--host H]
  --print --once [--view N] [--hours H] [--dump FILE]   work out one region and write the messages instead of sending
  --no-fetch    use only the snapshots on disk (--history DIR: somewhere else)
  --bake AIRPORTS.CSV FONT_DIR   rebuild firmware/flightpatterns_map.h, firmware/flightpatterns_font.h and
                                 data/flightpatterns.json (airports.csv from ourairports.com/data, B612 ttf files)
"""
from __future__ import annotations

import argparse
import asyncio
import datetime as dt
import json
import logging
import math
import re
import time
import zlib
from dataclasses import dataclass, field
from pathlib import Path
from zoneinfo import ZoneInfo

import httpx
import numpy as np
from scipy.spatial import cKDTree

from . import FIRMWARE, LOGS
from .common import setup_logging
from .picrelay import PicScreen, pack6, screen_text

log = logging.getLogger("sensecap.flightpatterns")

URL = "https://opensky-network.org/api/states/all"
UA = {"User-Agent": "SenseCAP-flightpatterns/1.0 (+https://github.com/ashtonwallen/sensecap-firmware)"}
HISTORY, QUOTA = LOGS / "flightpatterns_history", LOGS / "flightpatterns_quota.json"
DATA = Path(__file__).parent / "data" / "flightpatterns.json"

COST = 4                      # credits for a world request
EVERY, WARM_EVERY = 1200, 420 # seconds between snapshots: steady, and while there are fewer than WARM_N recent ones
WARM_N, WARM_SPAN = 4, 3900
SLOW_BELOW, STOP_BELOW = 120, 40   # credits left: twice as slow, then stop for an hour at a time
KEEP = 25 * 3600              # history kept and replayed
JOIN = 2700                   # snapshots further apart than this are not joined: the replay cuts
AHEAD = 2700                  # how far planes glide past the newest snapshot
BEFORE = 720                  # a plane's path before it was first heard, from its heading
LOST_SEA, LOST_LAND = 4 * 3600, 1500   # how long a plane out of reach is carried on
R = 6371.0                    # km

MW, MH = 480, 416             # the map on the screen
LOOPS = [0, 1, 6, 24]         # hours replayed, by the screen's setting
SEG = 12                      # bytes a plane takes in a slice
MOST = 16000                  # pieces in a slice, as in the firmware
PART = 8400                   # payload bytes a message (700 planes), 11 KB as text: the screen holds it in internal RAM
MAX_BYTES = 4_200_000         # data for one region at most: about half a minute of Wi-Fi


@dataclass(frozen=True)
class Region:
    name: str
    lat: float
    lon: float
    half: float               # km from the centre to the left and right edge
    zone: str                 # label of the clock
    tz: str
    kind: str = "flat"        # "flat": stereographic, round its centre; "globe": azimuthal equidistant, which keeps
    #                           distances from the centre; "world": Mercator, lon at the left edge plus half a turn
    glow: float = 1.0         # brightness of trails and points: less where many planes share a pixel

    def project(self, p: np.ndarray):
        """Unit vectors to pixels; also the cosine of the angle from the centre."""
        la, lo = math.radians(self.lat), math.radians(self.lon)
        if self.kind == "world":
            x = (np.arctan2(p[..., 1], p[..., 0]) - lo + math.pi) % (2 * math.pi) - math.pi
            y = np.arctanh(np.clip(p[..., 2], -0.999, 0.999)) - math.atanh(math.sin(la))
            s = self.scale()
            return MW / 2 + x * s, MH / 2 - y * s, np.ones(x.shape)
        c = np.array([math.cos(la) * math.cos(lo), math.cos(la) * math.sin(lo), math.sin(la)])
        e = np.array([-math.sin(lo), math.cos(lo), 0.0])
        n = np.cross(c, e)
        z, x, y = p @ c, p @ e, p @ n
        if self.kind == "globe":
            a = np.arccos(np.clip(z, -1, 1))
            k = np.where(a < 1e-6, 1.0, a / np.maximum(np.sin(a), 1e-9))
        else:
            k = 2 / np.maximum(1 + z, 1e-3)
        s = self.scale()
        return MW / 2 + x * k * s, MH / 2 - y * k * s, z

    def scale(self) -> float:
        """Pixels per radian at the centre, so that `half` km lie between the centre and the side edge."""
        a = self.half / R
        return (MW / 2) / (2 * math.tan(a / 2) if self.kind == "flat" else a)

    def unproject(self, px, py):
        """Pixels to unit vectors and whether the point is on the map at all."""
        s = self.scale()
        x, y = (np.asarray(px, float) - MW / 2) / s, (MH / 2 - np.asarray(py, float)) / s
        r = np.hypot(x, y)
        la, lo = math.radians(self.lat), math.radians(self.lon)
        if self.kind == "world":
            sin = np.tanh(y + math.atanh(math.sin(la)))
            cos = np.sqrt(1 - sin * sin)
            return np.stack([cos * np.cos(x + lo), cos * np.sin(x + lo), sin], -1), np.ones(x.shape, bool)
        a = np.minimum(r, math.pi) if self.kind == "globe" else 2 * np.arctan(r / 2)
        f = np.where(r < 1e-9, 1.0, np.sin(a) / np.maximum(r, 1e-9))
        c = np.array([math.cos(la) * math.cos(lo), math.cos(la) * math.sin(lo), math.sin(la)])
        e = np.array([-math.sin(lo), math.cos(lo), 0.0])
        n = np.cross(c, e)
        return np.cos(a)[..., None] * c + (x * f)[..., None] * e + (y * f)[..., None] * n, r < math.pi


REGIONS = [
    Region("EUROPE", 49.5, 9, 2050, "PARIS", "Europe/Paris"),
    Region("NORTH AMERICA", 38.5, -96, 2750, "NEW YORK", "America/New_York"),
    Region("US EAST", 37.5, -79.5, 1150, "NEW YORK", "America/New_York"),
    Region("NORTH ATLANTIC", 51, -36, 3100, "UTC", "UTC"),
    Region("WEST EUROPE", 50.5, 4, 820, "LONDON", "Europe/London"),
    Region("MIDDLE EAST", 31, 45.5, 2200, "DUBAI", "Asia/Dubai"),
    Region("SOUTH ASIA", 21.5, 79, 1750, "DELHI", "Asia/Kolkata"),
    Region("EAST ASIA", 32, 121, 2150, "TOKYO", "Asia/Tokyo"),
    Region("SOUTHEAST ASIA", 7, 110, 2250, "SINGAPORE", "Asia/Singapore"),
    Region("AUSTRALIA", -30, 149, 2750, "SYDNEY", "Australia/Sydney"),
    Region("POLAR MAP", 76, 2, 10600, "UTC", "UTC", "globe", 0.55),
    Region("WORLD", 45, 10, 20015, "UTC", "UTC", "world", 0.4),
]

AIRLINES = {
    "AAL": "AMERICAN", "ABY": "AIR ARABIA", "ACA": "AIR CANADA", "AEE": "AEGEAN", "AFR": "AIR FRANCE", "AIC": "AIR INDIA",
    "AIQ": "THAI AIRASIA", "ANA": "ALL NIPPON", "ANZ": "AIR NEW ZEALAND", "ASA": "ALASKA", "AUA": "AUSTRIAN",
    "AXB": "AIR INDIA EXPRESS", "AXM": "AIRASIA", "BAW": "BRITISH AIRWAYS", "BEL": "BRUSSELS", "BTI": "AIRBALTIC",
    "CAL": "CHINA AIRLINES", "CCA": "AIR CHINA", "CES": "CHINA EASTERN", "CFG": "CONDOR", "CLX": "CARGOLUX",
    "CPA": "CATHAY PACIFIC", "CSN": "CHINA SOUTHERN", "DAL": "DELTA", "DLH": "LUFTHANSA", "EIN": "AER LINGUS",
    "EJA": "NETJETS", "ELY": "EL AL", "ENY": "ENVOY", "ETD": "ETIHAD", "ETH": "ETHIOPIAN", "EVA": "EVA AIR",
    "EWG": "EUROWINGS", "EXS": "JET2", "EZY": "EASYJET", "EJU": "EASYJET EUROPE", "FDB": "FLYDUBAI", "FDX": "FEDEX",
    "FFT": "FRONTIER", "FIN": "FINNAIR", "GIA": "GARUDA", "GTI": "ATLAS AIR", "HVN": "VIETNAM AIRLINES",
    "IBE": "IBERIA", "ICE": "ICELANDAIR", "IGO": "INDIGO", "ITY": "ITA", "JAL": "JAPAN AIRLINES", "JBU": "JETBLUE",
    "JST": "JETSTAR", "KAL": "KOREAN AIR", "KLM": "KLM", "LOT": "LOT", "MAS": "MALAYSIA", "MSR": "EGYPTAIR",
    "NOZ": "NORWEGIAN", "PAL": "PHILIPPINE", "PGT": "PEGASUS", "QFA": "QANTAS", "QTR": "QATAR", "RPA": "REPUBLIC",
    "RYR": "RYANAIR", "SAS": "SAS", "SIA": "SINGAPORE", "SKW": "SKYWEST", "SVA": "SAUDIA", "SWA": "SOUTHWEST",
    "SWR": "SWISS", "TAP": "TAP", "THA": "THAI", "THY": "TURKISH", "TRA": "TRANSAVIA", "TVF": "TRANSAVIA FRANCE",
    "UAE": "EMIRATES", "UAL": "UNITED", "UPS": "UPS", "VIR": "VIRGIN ATLANTIC", "VLG": "VUELING", "VOZ": "VIRGIN AUSTRALIA",
    "WJA": "WESTJET", "WZZ": "WIZZ AIR", "WMT": "WIZZ AIR MALTA"}

FLIGHT = re.compile(r"[A-Z]{3}\d[0-9A-Z]{0,4}$")      # an airline's three letters and a flight number
SMALL = {2, 8, 9, 10, 11, 12, 14, 16, 17, 18, 19, 20}  # light aircraft, helicopters, gliders, drones, vehicles


# ---- snapshots ---------------------------------------------------------------------------------------------
SNAP = np.dtype([("icao", "u4"), ("call", "S8"), ("land", "S20"), ("lat", "f4"), ("lon", "f4"), ("alt", "f4"),
                 ("gs", "f4"), ("trk", "f4"), ("vr", "f4"), ("gnd", "?")])


def parse(doc: dict) -> tuple[int, np.ndarray]:
    """The airliners in one answer: (unix time, SNAP rows), each moved to the time of the snapshot."""
    t = int(doc["time"])
    rows = []
    for s in doc.get("states") or []:
        try:
            call = (s[1] or "").strip().upper()
            if s[5] is None or s[6] is None or not FLIGHT.match(call) or (len(s) > 17 and s[17] in SMALL):
                continue
            age = t - (s[3] if s[3] is not None else s[4])
            gnd = bool(s[8])
            gs, trk = s[9], s[10]
            alt = s[7] if s[7] is not None else s[13]
            if age > 300 or not -90 < s[6] < 90 or not -180 <= s[5] <= 180:
                continue
            if not gnd and (gs is None or trk is None or alt is None or not 30 < gs < 400):
                continue
            lat, lon = float(s[6]), float(s[5])
            if not gnd and age > 0:      # some positions are a minute or more old
                d = gs * age / 111194
                lat += d * math.cos(math.radians(trk))
                lon += d * math.sin(math.radians(trk)) / max(0.05, math.cos(math.radians(lat)))
                lon = (lon + 180) % 360 - 180
            rows.append((int(s[0], 16), call.encode()[:8], (s[2] or "").encode("ascii", "ignore")[:20], lat, lon,
                         max(0.0, alt or 0.0), gs or 0.0, trk or 0.0, s[11] or 0.0, gnd))
        except (TypeError, ValueError, IndexError):
            continue
    a = np.array(rows, SNAP)
    if len(a):
        a = a[np.unique(a["icao"], return_index=True)[1]]
    return t, a


class History:
    """Snapshots on disk and in memory, oldest first."""

    def __init__(self, folder: Path = HISTORY):
        self.dir = folder
        self.snaps: dict[int, np.ndarray] = {}
        for p in sorted(folder.glob("*.npz")):
            try:
                with np.load(p) as z:
                    a = z["a"]
                if a.dtype == SNAP:
                    self.snaps[int(p.stem)] = a
            except (OSError, ValueError, KeyError, EOFError, zlib.error):
                log.warning("unreadable snapshot %s", p.name)
        self.prune()

    def prune(self, now: float | None = None):
        old = (now or time.time()) - KEEP
        for t in [t for t in self.snaps if t < old]:
            del self.snaps[t]
            (self.dir / f"{t}.npz").unlink(missing_ok=True)

    def add(self, t: int, a: np.ndarray):
        self.dir.mkdir(parents=True, exist_ok=True)
        part = self.dir / f"{t}.part"
        with open(part, "wb") as f:
            np.savez_compressed(f, a=a)
        part.replace(self.dir / f"{t}.npz")
        self.snaps[t] = a
        self.snaps = dict(sorted(self.snaps.items()))
        self.prune()

    @property
    def last(self) -> int:
        return max(self.snaps, default=0)


class Source:
    """Asks OpenSky at the pace its allowance permits."""

    def __init__(self, hist: History, state: Path = QUOTA):
        self.hist, self.state = hist, state
        self.left: int | None = None
        self.asked = self.wait_until = 0.0
        self.fails = 0
        try:
            d = json.loads(state.read_text(encoding="utf-8"))
            self.asked, self.wait_until = float(d["asked"]), float(d["wait_until"])
            if time.time() - self.asked < 6 * 3600:
                self.left = d["left"]
        except (OSError, ValueError, KeyError, TypeError):
            pass

    def pace(self, now: float) -> float:
        if self.left is not None and self.left < STOP_BELOW:
            return 3600
        recent = sum(1 for t in self.hist.snaps if t > now - WARM_SPAN)
        if self.left is not None and self.left < SLOW_BELOW:
            return 2 * EVERY
        return WARM_EVERY if recent < WARM_N else EVERY

    def due_at(self, now: float) -> float:
        # after a failure: 2, 4, 8 ... minutes, at most an hour
        retry = min(3600, 120 * 2 ** (self.fails - 1)) if self.fails else 0
        return max(self.wait_until, self.asked + (retry or self.pace(now)))

    def _save(self):
        try:
            self.state.write_text(json.dumps({"asked": self.asked, "wait_until": self.wait_until, "left": self.left}),
                                  encoding="utf-8")
        except OSError as exc:
            log.warning("quota file: %s", exc)

    async def fetch(self, http: httpx.AsyncClient) -> bool:
        self.asked = now = time.time()
        self._save()                       # before asking: a crash must not turn into a burst of requests
        try:
            r = await http.get(URL, params={"extended": 1}, headers=UA, timeout=60)
            head = r.headers.get("X-Rate-Limit-Remaining", "")
            if head.isdigit():
                self.left = int(head)
            if r.status_code == 429:
                wait = r.headers.get("X-Rate-Limit-Retry-After-Seconds", "")
                self.wait_until = now + max(600, int(wait) if wait.isdigit() else 3600)
                self.left = 0
                log.warning("OpenSky allowance used up; next request in %.0f min", (self.wait_until - now) / 60)
                self._save()
                return False
            r.raise_for_status()
            t, a = parse(r.json())
            if not len(a) or t <= self.hist.last:
                raise ValueError("no new aircraft in the answer")
        except (httpx.HTTPError, ValueError, KeyError, TypeError) as exc:
            self.fails = min(self.fails + 1, 6)
            log.warning("OpenSky: %s %s", type(exc).__name__, str(exc)[:160])
            self._save()
            return False
        self.fails = 0
        await asyncio.to_thread(self.hist.add, t, a)
        log.info("OpenSky: %d airliners, %d credits left today", int((~a["gnd"]).sum()), self.left or 0)
        self._save()
        return True


# ---- sphere ------------------------------------------------------------------------------------------------
def unit(lat, lon) -> np.ndarray:
    la, lo = np.radians(np.asarray(lat, float)), np.radians(np.asarray(lon, float))
    return np.stack([np.cos(la) * np.cos(lo), np.cos(la) * np.sin(lo), np.sin(la)], -1)


def heading(lat, lon, trk) -> np.ndarray:
    """Unit vectors along the ground in the direction of travel."""
    la, lo, t = (np.radians(np.asarray(v, float)) for v in (lat, lon, trk))
    north = np.stack([-np.sin(la) * np.cos(lo), -np.sin(la) * np.sin(lo), np.cos(la)], -1)
    east = np.stack([-np.sin(lo), np.cos(lo), np.zeros_like(lo)], -1)
    return north * np.cos(t)[..., None] + east * np.sin(t)[..., None]


def norm(v: np.ndarray) -> np.ndarray:
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-12)


def angle(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    return 2 * np.arcsin(np.clip(np.linalg.norm(a - b, axis=-1) / 2, 0, 1))


def towards(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    """Direction at a of the great circle to b."""
    return norm(b - a * np.sum(a * b, -1, keepdims=True))


class Ground:
    """Airports and the land mask from data/flightpatterns.json."""

    def __init__(self, path: Path = DATA):
        d = json.loads(path.read_text(encoding="utf-8"))
        self.code = [a[0] for a in d["airports"]]
        self.city = [a[1] for a in d["airports"]]
        self.at = unit([a[2] for a in d["airports"]], [a[3] for a in d["airports"]])
        self.tree = cKDTree(self.at)
        self.land = np.array([[int(c, 16) >> (3 - k) & 1 for c in row for k in range(4)] for row in d["land"]], bool)

    def over_land(self, p: np.ndarray) -> np.ndarray:
        """One-degree cells, top row at 90 N. Greenland and Antarctica count as sea: few receivers, and crossings
        go over them."""
        la = np.degrees(np.arcsin(np.clip(p[..., 2], -1, 1)))
        lo = np.degrees(np.arctan2(p[..., 1], p[..., 0]))
        return self.land[np.clip((90 - la).astype(int), 0, 179), np.clip((lo + 180).astype(int), 0, 359)]

    def likely(self, p: np.ndarray, way: np.ndarray, alt: np.ndarray) -> np.ndarray:
        """The airport each plane is heading for (or came from, with `way` reversed), -1 when none fits. A descent
        or climb covers about 19 km for each km of height, and close to the ground the heading says little."""
        out = np.full(len(p), -1)
        if not len(p):
            return out
        km = np.clip(alt / 1000, 0, 12) * 19 + 8
        ahead = norm(p * np.cos(km / R)[:, None] + way * np.sin(km / R)[:, None])
        _, idx = self.tree.query(ahead, k=12)
        _, near = self.tree.query(p, k=4)
        idx = np.concatenate([idx, near], 1)
        q = self.at[idx]
        dist = angle(p[:, None], q) * R
        cos = np.sum(towards(np.broadcast_to(p[:, None], q.shape), q) * way[:, None], -1)
        low = alt[:, None] < 1500
        ok = np.where(low, dist < 45, (dist > 0.35 * km[:, None]) & (dist < 2.2 * km[:, None]) & (cos > 0.3))
        cost = np.where(low, dist / 20, np.abs(dist / km[:, None] - 1) + 1.5 * (1 - cos))
        cost = np.where(ok, cost, np.inf)
        best = cost.argmin(1)
        found = np.isfinite(cost[np.arange(len(p)), best])
        out[found] = idx[np.arange(len(p)), best][found]
        return out


# ---- flights -----------------------------------------------------------------------------------------------
@dataclass
class Legs:
    """Pieces of flight, each a curve on the sphere between two moments. est: 0 heard at both ends or gliding from
    the newest snapshot, 1 carried on or filled in where no receiver reached."""
    ta: np.ndarray
    tb: np.ndarray
    a: np.ndarray
    va: np.ndarray       # radians a second
    b: np.ndarray
    vb: np.ndarray
    ha: np.ndarray       # metres
    hb: np.ndarray
    est: np.ndarray
    fix: np.ndarray      # row of the flight table it comes from

    @staticmethod
    def join(parts: list["Legs"]) -> "Legs":
        return Legs(*(np.concatenate([getattr(p, f) for p in parts]) for f in Legs.__dataclass_fields__))

    def at(self, i: np.ndarray, t: np.ndarray) -> np.ndarray:
        T = np.maximum(self.tb[i] - self.ta[i], 1e-6)
        u = np.clip((t - self.ta[i]) / T, 0, 1)
        u2, u3 = u * u, u * u * u
        w = ((2 * u3 - 3 * u2 + 1), (u3 - 2 * u2 + u) * T, (3 * u2 - 2 * u3), (u3 - u2) * T)
        return norm(self.a[i] * w[0][:, None] + self.va[i] * w[1][:, None] + self.b[i] * w[2][:, None]
                    + self.vb[i] * w[3][:, None])

    def height(self, i: np.ndarray, t: np.ndarray) -> np.ndarray:
        u = np.clip((t - self.ta[i]) / np.maximum(self.tb[i] - self.ta[i], 1e-6), 0, 1)
        return self.ha[i] + (self.hb[i] - self.ha[i]) * u


@dataclass
class Flights:
    times: np.ndarray              # snapshot times
    table: np.ndarray              # SNAP rows of every snapshot, by aircraft and then time
    snap: np.ndarray               # which snapshot each row belongs to
    at: np.ndarray                 # unit vectors
    near: np.ndarray               # airport whose approaches the plane is in, -1 for none
    legs: Legs
    join: float = JOIN             # longest time between two snapshots that still belong together


def thin(times: list[int], every: int) -> list[int]:
    """Every so many snapshots, counted back from the newest."""
    return sorted(sorted(times)[::-1][::every])


def trace(snaps: dict[int, np.ndarray], ground: Ground, every: int = 1) -> Flights:
    """Joins the snapshots (or every second or third) into flights."""
    times = np.array(thin(list(snaps), every), float)
    join_s = JOIN if every == 1 else EVERY * every + 600
    tab = np.concatenate([snaps[int(t)] for t in times])
    sn = np.concatenate([np.full(len(snaps[int(t)]), i) for i, t in enumerate(times)])
    order = np.lexsort((sn, tab["icao"]))
    tab, sn = tab[order], sn[order]
    n, last = len(tab), len(times) - 1
    t = times[sn]
    p = unit(tab["lat"], tab["lon"])
    way = heading(tab["lat"], tab["lon"], tab["trk"])
    w = tab["gs"].astype(float)[:, None] / (R * 1000)     # radians a second
    v = way * w
    alt, gs, gnd, air = tab["alt"].astype(float), tab["gs"].astype(float), tab["gnd"], ~tab["gnd"]
    legs: list[Legs] = []

    def add(ta, tb, a, va, b, vb, ha, hb, est, fix):
        if len(fix):
            legs.append(Legs(np.asarray(ta, float), np.asarray(tb, float), a, va, b, vb, np.asarray(ha, float),
                             np.asarray(hb, float), np.broadcast_to(est, len(fix)).astype(int).copy(), fix))

    k = np.arange(n - 1)
    k = k[tab["icao"][:-1] == tab["icao"][1:]]
    m = k + 1
    gap = t[m] - t[k]
    far = angle(p[k], p[m]) * R * 1000
    speed = far / np.maximum(gap, 1)
    same = tab["call"][k] == tab["call"][m]
    both = air[k] & air[m]
    # one snapshot to the next: the same flight unless it would have to be impossibly fast
    step = both & (sn[m] - sn[k] == 1) & (gap <= join_s) & (speed < 345)
    # missed once or twice, or out of reach for hours and then heard again along a believable line
    short = both & ~step & (gap <= max(4500, 2 * join_s)) & same & (speed > 0.55 * np.minimum(gs[k], gs[m])) & (speed < 330)
    long = both & ~step & ~short & (gap <= 9 * 3600) & same & (speed > 165) & (speed < 325) & \
        (alt[k] > 5500) & (alt[m] > 5500)
    for pick, est in ((step, 0), (short, 0), (long, 1)):
        a, b = k[pick], m[pick]
        reach = np.minimum(1, 1.6 * far[pick] / np.maximum(gs[a] * gap[pick], 1))[:, None]  # no loops while holding
        reach_b = np.minimum(1, 1.6 * far[pick] / np.maximum(gs[b] * gap[pick], 1))[:, None]
        add(t[a], t[b], p[a], v[a] * reach, p[b], v[b] * reach_b, alt[a], alt[b], est, a)
    joined_out, joined_in = np.zeros(n, bool), np.zeros(n, bool)
    used = step | short | long
    joined_out[k[used]] = joined_in[m[used]] = True

    # seen on the ground at the next or the previous snapshot: the airport is known
    for pick, landing in ((air[k] & gnd[m], True), (gnd[k] & air[m], False)):
        pick = pick & (gap <= join_s) & (far < 480e3)
        a, b = k[pick], m[pick]
        f = a if landing else b
        took = np.minimum(gap[pick], far[pick] * 1.25 / np.maximum((gs[f] + 80) / 2, 60))
        end = towards(p[a], p[b]) * 75 / (R * 1000)
        if landing:
            add(t[a], t[a] + took, p[a], v[a], p[b], end, alt[a], np.zeros(len(a)), 0, a)
            joined_out[a] = True
        else:
            add(t[b] - took, t[b], p[a], end, p[b], v[b], np.zeros(len(a)), alt[b], 0, b)
            joined_in[b] = True

    def glide(f, secs, est):
        """On along the great circle for so many seconds."""
        x = (w[f, 0] * secs)[:, None]
        q = p[f] * np.cos(x) + way[f] * np.sin(x)
        return t[f], t[f] + secs, p[f], v[f], q, (way[f] * np.cos(x) - p[f] * np.sin(x)) * w[f], alt[f], alt[f], est, f

    # last heard: coming in to land, or flown out of reach
    f = np.flatnonzero(air & ~joined_out)
    now_ = sn[f] == last
    down = (alt[f] < 4000) & (tab["vr"][f] < 1) | (tab["vr"][f] < -3)
    g = f[down]
    port = ground.likely(p[g], way[g], alt[g])
    ok = port >= 0
    a, q = g[ok], ground.at[port[ok]]
    took = np.clip(angle(p[a], q) * R * 1000 * 1.25 / np.maximum((gs[a] + 80) / 2, 60), 60, AHEAD)
    add(t[a], t[a] + took, p[a], v[a], q, towards(p[a], q) * 75 / (R * 1000), alt[a], np.zeros(len(a)), 0, a)
    a = g[~ok]                                    # no airport fits: follow it down and let it go
    add(*glide(a, np.clip(alt[a] / np.maximum(-tab["vr"][a], 5), 120, 900), 0))
    g = f[~down & now_]
    add(*glide(g, np.full(len(g), float(AHEAD)), 0))
    g = f[~down & ~now_ & (alt[f] > 5000)]
    if len(g):
        end = np.minimum(t[g] + LOST_SEA, times[last] + AHEAD)
        ahead = np.arange(LOST_LAND, LOST_SEA + 1, 600.0)
        x = w[g] * ahead[None]
        path = p[g][:, None] * np.cos(x)[..., None] + way[g][:, None] * np.sin(x)[..., None]
        dry = ground.over_land(path)
        first = np.where(dry.any(1), ahead[dry.argmax(1)], LOST_SEA)
        add(*glide(g, np.minimum(end - t[g], first), 1))

    # first heard: climbing away from an airport, or coming into reach
    f = np.flatnonzero(air & ~joined_in)
    up = (alt[f] < 4000) & (tab["vr"][f] > -1) | (alt[f] < 9000) & (tab["vr"][f] > 3)
    g = f[up]
    port = ground.likely(p[g], -way[g], alt[g])
    a, q = g[port >= 0], ground.at[port[port >= 0]]
    took = np.clip(angle(p[a], q) * R * 1000 * 1.25 / np.maximum((gs[a] + 80) / 2, 60), 60, EVERY)
    add(t[a] - took, t[a], q, towards(q, p[a]) * 75 / (R * 1000), p[a], v[a], np.zeros(len(a)), alt[a], 0, a)
    starts = np.r_[True, np.diff(times) > join_s]
    a = np.concatenate([g[port < 0], f[~up & starts[sn[f]]]])
    if len(a):
        x = (w[a, 0] * BEFORE)[:, None]
        q = p[a] * np.cos(x) - way[a] * np.sin(x)
        add(t[a] - BEFORE, t[a], q, (way[a] * np.cos(x) + p[a] * np.sin(x)) * w[a], p[a], v[a], alt[a], alt[a], 0, a)

    near = np.full(n, -1)
    low = np.flatnonzero(air & (alt < 5000))
    if len(low):
        # by height and heading, so a small field beside a big airport does not collect its traffic; level: the nearest
        d, i = ground.tree.query(p[low])
        vr = tab["vr"][low]
        port = ground.likely(p[low], way[low] * np.where(vr > 1.5, -1, 1)[:, None], alt[low])
        port = np.where((abs(vr) > 1.5) & (port >= 0), port, i)
        near[low] = np.where(angle(p[low], ground.at[port]) * R < 70, port, -1)
    empty = Legs(*(np.zeros((0, 3)) if x in ("a", "va", "b", "vb") else np.zeros(0, int if x in ("est", "fix") else float)
                   for x in Legs.__dataclass_fields__))
    return Flights(times, tab, sn, p, near, Legs.join(legs) if legs else empty, join_s)


# ---- what the screen gets ----------------------------------------------------------------------------------
@dataclass
class Slice:
    """Everything that moves between two moments, for one region."""
    t0: int
    dur: int
    count: int           # planes heard in view at the start
    hub: str
    flags: int           # 1 the time after the newest snapshot, 2 nothing joins this slice to the one before
    shift: int           # tangents are in 2^-(shift-1) pixels
    data: bytes
    leg: np.ndarray      # leg of each piece
    id: int = 0


def spans(times: np.ndarray, join: float = JOIN) -> list[tuple[int, int, int]]:
    """(start, length, flags) of the slices, oldest first: one before each unbroken run, one between every two
    snapshots, and the time ahead of the newest."""
    out = []
    for i, t in enumerate(times):
        if i == 0 or t - times[i - 1] > join:
            out.append((int(t) - BEFORE, BEFORE, 2))
        if i + 1 == len(times):
            out.append((int(t), AHEAD, 1))
        elif times[i + 1] - t <= join:
            out.append((int(t), int(times[i + 1] - t), 0))
    return out


def slices(fl: Flights, region: Region, hours: float, ground: Ground) -> list[Slice]:
    L = fl.legs
    out = []
    since = fl.times[-1] - max(hours, 1.5) * 3600
    for t0, dur, flags in spans(fl.times, fl.join):
        t1 = t0 + dur
        if t1 <= since:
            continue
        i = np.flatnonzero((L.ta < t1 - 1) & (L.tb > t0 + 1))
        ta, tb = np.maximum(L.ta[i], t0), np.minimum(L.tb[i], t1)
        # the part of the slice a plane is there for, in eighths; the curve runs over exactly that part
        f0, f1 = np.round((ta - t0) / dur * 8).astype(int), np.round((t1 - tb) / dur * 8).astype(int)
        keep = f0 + f1 < 8
        i, ta, tb, f0, f1 = i[keep], ta[keep], tb[keep], f0[keep], f1[keep]
        e = (tb - ta) / 64
        q = [region.project(L.at(i, x)) for x in (ta, ta + e, tb - e, tb)]
        (x0, y0, z0), (xa, ya, _), (xb, yb, _), (x1, y1, z1) = q
        m = np.stack([xa - x0, ya - y0, x1 - xb, y1 - yb], 1) * 64
        lim = 272
        seen = (np.minimum(x0, x1) < MW + 12) & (np.maximum(x0, x1) > -12) & (np.minimum(y0, y1) < MH + 12) & \
            (np.maximum(y0, y1) > -12) & (np.minimum(z0, z1) > (-0.2 if region.kind == "flat" else -0.97)) & \
            (np.abs(np.stack([x0, x1, y0, y1]) - 240).max(0) < 240 + lim - 1) & (np.hypot(x1 - x0, y1 - y0) < 250)
        if seen.sum() > MOST:                     # a record day over the whole world: leave out some guesses first
            rank = np.lexsort((fl.table["icao"][L.fix[i]] % 9973, L.est[i], ~seen))
            seen[rank[MOST:]] = False
        i, f0, f1, ta, tb, m = i[seen], f0[seen], f1[seen], ta[seen], tb[seen], m[seen]
        xy = [np.clip(np.round((c[seen] + lim) * 4), 0, 4095).astype("u4") for c in (x0, y0, x1, y1)]
        top = np.percentile(np.abs(m), 99.5) if len(m) else 1
        shift = int(np.clip(math.floor(math.log2(127 / max(top, 0.5))) + 1, 0, 4))
        m8 = np.clip(np.round(m * 2.0 ** (shift - 1)), -127, 127).astype(np.int8).view(np.uint8).astype("u4")
        h = [np.clip(np.round(L.height(i, x) / 800), 0, 15).astype("u4") for x in (ta, tb)]
        # planes in order of their place on the map: neighbours in the trail picture stay close in memory
        words = np.stack([xy[0] | xy[1] << 12 | h[0] << 24 | h[1] << 28,
                          xy[2] | xy[3] << 12 | (f0 | f1 << 3 | L.est[i] << 6).astype("u4") << 24,
                          m8[:, 0] | m8[:, 1] << 8 | m8[:, 2] << 16 | m8[:, 3] << 24], 1).astype("<u4")
        order = np.lexsort((xy[0], xy[1] >> 6)) if len(i) else np.zeros(0, int)
        words, i = words[order], i[order]
        count, hub = tally(fl, region, ground, t0 if not flags & 2 else t1)
        s = Slice(t0, dur, count, hub, flags, shift, words.tobytes(), i)
        s.id = zlib.crc32(f"{t0},{dur},{count},{hub},{flags},{shift}".encode() + s.data) & 0x7FFFFFFF
        out.append(s)
    if out:
        out[0].flags |= 2
    return out


def tally(fl: Flights, region: Region, ground: Ground, t: float) -> tuple[int, str]:
    """Planes heard in the region at the snapshot at time t, and the airport with the most traffic around it."""
    i = np.flatnonzero((fl.times[fl.snap] == t) & ~fl.table["gnd"])
    x, y, z = region.project(fl.at[i])
    i = i[(x >= 0) & (x < MW) & (y >= 0) & (y < MH) & (z > -0.97)]
    near = fl.near[i]
    near = near[near >= 0]
    if not len(near):
        return len(i), ""
    c = np.bincount(near)
    b = int(c.argmax())
    return len(i), f"{ground.city[b]} {ground.code[b]} {c[b]}" if c[b] >= 3 else ""


def counts(fl: Flights) -> list[int]:
    """Planes heard now in each region, for the menu."""
    i = np.flatnonzero((fl.snap == len(fl.times) - 1) & ~fl.table["gnd"])
    out = []
    for r in REGIONS:
        x, y, z = r.project(fl.at[i])
        out.append(int(((x >= 0) & (x < MW) & (y >= 0) & (y < MH) & (z > -0.97)).sum()))
    return out


def slice_messages(v: int, s: Slice) -> list[str]:
    n = len(s.data) // SEG
    parts = max(1, math.ceil(len(s.data) / PART))
    return [f"S\t{v}\t{s.id}\t{s.t0}\t{s.dur}\t{n}\t{s.count}\t{s.flags}\t{s.shift}\t{screen_text(s.hub, 30)}\t{k * PART}\t"
            f"{pack6(s.data[k * PART:(k + 1) * PART])}" for k in range(parts)]


def list_message(v: int, s: list[Slice]) -> str:
    """Names the slices that make up the region now; the screen drops any other."""
    return f"L\t{v}\t" + ",".join(str(x.id) for x in s)


def status_message(v: int, hist: History, src: Source | None, loading: bool, now: float) -> str:
    z = REGIONS[v]
    off = int(dt.datetime.fromtimestamp(now, ZoneInfo(z.tz)).utcoffset().total_seconds())
    word = "LOADING" if loading else ""
    if src and src.fails >= 2:
        word = "NO ANSWER FROM OPENSKY"
    elif src and src.left is not None and src.left < STOP_BELOW:
        word = "OPENSKY ALLOWANCE USED"
    return f"I\t{v}\t{hist.last}\t{off}\t{z.zone}\t{int(now)}\t{word}"


def spoken_country(raw: bytes) -> str:
    return raw.decode("ascii", "ignore").upper()


def card_message(fl: Flights, sl: list[Slice], sid: int, idx: int) -> str | None:
    """Name, height and speed of one plane, and where to find it in every later slice."""
    k = next((j for j, s in enumerate(sl) if s.id == sid), None)
    if k is None or not 0 <= idx < len(sl[k].leg):
        return None
    row = fl.legs.fix[sl[k].leg[idx]]
    f = fl.table[row]
    call = f["call"].decode()
    who = AIRLINES.get(call[:3]) or spoken_country(f["land"])
    feet = int(round(f["alt"] * 3.28084 / 100) * 100)
    facts = f"{feet:,} FT   {round(f['gs'] * 2.23694)} MPH"
    where = []
    for s in sl[k:k + 24]:
        same = np.flatnonzero(fl.table["icao"][fl.legs.fix[s.leg]] == f["icao"]) if len(s.leg) else []
        if not len(same):
            break
        where += [f"{s.id}:{j}" for j in same[:2]]
    return f"T\t{call}\t{screen_text(who, 24)}\t{facts}\t{','.join(where)}"


# ---- the run loop ------------------------------------------------------------------------------------------
@dataclass
class Report:
    """What the screen says about itself on its View text sensor: "v<region> l<loop> m<KB free> b<boot> n<slices held>
    k<slice id>:<plane tapped>"."""
    view: int = 0
    loop: int = 3
    room: int = 0
    boot: str = ""
    held: int = -1
    tap: tuple[int, int] | None = None

    @staticmethod
    def read(text: str) -> "Report | None":
        r = Report()
        try:
            for w_ in text.split():
                c, v = w_[0], w_[1:]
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
                    a, b = v.split(":")
                    r.tap = (int(a), int(b))
        except (ValueError, IndexError):
            return None
        return r if 0 <= r.view < len(REGIONS) and 0 <= r.loop < len(LOOPS) else None


@dataclass
class Player:
    """Keeps one screen up to date."""
    hist: History
    ground: Ground
    src: Source | None = None
    flights: dict[int, Flights] = field(default_factory=dict)   # by how many snapshots are skipped
    every: int = 1
    made: tuple = ()
    sl: list[Slice] = field(default_factory=list)
    held: dict[int, int] = field(default_factory=dict)          # slices the screen has for this region: id, bytes
    where: tuple = ()

    @property
    def fl(self) -> Flights | None:
        return self.flights.get(self.every)

    def room(self, rep: Report) -> int:
        # leave the screen 250 KB for everything else
        return min(MAX_BYTES, rep.room * 1024 - 250_000) if rep.room else MAX_BYTES

    def size(self) -> int:
        return sum(len(s.data) for s in self.sl)

    def crowded(self, rep: Report) -> bool:
        """Whether the screen must drop old slices before the new ones fit."""
        now_ = {s.id for s in self.sl}
        return self.size() + sum(n for i, n in self.held.items() if i not in now_) > self.room(rep) + 150_000

    def refresh(self, rep: Report) -> bool:
        """Works out the region's slices when something changed. True when it did."""
        key = (rep.view, LOOPS[rep.loop], self.hist.last, rep.boot)
        if not self.hist.snaps or key == self.made:
            return False
        t = time.time()
        if self.made[2:3] != (self.hist.last,):
            self.flights = {}
        # the widest views hold so many planes that only every second or third snapshot fits the screen's memory;
        # if that is still too much, the oldest hours go
        for self.every in (1, 2, 3):
            if self.every not in self.flights:
                self.flights[self.every] = trace(self.hist.snaps, self.ground, self.every)
            self.sl = slices(self.fl, REGIONS[rep.view], LOOPS[rep.loop], self.ground)
            if self.size() <= self.room(rep):
                break
        while len(self.sl) > 2 and self.size() > self.room(rep):
            self.sl.pop(0)
        if self.sl:
            self.sl[0].flags |= 2
        self.made = key
        if (rep.view, rep.boot) != self.where:
            self.where, self.held = (rep.view, rep.boot), {}
        log.info("%s: %d slices, %d KB, %.1f s to work out", REGIONS[rep.view].name, len(self.sl),
                 self.size() // 1024, time.time() - t)
        return True

    def missing(self) -> list[Slice]:
        """Slices to send, in the order they are wanted: now, the last hour or so, then the rest from the oldest."""
        todo = [s for s in self.sl if s.id not in self.held]
        recent = [s for s in reversed(todo) if s in self.sl[-6:]]
        return recent + [s for s in todo if s not in recent]


async def run(args):
    rep, changed, seen_tap = Report(view=args.view), asyncio.Event(), None
    loop_no = max((i for i, h in enumerate(LOOPS) if h <= args.hours), default=3)
    rep.loop = loop_no

    def on_view(text: str):
        nonlocal rep
        r = Report.read(text)
        if r:
            if (r.view, r.loop, r.boot, r.tap) != (rep.view, rep.loop, rep.boot, rep.tap):
                changed.set()
            rep = r

    hist, ground = await asyncio.to_thread(History, Path(args.history)), Ground()
    src = Source(hist)
    play = Player(hist, ground, None if args.no_fetch else src)
    if args.once:
        if not args.no_fetch and time.time() >= src.due_at(time.time()):
            async with httpx.AsyncClient() as http:
                await src.fetch(http)
        play.refresh(rep)
        return dump(play, rep, args)
    screen = PicScreen(args.host, "flightpatterns", on_view)
    await screen.start()
    connects, said, fetching, told = 0, {}, None, 0.0
    async with httpx.AsyncClient() as http:
        while True:
            now = time.time()
            if not args.no_fetch and now >= src.due_at(now) and not (fetching and not fetching.done()):
                fetching = asyncio.create_task(src.fetch(http))
                fetching.add_done_callback(lambda _: changed.set())
            if screen.service and rep.boot:
                if screen.connects != connects:          # a new connection: say everything again
                    connects, said, play.held = screen.connects, {}, {}
                changed.clear()
                busy = bool(fetching and not fetching.done())
                v, want = rep.view, rep
                lines = [status_message(v, hist, src, busy and not hist.snaps, now)]
                await asyncio.to_thread(play.refresh, want)
                if play.sl and play.where[:1] == (v,):
                    lines += [list_message(v, play.sl), "N\t" + ",".join(map(str, counts(play.fl)))]
                if rep.tap and rep.tap != seen_tap:
                    seen_tap = rep.tap
                    card = card_message(play.fl, play.sl, *rep.tap) if play.fl else None
                    if card:
                        await screen.send(card)
                # the list goes out after the slices it names, so the screen never drops what it is playing for a gap
                tight = play.crowded(rep)
                for ln in lines:
                    if (ln[0] != "L" or tight) and said.get(ln[0]) != ln and await screen.send(ln):
                        said[ln[0]] = ln
                sent, t = 0, time.time()
                for s in play.missing():
                    if changed.is_set():
                        break
                    if all([await screen.send(m) for m in slice_messages(v, s)]):
                        play.held[s.id] = len(s.data)
                        sent += len(s.data)
                    await asyncio.sleep(0.02)
                else:
                    for ln in lines:
                        if ln[0] == "L" and said.get("L") != ln and await screen.send(ln):
                            said["L"] = ln
                    ids = {s.id for s in play.sl}
                    play.held = {i: n for i, n in play.held.items() if i in ids}
                if sent:
                    log.info("sent %d KB in %.1f s (%s); screen holds %d slices, %d KB free", sent // 1024,
                             time.time() - t, REGIONS[v].name, rep.held, rep.room)
                # the screen says how many slices it holds; if some were lost, send everything again
                whole = not changed.is_set() and not play.missing()
                if whole and rep.held >= 0 and rep.held < len(play.sl) and time.time() - told > 90:
                    if told:
                        log.info("screen holds %d of %d slices; sending again", rep.held, len(play.sl))
                        play.held, said = {}, {}
                    told = time.time()
                elif rep.held >= len(play.sl):
                    told = time.time()
            wait = min(30.0, max(1.0, src.due_at(time.time()) - time.time())) if not args.no_fetch else 30.0
            try:
                await asyncio.wait_for(changed.wait(), timeout=2.0 if rep.boot == "" else wait)
            except asyncio.TimeoutError:
                pass


def dump(play: Player, rep: Report, args):
    """--print --once: what would be sent, whole to a file (messages split by a line of ====) and in short here."""
    v = rep.view
    msgs = [status_message(v, play.hist, play.src, False, time.time())]
    if play.fl:
        msgs.append("N\t" + ",".join(map(str, counts(play.fl))))
    for s in play.missing():
        msgs += slice_messages(v, s)
    msgs.append(list_message(v, play.sl))
    if args.dump:
        Path(args.dump).write_text("\n====\n".join(msgs) + "\n", encoding="utf-8", newline="\n")
    for s in play.sl:
        print(time.strftime("%a %H:%M", time.gmtime(s.t0)), f"{s.dur / 60:5.1f} min {len(s.data) // SEG:5d} pieces"
              f" {s.count:5d} planes  flags {s.flags}  shift {s.shift}  {s.hub}")
    print(f"{REGIONS[v].name}: {len(play.sl)} slices, {play.size() // 1024} KB,"
          f" largest message {max(map(len, msgs))} characters, {len(play.hist.snaps)} snapshots")


# ---- baking the map, airports and font ---------------------------------------------------------------------
def bake(airports_csv: str, fonts: str):
    """Run once by hand. Writes the region table, coastlines, day and night vectors and the font for the firmware,
    and the airports and land mask for this module."""
    import csv

    from PIL import Image, ImageDraw, ImageFont

    from .flowmap import _geo, _rings

    # airports and a one-degree land mask
    rows = []
    with open(airports_csv, encoding="utf-8") as f:
        for a in csv.DictReader(f):
            if a["type"] == "large_airport" and a["scheduled_service"] == "yes" and a["iata_code"]:
                city = re.split(r"[(,/-]| am | an | de | upon ", a["municipality"] or a["name"])[0].strip()
                city = screen_text(city, 40).upper()[:16].strip()
                rows.append([a["iata_code"], city, round(float(a["latitude_deg"]), 3), round(float(a["longitude_deg"]), 3)])
    big = Image.new("1", (1440, 720))
    d = ImageDraw.Draw(big)
    for g in _geo("ne_50m_land"):
        for outer, _ in _rings(g["geometry"]):
            d.polygon([((x + 180) * 4, (90 - y) * 4) for x, y, *_ in outer], fill=1)
    land = np.asarray(big, float).reshape(180, 4, 360, 4).mean((1, 3)) > 0.5
    la, lo = np.mgrid[0:180, 0:360]
    la, lo = 89.5 - la, lo - 179.5
    green = (la > 59) & (lo > -74) & (lo < -11) & ~((la < 67) & (lo > -26)) & ~((la < 75) & (lo < -60))
    land &= ~green & (la > -60)
    hexes = ["".join(f"{int(''.join('1' if v else '0' for v in r[i:i + 4]), 2):x}" for i in range(0, 360, 4)) for r in land]
    DATA.write_text(json.dumps({"about": "OurAirports (public domain) large airports with airline service; land by "
                                "degree from Natural Earth (public domain), without Greenland",
                                "airports": rows, "land": hexes}, separators=(",", ":")), encoding="utf-8")

    # coastlines, drawn four times too large for smooth edges: 0 sea, 1 land, 2-5 coast from faint to full, 6 off the map
    S = 4
    out = ["// Made by `python -m sensecap.flightpatterns --bake`; do not edit. Regions, coastlines (Natural Earth, public",
           "// domain) as runs of (class << 4 | length - 1), 15 meaning 16 + the next byte, and the direction of every 32nd",
           "// pixel from the Earth's centre, for day and night.", "#pragma once", "#include <cstdint>", "",
           "namespace flightpatterns {"]
    table = []
    for k, r in enumerate(REGIONS):
        fill = Image.new("L", (MW * 2, MH * 2))
        line = Image.new("L", (MW * S, MH * S))
        df, dl = ImageDraw.Draw(fill), ImageDraw.Draw(line)
        res = "ne_110m_land" if r.half > 9000 else "ne_50m_land"

        def path(ring, s):
            a = np.array([p_[:2] for p_ in ring], float)
            # long straight edges (Antarctica's box) need points along the way
            steps = np.maximum(1, np.ceil(np.abs(np.diff(a, axis=0)).max(1) / 2).astype(int))
            a = np.concatenate([np.linspace(a[j], a[j + 1], n_, endpoint=False) for j, n_ in enumerate(steps)] + [a[-1:]])
            x, y, z = r.project(unit(a[:, 1], a[:, 0]))
            return np.stack([x, y], 1) * s, z

        far = -0.1 if r.kind == "flat" else -0.9
        for g in _geo(res) if res != "ne_110m_land" else json.loads((LOGS / "ne_110m_land.geojson").read_text())["features"]:
            for outer, _ in _rings(g["geometry"]):
                if r.kind == "world" and max(q[1] for q in outer) < -60:
                    continue                       # Antarctica would take a fifth of the picture
                xy, z = path(outer, 2)
                if z.min() > far:
                    df.polygon([tuple(q) for q in xy], fill=255)
        for g in _geo("ne_50m_lakes"):
            if g["properties"].get("scalerank", 9) <= (1 if r.half > 1500 else 3):
                for outer, _ in _rings(g["geometry"]):
                    xy, z = path(outer, 2)
                    if z.min() > far:
                        df.polygon([tuple(q) for q in xy], fill=0)
        a = np.asarray(fill, float).reshape(MH, 2, MW, 2).mean((1, 3)) / 255
        # the coast is where the land's edge runs; drawing the outline itself would double it along small islands
        for name in ("ne_50m_land", "ne_50m_lakes"):
            for g in _geo(name):
                if name.endswith("lakes") and g["properties"].get("scalerank", 9) > (1 if r.half > 1500 else 3):
                    continue
                for outer, holes in _rings(g["geometry"]):
                    if r.kind == "world" and max(q[1] for q in outer) < -60:
                        continue
                    for ring in [outer, *holes]:
                        xy, z = path(ring, S)
                        if z.max() < far:
                            continue
                        size = np.ptp(xy, axis=0).max() / S
                        if size < 3:
                            continue
                        for j in range(len(xy) - 1):
                            if z[j] > far and z[j + 1] > far and np.hypot(*(xy[j + 1] - xy[j])) < 300:
                                dl.line([tuple(xy[j]), tuple(xy[j + 1])], fill=255, width=4)
        edge = np.asarray(line, float).reshape(MH, S, MW, S).mean((1, 3)) / 255
        cls = np.where(a > 0.5, 1, 0)
        cls = np.where(edge > 0.12, np.clip(2 + (edge * 4).astype(int), 2, 5), cls)
        yy, xx = np.mgrid[0:MH, 0:MW]
        vec, on = r.unproject(xx + 0.5, yy + 0.5)
        if r.kind == "world":
            cls[:, :] = np.where((yy < 84) & (cls == 1), 0, cls)
        flat = cls.ravel()
        cuts = np.flatnonzero(np.diff(flat)) + 1
        runs = []
        for s, e in zip(np.r_[0, cuts], np.r_[cuts, len(flat)]):
            c, left = int(flat[s]), int(e - s)
            while left > 0:
                if left <= 15:
                    runs.append(c << 4 | left - 1)
                    left = 0
                else:
                    q = min(left, 271)
                    runs += [c << 4 | 15, q - 16]
                    left -= q
        ny, nx = np.mgrid[0:MH + 1:32, 0:MW + 1:32]
        sun, _ = r.unproject(nx, ny)
        sun = np.clip(np.round(sun * 127), -127, 127).astype(int).reshape(-1)
        out += [f"static const uint8_t COAST_{k}[] = {{"]
        out += [",".join(map(str, runs[i:i + 40])) + "," for i in range(0, len(runs), 40)] + ["};"]
        out += [f"static const int8_t SUN_{k}[] = {{"]
        out += [",".join(map(str, sun[i:i + 45])) + "," for i in range(0, len(sun), 45)] + ["};"]
        kmpx = r.half / (MW / 2)
        table.append(f'    {{"{r.name}", COAST_{k}, sizeof COAST_{k}, SUN_{k}, {kmpx:.2f}f, {r.glow:.2f}f}},')
        print(f"{r.name}: {len(runs)} bytes of coast, {kmpx:.1f} km a pixel")
    out += ["", f"static const int NR = {len(REGIONS)}, SUN_W = {MW // 32 + 1}, SUN_H = {MH // 32 + 1};",
            "struct RegionDef {", "  const char *name;", "  const uint8_t *coast;", "  uint32_t coast_len;",
            "  const int8_t *sun;", "  float km;    // a pixel at the centre", "  float glow;  // brightness of trails and points", "};",
            "static const RegionDef REGIONS[NR] = {", *table, "};", "", "}  // namespace flightpatterns", ""]
    (FIRMWARE / "flightpatterns_map.h").write_text("\n".join(out), encoding="utf-8", newline="\n")

    # the font: coverage 0-15, two pixels a byte, capitals, digits and a little punctuation
    chars = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:-+/'%()>"
    out = ["// Made by `python -m sensecap.flightpatterns --bake`; do not edit. B612, the font Airbus had drawn for cockpit",
           "// screens, as smooth-edged glyphs in three sizes. Copyright 2012 The B612 Project Authors, SIL Open Font License 1.1",
           "// (https://openfontlicense.org).", "#pragma once", "#include <cstdint>", "", "namespace flightpatterns {",
           "struct Glyph {", "  uint16_t at;    // offset of its rows", "  uint8_t w, adv;  // pixels drawn, pixels to the next",
           "};", "struct Font {", "  uint8_t h;", "  const Glyph *glyphs;", "  const uint8_t *bits;", "};",
           f'static const char FONT_CHARS[] = "{chars}";']
    for name, file, size in (("SMALL", "B612-Regular.ttf", 17), ("MID", "B612-Bold.ttf", 21), ("BIG", "B612-Bold.ttf", 34)):
        ft = ImageFont.truetype(str(Path(fonts) / file), size)
        top, bottom = ft.getbbox("H")[1] - 1, ft.getbbox("Q,(")[3] + 1
        h, bits, gl = bottom - top, [], []
        wide = max(math.ceil(ft.getlength(c)) for c in "0123456789")
        for c in chars:
            adv = wide if c.isdigit() else max(3, round(ft.getlength(c)))
            im = Image.new("L", (adv + 2, h))
            ImageDraw.Draw(im).text(((adv - ft.getlength(c)) / 2 if c.isdigit() else 0, -top), c, font=ft, fill=255)
            px = np.round(np.asarray(im, float) / 17).astype(int)
            px = np.pad(px, ((0, 0), (0, px.shape[1] % 2)))
            gl.append(f"{{{len(bits)},{px.shape[1]},{adv}}}")
            bits += (px[:, ::2] | px[:, 1::2] << 4).ravel().tolist()
        out += [f"static const uint8_t {name}_BITS[] = {{"]
        out += [",".join(map(str, bits[i:i + 50])) + "," for i in range(0, len(bits), 50)] + ["};"]
        out += [f"static const Glyph {name}_GLYPHS[] = {{{', '.join(gl)}}};",
                f"static const Font {name} = {{{h}, {name}_GLYPHS, {name}_BITS}};"]
        print(f"font {name}: {h} high, {len(bits)} bytes")
    out += ["}  // namespace flightpatterns", ""]
    (FIRMWARE / "flightpatterns_font.h").write_text("\n".join(out), encoding="utf-8", newline="\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-flightpatterns.local")
    ap.add_argument("--print", action="store_true", help="with --once: show the messages instead of sending them")
    ap.add_argument("--once", action="store_true")
    ap.add_argument("--view", type=int, default=0)
    ap.add_argument("--hours", type=float, default=24)
    ap.add_argument("--dump")
    ap.add_argument("--no-fetch", action="store_true")
    ap.add_argument("--history", default=str(HISTORY), help="folder of snapshots")
    ap.add_argument("--bake", nargs=2, metavar=("AIRPORTS_CSV", "FONT_DIR"))
    args = ap.parse_args()
    if args.bake:
        return bake(*args.bake)
    setup_logging("flightpatterns", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
