"""Feeds the Swell firmware (swell.yaml): ocean waves drawn as moving crests over sea regions.

Source (free, no key): Open-Meteo Marine API (marine-api.open-meteo.com), hourly `wave_height`,
`wave_direction`, `wave_period` (the whole sea) and `swell_wave_height`, `swell_wave_direction`,
`swell_wave_period` (the primary swell). Directions are where the waves come from. Heights are metres, shown in
feet. Points on land have no waves: the map is masked on the screen and land nodes are filled from the nearest
sea nodes.

The crests travel the primary swell's way, at a pace and spacing set by its period, where the swell is at least
half the sea; elsewhere they follow the whole sea. Their colour and length come from the whole sea's height.
Each region is a 16x14 grid plus the home point; only the region on screen is fetched, then every six hours while
it stays up: about 900 point-calls a day. Steps: now, +6, +12, +24, +48 h. Lines: see flowfeed.py; field bytes
per node are east and north of the travel direction times period x 6 (+128) and the height in 0.1 m.

Run: uv run python -m sensecap.swell [--host sensecap-swell.local] [--print] [--once] [--view N]
"""
import numpy as np

from . import flowfeed as ff
from .flowfeed import Region, view

FT = 3.28084
BREAK = [1, 2, 3, 5, 8, 12, 18]
RAMP = [0x3A6EA8, 0x35A9D6, 0x3FD9B4, 0x9BE35A, 0xF4DA4A, 0xFF9838, 0xFF4B55, 0xF58CFF]
KEYS = ["wave_height", "wave_direction", "wave_period", "swell_wave_height", "swell_wave_direction",
        "swell_wave_period"]


def R(name, lat, lon, half, places, home, wrap=False):
    h = next(p for p in places if p[0] == home)
    return Region(view(name, lat, lon, half, places), h, wrap)


REGIONS = [
    R("N ATLANTIC", 42.0, -50.0, 1600, [
        ("PORTLAND", 43.66, -70.26), ("NEW YORK", 40.71, -74.01), ("HALIFAX", 44.65, -63.58),
        ("ST JOHN'S", 47.56, -52.71), ("BERMUDA", 32.30, -64.78), ("AZORES", 38.70, -27.20),
        ("CAPE HATTERAS", 35.25, -75.53), ("GOOSE BAY", 53.32, -60.42), ("SABLE ISLAND", 43.93, -59.91),
        ("FLEMISH CAP", 47.0, -45.0), ("CAPE FAREWELL", 59.78, -43.90), ("MID ATLANTIC", 50.0, -30.0)], "PORTLAND"),
    R("GULF OF MAINE", 43.0, -68.6, 220, [
        ("PORTLAND", 43.66, -70.26), ("BOSTON", 42.36, -71.06), ("BAR HARBOR", 44.39, -68.20),
        ("YARMOUTH NS", 43.84, -66.12), ("CHATHAM", 41.68, -69.96), ("GEORGES BANK", 41.70, -67.70),
        ("SAINT JOHN", 45.27, -66.06)], "PORTLAND"),
    R("NEW ENGLAND", 41.6, -70.5, 260, [
        ("BLOCK ISLAND", 41.17, -71.58), ("PORTLAND", 43.66, -70.26), ("BOSTON", 42.36, -71.06),
        ("NANTUCKET", 41.28, -70.10), ("MONTAUK", 41.04, -71.95), ("NEW YORK", 40.71, -74.01),
        ("PROVINCETOWN", 42.05, -70.19), ("NEWPORT", 41.49, -71.31)], "BLOCK ISLAND"),
    R("HATTERAS", 35.3, -75.2, 220, [
        ("CAPE HATTERAS", 35.25, -75.53), ("NAGS HEAD", 35.96, -75.62), ("CAPE LOOKOUT", 34.60, -76.53),
        ("NORFOLK", 36.85, -76.29), ("WILMINGTON", 34.23, -77.94), ("OCEAN CITY", 38.34, -75.08)],
      "CAPE HATTERAS"),
    R("CARIBBEAN", 17.5, -70.0, 900, [
        ("SAN JUAN", 18.47, -66.11), ("MIAMI", 25.76, -80.19), ("HAVANA", 23.11, -82.37),
        ("SANTO DOMINGO", 18.49, -69.93), ("KINGSTON", 17.97, -76.79), ("BARBADOS", 13.10, -59.61),
        ("NASSAU", 25.05, -77.35), ("CARACAS", 10.49, -66.88), ("ARUBA", 12.52, -70.03)], "SAN JUAN"),
    R("CALIFORNIA", 36.0, -122.5, 420, [
        ("SANTA CRUZ", 36.95, -122.03), ("SAN FRANCISCO", 37.77, -122.42), ("LOS ANGELES", 34.05, -118.24),
        ("SAN DIEGO", 32.72, -117.16), ("PT CONCEPTION", 34.45, -120.47), ("EUREKA", 40.80, -124.16),
        ("MONTEREY", 36.60, -121.89)], "SANTA CRUZ"),
    R("HAWAII", 21.0, -157.5, 320, [
        ("NORTH SHORE", 21.65, -158.06), ("HONOLULU", 21.31, -157.86), ("HILO", 19.72, -155.08),
        ("LIHUE", 21.98, -159.37), ("KAHULUI", 20.89, -156.47), ("KONA", 19.64, -155.99)], "NORTH SHORE"),
    R("N PACIFIC", 40.0, -152.0, 2200, [
        ("HONOLULU", 21.31, -157.86), ("ANCHORAGE", 61.22, -149.90), ("SEATTLE", 47.61, -122.33),
        ("SAN FRANCISCO", 37.77, -122.42), ("MIDWAY", 28.21, -177.38), ("ADAK", 51.88, -176.66),
        ("KODIAK", 57.79, -152.41)], "HONOLULU", wrap=True),
]


def sea(g: dict) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Per node: height (m), from-direction (deg) and period (s) of the waves the crests show."""
    hs, hw = g["wave_height"], g["swell_wave_height"]
    use = np.nan_to_num(hw) >= 0.5 * np.nan_to_num(hs)
    d = np.where(use & np.isfinite(g["swell_wave_direction"]), g["swell_wave_direction"], g["wave_direction"])
    p = np.where(use & np.isfinite(g["swell_wave_period"]), g["swell_wave_period"], g["wave_period"])
    return hs, d, p


class Swell(ff.Feed):
    id = "swell"
    regions = REGIONS
    steps = [0, 6, 12, 24, 48]
    hours = 60
    refresh = 6 * 3600
    ocean = True

    async def fetch(self, http, pts, budget):
        return await ff.om_fetch(http, ff.MARINE, pts, budget, {"forecast_hours": self.hours}, KEYS,
                                 "sensecap-swell/0.1")

    def nodes(self, v, g):
        """Travel vector (east, north) scaled by the period, and height in m, land nodes filled from the sea."""
        h, d, p = sea(g)
        ok = ff.wet_nodes(self.grid_of(v)) & np.isfinite(h) & np.isfinite(d) & np.isfinite(p)
        u, w = ff.uv(np.nan_to_num(p), np.nan_to_num(d), towards=False)
        return ff.fill(u, ok), ff.fill(w, ok), ff.fill(h, ok)

    def field(self, v, g):
        u, w, h = self.nodes(v, g)
        return ff.byte(u * 6), ff.byte(w * 6), ff.byte(h * 10, 0, 255, 0)

    def meta(self, v, g, home):
        name = self.regions[v].home[0]
        hs = home.get("wave_height")
        if hs is None or not np.isfinite(hs):
            line1, c = f"{name} NO DATA", 0
        else:
            one = {k: np.array([home.get(k, np.nan)]) for k in KEYS}
            _, d, p = sea(one)
            line1 = f"{name} {hs * FT:.0f} FT {p[0]:.0f} SEC {ff.dir_name(d[0])}"
            if not (np.isfinite(p[0]) and np.isfinite(d[0])):
                line1 = f"{name} {hs * FT:.0f} FT"
            elif len(line1) > 25:
                line1 = f"{name} {hs * FT:.0f} FT {p[0]:.0f} SEC"
            c = ff.classify(hs * FT, BREAK)
        h = np.where(ff.wet_centres(self.grid_of(v)), np.nan_to_num(g["wave_height"]), 0)
        i = int(np.argmax(h))
        _, _, pp = sea(g)
        wh = ff.where_node(self, v, i)
        ft, sec = h[i] * FT, pp[i]
        line2 = ff.first_fit([f"BIGGEST {ft:.0f} FT {sec:.0f} SEC  {wh}", f"BIGGEST {ft:.0f} FT  {wh}",
                              f"MAX {ft:.0f} FT  {wh}", f"BIGGEST {ft:.0f} FT {sec:.0f} SEC"])
        return line1, line2, c


FEED = Swell()

if __name__ == "__main__":
    ff.main(FEED)
