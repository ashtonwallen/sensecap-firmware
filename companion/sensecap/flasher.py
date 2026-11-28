"""SenseCAP Flasher: pick a firmware, install it on the SenseCAP Indicator over Wi-Fi.

Run: uv run python -m sensecap.flasher          (the app)
     uv run python -m sensecap.flasher --list   (where the screen is and what's on it)

It builds the firmware if its source changed, uploads it over Wi-Fi (USB if the screen
can't be found), records it as active, and makes sure the login service runs its PC side.
"""
import argparse
import ctypes
import json
import os
import queue
import shutil
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

from . import ROOT, STATE

CATALOG = ROOT / "flasher" / "catalog.json"
LOG = ROOT / "docs" / "flash-log.md"
STARTUP = Path(os.environ.get("APPDATA", "")) / "Microsoft" / "Windows" / "Start Menu" / "Programs" / "Startup"
SHORTCUT = STARTUP / "SenseCAP service.lnk"
NO_WINDOW = 0x08000000 if os.name == "nt" else 0


CATEGORIES = ["Dashboards", "Live", "Media", "Pets", "Scenes", "Stories"]


def firmwares() -> list[dict]:
    return json.loads(CATALOG.read_text(encoding="utf-8"))["firmwares"]


def yaml_path(fw: dict) -> Path:
    p = Path(fw["yaml"])
    return p if p.is_absolute() else ROOT / p


def load_state() -> dict:
    try:
        return json.loads(STATE.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def save_state(**changes):
    s = load_state()
    s.update(changes)
    STATE.write_text(json.dumps(s, indent=2), encoding="utf-8")


def pc_address() -> str:
    """This PC's LAN address, the one the screen can reach (for the door camera relay)."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.connect(("192.168.0.1", 80))
        return s.getsockname()[0]


def resolve(host: str) -> str | None:
    try:
        return socket.gethostbyname(host)
    except OSError:
        return None


def find_screen() -> tuple[str | None, str | None]:
    """(address, firmware id) of the screen on the network, trying the active firmware first."""
    st = load_state()
    order = sorted(firmwares(), key=lambda f: f["id"] != st.get("active"))
    for fw in order:
        ip = resolve(fw["host"] + ".local")
        if ip:
            return ip, fw["id"]
    ip = st.get("last_ip")
    if ip:
        try:
            with socket.create_connection((ip, 6053), timeout=2):
                return ip, None
        except OSError:
            pass
    return None, None


def usb_port() -> str | None:
    try:
        from serial.tools import list_ports
    except ImportError:
        return None
    for p in list_ports.comports():
        if p.vid == 0x1A86:  # CH340 on the ESP32-S3 side (the RP2040 side is Seeed's 0x2886)
            return p.device
    return None


def esphome() -> str:
    exe = shutil.which("esphome")
    if not exe:
        raise RuntimeError("esphome isn't on PATH (uv tool install esphome)")
    return exe


def built_image(fw: dict) -> Path:
    y = yaml_path(fw)
    for name in (fw["host"], fw["id"]):
        p = y.parent / ".esphome" / "build" / name / ".pioenvs" / name / "firmware.bin"
        p2 = y.parent / ".esphome" / "build" / name / "build" / f"{name}.bin"
        for q in (p, p2):
            if q.exists():
                return q
    return y.parent / ".esphome" / "missing.bin"


def stale(fw: dict, pc: str) -> bool:
    img = built_image(fw)
    if not img.exists() or load_state().get("built_for", {}).get(fw["id"]) != pc:
        return True
    newest = max(p.stat().st_mtime for p in yaml_path(fw).parent.iterdir()
                 if p.suffix in (".yaml", ".h") and p.is_file())
    return newest > img.stat().st_mtime


def run(cmd: list[str], cwd: Path, say, timeout=1800) -> None:
    say("$ " + " ".join(Path(c).name if i == 0 else c for i, c in enumerate(cmd)))
    p = subprocess.Popen(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                         creationflags=NO_WINDOW, text=True, encoding="utf-8", errors="replace",
                         env={**os.environ, "PYTHONUNBUFFERED": "1"})
    keep = ("ERROR", "error:", "Successfully", "OTA successful", "Uploading", "RAM:", "Flash:", "Compiling", "WARNING")
    start = time.time()
    for line in p.stdout:
        for part in line.replace("\r", "\n").splitlines():
            if any(k in part for k in keep):
                say("  " + part.strip()[:160])
        if time.time() - start > timeout:
            p.kill()
            raise RuntimeError("timed out")
    if p.wait() != 0:
        raise RuntimeError(f"{Path(cmd[0]).name} failed (exit {p.returncode})")


def service_running() -> bool:
    try:
        with socket.create_connection(("127.0.0.1", 47618), timeout=1):
            return True
    except OSError:
        return False


def pythonw() -> str:
    exe = Path(sys.executable)
    w = exe.with_name("pythonw.exe")
    return str(w if w.exists() else exe)


def start_service():
    if not service_running():
        subprocess.Popen([pythonw(), "-m", "sensecap.service"], cwd=ROOT / "companion",
                         creationflags=NO_WINDOW | 0x00000008, close_fds=True)  # DETACHED_PROCESS


def set_autostart(on: bool):
    if not on:
        SHORTCUT.unlink(missing_ok=True)
        return
    ps = (f"$s=(New-Object -ComObject WScript.Shell).CreateShortcut('{SHORTCUT}');"
          f"$s.TargetPath='{pythonw()}';$s.Arguments='-m sensecap.service';"
          f"$s.WorkingDirectory='{ROOT / 'companion'}';$s.Description='Runs the PC side of the SenseCAP screen';$s.Save()")
    subprocess.run(["powershell", "-NoProfile", "-Command", ps], check=True, creationflags=NO_WINDOW)


def log_line(text: str):
    LOG.parent.mkdir(exist_ok=True)
    if not LOG.exists():
        LOG.write_text("# Flash log\n\n", encoding="utf-8")
    with LOG.open("a", encoding="utf-8") as f:
        f.write(f"- {time.strftime('%Y-%m-%d %H:%M')} {text}\n")


def set_brightness(pct: int, ip: str | None = None) -> None:
    """Sets the screen's backlight (the firmware's 'Backlight' light) and remembers the level."""
    import asyncio
    import inspect
    from aioesphomeapi import APIClient
    from .common import secret

    pct = max(5, min(100, int(pct)))
    save_state(brightness=pct)
    ip = ip or find_screen()[0]
    if not ip:
        raise RuntimeError("Can't find the screen on Wi-Fi.")

    async def go():
        client = APIClient(ip, 6053, None, noise_psk=secret("api_key"), client_info="sensecap-flasher")
        await client.connect(login=True)
        try:
            entities, _ = await client.list_entities_services()
            light = next((e for e in entities if getattr(e, "object_id", "") == "backlight"
                          or getattr(e, "name", "") == "Backlight"), None)
            if light is None:
                raise RuntimeError("this firmware has no Backlight control")
            r = client.light_command(light.key, state=True, brightness=pct / 100)
            if inspect.isawaitable(r):
                await r
            await asyncio.sleep(0.5)
        finally:
            await client.disconnect()

    asyncio.run(go())


def install(fw: dict, say) -> None:
    pc = pc_address()
    y = yaml_path(fw)
    say(f"Installing {fw['name']}")
    if stale(fw, pc):
        say("Building (first build of a firmware takes ~10 min, later ones ~1 min)...")
        run([esphome(), "-s", "pc_host", pc, "compile", y.name], y.parent, say)
        built = load_state().get("built_for", {})
        built[fw["id"]] = pc
        save_state(built_for=built)
    else:
        say("Build is up to date.")
    ip, on_screen = find_screen()
    if ip:
        say(f"Screen found at {ip}" + (f" (running {on_screen})" if on_screen else ""))
        target = ip
    else:
        target = usb_port()
        if not target:
            raise RuntimeError("Can't find the screen on Wi-Fi or USB. Is it powered and on the network?")
        say(f"Screen not on Wi-Fi; using USB {target}")
    save_state(active=None)  # stop the old PC side so it doesn't talk to the new firmware
    run([esphome(), "upload", y.name, "--device", target], y.parent, say, timeout=600)
    say("Waiting for it to come back...")
    for _ in range(45):
        ip = resolve(fw["host"] + ".local")
        if ip:
            break
        time.sleep(2)
    save_state(active=fw["id"], last_ip=ip or load_state().get("last_ip"))
    if ip:
        try:  # a new firmware starts at 100%; put back the level picked in the flasher
            set_brightness(load_state().get("brightness", 100), ip)
        except Exception as exc:
            say(f"Couldn't set brightness: {exc}")
    start_service()
    log_line(f"installed {fw['name']}" + (f" ({ip})" if ip else " (not seen on Wi-Fi yet)"))
    say(f"{fw['name']} is on the screen." + ("" if ip else " It hasn't shown up on Wi-Fi yet; give it a minute."))


# ---- window -------------------------------------------------------------------------

def app():
    import tkinter as tk
    from tkinter import ttk

    root = tk.Tk()
    root.title("SenseCAP Flasher")
    try:
        root.iconbitmap(default=str(ROOT / "flasher" / "icon.ico"))
    except Exception:
        pass
    root.geometry("800x600")
    root.minsize(640, 420)
    msgs: queue.Queue = queue.Queue()
    busy = {"on": False}

    left = ttk.Frame(root, padding=10)
    left.pack(side="left", fill="y")
    right = ttk.Frame(root, padding=10)
    right.pack(side="left", fill="both", expand=True)

    ttk.Label(left, text="Firmware").pack(anchor="w")
    lst = ttk.Treeview(left, show="tree", selectmode="browse", height=18)
    lst.column("#0", width=210)
    lst.pack(fill="y", expand=True)
    fws = firmwares()
    by_id = {fw["id"]: fw for fw in fws}
    for cat in CATEGORIES + sorted({fw.get("category", "Other") for fw in fws} - set(CATEGORIES)):
        members = [fw for fw in fws if fw.get("category", "Other") == cat]
        if not members:
            continue
        lst.insert("", "end", "cat:" + cat, text=cat, open=True)
        for fw in members:
            lst.insert("cat:" + cat, "end", fw["id"], text=fw["name"])

    def chosen():
        sel = lst.selection()
        return by_id.get(sel[0]) if sel else None

    title = ttk.Label(right, text="", font=("Segoe UI", 14, "bold"))
    title.pack(anchor="w")
    about = ttk.Label(right, text="", wraplength=480, justify="left")
    about.pack(anchor="w", pady=(4, 10))
    row = ttk.Frame(right)
    row.pack(anchor="w", fill="x")
    btn = ttk.Button(row, text="Install on screen")
    btn.pack(side="left")
    status = ttk.Label(row, text="")
    status.pack(side="left", padx=10)
    auto = tk.BooleanVar(value=SHORTCUT.exists())
    ttk.Checkbutton(right, text="Run the screen's PC side at login (no window)", variable=auto,
                    command=lambda: set_autostart(auto.get())).pack(anchor="w", pady=8)
    bright_row = ttk.Frame(right)
    bright_row.pack(anchor="w", fill="x", pady=(0, 8))
    ttk.Label(bright_row, text="Brightness").pack(side="left")
    level = tk.IntVar(value=load_state().get("brightness", 100))
    level_text = ttk.Label(bright_row, text=f"{level.get()}%", width=5)
    ttk.Scale(bright_row, from_=5, to=100, orient="horizontal", length=240,
              command=lambda v: (level.set(round(float(v))), level_text.config(text=f"{level.get()}%")),
              variable=level).pack(side="left", padx=8)
    level_text.pack(side="left")
    bright_btn = ttk.Button(bright_row, text="Set")
    bright_btn.pack(side="left", padx=8)

    def apply_brightness():
        pct = level.get()
        bright_btn.state(["disabled"])

        def work():
            try:
                set_brightness(pct)
                say(f"Brightness {pct}%")
            except Exception as exc:
                say(f"Brightness not set: {exc}")
            finally:
                root.after(0, lambda: bright_btn.state(["!disabled"]))

        threading.Thread(target=work, daemon=True).start()

    bright_btn.config(command=apply_brightness)
    out = tk.Text(right, height=14, font=("Consolas", 9), state="disabled", wrap="word")
    out.pack(fill="both", expand=True)

    def say(text):
        msgs.put(text)

    def refresh_status():
        st = load_state()
        name = next((f["name"] for f in fws if f["id"] == st.get("active")), None)
        svc = "running" if service_running() else "not running"
        status.config(text=f"On screen: {name or 'unknown'}   PC side: {svc}")

    def pick(_=None):
        fw = chosen()
        if not fw:
            return
        title.config(text=fw["name"])
        about.config(text=fw["about"])

    def go():
        fw = chosen()
        if not fw or busy["on"]:
            return
        busy["on"] = True
        btn.state(["disabled"])

        def work():
            try:
                install(fw, say)
            except Exception as exc:
                say(f"Stopped: {exc}")
                log_line(f"failed to install {fw['name']}: {exc}")
            finally:
                busy["on"] = False
                msgs.put(None)

        threading.Thread(target=work, daemon=True).start()

    def pump():
        while not msgs.empty():
            m = msgs.get()
            if m is None:
                btn.state(["!disabled"])
                refresh_status()
                continue
            out.config(state="normal")
            out.insert("end", m + "\n")
            out.see("end")
            out.config(state="disabled")
        root.after(150, pump)

    lst.bind("<<TreeviewSelect>>", pick)
    btn.config(command=go)
    active_id = load_state().get("active")
    first = active_id if active_id in by_id else fws[0]["id"]
    lst.selection_set(first)
    lst.see(first)
    pick()
    refresh_status()
    pump()
    root.mainloop()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--list", action="store_true", help="print where the screen is and what's on it")
    ap.add_argument("--install", metavar="ID", help="install a firmware without the window")
    ap.add_argument("--brightness", type=int, metavar="PCT", help="set the screen's backlight (5-100)")
    args = ap.parse_args()
    if args.brightness is not None:
        set_brightness(args.brightness)
        print(f"Brightness {max(5, min(100, args.brightness))}%")
    elif args.list:
        ip, fw = find_screen()
        print(json.dumps({"screen": ip, "running": fw, "state": load_state(), "service": service_running(),
                          "autostart": SHORTCUT.exists(), "pc": pc_address()}, indent=2))
    elif args.install:
        fw = next(f for f in firmwares() if f["id"] == args.install)
        install(fw, print)
    else:
        app()


if __name__ == "__main__":
    main()
