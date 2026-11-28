"""NASA Deep Space Network Now: every dish, its target, signals, range and light time.

Source: https://eyes.nasa.gov/dsn/data/dsn.xml (NASA/JPL, refreshed every 5 s; polled here every 15 s).
The feed gives each dish's azimuth and elevation and each target's range and round-trip light time.
From a dish's pointing and its site this works out where the spacecraft is on the sky (right ascension),
so the screen can place it around the Earth by real direction. The Sun, Moon, Mars, Jupiter and Saturn are
placed from low-precision formulas (JPL approximate planetary elements, good to a fraction of a degree).

Spacecraft seen recently stay on screen (dim) for 12 hours; logs/dsn_seen.json keeps them and when the
current contact began. logs/dsn_config.json caches NASA's spacecraft name list for a day.

Lines sent through set_dsn (tab separated), in three messages; the screen swaps on "end":
  begin  epoch  subsolar_lon  sun_dec
  body   NAME  angle  km                          angle: degrees east of the Sun, seen from above the pole
  site   index  wind_kmh  utc_offset_min
  dish   site  name  size_m  az  el  state  activity  target      state 0 idle, 1 pointing, 2 signal
  craft  code  name  sprite  angle  dec  km  rtlt_s  launched  about  last_epoch  start_epoch  tracked
  link   dish  code  up  down  up_band  up_kw  down_band  down_bps  down_dbm
  end

Run: python -m sensecap.dsn [--host sensecap-dsn.local] [--print] [--once]
"""
import json
import logging
import math
import time
from xml.etree import ElementTree

from . import LOGS
from .common import clean
from .observations import main

log = logging.getLogger("sensecap.dsn")

FEED = "https://eyes.nasa.gov/dsn/data/dsn.xml"
CONFIG = "https://eyes.nasa.gov/dsn/config.xml"
SEEN = LOGS / "dsn_seen.json"
NAMES = LOGS / "dsn_config.json"
KEEP_S = 12 * 3600
SITES = {"gdscc": (0, 35.2444, -116.8895), "mdscc": (1, 40.2414, -4.2480), "cdscc": (2, -35.2209, 148.9813)}
BIG = {"DSS14", "DSS43", "DSS63"}
NOT_CRAFT = {"DSN", "DSS", "TEST", "TESTING", "GBRA", "VLBI", "EGS", "RFC", "GSSR", "ATOT", "NONE", ""}

# sprite: 0 probe, 1 Voyager, 2 Webb, 3 Mars orbiter, 4 rover, 5 Juno, 6 New Horizons, 7 Europa Clipper,
#         8 Parker, 9 Moon orbiter, 10 Sun watcher, 11 telescope, 12 crew capsule
MISSIONS = {
    "VGR1": ("Voyager 1", 1, 1977, "Farthest spacecraft, interstellar space"),
    "VGR2": ("Voyager 2", 1, 1977, "Interstellar space, flew by 4 planets"),
    "NHPC": ("New Horizons", 6, 2006, "Pluto flyby 2015, now in Kuiper belt"),
    "JNO": ("Juno", 5, 2011, "Jupiter polar orbiter"),
    "EURC": ("Europa Clipper", 7, 2024, "En route to Jupiter's moon Europa"),
    "JWST": ("Webb Telescope", 2, 2021, "Infrared telescope at Sun-Earth L2"),
    "MRO": ("Mars Recon Orbiter", 3, 2005, "Mars orbiter, camera and relay"),
    "M01O": ("Mars Odyssey", 3, 2001, "Longest serving Mars orbiter"),
    "MVN": ("MAVEN", 3, 2013, "Mars upper atmosphere orbiter"),
    "MEX": ("Mars Express", 3, 2003, "ESA Mars orbiter"),
    "TGO": ("Trace Gas Orbiter", 3, 2016, "ESA Mars orbiter and rover relay"),
    "EMM": ("Hope", 3, 2020, "UAE Mars weather orbiter"),
    "M20": ("Perseverance", 4, 2020, "Mars rover in Jezero crater"),
    "MSL": ("Curiosity", 4, 2011, "Mars rover on Mount Sharp"),
    "ESCB": ("ESCAPADE Blue", 3, 2025, "Twin Mars magnetosphere probe"),
    "ESCG": ("ESCAPADE Gold", 3, 2025, "Twin Mars magnetosphere probe"),
    "LRO": ("Lunar Recon Orbiter", 9, 2009, "Mapping the Moon from low orbit"),
    "KPLO": ("Danuri", 9, 2022, "Korean Moon orbiter"),
    "CAPS": ("CAPSTONE", 9, 2022, "CubeSat in Gateway's Moon orbit"),
    "CH2O": ("Chandrayaan-2", 9, 2019, "Indian Moon orbiter"),
    "CH3": ("Chandrayaan-3", 9, 2023, "Indian Moon mission module"),
    "THB": ("ARTEMIS P1", 9, 2007, "Moon orbit plasma probe"),
    "THC": ("ARTEMIS P2", 9, 2007, "Moon orbit plasma probe"),
    "LTB": ("Lunar Trailblazer", 9, 2025, "Moon water mapper"),
    "EM2": ("Artemis II", 12, 2026, "Orion crew capsule"),
    "SPP": ("Parker Solar Probe", 8, 2018, "Flies through the Sun's corona"),
    "SOHO": ("SOHO", 10, 1995, "Sun observatory at L1"),
    "ACE": ("ACE", 10, 1997, "Solar wind monitor at L1"),
    "WIND": ("Wind", 10, 1994, "Solar wind monitor at L1"),
    "DSCO": ("DSCOVR", 10, 2015, "Earth and solar wind watcher at L1"),
    "IMAP": ("IMAP", 10, 2025, "Maps the heliosphere's edge from L1"),
    "CGO": ("Carruthers", 10, 2025, "Earth's outer atmosphere from L1"),
    "SWFO": ("SWFO-L1", 10, 2025, "Space weather monitor at L1"),
    "STA": ("STEREO A", 10, 2006, "Sun observatory ahead of Earth"),
    "SOLO": ("Solar Orbiter", 10, 2020, "ESA close-up Sun observatory"),
    "TESS": ("TESS", 11, 2018, "Exoplanet hunting telescope"),
    "CHDR": ("Chandra", 11, 1999, "X-ray telescope"),
    "XMM": ("XMM-Newton", 11, 1999, "ESA X-ray telescope"),
    "EUCL": ("Euclid", 11, 2023, "ESA dark universe telescope at L2"),
    "GAIA": ("Gaia", 11, 2013, "ESA star mapper"),
    "LUCY": ("Lucy", 7, 2021, "Touring Jupiter's Trojan asteroids"),
    "PSYC": ("Psyche", 7, 2023, "En route to a metal asteroid"),
    "ORX": ("OSIRIS-APEX", 0, 2016, "En route to asteroid Apophis"),
    "BEPI": ("BepiColombo", 0, 2018, "ESA/JAXA mission to Mercury"),
    "JUICE": ("JUICE", 7, 2023, "ESA mission to Jupiter's icy moons"),
    "HERA": ("Hera", 0, 2024, "ESA mission to the DART asteroid"),
    "HYB2": ("Hayabusa2", 0, 2014, "JAXA asteroid sample mission"),
    "MMS1": ("MMS 1", 0, 2015, "Magnetosphere formation flyer"),
    "MMS2": ("MMS 2", 0, 2015, "Magnetosphere formation flyer"),
    "MMS3": ("MMS 3", 0, 2015, "Magnetosphere formation flyer"),
    "MMS4": ("MMS 4", 0, 2015, "Magnetosphere formation flyer"),
}
ACTIVITY = (("upgrade", "UPGRADE"), ("maint", "MAINTENANCE"), ("telemetry", "TRACKING"), ("radio sci", "RADIO SCIENCE"),
            ("astronomy", "ASTRONOMY"), ("vlbi", "VLBI"), ("radar", "RADAR"), ("delta", "RANGING"),
            ("test", "TEST"), ("calib", "CALIBRATION"), ("train", "TRAINING"))

D = math.pi / 180
AU = 149597870.7


def wrap(deg):
    return (deg + 180) % 360 - 180


def sky(now):
    """GMST and the RA/dec/km of the Sun, Moon and bright planets (degrees, km)."""
    d = now / 86400 - 10957.5                     # days from J2000
    T = d / 36525
    gmst = (280.46061837 + 360.98564736629 * d) % 360
    eps = (23.4393 - 0.013 * T) * D

    def equatorial(x, y, z):                      # ecliptic rectangular (any unit) to RA, dec, length
        ye, ze = y * math.cos(eps) - z * math.sin(eps), y * math.sin(eps) + z * math.cos(eps)
        r = math.sqrt(x * x + ye * ye + ze * ze)
        return math.atan2(ye, x) / D % 360, math.asin(ze / r) / D, r

    def helio(base, rate):                        # JPL approximate elements, J2000 ecliptic, AU
        a, e, inc, L, peri, node = (b + r * T for b, r in zip(base, rate))
        M = wrap(L - peri) * D
        E = M
        for _ in range(8):
            E = M + e * math.sin(E)
        xp, yp = a * (math.cos(E) - e), a * math.sqrt(1 - e * e) * math.sin(E)
        w, O, i = (peri - node) * D, node * D, inc * D
        cw, sw, cO, sO, ci, si = math.cos(w), math.sin(w), math.cos(O), math.sin(O), math.cos(i), math.sin(i)
        return ((cw * cO - sw * sO * ci) * xp + (-sw * cO - cw * sO * ci) * yp,
                (cw * sO + sw * cO * ci) * xp + (-sw * sO + cw * cO * ci) * yp,
                sw * si * xp + cw * si * yp)

    ex, ey, ez = helio((1.00000261, 0.01671123, -0.00001531, 100.46457166, 102.93768193, 0.0),
                       (0.00000562, -0.00004392, -0.01294668, 35999.37244981, 0.32327364, 0.0))
    planets = {
        "MARS": ((1.52371034, 0.09339410, 1.84969142, -4.55343205, -23.94362959, 49.55953891),
                 (0.00001847, 0.00007882, -0.00813131, 19140.30268499, 0.44441088, -0.29257343)),
        "JUPITER": ((5.20288700, 0.04838624, 1.30439695, 34.39644051, 14.72847983, 100.47390909),
                    (-0.00011607, -0.00013253, -0.00183714, 3034.74612775, 0.21252668, 0.20469106)),
        "SATURN": ((9.53667594, 0.05386179, 2.48599187, 49.95424423, 92.59887831, 113.66242448),
                   (-0.00125060, -0.00050991, 0.00193609, 1222.49362201, -0.41897216, -0.28867794)),
    }
    bodies = {"SUN": equatorial(-ex, -ey, -ez)}
    for name, (base, rate) in planets.items():
        x, y, z = helio(base, rate)
        bodies[name] = equatorial(x - ex, y - ey, z - ez)
    bodies = {k: (ra, dec, r * AU) for k, (ra, dec, r) in bodies.items()}
    # Moon, low precision (Astronomical Almanac): about 0.3 degrees
    s = lambda a, b: math.sin((a + b * T) * D)
    c = lambda a, b: math.cos((a + b * T) * D)
    lam = (218.32 + 481267.881 * T + 6.29 * s(135.0, 477198.87) - 1.27 * s(259.3, -413335.36)
           + 0.66 * s(235.7, 890534.22) + 0.21 * s(269.9, 954397.74) - 0.19 * s(357.5, 35999.05)
           - 0.11 * s(186.5, 966404.03)) * D
    beta = (5.13 * s(93.3, 483202.02) + 0.28 * s(228.2, 960400.89) - 0.28 * s(318.3, 6003.15)
            - 0.17 * s(217.6, -407332.21)) * D
    par = (0.9508 + 0.0518 * c(135.0, 477198.87) + 0.0095 * c(259.3, -413335.36)
           + 0.0078 * c(235.7, 890534.22) + 0.0028 * c(269.9, 954397.74)) * D
    ra, dec, _ = equatorial(math.cos(beta) * math.cos(lam), math.cos(beta) * math.sin(lam), math.sin(beta))
    bodies["MOON"] = (ra, dec, 6378.14 / math.sin(par))
    return gmst, bodies


def pointing(lat, lon, az, el, gmst):
    """Right ascension and declination a dish at lat/lon points at (degrees)."""
    a, A, p = el * D, az * D, lat * D
    dec = math.asin(math.sin(a) * math.sin(p) + math.cos(a) * math.cos(p) * math.cos(A))
    ha = math.atan2(-math.sin(A) * math.cos(a), math.sin(a) * math.cos(p) - math.cos(a) * math.sin(p) * math.cos(A))
    return (gmst + lon - ha / D) % 360, dec / D


def number(value, default=0.0):
    try:
        v = float(value)
        return v if math.isfinite(v) else default
    except (TypeError, ValueError):
        return default


def activity(text):
    low = (text or "").lower()
    for key, label in ACTIVITY:
        if key in low:
            return label
    return clean(text, 14).upper() or "IDLE"


class State:
    def __init__(self):
        self.seen, self.names, self.names_at = {}, {}, 0
        try:
            self.seen = json.loads(SEEN.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            pass
        try:
            saved = json.loads(NAMES.read_text(encoding="utf-8"))
            self.names, self.names_at = saved["names"], saved["at"]
        except (OSError, ValueError, KeyError):
            pass

    async def friendly(self, http, now):
        if now - self.names_at > 86400:
            self.names_at = now                   # one try a day, also when it fails
            try:
                r = await http.get(CONFIG)
                r.raise_for_status()
                root = ElementTree.fromstring(r.content)
                self.names = {s.get("name", "").upper(): s.get("friendlyName", "") for s in root.iter("spacecraft")}
                LOGS.mkdir(exist_ok=True)
                NAMES.write_text(json.dumps({"at": now, "names": self.names}), encoding="utf-8")
            except Exception as exc:
                log.warning("spacecraft names unavailable: %s", exc)

    def mission(self, code):
        if code in MISSIONS:
            return MISSIONS[code]
        return (self.names.get(code) or code, 0, 0, "")

    def save(self):
        try:
            LOGS.mkdir(exist_ok=True)
            SEEN.write_text(json.dumps(self.seen), encoding="utf-8")
        except OSError:
            pass


def snapshot(xml, now, state):
    root = ElementTree.fromstring(xml)
    gmst, bodies = sky(now)
    sun_ra, sun_dec, _ = bodies["SUN"]
    head = [f"begin\t{int(now)}\t{wrap(sun_ra - gmst):.2f}\t{sun_dec:.2f}"]
    for name in ("SUN", "MOON", "MARS", "JUPITER", "SATURN"):
        ra, _, km = bodies[name]
        head.append(f"body\t{name}\t{wrap(ra - sun_ra):.1f}\t{km:.0f}")
    dishes, links, tracked, linked, found = [], [], {}, set(), set()
    site, site_row = None, 0
    for item in root:
        if item.tag == "station":
            site = SITES.get(item.get("name"))
            if site:
                found.add(site[0])
                site_row = len(head)
                head.append(f"site\t{site[0]}\t-1\t{int(number(item.get('timeZoneOffset')) / 60000)}")
        elif item.tag == "dish" and site:
            index, lat, lon = site
            name = item.get("name", "")
            az, el = number(item.get("azimuthAngle")), number(item.get("elevationAngle"), 90)
            if item.get("windSpeed"):
                f = head[site_row].split("\t")
                f[2] = str(max(int(f[2]), round(number(item.get("windSpeed")))))
                head[site_row] = "\t".join(f)
            targets = {}
            for t in item.iter("target"):
                code = (t.get("name") or "").upper()
                if code not in NOT_CRAFT and number(t.get("downlegRange"), -1) > 0:
                    targets[code] = (number(t.get("downlegRange")), max(0.0, number(t.get("rtlt"))))
            per = {}
            for sig in item:
                if sig.tag not in ("upSignal", "downSignal") or sig.get("active") != "true":
                    continue
                code = (sig.get("spacecraft") or "").upper()
                if code not in targets:
                    continue
                e = per.setdefault(code, {"up": 0, "down": 0, "ub": "", "kw": 0.0, "db": "", "bps": 0.0, "dbm": -999.0})
                if sig.tag == "upSignal":
                    e["up"], e["ub"] = 1, sig.get("band") or e["ub"]
                    e["kw"] = max(e["kw"], number(sig.get("power")))
                else:
                    rate = number(sig.get("dataRate"))
                    if not e["down"] or rate >= e["bps"]:
                        e["db"] = sig.get("band") or e["db"]
                    e["down"], e["bps"] = 1, max(e["bps"], rate)
                    e["dbm"] = max(e["dbm"], number(sig.get("power"), -999))
            label = clean(name.replace("DSS", "DSS "), 8)
            for code, e in per.items():
                linked.add(code)
                links.append(f"link\t{label}\t{code}\t{e['up']}\t{e['down']}\t{clean(e['ub'], 2) or '-'}\t{e['kw']:.1f}"
                             f"\t{clean(e['db'], 2) or '-'}\t{e['bps']:.0f}\t{e['dbm']:.0f}")
            aimed = el < 89.5 and targets
            for code, (km, rtlt) in targets.items():
                entry = tracked.setdefault(code, {"km": km, "rtlt": rtlt})
                if aimed and "ra" not in entry:
                    entry["ra"], entry["dec"] = pointing(lat, lon, az, el, gmst)
            first = next(iter(per), None) or next(iter(targets), "")
            dishes.append(f"dish\t{index}\t{label}\t{70 if name in BIG else 34}\t{az:.0f}\t{el:.0f}"
                          f"\t{2 if per else 1 if targets else 0}\t{activity(item.get('activity'))}\t{first or '-'}")
    if len(found) != len(SITES):
        raise ValueError("Incomplete DSN station snapshot")

    for code, entry in tracked.items():
        old = state.seen.get(code, {})
        record = {**old, "km": entry["km"], "rtlt": entry["rtlt"], "last": int(now)}
        if "ra" in entry:
            record["ra"], record["dec"] = round(entry["ra"], 2), round(entry["dec"], 2)
        if code in linked:
            if now - old.get("link", 0) > 180:
                record["start"] = int(now)
            record["link"] = int(now)
        state.seen[code] = record
    state.seen = {c: r for c, r in state.seen.items() if now - r.get("last", 0) < KEEP_S}
    state.save()

    craft = []
    for code, r in sorted(state.seen.items(), key=lambda kv: kv[1]["km"]):
        if "ra" not in r:
            continue
        name, sprite, launched, about = state.mission(code)
        craft.append("\t".join(("craft", clean(code, 6), clean(name, 19).upper(), str(sprite),
                                f"{wrap(r['ra'] - sun_ra):.1f}", f"{r['dec']:.0f}", f"{r['km']:.0f}",
                                f"{r['rtlt']:.2f}", str(launched), clean(about, 39).upper() or "-", str(r["last"]),
                                str(r.get("start", 0) if code in linked else 0), "1" if code in tracked else "0")))
    return ["\n".join(head + dishes), "\n".join(craft[:28]) or "none", "\n".join(links + ["end"])]


STATE = None


async def fetch(http):
    global STATE
    STATE = STATE or State()
    now = time.time()
    await STATE.friendly(http, now)
    response = await http.get(FEED, params={"r": int(now // 5)})
    response.raise_for_status()
    return snapshot(response.content, now, STATE)


if __name__ == "__main__":
    main("dsn", fetch, 15)
