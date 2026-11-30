"""Mars Postcards: feed parsing, Mars time and picture choosing (no network)."""
import numpy as np
import pytest

mp = pytest.importorskip("sensecap.marspostcards")


def m2020_item(iid, sol=2024, taken="2026-10-30T09:21:53.576", mars="Sol-02024M13:10:05.000", dim="(1648,1200)",
               rect="(1,1,1648,1200)", inst="MCZ_LEFT", sample="Full"):
    return {"imageid": iid, "sol": sol, "sample_type": sample, "camera": {"instrument": inst},
            "extended": {"dimension": dim, "subframeRect": rect, "scaleFactor": "1"},
            "date_taken_utc": taken, "date_taken_mars": mars, "date_received": "2026-11-04T03:39:55Z",
            "credit": "NASA/JPL-Caltech/ASU", "image_files": {"large": f"https://example/{iid}_1200.jpg"}}


def test_m2020_parse_and_one_product_per_exposure():
    ecm = mp.m2020_pic(m2020_item("ZL0_2024_0846622583_145ECM_N0930000ZCAM10058_1100LMJ"))
    eby = mp.m2020_pic(m2020_item("ZL0_2024_0846622583_145EBY_N0930000ZCAM10058_1100LMJ"))
    assert eby.colour is True and ecm.colour is None
    assert eby.lmst == "13:10" and eby.seq == "ZCAM10058" and eby.w == 1648
    assert mp.m2020_pic(m2020_item("x_1_2_3", sample="Thumbnail")) is None
    tiny = mp.m2020_pic(m2020_item("ZL0_2024_0846622999_145EBY_N0930000ZCAM10058_1100LMJ", dim="(480,480)"))
    out = mp.candidates([ecm, eby, tiny])
    assert [p.id for p in out] == [eby.id]


def test_msl_parse_bayer_and_sequence():
    x = {"imageid": "5086MR1103230202602675C00_DXXX", "sol": 5086, "instrument": "MAST_RIGHT",
         "extended": {"sample_type": "subframe"}, "date_taken": "2026-11-26T22:22:22.000Z",
         "date_received": "2026-11-27T10:00:00.000Z", "image_credit": "NASA/JPL-Caltech/MSSS",
         "url": "https://example/a.jpg"}
    p = mp.msl_pic(x)
    assert p.bayer and p.seq == "M110323" and p.sol == 5086
    assert mp.msl_pic({**x, "extended": {"sample_type": "thumbnail"}}) is None
    assert mp.sequence("CR0_849174752EDR_F1270000CCAM07084M_") == "CCAM07084"


def test_mars_time_matches_the_feeds():
    # Perseverance: the feed's own LMST for this frame was 13:10 on sol 2024 (within a minute).
    t = mp._iso("2026-10-30T09:21:53.576")
    h, m = map(int, mp.lmst(t, mp.ROVERS["m2020"][2]).split(":"))
    assert abs((h * 60 + m) - (13 * 60 + 10)) <= 2
    assert mp.sol_of(t, "m2020") == 2024
    # Curiosity: the feed's sol for a frame taken 2026-11-26 22:22 UTC was 5086.
    assert mp.sol_of(mp._iso("2026-11-26T22:22:22Z"), "msl") == 5086
    assert mp.sol_of(mp.sol_noon(5086, "msl"), "msl") == 5086


def test_debayer_turns_a_mosaic_into_colour():
    a = np.zeros((40, 40), np.uint8)
    a[0::2, 0::2], a[0::2, 1::2], a[1::2, 0::2], a[1::2, 1::2] = 200, 130, 130, 60
    out = mp.debayer(mp.Image.fromarray(a))
    assert out.mode == "RGB" and out.size == (20, 20)
    r, g, b = np.asarray(out)[5, 5]
    assert r > g > b


def _look(seed, colour=True, ok=True):
    t = np.random.default_rng(seed).normal(size=(16, 16)).astype(np.float32)
    return mp.Look(ok, colour, t, 1600, 1200)


def _pic(i, seq, taken, sol=10):
    return mp.Pic(f"id{i}", "m2020", "MCZ_LEFT", sol, taken, taken, "12:00", "u", 1600, 1200, seq=seq)


def test_choose_spreads_over_sequences_and_skips_bursts_and_bad_frames():
    pics = [_pic(0, "A", 1000), _pic(1, "A", 1015), _pic(2, "A", 2000), _pic(3, "B", 5000), _pic(4, "C", 9000)]
    looks = {p.id: _look(k) for k, p in enumerate(pics)}
    looks["id4"] = _look(4, ok=False)                     # a dark frame
    got = mp.choose(pics, looks, 3, True)
    assert [p.id for p in got] == ["id3", "id2", "id0"]   # newest first; id1 is in id0's burst
    looks["id3"] = mp.Look(True, True, looks["id0"].thumb.copy(), 1600, 1200)   # a near-copy of id0
    assert "id3" not in [p.id for p in mp.choose(pics, looks, 3, True)]


def test_choose_takes_grey_only_after_colour():
    pics = [_pic(0, "A", 1000), _pic(1, "B", 5000)]
    looks = {"id0": _look(0, colour=False), "id1": _look(1)}
    assert [p.id for p in mp.choose(pics, looks, 1, True)] == ["id1"]
    assert len(mp.choose(pics, looks, 2, True)) == 2
