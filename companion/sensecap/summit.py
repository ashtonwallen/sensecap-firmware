"""Feeds the Summit firmware (summit.yaml): live conditions on Mount Washington and four other summits.

Sources (all free, no key):
  NWS api.weather.gov   station KMWN, the hourly observation taken on Mount Washington's summit (US Government,
                        public domain). The raw METAR is parsed here: wind, gust, visibility, temperature, weather.
  Open-Meteo            forecast API at each summit's position and elevation (CC BY 4.0): temperature, wind at
                        the pressure level nearest the summit, cloud cover by level (in cloud / undercast),
                        snow depth, snowfall, and the 48 hour charts.
  Sun and moon          computed here for each summit.
Which is which: Mount Washington's temperature, wind, gust, visibility and weather are observed (KMWN); its cloud
layers, snow depth and the forecast half of its chart are Open-Meteo. Katahdin, Mansfield, Whiteface and
Mauna Kea have no open summit station: everything there is the Open-Meteo model at summit level, and gusts are
the model wind scaled by the surface gust factor. The Mount Washington Observatory's own pages and its Higher
Summits Forecast are not used (no open licence).

Each message to the `set_summit` action is tab-separated lines (metric, empty field = missing):
  sky  unix_time moon_phase(0 new .5 full)
  pk   id name kind(W K M F U) lat lon elev_ft source(O observed, M model) age_min temp_c wind_ms gust_ms wdir
       vis_m wcode cloud_above_pct cloud_below_pct snow_cm snowfall_cm_h peak_gust_ms rime(0..1) sun_el sun_az
       moon_el moon_az now_min state(C in cloud, U undercast, K clear) month cog(0/1) hikers(0/1) weather_text
  ht   id v,v,...   48 hourly temperatures, tenths of a degree C, from 24 h ago (index 24 is now)
  hw   id v,v,...   wind, tenths of m/s          hg   id v,v,...   gusts
One message carries the sky line, then one message per summit.

Run: uv run python -m sensecap.summit [--host sensecap-summit.local] [--print] [--once]
     uv run python -m sensecap.summit --make-map   (prints the map arrays for firmware/summit_map.h)
"""
import argparse
import asyncio
import json
import logging
import math
import re
import time
from datetime import datetime, timezone
from zoneinfo import ZoneInfo

import httpx

from . import LOGS
from .buoys import moon_pos, sun_pos
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.summit")

UA = {"User-Agent": "sensecap-summit/0.1", "Accept": "application/geo+json"}
NWS = "https://api.weather.gov/stations/KMWN/observations"
METEO = "https://api.open-meteo.com/v1/forecast"
CACHE = LOGS / "summit_cache.json"
OBS_EVERY, METEO_EVERY, SEND_EVERY = 600.0, 900.0, 60.0
KT = 0.514444

# id, name, kind, lat, lon, elevation m, time zone, level at the summit, levels below, levels above
PEAKS = [
    ("washington", "MT WASHINGTON", "W", 44.2706, -71.3033, 1917, "America/New_York", 800, (925, 900, 850), (700, 600, 500)),
    ("katahdin", "KATAHDIN", "K", 45.9044, -68.9213, 1606, "America/New_York", 850, (950, 925, 900), (800, 700, 600)),
    ("mansfield", "MT MANSFIELD", "M", 44.5437, -72.8143, 1339, "America/New_York", 850, (975, 950, 925), (800, 700, 600)),
    ("whiteface", "WHITEFACE", "F", 44.3659, -73.9026, 1483, "America/New_York", 850, (950, 925, 900), (800, 700, 600)),
    ("maunakea", "MAUNA KEA", "U", 19.8206, -155.4681, 4207, "Pacific/Honolulu", 600, (850, 800, 700), (500, 400, 300)),
]
WX_TEXT = {0: "CLEAR", 1: "FAIR", 2: "SCATTERED CLOUD", 3: "OVERCAST", 45: "FOG", 48: "FREEZING FOG", 51: "DRIZZLE",
           53: "DRIZZLE", 55: "DRIZZLE", 56: "FREEZING DRIZZLE", 57: "FREEZING DRIZZLE", 61: "RAIN", 63: "RAIN",
           65: "HEAVY RAIN", 66: "FREEZING RAIN", 67: "FREEZING RAIN", 71: "SNOW", 73: "SNOW", 75: "HEAVY SNOW",
           77: "SNOW GRAINS", 80: "SHOWERS", 81: "SHOWERS", 82: "SHOWERS", 85: "SNOW SHOWERS", 86: "SNOW SHOWERS",
           95: "THUNDERSTORM", 96: "THUNDERSTORM", 99: "THUNDERSTORM"}


# ---- METAR ------------------------------------------------------------------------------------
def parse_metar(raw: str) -> dict:
    """Wind (m/s, degrees), visibility (m), temperature (C) and weather groups from a raw METAR."""
    out = {"wind": None, "gust": None, "wdir": None, "vis": None, "temp": None, "wx": []}
    body = raw.split(" RMK")[0].split()
    i = 0
    while i < len(body):
        tok = body[i]
        m = re.fullmatch(r"(\d{3}|VRB)(\d{2,3})(?:G(\d{2,3}))?KT", tok)
        if m:
            out["wdir"] = None if m.group(1) == "VRB" else float(m.group(1))
            out["wind"] = int(m.group(2)) * KT
            out["gust"] = int(m.group(3)) * KT if m.group(3) else None
        elif tok.endswith("SM"):
            v = tok[:-2].lstrip("M")
            whole = 0.0
            if i > 0 and re.fullmatch(r"\d", body[i - 1]) and "/" in v:
                whole = float(body[i - 1])
            try:
                miles = whole + (float(v.split("/")[0]) / float(v.split("/")[1]) if "/" in v else float(v))
                out["vis"] = miles * 1609.34
            except (ValueError, ZeroDivisionError):
                pass
        elif re.fullmatch(r"M?\d{2}/(M?\d{2})?", tok):
            t = tok.split("/")[0]
            out["temp"] = -float(t[1:]) if t.startswith("M") else float(t)
        elif re.fullmatch(r"[-+]?(VC)?(MI|PR|BC|DR|BL|SH|TS|FZ)?(DZ|RA|SN|SG|IC|PL|GR|GS|UP|BR|FG|FU|VA|DU|SA|HZ|PY|PO|SQ|FC|SS|DS)+", tok) \
                or tok in ("TS", "-TS", "+TS"):
            out["wx"].append(tok)
        i += 1
    return out


def metar_weather(wx: list[str]) -> tuple[int | None, str]:
    """An Open-Meteo style weather code and a plain label from METAR weather groups."""
    s = " ".join(wx)
    heavy, light = "+" in s, "-" in s
    code, words = None, []
    if "TS" in s:
        code, words = 95, ["THUNDERSTORM"]
    elif "SN" in s.replace("BLSN", "").replace("DRSN", "") or "SG" in s or "PL" in s:
        code = 75 if heavy else 71 if light else 73
        words = ["ICE PELLETS" if "PL" in s and "SN" not in s.replace("BLSN", "") else "SNOW"]
    elif "FZRA" in s:
        code, words = 66, ["FREEZING RAIN"]
    elif "FZDZ" in s:
        code, words = 56, ["FREEZING DRIZZLE"]
    elif "RA" in s:
        code, words = (65 if heavy else 61 if light else 63), ["RAIN"]
    elif "DZ" in s:
        code, words = 53, ["DRIZZLE"]
    if "FZFG" in s:
        words.append("FREEZING FOG")
        code = code or 48
    elif "FG" in s:
        words.append("FOG")
        code = code or 45
    if "BLSN" in s and "SNOW" not in words:
        words.append("BLOWING SNOW")
    text = ", ".join(words[:2])
    return code, text if len(text) <= 22 else words[0]


class Feed:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.obs: list[dict] = []          # KMWN, newest first: {t, wind, gust, wdir, vis, temp, wx}
        self.meteo: dict[str, dict] = {}
        self.obs_at = self.meteo_at = 0.0
        try:
            c = json.loads(CACHE.read_text(encoding="utf-8"))
            self.obs, self.meteo = c.get("obs", []), c.get("meteo", {})
        except (OSError, ValueError):
            pass

    async def poll(self, force=False):
        now = time.time()
        changed = False
        if force or now - self.obs_at >= OBS_EVERY:
            self.obs_at = now
            try:
                r = await self.http.get(NWS, params={"limit": 48}, headers=UA, timeout=30)
                r.raise_for_status()
                obs = []
                for ft in r.json().get("features", []):
                    p = ft["properties"]
                    raw = p.get("rawMessage") or ""
                    if not raw:
                        continue
                    d = parse_metar(raw)
                    d["t"] = datetime.fromisoformat(p["timestamp"]).timestamp()
                    if d["temp"] is None and (p.get("temperature") or {}).get("value") is not None:
                        d["temp"] = p["temperature"]["value"]
                    obs.append(d)
                if obs:
                    self.obs = sorted(obs, key=lambda o: -o["t"])
                    changed = True
                log.info("KMWN: %d observations, newest %d min old", len(obs), (now - self.obs[0]["t"]) / 60 if self.obs else -1)
            except Exception as exc:
                log.warning("KMWN failed: %s", exc)
        if force or now - self.meteo_at >= METEO_EVERY:
            self.meteo_at = now
            levels = sorted({lv for p in PEAKS for lv in (p[7], *p[8], *p[9])})
            hourly = ["temperature_2m", "wind_speed_10m", "wind_gusts_10m", "weather_code", "visibility", "cloud_cover_high"]
            hourly += [f"cloud_cover_{lv}hPa" for lv in levels]
            hourly += [f"wind_speed_{lv}hPa" for lv in sorted({p[7] for p in PEAKS})]
            hourly += [f"wind_direction_{lv}hPa" for lv in sorted({p[7] for p in PEAKS})]
            params = {
                "latitude": ",".join(str(p[3]) for p in PEAKS), "longitude": ",".join(str(p[4]) for p in PEAKS),
                "elevation": ",".join(str(p[5]) for p in PEAKS),
                "current": "snow_depth,snowfall,precipitation", "hourly": ",".join(hourly),
                "wind_speed_unit": "ms", "past_days": 1, "forecast_days": 2, "timezone": "UTC",
            }
            try:
                r = await self.http.get(METEO, params=params, headers=UA, timeout=30)
                r.raise_for_status()
                j = r.json()
                for p, loc in zip(PEAKS, j if isinstance(j, list) else [j]):
                    h = loc["hourly"]
                    h["t"] = [datetime.fromisoformat(t).replace(tzinfo=timezone.utc).timestamp() for t in h.pop("time")]
                    self.meteo[p[0]] = {"hourly": h, "current": loc.get("current") or {}}
                changed = True
            except Exception as exc:
                log.warning("Open-Meteo failed: %s", exc)
        if changed:
            try:
                LOGS.mkdir(exist_ok=True)
                CACHE.write_text(json.dumps({"obs": self.obs, "meteo": self.meteo}), encoding="utf-8")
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
    _, _, phase = moon_pos(now, PEAKS[0][3], PEAKS[0][4])
    msgs = [f"sky\t{int(now)}\t{phase:.3f}"]
    recs = []
    for pid, name, kind, lat, lon, elev, tz, level, below, above in PEAKS:
        m = feed.meteo.get(pid) or {}
        h = m.get("hourly") or {}
        cur = m.get("current") or {}
        ts = h.get("t") or []
        i0 = max((i for i, t in enumerate(ts) if t <= now), default=None)

        def at(key, i):
            v = h.get(key)
            return v[i] if v and i is not None and 0 <= i < len(v) else None

        def model(i):
            """Model temperature, wind, gust at the summit for hour index i."""
            w = at(f"wind_speed_{level}hPa", i)
            w10, g10 = at("wind_speed_10m", i), at("wind_gusts_10m", i)
            if w is None:
                w = w10
            factor = min(1.7, max(1.25, g10 / w10)) if w10 and g10 and w10 > 1 else 1.4
            return at("temperature_2m", i), w, (w * factor if w is not None else None)

        local = datetime.fromtimestamp(now, ZoneInfo(tz))
        midnight = local.replace(hour=0, minute=0, second=0, microsecond=0).timestamp()
        d = {"id": pid, "name": name, "src": "M", "age": None}
        temp, wind, gust = model(i0)
        wdir = at(f"wind_direction_{level}hPa", i0)
        vis, wcode = at("visibility", i0), at("weather_code", i0)
        c_at = at(f"cloud_cover_{level}hPa", i0) or 0
        c_below = max((at(f"cloud_cover_{lv}hPa", i0) or 0 for lv in below), default=0)
        c_above = max([at(f"cloud_cover_{lv}hPa", i0) or 0 for lv in above] + [at("cloud_cover_high", i0) or 0])
        text = WX_TEXT.get(int(wcode), "") if wcode is not None else ""
        in_cloud = c_at >= 70 or wcode in (45, 48)
        if in_cloud:
            vis = min(vis or 200, 200)
        peak = max((model(i)[2] or 0 for i, t in enumerate(ts) if midnight <= t <= now), default=None)
        rime = 0.0
        # chart: 24 h back, 23 h ahead, from the model
        ct, cw, cg = [], [], []
        for k in range(-24, 24):
            a, b, c = model(i0 + k) if i0 is not None else (None, None, None)
            ct.append(a), cw.append(b), cg.append(c)
        if kind == "W" and feed.obs and now - feed.obs[0]["t"] < 3 * 3600:
            o = feed.obs[0]
            d["src"], d["age"] = "O", (now - o["t"]) / 60
            temp = o["temp"] if o["temp"] is not None else temp
            wind = o["wind"] if o["wind"] is not None else wind
            gust = o["gust"] if o["gust"] is not None else wind
            wdir = o["wdir"] if o["wdir"] is not None else wdir
            fog = any("FG" in w for w in o["wx"])
            if o["vis"] is not None:
                vis = o["vis"]
            in_cloud = fog or (o["vis"] is not None and o["vis"] < 1000)
            mc, mt = metar_weather(o["wx"])
            wcode = mc if mc is not None else (0 if not in_cloud else 45)
            text = mt or ("FOG" if in_cloud else ("FAIR" if c_above < 50 else "CLOUDY"))
            today = [x for x in feed.obs if x["t"] >= midnight]
            peak = max((x["gust"] or x["wind"] or 0 for x in today), default=None)
            # rime: grows through hours of freezing fog with the wind, sheds when it thaws or clears
            for x in sorted((x for x in feed.obs if now - x["t"] < 36 * 3600), key=lambda x: x["t"]):
                foggy = any("FG" in w for w in x["wx"])
                if x["temp"] is not None and x["temp"] < 0 and foggy:
                    rime += 0.05 + 0.05 * min(2.0, (x["wind"] or 0) / 15)
                elif x["temp"] is not None and x["temp"] > 0.5:
                    rime -= 0.25
                elif not foggy:
                    rime -= 0.08 if sun_pos(x["t"], lat, lon)[0] > 5 else 0.02
                rime = min(1.0, max(0.0, rime))
            # the observed half of the chart
            for k in range(-24, 1):
                t = now + k * 3600
                near = min(feed.obs, key=lambda x: abs(x["t"] - t))
                if abs(near["t"] - t) < 4000:
                    j = k + 24
                    ct[j] = near["temp"] if near["temp"] is not None else ct[j]
                    cw[j] = near["wind"] if near["wind"] is not None else cw[j]
                    cg[j] = near["gust"] or near["wind"] or cg[j]
        elif temp is not None and temp < -0.5 and in_cloud:
            # model summits: freezing cloud now and over the last day
            hours = sum(1 for i, t in enumerate(ts) if now - 24 * 3600 <= t <= now and (at(f"cloud_cover_{level}hPa", i) or 0) >= 70
                        and (at("temperature_2m", i) or 0) < 0)
            rime = min(1.0, 0.15 + hours * 0.06)
        state = "C" if in_cloud else ("U" if c_below >= 60 else "K")
        snow_cm = (cur.get("snow_depth") or 0) * 100
        fair = (wind or 0) < 22 and (wcode or 0) < 60 and (vis or 0) > 400
        cog = kind == "W" and 5 <= local.month <= 10 and 9 <= local.hour < 17 and fair
        hikers = kind != "U" and 6 <= local.month <= 9 and 8 <= local.hour < 18 and fair and (temp or 0) > 2 and (wind or 0) < 18
        if kind == "U":
            hikers = 16 <= local.hour < 19 and fair
        sel, saz = sun_pos(now, lat, lon)
        mel, maz, _ = moon_pos(now, lat, lon)
        vals = [pid, name, kind, f(lat, 3), f(lon, 3), f(elev * 3.28084, 0), d["src"], f(d["age"], 0), f(temp), f(wind),
                f(gust), f(wdir, 0), f(vis, 0), f(wcode, 0), f(c_above, 0), f(c_below, 0), f(snow_cm), f(cur.get("snowfall")),
                f(peak), f(rime, 2), f(sel, 2), f(saz, 1), f(mel, 2), f(maz, 1), f(local.hour * 60 + local.minute, 0), state,
                str(local.month), "1" if cog else "0", "1" if hikers else "0", text]
        t10 = lambda xs: ",".join("" if v is None else str(round(v * 10)) for v in xs)
        msgs.append("pk\t" + "\t".join(vals) + f"\nht\t{pid}\t{t10(ct)}\nhw\t{pid}\t{t10(cw)}\nhg\t{pid}\t{t10(cg)}")
        d.update(temp=temp, wind=wind, gust=gust, state=state)
        recs.append(d)
    return msgs, recs


# ---- the map for summit.h -----------------------------------------------------------------------
# Map view: 240x240 px, equirectangular over northern New England and the Adirondacks, with an inset of
# Hawaii island. Kept in step with summit.h.
MAP_LAT0, MAP_LON0, MAP_DEG_PER_PX = 44.75, -71.40, 0.0180
INS_LAT0, INS_LON0, INS_DEG_PER_PX, INS_CX, INS_CY = 19.60, -155.50, 0.040, 34, 178
NE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"


def make_map():
    """Prints MAP_PTS / MAP_RUNS for summit_map.h from Natural Earth 1:10m (public domain)."""
    lines = []
    for name in ("ne_10m_coastline", "ne_10m_admin_1_states_provinces_lines", "ne_10m_lakes"):
        raw = LOGS / f"{name}.geojson"
        if not raw.exists():
            LOGS.mkdir(exist_ok=True)
            with httpx.Client(headers={"User-Agent": UA["User-Agent"]}, timeout=300, follow_redirects=True) as h:
                raw.write_bytes(h.get(NE + name + ".geojson").content)
        for ft in json.loads(raw.read_text(encoding="utf-8"))["features"]:
            g = ft["geometry"]
            if not g:
                continue
            kind = 1 if "admin" in name else 0
            parts = {"LineString": [g["coordinates"]], "MultiLineString": g["coordinates"],
                     "Polygon": g["coordinates"], "MultiPolygon": [r for p in g["coordinates"] for r in p]}.get(g["type"], [])
            lines += [(kind, p) for p in parts]

    kcos = math.cos(math.radians(MAP_LAT0))
    icos = math.cos(math.radians(INS_LAT0))

    def main_xy(lon, lat):
        return 120 + (lon - MAP_LON0) * kcos / MAP_DEG_PER_PX, 120 - (lat - MAP_LAT0) / MAP_DEG_PER_PX

    def ins_xy(lon, lat):
        return INS_CX + (lon - INS_LON0) * icos / INS_DEG_PER_PX, INS_CY - (lat - INS_LAT0) / INS_DEG_PER_PX

    def simplify(pts, tol=0.4):
        out = [pts[0]]
        for p in pts[1:-1]:
            if math.dist(p, out[-1]) >= tol * 2:
                out.append(p)
        out.append(pts[-1])
        return out

    pts_out, runs = [], []

    def emit(kind, pts, box):
        run = []
        for p in pts + [None]:
            inside = p is not None and box[0] <= p[0] <= box[2] and box[1] <= p[1] <= box[3]
            if inside:
                run.append(p)
            elif len(run) > 1:
                sp = simplify(run)
                runs.append((len(pts_out), len(sp), kind))
                pts_out.extend(sp)
                run = []
            else:
                run = []

    for kind, line in lines:
        lons = [c[0] for c in line]
        if max(lons) < -160 or min(lons) > -60:
            continue
        emit(kind, [main_xy(c[0], c[1]) for c in line], (-4, -4, 244, 244))
        emit(2, [ins_xy(c[0], c[1]) for c in line], (INS_CX - 28, INS_CY - 26, INS_CX + 28, INS_CY + 26))
    print("#pragma once")
    print("// Natural Earth 1:10m coastline, state and province lines and lakes (public domain), simplified;")
    print("// units 1/8 map pixel (240x240 view). Runs: start, count, kind (0 water's edge, 1 border, 2 Hawaii inset).")
    print("// Made by: python -m sensecap.summit --make-map")
    print(f"static const int16_t MAP_PTS[{len(pts_out) * 2}] = {{")
    flat = [str(round(v * 8)) for p in pts_out for v in p]
    for i in range(0, len(flat), 20):
        print("  " + ",".join(flat[i:i + 20]) + ",")
    print("};")
    print(f"static const uint16_t MAP_RUNS[{len(runs) * 3}] = {{")
    flat = [str(v) for r in runs for v in r]
    for i in range(0, len(flat), 24):
        print("  " + ",".join(flat[i:i + 24]) + ",")
    print("};")


# ---- main loop -------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_summit", "sensecap-summit")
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
                        log.info("sent %d summits", len(recs))
                else:
                    print("----", time.strftime("%H:%M:%S"))
                    print("\n====\n".join(msgs))
                    last_sent = time.time()
                    if args.once:
                        return
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-summit.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--make-map", action="store_true", help="print the map arrays for firmware/summit_map.h")
    args = ap.parse_args()
    if args.make_map:
        make_map()
        return
    setup_logging("summit", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
