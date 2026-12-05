"""Feeds the Ocean Currents firmware (currents.yaml): surface ocean currents, tides included, over sea regions.

Source (free, no key): Open-Meteo Marine API (marine-api.open-meteo.com), hourly `ocean_current_velocity` and
`ocean_current_direction`, from Meteo-France's SMOC model (Copernicus Marine, about 8 km, tides included). The
direction is where the water flows towards. Speeds are asked for in mph (`wind_speed_unit=mph` also sets the
current unit). Points on land are left out: the map is masked on the screen, and land nodes are filled from the
nearest sea nodes so particles along the coast keep moving.

Each region is the usual 16x14 grid (224 points plus the home point). Only the region on screen is fetched, then
every six hours while it stays up (SMOC updates once a day): about 900 point-calls a day. Steps: now and every
2 hours to +12 h, a full tide cycle. Lines: see flowfeed.py; field bytes per node are east and north speed in
0.05 mph steps (+128) and the speed in 0.05 mph steps.

Run: uv run python -m sensecap.currents [--host sensecap-currents.local] [--print] [--once] [--view N]
"""
import numpy as np

from . import flowfeed as ff
from .flowfeed import Region, view

UNIT = 0.05
BREAK = [0.2, 0.4, 0.7, 1.0, 1.5, 2.2, 3.0]
RAMP = [0x2E5C8F, 0x3592C8, 0x3FC9D6, 0x3FD99A, 0x9BE35A, 0xF4DA4A, 0xFF9838, 0xFF4B55]


def R(name, lat, lon, half, places, home):
    h = next(p for p in places if p[0] == home)
    return Region(view(name, lat, lon, half, places), h)


REGIONS = [
    R("GULF OF MAINE", 43.0, -68.4, 230, [
        ("GEORGES BANK", 41.70, -67.70), ("PORTLAND", 43.66, -70.26), ("BOSTON", 42.36, -71.06),
        ("BAR HARBOR", 44.39, -68.20), ("YARMOUTH NS", 43.84, -66.12), ("SAINT JOHN", 45.27, -66.06),
        ("CHATHAM", 41.68, -69.96), ("HALIFAX", 44.65, -63.58)], "GEORGES BANK"),
    R("BAY OF FUNDY", 45.05, -65.7, 110, [
        ("MINAS CHANNEL", 45.25, -64.85), ("SAINT JOHN", 45.27, -66.06), ("DIGBY", 44.62, -65.76),
        ("EASTPORT", 44.90, -66.98), ("WOLFVILLE", 45.09, -64.36), ("YARMOUTH NS", 43.84, -66.12),
        ("GRAND MANAN", 44.70, -66.80)], "MINAS CHANNEL"),
    R("CAPE COD", 41.6, -70.2, 90, [
        ("MONOMOY", 41.55, -69.95), ("PROVINCETOWN", 42.05, -70.19), ("CHATHAM", 41.68, -69.96),
        ("WOODS HOLE", 41.52, -70.67), ("NANTUCKET", 41.28, -70.10), ("PLYMOUTH", 41.96, -70.67),
        ("NEW BEDFORD", 41.64, -70.93), ("EDGARTOWN", 41.39, -70.51)], "MONOMOY"),
    R("GULF STREAM", 38.0, -70.5, 450, [
        ("GULF STREAM", 35.30, -74.80), ("NEW YORK", 40.71, -74.01), ("BOSTON", 42.36, -71.06),
        ("BERMUDA", 32.30, -64.78), ("NORFOLK", 36.85, -76.29), ("CHARLESTON", 32.78, -79.93),
        ("HALIFAX", 44.65, -63.58), ("SABLE ISLAND", 43.93, -59.91)], "GULF STREAM"),
    R("HATTERAS", 35.4, -75.0, 160, [
        ("GULF STREAM", 35.30, -74.80), ("CAPE HATTERAS", 35.25, -75.53), ("NAGS HEAD", 35.96, -75.62),
        ("CAPE LOOKOUT", 34.60, -76.53), ("NORFOLK", 36.85, -76.29), ("OCRACOKE", 35.11, -75.98)],
      "GULF STREAM"),
    R("FLORIDA", 26.0, -79.5, 300, [
        ("GULF STREAM", 25.77, -79.95), ("MIAMI", 25.76, -80.19), ("KEY WEST", 24.56, -81.78),
        ("NASSAU", 25.05, -77.35), ("HAVANA", 23.11, -82.37), ("PALM BEACH", 26.71, -80.04),
        ("FREEPORT", 26.53, -78.70), ("CAPE CANAVERAL", 28.39, -80.60)], "GULF STREAM"),
    R("LOOP CURRENT", 25.0, -89.0, 620, [
        ("MID GULF", 25.50, -88.50), ("NEW ORLEANS", 29.95, -90.07), ("HOUSTON", 29.76, -95.37),
        ("TAMPA", 27.95, -82.46), ("HAVANA", 23.11, -82.37), ("CANCUN", 21.16, -86.85),
        ("VERACRUZ", 19.17, -96.13), ("CORPUS CHRISTI", 27.80, -97.40)], "MID GULF"),
    R("N ATLANTIC", 42.0, -45.0, 1700, [
        ("GRAND BANKS", 44.50, -50.00), ("NEW YORK", 40.71, -74.01), ("HALIFAX", 44.65, -63.58),
        ("ST JOHN'S", 47.56, -52.71), ("BERMUDA", 32.30, -64.78), ("AZORES", 38.70, -27.20),
        ("CAPE HATTERAS", 35.25, -75.53)], "GRAND BANKS"),
    R("CALIFORNIA", 36.0, -122.5, 400, [
        ("BIG SUR", 36.30, -122.20), ("SAN FRANCISCO", 37.77, -122.42), ("LOS ANGELES", 34.05, -118.24),
        ("MONTEREY", 36.60, -121.89), ("SAN DIEGO", 32.72, -117.16), ("PT CONCEPTION", 34.45, -120.47),
        ("EUREKA", 40.80, -124.16)], "BIG SUR"),
    R("ENGLISH CHAN", 50.0, -2.5, 230, [
        ("ALDERNEY RACE", 49.72, -2.05), ("PLYMOUTH", 50.37, -4.14), ("PORTSMOUTH", 50.80, -1.09),
        ("CHERBOURG", 49.64, -1.62), ("BREST", 48.39, -4.49), ("ST MALO", 48.65, -2.03),
        ("GUERNSEY", 49.45, -2.54), ("LE HAVRE", 49.49, 0.11)], "ALDERNEY RACE"),
    R("KUROSHIO", 34.0, 138.0, 600, [
        ("KUROSHIO", 33.30, 137.00), ("TOKYO", 35.68, 139.69), ("OSAKA", 34.69, 135.50),
        ("KAGOSHIMA", 31.60, 130.56), ("SENDAI", 38.27, 140.87), ("HACHIJO", 33.11, 139.79)], "KUROSHIO"),
    R("AGULHAS", -35.5, 24.0, 600, [
        ("AGULHAS", -34.50, 27.50), ("CAPE TOWN", -33.92, 18.42), ("GQEBERHA", -33.96, 25.60),
        ("DURBAN", -29.86, 31.02), ("EAST LONDON", -33.02, 27.91), ("CAPE AGULHAS", -34.83, 20.00)], "AGULHAS"),
]


class Currents(ff.Feed):
    id = "currents"
    regions = REGIONS
    steps = [0, 2, 4, 6, 8, 10, 12]
    hours = 40
    refresh = 6 * 3600
    ocean = True

    async def fetch(self, http, pts, budget):
        return await ff.om_fetch(http, ff.MARINE, pts, budget, {"forecast_hours": self.hours, "wind_speed_unit": "mph"},
                                 ["ocean_current_velocity", "ocean_current_direction"], "sensecap-currents/0.1")

    def components(self, v, g):
        """East and north mph per node, land nodes filled from the sea."""
        u, w = ff.uv(g["ocean_current_velocity"], g["ocean_current_direction"], towards=True)
        ok = ff.wet_nodes(self.grid_of(v))
        return ff.fill(u, ok), ff.fill(w, ok)

    def field(self, v, g):
        u, w = self.components(v, g)
        sp = np.hypot(u, w)
        return ff.byte(u / UNIT), ff.byte(w / UNIT), ff.byte(sp / UNIT, 0, 255, 0)

    def meta(self, v, g, home):
        name = self.regions[v].home[0]
        hs, hd = home.get("ocean_current_velocity"), home.get("ocean_current_direction")
        if hs is None or not np.isfinite(hs):
            line1, c = f"{name} NO DATA", 0
        elif hs < 0.05:
            line1, c = f"{name} SLACK", 0
        else:
            line1, c = f"{name} {hs:.1f} MPH {ff.dir_name(hd)}", ff.classify(hs, BREAK)
        u, w = self.components(v, g)
        sp = np.hypot(u, w)
        i = ff.strongest(self, v, sp)
        wh = ff.where_node(self, v, i)
        line2 = ff.first_fit([f"FASTEST {sp[i]:.1f} MPH  {wh}", f"MAX {sp[i]:.1f} MPH  {wh}", f"MAX {sp[i]:.1f}  {wh}",
                              f"FASTEST {sp[i]:.1f} MPH"])
        return line1, line2, c


FEED = Currents()

if __name__ == "__main__":
    ff.main(FEED)
