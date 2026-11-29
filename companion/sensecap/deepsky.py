"""Feeds the Deep Sky firmware (deepsky.yaml) through the shared picture relay (picrelay.py). Four pictures:

  APOD    NASA Astronomy Picture of the Day   api.nasa.gov/planetary/apod (key: nasa_api_key in the
          gitignored firmware/secrets.yaml if present, else DEMO_KEY; asked at most every 3 hours, each
          day's answer cached). Images are credited as APOD gives them; some belong to their photographers.
  SUN     NASA Solar Dynamics Observatory, latest AIA 171 image   sdo.gsfc.nasa.gov/assets/img/latest/
          (NASA/SDO and the AIA science team, public domain), every 15 minutes
  MARS    Perseverance's newest Mastcam-Z picture from NASA's raw image feed   mars.nasa.gov/rss/api
          (NASA/JPL-Caltech/ASU raw images), every 3 hours; Curiosity's when that feed fails
  EARTH   DSCOVR/EPIC natural-colour Earth   epic.gsfc.nasa.gov/api/natural (NASA EPIC Team, public
          domain), every 2 hours; the newest image that shows the Americas when there is one

Run: uv run python -m sensecap.deepsky [--host sensecap-deepsky.local] [--print] [--once [--save DIR]]
"""
import datetime as dt
import html
import math
import re

from . import picrelay
from .common import clean, secret
from .picrelay import Fetcher, Shot, Source

APOD = "https://api.nasa.gov/planetary/apod"
APOD_PAGE = "https://science.nasa.gov/apod/"     # where apod.nasa.gov now redirects
SDO = "https://sdo.gsfc.nasa.gov/assets/img/latest/latest_1024_0171.jpg"
M2020 = "https://mars.nasa.gov/rss/api/"
MSL = "https://mars.nasa.gov/api/v1/raw_image_items/"
EPIC = "https://epic.gsfc.nasa.gov"


def nasa_key() -> str:
    try:
        return secret("nasa_api_key")
    except (KeyError, OSError):
        return "DEMO_KEY"


def _iso(s: str) -> int:
    d = dt.datetime.fromisoformat(s.replace("Z", "+00:00"))
    return int((d if d.tzinfo else d.replace(tzinfo=dt.timezone.utc)).timestamp())


class DeepSky(Source):
    name = "deepsky"
    title = "DEEP SKY"
    slots = ["apod", "sun", "mars", "earth"]

    def interval(self, i, on_screen):
        return {0: 3 * 3600, 1: 900, 2: 3 * 3600, 3: 2 * 3600}[i]

    async def fetch(self, f: Fetcher, i: int):
        return await [self.apod, self.sun, self.mars, self.earth][i](f)

    async def apod(self, f: Fetcher):
        today = dt.datetime.now(dt.timezone(dt.timedelta(hours=-5))).date()
        for back in range(8):
            day = today - dt.timedelta(days=back)
            d = None
            try:   # a finished day never changes; today may still be coming
                d = await f.json(APOD, 10 ** 9 if back else 3 * 3600, api_key=nasa_key(), date=day.isoformat(),
                                 thumbs="true")
            except Exception:
                pass
            url = (d or {}).get("url") if (d or {}).get("media_type") == "image" else (d or {}).get("thumbnail_url")
            if not url or "logo" in url or (d or {}).get("title") == "NASA Science":
                # APOD moved to science.nasa.gov and the API has been returning a placeholder for new days:
                # read today's entry from the official page instead.
                d = await self._apod_page(f) if back == 0 else None
                url = (d or {}).get("url")
            if not url:
                continue
            im, _, _ = await f.image(url, 10 ** 9)
            noon = int(dt.datetime(day.year, day.month, day.day, 12, tzinfo=dt.timezone.utc).timestamp())
            owner = clean(d.get("copyright", ""), 80).strip()
            return Shot(im, url, "PICTURE OF THE DAY", "APOD", taken=noon, style="D", title=d.get("title", ""),
                        subs=["ASTRONOMY PICTURE OF THE DAY"], body=d.get("explanation", ""),
                        credit=(f"IMAGE: {owner}. " if owner else "IMAGE: NASA. ") + "APOD.NASA.GOV",
                        max_crop=0.22)
        return None

    async def _apod_page(self, f: Fetcher) -> dict | None:
        try:
            body, _ = await f.get(APOD_PAGE, 3 * 3600)
        except Exception:
            return None
        s = body.decode("utf-8", "replace")
        i = s.find("<strong>Explanation")
        if i < 0:
            return None

        def text(seg):
            seg = re.sub(r"<(script|style)[^>]*>.*?</\1>", "", seg, flags=re.S)
            seg = html.unescape(re.sub(r"<[^>]+>", "|", seg))
            return [re.sub(r"\s+", " ", t).strip() for t in seg.split("|") if t.strip()]

        before, after = text(s[max(0, i - 6000): i]), text(s[i: i + 9000])
        title = before[-1] if before else ""
        expl, credit = [], ""
        for t in after[1:]:
            if t.startswith("Tomorrow's Picture"):
                break
            expl.append(t)
        if "Credit" in after:
            k = after.index("Credit") + 1
            credit = " ".join(after[k:k + 8]).split("Authors")[0].strip(" ,")
            credit = re.sub(r"\s+([,.;:)])", r"\1", credit)
        imgs = [(abs(m.start() - i), m.group(0)) for m in re.finditer(
            r"https://assets\.science\.nasa\.gov/dynamicimage/assets/science/cds/apod/apod/\d{4}/\w+/[^\"'?\s]+?"
            r"\.(?:jpe?g|png)", s)]
        if not imgs or not title:
            return None
        expl = re.sub(r"\s+([,.;:)])", r"\1", " ".join(expl)).replace("( ", "(")
        return {"title": title, "url": min(imgs)[1] + "?w=1600", "explanation": expl, "copyright": credit}

    async def sun(self, f: Fetcher):
        im, body, meta = await f.image(SDO, 600)
        taken = meta.get("last_modified") or None
        return Shot(im, f"{SDO}#{meta.get('etag') or hash(body)}", "THE SUN", "SDO", taken=taken, style="A",
                    stale_after=6 * 3600, title="THE SUN RIGHT NOW",
                    subs=["SDO AIA, 171 ANGSTROM ULTRAVIOLET"],
                    body="Iron gas near a million degrees in the Sun's outer atmosphere, the corona. The bright "
                         "loops follow magnetic field lines rising from active regions; dark patches are "
                         "coronal holes where the field opens into space.",
                    credit="NASA/SDO AND THE AIA SCIENCE TEAM",
                    crop=(0.06, 0.06, 0.94, 0.94), max_crop=0)   # trims the burned-in label line

    async def mars(self, f: Fetcher):
        try:
            return await self._perseverance(f)
        except Exception as exc:
            picrelay.log.info("Perseverance feed: %s; trying Curiosity", exc)
            return await self._curiosity(f)

    async def _perseverance(self, f: Fetcher):
        d = await f.json(M2020, 3 * 3600 - 60, feed="raw_images", category="mars2020", feedtype="json", num="50",
                         page="0", order="sol desc", search="|MCZ_LEFT")
        imgs = [x for x in d["images"] if x.get("sample_type") == "Full"]

        def score(x):
            w, h = (int(v) for v in re.findall(r"\d+", x["extended"].get("dimension", "0,0"))[:2])
            try:
                el = float(x["extended"].get("mastEl"))
            except (TypeError, ValueError):
                el = -90
            return (x["sol"], w >= 1000 and 0.6 < w / max(h, 1) < 1.9, -15 < el < 30, x["date_taken_utc"])

        x = max(imgs, key=score)
        url = x["image_files"]["large"]
        im, _, _ = await f.image(url, 10 ** 9)
        taken = _iso(x["date_taken_utc"][:19])
        cap = re.sub(r"\s+", " ", x.get("caption", "")).strip()
        cap = re.sub(r"This image was acquired on .*$", "", cap).strip()
        return Shot(im, url, f"MARS, SOL {x['sol']}", "PERSEVERANCE", taken=taken, style="D",
                    title=f"PERSEVERANCE, SOL {x['sol']}", subs=["MASTCAM-Z LEFT, RAW IMAGE"], body=cap,
                    credit=x.get("credit") or "NASA/JPL-CALTECH/ASU", max_crop=0.2)

    async def _curiosity(self, f: Fetcher):
        d = await f.json(MSL, 3 * 3600 - 60, order="sol desc", per_page="50", page="0",
                         condition_1="msl:mission", condition_2="mast:instrument", condition_3="full:sample_type")
        x = max(d["items"], key=lambda x: (x["sol"], x.get("date_taken", "")))
        url = x["url"]
        im, _, _ = await f.image(url, 10 ** 9)
        return Shot(im, url, f"MARS, SOL {x['sol']}", "CURIOSITY", taken=_iso(x["date_taken"]), style="D",
                    title=f"CURIOSITY, SOL {x['sol']}", subs=[clean(x.get("instrument", "MASTCAM"), 37)],
                    body=re.sub(r"<[^>]+>", " ", x.get("description", "")), credit="NASA/JPL-CALTECH/MSSS",
                    max_crop=0.2)

    async def earth(self, f: Fetcher):
        lst = await f.json(f"{EPIC}/api/natural", 2 * 3600 - 60)
        if not lst:
            return None
        newest_day = max(x["date"][:10] for x in lst)
        day = [x for x in lst if x["date"][:10] == newest_day]
        america = [x for x in day if -130 < x["centroid_coordinates"]["lon"] < -40]
        x = max(america or day, key=lambda x: x["date"])
        y, m, dd = x["date"][:10].split("-")
        url = f"{EPIC}/archive/natural/{y}/{m}/{dd}/jpg/{x['image']}.jpg"
        im, _, _ = await f.image(url, 10 ** 9)
        taken = int(dt.datetime.fromisoformat(x["date"]).replace(tzinfo=dt.timezone.utc).timestamp())
        p = x["dscovr_j2000_position"]
        km = math.sqrt(p["x"] ** 2 + p["y"] ** 2 + p["z"] ** 2)
        c = x["centroid_coordinates"]
        where = f"{abs(c['lat']):.0f}{'N' if c['lat'] >= 0 else 'S'} {abs(c['lon']):.0f}{'E' if c['lon'] >= 0 else 'W'}"
        return Shot(im, url, "EARTH", "DSCOVR", taken=taken, style="A", title="THE WHOLE EARTH",
                    subs=[f"DSCOVR EPIC, {km / 1e6:.1f} MILLION KM AWAY", f"CENTRED ON {where}"],
                    body="The sunlit side of the Earth from DSCOVR, which hangs between the Earth and the Sun at "
                         "the L1 point. EPIC takes a set of pictures every one to two hours; they reach the "
                         "archive a day or two later.",
                    credit="NASA EPIC TEAM, NOAA DSCOVR", crop=(0.04, 0.04, 0.96, 0.96), max_crop=0)


def main():
    picrelay.run_main(DeepSky())


if __name__ == "__main__":
    main()
