"""Feeds the Polar Vortex firmware (polarvortex.yaml): the wind and temperature high over the pole, now and through
the 16-day forecast.

Sources (free, no key):
- NOAA's GFS forecast, 1 degree files, from NOAA's open data bucket on AWS (noaa-gfs-bdp-pds). Only the wanted fields
  are fetched, as byte ranges found in each file's .idx list: temperature and the two wind components at 10, 50 and
  250 hPa, every 6 hours to 384 hours. That is about 455 small requests and 35 MB a run, and two runs a day are used
  (00 and 12 UTC). The fields are GRIB2 with complex packing and second-order differences; decode() reads just that.
- NASA Ozone Watch's daily mean wind at 60 degrees (MERRA-2, and GEOS FP for the latest weeks): the days before today
  on the graph, once or twice a day.
- data/polarvortex_clim.json: the usual range of that wind for each day of the year, 1979 to 2025, from the same NASA
  files (made with --make-clim). STRONG is the top 30% of years for the date, WEAK the bottom 30%.

Everything is turned here into what the screen draws: for each pole, level and 6-hour step a 41 x 41 grid (a node
every 12 pixels) with the stream speed in pixels a second across and down, and the temperature. The projection is
azimuthal equidistant around the pole, K pixels a degree. Stream speed grows a little slower than the wind itself
(POWER), so quiet air still moves and the jet stays readable.

Lines sent to the firmware's set_polarvortex action (tab-separated). A data set is pole * 3 + level: poles north and
south, levels 10, 50 and 250 hPa. Winds are mph, blown from the west when positive.
  run    base  steps            base: unix time of step 0; steps are 6 hours apart
  now    tenths                 tenths of an hour since step 0
  days   hours  label;label     local dates, and the hours from step 0 to the first midnight between them
  f      set  step  base64      vx + 128, vy + 128, temperature 0..255: three grids, one after the other
  wind   set  v,v,...  codes    mean wind round 60 degrees at every step, and a state letter for each:
                                S strong, A average, W weak, R reversed in winter, F reversed at the
                                turn of the seasons, E easterly as usual in summer, - none
  max    set  v,v,...           fastest wind on the picture at every step
  past   set  v,v,...           the same mean wind on the PAST days before step 0, oldest first ("x": missing)
  band   set  lo:hi,...         usual range (10 to 90% of years) for each day from PAST days before step 0
  note   set  text              when the wind is forecast to reverse or recover
  info   status  text           OK, OLD, WAITING or NO DATA, and which forecast run this is
The screen's View text sensor reports the data set on screen ("v<set>"), which is sent first.

Run: uv run python -m sensecap.polarvortex [--host sensecap-polarvortex.local] [--print] [--once] [--dump FILE]
     uv run python -m sensecap.polarvortex --print --cycle 2023021000 --dump FILE   (a past run, for previews)
     uv run python -m sensecap.polarvortex --make-clim   (rewrites data/polarvortex_clim.json)
     uv run python -m sensecap.polarvortex --make-art    (rewrites firmware/polarvortex_art.h: coastlines, lettering)
"""
import argparse
import asyncio
import base64
import calendar
import datetime as dt
import json
import logging
import math
import struct
import time
from pathlib import Path

import httpx
import numpy as np

from . import FIRMWARE, LOGS
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.polarvortex")

UA = {"User-Agent": "sensecap-polarvortex/1.0 (+https://github.com/ashtonwallen/sensecap-firmware)"}
GFS = "https://noaa-gfs-bdp-pds.s3.amazonaws.com/gfs.{0:%Y%m%d}/{0:%H}/atmos/gfs.t{0:%H}z.pgrb2.1p00.f{1:03d}"
OZONE_WATCH = "https://ozonewatch.gsfc.nasa.gov/meteorology/figures/merra2/wind/u60{0}_{1}_{2}_merra2.txt"
CACHE = LOGS / "polarvortex_run.npz"
PAST_CACHE = LOGS / "polarvortex_past.json"
CLIM = Path(__file__).parent / "data" / "polarvortex_clim.json"

LEVELS = [10, 50, 250]                                  # hPa
TEMPS = [(-90.0, -10.0), (-90.0, -40.0), (-75.0, -35.0)]  # Celsius at the two ends of the colours, per level
NSETS = 2 * len(LEVELS)
STEP_H, NSTEPS = 6, 65
PAST = 10                                               # days before step 0 on the graph
MPH = 2.23694

W, CELL = 480, 12
GN = W // CELL + 1
K = 4.4                                                 # pixels a degree from the pole
DOWN = [-80.0, 180.0]                                   # the longitude pointing down, per pole
GAIN, POWER = 6.4, 0.6                                  # stream speed = GAIN * (m/s) ** POWER pixels a second

CYCLE_H = 12                                            # the runs used
MSG_STEPS = 4                                           # field lines in one message (about 27 KB)
CHECK_S = 20 * 60                                       # how often to look for a newer run
PAST_S = 12 * 3600
OLD_S = 36 * 3600                                       # a run older than this is marked OLD


# ---- GRIB2 -------------------------------------------------------------------------------------------------------
def _bits(raw: np.ndarray, start: np.ndarray, width: np.ndarray) -> np.ndarray:
    """The unsigned numbers of `width` bits (0 to 25) starting at bit `start` of a byte array."""
    b = np.concatenate([raw, np.zeros(8, np.uint8)]).astype(np.uint32)
    i = start >> 3
    w = b[i] << 24 | b[i + 1] << 16 | b[i + 2] << 8 | b[i + 3]
    width = np.asarray(width)
    v = (w << (start & 7).astype(np.uint32)) >> (32 - np.maximum(width, 1)).astype(np.uint32)
    return np.where(width == 0, 0, v).astype(np.int64)


def _signed(b: bytes) -> int:
    """GRIB's signed numbers: the top bit is the sign."""
    v = int.from_bytes(b, "big")
    top = 1 << (8 * len(b) - 1)
    return -(v & (top - 1)) if v & top else v


def decode(msg: bytes) -> np.ndarray:
    """One GRIB2 message on a regular latitude-longitude grid, rows from north to south, columns from 0 E."""
    if msg[:4] != b"GRIB" or len(msg) < struct.unpack(">Q", msg[8:16])[0]:
        raise ValueError("not a whole GRIB message")
    sec, i = {}, 16
    while msg[i:i + 4] != b"7777":
        n = struct.unpack(">I", msg[i:i + 4])[0]
        if n < 5 or i + n > len(msg):
            raise ValueError("broken GRIB section")
        sec[msg[i + 4]] = msg[i:i + n]
        i += n
    g, p, d = sec[3], sec[5], sec[7][5:]
    if struct.unpack(">H", g[12:14])[0] != 0 or g[71] != 0:
        raise ValueError("unexpected grid")
    if sec[6][5] != 255:
        raise ValueError("unexpected bitmap")
    ni, nj = struct.unpack(">II", g[30:38])
    npts, tmpl = struct.unpack(">IH", p[5:11])
    if tmpl != 3 or npts != ni * nj:
        raise ValueError(f"unexpected packing {tmpl}")
    ref, e, dec = struct.unpack(">f", p[11:15])[0], _signed(p[15:17]), _signed(p[17:19])
    nbits, missing = p[19], p[22]
    ng, wref, wbits, lref, linc, last, lbits, order, octets = struct.unpack(">IBBIBIBBB", p[31:49])
    if missing or order not in (1, 2):
        raise ValueError("unexpected packing options")
    first = [_signed(d[k * octets:(k + 1) * octets]) for k in range(order + 1)]  # the first values, then the offset
    raw, at = np.frombuffer(d, np.uint8), (order + 1) * octets * 8
    k = np.arange(ng, dtype=np.int64)

    def table(bits):
        nonlocal at
        v = _bits(raw, at + k * bits, np.full(ng, bits))
        at = (at + ng * bits + 7) // 8 * 8
        return v
    refs = table(nbits)
    widths = wref + table(wbits)
    lengths = lref + linc * table(lbits)
    lengths[-1] = last
    if lengths.sum() != npts:
        raise ValueError("group lengths don't add up")
    width = np.repeat(widths, lengths)
    ends = np.cumsum(width)
    v = _bits(raw, at + ends - width, width) + np.repeat(refs, lengths) + first[-1]
    if order == 1:
        v[0] = first[0]
    else:
        v[0], v[1] = first[0], first[1] - first[0]
        v[1:] = np.cumsum(v[1:])
    v = np.cumsum(v)
    return ((ref + v * 2.0 ** e) / 10.0 ** dec).reshape(nj, ni).astype(np.float32)


def split_messages(blob: bytes) -> list[bytes]:
    out, i = [], 0
    while i + 16 <= len(blob):
        n = struct.unpack(">Q", blob[i + 8:i + 16])[0]
        out.append(blob[i:i + n])
        i += max(n, 16)
    return out


def ranges(idx: str) -> dict[int, list[tuple[int, int]]]:
    """Byte ranges per level from a file's .idx list: one for the temperature, one for the two winds together."""
    rows = [ln.split(":") for ln in idx.splitlines() if ln.count(":") >= 5]
    at = {(r[3], r[4]): (int(r[1]), int(rows[i + 1][1]) - 1 if i + 1 < len(rows) else None) for i, r in enumerate(rows)}
    out = {}
    for lev in LEVELS:
        t, u, v = (at.get((name, f"{lev} mb")) for name in ("TMP", "UGRD", "VGRD"))
        if not (t and u and v) or v[0] != u[1] + 1 or t[1] is None or v[1] is None:
            raise ValueError(f"{lev} hPa fields missing from the file list")
        out[lev] = [t, (u[0], v[1])]
    return out


# ---- from the globe to the screen ----------------------------------------------------------------------------------
def to_screen(lat, lon, pole: int):
    """Pixels from latitude and longitude. Seen from above either pole; the south has Greenwich at the top."""
    a = np.radians(np.asarray(lon) - DOWN[pole])
    r = (90.0 - np.abs(lat) if pole == 0 else 90.0 + np.asarray(lat)) * K
    return W / 2 + (1 if pole == 0 else -1) * r * np.sin(a), W / 2 + r * np.cos(a)


def to_globe(x, y, pole: int):
    dx, dy = np.asarray(x, float) - W / 2, np.asarray(y, float) - W / 2
    r = np.hypot(dx, dy) / K
    lon = np.degrees(np.arctan2(dx if pole == 0 else -dx, dy)) + DOWN[pole]
    return (90.0 - r) * (1 if pole == 0 else -1), (lon + 180) % 360 - 180


class Sampler:
    """Averages a global 1 degree field over the patch around each node, and turns winds into motion on the screen."""
    OFF = np.array([-4.0, 0.0, 4.0])
    WEIGHT = np.array([1.0, 2.0, 1.0]) / 4

    def __init__(self, pole: int):
        self.pole = pole
        n = np.arange(GN) * CELL
        x = (n[None, :, None, None] + self.OFF[None, None, None, :])
        y = (n[:, None, None, None] + self.OFF[None, None, :, None])
        self.w = self.WEIGHT[:, None] * self.WEIGHT[None, :]
        x, y = np.broadcast_arrays(x, y)
        lat, lon = to_globe(x, y, pole)
        fy, fx = np.clip(90 - lat, 0, 179.999), lon % 360
        self.j, self.i = fy.astype(int), fx.astype(int) % 360
        self.ty, self.tx = fy - np.floor(fy), fx - np.floor(fx)
        a = np.radians(lon - DOWN[pole])
        # Unit vectors on the screen for east and for north. Away from the pole the projection stretches east.
        c = np.radians(np.maximum(90 - np.abs(lat) if pole == 0 else 90 + lat, 0.01))
        stretch = (1 if pole == 0 else -1) * c / np.sin(c), c / np.sin(c)
        self.ex, self.ey = stretch[0] * np.cos(a), -stretch[1] * np.sin(a)
        self.nx, self.ny = -np.sin(a), -np.cos(a)
        if pole:
            self.nx, self.ny = -np.sin(a), np.cos(a)

    def pick(self, f: np.ndarray) -> np.ndarray:
        j, i, i2 = self.j, self.i, (self.i + 1) % 360
        top = f[j, i] * (1 - self.tx) + f[j, i2] * self.tx
        bot = f[j + 1, i] * (1 - self.tx) + f[j + 1, i2] * self.tx
        return top * (1 - self.ty) + bot * self.ty

    def grids(self, u: np.ndarray, v: np.ndarray, t: np.ndarray, level: int) -> np.ndarray:
        """uint8 [3][GN][GN]: speed across and down (+128) and temperature, for one of LEVELS (by index)."""
        pu, pv = self.pick(u), self.pick(v)
        vx = ((pu * self.ex + pv * self.nx) * self.w).sum(axis=(2, 3))
        vy = ((pu * self.ey + pv * self.ny) * self.w).sum(axis=(2, 3))
        sp = np.maximum(np.hypot(vx, vy), 0.1)
        k = GAIN * sp ** (POWER - 1)
        lo, hi = TEMPS[level]
        tc = (self.pick(t) * self.w).sum(axis=(2, 3)) - 273.15
        out = np.stack([np.clip(np.rint(vx * k), -127, 127) + 128, np.clip(np.rint(vy * k), -127, 127) + 128,
                        np.clip(np.rint((tc - lo) / (hi - lo) * 255), 0, 255)])
        return out.astype(np.uint8)


_samplers: dict[int, Sampler] = {}


def sampler(pole: int) -> Sampler:
    if pole not in _samplers:
        _samplers[pole] = Sampler(pole)
    return _samplers[pole]


def mean60(u: np.ndarray, pole: int) -> float:
    return float(u[30 if pole == 0 else 150].mean()) * MPH


def fastest(u: np.ndarray, v: np.ndarray, pole: int) -> float:
    """The fastest wind inside the circle that fits the screen, mph."""
    n = int(90 - W / 2 / K)                       # its latitude
    rows = slice(0, 90 - n + 1) if pole == 0 else slice(90 + n, 181)
    return float(np.hypot(u[rows], v[rows]).max()) * MPH


# ---- one forecast run ------------------------------------------------------------------------------------------------
class Run:
    """A forecast run cut down to the screen's grids; filled step by step while it loads."""

    def __init__(self, cycle: int):
        self.cycle = cycle                                   # unix time of step 0
        self.ok = np.zeros(NSTEPS, bool)
        self.grids = np.zeros((NSETS, NSTEPS, 3, GN, GN), np.uint8)
        self.u60 = np.zeros((NSETS, NSTEPS), np.float32)
        self.top = np.zeros((NSETS, NSTEPS), np.float32)

    def put(self, step: int, level: int, u, v, t):
        for pole in (0, 1):
            s = pole * len(LEVELS) + level
            self.grids[s, step] = sampler(pole).grids(u, v, t, level)
            self.u60[s, step] = mean60(u, pole)
            self.top[s, step] = fastest(u, v, pole)

    def save(self, path: Path = CACHE):
        path.parent.mkdir(exist_ok=True)
        tmp = path.with_name(path.stem + "_new.npz")
        np.savez_compressed(tmp, cycle=self.cycle, ok=self.ok, grids=self.grids, u60=self.u60, top=self.top,
                            layout=np.array([K, GAIN, POWER, *DOWN]))
        tmp.replace(path)

    @classmethod
    def load(cls, path: Path = CACHE) -> "Run | None":
        try:
            with np.load(path) as z:
                r = cls(int(z["cycle"]))
                if not np.allclose(z["layout"], [K, GAIN, POWER, *DOWN]) or z["grids"].shape != r.grids.shape:
                    return None
                r.ok, r.grids, r.u60, r.top = z["ok"], z["grids"], z["u60"], z["top"]
                return r
        except (OSError, ValueError, KeyError, EOFError):
            return None

    def now(self, t: float | None = None) -> float:
        """Hours since step 0."""
        return ((time.time() if t is None else t) - self.cycle) / 3600

    def usable(self, t: float | None = None) -> bool:
        """True while it still reaches a few days ahead."""
        return 0 <= self.now(t) < (NSTEPS - 1) * STEP_H - 72 and bool(self.ok.any())


async def _get(http: httpx.AsyncClient, url: str, span: tuple[int, int] | None = None) -> bytes:
    for attempt in range(4):
        try:
            r = await http.get(url, headers={"Range": f"bytes={span[0]}-{span[1]}"} if span else None)
            if r.status_code in (403, 404):
                r.raise_for_status()
            if r.status_code < 400:
                if span and len(r.content) != span[1] - span[0] + 1:
                    raise httpx.TransportError("short answer")
                return r.content
        except httpx.TransportError:
            if attempt == 3:
                raise
        await asyncio.sleep(2 ** attempt)
    r.raise_for_status()
    raise httpx.TransportError("no answer")


async def newest_cycle(http: httpx.AsyncClient, now: float | None = None) -> int | None:
    """Unix time of the newest 00 or 12 UTC run whose last step is out."""
    t = int((time.time() if now is None else now) // (CYCLE_H * 3600) * CYCLE_H * 3600)
    for back in range(4):
        c = t - back * CYCLE_H * 3600
        url = GFS.format(dt.datetime.fromtimestamp(c, dt.timezone.utc), (NSTEPS - 1) * STEP_H) + ".idx"
        r = await http.head(url)
        if r.status_code == 200:
            return c
    return None


async def load_step(http: httpx.AsyncClient, run: Run, step: int):
    url = GFS.format(dt.datetime.fromtimestamp(run.cycle, dt.timezone.utc), step * STEP_H)
    spans = ranges((await _get(http, url + ".idx")).decode("ascii", "replace"))
    for li, lev in enumerate(LEVELS):
        t = decode(await _get(http, url, spans[lev][0]))
        u, v = (decode(m) for m in split_messages(await _get(http, url, spans[lev][1])))
        if not (100 < t.min() and t.max() < 350 and abs(u).max() < 250 and abs(v).max() < 250):
            raise ValueError("values out of range")
        run.put(step, li, u, v, t)
    run.ok[step] = True


async def load_run(http: httpx.AsyncClient, run: Run, each=None) -> bool:
    """Fills the missing steps, the ones from now on first. `each()` is called as steps arrive."""
    first = max(0, min(NSTEPS - 1, int(run.now() // STEP_H)))
    todo = [s for s in [*range(first, NSTEPS), *range(first)] if not run.ok[s]]
    gate = asyncio.Semaphore(4)

    async def one(s):
        async with gate:
            try:
                await load_step(http, run, s)
            except (httpx.HTTPError, ValueError, KeyError, IndexError, struct.error) as exc:
                log.info("step +%d h failed: %s", s * STEP_H, exc)
                return
        if each:
            each()
    await asyncio.gather(*(one(s) for s in todo))
    return bool(run.ok.all())


# ---- the usual wind and the past days ---------------------------------------------------------------------------------
def season(pole: int, day: dt.date) -> int:
    """The year in the name of the NASA file that holds a day: July to June in the north, the calendar year in the
    south."""
    return day.year if pole or day.month >= 7 else day.year - 1


def parse_ozone_watch(text: str) -> tuple[dict[str, float], dict[str, list[float]]]:
    """({date: m/s} for the days already analysed, {"MM-DD": [10%, 30%, 70%, 90%]})."""
    past, usual = {}, {}
    for ln in text.splitlines():
        p = ln.split()
        if len(p) < 9 or len(p[0]) != 10 or p[0][4] != "-":
            continue
        try:
            v = [float(x) for x in p[1:]]
        except ValueError:
            continue
        if v[0] > -900 and (len(v) < 9 or 0 <= v[8] <= 12):   # the last column counts forecast hours
            past[p[0]] = v[0]
        if min(v[1:8]) > -900:
            usual[p[0][5:]] = [v[2], v[3], v[5], v[6]]
    return past, usual


def load_clim(path: Path = CLIM) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))["sets"]


def usual(clim: dict, s: int, day: dt.date) -> list[float] | None:
    """[10%, 30%, 70%, 90%] of years for a day, mph; None for the jet stream level."""
    c = clim.get(str(s))
    if not c:
        return None
    return [x * MPH for x in c[f"{day:%m-%d}" if (day.month, day.day) != (2, 29) else "02-28"]]


class Past:
    """Daily mean wind at 60 degrees from NASA, kept on disk."""

    def __init__(self, path: Path = PAST_CACHE):
        self.path, self.days, self.at, self.tried = path, {}, 0.0, 0.0
        try:
            js = json.loads(path.read_text())
            self.days, self.at = js["days"], js["at"]
        except (OSError, ValueError, KeyError, TypeError):
            pass

    def due(self) -> bool:
        return time.time() - self.at > PAST_S and time.time() - self.tried > 3600

    async def refresh(self, http: httpx.AsyncClient, today: dt.date):
        self.tried = time.time()
        for s in range(NSETS):
            pole, lev = divmod(s, len(LEVELS))
            if LEVELS[lev] == 250:
                continue
            days: dict[str, float] = {}
            for year in sorted({season(pole, today - dt.timedelta(days=n)) for n in range(PAST + 2)}):
                try:
                    r = await http.get(OZONE_WATCH.format("ns"[pole], LEVELS[lev], year))
                    r.raise_for_status()
                    days.update(parse_ozone_watch(r.text)[0])
                except httpx.HTTPError as exc:
                    log.info("Ozone Watch %s %s: %s", "NS"[pole], year, exc)
            if days:
                keep = sorted(days)[-40:]
                self.days[str(s)] = {d: days[d] for d in keep}
                self.at = time.time()
        if self.at >= self.tried:
            self.path.parent.mkdir(exist_ok=True)
            self.path.write_text(json.dumps({"at": self.at, "days": self.days}))

    def mph(self, s: int, day: dt.date) -> float | None:
        v = self.days.get(str(s), {}).get(day.isoformat())
        return None if v is None else v * MPH


# ---- what the screen is told ------------------------------------------------------------------------------------------
def winter(pole: int, day: dt.date) -> bool:
    """The months in which a reversal at 10 hPa counts as a major warming: November to March, or May to September."""
    return day.month in ((11, 12, 1, 2, 3) if pole == 0 else (5, 6, 7, 8, 9))


def state(clim: dict, s: int, day: dt.date, mph: float) -> str:
    c = usual(clim, s, day)
    if c is None:
        return "-"
    if mph < 0:
        return "R" if winter(s // len(LEVELS), day) else "F" if c[1] > 0 else "E"
    if c[2] <= 0:
        return "A"              # blowing from the west although summer usually has it the other way
    return "S" if mph >= c[2] else "W" if mph <= c[1] else "A"


def step_day(run: Run, step: int) -> dt.date:
    return dt.datetime.fromtimestamp(run.cycle + step * STEP_H * 3600, dt.timezone.utc).date()


def note(run: Run, clim: dict, s: int, now_step: int) -> str:
    """'REVERSES JAN 14' or 'RECOVERS JAN 20': the next change of sign in the forecast, in winter."""
    have = [k for k in range(max(0, now_step), NSTEPS) if run.ok[k]]
    if not have or usual(clim, s, step_day(run, have[0])) is None:
        return ""
    was = run.u60[s, have[0]] < 0
    for k in have[1:]:
        if (run.u60[s, k] < 0) != was and winter(s // len(LEVELS), step_day(run, k)):
            day = time.localtime(run.cycle + k * STEP_H * 3600)
            return f"{'RECOVERS' if was else 'REVERSES'} {time.strftime('%b', day).upper()} {day.tm_mday}"
    return ""


def csv(values) -> str:
    return ",".join("x" if v is None else f"{v:.0f}" for v in values)


def field_line(run: Run, s: int, step: int) -> str:
    return f"f\t{s}\t{step}\t{base64.b64encode(run.grids[s, step].tobytes()).decode()}"


def info_lines(run: Run, clim: dict, past: Past, status: str) -> list[str]:
    """Everything but the grids."""
    t0 = run.cycle
    first = dt.datetime.fromtimestamp(t0, dt.timezone.utc).date()
    lt = dt.datetime.fromtimestamp(t0)
    midnight = dt.datetime.combine(lt.date() + dt.timedelta(days=1), dt.time())
    labels = [f"{d:%a %b} {d.day}".upper() for d in (lt.date() + dt.timedelta(days=n) for n in range(18))]
    out = [f"days\t{(midnight.timestamp() - t0) / 3600:.1f}\t{';'.join(labels)}"]
    for s in range(NSETS):
        vals = [float(run.u60[s, k]) if run.ok[k] else None for k in range(NSTEPS)]
        codes = "".join("-" if v is None else state(clim, s, step_day(run, k), v) for k, v in enumerate(vals))
        out.append(f"wind\t{s}\t{csv(vals)}\t{codes}")
        out.append(f"max\t{s}\t{csv(float(run.top[s, k]) if run.ok[k] else None for k in range(NSTEPS))}")
        out.append(f"past\t{s}\t{csv(past.mph(s, first - dt.timedelta(days=PAST - n)) for n in range(PAST))}")
        days = [usual(clim, s, first + dt.timedelta(days=n - PAST)) for n in range(PAST + 1 + (NSTEPS - 1) // 4)]
        out.append(f"band\t{s}\t{','.join(f'{d[0]:.0f}:{d[3]:.0f}' for d in days if d)}")
        out.append(f"note\t{s}\t{note(run, clim, s, int(run.now() // STEP_H))}")
    lt = time.localtime(t0)
    hour = time.strftime("%I %p", lt).lstrip("0")
    out.append(f"info\t{status}\tGFS {time.strftime('%a %b', lt).upper()} {lt.tm_mday} {hour}")
    return out


def status_of(run: Run | None, loading: bool) -> str:
    if run is None or not run.ok.any():
        return "WAITING" if loading else "NO DATA"
    return "OLD" if time.time() - run.cycle > OLD_S else "OK"


class VortexScreen(Screen):
    """Screen that also follows the firmware's View text sensor ("v<set>": the data set on screen)."""

    def __init__(self, host: str):
        super().__init__(host, "set_polarvortex", "sensecap-polarvortex")
        self.fresh, self.shown, self.changed = False, 0, asyncio.Event()

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        key = next((e.key for e in entities if isinstance(e, TextSensorInfo) and e.object_id == "view"), None)

        def on_state(st):
            if isinstance(st, TextSensorState) and st.key == key and not st.missing_state:
                v = st.state.lstrip("v")
                if v.isdigit() and int(v) < NSETS and int(v) != self.shown:
                    self.shown = int(v)
                    self.changed.set()
        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else f" (no {self.action} action)")
        self.connected.set()
        self.fresh = True
        self.changed.set()


class Sender:
    """Remembers what the screen already holds and sends the rest, the set on screen first."""

    def __init__(self):
        self.sent: dict[str, str] = {}
        self.grids: set[tuple[int, int, int]] = set()

    def reset(self):
        self.sent.clear()
        self.grids.clear()

    def lines(self, run: Run, clim: dict, past: Past, status: str) -> list[str]:
        """Changed text lines. A new run comes first: the screen shifts the steps it holds to match."""
        new = [f"run\t{run.cycle}\t{NSTEPS}"] + info_lines(run, clim, past, status)
        out = []
        for ln in new:
            p = ln.split("\t")
            key = p[0] if p[0] in ("run", "days", "info") else f"{p[0]} {p[1]}"
            if self.sent.get(key) != ln:
                self.sent[key] = ln
                out.append(ln)
        if out:
            out.append(f"now\t{run.now() * 10:.0f}")
        return out

    def next_grids(self, run: Run, shown: int) -> list[tuple[int, int, int]]:
        """Up to MSG_STEPS grids the screen lacks, from now on first."""
        first = max(0, int(run.now() // STEP_H))
        steps = [k for k in [*range(first, NSTEPS), *range(first)] if run.ok[k]]
        for s in [shown, *(x for x in range(NSETS) if x != shown)]:
            todo = [(run.cycle, s, k) for k in steps if (run.cycle, s, k) not in self.grids]
            if todo:
                return todo[:MSG_STEPS]
        return []


async def old_run(args):
    """--cycle: fetches one past run and prints it, as if it were that day (for previews of known warmings)."""
    run = Run(calendar.timegm(time.strptime(args.cycle, "%Y%m%d%H")))
    async with httpx.AsyncClient(headers=UA, timeout=60, follow_redirects=True) as http:
        await load_run(http, run)
    run.now = lambda t=None: 1.0
    print_out(run, load_clim(), Past(Path("-")), args)


async def run_loop(args):
    clim, past, run = load_clim(), Past(), Run.load()
    if run and not run.usable():
        run = None
    screen = None if args.print else VortexScreen(args.host)
    if screen:
        await screen.start()
    sender, checked, loading = Sender(), 0.0, None
    wake = screen.changed if screen else asyncio.Event()

    async def update(http):
        """Looks for a newer run and loads it. The old one stays up until the new one is whole."""
        nonlocal run, checked
        checked = time.time()
        try:
            if past.due():
                await past.refresh(http, dt.datetime.now(dt.timezone.utc).date())
                wake.set()
            cycle = await newest_cycle(http)
            if cycle is None or (run and cycle <= run.cycle and run.ok.all()):
                return
            new = run if run and cycle == run.cycle else Run(cycle)
            if run is None:
                run = new                       # nothing to show yet: let the steps through as they come
            whole = await load_run(http, new, wake.set)
            if whole or new is run:
                run = new
                await asyncio.to_thread(run.save)
            log.info("run %s: %d of %d steps", time.strftime("%Y-%m-%d %HZ", time.gmtime(cycle)), run.ok.sum(), NSTEPS)
        except (httpx.HTTPError, OSError) as exc:
            log.info("update failed: %s", exc)
        finally:
            wake.set()

    async with httpx.AsyncClient(headers=UA, timeout=60, follow_redirects=True) as http:
        while True:
            if time.time() - checked > CHECK_S and not (loading and not loading.done()):
                loading = asyncio.create_task(update(http))
            wake.clear()
            busy = bool(loading and not loading.done())
            if args.print:
                if busy:
                    await loading
                print_out(run, clim, past, args)
                if args.once:
                    return
            elif screen.service:
                if screen.fresh:
                    screen.fresh = False
                    sender.reset()
                if run is None or not run.ok.any():
                    await screen.send(f"info\t{status_of(run, busy)}\t")
                else:
                    lines = sender.lines(run, clim, past, status_of(run, busy))
                    if lines and not await screen.send("\n".join(lines)):
                        sender.reset()
                    grids = sender.next_grids(run, screen.shown)
                    if grids and screen.service:
                        if await screen.send("\n".join(field_line(run, s, k) for _, s, k in grids)):
                            sender.grids.update(grids)
                        await asyncio.sleep(0.12)   # leaves the screen room to draw
                        continue
            try:
                await asyncio.wait_for(wake.wait(), timeout=60)
            except asyncio.TimeoutError:
                pass


def print_out(run: Run | None, clim: dict, past: Past, args):
    if run is None:
        print("no data")
        return
    lines = Sender().lines(run, clim, past, status_of(run, False))
    for ln in lines:
        print(ln)
    grids = [field_line(run, s, k) for s in range(NSETS) for k in range(NSTEPS) if run.ok[k]]
    print(f"{len(grids)} grids of {len(grids[0]) if grids else 0} characters")
    if args.dump:
        Path(args.dump).write_text("\n".join(lines + grids) + "\n", encoding="utf-8", newline="\n")


# ---- files made once -----------------------------------------------------------------------------------------------
def make_clim(year: int = 2025):
    """data/polarvortex_clim.json from a finished season of NASA's files."""
    sets = {}
    with httpx.Client(headers=UA, timeout=60, follow_redirects=True) as http:
        for s in range(NSETS):
            pole, lev = divmod(s, len(LEVELS))
            if LEVELS[lev] == 250:
                continue
            r = http.get(OZONE_WATCH.format("ns"[pole], LEVELS[lev], year))
            r.raise_for_status()
            days = parse_ozone_watch(r.text)[1]
            if len(days) < 365:
                raise SystemExit(f"only {len(days)} days in the file for set {s}")
            sets[str(s)] = {d: [round(x, 1) for x in v] for d, v in sorted(days.items())}
    CLIM.write_text(json.dumps({
        "about": "Mean west wind round 60 degrees, m/s: 10, 30, 70 and 90% of years for each day, 1979 to 2025. "
                 "NASA Ozone Watch, MERRA-2. Keys: pole * 3 + level (10, 50, 250 hPa).",
        "sets": sets}, separators=(",", ":")) + "\n", encoding="utf-8")


def _simplify(pts: np.ndarray, tol: float) -> np.ndarray:
    """Douglas-Peucker on an open line."""
    keep, stack = np.zeros(len(pts), bool), [(0, len(pts) - 1)]
    keep[[0, -1]] = True
    while stack:
        a, b = stack.pop()
        if b - a < 2:
            continue
        d, q = pts[b] - pts[a], pts[a + 1:b] - pts[a]
        n = float(np.hypot(*d))
        far = np.hypot(q[:, 0], q[:, 1]) if n < 1e-6 else abs(q[:, 0] * d[1] - q[:, 1] * d[0]) / n
        i = int(far.argmax())
        if far[i] > tol:
            keep[a + 1 + i] = True
            stack += [(a, a + 1 + i), (a + 1 + i, b)]
    return pts[keep]


def coast_lines(pole: int) -> list[np.ndarray]:
    """Coastlines and the biggest lakes as lines of sixteenths of a pixel, cut at the edge of the screen."""
    from .wxmap import NE, _get
    lines = []
    for name in ("ne_10m_coastline", "ne_10m_lakes"):
        for f in json.loads(_get(NE.format(name), name + ".geojson"))["features"]:
            g = f["geometry"]
            if name.endswith("lakes") and (f["properties"].get("scalerank", 9) > 0 or g is None):
                continue
            rings = {"LineString": lambda c: [c], "MultiLineString": lambda c: c, "Polygon": lambda c: c[:1],
                     "MultiPolygon": lambda c: [p[0] for p in c]}[g["type"]](g["coordinates"])
            lines += [np.array(r, float)[:, :2] for r in rings]
    out = []
    for ln in lines:
        x, y = to_screen(ln[:, 1], ln[:, 0], pole)
        p = np.stack([x, y], 1)
        inside = ((p > -6) & (p < W + 6)).all(axis=1)
        for run in np.split(np.arange(len(p)), np.flatnonzero(np.diff(inside.astype(int))) + 1):
            if not inside[run[0]] or len(run) < 2:
                continue
            q = p[run]
            if np.ptp(q, axis=0).max() < 2.2:            # islands smaller than that are only specks
                continue
            out.append(np.rint(_simplify(q, 0.3) * 16).astype(int))
    return out


FONT_CHARS = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:+-/%*"    # * is drawn as a degree sign
FONTS = [("BIG", 38, 700), ("MID", 25, 600), ("SMALL", 19, 600)]


def make_art():
    """firmware/polarvortex_art.h: coastlines for both poles and the lettering (Inter, as ESPHome caches it)."""
    from PIL import Image, ImageDraw, ImageFont

    def rows(values, per):
        return "\n".join("  " + ",".join(str(v) for v in values[i:i + per]) + "," for i in range(0, len(values), per))
    out = ["// Made by: python -m sensecap.polarvortex --make-art",
           "// PV_COAST: coastlines and the largest lakes (Natural Earth, public domain) round each pole, already in",
           "// sixteenths of a screen pixel: a point count, then that many x, y pairs; a count of 0 ends the list.",
           "// PV_FONT_*: the Inter typeface (SIL Open Font License 1.1), 4 bits a pixel, a row starting on a new byte.",
           "#pragma once", "#include <cstdint>", "namespace polarvortex {"]
    for pole in (0, 1):
        v = []
        for ln in coast_lines(pole):
            v += [len(ln), *ln.ravel().tolist()]
        out.append(f"static const int16_t PV_COAST_{'NS'[pole]}[] = {{\n{rows(v + [0], 24)}\n}};")
        print(f"coast {'NS'[pole]}: {len(v)} numbers")
    out.append("struct Glyph {\n  uint16_t at;\n  uint8_t w, h;\n  int8_t x, y;\n  uint8_t step;\n};")
    out.append(f'static const char PV_CHARS[] = "{FONT_CHARS}";')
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
            step = round(font.getlength("0" if code.isdigit() else ch))  # figures of one width don't jiggle
            x0 += round((step - font.getlength(ch)) / 2)
            glyphs.append(f"{{{len(data)},{w},{h},{x0 if ch != ' ' else 0},{y0 if ch != ' ' else 0},{step}}}")
            for r in a:
                r = list(r) + [0] * (w % 2)
                data += [int(r[i]) << 4 | int(r[i + 1]) for i in range(0, len(r), 2)]
        out.append(f"static const uint8_t PV_BITS_{name}[] = {{\n{rows(data, 32)}\n}};")
        out.append(f"static const Glyph PV_FONT_{name}[] = {{\n{rows(glyphs, 6)}\n}};")
        print(f"{name}: {len(data)} bytes")
    out.append("}  // namespace polarvortex")
    (FIRMWARE / "polarvortex_art.h").write_text("\n".join(out) + "\n", encoding="utf-8")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-polarvortex.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--dump", help="with --print: also write every full line to this file")
    ap.add_argument("--cycle", help="with --print: a past run instead, as YYYYMMDDHH")
    ap.add_argument("--make-clim", action="store_true", help="rewrite data/polarvortex_clim.json")
    ap.add_argument("--make-art", action="store_true", help="rewrite firmware/polarvortex_art.h")
    args = ap.parse_args()
    if args.make_clim:
        return make_clim()
    if args.make_art:
        return make_art()
    setup_logging("polarvortex", console=not args.print)
    try:
        asyncio.run(old_run(args) if args.cycle else run_loop(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
