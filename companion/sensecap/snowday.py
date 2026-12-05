"""Feeds the Snow Day firmware (snowday.yaml): a main street in Portland, Maine, under the real weather.

Snow piles up on the roofs, sills, parked cars, sidewalk and road at the real snowfall rate, the city plow comes
by when enough has fallen, shopkeepers shovel in shop hours, and it all melts on the real thaw.

Sources (free, no key):
  Open-Meteo  https://api.open-meteo.com/v1/forecast  current conditions (15-minute snowfall, rain, temperature,
              wind, cloud, weather code, visibility, modelled snow depth) and hourly values for the last three days
              and the next half day. CC BY 4.0, non-commercial use.
  Sun and moon computed here (buoys.py formulas).

Plows: neither MaineDOT nor the City of Portland publishes live plow positions (New England 511 links only to
Vermont's plow finder, and no Maine plow layer is public on ArcGIS Online as of December 2026). So the plowing here
follows the snowfall: a pass when about 2 inches has built up on the road while it snows, and a clean-up pass after
the snow stops. The screen says so (PLOWS FOLLOW SNOWFALL).

The surfaces are a small model replayed over the last three days of hourly readings each time (so restarts lose
nothing): every surface gets the snowfall; settling, melting above freezing (faster in sun and rain, faster on salted
pavement, a little from a heated roof) take it away; the road is plowed and the sidewalk shovelled; what they clear
goes onto the bank along the curb.

Each message to the `set_snowday` action is tab-separated lines:
  s   unix now_min month day dow sun_el sun_az moon_el moon_az moon_phase sunrise_min sunset_min
      temp feels rh cloud wcode wspd gust wdir vis precip_mmh rain_mmh snow_cmh depth_cm
      roof d_roof car d_car walk d_walk road d_road bank d_bank   (cm, and cm per hour now)
      slush icicles fresh24_cm storm_cm last_plow_unix last_shovel_unix plows24 wet holiday
  h   start_min(from local midnight, may be negative) snow_mm,... rain_mm,... temp_c10,... depth_cm,...
      (one value per hour, the last 24 hours and the next 12)
  ev  plow_min,... shovel_min,...   (today's events, minutes after local midnight)

Run: uv run python -m sensecap.snowday [--host sensecap-snowday.local] [--print] [--once]
"""
import argparse
import asyncio
import logging
import math
import time
from dataclasses import dataclass, field
from datetime import datetime
from zoneinfo import ZoneInfo

import httpx

from .buoys import moon_pos, sun_pos
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.snowday")

UA = {"User-Agent": "sensecap-snowday/0.1"}
METEO = "https://api.open-meteo.com/v1/forecast"
LAT, LON, TZ = 43.6567, -70.2560, "America/New_York"   # Congress Street, Portland
METEO_EVERY, SEND_EVERY = 600.0, 60.0

PLOW_AT_CM = 5.0        # about 2 inches on the road brings the plow
CLEANUP_AT_CM = 1.5     # after the snow stops, a last pass if this much is left
PLOW_GAP_H = 1.0        # a route comes round about once an hour at most
SHOVEL_AT_CM = 2.5      # about an inch on the sidewalk, in shop hours
SHOP_OPEN, SHOP_CLOSE = 7, 19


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


# ---- the snow model ------------------------------------------------------------------------------------------
@dataclass
class Hour:
    t: float            # end of the hour (unix); the sums cover the hour before it
    snow_cm: float      # snowfall in the hour
    rain_mm: float      # rain in the hour
    temp: float         # deg C
    sun_el: float = 0.0
    cloud: float = 100.0
    wind: float = 0.0   # m/s


@dataclass
class Snow:
    roof: float = 0.0
    car: float = 0.0    # an open car that has stood there the whole time
    walk: float = 0.0
    road: float = 0.0
    bank: float = 0.0
    last_plow: float = 0.0
    last_shovel: float = 0.0
    last_snow: float = 0.0          # end of the last hour with snowfall
    plows: list = field(default_factory=list)
    shovels: list = field(default_factory=list)


def melt_rate(temp: float, sun_el: float, cloud: float, rain_mm: float, kind: str) -> float:
    """Depth lost to melting in cm per hour on one surface."""
    sun = max(0.0, math.sin(math.radians(max(sun_el, 0.0)))) * (1 - 0.75 * cloud / 100)
    m = 0.0
    if kind == "pave":                       # salted and sunlit pavement: works down to about -6 C
        m = 0.12 * max(0.0, temp + 6) + 0.8 * sun * (temp > -12)
    else:
        m = 0.25 * max(0.0, temp) + (0.6 * sun if temp > -4 else 0.0)
        if kind == "roof" and temp > -8:     # heat through the roof
            m += 0.03
        if kind == "bank":                   # piled, dirty and shaded: slower
            m *= 0.5
    if temp > 0.5:
        m += 0.12 * rain_mm                  # rain on snow
    return m


def step(s: Snow, h: Hour, frac: float = 1.0, events: bool = True) -> Snow:
    """Advance the surfaces by `frac` of hour `h` (in place); returns s."""
    snow = h.snow_cm * frac
    rain = h.rain_mm * frac
    if h.snow_cm > 0.05:
        s.last_snow = h.t
    # settling: fresh snow compacts a few percent an hour, more on a warm day
    settle = (0.012 + 0.01 * (h.temp > -2)) * frac
    for kind, attr in (("roof", "roof"), ("open", "car"), ("pave", "walk"), ("pave", "road"), ("bank", "bank")):
        v = getattr(s, attr) + snow
        v -= v * settle * (3 if attr == "road" else 1)   # traffic packs the road down
        if not (kind == "pave" and snow > 0.4 * frac):   # salt can't keep up in a steady snow
            v -= melt_rate(h.temp, h.sun_el, h.cloud, rain, kind) * frac
        if attr == "roof" and h.wind > 9 and h.temp < -3:
            v -= v * 0.03 * frac           # blown off
        setattr(s, attr, max(0.0, v))
    if not events:
        return s
    at = h.t - 3600 * (1 - frac)              # events in a part hour happen at its end
    local = datetime.fromtimestamp(at, ZoneInfo(TZ))
    snowing = h.snow_cm > 0.1
    since = (at - s.last_plow) / 3600
    if (s.road >= PLOW_AT_CM and since >= PLOW_GAP_H) or (
            not snowing and s.road >= CLEANUP_AT_CM and since >= 2 * PLOW_GAP_H and at - s.last_snow < 12 * 3600):
        s.bank += s.road * 0.8
        s.road = min(s.road, 0.4)
        s.last_plow = at
        s.plows.append(at)
    if SHOP_OPEN <= local.hour < SHOP_CLOSE and s.walk >= SHOVEL_AT_CM and at - s.last_shovel >= 1800:
        s.bank += s.walk * 0.4
        s.walk = 0.2
        s.last_shovel = at
        s.shovels.append(at)
    s.bank = min(s.bank, 90.0)
    return s


def replay(hours: list[Hour], now: float, start_depth_cm: float = 0.0) -> Snow:
    """Run the model over whole hours that ended by `now` and the elapsed part of the current hour."""
    s = Snow(roof=start_depth_cm, car=start_depth_cm, bank=start_depth_cm * 1.3)
    for h in hours:
        if h.t <= now:
            step(s, h)
        elif h.t - 3600 < now:
            step(s, h, (now - (h.t - 3600)) / 3600)
            break
    return s


def rates(s: Snow, h: Hour) -> dict:
    """How fast each surface is changing right now (cm per hour), with no plow or shovel."""
    t = Snow(roof=s.roof, car=s.car, walk=s.walk, road=s.road, bank=s.bank)
    step(t, h, 0.25, events=False)
    return {k: (getattr(t, k) - getattr(s, k)) / 0.25 for k in ("roof", "car", "walk", "road", "bank")}


def storm_total(hours: list[Hour], now: float) -> float:
    """Snow since the current or latest storm began: back from now until six dry hours in a row."""
    total, dry = 0.0, 0
    past = [h for h in hours if h.t <= now + 3600]
    for h in reversed(past):
        if h.snow_cm > 0.05:
            total += h.snow_cm
            dry = 0
        else:
            dry += 1
            if dry >= 6 and total > 0:
                break
            if dry >= 24:
                break
    return total


def holiday(d: datetime) -> bool:
    """Wreaths and lights on the street from the day after Thanksgiving to Epiphany."""
    if d.month == 12 or (d.month == 1 and d.day <= 6):
        return True
    if d.month == 11:
        first_thu = 1 + (3 - datetime(d.year, 11, 1).weekday()) % 7
        return d.day > first_thu + 21
    return False


# ---- fetching ------------------------------------------------------------------------------------------------
CURRENT = ("temperature_2m,apparent_temperature,relative_humidity_2m,precipitation,rain,showers,snowfall,snow_depth,"
           "weather_code,cloud_cover,wind_speed_10m,wind_direction_10m,wind_gusts_10m,visibility")
HOURLY = "temperature_2m,snowfall,rain,showers,precipitation,snow_depth,cloud_cover,wind_speed_10m"


async def fetch(http: httpx.AsyncClient) -> dict:
    r = await http.get(METEO, params=dict(latitude=LAT, longitude=LON, timezone=TZ, wind_speed_unit="ms",
                                          current=CURRENT, hourly=HOURLY, daily="sunrise,sunset",
                                          past_days=3, forecast_days=2), headers=UA, timeout=30)
    r.raise_for_status()
    return r.json()


def to_unix(s: str) -> float:
    return datetime.fromisoformat(s).replace(tzinfo=ZoneInfo(TZ)).timestamp()


def hours_from(j: dict) -> list[Hour]:
    hr = j.get("hourly") or {}
    out = []
    def g(k, i, d=0.0):
        col = hr.get(k) or []
        v = num(col[i]) if i < len(col) else None
        return d if v is None else v

    for i, ts in enumerate(hr.get("time") or []):
        t = to_unix(ts)
        rain = g("rain", i) + g("showers", i)
        out.append(Hour(t=t, snow_cm=g("snowfall", i), rain_mm=rain, temp=g("temperature_2m", i, 0.0),
                        sun_el=sun_pos(t - 1800, LAT, LON)[0], cloud=g("cloud_cover", i, 100.0),
                        wind=g("wind_speed_10m", i)))
    return out


def minute_of_day(t: float) -> float:
    d = datetime.fromtimestamp(t, ZoneInfo(TZ))
    return d.hour * 60 + d.minute + d.second / 60


def build(j: dict, now: float | None = None) -> tuple[list[str], dict]:
    now = time.time() if now is None else now
    d = datetime.fromtimestamp(now, ZoneInfo(TZ))
    midnight = d.replace(hour=0, minute=0, second=0, microsecond=0).timestamp()
    cur = j.get("current") or {}
    hours = hours_from(j)
    hr = j.get("hourly") or {}
    depths = [num(x) for x in (hr.get("snow_depth") or [])]
    start_depth = (depths[0] or 0.0) * 100 if depths else 0.0
    s = replay(hours, now, start_depth)
    nowh = next((h for h in hours if h.t > now), hours[-1] if hours else Hour(now, 0, 0, 0))
    temp = num(cur.get("temperature_2m"))
    snow15, rain15 = num(cur.get("snowfall")), (num(cur.get("rain")) or 0) + (num(cur.get("showers")) or 0)
    snow_rate = snow15 * 4 if snow15 is not None else nowh.snow_cm
    rain_rate = rain15 * 4 if cur else nowh.rain_mm
    wcode = num(cur.get("weather_code"))
    if wcode is not None and (71 <= wcode <= 77 or wcode in (85, 86)) and snow_rate < 0.05:
        snow_rate = 0.05                     # flurries the model rounds to nothing
    sun_el, sun_az = sun_pos(now, LAT, LON)
    moon_el, moon_az, phase = moon_pos(now, LAT, LON)
    rnow = Hour(now, snow_rate, rain_rate, temp if temp is not None else nowh.temp, sun_el,
                num(cur.get("cloud_cover")) or nowh.cloud, num(cur.get("wind_speed_10m")) or 0.0)
    dv = rates(s, rnow)
    rise = sset = None
    daily = j.get("daily") or {}
    for k, ts in enumerate(daily.get("time") or []):
        if ts == d.strftime("%Y-%m-%d"):
            rise = minute_of_day(to_unix(daily["sunrise"][k]))
            sset = minute_of_day(to_unix(daily["sunset"][k]))
    t = rnow.temp
    melting = any(v < -0.02 for v in dv.values()) and t > -6
    slush = int((s.road > 0.3 or s.walk > 0.3) and (t > 0.5 or (rain_rate > 0.1 and t > -1)))
    recent = [h for h in hours if now - 6 * 3600 < h.t <= now + 3600]
    melted_recently = any(h.temp > 0 and h.sun_el > 5 for h in recent)
    icicles = int(s.roof > 2 and t < 1.5 and melted_recently)
    fresh24 = sum(h.snow_cm for h in hours if now - 86400 < h.t <= now)
    storm = storm_total(hours, now)
    wet = int(rain_rate > 0.05 or any(h.rain_mm > 0.2 for h in hours if now - 2 * 3600 < h.t <= now))
    depth = num(cur.get("snow_depth"))
    plows24 = sum(1 for p in s.plows if p > now - 86400)
    fields = ["s", f(now, 0), f(minute_of_day(now)), str(d.month), str(d.day), str(d.weekday()), f(sun_el),
              f(sun_az), f(moon_el), f(moon_az), f(phase, 3), f(rise, 0), f(sset, 0),
              f(temp), f(num(cur.get("apparent_temperature"))), f(num(cur.get("relative_humidity_2m")), 0),
              f(num(cur.get("cloud_cover")), 0), f(wcode, 0), f(num(cur.get("wind_speed_10m"))),
              f(num(cur.get("wind_gusts_10m"))), f(num(cur.get("wind_direction_10m")), 0),
              f(num(cur.get("visibility")), 0), f((num(cur.get("precipitation")) or 0) * 4, 2), f(rain_rate, 2),
              f(snow_rate, 2), f(None if depth is None else depth * 100, 1)]
    for k in ("roof", "car", "walk", "road", "bank"):
        fields += [f(getattr(s, k), 2), f(dv[k], 3)]
    fields += [str(slush), str(icicles), f(fresh24, 1), f(storm, 1), f(s.last_plow, 0), f(s.last_shovel, 0),
               str(plows24), str(wet), str(int(holiday(d)))]
    # the last 24 hours and the next 12
    first = math.floor(now / 3600) * 3600 - 23 * 3600
    sel = [h for h in hours if first < h.t <= first + 36 * 3600]
    dmap = {to_unix(ts): v for ts, v in zip(hr.get("time") or [], depths)}
    start_min = (sel[0].t - 3600 - midnight) / 60 if sel else 0
    hline = ["h", f(start_min, 0), ",".join(f(h.snow_cm * 10, 0) for h in sel),
             ",".join(f(h.rain_mm, 1) for h in sel), ",".join(f(h.temp * 10, 0) for h in sel),
             ",".join(f(None if dmap.get(h.t) is None else dmap[h.t] * 100, 0) for h in sel)]
    ev = ["ev", ",".join(f((p - midnight) / 60, 0) for p in s.plows if p >= midnight),
          ",".join(f((p - midnight) / 60, 0) for p in s.shovels if p >= midnight)]
    msg = "\n".join("\t".join(x) for x in (fields, hline, ev))
    rec = dict(temp=temp, snow_cmh=round(snow_rate, 2), depth_cm=None if depth is None else round(depth * 100, 1),
               roof=round(s.roof, 1), car=round(s.car, 1), walk=round(s.walk, 1), road=round(s.road, 1),
               bank=round(s.bank, 1), storm_cm=round(storm, 1), plows24=plows24, slush=slush, icicles=icicles,
               melting=melting)
    return [msg], rec


# ---- main loop -----------------------------------------------------------------------------------------------
async def run(args):
    screen = None if args.print else Screen(args.host, "set_snowday", "sensecap-snowday")
    if screen:
        await screen.start()
    async with httpx.AsyncClient() as http:
        data, got, last_sent = None, 0.0, 0.0
        while True:
            if time.time() - got >= METEO_EVERY or data is None:
                try:
                    data = await fetch(http)
                    got = time.time()
                except Exception as exc:
                    log.info("open-meteo failed: %s", exc)
                    got = time.time() - METEO_EVERY + 60
            if data and time.time() - last_sent >= SEND_EVERY:
                msgs, rec = build(data)
                if screen:
                    ok = True
                    for m in msgs:
                        ok = ok and await screen.send(m)
                    if ok:
                        last_sent = time.time()
                        log.info("sent %s", rec)
                else:
                    print("----", time.strftime("%H:%M:%S"), rec)
                    print("\n".join(msgs))
                    last_sent = time.time()
                    if args.once:
                        return
            await asyncio.sleep(5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-snowday.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    args = ap.parse_args()
    setup_logging("snowday", console=not args.print)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
