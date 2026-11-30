import asyncio
import time

from sensecap import wind


def _fake(v: int) -> dict:
    n = wind.GW * wind.GH + 1
    t0 = int(time.time()) // 3600 * 3600
    return {"fetched": time.time(), "time": [t0 + 3600 * h for h in range(wind.HOURS)],
            "spd": [[10.0 + v] * wind.HOURS for _ in range(n)], "dir": [[270.0] * wind.HOURS for _ in range(n)],
            "gust": [[20.0] * wind.HOURS for _ in range(n)]}


def test_regions_fit_the_firmware():
    assert len(wind.REGIONS) <= wind.MAX_VIEWS
    names = [r.view.name for r in wind.REGIONS]
    assert len(set(names)) == len(names)
    assert all(len(n) <= 13 for n in names)          # fits the picker and the top line at scale 2
    for r in wind.REGIONS:
        x, y = r.view.px(r.home[1], r.home[2])
        assert 0 <= x < 480 and 0 <= y < wind.MAP_H, r.view.name


def test_live_lines_put_the_shown_region_first_and_name_its_home():
    store = wind.Store.__new__(wind.Store)
    store.data, store.tried = {wind.VIEWS[0].name: _fake(0), wind.VIEWS[6].name: _fake(6)}, {}
    lines = wind.live_lines(store, 6)
    fields = [ln.split("\t")[1] for ln in lines if ln.startswith("field")]
    assert fields[:5] == ["6"] * 5 and "0" in fields
    meta = next(ln for ln in lines if ln.startswith("meta\t6\t0"))
    assert "\tBUFFALO 16 MPH W" in meta
    assert lines[-1] == "info\tOPEN-METEO"
    assert wind.live_lines(store, 3)[-1] == "info\tNO DATA"


def test_budget_lets_one_region_through_at_once():
    b = wind.Budget()

    async def go():
        for n in (100, 100, 25):
            await asyncio.wait_for(b.take(n), 1)
    asyncio.run(go())
    assert sum(k for _, k in b.calls) == 225
