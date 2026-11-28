"""Feeds the Now Playing firmware from Spotify: track, progress, next up, device, album art.

Spotify Web API with Authorization Code + PKCE (no client secret). The Client ID and refresh token live in
logs/spotify.json (gitignored). Saving the current track (a tap on the art) is the only write.
Set up once: uv run python -m sensecap.nowplaying --login
Run:         uv run python -m sensecap.nowplaying [--host sensecap-nowplaying.local] [--print]
"""
import argparse
import asyncio
import base64
import hashlib
import io
import json
import logging
import secrets
import time
import urllib.parse

import httpx

from . import LOGS
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.nowplaying")
ART_PORT = 47620
LOGIN_PORT = 47621
REDIRECT_URI = f"http://127.0.0.1:{LOGIN_PORT}/callback"
SCOPES = "user-read-currently-playing user-read-playback-state user-library-modify user-library-read"
CONFIG = LOGS / "spotify.json"
LAST = LOGS / "nowplaying_last.json"
ACCOUNTS = "https://accounts.spotify.com"
API = "https://api.spotify.com/v1"
ART_SIZE = 264


# ---- config and tokens ---------------------------------------------------------------------------
def load_config() -> dict:
    try:
        return json.loads(CONFIG.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def save_config(cfg: dict):
    LOGS.mkdir(exist_ok=True)
    CONFIG.write_text(json.dumps(cfg, indent=2), encoding="utf-8")


class NotSetUp(Exception):
    pass


class Spotify:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.cfg = load_config()
        self.backoff_until = 0.0

    def ready(self) -> bool:
        if not (self.cfg.get("client_id") and self.cfg.get("refresh_token")):
            self.cfg = load_config()  # --login may have finished since
        return bool(self.cfg.get("client_id") and self.cfg.get("refresh_token"))

    async def token(self) -> str:
        if not self.ready():
            raise NotSetUp()
        if self.cfg.get("access_token") and self.cfg.get("expires_at", 0) > time.time() + 60:
            return self.cfg["access_token"]
        r = await self.http.post(f"{ACCOUNTS}/api/token", data={
            "grant_type": "refresh_token", "refresh_token": self.cfg["refresh_token"],
            "client_id": self.cfg["client_id"]})
        if r.status_code in (400, 401):
            log.warning("refresh refused: %s", r.text[:200])
            self.cfg.pop("refresh_token", None)
            self.cfg.pop("access_token", None)
            save_config(self.cfg)
            raise NotSetUp()
        r.raise_for_status()
        t = r.json()
        self.cfg["access_token"] = t["access_token"]
        self.cfg["expires_at"] = time.time() + int(t.get("expires_in", 3600))
        if t.get("refresh_token"):
            self.cfg["refresh_token"] = t["refresh_token"]
        save_config(self.cfg)
        return self.cfg["access_token"]

    async def call(self, method: str, path: str, **params) -> httpx.Response | None:
        if time.time() < self.backoff_until:
            return None
        tok = await self.token()
        r = await self.http.request(method, API + path, params=params or None,
                                    headers={"Authorization": f"Bearer {tok}"})
        if r.status_code == 401:
            self.cfg.pop("access_token", None)
            return None
        if r.status_code == 429:
            wait = int(r.headers.get("Retry-After") or 30)
            self.backoff_until = time.time() + wait
            log.info("spotify rate limit, waiting %ds", wait)
            return None
        return r


# ---- login (PKCE) ----------------------------------------------------------------------------------
def login(client_id: str | None):
    import webbrowser
    cfg = load_config()
    client_id = (client_id or cfg.get("client_id") or input("Spotify Client ID: ")).strip()
    if not client_id:
        print("No Client ID given.")
        return
    verifier = secrets.token_urlsafe(64)
    challenge = base64.urlsafe_b64encode(hashlib.sha256(verifier.encode()).digest()).rstrip(b"=").decode()
    state = secrets.token_urlsafe(16)
    url = f"{ACCOUNTS}/authorize?" + urllib.parse.urlencode({
        "response_type": "code", "client_id": client_id, "scope": SCOPES, "redirect_uri": REDIRECT_URI,
        "state": state, "code_challenge_method": "S256", "code_challenge": challenge})
    print("Open this link and allow access:\n")
    print(url, "\n")
    print(f"Waiting for Spotify to send you back to {REDIRECT_URI} ...")
    try:
        webbrowser.open(url)
    except Exception:
        pass

    async def wait_for_code() -> dict:
        got: asyncio.Future = asyncio.get_running_loop().create_future()

        async def handle(reader: asyncio.StreamReader, writer: asyncio.StreamWriter):
            try:
                req = (await asyncio.wait_for(reader.readline(), 5)).decode("latin-1")
                while (await asyncio.wait_for(reader.readline(), 5)).strip():
                    pass
                path = req.split(" ")[1] if " " in req else ""
                q = dict(urllib.parse.parse_qsl(urllib.parse.urlparse(path).query))
                if not path.startswith("/callback"):
                    writer.write(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                    return
                ok = "code" in q and q.get("state") == state
                body = ("Spotify connected. You can close this tab." if ok else
                        "Spotify login failed: " + q.get("error", "state mismatch")).encode()
                writer.write(b"HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
                             + f"Content-Length: {len(body)}\r\nConnection: close\r\n\r\n".encode() + body)
                await writer.drain()
                if not got.done():
                    got.set_result(q if ok else {"error": q.get("error", "state mismatch")})
            finally:
                writer.close()

        server = await asyncio.start_server(handle, "127.0.0.1", LOGIN_PORT)
        try:
            return await asyncio.wait_for(got, 300)
        finally:
            server.close()

    try:
        q = asyncio.run(wait_for_code())
    except asyncio.TimeoutError:
        print("Timed out after 5 minutes.")
        return
    if "error" in q:
        print("Login failed:", q["error"])
        return
    r = httpx.post(f"{ACCOUNTS}/api/token", data={
        "grant_type": "authorization_code", "code": q["code"], "redirect_uri": REDIRECT_URI,
        "client_id": client_id, "code_verifier": verifier}, timeout=20)
    if r.status_code != 200:
        print("Token exchange failed:", r.status_code, r.text[:300])
        return
    t = r.json()
    save_config({"client_id": client_id, "refresh_token": t["refresh_token"], "access_token": t["access_token"],
                 "expires_at": time.time() + int(t.get("expires_in", 3600))})
    print(f"Done. Saved to {CONFIG}")


# ---- album art relay -----------------------------------------------------------------------------
class Art:
    """Serves /art.jpg on the LAN: the current cover, square and baseline JPEG for the screen."""

    def __init__(self):
        self.url = ""
        self.body: bytes | None = None
        self.token = "-"
        self.color = "3A3A44"

    async def set(self, http: httpx.AsyncClient, url: str):
        if not url or url == self.url:
            return
        try:
            r = await http.get(url, timeout=20)
            r.raise_for_status()
            self.body, self.color = await asyncio.to_thread(self.fit, r.content)
            self.url = url
            self.token = hashlib.sha1(url.encode()).hexdigest()[:10]
        except Exception as exc:
            log.info("cover download failed: %s", exc)

    @staticmethod
    def fit(raw: bytes) -> tuple[bytes, str]:
        from PIL import Image, ImageOps
        img = ImageOps.fit(Image.open(io.BytesIO(raw)).convert("RGB"), (ART_SIZE, ART_SIZE))
        out = io.BytesIO()
        img.save(out, "JPEG", quality=85, progressive=False)  # the screen's decoder wants baseline JPEG
        # record label colour: the cover's average, kept dark enough to sit on black vinyl
        r, g, b = img.resize((1, 1), Image.BILINEAR).getpixel((0, 0))
        peak = max(r, g, b, 1)
        k = min(1.0, 170 / peak)
        return out.getvalue(), f"{int(r * k):02X}{int(g * k):02X}{int(b * k):02X}"

    async def serve(self):
        async def handle(reader: asyncio.StreamReader, writer: asyncio.StreamWriter):
            try:
                req = (await asyncio.wait_for(reader.readline(), 5)).decode("latin-1")
                while (await asyncio.wait_for(reader.readline(), 5)).strip():
                    pass
                body = self.body
                if not req.startswith("GET /art.jpg") or body is None:
                    writer.write(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                else:
                    writer.write(b"HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nCache-Control: no-store\r\n"
                                 + f"Content-Length: {len(body)}\r\nConnection: close\r\n\r\n".encode() + body)
                await writer.drain()
            except Exception as exc:
                log.info("art request failed: %s", exc)
            finally:
                writer.close()

        try:
            server = await asyncio.start_server(handle, "0.0.0.0", ART_PORT)
            log.info("art relay on port %d", ART_PORT)
            return server
        except OSError as exc:
            log.warning("art relay could not start: %s", exc)
            return None


# ---- screen ---------------------------------------------------------------------------------------
class PlayingScreen(Screen):
    """Screen that also follows the firmware's Save text sensor."""

    def __init__(self, host: str, on_save):
        super().__init__(host, "set_playing", "sensecap-nowplaying")
        self.on_save = on_save
        self.save_key = None
        self.seen_first = False

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        self.save_key = next((e.key for e in entities
                              if isinstance(e, TextSensorInfo) and e.object_id == "save"), None)
        self.seen_first = False

        def on_state(st):
            if not isinstance(st, TextSensorState) or st.key != self.save_key:
                return
            first, self.seen_first = not self.seen_first, True
            if first or st.missing_state:
                return  # the state from before this connection: not a new tap
            parts = st.state.split(" ", 1)
            if len(parts) == 2 and parts[1]:
                self.on_save(parts[1])

        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else " (no set_playing action: other firmware?)")
        self.connected.set()


# ---- main loop -------------------------------------------------------------------------------------
class Player:
    def __init__(self):
        self.state = "idle"
        self.title = self.artist = self.album = self.uri = ""
        self.progress = self.duration = 0
        self.next = ""
        self.device = ("", "")
        self.saved = False
        self.note = ""
        self.last = self.load_last()

    @staticmethod
    def load_last() -> dict:
        try:
            return json.loads(LAST.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {}

    def remember(self, art_url: str):
        self.last = {"title": self.title, "artist": self.artist, "album": self.album, "art": art_url}
        try:
            LAST.write_text(json.dumps(self.last), encoding="utf-8")
        except OSError:
            pass

    def lines(self, art: Art, with_time: bool = True) -> str:
        if self.state in ("setup", "idle"):
            t = self.last if self.state == "idle" else {}
            out = [f"state\t{self.state}",
                   "\t".join(["track", clean(t.get("title"), 80), clean(t.get("artist"), 80),
                              clean(t.get("album"), 80), ""]),
                   "time\t0\t0", "next\t", "device\t\t", "saved\t0"]
        else:
            out = [f"state\t{self.state}",
                   "\t".join(["track", clean(self.title, 80), clean(self.artist, 80), clean(self.album, 80),
                              self.uri]),
                   f"time\t{self.progress if with_time else 0}\t{self.duration}",
                   f"next\t{clean(self.next, 80)}",
                   f"device\t{self.device[0]}\t{clean(self.device[1], 30)}",
                   f"saved\t{int(self.saved)}"]
        out += [f"art\t{art.token}", f"color\t{art.color}"]
        if self.note:
            out.append(f"note\t{self.note}")
        return "\n".join(out)


def artists_of(item: dict) -> str:
    if item.get("type") == "episode":
        return (item.get("show") or {}).get("name") or ""
    return ", ".join(a.get("name", "") for a in item.get("artists") or [])


def cover_url(item: dict) -> str:
    images = ((item.get("album") or {}).get("images") if item.get("type") != "episode" else item.get("images")) or []
    if not images:
        images = (item.get("show") or {}).get("images") or []
    fit = [i for i in images if (i.get("width") or 0) >= ART_SIZE]
    pick = min(fit, key=lambda i: i.get("width") or 0) if fit else (images[0] if images else None)
    return (pick or {}).get("url", "")


async def run(args):
    player, art = Player(), Art()
    saves: asyncio.Queue[str] = asyncio.Queue()
    screen = None if args.print else PlayingScreen(args.host, lambda uri: saves.put_nowait(uri))
    if screen:
        await screen.start()
    server = await art.serve()  # noqa: F841  (kept open for the life of the loop)
    last_text, last_sent = None, 0.0
    queue_checked, queue_for = 0.0, ""
    async with httpx.AsyncClient(timeout=20, headers={"User-Agent": "sensecap-nowplaying/0.1"}) as http:
        sp = Spotify(http)
        if player.last.get("art"):
            await art.set(http, player.last["art"])
        while True:
            try:
                while not saves.empty():
                    uri = saves.get_nowait()
                    if uri != player.uri or player.saved:
                        continue
                    r = await sp.call("PUT", "/me/library", uris=uri)
                    if r is not None and r.status_code in (200, 201, 204):
                        player.saved = True
                        log.info("saved %s", uri)
                    else:
                        log.info("save failed: %s", r.status_code if r is not None else "no response")
                        player.note = "Save failed"

                r = await sp.call("GET", "/me/player", additional_types="track,episode")
                if r is not None:
                    player.note = ""
                    data = r.json() if r.status_code == 200 and r.content else None
                    item = (data or {}).get("item")
                    if not item:
                        player.state = "idle"
                        player.uri = ""
                    else:
                        changed = item.get("uri") != player.uri
                        player.state = "playing" if data.get("is_playing") else "paused"
                        player.title = item.get("name") or ""
                        player.artist = artists_of(item)
                        player.album = (item.get("album") or {}).get("name") or (item.get("show") or {}).get("name") or ""
                        player.uri = item.get("uri") or ""
                        player.duration = int(item.get("duration_ms") or 0)
                        player.progress = int(data.get("progress_ms") or 0)
                        dev = data.get("device") or {}
                        player.device = (dev.get("type") or "", dev.get("name") or "")
                        if changed:
                            url = cover_url(item)
                            await art.set(http, url)
                            player.remember(url)
                            c = await sp.call("GET", "/me/library/contains", uris=player.uri) if player.uri else None
                            player.saved = bool(c is not None and c.status_code == 200 and (c.json() or [False])[0])
                        if changed or time.time() - queue_checked > 60 or queue_for != player.uri:
                            q = await sp.call("GET", "/me/player/queue")
                            queue_checked, queue_for = time.time(), player.uri
                            if q is not None and q.status_code == 200:
                                nxt = ((q.json() or {}).get("queue") or [None])[0]
                                player.next = f"{nxt.get('name', '')} · {artists_of(nxt)}" if nxt else ""
            except NotSetUp:
                player.state, player.note = "setup", ""
            except httpx.HTTPError as exc:
                log.info("spotify unreachable: %s", exc)
                player.note = "Spotify unreachable"

            text = player.lines(art)
            compare = player.lines(art, with_time=False)  # progress alone doesn't need a resend
            if compare != last_text or time.time() - last_sent > 20:
                if screen:
                    if await screen.send(text):
                        last_text, last_sent = compare, time.time()
                else:
                    if compare != last_text:
                        print("----", time.strftime("%H:%M:%S"))
                        print(text, flush=True)
                    last_text, last_sent = compare, time.time()

            wait = 4 if player.state == "playing" else 10 if player.state in ("paused", "idle") else 10
            if player.state == "playing" and player.duration:
                left = (player.duration - player.progress) / 1000 + 0.5
                wait = max(1.0, min(wait, left))  # catch the track change promptly
            try:
                await asyncio.wait_for(_next_save(saves), wait)
            except asyncio.TimeoutError:
                pass


async def _next_save(q: asyncio.Queue):
    uri = await q.get()
    q.put_nowait(uri)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-nowplaying.local")
    ap.add_argument("--print", action="store_true", help="print what would be sent instead of sending")
    ap.add_argument("--login", action="store_true", help="connect Spotify (Authorization Code + PKCE)")
    ap.add_argument("--client-id", help="Spotify app Client ID for --login (asked for when missing)")
    args = ap.parse_args()
    if args.login:
        login(args.client_id)
        return
    setup_logging("nowplaying", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
