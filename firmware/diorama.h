// Diorama: three little worlds that run on their own. Swipe left/right to change, tap to interact.
//   Aquarium   fish school and wander, bubbles rise, a snail crawls; tap to drop food.
//   Ant farm   ants dig tunnels over hours and pile the dirt on the surface; tap to drop a crumb.
//   Meadow     fireflies blink and slowly fall into sync; tap to flash and they answer.
// Drawn at 160x160 and written straight to the panel at 3x, only the rows that changed.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include "esphome/core/hal.h"
#include "esp_heap_caps.h"
#include "esphome/components/display/display.h"

namespace diorama {

static const int W = 160, H = 160, SCALE = 3;
inline uint16_t *px = nullptr;    // RGB565 frame being drawn
inline uint16_t *prev = nullptr;  // what the panel shows, to skip unchanged rows
inline esphome::display::Display *panel = nullptr;
inline int mode = 0, hour = 20;
inline uint32_t frame_no = 0, title_until = 0;
inline uint32_t rng_state = 0x9E3779B9;

inline uint32_t rnd() {
  rng_state ^= rng_state << 13;
  rng_state ^= rng_state >> 17;
  rng_state ^= rng_state << 5;
  return rng_state;
}
inline float frand() { return (rnd() & 0xFFFFFF) / 16777216.0f; }
inline float frange(float a, float b) { return a + (b - a) * frand(); }

inline uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) { return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3); }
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
inline void put(int x, int y, uint16_t c) {
  if (x >= 0 && y >= 0 && x < W && y < H) px[y * W + x] = c;
}
inline void add_light(int x, int y, int r, int g, int b) {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  int r0, g0, b0;
  unpack(px[y * W + x], r0, g0, b0);
  px[y * W + x] = rgb(std::min(255, r0 + r), std::min(255, g0 + g), std::min(255, b0 + b));
}
inline void rect(int x, int y, int w, int h, uint16_t c) {
  for (int j = y; j < y + h; j++)
    for (int i = x; i < x + w; i++) put(i, j, c);
}
inline bool night() { return hour >= 21 || hour < 6; }

// =====================================================================================
// Aquarium
// =====================================================================================
namespace aqua {
struct Fish {
  float x, y, vx, vy;
  uint16_t body, fin;
  int len;
  bool big;
};
struct Bubble {
  float x, y, wob;
  bool live;
};
struct Pellet {
  float x, y;
  bool live;
};
static const int NF = 9, NB = 24, NP = 12;
inline Fish fish[NF];
inline Bubble bubbles[NB];
inline Pellet pellets[NP];
inline float snail_x = 40, sway = 0;
inline uint16_t *bg = nullptr;  // static background, drawn once

inline void make_background() {
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  for (int y = 0; y < H; y++) {
    float t = y / (float) H;
    uint16_t water = mix(rgb(40, 120, 150), rgb(10, 40, 70), t);
    for (int x = 0; x < W; x++) bg[y * W + x] = water;
  }
  // light shafts
  for (int s = 0; s < 4; s++) {
    int x0 = 20 + s * 38;
    for (int y = 0; y < 130; y++)
      for (int w = 0; w < 6; w++) {
        int x = x0 + w + y / 5;
        if (x < W) bg[y * W + x] = mix(bg[y * W + x], rgb(120, 200, 210), 0.08f * (1 - y / 130.0f));
      }
  }
  // sand with speckles and a gentle slope
  for (int x = 0; x < W; x++) {
    int top = 140 + (int) (4 * sinf(x * 0.05f)) - (x > 110 ? (x - 110) / 6 : 0);
    for (int y = top; y < H; y++) {
      uint32_t r = rnd();
      uint16_t c = (r & 7) == 0 ? rgb(150, 125, 80) : ((r & 7) == 1 ? rgb(215, 190, 140) : rgb(190, 165, 115));
      bg[y * W + x] = c;
    }
  }
  // rocks
  auto rock = [](int cx, int cy, int rx, int ry, uint16_t c) {
    for (int y = -ry; y <= ry; y++)
      for (int x = -rx; x <= rx; x++)
        if (x * x * ry * ry + y * y * rx * rx <= rx * rx * ry * ry && cy + y < H)
          bg[(cy + y) * W + std::clamp(cx + x, 0, W - 1)] = mix(c, rgb(30, 30, 40), (y + ry) / (2.0f * ry) * 0.4f);
  };
  rock(118, 146, 14, 9, rgb(110, 110, 120));
  rock(132, 150, 9, 6, rgb(95, 100, 110));
  rock(28, 150, 8, 5, rgb(120, 112, 100));
}

inline void init() {
  if (!bg) make_background();
  static const uint16_t bodies[] = {rgb(255, 140, 60), rgb(255, 210, 80), rgb(90, 200, 255), rgb(240, 90, 110),
                                    rgb(250, 250, 240)};
  for (int i = 0; i < NF; i++) {
    Fish &f = fish[i];
    f.big = i == 0;
    f.x = frange(20, 140);
    f.y = frange(20, 120);
    f.vx = frange(-0.6f, 0.6f);
    f.vy = frange(-0.2f, 0.2f);
    f.len = f.big ? 14 : (i < 6 ? 5 : 7);
    f.body = f.big ? rgb(200, 200, 215) : (i < 6 ? rgb(90, 200, 255) : bodies[i % 5]);
    f.fin = f.big ? rgb(150, 150, 170) : (i < 6 ? rgb(230, 80, 80) : rgb(255, 255, 255));
  }
  for (auto &b : bubbles) b.live = false;
  for (auto &p : pellets) p.live = false;
}

inline void tap(int x, int y) {
  for (int k = 0; k < 5; k++)
    for (auto &p : pellets)
      if (!p.live) {
        p = {std::clamp(x + frange(-6, 6), 2.0f, W - 3.0f), 4 + frange(0, 6), true};
        break;
      }
}

inline void step() {
  float speed = night() ? 0.45f : 1.0f;
  sway += 0.05f;
  // bubbles from the bubbler stone
  if (rnd() % 6 == 0)
    for (auto &b : bubbles)
      if (!b.live) {
        b = {22 + frange(-1, 1), 146, frand() * 6.28f, true};
        break;
      }
  for (auto &b : bubbles)
    if (b.live) {
      b.y -= 0.9f;
      b.wob += 0.25f;
      if (b.y < 2) b.live = false;
    }
  for (auto &p : pellets)
    if (p.live && p.y < 140) p.y += 0.25f;
  for (int i = 0; i < NF; i++) {
    Fish &f = fish[i];
    float ax = frange(-0.04f, 0.04f), ay = frange(-0.03f, 0.03f);
    // seek food
    Pellet *best = nullptr;
    float bd = 1e9;
    for (auto &p : pellets)
      if (p.live) {
        float d = (p.x - f.x) * (p.x - f.x) + (p.y - f.y) * (p.y - f.y);
        if (d < bd) bd = d, best = &p;
      }
    if (best && !f.big) {
      float d = sqrtf(bd) + 0.01f;
      ax += (best->x - f.x) / d * 0.08f;
      ay += (best->y - f.y) / d * 0.08f;
      if (d < 3) best->live = false;
    } else if (i < 6) {
      // the small blue ones school
      float cx = 0, cy = 0, vx = 0, vy = 0;
      for (int j = 1; j < 6; j++) cx += fish[j].x, cy += fish[j].y, vx += fish[j].vx, vy += fish[j].vy;
      cx /= 5, cy /= 5, vx /= 5, vy /= 5;
      ax += (cx - f.x) * 0.002f + (vx - f.vx) * 0.05f;
      ay += (cy - f.y) * 0.002f + (vy - f.vy) * 0.05f;
      for (int j = 1; j < 6; j++)
        if (j != i) {
          float dx = f.x - fish[j].x, dy = f.y - fish[j].y, d2 = dx * dx + dy * dy;
          if (d2 < 36 && d2 > 0.01f) ax += dx / d2 * 0.3f, ay += dy / d2 * 0.3f;
        }
    }
    // walls, surface and sand
    if (f.x < 12) ax += 0.06f;
    if (f.x > W - 12) ax -= 0.06f;
    if (f.y < 10) ay += 0.05f;
    if (f.y > 128) ay -= 0.06f;
    f.vx += ax, f.vy += ay;
    float max = (f.big ? 0.5f : 1.0f) * speed;
    float v = sqrtf(f.vx * f.vx + f.vy * f.vy);
    if (v > max) f.vx *= max / v, f.vy *= max / v;
    f.vy *= 0.97f;
    f.x += f.vx, f.y += f.vy;
  }
  snail_x += 0.02f;
  if (snail_x > W + 6) snail_x = -6;
}

inline void draw_fish(const Fish &f) {
  int dir = f.vx >= 0 ? 1 : -1;
  int x = (int) f.x, y = (int) f.y, L = f.len, Hh = f.big ? 4 : (L > 5 ? 2 : 1);
  for (int i = 0; i < L; i++) {
    float t = i / (float) (L - 1);
    int h = (int) roundf(Hh * sinf(3.1416f * (0.15f + 0.85f * t)));
    for (int j = -h; j <= h; j++) put(x + dir * (L / 2 - i), y + j, f.body);
  }
  int tx = x - dir * (L / 2 + 1);
  int wag = (frame_no / 4 + (int) f.x) % 2;
  for (int j = -Hh - wag; j <= Hh + wag - 1; j++) put(tx - dir * (abs(j) > Hh / 2 ? 1 : 0), y + j, f.fin);
  put(x + dir * (L / 2 - 1), y - (Hh > 1 ? 1 : 0), rgb(10, 10, 20));  // eye
  if (f.big) {
    for (int i = 2; i < L - 3; i += 3) put(x + dir * (L / 2 - i), y, f.fin);
  }
}

inline void draw() {
  memcpy(px, bg, W * H * 2);
  // plants sway
  for (int p = 0; p < 7; p++) {
    int base = 6 + p * 23 + (p % 2) * 5, hgt = 40 + (p * 37) % 45;
    uint16_t c = p % 3 ? rgb(60, 150, 80) : rgb(90, 180, 70);
    for (int s = 0; s < 3; s++)
      for (int y = 0; y < hgt - s * 8; y++) {
        float bend = sinf(sway + p + y * 0.08f) * (y / 18.0f);
        put(base + s * 2 + (int) bend, 145 - y, c);
      }
  }
  for (auto &p : pellets)
    if (p.live) put((int) p.x, (int) p.y, rgb(170, 110, 60));
  for (int i = NF - 1; i >= 0; i--) draw_fish(fish[i]);
  for (auto &b : bubbles)
    if (b.live) {
      int x = (int) (b.x + sinf(b.wob) * 1.2f), y = (int) b.y;
      add_light(x, y, 60, 70, 70);
      add_light(x + 1, y, 30, 40, 40);
    }
  // snail on the glass at the bottom
  int sx = (int) snail_x;
  rect(sx, 151, 4, 2, rgb(200, 180, 150));
  rect(sx + 1, 148, 3, 3, rgb(150, 90, 60));
  put(sx + 2, 149, rgb(210, 150, 90));
  put(sx + 4, 150, rgb(200, 180, 150));
  if (night())  // halve every channel, then a touch of blue
    for (int i = 0; i < W * H; i++) px[i] = ((px[i] >> 1) & 0x7BEF) + 0x0003;
}
}  // namespace aqua

// =====================================================================================
// Ant farm
// =====================================================================================
namespace ants {
static const int SURFACE = 34;
enum Cell : uint8_t { AIR = 0, SOIL, TUNNEL, MOUND, FOOD, STORE };
inline uint8_t *grid = nullptr;     // cells
inline uint8_t *shade = nullptr;    // soil noise
inline uint16_t *soil = nullptr;    // soil colour per cell, worked out once
inline uint16_t sky_day[SURFACE], sky_night[SURFACE];
inline int16_t *to_top = nullptr;   // steps to the surface through tunnels
inline int16_t *to_home = nullptr;  // steps to the queen's chamber
inline int mound[W];                // pile height on the surface
inline int qx = 80, qy = 96;
struct Ant {
  int x, y;
  int carry;  // 0 nothing, 1 dirt, 2 food
  int dir;
};
static const int NA = 14;
inline Ant ant[NA];

inline uint8_t &at(int x, int y) { return grid[y * W + x]; }
inline bool open(int x, int y) {
  if (x < 0 || x >= W || y < 0 || y >= H) return false;
  uint8_t c = at(x, y);
  return c == TUNNEL || c == STORE || (c == AIR && y >= SURFACE - 1);
}

inline void bfs(int16_t *dist, bool from_top) {
  static int *queue = nullptr;
  if (!queue) queue = (int *) heap_caps_malloc(W * H * sizeof(int), MALLOC_CAP_SPIRAM);
  for (int i = 0; i < W * H; i++) dist[i] = -1;
  int head = 0, tail = 0;
  if (from_top) {
    for (int x = 0; x < W; x++)
      if (open(x, SURFACE - 1)) dist[(SURFACE - 1) * W + x] = 0, queue[tail++] = (SURFACE - 1) * W + x;
  } else {
    dist[qy * W + qx] = 0;
    queue[tail++] = qy * W + qx;
  }
  static const int dx[] = {1, -1, 0, 0}, dy[] = {0, 0, 1, -1};
  while (head < tail) {
    int i = queue[head++], x = i % W, y = i / W;
    for (int k = 0; k < 4; k++) {
      int nx = x + dx[k], ny = y + dy[k];
      if (nx < 0 || nx >= W || ny < SURFACE - 1 || ny >= H) continue;
      int j = ny * W + nx;
      if (dist[j] < 0 && open(nx, ny)) dist[j] = dist[i] + 1, queue[tail++] = j;
    }
  }
}

inline void init() {
  if (!grid) {
    grid = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
    shade = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
    soil = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    to_top = (int16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    to_home = (int16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  }
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      at(x, y) = y < SURFACE ? AIR : SOIL;
      shade[y * W + x] = rnd() & 3;
    }
  for (int y = 0; y < H; y++) {
    float depth = y < SURFACE ? 0 : (y - SURFACE) / (float) (H - SURFACE);
    uint16_t a = mix(rgb(150, 105, 65), rgb(95, 62, 40), depth), b = mix(rgb(135, 92, 55), rgb(95, 62, 40), depth);
    for (int x = 0; x < W; x++) soil[y * W + x] = shade[y * W + x] ? a : b;
  }
  for (int y = 0; y < SURFACE; y++) {
    sky_day[y] = mix(rgb(150, 200, 240), rgb(225, 235, 240), y / (float) SURFACE);
    sky_night[y] = mix(rgb(10, 14, 40), rgb(30, 40, 80), y / (float) SURFACE);
  }
  for (auto &m : mound) m = 0;
  // a starter shaft and the queen's chamber
  for (int y = SURFACE; y <= qy; y++) at(78, y) = at(79, y) = TUNNEL;
  for (int y = qy - 3; y <= qy + 3; y++)
    for (int x = qx - 7; x <= qx + 7; x++)
      if ((x - qx) * (x - qx) / 49.0f + (y - qy) * (y - qy) / 9.0f <= 1) at(x, y) = STORE;
  for (int i = 0; i < NA; i++) ant[i] = {79, SURFACE + (int) (rnd() % 60), 0, (int) (rnd() % 2) * 2 - 1};
  bfs(to_top, true);
  bfs(to_home, false);
}

inline void tap(int x, int y) {
  x = std::clamp(x, 2, W - 3);
  for (int k = 0; k < 3; k++) {
    int fx = std::clamp(x + (int) (rnd() % 7) - 3, 1, W - 2);
    int fy = SURFACE - 1 - mound[fx];
    if (fy > 2) at(fx, fy) = FOOD;
  }
}

inline void downhill(Ant &a, int16_t *dist) {
  static const int dx[] = {1, -1, 0, 0}, dy[] = {0, 0, 1, -1};
  int best = -1, bx = a.x, by = a.y;
  int here = dist[a.y * W + a.x];
  for (int k = 0; k < 4; k++) {
    int nx = a.x + dx[k], ny = a.y + dy[k];
    if (nx < 0 || nx >= W || ny < 0 || ny >= H) continue;
    int d = dist[ny * W + nx];
    if (d >= 0 && (best < 0 || d < best) && (here < 0 || d < here)) best = d, bx = nx, by = ny;
  }
  a.x = bx, a.y = by;
}

inline void step() {
  bool changed = false;
  for (auto &a : ant) {
    if (rnd() % 3 == 0) continue;  // ants pause
    if (a.carry == 1) {            // dirt goes up and out
      if (a.y <= SURFACE - 1) {
        int dx = a.x + (int) (rnd() % 21) - 10;
        dx = std::clamp(dx, 0, W - 1);
        if (mound[dx] < 14) mound[dx]++;
        a.carry = 0;
      } else downhill(a, to_top);
      continue;
    }
    if (a.carry == 2) {  // food goes to the chamber
      if (to_home[a.y * W + a.x] <= 1) {
        a.carry = 0;
      } else downhill(a, to_home);
      continue;
    }
    // on the surface: look for food, sometimes go back down
    if (a.y <= SURFACE - 1) {
      int fy = SURFACE - 2 - mound[a.x];
      for (int y = std::max(0, fy - 2); y < SURFACE; y++)
        if (at(a.x, y) == FOOD) {
          at(a.x, y) = AIR;
          a.carry = 2;
          break;
        }
      a.x = std::clamp(a.x + a.dir, 0, W - 1);
      if (rnd() % 30 == 0) a.dir = -a.dir;
      if (to_top[(SURFACE) * W + a.x] >= 0 && rnd() % 4 == 0) a.y = SURFACE;
      continue;
    }
    // underground: wander the tunnels, now and then dig
    static const int dx[] = {1, -1, 0, 0, 1, -1}, dy[] = {0, 0, 1, -1, 1, 1};
    int k = rnd() % 6;
    int nx = a.x + dx[k], ny = a.y + dy[k];
    if (nx < 1 || nx >= W - 1 || ny < SURFACE || ny >= H - 1) continue;
    if (open(nx, ny)) {
      a.x = nx, a.y = ny;
    } else if (at(nx, ny) == SOIL && rnd() % 40 == 0) {
      at(nx, ny) = TUNNEL;
      if (rnd() % 2) at(std::min(nx + 1, W - 2), ny) = TUNNEL;  // tunnels two wide
      a.x = nx, a.y = ny;
      a.carry = 1;
      changed = true;
    }
    if (rnd() % 400 == 0) a.carry = 0, a.y = std::max(a.y - 1, SURFACE);  // wander up
  }
  if (changed || frame_no % 30 == 0) {
    bfs(to_top, true);
    bfs(to_home, false);
  }
}

inline void draw() {
  bool dark = night();
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint8_t c = at(x, y);
      uint16_t col;
      if (y < SURFACE) {
        col = dark ? sky_night[y] : sky_day[y];
      } else if (c == SOIL) {
        col = soil[y * W + x];
      } else if (c == STORE) {
        col = rgb(70, 45, 30);
      } else {
        col = rgb(55, 35, 25);
      }
      px[y * W + x] = col;
      if (c == FOOD) px[y * W + x] = rgb(240, 220, 120);
    }
  // glass frame
  rect(0, SURFACE - 1, W, 1, rgb(90, 70, 50));
  // mound of dug dirt on the surface
  for (int x = 0; x < W; x++)
    for (int h = 0; h < mound[x]; h++) put(x, SURFACE - 2 - h, (h + x) % 3 ? rgb(160, 115, 70) : rgb(140, 98, 60));
  // queen
  rect(qx - 2, qy, 5, 2, rgb(20, 10, 10));
  put(qx + 3, qy, rgb(20, 10, 10));
  // ants
  for (auto &a : ant) {
    int y = a.y <= SURFACE - 1 ? SURFACE - 2 - mound[a.x] : a.y;
    put(a.x, y, rgb(15, 8, 8));
    put(a.x + 1, y, rgb(15, 8, 8));
    if (a.carry == 1) put(a.x, y - 1, rgb(190, 140, 90));
    if (a.carry == 2) put(a.x, y - 1, rgb(240, 220, 120));
  }
  // a sun or moon
  int mx = 130, my = 12;
  for (int j = -4; j <= 4; j++)
    for (int i = -4; i <= 4; i++)
      if (i * i + j * j <= 16) put(mx + i, my + j, dark ? rgb(230, 230, 210) : rgb(255, 230, 140));
}
}  // namespace ants

// =====================================================================================
// Firefly meadow
// =====================================================================================
namespace meadow {
struct Fly {
  float x, y, vx, vy, phase, rate;
  int glow;
};
static const int NFLY = 46;
inline Fly fly[NFLY];
inline uint16_t *bg = nullptr;
inline int tap_flash = 0, tap_x = 0, tap_y = 0;

inline void make_background() {
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  for (int y = 0; y < H; y++) {
    uint16_t sky = mix(rgb(14, 16, 48), rgb(70, 50, 90), y / 120.0f);
    for (int x = 0; x < W; x++) bg[y * W + x] = sky;
  }
  for (int i = 0; i < 70; i++) {
    int x = rnd() % W, y = rnd() % 80;
    bg[y * W + x] = mix(bg[y * W + x], rgb(255, 250, 230), 0.3f + frand() * 0.6f);
  }
  // moon
  for (int j = -7; j <= 7; j++)
    for (int i = -7; i <= 7; i++)
      if (i * i + j * j <= 49) bg[(22 + j) * W + 120 + i] = rgb(240, 236, 210);
  for (int j = -7; j <= 7; j++)
    for (int i = -7; i <= 7; i++)
      if (i * i + j * j <= 49 && (i + 4) * (i + 4) + (j - 2) * (j - 2) <= 40) bg[(22 + j) * W + 120 + i] = rgb(50, 46, 86);
  // tree line
  for (int x = 0; x < W; x++) {
    int top = 92 + (int) (6 * sinf(x * 0.09f) + 4 * sinf(x * 0.23f + 1));
    if (x > 18 && x < 46) top = std::min(top, 70 + abs(x - 32) * 2);  // a tall tree
    for (int y = top; y < H; y++) bg[y * W + x] = rgb(12, 18, 24);
  }
  // meadow grass in front
  for (int x = 0; x < W; x++) {
    int top = 128 + (int) (3 * sinf(x * 0.05f));
    for (int y = top; y < H; y++) bg[y * W + x] = rgb(18, 30, 26);
    int blade = 3 + rnd() % 9;
    for (int y = top - blade; y < top; y++) bg[y * W + x] = rgb(22, 38, 30);
  }
}

inline void init() {
  if (!bg) make_background();
  for (auto &f : fly) f = {frange(4, W - 4), frange(70, 150), 0, 0, frand(), frange(0.0085f, 0.0105f), 0};
}

inline void tap(int x, int y) {
  tap_flash = 8, tap_x = x, tap_y = y;
  for (auto &f : fly) {
    float d2 = (f.x - x) * (f.x - x) + (f.y - y) * (f.y - y);
    if (d2 < 60 * 60) f.phase = std::min(1.0f, f.phase + 0.35f);
  }
}

inline void step() {
  int flashes = 0;
  for (auto &f : fly) {
    f.vx = f.vx * 0.96f + frange(-0.05f, 0.05f);
    f.vy = f.vy * 0.96f + frange(-0.04f, 0.04f);
    if (f.y < 66) f.vy += 0.02f;
    if (f.y > 150) f.vy -= 0.02f;
    if (f.x < 4) f.vx += 0.03f;
    if (f.x > W - 4) f.vx -= 0.03f;
    f.x += f.vx, f.y += f.vy;
    f.phase += f.rate;
    if (f.glow > 0) f.glow--;
    if (f.phase >= 1) {
      f.phase = 0;
      f.glow = 7;
      flashes++;
    }
  }
  // each flash nudges every other fly a little closer to flashing: they drift into sync
  if (flashes)
    for (auto &f : fly)
      if (f.glow == 0) f.phase = std::min(1.0f, f.phase + 0.012f * flashes);
  if (tap_flash > 0) tap_flash--;
}

inline void draw() {
  memcpy(px, bg, W * H * 2);
  for (auto &f : fly) {
    int x = (int) f.x, y = (int) f.y;
    if (f.glow > 0) {
      int g = f.glow * 30;
      add_light(x, y, g, g, g / 4);
      for (int k = 0; k < 4; k++) {
        static const int dx[] = {1, -1, 0, 0}, dy[] = {0, 0, 1, -1};
        add_light(x + dx[k], y + dy[k], g / 2, g / 2, g / 10);
      }
      add_light(x + 1, y + 1, g / 4, g / 4, 0);
      add_light(x - 1, y - 1, g / 4, g / 4, 0);
    } else {
      add_light(x, y, 18, 20, 8);
    }
  }
  if (tap_flash > 0) {
    int g = tap_flash * 24;
    for (int j = -2; j <= 2; j++)
      for (int i = -2; i <= 2; i++)
        if (i * i + j * j <= 5) add_light(tap_x + i, tap_y + j, g, g, g / 2);
  }
}
}  // namespace meadow

// =====================================================================================

static const char *NAMES[] = {"AQUARIUM", "ANT FARM", "MEADOW"};

// A tiny 5x7 font for the title, only the letters it needs.
inline const uint8_t *glyph(char c) {
  static const uint8_t A[] = {14, 17, 17, 31, 17, 17, 17}, D[] = {30, 17, 17, 17, 17, 17, 30},
                       E[] = {31, 16, 16, 30, 16, 16, 31}, F[] = {31, 16, 16, 30, 16, 16, 16},
                       I[] = {14, 4, 4, 4, 4, 4, 14}, M[] = {17, 27, 21, 21, 17, 17, 17},
                       N[] = {17, 25, 21, 19, 17, 17, 17}, O[] = {14, 17, 17, 17, 17, 17, 14},
                       Q[] = {14, 17, 17, 17, 21, 18, 13}, R[] = {30, 17, 17, 30, 20, 18, 17},
                       T[] = {31, 4, 4, 4, 4, 4, 4}, U[] = {17, 17, 17, 17, 17, 17, 14},
                       W_[] = {17, 17, 17, 21, 21, 27, 17}, SP[] = {0, 0, 0, 0, 0, 0, 0};
  switch (c) {
    case 'A': return A; case 'D': return D; case 'E': return E; case 'F': return F; case 'I': return I;
    case 'M': return M; case 'N': return N; case 'O': return O; case 'Q': return Q; case 'R': return R;
    case 'T': return T; case 'U': return U; case 'W': return W_;
    default: return SP;
  }
}

inline void draw_title() {
  const char *t = NAMES[mode];
  int n = strlen(t), w = n * 6 - 1, x0 = (W - w) / 2, y0 = 6;
  for (int y = y0 - 3; y < y0 + 10; y++)
    for (int x = x0 - 4; x < x0 + w + 4; x++)
      if (x >= 0 && x < W) px[y * W + x] = ((px[y * W + x] >> 2) & 0x39E7);  // darken behind the text
  for (int i = 0; i < n; i++) {
    const uint8_t *g = glyph(t[i]);
    for (int r = 0; r < 7; r++)
      for (int c = 0; c < 5; c++)
        if (g[r] & (16 >> c)) put(x0 + i * 6 + c, y0 + r, rgb(255, 255, 255));
  }
}

inline void start(int m) {
  mode = (m + 3) % 3;
  if (mode == 0) aqua::init();
  if (mode == 1) ants::init();
  if (mode == 2) meadow::init();
  title_until = esphome::millis() + 2500;
}

// Touch: a short touch is a tap, a sideways drag of 90+ pixels changes the scene.
inline int down_x = -1, down_y = -1, last_x = 0, last_y = 0;
inline void touch_down(int x, int y) { down_x = last_x = x, down_y = last_y = y; }
inline void touch_move(int x, int y) { last_x = x, last_y = y; }
inline void touch_up() {
  if (down_x < 0) return;
  int dx = last_x - down_x, dy = last_y - down_y;
  if (abs(dx) > 90 && abs(dx) > abs(dy)) {
    start(dx < 0 ? mode + 1 : mode - 1);
  } else {
    int x = down_x / SCALE, y = down_y / SCALE;
    if (mode == 0) aqua::tap(x, y);
    if (mode == 1) ants::tap(x, y);
    if (mode == 2) meadow::tap(x, y);
  }
  down_x = -1;
}

inline void build(esphome::display::Display *display, int first) {
  panel = display;
  px = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  prev = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  memset(prev, 0xA5, W * H * 2);  // forces a full first frame
  rng_state ^= esphome::millis() * 2654435761u;
  start(first);
}

// Send rows that changed, each 160-pixel row becoming three 480-pixel panel rows.
inline void present() {
  static uint16_t strip[W * SCALE * SCALE];
  for (int y = 0; y < H; y++) {
    const uint16_t *row = px + y * W;
    if (memcmp(row, prev + y * W, W * 2) == 0) continue;
    memcpy(prev + y * W, row, W * 2);
    uint16_t *out = strip;
    for (int x = 0; x < W; x++) {
      uint16_t c = (uint16_t) ((row[x] >> 8) | (row[x] << 8));  // the panel wants big-endian 565
      out[0] = out[1] = out[2] = c;
      out += 3;
    }
    memcpy(strip + W * SCALE, strip, W * SCALE * 2);
    memcpy(strip + 2 * W * SCALE, strip, W * SCALE * 2);
    panel->draw_pixels_at(0, y * SCALE, W * SCALE, SCALE, (const uint8_t *) strip,
                          esphome::display::COLOR_BITNESS_565, true);
  }
}

inline int frame() {
  frame_no++;
  if (mode == 0) aqua::step(), aqua::draw();
  if (mode == 1) {
    for (int i = 0; i < 2; i++) ants::step();
    ants::draw();
  }
  if (mode == 2) meadow::step(), meadow::draw();
  if (title_until) {
    if (esphome::millis() < title_until) draw_title();
    else title_until = 0;
  }
  present();
  return mode;
}

}  // namespace diorama
