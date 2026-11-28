"""Pieces every feeder shares: logging, the API key, a screen connection, text cleanup."""
import asyncio
import ipaddress
import json
import logging
import logging.handlers
import re
import unicodedata
from pathlib import Path

from . import FIRMWARE, LOGS

log = logging.getLogger("sensecap")


def setup_logging(name: str, console: bool = True):
    LOGS.mkdir(exist_ok=True)
    handlers: list[logging.Handler] = [logging.handlers.RotatingFileHandler(
        LOGS / f"{name}.log", maxBytes=500_000, backupCount=1, encoding="utf-8")]
    if console:
        handlers.append(logging.StreamHandler())
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(name)s %(message)s", handlers=handlers)
    logging.getLogger("aioesphomeapi").setLevel(logging.WARNING)
    logging.getLogger("httpx").setLevel(logging.WARNING)


def secret(key: str) -> str:
    for line in (FIRMWARE / "secrets.yaml").read_text(encoding="utf-8").splitlines():
        k, _, v = line.partition(":")
        if k.strip() == key:
            return v.strip().strip('"').strip("'")
    raise KeyError(f"{key} missing from firmware/secrets.yaml")


_SMART = {"\u2018": "'", "\u2019": "'", "\u201c": '"', "\u201d": '"', "\u2013": "-", "\u2014": " - ",
          "\u2026": "...", "\u00a0": " ", "\u00b7": "\u00b7", "\u00b0": "\u00b0"}


def clean(text: str, limit: int = 120) -> str:
    """Keep only what the screen fonts can draw: ASCII plus degree sign and middle dot."""
    text = "".join(_SMART.get(c, c) for c in str(text or ""))
    text = unicodedata.normalize("NFKD", text)
    text = "".join(c for c in text if (32 <= ord(c) < 127) or c in "\u00b0\u00b7")
    text = re.sub(r"\s+", " ", text).strip()
    return text if len(text) <= limit else text[: limit - 3].rstrip() + "..."


class Screen:
    """Keeps an encrypted API connection to the Indicator and calls one of its actions."""

    def __init__(self, host: str, action: str, client_name: str):
        from aioesphomeapi import APIClient, ReconnectLogic
        from .flasher import firmwares, load_state

        address = None
        if host.endswith(".local"):
            state = load_state()
            if state.get("last_ip") and state.get("active"):
                try:
                    configured = next((fw for fw in firmwares() if fw["id"] == state["active"]), None)
                    if configured and host == configured["host"] + ".local":
                        address = str(ipaddress.ip_address(state["last_ip"]))
                except (OSError, ValueError):
                    pass
        # Use the last working address without waiting for mDNS. Verify the node name
        # during the encrypted handshake in case DHCP has reassigned the address.
        self._fallback_host = host if address else None
        self.action = action
        self.client = APIClient(host, 6053, None, noise_psk=secret("api_key"), client_info=client_name,
                                addresses=[address] if address else None,
                                expected_name=host.removesuffix(".local") if address else None)
        self.service = None
        self.connected = asyncio.Event()
        self.logic = ReconnectLogic(client=self.client, on_connect=self._connected,
                                    on_disconnect=self._disconnected, name=host.removesuffix(".local"),
                                    on_connect_error=self._error)

    async def start(self):
        await self.logic.start()

    async def _connected(self):
        _, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        log.info("connected to screen%s", "" if self.service else f" (no {self.action} action: other firmware?)")
        self.connected.set()

    async def _disconnected(self, expected: bool):
        self.service = None
        self.connected.clear()
        log.info("screen disconnected")

    async def _error(self, err: Exception):
        if self._fallback_host:
            self.client.add_addresses([self._fallback_host])
            self._fallback_host = None
        log.info("screen not reachable: %s", err)

    async def send(self, text: str) -> bool:
        if not self.service:
            return False
        try:
            await self.client.execute_service(self.service, {"data": text})
            return True
        except Exception as exc:
            log.warning("send failed: %s", exc)
            return False


def dashboard_access() -> tuple[str, str] | None:
    """The Personal Dashboard agent address and key, reused from Claude Code's MCP setting.

    Read at run time and never copied anywhere; only the agent API on the Mac sees it.
    """
    try:
        cfg = json.loads((Path.home() / ".claude.json").read_text(encoding="utf-8"))
        srv = cfg["mcpServers"]["personal-dashboard"]
        base = srv["url"].rstrip("/").removesuffix("/mcp")
        return base, srv["headers"]["Authorization"]
    except (OSError, KeyError, ValueError):
        return None
