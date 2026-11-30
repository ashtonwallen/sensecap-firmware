"""Feeds the Live Cams firmware (livecam.yaml): live video from public cameras at 15 frames a second.

Cameras are public YouTube live streams (Monterey Bay Aquarium first). yt-dlp finds the stream's HLS address
(video only, at most 720p) and PyAV decodes it in a thread, keeping FPS frames a second cropped square. They play
out in order on a steady clock a few seconds behind the stream, so the motion stays even. Each is scaled to SIZE
(480 by default; 240 is doubled on the screen), encoded as a baseline JPEG and sent in pieces through the
set_livecam action. At most AHEAD frames are in flight past the one on screen, so frames never pile up.

Run: uv run python -m sensecap.livecam [--host sensecap-livecam.local] [--cam N] [--size 480|240] [--fps F]
     [--quality Q] [--dither] [--seconds S]   (S > 0: stop after S seconds and print the measured frame rate)
"""
from __future__ import annotations

import argparse
import asyncio
import collections
import io
import logging
import threading
import time

from PIL import Image

from .common import setup_logging
from .picrelay import PicScreen, pack6, screen_text

log = logging.getLogger("sensecap.livecam")

# (name on screen, YouTube video id of the live stream, credit)
CAMS = [
    ("JELLY CAM", "eQ_foBERmzA", "MONTEREY BAY AQUARIUM"),
    ("MOON JELLIES", "zL68biE6wAs", "MONTEREY BAY AQUARIUM"),
    ("KELP FOREST", "w3LjpFhySTg", "MONTEREY BAY AQUARIUM"),
]
CHUNK = 24000            # payload characters per message (18,000 bytes), as picrelay
FPS = 15                # frames a second played out: a divisor of the stream's 30, so every second frame
DELAY = 6.0             # seconds behind the stream, to ride out its segments
AHEAD = 2               # frames in flight past the one on screen (they wait in the TCP buffer while one decodes)
ACK_WAIT = 1.0           # seconds to wait for the screen before sending the next frame anyway


def stream_url(video_id: str) -> str:
    import yt_dlp
    opts = {"quiet": True, "no_warnings": True, "format": "bestvideo[height<=720]/best[height<=720]",
            "js_runtimes": {"node": {}}}
    with yt_dlp.YoutubeDL(opts) as y:
        info = y.extract_info(f"https://www.youtube.com/watch?v={video_id}", download=False)
    return info["url"]


class Grabber(threading.Thread):
    """Decodes a live stream and plays it out on a steady clock.

    HLS delivers video in segments of a few seconds, decoded in bursts; played as they come, the screen would get
    a burst and then nothing. So decoded frames (FPS of them a second, already cropped square at 480)
    go into a buffer stamped with their stream time, and take() hands out the newest one due on a clock that runs
    DELAY seconds behind the first frame. The stream is reopened (with a fresh address) when it drops."""

    def __init__(self, video_id: str, fps: float = FPS):
        super().__init__(daemon=True)
        self.video_id = video_id
        self.fps = fps
        self.frames: collections.deque[tuple[float, Image.Image]] = collections.deque(maxlen=int(fps * 30))
        self.offset: float | None = None      # wall time minus stream time
        self.skipped = 0                       # frames dropped because the screen fell behind
        self.lock = threading.Lock()
        self.stop = False

    def run(self):
        import av
        while not self.stop:
            try:
                url = stream_url(self.video_id)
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
            except Exception as exc:
                log.info("stream dropped (%s): %s", self.video_id, exc)
            with self.lock:
                self.frames.clear()
                self.offset = None
            time.sleep(5)

    def take(self) -> Image.Image | None:
        """The next frame in order once it is due, or None when none is due yet. Frames more than half a second
        overdue are skipped, so a screen that cannot keep up drops frames instead of drifting behind."""
        now = time.time()
        with self.lock:
            if not self.frames:
                return None
            if self.offset is None:
                self.offset = now - self.frames[0][0] + DELAY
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


def frame_messages(seq: int, jpeg: bytes) -> list[str]:
    text = pack6(jpeg)
    step = CHUNK // 4 * 4
    return [f"f\t{seq}\t{off // 4 * 3}\t{len(jpeg)}\n" + text[off:off + step] for off in range(0, len(text), step)]


class Acks:
    def __init__(self):
        self.seq = 0
        self.report = ""
        self.event = asyncio.Event()

    def on_view(self, s: str):
        self.report = s
        for p in s.split():
            if p.startswith("s") and p[1:].isdigit():
                self.seq = int(p[1:])
        self.event.set()

    def field(self, key: str) -> int:
        for p in self.report.split():
            if p.startswith(key) and p[1:].isdigit():
                return int(p[1:])
        return 0


async def run(args):
    name, vid, credit = CAMS[args.cam]
    grab = Grabber(vid, args.fps)
    grab.start()
    acks = Acks()
    screen = PicScreen(args.host, "livecam", acks.on_view)
    await screen.start()
    await screen.connected.wait()
    await screen.send(f"c\t{screen_text(name + '  ' + credit, 38)}")
    await screen.send(f"o\t{1 if args.dither else 0}")
    seq, sent, bytes_sent, t0, last_log, last_count = 0, 0, 0, time.time(), time.time(), -1
    t_send = t_wait = 0.0
    while True:
        img = grab.take()
        if img is None or not screen.service:
            await asyncio.sleep(0.005)
            continue
        if sent == 0:
            t0 = last_log = time.time()     # measure from the first frame
        jpeg = await asyncio.to_thread(encode, img, args.size, args.quality)
        seq += 1
        acks.event.clear()
        ok = True
        ts = time.time()
        for m in frame_messages(seq, jpeg):
            ok = ok and await screen.send(m)
        t_send += time.time() - ts
        tw = time.time()
        sent, bytes_sent = sent + 1, bytes_sent + len(jpeg)
        # wait until the screen shows the frame before this one (or give up after ACK_WAIT)
        deadline = time.time() + ACK_WAIT
        while acks.seq < seq - AHEAD and time.time() < deadline:
            try:
                await asyncio.wait_for(acks.event.wait(), deadline - time.time())
            except asyncio.TimeoutError:
                break
            acks.event.clear()
        t_wait += time.time() - tw
        now = time.time()
        if now - last_log >= 60:
            el = now - t0
            log.info("%s: %d frames in %.0f s = %.1f fps, %.1f KB each, screen decode %d ms, push %d ms, shown %d",
                     name, sent, el, sent / el, bytes_sent / max(1, sent) / 1024, acks.field("d"), acks.field("p"),
                     acks.field("n"))
            log.info("  per frame: send %.0f ms, wait for screen %.0f ms; skipped %d; screen '%s'",
                     t_send / sent * 1000, t_wait / sent * 1000, grab.skipped, acks.report)
            last_log = now
        if args.seconds and now - t0 >= args.seconds:
            el = now - t0
            print(f"RESULT size={args.size} q={args.quality} fps={args.fps} dither={args.dither}: {sent / el:.2f} fps sent, "
                  f"{bytes_sent / max(1, sent) / 1024:.1f} KB/frame, screen decode {acks.field('d')} ms, "
                  f"push {acks.field('p')} ms, report '{acks.report}'")
            grab.stop = True
            return


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-livecam.local")
    ap.add_argument("--cam", type=int, default=0)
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
