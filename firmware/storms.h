// Famous Storms: sixteen storms of the last eighty years replayed hour by hour as particle streams, from the ERA5
// record of the weather. Streams ride the real 10 m wind and carry the rain and snow; a soft cloud under them shows
// the shape of the whole rain and snow area. The low is marked with its pressure and draws its track as it goes.
// Everything is in the firmware (storms/storms.bin, made by companion/tools/storms_pack.py), so no PC is needed.
// Top: storm, day and hour where it happened, lowest pressure and strongest wind on the map. Bottom: a note when
// something happens, and a timeline with the low's pressure as a curve.
// Touch: drag the timeline to any hour, tap the button beside it to stop and start the clock (the wind keeps
// blowing); swipe left/right = next/previous storm; tap the map = facts; hold = list of storms, speed and order.
//
// How it runs: core 0 unpacks the weather a little at a time, mixes the two hours around the clock into one field
// and moves the particles, then helps core 1 with the drawing: every other row each frame, straight to the panel. The
// fields and particles being worked on sit in internal RAM. The screen is a picture of 16 colour numbers (scr) with the trails on top.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "esphome/core/preferences.h"
#include "storms_index.h"
#ifdef ESP_PLATFORM
#include "esphome/core/log.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
// Compiled -O2 with the inner loops in IRAM: flash code runs through a cache the display shares.
#define STORM_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define STORM_HOT inline
#endif
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>

// The packed weather, put in the program as it is. The assembler looks for it from the folder the compiler runs in:
// ESPHome's build folder, next to the src folder that storms.yaml's includes are copied to.
#ifdef _WIN32
__asm__(".section .rdata,\"dr\"\n.balign 4\n.globl storms_bin\nstorms_bin:\n.incbin \"storms/storms.bin\"\n.text\n");
#else
__asm__(".section .rodata.storms_bin,\"a\"\n.balign 4\n.globl storms_bin\nstorms_bin:\n"
        ".incbin \"../src/storms/storms.bin\"\n"
        ".previous\n");
#endif
extern "C" const uint8_t storms_bin[];

namespace storms {

static const int W = 480, H = 480, MAP_H = 408, NODES = GX * GY;
static const int NP = 3400;                     // particles

inline void *slow_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {             // internal RAM while that leaves enough for Wi-Fi
#ifdef ESP_PLATFORM
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 50000) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
      memset(p, 0, n);
      return p;
    }
  }
#endif
  return slow_alloc(n);
}

// ---- colours ------------------------------------------------------------------------------------------------------
// Colour numbers in scr. Streams and cloud show over the first two only.
enum Ink : uint8_t { SEA = 0, LAND, COAST, SHORE, STATE, NATION, DARK, DIM, WHITE, AMBER, TRACK, SPARE, PANEL, BAR, CURVE, LIT };
static const uint32_t INK[16] = {0x050D18, 0x141E26, 0x4E8578, 0x2A4E64, 0x2B3A49, 0x506178, 0x02060A, 0x93A4B8,
                                 0xF2F5F8, 0xFFB547, 0xC9A667, 0xFF5A4D, 0x0B1620, 0x1A2B3C, 0x3F77A8, 0x2F4A63};
// Stream colours: dry air by wind speed, rain by rate, snow by rate, and the two together.
static const uint32_t STREAM[16] = {0x43576B, 0x5F7890, 0x86A0B8, 0xB9CADA,              // under 15, 30, 50 mph, over
                                    0x1F8F4E, 0x3FCF6A, 0xD8DC48, 0xFFA13A, 0xFF4B55,    // rain: .04 .1 .2 .4 in/h
                                    0x3E7BE0, 0x74B2FF, 0xC4E2FF, 0xFFFFFF,              // snow
                                    0xB65CE0, 0xF08CFF, 0xFFFFFF};                       // both
static const float DRY_MPH[3] = {15, 30, 50};
static const float RAIN_IN[4] = {0.04f, 0.1f, 0.2f, 0.4f};         // inches of water an hour
static const float SNOW_IN[3] = {0.02f, 0.05f, 0.1f};              // about 0.2, 0.5 and 1 inch of snow an hour

inline uint16_t ink565[16];          // as the panel wants them (big-endian)
inline uint16_t stream565[16];
inline uint32_t stream_wide[16];     // green in the top half, red and blue in the bottom, for mixing
inline uint16_t *ground = nullptr;   // [sea, land][rain 0-15][snow 0-15]: the map with the cloud on it
inline uint8_t alpha[2][16];         // stream brightness 0-15 to 0-32; the second row is for under the texts
inline uint8_t rain_class[256], snow_class[256];
inline uint16_t cloud_rain[256], cloud_snow[256];   // field byte to cloud strength, for the row mixer
inline float pace[128];              // pixels a frame per step of speed

inline uint16_t swap16(uint16_t c) { return (uint16_t) (c >> 8 | c << 8); }
inline uint32_t widen(uint16_t c) { return (c | (uint32_t) c << 16) & 0x07E0F81Fu; }
inline float in_hour(int b) {        // a field byte as inches of water an hour
  float q = b / RAIN;
  return q * q / 25.4f;
}
inline void build_tables() {
  for (int i = 0; i < 16; i++) {
    ink565[i] = swap16(px::hex(INK[i]));
    stream565[i] = px::hex(STREAM[i]), stream_wide[i] = widen(stream565[i]);
    float t = i / 15.0f;
    alpha[0][i] = i ? (uint8_t) lroundf(2 + 30 * powf(t, 1.25f)) : 0;
    alpha[1][i] = (uint8_t) lroundf(alpha[0][i] * 0.45f);
  }
  for (int b = 0; b < 256; b++) {
    float q = in_hour(b);
    int r = 0, s = 0;
    while (r < 4 && q >= RAIN_IN[r]) r++;
    while (s < 3 && q >= SNOW_IN[s]) s++;
    rain_class[b] = 4 + r, snow_class[b] = 9 + s;
    // 0..15 in steps of 4096/36, because the mixer weighs six by six pixels
    // Fades in from nothing, so the edge of the cloud is soft and the packing's small errors don't show.
    float in = std::min(1.0f, std::max(0, b - 5) / 9.0f);
    float lr = std::min(15.0f, in * (1.2f + 13.0f * powf(q / 0.5f, 0.42f)));
    float ls = std::min(15.0f, in * (1.5f + 13.0f * powf(q / 0.14f, 0.5f)));
    cloud_rain[b] = (uint16_t) (lr * 4096 / 36), cloud_snow[b] = (uint16_t) (ls * 4096 / 36);
  }
  struct C {
    float r, g, b;
  };
  auto at = [](const C *k, float t) {  // along four colours
    t *= 3;
    int i = std::min(2, (int) t);
    t -= i;
    return C{k[i].r + (k[i + 1].r - k[i].r) * t, k[i].g + (k[i + 1].g - k[i].g) * t, k[i].b + (k[i + 1].b - k[i].b) * t};
  };
  static const C RC[4] = {{0, 0, 0}, {4, 40, 28}, {22, 66, 30}, {78, 60, 18}};
  static const C SC[4] = {{0, 0, 0}, {14, 36, 74}, {44, 78, 126}, {104, 130, 164}};
  for (int l = 0; l < 2; l++)
    for (int r = 0; r < 16; r++)
      for (int s = 0; s < 16; s++) {
        C a = at(RC, r / 15.0f), b = at(SC, s / 15.0f);
        uint32_t g = INK[l];
        float k = 1 - 0.5f * std::max(r, s) / 15.0f;   // the map fades a little under heavy cloud
        auto mix = [&](int base, float x, float y) { return (uint8_t) std::min(255.0f, base * k + x + y); };
        ground[l * 256 + r * 16 + s] =
            swap16(px::rgb(mix(g >> 16, a.r, b.r), mix(g >> 8 & 255, a.g, b.g), mix(g & 255, a.b, b.b)));
      }
  for (int i = 0; i < 128; i++) {     // light air still drifts and a gale stays readable
    float mph = (i + 0.5f) * WIND * 2.23694f;
    pace[i] = 0.118f * powf(mph, 0.76f) / (i + 0.5f);
  }
}

// ---- unpacking ------------------------------------------------------------------------------------------------------
// The range decoder and the two formats of storms_pack.py.
struct Bits {
  const uint8_t *p = nullptr, *end = nullptr;
  uint32_t range = 0, code = 0;
  void open(const uint8_t *a, uint32_t n) {
    p = a, end = a + n, range = 0xFFFFFFFFu, code = 0;
    for (int i = 0; i < 4; i++) code = code << 8 | next();
  }
  uint8_t next() { return p < end ? *p++ : 0; }
  void fill() {
    while (range < 1u << 24) range <<= 8, code = code << 8 | next();
  }
  int bit(uint16_t &pr) {
    uint32_t bound = (range >> 11) * pr;
    int b = code >= bound;
    if (b) code -= bound, range -= bound, pr -= pr >> 5;
    else range = bound, pr += (2048 - pr) >> 5;
    fill();
    return b;
  }
  int raw() {
    range >>= 1;
    int b = code >= range;
    if (b) code -= range;
    fill();
    return b;
  }
  int number(uint16_t *c) {          // c: 24 probabilities
    int k = 0, n = 1;
    while (k < 16 && bit(c[std::min(k, 11)])) k++;
    for (int i = k - 1; i >= 0; i--) n = n << 1 | (i == k - 1 ? bit(c[12 + std::min(k, 11)]) : raw());
    return n;
  }
};

struct Node {
  uint8_t u, v, r, s;                // wind right and up (+128), rain, snow
};
inline Node *wx = nullptr;           // [hour][node], in PSRAM
inline Node *cur = nullptr;          // the field of this moment, in internal RAM
struct Unpack {
  Bits in;
  uint16_t L[5][24], Z[5][8][7], M[5][5][24];
  int hours = 0, chunk = 0, ch = 0, by = 0, bx = 0, left = 0;
  float basis[8][8], step[22];
  uint16_t scan[512];
  bool done = true;
};
inline Unpack *un = nullptr;
inline uint8_t *geo = nullptr;       // the base map with its names, two pixels a byte (even pixel in the low half)
inline uint8_t *scr = nullptr;       // what is on the screen: geo, the track, the texts and the strip

inline void unpack_setup() {
  Unpack &q = *un;
  for (int k = 0; k < 8; k++)
    for (int n = 0; n < 8; n++) q.basis[k][n] = cosf((2 * n + 1) * k * 3.14159265f / 16) * (k ? 0.5f : 0.35355339f);
  int i = 0;
  for (int sum = 0; sum < 22; sum++) {
    q.step[sum] = 1 + SLOPE * sum;
    for (int t = 0; t < 8; t++)
      for (int y = 0; y < 8; y++) {
        int x = sum - t - y;
        if (x >= 0 && x < 8) q.scan[i++] = (uint16_t) (t << 6 | y << 3 | x);
      }
  }
}
inline void open_weather(const uint8_t *data, uint32_t len, int hours) {
  Unpack &q = *un;
  q.in.open(data, len);
  for (uint16_t *a : {&q.L[0][0], &q.Z[0][0][0], &q.M[0][0][0]}) {
    int n = a == &q.L[0][0] ? 5 * 24 : a == &q.Z[0][0][0] ? 5 * 8 * 7 : 5 * 5 * 24;
    for (int i = 0; i < n; i++) a[i] = 1024;
  }
  q.hours = hours, q.chunk = q.ch = q.by = q.bx = q.left = 0, q.done = false;
}
// The next block: 8 x 8 nodes of one field over 8 hours.
STORM_HOT void unpack_block() {
  Unpack &q = *un;
  static int16_t c[512];
  static float f[512], g[512];
  memset(c, 0, sizeof c);
  const int ch = q.ch;
  int last = q.in.number(q.L[ch]) - 1, mt = 0, my = 0, mx = 0;
  auto small = [](int v) { return v < 0 ? (v < -1 ? 2 : 1) : (v > 1 ? 2 : v); };
  for (int i = 0; i < last && i < 512; i++) {
    const int j = q.scan[i], t = j >> 6, y = j >> 3 & 7, x = j & 7;
    int near = (t ? small(c[j - 64]) : 0) + (y ? small(c[j - 8]) : 0) + (x ? small(c[j - 1]) : 0);
    if (i < last - 1 && !q.in.bit(q.Z[ch][std::min(t + y + x, 7)][near])) continue;
    int neg = q.in.raw(), v = q.in.number(q.M[ch][i == 0 ? 0 : 1 + std::min(near, 3)]);
    c[j] = (int16_t) (neg ? -v : v);
    mt = std::max(mt, t), my = std::max(my, y), mx = std::max(mx, x);
  }
  q.left = c[0] = (int16_t) (c[0] + q.left);
  // the cosine transform back, one side at a time, skipping what is zero
  for (int t = 0; t <= mt; t++)
    for (int y = 0; y <= my; y++) {
      const int16_t *a = c + (t << 6 | y << 3);
      float in[8];
      for (int x = 0; x <= mx; x++) in[x] = a[x] * QUANT[ch] * q.step[t + y + x];
      for (int n = 0; n < 8; n++) {
        float s = 0;
        for (int x = 0; x <= mx; x++) s += in[x] * q.basis[x][n];
        f[t << 6 | y << 3 | n] = s;
      }
    }
  for (int t = 0; t <= mt; t++)
    for (int n = 0; n < 8; n++)
      for (int x = 0; x < 8; x++) {
        float s = 0;
        for (int y = 0; y <= my; y++) s += f[t << 6 | y << 3 | x] * q.basis[y][n];
        g[t << 6 | n << 3 | x] = s;
      }
  if (ch < 4)
    for (int n = 0; n < 8; n++) {
      int h = q.chunk * 8 + n;
      if (h >= q.hours) break;
      for (int y = 0; y < 8; y++) {
        uint8_t *o = (uint8_t *) (wx + h * NODES + (q.by * 8 + y) * GX + q.bx * 8) + ch;
        for (int x = 0; x < 8; x++, o += 4) {
          float s = 128.5f;
          for (int t = 0; t <= mt; t++) s += g[t << 6 | y << 3 | x] * q.basis[t][n];
          int v = (int) s;
          *o = (uint8_t) (v < 0 ? 0 : v > 255 ? 255 : v);
        }
      }
    }
  if (++q.bx < GX / 8) return;
  q.bx = 0, q.left = 0;
  if (++q.by < GY / 8) return;
  q.by = 0;
  if (++q.ch < 5) return;
  q.ch = 0;
  if (++q.chunk * 8 >= q.hours) q.done = true;
}
inline int hours_ready() { return un->done ? un->hours : std::min(un->hours, un->chunk * 8); }

inline void nib(uint8_t *m, int x, int y, uint8_t c) {
  uint8_t &o = m[(y * W + x) >> 1];
  o = x & 1 ? (o & 0x0F) | c << 4 : (o & 0xF0) | c;
}
inline uint8_t nib_at(const uint8_t *m, int x, int y) { return m[(y * W + x) >> 1] >> ((x & 1) * 4) & 15; }
inline void unpack_map(const uint8_t *data, uint32_t len) {
  Bits in;
  in.open(data, len);
  uint16_t S[64], U[8], V[8][8];
  for (auto &p : S) p = 1024;
  for (auto &p : U) p = 1024;
  for (auto &r : V)
    for (auto &p : r) p = 1024;
  static uint8_t up[W + 2], now[W + 2];
  memset(up, 0, sizeof up);
  for (int y = 0; y < MAP_H; y++) {
    int a = 0;
    now[0] = now[W + 1] = 0;
    for (int x = 1; x <= W; x++) {
      int b = up[x], c = up[x - 1], d = up[x + 1];
      if (in.bit(S[a * 8 + (a == b) * 4 + (b == c) * 2 + (b == d)])) {
        bool other = a == b || in.bit(U[a]);
        if (other) {
          int n = 1;
          for (int i = 0; i < 3; i++) n = n * 2 + in.bit(V[a][n]);
          a = n - 8;
        } else {
          a = b;
        }
      }
      now[x] = (uint8_t) a;
    }
    uint8_t *o = geo + y * W / 2;
    for (int x = 0; x < W; x += 2) o[x / 2] = now[x + 1] | now[x + 2] << 4;
    memcpy(up, now, sizeof up);
  }
}

// ---- drawing into scr ---------------------------------------------------------------------------------------------
struct Clip {
  int x0 = 0, y0 = 0, x1 = W, y1 = H;
};
inline Clip clip;
inline uint8_t strip_dirty = 0;      // passes left to draw the rows under the map: both halves
inline void dot(int x, int y, uint8_t c) {
  if (x >= clip.x0 && y >= clip.y0 && x < clip.x1 && y < clip.y1) nib(scr, x, y, c);
}
inline void box(int x, int y, int w, int h, uint8_t c) {
  for (int j = std::max(y, clip.y0); j < std::min(y + h, clip.y1); j++)
    for (int i = std::max(x, clip.x0); i < std::min(x + w, clip.x1); i++) nib(scr, i, j, c);
}
inline int wide(const char *s, int k) { return s[0] ? px::text_width(s, k) : 0; }
inline void words(int x, int y, const char *s, uint8_t c, int k) {
  for (int i = 0; s[i]; i++) {
    const uint8_t *g = px::glyph(s[i]);
    for (int r = 0; r < 7; r++)
      for (int b = 0; b < 5; b++)
        if (g[r] & (16 >> b)) box(x + (i * 6 + b) * k, y + r * k, k, k, c);
  }
}
// Text over the map, with a dark edge all round so streams and borders don't run into it.
inline void edged(int x, int y, const char *s, uint8_t c, int k) {
  const int e = k > 2 ? 2 : 1;
  for (int j = -e; j <= e; j += e)
    for (int i = -e; i <= e; i += e)
      if (i || j) words(x + i, y + j, s, DARK, k);
  words(x, y, s, c, k);
}
inline void stroke(int x0, int y0, int x1, int y1, uint8_t c) {
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
  for (;;) {
    dot(x0, y0, c);
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) err += dy, x0 += sx;
    if (e2 <= dx) err += dx, y0 += sy;
  }
}

// ---- state ----------------------------------------------------------------------------------------------------------
enum After : uint8_t { NEXT = 0, SHUFFLE, REPEAT };
static const char *SPEEDS[3] = {"SLOW", "NORMAL", "FAST"}, *AFTERS[3] = {"BY DATE", "SHUFFLE", "REPEAT"};
static const uint16_t HOUR_MS[3] = {3000, 1500, 750};   // how long an hour of storm lasts
struct Save {
  uint32_t magic;
  uint8_t storm, speed, after;
};
static const uint32_t MAGIC = 0x53544D31;  // STM1
inline esphome::ESPPreferenceObject pref;
inline int storm = 11, speed = 1, after = NEXT;
inline const Storm &now_on() { return STORMS[storm]; }
inline void save(int picked) {
  Save s{MAGIC, (uint8_t) picked, (uint8_t) speed, (uint8_t) after};
  pref.save(&s);
}

enum Mode : uint8_t { LOADING = 0, TITLE, PLAY, LIST };
inline Mode mode = LOADING;
inline float clock_h = 0;            // hours since the start of the storm
inline bool playing = true, dragging = false, facts = false;
inline uint32_t mode_ms = 0, facts_ms = 0, last_ms = 0, end_ms = 0;
inline int shown_hour = -1, shown_note = -2, shown_play = -1, shown_x = -1;
inline int mark_x = -999, mark_y = 0, mark_p = 0, track_to = -1;
inline const char *fact_lines_of = nullptr;

// The low at a moment: position, pressure, strongest wind near it. False when there is none yet.
struct Low {
  float x, y, hpa, mph;
};
inline bool low_at(float h, Low &o) {
  const Storm &s = now_on();
  int i = std::max(0, std::min(s.hours - 1, (int) h)), j = std::min(s.hours - 1, i + 1);
  const int16_t *a = s.track + i * 4, *b = s.track + j * 4;
  if (!a[2]) return false;
  if (!b[2]) b = a;
  float t = std::max(0.0f, std::min(1.0f, h - i));
  o = {(a[0] + (b[0] - a[0]) * t) / 10, (a[1] + (b[1] - a[1]) * t) / 10, (a[2] + (b[2] - a[2]) * t) / 10,
       a[3] + (b[3] - a[3]) * t};
  return true;
}

// Hours on the storm's own clock, counted from a Thursday long before 1970 so they are never negative.
static const int WEEKS = 5218;
inline int local_hours(int h) { return now_on().start + now_on().tz + h + WEEKS * 7 * 24; }

// ---- over the map: names, track, low, texts ---------------------------------------------------------------------
inline void draw_places() {          // into geo, once per storm
  uint8_t *keep = scr;
  scr = geo;
  clip = {0, 0, W, MAP_H};
  const Storm &s = now_on();
  for (int i = 0; i < s.nplaces; i++) {
    const Place &p = s.places[i];
    int w = wide(p.name, 2);
    box(p.x - 2, p.y - 2, 5, 5, DARK);
    box(p.x - 1, p.y - 1, 3, 3, p.bright ? WHITE : DIM);
    edged(p.side ? p.x - 8 - w : p.x + 8, p.y - 7, p.name, p.bright ? WHITE : DIM, 2);
  }
  scr = keep;
  clip = {};
}
inline void track_piece(int h) {     // from hour h - 1 to h, two pixels thick, with a bead every 12 hours
  const Storm &s = now_on();
  if (h < 1 || h >= s.hours) return;
  const int16_t *a = s.track + (h - 1) * 4, *b = a + 4;
  if (!b[2]) return;
  int x1 = b[0] / 10, y1 = b[1] / 10;
  if (a[2]) {
    int x0 = a[0] / 10, y0 = a[1] / 10;
    stroke(x0, y0, x1, y1, TRACK), stroke(x0 + 1, y0, x1 + 1, y1, TRACK);
  }
  if (local_hours(h) % 12 == 0) {
    box(x1 - 1, y1 - 2, 4, 5, TRACK), box(x1 - 2, y1 - 1, 6, 3, TRACK);
  }
}
inline void repair(int x, int y, int w, int h) {   // puts the map and the track back in a rectangle
  int x0 = std::max(0, x) & ~1, x1 = std::min(W, x + w + 1) & ~1, y0 = std::max(0, y), y1 = std::min(MAP_H, y + h);
  if (x1 <= x0 || y1 <= y0) return;
  for (int j = y0; j < y1; j++) memcpy(scr + (j * W + x0) / 2, geo + (j * W + x0) / 2, (x1 - x0) / 2);
  clip = {x0, y0, x1, y1};
  const Storm &s = now_on();
  for (int i = 1; i <= track_to; i++) {
    const int16_t *b = s.track + i * 4, *a = b - 4;
    int ax = a[0] / 10, ay = a[1] / 10, bx = b[0] / 10, by = b[1] / 10;
    if (std::max(ax, bx) + 4 < x0 || std::min(ax, bx) - 4 > x1 || std::max(ay, by) + 4 < y0 || std::min(ay, by) - 4 > y1)
      continue;
    track_piece(i);
  }
  clip = {};
}

static const int TOP_H = 54;         // rows under the texts at the top
static const int MARK_W = 72, MARK_T = 30, MARK_H = 60;   // the room a ring and its number can take
inline int mark_side = 0;
// Where the number goes: right, left, above or below the ring. False if it would cover a name or leave the map.
inline bool mark_spot(int side, int w, int &x, int &y) {
  x = side == 0 ? mark_x + 12 : side == 1 ? mark_x - 11 - w : mark_x - w / 2;
  y = side < 2 ? mark_y - 7 : side == 2 ? mark_y - 24 : mark_y + 11;
  if (x < 4 || x + w > W - 4 || y < TOP_H || y > MAP_H - 18) return false;
  const Storm &s = now_on();
  for (int i = 0; i < s.nplaces; i++) {
    const Place &p = s.places[i];
    const int pw = wide(p.name, 2), px = p.side ? p.x - 8 - pw : p.x + 8;
    if (x < px + pw + 4 && px < x + w + 4 && y < p.y + 10 && p.y - 10 < y + 14) return false;
  }
  return true;
}
inline void draw_mark() {            // a ring on the lowest pressure and its value beside it, clear of the eye
  if (mark_x < -100) return;
  clip = {0, 0, W, MAP_H};
  // white between two dark rings, to show on rain and snow of any colour
  for (int j = -8; j <= 8; j++)
    for (int i = -8; i <= 8; i++) {
      const int d = i * i + j * j;
      if (d >= 12 && d <= 62) dot(mark_x + i, mark_y + j, d >= 20 && d <= 44 ? WHITE : DARK);
    }
  char t[8];
  snprintf(t, sizeof t, "%d", mark_p);
  const int w = wide(t, 2);
  int x, y, side = mark_side;        // stays where it is while it can
  for (int k = 0; k < 4 && !mark_spot(side, w, x, y); k++) side = k;
  if (mark_spot(side, w, x, y)) {    // with no room the number at the top right has to do
    mark_side = side;
    edged(x, y, t, WHITE, 2);
  }
  clip = {};
}

inline void local_time(float h, int &wday, int &mon, int &day, int &hour) {
  int t = local_hours((int) h), d = t / 24;
  hour = t % 24, wday = (d + 4) % 7;
  // days since 1970 to a date (Howard Hinnant's civil_from_days)
  int z = d - WEEKS * 7 + 719468, era = z / 146097, doe = z - era * 146097;
  int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int mp = (5 * doy + 2) / 153;
  day = doy - (153 * mp + 2) / 5 + 1, mon = mp < 10 ? mp + 2 : mp - 10;
}
static const char *WDAY[7] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
static const char *MONTH[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};

inline void draw_top() {
  repair(0, 0, W, TOP_H);
  const Storm &s = now_on();
  char t[40];
  snprintf(t, sizeof t, "%s %d", s.name, s.year);
  const char *name = strstr(s.name, "1987") || strstr(s.name, "1978") ? s.name : t;   // some names hold the year
  clip = {0, 0, W, MAP_H};
  edged(10, 8, name, WHITE, 2);
  int wd, mo, d, hr;
  local_time(clock_h, wd, mo, d, hr);
  char c[32];
  snprintf(c, sizeof c, "%s %s %d %d%s", WDAY[wd], MONTH[mo], d, hr % 12 ? hr % 12 : 12, hr < 12 ? "AM" : "PM");
  edged(10, 28, c, AMBER, 3);
  edged(10 + wide(c, 3) + 10, 35, s.zone, DIM, 2);
  Low l;
  if (low_at(clock_h, l)) {
    snprintf(c, sizeof c, "LOW %d MB", (int) lroundf(l.hpa));
    const char *m = W - 10 - wide(c, 2) < 34 + wide(name, 2) ? c + 4 : c;
    edged(W - 10 - wide(m, 2), 8, m, WHITE, 2);
    snprintf(c, sizeof c, "WIND %d MPH", (int) lroundf(l.mph));
    edged(W - 10 - wide(c, 2), 28, c, DIM, 2);
  }
  clip = {};
}

// Long names take two lines. Returns where the second one starts, or nullptr.
inline const char *split_name(const char *s, int most, char *first) {
  int n = (int) strlen(s), cut = -1;
  if (n > most)
    for (int i = 0; i <= most && s[i]; i++)
      if (s[i] == ' ') cut = i;
  if (cut < 0) {
    strcpy(first, s);
    return nullptr;
  }
  memcpy(first, s, cut), first[cut] = 0;
  return s + cut + 1;
}
inline void draw_title() {
  const Storm &s = now_on();
  char a[32], y[32];
  const char *b = split_name(s.name, 13, a);
  clip = {0, 0, W, MAP_H};
  int top = b ? 140 : 160;
  edged(W / 2 - wide(a, 5) / 2, top, a, WHITE, 5);
  if (b) edged(W / 2 - wide(b, 5) / 2, top + 46, b, WHITE, 5);
  int wd, mo, d, hr;
  local_time(0, wd, mo, d, hr);
  snprintf(y, sizeof y, "%s %d, %d", MONTH[mo], d, s.year);
  edged(W / 2 - wide(y, 3) / 2, top + (b ? 98 : 52), y, AMBER, 3);
  clip = {};
}

static const int CARD_W = 412, CARD_H = 130;
inline int card_y = 0;
inline void draw_facts() {
  const Storm &s = now_on();
  const int x = (W - CARD_W) / 2, y = card_y;
  clip = {0, 0, W, MAP_H};
  box(x, y, CARD_W, CARD_H, BAR);
  box(x + 2, y + 2, CARD_W - 4, CARD_H - 4, PANEL);
  for (int i = 0; i < 5; i++) words(x + 14, y + 14 + i * 23, s.facts[i], i == 0 ? AMBER : WHITE, 2);
  clip = {};
}

// ---- the strip under the map ----------------------------------------------------------------------------------------
static const int NOTE_Y = 415, GRAPH_X = 56, GRAPH_W = 412, GRAPH_Y = 440, GRAPH_H = 36;
static const int RAIN_X = 72, SNOW_X = 296, SWATCH = 26;
inline bool legend_on = false;       // the row has the stream colours in it instead of a note
inline int graph_x(float h) { return GRAPH_X + (int) lroundf(h * (GRAPH_W - 1) / (now_on().hours - 1)); }
static const int NOTE_FOR = 100;      // a note stays ten hours of storm
inline void draw_note(int n) {
  box(0, NOTE_Y - 4, W, 22, PANEL);
  const Storm &s = now_on();
  legend_on = n < 0;
  if (n >= 0) words(12, NOTE_Y, s.notes[n].text, WHITE, 2);
  else words(12, NOTE_Y, "RAIN", DIM, 2), words(RAIN_X + 5 * SWATCH + 34, NOTE_Y, "SNOW", DIM, 2);
  strip_dirty = 2;
}
inline void draw_button() {
  box(8, GRAPH_Y - 1, 36, 36, BAR);
  if (playing) box(18, GRAPH_Y + 7, 6, 20, WHITE), box(28, GRAPH_Y + 7, 6, 20, WHITE);
  else
    for (int i = 0; i < 18; i++) box(19 + i, GRAPH_Y + 7 + i * 10 / 18, 1, 20 - 2 * (i * 10 / 18), WHITE);
  strip_dirty = 2;
}
inline void draw_graph() {
  // The low's pressure as a curve, filled up to now. A day starts at each tall line.
  const Storm &s = now_on();
  box(GRAPH_X - 6, GRAPH_Y - 6, W - GRAPH_X + 6, H - GRAPH_Y + 6, PANEL);
  int lo = 20000, hi = 0;
  for (int h = 0; h < s.hours; h++)
    if (int p = s.track[h * 4 + 2]) lo = std::min(lo, p), hi = std::max(hi, p);
  const int cut = shown_x, top = GRAPH_Y, bottom = GRAPH_Y + GRAPH_H;
  for (int x = 0; x < GRAPH_W; x++) {
    float h = x * (s.hours - 1) / (float) (GRAPH_W - 1);
    Low l;
    int y = bottom - 3;
    if (low_at(h, l)) y = top + 3 + (int) lroundf((hi - l.hpa * 10) * (GRAPH_H - 8) / std::max(1, hi - lo));
    else y = top + 3;
    bool past = GRAPH_X + x <= cut;
    box(GRAPH_X + x, y, 1, bottom - y, past ? LIT : BAR);
    box(GRAPH_X + x, y - 1, 1, 2, past ? CURVE : STATE);
  }
  for (int h = 0; h < s.hours; h++)
    if (local_hours(h) % 24 == 0) {
      int x = graph_x(h), wd, mo, d, hr;
      box(x, top, 1, GRAPH_H, STATE);
      local_time(h, wd, mo, d, hr);
      if (x + 42 < GRAPH_X + GRAPH_W) words(x + 5, bottom - 17, WDAY[wd], DIM, 2);
    }
  for (int i = 0; i < s.nnotes; i++) box(graph_x(s.notes[i].at / 10.0f) - 1, top - 4, 3, 3, AMBER);
  box(cut - 1, top - 5, 3, GRAPH_H + 6, WHITE);
  strip_dirty = 2;
}
inline void draw_strip() {
  box(0, MAP_H, W, H - MAP_H, PANEL);
  box(0, MAP_H, W, 1, BAR);
  legend_on = false, strip_dirty = 2;
}

// ---- the list (hold) ------------------------------------------------------------------------------------------------
static const int LIST_Y = 6, ROW_H = 45, COL_W = 236, SET_Y = 378, SET_H = 46, SET_X = 126, SET_W = 116;
inline void draw_list() {
  box(0, 0, W, H, PANEL);
  for (int i = 0; i < NSTORMS; i++) {
    const int x = 4 + i / 8 * COL_W, y = LIST_Y + i % 8 * ROW_H;
    const bool on = i == storm;
    box(x, y, COL_W - 4, ROW_H - 4, on ? LIT : BAR);
    if (on) box(x, y, 4, ROW_H - 4, AMBER);
    char a[32], b[40];
    const char *rest = split_name(STORMS[i].name, 17, a);
    bool dated = strstr(STORMS[i].name, "1987") || strstr(STORMS[i].name, "1978");
    if (dated) snprintf(b, sizeof b, "%s", rest ? rest : "");
    else snprintf(b, sizeof b, "%s%s%d", rest ? rest : "", rest ? " " : "", STORMS[i].year);
    words(x + 14, y + (b[0] ? 5 : 13), a, WHITE, 2);
    words(x + 14, y + 23, b, DIM, 2);
  }
  for (int r = 0; r < 2; r++) {
    const int y = SET_Y + r * (SET_H + 2);
    words(12, y + 14, r ? "ORDER" : "SPEED", DIM, 2);
    for (int i = 0; i < 3; i++) {
      bool on = (r ? after : speed) == i;
      const char *t = (r ? AFTERS : SPEEDS)[i];
      int x = SET_X + i * SET_W;
      box(x, y, SET_W - 6, SET_H - 4, on ? LIT : BAR);
      words(x + (SET_W - 6) / 2 - wide(t, 2) / 2, y + 14, t, on ? WHITE : DIM, 2);
    }
  }
  strip_dirty = 2;
}

// ---- particles ------------------------------------------------------------------------------------------------------
struct Particle {
  float x, y;
  uint8_t age, life, bright, phase;
};
inline Particle *parts = nullptr;
inline uint8_t *trail = nullptr;     // stream colour << 4 | brightness, per map pixel
inline uint32_t seed = 0x2545F491;
inline uint32_t rnd() {
  seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
  return seed;
}

// The two hours around `h` mixed into cur, all four bytes of a node at once.
STORM_HOT void blend_hours(int i, int j, uint32_t f) {
  const uint32_t *a = (const uint32_t *) (wx + i * NODES), *b = (const uint32_t *) (wx + j * NODES);
  uint32_t *o = (uint32_t *) cur;
  const uint32_t e = 256 - f, LO = 0x00FF00FFu;
  for (int n = 0; n < NODES; n++) {
    uint32_t p = a[n], q = b[n];
    o[n] = (((p & LO) * e + (q & LO) * f) >> 8 & LO) | (((p >> 8 & LO) * e + (q >> 8 & LO) * f) & ~LO);
  }
}

inline void plot(int x, int y, uint32_t c, int b) {
  if ((unsigned) x >= (unsigned) W || (unsigned) y >= (unsigned) MAP_H || b <= 0) return;
  uint8_t &o = trail[y * W + x];
  if ((o & 15) <= b) o = (uint8_t) (c << 4 | b);
}
// A smooth line from where the particle was to where it is: each step along it lights the two pixels it runs between.
STORM_HOT void streak(float x0, float y0, float x1, float y1, uint32_t c, int b) {
  float dx = x1 - x0, dy = y1 - y0;
  const bool flat = fabsf(dx) >= fabsf(dy);
  if (!flat) std::swap(x0, y0), std::swap(x1, y1), std::swap(dx, dy);
  if (dx < 0) std::swap(x0, x1), std::swap(y0, y1), dx = -dx, dy = -dy;
  int a = (int) ceilf(x0), e = (int) ceilf(x1);       // whole steps in [x0, x1): none are drawn twice
  if (a >= e) return;
  const float g = dy / dx;
  int32_t at = (int32_t) ((y0 + (a - x0) * g + 64) * 65536), s = (int32_t) (g * 65536);
  for (; a < e; a++, at += s) {
    int m = (at >> 16) - 64, w = at >> 8 & 255, hi = (b * w + 128) >> 8, lo = b - hi;
    if (flat) plot(a, m, c, lo), plot(a, m + 1, c, hi);
    else plot(m, a, c, lo), plot(m + 1, a, c, hi);
  }
}

// Moves every particle a frame, by a share of the usual step that evens out faster and slower frames. One in three flies anywhere; the rest only where rain or snow falls, so a storm's
// bands are dense and bright and the dry air around them stays a sparse drift.
STORM_HOT void step_particles(float pace_by) {
  for (int n = 0; n < NP; n++) {
    Particle &p = parts[n];
    const bool born = p.age >= p.life;
    uint32_t r = 0;
    if (born) {
      r = rnd();
      p.x = (r & 0xFFFF) * (W / 65536.0f), p.y = (r >> 16) * (MAP_H / 65536.0f);
      r = rnd();
      p.age = 0, p.life = (uint8_t) (60 + (r & 127)), p.phase = r >> 8 & 255;
      p.bright = (uint8_t) (10 + (r >> 16 & 7) * 5 / 7);
    }
    const float gx = (p.x - ORG_X) * (1.0f / CELL), gy = (p.y - ORG_Y) * (1.0f / CELL);
    const int i = (int) gx, j = (int) gy;
    const uint32_t *k = (const uint32_t *) cur + j * GX + i;
    const uint32_t tx = (uint32_t) ((gx - i) * 16), ty = (uint32_t) ((gy - j) * 16), LO = 0x00FF00FFu;
    const uint32_t w11 = tx * ty, w10 = tx * 16 - w11, w01 = ty * 16 - w11, w00 = 256 - w11 - w10 - w01;
    const uint32_t a = k[0], b = k[1], c = k[GX], d = k[GX + 1];
    const uint32_t ur = (a & LO) * w00 + (b & LO) * w10 + (c & LO) * w01 + (d & LO) * w11;
    const uint32_t vs = (a >> 8 & LO) * w00 + (b >> 8 & LO) * w10 + (c >> 8 & LO) * w01 + (d >> 8 & LO) * w11;
    const float u = ((int) (ur & 0xFFFF) - 32768) * (1 / 256.0f), v = ((int) (vs & 0xFFFF) - 32768) * (1 / 256.0f);
    const int rain = ur >> 24, snow = vs >> 24;
    // a little spread in where one colour turns into the next
    const int fuzz = (p.phase & 15) - 7, rr = rain + (rain * fuzz >> 6), ss = snow + (snow * fuzz >> 6);
    const bool wet = rr > 15 || ss > 12;
    if (!wet && p.phase % 3) {       // over dry ground: gone, and back somewhere else in a moment
      if (born) p.life = 1 + (r >> 20 & 7);
      else p.age = p.life - std::min(3, (int) (p.life - p.age));
      if (born) {
        p.age = 0;
        continue;
      }
    }
    const float sp = sqrtf(u * u + v * v);
    uint32_t col;
    if (!wet) col = sp < 15 / (WIND * 2.237f) ? 0 : sp < 30 / (WIND * 2.237f) ? 1 : sp < 50 / (WIND * 2.237f) ? 2 : 3;
    else if (ss * 3 < rr) col = rain_class[std::min(255, std::max(0, rr))];
    else if (rr * 3 < ss * 2) col = snow_class[std::min(255, std::max(0, ss))];
    else col = rr + ss > 90 ? 14 : 13;
    const float m = pace[sp < 127 ? (int) sp : 127] * pace_by, nx = p.x + u * m, ny = p.y - v * m;
    int br = p.bright;
    if (!wet) br -= 1;
    if (p.age < 8) br = br * (p.age + 1) >> 3;
    const int left = p.life - p.age;
    if (left < 16) br = br * left >> 4;
    streak(p.x, p.y, nx, ny, col, br);
    p.x = nx, p.y = ny, p.age++;
    if (nx < -18 || ny < -6 || nx > W + 12 || ny > MAP_H + 4) p.age = p.life;
  }
}

// ---- drawing the map ------------------------------------------------------------------------------------------------
struct Lane {                         // what a core needs to draw a row, in internal RAM
  alignas(4) uint16_t line[W];        // the row as it goes to the panel
  alignas(4) uint8_t cloud_pad[12], cloud[W + 12];  // cloud number per pixel, with room for the cells that stick out
  uint16_t mix_r[GX], mix_s[GX];
};
inline Lane *lane[2] = {nullptr, nullptr};
STORM_HOT bool cloud_row(Lane &n, int y) {
  // Rain and snow along this row from the nodes above and below, then across; a 4 x 4 dither hides the steps.
  static const uint16_t DITHER[4][4] = {{0, 2048, 512, 2560}, {3072, 1024, 3584, 1536}, {768, 2816, 256, 2304},
                                        {3840, 1792, 3328, 1280}};
  const int g = y - ORG_Y, j = g / CELL, t = g % CELL;
  const Node *a = cur + j * GX, *b = a + GX;
  int any = 0;
  for (int i = 0; i < GX; i++) {
    n.mix_r[i] = (uint16_t) (cloud_rain[a[i].r] * (CELL - t) + cloud_rain[b[i].r] * t);
    n.mix_s[i] = (uint16_t) (cloud_snow[a[i].s] * (CELL - t) + cloud_snow[b[i].s] * t);
    any |= n.mix_r[i] | n.mix_s[i];
  }
  if (!any) return false;
  const uint16_t *d = DITHER[y & 3];
  uint8_t *o = n.cloud - 3;            // the grid starts 21 pixels to the left: cell 3 covers pixels -3 to 2
  for (int i = 3; i < GX - 4; i++, o += CELL) {
    const int r0 = n.mix_r[i], r1 = n.mix_r[i + 1], s0 = n.mix_s[i], s1 = n.mix_s[i + 1];
    if (!(r0 | r1 | s0 | s1)) {
      for (int k = 0; k < CELL; k++) o[k] = 0;
      continue;
    }
    int r = r0 * CELL, s = s0 * CELL;
    const int dr = r1 - r0, ds = s1 - s0;
    for (int k = 0; k < CELL; k++, r += dr, s += ds) {
      const int q = d[(i * CELL + k) & 3];
      int rr = (r + q) >> 12, sn = (s + q) >> 12;
      if (rr > 15) rr = 15;
      if (sn > 15) sn = 15;
      o[k] = (uint8_t) (rr << 4 | sn);
    }
  }
  return true;
}
STORM_HOT void map_row(Lane &n, int y, bool fade, bool cloudy) {
  const uint8_t *s = scr + y * (W / 2);
  uint8_t *t = trail + y * W;
  uint16_t *o = n.line;
  const uint8_t *cloud = n.cloud;
  const uint8_t *al = alpha[y < TOP_H];
  const uint16_t sea = ground[0], land = ground[256];
  for (int x = 0; x < W; x += 4, s += 2, t += 4, o += 4) {
    const uint32_t tr = *(const uint32_t *) t;
    const uint32_t in = *(const uint16_t *) s;
    if (!tr && (in & 0xEEEE) == 0) {  // only sea and land, and no streams
      if (cloudy && *(const uint32_t *) (cloud + x)) {
        const uint8_t *c = cloud + x;
        for (int k = 0; k < 4; k++) o[k] = ground[(in >> (4 * k) & 1) << 8 | c[k]];
      } else {
        for (int k = 0; k < 4; k++) o[k] = in >> (4 * k) & 1 ? land : sea;
      }
      continue;
    }
    for (int k = 0; k < 4; k++) {
      const uint32_t i = in >> (4 * k) & 15, v = t[k];
      if (v & 15) {
        if (i < 2) {
          uint32_t g = swap16(ground[i << 8 | (cloudy ? cloud[x + k] : 0)]);
          g = (g | g << 16) & 0x07E0F81Fu;
          const uint32_t f = stream_wide[v >> 4];
          g = (g + ((f - g) * al[v & 15] >> 5)) & 0x07E0F81Fu;
          o[k] = swap16((uint16_t) (g | g >> 16));
        } else {
          o[k] = ink565[i];
        }
        if (fade || (v & 15) > 11) t[k] = (uint8_t) ((v & 15) > 1 ? v - 1 : 0);
      } else {
        o[k] = i < 2 ? ground[i << 8 | (cloudy ? cloud[x + k] : 0)] : ink565[i];
      }
    }
  }
}
STORM_HOT void plain_row(Lane &n, int y) {    // the strip and the list: ink only
  const uint8_t *s = scr + y * (W / 2);
  for (int x = 0; x < W; x += 2, s++) n.line[x] = ink565[*s & 15], n.line[x + 1] = ink565[*s >> 4];
  if (legend_on && mode != LIST && y >= NOTE_Y + 1 && y < NOTE_Y + 13)
    for (int c = 0; c < 9; c++) {
      const int a = c < 5 ? RAIN_X + c * SWATCH : SNOW_X + (c - 5) * SWATCH;
      for (int x = a; x < a + SWATCH - 3; x++) n.line[x] = swap16(stream565[4 + c]);
    }
}
inline void send_row(Lane &n, int y) {
#ifdef ESP_PLATFORM
  px::panel->draw_pixels_at(0, y, W, 1, (const uint8_t *) n.line, esphome::display::COLOR_BITNESS_565, true);
#else
  for (int x = 0; x < W; x++) px::buf[y * W + x] = swap16(n.line[x]);
#endif
}
// Half the rows each frame, taking turns. Streams lose a step of brightness every other time a row comes round.
inline uint32_t draws = 0;
inline int share = 0;                 // map rows from this one down are core 1's, those above it core 0's
inline void draw_map(Lane &n, int from, int to) {
  const bool fade = draws >> 1 & 1;
  for (int y = from + ((from ^ draws) & 1); y < to; y += 2) {
    const bool cloudy = cloud_row(n, y);
    map_row(n, y, fade, cloudy);
    send_row(n, y);
  }
}
inline void draw_plain(int from) {
  for (int y = from + ((from ^ draws) & 1); y < H; y += 2) plain_row(*lane[1], y), send_row(*lane[1], y);
}

// ---- core 0: unpacking, mixing, moving --------------------------------------------------------------------------------
struct Job {
  bool open, move;
  int i, j;
  uint32_t f;
  float pace_by;
};
inline Job job;
inline uint32_t sim_us = 0, help_us = 0;
inline void do_job() {
  uint32_t t0 = esphome::micros();
  if (job.open) {
    const Storm &s = now_on();
    unpack_map(storms_bin + s.map_at, s.map_len);
    open_weather(storms_bin + s.wx_at, s.wx_len, s.hours);
    while (hours_ready() < std::min(8, s.hours)) unpack_block();
    memset(trail, 0, W * MAP_H);
    for (int i = 0; i < NP; i++) parts[i].age = parts[i].life = 0;
  } else if (job.move) {
    blend_hours(job.i, job.j, job.f);
    step_particles(job.pace_by);
  }
#ifdef ESP_PLATFORM
  // The rest of the storm, in the time core 1 takes to draw the whole map by itself.
  while (!un->done && esphome::micros() - t0 < 34000) unpack_block();
#else
  for (int i = 0; i < 40 && !un->done; i++) unpack_block();
#endif
  const uint32_t t1 = esphome::micros();
  if (job.move && share) draw_map(*lane[0], 0, share);
  sim_us = (sim_us * 7 + (t1 - t0)) / 8, help_us = esphome::micros() - t0;
}
#ifdef ESP_PLATFORM
inline SemaphoreHandle_t go = nullptr, ready = nullptr;
inline void sim_task(void *) {
  for (;;) {
    xSemaphoreTake(go, portMAX_DELAY);
    do_job();
    xSemaphoreGive(ready);
  }
}
#endif
inline bool busy = false;            // core 0 has a job
inline bool job_done(uint32_t wait_ms) {
#ifdef ESP_PLATFORM
  if (busy && xSemaphoreTake(ready, pdMS_TO_TICKS(wait_ms)) == pdTRUE) busy = false;
#endif
  return !busy;
}
inline void start_job() {
#ifdef ESP_PLATFORM
  busy = true;
  xSemaphoreGive(go);
#else
  do_job();
#endif
}

// ---- driver -----------------------------------------------------------------------------------------------------------
inline int want = -1;                // storm to open once core 0 is free
inline uint32_t total_draws = 0, rate_ms = 0, draw_us = 0;
inline float smooth_dt = 33;         // milliseconds a frame
inline void open_storm(int i) { want = (i + NSTORMS) % NSTORMS; }
inline void pick_storm(int i) {      // by hand: remembered over a restart, which the ones that follow on aren't
  open_storm(i);
  playing = true;
  save(want);
}
inline void set_mode(Mode m) { mode = m, mode_ms = esphome::millis(); }
inline void begin_open() {           // core 0 is idle here
  storm = want, want = -1;
  set_mode(LOADING);
  clock_h = 0, end_ms = 0, track_to = -1, mark_x = -999, facts = false, dragging = false;
  shown_hour = -1, shown_note = -2, shown_x = -1;
  box(0, 0, W, MAP_H, SEA);
  draw_strip();
  draw_note(-1);                     // the rain and snow colours, under the title
  draw_title();
  job = {true, false, 0, 0, 0, 1};
  start_job();
}
inline void place_card() {           // in the half of the map the low isn't in
  Low l;
  card_y = low_at(clock_h, l) && l.y > MAP_H / 2 + 20 ? TOP_H + 8 : MAP_H - CARD_H - 10;
}
inline void close_facts() {
  if (!facts) return;
  facts = false;
  repair((W - CARD_W) / 2, card_y, CARD_W, CARD_H);
  shown_hour = -1, mark_p = -1;
}
inline void scrub(int x) {
  float h = (x - GRAPH_X) * (now_on().hours - 1) / (float) (GRAPH_W - 1);
  clock_h = std::max(0.0f, std::min(h, hours_ready() - 1.0f));   // in the first seconds, as far as it is unpacked
  end_ms = 0;
}
inline void list_tap(int x, int y) {
  if (y < SET_Y - 4) {
    int c = (x - 4) / COL_W, r = (y - LIST_Y) / ROW_H, i = c * 8 + r;
    if (c < 0 || c > 1 || r < 0 || r > 7 || i >= NSTORMS) return;
    pick_storm(i);
  } else if (x >= SET_X) {
    int i = std::min(2, (x - SET_X) / SET_W);
    if (y < SET_Y + SET_H) speed = i;
    else after = i;
    save(storm);
    draw_list();
  }
}
inline void redraw_all() {
  set_mode(PLAY);
  repair(0, 0, W, MAP_H);
  draw_strip();
  shown_hour = shown_play = -1, shown_note = -2, shown_x = -1, mark_p = -1, facts = false;
}
inline void end_title() {
  draw_places();                     // not under the title, where they would run into it
  redraw_all();
}
inline void touches() {
  // The timeline follows the finger; everything else waits for the whole gesture.
  const bool down = px::pressing();
  if (mode == PLAY && down && px::touch.down_y > MAP_H - 6 && px::touch.down_x >= GRAPH_X - 8) {
    dragging = true;
    px::touch.held_fired = true;
    scrub(px::touch.x);
    return;
  }
  px::Event e = px::poll();
  if (dragging) {
    dragging = false;
    return;                          // the gesture that ended was the drag
  }
  if (e == px::NONE || mode == LOADING) return;
  const int x = px::event_x, y = px::event_y;
  if (mode == LIST) {
    if (e == px::TAP) list_tap(x, y);
    else redraw_all();
  } else if (e == px::HOLD) {
    if (mode == TITLE) end_title();
    close_facts();
    set_mode(LIST);
    draw_list();
  } else if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    pick_storm(storm + (e == px::SWIPE_LEFT ? 1 : -1));
  } else if (e == px::TAP && y > MAP_H - 6) {
    playing = !playing;
  } else if (e == px::TAP && mode == PLAY) {
    if (facts) {
      close_facts();
    } else {
      facts = true, facts_ms = esphome::millis();
      place_card();
      draw_facts();
    }
  }
}
inline void next_storm() {
  if (after == REPEAT) open_storm(storm);
  else if (after == SHUFFLE) open_storm(storm + 1 + (int) (rnd() % (NSTORMS - 1)));
  else open_storm(storm + 1);
}

// How long an hour lasts now: longer where two notes come close together, so that each can be read.
inline float hour_ms() {
  const Storm &s = now_on();
  float ms = HOUR_MS[speed];
  for (int i = 0; i + 1 < s.nnotes; i++)
    if (s.notes[i].at <= clock_h * 10 && clock_h * 10 < s.notes[i + 1].at)
      ms = std::max(ms, 36000.0f / (s.notes[i + 1].at - s.notes[i].at));
  return ms;
}

// Brings the texts, track, marker and strip up to the clock.
inline void update_overlay() {
  const Storm &s = now_on();
  const int hour = (int) clock_h;
  bool top = hour != shown_hour;
  if (hour < track_to) {             // the clock went back: take the track off and draw it again
    track_to = hour;
    repair(0, 0, W, MAP_H);
    top = true, mark_p = -1;
    if (facts) draw_facts();
  }
  Low l;
  const bool low = low_at(clock_h, l);
  const int mx = low ? (int) lroundf(l.x) : -999, my = low ? (int) lroundf(l.y) : 0, mp = low ? (int) lroundf(l.hpa) : 0;
  const bool moved = mx != mark_x || my != mark_y || mp != mark_p;
  top |= mp != mark_p;               // the two pressures on the screen always agree
  if (moved && mark_x > -100) repair(mark_x - MARK_W, mark_y - MARK_T, MARK_W * 2, MARK_H);
  while (track_to < hour) track_piece(++track_to);
  if (moved) mark_x = mx, mark_y = my, mark_p = mp;
  const bool under = moved && mark_y < TOP_H + MARK_H;
  if (top || under) draw_top(), shown_hour = hour;
  if (moved || top) draw_mark();
  if (facts && (moved || top)) draw_facts();
  int n = -1;
  while (n + 1 < s.nnotes && s.notes[n + 1].at <= clock_h * 10 + 0.5f) n++;
  if (facts || (n >= 0 && clock_h * 10 > s.notes[n].at + NOTE_FOR)) n = -1;
  if (n != shown_note) shown_note = n, draw_note(n);
  if (shown_play != playing) shown_play = playing, draw_button();
  int x = graph_x(clock_h);
  if (x != shown_x) shown_x = x, draw_graph();
}

inline void frame() {
  if (!wx || !trail || !scr) return;
  const uint32_t now = esphome::millis();
  const uint32_t dt = std::min<uint32_t>(200, now - last_ms);
  last_ms = now;
  touches();
  if (want >= 0) {
    if (job_done(0)) begin_open();
  }
  if (mode == LOADING) {
    if (job_done(0) && !job.open) return;
    if (!busy && hours_ready() > 0) {
      memcpy(scr, geo, W * MAP_H / 2);
      draw_title();
      shown_play = -1;
      set_mode(TITLE);
    } else {
      // the title on plain sea while the storm is unpacked
      draw_plain(0);
      draws++;
      return;
    }
  }
  if (mode == LIST) {
    if (px::pressing()) mode_ms = now;
    if (now - mode_ms > 60000) redraw_all();   // forgotten: back to the storm
    else if (strip_dirty) draw_plain(0), draws++, strip_dirty--;
    return;
  }
  // Core 0 has to be done with the last picture before anything in this one changes.
  job_done(60);
  if (mode == TITLE && now - mode_ms > 2800) end_title();
  if (mode == PLAY) {
    const float end = now_on().hours - 1;
    if (playing && !dragging) clock_h = std::min(hours_ready() - 1.0f, clock_h + dt / hour_ms());
    if (facts && now - facts_ms > 20000) close_facts();
    if (clock_h >= end && playing && !dragging) {
      if (!end_ms) end_ms = now;
      if (now - end_ms > 5000 && want < 0) next_storm();
    } else {
      end_ms = 0;
    }
    update_overlay();
  }
  // Core 0 moves the streams and then draws the top rows, while this core draws the rest.
  const int top = share;
  const bool both = !busy;
  if (both) {
    const int i = (int) clock_h;
    smooth_dt += (std::min(70.0f, (float) dt) - smooth_dt) * 0.1f;
    job = {false, true, i, std::min(i + 1, hours_ready() - 1), (uint32_t) ((clock_h - i) * 256), smooth_dt / 33};
    start_job();
  }
  const uint32_t t0 = esphome::micros();
  draw_map(*lane[1], both ? top : 0, MAP_H);
  if (strip_dirty) draw_plain(MAP_H), strip_dirty--;
  const uint32_t mine = esphome::micros() - t0;
  draw_us = (draw_us * 7 + mine) / 8;
  job_done(60);
#ifdef ESP_PLATFORM
  // Move the line between the two cores towards where they finish together.
  if (busy || !un->done) share = 0;  // core 0 is late, or unpacking
  else if (help_us + 1000 < mine) share = std::min(MAP_H / 2, share + 4);
  else if (help_us > mine + 1000) share = std::max(0, share - 4);
#endif
  draws++, total_draws++;
#ifdef ESP_PLATFORM
  static uint32_t was = 0;
  static bool whole = true;
  if (un->done != whole && (whole = un->done))
    ESP_LOGI("storms", "%s all unpacked %.1f s after its title", now_on().id, (now - mode_ms + (mode == PLAY ? 2800 : 0)) / 1000.0f);
  if (now - rate_ms >= 20000) {
    ESP_LOGI("storms", "%s hour %d/%d: %.1f frames/s, streams %.1f ms, drawing %.1f ms, %d rows on core 0, internal free %u, PSRAM free %u",
             now_on().id, (int) clock_h, now_on().hours, (total_draws - was) * 1000.0f / (now - rate_ms), sim_us / 1000.0f,
             draw_us / 1000.0f, share, (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    rate_ms = now, was = total_draws;
  }
#endif
}

inline void update(const std::string &) {}
inline std::string report() {
  char t[96];
  snprintf(t, sizeof t, "%s mode %d hour %.1f playing %d facts %d speed %d after %d ready %d", now_on().id, mode, clock_h,
           playing, facts, speed, after, hours_ready());
  return t;
}
inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save s{};
  if (pref.load(&s) && s.magic == MAGIC) storm = s.storm % NSTORMS, speed = s.speed % 3, after = s.after % 3;
  // Most-read first: whatever doesn't fit in internal RAM lands in PSRAM.
  cur = (Node *) fast_alloc(NODES * sizeof(Node));
  ground = (uint16_t *) fast_alloc(512 * 2);
  for (auto &n : lane) n = (Lane *) fast_alloc(sizeof(Lane));
  parts = (Particle *) fast_alloc(NP * sizeof(Particle));
  un = (Unpack *) fast_alloc(sizeof(Unpack));
  new (un) Unpack();
  wx = (Node *) slow_alloc((size_t) MAX_HOURS * NODES * sizeof(Node));
  geo = (uint8_t *) slow_alloc(W * MAP_H / 2), scr = (uint8_t *) slow_alloc(W * H / 2);
  trail = (uint8_t *) slow_alloc(W * MAP_H);
  seed ^= esphome::micros() * 2654435761u | 1;
  build_tables();
  unpack_setup();
#ifdef ESP_PLATFORM
  if (!wx || !trail || !scr || !geo) {
    ESP_LOGE("storms", "not enough PSRAM: %u free", (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return;
  }
  go = xSemaphoreCreateBinary(), ready = xSemaphoreCreateBinary();
  xTaskCreatePinnedToCore(sim_task, "storms", 6144, nullptr, 1, nullptr, 0);
#endif
  last_ms = esphome::millis();
  open_storm(storm);
}

}  // namespace storms
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
