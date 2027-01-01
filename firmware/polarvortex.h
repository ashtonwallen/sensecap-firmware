// Polar Vortex: the wind high over the pole as thousands of fine streams, coloured by temperature, playing from now
// through the 16-day forecast and round again.
//
// Levels: 10 hPa (about 19 miles up, where the polar vortex is measured), 50 hPa (13 miles) and 250 hPa (6 miles, the
// jet stream), over either pole. The comets on the circle at 60 degrees turn with the mean wind round that circle; when
// it reverses at 10 hPa in winter (a major sudden stratospheric warming) the circle turns red and runs backwards.
// Bottom left: that mean wind and what it means. Bottom right: the past 10 days, the forecast and the usual range.
//
// Touch: tap = next level; hold = menu (level, pole, speed); swipe left/right = a day later/earlier; swipe up/down =
// back to now; drag along the graph = any time. Level, pole and speed are kept across restarts.
// Data: companion/sensecap/polarvortex.py through the set_polarvortex action (the lines are described there).
//
// How it is drawn. Every particle adds light along its path to a 480 x 480 picture of trails (7 bits a pixel) that
// fades a little each frame; a pixel's colour comes from that light, a soft glow (the trails blurred) and the
// temperature there. The picture lives in slow PSRAM, so a frame works down the screen in bands of 16 rows held in
// internal RAM: bring rows in, move the particles of that band, colour the rows nobody can touch any more, put them
// back. Each pixel is read and written once a frame. A task on core 0 does this, with a helper on core 1 that colours
// 10 rows of every 16; touch, lettering and data stay in the main loop on core 1.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "polarvortex_art.h"
#include "esphome/core/preferences.h"
#ifdef ESP_PLATFORM
#include "esphome/core/log.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
// Compiled -O2 with the inner loops in IRAM, as inktank.h does: flash code runs through a cache the display shares.
#define PV_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define PV_HOT inline
#endif
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace polarvortex {
using namespace px;
static const float TAU = 6.2831853f;

// ---- memory ------------------------------------------------------------------------------------------------------
inline void *slow_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {  // internal RAM while there is room, keeping a reserve for Wi-Fi and the API
#ifdef ESP_PLATFORM
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 42000) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
      memset(p, 0, n);
      return p;
    }
  }
#endif
  return slow_alloc(n);
}

// ---- levels, colours, choices --------------------------------------------------------------------------------------
static const int CELL = 12, GN = W / CELL + 1, NODES = GN * GN;      // a node every 12 pixels
static const int NLEV = 3, NSETS = 2 * NLEV, NSTEPS = 65, PAST = 10;  // steps 6 hours apart; days before step 0
static const float STEP_H = 6, R60 = 132;                            // the circle at 60 degrees, pixels
struct Level {
  const char *high, *name;  // top right corner, menu
  const char *hpa;
  int cold, warm;           // Fahrenheit at the ends of the colours
};
static const Level LEVELS[NLEV] = {
    {"19 MILES UP", "19 MILES UP", "10 HPA", -130, 14},
    {"13 MILES UP", "13 MILES UP", "50 HPA", -130, -40},
    {"JET STREAM", "JET STREAM", "250 HPA", -103, -31},
};
static const int JET = 2;
static const char *POLES[2] = {"NORTH POLE", "SOUTH POLE"};
static const int NPACE = 4;
static const char *PACES[NPACE] = {"OFF", "SLOW", "MEDIUM", "FAST"};
static const float DAY_S[NPACE] = {0, 12, 7, 4};  // seconds a forecast day takes; OFF stays at now
inline int level = 0, pole = 0, pace = 2;
inline int set_no() { return pole * NLEV + level; }

struct Save {
  uint32_t magic;
  uint8_t level, pole, pace;
};
static const uint32_t MAGIC = 0x50565831;  // PVX1
inline esphome::ESPPreferenceObject pref;
inline void save() {
  Save s{MAGIC, (uint8_t) level, (uint8_t) pole, (uint8_t) pace};
  pref.save(&s);
}

// Light per channel at even steps from cold to warm; the picture shows 1 - exp(-light), so strong light goes white.
static const int NHUE = 8;
static const float HUES[NHUE][3] = {{0.60f, 0.12f, 1.60f}, {0.20f, 0.26f, 1.90f}, {0.03f, 0.66f, 1.70f},
                                    {0.03f, 1.25f, 0.95f}, {0.36f, 1.25f, 0.16f}, {1.40f, 0.86f, 0.06f},
                                    {1.80f, 0.36f, 0.05f}, {1.85f, 0.10f, 0.40f}};
static const int TN = 48, LN = 64;          // temperatures and brightnesses in the colour table
inline uint16_t *lut = nullptr;             // [dither 0..3][temperature][brightness], big-endian 565 as the panel wants
inline uint16_t swap16(uint16_t c) { return (uint16_t) (c >> 8 | c << 8); }
inline void hue(float t, float *c) {
  t = std::max(0.0f, std::min(0.9999f, t)) * (NHUE - 1);
  int i = (int) t;
  for (int k = 0; k < 3; k++) c[k] = HUES[i][k] + (HUES[i + 1][k] - HUES[i][k]) * (t - i);
}
inline void build_lut() {
  static const float NIGHT[3] = {0.006f, 0.010f, 0.034f};  // the ground under everything: a very dark blue
  static const uint8_t top[3] = {31, 63, 31}, shift[3] = {11, 5, 0};
  for (int t = 0; t < TN; t++) {
    float h[3];
    hue((t + 0.5f) / TN, h);
    for (int l = 0; l < LN; l++) {
      float x = l / (float) (LN - 1), light = 0.055f + 2.6f * powf(x, 1.7f);
      for (int d = 0; d < 4; d++) {
        uint16_t c = 0;
        for (int k = 0; k < 3; k++) {
          float v = 1 - expf(-h[k] * light - NIGHT[k]);
          c |= (uint16_t) std::min<int>(top[k], (int) (v * top[k] + (d + 0.5f) / 4)) << shift[k];
        }
        lut[(d * TN + t) * LN + l] = swap16(c);
      }
    }
  }
}

// ---- data from the PC ----------------------------------------------------------------------------------------------
inline uint8_t *store = nullptr;            // [set][step][3][GN][GN]: speed across, speed down, temperature
inline bool have[NSETS][NSTEPS];
inline int16_t wind[NSETS][NSTEPS], top_wind[NSETS][NSTEPS], past[NSETS][PAST];
inline char codes[NSETS][NSTEPS];
inline int16_t band_lo[NSETS][PAST + 18], band_hi[NSETS][PAST + 18];
inline int band_n[NSETS];
inline std::string notes[NSETS], day_names[18], run_name, status;
static const int16_t GAP = -999;
inline int ndays = 0;
inline float midnight_h = 0;                // hours from step 0 to the first change of date
inline uint32_t base_time = 0, now_at = 0, rx_ms = 0;
inline float now_base = 0;
inline bool strip_dirty = true;             // the lettering needs drawing again

inline uint8_t *grid(int s, int step) { return store + (size_t) (s * NSTEPS + step) * 3 * NODES; }
inline float now_h() { return now_base + (esphome::millis() - now_at) / 3600000.0f; }

inline int unbase64(const char *p, size_t n, uint8_t *out, int room) {
  uint32_t acc = 0;
  int bits = 0, k = 0;
  for (size_t i = 0; i < n && k < room; i++) {
    char c = p[i];
    int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
            : c == '+' ? 62 : c == '/' ? 63 : -1;
    if (v < 0) break;
    acc = acc << 6 | v, bits += 6;
    if (bits >= 8) bits -= 8, out[k++] = acc >> bits & 255;
  }
  return k;
}
template <class F> inline int each_item(const std::string &s, char sep, int max, F &&f) {
  int n = 0;
  for (size_t a = 0; n < max && a < s.size();) {
    size_t b = s.find(sep, a);
    if (b == std::string::npos) b = s.size();
    f(n++, s.substr(a, b - a));
    a = b + 1;
  }
  return n;
}
inline void take_numbers(const std::string &s, int16_t *to, int n) {
  for (int i = 0; i < n; i++) to[i] = GAP;
  each_item(s, ',', n, [&](int i, const std::string &v) { to[i] = v[0] == 'x' ? GAP : (int16_t) atoi(v.c_str()); });
}
// A newer forecast starts later: the steps already here move down to their new places and stay on until replaced.
inline void take_run(uint32_t t) {
  if (t == base_time) return;
  int by = base_time ? (int) (((int64_t) t - base_time) / (int) (STEP_H * 3600)) : NSTEPS;
  for (int s = 0; s < NSETS; s++)
    for (int k = 0; k < NSTEPS; k++) {
      int from = k + by;
      bool ok = by > 0 && from < NSTEPS && have[s][from];
      if (ok) memcpy(grid(s, k), grid(s, from), 3 * NODES);
      have[s][k] = ok;
    }
  base_time = t;
}

// ---- the flow on the screen now ------------------------------------------------------------------------------------
struct Node {
  int16_t vx, vy;  // 1/1024 pixel a frame
  uint8_t t, dim;  // temperature; how bright streams may be here (0..255), low behind the lettering
};
inline Node *nodes = nullptr;
inline uint8_t *frozen = nullptr;  // the flow at the last jump (level, date, end of the loop), to blend away from
inline uint8_t *flow8 = nullptr;   // the flow shown now, same form
inline float play_h = 0, blend = 1, hold_s = 0;
static const float BLEND_S = 1.4f, END_HOLD_S = 3, STAY_S = 20;

inline float smooth(float t) { return t * t * (3 - 2 * t); }
inline float box_dist(float x, float y, float x0, float y0, float x1, float y1) {
  float dx = std::max(std::max(x0 - x, x - x1), 0.0f), dy = std::max(std::max(y0 - y, y - y1), 0.0f);
  return sqrtf(dx * dx + dy * dy);
}
inline void build_dim() {
  static const float BOX[4][4] = {{0, 0, 140, 40}, {350, 0, 480, 56}, {0, 425, 130, 480}, {270, 420, 480, 480}};
  for (int j = 0; j < GN; j++)
    for (int i = 0; i < GN; i++) {
      float m = 1;
      for (auto &b : BOX) m = std::min(m, box_dist(i * CELL, j * CELL, b[0], b[1], b[2], b[3]) / 48.0f);
      nodes[j * GN + i].dim = (uint8_t) (255 * (0.16f + 0.84f * smooth(m)));
    }
}

inline int first_step(int s) {  // the steps that can be shown: from now on, without gaps
  int k = std::max(0, std::min(NSTEPS - 1, (int) (now_h() / STEP_H)));
  return k;
}
inline float last_h(int s) {
  int k = first_step(s);
  if (!have[s][k]) return -1;
  while (k + 1 < NSTEPS && have[s][k + 1]) k++;
  return k * STEP_H;
}
inline float now_play() { return std::max(0.0f, std::min((NSTEPS - 1) * STEP_H, now_h())); }
inline float lerp_of(const int16_t *v, float h) {
  float q = std::max(0.0f, std::min(NSTEPS - 1.001f, h / STEP_H));
  int k = (int) q;
  if (v[k] == GAP) return GAP;
  return v[k + 1] == GAP ? v[k] : v[k] + (v[k + 1] - v[k]) * (q - k);
}

// Mixes two steps into flow8 (and with the flow before a jump), then sets the nodes for a frame of dt seconds.
PV_HOT void mix_bytes(const uint8_t *a, const uint8_t *b, int f, uint8_t *to, int n) {
  for (int i = 0; i < n; i++) to[i] = (a[i] * (256 - f) + b[i] * f + 128) >> 8;
}
PV_HOT void mix_flow(const uint8_t *a, const uint8_t *b, int f, const uint8_t *from, int g, int dt1024) {
  uint8_t *to = flow8;
  Node *nd = nodes;
  const int keep = 256 - g;
  for (int i = 0; i < NODES; i++) {
    int vx = a[i] * (256 - f) + b[i] * f, vy = a[i + NODES] * (256 - f) + b[i + NODES] * f;
    int t = a[i + 2 * NODES] * (256 - f) + b[i + 2 * NODES] * f;
    if (keep) {
      vx = (vx * g >> 8) + from[i] * keep, vy = (vy * g >> 8) + from[i + NODES] * keep;
      t = (t * g >> 8) + from[i + 2 * NODES] * keep;
    }
    to[i] = (vx + 128) >> 8, to[i + NODES] = (vy + 128) >> 8, to[i + 2 * NODES] = t >> 8;
    nd[i].vx = (vx - 32768) * dt1024 >> 8, nd[i].vy = (vy - 32768) * dt1024 >> 8, nd[i].t = t >> 8;
  }
}
inline void jump() { memcpy(frozen, flow8, 3 * NODES), blend = 0; }
// Moves the clock and the flow on; false while there is nothing to show.
inline bool advance(float dt) {
  const int s = set_no();
  const float end = last_h(s), start = now_play();
  if (end < 0) return false;
  if (blend < 1) blend = std::min(1.0f, blend + dt / BLEND_S);
  if (pace == 0 && hold_s <= 0) {
    if (fabsf(play_h - start) > 1) jump();
    play_h = start;
  } else if (hold_s > 0) {
    hold_s -= dt;
    if (hold_s <= 0 && play_h >= end - 0.01f) jump(), play_h = start;
  } else {
    play_h += dt * 24 / DAY_S[pace];
    if (play_h >= end) play_h = end, hold_s = END_HOLD_S;
  }
  play_h = std::max(start, std::min(std::max(start, end), play_h));
  const float q = play_h / STEP_H;
  int k = std::min(NSTEPS - 1, (int) q), k2 = std::min(NSTEPS - 1, k + 1);
  if (!have[s][k2]) k2 = k;
  // a step never goes over 6 rows (127 pixels a second for 45 ms): the two cores count on that
  mix_flow(grid(s, k), grid(s, k2), (int) ((q - k) * 256), frozen, (int) (smooth(blend) * 256),
           (int) (std::min(dt, 0.045f) * 1024));
  return true;
}

// ---- particles ---------------------------------------------------------------------------------------------------
struct Particle {
  uint16_t x, y;      // 1/128 pixel
  uint8_t age, life;  // frames
  uint8_t light, pad;
};
static const int NP = 4600, BAND = 16, NBANDS = H / BAND, RING = 40;
inline Particle *parts = nullptr;
inline uint16_t *order = nullptr;
inline uint16_t band_at[NBANDS + 1];
inline uint8_t *ring = nullptr;    // RING rows of the trail picture, row y at y % RING
inline uint16_t *ring_at = nullptr;  // where that is, for every y
inline uint8_t *trails = nullptr;  // the whole picture, in PSRAM
inline uint32_t seed = 0x2545F491;

PV_HOT void sort_bands() {
  uint16_t n[NBANDS] = {};
  const Particle *p = parts;
  for (int i = 0; i < NP; i++) n[p[i].y >> 11]++;
  uint16_t at = 0;
  for (int b = 0; b < NBANDS; b++) {
    band_at[b] = at;
    at += n[b], n[b] = band_at[b];
  }
  band_at[NBANDS] = at;
  for (int i = 0; i < NP; i++) order[n[p[i].y >> 11]++] = i;
}

PV_HOT void fly_band(const uint16_t *from, const uint16_t *to) {
  uint32_t rn = seed;
  for (; from < to; from++) {
    Particle &p = parts[*from];
    rn ^= rn << 13, rn ^= rn >> 17, rn ^= rn << 5;
    if (p.age >= p.life) {
      p.x = (rn & 0xFFFF) * 61439u >> 16, p.y = (rn >> 16) * 61439u >> 16;
      rn ^= rn << 13, rn ^= rn >> 17, rn ^= rn << 5;
      p.age = 0, p.life = 70 + (rn & 127);
      const int pick = rn >> 8 & 15;  // a few bright streams over many faint ones
      p.light = pick < 2 ? 124 : pick < 6 ? 66 : 30;
      continue;
    }
    const uint32_t gx = p.x * 683u >> 12, gy = p.y * 683u >> 12;  // in cells, 8 bits of fraction
    const int fx = gx & 255, fy = gy & 255;
    const Node *q = nodes + (gy >> 8) * GN + (gx >> 8);
    const int w11 = fx * fy >> 8, w01 = fx - w11, w10 = fy - w11, w00 = 256 - fx - w10;
    const int vx = (q[0].vx * w00 + q[1].vx * w01 + q[GN].vx * w10 + q[GN + 1].vx * w11) >> 8;
    const int vy = (q[0].vy * w00 + q[1].vy * w01 + q[GN].vy * w10 + q[GN + 1].vy * w11) >> 8;
    const int dx = (vx + (int) (rn & 7)) >> 3, dy = (vy + (int) (rn >> 3 & 7)) >> 3;
    const int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, far = ax > ay ? ax : ay;
    int light = p.light * q->dim >> 8;
    const int left = p.life - p.age;
    if (p.age < 16) light = light * p.age >> 4;
    if (left < 32) light = light * left >> 5;
    p.age++;
    const int n = (far + 127) >> 7;
    if (n) {
      // the light of a step is spread over its length, so slow and fast streams are equally bright lines
      const int len = far + ((ax < ay ? ax : ay) * 3 >> 3), each = light * len / n;
      const int sx = (dx << 8) / n, sy = (dy << 8) / n;
      int cx = p.x << 8, cy = p.y << 8;
      for (int k = 0; k < n; k++) {
        cx += sx, cy += sy;
        const int x = cx >> 8, y = cy >> 8, ix = x >> 7, iy = y >> 7;
        if ((unsigned) ix >= W - 1 || (unsigned) iy >= H - 1) break;
        const int u = (x & 127) >> 3, v = (y & 127) >> 3;
        const int b11 = u * v, b01 = (u << 4) - b11, b10 = (v << 4) - b11, b00 = 256 - (u << 4) - b10;
        uint8_t *r0 = ring + ring_at[iy] + ix, *r1 = ring + ring_at[iy + 1] + ix;
        const int noise = rn >> 17;
        int o = r0[0] + ((each * b00 + noise) >> 15);
        r0[0] = o > 127 ? 127 : o;
        o = r0[1] + ((each * b01 + noise) >> 15);
        r0[1] = o > 127 ? 127 : o;
        o = r1[0] + ((each * b10 + noise) >> 15);
        r1[0] = o > 127 ? 127 : o;
        o = r1[1] + ((each * b11 + noise) >> 15);
        r1[1] = o > 127 ? 127 : o;
      }
    }
    const int nx = p.x + dx, ny = p.y + dy;
    if ((unsigned) nx >= 61440u || (unsigned) ny >= 61440u) p.age = p.life;
    else p.x = nx, p.y = ny;
  }
  seed = rn;
}
inline void scatter() {
  for (int i = 0; i < NP; i++) {
    Particle &p = parts[i];
    p.x = rnd() % 61440, p.y = rnd() % 61440, p.age = p.life = 0;
    p.life = 1 + rnd() % 60, p.light = 0;
  }
}

// ---- rows of colour -------------------------------------------------------------------------------------------------
static const int GC = 8, GG = W / GC;   // the glow: one value for every 8 x 8 pixels
inline uint8_t *glow = nullptr;         // [GG][GG], 0..127
inline uint32_t *gather = nullptr;      // light collected for the next glow, two 16-bit halves a cell
// The 16 rows of a band are coloured in two strips: the first HELP by core 1, which has the time, the rest by core 0.
// The strips at work side by side are then always in different rows of glow cells.
static const int HELP = 10;
struct Bench {                          // what one core needs to colour a strip
  uint16_t *strip;
  uint8_t *glow, *temp;                 // for every 4 pixels of a pair of rows
};
inline Bench bench[2];

PV_HOT void row_tables(int y, const Bench &on) {
  int line[GN];
  {  // temperature, 0..36720
    const int j = y / CELL, r = y - j * CELL;
    const Node *a = nodes + j * GN, *b = a + GN;
    for (int i = 0; i < GN; i++) line[i] = a[i].t * (CELL - r) + b[i].t * r;
    uint8_t *o = on.temp;
    int nudge = y & 2 ? 380 : 0;  // half a colour step on alternate blocks hides the edges between steps
    for (int i = 0; i < GN - 1; i++) {
      const int p = line[i], q = line[i + 1];
      for (int k = 2; k < CELL; k += 4, nudge ^= 380) *o++ = (uint32_t) (p * (CELL - k) + q * k + nudge) * 1342u >> 20;
    }
  }
  int g[GG];
  const int fy = y + 1 - GC / 2, j = fy < 0 ? 0 : fy / GC, r = fy < 0 ? 0 : fy & (GC - 1);
  const uint8_t *a = glow + j * GG, *b = j < GG - 1 ? a + GG : a;
  for (int i = 0; i < GG; i++) g[i] = a[i] * (GC - r) + b[i] * r;
  uint8_t *o = on.glow;
  for (int i = 0; i < GG; i++) {
    const int c = g[i] * 3;
    *o++ = (c + g[i ? i - 1 : 0]) >> 5, *o++ = (c + g[i < GG - 1 ? i + 1 : i]) >> 5;
  }
}
// Colours one row of trails, adds it to the next glow and fades it. `fade` holds the same small number in all bytes.
PV_HOT void colour_row(uint32_t *t, uint16_t *out, const Bench &on, const uint16_t *even, const uint16_t *odd, uint32_t fade,
                       uint32_t *sum) {
  const uint32_t TOP = 0x80808080u;
  const uint8_t *g = on.glow, *h = on.temp;
  uint32_t *o = (uint32_t *) out;
  for (int x = 0; x < W / 4; x++) {
    uint32_t w = *t, m = w + *g++ * 0x01010101u;
    const int c = *h++ * LN;
    const uint16_t *a = even + c, *b = odd + c;
    o[0] = a[m >> 2 & 63] | (uint32_t) b[m >> 10 & 63] << 16;
    o[1] = a[m >> 18 & 63] | (uint32_t) b[m >> 26] << 16;
    o += 2;
    if (w) {
      sum[x >> 1] += (w & 0x00FF00FFu) + (w >> 8 & 0x00FF00FFu);
      w = (w | TOP) - fade;           // bytes that fall below zero lose their top bit
      m = w & TOP;
      *t = w & (m - (m >> 7));
    }
    t++;
  }
}
PV_HOT void spread_glow() {
  // two rounds of 1 2 1 each way, and a little of the glow before it, so it breathes instead of flickering
  static int line[GG];
  uint16_t *v = (uint16_t *) gather;  // the sums are folded in place, one number a cell
  for (int i = 0; i < GG * GG; i++) {
    const uint32_t s = gather[i];
    v[i] = (s & 0xFFFF) + (s >> 16);  // up to 8128
  }
  for (int round = 0; round < 2; round++) {
    for (int y = 0; y < GG; y++) {
      uint16_t *r = v + y * GG;
      int l = r[0], c = r[0];
      for (int x = 0; x < GG; x++) {
        const int n = x < GG - 1 ? r[x + 1] : c;
        r[x] = (l + 2 * c + n) >> 2;
        l = c, c = n;
      }
    }
    for (int x = 0; x < GG; x++) line[x] = v[x];
    for (int y = 0; y < GG; y++) {
      uint16_t *r = v + y * GG;
      const uint16_t *n = y < GG - 1 ? r + GG : r;
      for (int x = 0; x < GG; x++) {
        const int c = r[x];
        r[x] = (line[x] + 2 * c + n[x]) >> 2;
        line[x] = c;
      }
    }
  }
  for (int i = 0; i < GG * GG; i++) {
    const int to = std::min(100, v[i] * 5 >> 9);  // 64 pixels of light to 0..127, at five eighths
    glow[i] = (glow[i] * 7 + to + 4) >> 3;
  }
  memset(gather, 0, GG * GG * 4);
}

// ---- coastlines and the circle at 60 degrees ------------------------------------------------------------------------
inline uint16_t *coast = nullptr;       // x | strength << 9, row by row
inline uint32_t *coast_at = nullptr;    // where each row starts
struct RingDot {
  uint16_t x;
  uint8_t a, turn;  // strength, angle (256 = all the way round)
};
inline RingDot *dots[2] = {};           // a fine circle and a heavy one
inline uint16_t *dots_at[2] = {};
static const int COAST_MAX = 30000, DOTS_MAX = 9000;
inline uint8_t comet[256];              // strength along a comet, head first
inline float turn = 0;
inline uint16_t ring_colour = 0xFFFF;
inline int heavy = 0;
static const int GX0 = 262, GX1 = 470, GY0 = 414, GY1 = 470;  // the graph, bottom right

inline void soft_line(uint8_t *a, float x0, float y0, float x1, float y1, float half) {
  const float dx = x1 - x0, dy = y1 - y0, n2 = std::max(1e-6f, dx * dx + dy * dy), reach = half + 1;
  const int l = std::max(0, (int) (std::min(x0, x1) - reach)), r = std::min(W - 1, (int) (std::max(x0, x1) + reach) + 1);
  const int t = std::max(0, (int) (std::min(y0, y1) - reach)), b = std::min(H - 1, (int) (std::max(y0, y1) + reach) + 1);
  for (int y = t; y <= b; y++)
    for (int x = l; x <= r; x++) {
      float q = ((x - x0) * dx + (y - y0) * dy) / n2;
      q = q < 0 ? 0 : q > 1 ? 1 : q;
      const float ex = x - x0 - q * dx, ey = y - y0 - q * dy, d = half + 0.5f - sqrtf(ex * ex + ey * ey);
      if (d <= 0) continue;
      uint8_t v = d >= 1 ? 127 : (uint8_t) (d * 127);
      if (v > a[y * W + x]) a[y * W + x] = v;
    }
}
inline void build_map() {
  uint8_t *a = (uint8_t *) prev;  // the menu's spare picture, as scratch paper
  memset(a, 0, W * H);
  for (const int16_t *p = pole ? PV_COAST_S : PV_COAST_N; *p;) {
    int n = *p++;
    for (int i = 1; i < n; i++)
      soft_line(a, p[i * 2 - 2] / 16.0f, p[i * 2 - 1] / 16.0f, p[i * 2] / 16.0f, p[i * 2 + 1] / 16.0f, 0.45f);
    p += n * 2;
  }
  for (int y = GY0 - 4; y < H; y++) memset(a + y * W + GX0 - 20, 0, W - GX0 + 20);  // the graph goes there
  uint32_t at = 0;
  for (int y = 0; y < H; y++) {
    coast_at[y] = at;
    for (int x = 0; x < W; x++)
      if (a[y * W + x] > 8 && at < COAST_MAX) coast[at++] = x | a[y * W + x] << 9;
  }
  coast_at[H] = at;
}
inline void build_circles() {
  for (int k = 0; k < 2; k++) {
    const float half = k ? 2.2f : 0.9f;
    int at = 0;
    for (int y = 0; y < H; y++) {
      dots_at[k][y] = at;
      for (int x = 0; x < W; x++) {
        const float dx = x - 240.0f, dy = y - 240.0f, d = half + 0.5f - fabsf(sqrtf(dx * dx + dy * dy) - R60);
        if (d <= 0 || at >= DOTS_MAX) continue;
        dots[k][at++] = {(uint16_t) x, (uint8_t) (std::min(1.0f, d) * 127), (uint8_t) (int) (atan2f(dx, dy) / TAU * 256 + 256)};
      }
    }
    dots_at[k][H] = at;
  }
  for (int i = 0; i < 256; i++) comet[i] = (uint8_t) (22 + 105 * powf(1 - i / 255.0f, 2.2f));
}
// Mixes native 565 colour c into a big-endian pixel, a = 0..32.
__attribute__((always_inline)) inline uint16_t over(uint16_t px_, uint32_t c, uint32_t a) {
  uint32_t p = (uint16_t) (px_ >> 8 | px_ << 8);
  p = (p | p << 16) & 0x07E0F81Fu;
  p = (p + ((c - p) * a >> 5)) & 0x07E0F81Fu;
  p |= p >> 16;
  return (uint16_t) ((p & 0xFFFF) >> 8 | p << 8);
}
inline uint32_t wide(uint16_t c) { return (c | (uint32_t) c << 16) & 0x07E0F81Fu; }
PV_HOT void map_row(int y, uint16_t *out, const uint8_t *light) {
  const uint32_t grey = (0x9D15u | 0x9D15u << 16) & 0x07E0F81Fu;
  for (const uint16_t *p = coast + coast_at[y], *e = coast + coast_at[y + 1]; p < e; p++) {
    const int x = *p & 511;
    // faint, and fainter still under bright streams
    const int a = (*p >> 9) * (140 - light[x]) >> 10;
    if (a > 0) out[x] = over(out[x], grey, a);
  }
  const uint32_t c = (ring_colour | (uint32_t) ring_colour << 16) & 0x07E0F81Fu;
  const int spin = (int) turn;
  const int flip = heavy & 2 ? 0 : 255;
  for (const RingDot *p = dots[heavy & 1] + dots_at[heavy & 1][y], *e = dots[heavy & 1] + dots_at[heavy & 1][y + 1]; p < e; p++) {
    const int a = p->a * comet[((p->turn * 6 - spin) ^ flip) & 255] >> 9;
    if (a) out[p->x] = over(out[p->x], c, a);
  }
}

// ---- lettering over the picture ---------------------------------------------------------------------------------------
// Two strips, top and bottom, one byte a pixel: colour number << 4 | strength. The main loop keeps a still copy in which
// only the pieces that read differently are drawn again; it goes to a spare strip, gets the marker, and is handed over.
static const int TOP_H = 78, BOT_H = 96, BOT_Y = H - BOT_H, OV = W * (TOP_H + BOT_H);
enum Ink { I_BLACK, I_WHITE, I_DIM, I_FAINT, I_AMBER, I_RED, I_BLUE, I_GREEN, I_RAMP };  // I_RAMP.. = 8 hues
inline uint32_t inks[16];
inline uint8_t *overlay[2] = {}, *still = nullptr;
inline std::atomic<int> ov_shown{0};
inline uint8_t *ov = nullptr;  // the one being drawn
inline uint8_t *ov_row(int y) { return y < TOP_H ? ov + y * W : y >= BOT_Y ? ov + (TOP_H + y - BOT_Y) * W : nullptr; }
inline void ov_put(int x, int y, int ink, int a) {
  if (x < 0 || x >= W || y < 0 || y >= H || a <= 0) return;
  uint8_t *r = ov_row(y);
  if (!r) return;
  uint8_t &o = r[x];
  if (ink == I_BLACK) {
    if (o >> 4 == I_BLACK && (o & 15) < a) o = a;
  } else if (o >> 4 == I_BLACK || (o & 15) <= a || o >> 4 == ink) {
    if (o >> 4 == ink && (o & 15) > a) return;
    o = ink << 4 | a;
  }
}
PV_HOT void letter_row(const uint8_t *src, uint16_t *out) {
  const uint32_t *w = (const uint32_t *) src;
  for (int x = 0; x < W; x += 4, w++) {
    if (!*w) continue;
    for (int k = x; k < x + 4; k++) {
      const int v = src[k];
      if (v) out[k] = over(out[k], inks[v >> 4], ((v & 15) * 34 + 8) >> 4);
    }
  }
}

enum Font { BIG, MID, SMALL };
inline const Glyph *font_of(Font f) { return f == BIG ? PV_FONT_BIG : f == MID ? PV_FONT_MID : PV_FONT_SMALL; }
inline const uint8_t *bits_of(Font f) { return f == BIG ? PV_BITS_BIG : f == MID ? PV_BITS_MID : PV_BITS_SMALL; }
inline int glyph_no(char c) {
  const char *p = strchr(PV_CHARS, c);
  return p && c ? (int) (p - PV_CHARS) : 0;
}
inline int width(const std::string &s, Font f) {
  int w = 0;
  for (char c : s) w += font_of(f)[glyph_no(c)].step;
  return w;
}
// Calls put(x, y, strength 1..15) for every inked pixel; y is the line the letters stand on.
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
inline void say(int x, int y, const std::string &s, Font f, int ink, Side side = LEFT) {
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  letters(x, y, s, f, [](int i, int j, int a) {  // a dark edge first, so letters hold over bright streams
    for (int v = -2; v <= 2; v++)
      for (int u = -2; u <= 2; u++) ov_put(i + u, j + v, I_BLACK, a * (abs(u) + abs(v) > 2 ? 4 : 9) >> 4);
  });
  letters(x, y, s, f, [ink](int i, int j, int a) { ov_put(i, j, ink, a); });
}
inline void ov_line(float x0, float y0, float x1, float y1, float half, int ink) {
  const float dx = x1 - x0, dy = y1 - y0, n2 = std::max(1e-6f, dx * dx + dy * dy), reach = half + 1;
  for (int y = (int) (std::min(y0, y1) - reach); y <= (int) (std::max(y0, y1) + reach) + 1; y++)
    for (int x = (int) (std::min(x0, x1) - reach); x <= (int) (std::max(x0, x1) + reach) + 1; x++) {
      float q = ((x - x0) * dx + (y - y0) * dy) / n2;
      q = q < 0 ? 0 : q > 1 ? 1 : q;
      const float ex = x - x0 - q * dx, ey = y - y0 - q * dy, d = half + 0.5f - sqrtf(ex * ex + ey * ey);
      if (d > 0) ov_put(x, y, ink, (int) (std::min(1.0f, d) * 15));
    }
}

// The graph: days -PAST..16 across, mph up.
inline float graph_x(float h) { return GX0 + (h / 24 + PAST) * (GX1 - GX0) / (PAST + 16.0f); }
inline float graph_h(int x) { return ((x - GX0) * (PAST + 16.0f) / (GX1 - GX0) - PAST) * 24; }
inline int graph_lo = 0;
inline float graph_up = 1;
inline float graph_y(float v) { return GY1 - (v - graph_lo) * graph_up; }
inline void draw_graph(int s) {
  const int16_t *line = level == JET ? top_wind[s] : wind[s];  // mean round the circle, or the fastest
  int lo = 0, hi = 20;
  for (int k = 0; k < NSTEPS; k++)
    if (line[k] != GAP) lo = std::min<int>(lo, line[k]), hi = std::max<int>(hi, line[k]);
  for (int k = 0; k < PAST; k++)
    if (past[s][k] != GAP) lo = std::min<int>(lo, past[s][k]), hi = std::max<int>(hi, past[s][k]);
  for (int k = 0; k < band_n[s]; k++) lo = std::min<int>(lo, band_lo[s][k]), hi = std::max<int>(hi, band_hi[s][k]);
  graph_lo = lo, graph_up = (GY1 - GY0) / (float) (hi - lo + 1);
  auto gy = graph_y;
  for (int x = GX0; x <= GX1; x++) {  // the usual range
    float d = (x - GX0) * (PAST + 16.0f) / (GX1 - GX0);
    int k = (int) d;
    if (k + 1 >= band_n[s]) break;
    float a = band_lo[s][k] + (band_lo[s][k + 1] - band_lo[s][k]) * (d - k);
    float b = band_hi[s][k] + (band_hi[s][k + 1] - band_hi[s][k]) * (d - k);
    for (int y = (int) gy(b); y <= (int) gy(a); y++) ov_put(x, y, I_FAINT, 5);
  }
  const float zero = gy(0);
  for (int x = GX0; x <= GX1; x++) ov_put(x, (int) zero, I_WHITE, 9);
  say(GX0 - 4, (int) zero + 6, "0", SMALL, I_DIM, RIGHT);
  float px_ = -1, py = 0;
  for (int k = 0; k < PAST; k++) {
    if (past[s][k] == GAP) {
      px_ = -1;
      continue;
    }
    float x = graph_x((k - PAST + 0.5f) * 24), y = gy(past[s][k]);
    if (px_ >= 0) ov_line(px_, py, x, y, 0.6f, I_DIM);
    px_ = x, py = y;
  }
  const bool summer = codes[s][0] == 'E';
  for (int k = 0; k < NSTEPS; k++) {
    if (line[k] == GAP) {
      px_ = -1;
      continue;
    }
    float x = graph_x(k * STEP_H), y = gy(line[k]);
    const bool under = line[k] < 0 && !summer;
    if (under)
      for (int j = (int) zero + 1; j <= (int) y; j++) ov_put((int) x, j, I_RED, 9), ov_put((int) x + 1, j, I_RED, 9);
    if (px_ >= 0) ov_line(px_, py, x, y, 0.9f, under ? I_RED : I_WHITE);
    px_ = x, py = y;
  }
}
inline void draw_marker(int s, float h) {
  const float v = lerp_of(level == JET ? top_wind[s] : wind[s], h);
  if (v == GAP) return;
  const float x = graph_x(h), y = graph_y(v);
  for (int j = GY0 - 4; j <= GY1 + 4; j++) ov_put((int) x, j, I_AMBER, 9);
  for (int j = -4; j <= 4; j++)
    for (int i = -4; i <= 4; i++) {
      float d = 4.2f - sqrtf(i * i + j * j);
      if (d > 0) ov_put((int) x + i, (int) y + j, I_AMBER, (int) (std::min(1.0f, d) * 15));
    }
}

inline int day_index(float h) { return h < midnight_h ? 0 : 1 + (int) ((h - midnight_h) / 24); }
struct StateWord {
  char code;
  const char *word;
  uint8_t ink;
};
static const StateWord STATES[] = {{'S', "STRONG", I_BLUE},  {'A', "AVERAGE", I_WHITE}, {'W', "WEAK", I_AMBER},
                                   {'R', "REVERSED", I_RED}, {'F', "REVERSED", I_RED}, {'E', "SUMMER", I_WHITE}};
inline const StateWord *state_at(int s, float h) {
  int k = std::max(0, std::min(NSTEPS - 1, (int) (h / STEP_H + 0.5f)));
  for (auto &w : STATES)
    if (w.code == codes[s][k]) return &w;
  return nullptr;
}
inline void fill_box(int x0, int y0, int x1, int y1, int ink, int a) {
  for (int y = y0; y < y1; y++)
    for (int x = x0; x < x1; x++) {
      uint8_t *r = ov_row(y);
      if (r && x >= 0 && x < W) r[x] = ink << 4 | a;
    }
}
inline bool data_dirty = true;  // the numbers behind the graph have changed
inline void draw_lettering() {
  const int s = set_no();
  const float h = play_h;
  const bool ready = last_h(s) >= 0;
  static std::string was[5];
  // True when a piece has to be drawn again; its box is cleared first.
  auto changed = [](int piece, const std::string &now, int x0, int y0, int x1, int y1) {
    if (was[piece] == now) return false;
    was[piece] = now;
    for (int y = y0; y < y1; y++) memset(ov_row(y) + x0, 0, x1 - x0);
    return true;
  };
  ov = still;
  char t[48];

  if (changed(0, std::to_string(s), 250, 0, W, TOP_H)) {
    say(W - 10, 30, LEVELS[level].high, MID, I_WHITE, RIGHT);
    say(W - 10, 50, POLES[pole], SMALL, I_DIM, RIGHT);
    for (int i = 0; i < 128; i++)  // the temperature colours
      for (int j = 0; j < 5; j++) ov_put(W - 138 + i, 57 + j, I_RAMP + i / 16, 15);
    snprintf(t, sizeof t, "%d*F", LEVELS[level].cold);
    say(W - 138, 76, t, SMALL, I_DIM);
    snprintf(t, sizeof t, "%d*F", LEVELS[level].warm);
    say(W - 10, 76, t, SMALL, I_DIM, RIGHT);
  }

  const float v = ready ? lerp_of(wind[s], h) : GAP;
  const StateWord *w = ready ? state_at(s, h) : nullptr;
  std::string date, when, alert, word, number;
  int date_ink = I_WHITE, alert_ink = I_RED;
  if (!ready) {
    const bool none = status == "NO DATA";
    date = !rx_ms ? "WAITING FOR PC" : none ? "NO DATA" : "LOADING";
    if (none) date_ink = I_RED;
  } else {
    const int d = day_index(h), today = day_index(now_play());
    if (d < ndays) date = day_names[d];
    when = h - now_play() < 3 ? "NOW" : d <= today ? "TODAY" : d - today == 1 ? "IN 1 DAY" : "IN " + std::to_string(d - today) + " DAYS";
    if (now_h() > 36) {
      alert = "FORECAST " + std::to_string((int) (now_h() / 24 + 0.5f)) + " DAYS OLD", alert_ink = I_AMBER;
    } else if (w && w->code == 'R' && level == 0) {
      alert = "MAJOR WARMING";  // by definition only at 10 hPa and in winter; the spring turn to summer winds (F) is not one
    }
    if (level == JET) {
      word = std::to_string((int) lroundf(std::max(0.0f, lerp_of(top_wind[s], h)))) + " MPH";
      number = "FASTEST WIND";
    } else if (v != GAP) {
      if (w) word = w->word;
      number = std::to_string((int) lroundf(v)) + " MPH AT 60*" + (pole ? "S" : "N");
    }
  }
  if (changed(1, date + "|" + when + "|" + alert, 0, 0, 250, TOP_H)) {
    say(10, 32, date, MID, date_ink);
    say(10, 54, when, SMALL, I_DIM);
    say(10, 74, alert, SMALL, alert_ink);
  }
  const int split = GX0 - 20;  // the graph's box starts here
  if (changed(2, word, 0, BOT_Y, split, 452)) {
    const int ink = w && level != JET ? w->ink : I_WHITE;
    if (ink == I_RED) {
      fill_box(6, 412, 20 + width(word, BIG), 451, I_RED, 15);
      letters(12, 446, word, BIG, [](int i, int j, int a) {
        if (a > 7) ov_row(j)[i] = I_WHITE << 4 | 15;
      });
    } else {
      say(10, 446, word, BIG, ink);
    }
  }
  if (changed(3, number, 0, 452, split, H)) say(10, 468, number, SMALL, I_WHITE);
  if (data_dirty) was[4].clear(), data_dirty = false;
  if (changed(4, std::to_string(s) + (ready ? " ready" : " empty"), split, BOT_Y, W, H) && ready) {
    draw_graph(s);
    if (!notes[s].empty()) say(GX1, GY0 - 8, notes[s], SMALL, notes[s][2] == 'V' ? I_RED : I_GREEN, RIGHT);
  }

  ov = overlay[1 - ov_shown];
  memcpy(ov, still, OV);
  if (ready) draw_marker(s, h);
  ov_shown = 1 - ov_shown;
}

// ---- a frame ---------------------------------------------------------------------------------------------------------
inline void flush(int y, int rows, const uint16_t *strip) {
#ifdef ESP_PLATFORM
  panel->draw_pixels_at(0, y, W, rows, (const uint8_t *) strip, esphome::display::COLOR_BITNESS_565, true);
#else
  for (int i = 0; i < W * rows; i++) buf[y * W + i] = swap16(strip[i]);
#endif
}
inline float fade_due = 0;
static const float TRAIL_S = 2.3f;  // how long the brightest light lasts
PV_HOT void paint_rows(int y0, int y1, uint32_t fade, const Bench &on) {
  const uint8_t *letters_ = overlay[ov_shown];
  for (int y = y0; y < y1; y++) {
    uint8_t *r = ring + ring_at[y];
    uint16_t *out = on.strip + (y - y0) * W;
    if (!(y & 1)) row_tables(y, on);
    const uint16_t *even = lut + (y & 1 ? 3 : 0) * TN * LN, *odd = lut + (y & 1 ? 1 : 2) * TN * LN;
    colour_row((uint32_t *) r, out, on, even, odd, fade, gather + (y / GC) * GG);
    map_row(y, out, r);
    if (y < TOP_H) letter_row(letters_ + y * W, out);
    else if (y >= BOT_Y) letter_row(letters_ + (TOP_H + y - BOT_Y) * W, out);
    memcpy(trails + y * W, r, W);
  }
  flush(y0, y1 - y0, on.strip);
}
// Colouring is most of the work, so the other core does over half of it while this one goes on to the next band. The
// ring is long enough, and a particle's step short enough, that the two never touch the same rows.
inline int help_y = 0;
inline uint32_t help_fade = 0;
inline bool helping = false;
inline void help_now() { paint_rows(help_y, help_y + HELP, help_fade, bench[1]); }
#ifdef ESP_PLATFORM
inline TaskHandle_t painter = nullptr, helper = nullptr;
inline void helper_task(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    help_now();
    xTaskNotifyGive(painter);
  }
}
#endif
inline void help_start(int y, uint32_t fade) {
  help_y = y, help_fade = fade, helping = true;
#ifdef ESP_PLATFORM
  xTaskNotifyGive(helper);
#endif
}
inline void help_wait() {
  if (!helping) return;
#ifdef ESP_PLATFORM
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
#else
  help_now();  // as late as it can come on the screen
#endif
  helping = false;
}
inline void bring_rows(int y0, int y1) {
  for (int y = std::max(0, y0); y < std::min(H, y1); y++) memcpy(ring + ring_at[y], trails + y * W, W);
}
inline void paint(float dt) {
  const int s = set_no();
  const bool live = advance(dt);
  const float v = live ? lerp_of(wind[s], play_h) : 0;
  const StateWord *w = live ? state_at(s, play_h) : nullptr;
  const char code = w ? w->code : '-';
  // the comets go round as fast as a stream in the mean wind would (the PC's GAIN and POWER)
  const float ms = fabsf(v) / 2.237f, px_s = 6.4f * powf(std::max(ms, 0.01f), 0.6f);
  turn += (v < 0 ? -1 : 1) * px_s * dt / R60 / TAU * 256 * 6;
  while (turn < 0) turn += 256;
  while (turn >= 256) turn -= 256;
  const bool reversed = code == 'R' || code == 'F';
  heavy = (reversed ? 1 : 0) | (v < 0 ? 2 : 0);
  ring_colour = reversed ? hex(0xFF3A30) : code == 'W' ? hex(0xFFC070) : hex(0xFFFFFF);
  fade_due += 127 / TRAIL_S * dt;
  const int fade = std::min(60, (int) fade_due);
  fade_due -= fade;
  if (live) sort_bands();
  bring_rows(0, BAND / 2);
  for (int b = 0; b <= NBANDS; b++) {
    const int y = b * BAND;
    if (b < NBANDS) {
      bring_rows(y + BAND / 2, y + BAND * 3 / 2);
      if (live) fly_band(order + band_at[b], order + band_at[b + 1]);
    }
    help_wait();
    if (b < NBANDS) help_start(y, fade * 0x01010101u);
    if (b) paint_rows(y - BAND + HELP, y, fade * 0x01010101u, bench[0]);
  }
  spread_glow();
}
inline void clear_picture() {
  memset(trails, 0, W * H), memset(glow, 0, GG * GG), memset(gather, 0, GG * GG * 4);
  scatter();
}

// ---- menu ---------------------------------------------------------------------------------------------------------------
inline bool menu = false, menu_dirty = false;
inline uint32_t menu_ms = 0;
inline void menu_text(int x, int y, const std::string &s, Font f, uint16_t c, Side side = LEFT) {
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  letters(x, y, s, f, [c](int i, int j, int a) { put(i, j, mix(get(i, j), c, a / 15.0f)); });
}
struct Box {
  int x, y, w, h;
  bool hit(int px_, int py) const { return px_ >= x && px_ < x + w && py >= y && py < y + h; }
};
inline Box level_box(int i) { return {16, 46 + i * 56, 448, 50}; }
inline Box pole_box(int i) { return {16 + i * 228, 250, 220, 50}; }
inline Box pace_box(int i) { return {16 + i * 114, 342, 106, 50}; }
inline void draw_menu() {
  fill(hex(0x080A12));
  const uint16_t white = hex(0xFFFFFF), grey = hex(0x98A2B4), cell = hex(0x161B29), on = hex(0x2C3A5C);
  auto button = [&](Box b, const char *s, bool lit, Font f) {
    rect(b.x, b.y, b.w, b.h, lit ? on : cell);
    if (lit) rect(b.x, b.y, 4, b.h, hex(0x5FD0FF));
    menu_text(b.x + b.w / 2, b.y + b.h / 2 + (f == MID ? 9 : 7), s, f, lit ? white : hex(0xC4CAD8), MIDDLE);
  };
  menu_text(16, 34, "HEIGHT", SMALL, grey);
  for (int i = 0; i < NLEV; i++) {
    const Box b = level_box(i);
    button(b, LEVELS[i].name, i == level, MID);
    menu_text(b.x + b.w - 16, b.y + b.h / 2 + 7, LEVELS[i].hpa, SMALL, grey, RIGHT);
  }
  menu_text(16, 238, "POLE", SMALL, grey);
  for (int i = 0; i < 2; i++) button(pole_box(i), POLES[i], i == pole, MID);
  menu_text(16, 330, "FORECAST", SMALL, grey);
  for (int i = 0; i < NPACE; i++) button(pace_box(i), PACES[i], i == pace, SMALL);
  if (!run_name.empty()) menu_text(16, 430, "RUN: " + run_name, SMALL, grey);
  menu_text(16, 456, "GREY BAND: USUAL RANGE SINCE 1979", SMALL, grey);
}

// ---- touch and the two loops ---------------------------------------------------------------------------------------------
inline volatile bool ui_wants = false;
#ifdef ESP_PLATFORM
inline SemaphoreHandle_t mtx = nullptr;
struct Lock {
  Lock() {
    ui_wants = true;
    xSemaphoreTake(mtx, portMAX_DELAY);
  }
  ~Lock() {
    xSemaphoreGive(mtx);
    ui_wants = false;
  }
};
#else
struct Lock {
  Lock() {}
};
#endif

inline void show(int lev, int pol) {
  Lock lock;
  const bool turned = pol != pole;
  level = lev, pole = pol;
  if (turned) build_map(), clear_picture();
  jump();
  strip_dirty = true;
  save();
}
inline void go_to(float h, float stay) {
  Lock lock;
  const float end = last_h(set_no());
  if (end < 0) return;
  jump();
  play_h = std::max(now_play(), std::min(end, h)), hold_s = stay;
  strip_dirty = true;
}
inline void open_menu(bool open) {
  Lock lock;
  menu = menu_dirty = open;
  menu_ms = esphome::millis();
  strip_dirty = true;
}
inline void menu_tap(int x, int y) {
  menu_ms = esphome::millis();
  for (int i = 0; i < NLEV; i++)
    if (level_box(i).hit(x, y)) return show(i, pole), open_menu(false);
  for (int i = 0; i < 2; i++)
    if (pole_box(i).hit(x, y)) return show(level, i), open_menu(false);
  for (int i = 0; i < NPACE; i++)
    if (pace_box(i).hit(x, y)) {
      pace = i, hold_s = 0, menu_dirty = true;
      return save();
    }
  open_menu(false);
}
inline bool scrubbing = false;
inline void handle_touch() {
  if (!menu && pressing() && px::touch.down_y >= GY0 - 12 && px::touch.down_x >= GX0 - 10) {  // along the graph
    const float h = graph_h(px::touch.x);
    if (!scrubbing || fabsf(h - play_h) > 2) {
      Lock lock;
      const float end = last_h(set_no());
      if (!scrubbing) jump();
      if (end >= 0) play_h = std::max(now_play(), std::min(end, h)), hold_s = STAY_S;
      strip_dirty = true;
    }
    scrubbing = true;
    return;
  }
  if (scrubbing) {
    scrubbing = false, pending = NONE;
    return;
  }
  Event e = poll();
  if (e == NONE) return;
  if (menu) {
    if (e == TAP) menu_tap(event_x, event_y);
    else if (e != HOLD) open_menu(false);
    return;
  }
  if (e == HOLD) open_menu(true);
  else if (e == TAP) show((level + 1) % NLEV, pole);
  else if (e == SWIPE_LEFT) go_to(play_h + 24, STAY_S);
  else if (e == SWIPE_RIGHT) go_to(play_h - 24, STAY_S);
  else go_to(0, pace ? 5 : 0);
}

inline uint32_t frames = 0, paint_us = 0;
#ifdef ESP_PLATFORM
static const uint32_t FRAME_US = 33000;  // 30 frames a second at most
inline void paint_task(void *) {
  uint32_t last = esphome::micros(), rested = last;
  for (;;) {
    uint32_t now = esphome::micros();
    if (ui_wants || menu || now - last < FRAME_US) {
      vTaskDelay(1);
      rested = esphome::micros();
      if (menu) last = rested;
      continue;
    }
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (!menu) {
      paint(std::min(0.1f, (now - last) * 1e-6f));
      frames++;
      paint_us = (paint_us * 7 + (esphome::micros() - now)) / 8;
    }
    xSemaphoreGive(mtx);
    last = now;
    if (esphome::micros() - rested > 200000) vTaskDelay(1), rested = esphome::micros();
  }
}
#endif

inline void update(const std::string &data) {
  std::string f[5];
  rx_ms = std::max<uint32_t>(1, esphome::millis());
  for (size_t p = 0; p < data.size();) {
    size_t end = data.find('\n', p);
    if (end == std::string::npos) end = data.size();
    if (end - p > 2 && data[p] == 'f' && data[p + 1] == '\t') {  // a grid, straight from the message
      const char *c = data.c_str() + p + 2;
      char *q;
      int s = strtol(c, &q, 10), k = strtol(q + 1, &q, 10);
      size_t at = q + 1 - data.c_str();
      if (s >= 0 && s < NSETS && k >= 0 && k < NSTEPS && at < end &&
          unbase64(data.c_str() + at, end - at, grid(s, k), 3 * NODES) == 3 * NODES)
        have[s][k] = true;
      if (k == first_step(s)) strip_dirty = true;
      p = end + 1;
      continue;
    }
    int n = split(data.substr(p, end - p), f, 5);
    p = end + 1;
    Lock lock;
    strip_dirty = data_dirty = true;
    const int s = n > 1 ? atoi(f[1].c_str()) : 0;
    if (f[0] == "run" && n > 1) take_run(strtoul(f[1].c_str(), nullptr, 10));
    else if (f[0] == "now" && n > 1) now_base = s / 10.0f, now_at = esphome::millis();
    else if (f[0] == "days" && n > 2) {
      midnight_h = atof(f[1].c_str());
      ndays = each_item(f[2], ';', 18, [](int i, const std::string &v) { day_names[i] = v; });
    } else if (f[0] == "info" && n > 2) status = f[1], run_name = f[2];
    else if (s < 0 || s >= NSETS) continue;
    else if (f[0] == "wind" && n > 3) {
      take_numbers(f[2], wind[s], NSTEPS);
      for (int k = 0; k < NSTEPS; k++) codes[s][k] = k < (int) f[3].size() ? f[3][k] : '-';
    } else if (f[0] == "max" && n > 2) take_numbers(f[2], top_wind[s], NSTEPS);
    else if (f[0] == "past" && n > 2) take_numbers(f[2], past[s], PAST);
    else if (f[0] == "band" && n > 2) {
      band_n[s] = each_item(f[2], ',', PAST + 18, [s](int i, const std::string &v) {
        band_lo[s][i] = atoi(v.c_str());
        size_t c = v.find(':');
        band_hi[s][i] = c == std::string::npos ? band_lo[s][i] : atoi(v.c_str() + c + 1);
      });
    } else if (f[0] == "note" && n > 2) notes[s] = f[2];
  }
}

inline std::string report() { return "v" + std::to_string(set_no()); }

inline void frame() {
  handle_touch();
  const uint32_t now = esphome::millis();
  if (menu) {
    if (now - menu_ms > 60000) return open_menu(false);
    if (menu_dirty) {
      memset(prev, 0xA5, W * H * 2);  // the panel holds the picture, not the last menu
      draw_menu();
      present();
      menu_dirty = false;
    }
    return;
  }
  // The lettering follows the clock: again when something on it would read differently, or the marker has moved.
  static float drawn_h = -1;
  static uint32_t drawn_ms = 0;
  if (strip_dirty || fabsf(play_h - drawn_h) > 1.4f || now - drawn_ms > 30000) {
    strip_dirty = false, drawn_h = play_h, drawn_ms = now;
    draw_lettering();
  }
#ifndef ESP_PLATFORM
  static uint32_t last = now;
  paint(std::min(0.1f, (now - last) * 1e-3f));
  last = now;
  frames++;
#else
  static uint32_t rate_ms = 0, f0 = 0;
  if (now - rate_ms >= 20000) {
    ESP_LOGI("polarvortex", "set %d, day %.1f: %.1f frames/s, %.1f ms each, %d streams, internal free %u", set_no(),
             play_h / 24, (frames - f0) * 1000.0f / (now - rate_ms), paint_us / 1000.0f, NP,
             (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    rate_ms = now, f0 = frames;
  }
#endif
}

inline void init() {
  // Most-used first: whatever doesn't fit in internal RAM lands in PSRAM.
  ring = (uint8_t *) fast_alloc(RING * W);
  ring_at = (uint16_t *) fast_alloc((H + 1) * 2);
  for (int y = 0; y <= H; y++) ring_at[y] = y % RING * W;
  for (Bench &b : bench) {
    b.strip = (uint16_t *) fast_alloc((&b == bench ? BAND - HELP : HELP) * W * 2);
    b.glow = (uint8_t *) fast_alloc(W / 4), b.temp = (uint8_t *) fast_alloc(W / 4);
  }
  lut = (uint16_t *) fast_alloc(4 * TN * LN * 2);
  nodes = (Node *) fast_alloc(NODES * sizeof(Node));
  parts = (Particle *) fast_alloc(NP * sizeof(Particle));
  glow = (uint8_t *) fast_alloc(GG * GG);
  order = (uint16_t *) fast_alloc(NP * 2);
  gather = (uint32_t *) fast_alloc(GG * GG * 4);
  trails = (uint8_t *) slow_alloc(W * H);
  store = (uint8_t *) slow_alloc((size_t) NSETS * NSTEPS * 3 * NODES);
  frozen = (uint8_t *) slow_alloc(3 * NODES), flow8 = (uint8_t *) slow_alloc(3 * NODES);
  memset(flow8, 128, 3 * NODES), memset(frozen, 128, 3 * NODES);
  coast = (uint16_t *) slow_alloc(COAST_MAX * 2), coast_at = (uint32_t *) slow_alloc((H + 1) * 4);
  for (int k = 0; k < 2; k++) {
    dots[k] = (RingDot *) slow_alloc(DOTS_MAX * sizeof(RingDot)), dots_at[k] = (uint16_t *) slow_alloc((H + 1) * 2);
    overlay[k] = (uint8_t *) slow_alloc(OV);
  }
  still = (uint8_t *) slow_alloc(OV);
  for (int s = 0; s < NSETS; s++) {
    for (int k = 0; k < NSTEPS; k++) wind[s][k] = top_wind[s][k] = GAP, codes[s][k] = '-';
    for (int k = 0; k < PAST; k++) past[s][k] = GAP;
  }
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save v{};
  if (pref.load(&v) && v.magic == MAGIC) level = v.level % NLEV, pole = v.pole % 2, pace = v.pace % NPACE;
  static const uint32_t COLOURS[I_RAMP] = {0x000000, 0xFFFFFF, 0xB4BED0, 0x8FA0C0, 0xFFB547, 0xFF3A30, 0x6CC8FF, 0x6BE08A};
  for (int i = 0; i < I_RAMP; i++) inks[i] = wide(hex(COLOURS[i]));
  for (int i = 0; i < 8; i++) {
    float h[3];
    hue((i + 0.5f) / 8, h);
    uint32_t c = 0;
    for (int k = 0; k < 3; k++) c = c << 8 | (uint32_t) (255 * (1 - expf(-1.3f * h[k])));
    inks[I_RAMP + i] = wide(hex(c));
  }
  build_lut();
  build_dim();
  build_circles();
  build_map();
  scatter();
#ifdef ESP_PLATFORM
  mtx = xSemaphoreCreateMutex();
  // The helper first, as the painter calls it at once. It goes above the main loop, which shares its core: its bursts
  // are short and the picture waits for them.
  xTaskCreatePinnedToCore(helper_task, "polarvortex2", 3072, nullptr, 2, &helper, 1);
  xTaskCreatePinnedToCore(paint_task, "polarvortex", 6144, nullptr, 1, &painter, 0);
#endif
}

}  // namespace polarvortex
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
