"""Shared PC side for the picture firmwares (Deep Sky, Open Cameras, Old Newspapers, Museum).

A firmware's companion is one small module with a Source subclass: it lists its slots and fetches one
picture with its caption (a Shot). This module does everything else:

  - polite HTTP with a disk cache under logs/pictures/<name>/ (ETag / Last-Modified, gitignored)
  - fitting: crop a little towards the 480 x 448 picture area (at most max_crop of either side), then fit,
    resized in linear light so stars and fine bright detail keep their brightness
  - quantising to the panel's RGB565 with Floyd-Steinberg (serpentine) or 8x8 ordered dithering, or
    "tone": one-channel Floyd-Steinberg along a paper-to-ink ramp (grey or sepia, no colour noise; scans)
  - image age: the source's own time when it has one, otherwise the time this PC saw the image change,
    kept across restarts, and STALE when it has not changed for the source's stale_after
  - the caption card, wrapped and cut to fit the screen without scrolling
  - streaming to firmware/picture.h through the set_<name> action, one chunk of about 18 KB per message,
    only the pictures the device reports missing, the one on screen first

Protocol: see the comment at the top of firmware/picture.h.

Command line (each companion's main() calls run_main):
  --host H     the screen (default sensecap-<name>.local)
  --print      fetch, then print the lines that would be sent (pictures summarised) instead of sending
  --once       one pass, then exit (implies --print)
  --save DIR   with --once: also write DIR/<name>_<slot>.png (what the panel shows) and DIR/<name>.txt
               (the exact messages, separated by a line "====", for the PC preview harness)
"""
from __future__ import annotations

import argparse
import asyncio
import email.utils
import hashlib
import io
import json
import logging
import math
import re
import textwrap
import time
import zlib
from dataclasses import dataclass, field, replace
from pathlib import Path

import httpx
import numpy as np
from PIL import Image

from . import LOGS
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.picrelay")

AREA_W, AREA_H = 480, 448          # picture area; the label strip is the 32 rows below
CHUNK_CHARS = 24000                 # payload characters per message (18000 bytes), under the 32 KiB cap
CACHE = LOGS / "pictures"
UA = "SenseCAP-picture-relay/1.0 (+https://github.com/ashtonwallen/sensecap-firmware)"

# Card layout, mirrored from picture.h: title 3x (28 px rows, 24 chars), the rest 2x (20 px rows, 37 chars).
FETCH_AT_ONCE = 6   # due pictures fetched together; after a restart a big source fills in quickly
TITLE_COLS, COLS, CARD_MAX_H, MAX_LINES = 24, 37, 310, 18


# ---- what a source hands over ------------------------------------------------------------------------
@dataclass
class Shot:
    image: Image.Image
    key: str                          # identity of the source image: same key, same picture
    name: str                         # strip and list label
    place: str = ""
    taken: int | None = None          # unix time of the image; None = track when this PC sees it change
    style: str = "A"                  # 'A' shows the age on the strip, 'D' the date (UTC), 'P' the place text
    stale_after: int = 0              # seconds without a change before STALE (0 = never)
    title: str = ""
    subs: list[str] = field(default_factory=list)
    body: str = ""
    credit: str = ""
    age_line: bool = True             # a live age/date line on the card
    max_crop: float = 0.18            # how much of the long side may be cut to fill the area
    crop: tuple[float, float, float, float] | None = None   # fractions (l, t, r, b) cut first
    dither: str = "fs"                # "fs", "bayer" or "tone" (ramp from tone[0], paper, to tone[1], ink)
    tone: tuple[int, int] = (0xF2E8D4, 0x1C1814)
    linear: bool = True               # resize in linear light (False keeps thin dark print lines dark)
    trim_bands: bool = False          # cut near-black caption bands off the top and bottom (webcams)


class Source:
    """Subclass per firmware. slots: stable keys; fetch(http, i) returns a Shot (or None to keep the old)."""
    name = "pictures"
    title = "PICTURES"
    slots: list[str] = []
    headers: dict[str, str] = {}      # extra request headers some APIs ask for (optional)
    # Optional groups of consecutive slots, (name, 0xRRGGBB, first slot, count): sent as "g" lines; the
    # firmware's picker lists them and swipes stay inside one. Firmwares without a picker ignore them.
    groups: list[tuple[str, int, int, int]] = []

    async def fetch(self, http: httpx.AsyncClient, i: int) -> Shot | None:
        raise NotImplementedError

    async def tick(self, fetcher: "Fetcher"):
        """Called on every pass of the relay loop for data shared by many slots (optional)."""

    def card_subs(self, i: int) -> list[str]:
        """Extra sub lines for slot i's card that change on their own schedule, e.g. weather (optional)."""
        return []

    def interval(self, i: int, on_screen: bool) -> float:
        """Seconds between fetches of slot i."""
        return 300 if on_screen else 1800

    def order(self, cur: int) -> list[int] | None:
        """Slots worth holding on the device, most wanted first (optional; default: on screen, then its
        neighbours by slot number)."""
        return None

    def on_view(self, cur: int):
        """Called when the screen reports a different picture on screen (optional). May return slots to
        fetch soon (for example the new neighbours)."""

    def on_report(self, words: list[str]) -> list[int] | None:
        """Called with every report's words after the picture on screen (optional), for settings a firmware adds
        to it (Museum's "i<seconds>"). May return slots to fetch again now."""
        return None


# ---- HTTP with a disk cache ----------------------------------------------------------------------------
class Fetcher:
    def __init__(self, http: httpx.AsyncClient, name: str):
        self.http = http
        self.locks: dict[str, asyncio.Lock] = {}   # one request per URL at a time (shared lists, cache files)
        self.dir = CACHE / name
        self.dir.mkdir(parents=True, exist_ok=True)

    def _paths(self, url: str):
        h = hashlib.sha1(url.encode()).hexdigest()[:16]
        return self.dir / f"{h}.bin", self.dir / f"{h}.json"

    async def get(self, url: str, max_age: float = 0, **params) -> tuple[bytes, dict]:
        full = str(httpx.URL(url, params=params)) if params else url
        lock = self.locks.setdefault(full, asyncio.Lock())
        async with lock:
            return await self._get(url, max_age, **params)

    async def _get(self, url: str, max_age: float = 0, **params) -> tuple[bytes, dict]:
        """Body and info {fetched, last_modified (unix or 0), etag}. Uses the cached copy when younger
        than max_age, sends a conditional request otherwise, and falls back to the cache on errors."""
        full = str(httpx.URL(url, params=params)) if params else url
        body_p, meta_p = self._paths(full)
        meta = json.loads(meta_p.read_text()) if meta_p.exists() and body_p.exists() else None
        if meta and time.time() - meta["fetched"] < max_age:
            return body_p.read_bytes(), meta
        headers = {"User-Agent": UA}
        if meta and meta.get("etag"):
            headers["If-None-Match"] = meta["etag"]
        if meta and meta.get("lm_raw"):
            headers["If-Modified-Since"] = meta["lm_raw"]
        try:
            r = await self.http.get(full, headers=headers, timeout=40, follow_redirects=True)
            if r.status_code == 304 and meta:
                meta["fetched"] = time.time()
                meta_p.write_text(json.dumps(meta))
                return body_p.read_bytes(), meta
            r.raise_for_status()
        except Exception:
            if meta:
                log.info("using cached %s", url)
                return body_p.read_bytes(), meta
            raise
        lm_raw = r.headers.get("last-modified", "")
        try:
            lm = int(email.utils.parsedate_to_datetime(lm_raw).timestamp()) if lm_raw else 0
        except (TypeError, ValueError):
            lm = 0
        meta = {"fetched": time.time(), "etag": r.headers.get("etag", ""), "lm_raw": lm_raw, "last_modified": lm}
        body_p.write_bytes(r.content)
        meta_p.write_text(json.dumps(meta))
        return r.content, meta

    async def json(self, url: str, max_age: float = 0, **params):
        body, _ = await self.get(url, max_age, **params)
        return json.loads(body)

    async def image(self, url: str, max_age: float = 0, **params) -> tuple[Image.Image, bytes, dict]:
        """A decoded image. A webcam caught mid-upload gives a truncated file: forget it, try once more."""
        for attempt in range(2):
            body, meta = await self.get(url, max_age, **params)
            try:
                im = Image.open(io.BytesIO(body))
                im.load()
                return im, body, meta
            except OSError:
                full = str(httpx.URL(url, params=params)) if params else url
                for p in self._paths(full):
                    p.unlink(missing_ok=True)
                if attempt:
                    raise
                max_age = 0
                await asyncio.sleep(5)


# ---- image work ----------------------------------------------------------------------------------------
def _to_linear(a):
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)


def _to_srgb(a):
    a = np.clip(a, 0, 1)
    return np.where(a <= 0.0031308, a * 12.92, 1.055 * a ** (1 / 2.4) - 0.055)


def trim_bands(im: Image.Image, limit: float = 0.2) -> Image.Image:
    """Cut rows off the top and bottom whose median is near black (a webcam's caption band)."""
    g = np.asarray(im.convert("L"), dtype=np.uint8)
    med = np.median(g, axis=1)
    h = len(med)
    top, bot = 0, h
    while top < h * limit and med[top] < 14:
        top += 1
    while h - bot < h * limit and med[bot - 1] < 14:
        bot -= 1
    return im.crop((0, top, im.size[0], bot)) if (top or bot < h) and bot - top > h / 2 else im


def fit(im: Image.Image, max_crop: float = 0.18, crop=None, area=(AREA_W, AREA_H), trim=False,
        linear: bool = True) -> np.ndarray:
    """RGB float array (0..1, sRGB) at most area in size: cut up to max_crop of the long side towards the
    area's shape, then scale to fit, resampling in linear light."""
    im = im.convert("RGB")
    if trim:
        im = trim_bands(im)
    if crop:
        w, h = im.size
        im = im.crop((round(crop[0] * w), round(crop[1] * h), round(crop[2] * w), round(crop[3] * h)))
    w, h = im.size
    target = area[0] / area[1]
    a = w / h
    if a > target:      # wider than the area: trim the sides
        nw = round(h * max(target, a * (1 - max_crop)))
        im = im.crop(((w - nw) // 2, 0, (w - nw) // 2 + nw, h))
    elif a < target:    # taller: trim top and bottom
        nh = round(w / min(target, a / (1 - max_crop)))
        im = im.crop((0, (h - nh) // 2, w, (h - nh) // 2 + nh))
    w, h = im.size
    s = min(area[0] / w, area[1] / h)
    ow, oh = max(1, min(area[0], round(w * s))), max(1, min(area[1], round(h * s)))
    if w > ow * 3:   # cheap first step for big sources (box filter, still in sRGB but far from the end size)
        im = im.reduce(max(1, w // (ow * 2)))
    a = np.asarray(im, dtype=np.float32) / 255.0
    lin = _to_linear(a).astype(np.float32) if linear else a
    chans = [np.asarray(Image.fromarray(lin[:, :, c], mode="F").resize((ow, oh), Image.LANCZOS)) for c in range(3)]
    out = np.stack(chans, axis=2)
    return _to_srgb(out) if linear else np.clip(out, 0, 1)


_BAYER = np.array([[0, 32, 8, 40, 2, 34, 10, 42], [48, 16, 56, 24, 50, 18, 58, 26],
                   [12, 44, 4, 36, 14, 46, 6, 38], [60, 28, 52, 20, 62, 30, 54, 22],
                   [3, 35, 11, 43, 1, 33, 9, 41], [51, 19, 59, 27, 49, 17, 57, 25],
                   [15, 47, 7, 39, 13, 45, 5, 37], [63, 31, 55, 23, 61, 29, 53, 21]], dtype=np.float32)
_LEVELS = np.array([31, 63, 31], dtype=np.float32)


def bayer565(rgb: np.ndarray) -> np.ndarray:
    """sRGB float (h, w, 3) -> RGB565 uint16 (h, w) with 8x8 ordered dithering (stable between frames)."""
    h, w, _ = rgb.shape
    t = (_BAYER[np.arange(h)[:, None] % 8, np.arange(w)[None, :] % 8] + 0.5) / 64.0
    q = np.clip(np.floor(rgb * _LEVELS + t[:, :, None]), 0, _LEVELS).astype(np.uint16)
    return (q[:, :, 0] << 11) | (q[:, :, 1] << 5) | q[:, :, 2]


def _fs_fast(v: np.ndarray) -> np.ndarray:
    """Floyd-Steinberg on plain Python floats (about 10x faster than numpy per pixel)."""
    h, w, nc = v.shape
    out = np.empty((h, w, nc), dtype=np.float32)
    for c in range(nc):
        cur = v[0, :, c].tolist()
        for y in range(h):
            nxt = v[y + 1, :, c].tolist() if y + 1 < h else [0.0] * w
            res = [0.0] * w
            if y % 2 == 0:
                for x in range(w):
                    old = cur[x]
                    new = math.floor(old + 0.5)
                    res[x] = new
                    e = old - new
                    if x + 1 < w:
                        cur[x + 1] += e * 0.4375
                        nxt[x + 1] += e * 0.0625
                    if x:
                        nxt[x - 1] += e * 0.1875
                    nxt[x] += e * 0.3125
            else:
                for x in range(w - 1, -1, -1):
                    old = cur[x]
                    new = math.floor(old + 0.5)
                    res[x] = new
                    e = old - new
                    if x:
                        cur[x - 1] += e * 0.4375
                        nxt[x - 1] += e * 0.0625
                    if x + 1 < w:
                        nxt[x + 1] += e * 0.1875
                    nxt[x] += e * 0.3125
            out[y, :, c] = res
            cur = nxt
    return out


def _ramp(paper: int, ink: int, n: int = 64) -> np.ndarray:
    """n RGB565 words from ink (0) to paper (n-1), mixed in sRGB like the grey values that index it."""
    def srgb(c):
        return np.array([(c >> 16) & 255, (c >> 8) & 255, c & 255], dtype=np.float64) / 255
    t = np.linspace(0, 1, n)[:, None]
    rgb = srgb(ink) * (1 - t) + srgb(paper) * t
    q = np.clip(np.round(rgb * _LEVELS), 0, _LEVELS).astype(np.uint16)
    return (q[:, 0] << 11) | (q[:, 1] << 5) | q[:, 2]


def tone565(rgb: np.ndarray, paper: int, ink: int) -> np.ndarray:
    """Greyscale scans (newsprint, microfilm): levels stretched so the paper is paper and the ink is ink, then
    one-channel Floyd-Steinberg along a 64-step paper-to-ink ramp, so there is no colour noise."""
    g = rgb[:, :, 0] * 0.299 + rgb[:, :, 1] * 0.587 + rgb[:, :, 2] * 0.114
    lo, hi = np.percentile(g, 1.5), np.percentile(g, 92)
    g = np.clip((g - lo) / max(hi - lo, 0.05), 0, 1) ** 1.15
    n = 64
    idx = np.clip(_fs_fast((g * (n - 1))[:, :, None]), 0, n - 1).astype(np.int64)
    return _ramp(paper, ink, n)[idx[:, :, 0]]


def quantise(rgb: np.ndarray, method: str = "fs", tone=(0xF2E8D4, 0x1C1814)) -> np.ndarray:
    if method == "bayer":
        return bayer565(rgb)
    if method == "tone":
        return tone565(rgb, *tone)
    q = np.clip(_fs_fast(rgb * _LEVELS), 0, _LEVELS).astype(np.uint16)
    return (q[:, :, 0] << 11) | (q[:, :, 1] << 5) | q[:, :, 2]


def preview(px565: np.ndarray) -> Image.Image:
    """What the panel will show, as an RGB image."""
    r = ((px565 >> 11) & 31).astype(np.uint32) * 255 // 31
    g = ((px565 >> 5) & 63).astype(np.uint32) * 255 // 63
    b = (px565 & 31).astype(np.uint32) * 255 // 31
    return Image.fromarray(np.stack([r, g, b], axis=2).astype(np.uint8))


_PACK = bytes.maketrans(b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", bytes(range(48, 112)))


def pack6(data: bytes) -> str:
    """3 bytes to 4 characters, each 48 + 6 bits (decoded on the device with one subtraction)."""
    import base64
    data += b"\0" * (-len(data) % 3)
    return base64.b64encode(data).translate(_PACK).decode("ascii")


_FONT_FIX = str.maketrans({";": ",", '"': "'", "&": "+", "[": "(", "]": ")", "_": "-", "=": "-"})


def screen_text(t: str, limit: int = 2000) -> str:
    """clean() plus the few characters the 5x7 screen font lacks, swapped for ones it has."""
    return clean(t, limit).translate(_FONT_FIX).replace("°", "*").replace("·", "-")


# ---- caption card --------------------------------------------------------------------------------------
def card_lines(shot: Shot) -> list[tuple[str, str]]:
    """(kind, text) rows that fit the card without scrolling; the body is cut at a sentence when it can be."""
    out = [("T", t) for t in textwrap.wrap(screen_text(shot.title or shot.name, 200), TITLE_COLS)[:2]]
    if len(out) == 2 and len(screen_text(shot.title, 200)) > 2 * TITLE_COLS:
        out[1] = ("T", out[1][1][: TITLE_COLS - 3].rstrip() + "...")
    for s in shot.subs:
        out.append(("S", screen_text(s, COLS)))
    if shot.age_line:
        out.append(("A", ""))
    credit = [("C", c) for c in textwrap.wrap(screen_text(shot.credit, 200), COLS)[:2]] if shot.credit else []
    used = 20 + sum(28 if k == "T" else 20 for k, _ in out) + 20 * len(credit)
    room = max(0, min((CARD_MAX_H - used) // 20, MAX_LINES - len(out) - len(credit)))
    body = screen_text(shot.body, 2000)
    if body and room:
        lines = textwrap.wrap(body, COLS)
        if len(lines) > room:
            text = ""
            for sent in re.split(r"(?<=[.!?])\s+", body):   # whole sentences while they fit
                trial = (text + " " + sent).strip()
                if len(textwrap.wrap(trial, COLS)) > room:
                    break
                text = trial
            cut = textwrap.wrap(text, COLS) if text else []
            if len(cut) >= room - 2:      # whole sentences fill the card well enough
                lines = cut
            else:                         # they would leave it half empty: cut mid-sentence instead
                lines = lines[:room]
                lines[-1] = lines[-1][: COLS - 3].rstrip() + "..."
        out += [("B", ln) for ln in lines]
    return out + credit


# ---- the relay -----------------------------------------------------------------------------------------
@dataclass
class Picture:
    id: int
    x: int
    y: int
    w: int
    h: int
    data: bytes
    shown: np.ndarray


class Relay:
    def __init__(self, source: Source):
        self.src = source
        self.n = len(source.slots)
        self.shots: list[Shot | None] = [None] * self.n
        self.pics: list[Picture | None] = [None] * self.n
        self.prepared_key: list[str | None] = [None] * self.n
        self.next_fetch = [0.0] * self.n
        self.fails = [0] * self.n
        self.cur = 0
        self.next: int | None = None   # shuffle: where the screen goes next
        self.have: dict[int, int] = {}
        self.cap = 6
        self.report_at = 0.0
        self.sent_at: dict[tuple[int, int], float] = {}
        self.meta_sent = ""
        self.track_p = CACHE / source.name / "changes.json"
        self.track_p.parent.mkdir(parents=True, exist_ok=True)
        try:
            self.track = json.loads(self.track_p.read_text())
        except (OSError, ValueError):
            self.track = {}

    # Age for sources without their own time: when this PC saw the image change.
    def _taken(self, i: int, shot: Shot) -> int:
        if shot.taken is not None:
            return int(shot.taken)
        k = self.src.slots[i]
        now = int(time.time())
        t = self.track.get(k)
        if not t or t["key"] != shot.key:
            changed = bool(t)
            self.track[k] = t = {"key": shot.key, "since": now, "known": changed}
            self.track_p.write_text(json.dumps(self.track, indent=0))
        if t["known"]:
            return t["since"]
        # Never seen it change: unknown, unless it has sat unchanged past stale_after (then that's a floor).
        if shot.stale_after and now - t["since"] > shot.stale_after:
            return t["since"]
        return 0

    async def refresh(self, fetcher: Fetcher, i: int):
        try:
            shot = await self.src.fetch(fetcher, i)
        except Exception as exc:
            log.warning("%s: %s", self.src.slots[i], exc)
            shot = None
        self.next_fetch[i] = time.time() + self.src.interval(i, i == self.cur)
        if not shot:
            if self.shots[i] is None:   # nothing yet: try again soon, backing off to half an hour
                self.fails[i] += 1
                self.next_fetch[i] = time.time() + min(1800, 120 * 2 ** (self.fails[i] - 1))
            return
        self.fails[i] = 0
        shot.taken = self._taken(i, shot)
        self.shots[i] = shot
        if self.prepared_key[i] == shot.key:
            shot.image = None
        else:
            t0 = time.time()
            rgb = fit(shot.image, shot.max_crop, shot.crop, trim=shot.trim_bands, linear=shot.linear)
            q = quantise(rgb, shot.dither, shot.tone)
            h, w = q.shape
            data = q.astype("<u2").tobytes()
            self.pics[i] = Picture(zlib.crc32(data) or 1, (AREA_W - w) // 2, (AREA_H - h) // 2, w, h, data, q)
            self.prepared_key[i] = shot.key
            shot.image = None   # only the prepared picture is kept
            log.info("%s ready: %dx%d in %.1f s", self.src.slots[i], w, h, time.time() - t0)

    def meta_blocks(self) -> list[tuple[str, list[str]]]:
        """The caption data in blocks that can be sent on their own: the header (count, title, groups),
        then one block per slot."""
        head = [f"n\t{self.n}\t{clean(self.src.title, 24)}"]
        head += [f"g\t{gi}\t{first}\t{count}\t{colour:06x}\t{screen_text(name, 20)}"
                 for gi, (name, colour, first, count) in enumerate(self.src.groups)]
        out = [("head", head)]
        for i, s in enumerate(self.shots):
            if not s:
                continue
            taken = int(s.taken or 0)
            b = [f"m\t{i}\t{screen_text(s.name, 26)}\t{screen_text(s.place, 30)}\t{taken}\t{s.stale_after}\t{s.style}",
                 f"cb\t{i}"]
            extra = self.src.card_subs(i)
            b += [f"c\t{i}\t{k}\t{t}" for k, t in card_lines(replace(s, subs=s.subs + extra) if extra else s)]
            out.append((str(i), b))
        return out

    def meta_lines(self) -> list[str]:
        return [ln for _, b in self.meta_blocks() for ln in b]

    def picture_messages(self, i: int) -> list[str]:
        p = self.pics[i]
        text = pack6(p.data)
        msgs = []
        step = CHUNK_CHARS // 4 * 4
        for off in range(0, len(text), step):
            head = f"p\t{i}\t{p.id:08x}\t{p.x}\t{p.y}\t{p.w}\t{p.h}\t{off // 4 * 3}\t{len(p.data)}"
            msgs.append(head + "\n" + text[off: off + step])
        return msgs

    def on_report(self, s: str):
        parts = s.split()
        if not parts or not parts[0].isdigit():
            return
        cur = int(parts[0])
        if cur != self.cur and cur < self.n:
            self.cur = cur
            soon = self.src.on_view(cur)
            self.next_fetch[cur] = min(self.next_fetch[cur], time.time())  # on screen now: refresh it soon
            for k, j in enumerate(soon or []):
                if 0 <= j < self.n and j != cur:
                    self.next_fetch[j] = min(self.next_fetch[j], time.time() + 2 + k)
            log.info("on screen: %s", self.src.slots[cur])
        self.have = {}
        nxt = None
        for p in parts[1:]:
            if p.startswith("n") and p[1:].isdigit():
                nxt = int(p[1:]) if int(p[1:]) < self.n else None
            elif p.startswith("c") and p[1:].isdigit():
                self.cap = int(p[1:])
            elif ":" in p:
                a, b = p.split(":", 1)
                try:
                    self.have[int(a)] = int(b, 16)
                except ValueError:
                    pass
        if nxt is not None and nxt != self.next:   # shuffle: the picture the screen goes to next
            self.next_fetch[nxt] = min(self.next_fetch[nxt], time.time() + 1)
            log.info("next on screen: %s", self.src.slots[nxt])
        self.next = nxt
        for j in self.src.on_report(parts[1:]) or []:
            if 0 <= j < self.n:
                self.next_fetch[j] = min(self.next_fetch[j], time.time())
        self.report_at = time.time()

    def wanted(self) -> list[int]:
        """Slots worth holding on the device, most wanted first: on screen, then the one shuffle goes to
        next (when on), then its neighbours."""
        order = self.src.order(self.cur)
        if not order:
            order = [self.cur]
            for d in range(1, self.n):
                for j in ((self.cur + d) % self.n, (self.cur - d) % self.n):
                    if j not in order:
                        order.append(j)
        if self.next is not None and self.next != self.cur:
            order = [self.cur, self.next] + [j for j in order if j not in (self.cur, self.next)]
        return order[: max(1, self.cap - 1)]

    def missing(self) -> int | None:
        now = time.time()
        for i in self.wanted():
            p = self.pics[i]
            if not p or self.have.get(i) == p.id:
                continue
            if i != self.cur and now - self.sent_at.get((i, p.id), 0) < 180:
                continue   # sent recently and dropped since: don't keep pushing a neighbour
            if i != self.cur and self.next_fetch[i] <= now + 3:
                continue   # a fresher copy is about to be fetched: send that one instead of this
            return i
        return None


class PicScreen(Screen):
    """Screen that also follows the firmware's View text sensor (what it shows and holds)."""

    def __init__(self, host: str, name: str, on_view):
        super().__init__(host, f"set_{name}", f"sensecap-{name}")
        self.on_view = on_view
        self.connects = 0   # counts (re)connections, so a caller notices even a quick reconnect

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        key = next((e.key for e in entities if isinstance(e, TextSensorInfo) and e.object_id == "view"), None)

        def on_state(st):
            if isinstance(st, TextSensorState) and st.key == key and not st.missing_state:
                self.on_view(st.state)

        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else f" (no {self.action} action: other firmware?)")
        self.connects += 1
        self.connected.set()


def _chunks(lines: list[str], limit: int = 3000) -> list[str]:
    out, cur, size = [], [], 0
    for ln in lines:
        if cur and size + len(ln) + 1 > limit:
            out.append("\n".join(cur))
            cur, size = [], 0
        cur.append(ln)
        size += len(ln) + 1
    if cur:
        out.append("\n".join(cur))
    return out


async def _send_picture(screen: PicScreen, relay: Relay, i: int) -> bool:
    p = relay.pics[i]
    msgs = relay.picture_messages(i)
    t0 = time.time()
    for m in msgs:
        if i != relay.cur and relay.pics[relay.cur] and relay.have.get(relay.cur) != relay.pics[relay.cur].id:
            log.info("switching to the picture on screen")
            return False
        if not await screen.send(m):
            return False
    relay.sent_at[(i, p.id)] = time.time()
    for _ in range(30):   # the device reports within a frame of finishing
        if relay.have.get(i) == p.id:
            break
        await asyncio.sleep(0.1)
    log.info("sent %s: %d KB in %d messages, %.1f s", relay.src.slots[i], len(p.data) // 1024, len(msgs),
             time.time() - t0)
    return True


async def run(source: Source, args):
    relay = Relay(source)
    screen = None if args.print else PicScreen(args.host, source.name, relay.on_report)
    if screen:
        await screen.start()
    limits = httpx.Limits(max_connections=4)
    async with httpx.AsyncClient(limits=limits, headers={"User-Agent": UA, **source.headers}) as http:
        fetcher = Fetcher(http, source.name)
        if args.once:
            for i in range(relay.n):
                await relay.refresh(fetcher, i)
            _print_once(relay, args)
            return
        clock_at = full_at = 0.0
        sent: dict[str, str] = {}   # caption block -> the text the screen has
        while True:
            now = time.time()
            try:
                await source.tick(fetcher)
            except Exception as exc:
                log.warning("tick: %s", exc)
            due = [i for i in range(relay.n) if relay.next_fetch[i] <= now]
            if due:   # the picture on screen first, then the ones the screen holds, then the rest
                wanted = [j for j in relay.wanted() if j in due]
                batch = (wanted + [j for j in due if j not in wanted])[:FETCH_AT_ONCE]
                if relay.cur in due:   # the picture on screen alone, so a slow camera can't hold it up
                    batch = [relay.cur]
                await asyncio.gather(*(relay.refresh(fetcher, j) for j in batch))
            if screen and screen.service:
                # Only the caption blocks that changed (the header first); all of them every 30 minutes
                # and after a reconnect.
                if not relay.meta_sent or now - full_at > 1800:
                    sent, full_at = {}, now
                blocks = [(k, "\n".join(b)) for k, b in relay.meta_blocks()]
                new = [(k, t) for k, t in blocks if sent.get(k) != t]
                if new and new[0][0] != "head":
                    new.insert(0, blocks[0])
                if new or now - clock_at > 300:
                    lines = [f"clock\t{int(now)}"]
                    for _, t in new:
                        lines += t.split("\n")
                    for m in _chunks(lines):
                        if not await screen.send(m):
                            break
                    else:
                        sent.update(new)
                        relay.meta_sent, clock_at = "sent", now
                i = relay.missing() if now - relay.report_at < 120 else None
                if i is not None:
                    await _send_picture(screen, relay, i)
                    continue
            elif not screen:
                print("----", time.strftime("%H:%M:%S"))
                print("\n".join(relay.meta_lines()))
            if not screen:
                await asyncio.sleep(60)
            else:
                await asyncio.sleep(1)
                if not screen.service:
                    relay.meta_sent = ""


def _print_once(relay: Relay, args):
    print("\n".join(relay.meta_lines()))
    stream = ["\n".join([f"clock\t{int(time.time())}"] + relay.meta_lines())]
    for i, p in enumerate(relay.pics):
        if not p:
            print(f"# slot {i} {relay.src.slots[i]}: no picture")
            continue
        msgs = relay.picture_messages(i)
        stream += msgs
        print(f"# slot {i} {relay.src.slots[i]}: {p.w}x{p.h} at {p.x},{p.y}, {len(p.data)} bytes, id {p.id:08x}, "
              f"{len(msgs)} messages of up to {max(len(m) for m in msgs)} chars")
    if args.save:
        d = Path(args.save)
        d.mkdir(parents=True, exist_ok=True)
        for i, p in enumerate(relay.pics):
            if p:
                preview(p.shown).save(d / f"{relay.src.name}_{i}.png")
        (d / f"{relay.src.name}.txt").write_text("\n====\n".join(stream), encoding="ascii", newline="\n")
        print(f"# saved to {d}")


def run_main(source: Source):
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default=f"sensecap-{source.name}.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="fetch every picture once, print, exit")
    ap.add_argument("--save", help="with --once: write previews and the message stream here")
    args = ap.parse_args()
    if args.once:
        args.print = True
    setup_logging(source.name, console=True)
    try:
        asyncio.run(run(source, args))
    except KeyboardInterrupt:
        pass
