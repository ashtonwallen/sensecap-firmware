// Shared by the Wind and Migration firmwares: a PC-drawn base map with particle streams flowing over it.
//
// The PC (companion/sensecap/flowmap.py) rasterises each view once and sends it run-length coded, one class
// per pixel: 0 water, 1 land, 2 coast, 3 lake shore, 4 state line, 5 country line, 6 county line. Map data:
// Natural Earth (public domain) and US Census county boundaries (public domain). It also sends the town
// labels, already placed. A coarse field (one node every 30 px: east and north speed, plus one extra byte)
// drives the particles; they leave fading trails in an 8-bit buffer (3 bits colour class, 5 bits brightness).
//
// Cost: the map is recomposed in two interlaced halves, one per frame, so a frame touches half the rows.
// Everything big lives in PSRAM. Define FLOW_MAP_H (multiple of 30) and FLOW_PARTICLES before including.
#pragma once

#include "pixels.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifndef FLOW_MAP_H
#define FLOW_MAP_H 420
#endif
#ifndef FLOW_NV
#define FLOW_NV 3   // views held at once (a 480 x MAP_H class grid each in PSRAM, 4 bits a pixel)
#endif
#ifndef FLOW_PARTICLES
#define FLOW_PARTICLES 2600
#endif

namespace flow {

static const int W = 480, MAP_H = FLOW_MAP_H, NV = FLOW_NV, CELL = 30;
static const int GW = W / CELL, GH = MAP_H / CELL, NODES = GW * GH;
static const int NP = FLOW_PARTICLES;

struct Place {
  int16_t x, y;
  uint8_t side, home;
  char name[20];
};
struct Field {
  int8_t u[NODES], v[NODES];   // east, north (units are the firmware's)
  uint8_t a[NODES];            // extra: gust (wind) or density (birds)
  bool ok = false;
};
struct Particle {
  float x, y;
  uint16_t age, life;
  uint8_t bright, phase;
};

inline uint8_t *cls[NV] = {};     // two pixels a byte: even pixel in the low nibble
static const int CLS_BYTES = (W * MAP_H + 1) / 2;
inline bool cls_ok[NV] = {};
inline std::vector<Place> places[NV];
inline uint16_t *base = nullptr;   // the composed map for the view shown
inline uint8_t *trail = nullptr;
inline Particle *parts = nullptr;
inline int parity = 0;
inline bool full = true;           // next render does every row
inline int decay = 1;              // brightness lost each time a row is redrawn

// colours a firmware may change before init()
inline uint32_t COL[7] = {0x050D18, 0x172229, 0x5C9C8A, 0x2F5870, 0x33465A, 0x5A6C84, 0x222F3A};
inline uint32_t C_LABEL = 0x8A9BB0, C_HOME_HEX = 0xFFFFFF, C_SHADOW_HEX = 0x02060A;
inline uint16_t pal[7], lut_w[256], lut_l[256];

// trail colours: 8 classes, brightness 0..31 blended from the background
inline void set_ramp(const uint32_t *ramp, float gamma = 1.5f, float floor_ = 0.0f) {
  for (int i = 0; i < 7; i++) pal[i] = px::hex(COL[i]);
  for (int c = 0; c < 8; c++)
    for (int b = 0; b < 32; b++) {
      float t = floor_ + (1 - floor_) * powf(b / 31.0f, gamma);
      if (b == 0) t = 0;
      lut_w[c * 32 + b] = px::mix(pal[0], px::hex(ramp[c]), t);
      lut_l[c * 32 + b] = px::mix(pal[1], px::hex(ramp[c]), t);
    }
}

inline bool init() {
  for (int v = 0; v < NV; v++) {
    cls[v] = (uint8_t *) heap_caps_malloc(CLS_BYTES, MALLOC_CAP_SPIRAM);
    if (cls[v]) memset(cls[v], 0, CLS_BYTES);
  }
  base = (uint16_t *) heap_caps_malloc(W * MAP_H * 2, MALLOC_CAP_SPIRAM);
  trail = (uint8_t *) heap_caps_malloc(W * MAP_H, MALLOC_CAP_SPIRAM);
  parts = (Particle *) heap_caps_malloc(sizeof(Particle) * NP, MALLOC_CAP_SPIRAM);
  for (int v = 0; v < NV; v++)
    if (!cls[v]) return false;
  if (!base || !trail || !parts) return false;
  memset(trail, 0, W * MAP_H);
  for (int i = 0; i < NP; i++) parts[i].life = 0, parts[i].age = 0;
  for (int i = 0; i < 7; i++) pal[i] = px::hex(COL[i]);
  return true;
}

// Class of pixel i in view v (no range checks).
inline uint8_t cls_at(int v, int i) { return (cls[v][i >> 1] >> ((i & 1) << 2)) & 15; }

// Sets k pixels from i to val.
inline void cls_run(uint8_t *c, int i, int k, uint8_t val) {
  if (k <= 0) return;
  if (i & 1) c[i >> 1] = (c[i >> 1] & 0x0F) | (val << 4), i++, k--;
  int pairs = k >> 1;
  if (pairs) memset(c + (i >> 1), val | (val << 4), pairs), i += pairs * 2, k -= pairs * 2;
  if (k) c[i >> 1] = (c[i >> 1] & 0xF0) | val;
}

// ---- data from the PC ------------------------------------------------------------------------
inline void take_base(int v, int row, const std::string &r) {
  if (v < 0 || v >= NV || row < 0 || row >= MAP_H || !cls[v]) return;
  const int total = W * MAP_H;
  int i = row * W, cnt = 0;
  for (char ch : r) {
    if (ch >= '0' && ch <= '9') {
      cnt = cnt * 10 + (ch - '0');
      continue;
    }
    int k = cnt ? cnt : 1;
    uint8_t val = ch == '.' ? 0 : (uint8_t) std::max(0, std::min(6, ch - 64));
    if (i + k > total) k = total - i;
    cls_run(cls[v], i, k, val);
    i += k;
    cnt = 0;
    if (i >= total) break;
  }
  if (i >= total) cls_ok[v] = true;
}

inline void take_places(int v, const std::string &s) {
  if (v < 0 || v >= NV) return;
  places[v].clear();
  size_t a = 0;
  while (a < s.size() && places[v].size() < 40) {
    size_t b = s.find(';', a);
    if (b == std::string::npos) b = s.size();
    std::string item = s.substr(a, b - a);
    a = b + 1;
    int x, y, side, home, used = 0;
    if (sscanf(item.c_str(), "%d,%d,%d,%d,%n", &x, &y, &side, &home, &used) < 4 || !used) continue;
    Place p;
    p.x = x, p.y = y, p.side = side, p.home = home;
    snprintf(p.name, sizeof p.name, "%s", item.c_str() + used);
    places[v].push_back(p);
  }
}

inline int hexv(char c) { return c <= '9' ? c - '0' : (c & 15) + 9; }

// three bytes per node as hex: u + 128, v + 128, a
inline void take_field(Field &f, const std::string &h) {
  if ((int) h.size() < NODES * 6) return;
  for (int i = 0; i < NODES; i++) {
    const char *p = h.c_str() + i * 6;
    f.u[i] = (int8_t) (hexv(p[0]) * 16 + hexv(p[1]) - 128);
    f.v[i] = (int8_t) (hexv(p[2]) * 16 + hexv(p[3]) - 128);
    f.a[i] = (uint8_t) (hexv(p[4]) * 16 + hexv(p[5]));
  }
  f.ok = true;
}

// ---- base map ---------------------------------------------------------------------------------
inline void compose_base(int v) {
  uint16_t *save = px::buf;
  for (int i = 0; i < W * MAP_H; i++) {
    uint8_t c = cls_at(v, i);
    base[i] = pal[c < 7 ? c : 0];
  }
  px::buf = base;  // px drawing clips to the full screen; the labels stay inside the map
  uint16_t lab = px::hex(C_LABEL), home = px::hex(C_HOME_HEX), sh = px::hex(C_SHADOW_HEX);
  for (auto &p : places[v]) {
    if (p.y < 9 || p.y >= MAP_H - 9) continue;
    int w = px::text_width(p.name, 2), tx = p.side ? p.x - 7 - w : p.x + 8;
    if (p.home) {
      px::disc(p.x, p.y, 2, home);
      for (int a = 0; a < 32; a++) {
        float an = a * 0.19635f;
        px::put(p.x + (int) lroundf(cosf(an) * 6), p.y + (int) lroundf(sinf(an) * 6), home);
      }
    } else {
      px::rect(p.x - 1, p.y - 1, 3, 3, sh);
      px::put(p.x, p.y, lab);
    }
    px::text(tx + 1, p.y - 6, p.name, sh, 2);
    px::text(tx, p.y - 7, p.name, p.home ? home : lab, 2);
  }
  px::buf = save;
  full = true;
}

inline void clear_trails() {
  memset(trail, 0, W * MAP_H);
  for (int i = 0; i < NP; i++) parts[i].life = 0;
}

// ---- particles --------------------------------------------------------------------------------
struct Sample {
  float u, v, a;
};
inline Sample sample(const Field &f, float x, float y) {
  float fx = (x - CELL / 2) / CELL, fy = (y - CELL / 2) / CELL;
  if (fx < 0) fx = 0;
  if (fy < 0) fy = 0;
  if (fx > GW - 1.001f) fx = GW - 1.001f;
  if (fy > GH - 1.001f) fy = GH - 1.001f;
  int i = (int) fx, j = (int) fy;
  float tx = fx - i, ty = fy - j;
  int k = j * GW + i;
  float w00 = (1 - tx) * (1 - ty), w10 = tx * (1 - ty), w01 = (1 - tx) * ty, w11 = tx * ty;
  return {f.u[k] * w00 + f.u[k + 1] * w10 + f.u[k + GW] * w01 + f.u[k + GW + 1] * w11,
          f.v[k] * w00 + f.v[k + 1] * w10 + f.v[k + GW] * w01 + f.v[k + GW + 1] * w11,
          f.a[k] * w00 + f.a[k + 1] * w10 + f.a[k + GW] * w01 + f.a[k + GW + 1] * w11};
}

inline void mark(int x, int y, uint8_t t) {
  if (x < 0 || y < 0 || x >= W || y >= MAP_H) return;
  uint8_t &o = trail[y * W + x];
  if ((o & 31) <= (t & 31)) o = t;
}

// Moves every particle one step. `style(sample, particle, dx, dy, colour_class)` turns the field into a
// step in pixels and a colour class; it returns false where nothing should fly (the particle is retired).
// `active` is how many of the NP particles are in play.
template <class F> inline void step(const Field &f, int active, F &&style) {
  if (!f.ok) return;
  if (active > NP) active = NP;
  for (int n = 0; n < NP; n++) {
    Particle &p = parts[n];
    if (n >= active) {
      p.life = 0;
      continue;
    }
    if (p.age >= p.life) {
      p.x = px::frand() * W, p.y = px::frand() * MAP_H;
      p.age = 0;
      p.life = 50 + px::rnd() % 110;
      uint32_t r = px::rnd();
      p.bright = (r & 3) == 0 ? 31 : (r & 3) == 1 ? 25 : 19;
      p.phase = r >> 8;
      Sample s0 = sample(f, p.x, p.y);
      float dx, dy;
      int c;
      if (!style(s0, p, dx, dy, c)) p.life = 4 + (r >> 16) % 12, p.age = p.life;  // try elsewhere soon
      continue;
    }
    Sample s = sample(f, p.x, p.y);
    float dx = 0, dy = 0;
    int c = 0;
    if (!style(s, p, dx, dy, c)) {
      p.age = p.life;
      continue;
    }
    float nx = p.x + dx, ny = p.y + dy;
    // fade in over the first steps and out over the last so streams have soft ends
    int b = p.bright;
    if (p.age < 6) b = b * (p.age + 1) / 7;
    int left = p.life - p.age;
    if (left < 10) b = b * left / 10;
    if (b < 2) b = 2;
    uint8_t t = (uint8_t) ((c & 7) << 5 | b);
    int x0 = (int) p.x, y0 = (int) p.y, x1 = (int) nx, y1 = (int) ny;
    int steps = std::max(abs(x1 - x0), abs(y1 - y0));
    if (steps <= 1) {
      mark(x1, y1, t);
    } else {
      if (steps > 12) steps = 12;
      for (int k = 1; k <= steps; k++) mark(x0 + (x1 - x0) * k / steps, y0 + (y1 - y0) * k / steps, t);
    }
    p.x = nx, p.y = ny;
    p.age++;
    if (nx < -2 || ny < -2 || nx >= W + 2 || ny >= MAP_H + 2) p.age = p.life;
  }
}

// Draws the map with its trails into px::buf (rows 0..MAP_H-1), half the rows per call, and fades them.
inline void render() {
  const uint16_t sea = pal[0], land = pal[1];
  const int d = decay;
  for (int y = full ? 0 : parity; y < MAP_H; y += full ? 1 : 2) {
    const uint16_t *b = base + y * W;
    uint16_t *o = px::buf + y * W;
    uint8_t *t = trail + y * W;
    for (int x = 0; x < W; x += 4) {
      if (*(const uint32_t *) (t + x) == 0) {
        o[x] = b[x], o[x + 1] = b[x + 1], o[x + 2] = b[x + 2], o[x + 3] = b[x + 3];
        continue;
      }
      for (int k = x; k < x + 4; k++) {
        uint8_t tv = t[k];
        uint16_t bv = b[k];
        if (!tv) {
          o[k] = bv;
          continue;
        }
        o[k] = bv == sea ? lut_w[tv] : bv == land ? lut_l[tv] : bv;
        t[k] = (tv & 31) > d ? tv - d : 0;
      }
    }
  }
  parity ^= 1;
  full = false;
}

// Like render(), but rows from `direct_from` down go straight to the panel (byte-swapped in internal RAM) instead of
// through px::buf, which saves a full write, read, compare and copy of each row in slow external RAM. Rows above
// `direct_from` (where the firmware draws text over the map) go into px::buf as before; the caller sends those.
inline void render_direct(int direct_from) {
  const uint16_t sea = pal[0], land = pal[1];
  const int d = decay;
  alignas(4) static uint16_t line[W];
  for (int y = full ? 0 : parity; y < MAP_H; y += full ? 1 : 2) {
    const uint16_t *b = base + y * W;
    uint8_t *t = trail + y * W;
    bool direct = y >= direct_from;
    uint16_t *o = direct ? line : px::buf + y * W;
    for (int x = 0; x < W; x += 4) {
      if (*(const uint32_t *) (t + x) == 0) {
        o[x] = b[x], o[x + 1] = b[x + 1], o[x + 2] = b[x + 2], o[x + 3] = b[x + 3];
        continue;
      }
      for (int k = x; k < x + 4; k++) {
        uint8_t tv = t[k];
        uint16_t bv = b[k];
        if (!tv) {
          o[k] = bv;
          continue;
        }
        o[k] = bv == sea ? lut_w[tv] : bv == land ? lut_l[tv] : bv;
        t[k] = (tv & 31) > d ? tv - d : 0;
      }
    }
    if (direct) {
      uint32_t *w = (uint32_t *) line;
      for (int i = 0; i < W / 2; i++) w[i] = ((w[i] & 0x00FF00FFu) << 8) | ((w[i] >> 8) & 0x00FF00FFu);
      px::panel->draw_pixels_at(0, y, W, 1, (const uint8_t *) line, esphome::display::COLOR_BITNESS_565, true);
    }
  }
  parity ^= 1;
  full = false;
}

}  // namespace flow
