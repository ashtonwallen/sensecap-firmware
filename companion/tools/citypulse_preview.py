"""Runs firmware/citypulse.h on the PC with real messages and snaps PNGs of the screen.

  uv run python tools/citypulse_preview.py OUT_DIR --view 0 --do "data; run 1500; snap intro; run 20000; snap live"
Commands: data (send the messages), msg FILE (send others), run MS, snap NAME, tap X Y, tapcar (tap the vehicle nearest
the middle), hold X Y, swipe X0 Y0 X1 Y1, drag X0 Y X1 MS, loop 0-3, tour 0/1, step MS (time between frames), state.
Without --messages it works them out from the history on disk (--history: another folder). --ago S pretends that the
recording ends S seconds from now, so that its end plays as the live picture. Needs clang++ on PATH."""
import argparse
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path[:0] = [str(Path(__file__).parent), str(Path(__file__).parents[1])]
import fw_sim  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402
from sensecap.citypulse import HISTORY  # noqa: E402

MAIN = r"""
#include "citypulse.h"
#include <fstream>
#include <iostream>
uint16_t citypulse::sim_screen[480 * 480];
using namespace citypulse;
static int step_ms = 40;
static void run(double ms) { for (double t = 0; t < ms; t += step_ms) { frame(); esphome::fake_ms += step_ms; } }
static void feed(const char *path) {
  std::ifstream f(path, std::ios::binary);
  std::string line, msg;
  while (std::getline(f, line)) {
    if (line == "====") { update(msg.c_str(), msg.size()); msg.clear(); }
    else msg += (msg.empty() ? "" : "\n") + line;
  }
  if (!msg.empty()) update(msg.c_str(), msg.size());
}
static void tap(int x, int y) { px::touch_down(x, y); run(80); px::touch_up(); run(80); }
int main(int argc, char **argv) {
  esphome::fake_ms = 1000;
  init();
  set_view(atoi(argv[1]));
  std::string cmd;
  while (std::cin >> cmd) {
    if (cmd == "data") feed(argv[2]);
    else if (cmd == "msg") { std::string p; std::cin >> p; feed(p.c_str()); }
    else if (cmd == "run") { double ms; std::cin >> ms; run(ms); }
    else if (cmd == "tap") { int x, y; std::cin >> x >> y; tap(x, y); }
    else if (cmd == "tapcar") {
      int best = -1, bd = 1 << 30;
      for (int i = 0; i < n_walkers; i++) {
        const int dx = walkers[i].lx / 16 - 240, dy = walkers[i].ly / 16 - 220;
        if (walkers[i].on == 1 && dx * dx + dy * dy < bd) bd = dx * dx + dy * dy, best = i;
      }
      if (best >= 0) tap(walkers[best].lx / 16, walkers[best].ly / 16);
    }
    else if (cmd == "hold") { int x, y; std::cin >> x >> y; px::touch_down(x, y); run(900); px::touch_up(); run(80); }
    else if (cmd == "swipe") { int a, b, c, d; std::cin >> a >> b >> c >> d; px::touch_down(a, b); run(80); px::touch_move(c, d); px::touch_up(); run(80); }
    else if (cmd == "drag") {
      int a, y, c, ms; std::cin >> a >> y >> c >> ms; px::touch_down(a, y);
      for (int t = 0; t < ms; t += 40) { px::touch_move(a + (c - a) * t / ms, y); run(40); }
      px::touch_up(); run(40);
    }
    else if (cmd == "loop") std::cin >> loop;
    else if (cmd == "tour") { int t; std::cin >> t; tour = t; }
    else if (cmd == "step") std::cin >> step_ms;
    else if (cmd == "state") {
      static const char *P[] = {"WAIT", "INTRO", "NOW", "LOOP", "CUT"};
      printf("%s %s at %.0f (%.0f s ago), %zu chunks, %d paths, exposure %.2f, report %s\n", PLACES[view].name, P[phase], cur,
             clock_base ? unix_now() - cur : 0.0, chunks.size(), n_walkers, exposure, report().c_str());
    } else if (cmd == "snap") {
      std::string p; std::cin >> p;
      FILE *o = fopen(p.c_str(), "wb"); fwrite(menu ? px::buf : sim_screen, 2, 480 * 480, o); fclose(o);
    }
  }
}
"""


def build(work: Path, source: str = MAIN, name: str = "sim") -> Path:
    for stub, body in fw_sim.STUBS.items():
        p = work / "stubs" / stub
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (work / f"{name}.cpp").write_text(source, encoding="utf-8")
    exe = work / f"{name}.exe"
    r = subprocess.run(["clang++", "-std=c++17", "-O2", "-w", f"-I{work / 'stubs'}", f"-I{FIRMWARE}",
                        str(work / f"{name}.cpp"), "-o", str(exe)], capture_output=True, text=True)
    if r.returncode:
        raise SystemExit("compile failed\n" + r.stderr[-4000:])
    return exe


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out", type=Path)
    ap.add_argument("--view", type=int, default=0)
    ap.add_argument("--hours", type=float, default=24)
    ap.add_argument("--messages", type=Path)
    ap.add_argument("--history", default=str(HISTORY))
    ap.add_argument("--ago", type=float)
    ap.add_argument("--do", default="data; run 20000; snap live; state")
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    msgs = a.messages
    if not msgs:
        msgs = a.out / f"messages_{a.view}.txt"
        subprocess.run([sys.executable, "-m", "sensecap.citypulse", "--print", "--once", "--no-fetch", "--view", str(a.view),
                        "--hours", str(a.hours), "--history", a.history, "--dump", str(msgs)]
                       + (["--ago", str(a.ago)] if a.ago is not None else []), check=True, cwd=Path(__file__).parents[1])
    exe = build(a.out)
    snaps, script = [], []
    for c in a.do.split(";"):
        c = c.strip()
        if c.startswith("snap "):
            raw = a.out / (c[5:].strip() + ".raw")
            snaps.append(raw)
            c = f"snap {raw.as_posix()}"
        script.append(c)
    r = subprocess.run([str(exe), str(a.view), str(msgs)], input="\n".join(script) + "\n", capture_output=True, text=True, timeout=600)
    print(r.stdout, r.stderr[-1000:], "" if r.returncode == 0 else f"exit {r.returncode}")
    for raw in snaps:
        if raw.exists():
            v = np.fromfile(raw, np.uint16).reshape(480, 480).astype(int)
            rgb = np.stack([(v >> 11) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31], -1)
            Image.fromarray(rgb.astype(np.uint8)).save(raw.with_suffix(".png"))
            raw.unlink()


if __name__ == "__main__":
    main()
