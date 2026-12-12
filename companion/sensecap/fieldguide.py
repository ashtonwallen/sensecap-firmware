"""Feeds the Field Guide firmware (fieldguide.yaml) through the shared picture relay (picrelay.py): research-grade
iNaturalist observations photographed this week in one chosen place, in groups by kind.

  Places     PLACES below, the same list and order as PLACE_NAME in firmware/fieldguide.h (a test checks). The
             screen's place page (hold a finger still) picks one; the screen reports it as "p<index>" in its View
             text and keeps it across restarts. Each place is an iNaturalist place id (several for Acadia + Mount
             Desert Island and for the Amazon provinces of Ecuador and Peru) or a box of latitude and longitude
             (Portland and Casco Bay, the Moosehead Lake region); WHOLE WORLD has no filter. The ids were checked
             against api.inaturalist.org/v1/places on 2026-12-12.
  Kinds      KINDS below: ALL, then birds, plants, fungi (with lichens), insects, mammals, herps (reptiles and
             amphibians) and sea life (fish, sharks and rays, corals and jellies, sea stars and urchins, octopus and
             squid, clams, crabs, sea slugs, sponges, sea squirts and seals). Fixed slots per kind.
  Look-ups   iNaturalist API v2 (keyless): per kind, research-grade, wild observations with a photo under CC0, CC BY,
             CC BY-SA, CC BY-NC or CC BY-NC-SA, observed in the last 7 days, most faved first. When a kind has too
             few different species in a week, the last 30 days fill the rest, then the last year; each card says
             which (THIS WEEK, PAST MONTH, PAST YEAR). People, dogs and cats are left out. One request a second at
             most, answers kept on disk under logs/pictures/fieldguide/ and asked again after LOOKUP_EVERY, so a
             place costs 8 to 24 requests every three hours while it is on screen and nothing otherwise.
  Choosing   one observation per species, at most two per observer, most faved first (faves follow good photos),
             ALL mixes the kinds in turn and avoids the observations the kind groups already show. An observation
             keeps its slot while it stays chosen.
  Pictures   the photo's "large" size (1024 px) from iNaturalist's open-data bucket, shrunk to 1000 px and kept
             for three days; at most two downloads a second.

The card: common name, scientific name, the place the observer gave (or the rounded position when that is not in
Latin letters), the date and local time observed, the chosen place and time window, the observation number, and
"(C) observer, CC BY-NC, VIA INATURALIST". The strip shows the common name and the date observed.

Each slot's m line carries "P<place index>" in its place field (unused on screen with style D): the firmware hides
pictures that belong to another place, so a place change never mixes old and new.

Run: uv run python -m sensecap.fieldguide [--host sensecap-fieldguide.local] [--print] [--once [--save DIR]]
     [--place N]   (the place to start with until the screen reports its own; for --once previews)
"""
from __future__ import annotations

import asyncio
import datetime as dt
import io
import re
import sys
import time
from dataclasses import dataclass
from pathlib import Path

import httpx
from PIL import Image

from . import picrelay
from .common import clean
from .picrelay import CACHE, UA, Fetcher, Shot, Source

NAME = "fieldguide"
DIR = CACHE / NAME
IMG = DIR / "img"
INAT = "https://api.inaturalist.org/v2/observations"
LICENCES = ("cc0", "cc-by", "cc-by-sa", "cc-by-nc", "cc-by-nc-sa")
NOT_TAXA = "43584,47144,118552"          # people, dogs, cats
FIELDS = ("id,observed_on,time_observed_at,place_guess,location,faves_count,taxon.id,taxon.name,"
          "taxon.preferred_common_name,taxon.iconic_taxon_name,user.login,user.name,photos.id,photos.url,"
          "photos.license_code")
WINDOWS = ((7, "THIS WEEK"), (30, "PAST MONTH"), (365, "PAST YEAR"))
PER_PAGE = 100
PER_USER = 2
LOOKUP_EVERY = 3 * 3600     # seconds an answer is kept before asking again
API_GAP = 1.0               # seconds between API requests that go to the network
PHOTO_GAP = 0.5             # seconds between photo downloads
IMG_KEEP = 3 * 86400        # shrunk photo copies are kept this long


@dataclass(frozen=True)
class Place:
    key: str
    name: str        # as on the screen's place page (17 characters at most) and the card
    region: str      # the second line on the place page
    params: tuple    # iNaturalist filter: (("place_id", "17"),) or a box (swlat, swlng, nelat, nelng)


def _ids(*ids: int) -> tuple:
    return (("place_id", ",".join(str(i) for i in ids)),)


def _box(swlat: float, swlng: float, nelat: float, nelng: float) -> tuple:
    return (("swlat", str(swlat)), ("swlng", str(swlng)), ("nelat", str(nelat)), ("nelng", str(nelng)))


PLACES = [
    Place("portland", "PORTLAND", "CASCO BAY, MAINE", _box(43.52, -70.45, 43.82, -70.05)),
    Place("maine", "MAINE", "WHOLE STATE", _ids(17)),
    Place("acadia", "ACADIA", "MT DESERT ISLAND", _ids(49610, 174940)),
    Place("moosehead", "MOOSEHEAD LAKE", "MAINE NORTH WOODS", _box(45.30, -70.10, 46.05, -69.20)),
    Place("boston", "BOSTON", "SUFFOLK COUNTY", _ids(2947)),
    Place("nyc", "NEW YORK CITY", "FIVE BOROUGHS", _ids(674)),
    Place("capecod", "CAPE COD", "BARNSTABLE COUNTY", _ids(1458)),
    Place("smokies", "GREAT SMOKIES", "NATIONAL PARK", _ids(72645)),
    Place("yellowstone", "YELLOWSTONE", "NATIONAL PARK", _ids(10211)),
    Place("everglades", "EVERGLADES", "NATIONAL PARK", _ids(53957)),
    Place("hawaii", "HAWAII", "ALL ISLANDS", _ids(11)),
    Place("costarica", "COSTA RICA", "WHOLE COUNTRY", _ids(6924)),
    Place("galapagos", "GALAPAGOS", "ECUADOR", _ids(12990)),
    Place("amazon", "AMAZON", "ECUADOR + PERU", _ids(96858, 12987, 10094, 8161, 10523, 8321, 8209)),
    Place("borneo", "BORNEO", "WHOLE ISLAND", _ids(6876)),
    Place("madagascar", "MADAGASCAR", "WHOLE ISLAND", _ids(7783)),
    Place("southafrica", "SOUTH AFRICA", "WHOLE COUNTRY", _ids(6986)),
    Place("queensland", "QUEENSLAND", "BARRIER REEF", _ids(7308)),
    Place("newzealand", "NEW ZEALAND", "WHOLE COUNTRY", _ids(6803)),
    Place("uk", "UNITED KINGDOM", "WHOLE COUNTRY", _ids(6857)),
    Place("japan", "JAPAN", "WHOLE COUNTRY", _ids(6737)),
    Place("world", "WHOLE WORLD", "EVERYWHERE", ()),
]

# Groups in picker order: key, name, colour, slots, iNaturalist taxon ids ("" = everything).
SEA = "47178,47273,47534,47549,47459,47584,121639,47113,48824,130868,372843"
KINDS = [
    ("all", "ALL", 0xE8E0C8, 12, ""),
    ("birds", "BIRDS", 0x6FA8DC, 10, "3"),
    ("plants", "PLANTS", 0x7CB860, 8, "47126"),
    ("fungi", "FUNGI", 0xC89060, 8, "47170"),
    ("insects", "INSECTS", 0xE0C040, 8, "47158"),
    ("mammals", "MAMMALS", 0xB07850, 8, "40151"),
    ("herps", "HERPS", 0x60B0A0, 6, "26036,20978"),
    ("sea", "SEA LIFE", 0x4F8FD0, 8, SEA),
]
SLOTS = [f"{k}{n + 1}" for k, _, _, cnt, _ in KINDS for n in range(cnt)]
FIRST = [sum(x[3] for x in KINDS[:i]) for i in range(len(KINDS))]
KIND_OF = [gi for gi, x in enumerate(KINDS) for _ in range(x[3])]


def tag(place: int) -> str:
    """What a slot's m line carries in its place field: the firmware shows only the selected place's slots."""
    return f"P{place:02d}"


# ---- observations ------------------------------------------------------------------------------------------------
@dataclass
class Obs:
    id: int
    taxon: int
    common: str
    scientific: str
    iconic: str
    where: str                 # place_guess, or the rounded position
    day: dt.date               # observed_on (the observer's local date)
    clock: str                 # "11:44 AM" local, or ""
    faves: int
    user: str
    photo_id: int
    photo_url: str             # the "large" size
    licence: str               # e.g. "CC BY-NC"
    window: int = 0            # index into WINDOWS: the narrowest window it is in

    @property
    def species(self) -> str:
        """The species a subspecies or variety belongs to ("Anartia fatima fatima" -> "Anartia fatima")."""
        return " ".join(self.scientific.split()[:2]).lower()

    @property
    def taken(self) -> int:
        """Noon UTC on the local date observed, so the firmware's UTC date shows that date."""
        return int(dt.datetime(self.day.year, self.day.month, self.day.day, 12, tzinfo=dt.timezone.utc).timestamp())


def licence_name(code: str) -> str:
    code = (code or "").lower()
    return "CC0" if code == "cc0" else "CC " + code[3:].upper() if code.startswith("cc-") else code.upper()


def latin(text: str) -> str:
    """text as the screen can draw it, or "" when too much of it is in other scripts (Cyrillic, Japanese...)."""
    t = clean(text or "", 200)
    want = sum(c.isalpha() for c in str(text or ""))
    have = sum(c.isalpha() for c in t)
    return t if have >= 3 and have >= 0.7 * want else ""


PLUS_CODE = re.compile(r"^[23456789CFGHJMPQRVWX]{4,8}\+[23456789CFGHJMPQRVWX]{0,3},?\s*", re.I)
SUBDIVISION = re.compile(r"^[A-Z]{2}(-[A-Z0-9]{1,3})+$")   # "CR-GU-SC": ISO region codes some apps add


def short_where(text: str, room: int = 37) -> str:
    """The observer's place as one card line: without a leading plus code, ISO region codes or postcodes, and
    with parts after the first taken out (from the second on) until it fits; the first part alone is cut."""
    t = PLUS_CODE.sub("", (text or "").strip())
    parts = [re.sub(r"\s+\d{4,6}(-\d{4})?$", "", p.strip()) for p in t.split(",")]   # "ME 04609" -> "ME"
    parts = [p for p in parts if p]
    keep = [p for p in parts if not SUBDIVISION.match(p) and not re.fullmatch(r"[\d -]+", p)]
    parts = keep or parts
    while len(parts) > 2 and len(", ".join(parts)) > room:
        parts.pop(1)
    line = ", ".join(parts)
    if len(line) > room:
        line = parts[0] if len(parts[0]) <= room else parts[0][: room - 3].rstrip(" ,") + "..."
    return line


def position(loc) -> str:
    """"55.9 N, 40.0 E" from iNaturalist's "lat,lng" location (or a [lat, lng] pair); "" when there is none."""
    try:
        lat, lng = (float(x) for x in (loc.split(",") if isinstance(loc, str) else loc))
    except (TypeError, ValueError, AttributeError):
        return ""
    return f"{abs(lat):.1f} {'N' if lat >= 0 else 'S'}, {abs(lng):.1f} {'E' if lng >= 0 else 'W'}"


def clock12(h: int, m: int) -> str:
    return f"{(h % 12) or 12}:{m:02d} {'AM' if h < 12 else 'PM'}"


def parse_obs(o: dict, now: float) -> Obs | None:
    """One observation (v2 JSON), or None when it can't be shown: no name, no photo under an allowed licence, no
    date, or a date in the future."""
    tx = o.get("taxon") or {}
    if not tx.get("name"):
        return None
    photo = next((p for p in o.get("photos") or [] if (p.get("license_code") or "").lower() in LICENCES
                  and p.get("url")), None)
    if not photo:
        return None
    try:
        day = dt.date.fromisoformat(str(o.get("observed_on") or "")[:10])
    except ValueError:
        return None
    if dt.datetime(day.year, day.month, day.day, tzinfo=dt.timezone.utc).timestamp() > now + 86400:
        return None
    clock = ""
    m = re.match(r"\d{4}-\d\d-\d\dT(\d\d):(\d\d)", str(o.get("time_observed_at") or ""))
    if m:   # the time as written carries the observer's own offset: its clock reading is local
        clock = clock12(int(m.group(1)), int(m.group(2)))
    user = o.get("user") or {}
    who = latin(user.get("name") or "") or clean(user.get("login") or "", 40) or "AN OBSERVER"
    where = short_where(latin(o.get("place_guess") or "")) or position(o.get("location"))
    sci = str(tx["name"])
    common = latin(tx.get("preferred_common_name") or "") or sci
    url = re.sub(r"/(square|small|medium|thumb|original)\.(jpe?g|png)", r"/large.\2", photo["url"], flags=re.I)
    return Obs(int(o["id"]), int(tx.get("id") or 0), common, sci, str(tx.get("iconic_taxon_name") or ""), where,
               day, clock, int(o.get("faves_count") or 0), who, int(photo.get("id") or 0), url,
               licence_name(photo.get("license_code")))


def query(place: Place, taxa: str, days: int, now: float) -> dict:
    d1 = dt.datetime.fromtimestamp(now - days * 86400, dt.timezone.utc).strftime("%Y-%m-%d")
    q = {"quality_grade": "research", "captive": "false", "photos": "true", "photo_license": ",".join(LICENCES),
         "without_taxon_id": NOT_TAXA, "d1": d1, "order_by": "votes", "order": "desc", "per_page": str(PER_PAGE),
         "locale": "en", "fields": FIELDS}
    if taxa:
        q["taxon_id"] = taxa
    q.update(dict(place.params))
    return q


def window_of(day: dt.date, now: float) -> int:
    for k, (days, _) in enumerate(WINDOWS):
        if day >= dt.datetime.fromtimestamp(now - days * 86400, dt.timezone.utc).date():
            return k
    return len(WINDOWS) - 1


def choose(obs: list[Obs], n: int, avoid: set = frozenset(), mix: bool = False) -> list[Obs]:
    """n observations: the narrowest time window first, then most faved, then newest; one per species (a
    subspecies counts as its species), at most PER_USER per observer, no species in avoid (used again only when
    nothing else is left). mix: take the kinds (iconic taxa) in turn, so ALL is not all birds."""
    seen, uniq = set(), []
    for o in sorted(obs, key=lambda o: (o.window, -o.faves, -o.taken, o.id)):
        if o.id not in seen:
            seen.add(o.id)
            uniq.append(o)
    out: list[Obs] = []
    users: dict[str, int] = {}
    taxa: set[str] = set()
    for allow_avoided in (False, True):
        cands = [o for o in uniq if (o.species in avoid) == allow_avoided]
        if mix:
            cands = _mixed(cands)
        for o in cands:
            if len(out) >= n:
                return out
            if o in out or o.species in taxa or users.get(o.user, 0) >= PER_USER:
                continue
            users[o.user] = users.get(o.user, 0) + 1
            taxa.add(o.species)
            out.append(o)
    return out


def _mixed(obs: list[Obs]) -> list[Obs]:
    """obs reordered so the kinds take turns (inside a time window), keeping each kind's own order."""
    out = []
    for w in range(len(WINDOWS)):
        by: dict[str, list[Obs]] = {}
        for o in obs:
            if o.window == w:
                by.setdefault(o.iconic, []).append(o)
        queues = list(by.values())
        while any(queues):
            for q in queues:
                if q:
                    out.append(q.pop(0))
    return out


def keep_places(prev: list, chosen: list) -> list:
    """chosen, arranged so that every item also in prev keeps its index there; new ones fill the gaps in order."""
    n = len(chosen)
    out = [None] * n
    for i, x in enumerate(prev[:n]):
        if x in chosen:
            out[i] = x
    rest = iter(x for x in chosen if x not in out)
    return [x if x is not None else next(rest) for x in out]


def make_shot(im, o: Obs, place: int) -> Shot:
    p = PLACES[place]
    name = clean(o.common.upper(), 80)
    subs = []
    if o.scientific.lower() != o.common.lower():
        subs.append(o.scientific.upper())
    if o.where:
        subs.append(o.where.upper())
    day = f"{o.day:%b} {o.day.day} {o.day.year}".upper()
    subs.append(f"OBSERVED {day}" + (f", {o.clock}" if o.clock else ""))
    subs.append(f"{p.name}, {WINDOWS[o.window][1]}")
    body = f"Research-grade observation {o.id} on iNaturalist."
    if o.faves:
        body += f" Faved by {o.faves} {'person' if o.faves == 1 else 'people'}."
    credit = (f"{o.user}, CC0, VIA INATURALIST" if o.licence == "CC0"
              else f"(C) {o.user}, {o.licence}, VIA INATURALIST")
    return Shot(im, f"inat:{o.id}:{o.photo_id}:{place}", name, tag(place), taken=o.taken, style="D", title=name,
                subs=subs, body=body, credit=credit.upper(), age_line=False, max_crop=0.2)


# ---- the source ------------------------------------------------------------------------------------------------------
class FieldGuide(Source):
    name = NAME
    title = PLACES[0].name
    slots = SLOTS
    groups = [(name, colour, FIRST[gi], n) for gi, (_, name, colour, n, _) in enumerate(KINDS)]

    def __init__(self, place: int = 0, clock=time.time):
        self.clock = clock
        self.place = place if 0 <= place < len(PLACES) else 0
        self.title = PLACES[self.place].name
        self.obs: dict[str, list[Obs]] = {}           # kind -> observations of the current place
        self.ids: dict[str, list[int]] = {}           # kind -> observation id per slot
        self.bad: set[int] = set()                    # photos that failed
        self.looked: tuple[int, float] = (-1, 0.0)    # (place, when) of the last look-up
        self.tried: list[int | None] = [None] * len(SLOTS)   # place each slot was last fetched for
        self.has: list[int | None] = [None] * len(SLOTS)     # place of each slot's current picture
        self.lookup_lock = asyncio.Lock()
        self.api_lock = asyncio.Lock()
        self.photo_lock = asyncio.Lock()
        self.api_at = self.photo_at = 0.0
        self.pruned = 0.0
        IMG.mkdir(parents=True, exist_ok=True)

    # ---- the relay's hooks -------------------------------------------------------------------------------------
    def interval(self, i, on_screen):
        if self.tried[i] != self.place:
            return 1                     # a place change: fetch it for the new place now
        return 1800 if on_screen else 3600

    def _ring(self, cur):
        g = KIND_OF[cur]
        first, n = FIRST[g], KINDS[g][3]
        out = [cur]
        for d in range(1, n):
            for j in (first + (cur - first + d) % n, first + (cur - first - d) % n):
                if j not in out:
                    out.append(j)
        return out

    def order(self, cur):
        """The picture on screen, its group neighbours, then the rest: only slots that hold this place."""
        ring = self._ring(cur)
        rest = [j for j in range(len(SLOTS)) if j not in ring]
        return [cur] + [j for j in ring[1:] + rest if self.has[j] == self.place]

    def on_view(self, cur):
        return self.order(cur)[1:3]

    def on_report(self, words):
        for w in words:
            if w.startswith("p") and w[1:].isdigit():
                p = int(w[1:])
                if 0 <= p < len(PLACES) and p != self.place:
                    self.set_place(p)
                    return list(range(len(SLOTS)))
        return None

    def set_place(self, p: int):
        picrelay.log.info("place: %s", PLACES[p].name)
        self.place, self.title = p, PLACES[p].name
        self.obs, self.ids = {}, {}

    # ---- iNaturalist -------------------------------------------------------------------------------------------
    async def _api(self, f: Fetcher, params: dict) -> dict:
        """One look-up, at most one a second when it goes to the network (a cached answer costs nothing)."""
        full = str(httpx.URL(INAT, params=params))
        body_p, meta_p = f._paths(full)
        fresh = body_p.exists() and meta_p.exists() and time.time() - body_p.stat().st_mtime < LOOKUP_EVERY
        if fresh:
            return await f.json(INAT, LOOKUP_EVERY, **params)
        async with self.api_lock:
            wait = self.api_at + API_GAP - time.time()
            if wait > 0:
                await asyncio.sleep(wait)
            try:
                return await f.json(INAT, LOOKUP_EVERY, **params)
            finally:
                self.api_at = time.time()

    async def _lookup(self, f: Fetcher):
        async with self.lookup_lock:
            place, now = self.place, self.clock()
            if self.looked[0] == place and now - self.looked[1] < LOOKUP_EVERY:
                return
            got: dict[str, list[Obs]] = {}
            ok = 0
            for key, _, _, n, taxa in KINDS:
                obs: list[Obs] = []
                for days, _ in WINDOWS:
                    try:
                        d = await self._api(f, query(PLACES[place], taxa, days, now))
                        ok += 1
                    except Exception as exc:
                        picrelay.log.info("iNaturalist %s: %s", key, exc)
                        break
                    obs += [o for x in d.get("results") or [] if (o := parse_obs(x, now))]
                    for o in obs:
                        o.window = window_of(o.day, now)
                    if place != self.place:
                        return                   # the screen chose another place meanwhile
                    if len(choose(obs, n)) >= n:
                        break
                got[key] = obs
            if place != self.place:
                return
            if not ok:
                self.looked = (place, now - LOOKUP_EVERY + 300)   # all failed: try again in five minutes
                return
            self.obs = got
            self.looked = (place, now)
            self._choose()
            picrelay.log.info("%s: %s", PLACES[place].name,
                              ", ".join(f"{k} {len(self.ids.get(k, []))}" for k, *_ in KINDS))

    def _choose(self):
        """Observation ids per kind slot (photos that failed left out); ALL avoids what the kinds show."""
        good = {k: [o for o in obs if o.id not in self.bad] for k, obs in self.obs.items()}
        used: set[str] = set()
        for key, _, _, n, _ in KINDS[1:]:
            picked = choose(good.get(key, []), n)
            self.ids[key] = keep_places(self.ids.get(key, []), [o.id for o in picked])
            used |= {o.species for o in picked}
        everything = [o for k, *_ in KINDS for o in good.get(k, [])]
        ids = [o.id for o in choose(everything, KINDS[0][3], used, mix=True)]
        self.ids["all"] = keep_places(self.ids.get("all", []), ids)

    def _find(self, oid: int) -> Obs | None:
        for obs in self.obs.values():
            for o in obs:
                if o.id == oid:
                    return o
        return None

    async def _image(self, f: Fetcher, o: Obs) -> Image.Image:
        p = IMG / f"{o.photo_id}.jpg"
        if p.exists():
            p.touch()
            return Image.open(p).convert("RGB")
        async with self.photo_lock:
            wait = self.photo_at + PHOTO_GAP - time.time()
            if wait > 0:
                await asyncio.sleep(wait)
            try:
                r = await f.http.get(o.photo_url, headers={"User-Agent": UA}, timeout=60, follow_redirects=True)
            finally:
                self.photo_at = time.time()
        r.raise_for_status()
        im = Image.open(io.BytesIO(r.content))
        im.load()
        im = im.convert("RGB")
        im.thumbnail((1000, 1000), Image.LANCZOS)
        im.save(p, quality=92)
        return im

    def _prune(self):
        if time.time() - self.pruned < 3600:
            return
        self.pruned = time.time()
        cutoff = time.time() - IMG_KEEP
        for p in IMG.glob("*.jpg"):
            try:
                if p.stat().st_mtime < cutoff:
                    p.unlink()
            except OSError:
                pass

    async def fetch(self, f: Fetcher, i: int):
        place = self.place
        await self._lookup(f)
        if place != self.place:
            return None
        key, k = KINDS[KIND_OF[i]][0], i - FIRST[KIND_OF[i]]
        self._prune()
        for _ in range(3):
            ids = self.ids.get(key, [])
            if k >= len(ids):
                break
            o = self._find(ids[k])
            if o is None:
                break
            try:
                im = await self._image(f, o)
            except Exception as exc:
                picrelay.log.info("photo %d: %s", o.photo_id, exc)
                self.bad.add(o.id)
                self._choose()
                continue
            if place != self.place:
                return None
            self.tried[i] = self.has[i] = place
            return make_shot(im, o, place)
        self.tried[i] = place
        return None


def main():
    place = 0
    if "--place" in sys.argv:   # not one of picrelay's options: take it off before run_main reads them
        k = sys.argv.index("--place")
        place = int(sys.argv[k + 1])
        del sys.argv[k: k + 2]
    picrelay.run_main(FieldGuide(place))


if __name__ == "__main__":
    main()
