"""Preview PNGs of the Museum firmware (firmware/museum.h on the PC, see fw_sim.py): a painting from a saved message
stream, the settings page, and the page after choosing 5 MIN; prints the View report with the interval.

First save a stream:  uv run python -m sensecap.museum --once --save ../logs/previews/museum
Then:                 uv run python tools/museum_preview.py [--stream ../logs/previews/museum/museum.txt]
"""
import argparse
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, LOGS  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--stream", default=str(LOGS / "previews" / "museum" / "museum.txt"))
    ap.add_argument("--out", default=str(LOGS / "previews"))
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    msgs = Path(a.stream).read_text(encoding="ascii").split("\n====\n")
    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        exe = fw_sim.compile_sim(work, FIRMWARE, "museum.h", "museum", report=True)
        lines = []
        for k, m in enumerate(msgs):
            p = work / f"m{k}.txt"
            p.write_bytes(m.encode("ascii"))
            lines.append(f"msg {p}")
        shots = {"museum_picture": None, "museum_settings": None, "museum_settings_5min": None,
                 "museum_back": None}
        lines += ["run 500", f"snap {work / 'museum_picture.raw'}", "report",
                  "hold 240 200", "run 300", f"snap {work / 'museum_settings.raw'}",
                  "tap 120 150", "run 300", f"snap {work / 'museum_settings_5min.raw'}", "report",
                  "tap 120 450", "run 500", f"snap {work / 'museum_back.raw'}", "report"]
        print(fw_sim.run_script(exe, work, lines), end="")
        for name in shots:
            fw_sim.to_png(work / f"{name}.raw", out / f"{name}.png")
            print("wrote", out / f"{name}.png")


if __name__ == "__main__":
    main()
