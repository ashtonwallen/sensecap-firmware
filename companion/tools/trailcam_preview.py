"""Preview of Trail Cam's RECENT group with real data: asks iNaturalist as the companion does, fetches the RECENT
pictures, prints what was chosen, then runs firmware/trailcam.h on the PC (see fw_sim.py) and saves PNGs of the
first picture, its card and the picker's groups page to logs/previews.

Run from companion/:  uv run python tools/trailcam_preview.py [--slot 0]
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
from sensecap import FIRMWARE, LOGS, picrelay  # noqa: E402
from sensecap import trailcam as tc  # noqa: E402


async def gather(relay: picrelay.Relay, src: tc.TrailCam):
    async with httpx.AsyncClient(headers={"User-Agent": picrelay.UA}) as http:
        f = picrelay.Fetcher(http, src.name)
        for k in range(tc.RECENT_N):
            await relay.refresh(f, tc.FIRST[0] + k)
    now = time.time()
    print(f"{len({o.id for o in src.recent})} observations; chosen, slot by slot:")
    for k, oid in enumerate(src.recent_slots):
        o = next(x for x in src.recent if x.id == oid)
        print(f"  {k}: {(now - o.unix) / 3600:6.1f} h  tier {o.tier}  {o.common} | {o.place} | {tc.inat_when(o)} | "
              f"{o.user} {o.licence} | https://www.inaturalist.org/observations/{o.id}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--slot", type=int, default=0, help="RECENT picture to show (0..7)")
    ap.add_argument("--out", default=str(LOGS / "previews"))
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    src = tc.TrailCam()
    relay = picrelay.Relay(src)
    asyncio.run(gather(relay, src))
    cur = tc.FIRST[0] + a.slot
    if not relay.pics[cur]:
        raise SystemExit("no picture for that slot")
    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        exe = fw_sim.compile_sim(work, FIRMWARE, "trailcam.h", "trailcam")
        msgs = ["\n".join([f"clock\t{int(time.time())}"] + relay.meta_lines())] + relay.picture_messages(cur)
        lines = []
        for k, m in enumerate(msgs):
            p = work / f"m{k}.txt"
            p.write_bytes(m.encode("ascii"))
            lines.append(f"msg {p}")
        shots = ["trailcam_recent", "trailcam_recent_card", "trailcam_picker"]
        lines += [f"run 500", f"snap {work / shots[0]}.raw", "tap 240 200", "run 300", f"snap {work / shots[1]}.raw",
                  "tap 240 200", "run 300", "hold 240 200", "run 300", f"snap {work / shots[2]}.raw"]
        if a.slot:
            lines = lines[:len(msgs)] + [f"swipe 400 200 {400 - 200} 200"] * a.slot + lines[len(msgs):]
        fw_sim.run_script(exe, work, lines)
        for s in shots:
            fw_sim.to_png(work / f"{s}.raw", out / f"{s}.png")
            print("wrote", out / f"{s}.png")


if __name__ == "__main__":
    main()
