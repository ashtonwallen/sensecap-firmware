"""The orbits behind ISS, Cupola and Outpost: when CelesTrak is asked, reading its CSV, six-digit catalog numbers, and the
same places in the sky as the two-line elements gave. No network."""
import asyncio
import json
import time
from datetime import datetime, timedelta, timezone

import httpx
import numpy as np
import pytest
from skyfield.api import EarthSatellite

from sensecap import cupola, iss, outpost

T0 = 1798796800.0       # 2027-01-01 09:46:40 UTC
HOUR = 3600
HEAD = ("OBJECT_NAME,OBJECT_ID,EPOCH,MEAN_MOTION,ECCENTRICITY,INCLINATION,RA_OF_ASC_NODE,ARG_OF_PERICENTER,MEAN_ANOMALY,"
        "EPHEMERIS_TYPE,CLASSIFICATION_TYPE,NORAD_CAT_ID,ELEMENT_SET_NO,REV_AT_EPOCH,BSTAR,MEAN_MOTION_DOT,MEAN_MOTION_DDOT")
# The same elements in both forms; the CSV is a line CelesTrak sent on 2027-01-01.
ISS_CSV = ("ISS (ZARYA),1998-067A,2026-12-31T22:57:08.675424,15.50086949,.000638,51.6329,41.1918,189.2133,170.8740,0,U,25544,"
           "999,60241,.13367E-3,.7205E-4,0")
ISS_TLE = ("1 25544U 98067A   26365.95635041  .00007205  00000-0  13367-3 0  9992",
           "2 25544  51.6329  41.1918 0006380 189.2133 170.8740 15.50086949602413")


def row(name="TEST 1", number=90001, object_id="2020-001A", epoch="2027-01-01T00:00:00.000000", n=15.2, e=0.0005, i=53.0,
        node=40.0, arg=90.0, m=10.0, bstar="0"):
    return f"{name},{object_id},{epoch},{n},{e},{i},{node},{arg},{m},0,U,{number},999,1,{bstar},0,0"


def table(*rows):
    return "\r\n".join([HEAD, *rows]) + "\r\n"


@pytest.fixture(scope="module")
def sky():
    return iss.Sky()


# ---- when CelesTrak is asked ---------------------------------------------------------------------------------------
def key_of(request) -> str:
    return "iss" if request.url.params.get("CATNR") == "25544" else request.url.params["GROUP"]


class Server:
    """Answers like CelesTrak would and keeps what it is asked."""

    def __init__(self, code=200, body=None):
        self.code, self.body, self.asked = code, body, []

    def __call__(self, request):
        self.asked.append(request)
        if self.code is None:
            raise httpx.ConnectTimeout("no answer")
        key = key_of(request)
        good = table(ISS_CSV) if key == "iss" else table(*[row(number=k) for k in range(1, iss.GP_LEAST[key] + 1)])
        return httpx.Response(self.code, text=good if self.body is None else self.body,
                              headers={"location": "https://elsewhere.example/"})

    @property
    def keys(self):
        return [key_of(r) for r in self.asked]


def ask(folder, server, t, times=1, step=600, keys=tuple(iss.GP_SOURCES)):
    """fetch_gp() `times` times, `step` seconds apart; each reads its notes anew from disk, as after a restart."""
    async def go():
        async with httpx.AsyncClient(transport=httpx.MockTransport(server)) as http:
            for k in range(times):
                out = await iss.fetch_gp(http, keys, folder, now=lambda k=k: t + k * step)
        return out
    return asyncio.run(go())


def test_one_download_every_eight_hours(tmp_path):
    s = Server()
    out = ask(tmp_path, s, T0, times=48)                 # almost eight hours, a restart every ten minutes
    assert s.keys == ["iss", "visual", "starlink"]
    assert {k: len(v) for k, v in out.items()} == iss.GP_LEAST
    assert all(r.url.params["FORMAT"] == "csv" and r.url.host == "celestrak.org" and r.url.scheme == "https" for r in s.asked)
    ask(tmp_path, s, T0 + 8 * HOUR + 60)
    assert len(s.asked) == 6


def test_cupola_and_outpost_share_the_iss_file(tmp_path):
    s = Server()
    ask(tmp_path, s, T0, keys=("iss",))
    assert s.keys == ["iss"]
    ask(tmp_path, s, T0 + HOUR)
    assert s.keys == ["iss", "visual", "starlink"]


@pytest.mark.parametrize("code,body,hours", [(403, "GP data has not updated", 24), (404, "", 24), (301, "", 24), (500, "", 6),
                                             (503, "", 6), (200, "No GP data found", 24), (200, "<html>sorry</html>", 24),
                                             (200, HEAD, 24), (200, "\n".join(["ISS (ZARYA)", *ISS_TLE]), 24), (None, None, 2)])
def test_any_refusal_stops_everything(tmp_path, code, body, hours):
    bad = Server(code, body)
    out = ask(tmp_path, bad, T0, times=hours * 6 - 1)
    assert bad.keys == ["iss"]                           # not even the other groups, and redirects aren't followed
    assert out == {"iss": [], "visual": [], "starlink": []}
    good = Server()
    ask(tmp_path, good, T0 + hours * HOUR + 60)
    assert good.keys == ["iss", "visual", "starlink"]


def test_refusals_in_a_row_wait_longer(tmp_path):
    bad = Server(404, "")
    ask(tmp_path, bad, T0, times=14 * 24, step=HOUR)     # two weeks: after 1, 2, 4 and 7 days
    assert len(bad.asked) == 4


def test_refusal_keeps_what_is_there(tmp_path):
    before = ask(tmp_path, Server(), T0)
    bad = Server(500, "down")
    assert ask(tmp_path, bad, T0 + 9 * HOUR) == before
    assert len(bad.asked) == 1 and before["iss"][0]["NORAD_CAT_ID"] == "25544"


def test_a_crash_in_the_middle_counts_as_a_try(tmp_path):
    def crash(request):
        raise KeyboardInterrupt
    with pytest.raises(KeyboardInterrupt):
        ask(tmp_path, crash, T0)
    s = Server()
    ask(tmp_path, s, T0 + HOUR)
    assert "iss" not in s.keys
    ask(tmp_path, s, T0 + 3 * HOUR)
    assert "iss" in s.keys


def test_lost_notes_ask_for_nothing(tmp_path):
    now = time.time()
    ask(tmp_path, Server(), now)
    (tmp_path / "state.json").unlink()
    again = Server()
    assert ask(tmp_path, again, now + HOUR)["iss"] and again.asked == []


# ---- the three companions ------------------------------------------------------------------------------------------
def bare(cls, **fields):
    """One of the feeds with only what its orbit part uses: the rest would load maps."""
    feed = cls.__new__(cls)
    feed.__dict__.update(gp_at=0.0, pass_at=0.0, next_pass=None, now_pass=None, **fields)
    return feed


@pytest.mark.parametrize("module,cls,call,keys", [(iss, "Feeder", "refresh", ["iss", "visual", "starlink"]),
                                                  (cupola, "Feed", "elements", ["iss"]), (outpost, "World", "iss_pass", ["iss"])])
@pytest.mark.parametrize("code", [200, 404])
def test_companions(tmp_path, monkeypatch, module, cls, call, keys, code):
    monkeypatch.setattr(iss, "GP_CACHE", tmp_path)
    monkeypatch.setattr(iss.Sky, "passes", lambda *a, **k: [])
    server = Server(code)

    async def go():
        async with httpx.AsyncClient(transport=httpx.MockTransport(server)) as http:
            feed = bare(getattr(module, cls), http=http, sky=iss.Sky(), sats_at=0.0, crew_at=time.time() + 9e9)
            for _ in range(20):                          # the loops come round every two seconds
                await getattr(feed, call)()
                feed.gp_at = 0.0
        return feed
    feed = asyncio.run(go())
    assert server.keys == (keys if code == 200 else ["iss"])
    assert bool(feed.sky.iss) == (code == 200)


# ---- reading -------------------------------------------------------------------------------------------------------
def test_parse():
    rows = iss.parse_gp(table(ISS_CSV, row("STARLINK-38128", 100001, "2026-160A"), row("NEW", 799500123, "2027-001A")))
    assert [(r["OBJECT_NAME"], int(r["NORAD_CAT_ID"])) for r in rows] == [("ISS (ZARYA)", 25544), ("STARLINK-38128", 100001),
                                                                         ("NEW", 799500123)]
    assert iss.parse_gp(table(row(epoch="2027-01-01T00:00:00")))[0]["EPOCH"] == "2027-01-01T00:00:00.000000"


def test_bad_rows_are_left_out():
    bad = [row(n="x"), row(n=0), row(n="nan"), row(e=1.2), row(m="nan"), row(m=""), row(epoch="soon"), row(epoch=""),
           row(number="none"), row(bstar="x"), "SHORT,1", ""]
    assert len(iss.parse_gp(table(row(), *bad, row()))) == 2
    for text in ("", "<html>", HEAD, HEAD + "\n", "No GP data found", "\n".join(["ISS (ZARYA)", *ISS_TLE]), 'a,b\n"' + "x" * 200000):
        assert iss.parse_gp(text) == []


def test_same_places_as_the_two_line_elements(sky):
    old = EarthSatellite(*ISS_TLE, "ISS", sky.ts)
    sky.load({"iss": iss.parse_gp(table(ISS_CSV))})
    assert abs(sky.iss.epoch - old.epoch) * 86400 < 0.001
    t = sky.T(np.arange(T0, T0 + 3 * 86400, 300))
    assert np.linalg.norm(sky.iss.at(t).position.km - old.at(t).position.km, axis=0).max() < 0.05       # km
    a, b = sky.passes(sky.iss, T0, T0 + 3 * 86400), sky.passes(old, T0, T0 + 3 * 86400)
    assert len(a) == len(b) > 5
    for p, q in zip(a, b):
        assert p["rise"] == pytest.approx(q["rise"], abs=0.1) and p["max_el"] == pytest.approx(q["max_el"], abs=0.1)
        assert (p["visible"], p["start_dir"], p["end_dir"]) == (q["visible"], q["start_dir"], q["end_dir"])


def test_large_numbers_give_the_same_orbit(sky):
    sky.load({"visual": iss.parse_gp(table(*[row(f"SAT {n}", n) for n in (90001, 100001, 339999, 340000, 799500123)]))})
    t = sky.T(T0)
    places = [sat.at(t).position.km for _, _, sat in sky.others]
    assert len(places) == 5 and all(np.array_equal(p, places[0]) for p in places)


# ---- what is in the sky ----------------------------------------------------------------------------------------------
def test_iss_from_the_visual_group(sky):
    visual = iss.parse_gp(table(row("HST", 20580), ISS_CSV, row("CSS (TIANHE)", 48274)))
    sky.load({"iss": [], "visual": visual})
    assert sky.iss.model.satnum == 25544
    assert [(name, kind) for name, kind, _ in sky.others] == [("HUBBLE", "V"), ("TIANGONG", "V")]
    sky.load({"iss": [], "visual": visual[:1]})
    assert sky.iss is None and sky.age_h() > 9999


def test_age_of_the_elements(sky):
    epoch = datetime.now(timezone.utc) - timedelta(hours=30)
    sky.load({"iss": iss.parse_gp(table(row("ISS (ZARYA)", 25544, epoch=epoch.strftime("%Y-%m-%dT%H:%M:%S.%f"))))})
    assert sky.age_h() == pytest.approx(30, abs=0.01)


def launch(object_id, first, spacing, name="STARLINK-{}", count=20):
    epoch = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%f")
    return [row(name.format(first + k), first + k, f"{object_id}{chr(65 + k)}", epoch, n=15.9, m=10 + k * spacing)
            for k in range(count)]


def test_trains_with_six_digit_numbers(sky):
    def trains(*rows):
        sky.load({"starlink": iss.parse_gp(table(*rows))})
        return [sat.model.satnum for _, kind, sat in sky.others if kind == "T"]
    fresh, spread = launch("2026-297", 101800, 0.1), launch("2026-160", 100001, 18)
    found = trains(*spread, *fresh)
    assert len(found) == 1 and 101800 <= found[0] < 101820
    assert trains(*spread) == [] and trains(*fresh[:7]) == []
    assert trains(*launch("2026-298", 101900, 0.1, name="OBJECT {}")) == []
    assert trains(*launch("", 101900, 0.1)) == []
    # Only the 30 newest launches count, and the 1000th of a year comes after the 999th.
    older = [r for k in range(30) for r in launch(f"2026-{970 + k}", 110000 + 100 * k, 18, count=1)]
    assert trains(*fresh, *older) == [] and len(trains(*launch("2026-1000", 120000, 0.1), *older)) == 1


def test_state_file_is_readable(tmp_path):
    ask(tmp_path, Server(404, "<h1>Not Found</h1>"), T0)
    state = json.loads((tmp_path / "state.json").read_text(encoding="utf-8"))
    assert state["why"] == "HTTP 404 for iss: Not Found" and state["hold_until"] == T0 + 24 * HOUR
