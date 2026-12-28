"""Contact sheet of Ink Tank (firmware/inktank.h) run on the PC: one row per preset, a picture every so often.
Usage, from companion/:  uv run python tools/inktank_preview.py OUT.png [colours 0-4] [preset ...]"""
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

TIMES = [4000, 16000, 30000, 50000]  # ms apart


def main():
    out, pal = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 0
    presets = [int(a) for a in sys.argv[3:]] or list(range(9))
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        exe = fw_sim.compile_sim(work, FIRMWARE, "inktank.h", "inktank", frame_ms=33, report=True)

        def one(p):
            d = work / str(p)
            d.mkdir()
            lines = ["hold 240 240", f"tap {58 + pal * 91} 340", f"tap {88 + p % 3 * 152} {84 + p // 3 * 80}"]
            for k, ms in enumerate(TIMES):
                lines += [f"run {ms}", f"snap {d / f'{k}.raw'}", "report"]
            text = fw_sim.run_script(exe, d, lines)
            for k in range(len(TIMES)):
                fw_sim.to_png(d / f"{k}.raw", d / f"{k}.png")
            return text, [Image.open(d / f"{k}.png").copy() for k in range(len(TIMES))]

        with ThreadPoolExecutor(5) as pool:
            rows = list(pool.map(one, presets))
    sheet = Image.new("RGB", (len(TIMES) * 300, len(rows) * 300))
    for j, (text, pics) in enumerate(rows):
        print(text.strip())
        for i, im in enumerate(pics):
            sheet.paste(im.resize((298, 298), Image.LANCZOS), (i * 300, j * 300))
    sheet.save(out)


if __name__ == "__main__":
    main()
