"""Jupiter (firmware/jupiter.h and its packed map and winds): the shipped data is whole, a copy of the map is exact at
its moment, the clouds go the way and the distance the winds say, the Great Red Spot turns the right way in the right
time, the picture is as sharp after a thousand hours as at the start, a missing map does no harm, and touches do what
the guide says. The firmware is compiled on the PC with clang++ (those tests are skipped without it). No network."""
import io
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fw_sim  # noqa: E402
import jupiter_preview  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

DATA = (FIRMWARE / "jupiter_data.h").read_text(encoding="utf-8")
BIN = (FIRMWARE / "jupiter" / "jupiter.bin").read_bytes()

HARNESS = r"""
#include "jupiter.h"
using namespace jupiter;
static void run(int ms) { for (int t = 0; t < ms; t += 33) { frame(); esphome::fake_ms += 33; } }
static void press(int x, int y, int ms) { px::touch_down(x, y); run(ms); px::touch_up(); run(100); }
static void drag(int x0, int y0, int x1, int y1, int ms) {
  px::touch_down(x0, y0); run(33);
  for (int k = 1; k <= 8; k++) px::touch_move(x0 + (x1 - x0) * k / 8, y0 + (y1 - y0) * k / 8), run(ms / 8);
  px::touch_up(); run(100);
}
static void flick(int x0, int x1) { drag(x0, 200, x1, 200, 120); }
static void pick(int i) { press(240, 200, 900); press(90 + i % 3 * 152, 110 + i / 3 * 66, 100); run(200); }
static void picture(FILE *o) { fwrite(px::buf, 2, W * H, o); }
// Where the cloud at a place (degrees) is `age` hours after its copy matched the map.
static void carried(float lon, float lat, int strip, double t, int p, float *dx, float *dy) {
  Camera c;
  c.view = WIDE, c.ppd = 12, c.lat = lat, c.lon = lon;
  build_start(c, t, 1000, &states[0]);
  while (build.on) build_step();
  build.done = false;
  const int i = -states[0].i0, j = -states[0].j0;
  const Node &n = states[0].n[states[0].slot[j][strip] * NODES + i];
  *dx = n.x[p] * 32 / DEG, *dy = n.y[p] * 32 / DEG;
}
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  esphome::fake_ms = 1000;
  px::begin(&panel);
  init();
  const std::string what = argv[1];
  if (what == "exact") {  // at the middle of a copy's life nothing has moved, and it is all there is to see
    for (int k = 0; k < STRIPS; k++) {
      const double t = (0.5 - k * 0.37 + 20) * LIFE;
      float worst = 0;
      const float lat = k == 0 ? 50 : (k == STRIPS - 1 ? -55 : (STRIP_CUT[k - 1] + STRIP_CUT[k]) / 2);
      for (int lon = 0; lon < 360; lon += 30) {
        float x, y;
        carried(lon, lat, k, t, 0, &x, &y);
        worst = std::max(worst, std::max(fabsf(x), fabsf(y)));
      }
      printf("%f %f ", worst, copy_age(k, 0, t));
    }
  } else if (what == "winds") {  // the mean way the clouds of a latitude go in twelve hours, strip and rest together
    for (float lat : {24.0f, 17.0f, 8.0f, 0.0f, -7.2f, -16.0f}) {
      int k[2], w[2];
      strips_at((int32_t) ((90 - lat) * DEG), k, w);
      const double t = (0.75 - k[0] * 0.37 + 20) * LIFE;    // twelve hours after the match
      float sum = 0;
      for (int lon = 0; lon < 360; lon += 3) {
        float x, y;
        carried(lon, lat, k[0], t, 0, &x, &y);
        sum -= x / 120;
      }
      const int row = (int) ((90 - lat) * 512 / 180);
      printf("%f %f ", sum / 12 + STRIP_SPEED[k[0]], JET[row] * WIND_STEP / 256);
    }
  } else if (what == "spot") {  // a cloud east of the middle of the Spot: where it was twelve hours before
    const float lon = VORTEX[0].x / DEG, lat = 90 - VORTEX[0].y / DEG, a = VORTEX[0].a / DEG, b = VORTEX[0].b / DEG;
    const double t = (0.75 - 6 * 0.37 + 20) * LIFE;
    float x, y;
    carried((float) (lon + strip_lon(6, t) + 0.5 * a), lat, 6, t, 0, &x, &y);
    printf("%f %f", x / a + 0.5f, -y / b);                  // in radii, north up
  } else if (what == "long") {  // every view now and a thousand hours on
    FILE *o = fopen(argv[2], "wb");
    speed = 1, tour = 0;
    for (double at : {0.0, 1000.0, 20000.0})
      for (int v = 0; v < NVIEWS; v++) {
        pick(v);
        clock_h = at + v, st_a = st_b = nullptr;              // as if it had run that long
        go_to(v);
        run(9000);
        picture(o);
        if (clock_h < at) printf("clock %f ", clock_h);
      }
    fclose(o);
    printf("%d %d", build.slots <= MAX_SLOTS, full.ready.load());
  } else if (what == "steps") {  // no jump from one frame to the next, through many changes of net and of copy
    FILE *o = fopen(argv[2], "wb");
    pick(SPOT), speed = 2, tour = 0;
    run(9000);
    for (int k = 0; k < 120; k++) { run(132); picture(o); }
    fclose(o);
  } else if (what == "title") {  // with the title up, and after it has gone
    FILE *o = fopen(argv[2], "wb");
    for (int v : {SPOT, EQUATOR}) {
      pick(v), run(2000), picture(o);
      run(9000), picture(o);
    }
    fclose(o);
  } else if (what == "slots") {  // the net never needs more rows than there is room for, wherever the map is dragged
    int most = 0;
    for (int v = 0; v < NVIEWS; v++) {
      pick(v);
      for (int y = -2000; y <= 2000; y += 37) {
        if (!cam.globe()) cam.pany = y, keep_inside(cam);
        Camera c = cam;
        build_start(c, clock_h, 1000, &states[0]);
        while (build.on) build_step();
        build.done = false, most = std::max(most, build.slots);
      }
    }
    printf("%d %d", most, MAX_SLOTS);
  } else if (what == "touch") {
    run(500);
    printf("%d ", view == GLOBE);
    flick(360, 120); printf("%d ", view == SPOT);
    flick(120, 360); printf("%d ", view == GLOBE);
    flick(120, 360); printf("%d ", view == WIDE);            // round the end
    flick(360, 120); printf("%d ", view == GLOBE);
    double lon = cam.lon;
    drag(200, 240, 320, 240, 800);                           // the globe follows the finger and stays there
    printf("%d %d ", view == GLOBE, wrap24(angle(cam.lon - lon)) < -25 * DEG);
    pick(SPOT);
    printf("%d %d ", view == SPOT && mode == RUN, cam.panx == 0);
    drag(300, 240, 200, 260, 800);
    printf("%d %d %d ", view == SPOT, cam.panx > 60 && cam.panx <= 100, cam.pany < -8 && cam.pany >= -20);   // from where it began to count
    for (int k = 0; k < 6; k++) drag(240, 400, 240, 60, 800);
    const int lowest = (int) ((cam.lat - (90 - (FULL_TOP + FULL_ROWS) / 10.0f)) * cam.ppd) - H / 2;
    printf("%d ", cam.pany == lowest);                       // stops at the edge of the sharp map
    press(240, 240, 100); printf("%d ", facts);
    press(240, 240, 100); printf("%d ", !facts);
    press(240, 240, 100); run(31000); printf("%d ", !facts); // closes by itself
    press(240, 240, 900); printf("%d ", mode == MENU);
    press(90 + 2 * 152, 275, 100); printf("%d ", mode == MENU && speed == 2);
    press(70 + 3 * 114, 360, 100); printf("%d ", mode == MENU && tour == 3);
    press(240, 430, 900); printf("%d ", mode == RUN);
    press(240, 240, 900); run(61000); printf("%d ", mode == RUN);   // a forgotten menu closes
    tour = 1, pick(SPOT);
    run(115000); printf("%d ", view == SPOT);
    run(7000); printf("%d ", view == EQUATOR);               // on by itself after two minutes
    tour = 0;
    run(400000); printf("%d ", view == EQUATOR);
  } else if (what == "saved") {
    printf("%d %d %d", view, speed, tour);
    run(500);
    press(240, 200, 900);
    press(90, 275, 100);
    press(70, 360, 100);
    press(90 + 152, 110 + 66, 100);
  } else if (what == "broken") {  // no room for the map: it says so
    broken = true;
    run(200);
    int lit = 0;
    for (int i = 0; i < W * H; i++) lit += (px::buf[i] & 31) > 24;
    printf("%d", lit > 300);
  } else if (what == "nomap") {  // the maps can't be unpacked: nothing to show, and nothing breaks
    run(3000);
    flick(360, 120), press(240, 240, 100), press(240, 240, 900), press(90, 110, 100), run(3000);
    printf("%d %d", mid.ready.load(), full.ready.load());
  }
  return 0;
}
"""

PREFS = """#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
namespace esphome {
struct ESPPreferenceObject {
  template <class T> bool save(const T *v) { FILE *f = fopen(getenv("PREFS"), "wb"); fwrite(v, sizeof(T), 1, f); fclose(f); return true; }
  template <class T> bool load(T *v) {
    FILE *f = fopen(getenv("PREFS"), "rb");
    if (!f) return false;
    bool ok = fread(v, sizeof(T), 1, f) == 1; fclose(f); return ok;
  }
};
struct Prefs { template <class T> ESPPreferenceObject make_preference(uint32_t, bool = false) { return {}; } };
inline Prefs *global_preferences = new Prefs();
}
"""


@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    work = tmp_path_factory.mktemp("jupiter")
    for name, body in {**fw_sim.STUBS, "esphome/core/preferences.h": PREFS}.items():
        p = work / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (work / "t.cpp").write_text(HARNESS, encoding="utf-8")
    r = subprocess.run(["clang++", "-std=c++17", "-O2", "-w", f"-I{work / 'stubs'}", f"-I{FIRMWARE}", str(work / "t.cpp"), "-o", str(work / "t.exe")],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr[-3000:]
    jupiter_preview.write_raw(work / "maps.raw")

    def go(*args, raw="maps.raw", prefs="none.bin"):
        (work / "none.bin").unlink(missing_ok=True)                  # a first start unless a test says otherwise
        env = {**os.environ, "JUPITER_RAW": str(work / raw), "PREFS": str(work / prefs)}
        r = subprocess.run([str(work / "t.exe"), *map(str, args)], capture_output=True, text=True, timeout=300, env=env)
        assert r.returncode == 0, (r.returncode, r.stderr[-2000:])
        return r.stdout.split()
    go.work = work
    return go


def pictures(path: Path) -> np.ndarray:
    """Brightness of each saved picture, 0 to 255."""
    v = np.fromfile(path, "<u2").reshape(-1, 480, 480)
    return (v >> 11) * 8.226 * .299 + (v >> 5 & 63) * 4.048 * .587 + (v & 31) * 8.226 * .114


def sharpness(a: np.ndarray) -> float:
    a = a[40:360]
    return float(np.abs(np.diff(a, axis=0)).mean() + np.abs(np.diff(a, axis=1)).mean())


# ---- the packed data -----------------------------------------------------------------------------------------------------------
def part(name: str) -> bytes:
    at, size = map(int, re.search(rf"{name}_AT = (\d+), {name}_LEN = (\d+)", DATA).groups())
    assert at % 16 == 0 and at + size <= len(BIN)
    return BIN[at:at + size]


def number(name: str) -> int:
    return int(re.search(rf"\b{name} = (\d+)", DATA).group(1))


def test_packed_data_is_whole():
    assert sum(len(part(n)) for n in ("WIND", "TINT", "EDDY", "MID", "FULL")) == len(BIN)
    assert len(part("WIND")) == -(-(number("COLS") + 1) * number("WIND_ROWS") * 2 // 16) * 16
    assert len(part("TINT")) == number("TINT_STRIDE") * number("TINT_ROWS") * 3
    for name, w, h in (("MID", number("MID_W"), number("MID_ROWS")), ("FULL", number("FULL_W"), number("FULL_ROWS"))):
        im = np.asarray(Image.open(io.BytesIO(part(name))))
        assert im.shape == (h, w) and w % 8 == 0 and h % 8 == 0      # the chip's decoder works in blocks of eight
        assert 90 < im.mean() < 190 and im.std() > 20
        assert im.min(axis=1).max() > 0                              # no black row: the poles are filled in


def test_winds_are_jupiters():
    jet = np.array([int(v) for v in re.search(r"JET\[\] = \{(.*?)\}", DATA, re.S).group(1).split(",")]) / 256 * .5 / 127
    assert len(jet) == 512
    lat = 90 - (np.arange(512) + .5) * 180 / 512
    assert .2 < jet[abs(lat) < 5].mean() < .4                        # the equator runs east, degrees an hour
    north = (lat > 20) & (lat < 27)
    assert abs(lat[north][jet[north].argmax()] - 24) < 1             # the fastest jet
    assert jet[(lat > 15) & (lat < 19)].min() < 0 and jet[(lat < -17) & (lat > -21)].min() < -.1   # and two that run west
    wind = np.frombuffer(part("WIND"), np.uint8)[:513 * 2 * number("WIND_ROWS")].reshape(-1, 513, 2).astype(int) - 128
    assert (abs(wind) >= 127).mean() < .001                          # not clipped
    assert (wind[:, 0] == wind[:, 512]).all()                        # joined at the seam


def test_lettering_has_every_sign():
    font = (FIRMWARE / "jupiter_font.h").read_text(encoding="utf-8")
    for name in ("BIG", "MID", "SMALL"):
        assert re.search(rf"FONT_{name}\[\] = \{{(.*?)\n\}};", font, re.S).group(1).count("{") == 97


# ---- the motion ----------------------------------------------------------------------------------------------------------------
def test_a_copy_is_exact_at_its_moment(sim):
    got = [float(v) for v in sim("exact")]
    assert max(got[0::2]) == 0
    assert all(abs(a - .5) < 1e-3 for a in got[1::2])


def test_clouds_go_as_far_as_the_wind_says(sim):
    got = [float(v) for v in sim("winds")]
    for went, wind in zip(got[0::2], got[1::2]):
        assert abs(went - wind) < .05, (went, wind)


def test_the_spot_turns_anticlockwise_in_three_days(sim):
    x, y = map(float, sim("spot"))
    angle = np.degrees(np.arctan2(y, x))                             # twelve hours before it was due east
    assert abs(np.hypot(x, y) - .5) < .05
    assert -72 < angle < -48                                         # a turn in 72 hours is 60 degrees


def test_as_sharp_after_a_thousand_hours(sim):
    out = sim.work / "long.raw"
    assert sim("long", out) == ["1", "1"]
    p = pictures(out).reshape(3, 6, 480, 480)
    for v in range(6):
        first = sharpness(p[0, v])
        for later in (1, 2):
            assert .7 < sharpness(p[later, v]) / first < 1.4, v
            assert abs(p[later, v].mean() - p[0, v].mean()) < 12, v
            assert np.abs(p[later, v] - p[0, v]).mean() > 1, v       # and it isn't the same picture


def test_the_spot_stays_in_the_middle(sim):
    out = sim.work / "long.raw"
    sim("long", out)
    v = np.fromfile(out, "<u2").reshape(3, 6, 480, 480)[:, 1]
    for rgb in v:
        red, blue = (rgb >> 11).astype(int), (rgb & 31).astype(int)
        x = np.argwhere(red - blue > 17)                             # orange
        assert len(x) > 3000
        assert abs(np.median(x[:, 0]) - 218) < 12 and abs(np.median(x[:, 1]) - 240) < 12


def test_no_jumps(sim):
    out = sim.work / "steps.raw"
    sim("steps", out)
    p = pictures(out)
    step = np.abs(np.diff(p[:, :360], axis=0)).mean((1, 2))
    assert step.min() > .3                                           # always moving
    assert step.max() < 2 * np.median(step)


def test_title_darkens_only_the_bottom(sim):
    out = sim.work / "title.raw"
    sim("title", out)
    for shown, gone in pictures(out).reshape(2, 2, 480, 480):
        rows = shown.mean(1) / gone.mean(1)
        assert abs(rows[:370] - 1).max() < .25                       # the clouds moved on a little in between
        assert rows[380:400].min() > .6 and .15 < rows[470:].mean() < .6


def test_net_fits_everywhere(sim):
    most, room = map(int, sim("slots"))
    assert most < room


# ---- touch, memory, bad data ------------------------------------------------------------------------------------------------------
def test_touches(sim):
    got = sim("touch")
    assert got == ["1"] * len(got), got


def test_choices_survive_a_restart(sim):
    assert sim("saved", prefs="p.bin") == ["0", "1", "1"]
    assert sim("saved", prefs="p.bin") == ["4", "0", "0"]
    (sim.work / "bad.bin").write_bytes(b"\xff" * 8)                  # another firmware's leftovers
    assert sim("saved", prefs="bad.bin") == ["0", "1", "1"]
    (sim.work / "wild.bin").write_bytes(b"1PUJ" + b"\xff" * 4)       # the right mark, impossible choices
    assert all(int(v) < 6 for v in sim("saved", prefs="wild.bin"))


def test_missing_or_short_map(sim):
    assert sim("broken") == ["1"]
    assert sim("nomap", raw="nothing.raw") == ["0", "0"]
    (sim.work / "short.raw").write_bytes((sim.work / "maps.raw").read_bytes()[:number("MID_W") * number("MID_ROWS") + 5000])
    assert sim("nomap", raw="short.raw") == ["1", "0"]               # the sharp map missing: the other stands in
