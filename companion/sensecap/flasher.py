"""SenseCAP Flasher: pick a firmware, install it on the SenseCAP Indicator over Wi-Fi.

Run: uv run python -m sensecap.flasher          (the app)
     uv run python -m sensecap.flasher --list   (where the screen is and what's on it)

It builds the firmware if its source changed, uploads it over Wi-Fi (USB if the screen
can't be found), records it as active, and makes sure the login service runs its PC side.
"""
import argparse
import ctypes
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
        shell = shutil.which("pwsh") or "powershell.exe"
        script = ROOT / "firmware" / "build.ps1"
        run([shell, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(script),
             "-Yaml", str(y.resolve()), "-PcHost", pc], y.parent, say, timeout=7200)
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
    save_state(installed={**installed_dates(), fw["id"]: time.strftime("%Y-%m-%d %H:%M")})
    if ip:
        try:  # a new firmware starts at 100%; put back the level picked in the flasher
            set_brightness(load_state().get("brightness", 100), ip)
        except Exception as exc:
            say(f"Couldn't set brightness: {exc}")
    start_service()
    log_line(f"installed {fw['name']}" + (f" ({ip})" if ip else " (not seen on Wi-Fi yet)"))
    say(f"{fw['name']} is on the screen." + ("" if ip else " It hasn't shown up on Wi-Fi yet; give it a minute."))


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


# ---- window -------------------------------------------------------------------------

def app():
    import tkinter as tk
    from tkinter import ttk

    BG, PANEL, FG, DIM, ACC, NEW = "#16161a", "#202026", "#e8e6e3", "#9a978f", "#e0a458", "#8fd18f"
    root = tk.Tk()
    root.title("SenseCAP Flasher")
    try:
        root.iconbitmap(default=str(ROOT / "flasher" / "icon.ico"))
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
    style.configure("Vertical.TScrollbar", background="#34343c", troughcolor=PANEL, arrowcolor=DIM, borderwidth=0,
                    bordercolor=PANEL, lightcolor="#34343c", darkcolor="#34343c", gripcount=0, arrowsize=12)
    style.map("Vertical.TScrollbar", background=[("active", "#44444e")])
    style.configure("Treeview", background=PANEL, fieldbackground=PANEL, foreground=FG, borderwidth=0,
                    rowheight=26, font=("Segoe UI", 11))
    style.map("Treeview", background=[("selected", ACC)], foreground=[("selected", "#16161a")])
    style.layout("Treeview", [("Treeview.treearea", {"sticky": "nswe"})])

    msgs: queue.Queue = queue.Queue()
    busy = {"on": False}
    fws = firmwares()
    by_id = {fw["id"]: fw for fw in fws}
    done = installed_dates()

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
    favs = set(load_state().get("favorites", []))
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

    def is_new(fw):
        """Never installed, or reworked (catalog "updated") since it was last installed."""
        last = done.get(fw["id"])
        return last is None or bool(fw.get("updated") and last < fw["updated"])

    def chosen():
        sel = lst.selection()
        return by_id.get(sel[0].removeprefix("fav:")) if sel else None

    def fill(keep=None):
        """Rebuild the list: sections, the firmware on the screen marked, never-installed ones marked NEW."""
        keep = keep or (lst.selection()[0] if lst.selection() else None)
        active = load_state().get("active")
        word = find.get().strip().lower()
        lst.delete(*lst.get_children())
        shown = []
        starred = [fw for fw in fws if fw["id"] in favs
                   and (not word or word in (fw["name"] + " " + fw["about"]).lower())
                   and (not only_new.get() or is_new(fw))]
        if starred:   # favorites first, each also stays in its own section below
            lst.insert("", "end", "cat:favorites", text=f"FAVORITES  {len(starred)}", open=True, tags=("cat",))
            for fw in starred:
                text = ("●  " if fw["id"] == active else "     ") + fw["name"]
                lst.insert("cat:favorites", "end", "fav:" + fw["id"], text=text,
                           tags=("on",) if fw["id"] == active else ())
                shown.append("fav:" + fw["id"])
        for cat in CATEGORIES + sorted({fw.get("category", "Other") for fw in fws} - set(CATEGORIES)):
            members = [fw for fw in fws if fw.get("category", "Other") == cat
                       and (not word or word in (fw["name"] + " " + fw["about"]).lower())
                       and (not only_new.get() or is_new(fw))]
            if not members:
                continue
            lst.insert("", "end", "cat:" + cat, text=f"{cat.upper()}  {len(members)}", open=True, tags=("cat",))
            for fw in members:
                fresh = fw["id"] not in done
                changed = not fresh and is_new(fw)
                text = ("\u25cf  " if fw["id"] == active else "     ") + fw["name"] + ("  ★" if fw["id"] in favs else "") + ("   NEW" if fresh else ("   UPDATED" if changed else ""))
                tags = (("new",) if fresh or changed else ()) + (("on",) if fw["id"] == active else ())
                lst.insert("cat:" + cat, "end", fw["id"], text=text, tags=tags)
                shown.append(fw["id"])
        n = sum(1 for fw in fws if is_new(fw))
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
        fresh = fw["id"] not in done
        changed = not fresh and is_new(fw)
        badge.config(text="NEW   " if fresh else ("UPDATED   " if changed else ""))
        on = fw["id"] == load_state().get("active")
        bits = [fw.get("category", "Other"), "Needs the PC" if fw.get("companion") else "Runs by itself",
                "Never installed" if fresh else ("Reworked since you last installed it" if changed else "On the screen now" if on else f"Last installed {done[fw['id']]}")]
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

    def toggle_fav():
        fw = chosen()
        if not fw:
            return
        was_in_favs = bool(lst.selection()) and lst.selection()[0].startswith("fav:")
        favs.symmetric_difference_update({fw["id"]})
        save_state(favorites=sorted(favs))
        fill("fav:" + fw["id"] if was_in_favs and fw["id"] in favs else fw["id"])
        pick()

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
    btn.config(command=go)
    fill(load_state().get("active"))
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
