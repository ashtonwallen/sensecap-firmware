"""Preview of Street Walk with real data: finds a route for each place asked for (as the companion does), makes a
frame a little way in, then runs firmware/streetwalk.h on the PC (see fw_sim.py) and saves what the screen shows
to logs/previews/streetwalk/: one PNG per place, plus the place page (hold), the LOADING view after a swipe and
the screen's report.

Run from companion/:  uv run python tools/streetwalk_preview.py [--places 1 2 7 0] [--skip 30]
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
from sensecap import streetwalk as sw  # noqa: E402
from sensecap.keys import key  # noqa: E402


async def frames(places: list[int], skip: int, seed: int) -> list[tuple[int, sw.Frame, sw.Route]]:
    import random
    out = []
    async with httpx.AsyncClient(headers={"User-Agent": sw.UA}) as http:
        walk = sw.Walk(sw.Api(http, key("MAPILLARY_ACCESS_TOKEN")), random.Random(seed))
        for p in places:
            rt = await walk.start(p, resume=False)
            if not rt:
                print(f"{sw.PLACES[p].name}: no route")
                continue
            rt.pos = min(len(rt.frames) - 1, skip)
            f = await walk.frame()
            if not f:
                print(f"{sw.PLACES[p].name}: no frame")
                continue
            print(f"{sw.PLACES[p].name}: {rt.seq} {rt.mode} {len(rt.frames)} frames, frame {rt.pos}: {f.road} | "
                  f"{f.place} | {time.strftime('%Y-%m-%d', time.gmtime(f.taken))} | {f.user} | "
                  f"https://www.mapillary.com/app/?pKey={f.image_id}")
            out.append((p, f, rt))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--places", type=int, nargs="*", default=[1, 2, 7, 10, 15, 0])
    ap.add_argument("--skip", type=int, default=30, help="frames into the route")
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--out", default=str(LOGS / "previews" / "streetwalk"))
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    got = asyncio.run(frames(a.places, a.skip, a.seed))
    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        exe = fw_sim.compile_sim(work, FIRMWARE, "streetwalk.h", "streetwalk", report=True)
        lines, shots, n = [], [], 0

        def msg(text: str):
            nonlocal n
            p = work / f"m{n}.txt"
            p.write_bytes(text.encode("ascii"))
            lines.append(f"msg {p}")
            n += 1

        lines += ["run 300", f"snap {work / 'waiting.raw'}"]
        shots.append("waiting")
        msg(f"clock\t{int(time.time())}\nn\t{sw.RING}\t{sw.TITLE}")
        for k, (p, f, rt) in enumerate(got):
            slot = k % sw.RING
            name = f"place_{p:02d}_{sw.PLACES[p].name.lower().replace(' ', '_')}"
            # the screen is on place p (as if picked on the place page), then the frame arrives and is shown
            lines += ["hold 240 240", "run 200", f"tap {(p % 2) * 240 + 100} {(p // 2) * 48 + 20}", "run 200"]
            msg("\n".join(sw.frame_lines(slot, f)))
            for m in sw.picture_messages(slot, f):
                msg(m)
            msg(f"go\t{slot}")
            lines += ["run 300", f"snap {work / name}.raw", "report"]
            shots.append(name)
        lines += ["hold 240 240", "run 300", f"snap {work / 'menu.raw'}", "swipe 240 240 240 400", "run 200",
                  "swipe 400 200 150 200", "run 300", f"snap {work / 'loading.raw'}", "tap 240 200", "report"]
        shots += ["menu", "loading"]
        print(fw_sim.run_script(exe, work, lines))
        for s in shots:
            fw_sim.to_png(work / f"{s}.raw", out / f"{s}.png")
            print("wrote", out / f"{s}.png")


if __name__ == "__main__":
    main()
