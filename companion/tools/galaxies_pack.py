"""Makes what the Galaxy Collisions firmware is built with:
  firmware/galaxies/galaxies.bin   the table of the pull, each pair's path and its photograph
  firmware/galaxies_data.h         the pairs and where their data is
  firmware/galaxies_font.h         the lettering

  uv run python tools/galaxies_pack.py            (photographs are fetched once and kept in ../logs/galaxies/photos)

The pairs are in sensecap/data/galaxies_pairs.json, the best-known first: names, redshift (NASA/IPAC Extragalactic
Database), where the model's middle is on the sky, how many seconds of arc its unit of length covers, how far it is
turned against north, the part shown (middle and half width, in model units), and the pair's line from JSPAM's
archive/data.txt. Place, scale and turn were found by laying the pictures the models were fitted to (Galaxy Zoo: Mergers,
Holincheck et al. 2016) and then the models' own stars over the photographs.

Photographs: DESI Legacy Imaging Surveys (CC BY 4.0, "Legacy Surveys / D. Lang (Perimeter Institute)") and, where that has
gaps, the Sloan Digital Sky Survey (CC BY 4.0). Arp 273 is ESA/Hubble's heic1107a (CC BY 4.0, "NASA, ESA and the Hubble
Heritage Team (STScI/AURA)"), shown the way up it was published. Changed here: cut to the part shown, the sky's own glow
taken off."""
import io
import json
import math
import sys
import time
from dataclasses import dataclass
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent)]
import galaxies_model as gm  # noqa: E402
from sensecap import FIRMWARE, LOGS  # noqa: E402

PAIRS = HERE.parent / "sensecap" / "data" / "galaxies_pairs.json"
UA = "SenseCAP-picture-relay/1.0 (+https://github.com/ashtonwallen/sensecap-firmware)"
LAYERS = {"ls-dr9": "https://www.legacysurvey.org/viewer/cutout.jpg?ra={ra:.6f}&dec={dec:.6f}&layer=ls-dr9&pixscale={scale:.5f}&size={n}",
          "ls-dr10": "https://www.legacysurvey.org/viewer/cutout.jpg?ra={ra:.6f}&dec={dec:.6f}&layer=ls-dr10&pixscale={scale:.5f}&size={n}",
          "sdss": "https://skyserver.sdss.org/dr18/SkyServerWS/ImgCutout/getjpeg?ra={ra:.6f}&dec={dec:.6f}&scale={scale:.5f}&width={n}&height={n}"}
HUBBLE = ("https://cdn.esahubble.org/archives/images/screen/heic1107a.jpg", 35.37654, 39.36443, 2.63 * 60 / 1280)  # middle, scale
CREDITS = {"sdss": 1, "hubble": 2}
SIZE, BIG = 480, 960            # the screen; photographs are fetched at twice that and halved
H0 = 70                         # km/s per megaparsec
LEAD = 18                       # steps shown before the second galaxy comes into the picture
SCALE_TRUST = 0.25              # how far the published scale may be from the one by redshift before times are adjusted
FONT_CHARS = " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,:+-/%()&#'"
FONTS = [("BIG", 27, 700), ("MID", 19, 600), ("SMALL", 15, 500)]


@dataclass
class Pair:
    title: str
    nick: str
    first: str
    second: str
    z: float
    layer: str
    ra: float             # the sky place of the model's middle
    dec: float
    unit: float           # seconds of arc a model unit covers
    turn: float           # degrees from the model's frame to north up
    view: tuple           # the middle of the picture (west, north) and half its width, model units, north up
    jspam: str

    def __post_init__(self):
        self.params = gm.read_params(self.jspam)

    @property
    def mpc(self):        # distance from the redshift, Hubble's law with the first correction
        return 299792.458 * self.z / H0 * (1 + self.z / 2 * (1 - 0.55))

    @property
    def kpc(self):        # what a model unit comes to at that distance
        return self.unit * self.mpc / (1 + self.z) * 1000 * math.pi / 648000

    @property
    def myr(self):
        """A model unit of time. The published fits take a unit as 15 kpc; where the redshift says otherwise, the model
        is scaled to it: lengths by s, masses, which were set by the light received, by s squared, so times by root s."""
        s = self.kpc / gm.KPC
        return gm.MYR * (1 if abs(s - 1) <= SCALE_TRUST else math.sqrt(s))

    def sky(self, x, y):  # model plane to north up, west right
        c, s = math.cos(math.radians(self.turn)), math.sin(math.radians(self.turn))
        return c * x + s * y, c * y - s * x

    def centre(self):     # where the middle of the picture is on the sky
        dec = self.dec + self.view[1] * self.unit / 3600
        return self.ra - self.view[0] * self.unit / 3600 / math.cos(math.radians(dec)), dec


def load() -> list[Pair]:
    return [Pair(**{**p, "view": tuple(p["view"])}) for p in json.loads(PAIRS.read_text(encoding="utf-8"))]


def fetch(p: Pair, folder: Path) -> bytes:
    """The JPEG as it came, and for Hubble's picture the part shown."""
    ra, dec = p.centre()
    if p.layer == "hubble":
        url, name = HUBBLE[0], "heic1107a.jpg"
    else:
        url = LAYERS[p.layer].format(ra=ra, dec=dec, scale=2 * p.view[2] * p.unit / BIG, n=BIG)
        name = f"{p.title.replace(' ', '_')}_{p.layer}_{ra:.5f}_{dec:.5f}_{p.view[2] * p.unit:.2f}.jpg"
    f = folder / name
    if not f.exists():
        import httpx
        r = httpx.get(url, headers={"User-Agent": UA}, timeout=90, follow_redirects=True)
        r.raise_for_status()
        if r.content[:2] != b"\xff\xd8":
            raise ValueError(f"{p.title}: not a JPEG")
        folder.mkdir(parents=True, exist_ok=True)
        f.write_bytes(r.content)
        time.sleep(1)
    return f.read_bytes()


def clean(p: Pair, raw: bytes) -> bytes:
    """To the size of the screen, and the sky's own glow off, so it is as black as the model's."""
    from PIL import Image
    im = Image.open(io.BytesIO(raw)).convert("RGB")
    box = (0, 0, *im.size)
    if p.layer == "hubble":
        ra, dec = p.centre()
        x = im.width / 2 - (ra - HUBBLE[1]) * math.cos(math.radians(HUBBLE[2])) * 3600 / HUBBLE[3]
        y, half = im.height / 2 - (dec - HUBBLE[2]) * 3600 / HUBBLE[3], p.view[2] * p.unit / HUBBLE[3]
        box = (x - half, y - half, x + half, y + half)
    im = np.asarray(im.resize((SIZE, SIZE), Image.Resampling.BOX, box)).astype(np.float32)
    dark = im.mean(-1) <= np.quantile(im.mean(-1), 0.5)
    sky = im[dark].mean(0) + 5
    out = np.clip((im - sky) / (255 - sky), 0, 1)
    light = out.max(-1, keepdims=True)
    out = 255 * out * np.clip(light / 0.12, 0, 1) ** 0.6            # the grain of the darkest parts held down
    b = io.BytesIO()
    Image.fromarray((out + 0.5).astype(np.uint8)).save(b, "JPEG", quality=88, subsampling=2, optimize=True)
    return b.getvalue()


def first_step(p: Pair, path) -> int:
    """The run is shown from a little before the second galaxy comes into the picture."""
    x, y = p.sky(path[:, 0], path[:, 1])
    edge = p.view[2] + p.params.size[1]
    inside = (abs(x - p.view[0]) < edge) & (abs(y - p.view[1]) < edge)
    return max(0, int(np.argmax(inside)) - LEAD)


def bar(ly_px: float) -> int:
    """A round number of light years, 60 to 150 pixels long."""
    return max((n for e in (3, 4, 5, 6) for n in (10 ** e, 2 * 10 ** e, 5 * 10 ** e) if n / ly_px <= 150))


def font_lines():
    from PIL import Image, ImageDraw, ImageFont

    def rows(values, per):
        return "\n".join("  " + ",".join(str(v) for v in values[i:i + per]) + "," for i in range(0, len(values), per))
    text = ["// Made by companion/tools/galaxies_pack.py; do not edit.",
            "// The Inter typeface (SIL Open Font License 1.1), 4 bits a pixel, a row starting on a new byte.",
            "#pragma once", "#include <cstdint>", "namespace galaxies {",
            "struct Glyph {\n  uint16_t at;\n  uint8_t w, h;\n  int8_t x, y;\n  uint8_t step;\n};",
            f'static const char CHARS[] = "{FONT_CHARS}";']
    for name, size, weight in FONTS:
        font = ImageFont.truetype(str(FIRMWARE / f".esphome/font/Inter@{weight}@False@v1.ttf"), size)
        glyphs, data = [], []
        for ch in FONT_CHARS:
            x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")
            w, h = (max(0, x1 - x0), max(0, y1 - y0)) if ch != " " else (0, 0)
            im = Image.new("L", (w + 1, h or 1))
            ImageDraw.Draw(im).text((-x0, -y0), ch, fill=255, font=font, anchor="ls")
            a = (np.asarray(im)[:h, :w].astype(int) * 15 + 127) // 255
            step = round(font.getlength("0" if ch.isdigit() else ch))     # figures of one width don't jiggle
            x0 += round((step - font.getlength(ch)) / 2)
            glyphs.append(f"{{{len(data)},{w},{h},{x0 if w else 0},{y0 if w else 0},{step}}}")
            for r in a:
                r = list(r) + [0] * (w % 2)
                data += [int(r[i]) << 4 | int(r[i + 1]) for i in range(0, len(r), 2)]
        text += [f"static const uint8_t BITS_{name}[] = {{\n{rows(data, 32)}\n}};",
                 f"static const Glyph FONT_{name}[] = {{\n{rows(glyphs, 6)}\n}};"]
    return "\n".join([*text, "}  // namespace galaxies"]) + "\n"


def build(pairs: list[Pair], photo) -> tuple[bytes, str]:
    """The .bin and the header. photo: the JPEG for a pair."""
    blob = bytearray(np.stack([gm.PIECE_A, gm.PIECE_B], 1).astype("<f4").tobytes())

    def f(x):
        return f"{x:.6g}" + ("" if "." in f"{x:.6g}" or "e" in f"{x:.6g}" else ".0") + "f"
    lines = []
    for p in pairs:
        q = p.params
        path = gm.orbit(q, q.t0)
        at = len(blob)
        blob += path.astype("<f4").tobytes()
        pic = photo(p)
        where = len(blob)
        blob += pic + b"\0" * (-len(pic) % 16)
        px = SIZE / 2 / p.view[2]
        ly = p.kpc * 3261.56 / px
        long = bar(ly)
        near = int(np.argmin((path[:, :3] ** 2).sum(1)))
        mly = p.mpc * 3.26156
        mly = round(mly, -1 if mly >= 100 else 0)
        c, s = math.cos(math.radians(p.turn)), math.sin(math.radians(p.turn))
        cols = [f'"{p.title}", "{p.nick}", "{p.first}", "{p.second}"', str(CREDITS.get(p.layer, 0)), str(int(mly)),
                str(len(path) - 1), str(first_step(p, path)), str(near), str(at), str(where), str(len(pic)),
                *(f"{{{f(a)}, {f(b)}}}" for a, b in (q.mass, q.size, [math.radians(v) for v in q.phi],
                                                    [math.radians(v) for v in q.theta])),
                "{" + ", ".join(f(v) for v in gm.start_of(q, q.t0)[3:]) + "}",
                *(f(v) for v in (p.view[0], p.view[1], px, c, s, p.myr)), str(long), str(round(long / ly))]
        lines.append("    {" + ", ".join(cols) + "},")
    head = ["// Made by companion/tools/galaxies_pack.py; do not edit. The pairs: parameters from JSPAM, archive/data.txt",
            "// (https://github.com/jfwallin/JSPAM, Academic Free License 3.0; Copyright 2008 John Wallin, 2008 Anthony Holincheck,",
            "// 1987, 1989 Starchild Software), changed: computed into paths, scaled and turned to match the photographs.",
            "#pragma once", "#include <cstdint>", "namespace galaxies {",
            "struct Pair {", "  const char *title, *nick, *first, *second;",
            "  uint8_t from;                      // whose photograph: 0 Legacy Surveys, 1 SDSS, 2 Hubble",
            "  uint16_t mly;                      // distance, million light years",
            "  uint16_t steps, start, near;       // steps to today; the first one shown; the closest approach",
            "  uint32_t path, photo, photo_len;   // in galaxies.bin: {x, y, z, friction} for each step; a JPEG",
            "  float mass[2], size[2], phi[2], theta[2];",
            "  float vel[3];                      // how the second galaxy moves at the first step",
            "  float x, y, scale;                 // the middle of the screen in model units, pixels per unit",
            "  float turn_c, turn_s;              // from the model's frame to north up",
            "  float myr;                         // million years in a unit of time",
            "  int bar_ly, bar_px;                // the scale bar", "};",
            f"static const int NPAIR = {len(pairs)}, PIECES = {len(gm.PIECE_A)}, PIECE_LOW = {(127 + gm.LOW) << 5};  // the table of the pull",
            "static const Pair PAIRS[NPAIR] = {", *lines, "};", "}  // namespace galaxies"]
    return bytes(blob), "\n".join(head) + "\n"


def main():
    pairs = load()
    folder = LOGS / "galaxies" / "photos"
    blob, head = build(pairs, lambda p: clean(p, fetch(p, folder)))
    out = FIRMWARE / "galaxies"
    out.mkdir(exist_ok=True)
    (out / "galaxies.bin").write_bytes(blob)
    (FIRMWARE / "galaxies_data.h").write_text(head, encoding="utf-8", newline="\n")
    (FIRMWARE / "galaxies_font.h").write_text(font_lines(), encoding="utf-8", newline="\n")
    print(f"{len(pairs)} pairs, galaxies.bin {len(blob) / 1e6:.2f} MB")
    for p in pairs:
        print(f"{p.title:16} {p.mpc:5.0f} Mpc  unit {p.kpc:5.1f} kpc {p.myr:5.1f} Myr  runs {-p.params.t0 * p.myr:4.0f} Myr")


if __name__ == "__main__":
    main()
