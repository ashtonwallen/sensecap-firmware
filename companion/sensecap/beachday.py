"""Feeds the Beach Day firmware (beachday.yaml): five beaches right now, and how good a beach day it is.

Beaches: Old Orchard Beach, Higgins Beach, Ogunquit (Maine), Hampton Beach (New Hampshire), Waikiki (Hawaii).

Sources (all free, no key):
  NOAA CO-OPS      https://api.tidesandcurrents.noaa.gov/api/prod/datagetter  high/low tide predictions for the
                   nearest station (Old Orchard Beach 8418557, Richmond Island 8417177, Wells 8419317, Hampton
                   Harbor 8429489, Honolulu 1612340). US Government, public domain. The curve between highs and
                   lows is a cosine fit made here. Not for navigation.
  NDBC realtime2   https://www.ndbc.noaa.gov/data/realtime2  wave height, period and water temperature from the
                   nearest buoy (44007 Portland, 44098 Jeffreys Ledge, 51211 Pearl Harbor entrance). Public domain.
  NWS              https://api.weather.gov/products/types/SRF/locations/GYX  the Surf Zone Forecast for the Maine
                   and New Hampshire coast: rip current risk for today (issued in the beach season only). Public
                   domain. When there is no current product, or for Waikiki, the risk is estimated here from wave
                   height and period and marked EST.
  Open-Meteo       https://api.open-meteo.com (weather, UV, visibility, snow depth, today's hours) and
                   https://marine-api.open-meteo.com (modelled waves and sea temperature when the buoy is silent).
                   CC BY 4.0, non-commercial use.
  Sun and moon     computed here (buoys.py formulas).
The Ferris wheel and the fireworks follow the usual summer schedule (wheel: Palace Playland season, noon to 10 PM;
fireworks: Old Orchard Beach Thursdays about 9:45 PM late June to Labor Day, Hampton Beach Wednesdays about
9:30 PM, both on July 4). They are a calendar, not a live feed.

Beach day score (0-10): feels-like temperature, then sky, rain, wind, fog, daylight, warm water, rip risk.
Crowd (0-100): score, hour, weekend, season.

Each message to the `set_beachday` action is tab-separated lines (metric, empty field = missing):
  sky  unix_time moon_phase(0 new .5 full)
  b    id name kind(O H G N W) lat lon now_min dow(0 Mon) month day atmp feels wtmp wtsrc(B buoy, M model)
       cloud_pct wcode wspd gst wdir precip_mm vis_m uv snow_cm wvht wper wvsrc(B/M) swell_m swell_s
       tide_m rate_m_per_h next1(H/L) next1_min next1_m next2 next2_min next2_m low_all_m high_all_m
       rip(L/M/H) rip_src(NWS/EST) score crowd wheel(0 still, 1 turning, 2 turning and lit) fireworks(0/1)
       sun_el sun_az moon_el moon_az sunrise_min sunset_min
  hs   id s,s,...      beach score x10 for each hour of today, from local midnight (24)
  ht   id step_min cm,cm,...   tide curve from local midnight
One message carries the sky line, then one message per beach (b + hs + ht).

Run: uv run python -m sensecap.beachday [--host sensecap-beachday.local] [--print] [--once]
"""
import argparse
import asyncio
import json
import logging
import math
import re
import time
from datetime import date, datetime, timedelta, timezone
from zoneinfo import ZoneInfo

import httpx

from . import LOGS
from .buoys import moon_pos, read_station, sun_pos
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.beachday")

UA = {"User-Agent": "sensecap-beachday/0.1"}
COOPS = "https://api.tidesandcurrents.noaa.gov/api/prod/datagetter"
NDBC = "https://www.ndbc.noaa.gov/data/realtime2"
METEO = "https://api.open-meteo.com/v1/forecast"
MARINE = "https://marine-api.open-meteo.com/v1/marine"
SRF = "https://api.weather.gov/products/types/SRF/locations/GYX"
CACHE = LOGS / "beachday_cache.json"
TIDE_EVERY, BUOY_EVERY, METEO_EVERY, SRF_EVERY, SEND_EVERY = 12 * 3600.0, 900.0, 900.0, 1800.0, 60.0
STEP = 15

# id, name, kind, lat, lon, time zone, tide station, buoy, NWS zone
BEACHES = [
    ("oob", "OLD ORCHARD BEACH", "O", 43.513, -70.372, "America/New_York", "8418557", "44007", "MEZ023"),
    ("hig", "HIGGINS BEACH", "H", 43.561, -70.276, "America/New_York", "8417177", "44007", "MEZ024"),
    ("ogt", "OGUNQUIT BEACH", "G", 43.252, -70.592, "America/New_York", "8419317", "44007", "MEZ023"),
    ("ham", "HAMPTON BEACH", "N", 42.908, -70.811, "America/New_York", "8429489", "44098", "NHZ014"),
    ("wai", "WAIKIKI", "W", 21.275, -157.827, "Pacific/Honolulu", "1612340", "51211", ""),
]


def num(v):
    try:
        v = float(v)
    except (TypeError, ValueError):
        return None
    return None if math.isnan(v) else v


def f(v, nd=1):
    if v is None:
        return ""
    s = f"{v:.{nd}f}"
    return s.rstrip("0").rstrip(".") if "." in s else s


def day_start(tz: str, now: float) -> float:
    d = datetime.fromtimestamp(now, ZoneInfo(tz))
    return d.replace(hour=0, minute=0, second=0, microsecond=0).timestamp()


# ---- tide from highs and lows -------------------------------------------------------------------------
def tide_at(hilo: list, t: float):
    """Height (m) and rate (m/h) at t from [(time, height, 'H'/'L')...] by a cosine between neighbours."""
    for (t0, h0, _), (t1, h1, _) in zip(hilo, hilo[1:]):
        if t0 <= t <= t1:
            x = (t - t0) / (t1 - t0)
            h = h0 + (h1 - h0) * (1 - math.cos(math.pi * x)) / 2
            rate = (h1 - h0) * math.pi / 2 * math.sin(math.pi * x) / (t1 - t0) * 3600
            return h, rate
    return None, None


# ---- NWS Surf Zone Forecast ----------------------------------------------------------------------------
def zone_listed(header: str, zone: str) -> bool:
    """True when a UGC header such as 'MEZ023-024-NHZ014-282300-' covers the zone."""
    state, want = zone[:3], int(zone[3:])
    cur = None
    for part in header.replace("\n", "").split("-"):
        m = re.match(r"^([A-Z]{2}Z)?(\d{3})(?:>(\d{3}))?$", part.strip())
        if not m:
            continue
        cur = m.group(1) or cur
        lo, hi = int(m.group(2)), int(m.group(3) or m.group(2))
        if cur == state and lo <= want <= hi:
            return True
    return False


def parse_srf(text: str, zone: str) -> dict:
    """Today's rip current risk (L/M/H; the worst of the listed shores), surf and water text for one zone."""
    out: dict = {}
    for block in re.split(r"\n\$\$", text):
        m = re.search(r"^((?:[A-Z]{2}Z\d{3}[-0-9>A-Z\n]*?)\d{6}-)\s*$", block, re.M)
        if not m or not zone_listed(m.group(1), zone):
            continue
        parts = re.split(r"^\.([A-Z][A-Z ]+)\.\.\.", block[m.end():], flags=re.M)
        if len(parts) < 3:
            continue
        out["period"] = parts[1].strip()
        body = parts[2]
        rip = re.search(r"Rip Current Risk\*?\.{2,}(.*?)(?=^\S)", body + "\nX", re.S | re.M)
        if rip:
            levels = re.findall(r"\b(Low|Moderate|High)\b", rip.group(1), re.I)
            if levels:
                out["rip"] = max((lv[0].upper() for lv in levels), key="LMH".index)
        surf = re.search(r"Surf Height\.{2,}(.*?)(?=^\S)", body + "\nX", re.S | re.M)
        if surf:
            ft = [float(x) for x in re.findall(r"(\d+(?:\.\d+)?)", surf.group(1))]
            if ft:
                out["surf_ft"] = max(ft)
        break
    return out


def rip_estimate(wvht, wper) -> str:
    """No forecast: a rough guess from breaking-wave energy (height and period)."""
    if wvht is None:
        return "L"
    p = wper or 7
    if wvht >= 1.5 or (wvht >= 1.0 and p >= 10):
        return "H"
    if wvht >= 0.8 or (wvht >= 0.5 and p >= 9):
        return "M"
    return "L"


# ---- score ------------------------------------------------------------------------------------------------
def lerp_table(x, table):
    if x <= table[0][0]:
        return table[0][1]
    for (x0, y0), (x1, y1) in zip(table, table[1:]):
        if x <= x1:
            return y0 + (y1 - y0) * (x - x0) / (x1 - x0)
    return table[-1][1]


def beach_score(feels, cloud, wcode, wind, vis, is_day, wtmp=None, rip="L") -> float:
    if feels is None:
        return 0.0
    tf = feels * 1.8 + 32
    s = lerp_table(tf, [(20, 0), (40, 1), (50, 2), (60, 3.5), (68, 6), (75, 8.5), (80, 10), (88, 10), (95, 8), (104, 5)])
    wcode = wcode or 0
    s *= 1 - 0.25 * (cloud or 0) / 100
    if wcode >= 95:
        s *= 0.1
    elif wcode >= 51:
        s *= 0.35
    elif wcode in (45, 48) or (vis is not None and vis < 1000):
        s *= 0.6
    s *= lerp_table(wind or 0, [(5, 1), (10, 0.7), (16, 0.35)])
    if not is_day:
        s *= 0.35
    if wtmp is not None and wtmp >= 18:
        s += 0.5
    if rip == "H" and s > 3:
        s -= 1
    return max(0.0, min(10.0, s))


def crowd(score, hour, dow, month, day) -> float:
    tod = lerp_table(hour, [(5, 0), (8, 0.15), (11, 1), (15.5, 1), (19, 0.3), (21.5, 0.05), (23, 0)])
    week = 1.0 if dow >= 5 or (month, day) == (7, 4) else 0.7
    season = {6: 0.7, 7: 1.0, 8: 1.0, 9: 0.6, 5: 0.35, 10: 0.3}.get(month, 0.12)
    return 100 * min(1.0, (score / 10) ** 1.5 * tod * week * season * 1.15)


def summer_calendar(kind: str, d: datetime, sun_el: float) -> tuple[int, int]:
    """Ferris wheel (0 still, 1 turning, 2 lit) and fireworks (0/1) from the usual schedule."""
    hour = d.hour + d.minute / 60
    y = d.year
    memorial = date(y, 5, 31)
    while memorial.weekday() != 0:
        memorial -= timedelta(days=1)
    labor = date(y, 9, 1)
    while labor.weekday() != 0:
        labor += timedelta(days=1)
    today = d.date()
    wheel = fw = 0
    if kind == "O":
        open_season = memorial - timedelta(days=2) <= today <= labor
        daily = date(y, 6, 15) <= today <= labor
        if open_season and (daily or today.weekday() >= 5) and 12 <= hour < 22:
            wheel = 2 if sun_el < -1 else 1
        if date(y, 6, 22) <= today <= labor and (today.weekday() == 3 or (today.month, today.day) == (7, 4)):
            fw = int(21.75 <= hour < 22.1)
    if kind == "N":
        if date(y, 6, 15) <= today <= labor and (today.weekday() == 2 or (today.month, today.day) == (7, 4)):
            fw = int(21.5 <= hour < 21.85)
    return wheel, fw


# ---- fetching ---------------------------------------------------------------------------------------------
class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.hilo: dict[str, list] = {}       # tide station -> [(t, m, kind)]
        self.buoy: dict[str, dict] = {}
        self.wx: dict[str, dict] = {}          # beach id -> open-meteo forecast json
        self.sea: dict[str, dict] = {}         # beach id -> open-meteo marine json
        self.srf = ""                          # newest product text
        self.srf_time = 0.0
        self.at = {"tide": 0.0, "buoy": 0.0, "wx": 0.0, "srf": 0.0}
        try:
            c = json.loads(CACHE.read_text(encoding="utf-8"))
            self.hilo = {k: [tuple(x) for x in v] for k, v in c.get("hilo", {}).items()}
            self.srf, self.srf_time = c.get("srf", ""), c.get("srf_time", 0.0)
        except (OSError, ValueError):
            pass

    def save(self):
        LOGS.mkdir(exist_ok=True)
        CACHE.write_text(json.dumps({"hilo": self.hilo, "srf": self.srf, "srf_time": self.srf_time}), encoding="utf-8")

    async def get(self, url, **params):
        r = await self.http.get(url, params=params or None, headers=UA, timeout=30)
        r.raise_for_status()
        return r

    async def poll_tides(self, now):
        begin = datetime.fromtimestamp(now - 2 * 86400, timezone.utc).strftime("%Y%m%d")
        for st in {b[6] for b in BEACHES}:
            try:
                r = await self.get(COOPS, product="predictions", application="sensecap", begin_date=begin,
                                   range=24 * 32, datum="MLLW", station=st, time_zone="gmt", units="metric",
                                   interval="hilo", format="json")
                rows = [(datetime.strptime(p["t"], "%Y-%m-%d %H:%M").replace(tzinfo=timezone.utc).timestamp(),
                         float(p["v"]), p["type"]) for p in r.json()["predictions"]]
                if len(rows) > 8:
                    self.hilo[st] = rows
            except Exception as exc:
                log.info("tides %s failed: %s", st, exc)

    async def poll_buoys(self, now):
        for bid in {b[7] for b in BEACHES}:
            try:
                txt = (await self.get(f"{NDBC}/{bid}.txt")).text
                self.buoy[bid] = read_station(txt, None, now)
            except Exception as exc:
                log.info("buoy %s failed: %s", bid, exc)

    async def poll_wx(self):
        lat = ",".join(str(b[3]) for b in BEACHES)
        lon = ",".join(str(b[4]) for b in BEACHES)
        try:
            r = await self.get(METEO, latitude=lat, longitude=lon, timezone="auto", wind_speed_unit="ms",
                               forecast_days=1,
                               current="temperature_2m,apparent_temperature,cloud_cover,weather_code,wind_speed_10m,"
                                       "wind_gusts_10m,wind_direction_10m,precipitation,visibility,uv_index,is_day,"
                                       "snow_depth",
                               hourly="apparent_temperature,cloud_cover,weather_code,wind_speed_10m,visibility,"
                                      "uv_index,is_day")
            for b, j in zip(BEACHES, r.json()):
                self.wx[b[0]] = j
        except Exception as exc:
            log.info("weather failed: %s", exc)
        try:
            r = await self.get(MARINE, latitude=lat, longitude=lon, timezone="auto", forecast_days=1,
                               current="wave_height,wave_period,swell_wave_height,swell_wave_period,"
                                       "sea_surface_temperature")
            for b, j in zip(BEACHES, r.json()):
                self.sea[b[0]] = j
        except Exception as exc:
            log.info("marine failed: %s", exc)

    async def poll_srf(self, now):
        try:
            items = (await self.get(SRF)).json().get("@graph", [])
            if items:
                p = (await self.get(f"https://api.weather.gov/products/{items[0]['id']}")).json()
                self.srf = p.get("productText", "")
                self.srf_time = datetime.fromisoformat(p["issuanceTime"]).timestamp()
            elif now - self.srf_time > 86400:
                self.srf = ""
        except Exception as exc:
            log.info("surf zone forecast failed: %s", exc)

    async def poll(self, force=False):
        now = time.time()
        changed = False
        for key, every, fn in (("tide", TIDE_EVERY, lambda: self.poll_tides(now)),
                               ("buoy", BUOY_EVERY, lambda: self.poll_buoys(now)),
                               ("wx", METEO_EVERY, self.poll_wx), ("srf", SRF_EVERY, lambda: self.poll_srf(now))):
            if force or now - self.at[key] >= every:
                self.at[key] = now
                await fn()
                changed = True
        if changed:
            self.save()


def sun_times(now: float, tz: str, lat: float, lon: float):
    """Sunrise and sunset as minutes after local midnight (None when the sun doesn't cross)."""
    t0 = day_start(tz, now)
    rise = sset = None
    prev = sun_pos(t0, lat, lon)[0]
    for m in range(4, 1444, 4):
        el = sun_pos(t0 + m * 60, lat, lon)[0]
        if prev < -0.83 <= el and rise is None:
            rise = m - 2
        if prev >= -0.83 > el:
            sset = m - 2
        prev = el
    return rise, sset


def build(feed: Feed) -> tuple[list[str], list[dict]]:
    now = time.time()
    msgs = [f"sky\t{now:.0f}\t{moon_pos(now, 43.5, -70.4)[2]:.3f}"]
    recs = []
    for bid, name, kind, lat, lon, tz, st, buoy, zone in BEACHES:
        d = datetime.fromtimestamp(now, ZoneInfo(tz))
        t0 = day_start(tz, now)
        cur = (feed.wx.get(bid) or {}).get("current", {})
        hourly = (feed.wx.get(bid) or {}).get("hourly", {})
        sea = (feed.sea.get(bid) or {}).get("current", {})
        bu = feed.buoy.get(buoy) or {}
        wtmp, wtsrc = bu.get("wtmp"), "B"
        if wtmp is None:
            wtmp, wtsrc = num(sea.get("sea_surface_temperature")), "M"
        wvht, wper, wvsrc = bu.get("wvht"), bu.get("dpd"), "B"
        if wvht is None:
            wvht, wper, wvsrc = num(sea.get("wave_height")), num(sea.get("wave_period")), "M"
        srf = parse_srf(feed.srf, zone) if (zone and feed.srf and now - feed.srf_time < 36 * 3600) else {}
        rip, rip_src = (srf["rip"], "NWS") if srf.get("rip") else (rip_estimate(wvht, wper), "EST")
        hilo = feed.hilo.get(st, [])
        tide, rate = tide_at(hilo, now)
        nxt = [(t, h, k) for t, h, k in hilo if t > now][:2]
        heights = [h for _, h, _ in hilo]
        sun_el, sun_az = sun_pos(now, lat, lon)
        moon_el, moon_az, _ = moon_pos(now, lat, lon)
        rise, sset = sun_times(now, tz, lat, lon)
        atmp, feels = num(cur.get("temperature_2m")), num(cur.get("apparent_temperature"))
        wcode, wspd, vis = num(cur.get("weather_code")), num(cur.get("wind_speed_10m")), num(cur.get("visibility"))
        score = beach_score(feels, num(cur.get("cloud_cover")), wcode, wspd, vis, sun_el > -4, wtmp, rip)
        people = crowd(score, d.hour + d.minute / 60, d.weekday(), d.month, d.day)
        if (wcode or 0) >= 95:
            people = 0
        wheel, fw = summer_calendar(kind, d, sun_el)
        snow = num(cur.get("snow_depth"))
        rec = dict(id=bid, name=name, kind=kind, score=round(score, 1), crowd=round(people), rip=rip + " " + rip_src,
                   tide=tide, wvht=wvht, wtmp=wtmp, atmp=atmp)
        recs.append(rec)
        fields = ["b", bid, name, kind, f(lat, 3), f(lon, 3), f((now - t0) / 60, 0), str(d.weekday()), str(d.month),
                  str(d.day), f(atmp), f(feels), f(wtmp), wtsrc, f(num(cur.get("cloud_cover")), 0), f(wcode, 0),
                  f(wspd), f(num(cur.get("wind_gusts_10m"))), f(num(cur.get("wind_direction_10m")), 0),
                  f(num(cur.get("precipitation")), 2), f(vis, 0), f(num(cur.get("uv_index"))),
                  f(None if snow is None else snow * 100, 0), f(wvht, 2), f(wper), wvsrc,
                  f(num(sea.get("swell_wave_height")), 2), f(num(sea.get("swell_wave_period"))),
                  f(tide, 3), f(rate, 3)]
        for k in range(2):
            if k < len(nxt):
                fields += [nxt[k][2], f((nxt[k][0] - t0) / 60, 0), f(nxt[k][1], 2)]
            else:
                fields += ["", "", ""]
        fields += [f(min(heights), 2) if heights else "", f(max(heights), 2) if heights else "", rip, rip_src,
                   f(score), f(people, 0), str(wheel), str(fw), f(sun_el), f(sun_az), f(moon_el), f(moon_az),
                   f(rise, 0), f(sset, 0)]
        lines = ["\t".join(fields)]
        # today's hours
        hs = []
        ha = hourly.get("apparent_temperature") or []
        for i in range(min(24, len(ha))):
            g = lambda key: num((hourly.get(key) or [None] * 24)[i])
            s = beach_score(num(ha[i]), g("cloud_cover"), g("weather_code"), g("wind_speed_10m"), g("visibility"),
                            bool(g("is_day")), wtmp, rip)
            hs.append(str(round(s * 10)))
        lines.append(f"hs\t{bid}\t" + ",".join(hs))
        curve = []
        for i in range(24 * 60 // STEP + 1):
            h, _ = tide_at(hilo, t0 + i * STEP * 60)
            curve.append("" if h is None else str(round(h * 100)))
        lines.append(f"ht\t{bid}\t{STEP}\t" + ",".join(curve))
        msgs.append("\n".join(lines))
    return msgs, recs


# ---- main loop -----------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_beachday", "sensecap-beachday")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        feed = Feed(http)
        await feed.poll(force=True)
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
                        log.info("sent %s", "  ".join(f"{r['id']} {r['score']} crowd {r['crowd']} rip {r['rip']}" for r in recs))
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print("\n====\n".join(msgs))
                    last_sent = time.time()
                    if args.once:
                        return
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-beachday.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    args = ap.parse_args()
    setup_logging("beachday", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
