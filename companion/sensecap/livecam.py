"""Feeds the Live Cams firmware (livecam.yaml): live video from public cameras at 15 frames a second.

Cameras are public YouTube live streams in groups (aquariums, birds, Africa, polar bears, zoos, volcanoes, space,
Maine, New Hampshire, Boston, New York, DC and LA, airports, trains, places), all checked to be moving video rather
than a photo refreshed every few minutes. The screen picks the camera (tap, swipe, the picker or shuffle) and
reports it on its View text sensor ("v<index>", and "x<index>" for its next shuffle pick); this follows it, and looks
up the stream addresses of the next camera in the group and the next shuffle pick ahead of time. yt-dlp finds the stream's HLS address (video only, at most 720p) and PyAV decodes it in a thread,
keeping FPS frames a second cropped square. They play out in order on a steady clock a few seconds behind the
stream, so the motion stays even. Each is scaled to SIZE (480 by default; 240 is doubled on the screen), encoded as
a baseline JPEG and sent in pieces through the set_livecam action, tagged with the camera's number so the screen can
drop pictures still in flight from the camera before. At most AHEAD frames are in flight past the one on screen.

Run: uv run python -m sensecap.livecam [--host sensecap-livecam.local] [--size 480|240] [--fps F] [--quality Q]
     [--dither] [--seconds S]   (S > 0: stop after S seconds and print the measured frame rate)
"""
from __future__ import annotations

import argparse
import asyncio
import collections
import io
import logging
import re
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from typing import NamedTuple

from PIL import Image

from .common import setup_logging
from .picrelay import PicScreen, pack6, screen_text

log = logging.getLogger("sensecap.livecam")


class Cam(NamedTuple):
    group: str
    name: str
    video: str     # YouTube video id of the live stream
    credit: str


CAMS = [
    Cam("MONTEREY BAY", "JELLIES", "eQ_foBERmzA", "MONTEREY BAY AQUARIUM"),
    Cam("MONTEREY BAY", "MOON JELLIES", "zL68biE6wAs", "MONTEREY BAY AQUARIUM"),
    Cam("MONTEREY BAY", "KELP FOREST", "w3LjpFhySTg", "MONTEREY BAY AQUARIUM"),
    Cam("MONTEREY BAY", "OPEN SEA", "n_GpVsz4nHU", "MONTEREY BAY AQUARIUM"),
    Cam("MONTEREY BAY", "SHARKS", "tEtg5Kg3voQ", "MONTEREY BAY AQUARIUM"),
    Cam("MONTEREY BAY", "SEA OTTERS", "abbR-Ttd-cA", "MONTEREY BAY AQUARIUM"),
    Cam("MONTEREY BAY", "CORAL REEF", "1VBPxAkaNDU", "MONTEREY BAY AQUARIUM"),
    Cam("MONTEREY BAY", "SPIDER CRABS", "dzmJXWmA2EM", "MONTEREY BAY AQUARIUM"),
    Cam("MONTEREY BAY", "PENGUINS", "QWGYS9IOqYc", "MONTEREY BAY AQUARIUM"),
    Cam("MONTEREY BAY", "AVIARY", "AWJi0LgyA28", "MONTEREY BAY AQUARIUM"),
    Cam("MONTEREY BAY", "THE BAY", "fVa6-zCBR7A", "MONTEREY BAY AQUARIUM"),
    Cam("AQUARIUMS", "PACIFIC CORAL", "h0F818upkgI", "EXPLORE.ORG"),
    Cam("AQUARIUMS", "PACIFIC SHARKS", "YT7lH6U68S4", "EXPLORE.ORG"),
    Cam("AQUARIUMS", "BLUE CAVERN", "H59B9Uoewwg", "EXPLORE.ORG"),
    Cam("AQUARIUMS", "PACIFIC JELLIES", "IYG9fnz40-E", "EXPLORE.ORG"),
    Cam("AQUARIUMS", "PENGUIN BEACH", "GSxpCbXsvtI", "EXPLORE.ORG"),
    Cam("AQUARIUMS", "UNDERWATER PENGUINS", "KlVMg-8SIlw", "EXPLORE.ORG"),
    Cam("AQUARIUMS", "TROPICAL REEF", "DHUnz4dyb54", "EXPLORE.ORG"),
    Cam("AQUARIUMS", "SAND TIGER SHARKS", "E1zLXKr44Ec", "ANNNEWSCH"),
    Cam("AQUARIUMS", "SEATTLE OTTERS", "NqOmHpwMUxs", "SEATTLE AQUARIUM"),
    Cam("AQUARIUMS", "VANCOUVER OTTERS", "9mg9PoFEX2U", "VANCOUVER AQUARIUM"),
    Cam("AQUARIUMS", "TOBA SEA OTTERS", "YonXVFE9C3g", "TOBA AQUARIUM"),
    Cam("AQUARIUMS", "BOSTON PENGUINS", "2IYnyd_BNX4", "OZOLIO"),
    Cam("AQUARIUMS", "CAL ACADEMY PENGUINS", "tkh8PmqHEdA", "CAL ACADEMY"),
    Cam("AQUARIUMS", "GALVESTON PENGUINS", "HHp4rjhJsWI", "MOODY GARDENS"),
    Cam("AQUARIUMS", "MELBOURNE PENGUINS", "3CAU9Ex_GKk", "ZOOS VICTORIA"),
    Cam("REEFS", "MIAMI CORAL CITY", "7i8ARjIeM2k", "CORAL CITY CAMERA"),
    Cam("REEFS", "UTOPIA REEF WALL", "1zcIUk66HX4", "EXPLORE.ORG"),
    Cam("REEFS", "UTOPIA SANDY CHANNEL", "jzx_n25g3kA", "EXPLORE.ORG"),
    Cam("REEFS", "MEGA CAM", "jOp_aAXsYmE", "MEGA LAB"),
    Cam("BIRDS", "SAPSUCKER WOODS", "x10vL6_47Dw", "CORNELL LAB BIRD CAMS"),
    Cam("BIRDS", "ONTARIO FEEDER", "wTVDrtShk7Y", "CORNELL LAB BIRD CAMS"),
    Cam("BIRDS", "HUMMINGBIRDS", "0xFARCdZ3vA", "CORNELL LAB BIRD CAMS"),
    Cam("BIRDS", "PANAMA FRUIT FEEDER", "WtoxxHADnGk", "CORNELL LAB BIRD CAMS"),
    Cam("BIRDS", "ROYAL ALBATROSS", "Mm_zVDDUeNA", "CORNELL LAB BIRD CAMS"),
    Cam("BIRDS", "RED-TAILED HAWKS", "afsaYKQ3vac", "CORNELL LAB BIRD CAMS"),
    Cam("BIRDS", "MONTANA OSPREYS", "J7HO0dkkomE", "CORNELL LAB BIRD CAMS"),
    Cam("BIRDS", "BIG BEAR EAGLES", "B4-L2nfGcuE", "FOBBV CAM"),
    Cam("BIRDS", "DECORAH EAGLES", "GGIE1E-kaMQ", "EXPLORE.ORG"),
    Cam("BIRDS", "PHILIPPINE EAGLE", "m20bKZNdi98", "EXPLORE.ORG"),
    Cam("AFRICA", "ETOSHA WATERHOLE", "AeMUdOPFcXI", "NAMIBIACAM"),
    Cam("AFRICA", "OKAUKUEJO", "JMMoRwYo5kE", "NAMIBIA WILDLIFE RESORTS"),
    Cam("AFRICA", "NAMIB DESERT", "ydYDqZQpim8", "NAMIBIACAM"),
    Cam("AFRICA", "KALAHARI", "ME0dPuBtzug", "NAMIBIACAM"),
    Cam("AFRICA", "KWANDO RIVER", "QL0FuXqD1Fk", "NAMIBIACAM"),
    Cam("AFRICA", "TEMBE ELEPHANTS", "0P_LBKqVbfs", "EXPLORE.ORG"),
    Cam("AFRICA", "WILD AFRICA", "qpukdDslCjk", "AFRICAM"),
    Cam("AFRICA", "MARA RIVER", "BaEFc79IMCA", "AFRICAM"),
    Cam("AFRICA", "FIG TREE CROSSING", "ACc7IkdOF-Y", "AFRICAM"),
    Cam("AFRICA", "ONGUMA WATERHOLE", "yuIm1V7Ne7I", "AFRICAM"),
    Cam("AFRICA", "LENTORRE KENYA", "bEmFpjwMOvs", "AFRICAM"),
    Cam("AFRICA", "MPALA WATERHOLE", "oORXfTviuCs", "EXPLORE.ORG"),
    Cam("AFRICA", "MENO A KWENA", "RZFMYVNhd4k", "AFRICAM"),
    Cam("AFRICA", "VICTORIA FALLS", "f9uqHbXChno", "AFRICAM"),
    Cam("AFRICA", "OL DONYO KENYA", "XsOU8JnEpNM", "AFRICAM"),
    Cam("AFRICA", "SAFARIHOEK", "qwvk5hbEJnY", "AFRICAM"),
    Cam("AFRICA", "MARA BUSHTOPS", "xXZqU5vnEug", "BUSHTOPS SAFARIS"),
    Cam("POLAR BEARS", "BUGGY ONE", "8MoaBHl8U3A", "EXPLORE.ORG"),
    Cam("POLAR BEARS", "LODGE SOUTH", "3aA44Sy_l2o", "EXPLORE.ORG"),
    Cam("POLAR BEARS", "LODGE NORTH", "muO2i8ShZrY", "EXPLORE.ORG"),
    Cam("POLAR BEARS", "CAPE EAST", "Bq0jBJ4GPQQ", "EXPLORE.ORG"),
    Cam("POLAR BEARS", "CAPE SOUTH", "dF6frKSZZU8", "EXPLORE.ORG"),
    Cam("POLAR BEARS", "ALASKA ZOO", "hWbt2eVCEe8", "THE ALASKA ZOO"),
    Cam("POLAR BEARS", "KANSAS CITY ZOO", "BSUnBPvX9K4", "KANSAS CITY ZOO"),
    Cam("ZOOS", "PANDAS CHENGDU", "SUXPnIEpbn4", "IPANDA"),
    Cam("ZOOS", "PANDAS GENGDA", "BsZEOvS3qTM", "EXPLORE.ORG"),
    Cam("ZOOS", "GORILLAS", "672cUSe69J0", "GRACEGORILLAS"),
    Cam("ZOOS", "GRAUERS GORILLAS", "YaDkA5CkFXk", "EXPLORE.ORG"),
    Cam("ZOOS", "BONOBOS", "gqP5nBCRbHA", "EXPLORE.ORG"),
    Cam("ZOOS", "BABY BONOBOS", "mquay4ouPHU", "EXPLORE.ORG"),
    Cam("ZOOS", "ORANGUTANS", "QhahoVG0BfI", "LOVE NATURE"),
    Cam("ZOOS", "RED PANDAS", "dkFYrv1NFPg", "TREVOR-LOVEJOY ZOO AT MILLBROOK SCHOOL"),
    Cam("ZOOS", "GIRAFFES", "2PYRm4vIwN0", "CINCINNATI ZOO"),
    Cam("ZOOS", "HIPPOS", "Sr_quFooKEs", "CINCINNATI ZOO"),
    Cam("ZOOS", "CINCINNATI OTTERS", "-VfIE3__PR0", "CINCINNATI ZOO"),
    Cam("ZOOS", "GAIAZOO GORILLAS", "jRyAwGkvQec", "GAIAZOO"),
    Cam("WILDLIFE", "WOLVES", "5e4lsEe4Vew", "EXPLORE.ORG"),
    Cam("WILDLIFE", "ELK REFUGE", "_2rvoH5oDcg", "SEE JACKSON HOLE"),
    Cam("WILDLIFE", "MANATEES", "Fz6sl9YJZE0", "EXPLORE.ORG"),
    Cam("WILDLIFE", "KATMAI RIVER", "cTsjMtjRLCo", "EXPLORE.ORG"),
    Cam("WILDLIFE", "DANISH FOREST", "F0GOOP82094", "NATURE LIVE CAMERA"),
    Cam("PUPPIES", "PUPPY PLAYROOM", "h-Z0wCdD3dI", "EXPLORE.ORG"),
    Cam("PUPPIES", "FULL HOUSE PUPPIES", "Qeq2Kax0v64", "EXPLORE.ORG"),
    Cam("PUPPIES", "GUIDE DOG NURSERY", "QdEVb1rheRE", "EXPLORE.ORG"),
    Cam("PUPPIES", "KITTEN RESCUE", "OOT6YlOYgaU", "EXPLORE.ORG"),
    Cam("VOLCANOES", "KILAUEA WEST", "HggWKlZv9yk", "USGS"),
    Cam("VOLCANOES", "KILAUEA SOUTH", "gXKuUyKt8mc", "USGS"),
    Cam("VOLCANOES", "ICELAND", "NHWYF3BfBkA", "AFARTV"),
    Cam("VOLCANOES", "ETNA", "l7dshNvAvpw", "AFARTV"),
    Cam("VOLCANOES", "FUEGO", "cNW2nytVkfs", "AFARTV"),
    Cam("SPACE", "ISS", "ROboUHfPUrU", "NASA"),
    Cam("SPACE", "EARTH IN 4K", "fO9e9jnhYK8", "SEN"),
    Cam("SPACE", "STARBASE", "WLyUCY2lh0M", "AVID SPACE"),
    Cam("SPACE", "CAPE CANAVERAL", "XTNRGKHiZNg", "AVID SPACE"),
    Cam("SPACE", "AURORA LEVI", "rKfecmmzzw0", "STARLAPLAND"),
    Cam("SPACE", "AURORA KILPISJARVI", "ccTVAhJU5lg", "STARLAPLAND"),
    Cam("SPACE", "AURORA SODANKYLA", "dnlQtDad6Dk", "STARLAPLAND"),
    Cam("PORTLAND", "PORTLAND HEAD LIGHT", "rArvNLNmhOo", "PORTLAND HEAD LIGHT AND FORT WILLIAMS PARK"),
    Cam("PORTLAND", "MONUMENT SQUARE", "NxuzhLeRuyQ", "PORTLAND DOWNTOWN"),
    Cam("PORTLAND", "WHARF STREET", "uwbQFaQo4A8", "WHARFSTCAM"),
    Cam("PORTLAND", "THOMPSONS POINT RINK", "L5PXjssNFqc", "BOSTON AND MAINE LIVE"),
    Cam("PORTLAND", "FALMOUTH LANDING", "3NjeXF2dvBM", "FALMOUTH MAINE"),
    Cam("PORTLAND", "HIGGINS BEACH", "CNjJze-S_R4", "HIGGINS BEACH"),
    Cam("PORTLAND", "SCARBOROUGH BEACH", "-JZf3deL-Rs", "SCARBOROUGH BEACH"),
    Cam("PORTLAND", "OLD ORCHARD BEACH", "HSQpqIWLViI", "ABELLONA INN MAINE"),
    Cam("PORTLAND", "HARPSWELL NORTH", "GbpxtPr-aI0", "BOSTON AND MAINE LIVE"),
    Cam("PORTLAND", "HARPSWELL SOUTH", "NMsh1qyZPXQ", "BOSTON AND MAINE LIVE"),
    Cam("PORTLAND", "SEBASCO HARBOR", "4G2_gC7P32E", "SEBASCO RESORT"),
    Cam("MAINE COAST", "NUBBLE LIGHTHOUSE", "M6LiCaJKfMA", "BOSTON AND MAINE LIVE"),
    Cam("MAINE COAST", "PEMAQUID POINT", "N9KjGbzIcjI", "BRISTOL PARKS"),
    Cam("MAINE COAST", "PEMAQUID SURF", "88vORiNeX2I", "BRISTOL PARKS"),
    Cam("MAINE COAST", "JORDAN POND", "AylWnPkXd-U", "BOSTON AND MAINE LIVE"),
    Cam("MAINE COAST", "JORDAN POND STARS", "7wbnENtzZ64", "BOSTON AND MAINE LIVE"),
    Cam("MAINE COAST", "BAR HARBOR", "qgQZF8leh0U", "BOSTON AND MAINE LIVE"),
    Cam("MAINE COAST", "BAR HARBOR NORTH", "AzTvfbTTHIk", "BOSTON AND MAINE LIVE"),
    Cam("MAINE COAST", "SOUTHWEST HARBOR", "LwzKzhHb0XM", "BOSTON AND MAINE LIVE"),
    Cam("MAINE COAST", "TRENTON BRIDGE", "rYOLAEd-uYw", "BOSTON AND MAINE LIVE"),
    Cam("MAINE COAST", "BOOTHBAY HARBOR", "WvkZkf8-i_g", "ONECONNECT"),
    Cam("MAINE COAST", "YORK BEACH", "JhzmoVE_Xag", "BOSTON AND MAINE LIVE"),
    Cam("MAINE COAST", "YORK HARBOR", "catvjIWNrZg", "BOSTON AND MAINE LIVE"),
    Cam("MAINE COAST", "OGUNQUIT", "RLIRtD89O7g", "MARGINAL WAY PRESERVATION FUND"),
    Cam("MAINE COAST", "SEA CHAMBERS OGUNQUIT", "xLiVcouRwMY", "SEA CHAMBERS"),
    Cam("MAINE COAST", "CAPE PORPOISE", "xROnFN6dIZQ", "BOSTON AND MAINE LIVE"),
    Cam("MAINE COAST", "CAPE PORPOISE INNER", "OjVFvL3uH9A", "BOSTON AND MAINE LIVE"),
    Cam("MAINE COAST", "KENNEBUNK BEACH", "MnBqd6bB4Jw", "BOSTON AND MAINE LIVE"),
    Cam("MAINE COAST", "ELLSWORTH", "sNXf9fjU0EY", "CITY OF ELLSWORTH MAINE"),
    Cam("MAINE COAST", "BRANCH LAKE", "fUr1JX4fUV4", "CITY OF ELLSWORTH MAINE"),
    Cam("MOOSEHEAD", "MOOSE RIVER ROCKWOOD", "g1cF-XDb6Zg", "BOSTON AND MAINE LIVE"),
    Cam("MOOSEHEAD", "INDIAN HILL", "2Ack58jjvlE", "BOSTON AND MAINE LIVE"),
    Cam("MOOSEHEAD", "BLAIR HILL", "MyOJPk-HSeI", "BOSTON AND MAINE LIVE"),
    Cam("MOOSEHEAD", "GREENVILLE JCT DEPOT", "1M-B5mPAIy4", "BOSTON AND MAINE LIVE"),
    Cam("MOOSEHEAD", "GREENVILLE AIRPORT", "1o39CobYA7Y", "BOSTON AND MAINE LIVE"),
    Cam("MOOSEHEAD", "BIG MOOSE MOUNTAIN", "8cGtyN9MiwA", "BOSTON AND MAINE LIVE"),
    Cam("MOOSEHEAD", "WILDLANDS BARN", "InYOVxGg_uI", "BOSTON AND MAINE LIVE"),
    Cam("MOOSEHEAD", "MONSON", "Vz3pCfSinek", "BOSTON AND MAINE LIVE"),
    Cam("MOOSEHEAD", "MONSON ICE", "W6RWPWmGOvE", "BOSTON AND MAINE LIVE"),
    Cam("MOOSEHEAD", "JACKMAN AIRPORT", "BkAFEnQBnfg", "BOSTON AND MAINE LIVE"),
    Cam("NORTH WOODS", "MT KATAHDIN", "HbM0rE2KGJs", "BOSTON AND MAINE LIVE"),
    Cam("NORTH WOODS", "5 LAKES LODGE", "QOzzOXbGcMU", "BOSTON AND MAINE LIVE"),
    Cam("NORTH WOODS", "KATAHDIN STARS", "lzHbycN2CmY", "BOSTON AND MAINE LIVE"),
    Cam("NORTH WOODS", "SCENIC KATAHDIN", "jSq4IZT3o1M", "WILDLIFE OF MAINE"),
    Cam("NORTH WOODS", "MOOSE AND LOONS", "ub4q2kQ-lAc", "WILDLIFE OF MAINE"),
    Cam("NORTH WOODS", "MAINE POND", "vtSQZSJ6CQU", "WILDLIFE OF MAINE"),
    Cam("NORTH WOODS", "MAINE WILDLIFE", "-_u15pRKsQM", "WILDLIFE OF MAINE"),
    Cam("NORTH WOODS", "MAINE EAGLES", "8HAPzIPlgrY", "WILDLIFE OF MAINE"),
    Cam("NORTH WOODS", "DARK SKY STARS", "11peQay2K8Q", "BOSTON AND MAINE LIVE"),
    Cam("NORTH WOODS", "SEBEC LAKE", "9a9x_6mqa1M", "BOSTON AND MAINE LIVE"),
    Cam("NORTH WOODS", "SEBEC SUNRISE", "s_NrnW4FwsU", "BOSTON AND MAINE LIVE"),
    Cam("NORTH WOODS", "DOVER-FOXCROFT", "KpabZIjvpyY", "BOSTON AND MAINE LIVE"),
    Cam("NORTH WOODS", "MADAWASKA", "380HxwgIq0E", "BOSTON AND MAINE LIVE"),
    Cam("NORTH WOODS", "BROWNVILLE DEER", "DZATg9PUOHk", "DEER PANTRY CAM"),
    Cam("MAINE MTNS", "SUGARLOAF BEACH", "j8VVBhJdyqY", "SUGARLOAF"),
    Cam("MAINE MTNS", "SUGARLOAF BULLWINKLES", "be_gqTEj7CU", "SUGARLOAF"),
    Cam("MAINE MTNS", "SUGARLOAF SKYLINE", "4yNO6-W-n2A", "SUGARLOAF"),
    Cam("MAINE MTNS", "SUNDAY RIVER PEAK", "J98tW5YX4Z8", "SUNDAY RIVER"),
    Cam("MAINE MTNS", "SUNDAY RIVER GOLF", "Hstis9bupws", "SUNDAY RIVER"),
    Cam("MAINE MTNS", "RANGELEY LAKE", "4IM7GIZ3fHw", "LIVE STREAM MAINE"),
    Cam("MAINE MTNS", "MOOSELOOKMEGUNTIC", "MOBWD8WBiD4", "BOSTON AND MAINE LIVE"),
    Cam("MAINE MTNS", "FLAGSTAFF LAKE", "YlAtgGTbm4M", "EUSTISME"),
    Cam("MAINE MTNS", "EUSTIS WILDLIFE", "-n3HQQB3ykM", "EUSTISME"),
    Cam("MAINE MTNS", "CARRABASSETT AIRPORT", "FGiuprRXSRs", "BOSTON AND MAINE LIVE"),
    Cam("MAINE MTNS", "MAINE CANOE SHOP", "gzUonydhf7E", "BOSTON AND MAINE LIVE"),
    Cam("NH", "MT WASHINGTON DECK", "XLP41GH-amE", "MWOBS"),
    Cam("NH", "MT WASHINGTON TOWER", "WBif_Ysrjw8", "MWOBS"),
    Cam("NH", "MT WASHINGTON NORTH", "r8MBx9PY2h4", "MWOBS"),
    Cam("NH", "COG RAILWAY", "bzq4bf0-em0", "COG RAILWAY"),
    Cam("NH", "BRETTON WOODS", "kI754xml6aM", "MWOBS"),
    Cam("NH", "CANNON MOUNTAIN", "Al8DjPO4gbU", "MWOBS"),
    Cam("NH", "PORTSMOUTH TUGBOATS", "BEG9zonwEQ4", "BOSTON AND MAINE LIVE"),
    Cam("NH", "STRAWBERY BANKE RINK", "nlz3pUoyHgQ", "BOSTON AND MAINE LIVE"),
    Cam("NH", "PORTSMOUTH SQUARE", "u_Rui4z-f2A", "BOSTON AND MAINE LIVE"),
    Cam("NH", "CONWAY SCENIC RR", "3w3tepBwtRI", "BOSTON AND MAINE LIVE"),
    Cam("NH", "NORTH CONWAY", "H8bFFw-0ZQE", "BOSTON AND MAINE LIVE"),
    Cam("NH", "CHOCORUA LAKE", "NQIT9OOHaQs", "BOSTON AND MAINE LIVE"),
    Cam("NH", "KANCAMAGUS", "RTobggJdBhQ", "BOSTON AND MAINE LIVE"),
    Cam("NH", "LOON MOUNTAIN", "bFd_YvT6Xrw", "BOSTON AND MAINE LIVE"),
    Cam("NH", "MT MONADNOCK", "yGLI83HgsMw", "BOSTON AND MAINE LIVE"),
    Cam("NH", "STAR ISLAND", "_-D6YQjAtAM", "STAR ISLAND CORPORATION"),
    Cam("BOSTON", "BOSTON COMMON", "wPCrbAjyl6U", "THIRD POLAR ARCH"),
    Cam("BOSTON", "BOSTON HARBOR", "3I_cIS24AfY", "BOSTON AND MAINE LIVE"),
    Cam("BOSTON", "CHARLES RIVER", "UZ20XjGsCCs", "BOSTON AND MAINE LIVE"),
    Cam("BOSTON", "CITY OF BOSTON", "BBlaNNmUJy8", "BOSTON AND MAINE LIVE"),
    Cam("BOSTON", "GREEN LINE", "exkU6Rjn0vM", "BOSTON AND MAINE LIVE"),
    Cam("BOSTON", "WEYMOUTH FORE RIVER", "dtIcEq1itmU", "BOSTON AND MAINE LIVE"),
    Cam("BOSTON", "GLOUCESTER", "_j1qgdMnifk", "BOSTON AND MAINE LIVE"),
    Cam("BOSTON", "NEWBURYPORT", "VsuSbXPN93o", "NEWBURYPORT.COM"),
    Cam("CAPE COD", "CAPE COD CANAL", "_OeFhA2XqqA", "MASS MARITIME"),
    Cam("CAPE COD", "BARNSTABLE", "cCg-J04fSuQ", "BOSTON AND MAINE LIVE"),
    Cam("CAPE COD", "WOODS HOLE DOCK", "TE6N2eDrsR0", "GO MARTHA'S VINEYARD"),
    Cam("CAPE COD", "PROVINCETOWN PIER", "Yy-Eo5NMkVE", "DOLPHIN FLEET WHALE WATCH"),
    Cam("CAPE COD", "NANTUCKET", "sp-FHZY95QM", "FISHERNANTUCKET COM"),
    Cam("CAPE COD", "WEST BARNSTABLE RR", "XP-tZ-yWGs8", "CAPE COD NRHS"),
    Cam("CAPE COD", "FALMOUTH HEIGHTS", "XTlwxO5bCUA", "SHIPWRECKED FALMOUTH"),
    Cam("NEW YORK", "TIMES SQUARE", "ZxCeWQ3Lcig", "EARTHCAM"),
    Cam("NEW YORK", "DUFFY SQUARE", "pv-2pVViNwc", "AE SIGNAGE"),
    Cam("NEW YORK", "BROOKLYN BRIDGE", "tErYxn2UM5Y", "EARTHCAM"),
    Cam("NEW YORK", "STATUE OF LIBERTY", "o5Ie_LpZ9uk", "EARTHCAM"),
    Cam("NEW YORK", "NY HARBOR SHIPS", "xIxvTSVeHGk", "ABOVE THE HOOK"),
    Cam("NEW YORK", "EAST RIVER SKYLINE", "obqnslJKrxc", "BROOKLYN WATERFRONT CAMS"),
    Cam("NEW YORK", "BRYANT PARK RINK", "huYIgYbYQgM", "BRYANT PARK NYC"),
    Cam("NEW YORK", "WORLD TRADE CENTER", "5C9oM7C2Q9k", "EARTHCAM"),
    Cam("NEW YORK", "SUMMIT VANDERBILT", "2_PDaUJbfuI", "EARTHCAM"),
    Cam("NEW YORK", "GEORGE WASHINGTON BR", "sY3H5aTsSiA", "GWB LIVE TRAFFIC CAM"),
    Cam("NEW YORK", "HUDSON AMTRAK", "zVpqX-Y-264", "EIGHTYSGUY"),
    Cam("NEW YORK", "HUDSON 17TH STREET", "kE_N1WY7UAY", "CRAIG NEVILL-MANNING"),
    Cam("NEW YORK", "CONEY ISLAND", "H67j7H-7QD0", "EARTHCAM"),
    Cam("NEW YORK", "MONTAUK", "syUwhlkKI5Y", "HAMPTONS BEACH CAMS"),
    Cam("DC AND LA", "WASHINGTON MONUMENT", "mG2gAWY_Guw", "EARTHCAM"),
    Cam("DC AND LA", "WHITE HOUSE", "5p_KGD4fJZs", "EARTHTV"),
    Cam("DC AND LA", "LIBERTY BELL", "F1EQEDL4ddU", "EARTHCAM"),
    Cam("DC AND LA", "HOLLYWOOD", "YHWJd_DNgKY", "LA TIMES STUDIOS"),
    Cam("DC AND LA", "DOWNTOWN LA", "5OQkDgsIhHk", "FAIREFILM"),
    Cam("DC AND LA", "SANTA MONICA PIER", "v97JpT3ZA0w", "EXPLORE.ORG"),
    Cam("DC AND LA", "VENICE BOARDWALK", "0IgjqQzibqE", "VENICE VIVE"),
    Cam("DC AND LA", "VENICE SURF", "GBcHDAT_8H4", "VENICE VIVE"),
    Cam("DC AND LA", "MALIBU", "E0TZTmTK-Ws", "LA TIMES STUDIOS"),
    Cam("AIRPORTS", "LAX 24L 24R", "n4I0d44oBEs", "AIRLINEVIDEOSLIVE"),
    Cam("AIRPORTS", "LAX 25L 25R", "KzsNnyN8D_Q", "AIRLINEVIDEOSLIVE"),
    Cam("AIRPORTS", "LAS VEGAS", "V7_orOtu-oo", "FLIGHTRADAR24"),
    Cam("AIRPORTS", "LAS VEGAS STRIP", "iIUCaiiMmNs", "LAS VEGAS AIRPORT LIVE"),
    Cam("AIRPORTS", "LAGUARDIA", "vZ8yBS6SgC0", "FLIGHTRADAR24"),
    Cam("AIRPORTS", "HEATHROW", "uDBYuEV4zjI", "BIG JET TV"),
    Cam("AIRPORTS", "MAHO BEACH", "2IQmpCXbOmM", "FLIGHTRADAR24"),
    Cam("AIRPORTS", "RENO", "fFl0qD108sk", "FLIGHTRADAR24"),
    Cam("AIRPORTS", "NEW ORLEANS", "iZRbml7fnXI", "FLIGHTRADAR24"),
    Cam("AIRPORTS", "MIAMI", "q2Dxx5704fQ", "OZOLIO"),
    Cam("AIRPORTS", "CHICAGO MIDWAY", "67BCsiW-1Io", "STREAMTIME LIVE"),
    Cam("AIRPORTS", "NARITA", "OuCbntsMsWY", "LIVE"),
    Cam("AIRPORTS", "HANEDA", "mL--pvhFbyU", "NTV"),
    Cam("AIRPORTS", "HANEDA TERMINAL 2", "Pmdk2kHf-l8", "ANNNEWSCH"),
    Cam("AIRPORTS", "LANZAROTE", "AAlo3eCPVbk", "LANZAROTEWEBCAM"),
    Cam("AIRPORTS", "LAKE HOOD SEAPLANES", "61pi8UjLOlo", "STREAMTIME LIVE"),
    Cam("AIRPORTS", "BOSTON LOGAN", "wHjaRuXqs6E", "BOSTON LOGAN VIEW EASTIEGUYS"),
    Cam("AIRPORTS", "TURNERS FALLS", "f5D4lPET76s", "BOSTON AND MAINE LIVE"),
    Cam("TRAINS", "CRESSON PA", "KHNgcx8AMQ0", "VIRTUAL RAILFAN"),
    Cam("TRAINS", "ASHLAND VA", "_Kk5anP-dQg", "VIRTUAL RAILFAN"),
    Cam("TRAINS", "LA GRANGE KY", "OtssjZ3hdX0", "VIRTUAL RAILFAN"),
    Cam("TRAINS", "ANCHORAGE", "WMSiw_Hyac8", "VIRTUAL RAILFAN"),
    Cam("TRAINS", "STRASBURG STEAM", "RZpIX6cq7Os", "VIRTUAL RAILFAN"),
    Cam("TRAINS", "CHESTER STATION", "fWCn2TOopUM", "BOSTON AND MAINE LIVE"),
    Cam("PLACES", "SHIBUYA CROSSING", "5B4LmH4JbnY", "ANNNEWSCH"),
    Cam("PLACES", "NIAGARA FALLS", "qx7gry390YA", "EARTHCAM"),
    Cam("PLACES", "ILULISSAT ICEBERGS", "VVa_nZtUofE", "AFARTV"),
    Cam("PLACES", "JACKSON TOWN SQUARE", "1EiC9bvVGnk", "SEE JACKSON HOLE"),
    Cam("PLACES", "ABBEY ROAD", "zMCea32gpmg", "EARTHCAM"),
    Cam("PLACES", "SYDNEY HARBOUR", "5uZa3-RMFos", "WEBCAMSYDNEY"),
    Cam("PLACES", "DUBLIN", "3nyPER2kzqk", "EARTHCAM"),
    Cam("PLACES", "EVEREST", "AndDG9BO6wo", "AFARTV"),
    Cam("PLACES", "OAHU NORTH SHORE", "j6okWYjU_40", "AFARTV"),
    Cam("PLACES", "PEGGYS COVE", "SFoS6nBL138", "NOVA SCOTIA WEBCAMS"),
    Cam("PLACES", "MAUI WHALES", "QzQ-7eiMw1w", "AFARTV"),
]
CHUNK = 24000            # payload characters per message (18,000 bytes), as picrelay
FPS = 15                # frames a second played out: a divisor of the stream's 30, so every second frame
DELAY = 6.0             # seconds behind the stream, to ride out its segments
AHEAD = 2               # frames in flight past the one on screen (they wait in the TCP buffer while one decodes)
ACK_WAIT = 1.0           # seconds to wait for the screen before sending the next frame anyway


_urls: dict[str, tuple[float, str]] = {}   # video id -> (time the address stops working, HLS address)
URL_KEEP = 4 * 3600                         # how long to keep an address that doesn't say when it expires
URL_MARGIN = 15 * 60                        # stop using an address this long before it expires


def expires(url: str) -> float:
    """When a YouTube stream address stops working: its expire field (a path part in HLS addresses, a query
    field in others), usually about six hours after the lookup."""
    m = re.search(r"[/?&]expire[/=](\d+)", url)
    return float(m.group(1)) if m else time.time() + URL_KEEP


def stream_url(video_id: str, fresh: bool = False) -> str:
    hit = _urls.get(video_id)
    if hit and not fresh and time.time() < hit[0] - URL_MARGIN:
        return hit[1]
    import yt_dlp
    opts = {"quiet": True, "no_warnings": True, "format": "bestvideo[height<=720]/best[height<=720]",
            "js_runtimes": {"node": {}}}
    try:
        with yt_dlp.YoutubeDL(opts) as y:
            info = y.extract_info(f"https://www.youtube.com/watch?v={video_id}", download=False)
    except Exception:
        if hit and time.time() < hit[0]:  # YouTube refused the lookup (it limits how many it answers)
            return hit[1]
        raise
    _urls[video_id] = (expires(info["url"]), info["url"])
    return info["url"]


_lookups = ThreadPoolExecutor(1, thread_name_prefix="lookup")
_pending: set[str] = set()


def prefetch(video_id: str):
    """Looks a stream's address up in the background, so switching to it skips that step."""
    hit = _urls.get(video_id)
    if video_id in _pending or (hit and time.time() < hit[0] - URL_MARGIN - 600):
        return
    _pending.add(video_id)

    def job():
        try:
            stream_url(video_id, fresh=True)
        except Exception as exc:
            log.info("lookup failed (%s): %s", video_id, str(exc)[:120])
        finally:
            _pending.discard(video_id)
    _lookups.submit(job)


YTDLP_AGE = 7 * 86400   # update yt-dlp when its release is older than this (YouTube changes often)


def update_ytdlp() -> None:
    """Upgrades yt-dlp in this environment when it is more than a week old; checked once a day. The new version
    is used from the companion's next start; uv.lock is updated with it (commit it now and then). A stale yt-dlp breaks or gets refused sooner."""
    import shutil
    import subprocess
    from pathlib import Path
    from datetime import datetime
    from importlib.metadata import version
    while True:
        try:
            v = version("yt-dlp")
            released = datetime.strptime(".".join(v.split(".")[:3]), "%Y.%m.%d").timestamp()
            uv = shutil.which("uv")
            if uv and time.time() - released > YTDLP_AGE:
                here = Path(__file__).resolve().parents[1]     # companion/: the lock moves too, so uv run keeps it
                for cmd in (["lock", "--upgrade-package", "yt-dlp"], ["sync", "--inexact"]):
                    r = subprocess.run([uv, *cmd], cwd=here, capture_output=True, text=True, timeout=300,
                                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
                    if r.returncode:
                        break
                log.info("yt-dlp %s: update %s", v, "ok" if r.returncode == 0 else "failed: " + r.stderr[-200:])
        except Exception as exc:
            log.info("yt-dlp update check failed: %s", exc)
        time.sleep(86400)


def next_in_group(cam: int) -> int:
    same = [i for i, c in enumerate(CAMS) if c.group == CAMS[cam].group]
    return same[(same.index(cam) + 1) % len(same)]


class Grabber(threading.Thread):
    """Decodes a live stream and plays it out on a steady clock.

    HLS delivers video in segments of a few seconds, decoded in bursts; played as they come, the screen would get
    a burst and then nothing. So decoded frames (FPS of them a second, already cropped square at 480) go into a
    buffer stamped with their stream time, and take() hands them out in order on a clock that runs about DELAY
    seconds behind the newest. The stream is reopened (with a fresh address) when it drops; `failed` counts tries
    in a row that gave no picture, so the screen can say the camera is offline."""

    def __init__(self, video_id: str, fps: float = FPS):
        super().__init__(daemon=True)
        self.video_id = video_id
        self.fps = fps
        self.frames: collections.deque[tuple[float, Image.Image]] = collections.deque(maxlen=int(fps * 30))
        self.offset: float | None = None      # wall time minus stream time
        self.lock = threading.Lock()
        self.stop = False
        self.skipped = 0                       # frames dropped because the screen fell behind
        self.failed = 0
        self.first_at: float | None = None     # wall time the first frame arrived

    def run(self):
        import av
        while not self.stop:
            try:
                url = stream_url(self.video_id, fresh=self.failed > 0)
                if self.stop:
                    return
                with av.open(url, options={"rw_timeout": "15000000"}) as c:
                    st = c.streams.video[0]
                    st.thread_type = "AUTO"
                    log.info("stream open: %s %dx%d", self.video_id, st.codec_context.width, st.codec_context.height)
                    kept = -1e9
                    for fr in c.decode(st):
                        if self.stop:
                            return
                        if fr.pts is None:
                            continue
                        t = float(fr.pts * st.time_base)
                        if t < kept - 1:                       # the stream restarted its clock
                            with self.lock:
                                self.frames.clear()
                                self.offset = None
                            kept = -1e9
                        if t - kept < 0.9 / self.fps:
                            continue
                        kept = t
                        img = square(fr.to_image(), 480)
                        with self.lock:
                            self.frames.append((t, img))
                            if self.first_at is None:
                                self.first_at = time.time()
                        self.failed = 0
            except Exception as exc:
                log.info("stream dropped (%s): %s", self.video_id, str(exc)[:200])
            self.failed += 1
            with self.lock:
                self.frames.clear()
                self.offset = None
                self.first_at = None
            for _ in range(int(min(120, 5 * 2 ** min(self.failed - 1, 5))) * 2):   # 5 s, 10 s, ... 2 min
                if self.stop:
                    return
                time.sleep(0.5)

    def take(self) -> Image.Image | None:
        """The next frame in order once it is due, or None when none is due yet. Frames more than half a second
        overdue are skipped, so a screen that cannot keep up drops frames instead of drifting behind."""
        now = time.time()
        with self.lock:
            if not self.frames:
                return None
            if self.offset is None:
                # a stream opens with a few segments already there, decoded in a rush: start once they cover
                # DELAY, or after two seconds with however much came
                have = self.frames[-1][0] - self.frames[0][0]
                if have < DELAY and now - (self.first_at or now) < 2:
                    return None
                self.offset = now - (self.frames[-1][0] - DELAY)   # play DELAY behind the newest frame
            play = now - self.offset
            if self.frames[-1][0] < play - 3:          # fallen behind live (the stream stalled): catch up
                self.offset = now - self.frames[-1][0] + DELAY / 2
                play = now - self.offset
            while len(self.frames) > 1 and self.frames[1][0] <= play - 0.5:
                self.frames.popleft()
                self.skipped += 1
            if self.frames and self.frames[0][0] <= play:
                return self.frames.popleft()[1]
            return None


def square(img: Image.Image, size: int) -> Image.Image:
    w, h = img.size
    s = min(w, h)
    return img.crop(((w - s) // 2, (h - s) // 2, (w + s) // 2, (h + s) // 2)).resize((size, size), Image.BILINEAR)


def encode(img: Image.Image, size: int, quality: int) -> bytes:
    if img.size != (size, size):
        img = img.resize((size, size), Image.BILINEAR)
    b = io.BytesIO()
    img.save(b, "JPEG", quality=quality, progressive=False, optimize=False, subsampling=2)
    return b.getvalue()


def frame_messages(seq: int, jpeg: bytes, cam: int = 0) -> list[str]:
    text = pack6(jpeg)
    step = CHUNK // 4 * 4
    return [f"f\t{seq}\t{off // 4 * 3}\t{len(jpeg)}\t{cam}\n" + text[off:off + step]
            for off in range(0, len(text), step)]


def list_message() -> str:
    return "l\t" + "\t".join(f"{c.group}|{c.name}" for c in CAMS)


def caption(cam: Cam) -> str:
    return "c\t" + screen_text(f"{cam.name}  {cam.credit}", 38)


class Acks:
    """The screen's View report: the camera it wants and the frame it shows."""

    def __init__(self):
        self.seq = 0
        self.cam: int | None = None
        self.shuffle_next: int | None = None    # the screen's next shuffle camera, when shuffle is on
        self.report = ""
        self.event = asyncio.Event()

    def on_view(self, s: str):
        self.report = s
        for p in s.split():
            if p.startswith("s") and p[1:].isdigit():
                self.seq = int(p[1:])
            elif p.startswith("v") and p[1:].isdigit():
                self.cam = int(p[1:])
            elif p.startswith("x"):
                self.shuffle_next = int(p[1:]) if p[1:].isdigit() else None
        self.event.set()

    def field(self, key: str) -> int:
        for p in self.report.split():
            if p.startswith(key) and p[1:].isdigit():
                return int(p[1:])
        return 0


async def run(args):
    threading.Thread(target=update_ytdlp, name="ytdlp-update", daemon=True).start()
    acks = Acks()
    screen = PicScreen(args.host, "livecam", acks.on_view)
    await screen.start()
    grab: Grabber | None = None
    cam = -1
    synced = False          # list, caption and options sent since the screen (re)connected
    status = None
    seq, sent, bytes_sent, t0, last_log = 0, 0, 0, time.time(), time.time()
    t_send = t_wait = 0.0
    while True:
        if not screen.connected.is_set() or not screen.service:
            synced = False
            await asyncio.sleep(0.2)
            continue
        if not synced:
            await screen.send(list_message())
            await screen.send(f"o\t{1 if args.dither else 0}")
            synced, status = True, None
            if cam >= 0:
                await screen.send(caption(CAMS[cam]))
            for _ in range(100):                # the screen's report says which camera it shows
                if acks.cam is not None:
                    break
                await asyncio.sleep(0.03)
        want = acks.cam if acks.cam is not None and 0 <= acks.cam < len(CAMS) else 0
        if want != cam:
            if grab:
                grab.stop = True
            cam = want
            log.info("camera %d: %s (%s)", cam, CAMS[cam].name, CAMS[cam].video)
            grab = Grabber(CAMS[cam].video, args.fps)
            grab.start()
            status = None
            await screen.send(caption(CAMS[cam]))
            if acks.shuffle_next is None:       # shuffling: only the screen's next pick is worth looking up
                prefetch(CAMS[next_in_group(cam)].video)
        if acks.shuffle_next is not None and 0 <= acks.shuffle_next < len(CAMS):
            prefetch(CAMS[acks.shuffle_next].video)
        assert grab is not None
        new_status = "OFFLINE" if grab.failed >= 2 else ""
        if new_status != status:
            status = new_status
            await screen.send(f"s\t{status}")
        img = grab.take()
        if img is None:
            await asyncio.sleep(0.005)
            continue
        if sent == 0:
            t0 = last_log = time.time()     # measure from the first frame
        jpeg = await asyncio.to_thread(encode, img, args.size, args.quality)
        seq += 1
        acks.event.clear()
        ts = time.time()
        for m in frame_messages(seq, jpeg, cam):
            if not await screen.send(m):
                break
        t_send += time.time() - ts
        tw = time.time()
        sent, bytes_sent = sent + 1, bytes_sent + len(jpeg)
        # wait until the screen shows the frame AHEAD before this one (or give up after ACK_WAIT)
        deadline = time.time() + ACK_WAIT
        while acks.seq < seq - AHEAD and time.time() < deadline and acks.cam == cam:
            try:
                await asyncio.wait_for(acks.event.wait(), deadline - time.time())
            except asyncio.TimeoutError:
                break
            acks.event.clear()
        t_wait += time.time() - tw
        now = time.time()
        if now - last_log >= 300:
            el = now - t0
            log.info("%s: %d frames in %.0f s = %.1f fps, %.1f KB each; send %.0f ms, wait %.0f ms; skipped %d; "
                     "screen '%s'", CAMS[cam].name, sent, el, sent / el, bytes_sent / max(1, sent) / 1024,
                     t_send / sent * 1000, t_wait / sent * 1000, grab.skipped, acks.report)
            last_log = now
        if args.seconds and now - t0 >= args.seconds:
            el = now - t0
            print(f"RESULT size={args.size} q={args.quality} fps={args.fps} dither={args.dither}: "
                  f"{sent / el:.2f} fps sent, {bytes_sent / max(1, sent) / 1024:.1f} KB/frame, "
                  f"screen decode {acks.field('d')} ms, push {acks.field('p')} ms, report '{acks.report}'")
            grab.stop = True
            return


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-livecam.local")
    ap.add_argument("--size", type=int, default=480)
    ap.add_argument("--fps", type=float, default=FPS)
    ap.add_argument("--dither", action="store_true")
    ap.add_argument("--quality", type=int, default=60)
    ap.add_argument("--seconds", type=float, default=0)
    args = ap.parse_args()
    setup_logging("livecam", console=True)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
