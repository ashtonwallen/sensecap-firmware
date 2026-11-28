"""Sharks and Whales companion: recent whales, sharks, seals, turtles and sunfish of the Northwest Atlantic
for the sensecap-sealife firmware, with right whale slow zones, listening stations and sea temperature.

Sources (all keyless and open; fetched slowly and cached in logs/):
  iNaturalist API v2   research-grade sightings with an open licence (CC0, CC BY, CC BY-NC); each carries
                       its observer, shown on the animal's card. Obscured locations are skipped.
  OBIS API v3          Happywhale photo-ID records (named humpbacks and others, CC0); these arrive weeks
                       late but give named individuals with a track of earlier sightings.
  NOAA Fisheries       right whale Slow Zones / DMAs, active Seasonal Management Areas and acoustic
                       listening points (ArcGIS layers behind NOAA's slow zone map; public domain).
  NOAA ERDDAP          sea surface temperature (JPL MUR SST) and, for --make-map, ETOPO bathymetry.

Not used: OCEARCH's tracker (its data policy allows viewing only), WhaleMap (needs contributor permission)
and Sharktivity (no public data terms). So there are no satellite-tagged sharks here; shark positions are
dated sightings.

    uv run python -m sensecap.sealife                    (send to sensecap-sealife.local)
    uv run python -m sensecap.sealife --print --once     (print one update and exit)
    uv run python -m sensecap.sealife --make-map > ../firmware/sealife_map.h

Messages to the set_sealife action are tab-separated lines, sent in parts of about 3 KB:
    part  k  n                                    first line of every message
    meta  date_text  season_note  sst_at_portland_c
    an    kind  name  species  lat  lon  age_h  day_text  place  credit  count  track(lat,lon;...)
    zone  D|S  name  until_text  lat,lon;lat,lon;...
    ear   name  lat  lon  heard(0/1)  age_h
    sst   lat0  lon0  step  nx  ny  row;row;...     one character per cell: chr(48 + (C + 2) * 2), '~' = land
kind: R right whale, W humpback, F fin/minke/other baleen, C sperm whale, O orca, D dolphin or porpoise,
K white shark, B basking shark, S other shark, M ocean sunfish, T sea turtle, P seal.
"""
import argparse
import asyncio
import json
import logging
import math
import re
import time
from datetime import datetime, timedelta, timezone

import httpx

from . import LOGS
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.sealife")
UA = {"User-Agent": "sensecap-companion/0.1"}
HOME = (43.66, -70.25)                       # Portland, Maine (city centre)
BOX = (24.0, -87.0, 50.0, -49.0)             # south, west, north, east: the widest chart
MAX_ANIMALS = 60
PART = 3000
CACHE = LOGS / "sealife_cache.json"

INAT = "https://api.inaturalist.org/v2/observations"
INAT_TAXA = "152871,551307,49601,372234,41687"   # Cetacea, sharks, Mola mola, sea turtles, true seals
INAT_FIELDS = ("(id:!t,observed_on:!t,time_observed_at:!t,location:!t,obscured:!t,place_guess:!t,"
               "license_code:!t,user:(login:!t),taxon:(name:!t,preferred_common_name:!t,ancestor_ids:!t))")
OBIS = "https://api.obis.org/v3/occurrence"
NOAA = "https://services2.arcgis.com/C8EMgrsFcRFL6LrL/arcgis/rest/services"
ERDDAP = "https://coastwatch.pfeg.noaa.gov/erddap/griddap"

BASE = {"R": 100, "K": 95, "O": 90, "B": 85, "C": 80, "M": 70, "T": 68, "W": 60, "F": 58, "S": 45, "D": 35, "P": 18}
CAP = {"P": 6, "D": 10, "S": 12, "W": 22}
SEASON = {  # one plain line of context per month
    1: "RIGHT WHALES GATHER IN CAPE COD BAY - SHARKS ARE SOUTH",
    2: "RIGHT WHALES FEED IN CAPE COD BAY - SHARKS ARE SOUTH",
    3: "PEAK RIGHT WHALE SEASON IN CAPE COD BAY",
    4: "RIGHT WHALES LEAVE CAPE COD BAY - HUMPBACKS RETURN",
    5: "HUMPBACKS BACK ON STELLWAGEN - WHALE WATCHES START",
    6: "WHALE WATCH SEASON - WHITE SHARKS ARRIVE OFF CAPE COD",
    7: "WHALE WATCH SEASON - BASKING SHARKS AND SUNFISH OFFSHORE",
    8: "PEAK WHITE SHARK SEASON OFF CAPE COD AND MAINE",
    9: "PEAK WHITE SHARK SEASON - HUMPBACKS FEEDING HARD",
    10: "LAST WHALE WATCHES - WHITE SHARKS START SOUTH",
    11: "SHARKS HEAD SOUTH - RIGHT WHALES SOUTH OF NANTUCKET",
    12: "SHARKS OFF THE CAROLINAS - RIGHT WHALES RETURN TO CAPE COD BAY",
}


def miles(a, b) -> float:
    la1, lo1, la2, lo2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    h = math.sin((la2 - la1) / 2) ** 2 + math.cos(la1) * math.cos(la2) * math.sin((lo2 - lo1) / 2) ** 2
    return 3958.8 * 2 * math.asin(math.sqrt(h))


def in_box(lat, lon) -> bool:
    return BOX[0] <= lat <= BOX[2] and BOX[1] <= lon <= BOX[3]


def kind_of(sci: str, ancestors=()) -> str | None:
    s = sci.lower()
    if s.startswith("eubalaena"):
        return "R"
    if s.startswith("megaptera"):
        return "W"
    if s.startswith(("balaenoptera", "balaena")):
        return "F"
    if s.startswith(("physeter", "kogia")):
        return "C"
    if s.startswith("orcinus"):
        return "O"
    if s.startswith("carcharodon"):
        return "K"
    if s.startswith("cetorhinus"):
        return "B"
    if s.startswith("mola"):
        return "M"
    if s.startswith(("squalus", "mustelus", "scyliorhin", "centroscyllium")):
        return None                                      # small dogfish and catsharks, mostly beach finds
    if 152871 in ancestors:
        return "D"
    if 551307 in ancestors:
        return "S"
    if 372234 in ancestors:
        return "T"
    if 41687 in ancestors:
        return "P"
    return None


def day_text(t: datetime) -> str:
    return t.strftime("%b ").upper() + str(t.day)


def place_text(s: str) -> str:
    parts = [p.strip() for p in str(s or "").split(",") if p.strip()]
    parts = [p for p in parts if p.upper() not in ("US", "USA", "UNITED STATES", "CA", "CANADA")]
    if len(parts) > 2:
        parts = parts[-2:]                               # town and state are enough
    return clean(", ".join(parts), 30)


class Data:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.sightings: list[dict] = []
        self.named: list[dict] = []
        self.zones: list[str] = []
        self.ears: list[dict] = []
        self.sst: dict | None = None
        self.at = {"inat": 0.0, "obis": 0.0, "noaa": 0.0, "sst": 0.0}
        try:
            c = json.loads(CACHE.read_text(encoding="utf-8"))
            self.sightings, self.named, self.zones = c["sightings"], c["named"], c["zones"]
            self.ears, self.sst, self.at = c["ears"], c["sst"], c["at"]
        except (OSError, ValueError, KeyError):
            pass

    def save(self):
        LOGS.mkdir(exist_ok=True)
        CACHE.write_text(json.dumps({"sightings": self.sightings, "named": self.named, "zones": self.zones,
                                     "ears": self.ears, "sst": self.sst, "at": self.at}), encoding="utf-8")

    async def refresh(self):
        now = time.time()
        jobs = [("inat", 3 * 3600, self.inat), ("obis", 12 * 3600, self.obis), ("noaa", 2 * 3600, self.noaa),
                ("sst", 12 * 3600, self.sea_temp)]
        for name, every, fn in jobs:
            if now - self.at.get(name, 0) < every:
                continue
            try:
                await fn()
                self.at[name] = now
                self.save()
            except Exception as exc:
                log.warning("%s failed: %s", name, exc)
                self.at[name] = now - every + 900          # try again in 15 minutes

    async def inat(self):
        since = (datetime.now(timezone.utc) - timedelta(days=45)).strftime("%Y-%m-%d")
        out = []
        for page in range(1, 5):
            r = await self.http.get(INAT, headers=UA, timeout=60, params={
                "taxon_id": INAT_TAXA, "swlat": BOX[0], "swlng": BOX[1], "nelat": BOX[2], "nelng": BOX[3],
                "d1": since, "quality_grade": "research", "license": "cc0,cc-by,cc-by-nc", "per_page": 200,
                "page": page, "order_by": "observed_on", "fields": INAT_FIELDS})
            r.raise_for_status()
            rows = r.json().get("results", [])
            for o in rows:
                tx = o.get("taxon") or {}
                if o.get("obscured") or not o.get("location") or not tx.get("name"):
                    continue
                k = kind_of(tx["name"], tx.get("ancestor_ids") or ())
                if not k:
                    continue
                lat, lon = (float(v) for v in o["location"].split(","))
                when = o.get("time_observed_at") or (o.get("observed_on") or "") + "T12:00:00+00:00"
                try:
                    t = datetime.fromisoformat(when).astimezone(timezone.utc)
                except ValueError:
                    continue
                out.append({"k": k, "name": "", "sp": clean(tx.get("preferred_common_name") or tx["name"], 26),
                            "lat": lat, "lon": lon, "t": t.timestamp(), "place": place_text(o.get("place_guess")),
                            "credit": clean("INAT " + ((o.get("user") or {}).get("login") or ""), 24), "n": 1,
                            "track": []})
            if len(rows) < 200:
                break
            await asyncio.sleep(1.5)
        self.sightings = out
        log.info("iNaturalist: %d open sightings", len(out))

    async def obis(self):
        since = (datetime.now(timezone.utc) - timedelta(days=150)).strftime("%Y-%m-%d")
        poly = f"POLYGON(({BOX[1]} {BOX[0]},{BOX[3]} {BOX[0]},{BOX[3]} {BOX[2]},{BOX[1]} {BOX[2]},{BOX[1]} {BOX[0]}))"
        r = await self.http.get(OBIS, headers=UA, timeout=90, params={
            "taxonid": 2688, "geometry": poly, "startdate": since, "size": 1000,
            "fields": "scientificName,vernacularName,eventDate,decimalLatitude,decimalLongitude,organismID,"
                      "occurrenceRemarks,datasetName,license"})
        r.raise_for_status()
        who: dict[str, list] = {}
        for o in r.json().get("results", []):
            lic = str(o.get("license") or "").lower()
            if not ("publicdomain" in lic or "/by/" in lic or "/by-nc/" in lic) or not o.get("organismID"):
                continue
            k = kind_of(o.get("scientificName") or "", (152871,))
            m = re.search(r'"organism_name":"([^"]*)"', o.get("occurrenceRemarks") or "")
            name = re.sub(r"\s*\(.*?\)\s*", " ", m.group(1)).strip() if m else ""
            try:
                t = datetime.fromisoformat(str(o["eventDate"])[:19]).replace(tzinfo=timezone.utc).timestamp()
                lat, lon = float(o["decimalLatitude"]), float(o["decimalLongitude"])
            except (KeyError, ValueError, TypeError):
                continue
            if not k or not name or name.lower().startswith("unknown"):
                continue
            src = "HAPPYWHALE" if "happywhale" in str(o.get("datasetName")).lower() else "OBIS"
            who.setdefault(o["organismID"], []).append(
                (t, lat, lon, k, clean(name, 22), clean(o.get("vernacularName") or o["scientificName"], 26), src))
        out = []
        for seen in who.values():
            seen.sort()
            t, lat, lon, k, name, sp, src = seen[-1]
            track = []
            for p in seen[:-1]:
                if not track or miles(track[-1], (p[1], p[2])) > 2:
                    track.append((p[1], p[2]))
            out.append({"k": k, "name": name, "sp": sp, "lat": lat, "lon": lon, "t": t, "place": "",
                        "credit": src, "n": len(seen), "track": track[-8:]})
        self.named = out
        log.info("OBIS: %d named individuals", len(out))

    async def noaa(self):
        async def layer(path, **extra):
            r = await self.http.get(f"{NOAA}/{path}/query", headers=UA, timeout=90, params={
                "where": "1=1", "outFields": "*", "outSR": 4326, "f": "geojson"} | extra)
            r.raise_for_status()
            return r.json().get("features", [])

        zones = []
        for f in await layer("NEFSC_Dynamic_Management_Areas/FeatureServer/0"):
            p = f["properties"]
            m = re.match(r"(\d+)-([A-Z]{3})", p.get("EXPDATE") or "")
            until = f"{m.group(2)} {int(m.group(1))}" if m else ""
            zones.append(("D", clean(p.get("NAME"), 28).upper(), until, f["geometry"]))
        for f in await layer("NEFSC_Seasonal_Management_Areas/FeatureServer/0", maxAllowableOffset=0.05,
                             geometryPrecision=3):
            p = f["properties"]
            zones.append(("S", clean(p.get("zone_name") or p.get("NAME"), 28).upper(), "", f["geometry"]))
        lines = []
        for kind, name, until, geom in zones:
            rings = geom["coordinates"] if geom["type"] == "Polygon" else [r for poly in geom["coordinates"] for r in poly]
            ring = max(rings, key=len)
            step = max(1, math.ceil(len(ring) / 14))
            pts = ring[::step][:15]
            lines.append("\t".join(["zone", kind, name, until, ";".join(f"{y:.2f},{x:.2f}" for x, y in pts)]))
        self.zones = lines
        ears = []
        for f in await layer("NEFSC_RightWhaleListeningPoints/FeatureServer/0", returnGeometry="false"):
            p = f["properties"]
            m = re.search(r"/([a-z0-9]+)_([a-z0-9]+)_html", p.get("SUMURL") or "")
            try:
                t = datetime.strptime(p["DATETIMESTRING"], "%Y%m%d%H%M%S").replace(tzinfo=timezone.utc).timestamp()
            except (KeyError, ValueError, TypeError):
                t = 0
            heard = "detect" in str(p.get("STATUS")).lower() and "not" not in str(p.get("STATUS")).lower()
            ears.append({"name": (m.group(2) if m else "station").upper(), "lat": p["LAT"], "lon": p["LON"],
                         "heard": heard, "t": t})
        self.ears = [e for e in ears if in_box(e["lat"], e["lon"])]
        log.info("NOAA: %d zones, %d listening points", len(lines), len(self.ears))

    async def sea_temp(self):
        url = (f"{ERDDAP}/jplMURSST41.csv?analysed_sst%5B(last)%5D%5B({BOX[0]}):50:({BOX[2]})%5D"
               f"%5B({BOX[1]}):50:({BOX[3]})%5D")
        r = await self.http.get(url, headers=UA, timeout=180)
        r.raise_for_status()
        cells: dict[tuple[float, float], float | None] = {}
        for ln in r.text.splitlines()[2:]:
            _, la, lo, v = ln.split(",")
            cells[(float(la), float(lo))] = None if v in ("NaN", "") else float(v)
        lats, lons = sorted({k[0] for k in cells}), sorted({k[1] for k in cells})
        rows = []
        for la in lats:
            rows.append("".join("~" if cells.get((la, lo)) is None else
                                chr(48 + max(0, min(70, round((cells[(la, lo)] + 2) * 2)))) for lo in lons))
        near = min((k for k, v in cells.items() if v is not None), key=lambda k: miles(k, (43.5, -70.0)))
        self.sst = {"lat0": lats[0], "lon0": lons[0], "step": round(lats[1] - lats[0], 3), "nx": len(lons),
                    "ny": len(lats), "rows": rows, "home": cells[near]}
        log.info("sea temperature: %dx%d, %.1f C off Portland", len(lons), len(lats), cells[near])

    def animals(self) -> list[dict]:
        now = time.time()
        pool = [a for a in self.sightings + self.named if in_box(a["lat"], a["lon"])]
        merged: list[dict] = []
        for a in sorted(pool, key=lambda a: -a["t"]):           # same species, same spot, same day: one animal
            for b in merged:
                if (not a["name"] and not b["name"] and b["sp"] == a["sp"] and abs(b["t"] - a["t"]) < 86400
                        and miles((a["lat"], a["lon"]), (b["lat"], b["lon"])) < 4):
                    b["n"] += 1
                    break
            else:
                merged.append(dict(a))
        for a in merged:
            d = miles(HOME, (a["lat"], a["lon"]))
            days = (now - a["t"]) / 86400
            a["score"] = (BASE[a["k"]] + (12 if a["name"] else 0) - days * (0.35 if a["name"] else 1.2)
                          + max(0, (200 - d) / 5))
        merged.sort(key=lambda a: -a["score"])
        out, used = [], {}
        for a in merged:
            if used.get(a["k"], 0) >= CAP.get(a["k"], 99):
                continue
            used[a["k"]] = used.get(a["k"], 0) + 1
            out.append(a)
            if len(out) >= MAX_ANIMALS:
                break
        return out

    def messages(self) -> list[str]:
        now = time.time()
        today = datetime.now()
        home = self.sst["home"] if self.sst else None
        lines = ["\t".join(["meta", day_text(today), SEASON[today.month], "" if home is None else f"{home:.0f}"])]
        for a in self.animals():
            t = datetime.fromtimestamp(a["t"])
            lines.append("\t".join([
                "an", a["k"], a["name"].upper(), a["sp"].upper(), f"{a['lat']:.3f}", f"{a['lon']:.3f}",
                f"{max(0, (now - a['t']) / 3600):.0f}", day_text(t), a["place"].upper(), a["credit"].upper(),
                str(a["n"]), ";".join(f"{la:.2f},{lo:.2f}" for la, lo in a["track"])]))
        lines += self.zones
        for e in self.ears:
            lines.append("\t".join(["ear", e["name"], f"{e['lat']:.2f}", f"{e['lon']:.2f}", "1" if e["heard"] else "0",
                                    f"{max(0, (now - e['t']) / 3600):.0f}"]))
        if self.sst:
            s, rows = self.sst, self.sst["rows"]
            for i in range(0, len(rows), 20):          # a few rows per line keeps every line inside one part
                lines.append("\t".join(["sst", f"{s['lat0'] + i * s['step']:.3f}", f"{s['lon0']:.3f}", str(s["step"]),
                                        str(s["nx"]), str(len(rows[i:i + 20])), ";".join(rows[i:i + 20])]))
        parts, cur = [], ""
        for ln in lines:
            if cur and len(cur) + len(ln) > PART:
                parts.append(cur)
                cur = ""
            cur += ln + "\n"
        parts.append(cur)
        return [f"part\t{i + 1}\t{len(parts)}\n{p}" for i, p in enumerate(parts)]


# ---- chart for the firmware ---------------------------------------------------------------------------
# name, centre lat, centre lon, pixels per degree of latitude; the chart is 480 x 408 pixels
VIEWS = [("CASCO BAY", 43.50, -69.95, 314.0), ("GULF OF MAINE", 42.80, -68.00, 72.9), ("EAST COAST", 37.00, -68.00, 15.7)]
MAP_W, MAP_H = 480, 408
DEPTHS = [20, 50, 100, 200, 1000, 2500, 4000]        # class 1..8 by depth in metres; class 0 is land


def make_map():
    """Prints firmware/sealife_map.h: run-length depth classes for each view, from NOAA ETOPO bathymetry."""
    import numpy as np
    out = ["// Generated by: uv run python -m sensecap.sealife --make-map > ../firmware/sealife_map.h",
           "// Bathymetry: NOAA NCEI ETOPO 2022 15 arc-second and ETOPO1 (public domain), via NOAA ERDDAP.",
           "// Each view is 480x408 depth classes (0 land, 1..8 deepening water) as (class, run) byte pairs.",
           "#pragma once", "#include <cstdint>", "namespace sealife {"]
    with httpx.Client(headers=UA, timeout=600) as h:
        for vi, (name, lat0, lon0, k) in enumerate(VIEWS):
            kx = k * math.cos(math.radians(lat0))
            n, s = lat0 + MAP_H / 2 / k + 0.05, lat0 - MAP_H / 2 / k - 0.05
            w, e = lon0 - MAP_W / 2 / kx - 0.05, lon0 + MAP_W / 2 / kx + 0.05
            ds, var, stride = (("ETOPO_2022_v1_15s", "z", 1 if k > 200 else 4) if k > 30 else ("etopo180", "altitude", 4))
            cache = LOGS / f"sealife_bathy_{vi}.csv"
            if not cache.exists():
                url = f"{ERDDAP}/{ds}.csv?{var}%5B({s:.3f}):{stride}:({n:.3f})%5D%5B({w:.3f}):{stride}:({e:.3f})%5D"
                LOGS.mkdir(exist_ok=True)
                cache.write_text(h.get(url).raise_for_status().text, encoding="utf-8")
            a = np.loadtxt(cache, delimiter=",", skiprows=2)
            lats, lons = np.unique(a[:, 0]), np.unique(a[:, 1])
            z = np.full((len(lats), len(lons)), np.nan)
            z[np.searchsorted(lats, a[:, 0]), np.searchsorted(lons, a[:, 1])] = a[:, 2]
            py, pxx = np.mgrid[0:MAP_H, 0:MAP_W]
            fy = (lat0 + (MAP_H / 2 - py - 0.5) / k - lats[0]) / (lats[1] - lats[0])
            fx = (lon0 + (pxx + 0.5 - MAP_W / 2) / kx - lons[0]) / (lons[1] - lons[0])
            y0 = np.clip(np.floor(fy).astype(int), 0, len(lats) - 2)
            x0 = np.clip(np.floor(fx).astype(int), 0, len(lons) - 2)
            ty, tx = np.clip(fy - y0, 0, 1), np.clip(fx - x0, 0, 1)
            el = (z[y0, x0] * (1 - ty) * (1 - tx) + z[y0, x0 + 1] * (1 - ty) * tx
                  + z[y0 + 1, x0] * ty * (1 - tx) + z[y0 + 1, x0 + 1] * ty * tx)
            cls = np.where(el >= 0, 0, 1 + np.searchsorted(np.array(DEPTHS), -el, side="right")).astype(int)
            runs = []
            for row in cls:
                i = 0
                while i < MAP_W:
                    j = i
                    while j < MAP_W and row[j] == row[i] and j - i < 255:
                        j += 1
                    runs += [int(row[i]), j - i]
                    i = j
            out.append(f"// {name}: centre {lat0}, {lon0}; {k} px per degree of latitude")
            out.append(f"static const uint8_t MAP{vi}[{len(runs)}] = {{")
            for i in range(0, len(runs), 40):
                out.append("  " + ",".join(map(str, runs[i:i + 40])) + ",")
            out.append("};")
    out.append("}  // namespace sealife")
    print("\n".join(out))


# ---- main loop ----------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_sealife", "sensecap-sealife")
    if screen:
        await screen.start()
    last_send = 0.0
    async with httpx.AsyncClient(follow_redirects=True) as http:
        data = Data(http)
        while True:
            await data.refresh()
            if args.print:
                print("\n====\n".join(m.rstrip("\n") for m in data.messages()))
                if args.once:
                    return
                await asyncio.sleep(600)
                continue
            if time.time() - last_send >= 600 or (screen.connected.is_set() and last_send == 0):
                ok = True
                for m in data.messages():
                    ok = ok and await screen.send(m)
                    await asyncio.sleep(0.4)
                if ok:
                    last_send = time.time()
                    log.info("sent %d animals", len(data.animals()))
            await asyncio.sleep(20)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-sealife.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="print firmware/sealife_map.h (depth charts)")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("sealife", console=True)
    asyncio.run(run(args))


if __name__ == "__main__":
    main()
