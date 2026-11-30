// Live Cams: live video from public cameras, as a stream of JPEG frames from the PC.
// The PC (companion/sensecap/livecam.py) pulls the camera's live stream, crops it square and sends JPEG frames on a
// steady clock. This side decodes them with Espressif's esp_new_jpeg (SIMD on the S3, about 35 ms for 480 x 480).
// Two tasks overlap the work: one on core 0 decodes a frame into one of two screen buffers while one on core 1
// pushes the other to the panel (about 33 ms), so a frame takes about as long as the slower of the two.
// A full-size frame is decoded as RGB565 straight into a screen buffer; a smaller one is decoded as RGB888 and
// scaled up (2x, 3x) with ordered dithering.
// Messages to the set_livecam action:
//   "f<TAB>seq<TAB>offset<TAB>total\n<payload>"   a piece of frame `seq`, bytes packed 3 to 4 characters (+48)
//   "c<TAB>text"                                  caption line along the bottom ("" for none)
//   "o<TAB>dither"                                "1": decode full-size frames as RGB888 and dither them too
// View text sensor: "s<seq on screen> n<frames shown> d<decode ms> p<push ms> b<bad frames> i<ms idle before the
// last frame arrived> c<ms between the last two frames>".
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "esp_jpeg_dec.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

namespace live {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "livecam.h must be included before pixels.h");
static const uint32_t MAX_FRAME = 200000;

// receiving (main loop): rx[fill] is being filled; a complete frame is handed to the decoder as job_*
inline uint8_t *rx[2] = {nullptr, nullptr};
inline int fill = 0;
inline uint32_t rx_seq = 0, rx_total = 0, rx_got = 0;
inline uint8_t *job_data = nullptr;
inline uint32_t job_seq = 0, job_len = 0;
// decoding (core 0) into fb[back], then queued for pushing (core 1); slot_free counts buffers not waiting or pushing
inline uint16_t *fb[2] = {nullptr, nullptr};
inline int fb_w[2] = {0, 0}, fb_h[2] = {0, 0};
inline int back = 0;
struct Ready {
  uint16_t *buf;
  uint32_t seq;
};
inline QueueHandle_t ready_q = nullptr;
inline uint8_t *rgb = nullptr;  // RGB888 decode buffer for frames that are scaled or dithered (16-byte aligned)
inline SemaphoreHandle_t job_sem = nullptr, decoder_free = nullptr, slot_free = nullptr;

inline volatile uint32_t shown_seq = 0, shown = 0, bad = 0, decode_ms = 0, push_ms = 0;
inline volatile uint32_t done_us = 0, idle_ms = 0, cycle_ms = 0;
inline volatile bool dither_full = false;
inline char caption[40] = "";

static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

// Width and height from the frame's SOF marker.
inline bool jpeg_size(const uint8_t *p, uint32_t n, int &w, int &h) {
  uint32_t i = 2;
  while (i + 9 < n) {
    if (p[i] != 0xFF) return false;
    uint8_t m = p[i + 1];
    uint32_t len = (p[i + 2] << 8) | p[i + 3];
    if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
      h = (p[i + 5] << 8) | p[i + 6], w = (p[i + 7] << 8) | p[i + 8];
      return true;
    }
    i += 2 + len;
  }
  return false;
}

inline uint16_t be565(int t, int R, int G, int B) {
  int r = std::min(255, R + (t >> 1)), g = std::min(255, G + (t >> 2)), b = std::min(255, B + (t >> 1));
  uint16_t v = (uint16_t) (((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
  return (uint16_t) ((v >> 8) | (v << 8));
}

// RGB888 frame (w x h) to a screen buffer: each pixel a k x k dithered block, already in the panel's byte order.
inline void blit(uint16_t *dst, int w, int h, int k, int ox, int oy) {
  const uint8_t *c = rgb;
  for (int y = 0; y < h; y++) {
    for (int dy = 0; dy < k; dy++) {
      int Y = oy + y * k + dy;
      if (Y < 0 || Y >= px::H) continue;
      const uint8_t *bay = BAYER[Y & 3];
      uint16_t *row = dst + Y * px::W;
      const uint8_t *s = c;
      for (int x = 0; x < w; x++, s += 3) {
        int X0 = ox + x * k;
        for (int dx = 0; dx < k; dx++) {
          int X = X0 + dx;
          if (X >= 0 && X < px::W) row[X] = be565(bay[X & 3], s[0], s[1], s[2]);
        }
      }
    }
    c += w * 3;
  }
}

// Text drawn with pixels.h is in native byte order: swap the rows it touched.
inline void swap_rows(uint16_t *b, int y0, int y1) {
  for (int i = y0 * px::W; i < y1 * px::W; i++) b[i] = (uint16_t) ((b[i] >> 8) | (b[i] << 8));
}

inline void draw_caption(uint16_t *b) {
  char text[40];
  memcpy(text, caption, sizeof text);
  text[39] = 0;
  if (!text[0]) return;
  int y0 = px::H - 26;
  for (int j = y0; j < px::H; j++)
    for (int i = 0; i < px::W; i++) {
      uint16_t v = b[j * px::W + i];
      b[j * px::W + i] = px::quarter((uint16_t) ((v >> 8) | (v << 8)));
    }
  px::buf = b;  // px::text draws into px::buf; only the decoder task uses it once the tasks run
  px::text(10, y0 + 7, text, px::hex(0xE8EEF4), 2);
  swap_rows(b, y0, px::H);
}

inline bool decode(const uint8_t *data, uint32_t len, jpeg_pixel_format_t fmt, uint8_t *out) {
  jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
  cfg.output_type = fmt;
  jpeg_dec_handle_t dec = nullptr;
  if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) return false;
  jpeg_dec_io_t io{};
  io.inbuf = (uint8_t *) data, io.inbuf_len = (int) len;
  jpeg_dec_header_info_t info{};
  bool ok = jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK;
  if (ok) io.outbuf = out, ok = jpeg_dec_process(dec, &io) == JPEG_ERR_OK;
  jpeg_dec_close(dec);
  return ok;
}

// Decodes one frame into fb[back]; false when it is not a usable JPEG.
inline bool render(const uint8_t *data, uint32_t len) {
  int w = 0, h = 0;
  if (!jpeg_size(data, len, w, h) || w <= 0 || h <= 0 || w > px::W || h > px::H) return false;
  int k = std::max(1, std::min(4, std::min(px::W / w, px::H / h)));
  int ox = (px::W - w * k) / 2, oy = (px::H - h * k) / 2;
  uint16_t *dst = fb[back];
  if (fb_w[back] != w || fb_h[back] != h) memset(dst, 0, px::W * px::H * 2), fb_w[back] = w, fb_h[back] = h;
  bool ok;
  if (w == px::W && h == px::H && !dither_full) {
    ok = decode(data, len, JPEG_PIXEL_FORMAT_RGB565_BE, (uint8_t *) dst);
  } else {
    ok = decode(data, len, JPEG_PIXEL_FORMAT_RGB888, rgb);
    if (ok) blit(dst, w, h, k, ox, oy);
  }
  if (ok) draw_caption(dst);
  return ok;
}

inline void decoder_task(void *) {
  for (;;) {
    xSemaphoreTake(job_sem, portMAX_DELAY);
    const uint8_t *data = job_data;
    uint32_t len = job_len, seq = job_seq;
    xSemaphoreTake(slot_free, portMAX_DELAY);  // fb[back] is no longer being pushed
    uint32_t t0 = esphome::micros();
    bool ok = render(data, len);
    decode_ms = (esphome::micros() - t0 + 500) / 1000;
    xSemaphoreGive(decoder_free);  // the receive buffer can be reused
    if (!ok) {
      bad++;
      xSemaphoreGive(slot_free);
      continue;
    }
    Ready r{fb[back], seq};
    back ^= 1;
    xQueueSend(ready_q, &r, portMAX_DELAY);
  }
}

inline void push(const uint16_t *b) {
  uint32_t t0 = esphome::micros();
  px::panel->draw_pixels_at(0, 0, px::W, px::H, (const uint8_t *) b, esphome::display::COLOR_BITNESS_565, true);
  push_ms = (esphome::micros() - t0 + 500) / 1000;
}

inline void pusher_task(void *) {
  for (;;) {
    Ready r;
    xQueueReceive(ready_q, &r, portMAX_DELAY);
    push(r.buf);
    shown_seq = r.seq, shown++;
    uint32_t now = esphome::micros();
    cycle_ms = (now - done_us + 500) / 1000, done_us = now;
    xSemaphoreGive(slot_free);
  }
}

inline void chunk(const std::string &head, const char *payload, size_t plen) {
  std::string f[4];
  if (px::split(head, f, 4) < 4 || !rx[0]) return;
  uint32_t seq = strtoul(f[1].c_str(), nullptr, 10), off = strtoul(f[2].c_str(), nullptr, 10);
  uint32_t total = strtoul(f[3].c_str(), nullptr, 10);
  if (total == 0 || total > MAX_FRAME) return;
  if (off == 0) {
    rx_seq = seq, rx_total = total, rx_got = 0;
  } else if (seq != rx_seq || off != rx_got) {
    return;  // a piece of a frame we are not building: the PC moves on to the next frame
  }
  uint8_t *dst = rx[fill];
  for (size_t i = 0; i + 3 < plen && rx_got < rx_total; i += 4) {
    uint32_t v = ((uint32_t) (payload[i] - 48) << 18) | ((uint32_t) (payload[i + 1] - 48) << 12) |
                 ((uint32_t) (payload[i + 2] - 48) << 6) | (uint32_t) (payload[i + 3] - 48);
    for (int b = 0; b < 3 && rx_got < rx_total; b++) dst[rx_got++] = (uint8_t) (v >> (16 - 8 * b));
  }
  if (rx_got < rx_total) return;
  xSemaphoreTake(decoder_free, portMAX_DELAY);  // at most one frame decoding; the PC keeps the rest in flight
  job_data = dst, job_len = rx_total, job_seq = rx_seq;
  fill ^= 1;
  rx_got = 0, rx_total = 0;
  xSemaphoreGive(job_sem);
}

inline void update(const std::string &data) {
  if (done_us && data.size() > 2 && data[0] == 'f' && rx_got == 0)  // the start of a frame
    idle_ms = (esphome::micros() - done_us + 500) / 1000;
  size_t nl = data.find('\n');
  if (data.size() > 2 && data[0] == 'f' && data[1] == '\t' && nl != std::string::npos) {
    chunk(data.substr(0, nl), data.data() + nl + 1, data.size() - nl - 1);
  } else if (data.size() >= 2 && data[0] == 'c' && data[1] == '\t') {
    size_t n = std::min<size_t>(data.size() - 2, sizeof caption - 1);
    memcpy(caption, data.data() + 2, n);
    caption[n] = 0;
  } else if (data.size() >= 3 && data[0] == 'o' && data[1] == '\t') {
    dither_full = data[2] == '1';
  }
}

inline std::string report() {
  char b[96];
  snprintf(b, sizeof b, "s%u n%u d%u p%u b%u i%u c%u", (unsigned) shown_seq, (unsigned) shown,
           (unsigned) decode_ms, (unsigned) push_ms, (unsigned) bad, (unsigned) idle_ms, (unsigned) cycle_ms);
  return b;
}

inline void init() {
  for (auto &r : rx) r = (uint8_t *) heap_caps_malloc(MAX_FRAME, MALLOC_CAP_SPIRAM);
  // the decoder writes straight into the screen buffers, which it needs 16-byte aligned; pixels.h's are unused
  heap_caps_free(px::buf), heap_caps_free(px::prev), px::prev = nullptr;
  for (auto &b : fb) b = (uint16_t *) heap_caps_aligned_alloc(16, px::W * px::H * 2, MALLOC_CAP_SPIRAM);
  rgb = (uint8_t *) heap_caps_aligned_alloc(16, px::W * px::H * 3, MALLOC_CAP_SPIRAM);
  px::buf = fb[0];
  memset(fb[0], 0, px::W * px::H * 2);
  memset(fb[1], 0, px::W * px::H * 2);
  px::text(px::W / 2 - px::text_width("WAITING FOR PC", 2) / 2, px::H / 2 - 7, "WAITING FOR PC", px::hex(0x8A9BB0), 2);
  swap_rows(fb[0], 0, px::H);
  push(fb[0]);
  back = 1;
  job_sem = xSemaphoreCreateBinary();
  ready_q = xQueueCreate(2, sizeof(Ready));
  decoder_free = xSemaphoreCreateBinary();
  slot_free = xSemaphoreCreateCounting(2, 2);  // both buffers free: the panel keeps its own copy of what it shows
  xSemaphoreGive(decoder_free);
  xTaskCreatePinnedToCore(decoder_task, "jpeg", 8192, nullptr, 5, nullptr, 0);
  xTaskCreatePinnedToCore(pusher_task, "push", 4096, nullptr, 1, nullptr, 1);  // loop priority: it shares core 1 with receiving
}

}  // namespace live
