"""Webb Now: reading the schedule, the programme files and the reports, placing targets, and the screen's touch paths."""
import asyncio
import io
import json
import math
import shutil
import sys
import zipfile
from pathlib import Path

import httpx
import numpy as np
import pytest
from PIL import Image

from sensecap import FIRMWARE
from sensecap import webbnow as w

WEEK = """Visit Information for OP Package 2636107f01

VISIT ID       PCS MODE    VISIT TYPE                     SCHEDULED START TIME  DURATION     SCIENCE INSTRUMENT AND MODE                         TARGET NAME                      CATEGORY                        KEYWORDS
-------------  ----------  -----------------------------  --------------------  -----------  --------------------------------------------------  -------------------------------  ------------------------------  --------------------------------
100:1:1        FINEGUIDE   PRIME TARGETED FIXED           2026-12-28T01:00:00Z  00/01:00:00  NIRCam Imaging                                      M-33-Mortar1                     Galaxy                          Disk galaxies, Spiral galaxies
                                                                                             MIRI Imaging                                        M-33-Mortar1
100:1:2        FINEGUIDE   PRIME TARGETED FIXED           2026-12-28T02:05:00Z  00/01:00:00  NIRCam Imaging                                      M-33-Mortar1                     Galaxy                          Disk galaxies, Spiral galaxies
555:1:1        NONE        PARALLEL DARK CALIBRATION      ^ATTACHED TO PRIME^                NIRCam Dark
200:3:1        NONE        PRIME UNTARGETED               2026-12-28T03:30:00Z  00/02:00:00  MIRI Dark
300:2:1        MOVING      PRIME TARGETED MOVING          2026-12-28T06:00:00Z  01/00:30:00  NIRSpec IFU Spectroscopy                            GANYMEDE                         Solar System                    Satellite
"""
T0 = 1798419600      # 2026-12-28T01:00:00Z


def week():
    return w.parse_week(WEEK)


def test_schedule_lines():
    v = week()
    assert [x.id for x in v] == ["100:1:1", "100:1:2", "200:3:1", "300:2:1"]
    assert v[0].start == T0 and v[0].length == 3600 and v[3].length == 86400 + 1800
    assert v[0].beside == ["MIRI Imaging"] and v[1].beside == ["NIRCam Dark"]
    assert v[0].targeted and not v[2].targeted and v[3].moving
    assert v[0].target == "M-33-Mortar1" and v[0].category == "Galaxy"


@pytest.mark.parametrize("text", ["", "<html>Page not found</html>", "a b c\n-----  ----\n", WEEK.replace("-------------  ", "")])
def test_schedule_that_is_not_one(text):
    assert w.parse_week(text) == []


def test_cut_line_is_left_out():
    bad = WEEK.replace("2026-12-28T02:05:00Z", "2026-12-28Txx:05:00Z")
    assert "100:1:2" not in [x.id for x in w.parse_week(bad)]


def test_schedule_page_takes_the_later_report():
    page = ('<a href="/x/20261221_report_20261218.txt">a</a> <a href="/x/20261228_report_20261223.txt">b</a>'
            '<a href="/x/20261228_report_20261229.txt">c</a> <a href="/x/other.txt">d</a>')
    assert w.find_weeks(page) == [("20261221", w.SITE + "/x/20261221_report_20261218.txt"),
                                  ("20261228", w.SITE + "/x/20261228_report_20261229.txt")]
    assert w.find_weeks("<html></html>") == []


def test_later_week_replaces_the_end_of_the_earlier():
    a, b = week(), [w.Visit("400:1:1", T0 + 7200, 60, "PRIME TARGETED FIXED", "MIRI Imaging", "X")]
    assert [x.id for x in w.merge_weeks([a, b])] == ["100:1:1", "100:1:2", "400:1:1"]


STATUS = """<visitStatusReport><visit observation="1" visit="1"><status>Executed</status>
<startTime>Dec 28, 2026 01:20:00</startTime><endTime>Dec 28, 2026 02:30:00</endTime></visit>
<visit observation="1" visit="2"><status>%s</status><startTime>Dec 28, 2026 09:00:00</startTime>
<endTime>Dec 28, 2026 10:00:00</endTime></visit></visitStatusReport>"""


def test_reports_give_real_times_only_for_finished_visits():
    s = w.parse_status(STATUS % "Scheduled", 100)
    assert s["100:1:1"] == ("Executed", T0 + 1200, T0 + 5400) and s["100:1:2"] == ("Scheduled", 0, 0)
    assert w.parse_status("<html>down</html>", 100) == {}


def test_times_shift_with_the_last_finished_visit():
    v = week()
    late = w.estimate(v, w.parse_status(STATUS % "Scheduled", 100))
    assert late == 1800
    assert v[0].state == "D" and v[0].end == T0 + 5400
    assert v[1].begin == v[0].end and v[1].end == v[1].start + 3600 + 1800
    assert v[1].on == v[1].end - 3600


def test_nothing_reported_yet_keeps_the_plan():
    v = week()
    assert w.estimate(v, {}) is None and v[1].on == v[1].start and v[0].state == "P"


def test_skipped_visit_is_left_out_and_a_timed_one_waits():
    v = week()
    s = w.parse_status((STATUS % "Skipped").replace("02:30:00", "01:30:00"), 100)   # half an hour early
    w.estimate(v, s, timed=lambda x: x.id == "300:2:1")
    assert v[1].state == "S" and v[2].end == v[2].start + 7200 - 1800
    assert v[3].end == v[3].start + v[3].length                                     # back on the plan
    assert [len(x.visits) for x in w.stays_of(v)] == [1, 1, 1]


APT = """<?xml version="1.0"?><JwstProposal xmlns="http://www.stsci.edu/JWST/APT" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
<ProposalInformation><Title>A  study
 of M33</Title></ProposalInformation><Targets>
<Target xsi:type="FixedTargetType"><Number>1</Number><TargetName>M-33-Mortar1</TargetName><TargetArchiveName>M 33</TargetArchiveName>
<EquatorialCoordinates Value="01 33 58.2287 +30 41 30.32"/></Target>
<Target xsi:type="FixedTargetType"><Number>2</Number><TargetName>FAST</TargetName><RAProperMotion>1000</RAProperMotion>
<RAProperMotionUnits>mas/yr</RAProperMotionUnits><DecProperMotion>-2</DecProperMotion><DecProperMotionUnits>arcsec/yr</DecProperMotionUnits>
<Epoch>2016</Epoch><EquatorialCoordinates Value="10 00 00 -60 00 00"/></Target>
<Target xsi:type="SolarSystemTargetType"><Number>3</Number><TargetName>GANYMEDE</TargetName>
<Level1 xsi:type="SolarSystemStandardTargetLevel1" Name="JUPITER"/><Level2 xsi:type="SolarSystemStandardTargetLevel2" Name="GANYMEDE"/></Target>
<Target xsi:type="GenericTargetType"><Number>4</Number><TargetName>ANY</TargetName></Target></Targets>
<Observation><Number>1</Number><TargetID>1 M-33-Mortar1</TargetID><Template><NircamImaging><Module>ALL</Module><Subarray>FULL</Subarray>
<ShortFilter>F200W</ShortFilter></NircamImaging></Template><SpecialRequirements><PeriodZeroPhase/></SpecialRequirements>
<ToolData><ToolValue Name="Visit Planner:00000:1:1">&lt;x Type="roll-total" StSchedulingPCF="1798000000000 1.0 80.0:84.0 1799000000000 1.0 10:20:50:90"/&gt;</ToolValue></ToolData></Observation>
<Observation><Number>2</Number><TargetID>3 GANYMEDE</TargetID><Template><NirspecIFUSpectroscopy/></Template></Observation></JwstProposal>"""


def apt_file(text=APT):
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w") as z:
        z.writestr("100.xml", text)
    return b.getvalue()


def test_programme_file():
    f = json.loads(w.parse_apt(apt_file(), now=T0))
    assert f["title"] == "A study of M33"
    t = f["targets"]
    assert t["1"]["kind"] == "fixed" and abs(t["1"]["ra"] - 23.49262) < 1e-4 and abs(t["1"]["de"] - 30.69176) < 1e-4
    assert t["2"]["de"] == -60 and abs(t["2"]["pm"][0] - 1) < 1e-9 and t["2"]["pm"][1] == -2
    assert t["3"]["kind"] == "moving" and t["4"]["kind"] == "other"
    o = f["obs"]["1"]
    assert o["target"] == "1" and o["timed"] and o["filters"] == ["F200W"]
    assert o["rolls"]["1"] == [[1798000000.0, 82.0, 2.0], [1799000000.0, 70.0, 60.0]]


def test_programme_file_that_is_broken():
    with pytest.raises(zipfile.BadZipFile):
        w.parse_apt(b"<html>busy</html>")


class FakeFiles:
    """Answers from memory; anything else is a site that is down."""

    def __init__(self, **have):
        self.have = have

    async def get(self, key, url, max_age, make=None, data=None, pause=0, **params):
        for k, v in self.have.items():
            if key.startswith(k):
                return make(v) if make else v
        raise httpx.ConnectError("down")


HORIZONS = b"x\n$$SOE\n 2026-Dec-28 06:00, , ,  10.0, 5.0, 1.70,\n 2026-Dec-28 06:10, , , 10.1, 5.1, 1.72,\n$$EOE\n"


def find(files, v):
    return asyncio.run(w.place(files, v))


def test_place_by_programme_file_and_horizons():
    files = FakeFiles(apt2_=apt_file(), hz_=HORIZONS)
    v = week()
    p = find(files, v[0])
    assert p.route == "APT" and p.known and abs(p.ra - 23.49262) < 1e-4
    v[3].id = "100:2:1"
    p = find(files, v[3])
    assert p.route == "HORIZONS" and p.ra == 10.1 and abs(p.size - 1.71) < 1e-9 and p.host[0] == "JUPITER"


def test_no_position_is_ever_made_up():
    v = week()
    assert not find(FakeFiles(), v[0]).known                                  # the site is down
    assert not find(FakeFiles(apt2_=apt_file()), v[2]).known                  # a dark has no target
    v[0].target = "RENAMED"
    assert not find(FakeFiles(apt2_=apt_file()), v[0]).known                  # the file has changed since
    v[3].id = "100:2:1"
    assert not find(FakeFiles(apt2_=apt_file()), v[3]).known                  # Horizons is down
    beside = APT.replace('<Level2 xsi:type="SolarSystemStandardTargetLevel2" Name="GANYMEDE"/>',
                         '<Level2 xsi:type="SolarSystemTargetPositionAngleTypeLevel2" Ang="265" Rad="101"/>')
    assert not find(FakeFiles(apt2_=apt_file(beside), hz_=HORIZONS), v[3]).known   # points beside Jupiter


def test_proper_motion_is_applied():
    v = w.Visit("100:1:1", (2026 - 1970) * 365.25 * w.DAY, 60, "PRIME TARGETED FIXED", "MIRI Imaging", "FAST")
    p = find(FakeFiles(apt2_=apt_file()), v)
    east, north = w.arcsec(p.ra, p.de, 150, -60)
    assert abs(east - 10) < 0.05 and abs(north + 20) < 0.05 and abs(p.speed - math.hypot(1, 2)) < 1e-9


def test_field_size_and_angle():
    a = w.apertures()["apertures"]
    for roll in (0, 77):
        xy = [q for poly in w.turn(a["NRC_ALL"], roll) for q in poly]
        assert 300 < max(math.hypot(*q) for q in xy) * 2 < 345             # NIRCam spans 5.1 x 2.2 arcminutes
    up = w.turn({"ref": [0, 0], "axes": [1, 0], "polys": [[[0, 10]]]}, 90)[0][0]
    assert abs(up[0] - 10) < 1e-9 and abs(up[1]) < 1e-9                     # roll 90: the V3 axis points east


def test_every_aperture_name_exists():
    have = w.apertures()["apertures"]
    for mode, o in [("NIRCam Imaging", {"set": {"Module": m, "Subarray": s}}) for m in ("A", "B", "ALL")
                    for s in ("FULL", "SUB160", "SUB320", "SUB640", "SUB64P", "SUB160P", "SUB400P", "FULLP")] + [
            ("NIRCam Coronagraphic Imaging", {"set": {"CoronMask": m}}) for m in
            ("MASK210R", "MASK335R", "MASK430R", "MASKSWB", "MASKLWB")] + [
            ("MIRI Low Resolution Spectroscopy", {"set": {"Subarray": s}}) for s in
            ("FULL", "SLITLESSPRISM", "SLITLESSPRISM_IP", "SLITLESSPRISM_IPS")] + [
            (m, {}) for m in ("WFSC NIRCam Fine Phasing", "MIRI Imaging", "MIRI Medium Resolution Spectroscopy",
                              "NIRSpec IFU Spectroscopy", "NIRSpec MultiObject Spectroscopy", "NIRSpec Fixed Slit Spectroscopy",
                              "NIRSpec Bright Object Time Series", "NIRISS WFSS", "NIRISS AMI")]:
        assert w.aperture_of(mode, o) in have, (mode, o)
    assert w.aperture_of("NIRCam Imaging", {"set": {"Subarray": "SUB41S1_2-SPECTRA"}}) is None
    assert w.aperture_of("MIRI Dark") is None


def test_mosaic_without_a_published_pointing_has_no_field():
    f = json.loads(w.parse_apt(apt_file(), now=T0))
    f["obs"]["1"]["tiles"] = 4
    v = week()[0]
    p = w.Place("APT", 23.49, 30.69)
    main, side, _, why = asyncio.run(w.field_of(FakeFiles(), f, v, p))
    assert main == [] and side == [] and why == "exact pointing not published"
    # with one: planned 60 arcseconds north at roll 0, flown at roll 82, so turned towards the east
    ra, de = w.away(p.ra, p.de, 0, 60)
    r = 1 / 60
    box = f"POLYGON {ra + r} {de} {ra} {de} {ra} {de + 1e-9} {ra + r} {de}"
    body = json.dumps({"status": "COMPLETE", "data": [{"obs_id": "jw00100001001_x", "instrument_name": "NIRCAM/IMAGE",
                                                      "calib_level": -1, "s_region": box}]}).encode()
    main, side, _, why = asyncio.run(w.field_of(FakeFiles(mast_=body), f, v, p))
    xs, ys = zip(*[q for poly in main for q in poly])
    assert not why and (max(xs) + min(xs)) / 2 > 30 and side                # MIRI works in parallel


def test_sky_geometry():
    assert w.sky_map(266.405, -28.936) == (2400, 1200)                      # the galactic centre is the map's centre
    ra, de = w.away(200, -40, 300, -500)
    east, north = w.arcsec(ra, de, 200, -40)
    assert abs(east - 300) < 1e-6 and abs(north + 500) < 1e-6
    ra, de = w.sun_at(1797984000)                                           # 2026-12-23, just after the solstice
    assert abs(de + 23.43) < 0.05 and abs(ra - 271) < 1.5


def test_names():
    assert w.name_of("M-33-Mortar1", "M 33") == "Triangulum Galaxy"
    assert w.name_of("NGC4579", "") == "NGC 4579" and w.name_of("x", "* gam Lep") == "gam Lep"
    assert w.name_of("GANYMEDE", "GANYMEDE") == "Ganymede" and len(w.name_of("A" * 90)) <= 34
    assert w.instrument_of("MIRI Medium Resolution Spectroscopy") == "MIRI spectrum"


def test_picture_checks():
    white = Image.new("RGB", (960, 960), "white")
    assert w.unfit(white, "DSS2") == "gap" and w.unfit(Image.new("RGB", (960, 960)), "DSS2") == "gap"
    rng = np.random.default_rng(1)
    sky = Image.fromarray(rng.integers(0, 30, (960, 960, 3), dtype=np.uint8))
    assert w.unfit(sky, "Legacy Surveys") == ""
    a = np.asarray(sky).copy()
    a[476:484] = 255
    assert w.unfit(Image.fromarray(a), "Legacy Surveys") == "bars"
    g = w.grade(sky)
    assert g.shape == (480, 480, 3) and 0 <= g.min() and g.max() <= 1


def test_messages_fit():
    pic = ("abcd", bytes(480 * 480 * 2), "Survey photo: visible|Digitized Sky Survey / STScI / NASA / CDS")
    m = w.picture_messages("012345", 2, pic)
    assert all(len(x) < 32000 for x in m) and m[1].split("\t")[4] == "18000"
    assert w.parse_view("w0123ab,45cdef h0123ab0,0123ab3") == (["0123ab", "45cdef"], {("0123ab", 0), ("0123ab", 3)})
    assert w.parse_view("") == ([], set()) and w.parse_view("w h") == ([], set())


def test_feed_survives_every_site_down():
    feed = w.Feed(FakeFiles(), now=lambda: T0)
    asyncio.run(feed.schedule())
    assert feed.lines(set())["info"].startswith("info\tNONE") and feed.lines(set())["n"] == "n\t0"


def test_feed_lines():
    page = b'<a href="/x/20261228_report_20261223.txt">b</a>'
    files = FakeFiles(page=page, week_=WEEK.encode(), apt2_=apt_file(), hz_=HORIZONS)
    feed = w.Feed(files, now=lambda: T0 + 600)

    async def run():
        await feed.schedule()
        while await feed.describe_one():
            pass
    asyncio.run(run())
    lines = feed.lines(set())
    assert lines["info"].split("\t")[1] == "PLAN" and lines["n"] == "n\t3"
    t = lines["t0"].split("\t")
    assert t[9] == "Triangulum Galaxy" and t[6] == "P" and int(t[7]) > 0 and t[12] == "Triangulum"
    assert lines["t1"].split("\t")[6:10] == ["C", "-1", "-1", "MIRI Dark"] and "d1" not in lines
    assert lines["g0"].split("\t")[5].count("mNIRCam:") == 8
    assert all("\n" not in x and len(x) < 6000 for x in lines.values())


# ---- the firmware, run on this PC ------------------------------------------------------------------------------------------
@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
    import fw_sim
    work = tmp_path_factory.mktemp("webbnow")
    exe = fw_sim.compile_sim(work, FIRMWARE, "webbnow.h", "webbnow", frame_ms=33, report=True)

    def run(messages, *steps):
        names = []
        for i, m in enumerate(messages):
            (work / f"m{i}.txt").write_text(m, encoding="utf-8", newline="\n")
            names.append(f"msg {work / f'm{i}.txt'}")
        out = fw_sim.run_script(exe, work, [*names, *steps, f"snap {work / 'p.raw'}", "report"])
        return out.strip().removeprefix("report: "), np.fromfile(work / "p.raw", dtype=np.uint16).reshape(480, 480)
    return run


def lines_for(now=T0, n=4):
    out = [f"clock\t{now}", "info\tOK\t12\t%d" % (now - 9000), "sun\t0.9\t0.2\t-0.1", f"n\t{n}"]
    for i in range(n):
        a = now - 3600 + i * 7200
        out.append(f"t\t{i}\tk{i}\t{a}\t{a + 600}\t{a + 7200}\tP\t{900 + i * 700}\t{700 + i * 200}\tTarget {i}\tMIRI image\tstar\tCetus")
        out.append(f"d\t{i}\t10{i}\tA title\tMIRI Imaging\tF770W\t01h\t1 arcmin\t-\tAPT\t5")
        out.append(f"g\t{i}\t00000{i}\t45.0\t4.0\tmMIRI:940,940,980,940,980,980,940,980\tmMIRI:600,600,1300,600,1300,1300,600,1300")
    return "\n".join(out)


def picture(key, slot, value):
    return w.picture_messages(key, slot, ("aa", np.full(480 * 480, value, "<u2").tobytes(), "Survey photo: visible|Digitized Sky Survey / STScI / NASA / CDS"))


def test_screen_without_data_and_with_rubbish(sim):
    told, a = sim([], "run 3000")
    assert told == "w h" and a.any()
    sim(["", "\n\n", "t\t99\tx", "t\t-1", "g\t0", "p\t0", "p\tx\t9\ta\t0\t460800\tl\nAAAA", "n\t900", "clock\tx", "t\t0\ta\tb\tc"],
        "run 20000", "tap 200 200", "hold 200 200", "swipe 400 200 100 200", "run 3000")


def test_screen_asks_for_now_and_next_and_keeps_pictures(sim):
    told, _ = sim([lines_for()], "run 2000")
    assert told == "w000000,000001,000002 h"
    told, _ = sim([lines_for(), *picture("000000", 0, 0x001F)], "run 2000")
    assert told.endswith("h0000000")
    missing = picture("000000", 0, 0x001F)
    told, _ = sim([lines_for(), missing[0], *missing[2:]], "run 2000")      # a lost piece: not a finished picture
    assert told.endswith("h")


def test_tour_reaches_the_pictures(sim):
    msgs = [lines_for(), *picture("000000", 0, 0x001F), *picture("000000", 2, 0x07E0)]
    _, a = sim(msgs, "run 8000")
    assert a[200, 20] == 0x001F
    _, a = sim(msgs, "run 24000")
    assert a[200, 20] == 0x07E0


def test_swipes_card_and_menu(sim):
    told, _ = sim([lines_for()], "run 1000", "swipe 400 200 100 200", "run 1500")
    assert told.startswith("w000001,000000")
    told, _ = sim([lines_for()], "run 1000", "swipe 400 200 100 200", "run 1500", "swipe 200 100 200 400", "run 1500")
    assert told.startswith("w000000")
    told, _ = sim([lines_for()], "run 1000", "swipe 400 200 100 200", "run 95000")   # left alone: back to now
    assert told.startswith("w000000")
    _, card = sim([lines_for()], "run 2000", "tap 240 240", "run 1500")
    _, menu = sim([lines_for()], "run 2000", "hold 240 240", "run 1500")
    _, still = sim([lines_for()], "run 2000", "tap 240 240", "run 1500", "tap 240 240", "run 1500")
    assert (card != menu).any() and (still[130:340] != card[130:340]).any()
    # only wide pictures, infrared: the visible one is never shown
    msgs = [lines_for(), *picture("000000", 0, 0x001F), *picture("000000", 1, 0xF800)]
    _, a = sim(msgs, "run 2000", "hold 240 240", "run 1000", "tap 290 90", "tap 400 200", "run 500", "tap 30 380", "run 16000")
    assert a[200, 20] == 0xF800


def test_screen_goes_on_through_the_list_alone(sim):
    told, _ = sim([lines_for()], "run 2000")
    assert told.startswith("w000000")
    told, _ = sim([lines_for(T0 + 4000)], "run 2000")
    assert told.startswith("w000000")
    told, _ = sim([lines_for(), f"clock\t{T0 + 4000}"], "run 20000")         # an hour later the next target is on
    assert told.startswith("w000001")
    told, _ = sim([lines_for(), f"clock\t{T0 + 400000}"], "run 20000", "tap 200 200", "run 2000")   # the list has run out
    assert told == "w h"
