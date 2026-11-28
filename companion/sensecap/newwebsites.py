"""Feeds the New Websites firmware (newwebsites.yaml): names from the Certificate Transparency logs.

Every publicly trusted HTTPS certificate is written to public append-only logs. This reads them directly:
the tiled ("static-ct-api") logs in Google's log list, which are plain cacheable files meant for monitors.
  www.gstatic.com/ct/log_list/v3/log_list.json   which logs exist (daily)
  <log>/checkpoint                               tree size; its growth is the exact rate of new entries
  <log>/tile/data/<n>                            256 entries; only the first 40 KB of the newest full tile
  publicsuffix.org/list/public_suffix_list.dat   where a registrable domain starts (monthly, cached)
One log is sampled every 12 s, the busiest few in turn, so each sees a request about once a minute. No keys.
The sample is roughly one entry in forty; shares on screen are shares of the sample.

Lines sent to the `set_newwebsites` action (tab-separated):
  now   epoch utc_offset_s
  rate  entries_per_s_x10 logs log_name
  n     name registrable_offset kind(A own domain, S subdomain, H hosted page) issuer names_on_cert epoch
  tick  tld:n,...            this sample by ending, for the map
  tlds  sample_size tld:n,...   busiest endings, last hour
  iss   issuer:n,...            busiest issuers, last hour
  cc    tld:n,...               two-letter endings, last hour
  min   v,...                   entries/s, one value a minute, last hour
  day   v,...                   entries/s, one value per 10 minutes, last 24 hours (-1 = no reading)

Run: uv run python -m sensecap.newwebsites [--host sensecap-newwebsites.local] [--print] [--once]
"""
import argparse
import asyncio
import codecs
import json
import logging
import re
import time
import zlib
from collections import Counter, OrderedDict, deque
from datetime import UTC, datetime

import httpx
from cryptography import x509
from cryptography.x509.oid import ExtensionOID, NameOID

from . import LOGS
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.newwebsites")

LOG_LIST = "https://www.gstatic.com/ct/log_list/v3/log_list.json"
PSL_URL = "https://publicsuffix.org/list/public_suffix_list.dat"
PSL_FILE = LOGS / "public_suffix_list.dat"
DAY_FILE = LOGS / "newwebsites_day.json"
UA = {"User-Agent": "sensecap-newwebsites/2.0 (desk display, samples one tile a cycle)"}
CYCLE = 12
RANGE = 40_000
SHOW = 14

# Names with these inside stay off the screen (adult, gambling, slurs, and the usual phishing bait). rot13.
BLOCK = codecs.decode(
    "cbea kkk frk nqhyg ahqr anxrq rfpbeg uragnv shpx fuvg ovgpu phag qvpx pbpx chffl juber fyhg anmv uvgyre encr "
    "vaprfg zvys nany obbo gvgf srgvfu oqfz xvax rebgvp baylsnaf pnztvey pnfvab cbxre orggvat wnpxcbg fybgf 1korg "
    "ivnten pvnyvf avtt snttbg xvxr ergneq genaal puvax cnlcny nccyrvq vpybhq argsyvk pbvaonfr ovanapr zrgnznfx "
    "yrqtre germbe ybtva fvtava irevsl jnyyrg nveqebc tvirnjnl obahf serrfcva ubbxhc qngvat yrjq wvunq "
    "org fybg gbtry whqv tnpbe wvyv ybggb ybggrel gbgb irtnf fcva tnzoy jva88 obxrc xnmvab xnfvab shp shx spx cuhpx",
    "rot13").split()
# First labels that are plumbing, not a site.
DULL = {"mail", "webmail", "cpanel", "webdisk", "cpcalendars", "cpcontacts", "autodiscover", "autoconfig", "whm",
        "ftp", "smtp", "imap", "pop", "pop3", "mta-sts", "ns1", "ns2", "mx", "vpn", "remote", "owa", "api", "cdn",
        "static", "dev", "test", "staging", "stage", "uat", "qa", "admin", "portal", "gateway", "proxy", "git"}
INFRA = ("amazonaws.com", "cloudfront.net", "azure.com", "windows.net", "googleusercontent.com", "sslip.io",
         "nip.io", "plex.direct", "traefik.me", "ts.net", "trycloudflare.com", "ngrok.io", "ngrok-free.app")
ISSUERS = {"LET'S ENCRYPT": "LET'S ENCRYPT", "GOOGLE TRUST SERVICES": "GOOGLE", "SECTIGO": "SECTIGO",
           "DIGICERT": "DIGICERT", "ZEROSSL": "ZEROSSL", "AMAZON": "AMAZON", "GODADDY": "GODADDY",
           "MICROSOFT": "MICROSOFT", "GLOBALSIGN": "GLOBALSIGN", "ENTRUST": "ENTRUST", "SSL CORP": "SSL.COM",
           "BUYPASS": "BUYPASS", "IDENTRUST": "IDENTRUST", "ACTALIS": "ACTALIS", "TRUSTASIA": "TRUSTASIA",
           "HELLENIC": "HARICA", "UNIZETO": "CERTUM", "ASSECO": "CERTUM", "CLOUDFLARE": "CLOUDFLARE",
           "STARFIELD": "GODADDY", "INTERNET SECURITY RESEARCH": "LET'S ENCRYPT", "CERTAINLY": "FASTLY",
           "TELEKOM": "TELEKOM", "SWISSSIGN": "SWISSSIGN", "GEOTRUST": "DIGICERT", "COMODO": "SECTIGO"}


# ---- names ---------------------------------------------------------------------------------------------
class Suffixes:
    """The Public Suffix List: where the registrable part of a name starts, and whether that is a hosting service."""

    def __init__(self, text):
        self.rules, self.private, self.wild, self.keep = set(), set(), set(), set()
        private = False
        for line in text.splitlines():
            line = line.strip()
            if "BEGIN PRIVATE DOMAINS" in line:
                private = True
            if not line or line.startswith("//"):
                continue
            rule = line.split()[0].lower()
            if rule.startswith("!"):
                self.keep.add(rule[1:])
            elif rule.startswith("*."):
                self.wild.add(rule[2:])
            else:
                self.rules.add(rule)
                if private:
                    self.private.add(rule)

    def split(self, name):
        """(offset of the registrable domain in name, hosted?) or None when the name is itself a suffix."""
        labels = name.split(".")
        cut = len(labels) - 1                       # default: the last label is the suffix
        hosted = False
        for i in range(len(labels)):
            tail = ".".join(labels[i:])
            if tail in self.keep:
                cut = i + 1
                break
            if tail in self.rules:
                cut, hosted = i, tail in self.private
                break
            if ".".join(labels[i + 1:]) in self.wild and i + 1 < len(labels):
                cut = i
                break
        if cut < 1:
            return None
        return len(".".join(labels[:cut - 1])) + (1 if cut > 1 else 0), hosted


_HEX = re.compile(r"[0-9a-f]{8,}")
_ORDINARY = re.compile(r"[a-z0-9]([a-z0-9-]*[a-z0-9])?(\.[a-z0-9]([a-z0-9-]*[a-z0-9])?)+")


def presentable(name):
    """Ordinary characters, not machine-made, nothing from the block list."""
    if len(name) > 44 or not _ORDINARY.fullmatch(name) or "xn--" in name or name.endswith(INFRA):
        return False
    squeezed = name.replace("-", "").replace(".", "")
    if any(word in name or word in squeezed for word in BLOCK):
        return False
    for label in name.split(".")[:-1]:
        digits = sum(c.isdigit() for c in label)
        letters = [c for c in label if c.isalpha()]
        if len(label) > 24 or digits >= 5 or (digits and _HEX.search(label)):
            return False
        vowels = sum(c in "aeiouy" for c in letters)
        if (len(letters) >= 8 and vowels < len(letters) * 0.18) or (not vowels and (len(letters) >= 4 or digits)):
            return False
        if sum(a.isdigit() != b.isdigit() for a, b in zip(label, label[1:])) >= 3:
            return False                            # letters and digits shuffled together
    return True


def issuer_name(cert):
    try:
        org = cert.issuer.get_attributes_for_oid(NameOID.ORGANIZATION_NAME)
        raw = (org[0].value if org else cert.issuer.get_attributes_for_oid(NameOID.COMMON_NAME)[0].value).upper()
    except (IndexError, ValueError):
        return "UNKNOWN"
    for key, short in ISSUERS.items():
        if key in raw:
            return short
    raw = re.sub(r"[^A-Z0-9 .'-]", "", raw)
    raw = re.sub(r"\s+(INC|LLC|LTD|LIMITED|CORPORATION|CORP|GMBH|NV-SA|S\.A\.|SA|AG|CO)\.?$", "", raw.strip())
    return raw[:14].strip() or "UNKNOWN"


def tile_path(n):
    parts = []
    while True:
        parts.append(f"{n % 1000:03d}")
        n //= 1000
        if not n:
            break
    parts.reverse()
    return "/".join(["x" + p for p in parts[:-1]] + [parts[-1]])


def tile_entries(data):
    """(timestamp_ms, certificate DER) for every complete entry at the start of a data tile."""
    out, pos, size = [], 0, len(data)

    def take(p, width):
        return p + width + int.from_bytes(data[p:p + width], "big")

    while pos + 13 <= size:
        stamp, kind = int.from_bytes(data[pos:pos + 8], "big"), int.from_bytes(data[pos + 8:pos + 10], "big")
        p = pos + 10
        if kind == 0:
            end = take(p, 3)
            cert, p = data[p + 3:end], end
        elif kind == 1:
            p = take(p + 32, 3)                     # issuer key hash, TBS certificate
        else:
            break
        p = take(p, 2)                              # extensions (the leaf index)
        if kind == 1:
            end = take(p, 3)
            cert, p = data[p + 3:end], end          # the precertificate itself
        p = take(p, 2)                              # chain fingerprints
        if p > size:
            break
        out.append((stamp, cert))
        pos = p
    return out


# ---- the sampler ---------------------------------------------------------------------------------------
class Sampler:
    def __init__(self, http):
        self.http = http
        self.logs = []                  # {name, operator, url, size, at, rate, last_tile, rest_until}
        self.logs_at = 0.0
        self.turn = 0
        self.psl = None
        self.seen = OrderedDict()       # certificate serials, so a precertificate and its certificate count once
        self.hour = deque()             # (time, tld, issuer)
        self.minutes = deque(maxlen=60)  # (minute, rate)
        self.day = {}                   # 10-minute bin -> [sum, n]
        self.sample = ("", "")
        try:
            self.day = {int(k): v for k, v in json.loads(DAY_FILE.read_text(encoding="utf-8")).items()}
        except (OSError, ValueError):
            pass

    async def suffixes(self):
        try:
            fresh = PSL_FILE.exists() and time.time() - PSL_FILE.stat().st_mtime < 30 * 86400
            if not fresh:
                r = await self.http.get(PSL_URL, headers=UA, timeout=30)
                r.raise_for_status()
                LOGS.mkdir(exist_ok=True)
                PSL_FILE.write_text(r.text, encoding="utf-8")
        except (httpx.HTTPError, OSError) as exc:
            log.warning("public suffix list: %s", exc)
        try:
            self.psl = Suffixes(PSL_FILE.read_text(encoding="utf-8"))
        except OSError:
            self.psl = Suffixes("co.uk\ncom.au\ncom.br\nco.jp\nco.nz\nco.za\ncom.cn\ncom.mx\nco.in\ncom.tr\n")

    async def find_logs(self):
        r = await self.http.get(LOG_LIST, headers=UA, timeout=30)
        r.raise_for_status()
        now = datetime.now(UTC)
        soon = now.replace(year=now.year + 1).strftime("%Y-%m-%dT%H:%M:%SZ")
        today = now.strftime("%Y-%m-%dT%H:%M:%SZ")
        old = {x["url"]: x for x in self.logs}
        found = []
        for operator in r.json()["operators"]:
            for item in operator.get("tiled_logs", []):
                span = item.get("temporal_interval", {})
                state = item.get("state", {})
                if not ("usable" in state or "qualified" in state):
                    continue
                if not (span.get("start_inclusive", "") <= soon and today < span.get("end_exclusive", "9999")):
                    continue                        # shards for certificates that expire in the coming year
                url = item["monitoring_url"].rstrip("/")
                found.append(old.get(url) or {"name": item["description"].upper(), "operator": operator["name"].upper(),
                                              "url": url, "size": 0, "at": 0.0, "rate": None, "last_tile": -1,
                                              "rest_until": 0.0})
        if not found:
            raise RuntimeError("no tiled CT logs in the log list")
        self.logs, self.logs_at = found, time.time()

    async def checkpoint(self, lg):
        if time.time() < lg["rest_until"]:
            return False
        try:
            r = await self.http.get(lg["url"] + "/checkpoint", headers=UA, timeout=15)
            r.raise_for_status()
            size, now = int(r.text.split("\n")[1]), time.time()
        except (httpx.HTTPError, ValueError, IndexError) as exc:
            lg["rest_until"] = time.time() + 600
            log.info("%s rests ten minutes: %s", lg["name"], exc)
            return False
        if lg["at"] and now - lg["at"] >= 5 and size >= lg["size"]:
            rate = (size - lg["size"]) / (now - lg["at"])
            lg["rate"] = rate if lg["rate"] is None else lg["rate"] * 0.5 + rate * 0.5
        if not lg["at"] or now - lg["at"] >= 5:
            lg["size"], lg["at"] = size, now
        return True

    async def tile(self, lg):
        n = lg["size"] // 256 - 1
        if n < 0 or n == lg["last_tile"]:
            return []
        lg["last_tile"] = n
        try:
            async with self.http.stream("GET", f"{lg['url']}/tile/data/{tile_path(n)}", timeout=20,
                                        headers=dict(UA, Range=f"bytes=0-{RANGE - 1}")) as r:
                if r.status_code not in (200, 206):
                    raise httpx.HTTPError(f"status {r.status_code}")
                raw = b""
                async for part in r.aiter_raw():
                    raw += part
                    if len(raw) >= RANGE:
                        break                       # a server that ignores Range still only sends this much
                zipped = r.headers.get("content-encoding", "") == "gzip"
        except httpx.HTTPError as exc:
            lg["rest_until"] = time.time() + 600
            log.info("%s rests ten minutes: %s", lg["name"], exc)
            return []
        if zipped or raw[:2] == b"\x1f\x8b":
            try:
                raw = zlib.decompressobj(47).decompress(raw)
            except zlib.error:
                return []
        return tile_entries(raw)

    def read(self, stamp, der):
        """One certificate -> (tld, issuer, display row or None)."""
        try:
            cert = x509.load_der_x509_certificate(der)
            serial = (cert.serial_number, cert.issuer.rfc4514_string())
            if serial in self.seen:
                return None
            self.seen[serial] = True
            if len(self.seen) > 20000:
                self.seen.popitem(last=False)
            san = cert.extensions.get_extension_for_oid(ExtensionOID.SUBJECT_ALTERNATIVE_NAME)
            names = [v.lower().rstrip(".") for v in san.value.get_values_for_type(x509.DNSName)]
        except (ValueError, x509.ExtensionNotFound, x509.DuplicateExtension, TypeError):
            return None
        if not names:
            return None
        issuer = issuer_name(cert)
        plain = sorted({n.removeprefix("*.") for n in names}, key=len)
        tld = plain[0].rsplit(".", 1)[-1]
        if not tld.isascii() or not tld.isalpha() or not 2 <= len(tld) <= 12:
            return None
        best = None
        for name in plain:
            name = name.removeprefix("www.")
            if not presentable(name):
                continue
            cut = self.psl.split(name)
            if not cut:
                continue
            offset, hosted = cut
            first = name.split(".")[0]
            kind = "S" if offset else ("H" if hosted else "A")
            rank = (kind == "S", offset > 0 and first in DULL, len(name))
            if best is None or rank < best[0]:
                best = (rank, name, offset, kind)
        row = None
        if best and not best[0][1]:
            row = (best[1], best[2], best[3], issuer, len(names), stamp // 1000)
        return tld, issuer, row

    async def cycle(self):
        """One checkpoint and one tile from the next busy log; returns the lines for the screen."""
        now = time.time()
        if not self.psl:
            await self.suffixes()
        if now - self.logs_at > 86400:
            await self.find_logs()
        fresh = [lg for lg in self.logs if lg["rate"] is None and now >= lg["rest_until"]]
        for lg in fresh[:6]:                        # learn every log's pace a few at a time
            await self.checkpoint(lg)
        stale = sorted((lg for lg in self.logs if lg["rate"] is not None), key=lambda lg: lg["at"])
        for lg in stale[:2]:
            if now - lg["at"] > 120:
                await self.checkpoint(lg)
        busy = sorted((lg for lg in self.logs if (lg["rate"] or 0) > 5 and now >= lg["rest_until"]),
                      key=lambda lg: -lg["rate"])[:8] or [lg for lg in self.logs if now >= lg["rest_until"]][:8]
        names, ticks = [], Counter()
        if busy:
            lg = busy[self.turn % len(busy)]
            self.turn += 1
            if await self.checkpoint(lg):
                self.sample = (lg["operator"], lg["name"])
                taken = set()
                for stamp, der in await self.tile(lg):
                    got = self.read(stamp, der)
                    if not got:
                        continue
                    tld, issuer, row = got
                    ticks[tld] += 1
                    self.hour.append((now, tld, issuer))
                    if row:
                        site = row[0][row[1]:]
                        if site not in taken:
                            taken.add(site)
                            names.append(row)
        while self.hour and self.hour[0][0] < now - 3600:
            self.hour.popleft()
        rated = [lg for lg in self.logs if lg["rate"] is not None]
        total = sum(lg["rate"] for lg in rated)
        minute = int(now // 60)
        if rated:
            if self.minutes and self.minutes[-1][0] == minute:
                self.minutes[-1] = (minute, total)
            else:
                self.minutes.append((minute, total))
            slot = self.day.setdefault(int(now // 600), [0.0, 0])
            slot[0] += total
            slot[1] += 1
            self.day = {k: v for k, v in self.day.items() if k > now // 600 - 150}
            if self.turn % 25 == 0:
                try:
                    DAY_FILE.write_text(json.dumps(self.day), encoding="utf-8")
                except OSError:
                    pass
        # mostly sites' own domains, a few subdomains among them
        own = [r for r in names if r[2] != "S"][:SHOW - 4]
        names = own + [r for r in names if r[2] == "S"][:SHOW - len(own)]
        names.sort(key=lambda r: r[5])
        tlds = Counter(t for _, t, _ in self.hour)
        issuers = Counter(i for _, _, i in self.hour)

        def pairs(counter, n):
            return ",".join(f"{k}:{v}" for k, v in counter.most_common(n))

        offset = int(datetime.now().astimezone().utcoffset().total_seconds())
        lines = [f"now\t{int(now)}\t{offset}",
                 f"rate\t{int(total * 10)}\t{len(rated)}\t{self.sample[1]}"]
        lines += ["\t".join(["n", r[0], str(r[1]), r[2], r[3], str(r[4]), str(r[5])]) for r in names]
        if ticks:
            lines.append("tick\t" + pairs(ticks, 40))
        if self.hour:
            lines.append(f"tlds\t{len(self.hour)}\t" + pairs(tlds, 24))
            lines.append("iss\t" + pairs(issuers, 8))
            lines.append("cc\t" + pairs(Counter({k: v for k, v in tlds.items() if len(k) == 2}), 60))
        mins = dict(self.minutes)
        lines.append("min\t" + ",".join(str(int(mins.get(m, -1))) for m in range(minute - 59, minute + 1)))
        ten = int(now // 600)
        lines.append("day\t" + ",".join(str(int(self.day[b][0] / self.day[b][1])) if b in self.day else "-1"
                                        for b in range(ten - 143, ten + 1)))
        return "\n".join(lines)


async def run(args):
    screen = None if args.print else Screen(args.host, "set_newwebsites", "sensecap-newwebsites")
    if screen:
        await screen.start()
    async with httpx.AsyncClient(follow_redirects=True) as http:
        sampler = Sampler(http)
        cycles = 0
        while True:
            started = time.monotonic()
            try:
                message = await sampler.cycle()
            except (httpx.HTTPError, RuntimeError, ValueError, KeyError) as exc:
                if args.print and args.once:
                    raise
                log.warning("cycle failed: %s", exc)
                await asyncio.sleep(30)
                continue
            cycles += 1
            if args.print:
                if not args.once or cycles >= 3:    # the third cycle has a rate to show
                    print(message, flush=True)
                if args.once and cycles >= 3:
                    return
            elif screen.service is not None:
                if await screen.send(message) and args.once:
                    return
            await asyncio.sleep(max(1.0, (5 if cycles < 3 else CYCLE) - (time.monotonic() - started)))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--host", default="sensecap-newwebsites.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="one message, then exit")
    args = ap.parse_args()
    setup_logging("newwebsites", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
