"""Feeds the Seismograph firmware (seismograph.yaml): live ground motion from three seismometers.

Sources (free, no key):
  wss://rtserve.earthscope.org/seedlink            live miniSEED, a few seconds behind the ground
  service.earthscope.org/fdsnws/dataselect         the last 24 hours on first start (then logs/seismograph_cache.npz)
  service.earthscope.org/fdsnws/station            instrument sensitivity (counts per m/s)
  earthquake.usgs.gov  feed all_day.geojson        earthquakes, to predict and label wave arrivals (every 60 s)

Everything is worked out here and sent to the `set_seismograph` action as tab-separated lines:
  now   epoch utc_offset_s
  sta   i code name km_from_portland drum_scale_nm_s long_wave_scale_nm_s
  d     i first_bin data     drum: 2 s bins, three bytes each (lowest, highest ground velocity; 15-80 s waves)
  p     i first_bin data     pen: 0.1 s bins, same coding
  s     i first_col data     spectrum: 240 s columns of 28 bands, one byte each (0.5 dB steps from -220 dB)
  qs    i                    clears station i's earthquake list, then
  q     i id mag origin km deg t_p t_s t_surface region place
  evs   i                    clears station i's detections, then
  ev    i t kind(S short, L long) peak_nm_s ratio_x10 seconds phase(P S L -) quake_id
Velocity bytes: 128 is zero, value = sign * 2 nm/s * (exp(|b - 128| / 10) - 1); 0 means no data.
Data fields pack three bytes into four characters starting at '0'.

Run: uv run python -m sensecap.seismograph [--host sensecap-seismograph.local] [--print] [--once] [--hours 24]
"""
import argparse
import asyncio
import base64
import json
import logging
import math
import struct
import time
from datetime import UTC, datetime, timedelta

import httpx
import numpy as np
import websockets
from websockets.exceptions import WebSocketException

from . import LOGS
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.seismograph")

ARCHIVE = "https://service.earthscope.org/fdsnws/dataselect/1/query"
STATION = "https://service.earthscope.org/fdsnws/station/1/query"
STREAM = "wss://rtserve.earthscope.org/seedlink"
USGS = "https://earthquake.usgs.gov/earthquakes/feed/v1.0/summary/all_day.geojson"
UA = {"User-Agent": "sensecap-seismograph/2.0"}
CACHE = LOGS / "seismograph_cache.npz"
PORTLAND = (43.66, -70.26)
# code, screen name, location, channel, lat, lon, counts per m/s (refreshed from the station service)
STATIONS = [
    ("IU.HRV", "HARVARD MA", "00", "BHZ", 42.5064, -71.5583, 1.98475e9),
    ("N4.I63A", "OTISFIELD ME", "00", "HHZ", 44.0505, -70.5809, 6.29147e8),
    ("IU.QSPA", "SOUTH POLE", "00", "BHZ", -89.9289, 144.4382, 3.23301e9),
]
DN, DSEC = 14400, 2          # drum: 8 hours of 2 s bins
PN = 2048                    # pen: 0.1 s bins
SN, SSEC, BANDS = 360, 240, 28
F0 = 0.03                    # lowest band edge, Hz; three bands to the octave
K, V0 = 10.0, 2.0
CHUNK = 9000
# IASP91 first arrivals for a surface source, seconds at 0, 10 ... 180 degrees (as in quakes.h, carried on
# through the core: diffracted P to 110, then PKP).
P_T = [0, 142, 276, 370, 455, 534, 603, 665, 722, 774, 822, 866, 1136, 1155, 1172, 1187, 1199, 1207, 1210]
S_T = [0, 252, 493, 671, 822, 961, 1089, 1206, 1314, 1411, 1500, 1584, 1668]
STATES = {"AK": "ALASKA", "CA": "CALIFORNIA", "HI": "HAWAII", "NV": "NEVADA", "WA": "WASHINGTON", "OR": "OREGON",
          "MT": "MONTANA", "ID": "IDAHO", "UT": "UTAH", "WY": "WYOMING", "OK": "OKLAHOMA", "TX": "TEXAS",
          "ME": "MAINE", "NH": "NEW HAMPSHIRE", "VT": "VERMONT", "MA": "MASSACHUSETTS", "NY": "NEW YORK",
          "CT": "CONNECTICUT", "RI": "RHODE ISLAND", "NM": "NEW MEXICO", "AZ": "ARIZONA", "CO": "COLORADO",
          "TN": "TENNESSEE", "MO": "MISSOURI", "KS": "KANSAS", "PR": "PUERTO RICO", "NJ": "NEW JERSEY"}


# ---- small tools --------------------------------------------------------------------------------------
def compand(v):
    c = np.rint(K * np.log1p(np.abs(v) / V0)) * np.sign(v) + 128
    return np.clip(c, 1, 255).astype(np.uint8)


def expand(c):
    d = c.astype(np.float64) - 128
    return np.sign(d) * V0 * np.expm1(np.abs(d) / K)


_B64 = bytes.maketrans(b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/",
                       bytes(range(48, 112)))


def pack(data: bytes) -> str:
    data += b"\0" * (-len(data) % 3)
    return base64.b64encode(data).translate(_B64).decode("ascii")


def box(x, n):
    """Mean of the last n samples (fewer at the start)."""
    n = max(1, int(n))
    c = np.concatenate(([0.0], np.cumsum(x)))
    i = np.arange(1, len(x) + 1)
    j = np.maximum(i - n, 0)
    return (c[i] - c[j]) / (i - j)


def degrees(lat1, lon1, lat2, lon2):
    a, b, d = math.radians(lat1), math.radians(lat2), math.radians(lon2 - lon1)
    c = math.sin(a) * math.sin(b) + math.cos(a) * math.cos(b) * math.cos(d)
    return math.degrees(math.acos(max(-1.0, min(1.0, c))))


def table(T, deg):
    i = int(deg // 10)
    if i + 1 >= len(T):
        return None if deg > (len(T) - 1) * 10 else float(T[-1])
    return T[i] + (T[i + 1] - T[i]) * (deg / 10 - i)


def arrivals(deg, depth):
    """Seconds after origin for P, S and the surface waves; None where the phase does not reach."""
    p, s = table(P_T, deg), table(S_T, deg)
    if p is not None:
        p = max(1.0, p - min(depth, 700) / 11)
    if s is not None:
        s = max(2.0, s - min(depth, 700) / 6)
    return p, s, deg * 111.19 / 3.8


def region(place):
    place = clean(place or "", 70).upper()
    if " OF " in place:
        place = place.split(" OF ", 1)[1]
    last = place.rsplit(", ", 1)[-1]
    return STATES.get(last, last)[:22], place[:40]


# ---- miniSEED -----------------------------------------------------------------------------------------
_STEIM2 = {(2, 1): (1, 30), (2, 2): (2, 15), (2, 3): (3, 10), (3, 0): (5, 6), (3, 1): (6, 5), (3, 2): (7, 4)}


def signed(value, bits=32):
    return value - (1 << bits) if value & (1 << (bits - 1)) else value


def record(rec):
    """One big-endian miniSEED 2 record with Steim 1/2 data -> (stream id, start, rate, counts) or None."""
    if len(rec) < 64:
        return None
    year, day, hour, minute, sec, _, fraction, count, rate, mult = struct.unpack_from(">HHBBBBHHhh", rec, 20)
    if not count or not rate or not 1900 < year < 2200:
        return None
    fs = (rate if rate > 0 else -1 / rate) * (mult if mult > 0 else -1 / mult if mult else 1)
    data_at, block = struct.unpack_from(">HH", rec, 44)
    encoding, correction = 0, 0 if rec[36] & 2 else struct.unpack_from(">i", rec, 40)[0] * 100
    while 48 <= block <= len(rec) - 8:
        kind, tail = struct.unpack_from(">HH", rec, block)
        if kind == 1000:
            encoding, order = rec[block + 4], rec[block + 5]
            if order != 1:
                return None
        elif kind == 1001:
            correction += struct.unpack_from("b", rec, block + 5)[0]
        if tail <= block:
            break
        block = tail
    if encoding not in (10, 11) or data_at < 48:
        return None
    start = (datetime(year, 1, 1, tzinfo=UTC) + timedelta(days=day - 1, hours=hour, minutes=minute, seconds=sec,
                                                          microseconds=fraction * 100 + correction)).timestamp()
    frames = (len(rec) - data_at) // 64
    if frames < 1:
        return None
    words = struct.unpack_from(f">{frames * 16}I", rec, data_at)
    first, last = signed(words[1]), signed(words[2])
    diffs = []
    for f in range(frames):
        control = words[f * 16]
        for j in range(3 if f == 0 else 1, 16):
            c = control >> (30 - 2 * j) & 3
            if not c:
                continue
            w = words[f * 16 + j]
            if c == 1:
                n, bits = 4, 8
            elif encoding == 10:
                n, bits = (2, 16) if c == 2 else (1, 32)
            else:
                lay = _STEIM2.get((c, w >> 30))
                if not lay:
                    return None
                n, bits = lay
            mask, half = (1 << bits) - 1, 1 << (bits - 1)
            for k in range(n - 1, -1, -1):
                v = (w >> (k * bits)) & mask
                diffs.append(v - (mask + 1) if v & half else v)
        if len(diffs) >= count:
            break
    if len(diffs) < count:
        return None
    values = np.cumsum(np.array(diffs[:count], dtype=np.int64))
    values += first - values[0]
    if values[-1] != last:
        return None
    return rec[8:20].decode("ascii", "replace"), start, fs, values.astype(np.float64)


def records(body):
    """Every record in a dataselect response, joined into continuous runs: [(start, rate, counts)]."""
    out, pos, runs = [], 0, []
    while pos + 64 <= len(body):
        size = 512
        block = struct.unpack_from(">H", body, pos + 46)[0]
        if 48 <= block < 256 and struct.unpack_from(">H", body, pos + block)[0] == 1000:
            size = 1 << body[pos + block + 6]
        r = record(body[pos:pos + size])
        pos += size
        if r:
            out.append(r[1:])
    out.sort(key=lambda r: r[0])
    for start, fs, v in out:
        if runs and runs[-1][1] == fs and abs(runs[-1][0] + runs[-1][3] / fs - start) < 1.5 / fs:
            runs[-1][2].append(v)
            runs[-1][3] += len(v)
        else:
            runs.append([start, fs, [v], len(v)])
    return [(s, fs, np.concatenate(parts)) for s, fs, parts, _ in runs]


# ---- one seismometer ----------------------------------------------------------------------------------
class Rebin:
    """Averages samples into bins of 1/rate seconds across block boundaries."""

    def __init__(self, rate):
        self.rate, self.cur, self.sum, self.n, self.peak = rate, None, 0.0, 0, 0.0

    def add(self, t, v, a):
        idx = np.floor(t * self.rate + 1e-6).astype(np.int64)
        edges = np.concatenate(([0], np.nonzero(np.diff(idx))[0] + 1))
        sums, peaks = np.add.reduceat(v, edges), np.maximum.reduceat(a, edges)
        sizes = np.diff(np.concatenate((edges, [len(v)])))
        out = []
        for i, s, n, p in zip(idx[edges].tolist(), sums.tolist(), sizes.tolist(), peaks.tolist()):
            if i != self.cur:
                if self.cur is not None and self.n:
                    out.append((self.cur / self.rate, self.sum / self.n, self.peak))
                self.cur, self.sum, self.n, self.peak = i, 0.0, 0, 0.0
            self.sum += s
            self.n += n
            self.peak = max(self.peak, p)
        return out


class Detector:
    """Recursive STA/LTA on an energy series; the long average waits behind a delay and holds still during a trigger."""

    def __init__(self, kind, dt, sta, lta, delay, on, off, least, longest):
        self.kind, self.dt, self.on, self.off, self.least, self.longest = kind, dt, on, off, least, longest
        self.ks, self.kl, self.need, self.delay, self.back = dt / sta, dt / lta, int(lta / dt / 2), int(delay / dt), sta / 2
        self.reset()

    def reset(self):
        self.line, self.sta, self.lta, self.warm, self.last = [], 0.0, 0.0, 0, 0.0
        self.active, self.t0, self.ratio, self.amp = False, 0.0, 0.0, 0.0

    def step(self, t, e, amp, events):
        if t - self.last > 2.5 * self.dt:
            self.reset()
        self.last = t
        self.line.append(e)
        self.sta += (e - self.sta) * self.ks
        if len(self.line) > self.delay:
            old = self.line.pop(0)
            if not self.active:
                self.warm += 1
                self.lta += (old - self.lta) * max(self.kl, 1.0 / self.warm)
        if self.warm < self.need:
            return
        r = self.sta / (self.lta + 1e-12)
        if not self.active:
            if r >= self.on:
                self.active, self.t0, self.ratio, self.amp = True, t - self.back, r, amp
            return
        self.ratio, self.amp = max(self.ratio, r), max(self.amp, amp)
        if r < self.off or t - self.t0 > self.longest:
            self.active = False
            if r >= self.off:
                self.lta = self.sta          # still loud: start again from here so a later, larger wave shows
            if t - self.t0 >= self.least:
                events.append({"t": self.t0, "kind": self.kind, "ratio": self.ratio, "amp": self.amp,
                               "dur": t - self.t0, "phase": "-", "quake": "-"})


_KERNELS = {}


def bandpass(fs):
    """Windowed-sinc 1 to 4 Hz, four seconds long."""
    if fs not in _KERNELS:
        n = int(4 * fs) | 1
        k = np.arange(n) - n // 2
        _KERNELS[fs] = (2 * 4 / fs * np.sinc(2 * 4 / fs * k) - 2 * 1 / fs * np.sinc(2 * 1 / fs * k)) * np.hamming(n)
    return _KERNELS[fs]


class Chain:
    """Filters for one continuous run of samples (the live stream, or one pass through the archive)."""

    def __init__(self, st):
        self.st = st
        self.tail = np.zeros(0)
        self.end = self.sp_t = 0.0
        # short: 1-4 Hz energy, 3 s against the 90 s before. long: 15-80 s waves, 30 s against 10 min.
        self.short = Detector("S", 0.5, 3, 90, 5, 12.0, 2.5, 2.0, 180)
        self.long = Detector("L", 1.0, 30, 600, 60, 8.0, 1.8, 40.0, 420)
        self.sp_bins, self.lp_bins = Rebin(2.0), Rebin(1.0)
        self.windows = {}                  # spectrum column -> [samples]
        self.lp_t, self.lp_v = [], []      # one value a second

    def feed(self, start, fs, counts, live=False):
        st = self.st
        if len(self.tail) and abs(start - self.end) > 1.5 / fs:
            self.__init__(st)
        keep = int(180 * fs)
        raw = np.concatenate((self.tail, counts))
        n0 = len(self.tail)
        self.tail, self.end = raw[-keep:], start + len(counts) / fs
        v = raw / st.sens * 1e9                                   # nm/s
        hp = v - box(v, 100 * fs)
        t = start + (np.arange(len(raw)) - n0) / fs
        new, tn = hp[n0:], t[n0:]
        st.bins(tn, new, 10.0, st.pst, st.plo, st.phi, PN, live, "p")
        st.bins(tn, new, 1.0 / DSEC, st.dst, st.dlo, st.dhi, DN, live, "d")
        st.spectrum(self.windows, tn, new, fs, live)
        kernel = bandpass(fs)
        half = len(kernel) // 2
        a, b = max(half, int(np.searchsorted(t, self.sp_t, "right"))), len(raw) - half
        if b > a:
            y = np.convolve(hp, kernel, "same")[a:b]
            for at, e, amp in self.sp_bins.add(t[a:b], y * y, np.abs(hp[a:b])):
                self.short.step(at, e, amp, st.found)
            self.sp_t = t[b - 1]
        fresh = self.lp_bins.add(tn, new, np.abs(new))
        if fresh:
            if self.lp_t and fresh[0][0] - self.lp_t[-1] > 1.5:
                self.lp_t, self.lp_v = [], []
            self.lp_t += [f[0] for f in fresh]
            self.lp_v += [f[1] for f in fresh]
            x = np.array(self.lp_v)
            band = box(box(x, 8), 8) - box(box(x, 50), 50)
            for at, value in zip(self.lp_t[-len(fresh):], band[-len(fresh):].tolist()):
                self.long.step(at, value * value, abs(value), st.found)
            st.long_wave(np.array(self.lp_t[-len(fresh):]) - 7.0, band[-len(fresh):], live)   # the filter runs 7 s late
            self.lp_t, self.lp_v = self.lp_t[-400:], self.lp_v[-400:]


class Station:
    def __init__(self, i, spec):
        self.i = i
        self.code, self.name, self.loc, self.cha, self.lat, self.lon, self.sens = spec
        self.km = degrees(*PORTLAND, self.lat, self.lon) * 111.19
        self.dst, self.dlo, self.dhi = np.zeros(DN, np.int64), np.zeros(DN, np.uint8), np.zeros(DN, np.uint8)
        self.pst, self.plo, self.phi = np.zeros(PN, np.int64), np.zeros(PN, np.uint8), np.zeros(PN, np.uint8)
        self.sst, self.scode = np.zeros(SN, np.int64), np.zeros((SN, BANDS), np.uint8)
        self.lst, self.dlp = np.zeros(DN, np.int64), np.zeros(DN, np.uint8)       # long-wave line on the drum
        self.dirty = {"d": None, "p": None, "s": set()}
        self.found, self.events, self.quakes = [], [], []
        self.lists_changed = True
        self.live = Chain(self)
        self.scale, self.scale_lp = 500, 100

    # -- products --
    def bins(self, t, v, per_second, stamp, lo, hi, size, live, key):
        idx = np.floor(t * per_second + 1e-6).astype(np.int64)
        edges = np.concatenate(([0], np.nonzero(np.diff(idx))[0] + 1))
        ids = idx[edges]
        low, high = compand(np.minimum.reduceat(v, edges)), compand(np.maximum.reduceat(v, edges))
        slot = ids % size
        same = (stamp[slot] == ids) & (lo[slot] > 0)
        lo[slot] = np.where(same, np.minimum(lo[slot], low), low)
        hi[slot] = np.where(same, np.maximum(hi[slot], high), high)
        stamp[slot] = ids
        if live:
            a, b = int(ids[0]), int(ids[-1])
            d = self.dirty[key]
            self.dirty[key] = (a, b) if d is None else (min(d[0], a), max(d[1], b))

    def long_wave(self, t, v, live):
        ids = np.floor(t / DSEC).astype(np.int64)
        self.dlp[ids % DN], self.lst[ids % DN] = compand(v), ids
        if live:
            d = self.dirty["d"]
            a, b = int(ids[0]), int(ids[-1])
            self.dirty["d"] = (a, b) if d is None else (min(d[0], a), max(d[1], b))

    def spectrum(self, windows, t, v, fs, live):
        cols = np.floor(t / SSEC).astype(np.int64)
        for c in range(int(cols[0]), int(cols[-1]) + 1):
            part = v[cols == c]
            if len(part):
                windows.setdefault(c, []).append(part)
        for c in [c for c in windows if c < int(cols[-1])]:
            self.column(c, np.concatenate(windows.pop(c)), fs, live)

    def column(self, c, x, fs, live):
        seg = int(120 * fs)
        if len(x) < seg * 1.2:
            return
        w = np.hanning(seg)
        power = np.zeros(seg // 2 + 1)
        starts = range(0, len(x) - seg + 1, seg // 2)
        for a in starts:
            part = x[a:a + seg]
            power += np.abs(np.fft.rfft((part - part.mean()) * w)) ** 2
        power *= 2 / (fs * (w * w).sum() * len(starts))                # (nm/s)^2 / Hz
        freq = np.fft.rfftfreq(seg, 1 / fs)
        code = np.zeros(BANDS, np.uint8)
        for b in range(BANDS):
            lo, hi = F0 * 2 ** (b / 3), F0 * 2 ** ((b + 1) / 3)
            if hi > fs * 0.42:
                break
            sel = power[(freq >= lo) & (freq < hi)]
            if len(sel):
                db = 10 * math.log10(max(sel.mean(), 1e-30)) - 180     # dB re (m/s)^2 / Hz
                code[b] = int(min(255, max(1, round((db + 220) * 2))))
        self.scode[c % SN], self.sst[c % SN] = code, c
        if live:
            self.dirty["s"].add(c)

    def settle(self, now):
        """Fold new detections into the list and pick the drum scale."""
        while self.found:
            e = self.found.pop(0)
            if not any(abs(o["t"] - e["t"]) < (30 if e["kind"] == o["kind"] == "S" else 240) for o in self.events):
                self.events.append(e)
                self.lists_changed = True
        keep = [e for e in self.events if e["t"] > now - DN * DSEC]
        if len(keep) != len(self.events):
            self.lists_changed = True
        short = [e["t"] for e in keep if e["kind"] == "S"]      # a short trigger speaks for the long one beside it
        keep = [e for e in keep if e["kind"] == "S" or e.get("made") or not any(abs(e["t"] - t) < 90 for t in short)]
        self.events = sorted(keep, key=lambda e: e["t"])
        ok = (self.dst > now / DSEC - DN) & (self.dlo > 0)
        if ok.sum() > 50:
            amp = (expand(self.dhi[ok]) - expand(self.dlo[ok])) / 2
            want = 2.6 * float(np.median(amp))
            step = next((m * 10 ** p for p in range(0, 8) for m in (1, 2, 5) if m * 10 ** p >= want), 10 ** 7)
            if step != self.scale:
                self.scale, self.lists_changed = int(step), True
        ok = self.lst > now / DSEC - DN
        if ok.sum() > 50:
            want = 5.0 * float(np.median(np.abs(expand(self.dlp[ok]))))
            step = next((m * 10 ** p for p in range(0, 8) for m in (1, 2, 5) if m * 10 ** p >= want), 10 ** 7)
            if step != self.scale_lp:
                self.scale_lp, self.lists_changed = int(step), True

    @staticmethod
    def phases(r):
        """(phase, predicted time, seconds allowed before, after) for one earthquake at this station."""
        dp, ds, dl = r["tp"] - r["t"], r["ts"] - r["t"], r["tl"] - r["t"]
        return (("P", r["tp"], 12 + 0.015 * dp, 25 + 0.02 * dp), ("S", r["ts"], 15 + 0.02 * ds, 30 + 0.03 * ds),
                ("L", r["tl"], 30 + 0.15 * dl, 60 + 0.4 * dl))

    def swing(self, a, b):
        """Half the pen's swing in each drum bin from a to b, nm/s; nan where there is no data."""
        ids = np.arange(int(a // DSEC), int(b // DSEC) + 1)
        slot = ids % DN
        ok = (self.dst[slot] == ids) & (self.dlo[slot] > 0)
        return ids, np.where(ok, (expand(self.dhi[slot]) - expand(self.dlo[slot])) / 2, np.nan)

    def swing_long(self, a, b):
        ids = np.arange(int(a // DSEC), int(b // DSEC) + 1)
        return ids, np.where(self.lst[ids % DN] == ids, np.abs(expand(self.dlp[ids % DN])), np.nan)

    def match(self, quakes, now):
        """Predicted arrivals at this station, and which detections they explain."""
        rows = []
        for q in quakes:
            deg = degrees(self.lat, self.lon, q["lat"], q["lon"])
            if q["mag"] < 1.2 + 2.0 * math.log10(max(deg, 0.3)):
                continue
            p, s, l = arrivals(deg, q["depth"])
            times = [q["t"] + x if x is not None else 0 for x in (p, s, l)]
            if max(times) < now - DN * DSEC:
                continue
            rows.append(dict(q, deg=deg, km=deg * 111.19, tp=times[0], ts=times[1], tl=times[2],
                             score=q["mag"] - 2.0 * math.log10(max(deg, 0.3))))
        rows.sort(key=lambda r: -r["score"])
        rows = rows[:8]
        known = {r["id"] for r in rows}
        before = [(e["t"], e["phase"], e["quake"]) for e in self.events]
        self.events = [e for e in self.events if not e.get("made") or e["quake"] in known]
        claimed = {(e["quake"], e["phase"]) for e in self.events if e.get("made")}
        for e in self.events:
            if e.get("made"):
                continue
            best = None
            for r in rows:
                for phase, at, early, late in self.phases(r):
                    if phase == "L" and e["kind"] == "S" or (r["id"], phase) in claimed:
                        continue             # a short signal is P or S; long waves can be any of the three
                    if at and at - early <= e["t"] <= at + late and (best is None or r["score"] > best[1]["score"]):
                        best = (phase, r)
            e["phase"], e["quake"] = (best[0], best[1]["id"]) if best else ("-", "-")
            if best:
                claimed.add((e["quake"], e["phase"]))
        # an expected wave that no trigger caught: look for it where it was predicted
        for r in rows:
            first = min(x for x in (r["tp"], r["ts"], r["tl"]) if x)
            for phase, at, early, late in self.phases(r):
                swing = self.swing if phase == "P" else self.swing_long
                quiet = swing(first - 600, first - 30)[1]
                if np.isnan(quiet).mean() > 0.5:
                    continue
                base = float(np.nanpercentile(quiet, 95))
                a, b = at - early, min(at + late, now)
                if not at or b <= a:
                    continue
                made = next((e for e in self.events if e.get("made") and (e["quake"], e["phase"]) == (r["id"], phase)), None)
                if (r["id"], phase) in claimed and not made:
                    continue
                pre, (ids, amp) = swing(a - 60, a - 2)[1], swing(a, b)
                if np.all(np.isnan(pre)) or np.all(np.isnan(amp)):
                    continue
                hit = np.nonzero(amp > max(3 * base, 1.5 * float(np.nanmax(pre))))[0]
                if made:
                    made["amp"] = float(np.nanmax(amp[max(0, int(made["t"] // DSEC) - int(ids[0])):]))
                    made["ratio"] = (made["amp"] / max(base, 1e-9)) ** 2
                elif len(hit):
                    peak = float(np.nanmax(amp[hit[0]:]))
                    self.events.append({"t": float(ids[hit[0]] * DSEC), "kind": "S" if phase == "P" else "L",
                                        "ratio": (peak / max(base, 1e-9)) ** 2, "amp": peak, "dur": late,
                                        "phase": phase, "quake": r["id"], "made": True})
                    claimed.add((r["id"], phase))
        self.events.sort(key=lambda e: e["t"])
        if before != [(e["t"], e["phase"], e["quake"]) for e in self.events] or \
                [(r["id"], r["mag"]) for r in rows] != [(r["id"], r["mag"]) for r in self.quakes]:
            self.lists_changed = True
        self.quakes = rows

    # -- messages --
    def lists(self):
        out = [f"sta\t{self.i}\t{self.code}\t{self.name}\t{self.km:.0f}\t{self.scale}\t{self.scale_lp}", f"qs\t{self.i}"]
        for r in self.quakes:
            out.append("\t".join(["q", str(self.i), r["id"], f"{r['mag']:.1f}", str(int(r["t"])), f"{r['km']:.0f}",
                                  f"{r['deg']:.1f}", str(int(r["tp"])), str(int(r["ts"])), str(int(r["tl"])),
                                  r["region"], r["place"]]))
        out.append(f"evs\t{self.i}")
        for e in self.events[-16:]:
            out.append("\t".join(["ev", str(self.i), str(int(e["t"])), e["kind"], f"{e['amp']:.0f}",
                                  str(int(min(e["ratio"], 999) * 10)), str(int(e["dur"])), e["phase"], e["quake"]]))
        return out

    def span(self, key, a, b):
        stamp, lo, hi, size = (self.dst, self.dlo, self.dhi, DN) if key == "d" else (self.pst, self.plo, self.phi, PN)
        ids = np.arange(a, b + 1)
        slot = ids % size
        ok = stamp[slot] == ids
        parts = [np.where(ok, lo[slot], 0), np.where(ok, hi[slot], 0)]
        if key == "d":
            parts.append(np.where(self.lst[slot] == ids, self.dlp[slot], 0))
        data = np.stack(parts, 1).astype(np.uint8)
        return f"{key}\t{self.i}\t{a}\t{pack(data.tobytes())}"

    def columns(self, a, b):
        ids = np.arange(a, b + 1)
        ok = self.sst[ids % SN] == ids
        data = np.where(ok[:, None], self.scode[ids % SN], 0).astype(np.uint8)
        return f"s\t{self.i}\t{a}\t{pack(data.tobytes())}"

    def snapshot(self, now):
        msgs = ["\n".join(self.lists())]
        last = int(now // DSEC)
        per = CHUNK // 4
        for a in range(last - DN + 1, last + 1, per):
            msgs.append(self.span("d", a, min(last, a + per - 1)))
        col = int(now // SSEC) - 1
        per = CHUNK * 3 // (4 * BANDS)
        for a in range(col - SN + 1, col + 1, per):
            msgs.append(self.columns(a, min(col, a + per - 1)))
        pen = int(now * 10)
        msgs.append(self.span("p", pen - 1500, pen))
        self.dirty = {"d": None, "p": None, "s": set()}
        self.lists_changed = False
        return msgs

    def update(self):
        out = []
        if self.lists_changed:
            out += self.lists()
            self.lists_changed = False
        for key in ("d", "p"):
            d = self.dirty[key]
            if d:
                out.append(self.span(key, max(d[0], d[1] - (400 if key == "d" else 1500)), d[1]))
            self.dirty[key] = None
        for c in sorted(self.dirty["s"]):
            out.append(self.columns(c, c))
        self.dirty["s"] = set()
        return out


# ---- the recorder -------------------------------------------------------------------------------------
class Recorder:
    def __init__(self, http, hours):
        self.http, self.hours = http, hours
        self.stations = [Station(i, s) for i, s in enumerate(STATIONS)]
        self.by_id = {}
        for st in self.stations:
            net, sta = st.code.split(".")
            self.by_id[f"{sta:<5}{st.loc:<2}{st.cha}{net:<2}"] = st
        self.quakes, self.quakes_at = [], 0.0
        self.filled = asyncio.Event()
        self.saved = time.time()
        self.load()

    def load(self):
        try:
            z = np.load(CACHE, allow_pickle=False)
            for st in self.stations:
                for k in ("dst", "dlo", "dhi", "lst", "dlp", "sst", "scode"):
                    a = z[f"{st.i}_{k}"]
                    if a.shape == getattr(st, k).shape:
                        setattr(st, k, a)
            for st, ev in zip(self.stations, json.loads(str(z["events"]))):
                st.events = ev
        except (OSError, KeyError, ValueError):
            pass

    def save(self):
        try:
            LOGS.mkdir(exist_ok=True)
            arrays = {f"{st.i}_{k}": getattr(st, k) for st in self.stations for k in ("dst", "dlo", "dhi", "lst", "dlp", "sst", "scode")}
            tmp = CACHE.with_suffix(".tmp.npz")
            np.savez_compressed(tmp, events=json.dumps([st.events for st in self.stations]), **arrays)
            tmp.replace(CACHE)
        except OSError as exc:
            log.warning("cache not saved: %s", exc)

    async def sensitivity(self):
        for st in self.stations:
            net, sta = st.code.split(".")
            try:
                r = await self.http.get(STATION, params=dict(net=net, sta=sta, loc=st.loc, cha=st.cha, level="channel",
                                                             format="text"), headers=UA, timeout=30)
                rows = [x.split("|") for x in r.text.splitlines() if x and not x.startswith("#")]
                rows = [x for x in rows if len(x) > 16 and not x[16].strip()] or rows
                if r.status_code == 200 and rows and float(rows[-1][11]) > 0:
                    st.sens = float(rows[-1][11])
            except (httpx.HTTPError, ValueError, IndexError) as exc:
                log.warning("sensitivity for %s unavailable: %s", st.code, exc)

    async def archive(self, st, start, end, chain):
        net, sta = st.code.split(".")
        fmt = "%Y-%m-%dT%H:%M:%S"
        try:
            r = await self.http.get(ARCHIVE, params=dict(
                net=net, sta=sta, loc=st.loc, cha=st.cha, format="miniseed",
                starttime=datetime.fromtimestamp(start, UTC).strftime(fmt),
                endtime=datetime.fromtimestamp(end, UTC).strftime(fmt)), headers=UA, timeout=90)
            if r.status_code != 200:
                return
            for t0, fs, counts in await asyncio.to_thread(records, r.content):
                await asyncio.to_thread(chain.feed, t0, fs, counts)
        except (httpx.HTTPError, ValueError, struct.error) as exc:
            log.warning("archive %s: %s", st.code, exc)

    async def backfill(self):
        """Fill what the cache lacks: the newest hour first, then one pass from the oldest missing hour on."""
        now = time.time()
        await self.sensitivity()
        newest = []
        for st in self.stations:
            have = st.sst[st.sst > 0]
            newest.append(float(have.max() + 1) * SSEC if len(have) else 0)
        for st in self.stations:
            await self.archive(st, now - 3600, now, Chain(st))
            st.settle(time.time())
        self.filled.set()
        for st, had in zip(self.stations, newest):
            hour = max(now - self.hours * 3600, had - 1800)
            chain = Chain(st)
            while hour < now:
                await self.archive(st, hour, min(now, hour + 3600), chain)
                st.settle(time.time())
                hour += 3600
                await asyncio.sleep(0.3)
            st.lists_changed = True
        self.save()
        log.info("history filled")

    async def listen(self):
        while True:
            try:
                async with websockets.connect(STREAM, subprotocols=["SeedLink3.1"], ping_interval=None,
                                              open_timeout=20, close_timeout=5) as socket:
                    since = datetime.fromtimestamp(time.time() - 840, UTC).strftime("%Y,%m,%d,%H,%M,%S")
                    for st in self.stations:
                        net, sta = st.code.split(".")
                        for command in (f"STATION {sta} {net}", f"SELECT {st.loc}{st.cha}.D", f"TIME {since}"):
                            await socket.send((command + "\r").encode())
                            if (await asyncio.wait_for(socket.recv(), 15)).strip() != b"OK":
                                raise ValueError(f"SeedLink refused {command}")
                    await socket.send(b"END\r")
                    log.info("listening to %s", ", ".join(st.code for st in self.stations))
                    while True:
                        packet = await asyncio.wait_for(socket.recv(), 120)
                        if len(packet) < 72 or packet[:2] != b"SL":
                            continue
                        r = record(packet[8:])
                        st = self.by_id.get(r[0]) if r else None
                        if st:
                            st.live.feed(r[1], r[2], r[3], live=True)
            except (OSError, ValueError, TimeoutError, struct.error, WebSocketException) as exc:
                log.warning("SeedLink disconnected: %s", exc)
                await asyncio.sleep(20)

    async def earthquakes(self):
        if time.time() - self.quakes_at < 60:
            return
        self.quakes_at = time.time()
        try:
            r = await self.http.get(USGS, headers=UA, timeout=30)
            r.raise_for_status()
            rows = []
            for f in r.json().get("features") or []:
                p, g = f.get("properties") or {}, (f.get("geometry") or {}).get("coordinates") or []
                if len(g) < 3 or p.get("mag") is None or p.get("time") is None:
                    continue
                if (p.get("type") or "earthquake") != "earthquake":
                    continue
                short, place = region(p.get("place"))
                rows.append({"id": str(f.get("id") or "")[:15] or "-", "lat": float(g[1]), "lon": float(g[0]),
                             "depth": float(g[2] or 0), "mag": float(p["mag"]), "t": p["time"] / 1000.0,
                             "region": short or "UNNAMED", "place": place or "UNNAMED"})
            self.quakes = rows
        except (httpx.HTTPError, ValueError) as exc:
            log.warning("USGS feed: %s", exc)

    def tick(self):
        now = time.time()
        for st in self.stations:
            st.settle(now)
            st.match(self.quakes, now)
        if now - self.saved > 600 and self.filled.is_set():
            self.saved = now
            self.save()

    @staticmethod
    def clock():
        return f"now\t{int(time.time())}\t{int(datetime.now().astimezone().utcoffset().total_seconds())}"

    def snapshot(self):
        now = time.time()
        msgs = [self.clock()]
        for st in self.stations:
            msgs += st.snapshot(now)
        return msgs

    def update(self):
        lines = [self.clock()]
        for st in self.stations:
            lines += st.update()
        return "\n".join(lines)


async def run(args):
    screen = None if args.print else Screen(args.host, "set_seismograph", "sensecap-seismograph")
    if screen:
        await screen.start()
    async with httpx.AsyncClient(follow_redirects=True) as http:
        rec = Recorder(http, args.hours)
        tasks = [asyncio.create_task(rec.listen()), asyncio.create_task(rec.backfill())]
        try:
            if args.print:
                await tasks[1]
                await asyncio.sleep(25)
                await rec.earthquakes()
                rec.tick()
                for msg in rec.snapshot():
                    print(msg)
                while not args.once:
                    await asyncio.sleep(2)
                    rec.tick()
                    print(rec.update())
                return
            sent, snap_at, was_done = None, 0.0, False
            while True:
                await rec.earthquakes()
                rec.tick()
                service = screen.service
                if service is None:
                    sent = None
                elif rec.filled.is_set():
                    done = tasks[1].done()
                    if service is not sent or time.time() - snap_at > 1800 or done != was_done:
                        ok = True          # everything again: new connection, history just completed, or half-hourly
                        for msg in rec.snapshot():
                            ok = ok and await screen.send(msg)
                        if ok:
                            sent, snap_at, was_done = service, time.time(), done
                            if args.once:
                                return
                    else:
                        await screen.send(rec.update())
                await asyncio.sleep(2)
        finally:
            for t in tasks:
                t.cancel()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--host", default="sensecap-seismograph.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="one full snapshot, then exit")
    ap.add_argument("--hours", type=float, default=24, help="history to fetch on first start")
    args = ap.parse_args()
    setup_logging("seismograph", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
