"""Feeds the Lights firmware (lights.yaml): a night chart of Casco Bay where every lit aid flashes its real
characteristic. The firmware keeps time itself and flashes without the PC; this sends what changes:

  NWS observation   https://api.weather.gov/stations/KPWM/observations/latest   visibility (US Government)
  Open-Meteo        https://api.open-meteo.com/v1/forecast                       visibility when NWS has none
  NOAA CO-OPS       station 8418150 Portland: water level and the next high or low (US Government)
  aisstream.io      ships in the bay as running lights (one websocket, key read from Situation Room's config
                    at run time and never copied, printed or logged)

Lines sent to the `set_lights` action (tab-separated):
  clock  unix  utc_offset_s
  wx     visibility_m  <OBS|MODEL>
  tide   feet_above_mllw  <R|F|S>  <H|L>  next_unix
  sh     lat_e5  lon_e5  cog  sog_kn  length_m          (after `b s`, closed by `e s`)

--make-map writes firmware/lights_map.h: land and tidal-flat masks (OpenStreetMap coastline and wetlands, ODbL),
depth grids (NOAA ETOPO 2022 15 arc-second via NOAA ERDDAP, public domain) and the table of lit aids from
NOAA's electronic charts (ENC Direct to GIS, public domain: the lights, buoys, beacons and fog signals of
the harbour and coastal bands, which carry the USCG Light List's characteristics and flash sequences), with
each characteristic turned into its on/off sequence by pattern() below.

Run: uv run python -m sensecap.lights [--host sensecap-lights.local] [--print] [--once]
     uv run python -m sensecap.lights --make-map
"""
import argparse
import asyncio
import datetime as dt
import logging
import math
import re
import time

import httpx

from . import FIRMWARE, LOGS
from .common import Screen, setup_logging
from .seafeed import (MAP_H, MAP_W, Chart, Fleet, ais_key, ais_loop, bbox, c_array, in_box, land_mask, overpass,
                      poly_mask, rle, text)

log = logging.getLogger("sensecap.lights")
UA = {"User-Agent": "sensecap-lights/0.1"}
CHARTS = [Chart("lt_harbor", "PORTLAND HARBOR", 43.645, -70.215, 75),
          Chart("lt_bay", "CASCO BAY", 43.68, -70.08, 22),
          Chart("lt_coast", "COAST", 43.57, -70.04, 12.5)]
AREA = CHARTS[2].box(0.02)
AIS_BOX = CHARTS[1].box(0.0)
COOPS = "https://api.tidesandcurrents.noaa.gov/api/prod/datagetter"
STATION = "8418150"
ERDDAP = "https://coastwatch.pfeg.noaa.gov/erddap/griddap"
CACHE = LOGS / "lights_ships.json"
GRID_W, GRID_H = 120, 90                 # depth grid: one cell per 4 chart pixels

COLOURS = {"white": "W", "red": "R", "green": "G", "yellow": "Y", "amber": "Y", "orange": "Y", "blue": "W"}
COLOUR_WORD = {"W": "WHITE", "R": "RED", "G": "GREEN", "Y": "YELLOW"}
CHAR_WORD = {"F": "FIXED", "FL": "FLASHING", "LFL": "LONG FLASHING", "Q": "QUICK", "VQ": "VERY QUICK",
             "UQ": "ULTRA QUICK", "IQ": "INTERRUPTED QUICK", "ISO": "ISOPHASE", "OC": "OCCULTING", "MO": "MORSE"}
MORSE = {"A": ".-", "B": "-...", "C": "-.-.", "D": "-..", "K": "-.-", "N": "-.", "P": ".--.", "R": ".-.", "U": "..-"}

# The lighthouses named on the chart: position, characteristic, height (ft), range (nm), fog signal and the year
# the station was first lit. From the USCG Light List, Volume I; used where OpenStreetMap has no value.
FAMOUS = [  # key, lat, lon, character, group, colours, period, height, range, fog, fog period, year
    ("PORTLAND HEAD", 43.6231, -70.2079, "Fl", "", "W", 4, 101, 24, "HORN", 15, 1791),
    ("RAM ISLAND LEDGE", 43.6315, -70.1873, "Fl", "2", "W", 6, 77, 8, "HORN", 10, 1905),
    ("SPRING POINT LEDGE", 43.6521, -70.2239, "Fl", "", "W", 6, 54, 12, "HORN", 10, 1897),
    ("PORTLAND BREAKWATER", 43.6556, -70.2349, "Fl", "", "W", 4, 30, 6, "", 0, 1875),
    ("HALFWAY ROCK", 43.6557, -70.0369, "Fl", "", "R", 5, 76, 14, "HORN", 30, 1871),
    ("CAPE ELIZABETH", 43.5660, -70.2000, "Fl", "4", "W", 15, 129, 15, "HORN", 60, 1828),
    ("SEGUIN", 43.7075, -69.7581, "F", "", "W", 0, 180, 18, "HORN", 20, 1795),
    ("CUCKOLDS", 43.7795, -69.6500, "Fl", "2", "W", 6, 59, 12, "HORN", 15, 1907),
    ("WOOD ISLAND", 43.4569, -70.3291, "Al", "", "WG", 10, 71, 18, "HORN", 30, 1808),
    ("GOAT ISLAND", 43.3578, -70.4250, "Fl", "", "W", 6, 38, 12, "HORN", 15, 1835),
]
YEARS = {"POND ISLAND": 1821, "PERKINS ISLAND": 1898, "SQUIRREL POINT": 1898, "DOUBLING POINT": 1898, "RAM ISLAND LIGHT": 1883}
PLACES = [("PORTLAND", 43.6640, -70.2700, 7), ("S PORTLAND", 43.6330, -70.2620, 1), ("PEAKS I", 43.6600, -70.1930, 3),
          ("CUSHING I", 43.6440, -70.1990, 1), ("LONG I", 43.6900, -70.1560, 2), ("CHEBEAGUE", 43.7370, -70.1150, 2),
          ("FALMOUTH", 43.7300, -70.2600, 2), ("HARPSWELL", 43.7800, -69.9800, 2),
          ("BAILEY I", 43.7300, -70.0000, 2), ("SACO BAY", 43.4900, -70.3000, 4), ("KENNEBEC R", 43.7700, -69.8300, 4),
          ("BIDDEFORD", 43.4700, -70.4300, 4), ("FORT GORGES", 43.6630, -70.2215, 1)]


# ---- the light-character engine ---------------------------------------------------------------------
def pattern(ch: str, group: str, period: float, ncol: int = 1, seq: str = "") -> tuple[float, list]:
    """(period_s, [(start_s, lit_s, colour index)]) for one cycle; period 0 with no flashes = fixed light.

    F, Fl, Fl(n), Fl(n+m), LFl, Q, VQ, UQ, IQ, Q(n), Iso, Oc, Oc(n), Mo(x), and Al. alternating colours.
    Flash lengths come from the chart's own sequence where it has one; otherwise they follow USCG practice (Fl 4s = 0.4 s, Fl 6s = 0.6 s, Fl(2) 6s = 1 s flashes, Q = 0.3 s on in
    every second, Mo(A) = 0.4 s dot and 2 s dash) (the fallback)."""
    c = ch.upper().replace(" ", "")
    alt = c.startswith("AL")
    c = c.removeprefix("AL.").removeprefix("AL")
    m = re.match(r"([A-Z]+)\(([^)]+)\)", c)          # the group is sometimes written into the character
    if m:
        c, group = m.group(1), group or m.group(2)
    c = c or ("FL" if alt else "F")
    groups = [int(g) for g in re.findall(r"\d+", group or "")] or [1]
    out: list[tuple[float, float, int]] = []
    # 1. a real sequence: lit and (dark) seconds in turn, e.g. "0.4+(3.6)" or "1+(1)+1+(3)"
    toks = re.findall(r"\(?[\d.]+\)?", seq or "")
    if toks and c != "F":
        t = 0.0
        for tok in toks:
            v = float(tok.strip("()"))
            if not tok.startswith("("):
                out.append((t, v, 0))
            t += v
        if out and abs(t - (period or t)) < 0.6:
            period = period or t
            return period, [(a, b, i % ncol if alt else 0) for i, (a, b, _) in enumerate(out)]
        out = []
    if c == "F":
        if alt and ncol > 1:                          # alternating fixed colours
            period = period or 10.0
            return period, [(i * period / ncol, period / ncol, i) for i in range(ncol)]
        return 0.0, []
    if c in ("Q", "VQ", "UQ", "IQ"):
        step, on = {"Q": (1.0, 0.3), "IQ": (1.0, 0.3), "VQ": (0.5, 0.2), "UQ": (0.25, 0.1)}[c]
        n = sum(groups) if group else 0
        if c == "IQ":
            period = period or 10.0
            n = max(1, int(period * 0.55 / step))
        if not n:
            return step, [(0.0, on, 0)]
        period = max(period or 0, n * step + 2.0)
        return period, [(i * step, on, i % ncol if alt else 0) for i in range(n)]
    if c == "ISO":
        period = period or 6.0
        return period, [(0.0, period / 2, 0)]
    if c == "OC":
        period = period or 4.0
        n = sum(groups)
        dark = min(1.0, period / (2 * n + 2))
        t = 0.0
        for i in range(n):                            # lit, then an eclipse; the last lit stretch is the long one
            lit = dark if i < n - 1 else period - n * dark - (n - 1) * dark
            out.append((t, lit, 0))
            t += lit + dark
        return period, out
    if c == "MO":
        code = MORSE.get((re.sub(r"[^A-Z]", "", (group or "A").upper()) or "A")[0], ".-")
        period = period or 8.0
        dash = 2.0 if period >= 7 else 1.2
        t = 0.0
        for sym in code:
            lit = 0.4 if sym == "." else dash
            out.append((t, lit, 0))
            t += lit + 0.4
        return max(period, t + 1.0), out
    # Fl and LFl, single, group or composite group
    long_ = c == "LFL"
    total = sum(groups) * (ncol if alt and sum(groups) == 1 else 1)
    period = period or (10.0 if long_ else 4.0)
    if alt and sum(groups) == 1:                      # Al.WG 10s: a flash of each colour, evenly spaced
        fl = 2.0 if long_ else max(0.3, min(1.0, period / ncol * 0.2))
        return period, [(i * period / ncol, fl, i) for i in range(ncol)]
    fl = 2.0 if long_ else max(0.3, min(1.0, 0.1 * period if total == 1 else period / (6.0 * total)))
    gap = max(fl, 0.6) if total > 1 else 0.0
    t, k = 0.0, 0
    for gi, n in enumerate(groups):
        for _ in range(n):
            out.append((t, fl, k % ncol if alt else 0))
            t += fl + gap
            k += 1
        t += 2.2 * gap                                # the longer eclipse between the parts of a composite group
    return max(period, t - 2.2 * gap + 0.5), out


def spell(ch: str, group: str, cols: str, period: float) -> tuple[str, str]:
    """("FL(2) W 6S", "GROUP FLASHING (2) WHITE EVERY 6 SECONDS")."""
    c = ch.upper().replace(" ", "")
    alt = c.startswith("AL")
    c = c.removeprefix("AL.").removeprefix("AL")
    m = re.match(r"([A-Z]+)\(([^)]+)\)", c)
    if m:
        c, group = m.group(1), group or m.group(2)
    c = c or ("FL" if alt else "F")
    per = f"{period:g}" if period else ""
    short = ("AL " if alt else "") + (c.title() if c not in ("ISO", "OC", "MO", "LFL") else
                                      {"ISO": "Iso", "OC": "Oc", "MO": "Mo", "LFL": "LFl"}[c]).upper()
    if group:
        short += f"({group})"
    quick = c in ("Q", "VQ", "UQ") and not group
    short += f" {cols}" + (f" {per}S" if per and c != "F" and not quick else "")
    word = CHAR_WORD.get(c, c)
    if c == "MO":
        word = f"MORSE {group or 'A'}"
    elif group and c in ("FL", "LFL", "OC", "Q", "VQ"):
        word = f"GROUP {word} ({group})"
    if alt and c == "FL":
        short, word = f"AL {cols}" + (f" {per}S" if per else ""), ""
    said = ("ALTERNATING " if alt else "") + (word + " " if word else "") + " ".join(COLOUR_WORD[k] for k in cols)
    if per and c != "F" and not (c in ("Q", "VQ", "UQ") and not group):
        full = f"{said} EVERY {per} SECONDS"
        said = full if len(full) <= 39 else f"{said} EVERY {per} S"
    return short.upper(), said[:39]


# ---- the table of lit aids ---------------------------------------------------------------------------
ENC = "https://encdirect.noaa.gov/arcgis/rest/services/encdirect"
ENC_LAYERS = {  # NOAA ENC Direct layer ids: (harbour band, coastal band)
    "light": (11, 10), "fog": (10, 9), "landmark": (26, 24), "beacon_lateral": (1, 1), "beacon_safe": (2, 2),
    "beacon_special": (3, 3), "buoy_danger": (5, 4), "buoy_lateral": (6, 5), "buoy_safe": (7, 6), "buoy_special": (8, 7)}
LITCHR = {1: "F", 2: "Fl", 3: "LFl", 4: "Q", 5: "VQ", 6: "UQ", 7: "Iso", 8: "Oc", 9: "IQ", 12: "Mo", 13: "F",
          17: "Al.Oc", 18: "Al.LFl", 19: "Al.Fl", 20: "Al.Fl", 25: "Q", 26: "VQ", 28: "Al", 29: "Al.Fl"}
S57_COLOUR = {"1": "W", "3": "R", "4": "G", "6": "Y", "9": "Y", "11": "Y", "5": "W"}


def enc(kind: str) -> list[dict]:
    """Features of one kind from NOAA's ENC Direct to GIS service (the electronic charts' own objects), both
    chart bands, cached in logs/. Returns attribute dicts with lat and lon added."""
    import json
    out = []
    for band, layer in zip(("enc_harbour", "enc_coastal"), ENC_LAYERS[kind]):
        cache = LOGS / f"lights_{band}_{layer}.json"
        try:
            feats = json.loads(cache.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            params = {"geometry": f"{AREA[1]:.3f},{AREA[0]:.3f},{AREA[3]:.3f},{AREA[2]:.3f}",
                      "geometryType": "esriGeometryEnvelope", "inSR": 4326, "outSR": 4326, "outFields": "*",
                      "spatialRel": "esriSpatialRelIntersects", "returnGeometry": "true", "f": "json", "where": "1=1"}
            with httpx.Client(headers=UA, timeout=90) as h:
                feats = h.get(f"{ENC}/{band}/MapServer/{layer}/query", params=params).raise_for_status().json()["features"]
            LOGS.mkdir(exist_ok=True)
            cache.write_text(json.dumps(feats), encoding="utf-8")
        for f in feats:
            if f.get("geometry"):
                out.append({**f["attributes"], "lat": f["geometry"]["y"], "lon": f["geometry"]["x"], "band": band})
    return out


def nearest(items: list[dict], lat: float, lon: float, nm: float):
    best, bd = None, nm
    for it in items:
        d = math.hypot((it["lat"] - lat) * 60, (it["lon"] - lon) * 43.4)
        if d < bd:
            best, bd = it, d
    return best


def aids() -> list[dict]:
    """Every lit aid in the chart area: the charts' light objects, grouped by position (a sectored light is
    several objects), named and shaped by the buoy, beacon or landmark they stand on."""
    structures = []
    for kind in ("landmark", "beacon_lateral", "beacon_safe", "beacon_special", "buoy_danger", "buoy_lateral",
                 "buoy_safe", "buoy_special"):
        for f in enc(kind):
            if (f.get("OBJNAM") or "").strip():
                structures.append({**f, "kind": kind})
    fogs = enc("fog")
    groups: dict[tuple, list[dict]] = {}
    for f in sorted(enc("light"), key=lambda f: f["band"] != "enc_harbour"):
        key = next((k for k in groups if math.hypot((k[0] - f["lat"]) * 60, (k[1] - f["lon"]) * 43.4) < 0.04), None)
        if key and groups[key][0]["band"] != f["band"]:
            continue                                  # the same light again on the smaller-scale chart
        groups.setdefault(key or (f["lat"], f["lon"]), []).append(f)
    out = []
    for (lat, lon), recs in groups.items():
        recs.sort(key=lambda r: -(r.get("VALNMR") or 0))
        r = recs[0]
        ch = LITCHR.get(r.get("LITCHR"), "Fl")
        src = recs if ch.startswith("Al") else [r]
        cols = "".join(dict.fromkeys(S57_COLOUR.get(c.strip(), "W") for rr in src
                                     for c in str(rr.get("COLOUR") or "1").split(","))) or "W"
        sectors = [{"col": S57_COLOUR.get(str(rr.get("COLOUR") or "1").split(",")[0], "W"), "a": rr["SECTR1"], "b": rr["SECTR2"]}
                   for rr in recs if rr.get("SECTR1") is not None and rr.get("SECTR2") is not None]
        st = nearest(structures, lat, lon, 0.03) or {}
        kind = st.get("kind", "")
        scol = str(st.get("COLOUR") or "").split(",")
        shape = 0
        if kind.startswith("buoy"):
            shape = (3 if kind == "buoy_safe" else 5 if kind == "buoy_special" else 6 if kind == "buoy_danger" else
                     2 if scol[0] == "4" else 1)
        elif kind.startswith("beacon") or (r.get("VALNMR") or 0) < 7:
            shape = 4
        fog = nearest(fogs, lat, lon, 0.2 if shape == 0 else 0.03) or {}
        cat = str(fog.get("CATFOG") or "").upper()
        group = str(r.get("SIGGRP") or "").strip("()")
        out.append(dict(
            name=text(st.get("OBJNAM") or r.get("OBJNAM") or "", 60), lat=lat, lon=lon, ch=ch,
            group="" if group == "1" else group, cols=cols, period=float(r.get("SIGPER") or 0),
            seq=str(r.get("SIGSEQ") or ""), height=round(float(r.get("HEIGHT") or 0) * 3.28084),
            range=float(r.get("VALNMR") or 0), shape=shape, year=0,
            fog="HORN" if cat in ("HORN", "DIAPHONE", "SIREN", "REED", "NAUTOPHONE") else cat if cat in ("BELL", "WHISTLE", "GONG") else "",
            fog_period=float(fog.get("SIGPER") or 0), sectors=sectors))
    # the named lighthouses: fill what the chart lacks, add any it does not have at all
    for key, lat, lon, ch, group, cols, period, height, rng, fog, fogp, year in FAMOUS:
        near = [a for a in out if math.hypot((a["lat"] - lat) * 60, (a["lon"] - lon) * 43.4) < 0.25 and a["shape"] in (0, 4)]
        a = max(near, key=lambda a: a["range"], default=None)
        if a is None:
            a = dict(name="", lat=lat, lon=lon, ch=ch, group=group, cols=cols, period=period, seq="", height=height,
                     range=rng, shape=0, year=year, fog=fog, fog_period=fogp, sectors=[])
            out.append(a)
            log.info("%s: not on the chart, taken from the built-in table", key)
        else:
            diff = [f"{k} chart={a[k]!r} table={v!r}" for k, v in (("ch", ch), ("period", period), ("cols", cols))
                    if a[k] not in ("", 0) and (a[k] != v if isinstance(v, (int, float)) else str(a[k]).upper() != str(v).upper())]
            if diff:
                log.info("%s differs: %s (chart kept)", key, "; ".join(diff))
        a["shape"], a["year"], a["famous"] = 0, year, True
        a["name"] = key + (" LIGHT" if "BREAKWATER" not in key else " LT")
        a["height"] = a["height"] or height
        a["range"] = a["range"] or rng
        a["fog"], a["fog_period"] = a["fog"] or fog, a["fog_period"] or fogp
        if not a["period"] and ch != "F":
            a["period"] = period
    for a in out:
        for k, y in YEARS.items():
            if a["name"].startswith(k):
                a["year"], a["shape"] = y, 0
        a["name"] = re.sub(r"\bLIGHTED\b", "LT", a["name"]) or ("LIGHT" if a["shape"] in (0, 4) else "BUOY")
    out.sort(key=lambda a: (not a.get("famous"), -a["range"], a["name"]))
    return out


def short_name(name: str, limit: int = 28) -> str:
    for long_, short in (("APPROACH", "APPR"), ("ENTRANCE", "ENTR"), ("CHANNEL", "CHAN"), ("HARBOR", "HBR"),
                         ("ISLAND", "I"), ("PASSAGE", "PASS"), ("LEDGE", "LDG"), ("RESEARCH", "RSCH")):
        if len(name) > limit:
            name = name.replace(long_, short)
    return name[:limit].strip()


def depth_grids() -> list:
    """Depth in metres (0 on land) on a GRID_W x GRID_H grid per chart, from ETOPO 2022."""
    import numpy as np

    cache = LOGS / "lights_bathy.csv"
    if not cache.exists():
        s, w, n, e = CHARTS[2].box(0.05)
        url = f"{ERDDAP}/ETOPO_2022_v1_15s.csv?z%5B({s:.3f}):1:({n:.3f})%5D%5B({w:.3f}):1:({e:.3f})%5D"
        with httpx.Client(headers=UA, timeout=300) as h:
            LOGS.mkdir(exist_ok=True)
            cache.write_text(h.get(url).raise_for_status().text, encoding="utf-8")
    a = np.loadtxt(cache, delimiter=",", skiprows=2)
    lats, lons = np.unique(a[:, 0]), np.unique(a[:, 1])
    z = np.zeros((len(lats), len(lons)))
    z[np.searchsorted(lats, a[:, 0]), np.searchsorted(lons, a[:, 1])] = a[:, 2]
    grids = []
    for ch in CHARTS:
        g = np.zeros((GRID_H, GRID_W), dtype=np.uint8)
        for j in range(GRID_H):
            for i in range(GRID_W):
                lat, lon = ch.ll(i * 4 + 2, j * 4 + 2)
                fy = (lat - lats[0]) / (lats[1] - lats[0])
                fx = (lon - lons[0]) / (lons[1] - lons[0])
                y0, x0 = int(min(max(fy, 0), len(lats) - 2)), int(min(max(fx, 0), len(lons) - 2))
                ty, tx = min(max(fy - y0, 0), 1), min(max(fx - x0, 0), 1)
                el = (z[y0, x0] * (1 - ty) * (1 - tx) + z[y0, x0 + 1] * (1 - ty) * tx
                      + z[y0 + 1, x0] * ty * (1 - tx) + z[y0 + 1, x0 + 1] * ty * tx)
                g[j, i] = int(min(255, max(0, -el)))
        grids.append(g)
    return grids


def make_map():
    aid = aids()
    flats = overpass(f'[out:json][timeout:240];(way["wetland"="tidalflat"]{bbox(AREA)};relation["wetland"="tidalflat"]{bbox(AREA)};'
                     f'way["natural"~"shoal|reef|mud"]{bbox(AREA)};relation["natural"~"shoal|reef|mud"]{bbox(AREA)};);out geom;',
                     "lights_flats")
    grids = depth_grids()
    o = ["// Generated by: uv run python -m sensecap.lights --make-map",
         "// Land and tidal flats: OpenStreetMap (ODbL). Depths: NOAA ETOPO 2022 (public domain).",
         "// Lit aids: NOAA electronic navigational charts through ENC Direct to GIS (public domain).",
         "#pragma once", "#include <cstdint>", "namespace lights {",
         "struct Chart { const char *name; float lat, lon, ppn; const uint16_t *land, *flat; const uint8_t *depth; };",
         "struct Flash { uint16_t at, lit; uint8_t col; };   // milliseconds into the period; colour 0 W 1 R 2 G 3 Y",
         "struct Sector { int16_t from, to; uint8_t col; };  // bearings of the light seen from the water, degrees",
         "struct Aid { int32_t lat, lon; const char *name, *chr, *said; uint16_t period, first, height, year, sec0;",
         "             uint8_t n, col, range, shape, fog, fog_s, nsec, rot; };",
         "struct Place { int32_t lat, lon; uint8_t views; const char *name; };"]
    for i, ch in enumerate(CHARTS):
        land = land_mask(ch)
        flat = poly_mask(ch, flats) & (1 - land) if flats else land * 0
        o.append(c_array(f"LAND{i}", rle(land)))
        o.append(c_array(f"FLAT{i}", rle(flat)))
        o.append(c_array(f"DEPTH{i}", grids[i].flatten(), "uint8_t", 40))
    o.append("static const Chart CHARTS[] = {")
    for i, ch in enumerate(CHARTS):
        o.append(f'  {{"{ch.name}", {ch.lat0}f, {ch.lon0}f, {float(ch.ppn)}f, LAND{i}, FLAT{i}, DEPTH{i}}},')
    o.append("};")
    flashes, sectors, rows = [], [], []
    ci = "WRGY"
    for a in aid:
        ncol = len(a["cols"])
        period, fl = pattern(a["ch"], a["group"], a["period"], ncol, a["seq"])
        short, said = spell(a["ch"], a["group"], a["cols"], period if a["ch"].upper() != "F" else 0)
        first = len(flashes)
        for at, lit, col in fl[:12]:
            flashes.append(f"{{{round(at * 1000)}, {round(lit * 1000)}, {ci.index(a['cols'][col % ncol])}}}")
        sec0 = len(sectors)
        for s in a["sectors"]:
            try:
                sectors.append(f"{{{round(float(s['a']))}, {round(float(s['b']))}, {ci.index(s['col'])}}}")
            except ValueError:
                pass
        fog = ["", "HORN", "BELL", "WHISTLE", "GONG"].index(a["fog"])
        rot = 1 if a["shape"] == 0 and a["range"] >= 12 and a["ch"].upper().startswith(("FL", "AL")) else 0
        rows.append(f'  {{{round(a["lat"] * 1e5)}, {round(a["lon"] * 1e5)}, "{short_name(a["name"])}", "{short}", "{said}", '
                    f'{round(min(period, 65) * 1000)}, {first}, {a["height"]}, {a["year"]}, {sec0}, {min(12, len(fl))}, '
                    f'{ci.index(a["cols"][0])}, {round(min(25, a["range"]) * 10)}, {a["shape"]}, {fog}, '
                    f'{round(min(255, a["fog_period"]))}, {len(sectors) - sec0}, {rot}}},')
    o.append(f"static const Flash FLASHES[] = {{\n  " + ", ".join(flashes) + "\n};")
    o.append(f"static const Sector SECTORS[] = {{\n  " + (", ".join(sectors) or "{0, 0, 0}") + "\n};")
    o.append("// shape: 0 lighthouse, 1 red buoy, 2 green buoy, 3 red-and-white buoy, 4 beacon, 5 yellow buoy, 6 danger buoy")
    o.append("// fog: 1 horn, 2 bell, 3 whistle, 4 gong; range in tenths of a nautical mile")
    o.append("static const Aid AIDS[] = {\n" + "\n".join(rows) + "\n};")
    o.append("static const Place PLACES[] = {")
    for name, la, lo, views in PLACES:
        o.append(f'  {{{round(la * 1e5)}, {round(lo * 1e5)}, {views}, "{name}"}},')
    o.append("};\n}  // namespace lights")
    (FIRMWARE / "lights_map.h").write_text("\n".join(o) + "\n", encoding="utf-8")
    print(f"lights_map.h: {len(aid)} lit aids, {len(flashes)} flashes, {len(sectors)} sectors")
    for a in aid[:14]:
        print(" ", a["name"], spell(a["ch"], a["group"], a["cols"], a["period"])[0], a["height"], "ft", a["range"], "nm",
              a["fog"], a["fog_period"], a["year"], len(a["sectors"]), "sectors")


# ---- live data ---------------------------------------------------------------------------------------
class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.vis = None            # (metres, source)
        self.level = None          # feet above MLLW, observed
        self.trend = "S"
        self.next = None           # ("H" or "L", unix)
        self.at = 0.0

    async def _json(self, url, **params):
        try:
            r = await self.http.get(url, params=params or None, headers=UA, timeout=25)
            r.raise_for_status()
            return r.json()
        except Exception as exc:
            log.info("%s failed (%s)", url.split("/")[2], type(exc).__name__)
            return None

    async def poll(self):
        if time.time() - self.at < 360:
            return
        self.at = time.time()
        vis = None
        j = await self._json("https://api.weather.gov/stations/KPWM/observations/latest")
        v = ((j or {}).get("properties") or {}).get("visibility") or {}
        if v.get("value") is not None:
            vis = (float(v["value"]), "OBS")
        if vis is None:
            j = await self._json("https://api.open-meteo.com/v1/forecast", latitude=43.65, longitude=-70.22,
                                 current="visibility")
            v = ((j or {}).get("current") or {}).get("visibility")
            if v is not None:
                vis = (float(v), "MODEL")
        self.vis = vis or self.vis
        base = {"application": "sensecap", "format": "json", "time_zone": "gmt", "units": "english",
                "station": STATION, "datum": "MLLW"}
        j = await self._json(COOPS, product="water_level", range=1, **base)
        rows = [(r["t"], float(r["v"])) for r in (j or {}).get("data", []) if r.get("v")]
        if rows:
            self.level = rows[-1][1]
            d = rows[-1][1] - rows[0][1]
            self.trend = "R" if d > 0.03 else "F" if d < -0.03 else "S"
        day = dt.datetime.now(dt.timezone.utc)
        j = await self._json(COOPS, product="predictions", interval="hilo", begin_date=day.strftime("%Y%m%d"),
                             range=48, **base)
        now = time.time()
        for r in (j or {}).get("predictions", []):
            t = dt.datetime.strptime(r["t"], "%Y-%m-%d %H:%M").replace(tzinfo=dt.timezone.utc).timestamp()
            if t > now:
                self.next = (r["type"], int(t))
                if self.level is None:              # no observation: say only which way it is going
                    self.trend = "R" if r["type"] == "H" else "F"
                break

    def lines(self, fleet: Fleet) -> list[str]:
        now = time.time()
        off = int(dt.datetime.now().astimezone().utcoffset().total_seconds())
        out = [f"clock\t{int(now)}\t{off}"]
        if self.vis:
            out.append(f"wx\t{self.vis[0]:.0f}\t{self.vis[1]}")
        if self.level is not None or self.next:
            out.append("tide\t" + "\t".join([f"{self.level:.1f}" if self.level is not None else "", self.trend,
                                             self.next[0] if self.next else "", str(self.next[1]) if self.next else "0"]))
        out.append("b\ts")
        ships = [s for s in fleet.ships.values() if in_box(s, AIS_BOX) and now - s.get("t", 0) < 900]
        ships.sort(key=lambda s: -(s.get("length") or 0))
        for s in ships[:24]:
            out.append("sh\t" + "\t".join([str(round(s["lat"] * 1e5)), str(round(s["lon"] * 1e5)),
                                           f"{s['cog'] if s.get('cog') is not None else 0:.0f}", f"{s['sog']:.1f}",
                                           str(int(s.get("length") or 0))]))
        out.append("e\ts")
        return out


async def run(args):
    screen = None if args.print else Screen(args.host, "set_lights", "sensecap-lights")
    if screen:
        await screen.start()
    fleet = Fleet(CACHE)
    ais = asyncio.create_task(ais_loop(fleet, lambda: [AIS_BOX]))
    started = saved = time.time()
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        try:
            while True:
                await feed.poll()
                if args.once and ais_key() and time.time() - started < args.wait and not ais.done():
                    await asyncio.sleep(1)
                    continue
                fleet.prune(3600)
                msg = "\n".join(feed.lines(fleet))
                if screen:
                    await screen.send(msg)
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print(msg)
                if time.time() - saved > 600 or args.once:
                    fleet.save()
                    saved = time.time()
                if args.once:
                    return
                await asyncio.sleep(20)
        finally:
            ais.cancel()
            fleet.save()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-lights.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: listen for --wait seconds, print once, exit")
    ap.add_argument("--wait", type=float, default=30)
    ap.add_argument("--make-map", action="store_true", help="write firmware/lights_map.h")
    args = ap.parse_args()
    if args.once:
        args.print = True
    setup_logging("lights", console=not args.print or args.make_map)
    if args.make_map:
        make_map()
        return
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
