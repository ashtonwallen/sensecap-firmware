"""Pictures of the Galaxy Collisions firmware (firmware/galaxies.h) run on the PC.
  uv run python tools/galaxies_preview.py OUTDIR [shot ...]      (no shot: all of them)
      a shot can also be PAIR@PART, such as 3@0.5: the fourth pair, half way through its run; @1 is today, @photo the photograph

The board decodes JPEG with Espressif's library, which doesn't run here: PIL decodes the photographs beforehand, and a
stand-in esp_jpeg_dec.h finds the result by the JPEG's checksum."""
import io
import os
import sys
import tempfile
import zlib
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402

DECODER = r"""#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#define JPEG_ERR_OK 0
struct jpeg_dec_config_t { bool block_enable; };
#define DEFAULT_JPEG_DEC_CONFIG() jpeg_dec_config_t{}
struct jpeg_dec_io_t { uint8_t *inbuf; int inbuf_len, inbuf_remain; uint8_t *outbuf; int out_size; };
struct jpeg_dec_header_info_t { uint16_t width, height; };
struct FakeDec { std::vector<uint8_t> im; int w, h, row; };
typedef FakeDec *jpeg_dec_handle_t;
inline int jpeg_dec_open(jpeg_dec_config_t *, jpeg_dec_handle_t *h) { *h = new FakeDec{}; return 0; }
inline int jpeg_dec_close(jpeg_dec_handle_t h) { delete h; return 0; }
inline int jpeg_dec_parse_header(jpeg_dec_handle_t h, jpeg_dec_io_t *io, jpeg_dec_header_info_t *info) {
  uint32_t c = ~0u;
  for (int i = 0; i < io->inbuf_len; i++) { c ^= io->inbuf[i]; for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); }
  FILE *f = fopen((std::string(getenv("GALAXIES_JPEGS")) + "/" + std::to_string(~c)).c_str(), "rb");
  if (!f) return -1;
  int32_t n[2];
  fread(n, 4, 2, f);
  h->w = n[0], h->h = n[1], h->row = 0, h->im.resize((size_t) n[0] * n[1] * 3);
  fread(h->im.data(), 1, h->im.size(), f), fclose(f);
  info->width = h->w, info->height = h->h;
  return 0;
}
inline int jpeg_dec_get_outbuf_len(jpeg_dec_handle_t h, int *n) { *n = h->w * 16 * 3; return 0; }
inline int jpeg_dec_process(jpeg_dec_handle_t h, jpeg_dec_io_t *io) {
  const size_t at = (size_t) h->row * h->w * 3, n = std::min((size_t) h->w * 48, h->im.size() - at);
  memcpy(io->outbuf, h->im.data() + at, n);
  h->row += 16;
  return 0;
}
"""
# On top of fw_sim's commands: a slow drag, which turns the model; straight to a pair and a part of its run; the stars.
EXTRA = r"""    } else if (cmd == "drag") {
      int x0, y0, x1, y1; sc >> x0 >> y0 >> x1 >> y1;
      px::touch_down(x0, y0); px::touch_move(x0 + (x1 > x0 ? 16 : -16), y0); run(320);
      for (int i = 1; i <= 10; i++) { px::touch_move(x0 + (x1 - x0) * i / 10, y0 + (y1 - y0) * i / 10); run(40); }
      px::touch_up(); run(80);
    } else if (cmd == "pair") {
      int k; sc >> k; galaxies::choose(k); run(40);
    } else if (cmd == "until") {
      double part; sc >> part;
      const auto &p = galaxies::PAIRS[galaxies::want];
      for (int i = 0; i < 20000 && (galaxies::stage != galaxies::RUN && galaxies::stage != galaxies::TODAY); i++) run(40);
      for (int i = 0; i < 20000 && galaxies::stage == galaxies::RUN && (part >= 1 || galaxies::step < p.start + part * (p.steps - p.start)); i++) run(40);
    } else if (cmd == "stars") {
      std::string p; sc >> p;
      FILE *o = fopen(p.c_str(), "wb"); fwrite(galaxies::stars, sizeof(galaxies::Star), galaxies::NSTAR, o); fclose(o);
      printf("first %%d\n", galaxies::first_n);
    } else if (cmd == "nophoto") {
      galaxies::photo_bad = true;
    } else if (cmd == "snap") {"""
SHOTS = {
    "start": ["pair 0", "until 0", "run 1200"],
    "turned": ["pair 0", "until 0.7", "drag 150 240 300 180"],
    "fade": ["pair 0", "until 1", "run 3600"],
    "photo": ["pair 0", "until 1", "run 6000"],
    "next": ["pair 0", "until 1", "run 33700"],
    "menu": ["run 3000", "hold 240 240"],
    "menu2": ["run 3000", "hold 240 240", "swipe 400 240 100 240"],
}


class Sim:
    """The firmware compiled for this PC in the folder `work`."""

    def __init__(self, work: Path):
        from PIL import Image
        self.work = work
        main, stubs, here = fw_sim.MAIN, dict(fw_sim.STUBS), os.getcwd()
        fw_sim.MAIN = main.replace('    } else if (cmd == "snap") {', EXTRA, 1)
        fw_sim.STUBS["esp_jpeg_dec.h"] = DECODER
        fw_sim.STUBS["esp_heap_caps.h"] += ("inline void *heap_caps_aligned_alloc(size_t, size_t n, int) { return calloc(1, n); }\n"
                                            "inline void heap_caps_free(void *p) { free(p); }\n")
        os.chdir(FIRMWARE)               # where the assembler looks for galaxies/galaxies.bin
        try:
            self.exe = fw_sim.compile_sim(work, FIRMWARE, "galaxies.h", "galaxies", frame_ms=40, report=True)
        finally:
            os.chdir(here)
            fw_sim.MAIN = main
            fw_sim.STUBS.clear(), fw_sim.STUBS.update(stubs)
        folder = work / "jpegs"
        folder.mkdir(exist_ok=True)
        os.environ["GALAXIES_JPEGS"] = str(folder)
        blob, at = (FIRMWARE / "galaxies" / "galaxies.bin").read_bytes(), 0
        for start, length in photos():
            data = blob[start:start + length]
            im = np.asarray(Image.open(io.BytesIO(data)).convert("RGB"))
            (folder / str(zlib.crc32(data))).write_bytes(np.array([im.shape[1], im.shape[0]], "<i4").tobytes() + im.tobytes())

    def run(self, steps: list[str]) -> list[str]:
        return fw_sim.run_script(self.exe, self.work, steps).splitlines()

    def snap(self, steps: list[str], png: Path) -> str:
        said = self.run([*steps, f"snap {(self.work / 'p.raw').as_posix()}", "report"])
        fw_sim.to_png(self.work / "p.raw", png)
        return said[-1]


def photos() -> list[tuple[int, int]]:
    """Where each photograph is in galaxies.bin, from the header's table."""
    text = (FIRMWARE / "galaxies_data.h").read_text(encoding="utf-8")
    rows = [ln for ln in text.splitlines() if ln.startswith('    {"')]
    return [tuple(int(v) for v in ln.split('", ')[-1].split(", ")[6:8]) for ln in rows]


def steps_of(shot: str) -> list[str]:
    if shot in SHOTS:
        return SHOTS[shot]
    pair, _, part = shot.partition("@")
    return [f"pair {pair}", "until 1", "run 6000"] if part == "photo" else [f"pair {pair}", f"until {part}", "run 400"]


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        sim = Sim(Path(tmp))
        for shot in sys.argv[2:] or SHOTS:
            print(shot, sim.snap(steps_of(shot), out / f"{shot.replace('@', '_')}.png"))


if __name__ == "__main__":
    main()
