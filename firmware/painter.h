// Painter's clock: a generative painting that paints itself stroke by stroke over each hour and
// starts a fresh canvas on the hour. Every hour gets a different style and palette (coast in
// dabs, pointillism, colour blocks, ink-wash mountains, colour fields, flow strokes, stained glass,
// woodcut sky). The hour is worked into the picture as large soft numerals; the minutes show as
// how far along the painting is (it is finished at :56). A small palette and brush move about
// the canvas while it paints.
// Touch: tap shows the time plainly for a few seconds, swipe left/right paints this hour in the
// next style, swipe up shows the last eight finished hours (swipe down or tap closes).
// The finished hours' seeds are saved to flash, so the gallery survives a reboot.
#pragma once

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "pixels.h"
#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"

namespace painter {
using namespace px;

static const int NSTYLE = 8;
static const int PAINT_SECS = 56 * 60;  // painting is done at :56
static const int NGAL = 8, TH = 32;     // gallery size, thumbnail side (160 / 5)

// ---- small helpers --------------------------------------------------------------------------
inline uint32_t hash(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352d;
  x ^= x >> 15;
  x *= 0x846ca68b;
  x ^= x >> 16;
  return x;
}
struct Rng {
  uint32_t s;
  explicit Rng(uint32_t seed) : s(hash(seed) | 1) {}
  uint32_t u() {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
  }
  float f() { return (u() & 0xFFFFFF) / 16777216.0f; }
  float r(float a, float b) { return a + (b - a) * f(); }
  int i(int a, int b) { return a + (int) (u() % (uint32_t) (b - a + 1)); }
};
inline uint16_t lerp565(uint16_t a, uint16_t b, int t) {  // t 0..256
  t = std::clamp(t, 0, 256);
  int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
  return ((ar + ((br - ar) * t >> 8)) << 11) | ((ag + ((bg - ag) * t >> 8)) << 5) | (ab + ((bb - ab) * t >> 8));
}
inline uint16_t jit(uint16_t c, Rng &r, int amt) {  // amt in 565 steps of red/blue
  int cr = (c >> 11) + r.i(-amt, amt), cg = ((c >> 5) & 63) + r.i(-amt * 2, amt * 2), cb = (c & 31) + r.i(-amt, amt);
  return (std::clamp(cr, 0, 31) << 11) | (std::clamp(cg, 0, 63) << 5) | std::clamp(cb, 0, 31);
}
inline uint16_t bright(uint16_t c, int k) {  // k 256 = same
  int r = (c >> 11) * k >> 8, g = ((c >> 5) & 63) * k >> 8, b = (c & 31) * k >> 8;
  return (std::min(r, 31) << 11) | (std::min(g, 63) << 5) | std::min(b, 31);
}
inline float fract(float v) { return v - floorf(v); }

// ---- canvas -------------------------------------------------------------------------------------
struct Canvas {
  uint16_t *img = nullptr;  // 160x160
  uint8_t *mask = nullptr;  // soft numeral mask, 0..255
  uint8_t *cell = nullptr;  // stained glass: site index | 0x80 inside the numerals
  uint32_t seed = 0;
  uint8_t style = 0, hour12 = 12;
  int n = 0, done = 0;
  uint16_t pal[8] = {};
  uint16_t ground = 0;
  float p[8] = {};
  int16_t ridge[4][W];
  uint8_t perm[200];
  uint8_t sx[100], sy[100];
  int nsites = 0;
  int ox = 0, oy = 0, cs = 12, ncols = 5;  // numeral layout (glyph cell size)
  char digits[4] = "12";
  int last_x = 80, last_y = 80;
  uint16_t last_c = 0;
  int m(int x, int y) const { return (x < 0 || y < 0 || x >= W || y >= H) ? 0 : mask[y * W + x]; }
  bool in(int x, int y, Rng &r, int soft = 50) const { return m(x, y) > 128 + r.i(-soft, soft); }
};

// A random point well inside the numerals (falls back to anywhere).
inline void numeral_point(const Canvas &c, Rng &r, int &x, int &y, int need = 170) {
  for (int t = 0; t < 16; t++) {
    x = c.ox + r.i(0, c.ncols * c.cs), y = c.oy + r.i(0, 7 * c.cs);
    if (c.m(x, y) > need) return;
  }
}
inline void blend(Canvas &c, int x, int y, uint16_t col, int a) {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  uint16_t &d = c.img[y * W + x];
  d = a >= 256 ? col : lerp565(d, col, a);
}
// A tapered brush stroke with bristle streaks.
inline void dab(Canvas &c, float x, float y, float ang, float len, float wid, uint16_t col, int a, Rng &r,
                int bristle = 2) {
  float dx = cosf(ang), dy = sinf(ang), nx = -dy, ny = dx;
  int nb = std::max(1, (int) (wid * 1.6f));
  uint16_t bc[12];
  for (int b = 0; b < nb && b < 12; b++) bc[b] = jit(col, r, bristle);
  for (float t = 0; t <= len; t += 0.7f) {
    float u = t / len, taper = sqrtf(std::max(0.05f, sinf(u * 3.14159f)));
    float w = wid * taper;
    for (int b = 0; b < nb && b < 12; b++) {
      float o = (b / (float) std::max(1, nb - 1) - 0.5f) * w;
      blend(c, (int) (x + dx * t + nx * o + 0.5f), (int) (y + dy * t + ny * o + 0.5f), bc[b], a);
    }
  }
  c.last_x = (int) (x + dx * len * 0.5f), c.last_y = (int) (y + dy * len * 0.5f), c.last_c = col;
}

// Same, but pixels inside the numerals take `colin`, so every stroke keeps the digits legible.
inline void dab2(Canvas &c, float x, float y, float ang, float len, float wid, uint16_t col, uint16_t colin, int a, Rng &r) {
  float dx = cosf(ang), dy = sinf(ang), nx = -dy, ny = dx;
  int nb = std::max(1, (int) (wid * 1.6f)), edge = 128 + r.i(-20, 20);
  for (float t = 0; t <= len; t += 0.7f) {
    float u = t / len, w = wid * sqrtf(std::max(0.05f, sinf(u * 3.14159f)));
    for (int b = 0; b < nb; b++) {
      float o = (b / (float) std::max(1, nb - 1) - 0.5f) * w;
      int qx = (int) (x + dx * t + nx * o + 0.5f), qy = (int) (y + dy * t + ny * o + 0.5f);
      blend(c, qx, qy, c.m(qx, qy) > edge ? colin : col, a);
    }
  }
  c.last_x = (int) (x + dx * len * 0.5f), c.last_y = (int) (y + dy * len * 0.5f), c.last_c = col;
}
// Numerals: the 5x7 glyphs blown up, then blurred so the corners come out soft.
inline void make_mask(Canvas &c, uint8_t *tmp) {
  snprintf(c.digits, sizeof c.digits, "%d", c.hour12);
  const char *s = c.digits;
  int nd = strlen(s);
  c.cs = nd == 1 ? 14 : 12;
  c.ncols = nd == 1 ? 5 : 11;
  c.ox = 80 - c.ncols * c.cs / 2;
  c.oy = 78 - 7 * c.cs / 2;
  memset(c.mask, 0, W * H);
  for (int d = 0; d < nd; d++) {
    const uint8_t *g = glyph(s[d]);
    for (int r = 0; r < 7; r++)
      for (int k = 0; k < 5; k++)
        if (g[r] & (16 >> k)) {
          int x0 = c.ox + (d * 6 + k) * c.cs, y0 = c.oy + r * c.cs;
          for (int y = y0; y < y0 + c.cs; y++)
            for (int x = x0; x < x0 + c.cs; x++)
              if (x >= 0 && y >= 0 && x < W && y < H) c.mask[y * W + x] = 255;
        }
  }
  // two box-blur passes (radius 4), horizontal then vertical
  const int R = 4;
  for (int pass = 0; pass < 2; pass++) {
    for (int y = 0; y < H; y++) {
      int sum = 0;
      for (int x = -R; x <= R; x++) sum += c.mask[y * W + std::clamp(x, 0, W - 1)];
      for (int x = 0; x < W; x++) {
        tmp[y * W + x] = sum / (2 * R + 1);
        sum += c.mask[y * W + std::min(W - 1, x + R + 1)] - c.mask[y * W + std::max(0, x - R)];
      }
    }
    for (int x = 0; x < W; x++) {
      int sum = 0;
      for (int y = -R; y <= R; y++) sum += tmp[std::clamp(y, 0, H - 1) * W + x];
      for (int y = 0; y < H; y++) {
        c.mask[y * W + x] = sum / (2 * R + 1);
        sum += tmp[std::min(H - 1, y + R + 1) * W + x] - tmp[std::max(0, y - R) * W + x];
      }
    }
  }
}
// The blocky glyph cell under (x, y), for the colour-block style.
inline bool glyph_cell(const Canvas &c, int x, int y) {
  if (x < c.ox || y < c.oy) return false;
  int col = (x - c.ox) / c.cs, row = (y - c.oy) / c.cs;
  if (row >= 7 || col >= c.ncols) return false;
  int d = col / 6, k = col % 6;
  if (k == 5 || !c.digits[d]) return false;
  return glyph(c.digits[d])[row] & (16 >> k);
}
inline void linen(Canvas &c, uint16_t base) {
  c.ground = base;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int v = ((x + y) & 1) ? 248 : 262;
      if ((hash(x * 7 + y * 131 + c.seed) & 15) == 0) v -= 14;
      c.img[y * W + x] = bright(base, v);
    }
}

// ---- 0: coast in dabs --------------------------------------------------------------------------
static const uint32_t COAST[4][8] = {
    // sky top, sky low, sea deep, sea light, rock, rock light, pine, numerals
    {0xd98fa8, 0xf7d3a4, 0x3d5a80, 0x9ab8cc, 0x8a7a7a, 0xc9a99a, 0x2e4a3a, 0x2f6f84},  // dawn
    {0x5e9ad6, 0xd2e8f6, 0x1f5f8b, 0x74b4cc, 0x8f8a86, 0xd2c4b8, 0x2c5a3a, 0xf0803a},  // day
    {0x4a3a78, 0xf0a070, 0x2a3d66, 0xd88f6a, 0x6e5a5a, 0xb7826a, 0x1e3326, 0xffe48a},  // dusk
    {0x0b1430, 0x2a3a6a, 0x0b1a33, 0x2f4f7a, 0x3a3a48, 0x5a5a70, 0x0e1a16, 0xf2e2a0},  // night
};
inline int light_of(int hour24) { return hour24 >= 5 && hour24 < 9 ? 0 : hour24 < 16 && hour24 >= 9 ? 1 : hour24 >= 16 && hour24 < 20 ? 2 : 3; }
inline float coast_land(int x) { return x > 96 ? 76 - (x - 96) * 0.42f : 999; }
inline uint16_t coast_col(Canvas &c, int x, int y, Rng &r, float &ang) {
  const uint16_t *P = c.pal;
  float H0 = 76, top = coast_land(x), shore = 128 + sinf(x * 0.07f + c.p[0]) * 5 + sinf(x * 0.19f) * 2;
  uint16_t col;
  ang = r.r(-0.25f, 0.25f);
  // lighthouse
  int lx = 140;
  float lt = coast_land(lx);
  if (x >= lx - 3 && x <= lx + 3 && y > lt - 26 && y < lt + 2) {
    ang = 1.57f;
    col = (y > lt - 16 && y < lt - 11) ? hex(0xc8403a) : hex(0xf2eee4);
    if (y < lt - 22) col = P[7] == hex(0xf0803a) ? hex(0x404048) : hex(0xffe9a0);
    return col;
  }
  // pines on the headland
  static const int PX[6] = {104, 112, 121, 129, 150, 156};
  for (int k = 0; k < 6; k++) {
    float base = coast_land(PX[k]) + 2, h = 12 + (k * 5) % 9;
    if (y < base && y > base - h && std::abs(x - PX[k]) < (y - (base - h)) * 0.32f + 0.5f) {
      ang = 1.57f + r.r(-0.3f, 0.3f);
      return P[6];
    }
  }
  if (y >= top) {  // headland
    ang = r.r(-0.8f, 0.8f);
    col = y < top + 4 ? lerp565(P[6], hex(0x6a8a4a), 120) : lerp565(P[4], P[5], (int) (r.f() * 200));
  } else if (y < H0) {  // sky
    col = lerp565(P[0], P[1], (int) (std::clamp(y / H0, 0.0f, 1.0f) * 256));
    if (light_of(c.p[1]) == 3 && r.u() % 60 == 0) col = hex(0xf0f0e0);
  } else if (y < shore) {  // sea
    float d = (y - H0) / (shore - H0);
    col = lerp565(P[3], P[2], (int) (std::clamp(d * 1.3f, 0.0f, 1.0f) * 256));
    if (r.u() % 7 == 0) col = lerp565(col, P[1], 140);  // glints
    ang = r.r(-0.08f, 0.08f);
  } else {  // foreground rocks
    ang = r.r(-0.9f, 0.9f);
    col = lerp565(P[4], P[5], (int) (r.f() * 256));
    if ((x + y) % 9 == 0) col = bright(col, 180);
  }
  return col;
}
inline void coast_setup(Canvas &c, int hour24) {
  int L = light_of(hour24);
  for (int k = 0; k < 8; k++) c.pal[k] = hex(COAST[L][k]);
  c.p[0] = (c.seed % 100) * 0.06f;
  c.p[1] = hour24;
  c.n = 2600;
  linen(c, lerp565(lerp565(c.pal[1], c.pal[2], 128), hex(0xe8dcc4), 70));
}
inline void coast_stroke(Canvas &c, int k, Rng &r) {
  bool under = k < c.n * 0.35f;
  int x = r.i(-4, W + 3), y = r.i(-2, H + 1);
  bool numeral = !under && k % 4 == 0;
  if (numeral) numeral_point(c, r, x, y);
  float ang;
  uint16_t col = coast_col(c, x, y, r, ang);
  bool in = c.in(x, y, r, 25);
  if (in) col = lerp565(col, c.pal[7], numeral ? 225 : 200);
  col = jit(col, r, under ? 2 : 1);
  if (under) dab(c, x, y, ang, r.r(8, 13), r.r(4, 6), col, 210, r);
  else if (numeral && in) dab(c, x, y, r.r(-0.5f, 0.5f), r.r(4, 7), r.r(2, 3), col, 240, r);
  else dab(c, x, y, ang, r.r(3, 6), r.r(1.5f, 2.5f), col, 235, r);
  // the lamp burns at night
  if (k == c.n - 1 && light_of(c.p[1]) >= 2) {
    float lt = coast_land(140);
    for (int j = -6; j <= 6; j++)
      for (int i = -6; i <= 6; i++)
        if (i * i + j * j < 36) blend(c, 140 + i, (int) lt - 23 + j, hex(0xfff0b0), 150 - (i * i + j * j) * 4);
  }
}

// ---- 1: pointillism (park by a river) -------------------------------------------------------------
static const uint32_t DOTS_PAL[2][8] = {
    {0x8ec5e8, 0xe8f0d0, 0x2f6a3a, 0x3a7ab8, 0x8ac04a, 0xe0d060, 0xf8f8f0, 0xf07a2a},
    {0xb8a8e0, 0xf8d8c0, 0x3a4a6a, 0x4a6ab0, 0x7ab070, 0xf0b0a0, 0xffffff, 0xf0d040},
};
inline uint16_t dots_col(Canvas &c, int x, int y, Rng &r) {
  const uint16_t *P = c.pal;
  float tree = 50 + sinf(x * 0.15f + c.p[0]) * 5 + sinf(x * 0.41f) * 3;
  float bank = 104 + sinf(x * 0.05f + c.p[0]) * 4;
  // sailboat
  float bx = c.p[1];
  if (y > 64 && y < 84 && x > bx - (y - 64) * 0.5f && x < bx + 2 && y < 82) return P[6];
  if (y >= 82 && y < 86 && x > bx - 10 && x < bx + 6) return hex(0x8a4a2a);
  if (y < tree) return lerp565(P[0], P[1], y * 256 / 60);
  if (y < 74) return lerp565(P[2], P[4], (r.u() % 3) * 40);
  if (y < bank) {
    uint16_t w = lerp565(P[3], P[0], (int) ((y - 74) * 4));
    return (y - 74) < 6 ? lerp565(w, P[2], 100) : w;  // tree reflections
  }
  return lerp565(P[4], P[5], (int) ((y - bank) * 6) + (int) (r.u() % 60));
}
inline void dots_setup(Canvas &c) {
  int v = c.seed % 2;
  for (int k = 0; k < 8; k++) c.pal[k] = hex(DOTS_PAL[v][k]);
  c.p[0] = (c.seed >> 8) % 100 * 0.07f;
  c.p[1] = 40 + (c.seed >> 16) % 80;
  c.n = 3000;
  linen(c, hex(0xf2ece0));
}
inline void dots_stroke(Canvas &c, int k, Rng &r) {
  int x = r.i(0, W - 1), y = r.i(0, H - 1);
  if (k % 4 == 0 && k > c.n / 5) numeral_point(c, r, x, y);
  for (int d = 0; d < 6; d++) {
    int px0 = x + r.i(-3, 3), py0 = y + r.i(-3, 3);
    uint16_t col = dots_col(c, px0, py0, r);
    if (c.in(px0, py0, r, 20)) col = lerp565(col, c.pal[7], 225);
    int pick = r.u() % 6;
    if (pick == 0) col = bright(col, 330);
    else if (pick == 1) col = bright(col, 190);
    col = jit(col, r, 2);
    blend(c, px0, py0, col, 256);
    blend(c, px0 + 1, py0, col, 256);
    if (r.u() & 1) blend(c, px0, py0 + 1, col, 256);
    c.last_x = px0, c.last_y = py0, c.last_c = col;
  }
}

// ---- 2: colour blocks -----------------------------------------------------------------------------
inline int blocks_line_x(const Canvas &c, int k) {  // background grid lines
  return k == 0 ? c.ox - 6 : k == 1 ? c.ox + c.ncols * c.cs + 5 : (int) c.p[k];
}
inline uint16_t blocks_col(const Canvas &c, int x, int y) {
  static const uint32_t PRI[3] = {0xd4342a, 0x1f4aa8, 0xf2c53d};
  if (glyph_cell(c, x, y)) {
    int row = (y - c.oy) / c.cs, col = (x - c.ox) / c.cs;
    // runs share a colour: colour by the run's first cell
    int start = col;
    while (start > 0 && glyph_cell(c, c.ox + (start - 1) * c.cs, y)) start--;
    return hex(PRI[hash(c.seed + row * 17 + start * 131) % 3]);
  }
  int vx = 0, vy = 0;
  int xs[4] = {blocks_line_x(c, 0), blocks_line_x(c, 1), (int) c.p[2], (int) c.p[3]};
  int ys[3] = {c.oy - 8, c.oy + 7 * c.cs + 7, (int) c.p[4]};
  for (int k = 0; k < 4; k++) vx += x > xs[k];
  for (int k = 0; k < 3; k++) vy += y > ys[k];
  uint32_t h = hash(c.seed + vx * 7 + vy * 101) % 10;
  if (h == 0) return hex(PRI[(vx + vy) % 3]);
  if (h == 1) return hex(0xd8d4cc);
  return hex(0xf3efe6);
}
inline void blocks_setup(Canvas &c) {
  Rng r(c.seed);
  c.p[2] = r.i(8, c.ox - 14 > 8 ? c.ox - 14 : 10);
  c.p[3] = r.i(c.ox + c.ncols * c.cs + 12, 152);
  c.p[4] = r.i(c.oy + 7 * c.cs + 16, 152);
  c.n = 8 * 40 + 120;
  linen(c, hex(0xe6e0d4));
  c.pal[0] = hex(0xd4342a), c.pal[1] = hex(0x1f4aa8), c.pal[2] = hex(0xf2c53d), c.pal[3] = hex(0xf3efe6), c.pal[4] = hex(0x15151a);
}
inline bool blocks_is_line(const Canvas &c, int x, int y) {
  // outlines of glyph cells and the background grid
  bool g = glyph_cell(c, x, y);
  if (g != glyph_cell(c, x - 1, y) || g != glyph_cell(c, x - 2, y) || g != glyph_cell(c, x, y - 1) || g != glyph_cell(c, x, y - 2))
    return true;
  if (g) {  // between runs of different colour inside a digit
    return blocks_col(c, x, y) != blocks_col(c, x - 1, y) || blocks_col(c, x, y) != blocks_col(c, x, y - 1);
  }
  int xs[4] = {blocks_line_x(c, 0), blocks_line_x(c, 1), (int) c.p[2], (int) c.p[3]};
  int ys[3] = {c.oy - 8, c.oy + 7 * c.cs + 7, (int) c.p[4]};
  for (int k = 0; k < 4; k++)
    if (x == xs[k] || x == xs[k] + 1) return k < 2 || y > c.oy - 10;
  for (int k = 0; k < 3; k++)
    if (y == ys[k] || y == ys[k] + 1) return true;
  return false;
}
inline void blocks_stroke(Canvas &c, int k, Rng &r) {
  if (k < 320) {  // a roller pass of colour, top to bottom, 20x4 at a time
    int x0 = (k % 8) * 20, y0 = (k / 8) * 4;
    for (int y = y0; y < y0 + 4; y++)
      for (int x = x0; x < x0 + 20; x++) {
        uint16_t col = blocks_col(c, x, y);
        blend(c, x, y, jit(col, r, 1), 230);
      }
    c.last_x = x0 + 10, c.last_y = y0 + 2, c.last_c = blocks_col(c, x0 + 10, y0 + 2);
    return;
  }
  // black lines: a band of rows per stroke
  int band = k - 320, rows = (H + 119) / 120;
  int y0 = band * rows;
  for (int y = y0; y < y0 + rows && y < H; y++)
    for (int x = 0; x < W; x++)
      if (blocks_is_line(c, x, y)) blend(c, x, y, jit(hex(0x15151a), r, 1), 256);
  c.last_x = 20 + (band * 37) % 120, c.last_y = y0, c.last_c = hex(0x15151a);
}

// ---- 3: ink wash mountains --------------------------------------------------------------------------
inline void ink_setup(Canvas &c) {
  Rng r(c.seed);
  for (int l = 0; l < 4; l++) {
    float base = 58 + l * 22, amp = 26 - l * 4;
    float a = r.r(0, 6), b = r.r(0, 6), f1 = r.r(0.02f, 0.04f), f2 = r.r(0.06f, 0.1f);
    for (int x = 0; x < W; x++)
      c.ridge[l][x] = (int16_t) (base - amp * (0.6f * sinf(x * f1 + a) + 0.3f * sinf(x * f2 + b) + 0.1f * sinf(x * 0.3f + a * b)));
  }
  c.n = 40 + 4 * 54 + 24 + 6;
  c.pal[0] = hex(0x1a1a22), c.pal[1] = hex(0x5a5e6a), c.pal[2] = hex(0x9aa0aa), c.pal[3] = hex(0xc8402a), c.pal[4] = hex(0xf1e9d8);
  c.p[0] = r.i(20, 60);  // sun x
  linen(c, hex(0xf1e9d8));
}
inline void ink_stroke(Canvas &c, int k, Rng &r) {
  uint16_t verm = c.pal[3];
  if (k < 40) {  // pale washes over the sky, top down
    int y0 = k * 2;
    for (int y = y0; y < y0 + 2; y++)
      for (int x = 0; x < W; x++) {
        int a = 18 + y / 3;
        uint16_t col = hex(0xb8bcc4);
        if (c.m(x, y) > 128 + (int) (hash(x * 3 + y * 7) % 40) - 20) col = verm, a = 140;
        blend(c, x, y, col, a);
      }
    c.last_x = 80 + (int) (sinf(k) * 50), c.last_y = y0, c.last_c = hex(0xb8bcc4);
    if (k == 39) {  // the sun as a pale vermilion disc
      for (int j = -9; j <= 9; j++)
        for (int i = -9; i <= 9; i++)
          if (i * i + j * j <= 81) blend(c, (int) c.p[0] + i, 30 + j, verm, 90);
    }
    return;
  }
  k -= 40;
  if (k < 4 * 54) {  // ridges back to front, three columns per stroke, ink fading into mist
    int l = k / 54, col = (k % 54) * 3;
    static const int TONE[4] = {70, 120, 175, 235};
    for (int x = col; x < col + 3 && x < W; x++) {
      int top = c.ridge[l][x], depth = 26 + l * 6;
      for (int y = top; y < std::min(H, top + depth); y++) {
        float fade = 1 - (y - top) / (float) depth;
        int a = (int) (TONE[l] * (0.35f + 0.65f * fade * fade));
        uint16_t ink = lerp565(c.pal[2], c.pal[0], l * 70);
        if (c.m(x, y) > 128 + (int) (hash(x * 5 + y * 3) % 40) - 20) ink = lerp565(ink, verm, 170), a = std::max(a, 150);
        if (y == top) a = std::min(255, a + 60);
        blend(c, x, y, ink, a);
      }
    }
    c.last_x = col + 1, c.last_y = c.ridge[l][std::min(W - 1, col + 1)] + 4, c.last_c = c.pal[l < 2 ? 2 : 0];
    return;
  }
  k -= 4 * 54;
  if (k < 24) {  // pines on the nearest ridge
    int x = 6 + (k * 53 + (int) (c.seed % 37)) % 148, base = c.ridge[3][x] + 2, h = 8 + (k * 7) % 9;
    for (int j = 0; j < h; j++) {
      int w = (j * 3 / 4) / 2 + ((j % 3) == 0);
      for (int i = -w; i <= w; i++) blend(c, x + i, base - h + j, c.pal[0], 220);
    }
    c.last_x = x, c.last_y = base - h / 2, c.last_c = c.pal[0];
    return;
  }
  k -= 24;
  if (k < 5) {  // a few birds
    int x = 30 + (k * 29 + (int) (c.seed % 50)) % 100, y = 18 + (k * 11) % 20;
    blend(c, x - 2, y - 1, c.pal[0], 220), blend(c, x - 1, y, c.pal[0], 220), blend(c, x, y, c.pal[0], 220);
    blend(c, x + 1, y - 1, c.pal[0], 220), blend(c, x + 2, y - 1, c.pal[0], 220);
    c.last_x = x, c.last_y = y, c.last_c = c.pal[0];
    return;
  }
  // the seal, bottom right
  for (int y = 140; y < 152; y++)
    for (int x = 142; x < 154; x++) {
      bool e = x == 142 || x == 153 || y == 140 || y == 151 || ((x - 142) % 4 == 1 && (y - 140) % 5 != 0);
      if (e) blend(c, x, y, verm, 220);
    }
  c.last_x = 148, c.last_y = 146, c.last_c = verm;
}

// ---- 4: colour fields --------------------------------------------------------------------------------
static const uint32_t FIELD_PAL[4][4] = {
    {0x5a1a1e, 0xc0402a, 0xe8a03a, 0xf0c070},  // ground, top block, bottom block, numerals
    {0x1a2a3a, 0x2e5a7a, 0x6a2a3a, 0x9ac0d8},
    {0x3a1a3a, 0xe07a2a, 0x8a1a2a, 0xffd0a0},
    {0x22302a, 0x6a8a4a, 0xc0b060, 0xe8f0c0},
};
inline void fields_setup(Canvas &c) {
  int v = c.seed % 4;
  for (int k = 0; k < 4; k++) c.pal[k] = hex(FIELD_PAL[v][k]);
  c.pal[4] = bright(c.pal[0], 150);
  Rng r(c.seed);
  c.p[0] = r.i(56, 72);  // split between blocks
  c.n = 1000;
  linen(c, c.pal[0]);
}
inline uint16_t fields_col(Canvas &c, int x, int y, Rng &r) {
  float e = r.r(-3, 3);
  bool inside_x = x > 14 + e && x < 146 - e;
  if (inside_x && y > 12 + e && y < c.p[0] - 3 + e) return c.pal[1];
  if (inside_x && y > c.p[0] + 4 + e && y < 148 + e) return c.pal[2];
  return c.pal[0];
}
inline void fields_stroke(Canvas &c, int k, Rng &r) {
  int x = r.i(-10, W - 10), y = r.i(0, H - 1);
  uint16_t col = fields_col(c, x + 10, y, r);
  int a = r.i(40, 90);
  col = jit(col, r, 1);
  uint16_t ycol = fields_col(c, x + 10, std::clamp(y, 0, H - 1), r);
  dab2(c, x, y, r.r(-0.12f, 0.12f), r.r(18, 34), r.r(3, 6), col, jit(lerp565(ycol, c.pal[3], 120), r, 1), a, r);
  // glazes within the numerals, a lighter tone of whatever field they sit in
  if (k > c.n / 4 && k % 2 == 0) {
    int gx, gy;
    numeral_point(c, r, gx, gy, 200);
    uint16_t g = lerp565(fields_col(c, gx, gy, r), c.pal[3], 170);
    for (int t = 0; t < 8; t++) {
      int ex = gx + t, ey = gy;
      if (c.m(ex, ey) < 150) break;
      blend(c, ex, ey, g, 120), blend(c, ex, ey + 1, g, 120), blend(c, ex, ey - 1, g, 70);
    }
    c.last_x = gx, c.last_y = gy;
  }
}

// ---- 5: flow-field strokes ------------------------------------------------------------------------------
static const uint32_t FLOW_PAL[3][6] = {
    {0x101a2e, 0x2a6f8a, 0x4fa89a, 0x8ab8c0, 0xf4a261, 0xff7a4a},  // ground, 3 field colours, 2 numeral colours
    {0xf1eadc, 0x2a3a5a, 0x6a8aa8, 0xa8b8c8, 0xd4402a, 0xe8902a},
    {0x1e1424, 0x6a3a7a, 0xa85a8a, 0xe0a0b0, 0x40e0d0, 0xa0fff0},
};
inline float flow_angle(const Canvas &c, float x, float y) {
  return (sinf(x * 0.031f + c.p[0]) + sinf(y * 0.043f + c.p[1]) + sinf((x + y) * 0.021f + c.p[2])) * 1.4f;
}
inline void flow_setup(Canvas &c) {
  int v = c.seed % 3;
  for (int k = 0; k < 6; k++) c.pal[k] = hex(FLOW_PAL[v][k]);
  Rng r(c.seed);
  c.p[0] = r.r(0, 6), c.p[1] = r.r(0, 6), c.p[2] = r.r(0, 6);
  c.n = 1800;
  linen(c, c.pal[0]);
}
inline void flow_stroke(Canvas &c, int k, Rng &r) {
  float x = r.r(0, W), y = r.r(0, H);
  bool num = false;
  // every other stroke is laid inside the digits
  if (k % 2 == 0) {
    int ix, iy;
    numeral_point(c, r, ix, iy);
    x = ix, y = iy;
    num = c.m(ix, iy) > 128;
  }
  float band = sinf(x * 0.02f + y * 0.015f + c.p[1]) * 1.5f + 1.5f;
  uint16_t base = c.pal[1 + std::clamp((int) band, 0, 2)];
  uint16_t accent = c.pal[4 + (r.u() & 1)];
  int len = num ? r.i(14, 30) : r.i(22, 50);
  float w = num ? 1.6f : r.r(1.2f, 2.0f);
  uint16_t col = jit(num ? accent : base, r, 1);
  float dir = num && (r.u() & 1) ? -1 : 1;  // numeral strokes run both ways to fill the shape
  for (int s = 0; s < len; s++) {
    float a = flow_angle(c, x, y) + (dir < 0 ? 3.14159f : 0);
    bool here = c.m((int) x, (int) y) > 128;
    if (num != here) break;  // numeral strokes stay inside the digits, the rest stay out
    for (float o = -w; o <= w; o += 0.8f) {
      int qx = (int) (x - sinf(a) * o), qy = (int) (y + cosf(a) * o);
      if ((c.m(qx, qy) > 128) == num) blend(c, qx, qy, col, 225);
    }
    x += cosf(a), y += sinf(a);
    if (x < -2 || y < -2 || x > W + 1 || y > H + 1) break;
  }
  c.last_x = (int) x, c.last_y = (int) y, c.last_c = col;
}

// ---- 6: stained glass ------------------------------------------------------------------------------------
static const uint32_t GLASS_COOL[6] = {0x1f4a8a, 0x2a7a9a, 0x3a8a5a, 0x5a3a8a, 0x1a5a6a, 0x4a6ab0};
static const uint32_t GLASS_WARM[4] = {0xf0a020, 0xd84a2a, 0xf2d04a, 0xe87a3a};
static const int GS = 18;  // site grid spacing
inline void glass_setup(Canvas &c) {
  Rng r(c.seed);
  c.nsites = 0;
  for (int gy = 0; gy < 9; gy++)
    for (int gx = 0; gx < 9; gx++) {
      c.sx[c.nsites] = std::clamp(gx * GS + r.i(2, GS - 2), 0, W - 1);
      c.sy[c.nsites] = std::clamp(gy * GS + r.i(2, GS - 2), 0, H - 1);
      c.nsites++;
    }
  for (int k = 0; k < c.nsites; k++) c.perm[k] = k;
  for (int k = c.nsites - 1; k > 0; k--) std::swap(c.perm[k], c.perm[r.u() % (k + 1)]);
  memset(c.cell, 0xFF, W * H);
  c.n = c.nsites + 16;
  for (int k = 0; k < 4; k++) c.pal[k] = hex(GLASS_COOL[k]);
  c.pal[4] = hex(GLASS_WARM[0]);
  linen(c, hex(0x2a2a30));
}
inline int glass_site(const Canvas &c, int x, int y) {
  int gx = x / GS, gy = y / GS, best = 0, bd = 1 << 30;
  for (int j = gy - 1; j <= gy + 1; j++)
    for (int i = gx - 1; i <= gx + 1; i++) {
      if (i < 0 || j < 0 || i > 8 || j > 8) continue;
      int s = j * 9 + i, dx = x - c.sx[s], dy = y - c.sy[s], d = dx * dx + dy * dy;
      if (d < bd) bd = d, best = s;
    }
  return best;
}
inline void glass_stroke(Canvas &c, int k, Rng &r) {
  if (k < c.nsites) {  // one pane (and its piece of the numerals)
    int s = c.perm[k];
    uint16_t cool = hex(GLASS_COOL[hash(c.seed + s * 7) % 6]), warm = hex(GLASS_WARM[hash(c.seed + s * 13) % 4]);
    int x0 = std::max(0, (int) c.sx[s] - 2 * GS), x1 = std::min(W - 1, (int) c.sx[s] + 2 * GS);
    int y0 = std::max(0, (int) c.sy[s] - 2 * GS), y1 = std::min(H - 1, (int) c.sy[s] + 2 * GS);
    for (int y = y0; y <= y1; y++)
      for (int x = x0; x <= x1; x++) {
        if (glass_site(c, x, y) != s) continue;
        bool in = c.mask[y * W + x] > 128;
        c.cell[y * W + x] = s | (in ? 0x80 : 0);
        uint16_t base = in ? warm : cool;
        // light from the top left, a little ripple in the glass
        int v = 230 + (int) ((c.sx[s] - x) + (c.sy[s] - y)) * 2 + (int) (hash(x * 13 + y * 29) % 24);
        c.img[y * W + x] = bright(base, std::clamp(v, 150, 330));
      }
    c.last_x = c.sx[s], c.last_y = c.sy[s], c.last_c = cool;
    return;
  }
  // leading: ten rows per stroke
  int y0 = (k - c.nsites) * 10;
  uint16_t lead = hex(0x18161c);
  for (int y = y0; y < y0 + 10 && y < H; y++)
    for (int x = 0; x < W; x++) {
      uint8_t a = c.cell[y * W + x];
      bool edge = (x + 1 < W && c.cell[y * W + x + 1] != a) || (y + 1 < H && c.cell[(y + 1) * W + x] != a);
      if (edge) {
        c.img[y * W + x] = lead;
        if (x + 1 < W) c.img[y * W + x + 1] = lerp565(c.img[y * W + x + 1], lead, 160);
      }
      if (x == 0 || y == 0 || x == W - 1 || y == H - 1) c.img[y * W + x] = lead;
    }
  c.last_x = 20 + ((k * 47) % 120), c.last_y = y0 + 5, c.last_c = lead;
}

// ---- 7: woodcut sky -----------------------------------------------------------------------------------------
static const uint32_t WOOD_PAL[3][3] = {{0x1e2a4a, 0xf0e6d0, 0xe8742a}, {0x1a1a1a, 0xefe6d2, 0xc83a2a}, {0x1a3a2e, 0xf2ead6, 0xe0b040}};
inline void wood_setup(Canvas &c) {
  int v = c.seed % 3;
  for (int k = 0; k < 3; k++) c.pal[k] = hex(WOOD_PAL[v][k]);
  c.pal[3] = lerp565(c.pal[0], c.pal[1], 90);
  Rng r(c.seed);
  c.p[0] = r.i(24, 136);  // sun x
  c.p[1] = r.i(26, 44);   // sun y
  c.p[2] = r.r(0, 6);
  for (int k = 0; k < 200; k++) c.perm[k] = k;
  for (int k = 199; k > 0; k--) std::swap(c.perm[k], c.perm[r.u() % (k + 1)]);
  c.n = 200;
  linen(c, c.pal[1]);
}
inline uint16_t wood_col(const Canvas &c, int x, int y) {
  uint16_t ink = c.pal[0], paper = c.pal[1], acc = c.pal[2];
  float hill = 112 + sinf(x * 0.035f + c.p[2]) * 10 + sinf(x * 0.09f) * 4;
  float hill2 = 128 + sinf(x * 0.05f + c.p[2] * 2) * 8;
  if (c.mask[y * W + x] > 128) {  // numerals: solid colour with fine cuts
    return fract((x * 0.5f + y) / 4.0f) < 0.22f ? ink : acc;
  }
  float dx = x - c.p[0], dy = y - c.p[1], d = sqrtf(dx * dx + dy * dy);
  if (d < 12) return fract(d / 3.0f) < 0.45f ? acc : paper;  // sun
  if (y > hill2) return fract((x * 0.8f - y) / 3.5f) < 0.3f ? paper : ink;
  if (y > hill) return fract((x * 0.8f + y) / 4.0f) < 0.3f ? paper : lerp565(ink, paper, 50);
  if (d < 22) return fract(d / 3.0f) < 0.3f ? paper : ink;  // rays round the sun
  float sw = y + 6 * sinf(x * 0.045f + y * 0.03f + c.p[2]) + 3 * sinf(x * 0.11f);
  return fract(sw / 5.0f) < 0.32f ? paper : ink;
}
inline void wood_stroke(Canvas &c, int k, Rng &r) {
  int t = c.perm[k], x0 = (t % 10) * 16, y0 = (t / 10) * 8;
  for (int y = y0; y < y0 + 8; y++)
    for (int x = x0; x < x0 + 16; x++) {
      uint16_t col = wood_col(c, x, y);
      if (col != c.pal[1] && (hash(x * 31 + y * 17 + c.seed) % 23) == 0) col = lerp565(col, c.pal[1], 120);  // grain
      c.img[y * W + x] = col;
    }
  c.last_x = x0 + 8, c.last_y = y0 + 4, c.last_c = c.pal[0];
}

// ---- dispatch -----------------------------------------------------------------------------------------
inline void setup(Canvas &c, uint32_t seed, int style, int hour24, uint8_t *tmp) {
  c.seed = seed;
  c.style = style;
  c.hour12 = hour24 % 12 == 0 ? 12 : hour24 % 12;
  c.done = 0;
  make_mask(c, tmp);
  switch (style) {
    case 0: coast_setup(c, hour24); break;
    case 1: dots_setup(c); break;
    case 2: blocks_setup(c); break;
    case 3: ink_setup(c); break;
    case 4: fields_setup(c); break;
    case 5: flow_setup(c); break;
    case 6: glass_setup(c); break;
    default: wood_setup(c); break;
  }
}
inline void stroke(Canvas &c) {
  if (c.done >= c.n) return;
  Rng r(c.seed * 2654435761u + c.done * 40503u + 7);
  switch (c.style) {
    case 0: coast_stroke(c, c.done, r); break;
    case 1: dots_stroke(c, c.done, r); break;
    case 2: blocks_stroke(c, c.done, r); break;
    case 3: ink_stroke(c, c.done, r); break;
    case 4: fields_stroke(c, c.done, r); break;
    case 5: flow_stroke(c, c.done, r); break;
    case 6: glass_stroke(c, c.done, r); break;
    default: wood_stroke(c, c.done, r); break;
  }
  c.done++;
}

// ---- state ----------------------------------------------------------------------------------------------
struct GalRec {
  uint32_t seed;
  uint8_t style, hour24, valid, pad;
};
struct Save {
  uint32_t magic;
  uint16_t version, count;
  GalRec g[NGAL];
  uint32_t cur_key;
  uint8_t cur_skip, pad[3];
};
static const uint32_t MAGIC = 0x50414e54u;  // "PANT"
static const uint16_t VERSION = 1;

inline Canvas live, side;  // side renders gallery thumbnails after a reboot
inline uint8_t *tmp = nullptr;
inline GalRec gal[NGAL];
inline uint16_t *thumbs = nullptr;  // NGAL x TH x TH
inline bool thumb_ok[NGAL];
inline int gcount = 0;
inline int side_slot = -1;
inline uint32_t cur_key = 0xFFFFFFFF;
inline uint8_t cur_skip = 0;
inline int hour = 12, minute = 0, second = 0;
inline uint32_t key_now = 0, time_ms = 0;
inline bool clock_ok = false, dirty = false;
inline uint32_t last_save = 0, frame_no = 0;
inline esphome::ESPPreferenceObject pref;
inline float bx = 30, by = 150, tool_y = 40;  // brush tip; palette/brush slide offset when done
inline uint32_t dip_until = 0, time_until = 0, gallery_until = 0;
inline bool show_gallery = false;
inline int last_dip = 0;

inline uint32_t seed_for(uint32_t key, int skip) { return hash(key * 2654435761u + skip * 97 + 0x5EED); }
inline int style_for(uint32_t key, int skip) { return (int) ((key * 5 + skip) % NSTYLE); }

inline void save_now() {
  static Save s;
  memset(&s, 0, sizeof s);
  s.magic = MAGIC;
  s.version = VERSION;
  s.count = gcount;
  memcpy(s.g, gal, sizeof gal);
  s.cur_key = cur_key, s.cur_skip = cur_skip;
  pref.save(&s);
  last_save = esphome::millis();
  dirty = false;
}
inline void load() {
  static Save s;
  memset(gal, 0, sizeof gal);
  gcount = 0;
  if (!pref.load(&s) || s.magic != MAGIC || s.version != VERSION) return;
  gcount = std::min<int>(s.count, NGAL);
  for (int k = 0; k < gcount; k++) {
    gal[k] = s.g[k];
    if (gal[k].style >= NSTYLE || gal[k].hour24 > 23) gal[k].valid = 0;
  }
  cur_key = s.cur_key, cur_skip = s.cur_skip;
}
inline void make_thumb(const Canvas &c, int slot) {
  uint16_t *t = thumbs + slot * TH * TH;
  for (int j = 0; j < TH; j++)
    for (int i = 0; i < TH; i++) {
      int r = 0, g = 0, b = 0;
      for (int y = j * 5; y < j * 5 + 5; y++)
        for (int x = i * 5; x < i * 5 + 5; x++) {
          uint16_t v = c.img[y * W + x];
          r += v >> 11, g += (v >> 5) & 63, b += v & 31;
        }
      t[j * TH + i] = ((r / 25) << 11) | ((g / 25) << 5) | (b / 25);
    }
  thumb_ok[slot] = true;
}
// Newest first: slot 0 is the most recent finished hour.
inline void push_gallery(const Canvas &c, int hour24) {
  for (int k = NGAL - 1; k > 0; k--) {
    gal[k] = gal[k - 1];
    thumb_ok[k] = thumb_ok[k - 1];
    memcpy(thumbs + k * TH * TH, thumbs + (k - 1) * TH * TH, TH * TH * 2);
  }
  gal[0] = {c.seed, c.style, (uint8_t) hour24, 1, 0};
  gcount = std::min(NGAL, gcount + 1);
  thumb_ok[0] = false;
  if (c.done >= c.n) make_thumb(c, 0);
  if (side_slot >= 0) side_slot = -1;  // indices moved; start the side render over
}
inline void start_canvas() {
  setup(live, seed_for(cur_key, cur_skip), style_for(cur_key, cur_skip), hour, tmp);
  tool_y = 40;  // palette and brush slide back in
}
inline int target_strokes() {
  if (!clock_ok) return 0;
  uint32_t sec = minute * 60 + second + std::min<uint32_t>(999, esphome::millis() - time_ms) / 1000;
  return std::min(live.n, (int) ((uint64_t) live.n * sec / PAINT_SECS));
}

// ---- drawing ----------------------------------------------------------------------------------------------
inline void draw_tools() {
  float slide = tool_y;
  // palette, bottom left: a kidney of wood with paint blobs
  int px0 = 4, py0 = 138 + (int) slide;
  uint16_t wood = hex(0xc8965a), woodd = hex(0x8a5e32);
  for (int j = 0; j < 18; j++)
    for (int i = 0; i < 30; i++) {
      float u = (i - 15) / 15.0f, v = (j - 9) / 9.0f;
      if (u * u + v * v > 1) continue;
      if ((i - 22) * (i - 22) + (j - 12) * (j - 12) < 9) continue;  // thumb hole
      put(px0 + i, py0 + j, u * u + v * v > 0.8f ? woodd : wood);
    }
  static const int BX[5] = {7, 12, 18, 24, 9}, BY[5] = {6, 3, 3, 6, 11};
  for (int k = 0; k < 5; k++) {
    uint16_t c = live.pal[k];
    put(px0 + BX[k], py0 + BY[k], c), put(px0 + BX[k] + 1, py0 + BY[k], c);
    put(px0 + BX[k], py0 + BY[k] + 1, c), put(px0 + BX[k] + 1, py0 + BY[k] + 1, bright(c, 200));
  }
  // brush: tip at (bx, by), handle leaning down and right
  int tx = (int) bx, ty = (int) (by + slide);
  uint16_t tipc = live.last_c ? live.last_c : live.pal[0];
  for (int k = 0; k < 18; k++) {
    int x = tx + 2 + k * 2 / 3, y = ty + 2 + k;
    uint16_t c = k < 2 ? tipc : k < 4 ? hex(0xb0b4bc) : hex(0x7a2a1a);
    put(x, y, c);
    put(x + 1, y, k < 2 ? tipc : k < 4 ? hex(0x80848c) : hex(0x5a1a10));
  }
  put(tx, ty, tipc), put(tx + 1, ty + 1, tipc), put(tx + 1, ty, bright(tipc, 180));
}
inline void draw_time() {
  char s[8];
  int h12 = hour % 12 == 0 ? 12 : hour % 12;
  snprintf(s, sizeof s, "%d:%02d", h12, minute);
  int w = text_width(s, 4), x0 = W / 2 - w / 2, y0 = 62;
  for (int y = y0 - 8; y < y0 + 36; y++)
    for (int x = 0; x < W; x++) buf[y * W + x] = quarter(buf[y * W + x]);
  text(x0 + 2, y0 + 2, s, 0, 4);
  text(x0, y0, s, hex(0xf8f4ea), 4);
}
inline void draw_gallery() {
  fill(hex(0x141216));
  text(4, 4, "GALLERY", hex(0xe8dcc0));
  for (int k = 0; k < NGAL; k++) {
    int col = k % 4, row = k / 4;
    int x = 6 + col * 38, y = 30 + row * 56;
    rect(x - 2, y - 2, TH + 4, TH + 4, hex(0x3a3440));
    if (k < gcount && thumb_ok[k]) {
      for (int j = 0; j < TH; j++) memcpy(buf + (y + j) * W + x, thumbs + k * TH * TH + j * TH, TH * 2);
    } else {
      rect(x, y, TH, TH, hex(0x221e26));
      if (k < gcount && (frame_no / 8) % 2) put(x + TH / 2, y + TH / 2, hex(0x8a8090));
    }
    if (k < gcount) {
      char s[8];
      int h = gal[k].hour24, h12 = h % 12 == 0 ? 12 : h % 12;
      snprintf(s, sizeof s, "%d%s", h12, h < 12 ? "AM" : "PM");
      text_center(x + TH / 2, y + TH + 5, s, hex(0xd8ccb8));
    }
  }
}

// ---- entry points -------------------------------------------------------------------------------------------
inline void set_time(uint32_t ts, int h, int m, int s) {
  hour = h, minute = m, second = s;
  key_now = ts / 3600;
  time_ms = esphome::millis();
  clock_ok = true;
}
inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(0x9A1E7001u);
  for (Canvas *c : {&live, &side}) {
    c->img = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    c->mask = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
    c->cell = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  }
  tmp = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  thumbs = (uint16_t *) heap_caps_malloc(NGAL * TH * TH * 2, MALLOC_CAP_SPIRAM);
  memset(thumb_ok, 0, sizeof thumb_ok);
  load();
  linen(live, hex(0xe8dcc4));
  live.n = 0;
  last_save = esphome::millis();
}
inline void frame() {
  uint32_t now = esphome::millis(), t0 = esphome::micros();
  frame_no++;
  switch (poll()) {
    case TAP:
      if (show_gallery) show_gallery = false;
      else time_until = now + 4000;
      break;
    case SWIPE_LEFT:
    case SWIPE_RIGHT:
      if (!show_gallery && clock_ok) {
        cur_skip++;
        dirty = true;
        start_canvas();
      }
      break;
    case SWIPE_UP: show_gallery = true, gallery_until = now + 30000; break;
    case SWIPE_DOWN: show_gallery = false; break;
    default: break;
  }
  if (show_gallery && (int32_t) (now - gallery_until) > 0) show_gallery = false;
  // a new hour: file the finished canvas and start a fresh one (also the first canvas after boot)
  if (clock_ok && (key_now != cur_key || live.n == 0)) {
    if (key_now != cur_key) {
      if (cur_key != 0xFFFFFFFF && live.n > 0 && key_now == cur_key + 1) {
        while (live.done < live.n && esphome::micros() - t0 < 8000) stroke(live);  // finish what it can
        push_gallery(live, (hour + 23) % 24);
      }
      cur_skip = 0;
      cur_key = key_now;
      save_now();
    }
    start_canvas();
  }
  // paint up to where the clock says, within a time budget
  int target = target_strokes();
  bool catching_up = target - live.done > 3;
  if ((int32_t) (now - dip_until) > 0) {
    while (live.done < target && esphome::micros() - t0 < 8000) stroke(live);
    if (!catching_up && live.done - last_dip >= 40 && live.done < live.n) {
      last_dip = live.done;
      dip_until = now + 1500;  // back to the palette for more paint
    }
  }
  // gallery thumbnails lost to a reboot are repainted in the background
  if (!catching_up) {
    if (side_slot < 0)
      for (int k = 0; k < gcount; k++)
        if (!thumb_ok[k] && gal[k].valid) {
          side_slot = k;
          setup(side, gal[k].seed, gal[k].style, gal[k].hour24, tmp);
          break;
        }
    if (side_slot >= 0) {
      while (side.done < side.n && esphome::micros() - t0 < 10000) stroke(side);
      if (side.done >= side.n) make_thumb(side, side_slot), side_slot = -1;
    }
  }
  // brush follows the paint; palette and brush slide away once the picture is done
  bool finished = live.n > 0 && live.done >= live.n;
  float tx = live.last_x, ty = live.last_y;
  if ((int32_t) (now - dip_until) < 0) tx = 14, ty = 141;
  float k = catching_up ? 0.5f : 0.12f;
  bx += (tx - bx) * k, by += (ty - by) * k;
  tool_y += ((finished ? 40.0f : 0.0f) - tool_y) * 0.06f;
  // compose
  if (show_gallery) draw_gallery();
  else {
    memcpy(buf, live.img, W * H * 2);
    if (tool_y < 39) draw_tools();
    if ((int32_t) (now - time_until) < 0) draw_time();
  }
  present();
  if (dirty && now - last_save > 300000) save_now();
}

}  // namespace painter
