"""Night Lights: whose pass a picture shows, which nights are taken, telling light from moonlight, what is sent when, and
the firmware's touch and data paths (firmware/nightlights.h compiled on the PC with clang++, skipped without it).
No network."""
import asyncio
import datetime as dt
import io
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

import httpx
import numpy as np
import pytest
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402
from sensecap import nightlights as nl  # noqa: E402
from sensecap.picrelay import pack6  # noqa: E402

UTC = dt.timezone.utc
NILE = next(p for p in nl.PLACES if p.key == "nile")


def unix(*a):
    return dt.datetime(*a, tzinfo=UTC).timestamp()


# ---- places ------------------------------------------------------------------------------------------------------------
def test_places():
    assert 30 <= len(nl.PLACES) <= 50 and len({p.key for p in nl.PLACES}) == len(nl.PLACES)
    for g in range(len(nl.GROUPS)):
        assert 1 <= sum(p.group == g for p in nl.PLACES) <= 14           # a page of the menu
    for p in nl.PLACES:
        w, s, e, n = p.box
        assert -180 < w < e < 180 and -80 < s < n < 80
        assert p.fact and set(p.fact) <= set(nl.CAPS + nl.SMALL_LETTERS) and set(p.name) <= set(nl.CAPS)
        assert abs((n - s) * 111.2 - p.km) < 1


# ---- sun and moon --------------------------------------------------------------------------------------------------------
def test_sky():
    full, new = nl.sky(unix(2026, 12, 24, 1, 28), 0, 0), nl.sky(unix(2026, 12, 9, 0, 52), 0, 0)
    assert full.lit > 0.995 and new.lit < 0.01
    assert nl.sky(unix(2026, 12, 16, 12), 0, 0).waxing and not nl.sky(unix(2026, 12, 30, 12), 0, 0).waxing
    assert nl.sky(unix(2027, 6, 21, 12), 23.4, 0).sun > 88               # overhead at noon on the tropic
    assert nl.sky(unix(2027, 6, 21, 0), 65, 0).sun > nl.DARK             # no dark night
    high = nl.sky(unix(2026, 12, 24, 0), np.array([20.0, -60]), np.array([0.0, 0]))
    assert high.light[0] > 0.8 > high.light[1] >= 0                      # an array of places, lower moon less light


def test_night_number():
    """The night is named after the morning it leads to, where the place is."""
    day = (dt.date(2027, 1, 1) - dt.date(1970, 1, 1)).days
    assert nl.night_number(unix(2026, 12, 31, 16, 50), 127.5) == day     # Korea, 1:20 on New Year's Day
    assert nl.night_number(unix(2026, 12, 31, 23, 54), 31.5) == day
    assert nl.night_number(unix(2027, 1, 1, 6, 39), -74) == day
    assert nl.night_number(unix(2026, 12, 31, 20, 30), 31.5) == day      # a pass before midnight
    assert nl.day_words(day) == ("FRI", "JAN 1")


# ---- whose pass ------------------------------------------------------------------------------------------------------------
def piece(start, lon, flag="NIGHT", half=14.0, lat=(10, 45)):
    """Six minutes of a pass going south, centered on a longitude."""
    s, n = lat
    c = [(n, lon + half), (n, lon - half), (s, lon - half), (s, lon + half)]
    ring = " ".join(f"{a} {b}" for a, b in [*c, c[0]])
    return {"time_start": dt.datetime.fromtimestamp(start, UTC).strftime("%Y-%m-%dT%H:%M:%S.000Z"),
            "day_night_flag": flag, "polygons": [[ring]], "dataset_id": "VIIRS/JPSS2"}


def points(p=NILE, n=20):
    la, lo = nl.grid(p, n)
    return nl.unit(la.ravel(), lo.ravel())


def test_read_passes():
    t = unix(2026, 12, 30, 0, 12)
    got = nl.read_passes([piece(t, 31), piece(t, 31), piece(t + 360, 30, lat=(-25, 10)), piece(t + 86000, 33),
                          piece(t + 40000, 31, flag="DAY"), piece(t + 1000, -100),
                          {}, None, {"time_start": "x"}, {**piece(t + 700, 31), "polygons": [["1 2 3 4"]]},
                          {**piece(t + 700, 31), "polygons": []}], points())
    assert [(g.t, g.starts) for g in got] == [(t + 180, [t]), (t + 86180, [t + 86000])]
    assert (got[0].inner > 0).all()
    assert nl.read_passes([piece(t, 31)], points(), dark=lambda _: False) == [] == nl.read_passes([], points())


def test_a_pass_in_two_pieces():
    t = unix(2026, 12, 30, 0, 12)
    got, = nl.read_passes([piece(t, 31.5, lat=(27, 50)), piece(t + 360, 31.5, lat=(5, 27))], points())
    assert got.starts == [t, t + 360] and t + 180 < got.t < t + 540 and (got.inner > 0).all()


def test_the_pass_nearest_to_overhead_is_on_top():
    early, late = unix(2026, 12, 30, 0, 12), unix(2026, 12, 30, 23, 54)
    passes = nl.read_passes([piece(early, 46), piece(late, 32)], points())
    v, = nl.views(passes, "NOAA21", 20)
    assert v.t == late + 180 and v.share > 0.9 and v.day == dt.date(2026, 12, 30)
    # an edge in the middle of the view, between passes of different nights: counted twice
    passes = nl.read_passes([piece(early, 31.5 + 9), piece(late, 31.5 - 11)], points())
    v, = nl.views(passes, "NOAA21", 20)
    assert v.share < 0.4 and len(v.times) == 2
    # a pass that the picture doesn't have yet: an older one shows in its place, so the day is left out
    assert nl.views(passes, "NOAA21", 20, {int(late)}) == []
    # a hole in the view
    assert nl.views(nl.read_passes([piece(early, 50)], points()), "NOAA21", 20) == []


def test_which_pieces_have_arrived():
    """The end of a day goes over the same ground as its start, so its pieces are judged by the ones around them."""
    t = int(unix(2026, 12, 30, 0, 12))
    times = [t, t + 6000, t + 12000, t + 79000, t + 85000]
    lons = [31, 6, -19, 56, 32]
    there = np.zeros((180, 360), bool)
    for lon in lons[:3]:
        there[45:80, 180 + lon - 14:180 + lon + 14] = True
    entries = [piece(a, b) for a, b in zip(times, lons)]
    got = nl.arrived(entries, there)
    assert got == {times[0]: None, times[1]: True, times[2]: True, times[3]: False, times[4]: None}
    assert nl.missing_pieces(got) == {times[3], times[4]}
    there[45:80, 180 + 56 - 14:180 + 56 + 14] = True
    got = nl.arrived(entries, there)
    assert nl.missing_pieces(got) == {times[4]}                            # nothing after it yet
    assert nl.missing_pieces({**got, times[4] + 6000: True}) == set()
    assert nl.missing_pieces({}) == set() and nl.arrived([], there) == {}
    # in daylight the picture of the night is empty: no verdict
    noon = int(unix(2026, 12, 30, 10))
    assert nl.arrived([piece(noon, 31)], np.zeros((180, 360), bool)) == {noon: None}


def view(night, share=1.0, sat="NOAA21", t=None):
    return nl.View(dt.date(1970, 1, 1) + dt.timedelta(night), sat, t or night * 86400 + 3600.0, share)


def test_pick_nights():
    found = [view(n) for n in range(100, 110)]
    assert [v.night(0) for v in nl.pick_nights(found, 0)] == list(range(103, 110))
    # one cut by an edge is passed over, unless it is the newest or there are too few
    found[9].share, found[6].share, found[5].share = 0.8, 0.8, 0.7
    assert [v.night(0) for v in nl.pick_nights(found, 0)] == [101, 102, 103, 104, 107, 108, 109]
    assert [v.night(0) for v in nl.pick_nights(found[4:], 0)] == [104, 106, 107, 108, 109]
    # the other satellite takes the place of a gap
    two = [view(5, t=5 * 86400 + 100.0), view(5, sat="NOAA20", t=5 * 86400 + 3000.0)]
    assert nl.pick_nights(two, 0)[0].sat == "NOAA21"
    assert nl.pick_nights(two, 0, skip={5 * 86400 + 100})[0].sat == "NOAA20"
    assert nl.pick_nights(two, 0, skip={5 * 86400 + 100, 5 * 86400 + 3000}) == [] == nl.pick_nights([], 0)


# ---- light and moonlight -----------------------------------------------------------------------------------------------------
def scene(moonlight, seed=1):
    """A town, a boat, and a cloud over the right half, as brightness; and the map that knows the town."""
    rng = np.random.default_rng(seed)
    r = np.full((nl.S, nl.S), 0.15, np.float32) + rng.normal(0, 0.03, (nl.S, nl.S)).astype(np.float32)
    r[:, 240:] += nl.WHITE * moonlight * 0.8
    known = np.zeros_like(r)
    known[100:120, 100:120] = known[100:120, 340:360] = 30
    r += known
    r[300, 60] += 40
    return np.maximum(r, 0), known


@pytest.mark.parametrize("moonlight", [0.5, 0.05, 0.0])
def test_separate(moonlight):
    r, known = scene(moonlight)
    light, moon = nl.separate(r, known, np.full_like(r, moonlight))
    assert light[105:115, 105:115].min() > 20 and light[300, 60] > 25     # the town and the boat are light
    assert light[200:280, 300:460].max() < 0.3                            # cloud isn't
    assert np.allclose(light + moon, r, atol=1e-3) and moon.min() >= 0
    tone = nl.moon_tone(moon, np.zeros_like(r), np.full_like(r, moonlight))
    if moonlight:
        assert tone[200:280, 300:460].mean() > 3 * tone[200:280, 20:200].mean()


def test_cloud_brighter_than_the_moon_allows():
    """Twilight, or the wrong side of an edge between passes: still cloud, not light."""
    r, known = scene(0.3)
    guess = np.full_like(r, 0.05)
    assert nl.separate(r, known, guess)[0][200:280, 300:460].mean() > 5
    light = nl.separate(r, known, nl.as_bright_as_seen(r, known, guess))[0]
    assert light[200:280, 300:460].mean() < 0.3 and light[300, 60] > 20
    assert np.allclose(nl.as_bright_as_seen(*scene(0.05), guess), guess, atol=1e-3)


def test_dark_night_shows_cloud_from_infrared():
    r, _ = scene(0)
    cold = np.zeros_like(r)
    cold[:, 240:] = 220
    tone = nl.moon_tone(r, cold, np.zeros_like(r))
    assert tone[:, 300:].mean() > tone[:, :200].mean() + 0.1


def grey_picture(size=nl.S, alpha=255):
    a = np.zeros((size, size, 4), np.uint8)
    a[..., :3], a[..., 3] = 40, alpha
    return a


def test_grade():
    lights = nl.Lights(*(np.zeros((nl.S, nl.S), np.float32) for _ in range(3)))
    grey, m15 = grey_picture(2 * nl.S), grey_picture()
    grey[200:204, 200:204, :3] = 255
    m15[100:102, 100:102, 0] = 200
    grey[500:502, 500:502, 3] = 0                                          # lost pixels
    out = nl.grade(grey, m15, lights, np.full((nl.S, nl.S), 0.2, np.float32))
    assert out.shape == (nl.S, nl.S, 2) and out.dtype == np.uint8
    assert out[100, 100, 0] > 200 and out[250, 250, 0] < 20 and out[100, 100, 1] < 40
    assert abs(int(out[250, 250, 1]) - int(out[300, 300, 1])) < 3
    assert nl.colors(out).shape == (nl.S, nl.S, 3)


def test_colors_match_the_firmware():
    h = (FIRMWARE / "nightlights.h").read_text(encoding="utf-8")
    for name in ("GOLD", "BLUE"):
        row = re.search(rf"uint8_t {name}\[7\]\[3\] = \{{(.*?)\}};", h).group(1)
        assert tuple(int(v) for v in re.findall(r"\d+", row)) == sum(getattr(nl, name), ())


# ---- NASA ---------------------------------------------------------------------------------------------------------------------
@pytest.fixture
def no_wait(monkeypatch):
    real = asyncio.sleep
    monkeypatch.setattr(nl.asyncio, "sleep", lambda s, *a: real(0))


def png(a):
    f = io.BytesIO()
    Image.fromarray(a).save(f, "PNG")
    return f.getvalue()


def image_answer(a):
    return httpx.Response(200, headers={"content-type": "image/png"}, content=png(a))


XML = httpx.Response(200, headers={"content-type": "text/xml"}, content=b"<ServiceException>ZeroBlock</ServiceException>")


def with_shop(handler, tmp_path, work):
    async def go():
        async with httpx.AsyncClient(transport=httpx.MockTransport(handler)) as http:
            return await work(nl.Shop(http, tmp_path))
    return asyncio.run(go())


def test_picture_tries_again(tmp_path, no_wait):
    answers = [XML, httpx.Response(200, headers={"content-type": "image/png"}, content=b"broken"), image_answer(grey_picture(8))]
    a = with_shop(lambda r: answers.pop(0), tmp_path, lambda s: s.picture(NILE, "X", dt.date(2026, 12, 30), 8))
    assert a.shape == (8, 8, 4)
    with pytest.raises(nl.SourceDown):
        with_shop(lambda r: XML, tmp_path, lambda s: s.picture(NILE, "X", dt.date(2026, 12, 30), 8))

    def down(r):
        raise httpx.ConnectError("no")
    with pytest.raises(nl.SourceDown):
        with_shop(down, tmp_path, lambda s: s.picture(NILE, "X", dt.date(2026, 12, 30), 8))


def test_night_with_a_gap(tmp_path, no_wait):
    def answer(r):
        size = int(r.url.params["WIDTH"])
        a = grey_picture(size)
        if "M15" not in r.url.params["LAYERS"]:
            a[:, : size // 10, 3] = 0
        return image_answer(a)

    async def work(shop):
        shop.lights[NILE.key] = nl.Lights(*(np.zeros((nl.S, nl.S), np.float32) for _ in range(3)))
        shop.path(NILE, "maps.npz").write_bytes(b"")
        f = nl.night_frame(NILE, view(20800))
        return await nl.paint(shop, NILE, f), shop.gaps
    got, gaps = with_shop(answer, tmp_path, work)
    assert got is None and set(gaps) == {("nile", 20800 * 86400 + 3600)}


def test_index_out_of_reach(tmp_path, no_wait):
    """The last good answer is used, and the usual time of the pass where there is none."""
    found = with_shop(lambda r: httpx.Response(503), tmp_path, lambda s: s.passes(NILE))
    assert found and not any(v.sure for v in found) and len(nl.pick_nights(found, NILE.lon)) == nl.NIGHTS
    assert all(abs((v.t + NILE.lon * 240) % 86400 - 5400) < 2 for v in found)
    assert "about" in nl.night_frame(NILE, found[0]).info



def whole_earth(r, entries):
    """NASA with a full picture of every day."""
    if "granules" in str(r.url):
        since, until = r.url.params["temporal"].split(",")
        return httpx.Response(200, json={"feed": {"entry": [e for e in entries if since <= e["time_start"] <= (until or "3")]}})
    a = np.full((int(r.url.params["HEIGHT"]), int(r.url.params["WIDTH"]), 4), 255, np.uint8)
    return image_answer(a)


def test_passes_are_remembered(tmp_path, no_wait):
    # passes at 1:30 at night over the Nile, each followed by one farther west
    last = (int(time.time()) // 86400 - 1) * 86400 - int(NILE.lon * 240) + 5400
    good = [piece(last - d * 86400 + k * 6000, NILE.lon - k * 25) for d in range(8) for k in (0, 1)]
    found = with_shop(lambda r: whole_earth(r, good), tmp_path, lambda s: s.passes(NILE))
    assert len(found) == 8 and all(v.sure and v.share > 0.95 for v in found)
    assert nl.night_frame(NILE, found[-1]).info.startswith("NOAA-21, 2")
    assert len(list((tmp_path / f"v{nl.VERSION}").glob("pieces-*.json"))) == 2 * nl.CHECKED
    again = with_shop(lambda r: httpx.Response(200, text="<html>"), tmp_path, lambda s: s.passes(NILE))
    assert {v.t for v in found} <= {v.t for v in again}


def test_maps_of_the_open_sea_are_left_out():
    dark = np.zeros((nl.S, nl.S), np.float32)
    lit = dark.copy()
    lit[:50] = 20
    assert nl.map_frames(nl.Lights(dark, dark, dark)) == []
    day = (dt.date(2026, 12, 30) - dt.date(1970, 1, 1)).days
    now, then = nl.map_frames(nl.Lights(lit, lit, dark, day))
    assert (now.short, now.long, then.short) == ("MAP", "MAP WITHOUT CLOUD|DEC 30", "2016") and now.code != then.code


def test_tidy(tmp_path):
    now = unix(2027, 1, 1)
    day = int(now // 86400)
    keep = [tmp_path / f"v{nl.VERSION}" / n for n in (f"nile-1/{day - 3}_NOAA21_1.npz", "nile-1/maps.npz", "nile-1/passes.json",
                                                               "pieces-NOAA21-2026-12-28.json")]
    gone = [tmp_path / f"v{nl.VERSION}" / f"nile-1/{day - 20}_NOAA21_1.npz", tmp_path / "v0/nile-1/maps.npz",
            tmp_path / f"v{nl.VERSION}" / "pieces-NOAA21-2026-12-10.json"]
    for f in keep + gone:
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(b"x")
    nl.tidy(tmp_path, now)
    assert all(f.exists() for f in keep) and not any(f.exists() for f in gone)


# ---- feeding the screen ---------------------------------------------------------------------------------------------------------
def frames(nights=7, maps=True, first=20800):
    out = [nl.night_frame(NILE, view(first + i)) for i in range(nights)]
    return out + ([nl.Frame(20799, nl.MAP, 0, "MAP", "MAP WITHOUT CLOUD|DEC 30", "a|b"), nl.Frame(1, nl.OLD_MAP, 0, "2016", "x|2016", "c")]
                  if maps else [])


def test_play_order():
    assert nl.play_order(frames()) == [6, 7, 8, 0, 1, 2, 3, 4, 5]
    assert nl.play_order(frames(maps=False, nights=3)) == [2, 0, 1]
    assert nl.play_order(frames(nights=0)) == [0, 1]


def test_messages():
    a = np.random.default_rng(1).integers(0, 255, (nl.S, nl.S, 2), np.uint8)
    msgs = nl.picture_messages(5, 3, a)
    assert max(map(len, msgs)) < 32768 and len(msgs) == -(-460800 // nl.PIECE)
    assert msgs[1].split("\n")[0].split("\t") == ["D", "5", "3", str(nl.PIECE), "460800"]
    assert msgs[0].split("\n")[1] == pack6(a.tobytes()[:nl.PIECE])
    for m in (nl.places_message(), *(nl.set_message(1, i, frames()) for i in range(len(nl.PLACES)))):
        assert len(m) < 8000
    lines = nl.set_message(9, 0, frames(), "NO SOURCE").split("\n")
    assert len(lines[0].split("\t")) == 6 and all(len(x.split("\t")) == 9 for x in lines[1:])


def test_report():
    r = nl.Report.read("v3 n22 k77 c12 g540 s5:1ff s9:1c0")
    assert (r.want, r.next, r.boot, r.slots, r.pieces, r.held) == (3, 22, "77", 12, 540, {5: 0x1FF, 9: 0x1C0})
    assert nl.Report.read("v3 n-1 k77 c12").next == -1
    for bad in ("", "v3", "v900 n1 k1 c1", "vx n1 k1 c1", "v1 n1 k1 c1 s5", "p0 h1"):
        assert nl.Report.read(bad) is None


class FakeScreen:
    """Takes messages as the firmware does and reports what it holds."""

    def __init__(self):
        self.connected, self.connects = asyncio.Event(), 1
        self.connected.set()
        self.log, self.sets, self.want, self.next, self.feed, self.on_piece = [], {}, 3, 5, None, None
        self.pieces = 0

    def report(self):
        s = " ".join(f"s{seq}:{mask:x}" for seq, mask in self.sets.values())
        self.feed.on_view(f"v{self.want} n{self.next} k77 c12 g{self.pieces} {s}")

    async def send(self, m):
        f = m.split("\n")[0].split("\t")
        if f[0] == "L":
            self.sets[int(f[2])] = [int(f[1]), 0]
            self.sets = {k: v for k, v in self.sets.items() if k in (self.want, self.next)}
            self.log.append(("L", int(f[2]), f[3]))
        elif f[0] == "D":
            self.pieces += 1
            if self.on_piece:
                self.on_piece(f)
            if int(f[3]) + nl.PIECE >= int(f[4]):
                for place, s in self.sets.items():
                    if s[0] == int(f[1]):
                        s[1] |= 1 << int(f[2])
                        self.log.append(("D", place, int(f[2])))
        else:
            self.log.append((f[0], f[-1]))
        self.report()
        await asyncio.sleep(0)
        return True


def run_feed(monkeypatch, until, plan=None, paint=None, on_piece=None):
    planes = np.zeros((nl.S, nl.S, 2), np.uint8)

    async def good_plan(shop, p, nights=7):
        return frames(nights)

    async def good_paint(shop, p, f):
        return planes
    monkeypatch.setattr(nl, "plan", plan or good_plan)
    monkeypatch.setattr(nl, "paint", paint or good_paint)

    async def go():
        screen = FakeScreen()
        screen.feed = feed = nl.Feed(screen, nl.Shop(None, Path("unused")))
        screen.on_piece = (lambda f: on_piece(screen, f)) if on_piece else None
        screen.report()
        task = asyncio.create_task(feed.run())
        for _ in range(3000):
            await asyncio.sleep(0.002)
            if until(screen) or task.done():
                break
        task.cancel()
        await asyncio.gather(task, return_exceptions=True)
        return screen
    return asyncio.run(go())


def test_feed(monkeypatch):
    s = run_feed(monkeypatch, lambda s: len([x for x in s.log if x[0] == "D"]) == 12)
    assert s.log[0][0] == "P"
    sent = [x[1:] for x in s.log if x[0] == "D"]
    assert [i for p, i in sent if p == 3] == [6, 7, 8, 0, 1, 2, 3, 4, 5]
    assert [i for p, i in sent if p == 5] == [6, 7, 8]                       # no more than fit beside it
    assert s.log.count(("L", 3, "")) == 1


def test_feed_turns_to_another_place(monkeypatch):
    def swipe(s, f):
        if f[3] == "36000" and s.want == 3:
            s.want, s.next = 9, 11
    s = run_feed(monkeypatch, lambda s: ("D", 9, 5) in s.log, on_piece=swipe)
    assert not [x for x in s.log if x[:2] == ("D", 3)]


def test_feed_waits_for_the_screen(monkeypatch):
    """No more than a few pieces are on the way at a time."""
    line = []

    def slow(s, f):
        s.pieces -= 1                                                      # taken in later than it was sent
        line.append(1)
        assert len(line) <= nl.AHEAD

        def taken():
            line.pop()
            s.pieces += 1
            s.report()
        asyncio.get_running_loop().call_later(0.01, taken)
    s = run_feed(monkeypatch, lambda s: ("D", 3, 6) in s.log, on_piece=slow)
    assert ("D", 3, 6) in s.log


def test_feed_says_what_is_wrong(monkeypatch):
    async def down(shop, p, nights=7):
        raise nl.SourceDown("x")
    s = run_feed(monkeypatch, lambda s: ("S", "NO SOURCE") in s.log, plan=down)
    assert ("S", "NO SOURCE") in s.log

    async def summer(shop, p, nights=7):
        return frames(nights=0)
    s = run_feed(monkeypatch, lambda s: ("D", 3, 1) in s.log, plan=summer)
    assert ("L", 3, "NO DARK NIGHTS") in s.log


def test_feed_plans_again_after_a_gap(monkeypatch):
    plans = []

    async def plan(shop, p, nights=7):
        plans.append(p.key)
        return frames(first=20800 if len(plans) == 1 else 20799)

    async def paint(shop, p, f):
        return None if f.view and f.view.night(0) == 20806 else np.zeros((nl.S, nl.S, 2), np.uint8)
    s = run_feed(monkeypatch, lambda s: ("D", 3, 5) in s.log, plan=plan, paint=paint)
    assert ("D", 3, 6) in s.log and len(plans) >= 2


# ---- the firmware -----------------------------------------------------------------------------------------------------------------
HARNESS = r"""
#include "nightlights.h"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
using namespace nightlights;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); return 1; } } while (0)
static void run(int ms) { for (int t = 0; t < ms; t += 20) frame(), esphome::fake_ms += 20; }
static void tap(int x, int y) { px::touch_down(x, y); run(80); px::touch_up(); run(100); }
static void hold(int x, int y) { px::touch_down(x, y); run(900); px::touch_up(); run(100); }
static void swipe(int dx, int dy) { px::touch_down(240, 200); run(40); px::touch_move(240 + dx, 200 + dy); run(40); px::touch_up(); run(60); }
static std::string set_text(int seq, int place, int first, int nights, bool with_maps) {
  std::string s = "L\t" + std::to_string(seq) + "\t" + std::to_string(place) + "\t\t900 km across\tA fact about the place, long enough to need a second line on the card.";
  for (int i = 0; i < nights; i++)
    s += "\n" + std::to_string(first + i) + "\t0\t" + std::to_string(1000000 + i * 86400) + "\tMON\tMON DEC " + std::to_string(i) + "\tNOAA-21|Moon\t50\t1\t40";
  if (with_maps) s += "\n77\t1\t0\tMAP\tMAP WITHOUT CLOUD|DEC 30\ta|b\t0\t0\t0\n1\t2\t0\t2016\tMAP WITHOUT CLOUD|2016\ta|b\t0\t0\t0";
  return s;
}
// A picture all of one light and moonlight, in pieces as the PC sends them.
static void picture(int seq, int i, int light, int moon, int stop = 1 << 30) {
  const int v0 = light << 16 | moon << 8 | light, v1 = moon << 16 | light << 8 | moon;
  std::string six;
  for (int v : {v0, v1}) for (int b = 18; b >= 0; b -= 6) six += (char) (48 + (v >> b & 63));
  std::string body;
  for (int k = 0; k < 3000; k++) body += six;
  for (int at_ = 0; at_ < BYTES && at_ < stop; at_ += 18000)
    update("D\t" + std::to_string(seq) + "\t" + std::to_string(i) + "\t" + std::to_string(at_) + "\t" + std::to_string(BYTES) + "\n" +
           body.substr(0, std::min(18000, BYTES - at_) / 3 * 4));
}
static int held(int k) { int n = 0; for (int i = 0; i < sets[k].n; i++) n += sets[k].f[i].ready; return n; }
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  esphome::fake_ms = 1000;
  px::begin(&panel);
  init();
  run(200);
  CHECK(mode == EMPTY && report().rfind("v0 n-1 k", 0) == 0);
  // rubbish does no harm
  for (const char *m : {"", "x", "D", "D\t1\t2\n", "L\t1\t2", "L\t\t\t\t\t\n\n", "P\t", "P\n", "S\t1", "D\t0\t0\t0\t460800\nabc", "L\t4\t99\t\t\t\n1\t0\t0\ta\tb\tc\t1\t1\t1"}) update(m);
  hold(240, 200);
  CHECK(menu);
  tap(200, 30), tap(200, 440);
  CHECK(menu && page == SETTINGS);
  hold(240, 200);
  CHECK(!menu);

  std::string p = "P\tCITIES#FFC46B|SEAS#6BE0B0";
  for (int i = 0; i < 20; i++) p += "\n" + std::string(i % 2 ? "1" : "0") + "\tPLACE " + std::to_string(i);
  update(p), update("S\t2000000\t0\t");
  CHECK(nplaces == 20 && ngroups == 2 && after == 7);
  update(set_text(5, 0, 300, 7, true));
  CHECK(sets[cur].seq == 5 && sets[cur].n == 9 && sets[cur].newest() == 6);
  // half a picture, then a piece out of turn: not shown
  picture(5, 6, 100, 50, 100000);
  update("D\t5\t6\t300000\t460800\nAAAA");
  run(200);
  CHECK(mode == EMPTY && held(cur) == 0);
  picture(5, 6, 0, 255);
  run(200);
  CHECK(mode == STAY && at == 6 && held(cur) == 1);
  const uint16_t blue_px = px::buf[100 * 480 + 100];
  CHECK((blue_px & 31) >= 29 && (blue_px >> 11) >= 25);
  for (int i : {7, 8, 0, 1, 2, 3, 4, 5}) picture(5, i, i * 20, 20);
  CHECK(pieces > 9 * 26 && report().find(" g" + std::to_string(pieces) + " ") != std::string::npos);
  CHECK(report().find("s5:1ff") != std::string::npos);
  // the loop: last night, maps, then from the oldest night on
  std::string seen;
  for (int t = 0, was = -1; t < 60000 && !round_done; t += 100) {
    run(100);
    if (mode == STAY && at != was) seen += std::to_string(was = at);
  }
  CHECK(seen == "678012345" || seen == "6780123456");
  CHECK(want == 0);
  run(8000);
  CHECK(want == 0);  // the next place isn't here: this one plays on
  // tap: facts, and the loop waits
  while (mode != STAY) run(20);
  tap(240, 200);
  CHECK(card);
  const int was_at = at;
  run(15000);
  CHECK(card && at == was_at);
  run(16000);
  CHECK(!card);
  // up and down: nights
  while (mode != STAY) run(20);
  int from = at;
  swipe(0, 120), run(700);
  CHECK(from == 0 || at == from - 1);
  from = at;
  swipe(0, -120), run(700);
  CHECK(at == from + 1);
  run(10000);
  CHECK(at == from + 1);  // stays
  // dragging along the bottom
  px::touch_down(30, 455), run(200);
  CHECK(scrubbing && at == 0);
  px::touch_move(450, 455), run(200);
  CHECK(at == 8);
  px::touch_move(900, 100), run(100);
  px::touch_up(), run(100);
  CHECK(!scrubbing && at == 8);
  // the next place comes by itself once its first picture is here
  update(set_text(6, 7, 400, 7, true));
  CHECK(sets[1 - cur].seq == 6);
  for (int i : {6, 7, 8}) picture(6, i, 200, 0);
  for (int t = 0; t < 120000 && want == 0; t += 100) run(100);
  CHECK(want == 7 && after == 14);
  run(4000);
  CHECK(sets[cur].seq == 6 && mode != EMPTY);
  // room: with every slot taken, pictures of the place on the screen take those of the one that left
  for (int i = 0; i < 6; i++) picture(6, i, 90, 90);
  CHECK(held(cur) == 9);
  // another night has come: pictures that are here stay
  update(set_text(8, 7, 401, 7, true));
  CHECK(held(cur) == 8 && !sets[cur].f[6].ready && sets[cur].f[5].ready);
  run(300);
  picture(6, 6, 1, 1);  // for a list that is gone
  CHECK(!sets[cur].f[6].ready);
  picture(8, 6, 1, 1);
  CHECK(held(cur) == 9);
  // a swipe to a place that isn't here: says so, and the old one stays behind it
  swipe(-150, 0);
  CHECK(want == 14 && waiting());
  run(500);
  update("S\t2000000\t14\tNO SOURCE");
  CHECK(trouble == "NO SOURCE");
  update(set_text(9, 14, 500, 2, false));
  picture(9, 1, 10, 10);
  run(5000);
  CHECK(!waiting() && sets[cur].place == 14 && sets[cur].newest() == 1);
  swipe(150, 0);
  CHECK(want == 7);
  run(6000);
  CHECK(sets[cur].place == 7);  // still held, so back at once
  // menu: a group, a place, settings
  hold(240, 200), tap(200, 90);
  CHECK(menu && page == 1);
  tap(60, 30);
  CHECK(page == GROUPS);
  tap(200, 90), tap(300, 90);
  CHECK(!menu && want == 3);
  hold(240, 200), tap(200, 440), tap(60, 190);
  CHECK(scope == 0);
  tap(400, 190);
  CHECK(scope == 1 && after == 5);
  tap(60, 110);
  CHECK(tour == T_OFF);
  tap(400, 430);
  CHECK(brief == 1);
  run(61000);
  CHECK(!menu);
  // quiet PC, every list replaced: nothing falls over
  run(300000);
  CHECK(quiet());
  for (int k = 0; k < 40; k++) {
    const int place = px::rnd() % 20, n = px::rnd() % 8;
    want = place, after = place_after(want, 1);
    update(set_text(100 + k, px::rnd() & 1 ? place : after, px::rnd() % 5, n, px::rnd() & 1));
    for (int j = px::rnd() % 4; j > 0; j--) picture(100 + k - px::rnd() % 2, px::rnd() % 9, px::rnd() & 255, px::rnd() & 255);
    if (px::rnd() & 1) swipe(px::rnd() & 1 ? 150 : -150, 0);
    if (px::rnd() % 4 == 0) px::touch_down(px::rnd() % 480, 455), run(100), px::touch_up();
    run(px::rnd() % 4000);
    for (int s = 0; s < nslots; s++)
      if (slots[s].set >= 0) CHECK(slots[s].frame < sets[slots[s].set].n && sets[slots[s].set].f[slots[s].frame].slot == s);
    for (const Set &s : sets)
      for (int i = 0; i < s.n; i++) CHECK(s.f[i].slot < 0 ? !s.f[i].ready : slots[s.f[i].slot].set == (int) (&s - sets));
    if (mode != EMPTY) CHECK(at < sets[cur].n);
  }
  puts("ok");
  return 0;
}
"""


@pytest.mark.skipif(not shutil.which("clang++"), reason="needs clang++")
def test_firmware(tmp_path):
    for name, body in fw_sim.STUBS.items():
        p = tmp_path / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (tmp_path / "t.cpp").write_text(HARNESS, encoding="utf-8")
    exe = tmp_path / ("t.exe" if os.name == "nt" else "t")
    subprocess.run(["clang++", "-std=c++17", "-O1", "-w", f"-I{tmp_path / 'stubs'}", f"-I{FIRMWARE}", str(tmp_path / "t.cpp"),
                    "-o", str(exe)], check=True)
    out = subprocess.run([str(exe)], capture_output=True, text=True, timeout=300)
    assert out.stdout.strip() == "ok", out.stdout + out.stderr
