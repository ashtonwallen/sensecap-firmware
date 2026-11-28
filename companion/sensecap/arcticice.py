"""Replay the latest thirty Arctic Sea Ice Index maps and their daily median ice edge."""
import asyncio
import calendar
import csv
import io
import logging
import os
import time
from datetime import UTC, date, datetime, timedelta
from itertools import groupby

import httpx
import numpy as np
from PIL import Image

from . import LOGS
from .observations import main

BASE = "https://noaadata.apps.nsidc.org/NOAA/G02135/north/daily"
EXTENTS = BASE + "/data/N_seaice_extent_daily_v4.0.csv"
CACHE = LOGS / "arcticice"
SIDE = 124
log = logging.getLogger(__name__)


def polar_map(image_bytes):
    with Image.open(io.BytesIO(image_bytes)) as src:
        if src.size != (420, 500):
            raise ValueError(f"Unrecognized NSIDC v4 map dimensions {src.size}")
        # Square centered on the pole, cut from the data panel (no title, legend or margins).
        rgb = np.array(src.convert("RGB").crop((16, 110, 320, 414)), dtype=np.int16)
    r, g, b = rgb.transpose(2, 0, 1)
    classes = np.ones(r.shape, dtype=np.uint8)
    classes[b > r + 24] = 0                         # ocean
    classes[(r > 208) & (g > 208) & (b > 208)] = 2  # ice
    classes[(r < 36) & (g < 36) & (b < 36)] = 4    # coastline
    classes[(r > 153) & (r <= 208) & (b-r < 12) & (r-b < 12)] = 5
    if not np.any(classes == 0) or not np.any(classes == 2):
        raise ValueError("Sea and ice classes missing from NSIDC extent image")
    # Majority coverage avoids graticules becoming regions. Preserve the thin published
    # median edge even when its antialiased trace crosses only part of an output pixel.
    def coverage(mask):
        return np.asarray(Image.fromarray(mask.astype(np.uint8)*255).resize((SIDE, SIDE), Image.Resampling.BOX))
    reduced = np.argmax([coverage(classes == n) for n in range(6)], axis=0).astype(np.uint8)
    orange = (r-g > 34) & (g-b > 28) & (r > 150)
    reduced[coverage(orange) >= 14] = 3
    return reduced.tobytes()


async def day_map(http, day):
    CACHE.mkdir(exist_ok=True, parents=True)
    file = CACHE / (day.isoformat() + ".grid")
    try:
        # Near-real-time products can be revised after their first release.
        settled = (datetime.now(UTC).date() - day).days > 7
        if settled or time.time() - file.stat().st_mtime < 6 * 3600:
            cached = file.read_bytes()
            if len(cached) == SIDE * SIDE and max(cached) <= 5:
                return cached
    except OSError:
        pass
    month = f"{day.month:02d}_{calendar.month_abbr[day.month]}"
    url = f"{BASE}/images/{day.year}/{month}/N_{day:%Y%m%d}_extn_v4.0.png"
    r = await http.get(url)
    r.raise_for_status()
    grid = polar_map(r.content)
    tmp = file.with_suffix(f".{os.getpid()}.tmp")
    tmp.write_bytes(grid)
    tmp.replace(file)
    return grid


def extents(csv_text):
    reader = csv.reader(io.StringIO(csv_text), skipinitialspace=True)
    next(reader)
    next(reader)
    values = {}
    for row in reader:
        if len(row) >= 4 and row[0].isdigit():
            val = float(row[3])
            if 0 < val < 30:
                values[date(*map(int, row[:3]))] = val
    if not values:
        raise ValueError("No daily Arctic extent values")
    window = max(values) - timedelta(days=29)
    return {d: values[d] for d in sorted(values) if d >= window}


def encoded_strip(cells):
    output = bytearray()
    for color, group in groupby(cells):
        length = sum(1 for _ in group)
        while length > 0:
            n = min(32, length)
            output.append(color * 32 + n - 1)
            length -= n
    return output.hex()


async def fetch(http):
    r = await http.get(EXTENTS)
    r.raise_for_status()
    extent = extents(r.text)
    maps = []
    dates = list(extent)
    for i in range(0, len(dates), 3):
        batch = dates[i:i+3]
        grids = await asyncio.gather(*(day_map(http, d) for d in batch), return_exceptions=True)
        for d, grid in zip(batch, grids):
            if isinstance(grid, httpx.HTTPStatusError) and grid.response.status_code == 404:
                log.info("No published map for %s", d)
            elif isinstance(grid, BaseException):
                raise grid
            else:
                maps.append((d, grid))
    if not maps:
        raise ValueError("No dated Arctic maps available")
    tag = maps[-1][0].isoformat()
    lines = [f"begin\t{tag}\t{len(maps)}"]
    for idx, (day, grid) in enumerate(maps):
        lines.append(f"day\t{tag}\t{idx}\t{day}\t{extent[day]:.2f}M KM2")
        for offset in range(0, len(grid), SIDE * 16):
            data = encoded_strip(grid[offset:offset+SIDE*16])
            lines.append(f"strip\t{tag}\t{idx}\t{offset}\t{data}")
    lines.append(f"end\t{tag}")
    messages, pending = [], ""
    for line in lines:
        if len(pending) + len(line) > 6500:
            messages.append(pending)
            pending = ""
        pending += line + "\n"
    return [*messages, pending]


if __name__ == "__main__":
    main("arcticice", fetch, 6 * 3600)
