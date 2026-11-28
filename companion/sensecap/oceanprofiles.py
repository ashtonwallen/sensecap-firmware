"""North Atlantic Argo temperature profiles from the Ifremer GDAC's public ERDDAP."""
import asyncio
import csv
import io
import math
from datetime import UTC, datetime, timedelta
from urllib.parse import quote

from .observations import main

URL = "https://erddap.ifremer.fr/erddap/tabledap/ArgoFloats.csv"


async def query(http, expressions):
    url = URL + "?" + quote("&".join(expressions), safe="&=,():-")
    r = await http.get(url)
    r.raise_for_status()
    records = csv.DictReader(io.StringIO(r.text))
    next(records, None)  # ERDDAP's second heading gives measurement units
    return list(records)


def measurement(row, name):
    for field in (name + "_adjusted", name):
        if row[field + "_qc"].strip() in ("1", "2"):
            value = float(row[field])
            if math.isfinite(value):
                return value
    return None


def depth_m(pressure, latitude):
    # UNESCO 1983 pressure-to-depth equation (Fofonoff & Millard), pressure in dbar.
    sin2 = math.sin(math.radians(latitude)) ** 2
    gravity = 9.780318 * (1 + (.0052788 + .0000236 * sin2) * sin2) + .000001092 * pressure
    numerator = (((-1.82e-15 * pressure + 2.279e-10) * pressure - 2.2512e-5) * pressure + 9.72659) * pressure
    return round(numerator / gravity)


def curve(rows):
    by_depth = {}
    for row in rows:
        p, t = measurement(row, "pres"), measurement(row, "temp")
        if p is None or t is None or not 0 <= p <= 12000 or not -3.5 <= t <= 40:
            continue
        by_depth[depth_m(p, float(row["latitude"]))] = round(t * 100)
    points = sorted(by_depth.items())
    if len(points) < 3 or points[-1][0] < 100:
        return ""
    # Allocate more of the limited screen resolution to the upper-ocean thermocline.
    bins = {}
    for z, temp in points:
        bins.setdefault(round(80 * math.sqrt(z / points[-1][0])), (z, temp))
    bins[80] = points[-1]
    return ",".join(f"{z}:{t}" for z, t in bins.values())


async def profiles(http, candidate):
    wmo, c = candidate["platform_number"], int(candidate["cycle_number"])
    if not wmo.isdecimal() or c < 1:
        return None
    variables = "cycle_number,time,latitude,pres,pres_qc,temp,temp_qc,pres_adjusted,pres_adjusted_qc,temp_adjusted,temp_adjusted_qc"
    rows = await query(http, [variables, f'platform_number="{wmo}"', f"cycle_number>={c-1}",
                              f"cycle_number<={c}", 'direction="A"'])
    lat, lon = float(candidate["latitude"]), float(candidate["longitude"])
    position = f"{abs(lat):.0f}{'N' if lat >= 0 else 'S'} {abs(lon):.0f}{'E' if lon >= 0 else 'W'}"
    output = [f"float\t{wmo}\t{position}"]
    for key, number in (("current", c), ("previous", c-1)):
        dive = [row for row in rows if int(row["cycle_number"]) == number]
        path = curve(dive)
        if not path:
            return None
        output.append(f"{key}\t{dive[0]['time'][:10]}\t{number}\t{path}")
    return "\n".join(output)


async def fetch(http):
    since = (datetime.now(UTC).date() - timedelta(days=12)).isoformat()
    candidates = await query(http, ["platform_number,cycle_number,time,latitude,longitude",
                                   "latitude>=32", "latitude<=48", "longitude>=-68", "longitude<=-45",
                                   f"time>={since}T00:00:00Z", 'direction="A"', "distinct()"])
    by_float = {}
    for row in sorted(candidates, key=lambda r: r["time"], reverse=True):
        by_float.setdefault(row["platform_number"], row)
    shortlist = list(by_float.values())[:8]
    dives = []
    for start in range(0, len(shortlist), 3):
        results = await asyncio.gather(*(profiles(http, row) for row in shortlist[start:start+3]),
                                       return_exceptions=True)
        dives.extend(d for d in results if isinstance(d, str) and d)
        if len(dives) >= 3:
            break
    if not dives:
        raise ValueError("No paired quality-controlled Argo profiles available")
    return ["\n".join(dives[:3])]


if __name__ == "__main__":
    main("oceanprofiles", fetch, 6 * 3600)
