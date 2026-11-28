"""Active links and source observation time from NASA/JPL Deep Space Network Now."""
import time
from collections import defaultdict
from datetime import UTC, datetime
from xml.etree import ElementTree

from .common import clean
from .observations import main

FEED = "https://eyes.nasa.gov/dsn/data/dsn.xml"
SITES = {"gdscc": 0, "mdscc": 1, "cdscc": 2}
MISSIONS = {"JNO": "Juno", "M01O": "Mars Odyssey", "MRO": "Mars Recon Orbiter",
            "VGR1": "Voyager 1", "VGR2": "Voyager 2", "NHPC": "New Horizons",
            "EURC": "Europa Clipper", "JWST": "James Webb", "MEX": "Mars Express",
            "STA": "STEREO A", "LRO": "Lunar Recon Orbiter", "KPLO": "Danuri"}


def format_rate(value):
    for unit, scale in (("MBPS", 1e6), ("KBPS", 1e3), ("BPS", 1)):
        if value >= scale:
            return f"{value / scale:.3g} {unit}"
    return ""


def snapshot(xml, now):
    root = ElementTree.fromstring(xml)
    sites, observations, lines = set(), [], []
    site = None
    for item in root:
        if item.tag == "station":
            site = SITES.get(item.get("name"))
            if site is not None:
                sites.add(site)
                observations.append(int(item.attrib["timeUTC"]) // 1000)
        elif item.tag == "dish" and site is not None:
            signals = defaultdict(list)
            for sig in item:
                if sig.tag in ("upSignal", "downSignal") and sig.get("active") == "true":
                    signals[sig.get("spacecraft") or "Unknown"].append(sig)
            for craft, channels in signals.items():
                tx = any(s.tag == "upSignal" for s in channels)
                rx = any(s.tag == "downSignal" for s in channels)
                direction = "TX/RX" if tx and rx else "TX" if tx else "RX"
                band = "/".join(sorted({s.get("band") for s in channels if s.get("band")}))
                rate = max((float(s.get("dataRate") or 0) for s in channels if s.tag == "downSignal"), default=0)
                elevation = round(float(item.get("elevationAngle") or 0))
                lines.append("\t".join(("link", str(site), clean(item.get("name"), 8),
                                       clean(MISSIONS.get(craft, craft), 20), direction,
                                       clean(band, 6), format_rate(rate), str(elevation))))
    if len(sites) != len(SITES):
        raise ValueError("Incomplete DSN station snapshot")
    observed = min(observations)
    stamp = datetime.fromtimestamp(observed, UTC).strftime("%b %d %H:%M").upper()
    return "\n".join([f"observation\t{stamp}\t{max(0, int(now) - observed)}", *lines])


async def fetch(http):
    now = time.time()
    response = await http.get(FEED, params={"r": int(now // 15)})
    response.raise_for_status()
    return [snapshot(response.content, now)]


if __name__ == "__main__":
    main("dsn", fetch, 30)
