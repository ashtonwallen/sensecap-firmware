"""Pictures of the Black Hole firmware (firmware/blackhole.h) run on the PC.
  uv run python tools/blackhole_preview.py OUTDIR [shot ...]     (from companion/; no shot: all of them)
Needs clang++ on PATH and firmware/blackhole/blackhole.bin (tools/blackhole_pack.py makes it)."""
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

# A slow drag, which tilts the disk, on top of fw_sim's commands.
DRAG = """    } else if (cmd == "drag") {
      int x0, y0, x1, y1; sc >> x0 >> y0 >> x1 >> y1;
      px::touch_down(x0, y0); px::touch_move(x0, y0 + (y1 > y0 ? 16 : -16)); run(320);
      for (int i = 1; i <= 10; i++) { px::touch_move(x0 + (x1 - x0) * i / 10, y0 + (y1 - y0) * i / 10); run(40); }
      px::touch_up(); run(200);
    } else if (cmd == "snap") {"""
NEXT, LOOK = "swipe 400 240 100 240", "swipe 240 400 240 100"
SETTLE = "run 9000"           # until the caption has gone

SHOTS = {
    "edge": [SETTLE], "edge_true": [LOOK, SETTLE], "edge_1979": [LOOK, LOOK, SETTLE],
    "tilted": [NEXT, SETTLE], "tilted_true": [NEXT, LOOK, SETTLE], "tilted_1979": [NEXT, LOOK, LOOK, SETTLE],
    "above": [NEXT] * 2 + [SETTLE], "above_true": [NEXT] * 2 + [LOOK, SETTLE],
    "spin": [NEXT] * 3 + [SETTLE], "spin_true": [NEXT] * 3 + [LOOK, SETTLE],
    "spin_60": [NEXT] * 3 + ["drag 240 200 240 120", SETTLE], "spin_25": [NEXT] * 3 + ["drag 240 300 240 60", SETTLE],
    "m87": [NEXT] * 4 + [SETTLE], "m87_blur": [NEXT] * 4 + ["run 40000"], "m87_photo": [NEXT] * 4 + ["run 58000"],
    "m87_fade": [NEXT] * 4 + ["run 24800"],
    "sgra": [NEXT] * 5 + [SETTLE], "sgra_blur": [NEXT] * 5 + ["run 40000"], "sgra_photo": [NEXT] * 5 + ["run 58000"],
    "caption": ["run 1500"], "menu": ["hold 240 240"], "drag": [NEXT, "drag 240 200 240 100", "run 500"],
}


def build(work: Path) -> Path:
    main, fw_sim.MAIN = fw_sim.MAIN, fw_sim.MAIN.replace('    } else if (cmd == "snap") {', DRAG, 1)
    try:
        return fw_sim.compile_sim(work, FIRMWARE, "blackhole.h", "blackhole", frame_ms=40, report=True)
    finally:
        fw_sim.MAIN = main


def main():
    out = Path(sys.argv[1]).resolve()
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        exe = build(work)
        for name in sys.argv[2:] or SHOTS:
            said = fw_sim.run_script(exe, work, [*SHOTS[name], f"snap {work / 'p.raw'}", "report"])
            fw_sim.to_png(work / "p.raw", out / f"{name}.png")
            print(name, said.strip())


if __name__ == "__main__":
    main()
