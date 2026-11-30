// Live Cams: live video from public cameras, as a stream of small JPEG frames from the PC.
// The PC (companion/sensecap/livecam.py) pulls the camera's live stream, crops it square and sends one JPEG at a
// time; this side decodes it with the TJpgDec decoder in the ESP32-S3's ROM straight into a full-screen buffer
// (scaled up 2x or 3x when the PC sends a smaller frame) and pushes it to the panel. The PC sends the next frame
// once the View text sensor says this one is on screen, so frames never queue up.
// Messages to the set_livecam action:
//   "f<TAB>seq<TAB>offset<TAB>total\n<payload>"   a piece of frame `seq`, bytes packed 3 to 4 characters (+48)
//   "c<TAB>text"                                  caption line along the bottom ("" for none)
// View text sensor: "s<seq on screen> n<frames shown> d<decode ms> p<push ms> b<bad frames>".
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "esp32s3/rom/tjpgd.h"

namespace live {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "livecam.h must be included before pixels.h");
static const uint32_t MAX_FRAME = 200000;

inline uint8_t *rx = nullptr;
inline uint32_t rx_seq = 0, rx_total = 0, rx_got = 0;
inline uint32_t shown_seq = 0, shown = 0, bad = 0, decode_ms = 0, push_ms = 0;
inline int last_w = 0, last_h = 0;
inline std::string caption;
inline uint8_t work[3600] __attribute__((aligned(4)));  // TJpgDec workspace

struct Src {
  const uint8_t *p;
  uint32_t n, pos;
  int ox, oy, k;
};
static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

inline UINT jpeg_in(JDEC *jd, BYTE *buf, UINT len) {
  Src *s = (Src *) jd->device;
  uint32_t r = std::min<uint32_t>(len, s->n - s->pos);
  if (buf) memcpy(buf, s->p + s->pos, r);
  s->pos += r;
  return r;
}

// Writes each decoded pixel as a k x k block, dithered to RGB565, already in the panel's byte order.
inline UINT jpeg_out(JDEC *jd, void *bitmap, JRECT *rect) {
  Src *s = (Src *) jd->device;
  const uint8_t *c = (const uint8_t *) bitmap;
  const int k = s->k;
  if (k == 2 && s->ox >= 0 && s->oy >= 0 && s->ox + 2 * (rect->right + 1) <= px::W &&
      s->oy + 2 * (rect->bottom + 1) <= px::H) {
    // fast path for frames sent at half size: each pixel becomes a dithered 2 x 2 block, no bounds checks
    for (int y = rect->top; y <= rect->bottom; y++) {
      int Y = s->oy + 2 * y;
      uint16_t *r0 = px::buf + Y * px::W + s->ox, *r1 = r0 + px::W;
      const uint8_t *b0 = BAYER[Y & 3], *b1 = BAYER[(Y + 1) & 3];
      for (int x = rect->left; x <= rect->right; x++, c += 3) {
        int X = 2 * x, xa = (s->ox + X) & 3, xb = (s->ox + X + 1) & 3;
        const int R = c[0], G = c[1], B = c[2];
        auto px565 = [&](int t) -> uint16_t {
          int r = std::min(255, R + (t >> 1)), g = std::min(255, G + (t >> 2)), b = std::min(255, B + (t >> 1));
          uint16_t v = (uint16_t) (((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
          return (uint16_t) ((v >> 8) | (v << 8));
        };
        r0[X] = px565(b0[xa]), r0[X + 1] = px565(b0[xb]);
        r1[X] = px565(b1[xa]), r1[X + 1] = px565(b1[xb]);
      }
    }
    return 1;
  }
  for (int y = rect->top; y <= rect->bottom; y++) {
    for (int x = rect->left; x <= rect->right; x++, c += 3) {
      int X0 = s->ox + x * k, Y0 = s->oy + y * k;
      for (int dy = 0; dy < k; dy++) {
        int Y = Y0 + dy;
        if (Y < 0 || Y >= px::H) continue;
        uint16_t *row = px::buf + Y * px::W;
        for (int dx = 0; dx < k; dx++) {
          int X = X0 + dx;
          if (X < 0 || X >= px::W) continue;
          int t = BAYER[Y & 3][X & 3];
          int r = std::min(255, c[0] + (t >> 1)), g = std::min(255, c[1] + (t >> 2)), b = std::min(255, c[2] + (t >> 1));
          uint16_t v = (uint16_t) (((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
          row[X] = (uint16_t) ((v >> 8) | (v << 8));
        }
      }
    }
  }
  return 1;
}

inline void push() {
  uint32_t t0 = esphome::micros();
  px::panel->draw_pixels_at(0, 0, px::W, px::H, (const uint8_t *) px::buf, esphome::display::COLOR_BITNESS_565, true);
  push_ms = (esphome::micros() - t0 + 500) / 1000;
}

// Text drawn with pixels.h is in native byte order: swap the rows it touched before pushing.
inline void swap_rows(int y0, int y1) {
  for (int i = y0 * px::W; i < y1 * px::W; i++) px::buf[i] = (uint16_t) ((px::buf[i] >> 8) | (px::buf[i] << 8));
}

inline void draw_caption() {
  if (caption.empty()) return;
  int y0 = px::H - 26;
  for (int j = y0; j < px::H; j++)
    for (int i = 0; i < px::W; i++) {
      uint16_t v = px::buf[j * px::W + i];
      v = (uint16_t) ((v >> 8) | (v << 8));
      px::buf[j * px::W + i] = px::quarter(v);
    }
  px::text(10, y0 + 7, caption.c_str(), px::hex(0xE8EEF4), 2);
  swap_rows(y0, px::H);
}

inline void show_frame() {
  uint32_t t0 = esphome::micros();
  Src s{rx, rx_total, 0, 0, 0, 1};
  JDEC jd;
  if (jd_prepare(&jd, jpeg_in, work, sizeof work, &s) != JDR_OK) {
    bad++;
    return;
  }
  int w = jd.width, h = jd.height;
  s.k = std::max(1, std::min(4, std::min(px::W / std::max(1, w), px::H / std::max(1, h))));
  s.ox = (px::W - w * s.k) / 2, s.oy = (px::H - h * s.k) / 2;
  if (w != last_w || h != last_h) memset(px::buf, 0, px::W * px::H * 2), last_w = w, last_h = h;
  bool ok = jd_decomp(&jd, jpeg_out, 0) == JDR_OK;
  decode_ms = (esphome::micros() - t0 + 500) / 1000;
  if (!ok) {
    bad++;
    return;
  }
  draw_caption();
  push();
  shown_seq = rx_seq, shown++;
}

inline void chunk(const std::string &head, const char *payload, size_t plen) {
  std::string f[4];
  if (px::split(head, f, 4) < 4 || !rx) return;
  uint32_t seq = strtoul(f[1].c_str(), nullptr, 10), off = strtoul(f[2].c_str(), nullptr, 10);
  uint32_t total = strtoul(f[3].c_str(), nullptr, 10);
  if (total == 0 || total > MAX_FRAME) return;
  if (off == 0) {
    rx_seq = seq, rx_total = total, rx_got = 0;
  } else if (seq != rx_seq || off != rx_got) {
    return;  // a piece of a frame we are not building: the PC moves on to the next frame
  }
  for (size_t i = 0; i + 3 < plen && rx_got < rx_total; i += 4) {
    uint32_t v = ((uint32_t) (payload[i] - 48) << 18) | ((uint32_t) (payload[i + 1] - 48) << 12) |
                 ((uint32_t) (payload[i + 2] - 48) << 6) | (uint32_t) (payload[i + 3] - 48);
    for (int b = 0; b < 3 && rx_got < rx_total; b++) rx[rx_got++] = (uint8_t) (v >> (16 - 8 * b));
  }
  if (rx_got == rx_total) show_frame();
}

inline void update(const std::string &data) {
  size_t nl = data.find('\n');
  if (data.size() > 2 && data[0] == 'f' && data[1] == '\t' && nl != std::string::npos) {
    chunk(data.substr(0, nl), data.data() + nl + 1, data.size() - nl - 1);
  } else if (data.size() >= 2 && data[0] == 'c' && data[1] == '\t') {
    caption = data.substr(2, 38);
  }
}

inline std::string report() {
  char b[80];
  snprintf(b, sizeof b, "s%u n%u d%u p%u b%u", (unsigned) shown_seq, (unsigned) shown, (unsigned) decode_ms,
           (unsigned) push_ms, (unsigned) bad);
  return b;
}

inline void init() {
  rx = (uint8_t *) heap_caps_malloc(MAX_FRAME, MALLOC_CAP_SPIRAM);
  memset(px::buf, 0, px::W * px::H * 2);
  px::text(px::W / 2 - px::text_width("WAITING FOR PC", 2) / 2, px::H / 2 - 7, "WAITING FOR PC", px::hex(0x8A9BB0), 2);
  swap_rows(0, px::H);
  push();
}

}  // namespace live
