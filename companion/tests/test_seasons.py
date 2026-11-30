"""Seasons: file times, greenness rows, week targets, frame judging, steadiness, frames, messages (no network)."""
import datetime as dt
import io
import time

import numpy as np
import pytest
from PIL import Image

se = pytest.importorskip("sensecap.seasons")

GCC = """# comment
date,year,doy,image_count,midday_filename,midday_r
2026-11-20,2026,324,27,bbc7_2026_11_20_120006.jpg,90.1,91.2,88.0,0.33,0.33,1,1,1,1,1,1,0.33,0.01,0.33,0.33,0.331,0.33,0.01,0.33,0.33,0.33,25.0,NA,NA,NA,NA,NA
2026-11-21,2026,325,27,bbc7_2026_11_21_120006.jpg,20.1,21.2,18.0,0.33,0.33,1,1,1,1,1,1,0.33,0.01,0.33,0.33,0.332,0.33,0.01,0.33,0.33,0.33,25.0,NA,NA,NA,NA,NA
2026-11-22,2026,326,27,bbc7_2026_11_22_120006.jpg,80.0,95.0,60.0,0.40,0.30,1,1,1,1,1,1,0.40,0.01,0.40,0.40,0.420,0.30,0.01,0.30,0.30,0.30,70.0,NA,NA,NA,NA,1
2026-11-23,2026,327,27,bbc7_2026_11_23_120006.jpg,88.8,90.0,85.7,0.32,0.29,1,1,1,1,1,1,0.33,0.002,0.33,0.33,0.335,0.29,0.01,0.29,0.31,0.31,24.7,NA,NA,NA,NA,NA
2026-11-24,2026,328,0,None,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA
"""


def test_file_time_and_urls():
    t = se.file_time("howland1_2026_11_28_153144.jpg", -5)
    assert t == int(dt.datetime(2026, 11, 28, 20, 31, 44, tzinfo=dt.timezone.utc).timestamp())
    assert se.file_time("howland1_IR_2026_11_28.meta", -5) is None
    assert se.file_day("NEON.D01.BART.DP1.00033_2026_03_07_120006.jpg") == dt.date(2026, 3, 7)
    assert se.archive_url("bbc7", "bbc7_2026_11_28_120006.jpg") == \
        "https://phenocam.nau.edu/data/archive/bbc7/2026/11/bbc7_2026_11_28_120006.jpg"


def test_greenness_rows_and_candidates():
    rows = se.parse_gcc(GCC)
    assert len(rows) == 5
    assert rows[0].midday == "bbc7_2026_11_20_120006.jpg" and rows[0].gcc == 0.331
    assert rows[2].gcc is None            # flagged as an outlier
    assert rows[4].midday == "" and rows[4].gcc is None
    c = se.candidates(rows, dt.date(2026, 11, 21), 3, se.usual_brightness(rows))
    assert len(c) == 3                    # the dark day (region brightness under 25) is not a candidate
    assert "bbc7_2026_11_21_120006.jpg" not in [r.midday for r in c]


def test_week_targets():
    a = se.last_sunday(dt.date(2026, 11, 28))
    assert a == dt.date(2026, 11, 22) and a.weekday() == 6
    assert se.last_sunday(a) == a
    t = se.week_targets(a)
    assert len(t) == 52 and t[-1] == a and t[0] == a - dt.timedelta(days=357)
    assert all((t[k + 1] - t[k]).days == 7 for k in range(51))


def test_season_words_and_greenness_state():
    d = dt.date(2026, 11, 29)
    assert se.season_words(44.0, d, "DB", (0.05, 0.0)) == "LATE AUTUMN, TREES BARE"
    assert se.season_words(44.0, dt.date(2026, 5, 10), "DB", (0.5, 0.2)) == "LATE SPRING, LEAVES COMING OUT"
    assert se.season_words(-45.0, d, "GR", (0.9, 0.0)) == "LATE SPRING, AT ITS GREENEST"
    assert se.season_words(71.3, d, "TN", None, polar_night=True) == "LATE AUTUMN, POLAR NIGHT"
    assert all(len(se.season_words(lat, d, v, g)) <= 37 for lat in (-50, 0, 50) for v in ("DB", "GR", "AG")
               for g in ((0.1, 0), (0.5, 0.2), (0.5, -0.2), (0.9, 0), (0.5, 0)))  # one card line
    start = dt.date(2025, 11, 30)           # a year of greenness: low in winter, high in summer
    rows = [se.Row(start + dt.timedelta(days=k), "", 80.0,
                   0.33 + 0.08 * max(0.0, float(np.sin((k - 120) / 180 * np.pi)))) for k in range(365)]
    sm = se.smooth_gcc(rows)
    rng = se.gcc_range(sm, start, start + dt.timedelta(days=364))
    assert rng and rng[1] - rng[0] > 0.05
    rel, trend = se.gcc_state(sm, dt.date(2026, 5, 15), rng)
    assert 0.2 < rel < 0.9 and trend > 0
    assert se.gcc_state(sm, dt.date(2026, 2, 1), rng)[0] < 0.2
    assert se.gcc_range({start: 0.33}, start, start) is None


def _scene(seed=1, shift=(0, 0), fog=0.0, w=640, h=480):
    rng = np.random.default_rng(seed)
    a = np.zeros((h, w, 3), dtype=np.float32)
    a[: h // 3] = (150, 180, 220)                           # sky
    a[h // 3:] = (60, 110, 50)                              # trees
    for _ in range(60):                                     # trunks and rocks: edges that stay put
        x, y = rng.integers(0, w - 30), rng.integers(h // 3, h - 40)
        a[y: y + 40, x: x + 8] = (40, 35, 30)
        a[y: y + 8, x: x + 30] = (200, 190, 170)
    a = np.roll(a, shift, axis=(0, 1))
    a = a * (1 - fog) + 200 * fog
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))


def test_quality_prefers_clear_frames():
    clear, _ = se.features(_scene())
    st = se.site_stats([clear, se.features(_scene(2))[0], se.features(_scene(3))[0]])
    assert se.quality(clear, st) > 0.8
    assert se.quality(se.features(_scene(fog=0.7))[0], st) < 0.5
    assert se.quality(se.features(_scene().convert("L").convert("RGB"))[0], st) == 0.0   # infrared or grey
    dark = Image.fromarray((np.asarray(_scene()) * 0.1).astype(np.uint8))
    assert se.quality(se.features(dark)[0], st) == 0.0


def test_steadiness_finds_a_moved_camera():
    still = [se.features(_scene(1))[1] for _ in range(10)]
    shifts, _, moved = se.steadiness(still)
    assert not moved and all(abs(dx) < 1 and abs(dy) < 1 for dx, dy in shifts)
    bumped = still[:5] + [se.features(_scene(1, shift=(0, 18)))[1]] + still[6:]
    shifts, _, moved = se.steadiness(bumped)
    assert not moved and abs(shifts[5][0]) >= 3            # one frame off: moved back, not a moved camera
    other = [se.features(_scene(1, shift=(0, 40)))[1] for _ in range(5)]
    _, _, moved = se.steadiness(still[:6] + other)
    assert moved                                            # the last five frames show another view
    _, _, moved = se.steadiness(still[:6] + other, [True] * 6 + [False] * 5)
    assert not moved                                        # poor-looking frames that don't match: a covered lens


def test_prepare_makes_small_baseline_jpegs():
    b = se.prepare(_scene(w=1920, h=1080))
    assert len(b) <= se.JPEG_MAX
    im = Image.open(io.BytesIO(b))
    assert im.format == "JPEG" and not im.info.get("progressive") and not im.info.get("progression")
    assert im.width == 480 and im.height <= 448
    assert se.device_view(b).size == im.size
    noise = Image.fromarray(np.random.default_rng(1).integers(0, 255, (1080, 1920, 3), dtype=np.uint8))
    assert len(se.prepare(noise)) <= se.JPEG_MAX            # even a very busy picture fits


def test_messages_and_report():
    f = se.Frame("bbc7_2026_03_12_120006.jpg", dt.date(2026, 3, 12), b"\xff\xd8" + bytes(40000), 0xABCDEF01, 120,
                 "SPRING, GREENING UP")
    y = se.Year(0x1234, [f] * 3, dt.date(2026, 11, 22))
    lines = se.frame_lines(4, y)
    assert lines[0] == "y\t4\t00001234\t3" and lines[-1] == "ye\t4"
    noon = int(dt.datetime(2026, 3, 12, 12, tzinfo=dt.timezone.utc).timestamp())
    assert lines[1].split("\t") == ["yf", "4", "0", "abcdef01", str(noon), "120", "SPRING, GREENING UP"]
    msgs = se.frame_messages(4, 2, f)
    assert len(msgs) == 3 and all(len(m) < 32000 for m in msgs)
    head = msgs[1].split("\n")[0].split("\t")
    assert head[:4] == ["j", "4", "2", "abcdef01"] and head[5] == str(len(f.jpeg)) and int(head[4]) == 18000
    r = se.parse_report("3 f12 n4 d180 k2100 p s3:00001234:fff8 s4:00005678:8")
    assert r["cur"] == 3 and r["frame"] == 12 and r["next"] == 4 and r["paused"] and r["free"] == 2100
    assert r["decode"] == 180
    assert r["years"][3] == (0x1234, set(range(13)))
    assert r["years"][4] == (0x5678, {0})
    assert se.parse_report("3 f0 n-1 d0 k4200")["next"] is None
    assert se.parse_report("")["cur"] is None


def test_relay_sends_the_site_on_screen_first():
    src = se.Seasons()
    fr = [se.Frame(f"x_{k}", dt.date(2026, 1, 1), b"x" * 30000, k + 1, 255, "") for k in range(52)]
    src.years[0] = se.Year(7, fr, dt.date(2026, 11, 22))
    src.years[1] = se.Year(8, fr, dt.date(2026, 11, 22))
    rel = se.Relay(src)
    rel.on_report("0 f10 n1 d0 k4200")
    assert rel.next_send() == ("year", 0, 0)
    rel.year_sent[0] = time.time()
    rel.on_report("0 f10 n1 d0 k4200 s0:00000007:" + "0" * 13)
    assert rel.next_send() == ("frame", 0, 10)            # from the frame on screen onwards
    rel.on_report("0 f10 n1 d0 k100 s0:00000007:" + "f" * 13 + " s1:00000008:" + "0" * 13)
    assert rel.next_send() is None                         # no room left for the next site
    rel.on_report("0 f10 n1 d0 k2000 s0:00000007:" + "f" * 13 + " s1:00000008:" + "0" * 13)
    assert rel.next_send() == ("frame", 1, 0)
    assert rel.wanted()[:2] == [0, 1]


def test_sites_groups_and_cards():
    src = se.Seasons()
    assert len(src.slots) == len(se.SITES) and len(set(src.slots)) == len(src.slots)
    assert src.groups[0][0] == "NEW ENGLAND" and src.sites[0].group == "ne"
    assert sum(n for _, _, _, n in src.groups) == len(src.slots)
    assert all(len(g[0]) <= 20 for g in src.groups)
    assert all(len(s[2]) <= 21 and len(s[3]) <= 30 for s in se.SITES)
    assert 30 <= len(se.SITES) <= 64
    s = src.sites[0]
    s.lat, s.veg, s.elev, s.desc, s.ack = 44.0, "DB", 289, "Bartlett Experimental Forest", "Thanks to the USFS."
    src.status[0] = "ok"
    rows = src.card(0)
    kinds = [k for k, _ in rows]
    assert kinds[0] == "T" and "A" in kinds and "Z" in kinds and kinds[-1] == "C"
    assert any("PHENOCAM" in t for k, t in rows if k == "C")
    assert any("USFS" in t for k, t in rows if k == "B")
    blocks = dict(src.meta_blocks())
    assert "0" in blocks and "1" not in blocks             # only sites with a year are named
    assert blocks["0"][0].endswith("\t0\t0\tP")
