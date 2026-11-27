"""Feeds the Ticker firmware with headlines.

Situation Room (http://127.0.0.1:4317) when it's running, otherwise the Personal Dashboard's news feeds.
Run: uv run python -m sensecap.ticker [--host sensecap-ticker.local] [--print]
"""
import argparse
import asyncio
import logging
import time
from datetime import datetime

import httpx

from .common import Screen, clean, dashboard_access, setup_logging

log = logging.getLogger("sensecap.ticker")
SITUATION_ROOM = "http://127.0.0.1:4317"
MAX_STORIES = 12


def age_text(seconds: float) -> str:
    m = int(seconds // 60)
    if m < 1:
        return "just now"
    if m < 60:
        return f"{m} min ago"
    h = m // 60
    return f"{h} hr ago" if h < 24 else f"{h // 24} d ago"


async def from_situation_room(http: httpx.AsyncClient) -> list[tuple[str, str, str, str]] | None:
    try:
        r = await http.get(f"{SITUATION_ROOM}/api/overview", timeout=10)
        r.raise_for_status()
        news = r.json().get("news") or {}
    except Exception:
        return None
    now = time.time()
    seen, out = set(), []
    # developing stories first, then the top-ranked ones
    for c in (news.get("developing") or [])[:4] + (news.get("top") or []):
        if c.get("id") in seen or not c.get("headline"):
            continue
        seen.add(c.get("id"))
        urgency = c.get("urgency") or "normal"
        urgency = "breaking" if urgency in ("breaking", "flash", "critical") else ("normal" if urgency == "normal" else "developing")
        sources = c.get("sourceCount") or 1
        outlet = clean(c.get("outlet") or "", 30) + (f" +{sources - 1} more" if sources > 1 else "")
        last = (c.get("lastTime") or now * 1000) / 1000
        out.append((urgency, outlet, age_text(now - last), clean(c["headline"], 150)))
        if len(out) >= MAX_STORIES:
            break
    return out


async def from_dashboard(http: httpx.AsyncClient) -> list[tuple[str, str, str, str]] | None:
    access = dashboard_access()
    if not access:
        return None
    base, auth = access
    try:
        r = await http.get(f"{base}/api/state", headers={"Authorization": auth}, timeout=20)
        r.raise_for_status()
        heads = (r.json().get("reading") or {}).get("headlines") or []
    except Exception:
        return None
    out = []
    for h in heads[:MAX_STORIES]:
        age = ""
        if h.get("published"):
            try:
                age = age_text(time.time() - datetime.fromisoformat(h["published"]).timestamp())
            except ValueError:
                pass
        out.append(("normal", clean(h.get("feed") or "", 30), age, clean(h.get("title"), 150)))
    return out


async def gather(http: httpx.AsyncClient) -> str:
    stories, src = await from_situation_room(http), "SITUATION ROOM"
    if not stories:
        stories, src = await from_dashboard(http), "DASHBOARD FEEDS"
    if not stories:
        return "src\tno headlines: Situation Room and the dashboard are both unreachable"
    return "\n".join([f"src\t{src}"] + ["\t".join(s) for s in stories if s[3]])


async def run(args):
    screen = None if args.print else Screen(args.host, "set_news", "sensecap-ticker")
    if screen:
        await screen.start()
    last_text, last_sent = None, 0.0
    async with httpx.AsyncClient() as http:
        while True:
            text = await gather(http)
            if text != last_text or time.time() - last_sent > 300:
                if screen:
                    if await screen.send(text):
                        last_text, last_sent = text, time.time()
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print(text)
                    last_text, last_sent = text, time.time()
            # resend sooner while the screen hasn't taken it yet
            await asyncio.sleep(120 if last_text == text else 10)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-ticker.local")
    ap.add_argument("--print", action="store_true")
    args = ap.parse_args()
    setup_logging("ticker", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
