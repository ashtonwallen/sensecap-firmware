"""Draws on the PC roughly what fishing.h shows for a set of lines, for checking layouts (PNG)."""
import math

import numpy as np

from .pxpreview import Canvas, base_map, draw_base, rgb

MAP_H, CELL, NC = 420, 2, 6
GW, GH = 480 // CELL, MAP_H // CELL
CARD_Y, LEG_Y, LIST_Y, ROW_H = 330, MAP_H - 24, 52, 42
GEAR = [0x8A9BB0, 0xFF8A3D, 0xF2D24A, 0x4FC3F7, 0xE86AD8, 0x7BE37B, 0xC4CED8]
NAME = ["ALL GEAR", "TRAWLERS", "DREDGES", "LONGLINES", "POTS AND TRAPS", "NETS AND SEINES", "OTHER GEAR"]
SHORT = ["ALL", "TRAWL", "DREDGE", "LONGLINE", "POTS", "NETS", "OTHER"]
MAPC = [0x06101B, 0x1A2226, 0x4F7F78, 0x2F5870, 0x3A4B5E, 0x5A6C84, 0x232E2C]
TXT, DIM, FAINT, PANEL, RULE, BAR, STEP = 0xEEF2F6, 0x8A9BB0, 0x56687E, 0x0D1925, 0x233649, 0x1B2D40, 0xFFB547
SHADOW, RING, GROUND, LABEL = 0x02060A, 0xF4F7FA, 0x5F8FA8, 0x6E8096


def mix(a, b, t):
    ra, rb = np.array(rgb(a)), np.array(rgb(b))
    return tuple(int(x) for x in ra + (rb - ra) * t)


def decode(code, n):
    out, cnt = [], 0
    for ch in code:
        if ch.isdigit():
            cnt = cnt * 10 + int(ch)
            continue
        out += [0 if ch == "." else ord(ch) - 64] * (cnt or 1)
        cnt = 0
    return out[:n]


def render(lines, view, path, window=1, flt=0, vessel=-1, listing=False, spot=None):
    cv = Canvas()
    lvl = np.zeros((3, NC + 1, GH * GW), dtype=np.uint8)
    win, meta, ves, evs, grounds, vname = {}, {}, {}, {}, [], ""
    for ln in lines:
        f = ln.split("\t")
        if f[0] == "heat":
            w, c, row = int(f[1]), int(f[2]), int(f[3])
            vals = decode(f[4], (GH - row) * GW)
            lvl[w, c, row * GW:row * GW + len(vals)] = vals
        elif f[0] == "win":
            win[int(f[1])] = (f[2], f[3])
        elif f[0] == "meta":
            meta[(int(f[1]), int(f[2]))] = (f[3], f[4])
        elif f[0] == "ves":
            ves[int(f[1])] = [it.split("|") for it in f[2].split(";") if it]
        elif f[0] == "evs":
            evs[int(f[1])] = [tuple(map(int, it.split(","))) for it in f[2].split(";") if it]
        elif f[0] == "grounds" and int(f[1]) == view and f[2]:
            grounds = [(int(a), int(b), n) for a, b, n in (it.split(",", 2) for it in f[2].split(";"))]
        elif f[0] == "view" and int(f[1]) == view:
            vname = f[2]
    draw_base(cv, [ln for ln in lines if not ln.startswith("places")], view, MAP_H, MAPC)
    cls = base_map(lines, view, MAP_H)
    L = lvl[window]
    if flt:
        lv, cc = L[flt], np.full(GH * GW, flt)
    else:
        cc = np.argmax(L[1:], axis=0) + 1
        lv = np.max(L[1:], axis=0)
    lut = {(c, l): mix(MAPC[0], GEAR[c], 0.22 + 0.78 * l / 15) for c in range(NC + 1) for l in range(1, 16)}
    for k in np.flatnonzero(lv):
        j, i = divmod(int(k), GW)
        col = lut[(int(cc[k]), int(lv[k]))]
        for dy in range(CELL):
            for dx in range(CELL):
                y, x = j * CELL + dy, i * CELL + dx
                if cls[y, x] == 0:
                    cv.a[y, x] = col
    for x, y, n in grounds:
        w = cv.tw(n, 1)
        cv.text(x - w // 2 + 1, y - 2, n, SHADOW)
        cv.text(x - w // 2, y - 3, n, GROUND)
    from .pxpreview import places
    for x, y, side, hm, name in places(lines, view):
        cv.rect(x - 1, y - 1, 3, 3, TXT if hm else FAINT)
        w = cv.tw(name, 2)
        tx = x - 7 - w if side else x + 7
        cv.text(tx + 1, y - 6, name, SHADOW, 2)
        cv.text(tx, y - 7, name, TXT if hm else LABEL, 2)
    cv.darken(0, LEG_Y, 480, MAP_H - LEG_Y)
    for c in range(1, NC + 1):
        x = (c - 1) * 80
        on, dim = flt == c, flt and flt != c
        if on:
            cv.rect(x + 2, LEG_Y + 2, 76, 20, RULE)
        cv.rect(x + 8, LEG_Y + 8, 9, 9, mix(0, GEAR[c], 0.5) if dim else GEAR[c])
        cv.text(x + 22, LEG_Y + 9, SHORT[c], TXT if on else FAINT if dim else DIM)
    V = ves.get(window, [])
    if 0 <= vessel < len(V):
        for vi, x, y in evs.get(window, []):
            if vi == vessel:
                for k in range(40):
                    t = k * 6.28318 / 40
                    cv.put(x + round(5 * math.cos(t)), y + round(5 * math.sin(t)), RING)
                cv.disc(x, y, 2, GEAR[int(V[vessel][2])])
    name, dates = win.get(window, ("LOADING", ""))
    cv.text(9, 9, name, SHADOW, 2)
    cv.text(8, 8, name, TXT, 2)
    cv.text(8, 28, dates, DIM, 2)
    cv.text(480 - 8 - cv.tw(vname, 2), 8, vname, TXT, 2)
    g = NAME[flt]
    cv.text(480 - 8 - cv.tw(g, 2), 28, g, GEAR[flt] if flt else DIM, 2)
    if 0 <= vessel < len(V):
        nm, flag, c, hours, days = (V[vessel] + [""] * 5)[:5]
        c = int(c)
        y = CARD_Y
        cv.rect(0, y, 480, 480 - y, PANEL)
        cv.rect(0, y, 480, 4, GEAR[c])
        cv.text(466 - cv.tw(flag, 2), y + 16, flag, DIM, 2)
        cv.text(14, y + 14, nm, TXT, 3)
        cv.text(14, y + 46, NAME[c], GEAR[c], 2)
        cv.text(14, y + 72, f"{hours} FISHING HOURS", TXT, 3)
        cv.text(14, y + 102, days, DIM, 2)
        ne = sum(1 for e in evs.get(window, []) if e[0] == vessel)
        cv.text(14, y + 126, f"{ne} FISHING EVENTS ON THE MAP" if ne else "NO EVENTS IN VIEW", FAINT, 2)
    else:
        cv.rect(0, MAP_H, 480, 60, PANEL)
        cv.rect(0, MAP_H, 480, 1, RULE)
        sw = (480 - 24) / 3
        for i in range(3):
            cv.rect(12 + int(i * sw) + 1, MAP_H + 4, int(sw) - 2, 3, STEP if i == window else BAR)
        l1, l2 = meta.get((window, flt), ("LOADING", ""))
        cv.text(12, MAP_H + 14, l1[:25], GEAR[flt] if flt else TXT, 3)
        cv.text(12, MAP_H + 41, l2[:27], DIM, 2)
        cv.text(470 - cv.tw("POWERED BY", 1), MAP_H + 40, "POWERED BY", FAINT)
        cv.text(470 - cv.tw("GLOBAL FISHING WATCH", 1), MAP_H + 50, "GLOBAL FISHING WATCH", FAINT)
    if listing:
        cv.rect(0, 0, 480, 480, PANEL)
        cv.text(14, 16, f"VESSELS  {name}", DIM, 2)
        cv.text(466 - cv.tw(dates, 2), 16, dates, FAINT, 2)
        for r, it in enumerate(V[:10]):
            nm, flag, c, hours, days = (it + [""] * 5)[:5]
            c = int(c)
            y = LIST_Y + r * ROW_H
            if r:
                cv.rect(12, y - 1, 456, 1, RULE)
            cv.rect(0, y + 4, 6, ROW_H - 8, GEAR[c])
            cv.text(16, y + 6, nm[:25], TXT, 2)
            cv.text(16, y + 26, NAME[c], GEAR[c])
            cv.text(16 + cv.tw(NAME[c], 1) + 12, y + 26, flag, FAINT)
            cv.text(466 - cv.tw(f"{hours} H", 2), y + 12, f"{hours} H", DIM, 2)
    cv.save(path)
