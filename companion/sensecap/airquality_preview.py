"""Draws on the PC roughly what airquality.h shows for a set of lines, for checking layouts (PNG)."""
import math

from .pxpreview import Canvas, draw_base

MAP_H, CARD_Y, NS = 420, 296, 5
CAT = [0x5A6A7A, 0x2BD95B, 0xF2E64A, 0xFF8A2A, 0xF23A3A, 0xB25CCC, 0xA8264A]
CAT_NAME = ["", "GOOD", "MODERATE", "UNHEALTHY FOR SOME", "UNHEALTHY", "VERY UNHEALTHY", "HAZARDOUS"]
MAPC = [0x07111C, 0x18211F, 0x4F7F78, 0x2F5870, 0x3A4B5E, 0x5A6C84, 0x232E2C]
TXT, DIM, FAINT, PANEL, RULE, BAR, STEP = 0xEEF2F6, 0x8A9BB0, 0x56687E, 0x0D1925, 0x233649, 0x1B2D40, 0xFFB547
SHADOW, RING, OUT = 0x02060A, 0xF4F7FA, 0x05090E
SHORT = ["NOW", "1H", "2H", "3H", "6H"]


def cat(a):
    if a is None:
        return 0
    return 1 if a <= 50 else 2 if a <= 100 else 3 if a <= 150 else 4 if a <= 200 else 5 if a <= 300 else 6


def render(lines: list[str], view: int, path: str, step: int = 0, card: int = -1):
    cv = Canvas()
    draw_base(cv, lines, view, MAP_H, MAPC, dot=FAINT, home=TXT, label=0x6E8096)
    d = {"name": "", "label": [""] * NS, "l1": [""] * NS, "l2": [""] * NS, "aqi": [None] * NS,
         "dots": [], "vals": [[] for _ in range(NS)], "dets": []}
    status = ""
    for ln in lines:
        f = ln.split("\t")
        if f[0] == "info":
            status = f[1]
            continue
        if len(f) < 3 or int(f[1]) != view:
            continue
        if f[0] == "view":
            d["name"] = f[2]
        elif f[0] == "step":
            d["label"][int(f[2])] = f[3]
        elif f[0] == "pts":
            d["dots"] = []
            for it in filter(None, f[2].split(";")):
                x, y, k, n, nm = it.split(",", 4)
                d["dots"].append((int(x), int(y), int(k), int(n), nm))
        elif f[0] == "det":
            d["dets"] = f[2].split(";")
        elif f[0] == "val":
            h = f[3]
            vs = []
            for i in range(len(h) // 7):
                p, a = int(h[i * 7:i * 7 + 4], 16), int(h[i * 7 + 4:i * 7 + 7], 16)
                vs.append((None if p == 0xFFFF else p / 10, None if a == 0xFFF else a))
            d["vals"][int(f[2])] = vs
        elif f[0] == "aqi":
            d["aqi"][int(f[2])] = (int(f[3]), f[4], f[5]) if f[3] else None
        elif f[0] == "meta":
            d["l1"][int(f[2])], d["l2"][int(f[2])] = f[3], f[4]
    # legend
    x0, y0, sw = 296, MAP_H - 32, 28
    cv.darken(x0, y0, 480 - x0 - 4, 30)
    for c in range(1, 7):
        cv.rect(x0 + 8 + (c - 1) * sw, y0 + 5, sw - 2, 6, CAT[c])
    for c, m in enumerate(["0", "50", "100", "150", "200", "300"]):
        cv.text(x0 + 8 + c * sw - (4 if c else 0), y0 + 16, m, DIM)
    cv.text(x0 + 8 + 6 * sw - 10, y0 + 16, "AQI", FAINT)
    vals = d["vals"][step] or [(None, None)] * len(d["dots"])
    order = sorted(range(len(d["dots"])), key=lambda i: cat(vals[i][1]) if i < len(vals) else 0)
    for i in order:
        x, y, k, n, _ = d["dots"][i]
        a = vals[i][1] if i < len(vals) else None
        c = cat(a)
        if c == 0:
            if k == 0:
                cv.disc(x, y, 2, FAINT)
            continue
        small = len(d["dots"]) > 150
        if k == 1:
            h = 4 if small else 6
            cv.rect(x - h, y - h, 2 * h + 1, 2 * h + 1, RING)
            cv.rect(x - h + 1, y - h + 1, 2 * h - 1, 2 * h - 1, CAT[c])
        else:
            r = (4 if n > 1 else 3) if small else (6 if n > 1 else 5)
            cv.disc(x, y, r + 1, OUT)
            cv.disc(x, y, r, CAT[c])
    if 0 <= card < len(d["dots"]):
        x, y = d["dots"][card][:2]
        for kk in range(64):
            t = kk * 6.28318 / 64
            for rr in (11, 12):
                cv.put(x + round(rr * math.cos(t)), y + round(rr * math.sin(t)), RING)
    # top
    bw = max(cv.tw(d["name"], 2), cv.tw(d["label"][step], 2)) + 14
    cv.darken(480 - bw - 2, 2, bw, 44)
    cv.text(480 - 8 - cv.tw(d["name"], 2) + 1, 9, d["name"], SHADOW, 2)
    cv.text(480 - 8 - cv.tw(d["name"], 2), 8, d["name"], TXT, 2)
    t = d["label"][step]
    cv.text(480 - 8 - cv.tw(t, 2), 28, t, STEP if step else DIM, 2)
    if status and status != "PURPLEAIR AIRNOW" and step == 0:
        cv.text(480 - 8 - cv.tw(status, 1), 48, status, FAINT, 1)
    o = d["aqi"][step]
    if o:
        aq, param, site = o
        c = cat(aq)
        b = str(aq)
        sub = f"{param}  AIRNOW"
        w = max(cv.tw(b, 5) + 16 + max(cv.tw("AQI", 2), cv.tw(CAT_NAME[c], 2)), cv.tw(site, 1), cv.tw(sub, 1)) + 22
        cv.darken(6, 6, w, 74)
        cv.rect(6, 6, 5, 74, CAT[c])
        cv.text(18, 12, b, CAT[c], 5)
        x2 = 18 + cv.tw(b, 5) + 12
        cv.text(x2, 14, "AQI", DIM, 2)
        cv.text(x2, 32, CAT_NAME[c], CAT[c], 2)
        cv.text(18, 56, site, TXT, 1)
        cv.text(18, 68, sub, FAINT, 1)
    if 0 <= card < len(d["dots"]):
        x, y, k, n, nm = d["dots"][card]
        p, a = vals[card]
        c = cat(a)
        y = CARD_Y
        cv.rect(0, y, 480, 480 - y, PANEL)
        cv.rect(0, y, 480, 4, CAT[c])
        kind = "AIRNOW" if k == 1 else f"PURPLEAIR X{n}" if n > 1 else "PURPLEAIR"
        cv.text(466 - cv.tw(kind, 2), y + 16, kind, TXT if k == 1 else DIM, 2)
        cv.text(14, y + 14, nm[: (452 - cv.tw(kind, 2) - 14 + 3) // 18], TXT, 3)
        pm = "--" if p is None else f"{p:.1f}"
        cv.text(14, y + 48, pm, CAT[c], 5)
        cv.text(14 + cv.tw(pm, 5) + 8, y + 50, "PM2.5", DIM, 2)
        cv.text(14 + cv.tw(pm, 5) + 8, y + 68, "UG/M3", FAINT, 2)
        if a is not None:
            s = f"AQI {a}"
            cv.text(466 - cv.tw(s, 3), y + 48, s, CAT[c], 3)
            cv.text(466 - cv.tw(CAT_NAME[c], 2), y + 74, CAT_NAME[c], CAT[c], 2)
        cv.text(14, y + 98, (d["dets"][card] if card < len(d["dets"]) else "")[:38], DIM, 2)
        for kk in range(NS):
            s = NS - 1 - kk
            x = 14 + kk * 91
            vv = d["vals"][s][card] if card < len(d["vals"][s]) else (None, None)
            cv.rect(x, y + 126, 88, 40, RULE if s == step else BAR)
            cv.rect(x, y + 126, 88, 4, BAR if vv[0] is None else CAT[cat(vv[1])])
            cv.text(x + 6, y + 136, SHORT[s], FAINT)
            pt = "--" if vv[0] is None else f"{vv[0]:.1f}"
            cv.text(x + 88 - 6 - cv.tw(pt, 2), y + 144, pt, FAINT if vv[0] is None else TXT, 2)
    else:
        cv.rect(0, MAP_H, 480, 60, PANEL)
        cv.rect(0, MAP_H, 480, 1, RULE)
        sw = (480 - 24) / NS
        for i in range(NS):
            k = NS - 1 - i
            cv.rect(12 + int(i * sw) + 1, MAP_H + 4, int(sw) - 2, 3, (STEP if step else TXT) if k == step else BAR)
        l1 = d["l1"][step] or "WAITING FOR PC"
        c = 0
        if "AQI " in l1:
            c = cat(int(l1.split("AQI ")[1].split()[0]))
        cv.text(12, MAP_H + 14, l1[:25], CAT[c] if c else TXT, 3)
        cv.text(12, MAP_H + 41, d["l2"][step][:28], DIM, 2)
        cv.text(470 - cv.tw("PURPLEAIR", 1), MAP_H + 40, "PURPLEAIR", FAINT, 1)
        cv.text(470 - cv.tw("AIRNOW", 1), MAP_H + 50, "AIRNOW", FAINT, 1)
    cv.save(path)
