"""Preview PNGs of the Digital Evolution firmware (firmware/evolution.h on the PC, see fw_sim.py): the world just
after the ancestor starts, after a few thousand updates, after about an hour and after many hours of the screen's
time, in each colouring, plus an organism card, the species-over-time page and the settings page.

    uv run python tools/evolution_preview.py [--out ../logs/previews/evolution] [--hours 4] [--seed 1]

Compiled with -O2 (the world runs millions of instructions per update batch). One update is about 1/30 s on
the screen at the normal world size (an estimate: the PC can't time the ESP32), so an hour is ~100,000 updates.
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, LOGS  # noqa: E402

UPDATES_PER_HOUR = 100_000
NEXT_VIEW = "swipe 400 240 80 240"
PREV_VIEW = "swipe 80 240 400 240"


def compile_fast(work: Path) -> Path:
    for name, body in fw_sim.STUBS.items():
        p = work / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (work / "main.cpp").write_text(fw_sim.MAIN % {"header": "evolution.h", "ns": "evolution", "frame": 50},
                                   encoding="utf-8")
    exe = work / "sim.exe"
    cmd = ["clang++", "-std=c++17", "-O2", "-w", f"-I{work / 'stubs'}", f"-I{FIRMWARE}", str(work / "main.cpp"),
           "-o", str(exe), "-DREPORT"]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        print(r.stdout[-4000:], r.stderr[-4000:])
        raise SystemExit("compile failed")
    return exe


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(LOGS / "previews" / "evolution"))
    ap.add_argument("--hours", type=float, default=4.0, help="the late snapshot, in hours of screen time")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--size", type=int, default=1, help="0 small, 1 normal, 2 large")
    ap.add_argument("--hour", type=int, default=UPDATES_PER_HOUR, help="updates counted as an hour (smaller: quick look)")
    a = ap.parse_args()
    hour = a.hour
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    shots, lines = [], []

    def msg(text):
        name = f"m{len(lines)}.txt"
        lines.append(f"msg @{name}")
        msgs[name] = text

    def snap(name):
        shots.append(name)
        lines.extend(["report", f"snap @{name}.raw"])

    def all_views(prefix):
        for v in ("lineage", "tasks", "length", "parasites"):
            snap(f"{prefix}_{v}")
            lines.append(NEXT_VIEW)

    msgs = {}
    msg(f"seed {a.seed}")
    if a.size != 1:
        msg(f"size {a.size}")
    msg("ancestor 1")
    lines.append("run 1500")  # 30 updates: the first few organisms
    snap("01_start")
    lines.append("run 4000")
    snap("02_spreading")
    msg("advance 3000")
    all_views("03_early")
    lines += ["tap 240 200"]
    snap("04_card_early")
    lines += ["tap 240 240"]
    msg(f"advance {hour - 3200}")
    all_views("05_hour")
    lines += ["tap 120 150"]
    snap("06_card_hour")
    lines += [NEXT_VIEW]
    snap("07_card_next")
    lines += ["tap 240 240", "swipe 240 400 240 100"]
    snap("08_history_hour")
    lines += ["swipe 240 100 240 400"]
    late = int(a.hours * hour) - hour
    step = max(1, late // 4)
    for k in range(4):
        msg(f"advance {step}")
        lines.append("run 200")
        snap(f"09_late_{k}")
    all_views("10_late")
    lines += ["tap 300 300"]
    snap("11_card_late")
    lines += ["tap 240 240", "swipe 240 400 240 100"]
    snap("12_history_late")
    lines += ["swipe 240 100 240 400", "hold 240 240"]
    snap("13_menu")
    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        for name, text in msgs.items():
            (work / name).write_text(text, encoding="utf-8")
        exe = compile_fast(work)
        lines = [ln.replace("@", str(work) + "/") for ln in lines]
        sc = work / "script.txt"
        sc.write_text("\n".join(lines) + "\n", encoding="utf-8")
        r = subprocess.run([str(exe), str(sc)], capture_output=True, text=True, timeout=6 * 3600)
        if r.returncode:
            raise SystemExit(f"sim failed: {r.returncode} {r.stderr[-2000:]}")
        reports = [ln for ln in r.stdout.splitlines() if ln.startswith("report")]
        for name, rep in zip(shots, reports):
            fw_sim.to_png(work / f"{name}.raw", out / f"{name}.png")
            print(name, rep)
        print("wrote", len(shots), "PNGs to", out)


if __name__ == "__main__":
    main()
