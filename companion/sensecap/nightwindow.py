"""A Portland observing night, sampled every fifteen minutes in actual elapsed time."""
import time
from datetime import datetime, timedelta
from zoneinfo import ZoneInfo

from .buoys import moon_pos, sun_pos
from .observations import main

LAT, LON = 43.66, -70.26
ZONE = ZoneInfo("America/New_York")
FORECAST = "https://api.open-meteo.com/v1/forecast"
STEP = 15 * 60


def observing_day(now):
    here = datetime.fromtimestamp(now, ZONE)
    if here.hour < 12 and sun_pos(now, LAT, LON)[0] < -18:
        here -= timedelta(days=1)
    noon = here.replace(hour=12, minute=0, second=0, microsecond=0)
    return noon, noon + timedelta(days=1)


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


def message(data, now):
    start, end = observing_day(now)
    clouds = dict(zip(data["time"], data["cloud_cover"]))
    stamps = list(range(int(start.timestamp()), int(end.timestamp()), STEP))
    samples, ticks = [], []
    for i, stamp in enumerate(stamps):
        center = stamp + STEP // 2
        cloud = clouds.get(center // 3600 * 3600)
        sun = sun_pos(center, LAT, LON)[0]
        moon = moon_pos(center, LAT, LON)[0]
        samples.append((sun, -1 if cloud is None else int(cloud), moon))
        local = datetime.fromtimestamp(stamp, ZONE)
        if local.minute == 0 and local.hour % 4 == 0:
            ticks.append(f"tick\t{i}\t{local:%H}")
    if not any(cloud >= 0 for _, cloud, _ in samples):
        raise ValueError("No cloud forecast for the observing night")
    a, b, moonless = best_span(samples, stamps, now)
    if b:
        first = datetime.fromtimestamp(max(stamps[a], now), ZONE)
        last = datetime.fromtimestamp(stamps[b-1] + STEP, ZONE)
        label = f"{first:%H:%M} - {last:%H:%M}"
        detail = ("MOON DOWN" if moonless else "MOONLIGHT") + " / CLOUDS UP TO 35%"
    else:
        label = "NONE FORECAST"
        detail = "DARK SKY / CLOUDS UP TO 35%"
    result = [f"night\t{stamps[0]}\t{now}\t{start:%b %d}  LOCAL TIME",
              f"best\t{a}\t{b}\t{label}\t{detail}", *ticks]
    result.extend(f"s\t{round(sun)}\t{cloud}\t{round(moon)}" for sun, cloud, moon in samples)
    return "\n".join(result)


async def fetch(http):
    response = await http.get(FORECAST, params={"latitude": LAT, "longitude": LON, "hourly": "cloud_cover",
                              "timeformat": "unixtime", "timezone": "GMT", "past_days": 1, "forecast_days": 3})
    response.raise_for_status()
    return [message(response.json()["hourly"], int(time.time()))]


if __name__ == "__main__":
    main("nightwindow", fetch, 900)
