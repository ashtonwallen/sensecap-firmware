"""NOAA Photo Library: reading the Commons copies' captions, NOAA ids, dates, places, groups and the card
(no network)."""
import pytest
from PIL import Image

nf = pytest.importorskip("sensecap.noaaphotos")
from sensecap import picrelay  # noqa: E402


def page(title, desc, date="", artist="", credit="", lic="Public domain", w=1864, h=1200):
    em = {"ImageDescription": {"value": desc}, "DateTimeOriginal": {"value": date}, "Artist": {"value": artist},
          "Credit": {"value": credit}, "LicenseShortName": {"value": lic}}
    return {"title": title, "imageinfo": [{"thumburl": "https://upload.wikimedia.org/x/1280px-y.jpg", "width": w,
                                           "height": h, "extmetadata": em}]}


FLOOD = page("File:Wea00705 - Flickr - NOAA Photo Library.jpg",
             "Trailer, vehicle, and utility pole in jumbled pile following a flash flood. Toccoa, Georgia.",
             date="1977-11", artist="Mr. Glenn Schwartz.", credit="NOAA Photo Library: wea00705")
GEODIMETER = page("File:Theb1692 - Flickr - NOAA Photo Library.jpg",
                  "Claude Stevens operating Geodimeter. Transcontinental traverse party of Woodrow Johnson. "
                  "California, Mojave Desert.", date="1972", artist="Lieutenant Howard Herz, NOAA Corps.",
                  credit="NOAA Photo Library: theb1692")
DISCOVERER = page("File:Corp2303 (27625260853).jpg",
                  "NOAA Ship DISCOVERER in the Bering Sea laboring in the remnants of Typhoon Tip. \n\n"
                  "Image ID: corp2303, NOAA's Fleet Then and Now - Sailing for Science Collection\n"
                  "Photo Date: 1979\n\n Photographer: Commander Richard Behn, NOAA Corps",
                  date="2016-07-11 09:13", artist="NOAA Photo Library", credit="corp2303", lic="CC BY 2.0")
STEAMER = page("File:Theb1546 - Flickr - NOAA Photo Library.jpg",
               "Coast and Geodetic Survey Steamer PATTERSON at anchor. Alaska. Circa 1890.",
               date="2010-09-22 10:03", artist="NOAA Photo Library", credit="theb1546")
LIGHT = page("File:Line0506 - Flickr - NOAA Photo Library.jpg",
             "Cape Hatteras lighthouse from the beach. North Carolina, Outer Banks.", date="2010-09-22 10:03",
             credit="line0506")


def test_parse_fields():
    c = nf.parse(FLOOD)
    assert c["id"] == "wea00705" and c["prefix"] == "wea"
    assert c["head"].startswith("Trailer, vehicle") and c["place"] == "Toccoa, Georgia"
    assert (c["when"], c["year"]) == ("NOV 1977", 1977)
    assert c["who"] == "MR. GLENN SCHWARTZ" and c["licence"] == "PUBLIC DOMAIN"
    d = nf.parse(DISCOVERER)
    assert d["id"] == "corp2303" and (d["when"], d["year"]) == ("1979", 1979)   # not the upload date
    assert d["who"] == "COMMANDER RICHARD BEHN, NOAA CORPS" and d["licence"] == "CC BY 2.0"
    assert "Image ID" not in d["text"]
    s = nf.parse(STEAMER)
    assert (s["when"], s["year"]) == ("C. 1890", 1890) and s["place"] == "Alaska"
    assert nf.parse(GEODIMETER)["place"] == "California, Mojave Desert"


def test_rejects():
    assert nf.parse(page("File:Map00383 (27670433084).jpg", "Chart of the coast of Maine.", credit="map00383")) is None
    assert nf.parse(page("File:Wea00001.jpg", "A storm.", credit="wea00001", lic="CC BY-NC 2.0")) is None
    assert nf.parse(page("File:Wea00002.jpg", "A storm.", credit="wea00002", w=400, h=300)) is None
    assert nf.parse(page("File:Some photo.jpg", "A storm with no id.")) is None


def test_groups():
    assert nf.group_of(nf.parse(FLOOD)) == "storms"
    assert nf.group_of(nf.parse(GEODIMETER)) is None            # 1972: not old enough for SURVEY CREWS
    assert nf.group_of(nf.parse(STEAMER)) == "ships"
    assert nf.group_of(nf.parse(LIGHT)) == "lights"
    crew = page("File:Theb1100.jpg", "Triangulation party at signal tower. Maine. 1915.", credit="theb1100")
    assert nf.group_of(nf.parse(crew)) == "crews"
    fish = page("File:Anim0738.jpg", "A school of jacks. Florida Keys.", credit="anim0738")
    assert nf.group_of(nf.parse(fish)) == "sealife"
    divers = page("File:Reef1234.jpg", "Divers tagging a grouper. Florida Keys.", credit="reef1234")
    assert nf.group_of(nf.parse(divers)) is None
    assert nf.group_of(nf.parse(page("File:Arct0068.jpg", "Pack ice. Beaufort Sea.", credit="arct0068"))) == "polar"


def test_dates_and_places():
    assert nf.date_text("1979-06-14") == "JUN 14, 1979"
    assert nf.date_text("Circa 1930s") == "C. 1930S"
    assert nf.date_text("June 1912") == "JUN 1912"
    assert nf.is_place("Hood Canal area, Washington")
    assert not nf.is_place("Tidal inlet in fall")
    assert not nf.is_place("Circa 1960")


def test_choose_one_per_caption():
    cs = [dict(nf.parse(FLOOD), id=f"wea{i:05d}") for i in range(5)]
    assert len(nf.choose(cs, 10)) == 1


def test_card():
    c = nf.parse(DISCOVERER)
    shot = nf.make_shot(c, Image.new("RGB", (1280, 860)))
    assert shot.name == "NOAA SHIP DISCOVERER IN..."
    assert shot.title.startswith("NOAA SHIP DISCOVERER IN THE BERING SEA")
    assert shot.subs == ["1979", "COMMANDER RICHARD BEHN, NOAA CORPS", "NOAA CORP2303"]
    assert shot.place == "1979" and shot.credit == "NOAA PHOTO LIBRARY, CORP2303, CC BY 2.0"
    f = nf.make_shot(nf.parse(FLOOD), Image.new("RGB", (1280, 860)))
    assert f.subs[0] == "TOCCOA, GEORGIA" and f.body == ""
    lines = picrelay.card_lines(f)
    assert lines[0][0] == "T"


def test_slots_and_groups():
    src = nf.NoaaPhotos(per_group=2)
    assert len(src.slots) == 12 and src.groups[5] == ("LIGHTHOUSES", 0xE0C050, 10, 2)


def test_generic_heads_and_commons_notes():
    p = page("File:Line5103.jpg", "Aerial photograph. Eldred Rock Lighthouse. Alaska, Lynn Canal.", credit="line5103")
    c = nf.parse(p)
    assert c["head"] == "Eldred Rock Lighthouse" and c["place"] == "Alaska, Lynn Canal"
    s = nf.parse(page("File:Ship0189.jpg", "Survey Ship Bache, 1889. Photograph edited to monochrome by contributor.",
                      credit="ship0189"))
    assert nf.make_shot(s, Image.new("RGB", (1280, 860))).body == ""
    e = nf.make_shot(nf.parse(page("File:Line5103.jpg", "Aerial photograph. Eldred Rock Lighthouse. Alaska, Lynn Canal.",
                                   credit="line5103")), Image.new("RGB", (1280, 860)))
    assert e.body == "Aerial photograph."
