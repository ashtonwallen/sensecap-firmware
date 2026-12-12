"""Life Lab (firmware/lifelab.h, lifelab_patterns.h): the embedded RLE patterns decode to the right cell counts
and behave as LifeWiki says (periods, speeds, lifespans), and the firmware's own bit-packed engine and ash census
agree, compiled on the PC with clang++ (skipped without it)."""
import re
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from sensecap import FIRMWARE  # noqa: E402

PATTERNS = (FIRMWARE / "lifelab_patterns.h").read_text(encoding="utf-8")


def patterns() -> dict[str, tuple[str, int, int, int]]:
    out = {}
    for m in re.finditer(r"static const RleData P_(\w+) = \{\s*((?:\"[^\"]*\"\s*)+),\s*(\d+), (\d+), (\d+)\};", PATTERNS):
        body = "".join(re.findall(r'"([^"]*)"', m[2]))
        out[m[1]] = (body, int(m[3]), int(m[4]), int(m[5]))
    return out


def decode(rle: str) -> list[tuple[int, int]]:
    cells, x, y, n = [], 0, 0, ""
    for ch in rle:
        if ch.isdigit():
            n += ch
            continue
        k = int(n) if n else 1
        n = ""
        if ch in "b.":
            x += k
        elif ch in "oA":
            cells += [(x + i, y) for i in range(k)]
            x += k
        elif ch == "$":
            x, y = 0, y + k
        elif ch == "!":
            break
    return cells


def grid(cells, w, h, ox=0, oy=0):
    g = np.zeros((h, w), np.uint8)
    for x, y in cells:
        g[oy + y, ox + x] = 1
    return g


def step(g, born=(3,), keep=(2, 3)):
    n = sum(np.roll(np.roll(g, dy, 0), dx, 1) for dy in (-1, 0, 1) for dx in (-1, 0, 1) if dx or dy)
    return (((g == 1) & np.isin(n, keep)) | ((g == 0) & np.isin(n, born))).astype(np.uint8)


def test_every_pattern_decodes_to_its_cell_count():
    ps = patterns()
    assert len(ps) == 26
    for name, (rle, w, h, count) in ps.items():
        cells = decode(rle)
        assert rle.endswith("!"), name
        assert len(cells) == count, name
        assert max(x for x, _ in cells) < w and max(y for _, y in cells) < h, name
    assert ps["GOSPERGLIDERGUN"][3] == 36 and ps["SIRROBIN"][3] == 282 and ps["BREEDER1"][3] == 4060


# name: (period, dx, dy) on a torus; displacement up to sign and axis order
MOVERS = {
    "GLIDER": (4, 1, 1), "LWSS": (4, 2, 0), "COPPERHEAD": (10, 1, 0), "WEEKENDER": (7, 2, 0), "LOAFER": (7, 1, 0),
    "SPIDER": (5, 1, 0), "CANADAGOOSE": (4, 1, 1), "SIRROBIN": (6, 2, 1), "PULSAR": (3, 0, 0),
    "PENTADECATHLON": (15, 0, 0), "QUEENBEESHUTTLE": (30, 0, 0),
}


@pytest.mark.parametrize("name", sorted(MOVERS))
def test_spaceships_and_oscillators(name):
    rle, w, h, _ = patterns()[name]
    period, dx, dy = MOVERS[name]
    g0 = grid(decode(rle), 128, 128, 40, 40)
    g = g0
    for i in range(1, period + 1):
        g = step(g)
        found = [(a, b) for a in range(-3, 4) for b in range(-3, 4) if np.array_equal(np.roll(np.roll(g0, b, 0), a, 1), g)]
        if i < period:
            assert not any(a == 0 and b == 0 for a, b in found), f"{name} repeats early at {i}"
    assert found, f"{name} not back to its shape after {period}"
    a, b = found[0]
    assert sorted((abs(a), abs(b))) == sorted((dx, dy))


def test_highlife_replicator_copies_itself():
    rle, *_ = patterns()["REPLICATOR"]
    g = grid(decode(rle), 64, 64, 30, 30)
    for _ in range(12):
        g = step(g, born=(3, 6), keep=(2, 3))
    assert g.sum() == 24  # two replicators after 12 generations


ENGINE_TEST = r"""
#include "lifelab.h"
#include <cstdio>
using namespace lifelab;
static int run_until_dead(const RleData &p, int gens) {
  uni_reset(1040, 800, false); place(p, 520, 400);
  for (int g = 1; g <= gens; g++) { step(LIFE); if (U.pop == 0) return g; }
  return -1;
}
int main() {
  static esphome::display::Display d; px::begin(&d); init();
  uni_reset(1040, 800, false); place(P_RPENTOMINO, 520, 400);
  for (int g = 0; g < 1103; g++) step(LIFE);
  printf("rpent %u\n", U.pop);
  printf("diehard %d\n", run_until_dead(P_DIEHARD, 400));
  // a gun on a bounded universe: one more glider every 30 generations, the strays absorbed at the edge
  uni_reset(400, 300, false); place(P_GOSPERGLIDERGUN, 20, 20);
  for (int g = 0; g < 300; g++) step(LIFE);
  uint32_t a = U.pop; for (int g = 0; g < 30; g++) step(LIFE);
  printf("gun %u %u\n", a, U.pop);
  // the torus wraps: a glider comes back to where it started after 4 * width generations
  uni_reset(37, 23, true); place(P_GLIDER, 30, 18);
  uint32_t before[64]; memcpy(before, U.cur, U.wpr * U.h * 4);
  for (int g = 0; g < 4 * 37 * 23; g++) step(LIFE);
  printf("torus %d %u\n", memcmp(before, U.cur, U.wpr * U.h * 4) == 0, U.pop);
  // census of a known ash on the soup torus
  set_view(2, true);
  place("2o$2o!", 2, 2, 10, 10, 0); place("2o$2o!", 2, 2, 50, 10, 0);
  place("b2o$o2bo$b2o!", 4, 3, 30, 30, 4);
  place("3o!", 3, 1, 100, 100, 0); place("3o!", 3, 1, 60, 178, 4);  // across the wrap
  place("bo$2bo$3o!", 3, 3, 200, 150, 3); place("b3o$3o!", 4, 2, 150, 20, 0);
  place("2o$obo$bo!", 3, 3, 120, 160, 5); place("6o!", 6, 1, 60, 140, 0);
  take_census();
  printf("census");
  for (int i = 0; i < NOBJ; i++) if (census[i]) printf(" %s=%d", OBJS[i].name, census[i]);
  printf(" OTHER=%d\n", census_other);
  // Brian's Brain: every live cell dies through one dying step
  set_view(2, true); rule = {bits("2"), bits(""), true};
  place("2o!", 2, 1, 50, 50, 0); step(rule);
  printf("brain %u %d %d\n", U.pop, (int) dying(50, 50), (int) dying(51, 50));
  return 0;
}
"""


@pytest.fixture(scope="module")
def engine(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("clang++ not on PATH")
    import fw_sim
    work = tmp_path_factory.mktemp("lifelab")
    for name, body in fw_sim.STUBS.items():
        p = work / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (work / "t.cpp").write_text(ENGINE_TEST, encoding="utf-8")
    exe = work / "t.exe"
    r = subprocess.run(["clang++", "-std=c++17", "-O2", "-w", f"-I{work / 'stubs'}", f"-I{FIRMWARE}",
                        str(work / "t.cpp"), "-o", str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr[-3000:]
    out = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120).stdout
    return dict(line.split(" ", 1) for line in out.strip().splitlines())


def test_engine_methuselahs(engine):
    assert engine["rpent"] == "116"      # R-pentomino settles at 116 cells by generation 1103
    assert engine["diehard"] == "130"    # Diehard vanishes at generation 130


def test_engine_gun_and_torus(engine):
    a, b = map(int, engine["gun"].split())
    assert b - a == 5                    # one glider more each period
    assert engine["torus"] == "1 5"


def test_engine_census(engine):
    got = dict(kv.split("=") for kv in engine["census"].split())
    assert got == {"BLOCK": "2", "BEEHIVE": "1", "BLINKER": "2", "GLIDER": "1", "TOAD": "1", "BOAT": "1",
                   "OTHER": "1"}


def test_engine_brians_brain(engine):
    assert engine["brain"] == "4 1 1"   # two cells: both start dying, four are born beside them
