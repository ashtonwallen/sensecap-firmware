"""Feeds the Desk firmware: dashboard data, agent roster, door camera snapshots.

Run: uv run python -m sensecap.desk [--host sensecap-desk.local] [--print]
"""
import argparse
import asyncio
import io
import json
import logging
import time
from datetime import date, datetime

import httpx

from . import agents
from .common import Screen, clean, dashboard_access, secret, setup_logging

log = logging.getLogger("sensecap.desk")
CAMERA_PORT = 47617
HOMEBASE = "http://192.168.0.198:8787"
CAMERA_ID = "door_camera"


def fmt_time(iso: str | None) -> str:
    """'2026-11-28T11:00' -> '11am', '...T09:30' -> '9:30am'."""
    if not iso or "T" not in iso:
        return ""
    t = datetime.fromisoformat(iso)
    h = t.hour % 12 or 12
    ampm = "am" if t.hour < 12 else "pm"
    return f"{h}{ampm}" if t.minute == 0 else f"{h}:{t.minute:02d}{ampm}"


def when_text(ev: dict) -> str:
    if "T" not in ev.get("start", ""):
        return "all day"
    start = datetime.fromisoformat(ev["start"])
    days = (start.date() - date.today()).days
    label = "today" if days == 0 else "tomorrow" if days == 1 else f"{start:%a} {start:%b} {start.day}"
    return f"{label} {fmt_time(ev['start'])}"


def desk_lines(state: dict | None, roster_rows, note: str, cam_note: str) -> str:
    lines = []
    if state:
        w = state.get("weather") or {}
        now, today = w.get("now") or {}, w.get("today") or {}
        if now:
            lines.append("\t".join(["wx", now.get("icon", "cloudy"), f"{round(now.get('temp', 0))}",
                                    clean(now.get("text", ""), 24), f"{round(today.get('hi', 0))}",
                                    f"{round(today.get('lo', 0))}", "1" if now.get("is_day") else "0"]))
        nxt = (state.get("calendar") or {}).get("next")
        if nxt and nxt.get("title"):
            epoch = int(datetime.fromisoformat(nxt["start"]).timestamp()) if "T" in nxt.get("start", "") else 0
            lines.append("\t".join(["next", clean(nxt["title"], 60), str(epoch), when_text(nxt)]))
        items = []
        for it in state.get("today_items") or []:
            tm = it.get("time") or ""
            if len(tm) == 5 and tm[2] == ":":
                tm = fmt_time(f"2000-01-01T{tm}")
            items.append((bool(it.get("done")), clean(it.get("title"), 40), tm, bool(it.get("overdue"))))
        for t in state.get("tasks") or []:
            if t.get("completed_at") or t.get("deleted") or t.get("someday"):
                continue
            if t.get("due_today") or t.get("top3") or t.get("overdue"):
                tm = fmt_time(t.get("due")) if t.get("due_has_time") else ""
                items.append((False, clean(t.get("title"), 40), tm, bool(t.get("overdue"))))
        items.sort(key=lambda x: x[0])  # unfinished first, otherwise the dashboard's order
        for done, title, tm, overdue in items[:4]:
            lines.append("\t".join(["item", "1" if done else "0", title, tm, "1" if overdue else "0"]))
    for src, name, st in roster_rows[:4]:
        lines.append("\t".join(["agent", src, clean(name, 24), st]))
    if note:
        lines.append("note\t" + note)
    if cam_note:
        lines.append("cam\t" + cam_note)
    return "\n".join(lines)


class Dashboard:
    def __init__(self):
        self.state: dict | None = None
        self.note = ""
        self.fetched = 0.0
        self.tried = 0.0

    async def refresh(self, http: httpx.AsyncClient):
        self.tried = time.time()
        access = dashboard_access()
        if not access:
            self.note = "Dashboard key not found"
            return
        base, auth = access
        try:
            r = await http.get(f"{base}/api/state", headers={"Authorization": auth}, timeout=20)
            r.raise_for_status()
            self.state = r.json()
            self.note = ""
            self.fetched = time.time()
        except Exception as exc:
            log.info("dashboard unavailable: %s", exc)
            if time.time() - self.fetched > 1800:
                self.note = "Dashboard unreachable"


def _client(headers: dict):
    import httpx2  # the MCP SDK's own HTTP client
    return httpx2.AsyncClient(headers=headers, timeout=30)


class Camera:
    """Serves /camera.jpg on the LAN: asks homebase for a fresh snapshot and shrinks it for the screen."""

    def __init__(self, test_image: str | None = None):
        self.note = ""
        self.test_image = test_image

    async def snapshot(self) -> bytes | None:
        if self.test_image:
            with open(self.test_image, "rb") as f:
                return self.fit(f.read())
        from mcp import ClientSession
        from mcp.client.streamable_http import streamable_http_client
        try:
            try:
                token = secret("homebase_token")
            except KeyError:
                self.note = "Camera needs a homebase key (homebase_token in secrets.yaml)"
                return None
            headers = {"Authorization": f"Bearer {token}"}
            async with streamable_http_client(HOMEBASE + "/mcp/", http_client=_client(headers)) as streams:
                read, write = streams[0], streams[1]
                async with ClientSession(read, write) as session:
                    await session.initialize()
                    res = await session.call_tool("get_camera_snapshot", {"device_id": CAMERA_ID})
            text = " ".join(getattr(c, "text", "") for c in res.content)
            if getattr(res, "is_error", None) or getattr(res, "isError", None):
                raise RuntimeError(text)
            path = None
            try:  # homebase answers {"accepted": true, "media": "door_camera.jpg", "fresh": true}
                media = json.loads(text).get("media")
                if media:
                    path = "/api/media/" + media.rsplit("/", 1)[-1]
            except ValueError:
                path = next((w for w in text.replace('"', " ").replace(",", " ").split() if w.startswith("/api/media/")), None)
            if not path:
                raise RuntimeError(text or "no picture returned")
            async with httpx.AsyncClient(timeout=20) as http:
                r = await http.get(HOMEBASE + path, headers=headers)
                r.raise_for_status()
            self.note = ""
            return self.fit(r.content)
        except Exception as exc:
            while isinstance(exc, BaseExceptionGroup) and exc.exceptions:
                exc = exc.exceptions[0]
            msg = str(exc)
            low = msg.lower()
            if "401" in low or "unauthorized" in low:
                self.note = "homebase refused the camera key"
            elif "not enrolled" in low or "not connected" in low or "disabled" in low or "unavailable" in low:
                self.note = "Blink isn't connected in homebase yet"
            else:
                self.note = "Camera unavailable: " + clean(msg, 60)
            log.info("camera: %s", msg)
            return None

    @staticmethod
    def fit(raw: bytes) -> bytes:
        from PIL import Image, ImageOps
        img = ImageOps.fit(Image.open(io.BytesIO(raw)).convert("RGB"), (480, 360))
        out = io.BytesIO()
        img.save(out, "JPEG", quality=80, progressive=False)  # the screen's decoder wants baseline JPEG
        return out.getvalue()

    async def serve(self, on_change):
        async def handle(reader: asyncio.StreamReader, writer: asyncio.StreamWriter):
            try:
                req = (await asyncio.wait_for(reader.readline(), 5)).decode("latin-1")
                while (await asyncio.wait_for(reader.readline(), 5)).strip():
                    pass
                if not req.startswith("GET /camera.jpg"):
                    writer.write(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                    return
                body = await self.snapshot()
                await on_change()
                if body is None:
                    writer.write(b"HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                else:
                    writer.write(b"HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nCache-Control: no-store\r\n"
                                 + f"Content-Length: {len(body)}\r\nConnection: close\r\n\r\n".encode() + body)
                await writer.drain()
            except Exception as exc:
                log.info("camera request failed: %s", exc)
            finally:
                writer.close()

        server = await asyncio.start_server(handle, "0.0.0.0", CAMERA_PORT)
        log.info("camera relay on port %d", CAMERA_PORT)
        return server


async def run(args):
    roster = await agents.listen()
    dash, cam = Dashboard(), Camera(args.test_camera)
    screen = None if args.print else Screen(args.host, "set_desk", "sensecap-desk")
    if screen:
        await screen.start()
    wake = asyncio.Event()

    async def changed():
        wake.set()

    server = await cam.serve(changed)  # noqa: F841  (kept open for the life of the loop)
    last_text, last_sent = None, 0.0
    async with httpx.AsyncClient() as http:
        while True:
            if time.time() - dash.tried > 60:
                await dash.refresh(http)
            text = desk_lines(dash.state, agents.rows(roster), dash.note, cam.note)
            if text != last_text or time.time() - last_sent > 60:
                if screen:
                    if await screen.send(text):
                        last_text, last_sent = text, time.time()
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print(text)
                    last_text, last_sent = text, time.time()
            wake.clear()
            waits = [asyncio.ensure_future(roster.changed.wait()), asyncio.ensure_future(wake.wait())]
            await asyncio.wait(waits, timeout=2, return_when=asyncio.FIRST_COMPLETED)
            for w in waits:
                w.cancel()
            roster.changed.clear()
            await asyncio.sleep(0.25)  # gather a burst of events into one update


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-desk.local")
    ap.add_argument("--print", action="store_true", help="print what would be sent instead of sending")
    ap.add_argument("--test-camera", help="serve this picture instead of asking homebase (for checking the screen)")
    args = ap.parse_args()
    setup_logging("desk", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
