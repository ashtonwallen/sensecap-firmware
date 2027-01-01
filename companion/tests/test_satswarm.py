"""Satellite Swarm: the guard on CelesTrak's address, reading orbits, bringing them to one time against SGP4, the
messages, and the firmware's data and touch paths (firmware/satswarm.h compiled on the PC with clang++, skipped without
it). No network."""
import asyncio
import base64
import math
import shutil
import sys
import time
from pathlib import Path

import httpx
import numpy as np
import pytest

from sensecap import satswarm as ss

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import satswarm_preview  # noqa: E402
import fw_sim  # noqa: E402

T0 = 1798796800.0       # 2027-01-01 09:46:40 UTC
HEAD = ("OBJECT_NAME,OBJECT_ID,EPOCH,MEAN_MOTION,ECCENTRICITY,INCLINATION,RA_OF_ASC_NODE,ARG_OF_PERICENTER,MEAN_ANOMALY,"
        "EPHEMERIS_TYPE,CLASSIFICATION_TYPE,NORAD_CAT_ID,ELEMENT_SET_NO,REV_AT_EPOCH,BSTAR,MEAN_MOTION_DOT,MEAN_MOTION_DDOT")


def row(name="TEST 1", number=90001, n=15.2, e=0.0005, i=53.0, node=40.0, arg=90.0, m=10.0, epoch="2027-01-01T00:00:00.000000",
        object_id="2020-001A", ndot=0.0):
    return f"{name},{object_id},{epoch},{n},{e},{i},{node},{arg},{m},0,U,{number},999,1,0,{ndot},0"


def table(*rows):
    return "\n".join([HEAD, *rows]) + "\n"


# ---- CelesTrak's address -------------------------------------------------------------------------------------------
class Server:
    """Answers like CelesTrak would and counts what it is asked."""

    def __init__(self, code=200, body=None):
        self.code, self.body, self.asked = code, body, []

    def __call__(self, request):
        self.asked.append(request)
        if self.code is None:
            raise httpx.ConnectTimeout("no answer")
        group = request.url.params["GROUP"]
        text = self.body if self.body is not None else table(*[row(number=k) for k in range(ss.LEAST[group] + 1)])
        return httpx.Response(self.code, text=text, headers={"location": "https://elsewhere.example/"})


def ask(folder, server, t, times=1, step=600):
    """refresh() `times` times, `step` seconds apart, each with a Store read anew from disk, as after a restart."""
    async def go():
        new = 0
        async with httpx.AsyncClient(transport=httpx.MockTransport(server)) as http:
            for k in range(times):
                new += await ss.refresh(http, ss.Store(folder), now=lambda k=k: t + k * step, pause=0)
        return new
    return asyncio.run(go())


def test_one_download_a_day(tmp_path):
    s = Server()
    assert ask(tmp_path, s, T0, times=140) == 1          # almost a day, a restart every ten minutes
    groups = [r.url.params["GROUP"] for r in s.asked]
    assert groups == [ss.ACTIVE, *ss.DEBRIS]
    assert all(r.url.params["FORMAT"] == "csv" and r.url.host == "celestrak.org" for r in s.asked)
    assert all(r.headers["user-agent"] == ss.UA and "@" not in ss.UA for r in s.asked)
    ask(tmp_path, s, T0 + ss.DAY + 60)
    assert len(s.asked) == 5 and s.asked[-1].url.params["GROUP"] == ss.ACTIVE      # debris only every third day


@pytest.mark.parametrize("code,body,hours", [(403, "GP data has not updated", 24), (404, "", 24), (301, "", 24), (500, "", 6),
                                             (503, "", 6), (200, "<html>sorry</html>", 24), (200, HEAD, 24), (None, None, 2)])
def test_any_refusal_stops_everything(tmp_path, code, body, hours):
    bad = Server(code, body)
    ask(tmp_path, bad, T0, times=hours * 6 - 1)
    assert len(bad.asked) == 1                           # not even the other groups, and redirects aren't followed
    assert ss.Store(tmp_path).held(T0 + hours * 3600 - 60)
    store = ss.Store(tmp_path)
    for k in range(12):                                  # each time longer, a week at most
        store.refuse("again", 6 * 3600, T0)
    assert store.state["hold_until"] - T0 == 7 * ss.DAY


def test_refusal_keeps_what_is_there(tmp_path):
    ask(tmp_path, Server(), T0)
    before = ss.Store(tmp_path).text(ss.ACTIVE)
    ask(tmp_path, Server(500, "down"), T0 + 2 * ss.DAY)
    assert ss.Store(tmp_path).text(ss.ACTIVE) == before != ""
    good = Server()
    ask(tmp_path, good, T0 + 2 * ss.DAY + 7 * 3600)      # the wait is over; one good answer clears the count
    assert good.asked == [] and ss.Store(tmp_path).state["fails"] == 1      # but that group was tried today already
    ask(tmp_path, good, T0 + 3 * ss.DAY + 3600)
    assert ss.Store(tmp_path).state["fails"] == 0


def test_damaged_state_file(tmp_path):
    (tmp_path / "state.json").write_text("[1, 2", encoding="utf-8")
    assert ss.Store(tmp_path).state == {}
    (tmp_path / "state.json").write_text("[1, 2]", encoding="utf-8")
    assert ss.Store(tmp_path).due(ss.ACTIVE, T0)


def test_lost_notes_ask_for_nothing(tmp_path):
    now = time.time()
    ask(tmp_path, Server(), now)
    (tmp_path / "state.json").unlink()
    again = Server()
    ask(tmp_path, again, now + 3600)
    assert again.asked == []


def test_fallback_asks_once_a_day(tmp_path):
    tle = {"tle0": "ISS (ZARYA)", "tle1": "1 25544U 98067A   27001.50000000  .00007205  00000+0  13367-3 0  9991",
           "tle2": "2 25544  51.6329  41.1918 0006380 189.2133 170.8740 15.50086949602417"}
    asked = []

    def answer(request):
        asked.append(request.url.host)
        return httpx.Response(200, json=[tle]) if len(asked) > 1 else httpx.Response(502)

    async def go():
        feed = ss.Feed(ss.Store(tmp_path))
        async with httpx.AsyncClient(transport=httpx.MockTransport(answer)) as http:
            for k in range(100):                         # ten minutes apart, most of a day
                await feed.fallback(http, T0 + k * 600)
            assert len(asked) == 1 and feed.sats == []
            await feed.fallback(http, T0 + ss.DAY + 60)
            await feed.fallback(http, T0 + ss.DAY + 660)
        return feed
    feed = asyncio.run(go())
    assert len(asked) == 2 and len(feed.sats) == 1 and feed.source == "SATNOGS"


# ---- reading --------------------------------------------------------------------------------------------------------
def test_parse_and_groups():
    sats = ss.parse_csv(table(
        row("STARLINK-1008", 44714), row("ONEWEB-0012", 44057, i=87.9), row("KUIPER-00008", 60001), row("AMAZONAS 3", 39078, n=1.0027, i=0.05),
        row("NAVSTAR 84 (USA 545)", 64202, n=2.0056, i=55), row("COSMOS 2584 [GLONASS-K2]", 58000, n=2.13, i=64.8),
        row("GSAT0219 (GALILEO 23)", 43566, n=1.7, i=56), row("GSAT-16", 40332, n=1.0027, i=0.05), row("HST", 20580, n=15.3, i=28.5),
        row("COSMOS 2550", 49503), row("SOMETHING", 100123, object_id="2026-123AB"), row("NO ID", 5, object_id="")))
    K = ss
    assert [s.kind for s in sats] == [K.STARLINK, K.INTERNET, K.INTERNET, K.GEO, K.NAV, K.NAV, K.NAV, K.GEO, K.LANDMARK, K.OTHER,
                                      K.OTHER, K.OTHER]
    assert sats[-2].number == 100123 and sats[-2].year == 2026 and sats[-1].year == 0
    assert ss.parse_csv(table(row("FENGYUN 1C DEB", 30000)), debris=True)[0].kind == ss.JUNK


def test_bad_rows_are_left_out():
    good = row()
    sats = ss.parse_csv(table(good, row(n="x"), row(n=0), row(e=1.2), row(i=-5), row(epoch="soon"), row(m="nan"), "SHORT,1", ""))
    assert len(sats) == 1
    assert ss.parse_csv("") == [] and ss.parse_csv("<html>") == [] and ss.parse_csv(HEAD + "\n") == []


def test_satnogs_rows():
    tle1 = "1 25544U 98067A   27001.50000000  .00007205  00000+0  13367-3 0  9991"
    tle2 = "2 25544  51.6329  41.1918 0006380 189.2133 170.8740 15.50086949602417"
    sats = ss.parse_satnogs([{"tle0": "0 ISS (ZARYA)", "tle1": tle1, "tle2": tle2}, {"tle0": "X"}, None, {"tle1": "", "tle2": ""}])
    assert len(sats) == 1
    s = sats[0]
    assert (s.name, s.number, s.year, s.kind) == ("ISS (ZARYA)", 25544, 1998, ss.LANDMARK)
    assert s.n == pytest.approx(15.50086949) and s.i == pytest.approx(51.6329) and s.epoch == pytest.approx(1798804800, abs=1)
    assert ss.parse_satnogs({"detail": "throttled"}) == []


# ---- orbits --------------------------------------------------------------------------------------------------------
def place(s: ss.Sat) -> np.ndarray:
    """Where elements put a satellite at their own time, km."""
    m = big = math.radians(s.m)
    for _ in range(30):
        big -= (big - s.e * math.sin(big) - m) / (1 - s.e * math.cos(big))
    x, y = s.a * (math.cos(big) - s.e), s.a * math.sqrt(1 - s.e ** 2) * math.sin(big)
    w, o, i = (math.radians(v) for v in (s.arg, s.node, s.i))
    px, py = x * math.cos(w) - y * math.sin(w), x * math.sin(w) + y * math.cos(w)
    return np.array([px * math.cos(o) - py * math.cos(i) * math.sin(o), px * math.sin(o) + py * math.cos(i) * math.cos(o),
                     py * math.sin(i)])


@pytest.mark.parametrize("n,e,i,far", [(15.3, 0.0002, 53.0, 20), (14.3, 0.001, 98.2, 20), (2.0056, 0.01, 55.0, 25), (1.0027, 0.0003, 0.1, 30)])
def test_a_day_ahead_against_sgp4(n, e, i, far):
    from sgp4 import omm
    from sgp4.api import Satrec
    text = table(row(n=n, e=e, i=i))
    sat = Satrec()
    fields = dict(zip(HEAD.split(","), row(n=n, e=e, i=i).split(",")))
    omm.initialize(sat, fields)
    s = ss.parse_csv(text)[0]
    for hours in (0, 6, 24):
        b = ss.bring_to(s, s.epoch + hours * 3600)
        jd = 2440587.5 + s.epoch / 86400
        err, r, _ = sat.sgp4(jd, hours / 24)
        assert err == 0
        assert np.linalg.norm(place(b) - np.array(r)) < far


def test_old_fallen_and_docked_are_left_out():
    sats = ss.parse_csv(table(row("ISS (ZARYA)", 25544, n=15.5), row("POISK", 36086, n=15.5), row("OLD", 3, epoch="2026-10-01T00:00:00"),
                              row("FALLEN", 4, n=16.9), row("TWICE", 5, m=99), row("TWICE", 5, m=99), row("FRESH", 6, m=200)))
    out = ss.prepare(sats, T0)
    assert out[0].name == "ISS"
    assert sorted(s.name for s in out[1:]) == ["FRESH", "TWICE"]


def test_record_and_messages():
    sats = ss.prepare(ss.parse_csv(table(*[row(f"STARLINK-{k}", k, m=k % 360, ndot=1e-4) for k in range(10, 2010)],
                                         row("ISS (ZARYA)", 25544, node=200), row("A|B~C DEB", 7))), T0)
    lines = ss.messages(sats, T0, 42)
    assert all(len(ln) < 9000 for ln in lines)
    kinds = [ln.split("\t")[0] for ln in lines]
    assert kinds[0] == "s" and kinds[-1] == "h" and kinds.index("e") == kinds.index("n") - 1
    raw = b"".join(base64.b64decode(ln.split("\t")[3]) for ln in lines if ln[0] == "o")
    assert len(raw) == 16 * len(sats) == 16 * 2002
    b = raw[:16]
    s = sats[0]
    assert s.name == "ISS" and b[14] == ss.LANDMARK and b[15] == 2020 - 1957
    assert int.from_bytes(b[0:2], "little") / 65536 * 180 == pytest.approx(s.i, abs=0.003)
    assert int.from_bytes(b[9:12], "little") / (1 << 24) * 20 == pytest.approx(s.n, abs=2e-6)
    assert int.from_bytes(b[6:9], "little") / (1 << 24) * 360 == pytest.approx(s.m, abs=1e-4)
    names = "|".join(ln.split("\t")[3] for ln in lines if ln[0] == "n").split("|")
    assert len(names) == len(sats) and names[0] == "ISS" and "A/B-C DEBRIS" in names and "~10" in names
    assert lines[-1].split("\t")[2] == "0=SPACE STATION"


def test_head_says_what_is_there(tmp_path):
    feed = ss.Feed(ss.Store(tmp_path))
    feed.read()
    assert feed.head(T0).split("\n")[1] == "i\tNO DATA\t0\t"
    assert feed.head(T0, loading=True).split("\n")[1] == "i\tLOADING\t0\t"
    ask(tmp_path, Server(), T0)
    feed = ss.Feed(ss.Store(tmp_path))
    feed.read()
    assert len(feed.sats) > 5000 and feed.head(T0).split("\n")[1] == f"i\t\t{int(T0)}\tCELESTRAK"


# ---- the firmware ---------------------------------------------------------------------------------------------------
@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    work = tmp_path_factory.mktemp("satswarm")
    return satswarm_preview.build(work), work


def message(work, name, lines) -> str:
    (work / name).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    return f"msg {work / name}"


def reports(sim, *steps) -> list[str]:
    exe, work = sim
    return [ln.removeprefix("report: ") for ln in fw_sim.run_script(exe, work, list(steps)).splitlines()]


def crowd():
    rng = np.random.default_rng(5)
    rows = [row(f"STARLINK-{k}", k, node=rng.uniform(0, 360), m=rng.uniform(0, 360)) for k in range(100, 3100)]
    rows += [row(f"SAT {k}", k, n=1.0027, i=0.1, m=k % 360) for k in range(4000, 4200)]
    rows += [row(f"LONG {k}", k, n=2.0, e=0.7, i=63.4, m=k % 360) for k in range(5000, 5050)]
    return ss.prepare(ss.parse_csv(table(*rows, row("ISS (ZARYA)", 25544, i=51.6, n=15.5))), T0)


def test_firmware_shows_moves_and_answers(sim):
    _, work = sim
    sats = crowd()
    all_ = message(work, "all.txt", [f"t\t{T0}\t-18000", f"i\t\t{int(T0) - 3600}\tCELESTRAK", *ss.messages(sats, T0, 1)])
    r = reports(sim, "run 200", "report", all_, "run 200", "report", "swipe 400 240 100 240", "report", "swipe 240 400 240 100", "report",
                "hold 240 240", "report", "tap 60 240", "tap 350 283", "tap 240 462", "run 100", "report",
                "drag 150 240 330 200", "report", "run 130000", "report")
    assert "orbits 0" in r[0] and "dots 0" in r[0]
    assert "orbits 3251 drawn 3201+50" in r[1] and "view 0 speed 2" in r[1] and "known 1" in r[1]
    assert int(r[1].rsplit(" ", 1)[1]) > 1500
    assert "view 1 speed 2" in r[2] and "view 1 speed 3" in r[3] and "menu 1" in r[4]
    assert "drawn 1+50" in r[5] and "menu 0" in r[5]        # Starlink and the ring switched off
    assert "view 1" in r[6]                                 # a slow drag turns the globe and is no swipe
    assert "orbits 3251" in r[7]


def test_tap_finds_a_satellite_and_closes_it(sim):
    exe, work = sim
    sat = ss.prepare(ss.parse_csv(table(row("LONELY DEB", 77, n=14.0, i=90.0))), T0)
    start = ["swipe 240 100 240 400", "swipe 240 100 240 400", message(work, "one.txt", [f"t\t{T0}\t0", *ss.messages(sat, T0, 3)])]
    hide = ["hold 240 240", "tap 350 326", "tap 240 462"]           # the debris group off and the menu closed
    dark, lit = work / "dark.raw", work / "lit.raw"
    at = None
    for turn in ([], ["drag 100 200 380 200"]):                     # behind the Earth? Then from the other side
        fw_sim.run_script(exe, work, [*start, *turn, "run 1000", f"snap {lit}"])
        fw_sim.run_script(exe, work, [*start, *turn, "run 1000", *hide, "run 100", f"snap {dark}"])
        a, b = (np.fromfile(p, np.uint16).reshape(480, 480).astype(int) >> 11 for p in (lit, dark))
        d = np.abs(a - b)[90:370]
        if d.max() > 4:
            at = divmod(int(d.argmax()), 480)
            break
    assert at, "the satellite isn't in the picture"
    y, x = at[0] + 90, at[1]
    r = reports(sim, *start, *turn, "run 1000", f"tap {x} {y}", "report", "tap 100 440", "report", f"tap {x} {y}", "report",
                "run 62000", "report", "tap 240 400", "report")
    assert "chosen LONELY DEBRIS" in r[0] and "view 0" in r[0]
    assert "chosen -" in r[1] and "view 0" in r[1]                  # a tap on the card closes it
    assert "chosen LONELY DEBRIS" in r[2] and "chosen -" in r[3]    # it also closes by itself
    assert "view 1" in r[4]                                         # an empty place: next view


def test_firmware_survives_bad_data(sim):
    _, work = sim
    sats = crowd()[:900]
    good = ss.messages(sats, T0, 9)
    broken = ["t\tsoon", "i\tNO DATA", "s\t8\t-5\t0", "s\t8", "o\t8\t0\tAAAA", "o", "o\t", "s\t9\t900\t" + str(int(T0)), "o\t9\t5000\tAAAA",
              "o\t9\t-1\tAAAA", "o\t9\t0\t!!!!", "o\t9\t0\tAAA", "n\t9\t99999\tX|Y", "n\t9\t-4\tX", "h\t9\t", "h\t9\tx=1|5", "h\t9\t70000=Z",
              "z\t1\t2", "e\t4", "\t\t\t", "e"]
    r = reports(sim, message(work, "bad.txt", broken), "run 200", "report",
                message(work, "good.txt", [f"t\t{T0}\t0", *good]), "run 200", "report",
                message(work, "again.txt", ss.messages(sats[:500], T0 + 86400, 10)), "run 200", "report",
                message(work, "cut.txt", [ln[: len(ln) // 2] for ln in ss.messages(sats, T0, 11)]), "run 300", "report")
    assert "orbits 0" in r[0]
    assert "orbits 900" in r[1]
    assert "orbits 500" in r[2]                             # a newer, smaller set takes the place of the old one
    assert "orbits" in r[3]


def test_newer_set_keeps_places(sim):
    """A set given for a day later must put the satellites where the old one has them by then."""
    exe, work = sim
    sats = crowd()
    later = [b for b in (ss.bring_to(s, T0 + 86400) for s in sats) if b]
    a, b = work / "a.raw", work / "b.raw"
    clock = f"t\t{T0 + 86400}\t0"
    quiet = ["hold 240 240", "tap 60 170", "tap 280 400", "tap 240 462"]    # real time, no tour
    fw_sim.run_script(exe, work, [message(work, "x.txt", [f"t\t{T0}\t0", *ss.messages(sats, T0, 1)]), *quiet,
                                  message(work, "y.txt", [clock]), "run 200", f"snap {a}"])
    fw_sim.run_script(exe, work, [message(work, "x.txt", [f"t\t{T0}\t0", *ss.messages(sats, T0, 1)]), *quiet,
                                  message(work, "y.txt", [clock, *ss.messages(later, T0 + 86400, 2)]), "run 200", f"snap {b}"])

    def lit(p):
        v = np.fromfile(p, np.uint16).reshape(480, 480)[100:370]
        return ((v >> 5) & 63).astype(float)
    x, y = lit(a), lit(b)
    assert np.corrcoef(x.ravel(), y.ravel())[0, 1] > 0.9
