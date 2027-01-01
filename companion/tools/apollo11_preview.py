"""Pictures of Apollo 11 (firmware/apollo11.h) run on the PC.
Usage, from companion/:
  uv run python tools/apollo11_preview.py OUT.png [TIME[/VIEW] ...]     mission times, such as 109:42:30 or 20:00/2
  uv run python tools/apollo11_preview.py OUT.png --script "at 20:00; run 500; snap; tap 240 200; snap; ..."
VIEW is 1 photographs, 2 window, 3 map, 4 flight plan, 5 transcript, 6 spacecraft; without one the firmware picks."""
import io
import os
import re
import sys
import tempfile
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from apollo11_list import s as seconds  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402


def parts() -> tuple[bytes, list[tuple[int, int]]]:
    head = (FIRMWARE / "apollo11_data.h").read_text(encoding="utf-8")
    head = head[head.index("PARTS[]"):]
    return (FIRMWARE / "apollo11/apollo11.bin").read_bytes(), \
        [(int(a), int(b)) for a, b in re.findall(r"\{(\d+), (\d+)\}", head[:head.index("};")])]


def open_pictures(to: Path):
    """The PC build has no JPEG decoder: opens every picture in the packed file beforehand."""
    blob, table = parts()
    for i, (at, size) in enumerate(table):
        if blob[at:at + 2] == b"\xff\xd8":
            (to / f"{i}.rgb").write_bytes(Image.open(io.BytesIO(blob[at:at + size])).convert("RGB").tobytes())


class Sim:
    """Compiles the firmware once; run() takes script lines and returns the reports and the pictures."""

    def __init__(self, work: Path):
        self.work = work
        open_pictures(work)
        os.environ["APOLLO11_RAW"] = work.as_posix()
        self.exe = fw_sim.compile_sim(work, FIRMWARE, "apollo11.h", "apollo11", frame_ms=33, report=True)

    def run(self, cmds: list[str]) -> tuple[list[dict], list[Image.Image]]:
        lines, snaps = [], 0
        for k, c in enumerate(cmds):
            c = c.strip()
            if c.startswith("at ") or c.startswith("view ") or c.startswith("skip "):
                word, x = c.split()
                f = self.work / f"msg{k}.txt"
                f.write_text({"at": "T", "view": "V", "skip": "S"}[word] + " " + str(seconds(x) if word == "at" else x))
                c = f"msg {f.as_posix()}"
            elif c == "snap":
                c = f"snap {(self.work / f'{snaps}.raw').as_posix()}"
                snaps += 1
            lines.append(c)
        out = fw_sim.run_script(self.exe, self.work, lines)
        pics = []
        for k in range(snaps):
            fw_sim.to_png(self.work / f"{k}.raw", self.work / f"{k}.png")
            pics.append(Image.open(self.work / f"{k}.png").copy())
        return [dict(x.split("=", 1) for x in line.split()[1:]) for line in out.splitlines()], pics


def main():
    out, rest = sys.argv[1], sys.argv[2:]
    if rest and rest[0] == "--script":
        cmds = rest[1].split(";")
    else:
        cmds = []
        for a in rest or ["-0:00:20", "0:00:14", "1:20", "20:00", "20:00/3", "102:44:30", "109:42:30", "78:40/2"]:
            t, _, v = a.partition("/")
            cmds += [f"at {t}", f"view {v or 0}", "run 400", "report", "snap"]
    with tempfile.TemporaryDirectory() as tmp:
        reports, pics = Sim(Path(tmp)).run(cmds)
    for r in reports:
        print(r)
    cols = min(4, len(pics))
    sheet = Image.new("RGB", (cols * 484 - 4, -(-len(pics) // cols) * 484 - 4), (60, 60, 60))
    for k, im in enumerate(pics):
        sheet.paste(im, (k % cols * 484, k // cols * 484))
    sheet.save(out)


if __name__ == "__main__":
    main()
