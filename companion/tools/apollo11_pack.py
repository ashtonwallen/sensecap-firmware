"""Builds the data inside Apollo 11 (firmware/apollo11.h): firmware/apollo11/apollo11.bin and firmware/apollo11_data.h.

  uv run --with tifffile --with imagecodecs python tools/apollo11_pack.py
  uv run python tools/apollo11_pack.py letters      only the lettering again: a second, not half a minute

The sources are fetched once into logs/apollo11 (not in git); see SOURCES for where each comes from.
In the file, in this order (the header has the offsets):
  letters   Michroma, Jost and Courier Prime, 4 bits a pixel
  words     every call in time order, in blocks of up to 30 KB packed with deflate
  path      where Apollo 11 was from the Earth's centre: time, position and velocity, joined by smooth curves
  orbit     longitude, latitude and height of Columbia while it circled the Moon, every two minutes
  sky       the Moon, the Sun's direction and the way the Moon faces, every three hours
  stars     the brighter ones, from the same table as Dioramas (firmware/dio_nightsky_stars.h)
  pictures  Earth and Moon maps, the ground under the orbit in 27 pieces, and the photographs, all JPEG"""
import io
import struct
import sys
import zlib
from pathlib import Path as File

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy.ndimage import gaussian_filter, map_coordinates

sys.path.insert(0, str(File(__file__).resolve().parent))
import apollo11_list as lists  # noqa: E402
import apollo11_path as path  # noqa: E402
import apollo11_words as words  # noqa: E402

Image.MAX_IMAGE_PIXELS = None
ROOT = File(__file__).resolve().parents[2]
SRC, PICS = ROOT / "logs/apollo11/src", ROOT / "logs/apollo11/photos"
OUT, HEADER = ROOT / "firmware/apollo11/apollo11.bin", ROOT / "firmware/apollo11_data.h"
SVS = "https://assets.science.nasa.gov/content/dam/science/cds/svs/a000000/a004700/a004720/"
GIBS = ("https://gibs.earthdata.nasa.gov/wms/epsg4326/best/wms.cgi?SERVICE=WMS&REQUEST=GetMap&VERSION=1.3.0"
        "&CRS=EPSG:4326&BBOX=-90,-180,90,180&WIDTH=2048&HEIGHT=1024&FORMAT=image/jpeg&LAYERS=")
TRANSCRIPTS = "https://www.nasa.gov/wp-content/uploads/static/history/alsj/a11/"
FONTS = "https://raw.githubusercontent.com/google/fonts/main/ofl/"
SOURCES = {
    "a11transcript_tec.html": TRANSCRIPTS + "a11transcript_tec.html",
    "a11transcript_pao.html": TRANSCRIPTS + "a11transcript_pao.html",
    "de421.bsp": "https://ssd.jpl.nasa.gov/ftp/eph/planets/bsp/de421.bsp",
    "ldem_16_uint.tif": SVS + "ldem_16_uint.tif",                    # the Moon's heights, LRO's laser altimeter
    "lroc_color_poles_8k.tif": SVS + "lroc_color_poles_8k.tif",      # its colour without shadows, LRO's camera
    "earth_land.jpg": GIBS + "BlueMarble_NextGeneration",
    "earth_day.jpg": GIBS + "VIIRS_NOAA20_CorrectedReflectance_TrueColor&TIME=2025-07-17",
    "fonts/Michroma-Regular.ttf": FONTS + "michroma/Michroma-Regular.ttf",             # all three: SIL Open Font License
    "fonts/Jost.ttf": FONTS + "jost/Jost%5Bwght%5D.ttf",
    "fonts/CourierPrime-Regular.ttf": FONTS + "courierprime/CourierPrime-Regular.ttf",
}
TREK = ("https://trek.nasa.gov/tiles/Moon/EQ/LRO_WAC_Mosaic_Global_303ppd_v02/1.0.0/default/default028mm/5/"
        "{y}/{x}.jpg")                                               # the Moon with its relief, LRO's camera

GROUND_LON, GROUND_TILES, PPD = -8, 27, 32      # the strip under the orbit: 8 degrees a piece
GROUND_LAT = 8.75                               # and this far north and south of the equator, in 480 rows
LETTERS = "".join(chr(c) for c in range(32, 127)) + "\xa2\xb0\xb7\xe9"
CAPITALS = "".join(c for c in LETTERS if not c.islower())
FIGURES = "0123456789:-,. "
# The lettering of the film Apollo 11 (2019): wide square capitals for dates and figures, thin spaced capitals for
# captions; and a typewriter for the transcript and the flight plan, as NASA typed them.
# name, file, size, weight of a variable font, space between letters, how much bolder in quarter pixels, letters it has
FACES = [("SMALL", "Jost.ttf", 16, 480, 2, 0, CAPITALS), ("CAPTION", "Jost.ttf", 21, 420, 3, 0, CAPITALS),
         ("BODY", "Jost.ttf", 26, 450, 0, 0, LETTERS), ("TYPED", "CourierPrime-Regular.ttf", 20, 0, 0, 0, LETTERS),
         ("SQUARE", "Michroma-Regular.ttf", 13, 0, 3, 1, CAPITALS), ("NUM", "Michroma-Regular.ttf", 18, 0, 0, 1, FIGURES),
         ("CLOCK", "Michroma-Regular.ttf", 36, 0, 1, 2, FIGURES)]


def fetch():
    import time
    import urllib.request
    ua = {"User-Agent": "SenseCAP-picture-relay/1.0 (+https://github.com/ashtonwallen/sensecap-firmware)"}
    want = [(SRC / k, v) for k, v in SOURCES.items()]
    want += [(SRC / f"trek/{y}_{x}.jpg", TREK.format(y=y, x=x % 64)) for y in range(14, 18) for x in range(30, 70)]
    for p in lists.PHOTOS:
        for name in (p.id, "KSC-" + p.id):
            want.append((PICS / f"{p.id.lower()}.jpg", f"https://images-assets.nasa.gov/image/{name}/{name}~large.jpg"))
            want.append((PICS / f"{p.id.lower()}.jpg", f"https://images-assets.nasa.gov/image/{name}/{name}~medium.jpg"))
    for f, url in want:
        if f.exists():
            continue
        f.parent.mkdir(parents=True, exist_ok=True)
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=ua), timeout=120) as r:
                f.write_bytes(r.read())
        except OSError as e:
            print(f.name, url, e)
        time.sleep(0.2)


def jpeg(im: Image.Image, quality: int) -> bytes:
    b = io.BytesIO()
    im.save(b, "JPEG", quality=quality, optimize=True, subsampling="4:2:0" if im.mode == "RGB" else -1)
    return b.getvalue()


def rgb(grey: np.ndarray) -> Image.Image:
    """Grey maps go in as colour JPEGs: the chip's decoder then needs only one way of working."""
    return Image.fromarray(np.repeat(np.clip(grey, 0, 255).astype(np.uint8)[..., None], 3, -1))


# ---- letters --------------------------------------------------------------------------------------------------------
def letters() -> bytes:
    """Each face: u8 line height, ascent, widest figure, space between letters; then for every letter i8 x, y, u8 w, h,
    advance, 0 and u16 offset / 2; then the rows, two pixels a byte, high half first."""
    out, heads = b"", []
    for _, file, size, weight, space, bold, has in FACES:
        big = 4 if bold else 1            # a bolder one is drawn four times as large with a wider line, and made smaller
        f = ImageFont.truetype(str(SRC / "fonts" / file), size * big)
        if weight:
            f.set_variation_by_axes([weight])
        asc, desc = (round(v / big) for v in f.getmetrics())
        step = {c: round(f.getlength(c) / big) + space for c in has}
        fig = max(step[c] for c in "0123456789")
        recs, data = b"", b""
        for c in LETTERS:
            if c not in has:
                recs += struct.pack("<bbBBBBH", 0, 0, 0, 0, 0, 0, 0)
                continue
            x0, y0, x1, y1 = f.getbbox(c, stroke_width=bold)
            x0, y0, x1, y1 = x0 // big, y0 // big, -(-x1 // big), -(-y1 // big)
            w, h = max(0, x1 - x0), max(0, y1 - y0)
            im = Image.new("L", ((w + w % 2 or 2) * big, (h or 1) * big))
            ImageDraw.Draw(im).text((-x0 * big, -y0 * big), c, font=f, fill=255, stroke_width=bold)
            im = im.resize((im.width // big, im.height // big), Image.BOX) if big > 1 else im
            a = (np.asarray(im).astype(int) * 15 + 127) // 255
            recs += struct.pack("<bbBBBBH", x0, y0, im.width, im.height, step[c], 0, len(data) // 2)
            data += bytes((a[:, ::2] << 4 | a[:, 1::2]).astype(np.uint8).ravel())
            data += b"\0" * (len(data) % 2)
        heads.append(struct.pack("<BBBB", asc + desc, asc, fig, space) + recs + data)
    at = 4 * len(FACES)
    table = b""
    for h in heads:
        table += struct.pack("<I", at)
        out += h + b"\0" * (-len(h) % 4)
        at += len(h) + (-len(h) % 4)
    return table + out


# ---- words ----------------------------------------------------------------------------------------------------------
CREW, GROUND, PRESS, SHIPS = 0, 1, 2, 3
NAMES = {"CDR": ("Armstrong", CREW), "CMP": ("Collins", CREW), "LMP": ("Aldrin", CREW), "SC": ("Apollo 11", CREW),
         "MS": ("Apollo 11", CREW), "CDF": ("Apollo 11", CREW), "CMP/LMP": ("Apollo 11", CREW),
         "ARMSTRONG": ("Armstrong", CREW), "COLLINS": ("Collins", CREW), "ALDRIN": ("Aldrin", CREW),
         "CC": ("Houston", GROUND), "CT": ("Communications technician", GROUND), "MSFN": ("Tracking network", GROUND),
         "PAO": ("Public Affairs", PRESS), "HORNET": ("USS Hornet", SHIPS), "AIR BOSS": ("Air Boss", SHIPS),
         "AIRBOSS": ("Air Boss", SHIPS), "SPEAKER": ("Speaker", SHIPS), "NIXON": ("President Nixon", SHIPS),
         "HELOS": ("Helicopter", SHIPS), "HELO": ("Helicopter", SHIPS), "...": ("Recovery forces", SHIPS)}


def name(who: str) -> tuple[str, int]:
    who = who.replace("NIX0N", "NIXON")
    return NAMES.get(who) or (who.title(), SHIPS)


def pack_words():
    tec = words.tec()
    calls = sorted(tec + words.pao(tec), key=lambda c: c.t)
    calls = [c for c in calls if c.text]
    who = []
    for c in calls:
        if name(c.who) not in who:
            who.append(name(c.who))
    blocks, rows, size = [], [], 0
    for c in calls:
        b = c.text.encode("latin1", "replace")
        if rows and size + len(b) + 8 > 30000:
            blocks.append(rows)
            rows, size = [], 0
        rows.append((c, b))
        size += len(b) + 8
    blocks.append(rows)
    index, body, first = b"", b"", 0
    for rows in blocks:
        raw = b"".join(struct.pack("<iBBH", round(c.t), who.index(name(c.who)), 0 if c.sure else 1, len(b)) for c, b in rows)
        raw += b"".join(b for _, b in rows)
        z = zlib.compressobj(9, zlib.DEFLATED, -15)
        packed = z.compress(raw) + z.flush()
        index += struct.pack("<iIHHHH", round(rows[0][0].t), len(body), len(packed), len(raw), len(rows), first)
        body += packed
        first += len(rows)
    head = struct.pack("<II", len(blocks), first)
    return head + index + body, who, calls


# ---- the flight -----------------------------------------------------------------------------------------------------
BREAKS = ["0:11:49.3", "2:44:16.2", "2:50:03.2"] + [path.TABLE[k][0] for k in
          ("csm_sep", "evasive", "mcc_on", "mcc", "loi_on", "loi", "tei_on", "tei", "mcc2_on", "mcc2", "entry")]


def flight(p: path.Path, axes) -> bytes:
    """Knots no farther apart than they need to be for the curve to stay within 300 metres."""
    def spot(t):
        return axes @ p.place(t)

    def speed(t, lo, hi):
        a, b = max(lo, t - 0.5), min(hi, t + 0.5)
        return (spot(b) - spot(a)) / (b - a)
    out = []

    def split(a, sa, b, sb):
        for x in (0.3, 0.5, 0.7):
            t = a + (b - a) * x
            if b - a > 8 and np.linalg.norm(path.hermite(t, a, sa, b, sb) - spot(t)) > 0.3:
                m = (a + b) / 2
                sm = (spot(m), speed(m, a, b))
                split(a, sa, m, sm)
                split(m, sm, b, sb)
                return
        out.append((a, *sa))
        out.append((b, *sb))
    ends = sorted({0.0, *(path.hms(x) for x in BREAKS), path.hms(path.SPLASH[0])})
    for a, b in zip(ends, ends[1:]):
        if p.round_moon((a + b) / 2):
            continue
        k = max(1, int((b - a) // 14400))
        for i in range(k):
            u, v = a + (b - a) * i / k + 0.001, a + (b - a) * (i + 1) / k - 0.001
            split(u, (spot(u), speed(u, a + .001, b - .001)), v, (spot(v), speed(v, a + .001, b - .001)))
    rows = [out[0]]
    for r in out[1:]:
        if r[0] > rows[-1][0] + 0.01 or np.linalg.norm(r[2] - rows[-1][2]) > 0.002:
            rows.append(r)
    return struct.pack("<I", len(rows)) + b"".join(struct.pack("<7f", t, *r, *v) for t, r, v in rows)


def orbit(p: path.Path):
    t0, t1 = path.hms(path.TABLE["loi"][0]), path.hms(path.TABLE["tei_on"][0])
    n = int((t1 - t0) // 120) + 2
    rows, turned = [], 0.0
    for i in range(n):
        lon, lat, alt = p.lunar(min(t0 + i * 120, t1 - 0.01))
        lon = float(lon)
        if rows:
            turned += -360 if lon + turned > rows[-1][0] + 180 else 0
        rows.append((lon + turned, float(lat), float(alt)))
    return struct.pack("<Iff", n, t0, 120) + b"".join(struct.pack("<3f", *r) for r in rows)


def blackouts(p: path.Path) -> list[tuple[int, int]]:
    """When the Moon was between Columbia and the Earth."""
    t0, t1 = path.hms(path.TABLE["loi_on"][0]) - 900, path.hms(path.TABLE["tei"][0]) + 900
    ts = np.arange(t0, t1, 10.0)
    hid = []
    for t in ts:
        r = p.place(t)
        m = r - path.moon(t)
        h, e = np.linalg.norm(m), -r / np.linalg.norm(r)
        hid.append(e @ m / h < -np.sin(np.arccos(path.RM / h)))
    out, a = [], None
    for t, x in zip(ts, hid):
        if x and a is None:
            a = t
        elif not x and a is not None:
            out.append((round(a), round(t)))
            a = None
    return out


def sky(axes) -> bytes:
    ts = np.arange(-2 * 3600, 201 * 3600, 3 * 3600.0)
    out = struct.pack("<Iff", len(ts), ts[0], 3 * 3600)
    for t in ts:
        m, v, s = axes @ path.moon(t), axes @ path.moon_v(t), path.unit(axes @ path.sun(t))
        out += struct.pack("<18f", *m, *v, *s, *(axes @ path.moon_axes(t)).ravel())
    return out


def stars(axes) -> bytes:
    """The Yale Bright Star Catalogue to magnitude 4.5, from the Night Sky diorama's table: direction and magnitude."""
    import re
    t = (ROOT / "firmware/dio_nightsky_stars.h").read_text(encoding="utf-8")
    t = t[t.index("STARS[NSTAR]"):]
    t = t[:t.index("};")]
    rows = [[float(x) for x in m] for m in re.findall(r"\{([\d.-]+)f,([\d.-]+)f,(-?\d+),", t)]
    return struct.pack("<I", len(rows)) + b"".join(
        struct.pack("<4h", *(round(32000 * v) for v in axes @ path.ball(de, ra)), int(mag)) for ra, de, mag in rows)


# ---- maps -----------------------------------------------------------------------------------------------------------
def earth_map() -> bytes:
    """A July day's clouds over the Blue Marble, brightened the way the eye sees it from outside."""
    size = (1024, 512)
    day = np.asarray(Image.open(SRC / "earth_day.jpg").convert("RGB").resize(size, Image.LANCZOS)).astype(float)
    land = np.asarray(Image.open(SRC / "earth_land.jpg").convert("RGB").resize(size, Image.LANCZOS)).astype(float)
    lat = 90 - (np.arange(512) + 0.5) * 180 / 512
    w = np.clip((lat + 62) / 6, 0, 1)[:, None, None]      # no picture of the winter pole: it was in the dark
    a = (day * w + land * (1 - w)) / 255
    sea = np.array([0.02, 0.07, 0.17]) * (1 - np.clip(a.sum(-1, keepdims=True) * 1.2, 0, 1))
    return jpeg(Image.fromarray((np.clip(a ** 0.86 * 1.05 + sea, 0, 1) * 255).astype(np.uint8)), 74)


def moon_sources():
    import tifffile
    col = tifffile.imread(SRC / "lroc_color_poles_8k.tif").astype(float)
    col = col[..., :3].mean(-1)
    ele = tifffile.imread(SRC / "ldem_16_uint.tif").astype(float) * 0.5        # half metres
    return col / np.percentile(col, 99.5), ele


def moon_maps(col, ele) -> tuple[bytes, bytes]:
    grey = np.asarray(Image.fromarray((np.clip(col, 0, 1) * 255).astype(np.uint8)).resize((1024, 512), Image.LANCZOS))
    e = np.asarray(Image.fromarray(ele.astype(np.float32)).resize((1024, 512), Image.BOX))
    lat = np.radians(90 - (np.arange(512) + 0.5) * 180 / 512)
    step = 2 * np.pi * 1737400 / 1024 * np.maximum(np.cos(lat), 0.15)
    slope = (np.roll(e, -1, 1) - np.roll(e, 1, 1)) / (2 * step[:, None])
    return jpeg(rgb(grey), 76), jpeg(rgb(128 + slope * 128 * 4), 62)           # 4 x: 32 is a slope of 1 in 16


def ground(col) -> tuple[bytes, list[bytes]]:
    """The strip under the orbit as two maps: how light the ground is, and how it leans east or west. The camera
    mosaic was taken with the Sun in the west; dividing out the lightness leaves the lean, which the chip then lights
    from wherever the Sun really stood."""
    wac = Image.new("L", (40 * 256, 4 * 256))
    for j, y in enumerate(range(14, 18)):
        for i, x in enumerate(range(30, 70)):
            wac.paste(Image.open(SRC / f"trek/{y}_{x}.jpg").convert("L"), (i * 256, j * 256))
    wac = np.asarray(wac).astype(float)
    k = 16384 / 360
    lon = GROUND_LON + (np.arange(GROUND_TILES * 256) + 0.5) / PPD
    lat = GROUND_LAT * (1 - (np.arange(480) + 0.5) / 240)
    gx, gy = np.meshgrid((lon + 180) * k - 30 * 256 - 0.5, (90 - lat) * k - 14 * 256 - 0.5)
    w = map_coordinates(gaussian_filter(wac, 0.5), [gy, gx], order=1)
    c = 8192 / 360
    cx, cy = np.meshgrid(((lon + 180) % 360) * c - 0.5, (90 - lat) * c - 0.5)
    a = map_coordinates(col, [cy, cx], order=1, mode="nearest")
    r = w / np.maximum(a, 0.05)
    r /= gaussian_filter(r, 60, mode="nearest")
    lean = np.clip(128 + 110 * (r - 1), 0, 255)
    tiles = [jpeg(rgb(lean[:, i * 256:i * 256 + 256]), 58) for i in range(GROUND_TILES)]
    light = map_coordinates(gaussian_filter(col, 0.6), [cy, cx], order=1, mode="nearest")
    light = np.asarray(Image.fromarray(light.astype(np.float32)).resize((GROUND_TILES * 128, 240), Image.BOX))
    return jpeg(rgb(light * 255), 72), tiles


PHOTO_BYTES = 24600     # the most one photograph may take: 64 of them have to fit beside everything else


def photo(p) -> bytes:
    im = Image.open(PICS / f"{p.id.lower()}.jpg").convert("RGB")
    if p.id.startswith("KSC-"):               # these scans show the white edge of the print
        e = round(min(im.size) * 0.025)
        im = im.crop((e, e, im.width - e, im.height - e))
    side = min(im.size) * p.zoom
    x, y = (im.width - side) * p.x, (im.height - side) * p.y
    im = im.crop((round(x), round(y), round(x + side), round(y + side))).resize((480, 480), Image.LANCZOS)
    if p.drop:          # a head right at the top would be under the clock: more black sky above it
        d = round(480 * p.drop)
        a = np.zeros((480, 480, 3))
        a[d:] = np.asarray(im)[:480 - d]
        a[d:d + 24] *= np.linspace(0, 1, 24)[:, None, None]
        im = Image.fromarray(a.astype(np.uint8))
    for quality in range(84, 20, -4):
        b = jpeg(im, quality)
        if len(b) <= PHOTO_BYTES:
            break
    return b


# ---- putting it together ----------------------------------------------------------------------------------------------
def quote(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def only_letters():
    """Puts new lettering into the packed file and leaves everything else in it as it is."""
    import re
    head = HEADER.read_text(encoding="utf-8")
    a = head.index("PARTS[] = {")
    b = head.index("};", a)
    at = [(int(x), int(n)) for x, n in re.findall(r"\{(\d+), (\d+)\}", head[a:b])]
    old, new = OUT.read_bytes(), letters()
    padded = new + b"\0" * (-len(new) % 4)
    move = len(padded) - at[1][0]
    at = [(0, len(new))] + [(x + move, n) for x, n in at[1:]]
    OUT.write_bytes(padded + old[at[1][0] - move:])
    head = head[:a] + "PARTS[] = {\n" + "".join("    " + ", ".join(f"{{{x}, {n}}}" for x, n in at[i:i + 6]) + ",\n"
                                                for i in range(0, len(at), 6)) + head[b:]
    head = re.sub(r"enum Face \{.*?\};", "enum Face { " + ", ".join(f[0] for f in FACES) + " };", head)
    HEADER.write_text(head, encoding="utf-8", newline="\n")
    print("letters", len(new), "total", OUT.stat().st_size)


def main():
    if sys.argv[1:] == ["letters"]:
        return only_letters()
    fetch()
    p, axes = path.Path(), path.date_axes()
    text, who, calls = pack_words()
    col, ele = moon_sources()
    light, tiles = ground(col)
    moon_light, moon_lean = moon_maps(col, ele)
    parts = [("LETTERS", letters()), ("WORDS", text), ("PATH", flight(p, axes)), ("ORBIT", orbit(p)), ("SKY", sky(axes)),
             ("STARS", stars(axes)), ("EARTH", earth_map()), ("MOON", moon_light), ("MOON_LEAN", moon_lean), ("GROUND", light)]
    lists.PHOTOS.sort(key=lambda q: q.t)
    parts += [(f"TILE{i}", t) for i, t in enumerate(tiles)]
    parts += [(f"PHOTO{i}", photo(q)) for i, q in enumerate(lists.PHOTOS)]
    blob, at = b"", []
    for _, b in parts:
        at.append((len(blob), len(b)))
        blob += b + b"\0" * (-len(b) % 4)
    OUT.parent.mkdir(exist_ok=True)
    OUT.write_bytes(blob)
    g0, g1 = float(path.spin(0)), float(path.spin(86400.0))
    turn = (g1 - g0) % (2 * np.pi) + 2 * np.pi
    first = [n for n, _ in parts].index
    h = ["// Generated by companion/tools/apollo11_pack.py: do not edit by hand.",
         "// The contents of apollo11/apollo11.bin and the short lists that go with it. Times are seconds of mission time.",
         "#pragma once", "#include <cstdint>", "", "namespace apollo11 {",
         "struct Part { uint32_t at, size; };",
         f"enum {{ P_LETTERS, P_WORDS, P_PATH, P_ORBIT, P_SKY, P_STARS, P_EARTH, P_MOON, P_MOON_LEAN, P_GROUND, P_TILE = {first('TILE0')}, "
         f"P_PHOTO = {first('PHOTO0')} }};",
         f"static const int GROUND_TILES = {GROUND_TILES}, GROUND_LON = {GROUND_LON}, PPD = {PPD}, NLETTER = {len(LETTERS)};",
         f"static constexpr float GROUND_LAT = {GROUND_LAT}f;",
         "enum Face { " + ", ".join(f[0] for f in FACES) + " };",
         "static const Part PARTS[] = {"]
    h += ["    " + ", ".join(f"{{{a}, {n}}}" for a, n in at[i:i + 6]) + "," for i in range(0, len(at), 6)] + ["};", ""]
    h += [f"static const double GREENWICH = {g0:.9f}, EARTH_TURN = {turn / 86400:.12f};  // radians, radians a second",
          f"static const int32_t START = {lists.START}, END = {lists.END}, FIRST = {lists.FIRST};", "",
          "struct Voice { const char *name; uint8_t side; };  // 0 the crew, 1 the ground, 2 Public Affairs, 3 recovery",
          "static const Voice VOICES[] = {"] + [f"    {{{quote(n)}, {s}}}," for n, s in who] + ["};", ""]
    h += ["struct Photo { int32_t t; bool about; const char *id, *caption; };", "static const Photo PHOTOS[] = {"]
    h += [f"    {{{q.t}, {str(q.about).lower()}, {quote(q.id.upper())}, {quote(q.caption)}}}," for q in lists.PHOTOS] + ["};", ""]
    for kind, rows in (("PLAN", lists.PLAN), ("MOMENTS", lists.MOMENTS)):
        h += ["struct Entry { int32_t t; const char *name; };"] if kind == "PLAN" else []
        h += [f"static const Entry {kind}[] = {{"] + [f"    {{{t}, {quote(n)}}}," for t, n in rows] + ["};", ""]
    h += ["struct Span { int32_t from, to; };", "static const Span HIDDEN[] = {  // Columbia behind the Moon"]
    dark = blackouts(p)
    h += ["    " + ", ".join(f"{{{a}, {c}}}" for a, c in dark[i:i + 6]) + "," for i in range(0, len(dark), 6)] + ["};", ""]
    h += ["struct Height { int32_t t, feet; };", "static const Height DESCENT[] = {"]
    d = lists.DESCENT
    h += ["    " + ", ".join(f"{{{a}, {c}}}" for a, c in d[i:i + 8]) + "," for i in range(0, len(d), 8)] + ["};",
          "}  // namespace apollo11", ""]
    HEADER.write_text("\n".join(h), encoding="utf-8", newline="\n")
    sizes = {}
    for (n, b), _ in zip(parts, at):
        k = n.rstrip("0123456789")
        sizes[k] = sizes.get(k, 0) + len(b)
    print({k: round(v / 1000, 1) for k, v in sizes.items()}, "total", round(len(blob) / 1000), "KB")
    print(len(calls), "calls,", len(who), "voices,", len(lists.PHOTOS), "photographs,", len(dark), "blackouts")
    print([w[0] for w in who])


if __name__ == "__main__":
    main()
