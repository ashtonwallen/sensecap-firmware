"""Grid companion: ISO New England's live power system for the sensecap-grid firmware.

Source: the public JSON that ISO Express (https://www.iso-ne.com/isoexpress/) loads for its own dashboards:
fuel mix, system load with the day's forecast, five-minute prices, CO2 emissions and tie-line flows.
No key or account. ISO-NE's site terms allow personal use and say heavy automated traffic may be throttled,
so this asks for five small documents every three minutes and nothing else. Data: ISO New England Inc.

    uv run python -m sensecap.grid                    (send to sensecap-grid.local)
    uv run python -m sensecap.grid --print --once     (print one update and exit)

Lines sent through the set_grid action (tab-separated):
    sys    demand_mw  HH:MM  peak_mw  peak_hour  generation_mw
    price  hub  maine                      ($/MWh, five-minute real-time)
    co2    lb_per_mwh  tonnes_per_min
    fuel   KEY  mw  marginal(0/1)          KEY: GAS NUC HYD WND SOL BIO OIL COL OTH
    tie    QC|NB|NY  mw                    (positive = flowing into New England)
    load   48 half-hourly MW values, comma-separated, empty after now
    fc     24 hourly forecast MW values
"""
import argparse
import asyncio
import json
import logging
import time
from datetime import datetime
from zoneinfo import ZoneInfo

import httpx

from . import LOGS
from .common import Screen, setup_logging

log = logging.getLogger("sensecap.grid")
UA = {"User-Agent": "sensecap-companion/0.1"}
PAGE = "https://www.iso-ne.com/isoexpress/"
WS = "https://www.iso-ne.com/ws/wsclient"
EVERY = 180
TZ = ZoneInfo("America/New_York")
CACHE = LOGS / "grid_last.json"

FUELS = {"Natural Gas": "GAS", "Nuclear": "NUC", "Hydro": "HYD", "Wind": "WND", "Solar": "SOL", "Wood": "BIO",
         "Refuse": "BIO", "Landfill Gas": "BIO", "Oil": "OIL", "Coal": "COL"}
ORDER = ["GAS", "NUC", "HYD", "WND", "SOL", "BIO", "OIL", "COL", "OTH"]
# Interface names as ISO-NE lists them -> neighbour.
TIES = {"SALBRYNB": "NB", "HQ_P1_P2": "QC", "HQHIGATE": "QC", "HQMRL_RD": "QC", "ROSETON": "NY",
        "SHOREHAM": "NY", "NRTHPORT": "NY"}


class Iso:
    def __init__(self, http: httpx.AsyncClient):
        self.http = http
        self.cookie_at = 0.0
        self.tie_ids: dict[str, str] = {}     # location id -> QC/NB/NY, learned from the price list

    async def ask(self, kind: str, **extra) -> object:
        if time.time() - self.cookie_at > 3000:
            await self.http.get(PAGE, headers=UA, timeout=40)       # sets the session cookie
            self.cookie_at = time.time()
        day = datetime.now(TZ).strftime("%m/%d/%Y")
        form = {"_nstmp_requestType": kind, "_nstmp_startDate": day, "_nstmp_endDate": day,
                "_nstmp_twodays": "false"} | {f"_nstmp_{k}": v for k, v in extra.items()}
        r = await self.http.post(WS, data=form, headers=UA, timeout=40)
        if r.status_code in (401, 403):
            self.cookie_at = 0
        r.raise_for_status()
        return r.json()[0]["data"]

    async def snapshot(self) -> dict:
        s: dict = {"at": time.time()}
        mix = (await self.ask("fuelmix"))["GenFuelMixes"]["GenFuelMix"]
        latest = max(m["BeginDate"] for m in mix)
        fuels, marginal, imports = {}, set(), 0.0
        for m in mix:
            if m["BeginDate"] != latest:
                continue
            if m["FuelCategory"] == "Net Imports":
                imports = float(m["GenMw"])
                continue
            key = FUELS.get(m["FuelCategory"], "OTH")
            fuels[key] = fuels.get(key, 0.0) + float(m["GenMw"])
            if m.get("MarginalFlag") == "Y":
                marginal.add(key)
        s["fuels"], s["marginal"], s["imports"] = fuels, sorted(marginal), imports

        load = await self.ask("systemload", forecast="true", actual="true", cleared="false", priorDay="false",
                              inclPumpLoad="true", inclBtmPv="true")
        act = [(datetime.fromisoformat(a["BeginDate"]), float(a["Mw"])) for a in load.get("actual", [])]
        half = [None] * 48
        for t, mw in act:
            half[t.hour * 2 + t.minute // 30] = mw           # the last reading in each half hour wins
        s["half"] = half
        s["demand"] = act[-1][1] if act else None
        s["demand_at"] = act[-1][0].strftime("%H:%M") if act else ""
        fc = [None] * 24
        for f in load.get("forecast", []):
            fc[datetime.fromisoformat(f["BeginDate"]).hour] = float(f["Mw"])
        s["fc"] = fc

        prices = (await self.ask("fiveminlmplist"))["prices"]
        for p in prices:
            name, lid = p["Location"]["$"], p["Location"]["@LocId"]
            if name == ".H.INTERNAL_HUB":
                s["hub"] = float(p["LMP"])
            elif name == ".Z.MAINE":
                s["maine"] = float(p["LMP"])
            for frag, side in TIES.items():
                if frag in name:
                    self.tie_ids[lid] = side

        try:
            em = await self.ask("emissions")
            s["co2_tpm"] = float(max(em, key=lambda e: e["BeginDateMs"])["Total"]) if em else None
        except Exception as exc:
            log.info("emissions: %s", exc)
            s["co2_tpm"] = None

        ties = {}
        try:
            zones = {f"zone{i}": lid for i, lid in enumerate(self.tie_ids)}
            flows = await self.ask("externalflow", **zones) if zones else {}
            for lid, rows in flows.items():
                if rows and lid in self.tie_ids:
                    side = self.tie_ids[lid]
                    ties[side] = ties.get(side, 0.0) - float(rows[-1]["Actual"])   # ISO-NE: negative = import
        except Exception as exc:
            log.info("tie flows: %s", exc)
        s["ties"] = ties
        return s


def lines(s: dict) -> str:
    gen = sum(s["fuels"].values())
    fc = s.get("fc") or []
    known = [(v, h) for h, v in enumerate(fc) if v]
    peak, peak_h = max(known) if known else (0, 0)
    out = [f"sys\t{s.get('demand') or 0:.0f}\t{s.get('demand_at', '')}\t{peak:.0f}\t{peak_h}\t{gen:.0f}"]
    out.append(f"price\t{s.get('hub', 0):.2f}\t{s.get('maine', 0):.2f}")
    if s.get("co2_tpm") and gen > 0:
        out.append(f"co2\t{s['co2_tpm'] * 60 / gen * 2204.62:.0f}\t{s['co2_tpm']:.1f}")
    for key in ORDER:
        if key in s["fuels"] or key in ("GAS", "NUC", "HYD", "WND", "SOL", "BIO", "OIL"):
            out.append(f"fuel\t{key}\t{s['fuels'].get(key, 0):.0f}\t{1 if key in s['marginal'] else 0}")
    ties = dict(s.get("ties") or {})
    if not ties and s.get("imports"):
        ties = {"ALL": s["imports"]}                       # tie detail missing: one combined figure
    for side, mw in ties.items():
        out.append(f"tie\t{side}\t{mw:.0f}")
    out.append("load\t" + ",".join("" if v is None else f"{v:.0f}" for v in s.get("half", [])))
    out.append("fc\t" + ",".join("" if v is None else f"{v:.0f}" for v in fc))
    return "\n".join(out)


async def run(args):
    screen = None if args.print else Screen(args.host, "set_grid", "sensecap-grid")
    if screen:
        await screen.start()
    last, last_fetch, last_send = None, 0.0, 0.0
    try:
        last = json.loads(CACHE.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        pass
    async with httpx.AsyncClient(follow_redirects=True) as http:
        iso = Iso(http)
        while True:
            if time.time() - last_fetch >= EVERY:
                last_fetch = time.time()
                try:
                    last = await iso.snapshot()
                    LOGS.mkdir(exist_ok=True)
                    CACHE.write_text(json.dumps(last), encoding="utf-8")
                    log.info("demand %.0f MW, hub $%.2f", last.get("demand") or 0, last.get("hub", 0))
                except Exception as exc:
                    log.warning("ISO-NE fetch failed: %s", exc)
            fresh = last and time.time() - last["at"] < 3600
            if args.print:
                print(lines(last) if fresh else "no data")
                if args.once:
                    return
                await asyncio.sleep(EVERY)
                continue
            # resend every 30 s so a freshly booted screen fills quickly; stale data is not sent
            if fresh and time.time() - last_send >= 30 and await screen.send(lines(last)):
                last_send = time.time()
            await asyncio.sleep(2)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-grid.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    args = ap.parse_args()
    setup_logging("grid", console=True)
    asyncio.run(run(args))


if __name__ == "__main__":
    main()
