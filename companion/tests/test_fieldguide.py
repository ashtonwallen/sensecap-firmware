"""Field Guide: places, kinds, parsing, choosing, the card, place changes, and (with clang++) the firmware's hiding of
other places' photos. No network."""
import asyncio
import datetime as dt
import re
import shutil
import sys
import tempfile
from pathlib import Path

import numpy as np
import pytest
from PIL import Image

fg = pytest.importorskip("sensecap.fieldguide")
from sensecap import FIRMWARE, picrelay  # noqa: E402

HEADER = (FIRMWARE / "fieldguide.h").read_text(encoding="utf-8")
NOW = dt.datetime(2026, 12, 12, 15, 0, tzinfo=dt.timezone.utc).timestamp()


def _c_strings(name: str) -> list[str]:
    body = re.search(rf"{name}\[NPLACE\] = \{{(.*?)\}};", HEADER, re.S).group(1)
    return re.findall(r'"([^"]*)"', body)


def test_places_match_the_firmware():
    assert _c_strings("PLACE_NAME") == [p.name for p in fg.PLACES]
    assert _c_strings("PLACE_REGION") == [p.region for p in fg.PLACES]
    assert int(re.search(r"NPLACE = (\d+)", HEADER).group(1)) == len(fg.PLACES) == 22
    for p in fg.PLACES:   # a place page cell has room for 17 characters a line
        assert len(p.name) <= 17 and len(p.region) <= 17
    assert len({p.key for p in fg.PLACES}) == len(fg.PLACES)
    assert fg.PLACES[-1].params == ()          # WHOLE WORLD: no filter


def test_slots_and_groups():
    src = fg.FieldGuide()
    assert len(src.slots) == len(set(src.slots)) == sum(k[3] for k in fg.KINDS) == 68
    assert len(src.slots) <= int(re.search(r"#define PIC_MAXSLOT (\d+)", HEADER).group(1))
    assert [g[0] for g in src.groups] == ["ALL", "BIRDS", "PLANTS", "FUNGI", "INSECTS", "MAMMALS", "HERPS",
                                          "SEA LIFE"]
    assert all(src.groups[i][2] + src.groups[i][3] == src.groups[i + 1][2] for i in range(len(src.groups) - 1))


def test_query():
    q = fg.query(fg.PLACES[2], "3", 7, NOW)
    assert q["place_id"] == "49610,174940" and q["taxon_id"] == "3"
    assert q["quality_grade"] == "research" and q["captive"] == "false" and q["d1"] == "2026-12-05"
    assert q["photo_license"] == "cc0,cc-by,cc-by-sa,cc-by-nc,cc-by-nc-sa" and q["order_by"] == "votes"
    box = fg.query(fg.PLACES[0], "", 30, NOW)
    assert "taxon_id" not in box and {"swlat", "swlng", "nelat", "nelng"} <= set(box) and box["d1"] == "2026-11-12"
    world = fg.query(fg.PLACES[-1], "", 7, NOW)
    assert not {"place_id", "swlat"} & set(world)


def _raw(i=1, taxon=3, sci="Leuconotopicus villosus", common="Hairy Woodpecker", user="Steve Plumb", login="sp",
         lic="cc-by-nc", day="2026-12-10", time="2026-12-10T11:44:03-05:00", place="Bar Harbor, ME 04609, USA",
         faves=0, iconic="Aves"):
    return {"id": i, "observed_on": day, "time_observed_at": time, "place_guess": place, "location": "44.4,-68.2",
            "faves_count": faves,
            "taxon": {"id": taxon, "name": sci, "preferred_common_name": common, "iconic_taxon_name": iconic},
            "user": {"login": login, "name": user},
            "photos": [{"id": 1000 + i, "url": f"https://x/photos/{1000 + i}/square.jpg", "license_code": lic}]}


def test_parse_obs():
    o = fg.parse_obs(_raw(), NOW)
    assert (o.common, o.scientific, o.user, o.licence) == ("Hairy Woodpecker", "Leuconotopicus villosus",
                                                            "Steve Plumb", "CC BY-NC")
    assert o.where == "Bar Harbor, ME, USA" and o.clock == "11:44 AM" and o.day == dt.date(2026, 12, 10)
    assert o.photo_url.endswith("/1001/large.jpg")
    assert dt.datetime.fromtimestamp(o.taken, dt.timezone.utc).date() == o.day   # the strip's UTC date
    assert fg.parse_obs(_raw(lic=None), NOW) is None                  # all rights reserved
    assert fg.parse_obs(_raw(lic="cc-by-nd"), NOW) is None
    assert fg.parse_obs(_raw(day="2026-12-20"), NOW) is None          # the future
    odd = fg.parse_obs(_raw(user="Иван Петров", login="ivan_p", place="Тверь, Россия", common="Свиристель"), NOW)
    assert odd.user == "ivan_p" and odd.where == "44.4 N, 68.2 W" and odd.common == odd.scientific
    assert fg.parse_obs(_raw(time=None), NOW).clock == ""
    assert fg.parse_obs(_raw(time="2026-12-10T19:05:00+09:00"), NOW).clock == "7:05 PM"


def test_short_where():
    assert fg.short_where("FC85+5C, Provincia de Puntarenas, Puerto Jimenez, Costa Rica") == \
        "Provincia de Puntarenas, Costa Rica"
    assert fg.short_where("Las Baulas de Guanacaste, CR-GU-SC, CR-GU, CR") == "Las Baulas de Guanacaste, CR"
    assert fg.short_where("Bar Harbor, ME 04609, USA") == "Bar Harbor, ME, USA"
    assert len(fg.short_where("A very long name of a national park somewhere, X")) <= 37
    assert fg.position("-0.7,-90.3") == "0.7 S, 90.3 W" and fg.position(None) == ""


def _obs(i, species, user="u", faves=0, day="2026-12-10", iconic="Aves"):
    o = fg.parse_obs(_raw(i=i, sci=species, common=species, user=user, login=user, faves=faves, day=day,
                          iconic=iconic), NOW)
    o.window = fg.window_of(o.day, NOW)
    return o


def test_window_of():
    assert [fg.window_of(dt.date(2026, 12, d), NOW) for d in (12, 5)] == [0, 0]
    assert fg.window_of(dt.date(2026, 12, 4), NOW) == 1 and fg.window_of(dt.date(2026, 6, 1), NOW) == 2


def test_choose():
    obs = [_obs(1, "Anartia fatima", "a"), _obs(2, "Anartia fatima fatima", "b", faves=3),
           _obs(3, "Dione juno", "a"), _obs(4, "Ascia monuste", "a"), _obs(5, "Old one", "c", faves=9,
                                                                            day="2026-11-20")]
    got = fg.choose(obs, 5)
    assert got[0].id == 2                          # most faved inside this week
    assert [o.id for o in got] == [2, 3, 4, 5]     # one per species: the subspecies counts as Anartia fatima
    assert sum(o.user == "a" for o in got) <= fg.PER_USER
    assert got[-1].id == 5                         # the past month only after this week
    avoided = fg.choose(obs, 2, avoid={"anartia fatima"})
    assert "anartia fatima" not in {o.species for o in avoided}
    assert len(fg.choose(obs, 3, avoid={"anartia fatima", "dione juno", "ascia monuste", "old one"})) == 3
    mixed = fg.choose([_obs(10 + k, f"Bird {k}", f"u{k}", faves=5) for k in range(4)] +
                      [_obs(20, "Fern one", "v", iconic="Plantae")], 2, mix=True)
    assert {o.iconic for o in mixed} == {"Aves", "Plantae"}


def test_keep_places():
    assert fg.keep_places([5, 6, 7], [7, 8, 5]) == [5, 8, 7]
    assert fg.keep_places([], [1, 2]) == [1, 2]


def test_card():
    o = _obs(7, "Leuconotopicus villosus", "Steve Plumb")
    o.common = "Hairy Woodpecker"
    shot = fg.make_shot(Image.new("RGB", (10, 10)), o, 2)
    lines = picrelay.card_lines(shot)
    assert lines[0] == ("T", "HAIRY WOODPECKER") and ("S", "LEUCONOTOPICUS VILLOSUS") in lines
    assert ("S", "BAR HARBOR, ME, USA") in lines and ("S", "OBSERVED DEC 10 2026, 11:44 AM") in lines
    assert ("S", "ACADIA, THIS WEEK") in lines
    credit = " ".join(t for k, t in lines if k == "C")
    assert credit.startswith("(C) STEVE PLUMB, CC BY-NC") and "INATURALIST" in credit
    assert len(lines) <= picrelay.MAX_LINES and all(len(t) <= 37 for k, t in lines if k != "T")
    assert shot.place == "P02" and shot.style == "D" and not shot.age_line
    o.window = 1
    assert ("S", "ACADIA, PAST MONTH") in picrelay.card_lines(fg.make_shot(Image.new("RGB", (4, 4)), o, 2))
    o.licence = "CC0"
    assert fg.make_shot(Image.new("RGB", (4, 4)), o, 2).credit.startswith("STEVE PLUMB, CC0")


def test_place_change():
    src = fg.FieldGuide(place=3)
    assert src.title == "MOOSEHEAD LAKE" and src.interval(0, True) == 1   # not fetched for this place yet
    src.tried[0] = src.has[0] = 3
    src.tried[1] = src.has[1] = 3
    assert src.interval(0, True) == 1800 and src.order(0) == [0, 1]
    assert src.on_report(["0:1234abcd", "p3"]) is None
    assert src.on_report(["p7"]) == list(range(len(src.slots)))
    assert src.place == 7 and src.title == "GREAT SMOKIES" and src.interval(0, True) == 1
    assert src.order(0) == [0]                     # nothing of the old place is offered to the screen
    assert src.on_report(["p99"]) is None and src.place == 7


def test_lookup_widens_when_a_week_is_thin(monkeypatch, tmp_path):
    monkeypatch.setattr(fg, "IMG", tmp_path)
    src = fg.FieldGuide(place=3, clock=lambda: NOW)
    asked = []

    async def fake_api(f, params):
        asked.append((params.get("taxon_id", ""), params["d1"]))
        if params.get("taxon_id") == "3" and params["d1"] == "2026-12-05":
            return {"results": [_raw(i=1, sci="Bird one", user="a", login="a")]}
        if params.get("taxon_id") == "3":
            return {"results": [_raw(i=k, sci=f"Bird {k}", user=f"u{k}", login=f"u{k}", day="2026-11-25")
                                for k in range(2, 20)]}
        return {"results": []}

    monkeypatch.setattr(src, "_api", fake_api)
    asyncio.run(src._lookup(None))
    birds = [d for t, d in asked if t == "3"]
    assert birds == ["2026-12-05", "2026-11-12"]              # a week, then the month (enough there)
    assert len([d for t, d in asked if t == "47126"]) == 3     # nothing anywhere: week, month, year
    ids = src.ids["birds"]
    assert len(ids) == 10 and ids[0] == 1                      # this week's first
    assert src._find(ids[1]).window == 1
    assert src.ids["plants"] == []


@pytest.mark.skipif(not shutil.which("clang++"), reason="needs clang++ for the firmware simulation")
def test_firmware_hides_other_places():
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
    import fw_sim

    def pic_msgs(slot, colour):
        q = np.full((4, 4), colour, dtype=np.uint16)
        data = q.astype("<u2").tobytes()
        p = picrelay.Picture(colour, 0, 0, 4, 4, data, q)
        relay = picrelay.Relay.__new__(picrelay.Relay)
        relay.pics = {slot: p}
        return relay.picture_messages(slot)

    head = ["n\t68\tX"] + [f"g\t{gi}\t{first}\t{n}\t{c:06x}\t{name}" for gi, (name, c, first, n)
                           in enumerate(fg.FieldGuide.groups)]

    def meta(slot, place, name):
        return [f"m\t{slot}\t{name}\t{fg.tag(place)}\t1765540800\t0\tD", f"cb\t{slot}", f"c\t{slot}\tT\t{name}"]

    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        exe = fw_sim.compile_sim(work, FIRMWARE, "fieldguide.h", "fieldguide", report=True)
        msgs = ["\n".join(head + meta(0, 0, "GOLDENEYE") + meta(12, 0, "LOON"))] + pic_msgs(0, 0x1111)
        msgs += ["\n".join(meta(0, 1, "MOOSE"))] + pic_msgs(0, 0x2222)
        files = []
        for k, m in enumerate(msgs):
            p = work / f"m{k}.txt"
            p.write_bytes(m.encode("ascii"))
            files.append(f"msg {p}")
        script = files[:2] + ["run 300", "report", "hold 240 200", "run 200", "tap 360 90", "run 300", "report",
                              f"snap {work / 'a.raw'}"] + files[2:] + ["run 300", "report", f"snap {work / 'b.raw'}",
                                                                       "hold 240 200", "run 200", "tap 120 90",
                                                                       "run 300", "report", f"snap {work / 'c.raw'}"]
        out = [ln.split("report: ")[1] for ln in fw_sim.run_script(exe, work, script).splitlines()
               if ln.startswith("report: ")]
        px = {k: np.fromfile(work / f"{k}.raw", dtype=np.uint16).reshape(480, 480)[0, 0] for k in "abc"}
    assert out[0] == "0 c4 0:00001111 p0"
    assert out[1] == "0 c4 0:00001111 p1"              # MAINE chosen: the Portland photo is parked, still held
    assert px["a"] != 0x1111                            # ... and not drawn
    assert out[2].endswith("0:00002222 p1") and px["b"] == 0x2222
    assert out[3].endswith(" p0") and px["c"] != 0x2222  # back to Portland: Maine's photo is not shown there
