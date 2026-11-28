"""Boston subway and commuter-rail vehicle observations from the MBTA V3 API."""
from datetime import datetime
import time

from .common import clean
from .transit_feeds import main

API = "https://api-v3.mbta.com"
GROUPS = {"Red": 0, "Mattapan": 0, "Orange": 1, "Blue": 2,
          "Green-B": 3, "Green-C": 3, "Green-D": 3, "Green-E": 3}
STATUS = {"IN_TRANSIT_TO": "NEXT", "INCOMING_AT": "NEARING", "STOPPED_AT": "AT"}


def relation(item, name):
    return ((item.get("relationships", {}).get(name, {}).get("data") or {}).get("id") or "")


def vehicles(payload, now):
    included = {(row["type"], row["id"]): row["attributes"] for row in payload.get("included", [])}
    rows = [f"feed\t{now}"]
    for item in payload["data"]:
        a = item["attributes"]
        route = relation(item, "route")
        if route not in GROUPS and not route.startswith("CR-"):
            continue
        try:
            stamp = int(datetime.fromisoformat(a["updated_at"]).timestamp())
            lat, lon = float(a["latitude"]), float(a["longitude"])
        except (TypeError, KeyError, ValueError):
            continue
        if not (0 <= now - stamp < 600 and 41.3 < lat < 43.2 and -72.3 < lon < -70.4):
            continue
        if a.get("revenue") == "NON_REVENUE":
            continue
        trip = included.get(("trip", relation(item, "trip")), {})
        stop = included.get(("stop", relation(item, "stop")), {})
        name = route.removeprefix("CR-")
        name = {"NewBedford": "New Bedford", "Newburyport": "Newburyport/Rockport"}.get(name, name)
        stop_name = stop.get("name") or ""
        status = STATUS.get(a.get("current_status"), "")
        at_stop = f"{status} {stop_name}".strip() if stop_name else ""
        number = (trip.get("name") if route.startswith("CR-") else a.get("label")) or item["id"]
        fields = ["v", item["id"], GROUPS.get(route, 4), round((lat - 42) * 10000),
                  round((lon + 71) * 10000), stamp, name, number, trip.get("headsign") or "", at_stop]
        rows.append("v\t" + "\t".join(clean(str(v), 48).upper() for v in fields[1:]))
    return "\n".join(rows)


async def fetch(client):
    """Fetch live MBTA subway and commuter-rail positions, destinations and stops."""
    response = await client.get(f"{API}/vehicles", params={"filter[route_type]": "0,1,2", "include": "trip,stop"})
    response.raise_for_status()
    return vehicles(response.json(), int(time.time()))


if __name__ == "__main__":
    main("mbta", fetch, 20)
