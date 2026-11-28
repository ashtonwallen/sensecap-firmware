// Shared base for pixel-art firmwares (pets, sims) on the SenseCAP Indicator.
// Draw into px[] at low resolution; present() writes only changed rows to the panel, scaled up.
// No LVGL. Touch comes from the touchscreen triggers in YAML (see pet_common.yaml).
//
// Before including, a firmware may define PX_W / PX_H / PX_SCALE (defaults 160x160 at 3x).
// PX_W * PX_SCALE and PX_H * PX_SCALE must be 480.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include "esp_heap_caps.h"
#include "esphome/components/display/display.h"
#include "esphome/core/hal.h"

#ifndef PX_W
#define PX_W 160
#endif
#ifndef PX_H
#define PX_H 160
#endif
#ifndef PX_SCALE
#define PX_SCALE 3
#endif

namespace px {

static const int W = PX_W, H = PX_H, SCALE = PX_SCALE;
inline uint16_t *buf = nullptr;   // RGB565 (native order) frame being drawn
inline uint16_t *prev = nullptr;  // what the panel shows
inline esphome::display::Display *panel = nullptr;
inline uint32_t rng_state = 0x9E3779B9;

// ---- random -------------------------------------------------------------------------
inline uint32_t rnd() {
  rng_state ^= rng_state << 13;
  rng_state ^= rng_state >> 17;
  rng_state ^= rng_state << 5;
  return rng_state;
}
inline float frand() { return (rnd() & 0xFFFFFF) / 16777216.0f; }
inline float frange(float a, float b) { return a + (b - a) * frand(); }
inline int irange(int a, int b) { return a + (int) (rnd() % (uint32_t) (b - a + 1)); }  // inclusive

// ---- colour -------------------------------------------------------------------------
inline uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) { return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3); }
inline uint16_t hex(uint32_t c) { return rgb(c >> 16, (c >> 8) & 255, c & 255); }
inline void unpack(uint16_t c, int &r, int &g, int &b) {
  r = ((c >> 11) & 31) * 255 / 31;
  g = ((c >> 5) & 63) * 255 / 63;
  b = (c & 31) * 255 / 31;
}
inline uint16_t mix(uint16_t a, uint16_t b, float t) {
  int r1, g1, b1, r2, g2, b2;
  unpack(a, r1, g1, b1);
  unpack(b, r2, g2, b2);
  return rgb(r1 + (r2 - r1) * t, g1 + (g2 - g1) * t, b1 + (b2 - b1) * t);
}
inline uint16_t half(uint16_t c) { return (c >> 1) & 0x7BEF; }     // fast 50% darker
inline uint16_t quarter(uint16_t c) { return (c >> 2) & 0x39E7; }  // fast 75% darker

// ---- drawing ------------------------------------------------------------------------
inline void put(int x, int y, uint16_t c) {
  if (x >= 0 && y >= 0 && x < W && y < H) buf[y * W + x] = c;
}
inline uint16_t get(int x, int y) { return (x >= 0 && y >= 0 && x < W && y < H) ? buf[y * W + x] : 0; }
inline void rect(int x, int y, int w, int h, uint16_t c) {
  int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(W, x + w), y1 = std::min(H, y + h);
  for (int j = y0; j < y1; j++)
    for (int i = x0; i < x1; i++) buf[j * W + i] = c;
}
inline void fill(uint16_t c) {
  for (int i = 0; i < W * H; i++) buf[i] = c;
}
inline void hline(int x, int y, int w, uint16_t c) { rect(x, y, w, 1, c); }
inline void vline(int x, int y, int h, uint16_t c) { rect(x, y, 1, h, c); }
inline void disc(int cx, int cy, int r, uint16_t c) {
  for (int j = -r; j <= r; j++)
    for (int i = -r; i <= r; i++)
      if (i * i + j * j <= r * r + r / 2) put(cx + i, cy + j, c);
}
inline void line(int x0, int y0, int x1, int y1, uint16_t c) {
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
  while (true) {
    put(x0, y0, c);
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) err += dy, x0 += sx;
    if (e2 <= dx) err += dx, y0 += sy;
  }
}
inline void add_light(int x, int y, int r, int g, int b) {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  int r0, g0, b0;
  unpack(buf[y * W + x], r0, g0, b0);
  buf[y * W + x] = rgb(std::min(255, r0 + r), std::min(255, g0 + g), std::min(255, b0 + b));
}
// Draw a sprite given as strings, one per row; each char indexes into a palette string.
// '.' or ' ' is transparent. Example: sprite(x, y, rows, 5, "abc", {RED, GREEN, BLUE}).
inline void sprite(int x, int y, const char *const *rows, int nrows, const char *keys, const uint16_t *cols,
                   bool flip = false) {
  int nk = strlen(keys);
  for (int j = 0; j < nrows; j++) {
    int w = strlen(rows[j]);
    for (int i = 0; i < w; i++) {
      char ch = rows[j][flip ? w - 1 - i : i];
      if (ch == '.' || ch == ' ') continue;
      for (int k = 0; k < nk; k++)
        if (keys[k] == ch) {
          put(x + i, y + j, cols[k]);
          break;
        }
    }
  }
}

// ---- 5x7 text -----------------------------------------------------------------------
// Uppercase letters, digits and a little punctuation; lowercase is drawn as uppercase.
inline const uint8_t *glyph(char c) {
  static const uint8_t G[][7] = {
      {0, 0, 0, 0, 0, 0, 0},            // space
      {14, 17, 17, 31, 17, 17, 17},     // A
      {30, 17, 17, 30, 17, 17, 30},     // B
      {14, 17, 16, 16, 16, 17, 14},     // C
      {30, 17, 17, 17, 17, 17, 30},     // D
      {31, 16, 16, 30, 16, 16, 31},     // E
      {31, 16, 16, 30, 16, 16, 16},     // F
      {14, 17, 16, 23, 17, 17, 15},     // G
      {17, 17, 17, 31, 17, 17, 17},     // H
      {14, 4, 4, 4, 4, 4, 14},          // I
      {7, 2, 2, 2, 2, 18, 12},          // J
      {17, 18, 20, 24, 20, 18, 17},     // K
      {16, 16, 16, 16, 16, 16, 31},     // L
      {17, 27, 21, 21, 17, 17, 17},     // M
      {17, 25, 21, 19, 17, 17, 17},     // N
      {14, 17, 17, 17, 17, 17, 14},     // O
      {30, 17, 17, 30, 16, 16, 16},     // P
      {14, 17, 17, 17, 21, 18, 13},     // Q
      {30, 17, 17, 30, 20, 18, 17},     // R
      {15, 16, 16, 14, 1, 1, 30},       // S
      {31, 4, 4, 4, 4, 4, 4},           // T
      {17, 17, 17, 17, 17, 17, 14},     // U
      {17, 17, 17, 17, 17, 10, 4},      // V
      {17, 17, 17, 21, 21, 27, 17},     // W
      {17, 17, 10, 4, 10, 17, 17},      // X
      {17, 17, 10, 4, 4, 4, 4},         // Y
      {31, 1, 2, 4, 8, 16, 31},         // Z
      {14, 17, 19, 21, 25, 17, 14},     // 0
      {4, 12, 4, 4, 4, 4, 14},          // 1
      {14, 17, 1, 2, 4, 8, 31},         // 2
      {31, 2, 4, 2, 1, 17, 14},         // 3
      {2, 6, 10, 18, 31, 2, 2},         // 4
      {31, 16, 30, 1, 1, 17, 14},       // 5
      {6, 8, 16, 30, 17, 17, 14},       // 6
      {31, 1, 2, 4, 8, 8, 8},           // 7
      {14, 17, 17, 14, 17, 17, 14},     // 8
      {14, 17, 17, 15, 1, 2, 12},       // 9
      {0, 0, 0, 0, 0, 12, 12},          // .
      {0, 0, 0, 0, 12, 4, 8},           // ,
      {0, 12, 12, 0, 12, 12, 0},        // :
      {4, 4, 4, 4, 4, 0, 4},            // !
      {14, 17, 1, 2, 4, 0, 4},          // ?
      {0, 0, 0, 31, 0, 0, 0},           // -
      {0, 4, 4, 31, 4, 4, 0},           // +
      {1, 2, 2, 4, 8, 8, 16},           // /
      {12, 4, 8, 0, 0, 0, 0},           // '
      {24, 25, 2, 4, 8, 19, 3},         // %
      {6, 9, 9, 6, 0, 0, 0},            // degree (use '*')
      {2, 4, 8, 8, 8, 4, 2},            // (
      {8, 4, 2, 2, 2, 4, 8},            // )
      {0, 4, 2, 31, 2, 4, 0},           // > (arrow)
      {0, 4, 8, 31, 8, 4, 0},           // < (arrow)
      {10, 31, 31, 31, 14, 4, 0},       // heart (use '#')
  };
  if (c >= 'a' && c <= 'z') c -= 32;
  if (c >= 'A' && c <= 'Z') return G[1 + c - 'A'];
  if (c >= '0' && c <= '9') return G[27 + c - '0'];
  switch (c) {
    case '.': return G[37]; case ',': return G[38]; case ':': return G[39]; case '!': return G[40];
    case '?': return G[41]; case '-': return G[42]; case '+': return G[43]; case '/': return G[44];
    case '\'': return G[45]; case '%': return G[46]; case '*': return G[47]; case '(': return G[48];
    case ')': return G[49]; case '>': return G[50]; case '<': return G[51]; case '#': return G[52];
    default: return G[0];
  }
}
inline int text_width(const char *s, int scale = 1) { return (int) strlen(s) * 6 * scale - scale; }
// Draws text with its top-left at (x, y). scale 1 = 5x7 pixels per glyph.
inline void text(int x, int y, const char *s, uint16_t c, int scale = 1) {
  for (int i = 0; s[i]; i++) {
    const uint8_t *g = glyph(s[i]);
    for (int r = 0; r < 7; r++)
      for (int k = 0; k < 5; k++)
        if (g[r] & (16 >> k)) rect(x + (i * 6 + k) * scale, y + r * scale, scale, scale, c);
  }
}
inline void text_center(int cx, int y, const char *s, uint16_t c, int scale = 1) {
  text(cx - text_width(s, scale) / 2, y, s, c, scale);
}
// Text on a darkened band, for labels over busy scenes.
inline void label(int cx, int y, const char *s, uint16_t c = 0xFFFF) {
  int w = text_width(s), x0 = cx - w / 2;
  for (int j = y - 2; j < y + 9; j++)
    for (int i = x0 - 3; i < x0 + w + 3; i++)
      if (i >= 0 && j >= 0 && i < W && j < H) buf[j * W + i] = quarter(buf[j * W + i]);
  text(x0, y, s, c);
}

// ---- panel --------------------------------------------------------------------------
inline void begin(esphome::display::Display *display) {
  panel = display;
  buf = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  prev = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  memset(buf, 0, W * H * 2);
  memset(prev, 0xA5, W * H * 2);  // forces a full first frame
  rng_state ^= esphome::millis() * 2654435761u;
}

// Send rows that changed since the last call; each source row becomes SCALE panel rows.
inline void present() {
  static uint16_t strip[480 * PX_SCALE];
  for (int y = 0; y < H; y++) {
    const uint16_t *row = buf + y * W;
    if (memcmp(row, prev + y * W, W * 2) == 0) continue;
    memcpy(prev + y * W, row, W * 2);
    uint16_t *out = strip;
    for (int x = 0; x < W; x++) {
      uint16_t c = (uint16_t) ((row[x] >> 8) | (row[x] << 8));  // panel wants big-endian 565
      for (int k = 0; k < SCALE; k++) *out++ = c;
    }
    for (int k = 1; k < SCALE; k++) memcpy(strip + k * W * SCALE, strip, W * SCALE * 2);
    panel->draw_pixels_at(0, y * SCALE, W * SCALE, SCALE, (const uint8_t *) strip,
                          esphome::display::COLOR_BITNESS_565, true);
  }
}

// ---- touch --------------------------------------------------------------------------
// YAML forwards touches here (see pet_common.yaml). A firmware reads the events with poll().
struct Touch {
  int down_x = -1, down_y = -1, x = 0, y = 0;
  uint32_t down_ms = 0;
  bool held_fired = false;
};
inline Touch touch;
enum Event { NONE = 0, TAP, HOLD, SWIPE_LEFT, SWIPE_RIGHT, SWIPE_UP, SWIPE_DOWN };
inline Event pending = NONE;
inline int event_x = 0, event_y = 0;  // in px coordinates

inline void touch_down(int x, int y) {
  touch.down_x = touch.x = x;
  touch.down_y = touch.y = y;
  touch.down_ms = esphome::millis();
  touch.held_fired = false;
}
inline void touch_move(int x, int y) { touch.x = x, touch.y = y; }
inline void touch_up() {
  if (touch.down_x < 0) return;
  int dx = touch.x - touch.down_x, dy = touch.y - touch.down_y;
  event_x = touch.down_x / SCALE, event_y = touch.down_y / SCALE;
  if (abs(dx) > 90 && abs(dx) > abs(dy)) pending = dx < 0 ? SWIPE_LEFT : SWIPE_RIGHT;
  else if (abs(dy) > 90) pending = dy < 0 ? SWIPE_UP : SWIPE_DOWN;
  else if (!touch.held_fired) pending = TAP;
  touch.down_x = -1;
}
// Call every frame. Returns the next gesture (and sets event_x/event_y), or NONE.
inline Event poll() {
  if (touch.down_x >= 0 && !touch.held_fired && esphome::millis() - touch.down_ms > 700 &&
      abs(touch.x - touch.down_x) < 20 && abs(touch.y - touch.down_y) < 20) {
    touch.held_fired = true;
    event_x = touch.down_x / SCALE, event_y = touch.down_y / SCALE;
    return HOLD;
  }
  Event e = pending;
  pending = NONE;
  return e;
}
inline bool pressing() { return touch.down_x >= 0; }

// ---- data from the PC -------------------------------------------------------------------
// Firmwares that take data from the PC get it as text lines "key<TAB>value..." through an API
// action. split() breaks one line into fields.
inline int split(const std::string &line, std::string *out, int max) {
  int n = 0;
  size_t s = 0;
  while (n < max) {
    size_t t = line.find('\t', s);
    out[n++] = line.substr(s, t == std::string::npos ? std::string::npos : t - s);
    if (t == std::string::npos) break;
    s = t + 1;
  }
  return n;
}

}  // namespace px
