"""Photochrom: print list, groups, record parsing, years and the margin finder (no network)."""
import asyncio
import time

import numpy as np
import pytest
from PIL import Image

pc = pytest.importorskip("sensecap.photochrom")

GLENARIFF = {
    "item": {
        "title": "[Fall in Glenariff. County Antrim, Ireland]",
        "created_published": ["[between ca. 1890 and ca. 1900]."],
        "sort_date": "1890",
        "subject_headings": ["Northern Ireland--County Antrim"],
        "reproduction_number": "LC-DIG-ppmsc-07735 (digital file from original)",
        "call_number": "LOT 13406, no. 001 [item] [P&P]",
        "notes": ["Title from the Detroit Publishing Co., catalogue J foreign section.", 'Print no. "12066".'],
        "source_collection": "Views of Ireland",
        "partof": [{"title": "lot 13406"}, {"title": "photochrom prints"}],
    },
    "resources": [{"files": [[
        {"url": "https://tile.loc.gov/storage-services/master/pnp/ppmsc/07700/07735u.tif", "mimetype": "image/tiff"},
        {"url": "https://tile.loc.gov/storage-services/service/pnp/ppmsc/07700/07735r.jpg", "width": 482,
         "height": 640, "mimetype": "image/jpeg"},
        {"url": "https://tile.loc.gov/storage-services/service/pnp/ppmsc/07700/07735v.jpg", "width": 771,
         "height": 1024, "mimetype": "image/jpeg"},
    ]]}],
}

GRAND_CANYON = {
    "item": {
        "title": "The Grand Canon in Arizona",
        "created_published": ["c1900."],
        "subject_headings": ["Canyons", "United States--Arizona--Grand Canyon"],
        "subjects": [{"arizona": "https://www.loc.gov/search/?fa=subject:arizona"}],
        "contributor_names": ["Jackson, William Henry, 1843-1942, photographer",
                              "Detroit Publishing Co., copyright claimant"],
        "call_number": "LOT 3888, no. 51 [P&P]",
        "notes": ["Detroit Publishing Co., no. 50048."],
        "source_collection": "Detroit Publishing Company photograph collection (Library of Congress)",
    },
}


def test_prints_and_groups():
    src = pc.Photochrom()
    n = len(src.slots)
    assert 120 <= n <= 220
    assert len(set(src.slots)) == n, "a print is listed twice"
    assert all(len(p.name) <= 18 and p.name == p.name.upper() for p in src.prints)
    assert src.groups[0][0] == "MAINE" and src.groups[1][0] == "NEW ENGLAND"
    assert sum(g[3] for g in src.groups) == n
    assert all(len(g[0]) <= 17 for g in src.groups)
    assert len(src.groups) <= 24   # PIC_MAXGROUP in photochrom.h
    first = 0
    for name, colour, f, count in src.groups:
        assert f == first and count > 0
        first += count
    # swipes stay in the group: the ring around a slot is its own group, nearest first
    _, _, f, count = src.groups[3]
    ring = src.order(f)
    assert ring[0] == f and sorted(ring) == list(range(f, f + count))


def test_years():
    assert pc.year_text("c1901.") == "1901"
    assert pc.year_text("[ca. 1900]") == "C. 1900"
    assert pc.year_text("[between ca. 1890 and ca. 1900].") == "C. 1895"
    assert pc.year_text("[ca. 1890-1906]") == "C. 1900"
    assert pc.year_text("189?") == "C. 1895"
    assert pc.year_text("", "1898") == "1898"
    assert pc.date_line("c1901.") == "COPYRIGHT 1901"
    assert pc.date_line("[between ca. 1890 and ca. 1900].") == "BETWEEN CA. 1890 AND CA. 1900"
    assert pc.date_line("[between1898 and 1905]") == "BETWEEN 1898 AND 1905"


def test_record_lines():
    it = GLENARIFF["item"]
    assert pc.plain_title(it["title"]) == "FALL IN GLENARIFF. COUNTY ANTRIM, IRELAND"
    assert pc.place_line(it) == "COUNTY ANTRIM, NORTHERN IRELAND"
    assert pc.publisher_line(it) == "DETROIT PUBLISHING CO. CATALOGUE"
    assert pc.loc_number(it) == "LC-DIG-PPMSC-07735, PRINT 12066"
    assert pc.collection_line(it) == "LOC PHOTOCHROM PRINT COLLECTION"
    assert pc.series_line(it) == "Views of Ireland"
    assert pc.image_url(GLENARIFF).endswith("07735v.jpg")
    gc = GRAND_CANYON["item"]
    assert pc.place_line(gc) == "GRAND CANYON, ARIZONA"
    assert pc.publisher_line(gc) == "DETROIT PUBLISHING CO."
    assert pc.photographer_line(gc) == "PHOTOGRAPH BY WILLIAM HENRY JACKSON"
    assert pc.loc_number(gc) == "LOT 3888, NO. 51, PRINT 50048"
    assert pc.collection_line(gc) == "LOC DETROIT PUBLISHING CO. COLLECTION"
    assert pc.series_line(gc) == ""
    # no place heading: from the title
    assert pc.place_line({"title": "[Fisherman's boat on the lake, Tiberias, Holy Land, (i.e., Israel)]"}) == \
        "TIBERIAS, HOLY LAND (I.E., ISRAEL)"
    assert pc.place_line({"title": "Paris. Notre Dame"}) == "PARIS"


def test_shot_card_fits():
    im = Image.new("RGB", (771, 1024), (240, 236, 226))
    im.paste((40, 90, 60), (30, 30, 741, 990))
    p = pc.Print("ie", "2002717350", "GLENARIFF")
    shot = pc.make_shot(p, GLENARIFF, im, "u")
    assert shot.name == "GLENARIFF" and shot.place == "C. 1895" and shot.style == "P"
    assert shot.title == "FALL IN GLENARIFF. COUNTY ANTRIM, IRELAND"
    assert "PHOTOCHROM PRINT" in shot.subs
    assert shot.credit == "LIBRARY OF CONGRESS, NO KNOWN RESTRICTIONS"
    from sensecap import picrelay
    lines = picrelay.card_lines(shot)
    assert len(lines) <= picrelay.MAX_LINES
    assert not any(t.endswith("...") for k, t in lines if k == "T")
    # the margin is gone from the prepared picture
    a = np.asarray(shot.image)
    assert a.mean() < 120


def test_find_print_white_and_dark_margins():
    im = Image.new("RGB", (800, 600), (245, 243, 238))
    im.paste((60, 120, 170), (60, 40, 740, 560))          # the print: a blue-green scene
    l, t, r, b = pc.find_print(im)
    assert 0.07 < l < 0.11 and 0.06 < t < 0.1 and 0.89 < r < 0.93 and 0.85 < b < 0.92
    dark = Image.new("RGB", (800, 600), (12, 12, 14))
    dark.paste((200, 170, 120), (50, 50, 750, 550))
    l, t, r, b = pc.find_print(dark)
    assert 0.06 < l < 0.1 and 0.08 < t < 0.12
    # a print that runs to the edge with a pale blue sky keeps its sky
    sky = Image.new("RGB", (800, 600), (170, 200, 230))
    sky.paste((70, 110, 60), (0, 300, 800, 600))
    l, t, r, b = pc.find_print(sky)
    assert t < 0.03 and l < 0.03


def test_anchored_crop_is_modest():
    im = Image.new("RGB", (1024, 600))
    out = pc.anchored(im, (0, 0, 1, 1))
    assert out.size[1] == 600 and out.size[0] >= round(1024 * (1 - pc.MAX_CROP)) - 1
    tall = Image.new("RGB", (600, 1000))
    out = pc.anchored(tall, (0, 0, 1, 1), anchor=(0.5, 0.0))
    assert out.size[0] == 600 and out.size[1] >= round(1000 * (1 - pc.MAX_CROP)) - 1


def test_gate_spaces_requests_and_backs_off():
    import httpx

    async def go():
        g = pc.Gate(gap=0.05)
        times = []

        async def call():
            times.append(time.monotonic())
            return 1

        await asyncio.gather(*(g.run(call) for _ in range(4)))
        assert all(b - a >= 0.045 for a, b in zip(times, times[1:]))

        async def limited():
            req = httpx.Request("GET", "https://www.loc.gov/")
            raise httpx.HTTPStatusError("429", request=req,
                                        response=httpx.Response(429, headers={"retry-after": "7"}, request=req))

        with pytest.raises(httpx.HTTPStatusError):
            await g.run(limited)
        assert g.until - time.time() > 6

    asyncio.run(go())
