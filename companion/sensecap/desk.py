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


def short_date(d: str) -> str:
    """'2026-12-15' -> 'Dec 15', 'today', 'tomorrow' or 'overdue'."""
    try:
        day = date.fromisoformat(d[:10])
    except ValueError:
        return ""
    gap = (day - date.today()).days
    if gap < 0:
        return "overdue"
    if gap == 0:
        return "today"
    if gap == 1:
        return "tomorrow"
    return f"{day:%b} {day.day}"


def money(x) -> str:
    try:
        x = float(x)
    except (TypeError, ValueError):
        return ""
    return f"{x:,.0f}" if x >= 1000 else f"{x:,.2f}"


def day_lines(state: dict) -> list[str]:
    week = {d.get("date"): d for d in ((state.get("calendar") or {}).get("week") or [])}
    out = []
    for w in ((state.get("weather") or {}).get("days") or [])[:7]:
        d = w.get("date", "")
        try:
            dd = date.fromisoformat(d)
            label = "Today" if dd == date.today() else f"{dd:%a} {dd.day}"
        except ValueError:
            label = d
        texts = []
        for ev in (week.get(d) or {}).get("events") or []:
            if ev.get("availability_only"):
                continue
            tm = "" if ev.get("all_day") or "T" not in (ev.get("start") or "") else fmt_time(ev["start"]) + " "
            texts.append(clean(tm + (ev.get("title") or ""), 40))
        e1 = texts[0] if texts else ""
        e2 = texts[1] if len(texts) == 2 else (f"+{len(texts) - 1} more" if len(texts) > 2 else "")
        pop = f"{w.get('pop')}% precip" if (w.get("pop") or 0) >= 30 else ""
        out.append("\t".join(["day", label, w.get("icon") or "cloudy", f"{round(w.get('hi') or 0)}",
                              f"{round(w.get('lo') or 0)}", pop, e1, e2]))
    return out


def market_lines(state: dict) -> list[str]:
    m = state.get("markets") or {}
    out = []
    if (m.get("status") or {}).get("label"):
        out.append("mstat\t" + clean(m["status"]["label"], 24))
    for kind, key, name_key in (("idx", "indices", "name"), ("watch", "watchlist", "symbol")):
        for q in (m.get(key) or [])[:6]:
            if q.get("price") is None:
                continue
            out.append("\t".join([kind, clean(q.get(name_key) or q.get("symbol") or "", 22), money(q["price"]),
                                  f"{q.get('change_pct') or 0:.2f}"]))
    return out


class Health:
    """Services page: PC load from psutil/nvidia-smi and whether local services answer."""

    PROBES = [  # name, url; anything that answers HTTP counts as up
        ("Dashboard", None),  # judged from the dashboard fetch itself
        ("Homebase", "http://192.168.0.198:8787/"),
        ("TradeLedger", "http://127.0.0.1:17860/"),
        ("Situation Room", "http://127.0.0.1:4317/"),
    ]

    def __init__(self):
        self.lines: list[str] = []
        self.checked = 0.0

    @staticmethod
    def gpu() -> tuple[int, int] | None:
        import subprocess
        try:
            out = subprocess.run(["nvidia-smi", "--query-gpu=utilization.gpu,temperature.gpu",
                                  "--format=csv,noheader,nounits"], capture_output=True, text=True, timeout=5,
                                 creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout
            u, t = [int(x) for x in out.strip().splitlines()[0].split(",")]
            return u, t
        except Exception:
            return None

    async def refresh(self, http: httpx.AsyncClient, dash: "Dashboard"):
        import psutil
        self.checked = time.time()
        bars = []
        cpu = psutil.cpu_percent(interval=None)
        bars.append(("CPU", cpu, f"{cpu:.0f}%"))
        mem = psutil.virtual_memory()
        bars.append(("Memory", mem.percent, f"{mem.used / 2**30:.0f} / {mem.total / 2**30:.0f} GB"))
        g = await asyncio.to_thread(self.gpu)
        if g:
            bars.append(("GPU", g[0], f"{g[0]}%  {g[1]}\u00b0C"))
        for drive in ("C:\\", "D:\\", "A:\\"):
            try:
                du = psutil.disk_usage(drive)
            except Exception:
                continue
            bars.append((f"Disk {drive[0]}", du.percent, f"{du.free / 2**30:.0f} GB free"))
        lines = ["\t".join(["bar", n, f"{p:.0f}", clean(v, 20)]) for n, p, v in bars[:6]]

        svc = await self.dashboard_services(http)
        if svc is not None:
            lines += svc
        else:
            for name, url in self.PROBES:
                if url is None:
                    ok = dash.state is not None and time.time() - dash.fetched < 600
                    lines.append(f"svc\t{name}\t{'ok' if ok else 'down'}")
                    continue
                try:
                    await http.get(url, timeout=4)
                    lines.append(f"svc\t{name}\tok")
                except Exception:
                    lines.append(f"svc\t{name}\tdown")
            lines.append("svcnote\tMac services and backups need dashboard access to /api/services")
        self.lines = lines

    async def dashboard_services(self, http: httpx.AsyncClient) -> list[str] | None:
        """The dashboard's own service list, when its agent key is allowed to read it."""
        access = dashboard_access()
        if not access:
            return None
        base, auth = access
        try:
            r = await http.get(f"{base}/api/services", headers={"Authorization": auth}, timeout=20)
            if r.status_code != 200:
                return None
            rows = r.json().get("services") or []
        except Exception:
            return None
        rank = {"down": 0, "warn": 1, "ok": 2}
        rows.sort(key=lambda x: rank.get(x.get("status"), 3))
        return [f"svc\t{clean(x.get('name'), 24)}\t{x.get('status') or 'unknown'}" for x in rows[:10]]


def desk_lines(state: dict | None, roster_rows, note: str, cam_note: str, health: list[str]) -> str:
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
        # only upkeep due today or overdue; anything later belongs on the dashboard, not the desk
        upkeep = [u for u in (state.get("upkeep") or {}).get("attention") or []
                  if short_date(u.get("next_due") or "") in ("today", "overdue")]
        room = 5 - min(len(upkeep), 2)  # keep at least two rows for upkeep when there is some
        for done, title, tm, overdue in items[:room]:
            lines.append("\t".join(["item", "1" if done else "0", title, tm, "1" if overdue else "0"]))
        for u in upkeep[:5 - min(len(items), room)]:
            when = short_date(u.get("next_due") or "")
            lines.append("\t".join(["upkeep", clean(u.get("name"), 40), when,
                                    "1" if when == "overdue" or u.get("status") == "overdue" else "0"]))
        lines += day_lines(state)
        lines += market_lines(state)
    for src, name, st in roster_rows[:10]:
        lines.append("\t".join(["agent", src, clean(name, 30), st]))
    lines += health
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
    dash, cam, health = Dashboard(), Camera(args.test_camera), Health()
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
            if time.time() - health.checked > 15:
                await health.refresh(http, dash)
            text = desk_lines(dash.state, agents.rows(roster), dash.note, cam.note, health.lines)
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
