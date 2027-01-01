"""Polar Vortex: reading GRIB2 and NASA's tables, turning winds to the screen, what is sent when, and the firmware's
touch and data paths (firmware/polarvortex.h compiled on the PC with clang++, skipped without it). No network."""
import asyncio
import base64
import datetime as dt
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

import httpx
import numpy as np
import pytest

from sensecap import polarvortex as pv

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

CLIM = pv.load_clim()
JAN1 = 1798761600   # 2027-01-01 00 UTC


# ---- GRIB2 ---------------------------------------------------------------------------------------------------------
def grib(values: np.ndarray, dec: int = 1) -> bytes:
    """Packs a small grid the way GFS does: groups of 7, second-order differences, two-byte first values."""
    def bits(vals, width):
        s = "".join(f"{int(v):0{width}b}" for v, in zip(vals)) if width else ""
        s += "0" * (-len(s) % 8)
        return bytes(int(s[i:i + 8], 2) for i in range(0, len(s), 8))

    def signed(v, n=2):
        return (abs(int(v)) | (1 << (8 * n - 1) if v < 0 else 0)).to_bytes(n, "big")
    nj, ni = values.shape
    x = np.rint(values.ravel() * 10 ** dec).astype(int)
    ref = int(x.min())
    x = x - ref
    d2 = x.copy()
    d2[2:] = x[2:] - 2 * x[1:-1] + x[:-2]
    low = int(d2[2:].min())
    d2[2:] -= low
    d2[:2] = 0
    groups = [d2[i:i + 7] for i in range(0, len(d2), 7)]
    refs = [g.min() for g in groups]
    widths = [int(g.max() - g.min()).bit_length() for g in groups]
    stream = "".join(f"{int(v - r):0{w}b}" for g, r, w in zip(groups, refs, widths) if w for v in g)
    stream += "0" * (-len(stream) % 8)
    data = signed(x[0]) + signed(x[1]) + signed(low) + bits(refs, 14) + bits(widths, 5) + bits([0] * len(groups), 3)
    data += bytes(int(stream[i:i + 8], 2) for i in range(0, len(stream), 8))

    def sec(no, body):
        return struct.pack(">IB", len(body) + 5, no) + body
    grid = bytearray(67)
    struct.pack_into(">H", grid, 7, 0)
    struct.pack_into(">II", grid, 25, ni, nj)
    pack = struct.pack(">IHf2s2sBBBB", ni * nj, 3, float(ref), b"\0\0", signed(dec), 14, 0, 1, 0) + b"\xff" * 8
    pack += struct.pack(">IBBIBIBBB", len(groups), 0, 5, 7, 1, len(groups[-1]), 3, 2, 2)
    body = sec(1, bytes(16)) + sec(3, bytes(grid)) + sec(4, bytes(29)) + sec(5, pack) + sec(6, b"\xff") + sec(7, data) + b"7777"
    return b"GRIB\0\0\0\x02" + struct.pack(">Q", 16 + len(body)) + body


def globe(f) -> np.ndarray:
    lat, lon = np.meshgrid(90.0 - np.arange(181), np.arange(360.0), indexing="ij")
    return np.broadcast_to(f(lat, lon), lat.shape).astype(np.float32)


def test_decode_packed_grid():
    rng = np.random.default_rng(3)
    a = np.round(40 * np.sin(np.arange(30) / 4)[None, :] - 9 + np.arange(5)[:, None] * 3.3 + rng.normal(0, 2, (5, 30)), 1)
    m = grib(a)
    assert np.abs(pv.decode(m) - a).max() < 1e-4
    assert [len(x) for x in pv.split_messages(m + m)] == [len(m)] * 2


def test_decode_refuses_broken_messages():
    m = grib(np.arange(20.0).reshape(4, 5) ** 1.5)
    for bad in (b"", b"<html>", m[:60], m[:-30], m[:16] + b"\0\0\0\0" + m[20:]):
        with pytest.raises((ValueError, struct.error, IndexError)):
            pv.decode(bad)


def idx(skip=()):
    rows, at, n = [], 0, 1
    for lev in (10, 50, 250):
        for name in ("HGT", "TMP", "RH", "UGRD", "VGRD", "ABSV"):
            if (name, lev) not in skip:
                rows.append(f"{n}:{at}:d=2027010100:{name}:{lev} mb:anl:")
                n += 1
            at += 1000
    return "\n".join(rows)


def test_ranges():
    r = pv.ranges(idx())
    assert r[10] == [(1000, 1999), (3000, 4999)] and r[250] == [(13000, 13999), (15000, 16999)]
    with pytest.raises(ValueError):
        pv.ranges(idx(skip={("VGRD", 50)}))
    with pytest.raises(ValueError):
        pv.ranges("<Error>NoSuchKey</Error>")


# ---- the globe on the screen ---------------------------------------------------------------------------------------
@pytest.mark.parametrize("pole", [0, 1])
def test_projection_round_trip(pole):
    lat, lon = np.array([61.0, 40, 75]) * (1 - 2 * pole), np.array([-70.0, 10, 150])
    la, lo = pv.to_globe(*pv.to_screen(lat, lon, pole), pole)
    assert np.allclose(la, lat) and np.allclose(lo, lon)


def test_west_wind_turns_the_right_way():
    t = globe(lambda la, lo: 273.15 - 50)
    west = globe(lambda la, lo: 30.0)
    calm = west * 0
    mid, low, high = pv.GN // 2, pv.GN - 6, 5
    g = pv.sampler(0).grids(west, calm, t, 0).astype(int) - 128
    assert g[0, low, mid] > 20 and g[0, high, mid] < -20 and g[1, mid, low] < -20     # anticlockwise from above
    g = pv.sampler(1).grids(west, calm, t, 0).astype(int) - 128
    assert g[0, low, mid] < -20 and g[0, high, mid] > 20 and g[1, mid, low] > 20      # clockwise in the south
    north = pv.sampler(0).grids(calm, west, t, 0).astype(int) - 128
    assert north[1, low, mid] < -20 and north[1, high, mid] > 20                      # towards the middle
    south = pv.sampler(1).grids(calm, west, t, 0).astype(int) - 128
    assert south[1, low, mid] > 20 and south[1, high, mid] < -20                      # away from it


def test_flow_straight_over_the_pole_and_temperature():
    # one vector everywhere near the pole, as u and v see it
    a = lambda lo: np.radians(lo - pv.DOWN[0])
    u, v = globe(lambda la, lo: 20 * np.cos(a(lo))), globe(lambda la, lo: -20 * np.sin(a(lo)))
    g = pv.sampler(0).grids(u, v, globe(lambda la, lo: 273.15 - 50), 0).astype(int)
    c = slice(pv.GN // 2 - 1, pv.GN // 2 + 2)
    speed = pv.GAIN * 20 ** pv.POWER
    assert np.all(abs(g[0, c, c] - 128 - speed) <= 2) and np.all(abs(g[1, c, c] - 128) <= 2)
    assert np.all(abs(g[2] - 127.5) <= 1)
    assert abs(pv.mean60(globe(lambda la, lo: np.where(la == 60, 10.0, 0)), 0) - 22.37) < 0.01
    assert pv.fastest(globe(lambda la, lo: np.where(la < 30, 90.0, 10)), u * 0, 0) < 23


# ---- NASA's tables and the words -----------------------------------------------------------------------------------
TABLE = """Name: 60N Zonal Mean Zonal Wind
Missing: -9999.0
Date            Data   Minimum     10%     30%    Mean     70%     90% Maximum
2026-12-29     31.04      1.02   14.71   33.44   38.34   47.87   54.04   64.32      0
2026-12-30     33.13     -0.69   15.44   31.39   37.39   46.45   54.95   62.30      6
2027-01-02     31.45    -15.82   10.93   29.35   36.24   47.51   54.81   63.53     60
2027-02-15   -9999.0    -19.97    1.94   13.78   23.28   31.83   46.11   65.96     -1
2027-02-16 broken line
"""


def test_ozone_watch_table():
    past, usual = pv.parse_ozone_watch(TABLE)
    assert past == {"2026-12-29": 31.04, "2026-12-30": 33.13}          # not NASA's own forecast, nor the gaps
    assert usual["02-15"] == [1.94, 13.78, 31.83, 46.11] and len(usual) == 4
    assert pv.parse_ozone_watch("<html>404</html>") == ({}, {})
    assert pv.season(0, dt.date(2027, 1, 1)) == 2026 and pv.season(0, dt.date(2026, 7, 1)) == 2026
    assert pv.season(1, dt.date(2027, 1, 1)) == 2027


def test_state_words():
    jan, jul, leap = dt.date(2027, 1, 15), dt.date(2027, 7, 15), dt.date(2028, 2, 29)
    assert [pv.state(CLIM, 0, jan, x) for x in (130, 80, 40, -1)] == ["S", "A", "W", "R"]
    assert pv.state(CLIM, 0, jul, -24) == "E" and pv.state(CLIM, 3, jan, -28) == "E"
    assert pv.state(CLIM, 0, dt.date(2027, 4, 1), -4) == "F"       # early turn to summer, not a warming
    assert pv.state(CLIM, 3, jul, -5) == "R" and pv.state(CLIM, 2, jan, 50) == "-"
    assert pv.usual(CLIM, 0, leap) == pv.usual(CLIM, 0, dt.date(2028, 2, 28))


def run_with(u60, cycle=JAN1):
    r = pv.Run(cycle)
    r.ok[:] = True
    r.u60[:] = u60
    return r


def test_note_names_the_day_of_the_reversal():
    k = np.arange(pv.NSTEPS)
    r = run_with(60 - k * 1.5)                       # below zero from step 41, January 11
    assert pv.note(r, CLIM, 0, 0).startswith("REVERSES JAN 1")
    assert pv.note(run_with(k - 20.0), CLIM, 0, 0).startswith("RECOVERS JAN")
    assert pv.note(run_with(50.0), CLIM, 0, 0) == "" and pv.note(r, CLIM, 2, 0) == ""
    assert pv.note(r, CLIM, 3, 0) == ""              # summer in the south
    assert pv.note(r, CLIM, 0, pv.NSTEPS + 9) == ""


# ---- loading and sending -------------------------------------------------------------------------------------------
def test_newest_cycle_and_failed_steps():
    asked = []

    def answer(req):
        asked.append(req)
        if req.method == "HEAD":
            return httpx.Response(200 if "20261231/12" in str(req.url) else 404)
        return httpx.Response(404)

    async def go():
        async with httpx.AsyncClient(transport=httpx.MockTransport(answer)) as http:
            c = await pv.newest_cycle(http, JAN1 + 3600)
            run = pv.Run(c)
            return c, await pv.load_run(http, run), run
    c, whole, run = asyncio.run(go())
    assert c == JAN1 - 12 * 3600 and not whole and not run.ok.any()


def test_load_step_end_to_end():
    u, v, t = (globe(lambda la, lo: x).round(1) for x in (30.0, 0.0, 223.2))
    wave = globe(lambda la, lo: 5 * np.sin(np.radians(lo))).round(1)
    blob = {"t": grib(t + wave), "uv": grib(u + wave) + grib(v + wave)}
    lines, at, n = [], 0, 1
    body = b""
    for lev in pv.LEVELS:
        for name, part in (("TMP", blob["t"]), ("RH", b"x" * 50), ("UGRD", grib(u + wave)), ("VGRD", grib(v + wave))):
            lines.append(f"{n}:{at}:d=2027010100:{name}:{lev} mb:anl:")
            n, at, body = n + 1, at + len(part), body + part
    lines.append(f"{n}:{at}:d=2027010100:END:0 mb:anl:")

    def answer(req):
        if str(req.url).endswith(".idx"):
            return httpx.Response(200, text="\n".join(lines))
        a, b = map(int, req.headers["Range"].split("=")[1].split("-"))
        return httpx.Response(206, content=body[a:b + 1])

    async def go():
        run = pv.Run(JAN1)
        async with httpx.AsyncClient(transport=httpx.MockTransport(answer)) as http:
            await pv.load_step(http, run, 3)
        return run
    run = asyncio.run(go())
    assert run.ok[3] and run.ok.sum() == 1 and abs(run.u60[0, 3] - 30 * pv.MPH) < 0.3


def test_cache_round_trip(tmp_path):
    r = run_with(12.0)
    r.grids[2, 5] = 7
    r.save(tmp_path / "run.npz")
    b = pv.Run.load(tmp_path / "run.npz")
    assert b.cycle == r.cycle and np.array_equal(b.grids, r.grids) and b.ok.all()
    (tmp_path / "bad.npz").write_bytes(b"not a zip")
    assert pv.Run.load(tmp_path / "bad.npz") is None and pv.Run.load(tmp_path / "none.npz") is None
    assert r.usable(JAN1 + 3600) and not r.usable(JAN1 - 3600) and not r.usable(JAN1 + 15 * 86400)


def test_past_keeps_old_days_when_nasa_is_down(tmp_path):
    p = pv.Past(tmp_path / "past.json")

    async def go(code):
        async with httpx.AsyncClient(transport=httpx.MockTransport(lambda r: httpx.Response(code, text=TABLE))) as http:
            await p.refresh(http, dt.date(2027, 1, 1))
    asyncio.run(go(200))
    assert abs(p.mph(0, dt.date(2026, 12, 29)) - 31.04 * pv.MPH) < 0.01 and p.mph(2, dt.date(2026, 12, 29)) is None
    asyncio.run(go(503))
    again = pv.Past(tmp_path / "past.json")
    assert again.mph(4, dt.date(2026, 12, 30)) is not None and not p.due()


def test_sender_shown_set_first_and_nothing_twice(tmp_path):
    r = run_with(60.0, cycle=int(time.time()) // 21600 * 21600 - 6 * 3600)
    s, past = pv.Sender(), pv.Past(tmp_path / "none.json")
    lines = s.lines(r, CLIM, past, "OK")
    assert lines[0].startswith("run\t") and lines[-1].startswith("now\t") and max(map(len, lines)) < 2000
    assert sum(len(x) + 1 for x in lines) < 32000
    assert s.lines(r, CLIM, past, "OK") == []
    seen = []
    while grids := s.next_grids(r, 4):
        s.grids.update(grids)
        seen += grids
        assert sum(len(pv.field_line(r, a, k)) + 1 for _, a, k in grids) < 32000
    assert len(seen) == len(set(seen)) == pv.NSETS * pv.NSTEPS
    assert {x[1] for x in seen[:pv.NSTEPS]} == {4} and seen[0][2] == 1      # from now on first
    assert len(base64.b64decode(pv.field_line(r, 0, 0).split("\t")[3])) == 3 * pv.GN ** 2
    assert pv.status_of(None, True) == "WAITING" and pv.status_of(None, False) == "NO DATA"
    assert pv.status_of(r, False) == "OK" and pv.status_of(run_with(1.0, 1), False) == "OLD"


# ---- the firmware ----------------------------------------------------------------------------------------------------
HARNESS = r"""
#include "polarvortex.h"
#include <cstdio>
#include <fstream>
#include <sstream>
using namespace polarvortex;
static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); bad++; } } while (0)
static void run(int ms) { for (int t = 0; t < ms; t += 40) { frame(); esphome::fake_ms += 40; } }
static void press(int x, int y, int ms = 80) { px::touch_down(x, y); run(ms); px::touch_up(); run(80); }
static void swipe(int x0, int y0, int x1, int y1) {
  px::touch_down(x0, y0); run(40); px::touch_move(x1, y1); run(40); px::touch_up(); run(80);
}
static long lit() { long n = 0; for (int i = 0; i < W * H; i++) n += trails[i] > 20; return n; }
static std::string b64(int value) {
  static const char *A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string s;
  for (int i = 0; i < NODES; i++) {
    uint32_t v = value << 16 | value << 8 | value;
    s += A[v >> 18], s += A[v >> 12 & 63], s += A[v >> 6 & 63], s += A[v & 63];
  }
  return s;
}
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  esphome::fake_ms = 5000;
  px::begin(&panel);
  init();
  run(400);                       // nothing from the PC yet
  CHECK(report() == "v0" && lit() == 0 && last_h(0) < 0);
  swipe(300, 200, 100, 200), press(400, 440), press(240, 240);   // touches without data do no harm
  CHECK(report() == "v1");
  press(240, 240), press(240, 240);
  CHECK(report() == "v0");
  // junk of every kind
  for (const char *s : {"", "\n\n", "f", "f\t", "f\t0", "f\t99\t0\tAAAA", "f\t0\t-3\tAAAA", "f\t0\t0\tAAAA", "f\t0\t0\t", "wind", "wind\t0",
                        "wind\t77\t1,2\tSS", "wind\t-1\t1\tS", "days\tx", "days\t5", "band\t0\t,,:,5", "past\t0\tx,,x", "note\t0", "info", "run", "zzz\t1\t2"})
    update(s);
  run(200);
  CHECK(last_h(0) < 0);
  std::ifstream f(argv[1], std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  update(ss.str());
  run(3000);
  CHECK(lit() > 15000 && last_h(0) == 64 * 6.0f);
  CHECK(play_h > now_play() + 6);                 // plays by itself
  float h = play_h;
  swipe(300, 200, 100, 200);
  CHECK(fabsf(play_h - h - 24) < 3);
  h = play_h, run(5000);
  CHECK(play_h == h);                             // stays there a while
  swipe(100, 200, 300, 200);
  CHECK(fabsf(h - play_h - 24) < 0.1f);
  swipe(240, 300, 240, 100);
  CHECK(fabsf(play_h - now_play()) < 0.1f);
  swipe(100, 200, 300, 200);
  CHECK(play_h >= now_play() - 0.1f);             // never before now
  px::touch_down(400, 440), run(80), px::touch_move(440, 430), run(80), px::touch_move(479, 300), run(900), px::touch_up(), run(80);
  CHECK(play_h == 64 * 6.0f && report() == "v0" && !menu);       // dragged to the end, no tap or hold out of it
  run(26000);
  CHECK(play_h < 200);                            // and round again
  press(240, 240, 900);
  CHECK(menu);
  press(100, 360);
  CHECK(menu && pace == 0);                       // OFF
  press(340, 270);
  CHECK(!menu && report() == "v3");               // south
  run(4000);
  CHECK(fabsf(play_h - now_play()) < 0.1f && lit() > 5000);
  press(240, 240, 900), press(460, 20);
  CHECK(!menu && report() == "v3");               // outside the buttons: just closes
  press(240, 240, 900), press(100, 270), press(240, 240, 900), press(420, 360), press(240, 240, 900);
  CHECK(menu && pace == 3);
  run(61000);
  CHECK(!menu);                                   // closes by itself
  // the next run, 12 hours on: what is here moves two steps down and the last two are missing until they come
  uint8_t was = grid(0, 9)[500];
  char t[80];
  snprintf(t, sizeof t, "run\t%u\t65\nnow\t10", (unsigned) base_time + 43200);
  update(t);
  CHECK(grid(0, 7)[500] == was && have[0][62] && !have[0][63] && last_h(0) == 62 * 6.0f);
  run(3000);
  update("f\t0\t63\t" + b64(140) + "\nf\t0\t64\t" + b64(140));
  CHECK(last_h(0) == 64 * 6.0f && grid(0, 64)[0] == 140);
  update("run\t5\t65\n");                         // a clock far off drops everything rather than mixing days
  run(500);
  CHECK(last_h(0) < 0);
  printf(bad ? "FAILED\n" : "ok\n");
  return bad;
}
"""


@pytest.mark.skipif(not shutil.which("clang++"), reason="needs clang++")
def test_firmware(tmp_path):
    for name, body in fw_sim.STUBS.items():
        p = tmp_path / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (tmp_path / "t.cpp").write_text(HARNESS, encoding="utf-8")
    exe = tmp_path / "t.exe"
    subprocess.run(["clang++", "-std=c++17", "-O1", "-w", f"-I{tmp_path / 'stubs'}", f"-I{FIRMWARE}",
                    str(tmp_path / "t.cpp"), "-o", str(exe)], check=True)
    r = run_with(60 - np.arange(pv.NSTEPS) * 1.5)
    yy, xx = np.mgrid[0:pv.GN, 0:pv.GN] - pv.GN // 2
    for k in range(pv.NSTEPS):                     # a whirl round the middle
        r.grids[:, k] = np.stack([128 + yy * 3, 128 - xx * 3, 60 + k + abs(xx)])
    r.now = lambda t=None: 1.0
    lines = pv.info_lines(r, CLIM, pv.Past(tmp_path / "none.json"), "OK")
    text = "\n".join([f"run\t{JAN1}\t{pv.NSTEPS}", *lines, "now\t10",
                      *(pv.field_line(r, s, k) for s in range(pv.NSETS) for k in range(pv.NSTEPS))])
    (tmp_path / "data.txt").write_text(text, encoding="utf-8", newline="\n")
    out = subprocess.run([str(exe), str(tmp_path / "data.txt")], capture_output=True, text=True, timeout=300)
    assert out.stdout.strip().endswith("ok"), out.stdout + out.stderr
