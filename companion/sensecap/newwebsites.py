"""Sample public CT entries and remember the first time this companion observes each DNS name."""
import base64
import binascii
import logging
import sqlite3
import time
from datetime import UTC, datetime

from cryptography import x509
from cryptography.x509.oid import ExtensionOID

from . import LOGS
from .observations import main

LOG_LIST = "https://www.gstatic.com/ct/log_list/v3/log_list.json"
SAMPLE = 24


def certificate_names(entry):
    leaf = base64.b64decode(entry["leaf_input"], validate=True)
    if len(leaf) < 15 or leaf[:2] != b"\0\0":
        return []
    kind = int.from_bytes(leaf[10:12], "big")
    if kind == 0:
        vector = leaf[12:]
    elif kind == 1:
        vector = base64.b64decode(entry["extra_data"], validate=True)
    else:
        return []
    size = int.from_bytes(vector[:3], "big")
    if size == 0 or len(vector) < size + 3:
        return []
    cert = x509.load_der_x509_certificate(vector[3:3 + size])
    san = cert.extensions.get_extension_for_oid(ExtensionOID.SUBJECT_ALTERNATIVE_NAME)
    result = set()
    for value in san.value.get_values_for_type(x509.DNSName):
        domain = value.lower().removeprefix("*.").rstrip(".")
        if "." in domain and len(domain) <= 253 and all(ch.isascii() and (ch.isalnum() or ch in "-.") for ch in domain):
            result.add(domain)
    return sorted(result)


class Certificates:
    def __init__(self, db=None):
        if db is None:
            LOGS.mkdir(exist_ok=True)
            db = LOGS / "newwebsites.sqlite3"
        self.conn = sqlite3.connect(db)
        self.conn.execute("CREATE TABLE IF NOT EXISTS domains (name TEXT PRIMARY KEY, suffix TEXT NOT NULL, seen INTEGER NOT NULL)")
        self.conn.execute("CREATE INDEX IF NOT EXISTS domains_seen ON domains(seen)")
        self.conn.execute("CREATE TABLE IF NOT EXISTS cursors (url TEXT PRIMARY KEY, next_index INTEGER NOT NULL)")
        self.logs = []
        self.refresh_at = 0

    async def select_logs(self, http, now):
        response = await http.get(LOG_LIST)
        response.raise_for_status()
        date = datetime.fromtimestamp(now, UTC).strftime("%Y-%m-%dT%H:%M:%SZ")
        candidates = []
        for operator in response.json()["operators"]:
            for item in operator.get("logs", []):
                interval = item.get("temporal_interval", {})
                if ("usable" in item["state"] and interval.get("start_inclusive", "") <= date
                        and date < interval.get("end_exclusive", "9999")):
                    candidates.append((item["url"].rstrip("/"), operator["name"]))
        if not candidates:
            raise RuntimeError("No usable RFC 6962 logs in the current interval")
        self.logs = candidates
        self.refresh_at = now + 86400

    async def sample(self, http, url, now):
        head = await http.get(f"{url}/ct/v1/get-sth")
        head.raise_for_status()
        tree = head.json()
        if now - tree["timestamp"]/1000 > 86400:
            raise ValueError("CT tree head is more than a day old")
        end = int(tree["tree_size"])
        cursor = self.conn.execute("SELECT next_index FROM cursors WHERE url=?", (url,)).fetchone()
        start = max(0, end - SAMPLE, cursor[0] if cursor else 0)
        if start >= end:
            return
        response = await http.get(f"{url}/ct/v1/get-entries", params={"start": start, "end": end-1})
        response.raise_for_status()
        entries = response.json()["entries"]
        if not entries:
            raise ValueError("Empty CT batch")
        with self.conn:
            for entry in entries:
                try:
                    names = certificate_names(entry)
                except (KeyError, ValueError, binascii.Error, x509.ExtensionNotFound, x509.DuplicateExtension):
                    continue
                self.conn.executemany("INSERT OR IGNORE INTO domains VALUES (?, ?, ?)",
                                      ((n, n.rsplit(".", 1)[1], now) for n in names))
            self.conn.execute("INSERT OR REPLACE INTO cursors VALUES (?, ?)", (url, start + len(entries)))

    async def fetch(self, http):
        now = int(time.time())
        if now >= self.refresh_at:
            await self.select_logs(http, now)
        for idx, (url, operator) in enumerate(self.logs):
            try:
                await self.sample(http, url, now)
            except Exception as exc:
                logging.getLogger(__name__).warning("CT log %s unavailable: %s", operator, exc)
                continue
            self.logs.insert(0, self.logs.pop(idx))
            break
        else:
            raise RuntimeError("No configured CT log answered")
        cutoff = now - 86400
        total = self.conn.execute("SELECT count(*) FROM domains WHERE seen >= ?", (cutoff,)).fetchone()[0]
        result = [f"sample\t{now}\t{total}\t{operator}"]
        for name, seen in self.conn.execute("SELECT name,seen FROM domains ORDER BY seen DESC,rowid DESC LIMIT 8"):
            result.append(f"name\t{name}\t{datetime.fromtimestamp(seen, UTC):%H:%M}")
        groups = self.conn.execute("SELECT suffix,count(*) AS n FROM domains WHERE seen>=? GROUP BY suffix ORDER BY n DESC,suffix LIMIT 4", (cutoff,))
        result.extend(f"tld\t{suffix}\t{count}" for suffix, count in groups)
        return ["\n".join(result)]


if __name__ == "__main__":
    main("newwebsites", Certificates().fetch, 30)
