"""Grows the seed patterns for the Lenia Creatures firmware (firmware/lenia_seeds.h).

The species parameters (R, T, kernel peaks b, growth centre m and width s) are copied from Bert Wang-Chak Chan's
Lenia repository (github.com/Chakazul/Lenia, Python/animals.json). The seed patterns are not copied: for each species
this script drops random blobs on a 128 x 128 torus, runs Lenia as Chan's LeniaND.py does for kn = 1, gn = 1 (polynomial
"quad4" kernel core and growth, dt = 1/T) and keeps the first trial that settles into one compact creature of steady mass. That creature, cropped and
stored as bytes, is the seed. Orbium also gets the pattern from Chan's Lenia tutorial as its first trial.

    uv run python tools/lenia_seeds.py [--only NAME,...] [--trials 40] [--check]

--check only runs the stored seeds again and prints mass and speed.
"""
import argparse
import re
import sys
from fractions import Fraction
from pathlib import Path

import numpy as np
from scipy import ndimage

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sensecap import FIRMWARE  # noqa: E402

OUT = FIRMWARE / "lenia_seeds.h"

# name, code, R, T, b, m, s  (animals.json)
SPECIES = [
    ("ORBIUM", "O2u", 13, 10, "1", 0.15, 0.015, "Orbium unicaudatus"),
    ("SCUTIUM", "S1s", 13, 10, "1", 0.29, 0.045, "Scutium solidus"),
    ("GYRORBIUM", "OG2g", 13, 10, "1", 0.156, 0.0224, "Gyrorbium gyrans"),
    ("SYNORBIUM", "O4s", 13, 10, "1", 0.122, 0.0106, "Synorbium solidus"),
    ("DISCUTIUM", "S2s", 13, 10, "1", 0.356, 0.063, "Discutium solidus"),
    ("TRISCUTIUM", "S3s", 13, 10, "1", 0.4, 0.0797, "Triscutium solidus"),
    ("HYDROGEMINIUM", "3GH2n", 18, 10, "1/2,1,2/3", 0.26, 0.036, "Hydrogeminium natans"),
    ("PYROSCUTIUM", "2PSam", 13, 10, "5/12,1,1/2", 0.304, 0.046, "Pyroscutium ambiguus serratus"),
    ("PARAPTERA", "2P4as", 10, 10, "1/2,1", 0.34, 0.059, "Paraptera serratus arcus saliens"),
    ("HELICIUM", "2H3v", 10, 10, "1/2,1", 0.29, 0.047, "Helicium serratus velox"),
    ("GYROGEMINIUM", "2GG2g", 18, 10, "3/4,1", 0.32, 0.05, "Gyrogeminium gyrans"),
    ("AEROGEMINIUM", "2GA2v", 18, 10, "1,11/12", 0.32, 0.051, "Aerogeminium volitans"),
    ("GYROPTERON", "2PG1v", 10, 10, "1/2,1", 0.24, 0.037, "Gyropteron serratus velox"),
    ("HELICIUM", "2H3t", 10, 10, "1/2,1", 0.26, 0.039, "Helicium serratus turbulentus"),
]

# Species whose random soups (see lenia.h soup_start) condense into creatures now and then, checked on the PC.
SOUP = {"ORBIUM", "SYNORBIUM"}

# Orbium from Chan's Lenia tutorial (the same creature as O2u in animals.json).
ORBIUM = [
    [0, 0, 0, 0, 0, 0, 0.1, 0.14, 0.1, 0, 0, 0.03, 0.03, 0, 0, 0.3, 0, 0, 0, 0],
    [0, 0, 0, 0, 0, 0.08, 0.24, 0.3, 0.3, 0.18, 0.14, 0.15, 0.16, 0.15, 0.09, 0.2, 0, 0, 0, 0],
    [0, 0, 0, 0, 0, 0.15, 0.34, 0.44, 0.46, 0.38, 0.18, 0.14, 0.11, 0.13, 0.19, 0.18, 0.45, 0, 0, 0],
    [0, 0, 0, 0, 0.06, 0.13, 0.39, 0.5, 0.5, 0.37, 0.06, 0, 0, 0, 0.02, 0.16, 0.68, 0, 0, 0],
    [0, 0, 0, 0.11, 0.17, 0.17, 0.33, 0.4, 0.38, 0.28, 0.14, 0, 0, 0, 0, 0, 0.18, 0.42, 0, 0],
    [0, 0, 0.09, 0.18, 0.13, 0.06, 0.08, 0.26, 0.32, 0.32, 0.27, 0, 0, 0, 0, 0, 0, 0.82, 0, 0],
    [0.27, 0, 0.16, 0.12, 0, 0, 0, 0.25, 0.38, 0.44, 0.45, 0.34, 0, 0, 0, 0, 0, 0.22, 0.17, 0],
    [0, 0.07, 0.2, 0.02, 0, 0, 0, 0.31, 0.48, 0.57, 0.6, 0.57, 0, 0, 0, 0, 0, 0, 0.49, 0],
    [0, 0.59, 0.19, 0, 0, 0, 0, 0.2, 0.57, 0.69, 0.76, 0.76, 0.49, 0, 0, 0, 0, 0, 0.36, 0],
    [0, 0.58, 0.19, 0, 0, 0, 0, 0, 0.67, 0.83, 0.9, 0.92, 0.87, 0.12, 0, 0, 0, 0, 0.22, 0.07],
    [0, 0, 0.46, 0, 0, 0, 0, 0, 0.7, 0.93, 1, 1, 1, 0.61, 0, 0, 0, 0, 0.18, 0.11],
    [0, 0, 0.82, 0, 0, 0, 0, 0, 0.47, 1, 1, 0.98, 1, 0.96, 0.27, 0, 0, 0, 0.19, 0.1],
    [0, 0, 0.46, 0, 0, 0, 0, 0, 0.25, 1, 1, 0.84, 0.92, 0.97, 0.54, 0.14, 0.04, 0.1, 0.21, 0.05],
    [0, 0, 0, 0.4, 0, 0, 0, 0, 0.09, 0.8, 1, 0.82, 0.8, 0.85, 0.63, 0.31, 0.18, 0.19, 0.2, 0.01],
    [0, 0, 0, 0.36, 0.1, 0, 0, 0, 0.05, 0.54, 0.86, 0.79, 0.74, 0.72, 0.6, 0.39, 0.28, 0.24, 0.13, 0],
    [0, 0, 0, 0.01, 0.3, 0.07, 0, 0, 0.08, 0.36, 0.64, 0.7, 0.64, 0.6, 0.51, 0.39, 0.29, 0.19, 0.04, 0],
    [0, 0, 0, 0, 0.1, 0.24, 0.14, 0.1, 0.15, 0.29, 0.45, 0.53, 0.52, 0.46, 0.4, 0.31, 0.21, 0.08, 0, 0],
    [0, 0, 0, 0, 0, 0.08, 0.21, 0.21, 0.22, 0.29, 0.36, 0.39, 0.37, 0.33, 0.26, 0.18, 0.09, 0, 0, 0],
    [0, 0, 0, 0, 0, 0, 0.03, 0.13, 0.19, 0.22, 0.24, 0.24, 0.23, 0.18, 0.13, 0.05, 0, 0, 0, 0],
    [0, 0, 0, 0, 0, 0, 0, 0, 0.02, 0.06, 0.08, 0.09, 0.07, 0.05, 0.01, 0, 0, 0, 0, 0],
]

N = 128


def peaks(b: str) -> list[float]:
    return [float(Fraction(x)) for x in b.split(",")]


def kernel_fft(R: int, b: list[float], n: int = N) -> np.ndarray:
    y, x = np.ogrid[-n // 2:n // 2, -n // 2:n // 2]
    D = np.sqrt(x * x + y * y) / R * len(b)
    idx = np.minimum(D.astype(int), len(b) - 1)
    r = D % 1
    core = (4 * r * (1 - r)) ** 4  # kn = 1: Chan's polynomial core "quad4"
    K = (D < len(b)) * np.array(b)[idx] * core
    K /= K.sum()
    return np.fft.fft2(np.fft.ifftshift(K))


def step(A, Kf, T, m, s):
    U = np.real(np.fft.ifft2(np.fft.fft2(A) * Kf))
    G = 2 * np.maximum(0, 1 - (U - m) ** 2 / (9 * s * s)) ** 4 - 1  # gn = 1: polynomial growth "quad4"
    return np.clip(A + G / T, 0, 1)


def centroid(A):
    """Torus-aware centre of mass (circular mean on each axis)."""
    n = A.shape[0]
    t = 2 * np.pi * np.arange(n) / n
    out = []
    for w in (A.sum(axis=0), A.sum(axis=1)):  # x, then y
        c = np.angle((w * np.exp(1j * t)).sum()) % (2 * np.pi)
        out.append(c * n / (2 * np.pi))
    return np.array(out)


def run(A, sp, steps):
    _, _, R, T, b, m, s, _ = sp
    Kf = kernel_fft(R, peaks(b), A.shape[0])
    masses, cents = [], []
    for i in range(steps):
        A = step(A, Kf, T, m, s)
        if i % 10 == 0:
            masses.append(A.sum())
            cents.append(centroid(A))
        if A.sum() < 1 or A.sum() > 0.5 * A.size:
            break
    return A, np.array(masses), np.array(cents)


def judge(A, masses, sp, steps):
    if len(masses) < steps // 10:
        return None
    tail = masses[-30:]
    if tail.mean() < 5 or tail.std() / tail.mean() > 0.06:
        return None
    lab, n = ndimage.label(A > 0.05)
    # merge labels across the torus seam
    if n > 1:
        for i in range(A.shape[0]):
            for a, c in ((lab[i, 0], lab[i, -1]), (lab[0, i], lab[-1, i])):
                if a and c and a != c:
                    lab[lab == c] = a
    sizes = np.bincount(lab.ravel())[1:]
    if (sizes >= 0.1 * sizes.max()).sum() != 1:
        return None
    return True


def crop(A, pad=3):
    n = A.shape[0]
    c = centroid(A)
    A = np.roll(A, (n // 2 - int(round(c[1])), n // 2 - int(round(c[0]))), axis=(0, 1))
    ys, xs = np.nonzero(A > 0.01)
    y0, y1, x0, x1 = ys.min() - pad, ys.max() + pad + 1, xs.min() - pad, xs.max() + pad + 1
    return A[max(0, y0):y1, max(0, x0):x1]


def place(P, n=N):
    A = np.zeros((n, n))
    h, w = P.shape
    A[(n - h) // 2:(n - h) // 2 + h, (n - w) // 2:(n - w) // 2 + w] = P
    return A


def speed(cents):
    d = np.diff(cents[-31:], axis=0)
    d = (d + N / 2) % N - N / 2
    return np.hypot(d[:, 0], d[:, 1]).sum() / (30 * 10)


def zoom(P, f):
    return np.clip(ndimage.zoom(P, f, order=1), 0, 1)


def seeds(sp, count, rng):
    """Starting patterns: lopsided random discs, random rectangles, and Chan's Orbium rescaled to the species'
    R and brightened (denser species need more mass to start)."""
    R = sp[2]
    orb = np.array(ORBIUM, float)
    out = [orb] if sp[0] == "ORBIUM" else []
    while len(out) < count:
        kind = len(out) % 3
        if kind == 0:
            r = int(R * rng.uniform(0.6, 1.6))
            y, x = np.ogrid[-r:r, -r:r]
            ang = rng.uniform(0, 2 * np.pi)
            grad = np.clip(0.5 + rng.uniform(0, 0.8) * (x * np.cos(ang) + y * np.sin(ang)) / r, 0, 1)
            P = rng.random((2 * r, 2 * r)) * grad * rng.uniform(0.4, 1.2) * ((x * x + y * y) < r * r)
        elif kind == 1:
            P = np.rot90(zoom(orb, R / 13 * rng.uniform(0.8, 1.8)) * rng.uniform(1.0, 2.5), len(out) // 3 % 4)
        else:
            r = int(R * rng.uniform(0.8, 2.0))
            P = rng.random((r, int(r * rng.uniform(0.5, 1.5)))) * rng.uniform(0.5, 1.0)
        out.append(np.clip(P, 0, 1))
    return out


def search(sp, trials, rng, n=96, steps=3000):
    """Runs a batch of seeds side by side and keeps the best survivor: one compact creature of steady mass, a
    moving one before a still one, and not a saturated solid blob. The pick must then hold for 2000 more steps on
    the 128 x 128 torus."""
    name, _, R, T, b, m, s, _ = sp
    Kf = kernel_fft(R, peaks(b), n)
    P = seeds(sp, trials, rng)
    A = np.zeros((len(P), n, n))
    for k, p in enumerate(P):
        p = p[:n, :n]
        h, w = p.shape
        A[k, (n - h) // 2:(n - h) // 2 + h, (n - w) // 2:(n - w) // 2 + w] = p
    hist, cents = [], []
    for i in range(steps):
        U = np.real(np.fft.ifft2(np.fft.fft2(A) * Kf))
        G = 2 * np.maximum(0, 1 - (U - m) ** 2 / (9 * s * s)) ** 4 - 1
        A = np.clip(A + G / T, 0, 1)
        if i % 10 == 0:
            hist.append(A.sum(axis=(1, 2)))
        if i >= steps - 510 and i % 10 == 0:
            cents.append([centroid(a) for a in A])
    hist, cents = np.array(hist), np.array(cents)
    cands = []
    for k in range(len(P)):
        t = hist[-50:, k]
        if t.mean() < 10 or t.max() > 0.4 * n * n or t.std() / t.mean() > 0.06:
            continue
        lab, _ = ndimage.label(A[k] > 0.05)
        sizes = np.bincount(lab.ravel())[1:]
        if not len(sizes) or (sizes >= 0.1 * sizes.max()).sum() != 1:
            continue
        d = np.diff(cents[:, k], axis=0)
        d = (d + n / 2) % n - n / 2
        v = np.hypot(d[:, 0], d[:, 1]).mean() / 10
        sat = (A[k] > 0.95).sum() / max(1, (A[k] > 0.05).sum())
        if sat > 0.85:
            continue
        cands.append((v > 0.02, -sat if v <= 0.02 else v, k))
    for mover, _, k in sorted(cands, reverse=True):
        C = crop(A[k])
        B, masses2, cents2 = run(place(C), sp, 2000)
        if judge(B, masses2, sp, 2000):
            C, v = crop(B), speed(cents2)
            print(f"  {name}: seed {k} ok, {C.shape}, mass {masses2[-1]:.1f}, speed {v:.3f} cells/step")
            return C, masses2[-1], v
    print(f"  {name}: nothing kept ({len(cands)} candidates)")
    return None


def write(found):
    lines = ["// Generated by companion/tools/lenia_seeds.py: do not edit.",
             "// Species parameters from Bert Wang-Chak Chan's Lenia (github.com/Chakazul/Lenia, Python/animals.json).",
             "// Seeds grown on the PC from those parameters (see the script); cell values 0..255.",
             "#pragma once", "#include <cstdint>", "namespace lenia {",
             "struct Species {", "  const char *name, *code, *latin;", "  uint8_t R, T;", "  float b[3];", "  uint8_t nb;",
             "  float m, s;", "  uint8_t w, h;", "  const char *cells;  // w*h bytes as hex", "  float mass, speed;  // of the settled creature: cells summed, cells per step",
             "  bool soup;          // used in SOUP mode", "};",
             "static const Species SPECIES[] = {"]
    for sp, (C, mass, spd) in found:
        name, code, R, T, b, m, s, latin = sp
        pk = peaks(b)
        q = np.clip(np.round(C * 255), 0, 255).astype(int)
        hx = "".join(f"{v:02x}" for v in q.ravel())
        chunks = [hx[i:i + 100] for i in range(0, len(hx), 100)]
        body = "\n     ".join(f'"{c}"' for c in chunks)
        bs = ", ".join(f"{v:.6f}f" for v in pk + [0] * (3 - len(pk)))
        soup = "true" if name in SOUP else "false"
        lines.append(f'    {{"{name}", "{code}", "{latin}", {R}, {T}, {{{bs}}}, {len(pk)}, {m}f, {s}f, {C.shape[1]}, '
                     f'{C.shape[0]},\n     {body},\n     {mass:.1f}f, {spd:.4f}f, {soup}}},')
    lines += ["};", "static const int NSPECIES = sizeof(SPECIES) / sizeof(SPECIES[0]);", "}  // namespace lenia", ""]
    OUT.write_text("\n".join(lines), encoding="utf-8")
    print("wrote", OUT)


def stored():
    txt = OUT.read_text(encoding="utf-8")
    out = []
    for m in re.finditer(r'\{"([^"]+)", "([^"]+)", "([^"]+)", (\d+), (\d+), \{([^}]*)\}, (\d), ([\d.]+)f, ([\d.]+)f, (\d+), '
                         r'(\d+),\s*((?:"[0-9a-f]*"\s*)+),', txt):
        hx = "".join(re.findall(r'"([0-9a-f]*)"', m[12]))
        w, h = int(m[10]), int(m[11])
        C = np.array([int(hx[i:i + 2], 16) for i in range(0, len(hx), 2)], float).reshape(h, w) / 255
        nb = int(m[7])
        b = ",".join(str(float(v.rstrip("f"))) for v in m[6].split(",")[:nb])
        out.append(((m[1], m[2], int(m[4]), int(m[5]), b, float(m[8]), float(m[9]), m[3]), C))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="", help="names or codes to search again")
    ap.add_argument("--trials", type=int, default=48)
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args()
    if a.check:
        for sp, C in stored():
            A, masses, cents = run(place(C), sp, 3000)
            print(f"{sp[0]:14s} alive {judge(A, masses, sp, 3000)} mass {masses[-1]:.1f} speed {speed(cents):.3f}")
        return
    only = set(a.only.split(",")) - {""}
    rng = np.random.default_rng(7)
    prev = {sp[1]: (sp, C) for sp, C in stored()} if OUT.exists() else {}  # by code
    found = []
    for sp in SPECIES:
        if only and sp[0] not in only and sp[1] not in only:
            if sp[1] in prev:
                C = prev[sp[1]][1]
                A, masses, cents = run(place(C), sp, 600)
                found.append((sp, (C, masses[-1], speed(cents))))
            continue
        print(sp[0])
        r = search(sp, a.trials, rng)
        if r is None and sp[1] in prev:  # keep the stored one
            C = prev[sp[1]][1]
            A, masses, cents = run(place(C), sp, 600)
            r = (C, masses[-1], speed(cents))
        if r:
            found.append((sp, r))
    write(found)


if __name__ == "__main__":
    main()
