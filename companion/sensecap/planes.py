"""Feeds the Plane Spotter firmware (planes.yaml) with the aircraft around Portland, Maine.

Sources, merged by ICAO hex (the freshest position wins):
  SDR   The own receiver: SDR Multitool's always-on plane service (http://127.0.0.1:8074/data/aircraft.json),
        which owns a dongle and decodes 1090 MHz with no window open. If it isn't running, SDR Multitool's
        ADS-B tool (http://127.0.0.1:8073, capability adsb.live) when that app has it started.
        A dump1090/readsb aircraft.json URL can be given as well (--sdr-json).
  NET   adsb.fi open data (no key), every 6 s. adsb.lol is the fallback, at most every 4 min
        (it allows 500 requests a day without a key). airplanes.live now refuses keyless clients.
Details: SDR Multitool's offline tar1090 aircraft database (read-only), the feed's own fields, then
adsbdb.com for routes (by callsign) and anything missing (by hex), cached in logs/planes_lookup.json.

Lines sent to the `set_planes` action (tab-separated):
  src  <SDR|NET|SDR+NET|NO DATA>  <count>
  ac   hex callsign x_nm y_nm alt_ft gs_kt track_deg vrate_fpm age_s kind lvl flag squawk reg type
       type_name operator orig dest orig_name dest_name source dist_nm category
x/y are nautical miles east/north of KPWM. kind: A arrival, D departure, G on the ground, N other.
lvl: 2 emergency, 1 interesting (flag says why), 0 normal. Sorted most important first.

Run: uv run python -m sensecap.planes [--host sensecap-planes.local] [--print] [--once]
     uv run python -m sensecap.planes --make-map   (prints the coastline arrays for planes.h)
"""
import argparse
import asyncio
import json
import logging
import math
import re
import sqlite3
import time
from pathlib import Path

import httpx

from . import LOGS
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.planes")

LAT0, LON0, FIELD_FT = 43.6462, -70.3093, 76   # KPWM
KLAT = math.cos(math.radians(LAT0))
RADIUS_NM = 65                                   # covers the corners of the widest (50 nm) view
MAX_AIRCRAFT = 30
UA = {"User-Agent": "sensecap-planes/0.1"}

SDRMT = "http://127.0.0.1:8073"
PLANESVC = "http://127.0.0.1:8074/data/aircraft.json"
SDRMT_DB = Path(r"D:\Projects\Apps\SDRMultitool\data\aircraftdb\aircraft.sqlite3")
ADSBFI = f"https://opendata.adsb.fi/api/v2/lat/{LAT0}/lon/{LON0}/dist/{RADIUS_NM}"
ADSBLOL = f"https://api.adsb.lol/v2/point/{LAT0}/{LON0}/{RADIUS_NM}"
ADSBDB = "https://api.adsbdb.com/v0"
NET_EVERY, LOL_EVERY, SDR_EVERY, SEND_EVERY = 6.0, 240.0, 2.0, 5.0
CACHE = LOGS / "planes_lookup.json"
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


def xy(lat: float, lon: float) -> tuple[float, float]:
    return (lon - LON0) * 60 * KLAT, (lat - LAT0) * 60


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
    def __init__(self, http: httpx.AsyncClient, sdr_json: str | None):
        self.http = http
        self.sdr_json = sdr_json
        self.net: dict[str, dict] = {}
        self.sdr: dict[str, dict] = {}
        self.net_ok = self.sdr_ok = False
        self.net_at = self.lol_at = self.sdr_at = 0.0
        self.sdr_why = ""

    async def poll_sdr(self):
        now = time.time()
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
        try:
            r = await self.http.get(ADSBFI, headers=UA, timeout=10)
            r.raise_for_status()
            rows = r.json().get("aircraft")
        except Exception as exc:
            log.debug("adsb.fi failed: %s", exc)
        if rows is None and now - self.lol_at >= LOL_EVERY:
            self.lol_at = now
            try:
                r = await self.http.get(ADSBLOL, headers=UA, timeout=10)
                r.raise_for_status()
                rows = r.json().get("ac")
            except Exception as exc:
                log.debug("adsb.lol failed: %s", exc)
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


def judge(p: dict) -> tuple[int, str]:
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
    if not p["ground"] and alt and alt - FIELD_FT < 1000 and p["dist"] > 4:
        return 1, "LOW"
    if alt > 43000:
        return 1, "HIGH"
    return 0, ""


def build(src: Sources, look: Lookup) -> tuple[str, list[dict]]:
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
    planes = planes[:MAX_AIRCRAFT]
    lines = [f"src\t{src.label()}\t{len(planes)}"]
    now = time.time()
    for p in planes:
        operator = p.get("airline") or p["owner"]
        f = [p["hex"].upper(), text(p["callsign"], 8) or text(p["reg"], 8) or p["hex"].upper(),
             f"{p['x']:.3f}", f"{p['y']:.3f}", str(int(p["alt"] or 0)), str(int(p["gs"] or 0)),
             str(int(p["track"] or 0)), str(int(p["vr"] or 0)), f"{max(0.0, now - p['pos_time']):.1f}",
             p["kind"], str(p["lvl"]), p["flag"], text(p["squawk"], 4), text(p["reg"], 10), text(p["type"], 4),
             text(p["type_name"], 30), text(operator, 34), text(p.get("orig", ""), 4), text(p.get("dest", ""), 4),
             text(p.get("orig_name", ""), 16), text(p.get("dest_name", ""), 16), p["source"],
             f"{p['dist']:.1f}", text(p["category"], 2)]
        lines.append("ac\t" + "\t".join(f))
    return "\n".join(lines), planes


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


# ---- main loop ---------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_planes", "sensecap-planes")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        src, look = Sources(http, args.sdr_json), Lookup(http)
        worker = asyncio.create_task(look.worker())
        last_sent = 0.0
        first = True
        try:
            while True:
                await asyncio.gather(src.poll_sdr(), src.poll_net())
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
                        if await screen.send(msg):
                            last_sent = time.time()
                            log.info("sent %d aircraft (%s)", len(planes), src.label())
                    else:
                        print("----", time.strftime("%H:%M:%S"), src.label(),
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
    ap.add_argument("--make-map", action="store_true", help="print the coastline arrays for firmware/planes.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("planes", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
