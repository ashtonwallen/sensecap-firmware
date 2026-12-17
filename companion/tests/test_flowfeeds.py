import asyncio
import time

import httpx
import numpy as np
import pytest

from sensecap import currents, flowfeed as ff, fronts, jetstream, smoke, stormflow, swell

FEEDS = [currents.FEED, jetstream.FEED, fronts.FEED, swell.FEED, smoke.FEED, stormflow.FEED]


def _fake(feed, values: dict[str, float]) -> dict:
    n = ff.N + 1
    t0 = int(time.time()) // 3600 * 3600
    d = {"fetched": time.time(), "time": [t0 + 3600 * h for h in range(feed.hours)]}
    for k, x in values.items():
        d[k] = [[x] * feed.hours for _ in range(n)]
    return d


def _bytes(line: str) -> np.ndarray:
    return np.frombuffer(bytes.fromhex(line.split("\t")[3]), dtype=np.uint8).reshape(-1, 3).astype(int)


@pytest.mark.parametrize("feed", FEEDS, ids=lambda f: f.id)
def test_regions_fit_the_firmware(feed):
    assert len(feed.regions) <= feed.max_views
    names = [r.view.name for r in feed.regions]
    assert len(set(names)) == len(names)
    assert all(len(n) <= 13 for n in names)
    for r in feed.regions:
        x, y = r.view.px(r.home[1], r.home[2])
        assert 0 <= x < 480 and 0 <= y < ff.MAP_H, (feed.id, r.view.name)
        if r.view.places is not None:
            assert r.home[0] in [p[0] for p in r.view.places]
    assert len(feed.steps) in (5, 7) and feed.steps[0] == 0
    assert feed.hours > feed.steps[-1] + feed.refresh / 3600


def test_fill_spreads_good_values_into_gaps():
    a = np.full(ff.N, np.nan)
    a[0] = 4.0
    ok = np.zeros(ff.N, bool)
    ok[0] = True
    out = ff.fill(a, ok)
    assert np.all(out == 4.0)
    b = np.arange(ff.N, dtype=float)
    assert np.array_equal(ff.fill(b, np.ones(ff.N, bool)), b)


def test_uv_directions():
    u, w = ff.uv(np.array([1.0]), np.array([90.0]), towards=True)     # current flowing east
    assert u[0] == pytest.approx(1) and w[0] == pytest.approx(0, abs=1e-9)
    u, w = ff.uv(np.array([1.0]), np.array([270.0]), towards=False)   # wind from the west blows east
    assert u[0] == pytest.approx(1) and w[0] == pytest.approx(0, abs=1e-9)


def test_currents_field_and_lines(monkeypatch):
    feed = currents.FEED
    monkeypatch.setattr(feed, "grid_of", lambda v: np.zeros((ff.MAP_H, 480), np.uint8))   # all sea
    store = ff.Store(feed, load=False)
    store.data = {feed.regions[1].view.name: _fake(feed, {"ocean_current_velocity": 2.0,
                                                          "ocean_current_direction": 0.0})}
    lines = ff.live_lines(feed, store, 1)
    b = _bytes(next(ln for ln in lines if ln.startswith("field\t1\t0")))
    assert np.all(b[:, 0] == 128) and np.all(b[:, 1] == 128 + 40) and np.all(b[:, 2] == 40)   # 0.05 mph steps
    meta = next(ln for ln in lines if ln.startswith("meta\t1\t0")).split("\t")
    assert meta[3] == "MINAS CHANNEL 2.0 MPH N" and meta[5] == "5"
    assert meta[4].startswith("FASTEST 2.0 MPH")
    assert lines[-1] == "info\tOPEN-METEO"
    assert len([ln for ln in lines if ln.startswith("slot")]) == 7
    assert ff.live_lines(feed, store, 0)[-1] == "info\tNO DATA"
    assert ff.live_lines(feed, store, 0, loading=True)[-1] == "info\tWAITING"


def test_currents_land_nodes_are_filled_and_left_out(monkeypatch):
    feed = currents.FEED
    g = np.ones((ff.MAP_H, 480), np.uint8)       # land
    g[:, :240] = 0                                # west half sea
    monkeypatch.setattr(feed, "grid_of", lambda v: g)
    spd = np.where(np.arange(ff.N) % ff.GW < 8, 1.0, 9.0)   # junk on land nodes
    u, w = feed.components(0, {"ocean_current_velocity": spd, "ocean_current_direction": np.zeros(ff.N)})
    assert np.allclose(w, 1.0) and np.allclose(u, 0, atol=1e-9)


def test_jet_units():
    feed = jetstream.FEED
    u, w, a = feed.field(0, {"spd": np.full(ff.N, 200.0), "dir": np.full(ff.N, 270.0)})
    assert np.all(u == 128 + 100) and np.all(w == 128) and np.all(a == 100)


def test_fronts_temperature_byte_and_edge():
    feed = fronts.FEED
    t = np.where(np.arange(ff.N) % ff.GW < 8, 20.0, 50.0)
    u, w, a = feed.field(1, {"spd": np.full(ff.N, 10.0), "dir": np.full(ff.N, 0.0), "temp": t})
    assert a[0] == 80 and a[-1] == 110 and np.all(w == 118)
    i, dt, dist = fronts.sharpest(t, feed.regions[1].view)
    assert dt == 30 and i % ff.GW in (7, 8)
    l1, l2, c = feed.meta(1, {"spd": np.full(ff.N, 10.0), "dir": np.full(ff.N, 0.0), "temp": t},
                          {"temp": 31.0, "spd": 12.0, "dir": 225.0})
    assert l1 == "PORTLAND 31*F 12 MPH SW" and c == 2 and l2.startswith("20 TO 50*F")


def test_swell_prefers_the_primary_swell():
    g = {"wave_height": np.array([2.0, 2.0]), "wave_direction": np.array([90.0, 90.0]),
         "wave_period": np.array([5.0, 5.0]), "swell_wave_height": np.array([1.5, 0.5]),
         "swell_wave_direction": np.array([180.0, 180.0]), "swell_wave_period": np.array([12.0, 12.0])}
    h, d, p = swell.sea(g)
    assert list(d) == [180.0, 90.0] and list(p) == [12.0, 5.0]


def test_swell_field(monkeypatch):
    feed = swell.FEED
    monkeypatch.setattr(feed, "grid_of", lambda v: np.zeros((ff.MAP_H, 480), np.uint8))
    one = lambda x: np.full(ff.N, x)
    g = {"wave_height": one(3.0), "wave_direction": one(180.0), "wave_period": one(10.0),
         "swell_wave_height": one(2.0), "swell_wave_direction": one(180.0), "swell_wave_period": one(10.0)}
    u, w, a = feed.field(0, g)
    # from the south: travels north, period 10 s x 6
    assert np.all(u == 128) and np.all(w == 128 + 60) and np.all(a == 30)


def test_smoke_classes():
    pm = np.array([3, 10, 25, 40, 80, 5, 5, 5, 30])
    du = np.array([0, 0, 0, 0, 0, 50, 200, 900, 25])
    assert list(smoke.classes(pm, du)) == [0, 1, 2, 3, 4, 5, 6, 7, 2]


def test_om_fetch_reads_lists_and_wraps_longitudes():
    seen = {}

    def handler(req: httpx.Request):
        seen["lon"] = req.url.params["longitude"]
        n = len(req.url.params["latitude"].split(","))
        return httpx.Response(200, json=[{"hourly": {"time": [0, 3600], "x": [1.0, None]}} for _ in range(n)])

    async def go():
        async with httpx.AsyncClient(transport=httpx.MockTransport(handler)) as http:
            return await ff.om_fetch(http, "https://example.invalid", [(10, -200.0), (11, 20.0)], ff.Budget(), {},
                                     ["x"], "test")
    out = asyncio.run(go())
    assert seen["lon"] == "160.000,20.000"
    assert out["time"] == [0, 3600] and out["x"] == [[1.0, None], [1.0, None]]
    assert np.isnan(ff.arr(out["x"], 1)).all()


def test_line_keys_cover_the_class_column():
    assert ff.line_key("meta\t3\t1\ta\tb\t4") == "meta\t3\t1"
