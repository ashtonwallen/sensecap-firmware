// Black Hole: a hole with a bright disk turning round it, as light really bends there.
//
// Views: a hole at rest with its disk edge-on, tilted or from above (drag up and down for any tilt between), a hole that
// spins almost as fast as it can, and M87* and Sagittarius A* as a model, blurred to what the Event Horizon Telescope can
// make out, and as it photographed them.
// Looks: FILM, without the brightening and the colours that come from the gas's own speed, as Interstellar showed it;
// TRUE, with them; 1979, the ink dots of Jean-Pierre Luminet's first picture of a black hole.
// Touch: tap = next view; swipe left/right = step through the views; swipe up/down = next look; drag slowly up or down =
// tilt the disk; hold = menu. The choices are kept across restarts.
//
// How it keeps up, 21 to 29 frames a second. companion/tools/blackhole_pack.py follows the light on the PC
// (blackhole.bin). For a hole at rest one table does for every tilt, and the picture is worked out here from it, in a
// third of a second; for the others the places where each ray meets the disk are stored. Either way a picture is a list of
// nodes, every 8 pixels along each row: where on the disk the light comes from (ring and angle), how bright and how hot
// that place looks. Those change smoothly, so a pixel is one addition to each, a look at the disk's pattern and one at a
// table of colours, and only a node for every eight pixels has to come out of the slow PSRAM. Where the gas is solid that
// is all; where the sky shines through, and for light that came round the back of the hole, colours are added up.
// The disk's pattern is a map of 128 rings by 256 steps round, put together anew for every frame in internal RAM. Each
// ring turns at its own pace, which would wind any pattern up into thin lines. So every pattern lives for about one turn
// of its ring and fades into a fresh one, two at a time in overlapping spans, and zones further out live longer.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "blackhole_data.h"
#include "blackhole_font.h"
#include "esphome/core/preferences.h"
#include "esp_random.h"
#ifdef ESP_PLATFORM
#include "esphome/core/log.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
// Compiled -O2 with the inner loops in IRAM, as inktank.h does: flash code runs through a cache the display shares.
#define BH_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define BH_HOT inline
#define DRAM_ATTR
#endif
#include <atomic>
#include <cmath>
#include <cstdio>

// The tables, put in the program as they are. The assembler looks for them from the folder the compiler runs in:
// ESPHome's build folder, next to the src folder that blackhole.yaml's includes are copied to.
#ifdef _WIN32
__asm__(".section .rdata,\"dr\"\n.balign 16\n.globl blackhole_bin\nblackhole_bin:\n.incbin \"blackhole/blackhole.bin\"\n.text\n");
#else
__asm__(".section .rodata.blackhole_bin,\"a\"\n.balign 16\n.globl blackhole_bin\nblackhole_bin:\n"
        ".incbin \"../src/blackhole/blackhole.bin\"\n"
        ".previous\n");
#endif
extern "C" const uint8_t blackhole_bin[];

namespace blackhole {
using namespace px;
static const float TAU = 6.2831853f, PI_ = 3.1415927f, BC = 5.1961524f;  // BC: light passing closer falls in

inline void *slow_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {  // internal RAM while there is room, keeping a reserve for Wi-Fi and the API
#ifdef ESP_PLATFORM
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 46000) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
      memset(p, 0, n);
      return p;
    }
  }
#endif
  return slow_alloc(n);
}
template <class T> inline const T *part(uint32_t at) { return (const T *) (blackhole_bin + at); }
inline float smooth(float a, float b, float x) {
  const float t = std::max(0.0f, std::min(1.0f, (x - a) / (b - a)));
  return t * t * (3 - 2 * t);
}

// ---- views, looks, choices --------------------------------------------------------------------------------------------
enum View : uint8_t { EDGE = 0, TILTED, ABOVE, SPINNING, M87, SGRA, NVIEW };
static const char *VIEW_NAMES[NVIEW] = {"Edge-on", "Tilted", "From above", "Spinning", "M87*", "Sagittarius A*"};
static const uint8_t TILTS[3] = {84, 70, 22};
static const int TILT_MIN = 4, TILT_MAX = 88;
enum Look : uint8_t { FILM = 0, TRUE_, DOTS_1979, NLOOK };
static const char *LOOK_NAMES[NLOOK] = {"Film", "True", "1979"};
static const int NSPEED = 3, NCUT = 3;
static const float SPEEDS[NSPEED] = {0.5f, 1, 2};
static const char *SPEED_NAMES[NSPEED] = {"Slow", "Normal", "Fast"};
static const int CUT_MIN[NCUT] = {0, 5, 15};
static const char *CUT_NAMES[NCUT] = {"Off", "5 min", "15 min"};
enum { REST = 0, SPIN, DISK_M87, DISK_SGRA };
// Times of G M / c^3 a second at normal speed. Once round at r = 6 takes 92 of them. For M87* (6.5 billion Suns: 8.9
// hours each) this makes a second three days, for Sagittarius A* (4.3 million: 21 seconds) four minutes.
static const float RATE[4] = {9.5f, 7.5f, 8.1f, 11.3f};

struct Save {
  uint32_t magic;
  uint8_t view, look, speed, cut, drift, tilt, spin_tilt;
};
static const uint32_t MAGIC = 0x42484F32;  // BHO2
inline esphome::ESPPreferenceObject pref;
inline Save opt{MAGIC, EDGE, FILM, 1, 1, 1, 84, 0};
inline void save() { pref.save(&opt); }
inline bool at_rest() { return opt.view <= ABOVE; }
inline bool radio() { return opt.view >= M87; }  // seen at 1.3 mm by the Event Horizon Telescope
inline int disk() { return at_rest() ? REST : opt.view == SPINNING ? SPIN : opt.view == M87 ? DISK_M87 : DISK_SGRA; }
inline int shot_no() { return opt.view == SPINNING ? opt.spin_tilt : opt.view == M87 ? 3 : 4; }
inline int look() { return radio() ? FILM : opt.look; }

// ---- pixels -------------------------------------------------------------------------------------------------------------
// Colours are added up in one word: blue, green, red in bits 0-8, 10-18, 20-28, each with a spare bit above for the
// overflow. Of the nine bits the panel takes five, six and five; the rest decide the dither.
static const uint32_t SPARE = 1u << 9 | 1u << 19 | 1u << 29;
// Added to a colour, and to a place on the disk and its temperature, before the last bits are dropped: even noise, which
// hides the steps.
static const int NOISE = 32;
inline uint32_t (*dith)[NOISE] = nullptr, (*jit)[NOISE] = nullptr;
inline uint32_t word_of(float r, float g, float b) {  // 0..1 each
  auto q = [](float v, int top) { return (uint32_t) (std::max(0.0f, std::min(1.0f, v)) * top); };
  return q(r, 496) << 20 | q(g, 504) << 10 | q(b, 496);
}
__attribute__((always_inline)) inline uint32_t spread(uint32_t p) {
  return (p & 0xF800) << 13 | (p & 0x07E0) << 8 | (p & 31) << 4;
}
__attribute__((always_inline)) inline uint16_t gather(uint32_t w) {
  const uint32_t over = w & SPARE;
  w |= over - (over >> 9);
  return (uint16_t) ((w >> 13 & 0xF800) | (w >> 8 & 0x07E0) | (w >> 4 & 31));
}
inline void build_dither() {
  const uint8_t *a = part<uint8_t>(NOISE_AT), *b = a + NOISE * NOISE;
  for (int i = 0; i < NOISE * NOISE; i++) {
    const uint32_t v = a[i], w = b[i];
    dith[0][i] = (v >> 4) << 20 | (v >> 5) << 10 | (v >> 4);
    jit[0][i] = v << 17 | w;
  }
}

// ---- the picture as nodes ------------------------------------------------------------------------------------------------
struct Node {
  uint16_t ring, turn;  // 512 = a ring; 65536 = once round
  uint16_t gain, temp;  // root of the brightness, 65535 = BRIGHTEST; 2048 = one of 32 temperatures, and the last bit: solid
};
struct Span {
  int16_t x0, x1;       // from x0 up to x1, with a node at both ends and at every multiple of `step` between
  uint32_t node : 24, step : 8;
  int16_t solid0, solid1;  // the longest stretch where nothing behind it shows
};
struct SpanData {       // the same in blackhole.bin
  int16_t x0, x1;
  uint32_t node : 24, step : 8;
};
static const int ROW_NODES = 150, ROW_SPANS = 8, MAXNODE = H * ROW_NODES;
inline Node *nodes = nullptr;
inline Span *spans = nullptr;
struct RowAt {
  uint16_t first, n;
};
inline RowAt *rows = nullptr;

// What each ring is like, by the view and look: see Disk.rows in blackhole_pack.py.
inline float *omega = nullptr;     // radians in a time of G M / c^3
inline float *heat = nullptr, *film = nullptr, *solid = nullptr;
inline float ring_a = 0, ring_b = 0;  // ring = (sqrt(r) - a) * b
inline float ring_at(const float *t, float k) {
  const int i = std::max(0, std::min(126, (int) k));
  return t[i] + (t[i + 1] - t[i]) * (k - i);
}
static const float BRIGHTEST[NLOOK] = {3.4f, 7.0f, 1.6f};
static const int LEAST = 16, MOST = 65000;
static const float T_FILM = 3900, T_TRUE = 4500;  // kelvin, at the hottest ring
inline float temp_no(float t) {                   // 32 steps from 1200 K to 16000 K
  return std::max(0.0f, std::min(30.0f, log2f(t * (1 / 1200.0f)) * 8.3f));
}
inline float temp_of(float n) { return 1200 * exp2f(n / 8.3f); }
// How much of what lies behind this ring is hidden by its gas, 0 to 1.
inline float cover(float ring) { return std::min(1.0f, 2.5f * ring_at(solid, ring)); }
// `g`: received over sent frequency; `pass`: the share of light let through by what lies in front.
inline void shade(float ring, float g, float pass, Node &n) {
  const int lk = look();
  float i, t = T_FILM;
  if (radio()) {
    i = ring_at(film, ring) * g * g * g * 3.0f;
  } else if (lk == FILM) {
    const float f = ring_at(film, ring);
    i = f * 2.5f, t = T_FILM * (0.62f + 0.38f * sqrtf(f));
  } else if (lk == TRUE_) {
    t = T_TRUE * ring_at(heat, ring) * g;
    const float l = expf(5.8f * (1 - T_TRUE / std::max(600.0f, t)));  // visible light of a black body, T_TRUE = 1
    i = powf(l, disk() == SPIN ? 0.45f : 0.8f) * ring_at(solid, ring) * 1.3f;
  } else {
    const float h = ring_at(heat, ring) * g;  // all its light, as Luminet drew it: flux times g^4
    i = h * h * h * h * (ring < 126 ? 1.25f : 0);
  }
  // Never quite nothing: draw_span's steps round down, and one below zero would be full brightness. Nor quite all: there
  // has to be room for its noise.
  n.gain = (uint16_t) (LEAST + (MOST - LEAST) * std::min(1.0f, sqrtf(std::max(0.0f, i * pass) / BRIGHTEST[lk])));
  n.temp = (uint16_t) (LEAST + temp_no(t) * 2048) & ~1;
}

// ---- a hole at rest: the picture from one table ----------------------------------------------------------------------------
inline float tilt_s = 1, tilt_c = 0, per_px = 1;  // sine and cosine of the tilt; a pixel as a tangent
inline float rest_scale = 600;                    // pixels to one unit of the tangent
inline int mid_y = 240;
static const float B_OF = 41.03913f;              // CAMERA / sqrt(1 - 2 / CAMERA): how wide a ray passes, by its sine
static const float PSI_STEP = 3 * PI_ / (NPSI - 1);

inline float atan2_(float y, float x) {           // good to a ten thousandth
  const float ax = fabsf(x), ay = fabsf(y), a = std::min(ax, ay) / std::max(1e-9f, std::max(ax, ay)), s = a * a;
  float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
  if (ay > ax) r = PI_ / 2 - r;
  if (x < 0) r = PI_ - r;
  return y < 0 ? -r : r;
}
struct Light {       // a ray, by where it is seen
  float fb;          // row of the table
  float psi;         // angle from the camera, round the hole, to where it first meets the disk's plane
  float turn;        // and the direction of that place on the disk, 1 = once round
  float lam;         // its angular momentum about the disk's axis over its energy
};
inline float warp_row(float b) {
  const float d = b - BC, t = logf(1 + fabsf(d) * (1 / WARP_EPS));
  return std::max(0.0f, std::min(NB - 1.001f, ((d < 0 ? -t : t) - WARP_LOW) * (1 / WARP_STEP)));
}
inline Light light_at(float x, float y) {         // pixels right and up from the middle
  const float rho = sqrtf(x * x + y * y + 0.01f), ca = x / rho, sa = y / rho, tan = rho * per_px;
  const float b = tan / sqrtf(1 + tan * tan) * B_OF;
  return {warp_row(b), atan2_(tilt_c, -sa * tilt_s), atan2_(tilt_c * ca, -sa) * (1 / TAU), -b * ca * tilt_s};
}
inline float table2(const uint16_t *t, float row, float col) {
  const int i = (int) row, j = (int) col;
  const float f = row - i, g = col - j;
  t += i * NPSI + j;
  return (t[0] * (1 - g) + t[1] * g) * (1 - f) + (t[NPSI] * (1 - g) + t[NPSI + 1] * g) * f;
}
struct Meet {
  float ring = 999, turn = 0, late = 0, speed = 0, root = 0;
  bool on() const { return ring >= 0 && ring <= 126; }
  float shift(float lam) const { return root / (1 - speed * lam); }
};
// Where the ray meets the disk for the first time (n = 0), behind the hole and back (1), or once more round (2).
inline Meet meet(const Light &l, int n) {
  Meet m;
  const float col = (l.psi + n * PI_) * (1 / PSI_STEP);
  if (col > NPSI - 1.001f) return m;
  const float u = table2(part<uint16_t>(REST_U_AT), l.fb, col) * (U_SPAN / 65535) + U_LOW;
  if (u < 0.05f || u > 0.18f) return m;
  const float q = sqrtf(u);
  m.ring = (1 / q - ring_a) * ring_b;
  if (!m.on()) return m;
  m.speed = u * q, m.root = sqrtf(1 - 3 * u);
  const float late = table2(part<uint16_t>(REST_T_AT), l.fb, col) * (T_SPAN / 65535) - CAMERA;
  m.turn = l.turn, m.late = n * 0.5f + m.speed * late * (1 / TAU);  // the gas has moved on since the light left it
  return m;
}
inline uint16_t turn16(float t) { return (uint16_t) (int32_t) lroundf(t * 65536); }

// Light and shadow of the picture, by cells of 8 x 8 pixels: the glow round bright gas, and how much of the sky gets by.
static const int CELLS = 60;
struct Cell {
  float r, g, b, see;
};
inline Cell *cells = nullptr;
inline float *glow_sum = nullptr;
struct Tint {
  float r, g, b;
};
inline Tint tints[32];

inline void count_cell(const Node &n, int x, int w, int y) {  // w: of how many pixels
  const float i = n.gain * (1 / 65535.0f), v = std::min(5.0f, i * i * BRIGHTEST[look()]) * w * (1 / 64.0f);
  Cell &c = cells[(y >> 3) * CELLS + std::min(CELLS - 1, x >> 3)];
  const Tint &t = tints[n.temp >> 11];
  c.r += v * t.r, c.g += v * t.g, c.b += v * t.b;
  c.see -= cover(n.ring * (1 / 512.0f)) * w * (1 / 64.0f);
}

// Marks the nodes where nothing behind the gas shows, so that it needn't be added to what is there.
inline void find_solid(Span &s) {
  s.solid0 = s.solid1 = 0;
  if (s.step != 8) return;  // light from behind the hole is always added
  Node *n = nodes + s.node;
  int from = -1, last = 0;
  for (int x = s.x0;; last = x, x = std::min<int>((x & -8) + 8, s.x1), n++) {
    // The gas of M87* and Sagittarius A* can be seen through, but it is drawn first, on black.
    const bool on = radio() || cover(n->ring * (1 / 512.0f)) >= 1;
    if (on) n->temp |= 1, last = x;
    if (on && from < 0) from = x;
    if (from >= 0 && (!on || x == s.x1)) {
      if (last - from > s.solid1 - s.solid0) s.solid0 = (int16_t) from, s.solid1 = (int16_t) last;
      from = -1;
    }
    if (x == s.x1) return;
  }
}

struct Scratch {        // one for each core
  Meet near_[61], far_[121];
  float lam[121], glow[2][61][4];
};
inline Scratch *scratch[2];

inline void build_row(int y, int core) {
  const float up = mid_y - y - 0.5f;
  Node *const first = nodes + y * ROW_NODES;
  Node *n = first, *const last = first + ROW_NODES - 2;
  Span *s = spans + y * ROW_SPANS, *const s0 = s;
  // Left and right are mirror images but for the direction of the turning, so half the rays do for both.
  Meet *const near_ = scratch[core]->near_, *const far_ = scratch[core]->far_;
  float *const lam = scratch[core]->lam;
  for (int i = 30; i <= 60; i++) {
    const Light l = light_at(i * 8 - 240.0f, up);
    lam[i * 2] = l.lam, lam[120 - i * 2] = -l.lam;
    near_[i] = meet(l, 0), near_[60 - i] = near_[i], near_[60 - i].turn = -near_[i].turn;
    far_[i * 2] = meet(l, 1), far_[120 - i * 2] = far_[i * 2], far_[120 - i * 2].turn = -far_[i * 2].turn;
  }
  const float wide = 9.5f / B_OF / per_px;  // light from behind the hole is seen within this
  for (int i = 61; i < 120; i += 2) {
    const float x = i * 4 - 240.0f;
    if (x * x + up * up > wide * wide) {
      far_[i] = far_[120 - i] = Meet();
      continue;
    }
    const Light l = light_at(x, up);
    lam[i] = l.lam, lam[120 - i] = -l.lam;
    far_[i] = meet(l, 1), far_[120 - i] = far_[i], far_[120 - i].turn = -far_[i].turn;
  }
  for (int layer = 1; layer >= 0; layer--) {  // what lies behind comes first
    const int step = layer ? 4 : 8, count = 480 / step;
    const Meet *m = layer ? far_ : near_;
    bool open = false;
    auto put = [&](int x, const Meet &at, float lam_) {
      if (n > last) return;
      float pass = 1;
      if (layer) {
        const Meet front = x & 7 ? meet(light_at(x - 240.0f, up), 0) : near_[x >> 3];
        if (front.on()) pass = 1 - cover(front.ring);
      }
      shade(at.ring, at.shift(lam_), pass, *n);
      n->ring = (uint16_t) (LEAST + at.ring * 512), n->turn = turn16(at.turn + at.late);
      n++;
    };
    // The edge of the disk between x (off or on it) and x + step: the last whole pixel on it.
    auto edge = [&](int x, bool on, Meet &best, float &best_lam) {
      int in = on ? x : x + step, out = on ? x + step : x;
      while (abs(in - out) > 1) {
        const int mid = (in + out) / 2;
        const Light l = light_at(mid - 240.0f, up);
        const Meet q = meet(l, layer);
        if (q.on()) in = mid, best = q, best_lam = l.lam;
        else out = mid;
      }
      return in;
    };
    for (int i = 0; i <= count; i++) {
      const bool on = m[i].on(), next = i < count && m[i + 1].on();
      const int x = i * step;
      const float here = lam[i * step / 4];
      if (on) {
        if (!open) {  // (only at the left side of the screen: elsewhere the edge before it opened the span)
          if (s - s0 >= ROW_SPANS || i == count) continue;
          *s = {(int16_t) x, 0, (uint32_t) (n - nodes), (uint32_t) step, 0, 0}, open = true;
        }
        put(x, m[i], here);
        if (!next) {
          Meet e = m[i];
          float l = here;
          const int end = i < count ? edge(x, true, e, l) : x;
          if (end > x) put(end, e, l);
          s->x1 = (int16_t) end, open = false;
          if (s->x1 > s->x0) s++;
        }
      } else if (next && s - s0 < ROW_SPANS) {
        Meet e = m[i + 1];
        float l = lam[(i + 1) * step / 4];
        const int start = edge(x, false, e, l);
        *s = {(int16_t) start, 0, (uint32_t) (n - nodes), (uint32_t) step, 0, 0}, open = true;
        if (start < x + step) put(start, e, l);
      }
    }
  }
  rows[y] = {(uint16_t) (y * ROW_SPANS), (uint16_t) (s - s0)};
  for (Span *q = s0; q < s; q++) find_solid(*q);
}
// The same for a stored picture: only its light is worked out here.
inline void shade_row(const ShotData &d, int y) {
  const uint32_t *at = part<uint32_t>(d.rows_at);
  const int n = std::min<int>(ROW_SPANS, at[y + 1] - at[y]);
  rows[y] = {(uint16_t) (y * ROW_SPANS), (uint16_t) n};
  const SpanData *from = part<SpanData>(d.spans_at) + at[y];
  for (int i = 0; i < n; i++) {
    Span &s = spans[y * ROW_SPANS + i];
    s = {from[i].x0, from[i].x1, from[i].node, from[i].step, 0, 0};
    const int st = s.step;
    const uint16_t *p = part<uint16_t>(d.nodes_at) + s.node * 4;
    Node *q = nodes + s.node;
    for (int x = s.x0;; x = std::min<int>((x & -st) + st, s.x1)) {
      shade(p[0] * (1 / 512.0f), p[2] * (1 / 16384.0f), p[3] * (1 / 65535.0f), *q);
      q->ring = std::max<uint16_t>(LEAST, p[0]), q->turn = p[1];
      p += 4, q++;
      if (x == s.x1) break;
    }
    find_solid(s);
  }
}
inline void count_row(int y, int hop) {  // hop: for how many rows it stands
  for (int k = 0; k < rows[y].n; k++) {
    const Span &s = spans[rows[y].first + k];
    const Node *n = nodes + s.node;
    const int st = s.step;
    for (int x = s.x0; x < s.x1; n++) {
      const int e = std::min<int>((x & -st) + st, s.x1);
      count_cell(*n, x, (e - x) * hop, y);
      x = e;
    }
  }
}

// Light that went right round the hole: a ring too thin for a pixel, kept as single pixels of colour.
struct RingPx {
  uint16_t x, y;
  uint32_t colour;
};
static const int BAND = 8, NBANDS = H / BAND, BAND_RING = 200;
inline RingPx *ring_px = nullptr;
inline uint16_t ring_n[NBANDS];
inline uint32_t *lut = nullptr;            // [temperature][root of the brightness]
inline uint16_t *lut16 = nullptr;          // the same as the panel's colours
static const int LEVELS = 128;
static const float MEAN = 0.36f;           // what the pattern is on average, of its brightest
inline uint32_t thin_colour(const Node &n, float share) {
  const float e = n.gain * (1 / 65535.0f) * MEAN * 1.2f * sqrtf(share);
  return lut[(n.temp >> 11) * LEVELS + std::min(LEVELS - 1, (int) (e * LEVELS))];
}
inline void add_ring(int x, int y, const Node &n, float share) {
  const int b = y >> 3;
  if (ring_n[b] < BAND_RING) ring_px[b * BAND_RING + ring_n[b]++] = {(uint16_t) x, (uint16_t) y, thin_colour(n, share)};
}
inline void build_ring(int band) {
  ring_n[band] = 0;
  const float r = tanf(asinf(BC / B_OF)) / per_px;
  for (int y = band * BAND; y < band * BAND + BAND; y++) {
    const float up = mid_y - y - 0.5f, out = (r + 3) * (r + 3) - up * up, in = (r - 1.5f) * (r - 1.5f) - up * up;
    if (out <= 0) continue;
    const int x1 = (int) sqrtf(out), x0 = in > 0 ? (int) sqrtf(in) : 0;
    for (int x = x0; x <= x1; x++) {
      const float cx = x + 0.5f, d = sqrtf(cx * cx + up * up);
      Light l = light_at(cx, up);
      // The ring here runs from light grazing the hole to where the disk's outer edge is met: found by halving.
      float lo = r, hi = r + 2.5f;
      for (int k = 0; k < 9; k++) {
        const float mid = (lo + hi) / 2, tan = mid * per_px;
        l.fb = warp_row(tan / sqrtf(1 + tan * tan) * B_OF);
        const float col = (l.psi + 2 * PI_) * (1 / PSI_STEP);
        const float u = col > NPSI - 1.001f ? 0 : table2(part<uint16_t>(REST_U_AT), l.fb, col) * (U_SPAN / 65535) + U_LOW;
        (u > 1 / DISKS[REST].r_out ? lo : hi) = mid;
      }
      const float share = std::min(hi - r, std::max(0.0f, std::min(d + 0.5f, hi) - std::max(d - 0.5f, r)));
      if (share < 0.02f) continue;
      const Light here = light_at(cx, up);
      float pass = 1;
      for (int n = 0; n < 2; n++) {
        const Meet m = meet(here, n);
        if (m.on()) pass *= 1 - cover(m.ring);
      }
      if (pass < 0.05f) continue;
      const float u = 1 / 8.0f;  // most of it comes from the brightest part of the disk, about here
      for (int side = -1; side <= 1; side += 2) {
        Node n;
        shade((1 / sqrtf(u) - ring_a) * ring_b, sqrtf(1 - 3 * u) / (1 - u * sqrtf(u) * here.lam * side), pass, n);
        const int px_ = side > 0 ? 240 + x : 239 - x;
        if (px_ >= 0 && px_ < W) add_ring(px_, y, n, share);
      }
    }
  }
}
struct RingData {
  uint16_t x, y;
  uint8_t share, ring, g, see;
};
inline void load_ring(const ShotData &d) {
  memset(ring_n, 0, sizeof ring_n);
  const RingData *p = part<RingData>(d.ring_at);
  for (int i = 0; i < d.rings; i++) {
    Node n;
    shade(p[i].ring * 0.5f, p[i].g * (1 / 64.0f), p[i].see * (1 / 255.0f), n);
    add_ring(p[i].x, p[i].y, n, p[i].share * (1 / 255.0f));
  }
}

// ---- colours ----------------------------------------------------------------------------------------------------------------
inline Tint black_body(float t) {  // after Tanner Helland's fit to the eye's response; linear light, highest channel 1
  t *= 0.01f;
  auto lin = [](float v) { return powf(std::max(0.0f, std::min(255.0f, v)) * (1 / 255.0f), 2.2f); };
  const float r = t <= 66 ? 255 : 329.7f * powf(t - 60, -0.1332f);
  const float g = t <= 66 ? 99.47f * logf(t) - 161.12f : 288.12f * powf(t - 60, -0.0755f);
  const float b = t >= 66 ? 255 : t <= 19 ? 0 : 138.52f * logf(t - 10) - 305.04f;
  return {lin(r), lin(g), lin(b)};
}
inline uint32_t eht_lut[256];  // the colours of the Event Horizon Telescope's pictures
inline void build_colours() {
  const int lk = look();
  const Tint white = black_body(lk == TRUE_ ? 5000 : 6500);  // what the camera takes for white
  for (int t = 0; t < 32; t++) {
    Tint c = black_body(temp_of(t));
    c = {c.r / white.r, c.g / white.g, c.b / white.b};
    const float top = std::max(c.r, std::max(c.g, c.b));
    // True: the colours are drawn out a little, as the screen washes bright ones out
    const float more = lk == TRUE_ ? 1.5f : 1.1f;
    tints[t] = {powf(c.r / top, more), powf(c.g / top, more), powf(c.b / top, more)};
    if (lk == DOTS_1979) tints[t] = {1, 1, 1};
  }
  const uint8_t *e = part<uint8_t>(EHT_COLOURS_AT);
  for (int i = 0; i < 256; i++) {
    const int k = std::min(62, i / 4);
    const float f = std::min(1.0f, i / 4.0f - k);
    float c[3];
    for (int j = 0; j < 3; j++) c[j] = (e[k * 3 + j] * (1 - f) + e[k * 3 + 3 + j] * f) / 255;
    eht_lut[i] = word_of(c[0], c[1], c[2]);
  }
  for (int t = 0; t < 32; t++)
    for (int i = 0; i < LEVELS; i++) {
      const float v = (i + 0.3f) / LEVELS, l = i ? v * v * 8 * BRIGHTEST[lk] : 0;  // the pattern goes up to 8 times its mean
      auto out = [l](float k) { return powf(1 - expf(-l * k), 1 / 2.2f); };
      lut[t * LEVELS + i] = radio() ? eht_lut[(int) (255 * powf(1 - expf(-l * 0.55f), 0.8f))]
                                    : word_of(out(tints[t].r), out(tints[t].g), out(tints[t].b));
      lut16[t * LEVELS + i] = gather(lut[t * LEVELS + i] + (8u << 20 | 4u << 10 | 8u));
    }
}

// ---- the disk's pattern --------------------------------------------------------------------------------------------------------
static const int NRING = 128, NPHI = 256, NPATTERN = 3, NZONE = 8;
static const float LIFE = 1.0f;   // how long a pattern lives, in turns of the innermost ring of its zone
inline uint8_t *weave = nullptr;  // [ring][step round]: root of the gas's brightness here, 255 = 8 times the mean
inline int16_t *pile[2];          // a row of sums for each core
inline uint8_t *swell = nullptr;  // from a sum to that root
inline float *zone = nullptr;     // which zone a ring is in
inline float round_s = 8;         // seconds once round for the fastest ring
inline double sim = 0;            // seconds, at the chosen speed
struct Strand {
  const uint8_t *pattern;
  float age, turn, weight;
};
inline Strand strands[NZONE][2];
struct Spot {                     // a hot spot: a knot of brighter gas that the shear draws out into an arc
  float ring, turn, half, across;
  double born;
  float life;
};
static const int NSPOT = 3;
inline Spot spots[NSPOT];
inline float spot_now[NSPOT];     // how strong each is in this frame
inline double next_spot = 3;

inline uint32_t hash(uint32_t a) {
  a = (a ^ 61) ^ (a >> 16), a *= 9, a ^= a >> 4, a *= 0x27d4eb2d;
  return a ^ (a >> 15);
}
inline float turns_a_second(float k) { return ring_at(omega, k) * (RATE[disk()] / TAU); }
inline void set_disk() {
  const int d = disk();
  const float *t = part<float>(RINGS_AT) + d * 4 * NRING;
  memcpy(omega, t, NRING * 4), memcpy(heat, t + NRING, NRING * 4);
  memcpy(film, t + 2 * NRING, NRING * 4), memcpy(solid, t + 3 * NRING, NRING * 4);
  ring_a = sqrtf(DISKS[d].r_in), ring_b = 126 / (sqrtf(DISKS[d].r_out) - ring_a);
  float top = 0;
  for (int k = 0; k < NRING; k++) top = std::max(top, omega[k]);
  for (int k = 0; k < NRING; k++) zone[k] = std::max(0.0f, std::min(NZONE - 2.0f, log2f(top / omega[k])));
  round_s = TAU / (top * RATE[d]);
  const float depth = look() == DOTS_1979 ? 0.42f : radio() ? 0.9f : 0.86f;
  for (int i = 0; i < 256; i++) {
    const float l = expf(depth * (i - 128) / 32.0f - depth * depth / 2);
    swell[i] = (uint8_t) (255 * sqrtf(std::min(1.0f, l / 8)));
  }
}
inline void set_strands() {
  for (int z = 0; z < NZONE; z++) {
    const double life = LIFE * round_s * (1 << z);
    for (int j = 0; j < 2; j++) {
      const double t = sim / life + j * 0.5 + z * 0.37;
      const uint32_t no = (uint32_t) floor(t), h = hash(no * 2 + j + z * 7919);
      const float f = (float) (t - floor(t));
      // Two unrelated patterns, sine and cosine of the same angle: the mix is as rough as either.
      strands[z][j] = {part<uint8_t>(PATTERN_AT) + h % NPATTERN * NRING * NPHI, (float) (f * life), (h >> 8 & 1023) / 1024.0f,
                       sinf(f * PI_)};
    }
  }
  for (int i = 0; i < NSPOT; i++) {
    Spot &s = spots[i];
    const float a = s.life > 0 ? (float) ((sim - s.born) / s.life) : 2;
    spot_now[i] = a >= 0 && a < 1 ? smooth(0, 0.15f, a) * (1 - smooth(0.45f, 1, a)) : 0;
    if (a >= 1) s.life = 0;
  }
  if (sim >= next_spot) {
    for (Spot &s : spots)
      if (s.life <= 0) {
        s.ring = frange(8, 52), s.turn = frand(), s.half = frange(0.018f, 0.04f), s.across = frange(3.5f, 7);
        s.born = sim, s.life = 1.7f / turns_a_second(s.ring);
        break;
      }
    next_spot = sim + round_s * frange(0.7f, 2.2f);
  }
}
// Adds a ring of a pattern, `from` steps round (24.8), to the sums; weights of 128 in all.
BH_HOT void add_strand(const uint8_t *t, uint32_t from, int weight, int16_t *sum) {
  const int f = from & 255, w1 = weight * f >> 8, w0 = weight - w1, base = 128 * weight;
  int i = from >> 8 & (NPHI - 1);
  int a = t[i];
  for (int k = 0; k < NPHI;) {
    const int run = std::min(NPHI - k, NPHI - 1 - i);
    const uint8_t *p = t + i + 1;
    for (int e = k + run; k < e; k++) {
      const int b = *p++;
      sum[k] += a * w0 + b * w1 - base;
      a = b;
    }
    if (k >= NPHI) break;
    const int b = t[0];
    sum[k++] += a * w0 + b * w1 - base;
    a = b, i = 0;
  }
}
BH_HOT void finish_ring(const int16_t *sum, const uint8_t *map, uint8_t *out) {
  for (int k = 0; k < NPHI; k++) {
    int v = (sum[k] >> 7) + 128;
    v = v < 0 ? 0 : v > 255 ? 255 : v;
    out[k] = map[v];
  }
}
inline void weave_ring(int k, int core) {
  int16_t *sum = pile[core];
  memset(sum, 0, NPHI * 2);
  const int z = (int) zone[k];
  const float f = smooth(0.25f, 0.75f, zone[k] - z), pace = turns_a_second(k);
  for (int e = 0; e < 2; e++) {
    const float share = sqrtf(e ? f : 1 - f);
    if (share < 0.02f) continue;
    for (const Strand &s : strands[z + e]) {
      const int w = (int) (128 * share * s.weight + 0.5f);
      if (w < 2) continue;
      float at = s.turn - pace * s.age;
      at -= floorf(at);
      add_strand(s.pattern + k * NPHI, (uint32_t) (at * NPHI * 256), w, sum);
    }
  }
  for (int i = 0; i < NSPOT; i++) {
    const Spot &s = spots[i];
    const float d = (k - s.ring) / s.across;
    if (spot_now[i] <= 0 || fabsf(d) > 2.4f) continue;
    const float top = spot_now[i] * 13000 * expf(-0.5f * d * d), wide = s.half * NPHI;
    float at = s.turn + pace * (float) (sim - s.born);
    at = (at - floorf(at)) * NPHI;
    for (int j = (int) (at - 2.6f * wide); j <= (int) (at + 2.6f * wide); j++) {
      const float u = (j - at) / wide;
      int16_t &v = sum[j & (NPHI - 1)];
      v = (int16_t) std::min(32000, v + (int) (top * expf(-0.5f * u * u)));
    }
  }
  finish_ring(sum, swell, weave + k * NPHI);
}

// ---- the sky ---------------------------------------------------------------------------------------------------------------------
// The stars creep past behind the hole: the sky turns about the Milky Way's pole once in an hour and a half.
static const double SKY_TURN_S = 5400;
struct Dir {
  int16_t x, y, z;
};
// Where the light of every 8th pixel comes from, as a place on the Milky Way's picture, 16 = a pixel of it. No light: 32767.
inline int16_t *sky_lon = nullptr, *sky_lat = nullptr;
static const int SKYN = CELLS + 1;
inline double sky_s = 0;                  // seconds of drift so far
inline float frame_sky[3][3];             // right, up, away in galactic x, y, z, as blackhole_pack.py sets it
inline uint16_t *back = nullptr;          // glow and Milky Way

inline void build_sky_frame() {
  const float l = SKY_L * TAU / 360, b = SKY_B * TAU / 360, w = SKY_ROLL * TAU / 360;
  const float away[3] = {cosf(b) * cosf(l), cosf(b) * sinf(l), sinf(b)}, right[3] = {sinf(l), -cosf(l), 0};
  const float up[3] = {right[1] * away[2] - right[2] * away[1], right[2] * away[0] - right[0] * away[2],
                       right[0] * away[1] - right[1] * away[0]};
  for (int i = 0; i < 3; i++) {
    frame_sky[0][i] = right[i] * cosf(w) + up[i] * sinf(w);
    frame_sky[1][i] = up[i] * cosf(w) - right[i] * sinf(w);
    frame_sky[2][i] = away[i];
  }
}
inline void build_sky_row(int j) {
  const float *away = part<float>(REST_AWAY_AT);
  for (int i = 0; i < SKYN; i++) {
    Dir d{0, 0, 0};
    if (at_rest()) {
      const float x = i * 8 - 240.0f + 0.01f, y = mid_y - j * 8.0f, rho = sqrtf(x * x + y * y), tan = rho * per_px;
      const float fb = warp_row(tan / sqrtf(1 + tan * tan) * B_OF);
      const int k = (int) fb;
      if (away[k] > 0) {
        const float a = away[k] + (away[k + 1] - away[k]) * (fb - k), s = sinf(a) * 32767 / rho;
        d = {(int16_t) (s * x), (int16_t) (s * y), (int16_t) (-cosf(a) * 32767)};
      }
    } else if (!radio()) {
      d = part<Dir>(SHOTS[shot_no()].sky_at)[j * SKYN + i];
    }
    const int at = j * SKYN + i;
    sky_lat[at] = 32767;
    if (!d.x && !d.y && !d.z) continue;
    float g[3];
    for (int c = 0; c < 3; c++) g[c] = (d.x * frame_sky[0][c] + d.y * frame_sky[1][c] + d.z * frame_sky[2][c]) * (1 / 32767.0f);
    const float flat = sqrtf(g[0] * g[0] + g[1] * g[1]);
    sky_lon[at] = (int16_t) (atan2_(g[1], g[0]) * (16384 / TAU));
    sky_lat[at] = (int16_t) std::max(0.0f, std::min(4079.0f, (1 - atan2_(g[2], flat) * (360 / TAU) / MW_B) * 2048));
  }
}

// Spreads one colour of the cells' light out: a narrow, a middling and a wide glow.
inline float *plane[2], glow_curve[257];  // the curve: by the root of the light, 100 = 1
inline void spread_glow(int colour, int core) {
  static const int REACH[3] = {1, 3, 9};
  static const float SHARE[3] = {0.14f, 0.05f, 0.018f};
  const int N = CELLS * CELLS;
  float *const p = plane[core], *const line = p + N, *const from = (float *) cells + colour, *const sum = glow_sum + colour * N;
  memset(sum, 0, N * 4);
  for (int pass = 0; pass < 3; pass++) {
    for (int i = 0; i < N; i++) p[i] = from[i * 4];
    const int r = REACH[pass];
    for (int way = 0; way < 4; way++)  // twice along the rows, twice along the columns
      for (int j = 0; j < CELLS; j++) {
        float *q = way & 1 ? p + j : p + j * CELLS;
        const int hop = way & 1 ? CELLS : 1;
        for (int i = 0; i < CELLS; i++) line[i] = q[i * hop];
        float run = 0;
        for (int i = 0; i < r; i++) run += line[i];
        for (int i = 0; i < CELLS; i++) {
          if (i + r < CELLS) run += line[i + r];
          if (i - r - 1 >= 0) run -= line[i - r - 1];
          q[i * hop] = run * (1.0f / (2 * r + 1));
        }
      }
    for (int i = 0; i < N; i++) sum[i] += SHARE[pass] * p[i];
  }
  for (int i = 0; i < N; i++) {  // less over the bright gas itself, or its streaks would pale
    const float l = std::max(0.0f, sum[i]);  // the running sums can end a hair below nothing
    from[i * 4] = (0.05f + 0.95f * std::max(0.0f, cells[i].see)) * glow_curve[std::min(256, (int) (sqrtf(l) * 100 + 0.5f))];
  }
}
inline const Cell &cell(int x, int y) {
  return cells[std::max(0, std::min(CELLS - 1, y)) * CELLS + std::max(0, std::min(CELLS - 1, x))];
}
// Next to the hole the whole sky is squeezed into a few pixels, too fine for these cells: it fades out there.
inline bool near_hole(int i, int j) {
  for (int y = std::max(0, j - 2); y <= std::min(SKYN - 1, j + 2); y++)
    for (int x = std::max(0, i - 2); x <= std::min(SKYN - 1, i + 2); x++)
      if (sky_lat[y * SKYN + x] == 32767) return true;
  return false;
}
// Eight pixels of it. c: red, green, blue, 4096 = one step of word_of's, and the sky's share; d: their steps from pixel to
// pixel. la, lo: the place on the Milky Way's picture, 4096 = a pixel of it.
struct Run {
  int c[4], d[4], lo, la, dlo, dla;
};
BH_HOT void back_run(Run q, const uint8_t *milky, const int *tint, const uint32_t *noise, uint16_t *out) {
  for (int x = 0; x < 8; x++) {
    int r = q.c[0], g = q.c[1], b = q.c[2];
    if (milky) {
      const int u = q.lo >> 12 & 1023, v = q.la >> 12, w = v < 0 ? 0 : v > 254 ? 254 : v, fu = q.lo >> 8 & 15, fw = q.la >> 8 & 15;
      const int u1 = (u + 1) & 1023;
      const uint8_t *p = milky + w * 1024, *p1 = p + 1024;
      const int m = ((p[u] * (16 - fu) + p[u1] * fu) * (16 - fw) + (p1[u] * (16 - fu) + p1[u1] * fu) * fw) * (q.c[3] >> 8) >> 6;
      r += m * tint[0] >> 8, g += m * tint[1] >> 8, b += m * tint[2] >> 8;
      q.lo += q.dlo, q.la += q.dla, q.c[3] += q.d[3];
    }
    out[x] = gather(((uint32_t) (r >> 12) << 20 | (uint32_t) (g >> 12) << 10 | (uint32_t) (b >> 12)) + noise[x]);
    q.c[0] += q.d[0], q.c[1] += q.d[1], q.c[2] += q.d[2];
  }
}
// Eight rows of the picture behind the disk: glow and Milky Way, from the corners of each 8 x 8 cell.
inline void paint_back(int j, int core) {
  if (radio() || look() == DOTS_1979) {
    memset(back + j * 8 * W, 0, 8 * W * 2);
    return;
  }
  const uint8_t *milky = part<uint8_t>(MILKY_AT), *hue = part<uint8_t>(MILKY_TINT_AT);
  const int drift = (int) fmod(sky_s / SKY_TURN_S * 16384, 16384.0);
  // glow at the corners
  float (*const gl)[SKYN][4] = scratch[core]->glow;
  for (int e = 0; e < 2; e++)
    for (int i = 0; i < SKYN; i++) {
      const Cell &a = cell(i - 1, j + e - 1), &b = cell(i, j + e - 1), &c = cell(i - 1, j + e), &d = cell(i, j + e);
      gl[e][i][0] = (a.r + b.r + c.r + d.r) / 4, gl[e][i][1] = (a.g + b.g + c.g + d.g) / 4;
      gl[e][i][2] = (a.b + b.b + c.b + d.b) / 4;
      gl[e][i][3] = near_hole(i, j + e) ? 0 : (a.see + b.see + c.see + d.see) / 4;
    }
  for (int i = 0; i < CELLS; i++) {
    const int at[4] = {j * SKYN + i, j * SKYN + i + 1, (j + 1) * SKYN + i, (j + 1) * SKYN + i + 1};
    bool sky = true;
    int lon[4], lat[4];
    for (int k = 0; k < 4; k++) {
      sky = sky && sky_lat[at[k]] != 32767;
      lat[k] = sky_lat[at[k]];
      lon[k] = lon[0] + (k ? (int16_t) ((sky_lon[at[k]] - sky_lon[at[0]]) << 2) / 4 : 0);
      if (!k) lon[0] = sky_lon[at[0]] + drift;
      sky = sky && abs(lon[k] - lon[0]) < 1600;
    }
    if (gl[0][i][3] + gl[0][i + 1][3] + gl[1][i][3] + gl[1][i + 1][3] < 0.1f) sky = false;
    int tint[3] = {255, 255, 255};
    if (sky) {
      const uint8_t *h = hue + ((lat[0] >> 7 & 31) * 128 + ((lon[0] + 65536) >> 7 & 127)) * 3;
      tint[0] = h[0], tint[1] = h[1], tint[2] = h[2];
    }
    static const float UNIT[4] = {496 / 255.0f * 4096, 504 / 255.0f * 4096, 496 / 255.0f * 4096, 0.42f / 256 * 496 / 255 * (1 << 26)};
    for (int y = 0; y < 8; y++) {
      const float v = (y + 0.5f) / 8;
      Run q;
      for (int k = 0; k < 4; k++) {
        const float a = gl[0][i][k] + (gl[1][i][k] - gl[0][i][k]) * v, b = gl[0][i + 1][k] + (gl[1][i + 1][k] - gl[0][i + 1][k]) * v;
        q.c[k] = (int) (a * UNIT[k]), q.d[k] = (int) ((b - a) * UNIT[k] * 0.125f);
      }
      q.lo = (int) ((lon[0] + (lon[2] - lon[0]) * v) * 256), q.la = (int) ((lat[0] + (lat[2] - lat[0]) * v) * 256);
      q.dlo = (int) ((lon[1] + (lon[3] - lon[1]) * v) * 32) - q.lo / 8, q.dla = (int) ((lat[1] + (lat[3] - lat[1]) * v) * 32) - q.la / 8;
      back_run(q, sky ? milky : nullptr, tint, dith[(j * 8 + y) & 31] + (i * 8 & 31), back + (j * 8 + y) * W + i * 8);
    }
  }
}

// Stars. Every one is seen twice: on its own side of the hole, pushed outwards, and, for those nearly behind it, once more
// on the far side close to the ring. Where they are is worked out for a moment a little ahead and they glide there.
struct StarData {
  int16_t v[3];
  int8_t mag, bv;       // 16 = a magnitude, 50 = one of B-V
};
struct Star {
  int16_t x, y, dx, dy;  // 32 = a pixel; the way still to go in this stretch
  uint8_t light, hue, size, band;
};
static const int MAXSTAR = 1800;
static const float STRETCH_S = 1.6f;
inline Star *stars = nullptr, *coming = nullptr;
inline int nstar = 0, ncoming = 0, star_at = 0;
inline uint16_t star_from[NBANDS + 1];
inline double stretch_0 = 0;       // drift at which the present stretch starts
inline float aim0[3][3], aim1[3][3];
static const uint8_t HUES[8][3] = {{165, 190, 255}, {200, 215, 255}, {240, 243, 255}, {255, 246, 230},
                                   {255, 232, 200}, {255, 214, 168}, {255, 194, 138}, {255, 172, 110}};
inline void aim_sky(double s, float m[3][3]) {  // from galactic directions to right, up, away, after s seconds of drift
  const float a = (float) fmod(s / SKY_TURN_S, 1.0) * TAU, c = cosf(a), n = sinf(a);
  for (int i = 0; i < 3; i++) {
    m[i][0] = frame_sky[i][0] * c + frame_sky[i][1] * -n;
    m[i][1] = frame_sky[i][0] * n + frame_sky[i][1] * c;
    m[i][2] = frame_sky[i][2];
  }
}
inline void add_star(float x0, float y0, float x1, float y1, float mag, int bv) {
  if (ncoming >= MAXSTAR || mag > 7.1f || x0 < 2 || y0 < 2 || x0 > W - 3 || y0 > H - 3) return;
  const float l = exp2f((5.2f - mag) * 0.62f);  // gentler than the real factor of 2.5 a magnitude, which no screen can show
  Star &s = coming[ncoming++];
  s.x = (int16_t) (x0 * 32), s.y = (int16_t) (y0 * 32), s.dx = (int16_t) ((x1 - x0) * 32), s.dy = (int16_t) ((y1 - y0) * 32);
  s.size = l < 1.1f ? 0 : l < 2.6f ? 1 : 2;
  s.light = (uint8_t) std::min(255.0f, 125 * l);
  s.hue = (uint8_t) std::max(0, std::min(7, (bv + 20) / 20));
  s.band = (uint8_t) ((int) y0 >> 3);
}
// How far out light is seen that left at angle `a` from the camera, as a tangent, and how much that stretches.
inline float seen_at(float a, float &slope) {
  const float *t = part<float>(SEEN_AT_AT);
  const float k = std::max(0.0f, std::min(510.0f, (a - 1.2f) * (511 / 5.4f)));
  const int i = (int) k;
  slope = (t[i + 1] - t[i]) * (511 / 5.4f);
  return t[i] + slope * (5.4f / 511) * (k - i);
}
inline void place_stars(int from, int to) {
  const StarData *d = part<StarData>(STARS_AT);
  for (int i = from; i < to; i++) {
    const StarData &s = d[i];
    const float vx = s.v[0] * (1 / 32767.0f), vy = s.v[1] * (1 / 32767.0f), vz = s.v[2] * (1 / 32767.0f), mag = s.mag * (1 / 16.0f);
    const float away = aim0[2][0] * vx + aim0[2][1] * vy + aim0[2][2] * vz;
    if (away < 0.64f && mag > 2.0f) continue;     // not near the picture, and too faint to show on the far side
    float p[2][2], b[2], r[2];
    for (int e = 0; e < 2; e++) {
      const float (*m)[3] = e ? aim1 : aim0;
      for (int c = 0; c < 2; c++) p[e][c] = m[c][0] * vx + m[c][1] * vy + m[c][2] * vz;
      const float side = std::max(1e-4f, sqrtf(p[e][0] * p[e][0] + p[e][1] * p[e][1]));
      b[e] = atan2_(side, m[2][0] * vx + m[2][1] * vy + m[2][2] * vz), r[e] = side;
    }
    for (int image = 0; image < 2; image++) {
      float q[2][2], slope = 0, tan = 0;
      for (int e = 0; e < 2; e++) {
        tan = seen_at(image ? PI_ + b[e] : PI_ - b[e], slope);
        const float k = (image ? -tan : tan) * rest_scale / r[e];
        q[e][0] = 240 + p[e][0] * k, q[e][1] = mid_y - p[e][1] * k;
      }
      const float power = std::min(40.0f, std::max(1e-5f, tan * fabsf(slope) / r[1]));
      add_star(q[0][0], q[0][1], q[1][0], q[1][1], mag - 1.0857f * logf(power), s.bv);
    }
  }
}
inline void use_coming() {
  uint16_t count[NBANDS + 1] = {};
  for (int i = 0; i < ncoming; i++) count[coming[i].band + 1]++;
  for (int b = 0; b < NBANDS; b++) count[b + 1] += count[b];
  memcpy(star_from, count, sizeof star_from);
  for (int i = 0; i < ncoming; i++) stars[count[coming[i].band]++] = coming[i];
  nstar = ncoming, ncoming = star_at = 0;
}
inline void start_stars() {
  ncoming = star_at = 0;
  nstar = 0;
  memset(star_from, 0, sizeof star_from);
  if (radio() || look() == DOTS_1979) return;
  if (!at_rest()) {
    const uint16_t *p = part<uint16_t>(SHOTS[shot_no()].stars_at);
    for (int i = 0; i < SHOTS[shot_no()].stars; i++, p += 4) {
      const float x = p[0] * (1 / 64.0f), y = p[1] * (1 / 64.0f);
      add_star(x, y, x, y, (int8_t) (p[2] & 255) * (1 / 16.0f), (int8_t) (p[2] >> 8));
    }
    return use_coming();
  }
  stretch_0 = sky_s;
  aim_sky(stretch_0, aim0), aim_sky(stretch_0 + STRETCH_S, aim1);
  place_stars(0, NSTAR);
  use_coming();
  stretch_0 += STRETCH_S;                   // the next stretch is worked out bit by bit while this one runs
  aim_sky(stretch_0, aim0), aim_sky(stretch_0 + STRETCH_S, aim1);
}
inline bool drifting() { return opt.drift && at_rest() && look() != DOTS_1979; }
inline void step_stars(float dt) {
  if (!drifting()) return;
  sky_s += dt;
  const bool due = sky_s >= stretch_0;
  const int to = due ? NSTAR : std::min(NSTAR, star_at + 320);
  place_stars(star_at, to);
  star_at = to;
  if (!due) return;
  use_coming();
  stretch_0 = std::max(sky_s, stretch_0 + STRETCH_S);
  aim_sky(stretch_0, aim0), aim_sky(stretch_0 + STRETCH_S, aim1);
}
BH_HOT void draw_star(const Star &s, float gone, uint16_t *strip, int y0) {
  const int X = s.x + (int) (s.dx * gone), Y = s.y + (int) (s.dy * gone), cx = X >> 5, cy = Y >> 5;
  static const uint8_t NEAR[3][32] = {  // weight by distance, in quarters of a pixel
      {64, 58, 44, 27, 13, 5, 1, 0},
      {64, 61, 52, 40, 28, 17, 9, 4, 2, 1, 0},
      {64, 64, 63, 58, 48, 36, 25, 17, 11, 8, 6, 5, 4, 3, 2, 1, 1, 0}};
  const int reach = s.size + 2;
  if (cy + reach < y0 || cy - reach >= y0 + BAND || cx < reach || cx >= W - reach) return;
  const Cell &c = cell(cx >> 3, cy >> 3);
  const int light = (int) (s.light * c.see * c.see);
  if (light < 6) return;
  const uint8_t *hue = HUES[s.hue], *near_ = NEAR[s.size];
  for (int y = std::max(y0, cy - reach); y <= std::min(y0 + BAND - 1, cy + reach); y++) {
    const int wy = near_[abs(y * 32 + 16 - Y) >> 3] * light;
    if (!wy) continue;
    uint16_t *out = strip + (y - y0) * W;
    for (int x = cx - reach; x <= cx + reach; x++) {
      const int v = wy * near_[abs(x * 32 + 16 - X) >> 3] >> 12;  // 0..255
      if (v < 4) continue;
      const uint32_t w = (uint32_t) (v * hue[0] >> 7) << 20 | (uint32_t) (v * hue[1] >> 7) << 10 | (uint32_t) (v * hue[2] >> 7);
      out[x] = gather(spread(out[x]) + (w & ~SPARE) + dith[y & 31][x & 31]);
    }
  }
}

// ---- M87* and Sagittarius A* -------------------------------------------------------------------------------------------------------
// The telescope's sharpness is 20 microarcseconds; its pictures are blurred to that. So is the model, on 80 x 80 cells.
enum Stage { MODEL = 0, BLURRED, PHOTOGRAPH };
static const float STAGE_S[3] = {26, 24, 16}, FADE_S = 2.0f;
inline Stage stage = MODEL;
inline float stage_s = 0;
static const int HAZE = 80;
inline uint32_t *haze = nullptr;  // in the same memory as `plane`: they are never needed in the same frame
inline uint16_t *haze_out = nullptr;
BH_HOT void sample_row(int y, uint32_t *sum) {  // every third pixel of every third row
  for (int k = 0; k < rows[y].n; k++) {
    const Span &s = spans[rows[y].first + k];
    const Node *n = nodes + s.node;
    const int st = s.step;
    for (int x = s.x0; x < s.x1; n++) {
      const int e = std::min<int>((x & -st) + st, s.x1), len = e - x;
      const int dr = n[1].ring - n[0].ring, dt = (int16_t) (n[1].turn - n[0].turn), dg = n[1].gain - n[0].gain;
      for (int i = x + (1 + 3 * 480 - x) % 3; i < e; i += 3) {
        const int f = i - x, ring = (n->ring + dr * f / len) >> 9, turn = ((n->turn + dt * f / len) & 65535) >> 8;
        const uint32_t v = weave[ring * NPHI + turn] * (uint32_t) ((n->gain + dg * f / len) >> 6) >> 8;  // 10 bits
        sum[i / 6] += v * v >> 6;
      }
      x = e;
    }
  }
}
// Three even blurs in a row come close to the round one of a telescope. Done along the rows, then along the columns.
inline uint16_t haze_curve[257];
BH_HOT void blur_line(uint32_t *p, int hop, const int *reach) {
  uint32_t two[2][HAZE], *in = two[0], *out = two[1];
  for (int i = 0; i < HAZE; i++) in[i] = p[i * hop];
  for (int pass = 0; pass < 3; pass++) {
    const int r = reach[pass], k = 65536 / (2 * r + 1);
    uint32_t run = 0;
    for (int i = 0; i < r; i++) run += in[i];
    for (int i = 0; i < HAZE; i++) {
      if (i + r < HAZE) run += in[i + r];
      if (i - r - 1 >= 0) run -= in[i - r - 1];
      out[i] = (uint32_t) ((uint64_t) run * k >> 16);
    }
    std::swap(in, out);
  }
  for (int i = 0; i < HAZE; i++) p[i * hop] = in[i];
}
inline void blur_haze(int i, bool columns) {
  static const int M87_R[3] = {7, 7, 7}, SGRA_R[3] = {5, 6, 5};
  const int *reach = opt.view == M87 ? M87_R : SGRA_R;
  if (!columns) return blur_line(haze + i * HAZE, 1, reach);
  blur_line(haze + i, HAZE, reach);
  const float k = opt.view == M87 ? 256 / 1250.0f : 256 / 1450.0f;
  for (int j = 0; j < HAZE; j++) {
    const float v = std::min(255.9f, haze[j * HAZE + i] * k);
    const int n = (int) v;
    haze_out[j * HAZE + i] = (uint16_t) (haze_curve[n] + (haze_curve[n + 1] - haze_curve[n]) * (v - n));
  }
}
// A row of a small smooth picture, `n` cells across, in the telescope's colours.
template <class T> inline void smooth_row(const T *pic, int n, int shift, int y, uint16_t *out) {
  const int px_ = W / n, half = px_ / 2, v = y - half, j = v < 0 ? -1 : v / px_, f = (v - j * px_) * 2 + 1;  // of 2 px_
  const T *a = pic + std::max(0, j) * n, *b = pic + std::min(n - 1, j + 1) * n;
  auto col = [&](int i) { return (int) (((uint32_t) (a[i] << shift) * (2 * px_ - f) + (uint32_t) (b[i] << shift) * f) / (2 * px_)); };
  int p = col(0), x = 0;
  for (; x < half; x++) out[x] = gather(eht_lut[p >> 8] + dith[y & 31][x & 31]);
  for (int i = 0; i < n; i++) {
    const int q = i + 1 < n ? col(i + 1) : p, d = (q - p) / px_;
    int c = p + d / 2;
    for (int e = std::min(W, x + px_); x < e; x++, c += d) out[x] = gather(eht_lut[c >> 8 & 255] + dith[y & 31][x & 31]);
    p = q;
  }
}

// ---- lettering -----------------------------------------------------------------------------------------------------------------------
enum Font { BIG, SMALL };
enum Side { LEFT, RIGHT, MIDDLE };
inline const Glyph &glyph_of(char c, Font f) {
  const int i = (uint8_t) c < 32 || (uint8_t) c > 127 ? 0 : c - 32;  // \x7f is the degree sign
  return f == BIG ? FONT_BIG[i] : FONT_SMALL[i];
}
inline int width(const std::string &s, Font f) {
  int w = 0;
  for (char c : s) w += glyph_of(c, f).step;
  return w;
}
// Calls put(x, y, strength 1..15) for every inked pixel; y is the line the letters stand on.
template <class F> inline void letters(int x, int y, const std::string &s, Font f, F &&put_) {
  for (char c : s) {
    const Glyph &g = glyph_of(c, f);
    const uint8_t *b = (f == BIG ? BITS_BIG : BITS_SMALL) + g.at;
    for (int j = 0; j < g.h; j++, b += (g.w + 1) / 2)
      for (int i = 0; i < g.w; i++) {
        const int a = i & 1 ? b[i / 2] & 15 : b[i / 2] >> 4;
        if (a) put_(x + g.x + i, y + g.y + j, a);
      }
    x += g.step;
  }
}
// The caption: a strip at the foot of the screen, a byte a pixel: dark edge << 4 | letter. It fades in and out.
static const int CAP_H = 64, CAP_Y = H - CAP_H;
inline uint8_t *caption = nullptr;
inline float cap_light = 0;        // 0..1
inline uint32_t cap_ms = 0;        // when it was last called for
inline bool cap_dirty = true;
static const uint32_t CAP_SHOWN_MS = 7000;
inline void say(int x, int y, const std::string &s, Font f, Side side = LEFT) {
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  auto at = [](int i, int j) -> uint8_t * { return i >= 0 && j >= 0 && i < W && j < CAP_H ? caption + j * W + i : nullptr; };
  letters(x, y, s, f, [&](int i, int j, int a) {
    for (int v = -2; v <= 2; v++)
      for (int u = -2; u <= 2; u++)
        if (uint8_t *p = at(i + u, j + v)) *p = std::max<int>(*p >> 4, a * (abs(u) + abs(v) > 2 ? 4 : 9) >> 4) << 4 | (*p & 15);
  });
  letters(x, y, s, f, [&](int i, int j, int a) {
    if (uint8_t *p = at(i, j)) *p = (*p & 0xF0) | std::max<int>(*p & 15, a);
  });
}
inline std::string pace_text() {
  const float v = SPEEDS[opt.speed];
  if (opt.view == M87) return v < 1 ? "1 second = 36 hours" : v > 1 ? "1 second = 6 days" : "1 second = 3 days";
  return v < 1 ? "1 second = 2 minutes" : v > 1 ? "1 second = 8 minutes" : "1 second = 4 minutes";
}
inline int tilt_now() { return at_rest() ? opt.tilt : SHOTS[opt.spin_tilt].tilt; }
inline void draw_caption() {
  memset(caption, 0, CAP_H * W);
  say(16, 28, VIEW_NAMES[opt.view], BIG);
  if (radio()) {
    static const char *WHAT[3] = {"Model", "Model, blurred to the telescope's limit", "EHT image, April 2017"};
    say(16, 53, WHAT[stage], SMALL);
    if (stage != PHOTOGRAPH) say(464, 27, pace_text(), SMALL, RIGHT);
  } else {
    say(16, 53, "Tilt " + std::to_string(tilt_now()) + "\x7f", SMALL);
    say(464, 53, std::string(LOOK_NAMES[opt.look]) + (opt.look == DOTS_1979 ? "" : " look"), SMALL, RIGHT);
  }
}
BH_HOT void letter_row(const uint8_t *in, uint16_t *out, int light) {  // light: 0..16
  for (int x = 0; x < W; x++) {
    if (!in[x]) continue;
    const int dark = (in[x] >> 4) * light, a = (in[x] & 15) * light;  // of 240
    uint32_t p = out[x];
    int r = p >> 11, g = p >> 5 & 63, b = p & 31;
    r -= r * dark >> 8, g -= g * dark >> 8, b -= b * dark >> 8;
    r += (30 - r) * a >> 8, g += (60 - g) * a >> 8, b += (30 - b) * a >> 8;
    out[x] = (uint16_t) (r << 11 | g << 5 | b);
  }
}

// ---- a frame ------------------------------------------------------------------------------------------------------------------------------
inline uint16_t *strips[2], *other_row[2];
// The heart of it: a span of the disk. See Node for the two sums. Where it is solid its colours are put down as they are,
// with the noise in the brightness; elsewhere they are added to what is there, which takes longer.
BH_HOT void draw_span(const Span &s, uint16_t *out, const uint32_t *jy, const uint32_t *dy) {
  static const DRAM_ATTR int32_t PART[9] = {0, 65536, 32768, 21845, 16384, 13107, 10922, 9362, 8192};
  const Node *n = nodes + s.node;
  const uint8_t *const disk_ = weave;
  const uint32_t *const colours = lut;
  const uint16_t *const colours16 = lut16;
  const int st = s.step, x1 = s.x1;
  for (int x = s.x0; x < x1; n++) {
    int e = (x & -st) + st;
    if (e > x1) e = x1;
    const bool solid_ = n[0].temp & n[1].temp & 1;
    if (n[0].gain <= LEAST && n[1].gain <= LEAST && !solid_) {  // all of it hidden
      x = e;
      continue;
    }
    const int32_t k = PART[e - x];
    uint32_t a = (uint32_t) n[0].ring << 16 | n[0].turn, b = (uint32_t) n[0].temp << 16 | n[0].gain;
    const uint32_t da = ((uint32_t) ((n[1].ring - n[0].ring) * (k >> 1) >> 15) << 16) + (((int16_t) (n[1].turn - n[0].turn) * k) >> 16);
    const uint32_t db = ((uint32_t) ((n[1].temp - n[0].temp) * (k >> 1) >> 15) << 16) + (((int32_t) n[1].gain - n[0].gain) * (k >> 1) >> 15);
    if (solid_) {
      for (; x < e; x++) {
        const uint32_t j = jy[x & 31], v = a + j, t = b + (j << 2);
        const uint32_t i = (disk_[(v >> 25) * NPHI + (v >> 8 & (NPHI - 1))] * (b & 0xFFFF) + (j >> 8)) >> 17;
        out[x] = colours16[(t >> 27) * LEVELS + i];
        a += da, b += db;
      }
      continue;
    }
    for (; x < e; x++) {
      const uint32_t j = jy[x & 31], v = a + j, t = b + (j << 2);
      const uint32_t i = disk_[(v >> 25) * NPHI + (v >> 8 & (NPHI - 1))] * (b & 0xFFFF) >> 17;
      out[x] = gather(spread(out[x]) + colours[(t >> 27) * LEVELS + i] + dy[x & 31]);
      a += da, b += db;
    }
  }
}
// What is behind the disk, where it shows.
inline void copy_back(int y, uint16_t *out) {
  const uint16_t *in = back + y * W;
  int x = 0;
  for (int k = 0; k < rows[y].n; k++) {
    const Span &s = spans[rows[y].first + k];
    if (s.solid1 <= s.solid0 || s.solid0 < x) continue;
    memcpy(out + x, in + x, (s.solid0 - x) * 2);
    x = s.solid1;
  }
  memcpy(out + x, in + x, (W - x) * 2);
}
// The 1979 look: a dot of 2 x 2 pixels is inked or not.
BH_HOT void draw_dots(const Span &s, uint16_t *out, const uint8_t *limit) {
  const Node *n = nodes + s.node;
  const int st = s.step;
  for (int x = s.x0; x < s.x1; n++) {
    const int e = std::min<int>((x & -st) + st, s.x1), len = e - x;
    const int dr = n[1].ring - n[0].ring, dt = (int16_t) (n[1].turn - n[0].turn), dg = n[1].gain - n[0].gain;
    for (int i = (x + 1) & -2; i < e; i += 2) {
      const int f = i - x, ring = (n->ring + dr * f / len) >> 9, turn = ((n->turn + dt * f / len) & 65535) >> 8;
      const uint32_t v = weave[ring * NPHI + turn] * (uint32_t) ((n->gain + dg * f / len) >> 7) >> 9;  // 0..255
      if ((v * v >> 5) > limit[i >> 1 & 63]) out[i] = out[i + 1] = 0xEF5B;
    }
    x = e;
  }
}
inline void model_row(int y, uint16_t *out) {
  const int n = rows[y].n;
  const Span *s = spans + rows[y].first;
  for (int k = 0; k < n; k++) draw_span(s[radio() ? n - 1 - k : k], out, jit[y & 31], dith[y & 31]);
}
inline void stage_row(int st, int y, uint16_t *out) {
  if (st == MODEL) memset(out, 0, W * 2), model_row(y, out);
  else if (st == BLURRED) smooth_row(haze_out, HAZE, 0, y, out);
  else smooth_row(part<uint8_t>(opt.view == M87 ? PHOTO_M87_AT : PHOTO_SGRA_AT), PHOTO, 8, y, out);
}
BH_HOT void mix_row(uint16_t *a, const uint16_t *b, int part_) {  // part_: how much of b, 0..32
  const uint32_t M = 0x07E0F81F;
  for (int x = 0; x < W; x++) {
    uint32_t p = a[x], q = b[x];
    p = (p | p << 16) & M, q = (q | q << 16) & M;
    p = (p + ((q - p) * part_ >> 5)) & M;
    a[x] = (uint16_t) (p | p >> 16);
  }
}
BH_HOT void swap_strip(uint16_t *s) {  // the panel wants the high byte first
  uint32_t *p = (uint32_t *) s;
  for (int i = 0; i < W * BAND / 2; i++) p[i] = (p[i] & 0x00FF00FF) << 8 | (p[i] >> 8 & 0x00FF00FF);
}
inline void flush(int y, int n, uint16_t *strip) {
#ifdef ESP_PLATFORM
  swap_strip(strip);
  panel->draw_pixels_at(0, y, W, n, (const uint8_t *) strip, esphome::display::COLOR_BITNESS_565, true);
#else
  memcpy(buf + y * W, strip, W * n * 2);
#endif
}
inline int back_turn = -1;  // the band whose sky is painted anew in this frame, as the stars drift
inline void draw_band(int b, int core) {
  uint16_t *strip = strips[core];
  const int y0 = b * BAND;
  const bool dots = look() == DOTS_1979 && !radio();
  if (radio()) {
    const float left = STAGE_S[stage] - stage_s;
    const int part_ = left < FADE_S ? (int) (32 * (1 - left / FADE_S)) : 0;
    for (int y = y0; y < y0 + BAND; y++) {
      uint16_t *out = strip + (y - y0) * W;
      stage_row(stage, y, out);
      if (part_ > 0) stage_row((stage + 1) % 3, y, other_row[core]), mix_row(out, other_row[core], part_);
    }
  } else if (dots) {
    memset(strip, 0, W * BAND * 2);
    for (int y = y0; y < y0 + BAND; y += 2) {
      uint16_t *out = strip + (y - y0) * W;
      for (int k = 0; k < rows[y].n; k++) draw_dots(spans[rows[y].first + k], out, part<uint8_t>(DOTS_AT) + (y >> 1 & 63) * 64);
      memcpy(out + W, out, W * 2);
    }
  } else {
    if (b == back_turn) paint_back(b, core);
    for (int y = y0; y < y0 + BAND; y++) copy_back(y, strip + (y - y0) * W);
    const float gone = drifting() ? (float) (1 - (stretch_0 - sky_s) / STRETCH_S) : 0;
    for (int i = star_from[std::max(0, b - 1)]; i < star_from[std::min(NBANDS, b + 2)]; i++) draw_star(stars[i], gone, strip, y0);
    for (int y = y0; y < y0 + BAND; y++) model_row(y, strip + (y - y0) * W);
  }
  if (!dots && (!radio() || stage == MODEL))
    for (int i = 0; i < ring_n[b]; i++) {
      const RingPx &p = ring_px[b * BAND_RING + i];
      uint16_t &o = strip[(p.y - y0) * W + p.x];
      if (!radio() || STAGE_S[MODEL] - stage_s > FADE_S) o = gather(spread(o) + p.colour + dith[p.y & 31][p.x & 31]);
    }
  if (cap_light > 0 && y0 >= CAP_Y)
    for (int y = y0; y < y0 + BAND; y++) letter_row(caption + (y - CAP_Y) * W, strip + (y - y0) * W, (int) (cap_light * 17));
  flush(y0, BAND, strip);
}

// A job is cut into small pieces and each core takes the next one when it is ready: core 1 also runs the main loop, so it
// can't be counted on for half.
enum Job { NODES, GLOW, BACK, WEAVE, SAMPLE, BLUR_ROWS, BLUR_COLUMNS, BANDS };
inline volatile Job job = NODES;
inline volatile int pieces = 0;
inline bool quick = false;    // build it roughly
inline bool relight = true;   // and the glow and the sky too
static const int QUICK_BACK = 12;
inline int back_from = 0;     // roughly: only this many bands of the sky at a time, from here on
static const int CLOSED = 1 << 20;
inline std::atomic<int> next_piece{CLOSED};
inline void do_share(int core) {
  for (int i; (i = next_piece++) < pieces;) {
    if (job == NODES) {
      for (int x = 0; x < CELLS && relight; x++) cells[i * CELLS + x] = {0, 0, 0, 1};
      // Under a finger that tilts the disk one row in four has to do, for the picture to keep up with it.
      const int hop = quick ? 4 : 1;  // (only a hole at rest is ever quick)
      for (int y = i * BAND; y < i * BAND + BAND; y++) {
        if (!at_rest()) shade_row(SHOTS[shot_no()], y);
        else if (y % hop == 0) build_row(y + hop / 2, core);
      }
      for (int y = i * BAND; y < i * BAND + BAND; y++) {
        if (y % hop != hop / 2) rows[y] = rows[(y & -hop) + hop / 2];
        else if (relight) count_row(y, hop);
      }
      if (at_rest()) build_ring(i);
      if (!quick) build_sky_row(i);
      if (!quick && i == NBANDS - 1) build_sky_row(NBANDS);
    } else if (job == GLOW) {
      spread_glow(i, core);
    } else if (job == BLUR_ROWS || job == BLUR_COLUMNS) {
      blur_haze(i, job == BLUR_COLUMNS);
    } else if (job == BACK) {
      paint_back((back_from + i) % NBANDS, core);
    } else if (job == WEAVE) {
      for (int k = i * 4; k < i * 4 + 4; k++) weave_ring(k, core);
    } else if (job == SAMPLE) {
      memset(haze + i * HAZE, 0, HAZE * 4);
      sample_row(i * 6 + 1, haze + i * HAZE), sample_row(i * 6 + 4, haze + i * HAZE);
    } else {
      draw_band(i, core);
    }
  }
}
#ifdef ESP_PLATFORM
inline TaskHandle_t painter = nullptr, helper = nullptr;
inline std::atomic<int> helping{0};
inline void helper_task(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    helping = 1;
    do_share(1);
    helping = 0;
  }
}
#endif
inline void together(Job j) {
  job = j;
  pieces = j == WEAVE                                                  ? NRING / 4
           : j == SAMPLE || j == BLUR_ROWS || j == BLUR_COLUMNS ? HAZE
           : j == GLOW                                          ? 3
           : j == BACK && quick                                 ? QUICK_BACK
                                                                : NBANDS;
  next_piece = 0;
#ifdef ESP_PLATFORM
  // If the main loop keeps the helper from starting, this core does it all, and a helper that comes late finds the door
  // closed or joins the next job. Only a piece it has in hand is waited for.
  xTaskNotifyGive(helper);
  do_share(0);
  next_piece = CLOSED;
  while (helping) taskYIELD();
#else
  do_share(0);
  next_piece = CLOSED;
#endif
}

inline bool redo = true, tilting = false;
inline uint32_t tilted_ms = 0;       // when a finger last changed the tilt
static const uint32_t REST_MS = 200;  // the finger rests: time for the full picture
inline uint32_t build_us = 0;
inline int coloured = -1;  // what disk and look the colours are for
inline float view_scale(float tilt) {  // pixels to the tangent: the disk fills the screen from every side
  return 545 + 75 * smooth(30, 66, tilt) + 80 * smooth(66, 86, tilt);
}
inline void rebuild() {
  const uint32_t t0 = esphome::micros();
  if (coloured != disk() * NLOOK + look()) {
    coloured = disk() * NLOOK + look();
    set_disk();
    build_colours();
  }
  quick = tilting && at_rest() && esphome::millis() - tilted_ms < REST_MS;
  if (!quick) back_from = 0;
  relight = !quick || !relight;  // every other time will do while the finger moves
  mid_y = 240;
  if (at_rest()) {
    const float t = opt.tilt * TAU / 360;
    tilt_s = sinf(t), tilt_c = cosf(t);
    rest_scale = view_scale(opt.tilt), per_px = 1 / rest_scale;
    mid_y = 240 + (int) (8 * smooth(40, 84, opt.tilt));  // the arch over the top is higher than the one below is deep
  }
  together(NODES);
  if (!at_rest()) load_ring(SHOTS[shot_no()]);
  if (relight) {
    together(GLOW);
    for (int i = 0; i < CELLS * CELLS; i++) cells[i].see = std::max(0.0f, cells[i].see);
    together(BACK);
  }
  if (quick) back_from = (back_from + QUICK_BACK) % NBANDS;
  else start_stars();
  build_us = esphome::micros() - t0;
}
inline int back_at = 0;
inline void paint(float dt) {
  sim += dt * SPEEDS[opt.speed];
  back_turn = -1;
  if (redo || (quick && esphome::millis() - tilted_ms >= REST_MS)) {
    redo = false;
    rebuild();
  } else if (drifting()) {
    step_stars(dt);
    back_turn = back_at = (back_at + 1) % NBANDS;
  }
  if (radio()) {
    stage_s += dt;
    if (stage_s >= STAGE_S[stage]) stage = (Stage) ((stage + 1) % 3), stage_s = 0, cap_dirty = true;
  }
  if (cap_dirty) cap_dirty = false, draw_caption();
  // For the telescope's two the caption says which of the three pictures it is, so it stays.
  const bool want = radio() || tilting || esphome::millis() - cap_ms < CAP_SHOWN_MS;
  cap_light = std::max(0.0f, std::min(1.0f, cap_light + (want ? dt * 4 : -dt * 1.2f)));
  const bool models = !radio() || stage == MODEL || stage == BLURRED || STAGE_S[stage] - stage_s < FADE_S;
  if (models) set_strands(), together(WEAVE);
  if (radio() && (stage == BLURRED || (stage == MODEL && STAGE_S[stage] - stage_s < FADE_S))) together(SAMPLE), together(BLUR_ROWS), together(BLUR_COLUMNS);
  together(BANDS);
}

// ---- menu -------------------------------------------------------------------------------------------------------------------------------------
inline bool menu = false, menu_dirty = false;
inline uint32_t menu_ms = 0;
struct Box {
  int x, y, w, h;
  bool hit(int px_, int py) const { return px_ >= x && px_ < x + w && py >= y && py < y + h; }
};
inline Box view_box(int i) { return {14 + i % 2 * 229, 32 + i / 2 * 52, 223, 46}; }
inline Box look_box(int i) { return {14 + i * 153, 222, 146, 46}; }
inline Box speed_box(int i) { return {14 + i * 153, 304, 146, 46}; }
inline Box cut_box(int i) { return {14 + i * 92, 386, 86, 46}; }
inline Box drift_box(int i) { return {312 + i * 79, 386, 75, 46}; }
inline void menu_text(int x, int y, const std::string &s, uint16_t c, Side side = LEFT) {
  if (side != LEFT) x -= side == RIGHT ? width(s, SMALL) : width(s, SMALL) / 2;
  letters(x, y, s, SMALL, [c](int i, int j, int a) { put(i, j, mix(get(i, j), c, a / 15.0f)); });
}
inline void draw_menu() {
  fill(hex(0x0A0806));
  const uint16_t white = hex(0xFFFFFF), grey = hex(0xA89C90), cell_ = hex(0x1E1915), on = hex(0x5A3414), pale = hex(0xD0C8BE);
  auto button = [&](Box b, const char *s, bool lit) {
    rect(b.x, b.y, b.w, b.h, lit ? on : cell_);
    if (lit) rect(b.x, b.y, 4, b.h, hex(0xFFAE52));
    menu_text(b.x + b.w / 2 + 1, b.y + b.h / 2 + 6, s, lit ? white : pale, MIDDLE);
  };
  menu_text(14, 23, "View", grey);
  for (int i = 0; i < NVIEW; i++) button(view_box(i), VIEW_NAMES[i], i == opt.view);
  menu_text(14, 213, "Look", grey);
  for (int i = 0; i < NLOOK; i++) button(look_box(i), LOOK_NAMES[i], i == opt.look);
  menu_text(14, 295, "Speed", grey);
  for (int i = 0; i < NSPEED; i++) button(speed_box(i), SPEED_NAMES[i], i == opt.speed);
  menu_text(14, 377, "Change view", grey);
  for (int i = 0; i < NCUT; i++) button(cut_box(i), CUT_NAMES[i], i == opt.cut);
  menu_text(312, 377, "Stars", grey);
  for (int i = 0; i < 2; i++) button(drift_box(i), i ? "Drift" : "Still", i == opt.drift);
  menu_text(240, 464, "Drag up or down on the picture to tilt", grey, MIDDLE);
}

// ---- touch and the two loops --------------------------------------------------------------------------------------------------------------------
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
inline uint32_t view_ms = 0;
inline void changed() {  // the picture has to be worked out anew
  redo = cap_dirty = true;
  cap_ms = esphome::millis();
}
inline void show_view(int v) {
  Lock lock;
  opt.view = (uint8_t) ((v + NVIEW) % NVIEW);
  if (at_rest()) opt.tilt = TILTS[opt.view];
  stage = MODEL, stage_s = 0;
  view_ms = esphome::millis();
  changed();
}
inline void show_look(int l) {
  Lock lock;
  opt.look = (uint8_t) ((l + NLOOK) % NLOOK);
  changed();
}
inline void open_menu(bool open) {
  Lock lock;
  menu = menu_dirty = open;
  menu_ms = esphome::millis();
  if (!open) cap_ms = esphome::millis();
}
inline void menu_tap(int x, int y) {
  menu_ms = esphome::millis();
  menu_dirty = true;
  for (int i = 0; i < NVIEW; i++)
    if (view_box(i).hit(x, y)) {
      show_view(i), save();
      return open_menu(false);
    }
  for (int i = 0; i < NLOOK; i++)
    if (look_box(i).hit(x, y)) return show_look(i), save();
  for (int i = 0; i < NSPEED; i++)
    if (speed_box(i).hit(x, y)) {
      Lock lock;
      opt.speed = i, cap_dirty = true;
      return save();
    }
  for (int i = 0; i < NCUT; i++)
    if (cut_box(i).hit(x, y)) return opt.cut = i, view_ms = esphome::millis(), save();
  for (int i = 0; i < 2; i++)
    if (drift_box(i).hit(x, y)) {
      Lock lock;
      opt.drift = i;
      changed();
      return save();
    }
  open_menu(false);
}
inline int drag_y = 0;
inline float drag_tilt = 0;
inline void handle_touch() {
  if (!menu && pressing() && !radio()) {
    const int dx = px::touch.x - px::touch.down_x, dy = px::touch.y - px::touch.down_y;
    // a quick flick is a swipe; a finger that stays on the glass tilts the disk
    if (!tilting && !px::touch.held_fired && abs(dy) > 14 && abs(dy) > abs(dx) && esphome::millis() - px::touch.down_ms > 260)
      tilting = true, drag_y = px::touch.y, drag_tilt = tilt_now();
    if (tilting && drag_y != px::touch.y) {
      drag_tilt = std::max((float) TILT_MIN, std::min((float) TILT_MAX, drag_tilt + (px::touch.y - drag_y) * 0.25f));
      drag_y = px::touch.y;
      view_ms = cap_ms = esphome::millis();
      if (at_rest() && (int) lroundf(drag_tilt) != opt.tilt) {
        Lock lock;
        opt.tilt = (uint8_t) lroundf(drag_tilt);
        opt.view = opt.tilt >= 78 ? EDGE : opt.tilt >= 36 ? TILTED : ABOVE;  // the name goes with what is seen
        tilted_ms = esphome::millis();
        changed();
      } else if (!at_rest()) {  // only three tilts are stored for the spinning hole: the nearest one
        int best = 0;
        for (int i = 1; i < 3; i++)
          if (fabsf(SHOTS[i].tilt - drag_tilt) < fabsf(SHOTS[best].tilt - drag_tilt)) best = i;
        if (best != opt.spin_tilt) {
          Lock lock;
          opt.spin_tilt = (uint8_t) best;
          changed();
        }
      }
    }
    if (tilting) return;
  }
  if (tilting) {
    tilting = false, pending = NONE;
    tilted_ms = esphome::millis() - REST_MS;
    save();
    return;
  }
  const Event e = poll();
  if (e == NONE) return;
  if (menu) {
    if (e == TAP) menu_tap(event_x, event_y);
    else if (e != HOLD) open_menu(false);
    return;
  }
  if (e == HOLD) open_menu(true);
  else if (e == SWIPE_RIGHT) show_view(opt.view - 1), save();
  else if (e == SWIPE_UP && !radio()) show_look(opt.look + 1), save();
  else if (e == SWIPE_DOWN && !radio()) show_look(opt.look - 1), save();
  else if (e == TAP || e == SWIPE_LEFT) show_view(opt.view + 1), save();
}

inline uint32_t frames = 0, paint_us = 0;
#ifdef ESP_PLATFORM
static const uint32_t FRAME_US = 33000;  // 30 frames a second at most
inline void paint_task(void *) {
  uint32_t last = esphome::micros(), rested = last;
  for (;;) {
    const uint32_t now = esphome::micros();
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

inline void update(const std::string &) {}
inline std::string report() {
  int ns = 0, nr = 0;
  for (int y = 0; y < H; y++) ns += rows[y].n;
  for (int b = 0; b < NBANDS; b++) nr += ring_n[b];
  return std::string("view ") + std::to_string(opt.view) + " look " + std::to_string(opt.look) + " tilt " + std::to_string(tilt_now()) +
         " speed " + std::to_string(opt.speed) + " cut " + std::to_string(opt.cut) + " drift " + std::to_string(opt.drift) +
         " menu " + std::to_string(menu) + " stage " + std::to_string(stage) + " spans " + std::to_string(ns) + " ring " +
         std::to_string(nr) + " stars " + std::to_string(nstar);
}

inline void frame() {
  handle_touch();
  const uint32_t now = esphome::millis();
  if (menu) {
    if (now - menu_ms > 60000) return open_menu(false);
    if (menu_dirty) {
      menu_dirty = false;
      draw_menu();
#ifdef ESP_PLATFORM
      for (int y = 0; y < H; y += BAND) {  // the painter rests while the menu is up, so its strip is free
        memcpy(strips[0], buf + y * W, W * BAND * 2);
        flush(y, BAND, strips[0]);
      }
#endif
    }
    return;
  }
  if (opt.cut && !tilting && esphome::millis() - view_ms > CUT_MIN[opt.cut] * 60000u) show_view(opt.view + 1);
#ifndef ESP_PLATFORM
  static uint32_t last = now;
  paint(std::min(0.1f, (now - last) * 1e-3f));
  last = now;
  frames++;
#else
  static uint32_t rate_ms = 0, f0 = 0;
  if (now - rate_ms >= 20000) {
    ESP_LOGI("blackhole", "%s, %s, tilt %d: %.1f frames/s, %.1f ms each, built in %.0f ms, %d stars, internal free %u, PSRAM free %u KB",
             VIEW_NAMES[opt.view], LOOK_NAMES[look()], tilt_now(), (frames - f0) * 1000.0f / (now - rate_ms), paint_us / 1000.0f,
             build_us / 1000.0f, nstar, (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned) (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    rate_ms = now, f0 = frames;
  }
#endif
}

inline void init() {
  // Most-used first: whatever doesn't fit in internal RAM lands in PSRAM.
  for (int i = 0; i < 2; i++) {
    strips[i] = (uint16_t *) fast_alloc(W * BAND * 2), other_row[i] = (uint16_t *) fast_alloc(W * 2);
    pile[i] = (int16_t *) fast_alloc(NPHI * 2), scratch[i] = (Scratch *) slow_alloc(sizeof(Scratch));
  }
  swell = (uint8_t *) fast_alloc(256);
  weave = (uint8_t *) fast_alloc(NRING * NPHI);
  lut = (uint32_t *) fast_alloc(32 * LEVELS * 4), lut16 = (uint16_t *) fast_alloc(32 * LEVELS * 2);
  for (float **t : {&omega, &heat, &film, &solid, &zone}) *t = (float *) fast_alloc(NRING * 4);
  rows = (RowAt *) fast_alloc(H * sizeof(RowAt));
  for (auto t : {&dith, &jit}) *t = (uint32_t(*)[NOISE]) fast_alloc(NOISE * NOISE * 4);
  nodes = (Node *) slow_alloc(MAXNODE * sizeof(Node));
  spans = (Span *) slow_alloc(H * ROW_SPANS * sizeof(Span));
  ring_px = (RingPx *) slow_alloc(NBANDS * BAND_RING * sizeof(RingPx));
  cells = (Cell *) slow_alloc(CELLS * CELLS * sizeof(Cell));
  glow_sum = (float *) slow_alloc(CELLS * CELLS * 3 * 4);
  plane[0] = (float *) fast_alloc(2 * (CELLS * CELLS + CELLS) * 4), plane[1] = plane[0] + CELLS * CELLS + CELLS;
  static_assert(HAZE * HAZE <= 2 * (CELLS * CELLS + CELLS), "the haze shares this memory");
  haze = (uint32_t *) plane[0];
  for (int i = 0; i <= 256; i++) {
    haze_curve[i] = (uint16_t) (65535 * powf(i / 256.0f, 0.85f));
    glow_curve[i] = 255 * powf(1 - expf(-(i / 100.0f) * (i / 100.0f)), 1 / 1.5f);
  }
  sky_lon = (int16_t *) slow_alloc(SKYN * SKYN * 2), sky_lat = (int16_t *) slow_alloc(SKYN * SKYN * 2);
  stars = (Star *) slow_alloc(MAXSTAR * sizeof(Star)), coming = (Star *) slow_alloc(MAXSTAR * sizeof(Star));
  haze_out = (uint16_t *) slow_alloc(HAZE * HAZE * 2);
  caption = (uint8_t *) slow_alloc(CAP_H * W);
  back = (uint16_t *) slow_alloc(W * H * 2);
  if (!buf) buf = (uint16_t *) slow_alloc(W * H * 2);  // the menu is drawn here
  build_dither();
  build_sky_frame();
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save v{};
  if (pref.load(&v) && v.magic == MAGIC) {
    opt = v;
    opt.view %= NVIEW, opt.look %= NLOOK, opt.speed %= NSPEED, opt.cut %= NCUT, opt.drift &= 1, opt.spin_tilt %= 3;
    opt.tilt = std::max<uint8_t>(TILT_MIN, std::min<uint8_t>(TILT_MAX, opt.tilt));
  }
  rng_state ^= esp_random();
  sim = frange(0, 1000), next_spot = sim + 2;
  sky_s = frand() * SKY_TURN_S;  // another stretch of the sky every time it starts
  view_ms = cap_ms = esphome::millis();
#ifdef ESP_PLATFORM
  mtx = xSemaphoreCreateMutex();
  // The helper first, as the painter calls it at once. It has the main loop's own priority, so the two take turns on
  // core 1: above it, touch and the data from the PC would wait for seconds.
  xTaskCreatePinnedToCore(helper_task, "blackhole2", 6144, nullptr, 1, &helper, 1);
  xTaskCreatePinnedToCore(paint_task, "blackhole", 8192, nullptr, 1, &painter, 0);
#endif
}

}  // namespace blackhole
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
