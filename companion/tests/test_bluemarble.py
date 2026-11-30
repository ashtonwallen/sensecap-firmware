"""Blue Marble: EPIC frame choosing, the words for the side facing us, distances, Himawari frame times (no network)."""
import numpy as np
import pytest
from PIL import Image

bm = pytest.importorskip("sensecap.bluemarble")


def frame(date, lon=0.0, lat=-19.5):
    return {"image": f"epic_1b_{date.replace('-', '').replace(' ', '').replace(':', '')}", "date": date,
            "centroid_coordinates": {"lat": lat, "lon": lon},
            "dscovr_j2000_position": {"x": -772224.3, "y": -1068452.6, "z": -465021.5},
            "sun_j2000_position": {"x": -66205132.2, "y": -121095907.5, "z": -52491741.2}}


def test_pick_frames_keeps_time_order_and_fills_from_the_day_before():
    newest = [frame(f"2026-11-26 {h:02d}:00:00") for h in (20, 2, 8, 14)]
    before = [frame(f"2026-11-25 {h:02d}:00:00") for h in range(0, 24, 2)]
    out = bm.pick_frames(newest, before, n=6)
    assert [x["date"] for x in out] == ["2026-11-25 20:00:00", "2026-11-25 22:00:00", "2026-11-26 02:00:00",
                                        "2026-11-26 08:00:00", "2026-11-26 14:00:00", "2026-11-26 20:00:00"]


def test_pick_frames_spreads_a_long_day():
    newest = [frame(f"2026-06-21 {h:02d}:{m:02d}:00") for h in range(22) for m in (0,)]
    out = bm.pick_frames(newest, [], n=13)
    assert len(out) == 13 and out[0]["date"].startswith("2026-06-21 00") and out[-1]["date"].startswith("2026-06-21 21")
    assert [x["date"] for x in out] == sorted(x["date"] for x in out)


def test_facing_words():
    assert bm.facing(167.6, -19.5)[0] == "THE PACIFIC AND AUSTRALIA"
    assert bm.facing(32, -19.5) == ("AFRICA", "AFRICA")
    assert bm.facing(-49, -19.5)[0] == "SOUTH AMERICA"
    assert bm.facing(5, 20)[0] == "AFRICA AND EUROPE"
    assert bm.facing(-95, 20)[0] == "NORTH AMERICA"
    assert bm.facing(190, 0)[0] == "THE PACIFIC"      # wraps past the date line
    for table in (bm.FACING_SOUTH, bm.FACING_MID, bm.FACING_NORTH):
        assert all(len(w) <= 30 for _, w, _ in table)   # fits the strip's place field


def test_distances():
    d = bm.distances(frame("2026-11-26 00:03:42"))
    assert 1.3e6 < d["earth_km"] < 1.6e6
    assert 1.45e8 < d["sun_km"] < 1.52e8
    assert 0 < d["sev_deg"] < 15


def test_disc_crop_keeps_the_whole_globe():
    a = np.zeros((400, 400, 3), np.uint8)
    yy, xx = np.mgrid[:400, :400]
    a[(yy - 200) ** 2 + (xx - 210) ** 2 < 150 ** 2] = (60, 90, 160)
    l, t, r, b = bm.disc_crop(Image.fromarray(a))
    assert l * 400 < 60 and r * 400 > 360 and t * 400 < 50 and b * 400 > 350
    assert abs((r - l) - (b - t)) < 1e-6
    assert bm.disc_crop(Image.new("RGB", (100, 100))) is None


def test_himawari_frames():
    page = ('<select name="slt_time" onchange="chgSelect();">\n'
            '<option value=0100>01:10 UTC 30 November 2026</option>\n'
            '<option value=2350>00:00 UTC 30 November 2026</option>\n'
            '<option value=2340>23:50 UTC 29 November 2026</option>\n')
    fr = bm.himawari_frames(page)
    assert [h for h, _ in fr] == ["0100", "2350", "2340"]
    assert fr[0][1] - fr[2][1] == 80 * 60
