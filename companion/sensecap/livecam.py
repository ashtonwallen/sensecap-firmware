"""Feeds the Live Cams firmware (livecam.yaml): live video from public cameras at 15 frames a second.

Cameras are public YouTube live streams in groups (aquariums, bird feeders, waterholes, volcanoes, space, Maine,
places). The screen picks the camera (tap, swipe or the picker) and reports it on its View text sensor ("v<index>");
this follows it. yt-dlp finds the stream's HLS address (video only, at most 720p) and PyAV decodes it in a thread,
keeping FPS frames a second cropped square. They play out in order on a steady clock a few seconds behind the
stream, so the motion stays even. Each is scaled to SIZE (480 by default; 240 is doubled on the screen), encoded as
a baseline JPEG and sent in pieces through the set_livecam action, tagged with the camera's number so the screen can
drop pictures still in flight from the camera before. At most AHEAD frames are in flight past the one on screen.

Run: uv run python -m sensecap.livecam [--host sensecap-livecam.local] [--size 480|240] [--fps F] [--quality Q]
     [--dither] [--seconds S]   (S > 0: stop after S seconds and print the measured frame rate)
"""
from __future__ import annotations

import argparse
import asyncio
import collections
import io
import logging
import threading
import time
from typing import NamedTuple

from PIL import Image

from .common import setup_logging
from .picrelay import PicScreen, pack6, screen_text

log = logging.getLogger("sensecap.livecam")


class Cam(NamedTuple):
    group: str
    name: str
    video: str     # YouTube video id of the live stream
    credit: str


MBA, EXPLORE, CORNELL, NAMIBIA, AFAR, BML = (
    "MONTEREY BAY AQUARIUM", "EXPLORE.ORG", "CORNELL LAB", "NAMIBIACAM", "AFAR TV", "BOSTON AND MAINE LIVE")
CAMS = [
    Cam("SEA", "JELLIES", "eQ_foBERmzA", MBA),
    Cam("SEA", "MOON JELLIES", "zL68biE6wAs", MBA),
    Cam("SEA", "KELP FOREST", "w3LjpFhySTg", MBA),
    Cam("SEA", "OPEN SEA", "n_GpVsz4nHU", MBA),
    Cam("SEA", "SHARKS", "tEtg5Kg3voQ", MBA),
    Cam("SEA", "SEA OTTERS", "abbR-Ttd-cA", MBA),
    Cam("SEA", "TROPICAL REEF", "DHUnz4dyb54", EXPLORE),
    Cam("SEA", "SAND TIGER SHARKS", "E1zLXKr44Ec", "AQUA WORLD OARAI"),
    Cam("BIRDS", "SAPSUCKER WOODS", "x10vL6_47Dw", CORNELL),
    Cam("BIRDS", "ONTARIO FEEDER", "wTVDrtShk7Y", CORNELL),
    Cam("BIRDS", "HUMMINGBIRDS", "0xFARCdZ3vA", CORNELL),
    Cam("BIRDS", "PANAMA FRUIT FEEDER", "WtoxxHADnGk", CORNELL),
    Cam("BIRDS", "ROYAL ALBATROSS", "Mm_zVDDUeNA", CORNELL),
    Cam("BIRDS", "PENGUINS", "QWGYS9IOqYc", MBA),
    Cam("WILD", "ETOSHA WATERHOLE", "AeMUdOPFcXI", NAMIBIA),
    Cam("WILD", "NAMIB DESERT", "ydYDqZQpim8", NAMIBIA),
    Cam("WILD", "KALAHARI", "ME0dPuBtzug", NAMIBIA),
    Cam("WILD", "TEMBE ELEPHANTS", "0P_LBKqVbfs", EXPLORE),
    Cam("WILD", "WOLVES", "5e4lsEe4Vew", EXPLORE),
    Cam("WILD", "ELK REFUGE", "_2rvoH5oDcg", "SEEJH"),
    Cam("WILD", "MANATEES", "Fz6sl9YJZE0", EXPLORE),
    Cam("VOLCANOES", "KILAUEA WEST", "HggWKlZv9yk", "USGS"),
    Cam("VOLCANOES", "KILAUEA SOUTH", "gXKuUyKt8mc", "USGS"),
    Cam("VOLCANOES", "ICELAND", "NHWYF3BfBkA", AFAR),
    Cam("VOLCANOES", "ETNA", "l7dshNvAvpw", AFAR),
    Cam("VOLCANOES", "FUEGO", "cNW2nytVkfs", AFAR),
    Cam("SPACE", "ISS", "ROboUHfPUrU", "NASA"),
    Cam("SPACE", "EARTH IN 4K", "fO9e9jnhYK8", "SEN"),
    Cam("SPACE", "STARBASE", "WLyUCY2lh0M", "LABPADRE"),
    Cam("SPACE", "CAPE CANAVERAL", "XTNRGKHiZNg", "LABPADRE"),
    Cam("MAINE", "PORTLAND HEAD LIGHT", "rArvNLNmhOo", "CAPE ELIZABETH"),
    Cam("MAINE", "MONUMENT SQUARE", "NxuzhLeRuyQ", "PORTLAND DOWNTOWN"),
    Cam("MAINE", "BAR HARBOR", "qgQZF8leh0U", BML),
    Cam("MAINE", "CAPE PORPOISE", "xROnFN6dIZQ", BML),
    Cam("MAINE", "OGUNQUIT", "RLIRtD89O7g", "MARGINAL WAY"),
    Cam("MAINE", "MT KATAHDIN", "HbM0rE2KGJs", BML),
    Cam("MAINE", "MONSON", "Vz3pCfSinek", BML),
    Cam("MAINE", "BROWNVILLE DEER", "DZATg9PUOHk", "DEER PANTRY CAM"),
    Cam("PLACES", "SHIBUYA CROSSING", "5B4LmH4JbnY", "ANN"),
    Cam("PLACES", "HANEDA AIRPORT", "Pmdk2kHf-l8", "ANN"),
    Cam("PLACES", "NIAGARA FALLS", "qx7gry390YA", "EARTHCAM"),
    Cam("PLACES", "ILULISSAT ICEBERGS", "VVa_nZtUofE", AFAR),
    Cam("PLACES", "JACKSON TOWN SQUARE", "1EiC9bvVGnk", "SEEJH"),
    Cam("PLACES", "CRESSON PA TRAINS", "KHNgcx8AMQ0", "VIRTUAL RAILFAN"),
]
CHUNK = 24000            # payload characters per message (18,000 bytes), as picrelay
FPS = 15                # frames a second played out: a divisor of the stream's 30, so every second frame
DELAY = 6.0             # seconds behind the stream, to ride out its segments
AHEAD = 2               # frames in flight past the one on screen (they wait in the TCP buffer while one decodes)
ACK_WAIT = 1.0           # seconds to wait for the screen before sending the next frame anyway


_urls: dict[str, tuple[float, str]] = {}   # video id -> (time looked up, HLS address)
URL_KEEP = 3600                             # YouTube's addresses last about six hours


def stream_url(video_id: str, fresh: bool = False) -> str:
    hit = _urls.get(video_id)
    if hit and not fresh and time.time() - hit[0] < URL_KEEP:
        return hit[1]
    import yt_dlp
    opts = {"quiet": True, "no_warnings": True, "format": "bestvideo[height<=720]/best[height<=720]",
            "js_runtimes": {"node": {}}}
    with yt_dlp.YoutubeDL(opts) as y:
        info = y.extract_info(f"https://www.youtube.com/watch?v={video_id}", download=False)
    _urls[video_id] = (time.time(), info["url"])
    return info["url"]


class Grabber(threading.Thread):
    """Decodes a live stream and plays it out on a steady clock.

    HLS delivers video in segments of a few seconds, decoded in bursts; played as they come, the screen would get
    a burst and then nothing. So decoded frames (FPS of them a second, already cropped square at 480) go into a
    buffer stamped with their stream time, and take() hands them out in order on a clock that runs about DELAY
    seconds behind the newest. The stream is reopened (with a fresh address) when it drops; `failed` counts tries
    in a row that gave no picture, so the screen can say the camera is offline."""

    def __init__(self, video_id: str, fps: float = FPS):
        super().__init__(daemon=True)
        self.video_id = video_id
        self.fps = fps
        self.frames: collections.deque[tuple[float, Image.Image]] = collections.deque(maxlen=int(fps * 30))
        self.offset: float | None = None      # wall time minus stream time
        self.lock = threading.Lock()
        self.stop = False
        self.skipped = 0                       # frames dropped because the screen fell behind
        self.failed = 0
        self.first_at: float | None = None     # wall time the first frame arrived

    def run(self):
        import av
        while not self.stop:
            try:
                url = stream_url(self.video_id, fresh=self.failed > 0)
                if self.stop:
                    return
                with av.open(url, options={"rw_timeout": "15000000"}) as c:
                    st = c.streams.video[0]
                    st.thread_type = "AUTO"
                    log.info("stream open: %s %dx%d", self.video_id, st.codec_context.width, st.codec_context.height)
                    kept = -1e9
                    for fr in c.decode(st):
                        if self.stop:
                            return
                        if fr.pts is None:
                            continue
                        t = float(fr.pts * st.time_base)
                        if t < kept - 1:                       # the stream restarted its clock
                            with self.lock:
                                self.frames.clear()
                                self.offset = None
                            kept = -1e9
                        if t - kept < 0.9 / self.fps:
                            continue
                        kept = t
                        img = square(fr.to_image(), 480)
                        with self.lock:
                            self.frames.append((t, img))
                            if self.first_at is None:
                                self.first_at = time.time()
                        self.failed = 0
            except Exception as exc:
                log.info("stream dropped (%s): %s", self.video_id, str(exc)[:200])
            self.failed += 1
            with self.lock:
                self.frames.clear()
                self.offset = None
                self.first_at = None
            for _ in range(10):
                if self.stop:
                    return
                time.sleep(0.5)

    def take(self) -> Image.Image | None:
        """The next frame in order once it is due, or None when none is due yet. Frames more than half a second
        overdue are skipped, so a screen that cannot keep up drops frames instead of drifting behind."""
        now = time.time()
        with self.lock:
            if not self.frames:
                return None
            if self.offset is None:
                # a stream opens with a few segments already there, decoded in a rush: start once they cover
                # DELAY, or after two seconds with however much came
                have = self.frames[-1][0] - self.frames[0][0]
                if have < DELAY and now - (self.first_at or now) < 2:
                    return None
                self.offset = now - (self.frames[-1][0] - DELAY)   # play DELAY behind the newest frame
            play = now - self.offset
            if self.frames[-1][0] < play - 3:          # fallen behind live (the stream stalled): catch up
                self.offset = now - self.frames[-1][0] + DELAY / 2
                play = now - self.offset
            while len(self.frames) > 1 and self.frames[1][0] <= play - 0.5:
                self.frames.popleft()
                self.skipped += 1
            if self.frames and self.frames[0][0] <= play:
                return self.frames.popleft()[1]
            return None


def square(img: Image.Image, size: int) -> Image.Image:
    w, h = img.size
    s = min(w, h)
    return img.crop(((w - s) // 2, (h - s) // 2, (w + s) // 2, (h + s) // 2)).resize((size, size), Image.BILINEAR)


def encode(img: Image.Image, size: int, quality: int) -> bytes:
    if img.size != (size, size):
        img = img.resize((size, size), Image.BILINEAR)
    b = io.BytesIO()
    img.save(b, "JPEG", quality=quality, progressive=False, optimize=False, subsampling=2)
    return b.getvalue()


def frame_messages(seq: int, jpeg: bytes, cam: int = 0) -> list[str]:
    text = pack6(jpeg)
    step = CHUNK // 4 * 4
    return [f"f\t{seq}\t{off // 4 * 3}\t{len(jpeg)}\t{cam}\n" + text[off:off + step]
            for off in range(0, len(text), step)]


def list_message() -> str:
    return "l\t" + "\t".join(f"{c.group}|{c.name}" for c in CAMS)


def caption(cam: Cam) -> str:
    return "c\t" + screen_text(f"{cam.name}  {cam.credit}", 38)


class Acks:
    """The screen's View report: the camera it wants and the frame it shows."""

    def __init__(self):
        self.seq = 0
        self.cam: int | None = None
        self.report = ""
        self.event = asyncio.Event()

    def on_view(self, s: str):
        self.report = s
        for p in s.split():
            if p.startswith("s") and p[1:].isdigit():
                self.seq = int(p[1:])
            elif p.startswith("v") and p[1:].isdigit():
                self.cam = int(p[1:])
        self.event.set()

    def field(self, key: str) -> int:
        for p in self.report.split():
            if p.startswith(key) and p[1:].isdigit():
                return int(p[1:])
        return 0


async def run(args):
    acks = Acks()
    screen = PicScreen(args.host, "livecam", acks.on_view)
    await screen.start()
    grab: Grabber | None = None
    cam = -1
    synced = False          # list, caption and options sent since the screen (re)connected
    status = None
    seq, sent, bytes_sent, t0, last_log = 0, 0, 0, time.time(), time.time()
    t_send = t_wait = 0.0
    while True:
        if not screen.connected.is_set() or not screen.service:
            synced = False
            await asyncio.sleep(0.2)
            continue
        if not synced:
            await screen.send(list_message())
            await screen.send(f"o\t{1 if args.dither else 0}")
            synced, status = True, None
            if cam >= 0:
                await screen.send(caption(CAMS[cam]))
            for _ in range(100):                # the screen's report says which camera it shows
                if acks.cam is not None:
                    break
                await asyncio.sleep(0.03)
        want = acks.cam if acks.cam is not None and 0 <= acks.cam < len(CAMS) else 0
        if want != cam:
            if grab:
                grab.stop = True
            cam = want
            log.info("camera %d: %s (%s)", cam, CAMS[cam].name, CAMS[cam].video)
            grab = Grabber(CAMS[cam].video, args.fps)
            grab.start()
            status = None
            await screen.send(caption(CAMS[cam]))
        assert grab is not None
        new_status = "OFFLINE" if grab.failed >= 2 else ""
        if new_status != status:
            status = new_status
            await screen.send(f"s\t{status}")
        img = grab.take()
        if img is None:
            await asyncio.sleep(0.005)
            continue
        if sent == 0:
            t0 = last_log = time.time()     # measure from the first frame
        jpeg = await asyncio.to_thread(encode, img, args.size, args.quality)
        seq += 1
        acks.event.clear()
        ts = time.time()
        for m in frame_messages(seq, jpeg, cam):
            if not await screen.send(m):
                break
        t_send += time.time() - ts
        tw = time.time()
        sent, bytes_sent = sent + 1, bytes_sent + len(jpeg)
        # wait until the screen shows the frame AHEAD before this one (or give up after ACK_WAIT)
        deadline = time.time() + ACK_WAIT
        while acks.seq < seq - AHEAD and time.time() < deadline and acks.cam == cam:
            try:
                await asyncio.wait_for(acks.event.wait(), deadline - time.time())
            except asyncio.TimeoutError:
                break
            acks.event.clear()
        t_wait += time.time() - tw
        now = time.time()
        if now - last_log >= 300:
            el = now - t0
            log.info("%s: %d frames in %.0f s = %.1f fps, %.1f KB each; send %.0f ms, wait %.0f ms; skipped %d; "
                     "screen '%s'", CAMS[cam].name, sent, el, sent / el, bytes_sent / max(1, sent) / 1024,
                     t_send / sent * 1000, t_wait / sent * 1000, grab.skipped, acks.report)
            last_log = now
        if args.seconds and now - t0 >= args.seconds:
            el = now - t0
            print(f"RESULT size={args.size} q={args.quality} fps={args.fps} dither={args.dither}: "
                  f"{sent / el:.2f} fps sent, {bytes_sent / max(1, sent) / 1024:.1f} KB/frame, "
                  f"screen decode {acks.field('d')} ms, push {acks.field('p')} ms, report '{acks.report}'")
            grab.stop = True
            return


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-livecam.local")
    ap.add_argument("--size", type=int, default=480)
    ap.add_argument("--fps", type=float, default=FPS)
    ap.add_argument("--dither", action="store_true")
    ap.add_argument("--quality", type=int, default=60)
    ap.add_argument("--seconds", type=float, default=0)
    args = ap.parse_args()
    setup_logging("livecam", console=True)
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
