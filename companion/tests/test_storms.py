"""Famous Storms (firmware/storms.h and its packed data): the firmware unpacks exactly what storms_pack.py packed, the
shipped data is whole and sensible for all sixteen storms, damaged data does no harm, the streams follow the wind, and
touches do what the guide says. The firmware is compiled on the PC with clang++ (those tests are skipped without it).
Nothing here uses the network or the downloaded cut-outs."""
import json
import re
import shutil
import struct
import subprocess
import sys
import zlib
from datetime import datetime, timedelta, timezone
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fw_sim  # noqa: E402
import storms_fetch  # noqa: E402
import storms_pack  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402
from storms_list import MAP_H, MAP_W, STORMS, TEXT  # noqa: E402

INDEX = (FIRMWARE / "storms_index.h").read_text(encoding="utf-8")
BIN = (FIRMWARE / "storms" / "storms.bin").read_bytes()

HARNESS = r"""
#include "storms.h"
#include <fstream>
#include <iterator>
#include <vector>
using namespace storms;
static void run(int ms) { for (int t = 0; t < ms; t += 33) { frame(); esphome::fake_ms += 33; } }
static void press(int x, int y, int ms) { px::touch_down(x, y); run(ms); px::touch_up(); run(100); }
static void swipe(int x0, int x1) {
  px::touch_down(x0, 200); run(66); px::touch_move(x1, 200); run(66); px::touch_up(); run(100);
}
static void pick(int i) { press(240, 200, 900); press(100 + i / 8 * 236, 24 + i % 8 * 45, 100); run(3400); }
static std::vector<uint8_t> slurp(const char *p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), {}};
}
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  esphome::fake_ms = 1000;
  px::begin(&panel);
  init();
  std::string what = argv[1];
  if (what == "weather" || what == "map") {  // unpack a stream from a file and write what comes out
    std::vector<uint8_t> in = slurp(argv[2]);
    FILE *o = fopen(argv[3], "wb");
    if (what == "map") {
      unpack_map(in.data(), (uint32_t) in.size());
      for (int y = 0; y < MAP_H; y++) for (int x = 0; x < W; x++) fputc(nib_at(geo, x, y), o);
    } else {
      open_weather(in.data(), (uint32_t) in.size(), atoi(argv[4]));
      int n = 0;
      while (!un->done && n++ < 100000) unpack_block();
      fwrite(wx, 4, un->hours * NODES, o);
      printf("%d %d", un->done, n);
    }
    fclose(o);
  } else if (what == "all") {  // every storm: bytes left over, strongest wind, wettest and snowiest node, map classes
    for (int i = 0; i < NSTORMS; i++) {
      const Storm &q = STORMS[i];
      unpack_map(storms_bin + q.map_at, q.map_len);
      int kinds = 0;
      for (int k = 0; k < W * MAP_H / 2; k++) kinds |= 1 << (geo[k] & 15) | 1 << (geo[k] >> 4);
      open_weather(storms_bin + q.wx_at, q.wx_len, q.hours);
      while (!un->done) unpack_block();
      float w = 0;
      int r = 0, s = 0;
      for (int k = 0; k < STORMS[i].hours * NODES; k++)
        w = std::max(w, hypotf(wx[k].u - 128.0f, wx[k].v - 128.0f)), r = std::max<int>(r, wx[k].r), s = std::max<int>(s, wx[k].s);
      printf("%d %f %d %d %d\n", (int) (un->in.end - un->in.p), w * WIND * 2.23694f, r, s, kinds);
    }
  } else if (what == "drift") {  // an even wind carries a particle the way and distance it should
    run(3400);
    for (int k = 0; k < NODES; k++) cur[k] = {(uint8_t) (128 + 50), (uint8_t) (128 + 50), 60, 0};
    Particle &p = parts[0];
    p = {100, 300, 20, 250, 15, 0};
    for (int k = 0; k < 20; k++) step_particles(1);
    printf("%f %f %f", p.x - 100, p.y - 300, 20 * 50 * pace[70]);
  } else if (what == "touch") {
    run(3400);
    int first = storm;
    swipe(360, 120); run(3400);
    int fwd = storm;
    swipe(120, 360); run(3400);
    int back = storm;
    printf("%d %d ", fwd - first, back - first);
    press(graph_x(20), 450, 100);               // a tap on the timeline goes there
    printf("%d ", fabsf(clock_h - 20) < 1.5f);
    px::touch_down(graph_x(20), 450);           // a drag follows the finger, off the strip too, and stops at the ends
    px::touch_move(graph_x(30), 300); run(66);
    printf("%d ", fabsf(clock_h - 30) < 1);
    px::touch_move(479, 470); run(66);
    printf("%d ", clock_h == now_on().hours - 1);
    px::touch_move(0, 470); run(66);
    printf("%d ", clock_h == 0);
    px::touch_up(); run(100);
    press(24, 455, 100);                        // stop: the clock stands, the streams don't
    float h = clock_h;
    float px0 = parts[7].x, py0 = parts[7].y;
    run(3000);
    printf("%d %d ", clock_h == h && !playing, parts[7].x != px0 || parts[7].y != py0);
    press(24, 455, 100);
    run(3000);
    printf("%d ", clock_h > h);
    press(240, 200, 100);
    printf("%d ", facts);
    press(240, 200, 100);
    printf("%d ", facts);
    press(240, 200, 100); run(21000);           // the facts close by themselves
    printf("%d ", facts);
    press(240, 200, 900);
    printf("%d ", mode == LIST);
    press(SET_X + 2 * SET_W + 40, SET_Y + 20, 100);
    press(SET_X + 2 * SET_W + 40, SET_Y + SET_H + 22, 100);
    printf("%d %d %d ", speed, after, mode == LIST);
    press(100, 24 + 3 * 45, 100); run(3400);    // fourth in the first column
    printf("%d %d ", storm, mode == PLAY);
    press(240, 200, 900); run(61000);           // a forgotten list closes
    printf("%d", mode == PLAY);
  } else if (what == "order") {  // what follows the end of a storm, in each setting, from the last one
    for (int a = 0; a < 3; a++) {
      speed = 2, after = a;
      pick(NSTORMS - 1);
      float end = now_on().hours - 1;
      press(graph_x(end - 1), 450, 100);
      run(5000);
      printf("%d ", storm == NSTORMS - 1);     // still there, showing its last hour
      run(2500 + 3500);
      printf("%d %d ", storm, clock_h < 10);
    }
  } else if (what == "notes") {  // shortest time a note is up, over every storm at full speed, and how many were shown
    int least = 99999, seen = 0;
    speed = 2;
    for (int i = 0; i < NSTORMS; i++) {
      pick(i);
      int was = -1, since = 0;
      for (int t = 0; storm == i && clock_h < now_on().hours - 1 && t < 200000; t += 33) {
        run(33);
        if (shown_note == was) continue;
        if (was >= 0) least = std::min(least, t - since);
        seen += shown_note >= 0, was = shown_note, since = t;
      }
    }
    printf("%d %d", least, seen);
  } else if (what == "saved") {  // what a restart finds, then a choice of each kind
    printf("%d %d %d", want, speed, after);
    run(3400);
    press(240, 200, 900);
    press(SET_X + 10, SET_Y + 20, 100);
    press(SET_X + SET_W + 10, SET_Y + SET_H + 22, 100);
    press(340, 24 + 6 * 45, 100); run(3400);
    swipe(120, 360); run(3400);
  } else if (what == "hold") {  // a hold on the title, and touches while a storm opens, leave everything working
    press(240, 200, 900);
    press(240, 450, 100);
    swipe(360, 120);
    run(200);
    swipe(360, 120);
    press(240, 200, 900);
    press(240, 200, 900);
    run(4000);
    printf("%d %d", mode == PLAY, want);
  }
  return 0;
}
"""


PREFS = """#pragma once
#include <cstdint>
#include <cstdio>
namespace esphome {
struct ESPPreferenceObject {
  template <class T> bool save(const T *v) { FILE *f = fopen("prefs", "wb"); fwrite(v, sizeof(T), 1, f); fclose(f); return true; }
  template <class T> bool load(T *v) {
    FILE *f = fopen("prefs", "rb");
    if (!f) return false;
    bool ok = fread(v, sizeof(T), 1, f) == 1;
    fclose(f);
    return ok;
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
    work = tmp_path_factory.mktemp("storms")
    for name, body in {**fw_sim.STUBS, "esphome/core/preferences.h": PREFS}.items():
        p = work / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (work / "t.cpp").write_text(HARNESS, encoding="utf-8")
    exe = work / "t.exe"
    r = subprocess.run(["clang++", "-std=c++17", "-O2", "-w", f"-I{work / 'stubs'}", f"-I{FIRMWARE}",
                        str(work / "t.cpp"), "-o", str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr[-3000:]

    def run(*args, keep=False):
        if not keep:
            (work / "prefs").unlink(missing_ok=True)
        out = subprocess.run([str(exe), *map(str, args)], capture_output=True, text=True, timeout=120, cwd=work)
        assert out.returncode == 0, (out.returncode, out.stderr)
        return [float(v) for v in out.stdout.split()]
    return run


def made_up_weather(hours: int) -> dict:
    """A round storm crossing the grid, with rain on one side and snow on the other."""
    t, y, x = np.mgrid[0:hours, 0:storms_pack.GY, 0:storms_pack.GX].astype(float)
    dx, dy = x - 20 - t * 1.5, y - 36
    r = np.hypot(dx, dy) + 3
    wet = np.clip(200 - 6 * r, 0, 255)
    rng = np.random.default_rng(1)
    f = {"u": 128 - 900 * dy / r ** 1.6, "v": 128 - 900 * dx / r ** 1.6, "r": wet * (dx > 0), "s": wet * (dx <= 0),
         "p": 160 - 400 / r}
    return {k: np.clip(a + rng.normal(0, 1, a.shape), 0, 255).round().astype(np.uint8) for k, a in f.items()}


def test_firmware_unpacks_what_was_packed(sim, tmp_path):
    hours = 21                                     # not a whole number of 8-hour blocks
    f = made_up_weather(hours)
    stream, back = storms_pack.code_fields(f)
    (tmp_path / "in").write_bytes(stream)
    assert sim("weather", tmp_path / "in", tmp_path / "out", hours)[0] == 1
    got = np.fromfile(tmp_path / "out", np.uint8).reshape(hours, storms_pack.GY, storms_pack.GX, 4)
    for i, ch in enumerate("uvrs"):
        assert np.abs(got[..., i].astype(int) - back[ch]).max() <= 1, ch          # float and double may round apart
        assert np.abs(got[..., i].astype(int) - f[ch]).mean() < 3, ch


def test_firmware_unpacks_the_map(sim, tmp_path):
    rng = np.random.default_rng(2)
    g = np.zeros((MAP_H, MAP_W), np.uint8)
    for _ in range(300):
        y, x, h, w = rng.integers(0, (MAP_H, MAP_W, 90, 90))
        g[y:y + h, x:x + w] = rng.integers(0, 6)
    (tmp_path / "in").write_bytes(storms_pack.code_map(g))
    sim("map", tmp_path / "in", tmp_path / "out")
    assert (np.fromfile(tmp_path / "out", np.uint8).reshape(MAP_H, MAP_W) == g).all()


@pytest.mark.parametrize("cut", [0, 1, 50, 900])
def test_damaged_weather_ends_and_does_no_harm(sim, tmp_path, cut):
    stream, _ = storms_pack.code_fields(made_up_weather(16))
    bad = bytearray(stream[:cut])
    if cut == 900:
        bad[100:140] = bytes(b ^ 0xA5 for b in bad[100:140])
    (tmp_path / "in").write_bytes(bad)
    done, blocks = sim("weather", tmp_path / "in", tmp_path / "out", 16)
    assert done == 1 and blocks == 2 * 5 * 9 * 11


def test_shipped_data_matches_its_index():
    size, crc = re.search(r"BIN_SIZE = (\d+), BIN_CRC = 0x(\w+)u", INDEX).groups()
    assert len(BIN) == int(size) and zlib.crc32(BIN) == int(crc, 16)
    assert len(BIN) < 2_500_000                    # the app has 3.9 MB, and the rest of it takes about 1
    rows = re.findall(r'\{"(\w+)", "([^"]+)", "(\w+)", (-?\d+), (\d{4}), (-?\d+), (\d+), (\d+), (\d+), (\d+), (\d+),', INDEX)
    assert [r[0] for r in rows] == [s.id for s in STORMS] and len(rows) == 16
    at = 0
    for st, r in zip(STORMS, rows):
        start = datetime(1970, 1, 1, tzinfo=timezone.utc) + timedelta(hours=int(r[5]))
        assert start == st.t0.replace(tzinfo=timezone.utc) and int(r[4]) == st.t0.year and int(r[6]) == st.hours
        assert int(r[7]) == at and int(r[9]) == at + int(r[8])
        at = int(r[9]) + int(r[10])
    assert at == len(BIN)


def test_all_storms_unpack_whole(sim):
    v = np.array(sim("all")).reshape(16, 5)
    assert (v[:, 0] >= 0).all() and (v[:, 0] <= 4).all(), v[:, 0]     # every byte used, give or take the coder's tail
    assert (v[:, 1] > 40).all() and (v[:, 1] < 115).all(), v[:, 1]    # mph
    assert (v[:, 2] > 50).all()                                       # rain in every one
    assert (v[:, 4].astype(int) & ~0b111111 == 0).all()               # the map has only its six classes
    snow = {s.id: n for s, n in zip(STORMS, v[:, 3])}
    assert snow["bliz78"] > 60 and snow["super1993"] > 60 and snow["katrina2005"] < 12 and snow["tip1979"] < 12


def test_tracks_and_texts():
    for st in STORMS:
        tr = np.array(re.search(rf"T_{st.id}\[\] = {{([^}}]*)}}", INDEX)[1].split(","), int).reshape(-1, 4)
        assert len(tr) == st.hours
        on = tr[:, 2] > 0
        assert on.sum() > 30 and (tr[on, 2] > 9000).all() and (tr[on, 2] < 10200).all() and (tr[on, 3] < 115).all()
        assert np.diff(np.flatnonzero(on)).max() == 1          # one stretch, without gaps
        step = np.hypot(*np.diff(tr[on][:, :2] / 10, axis=0).T)
        assert step.max() < 40, (st.id, step.max())          # pixels an hour: no leaps from one low to another
        tx = TEXT[st.id]
        assert len(tx.facts) == 5 and len(tx.notes) >= 5
        hours = [storms_pack.note_hour(st, when) for when, _ in tx.notes]
        assert hours == sorted(hours) and hours[0] >= 0 and hours[-1] < st.hours
        for s in [tx.name, *tx.facts, *(n for _, n in tx.notes)]:
            storms_pack.check(s.replace("{low}", "999"), 38)
        assert all(f'"{n}"' in INDEX for _, n in tx.notes)       # storms_pack.py was run after the last change
    with pytest.raises(SystemExit):
        storms_pack.check("lower case", 38)
    with pytest.raises(SystemExit):
        storms_pack.check("X" * 39, 38)


def test_projection_goes_there_and_back():
    for st in STORMS:
        assert np.allclose(st.xy(st.lat, st.lon)[:2], (MAP_W / 2, MAP_H / 2))
        for x, y in ((0, 0), (MAP_W, 0), (30, MAP_H)):
            assert np.allclose(st.xy(*st.latlon(x, y))[:2], (x, y), atol=0.01)


def test_streams_follow_the_wind(sim):
    dx, dy, far = sim("drift")
    assert abs(dx - far) < 0.5 and abs(dy + far) < 0.5 and far > 10, (dx, dy, far)


def test_touches(sim):
    v = sim("touch")
    assert v == [1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 1, 2, 2, 1, 3, 1, 1], v   # in the order of the harness


def test_every_note_can_be_read(sim):
    least, seen = sim("notes")
    assert least > 3300 and seen == sum(len(t.notes) for t in TEXT.values()), (least, seen)


def test_what_comes_after_a_storm(sim):
    v = sim("order")
    assert v[:3] == [1, 0, 1]                                  # by date: round to the first
    assert v[3] == 1 and v[4] != 15 and v[5] == 1              # shuffle: any other
    assert v[6:] == [1, 15, 1]                                 # repeat: the same one from its start


def test_choices_survive_a_restart(sim):
    assert sim("saved") == [11, 1, 0]                          # a new screen: Storm of the Century, normal, by date
    assert sim("saved", keep=True) == [13, 0, 1]               # Sandy picked, then back to Yasi; slow; shuffle


def test_touches_while_opening(sim):
    assert sim("hold") == [1, -1]


# ---- the download tool ---------------------------------------------------------------------------------------------
def era5_file(a: np.ndarray, order: list[int]) -> bytes:
    """A blosc chunk as ARCO-ERA5 lays them out: byte-shuffled, in blocks that may be stored in any order. The
    streams are stored uncompressed, which blosc allows and which saves needing lz4 here."""
    raw, size = a.astype("<f4").tobytes(), storms_fetch.BLOCK
    parts = [raw[i:i + size] for i in range(0, len(raw), size)]
    starts, body, at = [0] * len(parts), b"", 16 + 4 * len(parts)
    for b in order:
        flat = np.frombuffer(parts[b], np.uint8).reshape(-1, 4).T.tobytes()
        n = 4 if len(parts[b]) == size else 1
        k = len(flat) // n
        piece = b"".join(struct.pack("<i", k) + flat[i * k:(i + 1) * k] for i in range(n))
        starts[b] = at
        body, at = body + piece, at + len(piece)
    return struct.pack("<BBBBiii", 2, 1, 0x21, 4, len(raw), size, at) + struct.pack(f"<{len(parts)}i", *starts) + body


class Web:
    """Stands in for httpx.Client: serves one file by ranges, failing the first few times."""
    def __init__(self, file, fail=0):
        self.file, self.fail, self.sent = file, fail, 0

    def get(self, url, headers=None):
        class R:
            status_code, content = 503, b""
        if self.fail:
            self.fail -= 1
            return R
        a, b = map(int, headers["Range"][6:].split("-"))
        R.status_code, R.content = 206, self.file[a:b + 1]
        self.sent += len(R.content)
        return R


def test_download_reads_only_the_rows_it_needs(monkeypatch):
    monkeypatch.setattr(storms_fetch.time, "sleep", lambda s: None)
    lat, lon = np.mgrid[0:storms_fetch.NLAT, 0:storms_fetch.NLON]
    globe = (lat * 2000 + lon).astype(np.float32)
    n = -(-globe.nbytes // storms_fetch.BLOCK)
    web = Web(era5_file(globe, list(np.random.default_rng(3).permutation(n))), fail=2)
    for j0, j1 in ((100, 180), (0, 3), (700, 720)):
        assert (storms_fetch.rows(web, "u", 1000, j0, j1) == globe[j0:j1 + 1]).all()
    web = Web(era5_file(globe, list(range(n))))
    storms_fetch.rows(web, "u", 1000, 100, 180)
    assert web.sent < len(web.file) / 3


def test_download_gives_up_on_a_dead_server(monkeypatch):
    monkeypatch.setattr(storms_fetch.time, "sleep", lambda s: None)
    with pytest.raises(RuntimeError, match="503"):
        storms_fetch.rows(Web(b"", fail=99), "u", 1000, 0, 3)
    assert storms_fetch.hour_index(datetime(1978, 2, 6, 12, tzinfo=timezone.utc)) == (78 * 365 + 19 + 36) * 24 + 12


def test_catalog_and_guide():
    flasher = FIRMWARE.parent / "flasher"
    e = next(f for f in json.loads((flasher / "catalog.json").read_text(encoding="utf-8"))["firmwares"] if f["id"] == "storms")
    assert e["companion"] is None and (FIRMWARE.parent / e["yaml"]).exists()
    assert "understates" in json.dumps(json.loads((flasher / "guides.json").read_text(encoding="utf-8"))["storms"])
