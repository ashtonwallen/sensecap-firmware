"""Street Walk: places, choosing sequences and frames, place text, the report, the frame messages, the route map,
the walk with a fake API, and (with clang++) the firmware's ring, go lines, touches and place page. No network."""
import asyncio
import random
import re
import shutil
import sys
import tempfile
from pathlib import Path

import numpy as np
import pytest
from PIL import Image

sw = pytest.importorskip("sensecap.streetwalk")
from sensecap import FIRMWARE  # noqa: E402

HEADER = (FIRMWARE / "streetwalk.h").read_text(encoding="utf-8")
NOW = 1_765_540_800.0   # 2025-12-12


def test_places_match_the_firmware():
    body = re.search(r"PLACES\[NPLACE\] = \{(.*?)\};", HEADER, re.S).group(1)
    assert re.findall(r'"([^"]*)"', body) == [p.name for p in sw.PLACES]
    assert int(re.search(r"NPLACE = (\d+)", HEADER).group(1)) == len(sw.PLACES)
    colours = re.search(r"PLACE_COLOUR\[NPLACE\] = \{(.*?)\};", HEADER, re.S).group(1)
    assert len(re.findall(r"0x[0-9A-F]{6}", colours)) == len(sw.PLACES)
    assert sw.PLACES[sw.RANDOM].name == "RANDOM" and not sw.PLACES[sw.RANDOM].seeds
    assert f"PIC_MAXSLOT {sw.RING}" in HEADER
    for p in sw.PLACES[1:]:
        assert len(p.name) <= 18 and p.name == p.name.upper() and p.seeds
        assert (2 * p.r) ** 2 < 0.01          # Mapillary's box limit
        for lon, lat in p.seeds:
            assert -180 <= lon <= 180 and -90 <= lat <= 90
    for lon, lat, spread in sw.RANDOM_REGIONS:
        assert -180 <= lon <= 180 and -60 <= lat <= 72 and 0 < spread <= 1


def test_geometry():
    a, b = (-70.0, 43.0), (-70.0, 43.001)
    assert sw.dist_m(a, b) == pytest.approx(111.2, rel=0.01)
    assert sw.bearing(a, b) == pytest.approx(0, abs=0.1)
    assert sw.bearing(a, (-69.999, 43.0)) == pytest.approx(90, abs=0.1)
    assert sw.angle_diff(350, 10) == 20 and sw.angle_diff(90, 270) == 180


def test_usable_camera():
    assert sw.usable_camera({"is_pano": False, "camera_type": "perspective", "width": 4032, "height": 3024})
    assert not sw.usable_camera({"is_pano": True, "camera_type": "perspective"})
    assert not sw.usable_camera({"camera_type": "spherical", "width": 4000, "height": 2000})
    assert not sw.usable_camera({"camera_type": "perspective", "width": 3024, "height": 4032})   # portrait
    assert sw.usable_camera({})


def _box(seq, n, year=2024, q=0.8, **kw):
    t = (year - 1970) * 365.25 * 86400 * 1000
    return [{"id": f"{seq}{i}", "sequence": seq, "captured_at": t, "quality_score": q, "is_pano": False,
             "camera_type": "perspective", "width": 2048, "height": 1536, **kw} for i in range(n)]


def test_candidates():
    ims = _box("long", 200) + _box("old", 200, year=2017) + _box("short", 10) + _box("pano", 300, is_pano=True)
    c = sw.candidates(ims, now=NOW)
    assert [s for s, _, _ in c] == ["long", "old"]
    assert c[0][2] == 200 and c[0][1] > c[1][1]


def _seq(n, step_m=5.0, dt_s=1.0, head=0.0, stop_at=None, stop_len=0):
    """A sequence driving north: n images, step_m apart, dt_s apart; optionally standing still for a while."""
    out, lat, t = [], 43.0, 1_600_000_000_000
    for i in range(n):
        if not (stop_at is not None and stop_at <= i < stop_at + stop_len):
            lat += step_m / 111_195.0
        t += int(dt_s * 1000)
        out.append({"id": str(i), "captured_at": t, "geometry": {"type": "Point", "coordinates": [-70.0, lat]},
                    "compass_angle": head, "is_pano": False, "camera_type": "perspective",
                    "width": 2048, "height": 1536, "creator": {"username": "someone"}})
    return out


def test_travel_spacing():
    assert sw.travel_spacing(_seq(50, 1.2, 1.0))[0] == "walk"
    assert sw.travel_spacing(_seq(50, 5.0, 1.0))[0] == "ride"
    assert sw.travel_spacing(_seq(50, 15.0, 1.0))[0] == "drive"


def test_pick_frames_spacing_stops_and_heading():
    fr = sw.pick_frames(_seq(100, 5.0), spacing=18.0)
    assert 24 <= len(fr) <= 26                               # 500 m, one every 20 m
    stop = sw.pick_frames(_seq(100, 5.0, stop_at=30, stop_len=40), spacing=18.0)
    assert len(stop) < len(fr) and len({s["id"] for s in stop}) == len(stop)
    ids = [int(f["id"]) for f in stop]
    assert not any(30 < i < 70 for i in ids)                   # nothing while standing still
    assert sw.pick_frames(_seq(100, 5.0, head=90.0), spacing=18.0) == []    # camera looks sideways
    assert len(sw.pick_frames(_seq(100, 5.0, head=30.0), spacing=18.0)) == len(fr)
    assert sw.pick_frames(_seq(2)) == []


def test_look():
    rng = np.random.default_rng(1)
    sharp = Image.fromarray((rng.random((200, 260, 3)) * 255).astype(np.uint8))
    flat = Image.new("RGB", (260, 200), (128, 128, 128))
    dark = Image.fromarray((rng.random((200, 260, 3)) * 20).astype(np.uint8))
    assert sw.looks_ok(sharp)
    assert not sw.looks_ok(flat)        # no detail: blurry
    assert not sw.looks_ok(dark)


def test_place_text():
    us = {"road": "Ocean House Road", "town": "Cape Elizabeth", "county": "Cumberland County", "state": "Maine",
          "country": "United States", "country_code": "us"}
    assert sw.place_text(us) == ("OCEAN HOUSE ROAD", "CAPE ELIZABETH, MAINE")
    ice = {"village": "Vík", "state": "Southern Region", "country": "Iceland", "country_code": "is"}
    assert sw.place_text(ice, "Ring Road") == ("RING ROAD", "VIK, ICELAND")
    jp = {"road": "井ノ頭通り", "neighbourhood": "宇田川町", "suburb": "Shibuya", "city": "渋谷区",
          "country": "Japan", "country_code": "jp"}
    assert sw.place_text(jp, "Tokyo") == ("SHIBUYA", "SHIBUYA, JAPAN")
    road, place = sw.place_text({"road": "A" * 40, "city": "B" * 40, "country": "C", "country_code": "x"})
    assert len(road) <= 25 and len(place) <= 25
    big_sur = {"road": "Cabrillo Highway", "county": "Monterey County", "state": "California", "country_code": "us"}
    assert sw.place_text(big_sur) == ("CABRILLO HIGHWAY", "MONTEREY COUNTY, CA")
    glencoe = {"road": "A82", "village": "Glencoe", "state": "Scotland", "country": "United Kingdom",
               "country_code": "gb"}
    assert sw.place_text(glencoe) == ("A82", "GLENCOE, SCOTLAND")
    assert sw.shorten_road("SOUTH TOPANGA CANYON BOULEVARD") == "SOUTH TOPANGA CANYON BLVD"
    assert sw.shorten_road("MARTIN LUTHER KING JUNIOR BOULEVARD") == "MARTIN LUTHER KING JUNIOR"[:25]
    assert sw.place_text({}, "Paris") == ("PARIS", "PARIS")


def test_local_unix():
    ms = 1_700_000_000_000
    assert sw.local_unix(ms, -70.2) == 1_700_000_000 - 5 * 3600
    assert sw.local_unix(ms, 139.7) == 1_700_000_000 + 9 * 3600


def test_report_and_counters():
    r = sw.parse_report("3 c4 0:0000abcd 3:12345678 p7 t5 f255 b0")
    assert r["cur"] == 3 and r["have"] == {0: 0xABCD, 3: 0x12345678}
    assert (r["p"], r["t"], r["f"], r["b"]) == (7, 5, 255, 0)
    assert sw.parse_report("") == {"have": {}}
    assert sw.counter_delta(None, 4) == 0
    assert sw.counter_delta(255, 1) == 2 and sw.counter_delta(4, 4) == 0


def _frame(colour=0x1234):
    q = np.full((sw.PIC_H, sw.PIC_W), colour, dtype=np.uint16)
    return sw.Frame("99", q.astype("<u2").tobytes(), q, "OCEAN DRIVE", "CAPE ELIZABETH, MAINE", 1_700_000_000,
                    "some_body")


def test_frame_messages():
    f = _frame()
    lines = sw.frame_lines(4, f)
    assert lines[0] == "m\t4\tOCEAN DRIVE\tCAPE ELIZABETH, MAINE\t1700000000\t0\tD"
    assert lines[1] == "cb\t4" and lines[2] == "c\t4\tC\tSOME-BODY"
    msgs = sw.picture_messages(4, f)
    total = sw.PIC_W * sw.PIC_H * 2
    for k, m in enumerate(msgs):
        head, payload = m.split("\n", 1)
        h = head.split("\t")
        assert h[:7] == ["p", "4", f"{f.pid:08x}", "0", "0", "480", "384"] and h[8] == str(total)
        assert len(m) < 32 * 1024 and len(payload) % 4 == 0
    assert sum(len(m.split("\n", 1)[1]) for m in msgs) * 3 // 4 >= total


def test_route_map():
    pts = [(-70.2 + i * 0.0005, 43.58 + i * 0.0003) for i in range(60)]
    z = sw.map_zoom(pts)
    assert 10 <= z <= 17
    assert sw.map_zoom(pts[:2]) == 17 and sw.map_zoom([(-70, 43), (-69, 44)]) == 10
    xs = [sw.merc(lo, la, z)[0] for lo, la in pts]
    assert max(xs) - min(xs) <= sw.INSET - 28
    tiles = sw.tiles_for(pts, z)
    assert tiles and all(t[0] == z for t in tiles)
    rm = sw.route_base(pts, {t: Image.new("RGB", (256, 256), (200, 220, 200)) for t in tiles}, z)
    im = rm.frame(30, 45.0)
    assert im.size == (sw.INSET, sw.INSET)
    x, y = rm.xy(pts[30])
    assert 0 < x < sw.INSET and 0 < y < sw.INSET
    assert im.getpixel((round(x), round(y))) == (255, 255, 255)        # where the frame is
    assert im.getpixel((sw.INSET // 2, 1)) == (12, 14, 18)              # the outline


def test_compose_pastes_the_map_undithered():
    photo = Image.new("RGB", (1024, 768), (90, 140, 200))
    inset = Image.new("RGB", (sw.INSET, sw.INSET), (248, 0, 0))
    q = sw.compose(photo, inset)
    assert q.shape == (sw.PIC_H, sw.PIC_W)
    assert q[sw.INSET_Y + 5, sw.INSET_X + 5] == 0xF800
    assert q[300, 100] != 0xF800
    portrait = sw.compose(Image.new("RGB", (300, 900), (255, 255, 255)), None)
    assert portrait.shape == (sw.PIC_H, sw.PIC_W) and portrait[200, 2] == 0     # centred on black


# ---- the walk with a fake API ---------------------------------------------------------------------------
class FakeApi:
    def __init__(self, seqs: dict[str, list[dict]], boxes: list[dict]):
        self.seqs, self.boxes, self.asked = seqs, boxes, []

    async def box(self, lon, lat, r):
        self.asked.append((lon, lat))
        return self.boxes

    async def sequence(self, seq):
        return self.seqs[seq]

    async def thumbs(self, ids, size=1024):
        return {i: f"u{i}" for i in ids}

    async def image(self, url):
        rng = np.random.default_rng(len(url))
        return Image.fromarray((rng.random((96, 128, 3)) * 255).astype(np.uint8))

    async def tile(self, z, x, y):
        return None

    async def reverse(self, lon, lat):
        return {"road": "Shore Road", "town": "Cape Elizabeth", "state": "Maine", "country_code": "us"}


def _walk(tmp_path, monkeypatch):
    monkeypatch.setattr(sw, "CACHE", tmp_path)
    seqs = {"short": _seq(300, 5.0), "long": _seq(1500, 5.0), "side": _seq(800, 5.0, head=90.0)}
    for s, ims in seqs.items():
        for i in ims:
            i["id"] = f"{s}{i['id']}"
    boxes = _box("short", 100) + _box("long", 60) + _box("side", 120)
    w = sw.Walk(FakeApi(seqs, boxes), random.Random(1))
    w.state_p = tmp_path / "state.json"
    return w


def test_walk_picks_the_longest_and_moves_on(tmp_path, monkeypatch):
    w = _walk(tmp_path, monkeypatch)
    rt = asyncio.run(w.start(1))
    assert rt.seq == "long" and "side" in w.bad                 # side-looking camera left out
    assert len(rt.frames) >= sw.GOOD_FRAMES and rt.map is not None
    f = asyncio.run(w.frame())
    assert f.road == "SHORE ROAD" and f.place == "CAPE ELIZABETH, MAINE" and f.user == "someone"
    assert f.shown.shape == (sw.PIC_H, sw.PIC_W)
    assert w.skip() and rt.pos == sw.SKIP_FRAMES
    rt.pos = len(rt.frames) - 3
    assert not w.skip()
    nxt = asyncio.run(w.next_route(near_end=True))
    assert nxt.seq == "short" and w.history[-1][1] == "long"   # the one not seen yet
    back = asyncio.run(w.previous_route())
    assert back.seq == "long" and back.pos == len(rt.frames) - 3
    # remembered per place, resumed on the next start
    w.save()
    w2 = _walk(tmp_path, monkeypatch)
    assert asyncio.run(w2.start(1)).pos == len(rt.frames) - 3


def test_prefetch_is_used_at_the_end(tmp_path, monkeypatch):
    w = _walk(tmp_path, monkeypatch)
    asyncio.run(w.start(1))
    asyncio.run(w.prefetch())
    assert w.ahead and w.ahead[1].seq == "short"
    nxt = asyncio.run(w.next_route(near_end=True))
    assert nxt.seq == "short" and w.ahead is None


def test_player_events():
    w = sw.Walk.__new__(sw.Walk)
    w.place = 2
    p = sw.Player(w, None)
    p.on_view("0 c4 p2 t3 f1 b0")
    assert p.events == []                            # the first report is the baseline
    p.on_view("1 c4 0:00000001 p2 t5 f2 b0")
    assert p.events == ["skip", "skip", "next"]
    p.events = []
    p.on_view("1 c4 p9 t5 f2 b1")
    assert p.events == ["back", "place9"]


# ---- the firmware on the PC -------------------------------------------------------------------------------
@pytest.mark.skipif(not shutil.which("clang++"), reason="needs clang++ for the firmware simulation")
def test_firmware_ring_go_touch_and_places():
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
    import fw_sim

    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        exe = fw_sim.compile_sim(work, FIRMWARE, "streetwalk.h", "streetwalk", report=True)
        msgs = ["n\t6\tSTREET WALK"]
        for slot, colour in ((0, 0x1111), (1, 0x2222)):
            f = _frame(colour)
            msgs += ["\n".join(sw.frame_lines(slot, f))] + sw.picture_messages(slot, f)
        files = []
        for k, m in enumerate(msgs + ["go\t0", "go\t1"]):
            p = work / f"m{k}.txt"
            p.write_bytes(m.encode("ascii"))
            files.append(f"msg {p}")
        go0, go1 = files[-2:]
        script = files[:-2] + ["run 300", "report", f"snap {work / 'a.raw'}", go0, "run 200", "report",
                               f"snap {work / 'b.raw'}", "tap 240 200", "tap 240 200", "swipe 400 200 150 200",
                               "run 200", "report", f"snap {work / 'c.raw'}", go1, "run 200", f"snap {work / 'd.raw'}",
                               "swipe 150 200 400 200", "hold 240 200", "run 200", f"snap {work / 'e.raw'}",
                               "tap 360 115", "run 200", "report", "hold 240 200", "run 200", "tap 360 470",
                               "run 200", "report"]
        out = [ln.split("report: ")[1] for ln in fw_sim.run_script(exe, work, script).splitlines()
               if ln.startswith("report: ")]
        px = {k: np.fromfile(work / f"{k}.raw", dtype=np.uint16).reshape(480, 480) for k in "abcde"}
    assert out[0] == "0 c4 0:" + f"{_frame(0x1111).pid:08x}" + " 1:" + f"{_frame(0x2222).pid:08x}" + " p0 t0 f0 b0"
    assert px["a"][100, 100] == 0x1111            # slot 0 on screen from the start (cur 0)
    assert out[1].startswith("0 ") and px["b"][100, 100] == 0x1111
    assert out[2].endswith("p0 t2 f1 b0")         # two taps, one swipe left
    assert px["c"][100, 100] != 0x1111            # swiping shows LOADING until the next go
    assert px["d"][100, 100] == 0x2222 and px["d"][300, 400] == 0x2222
    assert px["e"][100, 100] != 0x2222            # the place page
    assert out[3].endswith("p5 t2 f1 b1")         # BOSTON picked (row 2, right), one swipe right
    assert out[4].endswith("p5 t2 f1 b1")         # CLOSE leaves the place alone


class FakeScreen:
    """Takes the PC's messages like the firmware would and reports back."""

    def __init__(self, player):
        self.player, self.sent, self.service, self.connects = player, [], True, 1
        self.cur, self.have, self.got = 0, {}, {}

    async def send(self, text):
        self.sent.append(text)
        if text.startswith("p\t"):
            h = text.split("\n", 1)[0].split("\t")
            slot, pid, total = int(h[1]), int(h[2], 16), int(h[8])
            self.got[slot] = self.got.get(slot, 0) + len(text.split("\n", 1)[1]) * 3 // 4
            if self.got[slot] >= total:
                self.have[slot], self.got[slot] = pid, 0
        elif text.startswith("go\t"):
            self.cur = int(text[3:])
        have = " ".join(f"{k}:{v:08x}" for k, v in self.have.items())
        self.player.on_view(f"{self.cur} c4 {have} p1 t0 f0 b0")
        return True


def test_player_sends_frames_in_a_ring(tmp_path, monkeypatch):
    monkeypatch.setattr(sw, "PACE_S", 0.0)
    w = _walk(tmp_path, monkeypatch)
    p = sw.Player(w, None)
    p.screen = FakeScreen(p)

    async def go():
        await w.start(1)
        for _ in range(sw.RING + 1):
            f = await w.frame()
            assert await p.push(f)
            w.route.pos += 1
    asyncio.run(go())
    gos = [m for m in p.screen.sent if m.startswith("go\t")]
    assert gos == [f"go\t{k % sw.RING}" for k in range(sw.RING + 1)]
    metas = [m for m in p.screen.sent if m.startswith("m\t")]
    assert len(metas) == sw.RING + 1 and metas[0].startswith("m\t0\tSHORE ROAD")
