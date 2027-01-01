// Diorama: little worlds that run on their own. Swipe left/right to change, tap to interact.
//   Aquarium   fish school and wander, bubbles rise, a snail crawls; tap to drop food.
//   Ant farm   ants dig tunnels over hours and pile the dirt on the surface; tap to drop a crumb.
//   Meadow     fireflies blink and slowly fall into sync; tap to flash and they answer.
//   Tidepool   a Maine tide pool on the real Portland tide; periwinkles graze trails, crabs hide,
//              hermit crabs trade up shells; tap casts a shadow and the crabs bolt.
//   Beehive    an observation hive: the queen lays in a spiral, nurses feed brood, foragers dance
//              for flower patches and store honey; winter cluster from the real month; tap puffs smoke.
//   Starlings  a murmuration, each bird following its seven nearest; a hawk hunts it; at night they roost
//              and something stirs them up every few minutes;
//              tap sends the hawk diving.
//   Sheepdog   a collie works a flock on open pasture in an endless round: the sheep graze apart and strays walk off,
//              something startles them, he runs out wide round the far side, gathers them, drives them to fresh
//              grass, lies down for a few seconds, and it starts again; beds down with them at night; tap startles
//              the sheep away from your finger.
//   Traffic    a ring road where phantom jams form by themselves; busier at rush hour; tap brakes a car.
//   Penguins   an emperor huddle in a blizzard, churning as the cold edge pushes in; tap sends a gust.
//   Intersection  signals, mixed traffic, left turns yielding, crowds on the crosswalks; tap: crossing button.
//   Spider     an orb weaver builds, mends and rebuilds her web, catches insects; tap breaks a strand.
//   Leafcutters  scent trails to the plants, leaves carried home to the fungus garden; tap drops leaves.
//   Sandpile   coloured sand poured into a glass, avalanches of every size; tap drops a handful.
//   Beaver dam  beavers fell trees and build the dam up where it leaks; the pond floods the valley; tap drops a log.
//   Bacteria   colonies of four habits race for food on agar, mutants resist; tap drops antibiotic.
//   Ski slope  a lift, a queue, skiers carving moguls into the run, a groomer at night; tap: a yard sale.
//   Tugboats   ships come in, tugs push them onto the berths, cranes work them, tugs pull them out; tap: horn.
//   Porch light  moths and beetles circle the lamp, geckos and a spider eat them, a bat swoops; tap: light off.
//   Cloud chamber  alpha, electron and muon tracks, V decays and showers in vapour; tap places a source.
//   Snail wall  snails graze a garden wall in the wet and hide in crevices in the dry, a thrush hunts them; tap: rain.
//   Balloons   hot-air balloons lay out, inflate, launch at dawn and dusk and drift on layered winds; tap: burner.
//   Dandelions  flowers open by day, go to seed, the wind carries the seeds downwind to sprout; tap blows.
//   Fireworks  shows in waves over a lake: nine shell kinds, reflections, smoke; tap bursts a shell there.
//   Salt marsh  the real Portland tide floods creeks and grass; crabs, snails, fish, herons, ducks; tap: a heron.
//   (Bakery, Airport, Construction and Diner: see their headers.)
//   Night sky  the real sky over Portland: stars, constellations, Moon phase, planets, meteor showers; tap turns.
//   Paper planes  kids throw paper planes off a hill; they loop, stall and glide on the wind; the day's best is kept.
//   Glassblowing  gather, marver, blow, reheat and shape at the bench; pieces fill the shelves; tap: furnace flare.
//   Snowman    small animals roll three snowballs round a clearing, build a snowman and dance; tap: a snowball.
// Swipe up for a clock band over the bottom of any scene, down to hide it.
// Hold a finger still for a moment to open a picker of every scene; tap one to go to it.
// Drawn at 160x160 and written straight to the panel at 3x, only the rows that changed. Never dimmed.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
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
inline int mode = 0, hour = 12;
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
inline bool night() { return hour >= 22 || hour < 6; }
inline void blend(int x, int y, uint16_t c, float a) {
  if (x >= 0 && y >= 0 && x < W && y < H) px[y * W + x] = mix(px[y * W + x], c, a);
}

// Real clock, set every 10 s from the yaml; utc_now() runs on between updates.
inline int month = 6, tz_min = -300;
inline double utc_base = 0;
inline uint32_t utc_ms = 0;
inline void set_clock(double unix, int local_minute, int mon) {
  utc_base = unix;
  utc_ms = esphome::millis();
  month = std::clamp(mon, 1, 12);
  int d = local_minute - (int) fmod(unix / 60.0, 1440.0);
  if (d > 720) d -= 1440;
  if (d < -720) d += 1440;
  tz_min = d;
}
inline bool clock_ok() { return utc_base > 0; }
inline double utc_now() { return (clock_ok() ? utc_base : 1795737600.0) + (esphome::millis() - utc_ms) / 1000.0; }
inline float local_hours() { return clock_ok() ? (float) fmod((utc_now() + tz_min * 60.0) / 3600.0, 24.0) : hour + 0.5f; }
// Rough sunrise and sunset in Portland, local clock time, from the month.
inline void sun_times(float &rise, float &set) {
  float sw = sinf(6.2832f * ((month - 1) * 30.44f + 15 - 80) / 365.0f);
  rise = 6.1f - 1.05f * sw;
  set = 18.25f + 2.15f * sw;
}

// A tiny 5x7 font: capitals, digits and a little punctuation.
inline const uint8_t *glyph(char c) {
  static const uint8_t A[] = {14, 17, 17, 31, 17, 17, 17}, B[] = {30, 17, 17, 30, 17, 17, 30},
                       C[] = {14, 17, 16, 16, 16, 17, 14}, D[] = {30, 17, 17, 17, 17, 17, 30},
                       E[] = {31, 16, 16, 30, 16, 16, 31}, F[] = {31, 16, 16, 30, 16, 16, 16},
                       G[] = {14, 17, 16, 23, 17, 17, 15}, H_[] = {17, 17, 17, 31, 17, 17, 17},
                       I[] = {14, 4, 4, 4, 4, 4, 14}, L[] = {16, 16, 16, 16, 16, 16, 31},
                       M[] = {17, 27, 21, 21, 17, 17, 17}, N[] = {17, 25, 21, 19, 17, 17, 17},
                       O[] = {14, 17, 17, 17, 17, 17, 14}, P[] = {30, 17, 17, 30, 16, 16, 16},
                       Q[] = {14, 17, 17, 17, 21, 18, 13}, R[] = {30, 17, 17, 30, 20, 18, 17},
                       S[] = {15, 16, 16, 14, 1, 1, 30}, T[] = {31, 4, 4, 4, 4, 4, 4},
                       U[] = {17, 17, 17, 17, 17, 17, 14}, V[] = {17, 17, 17, 17, 17, 10, 4},
                       W_[] = {17, 17, 17, 21, 21, 27, 17}, COL[] = {0, 12, 12, 0, 12, 12, 0},
                       J[] = {7, 2, 2, 2, 2, 18, 12}, K[] = {17, 18, 20, 24, 20, 18, 17},
                       X[] = {17, 17, 10, 4, 10, 17, 17}, Y[] = {17, 17, 10, 4, 4, 4, 4},
                       Z[] = {31, 1, 2, 4, 8, 16, 31}, SL[] = {1, 1, 2, 4, 8, 16, 16},
                       DASH[] = {0, 0, 0, 31, 0, 0, 0}, DOT[] = {0, 0, 0, 0, 0, 12, 12},
                       SP[] = {0, 0, 0, 0, 0, 0, 0};
  static const uint8_t DIG[10][7] = {{14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14},
                                     {14, 17, 1, 2, 4, 8, 31},     {31, 2, 4, 2, 1, 17, 14},
                                     {2, 6, 10, 18, 31, 2, 2},     {31, 16, 30, 1, 1, 17, 14},
                                     {6, 8, 16, 30, 17, 17, 14},   {31, 1, 2, 4, 8, 8, 8},
                                     {14, 17, 17, 14, 17, 17, 14}, {14, 17, 17, 15, 1, 2, 12}};
  if (c >= '0' && c <= '9') return DIG[c - '0'];
  switch (c) {
    case 'A': return A; case 'B': return B; case 'C': return C; case 'D': return D; case 'E': return E;
    case 'F': return F; case 'G': return G; case 'H': return H_; case 'I': return I; case 'L': return L;
    case 'M': return M; case 'N': return N; case 'O': return O; case 'P': return P; case 'Q': return Q;
    case 'R': return R; case 'S': return S; case 'T': return T; case 'U': return U; case 'V': return V;
    case 'W': return W_; case ':': return COL; case 'J': return J; case 'K': return K; case 'X': return X;
    case 'Y': return Y; case 'Z': return Z; case '/': return SL; case '-': return DASH; case '.': return DOT;
    default: return SP;
  }
}
inline void text(int x0, int y0, const char *t, uint16_t c) {
  for (int i = 0; t[i]; i++) {
    const uint8_t *g = glyph(t[i]);
    for (int r = 0; r < 7; r++)
      for (int k = 0; k < 5; k++)
        if (g[r] & (16 >> k)) put(x0 + i * 6 + k, y0 + r, c);
  }
}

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
  int carry;  // 0 nothing, 1 dirt, 2 food, 3 a dead nestmate for the midden
  int dir;
  bool alive;
  int stuck;           // steps without a way to where it is going
  uint32_t age, life;  // in steps (two per frame)
};
static const int NA = 30, NA0 = 14, MIDDEN_X = 150;
inline Ant ant[NA];
inline int stores = 0, midden = 0;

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
  for (int i = 0; i < NA; i++)
    ant[i] = {79, SURFACE + (int) (rnd() % 60), 0, (int) (rnd() % 2) * 2 - 1, i < NA0, 0, rnd() % 150000,
              150000 + rnd() % 150000};  // an ant lives one to two hours
  stores = midden = 0;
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

inline int open_around(int x, int y) {
  int n = 0;
  for (int j = -1; j <= 1; j++)
    for (int i = -1; i <= 1; i++) n += (i || j) && open(x + i, y + j);
  return n;
}

// An ant with no way out: put it down, without its load, on the nearest cell joined to the surface.
inline void rescue(Ant &a) {
  int best = -1, bd = 1 << 30;
  for (int y = SURFACE; y < H; y++)
    for (int x = 0; x < W; x++)
      if (to_top[y * W + x] >= 0) {
        int d = abs(x - a.x) + abs(y - a.y);
        if (d < bd) bd = d, best = y * W + x;
      }
  if (best >= 0) a.x = best % W, a.y = best / W;
  else a.x = 79, a.y = SURFACE - 1;
  a.carry = 0, a.stuck = 0;
}

inline void colony() {
  int n = 0;
  for (auto &a : ant) n += a.alive;
  // the queen lays when the stores are good (or the colony is down to a few)
  if ((stores >= 2 && n < NA && rnd() % 300 == 0) || (n < 6 && rnd() % 2400 == 0))
    for (auto &a : ant)
      if (!a.alive) {
        a = {qx, qy, 0, (int) (rnd() % 2) * 2 - 1, true, 0, 0, 150000 + rnd() % 150000};
        if (stores >= 2) stores -= 2;
        break;
      }
  // old ants die; a nestmate carries the body out to the midden
  for (auto &a : ant) {
    if (!a.alive || ++a.age < a.life) continue;
    a.alive = false;
    for (int k = 0; k < NA; k++) {
      Ant &b = ant[(k + a.x) % NA];
      if (b.alive && b.carry == 0) {
        b.carry = 3;
        break;
      }
    }
  }
  // now and then a seed drops on the surface by itself
  if (rnd() % 7200 == 0) tap(10 + rnd() % (W - 20), 0);
}

inline void step() {
  bool changed = false;
  colony();
  for (auto &a : ant) {
    if (!a.alive) continue;
    // safety net: an ant in solid ground, or loaded with no route home, is put back on the network
    bool lost = a.y >= SURFACE && !open(a.x, a.y);
    if (!lost && a.y >= SURFACE && a.carry) {
      int16_t *dist = a.carry == 2 ? to_home : to_top;
      lost = dist[a.y * W + a.x] < 0;
    }
    a.stuck = lost ? a.stuck + 1 : 0;
    if (a.stuck > 80) {  // about two seconds
      rescue(a);
      changed = true;
    }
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
        stores++;
      } else downhill(a, to_home);
      continue;
    }
    if (a.carry == 3) {  // the dead go out to the midden
      if (a.y <= SURFACE - 1) {
        if (abs(a.x - MIDDEN_X) <= 1) a.carry = 0, midden = std::min(midden + 1, 40);
        else a.x += a.x < MIDDEN_X ? 1 : -1, a.dir = a.x < MIDDEN_X ? 1 : -1;
      } else downhill(a, to_top);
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
    } else if (at(nx, ny) == SOIL && rnd() % 40 == 0 && open_around(nx, ny) <= 2) {  // dig at tunnel ends, not walls
      at(nx, ny) = TUNNEL;
      if (dx[k] && dy[k] && at(nx, a.y) == SOIL) at(nx, a.y) = TUNNEL;  // a diagonal dig stays joined
      if (rnd() % 2) at(std::min(nx + 1, W - 2), ny) = TUNNEL;  // tunnels two wide
      a.x = nx, a.y = ny;
      a.carry = 1;
      changed = true;
    }
    if (rnd() % 400 == 0 && a.y > SURFACE && open(a.x, a.y - 1)) a.carry = 0, a.y--;  // wander up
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
  // the midden: a small dark heap of the dead
  for (int k = 0; k < midden; k++) {
    int x = MIDDEN_X - 3 + (k * 5) % 7;
    put(x, SURFACE - 2 - mound[x] - k / 7, k & 1 ? rgb(62, 46, 40) : rgb(84, 70, 60));
  }
  // ants
  for (auto &a : ant) {
    if (!a.alive) continue;
    int y = a.y <= SURFACE - 1 ? SURFACE - 2 - mound[a.x] : a.y;
    put(a.x, y, rgb(15, 8, 8));
    put(a.x + 1, y, rgb(15, 8, 8));
    if (a.carry == 1) put(a.x, y - 1, rgb(190, 140, 90));
    if (a.carry == 2) put(a.x, y - 1, rgb(240, 220, 120));
    if (a.carry == 3) put(a.x, y - 1, rgb(70, 40, 36)), put(a.x + 1, y - 1, rgb(70, 40, 36));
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
// Tide pool: a rocky pool on the Maine shore, the water following the real tide at Portland
// =====================================================================================
namespace tidepool {
// Portland, ME, NOAA station 8418150: amplitude (m) and Greenwich phase (deg) from NOAA's
// harmonic constituents. V0 terms (Schureman): cT*T + cs*s + ch*h + cp*p + c0, T = sun hour angle + 180.
struct Con { float amp, g; uint8_t nod; int8_t cT, cs, ch, cp; int16_t c0; };
static const Con CON[] = {
    {1.375f, 102.2f, 1, 2, -2, 2, 0, 0},     // M2
    {0.208f, 139.1f, 0, 2, 0, 0, 0, 0},      // S2
    {0.300f, 70.5f, 1, 2, -3, 2, 1, 0},      // N2
    {0.144f, 201.4f, 2, 1, 0, 1, 0, -90},    // K1
    {0.113f, 182.0f, 3, 1, -2, 1, 0, 90},    // O1
    {0.068f, 77.1f, 1, 2, -3, 4, -1, 0},     // NU2
    {0.050f, 200.1f, 0, 1, 0, -1, 0, 90},    // P1
    {0.061f, 155.3f, 1, 2, -1, 2, -1, 180},  // L2
    {0.058f, 137.6f, 4, 2, 0, 2, 0, 0},      // K2
    {0.011f, 5.8f, 5, 4, -4, 4, 0, 0},       // M4
    {0.014f, 123.2f, 6, 6, -6, 6, 0, 0},     // M6
};
// Height above mean lower low water, metres.
inline double tide_m(double unix) {
  const double R = 3.14159265358979 / 180;
  double T = (unix / 86400.0 - 10957.5) / 36525.0;  // Julian centuries from J2000
  double s = 218.3164477 + 481267.88123421 * T, h = 280.46646 + 36000.76983 * T;
  double p = 83.3532465 + 4069.0137287 * T, N = (125.04452 - 1934.136261 * T) * R;
  double tau = 180 + fmod(unix, 86400.0) / 240.0;
  double sN = sin(N), cN = cos(N), s2 = sin(2 * N), c2 = cos(2 * N);
  double f[7] = {1, 1.0004 - 0.0373 * cN + 0.0002 * c2, 1.0060 + 0.1150 * cN - 0.0088 * c2,
                 1.0089 + 0.1871 * cN - 0.0147 * c2, 1.0241 + 0.2863 * cN + 0.0083 * c2, 0, 0};
  double u[7] = {0, -2.14 * sN, -8.86 * sN + 0.68 * s2, 10.80 * sN - 1.34 * s2, -17.74 * sN + 0.68 * s2, 0, 0};
  f[5] = f[1] * f[1], u[5] = 2 * u[1], f[6] = f[5] * f[1], u[6] = 3 * u[1];
  double z = 1.53;
  for (auto &c : CON) {
    double V = c.cT * tau + c.cs * s + c.ch * h + c.cp * p + c.c0;
    z += f[c.nod] * c.amp * cos((V + u[c.nod] - c.g) * R);
  }
  return z;
}
inline float tide_y(double unix) { return 121.0f - 18.2f * (float) tide_m(unix); }  // -0.6 m -> 132, 3.8 m -> 52

static const int SEA_X = 51, RIM_Y = 86, POOL_FULL = 87;
enum : uint8_t { SURF = 1, SKIN = 2, CAVE = 4, ZONE = 8 };  // open by rock, rock by open, under a boulder, in the pool
inline uint8_t *solid = nullptr, *flags = nullptr, *algae = nullptr;
inline uint16_t *base = nullptr, *dry = nullptr, *wet = nullptr;
inline int16_t *cover = nullptr, *hunt = nullptr;  // steps to a hiding place / to the starfish's mussel
inline int *queue = nullptr;
inline uint16_t *skin = nullptr;
inline int nskin = 0;
inline uint16_t water[H], foam[H];
inline int lvl[W];  // water surface per column this frame
inline float sea_y = -1, pool_y = POOL_FULL;

inline bool rock(int x, int y) { return x < 0 || x >= W || y >= H || (y >= 0 && solid[y * W + x]); }
inline uint8_t fl(int x, int y) { return (x < 0 || y < 0 || x >= W || y >= H) ? 0 : flags[y * W + x]; }
inline bool walk(int x, int y, bool zone) {
  uint8_t f = fl(x, y);
  if (!(f & SURF) || y < 56 || y >= H - 1 || x < 1 || x >= W - 1) return false;
  return !zone || (f & ZONE);
}

inline int top_at(int x) {
  static const uint8_t cliff[24] = {140, 134, 128, 122, 118, 118, 118, 118, 118, 110, 103, 97,
                                    96,  96,  96,  90,  84,  77,  76,  76,  76,  60,  44,  44};
  if (x < 46) return std::min(156, (int) (86 + (46 - x) * 1.35f + 2.5f * sinf(x * 0.5f) + 1.5f * sinf(x * 1.3f)));
  if (x < 58) return 85 + abs(x - 51) / 3 + (x % 4 == 0);
  if (x < 67) return 88 + (x - 58) * 7;
  if (x < 136) return 146 + (int) (2 * sinf(x * 0.21f) + sinf(x * 0.57f));
  return cliff[x - 136];
}

inline void recolor(int i) {
  uint16_t c = base[i];
  if (flags[i] & SKIN) c = mix(c, rgb(70, 118, 46), algae[i] * (0.85f / 255));
  dry[i] = c;
  wet[i] = solid[i] ? mix(c, rgb(20, 45, 60), 0.28f) : mix(c, water[i / W], 0.8f);
}

inline void bfs(int16_t *dist, const int *seeds, int n) {
  for (int i = 0; i < W * H; i++) dist[i] = -1;
  int head = 0, tail = 0;
  for (int k = 0; k < n; k++) dist[seeds[k]] = 0, queue[tail++] = seeds[k];
  while (head < tail) {
    int i = queue[head++], x = i % W, y = i / W;
    for (int dy = -1; dy <= 1; dy++)
      for (int dx = -1; dx <= 1; dx++) {
        int nx = x + dx, ny = y + dy;
        if (!walk(nx, ny, true)) continue;
        int j = ny * W + nx;
        if (dist[j] < 0) dist[j] = dist[i] + 1, queue[tail++] = j;
      }
  }
}

inline void build_world() {
  auto ps = [](int n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); };
  solid = (uint8_t *) ps(W * H), flags = (uint8_t *) ps(W * H), algae = (uint8_t *) ps(W * H);
  base = (uint16_t *) ps(W * H * 2), dry = (uint16_t *) ps(W * H * 2), wet = (uint16_t *) ps(W * H * 2);
  cover = (int16_t *) ps(W * H * 2), hunt = (int16_t *) ps(W * H * 2);
  queue = (int *) ps(W * H * sizeof(int));
  skin = (uint16_t *) ps(6000 * 2);
  for (int y = 0; y < H; y++) {
    water[y] = mix(rgb(90, 160, 160), rgb(16, 56, 76), std::clamp((y - 50) / 105.0f, 0.0f, 1.0f));
    foam[y] = mix(water[y], rgb(235, 245, 240), 0.55f);
  }
  memset(flags, 0, W * H);
  for (int x = 0; x < W; x++) {
    int t = top_at(x);
    for (int y = 0; y < H; y++) solid[y * W + x] = y >= t;
  }
  // boulders on the pool floor, resting on one side with a hollow under the other
  auto boulder = [](int cx, int cy, int rx, int ry) {
    int floor_y = cy + ry + 5;
    for (int dx = -rx; dx <= rx; dx++) {
      int x = cx + dx;
      float half = ry * sqrtf(1 - (dx * dx) / (float) (rx * rx));
      int bot = cy + (int) half;
      for (int y = cy - (int) half; y <= bot; y++) solid[y * W + x] = 1;
      if (dx > rx * 0.45f) {
        for (int y = bot; y < H; y++) solid[y * W + x] = 1;
      } else {
        for (int y = bot + 1; y < H; y++) solid[y * W + x] = y >= floor_y;
        if (dx >= -rx * 0.7f)
          for (int y = bot + 1; y < floor_y; y++) flags[y * W + x] |= CAVE;
      }
    }
  };
  boulder(88, 136, 13, 8);
  boulder(118, 139, 9, 6);
  static const int d4x[] = {1, -1, 0, 0}, d4y[] = {0, 0, 1, -1};
  nskin = 0;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int i = y * W + x;
      bool s = solid[i];
      for (int k = 0; k < 4; k++) {
        int nx = x + d4x[k], ny = y + d4y[k];
        if (nx < 0 || nx >= W || ny < 0 || ny >= H) continue;
        bool o = solid[ny * W + nx];
        if (s && !o) flags[i] |= SKIN;
        if (!s && o) flags[i] |= SURF;
      }
      if (s) flags[i] &= ~CAVE;
      if (!s && x >= 60 && y >= 96) flags[i] |= ZONE;
      if ((flags[i] & SKIN) && y >= 50 && nskin < 6000) skin[nskin++] = i;
    }
  // colours: granite, black lichen above the tides, the shore behind, sky and far sea
  for (int x = 0; x < W; x++) {
    int depth = 0;
    for (int y = 0; y < H; y++) {
      int i = y * W + x;
      float n = sinf(x * 0.31f + y * 0.17f) + 0.7f * sinf(x * 0.13f - y * 0.29f) + 0.5f * sinf(x * 0.7f + y * 0.9f);
      uint32_t r = rnd() & 15;
      uint16_t c;
      if (solid[i]) {
        depth++;
        c = n > 0.8f ? rgb(168, 152, 140) : (n < -0.9f ? rgb(120, 110, 104) : rgb(146, 134, 124));
        if (r == 0) c = rgb(196, 186, 176);
        if (r == 1) c = rgb(84, 78, 78);
        c = mix(c, rgb(46, 40, 44), std::min(0.5f, depth * 0.025f));
        if ((flags[i] & SKIN) && y < 56) c = mix(c, rgb(36, 36, 40), 0.7f);
      } else {
        depth = 0;
        if (y < 48) c = mix(rgb(140, 185, 215), rgb(214, 226, 228), y / 48.0f);
        else if (y < 54) c = mix(rgb(96, 130, 150), rgb(80, 112, 130), (y - 48) / 6.0f);
        else {
          float b = 0.5f + 0.5f * sinf(x * 0.11f + 2 * sinf(y * 0.07f)) * sinf(y * 0.05f + x * 0.03f);
          c = mix(mix(rgb(104, 98, 96), rgb(84, 79, 78), b + (r < 3 ? 0.2f : 0)), rgb(50, 46, 48), std::min(0.6f, (y - 54) / 150.0f));
        }
        if (flags[i] & CAVE) c = rgb(34, 30, 32);
      }
      base[i] = c;
    }
  }
  for (int x = 104; x < 138; x++) {  // an island on the horizon
    int top = 48 - (int) (4 * sinf((x - 104) / 34.0f * 3.1416f));
    for (int y = top; y < 48; y++) base[y * W + x] = rgb(108, 124, 132);
  }
  for (int j = -4; j <= 4; j++)
    for (int i = -4; i <= 4; i++)
      if (i * i + j * j <= 16) base[(16 + j) * W + 24 + i] = rgb(255, 244, 210);
  for (int i = 0; i < W * H; i++) algae[i] = (flags[i] & SKIN) ? (i / W > 62 ? 140 + rnd() % 116 : rnd() % 60) : 0;
  for (int i = 0; i < W * H; i++) recolor(i);
  int *seeds = (int *) ps(4000 * sizeof(int)), ns = 0;
  for (int i = 0; i < W * H && ns < 4000; i++)
    if ((flags[i] & CAVE) && walk(i % W, i / W, true) && rock(i % W, i / W + 1)) seeds[ns++] = i;
  bfs(cover, seeds, ns);
  heap_caps_free(seeds);
}

// ---- creatures ----
struct Winkle { int16_t x, y; int8_t dx, dy; uint16_t col; bool live; };
struct Crab { int16_t x, y; int8_t dir; uint8_t state; int16_t timer; uint16_t hunger; };  // 0 about, 2 fleeing, 3 hiding
struct Hermit { int16_t x, y; int8_t dir; uint8_t shell; float size; int16_t hide; };
struct Shell { int16_t x, y; uint8_t size; bool live; };
struct Anem { int16_t x, y; uint16_t col; float open; int16_t startle; };
struct Barn { int16_t x, y; int8_t nx, ny; uint8_t phase; };
struct Drop { float x, y, vx, vy; bool live; };
static const int NWK = 18, NCR = 3, NHC = 3, NSH = 8, NANEM = 6, NBA = 44, NMU = 28, NDR = 30;
inline Winkle wk[NWK];
inline Crab crab[NCR];
inline Hermit herm[NHC];
inline Shell shell[NSH];
inline Anem anem[NANEM];
inline Barn barn[NBA];
inline Drop drop[NDR];
inline int nbarn = 0, nmus = 0;
inline int16_t mus_x[NMU], mus_y[NMU];
inline bool mus_live[NMU];
inline int16_t star_x = 128, star_y = 140;
inline int star_target = -1, star_eat = 0, star_rest = 0;
inline int rip_x = 0, rip_y = 0, rip_t = 999;
// next high or low water, found a few steps per frame
inline double next_t = 0, scan_t = 0, scan_a = 0, scan_b = 0;
inline bool next_high = false, scanning = false, have_next = false;

inline int settle(int x, int y) {  // where something dropped at (x, y) comes to rest in the pool, or -1
  if (x < 1 || x >= W - 1) return -1;
  for (int yy = std::max(y, 96); yy < H - 1; yy++)
    if (!rock(x, yy) && rock(x, yy + 1)) return (fl(x, yy) & ZONE) ? yy : -1;
  return -1;
}
inline void drop_shell(int x, int y, int size) {
  int yy = settle(x, y);
  if (yy < 0) return;
  Shell *slot = &shell[rnd() % NSH];  // full: an old one is washed away
  for (auto &s : shell)
    if (!s.live) slot = &s;
  *slot = {(int16_t) x, (int16_t) yy, (uint8_t) size, true};
}
inline bool random_surf(int16_t &x, int16_t &y, bool zone, int x0, int x1) {
  for (int k = 0; k < 400; k++) {
    int rx = x0 + rnd() % (x1 - x0), ry = 60 + rnd() % (H - 62);
    if (walk(rx, ry, zone)) {
      x = rx, y = ry;
      return true;
    }
  }
  return false;
}
// walk along the bottom: drop if the way down is rock-side, else step forward, up or down one
inline bool crawl(int16_t &x, int16_t &y, int8_t &dir) {
  if (walk(x, y + 1, true)) return y++, true;
  static const int8_t dys[] = {1, 0, -1};
  for (int8_t d : dys)
    if (walk(x + dir, y + d, true)) return x += dir, y += d, true;
  dir = -dir;
  return false;
}

inline void init() {
  if (!solid) build_world();
  sea_y = -1;
  pool_y = POOL_FULL;
  have_next = scanning = false;
  next_t = 0;
  static const uint16_t wcol[] = {rgb(78, 62, 50), rgb(96, 80, 60), rgb(200, 160, 50), rgb(190, 110, 50)};
  for (int i = 0; i < NWK; i++) {
    Winkle &w = wk[i];
    w.live = random_surf(w.x, w.y, i % 2, i % 2 ? 60 : 4, i % 2 ? 150 : 56);
    w.dx = 1, w.dy = 0, w.col = wcol[i % 4];
  }
  for (int i = 0; i < NCR; i++) {
    int x = 72 + i * 22;
    crab[i] = {(int16_t) x, (int16_t) std::max(0, settle(x, 100)), (int8_t) (i % 2 ? 1 : -1), 0, 0, (uint16_t) (rnd() % 2000)};
  }
  static const uint8_t hs[] = {1, 2, 3};
  static const float hb[] = {0.9f, 1.85f, 2.7f};
  for (int i = 0; i < NHC; i++) {
    int x = 70 + i * 26;
    herm[i] = {(int16_t) x, (int16_t) std::max(0, settle(x, 100)), 1, hs[i], hb[i], 0};
  }
  for (auto &s : shell) s.live = false;
  drop_shell(128, 100, 4);
  drop_shell(74, 100, 2);
  // anemones: intertidal ledge, deep ledges, boulder, floor, seaward slope
  static const int ax[] = {155, 148, 141, 88, 76, 30};
  static const uint16_t acol[] = {rgb(240, 140, 70), rgb(240, 232, 222), rgb(206, 64, 74), rgb(240, 150, 176),
                                  rgb(240, 232, 222), rgb(206, 64, 74)};
  for (int i = 0; i < NANEM; i++) {
    int x = ax[i], y = 0;
    while (y < H - 1 && !rock(x, y + 1)) y++;
    anem[i] = {(int16_t) x, (int16_t) y, acol[i], 1, 0};
  }
  // barnacles on the rock between the tides, seaward side and cliff
  nbarn = 0;
  for (int k = 0; k < 4000 && nbarn < 26; k++) {
    int i = skin[rnd() % nskin], x = i % W, y = i / W;
    if (y < 54 || y > 112 || (x >= 60 && x < 136)) continue;
    bool near = false;
    for (int b = 0; b < nbarn; b++)
      if (abs(barn[b].x - x) < 3 && abs(barn[b].y - y) < 3) near = true;
    if (near) continue;
    int8_t nx = 0, ny = -1;
    if (rock(x, y - 1)) nx = rock(x - 1, y) ? 1 : -1, ny = 0;
    barn[nbarn++] = {(int16_t) x, (int16_t) y, nx, ny, (uint8_t) (rnd() % 18)};
  }
  // mussel bed on the left of the pool floor and the inner wall
  nmus = 0;
  for (int y = 100; y < H - 1 && nmus < NMU; y++)
    for (int x = 60; x < 104 && nmus < NMU; x++) {
      if (!walk(x, y, true) || (fl(x, y) & CAVE)) continue;
      bool near = false;
      for (int m = 0; m < nmus; m++)
        if (abs(mus_x[m] - x) < 3 && abs(mus_y[m] - y) < 3) near = true;
      if (!near) mus_x[nmus] = x, mus_y[nmus] = y, mus_live[nmus] = rnd() % 5 < 3, nmus++;
    }
  star_x = 132, star_y = std::max(0, settle(132, 100));
  star_target = -1, star_eat = 0, star_rest = 0;
  for (auto &d : drop) d.live = false;
  rip_t = 999;
}

inline void tap(int x, int y) {
  rip_x = x, rip_y = y, rip_t = 0;
  for (auto &c : crab)
    if (c.state != 3 && (c.x - x) * (c.x - x) + (c.y - y) * (c.y - y) < 70 * 70) c.state = 2;
  for (auto &a : anem)
    if ((a.x - x) * (a.x - x) + (a.y - y) * (a.y - y) < 50 * 50) a.startle = 120;
  for (auto &h : herm)
    if ((h.x - x) * (h.x - x) + (h.y - y) * (h.y - y) < 50 * 50) h.hide = 100;
}

inline void scan_tide(double now) {
  if (!scanning && (!have_next || now >= next_t)) {
    scanning = true, scan_t = now, scan_a = tide_m(now - 300), scan_b = tide_m(now);
  }
  if (!scanning) return;
  for (int k = 0; k < 6; k++) {
    double c = tide_m(scan_t + 300);
    if ((scan_b > scan_a && scan_b >= c) || (scan_b < scan_a && scan_b <= c)) {
      double den = scan_a - 2 * scan_b + c;
      double t = scan_t + (den != 0 ? 0.5 * (scan_a - c) / den * 300 : 0);
      if (t > now) {
        next_t = t, next_high = scan_b > scan_a, scanning = false, have_next = true;
        return;
      }
    }
    scan_a = scan_b, scan_b = c, scan_t += 300;
    if (scan_t > now + 20 * 3600.0) {
      scanning = false, have_next = false, next_t = now + 600;
      return;
    }
  }
}

inline void splash() {
  for (int k = 0; k < 14; k++)
    for (auto &d : drop)
      if (!d.live) {
        float x = frange(36, 50);
        d = {x, (float) lvl[(int) x] - 1, frange(0.5f, 1.5f), frange(-1.7f, -0.8f), true};
        break;
      }
  if (rnd() % 12 == 0)  // the sea brings an empty shell, onto the pool floor
    for (int k = 0; k < 6; k++) {
      int x = 64 + rnd() % 72;
      if (settle(x, 100) >= 140) {
        drop_shell(x, 100, 1 + rnd() % 4);
        break;
      }
    }
}

inline void step() {
  double now = utc_now();
  if (sea_y < 0 || frame_no % 100 == 0) sea_y = tide_y(now);
  scan_tide(now);
  float t = frame_no;
  bool joined = sea_y < RIM_Y + 0.5f;
  if (joined) pool_y = sea_y;
  else pool_y = std::clamp(pool_y + 1.0f / 9600, (float) POOL_FULL, 91.0f);  // seeps and evaporates
  if (rip_t < 999) rip_t++;
  for (int x = 0; x < W; x++) {
    bool sea = x < SEA_X;
    float w = 0;
    if (sea || joined) w = (sea ? 1.0f : 0.5f) * (1.6f * sinf(x * 0.16f - t * 0.09f) + 0.8f * sinf(x * 0.05f + t * 0.04f));
    if (!sea && rip_t < 60) {
      float d = fabsf((float) (x - rip_x));
      w += 1.2f * sinf(d * 0.7f - rip_t * 0.45f) * (1 - rip_t / 60.0f) * std::max(0.0f, 1 - d / 50);
    }
    lvl[x] = (int) floorf((sea ? sea_y : pool_y) + w + 0.5f);
  }
  // waves break over the rim near high water
  if (sea_y < RIM_Y + 12 && rnd() % (joined ? 90 : 70) == 0) splash();
  for (auto &d : drop) {
    if (!d.live) continue;
    d.vy += 0.09f, d.x += d.vx, d.y += d.vy;
    int x = (int) d.x, y = (int) d.y;
    if (x < 0 || x >= W || y >= H) { d.live = false; continue; }
    if (y >= 0 && (rock(x, y) || y >= lvl[x])) {
      d.live = false;
      if (x >= SEA_X && !rock(x, y) && !joined) pool_y = std::max((float) POOL_FULL, pool_y - 0.05f);
    }
  }
  // periwinkles graze the film; the bare trails grow back slowly
  static const int d8x[] = {1, 1, 0, -1, -1, -1, 0, 1}, d8y[] = {0, 1, 1, 1, 0, -1, -1, -1};
  static const int d4x[] = {1, -1, 0, 0}, d4y[] = {0, 0, 1, -1};
  int alive = 0;
  for (int i = 0; i < NWK; i++) {
    Winkle &w = wk[i];
    if (!w.live) continue;
    alive++;
    if ((frame_no + i) % 4) continue;
    if (w.y <= lvl[w.x] && rnd() % 40) continue;  // dry: sealed up, waiting
    int best = -1, bs = -100000;
    for (int k = 0; k < 8; k++) {
      int nx = w.x + d8x[k], ny = w.y + d8y[k];
      if (!walk(nx, ny, false)) continue;
      int food = 0;
      for (int q = 0; q < 4; q++)
        if (rock(nx + d4x[q], ny + d4y[q]) && ny + d4y[q] < H) food += algae[(ny + d4y[q]) * W + nx + d4x[q]];
      int s = food + 60 * (d8x[k] * w.dx + d8y[k] * w.dy) + (int) (rnd() % 60) - (ny <= lvl[nx] ? 300 : 0);
      if (s > bs) bs = s, best = k;
    }
    if (best < 0) continue;
    w.dx = d8x[best], w.dy = d8y[best];
    w.x += w.dx, w.y += w.dy;
    for (int q = 0; q < 4; q++) {
      int nx = w.x + d4x[q], ny = w.y + d4y[q];
      if (nx < 0 || nx >= W || ny >= H || !rock(nx, ny)) continue;
      int j = ny * W + nx;
      if (algae[j]) algae[j] = std::max(0, algae[j] - 70), recolor(j);
    }
  }
  if (alive < NWK && frame_no % 600 == 0)
    for (auto &w : wk)
      if (!w.live) {
        w.live = random_surf(w.x, w.y, false, 4, 44);
        break;
      }
  for (int k = 0; k < 40; k++) {
    int i = skin[rnd() % nskin];
    if (i / W > lvl[i % W] && algae[i] < 255 && (++algae[i] & 7) == 0) recolor(i);
  }
  // green crabs: wander, eat a periwinkle now and then, bolt for cover when startled
  for (auto &c : crab) {
    c.hunger++;
    if (c.state == 2) {
      int here = cover[c.y * W + c.x];
      if (here < 0) { c.state = 0; continue; }
      if (here == 0) { c.state = 3, c.timer = 300 + rnd() % 300; continue; }
      for (int k = 0; k < 8; k++) {
        int nx = c.x + d8x[k], ny = c.y + d8y[k];
        if (nx < 0 || nx >= W || ny < 0 || ny >= H) continue;
        int d = cover[ny * W + nx];
        if (d >= 0 && d < here) {
          if (d8x[k]) c.dir = d8x[k];
          c.x = nx, c.y = ny;
          break;
        }
      }
      continue;
    }
    if (c.state == 3) {
      if (--c.timer <= 0) c.state = 0, c.timer = 0;
      continue;
    }
    if (c.timer > 0) { c.timer--; continue; }
    if (frame_no % 2) continue;
    crawl(c.x, c.y, c.dir);
    if (rnd() % 150 == 0) c.timer = 20 + rnd() % 80;
    if (rnd() % 400 == 0) c.dir = -c.dir;
    if (rnd() % 4000 == 0) c.state = 2;
    if (c.hunger > 2400)
      for (auto &w : wk)
        if (w.live && abs(w.x - c.x) <= 3 && abs(w.y - c.y) <= 3) {
          w.live = false;
          drop_shell(w.x, w.y, 1);
          c.hunger = 0, c.timer = 80;
          break;
        }
  }
  // hermit crabs grow, and move into a roomier empty shell when they find one
  for (int i = 0; i < NHC; i++) {
    Hermit &h = herm[i];
    h.size += 0.00003f;
    if (h.size > 4.25f) {  // full grown: off to deeper water, leaving its shell; a small one turns up
      drop_shell(h.x, h.y - 1, h.shell);
      int x = 64 + rnd() % 20;
      h = {(int16_t) x, (int16_t) std::max(0, settle(x, 100)), 1, 1, 0.8f, 0};
    }
    h.size = std::min(h.size, 4.3f);
    if (h.hide > 0) { h.hide--; continue; }
    if ((frame_no + i) % 3) continue;
    int want = -1, bd = 1 << 30;
    if (h.size > h.shell + 0.25f)
      for (int k = 0; k < NSH; k++) {
        Shell &s = shell[k];
        if (!s.live || s.size <= h.shell || s.size + 0.25f < h.size || s.size > h.size + 1.5f || abs(s.y - h.y) > 6) continue;
        int d = abs(s.x - h.x);
        if (d < bd) bd = d, want = k;
      }
    if (want >= 0) {
      Shell &s = shell[want];
      if (abs(s.x - h.x) <= 1) {
        uint8_t old = h.shell;
        h.shell = s.size;
        s.size = old, s.x = h.x, s.y = h.y;  // the old shell stays behind for someone smaller
        h.hide = 40;
      } else {
        h.dir = s.x > h.x ? 1 : -1;
        crawl(h.x, h.y, h.dir);
      }
    } else if (rnd() % 3 == 0) {
      crawl(h.x, h.y, h.dir);
      if (rnd() % 120 == 0) h.dir = -h.dir;
    }
  }
  // the starfish creeps to the nearest mussel and eats it
  if (star_eat > 0) {
    if (--star_eat == 0) mus_live[star_target] = false, star_target = -1, star_rest = 2400;
  } else if (star_rest > 0) {
    star_rest--;
  } else if (frame_no % 12 == 0) {
    if (star_target < 0 || !mus_live[star_target]) {
      int best = -1, bd = 1 << 30;
      for (int m = 0; m < nmus; m++) {
        int d = (mus_x[m] - star_x) * (mus_x[m] - star_x) + (mus_y[m] - star_y) * (mus_y[m] - star_y) + (int) (rnd() % 200);
        if (mus_live[m] && d < bd) bd = d, best = m;
      }
      star_target = best;
      if (best >= 0) {
        int seed = mus_y[best] * W + mus_x[best];
        bfs(hunt, &seed, 1);
        if (hunt[star_y * W + star_x] < 0) star_target = -1;
      }
    } else {
      int here = hunt[star_y * W + star_x];
      if (here <= 2) star_eat = 600;
      else
        for (int k = 0; k < 8; k++) {
          int nx = star_x + d8x[k], ny = star_y + d8y[k];
          if (nx < 0 || nx >= W || ny < 0 || ny >= H) continue;
          int d = hunt[ny * W + nx];
          if (d >= 0 && d < here) {
            star_x = nx, star_y = ny;
            break;
          }
        }
    }
  }
  // mussels settle next to mussels
  if (frame_no % 150 == 0 && nmus) {
    int k = rnd() % nmus, any = 0, near = 0;
    for (int m = 0; m < nmus; m++)
      if (mus_live[m]) any++, near += abs(mus_x[m] - mus_x[k]) + abs(mus_y[m] - mus_y[k]) <= 6;
    if (!mus_live[k] && k != star_target && (near || (!any && rnd() % 3 == 0))) mus_live[k] = true;
  }
  // barnacles: new ones settle while the water is up
  if (frame_no % 300 == 0 && nbarn < NBA) {
    int i = skin[rnd() % nskin], x = i % W, y = i / W;
    bool ok = y >= 54 && y <= 112 && (x < 60 || x >= 136) && y > lvl[x];
    for (int b = 0; ok && b < nbarn; b++)
      if (abs(barn[b].x - x) < 3 && abs(barn[b].y - y) < 3) ok = false;
    if (ok) {
      int8_t nx = 0, ny = -1;
      if (rock(x, y - 1)) nx = rock(x - 1, y) ? 1 : -1, ny = 0;
      barn[nbarn++] = {(int16_t) x, (int16_t) y, nx, ny, (uint8_t) (rnd() % 18)};
    }
  }
  for (auto &a : anem) {
    if (a.startle > 0) a.startle--;
    float want = (a.y - 4 > lvl[a.x] && a.startle == 0) ? 1.0f : 0.0f;
    a.open += (want - a.open) * (want > a.open ? 0.02f : 0.08f);
  }
}

inline void draw_shell(int x, int y, int size, uint16_t col) {
  static const int SW[5] = {0, 2, 3, 4, 5}, SH[5] = {0, 2, 3, 3, 4};
  int w = SW[size], h = SH[size], x0 = x - w / 2;
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      if (!(j == 0 && (i == 0 || i == w - 1) && w > 2)) put(x0 + i, y - h + j, j == h - 1 ? mix(col, 0, 0.25f) : col);
  put(x0 + w / 2, y - h + h / 2, mix(col, 0, 0.45f));
}
inline uint16_t shell_col(int size) {
  static const uint16_t SC[5] = {0, rgb(110, 80, 60), rgb(205, 195, 175), rgb(190, 158, 118), rgb(222, 200, 160)};
  return SC[size];
}

inline void draw() {
  for (int x = 0; x < W; x++) {
    int L = lvl[x];
    for (int y = 0; y < H; y++) {
      int i = y * W + x;
      if (y < L) px[i] = dry[i];
      else if (solid[i]) px[i] = (flags[i] & SKIN) ? wet[i] : dry[i];
      else px[i] = y == L ? foam[y] : wet[i];
    }
  }
  float t = frame_no;
  // rockweed: floats up when covered, lies on the rock when the tide is out
  static const int rw[] = {12, 20, 28, 36, 43};
  for (int k = 0; k < 5; k++) {
    float fx = rw[k], fy = top_at(rw[k]) - 1;
    bool under = fy > lvl[rw[k]] + 1;
    for (int s = 0; s < 13; s++) {
      int ix = std::clamp((int) fx, 0, W - 1);
      if (under) {
        if (fy - 1 > lvl[ix]) fy -= 1, fx += sinf(t * 0.05f + s * 0.5f + k) * 0.5f;
        else fx -= 1, fy = lvl[ix] + 1;
      } else {
        fx -= 0.7f, fy += 1;
        for (int g = 0; g < 4 && rock((int) fx, (int) fy); g++) fy -= 1;
      }
      put((int) fx, (int) fy, s % 4 == 3 ? rgb(176, 150, 60) : rgb(116, 96, 40));
    }
  }
  for (int b = 0; b < nbarn; b++) {
    Barn &B = barn[b];
    put(B.x, B.y, rgb(222, 216, 200));
    put(B.x + B.nx, B.y + B.ny, rgb(176, 170, 156));
    if (B.y > lvl[B.x]) {  // feeding: the cirri sweep out and back
      int ph = (frame_no + B.phase) % 18;
      if (ph < 5) put(B.x + 2 * B.nx, B.y + 2 * B.ny, rgb(236, 200, 140));
      if (ph >= 1 && ph < 4) put(B.x + 3 * B.nx + (ph == 2 ? B.ny : 0), B.y + 3 * B.ny + (ph == 2 ? B.nx : 0), rgb(220, 180, 120));
    }
  }
  for (int m = 0; m < nmus; m++)
    if (mus_live[m]) {
      int x = mus_x[m], y = mus_y[m];
      rect(x - 1, y, 3, 1, rgb(34, 38, 66));
      put(x, y - 1, rgb(66, 76, 118));
      put(x + 1, y - 1, rgb(34, 38, 66));
    }
  for (auto &s : shell)
    if (s.live) draw_shell(s.x, s.y, s.size, shell_col(s.size));
  for (auto &a : anem) {
    uint16_t col = a.col, dark = mix(col, 0, 0.35f);
    int stalk = 1 + (int) (a.open * 3);
    for (int s = 0; s < stalk; s++) put(a.x, a.y - s, dark), put(a.x + 1, a.y - s, dark);
    if (a.open < 0.25f) {
      put(a.x - 1, a.y, dark), put(a.x + 2, a.y, dark);
      put(a.x, a.y - stalk, col), put(a.x + 1, a.y - stalk, col);
    } else {
      int top = a.y - stalk, span = 1 + (int) (a.open * 2.5f);
      for (int k = -span; k <= span + 1; k++) {
        int len = 1 + (int) (a.open * (2 + (k & 1)));
        float sw = sinf(t * 0.08f + k + a.x) * a.open;
        for (int l = 0; l < len; l++) put(a.x + k + (int) (sw * l * 0.6f), top - l, col);
      }
      put(a.x, top, dark), put(a.x + 1, top, dark);
    }
  }
  for (auto &h : herm) {
    int sw = h.shell + 1;
    draw_shell(h.x, h.y, h.shell, shell_col(h.shell));
    if (h.hide == 0) {
      int fx = h.x + h.dir * (sw / 2 + 1);
      put(fx, h.y - 1, rgb(214, 84, 50));
      put(fx + h.dir, h.y - 1, rgb(230, 110, 70));
      put(fx, h.y, rgb(190, 90, 60));
      put(fx, h.y - 2, rgb(20, 20, 20));
    }
  }
  for (auto &c : crab) {
    float shade = c.state == 3 ? 0.6f : 0;
    uint16_t body = mix(rgb(84, 112, 52), rgb(20, 20, 20), shade), dk = mix(rgb(52, 72, 36), rgb(20, 20, 20), shade);
    rect(c.x - 2, c.y - 2, 5, 2, body);
    put(c.x - 2, c.y - 2, dk), put(c.x + 2, c.y - 2, dk);
    int leg = (frame_no / 3 + c.x) & 1;
    put(c.x - 3, c.y - leg, dk), put(c.x + 3, c.y - 1 + leg, dk), put(c.x - 1, c.y, dk), put(c.x + 1, c.y, dk);
    put(c.x - 3, c.y - 3, mix(rgb(110, 136, 70), rgb(20, 20, 20), shade));
    put(c.x + 3, c.y - 3, mix(rgb(110, 136, 70), rgb(20, 20, 20), shade));
    put(c.x - 1, c.y - 3, rgb(10, 10, 10)), put(c.x + 1, c.y - 3, rgb(10, 10, 10));
  }
  {  // starfish, humped up while it eats
    int cx = star_x, cy = star_y - 2 - (star_eat > 0);
    uint16_t c = rgb(226, 112, 52), d = rgb(170, 70, 40);
    rect(cx - 1, cy - 1, 3, 3, c);
    static const int8_t arm[][2] = {{0, -2}, {0, -3}, {-2, -1}, {-3, -1}, {2, -1}, {3, -1}, {-1, 2}, {-2, 3}, {1, 2}, {2, 3}};
    for (auto &a : arm) put(cx + a[0], cy + a[1] + (star_eat > 0 && a[1] > 0 ? 1 : 0), c);
    put(cx, cy, d);
  }
  for (auto &w : wk)
    if (w.live) {
      put(w.x, w.y - 1, mix(w.col, rgb(255, 255, 255), 0.35f));
      put(w.x + 1, w.y - 1, w.col);
      put(w.x, w.y, w.col);
      put(w.x + 1, w.y, mix(w.col, 0, 0.4f));
    }
  for (auto &d : drop)
    if (d.live) put((int) d.x, (int) d.y, rgb(236, 246, 246));
  if (rip_t < 25) {  // a passing shadow
    float a = 0.35f * (1 - rip_t / 25.0f);
    for (int j = -14; j <= 14; j++)
      for (int i = -14; i <= 14; i++)
        if (i * i + j * j <= 196) blend(rip_x + i, rip_y + j, 0, a);
  }
  if (rip_t < 40) {
    float r = 2 + rip_t * 0.6f;
    int g = (int) (60 * (1 - rip_t / 40.0f));
    for (int k = 0; k < 40; k++) {
      int x = rip_x + (int) (r * cosf(k * 0.157f)), y = rip_y + (int) (r * 0.5f * sinf(k * 0.157f));
      if (x >= 0 && x < W && y > lvl[x]) add_light(x, y, g, g, g);
    }
  }
  if (have_next && clock_ok()) {
    long mins = (long) ((next_t + tz_min * 60.0) / 60.0) % 1440;
    int hh = (int) (mins / 60) % 12;
    char buf[16];
    snprintf(buf, sizeof buf, "%s %d:%02d", next_high ? "HIGH" : "LOW", hh ? hh : 12, (int) (mins % 60));
    int x0 = W - 3 - ((int) strlen(buf) * 6 - 1);
    text(x0 + 1, 21, buf, rgb(24, 34, 44));
    text(x0, 20, buf, rgb(240, 244, 240));
  }
}
}  // namespace tidepool

// =====================================================================================
// Beehive: an observation hive, the colony run by simple per-bee rules
// =====================================================================================
namespace hive {
static const int OUT_H = 34, ENT_X = 12, BCX = 80, BCY = 108;
enum : uint8_t { EMPTY, DIRTY, EGG, LARVA, CAPPED, NECTAR, HONEY, POLLEN };
struct Cell { uint8_t x, y, state, fill, pollen, hungry, drawn, busy; uint16_t t; };
static const int MAXC = 560;
inline Cell cell[MAXC];
inline int ncell = 0;
inline uint16_t order[MAXC];  // cells in a spiral out from the brood centre
inline uint16_t *bg = nullptr, *comb = nullptr;
static const float LAY[12] = {0.15f, 0.35f, 0.6f, 0.9f, 1, 1, 0.85f, 0.6f, 0.4f, 0.15f, 0, 0};
static const float FORAGE[12] = {0, 0, 0.25f, 0.7f, 1, 1, 0.9f, 0.8f, 0.6f, 0.3f, 0, 0};
static const float STORES[12] = {0.7f, 0.55f, 0.4f, 0.35f, 0.5f, 0.7f, 0.85f, 0.95f, 1, 1, 0.95f, 0.85f};
inline float lay = 1, forage = 1;
inline bool winter = false;
inline int season_month = 0;
static const int NPATCH = 4, NFLOW = 9;
static const int PATCH_X[NPATCH] = {28, 64, 102, 138};
inline int8_t flow_dx[NPATCH][NFLOW], flow_h[NPATCH][NFLOW];
inline float bloom[NPATCH], bloom_ph[NPATCH], bloom_w[NPATCH];
inline int shown[NPATCH];
inline uint16_t petal[NPATCH];
enum Task : uint8_t { IDLE, WANDER, FEED, CLEAN, TO_EXIT, FLY_OUT, GATHER, FLY_HOME, TO_STORE, DANCE, EAT, CLUSTER };
struct Bee {
  float x, y, tx, ty, hx, hy, age, life, ang, ph, dcx, dcy;
  int16_t cell, timer;
  uint8_t task, outside, carry, circuits, side, eats;
  int8_t patch;
  bool alive;
};
static const int NBEE = 90;
inline Bee bee[NBEE];
struct Queen { float x, y, tx, ty; int16_t cell, timer; };
inline Queen queen;
struct Puff { float x, y, vx, vy; int life; };
static const int NPUFF = 30;
inline Puff puff[NPUFF];
inline int calm = 0, honey_n = 0, nalive = 0;
inline float clx = BCX, cly = BCY + 6, brood_r = 20;

inline float cdist(const Cell &c, float x, float y) {
  float dx = c.x + 2 - x, dy = c.y + 1.5f - y;
  return sqrtf(dx * dx + dy * dy);
}
inline bool bee_day() {
  float h = local_hours();
  return h >= 7.5f && h < ((month >= 5 && month <= 8) ? 19.5f : 17.0f);
}
inline bool can_fly() { return bee_day() && forage > 0 && !calm && !winter; }

inline void season() {
  season_month = month;
  lay = LAY[month - 1], forage = FORAGE[month - 1];
  winter = month >= 11 || month <= 2;
  static const uint16_t spring[] = {rgb(250, 220, 40), rgb(246, 246, 236), rgb(250, 176, 200), rgb(250, 220, 40)};
  static const uint16_t summer[] = {rgb(176, 104, 214), rgb(246, 246, 236), rgb(104, 140, 240), rgb(250, 210, 50)};
  static const uint16_t fall[] = {rgb(236, 190, 30), rgb(156, 120, 224), rgb(236, 190, 30), rgb(246, 246, 236)};
  for (int p = 0; p < NPATCH; p++)
    petal[p] = month >= 9 ? fall[p] : (month >= 6 ? summer[p] : spring[p]);
}

inline void make_bg() {
  if (!bg) bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  uint32_t seed = 12345;
  auto r = [&seed]() { seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5; return seed; };
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint16_t c;
      if (y < 26) c = mix(rgb(120, 175, 225), rgb(205, 225, 235), y / 26.0f);
      else if (y < OUT_H) {
        if (winter) c = (r() % 7 == 0) ? rgb(204, 212, 226) : mix(rgb(238, 242, 246), rgb(206, 214, 228), (y - 26) / 8.0f);
        else c = (r() % 3 == 0) ? (month >= 9 ? rgb(118, 120, 52) : rgb(62, 112, 44)) : (month >= 9 ? rgb(134, 132, 60) : rgb(78, 132, 52));
      } else if (x < 5 || x >= 155 || y < 39 || y >= 155) {
        c = (r() % 5 == 0) ? rgb(134, 92, 52) : rgb(152, 106, 62);
        if (x == 4 || x == 155 || y == 38 || y == 155) c = rgb(90, 60, 35);
        if (y == OUT_H) c = rgb(184, 134, 82);
        if (x >= 9 && x <= 15 && y < 39) c = rgb(28, 18, 10);  // entrance
      } else {
        float edge = std::min(std::min(x - 5, 154 - x), std::min(y - 39, 154 - y)) / 12.0f;
        c = mix(rgb(170, 132, 66), rgb(212, 176, 96), std::min(1.0f, edge));
      }
      bg[y * W + x] = c;
    }
  for (int x = 3; x <= 21; x++) bg[32 * W + x] = rgb(184, 136, 82), bg[33 * W + x] = rgb(140, 100, 58);  // landing board
}

inline void redraw_patch(int p, int n) {
  int cx = PATCH_X[p];
  for (int y = 14; y < OUT_H - 2; y++)
    for (int x = cx - 10; x <= cx + 10; x++) comb[y * W + x] = bg[y * W + x];
  for (int f = 0; f < n; f++) {
    int x = cx + flow_dx[p][f], top = 29 - flow_h[p][f];
    for (int y = top; y <= 30; y++) comb[y * W + x] = rgb(56, 116, 40);
    comb[top * W + x] = rgb(250, 214, 60);
    comb[(top - 1) * W + x] = petal[p];
    comb[top * W + x - 1] = petal[p];
    comb[top * W + x + 1] = petal[p];
  }
  shown[p] = n;
}

inline uint8_t key(const Cell &c) {
  uint8_t d = 0;
  if (c.state == LARVA) d = (c.t < 80 ? 0 : c.t < 160 ? 1 : 2) | (c.hungry > 40 ? 4 : 0);
  if (c.state == NECTAR) d = c.fill;
  if (c.state == POLLEN) d = c.fill | (c.pollen << 2);
  return (c.state << 5) | d;
}
inline void draw_cell(const Cell &c) {
  static const char MASK[4][6] = {".XXX.", "XXXXX", "XXXXX", ".XXX."};
  static const uint16_t POL[4] = {rgb(236, 140, 30), rgb(240, 206, 48), rgb(196, 86, 40), rgb(160, 164, 60)};
  for (int j = 0; j < 4; j++)
    for (int i = 0; i < 5; i++) {
      if (MASK[j][i] != 'X') continue;
      uint16_t col = j == 0 ? rgb(70, 48, 22) : (j == 3 ? rgb(104, 74, 36) : rgb(84, 58, 27));  // empty
      switch (c.state) {
        case DIRTY: col = (i == 2 && j == 2) ? rgb(80, 60, 30) : rgb(58, 40, 22); break;
        case EGG: if (i == 2 && j == 1) col = rgb(250, 248, 235); break;
        case LARVA: {
          int sz = c.t < 80 ? 0 : c.t < 160 ? 1 : 2;
          bool on = (j == 2 && i >= 2 - sz / 2 && i <= 2 + (sz > 0)) || (sz >= 1 && j == 1 && i == 1) ||
                    (sz == 2 && ((j == 1 && i == 3) || (j == 2 && i == 1)));
          if (on) col = c.hungry > 40 ? rgb(196, 186, 166) : rgb(246, 240, 222);
          break;
        }
        case CAPPED: col = (i == 1 && j == 1) ? rgb(216, 172, 102) : (j == 3 ? rgb(170, 124, 62) : rgb(196, 148, 78)); break;
        case NECTAR: {
          uint16_t n = mix(rgb(84, 58, 27), rgb(236, 168, 38), 0.25f + 0.18f * c.fill);
          col = (i == 1 && j == 1) ? mix(n, rgb(255, 255, 230), 0.5f) : n;
          break;
        }
        case HONEY: col = ((i == 1 && j == 1) || (i == 3 && j == 2)) ? rgb(226, 206, 140) : rgb(240, 226, 168); break;
        case POLLEN:
          if (j >= 3 - c.fill) col = ((i + j) & 1) ? POL[c.pollen & 3] : mix(POL[c.pollen & 3], 0, 0.2f);
          break;
      }
      comb[(c.y + j) * W + c.x + i] = col;
    }
}

inline void spawn_bee(float x, float y, float age) {
  for (auto &b : bee)
    if (!b.alive) {
      b = {};
      b.x = b.tx = x, b.y = b.ty = y, b.hx = 1, b.age = age, b.alive = true;
      b.life = winter ? 400 : 28 + frand() * 16;  // in bee days
      b.patch = -1, b.cell = -1, b.task = IDLE;
      return;
    }
}

inline void init() {
  if (!comb) comb = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  season();
  make_bg();
  memcpy(comb, bg, W * H * 2);
  ncell = 0;
  for (int r = 0; r < 23; r++)
    for (int x = 6 + (r & 1) * 3; x + 4 <= 153 && ncell < MAXC; x += 6) {
      Cell &c = cell[ncell++];
      c = {};
      c.x = x, c.y = 40 + r * 5, c.drawn = 255;
    }
  // spiral order: distance from the centre plus a turn of angle
  static float keyv[MAXC];
  for (int i = 0; i < ncell; i++) {
    float dx = cell[i].x + 2 - BCX, dy = cell[i].y + 1.5f - BCY;
    keyv[i] = sqrtf(dx * dx + dy * dy) + (atan2f(dy, dx) + 3.1416f) / 6.2832f * 6;
    order[i] = i;
  }
  std::sort(order, order + ncell, [](uint16_t a, uint16_t b) { return keyv[a] < keyv[b]; });
  // a frame as it might look this month
  float R0 = winter ? 0 : 34 * lay, store = STORES[month - 1];
  for (int i = 0; i < ncell; i++) {
    Cell &c = cell[i];
    float d = cdist(c, BCX, BCY);
    if (d < R0) {
      int age = (int) (840 * (1 - d / R0)) + rnd() % 60;
      if (age < 120) c.state = EGG, c.t = age;
      else if (age < 360) c.state = LARVA, c.t = age - 120;
      else c.state = CAPPED, c.t = std::min(age - 360, 470);
    } else if (!winter && d < R0 + 9 && rnd() % 3) {
      c.state = POLLEN, c.fill = 1 + rnd() % 3, c.pollen = rnd() % 4;
    } else {
      float hp = (winter ? (c.y < 100 || d > 45 ? 0.92f : 0.08f) : ((c.y < 70 || d > 58) ? 0.9f : 0.1f)) * store;
      if (frand() < hp) c.state = HONEY;
      else if (!winter && frand() < 0.2f) c.state = NECTAR, c.fill = 1 + rnd() % 3;
      else if (winter && rnd() % 8 == 0) c.state = POLLEN, c.fill = 1 + rnd() % 3, c.pollen = rnd() % 4;
    }
  }
  for (int p = 0; p < NPATCH; p++) {
    for (int f = 0; f < NFLOW; f++) flow_dx[p][f] = (int8_t) (f * 2 - 8 + (int) (rnd() % 2)), flow_h[p][f] = 2 + rnd() % 5;
    bloom_ph[p] = frand() * 6.28f, bloom_w[p] = frange(0.00035f, 0.0007f);  // a bloom lasts several minutes
    shown[p] = -1;
  }
  for (auto &b : bee) b.alive = false;
  clx = BCX, cly = BCY + 6;
  int n = winter ? 60 : (int) (36 + 44 * forage);
  for (int i = 0; i < n; i++) {
    float a = frand() * 6.28f, r = frand() * (winter ? 18 : 40);
    spawn_bee(std::clamp(BCX + cosf(a) * r * 1.3f, 8.0f, 150.0f), std::clamp(BCY + sinf(a) * r, 42.0f, 150.0f), frand() * 36);
  }
  queen = {(float) BCX, (float) BCY, (float) BCX, (float) BCY, -1, 0};
  for (auto &p : puff) p.life = 0;
  calm = 0;
}

inline int nearest(float x, float y, bool (*ok)(const Cell &), float maxd) {
  int best = -1;
  float bd = maxd;
  for (int i = 0; i < ncell; i++) {
    const Cell &c = cell[i];
    if (c.busy || !ok(c)) continue;
    float d = fabsf(c.x + 2 - x) + fabsf(c.y + 1.5f - y);
    if (d < bd) bd = d, best = i;
  }
  return best;
}
inline bool is_hungry(const Cell &c) { return c.state == LARVA && c.hungry >= 24; }
inline bool is_dirty(const Cell &c) { return c.state == DIRTY; }
inline bool is_food(const Cell &c) { return c.state == HONEY || c.state == NECTAR; }
inline bool is_pollen(const Cell &c) { return c.state == POLLEN; }

inline void to_cell(Bee &b, int i, uint8_t task) {
  b.cell = i, b.task = task, b.timer = -1;
  b.tx = cell[i].x + 2, b.ty = cell[i].y + 1.5f;
  cell[i].busy = 1;
}

inline int store_cell(const Bee &b) {
  int best = -1;
  float bs = -1e9f, keep = std::max(brood_r + 4, 10 + 26 * lay);
  for (int k = 0; k < 40; k++) {
    int i = rnd() % ncell;
    Cell &c = cell[i];
    if (c.busy) continue;
    float d = cdist(c, BCX, BCY), s;
    if (b.carry == 1) {
      if (!(c.state == EMPTY || (c.state == NECTAR && c.fill < 4)) || (c.state == EMPTY && d < keep)) continue;
      s = d + (150 - c.y) * 0.5f + (c.state == NECTAR ? 15 : 0);
    } else {
      if (!(c.state == EMPTY || (c.state == POLLEN && c.fill < 3)) || d < keep) continue;
      s = -fabsf(d - (keep + 4)) * 2 + (c.state == POLLEN ? 6 : 0);
    }
    s -= (fabsf(c.x - b.x) + fabsf(c.y - b.y)) * 0.1f;
    if (s > bs) bs = s, best = i;
  }
  return best;
}

inline void decide(Bee &b) {
  b.timer = 0, b.cell = -1;
  if (winter) {  // winter cluster: pack in around the queen, shiver for warmth
    float cr = 5 + sqrtf(nalive) * 1.5f, a = frand() * 6.28f, r = cr * sqrtf(frand());
    b.tx = clx + cosf(a) * r, b.ty = cly + sinf(a) * r * 0.85f;
    b.task = CLUSTER, b.timer = 60 + rnd() % 120;
    return;
  }
  if (calm && b.eats) {
    int c = nearest(b.x, b.y, is_food, 400);
    if (c >= 0) return to_cell(b, c, EAT);
    b.eats = 0;
  }
  if (b.age < 10) {  // nurse
    int c = nearest(b.x, b.y, is_hungry, 60);
    if (c >= 0) return to_cell(b, c, FEED);
    c = nearest(b.x, b.y, is_dirty, 60);
    if (c >= 0) return to_cell(b, c, CLEAN);
    if (rnd() % 10 < 3) b.tx = queen.x + frange(-7, 7), b.ty = queen.y + frange(-5, 5);
    else {
      float a = frand() * 6.28f, r = frand() * (brood_r + 6);
      b.tx = BCX + cosf(a) * r, b.ty = BCY + sinf(a) * r;
    }
  } else {  // forager
    if (can_fly()) {
      if (b.patch >= 0 && bloom[b.patch] > 0.2f) { b.task = TO_EXIT; return; }
      b.patch = -1;
      for (auto &o : bee)
        if (o.alive && o.task == DANCE && o.timer >= 0 && fabsf(o.x - b.x) + fabsf(o.y - b.y) < 22 && rnd() % 2) {
          b.patch = o.patch, b.task = TO_EXIT;  // followed the dance
          return;
        }
      if (frand() < forage * 0.04f) { b.patch = rnd() % NPATCH, b.task = TO_EXIT; return; }  // scout
      b.tx = 14 + frand() * 40, b.ty = 42 + frand() * 26;
    } else {
      b.tx = 10 + frand() * 60, b.ty = 70 + frand() * 70;  // resting
    }
  }
  b.task = WANDER, b.timer = 20 + rnd() % 80;
}

inline bool go(Bee &b, float sp) {
  float dx = b.tx - b.x, dy = b.ty - b.y, d = sqrtf(dx * dx + dy * dy);
  if (d <= sp) {
    b.x = b.tx, b.y = b.ty;
    return true;
  }
  b.hx = dx / d, b.hy = dy / d;
  b.x += b.hx * sp + frange(-0.12f, 0.12f);
  b.y += b.hy * sp + frange(-0.12f, 0.12f);
  if (!b.outside) b.x = std::clamp(b.x, 6.0f, 153.0f), b.y = std::clamp(b.y, 40.0f, 153.0f);
  return false;
}

inline void tap(int x, int y) {
  for (auto &p : puff)
    if (p.life <= 0) p = {(float) x + frange(-3, 3), (float) y + frange(-3, 3), frange(-0.4f, 0.4f), frange(-0.7f, -0.15f), 60 + (int) (rnd() % 70)};
  calm = 600;
  int n = 0;
  for (auto &b : bee)
    if (b.alive && !b.outside && n < 16 && rnd() % 2) {
      if (b.cell >= 0) cell[b.cell].busy = 0;
      b.eats = 3, b.task = IDLE, n++;
    }
}

inline void cells_tick() {
  int brood = 0;
  honey_n = 0;
  for (int i = 0; i < ncell; i++) {
    Cell &c = cell[i];
    switch (c.state) {
      case EGG: if (++c.t >= 120) c.state = LARVA, c.t = 0, c.hungry = 0; brood++; break;
      case LARVA:
        brood++;
        if (c.hungry < 255) c.hungry++;
        if (c.hungry < 40) c.t++;  // a hungry larva stops growing
        if (c.hungry > 220) c.state = DIRTY, c.t = 0;
        else if (c.t >= 240) c.state = CAPPED, c.t = 0;
        break;
      case CAPPED:
        brood++;
        if (++c.t >= 480) {
          c.state = DIRTY, c.t = 0;
          if (nalive < (winter ? 70 : 40 + 45 * forage)) spawn_bee(c.x + 2, c.y + 1.5f, 0);
        }
        break;
      case DIRTY: if (++c.t > 400) c.state = EMPTY; break;
      case NECTAR: if (c.fill >= 4 && ++c.t >= 120) c.state = HONEY; break;
      case HONEY: honey_n++; break;
    }
  }
  brood_r = std::max(8.0f, sqrtf(brood * 30 / 3.1416f));
}

inline void step() {
  if (month != season_month) init();
  if (frame_no % 10 == 0) cells_tick();
  float tt = frame_no;
  for (int p = 0; p < NPATCH; p++)
    bloom[p] = winter ? 0 : std::clamp(forage * (1.15f * (0.5f + 0.5f * sinf(bloom_ph[p] + tt * bloom_w[p])) - 0.1f), 0.0f, 1.0f);
  if (calm > 0) calm--;
  for (auto &p : puff)
    if (p.life > 0) p.life--, p.x += p.vx, p.y += p.vy, p.vx *= 0.98f;
  bool day = bee_day();
  float sp = (day ? 0.32f : 0.2f) * (calm ? 0.45f : 1.0f);
  nalive = 0;
  for (auto &b : bee) nalive += b.alive;
  // winter: the cluster eats its way slowly toward the stores
  if (winter && frame_no % 300 == 0) {
    float cr = 5 + sqrtf(nalive) * 1.5f;
    int c = -1;
    float bd = 1e9f;
    for (int i = 0; i < ncell; i++)
      if (cell[i].state == HONEY) {
        float d = cdist(cell[i], clx, cly);
        if (d < bd) bd = d, c = i;
      }
    if (c >= 0 && bd > cr + 3) {
      clx += (cell[c].x + 2 - clx) / bd, cly += (cell[c].y + 1.5f - cly) / bd;
    }
    if (c >= 0 && honey_n > 50 && frame_no % 600 == 0)
      for (int k = 0; k < 20; k++) {
        Bee &b = bee[rnd() % NBEE];
        if (b.alive && b.task == CLUSTER) {
          to_cell(b, c, EAT);
          break;
        }
      }
  }
  if (!winter && frame_no % (honey_n > ncell / 2 ? 100 : 300) == 0 && honey_n > ncell / 3)  // the colony eats from its stores
    for (int k = 0; k < 20; k++) {
      Bee &b = bee[rnd() % NBEE];
      if (b.alive && !b.outside && b.task == WANDER) {
        int c = nearest(BCX, BCY, is_food, 400);  // stores in the brood nest go first
        if (c >= 0) to_cell(b, c, EAT);
        break;
      }
    }
  for (int i = 0; i < NBEE; i++) {
    Bee &b = bee[i];
    if (!b.alive) continue;
    if (!winter) b.age += 1.0f / 400;  // a bee day is 20 seconds
    if (!b.outside && b.age > b.life && b.task == WANDER) {
      b.alive = false;
      continue;
    }
    switch (b.task) {
      case IDLE: decide(b); break;
      case WANDER:
        if (go(b, sp) && --b.timer <= 0) b.task = IDLE;
        break;
      case CLUSTER:
        if (go(b, sp * 0.6f)) {
          if ((frame_no + i) % 6 == 0) b.x += frange(-0.6f, 0.6f), b.y += frange(-0.5f, 0.5f);
          if (--b.timer <= 0) b.task = IDLE;
        }
        break;
      case FEED: case CLEAN: case EAT: case TO_STORE: {
        if (b.timer < 0) {
          if (go(b, sp)) b.timer = b.task == EAT ? 50 : b.task == CLEAN ? 40 : 28;
          break;
        }
        if (--b.timer > 0) {
          if (b.timer % 8 == 0) b.hx = -b.hx;
          break;
        }
        Cell &c = cell[b.cell];
        c.busy = 0;
        uint8_t task = b.task;
        b.task = IDLE;
        if (task == FEED && c.state == LARVA) {
          c.hungry = 0;
          if (rnd() % 6 == 0) {  // nurses make brood food from nearby pollen
            int p = nearest(b.x, b.y, is_pollen, 40);
            if (p >= 0 && --cell[p].fill == 0) cell[p].state = EMPTY;
          }
        }
        if (task == CLEAN && c.state == DIRTY) c.state = EMPTY;
        if (task == EAT) {
          if (c.state == HONEY) c.state = NECTAR, c.fill = 3, c.t = 0;
          else if (c.state == NECTAR && --c.fill == 0) c.state = EMPTY;
          if (b.eats && --b.eats) {
            int n = nearest(b.x, b.y, is_food, 400);
            if (n >= 0) to_cell(b, n, EAT);
          }
        }
        if (task == TO_STORE) {
          if (b.carry == 1 && (c.state == EMPTY || (c.state == NECTAR && c.fill < 4))) {
            if (c.state == EMPTY) c.fill = 0;
            c.state = NECTAR, c.fill++, c.t = 0;
          }
          if (b.carry == 2 && (c.state == EMPTY || (c.state == POLLEN && c.fill < 3))) {
            if (c.state == EMPTY) c.fill = 0, c.pollen = b.patch & 3;
            c.state = POLLEN, c.fill++;
          }
          b.carry = 0;
          if (b.patch >= 0 && bloom[b.patch] > 0.45f && can_fly() && rnd() % 3) {  // a good patch: dance for it
            b.task = DANCE, b.timer = -1;
            b.dcx = 16 + frand() * 24, b.dcy = 46 + frand() * 16;
            b.tx = b.dcx, b.ty = b.dcy;
            b.circuits = 2 + (int) (bloom[b.patch] * 5), b.ph = 0, b.side = 0;
            b.ang = atan2f(26 - b.dcy, PATCH_X[b.patch] - b.dcx);
          } else if (can_fly() && b.patch >= 0) b.task = TO_EXIT;
        }
        break;
      }
      case DANCE: {
        if (b.timer < 0) {
          if (go(b, sp)) b.timer = 0;
          break;
        }
        b.ph += 0.025f;
        float ca = cosf(b.ang), sa = sinf(b.ang), L = 4, sg = b.side ? 1 : -1;
        if (b.ph < 0.5f) {  // the waggle run, pointing at the patch
          float u = b.ph * 4 - 1, wig = (frame_no & 1) ? 0.7f : -0.7f;
          b.x = b.dcx + ca * u * L - sa * wig, b.y = b.dcy + sa * u * L + ca * wig;
          b.hx = ca, b.hy = sa;
        } else {  // loop back round, alternating sides
          float th = (b.ph - 0.5f) * 6.2832f;
          b.x = b.dcx + ca * L * cosf(th) - sa * L * sinf(th) * sg;
          b.y = b.dcy + sa * L * cosf(th) + ca * L * sinf(th) * sg;
          b.hx = -ca, b.hy = -sa;
        }
        if (b.ph >= 1) {
          b.ph = 0, b.side ^= 1;
          if (--b.circuits == 0) b.task = can_fly() ? TO_EXIT : IDLE;
        }
        break;
      }
      case TO_EXIT:
        if (!can_fly() || b.patch < 0) { b.task = IDLE; break; }
        b.tx = ENT_X, b.ty = 41;
        if (go(b, sp * 1.3f)) {
          b.outside = 1, b.x = ENT_X, b.y = 33, b.task = FLY_OUT;
          int p = b.patch, n = std::max(0, shown[p]);
          if (n) {
            int f = rnd() % n;
            b.tx = PATCH_X[p] + flow_dx[p][f], b.ty = 28 - flow_h[p][f];
          } else b.tx = PATCH_X[p], b.ty = 24;
        }
        break;
      case FLY_OUT:
        if (!can_fly()) { b.task = FLY_HOME; break; }
        if (go(b, 1.1f)) b.task = GATHER, b.timer = 40 + rnd() % 60;
        else b.y += sinf(tt * 0.4f + i) * 0.3f;
        break;
      case GATHER:
        if (--b.timer <= 0 || !can_fly()) {
          b.carry = bloom[b.patch] > 0.2f ? (rnd() % 4 == 0 ? 2 : 1) : 0;
          if (b.age > b.life) { b.alive = false; break; }  // dies in the field
          b.task = FLY_HOME, b.tx = ENT_X, b.ty = 31;
        }
        break;
      case FLY_HOME:
        b.tx = ENT_X, b.ty = 31;
        if (go(b, 1.1f)) {
          b.outside = 0, b.x = ENT_X, b.y = 41;
          int c = b.carry ? store_cell(b) : -1;
          if (c >= 0) to_cell(b, c, TO_STORE);
          else {
            if (!b.carry) b.patch = -1;  // came back empty: give up on that patch
            b.carry = 0, b.task = IDLE;
          }
        } else b.y += sinf(tt * 0.4f + i) * 0.3f;
        break;
    }
  }
  // the queen lays in the empty cell nearest the centre, so the brood spirals outward
  if (queen.timer > 0) {
    if (--queen.timer == 0 && queen.cell >= 0) {
      Cell &c = cell[queen.cell];
      if (c.state == EMPTY) c.state = EGG, c.t = 0;
      c.busy = 0, queen.cell = -1;
    }
  } else {
    float dx = queen.tx - queen.x, dy = queen.ty - queen.y, d = sqrtf(dx * dx + dy * dy);
    if (d > 0.35f) queen.x += dx / d * 0.32f, queen.y += dy / d * 0.32f;
    else if (queen.cell >= 0) queen.timer = 30;
    else if (frame_no % 20 == 0) {
      if (frand() < (winter ? lay * 0.15f : lay * 0.9f)) {
        int pick = -1;
        float keep = std::max(brood_r + 4, 10 + 26 * lay);
        if (!winter) {
          for (int k = 0; k < ncell && pick < 0; k++) {
            Cell &c = cell[order[k]];
            if (c.state == EMPTY && !c.busy && cdist(c, BCX, BCY) < keep) pick = order[k];
          }
        } else {
          float bd = 12;
          for (int i = 0; i < ncell; i++)
            if (cell[i].state == EMPTY && !cell[i].busy && cdist(cell[i], clx, cly) < bd) bd = cdist(cell[i], clx, cly), pick = i;
        }
        if (pick >= 0) {
          queen.cell = pick, cell[pick].busy = 1;
          queen.tx = cell[pick].x + 2, queen.ty = cell[pick].y + 1.5f;
        }
      }
      if (queen.cell < 0) {
        float cx = winter ? clx : BCX, cy = winter ? cly : BCY;
        queen.tx = cx + frange(-6, 6), queen.ty = cy + frange(-5, 5);
      }
    }
  }
}

inline void draw_bee(const Bee &b, bool flying) {
  int ix = (int) (b.x + 0.5f), iy = (int) (b.y + 0.5f);
  uint16_t Y = rgb(230, 172, 40), D = rgb(54, 36, 14), T = rgb(150, 104, 36), WG = rgb(226, 230, 240);
  int wf = flying && (frame_no & 1);
  if (fabsf(b.hx) >= fabsf(b.hy)) {
    int d = b.hx >= 0 ? 1 : -1;
    put(ix - 2 * d, iy, D), put(ix - d, iy, Y), put(ix, iy, T), put(ix + d, iy, D);
    blend(ix - d, iy - 1 - wf, WG, 0.65f), blend(ix, iy - 1 - wf, WG, 0.65f);
    if (b.carry == 2) put(ix, iy + 1, rgb(240, 150, 30));
  } else {
    int d = b.hy >= 0 ? 1 : -1;
    put(ix, iy - 2 * d, D), put(ix, iy - d, Y), put(ix, iy, T), put(ix, iy + d, D);
    blend(ix + 1 + wf, iy - d, WG, 0.65f), blend(ix - 1 - wf, iy - d, WG, 0.4f);
    if (b.carry == 2) put(ix + 1, iy, rgb(240, 150, 30));
  }
}

inline void draw() {
  for (int i = 0; i < ncell; i++) {
    uint8_t k = key(cell[i]);
    if (k != cell[i].drawn) draw_cell(cell[i]), cell[i].drawn = k;
  }
  for (int p = 0; p < NPATCH; p++) {
    int n = (int) (bloom[p] * NFLOW + 0.5f);
    if (n != shown[p]) redraw_patch(p, n);
  }
  memcpy(px, comb, W * H * 2);
  if (!bee_day())  // night sky over the field, behind the flowers
    for (int y = 0; y < 26; y++)
      for (int x = 0; x < W; x++)
        if (comb[y * W + x] == bg[y * W + x])
          px[y * W + x] = ((x * 37 + y * 91) % 97 == 0) ? rgb(220, 224, 236) : mix(rgb(14, 20, 44), rgb(40, 52, 84), y / 26.0f);
  for (auto &b : bee)
    if (b.alive) draw_bee(b, b.outside);
  {  // queen: long tan abdomen, white paint dot for a 2026 queen
    int ix = (int) (queen.x + 0.5f), iy = (int) (queen.y + 0.5f), d = queen.tx >= queen.x ? 1 : -1;
    put(ix + 2 * d, iy, rgb(40, 26, 10));
    put(ix + d, iy, rgb(110, 70, 30));
    put(ix + d, iy - 1, rgb(255, 255, 255));
    for (int k = 0; k <= 3; k++) put(ix - k * d, iy, k == 1 ? rgb(150, 85, 30) : rgb(204, 124, 50));
    for (int k = 0; k <= 2; k++) put(ix - k * d, iy + 1, rgb(176, 102, 40));
    blend(ix, iy - 1, rgb(226, 230, 240), 0.6f), blend(ix - d, iy - 1, rgb(226, 230, 240), 0.6f);
  }
  for (auto &p : puff)
    if (p.life > 0) {
      float a = std::min(1.0f, p.life / 100.0f) * 0.55f;
      for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++) blend((int) p.x + i, (int) p.y + j, rgb(214, 214, 208), a);
    }
}
}  // namespace hive

// =====================================================================================
// Starlings: a murmuration over a field, each bird watching its seven nearest; a hawk hunts it
// =====================================================================================
namespace flock {
static const int NB = 260, GB = 16;  // birds, 10-pixel bins per side
struct Bird { float x, y, vx, vy, fear; int16_t rx, ry; uint8_t perched; };
inline Bird bird[NB];
inline int16_t bin_head[GB * GB], bin_next[NB];
inline uint16_t *bg = nullptr;
inline int *dirty = nullptr;  // pixels drawn last frame, put back from bg
inline int ndirty = 0, sky_key = -1;
inline bool full = true;
inline int crown[W];
inline float hx = -20, hy = 30, hvx = 0, hvy = 0, htx = 0, hty = 0;
inline int hstate = 0, htimer = 600;  // 0 away, 1 hunting, 2 leaving, 3 diving at a tap
inline bool roosting = false;  // night: settled in the trees until something stirs them
inline int roost_timer = 0;

inline void sky(float &day, float &dusk) {
  float rise, set, h = local_hours();
  sun_times(rise, set);
  day = std::min(std::clamp((h - rise + 0.4f) / 0.8f, 0.0f, 1.0f), std::clamp((set + 0.4f - h) / 0.8f, 0.0f, 1.0f));
  dusk = std::max(std::max(0.0f, 1 - fabsf(h - set) / 0.9f), 0.7f * std::max(0.0f, 1 - fabsf(h - rise) / 0.9f));
}

inline void build_bg(float day, float dusk) {
  uint16_t top = mix(rgb(10, 12, 34), rgb(96, 150, 214), day), bot = mix(rgb(28, 30, 62), rgb(196, 214, 228), day);
  bot = mix(bot, rgb(244, 150, 90), dusk * 0.75f);
  top = mix(top, rgb(70, 70, 140), dusk * 0.4f);
  uint32_t seed = 777;
  auto r = [&seed]() { seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5; return seed; };
  uint16_t tree = mix(mix(rgb(14, 26, 20), bot, 0.12f), rgb(4, 6, 8), (1 - day) * 0.6f);
  uint16_t field = (month == 12 || month <= 3) ? rgb(220, 226, 232) : (month >= 10 ? rgb(150, 128, 80) : rgb(96, 136, 62));
  field = mix(field, rgb(10, 12, 20), (1 - day) * 0.75f);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint16_t c = mix(top, bot, std::min(1.0f, y / 130.0f));
      if (y >= crown[x]) c = (r() % 5 == 0) ? mix(tree, rgb(0, 0, 0), 0.3f) : tree;
      if (y >= 142) c = ((y + (x >> 3)) % 4 == 0) ? mix(field, rgb(0, 0, 0), 0.15f) : field;
      bg[y * W + x] = c;
    }
  if (day < 0.3f)
    for (int i = 0; i < 60; i++) {
      int x = r() % W, y = r() % 100;
      if (y < crown[x]) bg[y * W + x] = mix(bg[y * W + x], rgb(255, 250, 230), (0.3f - day) * 2.5f * (0.3f + (r() % 60) / 100.0f));
    }
}

inline void init() {
  if (!bg) {
    bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    dirty = (int *) heap_caps_malloc((NB * 2 + 64) * sizeof(int), MALLOC_CAP_SPIRAM);
  }
  static const int pines[] = {14, 37, 61, 98, 121, 147};
  static const int ph[] = {22, 16, 26, 18, 24, 15};
  for (int x = 0; x < W; x++) {
    int c = 124 + (int) (5 * sinf(x * 0.07f) + 3 * sinf(x * 0.19f + 1)) + (int) (rnd() % 2);
    for (int k = 0; k < 6; k++) c = std::min(c, 126 - ph[k] + (int) (abs(x - pines[k]) * 2.2f));
    crown[x] = c;
  }
  sky_key = -1, roosting = false, roost_timer = 0;
  for (auto &b : bird) {
    b = {frange(40, 120), frange(30, 80), frange(-1, 1), frange(-0.5f, 0.5f), 0, 0, 0, 0};
    b.rx = rnd() % W, b.ry = crown[b.rx] + 2 + rnd() % 10;
  }
  hstate = 0, htimer = 400 + rnd() % 400;
  full = true;
}

inline void stir() {  // an owl glides over the trees and the roost bursts out
  roosting = false, roost_timer = 2400 + rnd() % 3600;  // airborne 2-5 min
  for (auto &b : bird)
    if (b.perched) b.perched = 0, b.vy = -1.5f - frand(), b.vx = frange(-1.2f, 1.2f), b.fear = 1;
  if (hstate == 0) hx = rnd() % 2 ? -6 : W + 6, hy = 112, hvx = hx < 0 ? 2.0f : -2.0f, hvy = 0, hstate = 2;
}

inline void tap(int x, int y) {
  float day, dusk;
  sky(day, dusk);
  if (roosting) stir();
  if (hstate == 0) hx = std::clamp(x + (rnd() % 2 ? -50 : 50), -6, W + 6), hy = -6, hvx = hvy = 0;
  hstate = 3, htx = x, hty = y;
}

inline void step() {
  float day, dusk;
  sky(day, dusk);
  int key = (int) (day * 20) * 32 + (int) (dusk * 20);
  if (key != sky_key) sky_key = key, build_bg(day, dusk), full = true;
  if (day >= 0.15f) roosting = false, roost_timer = 0;  // daytime: no roost
  else if (--roost_timer <= 0) {
    if (roosting) stir();
    else roosting = true, roost_timer = 3600 + rnd() % 6000;  // settle for 3-8 min
  }
  bool roost = roosting;
  float t = frame_no;
  float ax = 80 + 50 * sinf(t * 0.0023f), ay = 58 + 28 * sinf(t * 0.0037f + 1);
  (void) dusk;
  for (auto &h : bin_head) h = -1;
  float fx_c = 0, fy_c = 0;
  int nfly = 0;
  for (int i = 0; i < NB; i++) {
    Bird &b = bird[i];
    if (b.perched) continue;
    int bx = std::clamp((int) b.x / 10, 0, GB - 1), by = std::clamp((int) b.y / 10, 0, GB - 1);
    bin_next[i] = bin_head[by * GB + bx], bin_head[by * GB + bx] = i;
    fx_c += b.x, fy_c += b.y, nfly++;
  }
  if (nfly) fx_c /= nfly, fy_c /= nfly;
  for (int i = 0; i < NB; i++) {
    Bird &b = bird[i];
    if (roost) {
      if (!b.perched) {  // home to the trees
        float dx = b.rx - b.x, dy = b.ry - b.y, d = sqrtf(dx * dx + dy * dy) + 0.01f;
        if (d < 1.5f) b.perched = 1, b.x = b.rx, b.y = b.ry;
        else b.vx = b.vx * 0.9f + dx / d * 0.15f, b.vy = b.vy * 0.9f + dy / d * 0.15f, b.x += b.vx, b.y += b.vy;
      }
      continue;
    }
    if (b.perched) {
      if (rnd() % 80 == 0) b.perched = 0, b.vy = -1.2f, b.vx = frange(-1, 1);  // morning: off they go
      continue;
    }
    // the seven nearest
    int nb[7], nn = 0;
    float nd[7];
    int bx = std::clamp((int) b.x / 10, 0, GB - 1), by = std::clamp((int) b.y / 10, 0, GB - 1), looked = 0;
    static const int8_t ox[9] = {0, 1, -1, 0, 0, 1, -1, 1, -1}, oy[9] = {0, 0, 0, 1, -1, 1, 1, -1, -1};
    for (int o = 0; o < 9 && looked < 24; o++) {  // own bin first, and at most 24 birds looked at
      int gx = bx + ox[o], gy = by + oy[o];
      if (gx < 0 || gy < 0 || gx >= GB || gy >= GB) continue;
      {
        for (int j = bin_head[gy * GB + gx]; j >= 0 && looked < 24; j = bin_next[j]) {
          if (j == i) continue;
          looked++;
          float dx = bird[j].x - b.x, dy = bird[j].y - b.y, d2 = dx * dx + dy * dy;
          if (d2 > 225 || (nn == 7 && d2 >= nd[6])) continue;
          int k = nn < 7 ? nn++ : 6;
          while (k > 0 && nd[k - 1] > d2) nd[k] = nd[k - 1], nb[k] = nb[k - 1], k--;
          nd[k] = d2, nb[k] = j;
        }
      }
    }
    float fx = 0, fy = 0, mf = 0;
    if (nn) {
      float cx = 0, cy = 0, avx = 0, avy = 0, sx = 0, sy = 0;
      for (int k = 0; k < nn; k++) {
        Bird &o = bird[nb[k]];
        cx += o.x, cy += o.y, avx += o.vx, avy += o.vy;
        if (nd[k] < 6.25f) sx += (b.x - o.x) / (nd[k] + 0.3f), sy += (b.y - o.y) / (nd[k] + 0.3f);
        mf = std::max(mf, o.fear);
      }
      cx /= nn, cy /= nn, avx /= nn, avy /= nn;
      float al = 0.07f + b.fear * 0.25f;
      fx += (cx - b.x) * 0.006f + (avx - b.vx) * al + sx * 0.25f;
      fy += (cy - b.y) * 0.006f + (avy - b.vy) * al + sy * 0.25f;
    }
    fx += (ax - b.x) * 0.0006f, fy += (ay - b.y) * 0.0006f;
    if (b.x < 8) fx += 0.06f;
    if (b.x > W - 8) fx -= 0.06f;
    if (b.y < 14) fy += 0.06f;
    if (b.y > crown[std::clamp((int) b.x, 0, W - 1)] - 6) fy -= 0.1f;
    b.fear = std::max(b.fear * 0.97f, mf * 0.9f);  // alarm spreads neighbour to neighbour
    if (hstate) {
      float dx = b.x - hx, dy = b.y - hy, d2 = dx * dx + dy * dy;
      if (d2 < 22 * 22) {
        float d = sqrtf(d2) + 0.1f;
        fx += dx / d * 0.35f, fy += dy / d * 0.35f, b.fear = 1;
      }
    }
    b.vx += fx, b.vy += fy;
    float v = sqrtf(b.vx * b.vx + b.vy * b.vy) + 1e-4f, vmax = 1.5f + b.fear * 0.9f, vmin = 0.8f;
    if (v > vmax) b.vx *= vmax / v, b.vy *= vmax / v;
    if (v < vmin) b.vx *= vmin / v, b.vy *= vmin / v;
  }
  if (!roost)
    for (auto &b : bird)
      if (!b.perched) b.x += b.vx, b.y += b.vy;
  // the hawk
  if (roost && hstate != 2) hstate = hstate ? 2 : 0;
  if (hstate == 0) {
    if (!roost && --htimer <= 0) {
      hx = rnd() % 2 ? -6 : W + 6, hy = 20 + rnd() % 40;
      hvx = hx < 0 ? 1.5f : -1.5f, hvy = 0, hstate = 1, htimer = 260;
    }
  } else {
    float tx = hstate == 3 ? htx : fx_c, ty = hstate == 3 ? hty : fy_c, sp = hstate == 3 ? 3.2f : 2.3f;
    if (hstate == 2) tx = hx + hvx * 10, ty = hy - 20, sp = 2.5f;
    float dx = tx - hx, dy = ty - hy, d = sqrtf(dx * dx + dy * dy) + 0.01f;
    hvx += (dx / d * sp - hvx) * 0.05f, hvy += (dy / d * sp - hvy) * 0.05f;
    hx += hvx, hy += hvy;
    if (hstate == 1 && --htimer <= 0) hstate = 2;
    if (hstate == 3 && d < 4) hstate = 2, hvy = -1.5f;
    if (hstate == 2 && (hx < -10 || hx > W + 10 || hy < -10)) hstate = 0, htimer = 700 + rnd() % 900;
  }
}

inline void plot(int x, int y, uint16_t c) {
  if (x < 0 || y < 0 || x >= W || y >= H || ndirty >= NB * 2 + 64) return;
  px[y * W + x] = c;
  dirty[ndirty++] = y * W + x;
}

inline void draw() {
  if (full || title_until) memcpy(px, bg, W * H * 2), full = false;
  else
    for (int k = 0; k < ndirty; k++) px[dirty[k]] = bg[dirty[k]];
  ndirty = 0;
  float day, dusk;
  sky(day, dusk);
  uint16_t ink = mix(rgb(20, 16, 26), rgb(120, 126, 150), 1 - day);
  for (auto &b : bird) {
    int x = (int) b.x, y = (int) b.y;
    plot(x, y, ink);
    if (b.fear > 0.5f && !b.perched) plot(x + (b.vx > 0 ? -1 : 1), y, ink);
  }
  if (hstate) {
    int x = (int) hx, y = (int) hy, f = (frame_no / 3) & 1;
    uint16_t c = rgb(34, 22, 16), l = rgb(96, 70, 48);
    plot(x, y, c), plot(x, y + 1, l);
    if (hstate == 3) plot(x - 1, y - 1, c), plot(x + 1, y - 1, c);
    else if (f) plot(x - 1, y - 1, c), plot(x - 2, y - 1, l), plot(x + 1, y - 1, c), plot(x + 2, y - 1, l);
    else plot(x - 1, y, c), plot(x - 2, y + 1, l), plot(x + 1, y, c), plot(x + 2, y + 1, l);
  }
}
}  // namespace flock

// =====================================================================================
// Sheepdog: a collie gathers the flock and drives it on to fresh grass, over and over; seen from above
// =====================================================================================
namespace sheep {
static const int NS = 24, TG = 40;  // sheep, grass tiles per side (4 px each)
static const float SPREAD = 46;     // furthest sheep closer than this: together enough to go straight behind them for the drive
static const float GO_SPREAD = 36;  // furthest sheep this far from the flock centre: the dog gets up
static const int WATCH_MIN = 80, WATCH_MAX = 200;  // frames the dog lies watching (4 to 10 seconds)
static const float TIGHT = 5 + 2.2f * 4.9f;  // a gathered flock fits inside this (5 + 2.2 * sqrt(NS))
// Left alone the flock comes apart: a lead ewe walks off with a loose line behind her, a few bold
// ones wander away on their own, lambs bounce and chase, the rest graze outward to fresh grass.
// A few strays set off across the field the moment the dog lies down, and most times something
// startles the rest: a hare, a crow, a falling branch, a gust, or a few going off to the pond or
// into the shade. Within seconds the dog has work to do again.
enum { EWE, BOLD, LEAD, LAMB };
struct Sheep {
  float x, y, vx, vy, gx, gy;
  int16_t pause; uint8_t lying; int8_t face;
  uint8_t kind, trip; int8_t follow; int8_t chase;
  int16_t spook, rest, play; float ax, ay, space;
};
inline Sheep sh[NS];
struct Critter { float x, y, vx, vy; int t; uint8_t on; };
inline Critter hare = {}, crow = {};
inline int event_t = 2400, gust_t = 0, branch_t = 0;
inline float gust_x = 0, gust_y = 0, branch_x = 0, branch_y = 0, crow_tx = 0, crow_ty = 0;
static const int TREES[][3] = {{20, 30, 9}, {66, 148, 8}, {148, 128, 10}};
inline float dogx = 80, dogy = 150, dogvx = 0, dogvy = 0;
inline int8_t dog_face = 3;
inline float lie_x = 80, lie_y = 150;  // where the dog drops to watch (or sleep)
inline float out_a = 0;                // bearing from the flock centre where the outrun ends
inline float drive_x = 80, drive_y = 60;
inline bool drive_due = false, spot_set = false;
inline float fgx = 80, fgy = 80;  // flock centre, last step
inline uint8_t *block = nullptr;
inline uint8_t grass[TG * TG], grass_q[TG * TG];
inline uint16_t *tex = nullptr, *bg = nullptr;
enum { WATCH, OUTRUN, GATHER, DRIVE, BED };
inline int phase = WATCH, phase_t = 0;
inline int stray = -1, stray_t = 0;  // the sheep the dog is fetching, and for how long

inline bool blocked(int x, int y) {
  if (x < 6 || y < 6 || x > W - 7 || y > H - 7) return true;  // the dog can always get round a sheep
  return block[y * W + x];
}
inline bool grassy(int t) { return grass_q[t] != 255; }

inline void draw_tile(int t) {
  int tx = t % TG, ty = t / TG;
  float a = (255 - grass[t]) / 255.0f * 0.65f;
  for (int j = 0; j < 4; j++)
    for (int i = 0; i < 4; i++) {
      int p = (ty * 4 + j) * W + tx * 4 + i;
      bg[p] = block[p] ? tex[p] : mix(tex[p], rgb(176, 170, 96), a);
    }
  grass_q[t] = grass[t] >> 5;
}

inline void build() {
  tex = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  block = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  memset(block, 0, W * H);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint32_t r = rnd() % 9;
      uint16_t c = r == 0 ? rgb(70, 122, 48) : (r == 1 ? rgb(104, 152, 66) : rgb(86, 138, 58));
      if (r == 2 && rnd() % 40 == 0) c = rgb(240, 236, 200);  // daisies
      tex[y * W + x] = c;
    }
  for (int j = -9; j <= 9; j++)  // pond
    for (int i = -14; i <= 14; i++) {
      float e = i * i / 196.0f + j * j / 81.0f;
      if (e > 1) continue;
      int p = (124 + j) * W + 38 + i;
      block[p] = 1;
      tex[p] = e > 0.75f ? rgb(120, 140, 90) : mix(rgb(70, 120, 160), rgb(40, 80, 120), e);
    }
  static const int trees[][3] = {{20, 30, 9}, {66, 148, 8}, {148, 128, 10}};
  for (auto &t : trees)
    for (int j = -t[2]; j <= t[2]; j++)
      for (int i = -t[2]; i <= t[2]; i++) {
        int d2 = i * i + j * j, x = t[0] + i, y = t[1] + j;
        if (d2 > t[2] * t[2] || x < 0 || x >= W || y < 0 || y >= H) continue;
        tex[y * W + x] = (d2 < t[2] * t[2] / 3 && i < 0 && j < 0) ? rgb(70, 120, 56) : ((i + j) & 3 ? rgb(36, 80, 40) : rgb(28, 64, 32));
        if (d2 < 9) block[y * W + x] = 1;
      }
  for (int t = 0; t < TG * TG; t++) {
    int cx = (t % TG) * 4 + 2, cy = (t / TG) * 4 + 2;
    grass[t] = 200 + rnd() % 56;
    grass_q[t] = block[cy * W + cx] ? 255 : 0;
    if (grass_q[t] != 255) draw_tile(t);
    else
      for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) bg[((t / TG) * 4 + j) * W + (t % TG) * 4 + i] = tex[((t / TG) * 4 + j) * W + (t % TG) * 4 + i];
  }
}

inline void new_goal(Sheep &s) {
  s.gx = s.x, s.gy = s.y;
  if (phase == BED) return;  // bedded down: stay put
  if (phase != WATCH) {  // the dog is working: drift in toward the others
    s.gx = fgx + frange(-4, 4), s.gy = fgy + frange(-4, 4);
    return;
  }
  if (s.trip) return;  // off to the pond or the shade: keep going
  if (s.kind == LAMB) {  // stay by mum
    Sheep &m = sh[s.follow];
    s.gx = m.x + frange(-7, 7), s.gy = m.y + frange(-7, 7);
    return;
  }
  if (s.kind == EWE && s.follow >= 0 && rnd() % 4) {  // in the line behind the lead ewe
    Sheep &m = sh[s.follow];
    if (hypotf(m.x - s.x, m.y - s.y) > 7 || hypotf(m.vx, m.vy) > 0.08f) {
      float a = frand() * 6.2832f;
      s.gx = m.x + cosf(a) * 4, s.gy = m.y + sinf(a) * 4;
      return;
    }
  }
  float rmin = 5, rmax = 26, out = 3;
  if (s.kind == LEAD) rmin = 16, rmax = 36, out = 1;
  if (s.kind == BOLD && rnd() % 3 == 0) rmin = 25, rmax = 55, out = 0;  // off on its own
  int bl = -1;
  for (int k = 0; k < 8; k++) {  // the longest grass about, the further out from the others the better
    float a = frand() * 6.2832f, r = frange(rmin, rmax);
    int x = (int) (s.x + cosf(a) * r), y = (int) (s.y + sinf(a) * r);
    if (x < 10 || y < 10 || x > W - 11 || y > H - 11) continue;
    int t = (y / 4) * TG + x / 4;
    if (!grassy(t)) continue;
    int sc = grass[t] + (int) (out * std::min(30.0f, hypotf(x - fgx, y - fgy))) + (int) (rnd() % 40);
    if (sc > bl) bl = sc, s.gx = x, s.gy = y;
  }
}

// Something startles the sheep near (x, y): each bolts away from it, off at its own angle.
inline void spook(float x, float y, float r, int t) {
  for (auto &s : sh) {
    float dx = s.x - x, dy = s.y - y, d = hypotf(dx, dy) + 0.01f;
    if (d > r) continue;
    float a = atan2f(dy, dx) + frange(-0.9f, 0.9f);
    s.ax = cosf(a), s.ay = sinf(a), s.spook = t + rnd() % t, s.lying = 0, s.trip = 0, s.pause = 0;
  }
}

inline void start_event() {
  int e = rnd() % 5;
  if (e == 0) {  // a hare bolts across, close past the flock
    Sheep &s = sh[rnd() % NS];
    int side = rnd() % 4;
    float sx = side == 0 ? -4 : (side == 1 ? W + 4 : frange(10, W - 10));
    float sy = side < 2 ? frange(10, H - 10) : (side == 2 ? -4 : H + 4);
    float dx = s.x - sx, dy = s.y - sy, d = hypotf(dx, dy) + 0.01f;
    hare = {sx, sy, dx / d * 2.2f, dy / d * 2.2f, 0, 1};
  } else if (e == 1) {  // a crow drops in beside a sheep
    Sheep &s = sh[rnd() % NS];
    float a = frand() * 6.2832f, tx = std::clamp(s.x + cosf(a) * 9, 8.0f, W - 9.0f), ty = std::clamp(s.y + sinf(a) * 9, 8.0f, H - 9.0f);
    crow = {tx + 60 * cosf(a + 1), ty - 70, 0, 0, 0, 1};
    crow_tx = tx, crow_ty = ty;
  } else if (e == 2) {  // a dead branch comes down out of a tree
    const int *t = TREES[rnd() % 3];
    float a = frand() * 6.2832f;
    branch_x = t[0] + cosf(a) * (t[2] + 2), branch_y = t[1] + sinf(a) * (t[2] + 2), branch_t = 4000;
    spook(branch_x, branch_y, 40, 50);
  } else if (e == 3) {  // a gust: the grass flattens and the sheep upwind of the middle run with it
    float a = frand() * 6.2832f;
    gust_x = cosf(a), gust_y = sinf(a), gust_t = 80;
    for (auto &s : sh)
      if ((s.x - fgx) * gust_x + (s.y - fgy) * gust_y > -4 && rnd() % 3) {
        float b = a + frange(-1.1f, 1.1f);
        s.ax = cosf(b), s.ay = sinf(b), s.spook = 30 + rnd() % 50, s.lying = 0, s.pause = 0;
      }
  } else {  // a few go off to drink or to stand in the shade
    bool pond = rnd() % 2;
    const int *t = TREES[rnd() % 3];
    int n = 2 + rnd() % 3;
    for (int k = 0; k < n; k++) {
      Sheep &s = sh[rnd() % NS];
      if (s.kind == LAMB) continue;
      float a = frand() * 6.2832f;
      if (pond) s.gx = 38 + cosf(a) * 18, s.gy = 124 + sinf(a) * 12;
      else s.gx = t[0] + cosf(a) * (t[2] - 3), s.gy = t[1] + sinf(a) * (t[2] - 3);
      s.gx = std::clamp(s.gx, 10.0f, W - 11.0f), s.gy = std::clamp(s.gy, 10.0f, H - 11.0f);
      s.trip = 1, s.pause = 0, s.lying = 0;
    }
  }
}

inline void critters() {
  if (hare.on) {
    hare.t++;
    if (hare.t % 9 == 0) {  // jinks as it runs
      float a = atan2f(hare.vy, hare.vx) + frange(-0.5f, 0.5f);
      hare.vx = cosf(a) * 2.2f, hare.vy = sinf(a) * 2.2f;
    }
    hare.x += hare.vx, hare.y += hare.vy;
    spook(hare.x, hare.y, 16, 40);
    if (hare.x < -8 || hare.y < -8 || hare.x > W + 8 || hare.y > H + 8 || hare.t > 400) hare.on = 0;
  }
  if (crow.on == 1) {  // flying in
    float dx = crow_tx - crow.x, dy = crow_ty - crow.y, d = hypotf(dx, dy);
    if (d < 1.5f) crow.on = 2, crow.t = 0;
    else crow.x += dx / d * 1.4f, crow.y += dy / d * 1.4f;
  } else if (crow.on == 2) {  // on the ground, hopping and pecking; nearby sheep shy off
    crow.t++;
    if (crow.t % 40 == 0) crow.x += frange(-2, 2), crow.y += frange(-1.5f, 1.5f);
    if (crow.t % 30 == 0) spook(crow.x, crow.y, 10, 25);
    float near = 99;
    for (auto &s : sh) near = std::min(near, hypotf(s.x - crow.x, s.y - crow.y));
    if (crow.t > 500 || (near < 3 && crow.t > 60) || hypotf(dogx - crow.x, dogy - crow.y) < 12) {
      crow.on = 3, crow.vx = frange(-1, 1), crow.vy = -1.4f;
      spook(crow.x, crow.y, 18, 35);  // the flap sends them off
    }
  } else if (crow.on == 3) {
    crow.x += crow.vx, crow.y += crow.vy;
    if (crow.y < -6) crow.on = 0;
  }
  if (gust_t > 0) gust_t--;
  if (branch_t > 0) branch_t--;
}

inline void pick_spot(float cx, float cy) {  // somewhere new to take the flock, clear of the pond
  for (int k = 0; k < 30; k++) {
    float x = frange(34, W - 34), y = frange(34, H - 34);
    if (hypotf(x - 38, y - 124) < 34 || hypotf(x - cx, y - cy) < 40) continue;
    drive_x = x, drive_y = y, spot_set = true;
    return;
  }
  drive_x = W / 2, drive_y = H / 2 - 20, spot_set = true;
}

inline void lie_down(float gx, float gy, float fard, bool bed) {  // stop and watch, or curl up beside them
  float dx = dogx - gx, dy = dogy - gy, d = hypotf(dx, dy) + 0.01f;
  float r = bed ? TIGHT + 5 : std::max(d, fard + 8);  // drop on the spot unless right on top of them
  lie_x = std::clamp(gx + dx / d * r, 6.0f, W - 7.0f), lie_y = std::clamp(gy + dy / d * r, 6.0f, H - 7.0f);
  phase = bed ? BED : WATCH, phase_t = 0;
  for (auto &s : sh) s.pause = bed ? s.pause : rnd() % 40, new_goal(s);  // left alone: off they go
  if (bed) return;
  int n = 3 + rnd() % 3;  // strays: a few walk straight off across the field
  for (int k = 0; k < n; k++) {
    Sheep &s = sh[rnd() % NS];
    if (s.kind == LAMB) continue;
    float a = frand() * 6.2832f, r = frange(45, 75);
    int x = (int) std::clamp(gx + cosf(a) * r, 10.0f, W - 11.0f), y = (int) std::clamp(gy + sinf(a) * r, 10.0f, H - 11.0f);
    if (!grassy((y / 4) * TG + x / 4)) continue;
    s.gx = x, s.gy = y, s.trip = 1, s.pause = 0, s.lying = 0;
  }
  event_t = rnd() % 5 ? 30 + rnd() % 60 : 100000;  // most times something startles them soon after
}

inline void init() {
  if (!tex) build();
  phase = WATCH, phase_t = 500, drive_due = spot_set = false, stray = -1;
  for (int i = 0; i < NS; i++) {
    Sheep &s = sh[i];
    s = {};
    do s.x = frange(40, 120), s.y = frange(40, 110);
    while (blocked((int) s.x, (int) s.y));
    s.pause = rnd() % 100;
    s.face = rnd() % 4, s.space = frange(3.2f, 5.2f), s.follow = -1, s.chase = -1;
    // sheep 0 leads, 1-5 follow her in a line, 6-8 are bold, the last four are lambs
    s.kind = i == 0 ? LEAD : (i >= 6 && i <= 8 ? BOLD : (i >= NS - 4 ? LAMB : EWE));
    if (i >= 1 && i <= 5) s.follow = i - 1;
    if (s.kind == LAMB) s.follow = 9 + (i - (NS - 4)) * 2, s.space = 2.6f;
  }
  for (auto &s : sh) new_goal(s);
  hare.on = crow.on = 0, gust_t = branch_t = 0, event_t = 1200 + rnd() % 1200;
  dogx = lie_x = 80, dogy = lie_y = 150, dogvx = dogvy = 0, dog_face = 3;
}

inline void tap(int x, int y) {
  spook(x, y, 40, 25);  // they bolt away from the finger; the dog is up as soon as they have spread
  if (phase == WATCH) phase_t = std::max(phase_t, WATCH_MIN);
}

inline void step() {
  bool dark = night();
  phase_t++;
  // the flock: centre, furthest sheep, anyone near the edge
  float gx = 0, gy = 0, fard = 0;
  int fi = 0;
  bool edge = false;
  for (auto &s : sh) {
    gx += s.x, gy += s.y;
    edge = edge || s.x < 12 || s.y < 12 || s.x > W - 13 || s.y > H - 13;
  }
  gx /= NS, gy /= NS;
  fgx = gx, fgy = gy;
  for (int i = 0; i < NS; i++) {
    float d = hypotf(sh[i].x - gx, sh[i].y - gy);
    if (d > fard) fard = d, fi = i;
  }
  float fa = atan2f(sh[fi].y - gy, sh[fi].x - gx);
  // the routine: watch, outrun, gather (and sometimes drive), watch again; bed down at night
  {
    if (phase == WATCH && ((dark && phase_t > 60) || (phase_t > WATCH_MIN && (fard > GO_SPREAD || edge)) || phase_t > WATCH_MAX)) {
      drive_due = !dark;  // every round ends with a move to fresh grass
      if (drive_due && fard < SPREAD && !edge) {  // already together: go round behind them for the drive
        pick_spot(gx, gy);
        fa = atan2f(gy - drive_y, gx - drive_x);
      }
      phase = OUTRUN, phase_t = 0, out_a = fa;
    } else if (phase == OUTRUN && phase_t > 400) {
      phase = GATHER, phase_t = 0;
    } else if (phase == GATHER && (fard < TIGHT || (phase_t > 200 && fard < TIGHT + 8) || phase_t > 500)) {
      bool at_edge = gx < 36 || gy < 36 || gx > W - 37 || gy > H - 37;
      if (dark) lie_down(gx, gy, fard, true);
      else if (drive_due || at_edge) {
        if (!spot_set) pick_spot(gx, gy);
        phase = DRIVE, phase_t = 0;
      } else lie_down(gx, gy, fard, false);
    } else if (phase == DRIVE && (hypotf(gx - drive_x, gy - drive_y) < 8 || phase_t > 600)) {
      drive_due = spot_set = false;
      lie_down(gx, gy, fard, dark);
    } else if (phase == BED && !dark) {
      phase = WATCH, phase_t = 0;
      for (auto &s : sh) new_goal(s);
    } else if (phase == BED && phase_t > 200 && fard > TIGHT + 14) {
      phase = OUTRUN, phase_t = 0, out_a = fa;  // scattered in the night: fetch them again
    }
  }
  // something breaks the flock up while the dog is lying watching (once a watch)
  if (phase == WATCH && !dark && --event_t <= 0 && !hare.on && !crow.on) start_event(), event_t = 100000;
  critters();
  // the dog
  float tx = lie_x, ty = lie_y, sp = 0.8f;
  bool resting = phase == WATCH || phase == BED;
  if (phase == OUTRUN) {  // wide round the flock to the far side
    float r = std::max(fard + 22, TIGHT + 24);
    float da = atan2f(dogy - gy, dogx - gx), diff = out_a - da;
    diff = atan2f(sinf(diff), cosf(diff));
    if (fabsf(diff) < 0.35f && (hypotf(dogx - gx, dogy - gy) > r - 12 || phase_t > 300)) phase = GATHER, phase_t = 0;
    float a = da + std::clamp(diff, -0.7f, 0.7f);
    tx = gx + cosf(a) * r, ty = gy + sinf(a) * r, sp = 1.7f;
  }
  if (phase == GATHER || phase == DRIVE) {
    sp = 1.4f;
    float lim = phase == DRIVE ? TIGHT + 6 : TIGHT;
    if (fard > lim) {  // collect the strays: the one nearest him first, and stay with it until it is in
      if (stray < 0 || ++stray_t > 160 || hypotf(sh[stray].x - gx, sh[stray].y - gy) < lim) {
        float best = 1e9f;
        stray = fi, stray_t = 0;
        for (int i = 0; i < NS; i++) {
          float d = hypotf(sh[i].x - dogx, sh[i].y - dogy);
          if (hypotf(sh[i].x - gx, sh[i].y - gy) > lim && d < best) best = d, stray = i;
        }
      }
      Sheep &s = sh[stray];
      // behind it, working from side to side: that also walks it round the pond or a tree
      float a = atan2f(s.y - gy, s.x - gx) + sinf(stray_t * 0.12f) * 0.5f;
      tx = s.x + cosf(a) * 8, ty = s.y + sinf(a) * 8;
    } else if (phase == DRIVE) {  // walk on behind them, flanking from side to side
      float dx = gx - drive_x, dy = gy - drive_y, d = hypotf(dx, dy) + 0.01f;
      float w = sinf(phase_t * 0.11f) * 13;
      tx = gx + dx / d * (TIGHT + 6) - dy / d * w, ty = gy + dy / d * (TIGHT + 6) + dx / d * w, sp = 1.1f;
      stray = -1;
    } else tx = dogx, ty = dogy, stray = -1;
    float nearest = 1e9f;
    for (auto &s : sh) nearest = std::min(nearest, hypotf(s.x - dogx, s.y - dogy));
    if (nearest < 10) sp = 0.6f;
    float rl = hypotf(dogx - gx, dogy - gy) + 0.01f;  // go round the flock, not through it
    if (rl < TIGHT + 10 && hypotf(tx - dogx, ty - dogy) > 6) {
      float push = (TIGHT + 10 - rl) / (TIGHT + 10) * 1.4f;
      tx += (dogx - gx) / rl * push * 20, ty += (dogy - gy) / rl * push * 20;
    }
  }
  tx = std::clamp(tx, 2.0f, W - 3.0f), ty = std::clamp(ty, 2.0f, H - 3.0f);
  float dx = tx - dogx, dy = ty - dogy, dd = hypotf(dx, dy);
  if (dd > 1) {
    dogvx += (dx / dd * sp - dogvx) * 0.2f, dogvy += (dy / dd * sp - dogvy) * 0.2f;
  } else dogvx *= 0.5f, dogvy *= 0.5f;
  dogx += dogvx, dogy += dogvy;
  if (fabsf(dogvx) + fabsf(dogvy) > 0.1f) dog_face = fabsf(dogvx) > fabsf(dogvy) ? (dogvx > 0 ? 0 : 2) : (dogvy > 0 ? 1 : 3);
  else if (phase == WATCH) {  // lying down, eyes on the flock
    float fx = gx - dogx, fy = gy - dogy;
    dog_face = fabsf(fx) > fabsf(fy) ? (fx > 0 ? 0 : 2) : (fy > 0 ? 1 : 3);
  }
  bool dog_still = resting && dd < 2;
  // sheep: keep off the dog, bunch up when pressed, graze and drift apart when left alone
  bool calm = phase == WATCH;
  for (int i = 0; i < NS; i++) {
    Sheep &s = sh[i];
    float fx = 0, fy = 0;
    float ddx = s.x - dogx, ddy = s.y - dogy, d = hypotf(ddx, ddy) + 0.01f;
    if (s.lying) {
      if (phase == BED ? (d < 10 && !dog_still) : (--s.rest <= 0 || (d < 16 && !dog_still) || !calm)) s.lying = 0;
      continue;
    }
    bool scared = d < 26 && !dog_still;
    if (scared) fx += ddx / d * 0.12f * (26 - d) / 26, fy += ddy / d * 0.12f * (26 - d) / 26;
    float cx = 0, cy = 0;
    int cn = 0;
    for (int j = 0; j < NS; j++) {
      if (j == i) continue;
      float ox = s.x - sh[j].x, oy = s.y - sh[j].y, d2 = ox * ox + oy * oy;
      float r = (s.space + sh[j].space) * 0.5f;
      if (d2 < r * r && d2 > 0.001f) fx += ox / d2 * 0.06f, fy += oy / d2 * 0.06f;
      if (d2 < 400) cx += sh[j].x, cy += sh[j].y, cn++;
    }
    if (cn) {  // they keep together under the dog, hardly at all when left in peace
      float k = scared ? 0.012f : (calm ? 0.0003f : 0.0015f);
      fx += (cx / cn - s.x) * k, fy += (cy / cn - s.y) * k;
    }
    float vmax = scared ? 0.9f : 0.25f;
    if (s.spook > 0) {  // bolting from a fright
      s.spook--;
      fx += s.ax * 0.15f, fy += s.ay * 0.15f, vmax = std::max(vmax, 0.85f);
      if (s.spook == 0) s.pause = 60 + rnd() % 200, new_goal(s);
    } else if (s.kind == LAMB && calm && (s.play > 0 || rnd() % 900 == 0)) {  // lambs at play
      if (s.play <= 0) {
        s.play = 150 + rnd() % 200, s.chase = NS - 4 + rnd() % 4;
        if (s.chase == i) s.chase = s.follow;  // or butt at mum
      }
      s.play--;
      Sheep &o = sh[s.chase];
      float ox = o.x - s.x, oy = o.y - s.y, od = hypotf(ox, oy) + 0.01f;
      fx += ox / od * 0.08f, fy += oy / od * 0.08f, vmax = 0.7f;
      if (od < 6 && o.kind == LAMB && o.spook == 0) {  // the chased one runs off, and it is their turn
        float a = atan2f(-oy, -ox) + frange(-0.6f, 0.6f);
        o.ax = -cosf(a), o.ay = -sinf(a), o.spook = 20 + rnd() % 20;
        if (rnd() % 3 == 0) o.play = s.play, o.chase = i, s.play = 0;
      }
    } else if (!scared) {
      if (s.pause > 0) {
        s.pause--;
        s.vx *= 0.7f, s.vy *= 0.7f;
        int t = ((int) s.y / 4) * TG + (int) s.x / 4;
        if (s.pause % 10 == 0 && t >= 0 && t < TG * TG && grassy(t) && grass[t] > 20) grass[t] -= 3;
        if (phase == BED && rnd() % 200 == 0) s.lying = 1;
        if (calm && s.kind != LAMB && rnd() % 2500 == 0) s.lying = 1, s.rest = 400 + rnd() % 1400;  // down to chew the cud
        if (rnd() % 220 == 0) s.face = (s.face + (rnd() % 2 ? 1 : 3)) % 4;  // turns as it crops
      } else {
        float gdx = s.gx - s.x, gdy = s.gy - s.y, gd = hypotf(gdx, gdy) + 0.01f;
        float pull = s.kind == LAMB ? 0.04f : (s.trip ? 0.03f : 0.025f);
        fx += gdx / gd * pull, fy += gdy / gd * pull;
        if (s.kind == LAMB) vmax = 0.4f;
        if (gd < 2 || (!s.trip && rnd() % 400 == 0)) {
          int stay = s.trip ? 700 + rnd() % 900 : (calm ? 50 + rnd() % 120 : 20 + rnd() % 60);
          if (s.kind == LAMB) stay = 30 + rnd() % 90;
          s.trip = 0, s.pause = stay, new_goal(s);
        }
      }
    }
    s.vx = (s.vx + fx) * 0.9f, s.vy = (s.vy + fy) * 0.9f;
    float v = hypotf(s.vx, s.vy);
    if (v > vmax) s.vx *= vmax / v, s.vy *= vmax / v;
    if (blocked((int) (s.x + s.vx), (int) s.y)) s.vx = -s.vx * 0.3f;
    else s.x += s.vx;
    if (blocked((int) s.x, (int) (s.y + s.vy))) s.vy = -s.vy * 0.3f;
    else s.y += s.vy;
    s.x = std::clamp(s.x, 7.0f, W - 8.0f), s.y = std::clamp(s.y, 7.0f, H - 8.0f);
    if (v > 0.05f) s.face = fabsf(s.vx) > fabsf(s.vy) ? (s.vx > 0 ? 0 : 2) : (s.vy > 0 ? 1 : 3);
  }
  for (int k = 0; k < 30; k++) {  // grass grows back
    int t = rnd() % (TG * TG);
    if (grassy(t) && grass[t] < 255) grass[t]++;
  }
}

inline void draw() {
  for (int t = 0; t < TG * TG; t++)
    if (grassy(t) && grass_q[t] != (grass[t] >> 5)) draw_tile(t);
  memcpy(px, bg, W * H * 2);
  static const int fx_[4] = {1, 0, -1, 0}, fy_[4] = {0, 1, 0, -1};
  if (branch_t > 0) {  // the fallen branch
    float a = branch_x * 0.7f;
    for (int k = -5; k <= 5; k++) put((int) (branch_x + cosf(a) * k), (int) (branch_y + sinf(a) * k * 0.6f), rgb(96, 70, 44));
    put((int) branch_x + 2, (int) branch_y - 2, rgb(80, 120, 50)), put((int) branch_x - 3, (int) branch_y + 1, rgb(80, 120, 50));
  }
  if (gust_t > 0)  // the grass flattening as the gust runs over
    for (int k = 0; k < 14; k++) {
      uint32_t h = (k * 2654435761u) >> 8;
      float t = (80 - gust_t) * 2.4f - 40 + (h % 60);
      int x0 = (int) (fgx + (int) (h % 90) - 45 + gust_x * t), y0 = (int) (fgy + (int) ((h >> 8) % 90) - 45 + gust_y * t);
      for (int q = 0; q < 4; q++) put(x0 + (int) (gust_x * q), y0 + (int) (gust_y * q), rgb(150, 190, 100));
    }
  for (auto &s : sh) {
    int x = (int) s.x, y = (int) s.y, f = s.face;
    if (s.kind == LAMB) {  // small, very white, a skip in its step at play
      if ((s.play > 0 || s.spook > 0) && (frame_no / 4 + (&s - sh)) % 3 == 0) y--;
      uint16_t w = s.lying ? rgb(226, 224, 216) : rgb(252, 250, 244);
      rect(x, y, 2, 2, w);
      put(x + (fx_[f] > 0 ? 2 : (fx_[f] < 0 ? -1 : 0)), y + (fy_[f] > 0 ? 2 : (fy_[f] < 0 ? -1 : 0)), rgb(70, 60, 56));
      continue;
    }
    uint16_t wool = s.lying ? rgb(214, 210, 198) : rgb(238, 234, 222), shade = rgb(196, 192, 180);
    if (s.kind == LEAD) wool = s.lying ? rgb(200, 192, 176) : rgb(226, 216, 196);  // the old ewe is a bit grubby
    if (fx_[f]) rect(x - 1, y, 3, 2, wool), put(x - fx_[f], y + 1, shade);
    else rect(x, y - 1, 2, 3, wool), put(x + 1, y - fy_[f], shade);
    if (!s.lying || (frame_no / 30 + (&s - sh)) % 4) put(x + fx_[f] * 2, y + (fy_[f] ? fy_[f] * 2 : 0), rgb(44, 38, 36));
  }
  if (hare.on) {  // brown, long ears laid back
    int x = (int) hare.x, y = (int) hare.y, dx = hare.vx > 0 ? 1 : -1;
    uint16_t b = rgb(150, 110, 70);
    rect(x - 1, y, 3, 2, b), put(x + dx * 2, y, b), put(x - dx * 2, y, rgb(240, 236, 226));
    put(x + dx, y - 1, rgb(120, 84, 52)), put(x, y - 1 - (hare.t / 3) % 2, rgb(120, 84, 52));
  }
  if (crow.on) {
    int x = (int) crow.x, y = (int) crow.y;
    uint16_t k = rgb(18, 18, 24);
    if (crow.on == 2) {
      rect(x, y, 2, 2, k), put(x + 2, y + ((crow.t / 20) % 3 == 0), rgb(60, 60, 60));
    } else {
      bool up = (frame_no / 3) & 1;
      put(x, y, k), put(x + 1, y, k);
      put(x - 1, y - up, k), put(x - 2, y - up, k), put(x + 2, y - up, k), put(x + 3, y - up, k);
    }
  }
  {
    int x = (int) dogx, y = (int) dogy, f = dog_face;
    uint16_t blk = rgb(22, 22, 26), wht = rgb(236, 236, 230);
    bool still = hypotf(dogvx, dogvy) < 0.1f;
    if (still && phase == BED) {  // curled up asleep
      rect(x, y, 2, 2, blk), put(x + 1, y + 1, wht);
    } else if (still && phase == WATCH) {  // clapped down, head up, ears pricked
      put(x - fx_[f], y - fy_[f], blk), put(x, y, blk);
      put(x + fx_[f], y + fy_[f], wht);
      int hx = x + fx_[f] * 2, hy = y + fy_[f] * 2;
      put(hx, hy, blk);
      if (fx_[f]) put(hx, hy - 1, blk);
      else put(hx - 1, hy + fy_[f], blk), put(hx + 1, hy + fy_[f], blk);
    } else {
      for (int k = -1; k <= 1; k++) put(x + fx_[f] * k, y + fy_[f] * k, blk);
      put(x + fx_[f] * 2, y + fy_[f] * 2, blk);
      put(x + fx_[f] + fy_[f], y + fy_[f] + fx_[f], wht);
      put(x - fx_[f] * 2, y - fy_[f] * 2, (frame_no / 3) & 1 ? wht : blk);
    }
  }
}
}  // namespace sheep

// =====================================================================================
// Traffic: a ring road, cars on the Nagel-Schreckenberg rules; jams appear by themselves
// =====================================================================================
namespace traffic {
static const int CX = 80, CY = 88, SL = 26, STEP = 6, VMAX = 3, MAXCAR = 64;
static const float CELL = 4.5f;
struct Car { int16_t c, v, hold, brake; uint16_t col; };
struct Lane { float r; int dir, L, n; float P; Car car[MAXCAR]; };
inline Lane lane[2];
inline uint16_t *bg = nullptr;
inline int sub = 0, nsteps = 0;

// Position and heading at distance s along a lane (outer runs clockwise, inner the other way).
inline void at(const Lane &ln, float s, float &x, float &y, float &tx, float &ty) {
  float r = ln.r, u = fmodf(s, ln.P);
  if (u < 0) u += ln.P;
  if (ln.dir < 0) u = ln.P - u;
  const float PI = 3.14159265f;
  if (u < 2 * SL) x = CX - SL + u, y = CY - r, tx = 1, ty = 0;
  else if ((u -= 2 * SL) < PI * r) {
    float a = -PI / 2 + u / r;
    x = CX + SL + r * cosf(a), y = CY + r * sinf(a), tx = -sinf(a), ty = cosf(a);
  } else if ((u -= PI * r) < 2 * SL) x = CX + SL - u, y = CY + r, tx = -1, ty = 0;
  else {
    u -= 2 * SL;
    float a = PI / 2 + u / r;
    x = CX - SL + r * cosf(a), y = CY + r * sinf(a), tx = -sinf(a), ty = cosf(a);
  }
  if (ln.dir < 0) tx = -tx, ty = -ty;
}
inline int ramp_cell(const Lane &ln) {  // where the side road joins, bottom middle
  float u = 2 * SL + 3.14159265f * ln.r + SL;
  if (ln.dir < 0) u = ln.P - u;
  return (int) (u / (ln.P / ln.L)) % ln.L;
}
inline float track_d(int x, int y) {
  if (abs(x - CX) <= SL) return fabsf((float) (y - CY));
  int ex = x < CX ? CX - SL : CX + SL;
  return hypotf(x - ex, y - CY);
}

inline void make_bg() {
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      float d = track_d(x, y);
      uint32_t r = rnd() % 7;
      uint16_t c = r == 0 ? rgb(76, 126, 56) : rgb(86, 138, 62);
      bool side = abs(x - CX) <= 5 && y > CY + 50;
      if ((d >= 38 && d <= 52) || side) {
        c = r == 0 ? rgb(58, 60, 64) : rgb(66, 68, 72);
        if ((d < 39 || d > 51) && !side) c = rgb(206, 206, 196);
        if (side && abs(x - CX) == 5 && y > CY + 52) c = rgb(206, 206, 196);
        if (d >= 44.5f && d < 45.5f && !side) {
          float along = abs(x - CX) <= SL ? x : atan2f(y - CY, x - (x < CX ? CX - SL : CX + SL)) * 45;
          if (((int) (along + 200) / 3) % 2) c = rgb(222, 192, 64);
        }
      }
      bg[y * W + x] = c;
    }
  auto blob = [](int cx, int cy, int rr) {
    for (int j = -rr; j <= rr; j++)
      for (int i = -rr; i <= rr; i++)
        if (i * i + j * j <= rr * rr && cx + i >= 0 && cx + i < W && cy + j >= 0 && cy + j < H)
          bg[(cy + j) * W + cx + i] = (i < 0 && j < 0) ? rgb(58, 108, 50) : rgb(34, 78, 38);
  };
  static const int trees[][3] = {{62, 84, 5}, {74, 92, 4}, {98, 82, 6}, {86, 96, 3}, {150, 70, 5}, {8, 100, 5}, {140, 150, 4}};
  for (auto &t : trees) blob(t[0], t[1], t[2]);
  auto house = [](int x0, int y0, int w, int h, uint16_t roof) {
    for (int y = y0; y < y0 + h; y++)
      for (int x = x0; x < x0 + w; x++) bg[y * W + x] = (y - y0 == h / 2) ? mix(roof, 0, 0.3f) : (y - y0 < h / 2 ? roof : mix(roof, 0, 0.15f));
  };
  house(6, 144, 22, 12, rgb(150, 70, 56));
  house(110, 144, 20, 12, rgb(110, 110, 120));
  house(134, 142, 18, 14, rgb(170, 120, 70));
}

inline float target_density() {
  float h = local_hours();
  if ((h >= 7 && h < 9) || (h >= 16 && h < 18)) return 0.40f;
  if (h >= 6 && h < 20) return 0.24f;
  if (h >= 20 && h < 23) return 0.14f;
  return 0.06f;
}
inline uint16_t car_col() {
  static const uint16_t C[] = {rgb(200, 40, 40), rgb(230, 230, 230), rgb(40, 70, 160), rgb(30, 30, 34), rgb(150, 150, 156),
                               rgb(220, 180, 40), rgb(40, 120, 80), rgb(110, 30, 40)};
  return C[rnd() % 8];
}

inline void insert_car(Lane &ln, int c) {
  if (ln.n >= MAXCAR) return;
  int k = 0;
  if (ln.n) {  // keep the ring order: go in before the first car ahead of c
    int best = 1 << 30;
    for (int i = 0; i < ln.n; i++) {
      int off = (ln.car[i].c - c + ln.L) % ln.L;
      if (off == 0) return;
      if (off < best) best = off, k = i;
    }
  }
  for (int i = ln.n; i > k; i--) ln.car[i] = ln.car[i - 1];
  ln.car[k] = {(int16_t) c, 1, 0, 0, car_col()};
  ln.n++;
}

inline void init() {
  if (!bg) make_bg();
  float rr[2] = {48.5f, 41.5f};
  for (int l = 0; l < 2; l++) {
    Lane &ln = lane[l];
    ln.r = rr[l], ln.dir = l ? -1 : 1, ln.P = 4 * SL + 2 * 3.14159265f * ln.r, ln.L = (int) (ln.P / CELL), ln.n = 0;
    int want = (int) (target_density() * ln.L);
    for (int i = 0; i < want; i++) insert_car(ln, (int) (i * (float) ln.L / want));
  }
  sub = 0;
}

inline void tap(int x, int y) {
  float bd = 14 * 14;
  Car *best = nullptr;
  for (auto &ln : lane)
    for (int i = 0; i < ln.n; i++) {
      float cx, cy, tx, ty;
      at(ln, ln.car[i].c * (ln.P / ln.L), cx, cy, tx, ty);
      float d = (cx - x) * (cx - x) + (cy - y) * (cy - y);
      if (d < bd) bd = d, best = &ln.car[i];
    }
  if (best) best->hold = 6;
}

inline void nasch(Lane &ln) {
  int nv[MAXCAR];
  for (int i = 0; i < ln.n; i++) {
    Car &c = ln.car[i];
    int gap = ln.n == 1 ? ln.L - 1 : (ln.car[(i + 1) % ln.n].c - c.c - 1 + ln.L) % ln.L;
    int v = std::min(std::min(c.v + 1, VMAX), gap);
    if (v > 0 && rnd() % 100 < 18) v--;  // the random slowdown that starts the jams
    if (c.hold > 0) v = 0, c.hold--;
    nv[i] = v;
  }
  for (int i = 0; i < ln.n; i++) {
    Car &c = ln.car[i];
    c.brake = nv[i] < c.v ? 3 : std::max(0, c.brake - 1);
    c.v = nv[i];
    c.c = (c.c + c.v) % ln.L;
  }
  if (++nsteps % 10) return;
  int want = (int) (target_density() * ln.L), rc = ramp_cell(ln);
  if (ln.n < want) {
    bool clear = true;
    for (int i = 0; i < ln.n; i++) {
      int off = (ln.car[i].c - rc + ln.L) % ln.L;
      if (off <= 2 || off >= ln.L - 2) clear = false;
    }
    if (clear) insert_car(ln, rc);
  } else if (ln.n > want) {
    for (int i = 0; i < ln.n; i++)
      if ((ln.car[i].c - rc + ln.L) % ln.L < 4) {  // takes the exit
        for (int k = i; k < ln.n - 1; k++) ln.car[k] = ln.car[k + 1];
        ln.n--;
        break;
      }
  }
}

inline void step() {
  if (++sub >= STEP) {
    sub = 0;
    nasch(lane[0]), nasch(lane[1]);
  }
}

inline void draw() {
  memcpy(px, bg, W * H * 2);
  bool dark = night();
  float f = sub / (float) STEP;
  for (auto &ln : lane) {
    float sp = ln.P / ln.L;
    for (int i = 0; i < ln.n; i++) {
      Car &c = ln.car[i];
      float x, y, tx, ty;
      at(ln, (c.c - c.v + c.v * f) * sp, x, y, tx, ty);
      float nx = -ty, ny = tx;
      bool braking = c.brake > 0 || c.v == 0;
      uint16_t body = dark ? mix(c.col, 0, 0.45f) : c.col;
      for (int l = -2; l <= 1; l++)
        for (int w = 0; w < 2; w++) {
          float ll = l + 0.5f, ww = w - 0.5f;
          uint16_t col = body;
          if (l == 0) col = dark ? rgb(40, 50, 60) : rgb(120, 150, 170);
          if (l == -2) col = braking ? rgb(255, 40, 30) : mix(body, rgb(90, 20, 20), 0.5f);
          if (l == 1 && dark) col = rgb(255, 240, 190);
          put((int) floorf(x + tx * ll + nx * ww + 0.5f), (int) floorf(y + ty * ll + ny * ww + 0.5f), col);
        }
      if (dark) {
        for (int k = 3; k <= 6; k++) add_light((int) (x + tx * k + 0.5f), (int) (y + ty * k + 0.5f), 70 - k * 9, 66 - k * 9, 40 - k * 6);
        if (braking) add_light((int) (x - tx * 3 + 0.5f), (int) (y - ty * 3 + 0.5f), 90, 0, 0);
      }
    }
  }
}
}  // namespace traffic

// =====================================================================================

}  // namespace diorama

// Newer scenes, one header each (they reopen namespace diorama and use the helpers above).
// If a build stops with "literal target out of range": GCC split a small helper or lambda out of the named function and
// put its constants beside the helper, over 256 KB away. Mark that helper __attribute__((always_inline)).
#include "dio_penguin.h"
#include "dio_intersection.h"
#include "dio_spider.h"
#include "dio_leafcutter.h"
#include "dio_sandpile.h"
#include "dio_beaver.h"
#include "dio_bacteria.h"
#include "dio_ski.h"
#include "dio_tug.h"
#include "dio_porch.h"
#include "dio_cloud.h"
#include "dio_snail.h"
#include "dio_balloon.h"
#include "dio_dandelion.h"
#include "dio_fireworks.h"
#include "dio_marsh.h"
#include "dio_bakery.h"
#include "dio_airport.h"
#include "dio_construction.h"
#include "dio_diner.h"
#include "dio_nightsky.h"
#include "dio_paperplanes.h"
#include "dio_glassblowing.h"
#include "dio_snowman.h"

namespace diorama {

static const char *NAMES[] = {"AQUARIUM", "ANT FARM", "MEADOW",       "TIDEPOOL", "BEEHIVE",     "STARLINGS", "SHEEPDOG",
                              "TRAFFIC",  "PENGUINS", "INTERSECTION", "SPIDER",   "LEAFCUTTERS", "SANDPILE",
                              "BEAVER DAM", "BACTERIA", "SKI SLOPE", "TUGBOATS", "PORCH LIGHT", "CLOUD CHAMBER", "SNAIL WALL", "BALLOONS", "DANDELIONS", "FIREWORKS", "SALT MARSH", "BAKERY", "AIRPORT", "CONSTRUCTION", "DINER", "NIGHT SKY", "PAPER PLANES", "GLASSBLOWING", "SNOWMAN"};
static const int NSCENES = 32;

inline void draw_title() {
  const char *t = NAMES[mode];
  int n = strlen(t), w = n * 6 - 1, x0 = (W - w) / 2, y0 = 6;
  for (int y = y0 - 3; y < y0 + 10; y++)
    for (int x = x0 - 4; x < x0 + w + 4; x++)
      if (x >= 0 && x < W) px[y * W + x] = ((px[y * W + x] >> 2) & 0x39E7);  // darken behind the text
  text(x0, y0, t, rgb(255, 255, 255));
}

// Clock band: swipe up shows the time, date, sun and (on the tide pool) the next tide over the
// bottom of the scene; swipe down hides it. The lettering is rebuilt only when its text changes.
inline bool clock_on = false;
static const int BAND_MAX = 60;
inline uint16_t *band_ink = nullptr;  // lettering, 0 = clear (in PSRAM)
inline uint16_t *band_under = nullptr;
inline char band_key[96] = "";
inline int band_h = 0;

inline void ink_text(int x0, int y0, const char *t, uint16_t c, int s) {
  for (int i = 0; t[i]; i++) {
    const uint8_t *g = glyph(t[i]);
    for (int r = 0; r < 7; r++)
      for (int k = 0; k < 5; k++)
        if (g[r] & (16 >> k))
          for (int j = 0; j < s; j++)
            for (int q = 0; q < s; q++) {
              int x = x0 + (i * 6 + k) * s + q, y = y0 + r * s + j;
              if (x >= 0 && x < W && y >= 0 && y < band_h) band_ink[y * W + x] = c;
            }
  }
}
inline int text_w(const char *t, int s) { return ((int) strlen(t) * 6 - 1) * s; }
inline void clock_hm(int mins, char *out, int n) {  // 12-hour "6:48"
  int m = (mins % 1440 + 1440) % 1440, hh = (m / 60) % 12;
  snprintf(out, n, "%d:%02d", hh ? hh : 12, m % 60);
}

inline void draw_clock() {
  char l1[12], l2[20], l3[24], l4[24] = "";
  if (clock_ok()) {
    double loc = utc_now() + tz_min * 60.0;
    long days = (long) floor(loc / 86400.0);
    clock_hm((int) ((loc - days * 86400.0) / 60.0), l1, sizeof l1);
    long z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;  // civil date from days
    long doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int d = (int) (doy - (153 * mp + 2) / 5 + 1), mo = (int) (mp < 10 ? mp + 3 : mp - 9);
    static const char *DOW[] = {"THU", "FRI", "SAT", "SUN", "MON", "TUE", "WED"};
    static const char *MON[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    snprintf(l2, sizeof l2, "%s %s %d", DOW[((days % 7) + 7) % 7], MON[mo - 1], d);
  } else {
    snprintf(l1, sizeof l1, "--:--");
    snprintf(l2, sizeof l2, "NO CLOCK");
  }
  float rise, set;
  sun_times(rise, set);
  char a[8], b[8];
  clock_hm((int) (rise * 60 + 0.5f), a, sizeof a), clock_hm((int) (set * 60 + 0.5f), b, sizeof b);
  snprintf(l3, sizeof l3, "SUN %s / %s", a, b);
  if (mode == 3 && tidepool::have_next && clock_ok()) {
    char t[8];
    clock_hm((int) (fmod((tidepool::next_t + tz_min * 60.0) / 60.0, 1440.0)), t, sizeof t);
    snprintf(l4, sizeof l4, "%s TIDE %s", tidepool::next_high ? "HIGH" : "LOW", t);
  }
  char key[96];
  snprintf(key, sizeof key, "%s|%s|%s|%s", l1, l2, l3, l4);
  if (strcmp(key, band_key)) {
    strcpy(band_key, key);
    band_h = l4[0] ? 58 : 48;
    memset(band_ink, 0, W * BAND_MAX * 2);
    ink_text((W - text_w(l1, 3)) / 2, 3, l1, rgb(250, 250, 244), 3);
    ink_text((W - text_w(l2, 1)) / 2, 28, l2, rgb(200, 206, 214), 1);
    ink_text((W - text_w(l3, 1)) / 2, 38, l3, rgb(244, 214, 150), 1);
    if (l4[0]) ink_text((W - text_w(l4, 1)) / 2, 48, l4, rgb(150, 206, 230), 1);
  }
  uint16_t *row = px + (H - band_h) * W;
  memcpy(band_under, row, W * band_h * 2);
  for (int i = 0; i < W * band_h; i++)  // three-eighths brightness, then the lettering
    row[i] = band_ink[i] ? band_ink[i] : (uint16_t) (((row[i] >> 2) & 0x39E7) + ((row[i] >> 3) & 0x18E3));
}
inline void restore_clock() { memcpy(px + (H - band_h) * W, band_under, W * band_h * 2); }

inline void start(int m) {
  mode = ((m % NSCENES) + NSCENES) % NSCENES;
  if (mode == 0) aqua::init();
  if (mode == 1) ants::init();
  if (mode == 2) meadow::init();
  if (mode == 3) tidepool::init();
  if (mode == 4) hive::init();
  if (mode == 5) flock::init();
  if (mode == 6) sheep::init();
  if (mode == 7) traffic::init();
  if (mode == 8) penguin::init();
  if (mode == 9) cross::init();
  if (mode == 10) spider::init();
  if (mode == 11) leafcut::init();
  if (mode == 12) sand::init();
  if (mode == 13) beaver::init();
  if (mode == 14) bact::init();
  if (mode == 15) ski::init();
  if (mode == 16) tug::init();
  if (mode == 17) porch::init();
  if (mode == 18) cloud::init();
  if (mode == 19) snail::init();
  if (mode == 20) balloon::init();
  if (mode == 21) dandy::init();
  if (mode == 22) fw::init();
  if (mode == 23) marsh::init();
  if (mode == 24) bakery::init();
  if (mode == 25) apron::init();
  if (mode == 26) site::init();
  if (mode == 27) diner::init();
  if (mode == 28) nightsky::init();
  if (mode == 29) planes::init();
  if (mode == 30) glass::init();
  if (mode == 31) snowman::init();
  band_key[0] = 0;
  title_until = esphome::millis() + 2500;
}

// Scene picker: hold a finger still for 0.7 s to open it. Pages of fourteen scenes in two
// columns, each with a colour stripe, the current one outlined. Tap a scene to go to it (it then
// stays, like a swipe); tap CLOSE or swipe down to go back unchanged; swipe sideways or tap the
// page cell to turn the page. Drawn once into the frame buffer; the scene is paused underneath
// and its pixels are kept aside, so nothing is lost when it closes.
static const uint8_t SWATCH[NSCENES][3] = {
    {40, 120, 180}, {150, 105, 60}, {200, 220, 90},  {70, 140, 130}, {230, 170, 40},  {160, 130, 180}, {110, 160, 70},
    {120, 120, 130}, {210, 225, 240}, {210, 70, 55},  {190, 190, 200}, {90, 170, 60},  {225, 195, 130}, {120, 90, 55},
    {180, 120, 190}, {240, 245, 250}, {200, 80, 50},  {250, 220, 140}, {110, 150, 175}, {150, 140, 120}, {235, 115, 80},
    {245, 215, 50},  {210, 90, 190}, {160, 170, 95},  {205, 145, 80}, {140, 160, 185}, {245, 185, 30},  {80, 180, 175},
    {40, 50, 110}, {150, 200, 240}, {255, 140, 40}, {250, 250, 255}};
static const int NPAGES = (NSCENES + 13) / 14;
inline bool picker_on = false, picker_dirty = false;
inline int picker_page = 0;
inline uint32_t down_ms = 0;
inline uint16_t *picker_keep = nullptr;  // the scene's pixels while the picker covers them (PSRAM)

inline void label(int x0, int y0, const char *t, uint16_t c) {  // text() with a narrow space
  int x = x0;
  for (int i = 0; t[i]; i++) {
    if (t[i] == ' ') {
      x += 2;
      continue;
    }
    const uint8_t *g = glyph(t[i]);
    for (int r = 0; r < 7; r++)
      for (int k = 0; k < 5; k++)
        if (g[r] & (16 >> k)) put(x + k, y0 + r, c);
    x += 6;
  }
}
inline void fill(int x0, int y0, int w, int h, uint16_t c) {
  for (int y = y0; y < y0 + h; y++)
    for (int x = x0; x < x0 + w; x++) put(x, y, c);
}
inline void draw_picker() {
  fill(0, 0, W, H, rgb(16, 18, 22));
  for (int r = 0; r < 8; r++)
    for (int c = 0; c < 2; c++) {
      int x = c * 80 + 1, y = r * 20 + 1, i = picker_page * 14 + r * 2 + c;
      bool cur = r < 7 && i == mode;
      fill(x, y, 78, 18, cur ? rgb(62, 68, 80) : rgb(32, 35, 41));
      if (cur) {
        fill(x, y, 78, 1, rgb(235, 235, 225)), fill(x, y + 17, 78, 1, rgb(235, 235, 225));
        fill(x, y, 1, 18, rgb(235, 235, 225)), fill(x + 77, y, 1, 18, rgb(235, 235, 225));
      }
      if (r < 7 && i >= NSCENES) {
        fill(x, y, 78, 18, rgb(16, 18, 22));
      } else if (r < 7) {
        fill(x + 1, y + 1, 2, 16, rgb(SWATCH[i][0], SWATCH[i][1], SWATCH[i][2]));
        label(x + 4, y + 6, NAMES[i], rgb(230, 230, 224));
      } else {
        char pg[12];
        snprintf(pg, sizeof pg, "PAGE %d", (picker_page + 1) % NPAGES + 1);
        const char *t = c == 0 ? "CLOSE" : pg;
        label(x + 4, y + 6, t, rgb(170, 176, 188));
      }
    }
}
inline void picker_open() {
  if (!picker_keep) picker_keep = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  if (!picker_keep) return;  // no room: just don't open
  memcpy(picker_keep, px, W * H * 2);
  picker_page = mode / 14, picker_on = picker_dirty = true;
  title_until = 0;
}
inline void picker_close(int pick) {
  memcpy(px, picker_keep, W * H * 2);
  picker_on = false;
  if (pick >= 0 && pick != mode) start(pick);
}
inline void picker_touch(int dx, int dy, int x, int y) {  // x, y in 160-space
  if (abs(dx) > 90 && abs(dx) > abs(dy)) {
    picker_page = (picker_page + (dx < 0 ? 1 : NPAGES - 1)) % NPAGES, picker_dirty = true;
  } else if (dy > 90 && dy > abs(dx)) {
    picker_close(-1);
  } else if (abs(dx) < 45 && abs(dy) < 45) {
    int r = y / 20, c = x / 80;
    if (r < 7) {
      if (picker_page * 14 + r * 2 + c < NSCENES) picker_close(picker_page * 14 + r * 2 + c);
    } else if (c == 0) picker_close(-1);
    else picker_page = (picker_page + 1) % NPAGES, picker_dirty = true;
  }
}

// Touch: a short touch is a tap, a sideways drag of 90+ pixels changes the scene,
// an upward drag shows the clock band and a downward one hides it. A still hold opens the scene picker.
inline int down_x = -1, down_y = -1, last_x = 0, last_y = 0;
inline void touch_down(int x, int y) { down_x = last_x = x, down_y = last_y = y, down_ms = esphome::millis(); }
inline void touch_move(int x, int y) { last_x = x, last_y = y; }
inline void touch_up() {
  if (down_x < 0) return;
  int dx = last_x - down_x, dy = last_y - down_y;
  if (picker_on) {
    picker_touch(dx, dy, down_x / SCALE, down_y / SCALE);
    down_x = -1;
    return;
  }
  if (abs(dx) > 90 && abs(dx) > abs(dy)) {
    start(dx < 0 ? mode + 1 : mode - 1);
  } else if (abs(dy) > 90 && abs(dy) > abs(dx)) {
    clock_on = dy < 0;
  } else if (abs(dx) < 45 && abs(dy) < 45) {
    int x = down_x / SCALE, y = down_y / SCALE;
    if (mode == 0) aqua::tap(x, y);
    if (mode == 1) ants::tap(x, y);
    if (mode == 2) meadow::tap(x, y);
    if (mode == 3) tidepool::tap(x, y);
    if (mode == 4) hive::tap(x, y);
    if (mode == 5) flock::tap(x, y);
    if (mode == 6) sheep::tap(x, y);
    if (mode == 7) traffic::tap(x, y);
    if (mode == 8) penguin::tap(x, y);
    if (mode == 9) cross::tap(x, y);
    if (mode == 10) spider::tap(x, y);
    if (mode == 11) leafcut::tap(x, y);
    if (mode == 12) sand::tap(x, y);
    if (mode == 13) beaver::tap(x, y);
    if (mode == 14) bact::tap(x, y);
    if (mode == 15) ski::tap(x, y);
    if (mode == 16) tug::tap(x, y);
    if (mode == 17) porch::tap(x, y);
    if (mode == 18) cloud::tap(x, y);
    if (mode == 19) snail::tap(x, y);
    if (mode == 20) balloon::tap(x, y);
    if (mode == 21) dandy::tap(x, y);
    if (mode == 22) fw::tap(x, y);
    if (mode == 23) marsh::tap(x, y);
    if (mode == 24) bakery::tap(x, y);
    if (mode == 25) apron::tap(x, y);
    if (mode == 26) site::tap(x, y);
    if (mode == 27) diner::tap(x, y);
    if (mode == 28) nightsky::tap(x, y);
    if (mode == 29) planes::tap(x, y);
    if (mode == 30) glass::tap(x, y);
    if (mode == 31) snowman::tap(x, y);
  }
  down_x = -1;
}

inline void build(esphome::display::Display *display, int first) {
  panel = display;
  px = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  prev = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  memset(prev, 0xA5, W * H * 2);  // forces a full first frame
  band_ink = (uint16_t *) heap_caps_malloc(W * BAND_MAX * 2, MALLOC_CAP_SPIRAM);
  band_under = (uint16_t *) heap_caps_malloc(W * BAND_MAX * 2, MALLOC_CAP_SPIRAM);
  rng_state ^= esphome::millis() * 2654435761u;
  start(first >= 0 && first < NSCENES ? first : 0);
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
  if (down_x >= 0 && !picker_on && esphome::millis() - down_ms >= 700 && abs(last_x - down_x) < 30 &&
      abs(last_y - down_y) < 30) {
    picker_open();
    down_x = -1;  // this touch is used up; its release does nothing
  }
  if (picker_on) {
    if (picker_dirty) draw_picker(), present(), picker_dirty = false;
    return mode;
  }
  frame_no++;
  if (mode == 0) aqua::step(), aqua::draw();
  if (mode == 1) {
    for (int i = 0; i < 2; i++) ants::step();
    ants::draw();
  }
  if (mode == 2) meadow::step(), meadow::draw();
  if (mode == 3) tidepool::step(), tidepool::draw();
  if (mode == 4) hive::step(), hive::draw();
  if (mode == 5) flock::step(), flock::draw();
  if (mode == 6) sheep::step(), sheep::draw();
  if (mode == 7) traffic::step(), traffic::draw();
  if (mode == 8) penguin::step(), penguin::draw();
  if (mode == 9) cross::step(), cross::draw();
  if (mode == 10) spider::step(), spider::draw();
  if (mode == 11) leafcut::step(), leafcut::draw();
  if (mode == 12) sand::step(), sand::draw();
  if (mode == 13) beaver::step(), beaver::draw();
  if (mode == 14) bact::step(), bact::draw();
  if (mode == 15) ski::step(), ski::draw();
  if (mode == 16) tug::step(), tug::draw();
  if (mode == 17) porch::step(), porch::draw();
  if (mode == 18) cloud::step(), cloud::draw();
  if (mode == 19) snail::step(), snail::draw();
  if (mode == 20) balloon::step(), balloon::draw();
  if (mode == 21) dandy::step(), dandy::draw();
  if (mode == 22) fw::step(), fw::draw();
  if (mode == 23) marsh::step(), marsh::draw();
  if (mode == 24) bakery::step(), bakery::draw();
  if (mode == 25) apron::step(), apron::draw();
  if (mode == 26) site::step(), site::draw();
  if (mode == 27) diner::step(), diner::draw();
  if (mode == 28) nightsky::step(), nightsky::draw();
  if (mode == 29) planes::step(), planes::draw();
  if (mode == 30) glass::step(), glass::draw();
  if (mode == 31) snowman::step(), snowman::draw();
  if (title_until) {
    if (esphome::millis() < title_until) draw_title();
    else title_until = 0;
  }
  bool band = clock_on;  // laid over the finished frame and lifted off after sending, so scenes
  if (band) draw_clock();  // that keep their own pixels between frames never see it
  present();
  if (band) restore_clock();
  return mode;
}

}  // namespace diorama
