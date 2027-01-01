"""Solar Corona: reading NOAA's FITS files, finding the fixed glow, making the pictures, planets, lists, what is sent
when, and the firmware's touch and data paths (firmware/corona.h compiled on the PC with clang++, skipped without it).
No network."""
import asyncio
import datetime as dt
import gzip
import io
import json
import shutil
import struct
import sys
import time
from pathlib import Path

import httpx
import numpy as np
import pytest
from PIL import Image

from sensecap import corona as co
from sensecap.picrelay import Fetcher

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import corona_preview as cp  # noqa: E402
import fw_sim  # noqa: E402

NOW = co.minute(dt.datetime(2026, 12, 26, 2, 0))
RNG = np.random.default_rng(7)


# ---- FITS ----------------------------------------------------------------------------------------------------------
def fits(a: np.ndarray, **extra) -> bytes:
    """A small file built the way NOAA's are: an empty first part, then one gzip piece a row in a table."""
    h, w = a.shape

    def head(cards):
        t = "".join(f"{k:<8}= {v!s:>20} / words".ljust(80) for k, v in cards) + "END".ljust(80)
        return t.ljust(-(-len(t) // 2880) * 2880).encode()
    rows, heap = b"", b""
    for y in range(h):
        if y % 2:            # whole numbers with a scale, as most rows
            scale, zero = 0.25, 10.0
            v = np.where(np.isfinite(a[y]), np.rint((np.nan_to_num(a[y]) - zero) / scale), -2147483648).astype(">i4")
            z = gzip.compress(v.tobytes())
            rows += struct.pack(">iiiidd", len(z), len(heap), 0, 0, scale, zero)
        else:                # plain floats, as the rows that don't suit that
            z = gzip.compress(a[y].astype(">f4").tobytes())
            rows += struct.pack(">iiiidd", 0, 0, len(z), len(heap), 0, 0)
        heap += z
    cards = {"XTENSION": "'BINTABLE'", "NAXIS1": 32, "NAXIS2": h, "ZCMPTYPE": "'GZIP_1'", "ZBITPIX": -32, "ZNAXIS1": w,
             "ZNAXIS2": h, **extra}
    return head([("SIMPLE", "T"), ("NAXIS", 0)]) + head(cards.items()) + rows + heap


def test_read_fits():
    a = np.round(RNG.uniform(10, 50, (6, 8)) * 4) / 4
    a[3, 2] = np.nan
    got, kv = co.read_fits(fits(a, CRPIX1=3.5))
    assert np.allclose(got, a, equal_nan=True) and kv["CRPIX1"] == "3.5"


def test_read_fits_refuses_other_things():
    for bad in (b"<html>busy</html>", fits(np.ones((2, 2)), ZCMPTYPE="'RICE_1'")):
        with pytest.raises(ValueError):
            co.read_fits(bad)
    with pytest.raises(Exception):
        co.read_fits(fits(np.ones((4, 4)))[:-40])


def test_sun_middle():
    kv = {"ZNAXIS1": "2048", "PC1_1": "1", "PC1_2": "0", "CRVAL1": "0", "CRVAL2": "0", "CDELT1": ".005", "CDELT2": ".005",
          "CRPIX1": "1024.5", "CRPIX2": "960.5"}
    assert co.sun_of(kv) == pytest.approx((255.5, 239.5, 0))
    x, y, _ = co.sun_of({**kv, "CRVAL1": "0.04", "CRVAL2": "-0.02"})
    assert (x, y) == pytest.approx((253.5, 240.5))


# ---- the glow and the picture ---------------------------------------------------------------------------------------
def sky(cam: co.Cam, m: int, blob: float = 0.0, star: bool = True) -> np.ndarray:
    """A made-up camera picture: a glow that falls off and drifts, a little grain, a star, and an eruption of `blob`."""
    h, w = cam.shape
    y, x = np.mgrid[:h, :w]
    r = np.hypot(x - cam.sun[0], y - cam.sun[1])
    glow = 400 / (1 + (r / 90) ** 2) * (1 + 0.002 * (m - NOW) / 1440)
    a = glow * (1 + RNG.normal(0, 0.002, cam.shape) + blob * np.exp(-((x - 360) ** 2 + (y - 300) ** 2) / 900))
    if star:
        a[150:152, 150:152] *= 1.4
    a[r < 48] = np.nan if m % 2 else 0
    return a.astype(np.float32)


def put(store: co.Store, cam: co.Cam, m: int, **kw):
    a = sky(cam, m, **kw)
    store.add(m, a.astype(np.float16), level=co.level_of(a, cam), x=cam.sun[0], y=cam.sun[1], roll=0.0)


@pytest.fixture(scope="module")
def maker(tmp_path_factory):
    cam = co.CAMS[0]
    store = co.Store("goes", tmp_path_factory.mktemp("corona"))
    for m in co.history(NOW):                            # real stars move on: in one place for a week it's the camera
        put(store, cam, m, star=False)
    for k in range(12):
        put(store, cam, NOW - 15 * k, blob=0.15 if k < 3 else 0)
    bright = sky(cam, NOW - 7) * 3                       # near the Earth's shadow
    store.add(NOW - 7, bright.astype(np.float16), level=co.level_of(bright, cam), x=250, y=242, roll=0.0)
    store.add(NOW - 8, None)
    mk = co.Maker(cam, store, None)
    assert mk.refresh_glow(NOW)
    return mk


def test_overexposed_and_lost_pictures_stay_out(maker):
    good = maker.store.good()
    assert NOW - 7 not in good and NOW - 8 not in good and NOW in good


def test_glow_goes_and_eruption_stays(maker):
    good = maker.store.good()
    y, new, diff = maker.planes(NOW, good)
    sx, sy = round(239.5 + 360 - 250.4), round(239.5 - (300 - 242.2))
    quiet = y[100:140, 100:140]
    assert y[sy, sx] > 200 and quiet.max() < 70 and quiet.std() < 6      # the glow was 100 times the grain
    assert new[sy // 2, sx // 2] > 220 and abs(int(np.median(new)) - 128) < 6
    assert diff[sy // 2, sx // 2] > 200                                  # it wasn't there 45 minutes before
    assert y[240, 240] == 0                                              # behind the disc
    star = y[round(239.5 - (150.5 - 242.2)), round(239.5 + 150.5 - 250.4)]
    assert star > 120


def test_steady_level_between_pictures(maker):
    good = maker.store.good()
    levels = [np.median(maker.planes(NOW - 15 * k, good)[0][100:140, 100:140]) for k in (4, 5, 6, 7)]
    assert max(levels) - min(levels) <= 4


def test_specks_in_one_picture_go(maker):
    good = maker.store.good()
    m = NOW - 15 * 6
    a = maker.store.get(m)
    clean = a.copy()
    a[330, 120] *= 1.6
    np.save(maker.store.dir / f"{m}.npy", a.astype(np.float16))
    maker.parts.clear()
    y = maker.planes(m, good)[0]
    np.save(maker.store.dir / f"{m}.npy", clean.astype(np.float16))
    maker.parts.clear()
    spot = y[round(239.5 - (330 - 242.2)) - 2:][:5, round(239.5 + 120 - 250.4) - 2:][:, :5]
    assert spot.max() < 80


def test_jpeg_holds_the_planes(maker):
    good = maker.store.good()
    y, new, _ = maker.planes(NOW, good)
    data = maker.jpeg(NOW, good)
    im = Image.open(io.BytesIO(data))
    im.draft("YCbCr", None)
    a = np.asarray(im.convert("YCbCr")).astype(int)
    assert im.size == (480, 480) and len(data) < 60000
    assert np.abs(a[..., 0] - y).mean() < 4 and np.abs(a[::2, ::2, 1] - new).mean() < 6


def test_made_pictures_and_reel(maker, tmp_path):
    todo = maker.todo(NOW, 1, True)
    assert todo[0] == NOW                                # the newest first
    maker.make([NOW, NOW - 15, NOW - 30])
    assert NOW not in maker.todo(NOW, 1, True)
    again = co.Maker(maker.cam, maker.store, None)       # a restart finds them
    assert again.made == maker.made
    studio = co.Studio(None, tmp_path, NOW)
    studio.makers[0] = maker
    rows = studio.reel(0, 1, 3000)
    assert [r[0] for r in rows] == [NOW - 30, NOW - 15, NOW]
    few = studio.reel(0, 1, 1)                           # no room: the newest is kept
    assert few[-1][0] == NOW and len(few) < 3
    assert studio.status(0) == "" and studio.status(1) == "LOADING"
    studio.listed[2] = 1.0
    assert studio.status(2) == "NO DATA"


def test_no_glow_from_too_little(tmp_path):
    store = co.Store("goes", tmp_path)
    mk = co.Maker(co.CAMS[0], store, None)
    assert not mk.refresh_glow(NOW) and mk.todo(NOW, 1, True) == []


def test_store_survives_bad_index(tmp_path):
    (tmp_path / "c3").mkdir()
    (tmp_path / "c3" / "index.json").write_text("{broken")
    assert co.Store("c3", tmp_path).good() == []


# ---- SOHO's colours -------------------------------------------------------------------------------------------------
def test_soho_levels():
    ramp = np.zeros((1, 256, 3), np.uint8)
    i = np.arange(256)
    ramp[0, :, 0] = np.clip(i * 1.447, 0, 255)
    ramp[0, :, 1] = np.clip((i - 120) * 1.89, 0, 255)
    v = co.soho_levels(Image.fromarray(ramp), "c2")[0].astype(int)
    assert np.all(np.diff(v) >= -1) and abs(v[100] - 100) < 3 and abs(v[200] - 200) < 3


# ---- which pictures to fetch ------------------------------------------------------------------------------------------
def test_coarse_first():
    ms = list(range(0, 1440, 15))
    order = co.coarse_first(ms)
    assert sorted(order) == ms and order[0] == 1425 and order[1] == 1245
    assert max(np.diff(sorted(order[:8]))) <= 180


def goes(tmp_path, handler=None):
    http = httpx.AsyncClient(transport=httpx.MockTransport(handler or (lambda r: httpx.Response(404))))
    f = Fetcher(http, "corona_test")
    f.dir = tmp_path / "cache"
    f.dir.mkdir(exist_ok=True)
    return co.Goes(co.CAMS[0], co.Store("goes", tmp_path), f)


def test_goes_plan(tmp_path):
    g = goes(tmp_path)
    day = NOW // 1440
    g.cloud = {d: set(range(d * 1440, d * 1440 + 1440, 15)) for d in range(day - 6, day)}
    g.live = {day * 1440 + k: f"f{k}" for k in range(0, 120, 15)}
    plan = g.plan(NOW, 1)
    assert plan[0] == max(g.live) and len(plan) == len(set(plan)) and max(plan) <= NOW
    assert set(co.history(NOW)) - set(plan) <= {NOW}     # the history is in there too
    g.store.index[plan[0]] = {"ok": True, "level": 1}
    g.failed[plan[1]] = time.time() + 99
    assert not {plan[0], plan[1]} & set(g.plan(NOW, 1))


@pytest.mark.parametrize("cam", [0, 1])
def test_what_is_kept_is_not_fetched_again(tmp_path, cam):
    """SOHO's pictures aren't taken on the hour: the one for 03:00 is from 02:54. Cleaning up once dropped it and the
    next plan fetched it again, for ever."""
    c, g = co.CAMS[cam], goes(tmp_path)
    store = co.Store(c.id, tmp_path)
    days = range(NOW // 1440 - co.HIST_DAYS - 2, NOW // 1440 + 1)
    if cam == 0:
        source, g.store = g, store
        g.cloud = {d: set(range(d * 1440, d * 1440 + 1440, 15)) for d in days}
    else:
        source = co.Soho(c, store, g.f)
        source.names = {m: f"{m}.jpg" for d in days for m in range(d * 1440 + 6, d * 1440 + 1440, 12)}
    for now in (NOW, NOW + 720, NOW + 1440):
        for m in source.plan(now, 2):
            store.index[m] = {"ok": True, "level": 1.0 if m % 7 else 9.0}     # some are overexposed
        kept = {*source.past(now), *co.Maker(c, store, None).history_used(now)}
        store.prune(lambda m: m > now - 50 * 60 or m in kept)
        assert source.plan(now, 2) == [] and len(store.index) < 330


def test_goes_fetch_failure_is_remembered(tmp_path):
    g = goes(tmp_path)
    g.live = {NOW: "x.fits"}
    asyncio.run(g.fetch(NOW))
    assert g.failed[NOW] > time.time() and NOW not in g.store.index and g.plan(NOW, 1) == []


def test_goes_lists(tmp_path):
    def answer(req):
        if "s3" in req.url.host:
            return httpx.Response(200, text="<Key>SWFO/GOES-19/CCOR-1/ccor1-l3/2026/12/25/CCOR1_3_20261225T101525_V00_NC.fits</Key>")
        return httpx.Response(200, text='<a href="CCOR1_1B_20261226T014525_V00_NC.fits">x</a> <a href="other.txt">')
    g = goes(tmp_path, answer)
    asyncio.run(g.list(NOW, 1))
    assert g.live == {NOW - 15: "CCOR1_1B_20261226T014525_V00_NC.fits"}
    assert co.minute(dt.datetime(2026, 12, 25, 10, 15)) in g.cloud[NOW // 1440 - 1]


# ---- planets, flares, eruptions ---------------------------------------------------------------------------------------
def test_mercury_where_it_was_seen():
    """In the GOES picture of 2026 December 25, 04:00 UTC Mercury stands 4.43 degrees from the Sun, to the right and below."""
    x, y = co.sky_spot("MERCURY", co.minute(dt.datetime(2026, 12, 25, 4, 0)))
    assert np.hypot(x, y) == pytest.approx(4.43, abs=0.05) and x > 3.5 and y < -1
    names = [o[0] for o in co.objects(co.CAMS[0], NOW - 1440, NOW)]
    assert "MERCURY" in names and "EARTH" not in names


def test_star_near_the_sun():
    """The Sun passes half a degree from Regulus around August 23."""
    x, y = co.sky_spot("REGULUS", co.minute(dt.datetime(2026, 8, 23, 6, 0)))
    assert np.hypot(x, y) < 0.9


def test_find_dot():
    y = np.full((480, 480), 20, np.uint8)
    y[103, 207] = 250
    assert co.find_dot(y, 200, 100) == (207, 103)
    assert co.find_dot(y, 300, 300) is None and co.find_dot(y, 475, 2) is None


def test_things_are_named_only_while_seen(tmp_path):
    """Mercury in the first half of the loop, then behind the arm."""
    studio = co.Studio(None, tmp_path, NOW)
    mk, rows = studio.makers[0], []
    _, x0, y0, x1, y1 = next(o for o in co.objects(co.CAMS[0], NOW - 1440, NOW) if o[0] == "MERCURY")
    for k in range(25):
        y = np.full((480, 480), 20, np.uint8)
        if k <= 12:
            x, v = round(x0 + (x1 - x0) * k / 24) + 3, round(y0 + (y1 - y0) * k / 24)
            y[v - 1:v + 2, x - 1:x + 2] = 250
        m = NOW - 1440 + 60 * k
        Image.merge("YCbCr", [Image.fromarray(y), *[Image.new("L", (480, 480), 128)] * 2]).save(mk.out_dir / f"{m}.jpg", quality=95)
        rows.append((m, "0000", 1))
    (name, a, _, _, _, since, until), = studio.things(0, rows)
    assert name == "MERCURY" and abs(a - x0 - 3) <= 1 and since == 0 and until == 720


def test_lists():
    rows = [{"max_time": "2026-12-31T04:05:00Z", "max_class": "M1.2"}, {"max_time": None, "max_class": "C1.0"},
            {"max_time": "2026-12-31T05:00:00Z", "max_class": "B9.9"}, {}]
    assert co.parse_flares(rows) == [(co.minute(dt.datetime(2026, 12, 31, 4, 5)), "F", ("M1.2",))]
    text = ("# CME | t0 | dt0| pa | da | v | dv | minv| maxv| halo?\n"
            " 0102|2026/12/30 08:12| 02 | 045| 060| 0512| 0088| 0300| 0700|   \n"
            " 0101|2026/12/30 02:12| 01 | 090| 010| 0300| 0088| 0300| 0700|   \nbroken | line\n"
            "# Flow|          t0    | dt0| pa | da |  v  |  dv | minv| maxv| halo?\n"
            "  0007|2026/12/29 19:48| 01 | 031| 080| 0744| 0000| 0744| 0744|\n")
    assert co.parse_cactus(text) == [(co.minute(dt.datetime(2026, 12, 30, 8, 12)), "E", (45, 60, 512))]


def test_xray_curve():
    t = "2026-12-26T01:00:00Z"
    rows = [{"time_tag": t, "energy": "0.1-0.8nm", "flux": 1e-5}, {"time_tag": t, "energy": "0.05-0.4nm", "flux": 1e-3},
            {"time_tag": "bad", "energy": "0.1-0.8nm", "flux": 1e-4}, {"energy": "0.1-0.8nm", "flux": None}]
    first = co.minute(dt.datetime(2026, 12, 26, 0, 0))
    per, v = co.xray_curve(rows, first, first + 149)
    assert per == 1 and v[60] == 50 and sum(x >= 0 for x in v) == 1


# ---- what is sent -----------------------------------------------------------------------------------------------------
class FakeScreen:
    def __init__(self, ok=True):
        self.ok, self.out, self.service = ok, [], object()

    async def send(self, text):
        self.out.append(text)
        return self.ok


def test_sender_sends_what_is_missing(maker, tmp_path):
    studio = co.Studio(None, tmp_path, NOW)
    studio.makers[0] = maker
    if NOW not in maker.made:
        maker.make([NOW, NOW - 15, NOW - 30])
    screen = FakeScreen()
    s = co.Sender(studio, screen)
    s.on_report("c0 d1 r0 m3000 b")
    asyncio.run(s.step())
    assert any(m.startswith("reel\t") for m in screen.out) and all(len(m) < 32768 for m in screen.out)
    n = len(s.rows)
    s.on_report(f"c0 d1 r{s.rid} m3000 b{(1 << n) - 2:02x}")     # all but the first
    screen.out.clear()
    asyncio.run(s.step())
    assert screen.out and all(m.startswith(f"jpg\t0\t{s.rows[0][0]}\t") for m in screen.out)
    jpg = b"".join(cp.unpack(m.split("\n", 1)[1]) for m in screen.out)
    assert jpg[:2] == b"\xff\xd8" and jpg.startswith((maker.out_dir / f"{s.rows[0][0]}.jpg").read_bytes())
    screen.out.clear()
    assert asyncio.run(s.step()) is False                          # just sent: waits for the report
    s.on_report(f"c0 d1 r{s.rid} m3000 b{(1 << n) - 1:02x}")
    assert s.missing() == []


def test_sender_without_pictures_says_so(tmp_path):
    studio = co.Studio(None, tmp_path, NOW)
    screen = FakeScreen()
    s = co.Sender(studio, screen)
    s.on_report("c2 d2 junk bzz m")
    assert asyncio.run(s.step()) is False and s.want == (2, 2)
    text = "\n".join(screen.out)
    assert "cam\t2\t387\t91\tLOADING" in text and "evend\t0" in text and "reel" not in text


def test_side_lines_are_sent_once(tmp_path):
    studio = co.Studio(None, tmp_path, NOW)
    studio.flares = [(NOW - 60, "F", ("C5.0",)), (NOW - 9999, "F", ("X9.0",)), (NOW - 30, "F", ("M2.0",))]
    screen = FakeScreen()
    s = co.Sender(studio, screen)
    asyncio.run(s.step())
    assert f"ev\t{NOW - 30}\tF\tM2.0\nev\t{NOW - 60}\tF\tC5.0\nevend\t2" in screen.out
    screen.out.clear()
    asyncio.run(s.step())
    assert screen.out == []


# ---- the firmware -----------------------------------------------------------------------------------------------------
needs_clang = pytest.mark.skipif(not shutil.which("clang++"), reason="needs clang++")


@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    """The firmware with two loops: three pictures of GOES, two of C3, each a flat brightness so they can be told apart."""
    work = tmp_path_factory.mktemp("sim")

    def jpg(y, cb=128, cr=128):
        im = Image.merge("YCbCr", [Image.new("L", (480, 480), v) for v in (y, cb, cr)])
        b = io.BytesIO()
        im.save(b, "JPEG", quality=90, subsampling=2)
        return b.getvalue()
    first = NOW - 60
    clock = f"clock\t{NOW * 60 + 600}\t-18000"
    cams = "cam\t0\t126\t51\t\ncam\t1\t82\t35\t\ncam\t2\t387\t91\tNO DATA"
    ev = f"ev\t{first + 30}\tF\tM1.5\nev\t{first}\tE\t45\t60\t512\nev\tx\tE\nev\t5\tZ\t1\nevend\t2"
    xray = f"xray\t{first}\t1\t" + ",".join(["30"] * 61)
    reel = f"reel\t7\t0\t1\t{first}\t0:0001,30:0002,60:0003\nobjs\nobj\t0\tMERCURY\t400\t300\t390\t300\t0\t60"
    goes_ = [*(m for k, (y, cb) in enumerate(((60, 128), (120, 250), (180, 128)))
               for m in co.jpg_messages(0, first + 30 * k, f"{k + 1:04x}", jpg(y, cb)))]
    reel3 = f"reel\t8\t1\t1\t{first}\t0:0011,48:0012\nobjs"
    c3 = [m for k in range(2) for m in co.jpg_messages(1, first + 48 * k, f"{k + 17:04x}", jpg(230))]
    broken = co.jpg_messages(0, first, "0001", b"\xff\xd8" + b"junk" * 60)
    files = {}
    for name, msgs in {"side": ["\n".join([clock, cams, xray, ev])], "reel": [reel], "goes": goes_, "reel3": [reel3], "c3": c3,
                       "broken": broken}.items():
        d = work / f"{name}.txt"
        d.write_text("\f".join(msgs), encoding="ascii", newline="\n")
        sub = work / name
        sub.mkdir()
        (sub / "ycc").mkdir()
        files[name] = cp.lay_out(d, sub)
        (work / "ycc").mkdir(exist_ok=True)
        if name != "broken":
            for p in (sub / "ycc").iterdir():
                shutil.copy(p, work / "ycc" / p.name)
    junk = ["reel\t1", "jpg\t0", "jpg\t0\t1\t2\t3\t4\nxx", "\t\t\n\n", "obj\t0\tA", "xray\t1", "cam\t9\t1\t1\tX",
            "reel\t9\t0\t1\t5\tabc"]
    for k, text in enumerate(junk):
        (work / f"junk{k}.txt").write_text(text, encoding="ascii", newline="\n")
    files["junk"] = [f"msg {work / f'junk{k}.txt'}" for k in range(len(junk))]
    exe = cp.compile_it(work)

    def run(*steps):
        lines = []
        for s in steps:
            lines += files.get(s, [s])
        text = fw_sim.run_script(exe, work, [*lines, f"snap {work / 'p.raw'}", "report"])
        px = np.fromfile(work / "p.raw", np.uint16).reshape(480, 480)
        return text.strip().removeprefix("report: "), np.stack([px >> 11, px >> 5 & 63, px & 31], -1).astype(int)
    return run


@needs_clang
def test_firmware_waits_then_plays(sim):
    r, im = sim("run 500")
    assert r == "c0 d1 r0 m3300 b" and im[222 - 20:222, 100:380].max() == 63      # a title
    r, im = sim("side", "reel", "goes", "run 400")
    assert r == "c0 d1 r7 m3300 b07"
    a = im[150, 60]
    assert a[2] > 0


@needs_clang
def test_firmware_blends_between_pictures(sim):
    """Between 60 and 120 of brightness there are pictures in between, each a little brighter."""
    seen = [sim("side", "reel", "goes", f"run {33 * k}")[1][150, 40:60].sum() for k in range(2, 10)]
    assert len(set(seen)) >= 4


@needs_clang
def test_firmware_survives_junk(sim):
    r, _ = sim("junk", "run 300", "side", "reel", "broken", "run 400")
    assert r == "c0 d1 r7 m3300 b00"                                               # asks for the broken one again
    r, _ = sim("side", "reel", "broken", "run 400", "goes", "junk", "run 300")
    assert r.startswith("c0 d1 r9")


@needs_clang
def test_firmware_looks(sim):
    """The middle picture is all new light: amber in the first look, blue in the second."""
    at = ["side", "reel", "goes", "run 300", "tap 240 470", "run 900"]
    amber, blue = sim(*at)[1][150, 60], sim(*at, "tap 240 240", "tap 240 470", "run 900")[1][150, 60]
    assert amber[0] > amber[2] and blue[2] > blue[0]


@needs_clang
def test_firmware_camera_by_swipe_and_menu(sim):
    r, im = sim("side", "reel", "goes", "run 300", "swipe 400 240 200 240", "run 300")
    assert r.startswith("c1 d1 r7") and im[150, 60].sum() > 0                       # the old picture stays up
    r, im = sim("side", "reel", "goes", "run 300", "swipe 400 240 200 240", "reel3", "c3", "run 2500")
    assert r == "c1 d1 r8 m3300 b03" and im[150, 60].min() > 20
    assert sim("side", "reel", "goes", "swipe 200 240 400 240", "run 200")[0].startswith("c2")
    assert sim("side", "reel", "goes", "hold 240 240", "tap 400 60", "run 200")[0].startswith("c2")
    assert sim("side", "reel", "goes", "hold 240 240", "tap 350 240", "tap 240 477", "run 200")[0].startswith("c0 d2")


@needs_clang
def test_firmware_list_jumps(sim):
    base = ["side", "reel", "goes", "run 300", "swipe 240 400 240 200"]
    _, page = sim(*base)
    assert page[60:95, 152:300].max() == 63
    _, im = sim(*base, "tap 240 75", "run 900")                                     # the flare, at the middle picture
    assert im[150, 60][0] > im[150, 60][2]
    _, empty = sim("run 300", "swipe 240 400 240 200")
    assert empty[230:255, 150:330].max() > 15


@needs_clang
def test_firmware_late_reel_keeps_pictures(sim):
    r, _ = sim("side", "reel", "goes", "run 300", "reel", "run 300")
    assert r == "c0 d1 r7 m3300 b07"
