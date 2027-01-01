"""PC side of Solar Corona (firmware/corona.h): loops of the Sun's outer atmosphere from three cameras that hide the Sun
behind a disc, with the fixed glow taken out so streamers and eruptions stand out.

Cameras
  GOES-19 CCOR-1 (NOAA), every 15 minutes. The calibrated files, not the finished pictures: those have half the faint
    corona cut off at black. Whole days come from NOAA's open data store on AWS once they are there (small level 3
    files plus one level 1B file a day to put their background back); the newest hours from services.swpc.noaa.gov.
  SOHO LASCO C3 and C2 (ESA/NASA), about every 12 minutes, from the daily folders on soho.nascom.nasa.gov, as JPEG.
  GOES-19 SUVI 171 A (NOAA): the Sun itself, drawn at its true size on the disc that hides it.

What is done to a picture (the guide says so too)
  1. The fixed glow (dust round the Sun, light scattered in the camera) is found for every pixel under the darkest
     pictures of about a week. GOES: a straight line in time, since the glow turns slowly against the camera as the
     Earth goes round; the picture is divided by it. SOHO's JPEGs had their glow taken out by SOHO: here only the
     corona's usual low is subtracted.
  2. Each picture's overall level is set to the same value, so the loop doesn't flicker. Overexposed pictures (the
     satellite passes near the Earth's shadow) and ones with many missing blocks are left out.
  3. Specks that are in one picture only (cosmic rays) go, stars and planets stay. Grain is smoothed a little, in time
     only where nothing moves.
  4. Turned to solar north up, the Sun in the middle of the screen.
  5. Two more planes: light that was not there in the hours before (eruptions, amber on the screen), and the
     difference from the picture 45 minutes earlier.
  They travel as the brightness and the two colour planes of an ordinary JPEG of about 25 KB.

Lines to the set_corona action, tab separated:
  clock  unix  zone_offset_s
  cam    i  solar_radius_px*10  disc_px  status
  reel   id  cam  days  first_minute  after:tag,after:tag,...     the loop: minutes after the first, tag of the file
  objs                                                             the planets and stars in the loop follow
  obj    cam  name  x0  y0  x1  y1  from  to                       one of them: where at the loop's start and at its
                                                                   end, and the minutes of the loop it can be seen
  jpg    cam  minute  tag  offset  total  then '\n' and the bytes  (3 bytes in 4 characters, each 48 + 6 bits)
  xray   first_minute  minutes_per_value  v,v,v                    0..99: B1 to X10, logarithmic; -1 no data
  ev     minute  kind  text ...                                    F class | E angle width kilometres_a_second
  evend  count
The View text sensor reports "c<cam> d<days> r<reel> b<hex, a bit for each picture of the reel it has> m<room in KB>".

Run: uv run python -m sensecap.corona [--host H]
     --make-art                                    firmware/corona_art.h, the lettering
     --print --once [--cam goes] [--days 1] [--at 2026-12-26T02:00] [--dump FILE]   builds one loop and writes it
"""
from __future__ import annotations

import argparse
import asyncio
import calendar
import datetime as dt
import io
import itertools
import json
import logging
import math
import re
import struct
import time
import zlib
from collections import OrderedDict
from dataclasses import dataclass
from pathlib import Path

import httpx
import numpy as np
from PIL import Image
from scipy import ndimage as nd

from . import FIRMWARE, LOGS
from .common import setup_logging
from .picrelay import UA, Fetcher, PicScreen, pack6

log = logging.getLogger("sensecap.corona")

HOME = LOGS / "corona"
S3 = "https://noaa-nesdis-swfo-ccor-1-pds.s3.amazonaws.com/"
S3_KEY = "SWFO/GOES-19/CCOR-1/ccor1-{level}/{day:%Y/%m/%d}/"
SWPC = "https://services.swpc.noaa.gov/"
LIVE = SWPC + "products/ccor1/fits/"
SUVI = SWPC + "images/animations/suvi/primary/171/"
SOHO = "https://soho.nascom.nasa.gov/data/REPROCESSING/Completed/{day:%Y}/{cam}/{day:%Y%m%d}/"
FLARES = SWPC + "json/goes/primary/xray-flares-7-day.json"
XRAYS = SWPC + "json/goes/primary/xrays-3-day.json"
CACTUS = "https://www.sidc.be/cactus/out/cmecat.txt"

W = H = 480
DAY = 1440                  # everything here counts in minutes since 1970
HIST_DAYS = 6               # days of darkest pictures the glow is found from
HIST_HOURS = (0, 3, 9, 12, 15, 18, 21)     # 6 h is when GOES is near the Earth's shadow
EPOCH = 720                 # the glow is found again twice a day, so the loop keeps one look in between
LEAD = 110                  # minutes before the loop that its first pictures are compared with
VERSION = 12                 # of the picture processing: kept pictures of another version are made again
CHUNK = 23936               # characters of a picture in one message
MAX_FRAMES = 124            # as many as the firmware's table holds
ROOM = 3300                 # KB of pictures the screen can hold, until it says so itself


def minute(d: dt.datetime) -> int:
    return calendar.timegm(d.timetuple()) // 60


def when(m: int) -> dt.datetime:
    return dt.datetime.fromtimestamp(m * 60, dt.timezone.utc)


# ---- cameras ---------------------------------------------------------------------------------------------------------
@dataclass
class Cam:
    id: str
    step: int               # minutes between pictures
    shape: tuple[int, int]  # of the pictures kept here (rows upward, as in FITS)
    scale: float            # screen pixels to one of those
    sun: tuple[float, float]   # the Sun's middle in them, x and y; GOES pictures bring their own
    rs: float               # solar radius on the screen, pixels
    disc: int               # radius of the hiding disc on the screen
    unit: float             # one step of the picture as a part of the glow (1 for GOES, which is divided by it)
    top: float              # light that is white on the screen, as a part of the glow
    gamma: float
    new: float              # new light that is fully amber
    change: float           # 45-minute difference that is fully bright
    arcsec: float           # of one screen pixel


CAMS = [
    Cam("goes", 15, (480, 512), 1.0, (250.4, 242.2), 12.6, 51, 1.0, 0.15, 0.55, 0.09, 0.036, 77.33),
    Cam("c3", 12, (512, 512), 0.945, (252.0, 511 - 265.5), 8.2, 35, 0.0021, 0.27, 0.62, 0.12, 0.055, 118.5),
    Cam("c2", 12, (512, 512), 0.94, (256.3, 511 - 258.9), 38.7, 91, 0.0023, 0.34, 0.68, 0.17, 0.065, 25.3),
]
IDS = [c.id for c in CAMS]


# ---- FITS ------------------------------------------------------------------------------------------------------------
def _cards(b: bytes, i: int) -> tuple[dict, int]:
    kv = {}
    while i < len(b):
        block = b[i:i + 2880].decode("ascii", "replace")
        i += 2880
        for k in range(0, 2880, 80):
            c = block[k:k + 80]
            if c[:8].rstrip() == "END":
                return kv, i
            if c[8:10] == "= ":
                kv[c[:8].strip()] = c[10:].split(" /")[0].strip().strip("'").strip()
    raise ValueError("FITS header without an end")


def read_fits(b: bytes) -> tuple[np.ndarray, dict]:
    """The picture of a CCOR-1 file: 32-bit floats in a tile-compressed table, one gzip piece a row."""
    if b[:6] != b"SIMPLE":
        raise ValueError("not a FITS file")
    _, i = _cards(b, 0)
    kv, i = _cards(b, i)
    if kv.get("ZCMPTYPE") != "GZIP_1" or kv.get("ZBITPIX") != "-32":
        raise ValueError("unexpected kind of FITS file")
    w, h, row = int(kv["ZNAXIS1"]), int(kv["ZNAXIS2"]), int(kv["NAXIS1"])
    heap = i + h * row
    out = np.full((h, w), np.nan, np.float32)
    for y in range(h):
        n, at, n2, at2, scale, zero = struct.unpack_from(">iiiidd", b, i + y * row)
        if n:
            d = zlib.decompress(b[heap + at:heap + at + n], 47)
            kind = {4: ">i4", 2: ">i2", 1: "u1"}.get(len(d) // w)
            v = np.frombuffer(d, kind, w)
            out[y] = np.where(v == -2147483648, np.nan, v * scale + zero)
        elif n2:
            out[y] = np.frombuffer(zlib.decompress(b[heap + at2:heap + at2 + n2], 47), ">f4", w)
    return out, kv


def shrink(a: np.ndarray, k: int) -> np.ndarray:
    h, w = a.shape
    return a.reshape(h // k, k, w // k, k).mean((1, 3))


def sun_of(kv: dict) -> tuple[float, float, float]:
    """The Sun's middle in the 512 x 480 picture and how far solar north leans, from the file's header."""
    size = int(kv["ZNAXIS1"]) / 512
    roll = math.atan2(float(kv["PC1_2"]), float(kv["PC1_1"]))
    x, y = -float(kv["CRVAL1"]) / float(kv["CDELT1"]), -float(kv["CRVAL2"]) / float(kv["CDELT2"])
    c, s = math.cos(roll), math.sin(roll)
    return ((float(kv["CRPIX1"]) + c * x - s * y - 0.5) / size - 0.5,
            (float(kv["CRPIX2"]) + s * x + c * y - 0.5) / size - 0.5, roll)


# ---- pictures kept on disk -------------------------------------------------------------------------------------------
class Store:
    """Small copies of the pictures of one camera, with what has to be known about each."""
    SCALE = 1e10                                    # GOES brightness in units that suit 16-bit floats

    def __init__(self, cam: str, root: Path = HOME):
        self.dir = root / cam
        self.dir.mkdir(parents=True, exist_ok=True)
        self.index_p = self.dir / "index.json"
        try:
            self.index = {int(k): v for k, v in json.loads(self.index_p.read_text()).items()}
        except (OSError, ValueError):
            self.index = {}

    def save(self):
        self.index_p.write_text(json.dumps(self.index, separators=(",", ":")))

    def add(self, m: int, a: np.ndarray | None, **meta):
        """Keeps a picture; None remembers one that can't be used, so it isn't fetched again."""
        if a is not None:
            np.save(self.dir / f"{m}.npy", a)
        self.index[m] = {"ok": a is not None, **meta}

    def get(self, m: int) -> np.ndarray:
        a = np.load(self.dir / f"{m}.npy").astype(np.float32)
        a[~np.isfinite(a)] = np.nan                # a burnt-out pixel: one infinity would spread in every filter
        return a

    def good(self) -> list[int]:
        """The usable pictures in order: overexposed ones stand out from the usual level."""
        have = sorted(m for m, v in self.index.items() if v["ok"])
        if not have:
            return []
        usual = float(np.median([self.index[m]["level"] for m in have]))
        limit = max(40.0 if usual > 20 and usual < 256 and self.dir.name != "goes" else 0.0, 0.03 * usual)
        return [m for m in have if abs(self.index[m]["level"] - usual) <= limit]

    def prune(self, keep):
        for m in [m for m in self.index if not keep(m)]:
            (self.dir / f"{m}.npy").unlink(missing_ok=True)
            del self.index[m]


def level_of(a: np.ndarray, cam: Cam) -> float:
    """The picture's level: the middle value of a ring well clear of the disc and the edge."""
    y, x = np.ogrid[:a.shape[0], :a.shape[1]]
    r = np.hypot(x - cam.sun[0], y - cam.sun[1])
    return float(np.nanmedian(a[(r > 125) & (r < 205) & (y > cam.sun[1] - 60)]))


# ---- fetching --------------------------------------------------------------------------------------------------------
def coarse_first(ms: list[int]) -> list[int]:
    """The order to bring a loop in: every third hour from the newest back, then the gaps between, finer each time."""
    rest, out = sorted(ms, reverse=True), []
    for gap in (180, 60, 30, 1):
        last = None
        for m in rest:
            if last is None or last - m >= gap - 5:
                out.append(m)
                last = m
        rest = [m for m in rest if m not in set(out)]
    return out


def history(now: int) -> list[int]:
    """The times the glow is found from, up to the last half day."""
    end = now // EPOCH * EPOCH
    first = (now // DAY - HIST_DAYS) * DAY
    return [first + d * DAY + h * 60 for d in range(HIST_DAYS + 1) for h in HIST_HOURS
            if first + d * DAY + h * 60 <= end]


class Goes:
    """CCOR-1 files: which there are, where from, and how to bring one down to the picture kept here."""

    def __init__(self, cam: Cam, store: Store, fetcher: Fetcher):
        self.cam, self.store, self.f = cam, store, fetcher
        self.cloud: dict[int, set[int]] = {}       # day -> minutes that are in the AWS store
        self.live: dict[int, str] = {}
        self.failed: dict[int, float] = {}

    async def list(self, now: int, days: int):
        today = now // DAY
        for d in range(today - max(HIST_DAYS, days), today + 1):
            if self.cloud.get(d) and len(self.cloud[d]) > 60:
                continue                           # a day arrives whole, early the next morning
            old = d < today - 2
            body, _ = await self.f.get(S3, 7 * 86400 if old else 1500, **{
                "list-type": "2", "max-keys": "400",
                "prefix": S3_KEY.format(level="l3", day=when(d * DAY))})
            self.cloud[d] = {minute(dt.datetime.strptime(t, "%Y%m%dT%H%M")) for t in
                             re.findall(r"CCOR1_3_(\d{8}T\d{4})25_V00_NC\.fits</Key>", body.decode())}
        body, _ = await self.f.get(LIVE, 200)
        self.live = {minute(dt.datetime.strptime(t[:13], "%Y%m%dT%H%M")): f"CCOR1_1B_{t}_V00_NC.fits" for t in
                     re.findall(r'href="CCOR1_1B_(\d{8}T\d{6})_V00_NC\.fits"', body.decode())}

    def past(self, now: int) -> list[int]:
        """The pictures the glow is found from, newest first."""
        return history(now)[::-1]

    def plan(self, now: int, days: int) -> list[int]:
        """Minutes still to fetch, most useful first."""
        cloud = set().union(*self.cloud.values()) if self.cloud else set()
        there = {m for m in cloud | set(self.live) if m <= now}
        lacks = lambda m: m in there and m not in self.store.index and time.time() > self.failed.get(m, 0)
        loop = [m for m in there if m > now - days * DAY - LEAD and lacks(m)]
        big = [m for m in loop if m not in cloud]
        if len(big) > 24:                          # 8.6 MB each: every other one until the small files are out
            loop = [m for m in loop if m in cloud or m % 30 == 0 or m > now - 60]
        loop = coarse_first(loop)
        past = [m for m in self.past(now) if lacks(m) and m not in loop]
        return loop[:8 * days] + past + loop[8 * days:]

    async def _file(self, url: str) -> tuple[np.ndarray, dict]:
        for attempt in range(3):
            try:
                r = await self.f.http.get(url, timeout=90)
                r.raise_for_status()
                return await asyncio.to_thread(self._small, r.content)
            except (httpx.TransportError, zlib.error):
                if attempt == 2:
                    raise
                await asyncio.sleep(2 + 3 * attempt)
        raise ValueError(url)

    @staticmethod
    def _small(body: bytes) -> tuple[np.ndarray, dict]:
        a, kv = read_fits(body)
        return shrink(a, a.shape[1] // 512) * Store.SCALE, kv

    def _key(self, level: str, m: int) -> str:
        no = {"l3": "3", "l1b": "1B"}[level]
        return S3 + S3_KEY.format(level=level, day=when(m)) + f"CCOR1_{no}_{when(m):%Y%m%dT%H%M}25_V00_NC.fits"

    async def background(self, m: int) -> np.ndarray:
        """What NOAA took off every level 3 picture of that day: one level 1B file minus its level 3 twin."""
        day = m // DAY
        path = self.store.dir / f"glow_{day}.npy"
        if path.exists():
            return np.load(path)
        best = None
        for hour in (12, 15, 18, 21, 9, 0):
            t = day * DAY + hour * 60
            if t not in self.cloud.get(day, ()):
                continue
            (a, _), (b, _) = await self._file(self._key("l1b", t)), await self._file(self._key("l3", t))
            glow = a - b
            best = glow if best is None else best
            if abs(level_of(b, self.cam)) < 0.05 * level_of(glow, self.cam):   # not an overexposed picture
                best = glow
                break
        if best is None:
            raise ValueError("no background for that day")
        np.save(path, best.astype(np.float32))
        for old in self.store.dir.glob("glow_*.npy"):
            if int(old.stem[5:]) < day - HIST_DAYS - 8:
                old.unlink()
        return best

    async def fetch(self, m: int):
        try:
            if m in self.cloud.get(m // DAY, ()):
                glow = await self.background(m)
                a, kv = await self._file(self._key("l3", m))
                a = a + glow
            else:
                a, kv = await self._file(LIVE + self.live[m])
            x, y, roll = sun_of(kv)
            self.store.add(m, a.astype(np.float16), level=round(level_of(a, self.cam), 4),
                           x=round(x, 2), y=round(y, 2), roll=round(roll, 5))
        except httpx.HTTPStatusError as exc:
            log.info("goes %s: %s", when(m), exc.response.status_code)
            self.failed[m] = time.time() + 1800
        except (httpx.HTTPError, ValueError, KeyError, struct.error, zlib.error) as exc:
            log.info("goes %s: %s", when(m), exc or type(exc).__name__)
            self.failed[m] = time.time() + 600


def soho_levels(im: Image.Image, cam: str) -> np.ndarray:
    """The brightness behind SOHO's colours, 0..255, rows upward. C2 is IDL's red temperature table (red fills up
    first, then green); in C3's blues the green channel rises evenly over the whole useful range."""
    a = np.asarray(im.convert("RGB")).astype(np.float32)[::-1]
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    v = np.where(g > 6, g, (b - 118) * 0.5) if cam == "c3" else np.where(r < 240, r * 0.69, 120 + g * 0.529)
    return np.clip(np.rint(v), 0, 255).astype(np.uint8)


class Soho:
    """LASCO pictures from the daily folders."""

    def __init__(self, cam: Cam, store: Store, fetcher: Fetcher):
        self.cam, self.store, self.f = cam, store, fetcher
        self.names: dict[int, str] = {}
        self.failed: dict[int, float] = {}

    async def list(self, now: int, days: int):
        today = now // DAY
        for d in range(today - max(HIST_DAYS, days), today + 1):
            base = SOHO.format(day=when(d * DAY), cam=self.cam.id)
            try:
                body, _ = await self.f.get(base, 300 if d >= today - 1 else 7 * 86400)
            except httpx.HTTPError as exc:         # today's folder appears with its first picture
                if d < today - 1:
                    log.info("%s folder %s: %s", self.cam.id, when(d * DAY).date(), exc)
                continue
            for name, t in re.findall(rf'"((\d{{8}}_\d{{4}})_{self.cam.id}_512\.jpg)"', body.decode("utf-8", "replace")):
                self.names[minute(dt.datetime.strptime(t, "%Y%m%d_%H%M"))] = base + name
        self.names = {m: u for m, u in self.names.items() if m > now - (HIST_DAYS + 2) * DAY}

    def nearest(self, t: int) -> int | None:
        """The picture taken for a history time: the first within 40 minutes."""
        near = [m for m in self.names if abs(m - t) <= 40]
        return min(near, key=lambda m: (abs(m - t), m)) if near else None

    def past(self, now: int) -> list[int]:
        near = (self.nearest(t) for t in reversed(history(now)))
        return list(dict.fromkeys(m for m in near if m is not None))

    def plan(self, now: int, days: int) -> list[int]:
        lacks = lambda m: m not in self.store.index and time.time() > self.failed.get(m, 0)
        loop = coarse_first([m for m in self.names if now - days * DAY - LEAD < m <= now and lacks(m)])
        past = [m for m in self.past(now) if lacks(m) and m not in loop]
        return loop[:8 * days] + past + loop[8 * days:]

    async def fetch(self, m: int):
        try:
            for attempt in range(4):               # the server drops a connection now and then
                try:
                    r = await self.f.http.get(self.names[m], timeout=40)
                    break
                except httpx.TransportError:
                    if attempt == 3:
                        raise
                    await asyncio.sleep(1 + 2 * attempt)
            r.raise_for_status()
            im = Image.open(io.BytesIO(r.content))
            if im.size != (512, 512):
                raise ValueError(f"picture of {im.size}")
            a = soho_levels(im, self.cam.id)
            lv = level_of(a.astype(np.float32), self.cam)
            lost = float((a[120:400, 120:400] < 4).mean())
            self.store.add(m, None if lost > 0.35 else a, level=lv)
        except (httpx.HTTPError, ValueError, OSError) as exc:
            log.info("%s %s: %s", self.cam.id, when(m), exc or type(exc).__name__)
            self.failed[m] = time.time() + 900


class Sun:
    """SUVI's picture of the Sun, every half hour, made small."""
    SIZE, RS = 320, 97.0                           # pixels kept, and the solar radius in them

    def __init__(self, store: Store, fetcher: Fetcher):
        self.store, self.f = store, fetcher
        self.names: dict[int, str] = {}
        self.failed: dict[int, float] = {}

    async def list(self, now: int, days: int):
        body, _ = await self.f.get(SUVI, 900)
        for name, t in re.findall(r'"(or_suvi-l2-ci171_g\d\d_s(\d{8}T\d{4})\d\dZ_[^"]+\.png)"', body.decode()):
            self.names[minute(dt.datetime.strptime(t, "%Y%m%dT%H%M"))] = name

    def plan(self, now: int, days: int) -> list[int]:
        out = {}
        for m in self.names:
            slot = round(m / 30)
            if m not in self.store.index and time.time() > self.failed.get(m, 0) and now - 2 * DAY < m <= now \
                    and not any(round(k / 30) == slot for k in self.store.index):
                out[slot] = min(out.get(slot, m), m, key=lambda k: abs(k - slot * 30))
        return coarse_first(list(out.values()))

    async def fetch(self, m: int):
        try:
            r = await self.f.http.get(SUVI + self.names[m], timeout=60)
            r.raise_for_status()
            im = Image.open(io.BytesIO(r.content)).convert("RGB")
            a = np.asarray(im.resize((self.SIZE, self.SIZE), Image.BOX))[:, :, 0].copy()
            a[self.SIZE - 28:] = 0                 # the caption
            self.store.add(m, a, level=float(a.mean()))
        except (httpx.HTTPError, ValueError, OSError) as exc:
            log.info("sun %s: %s", when(m), exc or type(exc).__name__)
            self.failed[m] = time.time() + 900

    def disc(self, m: int, rs: float, radius: int) -> np.ndarray | None:
        """A square of the Sun for the screen with its middle in the middle, 0..1, fading out at `radius`."""
        have = [k for k, v in self.store.index.items() if v["ok"] and v["level"] > 4 and abs(k - m) < 360]
        if not have:
            return None
        k = min(have, key=lambda k: abs(k - m))
        size = 2 * radius
        im = Image.fromarray(self.store.get(k).astype(np.uint8))
        half = radius * self.RS / rs               # of the part needed, in pixels kept
        c = self.SIZE / 2
        im = im.transform((size * 4, size * 4), Image.EXTENT, (c - half, c - half, c + half, c + half), Image.BILINEAR)
        a = np.asarray(im.resize((size, size), Image.BOX)).astype(np.float32) / 255
        y, x = np.mgrid[:size, :size] - (size - 1) / 2
        return a * np.clip(radius - 2 - np.hypot(x, y), 0, 4) / 4


# ---- the glow --------------------------------------------------------------------------------------------------------
def envelope(pics: np.ndarray, t: np.ndarray, cut: float, rounds: int = 10) -> tuple[np.ndarray, np.ndarray]:
    """For every pixel the straight line in time (value at t = 0, slope) that runs under the pictures: points below it
    pull seven times harder than points above, and anything far above (an eruption, a planet, a star) not at all."""
    t = t.astype(np.float32)[:, None, None]
    seen = np.isfinite(pics)
    p = np.nan_to_num(pics)
    a, b = np.nan_to_num(np.sort(pics, 0)[int(0.3 * len(pics))]), 0.0
    for k in range(rounds):
        r = p - a - b * t
        w = np.where(r < 0, 0.88, 0.12).astype(np.float32)
        w[(r > (2 * cut if k < 3 else cut)) | (r < -6 * cut) | ~seen] = 0
        s0, s1, s2 = w.sum(0) + 1e-3, (w * t).sum(0), (w * t * t).sum(0) + 0.5   # the 0.5 holds the slope down
        y0, y1 = (w * p).sum(0) + 1e-3 * a, (w * t * p).sum(0)
        d = s0 * s2 - s1 * s1
        a, b = (s2 * y0 - s1 * y1) / d, (s0 * y1 - s1 * y0) / d
    return a, b


def spread(a: np.ndarray) -> np.ndarray:
    """Every pixel's surroundings added up, near ones counting far more; what holes are filled from."""
    out = 0.33 * nd.gaussian_filter(a, 4)
    small = shrink(a, 4)
    for far, part in ((3, 0.033), (7.5, 0.0002)):  # 12 and 30 pixels wide: done small, as nobody can tell
        out += part * nd.uniform_filter(nd.gaussian_filter(small, far).repeat(4, 0).repeat(4, 1), 5)
    return out


def smoothstep(x):
    x = np.clip(x, 0, 1)
    return x * x * (3 - 2 * x)


class Glow:
    """The fixed glow of one camera at one half day, and what follows from it."""

    def __init__(self, cam: Cam, store: Store, used: list[int], extra: list[int]):
        self.cam, self.store = cam, store
        self.id = zlib.crc32(",".join(map(str, used)).encode()) & 0xFFFFFF
        self.t0 = used[-1]
        pics = np.stack([store.get(m) for m in used])
        divide = cam.id == "goes"
        ref = np.nan_to_num(np.nanmedian(pics, 0))
        if divide:
            self.field = ref > 0.3
            pics /= np.maximum(ref, 1e-3)
        else:
            y, x = np.ogrid[:cam.shape[0], :cam.shape[1]]
            r = np.hypot(x - cam.sun[0], y - cam.sun[1])
            wide = nd.median_filter(ref, 9)
            edge = {"c3": 250, "c2": 254}[cam.id]
            self.field = (r > cam.disc / cam.scale) & (np.hypot(x - 255.5, y - 255.5) < edge + (20 if cam.id == "c2" else 0))
            if cam.id == "c2":                     # the corners are overexposed for good
                self.field &= (wide < 150) | (r < 190)
            self.field &= ~((y < 18) & (x < 190))  # the date on the picture
        self.ref = np.maximum(ref, 1e-3) if divide else np.ones_like(ref)
        days = (np.array(used) - self.t0) / DAY
        if divide:
            self.a, self.b = envelope(pics, days, 0.02)
        else:
            # SOHO has taken out the camera's own pattern and its slow drift already. What is left is the corona's
            # usual low, smooth and without a slope.
            low = np.sort(pics, 0)[max(1, len(pics) // 8)]
            self.a, self.b = nd.gaussian_filter(nd.median_filter(low, 9), 3), np.zeros_like(low)
            burnt = self.field & (ref > 200)
        self.divide = divide
        # Grain: how much neighbours in time differ where nothing happens. It also shows which pixels are no use.
        pairs = [(p, q) for p, q in zip(extra, extra[1:]) if q - p <= 3 * cam.step]
        pairs = pairs[::max(1, len(pairs) // 14)]  # spread over the day, or a planet's path would count as grain
        if pairs:
            d = [np.abs(self.part(p) - self.part(q)) for p, q in pairs]
            self.grain = nd.uniform_filter(np.median(np.nan_to_num(d), 0).astype(np.float32) * 1.05, 5)
        else:
            self.grain = np.full(cam.shape, 0.004, np.float32)
        usual = float(np.median(self.grain[self.field])) if self.field.any() else 0.004
        self.usual = max(usual, 1e-4)
        ok = self.field & (self.grain < 4 * self.usual)
        ok = nd.binary_opening(ok, iterations=2)
        if divide:
            self.holes = self._small_holes(ok)     # dust on the detector: filled in from around it
        else:                                      # streamers' roots, overexposed most of the time, and bad specks
            burnt = nd.binary_closing((burnt & (r < 170)) | self._small_holes(ok), iterations=3)
            if cam.id == "c3":                     # the arm that holds the disc
                along, across = (x - 284) * 0.70 + (y - 276) * 0.72, (x - 284) * 0.72 - (y - 276) * 0.70
                burnt |= (along > -12) & (np.abs(across) < 7 + 0.03 * along)
            self.holes = self.field & nd.binary_dilation(burnt, iterations=2)
            ok = self.field.copy()
        ok |= self.holes
        self.grain[self.holes] = self.usual
        self.sound = (self.field & ~self.holes).astype(np.float32)
        self.known = spread(self.sound) + 1e-4
        inside = nd.distance_transform_edt(np.pad(ok, 1))[1:-1, 1:-1]
        soft = {"goes": 9, "c3": 7, "c2": 12}[cam.id]
        self.weight = (smoothstep((inside - 1) / soft) * (np.clip(1.7 - self.grain / (2.4 * self.usual), 0, 1) if divide else 1)).astype(np.float32)

        # Each picture's own level, against the usual one for that time of day: the loop must not flicker, but a real
        # change over hours stays.
        self.mids: dict[int, float] = {}
        for m in extra:
            self.mid(m)

    @staticmethod
    def _small_holes(ok: np.ndarray) -> np.ndarray:
        spots, n = nd.label(~ok)
        if not n:
            return np.zeros_like(ok)
        size = np.bincount(spots.ravel())
        small = size < 420
        small[0] = False
        return small[spots]

    def mid(self, m: int) -> float:
        if m not in self.mids:
            x = self.part(m)[::4, ::4]
            self.mids[m] = float(np.nanmedian(x[self.weight[::4, ::4] > 0.9]))
        return self.mids[m]

    def shift(self, m: int) -> float:
        """How far this picture's level is from the smoothed level of the hours around it."""
        own = self.mid(m)
        near = [(math.exp(-((k - m) / 120) ** 2), v) for k, v in self.mids.items() if abs(k - m) < 360]
        return own - sum(w * v for w, v in near) / sum(w for w, _ in near)

    def part(self, m: int) -> np.ndarray:
        """Light above the glow, as a part of the glow."""
        x = self.store.get(m)
        line = self.a + self.b * ((m - self.t0) / DAY)
        if self.divide:
            return x / self.ref / np.maximum(line, 0.2) - 1
        return (x - line) * self.cam.unit


# ---- one picture for the screen --------------------------------------------------------------------------------------
FLOOR = 0.008
LUMA = [16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29,
        51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121,
        120, 101, 72, 92, 95, 98, 112, 100, 103, 99]
QTABLES = [[max(1, round(v * 0.30)) for v in LUMA], [5 + 2 * (i % 8 + i // 8) for i in range(64)]]


def signed(v: np.ndarray, span: float, dead: float) -> np.ndarray:
    """A difference as a byte: 128 is none, small ones get more steps, and the grain (up to about `dead`) next to none."""
    a = np.abs(v)
    a = np.clip(a * a / (a + dead) / (span * span / (span + dead)), 0, 1) ** 0.7
    return np.clip(np.rint(128 + 126 * np.sign(v) * a), 1, 254).astype(np.uint8)


class Maker:
    """Turns kept pictures into the JPEGs the screen plays. Remembers the last parts it worked out."""

    def __init__(self, cam: Cam, store: Store, sun: Sun | None):
        self.cam, self.store, self.sun = cam, store, sun
        self.glow: Glow | None = None
        self.parts: OrderedDict[int, tuple] = OrderedDict()
        self.halves: dict[int, np.ndarray] = {}
        self.out_dir = store.dir / "out"
        self.out_dir.mkdir(exist_ok=True)
        try:
            self.made = {int(k): v for k, v in json.loads((self.out_dir / "made.json").read_text()).items()}
        except (OSError, ValueError):
            self.made = {}                         # minute -> [what it was made from, tag, bytes]

    def history_used(self, now: int) -> list[int]:
        good = self.store.good()
        used = set()
        for t in history(now):
            near = [m for m in good if abs(m - t) <= 40]
            if near:
                used.add(min(near, key=lambda m: (abs(m - t), m)))
        return sorted(used)

    def refresh_glow(self, now: int) -> bool:
        """Finds the glow if the pictures to find it from have changed; False while there are too few."""
        used = self.history_used(now)
        good = self.store.good()
        if len(used) < 6:                          # a first start: whatever there is
            used = sorted(set(used) | set(good[::max(1, len(good) // 24)]))
        if len(used) < 4:
            return False
        if self.glow is None or self.glow.id != zlib.crc32(",".join(map(str, used)).encode()) & 0xFFFFFF:
            t = time.time()
            self.glow = Glow(self.cam, self.store, used, [m for m in good if m > now - 30 * 60])
            self.parts.clear()
            self.halves.clear()
            log.info("%s: glow from %d pictures in %.1f s", self.cam.id, len(used), time.time() - t)
        return True

    def split(self, m: int) -> tuple[np.ndarray, np.ndarray]:
        """The wide light and the points of light of one picture."""
        if m in self.parts:
            self.parts.move_to_end(m)
            return self.parts[m]
        g = self.glow
        x = np.clip(np.nan_to_num(g.part(m)), -0.9, 4)
        x -= g.shift(m)
        x[~g.field] = 0
        if g.holes.any():
            x = np.where(g.holes, spread(x * g.sound) / g.known, x)
        wide = nd.median_filter(x, 5).astype(np.float32)
        points = (x - wide).astype(np.float32)
        points[(points < 4.5 * g.grain + 0.004) | (g.weight < 0.3)] = 0
        self.parts[m] = wide, points
        while len(self.parts) > 12:
            self.parts.popitem(last=False)
        return wide, points

    def half(self, m: int) -> np.ndarray:
        if m not in self.halves:
            self.halves[m] = nd.gaussian_filter(shrink(self.split(m)[0], 2), 0.9)
        return self.halves[m]

    def around(self, m: int, good: list[int]) -> dict:
        """The other pictures this one is made with."""
        i = good.index(m)
        before = good[i - 1] if i and m - good[i - 1] <= 3 * self.cam.step else m
        after = good[i + 1] if i + 1 < len(good) and good[i + 1] - m <= 3 * self.cam.step else m
        hourly = [min(g, key=lambda k: k % 60) for _, g in itertools.groupby(good, key=lambda k: k // 60)]
        calm = [k for k in hourly if m - 600 <= k <= m - 50]
        if len(calm) < 4:
            calm = sorted((k for k in hourly if not -50 < k - m < 200), key=lambda k: abs(k - m))[:8]
        earlier = [k for k in good if 28 <= m - k <= 100]
        return {"before": before, "after": after, "calm": calm,
                "earlier": min(earlier, key=lambda k: abs(m - k - 45)) if earlier else None}

    def recipe(self, m: int, good: list[int]) -> str:
        """Changes when the picture would come out differently."""
        a = self.around(m, good)
        sun = 0
        if self.sun:
            near = [k for k, v in self.sun.store.index.items() if v["ok"] and abs(k - m) < 45]
            sun = min(near, key=lambda k: abs(k - m)) if near else bool(self.sun.store.index)
        return f"{VERSION}.{self.glow.id}.{a['before']}.{a['after']}.{len(a['calm'])}.{a['earlier']}.{sun}"

    def place(self, a: np.ndarray, m: int, half: bool = False) -> np.ndarray:
        """A camera picture on the screen: solar north up, the Sun in the middle, rows downward."""
        c = self.cam
        v = self.store.index[m]
        sx, sy, roll = (v["x"], v["y"], v["roll"]) if "roll" in v else (*c.sun, soho_roll(m))
        n, k = (240, 2) if half else (480, 1)
        row, col = np.mgrid[:n, :n].astype(np.float32)
        x, y = (col * k + (k - 1) / 2 - 239.5) / c.scale, (239.5 - row * k - (k - 1) / 2) / c.scale
        cos, sin = math.cos(roll), math.sin(roll)
        px, py = cos * x - sin * y + sx, sin * x + cos * y + sy
        if half:
            px, py = (px - 0.5) / 2, (py - 0.5) / 2
        return nd.map_coordinates(a, [py, px], order=1, mode="constant", cval=0, prefilter=False)

    def planes(self, m: int, good: list[int]) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
        """Brightness (480 x 480), new light and change (240 x 240), as bytes."""
        c, g = self.cam, self.glow
        by = self.around(m, good)
        wide, points = self.split(m)
        wa, pa = self.split(by["before"])
        wb, pb = self.split(by["after"])
        # a block the satellite lost is darker than both neighbours by far
        if by["before"] != m and by["after"] != m:
            hole = wide < np.minimum(wa, wb) - 0.03 - 6 * g.grain
            wide = np.where(hole, (wa + wb) / 2, wide)
        # a real star is in the picture before or after too, a pixel further on at most
        if by["before"] != m or by["after"] != m:
            near = np.maximum(nd.maximum_filter(pa, 3) if by["before"] != m else 0,
                              nd.maximum_filter(pb, 3) if by["after"] != m else 0)
            points = np.minimum(points, near)
        s = nd.gaussian_filter(wide, 0.8)
        total, weight = s.copy(), np.ones_like(s)
        for o in (wa, wb):                         # the neighbours help only where they agree
            o = nd.gaussian_filter(o, 0.8)
            w = np.exp(-((o - s) / (2.2 * g.grain + 1e-4)) ** 2) * 0.8
            total += w * o
            weight += w
        light = total / weight
        rough = np.clip(g.grain / g.usual - 0.6, 0, 1)
        light = light * (1 - rough) + nd.gaussian_filter(light, 1.3) * rough

        full = self.place(light, m)
        cover = self.place(g.weight, m)
        # a soft floor: where the corona is darker than its usual low it fades towards black without an edge
        full = (full + np.sqrt(full * full + FLOOR * FLOOR)) / 2
        y = np.clip(full / c.top, 0, 1) ** c.gamma * smoothstep(cover * 1.3)
        star = np.clip(self.place(points * g.weight, m) / 0.22, 0, 1) ** 0.6
        y = np.maximum(y, star * 0.96) * 254
        if self.sun and (disc := self.sun.disc(m, c.rs, c.disc - 3)) is not None:
            r = disc.shape[0] // 2
            box = y[240 - r:240 + r, 240 - r:240 + r]
            np.maximum(box, disc ** 0.9 * 250, out=box)

        now = self.half(m)
        calm = np.percentile(np.stack([self.half(k) for k in by["calm"]]), 35, axis=0).astype(np.float32) if by["calm"] else now
        gh, gw = shrink(g.grain, 2), shrink(g.weight, 2)
        new = (now - calm) * gw
        diff = np.zeros_like(now)
        if by["earlier"] is not None:
            diff = now - self.half(by["earlier"])
            diff = (diff - np.median(diff[gw > 0.9])) * (45 / (m - by["earlier"])) * gw
        dead = float(np.median(gh))
        new = signed(self.place(new, m, True), c.new, 0.012 + 2 * dead)
        diff = signed(self.place(nd.gaussian_filter(diff, 0.7), m, True), c.change, 0.001 + 0.5 * dead)
        return np.clip(np.rint(y), 0, 254).astype(np.uint8), new, diff

    def jpeg(self, m: int, good: list[int]) -> bytes:
        y, new, diff = self.planes(m, good)
        im = Image.merge("YCbCr", [Image.fromarray(y), *(Image.fromarray(np.repeat(np.repeat(p, 2, 0), 2, 1))
                                                          for p in (new, diff))])
        out = io.BytesIO()
        im.save(out, "JPEG", qtables=QTABLES, subsampling=2, optimize=True)
        return out.getvalue()

    def todo(self, now: int, days: int, whole: bool) -> list[int]:
        """Pictures of the loop to make, coarse first. Ones made from fewer neighbours are made again only once
        everything has been fetched (`whole`)."""
        good = self.store.good()
        loop = [m for m in good if now - days * DAY < m <= now]
        return [m for m in coarse_first(loop)
                if m not in self.made or (whole and self.made[m][0] != self.recipe(m, good))]

    def make(self, ms: list[int]):
        good = self.store.good()
        for m in sorted(ms):
            data = self.jpeg(m, good)
            (self.out_dir / f"{m}.jpg").write_bytes(data)
            self.made[m] = [self.recipe(m, good), f"{zlib.crc32(data) & 0xFFFF:04x}", len(data)]
        self.save()

    def save(self):
        (self.out_dir / "made.json").write_text(json.dumps(self.made, separators=(",", ":")))

    def prune(self, now: int):
        good = set(self.store.good())
        for m in [m for m in self.made if m < now - 50 * 60 or m not in good]:
            (self.out_dir / f"{m}.jpg").unlink(missing_ok=True)
            del self.made[m]


# ---- planets and stars -----------------------------------------------------------------------------------------------
# JPL's approximate elements, 1800 to 2050 (Standish): a, e, I, L, perihelion, node and their change a century.
ELEMENTS = {
    "MERCURY": ((0.38709927, 0.20563593, 7.00497902, 252.25032350, 77.45779628, 48.33076593),
                (0.00000037, 0.00001906, -0.00594749, 149472.67411175, 0.16047689, -0.12534081)),
    "VENUS": ((0.72333566, 0.00677672, 3.39467605, 181.97909950, 131.60246718, 76.67984255),
              (0.00000390, -0.00004107, -0.00078890, 58517.81538729, 0.00268329, -0.27769418)),
    "EARTH": ((1.00000261, 0.01671123, -0.00001531, 100.46457166, 102.93768193, 0.0),
              (0.00000562, -0.00004392, -0.01294668, 35999.37244981, 0.32327364, 0.0)),
    "MARS": ((1.52371034, 0.09339410, 1.84969142, -4.55343205, -23.94362959, 49.55953891),
             (0.00001847, 0.00007882, -0.00813131, 19140.30268499, 0.44441088, -0.29257343)),
    "JUPITER": ((5.20288700, 0.04838624, 1.30439695, 34.39644051, 14.72847983, 100.47390909),
                (-0.00011607, -0.00013253, -0.00183714, 3034.74612775, 0.21252668, 0.20469106)),
    "SATURN": ((9.53667594, 0.05386179, 2.48599187, 49.95424423, 92.59887831, 113.66242448),
               (-0.00125060, -0.00050991, 0.00193609, 1222.49362201, -0.41897216, -0.28867794)),
}
# Bright stars the Sun passes, right ascension and declination in degrees (Yale Bright Star Catalogue, J2000).
STARS = {"PLEIADES": (56.871, 24.105), "ALDEBARAN": (68.980, 16.509), "REGULUS": (152.093, 11.967),
         "SPICA": (201.298, -11.161), "ANTARES": (247.352, -26.432), "NUNKI": (283.816, -26.297)}


def _century(m: int) -> float:
    return (m / DAY + 2440587.5 - 2451545) / 36525


def _helio(name: str, t: float) -> np.ndarray:
    """A planet's place round the Sun on the ecliptic of 2000, in Earth distances."""
    a, e, inc, lon, peri, node = (x + y * t for x, y in zip(*ELEMENTS[name]))
    mean = math.radians((lon - peri + 180) % 360 - 180)
    ecc = mean
    for _ in range(12):
        ecc -= (ecc - e * math.sin(ecc) - mean) / (1 - e * math.cos(ecc))
    x, y = a * (math.cos(ecc) - e), a * math.sqrt(1 - e * e) * math.sin(ecc)
    w, o, i = (math.radians(v) for v in (peri - node, node, inc))
    cw, sw, co, so, ci, si = math.cos(w), math.sin(w), math.cos(o), math.sin(o), math.cos(i), math.sin(i)
    return np.array([(cw * co - sw * so * ci) * x + (-sw * co - cw * so * ci) * y,
                     (cw * so + sw * co * ci) * x + (-sw * so + cw * co * ci) * y, sw * si * x + cw * si * y])


def _lonlat(v) -> tuple[float, float]:
    return math.degrees(math.atan2(v[1], v[0])), math.degrees(math.atan2(v[2], math.hypot(v[0], v[1])))


def north_lean(m: int) -> float:
    """Angle from the ecliptic's north to the Sun's, radians, eastward."""
    lon, _ = _lonlat(-_helio("EARTH", _century(m)))
    return math.atan(-math.cos(math.radians(lon - 75.77)) * math.tan(math.radians(7.25)))


def soho_roll(m: int) -> float:
    """SOHO has flown with the ecliptic's north up since 2010; this turns its pictures to solar north."""
    return -north_lean(m)


def sky_spot(name: str, m: int) -> tuple[float, float]:
    """A planet or star as degrees right of (west) and above the Sun, solar north up."""
    t = _century(m)
    earth = _helio("EARTH", t)
    lon0, lat0 = _lonlat(-earth)
    if name in STARS:
        ra, dec, tilt = (math.radians(v) for v in (*STARS[name], 23.4393))
        v = (math.cos(dec) * math.cos(ra), math.cos(dec) * math.sin(ra), math.sin(dec))
        lon, lat = _lonlat((v[0], v[1] * math.cos(tilt) + v[2] * math.sin(tilt),
                            v[2] * math.cos(tilt) - v[1] * math.sin(tilt)))
    else:
        lon, lat = _lonlat(_helio(name, t) - earth)
    west = -((lon - lon0 + 180) % 360 - 180) * math.cos(math.radians(lat))
    up = lat - lat0
    q = -north_lean(m)
    return west * math.cos(q) - up * math.sin(q), west * math.sin(q) + up * math.cos(q)


def objects(cam: Cam, first: int, last: int) -> list[tuple[str, int, int, int, int]]:
    """Planets and bright stars in the camera's view over a loop: where they should be at its start and its end."""
    out = []
    for name in [*(n for n in ELEMENTS if n != "EARTH"), *STARS]:
        at = []
        for m in (first, last):
            x, y = sky_spot(name, m)
            at += [round(239.5 + x * 3600 / cam.arcsec), round(239.5 - y * 3600 / cam.arcsec)]
        mid = (at[0] + at[2]) / 2 - 240, (at[1] + at[3]) / 2 - 240
        if cam.disc + 6 < math.hypot(*mid) < 236 and abs(mid[1]) < 200:
            out.append((name, *at))
    return out


def find_dot(y: np.ndarray, x0: int, y0: int, reach: int = 14) -> tuple[int, int] | None:
    """The brightest point of light near a spot. SOHO is a million miles from here, which moves the near planets a few
    pixels from where they are worked out to be; and a planet behind the disc or its arm shouldn't be named at all."""
    if not (0 <= x0 < W and 0 <= y0 < H):
        return None
    top, left = max(0, y0 - reach), max(0, x0 - reach)
    box = y[top:y0 + reach + 1, left:x0 + reach + 1].astype(np.float32)
    if box.size == 0 or box.max() < 170 or box.max() < np.median(box) + 90:
        return None
    lit = nd.gaussian_filter(box, 1.0)
    r, c = np.unravel_index(np.argmax(lit), box.shape)
    return left + int(c), top + int(r)


# ---- flares and eruptions --------------------------------------------------------------------------------------------
def parse_flares(rows: list[dict]) -> list[tuple[int, str, tuple]]:
    """NOAA's list: the minute of each peak and its class. The weakest (A and B) are left out."""
    out = []
    for r in rows:
        try:
            t = dt.datetime.strptime(r["max_time"][:16], "%Y-%m-%dT%H:%M")
            if r["max_class"][0] in "CMX":
                out.append((minute(t), "F", (r["max_class"],)))
        except (KeyError, TypeError, ValueError, IndexError):
            continue
    return out


def parse_cactus(text: str) -> list[tuple[int, str, tuple]]:
    """CACTus's list of eruptions: first seen, angle from north (eastward), width, median speed. Narrow ones are left
    out, and so is its second table of doubtful ones ("flows")."""
    out = []
    for ln in text.split("# Flow|")[0].splitlines():
        m = re.match(r"\s*\d{4}\s*\|(\d{4}/\d\d/\d\d \d\d:\d\d)\s*\|\s*\d+\s*\|\s*(\d+)\s*\|\s*(\d+)\s*\|\s*(\d+)\s*\|", ln)
        if m and int(m[3]) >= 20:
            out.append((minute(dt.datetime.strptime(m[1], "%Y/%m/%d %H:%M")), "E", (int(m[2]) % 360, int(m[3]), int(m[4]))))
    return out


def xray_curve(rows: list[dict], first: int, last: int, n: int = 150) -> tuple[int, list[int]]:
    """The X-ray brightness over a loop in n steps, 0..99 from B1 to X10; -1 where there is none."""
    per = max(1, math.ceil((last - first + 1) / n))
    top = [0.0] * n
    for r in rows:
        try:
            if r["energy"] == "0.1-0.8nm" and r["flux"] > 0:
                k = (minute(dt.datetime.strptime(r["time_tag"][:16], "%Y-%m-%dT%H:%M")) - first) // per
                if 0 <= k < n:
                    top[k] = max(top[k], r["flux"])
        except (KeyError, TypeError, ValueError):
            continue
    return per, [-1 if v <= 0 else max(0, min(99, round((math.log10(v) + 7) / 4 * 99))) for v in top]


# ---- everything for one camera --------------------------------------------------------------------------------------
class Studio:
    """Fetches and makes the pictures of all cameras, a little at a time, the one on the screen first."""

    def __init__(self, http: httpx.AsyncClient, root: Path = HOME, at: int | None = None):
        self.at = at
        self.http = http
        fetcher = Fetcher(http, "corona")
        self.sun = Sun(Store("sun", root), fetcher)
        self.makers, self.sources = [], []
        for c in CAMS:
            store = Store(c.id, root)
            self.makers.append(Maker(c, store, self.sun))
            self.sources.append((Goes if c.id == "goes" else Soho)(c, store, fetcher))
        self.fetcher = fetcher
        self.listed = [0.0] * (len(CAMS) + 1)
        self.fine = [0.0] * len(CAMS)              # when the source last answered
        self.left = [0] * len(CAMS)
        self.flares: list = []
        self.eruptions: list = []
        self.xrays: list = []
        self.news_at = 0.0
        self.seen: tuple = (None, [])              # the last answer of things()

    def now(self) -> int:
        return self.at or int(time.time() // 60)

    async def news(self):
        """Flares, X-rays and the eruption list; each keeps its last good copy."""
        if time.time() - self.news_at < 600:
            return
        self.news_at = time.time()
        for what, url, age in (("flares", FLARES, 500), ("xrays", XRAYS, 500), ("eruptions", CACTUS, 3 * 3600)):
            try:
                body, _ = await self.fetcher.get(url, age)
                if what == "eruptions":
                    self.eruptions = parse_cactus(body.decode("latin-1"))
                elif what == "flares":
                    self.flares = parse_flares(json.loads(body))
                else:
                    self.xrays = json.loads(body)
            except (httpx.HTTPError, ValueError) as exc:
                log.info("%s: %s", what, exc)

    async def step(self, i: int, days: int, batch: int = 6) -> bool:
        """One piece of work for camera i; False when there is nothing left to do for it just now."""
        now, maker, source = self.now(), self.makers[i], self.sources[i]
        if time.time() - self.listed[i] > 240:
            self.listed[i] = time.time()
            try:
                await source.list(now, days)
                self.fine[i] = time.time()
            except (httpx.HTTPError, ValueError) as exc:
                log.info("%s list: %s", CAMS[i].id, exc or type(exc).__name__)
        if time.time() - self.listed[-1] > 600:
            self.listed[-1] = time.time()
            try:
                await self.sun.list(now, days)
            except (httpx.HTTPError, ValueError) as exc:
                log.info("sun list: %s", exc or type(exc).__name__)
        busy = False
        todo = source.plan(now, days)
        self.left[i] = len(todo)
        if todo:
            busy = True
            gate = asyncio.Semaphore(3)

            async def one(m):
                async with gate:
                    await source.fetch(m)
            if i == 0:                             # a day's background once, before its pictures
                for d in {m // DAY for m in todo[:batch] if m in source.cloud.get(m // DAY, ())}:
                    try:
                        await source.background(d * DAY)
                    except (httpx.HTTPError, ValueError) as exc:
                        log.info("background: %s", exc)
            await asyncio.gather(*(one(m) for m in todo[:batch]))
            maker.store.save()
        suns = self.sun.plan(now, days)
        if suns:
            busy = True
            for m in suns[:3]:
                await self.sun.fetch(m)
            self.sun.store.save()
        whole = not todo and not suns
        if await asyncio.to_thread(maker.refresh_glow, now):
            make = maker.todo(now, days, whole)
            if make:
                busy = True
                await asyncio.to_thread(maker.make, make[:8])
        if whole and not busy:
            # exactly what the plan asks for, or it would be thrown away and fetched again without end
            keep = {*source.past(now), *maker.history_used(now)}
            maker.store.prune(lambda m: m > now - 50 * 60 or m in keep)
            maker.store.save()
            maker.prune(now)
            self.sun.store.prune(lambda m: m > now - 52 * 60)
            self.sun.store.save()
            maker.parts.clear()
            maker.halves.clear()
        return busy

    def reel(self, i: int, days: int, room: int) -> list[tuple[int, str, int]]:
        """The pictures of a loop: minute, tag and size, as many as the screen has room for."""
        now, maker = self.now(), self.makers[i]
        last = max(maker.made, default=0)
        rows = [(m, v[1], v[2]) for m, v in sorted(maker.made.items()) if last - days * DAY < m <= now]
        gap = CAMS[i].step
        while len(rows) > 1 and (len(rows) > MAX_FRAMES or sum(r[2] + 64 for r in rows) > room * 1024):
            gap += CAMS[i].step                    # fewer, still evenly spaced, the newest always in
            kept, prev = [], None
            for r in reversed(rows):
                if prev is None or prev - r[0] >= gap - 3:
                    kept.append(r)
                    prev = r[0]
            rows = kept[::-1]
        return rows

    def things(self, i: int, rows: list) -> list[tuple]:
        """The planets and stars in the loop: name, where at its first and last picture, and from which minute after
        the first to which they can really be seen (the disc and its arm hide them in between)."""
        key = i, rows[0][:2], rows[-1][:2]
        if self.seen[0] != key:
            first, last = rows[0][0], rows[-1][0]
            looks = sorted({int(k) for k in np.linspace(0, len(rows) - 1, 13)})
            found: dict[str, list] = {}
            names = objects(CAMS[i], first, last)
            for k in looks if names else []:
                m = rows[k][0]
                im = Image.open(self.makers[i].out_dir / f"{m}.jpg")
                im.draft("YCbCr", None)
                y = np.asarray(im.convert("YCbCr"))[..., 0]
                q = (m - first) / max(1, last - first)
                for name, x0, y0, x1, y1 in names:
                    x, v = x0 + (x1 - x0) * q, y0 + (y1 - y0) * q
                    dot = find_dot(y, round(x), round(v))
                    if dot:
                        found.setdefault(name, []).append((m - first, dot[0] - x, dot[1] - v))
            out = []
            for name, x0, y0, x1, y1 in names:
                hits = found.get(name, [])
                if len(hits) < 2:
                    continue
                dx, dy = (round(float(np.median([h[c] for h in hits]))) for c in (1, 2))
                out.append((name, x0 + dx, y0 + dy, x1 + dx, y1 + dy, hits[0][0], hits[-1][0]))
            self.seen = key, out
        return self.seen[1]

    def status(self, i: int) -> str:
        if self.makers[i].made:
            return ""
        return "NO DATA" if self.listed[i] and not self.fine[i] else "LOADING"

    def events(self) -> list[tuple[int, str, tuple]]:
        """What happened in the last three days, newest first: eruptions, and the strongest flares."""
        now = self.now()
        recent = [e for e in self.flares + self.eruptions if now - 3 * DAY < e[0] <= now]
        rank = {"C": 0, "M": 100, "X": 1000}
        flares = sorted((e for e in recent if e[1] == "F"), key=lambda e: -rank[e[2][0][0]] - float(e[2][0][1:] or 0))[:14]
        big = sorted((e for e in recent if e[1] == "E"), key=lambda e: -e[2][1])[:14]
        return sorted(flares + big, reverse=True)


# ---- sending ---------------------------------------------------------------------------------------------------------
def reel_lines(i: int, days: int, rid: int, rows: list, things: list) -> list[str]:
    first = rows[0][0]
    return [f"reel\t{rid}\t{i}\t{days}\t{first}\t" + ",".join(f"{m - first}:{tag}" for m, tag, _ in rows),
            "objs", *("obj\t" + "\t".join(map(str, (i, *o))) for o in things)]


def jpg_messages(i: int, m: int, tag: str, data: bytes) -> list[str]:
    text = pack6(data)
    return [f"jpg\t{i}\t{m}\t{tag}\t{k // 4 * 3}\t{len(data)}\n{text[k:k + CHUNK]}" for k in range(0, len(text), CHUNK)]


def side_lines(studio: Studio, rows: list) -> dict[str, str]:
    """The lines that change now and then, by name."""
    out = {f"cam{i}": f"cam\t{i}\t{round(c.rs * 10)}\t{c.disc}\t{studio.status(i)}" for i, c in enumerate(CAMS)}
    if rows:
        first, last = rows[0][0], rows[-1][0]
        per, curve = xray_curve(studio.xrays, first, last)
        out["xray"] = f"xray\t{first}\t{per}\t" + ",".join(map(str, curve))
    ev = studio.events()
    out["ev"] = "\n".join([*("ev\t" + "\t".join(map(str, (t, k, *x))) for t, k, x in ev), f"evend\t{len(ev)}"])
    return out


def clock_line() -> str:
    now = time.time()
    return f"clock\t{int(now)}\t{time.localtime(now).tm_gmtoff}"


def parse_report(s: str) -> dict:
    """"c0 d1 r5 bff00 m3200" as a dictionary; words it doesn't know are skipped."""
    out = {}
    for w in s.split():
        try:
            if w[0] in "cdrm":
                out[w[0]] = int(w[1:])
            elif w[0] == "b":
                out["b"] = bytes.fromhex(w[1:])
        except ValueError:
            pass
    return out


class Sender:
    """Keeps the screen's loop the same as ours."""

    def __init__(self, studio: Studio, screen):
        self.studio, self.screen = studio, screen
        self.rid = int(time.time()) % 30000
        self.report: dict = {}
        self.wake = asyncio.Event()
        self.reset()

    def reset(self):
        self.key, self.rows, self.sent, self.side = None, [], {}, {}
        self.clock_at = self.reel_at = 0.0

    def on_report(self, s: str):
        self.report = parse_report(s)
        self.wake.set()

    @property
    def want(self) -> tuple[int, int]:
        return min(len(CAMS) - 1, self.report.get("c", 0)), 2 if self.report.get("d") == 2 else 1

    def missing(self) -> list[tuple[int, str, int]]:
        """Pictures the screen lacks, coarse first; ones just sent get some time to show up in the report."""
        if self.report.get("r") != self.rid:
            return []
        bits = self.report.get("b", b"")
        lack = [r for k, r in enumerate(self.rows) if not (k // 8 < len(bits) and bits[k // 8] >> (k % 8) & 1)
                and time.time() - self.sent.get(r[:2], 0) > 8]
        order = {m: k for k, m in enumerate(coarse_first([r[0] for r in lack]))}
        return sorted(lack, key=lambda r: order[r[0]])

    async def step(self) -> bool:
        """Sends what is most needed; False when the screen has everything."""
        i, days = self.want
        rows = self.studio.reel(i, days, self.report.get("m", ROOM))
        if time.time() - self.clock_at > 600:
            self.clock_at = time.time()
            await self.screen.send(clock_line())
        side = side_lines(self.studio, rows)
        for k, v in side.items():
            if self.side.get(k) != v and await self.screen.send(v):
                self.side[k] = v
        if not rows:
            return False
        key = (i, days, tuple(r[:2] for r in rows))
        stale = self.report.get("r") != self.rid and time.time() - self.reel_at > 6
        if key != self.key or stale:
            new_loop = self.key is None or key[:2] != self.key[:2]
            if new_loop or stale or time.time() - self.reel_at > 4:
                self.rid = self.rid % 30000 + 1
                self.key, self.rows, self.reel_at = key, rows, time.time()
                if new_loop:
                    self.sent = {}
                await self.screen.send("\n".join(reel_lines(i, days, self.rid, rows, self.studio.things(i, rows))))
                return True
        todo = self.missing()
        if not todo:
            return False
        m, tag, _ = todo[0]
        try:
            data = (self.studio.makers[i].out_dir / f"{m}.jpg").read_bytes()
        except OSError:
            return False
        if f"{zlib.crc32(data) & 0xFFFF:04x}" != tag:   # made again meanwhile: the next reel has the new tag
            return False
        for msg in jpg_messages(i, m, tag, data):
            if self.want != (i, days) or not await self.screen.send(msg):
                return True
            await asyncio.sleep(0.05)              # leaves the screen room to draw
        self.sent[m, tag] = time.time()
        return True


async def work(studio: Studio, want):
    """Fetching and making, for ever: the camera on the screen until it is done, then the others."""
    while True:
        try:
            await studio.news()
            i, days = want()
            busy = await studio.step(i, days)
            if not busy:
                for k in range(len(CAMS)):
                    if k != i and await studio.step(k, 1):
                        busy = True
                        break
        except Exception:
            log.exception("work")
            busy = False
        await asyncio.sleep(0.2 if busy else 15)


def quiet_resets(loop, context):
    """On Windows a connection the server has already dropped makes asyncio complain while closing it. Nothing is lost."""
    if not isinstance(context.get("exception"), ConnectionResetError):
        loop.default_exception_handler(context)


async def run(args):
    asyncio.get_running_loop().set_exception_handler(quiet_resets)
    async with httpx.AsyncClient(headers={"User-Agent": UA}, follow_redirects=True,
                                 limits=httpx.Limits(max_connections=4)) as http:
        if args.print:
            return await print_once(http, args)
        studio = Studio(http)
        screen = PicScreen(args.host, "corona", lambda s: sender.on_report(s))
        sender = Sender(studio, screen)
        await screen.start()
        job = asyncio.create_task(work(studio, lambda: sender.want))
        seen = 0
        try:
            while True:
                more = False
                if screen.service:
                    if screen.connects != seen:
                        seen = screen.connects
                        sender.reset()
                        for _ in range(20):        # its first report says which camera it wants
                            if sender.report:
                                break
                            await asyncio.sleep(0.1)
                    more = await sender.step()
                if not more:
                    sender.wake.clear()
                    try:
                        await asyncio.wait_for(sender.wake.wait(), 1.0)
                    except asyncio.TimeoutError:
                        pass
        finally:
            job.cancel()


async def print_once(http: httpx.AsyncClient, args):
    """Builds one loop from start to end and prints or writes the messages."""
    at = minute(dt.datetime.fromisoformat(args.at)) if args.at else None
    studio = Studio(http, HOME if at is None else LOGS / f"corona_{args.at[:10]}", at)
    i = IDS.index(args.cam)
    await studio.news()
    t = time.time()
    while await studio.step(i, args.days, 12):
        log.info("%s: %d to fetch, %d made", args.cam, studio.left[i], len(studio.makers[i].made))
    rows = studio.reel(i, args.days, ROOM)
    if not rows:
        print("no pictures")
        return
    lines = [clock_line(), *side_lines(studio, rows).values(), *reel_lines(i, args.days, 1, rows, studio.things(i, rows))]
    print("\n".join(ln[:160] for ln in lines))
    size = [r[2] for r in rows]
    print(f"{len(rows)} pictures, {when(rows[0][0]):%b %d %H:%M} to {when(rows[-1][0]):%b %d %H:%M} UTC, "
          f"{min(size) // 1024}-{max(size) // 1024} KB each, {sum(size) // 1024} KB, {time.time() - t:.0f} s")
    if args.dump:
        out = ["\n".join(lines)]
        for m, tag, _ in rows:
            out += jpg_messages(i, m, tag, (studio.makers[i].out_dir / f"{m}.jpg").read_bytes())
        Path(args.dump).write_text("\f".join(out), encoding="ascii", newline="\n")


# ---- a file made once ------------------------------------------------------------------------------------------------
FONT_CHARS = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:+-/%"
FONTS = [("BIG", 34, 700), ("MID", 24, 600), ("SMALL", 18, 600)]


def make_art():
    """firmware/corona_art.h: the lettering (Inter, as ESPHome caches it)."""
    from PIL import ImageDraw, ImageFont

    def rows(values, per):
        return "\n".join("  " + ",".join(str(v) for v in values[i:i + per]) + "," for i in range(0, len(values), per))
    out = ["// Made by: python -m sensecap.corona --make-art",
           "// CO_FONT_*: the Inter typeface (SIL Open Font License 1.1), 4 bits a pixel, a row starting on a new byte.",
           "#pragma once", "#include <cstdint>", "namespace corona {",
           "struct Glyph {\n  uint16_t at;\n  uint8_t w, h;\n  int8_t x, y;\n  uint8_t step;\n};",
           f'static const char CO_CHARS[] = "{FONT_CHARS}";']
    for name, size, weight in FONTS:
        font = ImageFont.truetype(str(FIRMWARE / f".esphome/font/Inter@{weight}@False@v1.ttf"), size)
        glyphs, data = [], []
        for ch in FONT_CHARS:
            x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")
            w, h = (max(0, x1 - x0), max(0, y1 - y0)) if ch != " " else (0, 0)
            im = Image.new("L", (w + 1, h or 1))
            ImageDraw.Draw(im).text((-x0, -y0), ch, fill=255, font=font, anchor="ls")
            a = (np.asarray(im)[:h, :w].astype(int) * 15 + 127) // 255
            step = round(font.getlength("0" if ch.isdigit() else ch))   # figures of one width don't jiggle
            x0 += round((step - font.getlength(ch)) / 2)
            glyphs.append(f"{{{len(data)},{w},{h},{x0 if ch != ' ' else 0},{y0 if ch != ' ' else 0},{step}}}")
            for r in a:
                r = list(r) + [0] * (w % 2)
                data += [int(r[i]) << 4 | int(r[i + 1]) for i in range(0, len(r), 2)]
        out.append(f"static const uint8_t CO_BITS_{name}[] = {{\n{rows(data, 32)}\n}};")
        out.append(f"static const Glyph CO_FONT_{name}[] = {{\n{rows(glyphs, 6)}\n}};")
    out.append("}  // namespace corona")
    (FIRMWARE / "corona_art.h").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-corona.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one loop, then exit (always so)")
    ap.add_argument("--cam", default="goes", choices=IDS)
    ap.add_argument("--days", type=int, default=1, choices=(1, 2))
    ap.add_argument("--at", help="with --print: as if it were this time (UTC), within the last week")
    ap.add_argument("--dump", help="with --print: also write every message to this file, form feeds between them")
    ap.add_argument("--make-art", action="store_true", help="write firmware/corona_art.h and exit")
    args = ap.parse_args()
    if args.make_art:
        return make_art()
    setup_logging("corona", console=True)
    logging.getLogger("httpx").setLevel(logging.WARNING)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
