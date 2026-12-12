"""Herbarium: which GBIF records count as Maine sheets with usable rights, names, dates, places, the sheet cut-out
and the card (no network)."""
import pytest
from PIL import Image, ImageDraw

hb = pytest.importorskip("sensecap.herbarium")
from sensecap import picrelay  # noqa: E402

HUH = "https://huh.harvard.edu/access-digital-reproductions-works-public-domain"


def rec(**kw):
    r = {"key": 1929350, "gbifID": "1929350", "stateProvince": "Maine", "countryCode": "US",
         "license": "http://creativecommons.org/licenses/by/4.0/legalcode", "year": 1910, "month": 8, "day": 9,
         "species": "Hypericum perforatum", "scientificName": "Hypericum perforatum L.", "family": "Hypericaceae",
         "recordedBy": "K. Furbish", "locality": "Monhegan Island", "county": "Lincoln", "institutionCode": "NEBC",
         "media": [{"type": "StillImage", "format": "image/jpeg", "identifier": "https://example.org/NEBC1.jpg",
                    "license": HUH, "rightsHolder": "President and Fellows of Harvard College"}]}
    r.update(kw)
    return r


def test_in_maine():
    assert hb.in_maine(rec())
    assert hb.in_maine(rec(decimalLatitude=43.59, decimalLongitude=-70.35,
                           gadm={"level1": {"name": "Maine"}}))
    assert not hb.in_maine(rec(stateProvince="New Hampshire"))
    assert not hb.in_maine(rec(decimalLatitude=44.27, decimalLongitude=-71.30))          # White Mountains, NH
    assert not hb.in_maine(rec(decimalLatitude=44.0, decimalLongitude=-70.0, gadm={"level1": {"name": "Quebec"}}))
    assert not hb.in_maine(rec(countryCode="CA"))
    assert not hb.in_maine(rec(locality="Mt. Washington, New Hampshire"))
    assert hb.in_maine(rec(locality="Kittery, Maine, across from Portsmouth, New Hampshire"))
    assert not hb.in_maine(rec(issues=["COUNTRY_COORDINATE_MISMATCH"]))


def test_rights():
    assert hb.image_of(rec()) == ("https://example.org/NEBC1.jpg", "President and Fellows of Harvard College",
                                  "PUBLIC DOMAIN")
    cc0 = rec(license="http://creativecommons.org/publicdomain/zero/1.0/legalcode",
              media=[{"type": "StillImage", "identifier": "https://x/1.jpg", "rightsHolder": "UNH"}])
    assert hb.image_of(cc0) == ("https://x/1.jpg", "UNH", "CC0")
    by = rec(media=[{"type": "StillImage", "identifier": "https://x/2.jpg",
                     "license": "http://creativecommons.org/licenses/by/4.0/", "rightsHolder": "NYBG"}])
    assert hb.image_of(by)[2] == "CC BY 4.0"
    assert hb.image_of(rec(media=[{"type": "StillImage", "identifier": "https://x/3.jpg",
                                   "license": "http://creativecommons.org/licenses/by-nc/4.0/"}])) is None
    assert hb.image_of(rec(media=[{"type": "StillImage", "identifier": "https://x/4.jpg",
                                   "license": "All rights reserved"}])) is None
    assert hb.image_of(rec(license="http://creativecommons.org/licenses/by-nc/4.0/legalcode")) is None
    assert hb.image_of(rec(media=[{"type": "Sound", "identifier": "https://x/5.mp3"}])) is None


def test_names_dates_places():
    assert hb.collector("Fernald, M. L.") == "M. L. FERNALD"
    assert hb.collector("M. L. Fernald & K. M. Wiegand") == "M. L. FERNALD & K. M. WIEGAND"
    assert hb.collector("A | B | C") == "A & B ET AL."
    assert hb.collector("[no data available]") == ""
    assert hb.when(rec()) == ("AUG 9, 1910", "AUG 9, 1910")
    assert hb.when(rec(day=None, month=9, year=1906)) == ("SEP 1906", "SEP 1906")
    assert hb.when(rec(day=None, month=None, year=1888)) == ("1888", "1888")
    assert hb.place(rec()) == "MONHEGAN ISLAND, LINCOLN CO."
    assert hb.place(rec(locality="Maine, Washington County. Marshy spots. Pleasant Point, Perry.",
                        county="Washington")) == "PLEASANT POINT, PERRY, WASHINGTON CO."
    assert hb.place(rec(locality="[data not captured]", county="")) == ""
    assert hb.herbarium_name(rec()) == "NEW ENGLAND BOTANICAL CLUB"
    assert hb.herbarium_name(rec(institutionCode="university of new hampshire")) == "HODGDON HERBARIUM, UNH"
    assert hb.species_name(rec(species=None, scientificName="Carex chordorrhiza L.f.")) == "Carex chordorrhiza"


def test_choose_one_per_species_and_spread_collectors():
    rs = [rec(key=i, gbifID=str(i), species=f"Species {i % 30}", recordedBy=f"C{i % 3}") for i in range(90)]
    rs.append(rec(key=999, gbifID="999", species="Other", stateProvince="Vermont"))
    got = hb.choose(rs, 6, spares=2)
    assert len(got) == 8
    assert len({r["species"] for r in got}) == 8
    assert all(r["key"] != 999 for r in got)
    assert max(sum(hb.collector(r["recordedBy"]) == c for r in got[:9]) for c in ("C0", "C1", "C2")) <= 3


def photographed_sheet():
    """A cream sheet on black with a colour chart below it, a dark plant and a label on the sheet."""
    im = Image.new("RGB", (800, 1200), (20, 20, 22))
    d = ImageDraw.Draw(im)
    d.rectangle((40, 30, 760, 1080), fill=(232, 226, 210))
    d.line((300, 300, 420, 900), fill=(90, 70, 40), width=14)
    d.rectangle((520, 940, 740, 1060), outline=(60, 60, 60), width=3)
    d.rectangle((150, 1110, 300, 1180), fill=(200, 40, 40))
    return im


def test_sheet_found_and_laid_on_paper():
    im = photographed_sheet()
    x0, y0, x1, y1 = hb.find_sheet(im)
    assert 35 <= x0 <= 60 and 25 <= y0 <= 50 and 740 <= x1 <= 765 and 1060 <= y1 <= 1085
    out = hb.lay_out(im)
    assert out.size == hb.CANVAS
    assert out.getpixel((5, 5)) == hb.PAPER                      # cream round the sheet
    assert out.getpixel((480, 448)) != (20, 20, 22)               # no black left in the middle
    rgb = picrelay.fit(out, 0.0)
    assert rgb.shape[:2] == (448, 480)                            # fills the picture area exactly


def test_card():
    shot = hb.make_shot(rec(habitat="dry pasture"), hb.lay_out(photographed_sheet()), "Common St. John's Wort",
                        "President and Fellows of Harvard College", "PUBLIC DOMAIN")
    assert shot.name == "COMMON ST. JOHN'S WORT"
    assert shot.place == "AUG 9, 1910" and shot.style == "P"
    assert shot.subs == ["HYPERICUM PERFORATUM", "HYPERICACEAE", "COLLECTED AUG 9, 1910",
                         "MONHEGAN ISLAND, LINCOLN CO.", "BY K. FURBISH", "NEW ENGLAND BOTANICAL CLUB"]
    assert shot.body == "dry pasture."
    assert shot.credit == "PRESIDENT AND FELLOWS OF HARVARD COLLEGE, PUBLIC DOMAIN, VIA GBIF"
    lines = picrelay.card_lines(shot)
    assert lines[0] == ("T", "COMMON ST. JOHN'S WORT")
    no_common = hb.make_shot(rec(species="Euthora cristata", scientificName="Euthora cristata (C.Agardh) J.Agardh"),
                             hb.lay_out(photographed_sheet()), "", "UNH", "CC0")
    assert no_common.name == "EUTHORA CRISTATA"
    assert "EUTHORA CRISTATA (C.AGARDH) J.AGARDH" in no_common.subs


def test_slots_and_groups():
    src = hb.Herbarium(per_group=3)
    assert len(src.slots) == 3 * len(hb.GROUPS)
    assert src.groups[1] == ("ORCHIDS + LILIES", 0xD070A8, 3, 3)
    assert src.order(2)[:2] == [2, 3]


def test_ruler_beside_the_sheet_is_cut_off():
    """A sheet photographed on white with a grey scale strip and colour patches down its right side."""
    im = Image.new("RGB", (800, 1100), (250, 250, 250))
    d = ImageDraw.Draw(im)
    d.rectangle((20, 20, 660, 1080), fill=(226, 218, 196))
    d.line((300, 200, 360, 900), fill=(80, 70, 40), width=12)
    for k in range(6):   # leaves
        d.ellipse((330 - 120 * (k % 2), 250 + k * 100, 450 - 120 * (k % 2), 320 + k * 100), fill=(110, 100, 50))
    d.rectangle((690, 40, 740, 1060), fill=(90, 90, 90))
    for k in range(10):
        d.rectangle((695, 60 + k * 90, 735, 120 + k * 90), fill=((k * 70) % 255, (k * 130) % 255, (k * 40) % 255))
    sheet = hb.cut_out(im)
    a = __import__("numpy").asarray(sheet, dtype=float)
    assert a[:, -3:, :].mean() > 200            # no grey strip on the right edge any more
    assert hb.plant_cover(sheet) > hb.MIN_COVER


def test_empty_sheet_has_little_cover():
    im = Image.new("RGB", (800, 1100), (226, 218, 196))
    ImageDraw.Draw(im).rectangle((600, 950, 760, 1040), outline=(60, 60, 60), width=2)   # a label alone
    assert hb.plant_cover(hb.cut_out(im)) < hb.MIN_COVER
