"""Natural History Plates: reading BHL's descriptions on Commons, names, books, credits, licences, the colour check
and the card (no network)."""
import pytest
from PIL import Image, ImageDraw

pl = pytest.importorskip("sensecap.plates")
from sensecap import picrelay  # noqa: E402

TROCHILUS = """== {{int:filedesc}} ==
{{BHL
| title = A monograph of the Trochilidæ, or family of humming-birds /
| source = https://www.flickr.com/photos/biodivlibrary/7175965818
| description = rtfALURANIA ?E.K!LTSTA , Co,M. <br>
| pageid = 34843023
| itemid = 108332
| titleid = 51056
| pagenumbers = Plate 105
| pagetypes = Illustration
| volume = 2
| pageurl = https://www.biodiversitylibrary.org/page/34843023
| date = 1849
| author = Gould, John; Hullmandel & Walton; Richter, Henry Constantine; Walter & Cohn
| names = NameFound:Thalurania venusta NameConfirmed:Thalurania venusta
| permissions = {{Biodiversity Heritage Library}}
| other_fields ={{Information field|name=Flickr tags|value={{flatlist|
*Hummingbirds
*taxonomy:binomial Thalurania colombica
*taxonomy:common Blue-crowned woodnymph
*taxonomy:binomial thalurania colombica
*taxonomy:common blue-crowned woodnymph
}}}}
}}
{{CC-BY-2.0}}
"""

SHELLS = """{{BHL
| title = Thesaurus conchyliorum, or, Monographs of genera of shells /  edited by G.B. Sowerby, Jun., F.L.S.
| pageid = 15938332
| pagenumbers = Fusus Plate IV
| pagetypes = Illustration
| volume = 4 plates
| date = 1880
| author = Sowerby, G. B.; Sowerby, G. B.
| names = NameFound:Fusus NameConfirmed:Fusus EOLID:2988518 NameBankID:4173880
}}"""


def page(text, lic="Public domain", w=1658, h=2759, title="File:A monograph (Plate 105) (7175965818).jpg"):
    return {"title": title, "pageid": 1, "revisions": [{"slots": {"main": {"content": text}}}],
            "imageinfo": [{"thumburl": "https://upload.wikimedia.org/x/1280px-y.jpg", "width": w, "height": h,
                           "extmetadata": {"LicenseShortName": {"value": lic}}}]}


def test_fields_and_names():
    assert pl.field(TROCHILUS, "pagenumbers") == "Plate 105"
    assert pl.names_of(TROCHILUS) == (["Thalurania colombica", "Thalurania venusta"], ["Blue-crowned woodnymph"])
    assert pl.names_of(SHELLS) == (["Fusus"], [])
    assert pl.year_of(TROCHILUS) == "1849"
    assert pl.year_of("| date = {{other date|between|1892|1894}}") == "1892"
    assert pl.year_of("| date = 1830-[38?]") == "1830"
    assert pl.year_of("| date =") == ""


def test_books_plates_and_people():
    assert pl.book_of(TROCHILUS) == "A monograph of the Trochilidae"
    assert pl.book_of(SHELLS) == "Thesaurus conchyliorum"
    assert pl.book_of("| title = The fishes of India : being a natural history of the fishes") == "The fishes of India"
    assert pl.book_of("| title = Australian insects.  By Walter W. Froggatt.") == "Australian insects"
    assert pl.short_book("Coloured figures of the birds of the British Islands") == \
        "COLOURED FIGURES OF THE BIRDS OF..."
    assert pl.plate_number(TROCHILUS) == "PLATE 105, VOL. 2"
    assert pl.plate_number(SHELLS) == "PLATE IV, VOL. 4"
    assert pl.plate_number("| pagenumbers = Tab. 12") == "TAB. 12"
    assert pl.credits(TROCHILUS) == ("JOHN GOULD", "JOHN GOULD")
    assert pl.credits("| author = Day, Francis, 1829-1889.") == ("FRANCIS DAY", "FRANCIS DAY")
    assert pl.credits("| author = Duncan, James; Jardine, William") == ("", "JAMES DUNCAN")


def test_licences():
    assert pl.licence_ok("Public domain") == "PUBLIC DOMAIN"
    assert pl.licence_ok("CC BY 2.0") == "CC BY 2.0"
    assert pl.licence_ok("CC0") == "PUBLIC DOMAIN"
    assert pl.licence_ok("CC BY-NC-SA 2.0") == ""
    assert pl.licence_ok("") == ""


def test_candidates():
    c = pl.candidate(page(TROCHILUS))
    assert c["sci"] == "Thalurania colombica" and c["common"] == "Blue-crowned woodnymph"   # until refresh asks iNat
    assert c["pageid"] == 34843023 and c["year"] == "1849" and c["licence"] == "PUBLIC DOMAIN"
    assert pl.candidate(page(TROCHILUS.replace("Illustration", "Text"))) is None          # a text page
    assert pl.candidate(page(TROCHILUS, lic="CC BY-NC-SA 2.0")) is None
    assert pl.candidate(page(TROCHILUS, w=3400, h=1900)) is None                        # a two-page spread
    assert pl.candidate(page(TROCHILUS.replace("taxonomy:binomial", "x").replace(
        "NameConfirmed:Thalurania venusta", ""))) is None                                # no name, no plate


def test_choose_spreads_books():
    cs = [{"pageid": i, "sci": f"Genus s{i}", "book": f"B{i % 2}"} for i in range(20)]
    cs.append({"pageid": 99, "sci": "Genus s0", "book": "B9"})                          # a repeated name
    got = pl.choose(cs, 6, per_book=2)
    assert len(got) == 6 and len({c["sci"] for c in got}) == 6
    assert sum(c["book"] == "B0" for c in got[:4]) == 2


def test_colour_check():
    bw = Image.new("RGB", (800, 1200), (236, 226, 200))     # yellowed paper, black ink
    ImageDraw.Draw(bw).ellipse((200, 300, 600, 900), outline=(30, 30, 30), width=8)
    assert pl.colour_share(bw) < pl.MIN_COLOUR
    col = bw.copy()
    ImageDraw.Draw(col).ellipse((220, 320, 580, 880), fill=(40, 120, 200))
    assert pl.colour_share(col) > pl.MIN_COLOUR


def test_card():
    c = pl.candidate(page(TROCHILUS))
    im = pl.lay_out(Image.new("RGB", (1280, 2100), (230, 220, 200)))
    assert im.size == pl.CANVAS and im.getpixel((3, 3)) == pl.CLOTH
    shot = pl.make_shot(c, im)
    assert shot.name == "BLUE-CROWNED WOODNYMPH" and shot.place == "1849"
    assert shot.subs == ["THALURANIA COLOMBICA", "PLATE 105, VOL. 2", "A MONOGRAPH OF THE TROCHILIDAE", "1849",
                         "ILLUSTRATED BY JOHN GOULD"]
    assert "Thalurania venusta" in shot.body
    assert shot.credit == "BIODIVERSITY HERITAGE LIBRARY, PUBLIC DOMAIN, VIA WIKIMEDIA COMMONS"
    assert picrelay.fit(im, 0.0).shape[:2] == (448, 480)


def test_slots_and_groups():
    src = pl.Plates(per_group=2)
    assert len(src.slots) == 2 * len(pl.GROUPS)
    assert src.groups[2] == ("SHELLS", 0xD8B890, 4, 2)
    assert pl.GROUPS[0][4]({"class": "Aves"}) and not pl.GROUPS[0][4]({"class": "Mammalia"})
    assert pl.GROUPS[4][4]({"phylum": "Chordata", "class": "Elasmobranchii"})


def test_rank_words_and_book_fallback():
    assert pl.names_of("| names = NameConfirmed:Anthurium sect NameConfirmed:Cattleya")[0] == ["Anthurium", "Cattleya"]
    assert pl.book_from_file("File:The fishes of India (Plate CL) (6924463576).jpg") == "The fishes of India"
    assert pl.book_from_file("File:Arabische Korallen (Plate III) BHL10690696.jpg") == "Arabische Korallen"
    fish = pl.GROUPS[4][4]
    assert fish({"phylum": "Chordata", "class": None, "order": "Perciformes"})   # GBIF leaves bony fish classless
    assert not fish({"phylum": "Chordata", "class": "Aves"})
