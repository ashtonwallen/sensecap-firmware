"""Lenia Creatures (firmware/lenia.h, lenia_seeds.h): the firmware's FFT step agrees with a plain numpy Lenia step,
Orbium glides and keeps its shape for thousands of steps, every embedded species stays alive, and the evolve mode
keeps four arenas going with births, deaths and a ranking. Compiled on the PC with clang++ (skipped without it)."""
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fw_sim  # noqa: E402
import lenia_seeds  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

HARNESS = r"""
#include "lenia.h"
#include <cstdio>
using namespace lenia;
static_assert(sizeof(EvoSave) < 1024, "evolve save too big for a preference");
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  px::begin(&panel);
  init();
  std::string what = argv[1];
  if (what == "step") {  // one step of a random field under Orbium's rule, before and after
    gal = 0;
    gallery_start();
    for (int i = 0; i < 128 * 128; i++) G.A[i] = px::frand() < 0.3f ? px::frand() : 0;
    FILE *f = fopen(argv[2], "wb");
    fwrite(G.A, 4, 128 * 128, f);
    step(G);
    fwrite(G.A, 4, 128 * 128, f);
    fclose(f);
  } else if (what == "species") {  // each species alone for 3000 steps
    for (int sp = 0; sp < NSPECIES; sp++) {
      gal = sp;
      gallery_start();
      float m0 = G.mass, lo = 1e9, hi = 0;
      for (int i = 0; i < 3000; i++) {
        g_step();
        if (i > 200) lo = std::min(lo, G.mass), hi = std::max(hi, G.mass);
      }
      printf("%s %f %f %f %f %f\n", SPECIES[sp].name, m0, lo, hi, g_travel, SPECIES[sp].mass);
    }
  } else if (what == "orbium") {  // 10000 steps
    gal = 0;
    gallery_start();
    float lo = 1e9, hi = 0;
    for (int i = 0; i < 10000; i++) {
      g_step();
      lo = std::min(lo, G.mass), hi = std::max(hi, G.mass);
    }
    printf("%f %f %f\n", lo, hi, g_travel);
  } else if (what == "evolve") {
    mode = EVOLVE;
    int min_alive = 4;
    for (int i = 0; i < 30000; i++) {
      evo_step();
      int alive = 0;
      for (int k = 0; k < NAR; k++) alive += AR[k].v.cause == LIVING && AR[k].w.mass > 2;
      min_alive = std::min(min_alive, alive);
    }
    uint8_t letters = 0;
    for (int k = 0; k < NAR; k++) letters = std::max(letters, AR[k].v.letter);
    int gen = 0;
    for (int k = 0; k < NAR; k++) gen = std::max(gen, (int) AR[k].v.gen);
    for (int i = 0; i < nhall; i++) gen = std::max(gen, (int) hall[i].gen);
    printf("%u %u %d %d %u %d %d\n", (unsigned) births, (unsigned) deaths, min_alive, nhall,
           (unsigned) (nhall ? hall[0].age : 0), gen, (int) (nhall > 1 && hall[0].age >= hall[1].age));
  }
  return 0;
}
"""


@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    work = tmp_path_factory.mktemp("lenia")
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
        out = subprocess.run([str(exe), *map(str, args)], capture_output=True, text=True, timeout=600)
        assert out.returncode == 0, out.stderr
        return out.stdout
    run.work = work
    return run


def test_seed_header_matches_chan_parameters():
    stored = lenia_seeds.stored()
    assert stored, "no species in lenia_seeds.h"
    table = {sp[1]: sp for sp in lenia_seeds.SPECIES}  # by code
    for sp, cells in stored:
        ref = table[sp[1]]
        assert sp[2:4] == ref[2:4] and abs(sp[5] - ref[5]) < 1e-9 and abs(sp[6] - ref[6]) < 1e-9
        assert np.allclose(lenia_seeds.peaks(sp[4]), lenia_seeds.peaks(ref[4]), atol=1e-5)
        assert cells.max() > 0.3 and cells.shape[0] < 64 and cells.shape[1] < 64
    assert stored[0][0][0] == "ORBIUM"


def test_fft_step_matches_numpy(sim):
    f = sim.work / "step.bin"
    sim("step", f)
    a = np.fromfile(f, dtype=np.float32).reshape(2, 128, 128).astype(float)
    sp = lenia_seeds.SPECIES[0]
    want = lenia_seeds.step(a[0], lenia_seeds.kernel_fft(sp[2], lenia_seeds.peaks(sp[4])), sp[3], sp[5], sp[6])
    assert np.abs(a[1] - want).max() < 0.005


def test_orbium_glides_for_ten_thousand_steps(sim):
    lo, hi, travel = map(float, sim("orbium").split())
    assert 60 < lo and hi < 85          # its mass (about 73) holds
    assert travel > 3000                # and it keeps moving, about 0.6 cells a step


def test_every_species_stays_alive(sim):
    for line in sim("species").splitlines():
        name, m0, lo, hi, travel, ref = line.split()
        lo, hi, ref = float(lo), float(hi), float(ref)
        assert 0.7 * ref < lo and hi < 1.4 * ref, line


def test_evolve_keeps_a_population(sim):
    births, deaths, min_alive, nhall, best, gen, ordered = map(int, sim("evolve").split())
    assert min_alive == 4               # a dead arena is refilled at once
    assert deaths >= 10 and births == deaths + 4
    assert nhall >= 5 and best > 1000 and ordered
    assert gen >= 2                     # copies of copies
