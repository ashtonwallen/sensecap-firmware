"""Seasons: file times, day pages, greenness rows, monthly picks, season words and slots (no network)."""
import datetime as dt

import pytest

se = pytest.importorskip("sensecap.seasons")

GCC = """date,year,doy,image_count,midday_filename,midday_r
2025-12-14,2025,348,40,bbc7_2025_12_14_120006.jpg,90.1,91.2,88.0,0.33,0.33,1,1,1,1,1,1,0.33,0.01,0.33,0.33,0.331,0.33,0.01,0.33,0.33,0.33,25.0,NA,NA,NA,NA,NA
2025-12-17,2025,351,40,bbc7_2025_12_17_120006.jpg,20.1,21.2,18.0,0.33,0.33,1,1,1,1,1,1,0.33,0.01,0.33,0.33,0.332,0.33,0.01,0.33,0.33,0.33,25.0,NA,NA,NA,NA,NA
2026-07-16,2026,197,40,bbc7_2026_07_16_120006.jpg,80.0,95.0,60.0,0.40,0.30,1,1,1,1,1,1,0.40,0.01,0.40,0.40,0.420,0.30,0.01,0.30,0.30,0.30,70.0,NA,NA,NA,NA,1
2026-11-28,2026,332,54,bbc7_2026_11_28_120006.jpg,66.8,75.0,85.7,0.32,0.29,1,1,1,1,1,1,0.33,0.002,0.33,0.33,0.335,0.29,0.01,0.29,0.31,0.31,24.7,NA,NA,NA,NA,NA
2026-12-01,2026,335,0,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA,NA
"""


def test_file_time_is_local_standard_time():
    # 15:31:44 EST (UTC-5) is 20:31:44 UTC
    t = se.file_time("howland1_2026_11_28_153144.jpg", -5)
    assert t == int(dt.datetime(2026, 11, 28, 20, 31, 44, tzinfo=dt.timezone.utc).timestamp())
    assert se.file_time("NEON.D01.BART.DP1.00033_2026_11_28_120006.jpg", -5) is not None
    assert se.file_time("howland1_IR_2026_11_28.meta", -5) is None
    assert se.archive_url("bbc7", "bbc7_2026_11_28_120006.jpg") == \
        "https://phenocam.nau.edu/data/archive/bbc7/2026/11/bbc7_2026_11_28_120006.jpg"


def test_browse_files_skip_infrared_and_other_sites():
    page = ('<a href="/data/archive/bbc1/2026/11/bbc1_2026_11_28_120137.jpg">'
            '<a href="/data/archive/bbc1/2026/11/bbc1_2026_11_28_120137.meta">'
            '<a href="/data/archive/bbc1/2026/11/bbc1_IR_2026_11_28_120137.jpg">'
            '<a href="/data/archive/bbc1/2026/11/bbc1_2026_11_28_090137.jpg">'
            '<a href="/data/archive/bbc11/2026/11/bbc11_2026_11_28_100137.jpg">')
    assert se.browse_files(page, "bbc1") == ["bbc1_2026_11_28_090137.jpg", "bbc1_2026_11_28_120137.jpg"]


def test_greenness_rows_and_monthly_picks():
    rows = se.parse_gcc(GCC)
    assert len(rows) == 5
    assert rows[0].midday == "bbc7_2025_12_14_120006.jpg" and rows[0].gcc == 0.331
    assert rows[2].gcc is None            # flagged as an outlier
    assert rows[4].midday == "" and rows[4].gcc is None
    picks = se.pick_monthly(rows, dt.date(2026, 11, 29))
    assert len(picks) == 12
    assert picks[0].midday == "bbc7_2025_12_14_120006.jpg"   # the bright one, nearest the 15th
    assert picks[7].midday == "bbc7_2026_07_16_120006.jpg"
    assert picks[11].midday == "bbc7_2026_11_28_120006.jpg"
    assert picks[3] is None
    assert se.year_months(dt.date(2026, 11, 29))[0] == (2025, 12)


def test_season_words():
    d = dt.date(2026, 11, 29)
    assert se.season_words(44.0, d, "DB", (0.05, 0.0)) == "LATE AUTUMN, TREES BARE"
    assert se.season_words(44.0, dt.date(2026, 5, 10), "DB", (0.5, 0.2)) == "LATE SPRING, LEAVES COMING OUT"
    assert se.season_words(44.0, dt.date(2026, 10, 5), "DB", (0.6, -0.2)) == "AUTUMN, LEAVES TURNING"
    assert se.season_words(-45.0, d, "GR", (0.9, 0.0)) == "LATE SPRING, AT ITS GREENEST"
    assert se.season_words(45.2, d, "EN", (0.5, 0.0)) == "LATE AUTUMN"
    assert se.season_words(71.3, d, "TN", None, polar_night=True) == "LATE AUTUMN, POLAR NIGHT"
    assert se.season_words(10.4, d, "EB", None) == "TROPICS, NO WINTER"
    assert all(len(se.season_words(lat, d, v, g)) <= 37 for lat in (-50, 0, 50) for v in ("DB", "GR", "AG")
               for g in ((0.1, 0), (0.5, 0.2), (0.5, -0.2), (0.9, 0), (0.5, 0)))


def test_sun_helpers():
    # Utqiagvik on Dec 15: polar night; Bartlett at noon in summer: high sun
    assert se.day_max_sun(71.29, -156.79, dt.date(2026, 12, 15), -9) < 0
    assert se.day_max_sun(44.06, -71.29, dt.date(2026, 6, 21), -5) > 65
    assert se.sun_threshold(30) == se.SUN_OK and se.sun_threshold(5) == 2


def test_slots_and_groups():
    src = se.Seasons()
    years = sum(s[4] for s in se.SITES)
    assert len(src.slots) == len(se.SITES) + years
    assert len(set(src.slots)) == len(src.slots)
    assert sum(n for _, _, _, n in src.groups) == len(src.slots)
    assert src.groups[0][0] == "MAINE & NEW ENGLAND" and src.slots[0] == "howland1:now"
    assert src.slots[1] == "howland1:year"
    assert all(len(g[0]) <= 20 for g in src.groups)
    assert all(len(s[2]) <= 26 and len(s[3]) <= 30 for s in se.SITES)
    assert len(src.slots) <= 100   # PIC_MAXSLOT in seasons.h
