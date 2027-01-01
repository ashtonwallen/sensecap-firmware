"""Apollo 11 (firmware/apollo11.h and its packed data): the transcripts are read as typed, the packed words, lists and
pictures are whole, the flight path agrees with what was read out during the mission, and the firmware unpacks the words
exactly, keeps its place across a restart and answers touches as the guide says.

The firmware is compiled on the PC with clang++ (those tests are skipped without it). Nothing here uses the network or
the downloaded sources."""
import io
import json
import re
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

import pytest
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import apollo11_list as lists  # noqa: E402
import apollo11_words as words  # noqa: E402
import fw_sim  # noqa: E402
from apollo11_preview import open_pictures, parts  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

s = lists.s
HEAD = (FIRMWARE / "apollo11_data.h").read_text(encoding="utf-8")
BLOB, PARTS = parts()
VOICES = re.findall(r'^    \{"(.*)", ([0-3])\},$', HEAD[HEAD.index("VOICES[]"):HEAD.index("struct Photo")], re.M)


# ---- reading the transcripts ----------------------------------------------------------------------------------------
TEC = """<pre>(GOSS NET 1)  Tape 70/5  Page 379
04 13 24 48 CDR (TRANQ)
THAT'S ONE SMALL STEP FOR (A) MAN, ONE
GIANT LEAP FOR MANKIND.
04 13 24 50 CC
Roger. &amp; out *** Three asterisks denote clipping of words and phrases.
04 99 99 99 LMP
... - - never mind
04 13 25 10 CMP (COLUMBIA)
First words. 04 13 25 2l CC (EAGLE) Second call run in.
</pre>"""


def test_transcript_is_kept_as_typed():
    calls = words.settle(words.split_run_in(words.parse_tec(TEC)))
    assert calls[0] == words.Call(s("109:24:48"), "CDR", "THAT'S ONE SMALL STEP FOR (A) MAN, ONE GIANT LEAP FOR MANKIND.", "TRANQ")
    assert calls[1].text == "Roger. & out"                                   # the page's footnote isn't speech
    assert calls[2].text == "... - - never mind" and not calls[2].sure       # a mistyped time goes between its neighbours
    assert calls[1].t <= calls[2].t <= calls[3].t
    assert [c.text for c in calls[3:]] == ["First words.", "Second call run in."]
    assert calls[4].t == s("109:25:21") and calls[4].who == "CC"


def test_odd_transcripts_do_no_harm():
    assert words.parse_tec("") == [] and words.settle([]) == [] and words.split_run_in([]) == []
    assert words.parse_tec("words before any time\n\n(GOSS NET 1) Tape 1/1") == []
    assert words.parse_pao("") == []


def test_commentary_pages():
    raw = ("APOLLO 11 MISSION COMMENTARY 7/20/69 CDT 9:56 GET 109:24 TAPE 363/1\nPAO\nFirst of it.\nCC\nRoger.\n"
           "APOLLO 11 MISSION COMMENTARY 7/20/69 CDT 9:56 GET 109:24 TAPE 363/2\nstill Roger.\nEND OF TAPE\n")
    lines = words.parse_pao(raw)
    assert [(x.who, x.text) for x in lines] == [("PAO", "First of it."), ("CC", "Roger. still Roger.")]
    assert lines[0].get == s("109:24") and lines[0].tape == 363


# ---- the packed data -------------------------------------------------------------------------------------------------
def packed_words():
    at, size = PARTS[1]
    b = BLOB[at:at + size]
    blocks, calls = struct.unpack_from("<II", b)
    out, body = [], 8 + blocks * 16
    for i in range(blocks):
        t, off, packed, raw, n, first = struct.unpack_from("<iIHHHH", b, 8 + i * 16)
        d = zlib.decompress(b[body + off:body + off + packed], -15)
        assert len(d) == raw and first == len(out)
        p = n * 8
        for k in range(n):
            ct, voice, flags, size_ = struct.unpack_from("<iBBH", d, k * 8)
            out.append((ct, voice, flags, d[p:p + size_].decode("latin1")))
            p += size_
        assert p == raw and out[first][0] == t
    assert len(out) == calls
    return out


CALLS = packed_words()


def said(t, text):
    return any(a == s(t) and text in b for a, _, _, b in CALLS)


def test_words_are_whole_and_in_order():
    assert len(CALLS) > 9000
    assert all(a[0] <= b[0] for a, b in zip(CALLS, CALLS[1:]))
    assert CALLS[0][0] == lists.START and CALLS[-1][0] < lists.END
    assert all(c[1] < len(VOICES) and c[3].strip() for c in CALLS)
    assert all(32 <= ord(ch) < 127 or ch in "\xa2\xe9" for c in CALLS for ch in c[3])


def test_quotes_are_at_their_second():
    assert said("109:24:48", "THAT'S ONE SMALL STEP FOR (A) MAN, ONE GIANT LEAP FOR MANKIND.")
    assert said("102:45:40", "CONTACT LIGHT.") and said("102:46:04", "THE EAGLE HAS LANDED.")
    assert said("102:45:59", "Houston, Tranquility Base here.") and said("102:38:30", "It's a 1202.")
    assert said("0:00:01", "LIFTOFF. We have a liftoff") and said("-0:03:00", "T-3 minutes and counting.")
    last = [c for c in CALLS if c[0] < 0]
    assert last[-1][3].startswith("6, 5, 4, 3, 2, 1, zero") and last[-1][0] == -6


def test_lists_run_in_order_and_fit_the_mission():
    for rows in (lists.PLAN, lists.MOMENTS, lists.DESCENT):
        ts = [r[0] for r in rows]
        assert ts == sorted(ts) and len(set(ts)) == len(ts)
    assert all(lists.START <= t < lists.END for t, _ in lists.MOMENTS) and len(lists.MOMENTS) == 12
    assert len({p.id for p in lists.PHOTOS}) == len(lists.PHOTOS) == HEAD.count(', "AS11-') + HEAD.count(', "S69-') + \
        len(re.findall(r', "(?:KSC-)?69PC-', HEAD))
    assert lists.DESCENT[-1] == (s("102:45:40"), 0)


def test_pictures_open_at_the_size_the_firmware_expects():
    sizes = [Image.open(io.BytesIO(BLOB[a:a + n])).size for a, n in PARTS if BLOB[a:a + 2] == b"\xff\xd8"]
    assert sizes == [(1024, 512)] * 3 + [(27 * 128, 240)] + [(256, 480)] * 27 + [(480, 480)] * len(lists.PHOTOS)
    for a, n in PARTS:
        im = Image.open(io.BytesIO(BLOB[a:a + n])) if BLOB[a:a + 2] == b"\xff\xd8" else None
        assert im is None or not im.info.get("progressive")       # the chip's decoder only knows the plain kind
    assert len(BLOB) < 2_800_000                                  # more would not fit beside the program


def test_catalog_entry():
    p = json.loads((FIRMWARE.parent / "logs/pending/apollo11.json").read_text(encoding="utf-8")) \
        if (FIRMWARE.parent / "logs/pending/apollo11.json").exists() else None
    if p is None:
        pytest.skip("the pending entry has been merged and cleared")
    assert p["catalog"]["companion"] is None and (FIRMWARE.parent / p["catalog"]["yaml"]).exists()
    assert str(len(lists.PHOTOS)) in p["catalog"]["about"]


# ---- the firmware on the PC ------------------------------------------------------------------------------------------
HARNESS = r"""
#include "apollo11.h"
#include <fstream>
#include <iostream>
using namespace apollo11;
static void run(int ms) { for (int t = 0; t < ms; t += 33) { frame(); esphome::fake_ms += 33; } }
static void tap(int x, int y) { px::touch_down(x, y); run(66); px::touch_up(); run(100); }
static void hold(int x, int y) { px::touch_down(x, y); run(900); px::touch_up(); run(100); }
static void swipe(int x0, int x1) { px::touch_down(x0, 200); run(66); px::touch_move(x1, 200); run(66); px::touch_up(); run(100); }
static void drag(int y0, int y1) { px::touch_down(240, y0); run(66); px::touch_move(240, y1); run(66); px::touch_up(); run(100); }
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  esphome::fake_ms = 1000;
  px::begin(&panel);
  if (getenv("A11_UNIX")) pc_unix = atoll(getenv("A11_UNIX")) * 1000;
  init();
  std::string what = argc > 1 ? argv[1] : "", line;
  if (what == "words") {
    FILE *o = fopen(argv[2], "wb");
    for (int i = 0; i < words.calls; i++) {
      const Call c = words.get(i);
      fprintf(o, "%d %d %d ", (int) c.t, c.voice, c.len), fwrite(c.text, 1, c.len, o), fputc('\n', o);
      if (i % 97 == 0 && words.at(c.t) < i) return 3;
    }
    fclose(o);
    return words.broken ? 2 : 0;
  }
  if (what == "damage") {  // packed text with bytes changed must neither crash nor write past its room
    std::string bad((const char *) words.body, 20000);
    static uint8_t out[33000 + 64];
    for (int k = 0; k < 400; k++) {
      std::string b = bad;
      for (int j = 0; j < 3; j++) b[px::rnd() % 9000] = (char) px::rnd();
      memset(out + 33000, 0x5A, 64);
      Inflate z;
      z.in = (const uint8_t *) b.data(), z.end = z.in + 9000, z.out = out, z.cap = 33000;
      z.run();
      for (int j = 0; j < 64; j++) if (out[33000 + j] != 0x5A) return 4;
    }
    return 0;
  }
  if (what == "widths") {
    for (const auto &p : PHOTOS) printf("photo %d %s\n", width(SMALL, p.caption), p.caption);
    for (const auto &p : PLAN) printf("plan %d %s\n", width(CAPTION, p.name), p.name), printf("typed %d %s\n", width(TYPED, p.name), p.name);
    for (const auto &p : MOMENTS) printf("moment%d %d %s\n", (int) (&p - MOMENTS) % 2, width(SMALL, p.name), p.name);
    for (const auto &p : VOICES) printf("voice %d %s\n", width(SMALL, p.name), p.name);
    return 0;
  }
  while (std::getline(std::cin, line)) {
    int a = 0, b = 0;
    double t = 0;
    char w[20] = "";
    sscanf(line.c_str(), "%19s", w);
    const std::string c = w;
    if (c == "at") { sscanf(line.c_str(), "at %lf", &t); set_time(t), hand_until = now_ms, fresh = true; }
    if (c == "run" && sscanf(line.c_str(), "run %d", &a)) run(a);
    if (c == "tap" && sscanf(line.c_str(), "tap %d %d", &a, &b)) tap(a, b);
    if (c == "hold" && sscanf(line.c_str(), "hold %d %d", &a, &b)) hold(a, b);
    if (c == "swipe" && sscanf(line.c_str(), "swipe %d %d", &a, &b)) swipe(a, b);
    if (c == "drag" && sscanf(line.c_str(), "drag %d %d", &a, &b)) drag(a, b);
    if (c == "view" && sscanf(line.c_str(), "view %d", &a)) hand_view = (View) a, hand_until = now_ms + 600000;
    if (c == "ink" && sscanf(line.c_str(), "ink %d %d", &a, &b)) {  // how many pixels are drawn on in some rows
      int n = 0;
      for (int i = a * 480; i < b * 480; i++) n += ink[i] >> 4 > 7;
      printf("ink=%d\n", n);
    }
    if (c == "ground" && sscanf(line.c_str(), "ground %d", &a)) {  // frames that had to stop for a whole piece of ground
      int stalls = 0, pieces = 0;
      for (int ms = 0; ms < a; ms += 33) {
        const int32_t was = ground.making, left = was == NONE ? DEEP : DEEP - ground.made;
        int32_t have[4];
        memcpy(have, ground.have, sizeof(have));
        frame(), esphome::fake_ms += 33;
        for (int i = 0; i < 4; i++)
          if (ground.have[i] != have[i] && ground.have[i] != NONE) pieces++, stalls += left > 48;
      }
      printf("pieces=%d stalls=%d\n", pieces, stalls);
    }
    if (c == "path" && sscanf(line.c_str(), "path %lf", &t)) {
      const Now n = now_at(t);
      printf("earth=%f moon=%f mph=%f lon=%f\n", n.earth_mi, n.moon_mi, n.mph, n.turn.lon);
    } else if (c == "?") {
      printf("%s sparks=%d scroll=%.0f\n", report().c_str(), nsparks, scroll);
    }
  }
  return 0;
}
"""
# Choices kept in a file, so that a second run of the program is a restart of the board.
PREFS = """#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
namespace esphome {
struct ESPPreferenceObject {
  template <class T> bool save(const T *v) {
    FILE *f = fopen(getenv("A11_PREFS"), "wb");
    if (!f) return false;
    fwrite(v, sizeof(T), 1, f), fclose(f);
    return true;
  }
  template <class T> bool load(T *v) {
    FILE *f = fopen(getenv("A11_PREFS"), "rb");
    if (!f) return false;
    const bool ok = fread(v, sizeof(T), 1, f) == 1;
    fclose(f);
    return ok;
  }
};
struct Prefs { template <class T> ESPPreferenceObject make_preference(uint32_t, bool = false) { return {}; } };
inline Prefs *global_preferences = new Prefs();
}
"""


@pytest.fixture(scope="session")
def board(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    work = tmp_path_factory.mktemp("apollo11")
    for name, body in {**fw_sim.STUBS, "esphome/core/preferences.h": PREFS}.items():
        p = work / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (work / "main.cpp").write_text(HARNESS, encoding="utf-8")
    exe = work / "a11.exe"
    r = subprocess.run(["clang++", "-std=c++17", "-O1", "-w", f"-I{work / 'stubs'}", f"-I{FIRMWARE}",
                        str(work / "main.cpp"), "-o", str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr[-3000:]
    open_pictures(work)

    def go(*script, args=(), prefs="none", unix=None):
        import os
        env = {**os.environ, "APOLLO11_RAW": work.as_posix(), "A11_PREFS": str(work / prefs)}
        if unix:
            env["A11_UNIX"] = str(unix)
        if prefs == "none":
            (work / prefs).unlink(missing_ok=True)
        r = subprocess.run([str(exe), *args], input="\n".join(script) + "\n", capture_output=True, text=True, env=env, timeout=300)
        assert r.returncode == 0, (r.returncode, r.stderr[-500:])
        return [dict(x.split("=", 1) for x in line.split() if "=" in x) for line in r.stdout.splitlines()] \
            if not args else r.stdout.splitlines()
    go.work = work
    return go


def test_firmware_unpacks_every_word(board):
    out = board.work / "words.txt"
    board(args=("words", str(out)))
    lines = out.read_bytes().decode("latin1").split("\n")[:-1]
    assert lines == [f"{t} {v} {len(x)} {x}" for t, v, _, x in CALLS]


def test_damaged_words_do_no_harm(board):
    board(args=("damage",))


def test_every_name_fits_the_screen(board):
    for line in board(args=("widths",)):
        kind, w, text = line.split(" ", 2)
        assert 0 < int(w) <= {"photo": 472, "plan": 456, "typed": 350, "moment0": 204, "moment1": 224, "voice": 440}[kind], text


def test_path_agrees_with_what_was_read_out(board):
    nm = 1.150779
    lost = int(re.search(r"HIDDEN\[\] = \{[^{]*\{(\d+),", HEAD)[1])      # "309 nautical miles at LOS": no time was given
    read = [("19:43", "earth", 87409 * nm, 60), ("45:28", "moon", 69810 * nm, 60), (lost, "moon", 309 * nm, 25),
            ("145:00", "moon", 25857 * nm, 60), ("109:24:48", "moon", 60 * nm, 4)]
    got = board(*[f"path {t if isinstance(t, int) else s(t)}" for t, *_ in read])
    for (t, key, miles, off), g in zip(read, got):
        assert abs(float(g[key]) - miles) < off, (t, g)
    # speeds Public Affairs gave, in feet per second: from the Earth on the way out, then from the Moon
    for t, fps, off in (("19:43", 5930, 10), ("47:41", 3544, 10), ("60:37", 3023, 10), ("148:58", 4017, 10), (lost, 7664, 40), ("145:00", 4338, 25)):
        assert abs(float(board(f"path {t if isinstance(t, int) else s(t)}")[0]["mph"]) * 5280 / 3600 - fps) < off
    pad, sea = board("path -600", f"path {s('196:00')}")
    assert float(pad["earth"]) == float(pad["mph"]) == float(sea["earth"]) == float(sea["mph"]) == 0


def test_climb_goes_as_it_was_measured(board):
    # SP-4029, ascent data: height in feet at the speed of sound and at the greatest pressure, then speed over the ground at the cutoffs
    sound, pressure, first, second = board("path 66.3", "path 83", "path 162", "path 548.5")
    assert abs(float(sound["earth"]) * 5280 - 25_736) < 1500 and 600 < float(sound["mph"]) < 860
    assert abs(float(pressure["earth"]) * 5280 - 44_512) < 1500
    assert abs(float(first["mph"]) * 5280 / 3600 / 7883 - 1) < 0.05 and abs(float(second["mph"]) * 5280 / 3600 / 21_377 - 1) < 0.05
    slow = [float(x["mph"]) for x in board(*[f"path {t}" for t in range(2, 162, 4)])]
    assert slow[2] < 120 and all(b > a * 0.97 for a, b in zip(slow, slow[1:]))      # it was slow off the pad, and only gained


def test_radio_goes_when_houston_said():
    spans = [(int(a), int(b)) for a, b in re.findall(r"\{(\d+), (\d+)\}", HEAD[HEAD.index("HIDDEN[]"):HEAD.index("struct Height")])]
    assert len(spans) == 31
    for lost, back in (("101:28", "102:15"), ("107:23:03", "108:09:06")):
        assert any(abs(a - s(lost)) < 75 and abs(b - s(back)) < 75 for a, b in spans)


def test_radio_stays_while_eagle_is_on_the_moon(board):
    r = board(*[c for t in ("76:00", "101:40", "107:30", "109:24:20") for c in (f"at {s(t)}", "run 100", "?")])
    spans = [(int(a), int(b)) for a, b in re.findall(r"\{(\d+), (\d+)\}", HEAD[HEAD.index("HIDDEN[]"):HEAD.index("struct Height")])]
    behind = [any(a <= s(t) < b for a, b in spans) for t in ("107:30", "109:24:20")]
    assert behind == [True, True]                                      # Columbia, while Armstrong is at the ladder
    assert [x["radio"] for x in r] == ["0", "0", "1", "1"]


def test_starts_before_liftoff_and_runs_in_real_time(board):
    a, b = board("run 500", "?", "run 9000", "?")
    assert a["at"] == "-0:03:10" and a["view"] == "1" and a["broken"] == "0"
    assert abs(float(b["t"]) - float(a["t"]) - 9) < 0.1


def test_begins_again_at_the_end(board):
    a, = board(f"at {lists.END - 2}", "run 4000", "?")
    assert lists.START <= float(a["t"]) < lists.START + 5


def test_tap_goes_through_the_views(board):
    r = board(f"at {s('40:00')}", "view 1", "run 100", "?", *["tap 240 200", "?"] * 6)
    assert [x["view"] for x in r] == ["1", "6", "2", "3", "4", "5", "1"]


def test_a_card_comes_first_and_any_touch_ends_it(board):
    title, _, photo = board("run 1500", "ink 190 260", "?", "swipe 400 100", "ink 190 260")
    assert int(title["ink"]) > 1500 and int(photo["ink"]) == 0                       # APOLLO 11, then the photograph
    date, _, after = board("run 200", "hold 240 240", f"tap 100 {58 + 2 * 42 + 20}", "run 300", "ink 96 289", "?", "run 3000", "ink 96 289")
    assert 100 < int(date["ink"]) < 1500 < int(after["ink"])


def test_ships_are_drawn_at_every_moment(board):
    """Every quarter of an hour, and around each event: something is drawn, and the lettering keeps to its own rows."""
    times = set(range(lists.START + 5, lists.END - 5, 900)) | {t + d for t, _ in lists.PLAN for d in (-3, 3, 40)}
    times |= set(range(-20, 720, 9)) | set(range(s("102:32"), s("102:47"), 11)) | set(range(s("195:03"), s("195:33"), 17))
    times = sorted(t for t in times if lists.START <= t < lists.END - 5)
    got = board(*[c for t in times for c in (f"at {t}", "view 6", "run 66", "ink 96 289")])
    thin = [(t, g["ink"]) for t, g in zip(times, got) if int(g["ink"]) < 400]
    assert len(got) == len(times) and not thin, thin[:10]


def test_engines_burn_when_the_plan_says():
    ship = (FIRMWARE / "apollo11_ship.h").read_text(encoding="utf-8")
    on = [s(f"{h}:{int(m):02d}:{int(float(x)):02d}") for h, m, x in re.findall(r"\{at\((\d+), (\d+), ([\d.]+)\), at\(", ship)]
    plan = {n: t for t, n in lists.PLAN}
    for name in ("Translunar injection", "Evasive maneuver", "Lunar orbit insertion", "Second orbit burn", "Separation maneuver",
                 "Descent orbit insertion", "Powered descent", "Lunar liftoff", "Transearth injection"):
        assert any(abs(t - plan[name]) <= 2 for t in on), name
    assert on == sorted(on)


def test_swipe_shows_only_photographs_already_taken(board):
    r = board(f"at {s('20:00')}", "view 1", "run 100", "?", "swipe 400 100", "?", "swipe 100 400", "?", "swipe 400 100", "?",
              *["swipe 100 400"] * 30, "?")
    live = [i for i, p in enumerate(sorted(lists.PHOTOS, key=lambda p: p.t)) if p.t <= s("20:00")][-1]
    assert [int(x["photo"]) for x in r] == [live, live, live - 1, live, 0]


def test_menu_jumps_and_settings(board):
    opened, landed = board("run 200", "hold 240 240", "?", f"tap 100 {58 + 2 * 42 + 20}", "run 200", "?")
    assert opened["menu"] == "1" and landed["menu"] == "0"
    assert abs(float(landed["t"]) - s("102:32")) < 2 and landed["view"] == "6"      # the drawing of the descent
    a, b, c = board("run 200", "hold 240 240", "tap 400 345", "?", "tap 400 395", "?", "tap 400 445", "?")
    assert (a["choice"], b["skip"], c["press"]) == ("1", "1", "0") and c["menu"] == "1"
    closed, = board("run 200", "hold 240 240", "tap 440 20", "?")
    assert closed["menu"] == "0"


def test_lists_scroll_but_not_past_now(board):
    a, b, c = board(f"at {s('40:00')}", "view 5", "run 100", "?", "drag 120 320", "?", *["drag 400 100"] * 2, "?")
    assert float(a["scroll"]) == 0 and float(b["scroll"]) == 200 and float(c["scroll"]) == 0


def test_radio_dots(board):
    far, hid = board(f"at {s('50:00')}", "view 3", "run 200", "?", f"at {s('98:00')}", "view 3", "run 200", "?")
    assert int(far["sparks"]) >= 1 and hid["sparks"] == "0"


def test_skipping_silences_stops_before_the_next_words(board):
    # 40:00 is in the crew's second sleep: nothing is said for a long time
    start = s("40:00")
    after = next(t for t, *_ in CALLS if t > start + 60)
    fast, = board("hold 240 240", "tap 400 395", "tap 440 20", f"at {start}", "run 20000", "?")
    assert float(fast["pace"]) > 20 and start + 300 < float(fast["t"]) < after
    need = int((after - start) / 60 * 1000) + 14000
    near, = board("hold 240 240", "tap 400 395", "tap 440 20", f"at {start}", f"run {need}", "?")
    assert float(near["pace"]) < 2 and after - 8 < float(near["t"]) < after + 15


def test_keeps_its_place_across_a_restart(board):
    (board.work / "kept").unlink(missing_ok=True)
    now = 1_800_000_000
    a, = board("run 200", "hold 240 240", "tap 400 395", "tap 400 445", f"tap 100 {58 + 2 * 42 + 20}", "run 2000", "?", prefs="kept", unix=now)
    b, = board("run 200", "?", prefs="kept", unix=now + 3600)           # an hour without power
    assert abs(float(b["t"]) - float(a["t"]) - 3600) < 5
    assert (b["skip"], b["press"]) == ("1", "0")
    c, = board("run 200", "?", prefs="kept")                            # no network: from where it was last kept
    assert abs(float(c["t"]) - s("102:32")) < 60 or abs(float(c["t"]) - float(b["t"])) < 60


@pytest.mark.parametrize("when, view", [("20:00", 0), ("20:00", 2), ("98:30", 2), ("98:30", 3), ("150:00", 3), ("102:40", 6)])
def test_restart_in_any_view(board, when, view):
    """The first picture after a start comes before the maps are open, whatever view was left on."""
    (board.work / "again").unlink(missing_ok=True)
    now = 1_800_000_000
    picks = ["tap 400 345"] * [0, 1, 6, 2, 3, 4, 5].index(view)                   # the order the menu goes through them
    board("run 200", "hold 240 240", *picks, "tap 440 20", f"at {s(when)}", "run 400", prefs="again", unix=now)
    a, = board("run 400", "?", prefs="again", unix=now + 60)
    assert abs(float(a["t"]) - s(when) - 60) < 5 and a["broken"] == "0" and a["choice"] == str(view)
    assert view == 0 or a["view"] == str(view)


def test_ground_is_made_ahead_of_time(board):
    real, fast = board(f"at {s('98:30')}", "view 2", "run 1000", "ground 400000",
                       "hold 240 240", "tap 400 395", "tap 440 20", f"at {s('93:45')}", "view 2", "run 12000", "ground 15000")
    assert int(real["pieces"]) >= 2 and real["stalls"] == "0"
    assert int(fast["pieces"]) >= 1 and fast["stalls"] == "0"


def test_restart_after_skipping_silences(board):
    (board.work / "skipped").unlink(missing_ok=True)
    start, now = s("40:00"), 1_800_000_000
    after = next(t for t, *_ in CALLS if t > start + 60)
    script = ["run 200", "hold 240 240", "tap 400 395", "tap 440 20", f"at {start}"]
    half, = board(*script, "run 200000", "?", prefs="skipped", unix=now)          # the power goes while it is skipping
    back, = board("run 200", "?", prefs="skipped", unix=now + 201)
    assert float(half["t"]) > start + 2 * 3600 and -5 < float(half["t"]) - float(back["t"]) < 3700
    (board.work / "skipped").unlink()
    done, = board(*script, f"run {int((after - start) / 60 * 1000) + 14000}", "?", prefs="skipped", unix=now)
    later = now + (after - start) // 60 + 15
    back, = board("run 200", "?", prefs="skipped", unix=later)                     # and when it has just finished
    assert float(done["pace"]) < 2 and abs(float(back["t"]) - float(done["t"])) < 320
