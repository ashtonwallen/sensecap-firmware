"""Feeds the Open Cameras firmware (opencams.yaml) through the shared picture relay (picrelay.py): public
still-image webcams, one at a time, each with its real image age and STALE when it has stopped changing.

  Maine DOT traffic cameras   New England 511's public camera list and stills (newengland511.org/map/Cctv/<id>),
                              the same ones its map shows; list cached for a week. 511 gives no capture time,
                              so the age counts from when this PC saw the picture change (kept across restarts).
  NPS air quality cameras     www.nps.gov/featurecontent/ard/webcams/images/<park>.jpg, with the capture time
                              from the park list NPSsitelist.txt (National Park Service, public domain)
  NPS webcams                 the still behind each www.nps.gov/media/webcam/view.htm page, aged by its
                              Last-Modified time
The camera on screen is fetched every minute, the others every 15 minutes. Portland Head Light has no public
still image (only third-party video streams), so it is not here.

Run: uv run python -m sensecap.opencams [--host sensecap-opencams.local] [--print] [--once [--save DIR]]
"""
import datetime as dt
import hashlib
import html
import json
import re

from . import picrelay
from .picrelay import Fetcher, Shot, Source

NE511 = "https://newengland511.org"
NPS = "https://www.nps.gov"

# (name, place, kind, ref): kind 511 = location text on New England 511; aq = NPS air quality park code;
# nps = NPS webcam page id.
CAMS = [
    ("PORTLAND, I-295", "Portland, Maine", "511", "I-295 Mile 05 NB (Portland)"),
    ("SOUTH PORTLAND, I-295", "South Portland, Maine", "511", "I-295 Mile 03 SB (South Portland)"),
    ("BRUNSWICK, ROUTE 1", "Brunswick, Maine", "511", "RT1 Mile 77 NB (Brunswick)"),
    ("WISCASSET, ROUTE 1", "Wiscasset, Maine", "511", "Rt 1 Mile 095 (Wiscasset)"),
    ("ROCKLAND FERRY", "Rockland, Maine", "511", "Rockland Terminal approach"),
    ("VERONA ISLAND, ROUTE 1", "Verona Island, Maine", "511", "RT1 Mile 172 SB (Verona Island)"),
    ("BANGOR, I-95", "Bangor, Maine", "511", "I-95 Mile 180 NB (Bangor)"),
    ("MONSON, ROUTE 6", "Monson, Maine", "511", "Rt6 Monson (RWIS)"),
    ("FRYEBURG, ROUTE 302", "Fryeburg, Maine", "511", "RT 302 Mile 53 EB (Fryeburg)"),
    ("CARIBOU, ROUTE 1", "Caribou, Maine", "511", "RT1 Mile 460 (Caribou)"),
    ("ACADIA", "Acadia National Park, Maine", "aq", "acad"),
    ("BUNKER HILL, LOOKING EAST", "Boston, Massachusetts", "nps", "B157B8BD-C808-C652-965AA8D1EC0CCCA4"),
    ("DORCHESTER HEIGHTS, EAST", "Boston, Massachusetts", "nps", "5A35A7A4-0CCF-4AF4-A02A-545094FB42E1"),
    ("GRAND CANYON", "Grand Canyon NP, Arizona", "aq", "grca"),
]
STALE = {"511": 2 * 3600, "aq": 3 * 3600, "nps": 12 * 3600}
TZ = {"EST": -5, "EDT": -4, "CST": -6, "CDT": -5, "MST": -7, "MDT": -6, "PST": -8, "PDT": -7,
      "AKST": -9, "AKDT": -8, "HST": -10}
DIRS = {"NB": "NORTHBOUND", "SB": "SOUTHBOUND", "EB": "EASTBOUND", "WB": "WESTBOUND"}


class OpenCams(Source):
    name = "opencams"
    title = "OPEN CAMERAS"
    slots = [c[3] for c in CAMS]

    def interval(self, i, on_screen):
        return 60 if on_screen else 900

    async def fetch(self, f: Fetcher, i: int):
        name, place, kind, ref = CAMS[i]
        if kind == "511":
            return await self._ne511(f, name, place, ref)
        if kind == "aq":
            return await self._aq(f, name, place, ref)
        return await self._nps(f, name, place, ref)

    async def _ne511(self, f, name, place, ref):
        q = json.dumps({"columns": [{"data": "state", "name": "", "search": {"value": "Maine"}}],
                        "start": 0, "length": 400})
        cams = (await f.json(f"{NE511}/List/GetData/Cameras", 7 * 86400, query=q))["data"]
        cam = next((c for c in cams if c.get("location", "").strip() == ref), None)
        if not cam or not cam.get("images"):
            picrelay.log.info("511 camera not listed any more: %s", ref)
            return None
        img = cam["images"][0]
        if img.get("disabled") or img.get("blocked"):
            return None
        im, body, _ = await f.image(NE511 + img["imageUrl"], 50)
        road = cam.get("roadway") or ""
        m = re.search(r"\b(NB|SB|EB|WB)\b", ref)
        subs = [place, f"{road} {DIRS[m.group(1)]}" if m else road]
        return Shot(im, hashlib.sha1(body).hexdigest(), name, place, taken=None, style="A", stale_after=STALE["511"],
                    title=name, subs=subs,
                    body="Maine DOT traffic camera. 511 gives no capture time, so the age counts from when this PC "
                         "last saw the picture change.",
                    credit="MAINE DOT VIA NEW ENGLAND 511", max_crop=0.25, trim_bands=True)

    async def _aq(self, f, name, place, park):
        lst = await f.get(f"{NPS}/featurecontent/ard/webcams/json/NPSsitelist.txt", 600)
        text = lst[0].decode("utf-8", "replace")
        m = re.search(r'"abbr":"%s".*?"imagedate":"([^"]+)"' % re.escape(park), text)
        taken = None
        if m:
            mm = re.match(r"(\d+)/(\d+)/(\d+) (\d+):(\d+) (AM|PM) (\w+)", m.group(1))
            if mm and mm.group(7) in TZ:
                mo, d, y, hh, mi, ap, tz = mm.groups()
                h = int(hh) % 12 + (12 if ap == "PM" else 0)
                t = dt.datetime(int(y), int(mo), int(d), h, int(mi), tzinfo=dt.timezone(dt.timedelta(hours=TZ[tz])))
                taken = int(t.timestamp())
        im, body, _ = await f.image(f"{NPS}/featurecontent/ard/webcams/images/{park}.jpg", 50)
        return Shot(im, hashlib.sha1(body).hexdigest(), name, place, taken=taken, style="A",
                    stale_after=STALE["aq"], title=name, subs=[place],
                    body="National Park Service air quality camera. The time is the park's own capture time.",
                    credit="NATIONAL PARK SERVICE", max_crop=0.25, trim_bands=True)

    async def _nps(self, f, name, place, cam_id):
        page, _ = await f.get(f"{NPS}/media/webcam/view.htm", 86400, id=cam_id)
        m = re.search(r'id="webcamRefreshImage"\s*src="([^"]+)"', page.decode("utf-8", "replace"))
        if not m:
            return None
        url = html.unescape(m.group(1))
        url = url if url.startswith("http") else NPS + url
        im, body, meta = await f.image(url, 50)
        return Shot(im, hashlib.sha1(body).hexdigest(), name, place, taken=meta.get("last_modified") or None,
                    style="A", stale_after=STALE["nps"], title=name, subs=[place],
                    body="National Park Service webcam. The age comes from the image file's own time.",
                    credit="NATIONAL PARK SERVICE", max_crop=0.25, trim_bands=True)


def main():
    picrelay.run_main(OpenCams())


if __name__ == "__main__":
    main()
