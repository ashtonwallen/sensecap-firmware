import struct

import numpy as np

from sensecap import motus as m


def test_species_class():
    assert m.species_class("Semipalmated Sandpiper", "BIRDS") == 1
    assert m.species_class("Blackpoll Warbler", "BIRDS") == 2
    assert m.species_class("Swainson's Thrush", "BIRDS") == 2
    assert m.species_class("Common Tern", "BIRDS") == 3
    assert m.species_class("Northern Saw-whet Owl", "BIRDS") == 4
    assert m.species_class("Eastern Red Bat", "BATS") == 5
    assert m.species_class("Common Green Darner", "ODONATA") == 6
    assert m.species_class("Monarch", "") == 6
    assert m.species_class("Canada Goose", "BIRDS") == 7
    assert m.species_class("Red Knot", "BIRDS") == 1


def test_read_species_names():
    sp = m.read_species([{"speciesID": "2160", "english": "Leach's/Townsend's/Ainley's Storm-Petrel", "group": "BIRDS"},
                         {"speciesID": "1", "english": "Savannah Sparrow (Ipswich)", "group": "BIRDS"}])
    assert sp[2160][0] == "LEACH'S STORM-PETREL"
    assert sp[1] == ("SAVANNAH SPARROW", 2)


def test_screen_text_drops_separators():
    assert m.screen_text("Pointe-à-la-Garde; QC|x", 40) == "POINTE-A-LA-GARDE QC X"


def _bin(stations, tags):
    b = struct.pack(">h", len(stations))
    for sid, la, lo in stations:
        b += struct.pack(">idd", sid, la, lo)
    for tag, visits in tags:
        b += struct.pack(">ih", tag, len(visits))
        for sid, times in visits:
            b += struct.pack(">ih", sid, 2 * len(times))
            for t0, t1 in times:
                b += struct.pack(">ii", t0, t1)
    return b


def test_parse_visits_bin():
    buf = _bin([(10, 44.0, -68.0), (11, 45.0, -66.0)],
               [(500, [(10, [(100, 200), (300, 400)]), (11, [(9000, 9100)])]), (501, [(11, [(5, 6)])])])
    pos, v = m.parse_visits_bin(buf)
    assert pos == {10: (44.0, -68.0), 11: (45.0, -66.0)}
    assert v.tolist() == [[500, 10, 100, 200], [500, 10, 300, 400], [500, 11, 9000, 9100], [501, 11, 5, 6]]


ST = {1: ("A", 44.0, -68.0, 2), 2: ("B", 44.5, -67.5, 2), 3: ("C", 30.0, -80.0, 1), 4: ("D", 44.01, -68.0, 2)}


def test_make_hops_filters():
    v = np.array([
        [7, 1, 0, 1000],            # A
        [7, 2, 20000, 21000],       # B: ~68 km in ~5 h, kept
        [7, 3, 22000, 23000],       # C: 2000 km in 17 min, too fast
        [8, 1, 0, 100],
        [8, 4, 200, 300],           # D: 1 km away, too close to count as a move
        [9, 1, 0, 100],
        [9, 2, 100 + 31 * 86400, 100 + 31 * 86400],   # more than 30 days later
    ], dtype=np.int64)
    h = m.make_hops(v, ST)
    assert h[:, :3].tolist() == [[7, 1, 2]]
    assert 60_000 < h[0, 5] < 75_000


def test_merge_and_archive_visits():
    rows = [{"tagDeployId": "5", "ts1": "100", "ts2": "5000", "station1": "1", "station2": "2", "is_simul": "FALSE"},
            {"tagDeployId": "5", "ts1": "6000", "ts2": "90000", "station1": "2", "station2": "1", "is_simul": "FALSE"}]
    v = m.archive_visits(rows)
    assert v.tolist() == [[5, 1, 100, 100], [5, 2, 5000, 6000], [5, 1, 90000, 90000]]


def test_spread_keeps_recent_and_samples_old():
    rows = list(range(100, 0, -1))
    out = m.spread(rows, 30, lambda r: r > 90)
    assert out[:10] == list(range(100, 90, -1))
    assert len(out) == 30 and out[-1] < 20


def test_levels_and_formats():
    a = 1_700_000_000
    assert m.level_of(a - 3600, a) == 0
    assert m.level_of(a - 3 * 86400, a) == 1
    assert m.level_of(a - 20 * 86400, a) == 2
    assert m.level_of(a - 200 * 86400, a) == 3
    assert m.level_of(a - 900 * 86400, a) == 4
    assert m.fmt_dur(600) == "10 MIN" and m.fmt_dur(5 * 3600) == "5 H" and m.fmt_dur(4 * 86400) == "4 DAYS"


def _data(mode="live"):
    d = m.Data(mode)
    d.stations = {1: ("PETIT MANAN", 44.37, -67.86, 2), 2: ("BRIER ISLAND", 44.25, -66.38, 2),
                  3: ("CAPE MAY", 38.93, -74.9, 1)}
    d.recent = {1: 1_700_000_000}
    d.species = {10: ("RED KNOT", 1), 11: ("BLACKPOLL WARBLER", 2)}
    d.projects = {3: "JAMES BAY SHOREBIRDS"}
    d.tags = {100: (10, 3, 51.0, -80.5, 1_690_000_000), 101: (11, 0, float("nan"), float("nan"), 0),
              102: (999, 0, float("nan"), float("nan"), 0)}
    now = 1_700_000_000
    d.visits = np.array([[100, 3, now - 10 * 86400, now - 10 * 86400 + 600],
                         [100, 1, now - 8 * 86400, now - 7 * 86400 - 3000],
                         [100, 2, now - 3600, now - 1800],
                         [101, 1, now - 400 * 86400, now - 400 * 86400],
                         [102, 2, now - 100, now - 50]], dtype=np.int64)
    d.build_hops()
    return d, now


def test_view_lines_shape():
    d, now = _data()
    assert 102 not in set(d.visits[:, 0].tolist())        # unknown species dropped
    lines = m.view_lines(d, 1, now=now)                      # Gulf of Maine
    kinds = [ln.split("\t")[0] for ln in lines]
    assert kinds[0] == "sel" and kinds.count("win") == 4 and "strip" in kinds
    tw = [it.split(",", 4) for ln in lines if ln.startswith("tw\t") for it in ln.split("\t")[2].split(";")]
    names = [t[4] for t in tw]
    assert "PETIT MANAN" in names and "CAPE MAY" in names    # Cape May only as the far end of a hop
    pm = tw[names.index("PETIT MANAN")]
    assert pm[2] == "1"                                      # active; its visit was more than a week ago
    bi = tw[names.index("BRIER ISLAND")]
    assert bi[2] == "3"                                      # active and heard something today
    an = [it.split("|") for ln in lines if ln.startswith("an\t") for it in ln.split("\t")[2].split(";")]
    assert an[0][0] == "RED KNOT" and an[0][1] == "1" and an[0][2] == "JAMES BAY SHOREBIRDS"
    hops = [list(map(str, it.split(","))) for ln in lines if ln.startswith("hop\t") for it in ln.split("\t")[2].split(";")]
    assert len(hops) == 2
    a, f, t, lvl, mi = (int(x) for x in hops[0][:5])
    assert names[f] == "PETIT MANAN" and names[t] == "BRIER ISLAND" and lvl == 0 and 70 < mi < 80
    vis = [it.split(",") for ln in lines if ln.startswith("vis\t") for it in ln.split("\t")[2].split(";")]
    assert names[int(vis[0][0])] == "BRIER ISLAND" and vis[0][3] == "0"   # links to hop 0
    strip = next(ln for ln in lines if ln.startswith("strip")).split("\t")
    assert strip[1] == "LAST DAY 1   LAST WEEK 1" and strip[2] == "1|RED KNOT"


def test_archive_anchor_is_the_last_detection():
    d, now = _data("archive")
    lines = m.view_lines(d, 1, now=now + 400 * 86400)
    strip = next(ln for ln in lines if ln.startswith("strip")).split("\t")
    assert strip[1].startswith("DAY 1  WEEK 1  TO ")
