"""Feeds the Museum firmware (museum.yaml) through the shared picture relay (picrelay.py): public-domain paintings,
one at a time, from three open collections, taken in turn:

  The Met                    Open Access API (collectionapi.metmuseum.org), v1.1 search of European Paintings
                             and the American Wing's paintings, then each object; only isPublicDomain objects
                             whose objectName is Painting (Open Access images are CC0)
  Art Institute of Chicago   api.artic.edu search (is_public_domain, artwork type Painting) and its IIIF image
                             server (www.artic.edu/iiif/2); public-domain images are CC0
  Rijksmuseum                the keyless Linked Art data services (data.rijksmuseum.nl search, id.rijksmuseum.nl
                             objects; the old /api/<lang>/collection API that needed a key is gone, 410), images
                             from its IIIF server iiif.micr.io; only images marked Public Domain or CC0

Kept for a desk: paintings only, square-ish (width/height 0.55 to 1.8), not near-blank, and nothing whose title,
tags or subject terms mention nudes, violence, death or similar (a word list, see AVOID; the Rijksmuseum gives
no subject terms here, so only its titles are checked).

Ten pictures. The one on screen changes after it has been on screen for the interval chosen on the screen's settings
page (hold a finger still; 30 s to 1 day, 20 minutes unless changed; the device reports it as "i<seconds>" in its View
sensor). A new painting is fetched that much ahead of time that the last one took to fetch, so the change lands on
time even at 30 s. One that is never looked at changes after a day (or the interval, when that is longer). The last 600 artworks shown are not repeated. State (which artwork is in which slot, the
history) is kept in logs/pictures/museum/state.json, so a restart shows the same pictures. Images older than ten
days are pruned from the cache.

Run: uv run python -m sensecap.museum [--host sensecap-museum.local] [--print] [--once [--save DIR]]
"""
import asyncio
import json
import random
import re
import time
import unicodedata
from urllib.parse import quote

import numpy as np

from . import picrelay
from .picrelay import CACHE, Fetcher, Shot, Source

MET = "https://collectionapi.metmuseum.org/public/collection"
AIC = "https://api.artic.edu/api/v1"
AIC_IIIF = "https://www.artic.edu/iiif/2"
RIJKS_SEARCH = "https://data.rijksmuseum.nl/search/collection?type=painting&imageAvailable=true"
SLOTS = 10
ON_SCREEN = 20 * 60          # a picture changes after this long on screen, unless the screen asks for another interval
OFF_SCREEN = 24 * 3600       # and after this long anyway
MIN_IV, MAX_IV = 30, 7 * 86400   # intervals the screen may ask for (its settings page offers 30 s to 1 day)
HISTORY = 600
MONTH = 30 * 86400
FOREVER = 10 ** 9
AIC_FIELDS = ("id,title,artist_title,artist_display,date_display,medium_display,credit_line,image_id,"
              "is_public_domain,artwork_type_id,thumbnail,term_titles,subject_titles,short_description")
AVOID = re.compile(
    r"\b(nudes?|naked|nudity|bath|bathers?|bathing|venus|leda|danae|susanna|lucretia|cleopatra|odalisque|"
    r"toilet|toilette|nymphs?|satyrs?|bacchus|bacchanal|bacchante|diana|actaeon|adam|eve|temptation|rape|"
    r"abduction|sabine|crucifixion|crucified|cross|calvary|golgotha|thorns|mocking|ecce homo|agony|martyrs?|"
    r"martyrdom|massacre|battles?|war|wars|warriors?|death|dead|dying|deathbed|execution|executed|beheading|"
    r"decapitation|judith|holofernes|salome|baptist|sebastian|slaughter|slaughtered|murder|killing|killed|"
    r"corpse|skull|vanitas|flaying|hell|damned|inferno|lamentation|entombment|deposition|pieta|flagellation|"
    r"torture|wounded|blood|hunt|hunting|hunters?|game|prometheus|medusa|saturn|cain|abel|sacrifice|isaac|"
    r"samson|delilah|suicide|destruction|deluge|flood|storm|plague|shipwreck|wreck|disaster|violence|weapons?|erotic|sensuality|lovers)\b")


LETTERS = str.maketrans({"ø": "o", "Ø": "O", "æ": "ae", "Æ": "AE", "ß": "ss", "ł": "l", "Ł": "L", "đ": "d",
                         "œ": "oe", "Œ": "OE", "—": " - ", "–": "-", "‘": "'", "’": "'",
                         "“": '"', "”": '"'})


def parse_interval(words: list[str]) -> int | None:
    """The change interval in a View report's words ("i1800"), clamped to MIN_IV..MAX_IV; None when absent."""
    for w in words:
        if len(w) > 1 and w[0] == "i" and w[1:].isdigit():
            return max(MIN_IV, min(MAX_IV, int(w[1:])))
    return None


def due_in(interval: float, elapsed: float, lead: float) -> float:
    """Seconds until the picture on screen should be replaced: the interval less what it has been on screen and
    less the time a new painting takes to fetch (at most a third of the interval), never under 5 s."""
    return max(5.0, interval - min(lead, interval / 3) - elapsed)


def _clean(s) -> str:
    s = unicodedata.normalize("NFKD", str(s or "").translate(LETTERS))
    return re.sub(r"\s+", " ", "".join(c for c in s if not unicodedata.combining(c))).strip()


def _avoid(*texts) -> bool:
    return bool(AVOID.search(" ".join(_clean(t) for t in texts).lower()))


def _cut(s: str, n: int, at: str = " ") -> str:
    """s cut to n characters at the last `at` that fits, with "..." when anything was dropped."""
    s = _clean(s)
    if len(s) <= n:
        return s
    head = s[: n - 3]
    for sep in at:
        if sep in head:
            head = head[: head.rfind(sep)]
            break
    return head.rstrip(" ,;:") + "..."


def _surname(name: str) -> str:
    """The family name for the strip: "Vincent van Gogh" -> "VAN GOGH"; workshops and the like as given."""
    name = re.split(r"[,(]", _clean(name))[0].strip()
    w = name.split()
    if len(w) <= 1 or not w[0][:1].isupper() or name.lower().startswith(("workshop", "circle", "follower",
                                                                           "attributed", "school", "manner")):
        return name.upper()[:18] if len(name) <= 18 else ""
    out = [w[-1]]
    for x in reversed(w[1:-1]):
        if x.lower() in ("van", "von", "de", "da", "del", "della", "der", "den", "ter", "le", "la", "du", "di"):
            out.insert(0, x)
        else:
            break
    return " ".join(out).upper()[:18]


class Museum(Source):
    name = "museum"
    title = "MUSEUM"
    slots = [f"art{i + 1}" for i in range(SLOTS)]
    headers = {"AIC-User-Agent": "sensecap-firmware picture relay (https://github.com/ashtonwallen/sensecap-firmware)"}

    def __init__(self):
        self.state_p = CACHE / self.name / "state.json"
        self.state_p.parent.mkdir(parents=True, exist_ok=True)
        try:
            self.state = json.loads(self.state_p.read_text())
        except (OSError, ValueError):
            self.state = {}
        self.state.setdefault("slots", {})
        self.state.setdefault("history", [])
        self.state.setdefault("turn", 0)
        self.cur, self.cur_since = 0, time.time()
        self.on_screen = ON_SCREEN          # the interval the screen asked for
        self.lead = 5.0                     # seconds the last new painting took to fetch
        self.records: dict[str, dict] = {}
        self.pools: dict[str, list[str]] = {}
        self.rijks_next: str | None = RIJKS_SEARCH
        self.rijks_pages = 0
        self.rijks_ids: list[str] = []
        self.last_net = 0.0
        self.pruned = 0.0

    # ---- the relay's hooks -----------------------------------------------------------------------
    def on_view(self, cur):
        self.cur, self.cur_since = cur, time.time()

    def on_report(self, words):
        iv = parse_interval(words)
        if iv is None or iv == self.on_screen:
            return None
        picrelay.log.info("change interval: %d s", iv)
        self.on_screen = iv
        return [self.cur]           # look again now: the painting on screen may be due already

    def _off_screen(self) -> float:
        return max(OFF_SCREEN, self.on_screen)

    def interval(self, i, on_screen):
        s = self.state["slots"].get(str(i))
        if not s:
            return 120 if not on_screen else 30
        if on_screen:
            return due_in(self.on_screen, time.time() - max(s["at"], self.cur_since), self.lead)
        return max(60, min(3600, self._off_screen() - (time.time() - s["at"])))

    def _due(self, i) -> bool:
        s = self.state["slots"].get(str(i))
        if not s:
            return True
        age = time.time() - s["at"]
        if i == self.cur:
            return due_in(self.on_screen, time.time() - max(s["at"], self.cur_since), self.lead) <= 5
        return age >= self._off_screen()

    def _save(self):
        self.state["history"] = self.state["history"][-HISTORY:]
        self.state_p.write_text(json.dumps(self.state))

    async def fetch(self, f: Fetcher, i: int):
        self._prune()
        s = self.state["slots"].get(str(i))
        if s and not self._due(i):
            try:
                rec = await self.record(f, s["id"])
                if rec:
                    im = await self._img(f, rec["image"])
                    return self.shot(rec, im)
            except Exception as exc:
                picrelay.log.info("%s: %s; picking another", s["id"], exc)
        taken = {v["id"] for k, v in self.state["slots"].items() if k != str(i)}
        t0 = time.time()
        for _ in range(3):
            museum = ["met", "aic", "rijks"][self.state["turn"] % 3]
            self.state["turn"] += 1
            try:
                got = await self.pick(f, museum, taken)
            except Exception as exc:
                picrelay.log.warning("%s: %s", museum, exc)
                got = None
            if got:
                rec, im = got
                if i == self.cur:
                    self.lead = 0.5 * self.lead + 0.5 * min(120.0, time.time() - t0)
                self.state["slots"][str(i)] = {"id": rec["id"], "at": time.time()}
                self.state["history"].append(rec["id"])
                self._save()
                picrelay.log.info("%s: %s, %s", self.slots[i], rec["title"], rec["museum"])
                return self.shot(rec, im)
        return None

    def shot(self, rec, im) -> Shot:
        artist = re.split(r"\s*\(", rec["artist"])[0]
        subs = [s for s in (_cut(artist, 37), _cut(rec["date"], 37), _cut(rec["medium"], 37, ",; "),
                            rec["museum"]) if s]
        # The strip holds about 36 characters: the title and the artist's name when both fit, else the title.
        place, title = _surname(rec["artist"]), rec["title"]
        if len(title) + 2 + len(place) > 36:
            place = ""
        name = title if len(title) <= 26 else _cut(title, 26)
        return Shot(im, rec["id"], name, place, taken=0, style="P",
                    title=rec["title"], subs=subs, body=rec.get("body", ""), credit=_cut(rec["credit"], 72),
                    age_line=False, max_crop=0.06)

    # ---- choosing ---------------------------------------------------------------------------------
    async def pick(self, f: Fetcher, museum: str, taken: set):
        hist = set(self.state["history"][-HISTORY:]) | taken
        for _ in range(8):
            ids = [x for x in await self.pool(f, museum) if x not in hist]
            if not ids:
                self.pools.pop(museum, None)
                continue
            oid = random.choice(ids)
            hist.add(oid)
            rec = await self.record(f, oid)
            if not rec:
                continue
            im = await self._img(f, rec["image"])
            w, h = im.size
            if not 0.55 <= w / h <= 1.8 or max(w, h) < 400 or self._blank(im):
                picrelay.log.info("skipping %s (%dx%d)", rec["title"], w, h)
                continue
            return rec, im
        return None

    @staticmethod
    def _blank(im) -> bool:
        g = np.asarray(im.convert("L").resize((64, 64)), dtype=np.float32) / 255
        return float(g.std()) < 0.05

    async def pool(self, f: Fetcher, museum: str) -> list[str]:
        if self.pools.get(museum):
            return self.pools[museum]
        ids = []
        if museum == "met":
            for dept, extra in ((11, {}), (1, {"medium": "Paintings"})):
                first = await self._get(f, "json", f"{MET}/v1.1/search", MONTH, hasImages="true",
                                        departmentId=str(dept), q="*", limit="100", offset="0", **extra)
                pages = max(1, min(40, (first.get("total") or 0) // 100))
                off = random.randrange(pages) * 100
                d = first if off == 0 else await self._get(
                    f, "json", f"{MET}/v1.1/search", MONTH, hasImages="true", departmentId=str(dept), q="*",
                    limit="100", offset=str(off), **extra)
                ids += [f"met:{x}" for x in d.get("objectIDs") or []]
        elif museum == "aic":
            q = ("query[bool][must][][term][is_public_domain]=true&query[bool][must][][term][artwork_type_id]=1"
                 f"&fields={AIC_FIELDS}&limit=100&page=")
            first = await self._get(f, "json", f"{AIC}/artworks/search?{q}1", MONTH)
            pages = max(1, min(10, first.get("pagination", {}).get("total_pages", 1)))   # deeper pages: 403
            p = random.randrange(1, pages + 1)
            d = first if p == 1 else await self._get(f, "json", f"{AIC}/artworks/search?{q}{p}", MONTH)
            for x in d.get("data") or []:
                k = f"aic:{x['id']}"
                self.records[k] = self._aic(x)
                if self.records[k]:
                    ids.append(k)
        else:
            # The search pages only chain forwards (ordered by id): read up to 12 of them (1200 paintings),
            # cached for a month, then sample from all of them.
            want = min(12, self.rijks_pages + (6 if not self.rijks_pages else 2))
            while self.rijks_next and self.rijks_pages < want:
                d = await self._get(f, "json", self.rijks_next, MONTH)
                self.rijks_next = (d.get("next") or {}).get("id")
                self.rijks_pages += 1
                self.rijks_ids += ["rijks:" + x["id"].rsplit("/", 1)[1] for x in d.get("orderedItems") or []]
            ids = list(self.rijks_ids)
        self.pools[museum] = ids
        return ids

    # ---- records ------------------------------------------------------------------------------------
    async def record(self, f: Fetcher, oid: str) -> dict | None:
        if oid in self.records:
            return self.records[oid]
        museum, n = oid.split(":", 1)
        rec = None
        if museum == "met":
            d = await self._get(f, "json", f"{MET}/v1/objects/{n}", FOREVER)
            rec = self._met(d)
        elif museum == "aic":
            d = await self._get(f, "json", f"{AIC}/artworks/{n}?fields={AIC_FIELDS}", FOREVER)
            rec = self._aic(d.get("data") or {})
        elif museum == "rijks":
            d = await self._get(f, "json", f"https://id.rijksmuseum.nl/{n}", FOREVER)
            rec = self._rijks(d, n)
        self.records[oid] = rec
        return rec

    @staticmethod
    def _met(d) -> dict | None:
        img = d.get("primaryImageSmall") or d.get("primaryImage")
        if not d.get("isPublicDomain") or not img or d.get("objectName") != "Painting":
            return None
        tags = " ".join(t.get("term", "") for t in d.get("tags") or [])
        if _avoid(d.get("title"), tags):
            return None
        return {"id": f"met:{d['objectID']}", "title": _clean(d.get("title")) or "Untitled",
                "artist": _clean(d.get("artistDisplayName")) or _clean(d.get("culture")),
                "date": _clean(d.get("objectDate")), "medium": _clean(d.get("medium")),
                "museum": "The Met, New York", "image": img,
                "body": _clean(d.get("artistDisplayBio")),
                "credit": f"{_clean(d.get('creditLine'))}. Open Access, CC0"}

    @staticmethod
    def _aic(x) -> dict | None:
        if not x.get("image_id") or not x.get("is_public_domain") or x.get("artwork_type_id") not in (1, None):
            return None
        t = x.get("thumbnail") or {}
        if t.get("width") and t.get("height") and not 0.55 <= t["width"] / t["height"] <= 1.8:
            return None
        if _avoid(x.get("title"), " ".join(x.get("term_titles") or []), " ".join(x.get("subject_titles") or [])):
            return None
        lines = [s.strip() for s in str(x.get("artist_display") or "").split("\n") if s.strip()]
        body = _clean(re.sub(r"<[^>]+>", " ", x.get("short_description") or ""))
        if lines[1:]:
            body = (lines[1] + ". " + body).strip() if not body else body
        return {"id": f"aic:{x['id']}", "title": _clean(x.get("title")) or "Untitled",
                "artist": _clean(x.get("artist_title")) or (lines[0] if lines else ""),
                "date": _clean(x.get("date_display")), "medium": _clean(x.get("medium_display")),
                "museum": "Art Institute of Chicago",
                "image": f"{AIC_IIIF}/{x['image_id']}/full/843,/0/default.jpg", "body": body,
                "credit": f"{_clean(x.get('credit_line'))}. CC0"}

    @staticmethod
    def _rijks(d, n) -> dict | None:
        EN, NL = "300388277", "300388256"

        def lang(o):
            return " ".join(l.get("id", "") for l in o.get("language") or [])

        def kinds(o):
            return " ".join(c.get("id", "") for c in o.get("classified_as") or [])

        img, free = None, False
        for s in d.get("subject_of") or []:
            for dc in s.get("digitally_carried_by") or []:
                for ap in dc.get("access_point") or []:
                    if "iiif.micr.io" in ap.get("id", ""):
                        img = ap["id"].split("/full/")[0] + "/full/1000,/0/default.jpg"
                        lic = " ".join(f"{r.get('_label', '')} {r.get('content', '')}" for r in dc.get("referred_to_by") or [])
                        free = "Public Domain" in lic or "publicdomain" in lic
        if not img or not free:
            return None
        names = [x for x in d.get("identified_by") or [] if x.get("type") == "Name"]
        title = next((x["content"] for x in names if EN in lang(x)), None) or next(
            (x["content"] for x in names), "Untitled")
        prod = d.get("produced_by") or {}
        artist = ""
        for part in prod.get("part") or [prod]:
            for who in part.get("carried_out_by") or []:
                artist = next((x["@value"] for x in who.get("notation") or [] if x.get("@language") == "en"), "")
                if artist:
                    break
            if artist:
                break
        if not artist:   # attributions ("painter: workshop of X, place") are only given as statements
            said = []

            def walk(o):
                if isinstance(o, dict):
                    if "300435416" in kinds(o) and EN in lang(o) and "rejected" not in o.get("content", ""):
                        said.append(o.get("content", ""))
                    for v in o.values():
                        walk(v)
                elif isinstance(o, list):
                    for v in o:
                        walk(v)
            walk(prod)
            if said:
                artist = said[0].split(": ", 1)[-1].split(",")[0].strip()
        span = prod.get("timespan") or {}
        date = next((x["content"] for x in span.get("identified_by") or [] if EN in lang(x)), "")
        medium = credit = body = ""
        for r in d.get("referred_to_by") or []:
            if EN not in lang(r):
                continue
            if "300435429" in kinds(r) and not medium:
                medium = r.get("content", "")
            elif "300026687" in kinds(r) and not credit:
                credit = r.get("content", "")
        for s in d.get("subject_of") or []:
            if EN in lang(s):
                for part in s.get("part") or []:
                    if part.get("content") and not body:
                        body = part["content"]
        if _avoid(title):
            return None
        return {"id": f"rijks:{n}", "title": _clean(title), "artist": _clean(artist), "date": _clean(date),
                "medium": _clean(medium).capitalize(), "museum": "Rijksmuseum, Amsterdam", "image": img,
                "body": _clean(body), "credit": (_clean(credit) + ". " if credit else "") + "Public domain"}

    # ---- network --------------------------------------------------------------------------------------
    async def _get(self, f: Fetcher, kind: str, url: str, max_age=FOREVER, **params):
        """A polite request: at least two seconds after the last one that went to the network."""
        full = str(picrelay.httpx.URL(url, params=params)) if params else url
        body_p, meta_p = f._paths(full)
        if not (body_p.exists() and meta_p.exists() and time.time() - body_p.stat().st_mtime < max_age):
            wait = self.last_net + 2 - time.time()
            if wait > 0:
                await asyncio.sleep(wait)
            self.last_net = time.time()
        if kind == "json":
            return await f.json(url, max_age, **params)
        return (await f.image(url, max_age, **params))[0]

    async def _img(self, f: Fetcher, url: str):
        return await self._get(f, "image", quote(url, safe=":/?=&,%"), FOREVER)

    def _prune(self):
        """Once a day: drop cached images not used for ten days (records and search pages stay)."""
        if time.time() - self.pruned < 86400:
            return
        self.pruned = time.time()
        for p in (CACHE / self.name).glob("*.bin"):
            try:
                if time.time() - p.stat().st_mtime > 10 * 86400:
                    with open(p, "rb") as fh:
                        if fh.read(3) == b"\xff\xd8\xff":
                            p.unlink()
                            p.with_suffix(".json").unlink(missing_ok=True)
            except OSError:
                pass


def main():
    picrelay.run_main(Museum())


if __name__ == "__main__":
    main()
