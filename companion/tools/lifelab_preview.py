"""Preview PNGs of the Life Lab firmware (firmware/lifelab.h on the PC, see fw_sim.py): every famous pattern,
a soup before and after it settles, every rule, the age colours, every gun battle and the mode page.

    uv run python tools/lifelab_preview.py [--out ../logs/previews/lifelab] [--only famous,soup,rules,age,battle,menu]
"""
import argparse
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, LOGS  # noqa: E402

NEXT = "swipe 400 240 80 240"   # swipe left: next
MODE_Y = [90 + i * 74 + 30 for i in range(5)]  # rows of the mode page


def pick(mode: int) -> list[str]:
    return ["hold 240 240", "run 200", f"tap 240 {MODE_Y[mode]}", "run 100"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(LOGS / "previews" / "lifelab"))
    ap.add_argument("--only", default="famous,soup,rules,age,battle,menu")
    a = ap.parse_args()
    only = set(a.only.split(","))
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    header = (FIRMWARE / "lifelab.h").read_text(encoding="utf-8")
    nfamous = header.split("static const Famous FAMOUS[] = {")[1].split("};")[0].count('{"')
    nkinds = header.split("static const Kind KINDS[] = {")[1].split("};")[0].count('{"')
    nbattles = header.split("static const Battle BATTLES[] = {")[1].split("};")[0].count('\n    {"')
    shots, lines = [], []

    def snap(name):
        shots.append(name)
        lines.append(f"snap @{name}.raw")

    if "menu" in only:
        lines += ["run 500", "hold 240 240", "run 200"]
        snap("menu")
        lines += ["hold 240 240", "run 100"]
    if "famous" in only:
        lines += pick(0)
        for i in range(nfamous):
            lines += ["run 9000"]
            snap(f"famous_{i:02d}")
            lines.append(NEXT)
    if "soup" in only:
        lines += pick(1) + ["run 4000"]
        snap("soup_running")
        for k in range(40):  # every 5 s; the ones taken while the census shows are kept
            lines += ["run 5000", "report"]
            snap(f"soup_t{k:02d}")
    if "rules" in only:
        lines += pick(2)
        for i in range(nkinds):
            lines += ["run 12000"]
            snap(f"rules_{i}")
            lines.append(NEXT)
    if "age" in only:
        lines += pick(3)
        for i in range(3):
            lines += ["run 40000"]
            snap(f"age_{i}")
            lines.append(NEXT)
    if "battle" in only:
        lines += pick(4)
        for i in range(nbattles):
            lines += ["run 30000"]
            snap(f"battle_{i}")
            lines.append(NEXT)
    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        exe = fw_sim.compile_sim(work, FIRMWARE, "lifelab.h", "lifelab", frame_ms=50, report=True)
        lines = [ln.replace("@", str(work) + "/") for ln in lines]
        reports = [ln for ln in fw_sim.run_script(exe, work, lines).splitlines() if ln.startswith("report")]
        soups = [s for s in shots if s.startswith("soup_t")]
        keep = {s for s, r in zip(soups, reports) if r.endswith("settled 1")}
        shots = [s for s in shots if not s.startswith("soup_t") or s in sorted(keep)[:2]]
        for name in shots:
            fw_sim.to_png(work / f"{name}.raw", out / f"{name}.png")
        print("wrote", len(shots), "PNGs to", out)


if __name__ == "__main__":
    main()
