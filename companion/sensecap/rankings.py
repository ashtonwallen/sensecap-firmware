"""Daily English Wikipedia pageviews and the current Hacker News front page."""
import asyncio
import logging
import time
from datetime import UTC, datetime, timedelta
from urllib.parse import unquote

from .common import clean
from .observations import main

WIKI = "https://wikimedia.org/api/rest_v1/metrics/pageviews/top/en.wikipedia/all-access"
HN = "https://hacker-news.firebaseio.com/v0"
USER_AGENT = "SenseCAP-Rankings/1.0 (https://github.com/ashtonwallen/sensecap-firmware)"
LOG = logging.getLogger(__name__)


def title(text):
    return clean(text, 100).encode("ascii", "ignore").decode()


def rows(records, previous):
    return [f"row\t{key}\t{label}\t{value}\t{comments}\t{previous.get(key, 0)}"
            for key, label, value, comments in records]


async def wiki_day(http, day):
    response = await http.get(f"{WIKI}/{day:%Y/%m/%d}", headers={"User-Agent": USER_AGENT})
    if response.status_code == 404:
        return []
    response.raise_for_status()
    result = []
    for article in response.json()["items"][0]["articles"]:
        raw = article["article"]
        if raw == "Main_Page" or raw.split(":", 1)[0] in {"Special", "Wikipedia", "Portal", "File", "Help"}:
            continue
        label = title(unquote(raw).replace("_", " "))
        result.append((label, label, int(article["views"]), 0))
        if len(result) == 7:
            break
    return result


class Rankings:
    def __init__(self):
        self.wiki = ""
        self.next_wiki = 0
        self.hn = ""
        self.previous_hn = {}

    async def update_wiki(self, http):
        now = datetime.now(UTC)
        days = [now.date() - timedelta(days=i) for i in range(7, 0, -1)]
        snapshots = await asyncio.gather(*(wiki_day(http, day) for day in days))
        parts, previous = [], {}
        stamp = 0
        for day, articles in zip(days, snapshots):
            if not articles:
                previous = {}
                continue
            stamp = int(datetime(day.year, day.month, day.day, tzinfo=UTC).timestamp())
            parts.append(f"day\t{day:%a %d %b %Y} UTC")
            parts.extend(rows(articles, previous))
            previous = {record[0]: i for i, record in enumerate(articles, 1)}
        if not parts:
            raise ValueError("No published Wikipedia rankings in the last week")
        self.wiki = "\n".join([f"feed\twiki\t{stamp}", *parts])
        self.next_wiki = time.monotonic() + 3600

    async def update_hn(self, http):
        response = await http.get(f"{HN}/topstories.json")
        response.raise_for_status()
        ids = response.json()[:12]
        async def item(story_id):
            response = await http.get(f"{HN}/item/{story_id}.json")
            response.raise_for_status()
            return response.json()
        stories = await asyncio.gather(*(item(key) for key in ids))
        records = [(str(s["id"]), title(s["title"]), int(s.get("score", 0)), int(s.get("descendants", 0)))
                   for s in stories if s and s.get("title") and not s.get("dead") and not s.get("deleted")][:7]
        if not records:
            raise ValueError("No Hacker News stories")
        stamp = int(time.time())
        self.hn = "\n".join([f"feed\thn\t{stamp}", "day\tFRONT PAGE / LIVE RANK",
                             *rows(records, self.previous_hn)])
        self.previous_hn = {r[0]: i for i, r in enumerate(records, 1)}

    async def fetch(self, http):
        tasks = [self.update_hn(http)]
        if time.monotonic() >= self.next_wiki:
            tasks.append(self.update_wiki(http))
        for result in await asyncio.gather(*tasks, return_exceptions=True):
            if isinstance(result, Exception):
                LOG.warning("Rankings update failed: %s", result)
        messages = [data for data in (self.wiki, self.hn) if data]
        if not messages:
            raise RuntimeError("Neither ranking source has returned data")
        return messages


if __name__ == "__main__":
    main("rankings", Rankings().fetch, 120)
