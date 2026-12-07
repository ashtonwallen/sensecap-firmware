"""Feeds the Plane Spotter firmware (planes.yaml) with the aircraft around the airport on its screen:
Portland, Maine by default, or any other field in planes_fields.py (the firmware's Field text sensor says
which one and at what range, e.g. "KLAX 25"; --field / --range do the same for --print).

Sources, merged by ICAO hex (the freshest position wins):
  SDR   The own receiver: SDR Multitool's always-on plane service (http://127.0.0.1:8074/data/aircraft.json),
        which owns a dongle and decodes 1090 MHz with no window open. If it isn't running, SDR Multitool's
        ADS-B tool (http://127.0.0.1:8073, capability adsb.live) when that app has it started.
        A dump1090/readsb aircraft.json URL can be given as well (--sdr-json).
        Portland only: the receiver is in Portland, so every other field is NET alone.
  NET   adsb.fi open data (no key), every 6 s, for the one field on screen. adsb.lol is the fallback, at most every 4 min
        (it allows 500 requests a day without a key). airplanes.live now refuses keyless clients.
Details: SDR Multitool's offline tar1090 aircraft database (read-only), the feed's own fields, then
adsbdb.com for routes (by callsign) and anything missing (by hex), cached in logs/planes_lookup.json.

Lines sent to the `set_planes` action (tab-separated):
  src  <SDR|NET|SDR+NET|NO DATA>  <count>  <field id>  <field time - PC time, minutes>  <part>  <parts>
  ac   hex callsign x_nm y_nm alt_ft gs_kt track_deg vrate_fpm age_s kind lvl flag squawk reg type
       type_name operator orig dest orig_name dest_name source dist_nm category class
       orig_bearing orig_nm dest_bearing dest_nm
class is the silhouette the screen draws: L light single, T twin prop / turboprop, B business jet, R regional jet,
N narrowbody, W widebody twin, H four-engine heavy, C helicopter, F fast jet, G glider, U unknown (by ICAO type
designator, then by its first letters, then by the ADS-B emitter category). The bearings are true great-circle
bearings from the aircraft to its route's two airports (empty when the route is not known).
  last callsign type age_s dist_nm     (other fields than Portland: the last aircraft seen there, for a quiet sky)
  ovh  hex t_s bearing elev_deg alt_ft cpa_nm home_x home_y      (Portland only, after the src line)
       an aircraft that will pass nearly overhead at home: seconds to its closest approach (negative: just past),
       the true bearing and elevation angle to look at then, its altitude then, how far from home it passes, and
       home in nm east/north of the field. One line per aircraft, soonest first; firmware older than the alert
       ignores the line.
  win  hex t_s phase name                                        (Portland only, after the src line)
       a 'plane in view' alert from SDR Multitool's plane service: an aircraft about to cross the window area drawn
       in SDR Multitool (modes/viewwatch.py there), seconds until it is due (negative: just past), LANDING,
       DEPARTING, PASSING or ON THE RUNWAY, and its callsign or registration. Read from the service's
       /api/events (127.0.0.1:8074); kept WIN_KEEP seconds past due. Firmware older than the alert ignores it.
Home is the own receiver's site, read from SDR Multitool's config.local.toml ([station] latitude and longitude, on
this PC only; nothing about it is in this repository), or --home LAT,LON. Without either there are no ovh lines.
The overhead test (overhead()): the aircraft's present position, track, ground speed and vertical rate, flown
straight on to the point closest to home; it counts when that point is at most OVH_LEAD seconds ahead, the aircraft
is airborne, between OVH_MIN_AGL and OVH_MAX_AGL feet above home then, and either passes within OVH_NM of home or
stands at least OVH_ELEV degrees above the horizon there, and never lower than OVH_MIN_ELEV degrees. Once shown, an aircraft keeps its alert with a little
slack (OVH_KEEP) until it has passed, so it does not flicker on and off between updates.
x/y are nautical miles east/north of the field. kind: A arrival, D departure, G on the ground, N other.
lvl: 2 emergency, 1 interesting (flag says why), 0 normal. Sorted most important first.
Portland sends at most 30 aircraft within 65 nm, as it always has. Other fields send at most 60 of the aircraft
inside the range on screen: emergencies, then this field's arrivals and departures, then the nearest. A message
over 24 kB is split into parts (ESPHome's API takes 32 KiB); firmware older than the airport table never sees
one, because Portland's 30 aircraft always fit.

Run: uv run python -m sensecap.planes [--host sensecap-planes.local] [--print] [--once] [--field KBGR] [--range 25]
     uv run python -m sensecap.planes --make-map        (prints Portland's coastline arrays for planes.h)
     uv run python -m sensecap.planes --make-map all    (or field ids: writes firmware/planes_maps.h)
"""
import argparse
import asyncio
import json
import logging
import math
import re
import sqlite3
import time
from datetime import datetime
from pathlib import Path
from zoneinfo import ZoneInfo

import httpx

from . import FIRMWARE, LOGS
from .common import Screen, clean, setup_logging
from .planes_fields import FIELDS, ORDER

log = logging.getLogger("sensecap.planes")

LAT0, LON0, FIELD_FT = 43.6462, -70.3093, 76   # KPWM
KLAT = math.cos(math.radians(LAT0))
RADIUS_NM = 65                                   # covers the corners of the widest (50 nm) view
MAX_AIRCRAFT = 30
UA = {"User-Agent": "sensecap-planes/0.1"}

SDRMT = "http://127.0.0.1:8073"
PLANESVC = "http://127.0.0.1:8074/data/aircraft.json"
PLANESVC_EVENTS = "http://127.0.0.1:8074/api/events"
WIN_KEEP = 30           # seconds a window alert stays up after it was due
SDRMT_DB = Path(r"D:\Projects\Apps\SDRMultitool\data\aircraftdb\aircraft.sqlite3")
MAX_OTHER = 60                                   # aircraft sent for a field other than Portland
ADSBFI = "https://opendata.adsb.fi/api/v2/lat/{lat}/lon/{lon}/dist/{nm}"
ADSBLOL = "https://api.adsb.lol/v2/point/{lat}/{lon}/{nm}"
NET_BACKOFF = 120.0                              # leave adsb.fi alone this long after it says to slow down
RANGES = (10, 25, 50)
LAST = LOGS / "planes_last.json"
ADSBDB = "https://api.adsbdb.com/v0"
NET_EVERY, LOL_EVERY, SDR_EVERY, SEND_EVERY = 6.0, 240.0, 2.0, 5.0
CACHE = LOGS / "planes_lookup.json"
SDRMT_CONFIG = Path(r"D:\Projects\Apps\SDRMultitool\config.local.toml")

# ---- overhead alert (see overhead()) ---------------------------------------------------------------------------
OVH_LEAD = 75          # seconds ahead an aircraft is shown
OVH_PAST = 20          # and how long it stays after its closest approach
OVH_NM = 0.8           # passes within this many nm of home (0.92 statute miles) ...
OVH_ELEV = 60.0        # ... or this many degrees above the horizon
OVH_MIN_ELEV = 20.0    # and never lower than this (a low pass half a mile off is behind the trees)
OVH_MIN_AGL, OVH_MAX_AGL = 200, 10000   # feet above home: not taxiing or landing, not airliners at cruise
OVH_MIN_GS = 40        # knots
OVH_KEEP = 1.3         # an aircraft already shown keeps its alert out to this many times the distance limit
NM_FT = 6076.12
ROUTE_TTL, AIRCRAFT_TTL, MISS_TTL = 3 * 86400, 60 * 86400, 86400

# ---- what counts as interesting -------------------------------------------------------------
MIL_CALLS = ("RCH", "REACH", "CNV", "PAT", "SAM", "SPAR", "VENUS", "NAVY", "ARMY", "CFC", "RRR", "GAF", "NATO",
             "EVAC", "DUKE", "TOPCAT", "BOXER", "JAKE", "HOMER", "IRON", "VIPER", "SNTRY", "TEAL", "COBRA")
GOV_CALLS = ("FLC", "NOAA", "NASA", "OMAHA", "N1FA")
MED_WORDS = ("LIFE FLIGHT", "LIFEFLIGHT", "AIR METHODS", "MEDFLIGHT", "MED FLIGHT", "AMBULANCE", "AIR MEDICAL",
             "MEDICAL", "LIFESTAR", "CARE FLIGHT", "MERCY", "PHI INC", "DARTMOUTH", "HOSPITAL", "LIFENET")
GOV_WORDS = ("DEPARTMENT OF", "DEPT OF", "US DEPT", "U S DEPT", "FEDERAL AVIATION", "CUSTOMS", "BORDER PROTECTION",
             "HOMELAND SECURITY", "STATE POLICE", "SHERIFF", "POLICE", "NOAA", "NASA", "US GOVERNMENT",
             "UNITED STATES GOVERNMENT", "STATE OF MAINE", "FBI", "MARSHALS", "FOREST SERVICE", "COAST GUARD")
HELI_TYPES = {"R22", "R44", "R66", "B06", "B407", "B412", "B429", "B505", "EC20", "EC30", "EC35", "EC45", "EC55",
              "EC75", "EC25", "H125", "H130", "H135", "H145", "H160", "H175", "AS50", "AS55", "AS65", "A109", "A119",
              "A139", "A169", "A189", "S76", "S92", "H60", "UH1", "H47", "H53", "H64", "MD52", "MD60", "S300",
              "BK17", "B212", "B230", "B222", "AS32", "AS3B", "NH90", "V22", "EH10"}
HELI_WORDS = ("ROBINSON R", "BELL 2", "BELL 4", "BELL 5", "EUROCOPTER", "SIKORSKY", "AGUSTA", "LEONARDO AW",
              "AIRBUS HELICOPTERS", "MD HELICOPTERS", "SCHWEIZER", "HUGHES 369", "ENSTROM", "HELICOPTER")
RARE_TYPES = {"A388", "A124", "A225", "AN12", "AN22", "AN26", "IL76", "B741", "B742", "B743", "B744", "B748", "B52",
              "B1", "B2", "C5", "C5M", "C17", "C130", "C30J", "A400", "E3TF", "E3CF", "E6", "E8", "K35R", "K35E",
              "KC46", "K46", "DC10", "KC10", "U2", "P8", "P3", "R135", "C135", "VC25", "C32", "C40", "C37A", "C37B",
              "DC3", "DC6", "CONI", "B17", "B25", "B29", "P51", "SPIT", "T6", "CORS", "F18S", "F18H", "F15", "F16",
              "F22", "F35", "A10", "U28", "CONC", "BLMP", "SHIP", "BALL", "GLID", "Q4", "MQ9", "B377", "SGUP",
              "BLCF", "A3ST", "A337", "AN2", "PBY", "DHC2", "DHC3", "J3", "TBM", "BE18"}
EMERG = {"7500": "HIJACK", "7600": "RADIO FAIL", "7700": "EMERGENCY"}

# ---- silhouette classes ---------------------------------------------------------------------------
_CLASS_TYPES = {
    "L": "C150 C152 C162 C170 C172 C175 C177 C180 C182 C185 C195 C205 C206 C207 C208 C210 C72R C77R C82R T206 T210 "
         "P28A P28B P28R P28T P32R P32T PA18 PA22 PA24 PA28 PA32 PA38 PA46 P46T M600 SR20 SR22 S22T M20P M20T M20J "
         "BE23 BE33 BE35 BE36 B36T DA20 DA40 DV20 AA1 AA5 PC12 PC6T PC7 PC9 TBM7 TBM8 TBM9 TBM KODI DHC2 DHC3 J3 "
         "CH7A BL8 GLAS LNC2 LNC4 COL3 COL4 EVOT EPIC NAVI ERCO LUSC TAYB AC11 M5 M7 HUSK CC19 T6 TEX2 T34P PIVI",
    "T": "BE55 BE58 BE60 BE76 BE95 BE9L BE9T BE10 BE20 BE30 B350 BE99 B190 PA23 PA27 PA30 PA31 PA34 PA44 PAY1 PAY2 "
         "PAY3 PAY4 C303 C310 C320 C335 C337 C340 C402 C404 C414 C421 C425 C441 DA42 DA62 DH8A DH8B DH8C DH8D DHC6 "
         "DHC7 AT43 AT44 AT45 AT46 AT72 AT73 AT75 AT76 SF34 SB20 SW3 SW4 E110 E120 D228 D328 JS31 JS32 JS41 BN2P "
         "P180 AC50 AC90 AC95 MU2 C212 CN35 C295 C27J C130 C30J C160 A400 P3 P8A E2 C2 DC3 DC6 CVLT L188 AN26 AN12",
    "B": "C25A C25B C25C C25M C500 C501 C510 C525 C526 C550 C551 C55B C560 C56X C650 C680 C68A C700 C750 CL30 CL35 "
         "CL60 GLEX GL5T GL6T GL7T GLF2 GLF3 GLF4 GLF5 GLF6 G150 G200 G280 GA4C GA5C GA6C GA7C GA8C ASTR WW24 "
         "LJ23 LJ24 LJ25 LJ31 LJ35 LJ40 LJ45 LJ55 LJ60 LJ70 LJ75 F2TH F900 FA10 FA20 FA50 FA5X FA6X FA7X FA8X "
         "H25A H25B H25C HA4T E50P E55P E545 E550 E35L PC24 HDJT SF50 EA50 BE40 PRM1 MU30 SBR1 SBR2 C37A C37B C21",
    "R": "CRJ1 CRJ2 CRJ7 CRJ9 CRJX E135 E145 E45X E170 E75L E75S E175 E190 E195 E290 E295 F28 F70 F100 RJ70 RJ85 "
         "RJ1H B461 B462 B463 SU95 AR11 T134",
    "N": "B731 B732 B733 B734 B735 B736 B737 B738 B739 B37M B38M B39M B3XM B712 B721 B722 B752 B753 A318 A319 A320 "
         "A321 A19N A20N A21N BCS1 BCS3 MD80 MD81 MD82 MD83 MD87 MD88 MD90 DC93 DC95 P8 C40 E737 C32 T154 C919",
    "W": "B762 B763 B764 B772 B77L B773 B77W B778 B779 B788 B789 B78X A306 A30B A310 A332 A333 A338 A339 A359 A35K "
         "MD11 DC10 L101 KC10 K46 KC46 A3ST A337 IL86",
    "H": "B741 B742 B743 B744 B748 B74D B74R B74S BLCF A388 A342 A343 A345 A346 A124 A225 C5 C5M C17 C141 IL76 "
         "IL96 B52 B703 B720 E3TF E3CF E6 E8 K35R K35E R135 C135 DC85 DC86 DC87 VC25 CONC",
    "F": "F16 F15 F18 F18S F18H FA18 F22 F35 F14 F5 T38 A10 AV8B EUFI TOR RFAL M2KC HAWK L39 MG29 SU27 F4 F104 "
         "B1 B2 U2 A4 T45 F117 EA18",
    "G": "GLID DG80 DG1T AS21 AS25 DUOD ARCP LS8 PIK2 SZD9",
}
TYPE_CLASS = {t: c for c, ts in _CLASS_TYPES.items() for t in ts.split()}
# when the designator is not in the table: its first letters, longest first
_CLASS_PREFIX = [("B74", "H"), ("A34", "H"), ("A38", "H"), ("B73", "N"), ("B3", "N"), ("A31", "N"), ("A32", "N"),
                 ("A2", "N"), ("MD8", "N"), ("B75", "N"), ("B76", "W"), ("B77", "W"), ("B78", "W"), ("A30", "W"),
                 ("A33", "W"), ("A35", "W"), ("CRJ", "R"), ("E17", "R"), ("E19", "R"), ("E29", "R"), ("E14", "R"),
                 ("E13", "R"), ("C25", "B"), ("C5", "B"), ("C6", "B"), ("C7", "B"), ("LJ", "B"), ("GL", "B"),
                 ("FA", "B"), ("F2", "B"), ("F9", "B"), ("H25", "B"), ("GA", "B"), ("DH8", "T"), ("AT", "T"),
                 ("BE", "T"), ("PA3", "T"), ("PA4", "T"), ("C3", "T"), ("C4", "T"), ("SW", "T"), ("C1", "L"),
                 ("C2", "L"), ("P28", "L"), ("P32", "L"), ("PA", "L"), ("SR", "L"), ("M20", "L"), ("DA", "L"),
                 ("RV", "L"), ("TBM", "L"), ("PC", "L")]
# and when there is no designator at all: the ADS-B emitter category (A1 light ... A5 heavy, A7 rotorcraft)
_CLASS_CATEGORY = {"A1": "L", "A2": "T", "A3": "N", "A4": "N", "A5": "W", "A6": "F", "A7": "C", "B1": "G", "B4": "L"}


def aircraft_class(p: dict) -> str:
    typ, cat = p["type"].upper(), p["category"].upper()
    if cat == "A7" or typ in HELI_TYPES or any(w in p["type_name"].upper() for w in HELI_WORDS):
        return "C"
    if typ in TYPE_CLASS:
        return TYPE_CLASS[typ]
    for prefix, cls in _CLASS_PREFIX:
        if typ.startswith(prefix):
            return cls
    return _CLASS_CATEGORY.get(cat, "U")


def xy(lat: float, lon: float) -> tuple[float, float]:
    return (lon - LON0) * 60 * KLAT, (lat - LAT0) * 60


# ---- overhead alert --------------------------------------------------------------------------------------------------
def load_home(arg: str | None = None, config: Path = SDRMT_CONFIG) -> tuple[float, float, float] | None:
    """Home as (lat, lon, elevation ft): --home "LAT,LON" first, else SDR Multitool's [station]; None without
    either. The position is never logged."""
    if arg:
        try:
            lat, lon = (float(v) for v in arg.split(","))
            return lat, lon, FIELD_FT
        except ValueError:
            log.warning("--home wants LAT,LON")
            return None
    try:
        import tomllib
        st = tomllib.loads(config.read_text(encoding="utf-8")).get("station") or {}
        lat, lon = float(st["latitude"]), float(st["longitude"])
    except (OSError, ValueError, KeyError, TypeError):
        return None
    if lat == 0 and lon == 0:
        return None
    return lat, lon, float(st.get("altitude_m") or 0) * 3.28084


def compass(deg: float) -> str:
    return ("N", "NE", "E", "SE", "S", "SW", "W", "NW")[int((deg % 360) / 45 + 0.5) % 8]


def overhead(p: dict, hx: float, hy: float, home_ft: float, age: float = 0.0, keep: bool = False) -> dict | None:
    """Closest approach to home (hx, hy, nm east/north of the field) for an aircraft flying straight on: p needs x, y
    (nm, at its last position), gs (kt), track (deg true), alt (ft), vr (ft/min) and ground; age is how many seconds
    old that position is. Returns t (s from now to the closest approach; negative: just past), d (nm from home
    then), brg (true bearing from home to it then), elev (deg above the horizon then) and alt (ft then), or None
    when it is not an overhead pass. keep: it was shown already, so the distance limit has a little slack."""
    if p.get("ground") or (p.get("gs") or 0) < OVH_MIN_GS or not p.get("alt"):
        return None
    v = p["gs"] / 3600.0                                   # nm per second
    vx, vy = v * math.sin(math.radians(p["track"] or 0)), v * math.cos(math.radians(p["track"] or 0))
    rx, ry = p["x"] + vx * age - hx, p["y"] + vy * age - hy  # where it is now, from home
    t = -(rx * vx + ry * vy) / (v * v)
    if t > OVH_LEAD or t < -OVH_PAST:
        return None
    cx, cy = rx + vx * t, ry + vy * t
    d = math.hypot(cx, cy)
    alt = (p["alt"] or 0) + (p.get("vr") or 0) / 60.0 * (t + age)
    agl = alt - home_ft
    if agl < OVH_MIN_AGL or agl > OVH_MAX_AGL:
        return None
    elev = math.degrees(math.atan2(agl, d * NM_FT))
    slack = OVH_KEEP if keep else 1.0
    if (d > OVH_NM * slack and elev < OVH_ELEV / slack) or elev < OVH_MIN_ELEV / slack:
        return None
    brg = math.degrees(math.atan2(cx, cy)) % 360 if d > 0.01 else (p["track"] or 0) % 360
    return {"t": t, "d": d, "brg": brg, "elev": elev, "alt": alt}


class OverheadWatch:
    """Which aircraft are passing overhead now, with slack for the ones already shown, soonest first."""

    def __init__(self, home: tuple[float, float, float] | None):
        self.home = home
        self.hx, self.hy = xy(home[0], home[1]) if home else (0.0, 0.0)
        self.shown: dict[str, float] = {}       # hex -> when it was last shown

    def check(self, planes: list[dict], now: float | None = None) -> list[tuple[dict, dict]]:
        if not self.home:
            return []
        now = now or time.time()
        out = []
        for p in planes:
            o = overhead(p, self.hx, self.hy, self.home[2], max(0.0, now - p["pos_time"]),
                         keep=now - self.shown.get(p["hex"], 0) < 30)
            if o:
                if p["hex"] not in self.shown or now - self.shown[p["hex"]] >= 30:
                    log.info("overhead: %s %s in %.0f s, %s %.0f deg, %.0f ft, %.2f nm",
                             p["callsign"] or p["hex"], p["type"], o["t"], compass(o["brg"]), o["elev"], o["alt"],
                             o["d"])
                self.shown[p["hex"]] = now
                out.append((p, o))
        self.shown = {h: t for h, t in self.shown.items() if now - t < 120}
        out.sort(key=lambda po: po[1]["t"])
        return out

    def lines(self, planes: list[dict], now: float | None = None) -> list[str]:
        return [f"ovh\t{p['hex'].upper()}\t{o['t']:.0f}\t{o['brg']:.0f}\t{o['elev']:.0f}\t{o['alt']:.0f}\t{o['d']:.2f}"
                f"\t{self.hx:.2f}\t{self.hy:.2f}" for p, o in self.check(planes, now)]


class WindowWatch:
    """'Plane in view' alerts from SDR Multitool's plane service, which owns the window area and the timing."""

    def __init__(self, http: httpx.AsyncClient | None = None, url: str = PLANESVC_EVENTS):
        self.http, self.url = http, url
        self.after = 0
        self.at = 0.0
        self.alerts: dict[str, dict] = {}    # hex -> {"due": epoch, "phase", "name"}

    async def poll(self, now: float | None = None):
        now = now or time.time()
        if not self.http or now - self.at < SDR_EVERY:
            return
        self.at = now
        try:
            evs = (await self.http.get(self.url, params={"after": self.after}, timeout=3)).json()
        except (httpx.HTTPError, ValueError):
            evs = []                         # the service is off: alerts already held run out on their own
        self.take(evs if isinstance(evs, list) else [], now)

    def take(self, events: list[dict], now: float | None = None):
        now = now or time.time()
        for e in events:
            self.after = max(self.after, int(e.get("id") or 0))
            d = e.get("data") or {}
            hx = str(d.get("icao") or "").lower()
            if e.get("kind") != "in_view" or not hx:
                continue
            due = float(e.get("ts") or now) + float(d.get("eta_s") or 0)
            if now - due > WIN_KEEP:
                continue                     # an old event (the service keeps its last 200)
            name = d.get("callsign") or d.get("registration") or hx.upper()
            if hx not in self.alerts:
                log.info("window: %s %s in %.0f s", name, d.get("phase"), due - now)
            self.alerts[hx] = {"due": due, "phase": str(d.get("phase") or "passing").upper(), "name": name}
        for hx in [h for h, a in self.alerts.items() if now - a["due"] > WIN_KEEP]:
            del self.alerts[hx]

    def lines(self, now: float | None = None) -> list[str]:
        now = now or time.time()
        live = sorted((a["due"], h, a) for h, a in self.alerts.items() if now - a["due"] <= WIN_KEEP)
        return [f"win\t{h.upper()}\t{due - now:.0f}\t{a['phase']}\t{text(a['name'], 12)}" for due, h, a in live[:4]]


class Field:
    """One airport from planes_fields.py, with its runway ends in nautical miles east/north of its own centre."""

    def __init__(self, fid: str):
        d = FIELDS[fid]
        self.id, self.legacy = fid, fid == "KPWM"       # Portland keeps the rules it has always had
        self.code, self.name, self.elev, self.tz, self.loose = d["code"], d["name"], d["elev"], d["tz"], d["loose"]
        self.lat, self.lon = (LAT0, LON0) if self.legacy else (d["lat"], d["lon"])
        self.klat = math.cos(math.radians(self.lat))
        self.icaos = {fid, "K" + fid}
        self.ends = []          # landing end: name, threshold x, y, unit vector along the landing direction, length nm
        for le, he, la1, lo1, la2, lo2, _hdg, _ft, _water in d["runways"]:
            (ax, ay), (bx, by) = self.xy(la1, lo1), self.xy(la2, lo2)
            ln = math.hypot(bx - ax, by - ay) or 1e-6
            ux, uy = (bx - ax) / ln, (by - ay) / ln
            self.ends += [(le, ax, ay, ux, uy, ln), (he, bx, by, -ux, -uy, ln)]

    def xy(self, lat: float, lon: float) -> tuple[float, float]:
        return (lon - self.lon) * 60 * self.klat, (lat - self.lat) * 60

    def radius(self, rng: int) -> int:
        """How far to ask for: Portland as ever; other fields the corner of the view at the range on screen."""
        return RADIUS_NM if self.legacy else {10: 14, 25: 33}.get(rng, RADIUS_NM)

    def time_diff(self) -> int:
        """Minutes this field's clock is ahead of the PC's."""
        now = datetime.now().astimezone()
        there = now.astimezone(ZoneInfo(self.tz))
        return round((there.utcoffset() - now.utcoffset()).total_seconds() / 60)


def text(s, limit=40) -> str:
    """Upper-case ASCII the 5x7 screen font can draw."""
    s = clean(str(s or "").replace("&", "+").replace("_", " "), limit).upper()
    return re.sub(r"[^A-Z0-9 .,:!?\-+/'%()<>]", "", s)


def num(v, default=None):
    try:
        return float(v)
    except (TypeError, ValueError):
        return default


# ---- sources ----------------------------------------------------------------------------------
def from_readsb(a: dict, now: float) -> dict | None:
    """One aircraft from a readsb-style feed (adsb.fi, adsb.lol, dump1090 aircraft.json)."""
    lat, lon = num(a.get("lat")), num(a.get("lon"))
    if lat is None or lon is None:
        return None
    alt = a.get("alt_baro")
    ground = alt == "ground"
    return {
        "hex": str(a.get("hex", "")).lower().lstrip("~"), "callsign": (a.get("flight") or "").strip(),
        "lat": lat, "lon": lon, "alt": 0 if ground else num(alt, num(a.get("alt_geom"))),
        "gs": num(a.get("gs"), 0), "track": num(a.get("track"), num(a.get("true_heading"), 0)),
        "vr": num(a.get("baro_rate"), num(a.get("geom_rate"), 0)), "ground": ground,
        "squawk": a.get("squawk") or "", "emergency": a.get("emergency") or "none",
        "category": a.get("category") or "", "reg": a.get("r") or "", "type": a.get("t") or "",
        "type_name": a.get("desc") or "", "owner": a.get("ownOp") or "", "db_flags": int(a.get("dbFlags") or 0),
        "pos_time": now - num(a.get("seen_pos"), num(a.get("seen"), 0)),
    }


def from_sdrmt(a: dict, now: float) -> dict | None:
    if a.get("lat") is None or a.get("lon") is None or (a.get("position_age_s") or 99) > 60:
        return None
    return {
        "hex": str(a["icao"]).lower(), "callsign": (a.get("callsign") or "").strip(),
        "lat": a["lat"], "lon": a["lon"], "alt": 0 if a.get("on_ground") else a.get("altitude_ft"),
        "gs": a.get("ground_speed_kt") or 0, "track": a.get("track_deg") or a.get("heading_deg") or 0,
        "vr": a.get("vertical_rate_fpm") or 0, "ground": bool(a.get("on_ground")),
        "squawk": a.get("squawk") or "", "emergency": "emergency" if a.get("emergency") else "none",
        "category": a.get("category") or "", "reg": "", "type": "", "type_name": "", "owner": "", "db_flags": 0,
        "pos_time": now - (a.get("position_age_s") or 0),
    }


class Sources:
    def __init__(self, http: httpx.AsyncClient, sdr_json: str | None, field: "Field | None" = None, rng: int = 25):
        self.http = http
        self.sdr_json = sdr_json
        self.field, self.rng = field or Field("KPWM"), rng
        self.net_block = 0.0
        self.fresh = False          # the network has answered (or failed) for the field on screen
        self.net: dict[str, dict] = {}
        self.sdr: dict[str, dict] = {}
        self.net_ok = self.sdr_ok = False
        self.net_at = self.lol_at = self.sdr_at = 0.0
        self.sdr_why = ""

    def set_view(self, fid: str, rng: int) -> bool:
        """The screen shows this field at this range. True when anything changed."""
        if fid not in FIELDS or rng not in RANGES or (fid == self.field.id and rng == self.rng):
            return False
        if fid != self.field.id:
            self.field, self.net, self.sdr = Field(fid), {}, {}
            self.net_ok = self.sdr_ok = self.fresh = False
            self.sdr_at = 0.0
        self.rng = rng
        self.net_at = min(self.net_at, time.time() - NET_EVERY + 1.5)     # ask soon, still one request at a time
        return True

    async def poll_sdr(self):
        now = time.time()
        if not self.field.legacy:       # the receiver is in Portland
            self.sdr, self.sdr_ok, self.sdr_why = {}, False, "the receiver is in Portland"
            return
        if now - self.sdr_at < SDR_EVERY:
            return
        self.sdr_at = now
        got: dict[str, dict] = {}
        ok = False
        svc_up = False
        try:
            d = (await self.http.get(PLANESVC, timeout=3)).json()
            svc_up = True
            if d.get("receiving", True):
                ok = True
                for a in d.get("aircraft") or []:
                    if (p := from_readsb(a, now)):
                        got[p["hex"]] = p
                self.sdr_why = ""
            else:
                self.sdr_why = f"the plane service's radio is {d.get('state', 'off')}"
        except Exception:
            pass
        try:
            if svc_up:
                raise LookupError    # the plane service answers; SDR Multitool's tool would only repeat it
            st = (await self.http.get(f"{SDRMT}/api/status", timeout=3)).json()
            if "adsb" in (st.get("modules") or {}):
                r = (await self.http.post(f"{SDRMT}/api/call/adsb.live", json={}, timeout=5)).json()
                if r.get("ok"):
                    ok = True
                    for a in r["result"]:
                        if (p := from_sdrmt(a, now)):
                            got[p["hex"]] = p
                self.sdr_why = ""
            else:
                self.sdr_why = "the plane service is off and SDR Multitool's ADS-B tool is stopped"
        except LookupError:
            pass
        except Exception:
            self.sdr_why = "neither the plane service nor SDR Multitool is running"
        if self.sdr_json:
            try:
                d = (await self.http.get(self.sdr_json, timeout=3)).json()
                ok = True
                for a in d.get("aircraft") or []:
                    if (p := from_readsb(a, now)):
                        got[p["hex"]] = p
                self.sdr_why = ""
            except Exception:
                pass
        if ok != self.sdr_ok:
            log.info("SDR %s%s", "live" if ok else "off", f" ({self.sdr_why})" if self.sdr_why else "")
        self.sdr, self.sdr_ok = got, ok

    async def poll_net(self):
        now = time.time()
        if now - self.net_at < NET_EVERY:
            return
        self.net_at = now
        rows = None
        fld = self.field
        where = dict(lat=round(fld.lat, 4), lon=round(fld.lon, 4), nm=fld.radius(self.rng))
        if now >= self.net_block:
            try:
                r = await self.http.get(ADSBFI.format(**where), headers=UA, timeout=10)
                if r.status_code == 429:
                    self.net_block = now + NET_BACKOFF
                    log.warning("adsb.fi asked us to slow down; leaving it alone for %d s", NET_BACKOFF)
                r.raise_for_status()
                got = r.json()
                rows = got.get("aircraft", got.get("ac"))
            except Exception as exc:
                log.debug("adsb.fi failed: %s", exc)
        if rows is None and now - self.lol_at >= LOL_EVERY:
            self.lol_at = now
            try:
                r = await self.http.get(ADSBLOL.format(**where), headers=UA, timeout=10)
                r.raise_for_status()
                rows = r.json().get("ac")
            except Exception as exc:
                log.debug("adsb.lol failed: %s", exc)
        if fld is not self.field:       # the screen moved to another field while we were asking
            return
        self.fresh = True
        if rows is None:
            if self.net_ok:
                log.info("network feeds unreachable")
            # keep the last list for a minute; positions are extrapolated on the screen
            self.net_ok = bool(self.net) and now - max((p["pos_time"] for p in self.net.values()), default=0) < 60
            return
        if not self.net_ok:
            log.info("network feed live")
        self.net_ok = True
        self.net = {p["hex"]: p for a in rows if (p := from_readsb(a, now))}

    def merged(self) -> dict[str, dict]:
        out = {h: dict(p, source="NET") for h, p in self.net.items()}
        for h, p in self.sdr.items():
            base = out.get(h)
            if base is None:
                out[h] = dict(p, source="SDR")
                continue
            fresher = p["pos_time"] >= base["pos_time"] - 1
            for k, v in p.items():
                if v in ("", None, 0) and k not in ("vr", "gs"):
                    continue
                if fresher or k not in ("lat", "lon", "alt", "gs", "track", "vr", "pos_time", "ground"):
                    base[k] = v
            base["source"] = "SDR+NET" if fresher else "NET"
        return out

    def label(self) -> str:
        if self.sdr_ok and self.net_ok:
            return "SDR+NET"
        return "SDR" if self.sdr_ok else ("NET" if self.net_ok else "NO DATA")


# ---- details ---------------------------------------------------------------------------------
class Lookup:
    """Registration, type, operator and route, from local data first, adsbdb second, cached on disk."""

    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        try:
            self.cache = json.loads(CACHE.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            self.cache = {}
        self.cache.setdefault("route", {})
        self.cache.setdefault("aircraft", {})
        self.queue: list[tuple[str, str]] = []
        self.dirty = False
        self.db = None
        if SDRMT_DB.exists():
            try:
                self.db = sqlite3.connect(f"file:{SDRMT_DB.as_posix()}?mode=ro", uri=True, check_same_thread=False)
            except sqlite3.Error:
                self.db = None

    def local(self, hexid: str) -> dict:
        if not self.db:
            return {}
        try:
            row = self.db.execute("SELECT reg, type, flags, description, owner FROM aircraft WHERE icao=?",
                                  (hexid.upper(),)).fetchone()
        except sqlite3.Error:
            return {}
        if not row:
            return {}
        reg, typ, flags, desc, owner = row
        f = (flags or "").ljust(4, "0")
        bits = (f[0] == "1") | (f[1] == "1") << 1 | (f[2] == "1") << 2 | (f[3] == "1") << 3
        return {"reg": reg or "", "type": typ or "", "type_name": desc or "", "owner": owner or "", "db_flags": bits}

    def _fresh(self, kind: str, key: str) -> dict | None:
        e = self.cache[kind].get(key)
        if not e:
            return None
        ttl = (ROUTE_TTL if kind == "route" else AIRCRAFT_TTL) if e.get("found") else MISS_TTL
        return e if time.time() - e.get("t", 0) < ttl else None

    def want(self, kind: str, key: str):
        if key and not self._fresh(kind, key) and (kind, key) not in self.queue:
            self.queue.append((kind, key))

    def route(self, cs: str) -> dict:
        e = self._fresh("route", cs)
        return e if e and e.get("found") else {}

    def aircraft(self, hexid: str) -> dict:
        e = self._fresh("aircraft", hexid)
        return e if e and e.get("found") else {}

    async def worker(self):
        """One adsbdb request at a time, at most one every 1.5 s."""
        while True:
            if not self.queue:
                if self.dirty:
                    self.save()
                await asyncio.sleep(1)
                continue
            kind, key = self.queue.pop(0)
            url = f"{ADSBDB}/{'callsign' if kind == 'route' else 'aircraft'}/{key}"
            entry = {"t": time.time(), "found": False}
            try:
                r = await self.http.get(url, headers=UA, timeout=10)
                if r.status_code == 429:
                    self.queue.insert(0, (kind, key))
                    await asyncio.sleep(60)
                    continue
                body = r.json().get("response")
                if isinstance(body, dict) and kind == "route" and body.get("flightroute"):
                    fr = body["flightroute"]
                    o, d = fr.get("origin") or {}, fr.get("destination") or {}
                    entry.update(found=True, airline=(fr.get("airline") or {}).get("name") or "",
                                 orig=o.get("iata_code") or o.get("icao_code") or "", orig_icao=o.get("icao_code") or "",
                                 orig_name=o.get("municipality") or o.get("name") or "",
                                 dest=d.get("iata_code") or d.get("icao_code") or "", dest_icao=d.get("icao_code") or "",
                                 dest_name=d.get("municipality") or d.get("name") or "",
                                 orig_ll=[o.get("latitude"), o.get("longitude")],
                                 dest_ll=[d.get("latitude"), d.get("longitude")])
                elif isinstance(body, dict) and kind == "aircraft" and body.get("aircraft"):
                    a = body["aircraft"]
                    entry.update(found=True, reg=a.get("registration") or "", type=a.get("icao_type") or "",
                                 type_name=f"{a.get('manufacturer') or ''} {a.get('type') or ''}".strip(),
                                 owner=a.get("registered_owner") or "")
            except Exception as exc:
                log.debug("adsbdb %s %s failed: %s", kind, key, exc)
                entry = None
            if entry:
                self.cache[kind][key] = entry
                self.dirty = True
            await asyncio.sleep(1.5)

    def save(self):
        try:
            LOGS.mkdir(exist_ok=True)
            CACHE.write_text(json.dumps(self.cache), encoding="utf-8")
            self.dirty = False
        except OSError as exc:
            log.warning("cache save failed: %s", exc)


def gc_nm(a: list, b: list) -> float:
    la1, lo1, la2, lo2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    h = math.sin((la2 - la1) / 2) ** 2 + math.cos(la1) * math.cos(la2) * math.sin((lo2 - lo1) / 2) ** 2
    return 2 * 3440.1 * math.asin(math.sqrt(min(1.0, h)))


def gc_bearing(a: list, b: list) -> float:
    """Initial true bearing of the great circle from a to b."""
    la1, lo1, la2, lo2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    y = math.sin(lo2 - lo1) * math.cos(la2)
    x = math.cos(la1) * math.sin(la2) - math.sin(la1) * math.cos(la2) * math.cos(lo2 - lo1)
    return math.degrees(math.atan2(y, x)) % 360


def route_geo(p: dict, route: dict):
    """Where the route's two airports lie from the aircraft: bearing and distance, for the lines on the map."""
    pos = [p["lat"], p["lon"]]
    for key, ll in (("o", route.get("orig_ll")), ("d", route.get("dest_ll"))):
        if ll and None not in ll:
            p[key + "brg"], p[key + "nm"] = gc_bearing(pos, ll), gc_nm(pos, ll)


def route_fits(route: dict, lat: float, lon: float) -> bool:
    """adsbdb routes go stale when flight numbers are reused: the aircraft must be roughly on the way."""
    o, d = route.get("orig_ll") or [None], route.get("dest_ll") or [None]
    if None in o or None in d:
        return True
    pos = [lat, lon]
    direct = gc_nm(o, d)
    return gc_nm(o, pos) + gc_nm(pos, d) <= direct * 1.2 + 60


def looks_like_flight(cs: str, reg: str) -> bool:
    """Airline-style callsign (ABC123), not a tail number; only those have routes."""
    cs = cs.upper()
    return bool(re.fullmatch(r"[A-Z]{3}\d[A-Z0-9]{0,4}", cs)) and cs != reg.upper().replace("-", "")


# ---- judging ---------------------------------------------------------------------------------
def angle_diff(a: float, b: float) -> float:
    return abs((a - b + 180) % 360 - 180)


def runway_fit(p: dict, fld: Field) -> str:
    """A when the aircraft is coming down a runway's extended centre line, D when it is climbing out along one
    (the way airfield.py reads real movements), else nothing."""
    agl, trk, vr = (p["alt"] or 0) - fld.elev, p["track"], p["vr"]
    for _name, tx, ty, ux, uy, ln in fld.ends:
        hdg = math.degrees(math.atan2(ux, uy)) % 360
        dx, dy = p["x"] - tx, p["y"] - ty
        along, cross = -(dx * ux + dy * uy), abs(dx * uy - dy * ux)      # nm short of the threshold, nm off the line
        if -0.3 < along < 22 and cross < 0.5 + 0.09 * max(0.0, along) and angle_diff(trk, hdg) < 25 \
                and vr < 150 and agl < 700 + 420 * max(0.0, along):
            return "A"
        s = -along                                                         # nm past the start of the take-off roll
        if 0 < s < ln + 10 and cross < 0.6 + 0.2 * max(0.0, s - ln) and angle_diff(trk, hdg) < 30 \
                and vr > 250 and agl < 7000:
            return "D"
    return ""


def classify_at(p: dict, fld: Field) -> str:
    """Arrival or departure for any field: its runways' lines first, then a known route, then (quiet fields only)
    low and close."""
    if p["ground"]:
        return "G"
    agl, dist, vr = (p["alt"] or 0) - fld.elev, p["dist"], p["vr"]
    fit = runway_fit(p, fld)
    if fit:
        return fit
    to_here, from_here = p.get("dest_icao") in fld.icaos, p.get("orig_icao") in fld.icaos
    if to_here and dist <= 40 and agl < 14000 and vr < 500:
        return "A"
    if from_here and dist <= 40 and agl < 16000 and vr > -500:
        return "D"
    if not fld.loose or p.get("dest_icao") or p.get("orig_icao"):
        return "N"          # a busy sky: low traffic with no route here belongs to a neighbouring airport
    to_field = angle_diff(p["track"], (p["bearing"] + 180) % 360) < 60
    if dist <= 30 and agl < 12000 and vr < -400 and angle_diff(p["track"], (p["bearing"] + 180) % 360) < 30:
        return "A"
    if dist <= 20 and agl < 12000 and vr > 400 and angle_diff(p["track"], p["bearing"]) < 30:
        return "D"
    if dist <= 12 and agl < 4000:
        if vr < -200 or (to_field and vr <= 200):
            return "A"
        if vr > 200 or not to_field:
            return "D"
    return "N"


def classify(p: dict) -> str:
    if p["ground"]:
        return "G"
    alt = p["alt"] or 0
    dist = p["dist"]
    if p.get("dest_icao") == "KPWM" and dist <= 35 and alt < 12000 and not (dist < 8 and p["vr"] > 500):
        return "A"
    if p.get("orig_icao") == "KPWM" and dist <= 35 and alt < 12000 and not (dist < 8 and p["vr"] < -500):
        return "D"
    to_field = angle_diff(p["track"], (p["bearing"] + 180) % 360) < 60
    if dist <= 30 and alt < 12000 and p["vr"] < -400 and angle_diff(p["track"], (p["bearing"] + 180) % 360) < 30:
        return "A"
    if dist <= 30 and alt < 12000 and p["vr"] > 400 and angle_diff(p["track"], p["bearing"]) < 30 and dist < 20:
        return "D"
    if dist <= 12 and alt - FIELD_FT < 4000:
        if p["vr"] < -200 or (to_field and p["vr"] <= 200):
            return "A"
        if p["vr"] > 200 or not to_field:
            return "D"
    return "N"


def judge(p: dict, fld: "Field | None" = None) -> tuple[int, str]:
    field_ft, low_counts = (FIELD_FT, True) if fld is None else (fld.elev, fld.loose)
    sq = p["squawk"]
    if sq in EMERG:
        return 2, EMERG[sq]
    if p["emergency"] not in ("none", "", None):
        return 2, text(p["emergency"], 12) or "EMERGENCY"
    cs, owner, typ = p["callsign"].upper(), (p["owner"] + " " + p.get("airline", "")).upper(), p["type"].upper()
    desc, cat = p["type_name"].upper(), p["category"].upper()
    try:
        us_mil = 0xADF7C8 <= int(p["hex"], 16) <= 0xAFFFFF
    except ValueError:
        us_mil = False
    if p["db_flags"] & 1 or us_mil or cs.startswith(MIL_CALLS) or "AIR FORCE" in owner or "NAVY" in owner \
            or "NATIONAL GUARD" in owner or "ARMY" in owner:
        return 1, "MILITARY"
    if any(w in owner for w in MED_WORDS) or cs.startswith(("LIFE", "MEDEVAC", "MEDIC")):
        return 1, "MEDEVAC"
    if any(w in owner for w in GOV_WORDS) or cs.startswith(GOV_CALLS):
        return 1, "GOVERNMENT"
    if cat == "B2" or typ == "BALL":
        return 1, "BALLOON"
    if cat == "B1" or typ == "GLID":
        return 1, "GLIDER"
    if cat == "B6":
        return 1, "DRONE"
    if typ in RARE_TYPES:
        return 1, "RARE TYPE"
    if p["db_flags"] & 2:
        return 1, "NOTABLE"
    heli = cat == "A7" or typ in HELI_TYPES or any(w in desc for w in HELI_WORDS)
    if heli:
        return 1, "HELICOPTER"
    alt = p["alt"] or 0
    if low_counts and not p["ground"] and alt and alt - field_ft < 1000 and p["dist"] > 4:
        return 1, "LOW"
    if alt > 43000:
        return 1, "HIGH"
    return 0, ""


class LastSeen:
    """The last aircraft seen at each field and when, kept on disk, for a quiet field's screen."""

    def __init__(self):
        try:
            self.d = json.loads(LAST.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            self.d = {}
        self.saved = 0.0

    def note(self, fid: str, planes: list[dict]):
        air = [p for p in planes if not p["ground"]] or planes
        if not air:
            return
        p = min(air, key=lambda q: q["dist"])
        self.d[fid] = [text(p["callsign"], 8) or text(p["reg"], 8) or p["hex"].upper(), text(p["type"], 4),
                       time.time(), round(p["dist"], 1)]
        if time.time() - self.saved > 60:
            self.saved = time.time()
            try:
                LOGS.mkdir(exist_ok=True)
                LAST.write_text(json.dumps(self.d), encoding="utf-8")
            except (OSError, ValueError):
                pass

    def line(self, fid: str) -> str | None:
        e = self.d.get(fid)
        return f"last\t{e[0]}\t{e[1]}\t{int(time.time() - e[2])}\t{e[3]}" if e else None


LAST_SEEN: LastSeen | None = None


def messages(lines: list[str], limit: int = 24000) -> list[str]:
    """One message, or several under ESPHome's 32 KiB cap: every part opens with the src line and its part number."""
    head, rest = lines[0], lines[1:]
    parts, cur, size = [], [], 0
    for ln in rest:
        if cur and size + len(ln) + 1 > limit:
            parts.append(cur)
            cur, size = [], 0
        cur.append(ln)
        size += len(ln) + 1
    parts.append(cur)
    return ["\n".join([f"{head}\t{i + 1}\t{len(parts)}"] + part) for i, part in enumerate(parts)]


OVERHEAD: OverheadWatch | None = None
WINDOW = WindowWatch()


def build(src: Sources, look: Lookup) -> tuple[str, list[dict]]:
    """Everything for the screen as text. Portland: one message, as ever. Other fields: see build_at()."""
    fld = src.field
    if not fld.legacy:
        return build_at(src, look)
    planes = []
    for p in src.merged().values():
        if not p["hex"]:
            continue
        x, y = xy(p["lat"], p["lon"])
        p["x"], p["y"], p["dist"] = x, y, math.hypot(x, y)
        p["bearing"] = math.degrees(math.atan2(x, y)) % 360
        if p["dist"] > RADIUS_NM:
            continue
        # details: feed fields, then the offline database, then adsbdb
        loc = look.local(p["hex"])
        for k in ("reg", "type", "type_name", "owner"):
            if not p[k] and loc.get(k):
                p[k] = loc[k]
        p["db_flags"] |= loc.get("db_flags", 0)
        if not (p["reg"] and p["type"]) or not p["type_name"]:
            look.want("aircraft", p["hex"])
            ac = look.aircraft(p["hex"])
            for k in ("reg", "type", "type_name", "owner"):
                if not p[k] and ac.get(k):
                    p[k] = ac[k]
        if looks_like_flight(p["callsign"], p["reg"]):
            look.want("route", p["callsign"].upper())
            rt = look.route(p["callsign"].upper())
            if rt and route_fits(rt, p["lat"], p["lon"]):
                p.update({k: v for k, v in rt.items() if k not in ("t", "found", "orig_ll", "dest_ll")})
                route_geo(p, rt)
            elif rt:
                p["airline"] = rt.get("airline", "")
        if p["db_flags"] & 12:        # PIA/LADD: owners asked for limited display
            p["owner"] = ""
        p["kind"] = classify(p)
        p["lvl"], p["flag"] = judge(p)
        planes.append(p)

    def rank(p):
        return (-p["lvl"], {"A": 0, "D": 0, "N": 1, "G": 2}[p["kind"]], p["dist"])

    planes.sort(key=rank)
    ovh = (OVERHEAD.lines(planes) if OVERHEAD else []) + WINDOW.lines()
    if ovh:     # an aircraft passing overhead or past the window is always among those sent
        hexes = {ln.split("\t")[1].lower() for ln in ovh}
        planes = [p for p in planes if p["hex"] in hexes] + [p for p in planes if p["hex"] not in hexes]
        planes = planes[:MAX_AIRCRAFT]
        planes.sort(key=rank)
    else:
        planes = planes[:MAX_AIRCRAFT]
    return "\n".join([f"src\t{src.label()}\t{len(planes)}\t{fld.id}\t0\t1\t1"] + ovh + ac_lines(planes)), planes


def build_at(src: Sources, look: Lookup) -> tuple[str, list[dict]]:
    """A field other than Portland: the aircraft inside the range on screen, classified against this field's
    runways and elevation, capped at MAX_OTHER with its own arrivals and departures and the nearest kept."""
    global LAST_SEEN
    fld, rng = src.field, src.rng
    planes = []
    for p in src.merged().values():
        if not p["hex"]:
            continue
        x, y = fld.xy(p["lat"], p["lon"])
        if abs(x) > rng * 1.1 or abs(y) > rng * 0.82:      # the map is 480 x 352: wider than it is tall
            continue
        p["x"], p["y"], p["dist"] = x, y, math.hypot(x, y)
        p["bearing"] = math.degrees(math.atan2(x, y)) % 360
        agl = (p["alt"] or 0) - fld.elev
        loc = look.local(p["hex"])
        for k in ("reg", "type", "type_name", "owner"):
            if not p[k] and loc.get(k):
                p[k] = loc[k]
        p["db_flags"] |= loc.get("db_flags", 0)
        near = p["dist"] <= 30 and agl < 18000              # only these can be this field's: ask adsbdb for no more
        if not (p["reg"] and p["type"]) or not p["type_name"]:
            if near:
                look.want("aircraft", p["hex"])
            ac = look.aircraft(p["hex"])
            for k in ("reg", "type", "type_name", "owner"):
                if not p[k] and ac.get(k):
                    p[k] = ac[k]
        if looks_like_flight(p["callsign"], p["reg"]):
            if near:
                look.want("route", p["callsign"].upper())
            rt = look.route(p["callsign"].upper())
            if rt and route_fits(rt, p["lat"], p["lon"]):
                p.update({k: v for k, v in rt.items() if k not in ("t", "found", "orig_ll", "dest_ll")})
                route_geo(p, rt)
            elif rt:
                p["airline"] = rt.get("airline", "")
        if p["db_flags"] & 12:        # PIA/LADD: owners asked for limited display
            p["owner"] = ""
        p["kind"] = classify_at(p, fld)
        p["lvl"], p["flag"] = judge(p, fld)
        planes.append(p)

    def rank(p):
        if p["lvl"] == 2:
            return (0, 0, p["dist"])
        if p["kind"] in "AD":
            return (1, 0, p["dist"])
        # helicopters are everywhere over a big city: they keep their colour but not the top of the list
        special = p["lvl"] == 1 and (fld.loose or p["flag"] != "HELICOPTER")
        return (2, 0 if special else 2 if p["kind"] == "G" else 1, p["dist"])

    planes.sort(key=rank)
    planes = planes[:MAX_OTHER]
    if LAST_SEEN is None:
        LAST_SEEN = LastSeen()
    LAST_SEEN.note(fld.id, planes)
    lines = [f"src\t{src.label()}\t{len(planes)}\t{fld.id}\t{fld.time_diff()}"]
    last = LAST_SEEN.line(fld.id)
    if last:
        lines.append(last)
    return "\n====\n".join(messages(lines + ac_lines(planes))), planes


def ac_lines(planes: list[dict]) -> list[str]:
    lines = []
    now = time.time()
    for p in planes:
        operator = p.get("airline") or p["owner"]
        f = [p["hex"].upper(), text(p["callsign"], 8) or text(p["reg"], 8) or p["hex"].upper(),
             f"{p['x']:.3f}", f"{p['y']:.3f}", str(int(p["alt"] or 0)), str(int(p["gs"] or 0)),
             str(int(p["track"] or 0)), str(int(p["vr"] or 0)), f"{max(0.0, now - p['pos_time']):.1f}",
             p["kind"], str(p["lvl"]), p["flag"], text(p["squawk"], 4), text(p["reg"], 10), text(p["type"], 4),
             text(p["type_name"], 30), text(operator, 34), text(p.get("orig", ""), 4), text(p.get("dest", ""), 4),
             text(p.get("orig_name", ""), 16), text(p.get("dest_name", ""), 16), p["source"],
             f"{p['dist']:.1f}", text(p["category"], 2), aircraft_class(p),
             f"{p['obrg']:.0f}" if "obrg" in p else "", f"{p['onm']:.0f}" if "obrg" in p else "",
             f"{p['dbrg']:.0f}" if "dbrg" in p else "", f"{p['dnm']:.0f}" if "dbrg" in p else ""]
        lines.append("ac\t" + "\t".join(f))
    return lines


# ---- the coastline for planes.h --------------------------------------------------------------
def make_map():
    """Prints MAP_PTS / MAP_RUNS for planes.h from OpenStreetMap (coastline + Sebago Lake), via Overpass."""
    q_coast = '[out:json][timeout:150];way["natural"="coastline"](42.85,-71.6,44.45,-69.0);out geom;'
    q_lake = '[out:json][timeout:100];relation["natural"="water"]["name"="Sebago Lake"];out geom;'
    url = "https://overpass-api.de/api/interpreter"
    with httpx.Client(headers=UA, timeout=200) as h:
        coast = h.post(url, data={"data": q_coast}).json()["elements"]
        lake = h.post(url, data={"data": q_lake}).json()["elements"]
    ways = [w["geometry"] for w in coast]
    ways += [m["geometry"] for r in lake for m in r.get("members", []) if m.get("role") == "outer" and m.get("geometry")]

    def dp(pts, tol):
        keep = [False] * len(pts)
        keep[0] = keep[-1] = True
        stack = [(0, len(pts) - 1)]
        while stack:
            a, b = stack.pop()
            (ax, ay), (bx, by) = pts[a], pts[b]
            dx, dy = bx - ax, by - ay
            ln = math.hypot(dx, dy)
            best, bi = 0.0, -1
            for i in range(a + 1, b):
                px_, py_ = pts[i]
                d = abs(dy * (px_ - ax) - dx * (py_ - ay)) / ln if ln > 1e-9 else math.hypot(px_ - ax, py_ - ay)
                if d > best:
                    best, bi = d, i
            if best > tol:
                keep[bi] = True
                stack += [(a, bi), (bi, b)]
        return [p for p, k in zip(pts, keep) if k]

    pts_out, runs = [], []
    for g in ways:
        pts = [xy(p["lat"], p["lon"]) for p in g]
        length = sum(math.dist(pts[i], pts[i + 1]) for i in range(len(pts) - 1))
        closed = g[0] == g[-1]
        if closed and length < 0.5:
            continue
        s = dp(pts, 0.08)
        if len(s) < 2:
            continue
        small = 1 if closed and length < 3 else 0    # small islands are left out of the 50 nm view
        runs.append((len(pts_out), len(s), small))
        pts_out += s
    print(f"// OpenStreetMap coastline + Sebago Lake (ODbL), simplified to 0.08 nm; units 1/100 nm from KPWM.")
    print(f"static const int16_t MAP_PTS[{len(pts_out) * 2}] = {{")
    flat = [str(round(v * 100)) for p in pts_out for v in p]
    for i in range(0, len(flat), 20):
        print("  " + ",".join(flat[i:i + 20]) + ",")
    print("};")
    print(f"static const uint16_t MAP_RUNS[{len(runs) * 3}] = {{")
    flat = [str(v) for r in runs for v in r]
    for i in range(0, len(flat), 24):
        print("  " + ",".join(flat[i:i + 24]) + ",")
    print("};")


# ---- the maps for planes_maps.h ----------------------------------------------------------------
OVERPASS = ("https://overpass-api.de/api/interpreter", "https://overpass.kumi.systems/api/interpreter")
MAP_CACHE = LOGS / "planes_maps"
# per range (10, 25, 50 nm): half-width and half-height of the area kept (nm), simplification (nm), the smallest
# island and the smallest lake kept (shoreline length, nm), the shortest river piece kept (nm)
LODS = ((11.0, 8.2, 0.04, 0.6, 1.2, 1.0), (27.0, 20.0, 0.10, 1.5, 3.0, 3.0), (53.0, 39.0, 0.20, 3.0, 8.0, 6.0))
NOT_LAKE = '["water"!~"^(river|stream|canal|ditch|drain|basin|wastewater|lock|moat|fish_pass)$"]'


def simplify(pts, tol):
    """Douglas-Peucker."""
    keep = [False] * len(pts)
    keep[0] = keep[-1] = True
    stack = [(0, len(pts) - 1)]
    while stack:
        a, b = stack.pop()
        (ax, ay), (bx, by) = pts[a], pts[b]
        dx, dy = bx - ax, by - ay
        ln = math.hypot(dx, dy)
        best, bi = 0.0, -1
        for i in range(a + 1, b):
            px_, py_ = pts[i]
            d = abs(dy * (px_ - ax) - dx * (py_ - ay)) / ln if ln > 1e-9 else math.hypot(px_ - ax, py_ - ay)
            if d > best:
                best, bi = d, i
        if best > tol:
            keep[bi] = True
            stack += [(a, bi), (bi, b)]
    return [p for p, k in zip(pts, keep) if k]


def join_lines(lines):
    """OpenStreetMap cuts shores into many ways: join the ones that share an end point."""
    lines = [l for l in lines if len(l) >= 2]
    ends: dict = {}
    for i, l in enumerate(lines):
        ends.setdefault(l[0], []).append(i)
        ends.setdefault(l[-1], []).append(i)
    used, out = [False] * len(lines), []
    for i in range(len(lines)):
        if used[i]:
            continue
        used[i] = True
        cur = list(lines[i])
        for _ in (0, 1):                # grow at the tail, turn round, grow again
            while cur[0] != cur[-1]:
                nxt = next((j for j in ends.get(cur[-1], []) if not used[j]), None)
                if nxt is None:
                    break
                used[nxt] = True
                seg = lines[nxt]
                cur += seg[1:] if seg[0] == cur[-1] else seg[-2::-1]
            cur.reverse()
        out.append(cur)
    return out


def fetch_map(fld: Field) -> dict:
    """Coast, lakes and named rivers around one field from OpenStreetMap (Overpass), as lat/lon lines by kind."""
    def box(hw, hh):
        dlat, dlon = hh / 60, hw / 60 / fld.klat
        return f"({fld.lat - dlat:.4f},{fld.lon - dlon:.4f},{fld.lat + dlat:.4f},{fld.lon + dlon:.4f})"

    big = box(LODS[2][0] + 1, LODS[2][1] + 1)
    lakes = []
    for hw, hh, _tol, _isle, lake, _river in LODS:
        metres = int(lake * 1852 * 0.9)
        for kind in ("way", "relation"):
            lakes.append(f'{kind}["natural"="water"]{NOT_LAKE}(if:length()>{metres}){box(hw, hh)};')
    lines = [f'way["natural"="coastline"]{big};']
    rivers = FIELDS[fld.id]["rivers"]
    if rivers:
        lines.append(f'way["waterway"="river"]["name"~"^({"|".join(rivers)})$"]{big};')
    els = []
    with httpx.Client(headers=UA, timeout=420) as h:
        # two requests: shores and rivers (light), then lakes (heavy: every water body's shoreline is measured)
        for what, parts in (("coast and rivers", lines), ("lakes", lakes)):
            q = f'[out:json][timeout:400];({"".join(parts)});out geom{big};'
            err = None
            for attempt in range(4):
                try:
                    r = h.post(OVERPASS[attempt % 2], data={"data": q})
                    r.raise_for_status()
                    els += r.json()["elements"]
                    break
                except Exception as exc:
                    err = exc
                    time.sleep(10)
            else:
                raise RuntimeError(f"Overpass failed for {fld.id} ({what}): {err}")
            time.sleep(5)
    out = {"coast": [], "lake": [], "river": []}
    seen = set()

    def add(kind, geom, wid):
        if wid in seen or not geom:
            return
        seen.add(wid)
        cur = []
        for g in geom + [None]:         # geometry outside the area asked for comes back as null
            if g is None:
                if len(cur) >= 2:
                    out[kind].append(cur)
                cur = []
            else:
                cur.append((g["lat"], g["lon"]))

    for e in els:
        tags = e.get("tags") or {}
        if e["type"] == "way":
            kind = "coast" if tags.get("natural") == "coastline" else "river" if tags.get("waterway") else "lake"
            add(kind, e.get("geometry"), e["id"])
        elif e["type"] == "relation":
            for m in e.get("members", []):
                if m.get("type") == "way":
                    add("lake", m.get("geometry"), m.get("ref"))
    return out


def bake_map(fld: Field, raw: dict) -> list[list]:
    """Three levels of detail, one per range: lists of (kind, [(x, y) in 1/100 nm])."""
    kinds = {"coast": 0, "lake": 1, "river": 2}
    joined = {k: [[fld.xy(la, lo) for la, lo in l] for l in join_lines([list(map(tuple, l)) for l in v])]
              for k, v in raw.items()}
    lods = []
    for hw, hh, tol, isle, lake, river in LODS:
        runs = []
        for kind, lines in joined.items():
            for pts in lines:
                inside = [abs(x) <= hw and abs(y) <= hh for x, y in pts]
                whole = all(inside)
                closed = pts[0] == pts[-1] and len(pts) > 3
                pieces, cur = [], []
                for i, q in enumerate(pts):         # keep what is inside, and one point beyond each way out
                    if inside[i] or (i and inside[i - 1]) or (i + 1 < len(pts) and inside[i + 1]):
                        cur.append(q)
                    else:
                        if len(cur) >= 2:
                            pieces.append(cur)
                        cur = []
                if len(cur) >= 2:
                    pieces.append(cur)
                for pc in pieces:
                    length = sum(math.dist(pc[i], pc[i + 1]) for i in range(len(pc) - 1))
                    if kind == "river":
                        if length < river:
                            continue
                    elif whole and closed:
                        if length < (isle if kind == "coast" else lake):
                            continue
                    elif length < isle / 2:
                        continue
                    sp = simplify(pc, tol)
                    if len(sp) >= 2:
                        runs.append((kinds[kind], [(round(x * 100), round(y * 100)) for x, y in sp]))
        lods.append(runs)
    return lods


def make_maps(ids: list[str]):
    """Fetches the fields asked for (the rest come from logs/planes_maps), then writes firmware/planes_maps.h."""
    MAP_CACHE.mkdir(parents=True, exist_ok=True)
    for fid in ids:
        fld = Field(fid)
        if fld.legacy:
            continue                    # Portland's map lives in planes.h, untouched
        print(f"{fid}: asking Overpass", flush=True)
        raw = fetch_map(fld)
        (MAP_CACHE / f"{fid}.json").write_text(json.dumps(raw), encoding="utf-8")
        print(f"{fid}: " + ", ".join(f"{k} {len(v)} ways" for k, v in raw.items()), flush=True)
        time.sleep(5)
    o = ["// Plane Spotter's airports: runways, landmarks and a baked map for each range (10 / 25 / 50 nm).",
         "// Made by: python -m sensecap.planes --make-map all   (from companion/sensecap/planes_fields.py)",
         "// Coast, lakes and rivers: (c) OpenStreetMap contributors, ODbL, via Overpass, simplified per range.",
         "// Runways, reference points and elevations: OurAirports (public domain).",
         "// Units: 1/100 nm east/north of each field's reference point. All const: it stays in flash.",
         "// Portland (KPWM) is first and has no data here: its map and runways are in planes.h, as they always were.",
         "#pragma once", "#include <cstdint>", "", "namespace planes {", "",
         "struct Rwy { int16_t ax, ay, bx, by; uint8_t water; char le[4], he[4]; };   // a: the low end's threshold",
         "struct Mark { int16_t x, y; char kind; const char *name; };   // p place, a airport, s seaplane base, t text",
         "struct Lod { const int16_t *pts; const uint16_t *runs; uint16_t nruns; };   // runs: start, count | kind << 14",
         "struct Field {", "  const char *id, *code, *name;", "  uint8_t range, nrwy, nmarks;   // range: index of the range it opens at",
         "  int16_t elev;                  // field elevation, ft",
         "  const Rwy *rwy;", "  const Mark *marks;", "  Lod lod[3];", "};", ""]
    rows, total = [], 0
    for n, fid in enumerate(ORDER):
        fld, d = Field(fid), FIELDS[fid]
        rng_i = RANGES.index(d["rng"])
        if fld.legacy:
            rows.append(f'  {{"{fid}", "{d["code"]}", "{d["name"]}", {rng_i}, 0, 0, {d["elev"]}, nullptr, nullptr, '
                        "{{nullptr, nullptr, 0}, {nullptr, nullptr, 0}, {nullptr, nullptr, 0}}},")
            continue
        try:
            lods = bake_map(fld, json.loads((MAP_CACHE / f"{fid}.json").read_text(encoding="utf-8")))
        except (OSError, ValueError):
            print(f"{fid}: no map fetched yet; it will have runways only")
            lods = [[], [], []]
        o.append(f"// ---- {fid} {d['name']}")
        rw = []
        for le, he, la1, lo1, la2, lo2, _hdg, _ft, water in d["runways"]:
            (ax, ay), (bx, by) = fld.xy(la1, lo1), fld.xy(la2, lo2)
            rw.append(f'{{{round(ax * 100)}, {round(ay * 100)}, {round(bx * 100)}, {round(by * 100)}, {water}, '
                      f'"{le}", "{he}"}}')
        o.append(f"static const Rwy F{n}_RWY[] = {{{', '.join(rw)}}};")
        mk = []
        for label, la, lo, kind in d["marks"]:
            x, y = fld.xy(la, lo)
            mk.append(f"{{{round(x * 100)}, {round(y * 100)}, '{kind}', \"{label}\"}}")
        o.append(f"static const Mark F{n}_MARK[] = {{{', '.join(mk) or '{0, 0, 0, nullptr}'}}};")
        lod_txt = []
        for li, runs in enumerate(lods):
            pts, rr = [], []
            for kind, line in runs:
                for k in range(0, len(line), 16000):        # a run's count has 14 bits
                    seg = line[max(0, k - 1):k + 16000]
                    rr += [len(pts) // 2, len(seg) | kind << 14]
                    pts += [v for q in seg for v in q]
            if len(pts) // 2 > 65535:
                raise RuntimeError(f"{fid} range {li}: too many points")
            total += len(pts) * 2 + len(rr) * 2
            pts = [max(-32768, min(32767, v)) for v in pts] or [0]
            o.append(f"static const int16_t F{n}_P{li}[{len(pts)}] = {{")
            o += ["  " + ",".join(map(str, pts[i:i + 24])) + "," for i in range(0, len(pts), 24)]
            o.append("};")
            o.append(f"static const uint16_t F{n}_R{li}[{max(1, len(rr))}] = {{")
            o += ["  " + ",".join(map(str, (rr or [0])[i:i + 24])) + "," for i in range(0, max(1, len(rr)), 24)]
            o.append("};")
            lod_txt.append(f"{{F{n}_P{li}, F{n}_R{li}, {len(rr) // 2}}}")
            print(f"{fid} {RANGES[li]} nm: {len(pts) // 2} points in {len(rr) // 2} lines")
        rows.append(f'  {{"{fid}", "{d["code"]}", "{d["name"]}", {rng_i}, {len(rw)}, {len(mk)}, {d["elev"]}, F{n}_RWY, F{n}_MARK, '
                    f'{{{", ".join(lod_txt)}}}}},')
    o += ["", "static const Field FIELDS[] = {"] + rows + ["};", f"static const int NFIELDS = {len(ORDER)};", "",
                                                           "}  // namespace planes", ""]
    (FIRMWARE / "planes_maps.h").write_text("\n".join(o), encoding="utf-8", newline="\n")
    print(f"wrote firmware/planes_maps.h: {total / 1024:.0f} kB of map data in flash")


# ---- main loop ---------------------------------------------------------------------------------
class PlanesScreen(Screen):
    """Screen that also follows the firmware's Field text sensor: the airport and range being shown ("KLAX 25")."""

    def __init__(self, host: str, on_view):
        super().__init__(host, "set_planes", "sensecap-planes")
        self.on_view = on_view

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        key = next((e.key for e in entities if isinstance(e, TextSensorInfo) and e.object_id == "field"), None)

        def on_state(st):
            if isinstance(st, TextSensorState) and st.key == key and not st.missing_state:
                self.on_view(st.state)

        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else " (no set_planes action: other firmware?)")
        self.connected.set()


async def run(args):
    global OVERHEAD, WINDOW
    home = load_home(args.home)
    OVERHEAD = OverheadWatch(home)
    log.info("overhead alert: %s", "on, home from " + ("--home" if args.home else "SDR Multitool's station")
             if home else "off (no home: give --home LAT,LON or set SDR Multitool's station)")
    async with httpx.AsyncClient() as http:
        src, look = Sources(http, args.sdr_json, Field(args.field), args.range), Lookup(http)
        WINDOW = WindowWatch(http)
        moved = asyncio.Event()

        def on_view(state: str):
            fid, _, rng = state.partition(" ")
            was = src.field.id
            if src.set_view(fid, int(rng) if rng.isdigit() else src.rng):
                log.info("screen shows %s at %d nm", src.field.id, src.rng)
                if src.field.id != was:
                    look.queue.clear()      # lookups still waiting were for the field just left
                moved.set()

        screen = None if args.print else PlanesScreen(args.host, on_view)
        if screen:
            await screen.start()
        worker = asyncio.create_task(look.worker())
        last_sent = 0.0
        first = True
        try:
            while True:
                await asyncio.gather(src.poll_sdr(), src.poll_net(), WINDOW.poll())
                if moved.is_set():
                    moved.clear()
                    last_sent = 0.0
                if not src.fresh and not src.sdr_ok:
                    await asyncio.sleep(0.5)    # nothing for this field yet: the screen says WAITING until there is
                    continue
                if args.once and first:
                    # give adsbdb a moment so the sample shows routes and types
                    build(src, look)
                    for _ in range(40):
                        if not look.queue:
                            break
                        await asyncio.sleep(1)
                    first = False
                if time.time() - last_sent >= SEND_EVERY:
                    msg, planes = build(src, look)
                    if screen:
                        ok = True
                        for part in msg.split("\n====\n"):
                            ok = ok and await screen.send(part)
                        if ok:
                            last_sent = time.time()
                            log.info("sent %d aircraft at %s (%s)", len(planes), src.field.id, src.label())
                    else:
                        print("----", time.strftime("%H:%M:%S"), src.field.id, f"{src.rng} nm", src.label(),
                              f"(SDR: {src.sdr_why})" if src.sdr_why else "")
                        print(msg)
                        last_sent = time.time()
                        if args.once:
                            return
                await asyncio.sleep(1)
        finally:
            worker.cancel()
            look.save()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-planes.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--sdr-json", help="a dump1090/readsb aircraft.json URL to read as well")
    ap.add_argument("--field", default="KPWM", choices=ORDER,
                    help="airport to follow until the screen says which one it is showing (with --print: the one)")
    ap.add_argument("--range", type=int, default=None, choices=RANGES, help="range in nm, as --field")
    ap.add_argument("--home", help="LAT,LON for the overhead alert (default: SDR Multitool's station)")
    ap.add_argument("--make-map", nargs="*", metavar="FIELD", default=None,
                    help="no field: print Portland's coastline arrays for firmware/planes.h; 'all' or field ids: "
                         "fetch those maps and write firmware/planes_maps.h")
    args = ap.parse_args()
    if args.range is None:
        args.range = FIELDS[args.field]["rng"]
    if args.make_map is not None:
        if not args.make_map:
            make_map()
        else:
            make_maps([f for f in ORDER if f != "KPWM"] if args.make_map == ["all"] else
                      [f for f in args.make_map if f in FIELDS])
        return
    setup_logging("planes", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
