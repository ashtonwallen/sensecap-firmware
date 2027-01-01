"""Diorama's snowman scene on the PC: every round gets its snowman built in good time, with and without snowballs thrown
at it, whatever the dice say. Compiles firmware/diorama.h with clang++; no device."""
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from fw_sim import STUBS  # noqa: E402

FW = Path(__file__).resolve().parents[2] / "firmware"
pytestmark = pytest.mark.skipif(not shutil.which("clang++"), reason="needs clang++")

# Prints, per round: the longest each part took (in frames, 20 a second) and whether the snowman had everything on.
MAIN = r"""
#include "diorama.h"
#include <cstdio>
#include <cstdlib>
using namespace diorama;
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  esphome::fake_ms = 1000;
  unsigned seed = atoi(argv[1]);
  int rounds = atoi(argv[2]), taps = atoi(argv[3]);
  rng_state = 0x1234567u + seed * 7919u;
  build(&panel, 31);
  srand(seed);
  int longest[10] = {}, stuck = 0, heads = 0, parts = 0, was_stuck = -1, was_head = 0;
  for (long f = 0; snowman::round_no < rounds && f < 9000L * rounds; f++) {
    int ph = snowman::phase;
    if (taps && rand() % taps == 0) snowman::tap(rand() % 160, rand() % 160);
    frame(), esphome::fake_ms += 50;
    longest[ph] = std::max(longest[ph], snowman::pt);
    if (snowman::phase == snowman::PARTY) parts = snowman::man.parts;
    if (snowman::ball[0].stuck >= 0 && was_stuck < 0) stuck++;
    was_stuck = snowman::ball[0].stuck;
    bool head = snowman::ball[2].st == snowman::B_HEAD;
    if (head && !was_head) heads++;
    was_head = head;
    for (auto &c : snowman::cr)
      if (!c.inside && !(c.x > -30 && c.x < 190 && c.y > 90 && c.y < 190 && c.z > -3 && c.z < 130)) {
        printf("lost act %d x %f y %f z %f phase %d\n", c.act, c.x, c.y, c.z, ph);
        return 2;
      }
  }
  printf("%d %d %d %d", snowman::round_no, parts, stuck, heads);
  for (int v : longest) printf(" %d", v);
  printf("\n");
}
"""
# MORNING, ROLL1, ROLL2, LIFT2, LIFT3, DRESS, FACE, PARTY, BEDTIME, NIGHT: well under the scene's own cut-offs, so
# none of them was ended by running out of time.
LIMIT = [520, 2600, 2200, 520, 700, 1000, 1000, 340, 800, 510]


@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    d = tmp_path_factory.mktemp("snowman")
    stubs = dict(STUBS)
    stubs["esp_heap_caps.h"] += "inline void heap_caps_free(void *p) { free(p); }\n"
    for name, body in stubs.items():
        (d / name).parent.mkdir(parents=True, exist_ok=True)
        (d / name).write_text(body, encoding="utf-8")
    (d / "main.cpp").write_text(MAIN, encoding="utf-8")
    exe = d / "sim.exe"
    r = subprocess.run(["clang++", "-std=c++17", "-O1", "-w", f"-I{d}", f"-I{FW}", str(d / "main.cpp"), "-o", str(exe)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr[-3000:]
    return exe


def test_every_round_builds_a_snowman(sim):
    jobs = [(seed, 7, taps) for seed in range(6) for taps in (0, 60)]

    def one(job):
        r = subprocess.run([str(sim), *map(str, job)], capture_output=True, text=True, timeout=300)
        return job, r.returncode, r.stdout.strip()

    stuck = heads = 0
    with ThreadPoolExecutor(4) as pool:
        for job, code, out in pool.map(one, jobs):
            assert code == 0, (job, out)
            rounds, parts, s, h, *longest = map(int, out.split())
            assert rounds == 7 and parts == 2047, (job, out)
            over = [(i, v) for i, (v, top) in enumerate(zip(longest, LIMIT)) if v > top]
            assert not over, (job, over, longest)
            stuck, heads = stuck + s, heads + h
    assert stuck > 20 and heads > 20  # the two jokes turn up
