"""Feeds the Storm Flow firmware (stormflow.yaml): 10 m wind particles carrying the precipitation, so a snow or
rain band shows as bright streams sweeping across the map while the dry air around it stays a dim drift.

Source (free, no key): Open-Meteo forecast API, hourly `precipitation`, `rain`, `showers`, `snowfall` (inches;
snowfall is inches of snow, the rest liquid), `weather_code` (freezing rain and drizzle), `pressure_msl` (hPa),
`wind_speed_10m`, `wind_direction_10m` and `wind_gusts_10m` (mph). Values are the hour ending at the time shown.

Colour class per node (the third field byte):
  0 dry (under 0.005 in/h liquid and under 0.05 in/h of snow)
  1-3 snow: under 0.3, 0.3-1, over 1 inch of snow an hour
  4-6 rain: under 0.1, 0.1-0.3, over 0.3 inch an hour
  7 mix or ice: freezing rain or drizzle, or neither snow nor rain makes up 60% of the water
Snow water is taken as snowfall / 7 (Open-Meteo's own 0.7 cm of snow per mm of water).

Regions: Southern Maine, Maine, New England, Northeast, US East, and STORM, which is re-centred at every refresh on
the lowest sea-level pressure over eastern North America and the western Atlantic (a 7x8 scan at about 4 degrees,
then a 4x4 one at 1.5 degrees around the lowest point: 72 point-calls). Each region is a 16x14 grid plus the home
point. Only the region on screen is fetched: every hour while anything is falling in view and every 3 hours when
it is dry; STORM every 90 minutes. That is at most about 5,400 point-calls a day on a wet region left up all day
and 4,800 on STORM. Steps: now, +1, +2, +4, +6, +9, +12 h.

Bottom lines: precipitation type, rate and gust at the home point ("PORTLAND SNOW 1.2 IN/H G41"); then the
heaviest precipitation in view and where, or on STORM the low's central pressure and where it is at that step.

Run: uv run python -m sensecap.stormflow [--host sensecap-stormflow.local] [--print] [--once] [--view N]
"""
import asyncio
import time

import httpx
import numpy as np

from . import flowfeed as ff
from .flowmap import FAR_PLACES, base_lines, labels, places_line
from .wind import Budget, line_key

UA = "sensecap-stormflow/0.1"
RAMP = [0x34404E, 0x5E9EEC, 0xC4E2FF, 0xFFFFFF, 0x3FCF6A, 0xF4DA4A, 0xFF4B55, 0xE07CFF]
SNOW_BREAK = [0.3, 1.0]      # inches of snow an hour
RAIN_BREAK = [0.1, 0.3]      # inches of liquid an hour
DRY_LIQUID, DRY_SNOW = 0.005, 0.05
FREEZING = {56, 57, 66, 67}
TYPE = {0: "DRY", 1: "SNOW", 2: "SNOW", 3: "SNOW", 4: "RAIN", 5: "RAIN", 6: "RAIN", 7: "MIX"}

PORTLAND = ("PORTLAND", 43.66, -70.26)
STORM = "STORM"
STORM_HALF = 450             # miles from the centre to the left/right edge
SCAN_LAT, SCAN_LON = (28.0, 56.0), (-90.0, -45.0)   # where the STORM low is looked for
STORM_DEFAULT = (42.0, -66.0)


def R(name, lat, lon, half, places=None, home=PORTLAND):
    return ff.Region(ff.view(name, lat, lon, half, places), home)


def storm_region(lat: float, lon: float) -> ff.Region:
    """The STORM view centred on a low. Home is Portland when it is well inside, else the named place nearest the
    centre."""
    places = [p for p in FAR_PLACES]
    v = ff.view(STORM, lat, lon, STORM_HALF, places)
    x, y = v.px(PORTLAND[1], PORTLAND[2])
    if 30 <= x < 450 and 40 <= y < ff.MAP_H - 40:
        home = PORTLAND
    else:
        def d(p):
            px, py = v.px(p[1], p[2])
            return (px - 240) ** 2 + (py - ff.MAP_H / 2) ** 2
        home = min(places, key=d)
    return ff.Region(v, home)


REGIONS = [
    R("SOUTHERN ME", 43.95, -70.45, 90),
    R("MAINE", 45.2, -69.0, 200),
    R("NEW ENGLAND", 43.9, -71.4, 230),
    R("NORTHEAST", 43.66, -70.26, 400),
    R("US EAST", 39.0, -76.0, 800),
    storm_region(*STORM_DEFAULT),
]
STORM_V = len(REGIONS) - 1


def kinds(g: dict) -> np.ndarray:
    """Colour class per node (see the module notes)."""
    pr = np.nan_to_num(g["precip"])
    sn = np.nan_to_num(g["snow"])
    rn = np.nan_to_num(g["rain"]) + np.nan_to_num(g.get("showers", np.zeros_like(pr)))
    wc = np.nan_to_num(g.get("code", np.zeros_like(pr))).astype(int)
    water = np.maximum(pr, sn / 7 + rn)
    snow_frac = np.where(water > 0, (sn / 7) / np.maximum(water, 1e-9), 0)
    rain_frac = np.where(water > 0, rn / np.maximum(water, 1e-9), 0)
    out = np.zeros(len(pr), np.uint8)
    snow = snow_frac >= 0.6
    rain = ~snow & (rain_frac >= 0.6)
    out = np.where(snow, 1 + np.searchsorted(SNOW_BREAK, sn, side="right"), out)
    out = np.where(rain, 4 + np.searchsorted(RAIN_BREAK, water, side="right"), out)
    out = np.where(~snow & ~rain, 7, out)
    out = np.where(np.isin(wc, list(FREEZING)) & (water >= DRY_LIQUID), 7, out)
    out = np.where((water < DRY_LIQUID) & (sn < DRY_SNOW), 0, out)
    return out.astype(np.uint8)


def rate_text(kind: int, water: float, snow: float) -> str:
    """'1.2 IN/H' of snow, or liquid inches for rain and mix."""
    if 1 <= kind <= 3:
        return f"{snow:.1f} IN/H"
    return f"{water:.2f} IN/H".replace("0.", ".", 1) if water < 1 else f"{water:.1f} IN/H"


class StormFlow(ff.Feed):
    id = "stormflow"
    regions = REGIONS
    steps = [0, 1, 2, 4, 6, 9, 12]
    hours = 18
    refresh = 3 * 3600           # the longest; see refresh_for
    status = "OPEN-METEO"

    def refresh_for(self, v: int, d: dict) -> int:
        if v == STORM_V:
            return 90 * 60
        try:
            k = 0
            now = time.time()
            t = d["time"]
            k = max(0, min(len(t) - 1, int((now - t[0] + 1800) // 3600)))
            wet = any((r[k] or 0) >= DRY_LIQUID for r in d["precip"][:ff.N])
        except (KeyError, IndexError, TypeError):
            wet = True
        return 3600 if wet else 3 * 3600

    async def fetch(self, http, pts, budget):
        keys = ["precipitation", "rain", "showers", "snowfall", "weather_code", "pressure_msl",
                "wind_speed_10m", "wind_direction_10m", "wind_gusts_10m"]
        d = await ff.om_fetch(http, ff.FORECAST, pts, budget,
                              {"forecast_hours": self.hours, "wind_speed_unit": "mph", "precipitation_unit": "inch"},
                              keys, UA)
        return {"time": d["time"], "precip": d["precipitation"], "rain": d["rain"], "showers": d["showers"],
                "snow": d["snowfall"], "code": d["weather_code"], "slp": d["pressure_msl"],
                "spd": d["wind_speed_10m"], "dir": d["wind_direction_10m"], "gust": d["wind_gusts_10m"]}

    def field(self, v, g):
        u, w = ff.uv(np.nan_to_num(g["spd"]), np.nan_to_num(g["dir"]), towards=False)
        return ff.byte(u), ff.byte(w), kinds(g)

    def meta(self, v, g, home):
        name = self.regions[v].home[0]
        pr = home.get("precip")
        if pr is None or not np.isfinite(pr):
            line1, c = f"{name} NO DATA", 0
        else:
            one = {k: np.array([home.get(k, 0.0)]) for k in ("precip", "rain", "showers", "snow", "code")}
            c = int(kinds(one)[0])
            gust = home.get("gust")
            gs = f" G{gust:.0f}" if gust is not None and np.isfinite(gust) else ""
            water = max(pr, home.get("snow", 0) / 7 + home.get("rain", 0) + home.get("showers", 0))
            if c == 0:
                opts = [f"{name} DRY  GUST {gust:.0f}" if gs else f"{name} DRY", f"{name} DRY"]
            else:
                rt = rate_text(c, water, home.get("snow", 0))
                opts = [f"{name} {TYPE[c]} {rt}{gs}", f"{name} {TYPE[c]} {rt.replace(' ', '')}{gs}",
                        f"{name} {TYPE[c]} {rt}", f"{name} {TYPE[c]}"]
            line1 = ff.first_fit(opts, 25)
        if v == STORM_V:
            slp = g["slp"]
            if np.isfinite(slp).any():
                i = int(np.nanargmin(slp))
                wh = ff.where_node(self, v, i)
                line2 = ff.first_fit([f"LOW {slp[i]:.0f} HPA  {wh}", f"LOW {slp[i]:.0f} HPA {wh}",
                                      f"LOW {slp[i]:.0f} HPA"])
            else:
                line2 = "LOW"
            return line1, line2, c
        k = kinds(g)
        sn, pr_all = np.nan_to_num(g["snow"]), np.nan_to_num(g["precip"])
        water = np.maximum(pr_all, sn / 7 + np.nan_to_num(g["rain"]) + np.nan_to_num(g["showers"]))
        if (k > 0).any():
            i = int(np.argmax(np.where(k > 0, water, -1)))
            wh = ff.where_node(self, v, i)
            rt = rate_text(int(k[i]), float(water[i]), float(sn[i]))
            t = TYPE[int(k[i])]
            line2 = ff.first_fit([f"HEAVIEST {t} {rt} {wh}", f"MAX {t} {rt} {wh}", f"{t} {rt} {wh}",
                                  f"HEAVIEST {t} {rt}"])
        else:
            gu = np.nan_to_num(g["gust"])
            i = int(np.argmax(gu))
            line2 = ff.first_fit([f"DRY  GUSTS {gu[i]:.0f} MPH {ff.where_node(self, v, i)}", "DRY"])
        return line1, line2, c


FEED = StormFlow()


# ---- the STORM region's centre ------------------------------------------------------------------------------
def scan_points(lat: tuple[float, float], lon: tuple[float, float], ny: int, nx: int) -> list[tuple[float, float]]:
    return [(la, lo) for la in np.linspace(lat[0], lat[1], ny) for lo in np.linspace(lon[0], lon[1], nx)]


def lowest(pts, slp) -> tuple[float, float, float]:
    a = np.array([np.nan if x is None else x for x in slp], dtype=np.float64)
    i = int(np.nanargmin(a))
    return pts[i][0], pts[i][1], float(a[i])


async def find_low(http: httpx.AsyncClient, budget: Budget) -> tuple[float, float, float]:
    """(lat, lon, hPa) of the lowest sea-level pressure in the scan box this hour."""
    async def slp(pts):
        d = await ff.om_fetch(http, ff.FORECAST, pts, budget, {"forecast_hours": 1}, ["pressure_msl"], UA)
        return [r[0] if r else None for r in d["pressure_msl"]]
    pts = scan_points(SCAN_LAT, SCAN_LON, 7, 8)
    la, lo, _ = lowest(pts, await slp(pts))
    fine = scan_points((la - 2.25, la + 2.25), (lo - 2.25, lo + 2.25), 4, 4)
    return lowest(fine, await slp(fine))


def set_storm(lat: float, lon: float):
    FEED.regions[STORM_V] = storm_region(lat, lon)
    FEED._grids.pop(STORM_V, None)


def restore(store: ff.Store):
    """Puts STORM back where the cached forecast for it was fetched."""
    low = store.data.get(STORM, {}).get("low")
    if isinstance(low, dict):
        set_storm(low["lat"], low["lon"])


class StormStore(ff.Store):
    def fresh(self, v: int) -> bool:
        d = self.data.get(self.name(v))
        return bool(d) and time.time() - d.get("fetched", 0) < self.feed.refresh_for(v, d)


async def refresh(store: StormStore, http: httpx.AsyncClient, v: int, budget: Budget) -> bool:
    """Fetches a region; STORM is first moved to the current low (and put back if the fetch fails)."""
    if v != STORM_V:
        return await store.refresh(http, v, budget)
    old = FEED.regions[STORM_V]
    store.tried[STORM] = time.time()
    try:
        lat, lon, hpa = await find_low(http, budget)
    except Exception as exc:
        FEED.log.info("low scan failed: %s", exc)
        return await store.refresh(http, v, budget)
    set_storm(lat, lon)
    ok = await store.refresh(http, v, budget)
    if ok:
        store.data[STORM]["low"] = {"lat": lat, "lon": lon, "hpa": hpa}
        FEED.log.info("storm low %.0f hPa at %.1f, %.1f", hpa, lat, lon)
    else:
        FEED.regions[STORM_V] = old
        FEED._grids.pop(STORM_V, None)
    return ok


def storm_static() -> list[str]:
    r = FEED.regions[STORM_V]
    return (base_lines(STORM_V, FEED.grid_of(STORM_V))
            + [places_line(STORM_V, labels(r.view, ff.TAKEN, home=r.home[0]))])


async def run(args):
    """flowfeed.run, plus moving the STORM region and re-sending its map when the low moves."""
    feed = FEED
    screen = None if args.print else ff.FlowScreen(feed, args.host)
    if screen:
        await screen.start()
    store = StormStore(feed)
    restore(store)
    budget = Budget()
    static = await asyncio.to_thread(ff.static_lines, feed)
    centre = (feed.regions[STORM_V].view.lat0, feed.regions[STORM_V].view.lon0)
    sent: dict[str, str] = {}
    task = None
    async with httpx.AsyncClient() as http:
        while True:
            shown = screen.shown if screen else args.view
            if store.due(shown) and not (task and not task.done()):
                task = asyncio.create_task(refresh(store, http, shown, budget))
                if not screen:
                    await task
            moved = (feed.regions[STORM_V].view.lat0, feed.regions[STORM_V].view.lon0) != centre
            storm_lines = []
            if moved and not (task and not task.done()):
                centre = (feed.regions[STORM_V].view.lat0, feed.regions[STORM_V].view.lon0)
                storm_lines = await asyncio.to_thread(storm_static)
                static = [ln for ln in static if not ln.startswith((f"base\t{STORM_V}\t", f"places\t{STORM_V}\t"))]
                static += storm_lines
            live = ff.live_lines(feed, store, shown, store.due(shown) or bool(task and not task.done()))
            if not screen:
                print("----", time.strftime("%H:%M:%S"))
                for ln in static + live:
                    if ln.startswith("base"):
                        continue
                    print(ln if len(ln) <= 150 else f"{ln[:150]}...   [{len(ln)} chars]")
                print(f"largest message {max(len(x) for x in static + live)} chars, {len(static + live)} lines")
                if args.dump:
                    with open(args.dump, "w", encoding="utf-8") as f:
                        f.write("\n".join(static + live) + "\n")
                if args.once:
                    return
                await asyncio.sleep(600)
                continue
            if screen.service:
                if screen.fresh:
                    screen.fresh = False
                    sent.clear()
                    for ln in static:
                        await screen.send(ln)
                        await asyncio.sleep(0.15)
                elif storm_lines:
                    for ln in storm_lines:
                        await screen.send(ln)
                        await asyncio.sleep(0.15)
                    sent = {k: x for k, x in sent.items() if not k.startswith((f"field\t{STORM_V}\t", f"meta\t{STORM_V}\t"))}
                for ln in live:
                    key = line_key(ln)
                    if sent.get(key) != ln and await screen.send(ln):
                        sent[key] = ln
                        await asyncio.sleep(0.05)
            screen.changed.clear()
            waiter = asyncio.ensure_future(screen.changed.wait())
            waits = [waiter] + ([task] if task and not task.done() else [])
            await asyncio.wait(waits, timeout=30, return_when=asyncio.FIRST_COMPLETED)
            waiter.cancel()


def main():
    import argparse
    from .common import setup_logging
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default=f"sensecap-{FEED.id}.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--dump", help="with --print: also write every full line to this file")
    ap.add_argument("--view", type=int, default=0, help="with --print: the region to fetch")
    args = ap.parse_args()
    setup_logging(FEED.id, console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
