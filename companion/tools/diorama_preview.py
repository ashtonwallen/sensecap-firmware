"""Preview PNGs of Diorama scenes: compiles firmware/diorama.h on the PC (clang++, with fw_sim's ESPHome stubs) and
runs a scene against a fake clock, snapping the 160x160 frame (shown 3x, as on the panel).

  uv run python tools/diorama_preview.py nightsky                 several moments of one scene
  uv run python tools/diorama_preview.py snowman every=6 count=36  one frame every 6 s, 36 of them, on one sheet
  uv run python tools/diorama_preview.py all                      one frame of every scene (a smoke test)
Scenes are picked by name (as in the picker, lower case, spaces dropped) or number. PNGs go to logs/preview/diorama/.
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).parent))
from fw_sim import STUBS  # noqa: E402

import subprocess  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
FW = ROOT / "firmware"
OUT = ROOT / "logs" / "preview" / "diorama"
WORK = ROOT / "logs" / "preview" / "diorama_sim"

MAIN = r"""
#include "diorama.h"
#include <cstdio>
#include <fstream>
#include <string>
static double unix_t = 0; static int tzm = -300;
static void tick_clock() {
  double u = unix_t + (esphome::fake_ms - 1000) / 1000.0;
  double loc = u + tzm * 60.0;
  long days = (long) floor(loc / 86400.0);
  int lm = (int) ((loc - days * 86400.0) / 60.0);
  long z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
  long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  long mp = (5 * doy + 2) / 153; int mo = (int) (mp < 10 ? mp + 3 : mp - 9);
  diorama::hour = lm / 60;
  diorama::set_clock(u, lm, mo);
}
static void run(double ms) {
  for (double t = 0; t < ms; t += 50) {
    if (((esphome::fake_ms / 50) % 40) == 0 && unix_t > 0) tick_clock();
    diorama::frame(); esphome::fake_ms += 50;
  }
}
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  esphome::fake_ms = 1000;
  std::ifstream sc(argv[1]);
  std::string cmd;
  bool built = false;
  while (sc >> cmd) {
    if (cmd == "clock") { sc >> unix_t >> tzm; esphome::fake_ms = 1000; tick_clock(); }
    else if (cmd == "scene") { int m; sc >> m; if (!built) diorama::build(&panel, m), built = true; else diorama::start(m); }
    else if (cmd == "run") { double ms; sc >> ms; run(ms); }
    else if (cmd == "hold") { int x, y; sc >> x >> y; diorama::touch_down(x * 3, y * 3); run(900); diorama::touch_up(); run(100); }
    else if (cmd == "swipe") { int x0, y0, x1, y1; sc >> x0 >> y0 >> x1 >> y1; diorama::touch_down(x0 * 3, y0 * 3); run(50); diorama::touch_move(x1 * 3, y1 * 3); run(50); diorama::touch_up(); run(100); }
    else if (cmd == "tap") { int x, y; sc >> x >> y; diorama::touch_down(x * 3, y * 3); run(100); diorama::touch_up(); run(100); }
    else if (cmd == "snap") {
      std::string p; sc >> p;
      FILE *o = fopen(p.c_str(), "wb"); fwrite(diorama::px, 2, 160 * 160, o); fclose(o);
    }
  }
  return 0;
}
"""


def compile_sim() -> Path:
    stubs = dict(STUBS)
    stubs["esp_heap_caps.h"] += "inline void heap_caps_free(void *p) { free(p); }\n"
    for name, body in stubs.items():
        p = WORK / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (WORK / "main.cpp").write_text(MAIN, encoding="utf-8")
    exe = WORK / "sim.exe"
    sources = [*FW.glob("dio*.h"), Path(__file__), Path(__file__).with_name("fw_sim.py")]
    if exe.exists() and exe.stat().st_mtime > max(p.stat().st_mtime for p in sources):
        return exe
    cmd = ["clang++", "-std=c++17", "-O2", "-w", f"-I{WORK / 'stubs'}", f"-I{FW}", str(WORK / "main.cpp"), "-o", str(exe)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        print(r.stdout[-4000:], r.stderr[-6000:])
        raise SystemExit("compile failed")
    return exe


def names() -> list[str]:
    src = (FW / "diorama.h").read_text(encoding="utf-8")
    block = src[src.index("static const char *NAMES[]"):]
    block = block[block.index("{") + 1:block.index("}")]
    return [s.strip().strip('"') for s in block.split(",") if s.strip()]


def to_png(raw: Path, png: Path):
    a = np.fromfile(raw, dtype=np.uint16).reshape(160, 160)
    r = ((a >> 11) & 31) * 255 // 31
    g = ((a >> 5) & 63) * 255 // 63
    b = (a & 31) * 255 // 31
    img = Image.fromarray(np.stack([r, g, b], -1).astype(np.uint8)).resize((480, 480), Image.NEAREST)
    img.save(png)
    raw.unlink()


def sheet(pngs: list[Path], out: Path, cols: int = 3):
    ims = [Image.open(p) for p in pngs]
    rows = (len(ims) + cols - 1) // cols
    s = Image.new("RGB", (cols * 484, rows * 484), (40, 40, 40))
    for i, im in enumerate(ims):
        s.paste(im, ((i % cols) * 484, (i // cols) * 484))
    s.save(out)


# Local times to look at for each scene: (label, unix seconds, hours to run first). Portland is UTC-5 in December.
DEC12 = 1797051600  # 2026-12-12 00:00 local (05:00 UTC)
MOMENTS = {
    "default": [("start", DEC12 + 21 * 3600, 0.002, 0), ("mid", DEC12 + 21 * 3600, 0.15, 0), ("late", DEC12 + 21 * 3600, 1.0, 0)],
}


def scene_moments(exe: Path, idx: int, key: str, moments):
    lines, pngs = [], []
    for label, t, hours, ntap in moments:
        raw = WORK / f"{key}_{label}.raw"
        lines += [f"clock {t} -300", f"scene {idx}"]
        for _ in range(ntap):
            lines += ["tap 80 60", "run 200"]
        lines += [f"run {int(hours * 3600000)}"]
        lines += [f"snap {raw}"]
        pngs.append((raw, OUT / f"{key}_{label}.png"))
    sc = WORK / "script.txt"
    sc.write_text("\n".join(lines) + "\n", encoding="utf-8")
    r = subprocess.run([str(exe), str(sc)], capture_output=True, text=True, timeout=3600)
    if r.returncode:
        raise SystemExit(f"sim failed {r.returncode}: {r.stderr[-2000:]}")
    out = []
    for raw, png in pngs:
        to_png(raw, png)
        out.append(png)
    sheet(out, OUT / f"{key}_sheet.png")
    print("\n".join(str(p) for p in out), OUT / f"{key}_sheet.png", sep="\n")


def strip(exe: Path, idx: int, key: str, every: float, count: int, start: float = 0):
    """A time lapse of one scene, left to right, sixteen frames to a sheet."""
    lines, raws = [f"clock {DEC12 + 15 * 3600} -300", f"scene {idx}", f"run {int(start * 1000)}"], []
    for i in range(count):
        raws.append(WORK / f"{key}_{i}.raw")
        lines += [f"run {int(every * 1000)}", f"snap {raws[-1]}"]
    (WORK / "script.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    r = subprocess.run([str(exe), str(WORK / "script.txt")], capture_output=True, text=True, timeout=3600)
    if r.returncode:
        raise SystemExit(f"sim failed {r.returncode}: {r.stderr[-2000:]}")
    for n in range(0, count, 16):
        part = Image.new("RGB", (4 * 404, 4 * 404), (20, 20, 20))
        for i, raw in enumerate(raws[n:n + 16]):
            a = np.fromfile(raw, dtype=np.uint16).reshape(160, 160).astype(int)
            c = np.stack([((a >> 11) & 31) * 255 // 31, ((a >> 5) & 63) * 255 // 63, (a & 31) * 255 // 31], -1).astype(np.uint8)
            part.paste(Image.fromarray(c).resize((400, 400), Image.NEAREST), ((i % 4) * 404, (i // 4) * 404))
            raw.unlink()
        part.save(OUT / f"{key}_strip{n // 16 + 1}.png", compress_level=1)
        print(OUT / f"{key}_strip{n // 16 + 1}.png")


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    WORK.mkdir(parents=True, exist_ok=True)
    exe = compile_sim()
    ns = names()
    keys = [n.lower().replace(" ", "") for n in ns]
    arg = sys.argv[1] if len(sys.argv) > 1 else "all"
    if arg == "all":
        lines, pngs = [f"clock {DEC12 + 15 * 3600} -300"], []
        for i, k in enumerate(keys):
            raw = WORK / f"all_{i}.raw"
            lines += [f"scene {i}", "run 3000", f"snap {raw}"]
            pngs.append((raw, OUT / f"all_{i:02d}_{k}.png"))
        sc = WORK / "script.txt"
        sc.write_text("\n".join(lines) + "\n", encoding="utf-8")
        r = subprocess.run([str(exe), str(sc)], capture_output=True, text=True, timeout=3600)
        if r.returncode:
            raise SystemExit(f"sim failed {r.returncode}: {r.stderr[-2000:]}")
        done = []
        for raw, png in pngs:
            to_png(raw, png)
            done.append(png)
        sheet(done, OUT / "all_sheet.png", cols=6)
        print(OUT / "all_sheet.png")
        return
    idx = int(arg) if arg.isdigit() else keys.index(arg)
    spec = sys.argv[2:]  # optional: label=YYYY-MM-DDTHH:MM@hours[@taps] ... (taps happen before the run)
    moments = MOMENTS["default"]
    if spec and spec[0].startswith("every="):
        opt = dict(x.split("=") for x in spec)
        strip(exe, idx, keys[idx], float(opt["every"]), int(opt.get("count", 24)), float(opt.get("start", 0)))
        return
    if spec:
        import datetime as dt
        moments = []
        for s in spec:
            label, rest = s.split("=")
            when, hours, *ntap = rest.split("@")
            t = dt.datetime.fromisoformat(when).replace(tzinfo=dt.timezone(dt.timedelta(hours=-5)))
            moments.append((label, int(t.timestamp()), float(hours), int(ntap[0]) if ntap else 0))
    scene_moments(exe, idx, keys[idx], moments)


if __name__ == "__main__":
    main()
