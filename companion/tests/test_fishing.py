import datetime as dt

import numpy as np
import pytest

from sensecap.fishing import (GH, GW, REGIONS, date_label, gear_class, grids, hours_of, levels, meta_lines,
                              rle_levels, scale_for, vessel_item)


def decode(code):
    out, cnt = [], 0
    for ch in code:
        if ch.isdigit():
            cnt = cnt * 10 + int(ch)
            continue
        out += [0 if ch == "." else ord(ch) - 64] * (cnt or 1)
        cnt = 0
    return out


def test_gear_classes():
    assert gear_class("trawlers") == 1
    assert gear_class("DREDGE_FISHING") == 2
    assert gear_class("drifting_longlines") == gear_class("set_longlines") == 3
    assert gear_class("pots_and_traps") == 4
    assert gear_class("set_gillnets") == 5
    assert gear_class("fishing") == gear_class("pole_and_line") == gear_class(None) == 6


def test_date_labels():
    assert date_label(dt.date(2026, 11, 25), dt.date(2026, 12, 1)) == "NOV 25 - DEC 1"
    assert date_label(dt.date(2026, 12, 1), dt.date(2026, 12, 1)) == "DEC 1"
    assert date_label(dt.date(2026, 11, 2), dt.date(2026, 11, 9)) == "NOV 2 - 9"


def test_rle_round_trip():
    a = np.zeros((3, GW), dtype=np.uint8)
    a[0, 5:9] = 15
    a[2, 0] = 1
    a[2, -1] = 7
    assert decode(rle_levels(a)) == a.reshape(-1).tolist()
    assert decode(rle_levels(np.zeros((2, GW), dtype=np.uint8))) == [0] * (2 * GW)


def test_grids_keep_hours_and_window():
    view = REGIONS[0].view
    la, lo = view.latlon(240, 210)
    cells = [["2026-11-30", "trawlers", 3.0, la, lo], ["2026-11-30", "fishing", 1.0, la, lo],
             ["2026-11-01", "trawlers", 9.0, la, lo]]
    g = grids(view, cells, "LOW", dt.date(2026, 11, 24), dt.date(2026, 11, 30))
    assert g.shape == (7, GH, GW)
    assert g[1].sum() == pytest.approx(3.0)
    assert g[6].sum() == pytest.approx(1.0)
    assert np.count_nonzero(g[1]) > 1                  # a 0.1 degree cell covers several 2 px cells


def test_levels_and_inverse():
    h = np.array([0, 0.01, 0.1, 1, 10, 100], dtype=float)
    h0, hmax = 0.2, 10.0
    lv = levels(h, h0, hmax, halo=0)
    assert lv[0] == 0 and all(lv[1:] >= 1) and list(lv) == sorted(lv) and lv[-1] == 15
    assert hours_of(int(levels(np.array([1.0]), h0, hmax, halo=0)[0]), h0, hmax) == pytest.approx(1.0, rel=0.35)
    halo = levels(np.array([[0, 0, 0], [0, 10.0, 0], [0, 0, 0]]), h0, hmax)
    assert halo[1, 1] == 15 and halo[0, 0] == 10


def test_scale_and_meta():
    g = np.zeros((7, 4, 4))
    g[1, 0, 0], g[6, 1, 1] = 30, 10
    h0, hmax = scale_for(g)
    assert 0 < h0 < hmax <= 30
    vessels = [{"gear": "trawlers"}, {"gear": "fishing"}]
    l1, l2 = meta_lines(g, vessels, 0)
    assert l1 == "40 FISHING HOURS" and "TRAWLERS 75%" in l2 and len(l2) <= 27
    assert meta_lines(g, vessels, 1)[0] == "30 H  TRAWLERS"
    assert meta_lines(g, vessels, 2) == ("NO DREDGES", "IN THIS WINDOW")


def test_vessel_item():
    v = {"name": "ANDREA A|X;Y", "flag": "USA", "gear": "trawlers", "hours": 77.4, "from": "2026-11-25",
         "to": "2026-12-01"}
    assert vessel_item(v) == "ANDREA A/X,Y|USA|1|77|NOV 25 - DEC 1"
