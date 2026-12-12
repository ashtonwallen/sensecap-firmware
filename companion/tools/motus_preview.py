"""Preview of the Motus firmware with real data: loads what the companion would show (live dashboard tables if
they answer, else the archive, both cached in logs/motus_cache), runs firmware/motus.h on the PC (see fw_sim.py)
and saves PNGs of each region, a track card, a tower card, the detections list, a one-group view and the region
picker to logs/previews.

Run from companion/:  uv run python tools/motus_preview.py [--views 0,1,5]
"""
import argparse
import asyncio
import sys
import tempfile
import time
from pathlib import Path

import httpx

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, LOGS  # noqa: E402
from sensecap import motus as m  # noqa: E402
from sensecap.flowmap import base_lines, labels, places_line, raster  # noqa: E402


async def load() -> m.Store:
    store = m.Store()
    async with httpx.AsyncClient(headers={"User-Agent": m.UA}) as http:
        if not store.load_cached_live() and (not store.live_due() or not await store.refresh_live(http)):
            await store.ensure_archive(http)
    return store


def parse(lines):
    tw, hops = [], []
    for ln in lines:
        f = ln.split("\t")
        if f[0] == "tw":
            for it in f[2].split(";"):
                x, y, st, last, name = it.split(",", 4)
                tw.append((int(x), int(y), int(st), name))
        elif f[0] == "hop" and f[2]:
            for it in f[2].split(";"):
                a, fr, to, lvl = (int(v) for v in it.split(",")[:4])
                hops.append((a, fr, to, lvl))
    return tw, hops


def on_map(x, y):
    return 20 <= x < 460 and 60 <= y < 280


def clear_point(tw, hop):
    """A point on the hop's line with no tower close by (towers win a tap), or None."""
    (x0, y0), (x1, y1) = tw[hop[1]][:2], tw[hop[2]][:2]
    for f in (0.5, 0.4, 0.6, 0.3, 0.7, 0.25, 0.75):
        x, y = round(x0 + (x1 - x0) * f), round(y0 + (y1 - y0) * f)
        if 10 <= x < 470 and 60 <= y < 280 and all((t[0] - x) ** 2 + (t[1] - 2 - y) ** 2 > 14 ** 2 for t in tw
                                                    if 0 <= t[0] < 480 and 0 <= t[1] < 396):
            return x, y
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--views", default="0,1,2,3,4,5")
    ap.add_argument("--out", default=str(LOGS / "previews"))
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    store = asyncio.run(load())
    d = store.data
    st, asof = m.status(store)
    print(f"source {d.mode}: {len(d.stations)} stations, {len(d.visits)} visits, {len(d.hops)} hops; {st} {asof}")
    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        exe = fw_sim.compile_sim(work, FIRMWARE, "motus.h", "motus")
        names = "\n".join(f"view\t{i}\t{v.name}\t{round(100 / v.k)}" for i, v in enumerate(m.VIEWS))
        for v in (int(x) for x in a.views.split(",")):
            view = m.VIEWS[v]
            t0 = time.time()
            static = base_lines(v, raster(view)) + [places_line(v, labels(view, list(m.TAKEN), home="PORTLAND"))]
            lines = m.view_lines(d, v)
            print(f"{view.name}: {len(lines)} lines, {sum(len(x) for x in lines)} chars, {time.time() - t0:.1f} s")
            for ln in lines:
                if ln.startswith(("win", "strip")):
                    print("   ", ln.replace("\t", " | "))
            tw, hops = parse(lines)
            msgs = [names, "\n".join(static), "\n".join(lines), f"info\t{st}\t{asof}"]
            sc = []
            for k, msg in enumerate(msgs):
                p = work / f"m{v}_{k}.txt"
                p.write_bytes(msg.encode("ascii", "replace"))
                sc.append(f"msg {p}")
            slug = view.name.lower().replace(" ", "_")
            shots = []

            def snap(name):
                shots.append(name)
                sc.append(f"snap {work / name}.raw")

            sc[:0] = ["tap 400 20"] * v                     # step to the region (names arrive first)
            sc.insert(0, f"msg {work / f'm{v}_0.txt'}")
            sc += ["run 300"]
            snap(f"motus_{slug}")
            if v in (0, 1):
                # a track card: the newest hop in the 12-month window with both ends well on the map
                pt = next((p for p in (clear_point(tw, h) for h in hops if h[3] <= 3) if p), None)
                if pt:
                    sc += [f"tap {pt[0]} {pt[1]}", "run 300"]
                    snap(f"motus_{slug}_track")
                    sc += ["swipe 300 400 100 400", "run 300"]
                    snap(f"motus_{slug}_track_later")
                    sc += ["tap 240 400", "run 300"]
                busy = next((t for t in tw if t[2] & 2 and on_map(*t[:2])),
                            next((t for t in tw if t[2] & 1 and on_map(*t[:2])), None))
                if busy:
                    sc += [f"tap {busy[0]} {busy[1] - 2}", "run 300"]
                    snap(f"motus_{slug}_tower")
                    sc += ["tap 240 400", "run 300"]
                sc += ["tap 240 450", "run 300"]
                snap(f"motus_{slug}_list")
                sc += ["tap 240 20", "run 300"]
                sc += ["tap 30 405", "run 300"]
                snap(f"motus_{slug}_shorebirds")
                sc += ["tap 30 405", "run 300", "hold 240 200", "run 300"]
                snap(f"motus_{slug}_picker")
                sc += ["tap 240 20", "run 300"]
            sc += ["swipe 300 200 100 200", "run 300"]
            snap(f"motus_{slug}_all")
            fw_sim.run_script(exe, work, sc)
            for s in shots:
                fw_sim.to_png(work / f"{s}.raw", out / f"{s}.png")
                print("wrote", out / f"{s}.png")


if __name__ == "__main__":
    main()
