"""Feeds the Open Cameras firmware (opencams.yaml) through the shared picture relay (picrelay.py): public
still-image webcams in groups, one at a time, each with its real image age and STALE when it has stopped changing.

  New England 511       Maine, New Hampshire and Vermont DOT cameras from New England 511's public camera list
                        and stills (newengland511.org/map/Cctv/<id>); list cached for a week. 511 gives no capture
                        time, so the age counts from when this PC saw the picture change (kept across restarts).
  NPS air quality       www.nps.gov/featurecontent/ard/webcams/images/<park>.jpg, with the capture time from the
                        park list NPSsitelist.txt (National Park Service, public domain)
  NPS webcams           the still behind each www.nps.gov/media/webcam/view.htm page (only ones hosted on
                        nps.gov; partner cameras on other sites are skipped), aged by its Last-Modified time
  USGS HVO              Hawaiian Volcano Observatory stills (volcanoes.usgs.gov/.../M.jpg), Last-Modified
  USGS AVO ashcam       Alaska Volcano Observatory webcam API (avo.alaska.edu/ashcam-api), which also carries
                        FAA weather cameras; capture time from the API
  DriveBC               BC Ministry of Transportation highway cameras (Open Government Licence - British
                        Columbia); capture time from www.drivebc.ca/api/webcams/<id>/
  Digitraffic           Fintraffic road weather cameras (CC BY 4.0), Last-Modified
  NZ Transport Agency   trafficnz.info camera stills (CC BY 4.0, attribution to NZ Transport Agency), Last-Modified
  Australian Antarctic  station webcams, the newest still linked from each station's page, with the time from
  Division              its file name. Personal, non-commercial display of the unaltered image: shown uncropped,
                        with the copyright credit on the card.
  US Antarctic Program  South Pole, McMurdo and Palmer station webcams (www.usap.gov/videoclipsandmaps): the
                        current file name from the page's own components/webcams.cfc call, aged by Last-Modified.
                        No licence is stated for the webcams; USAP asks that its images credit the NSF and be used
                        non-commercially, so the card credits both.
  Statens vegvesen      Norwegian road cameras (NLOD, cite Statens vegvesen): stills from
                        kamera.atlas.vegvesen.no/api/images/<id>, ids from the DATEX CCTV site table's open OGC
                        view. No capture time on the file, so the age counts from when this PC saw it change.
  NOAA NDBC BuoyCAMs    six-view strips from www.ndbc.noaa.gov/images/buoycam/ (public domain), the current file
                        from buoycams.php; the time is in the file name. Daylight only, about hourly; the two
                        clearest views are stacked.
  Caltrans              CWWP2 camera stills (cwwp2.dot.ca.gov/data/<district>/cctv/image/<name>/<name>.jpg);
                        Caltrans site content is public domain unless marked. Last-Modified.
  WSDOT                 Washington State DOT stills (images.wsdot.wa.gov), listed in WSDOT's open camera layer
                        (data.wsdot.wa.gov, "low volume" use). Last-Modified.
  ODOT TripCheck        Oregon DOT stills (tripcheck.com/roadcams/cams/<file>); the TripCheck FAQ allows use of
                        its images with ODOT credited. Last-Modified.
  CDOT COtrip           Colorado DOT stills listed by the keyless COtrip camera API (cotg.carsprogram.org),
                        with the capture time from the API (or Last-Modified for a stream's snapshot).
  UDOT Traffic          Utah DOT stills (udottraffic.utah.gov/map/Cctv/<id>), published as a public service.
                        Aged like 511.
  Not used: HPWREN (real-time images need a UC San Diego licence for automatic retrieval), Alaska 511 (DOT&PF
  copyright, permission needed), Iceland (no documented public source found).

Weather on each card: current conditions at the camera from Open-Meteo's forecast model (CC BY 4.0), one
request for every camera every 30 minutes. Coordinates come from the 511 and AVO lists, and from POS below
(town or landmark level) for the rest. Not shown when the last answer is over two hours old.

The camera on screen is fetched every minute, the rest of its group every 15 minutes, everything else hourly
(conditional requests, so an unchanged picture costs a 304). Only the camera on screen and its two neighbours
in its group are held on the screen.

Run: uv run python -m sensecap.opencams [--host sensecap-opencams.local] [--print] [--once [--save DIR]]
"""
import datetime as dt
import hashlib
import html
import json
import re
import time
from urllib.parse import quote

from . import picrelay
from .picrelay import Fetcher, Shot, Source

NE511 = "https://newengland511.org"
NE511_OFFLINE = "7063c3929559b480e4c4874b8064082603994c69"   # sha1 of the PNG 511 serves when a feed is down
NPS = "https://www.nps.gov"
HVO = "https://volcanoes.usgs.gov"
AVO = "https://avo.alaska.edu/ashcam-api/webcamApi/webcams"
DRIVEBC = "https://www.drivebc.ca"
AAD = "https://www.antarctica.gov.au/antarctic-operations/webcams"
USAP = "https://www.usap.gov"
VV = "https://kamera.atlas.vegvesen.no/api/images"
VV_OFFLINE = "4b5d5817496935bf9e6ada48c787b98b261028bd"   # Statens vegvesen's "Kamera er midlertidig ute av drift"
NDBC = "https://www.ndbc.noaa.gov"
CALTRANS = "https://cwwp2.dot.ca.gov/data"
WSDOT = "https://images.wsdot.wa.gov"
TRIPCHECK = "https://tripcheck.com/roadcams/cams"
COTRIP = "https://cotg.carsprogram.org/cameras_v1/api/cameras"
UDOT = "https://www.udottraffic.utah.gov"

# (group, colour, [(name, place, kind, ref)]). Names are "PLACE, VIEW": the picker puts the part before the
# comma on the first line. kind: 511 = "State|location text" on New England 511; aq = NPS air quality park
# code; nps = NPS webcam page id; hvo = USGS image path; avo = ashcam webcam code; bc = DriveBC camera id;
# fi = Digitraffic preset id; nz = trafficnz camera id; aad = Antarctic station; usap = "Station|camera";
# vv = Statens vegvesen camera id; buoy = NDBC station; ct = Caltrans "district/name"; wa = WSDOT image path;
# or = TripCheck file name; co = "co-<camera id>-<view>" or "snap-<stream code>" on COtrip; ut = "UT-<image id>".
GROUPS = [
    ("MAINE COAST", 0x3FA7B5, [
        ("BRUNSWICK, ROUTE 1", "Brunswick, Maine", "511", "Maine|RT1 Mile 77 NB (Brunswick)"),
        ("BATH, ROUTE 1", "Bath, Maine", "511", "Maine|RT1 Mile 6.7 SB Bath"),
        ("WISCASSET, ROUTE 1", "Wiscasset, Maine", "511", "Maine|Rt 1 Mile 095 (Wiscasset)"),
        ("EDGECOMB, ROUTE 1", "Edgecomb, Maine", "511", "Maine|RT1 Mile 95 SB (Edgecomb)"),
        ("ROCKLAND, FERRY", "Rockland, Maine", "511", "Maine|Rockland Terminal approach"),
        ("ROCKPORT, ROUTE 1", "Rockport, Maine", "511", "Maine|RT1 rockport"),
        ("BELFAST, ROUTE 1", "Belfast, Maine", "511", "Maine|Rt1 Mile 3 SB (Belfast)"),
        ("STOCKTON SPRINGS, RT 1", "Stockton Springs, Maine", "511", "Maine|RT1 Mile 164 NB (Stockton Springs)"),
        ("VERONA ISLAND, ROUTE 1", "Verona Island, Maine", "511", "Maine|RT1 Mile 172 SB (Verona Island)"),
        ("ELLSWORTH, ROUTE 1A", "Ellsworth, Maine", "511", "Maine|RT1A Mile 63 NB (Ellsworth)"),
        ("ACADIA", "Acadia National Park, Maine", "aq", "acad"),
    ]),
    ("MAINE ROADS", 0x8AA65A, [
        ("PORTLAND, I-295", "Portland, Maine", "511", "Maine|I-295 Mile 05 NB (Portland)"),
        ("SOUTH PORTLAND, I-295", "South Portland, Maine", "511", "Maine|I-295 Mile 03 SB (South Portland)"),
        ("FALMOUTH, I-295", "Falmouth, Maine", "511", "Maine|I-295 Mile 10 NB (Falmouth)"),
        ("MONSON, ROUTE 6", "Monson, Maine", "511", "Maine|Rt6 Monson (RWIS)"),
        ("FRYEBURG, ROUTE 302", "Fryeburg, Maine", "511", "Maine|RT 302 Mile 53 EB (Fryeburg)"),
        ("SANDY RIVER, ROUTE 4", "Sandy River Plantation, Maine", "511",
         "Maine|Maine DOT - Rt. 4 SB Sandy River RWIS"),
        ("WESLEY, ROUTE 9", "Wesley, Maine", "511", "Maine|Maine DOT - Rt. 9 EB Wesley RWIS"),
        ("MEDWAY, I-95", "Medway, Maine", "511", "Maine|I-95 Mile 244 NB (Medway)"),
        ("MARS HILL, ROUTE 1", "Mars Hill, Maine", "511", "Maine|RT1 Mile 430 NB (Mars Hill)"),
        ("CARIBOU, ROUTE 1", "Caribou, Maine", "511", "Maine|RT1 Mile 460 (Caribou)"),
        ("VAN BUREN, ROUTE 1", "Van Buren, Maine", "511", "Maine|Rt1 Mile 480 SB (Van Buren)"),
        ("ALLAGASH, ROUTE 161", "Allagash, Maine", "511", "Maine|Rt 161 mile 81 (Allagash)"),
    ]),
    ("BANGOR", 0xA07CC0, [
        ("BANGOR, I-95 MILE 180", "Bangor, Maine", "511", "Maine|I-95 Mile 180 NB (Bangor)"),
        ("BANGOR, I-95 MILE 182", "Bangor, Maine", "511", "Maine|I-95 Mile 182 NB (Bangor)"),
        ("BANGOR, I-95 SOUTHBOUND", "Bangor, Maine", "511", "Maine|I-95 Mile 182 SB (Bangor)"),
        ("BANGOR, CHASE ROAD", "Bangor, Maine", "511", "Maine|Bangor"),
        ("BANGOR, I-395", "Bangor, Maine", "511", "Maine|I-395 Mile 0 WB (Bangor)"),
        ("BREWER, I-395", "Brewer, Maine", "511", "Maine|I-395 Mile 6 NB (Brewer)"),
        ("ORONO, I-95", "Orono, Maine", "511", "Maine|I-95 Mile 191 SB (Orono)"),
    ]),
    ("WHITE MOUNTAINS", 0xB05C8A, [
        ("CONWAY, ROUTE 16", "Conway, New Hampshire", "511", "New Hampshire|16 NH 302 Eastman"),
        ("CONWAY, BARNES ROAD", "Conway, New Hampshire", "511", "New Hampshire|16 NH 302 Barnes Rd"),
        ("OSSIPEE, ROUTE 16", "Ossipee, New Hampshire", "511", "New Hampshire|16 N MM 56.6 - RWIS"),
        ("GORHAM, ROUTE 16", "Gorham, New Hampshire", "511", "New Hampshire|NH 16 N 109.6 - US 2 Gorham"),
        ("THORNTON, I-93", "Thornton, New Hampshire", "511", "New Hampshire|93 S, MM 95.9, RWIS Station"),
        ("WOODSTOCK, I-93", "Woodstock, New Hampshire", "511", "New Hampshire|93 N, MM 99.6"),
        ("LINCOLN, I-93", "Lincoln, New Hampshire", "511", "New Hampshire|93 N, MM 102.6, RWIS Station"),
        ("KINSMAN NOTCH, NH 112", "Woodstock, New Hampshire", "511", "New Hampshire|112 W MM 14.8 RWIS Station"),
        ("FRANCONIA NOTCH, I-93", "Franconia, New Hampshire", "511", "New Hampshire|93 S, MM 108.2"),
        ("FRANCONIA, I-93", "Franconia, New Hampshire", "511", "New Hampshire|93 S, MM 117.6"),
        ("LITTLETON, I-93", "Littleton, New Hampshire", "511", "New Hampshire|93 S MM 124.6 NH 302"),
        ("JEFFERSON, ROUTE 115", "Jefferson, New Hampshire", "511", "New Hampshire|115 S MM 4.0 - RWIS"),
        ("LANCASTER, ROUTE 3", "Lancaster, New Hampshire", "511", "New Hampshire|3 S MM 163.1 CCTV"),
    ]),
    ("VERMONT", 0xC9773E, [
        ("STOWE, ROUTE 108", "Stowe, Vermont", "511", "Vermont|Stowe VT-108"),
        ("JAY, ROUTE 105", "Jay, Vermont", "511", "Vermont|JAY VT-105 West"),
        ("CANAAN, ROUTE 114", "Canaan, Vermont", "511", "Vermont|CANAAN VT-114 South"),
        ("WESTMORE, ROUTE 5A", "Westmore, Vermont", "511", "Vermont|WESTMORE VT-5A South"),
        ("GRAND ISLE, ROUTE 314", "Grand Isle, Vermont", "511", "Vermont|GRAND ISLE VT-314 West"),
        ("BUELS GORE, ROUTE 17", "Buels Gore, Vermont", "511", "Vermont|BUELS GORE VT-17 East"),
        ("RIPTON, ROUTE 125", "Ripton, Vermont", "511", "Vermont|Ripton VT-125 Snowbowl"),
        ("MENDON, ROUTE 4", "Mendon, Vermont", "511", "Vermont|MENDON MOUNTAIN US-4 East"),
        ("QUECHEE, ROUTE 4", "Quechee, Vermont", "511", "Vermont|QUECHEE US-4"),
        ("WINHALL, ROUTE 11", "Winhall, Vermont", "511", "Vermont|WINHALL VT-11 EB West"),
        ("BELLOWS FALLS, BRIDGE", "Bellows Falls, Vermont", "511", "Vermont|Bellows Falls Arch Bridge CCTV"),
        ("SEARSBURG, ROUTE 9", "Searsburg, Vermont", "511", "Vermont|SEARSBURG VT-9 East"),
    ]),
    ("EASTERN PARKS", 0x5E9E6E, [
        ("LOOK ROCK, SMOKIES", "Great Smoky Mtns NP, Tennessee", "aq", "grsm"),
        ("PURCHASE KNOB, SMOKIES", "Great Smoky Mtns, N. Carolina", "aq", "grpk"),
        ("KUWOHI, SMOKIES", "Great Smoky Mtns NP, Tennessee", "aq", "grcd"),
        ("SHENANDOAH", "Shenandoah NP, Virginia", "aq", "shen"),
        ("WASHINGTON, NATIONAL MALL", "Washington, D.C.", "aq", "wash"),
        ("BOSTON LIGHT, EAST", "Boston Harbor, Massachusetts", "nps", "D5BED697-F515-890D-5B26E4B45F0CE3D8"),
        ("BUNKER HILL, SOUTH", "Boston, Massachusetts", "nps", "B1447BC9-A568-BC47-B0BE8A051F9D441E"),
        ("DORCHESTER HTS, EAST", "Boston, Massachusetts", "nps", "5A35A7A4-0CCF-4AF4-A02A-545094FB42E1"),
    ]),
    ("WESTERN PARKS", 0xD9A441, [
        ("YELLOWSTONE, WASHBURN", "Yellowstone NP, Wyoming", "nps", "81B4689E-1DD8-B71B-0B8741319EA29FD3"),
        ("YELLOWSTONE, MAMMOTH", "Yellowstone NP, Wyoming", "nps", "696F20E1-F421-B232-FE72D6D85B157422"),
        ("GLACIER, LAKE MCDONALD", "Glacier NP, Montana", "nps", "81B4690A-1DD8-B71B-0B2D069E1CB02E6A"),
        ("MOUNT RAINIER", "Mount Rainier NP, Washington", "nps", "81B46307-1DD8-B71B-0B72918A4B2EB790"),
        ("MOUNT RAINIER, TATOOSH", "Mount Rainier NP, Washington", "nps", "81B46402-1DD8-B71B-0B95C911C1395AAC"),
        ("OLYMPIC, HURRICANE RIDGE", "Olympic NP, Washington", "nps", "81B46251-1DD8-B71B-0B29B9750DE273B5"),
        ("CRATER LAKE", "Crater Lake NP, Oregon", "nps", "BAB9400D-C123-A696-F87EB5B6A61F30D6"),
        ("ROCKY MOUNTAIN, LONGS PEAK", "Rocky Mountain NP, Colorado", "nps", "81B46847-1DD8-B71B-0B46D032F33B54DF"),
        ("GRAND CANYON", "Grand Canyon NP, Arizona", "aq", "grca"),
        ("GRAND TETON", "Grand Teton NP, Wyoming", "aq", "grte"),
        ("YOSEMITE, TURTLEBACK DOME", "Yosemite NP, California", "aq", "yose"),
        ("BIG BEND", "Big Bend NP, Texas", "aq", "bibe"),
    ]),
    ("CASCADES", 0x2E7D5B, [
        ("SNOQUALMIE PASS, I-90", "Snoqualmie Pass, Washington", "wa", "sc/090VC05200"),
        ("STEVENS PASS, US 2", "Stevens Pass, Washington", "wa", "nc/002vc06430"),
        ("WHITE PASS, US 12", "White Pass, Washington", "wa", "sc/012vc15095"),
        ("LOUP LOUP PASS, SR 20", "Okanogan, Washington", "wa", "nc/020vc21450"),
        ("GOVERNMENT CAMP, US 26", "Government Camp, Oregon", "or", "US26 at Govt Camp Lp Rd_pid1776.JPG"),
        ("WILLAMETTE PASS, OR 58", "Willamette Pass, Oregon", "or", "Willamette Pass_pid3351.JPG"),
        ("DIAMOND LAKE, OR 138", "Diamond Lake, Oregon", "or", "ORE230 at ORE138 Diamond Lake_pid2289.JPG"),
        ("UNION CREEK, OR 62", "Prospect, Oregon", "or", "ORE62 at Union Creek_pid2920.JPG"),
    ]),
    ("OREGON COAST", 0x2B9FD6, [
        ("ASTORIA, MEGLER BRIDGE", "Astoria, Oregon", "wa", "sw/101vc00050"),
        ("LINCOLN CITY, US 101", "Lincoln City, Oregon", "or", "US101 at Lincoln City at D River_pid2989.JPG"),
        ("DEPOE BAY, HARBOR", "Depoe Bay, Oregon", "or", "Depoe Bay USCG_pid4906.jpg"),
        ("NEWPORT, YAQUINA BRIDGE", "Newport, Oregon", "or", "Yaquina Bay Bridge_pid2770.JPG"),
        ("NEWPORT, YAQUINA JETTY", "Newport, Oregon", "or", "Yaquina Bay Jetty_pid2766.JPG"),
        ("CHARLESTON, COOS BAY BAR", "Charleston, Oregon", "or", "Coos River Charleston USCG_pid4908.jpg"),
        ("GOLD BEACH, US 101", "Gold Beach, Oregon", "or", "US101 at Gold Beach_pid2336.JPG"),
    ]),
    ("CALIFORNIA", 0xE6C619, [
        ("BERRY SUMMIT, SR 299", "Blue Lake, California", "ct", "d1/sr299berrysummitvistapointlookingwestc040"),
        ("MOUNT SHASTA, I-5", "Mount Shasta, California", "ct", "d2/centralmtshasta"),
        ("BAY BRIDGE, TOWER", "San Francisco, California", "ct", "d4/tvd32i80baybridgesastowereast"),
        ("DONNER SUMMIT, I-80", "Soda Springs, California", "ct", "d3/hwy80atdonnersummit"),
        ("DONNER LAKE, I-80", "Truckee, California", "ct", "d3/hwy80atdonnerlake"),
        ("BROCKWAY SUMMIT, SR 267", "Kings Beach, California", "ct", "d3/hwy267atbrockwaysummit"),
        ("TAHOE CITY, SR 89", "Tahoe City, California", "ct", "d3/hwy89athwy28"),
        ("ECHO SUMMIT, US 50", "South Lake Tahoe, California", "ct", "d3/hwy50atechosummit"),
        ("BRIDGEPORT, US 395", "Bridgeport, California", "ct", "d9/us395bridgeport"),
        ("CONWAY SUMMIT, US 395", "Lee Vining, California", "ct", "d9/us395conwaysummit"),
        ("CRESTVIEW, US 395", "Mammoth Lakes, California", "ct", "d9/us395crestview"),
        ("MAMMOTH LAKES, SR 203", "Mammoth Lakes, California", "ct", "d9/sr203mammothmountain"),
    ]),
    ("UTAH", 0x9E4F2E, [
        ("GARDEN CITY, US 89", "Garden City, Utah", "ut", "UT-178714"),
        ("ALTA, LITTLE COTTONWOOD", "Alta, Utah", "ut", "UT-178136"),
        ("BRIGHTON, BIG COTTONWOOD", "Brighton, Utah", "ut", "UT-177322"),
        ("BALD MOUNTAIN PASS, SR 150", "Kamas, Utah", "ut", "UT-178929"),
        ("WOLF CREEK PASS, SR 35", "Hanna, Utah", "ut", "UT-178574"),
        ("DANIELS SUMMIT, US 40", "Heber City, Utah", "ut", "UT-177863"),
        ("ARCHES, US 191", "Moab, Utah", "ut", "UT-173960"),
        ("MOAB, US 191", "Moab, Utah", "ut", "UT-178454"),
        ("BRIAN HEAD, SR 143", "Brian Head, Utah", "ut", "UT-178742"),
        ("SPRINGDALE, ZION", "Springdale, Utah", "ut", "UT-178239"),
    ]),
    ("ROCKIES", 0x5468C8, [
        ("EISENHOWER TUNNEL, I-70", "Silverthorne, Colorado", "co", "snap-070W21590CAM1RHS"),
        ("VAIL PASS, I-70", "Vail, Colorado", "co", "snap-070E19010CAM1RP1"),
        ("FREMONT PASS, CO 91", "Leadville, Colorado", "co", "co-1020-1"),
        ("INDEPENDENCE PASS, CO 82", "Aspen, Colorado", "co", "co-9297-0"),
        ("CRESTED BUTTE, CO 135", "Crested Butte, Colorado", "co", "co-9268-0"),
        ("MONARCH PASS, US 50", "Monarch Pass, Colorado", "co", "co-944-1"),
        ("RED MOUNTAIN PASS, US 550", "Ouray, Colorado", "co", "co-20372-2"),
        ("SILVERTON, US 550", "Silverton, Colorado", "co", "co-951-0"),
        ("WOLF CREEK PASS, US 160", "Pagosa Springs, Colorado", "co", "co-21301-0"),
    ]),
    ("VOLCANOES", 0xE0563C, [
        ("KILAUEA, HALEMAUMAU", "Hawaii Volcanoes NP, Hawaii", "hvo", "/cams/S2cam/images/M.jpg"),
        ("KILAUEA, CALDERA", "Hawaii Volcanoes NP, Hawaii", "hvo", "/observatories/hvo/cams/K2cam/images/M.jpg"),
        ("KILAUEA, WEST VENT", "Hawaii Volcanoes NP, Hawaii", "hvo", "/observatories/hvo/cams/V1cam/images/M.jpg"),
        ("MAUNA LOA, FROM MAUNA KEA", "Mauna Kea, Hawaii", "hvo", "/observatories/hvo/cams/MKcam/images/M.jpg"),
        ("HAWAII VOLCANOES", "Hawaii Volcanoes NP, Hawaii", "aq", "havo"),
        ("SPURR, SUMMIT", "Mount Spurr, Alaska", "avo", "spurr_spcl-summit"),
        ("REDOUBT", "Redoubt Volcano, Alaska", "avo", "redoubt"),
        ("AUGUSTINE, FROM HOMER", "Homer, Alaska", "avo", "augustine"),
        ("SHISHALDIN", "Unimak Island, Alaska", "avo", "shishaldin_brpk"),
        ("PAVLOF", "Alaska Peninsula, Alaska", "avo", "pavlof_blha"),
        ("CLEVELAND", "Chuginadak Island, Alaska", "avo", "cleveland_clco"),
    ]),
    ("ALASKA", 0x7FA8D8, [
        ("DENALI", "Denali NP, Alaska", "aq", "dena"),
        ("GLACIER BAY, LAGOON", "Glacier Bay NP, Alaska", "nps", "81B46702-1DD8-B71B-0BF47E9DB5A237C2"),
        ("GLACIER BAY, LOWER BAY", "Glacier Bay NP, Alaska", "nps", "81B4672D-1DD8-B71B-0B04336F55ECDD47"),
        ("HOMER, SOUTHWEST", "Homer, Alaska", "avo", "homer-SW"),
        ("ANCHORAGE, NORTHWEST", "Anchorage, Alaska", "avo", "anchorage-NW"),
        ("SITKA, WEST", "Sitka, Alaska", "avo", "sitka-W"),
        ("LAKE CLARK PASS", "Lake Clark Pass, Alaska", "avo", "lakeClarkPassEast-NE"),
    ]),
    ("CANADA", 0xC84B4B, [
        ("ROGERS PASS", "Rogers Pass, British Columbia", "bc", "101"),
        ("KICKING HORSE, CANYON", "Golden, British Columbia", "bc", "214"),
        ("COQUIHALLA SUMMIT", "Coquihalla, British Columbia", "bc", "685"),
        ("DUFFEY LAKE ROAD", "Lillooet, British Columbia", "bc", "182"),
    ]),
    ("NORWAY", 0xBA2D4E, [
        ("NORDKAPP, E69", "Nordkapp, Norway", "vv", "2000012_1"),
        ("TROMSO, BREIVIKA", "Tromso, Norway", "vv", "1900098_1"),
        ("SVOLVAER, FERRY QUAY", "Svolvaer, Lofoten, Norway", "vv", "3001056_1"),
        ("RAMBERG, AKKARVIKA", "Flakstad, Lofoten, Norway", "vv", "1829025_1"),
        ("REINE, KAKERN BRIDGE", "Moskenes, Lofoten, Norway", "vv", "1829015_1"),
        ("SALTFJELLET, E6", "Arctic Circle, Norway", "vv", "1829006_2"),
        ("ATLANTIC ROAD, FV64", "Averoy, Norway", "vv", "3000819_2"),
        ("GEIRANGER, KORSMYRA", "Geiranger, Norway", "vv", "1529007_2"),
        ("GEIRANGER, DJUPVATNET", "Geiranger, Norway", "vv", "3001140_1"),
        ("SOGNEFJELLET, FV55", "Lom, Norway", "vv", "0529029_1"),
        ("LAERDAL, SELTUN", "Laerdal, Norway", "vv", "3000161_1"),
        ("AURLAND, STEGASTEIN", "Aurland, Norway", "vv", "3000440_1"),
        ("HARDANGERVIDDA, DYRANUT", "Eidfjord, Norway", "vv", "1229001_1"),
        ("BERGEN, NORDHORDLAND BRU", "Bergen, Norway", "vv", "1229015_2"),
    ]),
    ("FINLAND", 0x9FC3E6, [
        ("KILPISJARVI, ROAD 21", "Enontekio, Finland", "fi", "C1453501"),
        ("SAARISELKA, ROAD 4", "Inari, Finland", "fi", "C1450401"),
        ("NUORGAM, ROAD 970", "Utsjoki, Finland", "fi", "C1453301"),
        ("ARCTIC CIRCLE, ROAD 4", "Rovaniemi, Finland", "fi", "C1452601"),
    ]),
    ("NEW ZEALAND", 0x4FB08A, [
        ("DESERT ROAD, SUMMIT", "Waiouru, New Zealand", "nz", "608"),
        ("LINDIS PASS", "Lindis Pass, New Zealand", "nz", "725"),
        ("PUKAKI, HIGHWAY 80", "Twizel, New Zealand", "nz", "731"),
        ("FRANZ JOSEF", "Franz Josef, New Zealand", "nz", "664"),
    ]),
    ("OPEN OCEAN", 0x1F4F9A, [
        ("NEAH BAY, BUOY 46087", "Strait of Juan de Fuca", "buoy", "46087"),
        ("GULF OF ALASKA, BUOY 46001", "175 nm SE of Kodiak, Alaska", "buoy", "46001"),
        ("NORTH HAWAII, BUOY 51000", "245 nm NE of Honolulu", "buoy", "51000"),
        ("WEST HAWAII, BUOY 51003", "205 nm SW of Honolulu", "buoy", "51003"),
    ]),
    ("ANTARCTICA", 0xDDE6EE, [
        ("SOUTH POLE, STATION", "South Pole, Antarctica", "usap", "South Pole|aro"),
        ("SOUTH POLE, DARK SECTOR", "South Pole, Antarctica", "usap", "South Pole|darksector"),
        ("MCMURDO, ARRIVAL HEIGHTS", "McMurdo, Antarctica", "usap", "McMurdo|arrivalHeights"),
        ("MCMURDO, OB HILL", "McMurdo, Antarctica", "usap", "McMurdo|boreSite"),
        ("MCMURDO, HUT POINT", "McMurdo, Antarctica", "usap", "McMurdo|mobileCam"),
        ("PALMER STATION", "Palmer, Antarctica", "usap", "Palmer|palmer"),
        ("TORGERSEN, PENGUINS", "Palmer, Antarctica", "usap", "Palmer|penguin"),
        ("CASEY STATION", "Casey, Antarctica", "aad", "casey"),
        ("DAVIS STATION", "Davis, Antarctica", "aad", "davis"),
        ("MAWSON STATION", "Mawson, Antarctica", "aad", "mawson"),
    ]),
]
CAMS = [c for _, _, cams in GROUPS for c in cams]
GROUP_OF = [gi for gi, (_, _, cams) in enumerate(GROUPS) for _ in cams]
FIRST = [sum(len(g[2]) for g in GROUPS[:gi]) for gi in range(len(GROUPS))]

# Approximate positions (lat, lon) for the cameras whose feeds don't carry one; enough for weather.
POS = {
    "acad": (44.35, -68.23), "81B4689E-1DD8-B71B-0B8741319EA29FD3": (44.80, -110.43),
    "696F20E1-F421-B232-FE72D6D85B157422": (44.98, -110.70), "81B4690A-1DD8-B71B-0B2D069E1CB02E6A": (48.62, -113.87),
    "81B46307-1DD8-B71B-0B72918A4B2EB790": (46.79, -121.74), "81B46402-1DD8-B71B-0B95C911C1395AAC": (46.79, -121.74),
    "81B46251-1DD8-B71B-0B29B9750DE273B5": (47.97, -123.50), "BAB9400D-C123-A696-F87EB5B6A61F30D6": (42.91, -122.14),
    "81B46847-1DD8-B71B-0B46D032F33B54DF": (40.36, -105.56), "grca": (36.06, -112.18), "grte": (43.73, -110.80),
    "yose": (37.71, -119.70), "bibe": (29.30, -103.18), "grsm": (35.63, -83.94), "grpk": (35.59, -83.07),
    "grcd": (35.56, -83.50), "shen": (38.52, -78.43), "wash": (38.89, -77.03),
    "D5BED697-F515-890D-5B26E4B45F0CE3D8": (42.33, -70.89), "B1447BC9-A568-BC47-B0BE8A051F9D441E": (42.38, -71.06),
    "5A35A7A4-0CCF-4AF4-A02A-545094FB42E1": (42.33, -71.05),
    "/cams/S2cam/images/M.jpg": (19.41, -155.28), "/observatories/hvo/cams/K2cam/images/M.jpg": (19.41, -155.28),
    "/observatories/hvo/cams/V1cam/images/M.jpg": (19.41, -155.28),
    "/observatories/hvo/cams/MKcam/images/M.jpg": (19.82, -155.47), "havo": (19.42, -155.26),
    "dena": (63.73, -148.96), "81B46702-1DD8-B71B-0BF47E9DB5A237C2": (58.45, -135.88),
    "81B4672D-1DD8-B71B-0B04336F55ECDD47": (58.45, -135.88),
    "101": (51.30, -117.52), "214": (51.30, -116.95), "685": (49.60, -121.10), "182": (50.40, -122.40),
    "C1453501": (69.05, 20.80), "C1450401": (68.42, 27.42), "C1453301": (70.08, 27.87), "C1452601": (66.54, 25.85),
    "608": (-39.35, 175.73), "725": (-44.59, 169.65), "731": (-44.20, 170.12), "664": (-43.39, 170.18),
    "casey": (-66.28, 110.53), "davis": (-68.58, 77.97), "mawson": (-67.60, 62.87),
    # US Antarctic Program
    "South Pole|aro": (-89.99, 0.0), "South Pole|darksector": (-89.99, 0.0), "McMurdo|arrivalHeights": (-77.85, 166.67),
    "McMurdo|boreSite": (-77.85, 166.67), "McMurdo|mobileCam": (-77.85, 166.67), "Palmer|palmer": (-64.77, -64.05),
    "Palmer|penguin": (-64.77, -64.08),
    # Norway (town or landmark level)
    "2000012_1": (71.16, 25.78), "1900098_1": (69.68, 18.99), "3001056_1": (68.23, 14.55), "1829025_1": (67.96, 13.15),
    "1829015_1": (68.02, 13.18), "1829006_2": (66.56, 15.32), "3000819_2": (63.02, 7.34), "1529007_2": (62.13, 7.18),
    "3001140_1": (62.03, 7.32), "0529029_1": (61.57, 8.00), "3000161_1": (61.05, 7.70), "3000440_1": (60.91, 7.21),
    "1229001_1": (60.37, 7.49), "1229015_2": (60.53, 5.26),
    # NDBC buoys
    "46087": (48.49, -124.73), "46001": (56.30, -148.03), "51000": (23.53, -153.75), "51003": (19.15, -160.62),
    # Caltrans
    "d1/sr299berrysummitvistapointlookingwestc040": (40.90, -123.78), "d2/centralmtshasta": (41.31, -122.32),
    "d4/tvd32i80baybridgesastowereast": (37.82, -122.36), "d3/hwy80atdonnersummit": (39.34, -120.35),
    "d3/hwy80atdonnerlake": (39.33, -120.29), "d3/hwy267atbrockwaysummit": (39.26, -120.07),
    "d3/hwy89athwy28": (39.17, -120.15), "d3/hwy50atechosummit": (38.81, -120.03),
    "d9/us395bridgeport": (38.23, -119.22), "d9/us395conwaysummit": (38.09, -119.18),
    "d9/us395crestview": (37.75, -118.98), "d9/sr203mammothmountain": (37.64, -118.92),
    # WSDOT and TripCheck
    "sc/090VC05200": (47.42, -121.41), "nc/002vc06430": (47.75, -121.09), "sc/012vc15095": (46.64, -121.38),
    "nc/020vc21450": (48.39, -119.90), "sw/101vc00050": (46.23, -123.86),
    "US26 at Govt Camp Lp Rd_pid1776.JPG": (45.30, -121.75), "Willamette Pass_pid3351.JPG": (43.59, -122.03),
    "ORE230 at ORE138 Diamond Lake_pid2289.JPG": (43.18, -122.13), "ORE62 at Union Creek_pid2920.JPG": (42.91, -122.45),
    "US101 at Lincoln City at D River_pid2989.JPG": (44.96, -124.02), "Depoe Bay USCG_pid4906.jpg": (44.81, -124.06),
    "Yaquina Bay Bridge_pid2770.JPG": (44.62, -124.06), "Yaquina Bay Jetty_pid2766.JPG": (44.61, -124.07),
    "Coos River Charleston USCG_pid4908.jpg": (43.35, -124.33), "US101 at Gold Beach_pid2336.JPG": (42.43, -124.41),
    # UDOT
    "UT-178714": (41.95, -111.40), "UT-178136": (40.59, -111.63), "UT-177322": (40.60, -111.58),
    "UT-178929": (40.69, -110.90), "UT-178574": (40.49, -111.03), "UT-177863": (40.30, -111.26),
    "UT-173960": (38.61, -109.61), "UT-178454": (38.60, -109.58), "UT-178742": (37.66, -112.84),
    "UT-178239": (37.20, -112.99),
    # CDOT
    "snap-070W21590CAM1RHS": (39.68, -105.89), "snap-070E19010CAM1RP1": (39.53, -106.22), "co-1020-1": (39.37, -106.19),
    "co-9297-0": (39.11, -106.55), "co-9268-0": (38.86, -106.97), "co-944-1": (38.50, -106.33),
    "co-20372-2": (37.93, -107.68), "co-951-0": (37.81, -107.67), "co-21301-0": (37.48, -106.78),
}

METEO = "https://api.open-meteo.com/v1/forecast"
WX = {0: "CLEAR", 1: "MOSTLY CLEAR", 2: "PARTLY CLOUDY", 3: "OVERCAST", 45: "FOG", 48: "FREEZING FOG",
      51: "LIGHT DRIZZLE", 53: "DRIZZLE", 55: "HEAVY DRIZZLE", 56: "FREEZING DRIZZLE", 57: "FREEZING DRIZZLE",
      61: "LIGHT RAIN", 63: "RAIN", 65: "HEAVY RAIN", 66: "FREEZING RAIN", 67: "FREEZING RAIN",
      71: "LIGHT SNOW", 73: "SNOW", 75: "HEAVY SNOW", 77: "SNOW GRAINS", 80: "SHOWERS", 81: "SHOWERS",
      82: "HEAVY SHOWERS", 85: "SNOW SHOWERS", 86: "SNOW SHOWERS", 95: "THUNDERSTORM", 96: "THUNDER, HAIL",
      99: "THUNDER, HAIL"}
COMPASS = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"]


def weather_line(cur: dict) -> str:
    """'LIGHT SNOW, 28°F, NW 12 MPH' from Open-Meteo's current block."""
    sky = WX.get(int(cur.get("weather_code", -1)), "")
    temp = f"{round(cur['temperature_2m'])}°F"
    mph = round(cur.get("wind_speed_10m") or 0)
    wind = "CALM" if mph < 1 else f"{COMPASS[int(((cur.get('wind_direction_10m') or 0) + 22.5) // 45) % 8]} {mph} MPH"
    parts = [p for p in (sky, temp, wind) if p]
    line = ", ".join(parts)
    return line if len(line) <= 37 else ", ".join(p for p in (sky, temp) if p)


STALE = {"511": 2 * 3600, "aq": 3 * 3600, "nps": 12 * 3600, "hvo": 2 * 3600, "avo": 3 * 3600, "bc": 2 * 3600,
         "fi": 2 * 3600, "nz": 2 * 3600, "aad": 6 * 3600, "usap": 3 * 3600, "vv": 2 * 3600,
         "buoy": 20 * 3600, "ct": 2 * 3600, "wa": 2 * 3600, "or": 2 * 3600, "co": 2 * 3600, "ut": 2 * 3600}
# Buoy cameras send pictures only in daylight, so a night (up to about 18 hours in an Alaskan winter) is normal.
TZ = {"EST": -5, "EDT": -4, "CST": -6, "CDT": -5, "MST": -7, "MDT": -6, "PST": -8, "PDT": -7,
      "AKST": -9, "AKDT": -8, "HST": -10}
DIRS = {"NB": "NORTHBOUND", "SB": "SOUTHBOUND", "EB": "EASTBOUND", "WB": "WESTBOUND"}


def _key(body: bytes) -> str:
    return hashlib.sha1(body).hexdigest()


def _blank(im) -> bool:
    """A mostly white "temporarily unavailable" card (Caltrans, TripCheck) instead of a picture."""
    g = im.convert("L").resize((64, 48))
    px = g.tobytes()
    return sum(p > 235 for p in px) > 0.7 * len(px)


async def _ne_list(f: Fetcher, state: str) -> list:
    """Every camera New England 511 lists for a state. It answers at most 100 rows a request, so page."""
    out, start = [], 0
    while True:
        q = json.dumps({"columns": [{"data": "state", "name": "", "search": {"value": state}}],
                        "start": start, "length": 100})
        page = await f.json(f"{NE511}/List/GetData/Cameras", 7 * 86400, query=q)
        out += page.get("data") or []
        start += 100
        if not page.get("data") or start >= int(page.get("recordsFiltered") or 0):
            return out


def _tripcheck_bottom(im) -> float:
    """Where TripCheck's white caption bar starts (some also have a camera owner's credit band below it)."""
    g = im.convert("L").resize((96, im.height))
    rows = g.tobytes()
    for y in range(int(im.height * 0.6), im.height - 4):
        if all(sum(rows[(y + k) * 96:(y + k + 1) * 96]) > 96 * 200 for k in range(4)):
            return (y - 1) / im.height
    return 0.988


def _buoy_views(im):
    """The two clearest of a BuoyCAM strip's six views (480 x 270 each above a caption band), stacked."""
    from PIL import Image, ImageStat
    w = im.width // 6
    h = min(im.height, w * 9 // 16)
    views = [im.crop((k * w, 0, (k + 1) * w, h)).convert("RGB") for k in range(6)]

    def score(v):
        g = v.convert("L").resize((60, 34))
        mean = ImageStat.Stat(g).mean[0]
        glare = sum(p > 245 for p in g.tobytes()) / (60 * 34)
        return -abs(mean - 115) - 300 * glare
    best = sorted(sorted(range(6), key=lambda k: score(views[k]), reverse=True)[:2])
    out = Image.new("RGB", (w, 2 * h))
    for n, k in enumerate(best):
        out.paste(views[k], (0, n * h))
    return out


class OpenCams(Source):
    name = "opencams"
    title = "OPEN CAMERAS"
    slots = [c[3].split("|")[-1] for c in CAMS]   # 511 keys as before, so known change times carry over
    groups = [(name, colour, FIRST[gi], len(cams)) for gi, (name, colour, cams) in enumerate(GROUPS)]
    headers = {"Digitraffic-User": "sensecap-firmware"}   # Fintraffic asks apps to name themselves

    def __init__(self):
        self.cur = 0
        self.pos: list[tuple[float, float] | None] = [POS.get(c[3]) for c in CAMS]
        self.wx: list[str] = [""] * len(CAMS)
        self.wx_at = 0.0          # when the weather in self.wx was fetched
        self.wx_try = 0.0

    # ---- weather: one Open-Meteo request for every camera ---------------------------------------------
    async def _positions(self, f: Fetcher):
        if any(p is None and c[2] == "511" for p, c in zip(self.pos, CAMS)):
            by_state = {}
            for i, (_, _, kind, ref) in enumerate(CAMS):
                if kind != "511" or self.pos[i]:
                    continue
                state, loc = ref.split("|", 1)
                if state not in by_state:
                    by_state[state] = await _ne_list(f, state)
                cam = next((c for c in by_state[state] if c.get("location", "").strip() == loc), None)
                m = re.search(r"POINT \(([-\d.]+) ([-\d.]+)\)", json.dumps(cam.get("latLng")) if cam else "")
                if m:
                    self.pos[i] = (float(m.group(2)), float(m.group(1)))
        if any(p is None and c[2] == "avo" for p, c in zip(self.pos, CAMS)):
            cams = {c.get("webcamCode"): c for c in (await f.json(AVO, 86400))["webcams"]}
            for i, (_, _, kind, ref) in enumerate(CAMS):
                c = cams.get(ref) if kind == "avo" else None
                if c and c.get("latitude") and c.get("longitude"):
                    self.pos[i] = (float(c["latitude"]), float(c["longitude"]))

    async def tick(self, f: Fetcher):
        now = time.time()
        if now - self.wx_try < (1800 if self.wx_at else 300):
            return
        self.wx_try = now
        await self._positions(f)
        idx = [i for i, p in enumerate(self.pos) if p]
        body, meta = await f.get(METEO, 1800, latitude=",".join(f"{self.pos[i][0]:.2f}" for i in idx),
                                 longitude=",".join(f"{self.pos[i][1]:.2f}" for i in idx),
                                 current="temperature_2m,weather_code,wind_speed_10m,wind_direction_10m",
                                 temperature_unit="fahrenheit", wind_speed_unit="mph", timezone="GMT")
        rows = json.loads(body)
        rows = rows if isinstance(rows, list) else [rows]
        for i, r in zip(idx, rows):
            try:
                self.wx[i] = weather_line(r["current"])
            except (KeyError, TypeError, ValueError):
                self.wx[i] = ""
        self.wx_at = meta["fetched"]
        picrelay.log.info("weather for %d cameras", len(idx))

    def card_subs(self, i):
        if not self.wx[i] or time.time() - self.wx_at > 2 * 3600:
            return []
        return [self.wx[i]]

    # ---- the relay's hooks: what matters is the camera on screen and the rest of its group -------------
    def _ring(self, cur):
        g = GROUP_OF[cur]
        first, n = FIRST[g], len(GROUPS[g][2])
        out = [cur]
        for d in range(1, n):
            for j in (first + (cur - first + d) % n, first + (cur - first - d) % n):
                if j not in out:
                    out.append(j)
        return out

    def order(self, cur):
        return self._ring(cur)

    def on_view(self, cur):
        self.cur = cur
        return self._ring(cur)[1:3]

    def interval(self, i, on_screen):
        if on_screen:
            return 60
        return 900 if GROUP_OF[i] == GROUP_OF[self.cur] else 3600

    # ---- fetching ---------------------------------------------------------------------------------------
    async def fetch(self, f: Fetcher, i: int):
        name, place, kind, ref = CAMS[i]
        return await getattr(self, "_ne511" if kind == "511" else "_" + kind)(f, name, place, ref)

    @staticmethod
    def _shot(im, body, name, place, kind, taken, text, credit, subs=None, **kw):
        kw.setdefault("max_crop", 0.25)
        kw.setdefault("trim_bands", True)
        return Shot(im, _key(body), name, place, taken=taken, style="A", stale_after=STALE[kind], title=name,
                    subs=subs or [place], body=text, credit=credit, **kw)

    async def _ne511(self, f, name, place, ref):
        state, loc = ref.split("|", 1)
        cams = await _ne_list(f, state)
        cam = next((c for c in cams if c.get("location", "").strip() == loc), None)
        if not cam or not cam.get("images"):
            picrelay.log.info("511 camera not listed any more: %s", loc)
            return None
        img = cam["images"][0]
        if img.get("disabled") or img.get("blocked"):
            return None
        im, body, _ = await f.image(NE511 + img["imageUrl"], 50)
        if _key(body) == NE511_OFFLINE:   # 511's "No live camera feed" card: keep the last real picture
            return None
        road = cam.get("roadway") or ""
        m = re.search(r"\b(NB|SB|EB|WB)\b", loc)
        dot = {"Maine": "MAINE DOT", "New Hampshire": "NHDOT", "Vermont": "VTRANS"}[state]
        return self._shot(im, body, name, place, "511", None,
                          f"{state} traffic camera. 511 gives no capture time, so the age counts from when this "
                          "PC last saw the picture change.",
                          f"{dot} VIA NEW ENGLAND 511", subs=[place, f"{road} {DIRS[m.group(1)]}" if m else road])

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
        return self._shot(im, body, name, place, "aq", taken,
                          "National Park Service air quality camera. The time is the park's own capture time.",
                          "NATIONAL PARK SERVICE")

    async def _nps(self, f, name, place, cam_id):
        page, _ = await f.get(f"{NPS}/media/webcam/view.htm", 86400, id=cam_id)
        m = re.search(r'id="webcamRefreshImage"\s*src="([^"]+)"', page.decode("utf-8", "replace"))
        if not m:
            return None
        url = html.unescape(m.group(1))
        url = url if url.startswith("http") else NPS + url
        if not url.startswith(NPS + "/"):
            picrelay.log.info("NPS webcam %s is hosted elsewhere now: skipped", cam_id)
            return None
        im, body, meta = await f.image(url, 50)
        return self._shot(im, body, name, place, "nps", meta.get("last_modified") or None,
                          "National Park Service webcam. The age comes from the image file's own time.",
                          "NATIONAL PARK SERVICE")

    async def _hvo(self, f, name, place, path):
        im, body, meta = await f.image(HVO + path, 50)
        return self._shot(im, body, name, place, "hvo", meta.get("last_modified") or None,
                          "USGS Hawaiian Volcano Observatory webcam. The age comes from the image file's own time.",
                          "USGS HAWAIIAN VOLCANO OBSERVATORY")

    async def _avo(self, f, name, place, code):
        cams = (await f.json(AVO, 600))["webcams"]
        cam = next((c for c in cams if c.get("webcamCode") == code), None)
        if not cam or not cam.get("currentImageUrl"):
            picrelay.log.info("AVO webcam not listed: %s", code)
            return None
        im, body, _ = await f.image(cam["currentImageUrl"], 50)
        faa = cam.get("faaInd") == "Y"
        text = ("FAA weather camera, shared through the Alaska Volcano Observatory." if faa else
                "Alaska Volcano Observatory webcam.") + " The time is the camera's own capture time."
        return self._shot(im, body, name, place, "avo", cam.get("lastImageTimestamp") or None, text,
                          "FAA VIA USGS ALASKA VOLCANO OBSERVATORY" if faa else "USGS ALASKA VOLCANO OBSERVATORY")

    async def _bc(self, f, name, place, cid):
        info = await f.json(f"{DRIVEBC}/api/webcams/{cid}/", 120)
        if not info.get("is_on", True):
            return None
        taken = None
        try:
            taken = int(dt.datetime.fromisoformat(info["last_update_modified"]).timestamp())
        except (KeyError, TypeError, ValueError):
            pass
        im, body, _ = await f.image(f"{DRIVEBC}/images/{cid}.jpg", 50)
        caption = re.sub(r"\s+", " ", info.get("caption") or "").strip()
        return self._shot(im, body, name, place, "bc", taken,
                          (caption + " " if caption else "") + "The time is DriveBC's own.",
                          "DRIVEBC, OPEN GOVERNMENT LICENCE - BC")

    async def _fi(self, f, name, place, preset):
        im, body, meta = await f.image(f"https://weathercam.digitraffic.fi/{preset}.jpg", 50)
        return self._shot(im, body, name, place, "fi", meta.get("last_modified") or None,
                          "Finnish road weather camera. The age comes from the image file's own time.",
                          "FINTRAFFIC DIGITRAFFIC, CC BY 4.0")

    async def _nz(self, f, name, place, cid):
        im, body, meta = await f.image(f"https://trafficnz.info/camera/{cid}.jpg", 50)
        return self._shot(im, body, name, place, "nz", meta.get("last_modified") or None,
                          "New Zealand state highway camera. The age comes from the image file's own time.",
                          "NZ TRANSPORT AGENCY WAKA KOTAHI, CC BY 4.0")

    async def _aad(self, f, name, place, station):
        page, _ = await f.get(f"{AAD}/{station}/", 170)
        m = re.search(r"https://images\.antarctica\.gov\.au/webcams/%s/[0-9/]+/[A-Z](\d{10})s\.jpg" % station,
                      page.decode("utf-8", "replace"))
        if not m:
            return None
        taken = int(dt.datetime.strptime(m.group(1), "%y%m%d%H%M").replace(tzinfo=dt.timezone.utc).timestamp())
        im, body, _ = await f.image(m.group(0), 3600)   # one file name per picture
        return self._shot(im, body, name, place, "aad", taken,
                          "Australian Antarctic Division station webcam, sent home every few minutes; dark frames "
                          "are skipped. Shown uncropped.",
                          "COPYRIGHT COMMONWEALTH OF AUSTRALIA, AAD", max_crop=0.0, trim_bands=False)

    async def _usap(self, f, name, place, ref):
        station, cam = ref.split("|", 1)
        reply, _ = await f.get(f"{USAP}/components/webcams.cfc", 50, method="outputCurrentCamImage",
                               cameraLocation=station, camera=cam)
        parts = [p.strip() for p in reply.decode("utf-8", "replace").strip().split(",")]
        if len(parts) < 3 or parts[2] != "Live" or not re.fullmatch(r"[\w.-]+\.jpg", parts[0].split("?")[0]):
            return None
        im, body, meta = await f.image(f"{USAP}/videoclipsandmaps/SouthPoleWebcam/{parts[0].split('?')[0]}", 50)
        return self._shot(im, body, name, place, "usap", meta.get("last_modified") or None,
                          "U.S. Antarctic Program station webcam. The age comes from the image file's own time.",
                          "U.S. NSF, U.S. ANTARCTIC PROGRAM")

    async def _vv(self, f, name, place, cid):
        im, body, _ = await f.image(f"{VV}/{cid}", 50)
        if _key(body) == VV_OFFLINE:   # "camera temporarily out of service": keep the last real picture
            return None
        return self._shot(im, body, name, place, "vv", None,
                          "Norwegian road camera. The feed gives no capture time, so the age counts from when this "
                          "PC last saw the picture change.",
                          "STATENS VEGVESEN, NLOD")

    async def _buoy(self, f, name, place, station):
        cams = await f.json(f"{NDBC}/buoycams.php", 600)
        cam = next((c for c in cams if c.get("id") == station), None)
        img = (cam or {}).get("img") or ""
        m = re.fullmatch(r"\w+_(\d{4})_(\d\d)_(\d\d)_(\d\d)(\d\d)\.jpg", img)
        if not m:
            return None   # no picture since dark: keep the last one
        taken = int(dt.datetime(*map(int, m.groups()), tzinfo=dt.timezone.utc).timestamp())
        im, body, _ = await f.image(f"{NDBC}/images/buoycam/{img}", 3600)   # one file name per picture
        return self._shot(_buoy_views(im), body, name, place, "buoy", taken,
                          "NOAA buoy camera: six views about once an hour in daylight; the two clearest are shown. "
                          "The time is in the file name.",
                          "NOAA NATIONAL DATA BUOY CENTER", trim_bands=False)

    async def _ct(self, f, name, place, ref):
        district, cam = ref.split("/")
        im, body, meta = await f.image(f"{CALTRANS}/{district}/cctv/image/{cam}/{cam}.jpg", 50)
        if _blank(im):
            return None
        return self._shot(im, body, name, place, "ct", meta.get("last_modified") or None,
                          "Caltrans highway camera. The age comes from the image file's own time.", "CALTRANS")

    async def _wa(self, f, name, place, path):
        im, body, meta = await f.image(f"{WSDOT}/{path}.jpg", 50)
        crop = (0, 0, 1, 0.91) if im.width < 500 else None   # the small ones carry a white caption strip below
        return self._shot(im, body, name, place, "wa", meta.get("last_modified") or None,
                          "Washington State DOT camera. The age comes from the image file's own time.", "WSDOT",
                          crop=crop)

    async def _or(self, f, name, place, fname):
        im, body, meta = await f.image(f"{TRIPCHECK}/{quote(fname)}", 50)
        if _blank(im):
            return None
        return self._shot(im, body, name, place, "or", meta.get("last_modified") or None,
                          "Oregon DOT TripCheck camera. The age comes from the image file's own time.",
                          "OREGON DOT, TRIPCHECK", crop=(0.015, 58 / im.height, 0.985, _tripcheck_bottom(im)))

    async def _co(self, f, name, place, ref):
        if ref.startswith("snap-"):   # a streaming camera's still snapshot
            im, body, meta = await f.image(f"https://cocam.carsprogram.org/Snapshots/{ref[5:]}.flv.png", 50)
            taken = meta.get("last_modified") or None
        else:
            _, cid, view = ref.split("-")
            cams = await f.json(COTRIP, 600)
            cam = next((c for c in cams if str(c.get("id")) == cid), None)
            views = (cam or {}).get("views") or []
            if not cam or not cam.get("active", True) or len(views) <= int(view):
                picrelay.log.info("COtrip camera not listed: %s", ref)
                return None
            v = views[int(view)]
            im, body, _ = await f.image(v["url"], 50)
            taken = int(v["imageTimestamp"] / 1000) if v.get("imageTimestamp") else None
        return self._shot(im, body, name, place, "co", taken,
                          "Colorado DOT highway camera. The time is COtrip's own.", "CDOT VIA COTRIP")

    async def _ut(self, f, name, place, ref):
        im, body, _ = await f.image(f"{UDOT}/map/Cctv/{ref.split('-')[1]}", 50)
        if _key(body) == NE511_OFFLINE:   # the same "No live camera feed" card as New England 511
            return None
        return self._shot(im, body, name, place, "ut", None,
                          "Utah DOT traffic camera. UDOT gives no capture time, so the age counts from when this PC "
                          "last saw the picture change.",
                          "UTAH DOT, UDOT TRAFFIC")


def main():
    picrelay.run_main(OpenCams())


if __name__ == "__main__":
    main()
