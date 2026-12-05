"""Feeds the Smoke and Dust firmware (smoke.yaml): 10 m wind particles coloured by the smoke and dust in the air.

Sources (free, no key): Open-Meteo Air Quality API (air-quality-api.open-meteo.com), hourly `pm2_5` and `dust`
(ug/m3 near the surface) from the CAMS global forecast (Copernicus Atmosphere Monitoring Service, about 45 km);
and the Open-Meteo forecast API for `wind_speed_10m` and `wind_direction_10m` (mph), which the particles ride.

Colour classes per node: dust, when there is at least 20 ug/m3 of it and it outweighs the PM2.5 (5: 20-100,
6: 100-300, 7: over 300 ug/m3); otherwise PM2.5 (0: under 9, 1: 9-20, 2: 20-35, 3: 35-55, 4: over 55 ug/m3). CAMS PM2.5 includes sea
salt, which keeps stormy open ocean at 10-20 ug/m3; the first class is a neutral grey so that does not read as
smoke.
Each region is a 16x14 grid plus the home point, fetched from both APIs; only the region on screen is fetched,
then every four hours while it stays up: about 2,700 point-calls a day. Steps: now, +6, +12, +24, +48 h.
Lines: see flowfeed.py; field bytes per node are east and north wind in mph (+128) and the colour class.

Run: uv run python -m sensecap.smoke [--host sensecap-smoke.local] [--print] [--once] [--view N]
"""
import numpy as np

from . import flowfeed as ff
from .flowfeed import Region, view

SMOKE_BREAK = [9, 20, 35, 55]
DUST_BREAK = [20, 100, 300]
RAMP = [0x3C4C60, 0x9AA8B8, 0xEAD27C, 0xFF9838, 0xFF4B55, 0xD6C29A, 0xC09050, 0xA0683A]


def R(name, lat, lon, half, places, home):
    h = next(p for p in places if p[0] == home) if places else home
    return Region(view(name, lat, lon, half, places), h)


PORTLAND = ("PORTLAND", 43.66, -70.26)
REGIONS = [
    R("N AMERICA", 47.0, -98.0, 1800, [
        ("PORTLAND", 43.66, -70.26), ("SEATTLE", 47.61, -122.33), ("LOS ANGELES", 34.05, -118.24),
        ("DENVER", 39.74, -104.99), ("CHICAGO", 41.88, -87.63), ("DALLAS", 32.78, -96.80),
        ("WINNIPEG", 49.90, -97.14), ("EDMONTON", 53.55, -113.49), ("YELLOWKNIFE", 62.45, -114.37),
        ("ATLANTA", 33.75, -84.39), ("MONTREAL", 45.50, -73.57), ("CHURCHILL", 58.77, -94.17),
        ("MINNEAPOLIS", 44.98, -93.27), ("PHOENIX", 33.45, -112.07)], "PORTLAND"),
    R("NORTHEAST", 43.66, -70.26, 400, None, PORTLAND),
    R("MAINE", 45.2, -69.0, 200, None, PORTLAND),
    R("CANADA", 56.0, -100.0, 1500, [
        ("PORTLAND", 43.66, -70.26), ("VANCOUVER", 49.28, -123.12), ("EDMONTON", 53.55, -113.49),
        ("WINNIPEG", 49.90, -97.14), ("YELLOWKNIFE", 62.45, -114.37), ("MONTREAL", 45.50, -73.57),
        ("CHURCHILL", 58.77, -94.17), ("TORONTO", 43.65, -79.38), ("WHITEHORSE", 60.72, -135.06),
        ("IQALUIT", 63.75, -68.52), ("FORT MCMURRAY", 56.73, -111.38), ("CHICAGO", 41.88, -87.63)], "PORTLAND"),
    R("WEST", 42.0, -117.0, 900, [
        ("DENVER", 39.74, -104.99), ("SEATTLE", 47.61, -122.33), ("PORTLAND OR", 45.52, -122.68),
        ("SAN FRANCISCO", 37.77, -122.42), ("LOS ANGELES", 34.05, -118.24), ("BOISE", 43.62, -116.20),
        ("SALT LAKE CITY", 40.76, -111.89), ("PHOENIX", 33.45, -112.07), ("RENO", 39.53, -119.81),
        ("CALGARY", 51.05, -114.07), ("BILLINGS", 45.78, -108.50)], "DENVER"),
    R("TROPICAL ATL", 18.0, -42.0, 2200, [
        ("SAN JUAN", 18.47, -66.11), ("DAKAR", 14.72, -17.47), ("CAPE VERDE", 14.93, -23.51),
        ("BARBADOS", 13.10, -59.61), ("BERMUDA", 32.30, -64.78), ("CANARY IS", 28.12, -15.43),
        ("NOUADHIBOU", 20.94, -17.04), ("CAYENNE", 4.92, -52.31), ("AZORES", 38.70, -27.20)], "SAN JUAN"),
    R("SAHARA", 22.0, 5.0, 1500, [
        ("DAKAR", 14.72, -17.47), ("ALGIERS", 36.75, 3.06), ("TIMBUKTU", 16.77, -3.01), ("NIAMEY", 13.51, 2.11),
        ("TRIPOLI", 32.89, 13.19), ("MARRAKESH", 31.63, -7.99), ("CANARY IS", 28.12, -15.43),
        ("TAMANRASSET", 22.79, 5.52), ("NDJAMENA", 12.13, 15.06), ("LAGOS", 6.52, 3.38)], "DAKAR"),
    R("CARIBBEAN", 20.0, -74.0, 900, [
        ("SAN JUAN", 18.47, -66.11), ("MIAMI", 25.76, -80.19), ("HAVANA", 23.11, -82.37),
        ("SANTO DOMINGO", 18.49, -69.93), ("KINGSTON", 17.97, -76.79), ("BARBADOS", 13.10, -59.61),
        ("NASSAU", 25.05, -77.35), ("CARACAS", 10.49, -66.88)], "SAN JUAN"),
    R("EUROPE", 48.0, 5.0, 1300, [
        ("LONDON", 51.51, -0.13), ("PARIS", 48.86, 2.35), ("MADRID", 40.42, -3.70), ("ROME", 41.90, 12.50),
        ("BERLIN", 52.52, 13.40), ("ALGIERS", 36.75, 3.06), ("LISBON", 38.72, -9.14), ("OSLO", 59.91, 10.75),
        ("ATHENS", 37.98, 23.73), ("WARSAW", 52.23, 21.01)], "LONDON"),
]


def classes(pm: np.ndarray, dust: np.ndarray) -> np.ndarray:
    pm, dust = np.nan_to_num(pm), np.nan_to_num(dust)
    sc = np.searchsorted(SMOKE_BREAK, pm, side="right")
    dc = 4 + np.searchsorted(DUST_BREAK, dust, side="right")
    return np.where((dust >= DUST_BREAK[0]) & (dust >= pm), dc, sc).astype(np.uint8)


class Smoke(ff.Feed):
    id = "smoke"
    regions = REGIONS
    steps = [0, 6, 12, 24, 48]
    hours = 56
    refresh = 4 * 3600
    status = "CAMS"

    async def fetch(self, http, pts, budget):
        air = await ff.om_fetch(http, ff.AIR, pts, budget, {"forecast_hours": self.hours}, ["pm2_5", "dust"],
                                "sensecap-smoke/0.1")
        wind = await ff.om_fetch(http, ff.FORECAST, pts, budget, {"forecast_hours": self.hours, "wind_speed_unit": "mph"},
                                 ["wind_speed_10m", "wind_direction_10m"], "sensecap-smoke/0.1")
        # both series start at the current hour; keep the shorter length
        n = min(len(air["time"]), len(wind["time"]))
        cut = lambda rows: [r[:n] for r in rows]
        return {"time": air["time"][:n], "pm25": cut(air["pm2_5"]), "dust": cut(air["dust"]),
                "spd": cut(wind["wind_speed_10m"]), "dir": cut(wind["wind_direction_10m"])}

    def field(self, v, g):
        u, w = ff.uv(np.nan_to_num(g["spd"]), np.nan_to_num(g["dir"]), towards=False)
        return ff.byte(u), ff.byte(w), classes(g["pm25"], g["dust"])

    def meta(self, v, g, home):
        name = self.regions[v].home[0]
        pm, du = home.get("pm25"), home.get("dust")
        if pm is None or not np.isfinite(pm):
            line1, c = f"{name} NO DATA", 0
        else:
            c = int(classes(np.array([pm]), np.array([du if du is not None else 0]))[0])
            line1 = f"{name} DUST {du:.0f}" if c >= 5 else f"{name} PM2.5 {pm:.0f}"
        pm_all, du_all = np.nan_to_num(g["pm25"]), np.nan_to_num(g["dust"])
        if du_all.max() >= DUST_BREAK[0] and du_all.max() >= pm_all.max():
            i = int(np.argmax(du_all))
            wh = ff.where_node(self, v, i)
            line2 = ff.first_fit([f"DUST {du_all[i]:.0f} UG/M3  {wh}", f"DUST {du_all[i]:.0f}  {wh}",
                                  f"MOST DUST {du_all[i]:.0f} UG/M3"])
        else:
            i = int(np.argmax(pm_all))
            wh = ff.where_node(self, v, i)
            line2 = ff.first_fit([f"PM2.5 {pm_all[i]:.0f} UG/M3  {wh}", f"PM2.5 {pm_all[i]:.0f}  {wh}",
                                  f"MOST PM2.5 {pm_all[i]:.0f} UG/M3"])
        return line1, line2, c


FEED = Smoke()

if __name__ == "__main__":
    ff.main(FEED)
