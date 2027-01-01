"""Feeds the Satellite Swarm firmware (satswarm.yaml): the orbit of every satellite in use, and the debris of two break-ups.

Source: CelesTrak's GP data (https://celestrak.org/NORAD/elements/), free and without a key, in CSV:
  active                  every satellite in use, about 17,000
  fengyun-1c-debris, cosmos-2251-debris, iridium-33-debris   what is left of the 2007 missile test and the 2009 collision

CelesTrak's usage policy (https://celestrak.org/usage-policy.php) is strict, and the ISS, Cupola and Outpost firmwares use
the same address, so the rules here are tighter than it asks for:
  - one download of `active` a day at most and the debris every three days, only while this firmware is on the screen;
    CelesTrak's own limit is one per two-hourly update
  - everything is kept on disk (logs/satswarm), with the time of the last try, so a restart asks for nothing
  - any answer but 200 stops every request for a day (six hours for a server error), twice as long each time it happens
    again, up to a week. No redirects are followed
If CelesTrak can't be had and nothing is on disk, the open SatNOGS database (https://db.satnogs.org, CC BY-SA 4.0) gives
about 1,700 satellites.

The screen moves the satellites itself, from the elements brought forward to one common time. Sent to the set_satswarm
action, tab separated:
  t  unix  utc_offset_s                       the clock
  i  status  fetched_unix  source             status: "", "NO DATA" or "LOADING"
  s  id  count  unix                          a new set of orbits follows, all given for this time
  o  id  first  base64                        orbits, 16 bytes each (see pack)
  e  id                                       all orbits are there
  n  id  first  name|name|...                 their names; "~" stands for "STARLINK-"
  h  id  number=note|number=note|...          a few well-known satellites, by their place in the set

Run: uv run python -m sensecap.satswarm [--host sensecap-satswarm.local] [--print] [--once] [--dump FILE] [--offline]
     uv run python -m sensecap.satswarm --make-art     rewrites firmware/satswarm/satswarm.bin and satswarm_font.h
"""
import argparse
import asyncio
import base64
import csv
import io
import json
import logging
import math
import random
import re
import time
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path

import httpx

from . import FIRMWARE, LOGS
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.satswarm")

UA = "SenseCAP-satswarm/1.0 (+https://github.com/ashtonwallen/sensecap-firmware)"
GP = "https://celestrak.org/NORAD/elements/gp.php?GROUP={}&FORMAT=csv"
SATNOGS = "https://db.satnogs.org/api/tle/?format=json"
ACTIVE, DEBRIS = "active", ("fengyun-1c-debris", "cosmos-2251-debris", "iridium-33-debris")
DAY = 86400
EVERY = {ACTIVE: DAY, **{g: 3 * DAY for g in DEBRIS}}
LEAST = {ACTIVE: 5000, **{g: 20 for g in DEBRIS}}      # fewer rows than this is not the real file
PAUSE = 6.0                                             # seconds between two downloads
HOLD, HOLD_SERVER, HOLD_MOST = DAY, 6 * 3600, 7 * DAY   # no requests at all after a refusal
HOLD_NET = 2 * 3600                                     # nor after a connection that failed
STORE = LOGS / "satswarm"

MU = 398600.4418                # km^3/s^2
R_EARTH = 6378.137
MAX_AGE = 30 * DAY              # elements older than this say nothing about where the thing is
MAX_SATS = 24000                # what the screen has room for

# The groups on the screen, each with its colour; the order is the firmware's.
OTHER, STARLINK, INTERNET, JUNK, NAV, GEO, LANDMARK = range(7)
NAV_NAME = re.compile(r"^(NAVSTAR|GPS |GLONASS|COSMOS \d+ \[GLONASS|BEIDOU|GALILEO|GSAT0\d|IRNSS|NVS-|QZS)|\(GALILEO|\(PRN |\[GLONASS\+?\]")
NET_NAME = re.compile(r"^(ONEWEB|KUIPER|AMAZON LEO|QIANFAN|HULIANWANG|GUOWANG)")
LANDMARKS = {25544: "ISS", 48274: "TIANGONG", 20580: "HUBBLE"}     # named on the screen
# The screen shows one of these now and then, with its orbit and this note.
NOTES = {
    25544: "SPACE STATION", 48274: "CHINESE SPACE STATION", 20580: "SPACE TELESCOPE", 25867: "CHANDRA X-RAY TELESCOPE",
    25989: "X-RAY TELESCOPE", 7530: "AMATEUR RADIO, OLDEST AT WORK", 27424: "EARTH OBSERVATION", 49260: "PICTURES OF LAND",
    54234: "WEATHER", 60133: "WEATHER, AMERICAS", 41836: "WEATHER, ASIA", 54743: "WEATHER, EUROPE AND AFRICA",
    43613: "ICE HEIGHT BY LASER", 54754: "WATER HEIGHT BY RADAR", 66514: "SEA LEVEL BY RADAR", 8820: "MIRRORED BALL",
    24876: "GPS, OLDEST AT WORK", 64202: "GPS", 40296: "RUSSIAN ARCTIC RADIO", 39070: "NASA DATA RELAY",
    43476: "EARTH'S GRAVITY", 40482: "EARTH'S MAGNETIC FIELD"}


@dataclass
class Sat:
    """One object, its elements at `epoch` (unix seconds); angles in degrees, n in turns a day."""
    name: str
    number: int
    year: int
    epoch: float
    n: float
    e: float
    i: float
    node: float
    arg: float
    m: float
    ndot: float = 0.0           # turns a day, a day, halved (as in a TLE)
    kind: int = OTHER

    @property
    def a(self) -> float:
        return (MU / (self.n * 2 * math.pi / DAY) ** 2) ** (1 / 3)


# ---- downloads ----------------------------------------------------------------------------------------------------
class Store:
    """The files on disk and when the next request may go out. Every path out of a failure is a longer wait."""

    def __init__(self, folder: Path = STORE):
        self.folder = folder
        try:
            self.state = json.loads((folder / "state.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            self.state = {}
        if not isinstance(self.state, dict):
            self.state = {}

    def _save(self):
        self.folder.mkdir(parents=True, exist_ok=True)
        tmp = self.folder / "state.tmp"
        tmp.write_text(json.dumps(self.state, indent=1), encoding="utf-8")
        tmp.replace(self.folder / "state.json")

    def text(self, key: str) -> str:
        try:
            return (self.folder / f"{key}.csv").read_text(encoding="utf-8")
        except OSError:
            return ""

    def got(self, key: str) -> float:
        """When the file came in; by the file's own date should the notes be lost, so that alone never asks anew."""
        try:
            written = (self.folder / f"{key}.csv").stat().st_mtime
        except OSError:
            return 0.0
        return float(self.state.get("got", {}).get(key, written))

    def held(self, now: float) -> bool:
        """True while no request may be sent. A clock that has jumped back doesn't shorten the wait to nothing."""
        return now < self.state.get("hold_until", 0)

    def due(self, key: str, now: float) -> bool:
        tried = self.state.get("tried", {}).get(key, 0)
        return not self.held(now) and now - max(self.got(key), tried) >= EVERY[key]

    def trying(self, key: str, now: float):
        """Noted before the request goes out, so that a crash in the middle counts as a try."""
        self.state.setdefault("tried", {})[key] = now
        self._save()

    def accept(self, key: str, text: str, now: float):
        self.folder.mkdir(parents=True, exist_ok=True)
        tmp = self.folder / f"{key}.tmp"
        tmp.write_text(text, encoding="utf-8", newline="\n")
        tmp.replace(self.folder / f"{key}.csv")
        self.state.setdefault("got", {})[key] = now
        self.state.update(fails=0, hold_until=0, why="")
        self._save()

    def refuse(self, why: str, hold: float, now: float):
        fails = int(self.state.get("fails", 0))
        wait = min(HOLD_MOST, hold * 2 ** min(fails, 10))
        self.state.update(fails=fails + 1, hold_until=now + wait, why=why)
        self._save()
        log.warning("CelesTrak: %s. No requests for %.0f h; the orbits on disk stay in use.", why, wait / 3600)


def looks_right(key: str, text: str) -> bool:
    return text.startswith("OBJECT_NAME,") and text.count("\n") >= LEAST[key]


async def refresh(http: httpx.AsyncClient, store: Store, now=time.time, pause: float = PAUSE) -> bool:
    """Downloads what is due, one file after the other, and stops at the first answer that isn't a good one."""
    new = False
    for key in (ACTIVE, *DEBRIS):
        if not store.due(key, now()):
            continue
        if new:
            await asyncio.sleep(pause)
        store.trying(key, now())
        try:
            r = await http.get(GP.format(key), headers={"User-Agent": UA}, timeout=90, follow_redirects=False)
        except httpx.HTTPError as exc:
            store.refuse(f"no connection ({type(exc).__name__})", HOLD_NET, now())
            return new
        if r.status_code != 200:
            said = clean(re.sub(r"<[^>]*>", " ", r.text), 160)
            store.refuse(f"HTTP {r.status_code} for {key}: {said}", HOLD_SERVER if r.status_code >= 500 else HOLD, now())
            return new
        if not looks_right(key, r.text):
            store.refuse(f"unexpected answer for {key}: {clean(r.text, 120)!r}", HOLD, now())
            return new
        store.accept(key, r.text, now())
        log.info("downloaded %s: %d rows", key, r.text.count("\n") - 1)
        new = True
    return new


# ---- reading ------------------------------------------------------------------------------------------------------
def unix(iso: str) -> float:
    return datetime.fromisoformat(iso).replace(tzinfo=timezone.utc).timestamp()


def launch_year(object_id: str) -> int:
    m = re.match(r"(\d{4})-\d{3}", object_id or "")
    return int(m.group(1)) if m and 1957 <= int(m.group(1)) <= 2200 else 0


def kind_of(s: Sat, debris: bool = False) -> int:
    name = s.name.upper()
    if debris:
        return JUNK
    if s.number in LANDMARKS:
        return LANDMARK
    if name.startswith("STARLINK"):
        return STARLINK
    if NET_NAME.search(name):
        return INTERNET
    if NAV_NAME.search(name):
        return NAV
    if 0.9 < s.n < 1.1 and s.e < 0.05 and s.i < 20:
        return GEO
    return OTHER


def parse_csv(text: str, debris: bool = False) -> list[Sat]:
    """CelesTrak's CSV. A row that can't be right is left out."""
    out = []
    for row in csv.DictReader(io.StringIO(text)):
        try:
            s = Sat(clean(row["OBJECT_NAME"], 26), int(row["NORAD_CAT_ID"]), launch_year(row["OBJECT_ID"]), unix(row["EPOCH"]),
                    float(row["MEAN_MOTION"]), float(row["ECCENTRICITY"]), float(row["INCLINATION"]),
                    float(row["RA_OF_ASC_NODE"]), float(row["ARG_OF_PERICENTER"]), float(row["MEAN_ANOMALY"]),
                    float(row["MEAN_MOTION_DOT"] or 0))
        except (KeyError, TypeError, ValueError):
            continue
        if 0.01 < s.n < 18 and 0 <= s.e < 0.98 and 0 <= s.i <= 180 and all(map(math.isfinite, (s.node, s.arg, s.m))):
            s.kind = kind_of(s, debris)
            out.append(s)
    return out


def parse_satnogs(rows: list) -> list[Sat]:
    """SatNOGS gives the older two-line form."""
    from sgp4.api import Satrec
    out = []
    for x in rows if isinstance(rows, list) else []:
        try:
            r = Satrec.twoline2rv(x["tle1"].strip(), x["tle2"].strip())
            name = clean(str(x.get("tle0") or ""), 26).removeprefix("0 ")
            yy = int(r.intldesg[:2])
            s = Sat(name, r.satnum, yy + (1900 if yy >= 57 else 2000), (r.jdsatepoch - 2440587.5 + r.jdsatepochF) * DAY,
                    r.no_kozai * 1440 / (2 * math.pi), r.ecco, *(math.degrees(v) for v in (r.inclo, r.nodeo, r.argpo, r.mo)),
                    r.ndot * 1440 * 1440 / (2 * math.pi))
        except (KeyError, TypeError, ValueError, AttributeError):
            continue
        if 0.01 < s.n < 18 and s.e < 0.98:
            s.kind = kind_of(s)
            out.append(s)
    return out


# ---- orbits -------------------------------------------------------------------------------------------------------
def drift(s: Sat) -> tuple[float, float]:
    """Degrees a day that the orbit's plane turns and its low point moves, from the Earth's bulge (J2)."""
    k = 1.5 * 1.08262668e-3 * (R_EARTH / (s.a * (1 - s.e ** 2))) ** 2 * s.n * 360
    c = math.cos(math.radians(s.i))
    return -k * c, k * (2 - 2.5 * (1 - c * c))


def bring_to(s: Sat, t: float) -> Sat | None:
    """The same orbit, its elements given for time t; None once it has come down or is too old to say."""
    d = (t - s.epoch) / DAY
    if abs(d) * DAY > MAX_AGE:
        return None
    slow = max(-0.02, min(0.02, s.ndot))        # drag in the last days of an orbit is no straight line: keep it in bounds
    n = s.n + 2 * slow * d
    node, arg = drift(s)
    b = Sat(s.name, s.number, s.year, t, n, s.e, s.i, (s.node + node * d) % 360, (s.arg + arg * d) % 360,
            (s.m + 360 * (s.n * d + slow * d * d)) % 360, s.ndot, s.kind)
    if n <= 0 or b.a * (1 - b.e) < R_EARTH + 110:
        return None
    return b


def prepare(sats: list[Sat], t: float) -> list[Sat]:
    """Brought to one time and shuffled, the few that matter most first: the sky then fills evenly as they arrive."""
    seen, out = set(), []
    for s in sats:
        if s.number in seen or (b := bring_to(s, t)) is None:
            continue
        seen.add(s.number)
        b.name = LANDMARKS.get(s.number, b.name)
        out.append(b)
    # Ships and modules docked to a station would be dots on top of it.
    homes = [s for s in out if s.kind == LANDMARK]
    out = [s for s in out if s.kind == LANDMARK or not any(together(s, h) for h in homes)]
    random.Random(7).shuffle(out)
    out.sort(key=lambda s: {LANDMARK: 0, NAV: 1, GEO: 1, JUNK: 3}.get(s.kind, 2))
    return out[:MAX_SATS]


def together(a: Sat, b: Sat) -> bool:
    def apart(x, y):
        return abs((x - y + 180) % 360 - 180)
    return abs(a.n - b.n) < 0.0005 and abs(a.i - b.i) < 0.02 and apart(a.node, b.node) < 0.1 \
        and apart(a.arg + a.m, b.arg + b.m) < 0.5


def pack(s: Sat) -> bytes:
    """16 bytes: inclination (65536 = 180 degrees), node, argument of perigee (65536 = a turn), mean anomaly (2^24 = a
    turn), turns a day (2^24 = 20), eccentricity (65536 = 1), kind, launch year - 1957 (255 unknown)."""
    def turn(deg, bits):
        return int(round(deg / 360 * (1 << bits))) % (1 << bits)
    year = s.year - 1957 if 1957 <= s.year < 1957 + 255 else 255
    return (min(65535, int(round(s.i / 180 * 65536))).to_bytes(2, "little") + turn(s.node, 16).to_bytes(2, "little")
            + turn(s.arg, 16).to_bytes(2, "little") + turn(s.m, 24).to_bytes(3, "little")
            + int(round(s.n / 20 * (1 << 24))).to_bytes(3, "little")
            + min(65535, int(round(s.e * 65536))).to_bytes(2, "little") + bytes((s.kind, year)))


def short_name(s: Sat) -> str:
    name = re.sub(r" DEB$", " DEBRIS", s.name.replace("|", "/").replace("~", "-"))
    return name.replace("STARLINK-", "~", 1).strip() or str(s.number)


ORBITS, NAMES = 384, 700        # in one message: 8 KB of orbits. The screen needs the room twice over in its small RAM


def messages(sats: list[Sat], t: float, ident: int) -> list[str]:
    out = [f"s\t{ident}\t{len(sats)}\t{int(t)}"]
    for k in range(0, len(sats), ORBITS):
        out.append(f"o\t{ident}\t{k}\t" + base64.b64encode(b"".join(map(pack, sats[k:k + ORBITS]))).decode())
    out.append(f"e\t{ident}")
    for k in range(0, len(sats), NAMES):
        out.append(f"n\t{ident}\t{k}\t" + "|".join(map(short_name, sats[k:k + NAMES])))
    known = [f"{i}={NOTES[s.number]}" for i, s in enumerate(sats) if s.number in NOTES]
    return [*out, f"h\t{ident}\t" + "|".join(known)] if known else out


class Feed:
    def __init__(self, store: Store):
        self.store = store
        self.sats: list[Sat] = []
        self.fetched, self.source = 0.0, ""

    def read(self):
        rows = parse_csv(self.store.text(ACTIVE))
        if rows:
            self.fetched, self.source = self.store.got(ACTIVE), "CELESTRAK"
            for g in DEBRIS:
                rows += parse_csv(self.store.text(g), debris=True)
            self.sats = rows

    async def fallback(self, http: httpx.AsyncClient, now: float):
        """SatNOGS, asked once a day at most, and only when there is nothing from CelesTrak."""
        path = self.store.folder / "satnogs.json"
        try:
            if now - self.store.state.get("tried", {}).get("satnogs", 0) > DAY:
                self.store.trying("satnogs", now)
                r = await http.get(SATNOGS, headers={"User-Agent": UA}, timeout=60)
                r.raise_for_status()
                rows = r.json()
                if parse_satnogs(rows):
                    path.write_text(json.dumps(rows), encoding="utf-8")
            self.sats = parse_satnogs(json.loads(path.read_text(encoding="utf-8")))
            self.fetched, self.source = path.stat().st_mtime, "SATNOGS"
            log.info("SatNOGS: %d satellites", len(self.sats))
        except (httpx.HTTPError, OSError, ValueError) as exc:
            log.warning("SatNOGS failed: %s", exc)

    def head(self, now: float, loading: bool = False) -> str:
        offset = datetime.now().astimezone().utcoffset()
        status = "" if self.sats else "LOADING" if loading else "NO DATA"
        return (f"t\t{now:.1f}\t{int(offset.total_seconds()) if offset else 0}\n"
                f"i\t{status}\t{int(self.fetched)}\t{self.source}")


async def run(args):
    store = Store()
    feed = Feed(store)
    feed.read()
    screen = None if args.print else Screen(args.host, "set_satswarm", "sensecap-satswarm")
    if screen:
        await screen.start()
    service, sent_at, ident, asked = None, 0.0, int(time.time()) % 1000, 0.0
    async with httpx.AsyncClient() as http:
        while True:
            now = time.time()
            on_screen = bool(screen and screen.service)
            if on_screen and screen.service is not service:
                service, sent_at = screen.service, 0.0
                await screen.send(feed.head(now, loading=True))
            # Only while the picture is on the screen or someone asks for it here: data nobody looks at isn't fetched.
            if not args.offline and (on_screen or args.print) and now - asked > 600:
                asked = now
                if not feed.sats or any(store.due(k, now) for k in EVERY):
                    if feed.sats and on_screen and not sent_at:
                        pass                            # first show what is on disk; the download comes after
                    else:
                        if await refresh(http, store):
                            feed.read()
                            sent_at = 0.0
                        if not feed.sats:
                            await feed.fallback(http, now)
            if args.print:
                t = time.time()
                sats = prepare(feed.sats, t)
                lines = [*feed.head(t).split("\n"), *messages(sats, t, ident)]
                for ln in lines:
                    print(ln if len(ln) < 120 else f"{ln[:120]}...   [{len(ln)} chars]")
                if args.dump:
                    Path(args.dump).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
                if args.once:
                    return
            elif on_screen:
                ok = await screen.send(feed.head(time.time()))
                if ok and feed.sats and time.time() - sent_at > 12 * 3600:
                    t, ident = time.time(), ident % 999 + 1
                    sats = prepare(feed.sats, t)
                    for ln in messages(sats, t, ident):
                        ok = ok and await screen.send(ln)
                        await asyncio.sleep(0.07)       # leaves the screen room to draw
                    if ok:
                        sent_at = time.time()
                        log.info("sent %d orbits, %.1f h old", len(sats), (t - feed.fetched) / 3600)
                        asked = 0.0
            for _ in range(60):                         # a new connection is served at once
                await asyncio.sleep(1)
                if screen and screen.service and screen.service is not service:
                    break


# ---- files made once -----------------------------------------------------------------------------------------------
GIBS = ("https://gibs.earthdata.nasa.gov/wms/epsg4326/best/wms.cgi?SERVICE=WMS&REQUEST=GetMap&VERSION=1.3.0&CRS=EPSG:4326"
        "&STYLES=&BBOX=-90,-180,90,180&WIDTH=4096&HEIGHT=2048&FORMAT=image/png&LAYERS=")
FONT_CHARS = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:+-/%*()&#'"     # * is drawn as a degree sign
FONTS = [("BIG", 30, 700), ("MID", 23, 600), ("SMALL", 18, 600)]
SIZES = [(1024, 512), (512, 256), (256, 128)]                           # the globe in three sizes, for near and far
SEAS = 40                                                               # colours of the palette kept for water


def nasa_map(layer: str):
    import numpy as np
    from PIL import Image
    path = STORE / "art" / f"{layer}.png"
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        r = httpx.get(GIBS + layer, headers={"User-Agent": UA}, timeout=120)
        r.raise_for_status()
        path.write_bytes(r.content)
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)


def make_art():
    """firmware/satswarm/satswarm.bin: a palette, then the Earth by day (a colour number) and by night (light of the
    cities) as byte pairs, in three sizes. firmware/satswarm_font.h: the lettering."""
    import numpy as np
    from PIL import Image, ImageDraw, ImageFont

    def shrink(a, size):
        return np.asarray(Image.fromarray(a.astype(np.float32)).resize(size, Image.Resampling.BOX))
    deep, plain, night = map(nasa_map, ("BlueMarble_ShadedRelief_Bathymetry", "BlueMarble_NextGeneration", "VIIRS_Black_Marble"))
    sea = np.clip(1 - np.abs(plain - np.array([2, 5, 20])).sum(-1) / 36, 0, 1)      # that map's colour for deep water
    sea = np.maximum(sea, np.clip((deep[..., 2] - np.maximum(deep[..., 0], deep[..., 1]) - 18) / 14, 0, 1))    # and shallow
    water = deep * np.array([0.5, 0.85, 1.0]) + np.array([7, 30, 62])
    land = np.clip(plain * 0.92 + 8, 0, 235)
    # The map's own purple land is no light: cities are what is left above it.
    lamps = np.clip(night[..., 0] - 0.9 * night[..., 2] - 6, 0, None)
    layers = []
    for size in SIZES:
        s = shrink(sea, size)
        # colours are averaged within land and within water, so coasts stay crisp
        w = np.stack([shrink(water[..., k] * sea, size) for k in range(3)], -1) / np.maximum(s, 1e-3)[..., None]
        g = np.stack([shrink(land[..., k] * (1 - sea), size) for k in range(3)], -1) / np.maximum(1 - s, 1e-3)[..., None]
        light = 255 * (1 - np.exp(-shrink(lamps, size) / 34))
        layers.append((s > 0.5, np.clip(w, 0, 255), np.clip(g, 0, 255), np.clip(light, 0, 255).astype(np.uint8)))

    def palette(pixels, n):
        im = Image.fromarray(pixels.astype(np.uint8).reshape(-1, 1, 3))
        p = im.quantize(n, method=Image.Quantize.MEDIANCUT, kmeans=3)
        return np.array(p.getpalette()[:n * 3], np.uint8).reshape(-1, 3)
    wet, w, g, _ = layers[0]
    pal = np.concatenate([palette(w[wet], SEAS), palette(g[~wet], 256 - SEAS)])
    out = [pal.tobytes()]

    def nearest(colours, table):
        seen, back = np.unique(colours.astype(np.uint8).reshape(-1, 3), axis=0, return_inverse=True)
        best = np.concatenate([((c[:, None].astype(int) - table[None].astype(int)) ** 2).sum(-1).argmin(1)
                               for c in np.array_split(seen, max(1, len(seen) // 2000))])
        return best[back.ravel()].reshape(colours.shape[:2])
    for wet, w, g, light in layers:
        number = np.where(wet, nearest(w, pal[:SEAS]), SEAS + nearest(g, pal[SEAS:]))
        out.append(np.stack([number.astype(np.uint8), light], -1).tobytes())
    folder = FIRMWARE / "satswarm"
    folder.mkdir(exist_ok=True)
    (folder / "satswarm.bin").write_bytes(b"".join(out))
    print("satswarm.bin:", sum(map(len, out)), "bytes")

    def rows(values, per):
        return "\n".join("  " + ",".join(str(v) for v in values[i:i + per]) + "," for i in range(0, len(values), per))
    text = ["// Made by: python -m sensecap.satswarm --make-art",
            "// The Inter typeface (SIL Open Font License 1.1), 4 bits a pixel, a row starting on a new byte.",
            "#pragma once", "#include <cstdint>", "namespace satswarm {",
            "struct Glyph {\n  uint16_t at;\n  uint8_t w, h;\n  int8_t x, y;\n  uint8_t step;\n};",
            f'static const char CHARS[] = "{FONT_CHARS}";', f"static const int SEAS = {SEAS};  // palette colours that are water"]
    for name, size, weight in FONTS:
        font = ImageFont.truetype(str(FIRMWARE / f".esphome/font/Inter@{weight}@False@v1.ttf"), size)
        glyphs, data = [], []
        for ch in FONT_CHARS:
            code, ch = ch, "\u00b0" if ch == "*" else ch
            x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")
            w, h = (max(0, x1 - x0), max(0, y1 - y0)) if ch != " " else (0, 0)
            im = Image.new("L", (w + 1, h or 1))
            ImageDraw.Draw(im).text((-x0, -y0), ch, fill=255, font=font, anchor="ls")
            a = (np.asarray(im)[:h, :w].astype(int) * 15 + 127) // 255
            step = round(font.getlength("0" if code.isdigit() else ch))     # figures of one width don't jiggle
            x0 += round((step - font.getlength(ch)) / 2)
            glyphs.append(f"{{{len(data)},{w},{h},{x0 if ch != ' ' else 0},{y0 if ch != ' ' else 0},{step}}}")
            for r in a:
                r = list(r) + [0] * (w % 2)
                data += [int(r[i]) << 4 | int(r[i + 1]) for i in range(0, len(r), 2)]
        text.append(f"static const uint8_t BITS_{name}[] = {{\n{rows(data, 32)}\n}};")
        text.append(f"static const Glyph FONT_{name}[] = {{\n{rows(glyphs, 6)}\n}};")
    text.append("}  // namespace satswarm")
    (FIRMWARE / "satswarm_font.h").write_text("\n".join(text) + "\n", encoding="utf-8", newline="\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-satswarm.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--dump", help="with --print: also write every full line to this file")
    ap.add_argument("--offline", action="store_true", help="download nothing, use what is on disk")
    ap.add_argument("--make-art", action="store_true", help="rewrite firmware/satswarm/satswarm.bin and satswarm_font.h")
    args = ap.parse_args()
    if args.make_art:
        return make_art()
    setup_logging("satswarm", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
