"""Preview of Field Guide with real data: asks iNaturalist for one place as the companion does, fetches the photos,
prints what was chosen, then runs firmware/fieldguide.h on the PC (see fw_sim.py) and saves PNGs to
logs/previews/fieldguide: the photo, its card, the PLACE page (both pages), the kinds page, a group's photos, and
the screen right after choosing another place, and after choosing the first one again.

Run from companion/:  uv run python tools/fieldguide_preview.py [--place 11] [--slot 0]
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
from sensecap import fieldguide as fg  # noqa: E402


async def gather(relay: picrelay.Relay, src: fg.FieldGuide):
    async with httpx.AsyncClient(headers={"User-Agent": picrelay.UA}) as http:
        f = picrelay.Fetcher(http, src.name)
        for i in range(relay.n):
            await relay.refresh(f, i)
    for key, name, _, n, _ in fg.KINDS:
        print(f"{name} ({len(src.ids.get(key, []))} of {n}):")
        for oid in src.ids.get(key, []):
            o = src._find(oid)
            print(f"   {fg.WINDOWS[o.window][1]:10s} {o.faves:2d} faves  {o.common} ({o.scientific}) | {o.where} | "
                  f"{o.day} {o.clock} | {o.user} {o.licence} | https://www.inaturalist.org/observations/{o.id}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--place", type=int, default=0)
    ap.add_argument("--slot", type=int, default=0)
    ap.add_argument("--out", default=str(LOGS / "previews" / "fieldguide"))
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    src = fg.FieldGuide(a.place)
    relay = picrelay.Relay(src)
    asyncio.run(gather(relay, src))
    cur = a.slot
    if not relay.pics[cur]:
        raise SystemExit("no picture for that slot")
    key = fg.PLACES[a.place].key
    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        exe = fw_sim.compile_sim(work, FIRMWARE, "fieldguide.h", "fieldguide", report=True)
        msgs = ["\n".join([f"clock\t{int(time.time())}"] + relay.meta_lines())] + relay.picture_messages(cur)
        lines = []
        for k, m in enumerate(msgs):
            p = work / f"m{k}.txt"
            p.write_bytes(m.encode("ascii"))
            lines.append(f"msg {p}")
        # The screen starts on place 0; choose the previewed place first (its photos are already there).
        if a.place:
            page = a.place // fg_per_page()
            k = a.place % fg_per_page()
            x, y = (k % 2) * 240 + 120, (1 + k // 2) * 60 + 30
            lines += ["hold 240 200", "run 200"] + ["swipe 400 200 200 200"] * page + [f"tap {x} {y}", "run 300"]
        lines += ["report"]
        lines += [f"swipe 400 200 200 200"] * cur
        snaps = []

        def snap(name):
            snaps.append(name)
            lines.append(f"snap {work / name}.raw")

        lines.append("run 500")
        snap(f"{key}_photo")
        lines += ["tap 240 200", "run 300"]
        snap(f"{key}_card")
        lines += ["tap 240 200", "run 300", "hold 240 200", "run 300"]
        snap("places_1")
        lines += ["swipe 400 200 200 200", "run 300"]
        snap("places_2")
        lines += ["tap 360 30", "run 300"]                    # KINDS
        snap(f"{key}_kinds")
        lines += ["swipe 240 100 240 400", "run 300", "swipe 240 400 240 100", "run 300"]
        snap(f"{key}_group")
        lines += ["swipe 240 100 240 400", "run 300", "hold 240 200", "run 300"]
        other = 0 if a.place else 1                           # choose another place: nothing of it yet
        if other // fg_per_page() != a.place // fg_per_page():
            lines += ["swipe 400 200 200 200", "run 200"]
        k = other % fg_per_page()
        lines += [f"tap {(k % 2) * 240 + 120} {(1 + k // 2) * 60 + 30}", "run 500", "report"]
        snap("switched")
        lines += ["hold 240 200", "run 200"]                  # and back: the parked photo comes straight back
        if other // fg_per_page() != a.place // fg_per_page():
            lines += ["swipe 400 200 200 200", "run 200"]
        k = a.place % fg_per_page()
        lines += [f"tap {(k % 2) * 240 + 120} {(1 + k // 2) * 60 + 30}", "run 500", "report"]
        snap("switched_back")
        print(fw_sim.run_script(exe, work, lines))
        for s in snaps:
            fw_sim.to_png(work / f"{s}.raw", out / f"{s}.png")
            print("wrote", out / f"{s}.png")


def fg_per_page() -> int:
    return 12


if __name__ == "__main__":
    main()
