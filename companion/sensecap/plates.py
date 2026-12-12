"""Feeds the Natural History Plates firmware (plates.yaml) through the shared picture relay (picrelay.py): old
hand-coloured plates of birds, butterflies, shells, fungi, fish and flowers from books scanned by the Biodiversity
Heritage Library, one plate at a time, in groups by subject.

  Source     the plates BHL posted to its Flickr account (public domain, or CC BY 2.0 for the scan), as copied to
             Wikimedia Commons (category "Files from the Biodiversity Heritage Library"), read through the Commons
             API: a full-text search per group, then each file's {{BHL}} description, which keeps BHL's own fields
             (book title, date, authors, plate number, page type, the names BHL's name finder confirmed on the
             page, and BHL's taxonomy tags from Flickr). Only pages BHL typed "Illustration" with a confirmed name
             are used, and only files whose licence on Commons is public domain, CC0 or CC BY. Flickr's API needs a
             key and BHL's API needs one too; Commons needs none.
  Subjects   the plate's name: BHL's binomial tag, else the first name its name finder confirmed (a species,
             else a genus). A plate goes in a group only when GBIF's backbone matches that name at genus or species
             rank and puts it in the group (Aves, Lepidoptera, Mollusca, Fungi, fish, flowering plants), so a stray
             search hit can't land in the wrong group. The English common name comes from iNaturalist (BHL's own
             common-name tags are sometimes German or French).
  Colour     a plate must be coloured (hand-coloured or chromolithographed): plain black-and-white plates,
             text pages and photographs of open books are left out by how much of the page has colour.
  Groups     BIRDS, BUTTERFLIES (with moths), SHELLS, FUNGI, FISH and FLOWERS, PER_GROUP plates each, one per name,
             at most three from one book until the others run out, in a fixed order (a hash of the BHL page id).
             Each slot has four spares of its own for plates that fail the colour check (many plates in these
             books are black and white).
  Requests   the searches, descriptions and name checks once a month, each picture (Commons' 1280 px thumbnail)
             once, kept under logs/pictures/plates/. At most one request a second.

The page is shown whole (margins trimmed a little) on a dark book-cloth background.

Run: uv run python -m sensecap.plates [--host sensecap-plates.local] [--print] [--once [--save DIR]]
"""
from __future__ import annotations

import asyncio
import hashlib
import html
import re
import time

import httpx
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

from . import picrelay
from .common import clean
from .picrelay import Fetcher, Shot, Source

COMMONS = "https://commons.wikimedia.org/w/api.php"
GBIF = "https://api.gbif.org/v1/species/match"
INAT = "https://api.inaturalist.org/v1/taxa"
LIST_AGE = 30 * 86400
KEEP = 10 ** 9
GAP = 1.0
PER_GROUP = 14
DEPTH = 5                            # candidates per slot: its first choice and four spares
THUMB = 1280                         # one of Commons' standard thumbnail widths
CLOTH = (34, 30, 27)                 # the background round a page
CANVAS = (960, 896)
BHL_CAT = 'incategory:"Files_from_the_Biodiversity_Heritage_Library" insource:"Illustration"'
NAMED = ['insource:"taxonomy:binomial"', 'insource:"NameConfirmed"']   # Cirrus can't OR two insource terms

FISH_CLASSES = {"Actinopterygii", "Elasmobranchii", "Holocephali", "Chondrichthyes", "Myxini", "Petromyzonti",
                "Sarcopterygii", "Cephalaspidomorphi"}

# Groups in picker order: key, name, colour, Commons searches, and the test on GBIF's classification.
GROUPS = [
    ("birds", "BIRDS", 0x4FA3D8,
     ["birds OR oiseaux OR ornithology OR vögel", "hummingbirds OR trochilidae OR parrots OR pigeons"],
     lambda c: c.get("class") == "Aves"),
    ("butterflies", "BUTTERFLIES", 0xE0A040,
     ["butterflies OR moths OR lepidoptera", "papillons OR schmetterlinge OR lepidopteren"],
     lambda c: c.get("order") == "Lepidoptera"),
    ("shells", "SHELLS", 0xD8B890,
     ["shells OR conchology OR conchyliorum OR conchologia", "mollusca OR mollusks OR molluscs OR coquilles",
      "conchylien OR cabinet OR volutes OR cones OR snails"],
     lambda c: c.get("phylum") == "Mollusca"),
    ("fungi", "FUNGI", 0xC07040,
     ["fungi OR mushrooms OR toadstools", "champignons OR mycology OR mycologicae OR pilze"],
     lambda c: c.get("kingdom") == "Fungi"),
    ("fish", "FISH", 0x50B0B0,
     ["fishes OR fish OR poissons OR fische", "ichthyology OR ichthyologie OR piscium",
      "salmon OR trout OR herring OR cod OR perch OR carp"],
     # GBIF's backbone leaves the class of the ray-finned fishes empty: a chordate without one is a fish.
     lambda c: c.get("phylum") == "Chordata" and (c.get("class") in FISH_CLASSES or not c.get("class"))),
    ("flowers", "FLOWERS", 0xD070A8,
     ["flowers OR botanical OR flora OR orchids", "plantes OR pflanzen OR horticole OR garden"],
     lambda c: c.get("kingdom") == "Plantae" and c.get("class") in ("Magnoliopsida", "Liliopsida")),
]

# Artists whose names turn up in BHL's author lists (with the lithographers and printers): shown as the illustrator.
ARTISTS = ["Gould, John", "Gould, Elizabeth", "Richter, Henry Constantine", "Wolf, Joseph", "Keulemans",
           "Hart, William", "Lear, Edward", "Thorburn, Archibald", "Sowerby", "Hewitson", "Hulme, F. Edward",
           "Hussey, Anna Maria", "Hussey, Thomas John", "Swainson, William", "Fitch, Walter Hood", "Fitch, W. H.",
           "Smit, Joseph", "Huet, Nicolas", "Redouté", "Bauer, Ferdinand", "Curtis, John", "Wood, W.",
           "Humphreys, Henry Noel", "Westwood, J. O.", "Day, Francis", "Bean, Barton", "Edwards, W. H.",
           "Moore, Frederic", "Holmgren", "Rothschild", "Frohawk", "Kretschmer",
           "Barraband", "Prévost", "Oudart", "Travies", "Werner", "Nodder", "Shaw, George", "Donovan, E.",
           "Seba", "Merian", "Hübner", "Esper", "Cramer", "Sepp", "Bulliard", "Sowerby, James", "Cooke, M. C.",
           "Gillet", "Bresadola", "Boudier", "Krombholz", "Barla", "Hogg", "Cuvier", "Valenciennes", "Bloch",
           "Lacepède", "Agassiz", "Hamilton", "Kner"]
PRINTERS = re.compile(r"\b(imp\.?|printers?|lith(ograph(er|ers)?)?\.?|engravers?|& Walton|& Cohn|& Son|Hanhart|"
                      r"Hullmandel|Mintern|Walter & Cohn|publishers?)\b", re.I)


RANK_WORDS = r" (sect|subsect|ser|var|subsp|ssp|spp|sp|cf|aff|forma|f|subg|nov|gen)$"   # "Anthurium sect" -> "Anthurium"


# ---- descriptions (no network) ---------------------------------------------------------------------------------
def field(text: str, name: str) -> str:
    m = re.search(r"^\|\s*" + name + r"\s*=\s*(.*)$", text or "", re.M)
    return m.group(1).strip() if m else ""


def names_of(text: str) -> tuple[list[str], list[str]]:
    """(scientific names, common names) BHL gives for the page: its Flickr taxonomy tags first, then the names its
    name finder confirmed (binomials before genus names), each once, in order."""
    sci = re.findall(r"^\*taxonomy:binomial\s+([A-Z][a-z]+ [a-z][a-z-]+)\s*$", text or "", re.M)
    com = re.findall(r"^\*taxonomy:common\s+(.+?)\s*$", text or "", re.M)
    conf = re.findall(r"NameConfirmed:([A-Z][a-z]+(?: [a-z][a-z-]+)?)", field(text, "names"))
    conf = [re.sub(RANK_WORDS, "", c) for c in conf]
    out, seen = [], set()
    for n in sci + [c for c in conf if " " in c] + [c for c in conf if " " not in c]:
        if n.lower() not in seen:
            seen.add(n.lower())
            out.append(n)
    cout: list[str] = []
    for c in com:     # BHL tags each name twice, once in lower case: keep the first spelling
        if not any(x.lower() == c.lower() for x in cout):
            cout.append(c)
    return out, cout


def year_of(text: str) -> str:
    """The book's year: the first plausible four-digit year in BHL's date field ("1849", "1830-[38?]",
    "{{other date|between|1892|1894}}")."""
    m = re.search(r"\b(1[5-9]\d\d)\b", field(text, "date"))
    return m.group(1) if m else ""


def book_of(text: str) -> str:
    """The book's title, plain: "A monograph of the Trochilidæ, or family of humming-birds /" -> "A monograph of
    the Trochilidae"; the part before a subtitle, an "or", or the statement of responsibility."""
    t = html.unescape(field(text, "title"))
    t = re.sub(r"\s*/.*$", "", t).strip()
    t = t.replace("æ", "ae").replace("Æ", "Ae").replace("œ", "oe")
    t = re.split(r"\s*(?:[:;]|,\s+or,?\s|\.\s+By\s|\s+by\s+[A-Z])", t)[0]
    t = re.sub(r"\s*\((?:\d{4}|v\.?\s*\d+)\)\s*$", "", t).strip(" ,.")
    t = re.sub(r"^''(.*)''$", r"\1", t)
    return t


def book_from_file(title: str) -> str:
    """The book from the file's own name when BHL's title field is empty: "File:The fishes of India (Plate CL)
    (6924463576).jpg" -> "The fishes of India"."""
    t = re.sub(r"^File:", "", title or "")
    t = re.sub(r"\.(jpe?g|png|tiff?)$", "", t, flags=re.I)
    t = re.split(r"\s*\(|\s+BHL\d+", t)[0]
    return book_of(f"| title = {t}")


def short_book(book: str, room: int = 37) -> str:
    b = clean(book.upper(), 200)
    if len(b) <= room:
        return b
    b = re.split(r",\s+", b)[0]
    return b if len(b) <= room else b[: room - 3].rsplit(" ", 1)[0].rstrip(" ,") + "..."


def person(name: str) -> str:
    """"Gould, John" -> "JOHN GOULD"; "Richter, Henry Constantine" -> "HENRY CONSTANTINE RICHTER"."""
    name = re.sub(r",?\s*\d{4}-?(\d{4})?\.?$", "", name.strip()).strip(" ,.")
    m = re.match(r"^([^,]+),\s*(.+)$", name)
    s = f"{m.group(2)} {m.group(1)}" if m else name
    return clean(s.upper(), 60)


def credits(text: str) -> tuple[str, str]:
    """(illustrator, author) from BHL's author list: the first known natural-history artist in it (not a printer
    or lithography firm), and the first name that isn't a printer."""
    people = [p.strip() for p in field(text, "author").split(";") if p.strip()]
    people = [p for p in people if not PRINTERS.search(p)]
    artist = next((p for p in people if any(a.lower() in p.lower() for a in ARTISTS)), "")
    author = people[0] if people else ""
    return (person(artist) if artist else ""), (person(author) if author else "")


def plate_number(text: str) -> str:
    """"Plate 105" (vol. 2) -> "PLATE 105, VOL. 2"; "Fusus Plate IV" -> "PLATE IV"; "Tab. 12" -> "TAB. 12"."""
    p = field(text, "pagenumbers")
    m = re.search(r"\b(Plate|Pl\.|Tab\.?|Taf\.?|Tafel|Planche)\s*([0-9IVXLCDM]+[a-z]?)\b", p, re.I)
    out = ""
    if m:
        word = {"pl.": "PLATE", "plate": "PLATE", "planche": "PLATE", "tab": "TAB.", "tab.": "TAB.", "taf": "TAF.",
                "taf.": "TAF.", "tafel": "TAF."}.get(m.group(1).lower(), m.group(1).upper())
        out = f"{word} {m.group(2).upper()}"
    v = re.match(r"\s*(\d+)\b", field(text, "volume"))
    if out and v:
        out += f", VOL. {v.group(1)}"
    return out


def licence_ok(short: str) -> str:
    """The licence to show, or "" when it isn't one this app uses (public domain, CC0, CC BY)."""
    s = (short or "").strip()
    if re.search(r"\bNC\b|\bND\b|non-?commercial|all rights", s, re.I):
        return ""
    if re.search(r"public domain|^PD|no restrictions|^CC0", s, re.I):
        return "PUBLIC DOMAIN"
    m = re.match(r"CC BY(-SA)? (\d\.\d)", s)
    if m:
        return f"CC BY{m.group(1) or ''} {m.group(2)}"
    return ""


def colour_share(im: Image.Image) -> float:
    """Share of the page that is clearly coloured: hand-colouring scores far above a black-and-white plate on
    yellowed paper (the paper's own tint is taken off first)."""
    a = np.asarray(im.convert("RGB").reduce(max(1, round(max(im.size) / 300))), dtype=np.float32)
    paper = np.median(a.reshape(-1, 3), axis=0)
    d = a - paper
    chroma = d.max(axis=2) - d.min(axis=2)
    return float((chroma > 38).mean())


def lay_out(im: Image.Image, canvas=CANVAS, margin: int = 20, trim: float = 0.02) -> Image.Image:
    """The page on dark cloth: a sliver of each edge trimmed (scanner shadows), as large as fits, centred, with a
    soft shadow."""
    im = im.convert("RGB")
    w, h = im.size
    im = im.crop((round(w * trim), round(h * trim), round(w * (1 - trim)), round(h * (1 - trim))))
    cw, ch = canvas
    s = min((cw - 2 * margin) / im.width, (ch - 2 * margin) / im.height)
    pw, ph = max(1, round(im.width * s)), max(1, round(im.height * s))
    page = im.resize((pw, ph), Image.LANCZOS)
    out = Image.new("RGB", canvas, CLOTH)
    x, y = (cw - pw) // 2, (ch - ph) // 2
    shadow = Image.new("L", canvas, 0)
    ImageDraw.Draw(shadow).rectangle((x + 5, y + 7, x + pw + 5, y + ph + 7), fill=150)
    out.paste(Image.new("RGB", canvas, (8, 7, 6)), (0, 0), shadow.filter(ImageFilter.GaussianBlur(8)))
    out.paste(page, (x, y))
    return out


def order_key(c: dict) -> str:
    return hashlib.md5(str(c["pageid"]).encode()).hexdigest()


def choose(cands: list[dict], n: int, per_book: int = 3) -> list[dict]:
    """n plates: one per name, the fixed hash order, at most per_book from one book until the others run out."""
    cands = sorted(cands, key=order_key)
    seen, uniq = set(), []
    for c in cands:
        if c["sci"].lower() not in seen:
            seen.add(c["sci"].lower())
            uniq.append(c)
    out, count, rest = [], {}, []
    for c in uniq:
        if count.get(c["book"], 0) < per_book:
            count[c["book"]] = count.get(c["book"], 0) + 1
            out.append(c)
        else:
            rest.append(c)
    return (out + rest)[:n]


def candidate(page: dict) -> dict | None:
    """A Commons search hit as a plate candidate, or None when it isn't a named BHL illustration we may use."""
    rev = (page.get("revisions") or [{}])[0]
    text = ((rev.get("slots") or {}).get("main") or {}).get("content") or rev.get("content") or ""
    if "{{BHL" not in text or "Illustration" not in field(text, "pagetypes"):
        return None
    ii = (page.get("imageinfo") or [{}])[0]
    lic = licence_ok(((ii.get("extmetadata") or {}).get("LicenseShortName") or {}).get("value", ""))
    if not lic or not ii.get("thumburl") or (ii.get("width") or 0) < 800:
        return None
    w, h = ii.get("width") or 1, ii.get("height") or 1
    if not 0.45 <= w / h <= 1.6:      # a strip or a two-page spread
        return None
    sci, com = names_of(text)
    if not sci:
        return None
    try:
        pageid = int(field(text, "pageid"))
    except ValueError:
        pageid = page.get("pageid")
    illus, author = credits(text)
    return {"title": page["title"], "pageid": pageid, "sci": sci[0], "sci_all": sci, "common": com[0] if com else "",
            "book": book_of(text) or book_from_file(page["title"]), "year": year_of(text), "plate": plate_number(text), "illustrator": illus,
            "author": author, "licence": lic, "thumb": ii["thumburl"], "bhl": field(text, "pageurl")}


# ---- the source -----------------------------------------------------------------------------------------------------
class Plates(Source):
    name = "plates"
    title = "NATURAL HISTORY PLATES"

    def __init__(self, per_group: int = PER_GROUP):
        self.per = per_group
        self.slots = [f"{k}{n + 1}" for k, *_ in GROUPS for n in range(per_group)]
        self.groups = [(name, colour, gi * per_group, per_group) for gi, (_, name, colour, _, _) in enumerate(GROUPS)]
        self.cands: dict[str, list[dict]] = {}
        self.bad: set[int] = set()
        self.listed_at = 0.0
        self.taxa: dict[str, dict] = {}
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
        # The firmware moves on by itself to the next plate in list order; swipes stay inside the group.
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

    async def _search(self, f: Fetcher, named: str, query: str, offset: int) -> list[dict]:
        d = await self._net(f, COMMONS, LIST_AGE, "json", action="query", format="json", formatversion="2",
                            generator="search", gsrsearch=f"{BHL_CAT} {named} {query}", gsrnamespace="6",
                            gsrlimit="50", gsroffset=str(offset), prop="revisions|imageinfo", rvprop="content",
                            rvslots="main", iiprop="url|size|extmetadata", iiurlwidth=str(THUMB),
                            iiextmetadatafilter="LicenseShortName")
        return ((d.get("query") or {}).get("pages")) or []

    async def _taxon(self, f: Fetcher, name: str) -> dict:
        if name not in self.taxa:
            try:
                self.taxa[name] = await self._net(f, GBIF, LIST_AGE, "json", name=name, verbose="false")
            except Exception as exc:
                picrelay.log.info("taxon %s: %s", name, exc)
                return {}
        m = self.taxa[name]
        ok = m.get("matchType") in ("EXACT", "FUZZY") and m.get("confidence", 0) >= 90 and m.get("rank") in (
            "GENUS", "SPECIES", "SUBSPECIES", "VARIETY", "FORM")   # not a family or class ("Hymenomycetes")
        return m if ok else {}

    async def _common(self, f: Fetcher, sp: str) -> str:
        if sp in self.common:
            return self.common[sp]
        name = ""
        try:
            d = await self._net(f, INAT, LIST_AGE, "json", q=sp, per_page="5", locale="en", preferred_place_id="1")
            for t in d.get("results") or []:
                if (t.get("name") or "").lower() == sp.lower() and t.get("preferred_common_name"):
                    name = t["preferred_common_name"]
                    break
        except Exception as exc:
            picrelay.log.info("common name %s: %s", sp, exc)
            return ""
        self.common[sp] = name
        return name

    async def refresh(self, f: Fetcher):
        """Each group's searches (three pages each, for each kind of name tag), sorted and checked against GBIF, once a month."""
        async with self.lock:
            if self.cands and time.time() - self.listed_at < LIST_AGE:
                return
            cands = {}
            for key, _, _, queries, test in GROUPS:
                found: dict[int, dict] = {}
                for q, named, off in ((q, nm, off) for q in queries for nm in NAMED for off in (0, 50, 100)):
                    try:
                        pages = await self._search(f, named, q, off)
                    except Exception as exc:
                        picrelay.log.warning("search %s %s: %s", key, q, exc)
                        continue
                    for p in pages:
                        c = candidate(p)
                        if c:
                            found.setdefault(c["pageid"], c)
                keep = []
                for c in sorted(found.values(), key=order_key):
                    if len(choose(keep, DEPTH * self.per)) >= DEPTH * self.per:
                        break
                    if test(await self._taxon(f, c["sci"])):
                        keep.append(c)
                cands[key] = choose(keep, DEPTH * self.per)
            if not any(cands.values()):
                return
            for v in cands.values():     # English names from iNaturalist (BHL's tags are sometimes German or French)
                for c in v:
                    c["common"] = await self._common(f, c["sci"]) if " " in c["sci"] else ""
            self.cands, self.listed_at = cands, time.time()
            picrelay.log.info("plates: %s", ", ".join(f"{k} {len(v)}" for k, v in cands.items()))

    def records(self, i: int) -> list[dict]:
        """Slot i's plates, first choice first: candidates n, n + per, n + 2 per, ... (its own spares)."""
        g, n = divmod(i, self.per)
        return (self.cands.get(GROUPS[g][0]) or [])[n::self.per]

    async def fetch(self, f: Fetcher, i: int):
        await self.refresh(f)
        for c in self.records(i):
            if c["pageid"] in self.bad:
                continue
            try:
                im = await self._net(f, c["thumb"], KEEP, "image")
                share = colour_share(im)
                if share < MIN_COLOUR:
                    raise ValueError(f"not coloured ({share:.3f})")
            except httpx.HTTPStatusError as exc:
                if exc.response.status_code < 500 and exc.response.status_code != 429:
                    picrelay.log.info("%s: %s: %s", self.slots[i], c["title"], exc)
                    self.bad.add(c["pageid"])
                    continue
                raise
            except (OSError, ValueError) as exc:
                picrelay.log.info("%s: %s: %s", self.slots[i], c["title"], exc)
                self.bad.add(c["pageid"])
                continue
            return make_shot(c, lay_out(im))
        return None


MIN_COLOUR = 0.06


def make_shot(c: dict, im: Image.Image) -> Shot:
    sci = clean(c["sci"].upper(), 60)
    common = clean(c["common"].upper(), 60)
    head = common or sci
    subs = []
    if common:
        subs.append(sci[:37])
    if c["plate"]:
        subs.append(c["plate"])
    subs.append(short_book(c["book"]))
    if c["year"]:
        subs.append(c["year"])
    if c["illustrator"]:
        subs.append(f"ILLUSTRATED BY {c['illustrator']}"[:37] if len(c["illustrator"]) <= 22 else
                    c["illustrator"][:37])
    elif c["author"]:
        subs.append(f"BY {c['author']}"[:37])
    others = [n for n in c["sci_all"][1:4] if n.lower() != c["sci"].lower()]
    body = ""
    if c["book"] and len(clean(c["book"].upper(), 200)) > 37:
        body = f"{c['book']}."
    if others:
        body += (" " if body else "") + "Also on this plate: " + ", ".join(others) + "."
    credit = f"BIODIVERSITY HERITAGE LIBRARY, {c['licence']}, VIA WIKIMEDIA COMMONS"
    name = head if len(head) <= 26 else head[:23].rstrip() + "..."
    return Shot(im, f"bhl{c['pageid']}:v1", name, c["year"], taken=0, style="P", title=head, subs=subs, body=body,
                credit=credit, age_line=False, max_crop=0.0)


def main():
    picrelay.run_main(Plates())


if __name__ == "__main__":
    main()
