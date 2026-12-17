import time

import numpy as np

from sensecap import flowfeed as ff, stormflow as sf


def _g(**kw):
    base = {"precip": 0.0, "rain": 0.0, "showers": 0.0, "snow": 0.0, "code": 0}
    base.update(kw)
    return {k: np.array([float(v)]) for k, v in base.items()}


def test_kinds():
    assert sf.kinds(_g())[0] == 0
    assert sf.kinds(_g(precip=0.002, snow=0.01))[0] == 0
    assert sf.kinds(_g(precip=0.02, snow=0.14, code=71))[0] == 1
    assert sf.kinds(_g(precip=0.1, snow=0.7, code=73))[0] == 2
    assert sf.kinds(_g(precip=0.185, rain=0.02, snow=1.157, code=75))[0] == 3   # Portland tonight
    assert sf.kinds(_g(precip=0.05, rain=0.05, code=61))[0] == 4
    assert sf.kinds(_g(precip=0.2, rain=0.1, showers=0.1, code=81))[0] == 5
    assert sf.kinds(_g(precip=0.5, rain=0.5, code=65))[0] == 6
    assert sf.kinds(_g(precip=0.1, rain=0.05, snow=0.35, code=67))[0] == 7     # freezing rain
    assert sf.kinds(_g(precip=0.1, rain=0.05, snow=0.35, code=61))[0] == 7     # half and half


def test_meta_lines():
    feed = sf.FEED
    n = ff.N
    g = {"precip": np.zeros(n), "rain": np.zeros(n), "showers": np.zeros(n), "snow": np.zeros(n),
         "code": np.zeros(n), "slp": np.full(n, 1000.0), "spd": np.full(n, 10.0), "dir": np.zeros(n),
         "gust": np.full(n, 20.0)}
    g["precip"][5], g["snow"][5] = 0.3, 2.1
    g["slp"][40] = 975
    home = {"precip": 0.185, "rain": 0.02, "showers": 0.0, "snow": 1.157, "code": 75.0, "gust": 41.0}
    l1, l2, c = feed.meta(0, g, home)
    assert l1 == "PORTLAND SNOW 1.2IN/H G41" and c == 3
    assert "SNOW 2.1 IN/H" in l2
    l1, l2, c = feed.meta(sf.STORM_V, g, home)
    assert l2.startswith("LOW 975 HPA")
    dry = dict(home, precip=0.0, rain=0.0, snow=0.0, code=3.0)
    assert feed.meta(0, g, dry)[0] == "PORTLAND DRY  GUST 41"
    u, w, a = feed.field(0, g)
    assert a[5] == 3 and a[0] == 0 and np.all(w == 118)


def test_storm_region_moves_and_keeps_a_home_in_view():
    for lat, lon in ((42.0, -66.0), (33.0, -78.0), (50.0, -55.0)):
        r = sf.storm_region(lat, lon)
        x, y = r.view.px(r.home[1], r.home[2])
        assert 0 <= x < 480 and 0 <= y < ff.MAP_H
        assert r.home[0] in [p[0] for p in r.view.places]
    assert sf.storm_region(43.0, -68.0).home[0] == "PORTLAND"


def test_lowest_and_refresh_times():
    pts = [(40, -70), (41, -69), (42, -68)]
    assert sf.lowest(pts, [1000.0, None, 990.0]) == (42, -68, 990.0)
    t0 = int(time.time()) // 3600 * 3600
    wet = {"time": [t0 + 3600 * h for h in range(5)], "precip": [[0.1] * 5] * ff.N}
    dry = {"time": wet["time"], "precip": [[0.0] * 5] * ff.N}
    assert sf.FEED.refresh_for(0, wet) == 3600 and sf.FEED.refresh_for(0, dry) == 3 * 3600
    assert sf.FEED.refresh_for(sf.STORM_V, dry) == 90 * 60
