"""Pictures of the Storm Satellite firmware (firmware/stormsat.h) run on the PC with real loops.
First, from companion/:  uv run python -m sensecap.stormsat --dump ../logs/stormsat/dump-e1 --place e1 --count 40
Then:  uv run python tools/stormsat_preview.py DUMPDIR OUTDIR [shot ...]   (no shot: all of them)

The board decodes JPEG with Espressif's library, which doesn't run here: PIL decodes every half picture beforehand, and
a stand-in esp_jpeg_dec.h finds the result by the JPEG's checksum."""
import struct
import sys
import tempfile
import zlib
from io import BytesIO
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
import numpy as np  # noqa: E402
from PIL import Image  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

DECODER = r"""#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#define JPEG_ERR_OK 0
typedef int jpeg_error_t;
struct jpeg_dec_config_t { bool block_enable; };
#define DEFAULT_JPEG_DEC_CONFIG() jpeg_dec_config_t{}
struct jpeg_dec_io_t { uint8_t *inbuf; int inbuf_len, inbuf_remain; uint8_t *outbuf; int out_size; };
struct jpeg_dec_header_info_t { uint16_t width, height; };
struct FakeDec { std::vector<uint8_t> *im; int row; };
typedef FakeDec *jpeg_dec_handle_t;
inline int jpeg_dec_open(jpeg_dec_config_t *, jpeg_dec_handle_t *h) { *h = new FakeDec{}; return 0; }
inline uint32_t fake_crc(const uint8_t *p, int n) {
  uint32_t c = ~0u;
  for (int i = 0; i < n; i++) { c ^= p[i]; for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); }
  return ~c;
}
inline int jpeg_dec_parse_header(jpeg_dec_handle_t h, jpeg_dec_io_t *io, jpeg_dec_header_info_t *info) {
  static std::map<uint32_t, std::vector<uint8_t>> all;
  const uint32_t c = fake_crc(io->inbuf, io->inbuf_len);
  auto &im = all[c];
  if (im.empty()) {
    FILE *f = fopen((std::string(getenv("STORMSAT_HALVES")) + "/" + std::to_string(c)).c_str(), "rb");
    if (!f) return -1;
    im.resize(480 * 240 * 3);
    fread(im.data(), 1, im.size(), f), fclose(f);
  }
  h->im = &im, h->row = 0, info->width = 480, info->height = 240;
  return 0;
}
inline int jpeg_dec_process(jpeg_dec_handle_t h, jpeg_dec_io_t *io) {
  memcpy(io->outbuf, h->im->data() + h->row * 1440, 16 * 1440);
  h->row += 16;
  return 0;
}
"""
ALL = "ALL"          # every message of the dump
FIRST = "FIRST"      # only the newest picture
SHOTS = {
    "waiting": ["run 1000"],
    "first": [FIRST, "run 900"],
    "rest": [ALL, "run 700"],
    "run": [ALL, "run 2600"],
    "dissolve": [ALL, "run 1620"],
    "facts": [ALL, "run 700", "tap 240 240", "run 400"],
    "drag": [ALL, "run 700", "drag 200 450"],
    "menu": [ALL, "run 700", "hold 240 200"],
    "settings": [ALL, "run 700", "hold 240 200", "tap 360 30"],
    "loading": [ALL, "run 700", "swipe 400 200 100 200", "run 300"],
    "bright": [ALL, "run 700", "hold 240 200", "tap 360 30", "tap 400 350", "hold 240 200", "run 300"],
}


def unpack6(text: str) -> bytes:
    a = np.frombuffer(text.encode(), np.uint8).astype(np.uint32) - 48
    v = a[0::4] << 18 | a[1::4] << 12 | a[2::4] << 6 | a[3::4]
    return np.stack([v >> 16, v >> 8, v], -1).astype(np.uint8).tobytes()


def halves(messages: list[Path], out: Path) -> tuple[int, int]:
    """Decodes every half picture to OUT; returns how many pictures, and how many messages the first takes."""
    out.mkdir(exist_ok=True)
    data, n, first = b"", 0, 0
    for i, p in enumerate(messages):
        head, _, body = p.read_text(encoding="utf-8").partition("\n")
        f = head.split("\t")
        if f[0] != "D" or f[2] != "f":
            continue
        data = (b"" if f[4] == "0" else data) + unpack6(body)
        if len(data) < int(f[5]):
            continue
        n, first = n + 1, first or i + 1
        a, b = struct.unpack("<HH", data[:4])
        for j in (data[4:4 + a], data[4 + a:4 + a + b]):
            (out / str(zlib.crc32(j))).write_bytes(Image.open(BytesIO(j)).convert("RGB").tobytes())
    return n, first


def main():
    import os
    dump, out = Path(sys.argv[1]), Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        msgs = sorted(dump.glob("*.txt"))
        n, first = halves(msgs, work / "halves")
        loop = next(m for m in msgs if m.read_text(encoding="utf-8").startswith("L")).read_text(encoding="utf-8").split("\t")
        os.environ["STORMSAT_HALVES"] = str(work / "halves")
        fw_sim.STUBS["esp_jpeg_dec.h"] = DECODER
        fw_sim.MAIN = fw_sim.MAIN.replace('else if (cmd == "snap")', 'else if (cmd == "drag") {\n'
                                          "      int x, y; sc >> x >> y; px::touch_down(x, y); run(200);\n"
                                          '    } else if (cmd == "want") {\n'
                                          "      sc >> stormsat::want_view >> stormsat::want_band >> stormsat::want_len;\n"
                                          '    } else if (cmd == "snap")')
        exe = fw_sim.compile_sim(work, FIRMWARE, "stormsat.h", "stormsat", frame_ms=20, report=True)
        for name in sys.argv[3:] or SHOTS:
            steps = []
            for s in SHOTS[name]:
                steps += [f"msg {m}" for m in (msgs if s == ALL else msgs[:first])] if s in (ALL, FIRST) else [s]
            text = fw_sim.run_script(exe, work, ["want " + " ".join(loop[2:5]), "run 200", *steps, f"snap {work / 'p.raw'}", "report"])
            fw_sim.to_png(work / "p.raw", out / f"{name}.png")
            print(name, n, text.strip())


if __name__ == "__main__":
    main()
