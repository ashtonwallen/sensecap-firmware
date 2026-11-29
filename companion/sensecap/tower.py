"""Tower: Portland Jetport (KPWM) air traffic control voice as text, for the Tower firmware.

The radio
  The RTL-SDR Blog V4 normally belongs to SDR Multitool's plane service (port 8074), which decodes ADS-B
  on it. While Tower is on the screen this feeder borrows the dongle through the service's lease
  (POST /api/lease, renewed every 10 s; the service shows network aircraft from adsb.fi meanwhile) and
  gives it back when the screen goes to another firmware, disconnects, or this feeder stops. A crash
  gives it back too: the lease runs out after 30 s. If SDR Multitool itself holds the lease, Tower waits.
  With a dedicated 1090 MHz stick in the service, no lease is needed and the V4 is opened directly.

  One 2.4 MHz tuning covers the selected frequency and every other button within about 1 MHz of it, so
  the buttons show which channels are active while one is transcribed. Squelch, channel filter and the
  AM demodulator are SDR Multitool's own (sdrmt.dsp), imported from its folder.

Transcripts
  Each transmission (squelch open to squelch closed, or 30 s pieces of a continuous one such as the ATIS)
  is transcribed on this PC with faster-whisper, through the Scanner feeder's Transcriber: Whisper
  large-v3-turbo on the GPU, base.en on the CPU, with KPWM names in the prompt. Words the model was
  unsure of are put in brackets with a question mark; noise gives no text at all. A repeat of the same
  ATIS is not shown again.
  Clips are kept a day under logs/tower_audio for checking the text against the audio.

Aircraft
  Callsigns in the text are matched (SDR Multitool's voice.match) against aircraft from the plane service
  (aircraft.json with the network feed), and the match's type, route, altitude and position go to the
  screen. Type and route come from Plane Spotter's lookup (offline database, then adsbdb.com).

Lines sent with set_tower (tab-separated):
  st    <LIVE|WAIT|BUSY|OFF>  selected index  receiving 0/1  signal 0-5  note  model
  act   one character per button: 2 receiving now, 1 heard in the last 2 minutes, 0 quiet, - not watched
  list  n          then n lines, oldest first:  e  id  hh:mm  button  seconds  conf  key  callsign  text
  ac    key  callsign  type  type name  route  altitude ft  distance nm  direction  climb  speed kt  where
In the text, {..} marks a callsign and (..?) words the model was unsure of. conf: 0 nothing clear
(the text is then the number of calls in a row with no clear words, if more than one), 1 low confidence,
2 normal. A message without list leaves the transcript alone.

Run:  uv run python -m sensecap.tower [--host sensecap-tower.local] [--print] [--once] [--freq TWR]
      --audio-file clip.wav --once   transcribe a WAV and print the result (no radio)
"""
import argparse
import asyncio
import difflib
import json
import logging
import queue
import re
import sys
import threading
import time
import urllib.request
import wave
from pathlib import Path

import httpx

from . import LOGS
from .common import Screen, clean, setup_logging
from .planes import Lookup, from_readsb, xy
from .scanner import RATE, Transcriber, read_wav

log = logging.getLogger("sensecap.tower")

SDRMT_ROOT = Path(r"D:\Projects\Apps\SDRMultitool")
PLANESVC = "http://127.0.0.1:8074"
HOLDER = "SenseCAP Tower"
HISTORY = LOGS / "tower_history.jsonl"
CLIPS = LOGS / "tower_audio"
KEEP_CLIPS_S = 86400

# The buttons, in the firmware's order (BUTTONS in firmware/tower.h).
# Source: FAA chart supplement data for KPWM as shown on AirNav (FAA information effective 26 Nov 2026).
FREQS = [
    {"id": "TWR", "name": "TOWER", "hz": 120_900_000, "hours": (5 * 60 + 45, 24 * 60)},
    {"id": "GND", "name": "GROUND", "hz": 121_900_000, "hours": (5 * 60 + 45, 24 * 60)},
    {"id": "APP", "name": "APPROACH", "hz": 119_750_000, "hours": (5 * 60 + 45, 24 * 60)},
    {"id": "ATIS", "name": "ATIS", "hz": 119_050_000, "hours": None},
    {"id": "CTR", "name": "CENTER", "hz": 132_400_000, "hours": None},
    {"id": "GRD", "name": "GUARD", "hz": 121_500_000, "hours": None},
]
ATIS = 3

SAMPLE_RATE = 2_400_000
AUDIO_RATE = 24_000
GAIN_DB = 40.2              # SDR Multitool's airband default
SQUELCH_DB = 8.0
HANG_S = 1.5                # a transmission ends when the squelch has been closed this long
MIN_TX_S = 0.7
MAX_TX_S = 30.0             # continuous stations (ATIS) are cut into pieces this long
DC_GAP = 150_000            # keep the selected channel this far from the tuner's centre spike
RECENT_S = 120
GIVE_BACK_S = 20            # screen gone this long: the dongle goes back to the plane service

VOCAB = ("Portland International Jetport air traffic control. Portland Tower, Portland Ground, Portland Approach, "
         "Portland Departure, Boston Center, ATIS information alpha, runway two niner, runway one one, runway "
         "three six, runway one eight, cleared to land, cleared for takeoff, line up and wait, taxi via alpha, "
         "hold short, contact departure, squawk, descend and maintain, climb and maintain, altimeter, wind, "
         "visibility, ceiling, ILS approach, visual approach, traffic, JetBlue, Delta, American, United, "
         "Southwest, Endeavor, Republic, SkyWest, Piedmont, Envoy, FedEx, UPS, Cape Air, November, Skyhawk, "
         "Cherokee, Bonanza, Gray, Augusta, Sanford, Brunswick, Kennebunk, Casco Bay, Cape Elizabeth.")


NOISE_PHRASES = {"we ll be right back", "well be right back", "thank you", "thanks for watching",
                 "thank you for watching", "bye", "you", "okay", "so", "subscribe"}


class AtcTranscriber(Transcriber):
    # Scanner's models (large-v3-turbo on the GPU). The ATC fine-tune SDR Multitool uses
    # (--model jacktol/whisper-medium.en-fine-tuned-for-ATC-faster-whisper) turned Portland traffic
    # into European airline and city names with full confidence, so it is not the default here.
    VOCAB = VOCAB
    NAME = "tower-transcribe"

    def transcribe(self, samples, hint: str = "") -> tuple[str, int]:
        # No channel name after the vocabulary: on weak audio the model answered with just that name
        # ("(Approach?)"). For the same reason a reply of one or two words that all come from the
        # vocabulary, with nothing else, counts as nothing heard.
        text, conf = super().transcribe(samples, "")
        words = re.findall(r"[a-z]+", text.lower())
        vocab = set(re.findall(r"[a-z]+", VOCAB.lower()))
        if words and len(words) <= 2 and conf < 2 and all(w in vocab for w in words):
            return "", 0
        # Whisper's stock phrases for noise (seen here on real squelch openings with nothing readable).
        if " ".join(words) in NOISE_PHRASES:
            return "", 0
        return text, conf


def sdrmt():
    """SDR Multitool's radio, DSP and callsign matching, imported from its folder."""
    if str(SDRMT_ROOT) not in sys.path:
        sys.path.insert(0, str(SDRMT_ROOT))
    import sdrmt.config
    import sdrmt.dsp.channels
    import sdrmt.dsp.core
    import sdrmt.radio.rtlsdr
    import sdrmt.voice
    return sdrmt


def pick_center(sel_hz: int) -> int:
    """A tuning with the selected channel off the centre spike and as many other buttons inside as fit."""
    best, best_key = sel_hz + DC_GAP, None
    span = SAMPLE_RATE * 0.44
    for step in range(-40, 41):
        c = sel_hz + step * 25_000
        if abs(c - sel_hz) < DC_GAP or abs(c - sel_hz) > span - 20_000:
            continue
        inside = [f["hz"] for f in FREQS if abs(f["hz"] - c) <= span]
        if any(abs(h - c) < 40_000 for h in inside):
            continue
        key = (len(inside), -abs(c - sel_hz))
        if best_key is None or key > best_key:
            best, best_key = c, key
    return best


# ---- the plane service's lease ----------------------------------------------------------------------

class Lease:
    def __init__(self, url: str = PLANESVC):
        self.url = url
        self.id: str | None = None
        self.renew_at = 0.0
        self.note = ""

    def _call(self, path: str, body: dict | None = None, timeout: float = 3.0) -> dict:
        data = None if body is None else json.dumps(body).encode()
        req = urllib.request.Request(self.url + path, data=data, method="GET" if body is None else "POST",
                                     headers={"Content-Type": "application/json"})
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return json.loads(r.read())

    def take(self) -> str:
        """'lent' (the service let go), 'free' (no service, or it has its own stick), or 'busy' (someone else)."""
        try:
            st = self._call("/api/status", timeout=2)
        except (OSError, ValueError):
            self.note = "Plane service not running"
            return "free"
        other = (st.get("lease") or {}).get("holder")
        if other and other != HOLDER:
            self.note = f"{other} has the dongle"
            return "busy"
        try:
            r = self._call("/api/lease", {"holder": HOLDER, "ttl_s": 30}, timeout=15)
        except (OSError, ValueError) as e:
            self.note = f"Lease refused: {e}"
            return "busy"
        if not r.get("needed", True):
            self.note = "Plane service has its own stick"
            return "free"
        self.id = (r.get("lease") or {}).get("id")
        self.renew_at = time.time() + 10
        self.note = ""
        log.info("plane service lent the dongle")
        return "lent" if self.id else "busy"

    def renew(self) -> bool:
        if not self.id or time.time() < self.renew_at:
            return True
        self.renew_at = time.time() + 10
        try:
            ok = bool(self._call("/api/lease/renew", {"id": self.id}).get("ok"))
        except (OSError, ValueError):
            return True                       # the service went away: nothing to renew against
        if not ok:
            log.warning("lease lost (expired or taken by another program)")
            self.id = None
        return ok

    def end(self):
        if not self.id:
            return
        try:
            self._call("/api/lease/end", {"id": self.id})
            log.info("gave the dongle back to the plane service")
        except (OSError, ValueError) as e:
            log.warning("lease end failed (%s); it runs out by itself in 30 s", e)
        self.id = None


# ---- the radio --------------------------------------------------------------------------------------

class Radio(threading.Thread):
    """Opens the dongle while `want` is set, follows `sel`, cuts transmissions on the selected channel."""

    def __init__(self, on_tx, gain_db: float = GAIN_DB, squelch_db: float = SQUELCH_DB):
        super().__init__(name="tower-radio", daemon=True)
        self.on_tx, self.gain_db, self.squelch_db = on_tx, gain_db, squelch_db
        self.want = False
        self.sel = 0
        self.state, self.note = "OFF", "Starting"
        self.rx = False
        self.snr = 0.0
        self.heard = [0.0] * len(FREQS)       # last time each button's squelch was open
        self.open_now = [False] * len(FREQS)
        self.watched = [False] * len(FREQS)
        self.lease = Lease()
        self._halt = threading.Event()
        self._dev = None
        self._reader: threading.Thread | None = None
        self._blocks: queue.Queue = queue.Queue(maxsize=40)
        self._center = 0
        self._tuned_sel = -1

    def stop(self):
        self._halt.set()

    # -- open / close -------------------------------------------------------------------------------
    def _open(self) -> bool:
        m = sdrmt()
        cfg = m.config.load()
        got = self.lease.take()
        if got == "busy":
            self.state, self.note = "BUSY", self.lease.note
            return False
        rtl = m.radio.rtlsdr
        err = ""
        for _ in range(8):                     # the service closes the dongle just before it answers
            try:
                devs = rtl.list_devices(cfg.dll_path)
                dev = rtl.pick_general_dongle(devs, cfg.radio_serial, cfg.planes.serial)
                if dev is None:
                    raise rtl.RtlSdrError("No dongle plugged in")
                self._dev = rtl.RtlSdr(cfg.dll_path, dev["index"])
                break
            except rtl.RtlSdrError as e:
                err = str(e)
                self._halt.wait(0.5)
        if self._dev is None:
            self.lease.end()
            self.state, self.note = "BUSY", "Dongle in use by another program" if "code" in err else err
            return False
        self._center = pick_center(FREQS[self.sel]["hz"])
        self._tuned_sel = self.sel
        self._dev.configure(self._center, SAMPLE_RATE, self.gain_db, cfg.ppm)
        self._blocks = queue.Queue(maxsize=40)
        dev = self._dev

        def put(block: bytes):
            try:
                self._blocks.put_nowait(block)
            except queue.Full:
                pass                           # processing fell behind: drop a block rather than lag

        self._reader = threading.Thread(target=dev.read_async, args=(put,), name="tower-iq", daemon=True)
        self._reader.start()
        self.state, self.note = "LIVE", ""
        log.info("listening on %s %.3f MHz (tuned %.3f)", FREQS[self.sel]["name"], FREQS[self.sel]["hz"] / 1e6,
                 self._center / 1e6)
        return True

    def _close(self):
        dev, self._dev = self._dev, None
        if dev is not None:
            dev.cancel_async()
            if self._reader is not None:
                self._reader.join(timeout=3)
            dev.close()
            log.info("dongle closed")
        self._reader = None
        self.lease.end()
        self.rx, self.snr = False, 0.0
        self.open_now = [False] * len(FREQS)
        self.watched = [False] * len(FREQS)

    # -- loop ---------------------------------------------------------------------------------------
    def run(self):
        retry_at = 0.0
        try:
            while not self._halt.is_set():
                if not self.want:
                    if self._dev is not None:
                        self._close()
                    self.state, self.note = "WAIT", "Tower not on screen"
                    self._halt.wait(0.3)
                    continue
                if self._dev is None:
                    if time.time() < retry_at:
                        self._halt.wait(0.3)
                        continue
                    try:
                        if not self._open():
                            retry_at = time.time() + 10
                            continue
                    except Exception as e:  # noqa: BLE001 - driver missing, config unreadable
                        log.warning("radio failed to start: %s", e)
                        self._close()
                        self.state, self.note, retry_at = "OFF", str(e)[:70], time.time() + 30
                        continue
                    self._listen()
                    self._close()
                    retry_at = time.time() + 3
        finally:
            self._close()

    def _listen(self):
        m = sdrmt()
        from scipy import signal
        core, ChannelMonitor = m.dsp.core, m.dsp.channels.ChannelMonitor
        band = signal.butter(4, [300, 3000], "bandpass", fs=AUDIO_RATE, output="sos")
        monitor = chan = demod = None
        zi = None
        tx = None
        last_open, last_block = 0.0, time.time()
        while self.want and not self._halt.is_set():
            if not self.lease.renew():
                self.state, self.note = "BUSY", "Lease lost"
                return
            if self.sel != self._tuned_sel:
                if tx:
                    self._finish(tx)
                    tx = None
                self._center = pick_center(FREQS[self.sel]["hz"])
                self._dev.set_center_freq(self._center)
                self._tuned_sel, monitor = self.sel, None
                log.info("now on %s", FREQS[self.sel]["name"])
            try:
                block = self._blocks.get(timeout=0.5)
            except queue.Empty:
                if time.time() - last_block > 10:
                    self.state, self.note = "OFF", "Dongle stopped sending"
                    return
                continue
            last_block = now = time.time()
            x = core.cu8_to_complex(block)
            sel_hz = FREQS[self._tuned_sel]["hz"]
            if monitor is None:
                freqs = [f["hz"] for f in FREQS if abs(f["hz"] - self._center) <= SAMPLE_RATE * 0.44]
                monitor = ChannelMonitor(freqs, self.squelch_db)
                chan = core.Channel(SAMPLE_RATE, sel_hz - self._center, AUDIO_RATE, 7_000)
                demod = core.AmDemod(AUDIO_RATE)
                zi = signal.sosfilt_zi(band) * 0.0
                self.watched = [f["hz"] in freqs for f in FREQS]
            opened = monitor.update(x, self._center, SAMPLE_RATE)
            for i, f in enumerate(FREQS):
                o = bool(opened.get(f["hz"]))
                self.open_now[i] = o
                if o:
                    self.heard[i] = now
            audio, zi = signal.sosfilt(band, demod(chan(x)), zi=zi)
            is_open = bool(opened.get(sel_hz))
            self.snr = monitor.snr(sel_hz)
            if is_open:
                last_open = now
                if tx is None:
                    tx = {"sel": self._tuned_sel, "start": now, "audio": [], "peak": 0.0}
            self.rx = tx is not None
            if tx is not None:
                tx["audio"].append(audio.astype("float32"))
                tx["peak"] = max(tx["peak"], self.snr)
                if (not is_open and now - last_open >= HANG_S) or now - tx["start"] >= MAX_TX_S:
                    self._finish(tx)
                    tx = None
        if tx:
            self._finish(tx)

    def _finish(self, tx: dict):
        import numpy as np
        from scipy import signal
        a = np.concatenate(tx["audio"]) if tx["audio"] else np.zeros(0, np.float32)
        dur = len(a) / AUDIO_RATE
        if dur - HANG_S * 0.8 < MIN_TX_S:
            return
        a = signal.resample_poly(a, 2, 3)      # 24 kHz -> 16 kHz for Whisper
        peak = float(np.max(np.abs(a))) or 1.0
        samples = (np.clip(a / peak * 0.9, -1, 1) * 32767).astype(np.int16)
        self.on_tx(tx["sel"], tx["start"], round(dur - HANG_S * 0.8, 1), round(tx["peak"], 1), samples)


# ---- callsigns -----------------------------------------------------------------------------------------

def mark_callsigns(text: str, voice, matched: str | None) -> str:
    """Puts {..} round callsigns: an airline name or 'November' followed by spoken digits and letters.
    Unsure words keep their (..?) brackets inside."""
    words = text.split(" ")
    norm = [re.sub(r"[^a-z0-9\-]", "", w.lower()) for w in words]
    names = set(voice.TELEPHONY.values())

    def char(i):
        w = norm[i]
        if w.isdigit():
            return w
        return voice.NUMBERS.get(w) or voice.PHONETIC.get(w)

    marks: list[tuple[int, int]] = []
    i = 0
    while i < len(words):
        start = i
        two = i + 1 < len(words) and f"{norm[i]} {norm[i + 1]}" in names
        if two or norm[i] in names:
            j = i + (2 if two else 1)
            run = ""
            k = j
            while k < len(words) and char(k) is not None and len(run) < 7:
                run += char(k)
                k += 1
            if any(c.isdigit() for c in run) and len(run) >= 2:
                marks.append((start, k))
                i = k
                continue
        if norm[i] == "november":
            run, k = "", i + 1
            while k < len(words) and char(k) is not None and len(run) < 6:
                run += char(k)
                k += 1
            if len(run) >= 2 and any(c.isdigit() for c in run):
                marks.append((start, k))
                i = k
                continue
        i += 1
    if matched and not marks:
        # The match came from a run without a spoken airline name ("one two three cleared to land").
        num = re.sub(r"^[A-Z]{2,3}(?=\d)", "", matched.upper()).lstrip("N")
        i = 0
        while i < len(words):
            run, k = "", i
            while k < len(words) and char(k) is not None:
                run += char(k)
                k += 1
            if k > i and run.upper() in (num, num[-3:]):
                marks.append((i, k))
                break
            i = max(k, i + 1)
    out = list(words)
    for a, b in marks:
        out[a] = "{" + out[a]
        out[b - 1] = out[b - 1] + "}"
    return " ".join(out)


# ---- the feeder -----------------------------------------------------------------------------------------

def scr(text: str, limit: int) -> str:
    return clean(str(text or "").replace("&", "+").replace("\t", " "), limit)


class Feeder:
    def __init__(self, args):
        self.args = args
        self.lock = threading.Lock()
        self.entries: list[dict] = []           # oldest first
        self.next_id = 1
        self.dirty = True
        self.aircraft: dict[str, dict] = {}     # hex -> plane (from the plane service)
        self.look: Lookup | None = None
        self.voice = sdrmt().voice
        self.stt = AtcTranscriber(args.model, args.device, self.on_transcript)
        self.stt.start()
        self.radio = Radio(self.on_tx, args.gain, args.squelch)
        self.radio.sel = next((i for i, f in enumerate(FREQS) if f["id"] == args.freq), 0)
        self._load()

    # -- history -----------------------------------------------------------------------------------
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
        keep = sorted((r for r in rows.values() if r["ts"] >= time.time() - 2 * 86400 and r.get("done")),
                      key=lambda r: r["ts"])
        self.next_id = max(rows, default=0) + 1
        LOGS.mkdir(exist_ok=True)
        HISTORY.write_text("".join(json.dumps(r) + "\n" for r in keep), encoding="utf-8")
        for r in keep:
            if not r.get("repeat") and (r["conf"] or r["dur"] >= 2):
                self._add(r)
        self._sweep_clips()

    def _save(self, e: dict):
        with HISTORY.open("a", encoding="utf-8") as f:
            f.write(json.dumps(e) + "\n")

    def _sweep_clips(self):
        if CLIPS.is_dir():
            for f in CLIPS.glob("*.wav"):
                try:
                    if f.stat().st_mtime < time.time() - KEEP_CLIPS_S:
                        f.unlink()
                except OSError:
                    pass

    # -- transmissions (radio thread) ----------------------------------------------------------------
    def on_tx(self, sel: int, start: float, dur: float, peak: float, samples):
        f = FREQS[sel]
        e = {"id": self.next_id, "ts": round(start, 2), "sel": sel, "freq": f["id"], "dur": dur, "snr": peak,
             "text": "", "conf": 0, "ac": "", "cs": "", "done": False, "clip": None}
        self.next_id += 1
        try:
            CLIPS.mkdir(parents=True, exist_ok=True)
            name = time.strftime("%Y%m%d_%H%M%S", time.localtime(start)) + f"_{f['id']}.wav"
            with wave.open(str(CLIPS / name), "wb") as w:
                w.setnchannels(1)
                w.setsampwidth(2)
                w.setframerate(RATE)
                w.writeframes(samples.tobytes())
            e["clip"] = name
        except OSError as exc:
            log.warning("clip not saved: %s", exc)
        log.info("heard %s %.1fs peak %.0f dB", f["name"], dur, peak)
        try:
            self.stt.jobs.put_nowait(({"name": f["name"].title(), **e}, samples))
        except queue.Full:
            pass

    def on_transcript(self, job: dict, text: str, conf: int):
        e = {k: v for k, v in job.items() if k != "name"}
        e["text"], e["conf"], e["done"] = text, conf, True
        if conf == 0 and e["dur"] < 2:
            self._save(e)                      # a click or a carrier with no words: logged, not shown
            return
        if e["sel"] == ATIS and conf:
            with self.lock:
                recent = [r for r in self.entries if r["sel"] == ATIS and r["ts"] > e["ts"] - 1800 and r["text"]]
            plain = re.sub(r"[^a-z0-9 ]", "", text.lower())
            for r in recent:
                if difflib.SequenceMatcher(None, plain, re.sub(r"[^a-z0-9 ]", "", r["text"].lower())).ratio() > 0.55:
                    e["repeat"] = True
                    self._save(e)
                    return
        if conf:
            cands = []
            for p in list(self.aircraft.values()):
                reg = p.get("reg") or ""
                if not reg and self.look:
                    reg = self.look.local(p["hex"]).get("reg", "")
                cands.append({"icao": p["hex"], "callsign": p["callsign"], "registration": reg})
            m = self.voice.match(text, cands)
            if m:
                e["ac"], e["cs"] = m["icao"], m["callsign"] or ""
                log.info("matched %s (%s)", e["cs"], m["how"])
            e["text"] = mark_callsigns(text, self.voice, e["cs"] or None)
        with self.lock:
            self._add(e)
            self.dirty = True
        self._save(e)

    def _add(self, e: dict):
        last = self.entries[-1] if self.entries else None
        if (not e["conf"] and last and not last["conf"] and last["sel"] == e["sel"]
                and e["ts"] - last["ts"] < 600):
            # Calls with no clear words in a row become one entry with a count, not a column of them.
            last["calls"] = last.get("calls", 1) + 1
            last["dur"] = round(last["dur"] + e["dur"], 1)
            return
        self.entries.append(dict(e))
        del self.entries[:-200]

    # -- aircraft --------------------------------------------------------------------------------------
    async def poll_aircraft(self, http: httpx.AsyncClient):
        while True:
            try:
                r = await http.get(f"{PLANESVC}/data/aircraft.json", params={"net": 1}, timeout=4)
                now = time.time()
                planes = {}
                for a in r.json().get("aircraft", []):
                    p = from_readsb(a, now)
                    if p and p["hex"]:
                        planes[p["hex"]] = p
                self.aircraft = planes
            except Exception as exc:  # noqa: BLE001 - service down: no tagging, transcripts carry on
                log.debug("aircraft poll failed: %s", exc)
            await asyncio.sleep(5)

    def ac_line(self, hexid: str) -> str | None:
        p = self.aircraft.get(hexid)
        if not p:
            return None
        loc = self.look.local(hexid) if self.look else {}
        cs = p["callsign"] or loc.get("reg") or hexid.upper()
        typ = p.get("type") or loc.get("type") or ""
        tname = p.get("type_name") or loc.get("type_name") or ""
        route = ""
        if self.look and p["callsign"]:
            self.look.want("route", p["callsign"])
            rt = self.look.route(p["callsign"])
            if rt.get("orig") and rt.get("dest"):
                route = f"{rt['orig']} > {rt['dest']}"
        x, y = xy(p["lat"], p["lon"])
        dist = (x * x + y * y) ** 0.5
        dirs = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"]
        import math
        brg = (math.degrees(math.atan2(x, y)) + 360) % 360
        where = "ON THE GROUND" if p["ground"] else ""
        climb = "UP" if p["vr"] > 300 else "DOWN" if p["vr"] < -300 else "LEVEL"
        alt = 0 if p["ground"] else int(p["alt"] or 0)
        return "\t".join(["ac", hexid, scr(cs, 10), scr(typ, 6), scr(tname, 30), scr(route, 20), str(alt),
                          f"{dist:.0f}", dirs[int((brg + 22.5) // 45) % 8], climb, str(int(p["gs"] or 0)), where])

    # -- what the screen gets ----------------------------------------------------------------------------
    def status(self) -> tuple[list[str], tuple]:
        r, now = self.radio, time.time()
        sig = 0 if not r.rx else max(1, min(5, int((r.snr - 4) // 4)))
        note = r.note
        f = FREQS[r.sel]
        lt = time.localtime()
        mins = lt.tm_hour * 60 + lt.tm_min
        if r.state == "LIVE" and f["hours"] and not (f["hours"][0] <= mins < f["hours"][1]):
            note = "Closed 0000-0545, Boston Center on 132.40"
        model = (self.stt.model_id or AtcTranscriber.GPU_MODEL).split("/")[-1]
        model = model.replace("faster-whisper-", "WHISPER ").upper()
        act = "".join("-" if not r.watched[i] else "2" if r.open_now[i] else
                      "1" if now - r.heard[i] < RECENT_S else "0" for i in range(len(FREQS)))
        st = f"st\t{r.state}\t{r.sel}\t{int(r.rx)}\t{sig}\t{scr(note, 60)}\t{scr(model, 24)}"
        return [st, f"act\t{act}"], (r.state, r.sel, r.rx, sig, note, act)

    def lists(self) -> list[str]:
        with self.lock:
            rows = list(self.entries[-40:])
        lines = [f"list\t{len(rows)}"]
        acs = []
        for e in rows:
            text = scr(e["text"], 400) if e["conf"] else str(e.get("calls", "")) if e.get("calls", 1) > 1 else ""
            lines.append(f"e\t{e['id']}\t{time.strftime('%H:%M', time.localtime(e['ts']))}\t{e['sel']}\t"
                         f"{max(1, round(e['dur']))}\t{e['conf'] if text else 0}\t{e['ac'] or '-'}\t"
                         f"{scr(e['cs'], 10) or '-'}\t{text}")
            if e["ac"] and e["ac"] not in acs:
                acs.append(e["ac"])
        for a in acs:
            ln = self.ac_line(a)
            if ln:
                lines.append(ln)
        return lines


class TowerScreen(Screen):
    """The screen connection, plus the firmware's "View" text sensor (the selected button)."""

    def __init__(self, host: str, on_view):
        super().__init__(host, "set_tower", "sensecap-tower")
        self.on_view = on_view
        self.fresh = False

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        key = next((e.key for e in entities if isinstance(e, TextSensorInfo) and e.object_id == "view"), None)

        def on_state(st):
            if isinstance(st, TextSensorState) and st.key == key and not st.missing_state:
                self.on_view(st.state)

        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else " (no set_tower action: other firmware?)")
        self.fresh = True
        self.connected.set()


def transcribe_file(args) -> int:
    samples = read_wav(Path(args.audio_file))[: int(MAX_TX_S * 2) * RATE]
    stt = AtcTranscriber(args.model, args.device, None)
    t0 = time.time()
    text, conf = stt.transcribe(samples, "Portland Tower")
    print(f"{len(samples) / RATE:.1f}s audio, {time.time() - t0:.1f}s on the {stt.device or '-'} ({stt.model_id or 'not loaded'})")
    print(f"conf {conf} ({['nothing intelligible', 'low confidence', 'normal'][conf]}): {text}")
    if conf:
        print("marked:", mark_callsigns(text, sdrmt().voice, None))
    return 0


async def run(args):
    feeder = Feeder(args)
    radio = feeder.radio

    def on_view(v: str):
        i = next((k for k, f in enumerate(FREQS) if f["id"] == v.strip()), None)
        if i is not None and i != radio.sel:
            radio.sel = i
            log.info("screen chose %s", FREQS[i]["name"])

    screen = None if args.print else TowerScreen(args.host, on_view)
    if screen:
        await screen.start()
    radio.want = bool(args.print)
    radio.start()
    http = httpx.AsyncClient()
    feeder.look = Lookup(http)
    tasks = [asyncio.create_task(feeder.poll_aircraft(http)), asyncio.create_task(feeder.look.worker())]
    last_key, last_sent, last_full, gone_since, started = None, 0.0, 0.0, None, time.time()
    try:
        while True:
            await asyncio.sleep(0.25)
            now = time.time()
            if screen:
                on = screen.service is not None
                gone_since = None if on else (gone_since or now)
                radio.want = on or (gone_since is not None and now - gone_since < GIVE_BACK_S and radio.want)
            elif args.listen and now - started > args.listen:
                return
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
                if args.once and now - started < 6:
                    continue
                print("----", time.strftime("%H:%M:%S"))
                print(msg, flush=True)
            last_key, last_sent = key, now
            if full:
                feeder.dirty, last_full = False, now
            if args.once:
                return
    finally:
        radio.want = False
        radio.stop()
        radio.join(timeout=5)
        for t in tasks:
            t.cancel()
        feeder.look.save()
        await http.aclose()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-tower.local")
    ap.add_argument("--print", action="store_true", help="print the lines instead of sending them (holds the dongle)")
    ap.add_argument("--once", action="store_true", help="with --print: one update after 6 s and exit")
    ap.add_argument("--listen", type=float, default=0, help="with --print: stop after this many seconds")
    ap.add_argument("--freq", default="TWR", choices=[f["id"] for f in FREQS], help="frequency for --print")
    ap.add_argument("--gain", type=float, default=GAIN_DB)
    ap.add_argument("--squelch", type=float, default=SQUELCH_DB, help="dB over the noise floor")
    ap.add_argument("--audio-file", help="with --once: transcribe this WAV and print it (no radio)")
    ap.add_argument("--model", help="faster-whisper model (default: large-v3-turbo on the GPU, base.en on the CPU)")
    ap.add_argument("--device", choices=["auto", "cpu"], default="auto")
    args = ap.parse_args()
    setup_logging("tower", console=not args.print or bool(args.listen))
    if args.audio_file:
        sys.exit(transcribe_file(args))
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
