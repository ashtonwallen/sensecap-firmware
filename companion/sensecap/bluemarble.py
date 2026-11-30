"""Feeds the Blue Marble firmware (bluemarble.yaml) through the shared picture relay (picrelay.py): the whole Earth
and big views of it from space, as recent as the sources have them.

  EPIC          NASA's EPIC camera on NOAA's DSCOVR, at the L1 point between the Earth and the Sun.
                epic.gsfc.nasa.gov/api/natural and /api/enhanced list the newest day's frames (about 13 a day);
                /api/{natural,enhanced}/date/YYYY-MM-DD the day before, to fill up when the newest day has fewer.
                Pictures from /archive/{natural,enhanced}/YYYY/MM/DD/jpg/<image>.jpg (1080 px). Fields used: image,
                date, centroid_coordinates (the point under the spacecraft, turned into plain words), and the J2000
                positions of DSCOVR and the Sun (distances). The frames reach the archive a day or more after they
                are taken. "Freely available for re-production or re-use, including commercial purposes", credit
                the NASA EPIC Team.
  GOES          NOAA's GOES-19 (GOES-East) and GOES-18 (GOES-West) GeoColor images from the NOAA/NESDIS STAR CDN,
                cdn.star.nesdis.noaa.gov/GOES{19,18}/ABI/{FD,CONUS,SECTOR/<code>}/GEOCOLOR/<size>.jpg: the full
                disk at 1808 px and CONUS and sectors at 1000-1800 px; the file is replaced every 5 or 10 minutes.
                The image has no capture time we can read, so its age is the file's Last-Modified time, a few
                minutes after the scan. NOAA imagery is public domain; GeoColor was developed by CIRA.
  Himawari      The Japan Meteorological Agency's Himawari-9 "True Color Reproduction" images from the Meteorological
                Satellite Center, www.data.jma.go.jp/mscweb/data/himawari/img/<area>/<area>_trm_<HHMM>.jpg, every 10
                minutes. The frame times come from the viewer page (sat_img.php), which lists the last day of
                frames. JMA's website terms (the Public Data License 1.0, compatible with CC BY 4.0) allow reuse
                with the source cited. The true-colour view is black at night, so a regional view in the dark
                shows the newest frame from the last daylight instead (up to 14 hours back).
  Not used:     Meteosat (EUMETSAT's image terms are for non-commercial use and its image host did not answer),
                RAMMB SLIDER (no clear reuse terms for automatic retrieval).

Fetching: the GOES or Himawari picture on screen every 10 minutes, the rest of its group every 30 minutes and
everything else hourly, with conditional requests (an unchanged file costs a 304). EPIC's lists are asked for at
most hourly; an EPIC frame never changes and is kept. Cached files older than two weeks are deleted once a day.

Run: uv run python -m sensecap.bluemarble [--host sensecap-bluemarble.local] [--print] [--once [--save DIR]]
"""
from __future__ import annotations

import datetime as dt
import math
import re
import time
from dataclasses import dataclass

import numpy as np
from PIL import Image

from . import picrelay
from .picrelay import Fetcher, Shot, Source

EPIC = "https://epic.gsfc.nasa.gov"
STAR = "https://cdn.star.nesdis.noaa.gov"
JMA = "https://www.data.jma.go.jp/mscweb/data/himawari"

EPIC_LIST_AGE = 3600       # seconds between asks for EPIC's newest day
EPIC_SLOTS = 13            # frames per EPIC group: about one day's worth
KEEP = 10 ** 9             # an EPIC frame never changes


# ---- the views --------------------------------------------------------------------------------------------
@dataclass
class View:
    key: str
    name: str        # strip name (26 characters fit)
    title: str       # card title
    url: str
    about: str
    max_crop: float = 0.0


def _goes(sat: int, path: str, size: str) -> str:
    return f"{STAR}/GOES{sat}/ABI/{path}/GEOCOLOR/{size}.jpg"


GOES_EAST = [
    View("e-fd", "GOES-EAST FULL DISK", "GOES-EAST FULL DISK", _goes(19, "FD", "1808x1808"),
         "The whole disk of the Earth that GOES-19 sees from 75.2 W, 35,800 km above the equator: North and South "
         "America, the Atlantic and the west edge of Africa and Europe. A new full disk comes every 10 minutes."),
    View("e-conus", "GOES-EAST CONUS", "THE LOWER 48", _goes(19, "CONUS", "1250x750"),
         "The continental United States as GOES-19 sees it, scanned every 5 minutes.", 0.22),
    View("e-ne", "GOES-EAST NORTHEAST", "THE NORTHEAST", _goes(19, "SECTOR/ne", "1200x1200"),
         "New England, New York and the Gulf of Maine from GOES-19, cut from the 5-minute scan of the United "
         "States.", 0.07),
    View("e-pr", "GOES-EAST PUERTO RICO", "PUERTO RICO", _goes(19, "SECTOR/pr", "1200x1200"),
         "Puerto Rico and the Virgin Islands from GOES-19, every 10 minutes.", 0.07),
    View("e-car", "GOES-EAST CARIBBEAN", "THE CARIBBEAN", _goes(19, "SECTOR/car", "1000x1000"),
         "The Caribbean Sea and the Gulf of Mexico's south from GOES-19, every 10 minutes.", 0.07),
    View("e-taw", "GOES-EAST TROPICAL ATL", "THE TROPICAL ATLANTIC", _goes(19, "SECTOR/taw", "1800x1080"),
         "The tropical Atlantic from Africa to the Caribbean, where hurricanes start, from GOES-19 every 10 "
         "minutes.", 0.22),
]
GOES_WEST = [
    View("w-fd", "GOES-WEST FULL DISK", "GOES-WEST FULL DISK", _goes(18, "FD", "1808x1808"),
         "The whole disk of the Earth that GOES-18 sees from 137.0 W, 35,800 km above the equator: the Pacific "
         "from Alaska to New Zealand, with the Americas on its right. A new full disk comes every 10 minutes."),
    View("w-conus", "GOES-WEST CONUS", "THE WEST AND THE PACIFIC", _goes(18, "CONUS", "1250x750"),
         "The United States and the eastern Pacific as GOES-18 sees them, scanned every 5 minutes.", 0.22),
    View("w-pnw", "GOES-WEST PACIFIC NW", "THE PACIFIC NORTHWEST", _goes(18, "SECTOR/pnw", "1200x1200"),
         "Washington, Oregon and British Columbia from GOES-18, cut from the 5-minute scan of the United "
         "States.", 0.07),
    View("w-psw", "GOES-WEST PACIFIC SW", "THE PACIFIC SOUTHWEST", _goes(18, "SECTOR/psw", "1200x1200"),
         "California, Nevada and the coast off them from GOES-18, every 5 minutes.", 0.07),
    View("w-hi", "GOES-WEST HAWAII", "HAWAII", _goes(18, "SECTOR/hi", "1200x1200"),
         "The Hawaiian Islands from GOES-18, every 10 minutes.", 0.07),
    View("w-ak", "GOES-WEST ALASKA", "ALASKA", _goes(18, "SECTOR/ak", "1000x1000"),
         "Alaska from GOES-18. It is far around the curve of the Earth from the satellite, so it looks "
         "stretched.", 0.07),
    View("w-tpw", "GOES-WEST TROPICAL PAC", "THE TROPICAL PACIFIC", _goes(18, "SECTOR/tpw", "1800x1080"),
         "The tropical eastern Pacific off Mexico and Central America from GOES-18, every 10 minutes.", 0.22),
]
# Himawari: url holds the JMA area code.
HIMAWARI = [
    View("h-fd", "HIMAWARI FULL DISK", "ASIA AND THE PACIFIC", "fd_",
         "The whole disk of the Earth that Japan's Himawari-9 sees from 140.7 E: East Asia, Australia and the "
         "western Pacific. At night it is dark except for a crescent of daylight."),
    View("h-jpn", "HIMAWARI JAPAN", "JAPAN", "jpn",
         "Japan, Korea and the coast of China from Himawari-9.", 0.12),
    View("h-aus", "HIMAWARI AUSTRALIA", "AUSTRALIA", "aus",
         "Australia from Himawari-9.", 0.15),
    View("h-nzl", "HIMAWARI NEW ZEALAND", "NEW ZEALAND", "nzl",
         "New Zealand and the Tasman Sea from Himawari-9.", 0.07),
]


@dataclass
class Group:
    key: str
    name: str        # picker name (17 characters fit)
    colour: int
    kind: str        # "epic-natural", "epic-enhanced", "goes", "himawari"
    n: int
    views: list[View] | None = None


GROUPS = [
    Group("nat", "EPIC NATURAL", 0x4F8FD8, "natural", EPIC_SLOTS),
    Group("enh", "EPIC ENHANCED", 0x6FC0E0, "enhanced", EPIC_SLOTS),
    Group("east", "GOES-EAST", 0x5CB07A, "goes", len(GOES_EAST), GOES_EAST),
    Group("west", "GOES-WEST", 0xD9A45A, "goes", len(GOES_WEST), GOES_WEST),
    Group("him", "HIMAWARI", 0xC97A9A, "himawari", len(HIMAWARI), HIMAWARI),
]
SLOTS = [f"{g.key}{k}" for g in GROUPS for k in range(g.n)]
FIRST = [sum(x.n for x in GROUPS[:gi]) for gi in range(len(GROUPS))]
GROUP_OF = [gi for gi, g in enumerate(GROUPS) for _ in range(g.n)]


# ---- EPIC: which part faces us, distances, choosing frames ------------------------------------------------
# Longitude bands (east, start of band) of the point under the spacecraft, and the words for the side we see.
# The Earth's tilt shows DSCOVR mostly the southern half from November to February and the northern half from
# May to August, so there are three tables, picked by the latitude of that point.
FACING_SOUTH = [
    (-180, "THE PACIFIC", "PACIFIC"),
    (-115, "THE PACIFIC AND SOUTH AMERICA", "E PACIFIC"),
    (-88, "SOUTH AMERICA AND THE PACIFIC", "S AMERICA"),
    (-62, "SOUTH AMERICA", "S AMERICA"),
    (-36, "THE ATLANTIC", "ATLANTIC"),
    (-10, "AFRICA AND THE ATLANTIC", "AFRICA"),
    (18, "AFRICA", "AFRICA"),
    (45, "THE INDIAN OCEAN AND AFRICA", "INDIAN OCEAN"),
    (72, "THE INDIAN OCEAN", "INDIAN OCEAN"),
    (98, "AUSTRALIA AND THE INDIAN OCEAN", "AUSTRALIA"),
    (125, "AUSTRALIA AND THE PACIFIC", "AUSTRALIA"),
    (155, "THE PACIFIC AND AUSTRALIA", "PACIFIC"),
]
FACING_MID = [
    (-180, "THE PACIFIC", "PACIFIC"),
    (-135, "THE PACIFIC AND THE AMERICAS", "E PACIFIC"),
    (-100, "THE AMERICAS", "AMERICAS"),
    (-58, "THE ATLANTIC AND THE AMERICAS", "ATLANTIC"),
    (-32, "THE ATLANTIC", "ATLANTIC"),
    (-12, "AFRICA AND EUROPE", "AFRICA"),
    (25, "AFRICA AND THE MIDDLE EAST", "AFRICA"),
    (52, "THE INDIAN OCEAN AND INDIA", "INDIAN OCEAN"),
    (85, "ASIA AND THE INDIAN OCEAN", "ASIA"),
    (112, "EAST ASIA AND AUSTRALIA", "E ASIA"),
    (140, "AUSTRALIA AND THE PACIFIC", "AUSTRALIA"),
    (165, "THE PACIFIC", "PACIFIC"),
]
FACING_NORTH = [
    (-180, "THE PACIFIC", "PACIFIC"),
    (-145, "THE PACIFIC AND NORTH AMERICA", "E PACIFIC"),
    (-112, "NORTH AMERICA", "N AMERICA"),
    (-82, "THE AMERICAS", "AMERICAS"),
    (-55, "THE ATLANTIC AND THE AMERICAS", "ATLANTIC"),
    (-32, "THE ATLANTIC", "ATLANTIC"),
    (-15, "AFRICA AND EUROPE", "EUROPE"),
    (20, "EUROPE, AFRICA AND ARABIA", "AFRICA"),
    (48, "THE MIDDLE EAST AND INDIA", "MIDDLE EAST"),
    (72, "INDIA AND ASIA", "INDIA"),
    (100, "EAST ASIA", "E ASIA"),
    (128, "EAST ASIA AND THE PACIFIC", "E ASIA"),
    (155, "THE PACIFIC", "PACIFIC"),
]


def facing(lon: float, lat: float = 0.0) -> tuple[str, str]:
    """(long words, short words) for the side of the Earth centred on lon, lat (degrees east and north)."""
    lon = (lon + 180) % 360 - 180
    table = FACING_SOUTH if lat < -8 else FACING_NORTH if lat > 8 else FACING_MID
    words, short = table[0][1:]
    for start, w, s in table:
        if lon >= start:
            words, short = w, s
    return words, short


def latlon(lat: float, lon: float) -> str:
    return f"{abs(lat):.0f} {'N' if lat >= 0 else 'S'}, {abs(lon):.0f} {'E' if lon >= 0 else 'W'}"


def _norm(v: dict) -> float:
    return math.sqrt(v["x"] ** 2 + v["y"] ** 2 + v["z"] ** 2)


def distances(x: dict) -> dict:
    """Kilometres from the Earth and from the Sun, and the angle at the Earth between DSCOVR and the Sun
    (the spacecraft circles the Sun-Earth line, so the Earth is never quite full)."""
    c = x.get("coords") or {}
    d = x.get("dscovr_j2000_position") or c.get("dscovr_j2000_position")
    s = x.get("sun_j2000_position") or c.get("sun_j2000_position")
    out = {}
    if d:
        out["earth_km"] = _norm(d)
    if d and s:
        out["sun_km"] = _norm({k: s[k] - d[k] for k in "xyz"})
        cos = sum(d[k] * s[k] for k in "xyz") / (_norm(d) * _norm(s))
        out["sev_deg"] = math.degrees(math.acos(max(-1.0, min(1.0, cos))))
    return out


def epic_time(x: dict) -> int:
    return int(dt.datetime.strptime(x["date"], "%Y-%m-%d %H:%M:%S").replace(tzinfo=dt.timezone.utc).timestamp())


def pick_frames(newest: list[dict], before: list[dict], n: int = EPIC_SLOTS) -> list[dict]:
    """n frames in time order: the newest day's, spread evenly over it when it has more than n, and the last
    frames of the day before in front when it has fewer, so swiping still watches the Earth turn."""
    day = sorted(newest, key=lambda x: x["date"])
    if len(day) > n:
        step = (len(day) - 1) / (n - 1)
        day = [day[round(k * step)] for k in range(n)]
    if len(day) < n:
        older = sorted(before, key=lambda x: x["date"])
        day = older[max(0, len(older) - (n - len(day))):] + day
    return day


def disc_crop(im: Image.Image, pad: float = 0.035) -> tuple[float, float, float, float] | None:
    """Fractions (l, t, r, b) around the lit globe with a small black margin, made square, so the Earth fills
    the screen without its edge being cut. None when no globe is found."""
    small = im.convert("L").resize((256, 256), Image.BILINEAR)
    a = np.asarray(small) > 14
    ys, xs = np.nonzero(a)
    if len(xs) < 500:
        return None
    l, r, t, b = xs.min() / 256, (xs.max() + 1) / 256, ys.min() / 256, (ys.max() + 1) / 256
    cx, cy = (l + r) / 2, (t + b) / 2
    half = max(r - l, b - t) / 2 + pad
    half = min(half, cx, cy, 1 - cx, 1 - cy, 0.5)   # stay inside the frame (square, centred on the globe)
    return cx - half, cy - half, cx + half, cy + half


def dark_share(im: Image.Image) -> float:
    g = np.asarray(im.convert("L").resize((96, 96), Image.BILINEAR))
    return float((g < 20).mean())


# ---- Himawari frame times ---------------------------------------------------------------------------------
_OPT = re.compile(r"<option value=(\d{4})>(\d\d:\d\d) UTC (\d{1,2} \w+ \d{4})</option>")


def himawari_frames(page: str) -> list[tuple[str, int]]:
    """(file time HHMM, unix time of the frame) from the viewer page's time list, newest first."""
    out = []
    for hhmm, clock, day in _OPT.findall(page):
        try:
            t = dt.datetime.strptime(f"{clock} {day}", "%H:%M %d %B %Y").replace(tzinfo=dt.timezone.utc)
        except ValueError:
            continue
        out.append((hhmm, int(t.timestamp())))
    return sorted(out, key=lambda x: -x[1])


# ---- the source -------------------------------------------------------------------------------------------
def _when(t: int) -> str:
    d = dt.datetime.fromtimestamp(t, dt.timezone.utc)
    return f"{d:%b} {d.day} {d.year}, {d:%H:%M} UTC".upper()


def _mkm(km: float) -> str:
    return f"{km / 1e6:.2f} MILLION KM" if km < 1e7 else f"{km / 1e6:.1f} MILLION KM"


class BlueMarble(Source):
    name = "bluemarble"
    title = "BLUE MARBLE"
    slots = SLOTS
    groups = [(g.name, g.colour, FIRST[gi], g.n) for gi, g in enumerate(GROUPS)]

    def __init__(self):
        self.cur = 0
        self.pruned = 0.0

    # ---- the relay's hooks ----------------------------------------------------------------------------
    def interval(self, i, on_screen):
        if GROUPS[GROUP_OF[i]].kind in ("natural", "enhanced"):
            return EPIC_LIST_AGE
        if on_screen:
            return 600
        return 1800 if GROUP_OF[i] == GROUP_OF[self.cur] else 3600

    def _ring(self, cur):
        g = GROUP_OF[cur]
        first, n = FIRST[g], GROUPS[g].n
        out = [cur]
        for d in range(1, n):
            for j in (first + (cur - first + d) % n, first + (cur - first - d) % n):
                if j not in out:
                    out.append(j)
        return out

    def order(self, cur):
        return self._ring(cur)

    def on_view(self, cur):
        self.cur = cur
        return self._ring(cur)[1:3]

    def _prune(self, f: Fetcher):
        """EPIC frames pile up (about 6 MB a day for both kinds): drop cache files untouched for two weeks."""
        if time.time() - self.pruned < 86400:
            return
        self.pruned = time.time()
        cutoff = time.time() - 14 * 86400
        for p in f.dir.glob("*.*"):
            try:
                if p.suffix in (".bin", ".json") and p.stat().st_mtime < cutoff:
                    p.unlink()
            except OSError:
                pass

    async def fetch(self, f: Fetcher, i: int):
        gi = GROUP_OF[i]
        g, k = GROUPS[gi], i - FIRST[gi]
        self._prune(f)
        if g.kind in ("natural", "enhanced"):
            return await self._epic(f, g.kind, k)
        if g.kind == "goes":
            return await self._goes(f, g, g.views[k])
        return await self._himawari(f, g.views[k])

    # ---- EPIC ------------------------------------------------------------------------------------------
    async def _epic_frames(self, f: Fetcher, kind: str) -> list[dict]:
        newest = await f.json(f"{EPIC}/api/{kind}", EPIC_LIST_AGE - 60) or []
        before = []
        if newest and len(newest) < EPIC_SLOTS:
            day = dt.date.fromisoformat(max(x["date"][:10] for x in newest)) - dt.timedelta(days=1)
            try:   # a finished day hardly changes
                before = await f.json(f"{EPIC}/api/{kind}/date/{day.isoformat()}", 6 * 3600) or []
            except Exception as exc:
                picrelay.log.info("epic %s %s: %s", kind, day, exc)
        return pick_frames(newest, before)

    async def _epic(self, f: Fetcher, kind: str, k: int):
        frames = await self._epic_frames(f, kind)
        if k >= len(frames):
            return None
        x = frames[k]
        y, m, d = x["date"][:10].split("-")
        url = f"{EPIC}/archive/{kind}/{y}/{m}/{d}/jpg/{x['image']}.jpg"
        im, _, _ = await f.image(url, KEEP)
        taken = epic_time(x)
        c = x.get("centroid_coordinates") or (x.get("coords") or {}).get("centroid_coordinates") or {}
        lat, lon = float(c.get("lat", 0)), float(c.get("lon", 0))
        words, short = facing(lon, lat)
        dist = distances(x)
        hhmm = dt.datetime.fromtimestamp(taken, dt.timezone.utc).strftime("%H:%M")
        subs = [_when(taken), f"CENTRED ON {latlon(lat, lon)}"]
        if "earth_km" in dist:
            subs.append(f"{_mkm(dist['earth_km'])} FROM EARTH")
        if "sun_km" in dist:
            subs.append(f"{_mkm(dist['sun_km'])} FROM THE SUN")
        body = ("The sunlit side of the Earth from NASA's EPIC camera on DSCOVR, near the L1 point between the "
                "Earth and the Sun. Swipe to watch it turn through the day.")
        if kind == "enhanced":
            body += " This enhanced view has the haze taken out so land and sea stand out."
        crop = disc_crop(im)
        label = "EPIC" if kind == "natural" else "EPIC+"
        return Shot(im, url, f"{label} {hhmm}, {short}", words, taken=taken, style="D",
                    stale_after=5 * 86400, title=words, subs=subs, body=body,
                    credit="NASA EPIC TEAM, NOAA DSCOVR", crop=crop, max_crop=0)

    # ---- GOES ------------------------------------------------------------------------------------------
    async def _goes(self, f: Fetcher, g: Group, v: View):
        im, _, meta = await f.image(v.url, 540)
        taken = int(meta.get("last_modified") or 0) or None
        sat = "GOES-19, GOES-EAST" if g.key == "east" else "GOES-18, GOES-WEST"
        subs = [sat, "GEOCOLOR: TRUE COLOR BY DAY,", "CITY LIGHTS AND CLOUDS AT NIGHT"]
        if taken:
            subs.append(f"POSTED {_when(taken)}")
        body = (v.about + " The picture is posted a few minutes after the scan, and its age counts from then.")
        return Shot(im, f"{v.url}#{meta.get('etag') or meta.get('last_modified')}", v.name,
                    "GOES-EAST" if g.key == "east" else "GOES-WEST", taken=taken, style="A", stale_after=3600,
                    title=v.title, subs=subs, body=body, credit="NOAA/NESDIS/STAR, GEOCOLOR BY CIRA",
                    max_crop=v.max_crop)

    # ---- Himawari --------------------------------------------------------------------------------------
    async def _himawari(self, f: Fetcher, v: View):
        area = v.url
        page, _ = await f.get(f"{JMA}/sat_img.php", 540, area="fd_")
        frames = himawari_frames(page.decode("utf-8", "replace"))
        if not frames:
            return None
        newest_t = frames[0][1]
        chosen = first = None
        for hhmm, t in frames:
            if newest_t - t > 14 * 3600:
                break
            if first is not None and (first[2] - t) % 3600:   # in the dark: step back an hour at a time
                continue
            # Older frames don't change for the rest of the day; the newest is checked every 10 minutes.
            im, _, meta = await f.image(f"{JMA}/img/{area}/{area}_trm_{hhmm}.jpg",
                                        540 if first is None else 6 * 3600)
            lm = int(meta.get("last_modified") or 0)
            if lm and abs(lm - t) > 6 * 3600:    # yesterday's file under the same name: not posted yet
                continue
            if first is None:
                first = (im, hhmm, t)
            if area == "fd_" or dark_share(im) < 0.3:
                chosen = (im, hhmm, t)
                break
        chosen = chosen or first
        if chosen is None:
            return None
        im, hhmm, t = chosen
        night = chosen[2] != first[2]
        subs = ["HIMAWARI-9, JMA", "TRUE COLOR, DAYLIGHT ONLY", f"TAKEN {_when(t)}"]
        body = v.about
        if night:
            body += " It is dark there now, so this is the last daylight view."
        return Shot(im, f"{area}-{hhmm}-{t}", v.name, "HIMAWARI", taken=t, style="A",
                    stale_after=15 * 3600 if area != "fd_" else 3600, title=v.title, subs=subs, body=body,
                    credit="SOURCE: JAPAN METEOROLOGICAL AGENCY WEBSITE", max_crop=v.max_crop)


def main():
    picrelay.run_main(BlueMarble())


if __name__ == "__main__":
    main()
