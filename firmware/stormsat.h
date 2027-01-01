// Storm Satellite: loops of the last hours from weather satellites, the whole screen, 24 pictures a second.
//
// NOAA points its two GOES satellites at small sectors where the weather is dangerous and photographs them every
// minute; those come first, then fixed views (East Coast, Atlantic, Europe, Africa, the whole Earth) every 5 or 10
// minutes. The PC (companion/sensecap/stormsat.py) fetches the pictures, takes NOAA's lines and captions off, and sends
// each one once; the loop then plays from this board's own memory.
//
// Touch: tap = facts about the picture; swipe left/right = next/previous place; swipe up/down = colour or infrared;
// drag along the bottom = any moment of the loop; hold = menu (places; settings). Choices are kept across restarts.
//
// How a loop fits and plays. A picture is two JPEGs, top half and bottom half, together at most SLOT bytes, so about 145
// of them fit in PSRAM. The two cores decode a half each, 16 rows at a time in internal RAM, and every strip goes
// straight to the panel with its lettering and map lines on it; no whole picture passes through the slow PSRAM. At the
// end the newest picture rests, kept in `held`, and dissolves into the start while that is already moving.
//
// Messages to the set_stormsat action (fields split by tabs):
//   P                                  places, a line each after the first: live sector 0/1, name, second line, stopped 0/1
//   L loop view band length step count name satellite state text facts   a new loop follows (facts split by |)
//   D loop kind time offset total      piece of a picture (kind f, time in Unix seconds) or the map lines (kind m); the
//                                      bytes follow after a newline, 3 to 4 characters (+48)
//   S loop state text now zone         state 0 live, 1 stopped, 2 source not answering; Unix time, seconds from UTC
// A picture is: length of the first JPEG, of the second (16 bits each), then both. Map lines are: 481 row starts, then
// x | strength << 9 for each pixel (all 16 bits, low byte first).
// View text sensor: "v<view> b<band> n<length> k<boot> c<pictures that fit> l<loop> g<pictures held of it> a<received>".
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "stormsat_font.h"
#include "esp_jpeg_dec.h"
#include "esp_random.h"
#include "esphome/core/preferences.h"
#include <cstdio>
#include <cstdlib>
#include <string_view>
#ifdef ESP_PLATFORM
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
// Compiled -O2 with the inner loops in IRAM, as inktank.h does: flash code runs through a cache the display shares.
#define SS_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define SS_HOT inline
#endif

namespace stormsat {
using namespace px;

// ---- memory and locks ---------------------------------------------------------------------------------------------
inline void *slow_alloc(size_t n) {
#ifdef ESP_PLATFORM
  void *p = heap_caps_aligned_alloc(16, n, MALLOC_CAP_SPIRAM);
#else
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
#endif
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {
#ifdef ESP_PLATFORM
  void *p = heap_caps_aligned_alloc(16, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (p) {
    memset(p, 0, n);
    return p;
  }
#endif
  return slow_alloc(n);
}
#ifdef ESP_PLATFORM
inline SemaphoreHandle_t data_mtx = nullptr, screen_mtx = nullptr;
struct Lock {  // the pictures, the lists and the words on screen
  Lock() { xSemaphoreTake(data_mtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(data_mtx); }
};
struct Screen {  // whoever draws on the panel
  Screen() { xSemaphoreTake(screen_mtx, portMAX_DELAY); }
  ~Screen() { xSemaphoreGive(screen_mtx); }
};
#else
struct Lock { Lock() {} };
struct Screen { Screen() {} };
#endif

// ---- choices --------------------------------------------------------------------------------------------------------
static const int MAX_PLACES = 24;
struct Place {
  std::string name, sub;
  bool live, stopped;
};
inline Place places[MAX_PLACES];
inline int nplaces = 0;
enum { COLOR, INFRARED };
inline int want_view = 0, want_band = COLOR, want_len = 0, speed = 1, map_lines = 1, tour = 1;
static const char *BANDS[2] = {"COLOR", "INFRARED"}, *LENGTHS[2] = {"SHORT", "LONG"};
static const char *SPEEDS[3] = {"SLOW", "NORMAL", "FAST"}, *LINES[3] = {"OFF", "FAINT", "BRIGHT"};
static const char *TOURS[3] = {"OFF", "1 HOUR", "3 HOURS"};
static const int TOUR_MIN[3] = {0, 60, 180};
static const float RATE[3] = {12, 24, 24};  // pictures a second; the chip manages about 27
static const int STRIDE[3] = {1, 1, 2};     // FAST shows every second one
struct Save {
  uint32_t magic;
  uint8_t view, band, len, speed, lines, tour;
};
static const uint32_t MAGIC = 0x53535431;  // SST1
inline esphome::ESPPreferenceObject pref;
inline void save() {
  Save s{MAGIC, (uint8_t) want_view, (uint8_t) want_band, (uint8_t) want_len, (uint8_t) speed, (uint8_t) map_lines, (uint8_t) tour};
  pref.save(&s);
}

// ---- pictures ------------------------------------------------------------------------------------------------------
static const int SLOT = 40960, MAX_SLOTS = 152;
struct Slot {
  uint8_t *data;
  uint32_t loop, t;  // loop 0: empty
  uint16_t n[2];
  bool ready;
};
inline Slot slots[MAX_SLOTS];
inline int nslots = 0;
struct Loop {
  uint32_t id = 0, step = 60;
  int view = 0, band = 0, len = 0, count = 0;  // count: pictures the whole loop will have
  std::string name, sat, text, facts;
  int state = 0;
  uint8_t *map = nullptr;  // map lines, as they came
  bool has_map = false;
};
inline Loop loops[2];       // the one playing and the one arriving (or the same)
inline int playing = 0, arriving = 0;
inline bool by_hand = true;  // the arriving loop was asked for on the screen: show its first picture at once
inline volatile int busy_slot = -1;
inline bool order_dirty = true, words_dirty = true;
inline uint32_t received = 0, got_ms = 0, rx_ms = 0, boot_id = 0, now_base = 0, now_at = 0;
inline int zone = 0;

inline uint32_t unix_now() { return now_base ? now_base + (esphome::millis() - now_at) / 1000 : 0; }
inline int held_of(uint32_t loop) {
  int n = 0;
  for (int i = 0; i < nslots; i++) n += loop && slots[i].loop == loop && slots[i].ready;
  return n;
}
// A place for a picture of `loop`: an empty slot, or the oldest picture of another loop, or its own oldest when it
// has all it should. Never the one on the screen now.
inline int find_slot(const Loop &l, uint32_t t) {
  int empty = -1, other = -1, own = -1, n = 0;
  for (int i = 0; i < nslots; i++) {
    Slot &s = slots[i];
    if (!s.loop || !s.ready) {  // one half received counts as empty: pieces come in order, one picture at a time
      if (i != busy_slot) empty = i;
      continue;
    }
    if (s.loop == l.id) {
      if (s.t == t) return i == busy_slot ? -1 : i;
      n++;
      if (i != busy_slot && (own < 0 || s.t < slots[own].t)) own = i;
    } else if (i != busy_slot && (other < 0 || s.t < slots[other].t)) {
      other = i;
    }
  }
  if (n >= l.count && own >= 0) return own;
  return empty >= 0 ? empty : other >= 0 ? other : own;
}

// ---- lettering over the picture ------------------------------------------------------------------------------------
// A byte a pixel: colour number << 4 | strength. Only rows with something on them are looked at.
static const int TOP_H = 84, BOT_Y = 262, OV_ROWS = TOP_H + H - BOT_Y;
inline uint8_t *overlay = nullptr;
inline bool row_used[H];
enum Ink { I_BLACK, I_WHITE, I_SOFT, I_DIM, I_GREEN, I_AMBER, I_BLUE, N_INKS };
static const uint32_t INK_RGB[N_INKS] = {0x000000, 0xFFFFFF, 0xD3DCE8, 0xA9B7C9, 0x6BE08A, 0xFFB547, 0x6CC8FF};
inline uint32_t inks[16];
inline uint16_t swap16(uint16_t c) { return (uint16_t) (c >> 8 | c << 8); }
inline uint32_t wide(uint16_t c) { return (c | (uint32_t) c << 16) & 0x07E0F81Fu; }
inline uint8_t *ov_row(int y) {
  return y >= 0 && y < TOP_H ? overlay + y * W : y >= BOT_Y && y < H ? overlay + (TOP_H + y - BOT_Y) * W : nullptr;
}
inline void ov_put(int x, int y, int ink, int a) {
  uint8_t *r = ov_row(y);
  if (!r || x < 0 || x >= W || a <= 0) return;
  const int old = r[x];
  row_used[y] = true;
  if (ink == I_BLACK) {  // the dark edge round letters never covers a letter
    if ((old >> 4) == I_BLACK && a > (old & 15)) r[x] = a;
  } else if ((old >> 4) == I_BLACK || a >= (old & 15)) {
    r[x] = ink << 4 | a;
  }
}
inline void ov_clear(int x0, int y0, int x1, int y1) {
  for (int y = y0; y < y1; y++)
    if (uint8_t *r = ov_row(y)) {
      memset(r + x0, 0, x1 - x0);
      if (x1 - x0 == W) row_used[y] = false;
    }
}

enum Font { BIG, MID, SMALL, TINY };
inline const Glyph *font_of(Font f) { return f == BIG ? SS_FONT_BIG : f == MID ? SS_FONT_MID : f == SMALL ? SS_FONT_SMALL : SS_FONT_TINY; }
inline const uint8_t *bits_of(Font f) { return f == BIG ? SS_BITS_BIG : f == MID ? SS_BITS_MID : f == SMALL ? SS_BITS_SMALL : SS_BITS_TINY; }
inline int glyph_no(char c) {
  if (c >= 'a' && c <= 'z') c -= 32;
  const char *p = c ? strchr(SS_CHARS, c) : nullptr;
  return p ? (int) (p - SS_CHARS) : 0;
}
inline int width(const std::string &s, Font f) {
  int w = 0;
  for (char c : s) w += font_of(f)[glyph_no(c)].step;
  return w;
}
template <class F> inline void letters(int x, int y, const std::string &s, Font f, F &&put) {
  for (char c : s) {
    const Glyph &g = font_of(f)[glyph_no(c)];
    const uint8_t *b = bits_of(f) + g.at;
    for (int j = 0; j < g.h; j++, b += (g.w + 1) / 2)
      for (int i = 0; i < g.w; i++) {
        int a = i & 1 ? b[i / 2] & 15 : b[i / 2] >> 4;
        if (a) put(x + g.x + i, y + g.y + j, a);
      }
    x += g.step;
  }
}
enum Side { LEFT, RIGHT, MIDDLE };
inline uint8_t *stencil = nullptr;  // two pages of W x STENCIL_H: the letters, and their dark edge
static const int STENCIL_H = 44;
// The largest of each pixel and its eight neighbours.
inline void swell(const uint8_t *from, uint8_t *to, int w, int h) {
  uint8_t row[3][W];
  for (int y = -1; y <= h; y++) {
    uint8_t *r = row[(y + 3) % 3];
    if (y < 0 || y >= h) memset(r, 0, w);
    else
      for (int x = 0; x < w; x++) {
        const uint8_t *p = from + y * W + x;
        r[x] = std::max(p[0], std::max(x ? p[-1] : p[0], x + 1 < w ? p[1] : p[0]));
      }
    if (y > 0)
      for (int x = 0; x < w; x++) to[(y - 1) * W + x] = std::max(row[0][x], std::max(row[1][x], row[2][x]));
  }
}
inline void say(int x, int y, const std::string &s, Font f, int ink, Side side = LEFT) {  // y: the line letters stand on
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  const int w = std::min(W, width(s, f) + 8), h = f == BIG ? STENCIL_H : f == MID ? 34 : 26, base = h - 10;
  uint8_t *in = stencil, *edge = stencil + W * STENCIL_H;
  memset(in, 0, W * h);
  letters(4, base, s, f, [&](int i, int j, int a) {
    if (i >= 0 && i < w && j >= 0 && j < h) in[j * W + i] = a;
  });
  // A soft dark edge two pixels wide, so letters hold over white cloud.
  swell(in, edge, w, h);
  for (int k = 0; k < 2; k++) {
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w; i++)
        if (const int a = edge[j * W + i]) ov_put(x - 4 + i, y - base + j, I_BLACK, k ? a >> 2 : a >> 1);
    if (!k) swell(edge, edge, w, h);
  }
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      if (const int a = in[j * W + i]) ov_put(x - 4 + i, y - base + j, ink, a);
}

// ---- a strip of the picture ---------------------------------------------------------------------------------------
static const int ROWS = 16, PUSH = 8, HALF = H / 2;  // rows the decoder gives at a time; rows sent to the panel at a time
struct Bench {                // what one core works with, and how long it took
  uint8_t *rgb = nullptr;     // ROWS rows from the decoder
  uint16_t *strip = nullptr;  // PUSH of them as the panel takes them
  jpeg_dec_handle_t dec = nullptr;
  bool ok = false;
  uint32_t decode_us = 0, push_us = 0;
};
inline Bench bench[2];
inline uint16_t *held = nullptr;  // the newest picture while it dissolves; also the menu's page
// How much of the picture shows on a row, of 128. The PC has already darkened the bands behind the lettering (stormsat.py,
// BANDS). As is; with the facts open; and while another place is on its way, so that nobody takes this picture for it.
inline uint8_t shade[3][H];
inline uint8_t bands[H];          // the PC's bands, for the map lines
struct Job {
  const uint8_t *data;
  const uint16_t *map;            // null: no lines
  uint16_t n[2];
  int mix;                        // 32: this picture alone; less: the rest is `held`
  bool keep;                      // copy the picture to `held`
  int line_strength;
  const uint8_t *shade;
};
inline Job job;

// From 8 bits a channel to the panel's 5-6-5 (high byte first), dithered over 2 x 2 pixels so that dark skies don't band,
// and darkened to k / 128. Each channel is scaled to leave room for the dither (255 becomes 247, green 251), then gets
// it, then loses its low bits.
//
// On the board this is done 16 pixels at a time with the S3's vector instructions: 2 ms for half a picture where plain
// C took 12. Four rounds of zipping turn RGBRGB... into all R, all G and all B. The byte addition is a signed one that
// stops at 127, so the channels are moved down by 128 before it (X80) and the three bits that flips are put right at
// the end (XF).
static const uint8_t ORDER[2][2] = {{0, 2}, {3, 1}};
#ifdef ESP_PLATFORM
struct alignas(16) Tint {
  enum { K5, K6, X80, D5, D6, F8, C8, C32, E0, XF, N };
  uint8_t v[N][16];
  Tint() {
    memset(v[X80], 0x80, 16), memset(v[F8], 0xF8, 16), memset(v[C8], 8, 16), memset(v[C32], 32, 16), memset(v[E0], 0xE0, 16);
    for (int i = 0; i < 16; i++) v[XF][i] = i & 1 ? 0x10 : 0x84;
  }
  void set(int y, int k) {
    const uint32_t a = ORDER[y & 1][0], b = ORDER[y & 1][1];
    const uint32_t k5 = (248 * k >> 7) * 0x01010101u, k6 = (252 * k >> 7) * 0x01010101u, d6 = (a | b << 8) * 0x10001u, d5 = d6 * 2 + 0x01010101u;
    for (int i = 0; i < 16; i += 4)
      memcpy(v[K5] + i, &k5, 4), memcpy(v[K6] + i, &k6, 4), memcpy(v[D5] + i, &d5, 4), memcpy(v[D6] + i, &d6, 4);
  }
};
SS_HOT void tint_row(const uint8_t *s, uint16_t *out, int y, int k, Tint &t) {  // s, out: on 16-byte boundaries
  t.set(y, k);
  const uint8_t *c;
  int n = W / 16, eight = 8;
  __asm__ volatile(
      "wur.sar_byte %[eight]\n"
      "ssai 8\n"
      "1:\n"
      "ee.vld.128.ip q0, %[s], 16\n"
      "ee.vld.128.ip q1, %[s], 16\n"
      "ee.vld.128.ip q2, %[s], 16\n"
      "ee.src.q q3, q1, q2\n  ee.src.q q4, q2, q2\n  ee.vzip.8 q0, q3\n  ee.vzip.8 q1, q4\n"
      "ee.src.q q2, q3, q1\n  ee.src.q q4, q1, q1\n  ee.vzip.8 q0, q2\n  ee.vzip.8 q3, q4\n"
      "ee.src.q q1, q2, q3\n  ee.src.q q4, q3, q3\n  ee.vzip.8 q0, q1\n  ee.vzip.8 q2, q4\n"
      "ee.src.q q3, q1, q2\n  ee.src.q q4, q2, q2\n  ee.vzip.8 q0, q3\n  ee.vzip.8 q1, q4\n"  // q0 R, q3 G, q1 B
      "mov %[c], %[pool]\n"
      "ee.vld.128.ip q5, %[c], 16\n"  // K5
      "ee.vld.128.ip q6, %[c], 16\n"  // K6
      "ee.vmul.u8 q0, q0, q5\n  ee.vmul.u8 q1, q1, q5\n  ee.vmul.u8 q3, q3, q6\n"
      "ee.vld.128.ip q5, %[c], 16\n"  // X80
      "ee.xorq q0, q0, q5\n  ee.xorq q1, q1, q5\n  ee.xorq q3, q3, q5\n"
      "ee.vld.128.ip q5, %[c], 16\n"  // D5
      "ee.vld.128.ip q6, %[c], 16\n"  // D6
      "ee.vadds.s8 q0, q0, q5\n  ee.vadds.s8 q1, q1, q5\n  ee.vadds.s8 q3, q3, q6\n"
      "ee.vld.128.ip q5, %[c], 16\n"  // F8
      "ee.andq q0, q0, q5\n"
      "ee.vld.128.ip q5, %[c], 16\n"  // C8: G >> 5
      "ee.vmul.u8 q2, q3, q5\n  ee.orq q0, q0, q2\n"
      "ee.vld.128.ip q5, %[c], 16\n"  // C32: B >> 3
      "ee.vmul.u8 q1, q1, q5\n"
      "ssai 3\n  ee.vsl.32 q3, q3\n  ssai 8\n"
      "ee.vld.128.ip q5, %[c], 16\n"  // E0
      "ee.andq q3, q3, q5\n  ee.orq q1, q1, q3\n"
      "ee.vzip.8 q0, q1\n"
      "ee.vld.128.ip q5, %[c], 16\n"  // XF
      "ee.xorq q0, q0, q5\n  ee.xorq q1, q1, q5\n"
      "ee.vst.128.ip q0, %[out], 16\n"
      "ee.vst.128.ip q1, %[out], 16\n"
      "addi %[n], %[n], -1\n"
      "bnez %[n], 1b\n"
      : [s] "+r"(s), [out] "+r"(out), [n] "+r"(n), [c] "=&r"(c)
      : [pool] "r"(t.v), [eight] "r"(eight)
      : "memory");
}
#else
struct Tint {};
inline void tint_row(const uint8_t *s, uint16_t *out, int y, int k, Tint &) {
  for (int x = 0; x < W; x++, s += 3) {
    const int d = ORDER[y & 1][x & 1];
    const int r = (s[0] * (248 * k >> 7) >> 8) + 2 * d + 1, g = (s[1] * (252 * k >> 7) >> 8) + d, b = (s[2] * (248 * k >> 7) >> 8) + 2 * d + 1;
    out[x] = swap16((uint16_t) ((r >> 3) << 11 | (g >> 2) << 5 | b >> 3));
  }
}
#endif
SS_HOT void dissolve_row(uint16_t *out, const uint16_t *old, int w) {
  for (int x = 0; x < W; x++) {
    const uint32_t a = out[x], b = old[x];
    const uint32_t p = (a >> 8 | a << 8) & 0xFFFF, q = (b >> 8 | b << 8) & 0xFFFF;
    const uint32_t m = ((((p | p << 16) & 0x07E0F81Fu) * w + ((q | q << 16) & 0x07E0F81Fu) * (32 - w)) >> 5) & 0x07E0F81Fu;
    const uint32_t c = (m | m >> 16) & 0xFFFF;
    out[x] = (uint16_t) (c >> 8 | c << 8);
  }
}
__attribute__((always_inline)) inline uint16_t over(uint16_t px_, uint32_t c, uint32_t a) {  // a of 32
  const uint32_t p = (px_ >> 8 | px_ << 8) & 0xFFFF, m = (((p | p << 16) & 0x07E0F81Fu) * (32 - a) + c * a) >> 5 & 0x07E0F81Fu;
  const uint32_t o = (m | m >> 16) & 0xFFFF;
  return (uint16_t) (o >> 8 | o << 8);
}
SS_HOT void map_row(uint16_t *out, const uint16_t *p, const uint16_t *end, int strength, uint32_t c) {
  for (; p < end; p++) out[*p & 511] = over(out[*p & 511], c, (*p >> 9) * strength >> 4);
}
SS_HOT void letter_row(uint16_t *out, const uint8_t *r) {
  const uint32_t *q = (const uint32_t *) r;
  for (int x = 0; x < W; x += 4, q++) {
    if (!*q) continue;
    for (int k = x; k < x + 4; k++)
      if (const int v = r[k]) out[k] = over(out[k], inks[v >> 4], ((v & 15) * 34 + 8) >> 4);
  }
}
inline void flush(int y, int rows, const uint16_t *strip) {
#ifdef ESP_PLATFORM
  panel->draw_pixels_at(0, y, W, rows, (const uint8_t *) strip, esphome::display::COLOR_BITNESS_565, true);
#else
  for (int i = 0; i < W * rows; i++) buf[y * W + i] = swap16(strip[i]);
#endif
}
// Decodes and shows one half of the picture in `job`.
inline void paint_half(int half) {
  Bench &b = bench[half];
  const Job &j = job;
  jpeg_dec_io_t io{};
  io.inbuf = (uint8_t *) j.data + (half ? j.n[0] : 0), io.inbuf_len = j.n[half], io.outbuf = b.rgb;
  jpeg_dec_header_info_t info{};
  b.ok = b.dec && jpeg_dec_parse_header(b.dec, &io, &info) == JPEG_ERR_OK && info.width == W && info.height == HALF;
  static const uint32_t line_ink = wide(hex(0xD8E6F4));
  Tint tint;
  for (int k = 0; b.ok && k < HALF / ROWS; k++) {
    const uint32_t t0 = esphome::micros();
    if (jpeg_dec_process(b.dec, &io) != JPEG_ERR_OK) {
      b.ok = false;
      break;
    }
    b.decode_us += esphome::micros() - t0;
    for (int i = 0; i < ROWS; i++) {
      const int y = half * HALF + k * ROWS + i;
      uint16_t *out = b.strip + i % PUSH * W;
      tint_row(b.rgb + i * W * 3, out, y, j.shade[y], tint);
      if (j.mix < 32) dissolve_row(out, held + y * W, j.mix);
      if (j.keep) memcpy(held + y * W, out, W * 2);
      if (j.map) map_row(out, j.map + 481 + j.map[y], j.map + 481 + j.map[y + 1], j.line_strength * j.shade[y] * bands[y] >> 14, line_ink);
      if (row_used[y]) letter_row(out, ov_row(y));
      if (i % PUSH < PUSH - 1) continue;
      const uint32_t t1 = esphome::micros();
      flush(y - PUSH + 1, PUSH, b.strip);
      b.push_us += esphome::micros() - t1;
    }
  }
}
#ifdef ESP_PLATFORM
inline TaskHandle_t player = nullptr, helper = nullptr;
inline void helper_task(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    paint_half(1);
    xTaskNotifyGive(player);
  }
}
#endif
inline void paint() {
#ifdef ESP_PLATFORM
  xTaskNotifyGive(helper);
  paint_half(0);
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
#else
  paint_half(0), paint_half(1);
#endif
}

// ---- words on the picture -----------------------------------------------------------------------------------------
static const int BAR_X0 = 16, BAR_X1 = 464, BAR_Y = 462, TIME_Y = 440, SCRUB_Y = 400;
static const char *DAYS[7] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
static const char *MONTHS[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
inline std::string clock_text(uint32_t local) {
  int m = local / 60 % 1440, h = m / 60;
  char b[16];
  snprintf(b, sizeof b, "%d:%02d %s", h % 12 ? h % 12 : 12, m % 60, h < 12 ? "AM" : "PM");
  return b;
}
inline std::string date_text(uint32_t local) {  // civil date from the day number (Howard Hinnant's method)
  int z = local / 86400 + 719468, era = z / 146097, doe = z - era * 146097;
  int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 2 : mp - 10;
  return std::string(DAYS[(local / 86400 + 4) % 7]) + " " + MONTHS[m] + " " + std::to_string(d);
}
inline std::string span_text(uint32_t s) {
  int m = (s + 30) / 60;
  if (m < 90) return std::to_string(m) + " MIN";
  m = (m + 15) / 30;  // to the half hour
  return std::to_string(m / 2) + (m & 1 ? ".5" : "") + " HOURS";
}
inline std::string age_text(uint32_t s) {
  if (s < 90 * 60) return std::to_string(std::max<uint32_t>(1, (s + 30) / 60)) + " MIN AGO";
  if (s < 36 * 3600) return std::to_string((s + 1800) / 3600) + " HOURS AGO";
  return std::to_string((s + 43200) / 86400) + " DAYS AGO";
}
inline bool card = false, waiting_for_other = false;
inline uint32_t card_ms = 0;
inline std::string trouble;  // why the place asked for isn't here yet
inline uint32_t shown_time = 0xFFFFFFFF;  // the time label as drawn
inline int bar_head = -1;

struct Play {  // the loop playing, oldest first
  uint8_t order[MAX_SLOTS];
  int n = 0, at = 0;
  uint32_t t = 0, first = 0, last = 0;  // time on screen; where the bar starts and ends
};
inline Play play;
inline const Slot &slot_at(int i) { return slots[play.order[i]]; }
inline float bar_x(uint32_t t) {
  return play.last > play.first ? BAR_X0 + (float) (BAR_X1 - BAR_X0) * (int) (t - play.first) / (play.last - play.first) : BAR_X1;
}
inline bool quiet() { return !rx_ms || esphome::millis() - rx_ms > 240000; }  // the PC has gone silent

// Everything that stays put while the loop runs. Each part is drawn again only when its words change: pictures arrive
// several times a second, and lettering costs milliseconds.
inline bool draw_words() {
  static std::string was_top, was_span, was_card;
  const Loop &l = loops[playing];
  const bool switching = want_view != l.view || want_band != l.band || want_len != l.len || !l.id;
  const bool other = by_hand && switching && want_view < nplaces;  // asked for, not here yet
  waiting_for_other = other;
  const std::string name = other ? places[want_view].name : l.name;
  const std::string sub = !other ? l.sat + (l.band == INFRARED ? "  INFRARED" : "") : trouble.empty() ? "LOADING" : trouble;
  std::string word, age;
  if (!other && l.id) {
    const uint32_t now = unix_now(), newest = play.n ? slot_at(play.n - 1).t : 0, old = now > newest ? now - newest : 0;
    const bool late = l.state == 0 && newest && now && old > std::max<uint32_t>(2700, l.step * 4);
    word = quiet() ? "NO PC" : l.state == 2 ? "NO SOURCE" : l.state == 1 ? "STOPPED" : late ? "LATE" : "LIVE";
    if (newest && now) age = age_text(old);
  }
  const std::string span = play.n > 1 ? "LOOP " + span_text(play.last - play.first) : "", facts = card ? l.facts : "";
  const std::string top = name + '|' + sub + '|' + word + '|' + age;
  bool changed = false;
  if (top != was_top) {
    was_top = top, changed = true;
    ov_clear(0, 0, W, TOP_H);
    say(16, 36, name, MID, I_WHITE);
    say(16, 60, sub, SMALL, other ? I_AMBER : I_SOFT);
    if (!word.empty()) {
      const int ink = word == "LIVE" ? I_GREEN : I_AMBER;
      say(464, 34, word, SMALL, ink, RIGHT);
      const int dx = 464 - width(word, SMALL) - 12;
      for (int j = -5; j <= 5; j++)
        for (int i = -5; i <= 5; i++) ov_put(dx + i, 28 + j, ink, (int) (std::min(1.0f, 5.0f - sqrtf(i * i + j * j)) * 15));
      say(464, 58, age, SMALL, I_SOFT, RIGHT);
    }
  }
  if (span != was_span) {
    was_span = span, changed = true;
    ov_clear(310, TIME_Y - 18, W, TIME_Y + 8);
    say(464, TIME_Y, span, SMALL, I_SOFT, RIGHT);
  }
  if (facts != was_card) {
    was_card = facts, changed = true;
    ov_clear(0, BOT_Y, W, TIME_Y - 34);
    int y = 392;
    for (char c : facts) y -= c == '|' ? 24 : 0;
    for (size_t a = 0; !facts.empty() && a <= facts.size(); y += 24) {
      const size_t b = std::min(facts.find('|', a), facts.size());
      say(16, y, facts.substr(a, b - a), SMALL, I_WHITE);
      a = b + 1;
    }
  }
  return changed;
}
// The running clock and the bar. While the loop runs the clock moves in steps long enough to read.
inline void draw_clock(bool exact) {
  if (!play.n) return;
  const uint32_t step = exact ? 60 : loops[playing].step < 120 ? 300 : loops[playing].step < 420 ? 1800 : 3600;
  const uint32_t local = (play.t + zone) / step * step;
  if (local != shown_time) {
    shown_time = local;
    ov_clear(8, TIME_Y - 34, 310, TIME_Y + 10);
    const std::string c = clock_text(local);
    say(16, TIME_Y, c, BIG, I_WHITE);
    say(16 + width(c, BIG) + 12, TIME_Y, date_text(local), SMALL, I_SOFT);
  }
  const int head = (int) bar_x(play.t), from = (int) bar_x(slot_at(0).t);
  if (head == bar_head) return;
  bar_head = head;
  for (int y = BAR_Y - 5; y <= BAR_Y + 5; y++) {
    uint8_t *r = ov_row(y);
    row_used[y] = true;
    memset(r + BAR_X0 - 8, 0, BAR_X1 - BAR_X0 + 16);
    const int d = abs(y - BAR_Y);
    if (d <= 2)
      for (int x = BAR_X0 - 1; x <= BAR_X1 + 1; x++)
        r[x] = d == 2 ? 7 : x < from ? I_DIM << 4 | 5 : x <= head ? I_WHITE << 4 | 14 : I_SOFT << 4 | 8;
    for (int i = -5; i <= 5; i++) {
      const float e = 5.2f - sqrtf(i * i + d * d);
      if (e > 0) r[std::max(0, std::min(W - 1, head + i))] = I_WHITE << 4 | (int) (std::min(1.0f, e) * 15);
    }
  }
}

// ---- playing ------------------------------------------------------------------------------------------------------
enum Phase { RUN, REST };
inline Phase phase = REST;
static const float REST_S = 1.5f, FADE_S = 0.8f;
static const int ENOUGH = 24, TOUR_ENOUGH = 48;  // pictures before a loop starts to run; before it replaces another
inline uint32_t rest_until = 0, fade_from = 0;
inline bool fading = false;
inline bool kept = false;    // `held` has the picture that is on the screen
inline bool redraw = false;  // something else about the picture has changed
inline bool menu = false, scrubbing = false;
inline int scrub_x = 0;
inline uint32_t frames = 0, run_frames = 0, run_ms = 0, paint_us = 0, bad = 0;

inline void sort_order() {  // with the lock held
  const Loop &l = loops[playing];
  play.n = 0;
  for (int i = 0; i < nslots; i++) {
    if (!l.id || slots[i].loop != l.id || !slots[i].ready) continue;
    int k = play.n++;
    for (; k > 0 && slot_at(k - 1).t > slots[i].t; k--) play.order[k] = play.order[k - 1];
    play.order[k] = i;
  }
  play.at = 0;
  while (play.at + 1 < play.n && slot_at(play.at).t < play.t) play.at++;
  if (!play.n) return;
  play.last = slot_at(play.n - 1).t;
  play.first = slot_at(0).t;  // while the rest is still coming the bar already has its full length
  if (play.n < l.count) play.first = std::min(play.first, play.last - (uint32_t) (l.count - 1) * l.step);
}
inline bool enough() { return play.n >= std::min(ENOUGH, std::max(2, loops[playing].count)); }
inline bool next_ready() {
  const Loop &l = loops[arriving];
  if (arriving == playing || !l.id) return false;
  return held_of(l.id) >= (by_hand || !play.n ? 1 : std::min(TOUR_ENOUGH, l.count));
}
inline void change_loop(uint32_t now) {
  const uint32_t old = loops[playing].id;
  for (int i = 0; i < nslots; i++)
    if (slots[i].loop == old) slots[i].loop = 0, slots[i].ready = false;
  loops[playing].id = 0;
  playing = arriving;
  play.t = 0xFFFFFFFF;  // the newest picture first
  sort_order();
  phase = REST, rest_until = now + 1200;
  fading = kept, fade_from = now;
  words_dirty = true;
}

// Shows the next picture; returns how long it stays, in milliseconds.
inline int step() {
  const uint32_t now = esphome::millis();
  int s, mix = 32;
  bool keep = false, clock_exact = true;
  float stay = 1000.0f / RATE[speed];
  {
    Lock lock;
    if (order_dirty) sort_order(), order_dirty = false, words_dirty = true;
    bool change = next_ready();
    if (change && play.n && !kept) {
      keep = true, stay = 0;  // the same picture once more, to dissolve from
    } else if (change) {
      change_loop(now);
      change = false;
    }
    if (!play.n) return 30;
    const int last = play.n - 1;
    if (change) {
      play.at = std::min(play.at, last);
    } else if (scrubbing) {
      const float f = (scrub_x - BAR_X0) / (float) (BAR_X1 - BAR_X0);
      const uint32_t t = play.first + (uint32_t) ((play.last - play.first) * std::max(0.0f, std::min(1.0f, f)));
      play.at = 0;
      while (play.at < last && slot_at(play.at + 1).t <= t) play.at++;
      phase = RUN, fading = false, stay = 25;
    } else if (!enough()) {  // not enough to run yet: the newest picture, still
      play.at = last;
      phase = REST, rest_until = now + 300, stay = 60;
    } else if (phase == REST) {
      stay = 40;
      if ((int32_t) (now - rest_until) >= 0) {  // round again from the oldest
        play.at = 0, phase = RUN;
        fading = kept, fade_from = now;
        stay = 1000.0f / RATE[speed];
      } else {
        play.at = last;
      }
    } else if (play.at < last) {
      play.at = std::min(last, play.at + STRIDE[speed]);
    }
    static uint32_t was_run = 0;
    const bool even = phase == RUN && !scrubbing && !change && last - play.at >= 12;  // neither resting nor slowing down
    if (even && was_run) run_ms += now - was_run, run_frames++;
    was_run = even ? now : 0;
    if (phase == RUN && !scrubbing && !change) {
      const int left = last - play.at;
      if (left < 12) stay *= 1 + (12 - left) * 0.13f;  // slowing to a stop
      if (left == 0) phase = REST, rest_until = now + (uint32_t) (REST_S * 1000);
      clock_exact = left == 0;
    }
    // Receiving and decoding share core 1: while a loop is still coming in, it plays slower and arrives sooner.
    if (phase == RUN && play.n < loops[playing].count && now - got_ms < 1500) stay = std::max(stay, 100.0f);
    if (fading) {
      mix = 1 + (int) ((now - fade_from) * 32 / (uint32_t) (FADE_S * 1000));
      if (mix >= 32) mix = 32, fading = false;
    }
    if (phase == REST && !fading) keep = true;  // to dissolve from when the loop starts again
    s = play.order[play.at];
    play.t = slots[s].t;
    busy_slot = s;
    if (words_dirty) words_dirty = false, redraw |= draw_words();
    draw_clock(clock_exact);
  }
  // A picture at rest is drawn again only when something on it has changed.
  static int drawn = -1;
  static uint32_t drawn_t = 0, drawn_words = 0;
  const uint32_t words = shown_time * 31 + bar_head;
  if (drawn == s && drawn_t == slots[s].t && drawn_words == words && !redraw && mix == 32 && (!keep || kept)) return (int) stay;
  drawn = s, drawn_t = slots[s].t, drawn_words = words, redraw = false;

  const Loop &l = loops[playing];
  const Slot &p = slots[s];
  job.data = p.data + 4, job.n[0] = p.n[0], job.n[1] = p.n[1];
  job.map = map_lines && l.has_map ? (const uint16_t *) l.map : nullptr;
  job.line_strength = map_lines == 2 ? 30 : 13;
  job.mix = mix, job.keep = keep, job.shade = shade[waiting_for_other ? 2 : card];
  const uint32_t t0 = esphome::micros();
  paint();
  paint_us = (paint_us * 7 + (esphome::micros() - t0)) / 8;
  if (!bench[0].ok || !bench[1].ok) bad++;
  frames++;
  kept = keep;
  return (int) stay;
}

// ---- pages: the menu and the first screen ---------------------------------------------------------------------------
struct Box { int x, y, w, h; };
inline bool within(const Box &b, int x, int y) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; }
inline void page_rect(const Box &b, uint32_t c) {
  const uint16_t v = swap16(hex(c));
  for (int y = b.y; y < b.y + b.h; y++)
    for (int x = b.x; x < b.x + b.w; x++) held[y * W + x] = v;
}
inline void page_text(int x, int y, const std::string &s, Font f, uint32_t c, Side side = LEFT) {
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  const uint32_t ink = wide(hex(c));
  letters(x, y, s, f, [ink](int i, int j, int a) {
    if (i >= 0 && j >= 0 && i < W && j < H) held[j * W + i] = over(held[j * W + i], ink, (a * 34 + 8) >> 4);
  });
}
inline void show_page() {
  for (int y = 0; y < H; y += ROWS) flush(y, ROWS, held + y * W);
  kept = fading = false, redraw = true;
}
static const uint32_t P_BACK = 0x0A131E, P_BOX = 0x16273A, P_ON = 0x2A4A6B, P_TEXT = 0xF2F6FA, P_DIM = 0x9FB0C4, P_STEP = 0xFFB547, P_LIVE = 0x6BE08A;
inline int page_no = 0;  // 0 places, 1 settings
inline bool menu_dirty = false;
inline uint32_t menu_ms = 0;
inline Box tab_box(int i) { return {12 + i * 230, 10, 226, 42}; }
inline Box place_box(int i) { return {12 + i % 2 * 230, 60 + i / 2 * 46, 226, 42}; }
static const int NSET = 5;
struct Setting { const char *name; const char **values; int n; int *value; };
inline Setting SETTINGS[NSET] = {{"PICTURE", BANDS, 2, &want_band}, {"LENGTH", LENGTHS, 2, &want_len}, {"SPEED", SPEEDS, 3, &speed},
                                 {"MAP LINES", LINES, 3, &map_lines}, {"CHANGE PLACE", TOURS, 3, &tour}};
inline Box value_box(int row, int i) {
  const int n = SETTINGS[row].n, w = (456 - (n - 1) * 6) / n;
  return {12 + i * (w + 6), 88 + row * 79, w, 42};
}
inline void draw_menu() {
  page_rect({0, 0, W, H}, P_BACK);
  static const char *TABS[2] = {"PLACES", "SETTINGS"};
  for (int i = 0; i < 2; i++) {
    const Box b = tab_box(i);
    page_rect(b, i == page_no ? P_ON : P_BACK);
    if (i == page_no) page_rect({b.x, b.y + b.h - 3, b.w, 3}, P_STEP);
    page_text(b.x + b.w / 2, b.y + 27, TABS[i], SMALL, i == page_no ? P_TEXT : P_DIM, MIDDLE);
  }
  if (page_no == 0) {
    for (int i = 0; i < nplaces && i < 18; i++) {
      const Box b = place_box(i);
      const Place &p = places[i];
      page_rect(b, i == want_view ? P_ON : P_BOX);
      if (p.live || p.stopped) page_rect({b.x, b.y, 4, b.h}, p.stopped ? P_STEP : P_LIVE);
      page_text(b.x + 12, b.y + 19, p.name, SMALL, P_TEXT);
      page_text(b.x + 12, b.y + 35, p.sub, TINY, p.stopped ? P_STEP : P_DIM);
    }
    if (!nplaces) page_text(W / 2, 240, "WAITING FOR PC", SMALL, P_DIM, MIDDLE);
  } else {
    for (int r = 0; r < NSET; r++) {
      page_text(14, value_box(r, 0).y - 8, SETTINGS[r].name, TINY, P_DIM);
      for (int i = 0; i < SETTINGS[r].n; i++) {
        const Box b = value_box(r, i);
        const bool on = *SETTINGS[r].value == i;
        page_rect(b, on ? P_ON : P_BOX);
        if (on) page_rect({b.x, b.y, 4, b.h}, P_STEP);
        page_text(b.x + b.w / 2, b.y + 27, SETTINGS[r].values[i], SMALL, on ? P_TEXT : P_DIM, MIDDLE);
      }
    }
  }
  show_page();
}
inline void draw_waiting() {
  page_rect({0, 0, W, H}, P_BACK);
  const bool known = want_view < nplaces && rx_ms;
  page_text(W / 2, 232, known ? places[want_view].name : "STORM SATELLITE", MID, P_TEXT, MIDDLE);
  page_text(W / 2, 262, !rx_ms ? "WAITING FOR PC" : trouble.empty() ? "LOADING" : trouble, SMALL, trouble.empty() ? P_DIM : P_STEP, MIDDLE);
  show_page();
}

// ---- touch -----------------------------------------------------------------------------------------------------------
inline uint32_t tour_ms = 0;
inline void choose(int view, int band, int len, bool hand) {
  if (view == want_view && band == want_band && len == want_len) return;
  if (view != want_view) tour_ms = esphome::millis();
  want_view = view, want_band = band, want_len = len, by_hand = hand;
  trouble.clear();
  card = false, words_dirty = true;
  save();
}
inline void step_place(int by, bool hand) {
  if (nplaces < 2) return;
  int v = want_view;
  for (int k = 0; k < nplaces; k++) {
    v = (v + by + nplaces) % nplaces;
    if (hand || !places[v].stopped) break;
  }
  choose(v, want_band, want_len, hand);
}
inline void open_menu(bool open) {
  menu = open, menu_dirty = open, menu_ms = esphome::millis();
  redraw = true;
}
inline void menu_tap(int x, int y) {
  menu_ms = esphome::millis();
  for (int i = 0; i < 2; i++)
    if (within(tab_box(i), x, y)) {
      page_no = i, menu_dirty = true;
      return;
    }
  if (page_no == 0) {
    for (int i = 0; i < nplaces && i < 18; i++)
      if (within(place_box(i), x, y)) {
        choose(i, want_band, want_len, true);
        return open_menu(false);
      }
    return;
  }
  for (int r = 0; r < NSET; r++)
    for (int i = 0; i < SETTINGS[r].n; i++)
      if (within(value_box(r, i), x, y)) {
        if (r == 0) choose(want_view, i, want_len, true);
        else if (r == 1) choose(want_view, want_band, i, true);
        else *SETTINGS[r].value = i, save();
        if (r == 4) tour_ms = esphome::millis();
        menu_dirty = words_dirty = true;
        return;
      }
}
inline void handle_touch() {
  if (!menu && pressing() && px::touch.down_y >= SCRUB_Y && play.n > 1) {
    scrub_x = px::touch.x, scrubbing = true;
    return;
  }
  const Event e = poll();
  if (scrubbing) {
    scrubbing = false;
    return;
  }
  if (e == NONE) return;
  Lock lock;
  if (menu) {
    if (e == TAP) menu_tap(event_x, event_y);
    else if (e == SWIPE_LEFT || e == SWIPE_RIGHT) page_no ^= 1, menu_dirty = true;
    else open_menu(false);
  } else if (e == HOLD) {
    page_no = 0;
    open_menu(true);
  } else if (e == TAP) {
    card = !card, card_ms = esphome::millis(), words_dirty = true;
  } else if (e == SWIPE_LEFT || e == SWIPE_RIGHT) {
    step_place(e == SWIPE_LEFT ? 1 : -1, true);
  } else {
    choose(want_view, want_band ^ 1, want_len, true);
  }
}

// ---- messages ---------------------------------------------------------------------------------------------------------
inline uint8_t *rx_to = nullptr;
inline int rx_slot = -1;
inline uint32_t rx_loop = 0, rx_time = 0, rx_total = 0, rx_got = 0;

inline Loop *loop_of(uint32_t id) {
  return id && loops[arriving].id == id ? &loops[arriving] : id && loops[playing].id == id ? &loops[playing] : nullptr;
}
inline void take_piece(const std::string &head, const char *p, size_t n) {
  std::string f[6];
  if (split(head, f, 6) < 6) return;
  const uint32_t id = strtoul(f[1].c_str(), nullptr, 10), t = strtoul(f[3].c_str(), nullptr, 10);
  const uint32_t off = strtoul(f[4].c_str(), nullptr, 10), total = strtoul(f[5].c_str(), nullptr, 10);
  const bool map = f[2] == "m";
  if (off == 0) {
    Lock lock;
    rx_to = nullptr, rx_slot = -1;
    Loop *l = loop_of(id);
    if (!l || total < 8 || total > (uint32_t) SLOT) return;
    if (map) {
      l->has_map = false, rx_to = l->map;
    } else {
      rx_slot = find_slot(*l, t);
      if (rx_slot < 0) return;
      Slot &s = slots[rx_slot];
      if (s.ready && s.loop == loops[playing].id) order_dirty = true;
      s.loop = id, s.t = t, s.ready = false;
      rx_to = s.data;
    }
    rx_loop = id, rx_time = t, rx_total = total, rx_got = 0;
  } else if (!rx_to || id != rx_loop || t != rx_time || off != rx_got) {
    return;  // a piece of something that isn't being received
  }
  uint8_t *to = rx_to;
  uint32_t got = rx_got;
  for (size_t i = 0; i + 3 < n && got < total; i += 4) {
    const uint32_t v = ((uint32_t) (p[i] - 48) << 18) | ((uint32_t) (p[i + 1] - 48) << 12) | ((uint32_t) (p[i + 2] - 48) << 6) | (uint32_t) (p[i + 3] - 48);
    for (int b = 16; b >= 0 && got < total; b -= 8) to[got++] = (uint8_t) (v >> b);
  }
  rx_got = got;
  if (rx_got < rx_total) return;
  Lock lock;
  rx_to = nullptr;
  Loop *l = loop_of(id);
  if (!l) return;
  if (map) {
    const uint16_t *m = (const uint16_t *) l->map;
    bool ok = total >= 962;
    for (int y = 0; ok && y < H; y++) ok = m[y] <= m[y + 1];
    ok = ok && 962u + m[H] * 2u <= total;
    for (int i = 0; ok && i < m[H]; i++) ok = (m[481 + i] & 511) < W;
    l->has_map = ok;
    redraw = true;
    return;
  }
  Slot &s = slots[rx_slot];
  s.n[0] = to[0] | to[1] << 8, s.n[1] = to[2] | to[3] << 8;
  s.ready = s.n[0] && s.n[1] && 4u + s.n[0] + s.n[1] <= total;
  if (!s.ready) s.loop = 0;
  received++, got_ms = esphome::millis();
  if (id == loops[playing].id) order_dirty = true;
}
inline void take_places(const std::string &body) {
  Lock lock;
  int n = 0;
  for (size_t a = 0; a < body.size() && n < MAX_PLACES;) {
    const size_t b = std::min(body.find('\n', a), body.size());
    std::string f[4];
    if (split(body.substr(a, b - a), f, 4) == 4) places[n++] = {f[1], f[2], f[0] == "1", f[3] == "1"};
    a = b + 1;
  }
  if (!n) return;
  nplaces = n;
  if (want_view >= n) want_view = 0;
  words_dirty = true;
  if (menu) menu_dirty = true;
}
inline void take_loop(const std::string &line) {
  std::string f[12];
  if (split(line, f, 12) < 12) return;
  Lock lock;
  if (atoi(f[2].c_str()) != want_view || atoi(f[3].c_str()) != want_band || atoi(f[4].c_str()) != want_len) return;
  const uint32_t id = strtoul(f[1].c_str(), nullptr, 10);
  const Loop &was = loops[playing];
  const int k = play.n && was.id && was.id != id ? 1 - playing : playing;
  // The same place again (the PC restarted, or the sector moved): the old loop runs on until the new one is well along.
  if (k != playing && was.view == want_view && was.band == want_band && was.len == want_len) by_hand = false;
  Loop &l = loops[k];
  l.id = id;
  l.view = want_view, l.band = want_band, l.len = want_len;
  l.step = std::max(1, atoi(f[5].c_str())), l.count = std::max(1, std::min(nslots, atoi(f[6].c_str())));
  l.name = f[7], l.sat = f[8], l.state = atoi(f[9].c_str()), l.text = f[10], l.facts = f[11];
  l.has_map = false;
  arriving = k;
  for (int i = 0; i < nslots; i++)  // pictures of a loop nobody waits for any more
    if (slots[i].loop && !loop_of(slots[i].loop)) slots[i].loop = 0, slots[i].ready = false;
  order_dirty = words_dirty = true;
  trouble.clear();
}
// The message is read in place: copying 12 KB for every piece breaks up the heap over hours.
inline void update(std::string_view data) {
  if (data.size() < 2) return;
  rx_ms = std::max<uint32_t>(1, esphome::millis());
  const size_t nl = data.find('\n');
  if (data[0] == 'D' && nl != std::string_view::npos) {
    take_piece(std::string(data.substr(0, nl)), data.data() + nl + 1, data.size() - nl - 1);
  } else if (data[0] == 'P' && nl != std::string_view::npos) {
    take_places(std::string(data.substr(nl + 1)));
  } else if (data[0] == 'L') {
    take_loop(std::string(data));
  } else if (data[0] == 'S') {
    std::string f[6];
    if (split(std::string(data), f, 6) < 6) return;
    Lock lock;
    now_base = strtoul(f[4].c_str(), nullptr, 10), now_at = esphome::millis(), zone = atoi(f[5].c_str());
    if (Loop *l = loop_of(strtoul(f[1].c_str(), nullptr, 10))) l->state = atoi(f[2].c_str()), l->text = f[3];
    else trouble = f[3];
    words_dirty = true;
  }
}

inline std::string report() {
  char b[120];
  const uint32_t id = loops[arriving].id;
  snprintf(b, sizeof b, "v%d b%d n%d k%u c%d l%u g%d a%u", want_view, want_band, want_len, (unsigned) boot_id, nslots, (unsigned) id,
           held_of(id), (unsigned) received);
  return b;
}

// ---- the main loop's part ---------------------------------------------------------------------------------------------
#ifdef ESP_PLATFORM
inline void play_task(void *) {
  uint32_t due = esphome::millis();
  for (;;) {
    int stay = 30;
    {
      Screen on;
      if (!menu) stay = step();
    }
    const uint32_t now = esphome::millis();
    due += stay;
    if ((int32_t) (due - now) < 2) due = now + 2;  // running late: start counting from here
    vTaskDelay(pdMS_TO_TICKS(due - now));
  }
}
#endif

inline void frame() {
  handle_touch();
  const uint32_t now = esphome::millis();
#ifdef ESP_PLATFORM
  static esphome::HighFrequencyLoopRequester no_pause;  // while pictures come in, the main loop doesn't sleep between rounds
  if (got_ms && now - got_ms < 1000) no_pause.start();
  else no_pause.stop();
#endif
  if (menu && now - menu_ms > 60000) open_menu(false);
  if (card && now - card_ms > 30000) card = false, words_dirty = true;
  if (!menu && tour && nplaces > 1 && now - tour_ms > (uint32_t) TOUR_MIN[tour] * 60000u) tour_ms = now, step_place(1, false);
  static uint32_t words_ms = 0;
  if (now - words_ms > 20000) words_ms = now, words_dirty = true;  // the age moves on
  if (menu && menu_dirty) {
    Screen on;
    Lock lock;
    menu_dirty = false;
    draw_menu();
  }
  static std::string waiting;
  if (!menu && !play.n) {
    const std::string w = std::to_string(rx_ms > 0) + std::to_string(nplaces) + std::to_string(want_view) + trouble + (redraw ? "!" : "");
    if (w != waiting) {
      Screen on;
      Lock lock;
      draw_waiting();
      redraw = false, waiting = w;
    }
  }
#ifndef ESP_PLATFORM
  static uint32_t due = 0;
  if (!menu && (int32_t) (now - due) >= 0) due = now + step();
#else
  static uint32_t rate_ms = 0, f0 = 0;
  if (now - rate_ms >= 20000) {
    const float n = std::max<uint32_t>(1, frames - f0) * 1000.0f;
    ESP_LOGI("stormsat", "%.1f pictures/s while moving (%.1f with the rests), %.1f ms each (half: decode %.1f and %.1f, push %.1f and %.1f), %d of %d in the loop, %u bad, "
             "%d slots, internal free %u (largest %u), PSRAM free %u",
             run_frames * 1000.0f / std::max<uint32_t>(1, run_ms), (frames - f0) * 1000.0f / (now - rate_ms), paint_us / 1000.0f, bench[0].decode_us / n, bench[1].decode_us / n,
             bench[0].push_us / n, bench[1].push_us / n, play.n, loops[playing].count, (unsigned) bad, nslots,
             (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    rate_ms = now, f0 = frames, run_frames = run_ms = 0;
    for (Bench &b : bench) b.decode_us = b.push_us = 0;
  }
#endif
}

inline void init() {
#ifdef ESP_PLATFORM
  heap_caps_free(px::buf), heap_caps_free(px::prev);  // pictures go straight to the panel
  px::buf = px::prev = nullptr;
  data_mtx = xSemaphoreCreateMutex(), screen_mtx = xSemaphoreCreateMutex();
#endif
  boot_id = esp_random() & 0xFFFFFF;
  for (Bench &b : bench) {
    b.rgb = (uint8_t *) fast_alloc(ROWS * W * 3), b.strip = (uint16_t *) fast_alloc(PUSH * W * 2);
    jpeg_dec_config_t c = DEFAULT_JPEG_DEC_CONFIG();
    c.block_enable = true;
    jpeg_dec_open(&c, &b.dec);
  }
  for (int i = 0; i < N_INKS; i++) inks[i] = wide(hex(INK_RGB[i]));
  for (int y = 0; y < H; y++) {
    auto ramp = [y](float from, float to, float low) {  // 1 at `from`, falling smoothly to `low` at `to`
      float t = std::max(0.0f, std::min(1.0f, (y - from) / (to - from)));
      return 1 - (1 - low) * t * t * (3 - 2 * t);
    };
    const float top = ramp(96, 8, 0.42f), low = ramp(372, 470, 0.34f), facts = ramp(210, 330, 0.34f);
    bands[y] = (uint8_t) (128 * top * low);
    shade[0][y] = 128, shade[1][y] = (uint8_t) (128 * std::min(low, facts) / low), shade[2][y] = 45;
  }
  overlay = (uint8_t *) slow_alloc(OV_ROWS * W);
  stencil = (uint8_t *) slow_alloc(W * STENCIL_H * 2);
  held = (uint16_t *) slow_alloc(W * H * 2);
  for (Loop &l : loops) l.map = (uint8_t *) slow_alloc(SLOT);
  for (; nslots < MAX_SLOTS; nslots++) {  // as many pictures as fit, leaving room for Wi-Fi and the API's messages
#ifdef ESP_PLATFORM
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < 360000) break;
#endif
    slots[nslots] = {(uint8_t *) slow_alloc(SLOT), 0, 0, {0, 0}, false};
    if (!slots[nslots].data) break;
  }
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save v{};
  if (pref.load(&v) && v.magic == MAGIC)
    want_view = v.view % MAX_PLACES, want_band = v.band & 1, want_len = v.len & 1, speed = v.speed % 3, map_lines = v.lines % 3, tour = v.tour % 3;
#ifdef ESP_PLATFORM
  // The helper first, as the player calls it at once. It goes above the main loop, which shares its core: its bursts
  // are short and the picture waits for them.
  xTaskCreatePinnedToCore(helper_task, "stormsat2", 6144, nullptr, 2, &helper, 1);
  xTaskCreatePinnedToCore(play_task, "stormsat", 7168, nullptr, 1, &player, 0);
#endif
}

}  // namespace stormsat
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
