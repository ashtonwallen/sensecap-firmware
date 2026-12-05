import pytest

from sensecap.airquality import (aqi_pm25, category, combine_channels, epa_correct, hexvals, line_key,
                                 parse_airnow, parse_purpleair)


@pytest.mark.parametrize("pm,aqi", [(0, 0), (9.0, 50), (9.04, 50), (9.1, 51), (12.0, 56), (35.4, 100), (35.5, 101),
                                    (55.4, 150), (55.5, 151), (125.4, 200), (125.5, 201), (225.4, 300),
                                    (225.5, 301), (325.4, 500), (600, 500)])
def test_aqi_breakpoints_2024(pm, aqi):
    assert aqi_pm25(pm) == aqi


def test_aqi_none_and_categories():
    assert aqi_pm25(None) is None
    assert [category(a) for a in (None, 0, 50, 51, 100, 101, 150, 151, 200, 201, 300, 301)] == \
        [0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6]


def test_epa_correction():
    assert epa_correct(10, 50) == pytest.approx(0.524 * 10 - 0.0862 * 50 + 5.75)
    assert epa_correct(700, 30) == pytest.approx(4.21e-4 * 700 ** 2 + 0.392 * 700 + 3.44)
    lo = 0.524 * 590 - 0.0862 * 40 + 5.75
    hi = 4.21e-4 * 590 ** 2 + 0.392 * 590 + 3.44
    w = 0.0244 * 590 - 13.9
    assert epa_correct(590, 40) == pytest.approx(w * hi + (1 - w) * lo)
    assert epa_correct(0, 90) == 0                   # never negative
    assert epa_correct(10, None) == epa_correct(10, 50)


def test_channels():
    assert combine_channels(10, 14) == 12
    assert combine_channels(10, 30) is None          # 20 apart and 100% of the mean: a bad channel
    assert combine_channels(1, 3) == 2               # far apart in percent but within 5 ug/m3
    assert combine_channels(None, 8) == 8
    assert combine_channels(None, None) is None


def test_parse_purpleair():
    js = {"fields": ["sensor_index", "last_seen", "humidity", "pm2.5_cf_1_a", "pm2.5_cf_1_b"],
          "data": [[1, 100, 50, 10.0, 10.0], [2, 100, 40, 2.0, 40.0], [3, 100, None, 4.0, None]]}
    out = parse_purpleair(js)
    assert set(out) == {"1", "3"}
    assert out["1"]["pm"] == pytest.approx(6.7, abs=0.05)
    assert out["1"]["aqi"] == aqi_pm25(out["1"]["pm"])


def test_parse_airnow():
    rows = [{"Latitude": 43.66, "Longitude": -70.25, "UTC": "2026-12-05T02:00", "Parameter": "PM2.5", "Value": 2.1,
             "AQI": 12, "Category": 1, "SiteName": "Portland Ocean Gateway",
             "AgencyName": "Maine Dept. of Environmental Protection", "FullAQSCode": "1"},
            {"Latitude": 43.66, "Longitude": -70.25, "UTC": "2026-12-05T02:00", "Parameter": "OZONE", "Value": 30,
             "AQI": 28, "Category": 1, "SiteName": "Portland Ocean Gateway",
             "AgencyName": "Maine Dept. of Environmental Protection", "FullAQSCode": "1"},
            {"Latitude": 43.0, "Longitude": -70.0, "UTC": "2026-12-05T02:00", "Parameter": "PM2.5", "Value": -999,
             "AQI": -999, "SiteName": "Broken", "AgencyName": "X", "FullAQSCode": "2"}]
    out = parse_airnow(rows)
    assert out["1"]["agency"] == "MAINE DEP"
    assert out["1"]["hours"]["2026-12-05T02:00"] == {"PM2.5": (2.1, 12), "OZONE": (30, 28)}
    assert out["2"]["hours"] == {}


def test_hexvals_and_keys():
    assert hexvals([(12.3, 56), (None, None)]) == "007B038" + "FFFFFFF"
    assert line_key("val\t1\t2\tABC") == "val\t1\t2"
    assert line_key("pts\t1\tx") == "pts\t1"
    assert line_key("info\tOLD DATA") == "info"


def test_step_labels():
    from sensecap.airquality import step_label
    now = 1_800_000_000
    assert step_label(0, now - 300, now).startswith("NOW  ")
    assert step_label(0, now - 3 * 3600, now).startswith("AS OF ")
    assert step_label(2, now - 7200, now).startswith("2 H AGO  ")
    assert step_label(3, None, now) == "3 H AGO"
