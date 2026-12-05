"""Feeds the Ocean Currents firmware (currents.yaml): surface ocean currents, tides included, over sea regions.

Source (free, no key): Open-Meteo Marine API (marine-api.open-meteo.com), hourly `ocean_current_velocity` and
`ocean_current_direction`, from Meteo-France's SMOC model (Copernicus Marine, about 8 km, tides included). The
direction is where the water flows towards. Speeds are asked for in mph (`wind_speed_unit=mph` also sets the
current unit). Points on land are left out: the map is masked on the screen, and land nodes are filled from the
nearest sea nodes so particles along the coast keep moving.

32 regions: the New England coast and the world's main current systems (western boundary currents, eastern
boundary upwelling, the equator, the Southern Ocean, straits and tidal races). Each region is the usual 16x14 grid (224 points plus the home point). Only the region on screen is fetched, then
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
    R("KUROSHIO EXT", 36.5, 150.0, 1000, [
        ("KUROSHIO EXT", 35.80, 146.50), ("TOKYO", 35.68, 139.69), ("SENDAI", 38.27, 140.87),
        ("HOKKAIDO", 42.00, 143.20), ("CHICHIJIMA", 27.09, 142.19), ("SHATSKY RISE", 33.00, 158.00)],
      "KUROSHIO EXT"),
    R("E AUSTRALIA", -32.0, 154.0, 700, [
        ("EAC", -30.50, 153.70), ("SYDNEY", -33.87, 151.21), ("BRISBANE", -27.47, 153.03),
        ("NEWCASTLE", -32.93, 151.78), ("EDEN", -37.07, 149.90), ("LORD HOWE", -31.55, 159.08)], "EAC"),
    R("MALVINAS", -40.0, -54.0, 900, [
        ("CONFLUENCE", -38.50, -54.00), ("BUENOS AIRES", -34.60, -58.38), ("MONTEVIDEO", -34.90, -56.16),
        ("MAR DEL PLATA", -38.00, -57.55), ("BAHIA BLANCA", -38.72, -62.27), ("PORTO ALEGRE", -30.03, -51.23)],
      "CONFLUENCE"),
    R("N BRAZIL", 6.0, -48.0, 900, [
        ("RETROFLECTION", 7.00, -48.50), ("BELEM", -1.46, -48.50), ("CAYENNE", 4.92, -52.31),
        ("PARAMARIBO", 5.85, -55.20), ("AMAZON MOUTH", 0.00, -50.00), ("BARBADOS", 13.10, -59.62)], "RETROFLECTION"),
    R("CARIBBEAN", 15.5, -76.0, 1000, [
        ("CARIB CURRENT", 13.50, -76.00), ("KINGSTON", 17.97, -76.79), ("CARTAGENA", 10.39, -75.51),
        ("SANTO DOMINGO", 18.49, -69.93), ("CURACAO", 12.17, -68.98), ("SAN ANDRES", 12.58, -81.70),
        ("PANAMA", 9.36, -79.90)], "CARIB CURRENT"),
    R("LABRADOR", 52.0, -52.0, 700, [
        ("LABRADOR CUR", 53.50, -54.00), ("ST JOHN'S", 47.56, -52.71), ("NAIN", 56.54, -61.69),
        ("BELLE ISLE", 51.95, -55.35), ("CARTWRIGHT", 53.71, -57.01), ("FLEMISH CAP", 47.00, -45.00)],
      "LABRADOR CUR"),
    R("DENMARK STR", 66.0, -27.0, 550, [
        ("DENMARK STR", 66.20, -26.50), ("REYKJAVIK", 64.15, -21.94), ("ISAFJORDUR", 66.07, -23.13),
        ("TASIILAQ", 65.61, -37.64), ("SCORESBYSUND", 70.48, -21.97), ("JAN MAYEN", 70.98, -8.50)], "DENMARK STR"),
    R("LOFOTEN", 68.5, 13.0, 300, [
        ("MOSKSTRAUMEN", 67.82, 12.65), ("BODO", 67.28, 14.40), ("SVOLVAER", 68.23, 14.57),
        ("TROMSO", 69.65, 18.96), ("ANDENES", 69.31, 16.12), ("RORVIK", 64.86, 11.24)], "MOSKSTRAUMEN"),
    R("PENTLAND", 58.8, -3.2, 110, [
        ("PENTLAND FIRTH", 58.70, -3.05), ("THURSO", 58.59, -3.52), ("KIRKWALL", 58.98, -2.96),
        ("STROMNESS", 58.96, -3.30), ("WICK", 58.44, -3.09), ("JOHN O'GROATS", 58.64, -3.07)], "PENTLAND FIRTH"),
    R("GIBRALTAR", 36.0, -4.0, 300, [
        ("STRAIT", 35.96, -5.60), ("GIBRALTAR", 36.14, -5.35), ("TANGIER", 35.76, -5.83),
        ("MALAGA", 36.72, -4.42), ("CEUTA", 35.89, -5.32), ("CADIZ", 36.53, -6.29),
        ("ALMERIA", 36.83, -2.46), ("MELILLA", 35.29, -2.94)], "STRAIT"),
    R("BENGUELA", -26.0, 13.0, 800, [
        ("BENGUELA", -25.00, 13.00), ("WALVIS BAY", -22.96, 14.51), ("LUDERITZ", -26.65, 15.16),
        ("CAPE TOWN", -33.92, 18.42), ("NAMIBE", -15.20, 12.15), ("ORANJEMUND", -28.55, 16.43)], "BENGUELA"),
    R("MOZAMBIQUE", -20.0, 40.0, 900, [
        ("MOZ CHANNEL", -19.00, 40.50), ("MAPUTO", -25.97, 32.57), ("BEIRA", -19.84, 34.84),
        ("MAHAJANGA", -15.72, 46.32), ("TOLIARA", -23.35, 43.67), ("COMOROS", -11.70, 43.25)], "MOZ CHANNEL"),
    R("SOMALI", 7.0, 52.0, 900, [
        ("GREAT WHIRL", 8.00, 53.00), ("MOGADISHU", 2.05, 45.32), ("SOCOTRA", 12.50, 53.90),
        ("HAFUN", 10.44, 51.40), ("MOMBASA", -4.04, 39.67), ("SEYCHELLES", -4.62, 55.45)], "GREAT WHIRL"),
    R("INDONESIA", -8.0, 118.0, 800, [
        ("LOMBOK STRAIT", -8.75, 115.75), ("BALI", -8.65, 115.22), ("MAKASSAR STR", -3.00, 118.00),
        ("SUMBAWA", -8.50, 117.42), ("FLORES", -8.66, 121.08), ("TIMOR", -9.30, 124.80),
        ("SURABAYA", -7.25, 112.75)], "LOMBOK STRAIT"),
    R("EQ PACIFIC", 2.0, -125.0, 1800, [
        ("EQUATOR", 0.00, -125.00), ("GALAPAGOS", -0.74, -90.33), ("CLIPPERTON", 10.30, -109.22),
        ("MARQUESAS", -9.00, -140.00), ("KIRITIMATI", 1.87, -157.36)], "EQUATOR"),
    R("HUMBOLDT", -18.0, -76.0, 1000, [
        ("HUMBOLDT", -16.00, -76.00), ("LIMA", -12.05, -77.04), ("ARICA", -18.48, -70.32),
        ("ANTOFAGASTA", -23.65, -70.40), ("PISCO", -13.71, -76.20), ("CHIMBOTE", -9.07, -78.59)], "HUMBOLDT"),
    R("DRAKE PASSAGE", -58.5, -63.0, 750, [
        ("DRAKE PASSAGE", -58.00, -62.00), ("CAPE HORN", -55.98, -67.27), ("USHUAIA", -54.80, -68.30),
        ("S SHETLANDS", -62.00, -58.50), ("FALKLANDS", -51.70, -57.85), ("ANTARCTIC PEN", -64.00, -61.00)],
      "DRAKE PASSAGE"),
    R("COOK STRAIT", -41.3, 174.5, 160, [
        ("COOK STRAIT", -41.25, 174.45), ("WELLINGTON", -41.29, 174.78), ("PICTON", -41.29, 174.00),
        ("NELSON", -41.27, 173.28), ("KAPITI", -40.85, 174.92), ("CAPE PALLISER", -41.61, 175.29)], "COOK STRAIT"),
    R("ALASKA", 57.0, -147.0, 900, [
        ("ALASKA CUR", 58.50, -146.00), ("ANCHORAGE", 61.22, -149.90), ("KODIAK", 57.79, -152.41),
        ("SITKA", 57.05, -135.33), ("JUNEAU", 58.30, -134.42), ("CORDOVA", 60.54, -145.76)], "ALASKA CUR"),
    R("HAWAII", 20.5, -157.5, 500, [
        ("ALENUIHAHA", 20.40, -156.20), ("HONOLULU", 21.31, -157.86), ("HILO", 19.72, -155.08),
        ("KAHULUI", 20.89, -156.47), ("LIHUE", 21.98, -159.37), ("KONA", 19.64, -155.99)], "ALENUIHAHA"),
]


class Currents(ff.Feed):
    id = "currents"
    regions = REGIONS
    steps = [0, 2, 4, 6, 8, 10, 12]
    hours = 40
    refresh = 6 * 3600
    ocean = True
    max_views = 32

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
