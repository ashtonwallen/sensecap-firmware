"""Pictures of the Polar Vortex firmware (firmware/polarvortex.h) run on the PC with real data.
First, from companion/:  uv run python -m sensecap.polarvortex --print --once --dump ../logs/polarvortex_dump.txt
Then:  uv run python tools/polarvortex_preview.py OUTDIR [shot ...]   (no shot: all of them)
--data FILE takes another dump, e.g. the run before the sudden warming of February 2023 (--cycle 2023021000)."""
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, LOGS  # noqa: E402

SHOTS = {
    "now": ["run 9000"],
    "day5": ["tap 382 440", "run 9000"],
    "day9": ["tap 414 440", "run 9000"],
    "day13": ["tap 446 440", "run 9000"],
    "lower": ["tap 240 240", "run 9000"],
    "jet": ["tap 240 240", "tap 240 240", "run 9000"],
    "south": ["hold 240 240", "tap 340 270", "run 9000"],
    "southjet": ["hold 240 240", "tap 340 270", "tap 240 240", "tap 240 240", "run 9000"],
    "menu": ["hold 240 240"],
}


def main():
    args, data = sys.argv[1:], LOGS / "polarvortex_dump.txt"
    if "--data" in args:
        i = args.index("--data")
        data, args = Path(args[i + 1]), args[:i] + args[i + 2:]
    out = Path(args[0])
    out.mkdir(parents=True, exist_ok=True)
    text = data.read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        (work / "data.txt").write_text(text, encoding="utf-8", newline="\n")
        exe = fw_sim.compile_sim(work, FIRMWARE, "polarvortex.h", "polarvortex", frame_ms=40, report=True)
        for name in args[1:] or list(SHOTS) + ["waiting"]:
            first = [] if name == "waiting" else [f"msg {work / 'data.txt'}"]
            steps = ["run 1500"] if name == "waiting" else SHOTS[name]
            text = fw_sim.run_script(exe, work, [*first, "run 200", *steps, f"snap {work / 'p.raw'}", "report"])
            fw_sim.to_png(work / "p.raw", out / f"{name}.png")
            print(name, text.strip())


if __name__ == "__main__":
    main()
