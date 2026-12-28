"""Ink Tank (firmware/inktank.h): every preset that runs by itself stays in motion and in bounds for minutes, ink
that is carried around still water stays put, dragging stirs, taps and the preset page do what the guide says, and
marbling's quick maths agrees with the plain formula. Compiled on the PC with clang++ (skipped without it)."""
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

HARNESS = r"""
#include "inktank.h"
#include <cstdio>
#include <cstdlib>
using namespace inktank;
static void run(int ms) { for (int t = 0; t < ms; t += 33) { frame(); esphome::fake_ms += 33; } }
static void press(int x, int y, int ms) { px::touch_down(x, y); run(ms); px::touch_up(); run(70); }
static uint64_t ink_sum() {
  uint64_t n = 0;
  for (int i = 0; i < D * D; i++) { uint32_t v = pic[latest][i]; n += (v >> 20) + (v >> 10 & 1023) + (v & 1023); }
  return n;
}
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  esphome::fake_ms = 1000;
  px::begin(&panel);
  init();
  std::string what = argv[1];
  if (what == "run") {  // slowest and fastest second of three minutes, and whether the picture keeps changing
    preset = atoi(argv[2]);
    start_preset();
    run(20000);
    float lo = 1e9, hi = 0;
    int still = 0;
    for (int s = 0; s < 160; s++) {
      static uint32_t before[D * D];
      memcpy(before, pic[latest], sizeof before);
      run(1000);
      int changed = 0;
      for (int i = 0; i < D * D; i++) changed += before[i] != pic[latest][i];
      still += changed < 500;
      float e = 0;
      for (int i = 0; i < N * N; i++) e = std::max(e, fabsf(U[i]) + fabsf(V[i]));
      if (e != e) e = 1e9;
      lo = std::min(lo, e), hi = std::max(hi, e);
    }
    printf("%f %f %d", lo, hi, still);
  } else if (what == "still") {  // without flow or fade nothing moves
    preset = STIR;
    clear_fluid();
    splat(120, 120, 20, inks[0], 1);
    uint32_t *a = (uint32_t *) malloc(BUF_BYTES);
    memcpy(a, pic[latest], BUF_BYTES);
    for (int i = 0; i < 200; i++) advect_ink(0, nullptr);
    printf("%d", memcmp(a, pic[latest], BUF_BYTES));
  } else if (what == "drift") {  // a slow even current carries a spot the right distance, and keeps its ink
    preset = STIR;
    clear_fluid();
    splat(80, 120, 20, inks[0], 1);
    uint64_t n0 = ink_sum();
    for (int i = 0; i < N * N; i++) U[i] = 0.02f;  // 0.06 ink cells a step
    for (int i = 0; i < 1000; i++) advect_ink(0, nullptr);
    double m = 0, mx = 0, my = 0;
    for (int i = 0; i < D * D; i++) { double v = pic[latest][i] >> 20; m += v, mx += v * (i % D), my += v * (i / D); }
    printf("%f %f %f", mx / m, my / m, (double) ink_sum() / n0);
  } else if (what == "ripple") {  // share of the flow that is ripples two cells long, as stirred water comes to rest
    preset = STIR;
    start_preset();
    clear_fluid();
    for (int k = 0; k < 6; k++) {
      px::touch_down(100, 80 + k * 60);
      for (int x = 100; x < 380; x += 20) { px::touch_move(x, 80 + k * 60 + (x / 40 % 2) * 30); run(33); }
      px::touch_up();
      run(100);
    }
    run(30000);
    double r = 0, e = 0;
    for (int y = 3; y < N - 3; y++)
      for (int x = 3; x < N - 3; x++) {
        int i = y * N + x;
        float a = U[i] * 2 - U[i - 1] - U[i + 1], b = V[i] * 2 - V[i - N] - V[i + N];
        float c = U[i] * 2 - U[i - N] - U[i + N], d = V[i] * 2 - V[i - 1] - V[i + 1];
        r += a * a + b * b + c * c + d * d, e += 16 * (U[i] * U[i] + V[i] * V[i]);
      }
    printf("%f", r / e);
  } else if (what == "touch") {
    preset = STIR;
    start_preset();
    clear_fluid();
    run(100);
    uint64_t a = ink_sum();
    press(240, 240, 100);  // tap
    uint64_t b = ink_sum();
    px::touch_down(100, 100);
    for (int x = 100; x < 300; x += 15) { px::touch_move(x, 100); run(33); }
    float speed = 0;
    for (int i = 0; i < N * N; i++) speed = std::max(speed, U[i]);
    px::touch_up();
    run(70);
    uint64_t c = ink_sum();
    int ink = next_ink;
    px::touch_down(300, 300); run(33); px::touch_move(340, 300); run(66); px::touch_up(); run(70);  // a short drag
    int one = (next_ink - ink + NINK) % NINK;  // takes one new ink, not a drop as well
    press(240, 240, 900);  // hold
    int opened = menu;
    press(88 + 152, 84 + 160, 100);  // CONVECTION
    int p = preset, closed = !menu;
    press(240, 240, 900);
    press(58 + 3 * 91, 340, 100);  // PAPER
    press(60 + 2 * 114, 440, 100);  // 5 MIN
    printf("%d %d %f %d %d %d %d %d %d %d", b > a, c > b, speed, one, opened, p, closed, pal, shuffle, (int) menu);
    press(240, 20, 900);  // hold closes it
    run(5 * 60000 + 2000);
    printf(" %d %d", preset != p && preset != STIR, (int) menu);
  } else if (what == "marble") {  // worst error of the quick maths against the plain formula, in pixels
    float worst = 0;
    Op d = make_drop(200, 220, 60, 1), k = make_comb(30, 50, 80, 8, false);
    k.per = 1 / k.gap;
    for (int j = 0; j < 480; j += 3)
      for (int i = 0; i < 480; i += 3) {
        float x = i, y = j, dx = i - 200, dy = j - 220, d2 = dx * dx + dy * dy;
        int c = undo<OP_DROP>(d, 1, x, y);
        if ((d2 <= 3600) != (c == 1)) worst = 99;
        if (c < 0) {
          float s = sqrtf(1 - 3600 / d2), e = hypotf(x - (200 + dx * s), y - (220 + dy * s));
          if (s > 0.15f) worst = std::max(worst, e);
        }
        x = i, y = j;
        undo<OP_COMB>(k, 1, x, y);
        float p = ((i - k.x) * k.dy - (j - k.y) * k.dx) / 50, t = fabsf(p - roundf(p)) * 50, z = 80 * 8 / (8 + t);
        worst = std::max(worst, hypotf(x - (i - z * k.dx), y - (j - z * k.dy)));
      }
    preset = MARBLING;
    start_preset();
    int most = 0, sheets = 0, was = 0;
    for (int s = 0; s < 500; s++) {
      run(1000);
      most = std::max(most, nops);
      sheets += sheet_done && !was, was = sheet_done;
    }
    int bad = 0;
    const uint8_t *m = (const uint8_t *) pic[latest];
    for (int i = 0; i < M * M; i++) bad += m[i] > NINK;
    printf("%f %d %d %d", worst, most, sheets, bad);
  }
  return 0;
}
"""


@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    work = tmp_path_factory.mktemp("inktank")
    for name, body in fw_sim.STUBS.items():
        p = work / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (work / "t.cpp").write_text(HARNESS, encoding="utf-8")
    exe = work / "t.exe"
    r = subprocess.run(["clang++", "-std=c++17", "-O2", "-w", f"-I{work / 'stubs'}", f"-I{FIRMWARE}",
                        str(work / "t.cpp"), "-o", str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr[-3000:]

    def run(*args):
        out = subprocess.run([str(exe), *map(str, args)], capture_output=True, text=True, timeout=300)
        assert out.returncode == 0, out.stderr
        return [float(v) for v in out.stdout.split()]
    return run


def test_presets_keep_going_by_themselves(sim):
    with ThreadPoolExecutor(4) as pool:
        results = list(pool.map(lambda p: sim("run", p), range(1, 8)))
    for p, (slowest, fastest, still) in enumerate(results, 1):
        assert slowest > 0.05 and fastest < 6 and still == 0, (p, slowest, fastest, still)


def test_ink_stays_put_in_still_water_and_drifts_true(sim):
    assert sim("still") == [0]
    x, y, kept = sim("drift")
    assert abs(x - 140) < 1.5 and abs(y - 120) < 0.5 and abs(kept - 1) < 0.03, (x, y, kept)


def test_resting_water_has_no_ripples(sim):
    assert sim("ripple")[0] < 0.1  # 0.04; 0.76 without the smoothing in confine()


def test_touch_and_preset_page(sim):
    v = sim("touch")
    assert v[:2] == [1, 1] and v[2] > 0.5, v          # a tap and a drag add ink, a drag moves water
    assert v[3:] == [1, 1, 7, 1, 3, 2, 1, 1, 0], v    # see the harness


def test_marbling(sim):
    worst, ops, sheets, bad = sim("marble")
    assert worst < 1.0 and 30 < ops <= 120 and sheets >= 3 and bad == 0, (worst, ops, sheets, bad)
