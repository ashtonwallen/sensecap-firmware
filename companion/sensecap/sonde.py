"""Feeds the Balloon firmware (sonde.yaml) with the National Weather Service radiosonde flights from Gray,
Maine (station GYX / WMO 74389, 43.89N 70.26W), launched about 11:00 and 23:00 UTC every day.

Source: SondeHub (https://api.v2.sondehub.org, free, no key), which collects what amateur receivers hear.
  /sondes?lat&lon&distance&last   newest frame of every sonde in the area: finds flights and follows them
  /sondes/telemetry?serial&duration   a whole flight (fetched once per flight, then every 5 min while live)
  /predictions?vehicles=serial    landing prediction while the balloon is up
A flight counts as Gray's when its first heard frame is within 30 km of the launch site and low.
The last flight is kept in logs/sonde_last.json, verdicts in logs/sonde_cache.json.

Own receiver later: --sdr-json URL reads frames from a local decoder (radiosonde_auto_rx or similar) as a
JSON list (or {serial: frame}) with SondeHub field names (serial, datetime, lat, lon, alt, temp, humidity,
vel_v, vel_h, heading, type, subtype, frequency). They are merged with SondeHub's and win when newer.
Nothing here opens the SDR itself.

Lines sent to the `set_sonde` action (tab-separated):
  now   epoch
  src   <LIVE|LAST|WAITING|NO DATA>  serial  type  freq_mhz  feed(<NET|SDR|SDR+NET>)
  next  launch_epoch  when_text                      next nominal launch (11:00 / 23:00 UTC)
  fl    launch_epoch  state(ASC|DESC|LANDED|LOST)  max_alt_m  burst_t  last_epoch  receivers  launch_text
  cur   lat lon alt_m temp_c hum vel_v_ms wind_kt wind_from_deg age_s     (temp/hum 999 when not reported)
  trk   "t,lat,lon,alt,temp ..."                     t seconds since launch, alt m, temp C (999 none)
  pred  lat lon land_epoch land_text  "t,lat,lon,alt ..."               landing prediction (may be absent)

Run: uv run python -m sensecap.sonde [--host sensecap-sonde.local] [--print] [--once] [--sdr-json URL]
     uv run python -m sensecap.sonde --make-map   (prints the map arrays for sonde.h)
"""
import argparse
import asyncio
import json
import logging
import math
import time
from datetime import datetime, timedelta, timezone
from zoneinfo import ZoneInfo

import httpx

from . import LOGS
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.sonde")

GRAY = (43.8925, -70.2572)
FREQ = 403.41
TZ = ZoneInfo("America/New_York")
UA = {"User-Agent": "sensecap-sonde/0.1", "Accept-Encoding": "gzip"}
API = "https://api.v2.sondehub.org"
AREA_M = 500_000
CACHE, LAST = LOGS / "sonde_cache.json", LOGS / "sonde_last.json"
MAX_PTS = 240
LAUNCH_HOURS = (11, 23)

# map frame for --make-map (must match sonde.h)
MAP_W, MAP_H = 480, 352
LON_LEFT, LAT_TOP, KX = -72.3, 46.45, 480 / 7.0
KY = KX / math.cos(math.radians(44.3))


def km(a, b) -> float:
    la1, lo1, la2, lo2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    h = math.sin((la2 - la1) / 2) ** 2 + math.cos(la1) * math.cos(la2) * math.sin((lo2 - lo1) / 2) ** 2
    return 2 * 6371 * math.asin(math.sqrt(min(1.0, h)))


def epoch(s: str) -> float:
    return datetime.fromisoformat(s.replace("Z", "+00:00")).timestamp()


def when_text(t: float) -> str:
    d = datetime.fromtimestamp(t, TZ)
    hm = d.strftime("%I:%M %p").lstrip("0")
    return hm if d.date() == datetime.now(TZ).date() else f"{d.strftime('%a').upper()} {hm}"


def next_launch(now: float) -> float:
    d = datetime.fromtimestamp(now, timezone.utc).replace(minute=0, second=0, microsecond=0)
    for k in range(0, 48):
        c = d + timedelta(hours=k)
        if c.hour in LAUNCH_HOURS and c.timestamp() > now:
            return c.timestamp()
    return now + 12 * 3600


def num(v, default=None):
    try:
        return float(v)
    except (TypeError, ValueError):
        return default


def slim(f: dict) -> dict:
    """The fields we keep from a SondeHub frame."""
    out = {k: f.get(k) for k in ("serial", "datetime", "lat", "lon", "alt", "temp", "humidity", "vel_v", "vel_h",
                                 "heading", "type", "subtype", "frequency")}
    ups = f.get("uploaders") or ([{"uploader_callsign": f["uploader_callsign"]}] if f.get("uploader_callsign") else [])
    out["rx"] = sorted({u.get("uploader_callsign") for u in ups if u.get("uploader_callsign")})
    return out


class Flight:
    def __init__(self, serial: str, frames: dict | None = None, pred: dict | None = None):
        self.serial = serial
        self.frames: dict[str, dict] = frames or {}     # datetime string -> slim frame
        self.pred = pred                                 # {"lat","lon","t","pts":[[t,lat,lon,alt]...]}
        self.rx: set[str] = set()
        for f in self.frames.values():
            self.rx.update(f.get("rx") or [])
        self.sdr = False

    def add(self, f: dict, sdr: bool = False):
        if num(f.get("lat")) is None or num(f.get("lon")) is None or num(f.get("alt")) is None:
            return
        s = slim(f)
        self.frames[s["datetime"]] = s
        self.rx.update(s["rx"])
        self.sdr = self.sdr or sdr

    def ordered(self) -> list[dict]:
        return [self.frames[k] for k in sorted(self.frames, key=epoch)]

    def summary(self) -> dict | None:
        fr = self.ordered()
        if not fr:
            return None
        first, last = fr[0], fr[-1]
        launch = epoch(first["datetime"]) - max(0.0, (first["alt"] - 125) / 5.0)
        imax = max(range(len(fr)), key=lambda i: fr[i]["alt"])
        mx = fr[imax]["alt"]
        age = time.time() - epoch(last["datetime"])
        desc = imax < len(fr) - 1 and last["alt"] < mx - 800
        if age > 900:      # nothing heard for 15 min: down, or below every receiver's horizon
            state = "LANDED" if desc and last["alt"] < 1200 else "LOST"
        else:
            state = "DESC" if desc else "ASC"
        return {"launch": launch, "state": state, "max": mx, "burst_t": epoch(fr[imax]["datetime"]) - launch if desc else -1,
                "last": epoch(last["datetime"]), "age": age, "cur": last, "frames": fr}


def thin(frames: list[dict], launch: float) -> list[str]:
    """At most MAX_PTS points, evenly in time, always keeping the first, the highest and the last."""
    if not frames:
        return []
    t0, t1 = epoch(frames[0]["datetime"]), epoch(frames[-1]["datetime"])
    step = max(10.0, (t1 - t0) / (MAX_PTS - 3))
    imax = max(range(len(frames)), key=lambda i: frames[i]["alt"])
    keep, nxt = [], -1e18
    for i, f in enumerate(frames):
        t = epoch(f["datetime"])
        if t >= nxt or i in (0, imax, len(frames) - 1):
            keep.append(f)
            nxt = t + step
    out = []
    for f in keep:
        temp = num(f.get("temp"))
        out.append(f"{epoch(f['datetime']) - launch:.0f},{f['lat']:.3f},{f['lon']:.3f},{f['alt']:.0f},"
                   f"{999 if temp is None else round(temp)}")
    return out


class Tracker:
    def __init__(self, http: httpx.AsyncClient, sdr_json: str | None):
        self.http = http
        self.sdr_json = sdr_json
        try:
            self.cache = json.loads(CACHE.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            self.cache = {}
        self.cache.setdefault("verdict", {})
        self.flight: Flight | None = None
        try:
            d = json.loads(LAST.read_text(encoding="utf-8"))
            self.flight = Flight(d["serial"], d["frames"], d.get("pred"))
        except (OSError, ValueError, KeyError):
            pass
        self.net_ok = False
        self.sdr_ok = False
        self.scan_at = self.full_at = self.pred_at = self.save_at = 0.0
        self.history_done = False
        self.saved_sig = None

    # ---- SondeHub ----
    async def get(self, path: str, timeout: float = 30):
        r = await self.http.get(f"{API}{path}", headers=UA, timeout=timeout)
        r.raise_for_status()
        return r.json()

    async def telemetry(self, serial: str, duration: str = "1d") -> dict:
        d = await self.get(f"/sondes/telemetry?serial={serial}&duration={duration}", timeout=60)
        return d.get(serial) or {}

    async def is_gray(self, serial: str, latest: dict) -> bool:
        if serial in self.cache["verdict"]:
            return self.cache["verdict"][serial]
        # early in a flight the newest frame already tells: low, climbing, next to Gray (any frequency)
        if km((latest["lat"], latest["lon"]), GRAY) < 30 and latest["alt"] < 6000 and (num(latest.get("vel_v"), 0) > 0):
            verdict = True
        elif not self.candidate(latest):
            verdict = False          # another station's frequency, and not climbing out of Gray
        else:
            age_h = (time.time() - epoch(latest["datetime"])) / 3600
            frames = await self.telemetry(serial, "1d" if age_h < 20 else "3d")
            if not frames:
                return False
            first = frames[min(frames, key=epoch)]
            verdict = km((first["lat"], first["lon"]), GRAY) < 30 and first["alt"] < 3500
        self.cache["verdict"][serial] = verdict
        self.save_cache()
        log.info("%s %s a Gray flight", serial, "is" if verdict else "is not")
        return verdict

    def candidate(self, f: dict) -> bool:
        fq = num(f.get("frequency"))
        return fq is None or abs(fq - FREQ) < 0.03

    async def scan(self, last_s: int):
        """Newest frame of every sonde in the area; start following a new Gray flight."""
        try:
            d = await self.get(f"/sondes?lat={GRAY[0]}&lon={GRAY[1]}&distance={AREA_M}&last={last_s}")
            self.net_ok = True
        except Exception as exc:
            if self.net_ok:
                log.info("SondeHub unreachable: %s", exc)
            self.net_ok = False
            return
        cands = sorted((f for f in d.values() if f.get("serial") and num(f.get("lat")) is not None),
                       key=lambda f: epoch(f["datetime"]), reverse=True)
        current_launch = (self.flight.summary() or {}).get("launch", 0) if self.flight else 0
        for f in cands:
            s = f["serial"]
            if self.flight and s == self.flight.serial:
                self.flight.add(f)
                continue
            if epoch(f["datetime"]) < current_launch:
                continue
            if self.cache["verdict"].get(s) is False:
                continue
            if await self.is_gray(s, f):
                log.info("following %s", s)
                fl = Flight(s)
                for fr in (await self.telemetry(s, "1d")).values():
                    fl.add(fr)
                fl.add(f)
                self.flight, self.full_at, self.pred_at = fl, time.time(), 0
                self.save_last(force=True)
                break

    async def refresh_full(self):
        try:
            for fr in (await self.telemetry(self.flight.serial, "1d")).values():
                self.flight.add(fr)
        except Exception as exc:
            log.info("telemetry fetch failed: %s", exc)

    async def predict(self):
        try:
            d = await self.get(f"/predictions?vehicles={self.flight.serial}")
        except Exception as exc:
            log.info("prediction fetch failed: %s", exc)
            return
        if not d:
            return
        p = d[0]
        try:
            pts = json.loads(p.get("data") or "[]")
        except ValueError:
            pts = []
        if not pts:
            return
        end = pts[-1]
        self.flight.pred = {"lat": end["lat"], "lon": end["lon"], "t": end["time"],
                            "pts": [[q["time"], q["lat"], q["lon"], q["alt"]] for q in pts[:: max(1, len(pts) // 60)]] + [
                                [end["time"], end["lat"], end["lon"], end["alt"]]]}

    async def poll_sdr(self):
        if not self.sdr_json:
            return
        try:
            d = (await self.http.get(self.sdr_json, timeout=3)).json()
            frames = d.values() if isinstance(d, dict) else d
            ok = False
            for f in frames:
                if not isinstance(f, dict) or not f.get("serial"):
                    continue
                ok = True
                if self.flight and f["serial"] == self.flight.serial:
                    self.flight.add(f, sdr=True)
                elif km((num(f.get("lat"), 0), num(f.get("lon"), 0)), GRAY) < 30 and num(f.get("alt"), 9e9) < 6000:
                    self.cache["verdict"][f["serial"]] = True
                    self.flight = Flight(f["serial"])
                    self.flight.add(f, sdr=True)
                    log.info("following %s from the SDR", f["serial"])
            self.sdr_ok = ok
        except Exception:
            self.sdr_ok = False

    async def tick(self):
        now = time.time()
        s = self.flight.summary() if self.flight else None
        live = bool(s and s["state"] in ("ASC", "DESC"))
        nl = next_launch(now)
        prev = nl - 12 * 3600
        window = (prev - 1200 <= now <= prev + 5400) or (nl - 1200 <= now)
        if not self.history_done:
            await self.scan(36 * 3600)
            self.history_done = self.net_ok
            self.scan_at = now
        elif now - self.scan_at >= (15 if live or window else 120):
            await self.scan(600 if live or window else 3 * 3600)
            self.scan_at = now
        await self.poll_sdr()
        s = self.flight.summary() if self.flight else None
        live = bool(s and s["state"] in ("ASC", "DESC"))
        if self.flight and live:
            if now - self.full_at > 300:
                self.full_at = now
                await self.refresh_full()
            if now - self.pred_at > 60:
                self.pred_at = now
                await self.predict()
        elif self.flight and s and self.flight.pred is None and now - self.pred_at > 3600 and s["state"] == "LOST":
            self.pred_at = now
            await self.predict()
        self.save_last()

    # ---- disk ----
    def save_cache(self):
        try:
            LOGS.mkdir(exist_ok=True)
            CACHE.write_text(json.dumps(self.cache), encoding="utf-8")
        except OSError as exc:
            log.warning("cache save failed: %s", exc)

    def save_last(self, force: bool = False):
        if not self.flight or (not force and time.time() - self.save_at < 60):
            return
        sig = (self.flight.serial, len(self.flight.frames), json.dumps(self.flight.pred)[:200])
        if sig == self.saved_sig:
            return
        self.saved_sig = sig
        self.save_at = time.time()
        try:
            LOGS.mkdir(exist_ok=True)
            LAST.write_text(json.dumps({"serial": self.flight.serial, "frames": self.flight.frames,
                                        "pred": self.flight.pred}), encoding="utf-8")
        except OSError as exc:
            log.warning("last flight save failed: %s", exc)

    # ---- the screen lines ----
    def lines(self) -> list[str]:
        now = time.time()
        nl = next_launch(now)
        out = [f"now\t{now:.1f}"]
        s = self.flight.summary() if self.flight else None
        feed = "SDR+NET" if self.sdr_ok and self.net_ok else "SDR" if self.sdr_ok else "NET"
        if not s:
            out.append(f"src\t{'WAITING' if self.net_ok else 'NO DATA'}\t\t\t\t{feed}")
            out.append(f"next\t{nl:.0f}\t{when_text(nl)}")
            return out
        live = s["state"] in ("ASC", "DESC")
        cur = s["cur"]
        src = "LIVE" if live else ("LAST" if self.net_ok or self.sdr_ok else "NO DATA")
        fq = num(cur.get("frequency"))
        out.append(f"src\t{src}\t{self.flight.serial}\t{cur.get('subtype') or cur.get('type') or ''}"
                   f"\t{'' if fq is None else f'{fq:.2f}'}\t{feed}")
        out.append(f"next\t{nl:.0f}\t{when_text(nl)}")
        out.append(f"fl\t{s['launch']:.0f}\t{s['state']}\t{s['max']:.0f}\t{s['burst_t']:.0f}\t{s['last']:.0f}"
                   f"\t{len(self.flight.rx)}\t{when_text(s['launch'])}")
        temp, hum = num(cur.get("temp")), num(cur.get("humidity"))
        vh, hd = num(cur.get("vel_h"), 0), num(cur.get("heading"), 0)
        out.append(f"cur\t{cur['lat']:.4f}\t{cur['lon']:.4f}\t{cur['alt']:.0f}\t{999 if temp is None else temp:.1f}"
                   f"\t{999 if hum is None else hum:.0f}\t{num(cur.get('vel_v'), 0):.1f}\t{vh * 1.94384:.0f}"
                   f"\t{(hd + 180) % 360:.0f}\t{s['age']:.0f}")
        out.append("trk\t" + " ".join(thin(s["frames"], s["launch"])))
        p = self.flight.pred
        if p and (live or s["state"] == "LOST"):
            pts = " ".join(f"{q[0] - s['launch']:.0f},{q[1]:.3f},{q[2]:.3f},{q[3]:.0f}" for q in p["pts"] if q[0] >= s["last"] - 60)
            out.append(f"pred\t{p['lat']:.4f}\t{p['lon']:.4f}\t{p['t']:.0f}\t{when_text(p['t'])}\t{pts}")
        return out


# ---- the map for sonde.h --------------------------------------------------------------------------------
def make_map():
    """Prints LAND[] (480x352 bit mask) and BORDER_PTS/BORDER_RUNS for sonde.h from Natural Earth 1:10m
    (public domain): land minus lakes, US state / Canadian province lines and the US-Canada border."""
    from PIL import Image, ImageDraw
    base = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"
    bbox = (LON_LEFT - 0.5, LAT_TOP - MAP_H / KY - 0.5, LON_LEFT + MAP_W / KX + 0.5, LAT_TOP + 0.5)

    def inside(c):
        return bbox[0] <= c[0] <= bbox[2] and bbox[1] <= c[1] <= bbox[3]

    def xy(c):
        return ((c[0] - LON_LEFT) * KX, (LAT_TOP - c[1]) * KY)

    with httpx.Client(headers={"User-Agent": UA["User-Agent"]}, timeout=300) as h:
        def fetch(name):
            log.info("fetching %s", name)
            return h.get(base + name + ".geojson").json()["features"]
        land = fetch("ne_10m_land")
        lakes = fetch("ne_10m_lakes") + fetch("ne_10m_lakes_north_america")
        lines = fetch("ne_10m_admin_1_states_provinces_lines") + fetch("ne_10m_admin_0_boundary_lines_land")

    def polys(feats):
        for f in feats:
            g = f["geometry"]
            if not g:
                continue
            for poly in (g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]]):
                if any(inside(c) for c in poly[0]) or len(poly[0]) > 5000:
                    yield poly

    img = Image.new("1", (MAP_W, MAP_H), 0)
    d = ImageDraw.Draw(img)
    for poly in polys(land):
        d.polygon([xy(c) for c in poly[0]], fill=1)
        for hole in poly[1:]:
            d.polygon([xy(c) for c in hole], fill=0)
    for poly in polys(lakes):
        d.polygon([xy(c) for c in poly[0]], fill=0)
        for isl in poly[1:]:
            d.polygon([xy(c) for c in isl], fill=1)
    data = img.tobytes()
    print("// Natural Earth 1:10m land minus lakes (public domain); 480x352 bits, MSB first.")
    print(f"static const uint8_t LAND[{len(data)}] = {{")
    for i in range(0, len(data), 30):
        print("  " + ",".join(f"0x{b:02x}" for b in data[i:i + 30]) + ",")
    print("};")

    pts, runs = [], []
    for f in lines:
        g = f["geometry"]
        if not g:
            continue
        for ln in (g["coordinates"] if g["type"] == "MultiLineString" else [g["coordinates"]]):
            cur = []
            for c in ln + [None]:
                if c is not None and inside(c):
                    p = tuple(round(v) for v in xy(c))
                    if not cur or p != cur[-1]:
                        cur.append(p)
                    continue
                if len(cur) >= 2:
                    runs.append((len(pts), len(cur)))
                    pts += cur
                cur = []
    print("// Natural Earth 1:10m state/province lines and the US-Canada border, in map pixels.")
    print(f"static const int16_t BORDER_PTS[{len(pts) * 2}] = {{")
    flat = [str(v) for p in pts for v in p]
    for i in range(0, len(flat), 24):
        print("  " + ",".join(flat[i:i + 24]) + ",")
    print("};")
    print(f"static const uint16_t BORDER_RUNS[{len(runs) * 2}] = {{")
    flat = [str(v) for r in runs for v in r]
    for i in range(0, len(flat), 24):
        print("  " + ",".join(flat[i:i + 24]) + ",")
    print("};")


# ---- main loop --------------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_sonde", "sensecap-sonde")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        tr = Tracker(http, args.sdr_json)
        last_sent = 0.0
        try:
            while True:
                try:
                    await tr.tick()
                except Exception as exc:
                    log.warning("update failed: %s", exc)
                s = tr.flight.summary() if tr.flight else None
                live = bool(s and s["state"] in ("ASC", "DESC"))
                if time.time() - last_sent >= (5 if live else 30):
                    msg = "\n".join(tr.lines())
                    if screen:
                        if await screen.send(msg):
                            last_sent = time.time()
                            log.info("sent %s (%d bytes)", f"{tr.flight.serial} {s['state']} {s['cur']['alt']:.0f} m"
                                     if s else "no flight", len(msg))
                    else:
                        print("----", time.strftime("%H:%M:%S"), f"{len(msg)} bytes")
                        print(msg)
                        last_sent = time.time()
                        if args.once:
                            return
                await asyncio.sleep(2)
        finally:
            tr.save_last(force=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-sonde.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--sdr-json", help="URL of a local decoder's JSON frames (future: own 400 MHz receiver)")
    ap.add_argument("--make-map", action="store_true", help="print the map arrays for firmware/sonde.h")
    args = ap.parse_args()
    setup_logging("sonde", console=not args.print and not args.make_map)
    if args.make_map:
        make_map()
        return
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
