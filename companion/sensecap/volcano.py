"""Feeds the Volcano firmware (volcano.yaml): the reported status of five volcanoes and the world's active ones.

Sources (all free, no key):
  USGS Volcano Hazards Program   HANS public API (volcanoes.usgs.gov/hans-public/api): alert level and aviation
                        colour code for every monitored US volcano, and the newest notice (the observatory's
                        own summary). US Government, public domain. Kilauea (HVO), Mount St. Helens (CVO).
  Smithsonian GVP / USGS         Weekly Volcanic Activity Report RSS (volcano.si.edu): the volcanoes with new or
                        continuing eruptive activity or unrest in the report week, with positions. Used for Etna,
                        Reykjanes and the world map; only the volcano name, category, position and a few words
                        of each summary are used, credited to the Global Volcanism Program.
  USGS earthquake catalog        FDSN event service: earthquakes within 15-20 km of each volcano, 30 days.
  INGV                           FDSN event service (webservices.ingv.it, CC BY 4.0): earthquakes near Etna.
  Open-Meteo            weather and wind at each volcano (CC BY 4.0).  Sun and moon: computed here.
What is reported and what is not: alert level and colour code are the observatory's (US volcanoes only). Etna and
Reykjanes have no feed of an alert level here: they show whether the Smithsonian weekly report lists them
(eruptive activity, unrest, or not listed), which is up to a week old and is not a live eruption detector.
Whether a US volcano is erupting, paused or quiet is read from the wording of the observatory's summary.
Earthquake counts are catalogued events: complete to small magnitudes at Kilauea, St. Helens and Etna (INGV),
but only about magnitude 2.5 and up for Iceland in the USGS catalog (the Icelandic Met Office's own list has no
open API that answered). SO2 and ash notes are picked out of the notice text when it gives them. The year of the
last eruption is baked in below for when no report says more, and is replaced once this feed has seen an
eruption reported. No VAAC advisories are read. The drawing follows the status: it is not a webcam.

Each message to the `set_volcano` action is tab-separated lines (metric, empty field = missing):
  sky  unix_time moon_phase report_week us_elevated weekly_count
  wv   k name lat lon code(G Y O R USGS colour; E eruptive, U unrest in the weekly report)
  vo   id name kind lat lon sun_el sun_az moon_el moon_az month now_min temp_c wind_ms wdir cloud wcode snow(0/1)
       level(0-3) erupt(0 no, 1 erupting, 2 paused) alert colour src(U usgs, G weekly report, N not listed)
       quakes_24h quake_src last_text gas_text place
  u1 / u2 / u3   id text        the newest update, cut into lines
  hi   id k text                history lines
  qd   id v,v,...               earthquakes per day, 30 days, oldest first
  al   id digits                the level (0-3, - unknown) on each of those days, as this feed saw it
One message carries the sky and wv lines, then one message per volcano.

Run: uv run python -m sensecap.volcano [--host sensecap-volcano.local] [--print] [--once]
     uv run python -m sensecap.volcano --make-map   (prints the land mask for firmware/volcano_map.h)
"""
import argparse
import asyncio
import html
import json
import logging
import re
import time
from datetime import datetime, timedelta, timezone
from zoneinfo import ZoneInfo

import httpx

from . import LOGS
from .buoys import moon_pos, sun_pos
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.volcano")

UA = {"User-Agent": "sensecap-volcano/0.1"}
HANS = "https://volcanoes.usgs.gov/hans-public/api/"
GVP = "https://volcano.si.edu/news/WeeklyVolcanoRSS.xml"
USGS_EQ = "https://earthquake.usgs.gov/fdsnws/event/1/query"
INGV_EQ = "https://webservices.ingv.it/fdsnws/event/1/query"
METEO = "https://api.open-meteo.com/v1/forecast"
CACHE = LOGS / "volcano_cache.json"
STATUS_EVERY, QUAKE_EVERY, METEO_EVERY, SEND_EVERY = 900.0, 1800.0, 900.0, 60.0
LEVEL = {"GREEN": 0, "YELLOW": 1, "ORANGE": 2, "RED": 3, "NORMAL": 0, "ADVISORY": 1, "WATCH": 2, "WARNING": 3}

# id, name, kind, lat, lon, time zone, USGS number (or None), weekly-report name, quake source, radius km, place,
# last eruption as known when this was written, history lines
VOLCANOES = [
    ("kilauea", "KILAUEA", "K", 19.421, -155.287, "Pacific/Honolulu", "332010", "Kilauea", "USGS", 15, "HAWAII",
     "2025", ["1790 EXPLOSIVE ERUPTION AT THE SUMMIT", "1983-2018 PU'U'O'O, 35 YEARS OF LAVA",
              "2018 LOWER RIFT FLOWS, CALDERA COLLAPSE", "2024 ON: SUMMIT FOUNTAIN EPISODES"]),
    ("sthelens", "MOUNT ST. HELENS", "H", 46.20, -122.18, "America/Los_Angeles", "321050", "St. Helens", "USGS", 12,
     "WASHINGTON", "2008", ["1980 MAY 18 COLLAPSE AND LATERAL BLAST", "1980-1986 LAVA DOME GROWS IN THE CRATER",
                            "2004-2008 A SECOND DOME, WITH STEAM AND ASH", "CRATER GLACIER NOW WRAPS BOTH DOMES"]),
    ("etna", "ETNA", "E", 37.751, 14.993, "Europe/Rome", None, "Etna", "INGV", 20, "SICILY",
     "2025", ["1669 FLANK ERUPTION REACHES CATANIA", "2001-2003 FLANK ERUPTIONS, ASH ON THE CITY",
              "2021 FIFTY LAVA FOUNTAINS IN A YEAR", "SUMMIT CRATERS: FREQUENT STROMBOLIAN ACTIVITY"]),
    ("reykjanes", "REYKJANES", "R", 63.88, -22.42, "Atlantic/Reykjavik", None, "Reykjanes", "USGS", 20, "ICELAND",
     "2025", ["QUIET FOR ABOUT 800 YEARS BEFORE 2021", "2021-2023 FAGRADALSFJALL ERUPTIONS",
              "2023 GRINDAVIK EVACUATED AS A DIKE FORMS", "2023 ON: SUNDHNUKUR FISSURE ERUPTIONS"]),
]


def strip_html(s: str) -> str:
    return re.sub(r"\s+", " ", html.unescape(re.sub(r"<[^>]+>", " ", s or ""))).strip()


def wrap(text: str, width: int, lines: int) -> list[str]:
    out, cur = [], ""
    for w in text.split():
        if len(cur) + len(w) + (1 if cur else 0) <= width:
            cur += (" " if cur else "") + w
        else:
            out.append(cur)
            cur = w
            if len(out) == lines:
                break
    if len(out) < lines and cur:
        out.append(cur)
    return (out + [""] * lines)[:lines]


def read_wording(text: str) -> int:
    """0 not erupting, 1 erupting, 2 paused: from the observatory's own summary."""
    t = text.lower()
    if re.search(r"\bpaused\b|\bpause\b|has ended|is over|no longer erupting|not erupting|no eruptive activity", t):
        return 2 if re.search(r"paused|pause", t) else 0
    if re.search(r"is erupting|eruption (is )?(continues|ongoing|continuing|in progress)|fountaining (is|continues)|"
                 r"lava (is )?(erupting|flowing)|erupt(ion|ing) (began|started|resumed)|continues to erupt|"
                 r"eruption continues|ongoing eruption", t):
        return 1
    return 0


def gas_note(text: str) -> str:
    if re.search(r"resuspended ash", text, flags=re.I):
        return "OLD ASH LIFTED BY WIND"
    m = re.search(r"([\d,]{3,})\s*(?:tonnes|t)\s*(?:per|/)\s*d(?:ay)?", text, flags=re.I)
    if m and re.search(r"SO2|sulfur dioxide", text, flags=re.I):
        return f"SO2 {m.group(1)} T/DAY"
    m = re.search(r"ash (?:plumes?|emissions?|clouds?)[^.]{0,90}?(\d+(?:\.\d+)?)\s*km", text, flags=re.I)
    if m:
        return f"ASH PLUME TO {m.group(1)} KM"
    if re.search(r"\bashfall\b|\bash plume|\bash emission", text, flags=re.I):
        return "ASH REPORTED"
    if re.search(r"SO2|sulfur dioxide|degassing|gas plume|gas emission", text, flags=re.I):
        return "GAS EMISSIONS REPORTED"
    return ""


def parse_gvp(xml: str) -> tuple[list[dict], str]:
    items = []
    week = ""
    for it in re.findall(r"<item>(.*?)</item>", xml, flags=re.S):
        t = re.search(r"<title>(.*?)</title>", it, flags=re.S)
        d = re.search(r"<description>(.*?)</description>", it, flags=re.S)
        g = re.search(r"<georss:point>\s*([-\d.]+)\s+([-\d.]+)", it)
        if not t:
            continue
        title = html.unescape(t.group(1)).strip()
        m = re.match(r"(.+?) \((.+?)\) - Report for (.+?) - (.+)$", title)
        if not m:
            continue
        cat = m.group(4).lower()
        week = week or re.sub(r"\s+\d{4}$", "", m.group(3)).replace(" November", " NOV").upper()
        items.append({"name": m.group(1).strip(), "country": m.group(2), "week": m.group(3),
                      "code": "E" if "erupt" in cat else "U", "new": cat.startswith("new"),
                      "lat": float(g.group(1)) if g else None, "lon": float(g.group(2)) if g else None,
                      "text": strip_html(html.unescape(d.group(1)) if d else "")[:900]})
    week = re.sub(r"(JANUARY|FEBRUARY|MARCH|APRIL|JUNE|JULY|AUGUST|SEPTEMBER|OCTOBER|NOVEMBER|DECEMBER)",
                  lambda m: m.group(1)[:3], week)
    return items, week


class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.usgs: dict[str, dict] = {}          # vnum -> {name, alert, color, sent, synopsis, summary}
        self.elevated: list[dict] = []
        self.coords: dict[str, list] = {}        # vnum -> [lat, lon]
        self.gvp: list[dict] = []
        self.week = ""
        self.quakes: dict[str, list] = {}        # id -> [unix times], 30 days
        self.meteo: dict[str, dict] = {}
        self.levels: dict[str, dict[str, int]] = {}     # id -> iso date -> level seen
        self.last_seen: dict[str, str] = {}             # id -> date an eruption was last reported
        self.status_at = self.quake_at = self.meteo_at = 0.0
        try:
            c = json.loads(CACHE.read_text(encoding="utf-8"))
            self.usgs, self.elevated, self.coords = c.get("usgs", {}), c.get("elevated", []), c.get("coords", {})
            self.gvp, self.week, self.quakes = c.get("gvp", []), c.get("week", ""), c.get("quakes", {})
            self.meteo, self.levels, self.last_seen = c.get("meteo", {}), c.get("levels", {}), c.get("last_seen", {})
        except (OSError, ValueError):
            pass

    async def _get(self, url: str, params: dict | None = None, timeout: float = 40):
        r = await self.http.get(url, params=params, headers=UA, timeout=timeout, follow_redirects=True)
        r.raise_for_status()
        return r

    def most_active(self) -> tuple | None:
        """The US volcano at the highest alert that is not already on the list, else the first new eruption in
        the weekly report."""
        fixed = {v[6] for v in VOLCANOES if v[6]}
        names = {v[7].lower() for v in VOLCANOES}
        cand = [e for e in self.elevated if e["vnum"] not in fixed and e["vnum"] in self.coords]
        if cand:
            e = max(cand, key=lambda e: (LEVEL.get(e["color"], 0), e.get("sent", 0)))
            lat, lon = self.coords[e["vnum"]]
            return ("active", clean(e["name"], 20).upper(), "A", lat, lon, "UTC", e["vnum"], e["name"], "USGS", 20,
                    "MOST ACTIVE US", "", [])
        new = [g for g in self.gvp if g["code"] == "E" and g["lat"] is not None and g["name"].lower() not in names]
        if new:
            g = sorted(new, key=lambda g: not g["new"])[0]
            return ("active", clean(g["name"], 20).upper(), "A", g["lat"], g["lon"], "UTC", None, g["name"], "USGS", 30,
                    clean(g["country"], 16).upper(), "", [])
        return None

    def places(self) -> list[tuple]:
        a = self.most_active()
        return VOLCANOES + ([a] if a else [])

    async def poll(self, force=False):
        now = time.time()
        changed = False
        if force or now - self.status_at >= STATUS_EVERY:
            self.status_at = now
            try:
                mon = (await self._get(HANS + "volcano/getMonitoredVolcanoes")).json()
                ele = (await self._get(HANS + "volcano/getElevatedVolcanoes")).json()
                self.elevated = [{"name": e["volcano_name"], "vnum": e["vnum"], "color": e["color_code"],
                                  "alert": e["alert_level"], "sent": e.get("sent_unixtime", 0)} for e in ele]
                for e in self.elevated:
                    if e["vnum"] not in self.coords:
                        v = (await self._get(HANS + "volcano/getVolcano/" + e["vnum"])).json()
                        self.coords[e["vnum"]] = [v["latitude"], v["longitude"]]
                want = {v[6] for v in self.places() if v[6]}
                for m in mon:
                    if m["vnum"] not in want:
                        continue
                    old = self.usgs.get(m["vnum"]) or {}
                    rec = {"name": m["volcano_name"], "alert": m["alert_level"], "color": m["color_code"],
                           "sent": m.get("sent_unixtime", 0), "synopsis": old.get("synopsis", ""), "summary": old.get("summary", ""),
                           "notice": m.get("notice_identifier")}
                    if rec["notice"] != old.get("notice") or not old.get("synopsis"):
                        n = (await self._get(m["notice_data"])).json()
                        for sec in n.get("notice_sections") or []:
                            if str(sec.get("vnum")) == m["vnum"]:
                                syn = strip_html(sec.get("synopsis") or "")
                                rec["synopsis"] = re.sub(r"^.{0,40}?(GREEN|YELLOW|ORANGE|RED)/\w+\s*-\s*", "", syn)
                                rec["summary"] = strip_html(sec.get("summary") or "")[:3000]
                    self.usgs[m["vnum"]] = rec
                changed = True
                log.info("USGS: %d elevated; %s", len(self.elevated),
                         ", ".join(f"{r['name']} {r['color']}" for r in self.usgs.values()))
            except Exception as exc:
                log.warning("USGS volcano API failed: %s", exc)
            try:
                self.gvp, self.week = parse_gvp((await self._get(GVP)).content.decode("latin-1"))
                changed = True
                log.info("weekly report %s: %d volcanoes", self.week, len(self.gvp))
            except Exception as exc:
                log.warning("weekly report failed: %s", exc)
        if force or now - self.quake_at >= QUAKE_EVERY:
            self.quake_at = now
            start = (datetime.now(timezone.utc) - timedelta(days=30)).strftime("%Y-%m-%dT%H:%M:%S")
            for v in self.places():
                url, p = (INGV_EQ, {"lat": v[3], "lon": v[4]}) if v[8] == "INGV" else (USGS_EQ, {"latitude": v[3], "longitude": v[4]})
                try:
                    r = await self.http.get(url, params=p | {"maxradiuskm": v[9], "starttime": start, "format": "text"},
                                            headers=UA, timeout=60)
                    times = []
                    if r.status_code == 200:
                        for line in r.text.splitlines():
                            f = line.split("|")
                            if len(f) > 2 and not line.startswith("#"):
                                try:
                                    times.append(datetime.fromisoformat(f[1][:19]).replace(tzinfo=timezone.utc).timestamp())
                                except ValueError:
                                    pass
                    elif r.status_code != 204:
                        r.raise_for_status()
                    self.quakes[v[0]] = times
                    changed = True
                except Exception as exc:
                    log.warning("earthquakes near %s failed: %s", v[0], exc)
        if force or now - self.meteo_at >= METEO_EVERY:
            self.meteo_at = now
            places = self.places()
            try:
                r = await self._get(METEO, {
                    "latitude": ",".join(str(p[3]) for p in places), "longitude": ",".join(str(p[4]) for p in places),
                    "wind_speed_unit": "ms", "timezone": "UTC",
                    "current": "temperature_2m,wind_speed_10m,wind_direction_10m,cloud_cover,weather_code,snow_depth"})
                j = r.json()
                for p, loc in zip(places, j if isinstance(j, list) else [j]):
                    self.meteo[p[0]] = dict(loc.get("current") or {}, lat=p[3])
                changed = True
            except Exception as exc:
                log.warning("Open-Meteo failed: %s", exc)
        if changed:
            self.save()

    def save(self):
        try:
            LOGS.mkdir(exist_ok=True)
            CACHE.write_text(json.dumps({"usgs": self.usgs, "elevated": self.elevated, "coords": self.coords, "gvp": self.gvp,
                                         "week": self.week, "quakes": self.quakes, "meteo": self.meteo,
                                         "levels": self.levels, "last_seen": self.last_seen}), encoding="utf-8")
        except OSError:
            pass


def f(v, nd=1):
    if v is None:
        return ""
    if isinstance(v, str):
        return v
    return f"{v:.{nd}f}"


def build(feed: Feed) -> tuple[list[str], list[dict]]:
    now = time.time()
    _, _, phase = moon_pos(now, VOLCANOES[0][3], VOLCANOES[0][4])
    head = [f"sky\t{int(now)}\t{phase:.3f}\t{feed.week}\t{len(feed.elevated)}\t{len(feed.gvp)}"]
    dots = [(e["name"], *feed.coords[e["vnum"]], e["color"][:1]) for e in feed.elevated if e["vnum"] in feed.coords]
    seen = {d[0].lower().split()[0] for d in dots}
    dots += [(g["name"], g["lat"], g["lon"], g["code"]) for g in feed.gvp
             if g["lat"] is not None and g["name"].lower().split()[0] not in seen]
    for k, (name, lat, lon, code) in enumerate(dots[:40]):
        head.append(f"wv\t{k}\t{clean(name, 18).upper()}\t{lat:.2f}\t{lon:.2f}\t{code}")
    msgs, recs = ["\n".join(head)], []
    today = datetime.now(timezone.utc).date()
    dirty = False
    for vid, name, kind, lat, lon, tz, vnum, gname, qsrc, radius, place, last_year, hist in feed.places():
        local = datetime.fromtimestamp(now, ZoneInfo(tz))
        u = feed.usgs.get(vnum) if vnum else None
        g = next((x for x in feed.gvp if x["name"].lower() == gname.lower()), None)
        level, erupt, alert, colour, src, update, gas = 0, 0, "", "", "N", "", ""
        if u:
            level, alert, colour, src = LEVEL.get(u["color"], 0), u["alert"], u["color"], "U"
            update = u.get("synopsis") or ""
            erupt = read_wording(update)
            gas = gas_note(update) if "resuspended" in update.lower() else gas_note(u.get("summary") or "") or gas_note(update)
            if erupt == 1:
                level = max(level, 2)
        elif g:
            src, update = "G", g["text"]
            level, erupt = (2, 1) if g["code"] == "E" else (1, 0)
            gas = gas_note(g["text"])
        if erupt == 1 and feed.last_seen.get(vid) != today.isoformat():
            feed.last_seen[vid] = today.isoformat()
            dirty = True
        if feed.levels.setdefault(vid, {}).get(today.isoformat()) != level:
            feed.levels[vid][today.isoformat()] = level
            dirty = True
        if erupt == 1:
            last = "ERUPTING" if src == "U" else "ERUPTIVE ACTIVITY"
        elif erupt == 2:
            ep = re.search(r"episode (\d+)", update, flags=re.I)
            last = "ERUPTION PAUSED" + (f" EP {ep.group(1)}" if ep else "")
        elif vid in feed.last_seen:
            d = datetime.fromisoformat(feed.last_seen[vid])
            last = f"LAST REPORTED {d.strftime('%b').upper()} {d.day} {d.year}"
        else:
            last = f"LAST ERUPTION {last_year}" if last_year else ""
        times = feed.quakes.get(vid)
        q24 = sum(1 for t in times if now - t <= 86400) if times is not None else None
        daily = [sum(1 for t in times if (29 - k) * 86400 <= now - t < (30 - k) * 86400) for k in range(30)] if times is not None else []
        qlabel = "USGS M2.5+" if kind == "R" or (kind == "A" and not vnum) else qsrc
        lv = feed.levels.get(vid, {})
        al = "".join(str(lv.get((today - timedelta(days=29 - k)).isoformat(), "-")) for k in range(30))
        m = feed.meteo.get(vid) or {}
        if abs(m.get("lat", lat) - lat) > 0.05:
            m = {}
        snow = 1 if (m.get("snow_depth") or 0) > 0.05 or (m.get("temperature_2m") is not None and m["temperature_2m"] < -3) else 0
        sel, saz = sun_pos(now, lat, lon)
        mel, maz, _ = moon_pos(now, lat, lon)
        if tz == "UTC":
            local = datetime.fromtimestamp(now + lon / 15 * 3600, timezone.utc)      # the sun's own time, near enough
        vals = [vid, name, kind, f(lat, 2), f(lon, 2), f(sel, 2), f(saz, 1), f(mel, 2), f(maz, 1), str(local.month),
                str(local.hour * 60 + local.minute), f(m.get("temperature_2m")), f(m.get("wind_speed_10m")),
                f(m.get("wind_direction_10m"), 0), f(m.get("cloud_cover"), 0), f(m.get("weather_code"), 0), str(snow),
                str(level), str(erupt), alert, colour, src, f(q24, 0), qlabel, last, gas, place]
        lines = ["vo\t" + "\t".join(vals)]
        up = clean(update, 400).upper()
        if not up:
            up = "NOT IN THIS WEEK'S REPORT" if src == "N" else ""
        lines += [f"u{i + 1}\t{vid}\t{t}" for i, t in enumerate(wrap(up, 39, 3))]
        if src == "G":
            hist = hist[:3] + [f"IN THE WEEKLY REPORT {feed.week}"]
        lines += [f"hi\t{vid}\t{k}\t{h}" for k, h in enumerate(hist[:4])]
        lines.append(f"qd\t{vid}\t{','.join(str(v) for v in daily)}")
        lines.append(f"al\t{vid}\t{al}")
        msgs.append("\n".join(lines))
        recs.append({"id": vid, "level": level, "erupt": erupt, "q24": q24})
    if dirty:
        feed.save()
    return msgs, recs


def make_map():
    """Prints the world land mask for firmware/volcano_map.h."""
    from .vistamap import land_mask
    land_mask("VOLCANO_LAND", ["World land mask for the Volcano map: Natural Earth 1:110m land (public domain), 240 x 110,",
                               "longitude -180..180, latitude 78..-60, one bit per pixel, rows top to bottom.",
                               "Made by: python -m sensecap.volcano --make-map"], 240, 110, 78.0, -60.0)


async def run(args):
    screen = None if args.print else Screen(args.host, "set_volcano", "sensecap-volcano")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        await feed.poll(force=True)
        if "active" not in feed.quakes and feed.most_active():
            await feed.poll(force=True)      # the most active volcano is only known after the first status poll
        last_sent = 0.0
        while True:
            await feed.poll()
            if time.time() - last_sent >= SEND_EVERY:
                msgs, recs = build(feed)
                if screen:
                    ok = True
                    for m in msgs:
                        ok = ok and await screen.send(m)
                    if ok:
                        last_sent = time.time()
                        log.info("sent %d volcanoes", len(recs))
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print("\n====\n".join(msgs))
                    last_sent = time.time()
                    if args.once:
                        return
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-volcano.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="print the land mask for firmware/volcano_map.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("volcano", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
