"""Rebuild the compact on-device archive from Retrosheet's published seasonal play files."""

import csv
import io
import json
import random
import tempfile
import unicodedata
import zipfile
from collections import defaultdict
from pathlib import Path

import httpx

ROOT = Path(__file__).resolve().parents[2]
CACHE = Path(tempfile.gettempdir()) / "sensecap-ballpark-source"
YEARS = (1956, 1975, 1986, 2004, 2016, 2023)
# Priority is significant for plays carrying multiple flags.
EVENTS = (
    ("tp", "Triple play"),
    ("gdp", "Double play"),
    ("othdp", "Double play"),
    ("hr", "Home run"),
    ("triple", "Triple"),
    ("double", "Double"),
    ("single", "Single"),
    ("sbh", "Stole home"),
    ("sb3", "Stole third"),
    ("sb2", "Stole second"),
    ("cs2", "Caught stealing"),
    ("cs3", "Caught stealing"),
    ("csh", "Caught stealing"),
    ("k_safe", "Dropped third strike"),
    ("k", "Strikeout"),
    ("iw", "Intentional walk"),
    ("walk", "Walk"),
    ("hbp", "Hit by pitch"),
    ("sh", "Sacrifice bunt"),
    ("sf", "Sacrifice fly"),
    ("roe", "Reached on error"),
    ("fc", "Fielder's choice"),
    ("wp", "Wild pitch"),
    ("pb", "Passed ball"),
    ("bk", "Balk"),
    ("pko1", "Pickoff"),
    ("pko2", "Pickoff"),
    ("pko3", "Pickoff"),
    ("ground", "Ground ball"),
    ("line", "Line drive"),
    ("fly", "Fly ball"),
    ("xi", "Interference"),
    ("othout", "Out"),
)
LABELS = ["Play", *dict.fromkeys(label for _, label in EVENTS)]


def fetch(name, url):
    CACHE.mkdir(exist_ok=True)
    path = CACHE / name
    if not path.exists():
        response = httpx.get(url, timeout=90, follow_redirects=True)
        response.raise_for_status()
        temp = path.with_suffix(".tmp")
        temp.write_bytes(response.content)
        temp.replace(path)
    return path


def extract_season(year):
    path = fetch(f"{year}.zip", f"https://www.retrosheet.org/downloads/plays/{year}plays.zip")
    # ZIP members are streamed twice. Select IDs first to avoid retaining a whole season.
    with zipfile.ZipFile(path) as archive:
        name = f"{year}plays.csv"
        with archive.open(name) as f:
            games = {row["gid"]: row["gametype"] for row in csv.DictReader(io.TextIOWrapper(f))}
        regular = sorted(k for k, t in games.items() if t == "regular")
        samples = random.Random(year).sample(regular, 7)
        chosen = set(samples) | {k for k, t in games.items() if t.lower() in ("ws", "worldseries")}
        if year == 2004:
            chosen.update(
                k for k, t in games.items() if t.lower() in ("lcs", "alcs") and k[:3] in ("BOS", "NYA")
            )
        if len(chosen) == len(samples):
            raise ValueError(f"No World Series rows in {year}: {set(games.values())}")
        selected = defaultdict(list)
        with archive.open(name) as f:
            for row in csv.DictReader(io.TextIOWrapper(f)):
                if row["gid"] in chosen:
                    selected[row["gid"]].append(row)
    return selected


def quoted(s):
    s = unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode()
    return json.dumps(s)


def number(r, k):
    return int(r[k] or 0)


def main():
    bio = fetch("biodata.zip", "https://www.retrosheet.org/downloads/biodata.zip")
    parks = fetch("parks.csv", "https://www.retrosheet.org/parkcode.txt")
    with zipfile.ZipFile(bio) as z, z.open("biofile0.csv") as f:
        names = {
            r["id"]: f"{r['usename'][:1]}. {r['lastname']}"
            for r in csv.DictReader(io.TextIOWrapper(f, encoding="utf-8-sig"))
        }
    with zipfile.ZipFile(bio) as z, z.open("teams0.csv") as f:
        teams = list(csv.DictReader(io.TextIOWrapper(f, encoding="utf-8-sig")))
    with parks.open(encoding="latin1") as f:
        venues = {r["PARKID"]: r["NAME"] for r in csv.DictReader(f)}
    players, plays, games = {}, [], []

    def player(key):
        if key not in players:
            players[key] = len(players)
        return players[key]

    for year in YEARS:
        for gid, rows in sorted(extract_season(year).items()):
            first = rows[0]
            away, home = (
                (first["batteam"], first["pitteam"])
                if first["top_bot"] == "0"
                else (first["pitteam"], first["batteam"])
            )
            start = len(plays)
            for r in rows:
                if r["event"] == "NP":
                    continue
                label = next((label for flag, label in EVENTS if number(r, flag) > 0), "Play")
                src = [r["batter"], *(r[f"br{i}_pre"] for i in (1, 2, 3))]
                dest = [r[f"br{i}_post"] for i in (1, 2, 3)]
                paths = 0
                for b, who in enumerate(src):
                    if not who:
                        continue
                    scored = r["run_b" if b == 0 else f"run{b}"]
                    destination = 4 if scored == who else dest.index(who) + 1 if who in dest else 0
                    paths |= destination << (b * 3)
                occ = sum((1 << (i - 1)) for i in (1, 2, 3) if r[f"br{i}_pre"])
                field = next((int(c) for c in r["loc"] if c in "123456789"), number(r, "firstf"))
                half = 2 * (number(r, "inning") - 1) + number(r, "top_bot")
                plays.append(
                    (
                        player(r["batter"]),
                        player(r["pitcher"]),
                        paths,
                        half,
                        occ,
                        number(r, "outs_post"),
                        number(r, "score_v"),
                        number(r, "score_h"),
                        number(r, "runs"),
                        LABELS.index(label),
                        field,
                    )
                )
            typ = {
                "ws": "World Series",
                "worldseries": "World Series",
                "alcs": "AL Championship",
                "lcs": "League Championship",
            }.get(first["gametype"].lower(), "Regular season")
            date = f"{gid[3:7]}-{gid[7:9]}-{gid[9:11]}"

            def team_name(code):
                return next(
                    (
                        r["city"] + " " + r["nickname"]
                        for r in teams
                        if r["team"] == code
                        and r["first_g"] <= gid[3:11]
                        and (not r["last_g"] or gid[3:11] <= r["last_g"])
                    ),
                    code,
                )

            games.append(
                (
                    date,
                    away,
                    home,
                    venues.get(first["site"], first["site"]),
                    typ,
                    team_name(away),
                    team_name(home),
                    start,
                    len(plays) - start,
                )
            )
    out = [
        "// Generated by companion/tools/ballpark_archive.py from Retrosheet. See docs/credits.md.",
        "#pragma once",
        "#include <cstdint>",
        "namespace ballpark_data {",
        "struct Play { uint16_t batter, pitcher, paths; uint8_t half, bases, outs, away, home, runs, event, fielder; };",
        "struct Game { const char *date, *away, *home, *park, *series, *visitors, *hosts; uint16_t start, count; };",
        "inline constexpr const char *labels[] = {" + ",".join(map(quoted, LABELS)) + "};",
        "inline constexpr const char *players[] = {",
    ]
    out.extend(quoted(names[k]) + "," for k in players)
    out.extend(["};", "inline constexpr Play plays[] = {"])
    out.extend("{" + ",".join(map(str, p)) + "}," for p in plays)
    out.extend(["};", "inline constexpr Game games[] = {"])
    out.extend("{" + ",".join([*map(quoted, g[:-2]), *map(str, g[-2:])]) + "}," for g in games)
    out.extend(["};", f"inline constexpr int count={len(games)};", "}  // namespace ballpark_data", ""])
    assert len(plays) < 65536 and max(map(max, (p[3:] for p in plays))) < 256
    (ROOT / "firmware/ballpark_data.h").write_text("\n".join(out), encoding="utf-8")
    print(f"{len(games)} complete games, {len(plays)} events, {len(players)} players")


if __name__ == "__main__":
    main()
