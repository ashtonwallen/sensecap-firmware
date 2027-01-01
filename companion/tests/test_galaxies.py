"""Galaxy Collisions: the model, the files the firmware is built with, and the firmware itself run on the PC.
From companion/:  uv run --with pytest python -m pytest -q tests/test_galaxies.py"""
import io
import math
import shutil
import sys
from pathlib import Path

import numpy as np
import pytest
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import galaxies_model as gm  # noqa: E402
import galaxies_pack as gp  # noqa: E402
import galaxies_preview as gv  # noqa: E402

PAIRS = gp.load()
BY = {p.title: i for i, p in enumerate(PAIRS)}


# ---- the model --------------------------------------------------------------------------------------------------------
def test_a_line_is_read():
    p = gm.read_params("1,2,3,4,5,6,0.5,0.25,0.7,0.3,10,20,30,40,0.3,0.3 -5.5 3.2 SDSS_587722984435351614")
    assert p.r == (1, 2, 3) and p.v == (4, 5, 6) and p.mass == (0.5, 0.25) and p.size == (0.7, 0.3)
    assert p.phi == (10, 20) and p.theta == (30, 40) and p.t0 == -5.5 and p.half == 3.2 and p.name == "587722984435351614"


@pytest.mark.parametrize("line", ["", "1,2,3 -5 3 SDSS_1", "1,2,3,4,5,6,7,8,9,10,11,12,13,x -5 3 SDSS_1", "1,2,3,4,5,6,7,8,9,10,11,12,13,14 -5"])
def test_a_bad_line_is_refused(line):
    with pytest.raises(ValueError):
        gm.read_params(line)


def test_the_pull():
    """Far out it falls with the square of the distance, as tabulated up to 10 units; the quick table agrees with it."""
    assert gm.PULL[7999] / gm.PULL[3999] == pytest.approx(0.25, rel=0.01)
    r = np.array([0.02, 0.05, 0.1, 0.4, 1, 3, 8, 15], np.float32)
    assert gm.over_r(r * r) * r == pytest.approx(gm.PULL[gm.index(r)], rel=0.03)


def test_back_and_forth():
    """Run back from today and forward again, the second galaxy is where it is seen now."""
    for p in (PAIRS[BY["ARP 240"]], PAIRS[BY["ARP 87"]]):
        path = gm.orbit(p.params, p.params.t0)
        assert path[-1, :3] == pytest.approx(p.params.r, abs=0.08 * max(1, np.abs(p.params.r).max()))


@pytest.mark.parametrize("title", ["ARP 240", "ARP 242", "ARP 87", "ARP 107", "ARP 58"])
def test_quick_method_against_the_published_one(title):
    p = PAIRS[BY[title]]
    s, c, n1 = gm.setup(p.params, 500)
    a = gm.run_published(p.params, s, c, n1, p.params.t0)[:-1]
    b = gm.run_quick(p.params, s, n1, p.params.t0)
    off = np.hypot(*(a[:, :2] - b[:, :2]).T) * 240 / p.view[2]         # pixels on the screen
    assert np.median(off) < 2 and np.quantile(off, 0.8) < 5


# ---- the files ---------------------------------------------------------------------------------------------------------
def test_the_list_of_pairs():
    assert len(PAIRS) >= 30 and len(BY) == len(PAIRS)
    for p in PAIRS:
        for x, y in ((0, 0), p.sky(*p.params.r[:2])):                   # both galaxies are in the picture today
            assert abs(x - p.view[0]) < p.view[2] and abs(y - p.view[1]) < p.view[2], p.title
        assert 20 < p.mpc < 400 and p.params.t0 < 0 and p.layer in {*gp.LAYERS, "hubble"}
        assert set(p.title + p.nick + p.first + p.second) <= set(gp.FONT_CHARS)


def test_every_run_shows_the_two_meeting():
    """It starts well before the moment they were closest."""
    for p in PAIRS:
        path = gm.orbit(p.params, p.params.t0)
        apart = np.linalg.norm(path[:, :3], axis=1)
        assert gp.first_step(p, path) + 25 < apart.argmin(), p.title


def test_distance_and_scale():
    p = PAIRS[BY["ARP 242"]]
    assert p.mpc == pytest.approx(95, abs=3)
    assert p.kpc == pytest.approx(15, rel=0.15) and p.myr == gm.MYR     # the published scale agrees with the redshift
    q = PAIRS[BY["ARP 240"]]
    assert q.myr == pytest.approx(gm.MYR * math.sqrt(q.kpc / 15)) and q.myr < 45       # there it doesn't
    assert [gp.bar(v) for v in (100, 350, 1000)] == [10000, 50000, 100000]


def test_the_files_belong_together():
    """galaxies.bin and galaxies_data.h are what the pack makes of the list as it is now."""
    blob = (gp.FIRMWARE / "galaxies" / "galaxies.bin").read_bytes()
    pics = [blob[a:a + n] for a, n in gv.photos()]
    assert len(pics) == len(PAIRS)
    for p, pic in zip(PAIRS, pics):
        assert Image.open(io.BytesIO(pic)).size == (480, 480), p.title
    it = iter(pics)
    again, head = gp.build(PAIRS, lambda p: next(it))
    assert again == blob
    assert head == (gp.FIRMWARE / "galaxies_data.h").read_text(encoding="utf-8")


def test_a_fetched_picture_must_be_one(tmp_path, monkeypatch):
    import httpx
    asked = []

    def get(url, **kw):
        asked.append((url, kw["headers"]["User-Agent"]))
        return httpx.Response(200, content=b"<html>busy</html>", request=httpx.Request("GET", url))
    monkeypatch.setattr(httpx, "get", get)
    with pytest.raises(ValueError):
        gp.fetch(PAIRS[0], tmp_path)
    assert not list(tmp_path.iterdir()) and "@" not in asked[0][1]


def test_the_sky_comes_out_black():
    im = np.full((960, 960, 3), 34, np.uint8)
    im[400:500, 400:500] = (200, 180, 160)
    b = io.BytesIO()
    Image.fromarray(im).save(b, "PNG")
    out = np.asarray(Image.open(io.BytesIO(gp.clean(PAIRS[0], b.getvalue()))))
    assert out.shape == (480, 480, 3) and out[20:150].max() <= 3 and out[225, 225, 0] > 170


# ---- the firmware --------------------------------------------------------------------------------------------------------
@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    return gv.Sim(tmp_path_factory.mktemp("galaxies"))


def reports(sim, *steps):
    return [ln.removeprefix("report: ") for ln in sim.run(list(steps)) if ln.startswith("report")]


def stars(sim, name):
    f = sim.work / name
    return f"stars {f.as_posix()}", lambda: np.fromfile(f, "<f4").reshape(-1, 6).astype(float)


@pytest.mark.parametrize("title", ["ARP 240", "ARP 87", "ARP 272"])
def test_the_chip_s_stars_against_the_published_method(sim, title):
    """The same stars, taken from the firmware early in the run, moved to today by the published method."""
    i = BY[title]
    p = PAIRS[i].params
    early, get_early = stars(sim, "early.bin")
    late, get_late = stars(sim, "late.bin")
    said = sim.run([f"pair {i}", "until 0", early, "report", "until 1", late, "report"])
    first = int(said[0].split()[1])
    k, last = (int(v) for v in said[1].split(" step ")[1].split()[0].split("/"))
    assert f"step {last}/{last}" in said[3]
    some = np.r_[0:first:97, first:18000:97]
    n1 = len(range(0, first, 97))
    s = get_early()[some]
    c = gm.start_of(p, p.t0)
    for _ in range(k):
        c = gm.rk4(lambda q: gm.companion_rate(p, q, False), c, gm.H)
    s[:, 3:] -= gm.H / 2 * gm.star_rate(p, np.concatenate([s, [c]]), n1)[:-1, 3:]       # speeds are half a step ahead
    want = gm.run_published(p, s, c, n1, -(last - k + 0.5) * gm.H)[:-1]
    off = np.hypot(*(want[:, :2] - get_late()[some][:, :2]).T) * 240 / PAIRS[i].view[2]
    assert np.median(off) < 1.5 and np.quantile(off, 0.8) < 4


def test_from_the_start_to_the_photograph_and_on(sim):
    r = reports(sim, "run 400", "report", "until 1", "report", "run 8000", "report", "run 9500", "report", "run 7000", "report",
                "run 12000", "report")
    assert "pair 0 " in r[0] and "stage run" in r[0]
    assert "stage today" in r[1] and "photo 0.00" in r[1]
    assert "photo 1.00" in r[2] and "photo 0.00" in r[3] and "photo 1.00" in r[4]       # photograph, model, photograph
    assert "pair 1 " in r[5] and "stage run" in r[5]


def test_tap_goes_to_today_and_switches(sim):
    r = reports(sim, "run 2000", "tap 240 240", "report", "run 6000", "report", "run 4000", "report", "tap 240 240", "run 2500", "report",
                "tap 240 240", "run 2500", "report", "run 60000", "report")
    assert "rush 1" in r[0]
    assert "stage today" in r[1] and "photo 1.00" in r[2]
    assert "photo 0.00" in r[3] and "photo 1.00" in r[4]
    assert "pair 1 " in r[5]                               # left alone, it goes on by itself


def test_swipes(sim):
    n = len(PAIRS)
    r = reports(sim, "run 1000", "swipe 400 240 100 240", "run 3000", "report", "swipe 100 240 400 240", "run 3000", "swipe 100 240 400 240",
                "run 3000", "report", "swipe 240 400 240 100", "report", "swipe 240 400 240 100", "report", "swipe 240 100 240 400",
                "swipe 240 100 240 400", "swipe 240 100 240 400", "report")
    assert "pair 1 " in r[0] and f"pair {n - 1} " in r[1]
    assert "speed 2" in r[2] and "speed 2" in r[3] and "speed 0" in r[4]


def test_a_slow_drag_turns_the_model_and_it_turns_back(sim):
    r = reports(sim, "run 1500", "drag 150 240 330 200", "report", "run 9000", "report", "until 1", "drag 150 240 330 200", "run 4000",
                "report", "run 9000", "report")
    assert "pair 0 " in r[0] and "turned 0.00" not in r[0]
    assert "turned 0.00 0.00" in r[1]
    assert "photo 0.00" in r[2] and "turned 0.00" not in r[2]              # no photograph while it is turned
    assert "photo 1.00" in r[3] and "turned 0.00 0.00" in r[3]


def test_menu(sim):
    b = {"third": "tap 300 50", "fast": "tap 410 328", "one": "tap 410 375", "page2": "tap 180 445", "page1": "tap 70 445", "close": "tap 410 445"}
    r = reports(sim, "run 1000", "hold 240 240", "report", b["fast"], b["one"], "report", b["page2"], "report", b["page1"], "swipe 400 240 100 240",
                "report", b["page1"], b["third"], "report", "run 3000", "report", "until 1", "run 40000", "report",
                "hold 240 240", b["close"], "report", "hold 240 240", "run 61000", "report")
    assert "menu 1" in r[0]
    assert "speed 2 order 2" in r[1] and "menu 1" in r[1]
    assert "page 1" in r[2] and "page 1" in r[3]
    assert "menu 0" in r[4] and "pair 2 " in r[5]
    assert "pair 2 " in r[6]                               # "one pair" runs it again
    assert "menu 0" in r[7] and "menu 0" in r[8]           # closed by hand, and by itself


def test_shuffle_never_repeats_at_once(sim):
    r = reports(sim, "run 1000", "hold 240 240", "tap 300 375", "tap 410 445", *["swipe 400 240 100 240", "run 2500", "report"] * 6)
    seen = [ln.split()[1] for ln in r]
    assert "order 1" in r[0] and all(a != b for a, b in zip(["0", *seen], seen))


def test_a_damaged_photograph_is_skipped(sim):
    r = reports(sim, "run 2000", "until 1", "nophoto", "run 10000", "report", "run 30000", "report")
    assert "stage today" in r[0] and "photo 0.00" in r[0]
    assert "pair 1 " in r[1]


def test_every_pair_runs_to_its_photograph(sim):
    r = reports(sim, *[s for i in range(len(PAIRS)) for s in (f"pair {i}", "until 0", "report", "until 1", "run 6000", "report")])
    for i, p in enumerate(PAIRS):
        assert f"pair {i} {p.title} stage run" in r[2 * i]
        assert "stage today" in r[2 * i + 1] and "photo 1.00" in r[2 * i + 1], p.title
        assert int(r[2 * i + 1].rsplit(" ", 1)[1]) > 13500, p.title          # most stars are still in the picture
