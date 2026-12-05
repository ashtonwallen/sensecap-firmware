"""Feeds the Trail Cam firmware (trailcam.yaml) through the shared picture relay (picrelay.py): wildlife pictures from
research camera traps, out of the open camera-trap archives on LILA BC (lila.science), grouped by place and shown
like a trail camera's feed: the animal's name and the camera's own clock time on the strip.

Live public trail cameras that post still pictures hardly exist, so this uses archives. Every dataset below is on
LILA BC with a clear open licence, keyless HTTP access to single images, and COCO Camera Traps metadata with a
species label and the camera's date and time for each image:

  AMMonitor Camera Traps      Maine, New Hampshire, Vermont, Massachusetts and the Connecticut River valley
                              (USGS ScienceBase data releases, public domain). The SiMPL magnet-camera volume is
                              left out: its sites are partly in Minnesota and the composite has no positions.
  Oregon Critters, WSU Lynx   western Oregon and Washington (CDLA-Permissive 1.0)
  Caltech Camera Traps        southern California (CDLA-Permissive 1.0)
  Snapshot Safari             Snapshot Serengeti (season 1), Snapshot Kruger, Karoo, Kgalagadi, Mountain Zebra and
                              Enonkishu (CDLA-Permissive 1.0)
  Orinoquia Camera Traps      Meta, Colombia (CDLA-Permissive 1.0)
  Wellington Camera Traps     Wellington, New Zealand (CDLA-Permissive 1.0)

Left out: ENA24, Missouri Camera Traps, Channel Islands Camera Traps, Snapshot Camdeboo and the Biome Health
Project Maasai Mara (no capture times in their metadata), Idaho Camera Traps (its terms only
allow use in scientific publications), NACTI (3.7 million images, a large metadata file, and no statement that
pictures of people were taken out), and the Zooniverse Panoptes API (the projects give no reuse licence for subject
images; the Snapshot Safari pictures are on LILA BC under CDLA-Permissive anyway).

Index: each dataset's metadata file (0.3 to 45 MB zipped; the AMMonitor one is 1 GB of JSON inside) is downloaded
once into logs/pictures/trailcam/meta, read as a stream (one record at a time, never the whole file in memory),
and boiled down to a small index in logs/pictures/trailcam/index (gzip JSON, about 1 MB in all). The metadata file
is deleted afterwards. LILA BC's MegaDetector results for the dataset (lila.science/public/lila-md-results, the
versions with repeated false detections removed; 0.2 to 24 MB zipped) are read as they download and never stored;
of the Serengeti file (310 MB, every season) only the season 1 part at its start is read.
Kept: images labelled with one wild animal (no empty frames, people, vehicles, dogs, horses or farm animals) that
MegaDetector found an animal in at least MD_ANIMAL sure, with a box covering at least MD_AREA of the frame (a small
box cut by the frame's side does not count), and no person at MD_PERSON or more. No image from a sequence where a
person was labelled or detected; LILA BC also removed the pictures of people from all of these datasets. Of each
sequence, the frame with the best animal box (sureness times size) is kept. Then at most KEEP_PER images for each
species and hour of the day at each place group, chosen at random, each with its animal box. The taxonomy file
LILA BC publishes for all its datasets (lila-taxonomy-mapping_release.csv) gives common and scientific names.

Pictures: only the single images on screen are fetched, from LILA BC's Google Cloud bucket
(storage.googleapis.com/public-datasets-lila/...), and a copy shrunk to 1000 px is kept for a day.

Choosing, per group: pictures whose camera time of day is within an hour of the time on this PC now (widening to
two, three, then six hours when a group has too few), so evening shows dusk pictures and night shows infrared ones.
A new set every PERIOD seconds (seeded by the date and the period), one picture per species before a second of
any, species-level names before vague ones ("bird"), never two from one camera sequence, and not the same camera
twice when another will do. Frames that are nearly black or washed out are skipped for a spare. When the animal
covers less than ZOOM_BELOW of the frame, the picture is zoomed towards it (at most MAX_ZOOM times), which also
takes the camera's imprint bar off; the camera time is on the strip and the card either way. SHUFFLE on the
screen's groups page mixes all groups.

Credits: each card names the dataset's owner, LILA BC and the licence.

RECENT (the first group): camera-trap and trail-camera pictures posted to iNaturalist in the last few days. No open
live camera-trap feed exists (Wildlife Insights' public data needs an account and a download request), so this asks
the iNaturalist API (v2, keyless, seven requests a second apart every RECENT_EVERY seconds) for wild, non-captive observations of
the last RECENT_DAYS days whose tags, description or observation fields say camera trap, trail camera, trail cam,
trailcam, game camera or camtrap (or the "Camera trapping?" field is yes), with a photo under a CC0, CC BY, CC BY-SA,
CC BY-NC or CC BY-NC-SA licence; people, dogs, cats, cattle and horses are left out. The freshest come first: those
observed in the last two days, then seven, then thirty, and inside each Maine and New England first, then the
Northeast (New York, Pennsylvania, New Jersey, Quebec and the Maritimes), then the rest of the US and Canada, then
anywhere. At most two from one observer. The strip shows the real age of each picture ("2 DAYS OLD"); the card
names the species, the place the observer gave, when it was observed (the observation's own local time), and the
observer and licence. A picture keeps its slot while it stays among the chosen ones, so fresh arrivals replace only
the ones that dropped out.

Run: uv run python -m sensecap.trailcam [--host sensecap-trailcam.local] [--print] [--once [--save DIR]]
"""
from __future__ import annotations

import asyncio
import csv
import datetime as dt
import gzip
import hashlib
import io
import json
import math
import random
import re
import time
import zipfile
import zlib
from dataclasses import dataclass
from pathlib import Path

import httpx
import numpy as np
from PIL import Image

from . import picrelay
from .picrelay import CACHE, UA, Fetcher, Shot, Source

NAME = "trailcam"
DIR = CACHE / NAME
META = DIR / "meta"
INDEX = DIR / "index"
IMG = DIR / "img"
GCP = "https://storage.googleapis.com/public-datasets-lila"
AZ = "https://lilawildlife.blob.core.windows.net/lila-wildlife"
TAXONOMY = "https://lila.science/public/lila-taxonomy-mapping_release.csv"
MDR = "https://lila.science/public/lila-md-results"

INDEX_VERSION = 3
MD_ANIMAL = 0.5           # MegaDetector: an animal box at least this sure ...
MD_AREA = 0.015           # ... covering at least this share of the frame
MD_PERSON = 0.2           # and no person box at least this sure
ZOOM_BELOW = 0.05         # animals smaller than this share of the frame are zoomed towards
MAX_ZOOM = 1.6
KEEP_PER = 6              # images kept per (group, species, hour of day)
PERIOD = 2 * 3600         # a new set of pictures this often
SPARES = 8                # extra picks per group for pictures that fail
IMG_KEEP = 86400          # shrunk picture copies are kept this long

INAT = "https://api.inaturalist.org/v2/observations"
RECENT_N = 8              # pictures in the RECENT group
RECENT_DAYS = 30          # how far back RECENT looks at most
RECENT_EVERY = 1800       # seconds between iNaturalist look-ups
RECENT_WINDOWS = (2, 7, 30)   # days, tried in turn
RECENT_PER_USER = 2
RECENT_PHRASES = ("camera trap", "trail camera", "trail cam", "trailcam", "game camera", "camtrap")
RECENT_FIELDS = ("Camera trapping?",)   # yes/no observation fields some camera-trap projects fill in
INAT_LICENCES = ("cc0", "cc-by", "cc-by-sa", "cc-by-nc", "cc-by-nc-sa")
INAT_NOT = "43584,47144,118552,74113,209233"   # people, dogs, cats, cattle, horses
INAT_FIELDS = ("id,observed_on,time_observed_at,place_guess,place_ids,taxon.name,taxon.preferred_common_name,"
               "taxon.rank,user.login,user.name,photos.id,photos.url,photos.license_code,photos.attribution")
# iNaturalist place ids: Maine and the rest of New England, then the Northeast, then the US and Canada
TIER_PLACES = ({17, 41, 47, 2, 49, 8}, {48, 42, 51, 13336, 7587, 6853}, {1, 6712})
WIDTHS = (60, 120, 180, 360, 720)   # minutes either side of now, tried in turn


# ---- datasets ---------------------------------------------------------------------------------------------
@dataclass
class Dataset:
    key: str
    taxonomy: str          # dataset_name in LILA BC's taxonomy file
    meta: str              # metadata URL (.json or a .zip holding one)
    images: str            # base URL the metadata's file_name is relative to
    by_sequence: bool      # labels are per sequence (keep the middle frame)
    licence: str
    about: str             # a sentence or two for the card
    group: str = ""        # the place group, when the whole dataset is in one
    region: str = ""       # place on the card, region level
    credit: str = ""


AMM_SUBSETS = {
    # subset: (group, region, credit)
    "maine-difw-vol1": ("maine", "MAINE, USA", "MAINE DEPT. OF INLAND FISHERIES AND WILDLIFE"),
    "maine-difw-moose-vol2": ("maine", "MAINE, USA", "MAINE DEPT. OF INLAND FISHERIES AND WILDLIFE"),
    "nh-fish-game-vol1": ("nh", "NEW HAMPSHIRE, USA", "NEW HAMPSHIRE FISH AND GAME DEPT."),
    "usda-white-mountain-nf-vol1": ("nh", "WHITE MOUNTAINS, NEW HAMPSHIRE", "USDA FOREST SERVICE, WHITE MOUNTAIN NF"),
    "dartmouth-woodlands-vol1": ("nh", "NORTHERN NEW HAMPSHIRE", "DARTMOUTH COLLEGE WOODLANDS"),
    "vermont-fw-vol1": ("vt", "VERMONT, USA", "VERMONT FISH AND WILDLIFE DEPT."),
    "usda-green-mountain-nf-vol1": ("vt", "GREEN MOUNTAINS, VERMONT", "USDA FOREST SERVICE, GREEN MOUNTAIN NF"),
    "massachusetts-wildlife": ("mass", "MASSACHUSETTS, USA", "MASSACHUSETTS COOP. RESEARCH UNIT"),
    "silvio-conte-nfwr": ("mass", "CONNECTICUT RIVER VALLEY", "SILVIO O. CONTE NATIONAL WILDLIFE REFUGE"),
}

CDLA = "CDLA-PERMISSIVE 1.0"
SNAP = "Volunteers on Zooniverse named the animals."
DATASETS = [
    Dataset("ammonitor", "AMMonitor Camera Traps", f"{GCP}/ammonitor-camera-traps/ammonitor-camera-traps.zip",
            f"{GCP}/ammonitor-camera-traps", False, "PUBLIC DOMAIN",
            "From the Northeast's AMMonitor trail camera network: state wildlife agencies, national forests and "
            "universities watching the same woods year round, published by the US Geological Survey."),
    Dataset("oregon", "Oregon Critters", f"{GCP}/oregon-critters/oregon_critters.zip", f"{GCP}/oregon-critters",
            False, CDLA,
            "From US Forest Service biodiversity cameras in the forests of western Oregon, set up for the Northwest "
            "Forest Plan's monitoring program.",
            "pnw", "WESTERN OREGON, USA", "US FOREST SERVICE AND PARTNERS"),
    Dataset("wsulynx", "WSU Lynx", f"{AZ}/wsu-lynx/wsu-lynx.26.02.13.1705.zip", f"{GCP}/wsu-lynx", False, CDLA,
            "From a Washington State University study of Canada lynx and other carnivores in the forests and "
            "mountains of north-central Washington.",
            "pnw", "NORTH-CENTRAL WASHINGTON, USA", "WASHINGTON STATE UNIVERSITY"),
    Dataset("caltech", "Caltech Camera Traps", f"{GCP}/caltechcameratraps/labels/caltech_camera_traps.json.zip",
            f"{GCP}/caltech-unzipped/cct_images", False, CDLA,
            "From US Geological Survey cameras in the chaparral and oak woodland of southern California, gathered "
            "by Caltech for research on recognising animals.",
            "west", "SOUTHERN CALIFORNIA, USA", "USGS AND CALTECH"),
    Dataset("serengeti", "Snapshot Serengeti", f"{AZ}/snapshotserengeti-v-2-0/SnapshotSerengetiS01.json.zip",
            f"{GCP}/snapshotserengeti-unzipped", True, CDLA,
            "From Snapshot Serengeti's first season (2010 to 2011): 225 cameras on a grid across the plains and "
            "woodland of Serengeti National Park. " + SNAP,
            "serengeti", "SERENGETI, TANZANIA", "SNAPSHOT SAFARI, SNAPSHOT SERENGETI"),
    Dataset("kruger", "Snapshot Kruger", f"{GCP}/snapshot-safari/KRU/SnapshotKruger_S1_v1.0.json.zip",
            f"{GCP}/snapshot-safari/KRU/KRU_public", True, CDLA,
            "From Snapshot Kruger, in Kruger National Park. " + SNAP,
            "southafrica", "KRUGER NP, SOUTH AFRICA", "SNAPSHOT SAFARI, SNAPSHOT KRUGER"),
    Dataset("karoo", "Snapshot Karoo", f"{GCP}/snapshot-safari/KAR/SnapshotKaroo_S1_v1.0.json.zip",
            f"{GCP}/snapshot-safari/KAR/KAR_public", True, CDLA,
            "From Snapshot Karoo, in the semi-desert of Karoo National Park. " + SNAP,
            "southafrica", "KAROO NP, SOUTH AFRICA", "SNAPSHOT SAFARI, SNAPSHOT KAROO"),
    Dataset("kgalagadi", "Snapshot Kgalagadi", f"{GCP}/snapshot-safari/KGA/SnapshotKgalagadi_S1_v1.0.json.zip",
            f"{GCP}/snapshot-safari/KGA/KGA_public", True, CDLA,
            "From Snapshot Kgalagadi, in the Kalahari dunes of the Kgalagadi Transfrontier Park. " + SNAP,
            "southafrica", "KGALAGADI, S. AFRICA/BOTSWANA", "SNAPSHOT SAFARI, SNAPSHOT KGALAGADI"),
    Dataset("mtzebra", "Snapshot Mountain Zebra",
            f"{GCP}/snapshot-safari/MTZ/SnapshotMountainZebra_S1_v1.0.json.zip",
            f"{GCP}/snapshot-safari/MTZ/MTZ_public", True, CDLA,
            "From Snapshot Mountain Zebra, in Mountain Zebra National Park in the Eastern Cape. " + SNAP,
            "southafrica", "MOUNTAIN ZEBRA NP, S. AFRICA", "SNAPSHOT SAFARI, SNAPSHOT MOUNTAIN ZEBRA"),
    Dataset("enonkishu", "Snapshot Enonkishu", f"{GCP}/snapshot-safari/ENO/SnapshotEnonkishu_S1_v1.0.json.zip",
            f"{GCP}/snapshot-safari/ENO/ENO_public", True, CDLA,
            "From Snapshot Enonkishu, in the Enonkishu Conservancy on the edge of the Maasai Mara. " + SNAP,
            "kenya", "MAASAI MARA, KENYA", "SNAPSHOT SAFARI, SNAPSHOT ENONKISHU"),
    Dataset("orinoquia", "Orinoquia Camera Traps",
            f"{GCP}/orinoquia-camera-traps/orinoquia_camera_traps_metadata.zip",
            f"{GCP}/orinoquia-camera-traps/public", False, CDLA,
            "From 50 cameras in two private nature reserves in the Orinoquia, the plains and forest of central "
            "Colombia, in the first half of 2020.",
            "colombia", "META, COLOMBIA", "UNIVERSITY OF MINNESOTA AND PARTNERS"),
    Dataset("wellington", "Wellington Camera Traps",
            f"{GCP}/wellingtoncameratraps/wellington_camera_traps.json.zip", f"{GCP}/wellington-unzipped/images",
            False, CDLA,
            "From 187 cameras in Wellington, New Zealand, watching for the cats, rats, possums and hedgehogs that "
            "threaten native birds. Victoria University of Wellington and citizen scientists named them.",
            "nz", "WELLINGTON, NEW ZEALAND", "VICTORIA UNIVERSITY OF WELLINGTON"),
]
DS = {d.key: d for d in DATASETS}

# MegaDetector results LILA BC publishes for each dataset (the versions with repeat detections removed): file,
# whether paths match only by top folder and file name (Orinoquia's results use the original card folders), and a
# path prefix to stop after (the Serengeti file covers all seasons in order, season 1 first; only that is read).
MD = {
    "ammonitor": ("ammonitor-camera-traps-2026-06-12-v5a.0.1_detections.filtered.zip", False, ""),
    "oregon": ("critters-appel-2025-03-02-v5a.0.1_detections.filtered.json.zip", False, ""),
    "wsulynx": ("wsu-lynx-2026-02-18-v5a.0.1_detections.filtered.json.zip", False, ""),
    "caltech": ("caltech-camera-traps_mdv5a.0.0_results.filtered_rde_0.150_0.850_10_0.300.json.zip", False, ""),
    "serengeti": ("snapshot-serengeti-2025-03-22-v1000.0.0-redwood_detections.filtered.json.zip", False, "S1/"),
    "kruger": ("snapshot-safari_KRU_mdv5a.0.0_results.filtered_rde_0.150_0.850_15_0.200.json.zip", False, ""),
    "karoo": ("snapshot-safari_KAR_mdv5a.0.0_results.filtered_rde_0.150_0.850_15_0.200.json.zip", False, ""),
    "kgalagadi": ("snapshot-safari_KGA_mdv5a.0.0_results.filtered_rde_0.150_0.850_15_0.200.json.zip", False, ""),
    "mtzebra": ("snapshot-safari_MTZ_mdv5a.0.0_results.filtered_rde_0.150_0.850_15_0.200.json.zip", False, ""),
    "enonkishu": ("snapshot-safari_ENO_mdv5a.0.0_results.filtered_rde_0.150_0.850_15_0.200.json.zip", False, ""),
    "orinoquia": ("orinoquia-camera-traps_public_mdv5a.0.0_results.filtered_rde_0.150_0.850_10_0.200.json.zip",
                  True, ""),
    "wellington": ("wellington-camera-traps_images_mdv5a.0.0_results.filtered_rde_0.150_0.850_10_0.200.json.zip",
                   False, ""),
}


@dataclass
class Group:
    key: str
    name: str              # picker name (17 characters fit)
    colour: int
    n: int
    datasets: list[str]


GROUPS = [
    Group("recent", "RECENT", 0xE0C060, RECENT_N, []),
    Group("maine", "MAINE", 0x5E9A62, 10, ["ammonitor"]),
    Group("nh", "NEW HAMPSHIRE", 0x7FB069, 8, ["ammonitor"]),
    Group("vt", "VERMONT", 0x94B86A, 8, ["ammonitor"]),
    Group("mass", "MASS. + CT RIVER", 0xA9BE76, 8, ["ammonitor"]),
    Group("pnw", "PACIFIC NORTHWEST", 0x5D8F8A, 8, ["oregon", "wsulynx"]),
    Group("west", "CALIFORNIA", 0xC9A25A, 6, ["caltech"]),
    Group("serengeti", "SERENGETI", 0xD9893F, 8, ["serengeti"]),
    Group("southafrica", "SOUTH AFRICA", 0xC4703A, 8, ["kruger", "karoo", "kgalagadi", "mtzebra"]),
    Group("kenya", "KENYA", 0xB85F3E, 6, ["enonkishu"]),
    Group("colombia", "COLOMBIA", 0x4FA07A, 6, ["orinoquia"]),
    Group("nz", "NEW ZEALAND", 0x6C9BC4, 6, ["wellington"]),
]
SLOTS = [f"{g.key}{k}" for g in GROUPS for k in range(g.n)]
FIRST = [sum(x.n for x in GROUPS[:gi]) for gi in range(len(GROUPS))]
GROUP_OF = [gi for gi, g in enumerate(GROUPS) for _ in range(g.n)]
GKEY = {g.key: gi for gi, g in enumerate(GROUPS)}

# Labels that are not one wild animal, and animals kept out (people come with them, or they are not wildlife).
NOT_ANIMAL = re.compile(r"empty|blank|human|person|people|vehicle|\bcar\b|truck|motorcycle|bicycle|unknown|"
                        r"unidentif|unclassif|unlabel|misfire|setup|start|\bend\b|staff|hunter|ranger|fire|"
                        r"\bother\b$|nothinghere|^none$|^animal sp\.?$|^animal$", re.I)
BANNED_SCI = {"homo sapiens", "canis familiaris", "canis familiaris familiaris", "canis lupus familiaris",
              "equus caballus", "equus asinus", "bos taurus", "bos", "capra hircus", "ovis aries", "insecta",
              "animalia", "caprinae"}
BANNED_NAME = re.compile(r"human|person|domestic|cattle|\bcow\b|livestock|shoat|goat|sheep|\bdog\b|horse|donkey|"
                         r"\bmule\b|vehicle|insect|invertebrate|ants$", re.I)
PEOPLE = re.compile(r"human|person|people|vehicle|\bcar\b|truck|motorcycle|bicycle|hunter|ranger|staff|dan$", re.I)
VAGUE_RANKS = {"kingdom", "phylum", "class", "subclass", "order", "suborder", "superfamily", "family"}


# ---- streaming JSON ----------------------------------------------------------------------------------------
def _open_text(path: Path):
    if path.suffix.lower() == ".zip":
        z = zipfile.ZipFile(path)
        m = max((i for i in z.infolist() if i.filename.lower().endswith(".json")), key=lambda i: i.file_size)
        return io.TextIOWrapper(z.open(m), encoding="utf-8", errors="replace")
    return open(path, encoding="utf-8", errors="replace")


class ZipStream:
    """Text of the first member of a zip file as it downloads, never stored: the member's local header is read, then
    its deflate data is inflated as it arrives. read(n) returns about n characters ('' at the end)."""

    def __init__(self, url: str):
        import codecs
        self.cm = httpx.stream("GET", url, headers={"User-Agent": UA}, timeout=120, follow_redirects=True)
        self.r = self.cm.__enter__()
        self.r.raise_for_status()
        self.it = self.r.iter_bytes(1 << 18)
        self.z = None
        self.utf8 = codecs.getincrementaldecoder("utf-8")("replace")
        self.done = False

    def _raw(self) -> bytes:
        if self.z is None:
            buf = b""
            while len(buf) < 30:
                buf += next(self.it)
            if buf[:4] != b"PK\x03\x04":
                raise ValueError("not a zip file")
            method = int.from_bytes(buf[8:10], "little")
            start = 30 + int.from_bytes(buf[26:28], "little") + int.from_bytes(buf[28:30], "little")
            while len(buf) < start:
                buf += next(self.it)
            if method != 8:
                raise ValueError("zip member not deflated")
            self.z = zlib.decompressobj(-15)
            return self.z.decompress(buf[start:])
        return self.z.decompress(next(self.it))

    def read(self, n: int) -> str:
        out = ""
        while len(out) < n and not self.done:
            try:
                out += self.utf8.decode(self._raw())
            except StopIteration:
                self.done = True
            if self.z is not None and self.z.eof:
                self.done = True
        return out

    def close(self):
        self.cm.__exit__(None, None, None)


def iter_array(src, key: str, chunk: int = 1 << 20):
    """The objects of the top-level array `key` in a JSON file (a path to it or to a zip holding it, or anything
    with read(n) returning text), one at a time, never the whole file in memory."""
    if isinstance(src, (str, Path)):
        with _open_text(Path(src)) as f:
            yield from _iter_array(f, key, chunk)
    else:
        yield from _iter_array(src, key, chunk)


def _iter_array(f, key: str, chunk: int):
    dec = json.JSONDecoder()
    pat = re.compile(r'"%s"\s*:\s*\[' % re.escape(key))
    buf = ""
    while True:
        c = f.read(chunk)
        if not c:
            return
        buf += c
        m = pat.search(buf)
        if m:
            buf = buf[m.end():]
            break
        buf = buf[-len(key) - 16:]
    pos = 0
    while True:
        while True:
            while pos < len(buf) and buf[pos] in " \t\r\n,":
                pos += 1
            if pos < len(buf):
                break
            c = f.read(chunk)
            if not c:
                return
            buf, pos = c, 0
        if buf[pos] == "]":
            return
        try:
            obj, end = dec.raw_decode(buf, pos)
        except json.JSONDecodeError:
            c = f.read(chunk)
            if not c:
                raise
            buf, pos = buf[pos:] + c, 0
            continue
        yield obj
        pos = end
        if pos > chunk:
            buf, pos = buf[pos:], 0


# ---- MegaDetector ------------------------------------------------------------------------------------------------
def md_path(p: str, loose: bool = False) -> str:
    p = p.replace("\\", "/").lower()
    if loose:
        parts = p.split("/")
        return f"{parts[0]}/{parts[-1]}"
    return p


def read_md(src, loose: bool = False, prefix: str = "") -> dict[str, tuple | None]:
    """MegaDetector results as {path: (conf, x, y, w, h)} for images with a usable animal box (the best by
    confidence and size: at least MD_ANIMAL sure and MD_AREA of the frame; boxes cut by the frame's side count half,
    and small ones are dropped), and {path: None} for images with a person box at least MD_PERSON sure. Images with
    neither are left out."""
    out: dict[str, tuple | None] = {}
    seen_prefix, misses = False, 0
    for im in iter_array(src, "images"):
        f = str(im.get("file") or "").replace("\\", "/")
        if prefix:
            if f.startswith(prefix):
                seen_prefix, misses = True, 0
            else:
                misses += 1
                if seen_prefix and misses > 20000:
                    break
                continue
        best, person = None, False
        for d in im.get("detections") or []:
            cat, conf, bb = str(d.get("category")), float(d.get("conf") or 0), d.get("bbox") or [0, 0, 0, 0]
            if cat == "2" and conf >= MD_PERSON:
                person = True
            elif cat == "1" and conf >= MD_ANIMAL and bb[2] * bb[3] >= MD_AREA:
                edge = bb[0] < 0.005 or bb[0] + bb[2] > 0.995
                if edge and bb[2] * bb[3] < 0.04:
                    continue          # a small animal cut by the frame's side: mostly out of the picture
                score = conf * min(bb[2] * bb[3], 0.3) ** 0.5 * (0.5 if edge else 1.0)
                if not best or score > best[0]:
                    best = (score, conf, *bb)
        if person:
            out[md_path(f, loose)] = None
        elif best:
            out[md_path(f, loose)] = tuple(round(v, 3) for v in best[1:])
    return out


def box_score(box) -> float:
    conf, _, _, w, h = box
    return conf * min(w * h, 0.3) ** 0.5


# ---- names ----------------------------------------------------------------------------------------------------
@dataclass
class Taxon:
    common: str
    scientific: str
    rank: str


def load_taxonomy(path: Path, dataset: str) -> dict[str, Taxon]:
    out = {}
    with open(path, encoding="utf-8") as fh:
        for r in csv.DictReader(fh):
            if r["dataset_name"] == dataset:
                out[r["query"].strip().lower()] = Taxon(r["common_name"].strip(), r["scientific_name"].strip(),
                                                        r["taxonomy_level"].strip())
    return out


def wild_animal(label: str, tax: Taxon | None) -> bool:
    """One wild animal: not empty or unclear, not a person or vehicle, not a pet or farm animal, not an insect."""
    if NOT_ANIMAL.search(label) or BANNED_NAME.search(label):
        return False
    if tax is None:
        return False
    if not tax.scientific or tax.scientific in BANNED_SCI or BANNED_NAME.search(tax.common):
        return False
    if tax.scientific == "mammalia":   # "mammal": too vague to be worth a picture
        return False
    return True


def people_label(label: str, tax: Taxon | None) -> bool:
    return bool(PEOPLE.search(label)) or bool(tax and tax.scientific == "homo sapiens")


# ---- times -------------------------------------------------------------------------------------------------------
_DT = re.compile(r"(\d{4})[-:/](\d\d)[-:/](\d\d)[ T_](\d\d)[:\-](\d\d)(?:[:\-](\d\d))?")
_MDY = re.compile(r"^(\d{1,2})/(\d{1,2})/(\d{4}) (\d{1,2}):(\d\d)(?::(\d\d))?")   # Wellington: 7/29/2016 11:40


def parse_time(s) -> dt.datetime | None:
    """The camera's own clock (no time zone). None for missing or placeholder times."""
    m = _DT.search(str(s or ""))
    if m:
        y, mo, d, h, mi, se = (int(v or 0) for v in m.groups())
    else:
        m = _MDY.search(str(s or "").strip())
        if not m:
            return None
        mo, d, y, h, mi, se = (int(v or 0) for v in m.groups())
    if y < 1995 or y > 2030 or (h, mi, se) in ((0, 0, 0), (1, 1, 1)):
        return None
    try:
        return dt.datetime(y, mo, d, h, mi, se)
    except ValueError:
        return None


def clock12(t: dt.datetime) -> str:
    h = t.hour % 12 or 12
    return f"{h:02d}:{t.minute:02d} {'AM' if t.hour < 12 else 'PM'}"


def minute_gap(a: int, b: int) -> int:
    """Minutes between two times of day, the short way round midnight."""
    d = abs(a - b) % 1440
    return min(d, 1440 - d)


def moon(t: dt.datetime) -> tuple[str, int]:
    """Phase name and percent lit for a date (mean synodic month from the new moon of 2000-01-06 18:14 UTC)."""
    days = (t - dt.datetime(2000, 1, 6, 18, 14)).total_seconds() / 86400
    age = days % 29.530588853
    lit = round(50 * (1 - math.cos(2 * math.pi * age / 29.530588853)))
    names = ["NEW MOON", "WAXING CRESCENT", "FIRST QUARTER", "WAXING GIBBOUS", "FULL MOON", "WANING GIBBOUS",
             "LAST QUARTER", "WANING CRESCENT"]
    return names[int((age / 29.530588853 * 8) + 0.5) % 8], lit


# ---- the index ---------------------------------------------------------------------------------------------------
@dataclass
class Rec:
    ds: str
    file: str
    when: dt.datetime
    label: str
    loc: str
    seq: str
    group: str
    sub: str = ""          # AMMonitor subset
    box: tuple | None = None   # MegaDetector's animal box (x, y, w, h as fractions)

    @property
    def minute(self) -> int:
        return self.when.hour * 60 + self.when.minute

    @property
    def key(self) -> str:
        return f"{self.ds}:{self.file}"


def group_of(ds: Dataset, img: dict) -> tuple[str, str] | None:
    """(group, subset) for an image, or None to leave it out."""
    if ds.key == "ammonitor":
        sub = img.get("dataset") or str(img.get("file_name", "")).split("/")[0]
        g = AMM_SUBSETS.get(sub)
        return (g[0], sub) if g else None
    return ds.group, ""


def _short(s: str) -> str:
    return hashlib.sha1(s.encode()).hexdigest()[:10]


def build_index(ds: Dataset, meta: Path, tax: dict[str, Taxon], md: dict | None, seed: int = 1, log=None) -> dict:
    """Read a dataset's metadata as a stream and keep a random handful of images per group, species and hour. With
    MegaDetector results (md), only images with a usable animal box and no person box are kept, and of each
    sequence only the frame with the best animal box."""
    t0 = time.time()
    cats = {c["id"]: str(c.get("name", "")).strip().lower() for c in iter_array(meta, "categories")}
    animal_cat = {cid: n for cid, n in cats.items() if wild_animal(n, tax.get(n))}
    people_cat = {cid for cid, n in cats.items() if people_label(n, tax.get(n))}
    label: dict[str, int] = {}
    banned_img: set[str] = set()
    banned_seq: set[str] = set()
    for a in iter_array(meta, "annotations"):
        iid, cid = a.get("image_id"), a.get("category_id")
        if cid in people_cat:
            banned_img.add(iid)
            if a.get("seq_id"):
                banned_seq.add(a["seq_id"])
        elif cid in animal_cat:
            old = label.get(iid)
            if old is not None and old != cid:
                label[iid] = -1      # two species: keep it simple, leave it out
            elif old is None:
                label[iid] = cid
    loose = MD.get(ds.key, ("", False, ""))[1]
    best: dict[str, tuple[float, list]] = {}    # sequence (or image) -> (score, row)
    n_img = n_md = 0
    for im in iter_array(meta, "images"):
        n_img += 1
        iid = im.get("id")
        seq = im.get("seq_id") or ""
        if iid in banned_img:
            if seq:
                banned_seq.add(seq)
            continue
        box = None
        if md is not None:
            fn = str(im.get("file_name") or "")
            k = md_path(fn, loose)
            if k in md and md[k] is None:      # MegaDetector saw a person
                if seq:
                    banned_seq.add(seq)
                continue
            box = md.get(k)
            if box is None:
                continue
            n_md += 1
        cid = label.get(iid)
        if cid is None or cid < 0 or im.get("corrupt"):
            continue
        if md is None and ds.by_sequence and seq and int(im.get("seq_num_frames") or 1) > 1:
            if int(im.get("frame_num") or 0) != int(im.get("seq_num_frames")) // 2:
                continue
        when = parse_time(im.get("datetime") or im.get("date_captured"))
        g = group_of(ds, im)
        if not when or not g or not im.get("file_name"):
            continue
        row = [g[0], im["file_name"], when.strftime("%Y-%m-%d %H:%M:%S"), animal_cat[cid],
               str(im.get("location") or ""), _short(seq) if seq else "", g[1], list(box[1:]) if box else None, seq]
        score = box_score(box) if box else 0.0
        key = seq or f"img:{iid}"
        if key not in best or score > best[key][0]:
            best[key] = (score, row)
    rng = random.Random(seed)
    res: dict[tuple, list] = {}
    seen: dict[tuple, int] = {}
    for key in sorted(best):
        row = best[key][1]
        if row[8] and row[8] in banned_seq:
            continue
        k = (row[0], row[3], int(row[2][11:13]))
        seen[k] = seen.get(k, 0) + 1
        bucket = res.setdefault(k, [])
        if len(bucket) < KEEP_PER:
            bucket.append(row[:8])
        else:
            j = rng.randrange(seen[k])
            if j < KEEP_PER:
                bucket[j] = row[:8]
    rows = [r for b in res.values() for r in b]
    labels = sorted({r[3] for r in rows})
    out = {"version": INDEX_VERSION, "dataset": ds.key, "built": int(time.time()), "images_read": n_img,
           "md": md is not None, "md_images": n_md, "candidates": len(best),
           "taxa": {lb: [tax[lb].common, tax[lb].scientific, tax[lb].rank] for lb in labels},
           "rows": rows}
    if log:
        log.info("%s index: %d images read, %d with a usable animal box, %d candidates, %d kept, %d species, %.0f s",
                 ds.key, n_img, n_md, len(best), len(rows), len(labels), time.time() - t0)
    return out


def load_rows(index: dict) -> list[Rec]:
    out = []
    for g, file, when, label, loc, seq, sub, box in index["rows"]:
        t = parse_time(when)
        if t:
            out.append(Rec(index["dataset"], file, t, label, loc, seq, g, sub, tuple(box) if box else None))
    return out


# ---- choosing ------------------------------------------------------------------------------------------------------
def choose(recs: list[Rec], taxa: dict[str, Taxon], n: int, now_min: int, seed: str,
           bad: set[str] = frozenset()) -> list[Rec]:
    """Up to n pictures near the time of day now_min (minutes after midnight): widen the window until it holds
    enough pictures and species, then one per species (precise names first) before a second of any, never two
    from one sequence, and a different camera from the last pick when one is left."""
    recs = [r for r in recs if r.key not in bad]
    cands: list[Rec] = []
    for w in WIDTHS:
        cands = [r for r in recs if minute_gap(r.minute, now_min) <= w]
        if len(cands) >= n and len({r.label for r in cands}) >= min(n, 5):
            break
    rng = random.Random(seed)
    cands.sort(key=lambda r: r.key)
    rng.shuffle(cands)
    by_sp: dict[str, list[Rec]] = {}
    for r in cands:
        by_sp.setdefault(r.label, []).append(r)
    species = list(by_sp)
    rng.shuffle(species)
    vague = lambda lb: (taxa.get(lb).rank if taxa.get(lb) else "") in VAGUE_RANKS
    species.sort(key=vague)   # stable: precise names first, in random order
    picked: list[Rec] = []
    seqs: set[str] = set()
    for _ in range(max((len(v) for v in by_sp.values()), default=0)):
        for sp in species:
            if len(picked) >= n:
                break
            pool = [r for r in by_sp[sp] if r not in picked and not (r.seq and r.seq in seqs)]
            if not pool:
                continue
            last = picked[-1].loc if picked else None
            r = next((x for x in pool if x.loc != last), pool[0])
            picked.append(r)
            if r.seq:
                seqs.add(r.seq)
    return picked


def look_ok(im: Image.Image, hour: int | None = None) -> tuple[bool, bool]:
    """(usable, colour). Unusable: nearly black, mostly black (a flash that lit nothing) or washed out, and colour
    pictures with a bright, coloured top third (daylight) at a camera time between 9 PM and 4 AM, where the camera's
    clock was plainly wrong. Grey frames are night infrared ones."""
    small = np.asarray(im.convert("RGB").resize((64, 64), Image.BILINEAR), dtype=np.float32)
    grey = small.mean(axis=2)
    mean, std = float(grey.mean()), float(grey.std())
    chroma = float((small.max(axis=2) - small.min(axis=2)).mean())
    colour = chroma > 6
    ok = (16 < mean < 225 and std > 8 and float((grey < 20).mean()) < 0.6 and float((grey > 245).mean()) < 0.35)
    top = small[:21]
    top_chroma = float((top.max(axis=2) - top.min(axis=2)).mean())
    if ok and hour is not None and (hour >= 21 or hour < 4) and top_chroma > 4 and float(grey[:21].mean()) > 60:
        ok = False
    return ok, colour


def zoom_crop(box, size, area=(480, 448)) -> tuple[float, float, float, float] | None:
    """A crop (fractions l, t, r, b) that zooms moderately towards a small animal: at most MAX_ZOOM, so the animal
    fills about ZOOM_BELOW of the picture, with the area's shape, kept inside the frame. None when the animal is big
    enough already. The crop also takes the camera's imprint bar off; zoomed pictures show the time on the strip."""
    if not box:
        return None
    x, y, w, h = box
    if w * h >= ZOOM_BELOW:
        return None
    z = min(MAX_ZOOM, (ZOOM_BELOW / max(w * h, 1e-4)) ** 0.5)
    if z < 1.15:
        return None
    W, H = size
    target = area[0] / area[1]
    # The frame's longer side is cut to the area's shape first, as fit() would, then zoomed.
    fw, fh = (min(1.0, H * target / W), 1.0) if W / H > target else (1.0, min(1.0, W / target / H))
    cw, ch = fw / z, fh / z
    cx, cy = x + w / 2, y + h / 2
    l = min(max(cx - cw / 2, 0.0), 1 - cw)
    t = min(max(cy - ch / 2, 0.0), 1 - ch)
    return (round(l, 4), round(t, 4), round(l + cw, 4), round(t + ch, 4))


# ---- RECENT: iNaturalist ----------------------------------------------------------------------------------------------
@dataclass
class Obs:
    id: int
    common: str
    scientific: str
    place: str
    when: dt.datetime          # aware, in the observation's own time zone (date only: noon, has_time False)
    has_time: bool
    user: str
    photo_id: int
    photo_url: str             # iNaturalist's "large" size (1024 px)
    licence: str               # e.g. "CC BY-NC"
    attribution: str
    tier: int                  # 0 New England ... 3 anywhere

    @property
    def unix(self) -> int:
        return int(self.when.timestamp())


def inat_queries(now: float) -> list[dict]:
    """Request parameters for one look-up: one request per phrase and per observation field."""
    d1 = dt.datetime.fromtimestamp(now - RECENT_DAYS * 86400, dt.timezone.utc).strftime("%Y-%m-%d")
    base = {"photos": "true", "photo_license": ",".join(INAT_LICENCES), "without_taxon_id": INAT_NOT,
            "captive": "false", "d1": d1, "order_by": "observed_on", "order": "desc", "per_page": "100",
            "fields": INAT_FIELDS}
    out = [dict(base, q=p) for p in RECENT_PHRASES]
    out += [dict(base, **{f"field:{f}": "yes"}) for f in RECENT_FIELDS]
    return out


def tier_of(place_ids) -> int:
    ids = set(place_ids or [])
    for t, places in enumerate(TIER_PLACES):
        if ids & places:
            return t
    return len(TIER_PLACES)


def _licence_name(code: str) -> str:
    code = (code or "").lower()
    return "CC0" if code == "cc0" else "CC " + code[3:].upper() if code.startswith("cc-") else code.upper()


def parse_obs(o: dict, now: float) -> Obs | None:
    """One iNaturalist observation (v2 JSON) as a RECENT picture, or None when it can't be one: no species name,
    no photo under an allowed licence, no date, or a date in the future."""
    tx = o.get("taxon") or {}
    if not tx.get("name"):
        return None
    photo = next((p for p in o.get("photos") or [] if (p.get("license_code") or "").lower() in INAT_LICENCES
                  and p.get("url")), None)
    if not photo:
        return None
    when, has_time = None, False
    if o.get("time_observed_at"):
        try:
            when = dt.datetime.fromisoformat(o["time_observed_at"].replace("Z", "+00:00"))
            has_time = when.tzinfo is not None
            if not has_time:
                when = when.replace(tzinfo=dt.timezone.utc)
        except ValueError:
            when = None
    if when is None and o.get("observed_on"):
        try:
            when = dt.datetime.fromisoformat(str(o["observed_on"])[:10]).replace(hour=12, tzinfo=dt.timezone.utc)
        except ValueError:
            return None
    if when is None or when.timestamp() > now + 86400:
        return None
    user = o.get("user") or {}
    url = re.sub(r"/square\.(jpe?g|png)", r"/large.\1", photo["url"], flags=re.I)
    return Obs(int(o["id"]), str(tx.get("preferred_common_name") or tx["name"]), str(tx["name"]),
               str(o.get("place_guess") or ""), when, has_time, str(user.get("name") or user.get("login") or ""),
               int(photo.get("id") or 0), url, _licence_name(photo.get("license_code")),
               str(photo.get("attribution") or ""), tier_of(o.get("place_ids")))


def choose_recent(obs: list[Obs], n: int, now: float, bad: set = frozenset()) -> list[Obs]:
    """The freshest pictures, New England first inside each window: observed in the last 2 days, then 7, then 30
    (RECENT_WINDOWS); newest first inside a tier; one picture per observation, at most RECENT_PER_USER per
    observer."""
    seen: set[int] = set()
    uniq = []
    for o in obs:
        if o.id not in seen and o.id not in bad:
            seen.add(o.id)
            uniq.append(o)
    picked: list[Obs] = []
    users: dict[str, int] = {}
    for days in RECENT_WINDOWS:
        cands = [o for o in uniq if now - o.unix <= days * 86400 and o not in picked]
        cands.sort(key=lambda o: (o.tier, -o.unix))
        for o in cands:
            if len(picked) >= n:
                return picked
            if users.get(o.user, 0) >= RECENT_PER_USER:
                continue
            users[o.user] = users.get(o.user, 0) + 1
            picked.append(o)
    return picked


def keep_places(prev: list, chosen: list) -> list:
    """chosen, arranged so that every item also in prev keeps its index there; new ones fill the gaps in order.
    Items are compared by equality (observation ids)."""
    n = len(chosen)
    out = [None] * n
    for i, x in enumerate(prev[:n]):
        if x in chosen:
            out[i] = x
    rest = iter(x for x in chosen if x not in out)
    return [x if x is not None else next(rest) for x in out]


def inat_when(o: Obs) -> str:
    """"DEC 3 2026, 07:14 PM" in the observation's own local time, or the date alone."""
    t = o.when
    day = f"{t:%b} {t.day} {t.year}".upper()
    return f"{day}, {clock12(t.replace(tzinfo=None))}" if o.has_time else day


# ---- the source ------------------------------------------------------------------------------------------------------
class TrailCam(Source):
    name = NAME
    title = "TRAIL CAM"
    slots = SLOTS
    groups = [(g.name, g.colour, FIRST[gi], g.n) for gi, g in enumerate(GROUPS)]

    def __init__(self, clock=time.time):
        self.clock = clock
        self.cur = 0
        self.recs: dict[str, list[Rec]] = {}          # group -> index rows
        self.taxa: dict[str, dict[str, Taxon]] = {}   # dataset -> label -> names
        self.loaded: set[str] = set()
        self.locks: dict[str, asyncio.Lock] = {}
        self.picks: dict[str, tuple[str, list[Rec]]] = {}
        self.bad: set[str] = set()
        self.colour: dict[str, bool] = {}
        self.pruned = 0.0
        self.recent: list[Obs] = []              # the last look-up's observations
        self.recent_at = 0.0
        self.recent_slots: list[int] = []        # observation id on each RECENT slot
        self.recent_bad: set[int] = set()
        self.recent_lock = asyncio.Lock()
        for d in (META, INDEX, IMG):
            d.mkdir(parents=True, exist_ok=True)

    # ---- the relay's hooks -------------------------------------------------------------------------------------
    def interval(self, i, on_screen):
        if GROUPS[GROUP_OF[i]].key == "recent":
            return 300 if on_screen else 600
        return 600 if on_screen else 900

    def _ring(self, cur):
        g = GROUP_OF[cur]
        first, n = FIRST[g], GROUPS[g].n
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

    # ---- index ---------------------------------------------------------------------------------------------------
    async def _download(self, http: httpx.AsyncClient, url: str, dest: Path):
        tmp = dest.with_suffix(dest.suffix + ".part")
        async with http.stream("GET", url, headers={"User-Agent": UA}, timeout=120, follow_redirects=True) as r:
            r.raise_for_status()
            with open(tmp, "wb") as fh:
                async for c in r.aiter_bytes(1 << 20):
                    fh.write(c)
        tmp.replace(dest)

    async def _dataset(self, f: Fetcher, key: str):
        """Load a dataset's index, building it first (download, read, delete the metadata) when there is none."""
        if key in self.loaded:
            return
        lock = self.locks.setdefault(key, asyncio.Lock())
        async with lock:
            if key in self.loaded:
                return
            ds = DS[key]
            path = INDEX / f"{key}.json.gz"
            index = None
            if path.exists():
                try:
                    index = json.loads(gzip.decompress(path.read_bytes()))
                    if index.get("version") != INDEX_VERSION:
                        index = None
                except (OSError, ValueError):
                    index = None
            if index is None:
                taxf = META / "lila-taxonomy-mapping_release.csv"
                if not taxf.exists() or time.time() - taxf.stat().st_mtime > 30 * 86400:
                    await self._download(f.http, TAXONOMY, taxf)
                meta = META / ds.meta.rsplit("/", 1)[1]
                if not meta.exists():
                    picrelay.log.info("%s: downloading the metadata (%s)", key, ds.meta)
                    await self._download(f.http, ds.meta, meta)
                tax = load_taxonomy(taxf, ds.taxonomy)
                md = None
                if key in MD:
                    name, loose, prefix = MD[key]
                    picrelay.log.info("%s: reading the MegaDetector results as they download (%s)", key, name)

                    def _md():
                        zs = ZipStream(f"{MDR}/{name}")
                        try:
                            return read_md(zs, loose, prefix)
                        finally:
                            zs.close()
                    md = await asyncio.to_thread(_md)
                index = await asyncio.to_thread(build_index, ds, meta, tax, md, 1, picrelay.log)
                path.write_bytes(gzip.compress(json.dumps(index, separators=(",", ":")).encode(), 6))
                meta.unlink(missing_ok=True)
            self.taxa[key] = {lb: Taxon(*v) for lb, v in index["taxa"].items()}
            for r in load_rows(index):
                if wild_animal(r.label, self.taxa[key].get(r.label)):   # the rules may be newer than the index
                    self.recs.setdefault(r.group, []).append(r)
            self.loaded.add(key)

    # ---- choosing ----------------------------------------------------------------------------------------------------
    def _now(self) -> dt.datetime:
        return dt.datetime.fromtimestamp(self.clock())

    def _picks(self, g: Group) -> list[Rec]:
        now = self._now()
        period = int(self.clock() // PERIOD)
        stamp = f"{g.key}:{now:%Y-%m-%d}:{period}:{len(self.bad)}"
        old = self.picks.get(g.key)
        if old and old[0] == stamp:
            return old[1]
        recs = self.recs.get(g.key) or []
        taxa = {lb: t for d in g.datasets for lb, t in self.taxa.get(d, {}).items()}
        # The window's middle is the middle of this period, so the set fits the whole two hours.
        mid = dt.datetime.fromtimestamp((period + 0.5) * PERIOD)
        picked = choose(recs, taxa, g.n + SPARES, mid.hour * 60 + mid.minute,
                        f"{g.key}:{now:%Y-%m-%d}:{period}", self.bad)
        # Keep the pictures already on the slots that are still good, so one failure does not reshuffle.
        if old and old[0].rsplit(":", 1)[0] == stamp.rsplit(":", 1)[0]:
            keep = [r for r in old[1] if r.key not in self.bad]
            picked = keep + [r for r in picked if r not in keep]
        self.picks[g.key] = (stamp, picked)
        return picked

    def _prune(self):
        if time.time() - self.pruned < 3600:
            return
        self.pruned = time.time()
        cutoff = time.time() - IMG_KEEP
        for p in IMG.glob("*.jpg"):
            try:
                if p.stat().st_mtime < cutoff:
                    p.unlink()
            except OSError:
                pass

    async def _image(self, f: Fetcher, r: Rec) -> Image.Image:
        """The picture, from the shrunk copy when there is one (the originals are 1 to 6 MB)."""
        p = IMG / f"{_short(r.key)}.jpg"
        if p.exists():
            p.touch()
            return Image.open(p).convert("RGB")
        url = f"{DS[r.ds].images}/{r.file}"
        resp = await f.http.get(url, headers={"User-Agent": UA}, timeout=60, follow_redirects=True)
        resp.raise_for_status()
        im = Image.open(io.BytesIO(resp.content))
        im.load()
        im = im.convert("RGB")
        im.thumbnail((1000, 1000), Image.LANCZOS)
        im.save(p, quality=92)
        return im

    async def _recent_lookup(self, f: Fetcher):
        """Ask iNaturalist again when the last answer is older than RECENT_EVERY (one request a second)."""
        async with self.recent_lock:
            now = self.clock()
            if self.recent_at and now - self.recent_at < RECENT_EVERY:
                return
            got, ok = [], 0
            for params in inat_queries(now):
                try:
                    r = await f.http.get(INAT, params=params, headers={"User-Agent": UA}, timeout=30)
                    r.raise_for_status()
                    got += [o for x in r.json().get("results") or [] if (o := parse_obs(x, now))]
                    ok += 1
                except Exception as exc:
                    picrelay.log.info("iNaturalist: %s", exc)
                await asyncio.sleep(1.0)
            if ok:
                self.recent, self.recent_at = got, now
                chosen = [o.id for o in choose_recent(got, RECENT_N, now, self.recent_bad)]
                self.recent_slots = keep_places(self.recent_slots, chosen)
                if chosen:
                    fresh = min(now - o.unix for o in got if o.id in chosen)
                    picrelay.log.info("RECENT: %d observations, %d chosen, the freshest %.1f h old",
                                      len({o.id for o in got}), len(chosen), fresh / 3600)
            else:
                self.recent_at = now - RECENT_EVERY + 300    # all failed: try again in five minutes

    async def _recent_fetch(self, f: Fetcher, k: int):
        await self._recent_lookup(f)
        for _ in range(4):
            if k >= len(self.recent_slots):
                return None
            oid = self.recent_slots[k]
            o = next((x for x in self.recent if x.id == oid), None)
            if o is None:
                return None
            try:
                im = await self._inat_image(f, o)
                ok, colour = look_ok(im)
            except Exception as exc:
                picrelay.log.info("iNaturalist photo %d: %s", o.photo_id, exc)
                ok, colour = False, True
            if ok:
                return self._recent_shot(im, o, colour)
            self.recent_bad.add(o.id)   # choose again without it; the other slots keep theirs
            chosen = [x.id for x in choose_recent(self.recent, RECENT_N, self.clock(), self.recent_bad)]
            self.recent_slots = keep_places(self.recent_slots, chosen)
        return None

    async def _inat_image(self, f: Fetcher, o: Obs) -> Image.Image:
        p = IMG / f"inat_{o.photo_id}.jpg"
        if p.exists():
            p.touch()
            return Image.open(p).convert("RGB")
        resp = await f.http.get(o.photo_url, headers={"User-Agent": UA}, timeout=60, follow_redirects=True)
        resp.raise_for_status()
        im = Image.open(io.BytesIO(resp.content))
        im.load()
        im = im.convert("RGB")
        im.thumbnail((1000, 1000), Image.LANCZOS)
        im.save(p, quality=92)
        return im

    def _recent_shot(self, im: Image.Image, o: Obs, colour: bool) -> Shot:
        common = o.common.upper()
        subs = []
        if o.scientific.lower() != o.common.lower():
            subs.append(o.scientific.upper())
        if o.place:
            subs.append(o.place.upper())
        subs.append(inat_when(o))
        if not colour:
            subs.append("INFRARED")
        body = (f"A camera-trap picture posted to iNaturalist by {o.user or 'an observer'}. RECENT shows the freshest "
                "ones, from Maine and New England first and from further away when there are too few.")
        credit = f"{o.attribution or ('(c) ' + o.user + ', ' + o.licence)}, via iNaturalist"
        return Shot(im, f"inat:{o.id}:{o.photo_id}", common, o.place, taken=o.unix, style="A", title=common,
                    subs=subs, body=body, credit=credit, age_line=True, max_crop=0.2)

    async def fetch(self, f: Fetcher, i: int):
        gi = GROUP_OF[i]
        g, k = GROUPS[gi], i - FIRST[gi]
        if g.key == "recent":
            self._prune()
            return await self._recent_fetch(f, k)
        for key in g.datasets:
            await self._dataset(f, key)
        self._prune()
        for _ in range(SPARES + 2):
            picked = self._picks(g)
            if k >= len(picked):
                return None
            r = picked[k]
            try:
                im = await self._image(f, r)
            except Exception as exc:
                picrelay.log.info("%s: %s", r.file, exc)
                self.bad.add(r.key)
                continue
            ok, colour = look_ok(im, r.when.hour)
            if not ok:
                self.bad.add(r.key)
                continue
            self.colour[r.key] = colour
            return self._shot(im, r, colour)
        return None

    def _shot(self, im: Image.Image, r: Rec, colour: bool) -> Shot:
        ds = DS[r.ds]
        t = self.taxa[r.ds].get(r.label) or Taxon(r.label, "", "")
        common = (t.common or r.label).upper()
        region, credit = ds.region, ds.credit
        if r.ds == "ammonitor":
            _, region, credit = AMM_SUBSETS[r.sub]
        when = r.when
        subs = []
        if t.scientific and t.scientific.lower() != common.lower():
            subs.append(t.scientific.upper())
        subs.append(region)
        subs.append(f"{when:%b} {when.day} {when.year}, {clock12(when)}".upper())
        night = not colour
        if night or when.hour >= 19 or when.hour < 6:
            phase, lit = moon(when)
            subs.append(f"{'INFRARED, ' if night else ''}MOON {lit}% LIT")
        body = (ds.about + " The time is the camera's own clock. Pictures are picked to match the time of day "
                "here, so night brings infrared shots.")
        credit_line = f"{credit}, VIA LILA BC. {ds.licence}"
        return Shot(im, r.key, common, clock12(when), taken=int(when.replace(tzinfo=dt.timezone.utc).timestamp()),
                    style="P", title=common, subs=subs, body=body, credit=credit_line, age_line=False,
                    max_crop=0.2, crop=zoom_crop(r.box, im.size))


def main():
    picrelay.run_main(TrailCam())


if __name__ == "__main__":
    main()
