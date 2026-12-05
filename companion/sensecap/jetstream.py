"""Feeds the Jet Stream firmware (jetstream.yaml): the wind near 250 hPa (about 34,000 ft) over wide regions.

Source (free, no key): Open-Meteo forecast API, hourly `wind_speed_250hPa` and `wind_direction_250hPa` in mph
(direction is where the wind comes from). Each region is a 16x14 grid (224 points plus the home point), a few
hundred miles apart on these wide views, which is enough for jet streaks. Only the region on screen is fetched,
then every three hours while it stays up: about 1,800 point-calls a day. Steps: now, +3, +6, +12, +24 h. Lines:
see flowfeed.py; field bytes per node are east and north speed in 2 mph steps (+128) and the speed in 2 mph
steps.

Run: uv run python -m sensecap.jetstream [--host sensecap-jetstream.local] [--print] [--once] [--view N]
"""
import numpy as np

from . import flowfeed as ff
from .flowfeed import Region, view

UNIT = 2.0
BREAK = [50, 70, 90, 110, 130, 150, 180]
RAMP = [0x34506E, 0x3A6EA8, 0x35A9D6, 0x3FD9B4, 0x9BE35A, 0xF4DA4A, 0xFF7A3D, 0xF58CFF]
LEVEL = "250hPa"


def R(name, lat, lon, half, places, home, wrap=False):
    h = next(p for p in places if p[0] == home)
    return Region(view(name, lat, lon, half, places), h, wrap)


REGIONS = [
    R("N AMERICA", 44.0, -98.0, 1700, [
        ("PORTLAND", 43.66, -70.26), ("SEATTLE", 47.61, -122.33), ("LOS ANGELES", 34.05, -118.24),
        ("DENVER", 39.74, -104.99), ("CHICAGO", 41.88, -87.63), ("MIAMI", 25.76, -80.19),
        ("DALLAS", 32.78, -96.80), ("WINNIPEG", 49.90, -97.14), ("NEW YORK", 40.71, -74.01),
        ("ATLANTA", 33.75, -84.39), ("MINNEAPOLIS", 44.98, -93.27), ("PHOENIX", 33.45, -112.07),
        ("CALGARY", 51.05, -114.07), ("ST LOUIS", 38.63, -90.20), ("MONTREAL", 45.50, -73.57),
        ("CHURCHILL", 58.77, -94.17), ("IQALUIT", 63.75, -68.52), ("BERMUDA", 32.30, -64.78)], "PORTLAND"),
    R("NORTHEAST", 43.0, -72.0, 600, [
        ("PORTLAND", 43.66, -70.26), ("BOSTON", 42.36, -71.06), ("NEW YORK", 40.71, -74.01),
        ("MONTREAL", 45.50, -73.57), ("HALIFAX", 44.65, -63.58), ("WASHINGTON", 38.91, -77.04),
        ("BUFFALO", 42.89, -78.88), ("QUEBEC CITY", 46.81, -71.21), ("PITTSBURGH", 40.44, -80.00)], "PORTLAND"),
    R("N ATLANTIC", 49.0, -38.0, 2000, [
        ("PORTLAND", 43.66, -70.26), ("NEW YORK", 40.71, -74.01), ("ST JOHN'S", 47.56, -52.71),
        ("NUUK", 64.18, -51.72), ("REYKJAVIK", 64.15, -21.94), ("DUBLIN", 53.35, -6.26),
        ("LONDON", 51.51, -0.13), ("LISBON", 38.72, -9.14), ("AZORES", 38.70, -27.20),
        ("BERMUDA", 32.30, -64.78)], "PORTLAND"),
    R("N PACIFIC", 45.0, -160.0, 2200, [
        ("ANCHORAGE", 61.22, -149.90), ("SEATTLE", 47.61, -122.33), ("SAN FRANCISCO", 37.77, -122.42),
        ("HONOLULU", 21.31, -157.86), ("MIDWAY", 28.21, -177.38), ("PETROPAVLOVSK", 53.02, 158.65 - 360),
        ("ADAK", 51.88, -176.66), ("NOME", 64.50, -165.41)], "ANCHORAGE", wrap=True),
    R("EAST ASIA", 38.0, 135.0, 1800, [
        ("TOKYO", 35.68, 139.69), ("BEIJING", 39.90, 116.40), ("SHANGHAI", 31.23, 121.47),
        ("SEOUL", 37.57, 126.98), ("VLADIVOSTOK", 43.12, 131.89), ("HONG KONG", 22.32, 114.17),
        ("TAIPEI", 25.03, 121.56), ("MAGADAN", 59.56, 150.80), ("SAPPORO", 43.06, 141.35)], "TOKYO"),
    R("EUROPE", 50.0, 10.0, 1500, [
        ("LONDON", 51.51, -0.13), ("PARIS", 48.86, 2.35), ("BERLIN", 52.52, 13.40), ("ROME", 41.90, 12.50),
        ("MADRID", 40.42, -3.70), ("OSLO", 59.91, 10.75), ("MOSCOW", 55.76, 37.62), ("REYKJAVIK", 64.15, -21.94),
        ("ISTANBUL", 41.01, 28.98)], "LONDON"),
]


class JetStream(ff.Feed):
    id = "jetstream"
    regions = REGIONS
    steps = [0, 3, 6, 12, 24]
    hours = 30
    refresh = 3 * 3600

    async def fetch(self, http, pts, budget):
        d = await ff.om_fetch(http, ff.FORECAST, pts, budget, {"forecast_hours": self.hours, "wind_speed_unit": "mph"},
                              [f"wind_speed_{LEVEL}", f"wind_direction_{LEVEL}"], "sensecap-jetstream/0.1")
        return {"time": d["time"], "spd": d[f"wind_speed_{LEVEL}"], "dir": d[f"wind_direction_{LEVEL}"]}

    def field(self, v, g):
        spd = np.nan_to_num(g["spd"])
        u, w = ff.uv(spd, np.nan_to_num(g["dir"]), towards=False)
        return ff.byte(u / UNIT), ff.byte(w / UNIT), ff.byte(spd / UNIT, 0, 255, 0)

    def meta(self, v, g, home):
        name = self.regions[v].home[0]
        hs, hd = home.get("spd"), home.get("dir")
        if hs is None or not np.isfinite(hs):
            line1, c = f"{name} NO DATA", 0
        else:
            line1, c = f"{name} {hs:.0f} MPH {ff.dir_name(hd)}", ff.classify(hs, BREAK)
        spd = np.nan_to_num(g["spd"])
        i = ff.strongest(self, v, spd)
        wh = ff.where_node(self, v, i)
        line2 = ff.first_fit([f"FASTEST {spd[i]:.0f} MPH  {wh}", f"MAX {spd[i]:.0f} MPH  {wh}", f"MAX {spd[i]:.0f}  {wh}",
                              f"FASTEST {spd[i]:.0f} MPH"])
        return line1, line2, c


FEED = JetStream()

if __name__ == "__main__":
    ff.main(FEED)
