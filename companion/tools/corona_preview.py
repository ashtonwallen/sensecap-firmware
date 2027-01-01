"""Pictures of the Solar Corona firmware (firmware/corona.h) run on the PC with real data.
First, from companion/, one loop:  uv run python -m sensecap.corona --print --cam goes --dump ../logs/corona_goes.txt
Then:  uv run python tools/corona_preview.py OUTDIR [--data FILE] [shot ...]   (no shot: all of them)
The chip's JPEG decoder is stood in for by a stub that reads pictures Pillow has unpacked beforehand."""
import io
import sys
import tempfile
import zlib
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE, LOGS  # noqa: E402

JPEG_STUB = r"""#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
typedef int jpeg_error_t;
enum { JPEG_ERR_OK = 0, JPEG_ERR_FAIL = -1 };
enum jpeg_pixel_format_t { JPEG_PIXEL_FORMAT_CbYCrY };
struct jpeg_dec_config_t { jpeg_pixel_format_t output_type; bool block_enable; };
#define DEFAULT_JPEG_DEC_CONFIG() {JPEG_PIXEL_FORMAT_CbYCrY, false}
typedef void *jpeg_dec_handle_t;
struct jpeg_dec_header_info_t { uint16_t width, height; };
struct jpeg_dec_io_t { uint8_t *inbuf; int inbuf_len, inbuf_remain; uint8_t *outbuf; int out_size; };
inline jpeg_error_t jpeg_dec_open(jpeg_dec_config_t *, jpeg_dec_handle_t *h) { *h = nullptr; return JPEG_ERR_OK; }
inline FILE *jpeg_file = nullptr;
inline jpeg_error_t jpeg_dec_parse_header(jpeg_dec_handle_t, jpeg_dec_io_t *io, jpeg_dec_header_info_t *o) {
  uint32_t a = 1, b = 0;  // adler32, as zlib has it
  for (int i = 0; i < io->inbuf_len; i++) a = (a + io->inbuf[i]) % 65521, b = (b + a) % 65521;
  jpeg_file = fopen((std::string(YCC_DIR) + "/" + std::to_string(b << 16 | a) + ".ycc").c_str(), "rb");
  o->width = o->height = 480;
  return jpeg_file ? JPEG_ERR_OK : JPEG_ERR_FAIL;
}
inline jpeg_error_t jpeg_dec_get_process_count(jpeg_dec_handle_t, int *n) { *n = 30; return JPEG_ERR_OK; }
inline jpeg_error_t jpeg_dec_process(jpeg_dec_handle_t, jpeg_dec_io_t *io) {
  return fread(io->outbuf, 1, 480 * 16 * 2, jpeg_file) == 480 * 16 * 2 ? JPEG_ERR_OK : JPEG_ERR_FAIL;
}
inline jpeg_error_t jpeg_dec_close(jpeg_dec_handle_t) { if (jpeg_file) fclose(jpeg_file); jpeg_file = nullptr; return JPEG_ERR_OK; }
"""

SHOTS = {
    "first": ["run 1500"],
    "loop1": ["run 4000"],
    "loop2": ["run 7000"],
    "loop3": ["run 10500"],
    "newest": ["tap 462 470", "run 600"],
    "scrub": ["tap 200 470", "run 900"],
    "eruption": ["swipe 240 400 240 200", "tap 240 430", "run 900"],  # the eighth row of the list, if it is in the loop
    "corona": ["tap 240 240", "run 4000"],
    "change": ["tap 240 240", "tap 240 240", "run 4000"],
    "menu": ["hold 240 240"],
    "list": ["swipe 240 400 240 200"],
}


def unpack(text: str) -> bytes:
    """pack6 backwards: each character is 48 + 6 bits."""
    v = np.frombuffer(text.encode("ascii"), np.uint8).astype(np.uint32).reshape(-1, 4) - 48
    v = v[:, 0] << 18 | v[:, 1] << 12 | v[:, 2] << 6 | v[:, 3]
    return np.stack([v >> 16, v >> 8 & 255, v & 255], 1).astype(np.uint8).tobytes()


def lay_out(data: Path, work: Path) -> list[str]:
    """Splits a dump into message files and unpacks its JPEGs; returns the script lines that send them."""
    lines, parts = [], {}
    (work / "ycc").mkdir(exist_ok=True)
    for k, msg in enumerate(data.read_text(encoding="ascii").split("\f")):
        p = work / f"m{k}.txt"
        p.write_text(msg, encoding="ascii", newline="\n")
        lines.append(f"msg {p}")
        if msg.startswith("jpg\t"):
            head, body = msg.split("\n", 1)
            f = head.split("\t")
            parts.setdefault(f[2], [int(f[5]), b""])[1] += unpack(body)
    for total, jpg in parts.values():
        jpg = jpg[:total]
        try:
            im = Image.open(io.BytesIO(jpg))
        except OSError:
            continue                       # the firmware's decoder refuses it too
        im.draft("YCbCr", None)
        a = np.asarray(im.convert("YCbCr"))
        out = np.empty((480, 960), np.uint8)
        out[:, 1::2] = a[..., 0]
        out[:, 0::4], out[:, 2::4] = a[:, ::2, 1], a[:, ::2, 2]
        (work / "ycc" / f"{zlib.adler32(jpg)}.ycc").write_bytes(out.tobytes())
    return lines


def compile_it(work: Path) -> Path:
    fw_sim.STUBS["esp_heap_caps.h"] = fw_sim.STUBS["esp_heap_caps.h"] + "inline void heap_caps_free(void *p) { free(p); }\n"
    fw_sim.STUBS["esp_jpeg_common.h"] = "#pragma once\n"
    fw_sim.STUBS["esp_jpeg_dec.h"] = f'#define YCC_DIR "{(work / "ycc").as_posix()}"\n' + JPEG_STUB
    return fw_sim.compile_sim(work, FIRMWARE, "corona.h", "corona", frame_ms=33, report=True)


def main():
    args, data = sys.argv[1:], LOGS / "corona_goes.txt"
    if "--data" in args:
        i = args.index("--data")
        data, args = Path(args[i + 1]), args[:i] + args[i + 2:]
    out = Path(args[0])
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        send = lay_out(data, work)
        cam = int((work / "m0.txt").read_text().split("\nreel\t")[1].split("\t")[1])
        send = ["hold 240 240", f"tap {90 + 150 * cam} 60", "tap 240 477", *send]   # the loop's camera, from the menu
        exe = compile_it(work)
        for name in args[1:] or list(SHOTS) + ["waiting"]:
            steps = ["run 1500"] if name == "waiting" else [*send, "run 300", *SHOTS[name]]
            text = fw_sim.run_script(exe, work, [*steps, f"snap {work / 'p.raw'}", "report"])
            fw_sim.to_png(work / "p.raw", out / f"{name}.png")
            print(name, text.strip()[:100])


if __name__ == "__main__":
    main()
