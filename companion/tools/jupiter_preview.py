"""Pictures of Jupiter (firmware/jupiter.h) run on the PC.
Usage, from companion/:
  uv run python tools/jupiter_preview.py OUT.png                      every view, the facts and the menu
  uv run python tools/jupiter_preview.py OUT.png --script "hold 240 200; tap 90 110; run 9000; snap; ..."
The map and winds themselves are made by jupiter_pack.py."""
import io
import os
import re
import sys
import tempfile
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402


def write_raw(path: Path):
    """The two maps as the chip has them once its decoder has run."""
    index = (FIRMWARE / "jupiter_data.h").read_text(encoding="utf-8")
    blob, out = (FIRMWARE / "jupiter/jupiter.bin").read_bytes(), b""
    for name in ("MID", "FULL"):
        at, size = map(int, re.search(rf"{name}_AT = (\d+), {name}_LEN = (\d+)", index).groups())
        out += Image.open(io.BytesIO(blob[at:at + size])).convert("L").tobytes()
    path.write_bytes(out)


def view(i: int) -> list[str]:
    """Touches that open view i from the menu."""
    return ["hold 240 200", f"tap {90 + i % 3 * 152} {110 + i // 3 * 66}"]


def run(work: Path, commands: list[str], frame_ms: int = 33) -> tuple[list[Image.Image], str]:
    write_raw(work / "maps.raw")
    os.environ["JUPITER_RAW"] = str(work / "maps.raw")
    exe = fw_sim.compile_sim(work, FIRMWARE, "jupiter.h", "jupiter", frame_ms=frame_ms, report=True)
    lines, n = [], 0
    for c in commands:
        if c == "snap":
            c, n = f"snap {(work / f'{n}.raw').as_posix()}", n + 1
        lines.append(c)
    said, pics = fw_sim.run_script(exe, work, lines), []
    for k in range(n):
        fw_sim.to_png(work / f"{k}.raw", work / f"{k}.png")
        pics.append(Image.open(work / f"{k}.png").copy())
    return pics, said


def main():
    out, rest = sys.argv[1], sys.argv[2:]
    if rest and rest[0] == "--script":
        commands = [c.strip() for c in rest[1].split(";") if c.strip()]
    else:
        commands = ["run 12000", "snap"]
        for i in range(6):
            commands += [*view(i), "run 3000", "snap", "tap 240 240", "run 500", "snap", "tap 240 240"]
        commands += ["hold 240 200", "snap"]
    with tempfile.TemporaryDirectory() as tmp:
        pics, said = run(Path(tmp), commands)
    print(said.strip())
    cols = min(4, len(pics))
    sheet = Image.new("RGB", (cols * 484 - 4, -(-len(pics) // cols) * 484 - 4), (60, 60, 60))
    for k, im in enumerate(pics):
        sheet.paste(im, (k % cols * 484, k // cols * 484))
    sheet.save(out)


if __name__ == "__main__":
    main()
