"""Pictures of the Dungeon TV firmware (firmware/dungeontv.h) run on the PC with a real game.
First, from companion/:  uv run python -m sensecap.dungeontv --print --record ../logs/dungeontv/record.jsonl
(Ctrl+C after a minute or so), then:
  uv run python tools/dungeontv_preview.py OUTDIR [--record FILE] [shot ...]
--card FILE takes the details page from a file of lines instead of the made-up one below.
A shot is a number of seconds into the recording ("12.5"), or one of the names in SHOTS below.
  uv run python tools/dungeontv_preview.py --make-font     rewrites firmware/dungeontv_font.h (Inter, as ESPHome caches it)"""
import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, LOGS  # noqa: E402

GAMES = "\n".join(["L\t3\t1", "L\t0\tAda\tLevel 27 Minotaur Fighter\tRealm of Zot, floor 5\tcrawl.dcss.io\t1",
                   "L\t1\tGrace\tLevel 19 Deep Elf Conjurer\tVaults, floor 2\tcbro.berotato.org\t0",
                   "L\t2\tLinus\tLevel 11 Octopode Stalker\tDungeon, floor 9\tunderhound.eu\t0"])
# name -> (seconds of the recording to play first or None, steps)
SHOTS = {
    "waiting": (None, ["run 600"]),
    "offline": (None, [("msg", "Z\tGame servers unreachable"), "run 600"]),
    "list": (8, ["hold 240 200", ("msg", GAMES), "run 400"]),
    "card": (8, ["tap 240 200", ("msg", "@card"), "run 400"]),
    "died": (8, [("msg", "E\tDied\tSlain by an ogre (20 damage) on level 7 of the Dungeon.\t12"), "run 900"]),
    "paused": (8, [("msg", "N\t24"), "run 300"]),
    "nosignal": (8, ["run 40000"]),
}
CARD = "\n".join(["D\t13"] + [f"D\t{i}\t{a}\t{b}" for i, (a, b) in enumerate([
    ("Title", "Wrestler"), ("Level", "25, 5% to the next"), ("God", "Wu Jian  ******"), ("Weapon", "+9 war axe of speed"),
    ("Armour", 21), ("Evasion", 17), ("Shield", 21), ("Strength", 32), ("Intelligence", 8), ("Dexterity", 21),
    ("Gold", "2649"), ("Turn", "35,603"), ("Effects", "werewolf-form, full of bloodlust")])])

FONTS = [("BIG", 24, 700), ("MID", 17, 600), ("TEXT", 15, 500), ("SMALL", 13, 600)]
CHARS = "".join(map(chr, range(32, 127)))


def make_font():
    import numpy as np
    from PIL import Image, ImageDraw, ImageFont

    def rows(values, per):
        return "\n".join("  " + ",".join(str(v) for v in values[i:i + per]) + "," for i in range(0, len(values), per))
    out = ["// Made by: python tools/dungeontv_preview.py --make-font",
           "// The Inter typeface (SIL Open Font License 1.1), characters 32 to 126, 4 bits a pixel, a row starting on a new byte.",
           "#pragma once", "#include <cstdint>", "namespace dungeontv {",
           "struct Glyph {\n  uint16_t at;\n  uint8_t w, h;\n  int8_t x, y;\n  uint8_t step;\n};"]
    for name, size, weight in FONTS:
        font = ImageFont.truetype(str(FIRMWARE / f".esphome/font/Inter@{weight}@False@v1.ttf"), size)
        glyphs, data = [], []
        for ch in CHARS:
            x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")
            w, h = (max(0, x1 - x0), max(0, y1 - y0)) if ch != " " else (0, 0)
            im = Image.new("L", (w + 1, h or 1))
            ImageDraw.Draw(im).text((-x0, -y0), ch, fill=255, font=font, anchor="ls")
            a = (np.asarray(im)[:h, :w].astype(int) * 15 + 127) // 255
            step = round(font.getlength("0" if ch.isdigit() else ch))  # figures of one width don't jiggle
            if ch == " " and size < 14:
                step += 1  # words run together at this size otherwise
            x0 += round((step - font.getlength(ch)) / 2)
            glyphs.append(f"{{{len(data)},{w},{h},{x0 if ch != ' ' else 0},{y0 if ch != ' ' else 0},{step}}}")
            for r in a:
                r = list(r) + [0] * (w % 2)
                data += [int(r[i]) << 4 | int(r[i + 1]) for i in range(0, len(r), 2)]
        out.append(f"static const uint8_t BITS_{name}[] = {{\n{rows(data, 32)}\n}};")
        out.append(f"static const Glyph FONT_{name}[] = {{\n{rows(glyphs, 6)}\n}};")
        print(f"{name}: {len(data)} bytes")
    out.append("}  // namespace dungeontv")
    (FIRMWARE / "dungeontv_font.h").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")


def main():
    args, record = sys.argv[1:], LOGS / "dungeontv" / "record.jsonl"
    if "--make-font" in args:
        return make_font()
    if "--record" in args:
        i = args.index("--record")
        record, args = Path(args[i + 1]), args[:i] + args[i + 2:]
    card = CARD
    if "--card" in args:
        i = args.index("--card")
        card, args = Path(args[i + 1]).read_text(encoding="utf-8"), args[:i] + args[i + 2:]
    out = Path(args[0])
    out.mkdir(parents=True, exist_ok=True)
    played = [json.loads(ln) for ln in record.read_text(encoding="utf-8").splitlines()]
    start = played[0][0]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        exe = fw_sim.compile_sim(work, FIRMWARE, "dungeontv.h", "dungeontv", frame_ms=33, report=True)

        def message(text: str) -> str:
            p = work / f"m{len(list(work.glob('m*.txt')))}.txt"
            p.write_text(card if text == "@card" else text, encoding="utf-8", newline="\n")
            return f"msg {p}"
        for shot in args[1:] or list(SHOTS):
            seconds, steps = SHOTS.get(shot) or (float(shot), [])
            lines, at = ["run 300"], 0.0
            for t, text in played if seconds is not None else []:
                t -= start
                if t > seconds:
                    break
                if t - at > 0.033:
                    lines.append(f"run {(t - at) * 1000:.0f}")
                    at = t
                lines.append(message(text))
            if seconds is not None:
                lines.append(f"run {max(0.0, seconds - at) * 1000:.0f}")
            lines += [message(s[1]) if isinstance(s, tuple) else s for s in steps]
            text = fw_sim.run_script(exe, work, [*lines, f"snap {work / 'p.raw'}", "report"])
            fw_sim.to_png(work / "p.raw", out / f"{shot}.png")
            print(shot, text.strip())


if __name__ == "__main__":
    main()
