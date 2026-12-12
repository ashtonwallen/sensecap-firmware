"""Preview PNGs of the Lenia Creatures firmware (firmware/lenia.h on the PC, see fw_sim.py): every gallery species,
the mode page, evolve early and late with a variant's card and the ranking, a soup as it starts and later, a school
of gliders, and the gallery in each colour map.

    uv run python tools/lenia_preview.py [--out ../logs/previews/lenia] [--only gallery,menu,evolve,soup,school,palettes]
"""
import argparse
import re
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, LOGS  # noqa: E402

NEXT = "swipe 400 240 80 240"   # swipe left: next
FASTER = "swipe 240 400 240 80"  # swipe up
SLOWER = "swipe 240 80 240 400"
MODE_Y = [76 + i * 66 + 28 for i in range(4)]  # rows of the mode page
PAL_X = [30 + k * 108 + 48 for k in range(4)]


def pick(mode: int) -> list[str]:
    return ["hold 240 240", "run 200", f"tap 240 {MODE_Y[mode]}", "run 100"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(LOGS / "previews" / "lenia"))
    ap.add_argument("--only", default="gallery,menu,evolve,soup,school,palettes")
    a = ap.parse_args()
    only = set(a.only.split(","))
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    seeds = (FIRMWARE / "lenia_seeds.h").read_text(encoding="utf-8")
    nspecies = len(re.findall(r'^    \{"', seeds, re.M))
    shots, lines = [], []

    def snap(name):
        shots.append(name)
        lines.append(f"snap @{name}.raw")
        lines.append("report")

    if "gallery" in only:
        for i in range(nspecies):
            lines += ["run 8000"]
            snap(f"gallery_{i:02d}")
            lines.append(NEXT)
    if "menu" in only:
        lines += ["hold 240 240", "run 200"]
        snap("menu")
        lines += ["hold 240 240", "run 100"]
    if "evolve" in only:
        lines += pick(1) + ["run 3000"]
        snap("evolve_early")
        lines += [FASTER, FASTER, FASTER, "run 300000"]
        snap("evolve_late")
        lines += ["tap 120 120", "run 200"]
        snap("evolve_card")
        lines += ["tap 120 120", "run 100", NEXT, "run 200"]
        snap("evolve_ranking")
        lines += [NEXT, SLOWER, SLOWER, SLOWER, "run 100"]
    if "soup" in only:
        lines += pick(2) + ["run 1500"]
        snap("soup_start")
        lines += [FASTER, FASTER, FASTER, "run 30000"]
        snap("soup_later")
        lines += ["run 30000"]
        snap("soup_late")
        lines += [SLOWER, SLOWER, SLOWER]
    if "school" in only:
        lines += pick(3) + ["run 4000"]
        snap("school_start")
        lines += ["run 30000"]
        snap("school_later")
    if "palettes" in only:
        lines += pick(0)
        for k in range(4):
            lines += ["hold 240 240", "run 200", f"tap {PAL_X[k]} 374", "run 100", "hold 240 240", "run 3000"]
            snap(f"palette_{k}")
        lines += ["hold 240 240", "run 200", f"tap {PAL_X[0]} 374", "run 100", "hold 240 240", "run 100"]
    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        exe = fw_sim.compile_sim(work, FIRMWARE, "lenia.h", "lenia", frame_ms=50, report=True)
        lines = [ln.replace("@", str(work) + "/") for ln in lines]
        reports = [ln for ln in fw_sim.run_script(exe, work, lines).splitlines() if ln.startswith("report")]
        for name, rep in zip(shots, reports):
            fw_sim.to_png(work / f"{name}.raw", out / f"{name}.png")
            print(f"{name:16s} {rep}")
        print("wrote", len(shots), "PNGs to", out)


if __name__ == "__main__":
    main()
