"""Trail Cam: streaming metadata, the index, time parsing and picture choosing (no network)."""
import datetime as dt
import json
import zipfile

import numpy as np
import pytest

tc = pytest.importorskip("sensecap.trailcam")


def _coco(tmp_path):
    d = {
        "info": {"datasets": ["x"]},
        "images": [
            {"id": "a1", "file_name": "s/a1.jpg", "datetime": "2022-12-21 04:00:33", "seq_id": "q1",
             "seq_num_frames": 3, "frame_num": 0, "location": "L1"},
            {"id": "a2", "file_name": "s/a2.jpg", "datetime": "2022-12-21 04:00:34", "seq_id": "q1",
             "seq_num_frames": 3, "frame_num": 1, "location": "L1"},
            {"id": "b1", "file_name": "s/b1.jpg", "datetime": "7/29/2016 21:40", "seq_id": "q2", "location": "L2"},
            {"id": "h1", "file_name": "s/h1.jpg", "datetime": "2022-12-22 10:00:00", "seq_id": "q3", "location": "L3"},
            {"id": "h2", "file_name": "s/h2.jpg", "datetime": "2022-12-22 10:00:01", "seq_id": "q3", "location": "L3"},
            {"id": "e1", "file_name": "s/e1.jpg", "datetime": "2022-12-22 11:00:00", "location": "L3"},
            {"id": "d1", "file_name": "s/d1.jpg", "datetime": "2022-12-22 12:00:00", "location": "L3"},
        ],
        "annotations": [
            {"image_id": "a1", "category_id": 2, "seq_id": "q1"}, {"image_id": "a2", "category_id": 2, "seq_id": "q1"},
            {"image_id": "b1", "category_id": 3},
            {"image_id": "h1", "category_id": 2}, {"image_id": "h2", "category_id": 1},   # a person in sequence q3
            {"image_id": "e1", "category_id": 0}, {"image_id": "d1", "category_id": 4},
        ],
        "categories": [{"id": 0, "name": "empty"}, {"id": 1, "name": "human"}, {"id": 2, "name": "moose"},
                       {"id": 3, "name": "red fox"}, {"id": 4, "name": "domestic dog"}],
    }
    p = tmp_path / "m.json.zip"
    with zipfile.ZipFile(p, "w") as z:
        z.writestr("m.json", json.dumps(d, indent=1))
    return p


TAX = {"moose": tc.Taxon("moose", "alces alces", "species"), "red fox": tc.Taxon("red fox", "vulpes vulpes", "species"),
       "human": tc.Taxon("human", "homo sapiens", "species"),
       "domestic dog": tc.Taxon("domestic dog", "canis familiaris", "species")}


def test_iter_array_streams_in_small_chunks(tmp_path):
    p = _coco(tmp_path)
    ids = [o["id"] for o in tc.iter_array(p, "images", chunk=37)]
    assert ids == ["a1", "a2", "b1", "h1", "h2", "e1", "d1"]
    assert [c["name"] for c in tc.iter_array(p, "categories", chunk=11)][-1] == "domestic dog"


def test_index_keeps_wild_animals_and_drops_people_sequences(tmp_path):
    ds = tc.Dataset("t", "T", "", "", True, "CDLA", "", "g", "PLACE", "OWNER")
    idx = tc.build_index(ds, _coco(tmp_path), TAX, None)
    files = sorted(r[1] for r in idx["rows"])
    # a2 is the middle frame of q1; b1 has a month/day/year time; h1 shares a sequence with a person; no empty
    # frames and no dogs.
    assert files == ["s/a2.jpg", "s/b1.jpg"]
    assert set(idx["taxa"]) == {"moose", "red fox"}


class _Text:
    def __init__(self, t):
        self.t = t

    def read(self, n):
        out, self.t = self.t[:n], self.t[n:]
        return out


def test_megadetector_picks_the_best_frame_and_drops_people(tmp_path):
    md_json = {"images": [
        {"file": "s\\a1.jpg", "detections": [{"category": "1", "conf": 0.9, "bbox": [0.3, 0.3, 0.3, 0.3]}]},
        {"file": "s/a2.jpg", "detections": [{"category": "1", "conf": 0.9, "bbox": [0.4, 0.4, 0.05, 0.05]}]},
        {"file": "s/b1.jpg", "detections": [{"category": "1", "conf": 0.3, "bbox": [0.1, 0.1, 0.5, 0.5]}]},
        {"file": "s/h1.jpg", "detections": [{"category": "1", "conf": 0.9, "bbox": [0.1, 0.1, 0.5, 0.5]},
                                             {"category": "2", "conf": 0.25, "bbox": [0, 0, 0.1, 0.2]}]},
        {"file": "s/d1.jpg", "detections": [{"category": "1", "conf": 0.9, "bbox": [0.0, 0.5, 0.1, 0.2]}]},
    ]}
    md = tc.read_md(_Text(json.dumps(md_json)))
    assert md["s/a1.jpg"][0] == 0.9 and md["s/h1.jpg"] is None
    assert "s/b1.jpg" not in md            # not sure enough
    assert "s/d1.jpg" not in md            # small and cut by the frame's side
    ds = tc.Dataset("t", "T", "", "", True, "CDLA", "", "g", "PLACE", "OWNER")
    idx = tc.build_index(ds, _coco(tmp_path), TAX, md)
    # a1, not the middle frame a2: its animal box is bigger. b1 has no usable box.
    assert [(r[1], r[7]) for r in idx["rows"]] == [("s/a1.jpg", [0.3, 0.3, 0.3, 0.3])]


def test_zoom_crop_only_for_small_animals():
    assert tc.zoom_crop(None, (2000, 1500)) is None
    assert tc.zoom_crop((0.2, 0.2, 0.4, 0.4), (2000, 1500)) is None
    l, t, r, b = tc.zoom_crop((0.9, 0.8, 0.08, 0.1), (2000, 1500))
    assert r <= 1 and b <= 1 and l >= 0 and t >= 0
    assert l < 0.9 and r > 0.98                         # the animal stays inside, pushed against the edge
    assert abs((r - l) * 2000 / ((b - t) * 1500) - 480 / 448) < 0.01


def test_times():
    assert tc.parse_time("2016-07-04T16:45:13") == dt.datetime(2016, 7, 4, 16, 45, 13)
    assert tc.parse_time("7/29/2016 11:40") == dt.datetime(2016, 7, 29, 11, 40)
    assert tc.parse_time("2012:01:01 01:01:01") is None and tc.parse_time("") is None
    assert tc.clock12(dt.datetime(2020, 1, 1, 3, 12)) == "03:12 AM"
    assert tc.clock12(dt.datetime(2020, 1, 1, 0, 5)) == "12:05 AM"
    assert tc.clock12(dt.datetime(2020, 1, 1, 21, 7)) == "09:07 PM"
    assert tc.minute_gap(23 * 60 + 30, 30) == 60
    assert tc.moon(dt.datetime(2024, 4, 8, 18, 20))[0] == "NEW MOON"    # the eclipse
    assert tc.moon(dt.datetime(2024, 4, 23, 23, 49))[1] >= 97


def _rec(i, label, minute, loc="L", seq=""):
    return tc.Rec("t", f"f{i}.jpg", dt.datetime(2020, 1, 1, minute // 60, minute % 60), label, loc, seq, "g")


def test_choose_matches_the_hour_and_spreads_species():
    taxa = {"deer": tc.Taxon("deer", "odocoileus", "genus"), "bird": tc.Taxon("bird", "aves", "class")}
    recs = [_rec(i, sp, 22 * 60 + i, loc=f"L{i % 3}") for i, sp in enumerate(["fox", "fox", "fox", "bear", "bird",
                                                                             "deer", "moose"] * 2)]
    recs += [_rec(100 + i, "owl", 12 * 60) for i in range(5)]          # midday: far from 22:00
    got = tc.choose(recs, taxa, 5, 22 * 60, "seed")
    assert len(got) == 5 and all(abs(r.minute - 22 * 60) <= 60 for r in got)
    assert len({r.label for r in got}) == 5
    assert "bird" not in [r.label for r in got[:4]]                    # vague names come after precise ones
    assert got == tc.choose(recs, taxa, 5, 22 * 60, "seed")            # the same set for the same seed
    # Not enough near the hour: the window widens rather than leave slots empty.
    assert len(tc.choose(recs, taxa, 12, 22 * 60, "seed")) == 12


def test_choose_never_two_from_one_sequence():
    recs = [_rec(i, "fox", 600 + i, seq="s1") for i in range(4)] + [_rec(9, "fox", 610, seq="s2")]
    got = tc.choose(recs, {}, 3, 600, "x")
    assert len(got) == 2 and {r.seq for r in got} == {"s1", "s2"}


def test_look_ok_skips_black_frames_and_daylight_with_a_night_clock():
    from PIL import Image
    black = Image.new("RGB", (100, 100), (3, 3, 3))
    assert tc.look_ok(black)[0] is False
    rng = np.random.default_rng(1)
    ir = Image.fromarray(np.repeat(rng.integers(40, 160, (100, 100, 1), dtype=np.uint8), 3, axis=2))
    assert tc.look_ok(ir, 23) == (True, False)
    day = np.zeros((100, 100, 3), np.uint8)
    day[:40] = (110, 160, 230)                                          # blue sky
    day[40:] = rng.integers(40, 140, (60, 100, 3), dtype=np.uint8)
    assert tc.look_ok(Image.fromarray(day), 14)[0] is True
    assert tc.look_ok(Image.fromarray(day), 22)[0] is False


# ---- RECENT (iNaturalist) -----------------------------------------------------------------------------------------
NOW = dt.datetime(2026, 12, 5, 12, 0, tzinfo=dt.timezone.utc).timestamp()


def _inat(i, when="2026-12-04T19:32:55-05:00", places=(1, 17), lic="cc-by-nc", user="someone", common="Red Fox",
          sci="Vulpes vulpes", on=None):
    return {"id": i, "observed_on": on or (when or "")[:10], "time_observed_at": when,
            "place_guess": "Somewhere, ME, USA", "place_ids": list(places),
            "taxon": {"name": sci, "preferred_common_name": common, "rank": "species"},
            "user": {"login": user, "name": None},
            "photos": [{"id": 1000 + i, "url": f"https://inaturalist-open-data.s3.amazonaws.com/photos/{1000 + i}/square.jpg",
                        "license_code": lic, "attribution": f"(c) {user}, some rights reserved (CC BY-NC)"}]}


def test_parse_obs():
    o = tc.parse_obs(_inat(1), NOW)
    assert o.common == "Red Fox" and o.scientific == "Vulpes vulpes" and o.user == "someone"
    assert o.photo_url.endswith("/photos/1001/large.jpg")
    assert o.licence == "CC BY-NC" and o.tier == 0 and o.has_time
    assert o.unix == int(dt.datetime(2026, 12, 5, 0, 32, 55, tzinfo=dt.timezone.utc).timestamp())
    assert tc.inat_when(o) == "DEC 4 2026, 07:32 PM"           # the observation's own local time
    assert tc.parse_obs(_inat(2, lic="cc-by-nd"), NOW) is None  # no photo under an allowed licence
    assert tc.parse_obs(_inat(3, lic=None), NOW) is None
    assert tc.parse_obs(dict(_inat(4), taxon=None), NOW) is None
    assert tc.parse_obs(_inat(5, when="2027-01-01T00:00:00+00:00"), NOW) is None   # the future
    d = tc.parse_obs(_inat(6, when=None, on="2026-12-03"), NOW)                    # date only
    assert not d.has_time and tc.inat_when(d) == "DEC 3 2026"
    assert tc.parse_obs(_inat(7, lic="cc0"), NOW).licence == "CC0"
    assert tc.parse_obs(dict(_inat(8), taxon={"name": "Odocoileus virginianus"}), NOW).common == "Odocoileus virginianus"


def test_tiers():
    assert tc.tier_of([1, 17]) == 0          # Maine
    assert tc.tier_of([1, 48]) == 1          # New York
    assert tc.tier_of([6712, 13336]) == 1    # Quebec
    assert tc.tier_of([1, 15]) == 2          # Wyoming
    assert tc.tier_of([6986]) == 3           # South Africa
    assert tc.tier_of(None) == 3


def test_choose_recent_fresh_first_then_near():
    obs = [tc.parse_obs(x, NOW) for x in (
        _inat(1, when="2026-12-04T10:00:00+02:00", places=(6986,), user="a"),      # yesterday, far away
        _inat(2, when="2026-11-30T10:00:00-05:00", places=(1, 17), user="b"),      # 5 days, Maine
        _inat(3, when="2026-12-05T06:00:00-06:00", places=(1, 15), user="c"),      # today, Wyoming
        _inat(4, when="2026-12-04T22:00:00-05:00", places=(1, 41), user="d"),      # yesterday, New Hampshire
        _inat(5, when="2026-11-10T10:00:00-05:00", places=(1, 17), user="e"),      # 25 days, Maine
        _inat(6, when="2026-10-01T10:00:00-05:00", places=(1, 17), user="f"),      # older than 30 days
    )]
    got = [o.id for o in tc.choose_recent(obs + obs[:1], 10, NOW)]
    assert got == [4, 3, 1, 2, 5]            # 2 days: NH, Wyoming, far; then 7 days; then 30
    assert [o.id for o in tc.choose_recent(obs, 2, NOW)] == [4, 3]
    assert 4 not in [o.id for o in tc.choose_recent(obs, 10, NOW, bad={4})]


def test_choose_recent_two_per_observer():
    obs = [tc.parse_obs(_inat(i, when=f"2026-12-05T0{i}:00:00+00:00", user="same"), NOW) for i in range(1, 6)]
    obs.append(tc.parse_obs(_inat(9, when="2026-12-04T01:00:00+00:00", user="other"), NOW))
    assert [o.id for o in tc.choose_recent(obs, 8, NOW)] == [5, 4, 9]


def test_keep_places():
    assert tc.keep_places([], [1, 2, 3]) == [1, 2, 3]
    assert tc.keep_places([1, 2, 3], [4, 3, 1]) == [1, 4, 3]     # 1 and 3 stay put, 4 takes 2's place
    assert tc.keep_places([1, 2, 3], [3, 1]) == [1, 3]
    assert tc.keep_places([5, 6], [7, 8, 9]) == [7, 8, 9]


def test_recent_is_the_first_group():
    assert tc.GROUPS[0].key == "recent" and tc.GROUPS[0].n == tc.RECENT_N
    assert len(tc.SLOTS) <= 96                # PIC_MAXSLOT in firmware/trailcam.h
    assert len(tc.GROUPS) + 1 <= 14           # the groups and SHUFFLE fit picture.h's first picker page
    q = tc.inat_queries(NOW)
    assert all(x["d1"] == "2026-11-05" and "cc-by-nd" not in x["photo_license"] for x in q)
    assert any(x.get("field:Camera trapping?") == "yes" for x in q)
