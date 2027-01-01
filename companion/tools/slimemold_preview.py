"""Pictures of the Slime Mold firmware (firmware/slimemold.h) run on the PC, and long runs to see that it stays alive.
From companion/:  uv run python tools/slimemold_preview.py OUTDIR [shot ...]   (no shot: all of them)
                  uv run python tools/slimemold_preview.py --long HOURS [MAP]  (numbers only; an hour takes two minutes)"""
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

FRAME_MS = 40                   # about what the screen manages
MORE = r"""
    } else if (cmd == "map") { int i; sc >> i; using namespace slimemold; want_map = i; opt.where = i; run(1200);
    } else if (cmd == "until") {  // until a phase (0..4) has come, then some more frames
      int p, n; sc >> p >> n;
      for (int i = 0; i < 20000 && slimemold::phase != p; i++) run(FRAME);
      run(n * FRAME);
    } else if (cmd == "watch") {  // every 300 frames: phase, agents, % of the land covered, % that looks different
      int n; sc >> n;
      static uint8_t before[240 * 240];
      for (int i = 0; i < n; i++) {
        using namespace slimemold;
        memcpy(before, body, sizeof before);
        const uint32_t was = run_no;
        run(300 * FRAME);
        int cover = 0, other = 0;
        for (int k = 0; k < D * D; k++) cover += body[k] > 60, other += abs(body[k] - before[k]) > 16;
        printf("%d %d %d %.1f %.1f %d\n", where, phase, npeople, 100.0 * cover / land, 100.0 * other / land, run_no != was);
      }
    } else if (cmd == "snap") {"""

SHOTS = {
    "start": ["run 1500"],
    "growing": ["run 36000"],
    "thinning": ["until 1 2000"],
    "network": ["until 2 1500"],
    "compared": ["until 3 200"],
    "drying": ["until 4 90"],
    "usa": ["map 4", "until 3 200"],
    "italy": ["map 3", "until 3 200"],
    "plate": ["map 10", "run 200000"],
    "food": ["map 10", "run 200000", "tap 240 240", "run 400"],
    "menu": ["hold 240 240"],
    "green": ["hold 240 240", "tap 300 355", "swipe 400 240 100 240", "until 2 1500"],
}


def build(work: Path) -> Path:
    main = fw_sim.MAIN
    fw_sim.MAIN = main.replace('    } else if (cmd == "snap") {', MORE.replace("FRAME", str(FRAME_MS)).replace("%", "%%"), 1)
    try:
        return fw_sim.compile_sim(work, FIRMWARE, "slimemold.h", "slimemold", frame_ms=FRAME_MS, report=True)
    finally:
        fw_sim.MAIN = main


def long_run(exe: Path, work: Path, hours: float, start: int):
    n = int(hours * 3_600_000 / FRAME_MS / 300)
    rows = [[float(v) for v in line.split()] for line in fw_sim.run_script(exe, work, [f"map {start}", f"watch {n}"]).splitlines()]
    names = ["growing", "thinning", "network", "compared", "drying"]
    print(f"{n} looks, 300 frames apart; {int(sum(r[5] for r in rows))} changes of map; maps {sorted({int(r[0]) for r in rows})}")
    for p, name in enumerate(names):
        part = [r for r in rows if r[1] == p and not r[5]]
        if part:
            cover, other = [r[3] for r in part], [r[4] for r in part]
            print(f"{name:9} {len(part):5} looks  covered {min(cover):5.1f} to {max(cover):5.1f} %  changed {min(other):5.1f} to "
                  f"{max(other):5.1f} %, mean {sum(other) / len(other):.1f}")


def main():
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        exe = build(work)
        if sys.argv[1] == "--long":
            return long_run(exe, work, float(sys.argv[2]), int(sys.argv[3]) if len(sys.argv) > 3 else 0)
        out = Path(sys.argv[1])
        out.mkdir(parents=True, exist_ok=True)
        for name in sys.argv[2:] or SHOTS:
            said = fw_sim.run_script(exe, work, [*SHOTS[name], f"snap {work / 'p.raw'}", "report"])
            fw_sim.to_png(work / "p.raw", out / f"{name}.png")
            print(name, said.strip())


if __name__ == "__main__":
    main()
