"""Feeds the Dungeon TV firmware: strangers' live games of Dungeon Crawl Stone Soup, in the game's own tiles.

The public WebTiles servers let anyone watch a game in the browser without an account. This does the same: it
picks the best game going from each server's public lobby list (GET /status/lobby/), opens one WebSocket as an
anonymous spectator and follows that game until it ends or its player stops for a while. It only ever sends
"watch" and the "pong" that answers the server's ping: no login, no keys, no chat. Chat is not read either.

Tiles. Every build of the game numbers its tiles afresh, and a server may run several builds, updated daily. The
numbering (tileinfo-*.js, enums.js) and the tile sheets come from the server itself, from the same
/gamedata/<build>/ address its web page uses, and are kept in logs/dungeontv/. Files that are the same in another
build are not fetched again (If-None-Match with every copy held). This program puts the pictures together and
sends the screen each one as it is needed; the screen keeps them in numbered slots. Nothing is stored in the repo.

What is drawn is what the game tells every spectator. Three things are worked out here: bolts and blasts are slowed
down so they can be seen, a figure glides between the squares it was on, and the view holds still and moves over
only when the player nears its edge.

Lines sent through set_dungeontv, tab separated (b64 = base64 of bytes, little-endian):
  R                                    forget the level (new level or new game): fade out, start empty
  T  slot x y w h b64                  a tile picture at x, y in its square: colours-1, then 3 bytes a colour
                                       (RGB565, opacity 0..15), then the pixels' colour numbers packed low bits first
  W  x y n b64                         n squares from x, y going right. A square is a byte (pictures 0..6, +8 one on
                                       top of figures, +16 remembered, +32 mapped by magic), a flash colour 0..15,
                                       then 2 bytes for each picture's slot
  C  x y ms                            top left square of the view, and the time to slide there (0: cut)
  A  ms figure;figure...               everyone in sight: id,x,y,slot,kind,hurt,threat,still,name
  K  id                                that figure was killed
  X  x,y,slot,start,ms;...             bolts and blasts
  H  name  character  place  server    the heading
  S  hp max poison magic max level progress turn
  M  message|message...                the last few messages, oldest first; \\x01 and a hex digit set the colour
  N  seconds                           how long the player has done nothing; also says the PC is there
  E  title  text  seconds              the game is over (no title: close it)
  Z  text                              status when there is no game to show (empty: fine)
  L  i  name  character  place  server  mark     a row of the game list; L n alone sets its length
  D  i  label  value                   a row of the details card; D n alone sets its length
  Q  w h x y b64                       the level's map, 2 squares a byte, with the player at x, y

Run: uv run python -m sensecap.dungeontv [--host H] [--print] [--server cdi] [--record FILE]
"""
import argparse
import asyncio
import base64
import json
import logging
import math
import os
import re
import shutil
import time
import zlib
from collections import OrderedDict, deque
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np

from . import LOGS
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.dungeontv")
UA = "SenseCAP-DungeonTV/1.0 (+https://github.com/ashtonwallen/sensecap-firmware)"
CACHE = LOGS / "dungeontv"
SHEETS = ("floor", "wall", "feat", "main", "player", "gui", "icons")  # the order their numbers run in
MIN_VERSION = (0, 30)     # older builds describe their squares differently
KEEP_BUILDS = 8

SERVERS = {
    "cdi": ("crawl.dcss.io", "https://crawl.dcss.io", "wss://crawl.dcss.io/socket"),
    "cbro": ("cbro.berotato.org", "https://cbro.berotato.org:8443", "wss://cbro.berotato.org:8443/socket"),
    "cue": ("underhound.eu", "https://underhound.eu:8080", "wss://underhound.eu:8080/socket"),
    "cxc": ("crawl.xtahua.com", "https://crawl.xtahua.com", "wss://crawl.xtahua.com/socket"),
}

VIEW, WINDOW = 15, 24     # squares on the screen, and squares the screen keeps drawn round them
CLEAR = (2, 10)           # rows of the view free of the heading and the messages
SMALL, BIG = 32 * 32, 48 * 48   # pixels a picture slot holds, for squares and for figures
IDLE_S = 45               # a player who does nothing this long is left
FRESH_S = 20              # and only games played in the last seconds are joined


# ---- a build's tiles ----------------------------------------------------------------------------------------

def js_constants(text: str, known: dict) -> dict:
    """Names and numbers from a tileinfo script: "exports.A = val++;", "val = exports.A = exports.B; val++;"."""
    names, val = {}, 0
    for line in text.split("var tile_info")[0].splitlines():
        line = line.strip()
        if m := re.match(r"var val = (?:m\.)?(\w+);", line):
            val = int(m[1]) if m[1].isdigit() else known[m[1]]
        elif m := re.match(r"((?:(?:exports|window)\.\w+ = )+)val\+\+;", line):
            for n in re.findall(r"exports\.(\w+) = ", m[1]):
                names[n] = val
            val += 1
        elif m := re.match(r"val = ((?:exports\.\w+ = )*)exports\.(\w+); val\+\+;", line):
            val = names[m[2]]
            for n in re.findall(r"exports\.(\w+) = ", m[1]):
                names[n] = val
            val += 1
    return names


def _bits(expr: str) -> int:
    return sum({0x80000000 if p.strip() == "highbit" else int(p.strip(), 0) for p in expr.split("|")})


def _pair(expr: str) -> tuple[int, int]:
    """A flag from enums.js: a number, or [low word, high word]."""
    expr = expr.strip()
    if expr.startswith("["):
        lo, hi = expr.strip("[] ").split(",")
        return _bits(lo), _bits(hi)
    return _bits(expr), 0


def js_flags(text: str, which: str) -> dict:
    """name -> (mask, value) for the fg or bg flags of a build's enums.js. value None: any bit of the mask."""
    val = r"(\[[^\]]*\]|[0-9a-fA-FxX]+|highbit)"
    out = {m[1]: (_pair(m[2]), None) for m in re.finditer(rf"{which}_flags\.flags\.(\w+)\s*=\s*{val}", text)}
    for block in re.findall(rf"{which}_flags\.exclusive_flags\.push\(\{{(.*?)\}}\)", text, re.S):
        items = {m[1]: _pair(m[2]) for m in re.finditer(rf"(\w+)\s*:\s*{val}", block)}
        mask = items.pop("mask")
        out |= {n: (mask, v) for n, v in items.items()}
    return out


class Flags:
    """Reads one tile number with its flags."""

    def __init__(self, table: dict):
        self.table, self.cache = table, {}

    def __call__(self, v) -> tuple[int, frozenset]:
        lo, hi = (int(v[0]), int(v[1]) if len(v) > 1 else 0) if isinstance(v, list) else (int(v or 0), 0)
        lo, hi = lo & 0xFFFFFFFF, hi & 0xFFFFFFFF
        got = self.cache.get((lo, hi))
        if got is None:
            on = [n for n, ((ml, mh), want) in self.table.items()
                  if ((lo & ml or hi & mh) if want is None else (lo & ml, hi & mh) == want)]
            got = self.cache[lo, hi] = (lo & 0xFFFF, frozenset(on))
        return got


class Tiles:
    """One build's numbering and sheets."""

    def __init__(self, folder: Path):
        from PIL import Image
        self.names: dict[str, int] = {}
        self.tiles: list[tuple] = []
        self.counts: list[int] = []
        self.sheets = {}
        shape = re.compile(r"\{w: (-?\d+), h: (-?\d+), ox: (-?\d+), oy: (-?\d+), sx: (-?\d+), sy: (-?\d+), "
                           r"ex: (-?\d+), ey: (-?\d+)\}")
        for sheet in SHEETS:
            text = (folder / f"tileinfo-{sheet}.js").read_text(encoding="utf-8")
            names = js_constants(text, self.names)
            first = len(self.tiles)
            here = [(sheet, *map(int, m.groups())) for m in shape.finditer(text)]
            if not here or not names or min(names.values()) != first:
                raise ValueError(f"tileinfo-{sheet}.js is not laid out as expected")
            self.names |= names
            self.tiles += here
            m = re.search(r"_tile_count\s*=\s*\[([^\]]*)\]", text)
            n = [int(x) for x in re.findall(r"\d+", m[1])] if m else []
            self.counts += n if len(n) == len(here) else [1] * len(here)
            if (folder / f"{sheet}.png").exists():
                self.sheets[sheet] = np.asarray(Image.open(folder / f"{sheet}.png").convert("RGBA"))
        enums = (folder / "enums.js").read_text(encoding="utf-8")
        self.fg, self.bg = Flags(js_flags(enums, "fg")), Flags(js_flags(enums, "bg"))
        if "UNSEEN" not in self.bg.table or "MDAM_LIGHT" not in self.fg.table:
            raise ValueError("enums.js is not laid out as expected")
        self.dngn_max = self.names["TILE_FEAT_MAX"]
        self.main_max = self.names["TILE_MAIN_MAX"]
        self.icon_shift = self._icon_sizes(folder)

    def _icon_sizes(self, folder: Path) -> dict[int, int]:
        """How far each status icon pushes the next one to the left (status-icon-sizes.js)."""
        p, out = folder / "status-icon-sizes.js", {}
        if p.exists():
            for cases, n in re.findall(r"((?:\s*case icons\.\w+:)+)\s*return (-?\d+);", p.read_text(encoding="utf-8")):
                out |= {self.names[c]: int(n) for c in re.findall(r"icons\.(\w+)", cases) if c in self.names}
        return out

    def name(self, *names) -> int:
        """The number of the first of these names this build has, or 0."""
        return next((self.names[n] for n in names if n in self.names), 0)

    def cut(self, idx: int, dx: int = 0, dy: int = 0, bottom: int = 0):
        """(x, y, RGBA) of a tile in its square. bottom: rows below this are left off, as the game does for legs."""
        if not 0 <= idx < len(self.tiles):
            return None
        sheet, w, h, ox, oy, sx, sy, ex, ey = self.tiles[idx]
        if sheet not in self.sheets:
            return None
        x, y = 16 - w // 2 + ox + dx, 32 - h + oy + dy
        if bottom and bottom < y + ey - sy:
            ey = sy + bottom - y
        return (x, y, self.sheets[sheet][sy:ey, sx:ex]) if ey > sy else None


# ---- putting pictures together ---------------------------------------------------------------------------------
# A picture is named by what it is made of, so the same one is never made or sent twice:
#   ("t", tile, upper, lower)       one tile; upper and lower are its opacity above and below the waterline, percent
#   ("f", parts, icons, up, low)    a figure: (tile, dx, dy, bottom) parts, then (tile, dx) status icons
#   ("s", pictures)                 several one-tile pictures on top of each other
WATERLINE = 20
LIFT = 0.78               # the tiles are drawn for a monitor in a dark page; this lifts their dark tones for the panel
ORIGIN_X, ORIGIN_Y, PAD_W, PAD_H = 8, 24, 48, 64


def _over(pad: np.ndarray, cut, upper: float = 1, lower: float = 1):
    """Paint a cut-out on the pad (float RGBA, colour already times opacity)."""
    if cut is None:
        return
    x, y, im = cut
    x, y = x + ORIGIN_X, y + ORIGIN_Y
    x0, y0, x1, y1 = max(0, x), max(0, y), min(PAD_W, x + im.shape[1]), min(PAD_H, y + im.shape[0])
    if x0 >= x1 or y0 >= y1:
        return
    src = im[y0 - y:y1 - y, x0 - x:x1 - x].astype(np.float32) / 255
    a = src[..., 3:] * np.where(np.arange(y0, y1) - ORIGIN_Y < WATERLINE, upper, lower)[:, None, None]
    at = pad[y0:y1, x0:x1]
    at *= 1 - a
    at[..., :3] += src[..., :3] * a
    at[..., 3:] += a


def compose(tiles: Tiles, key: tuple) -> np.ndarray:
    pad = np.zeros((PAD_H, PAD_W, 4), np.float32)
    if key[0] == "t":
        _over(pad, tiles.cut(key[1]), key[2] / 100, key[3] / 100)
    elif key[0] == "s":
        for _, idx, up, low in key[1]:
            _over(pad, tiles.cut(idx), up / 100, low / 100)
    else:
        for idx, dx, dy, bottom in key[1]:
            _over(pad, tiles.cut(idx, dx, dy, bottom), key[3] / 100, key[4] / 100)
        for idx, dx in key[2]:
            _over(pad, tiles.cut(idx, dx))
    return pad


def encode(pad: np.ndarray, room: int = BIG) -> tuple[int, int, int, int, str]:
    """x, y, w, h and the packed pixels (see "T" above), trimmed to what shows. An empty picture is 1 x 1."""
    a = np.rint(pad[..., 3] * 15).astype(int)
    ys, xs = np.nonzero(a)
    if len(ys) == 0:
        return 0, 0, 1, 1, base64.b64encode(bytes(5)).decode()
    y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
    if room == SMALL:  # squares never reach over their edges
        y0, y1 = max(y0, ORIGIN_Y), min(y1, ORIGIN_Y + 32)
        x0, x1 = max(x0, ORIGIN_X), min(x1, ORIGIN_X + 32)
    y0 = max(y0, y1 - room // max(1, x1 - x0))
    pad, a = pad[y0:y1, x0:x1], a[y0:y1, x0:x1]
    rgb = np.clip(pad[..., :3] / np.maximum(pad[..., 3:], 1e-3), 0, 1) ** LIFT
    for bits in ((5, 6, 5), (4, 5, 4), (4, 4, 3), (3, 3, 2)):  # coarser if there are over 256 colours
        q = [np.rint(np.clip(rgb[..., i], 0, 1) * (2 ** b - 1)) * (2 ** f - 1) / (2 ** b - 1)
             for i, (b, f) in enumerate(zip(bits, (5, 6, 5)))]
        r, g, b = (np.rint(v).astype(int) for v in q)
        full = np.where(a == 0, 0, (r << 11 | g << 5 | b) << 4 | a)
        pal, idx = np.unique(full, return_inverse=True)
        if len(pal) <= 256:
            break
    else:
        full = full & ~7 | np.where(a >= 8, 15, 0)
        pal, idx = np.unique(full, return_inverse=True)
        pal = pal[:256]
        idx = np.minimum(idx, 255)
    n = max(1, math.ceil(math.log2(len(pal))))
    bits = (idx.ravel()[:, None] >> np.arange(n) & 1).astype(np.uint8)
    data = bytes([len(pal) - 1]) + b"".join(int(p >> 4).to_bytes(2, "little") + bytes([p & 15]) for p in pal)
    data += np.packbits(bits.ravel(), bitorder="little").tobytes()
    return int(x0) - ORIGIN_X, int(y0) - ORIGIN_Y, int(x1 - x0), int(y1 - y0), base64.b64encode(data).decode()


# ---- following a game ------------------------------------------------------------------------------------------

COLOURS = {n: i for i, n in enumerate(
    "black blue green cyan red magenta brown lightgrey darkgrey lightblue lightgreen lightcyan lightred lightmagenta "
    "yellow white".split())} | {"lightgray": 7, "darkgray": 8, "h": 14, "w": 15}
NOISE = re.compile(r"^(Unknown command\.|Okay, then\.|Huh\?|Casting: |\(\(|Confirm with )")
KILL = re.compile(r"\b(kill|kills|killed|destroy|destroys|destroyed|dies|die|slay|slays|blown up|is banished|"
                  r"explodes|torn apart|burns? to|puff of smoke)\b", re.I)


def message_text(raw: str) -> str:
    """The game's <colour> tags as \\x01 and a hex digit, and only characters the screen can draw."""
    out, stack, last = [], [7], None
    for part in re.split(r"(<<|</?(?:bg:)?[a-z]*>)", str(raw)):
        if part == "<<":
            part = "<"
        elif m := re.fullmatch(r"<(/?)(bg:)?([a-z]*)>", part):
            if m[3] in COLOURS and not m[2]:
                if m[1]:
                    stack = stack[:-1] or [7]
                else:
                    stack.append(COLOURS[m[3]])
            if m[3] in COLOURS:
                continue
        if not part:
            continue
        part = re.sub(r"[|\x00-\x1f]", " ", part)
        if stack[-1] != last and part.strip():
            last = stack[-1]
            out.append(f"\x01{last:x}")
        out.append("".join(c if 32 <= ord(c) < 127 else clean(c) or ("-" if c in "\u2014\u2013" else "") for c in part))
    return re.sub(r" +", " ", "".join(out)).strip()


def bare(text: str) -> str:
    return re.sub(r"\x01.", "", text)


class Game:
    """What the server has told us about one game."""

    def __init__(self, tiles: Tiles):
        self.tiles = tiles
        self.cells: dict[tuple[int, int], dict] = {}
        self.monsters: dict[int, dict] = {}
        self.player: dict = {"pos": {"x": 0, "y": 0}}
        self.messages: list[str] = []
        self.on_level = True
        self._last = (0, 0)

    def apply(self, m: dict):
        kind = m.get("msg")
        if kind == "map":
            if m.get("clear"):
                self.cells.clear()
                self.monsters.clear()
            if "player_on_level" in m:
                self.on_level = bool(m["player_on_level"])
            for c in m.get("cells") or []:
                self._cell(c)
        elif kind == "player":
            inv = m.get("inv") or {}
            self.player |= {k: v for k, v in m.items() if k not in ("msg", "inv", "t")}
            held = self.player.setdefault("inv", {})
            for k, v in inv.items():
                held[k] = held.get(k, {}) | v
        elif kind == "msgs":
            gone = (m.get("rollback") or 0) + (m.get("old_msgs") or 0)
            if gone:
                del self.messages[-gone:]
            self.messages += [message_text(x.get("text", "")) for x in m.get("messages") or []]
            del self.messages[:-40]

    def _cell(self, c: dict):
        x = c["x"] if "x" in c else self._last[0] + 1
        y = c["y"] if "y" in c else self._last[1]
        self._last = (x, y)
        cell = self.cells.setdefault((x, y), {})
        for k, v in c.items():
            if k == "t" and v is not None:
                t = cell.setdefault("t", {})
                if v.get("doll") and "trans" not in v:
                    t.pop("trans", None)
                t.update(v)
            elif k == "mon":
                cell["mon"] = self._monster(cell.get("mon"), v)
            elif k not in ("x", "y"):
                cell[k] = v

    def _monster(self, old: dict | None, new: dict | None) -> dict | None:
        if new is None:
            return None
        i = new.get("id")
        last = self.monsters.get(i) if i else None
        last = (last or old or {}) | new
        if i:
            if len(self.monsters) > 2000:
                self.monsters.clear()
            self.monsters[i] = last
        return last

    @property
    def at(self) -> tuple[int, int]:
        p = self.player.get("pos") or {}
        return p.get("x", 0), p.get("y", 0)

    @property
    def level(self) -> tuple:
        return self.player.get("place"), self.player.get("depth")


@dataclass
class Figure:
    id: int
    x: int
    y: int
    key: tuple
    kind: str = "H"      # P the player, H hostile, F friendly, N neutral
    hurt: int = 0        # 0 unhurt .. 5 almost dead: the game tells spectators no more than that
    threat: int = 0      # 0 trivial, 1 easy, 2 tough, 3 nasty
    still: int = 0
    name: str = ""


HURT = ("MDAM_LIGHT", "MDAM_MOD", "MDAM_HEAVY", "MDAM_SEV", "MDAM_ADEAD")


class Painter:
    """Turns squares into lists of pictures."""

    def __init__(self, tiles: Tiles):
        self.t = tiles
        n = tiles.name
        self.first_transparent = n("DNGN_FIRST_TRANSPARENT")
        self.wall_max, self.floor_max = n("WALL_MAX"), n("FLOOR_MAX")
        self.unseen = n("DNGN_UNSEEN")
        self.marks = [(f, n(t)) for f, t in (
            ("sanctuary", "SANCTUARY"), ("blasphemy", "BLASPHEMY"), ("has_bfb_corpse", "BLOOD_FOR_BLOOD"),
            ("silenced", "SILENCED"), ("quad_glow", "QUAD_GLOW"))]
        self.halos = [("PET", n("HALO_FRIENDLY")), ("GD_NEUTRAL", n("HALO_GD_NEUTRAL")), ("NEUTRAL", n("HALO_NEUTRAL"))]
        self.threats = [(f, n(f"THREAT_{f}"), n(f"THREAT_GHOST_{f}", f"THREAT_{f}"))
                        for f in ("TRIVIAL", "EASY", "TOUGH", "NASTY", "UNUSUAL")]
        self.corners = [(f"{w}_{c}", n(f"{w}_OVERLAY_{c}")) for w in ("KRAKEN", "ELDRITCH") for c in ("NW", "NE", "SE", "SW")]
        self.states = [("PARALYSED", n("PARALYSED"), 12), ("STAB", n("STAB_BRAND"), 12), ("MAY_STAB", n("UNAWARE"), 7),
                       ("FLEEING", n("FLEEING"), 3)]
        self.poisons = [(f, n(f)) for f in ("POISON", "MORE_POISON", "MAX_POISON")]

    def blood(self, t: dict, wall: bool) -> int:
        n, s = self.t.name, (t.get("flv") or {}).get("s", 0)
        if t.get("liquefied") and not wall:
            base = n("LIQUEFACTION")
        elif t.get("bloody"):
            base = n("WALL_BLOOD_S") if wall else n("BLOOD")
            if base and wall:
                base += self.t.counts[base] * (t.get("blood_rotation") or 0)
        elif t.get("moldy"):
            base = n("MOLD")
        elif t.get("glowing_mold"):
            base = n("GLOWING_MOLD")
        else:
            return 0
        return base + s % max(1, self.t.counts[base]) if base else 0

    def square(self, cell: dict | None):
        """(pictures below figures, picture above them or None, 0 in sight / 1 remembered / 2 mapped, flash, figure)."""
        t = (cell or {}).get("t")
        if not t:
            return [], None, 0, 0, None
        bg, bf = self.t.bg(t.get("bg"))
        fg, ff = self.t.fg(t.get("fg"))
        cloud = self.t.fg(t.get("cloud"))[0]
        ov = [o for o in t.get("ov") or [] if o]
        seen = not ("UNSEEN" in bf or "MM_UNSEEN" in bf)
        low: list[tuple] = []

        def add(idx, up=100, down=100):
            if idx:
                low.append(("t", idx, up, down))

        # The ground: floor under anything see-through, then stains, the feature, and what lies over it.
        glass = bg >= self.first_transparent
        if t.get("mangrove_water") and bg > self.unseen:
            add(self.t.name("DNGN_SHALLOW_WATER"))
        elif glass:
            add((t.get("flv") or {}).get("f", 0))
            for o in ov:
                if o <= self.floor_max:
                    add(o)
        if bg > self.wall_max:
            add(self.blood(t, False))
        add(bg, 100, 30 if t.get("mangrove_water") else 100)
        if bg > self.unseen:
            if bg <= self.wall_max:
                add(self.blood(t, bg > self.floor_max))
            for o in ov:
                if o < self.t.dngn_max and (not glass or o > self.floor_max):
                    add(o)
        if seen:
            for f, idx in self.corners:
                if f in bf:
                    add(idx)
            for f, idx in self.marks:
                if t.get(f):
                    add(idx)
            halo = t.get("halo") or 0
            if halo == 1:
                add(self.t.name("HALO_RANGE"))
            elif 2 <= halo <= 5 and self.t.name("UMBRA"):
                add(self.t.name("UMBRA") + halo - 2)
            if t.get("orb_glow"):
                add(self.t.name("ORB_GLOW") + t["orb_glow"] - 1)
            if t.get("disjunct"):
                add(self.t.name("DISJUNCT") + t["disjunct"] - 1)
            for f, idx in self.halos:
                if f in ff:
                    add(idx)
            for f, idx, ghost in self.threats:
                if f in ff:
                    add(ghost if "GHOST" in ff else idx)

        figure = self.figure(t, fg, ff, bf)
        over = None
        if cloud:
            add(cloud, *((60, 20) if fg else (100, 100)))
            if fg:
                over = ("t", cloud, 40, 80)
        if fg and not figure:
            # An item, or something else that stays where it is.
            wet = (100, 30) if "WATER" in bf and "FLYING" not in ff else (100, 100)
            for idx in (t.get("base"), fg, t.get("overlay1"), t.get("overlay2")):
                add(idx or 0, *wet)
        for f, i in (("S_UNDER", 1), ("S_UNDER_GOOD", 2), ("S_UNDER_ARTEFACT", 3)):
            if f in ff:
                add(self.t.name(f"ITEM_STACK_{i}", "ITEM_STACK_1", "SOMETHING_UNDER"))
        if figure and not seen:       # someone remembered from before: part of the dim picture
            low.append(figure)
            figure = None
        if len(low) > 6:
            low = [("s", tuple(p for p in low[:-5] if p[0] == "t")), *low[-5:]]
        return low, over, 0 if seen else 2 if "MM_UNSEEN" in bf else 1, (cell.get("flc") or 0) & 15 if seen else 0, figure

    def figure(self, t: dict, fg: int, ff: frozenset, bf: frozenset) -> tuple | None:
        parts, moved = [], t.get("mcache") or []
        if fg < self.t.main_max:
            return None
        shift = {m[0]: m for m in moved if m}
        for d in t.get("doll") or []:
            m = shift.get(d[0], (0, 0, 0))
            parts.append((d[0], m[1], m[2], d[1] if len(d) > 1 else 0))
        if fg >= self.t.name("MCACHE_START"):
            parts += [(m[0], m[1], m[2], 0) for m in moved if m]
        if not parts:
            parts = [(fg, 0, 0, 0)]
        icons, left = [], 0
        for f, idx in (("NET", self.t.name("TRAP_NET")), ("WEB", self.t.name("TRAP_WEB"))):
            if f in ff and idx:
                icons.append((idx, 0))
        for f, idx, wide in self.states:
            if f in ff:
                icons.append((idx, 0))
                left = wide
                break
        for f, idx in self.poisons:
            if f in ff:
                icons.append((idx, -left))
                left += 5
        for idx in t.get("icons") or []:
            wide = self.t.icon_shift.get(idx, 0)
            if wide >= 0:
                icons.append((idx, -left if wide else 0))
                left += wide
        up, low = (55, 55) if t.get("trans") else (100, 100)
        if "WATER" in bf and "FLYING" not in ff:
            up, low = (50, 10) if t.get("trans") else (100, 30)
        return ("f", tuple(parts), tuple(i for i in icons if i[0]), up, low)

    def figures(self, game: Game, x0: int, y0: int) -> list[Figure]:
        """Everyone in sight in the window of squares at x0, y0; the player first."""
        out = []
        for y in range(y0, y0 + WINDOW):
            for x in range(x0, x0 + WINDOW):
                cell = game.cells.get((x, y))
                t = (cell or {}).get("t")
                if not t or not t.get("fg"):
                    continue
                key = self.square(cell)[4]
                if not key:
                    continue
                ff = self.t.fg(t["fg"])[1]
                if (x, y) == game.at:
                    out.insert(0, Figure(0, x, y, key, "P", name="you"))
                    continue
                mon = cell.get("mon") or {}
                kind = "F" if "PET" in ff else "N" if {"GD_NEUTRAL", "NEUTRAL"} & ff else "H"
                if (mon.get("typedata") or {}).get("no_exp") and kind == "H":
                    kind = "N"        # plants and the like
                hurt = next((i + 1 for i, f in enumerate(HURT) if f in ff), 0)
                out.append(Figure(int(mon.get("id") or 1_000_000 + (x & 1023) * 1024 + (y & 1023)), x, y, key, kind, hurt,
                                  min(3, max(0, int(mon.get("threat") or 0))),
                                  int(bool({"PARALYSED", "STAB"} & ff) or kind == "N"),
                                  re.sub(r"[,;|\t]", " ", clean(mon.get("name") or "", 26))))
        return out


# ---- what the screen holds ---------------------------------------------------------------------------------------

class Slots:
    """Numbers for the pictures the screen keeps; the one unused longest makes room."""

    def __init__(self, first: int, count: int):
        self.first, self.count, self.used = first, count, OrderedDict()

    def get(self, key) -> tuple[int, bool]:
        """(slot, whether the picture has to be sent)."""
        if key in self.used:
            self.used.move_to_end(key)
            return self.used[key], False
        slot = self.first + len(self.used) if len(self.used) < self.count else self.used.popitem(last=False)[1]
        self.used[key] = slot
        return slot, True


def tile_line(tiles: Tiles, slot: int, key, room: int) -> str:
    return "\t".join(map(str, ("T", slot, *encode(compose(tiles, key), room))))


@dataclass
class Settings:
    """What the screen reports: "boot page camera switch small big count request"."""
    boot: str = ""
    page: str = "tv"        # tv, list or card
    camera: str = "still"   # still or follow
    switch: int = 0         # minutes to stay with a game, 0: until it ends or goes quiet
    small: int = 640
    big: int = 128
    count: int = 0
    request: str = ""       # next, prev, auto or row0..: counts when count changes

    @classmethod
    def parse(cls, text: str) -> "Settings | None":
        p = text.split(" ")
        try:
            s = cls(p[0], p[1], p[2], int(p[3]), int(p[4]), int(p[5]), int(p[6]), p[7] if len(p) > 7 else "")
        except (IndexError, ValueError):
            return None
        return s if s.page in ("tv", "list", "card") and 64 <= s.small <= 4000 and 16 <= s.big <= 1000 else None


PLACES = {"D": "Dungeon", "Orc": "Orcish Mines", "Elf": "Elven Halls", "Snake": "Snake Pit", "Spider": "Spider Nest",
          "Slime": "Slime Pits", "Zot": "Realm of Zot", "Pan": "Pandemonium", "Hell": "Vestibule of Hell", "Geh": "Gehenna",
          "Coc": "Cocytus", "Dis": "Iron City of Dis", "Tar": "Tartarus", "Ziggurat": "Ziggurat", "Zig": "Ziggurat",
          "Lair": "Lair of Beasts", "WizLab": "Wizard's Laboratory", "Temple": "Ecumenical Temple", "Bailey": "Bailey",
          "Depths": "Depths", "Vaults": "Vaults", "Crypt": "Crypt", "Tomb": "Tomb", "Shoals": "Shoals", "Swamp": "Swamp",
          "IceCv": "Ice Cave", "Gauntlet": "Gauntlet", "Trove": "Treasure Trove", "Ossuary": "Ossuary", "Sewer": "Sewer",
          "Arena": "Arena", "Desolation": "Desolation of Salt", "Necropolis": "Necropolis", "Bazaar": "Bazaar",
          "Volcano": "Volcano", "Abyss": "Abyss", "Dungeon": "Dungeon", "Spider's Nest": "Spider Nest"}


def place_name(place: str, depth=None) -> str:
    """"Lair:3" or ("Lair", 3) -> "Lair of Beasts, floor 3"."""
    place = str(place or "")
    if depth is None and ":" in place:
        place, _, depth = place.partition(":")
    place = re.sub(r"^(an?|the) ", "", place, flags=re.I)     # "a Necropolis"
    name = PLACES.get(place, place)
    return clean(f"{name}, floor {depth}" if str(depth or "").isdigit() and int(depth) else name, 34)


@dataclass
class Heading:
    name: str = ""
    character: str = ""      # "Vine Stalker Monk"
    server: str = ""


class Show:
    """One game on the screen: takes the server's messages, gives back lines for the screen at a pace to follow."""

    STEP_MS = 170

    def __init__(self, tiles: Tiles, heading: Heading, settings: Settings):
        self.tiles, self.heading, self.set = tiles, heading, settings
        self.game, self.painter = Game(tiles), Painter(tiles)
        self.queue: deque[dict] = deque()
        self.busy_until = 0.0
        self.active_at = time.time()         # when the game last moved on
        self.bolts: list[tuple] = []         # pictures of a bolt or blast, collected until the turn is done
        self.frame_no = 0
        self.ready = False                   # a level has arrived
        self.heading_line = None
        self.forget()

    def forget(self):
        """The screen holds nothing (it restarted, or it showed another game)."""
        self.small, self.large = Slots(0, self.set.small), Slots(self.set.small, self.set.big)
        self.held: dict[tuple[int, int], tuple] = {}
        self.win: tuple[int, int] | None = None
        self.view: tuple[int, int] | None = None
        self.level, self.figs, self.sent = None, {}, {}
        self.view_moved = -99.0
        self.fresh = True

    # -- messages in ------------------------------------------------------------------------------------------
    def feed(self, m: dict, now: float):
        if m.get("msg") in ("map", "player", "msgs", "delay"):
            self.queue.append(m)
            if m["msg"] in ("map", "player"):
                self.active_at = now

    def _beat(self) -> bool:
        """Apply messages up to the end of the next turn or animation picture. True if it was only a picture."""
        while self.queue:
            m = self.queue.popleft()
            self.game.apply(m)
            if m["msg"] == "map":
                self.ready = self.ready or bool(self.game.cells)     # with pump(): nothing is shown by halves
                if self.queue and self.queue[0]["msg"] == "delay":
                    self.queue.popleft()
                    self._catch_bolts(m)
                    return True
                return False
        return False

    def _catch_bolts(self, m: dict):
        """Bolts, blasts and clouds of a spell are extra pictures on squares, gone again a hundredth of a second later."""
        n, last = 0, (0, 0)
        for c in m.get("cells") or []:
            last = (c.get("x", last[0] + 1), c.get("y", last[1]))
            for o in (c.get("t") or {}).get("ov") or []:
                if self.tiles.dngn_max <= o < self.tiles.main_max:
                    self.bolts.append((*last, ("t", o, 100, 100), self.frame_no))
                    n += 1
        self.frame_no += bool(n)

    # -- lines out --------------------------------------------------------------------------------------------
    def pump(self, now: float) -> list[str]:
        """The next turn's lines, or nothing yet."""
        if now < self.busy_until or not (self.queue or self.fresh):
            return []
        turns = sum(m["msg"] == "map" for m in self.queue)
        picture = self._beat()
        if not self.ready or not self.game.on_level or "hp_max" not in self.game.player:
            return []
        if picture and self.frame_no < 24:
            return []                       # keep collecting; the turn is shown once the bolt has landed
        ms = max(45, self.STEP_MS // (1 + turns // 3))
        lines = []
        if self.bolts:
            gap = max(18, min(60, 420 // max(1, self.frame_no)))
            lines = self._bolt_lines(gap)
            self.busy_until = now + (self.frame_no * gap + 60) / 1000
            self.bolts, self.frame_no = [], 0
            # The bolt goes first; the turn it belongs to follows when it has flown.
            self.queue.appendleft({"msg": "delay"})
            return lines
        self.busy_until = now + ms / 1000
        return self.lines(now, ms)

    def _bolt_lines(self, gap: int) -> list[str]:
        new, items = [], []
        for x, y, key, n in self.bolts[:400]:
            slot, fresh = self.small.get(key)
            if fresh:
                new.append(tile_line(self.tiles, slot, key, SMALL))
            items.append(f"{x},{y},{slot},{n * gap},{max(160, gap * 2)}")
        return new + ["X\t" + ";".join(items)]

    def _say(self, kind: str, *values) -> list[str]:
        """A line, unless the screen already has it."""
        line = "\t".join([kind, *map(str, values)])
        if self.sent.get(kind) == line:
            return []
        self.sent[kind] = line
        return [line]

    def lines(self, now: float, ms: int) -> list[str]:
        g, out = self.game, []
        if g.level != self.level:
            out.append("R")
            self.level, self.held, self.figs, self.view, self.win = g.level, {}, {}, None, None
        ms = self._aim(now, ms)
        new, squares = self._squares()
        figures = self.painter.figures(g, *self.win)
        row = []
        for f in figures[:60]:
            slot, fresh = self.large.get(f.key)
            if fresh:
                new.append(tile_line(self.tiles, slot, f.key, BIG))
            row.append(f"{f.id},{f.x},{f.y},{slot},{f.kind},{f.hurt},{f.threat},{f.still},{f.name}")
        out += new + squares
        if self.view != self.sent.get("C"):
            self.sent["C"] = self.view
            out.append(f"C\t{self.view[0]}\t{self.view[1]}\t{self.slide}")
        here = {f.id: f for f in figures}
        gone = [f for i, f in self.figs.items() if i not in here and f.kind != "P"]
        if gone and any(KILL.search(bare(t)) for t in g.messages[-8:]) and not self.fresh:
            text = " ".join(bare(t) for t in g.messages[-8:]).lower()
            out += [f"K\t{f.id}" for f in gone if f.name and f.name.lower() in text and self._in_sight(f)]
        self.figs = here
        line = "A\t%d\t" % ms + ";".join(row)
        if line.split("\t", 2)[2] != self.sent.get("A"):
            self.sent["A"] = line.split("\t", 2)[2]
            out.append(line)
        p, h = g.player, self.heading
        out += self._say("H", clean(p.get("name") or h.name, 20),
                         clean(h.character or p.get("species_display_name") or p.get("species") or "", 34),
                         place_name(p.get("place"), p.get("depth")), h.server)
        hp, top = p.get("hp", 0), p.get("hp_max", 1)
        out += self._say("S", hp, top, max(0, hp - p.get("poison_survival", hp)), p.get("mp", 0), p.get("mp_max", 0),
                         p.get("xl", 0), p.get("progress", 0), p.get("turn", 0))
        out += self._say("M", "|".join([t for t in g.messages if bare(t) and not NOISE.match(bare(t))][-8:]))
        if self.set.page == "card":
            out += self.card()
        self.fresh = False
        return out

    def _in_sight(self, f: Figure) -> bool:
        return self.painter.square(self.game.cells.get((f.x, f.y)))[2] == 0

    def _aim(self, now: float, ms: int) -> int:
        """Choose the view. It holds still until the player nears its edge, unless it is set to follow."""
        x, y = self.game.at
        old, self.slide = self.view, 0
        if self.set.camera == "follow":
            new = (x - 7, y - 6)
        else:
            foes = [(f.x, f.y) for f in self.figs.values() if f.kind == "H" and abs(f.x - x) < 8 and abs(f.y - y) < 8]

            def shows(v, a, b, edge):
                return edge <= a - v[0] < VIEW - edge and CLEAR[0] + edge // 2 <= b - v[1] <= CLEAR[1] - edge // 2
            new = old
            if old is None or not shows(old, x, y, 2):
                new = self._best_view(x, y, foes)
            elif now - self.view_moved > 3 and any(not shows(old, a, b, 1) for a, b in foes):
                best = self._best_view(x, y, foes)
                if sum(shows(best, a, b, 1) for a, b in foes) > sum(shows(old, a, b, 1) for a, b in foes):
                    new = best
        if new != old:
            self.view_moved = now
            far = max(abs(new[0] - old[0]), abs(new[1] - old[1])) if old else 99
            if far <= WINDOW - VIEW:
                self.slide = ms if self.set.camera == "follow" else 300 + 40 * far
        self.view = new
        # The window of squares kept on the screen moves no more than it must, and covers both ends of a slide.
        lo = [min(new[i], old[i]) if self.slide and old else new[i] for i in (0, 1)]
        hi = [max(new[i], old[i]) if self.slide and old else new[i] for i in (0, 1)]
        if self.win is None:
            self.win = (new[0] - 4, new[1] - 4)
        self.win = tuple(max(min(self.win[i], lo[i]), hi[i] + VIEW - WINDOW) for i in (0, 1))
        return ms

    def _best_view(self, x: int, y: int, foes: list) -> tuple[int, int]:
        """The view that shows most of the known level and the enemies round the player, with the player well inside."""
        known = np.zeros((40, 40), np.int32)
        for j in range(40):
            for i in range(40):
                c = self.game.cells.get((x - 20 + i, y - 20 + j))
                if c and (c.get("t") or {}).get("bg"):
                    known[j, i] = 1
        s = np.pad(known.cumsum(0).cumsum(1), ((1, 0), (1, 0)))
        best, pick = -1e9, (x - 7, y - 6)
        for oy in range(y - 8, y - 3):
            for ox in range(x - 11, x - 3):
                a, b = ox - x + 20, oy + CLEAR[0] - y + 20
                c, d = a + VIEW, b + CLEAR[1] - CLEAR[0] + 1
                v = s[d, c] - s[b, c] - s[d, a] + s[b, a] - 6 * (abs(x - ox - 7) + abs(y - oy - 6))
                v += 15 * sum(ox <= i < ox + VIEW and oy + CLEAR[0] <= j <= oy + CLEAR[1] for i, j in foes)
                if v > best:
                    best, pick = v, (ox, oy)
        return pick

    def _squares(self) -> tuple[list[str], list[str]]:
        """Pictures the screen lacks, and the squares in the window that differ from what it has."""
        new, runs = [], []
        for y in range(self.win[1], self.win[1] + WINDOW):
            run = None
            for x in range(self.win[0], self.win[0] + WINDOW):
                low, over, dim, flash, _ = self.painter.square(self.game.cells.get((x, y)))
                want = (tuple(low), over, dim, flash)
                slots = []
                for key in low + ([over] if over else []):
                    pool, room = (self.small, SMALL) if key[0] != "f" else (self.large, BIG)
                    slot, fresh = pool.get(key)
                    if fresh:
                        new.append(tile_line(self.tiles, slot, key, room))
                    slots.append(slot)
                code = (want, tuple(slots))
                at = (x % WINDOW, y % WINDOW)
                if self.held.get(at, (((), None, 0, 0), ())) == code:
                    run = None
                    continue
                self.held[at] = code
                if run is None:
                    run = [x, y, 0, b""]
                    runs.append(run)
                run[2] += 1
                run[3] += bytes([len(low) | (8 if over else 0) | dim << 4, flash]) + b"".join(
                    s.to_bytes(2, "little") for s in slots)
        return new, [f"W\t{x}\t{y}\t{n}\t{base64.b64encode(b).decode()}" for x, y, n, b in runs]

    # -- the details card -----------------------------------------------------------------------------------------
    def card(self) -> list[str]:
        p = self.game.player
        weapon = (p.get("inv") or {}).get(str(p.get("weapon_index", -1)), {}).get("name") or p.get("unarmed_attack") or "-"
        god = p.get("god") or "None"
        rows = [("Title", str(p.get("title") or "").strip().removeprefix("the ").strip(", ") or "-"),
                ("Level", f"{p.get('xl', 0)}, {p.get('progress', 0)}% to the next"),
                ("God", god + (f"  {'*' * p['piety_rank']}" if p.get("piety_rank") and god != "None" else "")),
                ("Weapon", weapon),
                ("Armour", p.get("ac", 0)), ("Evasion", p.get("ev", 0)), ("Shield", p.get("sh", 0)),
                ("Strength", p.get("str", 0)), ("Intelligence", p.get("int", 0)), ("Dexterity", p.get("dex", 0)),
                ("Gold", p.get("gold", 0)), ("Turn", f"{p.get('turn', 0):,}"),
                ("Effects", ", ".join(str(s.get("text") or s.get("light")) for s in p.get("status") or []
                                      if s.get("text") or s.get("light")) or "None")]
        out = []
        for i, (a, b) in enumerate(rows):
            line = f"D\t{i}\t{a}\t{clean(b, 90)}"
            if self.sent.get(f"D{i}") != line:
                self.sent[f"D{i}"] = line
                out.append(line)
        out += self._say("D", len(rows)) + self._map()
        return out

    def _map(self) -> list[str]:
        """The whole level as the game's own small map has it: 1 floor, 2 wall, 3 door, 4 item, 5 friend, 6 enemy,
        7 stairs, 8 water, 9 lava, 10 trap, 11 other feature; +0 unknown."""
        kinds = {1: 1, 3: 1, 2: 2, 4: 2, 5: 3, 6: 4, 7: 5, 8: 5, 9: 5, 10: 6, 11: 1, 12: 7, 13: 7, 14: 7, 23: 7, 15: 11,
                 16: 8, 22: 8, 17: 9, 18: 10}
        known = {at: kinds.get(c.get("mf"), 0) for at, c in self.game.cells.items()}
        known = {at: k for at, k in known.items() if k}
        if not known:
            return []
        x0, x1 = min(x for x, _ in known), max(x for x, _ in known)
        y0, y1 = min(y for _, y in known), max(y for _, y in known)
        w, h = min(80, x1 - x0 + 1), min(70, y1 - y0 + 1)
        a = np.zeros((h, w + w % 2), np.uint8)
        for (x, y), k in known.items():
            if x - x0 < w and y - y0 < h:
                a[y - y0, x - x0] = k
        b = (a[:, 0::2] << 4 | a[:, 1::2]).tobytes()
        px, py = self.game.at
        return self._say("Q", w, h, px - x0, py - y0, base64.b64encode(b).decode())


# ---- finding games -----------------------------------------------------------------------------------------------

DEPTH = {"D": 0, "Dungeon": 0, "Temple": 2, "Orc": 7, "Lair": 7, "Swamp": 11, "Shoals": 11, "Snake": 11, "Spider": 11,
         "Elf": 13, "Vaults": 14, "Crypt": 15, "Slime": 16, "Abyss": 14, "Depths": 17, "Tomb": 20, "Hell": 18, "Dis": 21,
         "Geh": 21, "Coc": 21, "Tar": 21, "Pan": 20, "Zot": 23, "Zig": 21, "Ziggurat": 21}


@dataclass
class Entry:
    """A game in a server's lobby."""
    server: str
    name: str
    character: str
    place: str
    xl: int
    idle: float
    viewers: int
    version: str
    seen: float = field(default=0, compare=False)

    @property
    def id(self) -> tuple[str, str]:
        return self.server, self.name

    def score(self) -> float:
        """Higher is better television: a strong character, deep down, playing right now, watched by others."""
        branch, _, floor = self.place.partition(":")
        depth = DEPTH.get(branch, 9) + (int(floor) if floor.isdigit() else 0) * (0.7 if branch == "D" else 0.4)
        return self.xl + depth + min(self.viewers, 5) * 1.5 - self.idle / 4


def read_lobby(server: str, rows, now: float) -> list[Entry]:
    out = []
    for r in rows if isinstance(rows, list) else []:
        try:
            m = re.match(r"(\d+)\.(\d+)", str(r.get("v") or ""))
            if not m or (int(m[1]), int(m[2])) < MIN_VERSION or str(r.get("tiles")) != "1":
                continue
            out.append(Entry(server, str(r["name"]), clean(f"{r.get('race') or ''} {r.get('cls') or ''}", 34),
                             str(r.get("place") or ""), int(r.get("xl") or 0), float(r.get("idle_time") or 0),
                             int(r.get("viewers") or 0), str(r.get("vlong") or r.get("v")), now))
        except (AttributeError, KeyError, TypeError, ValueError):
            continue
    return out


class Lobby:
    """The games on every server, from their public lobby lists, looked at no more often than needed."""

    def __init__(self, http, only: str | None = None):
        self.http, self.servers = http, [only] if only else list(SERVERS)
        self.games: dict[str, list[Entry]] = {}
        self.asked: dict[str, float] = {}
        self.blocked: dict[tuple[str, str], float] = {}   # players who don't take spectators, builds we can't read
        self.recent: dict[tuple[str, str], float] = {}

    async def refresh(self, max_age: float):
        await asyncio.gather(*(self._ask(s) for s in self.servers if time.time() - self.asked.get(s, 0) > max_age))

    async def refresh_one(self):
        await self._ask(min(self.servers, key=lambda s: self.asked.get(s, 0)))

    async def _ask(self, s: str):
        self.asked[s] = time.time()
        try:
            r = await self.http.get(SERVERS[s][1] + "/status/lobby/")
            r.raise_for_status()
            self.games[s] = read_lobby(s, r.json(), time.time())
        except Exception as exc:
            log.info("%s lobby: %s", s, exc or type(exc).__name__)
            self.games.pop(s, None)

    def best(self, now: float | None = None) -> list[Entry]:
        """Games worth joining, best first."""
        now = now or time.time()
        live = [e for s in self.games.values() for e in s
                if e.idle < FRESH_S and now - self.blocked.get(e.id, -1e9) > 6 * 3600]
        return sorted(live, key=lambda e: -(e.score() - (12 if now - self.recent.get(e.id, -1e9) < 900 else 0)))

    @property
    def reachable(self) -> bool:
        return bool(self.games)


def list_lines(games: list[Entry], current: tuple | None, auto: bool) -> list[str]:
    """The game list: eight at most, the one on screen marked."""
    rows = games[:8]
    out = [f"L\t{len(rows)}\t{int(auto)}"]
    for i, e in enumerate(rows):
        out.append("\t".join(map(str, ("L", i, clean(e.name, 20), f"Level {e.xl} {e.character}", place_name(e.place),
                                       SERVERS[e.server][0], int(e.id == current)))))
    return out


# ---- a server's tile files -----------------------------------------------------------------------------------------

class Builds:
    """Tile files by build, fetched from the server that runs it and kept on disk."""

    FILES = [*(f"tileinfo-{s}.js" for s in SHEETS), "enums.js", "status-icon-sizes.js",
             *(f"{s}.png" for s in SHEETS if s != "gui")]

    def __init__(self, http, folder: Path = CACHE):
        self.http, self.folder = http, folder
        self.loaded: OrderedDict[str, Tiles] = OrderedDict()

    def _tags(self) -> dict:
        try:
            return json.loads((self.folder / "etags.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {}

    async def get(self, server: str, build: str) -> Tiles:
        if not re.fullmatch(r"[0-9a-f]{8,64}", build):
            raise ValueError("unexpected build name")
        if build not in self.loaded:
            home = self.folder / build
            await self._fetch(server, build, home)
            self.loaded[build] = await asyncio.to_thread(Tiles, home)
            while len(self.loaded) > 2:
                self.loaded.popitem(last=False)
            self._tidy(build)
        self.loaded.move_to_end(build)
        return self.loaded[build]

    async def _fetch(self, server: str, build: str, home: Path):
        home.mkdir(parents=True, exist_ok=True)
        tags, got = self._tags(), 0
        for name in self.FILES:
            if (home / name).exists():
                continue
            held = {t: b for t, b in tags.get(name, {}).items() if (self.folder / b / name).exists()}
            r = await self.http.get(f"{SERVERS[server][1]}/gamedata/{build}/{name}",
                                    headers={"If-None-Match": ", ".join(held)} if held else {})
            tag = r.headers.get("ETag", "")
            tmp = home / (name + ".part")
            if r.status_code == 304 and tag in held:
                shutil.copyfile(self.folder / held[tag] / name, tmp)
            elif r.status_code == 404 and name == "status-icon-sizes.js":
                tmp.write_bytes(b"")     # older builds don't have it
            else:
                r.raise_for_status()
                if r.status_code != 200:
                    raise ValueError(f"{name}: HTTP {r.status_code}")
                tmp.write_bytes(r.content)
                got += len(r.content)
            os.replace(tmp, home / name)
            if tag:
                tags.setdefault(name, {})[tag] = build
        (self.folder / "etags.json").write_text(json.dumps(tags), encoding="utf-8")
        if got:
            log.info("tiles of build %s from %s: %d KB", build[:8], server, got // 1024)

    def _tidy(self, keep: str):
        """Drop the builds not used for longest."""
        os.utime(self.folder / keep)
        old = sorted((p for p in self.folder.iterdir() if p.is_dir() and re.fullmatch(r"[0-9a-f]{8,64}", p.name)),
                     key=lambda p: -p.stat().st_mtime)
        for p in old[KEEP_BUILDS:]:
            shutil.rmtree(p, ignore_errors=True)


# ---- watching ------------------------------------------------------------------------------------------------------

class Ended(Exception):
    """This game is over for us. title and text go on the screen when there is something to say."""

    def __init__(self, why: str, title: str = "", text: str = ""):
        super().__init__(why)
        self.title, self.text = title, text


def ending(reason: str, message: str) -> tuple[str, str]:
    """Words for the end of a game, from the server's reason and the game's own closing lines."""
    lines = [clean(x, 90) for x in re.split(r"[\r\n]+", str(message or "")) if clean(x)]
    title = {"dead": "Died", "won": "Won the game", "quit": "Quit", "bailed out": "Left the dungeon"}.get(reason, "")
    if not title:
        return "", ""
    # "frus the Wrestler (level 25, 135/135 HPs)" says what the heading already does.
    lines = [x for x in lines if not re.match(r"^\d+ .*\(level \d+", x) and not x.lower().startswith("began as")]
    return title, " ".join(x.lstrip(". ") for x in lines[:3])[:180]     # "... on level 3" runs on


class DungeonScreen(Screen):
    """Screen that also follows the firmware's View text sensor (see Settings)."""

    def __init__(self, host: str, on_view):
        super().__init__(host, "set_dungeontv", "sensecap-dungeontv")
        self.on_view = on_view

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        key = next((e.key for e in entities if isinstance(e, TextSensorInfo) and e.object_id == "view"), None)

        def on_state(st):
            if isinstance(st, TextSensorState) and st.key == key and not st.missing_state:
                self.on_view(st.state)
        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else f" (no {self.action} action)")
        self.connected.set()


def batches(lines: list[str], limit: int = 9000) -> list[str]:
    """Lines joined into messages of a size the screen takes without a hitch."""
    out, size = [[]], 0
    for ln in lines:
        if size + len(ln) > limit and out[-1]:
            out.append([])
            size = 0
        out[-1].append(ln)
        size += len(ln) + 1
    return ["\n".join(b) for b in out if b]


class Director:
    def __init__(self, args, http):
        self.args, self.http = args, http
        self.lobby, self.builds = Lobby(http, args.server), Builds(http)
        self.set = Settings()
        self.show: Show | None = None
        self.entry: Entry | None = None
        self.told = 0.0                      # when the screen last heard how long the player has been still
        self.pinned = False                  # the viewer chose this game
        self.wanted: Entry | None = None     # the viewer's choice, to go to next
        self.change = asyncio.Event()
        self.rows: list[Entry] = []          # the list as the screen has it
        self.rows_sent: list[str] = []
        self.past: list[Entry] = []
        self.status = None
        self.reset = True
        self.record = None
        if args.record:
            Path(args.record).parent.mkdir(parents=True, exist_ok=True)
            self.record = open(args.record, "w", encoding="utf-8", buffering=1)
        self.screen = None if args.print else DungeonScreen(args.host, self.on_view)

    # -- the screen ---------------------------------------------------------------------------------------------
    def on_view(self, text: str):
        new, old = Settings.parse(text), self.set
        if not new:
            return
        self.set = new
        if new.boot != old.boot or (new.small, new.big) != (old.small, old.big):
            self.reset = True
        elif new.count != old.count:
            self.ask(new.request)
        if self.show:
            self.show.set = new
            if new.page == "card" and old.page != "card":
                for k in [k for k in self.show.sent if k[0] in "DQ"]:
                    del self.show.sent[k]
                self.show.fresh = True
            elif new.camera != old.camera:
                self.show.fresh = True
        if new.page == "list" and old.page != "list":
            self.rows_sent = []

    def ask(self, what: str):
        games = self.lobby.best()
        here = self.entry.id if self.entry else None
        if what == "auto":
            self.pinned = False
            self.rows_sent = []
            return
        if what.startswith("row") and what[3:].isdigit() and int(what[3:]) < len(self.rows):
            self.wanted, self.pinned = self.rows[int(what[3:])], True
        elif what == "prev" and len(self.past) > 1:
            self.past.pop()
            self.wanted = self.past.pop()
        elif what in ("next", "prev"):
            self.wanted = next((e for e in games if e.id != here), None)
        if self.wanted and self.wanted.id != here:
            self.change.set()
        else:
            self.wanted = None

    async def send(self, lines: list[str]):
        for i, text in enumerate(batches(lines)):
            if self.record:
                self.record.write(json.dumps([round(time.time(), 3), text]) + "\n")
            if self.screen:
                if i:
                    await asyncio.sleep(0.03)
                if not await self.screen.send(text):
                    self.reset = True
                    return
            else:
                print(" | ".join(ln[:70].replace("\x01", "^") for ln in text.split("\n") if ln[0] != "T")[:600],
                      f"[{len(text)}]", flush=True)

    async def say(self, text: str):
        if text != self.status:
            self.status = text
            await self.send([f"Z\t{text}"])

    async def lists(self):
        """Keep the game list fresh while it is open."""
        while True:
            await asyncio.sleep(0.3)
            if self.set.page != "list":
                continue
            await self.lobby.refresh(20)
            self.rows = self.lobby.best()[:8]
            lines = list_lines(self.rows, self.entry.id if self.entry else None, not self.pinned)
            if lines != self.rows_sent:
                self.rows_sent = lines
                await self.send(lines)

    # -- one game -----------------------------------------------------------------------------------------------
    async def watch(self, entry: Entry):
        """Follow one game until Ended."""
        import websockets
        host, _, url = SERVERS[entry.server]
        self.entry, self.show = entry, None
        self.lobby.recent[entry.id] = time.time()
        self.past = [*self.past[-9:], entry]
        log.info("watching on %s: level %d %s in %s, build %s", entry.server, entry.xl, entry.character, entry.place, entry.version)
        unzip, early, asked, started, looked = zlib.decompressobj(-15), [], False, time.time(), time.time()
        loading: asyncio.Task | None = None
        async with websockets.connect(url, user_agent_header=UA, compression=None, open_timeout=12, close_timeout=2,
                                      max_size=2 ** 24) as ws:
            last = time.time()
            reader = asyncio.ensure_future(ws.recv())
            try:
                while True:
                    done, _ = await asyncio.wait([reader], timeout=0.02)
                    now = time.time()
                    if done:
                        raw = reader.result()
                        reader = asyncio.ensure_future(ws.recv())
                        last = now
                        if isinstance(raw, bytes):
                            raw = unzip.decompress(raw + b"\x00\x00\xff\xff").decode("utf-8", "replace")
                        for m in parse(raw):
                            kind = m.get("msg")
                            if kind == "ping":
                                await ws.send('{"msg":"pong"}')
                            elif kind == "lobby_complete" and not asked:
                                asked = True
                                await ws.send(json.dumps({"msg": "watch", "username": entry.name}))
                            elif kind == "game_client":
                                loading = asyncio.ensure_future(self.builds.get(entry.server, str(m.get("version") or "")))
                            elif kind == "game_ended":
                                raise Ended("ended: " + str(m.get("reason")), *ending(m.get("reason"), m.get("message")))
                            elif kind == "auth_error":
                                self.lobby.blocked[entry.id] = now
                                raise Ended("does not take spectators")
                            elif kind == "go_lobby" and asked:
                                raise Ended("left")
                            elif self.show:
                                self.show.feed(m, now)
                            elif kind in ("map", "player", "msgs"):
                                early.append(m)
                    if loading and loading.done():
                        try:
                            tiles = loading.result()
                        except Exception as exc:
                            self.lobby.blocked[entry.id] = now
                            raise Ended(f"tiles: {exc}") from exc
                        loading = None
                        self.show = Show(tiles, Heading(entry.name, entry.character, host), self.set)
                        for m in early:
                            self.show.feed(m, now)
                        early = []
                        await self.send(["E\t"])
                        self.reset = False
                        await self.say("")
                    await self.tick(now)
                    if self.change.is_set():
                        raise Ended("the viewer chose another game")
                    if self.screen and not self.screen.connected.is_set():
                        self.wanted = entry      # the same game again when it is back
                        raise Ended("the screen is away")
                    idle = now - (self.show.active_at if self.show else last)
                    if idle > (IDLE_S * 4 if self.pinned else IDLE_S) or (not self.show and now - started > 60):
                        raise Ended("gone quiet")
                    if self.set.switch and not self.pinned and now - started > self.set.switch * 60:
                        raise Ended("time for another game")
                    if now - looked > 120:      # one server's list every two minutes, so a change is quick
                        looked = now
                        asyncio.ensure_future(self.lobby.refresh_one())
            finally:
                reader.cancel()
                if loading:
                    loading.cancel()

    async def tick(self, now: float):
        if not self.show:
            return
        if self.reset:
            self.reset, self.status = False, None
            self.show.forget()
            self.show.set = self.set
            self.show.small, self.show.large = Slots(0, self.set.small), Slots(self.set.small, self.set.big)
        lines = self.show.pump(now)
        if now - self.told > 5:
            self.told = now
            lines = [*lines, f"N\t{max(0, int(now - self.show.active_at))}"]
        if lines:
            await self.send(lines)

    async def run(self):
        if self.screen:
            await self.screen.start()
        side = asyncio.ensure_future(self.lists())
        misses = 0
        try:
            while True:
                if self.screen and not self.screen.connected.is_set():
                    await self.screen.connected.wait()     # nobody is watched while the screen is away
                    await asyncio.sleep(0.5)               # the View state follows the connection
                    self.status = None
                self.change.clear()
                entry, self.wanted = self.wanted, None
                if not entry:
                    self.pinned = False
                    await self.lobby.refresh(25)
                    here = self.entry.id if self.entry else None
                    entry = next((e for e in self.lobby.best() if e.id != here or misses > 3), None)
                if not entry:
                    misses += 1
                    for _ in range(min(6, 2 * misses)):     # repeated, so the screen knows the PC is there
                        self.status = None
                        await self.say("No games being played" if self.lobby.reachable else "Game servers unreachable")
                        try:
                            await asyncio.wait_for(self.change.wait(), 10)
                            break
                        except TimeoutError:
                            pass
                    continue
                await self.say("Joining a game")
                try:
                    await self.watch(entry)
                except Ended as end:
                    misses = 0 if self.show else misses + 1
                    log.info("left: %s", end)
                    if end.title:
                        await self.send([f"E\t{end.title}\t{end.text}\t12"])
                        try:
                            await asyncio.wait_for(self.change.wait(), 12)
                        except TimeoutError:
                            pass
                except Exception as exc:
                    misses += 1
                    log.info("%s: %s", entry.server, exc or type(exc).__name__)
                    self.lobby.recent[entry.id] = time.time()
                if misses:
                    await asyncio.sleep(min(60, 2 * misses))
        finally:
            side.cancel()


def parse(raw: str) -> list[dict]:
    """The messages in one packet; anything that isn't JSON is dropped (old servers could send scripts)."""
    try:
        o = json.loads(raw)
    except ValueError:
        return []
    msgs = o.get("msgs", [o]) if isinstance(o, dict) else []
    return [m for m in msgs if isinstance(m, dict)] if isinstance(msgs, list) else []


async def go(args):
    import httpx
    async with httpx.AsyncClient(headers={"User-Agent": UA}, timeout=20, follow_redirects=True) as http:
        await Director(args, http).run()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--host", default="sensecap-dungeontv.local")
    ap.add_argument("--print", action="store_true", help="print what would be sent instead of sending")
    ap.add_argument("--server", choices=list(SERVERS), help="only this server's games")
    ap.add_argument("--record", help="also write every message to this file, for tools/dungeontv_preview.py")
    args = ap.parse_args()
    setup_logging("dungeontv", console=not args.print)
    try:
        asyncio.run(go(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
