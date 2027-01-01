"""SenseCAP Flasher: pick a firmware, install it on the SenseCAP Indicator over Wi-Fi.

Run: uv run python -m sensecap.flasher          (the app)
     uv run python -m sensecap.flasher --list   (where the screen is and what's on it)

It builds the firmware if its source changed, uploads it over Wi-Fi (USB if the screen
can't be found), records it as active, and makes sure the login service runs its PC side.
"""
import argparse
import asyncio
import ctypes
import errno
import json
import re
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
from .service import LOCK_PORT

CATALOG = ROOT / "flasher" / "catalog.json"
LOG = ROOT / "docs" / "flash-log.md"
STARTUP = Path(os.environ.get("APPDATA", "")) / "Microsoft" / "Windows" / "Start Menu" / "Programs" / "Startup"
SHORTCUT = STARTUP / "SenseCAP service.lnk"
NO_WINDOW = 0x08000000 if os.name == "nt" else 0
STATE_LOCK = threading.Lock()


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
    # Install and brightness/favorite changes can come from different UI threads.
    # Publish complete JSON so a service poll cannot mistake a partial write for active=None.
    with STATE_LOCK:
        s = load_state()
        s.update(changes)
        tmp = STATE.with_name(f".{STATE.name}.{os.getpid()}.tmp")
        try:
            tmp.write_text(json.dumps(s, indent=2), encoding="utf-8")
            tmp.replace(STATE)
        finally:
            tmp.unlink(missing_ok=True)


def pc_address() -> str:
    """This PC's LAN address, the one the screen can reach (for the door camera relay)."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.connect(("192.168.0.1", 80))
        return s.getsockname()[0]


async def _identify(ip, names, key):
    from aioesphomeapi import APIClient, APIConnectionError

    client = APIClient(ip, 6053, None, noise_psk=key, client_info="sensecap-flasher")
    try:
        async with asyncio.timeout(3):
            await client.connect(login=True, log_errors=False)
            info = await client.device_info()
            fw_id = names.get(info.name.lower())
            if fw_id:
                return fw_id, info.mac_address.replace(":", "").lower()
    except (APIConnectionError, OSError, TimeoutError):
        return None
    finally:
        client.force_disconnect()


async def _find_screen(last_ip, names, key, active, expected, timeout):
    from zeroconf import IPVersion, ServiceStateChange
    from zeroconf.asyncio import AsyncServiceBrowser, AsyncZeroconf

    service = "_esphomelib._tcp.local."
    addresses = {last_ip} if last_ip else set()
    pending = {f"{host}.{service}" for host, fw_id in names.items() if fw_id in (expected, active)}
    last_seen = (None, None, None)
    verified_at = float("-inf")

    async def check():
        nonlocal last_seen, verified_at
        ips = tuple(addresses)
        for ip, device in zip(ips, await asyncio.gather(*(_identify(ip, names, key) for ip in ips))):
            if device:
                fw_id, mac = device
                last_seen, verified_at = (ip, fw_id, mac), time.monotonic()
                if expected is None or fw_id == expected:
                    return last_seen
        return None

    def advertised(zeroconf, service_type, name, state_change):
        if state_change != ServiceStateChange.Removed and name.partition(".")[0].lower() in names:
            pending.add(name)

    try:
        async with asyncio.timeout(timeout):
            if found := await check():
                return found
            # A single service browse finds a renamed or readdressed screen, even on a
            # fresh installation. Only authenticate addresses advertised for catalog names.
            async with AsyncZeroconf(ip_version=IPVersion.V4Only) as zc:
                async with AsyncServiceBrowser(zc.zeroconf, service, handlers=[advertised]):
                    while True:
                        queries = list(pending)
                        pending.clear()
                        infos = await asyncio.gather(*(zc.async_get_service_info(service, n, 1100) for n in queries))
                        for info in infos:
                            if info:
                                addresses.update(info.parsed_addresses(IPVersion.V4Only))
                        if found := await check():
                            return found
                        await asyncio.sleep(1)
    except (TimeoutError, OSError):
        pass
    # An old firmware seen just before its reboot is insufficient evidence of rollback.
    return last_seen if time.monotonic() - verified_at < 5 else (None, None, None)


def find_screen(*, expected=None, last_ip=None, timeout=8) -> tuple[str | None, str | None]:
    """Discover a catalog firmware through its encrypted API, within one time budget."""
    from .common import secret

    st = load_state()
    names = {fw["host"].lower(): fw["id"] for fw in firmwares()}
    ip, fw_id, mac = asyncio.run(_find_screen(last_ip or st.get("last_ip"), names, secret("api_key"),
                                               st.get("active"), expected, timeout))
    if ip and (ip, mac) != (st.get("last_ip"), st.get("last_mac")):
        save_state(last_ip=ip, last_mac=mac)
    return ip, fw_id


def local_mac(ip):
    """Windows IP Helper returns the six-byte Ethernet address for a local IPv4 neighbor."""
    if os.name == "nt":
        try:
            addr = ctypes.c_uint32.from_buffer_copy(socket.inet_pton(socket.AF_INET, ip))
            buf = (ctypes.c_uint32 * 2)()
            size = ctypes.c_uint32(ctypes.sizeof(buf))
            result = ctypes.windll.iphlpapi.SendARP(addr, 0, buf, ctypes.byref(size))
            if result == 0 and size.value == 6:
                return bytes(buf)[:6].hex()
        except OSError:
            pass
    return None


def recovery_ip():
    """Safe mode can accept OTA with its native API offline. Only reuse a verified board's address."""
    state = load_state()
    ip, mac = state.get("last_ip"), state.get("last_mac")
    if isinstance(ip, str) and isinstance(mac, str) and re.fullmatch(r"[0-9a-f]{12}", mac):
        if mac != "000000000000" and local_mac(ip) == mac:
            return ip
    return None


def usb_port() -> str | None:
    try:
        from serial.tools import list_ports
    except ImportError:
        return None
    for p in list_ports.comports():
        if p.vid == 0x1A86:  # CH340 on the ESP32-S3 side (the RP2040 side is Seeed's 0x2886)
            return p.device
    return None


def _add_tool_dir() -> None:
    """uv puts esphome in ~/.local/bin (or UV_TOOL_BIN_DIR). The flasher can start with a PATH that lacks it (from a
    shortcut or at login), so add it here; the build script, a child process, gets it too."""
    d = Path(os.environ.get("UV_TOOL_BIN_DIR") or Path.home() / ".local" / "bin")
    parts = os.environ.get("PATH", "").split(os.pathsep)
    if d.is_dir() and not any(p and Path(p) == d for p in parts):
        os.environ["PATH"] = os.pathsep.join([*parts, str(d)])


_add_tool_dir()


def esphome() -> str:
    exe = shutil.which("esphome")
    if not exe:
        raise RuntimeError("esphome isn't on PATH (uv tool install esphome)")
    return exe


def built_image(fw: dict) -> Path:
    y = yaml_path(fw)
    metadata = y.parent / ".esphome" / "storage" / (y.name + ".json")
    try:
        image = Path(json.loads(metadata.read_text(encoding="utf-8-sig"))["firmware_bin_path"])
        if image.is_file():
            return image
    except (OSError, ValueError, KeyError, TypeError):
        pass
    for name in (fw["host"], fw["id"]):
        p = y.parent / ".esphome" / "build" / name / ".pioenvs" / name / "firmware.bin"
        p2 = y.parent / ".esphome" / "build" / name / "build" / f"{name}.bin"
        for q in (p, p2):
            if q.exists():
                return q
    return y.parent / ".esphome" / "missing.bin"


def firmware_sources(yaml: Path) -> set[Path]:
    """Follow this firmware's local ESPHome packages, assets and C++ includes."""
    pending = [yaml.resolve()]
    sources = set()
    while pending:
        path = pending.pop()
        if path in sources:
            continue
        sources.add(path)
        if path.name == "secrets.yaml" or path.suffix not in {".yaml", ".yml", ".h", ".hpp", ".cpp"}:
            continue
        content = path.read_text(encoding="utf-8-sig")
        if path.suffix in {".yaml", ".yml"}:
            for line in content.splitlines():
                line = line.split("#", 1)[0].strip()
                if "!secret " in line:
                    sources.add(yaml.parent / "secrets.yaml")
                tag = re.search(r"(?:^|\s)!include\s+(.+)$", line)
                item = re.fullmatch(r"(?:(?:-\s+)?file:\s*|-\s+)(.+\.(?:h|hpp|cpp|ttf|otf|png|jpg|bin)['\"]?)", line)
                if tag or item:
                    name = (tag or item).group(1).strip("'\" ")
                    if "://" not in name:
                        pending.append((path.parent / name).resolve())
        else:
            for name in re.findall(r'^\s*#\s*include\s*"([^"]+)"', content, re.MULTILINE):
                local = path.parent / name
                if local.is_file():  # Other quoted headers belong to ESPHome or the toolchain.
                    pending.append(local.resolve())
    return sources


def stale(fw: dict, pc: str) -> bool:
    y = yaml_path(fw)
    img = built_image(fw)
    if not img.is_file():
        return True
    receipt = y.parent / ".esphome" / "storage" / (y.name + ".build.json")
    try:
        info = img.stat()
        if receipt.exists():
            record = json.loads(receipt.read_text(encoding="utf-8-sig"))
            if (record["pc_host"] != pc or record["image_size"] != info.st_size
                    or record["image_ms"] != info.st_mtime_ns // 1_000_000):
                return True
            cutoff = record["started_ms"] * 1_000_000
        else:
            if load_state().get("built_for", {}).get(fw["id"]) != pc:
                return True
            cutoff = info.st_mtime_ns
        return any(path.stat().st_mtime_ns > cutoff for path in firmware_sources(y))
    except (OSError, ValueError, KeyError, TypeError):
        return True


def run(cmd: list[str], cwd: Path, say, timeout=1800, on_line=None) -> None:
    say("$ " + " ".join(Path(c).name if i == 0 else c for i, c in enumerate(cmd)))
    p = subprocess.Popen(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                         creationflags=NO_WINDOW, text=True, encoding="utf-8", errors="replace",
                         env={**os.environ, "PYTHONUNBUFFERED": "1"})
    keep = ("ERROR", "error:", "Successfully", "OTA successful", "Uploading", "RAM:", "Flash:", "Compiling", "WARNING")
    start = time.time()
    for line in p.stdout:
        for part in line.replace("\r", "\n").splitlines():
            part = re.sub(r"(?:\x1b|\\033)\[[0-9;]*m", "", part)
            if on_line and on_line(part):   # True: shown as progress, keep it out of the log
                continue
            if any(k in part for k in keep):
                say("  " + part.strip()[:160])
        if time.time() - start > timeout:
            p.kill()
            raise RuntimeError("timed out")
    if p.wait() != 0:
        raise RuntimeError(f"{Path(cmd[0]).name} failed (exit {p.returncode})")


def build_steps(text: str) -> tuple[int, int] | None:
    """Latest (done, total) from ninja's [n/total] lines. The bootloader is a smaller build
    nested inside the main one, so only the largest total counts."""
    steps = [(int(n), int(total)) for n, total in re.findall(r"^\[(\d+)/(\d+)\]", text, re.M)]
    if not steps:
        return None
    total = max(t for _, t in steps)
    return max(n for n, t in steps if t == total), total


def build(fw: dict, pc: str, say, progress) -> None:
    """Runs build.ps1 and reports compile steps from the log it writes."""
    y = yaml_path(fw)
    log = ROOT / "firmware" / f".build-{y.stem}.log"
    started, finished = time.time(), threading.Event()
    waiting = {"on": False}

    def on_line(line):
        waiting["on"] = "Waiting for another firmware build" in line

    def watch():
        while not finished.wait(1):
            try:
                # Until the compiler starts, the log on disk is the previous build's.
                fresh = log.stat().st_mtime >= started
                steps = build_steps(log.read_text(encoding="utf-8", errors="replace")) if fresh else None
            except OSError:
                fresh, steps = False, None
            if steps:
                progress(f"Compiling, step {steps[0]} of {steps[1]}", steps[0] / max(1, steps[1]))
            elif waiting["on"] and not fresh:
                progress("Waiting for another firmware build to finish", None)
            else:
                progress("Preparing the build", None)

    progress("Preparing the build", None)
    watcher = threading.Thread(target=watch, daemon=True)
    watcher.start()
    shell = shutil.which("pwsh") or "powershell.exe"
    script = ROOT / "firmware" / "build.ps1"
    try:
        run([shell, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(script),
             "-Yaml", str(y.resolve()), "-PcHost", pc], y.parent, say, timeout=7200, on_line=on_line)
    finally:
        finished.set()
        watcher.join()


def service_running() -> bool:
    # The service binds its lock port but never accepts clients. Probe the same lock.
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        try:
            probe.bind(("127.0.0.1", LOCK_PORT))
        except OSError as exc:
            return exc.errno == errno.EADDRINUSE or getattr(exc, "winerror", None) == 10048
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


def install(fw: dict, say, test: bool = False, progress=lambda text, fraction: None) -> None:
    """test=True is a check flash: it doesn't count as an install, so NEW and UPDATED stay.
    progress(text, fraction) is called as it goes; fraction is None when there's nothing to count."""
    pc = pc_address()
    y = yaml_path(fw)
    say(f"Installing {fw['name']}")
    if stale(fw, pc):
        say("Building. A full build takes 4 to 10 minutes, a small change about 1.")
        build(fw, pc, say, progress)
    else:
        say("Build is up to date.")
    progress("Finding the screen", None)
    ip, on_screen = find_screen()
    if ip:
        say(f"Screen found at {ip}" + (f" (running {on_screen})" if on_screen else ""))
        target = ip
    else:
        target = usb_port()
        if target:
            say(f"Screen not on Wi-Fi; using USB {target}")
        else:
            target = recovery_ip()
            if not target:
                raise RuntimeError("Can't identify the screen on Wi-Fi or USB. Is it powered and on the network?")
            say(f"Native API unavailable. Using password-protected OTA at the screen's verified hardware address ({target}).")
    known_ip = ip or load_state().get("last_ip")
    save_state(active=None, last_ip=known_ip)  # stop the old companion during the upload
    upload_error = None

    def on_upload(line):
        pct = re.search(r"(\d{1,3})(?:\.\d+)?\s?%", line)
        if pct and ("Uploading" in line or "Writing" in line):
            progress(f"Uploading to the screen, {pct[1]}%", int(pct[1]) / 100)
            return True
        return False

    progress("Uploading to the screen", None)
    try:
        # --dashboard: without it esphome prints no upload percentage into a pipe
        run([esphome(), "--dashboard", "upload", y.name, "--device", target], y.parent, say, timeout=600, on_line=on_upload)
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        upload_error = exc
    say("Checking which firmware is running...")
    progress("Waiting for the screen to restart", None)
    ip, running = find_screen(last_ip=known_ip, expected=fw["id"], timeout=12 if upload_error else 90)
    if upload_error or running != fw["id"]:
        if running:
            save_state(active=running, last_ip=ip)
            start_service()
            status = f"Screen reports {running}."
        else:
            status = "Screen has not identified itself on Wi-Fi; active firmware is unknown."
        if upload_error:
            raise RuntimeError(f"{upload_error}. {status}") from upload_error
        raise RuntimeError(f"Upload completed. {status}")
    done = {**installed_dates(), fw["id"]: time.strftime("%Y-%m-%d %H:%M")}
    if test:
        save_state(active=running, last_ip=ip)
    else:
        save_state(active=running, last_ip=ip, installed=done)
    try:
        set_brightness(load_state().get("brightness", 100), ip)
    except Exception as exc:
        say(f"Couldn't set brightness: {exc}")
    start_service()
    log_line(f"{'test-installed' if test else 'installed'} {fw['name']} ({ip})")
    say(f"{fw['name']} is on the screen.")


def load_guides() -> dict:
    """flasher/guides.json: per firmware id, sections of [action, what it does] pairs."""
    try:
        return json.loads((ROOT / "flasher" / "guides.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def installed_dates() -> dict:
    """When each firmware was last installed. First run fills it from the flash log."""
    st = load_state()
    if "installed" in st:
        return st["installed"]
    seen: dict = {}
    names = {f["name"]: f["id"] for f in firmwares()}
    try:
        for line in LOG.read_text(encoding="utf-8").splitlines():
            m = re.match(r"- (\d{4}-\d\d-\d\d) \d\d:\d\d installed (.+?)(?: \(|$)", line)
            if m and m.group(2) in names:
                seen[names[m.group(2)]] = m.group(1)
    except OSError:
        pass
    if st.get("active"):
        seen.setdefault(st["active"], time.strftime("%Y-%m-%d"))
    save_state(installed=seen)
    return seen


def news(fw: dict, installed: dict, tried: dict) -> str:
    """"NEW": never installed. "UPDATED": reworked (catalog "updated") since it was last installed. "": neither.
    tried holds when a firmware was marked as tried in the window, which counts the same as an install."""
    last = max(installed.get(fw["id"], ""), tried.get(fw["id"], ""))
    if not last:
        return "NEW"
    return "UPDATED" if last < fw.get("updated", "") else ""


# ---- window -------------------------------------------------------------------------

APP_ID = "ashtonwallen.SenseCAP.Flasher"


def _taskbar_identity(hwnd: int, icon: str, command: str) -> None:
    """Puts the app ID, icon and relaunch command on the window itself, so the taskbar button and a pin use
    this icon without looking it up through a shortcut (that lookup gave a blank page icon)."""
    import ctypes
    from ctypes import wintypes

    class GUID(ctypes.Structure):
        _fields_ = [("a", wintypes.DWORD), ("b", wintypes.WORD), ("c", wintypes.WORD), ("d", ctypes.c_ubyte * 8)]

    def guid(s: str) -> GUID:
        import uuid
        u = uuid.UUID(s)
        g = GUID(u.fields[0], u.fields[1], u.fields[2])
        g.d[:] = list(u.bytes[8:])
        return g

    class PROPERTYKEY(ctypes.Structure):
        _fields_ = [("fmtid", GUID), ("pid", wintypes.DWORD)]

    class PROPVARIANT(ctypes.Structure):
        _fields_ = [("vt", ctypes.c_ushort), ("r1", ctypes.c_ushort), ("r2", ctypes.c_ushort), ("r3", ctypes.c_ushort),
                    ("p", ctypes.c_void_p), ("pad", ctypes.c_void_p)]

    store = ctypes.c_void_p()
    iid = guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99")  # IPropertyStore
    if ctypes.windll.shell32.SHGetPropertyStoreForWindow(wintypes.HWND(hwnd), ctypes.byref(iid), ctypes.byref(store)):
        return
    vtbl = ctypes.cast(ctypes.cast(store, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
    set_value = ctypes.WINFUNCTYPE(ctypes.c_long, ctypes.c_void_p, ctypes.POINTER(PROPERTYKEY), ctypes.POINTER(PROPVARIANT))(vtbl[6])
    commit = ctypes.WINFUNCTYPE(ctypes.c_long, ctypes.c_void_p)(vtbl[7])
    release = ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p)(vtbl[2])
    fmt = guid("9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3")  # System.AppUserModel.*
    keep = []
    # RelaunchCommand (2), RelaunchIconResource (3), RelaunchDisplayNameResource (4) before ID (5): the ID last
    for pid, text in ((2, command), (3, icon + ",0"), (4, "SenseCAP Flasher"), (5, APP_ID)):
        buf = ctypes.create_unicode_buffer(text)
        keep.append(buf)
        pv = PROPVARIANT(vt=31, p=ctypes.cast(buf, ctypes.c_void_p))  # VT_LPWSTR
        set_value(store, ctypes.byref(PROPERTYKEY(fmt, pid)), ctypes.byref(pv))
    commit(store)
    release(store)


def app():
    import tkinter as tk
    from tkinter import ttk

    BG, PANEL, FG, DIM, ACC, NEW = "#16161a", "#202026", "#e8e6e3", "#9a978f", "#e0a458", "#8fd18f"
    try:  # its own taskbar identity, so it groups with its shortcut and keeps its icon instead of Python's
        import ctypes
        ctypes.windll.shell32.SetCurrentProcessExplicitAppUserModelID(APP_ID)
    except Exception:
        pass
    root = tk.Tk()
    root.title("SenseCAP Flasher")
    try:
        root.iconbitmap(default=str(ROOT / "flasher" / "sensecap.ico"))
    except Exception:
        pass
    try:
        import ctypes
        import sys
        root.update_idletasks()
        frame = ctypes.windll.user32.GetParent(root.winfo_id()) or root.winfo_id()
        exe = Path(sys.prefix) / "Scripts" / "pythonw.exe"  # the venv's, so a pin relaunches with its packages
        _taskbar_identity(frame, str(ROOT / "flasher" / "sensecap.ico"), f'"{exe}" -m sensecap.flasher')
    except Exception:
        pass
    root.geometry("920x640")
    root.minsize(760, 520)
    root.configure(bg=BG)
    style = ttk.Style(root)
    style.theme_use("clam")
    style.configure(".", background=BG, foreground=FG, fieldbackground=PANEL, font=("Segoe UI", 10))
    style.configure("TButton", background=PANEL, foreground=FG, padding=(12, 6), borderwidth=0)
    style.map("TButton", background=[("active", "#2c2c34"), ("disabled", BG)], foreground=[("disabled", "#55534f")])
    style.configure("Accent.TButton", background=ACC, foreground="#16161a", font=("Segoe UI Semibold", 10))
    style.map("Accent.TButton", background=[("active", "#f0b46a"), ("disabled", "#3a3328")])
    style.configure("TCheckbutton", background=BG, foreground=FG)
    style.map("TCheckbutton", background=[("active", BG)], indicatorcolor=[("selected", ACC), ("!selected", PANEL)])
    style.configure("TEntry", fieldbackground=PANEL, foreground=FG, insertcolor=FG, bordercolor=PANEL,
                    lightcolor=PANEL, darkcolor=PANEL, padding=5)
    style.configure("Horizontal.TScale", background=BG, troughcolor=PANEL, bordercolor=BG, lightcolor=ACC, darkcolor=ACC)
    style.configure("Horizontal.TProgressbar", background=ACC, troughcolor=PANEL, bordercolor=PANEL,
                    lightcolor=ACC, darkcolor=ACC, thickness=8)
    style.configure("Vertical.TScrollbar", background="#34343c", troughcolor=PANEL, arrowcolor=DIM, borderwidth=0,
                    bordercolor=PANEL, lightcolor="#34343c", darkcolor="#34343c", gripcount=0, arrowsize=12)
    style.map("Vertical.TScrollbar", background=[("active", "#44444e")])
    style.configure("Treeview", background=PANEL, fieldbackground=PANEL, foreground=FG, borderwidth=0,
                    rowheight=26, font=("Segoe UI", 11))
    style.map("Treeview", background=[("selected", ACC)], foreground=[("selected", "#16161a")])
    style.layout("Treeview", [("Treeview.treearea", {"sticky": "nswe"})])

    msgs: queue.Queue = queue.Queue()
    busy = {"on": False, "name": "", "text": "", "since": 0.0}
    fws = firmwares()
    by_id = {fw["id"]: fw for fw in fws}
    done = installed_dates()
    tried = dict(load_state().get("tried", {}))

    top = tk.Frame(root, bg=BG)
    top.pack(fill="x", padx=16, pady=(14, 8))
    tk.Label(top, text="SenseCAP Flasher", bg=BG, fg=FG, font=("Segoe UI Semibold", 16)).pack(side="left")
    status = tk.Label(top, text="", bg=BG, fg=DIM)
    status.pack(side="right")

    body = tk.Frame(root, bg=BG)
    body.pack(fill="both", expand=True, padx=16)
    left = tk.Frame(body, bg=BG)
    left.pack(side="left", fill="y")
    find_row = tk.Frame(left, bg=BG)
    find_row.pack(fill="x")
    tk.Label(find_row, text="Search", bg=BG, fg=DIM).pack(side="left", padx=(0, 8))
    find = tk.StringVar()
    ttk.Entry(find_row, textvariable=find).pack(side="left", fill="x", expand=True)
    only_new = tk.BooleanVar(value=False)
    new_row = tk.Frame(left, bg=BG)
    new_row.pack(fill="x", pady=(6, 6))
    new_check = ttk.Checkbutton(new_row, text="New only", variable=only_new)
    new_check.pack(side="left")
    new_count = tk.Label(new_row, text="", bg=BG, fg=NEW, font=("Segoe UI", 9))
    new_count.pack(side="right")
    box = tk.Frame(left, bg=PANEL)
    box.pack(fill="y", expand=True, pady=(0, 14))
    lst = ttk.Treeview(box, show="tree", selectmode="browse")
    lst.column("#0", width=250)
    bar = ttk.Scrollbar(box, orient="vertical", command=lst.yview)
    lst.configure(yscrollcommand=bar.set)
    lst.pack(side="left", fill="y", expand=True)
    bar.pack(side="left", fill="y")
    lst.tag_configure("cat", foreground=DIM, font=("Segoe UI Semibold", 9))
    lst.tag_configure("new", foreground=NEW)
    lst.tag_configure("newcat", foreground=NEW, font=("Segoe UI Semibold", 9))
    lst.tag_configure("on", font=("Segoe UI Semibold", 11))

    right = tk.Frame(body, bg=BG)
    right.pack(side="left", fill="both", expand=True, padx=(18, 0))
    title = tk.Label(right, text="", bg=BG, fg=FG, font=("Segoe UI Semibold", 18), anchor="w")
    title.pack(fill="x")
    maker = tk.Label(right, text="", bg=BG, fg=DIM, anchor="w", font=("Segoe UI", 9))
    maker.pack(fill="x")
    sub = tk.Frame(right, bg=BG)
    sub.pack(fill="x", pady=(2, 0))
    badge = tk.Label(sub, text="", bg=BG, fg=NEW, font=("Segoe UI Semibold", 10))
    badge.pack(side="left")
    facts = tk.Label(sub, text="", bg=BG, fg=DIM, anchor="w")
    facts.pack(side="left")
    btn_row = tk.Frame(right, bg=BG)
    btn_row.pack(fill="x", pady=(10, 10))
    btn = ttk.Button(btn_row, text="Install on screen", style="Accent.TButton")
    btn.pack(side="left")
    fav_btn = ttk.Button(btn_row, text="☆ Favorite")
    fav_btn.pack(side="left", padx=8)
    tried_btn = ttk.Button(btn_row, text="Mark as tried")   # packed only when there is a mark to clear or put back
    favs = set(load_state().get("favorites", []))
    prog_box = tk.Frame(right, bg=BG)   # packed under the buttons while an install runs, and for its result
    prog_text = tk.Label(prog_box, text="", bg=BG, fg=FG, anchor="w", justify="left")
    prog_text.pack(fill="x", pady=(0, 5))
    prog = ttk.Progressbar(prog_box, mode="indeterminate", maximum=100)
    prog_box.bind("<Configure>", lambda e: prog_text.config(wraplength=max(200, e.width - 4)))
    guide_box = tk.Frame(right, bg=BG)
    guide_box.pack(fill="both", expand=True)
    about = tk.Text(guide_box, bg=BG, fg=FG, wrap="word", borderwidth=0, highlightthickness=0, height=10,
                    font=("Segoe UI", 10), padx=2, cursor="arrow")
    guide_bar = ttk.Scrollbar(guide_box, orient="vertical", command=about.yview)
    about.configure(yscrollcommand=guide_bar.set)
    about.pack(side="left", fill="both", expand=True)
    guide_bar.pack(side="left", fill="y")
    about.tag_configure("about", font=("Segoe UI", 11), spacing3=4)
    about.tag_configure("h", font=("Segoe UI Semibold", 10), foreground=ACC, spacing1=12, spacing3=3)
    about.tag_configure("k", font=("Segoe UI Semibold", 10))
    about.tag_configure("item", lmargin1=10, lmargin2=22, spacing3=2)
    about.tag_configure("dim", foreground=DIM)
    guides = load_guides()

    tk.Frame(right, bg=PANEL, height=1).pack(fill="x", pady=(10, 10))
    bright_row = tk.Frame(right, bg=BG)
    bright_row.pack(fill="x")
    tk.Label(bright_row, text="Brightness", bg=BG, fg=DIM).pack(side="left")
    level = tk.IntVar(value=load_state().get("brightness", 100))
    level_text = tk.Label(bright_row, text=f"{level.get()}%", width=5, bg=BG, fg=FG)
    ttk.Scale(bright_row, from_=5, to=100, orient="horizontal", length=240,
              command=lambda v: (level.set(round(float(v))), level_text.config(text=f"{level.get()}%")),
              variable=level).pack(side="left", padx=10)
    level_text.pack(side="left")
    bright_btn = ttk.Button(bright_row, text="Set")
    bright_btn.pack(side="left", padx=8)
    auto = tk.BooleanVar(value=SHORTCUT.exists())
    ttk.Checkbutton(right, text="Run the screen's PC side at login", variable=auto,
                    command=lambda: set_autostart(auto.get())).pack(anchor="w", pady=(10, 10))
    out = tk.Text(right, height=5, font=("Consolas", 9), state="disabled", wrap="word", bg=PANEL, fg=DIM,
                  borderwidth=0, highlightthickness=0, padx=8, pady=6)
    out.pack(fill="x", pady=(0, 14))

    def say(text):
        msgs.put(text)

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

    def mark(fw):
        return news(fw, done, tried)

    def chosen():
        sel = lst.selection()
        return by_id.get(sel[0].removeprefix("fav:")) if sel else None

    def fill(keep=None):
        """Rebuild the list: new and updated ones first, then favorites, then the sections. A new one moves to its
        own section once it has been installed or marked as tried."""
        keep = keep or (lst.selection()[0] if lst.selection() else None)
        active = load_state().get("active")
        word = find.get().strip().lower()
        lst.delete(*lst.get_children())
        shown = []
        found = [fw for fw in fws if (not word or word in (fw["name"] + " " + fw["about"]).lower())
                 and (not only_new.get() or mark(fw))]

        def section(key, name, members, tag="cat", prefix=""):
            if not members:
                return
            lst.insert("", "end", "cat:" + key, text=f"{name.upper()}  {len(members)}", open=True, tags=(tag,))
            for fw in members:
                on, m = fw["id"] == active, "" if prefix else mark(fw)
                text = ("\u25cf  " if on else "     ") + fw["name"]
                if not prefix:
                    text += ("  ★" if fw["id"] in favs else "") + (f"   {m}" if m else "")
                lst.insert("cat:" + key, "end", prefix + fw["id"], text=text,
                           tags=(("new",) if m else ()) + (("on",) if on else ()))
                shown.append(prefix + fw["id"])

        section("new", "Not tried yet", sorted((fw for fw in found if mark(fw)),
                                               key=lambda fw: fw.get("updated", ""), reverse=True), tag="newcat")
        # a favorite also stays in its own section below
        section("favorites", "Favorites", [fw for fw in found if fw["id"] in favs], prefix="fav:")
        for cat in CATEGORIES + sorted({fw.get("category", "Other") for fw in fws} - set(CATEGORIES)):
            section(cat, cat, [fw for fw in found if fw.get("category", "Other") == cat and not mark(fw)])
        n = sum(1 for fw in fws if mark(fw))
        new_count.config(text=f"{n} new" if n else "")
        pickme = keep if keep in shown else (active if active in shown else (shown[0] if shown else None))
        if pickme:
            lst.selection_set(pickme)
            lst.see(pickme)

    def refresh_status():
        st = load_state()
        name = by_id.get(st.get("active"), {}).get("name")
        svc = "running" if service_running() else "not running"
        status.config(text=f"On screen: {name or 'unknown'}   \u00b7   PC side {svc}")

    def pick(_=None):
        fw = chosen()
        if not fw:
            return
        title.config(text=fw["name"])
        maker.config(text=f"Made by {fw['maker']}" if fw.get("maker") else "")
        m = mark(fw)
        badge.config(text=f"{m}   " if m else "")
        on = fw["id"] == load_state().get("active")
        bits = [fw.get("category", "Other"), "Needs the PC" if fw.get("companion") else "Runs by itself",
                "Never installed" if fw["id"] not in done else ("Reworked since you last installed it" if m else "On the screen now" if on else f"Last installed {done[fw['id']]}")]
        facts.config(text="   \u00b7   ".join(bits))
        about.config(state="normal")
        about.delete("1.0", "end")
        about.insert("end", fw["about"] + "\n", ("about",))
        for sec in guides.get(fw["id"], []):   # how to use it: every touch action, page and need
            about.insert("end", sec["title"] + "\n", ("h",))
            for key, text in sec["items"]:
                about.insert("end", key, ("k", "item"))
                about.insert("end", "   " + text + "\n", ("item",))
        if fw["id"] not in guides:
            about.insert("end", "No guide written yet.\n", ("dim",))
        about.config(state="disabled")
        about.yview_moveto(0)
        btn.config(text="Reinstall" if on else "Install on screen")
        fav_btn.config(text="★ Favorite" if fw["id"] in favs else "☆ Favorite")
        if m or (fw["id"] in tried and news(fw, done, {})):
            tried_btn.config(text="Mark as tried" if m else "Mark as new")
            tried_btn.pack(side="left")
        else:
            tried_btn.pack_forget()

    def toggle_fav():
        fw = chosen()
        if not fw:
            return
        was_in_favs = bool(lst.selection()) and lst.selection()[0].startswith("fav:")
        favs.symmetric_difference_update({fw["id"]})
        save_state(favorites=sorted(favs))
        fill("fav:" + fw["id"] if was_in_favs and fw["id"] in favs else fw["id"])
        pick()

    def toggle_tried():
        """Clear the NEW or UPDATED mark without installing, or put it back."""
        fw = chosen()
        if not fw:
            return
        row = lst.selection()[0]
        if mark(fw):
            if lst.parent(row) == "cat:new":   # on to the next one, so several can be marked in a row
                row = lst.next(row) or lst.prev(row) or row
            tried[fw["id"]] = time.strftime("%Y-%m-%d %H:%M")
            say(f"{fw['name']} marked as tried, moved to {fw.get('category', 'Other')}")
        else:
            tried.pop(fw["id"], None)
            say(f"{fw['name']} marked as new")
        save_state(tried=tried)
        fill(row)
        pick()

    def go():
        fw = chosen()
        if not fw or busy["on"]:
            return
        busy.update(on=True, name=fw["name"], text="Starting", since=time.time())
        btn.state(["disabled"])
        prog_box.pack(fill="x", pady=(0, 10), before=guide_box)
        prog.pack(fill="x")
        show_progress("Starting", None)
        tick()

        def work():
            result = f"{fw['name']} is on the screen."
            try:
                install(fw, say, progress=lambda text, fraction: msgs.put((text, fraction)))
            except Exception as exc:
                result = f"{fw['name']} was not installed: {exc}"
                say(f"Stopped: {exc}")
                log_line(f"failed to install {fw['name']}: {exc}")
            finally:
                busy.update(on=False, text=result)
                msgs.put(None)

        threading.Thread(target=work, daemon=True).start()

    def show_progress(text, fraction):
        busy["text"] = text
        if fraction is None:
            if str(prog.cget("mode")) != "indeterminate" or not prog_running["on"]:
                prog.config(mode="indeterminate")
                prog.start(15)
                prog_running["on"] = True
        else:
            if prog_running["on"]:
                prog.stop()
                prog_running["on"] = False
            prog.config(mode="determinate", value=100 * fraction)

    prog_running = {"on": False}

    def tick():
        """Once a second while installing, so the clock moves even when the step doesn't."""
        if busy["on"]:
            secs = int(time.time() - busy["since"])
            prog_text.config(text=f"{busy['name']}: {busy['text']}   \u00b7   {secs // 60}:{secs % 60:02d}")
            root.after(1000, tick)

    def pump():
        while not msgs.empty():
            m = msgs.get()
            if isinstance(m, tuple):
                if busy["on"]:
                    show_progress(*m)
                continue
            if m is None:
                prog.stop()
                prog_running["on"] = False
                prog.pack_forget()
                prog_text.config(text=busy["text"])
                btn.state(["!disabled"])
                done.clear()
                done.update(installed_dates())
                fill()
                pick()
                refresh_status()
                continue
            out.config(state="normal")
            out.insert("end", m + "\n")
            out.see("end")
            out.config(state="disabled")
        root.after(150, pump)

    lst.bind("<<TreeviewSelect>>", pick)
    find.trace_add("write", lambda *_: fill())
    new_check.config(command=fill)
    fav_btn.config(command=toggle_fav)
    tried_btn.config(command=toggle_tried)
    btn.config(command=go)
    fill(load_state().get("active"))
    lst.yview_moveto(0)   # open at the top, where the new ones are
    pick()
    refresh_status()
    pump()
    root.mainloop()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--list", action="store_true", help="print where the screen is and what's on it")
    ap.add_argument("--install", metavar="ID", help="install a firmware without the window")
    ap.add_argument("--test", action="store_true", help="with --install: a check flash that keeps NEW / UPDATED")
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
        install(fw, print, test=args.test)
    else:
        app()


if __name__ == "__main__":
    main()
