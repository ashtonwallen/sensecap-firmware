"""Replays the positions SDR Multitool's plane service has stored (its own SQLite store, read-only) through
planes.overhead() to see how often the overhead alert would fire at home, and for which aircraft. For tuning the
OVH_* limits in sensecap/planes.py; prints counts and a sample, never the home position.

Run from companion/:  uv run python tools/planes_overhead_replay.py [--nm 0.8] [--elev 60] [--max-agl 10000]
"""
import argparse
import math
import sqlite3
import sys
from collections import Counter, defaultdict
from datetime import datetime
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sensecap import planes as pl  # noqa: E402

DB = Path(r"D:\Projects\Apps\SDRMultitool\data\sdrmt.sqlite3")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--nm", type=float, default=pl.OVH_NM)
    ap.add_argument("--elev", type=float, default=pl.OVH_ELEV)
    ap.add_argument("--max-agl", type=float, default=pl.OVH_MAX_AGL)
    ap.add_argument("--min-agl", type=float, default=pl.OVH_MIN_AGL)
    a = ap.parse_args()
    pl.OVH_NM, pl.OVH_ELEV, pl.OVH_MAX_AGL, pl.OVH_MIN_AGL = a.nm, a.elev, a.max_agl, a.min_agl
    home = pl.load_home()
    if not home:
        raise SystemExit("no home (SDR Multitool's station)")
    hx, hy = pl.xy(home[0], home[1])
    db = sqlite3.connect(f"file:{DB.as_posix()}?mode=ro", uri=True)
    rows = db.execute("SELECT icao, ts, lat, lon, alt_ft, gs_kt, track_deg, on_ground FROM adsb_positions "
                      "ORDER BY icao, ts").fetchall()
    look = pl.Lookup.__new__(pl.Lookup)
    look.db = None
    if pl.SDRMT_DB.exists():
        look.db = sqlite3.connect(f"file:{pl.SDRMT_DB.as_posix()}?mode=ro", uri=True)
    by = defaultdict(list)
    for r in rows:
        by[r[0]].append(r)
    gaps = [b[1] - a[1] for v in by.values() for a, b in zip(v, v[1:]) if b[1] - a[1] < 600]
    gaps.sort()
    t0, t1 = min(r[1] for r in rows), max(r[1] for r in rows)
    days = (t1 - t0) / 86400
    passes = []
    for icao, v in by.items():
        last = -1e9
        for k, (_, ts, lat, lon, alt, gs, trk, gnd) in enumerate(v):
            vr = 0.0
            if k and ts - v[k - 1][1] < 60 and alt is not None and v[k - 1][4] is not None:
                vr = (alt - v[k - 1][4]) / max(1.0, ts - v[k - 1][1]) * 60
            x, y = pl.xy(lat, lon)
            p = {"x": x, "y": y, "gs": gs or 0, "track": trk or 0, "alt": alt or 0, "vr": vr, "ground": bool(gnd)}
            o = pl.overhead(p, hx, hy, home[2])
            if o and o["t"] >= 0 and ts - last > 600:
                last = ts
                passes.append((ts, icao, o, alt, gs, vr))
    print(f"{len(rows)} stored positions of {len(by)} aircraft over {days:.1f} days; "
          f"median gap between one aircraft's positions {gaps[len(gaps) // 2]:.0f} s")
    print(f"limits: within {pl.OVH_NM} nm or {pl.OVH_ELEV} deg up, {pl.OVH_MIN_AGL}-{pl.OVH_MAX_AGL} ft above home, "
          f"{pl.OVH_LEAD} s ahead")
    print(f"{len(passes)} passes = {len(passes) / max(days, 0.01):.1f} a day")
    hours = Counter(datetime.fromtimestamp(ts).hour for ts, *_ in passes)
    print("by hour:", " ".join(f"{h}:{hours[h]}" for h in range(24)))
    alts = Counter(int(o["alt"] // 2000 * 2000) for _, _, o, *_ in passes)
    print("by altitude:", " ".join(f"{k}-{k + 2000}:{alts[k]}" for k in sorted(alts)))
    for ts, icao, o, alt, gs, vr in passes[:: max(1, len(passes) // 25)]:
        loc = pl.Lookup.local(look, icao) if look.db else {}
        print(f"  {datetime.fromtimestamp(ts):%a %H:%M}  {icao}  {loc.get('type', ''):5} in {o['t']:3.0f} s  "
              f"{pl.compass(o['brg']):2} {o['elev']:3.0f} deg  {o['alt']:6.0f} ft  passes {o['d']:.2f} nm  "
              f"{gs or 0:.0f} kt  vr {vr:+.0f}")


if __name__ == "__main__":
    main()
