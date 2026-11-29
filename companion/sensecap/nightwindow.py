"""Portland's observing nights from the Open-Meteo cloud forecast and computed sun and moon positions.

One message per update:
  night  start  observed  date-label  utc-offset-seconds
  best   first-slot  end-slot  label  detail
  moon   phase-thousandths  illuminated-percent  phase-name
  ev     code  unix-time            (SET CIV NAU AST ASTD NAUD CIVD RISE MRISE MSET)
  n      night-start  dark-start  dark-end  clear-dark-minutes  moon-percent  phase-thousandths
         mean-dark-cloud  best-label  date-label  bar   (bar: 28 half hours from 17:00, '-' sun above -12,
         '0'-'9' cloud tenths with the moon down, 'a'-'j' the same with the moon up, '?' no forecast)
  s      sun-el  sun-az  moon-el  moon-az  cloud  low  mid  high  temp-F  dew-F  wind-mph
The s lines are tonight's fifteen-minute slots from local noon to noon.
"""
import math
import time
from datetime import datetime, timedelta
from zoneinfo import ZoneInfo

from .buoys import moon_pos, sun_pos
from .observations import main

LAT, LON = 43.66, -70.26
ZONE = ZoneInfo("America/New_York")
FORECAST = "https://api.open-meteo.com/v1/forecast"
STEP = 15 * 60
NIGHTS = 7
HOURLY = ["cloud_cover", "cloud_cover_low", "cloud_cover_mid", "cloud_cover_high",
          "temperature_2m", "dew_point_2m", "wind_speed_10m"]
PHASES = ["NEW MOON", "WAXING CRESCENT", "FIRST QUARTER", "WAXING GIBBOUS",
          "FULL MOON", "WANING GIBBOUS", "LAST QUARTER", "WANING CRESCENT"]


def observing_day(now):
    here = datetime.fromtimestamp(now, ZONE)
    if here.hour < 12:
        here -= timedelta(days=1)
    noon = here.replace(hour=12, minute=0, second=0, microsecond=0)
    return noon, noon + timedelta(days=1)


def illumination(phase):
    return (1 - math.cos(2 * math.pi * phase)) / 2


def phase_name(phase):
    """Quarters, full and new only within about a day of the exact phase."""
    for q in range(4):
        if abs(phase - q / 4) <= 0.035 or (q == 0 and phase >= 0.965):
            return PHASES[q * 2]
    return PHASES[int(phase * 4) * 2 + 1]


def best_span(samples, stamps, now):
    """Choose the longest contiguous clear, dark, moon-down interval; then allow moonlight."""
    for moonless in (True, False):
        spans = []
        left = None
        for i, (sun, cloud, moon) in enumerate(samples):
            clear = stamps[i] + STEP > now and sun <= -18 and 0 <= cloud <= 35 and (not moonless or moon < 0)
            if clear and left is None:
                left = i
            if left is not None and (not clear or i == len(samples) - 1):
                right = i + int(clear)
                spans.append((left, right))
                left = None
        if spans:
            def quality(span):
                a, b = span
                seconds = stamps[b-1] + STEP - max(now, stamps[a])
                return seconds, -sum(s[1] for s in samples[a:b]) / (b-a)
            a, b = max(spans, key=quality)
            return a, b, moonless
    return 0, 0, False


def crossings(start, end):
    """Times the sun and moon cross the usual thresholds, found minute by minute."""
    found = []
    sun_marks = [(-0.833, "SET", "RISE"), (-6, "CIV", "CIVD"), (-12, "NAU", "NAUD"), (-18, "AST", "ASTD")]
    prev_sun = sun_pos(start, LAT, LON)[0]
    prev_moon = moon_pos(start, LAT, LON)[0]
    for t in range(start + 60, end + 1, 60):
        sun = sun_pos(t, LAT, LON)[0]
        moon = moon_pos(t, LAT, LON)[0]
        for level, down, up in sun_marks:
            if prev_sun >= level > sun:
                found.append((down, t))
            elif prev_sun < level <= sun:
                found.append((up, t))
        if prev_moon >= -0.83 > moon:
            found.append(("MSET", t))
        elif prev_moon < -0.83 <= moon:
            found.append(("MRISE", t))
        prev_sun, prev_moon = sun, moon
    return found


def hourly_lookup(data):
    rows = {}
    for i, stamp in enumerate(data["time"]):
        rows[stamp] = {k: data[k][i] for k in HOURLY}
    return rows


def value(row, key, missing=-1):
    v = row.get(key) if row else None
    return missing if v is None else int(round(v))


def night_samples(rows, start, end):
    stamps = list(range(start, end, STEP))
    samples = []
    for stamp in stamps:
        center = stamp + STEP // 2
        row = rows.get(center // 3600 * 3600)
        sun_el, sun_az = sun_pos(center, LAT, LON)
        moon_el, moon_az, _ = moon_pos(center, LAT, LON)
        samples.append((sun_el, sun_az, moon_el, moon_az, value(row, "cloud_cover"),
                        value(row, "cloud_cover_low"), value(row, "cloud_cover_mid"),
                        value(row, "cloud_cover_high"), value(row, "temperature_2m", -999),
                        value(row, "dew_point_2m", -999), value(row, "wind_speed_10m")))
    return stamps, samples


def span_label(stamps, a, b, now):
    first = datetime.fromtimestamp(max(stamps[a], now), ZONE)
    last = datetime.fromtimestamp(stamps[b-1] + STEP, ZONE)
    return f"{first:%H:%M} - {last:%H:%M}"


def night_line(rows, noon, now):
    start, end = int(noon.timestamp()), int((noon + timedelta(days=1)).timestamp())
    stamps, samples = night_samples(rows, start, end)
    simple = [(s[0], s[4], s[2]) for s in samples]
    dark = [stamps[i] for i, s in enumerate(samples) if s[0] <= -18]
    dark_a, dark_b = (dark[0], dark[-1] + STEP) if dark else (0, 0)
    clear = sum(STEP for i, s in enumerate(samples) if s[0] <= -18 and 0 <= s[4] <= 35 and stamps[i] + STEP > now)
    clouds = [s[4] for s in samples if s[0] <= -18 and s[4] >= 0]
    mean = round(sum(clouds) / len(clouds)) if clouds else -1
    a, b, _ = best_span(simple, stamps, now)
    best = span_label(stamps, a, b, now) if b else "NONE"
    phase = moon_pos(start + 43200, LAT, LON)[2]
    bar = []
    first = int(noon.replace(hour=17).timestamp())
    for k in range(28):
        i = (first + k * 1800 - start) // STEP
        pair = samples[i:i + 2]
        sun = max(p[0] for p in pair)
        cloud = max(p[4] for p in pair)
        moon = max(p[2] for p in pair)
        if sun > -12:
            bar.append("-")
        elif cloud < 0:
            bar.append("?")
        else:
            bar.append(chr((ord("a") if moon > 0 else ord("0")) + min(9, cloud // 10)))
    label = f"{noon:%a %d}".upper()
    return (f"n\t{start}\t{dark_a}\t{dark_b}\t{clear // 60}\t{round(illumination(phase) * 100)}\t"
            f"{round(phase * 1000) % 1000}\t{mean}\t{best}\t{label}\t{''.join(bar)}")


def message(data, now):
    rows = hourly_lookup(data)
    noon, end = observing_day(now)
    start = int(noon.timestamp())
    stamps, samples = night_samples(rows, start, int(end.timestamp()))
    if not any(s[4] >= 0 for s in samples):
        raise ValueError("No cloud forecast for the observing night")
    simple = [(s[0], s[4], s[2]) for s in samples]
    a, b, moonless = best_span(simple, stamps, now)
    if b:
        label = span_label(stamps, a, b, now)
        detail = ("MOON DOWN" if moonless else "MOONLIGHT") + " / CLOUDS UP TO 35%"
    else:
        label = "NONE FORECAST"
        detail = "DARK SKY / CLOUDS UP TO 35%"
    offset = int(datetime.fromtimestamp(now, ZONE).utcoffset().total_seconds())
    phase = moon_pos(now, LAT, LON)[2]
    result = [f"night\t{start}\t{now}\t" + f"{noon:%b %d}".upper() + f"\t{offset}",
              f"best\t{a}\t{b}\t{label}\t{detail}",
              f"moon\t{round(phase * 1000) % 1000}\t{round(illumination(phase) * 100)}\t{phase_name(phase)}"]
    result.extend(f"ev\t{code}\t{t}" for code, t in crossings(start, int(end.timestamp())))
    for k in range(NIGHTS):
        result.append(night_line(rows, noon + timedelta(days=k), now))
    result.extend("s\t" + "\t".join(str(round(v)) for v in s) for s in samples)
    return "\n".join(result)


async def fetch(http):
    response = await http.get(FORECAST, params={
        "latitude": LAT, "longitude": LON, "hourly": ",".join(HOURLY), "timeformat": "unixtime",
        "timezone": "GMT", "past_days": 1, "forecast_days": NIGHTS + 2,
        "temperature_unit": "fahrenheit", "wind_speed_unit": "mph"})
    response.raise_for_status()
    return [message(response.json()["hourly"], int(time.time()))]


if __name__ == "__main__":
    main("nightwindow", fetch, 900)
