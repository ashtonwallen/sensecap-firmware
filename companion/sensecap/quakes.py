"""Feeds the Quakes firmware (quakes.yaml) with the USGS real-time earthquake feeds.

Sources (free, no key): https://earthquake.usgs.gov/earthquakes/feed/v1.0/summary/
  mode 0  all_day.geojson            every magnitude, last 24 h      (every 60 s)
  mode 1  2.5_week.geojson           M2.5+, last 7 days               (every 5 min)
  mode 2  significant_month.geojson  USGS "significant", last 30 days (every 5 min)
Last good responses are cached in logs/quakes_cache.json.

Each list goes to the `set_quakes` action in chunks of at most ~10 KB (tab-separated lines):
  begin  mode label total
  q      id lat lon depth_km mag epoch felt tsunami alert(0 none 1 green 2 yellow 3 orange 4 red) mmi ne when place
  end    mode
plus `now <epoch>` first in every update. ne = 1 for New England. `when` is the local time, e.g. "NOV 28 9:05 AM".
Lists are sorted oldest first (the screen draws the newest on top).

Run: uv run python -m sensecap.quakes [--host sensecap-quakes.local] [--print] [--once]
     uv run python -m sensecap.quakes --make-map   (prints the land mask and plate boundaries for quakes.h)
"""
import argparse
import asyncio
import json
import logging
import math
import re
import time
from datetime import datetime

import httpx

from . import LOGS
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.quakes")

UA = {"User-Agent": "sensecap-quakes/0.1"}
BASE = "https://earthquake.usgs.gov/earthquakes/feed/v1.0/summary/"
MODES = [("all_day.geojson", "24 HOURS", 60.0), ("2.5_week.geojson", "7 DAYS M2.5+", 300.0),
         ("significant_month.geojson", "SIGNIFICANT", 300.0)]
MAX_PER_MODE = 550
CHUNK = 10_000
CACHE = LOGS / "quakes_cache.json"
ALERTS = {"green": 1, "yellow": 2, "orange": 3, "red": 4}
NE_BOX = (40.9, 47.5, -73.8, -66.8)   # New England, lat/lon


def text(s, limit=40) -> str:
    s = clean(str(s or "").replace("&", "+"), limit).upper()
    return re.sub(r"[^A-Z0-9 .,:!?\-+/'%()<>]", "", s)


def when(epoch: float) -> str:
    d = datetime.fromtimestamp(epoch).astimezone()
    h = d.hour % 12 or 12
    return f"{d.strftime('%b').upper()} {d.day} {h}:{d.minute:02d} {'AM' if d.hour < 12 else 'PM'}"


def rows(features: list) -> list[dict]:
    out = []
    for f in features:
        p, g = f.get("properties") or {}, (f.get("geometry") or {}).get("coordinates") or []
        if len(g) < 3 or p.get("mag") is None or p.get("time") is None:
            continue
        lon, lat, depth = float(g[0]), float(g[1]), float(g[2] or 0)
        ne = NE_BOX[0] <= lat <= NE_BOX[1] and NE_BOX[2] <= lon <= NE_BOX[3]
        kind = (p.get("type") or "earthquake").lower()
        place = p.get("place") or ""
        if kind not in ("earthquake", ""):
            place = f"{kind}: {place}"
        out.append({
            "id": str(f.get("id") or p.get("code") or "")[:15], "lat": lat, "lon": lon, "depth": depth,
            "mag": float(p["mag"]), "t": p["time"] / 1000.0, "felt": int(p.get("felt") or 0),
            "tsunami": int(p.get("tsunami") or 0), "alert": ALERTS.get(p.get("alert") or "", 0),
            "mmi": float(p.get("mmi") or 0), "ne": ne, "place": place,
        })
    return out


def limit(qs: list[dict]) -> list[dict]:
    if len(qs) > MAX_PER_MODE:   # keep the biggest; small ones go first
        qs = sorted(qs, key=lambda q: (-q["ne"], -q["mag"]))[:MAX_PER_MODE]
    return sorted(qs, key=lambda q: q["t"])


def mode_messages(mode: int, qs: list[dict]) -> list[str]:
    head = f"begin\t{mode}\t{MODES[mode][1]}\t{len(qs)}"
    msgs, cur = [], [head]
    size = len(head)
    for q in qs:
        line = "\t".join(["q", q["id"], f"{q['lat']:.3f}", f"{q['lon']:.3f}", f"{q['depth']:.1f}", f"{q['mag']:.1f}",
                          str(int(q["t"])), str(q["felt"]), str(q["tsunami"]), str(q["alert"]), f"{q['mmi']:.1f}",
                          "1" if q["ne"] else "0", when(q["t"]), text(q["place"], 62)])
        if size + len(line) > CHUNK:
            msgs.append("\n".join(cur))
            cur, size = [], 0
        cur.append(line)
        size += len(line) + 1
    cur.append(f"end\t{mode}")
    msgs.append("\n".join(cur))
    return msgs


class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.data: dict[int, list] = {}
        self.at = [0.0] * len(MODES)
        self.sig = [""] * len(MODES)
        try:
            c = json.loads(CACHE.read_text(encoding="utf-8"))
            self.data = {int(k): v for k, v in c.items()}
        except (OSError, ValueError):
            pass

    async def poll(self) -> list[int]:
        """Fetches what's due; returns the modes whose list changed."""
        changed = []
        now = time.time()
        for m, (path, _, every) in enumerate(MODES):
            if now - self.at[m] < every:
                continue
            self.at[m] = now
            try:
                r = await self.http.get(BASE + path, headers=UA, timeout=30)
                r.raise_for_status()
                qs = limit(rows(r.json().get("features") or []))
            except Exception as exc:
                log.warning("USGS %s failed: %s", path, exc)
                if m in self.data and not self.sig[m]:
                    self.sig[m] = "cached"
                    changed.append(m)
                continue
            sig = json.dumps([(q["id"], q["mag"], q["felt"], q["alert"]) for q in qs])
            self.data[m] = qs
            if sig != self.sig[m]:
                self.sig[m] = sig
                changed.append(m)
        if changed:
            try:
                LOGS.mkdir(exist_ok=True)
                CACHE.write_text(json.dumps(self.data), encoding="utf-8")
            except OSError:
                pass
        return changed


# ---- map data for quakes.h ---------------------------------------------------------------------------
def make_map():
    """Prints LAND (720x360 bit mask, 0.5 degree cells) and plate boundaries (PB2002) for quakes.h."""
    from PIL import Image, ImageDraw
    land_url = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/ne_50m_land.geojson"
    plates_url = "https://raw.githubusercontent.com/fraxen/tectonicplates/master/GeoJSON/PB2002_boundaries.json"
    with httpx.Client(headers=UA, timeout=120, follow_redirects=True) as h:
        land = h.get(land_url).json()
        plates = h.get(plates_url).json()
    S = 4   # draw at 4x and average down, so coasts get the majority vote
    im = Image.new("L", (720 * S, 360 * S), 0)
    dr = ImageDraw.Draw(im)

    def ring_px(ring):
        return [((lon + 180) * 2 * S, (90 - lat) * 2 * S) for lon, lat in ring]

    for f in land["features"]:
        g = f["geometry"]
        polys = [g["coordinates"]] if g["type"] == "Polygon" else g["coordinates"]
        for poly in polys:
            dr.polygon(ring_px(poly[0]), fill=255)
            for hole in poly[1:]:
                dr.polygon(ring_px(hole), fill=0)
    im = im.resize((720, 360), Image.Resampling.BOX)
    px = im.load()
    bits = bytearray(720 * 360 // 8)
    for y in range(360):
        for x in range(720):
            if px[x, y] >= 128:
                i = y * 720 + x
                bits[i >> 3] |= 1 << (i & 7)
    print("// Natural Earth 1:50m land (public domain), 720x360 cells of 0.5 degree, row 0 at 90N, bit i = row*720+col.")
    print(f"static const uint8_t LAND[{len(bits)}] = {{")
    for i in range(0, len(bits), 32):
        print("  " + ",".join(str(b) for b in bits[i:i + 32]) + ",")
    print("};")

    def dp(pts, tol):
        if len(pts) < 3:
            return pts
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
                qx, qy = pts[i]
                d = abs(dy * (qx - ax) - dx * (qy - ay)) / ln if ln > 1e-9 else math.hypot(qx - ax, qy - ay)
                if d > best:
                    best, bi = d, i
            if best > tol:
                keep[bi] = True
                stack += [(a, bi), (bi, b)]
        return [p for p, k in zip(pts, keep) if k]

    pts_out, runs = [], []
    for f in plates["features"]:
        g = f["geometry"]
        lines = [g["coordinates"]] if g["type"] == "LineString" else g["coordinates"]
        for ln in lines:
            # split where the line jumps across the date line
            seg = [ln[0]]
            parts = []
            for p in ln[1:]:
                if abs(p[0] - seg[-1][0]) > 180:
                    parts.append(seg)
                    seg = []
                seg.append(p)
            parts.append(seg)
            for part in parts:
                s = dp([(p[0], p[1]) for p in part], 0.35)
                if len(s) < 2:
                    continue
                runs.append((len(pts_out), len(s)))
                pts_out += s
    print("// Plate boundaries, Bird (2003) PB2002 via github.com/fraxen/tectonicplates (ODC-By), simplified to")
    print("// 0.35 degree; lon,lat in 1/100 degree.")
    print(f"static const int16_t PLATE_PTS[{len(pts_out) * 2}] = {{")
    flat = [str(round(v * 100)) for p in pts_out for v in p]
    for i in range(0, len(flat), 20):
        print("  " + ",".join(flat[i:i + 20]) + ",")
    print("};")
    print(f"static const uint16_t PLATE_RUNS[{len(runs) * 2}] = {{")
    flat = [str(v) for r in runs for v in r]
    for i in range(0, len(flat), 24):
        print("  " + ",".join(flat[i:i + 24]) + ",")
    print("};")


# ---- main loop -----------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_quakes", "sensecap-quakes")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        pending: set[int] = set(feed.data)      # cached lists go out as soon as the screen is there
        resend_at = 0.0
        while True:
            pending |= set(await feed.poll())
            if screen and time.time() >= resend_at:   # everything every 10 min, in case the screen restarted
                pending |= set(feed.data)
                resend_at = time.time() + 600
            if pending:
                for m in sorted(pending):
                    qs = feed.data.get(m)
                    if qs is None:
                        continue
                    msgs = [f"now\t{int(time.time())}"] + mode_messages(m, qs)
                    if screen:
                        ok = True
                        for msg in msgs:
                            ok = ok and await screen.send(msg)
                        if not ok:
                            break
                        log.info("sent %s: %d quakes in %d chunks", MODES[m][1], len(qs), len(msgs) - 1)
                    else:
                        print("----", MODES[m][1], len(qs), "quakes,", len(msgs) - 1, "chunks,",
                              sum(len(x) for x in msgs), "bytes")
                        body = "\n".join(msgs).splitlines()
                        # a sample: the head, the biggest five, the tail
                        qlines = [ln for ln in body if ln.startswith("q\t")]
                        big = sorted(qlines, key=lambda ln: -float(ln.split("\t")[5]))[:5]
                        for ln in [body[0], body[1]] + big + [body[-1]] if not args.all else body:
                            print(ln)
                    pending.discard(m)
                else:
                    pass
                if args.once and not screen and not pending:
                    return
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-quakes.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--all", action="store_true", help="with --print: every line, not a sample")
    ap.add_argument("--make-map", action="store_true", help="print the land mask and plate arrays for quakes.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("quakes", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
