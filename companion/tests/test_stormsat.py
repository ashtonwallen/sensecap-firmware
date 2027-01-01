"""Storm Satellite: reading the sources' lists, working out the next picture, preparing and packing pictures, what is sent
when, and the firmware's touch and data paths (firmware/stormsat.h compiled on the PC with clang++, skipped without it).
No network."""
import asyncio
import io
import shutil
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path

import httpx
import numpy as np
import pytest
from PIL import Image

from sensecap import stormsat as ss
from sensecap import stormsat_map as sm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fw_sim  # noqa: E402
import stormsat_preview  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

T0 = 1798790400   # 2027-01-01 08:00 UTC
LIVE = ss.PLACES[0]
NE = next(p for p in ss.PLACES if p.key == "ne")


def live_name(t, centre="38N-75W", size="1000x1000"):
    return f"{ss.unstamp(t, True)}_GOES19-ABI-MESO-GEOCOLOR-{centre}-{size}.jpg"


def page(names):
    return "<html>" + "".join(f'<a href="{n}">{n}</a> 01-Jan-2027\n' for n in names) + "</html>"


def jpeg(a):
    b = io.BytesIO()
    Image.fromarray(a).save(b, "JPEG", quality=90)
    return b.getvalue()


# ---- lists -----------------------------------------------------------------------------------------------------------------
def test_stamps_go_both_ways():
    assert ss.stamp("20270010800") == T0
    assert ss.stamp("20270010800261") == T0 + 26
    assert ss.unstamp(T0 + 26, True) == "2027001080026" and ss.unstamp(T0, False) == "20270010800"


def test_listing_keeps_the_right_size_in_order():
    names = [live_name(T0 + 86), live_name(T0 + 26), live_name(T0 + 26, size="500x500"), "thumbnail.jpg", "latest.jpg",
             "1000x1000.jpg", live_name(T0 + 26).replace("2027001", "2027999"), "../"]
    got = ss.parse_listing(page(names), "1000x1000")
    assert [f.t for f in got] == [T0 + 26, T0 + 86]
    assert got[0].centre == "38N-75W" and got[0].name == live_name(T0 + 26)
    assert ss.parse_listing("<html>502 Bad Gateway</html>", "1000x1000") == [] == ss.parse_listing("", "1000x1000")


def test_listing_of_a_fixed_view():
    n = "20270010801_GOES19-ABI-ne-GEOCOLOR-1200x1200.jpg"
    f, = ss.parse_listing(page([n, n.replace("1200x1200", "600x600")]), "1200x1200")
    assert (f.t, f.centre) == (T0 + 60, "")
    assert ss.next_names([f], 300) == ["20270010806_GOES19-ABI-ne-GEOCOLOR-1200x1200.jpg"]


def test_next_live_picture_tries_the_usual_seconds_first():
    frames = [ss.Frame(T0 + 60 * i + (28 if i % 10 == 3 else 26), live_name(T0 + 60 * i + 26), "38N-75W") for i in range(20)]
    assert ss.next_names(frames, 60) == [live_name(T0 + 1226), live_name(T0 + 1228)]


def test_a_moved_sector_waits_for_enough_pictures():
    old = [ss.Frame(T0 + 60 * i, "", "38N-75W") for i in range(40)]
    new = [ss.Frame(T0 + 60 * (40 + i), "", "26N-90W") for i in range(20)]
    assert ss.newest_run(old + new[:5])[-1].centre == "38N-75W"
    assert ss.newest_run(old + new) == new
    assert ss.newest_run(new[:3]) == new[:3] and ss.newest_run([]) == []


def test_plan_is_newest_first_and_steady():
    frames = [ss.Frame(T0 + 60 * i + 26) for i in range(600)]
    assert [f.t for f in ss.plan(frames, 60, 1, 144)[:2]] == [frames[-1].t, frames[-2].t]
    long = ss.plan(frames, 60, 3, 144)
    assert len(long) == 144 and {a.t - b.t for a, b in zip(long, long[1:])} == {180}
    later = ss.plan(frames + [ss.Frame(T0 + 36026)], 60, 3, 144)
    assert set(later[1:]) <= set(long) or set(later) == set(long)      # one more picture doesn't change the others
    gap = frames[:100] + [ss.Frame(f.t + 5 * 3600) for f in frames[100:150]]
    assert len(ss.plan(gap, 60, 1, 144)) == 50


def test_times_of_the_web_map_sources():
    eum = '<Dimension name="time" default="x" units="ISO8601">2026-12-01T00:00:00.000Z/2027-01-01T08:00:00.000Z/PT10M</Dimension>'
    got = ss.times_eum(eum, "x")
    assert got[-1].t == T0 and got[-1].t - got[0].t == 3 * 86400
    assert ss.times_eum("<html/>", "x") == [] == ss.times_eum('<Dimension name="time">soon</Dimension>', "x")
    gibs = "<Domain>2027-01-01T07:00:00Z/2027-01-01T07:30:00Z/PT10M,2027-01-01T08:00:00Z/2027-01-01T08:00:00Z/PT10M</Domain>"
    assert [f.t - T0 for f in ss.times_gibs(gibs)] == [-3600, -3000, -2400, -1800, 0]
    assert ss.times_gibs("") == [] == ss.times_gibs("<Domain></Domain>")


def test_names_of_places():
    assert ss.parse_centre("38N-75W") == (38, -75) and ss.parse_centre("14S-171E") == (-14, 171)
    assert ss.parse_centre("999S-999W") is None and ss.parse_centre("") is None
    assert ss.region(38, -75) == "MID-ATLANTIC" and ss.region(28, -82) == "FLORIDA" and ss.region(-18, -179) == "FIJI"
    assert all(len(r[2]) <= 20 and r[2] == r[2].upper() for r in ss.REGIONS)


# ---- asking for new pictures -------------------------------------------------------------------------------------------------
class Star:
    """NOAA's server: the live sector's files, and what was asked."""
    def __init__(self, upto):
        self.names, self.asked, self.down = [live_name(t) for t in upto], [], False

    def __call__(self, req):
        self.asked.append((req.method, req.url.path.rsplit("/", 1)[-1]))
        if self.down:
            return httpx.Response(503)
        if req.url.path.endswith("/"):
            return httpx.Response(200, text=page(self.names))
        return httpx.Response(200 if self.asked[-1][1] in self.names else 404)


def feed_of(star, monkeypatch, now):
    clock = [now]
    monkeypatch.setattr(ss.time, "time", lambda: clock[0])
    return ss.Feed(LIVE, 0, httpx.AsyncClient(transport=httpx.MockTransport(star))), clock


def test_poll_guesses_the_next_name_instead_of_listing(monkeypatch):
    star = Star([T0 + 60 * i + 26 for i in range(30)])
    f, clock = feed_of(star, monkeypatch, T0 + 29 * 60 + 60)

    async def go():
        await f.refresh()
        assert await f.poll() == [] and len(star.asked) == 1        # too early to ask
        clock[0] += 120
        assert await f.poll() == []
        star.names.append(live_name(T0 + 1826))
        clock[0] += 15
        got = await f.poll()
        assert [g.t for g in got] == [T0 + 1826] and f.frames[-1] == got[0]
        assert [m for m, _ in star.asked].count("GET") == 1
    asyncio.run(go())


def test_poll_reads_the_list_when_guessing_fails(monkeypatch):
    star = Star([T0 + 60 * i + 26 for i in range(30)])
    f, clock = feed_of(star, monkeypatch, T0 + 29 * 60 + 60)

    async def go():
        await f.refresh()
        star.names += [live_name(T0 + 60 * i + 26, "30N-90W") for i in range(30, 40)]      # moved
        clock[0] += 600
        got = await f.poll()
        assert len(got) == 10 and got[-1].centre == "30N-90W"
        star.down = True
        clock[0] += 2000
        with pytest.raises(ss.SourceDown):
            await f.poll()
        n = len(star.asked)
        clock[0] += 15
        assert await f.poll() == [] and len(star.asked) == n        # not asked again at once
    asyncio.run(go())


# ---- pictures ------------------------------------------------------------------------------------------------------------------
def test_infrared_colors_become_degrees_in_order():
    way = [0x404040, 0x808080, 0xC8C8C8, 0x00D0E8, 0x0070B0, 0x000080, 0x008040, 0x00F000, 0xB0FF00, 0xFFFF00, 0xFF6000, 0xF00000]
    a = np.zeros((12, 12 * 12, 3), np.uint8)
    for i, c in enumerate(way):
        a[:, i * 12:i * 12 + 12] = [c >> 16, c >> 8 & 255, c & 255]
    t = ss.degrees(a, "noaa")[6, 6::12]
    assert np.all(np.diff(t) < 0), t
    assert ss.degrees(np.full((8, 8, 3), 255, np.uint8), "eum").max() < -75
    sea, top = ss.paint_infrared(np.array([[15.0, -42.0]]))[0]
    assert sea.max() < 70 and top.min() > 240


def test_black_beside_red_is_cold():
    a = np.full((60, 60, 3), 90, np.uint8)
    a[15:45, 15:45] = (250, 10, 10)
    a[27:33, 27:33] = (8, 8, 8)
    t = ss.degrees(a, "noaa")
    assert t[30, 30] < -75 and t[5, 5] > 0


def test_bad_pictures_are_refused():
    good = np.random.default_rng(1).integers(0, 255, (1000, 1000, 3), np.uint8)
    assert ss.prepare(LIVE, 0, T0, [jpeg(good)], None).shape == (480, 480, 3)
    with pytest.raises(ValueError):
        ss.prepare(LIVE, 0, T0, [jpeg(good[:500, :500])], None)
    with pytest.raises(ValueError):
        ss.prepare(LIVE, 0, T0, [jpeg(np.zeros((1000, 1000, 3), np.uint8))], None)
    with pytest.raises(OSError):
        ss.prepare(LIVE, 0, T0, [b"<html>not a picture"], None)


def test_full_disk_is_the_earth_on_black():
    p = next(q for q in ss.PLACES if q.key == "fde")
    a = ss.prepare(p, 0, T0, [jpeg(np.full((678, 678, 3), 200, np.uint8))], None)
    assert a[2, 2].max() == 0 and a[475, 240].max() == 0 and a[240, 240].min() > 190


def test_encoded_picture_fits_its_slot():
    rng = np.random.default_rng(2)
    smooth = np.broadcast_to(np.linspace(0, 255, 480).astype(np.uint8)[:, None, None], (480, 480, 3))
    for a in (smooth, np.clip(smooth + rng.normal(0, 18, (480, 480, 3)), 0, 255).astype(np.uint8)):
        b = ss.encode(a)
        n0, n1 = struct.unpack("<HH", b[:4])
        assert len(b) == 4 + n0 + n1 <= ss.SLOT
        assert Image.open(io.BytesIO(b[4:4 + n0])).size == (480, 240) == Image.open(io.BytesIO(b[4 + n0:])).size
    with pytest.raises(ValueError):
        ss.encode(rng.integers(0, 255, (480, 480, 3), np.uint8).repeat(1, 0) // 128 * 255)


def test_map_lines_pack_row_by_row():
    a = np.zeros((480, 480), np.uint8)
    a[3, 7], a[3, 479], a[479, 0] = 15, 4, 9
    b = np.frombuffer(ss.pack_lines(a), "<u2")
    assert b[3] == 0 and b[4] == 2 and b[479] == 2 and b[480] == 3
    assert [(v & 511, v >> 9) for v in b[481:]] == [(7, 15), (479, 4), (0, 9)]
    assert len(ss.pack_lines(np.random.default_rng(0).integers(1, 15, (480, 480), np.uint8))) <= ss.SLOT


def test_noaa_lines_come_off_and_cloud_stays():
    rng, frames = np.random.default_rng(5), []
    for i in range(8):
        a = np.full((200, 200, 3), 40, np.uint8)
        y, x = rng.integers(0, 150, 2)
        a[y:y + 50, x:x + 50] = 235           # a cloud, elsewhere each time
        a[100, :] = a[:, 60] = 250            # the line, always there
        frames.append(a)
    m = sm.still_lines(frames)
    assert m[100].mean() > 0.95 and m[:, 60].mean() > 0.95 and m.mean() < 0.05
    b = sm.take_off(np.where(np.arange(200)[:, None, None] == 100, 250, 40).repeat(200, 1).repeat(3, 2).astype(np.uint8), m)
    assert b[100, 120:].max() < 60


def test_satellite_view_goes_both_ways():
    p = sm.Fixed(-75, -0.1, 0.12, 28e-6)
    x, y = p.to(np.array([38.0]), np.array([-77.0]))
    lat, lon = p.back(float(x[0]), float(y[0]))
    assert abs(lat - 38) < 0.01 and abs(lon + 77) < 0.01
    assert np.isnan(p.to(np.array([0.0]), np.array([100.0]))[0][0]) and p.back(-5000, -5000) is None
    assert abs(sm.distance(40.7, -74, 34.05, -118.25) - 2445) < 15


# ---- what is sent ----------------------------------------------------------------------------------------------------------------
def test_pieces_fit_a_message_and_go_together_again():
    data = np.random.default_rng(3).integers(0, 255, ss.SLOT, np.uint8).tobytes()
    got = b""
    for m in ss.pieces(7, "f", T0, data):
        assert len(m) < 32768
        head, _, body = m.partition("\n")
        assert head.split("\t")[:4] == ["D", "7", "f", str(T0)] and int(head.split("\t")[4]) == len(got)
        got += stormsat_preview.unpack6(body)
    assert got[:len(data)] == data


def test_facts_say_since_only_when_known():
    frames = [ss.Frame(T0 - 86400), ss.Frame(T0)]
    assert any("SINCE DEC 31" in s for s in ss.facts(LIVE, ss.Kit(miles=580), frames, True))
    assert not any("SINCE" in s for s in ss.facts(LIVE, ss.Kit(), frames, False))
    for p in ss.PLACES:
        assert all(len(s) <= 44 for s in ss.facts(p, ss.Kit(miles=3000), frames, True))


class FakeScreen:
    """Takes messages and reports back as the firmware does."""
    def __init__(self):
        self.connected, self.connects, self.got, self.relay = asyncio.Event(), 1, [], None
        self.connected.set()
        self.loop = self.held = self.received = 0

    def report(self, want=(0, 0, 0), boot=5):
        self.relay.report.take(f"v{want[0]} b{want[1]} n{want[2]} k{boot} c145 l{self.loop} g{self.held} a{self.received}")

    async def send(self, text):
        self.got.append(text)
        f = text.split("\n")[0].split("\t")
        if f[0] == "L":
            self.loop, self.held = int(f[1]), 0
        if f[0] == "D" and f[2] == "f" and int(f[4]) + ss.CHUNK // 4 * 3 >= int(f[5]):
            self.held, self.received = self.held + 1, self.received + 1
        if self.relay:
            self.report(self.relay.report.want or (0, 0, 0), self.relay.report.boot)
        return True


@pytest.fixture
def relay(monkeypatch, tmp_path):
    monkeypatch.setattr(sm, "CACHE", tmp_path)
    now = int(time.time()) // 60 * 60
    star = Star([now - 60 * i + 26 for i in range(300, 1, -1)])
    http = httpx.AsyncClient(transport=httpx.MockTransport(star))
    screen = FakeScreen()
    r = ss.Relay(screen, http)
    screen.relay, r.star = r, star

    async def kit(p, band, frames):
        return ss.Kit(lines=ss.pack_lines(np.zeros((480, 480), np.uint8)), miles=580)

    async def picture(p, band, f, kit):
        return struct.pack("<HH", 3, 3) + b"abcdef" * 5000
    monkeypatch.setattr(r.shop, "kit", kit)
    monkeypatch.setattr(r.shop, "picture", picture)
    return r


def kinds(got):
    return [m.split("\t")[0][0] + (m.split("\t")[2] if m[0] == "D" else "") for m in got]


def test_a_loop_is_sent_newest_first(relay):
    async def go():
        relay.screen.report()
        job = asyncio.create_task(relay.play((0, 0, 0)))
        await asyncio.sleep(0.6)
        assert not job.done()
        job.cancel()
    asyncio.run(go())
    got = relay.screen.got
    assert kinds(got)[:5] == ["P", "L", "S", "Dm", "Df"]
    f = got[1].split("\t")
    assert f[2:7] == ["0", "0", "0", "60", "144"] and f[7] == "MID-ATLANTIC" and f[9] == "0" and "580 MILES ACROSS" in f[11]
    times = list(dict.fromkeys(int(m.split("\t")[3]) for m in got if m.startswith("D") and "\tf\t" in m[:20]))
    assert len(times) == 144 and times == sorted(times, reverse=True)
    rows = got[0].split("\n")[1:]
    assert len(rows) == len(ss.PLACES) and rows[0] == "1\tMID-ATLANTIC\tEVERY MINUTE\t0"


def test_stopped_sector_is_marked(relay):
    relay.star.names = [live_name(ss.stamp(n[:13]) - 2 * 86400) for n in relay.star.names[:60]]

    async def go():
        relay.screen.report()
        job = asyncio.create_task(relay.play((0, 0, 0)))
        await asyncio.sleep(0.5)
        job.cancel()
    asyncio.run(go())
    rows, loop = relay.screen.got[0].split("\n")[1:], relay.screen.got[1].split("\t")
    assert rows[0].startswith("1\tMID-ATLANTIC\tSTOPPED ") and rows[0].endswith("\t1")
    assert loop[6] == "60" and loop[9] == "1"


def test_source_down_is_told_and_choices_switch(relay):
    relay.star.down = True

    async def go():
        job = asyncio.create_task(relay.run())
        relay.screen.report()
        await asyncio.sleep(0.5)
        assert any(m.startswith("S\t0\t2\tNO SOURCE") for m in relay.screen.got)
        relay.star.down = False
        relay.screen.got.clear()
        relay.screen.report((0, 1, 0))                 # another choice is tried at once
        await asyncio.sleep(0.8)
        job.cancel()
        await asyncio.gather(job, return_exceptions=True)
    asyncio.run(go())
    assert any(m.startswith("S\t") for m in relay.screen.got)


def test_short_dropout_does_not_send_the_loop_again(relay, monkeypatch):
    real = asyncio.sleep
    monkeypatch.setattr(ss.asyncio, "sleep", lambda s: real(s / 50))

    async def go():
        job = asyncio.create_task(relay.run())
        relay.screen.report()
        await real(0.8)
        relay.screen.connected.clear()
        await real(0.3)
        relay.screen.connects += 1
        relay.screen.connected.set()
        relay.screen.report()
        await real(0.5)
        assert sum(m.startswith("L") for m in relay.screen.got) == 1 and not job.done()
        relay.screen.loop = relay.screen.held = 0
        relay.screen.report(boot=6)                    # a restart empties the screen: everything goes again
        await real(0.8)
        assert sum(m.startswith("L") for m in relay.screen.got) == 2 and relay.screen.held == 144
        job.cancel()
        await asyncio.gather(job, return_exceptions=True)
    asyncio.run(go())


def test_report_ignores_nonsense():
    r = ss.Report()
    for bad in ("", "v0 b0", "hello", "v x b0 n0"):
        r.take(bad)
    assert r.want is None
    r.take("v99 b1 n0 k7 c145 l3 g10 a12")
    assert r.want == (0, 1, 0) and (r.boot, r.slots, r.loop, r.held, r.received) == (7, 145, 3, 10, 12)


# ---- the firmware ------------------------------------------------------------------------------------------------------------------
PREFS = """#pragma once
#include <cstdint>
#include <cstring>
namespace esphome {
inline uint8_t stored[64]; inline bool have = false;
struct ESPPreferenceObject {
  template <class T> bool save(const T *v) { memcpy(stored, v, sizeof(T)); return have = true; }
  template <class T> bool load(T *v) { if (have) memcpy(v, stored, sizeof(T)); return have; }
};
struct Prefs { template <class T> ESPPreferenceObject make_preference(uint32_t, bool = false) { return {}; } };
inline Prefs *global_preferences = new Prefs();
}
"""
STATE = r"""} else if (cmd == "state") {
      using namespace stormsat;
      printf("state: view=%d band=%d len=%d speed=%d lines=%d tour=%d menu=%d card=%d shown=%u n=%d at=%d t=%u map=%d name=%s trouble=%s bad=%u phase=%d\n",
             want_view, want_band, want_len, speed, map_lines, tour, menu, card, (unsigned) loops[playing].id, play.n, play.at,
             (unsigned) play.t, loops[playing].has_map, loops[playing].name.c_str(), trouble.c_str(), (unsigned) bad, phase);
    } else if (cmd == "restart") {
      stormsat::want_view = stormsat::want_band = stormsat::speed = 0, stormsat::nslots = 0; stormsat::init();
    } else if (cmd == "down") { int x, y; sc >> x >> y; px::touch_down(x, y); run(200);
    } else if (cmd == "up") { px::touch_up(); run(100);
    } else if (cmd == "snap") {"""


class Sim:
    def __init__(self, work: Path, patch):
        self.work = work
        patch.setitem(fw_sim.STUBS, "esp_jpeg_dec.h", stormsat_preview.DECODER)
        patch.setitem(fw_sim.STUBS, "esphome/core/preferences.h", PREFS)
        patch.setattr(fw_sim, "MAIN", fw_sim.MAIN.replace('} else if (cmd == "snap") {', STATE.replace("%", "%%")))
        patch.setenv("STORMSAT_HALVES", str(work / "halves"))
        self.exe = fw_sim.compile_sim(work, FIRMWARE, "stormsat.h", "stormsat", frame_ms=20, report=True)
        (work / "halves").mkdir()
        self.n = 0

    def msg(self, text: str) -> str:
        self.n += 1
        p = self.work / f"m{self.n}.txt"
        p.write_text(text, encoding="utf-8", newline="\n")
        return f"msg {p}"

    def frame(self, loop: int, t: int, level: int) -> list[str]:
        data = ss.encode(np.full((480, 480, 3), level, np.uint8))
        n0, n1 = struct.unpack("<HH", data[:4])
        for j in (data[4:4 + n0], data[4 + n0:4 + n0 + n1]):
            (self.work / "halves" / str(zlib.crc32(j))).write_bytes(bytes([level]) * (480 * 240 * 3))
        return [self.msg(m) for m in ss.pieces(loop, "f", t, data)]

    def loop(self, loop: int, want=(0, 0, 0), n=30, count=144, name="MID-ATLANTIC", state=0) -> list[str]:
        p = ss.PLACES[want[0]]
        out = [self.msg(ss.loop_message(loop, want, p, name, 60, count, state, ["NOAA GOES-19", "580 MILES ACROSS"])),
               self.msg(f"S\t{loop}\t{state}\t\t{T0 + 120}\t-18000")]
        for i in range(n):
            out += self.frame(loop, T0 - 60 * i, 30 + i)
        return out

    def run(self, *lines) -> list[dict]:
        flat = [x for ln in lines for x in ([ln] if isinstance(ln, str) else ln)]
        out = subprocess_out(self.exe, self.work, flat)
        return [dict(kv.split("=", 1) for kv in re_split(ln[7:])) for ln in out.splitlines() if ln.startswith("state: ")]

    def snap(self, *lines) -> np.ndarray:
        raw = self.work / "p.raw"
        self.run(*lines, f"snap {raw}")
        return np.fromfile(raw, np.uint16).reshape(480, 480)


def re_split(text: str) -> list[str]:
    import re
    return re.findall(r"\w+=[^=]*(?= \w+=|$)", text)


def subprocess_out(exe, work, lines):
    (work / "script.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    r = subprocess.run([str(exe), str(work / "script.txt")], capture_output=True, text=True, timeout=120)
    assert r.returncode == 0, r.stderr
    return r.stdout


@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    with pytest.MonkeyPatch.context() as mp:
        yield Sim(tmp_path_factory.mktemp("sim"), mp)


@pytest.fixture(scope="module")
def places(sim):
    return sim.msg(ss.places_message([ss.Row(p.name or f"SECTOR {i}", "EVERY MINUTE", i == 1) for i, p in enumerate(ss.PLACES)]))


def test_fw_first_picture_shows_then_the_loop_runs(sim, places):
    one, still, run = sim.run(places, sim.loop(9, n=1), "run 500", "state", "run 3000", "state", sim.loop(9, n=40), "run 4000", "state")
    assert (one["shown"], one["n"], one["t"]) == ("9", "1", str(T0))
    assert still["t"] == str(T0)                       # a single picture stays
    assert run["n"] == "40" and run["bad"] == "0"


def test_fw_loop_goes_round_and_rests_on_the_newest(sim, places):
    got = sim.run(places, sim.loop(9, n=40), *["run 100", "state"] * 80)
    at = [int(g["at"]) for g in got]
    assert max(at) == 39 and 0 <= min(at) < 3
    ends = [i for i in range(1, len(at)) if at[i] < at[i - 1]]
    assert len(ends) >= 1
    assert sum(a == 39 for a in at) >= 12              # it rests more than a second


def test_fw_waits_without_pictures(sim, places):
    empty = sim.snap("run 500")
    assert len(np.unique(empty)) > 2                   # the name and WAITING FOR PC, not a black screen
    st, = sim.run(places, sim.msg(ss.status_message(0, 2, "NO SOURCE")), "run 500", "state")
    assert st["trouble"] == "NO SOURCE" and st["n"] == "0"


def test_fw_broken_messages_change_nothing(sim, places):
    good = sim.loop(9, n=3)
    bad = [sim.msg(m) for m in ("", "D", "D\t9\tf\t1", "D\t9\tf\t100\t0\t99999999\nAAAA", "D\t9\tf\t100\t5000\t9000\nAAAA",
                                "D\t77\tf\t100\t0\t900\n" + "A" * 1200, "D\t9\tf\t100\t0\t12\n" + "0" * 16, "L\t9", "P\n", "S\t9",
                                "D\t9\tm\t0\t0\t970\n" + ss.pack6(b"\xff" * 970),
                                "D\t9\tm\t0\t0\t964\n" + ss.pack6(bytes(960) + b"\1\0" + b"\xfe\3"))]
    st, = sim.run(places, good, bad, "run 1500", "state")
    assert st["n"] == "3" and st["bad"] == "0" and st["map"] == "0" and st["shown"] == "9"


def test_fw_lost_piece_drops_only_that_picture(sim, places):
    a = sim.loop(9, n=2)
    big = ss.pieces(9, "f", T0 - 600, struct.pack("<HH", 15000, 15000) + bytes(30000))
    st, = sim.run(places, a, sim.msg(big[0]), sim.frame(9, T0 - 180, 60), "run 1500", "state")
    assert st["n"] == "3"


def test_fw_map_lines(sim, places):
    a = np.zeros((480, 480), np.uint8)
    a[240, 100:200] = 15
    lines = [sim.msg(m) for m in ss.pieces(9, "m", 0, ss.pack_lines(a))]
    st, = sim.run(places, sim.loop(9, n=1), lines, "run 900", "state")
    assert st["map"] == "1"
    s = sim.snap(places, sim.loop(9, n=1), lines, "run 900")
    assert (s[240, 105:195] > s[236, 150]).all() and s[236, 150] == s[236, 300]


def test_fw_swipes_and_taps(sim, places):
    got = sim.run(places, sim.loop(9, n=30), "run 500", "swipe 400 200 100 200", "state", "swipe 100 200 400 200", "swipe 100 200 400 200",
                  "state", "swipe 240 300 240 100", "state", "tap 240 200", "state", "tap 240 200", "state", "tap 240 200", "run 31000", "state")
    assert [g["view"] for g in got] == ["1", "17", "17", "17", "17", "17"]
    assert [g["band"] for g in got] == ["0", "0", "1", "1", "1", "1"]
    assert [g["card"] for g in got] == ["0", "0", "0", "1", "0", "0"]
    assert got[0]["shown"] == "9" and got[0]["n"] == "30"            # the old loop plays on meanwhile


def test_fw_menu(sim, places):
    got = sim.run(places, sim.loop(9, n=30), "run 500", "hold 240 200", "state", "tap 350 80", "state", "hold 240 200", "tap 360 30",
                  "tap 400 270", "tap 80 350", "tap 80 430", "state", "hold 240 200", "state", "hold 240 200", "run 61000", "state")
    assert [g["menu"] for g in got] == ["1", "0", "1", "0", "0"]
    assert got[1]["view"] == "1"
    assert (got[2]["speed"], got[2]["lines"], got[2]["tour"]) == ("2", "0", "0")


def test_fw_every_place_can_be_tapped(sim, places):
    lines = [places]
    for i in range(18):
        lines += ["hold 240 200", f"tap {100 + i % 2 * 240} {80 + i // 2 * 46}", "state"]
    got = sim.run(lines)
    assert [int(g["view"]) for g in got] == list(range(18)) and {g["menu"] for g in got} == {"0"}


def test_fw_drag_finds_a_moment_and_stays_there(sim, places):
    got = sim.run(places, sim.loop(9, n=30, count=30), "run 700", "down 16 455", "state", "run 2000", "state", "up", "run 900", "state")
    assert got[0]["at"] == "0" == got[1]["at"] and int(got[2]["at"]) > 5
    assert {g["card"] for g in got} == {"0"}


def test_fw_choices_survive_a_restart(sim, places):
    st, = sim.run(places, "swipe 400 200 100 200", "swipe 240 300 240 100", "hold 240 200", "tap 360 30", "tap 400 270", "hold 240 200",
                  "restart", "state")
    assert (st["view"], st["band"], st["speed"]) == ("1", "1", "2")


def test_fw_next_loop_replaces_the_old_one(sim, places):
    first, second = sim.loop(9, n=30), sim.loop(10, (2, 0, 0), n=30, name="NEVADA")
    before, after = sim.run(places, first, "run 500", "swipe 400 200 100 200", "swipe 400 200 100 200", "state", second, "run 1500", "state")
    assert before["name"] == "MID-ATLANTIC" and (after["shown"], after["name"], after["n"]) == ("10", "NEVADA", "30")
    # a loop that was asked for and then not wanted any more is ignored
    late, = sim.run(places, first, "swipe 400 200 100 200", second, "run 500", "state")
    assert late["shown"] == "9"


def test_fw_same_place_sent_again_plays_on_meanwhile(sim, places):
    got = sim.run(places, sim.loop(9, n=60), "run 500", sim.loop(10, n=20), "run 500", "state", sim.loop(10, n=60), "run 1500", "state")
    assert [(g["shown"], g["n"]) for g in got] == [("9", "60"), ("10", "60")]


def test_fw_changes_place_by_itself_past_stopped_sectors(sim, places):
    st, = sim.run(places, sim.loop(9, n=30), "run 3700000", "state")
    assert st["view"] == "2" and st["shown"] == "9"       # sector 1 has stopped


def test_fw_memory_full_keeps_the_newest(sim, places):
    frames = [x for i in range(160) for x in sim.frame(9, T0 + 60 * i, 40 + i % 100)]
    st, = sim.run(places, sim.loop(9, n=1, count=144), frames, "run 3000", "state")
    assert st["n"] == "144"
