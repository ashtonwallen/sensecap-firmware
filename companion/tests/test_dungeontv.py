"""Dungeon TV: reading a build's tile numbering, putting pictures together, following a made-up game, picking games
and ending them, and the firmware's touch and data paths (firmware/dungeontv.h run on the PC, skipped without
clang++). The tiles here are plain coloured squares in the game's file layout. No network."""
import argparse
import asyncio
import base64
import json
import re
import shutil
import sys
import zlib
from pathlib import Path

import numpy as np
import pytest
from PIL import Image

from sensecap import FIRMWARE
from sensecap import dungeontv as d

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fw_sim  # noqa: E402

# ---- a tiny build of the game ------------------------------------------------------------------------------------
NAMES = {
    "floor": ["DNGN_UNSEEN", "FLOOR_A", "FLOOR_B"], "wall": ["WALL_A"], "feat": ["DNGN_FIRST_TRANSPARENT", "DNGN_STAIRS"],
    "main": ["SWORD", "BOLT", "CLOUD_FIRE"], "player": ["MONS_OGRE", "BODY", "HAT", "MCACHE_START"], "gui": ["BUTTON"],
    "icons": ["TRAP_NET", "STAB_BRAND", "ICON_A"]}
LAST = {"floor": ("FLOOR_MAX", "TILE_FLOOR_MAX"), "wall": ("WALL_MAX", "TILE_WALL_MAX"), "feat": ("FEAT_MAX", "TILE_FEAT_MAX"),
        "main": ("MAIN_MAX", "TILE_MAIN_MAX"), "player": ("PLAYER_MAX", "TILEP_PLAYER_MAX"),
        "gui": ("GUI_MAX", "TILEG_GUI_MAX"), "icons": ("ICONS_MAX", "TILEI_ICONS_MAX")}
ENUMS = """
var highbit = 1 << 31;
fg_flags.exclusive_flags.push({
    mask : 0x00030000, PET : 0x00010000, GD_NEUTRAL : 0x00020000, NEUTRAL : 0x00030000,
});
fg_flags.exclusive_flags.push({
    mask : 0x00700000, STAB : 0x00100000, MAY_STAB : 0x00200000,
});
fg_flags.exclusive_flags.push({
    mask       : [0x40000000 | highbit, 0x01],
    MDAM_LIGHT : [0x40000000, 0x00],
    MDAM_MOD   : [highbit, 0x00],
    MDAM_ADEAD : [0x40000000 | highbit, 0x01],
});
fg_flags.flags.S_UNDER = 0x00800000;
bg_flags.flags.UNSEEN = 0x00020000;
bg_flags.flags.MM_UNSEEN = 0x00040000;
bg_flags.flags.WATER = [0, 0x02];
"""


def make_build(folder: Path) -> Path:
    folder.mkdir(parents=True, exist_ok=True)
    before = "0"
    for n, sheet in enumerate(d.SHEETS):
        names = NAMES[sheet]
        lines = [f"var val = {'0' if before == '0' else 'm.' + before};"] + [f"exports.{x} = val++;" for x in names]
        if sheet == "floor":
            lines.insert(3, "val = exports.FLOOR_NORMAL = exports.FLOOR_A; val++;")
        lines.append(f"exports.{LAST[sheet][0]} = exports.{LAST[sheet][1]} = val++;")
        shapes = ",\n".join(f"{{w: 32, h: 32, ox: 0, oy: 0, sx: {32 * i}, sy: 0, ex: {32 * i + 32}, ey: 32}}"
                            for i in range(len(names)))
        lines += ["", "var tile_info = [", shapes, "];", "var _tile_count =", "[", ",".join("1" for _ in names), "];"]
        (folder / f"tileinfo-{sheet}.js").write_text("\n".join(lines), encoding="utf-8")
        im = np.zeros((32, 32 * len(names), 4), np.uint8)
        for i in range(len(names)):
            im[:, 32 * i:32 * i + 32] = (40 + 30 * n, 60 + 40 * i, 200 - 20 * n, 255)
            if sheet in ("main", "player", "icons"):   # these are smaller than their square
                im[:8, 32 * i:32 * i + 32] = im[:, 32 * i:32 * i + 6] = 0
        Image.fromarray(im).save(folder / f"{sheet}.png")
        before = LAST[sheet][1]
    (folder / "enums.js").write_text(ENUMS, encoding="utf-8")
    (folder / "status-icon-sizes.js").write_text("switch (i) {\n case icons.ICON_A:\n return 9;\n}", encoding="utf-8")
    return folder


@pytest.fixture(scope="module")
def tiles(tmp_path_factory):
    return d.Tiles(make_build(tmp_path_factory.mktemp("build")))


def room(tiles, w=9, h=7, **changes):
    """A walled room as the server sends it, the player at 4, 3. changes: "x_y" -> more of that cell's t or mon."""
    n, cells = tiles.names, []
    for y in range(h):
        for x in range(w):
            edge = x in (0, w - 1) or y in (0, h - 1)
            c = {"x": x, "y": y, "mf": 2 if edge else 1,
                 "t": {"bg": n["WALL_A"] if edge else n["FLOOR_A"], "fg": 0, "flv": {"f": n["FLOOR_B"], "s": 3}}}
            if (x, y) == (4, 3):
                c["t"] |= {"fg": n["BODY"], "doll": [[n["BODY"], 32], [n["HAT"], 32]]}
            more = changes.get(f"c{x}_{y}", {})
            c["t"] |= more.get("t", {})
            if "mon" in more:
                c["mon"] = more["mon"]
            cells.append(c)
    return {"msg": "map", "clear": True, "player_on_level": True, "cells": cells}


PLAYER = {"msg": "player", "name": "Ada", "species": "Minotaur", "place": "Lair", "depth": 3, "pos": {"x": 4, "y": 3}, "hp": 50,
          "hp_max": 60, "poison_survival": 42, "mp": 3, "mp_max": 9, "xl": 12, "progress": 40, "turn": 900}


def ogre(tiles, x, y, flags=0, high=0):
    return {f"c{x}_{y}": {"t": {"fg": [tiles.names["MONS_OGRE"] | flags, high]},
                          "mon": {"id": 77, "name": "ogre", "threat": 2, "typedata": {}}}}


def show_of(tiles, *messages, **settings):
    s = d.Show(tiles, d.Heading("Ada", "Minotaur Fighter", "example.org"), d.Settings(**settings))
    for m in messages:
        s.feed(m, 0)
    return s


def drain(show, now=0.0, seconds=3.0):
    out, end = [], now + seconds
    while now < end:
        out += show.pump(now)
        now += 0.02
    return out


def only(lines, kind):
    return [ln.split("\t") for ln in lines if ln[0] == kind]


# ---- numbering and pictures ------------------------------------------------------------------------------------------
def test_numbers_run_on_from_sheet_to_sheet(tiles):
    n = tiles.names
    assert (n["DNGN_UNSEEN"], n["FLOOR_A"], n["FLOOR_NORMAL"], n["FLOOR_B"], n["WALL_A"]) == (0, 1, 1, 2, 3)
    assert n["TILE_FEAT_MAX"] == n["SWORD"] and tiles.main_max == n["MONS_OGRE"]
    assert tiles.icon_shift == {n["ICON_A"]: 9}
    assert tiles.cut(10 ** 6) is None and tiles.cut(n["BUTTON"]) is not None


def test_a_build_laid_out_differently_is_refused(tmp_path):
    folder = make_build(tmp_path / "b")
    (folder / "tileinfo-wall.js").write_text("something else", encoding="utf-8")
    with pytest.raises(ValueError):
        d.Tiles(folder)
    folder = make_build(tmp_path / "c")
    (folder / "enums.js").write_text("", encoding="utf-8")
    with pytest.raises(ValueError):
        d.Tiles(folder)


def test_flags(tiles):
    low = 0x40000000 | 0x10000 | 5
    assert tiles.fg(low) == (5, {"PET", "MDAM_LIGHT"})
    assert tiles.fg([low - 0x100000000, 0]) == (5, {"PET", "MDAM_LIGHT"})     # as signed numbers too
    assert "MDAM_ADEAD" in tiles.fg([0xC0000000, 1])[1]
    assert tiles.fg(None) == (0, frozenset())


def unpack(line):
    _, _, x, y, w, h, b64 = line.split("\t")
    raw = base64.b64decode(b64)
    n, w, h = raw[0] + 1, int(w), int(h)
    bits = next(b for b in range(1, 9) if 1 << b >= n)
    stream = np.unpackbits(np.frombuffer(raw[1 + 3 * n:], np.uint8), bitorder="little")
    idx = (stream[:w * h * bits].reshape(-1, bits) << np.arange(bits)).sum(1)
    pal = [(raw[1 + 3 * i] | raw[2 + 3 * i] << 8, raw[3 + 3 * i]) for i in range(n)]
    return int(x), int(y), [[pal[v] for v in row] for row in idx.reshape(h, w)]


def test_pictures_survive_packing(tiles):
    n = tiles.names
    x, y, px = unpack(d.tile_line(tiles, 5, ("t", n["SWORD"], 100, 100), d.SMALL))
    assert (x, y, len(px[0]), len(px)) == (6, 8, 26, 24)
    assert len({p for row in px for p in row}) == 1 and px[0][0][1] == 15
    _, _, px = unpack(d.tile_line(tiles, 5, ("t", n["SWORD"], 100, 30), d.SMALL))      # wading: see-through below
    assert px[0][0][1] == 15 and px[-1][0][1] in (4, 5)
    assert unpack("\t".join(map(str, ("T", 0, *d.encode(np.zeros((d.PAD_H, d.PAD_W, 4)))))))[2] == [[(0, 0)]]


def test_a_picture_of_many_colours_still_fits():
    rng = np.random.default_rng(1)
    pad = np.ones((d.PAD_H, d.PAD_W, 4), np.float32)
    pad[..., :3] = rng.random((d.PAD_H, d.PAD_W, 3))
    x, y, w, h, b64 = d.encode(pad)
    assert w * h <= d.BIG and base64.b64decode(b64)[0] <= 255


# ---- text ------------------------------------------------------------------------------------------------------------
def test_message_colours():
    assert d.message_text("<lightred>You die</lightred>... <<b>") == "\x01cYou die\x017... <b>"
    assert d.message_text("a|b\tc\nd") == "\x017a b c d"
    assert "\n" not in d.message_text("x\n<white>y") and d.bare(d.message_text("<white>y")) == "y"


def test_places():
    assert d.place_name("Lair:3") == d.place_name("Lair", 3) == "Lair of Beasts, floor 3"
    assert d.place_name("Temple", 0) in ("Ecumenical Temple", "Ecumenical Temple, floor 0")
    assert d.place_name("Somewhere:2") == "Somewhere, floor 2" and d.place_name(None) == ""
    assert d.place_name("a Necropolis", 1) == "Necropolis, floor 1" and d.place_name("a Necropolis") == "Necropolis"


def test_endings():
    title, text = d.ending("dead", "120 Ada the Cleaver (level 12, -3/60 HPs)\nBegan as a Minotaur\nSlain by an ogre\n... on level 3 of the Lair.")
    assert title == "Died" and text == "Slain by an ogre on level 3 of the Lair."
    assert d.ending("saved", "x") == ("", "") and d.ending("dead", None) == ("Died", "")


# ---- a game on the screen ----------------------------------------------------------------------------------------------
def test_first_picture_of_a_game(tiles):
    lines = drain(show_of(tiles, PLAYER, room(tiles, **ogre(tiles, 6, 3)), {"msg": "msgs", "messages": [{"text": "Hello"}]}))
    assert lines[0] == "R"
    assert only(lines, "H")[-1][1:] == ["Ada", "Minotaur Fighter", "Lair of Beasts, floor 3", "example.org"]
    assert only(lines, "S")[-1][1:] == ["50", "60", "8", "3", "9", "12", "40", "900"]
    assert only(lines, "M")[-1][1] == "\x017Hello"
    me, foe = (f.split(",") for f in only(lines, "A")[-1][2].split(";"))
    assert me[:3] == ["0", "4", "3"] and me[4] == "P"
    assert foe[:3] == ["77", "6", "3"] and foe[4] == "H" and foe[6] == "2" and foe[8] == "ogre"
    sent = {int(t[1]) for t in only(lines, "T")}
    used, count = set(), 0
    for _, _, _, n, b64 in only(lines, "W"):
        raw, at = base64.b64decode(b64), 0
        for _ in range(int(n)):
            k = (raw[at] & 7) + (raw[at] >> 3 & 1)
            used |= {raw[at + 2 + 2 * i] | raw[at + 3 + 2 * i] << 8 for i in range(k)}
            at, count = at + 2 + 2 * k, count + 1
        assert at == len(raw)
    assert used <= sent and count == 63      # every square of the room, and only pictures the screen was sent


def test_nothing_is_shown_before_the_player_is_known(tiles):
    s = show_of(tiles, room(tiles))
    assert drain(s) == []
    s.feed(PLAYER, 5)
    lines = drain(s, 5)
    assert len(only(lines, "R")) == 1 and len(only(lines, "S")) == 1 and only(lines, "W")


def test_only_changes_are_sent_and_figures_keep_their_number(tiles):
    s = show_of(tiles, PLAYER, room(tiles, **ogre(tiles, 6, 3)))
    drain(s)
    assert drain(s, 5) == []
    n = tiles.names
    s.feed({"msg": "map", "cells": [{"x": 6, "y": 3, "t": {"fg": 0}, "mon": None},
                                    {"x": 5, "y": 3, "t": {"fg": [n["MONS_OGRE"] | 0x40000000, 0]}, "mon": {"id": 77}}]}, 10)
    lines = drain(s, 10)
    assert not only(lines, "R") and not only(lines, "T") and not only(lines, "W")
    foe = only(lines, "A")[-1][2].split(";")[1].split(",")
    assert foe[:3] == ["77", "5", "3"] and foe[5] == "1" and foe[8] == "ogre"     # hurt, and still called an ogre


def test_a_kill(tiles):
    s = show_of(tiles, PLAYER, room(tiles, **ogre(tiles, 5, 3)))
    drain(s)
    s.feed({"msg": "msgs", "messages": [{"text": "<red>You kill the ogre!</red>"}]}, 10)
    s.feed({"msg": "map", "cells": [{"x": 5, "y": 3, "t": {"fg": 0}, "mon": None}]}, 10)
    assert only(drain(s, 10), "K") == [["K", "77"]]


def test_a_bolt_is_shown_before_its_turn(tiles):
    s = show_of(tiles, PLAYER, room(tiles))
    drain(s)
    bolt = tiles.names["BOLT"]
    for x in (5, 6):
        s.feed({"msg": "map", "cells": [{"x": x, "y": 3, "t": {"ov": [bolt]}}]}, 10)
        s.feed({"msg": "delay", "t": 10}, 10)
        s.feed({"msg": "map", "cells": [{"x": x, "y": 3, "t": {"ov": []}}]}, 10)
    s.feed(PLAYER | {"hp": 40}, 10)
    s.feed(room(tiles) | {"clear": False}, 10)
    lines = drain(s, 10)
    kinds = [ln[0] for ln in lines]
    assert "X" in kinds and kinds.index("X") < kinds.index("S")
    assert [b.split(",")[:2] for ln in only(lines, "X") for b in ln[1].split(";")] == [["5", "3"], ["6", "3"]]


def test_a_new_level_starts_empty(tiles):
    s = show_of(tiles, PLAYER, room(tiles))
    drain(s)
    s.feed(PLAYER | {"depth": 4}, 10)
    s.feed(room(tiles), 10)
    assert only(drain(s, 10), "R") == [["R"]]


@pytest.mark.parametrize("camera", ["still", "follow"])
def test_the_player_stays_in_the_clear_part_of_the_view(tiles, camera):
    s = show_of(tiles, PLAYER, room(tiles, 60, 60), camera=camera)
    view, now, moves = None, 0.0, 0
    for step in range(40):
        x = y = 4 + step
        s.feed(PLAYER | {"pos": {"x": x, "y": y}}, now)
        s.feed({"msg": "map", "cells": [{"x": x, "y": y, "t": {"bg": tiles.names["FLOOR_A"]}}]}, now)
        lines = drain(s, now, 0.5)
        for c in only(lines, "C"):
            view, moves = (int(c[1]), int(c[2])), moves + 1
        now += 0.5
        if step:
            assert 0 <= x - view[0] < d.VIEW and d.CLEAR[0] <= y - view[1] <= d.CLEAR[1]
    assert moves <= 12 if camera == "still" else moves >= 30


def test_bad_messages_do_no_harm(tiles):
    s = show_of(tiles, {"msg": "map"}, {"msg": "player"}, {"msg": "msgs"}, {"msg": "delay"}, {"msg": "nonsense"})
    assert only(drain(s), "A") == []
    assert d.parse("alert(1)") == [] and d.parse("[1]") == [] and d.parse('{"msgs": [1, {"msg": "a"}]}') == [{"msg": "a"}]


def test_details_and_map(tiles):
    lines = []
    s = show_of(tiles, PLAYER, room(tiles), page="card")
    lines = drain(s)
    card = {x[2]: x[3] for x in only(lines, "D") if len(x) > 3}
    assert card["Level"] == "12, 40% to the next" and card["God"] == "None" and card["Turn"] == "900"
    _, w, h, x, y, b64 = only(lines, "Q")[-1]
    raw = base64.b64decode(b64)
    assert (w, h, x, y) == ("9", "7", "4", "3") and len(raw) == 5 * 7 and raw[0] == 0x22 and raw[5] == 0x21


def test_slots_make_room():
    s = d.Slots(10, 2)
    assert [s.get(k) for k in "abacb"] == [(10, True), (11, True), (10, False), (11, True), (10, True)]


def test_settings():
    s = d.Settings.parse("0000abcd list follow 30 400 120 7 row3")
    assert (s.page, s.camera, s.switch, s.small, s.big, s.count, s.request) == ("list", "follow", 30, 400, 120, 7, "row3")
    for bad in ("", "a b c", "a tv still x 400 120 7 -", "a tv still 0 -5 120 7 -", "a attic still 0 400 120 7 -"):
        assert d.Settings.parse(bad) is None


def test_batches_stay_small():
    out = d.batches(["x" * 4000] * 9)
    assert "\n".join(out).count("x") == 36000 and max(map(len, out)) < 32 * 1024


# ---- picking ------------------------------------------------------------------------------------------------------------
def row(name="Ada", **k):
    return {"name": name, "v": "0.34", "vlong": "0.34.1", "tiles": "1", "race": "Minotaur", "cls": "Fighter", "xl": "20",
            "place": "Depths:3", "idle_time": 2, "viewers": 1} | k


def test_lobby_keeps_what_can_be_watched():
    rows = [row(), row("old", v="0.27"), row("text", tiles="0"), row("odd", xl="?"), {}, None, row("new", v="1.0-a0")]
    assert [e.name for e in d.read_lobby("cdi", rows, 0)] == ["Ada", "new"]
    assert d.read_lobby("cdi", {"error": 1}, 0) == []


def test_the_best_game_comes_first():
    lob = d.Lobby(None)
    lob.games["cdi"] = d.read_lobby("cdi", [row("low", xl="3", place="D:2"), row("top", xl="27", place="Zot:5"),
                                           row("asleep", xl="27", place="Zot:5", idle_time=300), row("mid")], 0)
    assert [e.name for e in lob.best(1e6)] == ["top", "mid", "low"]
    lob.blocked["cdi", "top"] = 1e6
    assert lob.best(1e6 + 60)[0].name == "mid" and lob.best(1e6 + 7 * 3600)[0].name == "top"
    lines = d.list_lines(lob.best(1e6 + 60), ("cdi", "mid"), True)
    assert lines[0] == "L\t2\t1" and lines[1].split("\t")[2:] == ["mid", "Level 20 Minotaur Fighter", "Depths, floor 3",
                                                                 "crawl.dcss.io", "1"]


def director(monkeypatch=None):
    return d.Director(argparse.Namespace(server=None, record=None, print=True, host=""), None)


def test_requests():
    async def body():
        dr = director()
        dr.lobby.games["cdi"] = d.read_lobby("cdi", [row("a", xl="27"), row("b", xl="25"), row("c")], 0)
        dr.rows = dr.lobby.best()
        dr.entry, dr.past = dr.rows[0], [dr.rows[2], dr.rows[0]]
        dr.on_view("1 tv still 0 640 160 0 -")
        dr.on_view("1 tv still 0 640 160 1 next")
        assert dr.wanted.name == "b" and dr.change.is_set() and not dr.pinned
        dr.on_view("1 tv still 0 640 160 2 prev")
        assert dr.wanted.name == "c"
        dr.change.clear()
        dr.on_view("1 tv still 0 640 160 3 row0")          # the one already on
        assert dr.pinned and not dr.change.is_set() and dr.wanted is None
        dr.on_view("1 tv still 0 640 160 4 auto")
        assert not dr.pinned
        dr.on_view("1 tv still 0 640 160 5 row9")
        assert dr.wanted is None
        dr.on_view("garbage")
    asyncio.run(body())


# ---- watching a made-up server --------------------------------------------------------------------------------------------
class Socket:
    """Sends the packets given, as the server does: one raw deflate stream cut at each message."""

    def __init__(self, packets):
        self.packets, self.sent, self.pack = list(packets), [], zlib.compressobj(wbits=-15)

    async def __aenter__(self):
        return self

    async def __aexit__(self, *a):
        pass

    async def send(self, text):
        self.sent.append(json.loads(text))

    async def recv(self):
        if not self.packets:
            await asyncio.sleep(3600)
        await asyncio.sleep(0.03)
        raw = self.pack.compress(json.dumps({"msgs": self.packets.pop(0)}).encode()) + self.pack.flush(zlib.Z_SYNC_FLUSH)
        return raw[:-4]


def watch(monkeypatch, tiles, packets):
    import websockets
    sock = Socket(packets)
    monkeypatch.setattr(websockets, "connect", lambda *a, **k: sock)

    async def body():
        dr = director()
        sent = []

        async def send(lines):
            sent.extend(lines)

        async def get(server, build):
            return tiles
        dr.send, dr.builds.get = send, get
        with pytest.raises(d.Ended) as end:
            await asyncio.wait_for(dr.watch(d.read_lobby("cdi", [row()], 0)[0]), 20)
        return dr, sent, end.value
    return sock, *asyncio.run(body())


def test_watching_sends_nothing_but_watch_and_pong(monkeypatch, tiles):
    sock, dr, sent, end = watch(monkeypatch, tiles, [
        [{"msg": "ping"}, {"msg": "lobby_entry"}], [{"msg": "lobby_complete"}], [{"msg": "watching_started"}],
        [{"msg": "game_client", "version": "ab" * 20}], [PLAYER, room(tiles)], [{"msg": "chat", "content": "hi"}], [{"msg": "ping"}],
        [{"msg": "game_ended", "reason": "dead", "message": "Slain by an ogre"}]])
    assert sock.sent == [{"msg": "pong"}, {"msg": "watch", "username": "Ada"}, {"msg": "pong"}]
    assert (end.title, end.text) == ("Died", "Slain by an ogre")
    assert not any("hi" == ln.split("\t")[-1] for ln in sent)


def test_a_player_who_blocks_spectators_is_left_alone(monkeypatch, tiles):
    _, dr, _, end = watch(monkeypatch, tiles, [[{"msg": "lobby_complete"}], [{"msg": "auth_error", "reason": "restricted"}]])
    assert ("cdi", "Ada") in dr.lobby.blocked and not end.title


# ---- tile files -------------------------------------------------------------------------------------------------------------
def test_builds_share_files(tmp_path):
    import httpx
    source, asked = make_build(tmp_path / "server"), []

    def answer(req):
        name = req.url.path.rsplit("/", 1)[1]
        asked.append(name)
        if name == "status-icon-sizes.js":
            return httpx.Response(404)
        tag = f'"{zlib.crc32((source / name).read_bytes()):x}"'
        if tag in req.headers.get("If-None-Match", ""):
            return httpx.Response(304, headers={"ETag": tag})
        return httpx.Response(200, content=(source / name).read_bytes(), headers={"ETag": tag})

    async def body():
        async with httpx.AsyncClient(transport=httpx.MockTransport(answer)) as http:
            b = d.Builds(http, tmp_path / "cache")
            await b.get("cdi", "a" * 40)
            first = len(asked)
            await b.get("cdi", "a" * 40)
            assert len(asked) == first
            await b.get("cdi", "b" * 40)
            assert sorted(p.name for p in (tmp_path / "cache" / ("b" * 40)).iterdir()) == sorted(d.Builds.FILES)
            with pytest.raises(ValueError):
                await b.get("cdi", "../../etc")
    asyncio.run(body())


# ---- the firmware -------------------------------------------------------------------------------------------------------------
@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    work = tmp_path_factory.mktemp("sim")
    return work, fw_sim.compile_sim(work, FIRMWARE, "dungeontv.h", "dungeontv", frame_ms=33, report=True)


def play(sim, steps):
    """Runs steps ("run 300", "tap x y", or ("msg", text)) and gives back the reports and the last picture."""
    work, exe = sim
    lines = []
    for i, s in enumerate(steps):
        if isinstance(s, tuple):
            (work / f"m{i}.txt").write_bytes(s[1].encode("latin-1"))
            s = f"msg {work / f'm{i}.txt'}"
        lines.append(s)
    out = fw_sim.run_script(exe, work, ["run 300", *lines, "run 300", f"snap {work / 'p.raw'}", "report"])
    return re.findall(r"report: (.*)", out), np.fromfile(work / "p.raw", np.uint16).reshape(480, 480)


def game(tiles, **k):
    s = show_of(tiles, PLAYER, room(tiles, **ogre(tiles, 6, 3)), **k)
    return ("msg", "\n".join(drain(s)))


def test_screen_shows_the_game(sim, tiles):
    _, empty = play(sim, [])
    _, px = play(sim, [game(tiles), "run 900"])
    assert (px[60:360] != 0).mean() > 0.1 and (px[60:180] != empty[60:180]).any()


def test_screen_touch(sim, tiles):
    def report(*steps):
        return play(sim, [game(tiles), *steps])[0][-1].split()[1:]
    assert report()[:3] == ["tv", "still", "0"]
    assert report("tap 240 200")[0] == "card"
    assert report("tap 240 200", "run 400", "tap 240 200")[0] == "tv"
    assert report("swipe 400 200 100 200")[-2:] == ["1", "next"]
    assert report("swipe 100 200 400 200")[-2:] == ["1", "prev"]
    games = ("msg", "L\t2\t1\nL\t0\tAda\tx\tZot\ts\t1\nL\t1\tBea\tx\tZot\ts\t0")
    assert report("hold 240 200")[0] == "list"
    assert report("hold 240 200", games, "run 200", "tap 200 98")[-2:] == ["1", "row1"]
    assert report("hold 240 200", games, "run 200", "tap 200 250")[0] == "list"        # below the last game
    assert report("hold 240 200", "run 200", "tap 360 412")[:3] == ["list", "follow", "0"]
    assert report("hold 240 200", "run 200", "tap 410 450")[:3] == ["list", "still", "30"]
    assert report("hold 240 200", "run 200", "tap 180 370")[-1] == "auto"


def test_screen_takes_bad_lines(sim, tiles):
    bad = ["", "T", "T\t5", "T\t99999\t0\t0\t8\t8\tAAAA", "T\t0\t0\t0\t900\t900\tAAAA", "T\t0\t0\t0\t8\t8\t", "W\t1\t1\t500\tAAAA",
           "W\t-999\t-999\t3\t/////////w==", "C\t1", "A\t50\t", "A\t50\t1,2", "A\t50\t;;;", "A\t50\t5,1,1,99999,H,0,0,0,x",
           "X\t", "X\t,,,;;1", "K\t", "K\t123", "H\tonly", "S\t1", "S\t-5\t0\t9\t3\t0\t0\t0\t0", "M\t", "M\t|||\x01", "E", "N\t", "L\t",
           "L\t99\t1", "L\t50\ta\tb\tc\td\t1", "D\t99", "D\t50\ta\tb", "Q\t900\t900\t0\t0\tAA", "Q\t9\t9\t0\t0\tAA", "?", "\t\t\t"]
    reports, px = play(sim, [game(tiles), ("msg", "\n".join(bad)), "run 600", "tap 240 200", ("msg", "\n".join(bad)), "run 300",
                             "tap 240 200", "hold 240 200", ("msg", "\n".join(bad)), "run 300"])
    assert reports[-1].split()[1] == "list" and px.any()


def test_messages_do_not_run_off_the_screen(sim, tiles):
    long = "\x01c" + "word " * 60 + "|" + "x" * 300
    _, px = play(sim, [game(tiles), ("msg", "M\t" + long), "run 300"])
    assert px[400:].any()
