"""Feeds the Airfield firmware (airfield.yaml): seven airfields and their live weather reports.

Sources (all free, no key):
  aviationweather.gov data API   METAR (current and the last 25 hours) and TAF for each station (NOAA / NWS
                                 Aviation Weather Center, US Government, public domain). One METAR request every
                                 5 minutes and one TAF request every 15 for all stations together.
  Local plane service            Portland's real traffic: SDR Multitool's always-on ADS-B service on this PC
                                 (http://127.0.0.1:8074/data/aircraft.json?net=1, the same one planes.py reads).
  adsb.fi open data              real traffic everywhere else, and at Portland when the local service is not
                                 answering (https://opendata.adsb.fi, community ADS-B receivers). Asked only for
                                 the field on screen (the firmware's Field text sensor, or --field), one request
                                 every 15 s; after a "slow down" answer it is left alone for two minutes.
  An aircraft low on a runway's line, descending towards the field or climbing away from it, sends an `ev` line
  so the screen plays that landing or take-off, and the scene turns to the runway it used. With no traffic data
  for a field its `ap` line says live 0: the screen shows no aircraft and NO LIVE TRAFFIC DATA.
  Runway headings                true headings from OurAirports (public domain), copied into STATIONS below.
  Sun and moon                   computed here for each airfield.
Greenville, Maine: the scene is the seaplane base on Moosehead Lake (52B, water lanes 14W/32W and 18W/36W). Its
weather is KGNR, the automated station at Greenville Municipal (3B1) two miles away, which reports wind,
temperature and pressure only; sky and visibility there are borrowed from Millinocket (KMLT) and the forecast
from Bangor's TAF (KBGR), and the decoded page says so.
What is invented: the trucks, and which way the camera faces (always square to the active runway, so the
backdrop is the same whichever runway is in use). No aircraft are invented.

Each message to the `set_airfield` action is tab-separated lines (empty field = missing):
  sky  unix_time moon_phase(0 new .5 full)
  ap   id name icao kind lat lon cat(V M I L) age_min wdir(empty = variable) wind_kt gust_kt vis_sm ceiling_ft
       temp_c dew_c altim_inhg precip(0 none 1 rain 2 snow 3 freezing rain 4 ice pellets) intensity(0..1)
       thunder(0/1) fog(0/1) snow_on_ground(0/1) runway runway_true_heading camera_heading headwind_kt
       crosswind_kt below_minimums(0/1) one_way(0/1) live(0/1) sun_el sun_az moon_el moon_az local_min month
       raw_wind next_change weather_text
  cl   id cover:base_ft:type,...    cloud layers, lowest first (cover FEW SCT BKN OVC VV; type TCU CB or empty)
  tl   id observed24 forecast24     one letter an hour (V M I L or -), oldest first / next hour first
  dl   id kind(o report, f forecast) text    the decoded page, in order
  ev   id kind(A arrival, D departure) callsign type shape(J R B P or empty) runway
                                    a real aircraft, sent as it happens
One message carries the sky line, then one message per airfield.

Run: uv run python -m sensecap.airfield [--host sensecap-airfield.local] [--print] [--once] [--field bos]
     uv run python -m sensecap.airfield --make-map   (prints the map arrays for firmware/airfield_map.h)
"""
import argparse
import asyncio
import json
import logging
import math
import re
import time
from datetime import datetime
from zoneinfo import ZoneInfo

import httpx

from . import LOGS
from .buoys import moon_pos, sun_pos
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.airfield")

UA = {"User-Agent": "sensecap-airfield/0.1"}
AWC = "https://aviationweather.gov/api/data/"
PLANESVC = "http://127.0.0.1:8074/data/aircraft.json?net=1"    # the PC's own plane service (Portland only)
ADSBFI = "https://opendata.adsb.fi/api/v2/lat/{lat}/lon/{lon}/dist/{nm}"   # open data, no key
CACHE = LOGS / "airfield_cache.json"
METAR_EVERY, TAF_EVERY, SEND_EVERY, PLANES_EVERY = 300.0, 900.0, 60.0, 5.0
# Real traffic. adsb.fi is asked only for the field on screen, one request every NET_EVERY seconds (its limit is one
# a second), and left alone for NET_BACKOFF after it says to slow down. A field's traffic counts as live for
# LIVE_FOR seconds after a good answer. The scene stays on the runway a real movement used for RWY_HOLD seconds;
# while that runway has had a movement in the last RWY_QUIET seconds, movements on crossing runways are not shown.
NET_EVERY, NET_BACKOFF, LIVE_FOR, RWY_HOLD, RWY_QUIET = 15.0, 120.0, 60.0, 1200.0, 180.0
FINAL_FT = 600      # an arrival is sent to the screen once it is this low (or lost from view lower on the approach)
ELEV_FT = {"pwm": 76, "bgr": 192, "bos": 20, "ack": 47, "den": 5434, "ase": 7820, "gnr": 1029}
REACH_NM = {"bos": 6.0, "den": 7.0}     # how far out to look for aircraft on a runway's line (default 4)
REGIONAL = ("CRJ", "E13", "E14", "E17", "E75", "E19", "E29", "BCS", "A22", "F70", "F10", "RJ", "B46")
PROPS = ("DH8", "AT4", "AT7", "SF3", "B19", "PC12", "C20", "BE2", "B35", "BE3", "BE5", "BE9", "SW4", "E12", "PA", "TBM",
         "DHC", "C40", "SR2", "M20", "DA4", "DA6")
BIZJETS = ("GL", "G1", "G2", "C25", "C5", "C6", "C7", "CL", "E35", "E50", "E55", "E54", "F2", "F9", "FA", "LJ", "H25",
           "PC24", "HDJ", "BE40", "PRM", "SF50")

# id, name, icao, kind, time zone, lat, lon, camera side, runways (low end name, low end true heading, high end name),
# sky station (when the weather station reports no sky), TAF station, minimums (ceiling ft, visibility sm), one way
STATIONS = [
    ("pwm", "PORTLAND JETPORT", "KPWM", "P", "America/New_York", 43.646, -70.309, -1,
     [("29", 275, "11"), ("36", 343, "18")], None, "KPWM", (200, 0.5), False),
    ("bgr", "BANGOR", "KBGR", "B", "America/New_York", 44.807, -68.828, -1,
     [("33", 314, "15")], None, "KBGR", (200, 0.5), False),
    ("bos", "BOSTON LOGAN", "KBOS", "S", "America/New_York", 42.363, -71.006, 1,
     [("27", 257, "9"), ("22L", 200, "4R"), ("33L", 315, "15R"), ("32", 305, "14")], None, "KBOS", (200, 0.5), False),
    ("ack", "NANTUCKET", "KACK", "N", "America/New_York", 41.253, -70.060, 1,
     [("24", 225, "6"), ("33", 315, "15"), ("30", 287, "12")], None, "KACK", (200, 0.5), False),
    ("den", "DENVER", "KDEN", "D", "America/Denver", 39.862, -104.673, 1,
     [("34L", 1, "16R"), ("35L", 1, "17R"), ("25", 271, "7"), ("26", 271, "8")], None, "KDEN", (200, 0.5), False),
    ("ase", "ASPEN", "KASE", "A", "America/Denver", 39.223, -106.869, 1,
     [("15", 160, "33")], None, "KASE", (1500, 3.0), True),
    ("gnr", "GREENVILLE SEAPLANE", "KGNR", "G", "America/New_York", 45.462, -69.595, 1,
     [("32W", 302, "14W"), ("36W", 342, "18W")], "KMLT", "KBGR", (1000, 3.0), False),
]
COVER_WORD = {"FEW": "FEW CLOUDS", "SCT": "SCATTERED CLOUD", "BKN": "BROKEN CLOUD", "OVC": "OVERCAST", "VV": "SKY HIDDEN"}
POINTS = ["NORTH", "NORTHEAST", "EAST", "SOUTHEAST", "SOUTH", "SOUTHWEST", "WEST", "NORTHWEST"]
WX_WORD = [("FZRA", "FREEZING RAIN"), ("FZDZ", "FREEZING DRIZZLE"), ("FZFG", "FREEZING FOG"), ("TS", "THUNDERSTORM"),
           ("BLSN", "BLOWING SNOW"), ("SHSN", "SNOW SHOWERS"), ("SHRA", "SHOWERS"), ("SN", "SNOW"), ("SG", "SNOW GRAINS"),
           ("PL", "ICE PELLETS"), ("GR", "HAIL"), ("RA", "RAIN"), ("DZ", "DRIZZLE"), ("UP", "PRECIPITATION"),
           ("FG", "FOG"), ("BR", "MIST"), ("HZ", "HAZE"), ("FU", "SMOKE"), ("DU", "DUST"), ("SQ", "SQUALLS")]


def num(v, default=None):
    try:
        return float(v)
    except (TypeError, ValueError):
        return default


def vis_sm(v):
    if isinstance(v, str):
        v = v.strip().rstrip("+")
    return num(v)


def layers(m: dict) -> list[tuple[str, int, str]]:
    """Cloud layers (cover, base ft, type) from a METAR or TAF period; types and VV come from the raw text."""
    out = []
    raw = m.get("rawOb") or ""
    types = {int(b) * 100: t for b, t in re.findall(r"(?:FEW|SCT|BKN|OVC)(\d{3})(TCU|CB)", raw.split(" RMK")[0])}
    for c in m.get("clouds") or []:
        cover, base = c.get("cover"), c.get("base")
        if cover in ("FEW", "SCT", "BKN", "OVC") and base is not None:
            out.append((cover, int(base), c.get("type") or types.get(int(base), "")))
        elif cover in ("OVX", "VV"):
            out.append(("VV", int(base or (m.get("vertVis") or 0) or 0), ""))
    vv = re.search(r"\bVV(\d{3})\b", raw.split(" RMK")[0])
    if vv and not any(c[0] == "VV" for c in out):
        out.append(("VV", int(vv.group(1)) * 100, ""))
    if m.get("vertVis") is not None and not out:
        out.append(("VV", int(m["vertVis"]) * (100 if m["vertVis"] < 100 else 1), ""))
    return sorted(out, key=lambda c: c[1])[:4]


def ceiling(ls) -> int | None:
    return min((b for c, b, _ in ls if c in ("BKN", "OVC", "VV")), default=None)


def category(vis, ceil) -> str:
    if vis is None and ceil is None:
        return "-"
    v, c = (99 if vis is None else vis), (99999 if ceil is None else ceil)
    if v < 1 or c < 500:
        return "L"
    if v < 3 or c < 1000:
        return "I"
    if v <= 5 or c <= 3000:
        return "M"
    return "V"


CAT_WORD = {"V": "VFR", "M": "MVFR", "I": "IFR", "L": "LIFR", "-": ""}


def wx_words(wx: str) -> list[str]:
    out = []
    for tok in (wx or "").split():
        heavy, light = tok.startswith("+"), tok.startswith("-")
        body = tok.lstrip("+-").removeprefix("VC")
        for key, word in WX_WORD:
            if key in body:
                w = ("HEAVY " if heavy else "LIGHT " if light else "") + word if word not in ("FOG", "MIST", "HAZE") else word
                if w not in out:
                    out.append(w)
                body = body.replace(key, "")
    return out


def precip_of(wx: str) -> tuple[int, float, bool, bool]:
    """(kind, intensity, thunder, fog) from a weather string."""
    s = wx or ""
    kind = 0
    if "FZRA" in s or "FZDZ" in s:
        kind = 3
    elif "PL" in s:
        kind = 4
    elif re.search(r"(?<!BL)(?<!DR)SN|SG", s):
        kind = 2
    elif "RA" in s or "DZ" in s or "UP" in s or "GR" in s:
        kind = 1
    inten = 0.0
    if kind:
        tok = next((t for t in s.split() if any(k in t for k in ("RA", "SN", "DZ", "PL", "SG", "UP", "GR"))), "")
        inten = 0.95 if tok.startswith("+") else 0.35 if tok.startswith("-") else 0.65
        if "DZ" in tok and "RA" not in tok:
            inten = min(inten, 0.3)
    return kind, inten, "TS" in s, bool(re.search(r"\bFG|FZFG|BCFG|MIFG|PRFG", s))


def hour_text(t: float, tz: str) -> str:
    return datetime.fromtimestamp(t, ZoneInfo(tz)).strftime("%I %p").lstrip("0")


def clock_text(t: float, tz: str) -> str:
    return datetime.fromtimestamp(t, ZoneInfo(tz)).strftime("%I:%M %p").lstrip("0")


def wind_parts(hdg: float, wdir, wspd) -> tuple[float, float]:
    """Headwind and crosswind (kt) on a runway heading; crosswind positive from the right."""
    if wdir is None or not wspd:
        return 0.0, 0.0
    a = math.radians(wdir - hdg)
    return wspd * math.cos(a), wspd * math.sin(a)


def camera(st, name) -> float:
    """Camera heading for a runway end: square to that runway, from the field's camera side."""
    base = next(h for lo, h, hi in st[8] if name in (lo, hi))
    return (base + 90 * st[7]) % 360


def turn(a: float, b: float) -> float:
    """Smallest angle between two headings."""
    return abs((a - b + 180) % 360 - 180)


def shape_of(a: dict) -> str:
    """The firmware's aircraft drawing for a real aircraft: J airliner, R regional jet, B business jet, P propeller."""
    t, cat = (a.get("t") or "").upper(), str(a.get("category") or "").upper()
    if t.startswith(BIZJETS):
        return "B"
    if t.startswith(PROPS) or (t[:1] == "C" and t[1:3].isdigit()):
        return "P"
    if t.startswith(REGIONAL):
        return "R"
    if cat in ("A3", "A4", "A5") or any(w in cat for w in ("LARGE", "HEAVY", "HIGH VORTEX")):
        return "J"
    if cat == "A2" or "SMALL" in cat:
        return "B"
    if cat == "A1" or "LIGHT" in cat:
        return "P"
    return ""


def pick_runway(st, wdir, wspd, gust):
    """The runway end with the most headwind; the first listed when calm or variable."""
    runways, one_way = st[8], st[12]
    ends = []
    for lo, hdg, hi in runways:
        ends.append((lo, hdg))
        if not one_way:
            ends.append((hi, (hdg + 180) % 360))
    if wdir is None or (wspd or 0) < 3 or one_way:
        name, hdg = ends[0]
    else:
        name, hdg = max(ends, key=lambda e: wind_parts(e[1], wdir, wspd)[0])
    return name, hdg, camera(st, name)


def period_summary(p: dict) -> dict:
    ls = layers(p)
    vis, ceil = vis_sm(p.get("visib")), ceiling(ls)
    kind, inten, ts, fog = precip_of(p.get("wxString") or "")
    return {"from": p.get("timeFrom"), "to": p.get("timeTo"), "change": p.get("fcstChange"), "vis": vis, "ceil": ceil,
            "cat": category(vis, ceil), "precip": kind, "ts": ts, "fog": fog, "wx": p.get("wxString") or "",
            "wdir": p.get("wdir"), "wspd": p.get("wspd"), "gust": p.get("wgst"), "layers": ls}


PRECIP_WORD = {1: "RAIN", 2: "SNOW", 3: "FREEZING RAIN", 4: "ICE PELLETS"}


def next_change(now_state: dict, taf: dict | None, now: float, tz: str) -> str:
    """The first forecast period that changes what matters, in plain words."""
    if not taf:
        return "NO FORECAST"
    periods = [period_summary(p) for p in taf.get("fcsts") or []]
    cur = now_state
    for p in periods:
        if not p["from"] or p["from"] <= now + 900 or p["change"] in ("TEMPO", "PROB"):
            continue
        by = "BY " + hour_text(p["from"], tz)
        if p["ts"] and not cur["ts"]:
            return f"THUNDERSTORMS {by}"
        if p["precip"] and p["precip"] != cur["precip"]:
            return f"{PRECIP_WORD[p['precip']]} {by}"
        if cur["precip"] and not p["precip"]:
            return f"{PRECIP_WORD[cur['precip']]} ENDING {by}"
        if p["fog"] and not cur["fog"]:
            return f"FOG {by}"
        order = "LIMV"
        if p["cat"] in order and cur["cat"] in order and p["cat"] != cur["cat"]:
            worse = order.index(p["cat"]) < order.index(cur["cat"])
            return f"{'LOWERING' if worse else 'IMPROVING'} TO {CAT_WORD[p['cat']]} {by}"
        g, cg = p["gust"] or 0, cur.get("gust") or 0
        if g >= 20 and g >= cg + 8:
            return f"GUSTS {int(g)} KT {by}"
        if cg >= 20 and not g and (p["wspd"] or 0) < 15:
            return f"WIND EASING {by}"
    end = taf.get("validTimeTo")
    return f"NO CHANGE THROUGH {hour_text(end, tz)}" if end else "NO CHANGE"


def taf_cat_at(taf: dict | None, t: float) -> str:
    if not taf:
        return "-"
    cat = "-"
    for p in taf.get("fcsts") or []:
        if p.get("fcstChange") in ("TEMPO", "PROB") or not p.get("timeFrom"):
            continue
        if p["timeFrom"] <= t < (p.get("timeTo") or t + 1):
            s = period_summary(p)
            if s["vis"] is not None or s["layers"] or p.get("fcstChange") != "BECMG":
                cat = s["cat"] if s["cat"] != "-" else "V"
    return cat


class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.metars: dict[str, list[dict]] = {}     # icao -> newest first
        self.tafs: dict[str, dict] = {}
        self.metar_at = self.taf_at = self.planes_at = self.net_at = self.net_block = self.local_ok = 0.0
        self.field = STATIONS[0][0]                  # the field on screen: the only one traffic is fetched for
        self.live_at: dict[str, float] = {}          # field -> last good traffic answer
        self.live_sent: dict[str, bool] = {}         # field -> the live flag the screen last got
        self.source: dict[str, str] = {}             # field -> where its traffic came from
        self.rwy_use: dict[str, tuple[str, float, float]] = {}   # field -> runway end, heading, last real movement
        self.alts: dict[str, tuple[float, float]] = {}           # hex -> altitude, time (for a missing climb rate)
        self.near: dict[str, list[str]] = {}         # field -> the aircraft seen close in, in words (--print)
        self.resend = False
        self.finals: dict[str, tuple[str, tuple, float]] = {}    # arrivals on the approach, not yet shown
        self.seen: dict[str, float] = {}
        try:
            c = json.loads(CACHE.read_text(encoding="utf-8"))
            self.metars, self.tafs = c.get("metars", {}), c.get("tafs", {})
        except (OSError, ValueError):
            pass

    async def poll(self, force=False):
        now = time.time()
        changed = False
        wx_ids = sorted({s[2] for s in STATIONS} | {s[9] for s in STATIONS if s[9]})
        if force or now - self.metar_at >= METAR_EVERY:
            self.metar_at = now
            try:
                r = await self.http.get(AWC + "metar", params={"ids": ",".join(wx_ids), "format": "json", "hours": 25},
                                        headers=UA, timeout=30)
                r.raise_for_status()
                got: dict[str, list[dict]] = {}
                for m in r.json():
                    got.setdefault(m["icaoId"], []).append(m)
                for k, v in got.items():
                    self.metars[k] = sorted(v, key=lambda m: -m["obsTime"])
                changed = bool(got)
                log.info("METAR: %s", ", ".join(f"{k} {len(v)}" for k, v in sorted(got.items())))
            except Exception as exc:
                log.warning("METAR failed: %s", exc)
        if force or now - self.taf_at >= TAF_EVERY:
            self.taf_at = now
            try:
                r = await self.http.get(AWC + "taf", params={"ids": ",".join(sorted({s[10] for s in STATIONS})), "format": "json"},
                                        headers=UA, timeout=30)
                r.raise_for_status()
                for t in r.json():
                    self.tafs[t["icaoId"]] = t
                changed = True
            except Exception as exc:
                log.warning("TAF failed: %s", exc)
        if changed:
            try:
                LOGS.mkdir(exist_ok=True)
                CACHE.write_text(json.dumps({"metars": self.metars, "tafs": self.tafs}), encoding="utf-8")
            except OSError:
                pass

    def show(self, sid: str):
        """The screen says which field it is showing."""
        if sid != self.field and any(s[0] == sid for s in STATIONS):
            log.info("field on screen: %s", sid)
            self.field = sid
            self.net_at = min(self.net_at, time.time() - NET_EVERY + 2)     # ask soon, still inside the limit

    def live(self, sid: str, now: float) -> bool:
        return now - self.live_at.get(sid, 0) < LIVE_FOR

    async def real_traffic(self) -> list[str]:
        """Real arrivals and departures at the field on screen, each reported once. Portland comes from the local
        plane service when it answers; everything else (and Portland without it) from adsb.fi open data."""
        now = time.time()
        st = next(s for s in STATIONS if s[0] == self.field)
        sid, aircraft = st[0], None
        if sid == STATIONS[0][0]:
            if now - self.planes_at < PLANES_EVERY:
                return []
            self.planes_at = now
            try:
                r = await self.http.get(PLANESVC, timeout=2)
                r.raise_for_status()
                aircraft = r.json().get("aircraft", [])
                self.local_ok, self.source[sid] = now, "local plane service"
            except Exception:
                if now - self.local_ok < 20:
                    return []
        if aircraft is None:
            if now < self.net_block or now - self.net_at < NET_EVERY:
                self.live_changed(sid, now)
                return []
            self.net_at = now
            try:
                r = await self.http.get(ADSBFI.format(lat=st[5], lon=st[6], nm=int(REACH_NM.get(sid, 4.0) + 2)),
                                        headers=UA, timeout=10)
                if r.status_code == 429:
                    self.net_block = now + NET_BACKOFF
                    log.warning("adsb.fi asked us to slow down; no traffic for %d s", NET_BACKOFF)
                    self.live_changed(sid, now)
                    return []
                r.raise_for_status()
                got = r.json()
                aircraft = got.get("aircraft", got.get("ac"))       # the key has had both names
                if aircraft is None:
                    raise ValueError("no aircraft list in the answer")
                self.source[sid] = "adsb.fi"
            except Exception as exc:
                log.info("adsb.fi failed: %s", exc)
                self.live_changed(sid, now)
                return []
        self.live_at[sid] = now
        out = self.movements(st, aircraft, now)
        self.live_changed(sid, now)
        return out

    def live_changed(self, sid: str, now: float):
        """Ask for a fresh send when the field on screen gains or loses its live traffic."""
        if self.live_sent.get(sid) != self.live(sid, now):
            self.resend = True

    def emit(self, st, key: str, ev: tuple, now: float, out: list[str]):
        kind, call, typ, shape, name, hdg, rwy = ev
        sid = st[0]
        if not st[12]:      # the scene shows one runway: follow the traffic, but do not flip between crossing ones
            use = self.rwy_use.get(sid)
            if use and now - use[2] < RWY_QUIET and turn(camera(st, use[0]), camera(st, name)) % 180 > 10:
                log.info("real %s on %s at %s not shown (watching %s)", kind, name, st[2], use[0])
                self.seen[key] = now
                return
            if not use or use[0] != name:
                self.resend = True
            self.rwy_use[sid] = (name, hdg, now)
        self.seen[key] = now
        out.append("\t".join(["ev", sid, kind, call, typ, shape, rwy]))
        log.info("real %s at %s: %s %s runway %s", "arrival" if kind == "A" else "departure", st[2], call, typ, rwy)

    def movements(self, st, aircraft: list[dict], now: float) -> list[str]:
        """Aircraft low on a runway's line: descending towards the field is an arrival, climbing away a departure.
        A departure is sent at once, an arrival when it is about to touch down."""
        sid = st[0]
        ends = [e for lo, hdg, hi in st[8] for e in ((lo, hdg), (hi, (hdg + 180) % 360))]
        reach, elev = REACH_NM.get(sid, 4.0), ELEV_FT.get(sid, 0)
        out, near = [], []
        for a in aircraft:
            lat, lon, alt = num(a.get("lat")), num(a.get("lon")), num(a.get("alt_baro"))
            if lat is None or lon is None or alt is None or num(a.get("seen"), 99) > 15 or a.get("category") == "A7":
                continue        # no position, on the ground, stale, or a helicopter
            hexid, track = str(a.get("hex")), num(a.get("track"))
            vr = num(a.get("baro_rate"), num(a.get("geom_rate")))
            was = self.alts.get(hexid)
            self.alts[hexid] = (alt, now)
            if vr is None and was and 4 < now - was[1] < 90:
                vr = (alt - was[0]) / (now - was[1]) * 60
            dn, de = (lat - st[5]) * 60, (lon - st[6]) * 60 * math.cos(math.radians(st[5]))
            dist, agl = math.hypot(dn, de), alt - elev
            if dist > reach or agl > 2500 or track is None or vr is None:
                continue
            fit = min(turn(track, h) for _, h in ends)
            if fit > 20:
                continue
            names = [n for n, h in ends if turn(track, h) <= fit + 8]
            name, hdg = names[0], next(h for n, h in ends if n == names[0])
            inbound = (dn * math.cos(math.radians(track)) + de * math.sin(math.radians(track))) < 0
            kind = "A" if inbound and vr < -150 and agl < 1800 else "D" if not inbound and vr > 300 else ""
            call = clean((a.get("flight") or a.get("r") or "").strip(), 8)
            typ = clean((a.get("t") or "").strip(), 4)
            near.append(f"{call or hexid} {typ} {agl:.0f} ft, {dist:.1f} nm, track {track:.0f}, {vr:+.0f} fpm, "
                        f"runway {'/'.join(names)}: {'arrival' if kind == 'A' else 'departure' if kind == 'D' else 'neither'}")
            key = f"{sid}{hexid}{kind}"
            if not kind or now - self.seen.get(key, 0) < 900:
                continue
            ev = (kind, call, typ, shape_of(a), name, hdg, "/".join(names)[:9])
            if kind == "A" and agl >= FINAL_FT:     # on the approach: wait until it is about to touch down
                self.finals[key] = (sid, ev, now)
                continue
            self.finals.pop(key, None)
            self.emit(st, key, ev, now, out)
        for key, (fsid, ev, t) in list(self.finals.items()):
            if fsid == sid and 20 < now - t:        # lost from view low on the approach: it is landing now
                del self.finals[key]
                if now - t < 120:
                    self.emit(st, key, ev, now, out)
        self.near[sid] = near
        if len(self.alts) > 2000:
            self.alts = {k: v for k, v in self.alts.items() if now - v[1] < 300}
        return out


def f(v, nd=1):
    if v is None:
        return ""
    if isinstance(v, str):
        return v
    return f"{v:.{nd}f}"


def decode(st, m, sky, ls, vis, ceil, cat, taf, now) -> list[str]:
    tz = st[4]
    out = [f"o\tOBSERVED {clock_text(m['obsTime'], tz)}"]
    wdir, wspd, gust = m.get("wdir"), m.get("wspd") or 0, m.get("wgst")
    if not wspd:
        out.append("o\tWIND CALM")
    else:
        frm = "VARIABLE WIND" if not isinstance(wdir, (int, float)) else \
            f"WIND FROM THE {POINTS[int((wdir + 22.5) % 360 // 45)]} ({int(wdir):03d})"
        out.append(f"o\t{frm} {int(wspd)} KT" + (f" GUST {int(gust)}" if gust else ""))
    if vis is not None:
        out.append("o\tVISIBILITY " + ("10 MILES OR MORE" if vis >= 10 else f"{vis:g} MILE{'S' if vis != 1 else ''}"))
    words = wx_words(m.get("wxString") or "")
    if words:
        out.append("o\t" + ", ".join(words[:3]))
    if not ls and vis is not None:
        out.append("o\tSKY CLEAR")
    for c, b, t in ls[:3]:
        extra = " TOWERING CUMULUS" if t == "TCU" else " THUNDERCLOUD" if t == "CB" else ""
        out.append(f"o\t{COVER_WORD[c]} AT {b:,} FT{extra}")
    if sky is not m:
        out.append(f"o\tSKY AND VISIBILITY FROM {sky['icaoId']}")
    t, d = m.get("temp"), m.get("dewp")
    if t is not None:
        out.append(f"o\tTEMPERATURE {t * 1.8 + 32:.0f}*F ({t:.0f}*C)" + (f" DEW {d * 1.8 + 32:.0f}*F" if d is not None else ""))
    if m.get("altim"):
        out.append(f"o\tALTIMETER {m['altim'] * 0.02953:.2f} IN ({m['altim']:.0f} MB)")
    out = out[:9]
    if taf:
        n = 0
        for p in taf.get("fcsts") or []:
            if (p.get("timeTo") or 0) <= now or n >= 5:
                continue
            s = period_summary(p)
            head = {"TEMPO": "AT TIMES", "PROB": "CHANCE", "BECMG": "BY"}.get(p.get("fcstChange"), "FROM")
            when = "NOW" if (p.get("timeFrom") or 0) <= now and head == "FROM" else f"{head} {hour_text(p['timeFrom'], tz)}"
            bits = []
            if s["wspd"] is not None:
                wd = s["wdir"]
                bits.append(("VRB" if not isinstance(wd, (int, float)) else f"{int(wd):03d}") + f" {int(s['wspd'])}"
                            + (f"G{int(s['gust'])}" if s["gust"] else "") + " KT")
            w = wx_words(s["wx"])
            if w:
                bits.append(w[0])
            if s["ceil"] is not None:
                bits.append(f"CIG {s['ceil']}")
            if s["cat"] != "-":
                bits.append(CAT_WORD[s["cat"]])
            out.append(f"f\t{when}: " + ", ".join(bits))
            n += 1
        if taf["icaoId"] != st[2]:
            out.append(f"f\tFORECAST IS FOR {taf['icaoId']}")
    return out


def build(feed: Feed) -> tuple[list[str], list[dict]]:
    now = time.time()
    _, _, phase = moon_pos(now, STATIONS[0][5], STATIONS[0][6])
    msgs = [f"sky\t{int(now)}\t{phase:.3f}"]
    recs = []
    for st in STATIONS:
        sid, name, icao, kind, tz, lat, lon, _, _, sky_id, taf_id, mins, one_way = st
        obs = feed.metars.get(icao) or []
        m = obs[0] if obs and now - obs[0]["obsTime"] < 3 * 3600 else None
        if not m:
            continue
        sky_obs = feed.metars.get(sky_id) or [] if sky_id else obs
        sky = sky_obs[0] if sky_obs and now - sky_obs[0]["obsTime"] < 3 * 3600 else m
        taf = feed.tafs.get(taf_id)
        if taf and (taf.get("validTimeTo") or 0) < now:
            taf = None
        ls = layers(sky)
        vis, ceil = vis_sm(sky.get("visib")), ceiling(ls)
        cat = category(vis, ceil)
        wx = (m.get("wxString") or "") + ((" " + (sky.get("wxString") or "")) if sky is not m else "")
        pk, inten, ts, fog = precip_of(wx)
        temp = m.get("temp")
        if pk == 1 and temp is not None and temp <= -0.5:
            pk = 3
        wdir = m.get("wdir") if isinstance(m.get("wdir"), (int, float)) and m.get("wspd") else None
        wspd, gust = m.get("wspd") or 0, m.get("wgst")
        rwy, hdg, cam = pick_runway(st, wdir, wspd, gust)
        use = feed.rwy_use.get(sid)
        if use and now - use[2] < RWY_HOLD:      # real traffic is using this runway, whatever the wind says
            rwy, hdg, cam = use[0], use[1], camera(st, use[0])
        live = feed.live(sid, now)
        feed.live_sent[sid] = live
        head, cross = wind_parts(hdg, wdir, max(wspd, gust or 0))
        below = (vis is not None and vis < mins[1]) or (ceil is not None and ceil < mins[0])
        # snow lying: snow reported in the last day while at or below freezing, and it has not been warm since
        snow_ground = False
        for o in sorted((o for o in obs if now - o["obsTime"] < 86400), key=lambda o: o["obsTime"]):
            ot = o.get("temp")
            if precip_of(o.get("wxString") or "")[0] == 2 and (ot is None or ot <= 1):
                snow_ground = True
            elif ot is not None and ot > 4:
                snow_ground = False
        local = datetime.fromtimestamp(now, ZoneInfo(tz))
        raw_wind = "CALM" if not wspd else ("VRB" if wdir is None else f"{int(wdir):03d}") + f" AT {int(wspd)}" + \
            (f" GUST {int(gust)}" if gust else "")
        state = {"cat": cat, "precip": pk, "ts": ts, "fog": fog, "gust": gust}
        change = next_change(state, taf, now, tz)
        if taf and taf["icaoId"] != icao:
            change = f"{taf['icaoId'][1:]} TAF {change}"
        words = wx_words(wx)
        sel, saz = sun_pos(now, lat, lon)
        mel, maz, _ = moon_pos(now, lat, lon)
        vals = [sid, name, icao, kind, f(lat, 3), f(lon, 3), cat, f((now - m["obsTime"]) / 60, 0), f(wdir, 0), f(wspd, 0),
                f(gust, 0), f(vis, 2), f(ceil, 0), f(temp), f(m.get("dewp")), f(m["altim"] * 0.02953 if m.get("altim") else None, 2),
                str(pk), f(inten, 2), "1" if ts else "0", "1" if fog else "0", "1" if snow_ground else "0", rwy, f(hdg, 0),
                f(cam, 0), f(head, 0), f(abs(cross), 0), "1" if below else "0", "1" if one_way else "0",
                "1" if live else "0", f(sel, 2), f(saz, 1), f(mel, 2), f(maz, 1),
                str(local.hour * 60 + local.minute), str(local.month), raw_wind, clean(change, 39), clean(", ".join(words[:2]), 30)]
        lines = ["ap\t" + "\t".join(vals), f"cl\t{sid}\t" + ",".join(f"{c}:{b}:{t}" for c, b, t in ls)]
        # the day in categories: observed by the hour, then the forecast
        past = ""
        for k in range(-23, 1):
            t = now + k * 3600
            near = min(sky_obs or obs, key=lambda o: abs(o["obsTime"] - t))
            past += category(vis_sm(near.get("visib")), ceiling(layers(near))) if abs(near["obsTime"] - t) < 4000 else "-"
        ahead = "".join(taf_cat_at(taf, now + k * 3600) for k in range(1, 25))
        lines.append(f"tl\t{sid}\t{past}\t{ahead}")
        for x in decode(st, m, sky, ls, vis, ceil, cat, taf, now):
            k, _, text = x.partition("\t")
            lines.append(f"dl\t{sid}\t{k}\t{clean(text, 200)[:39].rstrip(' ,')}")
        msgs.append("\n".join(lines))
        recs.append({"id": sid, "cat": cat, "rwy": rwy})
    return msgs, recs


# ---- the map for airfield.h -------------------------------------------------------------------
# 240x240 px, equirectangular over New England, with an inset of Colorado. Kept in step with airfield.h.
MAP_LAT0, MAP_LON0, MAP_DEG_PER_PX = 43.55, -70.05, 0.0270
INS_LAT0, INS_LON0, INS_DEG_PER_PX, INS_CX, INS_CY = 39.0, -105.55, 0.105, 36, 150
NE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"


def make_map():
    """Prints MAP_PTS / MAP_RUNS for airfield_map.h from Natural Earth 1:10m (public domain)."""
    lines = []
    for name in ("ne_10m_coastline", "ne_10m_admin_1_states_provinces_lines", "ne_10m_lakes"):
        raw = LOGS / f"{name}.geojson"
        if not raw.exists():
            LOGS.mkdir(exist_ok=True)
            with httpx.Client(headers=UA, timeout=300, follow_redirects=True) as h:
                raw.write_bytes(h.get(NE + name + ".geojson").content)
        for ft in json.loads(raw.read_text(encoding="utf-8"))["features"]:
            g = ft["geometry"]
            if not g:
                continue
            kind = 1 if "admin" in name else 0
            parts = {"LineString": [g["coordinates"]], "MultiLineString": g["coordinates"],
                     "Polygon": g["coordinates"], "MultiPolygon": [r for p in g["coordinates"] for r in p]}.get(g["type"], [])
            lines += [(kind, p) for p in parts]
    kcos, icos = math.cos(math.radians(MAP_LAT0)), math.cos(math.radians(INS_LAT0))

    def main_xy(lon, lat):
        return 120 + (lon - MAP_LON0) * kcos / MAP_DEG_PER_PX, 112 - (lat - MAP_LAT0) / MAP_DEG_PER_PX

    def ins_xy(lon, lat):
        return INS_CX + (lon - INS_LON0) * icos / INS_DEG_PER_PX, INS_CY - (lat - INS_LAT0) / INS_DEG_PER_PX

    def simplify(pts, tol=0.4):
        out = [pts[0]]
        for p in pts[1:-1]:
            if math.dist(p, out[-1]) >= tol * 2:
                out.append(p)
        out.append(pts[-1])
        return out

    pts_out, runs = [], []

    def emit(kind, pts, box):
        run = []
        for p in pts + [None]:
            if p is not None and box[0] <= p[0] <= box[2] and box[1] <= p[1] <= box[3]:
                run.append(p)
            else:
                if len(run) > 1:
                    sp = simplify(run)
                    runs.append((len(pts_out), len(sp), kind))
                    pts_out.extend(sp)
                run = []

    for kind, line in lines:
        lons = [c[0] for c in line]
        if max(lons) < -115 or min(lons) > -60:
            continue
        emit(kind, [main_xy(c[0], c[1]) for c in line], (-4, -4, 244, 222))
        emit(2, [ins_xy(c[0], c[1]) for c in line], (INS_CX - 33, INS_CY - 27, INS_CX + 33, INS_CY + 27))
    print("#pragma once")
    print("// Natural Earth 1:10m coastline, state and province lines and lakes (public domain), simplified;")
    print("// units 1/8 map pixel (240x240 view). Runs: start, count, kind (0 water's edge, 1 border, 2 Colorado inset).")
    print("// Made by: python -m sensecap.airfield --make-map")
    print(f"static const int16_t MAP_PTS[{len(pts_out) * 2}] = {{")
    flat = [str(round(v * 8)) for p in pts_out for v in p]
    for i in range(0, len(flat), 20):
        print("  " + ",".join(flat[i:i + 20]) + ",")
    print("};")
    print(f"static const uint16_t MAP_RUNS[{len(runs) * 3}] = {{")
    flat = [str(v) for r in runs for v in r]
    for i in range(0, len(flat), 24):
        print("  " + ",".join(flat[i:i + 24]) + ",")
    print("};")


# ---- main loop -------------------------------------------------------------------------------------
class AirfieldScreen(Screen):
    """Screen that also follows the firmware's Field text sensor (the field being shown)."""

    def __init__(self, host: str, on_field):
        super().__init__(host, "set_airfield", "sensecap-airfield")
        self.on_field = on_field

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        key = next((e.key for e in entities if isinstance(e, TextSensorInfo) and e.object_id == "field"), None)

        def on_state(st):
            if isinstance(st, TextSensorState) and st.key == key and not st.missing_state:
                self.on_field(st.state)

        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else " (no set_airfield action: other firmware?)")
        self.connected.set()


async def run(args):
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        feed.field = args.field
        screen = None if args.print else AirfieldScreen(args.host, feed.show)
        if screen:
            await screen.start()
        await feed.poll(force=True)
        first = await feed.real_traffic()
        last_sent = 0.0
        while True:
            await feed.poll()
            events = first + await feed.real_traffic()
            first = []
            if events and feed.resend and screen:     # the runway in use changed: the scene first, then the aircraft
                for m in build(feed)[0]:
                    await screen.send(m)
                feed.resend = False
            if screen:
                for e in events:
                    await screen.send(e)
            elif events:
                print("\n".join(events))
            if feed.resend:
                feed.resend, last_sent = False, 0.0
            if time.time() - last_sent >= SEND_EVERY:
                msgs, recs = build(feed)
                if screen:
                    ok = True
                    for m in msgs:
                        ok = ok and await screen.send(m)
                    if ok:
                        last_sent = time.time()
                        log.info("sent %d airfields: %s", len(recs), " ".join(f"{r['id']} {r['cat']} {r['rwy']}" for r in recs))
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print("\n====\n".join(msgs))
                    now = time.time()
                    print(f"---- traffic at {feed.field}: " + (f"LIVE TRAFFIC ({feed.source.get(feed.field, '')})"
                                                              if feed.live(feed.field, now) else "NO LIVE TRAFFIC DATA"))
                    print("\n".join(feed.near.get(feed.field) or ["no aircraft low on a runway's line just now"]))
                    last_sent = time.time()
                    if args.once:
                        return
            await asyncio.sleep(2)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-airfield.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--field", default=STATIONS[0][0], choices=[s[0] for s in STATIONS],
                    help="field to fetch real traffic for until the screen says which one it is showing")
    ap.add_argument("--make-map", action="store_true", help="print the map arrays for firmware/airfield_map.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("airfield", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
