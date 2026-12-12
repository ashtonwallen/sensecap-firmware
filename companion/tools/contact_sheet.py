"""A contact sheet of a picture companion's saved previews (logs/previews/<id>/<id>_<slot>.png), for looking over a
whole set at once. Run: uv run python tools/contact_sheet.py <id> [--cols 12] [--scale 0.25]"""
import argparse
import re
import sys
from pathlib import Path

from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sensecap import LOGS  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("id")
    ap.add_argument("--cols", type=int, default=12)
    ap.add_argument("--scale", type=float, default=0.25)
    ap.add_argument("--first", type=int, default=0)
    ap.add_argument("--count", type=int, default=999)
    a = ap.parse_args()
    d = LOGS / "previews" / a.id
    files = sorted(d.glob(f"{a.id}_*.png"), key=lambda p: int(re.search(r"_(\d+)\.png$", p.name).group(1)))
    files = [f for f in files if a.first <= int(re.search(r"_(\d+)\.png$", f.name).group(1)) < a.first + a.count]
    w, h = round(480 * a.scale), round(448 * a.scale)
    rows = (len(files) + a.cols - 1) // a.cols
    sheet = Image.new("RGB", (a.cols * w, rows * (h + 12)), (40, 40, 40))
    dr = ImageDraw.Draw(sheet)
    for k, f in enumerate(files):
        x, y = (k % a.cols) * w, (k // a.cols) * (h + 12)
        sheet.paste(Image.open(f).resize((w, h)), (x, y + 12))
        dr.text((x + 2, y), f.stem.split("_")[-1], fill=(255, 255, 255))
    out = d / "contact.png"
    sheet.save(out)
    print("wrote", out)


if __name__ == "__main__":
    main()
