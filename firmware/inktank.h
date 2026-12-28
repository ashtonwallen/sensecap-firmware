// Ink Tank: coloured ink in water, simulated on the ESP32 itself.
// Presets, picked from a page that opens on hold:
//   STIR        still water: your finger does all the work.
//   DROPS       heavy ink falls in from the top, curls into mushrooms and settles.
//   PLUMES      light ink rises from swaying sources at the bottom.
//   JETS        four nozzles swing about and shoot ink at each other.
//   SPIRALS     unseen stirrers wander through the tank and wind the ink up.
//   LAYERS      coloured bands slide past each other until the edges roll up into waves.
//   WAKE        a current flows past a post and sheds a trail of eddies; drag to move the post.
//   CONVECTION  warm ink rises from a heated floor, cool ink sinks from the top.
//   MARBLING    paper marbling: drops, combs, waves and swirls on a sheet, then a fresh sheet.
// Touch: drag = stir, tap = a drop of ink, hold = the preset page (presets, colours, shuffle timer).
//
// The fluid is Jos Stam's "stable fluids" scheme: velocity on an 80 x 80 grid (semi-Lagrangian advection, pressure
// by over-relaxation started from the last step's answer, vorticity confinement), carrying ink on a 240 x 240 grid
// with three 10-bit channels packed in a word. MARBLING follows Aubrey Jaffer's mathematical marbling: every drop
// or comb stroke is a closed-form map, so a pixel's colour is found by running it back through all of them.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "esphome/core/preferences.h"
#ifdef ESP_PLATFORM
#include "esphome/core/log.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
// Compiled -O2 with the inner loops in IRAM, as lenia.h does: flash code runs through a cache the display shares.
#define INK_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define INK_HOT inline
#endif
#include <atomic>
#include <cmath>
#include <cstdio>

namespace inktank {
using namespace px;
static const float TAU = 6.2831853f;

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

// ---- presets and colours -------------------------------------------------------------------------------------
enum Preset : uint8_t { STIR = 0, DROPS, PLUMES, JETS, SPIRALS, LAYERS, WAKE, CONVECTION, MARBLING, NPRESETS };
static const char *PRESET_NAMES[] = {"STIR", "DROPS", "PLUMES", "JETS", "SPIRALS", "LAYERS", "WAKE", "CONVECTION",
                                     "MARBLING"};
static const int NPAL = 5, NINK = 5;
struct Palette {
  const char *name;
  bool paper;  // ink darkens a light ground instead of glowing on a dark one
  uint32_t ground, ink[NINK];
};
static const Palette PALS[NPAL] = {
    {"NEON", false, 0x04060c, {0xff2d78, 0x12c8ff, 0xffc22a, 0x7440ff, 0x1fe88a}},
    {"EMBER", false, 0x0a0505, {0xff5214, 0xffb52e, 0xc4123c, 0xffe2a8, 0x7a1f6c}},
    {"REEF", false, 0x020a10, {0x0fb8b0, 0x2456f0, 0xc8f4e4, 0x6a38c8, 0xff7a5c}},
    {"PAPER", true, 0xf6f1e4, {0x1a4fb0, 0xd01c3a, 0xf0a010, 0x0a8478, 0x6a2c90}},
    {"SUMI", true, 0xf1ece0, {0x1c2026, 0x2c4a78, 0x6c7c88, 0x15181c, 0xa83420}},
};
static const uint8_t SHUFFLE_MIN[] = {0, 2, 5, 15};
inline int preset = DROPS, pal = 0, shuffle = 0;
struct Save {
  uint32_t magic;
  uint8_t preset, pal, shuffle;
};
static const uint32_t MAGIC = 0x494E4B31;  // INK1
inline esphome::ESPPreferenceObject pref;
inline void save() {
  Save s{MAGIC, (uint8_t) preset, (uint8_t) pal, (uint8_t) shuffle};
  pref.save(&s);
}

// Ink words hold blue, green, red in bits 0-9, 10-19, 20-29: brightness on the dark grounds, absorbance on paper.
static const float ABSORB = 3.2f;  // absorbance of a full channel
static const float GLOW = 0.72f;   // on dark grounds thin ink is lifted a little: shown = ink ^ GLOW
struct Ink {
  int r, g, b;
};
inline Ink inks[NINK];
inline uint16_t *lut = nullptr;  // [channel][dither 0-7][value >> 1]: big-endian 565 bits, ready to be or-ed
inline uint16_t marble565[NINK + 1];
inline uint16_t swap16(uint16_t c) { return (uint16_t) (c >> 8 | c << 8); }
inline void build_palette() {
  const Palette &p = PALS[pal];
  for (int i = 0; i < NINK; i++) {
    int v[3];
    for (int c = 0; c < 3; c++) {
      int s = 16 - 8 * c;
      float ink = ((p.ink[i] >> s) & 255) / 255.0f, gr = ((p.ground >> s) & 255) / 255.0f;
      float q = p.paper ? -logf(std::max(ink, 0.03f) / gr) / ABSORB : powf(std::max(0.0f, (ink - gr) / (1 - gr)), 1 / GLOW);
      v[c] = (int) (std::max(0.0f, std::min(1.0f, q)) * 1023);
    }
    inks[i] = {v[0], v[1], v[2]};
    marble565[i + 1] = hex(p.ink[i]);
  }
  marble565[0] = p.paper ? hex(p.ground) : hex(0x10141f);
  static const uint8_t bits[3] = {5, 6, 5}, shift[3] = {11, 5, 0};
  for (int c = 0; c < 3; c++) {
    float gr = (p.ground >> (16 - 8 * c) & 255) / 255.0f;
    int top = (1 << bits[c]) - 1;
    for (int v = 0; v < 512; v++) {
      float t = v / 511.0f, o = p.paper ? gr * expf(-t * ABSORB) : gr + (1 - gr) * powf(t, GLOW);
      for (int d = 0; d < 8; d++) {
        int q = std::min(top, (int) (o * top + (d + 0.5f) / 8));
        lut[(c * 8 + d) * 512 + v] = swap16((uint16_t) (q << shift[c]));
      }
    }
  }
}

// ---- picture buffers -----------------------------------------------------------------------------------------
// Three pictures of the same size, used as 240 x 240 ink words or 480 x 480 marbling colour numbers. The
// simulation publishes `latest`; the display marks the one it reads in `held`; the third is free to write.
static const int D = 240, BUF_BYTES = D * D * 4;
inline uint32_t *pic[3];
inline std::atomic<int> latest{0}, held{-1};
inline int free_pic() {
  for (int i = 0; i < 3; i++)
    if (i != latest && i != held) return i;
  return 0;
}

// ---- fluid ---------------------------------------------------------------------------------------------------
static const int N = 80, CELL = D / N;
inline float *U, *V, *U2, *V2, *P, *DV, *T;  // velocity (cells a step), pressure, divergence / scratch, buoyancy
inline float *T2;
inline bool wrapx = false;                   // LAYERS, CONVECTION: the left and right edges join
inline uint32_t steps = 0;                   // steps since the preset started
inline float post_x = 20, post_y = 40;       // WAKE: the post, in cells
static const float POST_R = 5.5f;
struct Tuning {
  float swirl, drag, warm, lift;  // vorticity confinement, velocity and T kept per step, force per unit of T
  uint16_t fade;                  // one ink cell in this many loses 1/64 each step (0: never)
};
static const Tuning TUNE[] = {
    {0.06f, 0.9940f, 1.0f, 0.0f, 45},       // STIR
    {0.08f, 0.9985f, 0.9992f, 0.0150f, 19},  // DROPS
    {0.12f, 0.9965f, 0.9965f, 0.0095f, 11},  // PLUMES
    {0.10f, 0.9920f, 1.0f, 0.0f, 10},       // JETS
    {0.04f, 0.9900f, 1.0f, 0.0f, 24},       // SPIRALS
    {0.05f, 0.9990f, 1.0f, 0.0f, 2},        // LAYERS
    {0.03f, 1.0f, 1.0f, 0.0f, 0},           // WAKE
    {0.08f, 0.9970f, 0.9975f, 0.0220f, 15},  // CONVECTION
};

inline uint32_t pack(int r, int g, int b) { return (uint32_t) r << 20 | (uint32_t) g << 10 | (uint32_t) b; }
// A soft round spot of ink: cells move towards the colour by `amount` at the centre.
INK_HOT void splat(float cx, float cy, float r, const Ink &c, float amount) {
  uint32_t *d = pic[latest];
  int x0 = std::max(0, (int) (cx - r)), x1 = std::min(D - 1, (int) (cx + r) + 1);
  int y0 = std::max(0, (int) (cy - r)), y1 = std::min(D - 1, (int) (cy + r) + 1);
  const float ir2 = 1 / (r * r);
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float q = 1 - ((x - cx) * (x - cx) + (y - cy) * (y - cy)) * ir2;
      if (q <= 0) continue;
      int a = (int) (std::min(1.0f, q * 2.2f) * amount * 256);
      uint32_t v = d[y * D + x];
      int R = v >> 20, G = v >> 10 & 1023, B = v & 1023;
      R += ((c.r - R) * a) >> 8, G += ((c.g - G) * a) >> 8, B += ((c.b - B) * a) >> 8;
      d[y * D + x] = pack(R, G, B);
    }
}
// Adds to velocity (cells a step) and buoyancy around a point given in cells.
INK_HOT void push(float cx, float cy, float r, float du, float dv, float dt) {
  int x0 = std::max(0, (int) (cx - r)), x1 = std::min(N - 1, (int) (cx + r) + 1);
  int y0 = std::max(0, (int) (cy - r)), y1 = std::min(N - 1, (int) (cy + r) + 1);
  const float ir2 = 1 / (r * r);
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float q = 1 - ((x - cx) * (x - cx) + (y - cy) * (y - cy)) * ir2;
      if (q <= 0) continue;
      int i = y * N + x;
      U[i] += du * q, V[i] += dv * q, T[i] += dt * q;
    }
}
// Pulls velocity towards (u, v) instead, so a steady hand or nozzle can't run away.
INK_HOT void drive(float cx, float cy, float r, float u, float v, float k) {
  int x0 = std::max(0, (int) (cx - r)), x1 = std::min(N - 1, (int) (cx + r) + 1);
  int y0 = std::max(0, (int) (cy - r)), y1 = std::min(N - 1, (int) (cy + r) + 1);
  const float ir2 = 1 / (r * r);
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float q = 1 - ((x - cx) * (x - cx) + (y - cy) * (y - cy)) * ir2;
      if (q <= 0) continue;
      int i = y * N + x;
      U[i] += (u - U[i]) * q * k, V[i] += (v - V[i]) * q * k;
    }
}

INK_HOT void confine(float eps, float thick) {
  // Curl into DV, then a small force that spins eddies back up where the grid smears them.
  for (int y = 1; y < N - 1; y++) {
    const float *u0 = U + (y - 1) * N, *u1 = U + (y + 1) * N, *v = V + y * N;
    float *w = DV + y * N;
    w[0] = w[N - 1] = 0;
    for (int x = 1; x < N - 1; x++) w[x] = (v[x + 1] - v[x - 1] - u1[x] + u0[x]) * 0.5f;
  }
  for (int y = 2; y < N - 2; y++)
    for (int x = 2; x < N - 2; x++) {
      int i = y * N + x;
      // A touch of thickness. The pressure can't see a ripple two cells long, and the spin below would feed it until
      // the ink grew teeth.
      U[i] += thick * (U[i - 1] + U[i + 1] + U[i - N] + U[i + N] - 4 * U[i]);
      V[i] += thick * (V[i - 1] + V[i + 1] + V[i - N] + V[i + N] - 4 * V[i]);
      float gx = fabsf(DV[i + 1]) - fabsf(DV[i - 1]), gy = fabsf(DV[i + N]) - fabsf(DV[i - N]);
      float m = fabsf(gx) + fabsf(gy);
      if (m < 2e-3f) continue;  // leave nearly still water alone, or it frays the ink's edges
      float k = eps * DV[i] / m;
      U[i] += gy * k, V[i] -= gx * k;
    }
}

inline void walls() {
  for (int i = 0; i < N; i++) {
    V[i] = 0, V[(N - 1) * N + i] = 0;
    if (!wrapx && preset != WAKE) U[i * N] = 0, U[i * N + N - 1] = 0;
  }
}
INK_HOT void project(int iters) {
  const bool wake = preset == WAKE, wrap = wrapx;
  for (int y = 0; y < N; y++) {
    const float *u = U + y * N, *v0 = V + std::max(0, y - 1) * N, *v1 = V + std::min(N - 1, y + 1) * N;
    float *d = DV + y * N;
    for (int x = 1; x < N - 1; x++) d[x] = (u[x + 1] - u[x - 1] + v1[x] - v0[x]) * 0.5f;
    d[0] = (u[1] - (wrap ? u[N - 1] : u[0]) + v1[0] - v0[0]) * 0.5f;
    d[N - 1] = ((wrap ? u[0] : u[N - 1]) - u[N - 2] + v1[N - 1] - v0[N - 1]) * 0.5f;
  }
  const float w = 1.7f, w4 = w * 0.25f, k = 1 - w;
  for (int it = 0; it < iters; it++)
    for (int yy = 0; yy < N; yy++) {
      int y = it & 1 ? N - 1 - yy : yy;  // sweep down, then up
      float *p = P + y * N;
      const float *p0 = P + std::max(0, y - 1) * N, *p1 = P + std::min(N - 1, y + 1) * N, *d = DV + y * N;
      float left = wrap ? p[N - 1] : p[0];
      for (int x = 0; x < N - 1; x++) left = p[x] = k * p[x] + w4 * (left + p[x + 1] + p0[x] + p1[x] - d[x]);
      const int e = N - 1;
      p[e] = wake ? 0 : k * p[e] + w4 * (left + (wrap ? p[0] : p[e]) + p0[e] + p1[e] - d[e]);
    }
  float mean = 0;  // the level of the pressure is free: keep it from drifting
  if (!wake) {
    for (int i = 0; i < N * N; i++) mean += P[i];
    mean /= N * N;
  }
  for (int y = 0; y < N; y++) {
    float *u = U + y * N, *v = V + y * N, *p = P + y * N;
    const float *p1 = P + std::min(N - 1, y + 1) * N, *p0 = P + std::max(0, y - 1) * N;
    float first = p[0], left = wrap ? p[N - 1] : p[0];
    for (int x = 0; x < N; x++) {
      float right = x < N - 1 ? p[x + 1] : (wrap ? first : p[x]);
      u[x] -= (right - left) * 0.5f, v[x] -= (p1[x] - p0[x]) * 0.5f;
      left = p[x];
    }
  }
  if (mean != 0)
    for (int i = 0; i < N * N; i++) P[i] -= mean;
}

INK_HOT void advect_flow(float keep, float tk, bool heat) {
  const bool wrap = wrapx;
  const float hi = N - 1.001f;
  for (int y = 0; y < N; y++)
    for (int x = 0; x < N; x++) {
      const int i = y * N + x;
      float fx = x - U[i], fy = y - V[i];
      fy = fy < 0 ? 0 : (fy > hi ? hi : fy);
      int ix, jx;
      if (wrap) {
        if (fx < 0) fx += N;
        if (fx >= N) fx -= N;
        ix = (int) fx, fx -= ix;
        if (ix >= N) ix = 0;
        jx = ix + 1 < N ? ix + 1 : 0;
      } else {
        fx = fx < 0 ? 0 : (fx > hi ? hi : fx);
        ix = (int) fx, fx -= ix, jx = ix + 1;
      }
      const int iy = (int) fy;
      fy -= iy;
      const int a = iy * N + ix, b = iy * N + jx;
      const float w11 = fx * fy, w01 = fx - w11, w10 = fy - w11, w00 = 1 - fx - w10;
      U2[i] = (U[a] * w00 + U[b] * w01 + U[a + N] * w10 + U[b + N] * w11) * keep;
      V2[i] = (V[a] * w00 + V[b] * w01 + V[a + N] * w10 + V[b + N] * w11) * keep;
      if (heat) T2[i] = (T[a] * w00 + T[b] * w01 + T[a + N] * w10 + T[b + N] * w11) * tk;
    }
  std::swap(U, U2), std::swap(V, V2);
  if (heat) std::swap(T, T2);
}

// Carries the ink one step along the flow: each cell takes the colour found a step upstream. Done row by row in
// three small passes over internal RAM, which the ESP32's few registers handle much faster than one big loop.
struct Row {
  int32_t u[N + 2], v[N + 2];  // the flow along this row at the coarse centres, 24.8 ink cells
  int32_t at[D];               // where each cell's colour comes from: index of the top left of four cells
  uint32_t w[D];               // and their weights, a byte each, adding up to 64
  uint32_t table[1024];        // those weights for every 32nd of a cell across (low bits) and down
};
inline Row *row = nullptr;
inline void build_weights() {
  for (int j = 0; j < 32; j++)
    for (int i = 0; i < 32; i++) {
      int w11 = (i * j + 8) / 16, w01 = 2 * i - w11, w10 = 2 * j - w11;
      row->table[j * 32 + i] = (64 - w11 - w01 - w10) | w01 << 8 | w10 << 16 | w11 << 24;
    }
}
INK_HOT void trace_row(int y, bool wrap, uint32_t &seed) {
  // A position is one word, x in the low half and y in the high half, 8.8 each. It gets a random fraction before
  // it is cut to 1/32 cell, or slow water would creep to the top left.
  int32_t *at = row->at;
  uint32_t *wt = row->w, rn = seed | 1;
  const uint32_t *table = row->table;
  const int32_t *u = row->u + 1, *v = row->v + 1;
  const int32_t hi = ((D - 1) << 8) - 1, turn = D << 8, Y = y << 8;
  for (int X = 1 << 8; X < turn; X += CELL << 8, u++, v++, at += CELL, wt += CELL) {
    // the fine cells left of, on and right of a coarse centre
    const int32_t x1 = X - u[0], y1 = Y - v[0];
    const int32_t dl = (u[0] - u[-1]) * 85 >> 8, dr = (u[1] - u[0]) * 85 >> 8;  // a third of the way
    const int32_t el = (v[0] - v[-1]) * 85 >> 8, er = (v[1] - v[0]) * 85 >> 8;
    rn ^= rn << 13, rn ^= rn >> 17, rn ^= rn << 5;
    if ((uint32_t) (x1 - 1024) < (D - 8) * 256u && (uint32_t) (y1 - 1024) < (D - 8) * 256u &&
        (uint32_t) (dl + 512) < 1024 && (uint32_t) (dr + 512) < 1024 && (uint32_t) (el + 512) < 1024 &&
        (uint32_t) (er + 512) < 1024) {
#define INK_PLACE(k, px, py, noise)                         \
  {                                                         \
    const uint32_t q = ((uint32_t) (py) << 16 | (uint32_t) (px)) + ((noise) & 0x70007); \
    at[k] = (q >> 24) * D + (q >> 8 & 255);                 \
    wt[k] = table[(q >> 14 & 0x3E0) | (q >> 3 & 31)];       \
  }
      INK_PLACE(0, x1 - 256 + dl, y1 + el, rn >> 13)
      INK_PLACE(1, x1, y1, rn >> 10)
      INK_PLACE(2, x1 + 256 - dr, y1 - er, rn >> 7)
#undef INK_PLACE
      continue;
    }
    const int32_t xs[3] = {x1 - 256 + dl, x1, x1 + 256 - dr}, ys[3] = {y1 + el, y1, y1 - er};
    for (int k = 0; k < CELL; k++) {
      int32_t sx = xs[k] + (rn >> (13 - 3 * k) & 7), sy = ys[k] + (rn >> (29 - 3 * k) & 7);
      if (wrap) sx = sx < 0 ? sx + turn : (sx >= turn ? sx - turn : sx);
      sx = sx < 0 ? 0 : (sx > hi ? hi : sx);  // wrapped, the last cell has no right-hand neighbour: a hair is lost
      sy = sy < 0 ? 0 : (sy > hi ? hi : sy);
      at[k] = (sy >> 8) * D + (sx >> 8);
      wt[k] = table[(sy >> 3 & 31) << 5 | (sx >> 3 & 31)];
    }
  }
  seed = rn;
}
INK_HOT void blend_row(const uint32_t *src, uint32_t *dp, uint32_t noise) {
  // Rounding is dithered: to the nearest, faint slopes would stand still in slow water and the ink would grow.
  const int32_t *at = row->at, *end = at + D;
  const uint32_t *wt = row->w;
  const uint32_t RED = 0x3FF0000;
#define INK_RB(v) (((v) & 0x3FF) | (((v) >> 4) & RED))
#define INK_G(v) (((v) >> 10) & 0x3FF)
  for (; at < end; at++, wt++) {
    const uint32_t *q = src + *at;
    const uint32_t a = q[0], b = q[1], g = q[D], h = q[D + 1];
    if (((a ^ b) | (g ^ h) | (a ^ g)) == 0) {  // even patches need no blending
      *dp++ = a;
      continue;
    }
    noise += 0x9E3779B9u;
    const uint32_t up = (noise ^ noise << 9) >> 26;
    uint32_t w = *wt, k = w & 255;     // blue and red share a word with 16 bits each
    uint32_t rb = INK_RB(a) * k + (up | up << 16), gg = INK_G(a) * k + up;
    k = w >> 8 & 255, rb += INK_RB(b) * k, gg += INK_G(b) * k;
    k = w >> 16 & 255, rb += INK_RB(g) * k, gg += INK_G(g) * k;
    k = w >> 24, rb += INK_RB(h) * k, gg += INK_G(h) * k;
    *dp++ = (rb >> 6 & 0x3FF) | (gg >> 6) << 10 | (rb >> 2 & 0x3FF00000);
  }
#undef INK_RB
#undef INK_G
}
// Every `fade` steps each cell gets one turn to move 1/64 of the way to its row's rest colour: clear water, or
// the band in LAYERS.
INK_HOT void advect_ink(int fade, const Ink *rest) {
  const uint32_t *src = pic[latest];
  const int to = free_pic();
  int turn = fade ? (int) (steps * 7 % fade) : 0;
  for (int y = 0; y < D; y++) {
    // velocity along this row, interpolated from the coarse grid (cell centres sit at 3 i + 1)
    float gy = (y - 1) / (float) CELL;
    gy = gy < 0 ? 0 : (gy > N - 1.001f ? N - 1.001f : gy);
    const int iy = (int) gy;
    const float f = (gy - iy) * CELL * 256, e = CELL * 256 - f;
    const float *u0 = U + iy * N, *v0 = V + iy * N;
    int32_t *ru = row->u, *rv = row->v;
    uint32_t rn = rng_state | 1;
    for (int x = 0; x < N; x++) {  // cut to 1/256 cell with a random fraction, or slow water would stand still
      rn ^= rn << 13, rn ^= rn >> 17, rn ^= rn << 5;
      ru[x + 1] = ((int32_t) ((u0[x] * e + u0[x + N] * f) * 256) + (int32_t) (rn & 255)) >> 8;
      rv[x + 1] = ((int32_t) ((v0[x] * e + v0[x + N] * f) * 256) + (int32_t) (rn >> 16 & 255)) >> 8;
    }
    rng_state = rn;
    ru[0] = ru[wrapx ? N : 1], rv[0] = rv[wrapx ? N : 1];
    ru[N + 1] = ru[wrapx ? 1 : N], rv[N + 1] = rv[wrapx ? 1 : N];
    trace_row(y, wrapx, rng_state);
    uint32_t *dst = pic[to] + y * D;
    blend_row(src, dst, rng_state);
    if (fade) {
      const Ink c = rest ? rest[y] : Ink{0, 0, 0};
      for (; turn < D; turn += fade) {
        int v = dst[turn], r = v >> 20, g = v >> 10 & 1023, b = v & 1023;
        dst[turn] = pack(r + ((c.r - r) >> 6), g + ((c.g - g) >> 6), b + ((c.b - b) >> 6));  // rounds down: ends at 0
      }
      turn -= D;
    }
  }
  rng_state |= 1;
  latest = to;
}

// ---- touch, handed from the display loop to the simulation -----------------------------------------------------
struct Drag {
  float x = 0, y = 0;  // where the last step left the finger, in panel pixels
  bool on = false;
  int ink = 0;
  float travelled = 0;
};
inline Drag drag;
struct TapReq {
  volatile bool on = false;
  int x = 0, y = 0;
};
inline TapReq tap;
inline int next_ink = 0;

inline void drop_ink(float px_, float py_, float r, int ink, float t) {  // panel pixels
  splat(px_ / 2, py_ / 2, r, inks[ink], 0.95f);
  if (t != 0) push(px_ / 6, py_ / 6, r / CELL * 1.2f, 0, 0, t);
}
inline void touch_fluid() {
  if (tap.on) {
    tap.on = false;
    next_ink = (next_ink + 1) % NINK;
    if (preset == WAKE) post_x = std::max(8, std::min(56, tap.x / 6)), post_y = std::max(8, std::min(71, tap.y / 6));
    else {
      drop_ink(tap.x, tap.y, 17, next_ink, preset == DROPS ? 1.2f : (preset == PLUMES ? -1.2f : 0));
      for (int k = 0; k < 6; k++) {  // a drop pushes the water outwards as it lands
        float a = k * TAU / 6 + frand();
        push(tap.x / 6.0f + 4 * cosf(a), tap.y / 6.0f + 4 * sinf(a), 4, 0.35f * cosf(a), 0.35f * sinf(a), 0);
      }
    }
  }
  if (!pressing()) {
    drag.on = false;
    return;
  }
  float x = px::touch.x, y = px::touch.y;
  if (!drag.on) {
    drag.on = true, drag.x = x, drag.y = y, drag.travelled = 0;
    return;
  }
  float dx = x - drag.x, dy = y - drag.y, d = sqrtf(dx * dx + dy * dy);
  if (d < 1) return;
  if (drag.travelled < 12 && drag.travelled + d >= 12) next_ink = (next_ink + 1) % NINK;
  drag.travelled += d;
  if (drag.travelled < 12) {
    drag.x = x, drag.y = y;
    return;
  }
  if (preset == WAKE) {
    post_x += (std::max(8.0f, std::min(56.0f, x / 6)) - post_x) * 0.35f;
    post_y += (std::max(8.0f, std::min(71.0f, y / 6)) - post_y) * 0.35f;
  } else {
    int n = std::min(12, 1 + (int) (d / 10));
    float s = std::min(1.0f, 2.6f / (d / 6)) / 6;  // cells a step, at most 2.6
    for (int k = 1; k <= n; k++) {
      float qx = drag.x + dx * k / n, qy = drag.y + dy * k / n;
      drive(qx / 6, qy / 6, 5, dx * s, dy * s, 0.8f);
      splat(qx / 2, qy / 2, 8, inks[next_ink], preset == STIR ? 0.55f : 0.35f);
    }
  }
  drag.x = x, drag.y = y;
}

// ---- the presets' own motion -----------------------------------------------------------------------------------
inline int due_drop = 0, cast_ink[4];
inline float lane_seed = 0;
inline void clear_fluid() {
  for (float *f : {U, V, U2, V2, P, DV, T, T2}) memset(f, 0, N * N * 4);
  int to = free_pic();
  memset(pic[to], 0, BUF_BYTES);
  latest = to;
}
// Horizontal bands of ink, `edge` fine cells of blend between them.
inline Ink band_ink(int y, int bands) {
  static const uint8_t ORDER[] = {0, 1, 2, 3, 4, 1};
  return inks[ORDER[(y * bands / D) % 6] % NINK];
}
static const int BANDS = 6;
inline Ink rest_ink[D];
inline float band_speed(int y) {  // LAYERS: neighbours run opposite ways
  int b = y * BANDS / N;
  return (b & 1 ? -0.42f : 0.42f);
}
inline void start_fluid() {
  clear_fluid();
  steps = 0;
  wrapx = preset == LAYERS || preset == CONVECTION;
  lane_seed = frand() * 100;
  int shift = irange(0, NINK - 1);
  for (int k = 0; k < 4; k++) cast_ink[k] = (k + shift) % NINK;
  due_drop = 0;
  switch (preset) {
    case STIR:  // a few drops to start from
      for (int k = 0; k < 7; k++) drop_ink(irange(70, 410), irange(70, 410), frange(12, 24), k % NINK, 0);
      for (int k = 0; k < 5; k++) push(frange(15, 65), frange(15, 65), 12, frange(-.5f, .5f), frange(-.5f, .5f), 0);
      break;
    case SPIRALS:
      for (int k = 0; k < 12; k++) drop_ink(irange(40, 440), irange(40, 440), frange(16, 30), k % NINK, 0);
      break;
    case LAYERS:
      for (int y = 0; y < D; y++) {
        Ink c = rest_ink[y] = band_ink(y, BANDS);
        for (int x = 0; x < D; x++) pic[latest][y * D + x] = pack(c.r, c.g, c.b);
      }
      for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
          U[y * N + x] = band_speed(y);
          V[y * N + x] = 0.05f * (sinf(TAU * 3 * x / N + y * 0.6f + lane_seed) + sinf(TAU * 5 * x / N - y * 0.3f));
        }
      break;
    case WAKE:
      for (int i = 0; i < N * N; i++) U[i] = 0.8f, V[i] = 0.08f * sinf(i * 0.013f);
      post_x = 18, post_y = 40;
      break;
    case CONVECTION:
      for (int i = 0; i < N * N; i++) T[i] = frange(-.08f, .08f);
      break;
    default: break;
  }
}
INK_HOT void hold_post() {
  const float r2 = POST_R * POST_R;
  for (int y = std::max(0, (int) (post_y - POST_R)); y <= std::min(N - 1, (int) (post_y + POST_R) + 1); y++)
    for (int x = std::max(0, (int) (post_x - POST_R)); x <= std::min(N - 1, (int) (post_x + POST_R) + 1); x++) {
      float dx = x - post_x, dy = y - post_y;
      if (dx * dx + dy * dy <= r2) U[y * N + x] = V[y * N + x] = 0;
    }
}
inline float wob(float t, float a, float b, float ph) { return 0.6f * sinf(t * a + ph) + 0.4f * sinf(t * b + ph * 2.3f); }
inline void act() {
  const float t = steps * 0.01f;
  switch (preset) {
    case DROPS:
      if (--due_drop <= 0) {
        int k = irange(0, NINK - 1);
        float r = frange(9, 19);
        float x = frange(50, 430);
        drop_ink(x, r * 2 + 6, r, k, 0.8f + r * 0.03f);
        push(x / 6, r / CELL + 1, r / CELL * 1.2f, 0, 0.35f, 0);
        due_drop = irange(20, 62);
      }
      break;
    case PLUMES:
      for (int k = 0; k < 3; k++) {
        float x = 240 + (k - 1) * 140 + 50 * wob(t, 0.7f, 1.9f, k * 2.1f + lane_seed);
        float puff = 0.65f + 0.35f * sinf(t * 3.1f + k * 2);
        splat(x / 2, D - 6, 9, inks[cast_ink[k]], 0.5f * puff);
        push(x / 6, N - 3, 3.2f, 0.02f * wob(t, 2.3f, 3.7f, k), 0, -0.17f * puff);
        if (irange(0, 900) == 0) cast_ink[k] = irange(0, NINK - 1);
      }
      break;
    case JETS: {
      static const float at[4][3] = {{5, 5, 0.785f}, {74, 5, 2.356f}, {74, 74, 3.927f}, {5, 74, 5.498f}};
      for (int k = 0; k < 4; k++) {
        float on = sinf(t * 0.55f + k * 1.7f + lane_seed);
        if (on < -0.35f) continue;
        float a = at[k][2] + 0.65f * wob(t, 0.9f, 2.1f, k * 1.9f + lane_seed), s = 1.1f + 0.9f * on;
        drive(at[k][0], at[k][1], 3.5f, s * cosf(a), s * sinf(a), 0.6f);
        splat(at[k][0] * CELL + 1, at[k][1] * CELL + 1, 7, inks[cast_ink[k]], 0.6f);
        if (irange(0, 1100) == 0) cast_ink[k] = irange(0, NINK - 1);
      }
      break;
    }
    case SPIRALS:
      for (int k = 0; k < 4; k++) {
        float ph = k * 1.57f + lane_seed, sp = 0.16f + 0.05f * k;
        float x = 40 + 27 * sinf(t * sp + ph), y = 40 + 27 * cosf(t * sp * 1.31f + ph * 1.7f), dir = k & 1 ? 1 : -1;
        for (int q = 0; q < 8; q++) {  // a ring of little pushes makes one smooth whirl
          float a = q * TAU / 8;
          drive(x + 5 * cosf(a), y + 5 * sinf(a), 3.5f, -dir * 0.75f * sinf(a), dir * 0.75f * cosf(a), 0.10f);
        }
      }
      if (--due_drop <= 0) {
        drop_ink(frange(40, 440), frange(40, 440), frange(13, 26), irange(0, NINK - 1), 0);
        due_drop = irange(35, 90);
      }
      break;
    case LAYERS: {
      for (int y = 0; y < N; y++) {  // keep the bands sliding, and refill their colour a little at a time
        float u = band_speed(y), m = 0;
        float *r = U + y * N;
        for (int x = 0; x < N; x++) m += r[x];
        m = (u - m / N) * 0.02f;
        for (int x = 0; x < N; x++) r[x] += m;
      }
      if (irange(0, 60) == 0) push(irange(5, 74), irange(5, 74), 7, 0, frange(-.35f, .35f), 0);
      break;
    }
    case WAKE: {
      for (int y = 0; y < N; y++)
        for (int x = 0; x < 3; x++) U[y * N + x] = 0.8f, V[y * N + x] = 0.03f * sinf(t * 2.7f);
      uint32_t *d = pic[latest];
      for (int y = 0; y < D; y++) {  // streaks of ink let in from the left
        int lane = y / 12, in = y % 12;
        uint32_t v = 0;
        if (in >= 3 && in < 9) {
          const Ink &c = inks[lane % NINK];
          v = pack(c.r, c.g, c.b);
        }
        for (int x = 0; x < 4; x++) d[y * D + x] = v;
      }
      break;
    }
    case CONVECTION: {
      for (int x = 0; x < N; x++) {
        // warm and cool patches wander along the floor and the ceiling, each with its own ink
        float hot = 0.5f + 0.5f * wob(t, 0.23f, 0.41f, x * 0.16f + lane_seed);
        float cool = 0.5f + 0.5f * wob(t, 0.19f, 0.37f, x * 0.13f - lane_seed);
        for (int y = 0; y < 2; y++) {
          float &c = T[y * N + x], &h = T[(N - 1 - y) * N + x];
          c += (0.35f + 0.6f * cool - c) * 0.12f, h += (-0.35f - 0.7f * hot - h) * 0.12f;
        }
        if ((x + steps) % 4 == 0) {
          splat(x * CELL + 1, D - 1, 6, inks[hot > 0.55f ? 0 : 2], 0.4f);
          splat(x * CELL + 1, 0, 6, inks[cool > 0.55f ? 1 : 3], 0.4f);
        }
      }
      break;
    }
    default: break;
  }
}
inline void step_fluid() {
  const Tuning &k = TUNE[preset];
  act();
  touch_fluid();
  if (k.lift != 0)
    for (int i = 0; i < N * N; i++) V[i] += k.lift * T[i];
  confine(k.swirl, preset == WAKE ? 0 : 0.015f);
  walls();
  if (preset == WAKE) hold_post();
  project(preset == WAKE ? 14 : 8);
  walls();
  if (preset == WAKE) hold_post();
  advect_ink(k.fade, preset == LAYERS ? rest_ink : nullptr);
  advect_flow(k.drag, k.warm, k.lift != 0);
  steps++;
}

// ---- marbling ----------------------------------------------------------------------------------------------------
enum OpType : uint8_t { OP_DROP, OP_COMB, OP_WAVE, OP_SWIRL, OP_STROKE };
struct Op {
  OpType type;
  uint8_t ink;     // OP_DROP: 0 is bare water
  float x, y;      // drop or swirl centre, a point on the comb's first tine, the start of a stroke
  float dx, dy;    // direction the tines move
  float z, l, gap; // size of the push (or drop radius), how far it reaches, tine spacing (or wave length)
  uint16_t ms;     // how long it takes to appear
  float per;       // 1 / gap, or 1 / l for a swirl
};
static const int MAX_OPS = 120, M = 480;
inline Op *ops = nullptr;
inline int nops = 0;
inline uint8_t *base_pic, *exact_pic;  // the sheet before the running op; a sheet being worked out exactly
inline int exact_row = -1;              // -1: base_pic is already exact
inline float *sin256 = nullptr;
inline float fsin(float turns) {
  turns = turns * 256 + 65536;  // the callers stay within a few hundred turns of 0
  int i = (int) turns;
  const float a = sin256[i & 255];
  return a + (sin256[(i + 1) & 255] - a) * (turns - i);
}
inline float smooth(float t) { return t * t * (3 - 2 * t); }
inline float *shrink = nullptr;  // sqrt(1 - t) for t = i / 1023
// Quick 1 / x and 1 / sqrt(x) (a bit trick and Newton steps): the library ones are far too slow per pixel here.
__attribute__((always_inline)) inline float inv(float x) {
  union {
    float f;
    uint32_t i;
  } u{x};
  u.i = 0x7EF311C7u - u.i;
  float y = u.f;
  y *= 2 - x * y;
  return y * (2 - x * y);
}
__attribute__((always_inline)) inline float inv_sqrt(float x) {
  union {
    float f;
    uint32_t i;
  } u{x};
  u.i = 0x5F375A86u - (u.i >> 1);
  float y = u.f;
  y *= 1.5f - 0.5f * x * y * y;
  return y * (1.5f - 0.5f * x * y * y);
}
// Runs (x, y) back through one op done to `amt`; returns an ink if it lands in fresh ink, else -1.
template <int TYPE> __attribute__((always_inline)) inline int undo(const Op &o, float amt, float &x, float &y) {
  const float dx = x - o.x, dy = y - o.y;
  if (TYPE == OP_DROP) {
    const float r2 = o.z * o.z * amt, d2 = dx * dx + dy * dy;
    if (d2 <= r2) return o.ink;
    const float t = r2 * inv(d2) * 1023;
    const int i = (int) t;
    const float s = shrink[i] + (shrink[i + 1] - shrink[i]) * (t - i);
    x = o.x + dx * s, y = o.y + dy * s;
  } else if (TYPE == OP_COMB) {
    const float p = (dx * o.dy - dy * o.dx) * o.per;  // tines numbered across the comb
    const int k = (int) (p + 1000.5f) - 1000;
    const float t = fabsf(p - k), d = t * o.gap;
    float z = amt * o.z * o.l * inv(o.l + d);
    if (o.ink) {  // every other tine the other way, at rest halfway between them
      z *= 1 - 2 * t;
      if (k & 1) z = -z;
    }
    x -= z * o.dx, y -= z * o.dy;
  } else if (TYPE == OP_WAVE) {
    const float z = amt * o.z * fsin((dx * o.dy - dy * o.dx) * o.per);
    x -= z * o.dx, y -= z * o.dy;
  } else if (TYPE == OP_SWIRL) {
    const float d2 = dx * dx + dy * dy;
    if (d2 >= o.l * o.l) return -1;
    const float q = 1 - d2 * inv_sqrt(d2 + 0.01f) * o.per, a = amt * o.z * q * q, s = fsin(a), c = fsin(a + 0.25f);
    x = o.x + dx * c + dy * s, y = o.y + dy * c - dx * s;
  } else {
    const float along = dx * o.dx + dy * o.dy, c = along < 0 ? 0 : (along > o.z ? o.z : along);
    const float ex = dx - c * o.dx, ey = dy - c * o.dy, l2 = o.l * o.l;
    const float z = amt * o.z * 0.9f * l2 * inv(l2 + ex * ex + ey * ey);
    x -= z * o.dx, y -= z * o.dy;
  }
  return -1;
}
// The running op applied to the finished sheet.
template <int TYPE>
__attribute__((always_inline)) inline void warp_as(const Op &o, float amt, const uint8_t *src, uint8_t *dst) {
  for (int j = 0; j < M; j++)
    for (int i = 0; i < M; i++) {
      float x = i, y = j;
      int c = undo<TYPE>(o, amt, x, y);
      if (c < 0) {
        int ix = (int) (x + 0.5f), iy = (int) (y + 0.5f);
        ix = ix < 0 ? 0 : (ix >= M ? M - 1 : ix), iy = iy < 0 ? 0 : (iy >= M ? M - 1 : iy);
        c = src[iy * M + ix];
      }
      *dst++ = c;
    }
}
// One plain function per kind: the ESP32 linker can't place templates themselves in IRAM.
INK_HOT void warp_drop(const Op &o, float amt, const uint8_t *src, uint8_t *dst) { warp_as<OP_DROP>(o, amt, src, dst); }
INK_HOT void warp_comb(const Op &o, float amt, const uint8_t *src, uint8_t *dst) { warp_as<OP_COMB>(o, amt, src, dst); }
INK_HOT void warp_wave(const Op &o, float amt, const uint8_t *src, uint8_t *dst) { warp_as<OP_WAVE>(o, amt, src, dst); }
INK_HOT void warp_swirl(const Op &o, float amt, const uint8_t *src, uint8_t *dst) { warp_as<OP_SWIRL>(o, amt, src, dst); }
INK_HOT void warp_stroke(const Op &o, float amt, const uint8_t *src, uint8_t *dst) { warp_as<OP_STROKE>(o, amt, src, dst); }
inline void warp(const Op &o, float amt, const uint8_t *src, uint8_t *dst) {
  if (o.type == OP_DROP) warp_drop(o, amt, src, dst);
  else if (o.type == OP_COMB) warp_comb(o, amt, src, dst);
  else if (o.type == OP_WAVE) warp_wave(o, amt, src, dst);
  else if (o.type == OP_SWIRL) warp_swirl(o, amt, src, dst);
  else warp_stroke(o, amt, src, dst);
}
INK_HOT void exact_rows(int j0, int j1, uint8_t *dst) {
  for (int j = j0; j < j1; j++)
    for (int i = 0; i < M; i++) {
      float x = i, y = j;
      int c = -1;
      for (const Op *o = ops + nops - 1; o >= ops && c < 0; o--) {
        if (o->type == OP_DROP) c = undo<OP_DROP>(*o, 1, x, y);
        else if (o->type == OP_COMB) undo<OP_COMB>(*o, 1, x, y);
        else if (o->type == OP_WAVE) undo<OP_WAVE>(*o, 1, x, y);
        else if (o->type == OP_SWIRL) undo<OP_SWIRL>(*o, 1, x, y);
        else undo<OP_STROKE>(*o, 1, x, y);
      }
      dst[j * M + i] = c < 0 ? 0 : c;
    }
}

struct Plan {  // the ops still to come on this sheet
  int recipe = 0, stage = 0, left = 0;
  float x[4], y[4];
};
inline Plan plan;
inline bool op_on = false, sheet_done = false;
inline Op cur;
inline uint32_t op_ms = 0, wait_ms = 0;
inline uint32_t now_ms() { return esphome::millis(); }

inline void begin_op(const Op &o) {
  cur = o, op_on = true, op_ms = now_ms();
  cur.per = o.type == OP_SWIRL ? 1 / o.l : (o.gap > 0 ? 1 / o.gap : 0);
}
inline Op make_drop(float x, float y, float r, int ink, int ms = 420) {
  Op o{};
  o.type = OP_DROP, o.ink = ink, o.x = x, o.y = y, o.z = r, o.ms = ms;
  return o;
}
inline Op make_comb(float deg, float gap, float z, float l, bool both, int ms = 2600) {
  Op o{};
  o.type = OP_COMB, o.ink = both, o.gap = gap, o.z = z, o.l = l, o.ms = ms;
  o.dx = cosf(deg * TAU / 360), o.dy = sinf(deg * TAU / 360), o.x = 240 + frange(-gap, gap) / 2, o.y = 240 + frange(-gap, gap) / 2;
  return o;
}
inline Op make_wave(float deg, float len, float z) {
  Op o = make_comb(deg, len, z, 1, false);
  o.type = OP_WAVE;
  return o;
}
inline Op make_swirl(float x, float y, float r, float turns) {
  Op o{};
  o.type = OP_SWIRL, o.x = x, o.y = y, o.l = r, o.z = turns, o.ms = 2200;
  return o;
}
inline void new_plan() {
  plan.recipe = irange(0, 3), plan.stage = 0;
  static const uint8_t DROPS_N[] = {34, 36, 30, 40};
  plan.left = DROPS_N[plan.recipe];
  for (int k = 0; k < 4; k++) plan.x[k] = irange(90, 390), plan.y[k] = irange(90, 390);
}
// Picks the next op of the recipe; false when the sheet is finished.
inline bool next_op(Op &o) {
  if (plan.stage == 0) {
    if (plan.left-- > 0) {
      int n = plan.left;
      if (plan.recipe == 1) {  // floating rings: ink and water by turns at three spots
        int k = n % 3;
        o = make_drop(plan.x[k] + frange(-3, 3), plan.y[k] + frange(-3, 3), 34, n / 3 % 2 ? 0 : 1 + (n / 6 + k) % NINK, 380);
      } else {
        o = make_drop(irange(10, 470), irange(10, 470), frange(42, 78), irange(0, 9) ? irange(1, NINK) : 0, 320);
      }
      return true;
    }
    plan.stage = 1;
  }
  int s = plan.stage++;
  float side = rnd() & 1 ? 0 : 90;
  switch (plan.recipe) {
    case 0:  // gelgit: a wide comb to and fro, then a fine one across it
      if (s == 1) return o = make_comb(0, 60, 95, 9, true), true;
      if (s == 2) return o = make_comb(90, 30, 48, 6, false), true;
      if (s == 3 && (rnd() & 1)) return o = make_comb(270, 60, 60, 8, false), true;
      return false;
    case 1:  // rings disturbed by a breath of air
      if (s == 1) return o = make_wave(side, irange(230, 420), irange(18, 34)), true;
      if (s <= 4) return o = make_swirl(irange(90, 390), irange(90, 390), irange(110, 190), frange(.25f, .6f) * (s & 1 ? 1 : -1)), true;
      if (s == 5) return o = make_wave(90 - side, irange(180, 340), irange(12, 24)), true;
      return false;
    case 2:  // big whorls
      if (s == 1) return o = make_comb(side, 80, 70, 14, true), true;
      if (s <= 5) return o = make_swirl(s & 1 ? 135 : 345, s < 4 ? 135 : 345, 175, s & 1 ? .8f : -.8f), true;
      return false;
    default:  // combed waves
      if (s == 1) return o = make_comb(90, 48, 80, 8, true), true;
      if (s == 2) return o = make_wave(90, irange(120, 200), irange(24, 36)), true;
      if (s == 3) return o = make_comb(0, 40, 55, 7, false), true;
      if (s == 4) return o = make_wave(0, irange(140, 240), irange(16, 26)), true;
      return false;
  }
}
inline void publish(const uint8_t *src) {
  int to = free_pic();
  memcpy(pic[to], src, M * M);
  latest = to;
}
inline void start_marbling() {
  nops = 0, op_on = false, sheet_done = false, exact_row = -1, wait_ms = now_ms();
  memset(base_pic, 0, M * M);
  publish(base_pic);
  new_plan();
  steps = 0;
}
inline void finish_op() {  // `latest` shows the op complete
  memcpy(base_pic, pic[latest], M * M);
  op_on = false;
  if (cur.type == OP_DROP && cur.z > 600) nops = 0, exact_row = -1;  // a fresh sheet
  else if (nops < MAX_OPS) {
    ops[nops++] = cur;
    exact_row = 0;
  } else exact_row = -1;
  if (nops >= MAX_OPS) exact_row = -1;  // too much history: carry on from the picture itself
}
inline uint32_t touched_ms = 0;
inline void marble_touch() {
  Op o{};
  if (tap.on && !op_on) {
    tap.on = false, touched_ms = now_ms(), sheet_done = false;
    next_ink = (next_ink + 1) % NINK;
    begin_op(make_drop(tap.x, tap.y, 48, 1 + next_ink));
    return;
  }
  if (!pressing()) {
    drag.on = false;
    return;
  }
  if (!drag.on) {
    drag.on = true, drag.x = px::touch.x, drag.y = px::touch.y;
    return;
  }
  float dx = px::touch.x - drag.x, dy = px::touch.y - drag.y, d = sqrtf(dx * dx + dy * dy);
  if (d < 22 || op_on) return;
  touched_ms = now_ms();
  o.type = OP_STROKE, o.x = drag.x, o.y = drag.y, o.dx = dx / d, o.dy = dy / d, o.z = std::min(d, 90.0f), o.l = 18, o.ms = 60;
  drag.x = px::touch.x, drag.y = px::touch.y;
  begin_op(o);
}
// One slice of work, so touches and preset changes never wait long. Returns false when there was nothing to do.
inline bool step_marbling() {
  uint32_t now = now_ms();
  marble_touch();
  if (op_on) {
    float t = std::min(1.0f, (now - op_ms) / (float) cur.ms);
    int to = free_pic();
    warp(cur, cur.type == OP_DROP ? t : smooth(t), base_pic, (uint8_t *) pic[to]);
    latest = to;
    steps++;
    if (t >= 1) finish_op(), wait_ms = now;
    return true;
  }
  if (exact_row >= 0 && (now - touched_ms > 700 || touched_ms == 0)) {
    exact_rows(exact_row, exact_row + 16, exact_pic);
    exact_row += 16;
    if (exact_row >= M) {
      std::swap(base_pic, exact_pic);
      publish(base_pic);
      exact_row = -1;
    }
    return true;  // the next op waits for it, so roughness from the moving picture never builds up
  }
  if (touched_ms && now - touched_ms < 15000) return false;  // your turn
  touched_ms = 0;
  if (sheet_done) {
    if (now - wait_ms > 25000) {
      sheet_done = false;
      new_plan();
      begin_op(make_drop(240, 240, 700, 0, 2600));  // clear water from the middle pushes the old sheet away
    }
    return false;
  }
  if (now - wait_ms < (plan.stage ? 700u : 90u) || nops >= MAX_OPS - 1) {
    if (nops >= MAX_OPS - 1) sheet_done = true;
    return false;
  }
  Op o;
  if (next_op(o)) begin_op(o);
  else sheet_done = true, wait_ms = now;
  return true;
}

// ---- drawing -----------------------------------------------------------------------------------------------------
static const int STRIP = 8;
inline uint16_t *strip = nullptr;
inline uint32_t banner_ms = 0;
inline bool banner = false;
inline uint32_t zero_pair[1];  // two pixels of clear water
INK_HOT void ink_row(const uint32_t *a, const uint32_t *b, int y, uint16_t *out) {
  // One panel row, halfway between ink rows a and b (or a itself), with halfway pixels in between. The two
  // dither levels of a row alternate by pixel; the four rows of the pattern spread eight levels.
  static const uint8_t LEVEL[4][4] = {{0, 4, 1, 5}, {6, 2, 7, 3}, {1, 5, 0, 4}, {7, 3, 6, 2}};
  const uint32_t LOW = ~(1u | 1u << 10 | 1u << 20);
  const uint8_t *lv = LEVEL[y & 3];
  const uint16_t *l0 = lut + lv[0] * 512, *l1 = lut + lv[1] * 512, *l2 = lut + lv[2] * 512, *l3 = lut + lv[3] * 512;
#define INK_AVG(p, q) (((p) & (q)) + ((((p) ^ (q)) & LOW) >> 1))
#define INK_OUT(l, v) (uint16_t) (l[(v) >> 21] | l[4096 + ((v) >> 11 & 511)] | l[8192 + ((v) >> 1 & 511)])
  uint32_t p = a == b ? a[0] : INK_AVG(a[0], b[0]);
  uint32_t *o = (uint32_t *) out;
  for (int x = 1; x <= D; x += 2) {
    uint32_t q = a[x], w = b[x];
    if (q != w) q = INK_AVG(q, w);
    uint32_t r = q;
    if (x < D - 1) {
      r = a[x + 1], w = b[x + 1];
      if (r != w) r = INK_AVG(r, w);
    }
    uint32_t m = INK_AVG(p, q), n = INK_AVG(q, r);
    if (p == q && q == r && p == 0) *o++ = zero_pair[0], *o++ = zero_pair[0];
    else {
      *o++ = INK_OUT(l0, p) | (uint32_t) INK_OUT(l1, m) << 16;
      *o++ = INK_OUT(l2, q) | (uint32_t) INK_OUT(l3, n) << 16;
    }
    p = r;
  }
#undef INK_AVG
#undef INK_OUT
}
INK_HOT void marble_row(const uint8_t *a, const uint8_t *b, const uint16_t *mix2, uint16_t *out) {
  // Each pixel is the average of a 2 x 2 block, which softens the stair-steps along the edges.
  int c = a[0] * 6 + b[0];
  for (int x = 0; x < M; x++) {
    int e = x < M - 1 ? a[x + 1] * 6 + b[x + 1] : c;
    uint16_t v;
    if (c == e) v = mix2[c];
    else {
      uint16_t p = mix2[c], q = mix2[e];
      v = (p & q) + (((p ^ q) & 0xF7DE) >> 1);
    }
    *out++ = (uint16_t) (v >> 8 | v << 8);
    c = e;
  }
}
inline void flush(int y, int rows) {
#ifdef ESP_PLATFORM
  panel->draw_pixels_at(0, y, 480, rows, (const uint8_t *) strip, esphome::display::COLOR_BITNESS_565, true);
#else
  for (int i = 0; i < 480 * rows; i++) buf[y * 480 + i] = swap16(strip[i]);
#endif
}
inline void strip_text(int y0, int rows, int cx, int ty, const char *s, uint16_t c, int scale) {
  int x0 = cx - text_width(s, scale) / 2;
  for (int j = std::max(y0, ty); j < std::min(y0 + rows, ty + 7 * scale); j++)
    for (int i = 0; s[i]; i++) {
      uint8_t g = glyph(s[i])[(j - ty) / scale];
      for (int k = 0; k < 5 * scale; k++)
        if (g & (16 >> (k / scale))) strip[(j - y0) * 480 + x0 + i * 6 * scale + k] = swap16(c);
    }
}
inline void draw_picture() {
  int h;
  do h = latest, held = h;
  while (latest != h);
  const uint16_t name_c = PALS[pal].paper ? hex(0x202428) : hex(0xf4f4f4);
  const bool marble = preset == MARBLING;
  zero_pair[0] = swap16(hex(PALS[pal].ground)) * 0x10001u;
  uint16_t mix2[36];
  if (marble)
    for (int i = 0; i < 36; i++) mix2[i] = mix(marble565[i / 6], marble565[i % 6], 0.5f);
  for (int y = 0; y < 480; y += STRIP) {
    if (marble) {
      const uint8_t *m = (const uint8_t *) pic[h];
      for (int j = 0; j < STRIP; j++)
        marble_row(m + (y + j) * M, m + std::min(M - 1, y + j + 1) * M, mix2, strip + j * 480);
    } else {
      for (int j = 0; j < STRIP / 2; j++) {
        int r = y / 2 + j;
        const uint32_t *a = pic[h] + r * D;
        ink_row(a, a, r * 2, strip + j * 960);
        ink_row(a, pic[h] + std::min(D - 1, r + 1) * D, r * 2 + 1, strip + j * 960 + 480);
      }
      if (preset == WAKE) {  // the post, with a lit rim
        float cx = post_x * 6 + 3, cy = post_y * 6 + 3, R = POST_R * 6 + 2;
        const uint16_t body = swap16(PALS[pal].paper ? hex(0x3a3f46) : hex(0x2a2f3a)), rim = swap16(hex(0x9aa4b4));
        for (int j = 0; j < STRIP; j++) {
          float dy = y + j - cy, q = R * R - dy * dy;
          if (q <= 0) continue;
          float w = sqrtf(q), in = (R - 2.5f) * (R - 2.5f) - dy * dy, wi = in > 0 ? sqrtf(in) : 0;
          const int a0 = std::max(0, (int) (cx - w)), b0 = std::min(479, (int) (cx + w));
          const int a1 = (int) (cx - wi) + 1, b1 = (int) (cx + wi);
          for (int x = a0; x <= b0; x++) strip[j * 480 + x] = x >= a1 && x <= b1 && wi > 0 ? body : rim;
        }
      }
    }
    if (banner) strip_text(y, STRIP, 240, 440, PRESET_NAMES[preset], name_c, 3);
    flush(y, STRIP);
  }
  held = -1;
}

inline void draw_menu() {
  fill(hex(0x090b11));
  const uint16_t white = hex(0xffffff), grey = hex(0x98a0ac), cell = hex(0x161a23), on = hex(0x2b3446);
  text_center(240, 14, "INK TANK", white, 3);
  for (int i = 0; i < NPRESETS; i++) {
    int x = 16 + i % 3 * 152, y = 48 + i / 3 * 80;
    rect(x, y, 144, 72, i == preset ? on : cell);
    rect(x, y, 144, 5, hex(PALS[0].ink[i % NINK]));
    text_center(x + 72, y + 20, PRESET_NAMES[i], i == preset ? white : hex(0xc4cad4), 2);
    text_center(x + 72, y + 46, i == STIR ? "BY HAND" : "AUTO", grey, 2);
  }
  text(16, 296, "COLOURS", grey, 2);
  for (int k = 0; k < NPAL; k++) {
    int x = 16 + k * 91, y = 318;
    if (k == pal) rect(x - 3, y - 3, 90, 50, white);
    rect(x, y, 84, 44, hex(PALS[k].ground));
    for (int i = 0; i < NINK; i++) rect(x + 5 + i * 15, y + 8, 14, 28, hex(PALS[k].ink[i]));
    text_center(x + 42, y + 52, PALS[k].name, k == pal ? white : grey, 2);
  }
  text(16, 400, "SHUFFLE", grey, 2);
  for (int k = 0; k < 4; k++) {
    int x = 16 + k * 114;
    char a[12];
    if (SHUFFLE_MIN[k]) snprintf(a, sizeof a, "%d MIN", SHUFFLE_MIN[k]);
    else snprintf(a, sizeof a, "OFF");
    rect(x, 422, 106, 44, k == shuffle ? on : cell);
    text_center(x + 53, 437, a, k == shuffle ? white : hex(0xc4cad4), 2);
  }
}

// ---- driver --------------------------------------------------------------------------------------------------------
// The simulation has core 0 to itself in a task; the display loop on core 1 draws the newest picture.
inline volatile bool ui_wants = false;
inline bool menu = false, menu_dirty = false;
inline int shown = -1;
inline uint32_t step_us = 0, draw_us = 0, total_steps = 0, total_draws = 0, rate_ms = 0, shuffle_ms = 0;
static const uint32_t STEP_US = 33000;  // 30 steps a second at most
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
inline bool sim_once() {
  uint32_t t0 = esphome::micros();
  if (preset == MARBLING) return step_marbling();
  step_fluid();
  total_steps++;
  step_us = (step_us * 7 + (esphome::micros() - t0)) / 8;
  return true;
}
#ifdef ESP_PLATFORM
inline void sim_task(void *) {
  uint32_t due = esphome::micros(), yielded = due;
  for (;;) {
    uint32_t now = esphome::micros();
    if (ui_wants || menu || (preset != MARBLING && (int32_t) (now - due) < 0)) {
      vTaskDelay(1);
      yielded = esphome::micros();
      continue;
    }
    due += STEP_US;
    if ((int32_t) (now - due) > 0) due = now;  // running behind: don't try to catch up
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool worked = sim_once();
    xSemaphoreGive(mtx);
    if (!worked || esphome::micros() - yielded > 100000) vTaskDelay(worked ? 1 : 3), yielded = esphome::micros();
  }
}
#endif

inline void start_preset() {
  drag.on = false, tap.on = false, touched_ms = 0;
  if (preset == MARBLING) wrapx = false, start_marbling();
  else start_fluid();
  banner = true, banner_ms = shuffle_ms = esphome::millis();
  shown = -1;
}
inline void menu_tap() {
  menu_dirty = true;
  if (event_y >= 48 && event_y < 288) {
    int i = std::min(2, std::max(0, event_x - 12) / 152) + (event_y - 48) / 80 * 3;
    preset = std::min<int>(NPRESETS - 1, i);
    start_preset();
    menu = false;
    save();
  } else if (event_y >= 306 && event_y < 390) {
    pal = std::min(NPAL - 1, std::max(0, event_x - 14) / 91);
    build_palette();
    if (preset != MARBLING) start_preset();  // the ink in the tank is stored in the old colours
    save();
  } else if (event_y >= 412) {
    shuffle = std::min(3, std::max(0, event_x - 12) / 114);
    shuffle_ms = esphome::millis();
    save();
  }
}
inline void handle_touch() {
  Event e = poll();
  if (e == NONE) return;
  if (menu) {
    Lock lock;
    if (e == TAP) menu_tap();
    else menu = false;
    if (!menu) shown = -1;
    return;
  }
  if (e == HOLD) {
    Lock lock;
    menu = menu_dirty = true;
  } else if (e == TAP && abs(px::touch.x - event_x) < 20 && abs(px::touch.y - event_y) < 20) {
    // (a short drag also ends as a TAP)
    tap.x = event_x, tap.y = event_y, tap.on = true;
  }
}
inline void frame() {
  handle_touch();
  uint32_t now = esphome::millis();
  if (menu) {
    if (menu_dirty) {
      memset(prev, 0xA5, W * H * 2);  // the panel holds the tank, not the last menu
      draw_menu();
      // a colour that happens to match the marker would be skipped, and none here does
      present();
      menu_dirty = false;
    }
    return;
  }
  if (pressing()) shuffle_ms = now;
  if (shuffle && now - shuffle_ms > SHUFFLE_MIN[shuffle] * 60000u) {
    Lock lock;
    int p = irange(1, NPRESETS - 2);  // any other preset that runs by itself
    preset = p >= preset && preset ? p + 1 : p;
    start_preset();
  }
  if (banner && now - banner_ms > 2500) banner = false, shown = -1;
#ifndef ESP_PLATFORM
  sim_once();
#endif
  int l = latest;
  if (l != shown) {
    uint32_t t0 = esphome::micros();
    draw_picture();
    shown = l;
    total_draws++;
    draw_us = (draw_us * 7 + (esphome::micros() - t0)) / 8;
  }
#ifdef ESP_PLATFORM
  static uint32_t s0 = 0, d0 = 0;
  if (now - rate_ms >= 20000) {
    float s = (now - rate_ms) / 1000.0f;
    ESP_LOGI("inktank", "%s: %.1f steps/s, %.1f frames/s, step %.1f ms, draw %.1f ms, ops %d, internal free %u",
             PRESET_NAMES[preset], (total_steps - s0) / s, (total_draws - d0) / s, step_us / 1000.0f, draw_us / 1000.0f,
             nops, (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    rate_ms = now, s0 = total_steps, d0 = total_draws;
  }
#endif
}
inline void update(const std::string &) {}
inline std::string report() {
  float e = 0, top = 0;
  for (int i = 0; i < N * N; i++) e += U[i] * U[i] + V[i] * V[i], top = std::max(top, fabsf(U[i]) + fabsf(V[i]));
  uint32_t lit = 0;
  for (int i = 0; i < D * D; i++) lit += pic[latest][i] != 0;
  char t[160];
  snprintf(t, sizeof t, "%s steps %u speed %.3f top %.2f lit %.2f ops %d", PRESET_NAMES[preset], (unsigned) steps,
           sqrtf(e / (N * N)), top, lit / (float) (D * D), nops);
  return t;
}
inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  // Most-read first: whatever doesn't fit in internal RAM lands in PSRAM.
  strip = (uint16_t *) fast_alloc(480 * STRIP * 2);
  lut = (uint16_t *) fast_alloc(3 * 8 * 512 * 2);
  sin256 = (float *) fast_alloc(256 * 4);
  row = (Row *) fast_alloc(sizeof(Row));
  ops = (Op *) fast_alloc(MAX_OPS * sizeof(Op));
  shrink = (float *) fast_alloc(1026 * 4);
  for (int i = 0; i < 1026; i++) shrink[i] = sqrtf(std::max(0.0f, 1 - i / 1023.0f));
  build_weights();
  for (float **f : {&P, &DV, &U, &V, &U2, &V2, &T, &T2}) *f = (float *) fast_alloc(N * N * 4);
  for (int i = 0; i < 256; i++) sin256[i] = sinf(TAU * i / 256);
  for (auto &p : pic) p = (uint32_t *) slow_alloc(BUF_BYTES);
  base_pic = (uint8_t *) slow_alloc(M * M), exact_pic = (uint8_t *) slow_alloc(M * M);
  Save s{};
  if (pref.load(&s) && s.magic == MAGIC) {
    preset = s.preset % NPRESETS, pal = s.pal % NPAL, shuffle = s.shuffle % 4;
  }
  build_palette();
  start_preset();
#ifdef ESP_PLATFORM
  mtx = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(sim_task, "inktank", 8192, nullptr, 1, nullptr, 0);
#endif
}

}  // namespace inktank
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
