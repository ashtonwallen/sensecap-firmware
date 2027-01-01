"""Downloads the ERA5 weather for the Famous Storms firmware once, and keeps just each storm's box of it.

Source: ERA5 hourly reanalysis (ECMWF, Copernicus Climate Change Service) from Google's public ARCO-ERA5 store: one
blosc/lz4 chunk per hour and variable, the whole globe at 0.25 degrees. A chunk is cut into eight bands of latitude
that unpack on their own, so only the bands a storm needs are downloaded (about a third of each file).

The cut-outs go to logs/storms/<id>.npz (not in git) and storms_pack.py turns them into the firmware's data.
From companion/:  uv run --with lz4 python tools/storms_fetch.py [id ...]"""
import struct
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timezone
from pathlib import Path

import httpx
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sensecap import LOGS  # noqa: E402

BASE = "https://storage.googleapis.com/gcp-public-data-arco-era5/ar/full_37-1h-0p25deg-chunk-1.zarr-v3/"
UA = {"User-Agent": "SenseCAP-famous-storms/1.0 (+https://github.com/ashtonwallen/sensecap-firmware)"}
VARS = {"u": "10m_u_component_of_wind", "v": "10m_v_component_of_wind", "p": "mean_sea_level_pressure",
        "r": "total_precipitation", "s": "snowfall"}
NLAT, NLON = 721, 1440
CACHE = LOGS / "storms"
EPOCH = datetime(1900, 1, 1, tzinfo=timezone.utc)


def hour_index(t: datetime) -> int:
    return round((t - EPOCH).total_seconds() / 3600)


def unblock(raw: bytes, blocksize: int) -> bytes:
    """One blosc block: a compressed stream for each of the four bytes of a float, then those bytes woven together."""
    out, at = [], 0
    streams = 4 if blocksize == BLOCK else 1     # the short block at the end of a chunk isn't split
    part = blocksize // streams
    for _ in range(streams):
        n, = struct.unpack_from("<i", raw, at)
        at += 4
        piece = raw[at:at + n]
        if n != part:                            # a stream that wouldn't shrink is stored as it is
            import lz4.block
            piece = lz4.block.decompress(piece, uncompressed_size=part)
        out.append(piece)
        at += n
    flat = np.frombuffer(b"".join(out), np.uint8)
    return flat.reshape(4, -1).T.tobytes()


BLOCK = 524288


def get(http: httpx.Client, url: str, first: int, last: int) -> bytes:
    for attempt in range(6):
        try:
            r = http.get(url, headers={"Range": f"bytes={first}-{last}"})
            if r.status_code == 206:
                return r.content
            err = f"HTTP {r.status_code}"
        except httpx.HTTPError as e:
            err = repr(e)
        time.sleep(2 ** attempt)
    raise RuntimeError(f"{url}: {err}")


def rows(http: httpx.Client, var: str, hour: int, j0: int, j1: int) -> np.ndarray:
    """Latitude rows j0..j1 (0 = the North Pole) of one hour."""
    url = f"{BASE}{VARS[var]}/{hour}.0.0"
    head = get(http, url, 0, 47)
    flags, nbytes, block, size = head[2], *struct.unpack_from("<iii", head, 4)
    if block != BLOCK or flags != 0x21:           # another layout (or stored plain): take the whole file
        import numcodecs
        full = np.frombuffer(numcodecs.Blosc().decode(http.get(url).content), "<f4").reshape(NLAT, NLON)
        return full[j0:j1 + 1]
    n = -(-nbytes // block)
    starts = struct.unpack_from(f"<{n}i", head, 16)
    b0, b1 = j0 * NLON * 4 // block, ((j1 + 1) * NLON * 4 - 1) // block
    edges = sorted(starts) + [size]                # several threads wrote the chunk, so blocks can be out of order
    want = starts[b0:b1 + 1]
    lo, hi = min(want), max(edges[edges.index(a) + 1] for a in want)
    raw = get(http, url, lo, hi - 1)
    data = b"".join(unblock(raw[starts[b] - lo:], min(block, nbytes - b * block)) for b in range(b0, b1 + 1))
    skip = j0 * NLON * 4 - b0 * block
    return np.frombuffer(data[skip:skip + (j1 - j0 + 1) * NLON * 4], "<f4").reshape(-1, NLON)


def fetch(box, t0: datetime, hours: int, want="uvprs", workers: int = 6) -> dict:
    """box: south, west, north, east in degrees; west may be negative. Returns arrays [hour, lat, lon]."""
    s, w, n, e = box
    j0, j1 = max(0, int((90 - n) * 4)), min(NLAT - 1, int(np.ceil((90 - s) * 4)))
    i0, i1 = int(np.floor(w * 4)), int(np.ceil(e * 4))
    cols = np.arange(i0, i1 + 1) % NLON
    h0 = hour_index(t0)
    out = {k: np.zeros((hours, j1 - j0 + 1, len(cols)), np.float32) for k in want}
    with httpx.Client(headers=UA, timeout=60, limits=httpx.Limits(max_connections=workers)) as http, \
            ThreadPoolExecutor(workers) as pool:
        def one(job):
            k, h = job
            out[k][h] = rows(http, k, h0 + h, j0, j1)[:, cols]
        list(pool.map(one, [(k, h) for h in range(hours) for k in want]))
    return {**out, "lat0": 90 - j0 / 4, "lon0": i0 / 4, "t0": t0.isoformat()}


def main():
    from storms_list import STORMS
    CACHE.mkdir(parents=True, exist_ok=True)
    only = sys.argv[1:]
    for st in STORMS:
        out = CACHE / f"{st.id}.npz"
        key = f"{st.start} {st.hours} {st.lat} {st.lon} {st.half}"
        if (only and st.id not in only) or (out.exists() and str(np.load(out)["key"]) == key):
            continue
        t = time.time()
        d = fetch(st.box(), st.t0, st.hours + 1)
        np.savez_compressed(out, key=key, **d)
        print(f"{st.id}: {d['p'].shape} in {time.time() - t:.0f} s, {out.stat().st_size / 1e6:.1f} MB", flush=True)


if __name__ == "__main__":
    main()
