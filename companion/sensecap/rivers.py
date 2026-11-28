"""Maine river gauges: instantaneous flow, stage and a 24-hour discharge trace."""
from datetime import UTC, datetime
import math
import time

from .transit_feeds import main

API = "https://api.waterdata.usgs.gov/ogcapi/v1/collections/continuous/items"
GAUGES = ("01014000", "01018500", "01034500", "01049265", "01059000", "01064140", "01066000")


def iso(stamp):
    return datetime.fromtimestamp(stamp, UTC).strftime("%Y-%m-%dT%H:%M:%SZ")


def pack(features, now):
    readings = {site: {"00060": {}, "00065": {}} for site in GAUGES}
    start = (now // 1800 - 47) * 1800
    for item in features:
        p = item["properties"]
        station = p["monitoring_location_id"].removeprefix("USGS-")
        code = p["parameter_code"]
        if station not in readings or code not in readings[station]:
            continue
        if p["unit_of_measure"] != {"00060": "ft^3/s", "00065": "ft"}[code]:
            continue
        try:
            ts = int(datetime.fromisoformat(p["time"]).timestamp())
            value = float(p["value"])
        except (TypeError, ValueError):
            continue
        if math.isfinite(value) and start <= ts <= now:
            readings[station][code][ts] = value
    out = [f"feed\t{now}"]
    for idx, station in enumerate(GAUGES):
        flow, stage = readings[station]["00060"], readings[station]["00065"]
        ft, ht = max(flow, default=0), max(stage, default=0)
        history = ["-"] * 48
        for ts, val in sorted(flow.items()):
            history[(ts - start) // 1800] = f"{val:.3f}"
        out.append(f"g\t{idx}\t{ft}\t{flow.get(ft, 0):.3f}\t{ht}\t{stage.get(ht, 0):.2f}\t" + ",".join(history))
    return "\n".join(out)


async def fetch(client):
    """Fetch observed discharge and gauge height from seven USGS Maine stations."""
    now = int(time.time())
    params = {"f": "json", "monitoring_location_id": ",".join("USGS-" + site for site in GAUGES),
              "parameter_code": "00060,00065", "datetime": iso(now - 86400) + "/" + iso(now), "limit": 2000}
    features = []
    url = API
    while url:
        response = await client.get(url, params=params)
        response.raise_for_status()
        page = response.json()
        features.extend(page["features"])
        url = next((link["href"] for link in page.get("links", []) if link["rel"] == "next"), None)
        params = None
    return pack(features, now)


if __name__ == "__main__":
    main("rivers", fetch, 600)
