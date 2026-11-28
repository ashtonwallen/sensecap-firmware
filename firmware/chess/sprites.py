"""Draws the Chess firmware's pixel-art pieces as PNGs next to this file.

16x16 masks, scaled 3x (48 px, board squares) and 2x (32 px, captured material) with no smoothing.
Run from companion/: uv run python ../firmware/chess/sprites.py
"""
from pathlib import Path

from PIL import Image

HERE = Path(__file__).resolve().parent

PIECES = {
    "p": [
        "................",
        "................",
        "......####......",
        ".....#oooo#.....",
        "....#oooooo#....",
        "....#oooooo#....",
        ".....#oooo#.....",
        "....##oooo##....",
        "....#oooooo#....",
        ".....##oo##.....",
        "......#oo#......",
        ".....#oooo#.....",
        "....#oooooo#....",
        "...#oooooooo#...",
        "...##########...",
        "................",
    ],
    "r": [
        "................",
        "..###.####.###..",
        "..#o#.#oo#.#o#..",
        "..#o###oo###o#..",
        "..#oooooooooo#..",
        "...##########...",
        "....#oooooo#....",
        "....#oooooo#....",
        "....#oooooo#....",
        "....#oooooo#....",
        "....#oooooo#....",
        "...##########...",
        "..#oooooooooo#..",
        "..#oooooooooo#..",
        "..############..",
        "................",
    ],
    "n": [
        "................",
        "......#.#.......",
        ".....#o#o##.....",
        "....#oooooo#....",
        "...#oo#ooooo#...",
        "..#oooooooooo#..",
        ".#ooooooooooo#..",
        ".#oo##ooooooo#..",
        "..##..#oooooo#..",
        "......#oooooo#..",
        ".....#ooooooo#..",
        "....#oooooooo#..",
        "....#oooooooo#..",
        "...#oooooooooo#.",
        "...############.",
        "................",
    ],
    "b": [
        "................",
        ".......##.......",
        "......#oo#......",
        ".......##.......",
        "......#oo#......",
        ".....#oo#o#.....",
        "....#oo#ooo#....",
        "....#o#oooo#....",
        "....#oooooo#....",
        ".....#oooo#.....",
        "......#oo#......",
        ".....######.....",
        "....#oooooo#....",
        "...#oooooooo#...",
        "...##########...",
        "................",
    ],
    "q": [
        "................",
        ".##....##....##.",
        ".##....##....##.",
        "..#o#.#oo#.#o#..",
        "..#oo#oooo#oo#..",
        "..#oooooooooo#..",
        "...#oooooooo#...",
        "...##########...",
        "....#oooooo#....",
        ".....#oooo#.....",
        ".....#oooo#.....",
        "....##oooo##....",
        "...#oooooooo#...",
        "..#oooooooooo#..",
        "..############..",
        "................",
    ],
    "k": [
        "................",
        ".......##.......",
        ".....##oo##.....",
        ".....#oooo#.....",
        ".....##oo##.....",
        "...####oo####...",
        "..#oooooooooo#..",
        "..#oooooooooo#..",
        "...#oooooooo#...",
        "....#oooooo#....",
        "....########....",
        "....#oooooo#....",
        "...#oooooooo#...",
        "..#oooooooooo#..",
        "..############..",
        "................",
    ],
}

# outline, fill, shade (fill next to the right/bottom outline), light (fill next to the left/top outline)
COLORS = {
    "w": ((24, 22, 20), (244, 240, 230), (196, 188, 172), (255, 255, 255)),
    "b": ((10, 10, 12), (58, 56, 62), (36, 35, 40), (104, 102, 112)),
}


def sprite(mask: list[str], side: str) -> Image.Image:
    assert len(mask) == 16 and all(len(r) == 16 for r in mask), mask
    outline, fill, shade, light = COLORS[side]
    img = Image.new("RGBA", (16, 16), (0, 0, 0, 0))

    def at(x, y):
        return mask[y][x] if 0 <= x < 16 and 0 <= y < 16 else "."

    for y in range(16):
        for x in range(16):
            c = mask[y][x]
            if c == "#":
                img.putpixel((x, y), outline + (255,))
            elif c == "o":
                col = fill
                if at(x + 1, y) == "#" or at(x, y + 1) == "#":
                    col = shade
                elif at(x - 1, y) == "#" and at(x, y - 1) == "#":
                    col = light
                img.putpixel((x, y), col + (255,))
    return img


def main():
    for side in "wb":
        for kind, mask in PIECES.items():
            s = sprite(mask, side)
            s.resize((48, 48), Image.NEAREST).save(HERE / f"{side}{kind}.png")
            if kind != "k":
                s.resize((32, 32), Image.NEAREST).save(HERE / f"{side}{kind}_s.png")
    print("wrote", len(list(HERE.glob("*.png"))), "pngs to", HERE)


if __name__ == "__main__":
    main()
