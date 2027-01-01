"""Feeds the Webb Now firmware (webbnow.yaml): what the James Webb Space Telescope is looking at, shown as a survey
picture of that piece of sky with the instrument's field drawn on it.

Where everything comes from (all public, no key):

  The plan       STScI's weekly observing schedule, a text file with a start time, length, instrument and target name.
  The times      Webb works through its list without waiting, so it runs early or late, by up to two hours. STScI's visit
                 status page gives the real start and end of each finished visit some hours later; the visits after the
                 last finished one are shifted by the same amount (see estimate()).
  The position   The schedule has none, and target names are often made up by the observers ("uds_v2", "M33-OFF"), so names
                 are never looked up. Each visit's own number leads to its programme's public APT file, which holds the exact
                 coordinates the telescope was given. Planets, moons, asteroids and comets come from JPL Horizons as seen
                 from Webb, by the catalogue number in the same file. Tiles of a mosaic come from the planned footprints at
                 MAST. A target none of these can place is shown without a picture: no position is ever guessed.
  The angle      The APT file lists the roll angles Webb may have on each day; the middle of that range is used.
  The pictures   Sky surveys through CDS hips2fits. They are never Webb's own pictures.

Lines sent through the set_webbnow action, tab separated:

  clock  unix
  info   status  drift  known                 status OK, PLAN (no finished visit known yet), OLD (the schedule has run out)
                                              or NONE; drift: minutes Webb runs late (early: negative); known: end of the
                                              last visit STScI has reported
  sun    x  y  z                              direction of the Sun on galactic axes, for the part of the sky out of reach
  n      count                                how many stays follow (a stay: one or more visits to a target in a row)
  t      i  key  begin  on  end  state  x  y  name  instrument  kind  constellation
                                              begin: the turn towards it starts; on .. end: observing; state D done,
                                              P planned, C calibration without a target; x, y: tenths of a pixel on the
                                              480 x 240 sky map, -1 when there is no position
  d      i  programme  title  mode  filters  position  field  visit  route  margin
                                              details for the card; margin: how many degrees the field may be turned
  g      i  set  wide  close  shapes  shapes  the name of its set of pictures, their widths in arcminutes, and the fields
                                              on each: "kind name:x,y,x,y,...;..." in quarter pixels; kind m (the
                                              main instrument), p (working in parallel), o (other tiles of the same
                                              mosaic), with the instrument's name right behind it
  p      set  slot  id  offset  total  label  then a line break and a piece of a 480 x 480 RGB565 picture, packed as
                                              picrelay does; slots: 0 wide, 2 close (visible light), 1 wide, 3 close
                                              (infrared); label: what it is, a "|", and the survey's credit
The firmware's View text sensor answers "w<sets wanted> h<pictures held>" (see parse_view).

Run: uv run python -m sensecap.webbnow [--host H] [--print] [--once] [--dump FILE]
     uv run python -m sensecap.webbnow --coverage [WEEKS]     how many targets can be placed, and by which route
"""
from __future__ import annotations

import argparse
import asyncio
import calendar
import io
import json
import logging
import math
import re
import time
import zipfile
import zlib
from dataclasses import dataclass, field
from pathlib import Path
from xml.etree import ElementTree

import httpx
import numpy as np
from PIL import Image

from . import LOGS
from .common import Screen, clean, setup_logging
from .picrelay import UA, bayer565, pack6

log = logging.getLogger("sensecap.webbnow")

SITE = "https://www.stsci.edu"
PAGE = SITE + "/jwst/science-execution/observing-schedules"
APT = SITE + "/jwst/phase2-public/{}.aptx"
STATUS = SITE + "/jwst-program-info/visits/"
MAST = "https://mast.stsci.edu/api/v0/invoke"
HORIZONS = "https://ssd.jpl.nasa.gov/api/horizons.api"
HIPS = "https://alasky.cds.unistra.fr/hips-image-services/hips2fits"
CACHE = LOGS / "webbnow"
APERTURES = Path(__file__).parent / "data" / "webbnow_apertures.json"
W = 480
DAY = 86400


# ---- files from the web, kept on disk ------------------------------------------------------------------------------
class Files:
    """Polite downloads: one at a time per site, kept under logs/webbnow/, asked again only when old, and then with
    the file's ETag so an unchanged one isn't sent twice. An old copy is used when a site is down."""

    def __init__(self, http: httpx.AsyncClient, folder: Path = CACHE):
        self.http, self.dir = http, folder
        self.dir.mkdir(parents=True, exist_ok=True)
        self.locks: dict[str, asyncio.Lock] = {}
        self.down: dict[str, float] = {}      # a key that failed: when it may be tried again

    def _paths(self, key: str):
        return self.dir / f"{key}.bin", self.dir / f"{key}.json"

    async def get(self, key: str, url: str, max_age: float, make=None, data=None, pause: float = 0.3, **params) -> bytes:
        """The file, or what make(bytes) turned it into (big files are kept only in that form)."""
        body_p, meta_p = self._paths(key)
        try:
            meta = json.loads(meta_p.read_text()) if body_p.exists() else None
        except (OSError, ValueError):
            meta = None
        if meta and time.time() - meta["at"] < max_age:
            return body_p.read_bytes()
        if time.time() < self.down.get(key, 0):
            if meta:
                return body_p.read_bytes()
            raise httpx.TransportError(f"{key}: waiting before the next try")
        async with self.locks.setdefault(httpx.URL(url).host, asyncio.Lock()):
            head = {"If-None-Match": meta["etag"]} if meta and meta.get("etag") else {}
            try:
                if data is not None:
                    r = await self.http.post(url, data=data, headers=head)
                else:
                    r = await self.http.get(url, params=params or None, headers=head)
                if r.status_code == 304 and meta:
                    meta["at"] = time.time()
                    meta_p.write_text(json.dumps(meta))
                    return body_p.read_bytes()
                r.raise_for_status()
                body = await asyncio.to_thread(make, r.content) if make else r.content
            except (httpx.HTTPError, ValueError, KeyError, zipfile.BadZipFile, ElementTree.ParseError) as exc:
                self.down[key] = time.time() + (6 * 3600 if getattr(getattr(exc, "response", None), "status_code", 0) == 404
                                                else 600)
                log.info("%s: %s", key, str(exc).split("\n")[0][:160])
                if meta:
                    return body_p.read_bytes()
                raise
            await asyncio.sleep(pause)
        body_p.write_bytes(body)
        meta_p.write_text(json.dumps({"at": time.time(), "etag": r.headers.get("etag", "")}))
        return body

    def tidy(self, days: float = 21):
        for p in self.dir.iterdir():
            if p.is_file() and time.time() - p.stat().st_mtime > days * DAY:
                p.unlink(missing_ok=True)


# ---- the weekly schedule -------------------------------------------------------------------------------------------
@dataclass
class Visit:
    id: str                       # programme:observation:visit
    start: float                  # planned, unix time
    length: float                 # seconds
    type: str                     # e.g. PRIME TARGETED FIXED
    mode: str                     # e.g. NIRCam Imaging
    target: str = ""
    category: str = ""
    keywords: str = ""
    beside: list[str] = field(default_factory=list)   # modes of the instruments working in parallel
    # filled in by estimate()
    begin: float = 0              # when Webb starts turning towards it
    on: float = 0                 # when the observation starts
    end: float = 0
    state: str = "P"              # D finished (real times), P planned, S skipped

    @property
    def programme(self) -> int:
        return int(self.id.split(":")[0])

    @property
    def observation(self) -> int:
        return int(self.id.split(":")[1])

    @property
    def number(self) -> int:
        return int(self.id.split(":")[2])

    @property
    def targeted(self) -> bool:
        return bool(self.target) and ("TARGETED" in self.type and "UNTARGETED" not in self.type or "WFSC" in self.type)

    @property
    def moving(self) -> bool:
        return "MOVING" in self.type


def find_weeks(page: str) -> list[tuple[str, str]]:
    """(first day, address) of every schedule on the page, oldest first; of two for the same day, the later report."""
    best: dict[str, tuple[str, str]] = {}
    for path, day, report in re.findall(r'href="([^"]*/(\d{8})_report_(\d{8})[^"]*\.txt)"', page):
        if day not in best or report > best[day][0]:
            best[day] = (report, path if path.startswith("http") else SITE + path)
    return [(d, best[d][1]) for d in sorted(best)]


def _when(s: str) -> float | None:
    try:
        return calendar.timegm(time.strptime(s.strip(), "%Y-%m-%dT%H:%M:%SZ"))
    except ValueError:
        return None


def _length(s: str) -> float | None:
    m = re.fullmatch(r"(\d+)/(\d+):(\d+):(\d+)", s.strip())
    return int(m[1]) * DAY + int(m[2]) * 3600 + int(m[3]) * 60 + int(m[4]) if m else None


def parse_week(text: str) -> list[Visit]:
    """The visits of a schedule file in order. The columns are where the line of dashes says they are. Lines without a
    start time belong to the visit above: an instrument working in parallel."""
    lines = text.splitlines()
    rule = next((i for i, ln in enumerate(lines) if re.match(r"-{6,}\s+-{6,}", ln)), None)
    if rule is None or rule == 0:
        return []
    spans = [(m.start(), m.end()) for m in re.finditer(r"-+", lines[rule])]
    names = [lines[rule - 1][a:b].strip().upper() for a, b in spans]
    spans = [(a, spans[i + 1][0] if i + 1 < len(spans) else 10 ** 6) for i, (a, _) in enumerate(spans)]

    def column(word):
        return next((spans[i] for i, n in enumerate(names) if word in n), None)
    need = [column(k) for k in ("VISIT ID", "VISIT TYPE", "START", "DURATION", "INSTRUMENT", "TARGET", "CATEGORY", "KEYWORDS")]
    if any(c is None for c in need[:6]):
        return []
    out: list[Visit] = []
    for ln in lines[rule + 1:]:
        if not ln.strip():
            continue
        vid, kind, start, length, mode, target, cat, words = (ln[c[0]:c[1]].strip() if c else "" for c in need)
        t, n = _when(start), _length(length)
        if re.fullmatch(r"\d+:\d+:\d+", vid) and t is not None and n is not None:
            out.append(Visit(vid, t, n, kind, mode, target, cat, words))
        elif out and mode and mode not in out[-1].beside:
            out[-1].beside.append(mode)
    return sorted(out, key=lambda v: v.start)


def merge_weeks(weeks: list[list[Visit]]) -> list[Visit]:
    """One list from schedules in order of date: a later file replaces the earlier one from its first visit on."""
    out: list[Visit] = []
    for w in weeks:
        if w:
            out = [v for v in out if v.start < w[0].start and v.id not in {x.id for x in w}] + w
    return out


# ---- real times ----------------------------------------------------------------------------------------------------
def parse_status(text: str, programme: int) -> dict[str, tuple[str, float, float]]:
    """Visit status page (XML): visit -> (status, real start, real end). Times only for visits that took place: the page
    also gives planned ones, without the turns between targets, which are no use here."""
    out = {}
    for m in re.finditer(r'<visit observation="(\d+)" visit="(\d+)">([\s\S]*?)</visit>', text):
        def part(k, body=m[3]):
            x = re.search(rf"<{k}>\s*(.*?)\s*</{k}>", body)
            return x[1] if x else ""

        def stamp(s):
            try:
                return float(calendar.timegm(time.strptime(s, "%b %d, %Y %H:%M:%S")))
            except ValueError:
                return 0.0
        st, a, b = part("status"), stamp(part("startTime")), stamp(part("endTime"))
        ran = st.lower() in ("executed", "collecting", "archived") and a and b > a
        out[f"{programme}:{int(m[1])}:{int(m[2])}"] = (st, a if ran else 0.0, b if ran else 0.0)
    return out


def estimate(visits: list[Visit], status: dict[str, tuple[str, float, float]], timed=lambda v: False) -> float | None:
    """Sets begin, on, end and state of every visit; returns how late Webb runs at the end of the last finished visit
    (seconds, early is negative), or None when no finished visit is known.

    Ends of visits stay as far from the plan as the last one was: on 76 visits of one week that held to a few minutes
    from one to the next. Three things change it: a skipped visit (everything after moves up, known once STScI reports
    it), and a visit tied to a moment, such as a planet crossing its star, which waits for its time when Webb is early."""
    last = max((i for i, v in enumerate(visits) if status.get(v.id, ("", 0, 0))[2]), default=-1)
    late = None
    prev_end = None
    for i, v in enumerate(visits):
        st, a, b = status.get(v.id, ("", 0.0, 0.0))
        if b:
            v.state, v.begin, v.end = "D", a, b
            v.on = max(a, b - v.length)
            late, prev_end = b - (v.start + v.length), b
            continue
        if st.lower() in ("skipped", "failed", "withdrawn") or i < last:
            v.state = "S"             # before the last finished visit and not finished itself: it didn't happen
            v.begin = v.on = v.end = v.start
            continue
        shift = late or 0.0
        if shift < 0 and timed(v):
            shift = late = 0.0
        v.state = "P"
        v.end = v.start + v.length + shift
        if prev_end is not None and v.end < prev_end + 60:
            v.end = prev_end + v.length
        v.begin = prev_end if prev_end is not None and v.start + shift - prev_end < 3 * 3600 else v.start + shift
        v.on = max(v.begin, v.end - v.length)
        prev_end = v.end
    done = [v for v in visits if v.state == "D"]
    return done[-1].end - (done[-1].start + done[-1].length) if done else None


# ---- the programme's own file --------------------------------------------------------------------------------------
NS = "{http://www.stsci.edu/JWST/APT}"
MAX_XML = 120_000_000


def _sexa(value: str) -> tuple[float, float] | None:
    p = value.replace(":", " ").split()
    try:
        if len(p) == 6:
            sign = -1 if p[3].startswith("-") else 1
            ra = (float(p[0]) + float(p[1]) / 60 + float(p[2]) / 3600) * 15
            de = sign * (abs(float(p[3])) + float(p[4]) / 60 + float(p[5]) / 3600)
        elif len(p) == 2:
            ra, de = float(p[0]), float(p[1])
        else:
            return None
    except ValueError:
        return None
    return (ra, de) if 0 <= ra < 360.0001 and -90 <= de <= 90 else None


def _num(s: str | None) -> float:
    try:
        return float(s)
    except (TypeError, ValueError):
        return 0.0


def _target(el) -> dict:
    def text(k):
        return (el.findtext(NS + k) or "").strip()
    kind = next((v for k, v in el.attrib.items() if k.endswith("}type")), "")
    t = {"name": text("TargetName"), "archive": text("TargetArchiveName"), "kind": "other"}
    if kind in ("FixedTargetType", "MsaCatalogTargetType"):
        c = el.find(NS + "EquatorialCoordinates")
        pos = _sexa(c.get("Value", "")) if c is not None else None
        if pos:
            t.update(kind="fixed", ra=pos[0], de=pos[1])
            ep = _num(text("Epoch"))
            if 1900 < ep < 2100 and text("ProperMotionNotApplicable") != "true":
                def rate(v, unit):     # arcseconds of sky a year
                    v = _num(v) * (0.001 if "mas" in unit.lower() or "milli" in unit.lower() else 1)
                    return v * 15 * math.cos(math.radians(pos[1])) if "sec of time" in unit.lower() else v
                t.update(pm=[rate(text("RAProperMotion"), text("RAProperMotionUnits")),
                             rate(text("DecProperMotion"), text("DecProperMotionUnits"))], epoch=ep)
    elif kind == "SolarSystemTargetType":
        t["kind"] = "moving"
        levels = [el.find(NS + f"Level{n}") for n in (1, 2, 3)]
        t["levels"] = [{k.split("}")[-1]: v for k, v in x.attrib.items() if v} if x is not None else {} for x in levels]
        t["shadow"] = bool(el.get("ShadowNumber"))
    return t


def _planned_rolls(text: str, first: float, last: float) -> list[list[float]]:
    """[time, angle, margin] for each change between two dates, from the visit planner's record: the middle of the widest
    range of V3 angles open to the visit, and how far off the real one can be. An entry may hold several ranges."""
    i = text.find('Type="roll-total"')
    if i < 0:
        i = text.find('Type="sun-roll"')
    m = re.search(r'StSchedulingPCF="([^"]*)"', text[i:]) if i >= 0 else None
    if not m:
        return []
    out, p, k = [], m[1].split(), 0
    while k < len(p):
        t = _num(p[k]) / 1000
        r = p[k + 2] if k + 2 < len(p) and ":" in p[k + 2] else None
        if r and first <= t <= last:
            n = [_num(x) for x in r.split(":")]
            pairs = [(a, b if b >= a else b + 360) for a, b in zip(n[::2], n[1::2])]
            if pairs:
                a, b = max(pairs, key=lambda q: q[1] - q[0])
                mid = (a + b) / 2
                out.append([t, round(mid % 360, 2), round(max(max(abs(x - mid), abs(y - mid)) for x, y in pairs), 1)])
        k += 3 if r else 2
    return out


def parse_apt(body: bytes, now: float | None = None) -> bytes:
    """What the screen needs from a programme's APT file, as JSON. The files run to 25 MB unpacked, nearly all of it
    planning records, so they are read once and only this is kept."""
    now = now or time.time()
    z = zipfile.ZipFile(io.BytesIO(body))
    name = next(n for n in z.namelist() if re.fullmatch(r"\d+\.xml", n))
    if z.getinfo(name).file_size > MAX_XML:
        raise ValueError("programme file too big")
    out = {"title": "", "targets": {}, "obs": {}, "flown": {}}
    with z.open(name) as f:
        for _, el in ElementTree.iterparse(f):
            tag = el.tag.removeprefix(NS)
            if tag == "Title" and not out["title"]:
                out["title"] = re.sub(r"\s+", " ", el.text or "").strip()
            elif tag == "Target":
                out["targets"][(el.findtext(NS + "Number") or "").strip()] = _target(el)
                el.clear()
            elif tag == "VisitExecution":
                out["flown"][el.get("VisitId", "")] = _num(el.get("ExecutionV3PA"))
            elif tag == "Observation" and el.find(NS + "Template") is not None:
                out["obs"][(el.findtext(NS + "Number") or "").strip()] = _observation(el, now)
                el.clear()
    return json.dumps(out).encode()


def _observation(el, now: float) -> dict:
    tid = (el.findtext(NS + "TargetID") or "").strip()
    o = {"target": tid.split(" ")[0] if tid else "", "filters": [], "set": {}, "timed": False, "rolls": {},
         "kind": next((x.tag.split("}")[-1] for x in el.find(NS + "Template")), ""),
         "beside": (el.findtext(NS + "CoordinatedParallelSet") or "").strip()}
    for x in el.find(NS + "Template").iter():
        k, v = x.tag.split("}")[-1], (x.text or "").strip()
        if "Filter" in k and re.fullmatch(r"F\d{3,4}[A-Z]\w?", v) and v not in o["filters"]:
            o["filters"].append(v)
        elif k in ("Module", "Subarray", "Slit", "CoronMask", "Grating", "PrimaryChannel", "TargetPlacement") and v:
            o["set"].setdefault(k, v)
    sr = el.find(NS + "SpecialRequirements")
    if sr is not None:
        have = {x.tag.split("}")[-1] for x in sr.iter()}
        o["timed"] = bool(have & {"PeriodZeroPhase", "TimeSeriesObservation", "NoParallelTiming"})
        move = sr.find(NS + "Offset")
        if move is not None:
            o["offset"] = [_num(move.get("Xvalue")), _num(move.get("Yvalue"))]
        o["shadow"] = "MovingTargetShadow" in have
        fid = sr.findtext(NS + "FiducialPointOverride")
        if fid:
            o["set"]["Fiducial"] = fid.strip()
    mosaic = el.find(NS + "MosaicParameters")
    if mosaic is not None:
        o["tiles"] = sum("Included" in (x.text or "") for x in mosaic.iter(NS + "TileState")) or 1
    for x in el.iter(NS + "ToolValue"):
        m = re.fullmatch(r"Visit Planner:\d+:\d+:(\d+)", x.get("Name", ""))
        if m:
            o["rolls"][str(int(m[1]))] = _planned_rolls(x.text or "", now - 12 * DAY, now + 25 * DAY)
    return o


# ---- positions -----------------------------------------------------------------------------------------------------
@dataclass
class Place:
    route: str                    # APT, HORIZONS, or why there is none
    ra: float = 0
    de: float = 0
    track: list[tuple[float, float, float]] = field(default_factory=list)   # moving targets: time, ra, de
    size: float = 0               # a planet's, moon's or asteroid's width, arcseconds
    host: tuple[str, float, float, float] | None = None   # a moon's planet: name, ra, de, width
    speed: float = 0              # a star's own motion, arcseconds a year
    known: bool = True


BODIES = {"MERCURY": 199, "VENUS": 299, "MARS": 499, "JUPITER": 599, "SATURN": 699, "URANUS": 799, "NEPTUNE": 899,
          "PLUTO": 999, "PHOBOS": 401, "DEIMOS": 402, "IO": 501, "EUROPA": 502, "GANYMEDE": 503, "CALLISTO": 504,
          "AMALTHEA": 505, "HIMALIA": 506, "THEBE": 514, "ADRASTEA": 515, "METIS": 516, "MIMAS": 601, "ENCELADUS": 602,
          "TETHYS": 603, "DIONE": 604, "RHEA": 605, "TITAN": 606, "HYPERION": 607, "IAPETUS": 608, "PHOEBE": 609,
          "JANUS": 610, "EPIMETHEUS": 611, "ARIEL": 701, "UMBRIEL": 702, "TITANIA": 703, "OBERON": 704, "MIRANDA": 705,
          "TRITON": 801, "NEREID": 802, "PROTEUS": 808, "CHARON": 901, "NIX": 902, "HYDRA": 903}


def body_of(target: dict) -> tuple[str, str] | None:
    """(name, Horizons command) of a moving target, or None when the file points beside the body instead of at it."""
    lv = target.get("levels") or [{}, {}, {}]
    if target.get("shadow"):
        return None
    found = None
    for x in lv:
        t = x.get("type", "")
        if not x:
            continue
        if "StandardTarget" in t and x.get("Name", "").upper() in BODIES:
            found = (x["Name"].upper(), str(BODIES[x["Name"].upper()]))
        elif x.get("HorizonsId", "").isdigit():
            n = int(x["HorizonsId"])
            found = (x.get("HorizonsName", "") or target["name"], f"DES={n};" + ("CAP" if 1_000_000 <= n < 2_000_000 else ""))
        else:
            return None            # an offset, a ring, a surface feature: not worked out, so not shown
    return found


def parse_horizons(text: str) -> tuple[list[tuple[float, float, float]], float]:
    """Positions (time, ra, de) and the mean width in arcseconds from a Horizons table in CSV form."""
    if "$$SOE" not in text:
        return [], 0.0
    track, size = [], []
    for ln in text.split("$$SOE")[1].split("$$EOE")[0].strip().splitlines():
        p = [x.strip() for x in ln.split(",")]
        try:
            t = calendar.timegm(time.strptime(p[0], "%Y-%b-%d %H:%M"))
            track.append((float(t), float(p[3]), float(p[4])))
            if len(p) > 5 and p[5] and p[5] != "n.a.":
                size.append(float(p[5]))
        except (ValueError, IndexError):
            continue
    return track, sum(size) / len(size) if size else 0.0


async def horizons(files: Files, command: str, a: float, b: float) -> tuple[list[tuple[float, float, float]], float]:
    """Where a body is, seen from Webb (spacecraft -170), from a to b."""
    a, b = a // 600 * 600, b // 600 * 600 + 600
    fmt = "%Y-%m-%d %H:%M"
    key = f"hz_{re.sub(r'[^0-9A-Z]', '', command)}_{int(a)}_{int(b)}"
    txt = await files.get(key, HORIZONS, 30 * DAY, pause=1.0, format="text", COMMAND=f"'{command}'", OBJ_DATA="'NO'",
                          EPHEM_TYPE="'OBSERVER'", CENTER="'500@-170'", START_TIME=f"'{time.strftime(fmt, time.gmtime(a))}'",
                          STOP_TIME=f"'{time.strftime(fmt, time.gmtime(b))}'",
                          STEP_SIZE=f"'{max(5, math.ceil((b - a) / 60 / 24))}m'", QUANTITIES="'1,13'", ANG_FORMAT="'DEG'",
                          CSV_FORMAT="'YES'", make=_check_horizons)
    return parse_horizons(txt.decode("utf-8", "replace"))


def _check_horizons(body: bytes) -> bytes:
    if b"$$SOE" not in body:
        raise ValueError("Horizons: " + re.sub(r"\s+", " ", body.decode("utf-8", "replace"))[-120:])
    return body


async def apt(files: Files, programme: int) -> dict:
    return json.loads(await files.get(f"apt2_{programme}", APT.format(programme), DAY, make=parse_apt))


def same_name(a: str, b: str) -> bool:
    return re.sub(r"[\W_]", "", a).lower() == re.sub(r"[\W_]", "", b).lower()


async def place(files: Files, v: Visit) -> Place:
    """Where a visit points. The visit number finds the observation in the programme's file, and the target's name must
    match the schedule's: if the file has changed since, the position isn't used."""
    if not v.targeted:
        return Place("no target", known=False)
    try:
        f = await apt(files, v.programme)
    except (httpx.HTTPError, ValueError, KeyError, StopIteration, zipfile.BadZipFile, ElementTree.ParseError):
        return Place("no programme file", known=False)
    o = f["obs"].get(str(v.observation))
    t = f["targets"].get(o["target"]) if o else None
    if t is None or not same_name(t["name"], v.target):
        named = [x for x in f["targets"].values() if same_name(x["name"], v.target)]
        if len(named) != 1:
            return Place("target not in the programme file", known=False)
        t = named[0]
    if t["kind"] == "fixed":
        ra, de = t["ra"], t["de"]
        if t.get("pm"):
            years = 1970 + v.start / DAY / 365.25 - t["epoch"]
            ra += t["pm"][0] * years / 3600 / max(0.01, math.cos(math.radians(de)))
            de += t["pm"][1] * years / 3600
        return Place("APT", ra % 360, de, speed=math.hypot(*t.get("pm", (0, 0))))
    if t["kind"] == "moving":
        body = None if o and o.get("shadow") else body_of(t)
        if body is None:
            return Place("beside a moving target", known=False)
        a, b = v.on or v.start, v.end or v.start + v.length
        try:
            track, size = await horizons(files, body[1], a, b)
        except (httpx.HTTPError, ValueError):
            track, size = [], 0.0
        if not track:
            return Place("no Horizons answer", known=False)
        mid = track[len(track) // 2]
        p = Place("HORIZONS", mid[1], mid[2], track, size)
        if body[1].isdigit() and int(body[1]) % 100 != 99:      # a moon: its planet is in the picture too
            planet = int(body[1]) // 100 * 100 + 99
            try:
                tr, sz = await horizons(files, str(planet), a, b)
                name = next(k for k, n in BODIES.items() if n == planet)
                if tr:
                    p.host = (name, tr[len(tr) // 2][1], tr[len(tr) // 2][2], sz)
            except (httpx.HTTPError, ValueError, StopIteration):
                pass
        return p
    return Place("no coordinates in the programme file", known=False)


# ---- the instrument's field ----------------------------------------------------------------------------------------
INSTRUMENTS = {"NIRCam": "NIRCAM", "WFSC": "NIRCAM", "MIRI": "MIRI", "NIRSpec": "NIRSPEC", "NIRISS": "NIRISS", "FGS": "FGS"}


def aperture_of(mode: str, o: dict | None = None) -> str | None:
    """Which field of webbnow_apertures.json an observation uses, or None when the settings aren't ones we know."""
    s = (o or {}).get("set", {})
    sub, mod = s.get("Subarray", "FULL"), s.get("Module", "ALL")
    filters = (o or {}).get("filters", [])
    if "Dark" in mode:
        return None
    if mode.startswith("WFSC"):
        return "NRC_WFSC"
    if mode.startswith("NIRCam"):
        if "Coronagraph" in mode:
            return "NRC_" + s["CoronMask"].replace("MASK", "MASKA") if "CoronMask" in s else None
        if "Grism Time" in mode:
            m = re.fullmatch(r"SUBGRISM(\d+)", sub)
            return f"NRC_GTS_{m[1]}" if m else "NRC_GTS_FULL" if sub == "FULL" else None
        if sub in ("SUB64P", "SUB160P", "SUB400P", "FULLP"):
            return f"NRC_{'A' if mod == 'A' and sub != 'FULLP' else 'B'}_{sub}"
        if sub in ("SUB160", "SUB320", "SUB640"):
            return f"NRC_{'A' if mod == 'A' else 'B'}_{sub}"
        if sub != "FULL":
            return None
        return ("NRC_LW_" if "Wide Field Slitless" in mode or "WFSS" in mode else "NRC_") + mod
    if mode.startswith("MIRI"):
        if "Medium Resolution" in mode:
            return "MIR_MRS"
        if "Coronagraphic Imaging" in mode:
            for f, k in (("F1065C", "MIR_C1065"), ("F1140C", "MIR_C1140"), ("F1550C", "MIR_C1550"), ("F2300C", "MIR_CLYOT")):
                if f in filters:
                    return k
            return {"MASK1065": "MIR_C1065", "MASK1140": "MIR_C1140", "MASK1550": "MIR_C1550", "MASKLYOT": "MIR_CLYOT"}.get(sub)
        if "Low Resolution" in mode:
            slit = {"SLITLESSPRISM": "", "SLITLESSPRISM_IP": "_IP", "SLITLESSPRISM_IPS": "_IPS"}
            return f"MIR_SLITLESS{slit[sub]}" if sub in slit else "MIR_SLIT" if sub == "FULL" else None
        return {"FULL": "MIR_FULL"}.get(sub, "MIR_" + sub if sub in ("BRIGHTSKY", "SUB256", "SUB128", "SUB64") else None)
    if mode.startswith("NIRSpec"):
        if "MultiObject" in mode:
            return "NRS_MSA"
        if "IFU" in mode:
            return "NRS_IFU"
        slit = s.get("Slit") or ("S1600A1" if "Bright" in mode else "S200A1")
        return "NRS_" + slit if slit in ("S200A1", "S200A2", "S400A1", "S1600A1", "S200B1") else None
    if mode.startswith("NIRISS"):
        if "SOSS" in mode:
            return {"SUBSTRIP96": "NIS_SOSS96", "SUBSTRIP256": "NIS_SOSS"}.get(sub)
        if "AMI" in mode or "Aperture Masking" in mode:
            return "NIS_AMI"
        return "NIS_FULL" if sub == "FULL" else None
    return "FGS_1" if mode.startswith("FGS") else None


def turn(ap: dict, v3pa: float, o: dict | None = None, ref=None) -> list[list[tuple[float, float]]]:
    """A field's corners as arcseconds east and north of the target, for the telescope's roll angle."""
    r2, r3 = ref or ap["ref"]
    if o and o.get("offset"):        # the target is put this far from the field's usual point, on the instrument's axes
        x, y = o["offset"][0] * ap["axes"][0], o["offset"][1]
        u = math.radians(ap["axes"][1])
        r2, r3 = r2 + x * math.cos(u) + y * math.sin(u), r3 - x * math.sin(u) + y * math.cos(u)
    c, s = math.cos(math.radians(v3pa)), math.sin(math.radians(v3pa))
    return [[((a - r2) * c + (b - r3) * s, -(a - r2) * s + (b - r3) * c) for a, b in q] for q in ap["polys"]]


# ---- planned footprints at MAST --------------------------------------------------------------------------------------
# The first side of a planned footprint, as an angle east of north, when the telescope's roll is 0. It tells which way
# up a footprint was planned, which its shape alone doesn't (a rectangle looks the same upside down).
FIRST_SIDE = {"NIRCAM": 270.0, "MIRI": 274.8, "NIRISS": 270.3}


def parse_footprints(body: bytes) -> bytes:
    """visit:INSTRUMENT -> centre (ra, de) and first side of its planned footprints, as JSON."""
    data = json.loads(body)
    if data.get("status") not in (None, "COMPLETE") or "data" not in data:
        raise ValueError("MAST: no answer")
    found: dict[str, list] = {}
    for r in data["data"]:
        m = re.match(r"jw(\d{5})(\d{3})(\d{3})_", r.get("obs_id") or "")
        n = [float(x) for x in re.findall(r"-?\d+(?:\.\d+)?(?:[eE]-?\d+)?", r.get("s_region") or "")]
        kind = (r.get("instrument_name") or "").upper()
        if not m or len(n) != 8 or r.get("calib_level") != -1 or not (kind.endswith("/IMAGE") or kind.endswith("/MSA")):
            continue
        p = list(zip(n[::2], n[1::2]))
        ra = [(a - p[0][0] + 180) % 360 - 180 for a, _ in p]
        cd = math.cos(math.radians(p[0][1]))
        side = math.degrees(math.atan2(ra[1] * cd, p[1][1] - p[0][1])) % 360
        found.setdefault(f"{int(m[1])}:{int(m[2])}:{int(m[3])}:{kind.split('/')[0]}", []).append(
            (p[0][0] + sum(ra) / 4, sum(b for _, b in p) / 4, side))
    out = {}
    for k, v in found.items():
        r0 = v[0][0]
        out[k] = [(r0 + sum((a - r0 + 180) % 360 - 180 for a, _, _ in v) / len(v)) % 360, sum(b for _, b, _ in v) / len(v),
                  round(v[0][2], 2)]
    return json.dumps(out).encode()


async def footprints(files: Files, programme: int) -> dict:
    ask = {"service": "Mast.Caom.Filtered", "format": "json", "pagesize": 20000, "page": 1, "params": {
        "columns": "obs_id,instrument_name,calib_level,s_region", "filters": [
            {"paramName": "obs_collection", "values": ["JWST"]}, {"paramName": "calib_level", "values": ["-1"]},
            {"paramName": "proposal_id", "values": [str(programme)]}]}}
    return json.loads(await files.get(f"mast_{programme}", MAST, 5 * DAY, make=parse_footprints, pause=1.0,
                                      data={"request": json.dumps(ask)}))


def arcsec(ra: float, de: float, ra0: float, de0: float) -> tuple[float, float]:
    """Arcseconds east and north of (ra0, de0), on the flat picture."""
    a, d, d0 = math.radians(ra - ra0), math.radians(de), math.radians(de0)
    c = math.sin(d0) * math.sin(d) + math.cos(d0) * math.cos(d) * math.cos(a)
    return (math.cos(d) * math.sin(a) / c * 206264.8,
            (math.cos(d0) * math.sin(d) - math.sin(d0) * math.cos(d) * math.cos(a)) / c * 206264.8)


def away(ra0: float, de0: float, east: float, north: float) -> tuple[float, float]:
    """The place so many arcseconds east and north; the other way round from arcsec()."""
    x, y = east / 206264.8, north / 206264.8
    d0 = math.radians(de0)
    den = math.cos(d0) - y * math.sin(d0)
    return (ra0 + math.degrees(math.atan2(x, den))) % 360, math.degrees(
        math.atan2(math.sin(d0) + y * math.cos(d0), math.hypot(x, den)))


# ---- sky ---------------------------------------------------------------------------------------------------------------
GALACTIC = np.array([[-0.0548755604, -0.8734370902, -0.4838350155], [0.4941094279, -0.4448296300, 0.7469822445],
                     [-0.8676661490, -0.1980763734, 0.4559837762]])


def unit(ra: float, de: float) -> np.ndarray:
    a, d = math.radians(ra), math.radians(de)
    return np.array([math.cos(d) * math.cos(a), math.cos(d) * math.sin(a), math.sin(d)])


def sky_map(ra: float, de: float) -> tuple[int, int]:
    """Where a place is on the 480 x 240 map (Mollweide, Milky Way across the middle), in tenths of a pixel."""
    v = GALACTIC @ unit(ra, de)
    lon, lat = math.atan2(v[1], v[0]), math.asin(max(-1, min(1, v[2])))
    t = lat
    for _ in range(30):
        f = 2 * t + math.sin(2 * t) - math.pi * math.sin(lat)
        t -= f / max(1e-6, 2 + 2 * math.cos(2 * t))
    return round((1 - lon / math.pi * math.cos(t)) * 2400), round((1 - math.sin(t)) * 1200)


def sun_at(t: float) -> tuple[float, float]:
    """The Sun's place (within 0.1 degrees), from the Astronomical Almanac's short formula."""
    n = t / DAY - 10957.5
    g = math.radians(357.528 + 0.9856003 * n)
    lon = math.radians(280.460 + 0.9856474 * n + 1.915 * math.sin(g) + 0.020 * math.sin(2 * g))
    e = math.radians(23.439)
    return math.degrees(math.atan2(math.cos(e) * math.sin(lon), math.cos(lon))) % 360, math.degrees(
        math.asin(math.sin(e) * math.sin(lon)))


def sun_roll(ra: float, de: float, t: float) -> float:
    """The roll angle with the sunshield square to the Sun: the telescope's V3 axis points away from the Sun."""
    sr, sd = sun_at(t)
    a, d, s = math.radians(sr - ra), math.radians(de), math.radians(sd)
    return (math.degrees(math.atan2(math.cos(s) * math.sin(a), math.cos(d) * math.sin(s) - math.sin(d) * math.cos(s) *
                                    math.cos(a))) + 180) % 360


def roll_of(f: dict, v: Visit, ra: float, de: float) -> tuple[float, float]:
    """(V3 angle, how far off it can be) for a visit: as flown, else as planned for that day, else from the Sun."""
    flown = f["flown"].get(f"{v.programme:05d}{v.observation:03d}{v.number:03d}")
    if flown:
        return flown, 0
    same = [a for k, a in f["flown"].items() if k.startswith(f"{v.programme:05d}{v.observation:03d}") and a]
    if same:
        return same[-1], 1
    plan = f["obs"].get(str(v.observation), {}).get("rolls", {}).get(str(v.number)) or []
    day = [p for p in plan if p[0] <= v.start + DAY] or plan[:1]
    if day and day[-1][2] <= 25:
        return day[-1][1], day[-1][2]
    return sun_roll(ra, de, v.start), 6


_CON = None


def constellation(ra: float, de: float) -> str:
    global _CON
    if _CON is None:
        from skyfield.api import load_constellation_map, load_constellation_names
        _CON = load_constellation_map(), dict(load_constellation_names())
    from skyfield.api import position_of_radec
    return _CON[1][_CON[0](position_of_radec(ra / 15, de))]


# ---- words -------------------------------------------------------------------------------------------------------------
KINDS = [("supernova", "supernova"), ("exoplanet", "star with planets"), ("protoplanetary", "planet-forming disk"),
         ("debris disk", "dust disk"), ("brown dwarf", "brown dwarf"), ("white dwarf", "white dwarf"), ("novae", "nova"),
         ("einstein ring", "gravitational lens"), ("quasar", "quasar"), ("active gal", "active galaxy"),
         ("rich cluster", "galaxy cluster"), ("abell", "galaxy cluster"), ("spiral gal", "spiral galaxy"),
         ("irregular gal", "irregular galaxy"), ("elliptical gal", "elliptical galaxy"), ("dwarf gal", "dwarf galaxy"),
         ("high-redshift", "distant galaxies"), ("star cluster", "star cluster"), ("background", "background sky"),
         ("focus test", "mirror alignment star"), ("blank field", "deep field"), ("comet", "comet"),
         ("asteroid", "asteroid"), ("satellite", "moon"), ("planet", "planet"), ("m dwarf", "red dwarf star")]
GROUPS = {"Star": "star", "Galaxy": "galaxy", "Clusters of Galaxies": "galaxy cluster", "Stellar Cluster": "star cluster",
          "Calibration": "calibration target", "Solar System": "solar system", "ISM": "gas and dust"}
NAMES = {"M 31": "Andromeda Galaxy", "M 33": "Triangulum Galaxy", "M 51": "Whirlpool Galaxy", "M 82": "Cigar Galaxy",
         "M 101": "Pinwheel Galaxy", "M 104": "Sombrero Galaxy", "M 1": "Crab Nebula", "M 42": "Orion Nebula",
         "M 16": "Eagle Nebula", "M 57": "Ring Nebula", "NGC 5236": "Southern Pinwheel Galaxy", "NAME LMC": "Large Magellanic Cloud",
         "LMC": "Large Magellanic Cloud", "SMC": "Small Magellanic Cloud", "NGC 5128": "Centaurus A"}


def kind_of(v: Visit) -> str:
    low = v.keywords.lower()
    if v.category == "Solar System" and "comet" in low:
        return "comet"
    if v.target.upper().startswith("GRB"):
        return "gamma-ray burst"
    return next((k for w, k in KINDS if w in low), GROUPS.get(v.category, ""))


def name_of(target: str, archive: str = "") -> str:
    """A target's name for the screen: the catalogue name from the programme's file when it has one."""
    made_up = not archive or "background" in archive.lower() or "reference" in archive.lower()
    s = re.sub(r"[_\s]+", " ", target if made_up else archive).strip()
    s = NAMES.get(s, s)
    s = re.sub(r"^(NGC|IC|LHS|TOI|HD|HIP|GJ)-?(?=\d)", r"\1 ", s)
    s = re.sub(r"^(V\*|\*+|NAME) (?=\w)", "", s)            # SIMBAD's way of writing "* gam Lep"
    return clean(s.title() if s in BODIES else s, 34)


WORDS = [("Coronagraph", "coronagraph"), ("Interferom", "interferometry"), ("AMI", "interferometry"),
         ("Masking", "interferometry"), ("Time Series", "time series"), ("SOSS", "time series"), ("Fine Phasing", "mirror check"),
         ("WFSC", "mirror check"), ("MultiObject", "many spectra"), ("Slitless", "many spectra"), ("WFSS", "many spectra"),
         ("Spectroscopy", "spectrum"), ("IFU", "spectrum"), ("Imaging", "image"), ("External", "calibration")]


def instrument_of(mode: str) -> str:
    ins = next((x for x in ("NIRCam", "MIRI", "NIRSpec", "NIRISS", "FGS") if x in mode), "")
    return f"{ins} {next((w for k, w in WORDS if k in mode), '')}".strip() or clean(mode, 30)


def calibration_name(v: Visit) -> str:
    if "STATION" in v.type or "Station" in v.mode:
        return "Orbit correction"
    if "MOMENTUM" in v.type:
        return "Momentum unload"
    return clean(v.mode, 26) or "Calibration"


# ---- stays: one or more visits to the same target in a row -----------------------------------------------------------------
@dataclass
class Stay:
    visits: list[Visit]
    key: str
    ready: bool = False            # its programme's file has been read (or can't be)
    place: Place = field(default_factory=lambda: Place("not looked up yet", known=False))
    name: str = ""
    kind: str = ""
    con: str = ""
    title: str = ""
    filters: str = ""
    # of the visit going on (or the first to come):
    centre: tuple[float, float] = (0, 0)
    main: list = field(default_factory=list)       # the instrument's field, arcseconds east and north of the centre
    beside: list = field(default_factory=list)     # fields of the instruments working in parallel
    beside_name: str = ""
    tiles: list = field(default_factory=list)      # the stay's other tiles
    roll: tuple[float, float] = (0, 0)
    why: str = ""                  # why no field is drawn
    wide: float = 45               # widths of the two pictures, arcminutes
    close: float = 4

    begin = property(lambda s: s.visits[0].begin)
    on = property(lambda s: s.visits[0].on)
    end = property(lambda s: s.visits[-1].end)
    calibration = property(lambda s: not s.visits[0].targeted)
    state = property(lambda s: "C" if s.calibration else "D" if all(v.state == "D" for v in s.visits) else "P")

    def visit(self, now: float) -> Visit:
        return next((v for v in self.visits if v.end > now), self.visits[-1])

    @property
    def pictures(self) -> str:
        """Names the set of pictures this stay needs: another centre or another width is another set."""
        p = self.place
        return short(f"{self.centre[0]:.4f} {self.centre[1]:.4f} {self.wide:.1f} {self.close:.2f} {p.size:.1f} {GRADE}")


def short(s: str) -> str:
    return f"{zlib.crc32(s.encode()) & 0xFFFFFF:06x}"


def stays_of(visits: list[Visit]) -> list[Stay]:
    out: list[Stay] = []
    for v in visits:
        if v.state == "S":
            continue
        last = out[-1].visits[-1] if out else None
        same = last and (v.targeted and last.targeted and (v.programme, v.target) == (last.programme, last.target)
                         or not v.targeted and not last.targeted)
        if same and v.begin - last.end < 3 * 3600:
            out[-1].visits.append(v)
        else:
            out.append(Stay([v], short(v.id)))
    return out


_AP = None


def apertures() -> dict:
    global _AP
    if _AP is None:
        _AP = json.loads(APERTURES.read_text(encoding="utf-8"))
    return _AP


PARALLEL = {"NIRCam": "NRC_ALL", "MIRI": "MIR_FULL", "NIRISS": "NIS_FULL", "NIRSpec": "NRS_MSA", "FGS": "FGS_1"}


async def field_of(files: Files, f: dict, v: Visit, p: Place) -> tuple[list, list, tuple[float, float], str]:
    """(main field, parallel fields, roll, why there is no field) in arcseconds from the target."""
    o = f["obs"].get(str(v.observation)) or {}
    ap = apertures()
    roll = roll_of(f, v, p.ra, p.de)
    key = aperture_of(v.mode, o)
    if not key:
        return [], [], roll, "field not known for this mode"
    a = ap["apertures"][key]
    ref = a["ref"]
    over = o.get("set", {}).get("Fiducial")
    if over:
        if over not in ap["refs"]:
            return [], [], roll, "field not known for this mode"
        ref = ap["refs"][over]
    shift = (0.0, 0.0)
    msa = key == "NRS_MSA"
    if not msa and o.get("tiles", 1) > 1 and ("IFU" in v.mode or "Medium Resolution" in v.mode or "Slit" in v.mode):
        return [], [], roll, f"{field_words(a['polys'])}, {o['tiles']} tiles"     # all in one visit, close together
    if msa or o.get("tiles", 1) > 1:
        # A tile of a mosaic, or a pointing chosen for a whole list of stars: only the planned footprint says where.
        ins = INSTRUMENTS[v.mode.split()[0]]
        try:
            plan = (await footprints(files, v.programme)).get(f"{v.id}:{ins}")
        except (httpx.HTTPError, ValueError, KeyError):
            plan = None
        if not plan or not msa and ins not in FIRST_SIDE:
            return [], [], roll, "exact pointing not published"
        x, y = arcsec(plan[0], plan[1], p.ra, p.de)
        if not msa:
            # planned for another roll: turned with the telescope to the one it will have
            u = math.radians(roll[0] - (plan[2] - FIRST_SIDE[ins]))
            x, y = x * math.cos(u) + y * math.sin(u), -x * math.sin(u) + y * math.cos(u)
        shift = (x, y)
        flat = [q for poly in a["polys"] for q in poly]
        ref = [(max(q[i] for q in flat) + min(q[i] for q in flat)) / 2 for i in (0, 1)]
        o = {}

    def moved(polys):
        return [[(x + shift[0], y + shift[1]) for x, y in q] for q in polys]
    main = moved(turn(a, roll[0], o, ref))
    if o.get("offset"):
        side = []                  # the offset moves the parallel fields too, but on the main instrument's axes
    else:
        names = {m.split()[0] for m in v.beside if "Dark" not in m} - {v.mode.split()[0]}
        side = [q for n in sorted(names & set(PARALLEL))
                for q in moved(turn(ap["apertures"][PARALLEL[n]], roll[0], None, ref))]
    return main, side, roll, ""


async def describe(files: Files, s: Stay, now: float):
    """Fills in what the programme's file tells about a stay, for the visit going on."""
    v = s.visit(now)
    if s.calibration:
        s.name, s.kind, s.ready = calibration_name(v), "calibration", True
        return
    s.place = await place(files, v)
    s.name, s.kind, s.title = name_of(v.target), kind_of(v), ""
    try:
        f = await apt(files, v.programme)
    except (httpx.HTTPError, ValueError, KeyError, StopIteration, zipfile.BadZipFile, ElementTree.ParseError):
        s.ready = True
        return
    o = f["obs"].get(str(v.observation)) or {}
    t = f["targets"].get(o.get("target"), {})
    s.title = clean(f["title"], 170)
    s.name = name_of(v.target, t.get("archive", ""))
    fs = sorted(o.get("filters", []), key=lambda f: int(re.search(r"\d+", f)[0]))
    s.filters = " ".join(fs[:4]) + (f" +{len(fs) - 4}" if len(fs) > 4 else "")
    s.ready = True
    p = s.place
    if not p.known:
        return
    s.main, s.beside, s.roll, s.why = await field_of(files, f, v, p)
    s.beside_name = "/".join(sorted({m.split()[0] for m in v.beside if "Dark" not in m} & set(PARALLEL)))
    s.tiles = []
    if o.get("tiles", 1) > 1 and s.main:
        for w in s.visits:
            if w is not v and len(s.tiles) < 24:
                s.tiles += [hull(m) for m in [(await field_of(files, f, w, p))[0]] if m]
    # Pictures are centred on the field of this visit when it lies well away from the target (a tile of a mosaic).
    flat = [q for poly in s.main for q in poly] or [(0.0, 0.0)]
    cx, cy = ((max(q[i] for q in flat) + min(q[i] for q in flat)) / 2 for i in (0, 1))
    size = max(max(q[i] for q in flat) - min(q[i] for q in flat) for i in (0, 1)) / 60
    if math.hypot(cx, cy) > 45:
        s.centre = away(p.ra, p.de, cx, cy)
    else:
        s.centre, cx, cy = (p.ra, p.de), 0, 0
    s.main, s.beside, s.tiles = ([[(x - cx, y - cy) for x, y in q] for q in z] for z in (s.main, s.beside, s.tiles))
    reach = max(size, 2 * max((max(abs(x), abs(y)) for q in s.main for x, y in q), default=0) / 60)
    s.close = round(min(14, max(2.5, 1.7 * reach, 2.2 * p.size / 60)), 2)
    if not s.main:
        s.close = 4.0
    s.con = constellation(p.ra, p.de)


def hull(polys):
    """One outline round a field made of several detectors."""
    pts = sorted({(round(x, 1), round(y, 1)) for q in polys for x, y in q})

    def half(ps):
        h = []
        for p in ps:
            while len(h) > 1 and (h[-1][0] - h[-2][0]) * (p[1] - h[-2][1]) - (h[-1][1] - h[-2][1]) * (p[0] - h[-2][0]) <= 0:
                h.pop()
            h.append(p)
        return h
    return half(pts)[:-1] + half(pts[::-1])[:-1] if len(pts) > 2 else pts


def shapes(s: Stay, width: float) -> str:
    """The fields as lines on a picture that many arcminutes wide: east is left, north is up."""
    k = W * 4 / (width * 60)
    out = []
    names = {"p": s.beside_name, "m": s.visits[0].mode.removeprefix("WFSC ").split()[0]}
    for kind, polys in (("o", s.tiles), ("p", s.beside), ("m", s.main)):
        for q in polys:
            xy = [(round(W * 2 - x * k), round(W * 2 - y * k)) for x, y in q]
            if any(-400 < x < W * 4 + 400 and -400 < y < W * 4 + 400 for x, y in xy):
                out.append(kind + names.get(kind, "") + ":" + ",".join(f"{x},{y}" for x, y in xy))
    return ";".join(out[:40])


# ---- pictures ------------------------------------------------------------------------------------------------------------
GRADE = 3                          # raise when grade() changes: pictures already on the screen are then replaced
DSS = ("CDS/P/DSS2/color", "DSS2")
NORTH = ("CDS/P/PanSTARRS/DR1/color-i-r-g", "Pan-STARRS")
LEGACY = ("CDS/P/DESI-Legacy-Surveys/DR10/color", "Legacy Surveys")
UNWISE = ("CDS/P/unWISE/color-W2-W1W2-W1", "WISE")
# Written under each picture. The Legacy Surveys ask for these words unchanged on their own pictures and on unWISE.
CREDIT = {"DSS2": "Digitized Sky Survey / STScI / NASA / CDS", "Pan-STARRS": "Pan-STARRS1 / PS1 Science Consortium",
          "WISE": "unWISE / NASA/JPL-Caltech / D. Lang (Perimeter Institute)",
          "Legacy Surveys": "Legacy Surveys / D. Lang (Perimeter Institute)"}
TAKEN = {"DSS2": 1990, "Pan-STARRS": 2012, "WISE": 2015, "Legacy Surveys": 2017}     # about when
TINTS = {"MERCURY": 0xB8ADA0, "VENUS": 0xF2E6C8, "MARS": 0xE08A54, "JUPITER": 0xE0C09A, "SATURN": 0xE8D29C,
         "URANUS": 0xA8DDE4, "NEPTUNE": 0x6C93E8, "PLUTO": 0xD8BFA2, "IO": 0xF0DC78, "TITAN": 0xE8B65C}


STARRY = ("star", "dwarf", "disk", "nova", "calibration target")


def surveys(slot: int, de: float, star: bool = False) -> list[tuple[str, str]]:
    """What to try for a picture, best first. Slots: 0 wide, 2 close (visible light); 1 wide, 3 close (infrared). The
    Legacy pictures go deepest, but a bright star in the middle of one is a broken blob."""
    if slot % 2:
        return [UNWISE]
    if slot == 0:
        return [DSS]
    if star:
        return [NORTH, DSS] if de > -29 else [DSS]
    return [LEGACY, NORTH, DSS] if de > -29 else [LEGACY, DSS]


def _soft(a: np.ndarray, r: int) -> np.ndarray:
    """A wide blur: shrink, smooth, enlarge."""
    n = a.shape[0]
    out = []
    for c in range(3):
        d = np.asarray(Image.fromarray(a[..., c]).resize((n // r, n // r), Image.BOX))
        for _ in range(3):
            p = np.pad(d, 1, mode="edge")
            d = (p[1:-1, :-2] + 2 * p[1:-1, 1:-1] + p[1:-1, 2:]) / 4
            p = np.pad(d, 1, mode="edge")
            d = (p[:-2, 1:-1] + 2 * p[1:-1, 1:-1] + p[2:, 1:-1]) / 4
        out.append(np.asarray(Image.fromarray(d.astype(np.float32)).resize((n, n), Image.BICUBIC)))
    return np.stack(out, -1)


LUMA = np.array([.3, .55, .15], np.float32)
# How much each survey's own picture still needs: (lift of faint light, colour, glow of bright cores). The Legacy pictures
# come already stretched; the others don't.
LOOKS = {"DSS2": (6, 1.5, 1.0), "Pan-STARRS": (5, 1.25, .8), "WISE": (5, 1.3, .7), "Legacy Surveys": (2.2, .85, .3)}


def grade(im: Image.Image, survey: str = "DSS2") -> np.ndarray:
    """A survey picture made to read from across a room: sky dark and quiet, faint light lifted, bright cores glowing.
    Nothing is added that isn't in the picture. 960 x 960 in, 480 x 480 x 3 (0 to 1) out."""
    lift, colour, shine = LOOKS[survey]
    a = (np.asarray(im.convert("RGB"), np.float32) / 255) ** 2.2
    n = a.shape[0] // W
    a = a[:n * W, :n * W].reshape(W, n, W, n, 3).mean((1, 3))
    lum = a @ LUMA
    low, mid = np.percentile(lum, (5, 50))
    full = min(1.0, float(mid - low) / 0.05)           # 1: a galaxy fills the picture, so there is no empty sky to remove
    sky = np.percentile(a.reshape(-1, 3), 45 - 40 * full, axis=0)
    a = a - sky
    # Noise: how far the sky's darker half strays below its middle. Light no stronger than that is smoothed and faded.
    lum = a @ LUMA
    below = lum[lum < 0]
    noise = float(np.sqrt((below ** 2).mean())) if below.size > 500 else 0.0
    if noise and full < .8:
        calm = _soft(a, 3)
        sure = np.clip((np.maximum(calm @ LUMA, lum * .5) - 1.0 * noise) / (3.5 * noise), 0, 1)[..., None]
        a = (a * sure + calm * (1 - sure)) * (.25 + .75 * sure) - .6 * noise * (1 - sure)
    a = np.clip(a, 0, None)
    lum = a @ LUMA
    a *= 1 / max(float(np.percentile(lum, 99.5 + .4 * full)), 0.03 + 0.25 * full, 10 * noise)
    lum = (a @ LUMA)[..., None]
    lift *= 1 - .3 * full
    tone = np.arcsinh(lum * lift) / np.arcsinh(lift)
    hue = np.clip(1 + (a / np.maximum(lum, 1e-4) - 1) * colour, 0, 3)
    core = np.clip(lum - .55, 0, 1.2) * np.clip(hue, .2, 2)
    o = np.clip(tone * hue, 0, 1.6) + (_soft(core, 2) * .9 + _soft(core, 5) * 1.3 + _soft(core, 15) * 1.6) * shine * (1 - .6 * full)
    o = 1 - np.exp(-1.35 * o)
    return np.clip(o, 0, 1) ** (1 / 1.15)


def unfit(im: Image.Image, survey: str) -> str:
    """Why another survey should be tried: "gap", "bars", "haze", or nothing when the picture is good. One that doesn't cover the place comes back white there, or as one flat
    colour; the Legacy pictures also have bright bars through very bright stars, and no sky level on very large galaxies."""
    a = np.asarray(im.convert("RGB"))[::4, ::4].astype(np.int16)
    if (a.min(-1) > 250).mean() > 0.05 or a.std() < 0.5:
        return "gap"
    if survey != "Legacy Surveys":
        return ""
    top = a.max(-1)
    bar = (top[3:-3] > 200) & (top[:-6] < top[3:-3] - 70) & (top[6:] < top[3:-3] - 70)
    return "haze" if np.median(top) > 110 else "bars" if bar.mean(1).max() > 0.3 else ""


def draw_body(a: np.ndarray, x: float, y: float, r: float, tint: int):
    """A planet or moon as a plain shaded disc of its true size. Surveys have none: they move."""
    r = max(r, 1.3)
    yy, xx = np.mgrid[0:W, 0:W]
    d = np.hypot(xx + .5 - x, yy + .5 - y)
    inside = np.clip(r - d + .5, 0, 1)[..., None]
    shade = (0.35 + 0.65 * np.sqrt(np.clip(1 - (d / (r + .5)) ** 2, 0, 1)))[..., None]
    c = np.array([tint >> 16, tint >> 8 & 255, tint & 255]) / 255
    glow = (0.35 * np.exp(-np.clip(d - r, 0, None) / max(4, r * .25)))[..., None]
    a[:] = np.clip(a * (1 - inside) + c * shade * inside + c * glow * (1 - inside), 0, 1)


async def sky_picture(files: Files, s: Stay, slot: int) -> tuple[bytes, str] | None:
    """(480 x 480 RGB565, label) for one slot, or None when no survey has it."""
    width = s.wide if slot < 2 else s.close
    ra, de = s.centre
    haze = False
    star = any(w in s.kind for w in STARRY) and "super" not in s.kind and "galaxy" not in s.kind
    for hips, name in surveys(slot, de, star):
        key = "pic_" + short(f"{hips} {ra:.4f} {de:.4f} {width:.2f}")
        try:
            raw = await files.get(key, HIPS, 60 * DAY, hips=hips, ra=f"{ra:.5f}", dec=f"{de:.5f}", fov=f"{width / 60:.5f}",
                                  width=960, height=960, projection="TAN", format="jpg")
            im = Image.open(io.BytesIO(raw))
            im.load()
        except (httpx.HTTPError, OSError, ValueError):
            continue
        bad = await asyncio.to_thread(unfit, im, name)
        haze = haze or bad == "haze"
        if bad or haze and name == "Pan-STARRS":     # a huge galaxy: the old plates show it best
            continue
        a = await asyncio.to_thread(grade, im, name)
        p = s.place
        if p.route == "HORIZONS":
            k = W / (width * 60)
            if p.host:
                x, y = arcsec(p.host[1], p.host[2], ra, de)
                draw_body(a, W / 2 - x * k, W / 2 - y * k, p.host[3] / 2 * k, TINTS.get(p.host[0], 0xD8D0C4))
            draw_body(a, W / 2, W / 2, p.size / 2 * k, TINTS.get(s.name.upper(), 0xE6E0D6))
        # Surveys have no planets (they move), and a nearby star has moved since an old plate was taken.
        note = ". Target drawn in" if p.route == "HORIZONS" else \
            ". Star has moved" if slot > 1 and p.speed * (s.visits[0].start / DAY / 365.25 + 1970 - TAKEN[name]) > 8 \
            else ""
        data = bayer565(a).astype("<u2").tobytes()
        return data, f"Survey photo: {'infrared' if slot % 2 else 'visible'}{note}|{CREDIT[name]}"
    return None


# ---- the feed --------------------------------------------------------------------------------------------------------------
def hm(x: float) -> str:
    return time.strftime("%Y-%m-%d %H:%M", time.gmtime(x))


class Feed:
    def __init__(self, files: Files, now=time.time):
        self.files, self.now = files, now
        self.visits: list[Visit] = []
        self.stays: list[Stay] = []
        self.late: float | None = None
        self.status: dict[str, tuple[str, float, float]] = {}
        self.timed: dict[str, bool] = {}
        self.ok = False
        self.weeks_ok = 0.0            # when the schedule page last answered
        self.made: dict[tuple[str, int], tuple[str, bytes, str]] = {}   # pictures: (set, slot) -> id, data, label

    async def schedule(self):
        """Reads the schedules around today and what has happened since."""
        now = self.now()
        try:
            page = (await self.files.get("page", PAGE, 3 * 3600)).decode("utf-8", "replace")
            day = time.strftime("%Y%m%d", time.gmtime(now))
            weeks = find_weeks(page)
            past = [w for w in weeks if w[0] <= day][-2:]
            texts = [(await self.files.get(f"week_{d}_{short(u)}", u, 12 * 3600)).decode("utf-8", "replace")
                     for d, u in past + [w for w in weeks if w[0] > day][:1]]
            visits = merge_weeks([parse_week(t) for t in texts])
            if visits:
                self.visits, self.ok = visits, True
        except (httpx.HTTPError, ValueError) as exc:
            log.info("schedule: %s", str(exc).split("\n")[0][:160])
        await self.reports()

    async def reports(self):
        """Asks the status page about the programmes whose visits should have run since the last one known to have."""
        now = self.now()
        ask = {v.programme for v in self.visits if now - 2 * DAY < v.start < now + 2 * 3600 and not
               self.status.get(v.id, ("", 0, 0))[2] and self.status.get(v.id, ("",))[0] != "Skipped"}
        for p in sorted(ask):
            try:
                body = await self.files.get(f"status_{p}", STATUS, 1200, program=p, download="")
                self.status.update(parse_status(body.decode("utf-8", "replace"), p))
            except (httpx.HTTPError, ValueError):
                continue
        self.reckon()

    def reckon(self):
        """Works out the times again and groups the visits, keeping what is already known of each stay."""
        now = self.now()
        seen = {k: s for k, s in self.status.items() if s[2] <= now}
        self.late = estimate(self.visits, seen, lambda v: self.timed.get(v.id, False))
        old = {s.key: s for s in self.stays}
        self.stays = []
        for s in stays_of(self.visits):
            if s.end < now - 2.5 * DAY:
                continue
            o = old.get(s.key)
            if o:
                o.visits = s.visits
                s = o
            self.stays.append(s)
        self.stays = self.stays[:MAX_STAYS]

    def current(self) -> int:
        now = self.now()
        return next((i for i, s in enumerate(self.stays) if s.end > now), len(self.stays) - 1)

    async def describe_one(self) -> bool:
        """Looks up the stay nearest to now that still needs it. False when there is nothing left to do."""
        now, cur = self.now(), self.current()
        for s in sorted(self.stays, key=lambda s: abs(self.stays.index(s) - cur - 0.3)):
            stamp = (s.visit(now).id, int(now // 21600) if not s.place.known and not s.calibration else 0)
            if getattr(s, "stamp", None) == stamp:
                continue
            await describe(self.files, s, now)
            s.stamp = stamp
            for v in s.visits:
                if v.targeted and v.id not in self.timed:
                    try:
                        o = (await apt(self.files, v.programme))["obs"].get(str(v.observation)) or {}
                        self.timed[v.id] = bool(o.get("timed"))
                    except (httpx.HTTPError, ValueError, KeyError, StopIteration, zipfile.BadZipFile):
                        pass
            return True
        return False

    def lines(self, wanted: set[str]) -> dict[str, str]:
        """Every line for the screen, by name, so that only changed ones are sent."""
        now = self.now()
        out = {}
        if not self.ok:
            status = "NONE"
        elif not self.stays or self.stays[-1].end < now:
            status = "OLD"
        else:
            status = "OK" if self.late is not None else "PLAN"
        known = [v.end for v in self.visits if v.state == "D"]
        out["info"] = f"info\t{status}\t{round((self.late or 0) / 60)}\t{int(max(known, default=0))}"
        v = GALACTIC @ unit(*sun_at(now // 21600 * 21600))
        out["sun"] = "sun\t" + "\t".join(f"{x:.4f}" for x in v)
        out["n"] = f"n\t{len(self.stays)}"
        for i, s in enumerate(self.stays):
            p = s.place
            x, y = sky_map(p.ra, p.de) if p.known else (-1, -1)
            v = s.visit(now)
            out[f"t{i}"] = "\t".join(str(c) for c in (
                "t", i, s.key, int(s.begin), int(s.on), int(s.end), s.state, x, y, s.name or name_of(v.target) or "-",
                instrument_of(v.mode), s.kind, s.con))
            if s.calibration:
                continue
            place_ = f"{int(p.ra / 15):02d}h {int(p.ra / 15 % 1 * 60):02d}m  {p.de:+.1f}\u00b0" if p.known else p.route
            fld = s.why or field_words(s.main)
            n = s.visits.index(v) + 1
            out[f"d{i}"] = "\t".join(str(c) for c in (
                "d", i, v.programme, s.title or "-", clean(v.mode, 50), s.filters or "-", place_, fld or "-",
                f"{n} of {len(s.visits)}" if len(s.visits) > 1 else "-", p.route if p.known else "-", round(s.roll[1])))
            if p.known:
                show = s.pictures in wanted or abs(i - self.current()) < 3
                out[f"g{i}"] = (f"g\t{i}\t{s.pictures}\t{s.wide:.1f}\t{s.close:.2f}\t"
                                + (f"{shapes(s, s.wide)}\t{shapes(s, s.close)}" if show else "\t"))
        return out

    async def picture(self, key: str, slot: int) -> tuple[str, bytes, str] | None:
        """(id, data, label) of a picture; None when it can't be had now."""
        if (key, slot) in self.made:
            return self.made[key, slot]
        s = next((s for s in self.stays if s.place.known and s.pictures == key), None)
        if s is None:
            return None
        got = await sky_picture(self.files, s, slot)
        if got is None:
            return None
        while len(self.made) > 16:
            self.made.pop(next(iter(self.made)))
        self.made[key, slot] = (f"{zlib.crc32(got[0]) & 0xFFFF:04x}", *got)
        return self.made[key, slot]


def field_words(polys) -> str:
    if not polys:
        return ""
    flat = hull(polys)
    best = None                    # the smallest turned box round the field gives its real sides
    for a in range(0, 90, 2):
        c, s = math.cos(math.radians(a)), math.sin(math.radians(a))
        u, v = [x * c + y * s for x, y in flat], [y * c - x * s for x, y in flat]
        w, h = max(u) - min(u), max(v) - min(v)
        if best is None or w * h < best[0]:
            best = (w * h, max(w, h), min(w, h))
    _, w, h = best
    return f"{w / 60:.1f} x {h / 60:.1f} arcmin" if w >= 60 else f"{w:.1f} x {h:.1f} arcsec"


MAX_STAYS = 64
CHUNK = 18000                      # bytes a message: 24 000 characters, under the 32 KB a message may have


def picture_messages(key: str, slot: int, pic: tuple[str, bytes, str]) -> list[str]:
    ident, data, label = pic
    return [f"p\t{key}\t{slot}\t{ident}\t{at}\t{len(data)}\t{label}\n{pack6(data[at:at + CHUNK])}"
            for at in range(0, len(data), CHUNK)]


def parse_view(text: str) -> tuple[list[str], set[tuple[str, int]]]:
    """'w<set>,<set> h<set><slot>,...': the picture sets the screen wants, in order, and the pictures it holds."""
    want, have = [], set()
    for word in text.split():
        items = [x for x in word[1:].split(",") if x]
        if word[0] == "w":
            want = items
        elif word[0] == "h":
            have = {(x[:6], int(x[6])) for x in items if re.fullmatch(r"[0-9a-f]{6}\d", x)}
    return want, have


async def run_loop(args):
    from .picrelay import PicScreen
    view = {"text": ""}
    wake = asyncio.Event()

    def on_view(text):
        view["text"] = text
        wake.set()
    limits = httpx.Limits(max_connections=4)
    async with httpx.AsyncClient(headers={"User-Agent": UA}, timeout=60, follow_redirects=True, limits=limits) as http:
        feed = Feed(Files(http))
        screen = PicScreen(args.host, "webbnow", on_view)
        await screen.start()
        sent: dict[str, str] = {}
        connects, asked, clock = 0, 0.0, 0.0
        tried: dict[tuple[str, int], float] = {}
        while True:
            try:
                now = time.time()
                if now - asked > 300:
                    asked = now
                    await feed.schedule()
                    feed.files.tidy()
                feed.reckon()
                busy = await feed.describe_one()
                if screen.connects != connects:
                    connects, sent, clock = screen.connects, {}, 0
                    tried.clear()
                if screen.connected.is_set() and screen.service:
                    want, have = parse_view(view["text"])
                    if now - clock > 600 and await screen.send(f"clock\t{int(now)}"):
                        clock = now
                    new = {k: t for k, t in feed.lines(set(want)).items() if sent.get(k) != t}
                    batch, size = {}, 0
                    for k, t in [*new.items(), (None, None)]:
                        if batch and (k is None or size + len(t) > 6000):
                            if not await screen.send("\n".join(batch.values())):
                                break
                            sent.update(batch)
                            batch, size = {}, 0
                            await asyncio.sleep(0.05)
                        if k:
                            batch[k] = t
                            size += len(t) + 1
                    todo = next(((k, s) for k in want for s in (2, 3, 0, 1)
                                 if (k, s) not in have and now > tried.get((k, s), 0)), None)
                    if todo:
                        pic = await feed.picture(*todo)
                        tried[todo] = now + (20 if pic else 900)
                        if pic:
                            await send_picture(screen, todo, pic, view)
                        busy = True
                if not busy:
                    wake.clear()
                    try:
                        await asyncio.wait_for(wake.wait(), 15)
                    except asyncio.TimeoutError:
                        pass
            except Exception as exc:       # a file nobody expected must not end the program: the screen keeps what it has
                log.warning("%s: %s", type(exc).__name__, str(exc)[:200])
                await asyncio.sleep(20)


async def send_picture(screen, todo, pic, view):
    t0 = time.time()
    for m in picture_messages(*todo, pic):
        if not await screen.send(m):
            return
        await asyncio.sleep(0.04)      # the screen goes on drawing between the pieces
    for _ in range(40):
        if todo in parse_view(view["text"])[1]:
            break
        await asyncio.sleep(0.1)
    log.info("sent picture %s/%d (%s) in %.1f s", *todo, pic[2], time.time() - t0)


async def print_once(args):
    """Everything the screen would get for this moment (or --at), with pictures for the stays round it."""
    async with httpx.AsyncClient(headers={"User-Agent": UA}, timeout=60, follow_redirects=True) as http:
        at = calendar.timegm(time.strptime(args.at, "%Y-%m-%dT%H:%M")) if args.at else None
        feed = Feed(Files(http), now=(lambda: at) if at else time.time)
        await feed.schedule()
        while await feed.describe_one():
            pass
        feed.reckon()
        now, cur = feed.now(), feed.current()
        want = [s.pictures for s in feed.stays[cur:cur + 6] if s.place.known][:2]
        lines = [f"clock\t{int(now)}", *feed.lines(set(want)).values()]
        msgs = ["\n".join(lines[i:i + 20]) for i in range(0, len(lines), 20)]
        for k in want:
            for slot in range(4):
                pic = await feed.picture(k, slot)
                if pic:
                    print(f"picture {k}/{slot}: {pic[2]}")
                    msgs += picture_messages(k, slot, pic)
        print("\n".join(lines))
        s = feed.stays[cur] if feed.stays else None
        if s:
            print(f"now {hm(now)}: {s.name} {hm(s.begin)} .. {hm(s.end)}, late {round((feed.late or 0) / 60)} min, "
                  f"{s.place.route}, roll {s.roll[0]:.1f} +- {s.roll[1]:.1f}, {s.why or 'field known'}")
        if args.dump:
            Path(args.dump).write_text("\n====\n".join(msgs), encoding="utf-8", newline="\n")


# ---- lettering and the sky map, as a C header ------------------------------------------------------------------------------
FONTS = (("BIG", 34, 700), ("MID", 24, 600), ("SMALL", 18, 500), ("TINY", 15, 500))
CHARS = "".join(map(chr, range(32, 127))) + "\u00b0\u00b7"


def make_map(car: Image.Image) -> np.ndarray:
    """The 2MASS picture of the whole sky (plate carree, right ascension 180 in the middle) as a 480 x 240 Mollweide map
    with the Milky Way across the middle, its faint parts lifted."""
    a = np.asarray(car.convert("RGB"), np.float32) / 255
    h0, w0 = a.shape[:2]
    n = 3
    y, x = np.mgrid[0:240 * n, 0:W * n]
    u, v = (x + .5) / (W * n) * 2 - 1, 1 - (y + .5) / (240 * n) * 2
    t = np.arcsin(v)
    lat = np.arcsin(np.clip((2 * t + np.sin(2 * t)) / np.pi, -1, 1))
    lon = -np.pi * u / np.maximum(np.cos(t), 1e-6)
    d = np.stack([np.cos(lat) * np.cos(lon), np.cos(lat) * np.sin(lon), np.sin(lat)], -1) @ GALACTIC
    ra, de = np.degrees(np.arctan2(d[..., 1], d[..., 0])) % 360, np.degrees(np.arcsin(np.clip(d[..., 2], -1, 1)))
    o = a[np.clip(((90 - de) / 180 * h0).astype(int), 0, h0 - 1), (((180 - ra) / 360 + .5) * w0).astype(int) % w0]
    o[u * u + v * v > 1] = 0
    o = np.clip(o.reshape(240, n, W, n, 3).mean((1, 3)) ** 2.2 - .0035, 0, None)
    lum = (o @ LUMA)[..., None]
    tone = np.arcsinh(lum * 42) / np.arcsinh(21)
    return np.clip(1 - np.exp(-1.5 * tone * np.clip(1 + (o / np.maximum(lum, 1e-5) - 1) * 1.5, 0, 3)), 0, 1)


def make_art():
    """Writes firmware/webbnow_art.h: the lettering (Inter, as ESPHome caches it) and the map of the sky."""
    from PIL import ImageDraw, ImageFont
    from . import FIRMWARE

    def rows(values, per):
        return "\n".join("  " + ",".join(str(v) for v in values[i:i + per]) + "," for i in range(0, len(values), per))
    out = ["// Made by: python -m sensecap.webbnow --make-art",
           "// WN_FONT_*: the Inter typeface (SIL Open Font License 1.1), 4 bits a pixel, a row starting on a new byte: the",
           "// characters from space to ~, then the degree sign and the middle dot.",
           "// WN_SKY: the whole sky in near-infrared light, 480 x 240, one byte a pixel into WN_SKY_RGB; a 0 is followed by how",
           "// many black pixels there are. From 2MASS (University of Massachusetts, IPAC/Caltech, NASA, NSF), all-sky picture",
           "// by CDS Strasbourg (ODbL 1.0), fetched with hips2fits.",
           "#pragma once", "#include <cstdint>", "namespace webbnow {",
           "struct Glyph {\n  uint16_t at;\n  uint8_t w, h;\n  int8_t x, y;\n  uint8_t step;\n};"]
    for name, size, weight in FONTS:
        font = ImageFont.truetype(str(FIRMWARE / f".esphome/font/Inter@{weight}@False@v1.ttf"), size)
        glyphs, data = [], []
        for ch in CHARS:
            x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")
            w, h = (max(0, x1 - x0), max(0, y1 - y0)) if ch != " " else (0, 0)
            im = Image.new("L", (w + 1, h or 1))
            ImageDraw.Draw(im).text((-x0, -y0), ch, fill=255, font=font, anchor="ls")
            step = round(font.getlength("0" if ch.isdigit() else ch))      # figures of one width don't jiggle
            x0 += round((step - font.getlength(ch)) / 2)
            glyphs.append(f"{{{len(data)},{w},{h},{x0 if ch != ' ' else 0},{y0 if ch != ' ' else 0},{step}}}")
            for r in (np.asarray(im)[:h, :w].astype(int) * 15 + 127) // 255:
                r = [*r, 0] if w % 2 else list(r)
                data += [int(r[i]) << 4 | int(r[i + 1]) for i in range(0, len(r), 2)]
        out.append(f"static const uint8_t WN_BITS_{name}[] = {{\n{rows(data, 32)}\n}};")
        out.append(f"static const Glyph WN_FONT_{name}[] = {{\n{rows(glyphs, 6)}\n}};")
    body = httpx.get(HIPS, params=dict(hips="CDS/P/2MASS/color", ra=180, dec=0, fov=360, width=3840, height=1920,
                                       projection="CAR", format="png"), headers={"User-Agent": UA}, timeout=180)
    body.raise_for_status()
    im = Image.fromarray((make_map(Image.open(io.BytesIO(body.content))) * 255).astype(np.uint8))
    q = im.quantize(255, dither=Image.Dither.FLOYDSTEINBERG)
    pal = np.array(q.getpalette()[:255 * 3] + [0] * 765, np.int32)[:765].reshape(-1, 3)
    ix = np.asarray(q).astype(int) + 1                                     # 0 is kept for runs of black
    ix[pal[ix - 1].sum(-1) < 12] = 0
    data, run = [], 0
    for v in [*ix.ravel().tolist(), -1]:
        if v == 0 and run < 255:
            run += 1
            continue
        if run:
            data += [0, run]
            run = 0
        if v == 0:
            run = 1
        elif v > 0:
            data.append(v)
    out.append("static const uint16_t WN_SKY_RGB[] = {\n" + rows(
        [0] + [int((r >> 3) << 11 | (g >> 2) << 5 | b >> 3) for r, g, b in pal.tolist()], 20) + "\n};")
    out.append(f"static const uint32_t WN_SKY_N = {len(data)};")
    out.append(f"static const uint8_t WN_SKY[] = {{\n{rows(data, 40)}\n}};")
    out.append("}  // namespace webbnow")
    (FIRMWARE / "webbnow_art.h").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")
    print(f"webbnow_art.h: map {len(data)} bytes")


async def coverage(weeks: int):
    """Prints how each targeted visit of the last weeks gets its position."""
    async with httpx.AsyncClient(headers={"User-Agent": UA}, timeout=90, follow_redirects=True) as http:
        files = Files(http)
        page = (await files.get("page", PAGE, 3600)).decode("utf-8", "replace")
        total: dict[str, list[int]] = {}
        for day, url in find_weeks(page)[-weeks:]:
            vs = [v for v in parse_week((await files.get(f"week_{day}", url, DAY)).decode("utf-8", "replace")) if v.targeted]
            seen: dict[str, set] = {}
            for v in vs:
                p = await place(files, v)
                seen.setdefault(p.route, set()).add((v.programme, v.target))
                c = total.setdefault(p.route, [0, 0])
                c[0] += 1
                if not p.known:
                    print(f"   {v.id:14} {v.target:32} {v.type:24} {p.route}")
            for r, s in seen.items():
                total[r][1] += len(s)
            print(f"{day}: {len(vs)} visits, {len({(v.programme, v.target) for v in vs})} targets; "
                  + ", ".join(f"{len(s)} {r}" for r, s in seen.items()), flush=True)
        for r, (n, s) in total.items():
            print(f"{r:40} {n:5} visits {s:5} targets")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-webbnow.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--dump", help="with --print: also write every message to this file")
    ap.add_argument("--at", help="with --print: another moment, as 2026-12-31T05:00 (UTC)")
    ap.add_argument("--coverage", nargs="?", type=int, const=1, help="how targets of the last N weeks get their position")
    ap.add_argument("--make-art", action="store_true", help="rewrite firmware/webbnow_art.h")
    args = ap.parse_args()
    if args.make_art:
        return make_art()
    setup_logging("webbnow", console=not args.print)
    if args.coverage:
        return asyncio.run(coverage(args.coverage))
    try:
        asyncio.run(print_once(args) if args.print else run_loop(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
