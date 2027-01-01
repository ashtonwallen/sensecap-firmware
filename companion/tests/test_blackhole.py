"""Black Hole (firmware/blackhole.h): the light paths against formulas worked out another way (the shadow's size, Luminet's
isoradial curves, the photon ring, the spinning hole's edges), the screen's own sums against the ray tracer, and the
firmware's behaviour: every view and look moves and stays as bright for days, the pattern turns at the right speed and
never winds up, touch and the menu do what the guide says, and damaged saved choices do no harm.
The firmware and the tracer are compiled on the PC with clang++ (those tests are skipped without it)."""
import re
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest
from scipy.special import ellipj, ellipkinc

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import blackhole_pack as bp  # noqa: E402
import fw_sim  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

BC = 27 ** .5
DATA = (FIRMWARE / "blackhole_data.h").read_text(encoding="utf-8")
BIN = (FIRMWARE / "blackhole/blackhole.bin").read_bytes()


def part(name, kind, count):
    return np.frombuffer(BIN, kind, count, int(re.search(rf"{name}_AT = (\d+)", DATA)[1]))


def number(name):
    return float(re.search(rf"\b{name} = ([-\d.]+)", DATA)[1])


@pytest.fixture(scope="module")
def table():
    """1 / r for b and the angle round the hole, read from the packed table as the screen does."""
    u = part("REST_U", "<u2", bp.NB * bp.NPSI).reshape(bp.NB, bp.NPSI) / 65535 * number("U_SPAN") + number("U_LOW")

    def look_up(b, psi):
        i = np.clip((bp.warp(np.asarray(b, float)) - number("WARP_LOW")) / number("WARP_STEP"), 0, bp.NB - 1.001)
        j = np.clip(np.asarray(psi) / bp.PSI_STEP, 0, bp.NPSI - 1.001)
        k, m = i.astype(int), j.astype(int)
        f, g = i - k, j - m
        return (u[k, m] * (1 - g) + u[k, m + 1] * g) * (1 - f) + (u[k + 1, m] * (1 - g) + u[k + 1, m + 1] * g) * f
    return look_up


# ---- light paths against formulas ------------------------------------------------------------------------------------------
def test_shadow_is_three_root_three_wide():
    """Light falls in when it would pass closer than 3 root 3 G M / c^2. The table ends after one and a half turns, and
    light that goes round for longer counts as fallen in: that makes the shadow a tenth of a pixel wider."""
    away = part("REST_AWAY", "<f4", bp.NB)
    b = bp.unwarp(number("WARP_LOW") + number("WARP_STEP") * np.arange(bp.NB))
    falls, leaves = b[away == 0].max(), b[away > 0].min()
    assert falls < leaves and (away[b > leaves] > 0).all()
    assert falls == pytest.approx(BC, rel=1e-3) and leaves == pytest.approx(BC, rel=1.2e-3)


def luminet(periastron, psi):
    """b, and 1 / r at angle psi from the camera, for the ray that comes this close: Luminet 1979, equations 7 and 13,
    started from this camera's distance instead of infinity."""
    p, u0 = periastron, 1 / bp.CAMERA
    q = np.sqrt((p - 2) * (p + 6))
    low, span, k2 = -(q - p + 2) / (4 * p), (q - p + 6) / (4 * p), (q - p + 6) / (2 * q)
    start = ellipkinc(np.arcsin(np.sqrt((u0 - low) / span)), k2)
    return np.sqrt(p ** 3 / (p - 2)), low + span * ellipj(psi / 2 * np.sqrt(q / p) + start, k2)[0] ** 2


def test_isoradial_curves_are_luminets(table):
    """Where the disk's rings are seen, to within a hundredth of their distance, for the first and the second picture."""
    checked = 0
    for closest in (3.02, 3.1, 3.3, 3.7, 4.5, 6, 9, 14, 18):
        psi = np.linspace(.3, 1.5 * np.pi, 200)
        b, u = luminet(closest, psi)
        on = (u > 1 / 20) & (u < 1 / 3)
        assert np.abs(table(b, psi[on]) / u[on] - 1).max() < .01, closest
        checked += on.sum()
    assert checked > 500


def test_light_that_falls_in(table):
    """Inside the shadow the angle travelled is an integral over 1 / r, done here by itself."""
    x, w = np.polynomial.legendre.leggauss(200)
    for b in (1.0, 2.5, 4.0, 5.0, 5.15):
        for r in (20, 10, 6, 3):
            lo, hi = 1 / bp.CAMERA, 1 / r
            u = (hi - lo) / 2 * x + (hi + lo) / 2
            psi = ((hi - lo) / 2 * w / np.sqrt(1 / b ** 2 - u * u + 2 * u ** 3)).sum()
            assert table(b, psi) == pytest.approx(1 / r, rel=.012), (b, r)


def swing(b, u0):
    """The angle a ray turns through from 1 / r = u0 to its closest point, as an integral of its own."""
    near = np.roots([2, -1, 0, 1 / b ** 2])
    near = np.sort(near[abs(near.imag) < 1e-12].real)[1]                  # 1 / r there
    x, w = np.polynomial.legendre.leggauss(400)
    t = (x + 1) / 2 * np.sqrt(1 - u0 / near)
    u = near * (1 - t * t)
    return (w / 2 * np.sqrt(1 - u0 / near) * 2 * near * t / np.sqrt(1 / b ** 2 - u * u + 2 * u ** 3)).sum()


def test_light_from_the_sky_is_bent_right():
    """Where a ray that gets away comes from, near the hole and far; and far out the bend is 4 / b + 15 pi / 4 b^2."""
    away = part("REST_AWAY", "<f4", bp.NB)
    b = bp.unwarp(number("WARP_LOW") + number("WARP_STEP") * np.arange(bp.NB))
    for k in np.flatnonzero(away > 0)[3::9]:
        assert away[k] == pytest.approx(swing(b[k], 1 / bp.CAMERA) + swing(b[k], 0), abs=.004), b[k]
    assert 2 * swing(200, 0) - np.pi == pytest.approx(4 / 200 + 15 * np.pi / 4 / 200 ** 2, rel=1e-3)


def test_each_ring_is_e_to_the_pi_thinner(table):
    """From straight above, the width of the second and third picture of the disk, which are the light ring, against
    Luminet's formula; by that formula each further one is thinner by a factor of e^-pi = 0.043."""
    def seen(r, psi):                                                      # b at which the ring of this radius is met
        near = 3 + np.geomspace(1e-8, 2, 20000)
        b, u = np.array([luminet(p, psi) for p in near]).T
        k = np.flatnonzero(u < 1 / r)[0]                                   # the first time it gets that far out
        return np.interp(1 / r, [u[k], u[k - 1]], [b[k], b[k - 1]])
    wide = [seen(17, psi) - seen(6, psi) for psi in (1.5 * np.pi, 2.5 * np.pi, 3.5 * np.pi)]
    assert wide[2] / wide[1] == pytest.approx(np.exp(-np.pi), rel=.02)
    b = BC + np.geomspace(1e-5, 3, 20000)
    for n in (1, 2):
        u = table(b, np.full_like(b, np.pi / 2 + n * np.pi))
        assert np.ptp(b[(u > 1 / 17) & (u < 1 / 6)]) == pytest.approx(wide[n - 1], rel=.05), n


def test_disk_numbers():
    assert bp.isco(0) == pytest.approx(6) and bp.isco(.998) == pytest.approx(1.2370, abs=1e-3)
    r = np.linspace(6.01, 20, 5000)
    assert r[bp.flux(r, 0).argmax()] == pytest.approx(9.55, abs=.05)      # Page and Thorne's brightest ring
    rings = part("RINGS", "<f4", 4 * 4 * bp.NRING).reshape(4, 4, bp.NRING)
    radius = bp.REST.radius(np.arange(bp.NRING))
    assert np.allclose(rings[0, 0], radius ** -1.5, rtol=1e-5)            # Kepler's third law, exact here too


@pytest.fixture(scope="module")
def tracer():
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    return bp.trace


def test_tracer_finds_the_shadow_of_a_hole_at_rest(tracer):
    """3 root 3 again, from the other program, in every direction."""
    far = 1000.
    for turn in (0, 1, 2.5, 4):
        b = np.linspace(BC * .9999, BC * 1.0001, 41)
        t = np.tan(np.arcsin(b / far * np.sqrt(1 - 2 / far)))
        free = tracer(0., 70, t * np.cos(turn), t * np.sin(turn), far)[:, 13] > 0
        assert (free == (b > BC)).sum() >= 40, turn


def test_tracer_finds_both_edges_of_a_spinning_hole(tracer):
    """Along the equator a spinning hole's shadow is pushed sideways. Its edges: Bardeen, Press and Teukolsky 1972."""
    a, far = .9, 1000.
    for side in (-1, 1):
        r = 2 * (1 + np.cos(2 / 3 * np.arccos(side * a)))                 # the circular path of light on that side
        edge = -side * (r ** 3 - 3 * r ** 2 + a * a * r + a * a) / (a * (r - 1))
        lo, hi = 1.0, 12.0
        for _ in range(3):
            x = np.linspace(lo, hi, 60)
            h = tracer(a, 90 - 1e-4, side * x / far, 0 * x, far)
            k = np.flatnonzero(h[:, 13] > 0)[0]
            lo, hi = x[k - 1], x[k]
            reach = abs(h[k - 1:k + 1, 12])
        assert min(abs(reach - abs(edge))) < .002 * abs(edge), (side, reach, edge)


def test_stored_pictures_fit_the_screen():
    """Spans lie on the screen and their nodes inside the table; the shadow is where nothing is met."""
    shots = re.findall(r"^    \{(\d), (\d+), [\d.]+f, -?\d+, -?\d+, (\d+), (\d+), (\d+), (\d+), SHOT(\d)", DATA, re.M)
    assert len(shots) == 5
    for _, _, nodes, spans, rings, _, k in shots:
        rows = part(f"SHOT{k}_ROWS", "<u4", 481)
        s = part(f"SHOT{k}_SPANS", np.dtype([("x0", "<i2"), ("x1", "<i2"), ("node", "<u4")]), int(spans))
        at, step = s["node"] & 0xFFFFFF, s["node"] >> 24
        assert rows[0] == 0 and rows[480] == int(spans) and np.diff(rows.astype(int)).min() >= 0 and np.diff(rows.astype(int)).max() <= 8
        assert (s["x0"] >= 0).all() and (s["x1"] <= 480).all() and (s["x0"] < s["x1"]).all() and set(step) <= {4, 8}
        need = [len(range((x0 // d + 1) * d, x1, d)) + 2 for x0, x1, d in zip(s["x0"].tolist(), s["x1"].tolist(), step.tolist())]
        assert (np.diff(np.r_[at, int(nodes)]) == need).all()
        ring = part(f"SHOT{k}_RING", np.dtype([("x", "<u2"), ("y", "<u2"), ("rest", "<u4")]), int(rings))
        assert ring["x"].max() < 480 and ring["y"].max() < 480


def test_model_ring_is_as_wide_as_the_photographed_one():
    """M87* and Sagittarius A*: the photograph's bright ring and the model's light ring, in pixels from the middle."""
    y, x = np.mgrid[:160, :160] * 3 + 1.5 - 240
    for name, k in (("PHOTO_M87", 3), ("PHOTO_SGRA", 4)):
        im, r = part(name, "u1", 160 * 160).reshape(160, 160).astype(float), np.hypot(x, y)
        bright = [im[(r > q - 5) & (r <= q + 5)].mean() for q in range(10, 230, 5)]
        ring = part(f"SHOT{k}_RING", np.dtype([("x", "<u2"), ("y", "<u2"), ("rest", "<u4")]), 1400)
        model = np.hypot(ring["x"] - ring["x"].mean(), ring["y"] - ring["y"].mean()).mean()
        assert 10 + 5 * np.argmax(bright) == pytest.approx(model, rel=.2), name


# ---- the firmware on the PC --------------------------------------------------------------------------------------------------
# Saved choices that are really kept, so that a restart can be tried.
KEPT = """#pragma once
#include <cstdint>
#include <cstring>
namespace esphome {
inline uint8_t kept[64];
inline bool has_kept = false;
struct ESPPreferenceObject {
  template <class T> bool save(const T *v) { memcpy(kept, v, sizeof *v); return has_kept = true; }
  template <class T> bool load(T *v) { if (has_kept) memcpy(v, kept, sizeof *v); return has_kept; }
};
struct Prefs {
  template <class T> ESPPreferenceObject make_preference(uint32_t, bool = false) { return {}; }
};
inline Prefs *global_preferences = new Prefs();
}
"""
HARNESS = r"""
#include "blackhole.h"
#include <cstdio>
#include <cstdlib>
using namespace blackhole;
static void run(int ms) { for (int t = 0; t < ms; t += 40) { frame(); esphome::fake_ms += 40; } }
static void tap(int x, int y) { px::touch_down(x, y); run(100); px::touch_up(); run(200); }
static void hold() { px::touch_down(240, 240); run(900); px::touch_up(); run(200); }
static void swipe(int x0, int y0, int x1, int y1) { px::touch_down(x0, y0); run(60); px::touch_move(x1, y1); run(60); px::touch_up(); run(200); }
static void drag(int y0, int y1) {
  px::touch_down(240, y0); px::touch_move(240, y0 + (y1 > y0 ? 16 : -16)); run(320);
  for (int i = 1; i <= 10; i++) { px::touch_move(240, y0 + (y1 - y0) * i / 10); run(40); }
  px::touch_up(); run(200);
}
static float bright() {
  double n = 0;
  for (int i = 0; i < W * H; i++) n += (px::buf[i] >> 5 & 63) + (px::buf[i] >> 11);
  return (float) (n / (W * H));
}
// How much a ring of a pattern is like the next one, from 0 to 1. Gas that is wound up into thin lines is not.
static float alike(const uint8_t *map) {
  double all = 0;
  int n = 0;
  for (int k = 8; k < 110; k += 3, n++) {
    const uint8_t *a = map + k * NPHI, *b = a + NPHI;
    double ma = 0, mb = 0, aa = 0, bb = 0, ab = 0;
    for (int i = 0; i < NPHI; i++) ma += a[i], mb += b[i];
    ma /= NPHI, mb /= NPHI;
    for (int i = 0; i < NPHI; i++) aa += (a[i] - ma) * (a[i] - ma), bb += (b[i] - mb) * (b[i] - mb), ab += (a[i] - ma) * (b[i] - mb);
    all += ab / sqrt(aa * bb + 1e-9);
  }
  return (float) (all / n);
}
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  esphome::fake_ms = 1000;
  px::begin(&panel);
  std::string what = argv[1];
  if (what == "bad") {  // choices from a damaged or older save
    Save v{MAGIC, 250, 99, 77, 200, 9, 255, 31};
    esphome::global_preferences->make_preference<Save>(MAGIC).save(&v);
    init();
    run(1000);
    printf("%d %d %d %d %d %d %d", opt.view < NVIEW, opt.look < NLOOK, opt.speed < NSPEED, opt.cut < NCUT, opt.drift < 2,
           opt.tilt <= TILT_MAX, opt.spin_tilt < 3);
    return 0;
  }
  init();
  if (what == "meet") {  // the screen's own sums for some pixels: ring, turn, and received over sent frequency
    opt.view = TILTED, opt.tilt = (uint8_t) atoi(argv[2]);
    run(40);
    printf("%f %d\n", rest_scale, mid_y);
    for (int y = 3; y < 480; y += 17)
      for (int x = 5; x < 480; x += 19) {
        const Light l = light_at(x - 240.0f, mid_y - y);
        for (int n = 0; n < 2; n++) {
          const Meet m = meet(l, n);
          printf("%f %f %f\n", m.on() ? m.ring : 999.0f, m.turn + m.late, m.on() ? m.shift(l.lam) : 0.0f);
        }
      }
  } else if (what == "days") {  // brightness now and after days, the least change in a second, and how wound up it gets
    opt.cut = 0;
    show_view(atoi(argv[2])), show_look(atoi(argv[3]));
    run(9000);
    float lo = 1e9, hi = 0, worst = 1;
    int still = 1 << 30;
    static uint16_t before[W * H];
    for (int h = 0; h < 12; h++) {
      if (radio()) stage = MODEL, stage_s = 0;
      for (int s = 0; s < 3; s++) {
        memcpy(before, px::buf, sizeof before);
        run(1000);
        int changed = 0;
        for (int i = 0; i < W * H; i++) changed += before[i] != px::buf[i];
        still = std::min(still, changed);
        const float b = bright();
        lo = std::min(lo, b), hi = std::max(hi, b), worst = std::min(worst, alike(weave));
      }
      sim += 20000;  // five and a half hours
    }
    // And one pattern that is never refreshed, after ten turns of the innermost ring.
    static uint8_t old[NRING * NPHI];
    for (int k = 0; k < NRING; k++)
      for (int i = 0; i < NPHI; i++)
        old[k * NPHI + i] = part<uint8_t>(PATTERN_AT)[k * NPHI + ((i - (int) (10 * round_s * turns_a_second(k) * NPHI)) & (NPHI - 1))];
    printf("%f %f %d %f %f", lo, hi, still, worst, alike(old));
  } else if (what == "turning") {  // steps round in 0.2 s for three rings, as seen and as they should be
    opt.view = ABOVE;
    run(3000);
    for (int k : {6, 40, 100}) {
      static uint8_t was[NPHI];
      for (Spot &s : spots) s.life = 0;
      next_spot = 1e12;
      run(40);
      memcpy(was, weave + k * NPHI, NPHI);
      run(200);
      const uint8_t *now = weave + k * NPHI;
      long best = 1L << 30;
      int at = 0;
      for (int d = -60; d <= 60; d++) {
        long e = 0;
        for (int i = 0; i < NPHI; i++) { const int v = now[(i + d) & (NPHI - 1)] - was[i]; e += v * v; }
        if (e < best) best = e, at = d;
      }
      printf("%d %f ", at, turns_a_second(k) * 0.2f * NPHI);
    }
  } else if (what == "touch") {
    tap(240, 240);
    printf("%d ", opt.view);                                       // 1 next view
    swipe(400, 240, 100, 240), swipe(100, 240, 400, 240);
    printf("%d ", opt.view);                                       // 1 there and back
    swipe(240, 400, 240, 100);
    printf("%d ", opt.look);                                       // 1 next look
    swipe(240, 100, 240, 400);
    printf("%d ", opt.look);                                       // 0
    const int t = opt.tilt;
    px::touch_down(240, 300), px::touch_move(240, 284), run(320);
    for (int i = 1; i <= 5; i++) px::touch_move(240, 284 - i * 8), run(40);
    printf("%d ", (int) quick);                                     // 1 rough while the finger moves
    run(400);
    printf("%d ", (int) quick);                                     // 0 and sharp when it rests
    for (int i = 1; i <= 5; i++) px::touch_move(240, 244 - i * 8), run(40);
    px::touch_up(), run(200);
    printf("%d ", (int) quick);                                     // 0 or lets go
    printf("%d %d %d ", opt.tilt < t - 15, opt.view, opt.look);    // 1 1 0 a drag only tilts
    drag(100, 470), drag(100, 470);
    printf("%d %d ", opt.tilt, opt.view);                          // 88 0: its end, and by now edge-on
    hold();
    printf("%d ", (int) menu);                                     // 1
    tap(look_box(1).x + 50, look_box(1).y + 20), tap(speed_box(2).x + 50, speed_box(2).y + 20);
    tap(cut_box(0).x + 30, cut_box(0).y + 20), tap(drift_box(0).x + 30, drift_box(0).y + 20);
    printf("%d %d %d %d %d ", opt.look, opt.speed, opt.cut, opt.drift, (int) menu);  // 1 2 0 0 1
    tap(view_box(4).x + 50, view_box(4).y + 20);
    printf("%d %d ", opt.view, (int) menu);                        // 4 0
    drag(300, 200), swipe(240, 400, 240, 100);
    printf("%d %d %d ", opt.view, opt.look, opt.tilt);             // 4 1 88: nothing to tilt, one look
    swipe(100, 240, 400, 240);
    drag(300, 180);
    printf("%d %d ", opt.view, opt.spin_tilt);                     // 3 1, the next of its three tilts
    run(11 * 60000);
    printf("%d ", opt.view);                                       // 3, as changing by itself is off
    hold();
    run(61000);
    printf("%d ", (int) menu);                                     // 0, a forgotten menu goes away
    const Save v = opt;
    opt = Save{}, redo = true, coloured = -1;                      // a restart, which clears everything but what is saved
    init();
    printf("%d ", memcmp(&v, &opt, sizeof v));                     // 0
    hold(), tap(cut_box(1).x + 30, cut_box(1).y + 20), tap(470, 470), run(5 * 60000 + 500);
    printf("%d", opt.view);                                        // 4
  } else if (what == "stages") {  // the telescope's three pictures in turn
    show_view(M87);
    for (int i = 0; i < 4; i++) { printf("%d %f ", stage, bright()); run((int) (STAGE_S[stage] * 1000) + 100); }
  }
  return 0;
}
"""


@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    work = tmp_path_factory.mktemp("blackhole")
    for name, body in {**fw_sim.STUBS, "esphome/core/preferences.h": KEPT}.items():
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
        assert out.returncode == 0, (out.returncode, out.stderr)
        return [float(v) for v in out.stdout.split()]
    return run


@pytest.mark.parametrize("tilt", [10, 45, 84])
def test_screen_agrees_with_the_tracer(sim, tracer, tilt):
    """A hole at rest: what the screen works out from its table against rays followed one by one with the other program."""
    scale, mid, *v = sim("meet", tilt)
    v = np.array(v).reshape(-1, 2, 3)
    y, x = (a.ravel() for a in np.meshgrid(np.arange(3, 480, 17), np.arange(5, 480, 19), indexing="ij"))
    hit = tracer(0., tilt, (x - 240) / scale, (mid - y) / scale)
    shot = bp.Shot(bp.REST, tilt, scale)
    for n in range(2):
        ring, turn, g = bp.crossings(hit, shot, n)
        mine, on = v[:, n], (ring > 1) & (ring < bp.RINGS - 1)
        off = (ring < -2) | (ring > bp.RINGS + 2)
        assert on.sum() > (20, 1)[n]
        assert (mine[off, 0] == 999).all() and (mine[on, 0] < 999).all()
        assert np.abs(mine[on, 0] - ring[on]).max() < (.5, 1.5)[n]
        assert np.abs((mine[on, 1] - turn[on] + .5) % 1 - .5).max() < .01
        assert np.abs(mine[on, 2] / g[on] - 1).max() < .01


@pytest.mark.parametrize("view,look", [(0, 0), (1, 1), (2, 2), (3, 0), (3, 1), (4, 0), (5, 0)])
def test_moves_for_days_without_fading_or_winding_up(sim, view, look):
    lo, hi, still, worst, left_alone = sim("days", view, look)
    assert lo > .4 and hi < 1.8 * lo, (lo, hi)
    assert still > 8000, still                            # pixels that change within a second
    assert worst > .5 and left_alone < .3, (worst, left_alone)    # 0.79 = no shear at all, 0.57 = three turns of it


def test_rings_turn_at_their_orbits_speed(sim):
    v = sim("turning")
    for seen, due in zip(v[::2], v[1::2]):
        assert seen == pytest.approx(due, abs=2), v
    assert v[1] > 2 * v[5]                                # the inner ones faster


def test_touch_menu_and_choices(sim):
    assert sim("touch") == [1, 1, 1, 0, 1, 0, 0, 1, 1, 0, 88, 0, 1, 1, 2, 0, 0, 1, 4, 0, 4, 1, 88, 3, 1, 3, 0, 0, 4]


def test_damaged_choices(sim):
    assert sim("bad") == [1] * 7


def test_telescope_pictures_take_turns(sim):
    v = sim("stages")
    assert v[::2] == [0, 1, 2, 0] and min(v[3::2]) > 1, v
