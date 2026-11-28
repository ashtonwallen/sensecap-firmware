"""Current Portland, Maine weather from Open-Meteo (no key), as the `wx` line the Lighthouse and
Feeder firmwares read:  wx <TAB> tempF code is_day wind_mph wind_dir visibility_m sunrise_min sunset_min
"""
import logging

import httpx

log = logging.getLogger("sensecap.coastwx")
LAT, LON = 43.66, -70.26
URL = "https://api.open-meteo.com/v1/forecast"


def _minutes(iso: str) -> int:
    # "2026-11-27T06:48" (local time, timezone set below)
    hh, mm = iso.split("T")[1].split(":")[:2]
    return int(hh) * 60 + int(mm)


async def weather_line(http: httpx.AsyncClient) -> str | None:
    params = {
        "latitude": LAT, "longitude": LON,
        "current": "temperature_2m,weather_code,is_day,wind_speed_10m,wind_direction_10m,visibility",
        "daily": "sunrise,sunset", "temperature_unit": "fahrenheit", "wind_speed_unit": "mph",
        "timezone": "America/New_York", "forecast_days": 1,
    }
    try:
        r = await http.get(URL, params=params, timeout=20)
        r.raise_for_status()
        j = r.json()
        c, d = j["current"], j["daily"]
        vis = c.get("visibility")
        return "\t".join(str(v) for v in (
            "wx", round(c["temperature_2m"]), int(c["weather_code"]), int(c["is_day"]),
            round(c["wind_speed_10m"]), round(c["wind_direction_10m"]),
            round(vis) if vis is not None else 24000,
            _minutes(d["sunrise"][0]), _minutes(d["sunset"][0])))
    except Exception as exc:
        log.warning("weather fetch failed: %s", exc)
        return None
