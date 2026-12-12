"""Writes firmware/dio_nightsky_stars.h for the Diorama night sky: the stars of the Yale Bright Star Catalogue,
5th revised edition (Hoffleit and Warren 1991, VizieR V/50), down to magnitude 4.5 and as far south as Portland, Maine
ever sees them, plus stick-figure lines for the constellations seen from there.

  uv run python tools/nightsky_catalog.py
The catalogue query is cached in logs/nightsky_bsc5.tsv.
"""
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CACHE = ROOT / "logs" / "nightsky_bsc5.tsv"
OUT = ROOT / "firmware" / "dio_nightsky_stars.h"
URL = ("https://vizier.cfa.harvard.edu/viz-bin/asu-tsv?-source=V/50/catalog&-out=HR&-out=Name&-out=_RA&-out=_DE"
       "&-out=Vmag&-out=B-V&Vmag=%3C4.6&-out.max=3000&-oc.form=d")
MAG, DEC_MIN = 4.5, -47.0

# Stick figures, Bayer letters joined by '-' within the constellation; a star of another constellation is 'Bet.Tau'.
FIGURES = {
    "Ori": "Lam-Alp-Zet-Eps-Del-Gam-Lam; Alp-Gam; Zet-Kap; Del-Bet; Gam-Pi 3",
    "UMa": "Alp-Bet-Gam-Del-Alp; Del-Eps-Zet-Eta; Gam-Chi-Nu; Chi-Psi-Mu-Lam; Bet-Ups-Omi; Alp-Ups",
    "UMi": "Alp-Del-Eps-Zet-Bet-Gam-Eta-Zet",
    "Cas": "Eps-Del-Gam-Alp-Bet",
    "Cep": "Alp-Bet-Gam-Iot-Zet-Alp; Iot-Bet",
    "Cyg": "Alp-Gam-Eta-Bet; Del-Gam-Eps-Zet",
    "Lyr": "Alp-Eps; Alp-Zet-Bet-Gam-Del-Zet",
    "Aql": "Gam-Alp-Bet; Alp-Del-Lam; Del-Zet; Del-The",
    "Peg": "Alp-Bet-Alp.And-Gam-Alp; Alp-Xi-Zet-The-Eps; Bet-Mu-Lam; Bet-Eta",
    "And": "Alp-Del-Bet-Gam; Bet-Mu-Nu",
    "Per": "Gam-Alp-Del-Eps-Xi-Zet; Alp-Bet-Rho; Del-Nu; Eps-Omi",
    "Aur": "Alp-Bet-The-Bet.Tau-Iot-Eps-Alp; Eps-Zet-Eta",
    "Tau": "Bet-Eps-Del-Gam-The 2-Alp-Zet; Gam-Lam-Omi",
    "Gem": "Alp-Tau-Eps-Mu-Eta; Bet-Kap; Bet-Ups-Del-Zet-Gam; Tau-Ups; Del-Lam",
    "CMa": "Bet-Alp-Del-Eta; Del-Eps; Alp-Iot",
    "CMi": "Alp-Bet",
    "Leo": "Eps-Mu-Zet-Gam-Eta-Alp-The-Bet-Del-Gam; Del-The",
    "Vir": "Alp-Gam-Del-Eps; Gam-Eta-Bet; Alp-Zet-Del",
    "Boo": "Alp-Eps-Del-Bet-Gam-Rho-Alp; Alp-Eta; Alp-Zet",
    "CrB": "The-Bet-Alp-Gam-Del-Eps",
    "Her": "Eps-Zet-Eta-Pi -Eps; Zet-Bet; Eta-Sig; Pi -Rho; Eps-Del-Alp; Pi -The",
    "Sco": "Bet-Del-Pi ; Del-Sig-Alp-Tau-Eps-Mu -Zet-Eta-The-Iot-Kap-Lam",
    "Sgr": "Gam-Del-Eps-Zet-Phi-Lam-Del; Phi-Sig-Tau-Zet; Lam-Mu ",
    "Ari": "Alp-Bet-Gam",
    "Tri": "Alp-Bet-Gam-Alp",
    "Del": "Alp-Bet-Del-Gam-Alp; Bet-Eps",
    "Dra": "Bet-Gam-Xi-Nu-Bet; Xi-Del-Eps; Del-Zet-Eta-The-Iot-Alp-Kap-Lam",
    "Crv": "Gam-Del-Bet-Eps-Gam; Eps-Alp",
    "Hya": "Del-Sig-Eta-Eps-Del; Eps-Zet-The-Iot-Alp-Ups; Alp-Lam",
    "Oph": "Alp-Kap-Del-Eps-Zet-Eta-Bet-Alp",
    "Cet": "Alp-Gam-Del-Omi; Alp-Lam; Del-Zet; Zet-Tau-Bet-Iot; Zet-The-Eta-Bet",
    "Lep": "Alp-Bet-Eps-Mu -Alp; Alp-Zet; Alp-Gam-Del-Bet",
    "Cap": "Alp-Bet-Psi-Ome-Zet-Del-Gam-Alp; Bet-The-Iot-Gam",
    "Aqr": "Bet-Alp-Gam-Zet-Eta; Alp-The-Lam-Del; Bet-Eps",
    "Lib": "Alp-Bet-Gam-Sig-Alp",
    "Ser": "Bet-Gam-Kap; Bet-Del-Alp-Eps-Mu ; Alp-Bet",
    "Col": "Alp-Bet-Del; Alp-Eps",
    "Pup": "Zet-Pi ; Zet-Rho-Xi",
    "PsA": "Alp-Eps",
    "Psc": "Gam-Iot-The-Gam; Iot-Ome-Del-Eps-Zet-Nu-Alp; Alp-Omi-Eta",
}
GREEK = {"Alp", "Bet", "Gam", "Del", "Eps", "Zet", "Eta", "The", "Iot", "Kap", "Lam", "Mu", "Nu", "Xi", "Omi",
         "Pi", "Rho", "Sig", "Tau", "Ups", "Phi", "Chi", "Psi", "Ome"}


def fetch() -> str:
    if CACHE.exists():
        return CACHE.read_text(encoding="utf-8")
    req = urllib.request.Request(URL, headers={"User-Agent": "sensecap-diorama/0.1"})
    txt = urllib.request.urlopen(req, timeout=60).read().decode("utf-8")
    CACHE.parent.mkdir(parents=True, exist_ok=True)
    CACHE.write_text(txt, encoding="utf-8")
    return txt


def main():
    stars = []
    for line in fetch().splitlines():
        f = line.split("\t")
        if len(f) < 6 or not f[0].strip().isdigit() or not f[4].strip():
            continue
        name = f[1].ljust(10)
        mag, dec = float(f[4]), float(f[3])
        if mag > MAG or dec < DEC_MIN:
            continue
        bv = float(f[5]) if f[5].strip() else 0.0
        bayer, sup, con = name[3:6].strip(), name[6].strip(), name[7:10].strip()
        stars.append({"ra": float(f[2]), "dec": dec, "mag": mag, "bv": bv, "bayer": bayer, "sup": sup, "con": con})
    stars.sort(key=lambda s: s["mag"])  # brightest first
    index = {}
    for i, s in enumerate(stars):
        if s["bayer"] in GREEK:
            for key in ((s["bayer"] + s["sup"], s["con"]), (s["bayer"], s["con"])):
                index.setdefault(key, i)  # the brightest of a letter if no superscript is given
    lines, missing = [], []
    for con, spec in FIGURES.items():
        for chain in spec.split(";"):
            names = [n.strip() for n in chain.replace("", "").split("-")]
            ids = []
            for n in names:
                if not n:
                    continue
                c = con
                if "." in n:
                    n, c = n.split(".")
                n = n.replace(" ", "")
                ids.append(index.get((n, c)))
                if ids[-1] is None:
                    missing.append(f"{n} {c}")
            for a, b in zip(ids, ids[1:]):
                if a is not None and b is not None and a != b and (a, b) not in lines and (b, a) not in lines:
                    lines.append((a, b))
    out = ["// Generated by companion/tools/nightsky_catalog.py: do not edit by hand.",
           "// Yale Bright Star Catalogue, 5th revised ed. (Hoffleit & Warren 1991), via VizieR (CDS), V/50:",
           f"// {len(stars)} stars to magnitude {MAG}, declination above {DEC_MIN:g}; J2000 positions.",
           "#pragma once", "", "namespace diorama {", "namespace nightsky {",
           "struct Star { float ra, dec; int8_t mag10, bv10; };  // degrees; magnitude and B-V in tenths",
           f"static const int NSTAR = {len(stars)}, NLINE = {len(lines)};",
           "static const Star STARS[NSTAR] = {"]
    row = []
    for s in stars:
        row.append(f"{{{s['ra']:.3f}f,{s['dec']:.3f}f,{round(s['mag'] * 10)},{max(-5, min(20, round(s['bv'] * 10)))}}}")
        if len(row) == 6:
            out.append("    " + ", ".join(row) + ",")
            row = []
    if row:
        out.append("    " + ", ".join(row) + ",")
    out.append("};")
    out.append("static const uint16_t LINES[NLINE][2] = {")
    for k in range(0, len(lines), 10):
        out.append("    " + ", ".join(f"{{{a},{b}}}" for a, b in lines[k:k + 10]) + ",")
    out += ["};", "}  // namespace nightsky", "}  // namespace diorama", ""]
    OUT.write_text("\n".join(out), encoding="utf-8")
    print(f"{len(stars)} stars, {len(lines)} lines -> {OUT}")
    if missing:
        print("not in the catalogue at this magnitude:", ", ".join(sorted(set(missing))))


if __name__ == "__main__":
    main()
