"""Feeds the Old Newspapers firmware (newspapers.yaml) through the shared picture relay (picrelay.py): front
pages from this date 100 years ago, from the Library of Congress's Chronicling America.

  Papers     the loc.gov JSON API, issues for the date (www.loc.gov/collections/chronicling-america/?dl=issue),
             Maine papers first, then the rest of New England, then big-city dailies, then other English papers.
             When the date has fewer than four papers (Sundays), the day before fills in; the strip shows each
             paper's own date.
  Pictures   the LoC IIIF image service (tile.loc.gov/image-services/iiif/...), cut on the server: the whole
             page, and two zoomed windows.
  Headlines  the page's ALTO OCR (tile.loc.gov/storage-services/...xml): the largest type below the masthead is
             taken as the lead headline. Its text goes on the card only when it reads as words.

Each paper gives three pictures, in this order, because a full page is unreadable at 480 px:
  PAGE       the whole front page, letterboxed (the layout, the masthead, the big headlines)
  TOP        a window half the page wide around the lead headline (headlines and decks read well)
  STORY      a window a third of the page wide just under the lead headline (body type is readable)
Everything is greyscale newsprint: one-channel dithering along a paper-to-ink ramp (picrelay "tone").

Historic pages never change, so everything is cached on disk for good (logs/pictures/newspapers/). Requests are
spaced at least two seconds apart. Run:
  uv run python -m sensecap.newspapers [--host sensecap-newspapers.local] [--print] [--once [--save DIR]]
"""
import asyncio
import datetime as dt
import re
import statistics
import time
import xml.etree.ElementTree as ET
from zoneinfo import ZoneInfo

from . import picrelay
from .picrelay import AREA_H, AREA_W, Fetcher, Shot, Source

SEARCH = "https://www.loc.gov/collections/chronicling-america/"
TILE = "https://tile.loc.gov/"
PAPERS = 4
VIEWS = ["page", "top", "story"]
FOREVER = 10 ** 9
NEW_ENGLAND = {"new hampshire", "vermont", "massachusetts", "rhode island", "connecticut"}
BIG_CITIES = {"washington", "new york", "boston", "chicago", "philadelphia", "baltimore", "pittsburgh", "detroit",
              "cleveland", "st. louis", "saint louis", "indianapolis", "milwaukee", "minneapolis", "new orleans",
              "los angeles", "san francisco", "richmond", "montgomery", "atlanta"}
SMALL = {"a", "an", "and", "at", "for", "in", "of", "on", "the", "to", "by"}
NEWSPRINT = (0xEFE4CC, 0x1B1713)   # paper, ink: warm grey, close to a microfilm print


def title_case(s: str) -> str:
    words = s.split()
    return " ".join(w if (i and w.lower() in SMALL) else w[:1].upper() + w[1:] for i, w in enumerate(words))


def short_name(t: str) -> str:
    w = t.upper().split()
    while len(w) > 2 and w[0] in ("THE", "DAILY"):
        w = w[1:]
    return " ".join(w)


def fit_name(paper: str, suffix: str, room: int = 24) -> str:
    """Paper name plus the view word, cut at a word so it fits the strip beside the date."""
    words = paper.split()
    while words and len(" ".join(words + ([suffix] if suffix else []))) > room:
        words = words[:-1]
    return " ".join(words + ([suffix] if suffix else [])) or paper[:room]


QUOTES = str.maketrans({"‘": "'", "’": "'", "“": '"', "”": '"', "—": "-"})


def _good(t: str) -> bool:
    t = t.strip("\"'()[],.:;!?-")
    if re.fullmatch(r"\$?\d[\d,.]*%?|([A-Z]\.)+[A-Z]?|[A-Z]", t):
        return True
    if not re.fullmatch(r"([A-Z][a-z]+|[A-Z]+|[a-z]+)(['-]([A-Z][a-z]*|[A-Z]+|[a-z]+))*('s|'S)?", t):
        return False
    return bool(re.search(r"[aeiouyAEIOUY]", t)) or len(t) <= 2


def wordlike(text: str) -> float:
    """Share of tokens that look like real words (OCR noise gives fragments, stray symbols, vowel-less runs)."""
    toks = text.split()
    return sum(map(_good, toks)) / len(toks) if toks else 0


# ---- the page's OCR --------------------------------------------------------------------------------
def parse_alto(xml: bytes):
    """Page (w, h) and text blocks: box (x0, y0, x1, y1) as page fractions, lines as (height, text, bottom)."""
    root = ET.fromstring(xml)
    page = root.find(".//{*}Page")
    pw, ph = float(page.get("WIDTH")), float(page.get("HEIGHT"))
    blocks = []
    for b in root.findall(".//{*}TextBlock"):
        lines = []
        for ln in b.findall(".//{*}TextLine"):
            words = [s.get("SUBS_CONTENT") if s.get("SUBS_TYPE") == "HypPart1" else s.get("CONTENT", "")
                     for s in ln.findall("{*}String") if s.get("SUBS_TYPE") != "HypPart2"]
            h = float(ln.get("HEIGHT", 0))
            lines.append((h / ph, " ".join(w for w in words if w).translate(QUOTES),
                          (float(ln.get("VPOS", 0)) + h) / ph))
        if not lines:
            continue
        x, y = float(b.get("HPOS", 0)) / pw, float(b.get("VPOS", 0)) / ph
        blocks.append({"box": (x, y, x + float(b.get("WIDTH", 0)) / pw, y + float(b.get("HEIGHT", 0)) / ph),
                       "lines": lines})
    return (pw, ph), blocks


def find_lead(blocks, paper_title: str) -> dict | None:
    """The lead headline: the block in the top half, below the masthead, that starts with the largest clean
    type. Gives its box, where the headline and its decks end, the headline text (when it reads cleanly) and
    the middle of the story's column."""
    hs = [ln[0] for b in blocks for ln in b["lines"]]
    if len(hs) < 50:
        return None
    m = statistics.median(hs)
    mast = set(re.findall(r"[a-z]{4,}", paper_title.lower()))
    best, score = None, 0
    for b in blocks:
        x0, y0, x1, y1 = b["box"]
        text = " ".join(ln[1] for ln in b["lines"])
        big = max(ln[0] for ln in b["lines"][:2])   # a headline block starts with its headline
        if not (0.035 < y0 < 0.5) or big < 2.2 * m or len(text.split()) < 2:
            continue
        if wordlike(text) < 0.7 or set(re.findall(r"[a-z]{4,}", text.lower())) & mast:
            continue
        s = big * (1.15 if y0 < 0.25 else 1)
        if s > score:
            best, score = b, s
    if not best:
        return None
    lines = best["lines"]
    big = max(ln[0] for ln in lines[:2])
    head = [ln for ln in lines[:6] if ln[0] >= 0.7 * big]
    deck_end = head[-1][2]
    for ln in lines:                                   # decks: the type between headline and body size
        if ln[2] > deck_end and ln[0] > 1.4 * m:
            deck_end = ln[2]
        elif ln[2] > deck_end:
            break
    bx0, by0, bx1, by1 = best["box"]
    cx = (bx0 + bx1) / 2
    if bx1 - bx0 > 0.4:                                # a banner over several columns: follow the body text
        under = [b for b in blocks if deck_end - 0.01 < b["box"][1] < deck_end + 0.12 and len(b["lines"]) >= 4
                 and min(b["box"][2], bx1) - max(b["box"][0], bx0) > 0.02]
        if under:
            u = min(under, key=lambda b: (b["box"][1], b["box"][0]))
            cx = (u["box"][0] + u["box"][2]) / 2
    toks = re.sub(r"\s+", " ", " ".join(ln[1] for ln in head)).split()
    while toks and not _good(toks[-1]):
        toks.pop()
    while toks and not _good(toks[0]):
        toks.pop(0)
    text = " ".join(toks).strip(" -,.")
    if wordlike(text) < 0.85 or len(text) < 8:
        text = ""
    elif len(text) > 90:
        text = text[:87].rsplit(" ", 1)[0] + "..."
    return {"box": best["box"], "head_bottom": head[-1][2], "deck_end": deck_end, "text": text, "cx": cx}


# ---- the source -------------------------------------------------------------------------------------
class Newspapers(Source):
    name = "newspapers"
    title = "OLD NEWSPAPERS"
    slots = [f"paper{p + 1}-{v}" for p in range(PAPERS) for v in VIEWS]

    def __init__(self):
        self.day_papers: dict[str, list[dict]] = {}
        self.leads: dict[str, tuple] = {}
        self.last_net = 0.0

    def interval(self, i, on_screen):
        now = dt.datetime.now(ZoneInfo("America/New_York"))
        midnight = dt.datetime.combine(now.date() + dt.timedelta(days=1), dt.time(0, 2), now.tzinfo)
        return min(6 * 3600, max(60, (midnight - now).total_seconds()))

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
        if kind == "image":
            return (await f.image(url, max_age, **params))[0]
        return (await f.get(url, max_age, **params))[0]

    @staticmethod
    def target_day() -> dt.date:
        today = dt.datetime.now(ZoneInfo("America/New_York")).date()
        try:
            return today.replace(year=today.year - 100)
        except ValueError:   # 29 February
            return today.replace(year=today.year - 100, day=28)

    async def papers(self, f: Fetcher) -> list[dict]:
        day = self.target_day()
        k = day.isoformat()
        if k in self.day_papers:
            return self.day_papers[k]
        out, seen = [], set()
        for back in range(4):
            d = day - dt.timedelta(days=back)
            try:
                res = await self._get(f, "json", SEARCH, 7 * 86400 if back == 0 else FOREVER, fo="json", c="100",
                                      dl="issue", dates=d.isoformat(), at="results")
            except Exception as exc:
                picrelay.log.warning("issue list %s: %s", d, exc)
                continue
            found = []
            for r in res.get("results", []):
                m = re.search(r"/item/([^/]+)/(\d{4}-\d\d-\d\d)/ed-(\d+)/", r.get("id", ""))
                img = (r.get("image_url") or [""])[0]
                if not m or m.group(1) in seen or "/full/" not in img:
                    continue
                state = (r.get("location_state") or [""])[0]
                city = (r.get("location_city") or [""])[0]
                english = (r.get("language") or ["english"])[0] == "english"
                rank = 0 if state == "maine" else 1 if state in NEW_ENGLAND else 2 if city in BIG_CITIES else 3
                rank += 0 if english else 3
                name = re.split(r"\s*\(", r.get("title", ""))[0].strip() or "Newspaper"
                where = re.search(r"\(([^)]*)\)", r.get("title", ""))
                found.append({"lccn": m.group(1), "date": m.group(2), "rank": rank,
                              "service": img.split("/full/")[0], "name": title_case(name),
                              "where": f"{city.title()}, {state.title()}" if city and state else
                              (where.group(1) if where else ""),
                              "by": title_case((r.get("contributor") or [""])[0]),
                              "url": r.get("id", "").replace("http://", "https://")})
            found.sort(key=lambda p: (p["rank"], p["name"]))
            for p in found:
                seen.add(p["lccn"])
            out += found
            if len(out) >= PAPERS:
                break
        out.sort(key=lambda p: (p["date"] != day.isoformat(), p["rank"], p["name"]))
        out = out[:PAPERS]
        if out:
            self.day_papers = {k: out}
        return out

    async def lead(self, f: Fetcher, p: dict):
        """(page aspect w/h, lead headline or None) from the ALTO OCR, cached per page."""
        if p["service"] in self.leads:
            return self.leads[p["service"]]
        tail = p["service"].split("/iiif/", 1)[1]           # service:ndnp:me:batch...:0310
        url = TILE + "storage-services/" + tail.replace(":", "/") + ".xml"
        try:
            (pw, ph), blocks = parse_alto(await self._get(f, "bytes", url))
            r = (pw / ph, find_lead(blocks, p["name"]))
        except Exception as exc:
            picrelay.log.info("OCR for %s: %s", p["name"], exc)
            r = (0.74, None)
        self.leads[p["service"]] = r
        return r

    async def fetch(self, f: Fetcher, i: int):
        papers = await self.papers(f)
        pi, view = divmod(i, len(VIEWS))
        if pi >= len(papers):
            return None
        p = papers[pi]
        aspect, lead = await self.lead(f, p)
        if VIEWS[view] == "page":
            im = await self._get(f, "image", f"{p['service']}/full/,{AREA_H * 3}/0/default.jpg")
            what = "Front page"
        else:
            wf = 0.5 if VIEWS[view] == "top" else 1 / 3
            hf = wf * aspect * AREA_H / AREA_W
            if lead:
                bx0, by0, bx1, by1 = lead["box"]
                if VIEWS[view] == "top":
                    x0, y0 = (bx0 + bx1) / 2 - wf / 2, by0 - 0.012
                else:   # from the last deck line down: the start of the story in its column
                    x0, y0 = lead["cx"] - wf / 2, min(lead["deck_end"], lead["head_bottom"] + hf * 0.6) - 0.004
            else:   # no usable OCR: the lead story usually runs down the right-hand columns
                x0, y0 = (1 - wf, 0.08) if VIEWS[view] == "top" else (1 - wf, 0.08 + hf * 0.8)
            x0, y0 = min(max(0, x0), 1 - wf), min(max(0, y0), 1 - hf)
            region = f"pct:{x0 * 100:.2f},{y0 * 100:.2f},{wf * 100:.2f},{hf * 100:.2f}"
            im = await self._get(f, "image", f"{p['service']}/{region}/{AREA_W * 3},/0/default.jpg")
            what = "Front page, top, zoomed" if VIEWS[view] == "top" else "Front page, lead story, zoomed"
        day = dt.date.fromisoformat(p["date"])
        short = short_name(p["name"])
        headline = lead["text"] if lead else ""
        return Shot(im, f"{p['service']}#{VIEWS[view]}", fit_name(short, ["", "TOP", "STORY"][view]),
                    day.strftime("%b %d %Y").upper().replace(" 0", " "), taken=0, style="P",
                    title=p["name"], subs=[p["where"], f"{day:%A}, {day:%B} {day.day}, {day.year}", what],
                    body=f'Headline: "{headline}"' if headline else "",
                    credit="LoC Chronicling America" + (f". {p['by']}" if p["by"] else ""),
                    age_line=False, max_crop=0, dither="tone", tone=NEWSPRINT, linear=False)


def main():
    picrelay.run_main(Newspapers())


if __name__ == "__main__":
    main()
