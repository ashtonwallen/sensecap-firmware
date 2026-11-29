"""Feeds the Wikipedia Live firmware (wikilive.yaml): every Wikipedia edit as it happens.

Reads Wikimedia EventStreams, one long-lived Server-Sent Events connection, no key:
  stream.wikimedia.org/v2/stream/recentchange   every change on every Wikimedia wiki
  en.wikipedia.org/w/api.php?...siprop=statistics   English Wikipedia's article count, every 5 minutes
Only the language editions of Wikipedia are counted (not Wikidata, Commons and the rest). The whole stream is
tallied here; the screen gets a small, calm subset every 10 s.

Privacy: user names, IP addresses and temporary-account names are never shown, logged, stored or looked up.
Each edit is reduced on arrival to "registered", "anonymous" or "bot". To count how many different editors a
page has had, a salted hash of the name is kept in memory only, and the salt is new on every start.

What reaches the screen: article namespace only; titles the 5x7 font can draw (others are sent without a title
and shown as "ARTICLE IN JAPANESE"); nothing matching the block list; edit summaries only when they hold no
names, links, addresses, long numbers or anything else that looks personal. Every edit waits HOLD seconds first
and is dropped if it was reverted or the page deleted in that time, so most vandalism never arrives.

Lines sent to the `set_wikilive` action (tab-separated, in chunks under ESPHome's 32 KiB message cap):
  now   epoch utc_offset_s
  rate  edits_per_s_x10 edits_last_60s registered% anonymous% bot% editions_active new_articles_hour en_articles
  e     key wiki kind(A added, R removed, N new article, V revert) who(R registered, A anonymous, B bot)
        bytes_changed bytes_now epoch page_edits_last_hour minor title summary     (title empty: not drawable)
  m     kind(N new English article, C page passed n edits in an hour, A English article count) epoch wiki n title
  hc    scope(E English, A all languages)          the busy-page list for that scope follows
  h     scope key wiki edits editors trace title   last 30 min; trace = 15 two-minute counts, base 36
  w     wiki edits_per_min_x10 bot% anonymous% new_articles_hour     busiest editions, last 5 minutes
  tick  wiki:n,...            edits in the last cycle, for the map
  minh / minb   v,...         edits a minute by people / by bots, last 60 minutes (-1 = no reading)
  dayh / dayb   v,...         the same averaged over 10 minutes, last 24 hours

Run: uv run python -m sensecap.wikilive [--host sensecap-wikilive.local] [--print] [--once]
"""
import argparse
import asyncio
import codecs
import ipaddress
import json
import logging
import math
import os
import random
import re
import time
import unicodedata
import zlib
from collections import Counter, deque
from datetime import datetime

import httpx

from . import LOGS
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.wikilive")

STREAM = "https://stream.wikimedia.org/v2/stream/recentchange"
STATS = "https://en.wikipedia.org/w/api.php?action=query&meta=siteinfo&siprop=statistics&format=json"
STATE_FILE = LOGS / "wikilive_day.json"
UA = "sensecap-wikilive/1.0 (desk display; one recentchange connection, resumes with Last-Event-ID)"
CYCLE = 10          # seconds between messages to the screen
HOLD = 25           # seconds an edit waits, so one reverted straight away is never shown
SHOW = 7            # edits sent per cycle
CHUNK = 24_000      # bytes per message
NOT_EDITIONS = {"www", "test", "test2", "ten", "nostalgia", "wikimania", "species", "api"}

# Titles and summaries with these stay off the screen. Whole words, then fragments matched anywhere. rot13.
BLOCK_WORDS = codecs.decode(
    "frk frkl frkhny frkhnyvgl cbeab ahqr ahqrf ahqvgl anxrq rebgvp rebgvpn srgvfu oqfz nany nahf cravf intvan "
    "ihyin pyvgbevf betnfz frzra phz qvyqb ivoengbe rfpbeg oebgury fgevccre encr encvfg encrq vaprfg zvys obbo "
    "obbof gvg gvgf qvpx pbpx chffl juber fyhg nff nefr jnax jnaxre snt qlxr fcvp tbbx pbba cnxv puvax xvxr "
    "genaal ergneq ergneqrq fuvg fuvgr cvff ovgpu onfgneq phag gjng cevpx ubeal xvax xvaxl yrjq kkk "
    "znfgheongvba znfgheongr rwnphyngvba cebfgvghgr cebfgvghgvba crqbcuvyr crqbcuvyvn cnrqbcuvyr cnrqbcuvyvn "
    "zbyrfgngvba orfgvnyvgl arpebcuvyvn travgny travgnyf travgnyvn fpebghz grfgvpyr grfgvpyrf rerpgvba unaqwbo "
    "oybjwbo tnatonat betl guerrfbzr ohxxnxr pernzcvr ubbxre pnztvey baylsnaf", "rot13").split()
BLOCK_INSIDE = codecs.decode(
    "shpx cbea avtt uragnv snttbg zbgures oybjwbo pbpxfhpx wvmm crqbcu jrgonpx furznyr", "rot13").split()
_BLOCK = re.compile(r"(?<![a-z])(?:" + "|".join(BLOCK_WORDS) + r")(?:s|es|ed|ing|er|ers)?(?![a-z])|"
                    + "|".join(BLOCK_INSIDE))

# What pixels.h can draw, after accents are folded away.
_FONT = set("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 .,:!?-+/'%()")
_FOLD = {"‘": "'", "’": "'", "“": "'", "”": "'", '"': "'", "–": "-", "—": "-",
         "−": "-", " ": " ", "_": " ", "&": "+", "ß": "ss", "ø": "o", "Ø": "O",
         "ł": "l", "Ł": "L", "æ": "ae", "Æ": "AE", "œ": "oe", "Œ": "OE",
         "đ": "d", "Đ": "D", "ð": "d", "Ð": "D", "þ": "th", "Þ": "Th",
         "ı": "i", "…": "...", "«": "'", "»": "'", "„": "'", "·": "-", ";": ","}

# An edit summary that undoes another edit, in the larger editions' wording.
_REVERT = re.compile(
    r"^\W*(?:reverted|reverting|revert\b|undid|undo\b|rv[vt]?\b|restored revision|rollback|"
    r"änderung \d+ von|rückgängig|revert|révocation|annulation|bot : révocation|"
    r"deshecha|deshecho|revertid|se ha deshecho|annullat|rollback|desfeita|reversão|"
    r"wycofano|anulowanie|ongedaan|versie \d+ van|отмена|откат|"
    r"відкинуто|скасовано|"
    r"取り消し|差し戻し|回退|撤销|取消)", re.I)
_REVERT_ANY = re.compile(r"\b(?:reverted \d* ?edits?|undid revision|reverted good faith|rvv)\b", re.I)
# Anything in a summary that could be about a person or lead to one.
_PERSONAL = re.compile(
    r"@|https?:|www\.|\d{7,}|\b\d{1,3}(?:\.\d{1,3}){3}\b|\b[0-9a-f]{1,4}(?::[0-9a-f]{0,4}){3,}|~\d{4}|"
    r"(?:\+?\d[\s().-]?){7,}|\[\[[^\]|]*:|\b(?:user|utilisateur|benutzer|usuario|usuário|utente|gebruiker)\b|"
    r"special:|contributions|talk\b|\bby\s|\bthanks?\b|\bping\b|\bcc\b", re.I)


def drawable(text: str, limit: int) -> str:
    """The text as the screen font can draw it, or "" when it cannot (another script, symbols)."""
    text = "".join(_FOLD.get(c, c) for c in text)
    text = "".join(c for c in unicodedata.normalize("NFKD", text) if not unicodedata.combining(c))
    text = re.sub(r"\s+", " ", text).strip()
    if not text or any(c not in _FONT for c in text) or not any(c.isalnum() for c in text):
        return ""
    return text if len(text) <= limit else text[:limit - 3].rstrip() + "..."


def blocked(text: str) -> bool:
    low = "".join(c for c in unicodedata.normalize("NFKD", text.lower()) if not unicodedata.combining(c))
    return bool(_BLOCK.search(low.replace("_", " ")))


def summary(comment: str, user: str) -> str:
    """An edit summary fit for the card, or "" (most are dropped: names, links, numbers, other scripts)."""
    if not comment or len(comment) > 300 or (user and user.lower() in comment.lower()):
        return ""
    text = re.sub(r"/\*\s*(.*?)\s*\*/\s*", lambda m: m.group(1) + ": ", comment)   # /* Section */ fixed typo
    if _PERSONAL.search(text) or blocked(text):
        return ""
    text = re.sub(r"\[\[(?:[^\]|]*\|)?([^\]]*)\]\]", r"\1", text)
    text = drawable(text.strip(" :"), 96)
    return "" if _PERSONAL.search(text) else text


def editor_kind(user: str, bot: bool) -> str:
    if bot:
        return "B"
    if user.startswith("~"):                        # temporary account
        return "A"
    try:
        ipaddress.ip_address(user)
        return "A"
    except ValueError:
        return "R"


# ---- the tally -----------------------------------------------------------------------------------------
class Tally:
    """Everything counted from the stream. Times are the stream's own, so a replay after a reconnect is harmless."""

    def __init__(self):
        self.salt = os.urandom(16)
        self.clock = 0                              # newest event time seen
        self.first = 0                              # the minute the stream was joined in: never a whole one
        self.seconds = {}                           # second -> edits
        self.minutes = {}                           # minute -> [people, bots, new articles, registered, anonymous]
        self.day = {}                               # ten minutes -> [people sum, bots sum, minutes]
        self.wikis = {}                             # wiki -> {minute: [edits, bots, anonymous, new articles]}
        self.pages = {}                             # (wiki, title) -> deque of (time, editor hash, bot)
        self.held = deque()                         # edits waiting out HOLD
        self.held_by_page = {}
        self.ready = []                             # survived the hold, not yet offered to the screen
        self.ticks = Counter()
        self.milestones = []
        self.passed = {}                            # (wiki, title) -> (threshold, time) already announced
        self.articles = 0
        self.seen = self.counted = 0
        self.load()

    def load(self):
        try:
            saved = json.loads(STATE_FILE.read_text(encoding="utf-8"))
            self.day = {int(k): v for k, v in saved.get("day", {}).items()}
            self.articles = int(saved.get("articles", 0))
        except (OSError, ValueError):
            pass

    def save(self):
        ten = int(time.time() // 600)
        self.day = {k: v for k, v in self.day.items() if k > ten - 150}
        try:
            LOGS.mkdir(exist_ok=True)
            STATE_FILE.write_text(json.dumps({"day": self.day, "articles": self.articles}), encoding="utf-8")
        except OSError as exc:
            log.warning("could not save the day: %s", exc)

    def take(self, ev: dict):
        self.seen += 1
        server = ev.get("server_name") or ""
        if not server.endswith(".wikipedia.org"):
            return
        wiki = server[:-len(".wikipedia.org")]
        if wiki in NOT_EDITIONS or "." in wiki:
            return
        kind, title, ns = ev.get("type"), ev.get("title") or "", ev.get("namespace")
        ts = int(ev.get("timestamp") or 0)
        if not ts:
            return
        if kind == "log":
            if ev.get("log_type") == "delete":      # a page deleted while its edits wait: drop them
                for item in self.held_by_page.get((wiki, title), ()):
                    item["drop"] = True
            return
        if kind not in ("edit", "new"):
            return
        self.clock = max(self.clock, ts)
        self.first = self.first or ts // 60
        self.counted += 1
        user = str(ev.get("user") or "")
        who = editor_kind(user, bool(ev.get("bot")))
        editor = zlib.crc32(self.salt + user.encode("utf-8", "replace")) & 0xFFFFFF
        comment = ev.get("comment") or ""
        new_article = kind == "new" and ns == 0
        minute = ts // 60
        self.seconds[ts] = self.seconds.get(ts, 0) + 1
        m = self.minutes.setdefault(minute, [0, 0, 0, 0, 0])
        m[1 if who == "B" else 0] += 1
        m[2] += new_article
        m[3] += who == "R"
        m[4] += who == "A"
        w = self.wikis.setdefault(wiki, {}).setdefault(minute, [0, 0, 0, 0])
        w[0] += 1
        w[1] += who == "B"
        w[2] += who == "A"
        w[3] += new_article
        self.ticks[wiki] += 1
        if ns != 0:
            return
        length = ev.get("length") or {}
        old, new = int(length.get("old") or 0), int(length.get("new") or 0)
        key = (wiki, title)
        page = self.pages.setdefault(key, deque())
        page.append((ts, editor, who == "B"))
        people = sum(1 for t, _, b in page if not b and t > ts - 3600)
        for step in (100, 50, 25):                  # a page passing many edits in an hour
            if people >= step and who != "B":
                done = self.passed.get(key)
                if not done or done[0] < step or done[1] < ts - 3600:
                    self.passed[key] = (step, ts)
                    shown = drawable(title, 60)
                    if shown and not blocked(title):
                        self.milestones.append(("C", ts, wiki, step, shown))
                break
        revert = bool(_REVERT.search(comment) or _REVERT_ANY.search(comment))
        waiting = self.held_by_page.get(key)
        if waiting:
            for i, item in enumerate(waiting):      # undone by summary, or the page is back to its old size
                if revert or (item["delta"] and new == item["old"]):
                    for later in waiting[i:]:
                        later["drop"] = True
                    revert = True
                    break
        item = {"wiki": wiki, "title": title, "ts": ts, "who": who, "old": old, "new": new, "delta": new - old,
                "kind": "N" if kind == "new" else "V" if revert else "A" if new >= old else "R",
                "minor": bool(ev.get("minor")), "note": "" if revert else summary(comment, user), "drop": False}
        self.held.append(item)
        self.held_by_page.setdefault(key, []).append(item)

    def release(self):
        """Move edits that have waited HOLD seconds, and were not undone, to the ready list."""
        while self.held and self.held[0]["ts"] <= self.clock - HOLD:
            item = self.held.popleft()
            key = (item["wiki"], item["title"])
            waiting = self.held_by_page.get(key, [])
            if item in waiting:
                waiting.remove(item)
            if not waiting:
                self.held_by_page.pop(key, None)
            if item["drop"] or blocked(item["title"]):
                continue
            item["shown"] = drawable(item["title"], 60)
            self.ready.append(item)
            if item["kind"] == "N" and item["wiki"] == "en" and item["shown"] and item["who"] != "B":
                self.milestones.append(("N", item["ts"], "en", item["new"], item["shown"]))

    def page_edits(self, key, since):
        return sum(1 for t, _, _ in self.pages.get(key, ()) if t > since)

    def choose(self):
        """The few most interesting edits of the cycle: new articles, big changes, pages being worked on."""
        scored = []
        for item in self.ready:
            busy = self.page_edits((item["wiki"], item["title"]), self.clock - 3600)
            item["busy"] = busy
            s = min(12.0, math.log2(abs(item["delta"]) + 1)) + random.random() * 2
            s += (3 if item["who"] == "B" else 9) if item["kind"] == "N" else 2 if item["kind"] == "V" else 0
            s += min(8.0, 2 * math.log2(busy)) if busy >= 2 else 0
            s += -7 if item["who"] == "B" else 1 if item["who"] == "A" else 0
            s -= 2 if item["minor"] else 0
            s += 0 if item["shown"] else -5
            s += 1 if item["wiki"] == "en" else 0
            scored.append((s, item))
        self.ready = []
        scored.sort(key=lambda p: -p[0])
        english = [it for _, it in scored if it["wiki"] == "en" and it["who"] != "B"][:2]
        chosen, per_wiki, bots, blank = list(english), Counter(), 0, 0
        for _, it in scored:
            if len(chosen) >= SHOW:
                break
            if it in chosen:
                continue
            if per_wiki[it["wiki"]] >= (2 if it["wiki"] != "en" else 4 - len(english)):
                continue                            # a mix of editions, English at most four
            if it["who"] == "B" and bots >= 1:
                continue
            if not it["shown"] and blank >= 2:
                continue
            per_wiki[it["wiki"]] += 1
            bots += it["who"] == "B"
            blank += not it["shown"]
            chosen.append(it)
        chosen.sort(key=lambda it: it["ts"])
        return chosen

    def busy_pages(self, english: bool):
        """Pages several different people have edited in the last 30 minutes."""
        since, rows = self.clock - 1800, []
        for (wiki, title), page in self.pages.items():
            if len(page) < 3 or (english and wiki != "en") or page[-1][0] <= since:
                continue
            recent = [(t, e) for t, e, b in page if t > since and not b]
            editors = len({e for _, e in recent})
            if len(recent) < 3 or editors < 2:
                continue
            rows.append((editors, len(recent), wiki, title, recent))
        rows.sort(key=lambda r: (-r[0], -r[1]))
        out = []
        for editors, edits, wiki, title, recent in rows:
            if blocked(title):
                continue
            trace = [0] * 15
            for t, _ in recent:
                trace[min(14, max(0, 14 - (self.clock - t) // 120))] += 1
            digits = "".join("0123456789abcdefghijklmnopqrstuvwxyz"[min(35, v)] for v in trace)
            key = f"{zlib.crc32((wiki + '|' + title).encode('utf-8')):08x}"
            out.append("\t".join(["h", "E" if english else "A", key, wiki, str(edits), str(editors), digits,
                                  drawable(title, 60)]))
            if len(out) >= 8:
                break
        return out

    def prune(self):
        minute = self.clock // 60
        self.seconds = {s: n for s, n in self.seconds.items() if s > self.clock - 120}
        for m in [m for m in self.minutes if m < minute - 61]:
            del self.minutes[m]
        for wiki in list(self.wikis):
            mins = self.wikis[wiki]
            for m in [m for m in mins if m < minute - 61]:
                del mins[m]
            if not mins:
                del self.wikis[wiki]
        cut = self.clock - 3600
        for key in list(self.pages):
            page = self.pages[key]
            while page and page[0][0] <= cut:
                page.popleft()
            if not page:
                del self.pages[key]
        self.passed = {k: v for k, v in self.passed.items() if v[1] > cut}

    def close_minute(self, minute):
        """Fold a finished minute into the 24 hour chart."""
        m = self.minutes.get(minute)
        if m and minute != self.first:
            d = self.day.setdefault(minute // 10, [0, 0, 0])
            d[0] += m[0]
            d[1] += m[1]
            d[2] += 1

    def message(self):
        self.release()
        now = self.clock
        minute = now // 60
        last10 = sum(self.seconds.get(s, 0) for s in range(now - 10, now))
        last60 = sum(self.seconds.get(s, 0) for s in range(now - 60, now))
        people = bots = fresh = reg = anon = 0
        for m, v in self.minutes.items():
            if m > minute - 60:
                fresh += v[2]
            if m >= minute - 5:
                people, bots, reg, anon = people + v[0], bots + v[1], reg + v[3], anon + v[4]
        total = max(1, people + bots)
        offset = int(datetime.now().astimezone().utcoffset().total_seconds())
        lines = [f"now\t{int(time.time())}\t{offset}",
                 f"rate\t{last10}\t{last60}\t{round(reg * 100 / total)}\t{round(anon * 100 / total)}"
                 f"\t{round(bots * 100 / total)}\t{len(self.wikis)}\t{fresh}\t{self.articles}"]
        for it in self.choose():
            key = f"{zlib.crc32((it['wiki'] + '|' + it['title']).encode('utf-8')):08x}"
            lines.append("\t".join(["e", key, it["wiki"], it["kind"], it["who"], str(it["delta"]), str(it["new"]),
                                    str(it["ts"]), str(it["busy"]), "1" if it["minor"] else "0", it["shown"],
                                    it["note"] if it["shown"] else ""]))
        for kind, ts, wiki, n, title in self.milestones[-3:]:
            lines.append(f"m\t{kind}\t{ts}\t{wiki}\t{n}\t{title}")
        self.milestones = []
        for english in (True, False):
            lines.append("hc\t" + ("E" if english else "A"))
            lines += self.busy_pages(english)
        rows = []
        for wiki, mins in self.wikis.items():
            recent = [v for m, v in mins.items() if minute - 5 <= m < minute] or [mins.get(minute, [0, 0, 0, 0])]
            n = sum(v[0] for v in recent)
            if n:
                rows.append((n / len(recent), wiki, sum(v[1] for v in recent) * 100 // n,
                             sum(v[2] for v in recent) * 100 // n, sum(v[3] for v in mins.values())))
        rows.sort(reverse=True)
        lines += [f"w\t{wiki}\t{int(rate * 10)}\t{bot}\t{an}\t{fr}" for rate, wiki, bot, an, fr in rows[:24]]
        if self.ticks:
            lines.append("tick\t" + ",".join(f"{k}:{v}" for k, v in self.ticks.most_common(24)))
            self.ticks = Counter()
        span = range(minute - 60, minute)           # finished minutes only

        def whole(m):
            return m in self.minutes and m != self.first

        lines.append("minh\t" + ",".join(str(self.minutes[m][0]) if whole(m) else "-1" for m in span))
        lines.append("minb\t" + ",".join(str(self.minutes[m][1]) if whole(m) else "-1" for m in span))
        ten = int(now // 600)
        tens = range(ten - 143, ten + 1)
        lines.append("dayh\t" + ",".join(str(self.day[b][0] // self.day[b][2]) if self.day.get(b, [0, 0, 0])[2]
                                         else "-1" for b in tens))
        lines.append("dayb\t" + ",".join(str(self.day[b][1] // self.day[b][2]) if self.day.get(b, [0, 0, 0])[2]
                                         else "-1" for b in tens))
        return lines


def chunks(lines, limit=CHUNK):
    """Whole lines grouped into messages under the size limit."""
    out, size = [], 0
    for line in lines:
        n = len(line.encode("utf-8")) + 1
        if out and size + n > limit:
            yield "\n".join(out)
            out, size = [], 0
        out.append(line)
        size += n
    if out:
        yield "\n".join(out)


# ---- the stream ----------------------------------------------------------------------------------------
async def listen(http, tally, meter):
    """One Server-Sent Events connection, kept up for good; a reconnect resumes where the last one ended."""
    last_id, wait = None, 2
    while True:
        headers = {"Accept": "text/event-stream"}
        if last_id:
            headers["Last-Event-ID"] = last_id
        try:
            async with http.stream("GET", STREAM, headers=headers,
                                   timeout=httpx.Timeout(30, read=90)) as resp:
                resp.raise_for_status()
                wait, base = 2, 0
                async for line in resp.aiter_lines():
                    if line.startswith("data: "):
                        try:
                            tally.take(json.loads(line[6:]))
                        except (ValueError, TypeError, AttributeError):
                            pass
                        meter["bytes"] += resp.num_bytes_downloaded - base
                        base = resp.num_bytes_downloaded
                    elif line.startswith("id: "):
                        last_id = line[4:]
            log.info("stream closed by the server, reconnecting")
        except (httpx.HTTPError, OSError) as exc:
            log.warning("stream: %s; again in %d s", type(exc).__name__, wait)
        await asyncio.sleep(wait)
        wait = min(120, wait * 2)


async def article_count(http, tally):
    """English Wikipedia's article count; a round thousand passed since the last look is a milestone."""
    while True:
        try:
            r = await http.get(STATS, timeout=20)
            r.raise_for_status()
            n = int(r.json()["query"]["statistics"]["articles"])
            if tally.articles and n // 1000 > tally.articles // 1000:
                tally.milestones.append(("A", int(time.time()), "en", n // 1000 * 1000, ""))
            tally.articles = n
        except (httpx.HTTPError, KeyError, ValueError, TypeError) as exc:
            log.warning("article count: %s", exc)
        await asyncio.sleep(300)


async def run(args):
    screen = None if args.print else Screen(args.host, "set_wikilive", "sensecap-wikilive")
    if screen:
        await screen.start()
    tally, meter = Tally(), {"bytes": 0}
    async with httpx.AsyncClient(follow_redirects=True, headers={"User-Agent": UA}) as http:
        tasks = [asyncio.create_task(listen(http, tally, meter)), asyncio.create_task(article_count(http, tally))]
        try:
            minute, started, seen, counted, got = 0, time.monotonic(), 0, 0, 0
            while True:
                await asyncio.sleep(CYCLE)
                if not tally.clock:
                    continue
                now_minute = tally.clock // 60
                if minute and now_minute != minute:
                    for m in range(minute, now_minute):
                        tally.close_minute(m)
                    tally.prune()
                    tally.save()
                    took = max(1.0, time.monotonic() - started)
                    log.info("%.1f events/s on the stream, %.1f Wikipedia edits/s, %.1f kB/s, %d pages tracked",
                             (tally.seen - seen) / took, (tally.counted - counted) / took,
                             (meter["bytes"] - got) / took / 1000, len(tally.pages))
                    started, seen, counted, got = time.monotonic(), tally.seen, tally.counted, meter["bytes"]
                minute = now_minute
                lines = tally.message()
                shown = any(line.startswith("e\t") for line in lines)
                if args.print:
                    if not args.once or shown:
                        print("\n".join(lines), flush=True)
                    if args.once and shown:
                        return
                elif screen.service is not None:
                    sent = True
                    for part in chunks(lines):
                        sent = await screen.send(part) and sent
                    if sent and args.once and shown:
                        return
        finally:
            for t in tasks:
                t.cancel()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--host", default="sensecap-wikilive.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="one message with edits in it, then exit")
    args = ap.parse_args()
    setup_logging("wikilive", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
