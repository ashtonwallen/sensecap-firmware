"""Solar Wind: NOAA's files parsed and packed (with the gaps and oddities they have), a feed that keeps going when a
source is down, and the firmware's own maths, touch and data handling, compiled on the PC with clang++."""
import asyncio
import json
import shutil
import subprocess
import sys
from pathlib import Path

import httpx
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, solarwind as sw  # noqa: E402

NAMES = ["time_tag", "speed", "density", "temperature", "bx", "by", "bz", "bt", "vx", "vy", "vz", "propagated_time_tag"]
NOW = 1798786800  # 2027-01-01 07:00 UTC


def tag(t, z="Z"):
    from datetime import datetime, timezone
    return datetime.fromtimestamp(t, timezone.utc).strftime("%Y-%m-%dT%H:%M:%S") + z


def row(t, v=500.0, n=4.0, k=1e5, b=(1.0, -2.0, -3.0), lag=2400):
    return [tag(t), v, n, k, *b, 3.7, None, 0.0, 0.0, tag(t + lag)]


def test_propagated_rows():
    rows = [NAMES, row(NOW), row(NOW + 60, v=None), row(NOW + 120, n=-999.9), row(NOW + 180, v=99999.9),
            row(NOW + 240, lag=-60), ["short"], row(NOW + 300, v="612.5")]
    got = sw.propagated(rows)
    assert got[NOW] == (NOW + 2400, 500, 4, 1e5, 1, -2, -3)
    assert sorted(got) == [NOW, NOW + 300] and got[NOW + 300][1] == 612.5
    for junk in ([], None, {}, [NAMES], [["time_tag"], ["x"]], "no"):
        assert sw.propagated(junk) == {}


def test_measured_rows_use_the_active_spacecraft():
    def w(t, src, on, v):
        return {"time_tag": tag(t, ""), "active": on, "source": src, "proton_speed": v, "proton_density": 5.0,
                "proton_temperature": 9e4}

    def m(t, on, bz):
        return {"time_tag": tag(t, ""), "active": on, "bx_gsm": 1, "by_gsm": 2, "bz_gsm": bz}
    got = sw.measured([w(NOW, "ACE", False, 300), w(NOW, "SOLAR1", True, 500), w(NOW + 60, "SOLAR1", True, None),
                       w(NOW + 120, "SOLAR1", True, 500)], [m(NOW, False, 9), m(NOW, True, -4)])
    assert list(got) == [NOW]
    assert got[NOW][0] == NOW + 3000 and got[NOW][1] == 500 and got[NOW][6] == -4
    assert sw.measured(None, None) == {} and sw.measured([], [{"active": True}]) == {}


def test_slots_and_packing():
    s = sw.slots({NOW: (NOW + 1800, 400, 4, 1e5, 1, 2, -6), NOW + 60: (NOW + 1860, 500, 6, 2e5, 1, 2, -8)})
    k = (NOW + 1800) // 180
    assert s == {k: [450, 5, 1.5e5, 1, 2, -7, 30]}
    h = bytes.fromhex(sw.pack(s, {k: 3.67}, k, 2))
    assert len(h) == 28 and h[:6] == bytes([450 >> 8, 450 & 255, 500 >> 8, 500 & 255, 1500 >> 8, 1500 & 255])
    assert int.from_bytes(h[10:12], "big", signed=True) == -70 and h[12] == 37 and h[13] == 30
    assert h[14:26] == bytes(12) and h[26] == 255      # no data, no Kp
    wild = {k: [99999, 9999, 1e9, 1e6, -1e6, 0, 999]}   # never overflows a field
    assert len(sw.pack(wild, {}, k, 1)) == 28


def test_kp_scales_electrons():
    three = [{"time_tag": "2027-01-01T03:00:00", "Kp": 2.67}, {"time_tag": "bad", "Kp": 1}, {"time_tag": "2027-01-01T06:00:00", "Kp": None}]
    minute = [{"time_tag": "2027-01-01T05:57:00", "estimated_kp": 4.33}]
    k = sw.kp_slots(sw.kp_series(three, minute))
    a = int(sw.unix("2027-01-01T03:00:00") // 180)
    assert len(k) == 60 and k[a] == 2.67 and k[a + 59] == 4.33 and a + 60 not in k
    assert sw.kp_series(None, {}) == []
    assert sw.scales_now({"0": {"G": {"Scale": "3"}, "R": {"Scale": None}, "S": {"Scale": "0"}}}) == (3, -1, 0)
    assert sw.scales_now([]) == sw.scales_now({}) == (-1, -1, -1)
    e = [{"time_tag": "2027-01-01T06:00:00", "energy": ">=2 MeV", "flux": 900.0},
         {"time_tag": "2027-01-01T06:05:00", "energy": ">=2 MeV", "flux": 1500.0},
         {"time_tag": "2027-01-01T06:05:00", "energy": ">=30 MeV", "flux": 1.0}]
    assert sw.electrons_now(e) == 1500 and sw.electrons_now(None) == -1


def transport(files, asked):
    def reply(req):
        path = req.url.path.lstrip("/")
        asked.append((path, dict(req.headers)))
        body = files.get(path)
        if body is None:
            return httpx.Response(503)
        if req.headers.get("if-none-match") == "x1":
            return httpx.Response(304)
        return httpx.Response(200, content=body if isinstance(body, str) else json.dumps(body), headers={"ETag": "x1"})
    return httpx.MockTransport(reply)


def refresh(feed, files, now):
    asked = []

    async def go():
        async with httpx.AsyncClient(transport=transport(files, asked)) as http:
            return await feed.refresh(http, now)
    return asyncio.run(go()), asked


def test_feed_fetches_caches_and_survives_an_outage(tmp_path):
    hour = [NAMES] + [row(NOW - 60 * k) for k in range(5, 60)]
    files = {sw.HOUR: hour, sw.WEEK: [NAMES] + [row(NOW - 180 * k, v=400) for k in range(20, 2000)],
             sw.KP_MIN: [{"time_tag": "2027-01-01T06:59:00", "estimated_kp": 5.33}], sw.SCALES: {"0": {"G": {"Scale": "1"}}},
             sw.KP_3H: [], sw.ELECTRONS: "not json"}
    feed = sw.Feed()
    feed.load(tmp_path / "none.json", NOW)
    new, asked = refresh(feed, files, NOW)
    assert new and {a for a, _ in asked} == set(files)          # fresh data: the raw files are left alone
    assert all("sensecap" in h["user-agent"].lower() for _, h in asked)
    assert feed.state()[0] == "s\t533\t1\t-1\t-1\t-1"
    lines = feed.history()
    assert max(map(len, lines)) < 6000 and lines[0].startswith("h\t")
    ends = [int(ln.split("\t")[1]) + len(ln.split("\t")[2]) // 28 for ln in lines]
    assert ends == sorted(ends, reverse=True)                     # newest first
    assert len(feed.history(40)) == 1
    # a minute later only the one-hour file is due, and it has not changed
    new, asked = refresh(feed, files, NOW + 61)
    assert not new and [a for a, _ in asked] == [sw.HOUR] and asked[0][1]["if-none-match"] == "x1"
    # a restart carries on from the cache without the week's file
    feed.save(tmp_path / "c.json")
    again = sw.Feed()
    again.load(tmp_path / "c.json", NOW + 120)
    assert again.samples == feed.samples and sw.WEEK not in [a for a, _ in refresh(again, files, NOW + 120)[1]]
    # NOAA down: nothing is lost, it says so after five misses, and the raw files are tried
    for k in range(6):
        new, asked = refresh(again, {}, NOW + 2000 + 61 * k)
    assert again.samples and again.state()[1] == "i\tNOAA OFFLINE"
    assert sw.HOUR in [a for a, _ in asked]
    (tmp_path / "bad.json").write_text('{"samples": 3', encoding="utf-8")
    feed.load(tmp_path / "bad.json", NOW)
    assert feed.samples == {} and feed.due[sw.WEEK] == 0 and feed.history() == []


def test_raw_files_fill_in_when_the_first_stops():
    wind = [{"time_tag": tag(NOW - 60, ""), "active": True, "proton_speed": 500, "proton_density": 5, "proton_temperature": 1e5}]
    mag = [{"time_tag": tag(NOW - 60, ""), "active": True, "bx_gsm": 1, "by_gsm": 1, "bz_gsm": -5}]
    feed = sw.Feed()
    new, asked = refresh(feed, {sw.HOUR: [NAMES, row(NOW - 4000)], sw.RTSW_WIND: wind, sw.RTSW_MAG: mag}, NOW)
    assert new and feed.samples[NOW - 60][6] == -5
    new, asked = refresh(feed, {}, NOW + 61)
    assert sw.RTSW_WIND not in [a for a, _ in asked]              # newest is fresh again


HARNESS = r"""
#include "solarwind.h"
#include <cstdio>
#include <fstream>
#include <sstream>
using namespace solarwind;
static void run(int ms) { for (uint32_t end = esphome::fake_ms + ms; esphome::fake_ms < end; esphome::fake_ms += 40) frame(); }
static void press(int x, int y, int ms) { px::touch_down(x, y); run(ms); px::touch_up(); run(120); }
static void swipe(int x0, int y0, int x1, int y1) {
  px::touch_down(x0, y0); run(80); px::touch_move(x1, y1); run(80); px::touch_up(); run(120);
}
static std::string file(const char *p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  esphome::fake_ms = 1000;
  px::begin(&panel);
  init();
  std::string what = argv[1];
  if (what == "shape") {
    Cond c{400, 5, 1e5f, 0, 0, 0, -1, 40};
    Shape a = shape_of(c, 0);
    c.bz = -15;
    Shape s = shape_of(c, 0);
    c.n = 30, c.v = 800;
    Shape w = shape_of(c, 0);
    printf("%f %f %f %f %f %f %f ", a.r0, a.alpha, a.rs, s.r0, w.r0, a.south, s.south);
    printf("%f %f", dipole_tilt(1798786800.0) * 57.2958, dipole_tilt(1813449600.0) * 57.2958);  // 1 Jan 07 UTC, 20 Jun 00 UTC
  } else if (what == "flow") {  // each wind: does the sheath carry what crosses the shock, and does anything get in
    for (int k = 0; k < 4; k++) {
      static const Cond cs[] = {{330, 6, 4e4f, -3, 2, 3, 1, 40}, {600, 2, 2e5f, 4, -2, 4, 1, 40}, {820, 24, 6e5f, -8, 10, -28, 80, 30}, {450, 0.3f, 1e5f, 1, 1, -1, 1, 40}};
      target = cur = cs[k];
      view_dirty = true, cfg.view = k % 3;
      run(12000);
      float worst = 0;
      for (int i = 20; i < NR * 0.7f; i += 10) {
        // mass crossing the sheath at this angle against what the shock has taken in
        float d = (ed->bs[i * 2] - ed->mp[i * 2]) / 256.0f, sum = 0, r0 = ed->mp[i * 2] / 256.0f;
        for (int q = 0; q < 200; q++) {
          float f = (q + 0.5f) / 200, r = r0 + f * d, vx, vz, n = sheath_flow(i, r, f, vx, vz);
          float vt = -vx * rad[i].st + vz * rad[i].ct;
          sum += vt * n * r * rad[i].st * d / 200;
        }
        worst = std::max(worst, fabsf(sum / rad[i].rb2 - 1));
      }
      int in = 0, out = 0, lit = 0, hot = 0;
      for (int i = 0; i < active; i++) {
        if (parts[i].x < 0) continue;
        int x = parts[i].x >> 6, y = parts[i].y >> 6;
        out += x >= 480 || y < 0 || y >= SH;
        const uint16_t *p = pol + ((y >> 1) * HW + (x >> 1)) * 2;
        in += p[0] / 256.0f < mp_turn(p[1]) - 14 / vw->scale;
      }
      for (int i = 0; i < 480 * SH; i++) lit += (trail[i] & 15) != 0;
      printf("%f %d %d %f ", worst, in, out, lit / (480.0f * SH));
    }
  } else if (what == "even") {  // the wind fills the height at once in a new view, and while it thins out quickly
    auto least = [&]() {  // the emptiest fifth of the left edge against the fullest
      int lo = 1 << 30, hi = 0;
      for (int b = 0; b < 5; b++) {
        int lit = 0;
        for (int y = b * SH / 5; y < (b + 1) * SH / 5; y++)
          for (int x = 0; x < 60; x++) lit += (trail[y * 480 + x] & 15) != 0;
        lo = std::min(lo, lit), hi = std::max(hi, lit);
      }
      return (float) lo / hi;
    };
    cfg.lines = 0, cfg.cut = cfg.replay = 0;
    target = cur = {450, 1, 1e5f, -3, 2, 3, 1, 40};
    set_view(1);
    run(600);
    float a = least();
    target = cur = {450, 24, 1e5f, -3, 2, 3, 1, 40};
    run(8000);
    sort_wind();
    target = cur = {450, 1, 1e5f, -3, 2, 3, 1, 40};
    run(900);
    printf("%f %f", a, least());
  } else if (what == "open") {  // southward lines join at the nose; northward ones do not
    cfg.cut = cfg.replay = 0;
    for (float bz : {5.0f, -10.0f}) {
      target = cur = {450, 6, 1e5f, -3, 2, bz, 2, 40};
      view_dirty = true;
      int most = 0;
      for (int s = 0; s < 30; s++) {
        run(1000);
        int n = 0;
        for (int i = 0; i < NL; i++) n += lines[i].state == 2;
        most = std::max(most, n);
      }
      printf("%d ", most);
    }
  } else if (what == "touch") {
    int before = have_data;
    update(file(argv[2]));
    run(3000);
    printf("%d %d %d ", before, have_data, mode == LIVE);
    swipe(350, 200, 150, 200);
    printf("%d ", cfg.view);       // automatic changes are on: a swipe must still move by one view only
    swipe(150, 200, 350, 200);
    press(300, 250, 100);
    printf("%d %d ", cfg.view, labels);
    press(100, 20, 100);
    int d = page;
    press(100, 20, 100);
    printf("%d %d ", d, page);
    press(300, 250, 900);
    int m = page;
    press(60, 340, 100);     // 24 H
    press(180, 420, 100);    // KM
    press(180, 260, 100);    // replay every 15 min
    press(60, 180, 100);     // view changes off
    printf("%d %d %d %d %d ", m, page, cfg.miles, cfg.replay, cfg.cut);
    press(390, 100, 100);    // TAIL closes the page
    printf("%d %d ", page, cfg.view);
    px::touch_down(240, 450);  // drag along the strip, held longer than a HOLD
    run(1000);
    px::touch_move(120, 450);
    run(1500);
    float v = cur.v;
    int s = mode, hold = page;
    double at = play_at;
    px::touch_up();
    run(1500);
    int waits = mode;
    run(3000);
    printf("%d %d %f %f %d %d %d ", s, hold, v, (unix_now() - at) / 3600, waits, mode, play_at > at);
    swipe(240, 300, 240, 100);
    printf("%d ", mode);
    press(450, 450, 100);    // the end of the strip is now, or wind on its way
    run(4000);
    printf("%d ", mode);
    run(15 * 60000);         // by itself every 15 minutes, and back within two
    int auto_ = mode;
    run(100000);
    printf("%d %d", auto_, mode);
  } else if (what == "junk") {  // broken lines, a clock that runs on without the PC, gaps
    update("");
    update("h\t12\tzz\nh\nt\t5\t0\ns\t1\nnonsense\n\n\t\t\th\t9992367\t00\nh\t9992367");
    run(500);
    int a = have_data;
    update(file(argv[2]));
    run(20000);
    Cond c;
    int gap = cond_at((double) (newest - 5000u) * SLOT, c);
    esphome::fake_ms += 3 * 3600000;
    run(4000);
    printf("%d %d %d %d %f", a, have_data, gap, mode, cur.v);
  }
  return 0;
}
"""


@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    work = tmp_path_factory.mktemp("solarwind")
    for name, body in fw_sim.STUBS.items():
        p = work / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        # a clock that moves on while a frame is being worked out, as the real one does
        p.write_text(body.replace("return fake_ms; }", "return fake_ms++; }"), encoding="utf-8")
    (work / "t.cpp").write_text(HARNESS, encoding="utf-8")
    exe = work / "t.exe"
    r = subprocess.run(["clang++", "-std=c++17", "-O2", "-w", f"-I{work / 'stubs'}", f"-I{FIRMWARE}",
                        str(work / "t.cpp"), "-o", str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr[-3000:]
    # a day of wind: 400 km/s, and 700 in the quarter of it around 18 hours ago
    first, count = NOW // 180 - 480, 500
    avg = {first + i: [700 if 60 <= i < 180 else 400, 5, 1e5, -3, 2, 2, 40] for i in range(count)}
    msg = work / "msg.txt"
    msg.write_text("\n".join([f"t\t{NOW}\t-18000", "s\t200\t0\t0\t0\t900", "i\t",
                              f"h\t{first}\t{sw.pack(avg, dict.fromkeys(avg, 2), first, count)}"]), encoding="utf-8", newline="\n")

    def run(*args):
        out = subprocess.run([str(exe), *map(str, args)], capture_output=True, text=True, timeout=300)
        assert out.returncode == 0, out.stderr
        return [float(v) for v in out.stdout.split()]
    run.msg = msg
    return run


def test_shape_follows_the_published_formulas(sim):
    r0, alpha, rs, r0_south, r0_storm, calm, south, jan, jun = sim("shape")
    # Shue et al. 1998 at Bz 0 and 1.6 nPa: 11.38 Re x 1.6^(-1/6.6) = 10.6, flaring 0.587
    assert abs(r0 - 10.6) < 0.05 and abs(alpha - 0.587) < 0.003
    assert 1.2 < rs / r0 < 1.45
    assert r0_storm < 6.6 < r0_south < r0 - 1 and calm == 0 and south > 0.9
    assert -33 < jan < -20 and 20 < jun < 35      # the north end leans away from the Sun in January


def test_flow_keeps_its_mass_and_stays_out_of_the_magnetosphere(sim):
    v = sim("flow")
    for k in range(4):
        worst, inside, outside, lit = v[k * 4:k * 4 + 4]
        assert worst < 0.02 and inside < 12 and outside == 0 and lit > 0.15, (k, v)


def test_wind_fills_the_height(sim):
    new_view, thinning = sim("even")
    assert new_view > 0.75 and thinning > 0.7


def test_southward_field_opens_the_nose(sim):
    north, south = sim("open")
    assert north == 0 and south >= 4


def test_touch(sim):
    v = sim("touch", sim.msg)
    assert v[:3] == [0, 1, 1]                       # data arrives, live
    assert v[3:6] == [1, 0, 1]                      # swipes step the views, a tap shows the names
    assert v[6:8] == [2, 0]                         # the numbers' page opens and closes
    assert v[8:13] == [1, 1, 0, 1, 0]               # the menu stays open while choosing
    assert v[13:15] == [0, 2]                       # a view closes it
    assert v[15:17] == [1, 0]                       # the strip scrubs, and never opens the menu
    assert abs(v[17] - 700) < 25 and 15 < v[18] < 19
    assert v[19:22] == [1, 2, 1]                    # waits, then plays forward
    assert v[22:24] == [0, 0]
    assert v[24:] == [2, 0]                         # the timed replay, and back to now


def test_bad_lines_gaps_and_a_lost_pc(sim):
    before, have, gap, mode, speed = sim("junk", sim.msg)
    assert before == 0 and have == 1 and gap == 0
    assert mode == 0 and abs(speed - 400) < 5        # three hours later: the last wind held, no replay of old data
