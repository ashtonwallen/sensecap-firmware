"""Slime Mold (firmware/slimemold.h): the maps are whole, the slime stays alive and moving through a run and on to the next
map, the comparison measures what it says, and taps, swipes, the menu and the kept choices do what the guide says. Compiled
on the PC with clang++ (skipped without it). The map tool is tested on made-up shapes; nothing here uses the network."""
import json
import math
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fw_sim  # noqa: E402
import slimemold_pack as pack  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

# Preferences that hold whatever a test puts there, in place of fw_sim's, which never have anything.
PREFS = """#pragma once
#include <cstdint>
#include <cstring>
namespace esphome {
inline uint8_t kept[64];
inline bool have = false;
struct ESPPreferenceObject {
  template <class T> bool save(const T *v) { memcpy(kept, v, sizeof(T)); have = true; return true; }
  template <class T> bool load(T *v) { if (have) memcpy(v, kept, sizeof(T)); return have; }
};
struct Prefs { template <class T> ESPPreferenceObject make_preference(uint32_t, bool = false) { return {}; } };
inline Prefs *global_preferences = new Prefs();
}
"""

HARNESS = r"""
#include "slimemold.h"
#include <cstdio>
#include <cstdlib>
using namespace slimemold;
static void run(int frames_) { for (int i = 0; i < frames_; i++) { frame(); esphome::fake_ms += 40; } }
static void tap_(int x, int y) { px::touch_down(x, y); run(2); px::touch_up(); run(2); }
static void hold_() { px::touch_down(240, 240); run(25); px::touch_up(); run(3); }
static void swipe_(int x0, int x1) { px::touch_down(x0, 240); run(1); px::touch_move(x1, 240); run(1); px::touch_up(); run(2); }
static void go_to(int map) { want_map = map; run(30); }
static void tap_box(Box b) { tap_(b.x + b.w / 2, b.y + b.h / 2); }
int main(int argc, char **argv) {
  const std::string what = argv[1];
  static esphome::display::Display panel;
  esphome::fake_ms = 1000;
  px::begin(&panel);
  if (what == "kept") {  // saved choices: good, then out of range, then from something else
    Save v{MAGIC, {}};
    v.opt.where = 3, v.opt.look = 2, v.opt.tour = 0, v.opt.metric = 1;
    if (argv[2][0] == 'b') v.opt.where = 250, v.opt.look = 99, v.opt.tour = 7, v.opt.metric = 9;
    if (argv[2][0] == 'o') v.magic = 1;
    esphome::global_preferences->make_preference<Save>(0).save(&v);
    init();
    run(5);
    printf("[%d,%d,%d,%d,%d]", where, opt.look, opt.tour, opt.metric, NMAPS);
    return 0;
  }
  init();
  if (what == "maps") {
    printf("[");
    for (int i = 0; i < NMAPS; i++) {
      const Map &m = MAPS[i];
      auto cells_ = [](const uint8_t *p) { int n = 0; while (n < D * D) n += (*p++ & 15) + 1; return n; };
      const int grow = cells_(m.grow), rest = cells_(m.rest);
      go_to(i);
      int dry = 0, out = 0, points = 0;
      for (int c = 0; c < ncity; c++) dry += !is_land((int) food[c].x, (int) food[c].y);
      for (const int16_t *p = m.line; int n = *p++; p += n * 2)
        for (int k = 0; k < n * 2; k++) points++, out += p[k] < 0 || p[k] > 480 * 8;
      std::string names = m.name;
      for (int c = 0; c < m.cities; c++) names += std::string("|") + m.city[c].name;
      printf("%s{\"id\":\"%s\",\"grow\":%d,\"rest\":%d,\"sea\":%d,\"out\":%d,\"points\":%d,\"land\":%d,\"corner\":\"%s\",\"cities\":%d,\"names\":\"%s\",\"wide\":%d,\"lines\":%d}",
             i ? "," : "", m.id, grow, rest, dry, out, points, land, m.title, m.cities, names.c_str(), width(m.name, MID), width(m.lines_name, SMALL));
    }
    printf("]");
  } else if (what == "life") {  // every 250 frames: map, phase, % covered, % changed, agents
    opt.tour = (uint8_t) atoi(argv[3]);
    go_to(atoi(argv[2]));
    printf("[");
    for (int i = 0, n = atoi(argv[4]); i < n; i++) {
      static uint8_t before[D * D];
      memcpy(before, body, D * D);
      const uint32_t was = run_no;
      run(250);
      int cover = 0, other = 0;
      for (int k = 0; k < D * D; k++) cover += body[k] > 60, other += abs(body[k] - before[k]) > 16;
      printf("%s[%d,%d,%.2f,%.2f,%d,%d]", i ? "," : "", where, phase, 100.0 * cover / land, 100.0 * other / land, npeople, run_no == was);
    }
    printf("]");
  } else if (what == "ruler") {  // lengths of thick bars, drawn at an angle
    const float a = atof(argv[2]) * TAU / 360, len = atof(argv[3]);
    memset(real, 0, D * D);
    for (int y = 0; y < D; y++)
      for (int x = 0; x < D; x++) {
        const float u = (x - 120) * cosf(a) + (y - 120) * sinf(a), v = (y - 120) * cosf(a) - (x - 120) * sinf(a);
        real[y * D + x] = fabsf(u) < len / 2 && fabsf(v) < 2.5f;
      }
    thin(real);
    printf("%.2f", measure(real, 4));
  } else if (what == "compare") {  // the real lines against slime laid exactly on them, along half of them, and none
    go_to(atoi(argv[2]));
    printf("[");
    for (int part = 0; part < 3; part++) {
      memset(body, 0, D * D);
      if (part < 2)
        each_line([&](float x0, float y0, float x1, float y1) {
          for (int k = 0; k <= 40; k++) {
            const int x = (int) ((x0 + (x1 - x0) * k / 40) / 2), y = (int) ((y0 + (y1 - y0) * k / 40) / 2);
            if (part && x > 120) continue;
            for (int v = std::max(0, y - 1); v <= std::min(D - 1, y + 1); v++)
              for (int u = std::max(0, x - 1); u <= std::min(D - 1, x + 1); u++) body[v * D + u] = 200;
          }
        });
      trace_real(), trace_slime(), compare();
      printf("%s[%.1f,%.1f,%d,%d]", part ? "," : "", result.km, result.real_km, result.shared, result.chance);
    }
    printf("]");
  } else if (what == "drop") {
    go_to(1);  // Great Britain
    const int n0 = nfood;
    tap_(30, 300);                            // far out at sea
    const int sea = nfood;
    const int lx = (int) (food[0].x * 2) - 20, ly = (int) (food[0].y * 2) - 20;
    tap_(lx, ly);
    const int ground_ = nfood;
    for (int i = 0; i < 100; i++) tap_(lx, ly);
    const int many = nfood, cities_ = ncity;
    run(9000);
    printf("[%d,%d,%d,%d,%d,%d]", n0, sea, ground_, many, cities_, nfood);
  } else if (what == "touch") {
    std::string s = "[";
    auto note = [&](int v) { s += (s.size() > 1 ? "," : "") + std::to_string(v); };
    run(40), note(where);
    swipe_(400, 100), run(30), note(where);
    swipe_(100, 400), run(30), note(where);
    swipe_(100, 400), run(30), note(where);   // back past the first: the open plate
    hold_(), note(menu);
    const uint32_t at = steps;
    run(50), note(steps == at);               // it rests meanwhile
    tap_box(look_box(3)), note(opt.look), note(menu);
    tap_box(tour_box(0)), note(opt.tour);
    tap_box(unit_box(1)), note(opt.metric);
    tap_box(map_box(4)), note(menu), run(30), note(where);
    Save v{};
    pref.load(&v), note(v.opt.where), note(v.opt.look), note(v.opt.tour), note(v.opt.metric);
    hold_(), note(menu), hold_(), note(menu), swipe_(400, 100), note(menu), run(30), note(where);
    tap_(470, 300), note(menu);               // beside the buttons
    hold_(), run(1600), note(menu);           // left alone for a minute
    printf("%s]", s.c_str());
  } else if (what == "colours") {  // the brightest red, green and blue any cell can have, over all looks
    int top[3] = {};
    level = 1;
    for (int l = 0; l < NLOOK; l++) {
      opt.look = (uint8_t) l;
      build_look();
      for (int t = 0; t < 1024; t++)
        for (int g = 0; g < 1021; g += 20)
          for (int e = 0; e < 640; e += 9) {
            const int rest = 1023 - t;
            const uint32_t a = lut[t >> 2], b = lut[256 + (g * rest >> 12)], c = lut[512 + (e * rest >> 12)];
            top[0] = std::max<int>(top[0], (a >> 22) + (b >> 22) + (c >> 22));
            top[1] = std::max<int>(top[1], (a >> 11 & 2047) + (b >> 11 & 2047) + (c >> 11 & 2047));
            top[2] = std::max<int>(top[2], (a & 2047) + (b & 2047) + (c & 2047));
          }
    }
    int soil_top = 0;
    for (int i = 0; i < D * D; i++) soil_top = std::max<int>(soil_top, ground[i] + (255 * 3 >> 4));
    printf("[%d,%d,%d,%d]", top[0], top[1], top[2], soil_top * 4);
  } else if (what == "words") {
    printf("[\"%s\",\"%s\",\"%s\",%d,%d]", (opt.metric = 0, length(3219).c_str()), (opt.metric = 1, length(3219).c_str()), (opt.metric = 1, length(84).c_str()),
           width("INTERSTATES", SMALL) + width("88,800 MI", MID), PANEL_W);
  }
}
"""


@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    work = tmp_path_factory.mktemp("slimemold")
    for name, body in {**fw_sim.STUBS, "esphome/core/preferences.h": PREFS}.items():
        p = work / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (work / "main.cpp").write_text(HARNESS, encoding="utf-8")
    exe = work / "slimemold.exe"
    r = subprocess.run(["clang++", "-std=c++17", "-O2", "-w", f"-I{work / 'stubs'}", f"-I{FIRMWARE}", str(work / "main.cpp"),
                        "-o", str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr[-3000:]

    def ask(*args):
        out = subprocess.run([str(exe), *map(str, args)], capture_output=True, text=True, timeout=300)
        assert out.returncode == 0, (args, out.returncode, out.stderr[-500:])
        return json.loads(out.stdout)
    return ask


def test_maps_are_whole(sim):
    maps = sim("maps")
    assert [m["id"] for m in maps] == [m["id"] for m in pack.MAPS]
    for m in maps:
        assert m["grow"] == m["rest"] == 240 * 240, m["id"]
        assert m["sea"] == 0, f"{m['id']}: a city off the land"
        assert m["out"] == 0 and m["points"] > 500, m["id"]
        assert m["corner"] in ("TL", "TR", "BL", "BR")
        assert 12 <= m["cities"] <= 60 and m["land"] > 5000
        names = m["names"].split("|")
        assert len(names) == len(set(names)), f"{m['id']}: a name twice"
        assert all(n == n.upper() and all(32 < ord(c) < 127 or c == " " for c in n) for n in names)
        assert m["wide"] < 210


def check_life(rows, slack=8):
    for where, phase, cover, change, people, same in rows:
        if not same:
            continue
        assert change > slack, (where, phase, change)      # ten seconds on, it looks different
        assert cover < 75, (where, phase, cover)           # it never fills the land
        if phase != 4:                                     # and lives, until it dries out at the end
            assert cover > 6 and people > 500, (where, phase, cover, people)


def test_a_run_and_on_to_the_next_map(sim):
    rows = sim("life", 7, 1, 52)
    check_life(rows)
    here = [r[1] for r in rows if r[0] == 7]
    assert here == sorted(here) and set(here) >= {0, 1, 2, 3}  # growing, thinning, network, compared, in that order
    assert rows[-1][0] == 8


def test_staying_on_one_map(sim):
    rows = sim("life", 0, 0, 80)
    check_life(rows)
    phases = [r[1] for r in rows]
    assert {r[0] for r in rows} == {0} and 4 not in phases
    first = phases.index(3)
    assert 2 in phases[first:] and 3 in phases[first + phases[first:].index(2):]  # set beside the real lines again and again


def test_open_plate_goes_on(sim):
    rows = sim("life", 10, 0, 80)
    check_life(rows)
    assert {r[1] for r in rows[30:]} == {2}


@pytest.mark.parametrize("angle", [0, 10, 20, 30, 45, 70, 90])
def test_ruler(sim, angle):
    assert sim("ruler", angle, 200) - sim("ruler", angle, 80) == pytest.approx(120, rel=0.07)  # thinning eats a little of the ends


def test_compare(sim):
    on, half, none = sim("compare", 6)
    assert on[2] >= 97 and on[0] == pytest.approx(on[1], rel=0.1)
    assert on[3] < on[2] and 15 < half[2] < 85 and half[3] < on[3]
    assert none[0] == 0 and none[2] == none[3] == 0 and none[1] == on[1]


def test_drop_food(sim):
    before, sea, ground, many, cities, later = sim("drop")
    assert before == sea == cities and ground == before + 1
    assert many == 64                                      # a limit, and no more
    assert cities <= later < 64                            # loose food is eaten; cities stay


def test_touch_and_menu(sim):
    v = iter(sim("touch"))
    take = lambda n: [next(v) for _ in range(n)]  # noqa: E731
    assert take(4) == [0, 1, 0, 10]
    assert take(2) == [1, 1]
    assert take(2) == [3, 1]
    assert take(2) == [0, 1]
    assert take(2) == [0, 4]
    assert take(4) == [4, 3, 0, 1]
    assert take(4) == [1, 1, 0, 4]                         # a swipe only closes the menu
    assert take(1) == [0]
    assert take(1) == [0]


def test_kept_choices(sim):
    assert sim("kept", "good")[:4] == [3, 2, 0, 1]
    where, look, tour, metric, maps = sim("kept", "bad")
    assert where <= maps and look < 4 and tour < 2 and metric < 2
    assert sim("kept", "other")[:4] == [0, 0, 1, 0]


def test_colours_never_spill(sim):
    red, green, blue, soil = sim("colours")
    assert red <= 991 and green <= 1007 and blue <= 991    # room for the dither, or white would turn black
    assert soil < 640


def test_words(sim):
    miles, km, short, needed, panel = sim("words")
    assert (miles, km, short) == ("2,000 MI", "3,200 KM", "80 KM")
    assert needed + 24 + 6 < panel


# ---- the map tool --------------------------------------------------------------------------------------------------------
def test_runs_round_trip():
    grid = np.random.default_rng(1).integers(0, 3, (240, 240)) * 7
    grid[50:90] = 15
    back = [v >> 4 for v in pack.runs(grid) for _ in range((v & 15) + 1)]
    assert back == grid.ravel().tolist() and max(pack.runs(grid)) < 256


def test_projection():
    to = pack.projection(10, 50, 480)
    assert to((10, 50)) == pytest.approx((240, 240))
    x, y = to((10, 51))
    assert x == pytest.approx(240) and 240 - y == pytest.approx(111.2, abs=0.3)  # a pixel is a kilometre here


def test_cities_spread_out_and_on_land():
    ground = np.zeros((240, 240), bool)
    ground[20:220, 20:200] = True
    at = lambda x, y: (x, y)  # noqa: E731

    def place(name, people, x, y, country="AAA"):
        return {"properties": {"POP_MAX": people, "NAMEASCII": name, "ADM0_A3": country}, "geometry": {"coordinates": [x, y]}}
    pop = [place("Big", 900, 100, 100), place("Near", 800, 110, 100), place("Abroad", 950, 200, 200, "BBB"), place("Sea", 700, 460, 100),
           place("Harbour", 600, 404, 200), place("Skip", 999, 200, 100), place("Small", 10, 200, 300)]
    got = pack.choose_cities(dict(who=["AAA"], skip=["Skip"], gap=12, n=9), pop, lambda c: at(*c), ground)
    assert [c[3] for c in got] == ["BIG", "HARBOUR", "SMALL"] and got[0][2] == 3
    assert all(ground[int(y / 2), int(x / 2)] for x, y, *_ in got)
    assert math.dist(got[1][:2], (404, 200)) < 10


def test_missing_layer_leaves_nothing_behind(tmp_path, monkeypatch):
    monkeypatch.setattr(pack, "STORE", tmp_path)

    def refuse(*_, **__):
        raise OSError("no network")
    monkeypatch.setattr(pack.urllib.request, "urlopen", refuse)
    with pytest.raises(OSError):
        pack.layer("ne_10m_land")
    assert list(tmp_path.iterdir()) == []
    (tmp_path / "ne_10m_land.geojson").write_text('{"features": [1]}', encoding="utf-8")
    assert pack.layer("ne_10m_land") == [1]
