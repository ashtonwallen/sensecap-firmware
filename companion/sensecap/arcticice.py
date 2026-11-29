"""Arctic sea ice from the NSIDC Sea Ice Index (G02135 v4) for the Arctic Ice firmware.

Sends four things through set_arcticice:
  * the last thirty daily concentration maps (25 km grid, cropped and resampled to 240x240) with the
    1981-2010 median ice edge for each date, the NSIDC region mask, and the latitude circles;
  * the season: daily extent for this year, last year and the record-low year, and the 1981-2010
    10th / 50th / 90th percentiles;
  * every year's extent on today's date, and each year's minimum and maximum;
  * regional extents (5-day trailing averages) for the regions you can tap on the map.

Credit: Sea Ice Index, National Snow and Ice Data Center (Fetterer et al., G02135 v4). Region mask from
Meier et al. 2007 (Annals of Glaciology), distributed with the Sea Ice Index.
"""
import asyncio
import calendar
import csv
import io
import logging
import math
import os
import re
import struct
import time
import zipfile
from datetime import UTC, date, datetime, timedelta

import httpx
import numpy as np
from PIL import Image

from . import LOGS
from .observations import main

ROOT = "https://noaadata.apps.nsidc.org/NOAA/G02135"
BASE = ROOT + "/north/daily"
EXTENTS = BASE + "/data/N_seaice_extent_daily_v4.0.csv"
CLIMATE = BASE + "/data/N_seaice_extent_climatology_1981-2010_v4.0.csv"
MASK = ROOT + "/seaice_analysis/Arctic_region_mask_Meier_AnnGlaciol2007.msk"
REGIONAL = ROOT + "/seaice_analysis/N_Sea_Ice_Index_Regional_Daily_Data_G02135_v4.0.xlsx"
CACHE = LOGS / "arcticice"
log = logging.getLogger(__name__)

# NSIDC polar stereographic north grid (EPSG:3411): 304 x 448 cells of 25 km, upper-left corner below.
GRID_X0, GRID_Y0, CELL = -3850000.0, 5850000.0, 25000.0
# The screen shows a 7600 km square: the grid's full width, from the Sea of Okhotsk to Hudson Bay.
N = 240
CROP_ROW = 54                       # first grid row shown (y = 4500 km)
CROP_Y0 = GRID_Y0 - CROP_ROW * CELL
PX = 304 * CELL / N                 # metres per screen pixel (31.7 km)
DAYS = 30
BINS = [15, 30, 45, 60, 75, 90, 97]  # concentration bin edges, percent -> classes 1..7
# Map classes: 0 water, 1-7 ice by concentration, 8 land, 9 coast, 10 lake, 11 pole hole, 12 missing,
# 13 Greenland (land under the ice sheet; drawn pale, carries no data).
REGIONS = {  # mask code -> (sheet name in the regional workbook, name on screen)
    2: ("Okhotsk", "SEA OF OKHOTSK"), 3: ("Bering", "BERING SEA"), 4: ("Hudson", "HUDSON BAY"),
    5: ("St-Lawrence", "GULF OF ST LAWRENCE"), 6: ("Baffin", "BAFFIN BAY"), 7: ("Greenland", "GREENLAND SEA"),
    8: ("Barents", "BARENTS SEA"), 9: ("Kara", "KARA SEA"), 10: ("Laptev", "LAPTEV SEA"),
    11: ("East-Siberian", "EAST SIBERIAN SEA"), 12: ("Chukchi", "CHUKCHI SEA"), 13: ("Beaufort", "BEAUFORT SEA"),
    14: ("CanadianArchipelago", "CANADIAN ARCHIPELAGO"), 15: ("Central-Arctic", "CENTRAL ARCTIC"),
}

# ---- projection (Hughes 1980 ellipsoid, true scale at 70 N, central meridian 45 W) -----------------------
A_E, E = 6378273.0, 0.081816153


def _t(phi):
    s = math.sin(phi)
    return math.tan(math.pi / 4 - phi / 2) / ((1 - E * s) / (1 + E * s)) ** (E / 2)


_PC = math.radians(70)
_MC = math.cos(_PC) / math.sqrt(1 - E * E * math.sin(_PC) ** 2)
_TC = _t(_PC)


def rho(lat):
    return A_E * _MC * _t(math.radians(lat)) / _TC


def to_px(x, y):
    return (x - GRID_X0) / PX, (CROP_Y0 - y) / PX


def pixel_latlon():
    """Latitude and longitude of every screen pixel centre (inverse projection by table lookup)."""
    lats = np.linspace(30, 90, 6001)
    rhos = np.array([rho(v) for v in lats])
    i, j = np.mgrid[0:N, 0:N]
    x = GRID_X0 + (j + 0.5) * PX
    y = CROP_Y0 - (i + 0.5) * PX
    r = np.hypot(x, y)
    lat = np.interp(r, rhos[::-1], lats[::-1])
    lon = (np.degrees(np.arctan2(x, -y)) - 45 + 540) % 360 - 180
    return lat, lon


LAT, LON = pixel_latlon()


def greenland_mask():
    boundary = np.where(LAT >= 78, -73 + (LAT - 78) * 3.1, -73.0)
    keep = (LAT > 59.5) & (LON < -10) & (LON > boundary)
    return keep & ~((LAT < 70) & (LON > -30))


GREENLAND = greenland_mask()


def box(mask):
    """Mean of a cropped 304x304 grid over each screen pixel."""
    img = Image.fromarray(mask.astype(np.float32), "F")
    return np.asarray(img.resize((N, N), Image.Resampling.BOX))


def crop(grid):
    return grid[CROP_ROW:CROP_ROW + 304, :]


def classify(conc):
    """Concentration grid (0-1000 tenths of a percent, 2510 pole hole, 2530 coast, 2540 land, 2550 missing,
    2500/2520 lakes) -> 240x240 class map."""
    g = crop(conc.astype(np.int32))
    ocean = g <= 1000
    o = box(ocean)
    pct = np.where(o > 0, box(np.where(ocean, g, 0) / 10.0) / np.maximum(o, 1e-6), 0)
    out = np.zeros((N, N), np.uint8)
    for k, edge in enumerate(BINS, 1):
        out[pct >= edge] = k
    others = [(8, g == 2540), (9, g == 2530), (10, (g == 2500) | (g == 2520)), (11, g == 2510), (12, g == 2550)]
    cover = np.stack([box(m) for _, m in others])
    best = np.argmax(cover, axis=0)
    land_side = o < 0.5
    for n, (cls, _) in enumerate(others):
        out[land_side & (best == n)] = cls
    out[land_side & np.isin(out, (8, 9)) & GREENLAND] = 13
    return out


def regions_grid(raw):
    m = np.frombuffer(raw, np.uint8).reshape(448, 304)
    g = crop(m)
    idx = ((np.arange(N) + 0.5) * 304 / N).astype(int)
    picked = g[idx[:, None], idx[None, :]]
    return np.where((picked >= 1) & (picked <= 15), picked, 0).astype(np.uint8)


# ---- run-length text: one letter per class ('a' + class), then the run length when above one -----------
def rle(cells):
    out, n, i = [], len(cells), 0
    while i < n:
        c, j = cells[i], i + 1
        while j < n and cells[j] == c:
            j += 1
        out.append(chr(97 + int(c)) + (str(j - i) if j - i > 1 else ""))
        i = j
    return "".join(out)


# ---- median edge shapefile -------------------------------------------------------------------------------
def polylines(shp):
    """Parts of a polyline shapefile, projected metres."""
    parts, pos = [], 100
    while pos + 8 <= len(shp):
        length = struct.unpack(">i", shp[pos + 4:pos + 8])[0] * 2
        rec = shp[pos + 8:pos + 8 + length]
        pos += 8 + length
        if len(rec) < 44 or struct.unpack("<i", rec[:4])[0] != 3:
            continue
        nparts, npoints = struct.unpack("<2i", rec[36:44])
        starts = list(struct.unpack(f"<{nparts}i", rec[44:44 + 4 * nparts])) + [npoints]
        base = 44 + 4 * nparts
        pts = struct.unpack(f"<{2 * npoints}d", rec[base:base + 16 * npoints])
        for a, b in zip(starts, starts[1:]):
            parts.append([(pts[2 * k], pts[2 * k + 1]) for k in range(a, b)])
    return parts


def encode_median(parts, shore=None):
    """Hex pairs per point (screen pixels), parts separated by commas. Cut where they leave the screen, and
    where they run along the shore (the median polygon's coastal edge is not an ice edge)."""
    runs = []
    for part in parts:
        run, last = [], None
        for x, y in part:
            px, py = to_px(x, y)
            if not (0 <= px < N and 0 <= py < N) or (shore is not None and shore[int(py), int(px)]):
                if len(run) > 1:
                    runs.append(run)
                run, last = [], None
                continue
            p = (int(px), int(py))
            if p != last:
                run.append(p)
                last = p
        if len(run) > 1:
            runs.append(run)
    return ",".join("".join(f"{x:02x}{y:02x}" for x, y in run) for run in runs)


async def cached(http, url, file, max_age=None):
    try:
        if max_age is None or time.time() - file.stat().st_mtime < max_age:
            return file.read_bytes()
    except OSError:
        pass
    r = await http.get(url)
    r.raise_for_status()
    tmp = file.with_suffix(f".{os.getpid()}.tmp")
    tmp.write_bytes(r.content)
    tmp.replace(file)
    return r.content


async def median_edge(http, doy, shore):
    raw = await cached(http, f"{BASE}/shapefiles/dayofyear_median/median_extent_N_{doy:03d}_1981-2010_polyline_v4.0.zip",
                       CACHE / f"median_{doy:03d}.zip")
    with zipfile.ZipFile(io.BytesIO(raw)) as z:
        name = next(n for n in z.namelist() if n.endswith(".shp"))
        return encode_median(polylines(z.read(name)), shore)


async def day_map(http, day):
    file = CACHE / f"{day:%Y%m%d}.cls2"
    try:
        settled = (datetime.now(UTC).date() - day).days > 7  # near-real-time maps can be revised for a week
        if settled or time.time() - file.stat().st_mtime < 6 * 3600:
            data = file.read_bytes()
            if len(data) == N * N:
                return np.frombuffer(data, np.uint8).reshape(N, N)
    except OSError:
        pass
    month = f"{day.month:02d}_{calendar.month_abbr[day.month]}"
    r = await http.get(f"{BASE}/geotiff/{day.year}/{month}/N_{day:%Y%m%d}_concentration_v4.0.tif")
    r.raise_for_status()
    with Image.open(io.BytesIO(r.content)) as im:
        conc = np.array(im)
    if conc.shape != (448, 304):
        raise ValueError(f"Unexpected NSIDC grid {conc.shape}")
    grid = classify(conc)
    tmp = file.with_suffix(f".{os.getpid()}.tmp")
    tmp.write_bytes(grid.tobytes())
    tmp.replace(file)
    return grid


# ---- tables ---------------------------------------------------------------------------------------------
def daily_extents(text):
    values = {}
    for row in csv.reader(io.StringIO(text), skipinitialspace=True):
        if len(row) >= 4 and row[0].strip().isdigit():
            v = float(row[3])
            if 0 < v < 30:
                values[date(int(row[0]), int(row[1]), int(row[2]))] = v
    if not values:
        raise ValueError("No daily Arctic extent values")
    return values


def climatology(text):
    out = {}
    for row in csv.reader(io.StringIO(text), skipinitialspace=True):
        if row and row[0].strip().isdigit():
            out[int(row[0])] = [float(v) for v in row[1:8]]  # avg, std, p10, p25, p50, p75, p90
    return out


def on_date(values, year, month, day):
    """A year's extent on a month and day; the early record is every other day, so average the neighbours."""
    try:
        d = date(year, month, day)
    except ValueError:
        d = date(year, month, 28)
    if d in values:
        return values[d]
    near = [values[x] for x in (d - timedelta(days=1), d + timedelta(days=1)) if x in values]
    return sum(near) / len(near) if near else None


def xlsx_sheets(raw, wanted):
    """{sheet name: {(month, day): {year: value}}} from the regional workbook, without openpyxl."""
    z = zipfile.ZipFile(io.BytesIO(raw))
    book = z.read("xl/workbook.xml").decode()
    rels = z.read("xl/_rels/workbook.xml.rels").decode()
    targets = {}
    for tag in re.findall(r"<Relationship [^>]*>", rels):
        rid, target = re.search(r'Id="([^"]+)"', tag), re.search(r'Target="([^"]+)"', tag)
        if rid and target:
            targets[rid.group(1)] = target.group(1)
    strings = [re.sub(r"<[^>]+>", "", s) for s in
               re.findall(r"<si>(.*?)</si>", z.read("xl/sharedStrings.xml").decode(), re.S)]
    months = {m.upper(): i for i, m in enumerate(calendar.month_name) if m}
    cell = re.compile(r'<c r="([A-Z]+)\d+"([^>]*?)(?:/>|>(.*?)</c>)', re.S)
    out = {}
    for tag in re.findall(r"<sheet [^>]*>", book):
        name, rid = re.search(r'name="([^"]+)"', tag), re.search(r'r:id="([^"]+)"', tag)
        if not name or not rid or name.group(1) not in wanted:
            continue
        path = targets[rid.group(1)].lstrip("/")
        xml = z.read(path if path.startswith("xl/") else "xl/" + path).decode()
        years, table, month = {}, {}, 0
        for row in re.findall(r"<row [^>]*>(.*?)</row>", xml, re.S):
            cells = {}
            for col, attrs, inner in cell.findall(row):
                v = re.search(r"<v>([^<]*)</v>", inner or "")
                if v:
                    cells[col] = strings[int(v.group(1))] if 't="s"' in attrs else v.group(1)
            if not years:
                years = {c: int(float(v)) for c, v in cells.items() if c not in ("A", "B")}
                continue
            if cells.get("A", "").upper() in months:
                month = months[cells["A"].upper()]
            if not month or "B" not in cells:
                continue
            day = int(float(cells["B"]))
            table[(month, day)] = {years[c]: float(v) for c, v in cells.items() if c in years and v}
        out[name.group(1)] = table
    return out


def regional(raw, today):
    sheets = xlsx_sheets(raw, {sheet + "-Extent-km^2" for sheet, _ in REGIONS.values()})
    lines = []
    y = today.year
    for code, (sheet, label) in REGIONS.items():
        table = sheets.get(sheet + "-Extent-km^2")
        if not table:
            continue
        latest = max((d for d in table if y in table[d]), default=None)
        if latest is None:
            continue
        now = table[latest][y]
        week = date(y, *latest) - timedelta(days=7)
        before = table.get((week.month, week.day), {}).get(week.year)
        clim = [table[latest][yr] for yr in range(1981, 2011) if yr in table[latest]]
        avg = sum(clim) / len(clim) if clim else None
        field = sorted(table[latest].values())
        rank = field.index(now) + 1
        cur, mean = [], []
        for doy in range(1, 366, 4):
            d = date(2001, 1, 1) + timedelta(days=doy - 1)
            row = table.get((d.month, d.day), {})
            cur.append(str(round(row[y] / 1000)) if y in row and (d.month, d.day) <= latest else "")
            c = [row[yr] for yr in range(1981, 2011) if yr in row]
            mean.append(str(round(sum(c) / len(c) / 1000)) if c else "")
        k = lambda v: "" if v is None else str(round(v / 1000))
        lines.append("\t".join(["rg", str(code), label, f"{latest[0]:02d}-{latest[1]:02d}", k(now), k(before),
                                k(avg), str(rank), str(len(field)), ",".join(cur), ",".join(mean)]))
    return lines


def season_lines(values, clim, today):
    def series(year):
        vals = []
        for doy in range(1, 367, 2):
            d = date(year, 1, 1) + timedelta(days=doy - 1)
            v = (values.get(d) or values.get(d + timedelta(days=1))) if d.year == year else None
            vals.append(str(round(v * 100)) if v else "")
        return ",".join(vals)

    full = [y for y in sorted({d.year for d in values}) if 1979 <= y < today.year]
    minima = {y: min(v for d, v in values.items() if d.year == y) for y in full}
    record = min(minima, key=minima.get)
    out = [f"ser\tCUR\t{today.year}\t{series(today.year)}",
           f"ser\tPREV\t{today.year - 1}\t{series(today.year - 1)}",
           f"ser\tREC\t{record}\t{series(record)}"]
    for name, col in (("P10", 2), ("P50", 4), ("P90", 6)):
        vals = [str(round(clim[d][col] * 100)) if d in clim else "" for d in range(1, 367, 2)]
        out.append(f"ser\t{name}\t0\t{','.join(vals)}")
    return out


def year_lines(values, today):
    out = []
    for y in range(1979, today.year + 1):
        days = {d: v for d, v in values.items() if d.year == y}
        if not days:
            continue
        v = on_date(values, y, today.month, today.day)
        lo = min(days, key=days.get)
        hi = max(days, key=days.get)
        out.append("\t".join(["yr", str(y), str(round(v * 100)) if v else "", str(round(days[lo] * 100)),
                              f"{lo:%m-%d}", str(round(days[hi] * 100)), f"{hi:%m-%d}",
                              "1" if y == today.year else "0"]))
    return out


def stat_line(values, clim, today):
    now = values[today]
    doy = today.timetuple().tm_yday
    med = clim.get(doy, clim.get(365))[4]
    field = [(on_date(values, y, today.month, today.day), y) for y in range(1979, today.year + 1)]
    field = sorted((v, y) for v, y in field if v)
    rank = [y for _, y in field].index(today.year) + 1
    week = values.get(today - timedelta(days=7))
    return "\t".join(["stat", today.isoformat(), str(round(now * 100)), str(round(med * 100)), str(rank),
                      str(len(field)), str(field[0][1]), str(round(field[0][0] * 100)),
                      str(round(week * 100)) if week else ""])


def grat_line():
    pole_x, pole_y = to_px(0, 0)
    return "\t".join(["grat", f"{pole_x:.1f}", f"{pole_y:.1f}", *(f"{rho(v) / PX:.1f}" for v in (80, 70, 60))])


async def fetch(http):
    CACHE.mkdir(exist_ok=True, parents=True)
    r = await http.get(EXTENTS)
    r.raise_for_status()
    values = daily_extents(r.text)
    clim = climatology((await cached(http, CLIMATE, CACHE / "climatology.csv", 30 * 86400)).decode())
    today = max(values)
    head = [stat_line(values, clim, today), grat_line(), *season_lines(values, clim, today),
            *year_lines(values, today)]
    try:
        head += regional(await cached(http, REGIONAL, CACHE / "regional.xlsx", 6 * 3600), today)
    except Exception:
        log.exception("Regional extents unavailable")

    mask = regions_grid(await cached(http, MASK, CACHE / "regions.msk"))
    dates = [today - timedelta(days=k) for k in range(DAYS * 2) if today - timedelta(days=k) in values]
    maps = []
    for d in dates:
        if len(maps) == DAYS:
            break
        try:
            grid = await day_map(http, d)
        except httpx.HTTPStatusError as err:
            if err.response.status_code == 404:
                log.info("No published map for %s", d)
                continue
            raise
        maps.append((d, grid))
    maps.reverse()
    if not maps:
        raise ValueError("No Arctic concentration maps available")
    land = np.isin(maps[-1][1], (8, 9, 10, 13))
    shore = land.copy()
    for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1)):
        shore |= np.roll(np.roll(land, dy, 0), dx, 1)
    edges = await asyncio.gather(*(median_edge(http, min(365, d.timetuple().tm_yday), shore) for d, _ in maps),
                                 return_exceptions=True)

    tag = maps[-1][0].strftime("%m%d") + str(int(time.time()) % 100000)
    lines = [f"begin\t{tag}\t{len(maps)}"]
    flat = mask.ravel()
    for row in range(0, N, 40):
        lines.append(f"reg\t{tag}\t{row * N}\t{rle(flat[row * N:(row + 40) * N])}")
    for idx, (day, grid) in enumerate(maps):
        med = clim.get(min(365, day.timetuple().tm_yday))[4]
        lines.append(f"day\t{tag}\t{idx}\t{day.isoformat()}\t{round(values[day] * 100)}\t{round(med * 100)}")
        cells = grid.ravel()
        for row in range(0, N, 24):
            lines.append(f"map\t{tag}\t{idx}\t{row * N}\t{rle(cells[row * N:(row + 24) * N])}")
        edge = edges[idx]
        if isinstance(edge, BaseException):
            log.warning("No median edge for %s: %s", day, edge)
        elif edge:
            lines.append(f"med\t{tag}\t{idx}\t{edge}")
    lines.append(f"end\t{tag}")

    messages, pending = [], ""
    for line in [*head, *lines]:
        if pending and len(pending) + len(line) > 12000:
            messages.append(pending)
            pending = ""
        pending += line + "\n"
    return [*messages, pending]


if __name__ == "__main__":
    main("arcticice", fetch, 6 * 3600)
