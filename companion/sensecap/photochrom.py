"""Feeds the Photochrom firmware (photochrom.yaml) through the shared picture relay (picrelay.py): hand-coloured
photochrom prints of places from the 1890s to the 1910s, from the Library of Congress, in groups by region with
Maine and New England first.

  Prints     a fixed list below, chosen by looking at the prints (see PRINTS). Most are from the LoC's Photochrom
             Print Collection (www.loc.gov/collections/photochrom-prints/); the collection has only a few New
             England views, so photochroms that the LoC keeps in its Detroit Publishing Company collection
             (www.loc.gov/collections/detroit-publishing-company/) fill those groups. Every one is a photochrom
             print; black-and-white glass negatives are not used.
  Records    each print's item record, https://www.loc.gov/item/<lccn>/?fo=json&at=item,resources: title, date,
             place, publisher, notes, call number and the image files. Asked for at most once a week.
  Pictures   the record's 1024 px service JPEG (tile.loc.gov/storage-services/service/pnp/.../NNNNNv.jpg),
             downloaded once and kept for good under logs/pictures/photochrom/.

Scans: the prints were scanned with a white margin around a ragged print edge, and a printed number and title along
the bottom. find_print() finds the print inside the margin and a small inset clears the ragged edge. Then the
relay crops at most MAX_CROP of the long side towards 480 x 448 (centred, or as a print's own anchor says) and
letterboxes the rest, so the subject is never cut. Colour is dithered with Floyd-Steinberg, resized in linear light.

Rate limit: loc.gov allows about one request a second and answers 429 when pushed. Every request that goes to the
network passes one gate: at least GAP seconds after the last, and after a 429 or 503 nothing for BACKOFF seconds,
doubling while it repeats (or the server's Retry-After). The relay asks for up to six pictures at once; the gate
queues them, and a request that times out is tried again (twice) through the gate. A first start fills all prints
in ten to twenty minutes, depending on how quickly loc.gov answers; after that only the weekly record checks go out.

Run: uv run python -m sensecap.photochrom [--host sensecap-photochrom.local] [--print] [--once [--save DIR]]
"""
from __future__ import annotations

import asyncio
import re
import textwrap
import time
from dataclasses import dataclass

import httpx
import numpy as np
from PIL import Image

from . import picrelay
from .picrelay import Fetcher, Shot, Source

ITEM = "https://www.loc.gov/item/{}/"
LIST_AGE = 7 * 86400       # item records
KEEP = 10 ** 9             # a scan never changes
GAP = 1.1                  # seconds between requests to loc.gov / tile.loc.gov
BACKOFF = 60               # seconds after a 429 or 503 (doubled while it repeats, at most 30 minutes)
MAX_CROP = 0.12            # share of the long side that may be cut to fill more of the screen
CREDIT = "LIBRARY OF CONGRESS, NO KNOWN RESTRICTIONS"

# Groups in picker order: key, name (the picker fits 17 characters), colour.
GROUPS = [
    ("me", "MAINE", 0x4F9FD8),
    ("ne", "NEW ENGLAND", 0x6FA88E),
    ("ny", "NY + GREAT LAKES", 0xD9A45A),
    ("south", "SOUTH + CARIBBEAN", 0xE07A3C),
    ("west", "WEST + ROCKIES", 0xC98A6A),
    ("ca", "CANADA", 0xB8654A),
    ("uk", "BRITAIN", 0x7FB7C9),
    ("ie", "IRELAND", 0x5FB06A),
    ("fr", "FRANCE", 0x8C8CE0),
    ("ch", "SWITZERLAND", 0xE8E2D4),
    ("it", "ITALY", 0xE0B85A),
    ("es", "SPAIN", 0xD87A6A),
    ("de", "GERMANY + AUSTRIA", 0xA8A8B8),
    ("nl", "LOW COUNTRIES", 0xE89A5A),
    ("no", "SCANDINAVIA", 0x5C8AA8),
    ("ru", "RUSSIAN EMPIRE", 0xB86A8A),
    ("east", "SOUTHEAST EUROPE", 0xC9A0C9),
    ("af", "NORTH AFRICA", 0xD8C47A),
    ("hl", "EGYPT + HOLY LAND", 0xC9A06A),
    ("asia", "INDIA + CHINA", 0xE0A040),
    ("nz", "NEW ZEALAND + AUS", 0x7AC0B0),
]

# The prints: group, LoC id (lccn), strip name (at most 18 characters, so the year fits beside it), optional
# (anchor x, anchor y) for the crop, 0..1, default the centre.
#
# Chosen on 2026-11-29. The whole Photochrom Print Collection listing (7,501 records) and the 323 photochroms in the
# Detroit Publishing Company collection were sorted into regions by their place headings and titles. For each region
# up to 99 candidates (the LoC's "high demand" prints first, then scenic titles) were laid out as thumbnails and
# looked at, then the full prints of the chosen ones. Left out after looking: faded or greyed scans (several in the
# 2017-numbered German, French and Spanish lots), scans with colour bars or grey scales beside the print (several
# 2016802xxx Detroit items), long panorama strips that would be a thin band on the screen, interiors too dark to
# read at 480 px, and near repeats (about sixty prints are of Niagara; three are kept). Maine has only seven
# photochroms at the LoC, all used; the Detroit Publishing collection's black-and-white glass negatives are not used.
PRINTS: list[tuple] = [
    ("me", "2016794202", "OLD ORCHARD BEACH"),  # The Beach at Old Orchard, Maine
    ("me", "2008679620", "YORK BEACH"),  # York Beach, Maine
    ("me", "2008679605", "BALD HEAD CLIFF"),  # Sea Wall at Bald Head Cliff, York, Maine
    ("me", "2016794201", "KENNEBUNK RIVER"),  # Picnic Rocks, Kennebunk River, Maine
    ("me", "2016794200", "POLAND SPRING"),  # Poland Spring House, South Poland [i.e. Poland Spring], Maine
    ("me", "2016794203", "OLD ORCHARD SURF"),  # In the surf at Old Orchard, Maine
    ("me", "2008679621", "THE NUBBLE, YORK"),  # The Nubble, York, Maine
    ("ne", "2008679663", "ANNISQUAM LIGHT"),  # Annisquam Light, Gloucester, Mass.
    ("ne", "2008679588", "WHITE ISLAND LIGHT"),  # White Island Light, Isles of Shoals, N.H.
    ("ne", "2008678261", "NARRAGANSETT PIER"),  # Indian Rock, Narragansett Pier
    ("ne", "2008679516", "AMMONOOSUC FALLS"),  # Upper Falls of the Ammonoosuc, White Mountains
    ("ne", "2008678280", "CATHEDRAL WOODS"),  # Cathedral Woods, Intervale, White Mountains
    ("ne", "2008679604", "THE WIZARD TREE"),  # The Wizard tree, Cathedral Woods, Intervale, N.H.
    ("ne", "2008679575", "ECHO BRIDGE"),  # Echo Bridge, Newton, Massachusetts
    ("ne", "2008679573", "PUBLIC GARDEN"),  # Lake in the Public Garden, Boston
    ("ne", "2016794241", "OLD BRIDGE CONCORD"),  # The Old Bridge, Concord
    ("ne", "2008679671", "TREMONT STREET"),  # Tremont Street, Boston Mass.
    ("ne", "2016794206", "OLD STATE HOUSE"),  # The Old State House, Boston
    ("ne", "2016794205", "FANEUIL HALL"),  # Faneuil Hall, Boston
    ("ne", "2016794226", "STATE HOUSE BOSTON"),  # The State House, Boston
    ("ne", "2016794229", "THE MINUTE MAN"),  # The Minute Man, Concord
    ("ne", "2008679577", "EAST NORTHFIELD"),  # Northfield Seminary, East Northfield, Massachusetts
    ("ne", "2016794237", "FROM MT. HOLYOKE"),  # South from Mt. Holyoke, South Hadley
    ("ny", "2008679689", "STATUE OF LIBERTY"),  # Statue of Liberty, New York Harbor
    ("ny", "2016794146", "MULBERRY STREET"),  # Mulberry Street, New York City
    ("ny", "2016794197", "SOUTH STREET"),  # South Street and Brooklyn Bridge, New York City
    ("ny", "2016794145", "WEST STREET"),  # West Street, New York City
    ("ny", "2016794125", "AMERICAN FALLS"),  # American Falls from Goat Island
    ("ny", "2016794130", "ROCK OF AGES"),  # American Fall and Rock of Ages, Niagara
    ("ny", "2016794136", "NIAGARA FALLS"),  # Niagara, American Falls from Canadian shore
    ("ny", "2016794154", "THOUSAND ISLANDS"),  # The "Captain Visger" in Lost Channel, Thousand Islands
    ("ny", "2016794268", "MACKINAC ISLAND"),  # Arch Rock, Mackinac Island, Michigan
    ("ny", "2016794184", "TAUGHANNOCK FALLS"),  # Taughannock Falls near Ithaca
    ("ny", "2008679632", "CASCADE LAKE"),  # Upper Cascade Lake, Adirondack Mountains
    ("ny", "2008679680", "LAKE GEORGE"),  # North from Fort William Henry Hotel, Lake George, N.Y.
    ("ny", "2008678167", "CONEY ISLAND"),  # On the beach at Coney Island
    ("south", "2008678267", "MIAMI RIVER"),  # On the Miami River
    ("south", "2018653588", "LAKE WORTH PALMS"),  # Cocoanut palms, Lake Worth, Florida
    ("south", "2008678233", "INDIAN RIVER"),  # Scene; Indian River, Florida
    ("south", "2008678224", "PALM BEACH"),  # The Royal Ponciana, Lake Worth
    ("south", "2018653591", "ORMOND OAK"),  # Spanish moss on Royal Arch Oak, Ormand, Florida
    ("south", "2008679563", "PASS CHRISTIAN OAK"),  # The Mammoth oak, Pass Christian, Miss.
    ("south", "2008679559", "BILOXI LIGHT"),  # The Biloxi light, Biloxi, Miss.
    ("south", "2008679619", "BALD FACE, N.C."),  # Bald Face from Lake Fairfield, Sapphire, N.C.
    ("south", "90711052", "HAVANA CATHEDRAL"),  # La Catedral, Habana
    ("south", "2001695552", "HAVANA MULE CART"),  # Un mulo de la Habana
    ("south", "2016794072", "CANAL DE LA VIGA"),  # Canal de la Viga, City of Mexico
    ("south", "2008679532", "NASSAU HARBOR"),  # Nassau Harbor, Bahama Islands
    ("west", "2008678275", "MT. HOOD"),  # Mt. Hood from Lost Lake
    ("west", "2017658709", "CARMEL BAY"),  # Carmel Bay near Monterey
    ("west", "2017658708", "CATHEDRAL SPIRES"),  # Cathedral Spires, Garden of the Gods
    ("west", "2017658706", "BALANCED ROCK"),  # Balanced Rock, Garden of the Gods, Colorado
    ("west", "2017658699", "MT. OF HOLY CROSS"),  # Mount of the Holy Cross, Colorado
    ("west", "2008678289", "SPEARFISH FALLS"),  # Spearfish Falls, South Dakota
    ("west", "2004667562", "MARIPOSA GROVE"),  # Mariposa Grove of big trees. "Three graces"
    ("west", "2017658705", "HAGERMAN PASS"),  # Colorado snow plow on the Colorado Midland R.R., Hagerman Pass
    ("west", "2017658710", "CLIFF HOUSE"),  # The Cliff House, San Francisco, California
    ("west", "2008678173", "MOSSBRAE FALLS"),  # Mossbrae Falls, California
    ("west", "2008678084", "SOUTH DOME"),  # South Dome, Yosemite Valley
    ("west", "2008678196", "CLIFF PALACE"),  # Cliff Palace, Mesa Verde, general view
    ("west", "2008679565", "SALTAIR PAVILION"),  # Saltair Pavilion, Great Salt Lake, Utah
    ("west", "2016802677", "GREEN RIVER BLUFFS"),  # Bluffs of the Green River, Wyoming
    ("ca", "2008679648", "MORAINE LAKE"),  # Moraine Lake, Alberta
    ("ca", "2008679615", "EMERALD LAKE"),  # Emerald Lake and Van Horn [i.e., Horne] Range, British Columbia
    ("ca", "2008679645", "CASCADE MOUNTAIN"),  # Cascade Mountain, Alberta
    ("ca", "2008679646", "MT. SIR DONALD"),  # Sir Donald from Mt. Abbott, Selkirk Mountains
    ("ca", "2008679644", "BOW FALLS, BANFF"),  # Falls of the Bow River, Banff, Alberta
    ("ca", "2008679647", "ILLECILLEWAET"),  # Crevasse formation in Illecillewaet Glacier, Selkirk Mountains
    ("ca", "2008679512", "CAPE TRINITY"),  # Cape Trinity on the Saguenay River
    ("ca", "2008679508", "QUEBEC CITADEL"),  # The Citadel, Quebec
    ("ca", "2008678150", "CHAMPLAIN STREET"),  # Champlain Street, Quebec
    ("ca", "2017659148", "JACQUES CARTIER SQ"),  # Jacques Cartier Square. Montreal
    ("ca", "2008679506", "OTTAWA PARLIAMENT"),  # Parliament buildings from Major Hill Park, Ottawa
    ("uk", "96512873", "ST MICHAEL'S MOUNT"),  # Penzance--St. Michael's Mount
    ("uk", "2017659719", "WESTMINSTER ABBEY"),  # Westminster Abbey. West Front
    ("uk", "92518894", "PARLIAMENT"),  # Houses of Parliament, London, England
    ("uk", "2017660378", "FORTH BRIDGE"),  # The Forth Bridge
    ("uk", "2017660374", "EDINBURGH CASTLE"),  # Edinburgh Castle and Esplanade
    ("uk", "2001703458", "CAERNARFON"),  # [General view end, Carnarvon Castle (i.e. Caernarfon), Wales]
    ("uk", "2002696846", "BUTTERMERE"),  # [Buttermere and Crummock Water, Lake District, England]
    ("uk", "2002708052", "EDDYSTONE LIGHT"),  # [Eddystone Lighthouse, Plymouth, England]
    ("uk", "2002696421", "CLIFTON BRIDGE"),  # [Clifton suspension bridge from the north east cliffs, Bristol, Englan
    ("uk", "2017659744", "SALISBURY"),  # Salisbury Cathedral, N.W.
    ("uk", "2017659756", "TINTERN ABBEY"),  # Tintern Abbey. S.W. I.
    ("uk", "2001703496", "LLANBERIS PASS"),  # [Lyn (i.e,. Llyn) Peris Pass, Llanberis, Wales]
    ("ie", "2002717354", "CARRICK-A-REDE"),  # [Rope Bridge, Carrick-a-Rede. County Antrim, Ireland]
    ("ie", "2002717369", "CLIFFS OF MOHER"),  # [Cliffs at Moher. County Claire. (i.e. Clare), Ireland]
    ("ie", "2002717364", "DUNLUCE CASTLE"),  # [Dunluce Castle. County Antrim, Ireland]
    ("ie", "2002717423", "ROSS CASTLE"),  # [Ross Castle, I, Killarney. County Kerry, Ireland]
    ("ie", "2002717387", "HORN HEAD"),  # [Temple Arch, Horn Head. County Donegal, Ireland]
    ("ie", "2002717425", "OLD WEIR BRIDGE"),  # [Old Weir Bridge. Killarney. County Kerry, Ireland]
    ("ie", "2002717427", "UPPER LAKE"),  # [In the Upper Lake, Killarney. County Kerry, Ireland]
    ("ie", "2002717350", "GLENARIFF"),  # [Fall in Glenariff. County Antrim, Ireland]
    ("ie", "2002717398", "SACKVILLE STREET"),  # [Sackville Street and O'Connell Bridge, Dublin. County Dublin, Ireland
    ("fr", "2001698477", "MONT ST. MICHEL"),  # [South front from the dike, Mont St. Michel, France]
    ("fr", "2017650159", "MONT BLANC"),  # Le Montblanc, vu de la route de la Flegere
    ("fr", "2017650151", "AIGUILLE DU DRU"),  # Chamonix. Les Praz et l'Aiguille du Dru
    ("fr", "2017660006", "NOTRE DAME"),  # Paris. Notre Dame
    ("fr", "2017660011", "CHAMPS ELYSEES"),  # Paris. Avenue des Champs Elysees
    ("fr", "2017659780", "ST. HONORAT"),  # Cannes. Le Monastere de St. Honorat
    ("fr", "2001698707", "ST. MALO"),  # [Harbor and main gate, St. Malo, France]
    ("fr", "2001698627", "PONT D'ESPAGNE"),  # [Pont d'Epagne (i.e., Pont d'Espagne), upper falls, Cauterets, Pyrenee
    ("fr", "2001699304", "MENTON"),  # [Shephard with flock in olive grove, Mentone, Riveria]
    ("fr", "2001698141", "GOURDON GORGE"),  # [Gourdon, gorge of the wolf, the bridge, Grasse, France]
    ("fr", "2017657475", "MAISON CARREE"),  # Nimes. Maison Carree
    ("ch", "2017650169", "CHILLON"),  # Chillon & Dent du Midi
    ("ch", "2017660924", "LUCERNE"),  # Luzerne. Kapellbrucke Ghcl[?] das Schweizerhofquai
    ("ch", "2001703208", "RHINE FALLS"),  # [The Falls of the Rhine, with the Laufen Castle, Schaffhausen, Switzer
    ("ch", "2001703281", "ALETSCH GLACIER"),  # [Aletsch, glacier and Belalp Hotel, Valais, Alps of, Switzerland]
    ("ch", "2001701198", "JUNGFRAU"),  # [Jungfrau and Jungfraublick Hotel, Bernese Hotel, Switzerland]
    ("ch", "2001701301", "GRINDELWALD"),  # [Grindelwald, footbridge and mountain peaks, Bernese Oberland, Switzer
    ("ch", "2001703318", "SIMPLON PASS"),  # [Simplon Pass, Winter Gallery, Valais, Alps of, Switzerland]
    ("ch", "2002715111", "GRISONS IN WINTER"),  # [Winter scene with log structure, Grisons, Switzerland]
    ("ch", "2001703308", "MONTE ROSA"),  # [Monte Rosa, Valais, Alps of, Switzerland]
    ("ch", "2001701320", "MURREN"),  # [Mount Eiger, Monch and Jungfrau, Murren, Bernese Oberland, Switzerlan
    ("ch", "2001703307", "MATTERHORN"),  # [The Matterhorn and the Findelenbach Bridge, Valais, Alps of, Switzerl
    ("ch", "2001703333", "MATTERHORN DUSK"),  # [Zermatt, Upper Staffelalp, with Matterhorn after sunset, Valais, Alps
    ("it", "2001701017", "RIALTO BRIDGE"),  # [The Rialto Bridge, Venice, Italy]
    ("it", "2001701021", "GRAND CANAL"),  # [Entrance to Grand Canal, Venice, Italy]
    ("it", "2001701010", "ST. MARK'S"),  # [Military review in St. Mark's Place, Venice, Italy]
    ("it", "2001701048", "CHIOGGIA"),  # [Chioggia, fish market, Venice, Italy]
    ("it", "2001700794", "FLORENCE"),  # [The Cathedral, panoramic view from Vecchio Palace, Florence, Italy]
    ("it", "2001700771", "CAPRI"),  # [The town, Capri Island, Italy]
    ("it", "2001700934", "CASTEL S. ANGELO"),  # [Castle and bridge of St. Angelo, Rome, Italy]
    ("it", "2001700949", "ROMAN FORUM"),  # [Ruins of Temple of Castor and Pollux, Rome, Italy]
    ("it", "2017660211", "POMPEII"),  # Pompei. Il Foro Col Vesuvio. II
    ("it", "2001700779", "BELLAGIO"),  # [Bellagio, general view, Lake Como, Italy]
    ("it", "2001700838", "PONALE ROAD"),  # [Ponale Road, Lake Garda, Italy]
    ("es", "90708231", "LA GIRALDA"),  # La Giralda con la calle de Borceguineria, Sevilla
    ("es", "2017660782", "SEGOVIA ALCAZAR"),  # Segovia. El Alcazar
    ("es", "2017660358", "COURT OF LIONS"),  # Granada. Alhambra. Templete de Levante en el patio de los Leones
    ("es", "2017660756", "GENERALIFE"),  # Granada. Galeria exterior del Generalife
    ("es", "2017660794", "ALCAZAR, SEVILLE"),  # Sevilla. Alcazar. Patio de las Doncellas
    ("es", "2017660796", "VALENCIA LONJA"),  # Valencia. Lonja de la Seda
    ("es", "2017660753", "ALHAMBRA"),  # Granada. Vista generale de la Alhambra y Sierra Nevada
    ("es", "2001699365", "SAN SEBASTIAN"),  # [Harbor, San Sebastian, Spain]
    ("de", "2017660097", "NEUSCHWANSTEIN"),  # Oberbayern. Schloss Neuschwanstein
    ("de", "89709901", "RHEINSTEIN"),  # Assmannshausen & Burg Rheinstein
    ("de", "2017660183", "KAUB ON THE RHINE"),  # Pfalz.-Caub U. Gutenfels
    ("de", "2017660050", "MORITZBURG"),  # Schloss Moritzburg bei Dressden
    ("de", "2017660156", "NUREMBERG"),  # Nurnberg. Partie an der Pegnitz
    ("de", "2017660067", "HAMBURG CANAL"),  # Hamburg. Fleet Deichstrasse
    ("de", "98507214", "BRANDENBURG GATE"),  # Berlin--Brandenburgertor
    ("de", "2017659163", "CHARLES BRIDGE"),  # Prag. Karlsbrucke. II
    ("de", "2002711091", "PLANSEE"),  # [Plansee, general view, Tyrol, Austro-Hungary]
    ("de", "2002710715", "LAKE BLED"),  # [Maria Lake, Carniola, Austro-Hungary]
    ("de", "2002710946", "SALZBURG"),  # [Salzburg, general view, Austro-Hungary]
    ("nl", "93500004", "BRUGES CANAL"),  # [Convent Bridge and spire of Notre-Dame, Bruges, Belgium]
    ("nl", "2017659119", "BRUGES BELFRY"),  # Bruges. Grande Place Beffroi
    ("nl", "2017659133", "GRAND PLACE"),  # Bruxelles. Les maisons de la Grande Place
    ("nl", "93500984", "HAARLEM GATE"),  # Haarlem, Amsterdamsche Poort
    ("nl", "93500979", "NIEUWMARKT"),  # Amsterdam, Nieuwmarketen waag
    ("nl", "2001698755", "AMSTERDAM MARKET"),  # [The new market and bourse (i.e. weighing house), Amsterdam, Holland]
    ("nl", "2001697957", "OSTEND BEACH"),  # [The beach from the Kursaal, (i.e., Cursaal), Ostend, Belgium]
    ("nl", "2001699532", "ROTTERDAM"),  # [The Port of Leuve, Rotterdam, Holland]
    ("nl", "2001698781", "DORDRECHT MILLS"),  # [Windmills on the Noordendijk, Dordrecht, Holland]
    ("nl", "2001698789", "MARKEN HARBOR"),  # [Kerkbuurt, the harbor, Marken Island, Holland]
    ("no", "2017660947", "NORTH CAPE"),  # Nordkap og Midnatsolen
    ("no", "2017660240", "GOL STAVE CHURCH"),  # Christiania. Gols Kirke
    ("no", "2017660919", "TORGHATTEN"),  # Nordland Torghatten
    ("no", "2001700725", "BOYUM GLACIER"),  # [Boiumsbrae (i.e., Bojumsbrae), Sognefjord, Norway]
    ("no", "2001699469", "GEIRANGER"),  # [Praekestolen (i.e., Preikestolen), Geiranger Fjord, Norway]
    ("no", "2001700700", "LOEN"),  # [Loen, Nordfjord, Norway]
    ("no", "2001699579", "VORINGSFOSS"),  # [Vorinfos (i.e., Vringsfoss), Hardanger Fjord, Norway]
    ("no", "2001699457", "BERGEN FISH MARKET"),  # [Fish market, Bergen, Norway]
    ("no", "2001699480", "HARDANGER"),  # [A Hardanger girl, Hardanger Fjord, Norway]
    ("no", "2001698834", "TROLLFJORD"),  # [Troldfjord (i.e.,Trollfjord), Raftsund, Lofoten, Norway]
    ("no", "2001697982", "FREDERIKSBORG"),  # [Frederiksborg Castle, Hillerd, Denmark]
    ("ru", "90713169", "ST. BASIL'S"),  # [St. Basil Cathedral, Moscow, Russia]
    ("ru", "2017660925", "PETERHOF"),  # St. Petersburg Peterhof
    ("ru", "2017660940", "ARKHANGELSK"),  # Paysanne du Government d'Archangel
    ("ru", "2017660920", "IVAN THE GREAT"),  # Moscou. Clocher d'Ivan Veliky au Kremlin
    ("ru", "2001697426", "ST. SOPHIA, KIEV"),  # [St. Sophia Cathedral, Kiev, Russia, (i.e., Ukraine)]
    ("ru", "2017660918", "WINTER PALACE"),  # St. Petersbourg. Palais d'Hiver, cote de la Newa
    ("east", "2017658141", "METEORA"),  # Grece. Thessalie. Meteora. Couvent St. Stefanos
    ("east", "2017658142", "VARLAAM"),  # Grece. Meteora. Varlaam
    ("east", "2017658100", "PARTHENON"),  # Athenes. Parthenon
    ("east", "2017658116", "CORFU"),  # Corfou. Pontikonisi
    ("east", "2003653107", "HAGIA SOPHIA"),  # [Mosque of St. Sophia, Constantinople, Turkey]
    ("east", "2001699441", "YENI CAMI"),  # [Yeni-Djama (i.e., Yeni Cami) by moonlight, Constantinople, Turkey]
    ("east", "2001699426", "GALATA BRIDGE"),  # [Kara-Keui (Galata) bridge, Constantinople, Turkey]
    ("east", "2001699423", "PELES CASTLE"),  # [Pelesch (i.e., Peles) Castle, Sinaia, Roumania]
    ("east", "2001699412", "CETINJE"),  # [Arrival of the post, Cetinje, Montenegro]
    ("af", "2001697849", "BISKRA"),  # [Street in the old town, I, Biskra, Algeria]
    ("af", "2001697869", "EL KANTARA"),  # [The river, El Cantara, Algeria]
    ("af", "2001697850", "BISKRA STREET"),  # [Street in the old town, II, Biskra, Algeria]
    ("af", "2001697863", "CONSTANTINE"),  # [With great bridge, Constantine, Algeria]
    ("af", "2001697805", "ALGIERS AT NIGHT"),  # [Moonlight view, with lighthouse, Algiers, Algeria]
    ("af", "2001699374", "KAIROUAN"),  # [From minaret of the Great Mosque, Kairwan, Tunisia]
    ("af", "2001699394", "TUNIS MARKET"),  # [Kasbah market, Tunis, Tunisia]
    ("af", "2001699389", "TUNIS GATE"),  # Tunis. La porte francaise
    ("af", "2003653105", "TANGIER"),  # [Palace of Justice, Tangier, Morocco]
    ("hl", "2003653102", "GIZA PYRAMID"),  # [Resting Bedouins and the Grand Pyramid, Cairo, Egypt]
    ("hl", "2017656950", "PALMS + PYRAMIDS"),  # Kairo, palmiers et pyramides
    ("hl", "2017656954", "SPHINX TEMPLE"),  # Kairo, Temple du Sphinx
    ("hl", "2017656989", "COLOSSI OF MEMNON"),  # Thebes, les Colosses de Memnon
    ("hl", "2017656964", "PHILAE"),  # Phylae, le kiosque et le pylon
    ("hl", "2017656993", "THE NILE, CAIRO"),  # [Egypt. Cairo. On the Nile shore near Boulac, with Dahableh making sai
    ("hl", "2017656981", "SUEZ CANAL"),  # Canal de Suez, navire entrant depuis la Mer Rouge
    ("hl", "2017656960", "KARNAK"),  # Karnak, Pylone d'Evergete
    ("hl", "2003653104", "DOME OF THE ROCK"),  # Jerusalem. Mosquee d'Omar
    ("hl", "2002725060", "TIBERIAS"),  # [Fisherman's boat on the lake, Tiberias, Holy Land, (i.e., Israel)]
    ("hl", "2002724954", "BAALBEK"),  # [Temple of Jupiter, exterior, Baalbek, Holy Land, (i.e., Ba'labakk, Le
    ("asia", "2017658158", "TAJ MAHAL"),  # Agra. Taj Mahal
    ("asia", "2017658059", "TEMPLE OF HEAVEN"),  # Peking. Temple of Heaven
    ("asia", "2017658053", "SUMMER PALACE"),  # Peking. Summerpalace, Mainbuildings
    ("asia", "2017658168", "BENARES"),  # Benares. Aurungzebs Mosque
    ("asia", "2017657609", "QUTB MINAR"),  # Delhi. Kutub Minar
    ("asia", "2017657605", "DARJEELING"),  # Darjeeling. Kinchinjunga and the snow from Beechwood Park
    ("asia", "2017657617", "AMBER FORT"),  # Jeypore. Amber Castle
    ("asia", "2017658180", "CALCUTTA GHAT"),  # Calcutta. Nirmahal Ghat
    ("nz", "2017658062", "MITRE PEAK"),  # Mitre Peak. Milford Sound II
    ("nz", "2017658083", "MT. ROLLESTON"),  # Mt. Rolleston, Entrance to Otira Gorge
    ("nz", "2017649294", "LAKE MANAPOURI"),  # Sunset. Cathedral Peaks, Lake Manawapouri
    ("nz", "2017649298", "WAIKAREMOANA"),  # Moonlight on Lake Waikaremoana
    ("nz", "2017657824", "HUKA FALLS"),  # Huka Falls. NR Taupo Waikato River
    ("nz", "2017658086", "MALTE BRUN HUT"),  # Malte Brun Hut and Mrts. Tasman, Haidinger, and Douglas
    ("nz", "2017657831", "KATOOMBA CASCADE"),  # Cascade Katoomba. N.S.W.
    ("nz", "2017657729", "BRIDAL VEIL FALLS"),  # Bridal Veil, Katoomba Falls
    ("nz", "2017657830", "KIANDRA"),  # Tobogganing at Kiandra, N.S.W.
]


@dataclass
class Print:
    group: str
    lccn: str
    name: str
    anchor: tuple[float, float] = (0.5, 0.5)


# ---- the scan --------------------------------------------------------------------------------------------------
def find_print(im: Image.Image, inset: float = 0.014, caption: float = 0.03,
               limit: float = 0.2) -> tuple[float, float, float, float]:
    """The print inside the scan's margin, as fractions (l, t, r, b). A margin row or column is mostly mount or
    scanner background: pale paper that is neutral or warm (white, cream or the pink of some mounts; a pale sky
    is bluer, so it stays) or near black. The first row or column from each edge that is not ends the margin.
    Then an inset of `inset` of each side clears the ragged print edge and the margin's shadow, and `caption`
    more at the bottom takes off the printed number and title. At most `limit` of each side is taken."""
    a = np.asarray(im.convert("RGB").resize((256, max(1, round(256 * im.size[1] / im.size[0]))),
                                            Image.BILINEAR), dtype=np.float32)
    mx, mn = a.max(axis=2), a.min(axis=2)
    paper = ((mn > 165) & (mx - mn < 60) & (a[:, :, 0] >= a[:, :, 2] - 4)) | (mx < 50)
    h, w = paper.shape

    def edge(frac: np.ndarray) -> int:
        n = 0
        while n < len(frac) * limit and frac[n] > 0.55:
            n += 1
        return n

    # A margin is also even: a row of white cloud or snow is not (it shades), a row of mount paper is.
    lum = a.mean(axis=2)
    rows = np.where(lum.std(axis=1) < 22, paper.mean(axis=1), 0)
    cols = np.where(lum.std(axis=0) < 22, paper.mean(axis=0), 0)
    t, b = edge(rows), edge(rows[::-1])
    l, r = edge(cols), edge(cols[::-1])
    return (min(0.45, l / w + inset), min(0.45, t / h + inset), max(0.55, 1 - r / w - inset),
            max(0.55, 1 - b / h - inset - caption))


def anchored(im: Image.Image, box, anchor=(0.5, 0.5), max_crop: float = MAX_CROP,
             area=(picrelay.AREA_W, picrelay.AREA_H)) -> Image.Image:
    """Cut the print out of the scan, then up to max_crop of its long side towards the area's shape, placed by
    anchor (0 keeps the left or top edge, 1 the right or bottom). The relay then only scales and letterboxes."""
    w, h = im.size
    im = im.crop((round(box[0] * w), round(box[1] * h), round(box[2] * w), round(box[3] * h)))
    w, h = im.size
    target, a = area[0] / area[1], w / h
    if a > target:
        nw = round(h * max(target, a * (1 - max_crop)))
        x = round((w - nw) * anchor[0])
        return im.crop((x, 0, x + nw, h))
    if a < target:
        nh = round(w / min(target, a / (1 - max_crop)))
        y = round((h - nh) * anchor[1])
        return im.crop((0, y, w, y + nh))
    return im


# ---- the record -------------------------------------------------------------------------------------------------
def plain_title(t: str) -> str:
    """LoC titles in plain caps: no cataloguer's brackets, no trailing full stop, single spaces."""
    t = re.sub(r"\[(.*?)\]", r"\1", t or "")
    t = re.sub(r"\s+", " ", t).strip(" .")
    return t.upper()


def year_text(date: str, sort_date: str = "") -> str:
    """The strip's year: "1897" for one year, "C. 1897" for a circa year, "C. 1895" for a range (its middle,
    rounded to five years)."""
    d = (date or "").strip().split("\n")[0].lower()
    decade = re.search(r"(?<!\d)(1[89]\d)[?-](?!\d)", d)    # "189?": some year of the 1890s
    if decade and not re.search(r"(?<!\d)1[89]\d\d(?!\d)", d):
        return f"C. {decade.group(1)}5"
    years = [int(y) for y in re.findall(r"(?<!\d)(1[89]\d\d)(?!\d)", d)]
    if not years:
        years = [int(y) for y in re.findall(r"(?<!\d)(1[89]\d\d)(?!\d)", sort_date or "")]
    if not years:
        return ""
    if len(set(years)) > 1:
        mid = (min(years) + max(years)) / 2
        return f"C. {int(round(mid / 5) * 5)}"
    return f"C. {years[0]}" if re.search(r"\bca\b|\?|between", d) else str(years[0])


def date_line(date: str) -> str:
    """The LoC date in plain caps; "c1901" (a copyright date) is spelled out."""
    d = re.sub(r"[\[\]]", "", (date or "").strip().split("\n")[0]).strip(" .")
    d = re.sub(r"^c(?=1[89]\d\d)", "COPYRIGHT ", d)
    d = re.sub(r"between(?=\d)", "between ", d)
    return d.upper()


def _strings(v) -> list[str]:
    """A record field as a list of strings: loc.gov gives a string, a list of strings, or a list of
    {"title": ...} or {"name": "url"} dicts, depending on the record."""
    if v is None:
        return []
    if isinstance(v, (str, int, float)):
        return [str(v)]
    if isinstance(v, dict):
        return [str(v.get("title") or next(iter(v), ""))]
    out = []
    for x in v:
        out += _strings(x)
    return [x for x in out if x]


def place_line(item: dict, room: int = 37) -> str:
    """Where the print shows, small to large: from a place heading ("United States--Maine--York" ->
    "YORK, MAINE"), else from the title after its first comma or full stop."""
    heads = _strings(item.get("subject_headings")) + _strings(item.get("place"))
    for h in heads:
        if "--" not in h:
            continue
        parts = [re.sub(r"\s*\(.*?\)", "", x).strip(" .") for x in h.split("--")]
        parts = [x for x in parts if x]
        if parts and parts[0] == "United States" and len(parts) > 1:
            parts = parts[1:]
        while len(parts) > 1 and len(", ".join(reversed(parts))) > room:
            parts = parts[1:]   # drop the largest part (the country) first
        return ", ".join(reversed(parts)).upper()
    t = re.sub(r"[\[\]]", "", " ".join(_strings(item.get("title")))).strip(" .")
    t = re.sub(r",\s*\(", " (", t)
    m = re.search(r"[,.]\s+(.*)$", t)
    if not m:
        return ""
    if "," not in t:   # "Paris. Notre Dame": the place comes first
        return t.split(".")[0].upper()
    segs = [s.strip() for s in m.group(1).split(",") if s.strip()]
    while len(segs) > 1 and len(", ".join(segs)) > room:
        segs = segs[1:]
    return ", ".join(segs).upper()[:room]


def publisher_line(item: dict) -> str:
    """Who published the print, as far as the record says: the contributor named as publisher or
    copyright claimant, otherwise the Detroit Publishing Co. catalogue the title was taken from."""
    names = " ".join(_strings(item.get("contributor_names")))
    if re.search(r"photoglob", names, re.I):
        return "PHOTOGLOB CO., ZURICH"
    if re.search(r"detroit publishing", names, re.I):
        return "DETROIT PUBLISHING CO."
    if re.search(r"detroit photographic", names, re.I):
        return "DETROIT PHOTOGRAPHIC CO."
    if re.search(r"photochrom co", names, re.I):
        return "PHOTOCHROM CO."
    notes = " ".join(_strings(item.get("notes")))
    if re.search(r"detroit (publishing|photographic)", notes, re.I):
        return "DETROIT PUBLISHING CO. CATALOGUE"
    return ""


def photographer_line(item: dict) -> str:
    """"Jackson, William Henry, 1843-1942, photographer" -> "PHOTOGRAPH BY WILLIAM HENRY JACKSON"."""
    for n in _strings(item.get("contributor_names")):
        if "photographer" in n.lower():
            parts = [x.strip() for x in n.split(",")]
            names = [x for x in parts if x and not re.search(r"\d|photographer", x)]
            if len(names) >= 2:
                return f"PHOTOGRAPH BY {names[1]} {names[0]}".upper()[:37]
    return ""


def loc_number(item: dict) -> str:
    """The short LoC number (the digital id, LC-DIG-PPMSC-07735, else the call number), plus the
    publisher's print number when the record gives one."""
    rep = " ".join(_strings(item.get("reproduction_number")))
    m = re.search(r"LC-DIG-[a-z]+-[0-9a-z]+", rep, re.I)
    num = m.group(0).upper() if m else re.sub(r"\s*\[.*?\]", "", " ".join(_strings(item.get("call_number")))).upper()
    pn = re.search(r"(?:print no\.|publishing co\., no\.|co\. no\.)\s*\"?(\d+)", " ".join(_strings(item.get("notes"))),
                   re.I)
    if pn and len(num) + len(pn.group(1)) + 8 <= 37:
        num += f", PRINT {pn.group(1)}"
    return num


def image_url(rec: dict) -> str | None:
    """The record's largest service JPEG up to 1100 px (the 1024 px 'v' file for most prints)."""
    best, size = None, 0
    for res in rec.get("resources") or []:
        for grp in res.get("files") or []:
            for f in grp:
                u, w, h = f.get("url", ""), f.get("width") or 0, f.get("height") or 0
                if f.get("mimetype") == "image/jpeg" and "/service/" in u and size < max(w, h) <= 1100:
                    best, size = u, max(w, h)
    return best


def collection_line(item: dict) -> str:
    """The LoC collection the print is kept in."""
    parts = [x.lower() for x in _strings(item.get("partof"))]
    if "photochrom prints" in parts:
        return "LOC PHOTOCHROM PRINT COLLECTION"
    if any("detroit publishing" in x for x in parts + [x.lower() for x in _strings(item.get("source_collection"))]):
        return "LOC DETROIT PUBLISHING CO. COLLECTION"
    return "LIBRARY OF CONGRESS"


def series_line(item: dict) -> str:
    """The catalogue's series inside the collection ("Views of Ireland"), when it is a real one."""
    s = " ".join(_strings(item.get("source_collection"))[:1])
    s = re.sub(r"\s+", " ", s).strip(" .")
    return "" if re.search(r"photochrom print collection|detroit publishing|^$", s, re.I) else s


# ---- the source --------------------------------------------------------------------------------------------------
class Gate:
    """One request at a time to loc.gov, GAP seconds apart, holding off after 429 or 503."""

    def __init__(self, gap: float = GAP):
        self.gap = gap
        self.lock = asyncio.Lock()
        self.last = 0.0
        self.until = 0.0
        self.backoff = BACKOFF

    async def run(self, call):
        async with self.lock:
            wait = max(self.last + self.gap, self.until) - time.time()
            if wait > 0:
                await asyncio.sleep(wait)
            try:
                out = await call()
                self.backoff = BACKOFF
                return out
            except httpx.HTTPStatusError as exc:
                if exc.response.status_code in (429, 503):
                    ra = exc.response.headers.get("retry-after", "")
                    pause = int(ra) if ra.isdigit() else self.backoff
                    self.until = time.time() + pause
                    self.backoff = min(1800, self.backoff * 2)
                    picrelay.log.warning("loc.gov said %d: waiting %d s", exc.response.status_code, pause)
                raise
            finally:
                self.last = time.time()


class Photochrom(Source):
    name = "photochrom"
    title = "PHOTOCHROM"

    def __init__(self, prints=None):
        ps = [Print(*p) for p in (PRINTS if prints is None else prints)]
        order = {k: n for n, (k, _, _) in enumerate(GROUPS)}
        ps.sort(key=lambda p: order[p.group])   # stable: the list order inside a group
        self.prints = ps
        self.slots = [p.lccn for p in ps]
        self.groups, first = [], 0
        for k, name, colour in GROUPS:
            n = sum(p.group == k for p in ps)
            if n:
                self.groups.append((name, colour, first, n))
                first += n
        self.group_of = [next(gi for gi, (_, _, f, n) in enumerate(self.groups) if f <= i < f + n)
                         for i in range(len(ps))]
        self.gate = Gate()

    def interval(self, i, on_screen):
        return LIST_AGE

    def _ring(self, cur):
        _, _, first, n = self.groups[self.group_of[cur]]
        out = [cur]
        for d in range(1, n):
            for j in (first + (cur - first + d) % n, first + (cur - first - d) % n):
                if j not in out:
                    out.append(j)
        return out

    def order(self, cur):
        return self._ring(cur)

    def on_view(self, cur):
        return self._ring(cur)[1:3]

    async def _net(self, f: Fetcher, url: str, max_age: float, kind: str, **params):
        """Through the gate only when the disk cache is too old (a cached answer costs loc.gov nothing)."""
        full = str(httpx.URL(url, params=params)) if params else url
        body_p, meta_p = f._paths(full)
        fresh = False
        if body_p.exists() and meta_p.exists():
            try:
                fresh = time.time() - picrelay.json.loads(meta_p.read_text())["fetched"] < max_age
            except (ValueError, KeyError, OSError):
                fresh = False

        async def call():
            if kind == "json":
                return await f.json(url, max_age, **params)
            return (await f.image(url, max_age, **params))[0]

        if fresh:
            return await call()
        for attempt in range(3):   # loc.gov is sometimes slow to answer: a timeout is tried again
            try:
                return await self.gate.run(call)
            except httpx.TransportError as exc:
                if attempt == 2:
                    raise RuntimeError(f"{type(exc).__name__} for {url}") from exc
                picrelay.log.info("%s for %s, trying again", type(exc).__name__, url)
                await asyncio.sleep(5)

    async def record(self, f: Fetcher, lccn: str) -> dict:
        # at=item,resources: only the parts used (a quarter of the size). The query is written out
        # by hand because loc.gov answers some items' "%2C" spelling with a redirect to itself.
        return await self._net(f, ITEM.format(lccn) + "?fo=json&at=item,resources", LIST_AGE, "json")

    async def fetch(self, f: Fetcher, i: int):
        p = self.prints[i]
        rec = await self.record(f, p.lccn)
        url = image_url(rec)
        if not url:
            picrelay.log.info("%s: no image in the record", p.lccn)
            return None
        im = await self._net(f, url, KEEP, "image")
        return make_shot(p, rec, im, url)


def record_date(item: dict) -> str:
    return (_strings(item.get("created_published")) + _strings(item.get("created_published_date")) + [""])[0]


def make_shot(p: Print, rec: dict, im: Image.Image, url: str = "") -> Shot:
    it = rec.get("item", {})
    title = plain_title(" ".join(_strings(it.get("title"))) or p.name)
    date = record_date(it)
    year = year_text(date, " ".join(_strings(it.get("sort_date"))))
    pub = publisher_line(it)
    subs = [place_line(it), date_line(date), "PHOTOCHROM PRINT", pub, photographer_line(it), collection_line(it),
            loc_number(it)]
    series = series_line(it)
    body = f"Catalogued in the series {series}." if series else ""
    # The card's title takes two lines of 24; a longer LoC title goes whole into the body under the short name.
    if len(textwrap.wrap(picrelay.screen_text(title, 200), picrelay.TITLE_COLS)) > 2:
        card_title, body = p.name, (title + ". " + body).strip()
    else:
        card_title = title
    prepared = anchored(im, find_print(im), p.anchor)
    return Shot(prepared, f"{p.lccn}:{url}", p.name, year, taken=0, style="P", title=card_title,
                subs=[s for s in subs if s], body=body, credit=CREDIT, age_line=False, max_crop=0.0)


def main():
    picrelay.run_main(Photochrom())


if __name__ == "__main__":
    main()
