// Flight Patterns: every airliner over a region as a moving point of light whose trail draws the air routes. Orange
// near the ground, blue at cruising height, white where many cross. After Aaron Koblin's piece of the same name.
//
// Three phases: a quick run-in of the last hour and a half, NOW (planes glide on in real time), and the replay of the
// last 1, 6 or 24 hours, which ends at now and starts over. Settings are on the page that opens on hold.
//
// The PC (companion/sensecap/flightpatterns.py) works out the flights and sends them as slices: everything that moves
// between two snapshots of the sky, one 12-byte piece of curve per plane, already in screen pixels:
//   word 0: x0, y0 (12 bits each, quarter pixels + 272), height at the start and end (4 bits each, 800 m steps)
//   word 1: x1, y1, then 3 + 3 bits: the eighths of the slice before the plane appears and after it is gone,
//           and 2 bits: 1 = out of reach of the receivers, place estimated
//   word 2: the curve's direction at each end, four signed bytes in 2^-(shift - 1) pixels
// Lines, tab-separated (one or more a message):
//   S view id start seconds pieces planes flags shift hub offset data   part of a slice; data in picture.h's 6-bit text
//   L view id,id,...      the slices that make up the region now; any other is dropped
//   I view newest utcoffset zone now status     N count,count,...   planes now in each region
//   T name who facts id:piece,id:piece,...      the card of the plane tapped, and where it is in later slices
// The screen reports "v<region> l<loop> m<KB for slices> b<boot> n<slices held> k<slice>:<piece tapped>".
//
// Trails are two bytes a pixel, blue light and orange light, each the logarithm of its brightness: fading is then a
// plain subtraction that stays even down to the faintest glow. The fresh part fades in about an hour and a quarter, the
// last faint part ten times slower, so busy routes stay on the map as a web. Core 0 moves the planes and draws their
// trails; then both cores put the picture together, a strip of rows at a time in internal RAM.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "esphome/core/preferences.h"
#include "flightpatterns_map.h"
#include "flightpatterns_font.h"
#ifdef ESP_PLATFORM
#include "esphome/core/log.h"
#include "esp_attr.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
// Compiled -O2 with the inner loops in IRAM: flash code runs through a cache the display shares.
#define FP_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define FP_HOT inline
#endif
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <vector>

namespace flightpatterns {

static const int W = 480, MH = 416, STRIP = 8, BLOCKS = W / 8;
static const int MAX_HEADS = 16000;  // pieces a slice; the PC keeps to it
static const int LOOPS = 4;
static const int LOOP_H[LOOPS] = {0, 1, 6, 24};

// ---- memory ------------------------------------------------------------------------------------------------
inline void *slow_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {  // internal RAM while there is room, keeping a reserve for Wi-Fi and the API
#ifdef ESP_PLATFORM
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 55000) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
      memset(p, 0, n);
      return p;
    }
  }
#endif
  return slow_alloc(n);
}

// ---- slices ------------------------------------------------------------------------------------------------
struct Slice {
  uint32_t id = 0, t0 = 0;
  int dur = 0, n = 0, count = 0, flags = 0, shift = 0;
  uint32_t got = 0;         // bytes received
  char hub[32] = "";
  uint32_t *data = nullptr;  // 3 words a piece, in PSRAM
  bool whole() const { return got >= (uint32_t) n * 12; }
  uint32_t end() const { return t0 + dur; }
};
inline std::vector<Slice> slices;  // by start time
inline int region = 0, loop = 3;
inline bool tour = true;
inline uint32_t newest = 0;        // time of the newest snapshot
inline int utc_off = 0;
inline std::string zone = "UTC", status = "WAITING FOR PC";
inline int counts[NR] = {};
inline bool have_counts = false;
inline double clock_base = 0;      // unix time minus millis()/1000, from the PC
inline uint32_t clock_rx = 0;
inline uint32_t room_kb = 0, boot_id = 0;
inline double unix_now() { return clock_base + esphome::millis() / 1000.0; }

// index of the slice that covers time t, or -1
inline int slice_at(double t) {
  for (int i = (int) slices.size() - 1; i >= 0; i--)
    if (slices[i].whole() && t >= slices[i].t0 && t < slices[i].end()) return i;
  return -1;
}

// ---- pictures in memory ------------------------------------------------------------------------------------
inline uint8_t *coast = nullptr;    // class of every map pixel: 0 sea, 1 land, 2-5 coast, 6 off the map
inline uint16_t *trail = nullptr;   // low byte blue light, high byte orange light
inline uint8_t *over = nullptr;     // text over the map: colour in the high four bits, cover in the low four
inline uint8_t over_row[MH] = {};   // rows that have any
// The map is painted in pieces of 32 pixels, a cache line of the trails and of the panel's picture, and only those
// that hold light, held some in the last frame or are due for a change of daylight. External memory is what limits
// the frame rate here.
static const int PIECES = W / 32;
static const uint32_t ALL = (1u << PIECES) - 1;
inline std::atomic<uint32_t> occupied[MH] = {};  // pieces whose trail may hold light
inline uint16_t shown[MH] = {};     // pieces with light in the panel's picture
inline uint8_t stale[MH] = {};      // rows to paint whole, because their words or the map changed
struct Head {
  int16_t x, y;                     // 1/4 pixel
  uint8_t h, kind;                  // height 0..15; 0 estimated, 1 heard, 2 heard and flashing
};
inline Head *loose = nullptr, *heads[2] = {};
inline uint16_t *row_at[2] = {};    // first head of each row in the sorted list
inline int16_t *last = nullptr;     // where each piece's trail has got to, 1/16 pixel
static const int16_t GONE = -32768;

// ---- light ------------------------------------------------------------------------------------------------
// A light value holds red, green and blue as 9 bits each with a spare bit above, so sums can be capped cheaply.
static const float FULL = 150.0f;   // light that gives 63 % of full brightness
static const int OCT = 26;          // steps of a trail byte that double its light
static const int FRESH = 150, WEB = 62;  // a new trail; where the slow fading starts
static const float WARM[3] = {1.0f, 0.36f, 0.08f}, COOL[3] = {0.13f, 0.62f, 1.0f};
struct Luts {
  uint32_t cool[256], warm[256];    // trail byte to light
  uint32_t red[512], green[512], blue[512];  // light to 5 or 6 bits with 4 more for dithering
  uint32_t dither[4][4];
  uint32_t ground[32 * 8];          // day level and class to light
  uint16_t ground565[4 * 32 * 8 * 4];  // row phase, day level, class, column phase: ready for the panel
  uint8_t add[17][256];             // trail byte after another 0..16 sixteenths of a fresh trail
  uint32_t head[3][16][16];         // kind, height, weight
  uint8_t sprite[16][25];           // head shape at quarter-pixel offsets
};
inline Luts *lut = nullptr;
inline uint32_t pack(float r, float g, float b) {
  auto q = [](float v) { return (uint32_t) std::min(511.0f, std::max(0.0f, v + 0.5f)); };
  return q(r) << 20 | q(g) << 10 | q(b);
}
inline uint32_t sum(uint32_t a, uint32_t b) {
  uint32_t s = a + b, o = s & 0x20080200u;
  return o ? (s & ~o) | (o - (o >> 9)) : s;
}
inline uint16_t swap16(uint16_t v) { return (uint16_t) (v >> 8 | v << 8); }
inline uint16_t to565(uint32_t v, uint32_t d) {
  uint32_t s = lut->red[v >> 20] + lut->green[v >> 10 & 511] + lut->blue[v & 511] + d;
  return (uint16_t) ((s >> 13 & 0xF800) | (s >> 9 & 0x07E0) | (s >> 4 & 0x1F));
}
inline float smooth(float a, float b, float x) {
  x = std::min(1.0f, std::max(0.0f, (x - a) / (b - a)));
  return x * x * (3 - 2 * x);
}

inline void build_luts() {
  Luts &L = *lut;
  for (int v = 0; v < 512; v++) {
    float y = std::min(1.0f, (1 - expf(-v / FULL)) / (1 - expf(-3.1f)));
    L.red[v] = (uint32_t) (y * 31 * 16 + 0.5f) << 20;
    L.green[v] = (uint32_t) (y * 63 * 16 + 0.5f) << 10;
    L.blue[v] = (uint32_t) (y * 31 * 16 + 0.5f);
  }
  static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  for (int j = 0; j < 4; j++)
    for (int i = 0; i < 4; i++) {
      uint32_t d = BAYER[j][i];
      L.dither[j][i] = d << 20 | d << 10 | d;
    }
  // day and night on the ground: level 0 is night, 31 full day, with a little warmth where the sun is low
  for (int s = 0; s < 32; s++) {
    float day = smooth(4, 24, s), dusk = smooth(3, 10, s) * (1 - smooth(11, 21, s));
    float sea[3] = {1 + 7 * day + 6 * dusk, 3 + 15 * day + 2 * dusk, 8 + 24 * day};
    float land[3] = {6 + 19 * day + 8 * dusk, 8 + 27 * day + 3 * dusk, 12 + 31 * day};
    float line[3] = {36 + 34 * day + 24 * dusk, 50 + 46 * day + 10 * dusk, 66 + 50 * day};
    for (int c = 0; c < 8; c++) {
      float q = c == 2 ? 0.25f : c == 3 ? 0.5f : c == 4 ? 0.75f : 1, rgb[3];
      for (int i = 0; i < 3; i++) {
        float v = c == 0 ? sea[i] : c == 1 ? land[i] : c < 6 ? (sea[i] + land[i]) / 2 * (1 - q) + line[i] * q : 0;
        rgb[i] = -FULL * logf(1 - v / 255 * 0.955f);
      }
      L.ground[s * 8 + c] = pack(rgb[0], rgb[1], rgb[2]);
      for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) {
          // from the exact colour: nine bits of light are too coarse for the darkest slopes
          float d = BAYER[j][i] / 16.0f;
          auto ch = [&](float v, int top) {
            float y = std::min(1.0f, (1 - expf(-v / FULL)) / (1 - expf(-3.1f)));
            return std::min(top, (int) (y * top + d));
          };
          uint16_t v = (uint16_t) (ch(rgb[0], 31) << 11 | ch(rgb[1], 63) << 5 | ch(rgb[2], 31));
          L.ground565[j * 1024 + s * 32 + c * 4 + i] = swap16(v);
        }
    }
  }
}

// Trail bytes to light. A very busy sky is shown a little darker, as a camera would, so its threads stay apart.
inline void expose(int planes) {
  static int was = -1;
  int step = planes <= 1800 ? 0 : (int) (8 * log2f(planes / 1800.0f));
  if (step == was) return;
  was = step;
  const float e = 118.0f * powf(2.0f, -0.4f * step / 8);
  for (int v = 1; v < 256; v++) {
    // where many trails cross, light grows at half the pace, so the threads still show in the busiest places; the
    // last steps before nothing go out gently instead of stopping at a visible edge
    float a = v > FRESH ? e * powf(2.0f, (v - FRESH) * 0.5f / OCT) : e * powf(2.0f, (v - FRESH) / (float) OCT) * std::min(1.0f, v / 30.0f);
    float deep = 1 - smooth(30, 130, v);  // thin old light is a deeper blue and a redder orange than fresh light
    lut->cool[v] = pack(a * COOL[0], a * COOL[1] * (1 - 0.35f * deep), a * COOL[2]);
    lut->warm[v] = pack(a * WARM[0], a * WARM[1] * (1 - 0.25f * deep), a * WARM[2]);
  }
}
// The parts that depend on how crowded the region's map is.
inline void build_glow(float glow) {
  Luts &L = *lut;
  for (int d = 0; d <= 16; d++)
    for (int v = 0; v < 256; v++) {
      float a = powf(2.0f, v / (float) OCT) - 1, b = powf(2.0f, FRESH / (float) OCT) * glow * d / 16.0f;
      L.add[d][v] = d ? (uint8_t) std::min(255.0f, OCT * log2f(a + b + 1) + 0.5f) : v;
    }
  for (int k = 0; k < 3; k++)
    for (int h = 0; h < 16; h++)
      for (int w = 0; w < 16; w++) {
        float t = std::min(1.0f, h / 12.0f), a = w / 15.0f * (k == 0 ? 130 : k == 1 ? 330 : 900) * glow, c[3];
        // the middle of the point is nearly white, its rim has the colour of the trail
        float white = (k ? 0.55f : 0.2f) * (w / 15.0f);
        for (int i = 0; i < 3; i++) c[i] = a * (white + (1 - white) * (WARM[i] * (1 - t) + COOL[i] * t));
        L.head[k][h][w] = pack(c[0], c[1], c[2]);
      }
  const float core = glow < 0.8f ? 0.4f : 0.75f, rim = glow < 0.8f ? 0.0f : 0.16f;
  for (int p = 0; p < 16; p++)
    for (int j = 0; j < 5; j++)
      for (int i = 0; i < 5; i++) {
        float dx = i - 2 - (p & 3) / 4.0f, dy = j - 2 - (p >> 2) / 4.0f, r2 = dx * dx + dy * dy;
        L.sprite[p][j * 5 + i] = (uint8_t) std::min(15.0f, 15 * (expf(-r2 / core) + rim * expf(-r2 / 3.2f)) + 0.3f);
      }
}

// ---- the sun ------------------------------------------------------------------------------------------------
// Cosine of the angle between the sun and straight up, at every 32nd pixel, for the time shown.
inline float sun_grid[SUN_H][SUN_W];
inline void place_sun(double t) {
  double d = t / 86400.0 - 10957.5;  // days since 2000-01-01 12:00 UTC
  float g = (float) fmod(357.529 + 0.98560028 * d, 360.0) * 0.0174533f, q = (float) fmod(280.459 + 0.98564736 * d, 360.0);
  float l = (q + 1.915f * sinf(g) + 0.020f * sinf(2 * g)) * 0.0174533f, e = 0.40909f;
  float ra = atan2f(cosf(e) * sinf(l), cosf(l)), dec = asinf(sinf(e) * sinf(l));
  float sid = (float) fmod(280.46061837 + 360.98564736629 * d, 360.0) * 0.0174533f, lon = ra - sid;
  float sx = cosf(dec) * cosf(lon), sy = cosf(dec) * sinf(lon), sz = sinf(dec);
  const int8_t *v = REGIONS[region].sun;
  for (int j = 0; j < SUN_H; j++)
    for (int i = 0; i < SUN_W; i++, v += 3) sun_grid[j][i] = (v[0] * sx + v[1] * sy + v[2] * sz) / 127.0f;
}
inline void sun_row(int y, uint8_t *level) {  // one level 0..31 for every 4 pixels
  int j = y >> 5;
  float f = (y & 31) / 32.0f;
  for (int i = 0; i < SUN_W - 1; i++) {
    float a = sun_grid[j][i] + (sun_grid[j + 1][i] - sun_grid[j][i]) * f;
    float b = sun_grid[j][i + 1] + (sun_grid[j + 1][i + 1] - sun_grid[j][i + 1]) * f;
    float s = (a + 0.22f) * 72, step = (b - a) * 9;  // night from 13 degrees below the horizon, day from 12 above
    s += step / 2;
    for (int k = 0; k < 8; k++, s += step) level[i * 8 + k] = (uint8_t) (s < 0 ? 0 : s > 31 ? 31 : s);
  }
}

// ---- moving the planes (core 0) -------------------------------------------------------------------------------
struct Basis {
  int32_t w[4];  // weights of the two ends and the two directions, 14 bits
  int32_t u;     // progress 0..256, -1 when the plane is not there
};
inline Basis *basis = nullptr;  // for each pair of eighths
inline void set_basis(float f) {
  for (int c = 0; c < 64; c++) {
    float a = (c & 7) / 8.0f, b = 1 - (c >> 3) / 8.0f;
    Basis &q = basis[c];
    q.u = -1;
    if (a >= b || f < a || f > b) continue;
    float u = (f - a) / (b - a), u2 = u * u, u3 = u2 * u;
    q.w[0] = (int32_t) ((2 * u3 - 3 * u2 + 1) * 16384), q.w[1] = (int32_t) ((u3 - 2 * u2 + u) * 16384);
    q.w[2] = 16384 - q.w[0], q.w[3] = (int32_t) ((u3 - u2) * 16384);
    q.u = (int32_t) (u * 256);
  }
}
// Place of a piece at the time of the basis, in 1/16 pixel. False when the plane is not there.
inline bool place(const uint32_t *p, int shift, int &x, int &y) {
  const Basis &q = basis[p[1] >> 24 & 63];
  if (q.u < 0) return false;
  const int8_t *m = (const int8_t *) (p + 2);
  const int k = 32 >> shift;
  x = (((int32_t) (p[0] & 4095) * q.w[0] + (int32_t) (p[1] & 4095) * q.w[2]) >> 12) + ((m[0] * q.w[1] + m[2] * q.w[3]) * k >> 14) - 4352;
  y = (((int32_t) (p[0] >> 12 & 4095) * q.w[0] + (int32_t) (p[1] >> 12 & 4095) * q.w[2]) >> 12) + ((m[1] * q.w[1] + m[3] * q.w[3]) * k >> 14) - 4352;
  return true;
}
// Adds half a pixel's length of trail at x, y (1/16 pixel), shared between the four pixels around it.
inline void spark(int x, int y, int cool, int warm) {
  x -= 8, y -= 8;
  const int ix = x >> 4, iy = y >> 4;
  if ((unsigned) ix >= W - 1 || (unsigned) iy >= MH - 1) return;
  const int fx = x & 15, fy = y & 15, w11 = fx * fy >> 4, w[4] = {16 - fx - fy + w11, fx - w11, fy - w11, w11};
  uint16_t *t = trail + iy * W + ix;
  for (int k = 0; k < 4; k++) {
    if (w[k] < 2) continue;
    uint16_t &q = t[(k & 1) + (k >> 1) * W];
    q = (uint16_t) (lut->add[w[k] * cool >> 4][q & 255] | lut->add[w[k] * warm >> 4][q >> 8] << 8);
  }
  const uint32_t bits = 1u << (ix >> 5) | 1u << ((ix + 1) >> 5);
  for (int j = 0; j < 2; j++)
    if ((occupied[iy + j].load() & bits) != bits) occupied[iy + j].fetch_or(bits);
}
inline uint32_t playing_id = 0;
// Moves every plane of a slice to fraction `f` of it, drawing trails on the way, and lists the heads when asked.
FP_HOT int move_planes(const Slice &s, float f, bool fresh, bool draw, int flash_at, int n_heads) {
  set_basis(f);
  const uint32_t *p = s.data;
  int16_t *l = last;
  const int n = std::min(s.n, MAX_HEADS);
  for (int i = 0; i < n; i++, p += 3, l += 2) {
    int x, y;
    if (!place(p, s.shift, x, y)) {
      l[0] = GONE;
      continue;
    }
    const bool est = p[1] >> 30;
    const int u = basis[p[1] >> 24 & 63].u;
    const int h0 = p[0] >> 24 & 15, h1 = p[0] >> 28, h = (h0 * 256 + (h1 - h0) * u + 128) >> 8;
    if (fresh || l[0] == GONE) {
      l[0] = (int16_t) x, l[1] = (int16_t) y;
    } else if (draw) {
      int dx = x - l[0], dy = y - l[1], d = std::max(abs(dx), abs(dy));
      if (d >= 8) {
        const int steps = std::min(64, d >> 3);
        int cool = std::min(16, h * 16 / 11), warm = 16 - cool;
        if (est) cool = cool * 5 >> 4, warm = warm * 5 >> 4;
        for (int k = 1; k <= steps; k++) spark(l[0] + dx * k / steps, l[1] + dy * k / steps, cool, warm);
        l[0] = (int16_t) x, l[1] = (int16_t) y;
      }
    }
    if (n_heads < 0 || n_heads >= MAX_HEADS || x < -32 || y < -32 || x >= (W + 2) * 16 || y >= (MH + 2) * 16) continue;
    int kind = est ? 0 : 1;
    // in real time the planes hardly move, so their lights flash, each at its own moment
    if (kind && flash_at >= 0 && ((flash_at + i * 977) & 2047) < 110) kind = 2;
    loose[n_heads++] = {(int16_t) (x >> 2), (int16_t) (y >> 2), (uint8_t) h, (uint8_t) kind};
  }
  return n_heads;
}
// Sorts the heads by the first row they touch.
FP_HOT void sort_heads(int n, int to) {
  uint16_t *at = row_at[to];
  memset(at, 0, (MH + 8) * 2);
  for (int i = 0; i < n; i++) at[std::min(MH + 5, std::max(0, (loose[i].y >> 2))) + 2]++;
  for (int r = 1; r < MH + 8; r++) at[r] += at[r - 1];
  Head *o = heads[to];
  for (int i = 0; i < n; i++) o[at[std::min(MH + 5, std::max(0, (loose[i].y >> 2))) + 1]++] = loose[i];
}

struct Job {
  double from = 0, to = 0;  // unix time
  bool planes = false;      // whether to move them at all
  int flash_at = -1;
  int out = 0;              // which head list to fill
  float most = 240;         // longest step in seconds
};
inline Job job;
inline uint32_t move_us = 0;
inline void work() {
  uint32_t t0 = esphome::micros();
  double t = job.from;
  int n = 0;
  for (int guard = 0; guard < 400; guard++) {
    int k = slice_at(std::min(t, job.to));
    if (k < 0) break;
    const Slice &s = slices[k];
    bool fresh = s.id != playing_id;
    if (fresh) move_planes(s, (float) ((t - s.t0) / s.dur), true, false, -1, -1), playing_id = s.id;
    double to = std::min(std::min(job.to, (double) s.end()), t + job.most);
    bool done = to >= job.to;
    int got = move_planes(s, (float) ((to - s.t0) / s.dur), false, true, job.flash_at, done ? 0 : -1);
    t = to;
    if (done) {
      n = std::max(0, got);
      break;
    }
  }
  sort_heads(std::max(0, n), job.out);
  move_us = (move_us * 7 + (esphome::micros() - t0)) / 8;
}
void paint_strips(int core);
#ifdef ESP_PLATFORM
inline SemaphoreHandle_t go = nullptr, idle = nullptr;
inline void mover(void *) {
  for (;;) {
    xSemaphoreTake(go, portMAX_DELAY);
    if (job.planes) work();
    paint_strips(1);
    xSemaphoreGive(idle);
  }
}
inline void wait_idle() { xSemaphoreTake(idle, portMAX_DELAY), xSemaphoreGive(idle); }
inline void start_work() { xSemaphoreTake(idle, portMAX_DELAY), xSemaphoreGive(go); }
#else
inline bool ready = false;  // the preview stops, as the device would, when something waits before init has made the task
inline void wait_idle() { if (!ready) abort(); }
inline void start_work() {
  wait_idle();
  if (job.planes) work();
  paint_strips(1);
}
#endif

// ---- putting the picture together (both cores) -------------------------------------------------------------------
struct RowBuf {
  uint32_t trail[W / 2], light[W];
  uint16_t out[W];
  uint8_t level[BLOCKS * 2], lit[BLOCKS];  // daylight, and which blocks of 8 pixels hold light
};
inline RowBuf *rows[2] = {};        // one for each core
inline uint16_t *strip = nullptr;
// Takes `d` from every byte above WEB and `slow` from the others. False when nothing is left.
FP_HOT bool fade_piece(uint32_t *t, int d, int slow) {
  const uint32_t H = 0x80808080u, D = d * 0x01010101u, S = slow * 0x01010101u;
  uint32_t left = 0;
  for (int i = 0; i < 16; i++) {
    const uint32_t v = t[i];
    if (!v) continue;
    uint32_t above = (((v & ~H) + (128 - WEB) * 0x01010101u) | v) & H;  // bytes of at least WEB
    above |= above - (above >> 7);
    const uint32_t take = (D & above) | (S & ~above);
    // subtract byte by byte, stopping at zero
    const uint32_t z = (v | H) - take, keep = (z | v) & H, mask = keep | (keep - (keep >> 7));
    left |= t[i] = (z ^ (~v & H)) & mask;
  }
  return left;
}
// Fetches the trails of the pieces in `here`, faded first when it is the row's turn.
FP_HOT void fetch_trails(RowBuf *rb, int r, uint32_t here, int fade, int slow) {
  for (; here; here &= here - 1) {
    const int k = __builtin_ctz(here);
    uint32_t *t = rb->trail + k * 16;
    uint16_t *from = trail + r * W + k * 32;
    if (!(fade | slow)) {
      memcpy(t, from, 64);
      continue;
    }
    // off first, then on again if light is left: a plane that draws here in the meantime turns it on by itself
    occupied[r].fetch_and(~(1u << k));
    memcpy(t, from, 64);
    bool left = fade_piece(t, fade, slow);
    memcpy(from, t, 64);
    if (left) occupied[r].fetch_or(1u << k);
  }
}
FP_HOT void light_row(RowBuf *rb, const uint8_t *cls, int ry, uint32_t todo) {
  const uint16_t *G = lut->ground565 + ry * 1024;
  for (; todo; todo &= todo - 1) {
    const int k = __builtin_ctz(todo);
    const uint8_t *c = cls + k * 32;
    const uint32_t *t = rb->trail + k * 16;
    uint32_t *l = rb->light + k * 32;
    uint16_t *out = rb->out + k * 32;
    for (int b = k * 4; b < k * 4 + 4; b++, c += 8, t += 4, out += 8, l += 8) {
      const uint8_t *lev = rb->level + b * 2;
      if (!rb->lit[b] && !(t[0] | t[1] | t[2] | t[3])) {
        for (int i = 0; i < 8; i += 4) {
          const uint16_t *g = G + lev[i >> 2] * 32;
          out[i] = g[c[i] * 4], out[i + 1] = g[c[i + 1] * 4 + 1], out[i + 2] = g[c[i + 2] * 4 + 2], out[i + 3] = g[c[i + 3] * 4 + 3];
        }
        continue;
      }
      rb->lit[b] = 1;
      for (int i = 0; i < 8; i += 2) {
        const uint32_t *g = lut->ground + lev[i >> 2] * 8;
        const uint32_t q = t[i >> 1];
        uint32_t a = g[c[i]], e = g[c[i + 1]];
        if (q & 0xFFFF) a = sum(sum(a, lut->cool[q & 255]), lut->warm[q >> 8 & 255]);
        if (q >> 16) e = sum(sum(e, lut->cool[q >> 16 & 255]), lut->warm[q >> 24]);
        l[i] = a, l[i + 1] = e;
      }
    }
  }
}
// Light to the panel's colours. Returns the pieces that hold any.
FP_HOT uint32_t tone_row(RowBuf *rb, int ry) {
  const uint32_t *l = rb->light, *R = lut->red, *G = lut->green, *B = lut->blue, *D = lut->dither[ry];
  uint16_t *out = rb->out;
  uint32_t lit = 0;
  for (int b = 0; b < BLOCKS; b++, l += 8, out += 8) {
    if (!rb->lit[b]) continue;
    lit |= 1u << (b >> 2);
    for (int i = 0; i < 8; i++) {
      const uint32_t v = l[i], s = R[v >> 20] + G[v >> 10 & 511] + B[v & 511] + D[i & 3];
      const uint32_t p = (s >> 13 & 0xF800) | (s >> 9 & 0x07E0) | (s >> 4 & 0x1F);
      out[i] = (uint16_t) (p >> 8 | p << 8);
    }
  }
  return lit;
}
// The heads that touch row y: marks their blocks first and returns their pieces, then adds their light.
FP_HOT uint32_t mark_heads(RowBuf *rb, int y, int from) {
  const uint16_t *at = row_at[from];
  const Head *h = heads[from] + at[std::max(0, y - 2)], *e = heads[from] + at[std::min(MH + 6, y + 3)];
  uint32_t pieces = 0;
  for (; h < e; h++) {
    int x = (h->x >> 2) - 2;
    if (x <= -5 || x >= W) continue;
    const int a = std::max(0, x) >> 3, b = std::min(W - 1, x + 4) >> 3;
    rb->lit[a] = rb->lit[b] = 1;
    pieces |= 1u << (a >> 2) | 1u << (b >> 2);
  }
  return pieces;
}
FP_HOT void add_heads(RowBuf *rb, int y, int from) {
  const uint16_t *at = row_at[from];
  const Head *h = heads[from] + at[std::max(0, y - 2)], *e = heads[from] + at[std::min(MH + 6, y + 3)];
  for (; h < e; h++) {
    const int x = (h->x >> 2) - 2, j = y - (h->y >> 2) + 2;
    if (x <= -5 || x >= W || (unsigned) j > 4) continue;
    const uint8_t *s = lut->sprite[(h->x & 3) | (h->y & 3) << 2] + j * 5;
    const uint32_t *c = lut->head[h->kind][h->h];
    for (int i = 0; i < 5; i++)
      if (s[i] && (unsigned) (x + i) < (unsigned) W) rb->light[x + i] = sum(rb->light[x + i], c[s[i]]);
  }
}
static const uint32_t INKS[8] = {0, 0xF2F6FA, 0x93A4B6, 0xFFB45C, 0x66D0FF, 0x04070C, 0x5A6B7E, 0xFF7A66};
enum Ink { WHITE = 1, DIM, AMBER, BLUE, DARK, FAINT, RED };
inline uint16_t ink565[8];
inline void over_text(uint16_t *out, const uint8_t *o) {  // one piece
  for (int x = 0; x < 32; x++) {
    if (!o[x]) continue;
    uint16_t c = ink565[o[x] >> 4];
    int a = o[x] & 15;
    if (a < 15) {
      uint16_t b = swap16(out[x]);
      uint32_t p = (b | (uint32_t) b << 16) & 0x07E0F81Fu, q = (c | (uint32_t) c << 16) & 0x07E0F81Fu;
      p = (p + ((q - p) * (a * 2 + 1) >> 5)) & 0x07E0F81Fu;
      c = (uint16_t) (p | p >> 16);
    }
    out[x] = swap16(c);
  }
}
#ifndef ESP_PLATFORM
extern uint16_t sim_screen[480 * 480];  // the preview tool's screen
#endif
inline void flush(int x, int y, int w, int h, const uint16_t *src) {
#ifdef ESP_PLATFORM
  px::panel->draw_pixels_at(x, y, w, h, (const uint8_t *) src, esphome::display::COLOR_BITNESS_565, true);
#else
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) sim_screen[(y + j) * W + x + i] = swap16(src[j * w + i]);
#endif
}
inline double fade_total = 0, web_total = 0;   // steps since the start; every fourth row takes its share in turn
inline int64_t faded[4] = {}, webbed[4] = {};
inline int ring_x = -1, ring_y = 0;            // the tapped plane, pixels
struct Paint {
  int from = 0;                                // which head list
  int fade[4] = {}, slow[4] = {};              // how much light goes this time, by the row's last two bits
  int round = 0;                               // every row is painted whole once in 32 frames, for the daylight
  bool all = false;                            // or every row now; else odd and even rows take turns, as planes move
                                               // less than a pixel a frame
  std::atomic<int> next{0};                    // next strip that nobody has taken
};
inline Paint paint;
inline void plan_map(int from, bool all) {     // all: for big steps, which would show between the rows
  paint.round++, paint.all = all;
  int64_t ft = (int64_t) fade_total, wt = (int64_t) web_total;
  paint.from = from;
  for (int k = 0; k < 4; k++) {
    bool mine = all || k == (paint.round & 3);
    paint.fade[k] = mine ? (int) std::min<int64_t>(120, ft - faded[k]) : 0;
    paint.slow[k] = mine ? (int) std::min<int64_t>(120, wt - webbed[k]) : 0;
    if (mine) faded[k] = ft, webbed[k] = wt;
  }
  static int ring_was = -1;
  for (int y : {ring_was, ring_x >= 0 ? ring_y : -1})
    if (y >= 0)
      for (int r = std::max(0, y - 11); r <= std::min(MH - 1, y + 11); r++) stale[r] = 1;
  ring_was = ring_x >= 0 ? ring_y : -1;
  paint.next = 0;
}
// Both cores run this and take strips in turn until the map is done. No two touch the same rows, and the display
// component copies them straight into its picture.
inline void paint_strips(int core) {
  RowBuf *rb = rows[core];
  for (int y; (y = paint.next.fetch_add(1) * STRIP) < MH;) {
    int level_at = -1;
    for (int r = y; r < y + STRIP; r++) {
      if (!paint.all && !stale[r] && ((r ^ paint.round) & 1)) continue;
      memset(rb->lit, 0, BLOCKS);
      const uint32_t here = occupied[r].load(), planes = mark_heads(rb, r, paint.from);
      const bool whole = stale[r] || !((r + paint.round) & 31);
      const uint32_t todo = whole ? ALL : here | planes | shown[r];
      if (!todo) continue;
      stale[r] = 0;
      if (level_at != r >> 2) level_at = r >> 2, sun_row(r, rb->level);
      for (uint32_t m = todo & ~here; m; m &= m - 1) memset(rb->trail + __builtin_ctz(m) * 16, 0, 64);
      fetch_trails(rb, r, here, paint.fade[r & 3], paint.slow[r & 3]);
      light_row(rb, coast + r * W, r & 3, todo);
      add_heads(rb, r, paint.from);
      shown[r] = (uint16_t) tone_row(rb, r & 3);
      if (over_row[r])
        for (uint32_t m = todo; m; m &= m - 1) over_text(rb->out + __builtin_ctz(m) * 32, over + r * W + __builtin_ctz(m) * 32);
      if (ring_x >= 0 && abs(r - ring_y) <= 11) {
        int dy = r - ring_y, a = 121 - dy * dy, b = 81 - dy * dy;
        for (int x = std::max(0, ring_x - 11); x <= std::min(W - 1, ring_x + 11); x++) {
          int q = (x - ring_x) * (x - ring_x);
          if (q <= a && q >= b) rb->out[x] = swap16(ink565[WHITE]);
        }
      }
      for (uint32_t m = todo; m;) {  // neighbouring pieces go out together
        const int k = __builtin_ctz(m), n = __builtin_ctz(~(m >> k));
        flush(k * 32, r, n * 32, 1, rb->out + k * 32);
        m &= ~(((1u << n) - 1) << k);
      }
    }
  }
}

// ---- text ------------------------------------------------------------------------------------------------------
inline const Glyph &glyph(const Font &f, char c) {
  if (c >= 'a' && c <= 'z') c -= 32;
  const char *p = strchr(FONT_CHARS, c);
  return f.glyphs[p && c ? p - FONT_CHARS : 0];
}
inline int width(const Font &f, const std::string &s) {
  int w = 0;
  for (char c : s) w += glyph(f, c).adv;
  return w;
}
template <class Put> inline int type(const Font &f, int x, const std::string &s, Put &&put) {
  for (char c : s) {
    const Glyph &g = glyph(f, c);
    const uint8_t *b = f.bits + g.at;
    for (int j = 0; j < f.h; j++, b += g.w / 2)
      for (int i = 0; i < g.w; i++) {
        int a = b[i >> 1] >> ((i & 1) * 4) & 15;
        if (a) put(x + i, j, a);
      }
    x += g.adv;
  }
  return x;
}
// Words over the map. Their ink is also kept a bit a pixel, for the soft dark edge that keeps them readable on a bright
// web.
static const int WORD_ROWS = 80;
inline uint32_t inked[WORD_ROWS][PIECES];
inline int map_text(const Font &f, int x, int y, const std::string &s, Ink ink) {
  return type(f, x, s, [&](int X, int j, int a) {
    const int Y = y + j;
    if (X < 0 || Y < 0 || X >= W || Y >= WORD_ROWS) return;
    over[Y * W + X] = (uint8_t) (ink << 4 | a);
    if (a >= 8) inked[Y][X >> 5] |= 1u << (X & 31);
  });
}
inline void edge_words() {
  auto wider = [](uint32_t *m) {  // a pixel to each side
    uint32_t was = 0;
    for (int k = 0; k < PIECES; k++) {
      uint32_t v = m[k], next = k + 1 < PIECES ? m[k + 1] : 0;
      m[k] = v | v << 1 | v >> 1 | was >> 31 | next << 31;
      was = v;
    }
  };
  for (int y = 0; y < WORD_ROWS; y++) {
    uint32_t close[PIECES], wide[PIECES], far[PIECES], any = 0;
    for (int k = 0; k < PIECES; k++) {
      auto at = [&](int r) { return r >= 0 && r < WORD_ROWS ? inked[r][k] : 0; };
      close[k] = at(y - 1) | at(y) | at(y + 1), far[k] = at(y - 2) | at(y + 2);
      any |= close[k] | far[k];
    }
    if (!any) continue;
    wider(close), wider(far);
    memcpy(wide, close, sizeof wide);
    wider(wide);
    over_row[y] = 1;
    for (int k = 0; k < PIECES; k++)
      for (uint32_t m = wide[k] | far[k]; m; m &= m - 1) {
        const int i = __builtin_ctz(m);
        uint8_t &o = over[y * W + k * 32 + i];
        if (!o) o = (uint8_t) (DARK << 4 | (close[k] >> i & 1 ? 11 : 7));
      }
  }
}
// On the strip and the settings page, which are drawn in px::buf.
inline int page_text(const Font &f, int x, int y, const std::string &s, uint16_t c) {
  return type(f, x, s, [&](int X, int j, int a) {
    if (X >= 0 && y + j >= 0 && X < W && y + j < 480) {
      uint16_t &o = px::buf[(y + j) * W + X];
      o = a >= 15 ? c : px::mix(o, c, a / 15.0f);
    }
  });
}
inline void send_page(int y0, int y1) {
  for (int y = y0; y < y1; y += STRIP) {
    int rows = std::min(STRIP, y1 - y);
    for (int i = 0; i < W * rows; i++) strip[i] = swap16(px::buf[y * W + i]);
    flush(0, y, W, rows, strip);
  }
}
inline std::string thousands(int n) {
  char b[16];
  if (n >= 1000) snprintf(b, sizeof b, "%d,%03d", n / 1000, n % 1000);
  else snprintf(b, sizeof b, "%d", n);
  return b;
}

// ---- time ------------------------------------------------------------------------------------------------------
enum Phase { WAIT, INTRO, NOW, LOOP, CUT };
inline Phase phase = WAIT;
inline double cur = 0;             // the moment on screen
inline double jump_to = 0;         // where to go on after a cut
inline uint32_t phase_ms = 0, first_rx = 0;
inline bool replayed = false;      // this region has had its replay
inline double speed = 1;
inline bool scrubbing = false;

inline double span_start() {       // where the replay begins
  double from = unix_now() - LOOP_H[loop] * 3600.0;
  for (auto &s : slices)
    if (s.whole() && s.end() > from) return std::max(from, (double) s.t0);
  return 0;
}
inline double run_start(double t) {  // start of the unbroken run of slices that holds t
  int k = slice_at(t);
  if (k < 0) return 0;
  while (k > 0 && !(slices[k].flags & 2) && slices[k - 1].whole() && abs((int) (slices[k - 1].end() - slices[k].t0)) <= 2) k--;
  return slices[k].t0;
}
inline void clear_trails() {
  memset(trail, 0, W * MH * 2);
  for (auto &o : occupied) o = 0;
  for (int k = 0; k < 4; k++) faded[k] = (int64_t) fade_total, webbed[k] = (int64_t) web_total;  // nothing owed
  playing_id = 0;
}
inline void set_phase(Phase p) {
  phase = p;
  phase_ms = esphome::millis();
}
inline void start_loop() {
  double from = span_start(), now = unix_now();
  if (!from || now - from < 1500) return set_phase(NOW);
  double hours = (now - from) / 3600;
  speed = (now - from) / (12 + 5.75 * hours);
  jump_to = from;
  replayed = true;
  set_phase(CUT);
}
inline void start_intro() {
  double now = unix_now(), from = std::max(run_start(now), now - 5400);
  clear_trails();
  if (!from) return;
  cur = from;
  speed = std::max(1.0, (now - from) / 5.0);
  set_phase(INTRO);
}

// ---- the plane that was tapped --------------------------------------------------------------------------------
struct Card {
  bool on = false, filled = false;
  uint32_t ms = 0, id = 0;
  int piece = 0;
  std::string name, who, facts;
  std::vector<std::pair<uint32_t, int>> where;
};
inline Card card;
inline std::string tapped;
inline void pick_plane(int tx, int ty) {
  wait_idle();
  int k = slice_at(cur), best = -1, bd = 44 * 44 * 256;
  if (k >= 0) {
    const Slice &s = slices[k];
    set_basis((float) ((cur - s.t0) / s.dur));
    for (int i = 0; i < s.n; i++) {
      int x, y;
      if (!place(s.data + i * 3, s.shift, x, y)) continue;
      int dx = x - tx * 16, dy = y - ty * 16;
      if (abs(dx) > 800 || abs(dy) > 800) continue;
      if (dx * dx + dy * dy < bd) bd = dx * dx + dy * dy, best = i;
    }
  }
  card = Card();
  tapped.clear();
  if (best < 0) return;
  card.on = true, card.ms = esphome::millis(), card.id = slices[k].id, card.piece = best;
  card.where = {{card.id, best}};
  char b[32];
  snprintf(b, sizeof b, "%u:%d", (unsigned) card.id, best);
  tapped = b;
}
inline void follow_card() {
  ring_x = -1;
  if (!card.on) return;
  uint32_t age = esphome::millis() - card.ms;
  int k = slice_at(cur), x, y;
  bool found = false;
  if (k >= 0 && age < 30000 && (card.filled || age < 4000)) {
    const Slice &s = slices[k];
    set_basis((float) ((cur - s.t0) / s.dur));
    for (auto &w : card.where)
      if (w.first == s.id && w.second < s.n && place(s.data + w.second * 3, s.shift, x, y)) {
        found = true;
        if (x >= 0 && y >= 0 && x < W * 16 && y < MH * 16) ring_x = x >> 4, ring_y = y >> 4;
        break;
      }
  }
  if (!found) card = Card(), tapped.clear();
}

// ---- words over the map and the strip below ---------------------------------------------------------------------
inline int shown_count() {
  int k = slice_at(cur);
  if (k < 0) return -1;
  const Slice &s = slices[k];
  if (k + 1 < (int) slices.size() && !(s.flags & 1) && !(slices[k + 1].flags & 2) && slices[k + 1].t0 == s.end())
    return s.count + (int) ((slices[k + 1].count - s.count) * (cur - s.t0) / s.dur);
  return s.count;
}
inline std::string clock_text(double t, bool day) {
  static const char *DAYS[7] = {"THU", "FRI", "SAT", "SUN", "MON", "TUE", "WED"};
  int64_t s = (int64_t) t + utc_off, d = s / 86400;
  int m = (int) (s % 86400) / 60;
  char b[16];
  if (day) return DAYS[d % 7];
  snprintf(b, sizeof b, "%02d:%02d", m / 60, m % 60);
  return b;
}
inline std::string over_was;
inline void draw_words() {
  bool live = phase == NOW;
  int n = shown_count();
  std::string clock = clock_base ? clock_text(cur ? cur : unix_now(), false) : "";
  std::string day = clock_base ? clock_text(cur ? cur : unix_now(), true) : "";
  std::string key = std::string(REGIONS[region].name) + "|" + clock + day + zone + "|" + std::to_string(n) + (live ? "N" : "R") +
                    (card.on && card.filled ? card.name + card.facts : "");
  static uint32_t drawn = 0;
  if (key == over_was) return;
  if (phase == LOOP && over_was != "?" && esphome::millis() - drawn < 90) return;  // the minutes fly by
  over_was = key, drawn = esphome::millis();
  for (int y = 0; y < MH; y++)
    if (over_row[y]) memset(over + y * W, 0, W), over_row[y] = 0, stale[y] = 1;
  memset(inked, 0, sizeof inked);
  map_text(MID, 10, 8, REGIONS[region].name, WHITE);
  if (!clock.empty()) {
    int x = map_text(BIG, 9, 34, clock, live || !cur ? WHITE : AMBER);
    map_text(SMALL, x + 8, 36, zone, DIM);
    map_text(SMALL, x + 8, 53, live ? day + "  NOW" : day, live ? BLUE : DIM);
  }
  if (n >= 0) {
    std::string c = thousands(n);
    map_text(BIG, W - 10 - width(BIG, c), 8, c, WHITE);
    map_text(SMALL, W - 10 - width(SMALL, "PLANES"), 45, "PLANES", DIM);
  }
  edge_words();
  if (card.on && card.filled) {
    int y0 = MH - 78, w = 24 + std::max(width(BIG, card.name), std::max(width(SMALL, card.who), width(SMALL, card.facts)));
    for (int y = y0; y < MH - 8; y++) {
      memset(over + y * W + 8, DARK << 4 | 13, w);
      over_row[y] = 1;
    }
    type(BIG, 20, card.name, [&](int X, int j, int a) { if (a > 2 && X < W) over[(y0 + 2 + j) * W + X] = (uint8_t) (WHITE << 4 | a); });
    type(SMALL, 20, card.who, [&](int X, int j, int a) { if (a > 2 && X < W) over[(y0 + 34 + j) * W + X] = (uint8_t) (BLUE << 4 | a); });
    type(SMALL, 20, card.facts, [&](int X, int j, int a) { if (a > 2 && X < W) over[(y0 + 51 + j) * W + X] = (uint8_t) (DIM << 4 | a); });
  }
  for (int y = 0; y < MH; y++) stale[y] |= over_row[y];
}

static const int GX0 = 10, GX1 = 470, GY0 = 422, GY1 = 454;  // the traffic graph, which is also the timeline
inline double graph_from() {
  double s = loop ? span_start() : 0, now = unix_now();
  return s && now - s > 1500 ? s : now - 3600;
}
inline double time_at(int x) {
  double a = graph_from(), b = unix_now();
  return a + (b - a) * std::min(1.0f, std::max(0.0f, (x - GX0) / (float) (GX1 - GX0)));
}
inline std::string strip_was;
inline void redraw() {  // everything, as after another page
  over_was = strip_was = "?";
  memset(stale, 1, MH);
}
inline void draw_strip() {
  double a = graph_from(), b = unix_now();
  int cx = GX0 + (int) ((std::min(cur ? cur : b, b) - a) / (b - a) * (GX1 - GX0));
  cx = std::min(GX1, std::max(GX0, cx));
  int k = slice_at(cur ? cur : b);
  std::string left = k >= 0 && slices[k].hub[0] ? std::string("BUSIEST  ") + slices[k].hub : "", right;
  int old = newest ? (int) (b - newest) / 60 : -1;
  Ink tone = DIM;
  if (!status.empty()) right = status, tone = status[0] == 'N' || status[0] == 'O' ? RED : DIM;
  else if (clock_rx && esphome::millis() - clock_rx > 180000) right = "PC NOT CONNECTED", tone = RED;
  else if (old > 50) right = "NO NEW DATA FOR " + (old < 120 ? std::to_string(old) + " MIN" : std::to_string(old / 60) + " H"), tone = RED;
  else if (phase == NOW && old >= 0) right = "HEARD " + std::to_string(old) + " MIN AGO";
  else if (cur) {
    int ago = (int) (b - cur) / 60;
    right = ago < 60 ? std::to_string(ago) + " MIN AGO" : std::to_string(ago / 60) + " H AGO";
  }
  if (k >= 0 && width(SMALL, left) + width(SMALL, right) > GX1 - GX0 - 16) {  // the airport's code and count will do
    std::string hub = slices[k].hub;
    size_t cut = hub.rfind(' ');
    if (cut != std::string::npos && cut) cut = hub.rfind(' ', cut - 1);
    left = "BUSIEST  " + (cut == std::string::npos ? hub : hub.substr(cut + 1));
  }
  std::string key = left + "|" + right + "|" + std::to_string(cx) + "|" + std::to_string(slices.size()) + "|" + std::to_string(region) +
                    "|" + std::to_string((int) a / 120);
  static uint32_t drawn = 0;
  if (key == strip_was) return;
  if (strip_was != "?" && !scrubbing && esphome::millis() - drawn < 250) return;
  strip_was = key, drawn = esphome::millis();
  const uint16_t back = px::hex(0x060A11), rule = px::hex(0x1A2633), fill_ = px::hex(0x12303F),
                 edge = px::hex(0x2C5E78), edge_lit = px::hex(0x8FE0FF);
  px::rect(0, MH, W, 480 - MH, back);
  px::hline(0, MH, W, rule);
  int top = 1;
  for (auto &s : slices)
    if (s.whole() && s.end() > a) top = std::max(top, s.count);
  int ly = -1;
  for (int x = GX0; x <= GX1; x++) {
    double t = a + (b - a) * (x - GX0) / (GX1 - GX0);
    int i = slice_at(t);
    if (i < 0) {
      px::put(x, GY1, rule);
      ly = -1;
      continue;
    }
    const Slice &s = slices[i];
    float n = s.count;
    if (i + 1 < (int) slices.size() && !(slices[i + 1].flags & 2)) n += (slices[i + 1].count - n) * (float) ((t - s.t0) / s.dur);
    int y = GY1 - 1 - (int) (n / top * (GY1 - GY0 - 3));
    bool past = x <= cx;
    px::vline(x, y, GY1 - y + 1, past ? fill_ : px::hex(0x0C1A25));
    int y1 = ly < 0 ? y : ly;
    px::vline(x, std::min(y, y1), abs(y - y1) + 2, past ? edge_lit : edge);
    ly = y;
  }
  px::vline(cx, GY0 - 3, GY1 - GY0 + 5, px::hex(INKS[WHITE]));
  px::rect(cx - 1, GY0 - 3, 3, 3, px::hex(INKS[WHITE]));
  page_text(SMALL, 10, 458, left, px::hex(INKS[DIM]));
  page_text(SMALL, W - 10 - width(SMALL, right), 458, right, px::hex(INKS[tone]));
  send_page(MH, 480);
}

// ---- the settings page ------------------------------------------------------------------------------------------
inline bool menu = false, menu_dirty = false;
static const int MX = 10, MY = 44, MW2 = 226, MH2 = 46;
struct Save {
  uint32_t magic;
  uint8_t region, loop, tour, spare;
};
static const uint32_t MAGIC = 0x464C5031u;
inline esphome::ESPPreferenceObject pref;
inline void save() {
  Save s{MAGIC, (uint8_t) region, (uint8_t) loop, (uint8_t) tour, 0};
  pref.save(&s);
}
inline void draw_menu() {
  const uint16_t back = px::hex(0x060A11), cell = px::hex(0x101A25), on = px::hex(0x1F4257), white = px::hex(INKS[WHITE]),
                 dim = px::hex(INKS[DIM]), blue = px::hex(INKS[BLUE]);
  px::fill(back);
  page_text(MID, MX, 12, "REGION", white);
  page_text(SMALL, W - MX - width(SMALL, "PLANES NOW"), 15, "PLANES NOW", dim);
  for (int i = 0; i < NR; i++) {
    int x = MX + i % 2 * (MW2 + 8), y = MY + i / 2 * (MH2 + 6);
    px::rect(x, y, MW2, MH2, i == region ? on : cell);
    page_text(SMALL, x + 10, y + 14, REGIONS[i].name, i == region ? white : dim);
    if (have_counts) {
      std::string c = thousands(counts[i]);
      page_text(SMALL, x + MW2 - 10 - width(SMALL, c), y + 14, c, blue);
    }
  }
  int y = 366;
  page_text(SMALL, MX, y, "REPLAY", dim);
  static const char *L[LOOPS] = {"OFF", "1 H", "6 H", "24 H"};
  for (int i = 0; i < LOOPS; i++) {
    int x = MX + i * 72;
    px::rect(x, y + 22, 66, 44, i == loop ? on : cell);
    page_text(SMALL, x + 33 - width(SMALL, L[i]) / 2, y + 35, L[i], i == loop ? white : dim);
  }
  page_text(SMALL, 312, y, "CHANGE REGION", dim);
  for (int i = 0; i < 2; i++) {
    int x = 312 + i * 80;
    const char *t = i ? "AUTO" : "OFF";
    px::rect(x, y + 22, 78, 44, i == (int) tour ? on : cell);
    page_text(SMALL, x + 39 - width(SMALL, t) / 2, y + 35, t, i == (int) tour ? white : dim);
  }
  page_text(SMALL, MX, 450, "HEIGHT", dim);
  for (int x = 0; x < 200; x++) {
    float t = std::min(1.0f, x / 185.0f);
    px::vline(100 + x, 452, 14, px::rgb(255 * (WARM[0] * (1 - t) + COOL[0] * t), 255 * (WARM[1] * (1 - t) + COOL[1] * t),
                                        255 * (WARM[2] * (1 - t) + COOL[2] * t)));
  }
  page_text(SMALL, 310, 450, "0 TO 40,000 FT", dim);
}

inline void set_region(int r) {
  r = (r + NR) % NR;
  if (r == region) return;
  wait_idle();
  region = r;
  for (auto &s : slices) free(s.data);
  slices.clear();
  const RegionDef &d = REGIONS[region];
  const uint8_t *p = d.coast, *e = p + d.coast_len;
  for (int i = 0; p < e && i < W * MH;) {
    int c = *p >> 4, n = (*p++ & 15) + 1;
    if (n == 16) n += *p++;
    n = std::min(n, W * MH - i);
    memset(coast + i, c, n), i += n;
  }
  build_glow(d.glow);
  clear_trails();
  card = Card(), tapped.clear();
  replayed = false;
  first_rx = 0;
  cur = 0;
  status = "LOADING";
  redraw();
  memset(row_at[0], 0, (MH + 8) * 2), memset(row_at[1], 0, (MH + 8) * 2);
  set_phase(WAIT);
}

// ---- data from the PC ---------------------------------------------------------------------------------------------
struct Field {        // a piece of a message, read where it lies: a copy of a long one may not fit in internal RAM
  const char *p = "";
  size_t n = 0;
  int num() const { return n ? atoi(p) : 0; }                          // stops at the tab behind it
  uint32_t big() const { return n ? strtoul(p, nullptr, 10) : 0; }
};
inline void take_slice(const Field *f) {
  uint32_t id = f[2].big(), at = f[10].big();
  const char *d = f[11].p;
  int n = f[5].num();
  if (n < 0 || n > MAX_HEADS) return;
  Slice *s = nullptr;
  for (auto &q : slices)
    if (q.id == id) s = &q;
  if (!s) {
    Slice q;
    q.id = id, q.t0 = f[3].big(), q.dur = std::max(1, f[4].num()), q.n = n;
    q.count = f[6].num(), q.flags = f[7].num(), q.shift = std::min(4, std::max(0, f[8].num()));
    snprintf(q.hub, sizeof q.hub, "%.*s", (int) f[9].n, f[9].p);
    if (n) q.data = (uint32_t *) heap_caps_malloc(n * 12, MALLOC_CAP_SPIRAM);
    if (n && !q.data) return;  // no room: the PC sees the count of slices held and sends again
    auto it = slices.begin();
    while (it != slices.end() && it->t0 < q.t0) ++it;
    s = &*slices.insert(it, q);
  }
  if (at != s->got) return;  // already have this part, or one before it was lost
  uint8_t *o = (uint8_t *) s->data + at, *end = (uint8_t *) s->data + n * 12;
  for (size_t i = 0; i + 4 <= f[11].n && o < end; i += 4) {
    uint32_t v = (uint32_t) (d[i] - 48) << 18 | (uint32_t) (d[i + 1] - 48) << 12 | (uint32_t) (d[i + 2] - 48) << 6 | (uint32_t) (d[i + 3] - 48);
    *o++ = v >> 16;
    if (o < end) *o++ = v >> 8;
    if (o < end) *o++ = v;
  }
  s->got = o - (uint8_t *) s->data;
  if (!first_rx) first_rx = esphome::millis();
}
inline void update(const char *data, size_t size) {  // zero-terminated
  wait_idle();
  static std::string f[13];
  for (const char *p = data, *stop = data + size; p < stop;) {
    const char *end = (const char *) memchr(p, '\n', stop - p);
    if (!end) end = stop;
    const char *line = p;
    p = end + 1;
    if (end - line > 2 && line[0] == 'S' && line[1] == '\t') {
      Field part[12];
      int k = 0;
      for (const char *q = line; k < 12; k++) {
        const char *tab = k < 11 ? (const char *) memchr(q, '\t', end - q) : nullptr;
        part[k] = {q, (size_t) ((tab ? tab : end) - q)};
        if (!tab) {
          k++;
          break;
        }
        q = tab + 1;
      }
      if (k == 12 && part[1].num() == region) take_slice(part);
      continue;
    }
    if (end - line > 4000) continue;
    int n = px::split(std::string(line, end - line), f, 13);
    if (n >= 3 && f[0] == "L" && atoi(f[1].c_str()) == region) {
      std::vector<uint32_t> ids;
      for (const char *c = f[2].c_str(); *c;) {
        char *e;
        ids.push_back(strtoul(c, &e, 10));
        c = *e ? e + 1 : e;
      }
      for (size_t i = 0; i < slices.size();) {
        if (std::find(ids.begin(), ids.end(), slices[i].id) == ids.end()) free(slices[i].data), slices.erase(slices.begin() + i);
        else i++;
      }
      strip_was = "?";
    } else if (n >= 7 && f[0] == "I" && atoi(f[1].c_str()) == region) {
      newest = strtoul(f[2].c_str(), nullptr, 10);
      utc_off = atoi(f[3].c_str());
      zone = f[4];
      clock_base = strtod(f[5].c_str(), nullptr) - esphome::millis() / 1000.0;
      clock_rx = esphome::millis();
      status = f[6];
    } else if (n >= 2 && f[0] == "N") {
      const char *c = f[1].c_str();
      for (int i = 0; i < NR && *c; i++) {
        char *e;
        counts[i] = strtol(c, &e, 10);
        c = *e ? e + 1 : e;
      }
      have_counts = true;
      if (menu) menu_dirty = true;
    } else if (n >= 5 && f[0] == "T" && card.on) {
      card.name = f[1], card.who = f[2], card.facts = f[3];
      card.where.clear();
      for (const char *c = f[4].c_str(); *c;) {
        char *e;
        uint32_t id = strtoul(c, &e, 10);
        if (*e != ':') break;
        int k = strtol(e + 1, &e, 10);
        card.where.push_back({id, k});
        c = *e ? e + 1 : e;
      }
      card.filled = true, card.ms = esphome::millis();
    }
  }
}
inline std::string report() {
  int held = 0;
  for (auto &s : slices) held += s.whole();
  char b[96];
  snprintf(b, sizeof b, "v%d l%d m%u b%u n%d%s%s", region, loop, (unsigned) room_kb, (unsigned) boot_id, held, tapped.empty() ? "" : " k",
           tapped.c_str());
  return b;
}

// ---- touch ---------------------------------------------------------------------------------------------------------
inline void menu_tap(int x, int y) {
  if (y >= MY && y < MY + (NR + 1) / 2 * (MH2 + 6)) {
    int i = (y - MY) / (MH2 + 6) * 2 + (x >= MX + MW2 + 4);
    if (i < NR) set_region(i), save(), menu = false;
  } else if (y >= 376 && y < 440) {
    if (x < 300) {
      loop = std::min(LOOPS - 1, std::max(0, x - MX) / 72);
      if (!loop && phase != WAIT) start_intro();
      else if (phase != WAIT) start_loop();
    } else {
      tour = x >= 391;
    }
    save();
    menu_dirty = true;
  } else {
    menu = false;
  }
  if (!menu) redraw();
}
inline void scrub(int x) {
  double t = time_at(x);
  if (slice_at(t) < 0) return;
  // going back, or far ahead: draw the half hour before that moment again
  if (t < cur || t - cur > 3600 || phase == WAIT) {
    wait_idle();
    clear_trails();
    cur = std::max(run_start(t), t - 2400);
  }
  phase = LOOP;
  double h = (unix_now() - graph_from()) / 3600;
  speed = h * 3600 / (12 + 5.75 * h);
  jump_to = t;  // where this frame's planes go
}
inline void handle_touch() {
  if (!menu && px::pressing() && px::touch.down_y >= MH && esphome::millis() - px::touch.down_ms > 120) {
    scrubbing = true;
    px::touch.held_fired = true;  // a finger resting on the timeline does not open the page
  }
  if (scrubbing) {
    if (px::pressing()) scrub(px::touch.x);
    else scrubbing = false, px::pending = px::NONE;
    return;
  }
  px::Event e = px::poll();
  if (e == px::NONE) return;
  if (menu) {
    if (e == px::TAP) menu_tap(px::event_x, px::event_y);
    else if (e != px::HOLD) menu = false, redraw();
    return;
  }
  if (e == px::HOLD) menu = menu_dirty = true;
  else if (e == px::SWIPE_LEFT) set_region(region + 1), save();
  else if (e == px::SWIPE_RIGHT) set_region(region - 1), save();
  else if (e == px::SWIPE_UP) start_intro();
  else if (e == px::SWIPE_DOWN) start_loop();
  else if (px::event_y >= MH) scrub(px::event_x), cur = std::max(cur, jump_to - 2400);
  else pick_plane(px::event_x, px::event_y);
}

// ---- driver -------------------------------------------------------------------------------------------------------------
inline uint32_t frames = 0, draw_us = 0, rate_ms = 0, last_ms = 0;
inline int filled = 0;  // the head list the last job filled
inline void frame() {
  uint32_t ms = esphome::millis();
  handle_touch();
  if (menu) {
    last_ms = ms;
    if (menu_dirty) draw_menu(), send_page(0, 480), menu_dirty = false;
    return;
  }
  wait_idle();
  double dt = std::min<uint32_t>(ms - last_ms, 150) / 1000.0, now = unix_now();
  last_ms = ms;
  bool data = clock_base && slice_at(now) >= 0;
  double to = cur;
  float out = 0;             // fading to black, steps
  const bool moving_on = tour && ms - clock_rx < 45000;  // the PC writes every 30 s; without it there is nothing to show elsewhere
  switch (phase) {
    case WAIT:
      if (data && first_rx && ms - first_rx > 900) start_intro(), to = cur;
      break;
    case INTRO:
      to = cur + dt * speed;
      if (to >= now) to = now, set_phase(NOW);
      break;
    case NOW:
      to = now;
      if (loop && ms - phase_ms > (replayed ? 45000u : 15000u)) {
        if (moving_on && replayed) {
          set_region(region + 1);
          break;
        }
        start_loop();
        if (phase == NOW) replayed = true;   // nothing to replay yet
      } else if (!loop && moving_on && ms - phase_ms > 60000) {
        set_region(region + 1);
      }
      break;
    case LOOP:
      if (scrubbing) to = std::max(cur, jump_to);
      else to = cur + dt * speed;
      if (to >= now) to = now, replayed = true, set_phase(NOW);
      else if (slice_at(to) < 0) {           // the end of an unbroken run: cut to the next one
        double next = 0;
        for (auto &s : slices)
          if (s.whole() && s.t0 > cur && (!next || s.t0 < next)) next = s.t0;
        to = cur;
        if (next && next < now) jump_to = next, set_phase(CUT);
        else start_intro(), to = cur;
      }
      break;
    case CUT:
      out = (float) (dt * 330);
      if (ms - phase_ms > 900) {
        clear_trails();
        cur = to = jump_to + 1;
        set_phase(LOOP);
      }
      break;
  }
  if (phase == WAIT || region < 0) to = cur = 0;
  // fresh light takes 52 s a step: an hour and a quarter from a new trail down to the web
  double passed = std::max(0.0, to - cur);
  fade_total += passed / 52 + out, web_total += passed / 520 + out;
  int show = filled;
  job.planes = cur && phase != CUT;
  if (job.planes) {
    job.from = cur, job.to = to;
    job.flash_at = phase == NOW ? (int) (ms & 2047) : -1;
    job.out = filled ^ 1;
    job.most = phase == NOW ? 1e6f : 240;
    filled ^= 1;
#ifndef ESP_PLATFORM
    show = filled;
#endif
    cur = to;
  } else {
    memset(row_at[show], 0, (MH + 8) * 2);
  }
  uint32_t t0 = esphome::micros();
  expose(std::max(0, shown_count()));
  // after a jump in time everything is new at once; otherwise the daylight creeps along a few rows a frame
  static double sun_at = 0;
  const double shown_at = cur ? cur : clock_base ? now : 1.0;
  if (scrubbing || fabs(shown_at - sun_at) > 600) memset(stale, 1, MH);
  sun_at = shown_at;
  place_sun(shown_at);
  draw_words();
  plan_map(show, phase == CUT || scrubbing || passed > 400);
  start_work();      // the other core moves the planes, then helps
  paint_strips(0);
  wait_idle();
  draw_us = (draw_us * 7 + (esphome::micros() - t0)) / 8;
  follow_card();
  draw_strip();
  frames++;
#ifdef ESP_PLATFORM
  static uint32_t f0 = 0;
  if (ms - rate_ms >= 20000) {
    int held = 0, kb = 0;
    for (auto &s : slices) held += s.whole(), kb += s.n * 12 / 1024;
    int k = slice_at(cur);
    ESP_LOGI("flightpatterns", "%s: %.1f frames/s, draw %.1f ms, planes %.1f ms (%d), %d slices %d KB, internal free %u, PSRAM free %u",
             REGIONS[region].name, (frames - f0) * 1000.0f / (ms - rate_ms), draw_us / 1000.0f, move_us / 1000.0f, k < 0 ? 0 : slices[k].n,
             held, kb, (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    rate_ms = ms, f0 = frames;
  }
#endif
}

inline void init(esphome::display::Display *display = nullptr) {
  // not px::begin: this firmware has no use for its second full-size copy of the picture
  if (display) px::panel = display;
  if (!px::buf) px::buf = (uint16_t *) slow_alloc(480 * 480 * 2);
  // most-read first: whatever doesn't fit in internal RAM lands in PSRAM
  for (auto &r : rows) r = (RowBuf *) fast_alloc(sizeof(RowBuf));
  strip = (uint16_t *) fast_alloc(W * STRIP * 2);
  basis = (Basis *) fast_alloc(64 * sizeof(Basis));
  lut = (Luts *) fast_alloc(sizeof(Luts));
  for (auto &r : row_at) r = (uint16_t *) fast_alloc((MH + 8) * 2);
  coast = (uint8_t *) slow_alloc(W * MH);
  trail = (uint16_t *) slow_alloc(W * MH * 2);
  over = (uint8_t *) slow_alloc(W * MH);
  loose = (Head *) slow_alloc(MAX_HEADS * sizeof(Head));
  for (auto &h : heads) h = (Head *) slow_alloc(MAX_HEADS * sizeof(Head));
  last = (int16_t *) slow_alloc(MAX_HEADS * 4);
  build_luts();
  for (int i = 0; i < 8; i++) ink565[i] = px::hex(INKS[i]);
  slices.reserve(100);
#ifdef ESP_PLATFORM
  room_kb = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024;
  boot_id = esp_random() & 0xFFFFFF;
#else
  room_kb = 4000, boot_id = 1;
#endif
  // the task comes before set_region, which waits for it to be idle
#ifdef ESP_PLATFORM
  go = xSemaphoreCreateBinary(), idle = xSemaphoreCreateBinary();
  xSemaphoreGive(idle);
  xTaskCreatePinnedToCore(mover, "flights", 6144, nullptr, 1, nullptr, 0);
#else
  ready = true;
#endif
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save s{};
  int r = 0;
  if (pref.load(&s) && s.magic == MAGIC) r = s.region % NR, loop = s.loop % LOOPS, tour = s.tour & 1;
  region = -1;
  set_region(r);
  status = "WAITING FOR PC";
}

}  // namespace flightpatterns
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
