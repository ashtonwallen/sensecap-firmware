"""English Wikipedia's most-read articles and the Hacker News front page, for the Rankings firmware.

Wikipedia (hourly): yesterday's top ten by views from the Wikimedia pageviews API, each with its short
description, its daily views for the last week and where it ranked the day before; plus the top eight for each
of the last seven days for the replay. Hacker News (every two minutes): the top thirty stories from the official
Firebase API, with each story's rank at every fetch this companion has made in the last two hours.

Data: Wikimedia REST API (pageviews, page summaries; text CC BY-SA 4.0), Hacker News API (Y Combinator).
"""
import asyncio
import logging
import time
from collections import deque
from datetime import UTC, datetime, timedelta
from urllib.parse import quote, unquote, urlparse

from .common import clean
from .observations import main

WIKI = "https://wikimedia.org/api/rest_v1/metrics/pageviews"
SUMMARY = "https://en.wikipedia.org/api/rest_v1/page/summary/"
HN = "https://hacker-news.firebaseio.com/v0"
HEADERS = {"User-Agent": "SenseCAP-Rankings/2.0 (https://github.com/ashtonwallen/sensecap-firmware)"}
SKIP = {"Main_Page", "-", "Undefined", "XXX", "Cleopatra", "Search"}
SKIP_NS = {"Special", "Wikipedia", "Portal", "File", "Help", "Talk", "Category", "Template", "User", "Draft"}
HISTORY = 60  # HN samples kept, two minutes apart
LOG = logging.getLogger(__name__)


def text(value, limit=100):
    # The screen font has no double quote, and '#' draws as a heart.
    return clean(value, limit).replace("\t", " ").replace('"', "'").replace("#", "NO.")


async def top_day(http, day):
    r = await http.get(f"{WIKI}/top/en.wikipedia/all-access/{day:%Y/%m/%d}", headers=HEADERS)
    if r.status_code == 404:
        return []
    r.raise_for_status()
    out = []
    for article in r.json()["items"][0]["articles"]:
        raw = article["article"]
        if raw in SKIP or raw.split(":", 1)[0] in SKIP_NS:
            continue
        out.append((raw, int(article["views"])))
        if len(out) == 30:
            break
    return out


class Rankings:
    def __init__(self):
        self.wiki = ""
        self.next_wiki = 0
        self.descriptions = {}
        self.hn_history = {}  # id -> deque of ranks (0 = off the top 30) per fetch
        self.samples = 0

    async def description(self, http, raw):
        if raw not in self.descriptions:
            try:
                r = await http.get(SUMMARY + quote(raw, safe=""), headers=HEADERS)
                r.raise_for_status()
                self.descriptions[raw] = text(r.json().get("description", ""), 80)
            except Exception as err:
                LOG.info("No summary for %s: %s", raw, err)
                return ""
        return self.descriptions[raw]

    async def week_views(self, http, raw, days):
        start, end = days[0], days[-1]
        r = await http.get(f"{WIKI}/per-article/en.wikipedia/all-access/user/{quote(raw, safe='')}/daily/"
                           f"{start:%Y%m%d}00/{end:%Y%m%d}00", headers=HEADERS)
        if r.status_code == 404:
            return [""] * len(days)
        r.raise_for_status()
        by_day = {item["timestamp"][:8]: item["views"] for item in r.json().get("items", [])}
        return [str(by_day.get(f"{d:%Y%m%d}", "")) for d in days]

    async def update_wiki(self, http):
        today = datetime.now(UTC).date()
        days = [today - timedelta(days=i) for i in range(8, 0, -1)]
        tops = await asyncio.gather(*(top_day(http, d) for d in days))
        have = [(d, t) for d, t in zip(days, tops) if t]
        if not have:
            raise ValueError("No published Wikipedia rankings in the last week")
        latest_day, latest = have[-1]
        before = dict((raw, i) for i, (raw, _) in enumerate(have[-2][1], 1)) if len(have) > 1 else {}
        week = [d for d, _ in have[-7:]]
        top10 = latest[:10]
        descs = await asyncio.gather(*(self.description(http, raw) for raw, _ in top10))
        views = await asyncio.gather(*(self.week_views(http, raw, week) for raw, _ in top10),
                                     return_exceptions=True)
        lines = [f"wiki\t{latest_day:%Y-%m-%d}\t{','.join(f'{d:%a}'.upper()[:2] for d in week)}"]
        for i, ((raw, count), desc, seven) in enumerate(zip(top10, descs, views), 1):
            title = text(unquote(raw).replace("_", " "), 90)
            if isinstance(seven, BaseException):
                seven = [""] * len(week)
            in_top = sum(1 for _, t in have[-7:] if any(r == raw for r, _ in t[:10]))
            lines.append("\t".join(["w", str(i), title, str(count), str(before.get(raw, 0)), desc,
                                    ",".join(seven), str(in_top)]))
        for k, (d, t) in enumerate(have[-7:]):
            lines.append(f"rd\t{k}\t" + f"{d:%a %d %b}".upper())
            for i, (raw, count) in enumerate(t[:8], 1):
                lines.append(f"rr\t{k}\t{i}\t{text(unquote(raw).replace('_', ' '), 60)}\t{count}")
        self.wiki = "\n".join(lines)
        self.next_wiki = time.monotonic() + 3600

    async def update_hn(self, http):
        r = await http.get(f"{HN}/topstories.json")
        r.raise_for_status()
        ids = r.json()[:36]

        async def item(story_id):
            r = await http.get(f"{HN}/item/{story_id}.json")
            r.raise_for_status()
            return r.json()

        stories = [s for s in await asyncio.gather(*(item(k) for k in ids))
                   if s and s.get("title") and not s.get("dead") and not s.get("deleted")][:30]
        if not stories:
            raise ValueError("No Hacker News stories")
        now = time.time()
        ranks = {s["id"]: i for i, s in enumerate(stories, 1)}
        for key in list(self.hn_history):
            if key not in ranks:
                self.hn_history[key].append(0)
                if not any(self.hn_history[key]):
                    del self.hn_history[key]
        for key, rank in ranks.items():
            self.hn_history.setdefault(key, deque([0] * min(self.samples, HISTORY), maxlen=HISTORY)).append(rank)
        self.samples += 1
        lines = [f"hn\t{min(self.samples, HISTORY)}"]
        for i, s in enumerate(stories, 1):
            host = urlparse(s.get("url") or "").netloc.lower().removeprefix("www.")
            age = max(0, int((now - s.get("time", now)) / 60))
            lines.append("\t".join(["h", str(i), text(s["title"], 100), text(host, 40) or "HN",
                                    text(s.get("by", ""), 20), str(int(s.get("score", 0))),
                                    str(int(s.get("descendants", 0))), str(age),
                                    ",".join(map(str, self.hn_history[s["id"]])),
                                    "ASK" if s.get("title", "").startswith("Ask HN") else
                                    "SHOW" if s.get("title", "").startswith("Show HN") else
                                    "JOB" if s.get("type") == "job" else ""]))
        return "\n".join(lines)

    async def fetch(self, http):
        messages = []
        if time.monotonic() >= self.next_wiki:
            try:
                await self.update_wiki(http)
            except Exception as err:
                LOG.warning("Wikipedia update failed: %s", err)
                self.next_wiki = time.monotonic() + 600
        if self.wiki:
            messages.append(self.wiki)
        try:
            messages.append(await self.update_hn(http))
        except Exception as err:
            LOG.warning("Hacker News update failed: %s", err)
        if not messages:
            raise RuntimeError("Neither ranking source has returned data")
        return messages


if __name__ == "__main__":
    main("rankings", Rankings().fetch, 120)
