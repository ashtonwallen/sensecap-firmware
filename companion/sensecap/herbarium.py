"""Feeds the Herbarium firmware (herbarium.yaml) through the shared picture relay (picrelay.py): pressed-plant
specimen sheets collected in Maine before 1911, one sheet at a time on cream paper, in groups by kind of plant.

  Source     GBIF's occurrence search (api.gbif.org/v1/occurrence/search): preserved specimens with images,
             stateProvince Maine, collected 1800-1910, record licence CC0 or CC BY 4.0. A record is used only when
             it really is from Maine: the state field says Maine, its coordinates (when it has them) fall inside
             Maine, GBIF's own place lookup (GADM) agrees, and the locality text doesn't name another state or
             province instead. An image with a licence of its own must be CC0, CC BY, or a public-domain statement
             (Harvard's); anything with NC, ND, SA or "all rights" is left out. Each card keeps the rights holder and
             the licence.
  Images     GBIF's image cache, 1200 px tall (api.gbif.org/v1/image/cache/x1200/occurrence/<id>/media/<md5 of the
             image URL>), so the herbaria's 10-20 MB originals are never downloaded. Each is kept for good under
             logs/pictures/herbarium/.
  Names      the common name from iNaturalist's taxa search (preferred English name of the exact species), the
             scientific name from GBIF. Kept for a month.
  Groups     WILDFLOWERS, ORCHIDS + LILIES, TREES + SHRUBS, FERNS (with clubmosses), GRASSES + SEDGES and SEAWEEDS (by
             family, class or phylum), PER_GROUP sheets each: one per species, spread over collectors, in a fixed
             order (a hash of the GBIF id), so the same sheets come back after a restart. Mosses are left out: their
             sheets are folded paper packets with nothing of the plant to see.
  Requests   the group lists (one page of 200 records for each of four eras) and taxon keys once a month, each
             image once. At most one request a second.

Each sheet is found in its photograph (the herbaria photograph sheets on black, or on white with a grey ruler and
colour chart beside them), cut out with a little paper around the plant and its label, and laid on a cream
background with a thin edge and shadow. A sheet where the plant covers almost nothing (a scrap of seaweed in a
corner, a packet) is skipped for the next one.

Run: uv run python -m sensecap.herbarium [--host sensecap-herbarium.local] [--print] [--once [--save DIR]]
"""
from __future__ import annotations

import asyncio
import hashlib
import re
import time

import httpx
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from scipy import ndimage

from . import picrelay
from .common import clean
from .picrelay import Fetcher, Shot, Source

GBIF = "https://api.gbif.org/v1"
INAT = "https://api.inaturalist.org/v1/taxa"
LIST_AGE = 30 * 86400
KEEP = 10 ** 9
GAP = 1.0
PER_GROUP = 14
PAGE = 200
ERAS = ["1800,1880", "1881,1895", "1896,1905", "1906,1910"]
PAPER = (236, 228, 208)          # the cream around a sheet
CANVAS = (960, 896)              # twice the picture area; picrelay scales it down in linear light
MONTHS = ["JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"]

# Groups in picker order: key, name, colour, (rank, names) of the taxa whose records are read for it ("RANK:name"
# for one of another rank).
GROUPS = [
    ("flowers", "WILDFLOWERS", 0xE0A040, ("FAMILY", [
        "Asteraceae", "Ranunculaceae", "Violaceae", "Lamiaceae", "Fabaceae", "Gentianaceae", "Campanulaceae",
        "Primulaceae", "Onagraceae", "Droseraceae", "Sarraceniaceae", "Nymphaeaceae", "Geraniaceae", "Polygalaceae",
        "Plantaginaceae", "Brassicaceae", "Apiaceae", "Boraginaceae", "Hypericaceae", "Caryophyllaceae",
        "Iridaceae", "Orobanchaceae", "Lentibulariaceae", "Linnaeaceae", "Rosaceae", "Saxifragaceae"])),
    ("orchids", "ORCHIDS + LILIES", 0xD070A8, ("FAMILY", [
        "Orchidaceae", "Liliaceae", "Melanthiaceae", "Asparagaceae", "Araceae", "Pontederiaceae"])),
    ("trees", "TREES + SHRUBS", 0x6E9A50, ("FAMILY", [
        "Pinaceae", "Cupressaceae", "Taxaceae", "Betulaceae", "Fagaceae", "Sapindaceae", "Salicaceae", "Oleaceae",
        "Ulmaceae", "Juglandaceae", "Ericaceae", "Myricaceae", "Viburnaceae", "Adoxaceae", "Cornaceae",
        "Aquifoliaceae", "Rhamnaceae", "Caprifoliaceae"])),
    ("ferns", "FERNS", 0x4FA070, ("CLASS", ["Polypodiopsida", "Lycopodiopsida"])),
    ("grasses", "GRASSES + SEDGES", 0xB8B070, ("FAMILY", ["Poaceae", "Cyperaceae", "Juncaceae", "Typhaceae"])),
    ("seaweeds", "SEAWEEDS", 0xB05050, ("PHYLUM", ["Rhodophyta", "Chlorophyta", "CLASS:Phaeophyceae"])),
]

HERBARIA = {
    "NEBC": "NEW ENGLAND BOTANICAL CLUB", "GH": "GRAY HERBARIUM, HARVARD", "A": "ARNOLD ARBORETUM, HARVARD",
    "FH": "FARLOW HERBARIUM, HARVARD", "AMES": "AMES ORCHID HERBARIUM, HARVARD",
    "UNIVERSITY OF NEW HAMPSHIRE": "HODGDON HERBARIUM, UNH", "NHA": "HODGDON HERBARIUM, UNH",
    "US": "US NATIONAL HERBARIUM", "NY": "NEW YORK BOTANICAL GARDEN", "VT": "PRINGLE HERBARIUM, UVM",
    "MO": "MISSOURI BOTANICAL GARDEN", "YPM": "YALE PEABODY MUSEUM", "YU": "YALE PEABODY MUSEUM",
    "PH": "ACADEMY OF NATURAL SCIENCES", "MAINE": "UNIVERSITY OF MAINE HERBARIUM",
    "BRU": "BROWN UNIVERSITY HERBARIUM", "CONN": "UNIVERSITY OF CONNECTICUT", "MASS": "UMASS AMHERST HERBARIUM",
    "F": "FIELD MUSEUM", "MICH": "UNIVERSITY OF MICHIGAN HERBARIUM", "MIN": "UNIVERSITY OF MINNESOTA",
    "WIS": "WISCONSIN STATE HERBARIUM", "CM": "CARNEGIE MUSEUM", "BH": "BAILEY HORTORIUM, CORNELL",
    "DUKE": "DUKE UNIVERSITY HERBARIUM", "MU": "MIAMI UNIVERSITY", "OS": "OHIO STATE UNIVERSITY",
    "SMU": "SMU HERBARIUM", "CAS": "CALIFORNIA ACADEMY OF SCIENCES", "SD": "SAN DIEGO NATURAL HISTORY MUSEUM",
    "MNHN": "MUSEUM NATIONAL D'HISTOIRE NATURELLE", "DAO": "AGRICULTURE CANADA, OTTAWA", "MT": "MARIE-VICTORIN HERBARIUM",
    "BKL": "BROOKLYN BOTANIC GARDEN", "ILL": "UNIVERSITY OF ILLINOIS", "MSC": "MICHIGAN STATE UNIVERSITY",
}

# Maine's box, a little generous (Kittery 43.08 N, Madawaska 47.46 N, Lubec 66.95 W, the NH line 71.08 W).
MAINE_BOX = (42.9, 47.5, -71.2, -66.85)
ELSEWHERE = re.compile(r"\b(New Hampshire|N\.\s?H\.|Massachusetts|Mass\.|Vermont|Vt\.|New Brunswick|N\.\s?B\.|"
                       r"Quebec|Nova Scotia|N\.\s?S\.|Connecticut|Rhode Island|New York|Ontario|Newfoundland|"
                       r"Labrador|Prince Edward)\b", re.I)
BAD_LICENCE = re.compile(r"(by-nc|by-sa|by-nd|\bnc\b|noncommercial|non-commercial|all rights|copyright|"
                         r"\(c\)|©)", re.I)


# ---- records (no network) -----------------------------------------------------------------------------------------
def in_maine(r: dict) -> bool:
    """The record's place is Maine by every field that says anything about it."""
    if (r.get("stateProvince") or "").strip().lower() not in ("maine", "me"):
        return False
    if r.get("countryCode") not in (None, "US"):
        return False
    lat, lon = r.get("decimalLatitude"), r.get("decimalLongitude")
    if lat is not None and lon is not None:
        if not (MAINE_BOX[0] <= lat <= MAINE_BOX[1] and MAINE_BOX[2] <= lon <= MAINE_BOX[3]):
            return False
        g1 = (((r.get("gadm") or {}).get("level1") or {}).get("name") or "")
        if g1 and g1 != "Maine":
            return False
    issues = set(r.get("issues") or [])
    if issues & {"COUNTRY_COORDINATE_MISMATCH", "PRESUMED_SWAPPED_COORDINATE", "PRESUMED_NEGATED_LONGITUDE"}:
        return False
    loc = " ".join(str(r.get(k) or "") for k in ("locality", "verbatimLocality", "county", "municipality"))
    m = ELSEWHERE.search(loc)
    if m and not re.search(r"\bMaine\b|\bMe\.", loc):
        return False
    return True


def licence_name(url: str) -> str:
    u = (url or "").lower()
    if "zero" in u or "cc0" in u:
        return "CC0"
    if "public-domain" in u or "publicdomain/mark" in u:
        return "PUBLIC DOMAIN"
    m = re.search(r"licenses/by/(\d\.\d)", u)
    if m:
        return f"CC BY {m.group(1)}"
    if u in ("cc_by_4_0",):
        return "CC BY 4.0"
    return ""


def image_of(r: dict) -> tuple[str, str, str] | None:
    """(image URL, rights holder, licence) of the record's first usable still image, or None."""
    rec = licence_name(r.get("license") or "")
    if rec not in ("CC0", "CC BY 4.0"):
        return None
    for m in r.get("media") or []:
        if m.get("type") != "StillImage" or not m.get("identifier"):
            continue
        fmt = (m.get("format") or "image/jpeg").lower()
        if "tif" in fmt or not fmt.startswith("image"):
            continue
        lic = m.get("license") or ""
        if lic and BAD_LICENCE.search(lic):
            continue
        name = licence_name(lic) if lic else rec
        if lic and not name:
            if "huh.harvard.edu" in lic and "public-domain" in lic:
                name = "PUBLIC DOMAIN"
            else:
                continue
        if BAD_LICENCE.search(m.get("rights") or ""):
            continue
        holder = m.get("rightsHolder") or r.get("rightsHolder") or ""
        return m["identifier"], holder, name
    return None


def collector(s: str) -> str:
    """"Fernald, M. L." -> "M. L. FERNALD"; "[no data available]" -> ""; two names kept, more cut to "ET AL."."""
    s = (s or "").strip()
    if not s or s.startswith("[") or re.search(r"\b(unknown|no data|not captured|anonymous|s\.n\.)\b", s, re.I):
        return ""
    parts = [p.strip() for p in re.split(r"\s*(?:\||;|&| and | with )\s*", s) if p.strip()]
    out = []
    for p in parts:
        m = re.match(r"^([A-Z][a-zA-Z'\-]+),\s*((?:[A-Z][a-z]*\.?\s*)+)$", p)
        out.append(f"{m.group(2).strip()} {m.group(1)}" if m else p)
    text = " & ".join(out[:2]) + (" ET AL." if len(out) > 2 else "")
    return clean(text.upper(), 60)


def when(r: dict) -> tuple[str, str]:
    """(card date, strip date): ("AUG 9, 1910", "AUG 9, 1910"), ("SEP 1906", "SEP 1906"), ("1906", "1906")."""
    y, m, d = r.get("year"), r.get("month"), r.get("day")
    if not y:
        return "", ""
    if m and 1 <= m <= 12:
        s = f"{MONTHS[m - 1]} {d}, {y}" if d else f"{MONTHS[m - 1]} {y}"
        return s, s
    return str(y), str(y)


def place(r: dict) -> str:
    """Where it was collected, as the label gives it: the locality without "Maine" and repeats, then the county."""
    loc = (r.get("locality") or r.get("verbatimLocality") or "").strip()
    if re.match(r"^\[.*\]$", loc) or re.search(r"not captured|no data", loc, re.I):
        loc = ""
    loc = re.sub(r"^\s*(U\.?S\.?A?\.?,?\s*)?Maine[,.:;]?\s*", "", loc, flags=re.I)
    loc = re.sub(r",?\s*\b(Maine|Me\.?)\s*(,\s*U\.?\s?S\.?\s?A?\.?)?\s*$", "", loc, flags=re.I)
    loc = re.sub(r"\b[A-Z][a-z]+ (County|Co\.)[,.;:]?\s*", "", loc).strip(" ,.;:")
    if len(loc) > 30:   # a label in sentences: keep the ones that name places ("Pleasant Point, Perry"), not
        sents = [x.strip(" ,.;:") for x in re.split(r"\.\s+|;\s*", loc) if x.strip(" ,.;:")]   # "Marshy spots"
        named = [x for x in sents if len(re.findall(r"\b[A-Z][a-z]", x)) >= 2 or re.fullmatch(r"[A-Z][a-z]+", x)]
        loc = ", ".join(named) if named else sents[0] if sents else ""
    county = (r.get("county") or "").strip()
    county = re.sub(r"\s*(County|Co\.?)$", "", county, flags=re.I)
    parts = [p for p in (loc, f"{county} Co." if county else "") if p]
    return clean(", ".join(parts).upper(), 80)


def herbarium_name(r: dict) -> str:
    code = (r.get("institutionCode") or "").strip()
    return HERBARIA.get(code.upper(), clean(code.upper(), 37))


def species_name(r: dict) -> str:
    """The binomial (or the name the record has) for the card and the common-name lookup."""
    return r.get("species") or re.sub(r"\s+\(?[A-Z][^ ]*\.?.*$", "", r.get("scientificName") or "").strip() or \
        (r.get("scientificName") or "")


def usable(r: dict) -> bool:
    return bool(in_maine(r) and image_of(r) and r.get("year") and 1800 <= r["year"] <= 1910 and species_name(r))


def order_key(r: dict) -> str:
    return hashlib.md5(str(r.get("gbifID") or r.get("key")).encode()).hexdigest()


def choose(records: list[dict], n: int, spares: int = 28) -> list[dict]:
    """n + spares records: one per species, the fixed hash order, no collector more than three times until the
    others run out (the spares stand in for sheets whose image can't be had)."""
    recs = sorted((r for r in records if usable(r)), key=order_key)
    seen, uniq = set(), []
    for r in recs:
        sp = species_name(r)
        if sp not in seen:
            seen.add(sp)
            uniq.append(r)
    out, count, rest = [], {}, []
    for r in uniq:
        c = collector(r.get("recordedBy") or "")
        if count.get(c, 0) < 3:
            count[c] = count.get(c, 0) + 1
            out.append(r)
        else:
            rest.append(r)
    return (out + rest)[: n + spares]


# ---- the sheet ------------------------------------------------------------------------------------------------------
def find_sheet(im: Image.Image) -> tuple[int, int, int, int]:
    """The sheet's box in the photograph: the largest bright region (the herbaria photograph sheets on black or
    grey card, with a colour chart and scale beside them). The whole picture when no such region stands out."""
    g = np.asarray(im.convert("L"), dtype=np.float32)
    h, w = g.shape
    k = max(1, round(max(h, w) / 400))
    gs = g[::k, ::k]
    paper = float(np.percentile(gs, 75))
    thr = max(paper - 55, float(np.percentile(gs, 5)) + 0.5 * (paper - float(np.percentile(gs, 5))))
    bright = ndimage.binary_opening(gs > thr, iterations=2)
    lab, n = ndimage.label(bright)
    if not n:
        return 0, 0, w, h
    sizes = ndimage.sum(bright, lab, range(1, n + 1))
    big = int(np.argmax(sizes)) + 1
    ys, xs = np.nonzero(lab == big)
    x0, x1, y0, y1 = xs.min() * k, (xs.max() + 1) * k, ys.min() * k, (ys.max() + 1) * k
    if (x1 - x0) * (y1 - y0) < 0.35 * w * h:
        return 0, 0, w, h
    # off the sheet's edge by a hair, so no dark rim is left
    dx, dy = round((x1 - x0) * 0.006), round((y1 - y0) * 0.006)
    return x0 + dx, y0 + dy, min(w, x1 - dx), min(h, y1 - dy)


def trim_edges(sheet: Image.Image, band: float = 0.22) -> Image.Image:
    """Cut a ruler or colour chart off the sheet's sides (some herbaria photograph the sheet on white with a grey
    scale strip beside it, which find_sheet can't tell from the sheet): in the outer band of each side, everything
    outside the innermost line of pixels that isn't mostly paper goes."""
    a = np.asarray(sheet.convert("RGB"), dtype=np.float32)
    h, w, _ = a.shape
    k = max(1, round(max(h, w) / 500))
    a = a[::k, ::k]
    lum = a.mean(axis=2)
    sat = a.max(axis=2) - a.min(axis=2)
    hs, ws = lum.shape
    paper = float(np.percentile(lum[hs // 4: 3 * hs // 4, ws // 4: 3 * ws // 4], 75))   # leaves pull a median down
    odd = (np.abs(lum - paper) > 45) | (sat > 70)

    def cut(frac: np.ndarray, med: np.ndarray, n: int) -> tuple[int, int]:
        bad = (frac > 0.45) | (np.abs(med - paper) > 30)
        lim = int(n * band)
        lo = max((i + 1 for i in range(lim) if bad[i]), default=0)
        hi = min((i for i in range(n - lim, n) if bad[i]), default=n)
        return lo, hi

    x0, x1 = cut(odd.mean(axis=0), np.median(lum, axis=0), ws)
    y0, y1 = cut(odd.mean(axis=1), np.median(lum, axis=1), hs)
    if (x1 - x0) < ws * 0.6 or (y1 - y0) < hs * 0.6:
        return sheet
    m = 2   # a little further in, past the strip's soft edge
    box = (min(w, (x0 + (m if x0 else 0)) * k), min(h, (y0 + (m if y0 else 0)) * k),
           max(0, (x1 - (m if x1 < ws else 0)) * k), max(0, (y1 - (m if y1 < hs else 0)) * k))
    return sheet.crop(box) if box != (0, 0, w, h) else sheet


def plant_cover(sheet: Image.Image) -> float:
    """Share of the sheet clearly darker or more coloured than its paper: the plant, labels and stamps."""
    a = np.asarray(sheet.convert("RGB").reduce(max(1, round(max(sheet.size) / 300))), dtype=np.float32)
    lum = a.mean(axis=2)
    sat = a.max(axis=2) - a.min(axis=2)
    paper = float(np.median(lum))
    return float(((lum < paper - 45) | (sat > float(np.median(sat)) + 60)).mean())


def cut_out(im: Image.Image) -> Image.Image:
    """The sheet alone: found in the photograph, rulers off its sides, empty paper trimmed."""
    im = im.convert("RGB")
    return trim_paper(trim_edges(im.crop(find_sheet(im))))


def trim_paper(sheet: Image.Image, pad: float = 0.04) -> Image.Image:
    """Cut empty paper off the sheet's sides: keep the box round everything clearly darker than the paper (the plant,
    the label, stamps), with pad of the sheet's size to spare."""
    g = np.asarray(sheet.convert("L"), dtype=np.float32)
    h, w = g.shape
    k = max(1, round(max(h, w) / 400))
    gs = g[::k, ::k]
    paper = float(np.median(gs))
    ink = ndimage.binary_opening(gs < paper - 40, iterations=1)
    ys, xs = np.nonzero(ink)
    if len(xs) < 50:
        return sheet
    x0, x1 = np.percentile(xs, 0.3) * k, np.percentile(xs, 99.7) * k
    y0, y1 = np.percentile(ys, 0.3) * k, np.percentile(ys, 99.7) * k
    p = pad * max(w, h)
    box = (max(0, int(x0 - p)), max(0, int(y0 - p)), min(w, int(x1 + p)), min(h, int(y1 + p)))
    if (box[2] - box[0]) * (box[3] - box[1]) < 0.3 * w * h:
        return sheet
    return sheet.crop(box)


MIN_COVER = 0.036


def lay_out(im: Image.Image, canvas=CANVAS, margin: int = 22) -> Image.Image:
    """The sheet cut out of its photograph and laid on cream: as large as fits, centred, with a thin edge and a
    soft shadow down and to the right."""
    im = im.convert("RGB")
    sheet = trim_paper(trim_edges(im.crop(find_sheet(im))))
    cw, ch = canvas
    s = min((cw - 2 * margin) / sheet.width, (ch - 2 * margin) / sheet.height)
    sw, sh = max(1, round(sheet.width * s)), max(1, round(sheet.height * s))
    sheet = sheet.resize((sw, sh), Image.LANCZOS)
    out = Image.new("RGB", canvas, PAPER)
    x, y = (cw - sw) // 2, (ch - sh) // 2
    shadow = Image.new("L", canvas, 0)
    ImageDraw.Draw(shadow).rectangle((x + 6, y + 8, x + sw + 6, y + sh + 8), fill=90)
    shadow = shadow.filter(ImageFilter.GaussianBlur(7))
    out.paste(Image.new("RGB", canvas, (150, 136, 110)), (0, 0), shadow)
    out.paste(sheet, (x, y))
    ImageDraw.Draw(out).rectangle((x - 1, y - 1, x + sw, y + sh), outline=(170, 156, 128), width=2)
    return out


# ---- the source -----------------------------------------------------------------------------------------------------
class Herbarium(Source):
    name = "herbarium"
    title = "HERBARIUM"

    def __init__(self, per_group: int = PER_GROUP):
        self.per = per_group
        self.slots = [f"{k}{n + 1}" for k, _, _, _ in GROUPS for n in range(per_group)]
        self.groups = [(name, colour, gi * per_group, per_group) for gi, (_, name, colour, _) in enumerate(GROUPS)]
        self.cands: dict[str, list[dict]] = {}
        self.bad: set[int] = set()
        self.fails: dict[int, int] = {}
        self.listed_at = 0.0
        self.taxa: dict[str, int] = {}
        self.common: dict[str, str] = {}
        self.lock = asyncio.Lock()
        self.net_lock = asyncio.Lock()
        self.last_net = 0.0

    def interval(self, i, on_screen):
        return 7 * 86400

    def _ring(self, cur):
        g = cur // self.per
        first, n = g * self.per, self.per
        out = [cur]
        for d in range(1, n):
            for j in (first + (cur - first + d) % n, first + (cur - first - d) % n):
                if j not in out:
                    out.append(j)
        return out

    def order(self, cur):
        # The firmware moves on by itself to the next sheet in list order; swipes stay inside the group.
        ring = self._ring(cur)
        nxt = (cur + 1) % len(self.slots)
        return [cur, nxt] + [j for j in ring[1:] if j != nxt] + [j for j in range(len(self.slots))
                                                                    if j not in ring and j != nxt]

    def on_view(self, cur):
        return self.order(cur)[1:3]

    # ---- network ----------------------------------------------------------------------------------------------
    async def _net(self, f: Fetcher, url: str, max_age: float, kind: str, **params):
        """At most one request a second when it goes to the network (a cached answer costs nothing)."""
        full = str(httpx.URL(url, params=params)) if params else url
        body_p, meta_p = f._paths(full)
        if not (body_p.exists() and meta_p.exists() and time.time() - body_p.stat().st_mtime < max_age):
            async with self.net_lock:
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

    async def _taxon(self, f: Fetcher, rank: str, name: str) -> int | None:
        if name not in self.taxa:
            try:
                m = await self._net(f, f"{GBIF}/species/match", LIST_AGE, "json", name=name, rank=rank,
                                    strict="true")
                if m.get("usageKey") and m.get("matchType") == "EXACT":
                    self.taxa[name] = int(m["usageKey"])
            except Exception as exc:
                picrelay.log.info("taxon %s: %s", name, exc)
        return self.taxa.get(name)

    async def refresh(self, f: Fetcher):
        """Each group's records (the first page of each era) once a month."""
        async with self.lock:
            if self.cands and time.time() - self.listed_at < LIST_AGE:
                return
            cands = {}
            for key, _, _, (rank, names) in GROUPS:
                keys = [k for k in [await self._taxon(f, *(n.split(":") if ":" in n else (rank, n))) for n in names] if k]
                if not keys:
                    continue
                params = {"country": "US", "stateProvince": "Maine", "basisOfRecord": "PRESERVED_SPECIMEN",
                          "mediaType": "StillImage", "license": ["CC0_1_0", "CC_BY_4_0"],
                          "taxonKey": [str(k) for k in keys]}
                recs = []
                for years in ERAS:   # the first page of each era (deep pages are slow on GBIF's side)
                    try:
                        d = await self._net(f, f"{GBIF}/occurrence/search", LIST_AGE, "json", limit=str(PAGE),
                                            offset="0", year=years, **params)
                        recs += d.get("results") or []
                    except Exception as exc:
                        picrelay.log.warning("list %s %s: %s", key, years, exc)
                if not recs:
                    continue
                cands[key] = choose(recs, self.per, spares=2 * self.per)
            if not cands:
                return
            for v in cands.values():
                for r in v:
                    await self._common(f, species_name(r))
            self.cands, self.listed_at = cands, time.time()
            picrelay.log.info("herbarium: %s", ", ".join(f"{k} {len(v)}" for k, v in cands.items()))

    async def _common(self, f: Fetcher, sp: str) -> str:
        if sp in self.common:
            return self.common[sp]
        name = ""
        try:
            d = await self._net(f, INAT, LIST_AGE, "json", q=sp, per_page="5", locale="en",
                                preferred_place_id="1")
            for t in d.get("results") or []:
                if (t.get("name") or "").lower() == sp.lower() and t.get("preferred_common_name"):
                    name = t["preferred_common_name"]
                    break
        except Exception as exc:
            picrelay.log.info("common name %s: %s", sp, exc)
            return ""
        self.common[sp] = name
        return name

    def records(self, i: int) -> list[dict]:
        """Slot i's records, first choice first: the group's candidates n, n + per, n + 2 per, ... so a sheet that
        fails gives way to a spare of the slot's own and no other slot moves."""
        g, n = divmod(i, self.per)
        return (self.cands.get(GROUPS[g][0]) or [])[n::self.per]

    async def fetch(self, f: Fetcher, i: int):
        await self.refresh(f)
        for r in self.records(i):
            if r["key"] in self.bad:
                continue
            url, holder, lic = image_of(r)
            md5 = hashlib.md5(url.encode()).hexdigest()
            cache = f"{GBIF}/image/cache/x1200/occurrence/{r['key']}/media/{md5}"
            try:
                im = await self._net(f, cache, KEEP, "image")
                if min(im.size) < 300:
                    raise ValueError(f"small image {im.size}")
                cover = plant_cover(cut_out(im))
                if cover < MIN_COVER:
                    raise ValueError(f"next to nothing on the sheet ({cover:.3f})")
            except httpx.HTTPStatusError as exc:
                # Gone for good, or the herbarium's server keeps timing out behind GBIF's cache (three tries,
                # each after the relay's back-off): the slot takes its next spare.
                self.fails[r["key"]] = self.fails.get(r["key"], 0) + 1
                if exc.response.status_code < 500 or self.fails[r["key"]] >= 3:
                    picrelay.log.info("%s: image %s: %s", self.slots[i], r["key"], exc)
                    self.bad.add(r["key"])
                    continue
                raise
            except (OSError, ValueError) as exc:     # not a picture, or next to nothing on the sheet
                picrelay.log.info("%s: image %s: %s", self.slots[i], r["key"], exc)
                self.bad.add(r["key"])
                continue
            return make_shot(r, lay_out(im), self.common.get(species_name(r), ""), holder, lic)
        return None


def make_shot(r: dict, im: Image.Image, common: str, holder: str, lic: str) -> Shot:
    sci = species_name(r)
    sci_full = clean((r.get("scientificName") or sci).upper(), 200)
    sci_u = clean(sci.upper(), 60)
    head = clean((common or sci).upper(), 60)
    date, strip = when(r)
    where = place(r)
    who = collector(r.get("recordedBy") or "")
    herb = herbarium_name(r)
    subs = []
    if common:
        subs.append(sci_u)
    elif len(sci_full) <= 37 and sci_full != sci_u:
        subs.append(sci_full)
    if r.get("family"):
        subs.append(clean(r["family"].upper(), 37))
    if date:
        subs.append(f"COLLECTED {date}")
    if where:
        subs.append(where[:37] if len(where) <= 37 else where[:34].rsplit(" ", 1)[0].rstrip(",") + "...")
    if who:
        subs.append(f"BY {who}"[:37])
    if herb:
        subs.append(herb[:37])
    body_parts = []
    for k in ("habitat", "occurrenceRemarks"):
        v = clean(r.get(k) or "", 400)
        if v and not re.match(r"^\[.*\]$", v):
            body_parts.append(v.rstrip(".") + ".")
    if where and len(where) > 37:
        body_parts.insert(0, f"{where.title()}.")
    credit = ", ".join(x for x in (clean(holder.upper(), 60), lic, "VIA GBIF") if x)
    name = head if len(head) <= 26 else head[:23].rstrip() + "..."
    return Shot(im, f"gbif{r['key']}:v1", name, strip, taken=0, style="P", title=head, subs=subs,
                body=" ".join(body_parts), credit=credit, age_line=False, max_crop=0.0)


def main():
    picrelay.run_main(Herbarium())


if __name__ == "__main__":
    main()
