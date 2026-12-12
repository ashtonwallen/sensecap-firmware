"""Preview PNGs of a picture firmware built on picture.h (herbarium, plates, noaaphotos, ...): runs firmware/<id>.h on
the PC (see fw_sim.py) with a message stream saved by the companion, goes to the chosen pictures through the picker
the way a finger would, and saves the picture, its caption card, the groups page and a group's page.

First save a stream:  uv run python -m sensecap.<id> --once --save ../logs/previews/<id>
Then:                 uv run python tools/picture_preview.py <id> [--slots 0 13 26] [--stream FILE] [--out DIR]
"""
import argparse
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, LOGS  # noqa: E402


def cell(k: int) -> str:
    """Centre of picker cell k (two columns of 240 x 60, fourteen to a page)."""
    k %= 14
    return f"{(k % 2) * 240 + 120} {(k // 2) * 60 + 30}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("id")
    ap.add_argument("--slots", type=int, nargs="*", default=None, help="slots to show (default: each group's first)")
    ap.add_argument("--stream")
    ap.add_argument("--out")
    a = ap.parse_args()
    stream = Path(a.stream or LOGS / "previews" / a.id / f"{a.id}.txt")
    out = Path(a.out or LOGS / "previews" / a.id)
    out.mkdir(parents=True, exist_ok=True)
    msgs = stream.read_text(encoding="ascii").split("\n====\n")
    meta, chunks = msgs[0], msgs[1:]
    groups = [ln.split("\t") for ln in meta.split("\n") if ln.startswith("g\t")]
    groups = [(int(g[1]), int(g[2]), int(g[3])) for g in groups]
    have = sorted({int(c.split("\t", 2)[1]) for c in chunks})
    slots = a.slots if a.slots is not None else [f for _, f, n in groups if f in have]
    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        exe = fw_sim.compile_sim(work, FIRMWARE, f"{a.id}.h", a.id)
        lines, k = [], 0

        def send(text):
            nonlocal k
            p = work / f"m{k}.txt"
            p.write_bytes(text.encode("ascii"))
            lines.append(f"msg {p}")
            k += 1

        send(meta)
        snaps = []
        for s in slots:
            for c in chunks:
                if c.split("\t", 2)[1] == str(s):
                    send(c)
            gi, first = next(((gi, f) for gi, f, n in groups if f <= s < f + n), (None, 0))
            if gi is not None:   # hold for the groups page, tap the group, tap the picture
                lines += ["hold 240 200", "run 300", f"tap {cell(gi)}", "run 300", f"tap {cell(s - first)}"]
            lines += ["run 800", f"snap {work / f'pic_{s}.raw'}", "tap 240 200", "run 300",
                      f"snap {work / f'card_{s}.raw'}", "tap 240 200", "run 300"]
            snaps += [f"pic_{s}", f"card_{s}"]
        if groups:
            lines += ["hold 240 200", "run 300", f"snap {work / 'groups.raw'}", "swipe 240 100 240 300", "run 300",
                      "swipe 240 300 240 100", "run 300", f"snap {work / 'group_list.raw'}"]
            snaps += ["groups", "group_list"]
        fw_sim.run_script(exe, work, lines)
        for name in snaps:
            fw_sim.to_png(work / f"{name}.raw", out / f"screen_{name}.png")
            print("wrote", out / f"screen_{name}.png")


if __name__ == "__main__":
    main()
