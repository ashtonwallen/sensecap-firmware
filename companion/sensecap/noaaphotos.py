"""Feeds the NOAA Photo Library firmware (noaaphotos.yaml) through the shared picture relay (picrelay.py): photographs
from NOAA's public-domain photo archive, one at a time, in groups: old survey ships, survey crews and instruments,
storms and weather, sea life, the Arctic and Antarctic, and lighthouses.

  Source     the NOAA Photo Library's Flickr stream as copied to Wikimedia Commons (category "Files from the NOAA
             Photo Library Flickr stream", about 6,500 files), read once a month through the Commons API in pages
             of 50 with each file's description, date, author and licence. The photographs are works of the US
             government (public domain); Commons also carries Flickr's CC BY 2.0. Files whose licence on Commons is
             anything else are left out.
  NOAA ID    the library's own image number (theb1692, wea00705, corp2303), from the file name or the credit. Its
             letters are the collection, which decides most groups: theb and cgs are the Coast and Geodetic Survey's
             history, ship and corp NOAA's fleet and Corps, wea and nssl weather and severe storms, anim, fish,
             reef and corl sea life, arct and anta the polar regions. Lighthouses come from every collection by the
             words in the caption.
  Cards      the caption's first sentence as the title, the place (the caption's place sentence, "Toccoa,
             Georgia"), the date (the caption's "Photo Date", "circa 1960" or year, or Commons' date when it isn't
             just the upload time), the photographer, the NOAA ID, and the rest of the caption.
  Groups     SURVEY SHIPS (before 1980), SURVEY CREWS (parties, camps, instruments, before 1970), STORMS + WEATHER,
             SEA LIFE, POLAR REGIONS and LIGHTHOUSES, PER_GROUP photographs each, in a fixed order (a hash
             of the NOAA ID), at most one per caption.
             The library's photographs that sit elsewhere on Commons (many old Coast and Geodetic Survey ones) are
             added from text searches for the ship, crew and lighthouse groups.
  Requests   the category listing once a month (about 130 requests at one a second) and seven searches, each
             picture (Commons' 1280 px thumbnail) once, kept under logs/pictures/noaaphotos/.

Run: uv run python -m sensecap.noaaphotos [--host sensecap-noaaphotos.local] [--print] [--once [--save DIR]]
"""
from __future__ import annotations

import asyncio
import hashlib
import html
import re
import time

import httpx
from PIL import Image

from . import picrelay
from .common import clean
from .picrelay import Fetcher, Shot, Source

COMMONS = "https://commons.wikimedia.org/w/api.php"
CATEGORY = "Category:Files from the NOAA Photo Library Flickr stream"
LIST_AGE = 30 * 86400
KEEP = 10 ** 9
GAP = 1.0
PER_GROUP = 14
THUMB = 1280
MONTHS = ["JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"]
FULL_MONTHS = ["january", "february", "march", "april", "may", "june", "july", "august", "september", "october",
               "november", "december"]

SHIP_WORDS = re.compile(r"\b(ship|steamer|schooner|launch|vessel|brig|bark|sloop|cutter|steam(?:ship|er)?|"
                        r"under way|underway|at anchor|tender|whaleboat|hydrographic party aboard)\b", re.I)
CREW_WORDS = re.compile(r"\b(party|parties|crew|camp|instrument|theodolite|transit|tide (?:gauge|staff|station)|"
                        r"triangulation|signal|tower|observ\w*|survey(?:or|ors|ing)?|level(?:ing|ling)|plane table|"
                        r"magnet\w*|base line|baseline|heliotrope|geodimeter|sextant|station|computing|"
                        r"leadsman|sounding|chain(?:man|men)|bilby)\b", re.I)
LIGHT_WORDS = re.compile(r"\b(lighthouse|light station|lightship|light vessel|lighthouses)\b", re.I)
NOT_A_PICTURE = re.compile(r"\b(chart|map|diagram|graph|plot|title page|frontispiece|cover of|page from|logo|"
                           r"poster|certificate|letter|document|table of|cartoon)\b", re.I)
PEOPLE_AT_WORK = re.compile(r"\b(diver|divers|scuba|researcher|scientist|students?|tagging|net|nets|trawl|catch|"
                            r"fisherm[ae]n|aboard|deck|market|cannery|processing|dock)\b", re.I)


COLLECTIONS = ["theb", "cgs", "ship", "corp", "libr", "wea", "nssl", "anim", "fish", "fis", "reef", "corl", "sanc",
               "arct", "anta", "line", "amer", "post", "expl", "expn", "spac", "fly", "map", "nerr", "figb", "rikr",
               "mvey", "pers"]
WEATHER_WORDS = re.compile(r"\b(storms?|cloud\w*|tornado\w*|hurricane|typhoon|lightning|flood\w*|snow\w*|ice|icy|rain\w*|"
                           r"fog|rainbow|waterspout|hail\w*|blizzard|thunder\w*|wind\w*|aurora|sky|sunset|sunrise|"
                           r"drought|dust|mammatus|supercell|funnel|gust|frost|squall|weather|surf|waves?)\b", re.I)
NOT_LIFE = re.compile(r"\b(station|sample|samples|research|ctd|rosette|vessel|ship|crew|scientists?|laboratory|lab|"
                      r"equipment|instrument|buoy|camera|sonar|net|nets|trawl|catch|boat|map|chart|aerial)\b", re.I)
CGS = re.compile(r"\b(C\s?&\s?GS|USC\s?&\s?GS|Coast and Geodetic Survey|Coast Survey)\b", re.I)
SEARCHES = {   # files from the library outside the Flickr category, found by text (mostly old C&GS photographs)
    "ships": '"NOAA Photo Library" "Coast and Geodetic Survey" ship OR steamer OR schooner OR launch',
    "ships2": '"NOAA Photo Library" "C&GS" ship OR steamer OR schooner OR launch',
    "crews": '"NOAA Photo Library" "Coast and Geodetic Survey" party OR camp OR triangulation OR tide OR observing',
    "lights": '"NOAA Photo Library" lighthouse',
}


def year_of(s: str) -> int:
    m = re.search(r"\b(1[789]\d\d|20[0-2]\d)\b", s or "")
    return int(m.group(1)) if m else 0


# Groups in picker order: key, name, colour, collections, test on (prefix, caption, year).
GROUPS = [
    ("ships", "SURVEY SHIPS", 0x8C9AA8, {"theb", "cgs", "ship", "corp", "libr"},
     # Old: dated before 1980, or a Coast and Geodetic Survey ship (the Survey became part of NOAA in 1970).
     lambda p, t, y: bool(SHIP_WORDS.search(t.split(". ")[0])) and (0 < y < 1980 or bool(CGS.search(t)))),
    ("crews", "SURVEY CREWS", 0xC9A86A, {"theb", "cgs", "libr", "corp"},
     lambda p, t, y: bool(CREW_WORDS.search(t)) and not SHIP_WORDS.search(t.split(".")[0]) and 0 < y < 1970),
    ("storms", "STORMS + WEATHER", 0x7A8FD0, {"wea", "nssl"},
     lambda p, t, y: bool(WEATHER_WORDS.search(t.split(". ")[0])) and not re.search(
         r"postcard|building|office|scientist|retired|staff|meeting|award", t, re.I)),
    ("sealife", "SEA LIFE", 0x4FB0A0, {"anim", "fish", "fis", "reef", "corl", "sanc"},
     lambda p, t, y: not PEOPLE_AT_WORK.search(t) and not NOT_LIFE.search(t)),
    ("polar", "POLAR REGIONS", 0xBFD8F0, {"arct", "anta"},
     lambda p, t, y: True),
    ("lights", "LIGHTHOUSES", 0xE0C050, None,
     lambda p, t, y: bool(LIGHT_WORDS.search(t))),
]


# ---- captions (no network) -------------------------------------------------------------------------------------------
def plain(s: str) -> str:
    s = re.sub(r"<br\s*/?>", "\n", s or "", flags=re.I)
    s = re.sub(r"<style.*?</style>", "", s, flags=re.S | re.I)
    s = re.sub(r"<[^>]+>", "", s)
    s = re.sub(r"\.mw-parser-output[^}]*\}", "", s)   # template CSS that leaks into some descriptions
    s = re.sub(r"\bw:(?=[A-Z])", "", s)                # interwiki prefixes ("w:United States ...")
    return html.unescape(s)


def noaa_id(title: str, credit: str, desc: str) -> str:
    """"theb1692" from "File:Theb1692 - Flickr - NOAA Photo Library.jpg", the credit or "Image ID: corp2303"."""
    for s in (plain(credit), desc, title):
        m = re.search(r"(?<![a-z])(" + "|".join(COLLECTIONS) + r")(\d{4,5})(?![0-9])", s or "", re.I) or \
            re.search(r"(?:NOAA|^File:)\s*([a-z]{3,4})(\d{4,5})(?![0-9])", s or "", re.I)
        if m:
            return (m.group(1) + m.group(2)).lower()
    return ""


def split_caption(desc: str) -> tuple[str, dict]:
    """The caption without NOAA's labelled lines, and those lines: "Image ID: corp2303, NOAA's Fleet ...",
    "Photo Date: 1979", "Photographer: ..."."""
    text = plain(desc)
    info = {}
    for key in ("Image ID", "Photo Date", "Photographer", "Credit", "Location", "Collection"):
        m = re.search(rf"^\s*{key}\s*:\s*(.+?)\s*$", text, re.M | re.I)
        if m:
            info[key.lower()] = m.group(1).strip()
            text = text.replace(m.group(0), "")
    return re.sub(r"\s+", " ", text).strip(), info


def sentences(text: str) -> list[str]:
    parts = re.split(r"(?<=[a-z0-9\)\"'])\.\s+(?=[A-Z0-9\"(])", text.strip().rstrip("."))
    return [p.strip() for p in parts if p.strip()]


SMALL = {"of", "the", "and", "near", "off", "on", "in", "at", "area", "vicinity", "coast", "island", "bay", "to",
         "de", "la", "del", "from", "north", "south", "east", "west", "point", "river", "sea", "ocean", "mt", "st"}
US_STATES = ("Alabama|Alaska|Arizona|Arkansas|California|Colorado|Connecticut|Delaware|Florida|Georgia|Hawaii|Idaho|"
             "Illinois|Indiana|Iowa|Kansas|Kentucky|Louisiana|Maine|Maryland|Massachusetts|Michigan|Minnesota|"
             "Mississippi|Missouri|Montana|Nebraska|Nevada|New Hampshire|New Jersey|New Mexico|New York|"
             "North Carolina|North Dakota|Ohio|Oklahoma|Oregon|Pennsylvania|Rhode Island|South Carolina|"
             "South Dakota|Tennessee|Texas|Utah|Vermont|Virginia|Washington|West Virginia|Wisconsin|Wyoming|"
             "Puerto Rico|Philippine Islands|Philippines|Antarctica|Greenland|Canada|Mexico|Cuba")


def is_place(s: str) -> bool:
    """A caption sentence that is only a place: "Toccoa, Georgia", "California, Mojave Desert", "Hood Canal area,
    Washington"."""
    words = re.findall(r"[A-Za-z][A-Za-z'\-]*", s)
    if not words or len(words) > 9 or re.match(r"(circa|photo|image|in|from|on|this|the|a|an)\b", s, re.I):
        return False
    if re.search(r"\b(1[789]\d\d|20\d\d)\b|\b(" + "|".join(FULL_MONTHS) + r")\b", s, re.I):
        return False
    caps = sum(w[0].isupper() for w in words if w.lower() not in SMALL)
    big = [w for w in words if w.lower() not in SMALL]
    return bool(big) and caps >= len(big) * 0.75 and ("," in s or re.search(rf"\b({US_STATES})\b", s))


def when_of(text: str, info: dict, date_field: str) -> tuple[str, int]:
    """(date text, year): NOAA's "Photo Date", a "circa"/year in the caption, else Commons' date when it isn't
    only the time of the Flickr upload (those carry a clock time)."""
    for s in (info.get("photo date", ""),):
        if year_of(s):
            return date_text(s), year_of(s)
    m = re.search(r"\b(?:circa|ca\.|about)\s+(1[789]\d\d|19\d\d)(s?)\b", text, re.I)
    if m:
        return f"C. {m.group(1)}{m.group(2).upper()}", int(m.group(1))
    m = re.search(r"\b(?:in|during|of|summer|winter|spring|fall|autumn)\s+(?:of\s+)?(1[789]\d\d|19\d\d|20[0-2]\d)\b",
                  text, re.I) or re.search(r"\b(1[89]\d\d)\b", text)
    if m:
        return m.group(1), int(m.group(1))
    d = (date_field or "").strip()
    if d and not re.search(r"\d\d:\d\d", d) and year_of(d):
        return date_text(d), year_of(d)
    return "", 0


def date_text(s: str) -> str:
    """"1977-11" -> "NOV 1977"; "1972" -> "1972"; "1979-06-14" -> "JUN 14, 1979"; "Circa 1930" -> "C. 1930"."""
    s = s.strip()
    m = re.match(r"^(\d{4})-(\d{2})(?:-(\d{2}))?", s)
    if m:
        y, mo, d = m.group(1), int(m.group(2)), m.group(3)
        if 1 <= mo <= 12:
            return f"{MONTHS[mo - 1]} {int(d)}, {y}" if d and int(d) else f"{MONTHS[mo - 1]} {y}"
        return y
    m = re.match(r"(?:circa|ca\.?)\s*(\d{4}s?)", s, re.I)
    if m:
        return f"C. {m.group(1).upper()}"
    m = re.search(r"\b(" + "|".join(FULL_MONTHS) + r")\s+(\d{1,2},\s*)?(\d{4})", s, re.I)
    if m:
        mo = MONTHS[FULL_MONTHS.index(m.group(1).lower())]
        return f"{mo} {int(m.group(2).strip(', '))}, {m.group(3)}" if m.group(2) else f"{mo} {m.group(3)}"
    y = year_of(s)
    return str(y) if y else clean(s.upper(), 20)


def photographer(info: dict, artist: str) -> str:
    a = info.get("photographer") or plain(artist)
    a = re.sub(r"\s+", " ", a).strip(" .")
    if not a or re.search(r"NOAA Photo Library|unknown|^flickr", a, re.I):
        return ""
    a = re.sub(r"^(Photographer|Photo by|Photo|Credit)\s*:?\s*", "", a, flags=re.I)
    return clean(a.upper(), 60)


def parse(page: dict) -> dict | None:
    """A Commons file as a photograph candidate, or None when it can't be used (licence, size, a chart or map)."""
    ii = (page.get("imageinfo") or [{}])[0]
    em = ii.get("extmetadata") or {}
    get = lambda k: (em.get(k) or {}).get("value", "")    # noqa: E731
    lic = get("LicenseShortName")
    if not re.search(r"public domain|^CC BY \d|^CC0", lic, re.I) or re.search(r"\bNC\b|\bND\b", lic):
        return None
    if not ii.get("thumburl") or min(ii.get("width") or 0, ii.get("height") or 0) < 600:
        return None
    w, h = ii["width"], ii["height"]
    if not 0.55 <= w / h <= 2.2:
        return None
    text, info = split_caption(get("ImageDescription"))
    if not text or NOT_A_PICTURE.search(text.split(".")[0]) or re.fullmatch(r"[a-z]{3,4}\d{4,5}", text.strip(), re.I):
        return None
    nid = noaa_id(page.get("title", ""), get("Credit"), info.get("image id", ""))
    if not nid:
        return None
    sents = sentences(text)
    if len(sents) > 1 and re.fullmatch(r"(aerial )?(photo|photograph|image|view|untitled)", sents[0].strip(" ."), re.I):
        sents = sents[1:] + [sents[0]]   # "Aerial photograph. Eldred Rock Lighthouse." -> the lighthouse first
        text = ". ".join(sents) + "."
    place = next((s for s in reversed(sents[1:]) if is_place(s)), "")
    when, year = when_of(text, info, get("DateTimeOriginal"))
    return {"title": page["title"], "id": nid, "prefix": re.match(r"[a-z]+", nid).group(0), "text": text,
            "head": sents[0] if sents else text, "place": place, "when": when, "year": year,
            "who": photographer(info, get("Artist")), "licence": "PUBLIC DOMAIN" if re.search(
                r"public domain|CC0", lic, re.I) else lic.upper(), "thumb": ii["thumburl"], "w": w, "h": h}


def group_of(c: dict) -> str | None:
    """The first group whose collections and test take the photograph (lighthouses first: they come from any
    collection)."""
    for key, _, _, prefixes, test in [GROUPS[5]] + GROUPS[:5]:
        if (prefixes is None or c["prefix"] in prefixes) and test(c["prefix"], c["text"], c["year"]):
            return key
    return None


def order_key(c: dict) -> str:
    return hashlib.md5(c["id"].encode()).hexdigest()


def choose(cands: list[dict], n: int) -> list[dict]:
    """n photographs, the fixed hash order, one per caption (NOAA has many near-identical frames)."""
    out, seen = [], set()
    for c in sorted(cands, key=order_key):
        k = re.sub(r"\W+", " ", c["head"].lower())[:60]
        if k not in seen:
            seen.add(k)
            out.append(c)
    return out[:n]


def headline(s: str) -> str:
    """The caption's first sentence as the card's title."""
    s = re.sub(r"\s+", " ", s).strip(" .")
    return clean(s.upper(), 200)


def place_text(s: str) -> str:
    return clean(s.upper().strip(" ."), 80)


# ---- the source -----------------------------------------------------------------------------------------------------
class NoaaPhotos(Source):
    name = "noaaphotos"
    title = "NOAA PHOTO LIBRARY"

    def __init__(self, per_group: int = PER_GROUP):
        self.per = per_group
        self.slots = [f"{k}{n + 1}" for k, *_ in GROUPS for n in range(per_group)]
        self.groups = [(name, colour, gi * per_group, per_group) for gi, (_, name, colour, _, _) in enumerate(GROUPS)]
        self.cands: dict[str, list[dict]] = {}
        self.bad: set[str] = set()
        self.listed_at = 0.0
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
        # The firmware moves on by itself to the next photograph in list order; swipes stay inside the group.
        ring = self._ring(cur)
        nxt = (cur + 1) % len(self.slots)
        return [cur, nxt] + [j for j in ring[1:] if j != nxt] + [j for j in range(len(self.slots))
                                                                    if j not in ring and j != nxt]

    def on_view(self, cur):
        return self.order(cur)[1:3]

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

    async def refresh(self, f: Fetcher):
        """The whole category, 50 files a page with their descriptions, sorted into groups, once a month."""
        async with self.lock:
            if self.cands and time.time() - self.listed_at < LIST_AGE:
                return
            found: dict[str, list[dict]] = {k: [] for k, *_ in GROUPS}
            cont: dict[str, str] = {}
            pages = 0
            while True:
                try:
                    d = await self._net(f, COMMONS, LIST_AGE, "json", action="query", format="json",
                                        formatversion="2", generator="categorymembers", gcmtitle=CATEGORY,
                                        gcmtype="file", gcmlimit="50", prop="imageinfo", iiprop="url|size|extmetadata",
                                        iiurlwidth=str(THUMB), iiextmetadatafilter=
                                        "ImageDescription|DateTimeOriginal|Artist|Credit|LicenseShortName", **cont)
                except Exception as exc:
                    picrelay.log.warning("listing: %s", exc)
                    break
                pages += 1
                for p in (d.get("query") or {}).get("pages") or []:
                    c = parse(p)
                    g = group_of(c) if c else None
                    if g:
                        found[g].append(c)
                if "continue" not in d or pages > 400:
                    break
                cont = {k: str(v) for k, v in d["continue"].items()}
            seen = {c["id"] for v in found.values() for c in v}
            for key, q in SEARCHES.items():
                for off in (0, 50):
                    try:
                        d = await self._net(f, COMMONS, LIST_AGE, "json", action="query", format="json",
                                            formatversion="2", generator="search", gsrsearch=q, gsrnamespace="6",
                                            gsrlimit="50", gsroffset=str(off), prop="imageinfo",
                                            iiprop="url|size|extmetadata", iiurlwidth=str(THUMB), iiextmetadatafilter=
                                            "ImageDescription|DateTimeOriginal|Artist|Credit|LicenseShortName")
                    except Exception as exc:
                        picrelay.log.warning("search %s: %s", key, exc)
                        continue
                    for p in (d.get("query") or {}).get("pages") or []:
                        c = parse(p)
                        if c and c["id"] not in seen and group_of(c) == key.rstrip("0123456789"):
                            seen.add(c["id"])
                            found[key.rstrip("0123456789")].append(c)
            if not any(found.values()):
                return
            self.cands = {k: choose(v, 3 * self.per) for k, v in found.items()}
            self.listed_at = time.time()
            picrelay.log.info("noaa photos: %s", ", ".join(f"{k} {len(v)} of {len(found[k])}"
                                                           for k, v in self.cands.items()))

    def records(self, i: int) -> list[dict]:
        """Slot i's photographs, first choice first: candidates n, n + per, n + 2 per (its own spares)."""
        g, n = divmod(i, self.per)
        return (self.cands.get(GROUPS[g][0]) or [])[n::self.per]

    async def fetch(self, f: Fetcher, i: int):
        await self.refresh(f)
        for c in self.records(i):
            if c["id"] in self.bad:
                continue
            try:
                im = await self._net(f, c["thumb"], KEEP, "image")
            except httpx.HTTPStatusError as exc:
                if exc.response.status_code in (404, 410):
                    self.bad.add(c["id"])
                    continue
                raise
            except OSError as exc:
                picrelay.log.info("%s: %s: %s", self.slots[i], c["title"], exc)
                self.bad.add(c["id"])
                continue
            return make_shot(c, im)
        return None


def make_shot(c: dict, im: Image.Image) -> Shot:
    head = headline(c["head"])
    place = place_text(c["place"])
    subs = []
    if place:
        subs.append(place[:37] if len(place) <= 37 else place[:34].rsplit(" ", 1)[0].rstrip(",") + "...")
    if c["when"]:
        subs.append(c["when"])
    if c["who"]:
        subs.append(c["who"][:37])
    subs.append(f"NOAA {c['id'].upper()}")
    rest = c["text"]
    if rest.startswith(c["head"]):
        rest = rest[len(c["head"]):].lstrip(" .")
    if c["place"]:   # the place is on its own line already
        rest = ". ".join(x for x in sentences(rest) if x.strip(" .") != c["place"].strip(" ."))
    rest = re.sub(r"\s*Photograph edited[^.]*\.?", "", rest).strip(" .")
    body = (rest + ".") if rest else ""
    short = place.split(",")[0] if place else ""
    strip_right = c["when"] if c["when"] else short[:18]
    name = head if len(head) <= 26 else head[:23].rstrip(" ,") + "..."
    credit = f"NOAA PHOTO LIBRARY, {c['id'].upper()}, {c['licence']}"
    # Old photographs are often scanned with a margin or a mount: allow a little more crop to fill the screen.
    return Shot(im, f"{c['id']}:v1", name, strip_right, taken=0, style="P", title=head, subs=subs, body=body,
                credit=credit, age_line=False, max_crop=0.16)


def main():
    picrelay.run_main(NoaaPhotos())


if __name__ == "__main__":
    main()
