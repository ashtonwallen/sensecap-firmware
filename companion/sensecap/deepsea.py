"""Feeds the Deep Sea firmware (deepsea.yaml) through the shared picture relay (picrelay.py): still images from NOAA
Ocean Exploration's recent expeditions, most of them frames from its ROV dives, in groups by what they show.

  Source     NOAA Ocean Exploration's multimedia library, read through the site's public WordPress API
             (oceanexplorer.noaa.gov/wp-json/wp/v2/multimedia): each entry has a title, NOAA's caption, a credit
             line, topic tags, the dive it came from (a "dive" term such as "Dive 03 (EX2606)") and the expedition
             it belongs to. Expedition names and dates come from /wp-json/wp/v2/expedition/<id>, dive names from
             /wp-json/wp/v2/dive. Works of NOAA staff are in the public domain in the United States, so only pictures
             whose credit line names NOAA (or another US federal agency) first are used; a picture credited to a
             person, a contractor or a partner such as Ocean Exploration Trust is left out. Each card keeps the
             credit line.
  Groups     FISH, CREATURES (other animals), CORALS + SPONGES, VENTS + GEOLOGY (hydrothermal vents, cold seeps,
             rocks and seamounts) and SHIPWRECKS (maritime heritage), PER_GROUP pictures each, newest first, ROV
             dive frames before other photos. Photos of people, ships, robots, maps, samples and sonar are left out
             (by topic and by words in the title), and so are videos and wallpapers.
  Requests   the five topic lists (100 newest entries each) twice a day, the expedition and dive names once a
             month, and each picture once (kept for good under logs/pictures/deepsea/). At most one request a
             second goes to the network.

New pictures arrive at the top of a group as NOAA posts them, so a group's order shifts by one or two when that
happens.

Run: uv run python -m sensecap.deepsea [--host sensecap-deepsea.local] [--print] [--once [--save DIR]]
"""
from __future__ import annotations

import asyncio
import html
import re
import time

import httpx

from . import picrelay
from .common import clean
from .picrelay import Fetcher, Shot, Source

API = "https://oceanexplorer.noaa.gov/wp-json/wp/v2"
LIST_AGE = 12 * 3600
NAME_AGE = 30 * 86400
KEEP = 10 ** 9
GAP = 1.0
PER_GROUP = 12
FIELDS = "id,date,title,content,dive,topic,acf.type,acf.credit,acf.relationships,yoast_head_json.og_image"

# WordPress topic ids on oceanexplorer.noaa.gov (wp-json/wp/v2/topic).
T_LIFE, T_CORAL, T_INVERT, T_FISH = 15, 16, 17, 38
T_SEEP, T_GEO, T_SEAMOUNT, T_VENT = 20, 21, 34, 41
T_TECH, T_OUTREACH, T_MAPPING, T_ROBOTS, T_WRECK = 18, 25, 24, 19, 32

# Groups in picker order: key, name, colour, the topics whose lists are read for it.
GROUPS = [
    ("fish", "FISH", 0x4FA3D8, [T_FISH]),
    ("creatures", "CREATURES", 0xE0904A, [T_INVERT]),
    ("corals", "CORALS + SPONGES", 0xE06A8A, [T_CORAL]),
    ("geology", "VENTS + GEOLOGY", 0xC9A86A, [T_VENT, T_SEEP, T_GEO, T_SEAMOUNT]),
    ("wrecks", "SHIPWRECKS", 0x8C9AA8, [T_WRECK]),
]

NOT_A_SUBJECT = re.compile(
    r"\b(maps?|mapped|mapping|team|crew|scientists?|teachers?|students?|workshop|interns?|aboard|deck|lab|"
    r"samples?|sampling|core|cores|push core|collect(?:ed|ing|ion)?|recover(?:y|ed|ing)?|deploy(?:ment|ed|ing)?|"
    r"launch(?:ed|ing)?|summary|mission|video|sonar|multibeam|sas|imagery|data|xbts?|ctd|rosette|auv|rov|"
    r"deep discoverer|seirios|okeanos explorer|ship|small boat|sunset|sunrise|rainbow|control room|"
    r"wallpaper|infographic|illustration|diagram|graphic|poster|logo|charts?|nautilus|drix|vessel|divers?|3d|reconstruction|cross-sectional|cross-section|models?|render(?:ing)?)\b", re.I)
CORAL_WORDS = re.compile(r"\b(corals?|sponges?|sea pens?|gorgonians?|octocorals?|zoanthids?|bamboo|"
                         r"antipatharians?|paragorgia|primnoid|isidid|sea fans?|sea whips?|bubblegum)\b", re.I)
MONTHS = ["JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"]
FULL_MONTHS = ["january", "february", "march", "april", "may", "june", "july", "august", "september", "october",
               "november", "december"]


# ---- parsing (no network) ---------------------------------------------------------------------------------------
def plain(s: str) -> str:
    """HTML to plain text: tags dropped, entities decoded, single spaces."""
    s = re.sub(r"</?(?:i|em|b|strong|span|a|sup|sub)\b[^>]*>", "", s or "")   # inline: no space ("<i>Senator</i>'s")
    s = re.sub(r"<[^>]+>", " ", s)
    s = html.unescape(s)
    s = re.sub(r"\s+", " ", s).strip()
    return re.sub(r"\s+([,.;:!?)])", r"\1", s)


FEDERAL = re.compile(r"^(NOAA\b|National Oceanic|U\.?S\.? (Coast Guard|Navy|Geological Survey)|USGS\b|"
                     r"Bureau of Ocean Energy|BOEM\b|National Park Service)", re.I)


def public_domain(credit: str) -> bool:
    """Only pictures credited first to NOAA (or another US federal agency) are used: those are public domain.
    Pictures credited to a person, a contractor or a partner (Ocean Exploration Trust, a university) may not be."""
    c = re.sub(r"^\s*(image|photo|video)?\s*(courtesy of|credit:?)\s*", "", plain(credit), flags=re.I)
    if re.search(r"ocean exploration trust|schmidt ocean|copyright|all rights|\(c\)|©", c, re.I):
        return False
    return bool(FEDERAL.match(c.strip()))


def kind_of(item: dict) -> str | None:
    """Which group an entry belongs in, or None when it isn't a picture of an animal, the seafloor or a wreck."""
    acf = item.get("acf") or {}
    if acf.get("type") != "image":
        return None
    og = ((item.get("yoast_head_json") or {}).get("og_image") or [{}])[0]
    if not og.get("url") or (og.get("width") or 0) < 800:
        return None
    topics = set(item.get("topic") or [])
    title = plain((item.get("title") or {}).get("rendered", ""))
    if topics & {T_OUTREACH, T_MAPPING, T_ROBOTS} or NOT_A_SUBJECT.search(title):
        return None
    if not public_domain(acf.get("credit") or ""):
        return None
    if T_WRECK in topics:
        return "wrecks"
    if T_CORAL in topics or CORAL_WORDS.search(title):
        return "corals"
    if T_FISH in topics:
        return "fish"
    if topics & {T_INVERT, T_LIFE}:
        return "creatures"
    if topics & {T_VENT, T_SEEP, T_GEO, T_SEAMOUNT}:
        return "geology"
    return None


def depth_text(caption: str) -> str:
    """The depth NOAA's caption gives: "1,400 M (4,593 FT)", or "" when it gives none. A number of metres right
    after "depth" or "deep" wins; otherwise the first "N meters" in the caption."""
    s = caption or ""
    pat = r"(\d{1,2},\d{3}|\d{2,5})\s*(?:meters|metres|m)\b(?:\s*\(\s*(\d{1,2},\d{3}|\d{2,5})\s*(?:feet|ft)\s*\))?"
    m = re.search(r"(?:depth|deep|depths)\D{0,25}?" + pat, s, re.I) or re.search(pat + r"(?=[^.]{0,20}\b(?:deep|depth))", s, re.I)
    if not m:
        return ""
    metres = int(m.group(1).replace(",", ""))
    if not 20 <= metres <= 11000:
        return ""
    feet = m.group(2) or f"{round(metres * 3.28084):,}"
    return f"{metres:,} M ({feet} FT)"


def dive_number(dive_name: str) -> tuple[str, str]:
    """"Dive 03 (EX2606)" -> ("03", "EX2606"); ("", "") when it isn't one."""
    m = re.match(r"\s*Dive\s+(\d+)\s*(?:\(([^)]+)\))?", dive_name or "", re.I)
    return (m.group(1), (m.group(2) or "").strip()) if m else ("", "")


def expedition_parts(title: str) -> tuple[str, str, str]:
    """"2026 American Samoa ROV + Mapping Exploration (EX2606)" -> ("2026", "American Samoa ROV + Mapping",
    "EX2606"): the year, the name without year, code or a trailing Exploration/Expedition, and the code."""
    t = plain(title)
    code = ""
    m = re.search(r"\(([A-Z]{1,4}\d{3,5}[A-Z]?)\)\s*$", t)
    if m:
        code, t = m.group(1), t[: m.start()].strip()
    year = ""
    m = re.match(r"(\d{4})\s+", t) or re.search(r"\s+(\d{4})$", t)
    if m:
        year = m.group(1)
        t = (t[: m.start()] + t[m.end():]).strip()
    t = re.sub(r"\s+(Exploration|Expedition)$", "", t).strip(" :-")
    return year, t, code


def place_name(name: str) -> str:
    """The place in an expedition name: "American Samoa ROV + Mapping" -> "American Samoa", "Seascape Alaska 5:
    Gulf of Alaska Remotely Operated Vehicle Exploration and Mapping" -> "Gulf of Alaska", "Guam: A Biogeographic
    ..." -> "Guam", "ROV Shakedown" -> "" (no place in it)."""
    t = name
    if ":" in name:   # the part after the colon, unless it is a sentence ("A ...", "The ...")
        before, after = (x.strip() for x in name.split(":", 1))
        t = before if re.match(r"(A|An|The)\s", after) else after
    t = re.sub(r"^(Exploring|Exploration of|Explore|Investigating|Mapping|Deepwater Wonders of|Deep-Sea Wonders of)"
               r"\s+(the\s+)?", "", t, flags=re.I)
    t = re.split(r"(?:^|\s+)(?:ROV\b|AUV\b|Remotely Operated|\+|and Mapping|Mapping|Exploration|Expedition|"
                 r"Telepresence|Shakedown|Transit)", t, maxsplit=1, flags=re.I)[0]
    t = re.sub(r"\b(19|20)\d\d\b", "", t)
    return re.sub(r"\s+", " ", t).strip(" ,:-")


def name_line(name: str, code: str, room: int = 37) -> str:
    """The expedition's name for the card, whole when it fits, else its place, with the code when that fits."""
    n = clean(name.upper(), 200)
    if len(n) > room and ":" in n and len(n.split(":", 1)[1].strip()) <= room:
        n = n.split(":", 1)[1].strip()
    if len(n) > room:
        n = clean(place_name(name).upper(), 200)[:room] or n[: room - 3].rsplit(" ", 1)[0] + "..."
    if code and code not in n and len(n) + 2 + len(code) <= room:
        n += f", {code}"
    return n


def date_range(excerpt: str, year: str) -> str:
    """"From August 20 to September 17, ..." + "2026" -> "AUG 20 - SEP 17, 2026"; the year alone when the
    expedition's summary gives no dates (a post's own date is when it went online, not when the dive was)."""
    t = plain(excerpt).lower()
    mon = "|".join(FULL_MONTHS)
    m = re.search(rf"({mon})\s+(\d{{1,2}})(?:,\s*(\d{{4}}))?\s*(?:-|–|to|through|and)\s*(?:({mon})\s+)?(\d{{1,2}})"
                  rf"(?:,\s*(\d{{4}}))?", t)
    if m:
        m1 = MONTHS[FULL_MONTHS.index(m.group(1))]
        m2 = MONTHS[FULL_MONTHS.index(m.group(4))] if m.group(4) else m1
        y = m.group(6) or m.group(3) or year
        a, b = f"{m1} {int(m.group(2))}", f"{m2} {int(m.group(5))}"
        return f"{a} - {b}" + (f", {y}" if y else "")
    return year


def strip_place(place: str, dive: str, code: str) -> str:
    """The strip's right side, 18 characters at most: "GUAM, DIVE 4" when it fits, else the place alone
    ("COOK ISLANDS"), else "EX2606, DIVE 3"."""
    place = clean(place.upper(), 60)
    n = str(int(dive)) if dive.isdigit() else dive
    if dive:
        for s in (f"{place}, DIVE {n}" if place else "", place, f"{code}, DIVE {n}" if code else "", f"DIVE {n}"):
            if s and len(s) <= 18:
                return s
    return place if len(place) <= 18 else place[:19].rsplit(" ", 1)[0].rstrip(" ,")


def creature_name(title: str) -> str:
    """The entry's title as a strip name: plain, upper case, without a trailing dive note."""
    t = plain(title)
    t = re.sub(r"\s*\(?(on|during)?\s*Dive\s+\d+\)?\s*$", "", t, flags=re.I)
    return clean(t.upper(), 80)


def choose(items: list[dict], n: int, per_expedition: int = 4) -> list[dict]:
    """n entries for a group: ROV dive frames first, newest first, one per title and dive (NOAA posts some
    pictures twice), and at most per_expedition from one expedition until the others run out."""
    items = sorted(items, key=lambda it: (bool(it.get("dive")), it.get("date", "")), reverse=True)
    seen, uniq = set(), []
    for it in items:
        key = (creature_name((it.get("title") or {}).get("rendered", "")), tuple(it.get("dive") or []))
        if key not in seen:
            seen.add(key)
            uniq.append(it)

    def where(it):
        rel = (it.get("acf") or {}).get("relationships")
        return rel[0] if isinstance(rel, list) and rel else None

    out, count, rest = [], {}, []
    for it in uniq:
        w = where(it)
        if w is None or count.get(w, 0) < per_expedition:
            count[w] = count.get(w, 0) + 1
            out.append(it)
        else:
            rest.append(it)
    out = (out + rest)[:n]
    return sorted(out, key=lambda it: (bool(it.get("dive")), it.get("date", "")), reverse=True)


# ---- the source ---------------------------------------------------------------------------------------------------
class DeepSea(Source):
    name = "deepsea"
    title = "DEEP SEA"

    def __init__(self, per_group: int = PER_GROUP):
        self.per = per_group
        self.slots = [f"{k}{n + 1}" for k, _, _, _ in GROUPS for n in range(per_group)]
        self.groups = [(name, colour, gi * per_group, per_group) for gi, (_, name, colour, _) in enumerate(GROUPS)]
        self.picks: dict[str, list[dict]] = {}
        self.listed_at = 0.0
        self.dives: dict[int, str] = {}
        self.expeditions: dict[int, dict] = {}
        self.lock = asyncio.Lock()
        self.net_lock = asyncio.Lock()
        self.last_net = 0.0

    def interval(self, i, on_screen):
        return 6 * 3600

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
        return self._ring(cur) + [j for j in range(len(self.slots)) if j // self.per != cur // self.per]

    def on_view(self, cur):
        return self._ring(cur)[1:3]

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

    async def refresh(self, f: Fetcher):
        """The topic lists, sorted into groups (twice a day), and the names they refer to."""
        async with self.lock:
            if self.picks and time.time() - self.listed_at < LIST_AGE:
                return
            seen: dict[int, dict] = {}
            for _, _, _, topics in GROUPS:
                try:
                    lst = await self._net(f, f"{API}/multimedia", LIST_AGE, "json", topic=",".join(map(str, topics)),
                                          per_page="100", _fields=FIELDS)
                except Exception as exc:
                    picrelay.log.warning("list %s: %s", topics, exc)
                    continue
                for it in lst:
                    seen.setdefault(it["id"], it)
            if not seen:
                return
            picks = {k: [] for k, _, _, _ in GROUPS}
            for it in seen.values():
                k = kind_of(it)
                if k:
                    picks[k].append(it)
            for k in picks:
                picks[k] = choose(picks[k], self.per)
            await self._names(f, [it for v in picks.values() for it in v])
            self.picks, self.listed_at = picks, time.time()
            picrelay.log.info("deep sea: %s", ", ".join(f"{k} {len(v)}" for k, v in picks.items()))

    async def _names(self, f: Fetcher, items: list[dict]):
        want = sorted({d for it in items for d in it.get("dive") or []} - set(self.dives))
        if want:
            try:
                ds = await self._net(f, f"{API}/dive", NAME_AGE, "json", include=",".join(map(str, want)),
                                     per_page="100", _fields="id,name")
                self.dives.update({d["id"]: plain(d["name"]) for d in ds})
            except Exception as exc:
                picrelay.log.info("dive names: %s", exc)
        for eid in sorted({(it.get("acf") or {}).get("relationships", [None])[0] if isinstance(
                (it.get("acf") or {}).get("relationships"), list) else None for it in items} - {None}):
            if eid in self.expeditions:
                continue
            try:
                self.expeditions[eid] = await self._net(f, f"{API}/expedition/{eid}", NAME_AGE, "json",
                                                        _fields="id,title,link,excerpt")
            except Exception as exc:     # a relationship can point at a page that isn't an expedition
                picrelay.log.info("expedition %s: %s", eid, exc)
                self.expeditions[eid] = {}

    async def fetch(self, f: Fetcher, i: int):
        await self.refresh(f)
        g, n = divmod(i, self.per)
        items = self.picks.get(GROUPS[g][0]) or []
        if n >= len(items):
            return None
        it = items[n]
        url = it["yoast_head_json"]["og_image"][0]["url"]
        im = await self._net(f, url, KEEP, "image")
        return self.shot(it, im, url)

    def shot(self, it: dict, im, url: str) -> Shot:
        acf = it.get("acf") or {}
        rel = acf.get("relationships")
        exp = self.expeditions.get(rel[0], {}) if isinstance(rel, list) and rel else {}
        return make_shot(it, im, url, exp, [self.dives.get(d, "") for d in it.get("dive") or []])


def make_shot(it: dict, im, url: str, exp: dict, dive_names: list[str]) -> Shot:
    acf = it.get("acf") or {}
    title = creature_name((it.get("title") or {}).get("rendered", ""))
    caption = plain((it.get("content") or {}).get("rendered", ""))
    caption = re.sub(r"\s*(Visit |Learn more|From: |Read more).*$", "", caption, flags=re.I)   # links at the end
    credit = plain(acf.get("credit") or "") or "NOAA Ocean Exploration"
    year, ename, code = expedition_parts((exp.get("title") or {}).get("rendered", ""))
    if not ename:     # no expedition record: the credit line names it ("NOAA Ocean Exploration, <expedition>")
        tail = credit.split(",", 1)[1].strip() if "," in credit else ""
        year, ename, code = expedition_parts(tail)
    dive, dcode = next((dive_number(d) for d in dive_names if dive_number(d)[0]), ("", ""))
    code = code or dcode
    if not dive:      # some pictures name their dive only in the caption
        m = re.search(r"\bDive (\d{1,2})\b", caption)
        dive = m.group(1).zfill(2) if m else ""
    # The year: the expedition's name, else its code (EX2606 is 2026), else the credit line. Never the post's
    # date, which is when the picture went online (some are years older).
    m = re.match(r"EX(\d\d)\d\d", code)
    year = year or (f"20{m.group(1)}" if m else "") or (re.search(r"\b(?:19|20)\d\d\b", credit) or [""])[0]
    when = date_range((exp.get("excerpt") or {}).get("rendered", ""), year)
    place = place_name(ename) if ename else ""
    subs = []
    if ename:
        subs.append(name_line(ename, code))
    head = f"DIVE {dive}" if dive else code
    subs.append(", ".join(x for x in (head, when) if x))
    if dive and code.startswith("EX"):
        subs.append("ROV DEEP DISCOVERER")     # every Okeanos Explorer (EX) dive is a Deep Discoverer dive
    depth = depth_text(caption)
    if depth:
        subs.append(f"DEPTH {depth}")
    return Shot(im, f"oe{it['id']}:{url}", title[:26] if len(title) <= 26 else title[:23].rstrip() + "...",
                strip_place(place or ("" if dive else code or year), dive, code), taken=0, style="P", title=title,
                subs=[s for s in subs if s], body=caption, credit=clean(credit.upper(), 74), age_line=False,
                max_crop=0.15)


def main():
    picrelay.run_main(DeepSea())


if __name__ == "__main__":
    main()
