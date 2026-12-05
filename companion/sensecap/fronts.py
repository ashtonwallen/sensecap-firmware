"""Feeds the Fronts firmware (fronts.yaml): 10 m wind particles coloured by the 2 m air temperature, so fronts
show as colour edges moving across the map. Same 16 regions as Wind (wind.py).

Source (free, no key): Open-Meteo forecast API, hourly `temperature_2m` (F), `wind_speed_10m` and
`wind_direction_10m` (mph, direction the wind comes from). Each region is a 16x14 grid plus the home point; only
the region on screen is fetched, then every three hours while it stays up: about 1,800 point-calls a day.
Steps: now, +3, +6, +9, +12, +18, +24 h. Lines: see flowfeed.py; field bytes per node are east and north wind
in mph (+128) and the temperature in F + 60. The bottom lines give the home point's temperature and wind, and
the range of temperatures in view with the place where it changes fastest.

Run: uv run python -m sensecap.fronts [--host sensecap-fronts.local] [--print] [--once] [--view N]
"""
import numpy as np

from . import flowfeed as ff
from .wind import REGIONS as WIND_REGIONS

BREAK = [5, 20, 32, 45, 58, 70, 82]
RAMP = [0xC59BFF, 0x6F7DFF, 0x3FAEFF, 0x3FE0C8, 0x8FE35A, 0xF4DA4A, 0xFF9838, 0xFF4B55]
REGIONS = [ff.Region(r.view, r.home) for r in WIND_REGIONS]


def sharpest(t: np.ndarray, v) -> tuple[int, float, float]:
    """The node midway across the largest temperature change between nodes two cells (60 px) apart: (node, change
    in F, distance in miles)."""
    g = t.reshape(ff.GH, ff.GW)
    best = (0, 0.0, 0.0)
    for j in range(ff.GH):
        for i in range(ff.GW):
            for dy, dx in ((0, 2), (2, 0), (2, 2), (2, -2)):
                jj, ii = j + dy, i + dx
                if jj >= ff.GH or not 0 <= ii < ff.GW:
                    continue
                d = abs(float(g[jj, ii] - g[j, i]))
                if np.isfinite(d) and d > best[1]:
                    best = ((j + dy // 2) * ff.GW + i + dx // 2, d, ff.CELL * float(np.hypot(dx, dy)) / v.k)
    return best


class Fronts(ff.Feed):
    id = "fronts"
    regions = REGIONS
    steps = [0, 3, 6, 9, 12, 18, 24]
    hours = 30
    refresh = 3 * 3600

    async def fetch(self, http, pts, budget):
        d = await ff.om_fetch(http, ff.FORECAST, pts, budget,
                              {"forecast_hours": self.hours, "wind_speed_unit": "mph", "temperature_unit": "fahrenheit"},
                              ["temperature_2m", "wind_speed_10m", "wind_direction_10m"], "sensecap-fronts/0.1")
        return {"time": d["time"], "temp": d["temperature_2m"], "spd": d["wind_speed_10m"],
                "dir": d["wind_direction_10m"]}

    def field(self, v, g):
        u, w = ff.uv(np.nan_to_num(g["spd"]), np.nan_to_num(g["dir"]), towards=False)
        temp = np.nan_to_num(g["temp"], nan=40.0)
        return ff.byte(u), ff.byte(w), ff.byte(temp + 60, 0, 255, 0)

    def meta(self, v, g, home):
        name = self.regions[v].home[0]
        ht, hs, hd = home.get("temp"), home.get("spd"), home.get("dir")
        if ht is None or not np.isfinite(ht):
            line1, c = f"{name} NO DATA", 0
        else:
            wind = f"{hs:.0f} MPH {ff.dir_name(hd)}" if hs >= 1 else "CALM"
            line1, c = f"{name} {ht:.0f}*F {wind}", ff.classify(ht, BREAK)
            if len(line1) > 25:
                line1 = f"{name} {ht:.0f}*F"
        t = g["temp"]
        lo, hi = np.nanmin(t), np.nanmax(t)
        i, dt, dist = sharpest(t, self.regions[v].view)
        wh = ff.where_node(self, v, i)
        rng = f"{lo:.0f} TO {hi:.0f}*F"
        opts = [f"{rng}  SHARPEST {wh}", f"{rng} SHARPEST {wh}"] if dt >= 8 else []
        line2 = ff.first_fit(opts + [rng])
        return line1, line2, c


FEED = Fronts()

if __name__ == "__main__":
    ff.main(FEED)
