"""Open Ocean: realtime2 parsing, plain-words places, groups and file names (no network)."""
import pytest

oo = pytest.importorskip("sensecap.openocean")

RT2 = """#YY  MM DD hh mm WDIR WSPD GST  WVHT   DPD   APD MWD   PRES  ATMP  WTMP  DEWP  VIS PTDY  TIDE
#yr  mo dy hr mn degT m/s  m/s     m   sec   sec degT   hPa  degC  degC  degC  nmi  hPa    ft
2026 11 30 00 50  70  9.0 11.0    MM    MM    MM  MM 1018.0  22.6  24.6  18.6   MM -0.7    MM
2026 11 30 00 40  80  9.0 12.0   2.6    11   6.8  41 1018.0  22.6  24.6  19.0   MM   MM    MM
2026 11 30 00 30  80  9.0 11.0    MM    MM    MM  MM 1017.9  22.6  24.6  19.3   MM   MM    MM
2026 11 29 20 30  80  9.0 11.0   9.9    20   6.8  41 1017.9  22.6  24.6  19.3   MM   MM    MM
2026 11 29 20 20  80  9.0 11.0   2.6    11   6.8  41 1017.9  22.6  24.6  19."""


def test_realtime2_newest_value_of_each_field():
    o = oo.parse_realtime2(RT2)
    assert o.t == 1795999800   # 2026-11-30 00:50 UTC
    assert o.v["WSPD"] == 9.0 and o.v["WDIR"] == 70 and o.v["PTDY"] == -0.7
    # waves are missing in the newest row: taken from 00:40, never from rows more than 3 hours older
    assert o.v["WVHT"] == 2.6 and o.v["DPD"] == 11 and o.at["WVHT"] == o.t - 600
    lines = oo.condition_lines(o)
    assert lines[0] == "WAVES 8.5 FT, 11 S APART, FROM NE"
    assert lines[1] == "WIND ENE 20 MPH, GUSTS 25"
    assert lines[2] == "AIR 73°F, WATER 76°F"
    assert lines[3] == "PRESSURE 30.06 IN, FALLING"
    assert lines[4] == "BUOY READINGS AT 00:50 UTC"
    assert all(len(ln) <= 37 for ln in lines)


def test_realtime2_bad_input():
    assert oo.parse_realtime2("") is None
    assert oo.parse_realtime2("<html>not found</html>") is None
    assert oo.condition_lines(None) == []


def test_place_words():
    assert oo.place_words(41.088, -66.546) == "180 MILES EAST OF CAPE COD"
    assert oo.place_words(41.088, -66.546, short=True) == "180 MI E OF CAPE COD"
    assert oo.place_words(43.525, -70.140) == "11 MILES SOUTHEAST OF PORTLAND"
    assert oo.place_words(21.30, -157.86) == "AT HONOLULU"
    # across the date line: a buoy west of 180 is still near the Aleutians
    assert oo.place_words(51.035, 179.808).endswith("OF AMCHITKA ISLAND")


def test_regions_and_groups():
    assert oo.region(41.088, -66.546) == "ne"
    assert oo.region(35.026, -75.380) == "ma"
    assert oo.region(32.502, -79.099) == "se"
    assert oo.region(27.557, -71.480) == "oa"
    assert oo.region(22.140, -94.112) == "gm"
    assert oo.region(19.820, -84.980) == "ca"
    assert oo.region(40.730, -137.420) == "cal"
    assert oo.region(46.147, -131.077) == "pnw"
    assert oo.region(53.930, -160.763) == "ber"
    assert oo.region(55.048, 175.246) == "ber"
    assert oo.region(56.296, -148.027) == "ak"
    assert oo.region(23.534, -153.752) == "hi"
    src = oo.OpenOcean(None)
    assert len(src.slots) == len(oo.STATIONS) + 2
    assert sum(n for _, _, _, n in src.groups) == len(src.slots)
    assert all(len(b.name) + 1 + len(b.id) <= 26 for b in src.buoys)   # strip name fits


def test_file_names_and_sun():
    prefix, t = oo.file_time("Z20A_2026_11_30_0010.jpg")
    assert prefix == "Z20A" and oo.file_name(prefix, t) == "Z20A_2026_11_30_0010.jpg"
    assert oo.file_time("None") is None
    # 2026-11-30 00:10 UTC: afternoon in Hawaii, night off Charleston
    assert oo.sun_elevation(23.5, -153.8, t) > 20
    assert oo.sun_elevation(32.5, -79.1, t) < -10
