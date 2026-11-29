"""Shared by the maritime feeders (straits.py, port.py, lights.py): the AIS stream, what a ship is, and the
chart masks baked into their firmware headers.

Ships: aisstream.io over ONE websocket per companion. The key is the one Situation Room already has, read at
run time from its config and never copied, printed or logged. The subscription (a list of bounding boxes) can
change while connected: the new list is sent on the same socket. The service is free and may throttle or drop
the stream; the loop reconnects after a pause. Static data (name, type, size, destination) only comes every few
minutes, so it is cached per companion in logs/.

Charts: land from the OpenStreetMap coastline (ODbL) through Overpass, cached in logs/. The coastline keeps
land on its left: it is drawn into a fine raster, the raster is split into regions and each region is land or
water by a vote of points just left and right of every coastline segment.
"""
import asyncio
import json
import logging
import math
import re
import time
from collections import deque
from pathlib import Path

import httpx

from . import LOGS
from .common import clean

log = logging.getLogger("sensecap.seafeed")

AIS_URL = "wss://stream.aisstream.io/v0/stream"
AIS_CONFIG = Path(r"D:\Projects\Apps\situation-room\data\config.json")
AIS_TYPES = ["PositionReport", "ShipStaticData", "StandardClassBPositionReport", "ExtendedClassBPositionReport",
             "StaticDataReport"]
OVERPASS = ("https://overpass-api.de/api/interpreter", "https://overpass.kumi.systems/api/interpreter")
UA = {"User-Agent": "sensecap-seafeed/0.1"}
MAP_W, MAP_H = 480, 358                  # the chart area of the three firmwares (screen rows 26..383)

NAV_STATUS = {0: "UNDER WAY", 1: "AT ANCHOR", 2: "NOT UNDER COMMAND", 3: "RESTRICTED", 4: "DRAUGHT LIMITED",
              5: "MOORED", 6: "AGROUND", 7: "FISHING", 8: "SAILING"}
KIND_WORD = {"T": "TANKER", "C": "CARGO", "P": "PASSENGER", "G": "TUG", "H": "FISHING", "N": "NAVAL", "O": "VESSEL"}

# Flag from the first three digits of the MMSI (ITU maritime identification digits).
_MID = """201 ALBANIA|203 AUSTRIA|205 BELGIUM|207 BULGARIA|209 CYPRUS|210 CYPRUS|211 GERMANY|212 CYPRUS|213 GEORGIA
|214 MOLDOVA|215 MALTA|218 GERMANY|219 DENMARK|220 DENMARK|224 SPAIN|225 SPAIN|226 FRANCE|227 FRANCE|228 FRANCE
|229 MALTA|230 FINLAND|231 FAROE IS|232 UK|233 UK|234 UK|235 UK|236 GIBRALTAR|237 GREECE|238 CROATIA|239 GREECE
|240 GREECE|241 GREECE|242 MOROCCO|243 HUNGARY|244 NETHERLANDS|245 NETHERLANDS|246 NETHERLANDS|247 ITALY
|248 MALTA|249 MALTA|250 IRELAND|251 ICELAND|253 LUXEMBOURG|254 MONACO|255 MADEIRA|256 MALTA|257 NORWAY
|258 NORWAY|259 NORWAY|261 POLAND|262 MONTENEGRO|263 PORTUGAL|264 ROMANIA|265 SWEDEN|266 SWEDEN|269 SWITZERLAND
|270 CZECHIA|271 TURKEY|272 UKRAINE|273 RUSSIA|275 LATVIA|276 ESTONIA|277 LITHUANIA|278 SLOVENIA|279 SERBIA
|303 USA|304 ANTIGUA|305 ANTIGUA|306 CURACAO|307 ARUBA|308 BAHAMAS|309 BAHAMAS|310 BERMUDA|311 BAHAMAS
|312 BELIZE|314 BARBADOS|316 CANADA|319 CAYMAN IS|325 DOMINICA|327 DOMINICAN REP|330 GRENADA|334 HONDURAS
|338 USA|339 JAMAICA|341 ST KITTS|345 MEXICO|351 PANAMA|352 PANAMA|353 PANAMA|354 PANAMA|355 PANAMA|356 PANAMA
|357 PANAMA|362 TRINIDAD|366 USA|367 USA|368 USA|369 USA|370 PANAMA|371 PANAMA|372 PANAMA|373 PANAMA
|374 PANAMA|375 ST VINCENT|376 ST VINCENT|377 ST VINCENT|378 BR VIRGIN IS|403 SAUDI ARABIA|405 BANGLADESH
|408 BAHRAIN|412 CHINA|413 CHINA|414 CHINA|416 TAIWAN|417 SRI LANKA|419 INDIA|422 IRAN|425 IRAQ|428 ISRAEL
|431 JAPAN|432 JAPAN|438 JORDAN|440 S KOREA|441 S KOREA|447 KUWAIT|450 LEBANON|453 MACAO|455 MALDIVES
|457 MONGOLIA|461 OMAN|463 PAKISTAN|466 QATAR|468 SYRIA|470 UAE|471 UAE|473 YEMEN|475 YEMEN|477 HONG KONG
|503 AUSTRALIA|506 MYANMAR|508 BRUNEI|511 PALAU|512 NEW ZEALAND|514 CAMBODIA|515 CAMBODIA|518 COOK IS|520 FIJI
|525 INDONESIA|529 KIRIBATI|533 MALAYSIA|538 MARSHALL IS|542 NIUE|548 PHILIPPINES|553 PAPUA NG|557 SOLOMON IS
|561 SAMOA|563 SINGAPORE|564 SINGAPORE|565 SINGAPORE|566 SINGAPORE|567 THAILAND|570 TONGA|572 TUVALU
|574 VIETNAM|576 VANUATU|577 VANUATU|601 SOUTH AFRICA|603 ANGOLA|605 ALGERIA|613 CAMEROON|616 COMOROS
|617 CABO VERDE|619 IVORY COAST|620 COMOROS|621 DJIBOUTI|622 EGYPT|624 ETHIOPIA|625 ERITREA|626 GABON|627 GHANA
|629 GAMBIA|632 GUINEA|634 KENYA|636 LIBERIA|637 LIBERIA|642 LIBYA|645 MAURITIUS|647 MADAGASCAR|650 MOZAMBIQUE
|657 NIGERIA|659 NAMIBIA|662 SUDAN|663 SENEGAL|664 SEYCHELLES|667 SIERRA LEONE|671 TOGO|672 TUNISIA
|674 TANZANIA|677 TANZANIA|701 ARGENTINA|710 BRAZIL|720 BOLIVIA|725 CHILE|730 COLOMBIA|735 ECUADOR|750 GUYANA
|755 PARAGUAY|760 PERU|765 SURINAME|770 URUGUAY|775 VENEZUELA"""
MID = {int(p.split(" ", 1)[0]): p.split(" ", 1)[1] for p in _MID.replace("\n", "").split("|")}


def flag(mmsi) -> str:
    try:
        return MID.get(int(str(mmsi)[:3]), "")
    except ValueError:
        return ""


def text(s, limit=40) -> str:
    """Upper-case ASCII the 5x7 screen font can draw."""
    s = clean(str(s or "").replace("&", "+").replace("_", " ").replace("@", " "), limit).upper()
    return re.sub(r"\s+", " ", re.sub(r"[^A-Z0-9 .,:!?\-+/'%()<>]", "", s)).strip()


def ais_key() -> str | None:
    try:
        return json.loads(AIS_CONFIG.read_text(encoding="utf-8")).get("aisstreamKey") or None
    except (OSError, ValueError):
        return None


def kind_of(s: dict) -> tuple[str, str]:
    """(kind letter, type words). T tanker, C cargo, P passenger or ferry, G tug and work boats, H fishing,
    N naval and law enforcement, O everything else."""
    name = (s.get("name") or "").upper()
    code = s.get("type_code") or 0
    length = s.get("length") or 0
    if 80 <= code <= 89:
        return "T", "TANKER"
    if 70 <= code <= 79:
        return "C", "CARGO"
    if 60 <= code <= 69:
        return "P", ("FERRY" if "FERR" in name or length < 240 else "CRUISE SHIP") if length >= 60 else "PASSENGER"
    if 40 <= code <= 49:
        return "P", "HIGH SPEED CRAFT"
    if code in (31, 32, 52):
        return "G", "TUG"
    if code in (33, 53, 54):
        return "G", {33: "DREDGER", 53: "PORT TENDER", 54: "ANTI POLLUTION"}[code]
    if code == 30:
        return "H", "FISHING"
    if code == 35:
        return "N", "NAVAL"
    if code == 55:
        return "N", "LAW ENFORCEMENT"
    if code == 50:
        return "O", "PILOT"
    if code == 51:
        return "O", "SEARCH + RESCUE"
    if code == 36:
        return "O", "SAILING"
    if code == 37:
        return "O", "PLEASURE"
    if not code:
        if "PILOT" in name:
            return "O", "PILOT"
        if re.search(r"\b(TUG|SVITZER|SMIT|FAIRPLAY|MORAN|MCALLISTER)\b", name):
            return "G", "TUG"
        if re.search(r"\b(WARSHIP|NAVY|COAST GUARD|USCG|POLICE|CUSTOMS)\b", name):
            return "N", "NAVAL"
    return "O", "VESSEL"


class Fleet:
    """Every ship heard, by MMSI. `cache` (a file in logs/) keeps the static data between runs."""

    def __init__(self, cache: Path, on_fix=None):
        self.ships: dict[int, dict] = {}
        self.cache = cache
        self.on_fix = on_fix                # called with (ship, previous lat, previous lon, previous time) or Nones
        self.connected = False
        self.heard = 0                      # messages since the start
        self.known: dict[str, dict] = {}
        try:
            self.known = json.loads(cache.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            pass

    STATIC = ("name", "type_code", "length", "beam", "draught", "dest", "eta", "bow", "port")

    def save(self):
        for mmsi, s in self.ships.items():
            keep = {k: s[k] for k in self.STATIC if s.get(k) not in (None, "")}
            if keep:
                keep["seen"] = int(s.get("t") or time.time())
                self.known[str(mmsi)] = keep
        if len(self.known) > 6000:          # oldest out
            for k in sorted(self.known, key=lambda k: self.known[k].get("seen", 0))[:len(self.known) - 5000]:
                self.known.pop(k, None)
        try:
            LOGS.mkdir(exist_ok=True)
            self.cache.write_text(json.dumps(self.known), encoding="utf-8")
        except OSError:
            pass

    def _dims(self, s: dict, dim: dict):
        a, b, c, d = (dim.get(k) or 0 for k in "ABCD")
        if a + b:
            s["length"], s["bow"] = a + b, a
        if c + d:
            s["beam"], s["port"] = c + d, c

    def handle(self, m: dict):
        meta = m.get("MetaData") or {}
        mmsi = meta.get("MMSI")
        if not mmsi:
            return
        self.heard += 1
        s = self.ships.get(mmsi)
        if s is None:
            s = self.ships[mmsi] = {"mmsi": mmsi, **self.known.get(str(mmsi), {})}
            s.pop("seen", None)
        if (meta.get("ShipName") or "").strip() and not s.get("name"):
            s["name"] = meta["ShipName"].strip()
        msg = m.get("Message") or {}
        pos = (msg.get("PositionReport") or msg.get("StandardClassBPositionReport")
               or msg.get("ExtendedClassBPositionReport"))
        if pos:
            lat, lon = pos.get("Latitude", meta.get("latitude")), pos.get("Longitude", meta.get("longitude"))
            if lat is None or lon is None or abs(lat) > 90 or abs(lon) > 180 or (lat == 0 and lon == 0):
                return
            old = (s.get("lat"), s.get("lon"), s.get("t"))
            sog, cog, hdg = pos.get("Sog"), pos.get("Cog"), pos.get("TrueHeading")
            s.update(lat=lat, lon=lon, t=time.time(),
                     sog=0.0 if sog is None or sog >= 102.2 else float(sog),
                     cog=None if cog is None or cog >= 360 else float(cog),
                     hdg=None if hdg is None or hdg >= 360 else float(hdg))
            if "NavigationalStatus" in pos:
                s["status"] = pos["NavigationalStatus"]
            e = msg.get("ExtendedClassBPositionReport")
            if e:
                if e.get("Type"):
                    s["type_code"] = e["Type"]
                if (e.get("Name") or "").strip():
                    s["name"] = e["Name"].strip()
                self._dims(s, e.get("Dimension") or {})
            if self.on_fix:
                self.on_fix(s, *old)
        st = msg.get("ShipStaticData")
        if st:
            if st.get("Type"):
                s["type_code"] = st["Type"]
            self._dims(s, st.get("Dimension") or {})
            if st.get("MaximumStaticDraught"):
                s["draught"] = round(float(st["MaximumStaticDraught"]), 1)
            for src, dst in (("Name", "name"), ("Destination", "dest")):
                if (st.get(src) or "").strip():
                    s[dst] = st[src].strip()
            eta = st.get("Eta") or {}
            if eta.get("Month") and eta.get("Day") and (eta.get("Hour") or 0) < 24:
                s["eta"] = f"{eta['Day']:02d}/{eta['Month']:02d} {eta.get('Hour', 0):02d}:{eta.get('Minute', 0) % 60:02d}"
        sd = msg.get("StaticDataReport")
        if sd:
            a, b = sd.get("ReportA") or {}, sd.get("ReportB") or {}
            if a.get("Valid") and (a.get("Name") or "").strip():
                s["name"] = a["Name"].strip()
            if b.get("Valid"):
                if b.get("ShipType"):
                    s["type_code"] = b["ShipType"]
                self._dims(s, b.get("Dimension") or {})

    def prune(self, stale_s: float):
        now = time.time()
        for mmsi in [k for k, s in self.ships.items() if now - s.get("t", 0) > stale_s]:
            self.ships.pop(mmsi, None)


def in_box(s: dict, box) -> bool:
    return s.get("lat") is not None and box[0] <= s["lat"] <= box[2] and box[1] <= s["lon"] <= box[3]


async def ais_loop(fleet: Fleet, boxes):
    """One websocket for the life of the companion. `boxes()` returns the (south, west, north, east) boxes
    wanted now; when the answer changes the new subscription goes out on the same socket."""
    import websockets

    if not ais_key():
        log.info("no aisstream key in Situation Room's config: no ships")
        return
    wait = 20
    while True:
        try:
            async with websockets.connect(AIS_URL, open_timeout=60, ping_interval=30, max_size=2**20) as ws:
                sent = None
                started = time.time()
                while True:
                    want = [list(b) for b in boxes()]
                    if want != sent:
                        await ws.send(json.dumps({"APIKey": ais_key(), "FilterMessageTypes": AIS_TYPES,
                                                  "BoundingBoxes": [[[b[0], b[1]], [b[2], b[3]]] for b in want]}))
                        if sent is None:
                            log.info("AIS stream connected (%d boxes)", len(want))
                        sent = want
                        fleet.connected = True
                    try:
                        raw = await asyncio.wait_for(ws.recv(), 2.0)
                    except asyncio.TimeoutError:
                        continue
                    try:
                        m = json.loads(raw)
                        if m.get("error"):
                            log.info("AIS stream refused the subscription")
                            wait = 120
                            break
                        fleet.handle(m)
                    except (ValueError, TypeError, AttributeError):
                        pass
                    if time.time() - started > 120:
                        wait = 20
        except asyncio.CancelledError:
            raise
        except Exception as exc:
            log.info("AIS stream closed (%s)", type(exc).__name__)
        fleet.connected = False
        await asyncio.sleep(wait)
        wait = min(300, wait * 2)           # the service throttles: back off


# ---- sun ---------------------------------------------------------------------------------------------
def sun_elevation(unix: float, lat: float, lon: float) -> float:
    d = unix / 86400.0 - 10957.5            # days from J2000
    g = math.radians((357.529 + 0.98560028 * d) % 360)
    q = (280.459 + 0.98564736 * d) % 360
    lam = math.radians(q + 1.915 * math.sin(g) + 0.020 * math.sin(2 * g))
    eps = math.radians(23.439 - 0.00000036 * d)
    ra = math.atan2(math.cos(eps) * math.sin(lam), math.cos(lam))
    dec = math.asin(math.sin(eps) * math.sin(lam))
    gmst = (280.46061837 + 360.98564736629 * d) % 360
    ha = math.radians(gmst + lon) - ra
    la = math.radians(lat)
    return math.degrees(math.asin(math.sin(la) * math.sin(dec) + math.cos(la) * math.cos(dec) * math.cos(ha)))


# ---- charts ------------------------------------------------------------------------------------------
class Chart:
    """A still chart: centre and pixels per nautical mile, MAP_W x MAP_H pixels, north up."""

    def __init__(self, key: str, name: str, lat0: float, lon0: float, ppn: float):
        self.key, self.name, self.lat0, self.lon0, self.ppn = key, name, lat0, lon0, ppn
        self.klat = math.cos(math.radians(lat0))

    def xy(self, lat: float, lon: float) -> tuple[float, float]:
        return (MAP_W / 2 + (lon - self.lon0) * 60 * self.klat * self.ppn,
                MAP_H / 2 - (lat - self.lat0) * 60 * self.ppn)

    def ll(self, x: float, y: float) -> tuple[float, float]:
        return (self.lat0 - (y - MAP_H / 2) / self.ppn / 60,
                self.lon0 + (x - MAP_W / 2) / self.ppn / 60 / self.klat)

    def box(self, pad: float = 0.0):
        """(south, west, north, east), grown by `pad` of the chart's size on each side."""
        n, w = self.ll(-MAP_W * pad, -MAP_H * pad)
        s, e = self.ll(MAP_W * (1 + pad), MAP_H * (1 + pad))
        return (s, w, n, e)

    def inside(self, lat: float, lon: float, pad_px: float = 0) -> bool:
        x, y = self.xy(lat, lon)
        return -pad_px <= x < MAP_W + pad_px and -pad_px <= y < MAP_H + pad_px


def overpass(query: str, cache: str, max_age_days: float = 3650, tries: int = 6, timeout: float = 300) -> list:
    """Overpass elements, cached in logs/sea_<cache>.json (the public servers answer busy at times: retried)."""
    path = LOGS / f"sea_{cache}.json"
    try:
        if time.time() - path.stat().st_mtime < max_age_days * 86400:
            return json.loads(path.read_text(encoding="utf-8"))["elements"]
    except (OSError, ValueError, KeyError):
        pass
    code = 0
    with httpx.Client(headers=UA, timeout=timeout) as h:
        for attempt in range(tries):
            try:
                r = h.post(OVERPASS[attempt % len(OVERPASS)], data={"data": query})
                code = r.status_code
                if code == 200 and r.text.lstrip().startswith("{"):
                    LOGS.mkdir(exist_ok=True)
                    path.write_text(r.text, encoding="utf-8")
                    return r.json()["elements"]
            except httpx.HTTPError as exc:
                code = type(exc).__name__
            time.sleep(15 * (attempt + 1))
    raise SystemExit(f"Overpass kept failing for {cache} ({code})")


def bbox(box) -> str:
    return f"({box[0]:.4f},{box[1]:.4f},{box[2]:.4f},{box[3]:.4f})"


def rings(el: dict) -> list[tuple[list, bool]]:
    """(points, is_outer) rings of a closed way or a multipolygon relation fetched with `out geom`."""
    if el["type"] == "way":
        g = [(p["lat"], p["lon"]) for p in el.get("geometry", [])]
        return [(g, True)] if len(g) > 3 and g[0] == g[-1] else []
    out = []
    for role in ("outer", "inner"):
        parts = [[(p["lat"], p["lon"]) for p in m.get("geometry", [])] for m in el.get("members", [])
                 if m.get("type") == "way" and (m.get("role") or "outer") == role and m.get("geometry")]
        while parts:
            ring = parts.pop()
            grew = True
            while ring[0] != ring[-1] and grew:
                grew = False
                for i, p in enumerate(parts):
                    if p[0] == ring[-1]:
                        ring += p[1:]
                    elif p[-1] == ring[-1]:
                        ring += p[-2::-1]
                    else:
                        continue
                    parts.pop(i)
                    grew = True
                    break
            if len(ring) > 3:
                out.append((ring, role == "outer"))
    return out


def _vote(ways, W: int, H: int):
    """(land-or-coast uint8 [H][W], region ids, set of region ids that got a vote) for coastline ways in pixels."""
    import numpy as np
    from PIL import Image, ImageDraw

    img = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(img)
    for w in ways:
        d.line(w, fill=1, width=1)
    line = img.tobytes()
    comp = [0] * (W * H)
    cid = 0
    for start in range(W * H):
        if line[start] or comp[start]:
            continue
        cid += 1
        comp[start] = cid
        q = deque([start])
        while q:
            i = q.popleft()
            x = i % W
            for j in (i - 1 if x else -1, i + 1 if x < W - 1 else -1, i - W, i + W):
                if 0 <= j < W * H and not line[j] and not comp[j]:
                    comp[j] = cid
                    q.append(j)
    votes: dict[int, int] = {}
    for w in ways:
        pts, acc = [w[0]], 0.0              # the way again, a point every 2 px, so fine detail still votes
        for (ax, ay), (bx, by) in zip(w, w[1:]):
            ln = math.hypot(bx - ax, by - ay)
            t = 2.0 - acc
            while t <= ln:
                pts.append((ax + (bx - ax) * t / ln, ay + (by - ay) * t / ln))
                t += 2.0
            acc = (acc + ln) % 2.0
        for (ax, ay), (bx, by) in zip(pts, pts[2:]):
            dx, dy = bx - ax, by - ay
            ln = math.hypot(dx, dy)
            if ln < 1.0:
                continue
            mx, my = (ax + bx) / 2, (ay + by) / 2
            for sgn in (1, -1):             # screen y points down: the geographic left of (dx, dy) is (dy, -dx)
                for off in (1.6, 3.0):
                    px_, py_ = int(mx + sgn * dy / ln * off), int(my - sgn * dx / ln * off)
                    if 0 <= px_ < W and 0 <= py_ < H and comp[py_ * W + px_]:
                        c = comp[py_ * W + px_]
                        votes[c] = votes.get(c, 0) + sgn
                        break
    land = np.zeros(cid + 1, dtype=np.uint8)
    for c, v in votes.items():
        land[c] = 1 if v > 0 else 0
    comp_a = np.array(comp, dtype=np.int32).reshape(H, W)
    return land, comp_a, set(votes), np.frombuffer(line, dtype=np.uint8).reshape(H, W)


def land_mask(chart: Chart, water_polys: bool = False, ss: int = 2):
    """numpy uint8 [MAP_H][MAP_W], 1 = land. With water_polys, OSM water areas inside the land (docks, basins,
    rivers, lakes) are cut out as well. A part of the chart that no coastline touches (a terminal deep inside
    a harbour) is settled by the same vote on a chart three times as wide."""
    import numpy as np
    from PIL import Image, ImageDraw

    box = chart.box(0.15)
    W, H = MAP_W * ss, MAP_H * ss

    def to_px(lat, lon):
        x, y = chart.xy(lat, lon)
        return x * ss, y * ss

    def coast(b, name):
        q = f'[out:json][timeout:240];way["natural"="coastline"]{bbox(b)};out geom;'
        return [w["geometry"] for w in overpass(q, name) if w.get("geometry")]

    ways = [[to_px(p["lat"], p["lon"]) for p in g] for g in coast(box, f"coast_{chart.key}")]
    land, comp, voted, line = _vote(ways, W, H)
    ids, counts = np.unique(comp, return_counts=True)
    orphans = [int(c) for c, n in zip(ids, counts) if c and c not in voted and n > 200]
    if orphans:
        cx, cy = W / 2, H / 2
        wide = [[((x - cx) / 3 + cx, (y - cy) / 3 + cy) for x, y in ([to_px(p["lat"], p["lon"]) for p in g])]
                for g in coast(chart.box(1.05), f"coastwide_{chart.key}")]
        wland, wcomp, _, wline = _vote(wide, W, H)
        for c in orphans:
            ys, xs = np.nonzero(comp == c)
            k = len(ys) // 2
            wx, wy = int((xs[k] - cx) / 3 + cx), int((ys[k] - cy) / 3 + cy)
            land[c] = wland[wcomp[wy, wx]] if not wline[wy, wx] else 1
    fine = land[comp] | line
    if water_polys:
        q = (f'[out:json][timeout:240];(way["natural"="water"]{bbox(box)};relation["natural"="water"]{bbox(box)};'
             f'way["waterway"~"riverbank|dock"]{bbox(box)};relation["waterway"~"riverbank|dock"]{bbox(box)};'
             f'way["landuse"~"basin|reservoir"]{bbox(box)};);out geom;')
        wimg = Image.new("L", (W, H), 0)
        wd = ImageDraw.Draw(wimg)
        for el in overpass(q, f"water_{chart.key}"):
            for ring, outer in sorted(rings(el), key=lambda r: not r[1]):
                wd.polygon([to_px(*p) for p in ring], fill=1 if outer else 0)
        fine = fine & ~np.asarray(wimg, dtype=np.uint8) & 1
    return (fine.reshape(MAP_H, ss, MAP_W, ss).sum(axis=(1, 3)) * 2 >= ss * ss).astype(np.uint8)


def poly_mask(chart: Chart, elements: list, ss: int = 2):
    """Mask of the given closed ways and multipolygons."""
    import numpy as np
    from PIL import Image, ImageDraw

    img = Image.new("L", (MAP_W * ss, MAP_H * ss), 0)
    d = ImageDraw.Draw(img)
    for el in elements:
        for ring, outer in sorted(rings(el), key=lambda r: not r[1]):
            d.polygon([tuple(v * ss for v in chart.xy(*p)) for p in ring], fill=1 if outer else 0)
    return (np.asarray(img, dtype=np.uint8).reshape(MAP_H, ss, MAP_W, ss).sum(axis=(1, 3)) * 2 >= ss * ss).astype(np.uint8)


def rle(mask) -> list[int]:
    """Per row: the number of edges, then the x of each edge (toggles, starting off)."""
    flat = []
    for row in mask:
        edges, cur = [], 0
        for x, v in enumerate(row):
            if v != cur:
                edges.append(x)
                cur = v
        flat.append(len(edges))
        flat += edges
    return flat


def c_array(name: str, flat, ctype: str = "uint16_t", per: int = 24) -> str:
    flat = [str(int(v)) for v in flat]
    rows = ["  " + ",".join(flat[i:i + per]) + "," for i in range(0, len(flat), per)]
    return f"static const {ctype} {name}[{max(1, len(flat))}] = {{\n" + ("\n".join(rows) if rows else "  0,") + "\n};\n"


def dp(pts, tol):
    """Douglas-Peucker."""
    if len(pts) < 3:
        return list(pts)
    keep = [False] * len(pts)
    keep[0] = keep[-1] = True
    stack = [(0, len(pts) - 1)]
    while stack:
        a, b = stack.pop()
        (ax, ay), (bx, by) = pts[a], pts[b]
        dx, dy = bx - ax, by - ay
        ln = math.hypot(dx, dy)
        best, bi = 0.0, -1
        for i in range(a + 1, b):
            px_, py_ = pts[i]
            dist = abs(dy * (px_ - ax) - dx * (py_ - ay)) / ln if ln > 1e-9 else math.hypot(px_ - ax, py_ - ay)
            if dist > best:
                best, bi = dist, i
        if best > tol:
            keep[bi] = True
            stack += [(a, bi), (bi, b)]
    return [p for p, k in zip(pts, keep) if k]


def chunks(lines: list[str], limit: int = 3000) -> list[str]:
    """Lines joined into messages of about `limit` bytes (ESPHome caps a message at 32 KiB)."""
    out, cur, size = [], [], 0
    for ln in lines:
        if cur and size + len(ln) + 1 > limit:
            out.append("\n".join(cur))
            cur, size = [], 0
        cur.append(ln)
        size += len(ln) + 1
    if cur:
        out.append("\n".join(cur))
    return out
