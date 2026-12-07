"""Preview PNGs of Plane Spotter's overhead alert: real traffic around Portland now (python -m sensecap.planes
--print --once), plus one made-up aircraft (a B712, JBU1234, 3,200 ft, 220 kt) placed to pass over home in about a
minute, since a real overhead pass may be hours away. Runs firmware/planes.h on the PC (see fw_sim.py) and saves
logs/previews/planes_ovh_*.png: the map at 25 and 10 nm, the Daylight theme, the approach view, and the alert
turned off; then the window alert for the same aircraft, and that alert turned off. Home is SDR Multitool's station (or --home LAT,LON), as for the companion.

Run from companion/:  uv run python tools/planes_preview.py
"""
import argparse
import math
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, LOGS  # noqa: E402
from sensecap import planes as pl  # noqa: E402


def live_message() -> str:
    r = subprocess.run([sys.executable, "-m", "sensecap.planes", "--print", "--once"], capture_output=True,
                       text=True, timeout=180, cwd=Path(__file__).resolve().parents[1])
    out = r.stdout.split("\n", 1)[1] if r.stdout.startswith("----") else r.stdout
    return out.strip()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--home")
    ap.add_argument("--out", default=str(LOGS / "previews"))
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    home = pl.load_home(a.home)
    if not home:
        raise SystemExit("no home")
    msg = live_message()
    lines = msg.split("\n")
    real_ovh = [ln for ln in lines if ln.startswith("ovh\t")]
    print(f"live: {lines[0]!r}, {sum(ln.startswith('ac') for ln in lines)} aircraft, {len(real_ovh)} overhead now")
    # the made-up aircraft: 70 s out, 0.3 nm to the side, heading 315
    hx, hy = pl.xy(home[0], home[1])
    trk, gs, t = 315.0, 220.0, 70.0
    v = gs / 3600
    ux, uy = math.sin(math.radians(trk)), math.cos(math.radians(trk))
    sx, sy = hx - ux * v * t + uy * 0.3, hy - uy * v * t - ux * 0.3
    now = time.time()
    p = {"hex": "a1b2c3", "callsign": "JBU1234", "x": sx, "y": sy, "track": trk, "gs": gs, "alt": 3200, "vr": 0,
         "ground": False, "type": "B712", "pos_time": now}
    w = pl.OverheadWatch(home)
    ovh = w.lines([p], now)
    print("made-up:", ovh)
    ac = ("ac\tA1B2C3\tJBU1234\t%.3f\t%.3f\t3200\t220\t315\t0\t0.0\tN\t0\t\t\tN592JB\tB712\tBOEING 717-200\tJETBLUE\t"
          "BOS\tBWI\tBOSTON\tBALTIMORE\tSDR\t%.1f\tA3\tN\t\t\t\t" % (sx, sy, math.hypot(sx, sy)))
    head = lines[0]
    body = [ln for ln in lines[1:] if not ln.startswith("ovh\t")]
    full = "\n".join([head] + ovh + real_ovh + [ac] + body)
    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        exe = fw_sim.compile_sim(work, FIRMWARE, "planes.h", "planes", frame_ms=150)
        m = work / "m.txt"
        m.write_bytes(full.encode("ascii", "replace"))
        shots = ["planes_ovh_25nm", "planes_ovh_10nm", "planes_ovh_daylight", "planes_ovh_approach", "planes_ovh_off"]
        script = [f"msg {m}", "run 2000", f"snap {work / shots[0]}.raw",
                  "swipe 240 100 240 250", "run 600", f"msg {m}", "run 1500", f"snap {work / shots[1]}.raw",
                  "hold 240 200", "hold 240 200", "hold 240 200", "hold 240 200", "hold 240 200", f"msg {m}",
                  "run 2500", f"snap {work / shots[2]}.raw", "hold 240 200", "swipe 240 100 240 250",
                  f"msg {m}", "run 2000", f"snap {work / shots[3]}.raw", "swipe 240 250 240 100", f"msg {m}",
                  "tap 40 15", "run 600", f"snap {work / shots[4]}.raw"]
        fw_sim.run_script(exe, work, script)
        # the window alert for the same aircraft: its plate takes over; tap the clock to turn it off
        ww = pl.WindowWatch()
        ww.take([{"id": 1, "ts": now, "kind": "in_view",
                  "data": {"icao": "a1b2c3", "callsign": "JBU1234", "eta_s": 25, "phase": "landing"}}], now)
        mw = work / "mw.txt"
        mw.write_bytes("\n".join([head] + ww.lines(now) + ovh + real_ovh + [ac] + body).encode("ascii", "replace"))
        wshots = ["planes_win_25nm", "planes_win_off"]
        fw_sim.run_script(exe, work, [f"msg {mw}", "run 2000", f"snap {work / wshots[0]}.raw",
                                      "tap 240 15", f"msg {mw}", "run 600", f"snap {work / wshots[1]}.raw"])
        shots += wshots
        for s in shots:
            fw_sim.to_png(work / f"{s}.raw", out / f"{s}.png")
            print("wrote", out / f"{s}.png")


if __name__ == "__main__":
    main()
