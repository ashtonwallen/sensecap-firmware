"""Plane Spotter's overhead alert: closest approach, limits, slack, the ovh lines and where home comes from."""
import math

import pytest

pl = pytest.importorskip("sensecap.planes")


def plane(x=0.0, y=-2.0, track=0.0, gs=120.0, alt=3000, vr=0, ground=False, hexid="abc123", pos_time=1000.0):
    return {"x": x, "y": y, "track": track, "gs": gs, "alt": alt, "vr": vr, "ground": ground, "hex": hexid,
            "callsign": "JBU1234", "type": "A320", "pos_time": pos_time}


def test_straight_over():
    o = pl.overhead(plane(), 0, 0, 0)
    assert o["t"] == pytest.approx(60)            # 2 nm at 120 kt
    assert o["d"] == pytest.approx(0, abs=1e-9)
    assert o["elev"] == pytest.approx(90)
    assert o["alt"] == pytest.approx(3000)


def test_offset_pass_bearing_and_elevation():
    o = pl.overhead(plane(x=0.5), 0, 0, 100)      # passes half a mile east, home at 100 ft
    assert o["d"] == pytest.approx(0.5)
    assert o["brg"] == pytest.approx(90)
    assert pl.compass(o["brg"]) == "E"
    assert o["elev"] == pytest.approx(math.degrees(math.atan2(2900, 0.5 * pl.NM_FT)))
    o = pl.overhead(plane(x=1.0, y=-0.4, track=270, gs=150), 0.3, 0.2, 0)   # westbound, 0.6 nm south of home
    assert pl.compass(o["brg"]) == "S" and o["d"] == pytest.approx(0.6) and o["t"] == pytest.approx(16.8)


def test_time_window():
    assert pl.overhead(plane(y=-5.0), 0, 0, 0) is None             # 150 s away: not yet
    assert pl.overhead(plane(y=0.33), 0, 0, 0)["t"] == pytest.approx(-9.9)   # just past: still shown
    assert pl.overhead(plane(y=1.0), 0, 0, 0) is None              # 30 s past
    o = pl.overhead(plane(y=-2.0), 0, 0, 0, age=10)                 # a position 10 s old: 10 s nearer now
    assert o["t"] == pytest.approx(50)


def test_limits():
    assert pl.overhead(plane(alt=35000), 0, 0, 0) is None          # airliner at cruise
    assert pl.overhead(plane(alt=150), 0, 0, 0) is None            # below 200 ft above home
    assert pl.overhead(plane(ground=True), 0, 0, 0) is None
    assert pl.overhead(plane(gs=20, y=-0.5), 0, 0, 0) is None      # hovering or taxiing
    assert pl.overhead(plane(x=1.5), 0, 0, 0) is None              # 1.5 nm off at 3000 ft: 18 degrees
    high = plane(x=1.0, alt=9000)                                  # 1 nm off at 9000 ft: 56 degrees
    assert pl.overhead(high, 0, 0, 0) is None
    assert pl.overhead(high, 0, 0, 0, keep=True) is not None       # already shown: slack
    steep = plane(x=0.9, alt=9900)                                 # 0.9 nm off, 61 degrees up
    assert pl.overhead(steep, 0, 0, 0) is not None
    low = plane(x=0.7, alt=600)                                    # inside 0.8 nm but 8 degrees up
    assert pl.overhead(low, 0, 0, 0) is None


def test_vertical_rate():
    o = pl.overhead(plane(vr=-1000), 0, 0, 0)                      # descending 1000 ft/min for 60 s
    assert o["alt"] == pytest.approx(2000)


def test_watch_lines_soonest_first_and_slack():
    w = pl.OverheadWatch((pl.LAT0, pl.LON0, 0.0))                  # home at the field's reference point
    far = plane(y=-2.4, hexid="aaa111", pos_time=1000.0)           # 72 s
    near = plane(y=-1.0, hexid="bbb222", pos_time=1000.0)          # 30 s
    lines = w.lines([far, near], now=1000.0)
    assert [ln.split("\t")[1] for ln in lines] == ["BBB222", "AAA111"]
    f = lines[0].split("\t")
    assert f[0] == "ovh" and len(f) == 9 and f[2] == "30" and f[7] == "0.00" and f[8] == "0.00"
    edge = plane(x=0.9, y=-1.0, alt=8000, hexid="ccc333", pos_time=1000.0)   # 0.9 nm, 56 degrees: not alone
    assert w.lines([edge], now=1000.0) == []
    w.shown["ccc333"] = 995.0                                      # but shown a moment ago: kept
    assert len(w.lines([edge], now=1000.0)) == 1
    assert pl.OverheadWatch(None).lines([near], now=1000.0) == []


def test_load_home(tmp_path):
    cfg = tmp_path / "config.local.toml"
    cfg.write_text('[station]\nlatitude = 43.5\nlongitude = -70.25\naltitude_m = 30\n', encoding="utf-8")
    lat, lon, ft = pl.load_home(None, cfg)
    assert (lat, lon) == (43.5, -70.25) and ft == pytest.approx(98.4, abs=0.1)
    assert pl.load_home("43.6,-70.3", cfg)[:2] == (43.6, -70.3)
    assert pl.load_home(None, tmp_path / "missing.toml") is None
    cfg.write_text('[station]\nlatitude = 0.0\nlongitude = 0.0\n', encoding="utf-8")
    assert pl.load_home(None, cfg) is None
