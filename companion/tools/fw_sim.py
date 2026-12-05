"""Runs a pixels.h firmware's header on the PC for preview PNGs: compiles <name>.h with clang++ against small stubs
of the ESPHome and ESP-IDF headers and drives it with a script of messages, touches and snapshots.

Used by museum_preview.py, trailcam_preview.py and planes_preview.py. Script lines (one command each):
  msg PATH          the file's text goes to <ns>::update()
  run MS            frames for MS milliseconds of fake time (FRAME_MS apart)
  tap X Y | hold X Y | swipe X0 Y0 X1 Y1
  snap PATH         the frame buffer (480 x 480 RGB565) to PATH
  report            prints <ns>::report() when the firmware has one (REPORT defined)
Needs clang++ (LLVM) on PATH."""
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image

STUBS = {
    "esp_heap_caps.h": """#pragma once
#include <cstdlib>
#define MALLOC_CAP_SPIRAM 1
inline void *heap_caps_malloc(size_t n, int) { return calloc(1, n); }
""",
    "esp_random.h": """#pragma once
#include <cstdint>
inline uint32_t esp_random() { return 12345u; }
""",
    "esphome/core/hal.h": """#pragma once
#include <cstdint>
namespace esphome {
inline uint32_t fake_ms = 0;
inline uint32_t millis() { return fake_ms; }
inline uint32_t micros() { return fake_ms * 1000u; }
}
""",
    "esphome/core/log.h": """#pragma once
#define ESP_LOGI(...) ((void) 0)
#define ESP_LOGW(...) ((void) 0)
""",
    "esphome/core/preferences.h": """#pragma once
#include <cstdint>
namespace esphome {
struct ESPPreferenceObject {
  template <class T> bool save(const T *) { return true; }
  template <class T> bool load(T *) { return false; }
};
struct Prefs {
  template <class T> ESPPreferenceObject make_preference(uint32_t, bool = false) { return {}; }
};
inline Prefs *global_preferences = new Prefs();
}
""",
    "esphome/components/display/display.h": """#pragma once
#include <cstdint>
namespace esphome { namespace display {
enum ColorBitness { COLOR_BITNESS_565 };
class Display { public: void draw_pixels_at(int, int, int, int, const uint8_t *, ColorBitness, bool) {} };
} }
""",
}

MAIN = r"""
#include "%(header)s"
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
static void run(double ms) {
  for (double t = 0; t < ms; t += %(frame)d) { %(ns)s::frame(); esphome::fake_ms += %(frame)d; }
}
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  esphome::fake_ms = 1000;
  px::begin(&panel);
  %(ns)s::init();
  std::ifstream sc(argv[1]);
  std::string cmd;
  while (sc >> cmd) {
    if (cmd == "msg") {
      std::string p; sc >> p;
      std::ifstream f(p, std::ios::binary); std::stringstream ss; ss << f.rdbuf();
      %(ns)s::update(ss.str());
    } else if (cmd == "run") { double ms; sc >> ms; run(ms); }
    else if (cmd == "tap") { int x, y; sc >> x >> y; px::touch_down(x, y); run(100); px::touch_up(); run(200); }
    else if (cmd == "hold") { int x, y; sc >> x >> y; px::touch_down(x, y); run(900); px::touch_up(); run(200); }
    else if (cmd == "swipe") {
      int x0, y0, x1, y1; sc >> x0 >> y0 >> x1 >> y1;
      px::touch_down(x0, y0); run(60); px::touch_move(x1, y1); run(60); px::touch_up(); run(200);
    } else if (cmd == "snap") {
      std::string p; sc >> p;
      FILE *o = fopen(p.c_str(), "wb"); fwrite(px::buf, 2, 480 * 480, o); fclose(o);
    } else if (cmd == "report") {
#ifdef REPORT
      printf("report: %%s\n", %(ns)s::report().c_str());
#endif
    }
  }
  return 0;
}
"""


def compile_sim(work: Path, firmware: Path, header: str, ns: str, frame_ms: int = 100, report: bool = False) -> Path:
    for name, body in STUBS.items():
        p = work / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (work / "main.cpp").write_text(MAIN % {"header": header, "ns": ns, "frame": frame_ms}, encoding="utf-8")
    exe = work / "sim.exe"
    cmd = ["clang++", "-std=c++17", "-O1", "-w", f"-I{work / 'stubs'}", f"-I{firmware}", str(work / "main.cpp"),
           "-o", str(exe)] + (["-DREPORT"] if report else [])
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        print(r.stdout[-4000:], r.stderr[-4000:])
        raise SystemExit("compile failed")
    return exe


def run_script(exe: Path, work: Path, lines: list[str]) -> str:
    sc = work / "script.txt"
    sc.write_text("\n".join(lines) + "\n", encoding="utf-8")
    r = subprocess.run([str(exe), str(sc)], capture_output=True, text=True, timeout=600)
    if r.returncode:
        raise SystemExit(f"sim failed: {r.returncode} {r.stderr[-2000:]}")
    return r.stdout


def to_png(raw: Path, png: Path):
    a = np.fromfile(raw, dtype=np.uint16).reshape(480, 480)
    r = ((a >> 11) & 31) * 255 // 31
    g = ((a >> 5) & 63) * 255 // 63
    b = (a & 31) * 255 // 31
    Image.fromarray(np.stack([r, g, b], -1).astype(np.uint8)).save(png)
