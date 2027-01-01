"""Previews Solar Wind (firmware/solarwind.h) on the PC with real or made-up wind.

Usage, from companion/:  uv run python tools/solarwind_preview.py OUT_DIR [NAME ...]
Names: live (the data of `python -m sensecap.solarwind --print --once --dump ../logs/solarwind_feed.txt`), south
(the strongest southward field in that data), storm, calm, empty, pages. Default: all."""
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, LOGS, solarwind as sw  # noqa: E402

FEED = LOGS / "solarwind_feed.txt"


def steady(v, n, t, bx, by, bz, kp, now=None) -> str:
    """A day of one unchanging wind."""
    now = int(now or time.time())
    first, count = now // sw.SLOT - 490, 510
    avg = {k: [v, n, t, bx, by, bz, 40] for k in range(first, first + count)}
    return "\n".join([f"t\t{now}\t-18000", f"s\t{kp * 100}\t{max(0, kp - 4)}\t0\t0\t900", "i\t",
                      f"h\t{first}\t{sw.pack(avg, {k: kp for k in avg}, first, count)}"])


def worst(text: str) -> int:
    """Where on the 24-hour strip the field pointed furthest south (panel x)."""
    now = next(int(ln.split("\t")[1]) for ln in text.splitlines() if ln.startswith("t\t"))
    best = (0, now)
    for ln in text.splitlines():
        if ln.startswith("h\t"):
            _, first, h = ln.split("\t")
            for i in range(len(h) // 28):
                bz = int.from_bytes(bytes.fromhex(h[i * 28 + 20:i * 28 + 24]), "big", signed=True)
                at = (int(first) + i) * sw.SLOT
                if now - 82000 < at < now:
                    best = min(best, (bz, at))
    return 10 + int((best[1] - (now - 86400 + 3600)) * 460 / 86400)


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    names = sys.argv[2:] or ["live", "south", "storm", "calm", "empty", "pages"]
    live = FEED.read_text(encoding="utf-8") if FEED.exists() else steady(430, 5, 9e4, -3, 3, 2, 2)
    texts = {"live": live, "south": live, "pages": live, "storm": steady(820, 24, 6e5, -8, 10, -28, 8),
             "calm": steady(330, 6, 4e4, -3, 2, 3, 1), "empty": ""}
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        exe = fw_sim.compile_sim(work, FIRMWARE, "solarwind.h", "solarwind", frame_ms=40, report=True)
        for name in names:
            d = work / name
            d.mkdir()
            (d / "msg.txt").write_text(texts[name], encoding="utf-8", newline="\n")
            lines, shots = ["run 200"] + ([f"msg {d / 'msg.txt'}"] if texts[name] else []), []

            def snap(tag):
                shots.append(tag)
                lines.extend([f"snap {d / tag}.raw", "report"])
            lines.append("run 14000")
            if name == "south":
                lines += [f"swipe {worst(live)} 450 {worst(live)} 450", "run 2000"]
            snap("whole")
            if name == "pages":
                lines += ["tap 300 250", "run 400"]
                snap("labels")
                lines += ["tap 100 20", "run 200"]
                snap("data")
                lines += ["tap 100 20", "hold 300 250"]
                snap("menu")
            elif name != "empty":
                lines += ["swipe 350 250 150 250", "run 12000"]
                snap("dayside")
                lines += ["swipe 350 250 150 250", "run 12000"]
                snap("tail")
            print(name, fw_sim.run_script(exe, d, lines).strip(), sep="\n")
            for s in shots:
                fw_sim.to_png(d / f"{s}.raw", out / f"{name}_{s}.png")


if __name__ == "__main__":
    main()
