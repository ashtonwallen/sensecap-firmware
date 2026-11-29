"""Scanner: feeds the Scanner firmware from a Uniden handheld scanner on the PC's USB port.

What it reads
  Status  The scanner's own serial port (57600 8N1): GLG a few times a second gives the frequency
          and whether the squelch is open, PWR the signal strength. Nothing is ever written to the
          scanner's memory; the only commands sent are MDL, GLG, PWR and the Scan / Hold key presses.
  Names   The scanner stores no channel names. They come from SDR Multitool's local plan file
          (bank and channel names), read at start; nothing from it is copied into this repository.
  Audio   The scanner's headphone jack on a sound input (default: the first input named "Line In").
          Each transmission (squelch open to squelch closed) is cut from a rolling buffer, saved under
          logs/scanner_audio for a day, and transcribed on this PC with faster-whisper. Words the model
          was unsure of are put in brackets with a question mark; noise gives no text at all.

Sharing the serial port
  Only one program can open the port. SDR Multitool has its own scanner link, so:
    SDR Multitool not running (the usual case)  -> this feeder opens the port itself       (USB)
    SDR Multitool running, its link switched on -> this feeder closes the port and reads the
                                                   same status from SDR Multitool's API     (APP)
  SDR Multitool retries the port every 10 s, so it takes over within seconds of starting, and this
  feeder takes the port back a few seconds after it closes. The sound input is shared by Windows,
  so recording and transcripts carry on in both cases.

Run:  uv run python -m sensecap.scanner [--host sensecap-scanner.local] [--print] [--once]
      --demo                 no scanner needed: made-up traffic on the real channel names
      --audio-file clip.wav  take transmission audio from a WAV instead of the sound input
                             (with --once: transcribe the whole file and print the result)
"""
import argparse
import asyncio
import json
import logging
import os
import queue
import random
import re
import sys
import threading
import time
import wave
from collections import deque
from pathlib import Path

from . import FIRMWARE, LOGS
from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.scanner")

PLAN = Path(r"D:\Projects\Apps\SDRMultitool\data\scanner\plan.json")
SDRMT_API = "http://127.0.0.1:8073"
HISTORY = LOGS / "scanner_history.jsonl"
CLIPS = LOGS / "scanner_audio"
BAUD = 57600
POLL_S = 0.12
HANG_S = 1.5              # a transmission ends when the squelch has been closed this long
MIN_HIT_S = 0.6
LINGER_S = 4.0            # still "on" a channel this long after the squelch closes (reply delay)
BANK_SIZE = 30
KEEP_CLIPS_S = 86400
MAX_CLIP_S = 60
RATE = 16000
CABLE_VIDS = {0x10C4, 0x0403, 0x067B, 0x1A86, 0x1965}   # chips used in Uniden programming cables
NOT_SCANNER = {(0x1A86, 0x7523)}                         # the Indicator's own CH340

# Index = the category number the firmware draws (CATS in firmware/scanner.h).
CATS = ["AIR", "MARINE", "RAIL", "FIRE", "EMS", "POLICE", "MUTUAL AID", "WORKS", "HAM", "FRS", "WEATHER", "OTHER"]
AIR, MARINE, RAIL, FIRE, EMS, POLICE, MUTUAL, WORKS, HAM, FRS, WX, OTHER = range(12)

# Whisper hears radio audio better with the local names in front of it.
VOCAB = ("Portland, Maine public safety and marine radio. Portland Fire, Engine 5, Ladder 1, Medic 4, MEDCOM, "
         "Maine Medical Center, Mercy Hospital, Cumberland County dispatch, Westbrook, South Portland, "
         "Scarborough, Gorham, Windham, Falmouth, Yarmouth, Cape Elizabeth, Standish, Casco Bay, "
         "Coast Guard Sector Northern New England, channel one six, Portland Pilots, Casco Bay Lines, "
         "Jetport tower, Portland Approach, Boston Center, runway two niner, CSX dispatcher, Rigby Yard, Amtrak.")


def category(group: str, label: str, mhz: float) -> int:
    g, name = group.lower(), label.lower()
    if "marine" in g:
        return MARINE
    if "rail" in g:
        return RAIL
    if "fire" in g or "ems" in g:
        return EMS if re.search(r"\bems\b|ambulance|hospital|medcom|\bmed\b|rescue", name) else FIRE
    if "police" in g or "sheriff" in g:
        return MUTUAL if re.search(r"emergency management|\bem\b", name) else POLICE
    if "interop" in g or "mutual" in g:
        return MUTUAL
    if "amateur" in g:
        return HAM
    if "frs" in g or "gmrs" in g:
        return FRS
    if "weather" in g:
        return WX if "weather" in name or "noaa" in name else OTHER
    if "works" in g or "transit" in g or "business" in g:
        return WORKS
    if "air" in g or "jetport" in g:
        return AIR
    if 118 <= mhz < 137:
        return AIR
    if 162.4 <= mhz <= 162.55:
        return WX
    if 156 <= mhz < 157.5 or 161.6 <= mhz < 162.1:
        return MARINE
    if 160.2 <= mhz < 161.6:
        return RAIL
    if 144 <= mhz < 148 or 420 <= mhz < 450:
        return HAM
    if 462.5 <= mhz < 467.8:
        return FRS
    return OTHER


def scr(text: str, limit: int) -> str:
    """Text the screen font can draw (it has no ampersand)."""
    return clean(str(text or "").replace("&", "+"), limit)


class Plan:
    """Channel names, groups and scan order from SDR Multitool's plan file."""

    def __init__(self, path: Path):
        self.by_freq: dict[int, dict] = {}
        self.banks = ["0"] * 10
        self.channels: list[dict] = []
        try:
            plan = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError) as e:
            log.warning("no channel names (%s): %s", path, e)
            return
        for b in plan.get("banks", []):
            n = int(b["bank"])
            on = bool(b.get("enabled", True))
            if 1 <= n <= 10 and on:
                self.banks[n - 1] = "1"
            for i, c in enumerate(b.get("channels", [])):
                hz = int(round(float(c["mhz"]) * 1e6))
                ch = {"ch": (n - 1) * BANK_SIZE + i + 1, "freq_hz": hz, "name": c.get("label") or "",
                      "group": b.get("name") or f"Bank {n}",
                      "cat": category(b.get("name") or "", c.get("label") or "", hz / 1e6),
                      "scanned": on and not c.get("lockout")}
                self.channels.append(ch)
                self.by_freq.setdefault(hz, ch)
        log.info("%d channel names from %s", len(self.channels), path.name)

    def lookup(self, freq_hz: int) -> dict:
        ch = self.by_freq.get(freq_hz)
        if ch is None and self.by_freq:
            near = min(self.by_freq, key=lambda f: abs(f - freq_hz))
            if abs(near - freq_hz) <= 2500:
                ch = self.by_freq[near]
        if ch is None:
            mhz = freq_hz / 1e6
            ch = {"ch": 0, "freq_hz": freq_hz, "name": f"{mhz:.4f} MHz", "group": "",
                  "cat": category("", "", mhz), "scanned": True}
        return ch


def parse_glg(line: str) -> tuple[int | None, bool] | None:
    """GLG,<MHz>,<mode>,<att>,<tone>,<name1>,<name2>,<name3>,<squelch open>,<mute>,... -> (Hz, open)."""
    p = line.strip().split(",")
    if len(p) < 10 or p[0] != "GLG":
        return None
    try:
        freq = int(round(float(p[1]) * 1e6)) if p[1] else None
    except ValueError:
        freq = None
    return freq, p[8] == "1"


class Link(threading.Thread):
    """Owns the scanner's serial port, or reads SDR Multitool when that has it. `reading` is the latest status."""

    def __init__(self, port: str | None, plan: Plan, demo: bool = False):
        super().__init__(name="scanner-link", daemon=True)
        self.want_port, self.plan, self.demo = port, plan, demo
        self.mode = "-"                # USB, APP or - (no scanner)
        self.note = "Starting"
        self.reading: tuple[float, int | None, bool, int | None] = (0.0, None, False, None)
        self.on_reading = lambda t, freq, is_open, rssi: None
        self.keys: queue.Queue = queue.Queue()
        self.can_key = False
        self.held = False
        self._ser = None
        self._halt = threading.Event()
        self._http = None

    # -- serial -----------------------------------------------------------------------------------
    def _ask(self, cmd: str) -> str:
        self._ser.reset_input_buffer()
        self._ser.write(cmd.encode("ascii") + b"\r")
        return self._ser.read_until(b"\r").decode("ascii", errors="replace").strip()

    def _open(self) -> bool:
        import serial
        from serial.tools import list_ports
        ports = [p.device for p in list_ports.comports()
                 if p.vid in CABLE_VIDS and (p.vid, p.pid) not in NOT_SCANNER]
        cands = [self.want_port] if self.want_port else ports
        if not cands:
            self.note = "Scanner cable not found on USB"
            return False
        for port in cands:
            try:
                ser = serial.Serial(port, BAUD, timeout=0.5, write_timeout=1)
            except Exception as e:  # noqa: BLE001
                busy = "denied" in str(e).lower() or "PermissionError" in str(e)
                self.note = f"{port} in use by another program" if busy else f"{port} not available"
                continue
            self._ser = ser
            try:
                reply = self._ask("MDL")
            except Exception:  # noqa: BLE001
                reply = ""
            if reply.startswith("MDL,") and len(reply) > 5:
                log.info("scanner %s on %s", reply[4:], port)
                self.mode, self.note, self.can_key = "USB", "", True
                return True
            self._close()
            self.note = f"No answer on {port}: scanner off?"
        return False

    def _close(self):
        ser, self._ser = self._ser, None
        if ser is not None:
            try:
                ser.close()
            except Exception:  # noqa: BLE001
                pass

    def _poll_serial(self):
        st = parse_glg(self._ask("GLG"))
        if st is None:
            raise OSError("no status reply")
        freq, is_open = st
        rssi = None
        if is_open:
            p = self._ask("PWR").split(",")
            if len(p) >= 2 and p[0] == "PWR" and p[1].isdigit():
                rssi = int(p[1])
        self._publish(freq, is_open, rssi)

    def _press(self, key: str) -> bool:
        code = "H" if key == "hold" else "S"       # skip = Scan: the scan moves on from this channel
        if self.mode == "USB" and self._ser is not None:
            return self._ask(f"KEY,{code},P") == "KEY,OK"
        if self.mode == "APP":
            r = self._http.post(f"{SDRMT_API}/api/call/scanner.key", json={"key": "hold" if code == "H" else "scan"})
            return bool(r.json().get("ok"))
        return False

    # -- SDR Multitool ----------------------------------------------------------------------------
    def _app_owns(self) -> bool:
        """True when SDR Multitool is running with its scanner link switched on."""
        try:
            r = self._http.post(f"{SDRMT_API}/api/call/scanner.link", json={})
            res = r.json().get("result") or {}
            return bool(res.get("enabled"))
        except Exception:  # noqa: BLE001
            return False

    def _poll_app(self):
        brief = (self._http.get(f"{SDRMT_API}/api/status").json() or {}).get("scanner")
        if not brief:
            self.mode, self.note, self.can_key = "-", "SDR Multitool has the scanner port: not connected", False
            return
        if brief.get("busy"):
            self.mode, self.note, self.can_key = "-", "SDR Multitool is programming the scanner", False
            return
        self.mode, self.note, self.can_key = "APP", "", True
        self._publish(brief.get("freq_hz"), bool(brief.get("open")), brief.get("rssi"))

    # -- loop -------------------------------------------------------------------------------------
    def _publish(self, freq, is_open, rssi):
        now = time.time()
        self.reading = (now, freq, is_open, rssi)
        self.on_reading(now, freq, is_open, rssi)

    def stop(self):
        self._halt.set()

    def run(self):
        if self.demo:
            return self._run_demo()
        import httpx
        self._http = httpx.Client(timeout=0.6)
        app, check_at, retry_at = False, 0.0, 0.0
        try:
            while not self._halt.is_set():
                now = time.time()
                if now >= check_at:
                    app, check_at = self._app_owns(), now + 4
                try:
                    if app:
                        if self._ser is not None:
                            log.info("SDR Multitool is running: giving it the serial port")
                            self._close()
                        self._poll_app()
                        wait = 0.25
                    elif self._ser is None:
                        self.mode, self.can_key = "-", False
                        if now >= retry_at and not self._open():
                            retry_at = now + 5
                        wait = 0.5 if self._ser is None else 0.0
                    else:
                        self._poll_serial()
                        wait = POLL_S
                    while not self.keys.empty():
                        key = self.keys.get_nowait()
                        ok = self.can_key and self._press(key)
                        log.info("key %s %s", key, "pressed" if ok else "not accepted")
                        if ok:
                            self.held = key == "hold"
                except Exception as e:  # noqa: BLE001 - cable pulled, scanner switched off, app closed
                    if self._ser is not None:
                        log.info("scanner link lost: %s", e)
                    self._close()
                    self.mode, self.can_key, self.note = "-", False, "Scanner link lost"
                    retry_at, wait = time.time() + 3, 0.5
                self._halt.wait(wait)
        finally:
            self._close()
            self._http.close()

    def _run_demo(self):
        chans = [c for c in self.plan.channels if c["scanned"]] or [self.plan.lookup(154_400_000)]
        self.mode, self.note, self.can_key = "USB", "", True
        rng = random.Random(7)
        while not self._halt.is_set():
            ch, rssi = rng.choice(chans), rng.randint(380, 480)
            phases = [(None, False, rng.uniform(2, 5)), (ch["freq_hz"], True, rng.uniform(2, 9)),
                      (ch["freq_hz"], False, 2.0)]
            for freq, is_open, secs in phases:
                end = time.time() + secs
                while time.time() < end and not self._halt.is_set():
                    while not self.keys.empty():
                        self.held = self.keys.get_nowait() == "hold"
                    if self.held and freq is None:
                        freq = ch["freq_hz"]
                    self._publish(freq, is_open, rssi if is_open else None)
                    self._halt.wait(POLL_S)
                while self.held and not is_open and not self._halt.is_set():
                    while not self.keys.empty():
                        self.held = self.keys.get_nowait() == "hold"
                    self._publish(ch["freq_hz"], False, None)
                    self._halt.wait(POLL_S)


class LineIn:
    """A rolling buffer of the sound input the scanner's headphone jack is plugged into."""

    def __init__(self, name: str):
        self.name = name
        self.device: str | None = None
        self.error: str | None = None
        self.level = 0                       # 0-9 right now
        self._blocks: deque = deque(maxlen=int((MAX_CLIP_S + 30) / 0.1))    # (end time, int16 at 16 kHz)
        self._stream = None

    @staticmethod
    def inputs() -> list[dict]:
        import sounddevice as sd
        apis = sd.query_hostapis()
        return [{"id": i, "name": d["name"], "rate": int(d["default_samplerate"]), "api": apis[d["hostapi"]]["name"]}
                for i, d in enumerate(sd.query_devices()) if d["max_input_channels"] > 0]

    def start(self) -> bool:
        import numpy as np
        try:
            import sounddevice as sd
            found = [d for d in self.inputs() if self.name.lower() in d["name"].lower()]
            found.sort(key=lambda d: d["api"] != "Windows WASAPI")
            if not found:
                self.error = f"no sound input named '{self.name}'"
                return False
            dev = found[0]
            rate = dev["rate"]

            def cb(indata, frames, t, status):
                x = indata[:, 0]
                n = max(1, round(rate / RATE))
                if n > 1:
                    x = x[: len(x) // n * n].reshape(-1, n).mean(axis=1)    # crude but fine for speech
                rms = float(np.sqrt(np.mean(x * x))) if len(x) else 0.0
                db = 20 * np.log10(rms + 1e-9)
                self.level = int(min(9, max(0, (db + 55) / 5)))
                self._blocks.append((time.time(), (np.clip(x, -1, 1) * 32767).astype(np.int16)))

            self._stream = sd.InputStream(device=dev["id"], channels=1, samplerate=rate, blocksize=rate // 10,
                                          dtype="float32", callback=cb)
            self._stream.start()
            self.device = dev["name"]
            log.info("audio from %s (%s, %d Hz)", dev["name"], dev["api"], rate)
            return True
        except Exception as e:  # noqa: BLE001
            self.error = f"{type(e).__name__}: {e}"
            return False

    def stop(self):
        if self._stream is not None:
            try:
                self._stream.stop()
                self._stream.close()
            except Exception:  # noqa: BLE001
                pass
            self._stream = None

    @property
    def running(self) -> bool:
        return self._stream is not None

    def between(self, t0: float, t1: float):
        import numpy as np
        parts = [b for t, b in list(self._blocks) if t0 <= t <= t1 + 0.1]
        return np.concatenate(parts) if parts else np.zeros(0, np.int16)


def read_wav(path: Path):
    """A WAV as int16 mono at 16 kHz."""
    import numpy as np
    with wave.open(str(path), "rb") as w:
        rate, nch = w.getframerate(), w.getnchannels()
        a = np.frombuffer(w.readframes(w.getnframes()), "<i2").astype(np.float32)
    if nch > 1:
        a = a.reshape(-1, nch).mean(axis=1)
    if rate != RATE and len(a):
        n = int(len(a) * RATE / rate)
        a = np.interp(np.linspace(0, len(a) - 1, n), np.arange(len(a)), a)
    return a.astype(np.int16)


class FileAudio:
    """Stands in for the sound input: each transmission takes the next stretch of a WAV file."""

    def __init__(self, path: Path):
        self.samples = read_wav(path)
        self.device, self.error, self.level, self.running = path.name, None, 5, True
        self._at = 0

    def start(self) -> bool:
        return True

    def stop(self):
        pass

    def between(self, t0: float, t1: float):
        n = min(int((t1 - t0) * RATE), len(self.samples))
        if self._at + n > len(self.samples):
            self._at = 0
        out = self.samples[self._at:self._at + n]
        self._at += n
        return out


def _nvidia_dll_dirs():
    """ctranslate2 needs the CUDA DLLs on the path: pip puts them in site-packages/nvidia/*/bin.
    SDR Multitool's environment already has them, so those are used when this one has none."""
    if sys.platform != "win32":
        return
    bases = [Path(sys.prefix), PLAN.parents[2] / ".venv"]
    for base in bases:
        dirs = list((base / "Lib" / "site-packages" / "nvidia").glob("*/bin"))
        for d in dirs:
            try:
                os.add_dll_directory(str(d))
            except OSError:
                continue
            if str(d) not in os.environ.get("PATH", ""):
                os.environ["PATH"] = str(d) + os.pathsep + os.environ.get("PATH", "")
        if dirs:
            return


class Transcriber(threading.Thread):
    """One clip at a time, at low priority, never while a firmware build is running."""

    GPU_MODEL = "mobiuslabsgmbh/faster-whisper-large-v3-turbo"
    CPU_MODEL = "base.en"
    VOCAB = VOCAB             # names put in front of the model; Tower swaps in airport ones
    NAME = "scanner-transcribe"

    def __init__(self, model: str | None, device: str, done):
        super().__init__(name=self.NAME, daemon=True)
        self.want, self.want_device, self.done = model, device, done
        self.jobs: queue.Queue = queue.Queue(maxsize=50)
        self.device: str | None = None
        self.model_id: str | None = None
        self._model = None

    def _load(self):
        if self._model is not None:
            return self._model
        _nvidia_dll_dirs()
        from faster_whisper import WhisperModel
        gpu = False
        if self.want_device != "cpu":
            try:
                import ctranslate2
                gpu = ctranslate2.get_cuda_device_count() > 0
            except Exception:  # noqa: BLE001
                gpu = False
        if gpu:
            try:
                self.model_id = self.want or self.GPU_MODEL
                self._model = WhisperModel(self.model_id, device="cuda", compute_type="float16")
                self.device = "GPU"
            except Exception as e:  # noqa: BLE001
                log.warning("GPU transcription unavailable (%s); using the CPU", e)
        if self._model is None:
            self.model_id = self.want or self.CPU_MODEL
            self._model = WhisperModel(self.model_id, device="cpu", compute_type="int8", cpu_threads=2)
            self.device = "CPU"
        log.info("speech model %s on the %s", self.model_id, self.device)
        return self._model

    def transcribe(self, samples, hint: str = "") -> tuple[str, int]:
        """(text, conf): conf 0 nothing intelligible, 1 low confidence, 2 normal."""
        import numpy as np
        a = samples.astype(np.float32) / 32768.0
        if len(a) < RATE * 0.8:
            return "", 0
        peak = float(np.max(np.abs(a)))
        if peak < 0.004:                      # digital silence: nothing is plugged in
            return "", 0
        a = a * min(20.0, 0.9 / peak)
        prompt = self.VOCAB + (f" {hint}." if hint else "")
        try:
            return self._decode(self._load(), a, prompt)
        except RuntimeError as e:
            if self.device != "GPU":
                raise
            log.warning("GPU transcription failed (%s); falling back to the CPU", e)
            from faster_whisper import WhisperModel
            self.model_id = self.CPU_MODEL
            self._model = WhisperModel(self.model_id, device="cpu", compute_type="int8", cpu_threads=2)
            self.device = "CPU"
            return self._decode(self._model, a, prompt)

    @staticmethod
    def _decode(model, audio, prompt: str) -> tuple[str, int]:
        segs, _ = model.transcribe(audio, language="en", beam_size=5, condition_on_previous_text=False,
                                   vad_filter=True, temperature=0.0, initial_prompt=prompt, word_timestamps=True)
        out: list[str] = []
        probs: list[float] = []
        unsure: list[str] = []

        def flush():
            if unsure:
                out.append("(" + " ".join(unsure) + "?)")
                unsure.clear()

        for s in segs:
            # Noise decodes as low-probability or repetitive text: drop it rather than show an invention.
            if s.avg_logprob < -1.0 or s.no_speech_prob > 0.8 or s.compression_ratio > 2.4:
                continue
            for w in s.words or []:
                word = w.word.strip()
                if not word:
                    continue
                probs.append(w.probability)
                if w.probability < 0.4:
                    unsure.append(word.strip(".,"))
                else:
                    flush()
                    out.append(word)
        flush()
        text = " ".join(out).strip()
        norm = re.sub(r"[^a-z0-9 ]", "", text.lower()).strip()
        if not norm or not probs:
            return "", 0
        if len(norm) > 12 and norm in re.sub(r"[^a-z0-9 ]", "", prompt.lower()):
            return "", 0                      # it recited the vocabulary: no speech
        mean = sum(probs) / len(probs)
        weak = sum(p < 0.4 for p in probs) / len(probs)
        return text, 1 if (mean < 0.6 or weak > 0.35) else 2

    def run(self):
        try:
            import psutil
            psutil.Process().nice(psutil.BELOW_NORMAL_PRIORITY_CLASS if sys.platform == "win32" else 10)
        except Exception:  # noqa: BLE001
            pass
        while True:
            entry, samples = self.jobs.get()
            waited = 0
            while (FIRMWARE / ".build.lock").exists() and waited < 2700:     # a firmware build has the PC
                time.sleep(10)
                waited += 10
            try:
                t0 = time.time()
                text, conf = self.transcribe(samples, entry["name"])
                log.info("transcript %s %.1fs audio in %.1fs conf %d: %s", entry["name"], len(samples) / RATE,
                         time.time() - t0, conf, text[:80])
            except Exception as e:  # noqa: BLE001
                log.warning("transcription failed: %s: %s", type(e).__name__, e)
                text, conf = "", 0
            self.done(entry, text, conf)


class Feeder:
    def __init__(self, args):
        self.args = args
        self.plan = Plan(Path(args.plan))
        self.link = Link(args.port, self.plan, demo=args.demo)
        self.link.on_reading = self.on_reading
        self.audio = None
        if args.audio_file:
            self.audio = FileAudio(Path(args.audio_file))
        elif not args.no_audio and not args.demo:
            self.audio = LineIn(args.audio_device)
            if not self.audio.start():
                log.warning("no scanner audio: %s", self.audio.error)
        self.stt = None
        if self.audio is not None and not args.no_transcribe:
            self.stt = Transcriber(args.model, args.device, self.on_transcript)
            self.stt.start()
        self.lock = threading.Lock()
        self.history: list[dict] = []            # newest first
        self.next_id = 1
        self.dirty = True
        self.cur: dict | None = None             # the transmission in progress
        self.on_freq: int | None = None          # the channel shown now
        self.on_since = 0.0
        self.last_open = 0.0
        self.last_freq: int | None = None
        self.silent_clips = 0
        self._load()

    # -- history ----------------------------------------------------------------------------------
    def _load(self):
        rows: dict[int, dict] = {}
        try:
            for line in HISTORY.read_text(encoding="utf-8").splitlines():
                try:
                    r = json.loads(line)
                    rows[int(r["id"])] = r
                except (ValueError, KeyError):
                    continue
        except OSError:
            pass
        keep = [r for r in rows.values() if r["ts"] >= time.time() - 2 * 86400]
        keep.sort(key=lambda r: r["ts"], reverse=True)
        self.history = keep
        self.next_id = max(rows, default=0) + 1
        if not self.args.demo:
            LOGS.mkdir(exist_ok=True)
            HISTORY.write_text("".join(json.dumps(r) + "\n" for r in reversed(keep)), encoding="utf-8")
        self._sweep_clips()

    def _save(self, entry: dict):
        if self.args.demo:
            return                               # made-up traffic stays out of the log
        with HISTORY.open("a", encoding="utf-8") as f:
            f.write(json.dumps(entry) + "\n")

    def _sweep_clips(self):
        if not CLIPS.is_dir():
            return
        for f in CLIPS.glob("*.wav"):
            try:
                if f.stat().st_mtime < time.time() - KEEP_CLIPS_S:
                    f.unlink()
            except OSError:
                pass

    # -- readings (scanner link thread) -------------------------------------------------------------
    def on_reading(self, now: float, freq: int | None, is_open: bool, rssi: int | None):
        with self.lock:
            cur = self.cur
            if cur is not None and ((is_open and freq != cur["freq_hz"]) or (not is_open and now - cur["end"] >= HANG_S)):
                self.cur = None
                self._finish(cur)
                cur = None
            if is_open and freq:
                if cur is None:
                    self.cur = cur = {"freq_hz": freq, "start": now, "end": now, "rssi": rssi}
                cur["end"] = now
                if rssi is not None:
                    cur["rssi"] = max(cur["rssi"] or 0, rssi)
                self.last_open, self.last_freq = now, freq
            if freq != self.on_freq:
                self.on_freq, self.on_since = freq, now

    def _finish(self, hit: dict):
        dur = hit["end"] - hit["start"] + POLL_S
        if dur < MIN_HIT_S:
            return
        ch = self.plan.lookup(hit["freq_hz"])
        entry = {"id": self.next_id, "ts": round(hit["start"], 2), "freq_hz": hit["freq_hz"], "ch": ch["ch"],
                 "name": ch["name"], "group": ch["group"], "cat": ch["cat"], "dur": round(dur, 1),
                 "rssi": hit["rssi"], "text": "", "conf": 0, "clip": None}
        self.next_id += 1
        if self.audio is not None and self.audio.running:
            samples = self.audio.between(hit["start"] - 0.3, min(hit["end"], hit["start"] + MAX_CLIP_S) + 0.5)
            quiet = len(samples) == 0 or int(abs(samples).max()) < 130
            self.silent_clips = self.silent_clips + 1 if quiet else 0
            if not quiet:
                if not self.args.demo:
                    entry["clip"] = self._write_clip(entry, samples)
                if self.stt is not None:
                    try:
                        self.stt.jobs.put_nowait((entry, samples))
                    except queue.Full:
                        pass
        self.history.insert(0, entry)
        del self.history[2000:]
        self._save(entry)
        self.dirty = True
        log.info("heard %s %.4f MHz %.1fs", entry["name"], entry["freq_hz"] / 1e6, entry["dur"])

    def _write_clip(self, entry: dict, samples) -> str | None:
        try:
            CLIPS.mkdir(parents=True, exist_ok=True)
            name = time.strftime("%Y%m%d_%H%M%S", time.localtime(entry["ts"])) + f"_{entry['freq_hz'] / 1e6:.4f}.wav"
            with wave.open(str(CLIPS / name), "wb") as w:
                w.setnchannels(1)
                w.setsampwidth(2)
                w.setframerate(RATE)
                w.writeframes(samples.tobytes())
            return name
        except OSError as e:
            log.warning("clip not saved: %s", e)
            return None

    def on_transcript(self, entry: dict, text: str, conf: int):
        with self.lock:
            entry["text"], entry["conf"] = text, conf
            self._save(entry)
            self.dirty = True

    # -- what the screen gets ---------------------------------------------------------------------
    def audio_ok(self) -> bool:
        return self.audio is not None and self.audio.running and self.silent_clips < 3

    def status(self) -> tuple[list[str], tuple]:
        """The st/now/last lines and a key that changes when they need sending again."""
        now = time.time()
        t, freq, is_open, rssi = self.link.reading
        link = self.link
        fresh = now - t < 3
        banks = "".join(self.plan.banks)
        if link.mode == "-" or not fresh:
            state = "OFF"
        elif is_open or (freq and freq == self.last_freq and now - self.last_open < LINGER_S):
            state = "RX"
        elif freq and (link.held or now - self.on_since > LINGER_S):
            state = "HOLD"
        else:
            state = "SCAN"
        note = clean(link.note, 70) if state == "OFF" else ""
        lines = [f"st\t{state}\t{link.mode}\t{int(self.audio_ok())}\t{int(link.can_key)}\t{banks}\t{note}"]
        key: tuple = (state, link.mode, self.audio_ok(), link.can_key, note)
        if state in ("RX", "HOLD") and freq:
            ch = self.plan.lookup(freq)
            cur = self.cur
            talk = (now - cur["start"]) if (cur and is_open) else 0.0
            sig = 0 if rssi is None else max(1, min(5, 1 + (rssi - 350) // 30))
            lvl = self.audio.level if (self.audio_ok() and is_open) else 0
            lines.append(f"now\t{ch['ch']}\t{freq / 1e6:.4f}\t{ch['cat']}\t{scr(ch['name'], 60)}\t"
                         f"{scr(ch['group'], 40)}\t{talk:.1f}\t{sig}\t{lvl}\t{int(is_open)}")
            key += (freq, is_open, sig, lvl, cur["start"] if cur else 0)
        if self.history:
            h = self.history[0]
            lines.append(f"last\t{time.strftime('%H:%M', time.localtime(h['ts']))}\t{h['cat']}\t{scr(h['name'], 40)}")
            key += (h["id"],)
        return lines, key

    def lists(self) -> list[str]:
        rows = self.history[:20]
        lines = [f"hist\t{len(rows)}"]
        budget = 4200
        for i, h in enumerate(rows):
            text = clean(h["text"].replace("[", "(").replace("]", ")"), 420 if i < 6 else 160) if h["conf"] else ""
            text = text[:max(0, budget)]
            budget -= len(text)
            lines.append(f"h\t{h['id']}\t{time.strftime('%H:%M', time.localtime(h['ts']))}\t{h['cat']}\t"
                         f"{max(1, round(h['dur']))}\t{h['conf'] if text else 0}\t{h['freq_hz'] / 1e6:.4f}\t"
                         f"{scr(h['name'], 60)}\t{text}")
        midnight = time.mktime(time.localtime()[:3] + (0, 0, 0, 0, 0, -1))
        tally: dict[int, list] = {}
        for h in self.history:
            if h["ts"] < midnight:
                break
            t = tally.setdefault(h["freq_hz"], [h["cat"], 0, 0.0, h["name"]])
            t[1] += 1
            t[2] += h["dur"]
        top = sorted(tally.values(), key=lambda t: (-t[1], -t[2]))[:8]
        lines.append(f"tops\t{len(top)}")
        lines += [f"top\t{c}\t{n}\t{round(s)}\t{scr(name, 40)}" for c, n, s, name in top]
        return lines


class KeyScreen(Screen):
    """The screen connection, plus the firmware's "Key" text sensor (HOLD / SCAN / SKIP taps)."""

    def __init__(self, host: str, on_key):
        super().__init__(host, "set_scanner", "sensecap-scanner")
        self.on_key = on_key
        self.fresh = False

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        key = next((e.key for e in entities if isinstance(e, TextSensorInfo) and e.object_id == "key"), None)
        since = time.time()

        def on_state(st):
            # The value held from before this connection arrives straight away: that isn't a new press.
            if isinstance(st, TextSensorState) and st.key == key and not st.missing_state and time.time() - since > 2:
                self.on_key(st.state.partition("#")[0])

        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else " (no set_scanner action: other firmware?)")
        self.fresh = True
        self.connected.set()


def transcribe_file(args) -> int:
    samples = read_wav(Path(args.audio_file))[: MAX_CLIP_S * RATE]
    stt = Transcriber(args.model, args.device, None)
    t0 = time.time()
    text, conf = stt.transcribe(samples)
    print(f"{len(samples) / RATE:.1f}s audio, {time.time() - t0:.1f}s on the {stt.device or '-'} ({stt.model_id or 'not loaded'})")
    print(f"conf {conf} ({['nothing intelligible', 'low confidence', 'normal'][conf]}): {text}")
    return 0


async def run(args):
    feeder = Feeder(args)

    def on_key(key: str):
        if key in ("hold", "scan", "skip"):
            feeder.link.keys.put(key)

    screen = None if args.print else KeyScreen(args.host, on_key)
    if screen:
        await screen.start()
    feeder.link.start()
    if args.once:
        await asyncio.sleep(2.5)     # let the link find the scanner first
    last_key, last_sent, last_full, last_sweep = None, 0.0, 0.0, time.time()
    try:
        while True:
            await asyncio.sleep(0.25)
            now = time.time()
            with feeder.lock:
                lines, key = feeder.status()
                full = feeder.dirty or now - last_full > 60 or (screen is not None and screen.fresh)
                if key == last_key and not full and now - last_sent < 5:
                    continue
                if full:
                    lines += feeder.lists()
            msg = "\n".join(lines)
            if screen:
                if not await screen.send(msg):
                    continue
                screen.fresh = False
            else:
                print("----", time.strftime("%H:%M:%S"))
                print(msg, flush=True)
            last_key, last_sent = key, now
            if full:
                feeder.dirty, last_full = False, now
            if args.once:
                return
            if now - last_sweep > 3600:
                feeder._sweep_clips()
                last_sweep = now
    finally:
        feeder.link.stop()
        feeder.link.join(timeout=3)
        if feeder.audio is not None:
            feeder.audio.stop()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-scanner.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them")
    ap.add_argument("--once", action="store_true", help="with --print: one update and exit")
    ap.add_argument("--port", help="the scanner's COM port (default: find the cable)")
    ap.add_argument("--plan", default=str(PLAN), help="channel names: SDR Multitool's plan.json")
    ap.add_argument("--audio-device", default="Line In", help="part of the sound input's name")
    ap.add_argument("--audio-file", help="take transmission audio from this WAV instead of the sound input")
    ap.add_argument("--no-audio", action="store_true", help="no recording and no transcripts")
    ap.add_argument("--no-transcribe", action="store_true", help="record clips but don't transcribe")
    ap.add_argument("--model", help="faster-whisper model (default: large-v3-turbo on the GPU, base.en on the CPU)")
    ap.add_argument("--device", choices=["auto", "cpu"], default="auto")
    ap.add_argument("--list-audio", action="store_true", help="list sound inputs and exit")
    ap.add_argument("--demo", action="store_true", help="made-up traffic, no scanner needed; nothing is logged")
    args = ap.parse_args()
    setup_logging("scanner", console=not args.print)
    if args.list_audio:
        for d in LineIn.inputs():
            print(f"{d['id']:3d}  {d['api']:<18} {d['rate']:6d} Hz  {d['name']}")
        return
    if args.audio_file and args.once and not args.demo:
        sys.exit(transcribe_file(args))
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
