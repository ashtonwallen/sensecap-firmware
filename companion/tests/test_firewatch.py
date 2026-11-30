"""Fire Watch: FIRMS and WFIGS parsing, picking the fires, card lines, maps and the empty case (no network)."""
import time

import pytest

fw = pytest.importorskip("sensecap.firewatch")

NOW = 1796000000   # 2026-11-30 00:53 UTC

CSV = """latitude,longitude,bright_ti4,scan,track,acq_date,acq_time,satellite,confidence,version,bright_ti5,frp,daynight
38.01,-105.07,330.1,0.4,0.37,2026-11-29,1912,N20,nominal,2.0NRT,290.1,5.2,D
38.02,-105.08,331.0,0.4,0.37,2026-11-29,0812,N20,nominal,2.0NRT,280.1,1.2,N
44.30,-71.00,300.0,0.4,0.37,2026-11-28,0001,N20,low,2.0NRT,280.1,0.9,N
bad,row
"""


def incident(name, state, acres, cont, disc, mod, x=-105.0, y=38.0, irwin="{A}", out=None):
    return {"attributes": {"IncidentName": name, "POOState": f"US-{state}", "IncidentSize": acres,
                           "PercentContained": cont, "FireDiscoveryDateTime": disc * 1000,
                           "ModifiedOnDateTime_dt": mod * 1000, "IrwinID": irwin, "FireOutDateTime": out},
            "geometry": {"x": x, "y": y}}


def test_firms_rows_and_24_hour_window():
    dets = fw.parse_firms(CSV)
    assert len(dets) == 3 and dets[0].frp == 5.2
    assert dets[0].t == 1795979520   # 2026-11-29 19:12 UTC
    merged = fw.merge_dets([dets, dets], NOW)
    assert len(merged) == 2          # duplicates dropped, the 2026-11-28 00:01 pass is older than 24 hours


def test_names_are_cleaned():
    assert fw.clean_name("0449 PORCUPINE RIDGE") == "PORCUPINE RIDGE"
    assert fw.clean_name("BEE HAVEN (2) (24-06)") == "BEE HAVEN"
    assert fw.clean_name("Aspen Acres Fire") == "ASPEN ACRES"
    f = fw.Fire("x", "ASPEN ACRES", "COLORADO", "CO", 38, -105, 10, 0, 0, 0)
    assert fw.fire_title(f) == "ASPEN ACRES FIRE"
    f.name = "BIG BAR COMPLEX"
    assert fw.fire_title(f) == "BIG BAR COMPLEX"


def test_picking_active_large_new_and_new_england():
    day = 86400
    js = {"features": [
        incident("Aspen Acres", "CO", 102007, 96, NOW - 150 * day, NOW - 2 * day, irwin="{1}"),
        incident("Done", "OR", 50000, 100, NOW - 100 * day, NOW - 1 * day, irwin="{2}"),       # fully contained
        incident("Old Record", "OR", 40000, 90, NOW - 100 * day, NOW - 60 * day, irwin="{3}"),  # untouched 60 days
        incident("Wild River", "NH", 821, 75, NOW - 28 * day, NOW - 5 * day, -71.0, 44.3, "{4}"),
        incident("Brand New", "TX", 3, None, NOW - 3600, NOW - 3600, irwin="{5}"),
        incident("Out", "CA", 900, 50, NOW - 3600, NOW, irwin="{6}", out=NOW * 1000),          # declared out
    ]}
    fires = fw.parse_incidents(js)
    assert [f.name for f in fires] == ["ASPEN ACRES", "DONE", "OLD RECORD", "WILD RIVER", "BRAND NEW"]
    assert [f.name for f in fw.pick_big(fires, NOW)] == ["ASPEN ACRES", "WILD RIVER"]
    assert [f.name for f in fw.pick_new(fires, NOW)] == ["BRAND NEW"]
    ne = fw.pick_ne(fires, NOW)
    assert [f.name for f in ne] == ["WILD RIVER"] and ne[0].region == "NEW HAMPSHIRE"


def test_canada_perimeters_only_when_still_growing():
    feat = lambda last: {"properties": {"area": 1000.0, "firstdate": "2026-11-27T10:00:00Z", "lastdate": last},
                         "geometry": {"type": "Polygon", "coordinates": [[[-117, 55], [-116.9, 55], [-116.9, 55.1],
                                                                          [-117, 55]]]}}
    out = fw.parse_canada({"features": [feat("2026-11-29T20:00:00Z"), feat("2026-10-01T20:00:00Z")]}, NOW)
    assert len(out) == 1 and out[0].country == "CA" and round(out[0].acres) == 2471
    assert out[0].rings and fw.is_active(out[0], NOW)


def test_card_lines_fit_the_screen():
    assert fw.size_line(102007) == "102,007 ACRES (413 SQ KM)"
    assert fw.size_line(3.25) == "3.2 ACRES (0.01 SQ KM)"
    assert fw.size_line(0.1) == "0.1 ACRES (UNDER 0.01 SQ KM)"
    assert fw.size_line(None) == "SIZE NOT REPORTED"
    wx = fw.weather_lines({"wind_speed_10m": 18.2, "wind_direction_10m": 275, "wind_gusts_10m": 31,
                           "relative_humidity_2m": 19, "temperature_2m": 38.4})
    assert wx == ["WIND W 18 MPH, GUSTS 31", "HUMIDITY 19%, 38°F"]
    assert fw.weather_lines({}) == []


def test_fire_box_has_the_picture_shape_and_holds_the_perimeter():
    f = fw.Fire("x", "A", "CO", "CO", 38.0, -105.0, 100, 0, 0, 0,
                rings=[[(-105.3, 37.9), (-104.8, 37.9), (-104.8, 38.2), (-105.3, 38.2)]])
    w, s, e, n = fw.fire_box(f)
    assert w < -105.3 and e > -104.8 and s < 37.9 and n > 38.2
    import math
    assert abs((e - w) * math.cos(math.radians((s + n) / 2)) / (n - s) - fw.AREA_W / fw.AREA_H) < 1e-6
    d = [fw.Det(38.0, -105.0, NOW, 1), fw.Det(40.0, -105.0, NOW, 1)]
    assert len(fw.dets_near(f, d)) == 1


def test_quiet_case_pictures(tmp_path):
    src = fw.FireWatch()
    src.data_ok = True
    src.lists = {"big": [], "new": [], "ne": []}
    s = src._nothing("new")
    assert s.title == "NO NEW FIRES" and s.image.size == (fw.CW, fw.CH)
    s = src._nothing("big")
    assert s.title == "NO LARGE ACTIVE FIRES"
    # the empty map says so on the picture and on the card
    land = fw.LOGS / "ne_50m_land.geojson"
    if not land.exists():
        pytest.skip("Natural Earth not cached")
    im = fw.draw_map("map-ne", [], [], time.time())
    assert im.size == (fw.CW, fw.CH)


def test_slots_and_groups_line_up():
    assert len(fw.SLOTS) == 22 and fw.FireWatch.groups[0] == ("MAPS", 0xD8C8B0, 0, 3)
    assert sum(g[3] for g in fw.FireWatch.groups) == len(fw.SLOTS)
    assert fw.SLOTS[fw.FIRST[2]] == "big-1"
