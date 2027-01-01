"""Pictures of the Satellite Swarm firmware (firmware/satswarm.h) run on the PC with real orbits.
First, from companion/:  uv run python -m sensecap.satswarm --print --once --offline --dump ../logs/satswarm/dump.txt
Then:  uv run python tools/satswarm_preview.py OUTDIR [shot ...]   (no shot: all of them)
Leave out --offline only when logs/satswarm is empty: CelesTrak allows one download an update."""
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, LOGS  # noqa: E402

# A slow drag, which turns the globe, on top of fw_sim's commands.
DRAG = """    } else if (cmd == "drag") {
      int x0, y0, x1, y1; sc >> x0 >> y0 >> x1 >> y1;
      px::touch_down(x0, y0); px::touch_move(x0 + (x1 > x0 ? 16 : -16), y0); run(320);
      for (int i = 1; i <= 10; i++) { px::touch_move(x0 + (x1 - x0) * i / 10, y0 + (y1 - y0) * i / 10); run(40); }
      px::touch_up(); run(200);
    } else if (cmd == "snap") {"""

SHOTS = {
    "all": ["run 2000"],
    "low": ["swipe 400 240 100 240", "run 2000"],
    "pole": ["swipe 400 240 100 240", "swipe 400 240 100 240", "run 2000"],
    "scale": ["swipe 100 240 400 240", "run 2000"],
    "later": ["swipe 400 240 100 240", "run 300000"],
    "tour": ["run 51500", "run 3000"],
    "tourlow": ["swipe 400 240 100 240", "run 51500"],
    "card": ["swipe 400 240 100 240", "tap 250 200", "run 1000"],
    "geo": ["tap 444 236", "run 1000"],
    "drag": ["swipe 400 240 100 240", "drag 150 240 330 200", "run 500"],
    "menu": ["hold 240 240"],
    "starlink": ["hold 240 240", "tap 350 240", "tap 100 283", "tap 100 326", "tap 350 283", "tap 350 326", "tap 20 470", "run 500"],
    "real": ["swipe 240 100 240 400", "swipe 240 100 240 400", "run 1000"],
}


def build(work: Path) -> Path:
    main, fw_sim.MAIN = fw_sim.MAIN, fw_sim.MAIN.replace('    } else if (cmd == "snap") {', DRAG, 1)
    try:
        return fw_sim.compile_sim(work, FIRMWARE, "satswarm.h", "satswarm", frame_ms=40, report=True)
    finally:
        fw_sim.MAIN = main


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    data = LOGS / "satswarm" / "dump.txt"
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        lines = data.read_text(encoding="utf-8").splitlines(keepends=True)
        (work / "data.txt").write_text("".join(lines), encoding="utf-8", newline="\n")
        (work / "clock.txt").write_text(lines[0] + "i\tLOADING\t0\t\n", encoding="utf-8", newline="\n")
        (work / "none.txt").write_text(lines[0] + "i\tNO DATA\t0\t\n", encoding="utf-8", newline="\n")
        exe = build(work)
        first = {"waiting": [], "loading": [f"msg {work / 'clock.txt'}"], "nodata": [f"msg {work / 'none.txt'}"]}
        for name in sys.argv[2:] or [*SHOTS, *first]:
            steps = first[name] + ["run 1500"] if name in first else [f"msg {work / 'data.txt'}", "run 200", *SHOTS[name]]
            said = fw_sim.run_script(exe, work, [*steps, f"snap {work / 'p.raw'}", "report"])
            fw_sim.to_png(work / "p.raw", out / f"{name}.png")
            print(name, said.strip())


if __name__ == "__main__":
    main()
