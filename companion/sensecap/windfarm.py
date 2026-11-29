"""Feeds the Wind Farm firmware (windfarm.yaml): offshore wind off southern New England, from the real weather.

What is real and what is estimated:
  Wind at hub height, gusts, air temperature, visibility, cloud: Open-Meteo forecast model at the farm
    (https://open-meteo.com, CC BY 4.0, no key), wind interpolated between its 80/120/180 m levels.
  Sea state: the nearest NDBC buoy with a fresh wave reading (44097 Block Island, 44008 Nantucket, 44020
    Nantucket Sound; public domain), else Open-Meteo's marine model (sent as MODEL). The 48 hour wave forecast
    and the next work window (waves under 1.5 m) are always the marine model.
  Vessels: aisstream.io AIS inside the farm's box (see seafeed.py; the key is read at run time from Situation
    Room's config and never copied, printed or logged). Only the farm on screen is streamed (the firmware says
    which through its View text sensor). The feed is throttled, so vessels fill in over minutes. What a vessel
    is (service vessel, crew transfer, jack-up, cable layer, guard boat) is a guess from its AIS type, size
    and name.
  Output: ESTIMATED. Nobody publishes a farm's generation live. It is a generic power curve (cut-in 3 m/s,
    rated 11 m/s, cut-out 25 m/s) times the turbine positions charted in OpenStreetMap times the turbine's
    rating, less 12 % for wakes and outages. Rotor speed, homes (1.2 kW an average US home) and today's capacity
    factor come from the same estimate. Icing is a guess too: hub air at or below freezing in cloud, fog or
    freezing precipitation.
  All New England wind: ISO New England's live fuel mix (grid.py's ISO Express fetch), onshore and offshore.

Lines sent to the `set_windfarm` action (tab-separated, chunked):
  clock  unix
  f      farm hub_ms from_deg gust_ms rpm mw_est cap_mw cf_today_pct homes air_c vis_km cloud_pct state utc_off
         (state 0 turning, 1 below cut-in, 2 above cut-out, 3 icing)
  sea    farm hs_m period_s from_deg water_c source age_min        (source: buoy id or MODEL)
  iso    wind_mw age_min
  win    farm words
  fc     farm first_hour_unix "wind_dm/s:percent_of_capacity:hs_dm,..."   (48 hours in one field)
  b v farm | v mmsi lat_e5 lon_e5 sog cog kind length age_s name words | e v

Run: uv run python -m sensecap.windfarm [--host sensecap-windfarm.local] [--print] [--once] [--farm N]
     uv run python -m sensecap.windfarm --make-map   (writes firmware/windfarm_map.h from OpenStreetMap)
"""
import argparse
import asyncio
import datetime as dt
import json
import logging
import math
import re
import time
from zoneinfo import ZoneInfo

import httpx

from . import FIRMWARE, LOGS
from .buoys import NDBC, read_station
from .common import Screen, setup_logging
from .grid import Iso
from .seafeed import Chart, Fleet, ais_key, ais_loop, bbox, c_array, chunks, dp, land_mask, overpass, rle, text

log = logging.getLogger("sensecap.windfarm")
UA = {"User-Agent": "sensecap-companion/0.1"}
METEO = "https://api.open-meteo.com/v1/forecast"
MARINE = "https://marine-api.open-meteo.com/v1/marine"
CACHE = LOGS / "windfarm_ships.json"
LAST = LOGS / "windfarm_last.json"
CUT_IN, RATED_AT, CUT_OUT, LOSSES, HOME_KW, WINDOW_M = 3.0, 11.0, 25.0, 0.88, 1.2, 1.5
WX_EVERY, BUOY_EVERY, ISO_EVERY, STALE_S = 900, 900, 300, 20 * 60

# key, name, turbine words, MW each, hub m, rotor m, top rpm, centre lat, lon, time zone, buoys, where the power
# lands, camera heading, chart centre lat, lon, pixels per nautical mile
FARMS = [
    ("vw1", "VINEYARD WIND 1", "GE HALIADE-X 13 MW", 13.0, 150, 220, 7.8, 41.03, -70.49, "America/New_York",
     ("44097", "44008", "44020"), "BARNSTABLE", 270, 41.13, -70.50, 12.0),
    ("sfw", "SOUTH FORK WIND", "SIEMENS GAMESA 11 MW", 11.0, 140, 200, 8.5, 41.08, -71.17, "America/New_York",
     ("44097", "44008"), "EAST HAMPTON", 270, 41.09, -71.27, 14.0),
    ("rev", "REVOLUTION WIND", "SIEMENS GAMESA 11 MW", 11.0, 140, 200, 8.5, 41.17, -71.10, "America/New_York",
     ("44097", "44008"), "NORTH KINGSTOWN", 270, 41.21, -71.12, 13.0),
    ("biwf", "BLOCK ISLAND WIND FARM", "GE HALIADE 150 6 MW", 6.0, 100, 150, 11.5, 41.115, -71.52, "America/New_York",
     ("44097",), "BLOCK ISLAND", 200, 41.17, -71.55, 34.0),
    ("hs2", "HORNSEA 2", "SIEMENS GAMESA 8 MW", 8.0, 105, 167, 10.6, 53.94, 1.69, "Europe/London",
     (), "KILLINGHOLME", 250, 53.925, 1.815, 14.0),
]
CHARTS = [Chart("wf2_" + f[0], f[1], f[13], f[14], f[15]) for f in FARMS]
# south, west, north, east: each lease with a couple of miles around it (what counts as "on site")
BOXES = [(40.90, -70.72, 41.18, -70.30), (41.02, -71.30, 41.13, -71.05), (41.04, -71.33, 41.29, -70.92),
         (41.07, -71.58, 41.16, -71.46), (53.78, 1.30, 54.10, 2.10)]
INSTALLERS = re.compile(r"\b(INSTALLER|ORCA|BRAVE TERN|BOLD TERN|WIND SCYLLA|WIND ORCA|SCYLLA|VOLTAIRE|AEOLUS|"
                        r"VOLE AU VENT|INNOVATION|SEAJACKS|CHARYBDIS|PACIFIC ORCA|BOKALIFT|ORION|SLEIPNIR|THIALF)\b")
CABLE = re.compile(r"\b(CABLE|NEXANS|LIVING STONE|ISAAC NEWTON|LEONARDO DA VINCI|GIULIO VERNE|NKT VICTORIA|"
                   r"ULISSE|CONNECTOR|NEXUS|DEEP CYGNUS)\b")
CREW = re.compile(r"\b(WINDCAT|CTV|ATLANTIC (PIONEER|ENDEAVOR|RESOLVE)|GO LIBERTY|GO FREEDOM|WINDSERVE|"
                  r"NJORD|SEACAT|HST|MARINECO|GASPEE|ODYSSEY|GREEN STORM|RELENTLESS)\b")
SERVICE = re.compile(r"\b(ECO EDISON|EDISON|SOV|WIND OF (CHANGE|HOPE)|ESVAGT|EDDA|ACTA|NORWIND|WINDEA|ISLAND "
                     r"(CROWN|DILIGENCE)|REM|GRAMPIAN|SERVICE)\b")


def power_fraction(v: float) -> float:
    """A generic pitch-regulated turbine: nothing below cut-in or above cut-out, the cube of the wind between."""
    if v is None or v < CUT_IN or v >= CUT_OUT:
        return 0.0
    return min(1.0, (v ** 3 - CUT_IN ** 3) / (RATED_AT ** 3 - CUT_IN ** 3))


def at_hub(levels: dict[int, float | None], hub: float) -> float | None:
    """Wind at hub height, straight-line between the model levels either side."""
    have = sorted((h, v) for h, v in levels.items() if v is not None)
    if not have:
        return None
    for (h0, v0), (h1, v1) in zip(have, have[1:]):
        if h0 <= hub <= h1:
            return v0 + (v1 - v0) * (hub - h0) / (h1 - h0)
    return have[0][1] if hub < have[0][0] else have[-1][1]


def vessel_kind(s: dict) -> tuple[str, str]:
    """(letter, words). S service operation vessel, C crew transfer, J jack-up or installation, L cable layer,
    G guard or fishing boat, O anything else. A guess from the AIS type, the length and the name."""
    name, code, length = (s.get("name") or "").upper(), s.get("type_code") or 0, s.get("length") or 0
    if INSTALLERS.search(name) or (length >= 110 and code in (33, 34, 52, 90)):
        return "J", "INSTALLATION VESSEL"
    if CABLE.search(name):
        return "L", "CABLE LAYER"
    if SERVICE.search(name) or (60 <= length < 110 and code in (33, 34, 53, 59, 90, 99)):
        return "S", "SERVICE VESSEL"
    if CREW.search(name) or (40 <= code <= 49) or (0 < length <= 35 and (60 <= code <= 69 or code in (90, 99))):
        return "C", "CREW TRANSFER"
    if code == 30 or "GUARD" in name:
        return "G", "GUARD BOAT" if "GUARD" in name else "FISHING BOAT"
    if code in (31, 32, 52):
        return "G", "TUG"
    if 70 <= code <= 89:
        return "O", "PASSING SHIP"
    if code in (36, 37):
        return "O", "YACHT"
    return "O", "VESSEL"


class State:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.fleet = Fleet(CACHE)
        self.iso = Iso(http)
        self.view = 0
        self.wx: dict[int, dict] = {}            # farm -> weather and forecast
        self.buoys: dict[str, dict] = {}
        self.wind_mw: float | None = None
        self.wind_at = 0.0
        self.wx_at = self.buoy_at = self.iso_at = 0.0
        try:
            c = json.loads(LAST.read_text(encoding="utf-8"))
            self.wx = {int(k): v for k, v in c.get("wx", {}).items()}
            self.buoys, self.wind_mw, self.wind_at = c.get("buoys", {}), c.get("wind_mw"), c.get("wind_at", 0)
        except (OSError, ValueError):
            pass

    def boxes(self):
        return [BOXES[self.view]]

    async def poll(self):
        now = time.time()
        if now - self.wx_at >= WX_EVERY:
            self.wx_at = now
            await self.weather()
        if now - self.buoy_at >= BUOY_EVERY:
            self.buoy_at = now
            for sid in sorted({b for f in FARMS for b in f[10]}):
                try:
                    r = await self.http.get(f"{NDBC}/{sid}.txt", headers=UA, timeout=30)
                    if r.status_code == 200:
                        self.buoys[sid] = read_station(r.text, None, now) | {"t": now}
                except Exception as exc:
                    log.info("buoy %s: %s", sid, type(exc).__name__)
        if now - self.iso_at >= ISO_EVERY:
            self.iso_at = now
            try:
                mix = (await self.iso.ask("fuelmix"))["GenFuelMixes"]["GenFuelMix"]
                latest = max(m["BeginDate"] for m in mix)
                self.wind_mw = sum(float(m["GenMw"]) for m in mix if m["BeginDate"] == latest and m["FuelCategory"] == "Wind")
                self.wind_at = dt.datetime.fromisoformat(latest).timestamp()
            except Exception as exc:
                log.info("ISO-NE fuel mix: %s", type(exc).__name__)
        try:
            LOGS.mkdir(exist_ok=True)
            LAST.write_text(json.dumps({"wx": self.wx, "buoys": self.buoys, "wind_mw": self.wind_mw,
                                        "wind_at": self.wind_at}), encoding="utf-8")
        except OSError:
            pass

    async def weather(self):
        where = {"latitude": ",".join(str(f[7]) for f in FARMS), "longitude": ",".join(str(f[8]) for f in FARMS),
                 "timezone": "UTC", "past_days": 1, "forecast_days": 3}
        levels = "wind_speed_80m,wind_speed_120m,wind_speed_180m,wind_direction_120m"
        try:
            r = await self.http.get(METEO, headers=UA, timeout=40, params=where | {
                "wind_speed_unit": "ms", "hourly": levels + ",temperature_120m",
                "current": levels + ",wind_gusts_10m,temperature_120m,temperature_2m,visibility,cloud_cover,weather_code"})
            r.raise_for_status()
            met = r.json()
            r = await self.http.get(MARINE, headers=UA, timeout=40, params=where | {
                "hourly": "wave_height", "current": "wave_height,wave_period,wave_direction,sea_surface_temperature"})
            r.raise_for_status()
            sea = r.json()
        except Exception as exc:
            log.warning("Open-Meteo: %s", exc)
            return
        for i, f in enumerate(FARMS):
            m, s = met[i], sea[i]
            c, h = m["current"], m["hourly"]
            hub = [at_hub({80: h["wind_speed_80m"][k], 120: h["wind_speed_120m"][k], 180: h["wind_speed_180m"][k]}, f[4])
                   for k in range(len(h["time"]))]
            waves = dict(zip(s["hourly"]["time"], s["hourly"]["wave_height"]))
            self.wx[i] = {
                "t": time.time(),
                "wind": at_hub({80: c.get("wind_speed_80m"), 120: c.get("wind_speed_120m"), 180: c.get("wind_speed_180m")}, f[4]),
                "dir": c.get("wind_direction_120m"), "gust": c.get("wind_gusts_10m"), "hub_c": c.get("temperature_120m"),
                "air": c.get("temperature_2m"), "vis": c.get("visibility"), "cloud": c.get("cloud_cover"),
                "code": c.get("weather_code"), "hours": h["time"], "hub": hub,
                "hs": [waves.get(t) for t in h["time"]], "sea": s.get("current") or {}}
        log.info("weather: " + ", ".join(f"{f[0]} {self.wx[i]['wind'] or 0:.1f} m/s" for i, f in enumerate(FARMS) if i in self.wx))

    def lines(self) -> list[str]:
        now = time.time()
        i = self.view
        f = FARMS[i]
        tz = ZoneInfo(f[9])
        out = [f"clock\t{int(now)}"]
        w = self.wx.get(i)
        if w and now - w["t"] < 3 * 3600 and w.get("wind") is not None:
            v = w["wind"]
            frac = power_fraction(v)
            icing = (w.get("hub_c") is not None and w["hub_c"] <= 0
                     and ((w.get("vis") or 1e9) < 1000 or (w.get("cloud") or 0) >= 90 or (w.get("code") or 0) in (48, 56, 57, 66, 67, 71, 73, 75, 77, 85, 86)))
            state = 3 if icing and v >= CUT_IN else 1 if v < CUT_IN else 2 if v >= CUT_OUT else 0
            if state == 3:
                frac = 0.0
            cap = TURBINES.get(f[0], 0) * f[3]
            mw = cap * frac * LOSSES
            rpm = 0.0 if state else f[6] * max(0.42, min(1.0, v / RATED_AT))
            today = dt.datetime.now(tz).date()
            day = [power_fraction(x) * LOSSES for t, x in zip(w["hours"], w["hub"])
                   if x is not None and dt.datetime.fromisoformat(t + "+00:00").astimezone(tz).date() == today
                   and dt.datetime.fromisoformat(t + "+00:00").timestamp() <= now]
            cf = round(100 * sum(day) / len(day)) if day else round(100 * frac * LOSSES)
            off = int(dt.datetime.now(tz).utcoffset().total_seconds())
            out.append("f\t" + "\t".join([
                str(i), f"{v:.1f}", f"{w.get('dir') or 0:.0f}", f"{w.get('gust') or 0:.1f}", f"{rpm:.1f}", f"{mw:.0f}",
                f"{cap:.0f}", str(cf), str(round(mw * 1000 / HOME_KW / 1000) * 1000), f"{w.get('air') if w.get('air') is not None else 99:.0f}",
                f"{(w.get('vis') or 30000) / 1000:.1f}", f"{w.get('cloud') or 0:.0f}", str(state), str(off)]))
            # sea state: a buoy when one has a fresh wave reading, else the model
            sea = None
            for sid in f[10]:
                b = self.buoys.get(sid)
                if b and b.get("wvht") is not None and b.get("age") is not None and b["age"] + (now - b["t"]) / 60 < 150:
                    sea = (b["wvht"], b.get("dpd") or 0, b.get("mwd") if b.get("mwd") is not None else -1,
                           b.get("wtmp") if b.get("wtmp") is not None else 99, sid, b["age"] + (now - b["t"]) / 60)
                    break
            if sea is None and w["sea"].get("wave_height") is not None:
                c = w["sea"]
                sea = (c["wave_height"], c.get("wave_period") or 0, c.get("wave_direction") or -1,
                       c.get("sea_surface_temperature") if c.get("sea_surface_temperature") is not None else 99, "MODEL", 0)
            if sea:
                out.append(f"sea\t{i}\t{sea[0]:.1f}\t{sea[1]:.0f}\t{sea[2]:.0f}\t{sea[3]:.0f}\t{sea[4]}\t{sea[5]:.0f}")
            # 48 hours from this hour, and the next run of calm enough sea
            hour = int(now // 3600) * 3600
            stamps = [dt.datetime.fromisoformat(t + "+00:00").timestamp() for t in w["hours"]]
            k0 = next((k for k, t in enumerate(stamps) if t >= hour), None)
            if k0 is not None:
                cells, calm = [], []
                for k in range(k0, min(k0 + 48, len(stamps))):
                    x, hs = w["hub"][k], w["hs"][k]
                    cells.append(f"{round((x or 0) * 10)}:{round(100 * power_fraction(x) * LOSSES)}:{round((hs if hs is not None else -0.1) * 10)}")
                    calm.append(hs is not None and hs < WINDOW_M)
                out.append(f"fc\t{i}\t{int(stamps[k0])}\t" + ",".join(cells))

                def at(k):
                    return dt.datetime.fromtimestamp(stamps[k0 + k], tz).strftime("%a %H:00").upper()
                now_calm = sea[0] < WINDOW_M if sea else (calm[0] if calm else False)
                if now_calm:
                    end = next((k for k, ok in enumerate(calm) if not ok and k > 0), None)
                    words = f"OPEN NOW TO {at(end)}" if end is not None else "OPEN NOW, 48 H AHEAD"
                else:
                    start = next((k for k, ok in enumerate(calm) if ok and k > 0), None)
                    words = f"OPENS {at(start)}" if start is not None else "NONE IN 48 H"
                out.append(f"win\t{i}\t{words}")
        if self.wind_mw is not None and now - self.wind_at < 3600 and f[9] == "America/New_York":
            out.append(f"iso\t{self.wind_mw:.0f}\t{(now - self.wind_at) / 60:.0f}")
        out.append(f"b\tv\t{i}")
        rows = []
        for s in self.fleet.ships.values():
            age = now - s.get("t", 0)
            if age > STALE_S or s.get("lat") is None or not (BOXES[i][0] <= s["lat"] <= BOXES[i][2] and BOXES[i][1] <= s["lon"] <= BOXES[i][3]):
                continue
            kind, words = vessel_kind(s)
            rows.append(("JLSCGO".index(kind), -(s.get("length") or 0), s, kind, words, age))
        rows.sort(key=lambda r: r[:2])
        for _, _, s, kind, words, age in rows[:24]:
            out.append("v\t" + "\t".join([
                str(s["mmsi"]), str(round(s["lat"] * 1e5)), str(round(s["lon"] * 1e5)), f"{s['sog']:.1f}",
                f"{s['cog'] if s.get('cog') is not None else (s.get('hdg') or 0):.0f}", kind, str(int(s.get("length") or 0)),
                f"{age:.0f}", text(s.get("name"), 20) or f"MMSI {s['mmsi']}", words]))
        out.append("e\tv")
        return out


# ---- the lease charts for windfarm_map.h ------------------------------------------------------------------
def osm_wind(key: str, box) -> list:
    b = bbox(box)
    return overpass(f'[out:json][timeout:180];(node["generator:source"="wind"]{b};nwr["power"="substation"]{b};'
                    f'way["power"="cable"]{b};);out geom;', f"wind_{key}", max_age_days=30, tries=4)


def farm_parts(key: str, els: list):
    """(turbines, substations, export cables) as lat/lon lists, picked out of everything OpenStreetMap has nearby."""
    def mw(e):
        return (e["tags"].get("generator:output:electricity") or "").split(" ")[0]

    def centre(e):
        if e["type"] == "node":
            return e["lat"], e["lon"]
        g = e.get("geometry") or [m for mem in e.get("members", []) for m in (mem.get("geometry") or [])]
        return sum(p["lat"] for p in g) / len(g), sum(p["lon"] for p in g) / len(g)

    gens = [e for e in els if e["type"] == "node" and (e.get("tags") or {}).get("generator:source") == "wind"]
    subs = [e for e in els if (e.get("tags") or {}).get("power") == "substation"]
    cables = [e for e in els if e["type"] == "way" and (e.get("tags") or {}).get("power") == "cable"]

    def named(e, *words):
        t = e.get("tags") or {}
        s = " ".join(str(t.get(k, "")) for k in ("name", "description", "operator")).upper()
        return any(w in s for w in words)
    if key == "vw1":
        t = [e for e in gens if mw(e) == "13"]
        s = [e for e in subs if named(e, "VINEYARD")]
        c = [e for e in cables if named(e, "VINEYARD WIND 1 HVAC")]
    elif key == "sfw":
        t = [e for e in gens if named(e, "SOUTH FORK")]
        s = [e for e in subs if named(e, "SOUTH FORK")]
        c = [e for e in cables if named(e, "SOUTH FORK")]
    elif key == "rev":
        def row(e):                     # lease row letters: Sunrise Wind's rows (AS and later) are not this farm
            return ((e["tags"].get("name") or e["tags"].get("ref") or "ZZ").upper() + "ZZ")[:2]
        t = [e for e in gens if mw(e) == "11" and not named(e, "SOUTH FORK") and row(e) < "AS"]
        s = [e for e in subs if named(e, "REVOLUTION")]
        c = [e for e in cables if named(e, "REVOLUTION WIND EXPORT", "REVOLUTION WIND INTERLINK")]
    elif key == "biwf":
        t = [e for e in gens if mw(e) == "6"]
        s = []
        c = [e for e in cables if named(e, "SEA2SHORE")]
    else:
        t = [e for e in gens if mw(e) == "8"]
        s = [e for e in subs if (e.get("tags") or {}).get("location") == "platform" or named(e, "HORNSEA")]
        s = [e for e in s if any(math.hypot(centre(e)[0] - g["lat"], (centre(e)[1] - g["lon"]) * 0.59) < 0.08 for g in t)]
        c = []
    return ([(e["lat"], e["lon"]) for e in t], [centre(e) for e in s],
            [[(p["lat"], p["lon"]) for p in e["geometry"]] for e in c])


def make_map():
    o = ["// Generated by: uv run python -m sensecap.windfarm --make-map",
         "// Turbine positions, offshore substations and export cables: OpenStreetMap contributors (ODbL).",
         "// Coast: OpenStreetMap coastline (ODbL). Counts are the positions charted there, not turbines running.",
         "#pragma once", "#include <cstdint>", "namespace windfarm {",
         "struct Farm { const char *name, *model, *landfall; float lat, lon, ppn, mw_each, hub_m, rotor_m, top_rpm, cam;",
         "              int nturb; const int16_t *turb; int nsub; const int16_t *subs; int ncable; const int16_t *cable;",
         "              const uint16_t *land; float c_lat, c_lon; };"]
    rows, counts = [], {}
    for i, (f, ch) in enumerate(zip(FARMS, CHARTS)):
        box = ch.box(0.05)
        box = (min(box[0], f[7] - 0.4), min(box[1], f[8] - 0.6), max(box[2], f[7] + 0.4), max(box[3], f[8] + 0.6))
        turb, subs, cables = farm_parts(f[0], osm_wind(f[0], box))
        counts[f[0]] = len(turb)
        tp = [round(v) for la, lo in sorted(turb, reverse=True) for v in ch.xy(la, lo)]
        sp = [round(v) for la, lo in subs for v in ch.xy(la, lo)]
        cp, nc = [], 0
        for line in cables:
            pts = [(round(x), round(y)) for x, y in dp([ch.xy(*p) for p in line], 0.8) if -300 < x < 780 and -300 < y < 660]
            if len(pts) >= 2:
                cp += [len(pts)] + [v for p in pts for v in p]
                nc += 1
        try:
            mask = land_mask(ch)
        except (SystemExit, Exception) as exc:      # an open-sea chart is still a chart
            log.info("%s: no coast (%s)", f[0], exc)
            import numpy as np
            mask = np.zeros((358, 480), dtype=np.uint8)
        o += [c_array(f"TURB{i}", tp, "int16_t"), c_array(f"SUBS{i}", sp, "int16_t"), c_array(f"CABLE{i}", cp, "int16_t"),
              c_array(f"LAND{i}", rle(mask))]
        rows.append(f'  {{"{f[1]}", "{f[2]}", "{f[11]}", {f[13]}f, {f[14]}f, {float(f[15])}f, {f[3]}f, {float(f[4])}f, {float(f[5])}f, '
                    f'{f[6]}f, {float(f[12])}f, {len(turb)}, TURB{i}, {len(subs)}, SUBS{i}, {nc}, CABLE{i}, LAND{i}, {f[7]}f, {f[8]}f}},')
        log.info("%s: %d turbines, %d substations, %d cable pieces", f[0], len(turb), len(subs), nc)
    o.append("static const Farm FARMS[] = {\n" + "\n".join(rows) + "\n};")
    o.append("}  // namespace windfarm")
    o.insert(3, "// charted " + " ".join(f"{k}={v}" for k, v in counts.items()))
    (FIRMWARE / "windfarm_map.h").write_text("\n".join(o) + "\n", encoding="utf-8")
    print("windfarm_map.h written:", counts)


def _charted() -> dict:
    try:
        head = (FIRMWARE / "windfarm_map.h").read_text(encoding="utf-8")[:600]
        return {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", re.search(r"// charted (.*)", head).group(1))}
    except (OSError, AttributeError):
        return {}


TURBINES = _charted()          # positions charted in OpenStreetMap when the map was last made


# ---- main loop ------------------------------------------------------------------------------------------
class FarmScreen(Screen):
    """Screen that also follows the firmware's View text sensor (the farm on screen)."""

    def __init__(self, host: str, on_view):
        super().__init__(host, "set_windfarm", "sensecap-windfarm")
        self.on_view = on_view

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        key = next((e.key for e in entities if isinstance(e, TextSensorInfo) and e.object_id == "view"), None)

        def on_state(st):
            if isinstance(st, TextSensorState) and st.key == key and not st.missing_state:
                self.on_view(st.state)

        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else " (no set_windfarm action: other firmware?)")
        self.connected.set()


async def run(args):
    async with httpx.AsyncClient(follow_redirects=True) as http:
        state = State(http)
        state.view = max(0, min(len(FARMS) - 1, args.farm))
        changed = asyncio.Event()

        def on_view(v: str):
            if v.isdigit() and int(v) < len(FARMS) and int(v) != state.view:
                state.view = int(v)
                changed.set()
                log.info("on screen: %s", FARMS[state.view][0])

        screen = None if args.print else FarmScreen(args.host, on_view)
        if screen:
            await screen.start()
        ais = asyncio.create_task(ais_loop(state.fleet, state.boxes))
        started = saved = time.time()
        try:
            while True:
                await state.poll()
                if args.once and ais_key() and time.time() - started < args.wait and not ais.done():
                    await asyncio.sleep(1)
                    continue
                state.fleet.prune(3600)
                msgs = chunks(state.lines())
                if screen:
                    for m in msgs:
                        if not await screen.send(m):
                            break
                        await asyncio.sleep(0.05)
                else:
                    print("----", time.strftime("%H:%M:%S"), "connected" if state.fleet.connected else "no stream",
                          f"{state.fleet.heard} messages")
                    print("\n".join(msgs))
                if time.time() - saved > 300 or args.once:
                    state.fleet.save()
                    saved = time.time()
                if args.once:
                    return
                changed.clear()
                try:
                    await asyncio.wait_for(changed.wait(), 10)      # a swipe is answered at once
                except asyncio.TimeoutError:
                    pass
        finally:
            ais.cancel()
            state.fleet.save()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-windfarm.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: listen for --wait seconds, print once, exit")
    ap.add_argument("--wait", type=float, default=60)
    ap.add_argument("--farm", type=int, default=0, help="farm to start on (0 Vineyard Wind 1 .. 4 Hornsea 2)")
    ap.add_argument("--make-map", action="store_true", help="write firmware/windfarm_map.h")
    args = ap.parse_args()
    if args.once:
        args.print = True
    setup_logging("windfarm", console=not args.print or args.make_map)
    if args.make_map:
        make_map()
        return
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
