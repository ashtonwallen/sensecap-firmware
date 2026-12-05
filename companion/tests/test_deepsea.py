"""Deep Sea: sorting NOAA Ocean Exploration entries into groups, credits, names, dates, depth and the card
(no network)."""
import pytest
from PIL import Image

ds = pytest.importorskip("sensecap.deepsea")
from sensecap import picrelay  # noqa: E402

OG = {"og_image": [{"url": "https://oceanexplorer.noaa.gov/wp-content/uploads/2026/11/ex2606-dive03-tripodfish.jpg",
                    "width": 1920, "height": 1080}]}


def entry(title, topics, typ="image", credit="NOAA Ocean Exploration, 2026 American Samoa ROV + Mapping Exploration",
          dive=(351,), rel=(28865,), date="2026-09-17T12:00:00", id_=32124, content=""):
    return {"id": id_, "date": date, "title": {"rendered": title}, "content": {"rendered": content},
            "dive": list(dive), "topic": list(topics), "yoast_head_json": OG,
            "acf": {"type": typ, "credit": credit, "relationships": list(rel)}}


TRIPOD = entry("Tripod Fish", [38, 15], content=(
    "<p><span style=\"font-weight: 400;\">This tripod fish was seen &#8220;standing&#8221; on its modified pectoral "
    "fins during exploration on the northern flank of Tutuila Island as part of Dive 03 of the 2026 American Samoa "
    "ROV + Mapping Exploration expedition.</span></p>\n"))
EXPEDITION = {"id": 28865, "title": {"rendered": "2026 American Samoa ROV + Mapping Exploration (EX2606)"},
              "excerpt": {"rendered": "<p>From August 20 to September 17, NOAA Ocean Exploration and partners will "
                                      "conduct an expedition on NOAA Ship <i>Okeanos Explorer</i>.</p>"}}


def test_kinds():
    assert ds.kind_of(TRIPOD) == "fish"
    assert ds.kind_of(entry("Glass Sponge", [17, 15])) == "corals"
    assert ds.kind_of(entry("Black Coral", [16, 17])) == "corals"
    assert ds.kind_of(entry("Sea Star", [17, 15])) == "creatures"
    assert ds.kind_of(entry("Pillow Lava", [21])) == "geology"
    assert ds.kind_of(entry("<i>Senator</i>&#8217;s Bow", [32], credit="NOAA Ocean Exploration")) == "wrecks"
    # not subjects: people, robots, maps, samples, videos, wallpapers
    assert ds.kind_of(entry("Worm Sample", [17, 15])) is None
    assert ds.kind_of(entry("<i>Deep Discoverer</i> Imaging a Boulder", [21, 18, 19])) is None
    assert ds.kind_of(entry("Two Mapped Guyots", [24])) is None
    assert ds.kind_of(entry("Summary Video", [21], typ="video")) is None
    assert ds.kind_of(entry("Bubblegum Coral", [17, 15], typ="wallpaper")) is None
    assert ds.kind_of(entry("Pair of Seamounts 3D Reconstruction", [34])) is None


def test_only_public_domain_credits():
    assert ds.public_domain("NOAA Ocean Exploration, 2026 American Samoa ROV + Mapping Exploration")
    assert ds.public_domain("Image courtesy of NOAA Ocean Exploration, Windows to the Deep 2019")
    assert ds.public_domain("U.S. Coast Guard")
    assert ds.public_domain("National Park Service via Guam: A Biogeographic and Maritime Cultural Landscape")
    assert not ds.public_domain("Ocean Exploration Trust")
    assert not ds.public_domain("Hibbard Inshore")
    assert not ds.public_domain("Jennifer Idol")
    assert not ds.public_domain("Art Howard, NOAA Ocean Exploration")
    assert ds.kind_of(entry("William P. Rend", [32], credit="Jennifer Idol")) is None


def test_names_dates_depth():
    assert ds.expedition_parts("2026 American Samoa ROV + Mapping Exploration (EX2606)") == (
        "2026", "American Samoa ROV + Mapping", "EX2606")
    assert ds.place_name("American Samoa ROV + Mapping") == "American Samoa"
    assert ds.place_name("Seascape Alaska 5: Gulf of Alaska Remotely Operated Vehicle Exploration and Mapping") == \
        "Gulf of Alaska"
    assert ds.place_name("Guam: A Biogeographic and Maritime Cultural Landscape Exploration") == "Guam"
    assert ds.place_name("Beyond the Blue: 2025 ROV and Mapping Shakedown") == ""
    assert ds.place_name("Cook Islands ROV") == "Cook Islands"
    assert ds.dive_number("Dive 03 (EX2606)") == ("03", "EX2606")
    assert ds.dive_number("Something else") == ("", "")
    assert ds.date_range(EXPEDITION["excerpt"]["rendered"], "2026") == "AUG 20 - SEP 17, 2026"
    assert ds.date_range("<p>From April 8-May 5, NOAA Ocean Exploration will lead</p>", "2025") == \
        "APR 8 - MAY 5, 2025"
    assert ds.date_range("<p>Expedition description</p>", "2026") == "2026"
    assert ds.depth_text("seen at a depth of 1,400 meters (4,593 feet) in Wilmington Canyon") == "1,400 M (4,593 FT)"
    assert ds.depth_text("filmed about 2,350 meters deep") == "2,350 M (7,710 FT)"
    assert ds.depth_text("a fish 30 centimeters long") == ""
    assert ds.strip_place("American Samoa", "03", "EX2606") == "AMERICAN SAMOA"
    assert ds.strip_place("Guam", "04", "") == "GUAM, DIVE 4"
    assert ds.strip_place("", "06", "EX2502") == "EX2502, DIVE 6"
    assert ds.strip_place("Wisconsin Shipwreck Coast", "", "") == "WISCONSIN"


def test_card():
    shot = ds.make_shot(TRIPOD, Image.new("RGB", (16, 9)), "u", EXPEDITION, ["Dive 03 (EX2606)"])
    lines = picrelay.card_lines(shot)
    assert lines[0] == ("T", "TRIPOD FISH")
    subs = [t for k, t in lines if k == "S"]
    assert subs[:3] == ["AMERICAN SAMOA ROV + MAPPING, EX2606", "DIVE 03, AUG 20 - SEP 17, 2026",
                        "ROV DEEP DISCOVERER"]
    body = " ".join(t for k, t in lines if k == "B")
    assert body.startswith("This tripod fish was seen 'standing'")
    assert lines[-1][0] == "C" and "NOAA OCEAN EXPLORATION" in lines[-2][1]
    assert shot.name == "TRIPOD FISH" and shot.place == "AMERICAN SAMOA"


def test_choose_dedupes_and_mixes_expeditions():
    items = [entry("Sea Star", [17], id_=i, dive=(400 + i,), rel=(1,), date=f"2026-09-{10 + i}") for i in range(8)]
    items += [entry("Urchin", [17], id_=20 + i, dive=(500 + i,), rel=(2,), date=f"2026-08-{10 + i}") for i in range(3)]
    items += [entry("Sea Star", [17], id_=99, dive=(407,), rel=(1,), date="2026-09-30")]   # posted twice
    got = ds.choose(items, 6)
    assert len(got) == 6
    assert sum((it["acf"]["relationships"][0] == 2) for it in got) == 2 or \
        sum((it["acf"]["relationships"][0] == 2) for it in got) == 3
    keys = [(it["title"]["rendered"], tuple(it["dive"])) for it in got]
    assert len(keys) == len(set(keys))


def test_slots_and_groups():
    src = ds.DeepSea()
    assert len(src.slots) == 5 * ds.PER_GROUP <= 64       # PIC_MAXSLOT in deepsea.h
    assert [g[0] for g in src.groups] == ["FISH", "CREATURES", "CORALS + SPONGES", "VENTS + GEOLOGY", "SHIPWRECKS"]
    assert src.order(13)[:3] == [13, 14, 12]
