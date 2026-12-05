"""Feeds the Snowflakes firmware (snowflakes.yaml) through the shared picture relay (picrelay.py): Wilson A. Bentley's
photomicrographs of single snow crystals, made at his farm in Jericho, Vermont, one at a time on black.

  Flakes     a fixed list below (FLAKES): the Bentley prints held by the Smithsonian Institution Archives, Record
             Unit 31 (Bentley sent prints to the Smithsonian in 1903). Their records are CC0 in Smithsonian Open
             Access and the prints are marked "No Copyright - United States". The list was read from the Open
             Access API on 2026-12-05 (search "Bentley snowflake", 60 records) and checked by eye: the drawing of
             No. 122B, the models of No. 580, the many-crystal prints of Nos. 1232 and 777, and No. 122A (a grey
             crystal on a torn mount that can't be cut out cleanly) are left out, 55 remain. The API needs a key, so the list is kept here and nothing but the pictures is fetched.
  Pictures   ids.si.edu/ids/deliveryService?id=SIA-<image no.>&max=1200, downloaded once and kept for good under
             logs/pictures/snowflakes/. Requests go out at most one a second.
  Snow       Open-Meteo's current weather for Portland, Maine (43.66 N, 70.26 W), asked every 15 minutes. While
             it snows (snowfall above zero or a snow weather code) each card gets the line SNOWING IN PORTLAND, and
             the firmware reads that line to move on every 3 minutes instead of every 15.

Each print (3.5 x 3 inches) shows the crystal on a dark mask (a disc or hexagon made around it on the
negative) on pale mount paper. isolate() finds the mask, blacks out everything outside it, sets the mask's tone as
black and the crystal's brightest parts as white, and centres the crystal in a square crop, so the screen shows one
flake on black.

Run: uv run python -m sensecap.snowflakes [--host sensecap-snowflakes.local] [--print] [--once [--save DIR]]
"""
from __future__ import annotations

import asyncio
import time

import httpx
import numpy as np
from PIL import Image
from scipy import ndimage

from . import picrelay
from .picrelay import Fetcher, Shot, Source

IDS = "https://ids.si.edu/ids/deliveryService"
METEO = "https://api.open-meteo.com/v1/forecast"
PORTLAND = (43.66, -70.26)
KEEP = 10 ** 9            # a scan never changes
GAP = 1.0                 # seconds between requests that go to the network
SNOW_CODES = {71, 73, 75, 77, 85, 86}
SNOWING = "SNOWING IN PORTLAND"

# Groups in picker order: key, name, colour. The Smithsonian's own words for the crystal kinds.
GROUPS = [
    ("stellar", "STELLAR", 0xBFD8F0),
    ("lamellar", "LAMELLAR", 0x8FB8D8),
    ("tabular", "TABULAR + GRANULAR", 0x6F8FB0),
]

# Bentley number, kind as the Smithsonian titles it ("" when the title gives none), SIA image number, and whether
# the record calls it an albumen print.
FLAKES: list[tuple] = [
    ("591", "Dendrite Star", "SIA2008-1395", True),
    ("1095", "Fernlike Stellar", "SIA2013-09119", False),
    ("542A", "Fernlike Stellar", "SIA2013-09117", False),
    ("842", "Fernlike Stellar", "SIA2013-09114", False),
    ("920", "Fernlike Stellar", "SIA2013-09128", True),
    ("342", "", "SIA2008-1394", True),
    ("10", "Stellar", "SIA2013-09167", True),
    ("1018", "Stellar", "SIA2013-09154", False),
    ("1055", "Stellar", "SIA2013-09140", False),
    ("1083", "Stellar", "SIA2013-09125", False),
    ("1093", "Stellar", "SIA2013-09116", False),
    ("1099", "Stellar", "SIA2013-09138", False),
    ("1135", "Stellar", "SIA2013-09144", False),
    ("1152", "Stellar", "SIA2013-09131", True),
    ("1205", "Stellar", "SIA2013-09168", True),
    ("1206", "Stellar", "SIA2013-09170", True),
    ("134", "Stellar", "SIA2013-09143", False),
    ("172", "Stellar", "SIA2013-09141", False),
    ("304", "Stellar", "SIA2013-09150", False),
    ("332", "Stellar", "SIA2013-09132", True),
    ("360", "Stellar", "SIA2013-09122", False),
    ("382", "Stellar", "SIA2013-09157", False),
    ("385", "Stellar", "SIA2013-09148", False),
    ("562", "Stellar", "SIA2013-09169", True),
    ("579A", "Stellar", "SIA2013-09136", True),
    ("586", "Stellar", "SIA2013-09118", False),
    ("815", "Stellar", "SIA2013-09124", False),
    ("826", "Stellar", "SIA2013-09158", False),
    ("890", "Stellar", "SIA2013-09145", False),
    ("976", "Stellar", "SIA2013-09135", True),
    ("990", "Stellar", "SIA2013-09130", True),
    ("1208", "Lamellar", "SIA2013-09121", False),
    ("181", "Lamellar", "SIA2013-09162", False),
    ("188", "Lamellar", "SIA2013-09146", False),
    ("200", "Lamellar", "SIA2013-09161", False),
    ("234", "Lamellar", "SIA2013-09134", True),
    ("263", "Lamellar", "SIA2013-09164", False),
    ("350", "Lamellar", "SIA2013-09156", False),
    ("375", "Lamellar", "SIA2013-09160", False),
    ("460", "Lamellar", "SIA2013-09152", False),
    ("555", "Lamellar", "SIA2013-09120", False),
    ("570", "Lamellar", "SIA2013-09165", False),
    ("623", "Lamellar", "SIA2013-09149", False),
    ("80", "Lamellar", "SIA2013-09171", True),
    ("801", "Lamellar", "SIA2013-09142", False),
    ("951", "Lamellar", "SIA2013-09126", True),
    ("1081", "Tabular", "SIA2013-09137", False),
    ("1209", "Tabular", "SIA2013-09133", False),
    ("1224", "Tabular", "SIA2013-09155", False),
    ("1225", "Tabular", "SIA2013-09166", True),
    ("173", "Tabular", "SIA2013-09163", False),
    ("349", "Tabular", "SIA2013-09129", True),
    ("482", "Tabular", "SIA2013-09127", True),
    ("948", "Tabular", "SIA2013-09115", False),
    ("807", "Granular", "SIA2013-09153", False),
]

ABOUT = {
    "Stellar": "Six arms grown out from a small hexagonal centre. Branching stars like this grow in moist air at "
               "about -15 C (5 F); the marks along each arm show where it grew faster or slower as it fell.",
    "Fernlike Stellar": "A fernlike star: arms crowded with side branches, the largest and most delicate kind of "
                        "snow crystal. They grow in very moist air at about -15 C (5 F).",
    "Dendrite Star": "A dendrite star: six arms that branch again and again, like a tree. They grow in very moist "
                     "air at about -15 C (5 F).",
    "": "A flat hexagonal centre with six arms grown out from its corners: the crystal began as a plate, then "
        "moved into moister air where arms grew.",
    "Lamellar": "Lamellar means plate-like: a thin, flat crystal. The ridges and lines inside the plate mark "
                "where it grew at different speeds as it fell.",
    "Tabular": "A tabular crystal: a thick hexagonal plate. Plates grow in drier air than branching stars; the "
               "lines inside show the steps of its growth.",
    "Granular": "A granular crystal: a plate covered in rime, small droplets of cloud water that froze onto it as "
                "it fell.",
}


def group_of_kind(kind: str) -> str:
    k = kind.lower()
    if k in ("lamellar",):
        return "lamellar"
    if k in ("tabular", "granular"):
        return "tabular"
    return "stellar"


# ---- the print ------------------------------------------------------------------------------------------------
def isolate(im: Image.Image, pad: float = 0.1) -> Image.Image:
    """The crystal alone on black, centred in a square. The dark mask around the crystal is the largest dark
    region; its convex hull is the window (masks are discs or hexagons, and a crystal's arm that touches the edge
    doesn't break it). Outside the window is mount paper and pencil numbers: made black. The mask's own tone becomes
    black and the crystal's bright parts white; the crop is a square around the crystal with `pad` to spare."""
    g = np.asarray(im.convert("L"), dtype=np.float32) / 255.0
    h, w = g.shape
    small = max(1, round(max(h, w) / 300))
    gs = g[::small, ::small]
    thr = min(0.45, float(np.percentile(gs, 30)) + 0.12)
    dark = ndimage.binary_opening(gs < thr, iterations=2)
    m = max(2, round(min(gs.shape) * 0.04))   # the scanner's dark surround is not the mask
    dark[:m], dark[-m:], dark[:, :m], dark[:, -m:] = False, False, False, False
    lab, n = ndimage.label(dark)
    if n:
        sizes = ndimage.sum(dark, lab, range(1, n + 1))
        mask = lab == (int(np.argmax(sizes)) + 1)
        window = _hull(mask)
    else:
        window = np.ones_like(gs, dtype=bool)
    if window.mean() < 0.15:          # no clear mask: keep the whole print
        window = np.ones_like(gs, dtype=bool)
    win = np.asarray(Image.fromarray(window.astype(np.uint8) * 255).resize((w, h), Image.NEAREST)) > 127
    win = ndimage.binary_erosion(win, iterations=max(2, round(min(h, w) * 0.006)))   # off the mask's soft edge
    inside = g[win]
    black = float(np.percentile(inside, 35)) if inside.size else 0.0
    bright = win & (g > black + 0.12)
    bright = ndimage.binary_opening(bright, iterations=1)
    lab, n = ndimage.label(bright)
    mount = np.zeros_like(bright)
    if n:
        sizes = ndimage.sum(bright, lab, range(1, n + 1))
        ok = sizes >= max(40, sizes.max() * 0.02)
        # Mount paper that the window still takes in (where a disc runs off the print's edge): bright pieces
        # that touch the window's edge. The crystal is the largest piece that doesn't (or, when every piece
        # does, the largest one), and is always kept.
        rim = win & ~ndimage.binary_erosion(win, iterations=3)
        touching = np.zeros(n + 1, dtype=bool)
        touching[np.unique(lab[rim & bright])] = True
        touching[0] = False
        inner = np.where(touching[1:], 0, sizes)
        crystal = int(np.argmax(inner if inner.max() >= sizes.max() * 0.1 else sizes)) + 1
        touching[crystal] = False
        mount = ndimage.binary_dilation(touching[lab], iterations=3)
        ok &= ~touching[1:]
        keep = np.isin(lab, 1 + np.flatnonzero(ok))
    else:
        keep = bright
    ys, xs = np.nonzero(keep if keep.any() else win)
    white = float(np.percentile(g[keep], 99.3)) if keep.any() else 1.0
    out = np.clip((g - black) / max(0.1, white - black), 0, 1) ** 1.1
    out[~win | mount] = 0.0
    cy, cx = (ys.min() + ys.max()) / 2, (xs.min() + xs.max()) / 2
    side = max(ys.max() - ys.min(), xs.max() - xs.min()) * (1 + 2 * pad)
    side = max(side, 64)
    canvas = Image.new("L", (round(side), round(side)), 0)
    x0, y0 = round(cx - side / 2), round(cy - side / 2)
    canvas.paste(Image.fromarray((out * 255).astype(np.uint8)).crop((x0, y0, x0 + round(side), y0 + round(side))),
                 (0, 0))
    # A crop past the scan's edge comes back black from PIL already. A faint cool white suits snow.
    a = np.asarray(canvas, dtype=np.float32) / 255.0
    rgb = np.stack([a * 0.93, a * 0.96, a * 1.0], axis=2)
    return Image.fromarray((rgb * 255).round().astype(np.uint8))


def _hull(mask: np.ndarray) -> np.ndarray:
    """Convex hull of a boolean mask, as a mask (row-wise fill between the hull's edges)."""
    ys, xs = np.nonzero(mask)
    if len(xs) < 3:
        return mask
    pts = sorted(set(zip(xs.tolist(), ys.tolist())))

    def cross(o, a, b):
        return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])

    lower, upper = [], []
    for p in pts:
        while len(lower) >= 2 and cross(lower[-2], lower[-1], p) <= 0:
            lower.pop()
        lower.append(p)
    for p in reversed(pts):
        while len(upper) >= 2 and cross(upper[-2], upper[-1], p) <= 0:
            upper.pop()
        upper.append(p)
    hull = lower[:-1] + upper[:-1]
    from PIL import ImageDraw
    img = Image.new("L", (mask.shape[1], mask.shape[0]), 0)
    ImageDraw.Draw(img).polygon([(x, y) for x, y in hull], fill=255)
    return np.asarray(img) > 0


# ---- the weather ----------------------------------------------------------------------------------------------
def snowing(cur: dict) -> bool:
    """Open-Meteo's "current" block: snow falling now (any snowfall, or a snow weather code)."""
    try:
        if float(cur.get("snowfall") or 0) > 0:
            return True
    except (TypeError, ValueError):
        pass
    try:
        return int(cur.get("weather_code")) in SNOW_CODES
    except (TypeError, ValueError):
        return False


# ---- the source ---------------------------------------------------------------------------------------------------
class Snowflakes(Source):
    name = "snowflakes"
    title = "SNOWFLAKES"

    def __init__(self, flakes=None):
        fl = list(FLAKES if flakes is None else flakes)
        order = {k: n for n, (k, _, _) in enumerate(GROUPS)}
        fl.sort(key=lambda x: order[group_of_kind(x[1])])     # stable: list order inside a group
        self.flakes = fl
        self.slots = [f"no{x[0]}" for x in fl]
        self.groups, first = [], 0
        for k, name, colour in GROUPS:
            n = sum(group_of_kind(x[1]) == k for x in fl)
            if n:
                self.groups.append((name, colour, first, n))
                first += n
        self.group_of = [next(gi for gi, (_, _, f, n) in enumerate(self.groups) if f <= i < f + n)
                         for i in range(len(fl))]
        self.snow = False
        self.snow_at = 0.0
        self.lock = asyncio.Lock()
        self.last_net = 0.0

    def interval(self, i, on_screen):
        return 7 * 86400

    def _ring(self, cur):
        _, _, first, n = self.groups[self.group_of[cur]]
        out = [cur]
        for d in range(1, n):
            for j in (first + (cur - first + d) % n, first + (cur - first - d) % n):
                if j not in out:
                    out.append(j)
        return out

    def order(self, cur):
        # The firmware moves on by itself to the next flake in list order (across groups); swipes stay inside
        # the group. Hold the next in list order and the group's neighbours.
        ring = self._ring(cur)
        nxt = (cur + 1) % len(self.slots)
        return [cur, nxt] + [j for j in ring[1:] if j != nxt] + [j for j in range(len(self.slots))
                                                                    if j not in ring and j != nxt]

    def on_view(self, cur):
        return self.order(cur)[1:3]

    def card_subs(self, i):
        return [SNOWING] if self.snow else []

    async def tick(self, f: Fetcher):
        if time.time() - self.snow_at < 900:
            return
        self.snow_at = time.time()
        try:
            d = await self._net(f, METEO, 840, "json", latitude=str(PORTLAND[0]), longitude=str(PORTLAND[1]),
                                current="snowfall,weather_code", timezone="UTC")
            was, self.snow = self.snow, snowing(d.get("current") or {})
            if was != self.snow:
                picrelay.log.info("snow in Portland: %s", "yes" if self.snow else "no")
        except Exception as exc:
            picrelay.log.info("weather: %s", exc)

    async def _net(self, f: Fetcher, url: str, max_age: float, kind: str, **params):
        """At most one request a second when it goes to the network (a cached answer costs nothing)."""
        full = str(httpx.URL(url, params=params)) if params else url
        body_p, meta_p = f._paths(full)
        fresh = body_p.exists() and meta_p.exists() and time.time() - body_p.stat().st_mtime < max_age
        if not fresh:
            async with self.lock:
                wait = self.last_net + GAP - time.time()
                if wait > 0:
                    await asyncio.sleep(wait)
                self.last_net = time.time()
                return await self._call(f, url, max_age, kind, **params)
        return await self._call(f, url, max_age, kind, **params)

    @staticmethod
    async def _call(f, url, max_age, kind, **params):
        if kind == "json":
            return await f.json(url, max_age, **params)
        return (await f.image(url, max_age, **params))[0]

    async def fetch(self, f: Fetcher, i: int):
        if not self.snow_at:
            await self.tick(f)
        x = self.flakes[i]
        im = await self._net(f, IDS, KEEP, "image", id=f"SIA-{x[2]}", max="1200")
        return make_shot(x, isolate(im))


def make_shot(x: tuple, im: Image.Image) -> Shot:
    """The card: SNOWFLAKE NO. n, the Smithsonian's kind, Bentley and Jericho, the date the archive gives, a few
    sentences on the kind, and the archive's image number."""
    no, kind, img = x[0], x[1], x[2]
    albumen = x[3] if len(x) > 3 else False
    short = {"Fernlike Stellar": "FERNLIKE", "Dendrite Star": "DENDRITE"}.get(kind, kind.upper() or "SNOWFLAKE")
    subs = [kind.upper(), "WILSON A. BENTLEY, JERICHO, VERMONT", "CIRCA 1890" + (", ALBUMEN PRINT" if albumen else "")]
    body = ABOUT.get(kind, ABOUT[""]) + " Bentley sent prints like this one to the Smithsonian in 1903."
    return Shot(im, f"{img}:v1", f"{short} NO. {no}", "C. 1890", taken=0, style="P",
                title=f"SNOWFLAKE NO. {no}", subs=[t for t in subs if t], body=body,
                credit=f"SMITHSONIAN INSTITUTION ARCHIVES, RU 31, {img}. NO COPYRIGHT (US)",
                age_line=False, max_crop=0.0)


def main():
    picrelay.run_main(Snowflakes())


if __name__ == "__main__":
    main()
