"""Engine Room companion: this PC's load, temperatures, memory, disks, network and top processes.

Reads psutil and nvidia-smi (the same approach as the Services page in desk.py) and sends them to the
sensecap-engine firmware every 1.5 s through its set_engine action. Nothing leaves the local network.

    uv run python -m sensecap.engine                    (send to sensecap-engine.local)
    uv run python -m sensecap.engine --print --once     (print one update and exit)

CPU temperature and case fan speeds are not readable through psutil on Windows; the CPU gauge then shows
load instead and the ventilator follows the GPU fan.
"""
import argparse
import asyncio
import logging
import subprocess
import time

import psutil

from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.engine")
EVERY = 1.5
GROUPS = 8
SKIP = {"system idle process", "idle", "system", "registry", "memory compression", ""}


def gpu() -> list[str] | None:
    """utilisation, temperature, memory used/total (MB), fan %, watts, name; None without an NVIDIA card."""
    try:
        out = subprocess.run(
            ["nvidia-smi", "--query-gpu=utilization.gpu,temperature.gpu,memory.used,memory.total,fan.speed,"
             "power.draw,name", "--format=csv,noheader,nounits"], capture_output=True, text=True, timeout=5,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout
        f = [x.strip() for x in out.strip().splitlines()[0].split(",")]
        if len(f) < 7:
            return None

        def n(s):
            try:
                return f"{float(s):.0f}"
            except ValueError:
                return "-1"
        return [n(f[0]), n(f[1]), n(f[2]), n(f[3]), n(f[4]), n(f[5]),
                clean(f[6].replace("NVIDIA ", "").replace("GeForce ", ""), 30)]
    except Exception:
        return None


def cpu_temp() -> float:
    try:
        temps = psutil.sensors_temperatures()          # Linux/macOS only
    except AttributeError:
        return -1
    for name in ("coretemp", "k10temp", "zenpower", "cpu_thermal"):
        if temps.get(name):
            return max(t.current for t in temps[name])
    return -1


class Stats:
    def __init__(self):
        psutil.cpu_percent(percpu=True)
        self.net = psutil.net_io_counters()
        self.net_t = time.time()
        self.procs: dict[int, psutil.Process] = {}
        self.top: list[tuple[str, float, float]] = []
        self.top_t = 0.0
        self.ncpu = psutil.cpu_count() or 1
        self.gpu: list[str] | None = None
        self.sample_procs()
        self.top_t = 0.0                                # the first pass only primes the counters

    def sample_procs(self):
        """CPU share per process name since the last call, as a percentage of the whole machine."""
        seen, totals = {}, {}
        for p in psutil.process_iter(["pid", "name"]):
            try:
                q = self.procs.get(p.pid) or p
                pct = q.cpu_percent(None) / self.ncpu
                name = (p.info["name"] or "").removesuffix(".exe")
                seen[p.pid] = q
                if name.lower() in SKIP:
                    continue
                c, m = totals.get(name, (0.0, 0.0))
                totals[name] = (c + pct, m + q.memory_info().rss / 2**20)
            except (psutil.Error, OSError):
                continue
        self.procs = seen
        self.top = sorted(((n, c, m) for n, (c, m) in totals.items()), key=lambda r: -r[1])[:3]
        self.top_t = time.time()

    def lines(self) -> str:
        per = psutil.cpu_percent(percpu=True)
        total = sum(per) / len(per)
        g = min(GROUPS, len(per))
        size = len(per) / g
        groups = []
        for i in range(g):
            part = per[round(i * size):round((i + 1) * size)] or [0]
            groups.append(max(part) * 0.5 + sum(part) / len(part) * 0.5)   # a busy thread still shows
        freq = psutil.cpu_freq()
        out = ["\t".join(["cpu", f"{total:.0f}", f"{cpu_temp():.0f}", f"{freq.current if freq else 0:.0f}",
                          str(psutil.cpu_count(logical=False) or 0), str(len(per))] + [f"{v:.0f}" for v in groups])]
        if self.gpu:
            out.append("\t".join(["gpu"] + self.gpu))
        mem = psutil.virtual_memory()
        out.append(f"mem\t{mem.percent:.0f}\t{mem.used / 2**30:.1f}\t{mem.total / 2**30:.1f}")
        n = 0
        for part in psutil.disk_partitions(all=False):
            if n >= 4 or "cdrom" in part.opts or not part.fstype:
                continue
            try:
                du = psutil.disk_usage(part.mountpoint)
            except OSError:
                continue
            letter = part.mountpoint[0].upper() if part.mountpoint[0].isalpha() else "/"
            out.append(f"disk\t{letter}\t{du.percent:.0f}\t{du.free / 2**30:.0f}\t{du.total / 2**30:.0f}")
            n += 1
        now, io = time.time(), psutil.net_io_counters()
        dt = max(0.2, now - self.net_t)
        up = (io.bytes_sent - self.net.bytes_sent) * 8 / 1000 / dt
        down = (io.bytes_recv - self.net.bytes_recv) * 8 / 1000 / dt
        self.net, self.net_t = io, now
        out.append(f"net\t{max(0, up):.0f}\t{max(0, down):.0f}")
        for name, c, m in self.top:
            out.append(f"proc\t{clean(name, 20)}\t{c:.0f}\t{m:.0f}")
        out.append(f"up\t{(now - psutil.boot_time()) / 3600:.1f}")
        return "\n".join(out)


async def run(args):
    screen = None if args.print else Screen(args.host, "set_engine", "sensecap-engine")
    if screen:
        await screen.start()
    st = Stats()
    await asyncio.sleep(1.0)
    sent = 0
    while True:
        t0 = time.time()
        st.gpu = await asyncio.to_thread(gpu)
        if time.time() - st.top_t > 4:
            await asyncio.to_thread(st.sample_procs)
        msg = st.lines()
        if screen:
            if await screen.send(msg):
                sent += 1
                if sent % 400 == 1:
                    log.info("sending (%d so far)", sent)
        else:
            print("----", time.strftime("%H:%M:%S"))
            print(msg)
            if args.once:
                return
        await asyncio.sleep(max(0.2, EVERY - (time.time() - t0)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-engine.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    args = ap.parse_args()
    setup_logging("engine", console=True)
    asyncio.run(run(args))


if __name__ == "__main__":
    main()
