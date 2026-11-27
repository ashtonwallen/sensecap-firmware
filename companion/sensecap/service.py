"""Runs the PC side of whatever firmware is on the screen. Started at login, no window.

Reads flasher/state.json ({"active": "<firmware id>"}) and keeps that firmware's companion running,
switching when the flasher installs something else.

Run: pythonw -m sensecap.service      (or python -m sensecap.service --console to watch it)
"""
import argparse
import json
import logging
import os
import socket
import subprocess
import sys
import time
from pathlib import Path

from . import ROOT, STATE
from .common import setup_logging

log = logging.getLogger("sensecap.service")
LOCK_PORT = 47618
PERCH_BRIDGE = Path(r"D:\Projects\Simulations\Perch\bridge")
NO_WINDOW = 0x08000000 if os.name == "nt" else 0


def catalog() -> dict:
    data = json.loads((ROOT / "flasher" / "catalog.json").read_text(encoding="utf-8"))
    return {f["id"]: f for f in data["firmwares"]}


def active() -> str | None:
    try:
        return json.loads(STATE.read_text(encoding="utf-8")).get("active")
    except (OSError, ValueError):
        return None


def command(fw: dict) -> tuple[list[str], dict] | None:
    env = {**os.environ, "PYTHONUNBUFFERED": "1"}
    kind = fw.get("companion")
    if kind == "perch":
        py = PERCH_BRIDGE / ".venv" / "Scripts" / "python.exe"
        env.update(PERCH_HOST=f"{fw['host']}.local", PERCH_QUIET="1")
        return [str(py), str(PERCH_BRIDGE / "perch_bridge.py")], env
    if kind in ("desk", "ticker"):
        return [sys.executable, "-m", f"sensecap.{kind}", "--host", f"{fw['host']}.local"], env
    return None


def single_instance() -> socket.socket | None:
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        s.bind(("127.0.0.1", LOCK_PORT))
        s.listen(1)
        return s
    except OSError:
        return None


def run():
    lock = single_instance()
    if not lock:
        log.info("already running")
        return
    log.info("service started")
    proc: subprocess.Popen | None = None
    current = None
    started = 0.0
    while True:
        want = active()
        if want != current or (proc and proc.poll() is not None and time.time() - started > 10):
            if proc and proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(10)
                except subprocess.TimeoutExpired:
                    proc.kill()
            proc = None
            fw = catalog().get(want or "")
            cmd = command(fw) if fw else None
            if cmd:
                log.info("starting %s companion", fw["name"])
                out = open(ROOT / "logs" / "companion.out", "a", encoding="utf-8")
                proc = subprocess.Popen(cmd[0], env=cmd[1], cwd=ROOT / "companion", stdout=out, stderr=out,
                                        stdin=subprocess.DEVNULL, creationflags=NO_WINDOW)
            elif want != current:
                log.info("%s needs nothing from the PC", fw["name"]) if fw else log.info("nothing on the screen yet")
            current, started = want, time.time()
        time.sleep(2)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--console", action="store_true")
    args = ap.parse_args()
    (ROOT / "logs").mkdir(exist_ok=True)
    if sys.stdout is None:  # pythonw
        sys.stdout = sys.stderr = open(ROOT / "logs" / "service.out", "a", encoding="utf-8")
    setup_logging("service", console=args.console)
    try:
        run()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
