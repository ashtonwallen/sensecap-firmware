"""Pictures of Famous Storms (firmware/storms.h) run on the PC.
Usage, from companion/:
  uv run python tools/storms_preview.py OUT.png [storm id ...]             four moments of each storm
  uv run python tools/storms_preview.py OUT.png --script "tap 240 200; run 500; snap; ..."   any touches"""
import sys
import tempfile
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402
from storms_list import STORMS  # noqa: E402

IDS = [s.id for s in STORMS]


def go_to(i: int) -> list[str]:
    """Touches that open storm i from the list."""
    return ["hold 240 200", f"tap {100 + i // 8 * 236} {20 + i % 8 * 45}", "run 3300"]


def main():
    out, rest = sys.argv[1], sys.argv[2:]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        exe = fw_sim.compile_sim(work, FIRMWARE, "storms.h", "storms", frame_ms=33, report=True)
        snaps, lines = 0, ["run 3300"]
        if rest and rest[0] == "--script":
            for cmd in rest[1].split(";"):
                cmd = cmd.strip()
                if cmd == "snap":
                    cmd = f"snap {(work / f'{snaps}.raw').as_posix()}"
                    snaps += 1
                lines.append(cmd)
            cols = min(4, snaps)
        else:
            cols = 4
            for i in [IDS.index(a) for a in rest] or range(len(IDS)):
                lines += go_to(i)
                for k in (0.3, 0.5, 0.66, 0.85):
                    x = 56 + round(411 * k)      # drag the timeline there, then let the streams fill in
                    lines += [f"tap {x} 450", "run 5000", "report", f"snap {(work / f'{snaps}.raw').as_posix()}"]
                    snaps += 1
        print(fw_sim.run_script(exe, work, lines).strip())
        pics = []
        for k in range(snaps):
            fw_sim.to_png(work / f"{k}.raw", work / f"{k}.png")
            pics.append(Image.open(work / f"{k}.png").copy())
    sheet = Image.new("RGB", (cols * 484 - 4, -(-snaps // cols) * 484 - 4), (60, 60, 60))
    for k, im in enumerate(pics):
        sheet.paste(im, (k % cols * 484, k // cols * 484))
    sheet.save(out)


if __name__ == "__main__":
    main()
