// Slime Mold: Physarum growing between real cities, then set beside the real railways, all worked out on the screen's own
// chip. After "Rules for Biologically Inspired Adaptive Network Design" (Tero and others, Science, 2010), in which a slime
// mold fed at the places of the cities round Tokyo made a network much like the railways there.
//
// The model is Jones's (2010): thousands of agents each smell the trail at three points ahead, turn towards the strongest,
// step and leave some trail, and the trail spreads and fades. Left alone that settles into a few fat loops or runs wild, so
// there is more: agents are born at food, live for a while and divide where there is room; a strong trail puts them off
// while the slime explores (`sheet`), which makes a sheet with holes, and less so later, which draws it into veins; tendrils
// creep out over open ground (creep); and ground not visited for a while, and food not joined, smell from far away (sniff).
//
// A run: GROW (a sheet spreads over the land and finds the cities), PRUNE (it thins to a network), ROAM (the network comes
// and goes in slow waves), COMPARE (the real lines fade in, and both are measured with the same ruler, see compare), DRY.
//
// Where things live: agents jump about in the trail, so its 131 KB are in internal RAM, with both cores' drawing rows; the
// agents themselves, and all that is read straight through, are in PSRAM. Each step and each picture is cut into pieces that
// the two cores take in turn (together). The map has 240 x 240 cells, two pixels each; the drawing fills in between.
// Maps and lettering: slimemold_data.h and slimemold_font.h, made by companion/tools/slimemold_pack.py.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "slimemold_data.h"
#include "slimemold_font.h"
#include "esphome/core/preferences.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esphome/core/log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
// Compiled -O2 with the inner loops in IRAM, as inktank.h does: flash code runs through a cache the display shares.
#define SLIME_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define SLIME_HOT inline
#endif
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace slimemold {
using namespace px;
static const float TAU = 6.2831853f;

inline void *slow_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}
inline size_t short_of = 0;                 // what was meant for internal RAM and didn't fit
inline void *fast_alloc(size_t n) {         // internal RAM while there is room, keeping a reserve for Wi-Fi and the API
#ifdef ESP_PLATFORM
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 46000) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
      memset(p, 0, n);
      return p;
    }
  }
  short_of += n;
#endif
  return slow_alloc(n);
}

// ---- the trail and the agents ----------------------------------------------------------------------------------------
static const int D = 240;                   // cells across the screen
static const int G = 256, RIM = 8;          // the trail has a rim of 8 cells where nothing grows, so sensors need no limits
static const int CAP = 3600;                // 9 of these must fit in 15 bits
static const int CHUNK = 256, NCHUNK = 88;  // agents live in 88 boxes of up to 256
static const int C = 60, CC = D / C;        // the coarse grid: smells, glow, where it has been
static uint16_t trail[G * G];               // in internal RAM: agents jump about in it
inline uint32_t *agents = nullptr;          // heading (8 bits), y, x (12 bits each, 1/16 cells)
inline uint16_t *people = nullptr;          // how many in each box
inline int16_t *source = nullptr;           // D x D, added to the trail each step: smell on land, -32768 at sea
inline uint8_t *body = nullptr;             // D x D: how thick the slime is, the trail smoothed over time
inline uint8_t *film = nullptr;             // D x D: what it leaves where it has been
inline uint8_t *ground = nullptr;           // D x D: the map's own shade
inline uint8_t *soil = nullptr;             // D x D: the two together, as they are drawn
struct Rules {
  int turn_see, turn, reach;                // sensor angle and turn (256 = a full turn), sensor distance in cells
  int drop, keep;                           // what an agent leaves each step; how much of the trail stays, 65536 = all
  int full;                                 // a trail stronger than this draws less, not more
  float dense;                              // agents for each cell of land, at the most
  int grow_tips, roam_tips;
  int age;                                  // steps an agent lives
  int soft;                                 // `full` in a sheet
  float split;
};
inline Rules rules{32, 32, 4, 200, 58600, 9999, 0.3f, 10, 12, 600, 700, 0.3f};
inline int32_t *see = nullptr, *go = nullptr;  // by heading: steps as one number, y << 12 + x
inline void build_moves() {
  for (int h = 0; h < 256; h++) {
    const float c = cosf(TAU * h / 256), s = sinf(TAU * h / 256);
    see[h] = (int) lroundf(s * rules.reach * 16) * 4096 + (int) lroundf(c * rules.reach * 16);
    go[h] = (int) lroundf(s * 16) * 4096 + (int) lroundf(c * 16);
  }
}
struct Life {                               // who divides and who dies, set once a step
  uint32_t death = 0;                       // chance of dying when looked at, 2^16 = always
  int crowd = 1800;                         // trail over which half of them die: this keeps veins slim
  uint32_t split = 0;                       // chance of dividing when looked at, where the trail is under `roomy`
  int roomy = 900;
};
inline Life life;
__attribute__((always_inline)) inline uint16_t *cell_at(uint32_t pos) {
  return trail + (((pos >> 16 & 255) << 8) + (pos >> 4 & 255));
}
// Every agent smells ahead at three points, turns towards the strongest, steps, and leaves some trail (Jones 2010). One
// in 32 is also looked at by `life` each step.
SLIME_HOT int walk(uint32_t *a, int n, uint32_t &seed) {
  uint32_t rn = seed;
  const int look = rules.turn_see, turn = rules.turn, drop = rules.drop, full = rules.full;
  const int32_t *const se = see, *const mv = go;
  for (int i = 0; i < n; i++) {
    const uint32_t w = a[i], pos = w & 0xFFFFFF;
    uint32_t h = w >> 24;
    int l = *cell_at(pos + se[(h - look) & 255]), f = *cell_at(pos + se[h]), r = *cell_at(pos + se[(h + look) & 255]);
    if (l > full) l = 2 * full - l;
    if (f > full) f = 2 * full - f;
    if (r > full) r = 2 * full - r;
    rn ^= rn << 13, rn ^= rn >> 17, rn ^= rn << 5;
    if (f < l || f < r) {
      if (f < l && f < r) h += rn & 1 ? turn : -turn;
      else h += l > r ? -turn : turn;
    }
    else if (f < 120 && (rn & 0x300) == 0) h += 128;  // nothing ahead: back, so loose ends draw in
    h += (rn >> 1 & 7) - (rn >> 4 & 7);
    h &= 255;
    const uint32_t to = (pos + mv[h]) & 0xFFFFFF;
    uint16_t *t = cell_at(to);
    int v = *t;
    if (v == 0) {                           // sea, a wall or the edge
      a[i] = (rn >> 8 & 0xFF) << 24 | pos;
      continue;
    }
    v += drop;
    *t = (uint16_t) (v > CAP ? CAP : v);
    a[i] = h << 24 | to;
    if (rn >> 27) continue;
    const uint32_t chance = rn >> 7 & 0xFFFF;
    if (chance < (v > life.crowd ? 32768 : life.death)) a[i--] = a[--n];
    else if (65535 - chance < life.split && v < life.roomy && n < CHUNK) a[n++] = (h + 128 & 255) << 24 | to;
  }
  seed = rn;
  return n;
}

// The trail spreads to its neighbours and fades, in place, a few rows at a time. The rows at the edge of each piece are
// saved first, so that pieces can be done in any order and on both cores.
static const int PIECE = 30, NPIECE = D / PIECE;
inline uint16_t *edges = nullptr;           // [piece][first, last][G]
struct Rows {
  uint16_t a[G], b[G];
  int32_t sum[G];
};
inline Rows *rows[2] = {};
SLIME_HOT void spread(int piece, Rows *k) {
  const int y0 = piece * PIECE, y1 = y0 + PIECE;
  uint16_t *before = k->a, *now = k->b;
  memcpy(before, piece ? edges + (piece * 2 - 1) * G : trail, G * 2);
  const int keep = rules.keep / 9;
  for (int y = y0; y < y1; y++) {
    uint16_t *row = trail + (y + RIM) * G;
    memcpy(now, row, G * 2);
    const uint16_t *next = y + 1 < y1 ? row + G : piece + 1 < NPIECE ? edges + (piece * 2 + 2) * G : trail;
    int32_t *sum = k->sum;
    for (int x = RIM - 1; x <= RIM + D; x++) sum[x] = before[x] + now[x] + next[x];
    const int16_t *add = source + y * D;
    int l = sum[RIM - 1], m = sum[RIM];
    for (int x = 0; x < D; x++) {
      const int r = sum[x + RIM + 1];
      const int v = ((l + m + r) * keep >> 16) + add[x];
      row[x + RIM] = (uint16_t) (v < 0 ? 0 : v);
      l = m, m = r;
    }
    std::swap(before, now);
  }
}

// ---- the plate ---------------------------------------------------------------------------------------------------------
enum Phase : uint8_t { GROW, PRUNE, ROAM, COMPARE, DRY };
struct Opt {
  uint8_t where = 0, look = 0, tour = 1, metric = 0;
};
inline Opt opt;                             // what was chosen in the menu, kept across restarts
static const uint32_t COMPARE_STEPS = 1900;
struct Food {
  float x, y;                               // cells
  uint8_t size;                             // 0..3
  bool found, joined;
  float left;                               // loose food is eaten: how much is still there, 1 = all
  float beat;                               // its own slow rhythm, 0..1
};
struct Tip {                                // the end of a tendril, see creep()
  float x, y, dir, bend, speed;
  int16_t age, last;                        // steps; last = 0: not in use
};
static const int MAXTIP = 48;
inline Tip tips[MAXTIP];
inline int ntips = 0, want_tips = 0;
static const int MAXFOOD = 64;
inline Food food[MAXFOOD];                  // the cities first, then loose food
inline int nfood = 0, ncity = 0;
inline int where = 0;                       // which map; NMAPS = the open plate
inline Phase phase = GROW;
inline uint32_t steps = 0, phase_at = 0;    // steps of this run, and when the phase began
inline uint32_t run_no = 0;                 // counts the runs, so the lettering knows of a new map
inline float wave = 0;                      // where the network is in its slow coming and going, in turns
inline int land = 0;                        // cells it can grow on
inline int npeople = 0, target = 0;
inline float *scent = nullptr, *scent2 = nullptr;  // C x C
inline uint8_t *fresh = nullptr, *openc = nullptr, *mass = nullptr, *glow = nullptr;
inline uint32_t seeds[2] = {0x1234567, 0x89ABCDE};

inline bool open_plate() { return where >= NMAPS; }
inline int next_map(int by) { return (where + by + NMAPS + 1) % (NMAPS + 1); }
inline const char *map_name(int i) { return i < NMAPS ? MAPS[i].name : "OPEN PLATE"; }
inline int want_map = -1;                   // the map to change to, when the picture has gone dark
inline void unpack_grid(const uint8_t *in, uint8_t *out) {
  for (int i = 0; i < D * D;) {
    const int v = *in >> 4, n = (*in & 15) + 1;
    in++;
    for (int k = 0; k < n && i < D * D; k++) out[i++] = (uint8_t) v;
  }
}
inline bool is_land(int x, int y) { return (unsigned) x < (unsigned) D && (unsigned) y < (unsigned) D && source[y * D + x] > -32768; }

inline void settle(float x, float y, int n, float r) {  // a drop of slime
  for (int i = 0; i < n; i++) {
    const float a = frange(0, TAU), q = r * sqrtf(frand());
    const int cx = (int) ((x + cosf(a) * q + RIM) * 16), cy = (int) ((y + sinf(a) * q + RIM) * 16);
    if (!is_land((cx >> 4) - RIM, (cy >> 4) - RIM)) continue;
    for (int t = 0; t < 8; t++) {
      const int b = rnd() % NCHUNK;
      if (people[b] >= CHUNK) continue;
      agents[b * CHUNK + people[b]++] = (rnd() & 255) << 24 | (uint32_t) cy << 12 | (uint32_t) cx;
      break;
    }
  }
}
inline void enter(Phase p) { phase = p, phase_at = steps; }
static const int PLATE_FOOD = 9;            // on the open plate
inline bool add_food(float x, float y, int size) {
  if (nfood >= MAXFOOD || !is_land((int) x, (int) y)) return false;
  food[nfood++] = {x, y, (uint8_t) size, false, false, 1, frand()};
  return true;
}
inline void scatter_food() {                // where there is no slime, and far from other food
  float best = -1, bx = 0, by = 0;
  for (int k = 0; k < 12; k++) {
    const float x = frange(12, D - 12), y = frange(12, D - 12);
    float d = 60;
    for (int i = 0; i < nfood; i++) d = std::min(d, hypotf(food[i].x - x, food[i].y - y));
    d *= mass[(int) y / CC * C + (int) x / CC] > 12 ? 0.4f : 1;
    if (d > best) best = d, bx = x, by = y;
  }
  if (add_food(bx, by, irange(0, 2))) food[nfood - 1].left = frange(0.35f, 1);  // so that they don't all run out at once
}

inline void start_run() {
  memset(people, 0, NCHUNK * 2);
  memset(trail, 0, sizeof trail);
  memset(body, 0, D * D), memset(film, 0, D * D);
  memset(mass, 0, C * C), memset(glow, 0, C * C);
  nfood = 0, land = 0;
  uint8_t *grow = body, *rest = film;       // borrowed for a moment
  if (open_plate()) memset(grow, 15, D * D);
  else unpack_grid(MAPS[where].grow, grow), unpack_grid(MAPS[where].rest, rest);
  // distance from the coast, for the agar's rim: two sweeps
  uint8_t *far = ground;
  for (int i = 0; i < D * D; i++) {
    const bool on = grow[i] >= 8;
    source[i] = on ? 1 : -32768;
    far[i] = on ? 60 : 0;
    land += on;
  }
  for (int s = 0; s < 2; s++)
    for (int k = 0; k < D * D; k++) {
      const int i = s ? D * D - 1 - k : k, x = i % D, y = i / D, e = s ? 1 : -1;
      if (!far[i]) continue;
      const int p = (unsigned) (x + e) < (unsigned) D ? far[i + e] : 60, q = (unsigned) (y + e) < (unsigned) D ? far[i + e * D] : 60;
      far[i] = (uint8_t) std::min<int>(far[i], std::min(p, q) + 1);
    }
  for (int i = 0; i < D * D; i++) {
    const int y = i / D, x = i % D;
    const float edge = expf(-far[i] / 5.0f), on = grow[i] / 15.0f, other = rest[i] / 15.0f;
    const float grain = ((x * 7919 + y * 104729) * 2654435761u >> 24) / 255.0f - 0.5f;
    const float v = on * (78 + 34 * edge + 5 * grain) + (1 - on) * (30 + 18 * other);
    ground[i] = (uint8_t) v;
    if (grow[i] >= 8) trail[(y + RIM) * G + x + RIM] = 1;
  }
  for (int i = 0; i < C * C; i++) {
    int n = 0;
    for (int j = 0; j < 16; j++) n += grow[(i / C * CC + j / 4) * D + i % C * CC + j % 4] >= 8;
    openc[i] = (uint8_t) n, fresh[i] = n ? 255 : 0, scent[i] = 0;
  }
  memset(body, 0, D * D), memset(film, 0, D * D), memcpy(soil, ground, D * D);
  if (open_plate()) {
    for (int i = 0; i < PLATE_FOOD; i++) scatter_food();
  } else {
    const Map &m = MAPS[where];
    for (int i = 0; i < m.cities; i++) food[nfood++] = {m.city[i].x / 20.0f, m.city[i].y / 20.0f, m.city[i].size, false, false, 1, frand()};
  }
  ncity = open_plate() ? 0 : nfood;
  settle(food[0].x, food[0].y, 500, 7);
  steps = 0, wave = 0, run_no++;
  life = Life();
  memset(tips, 0, sizeof tips);
  enter(GROW);
}

// Smells on the coarse grid: food not yet found, and ground not visited for a while, draw the slime from far away. What it
// covers, it stops smelling.
inline void sniff() {
  for (int i = 0; i < nfood; i++)
    if (!food[i].joined) scent[(int) (food[i].y / CC) * C + (int) (food[i].x / CC)] = 1.0f;
  for (int y = 0; y < C; y++)
    for (int x = 0; x < C; x++) {
      const int i = y * C + x;
      if (!openc[i]) continue;
      const float s = scent[i];
      const float a = x && openc[i - 1] ? scent[i - 1] : s, b = x < C - 1 && openc[i + 1] ? scent[i + 1] : s;
      const float c = y && openc[i - C] ? scent[i - C] : s, d = y < C - 1 && openc[i + C] ? scent[i + C] : s;
      float v = (a + b + c + d) * 0.2485f + fresh[i] * (0.0035f / 255);
      const int m = mass[i];
      if (m > 12) v *= m > 60 ? 0.6f : 0.85f;
      scent2[i] = v > 1 ? 1 : v;
      if (m > 20) fresh[i] = (uint8_t) (fresh[i] * 7 / 8);
      else if (fresh[i] < 255 && phase != COMPARE && (rnd() & 15) == 0) fresh[i]++;
    }
  std::swap(scent, scent2);
}
inline void lay_scent(int y0, int y1) {     // onto the fine grid, in whole steps with a pattern in between
  static const uint8_t BAYER[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  for (int y = y0; y < y1; y++) {
    const float gy = std::max(0.0f, std::min(C - 1.001f, (y - 1.5f) / CC));
    const int iy = (int) gy;
    const float f = gy - iy;
    const float *a = scent + iy * C, *b = a + C;
    int16_t *out = source + y * D;
    float l = a[0] * (1 - f) + b[0] * f;
    for (int x = 0; x < C; x++) {
      const float r = a[x] * (1 - f) + b[x] * f;
      for (int k = 0; k < CC; k++)
        if (out[x * CC + k] > -32768)
          out[x * CC + k] = (int16_t) (1 + (((int) ((l + (r - l) * (k + 1) / CC) * 30 * 16) + BAYER[(y & 3) * 4 + k]) >> 4));
      l = r;
    }
  }
}
// Tendrils: a tip creeps out from a vein over open ground, drawn by smells, and leaves agents behind it that keep the new
// thread alive. It ends where it meets another vein, or after a while.

inline bool add_agent(float x, float y, float dir) {
  for (int t = 0; t < 4; t++) {
    const int b = rnd() % NCHUNK;
    if (people[b] >= CHUNK) continue;
    agents[b * CHUNK + people[b]++] = ((int) (dir * (256 / TAU)) & 255) << 24 | (uint32_t) ((y + RIM) * 16) << 12 | (uint32_t) ((x + RIM) * 16);
    return true;
  }
  return false;
}
inline float smell_at(float x, float y) {
  if (x < 0 || y < 0 || x >= D || y >= D || !is_land((int) x, (int) y)) return -1;
  return scent[(int) (y / CC) * C + (int) (x / CC)];
}
inline int trail_at(float x, float y) { return trail[((int) y + RIM) * G + (int) x + RIM]; }
inline void start_tip() {
  Tip best{};
  float top = -1;
  for (int k = 0; k < 10; k++) {            // of ten places, the one facing the most promising ground
    const int b = rnd() % NCHUNK;
    if (!people[b]) continue;
    const uint32_t a = agents[b * CHUNK + rnd() % people[b]];
    const float x = (a & 4095) / 16.0f - RIM, y = (a >> 12 & 4095) / 16.0f - RIM;
    const float dir = (a >> 24) * (TAU / 256) + (rnd() & 1 ? 1 : -1) * frange(0.7f, 1.6f), c = cosf(dir), s = sinf(dir);
    const float near = smell_at(x + c * 7, y + s * 7), far = smell_at(x + c * 14, y + s * 14);
    if (near < 0 || trail_at(x + c * 5, y + s * 5) > 500) continue;
    const float v = near + far + frange(0, 0.02f);
    if (v > top) top = v, best = {x, y, dir, 0, frange(0.35f, 0.7f), 0, (int16_t) irange(60, 260)};
  }
  if (top < 0) return;
  for (Tip &t : tips)
    if (!t.last) {
      t = best;
      return;
    }
}
inline void creep() {
  ntips = 0;
  for (Tip &t : tips) {
    if (!t.last) continue;
    ntips++;
    t.bend = t.bend * 0.94f + frange(-0.022f, 0.022f);
    const float l = smell_at(t.x + cosf(t.dir - 0.6f) * 6, t.y + sinf(t.dir - 0.6f) * 6), r = smell_at(t.x + cosf(t.dir + 0.6f) * 6, t.y + sinf(t.dir + 0.6f) * 6);
    if (l < 0 && r >= 0) t.dir += 0.12f;
    else if (r < 0 && l >= 0) t.dir -= 0.12f;
    else if (l + r > 0) t.dir += std::max(-0.07f, std::min(0.07f, (r - l) / (l + r) * 0.5f));
    bool there = false;
    for (int i = 0; i < nfood; i++) {       // food close by is walked straight up to
      Food &f = food[i];
      const float dx = f.x - t.x, dy = f.y - t.y, d2 = dx * dx + dy * dy;
      if (f.joined || d2 > 150 || t.age < 12) continue;
      if (d2 < 4) {
        f.found = there = true;
        for (int k = 0; k < 10; k++) add_agent(t.x, t.y, frange(0, TAU));
      } else {
        float turn = atan2f(dy, dx) - t.dir;
        turn -= TAU * roundf(turn / TAU);
        t.dir += std::max(-0.15f, std::min(0.15f, turn));
      }
      break;
    }
    if (there) {
      t.last = 0;
      continue;
    }
    t.dir += t.bend;
    const float c = cosf(t.dir), s = sinf(t.dir), x = t.x + c * t.speed, y = t.y + s * t.speed;
    t.age++;
    if (t.age > t.last || smell_at(x, y) < 0 || (t.age * t.speed > 9 && trail_at(x + c * 2.5f, y + s * 2.5f) > 700)) {
      t.last = 0;
      continue;
    }
    t.x = x, t.y = y;
    uint16_t &v = trail[((int) y + RIM) * G + (int) x + RIM];
    v = (uint16_t) std::min(CAP, v + 500);
    if (rnd() % 100 < 45) add_agent(x, y, t.dir + (rnd() & 1 ? 0 : TAU / 2));
    if (phase == GROW && t.age > 20 && rnd() % 100 < 2) {  // it forks
      for (Tip &n : tips)
        if (!n.last) {
          const float side = (rnd() & 1 ? 1 : -1) * frange(0.4f, 0.9f);
          n = t, n.dir += side, n.age = 0, t.dir -= side * 0.4f;
          break;
        }
    }
  }
  if (ntips < want_tips && (rnd() & 3) == 0) start_tip();
}
// Which food hangs together, over the coarse grid: the largest group counts as joined. What isn't smells again, and
// tendrils go looking for it.
inline int joined = 0;
inline void join_up() {
  static uint8_t *const seen = (uint8_t *) slow_alloc(C * C);
  static uint16_t *const todo = (uint16_t *) slow_alloc(C * C * 2);
  memset(seen, 0, C * C);
  uint8_t in[MAXFOOD] = {};
  int n = 0, best = 0, groups = 0;
  joined = 0;
  auto visit = [&](int x, int y) {
    if ((unsigned) x >= (unsigned) C || (unsigned) y >= (unsigned) C || seen[y * C + x] || mass[y * C + x] < 14) return;
    seen[y * C + x] = (uint8_t) groups, todo[n++] = (uint16_t) (y * C + x);
  };
  for (int i = 0; i < nfood; i++) {
    const int fx = (int) food[i].x / CC, fy = (int) food[i].y / CC;
    groups++, n = 0;
    visit(fx, fy);
    for (int at = 0; at < n; at++) {
      const int x = todo[at] % C, y = todo[at] / C;
      for (int v = -1; v <= 1; v++)
        for (int u = -1; u <= 1; u++) visit(x + u, y + v);
    }
    const int group = seen[fy * C + fx];
    if (group && ++in[group - 1] > joined) joined = in[group - 1], best = group;
  }
  for (int i = 0; i < nfood; i++) food[i].joined = best && seen[(int) food[i].y / CC * C + (int) food[i].x / CC] == best;
}
inline float births = 0;                    // new agents each step, all at food
inline void feed() {                        // food that has been found keeps the slime coming back
  static float due = 0;
  for (due += births; due >= 1; due--) {
    if (!nfood) break;
    const Food &f = food[rnd() % nfood];
    if (!f.found) continue;
    const float dir = frange(0, TAU);
    if (is_land((int) (f.x + cosf(dir)), (int) (f.y + sinf(dir)))) add_agent(f.x + cosf(dir), f.y + sinf(dir), dir);
  }
  for (int i = 0; i < nfood; i++) {
    Food &f = food[i];
    const int cx = (int) f.x, cy = (int) f.y;
    if (!f.found) {
      for (int k = 0; k < 9; k++) {         // there, or right beside it
        const int x = cx + (k % 3 - 1) * 2, y = cy + (k / 3 - 1) * 2;
        if ((unsigned) x < (unsigned) D && (unsigned) y < (unsigned) D && body[y * D + x] > 50) f.found = true;
      }
      continue;
    }
    if (phase == DRY) continue;
    if (i >= ncity && (f.left -= 1 / 4200.0f) <= 0) {
      f = food[--nfood], i--;
      continue;
    }
    const float beat = 0.6f + 0.4f * sinf(TAU * (steps / 2400.0f + f.beat));
    const int add = (int) ((400 + 160 * f.size) * beat * std::min(1.0f, f.left * 3));
    for (int y = cy - 1; y <= cy + 1; y++)
      for (int x = cx - 1; x <= cx + 1; x++) {
        if (!is_land(x, y)) continue;
        uint16_t &t = trail[(y + RIM) * G + x + RIM];
        t = (uint16_t) std::min(CAP, t + add);
      }
  }
  if (open_plate() && nfood < PLATE_FOOD && phase != DRY && rnd() % 120 == 0) scatter_food();
}
inline float sheet = 1;
inline void govern() {
  npeople = 0;
  for (int i = 0; i < NCHUNK; i++) npeople += people[i];
  const float most = std::min<float>(NCHUNK * CHUNK * 0.9f, std::max(1500.0f, land * rules.dense)), least = most * 0.45f;
  const uint32_t t = steps - phase_at;
  const float sway = sinf(TAU * wave - 2.6f);
  int found = 0;
  for (int i = 0; i < nfood; i++) found += food[i].found;
  switch (phase) {
    case GROW:
      target = (int) most, want_tips = rules.grow_tips;
      if ((found >= nfood * 9 / 10 && t > 1500) || t > 4500) enter(PRUNE);
      break;
    case PRUNE:
      target = (int) (most + (least - most) * std::min(1.0f, t / 2400.0f)), want_tips = rules.roam_tips / 2 + (nfood - joined) / 2;
      if (t > 3600) enter(ROAM);
      break;
    case ROAM:
      wave += 8 / 3600.0f;
    case COMPARE: {                         // the rhythm rests, so that the network stays as it is measured
      target = (int) (least * (1.35f + 0.35f * sway)), want_tips = rules.roam_tips + (nfood - joined) / 2;
      if (phase == ROAM) {
        // Measured on the way from thick to thin, once most places hang together.
        const float at = wave - floorf(wave);
        if (open_plate() ? opt.tour && t > 9000 : t > 1500 && at > 0.84f && (joined * 20 >= nfood * 17 || at > 0.97f)) enter(open_plate() ? DRY : COMPARE);
      } else if (t > COMPARE_STEPS) {
        enter(opt.tour ? DRY : ROAM);
      }
      break;
    }
    case DRY:
      target = 0, want_tips = 0;
      if (t > 300 && want_map < 0) want_map = next_map(1);
  }
  const float off = (npeople - target) / (float) std::max(1, target);
  // A spreading sheet while it explores, in which a strong trail puts others off; then that fades and it draws together
  // into veins.
  const float to = phase == GROW ? 1 : phase == PRUNE ? 1 - t * (0.5f / 3600) : 0.58f + 0.14f * sway;
  sheet += (std::max(0.0f, to) - sheet) * 0.1f;
  rules.full = sheet < 0.02f ? 9999 : (int) (rules.soft / sheet);
  life.split = (uint32_t) (65535 * rules.split * sheet * std::max(0.0f, std::min(1.0f, -off * 5)));
  // each lives some `age` steps, and as many are born
  births = target / (float) rules.age * std::max(0.0f, std::min(4.0f, 1 - off * 6));
  life.death = (uint32_t) (65536 * 32 / (phase == DRY ? 70 : rules.age) * std::max(1.0f, std::min(4.0f, 1 + off * 4)));
}

// ---- the picture -------------------------------------------------------------------------------------------------------
// For every cell: how bright the slime is, its glow, and the ground. Each is looked up in its own colours and the three
// are added; the slime's share dims the other two, so the sum never spills over. The pixels in between are averages of
// cells, made eight at a time.
static const int BAND = 8, NBAND = H / BAND;  // low, so that both cores' rows fit in internal RAM
struct Look {
  const char *name;
  uint32_t slime[7];                        // from thin to lit
  uint32_t glow, sea, shore, land, film, grain;
  uint32_t real, apart;                     // the real lines: with slime close by, and without
};
// What is written and drawn over the slime, each in its own ink, which fades in and out by itself.
enum Ink { SHADE, NAME, COAST, TITLE, SUB, T_SHADE, SHARED, APART, P_SHADE, P_WHITE, P_SLIME, P_REAL, P_GREY, CITY, GRAIN, NINK };
static const uint32_t INKS[NINK] = {0x000000, 0xE6E2D2, 0x7C8C88, 0xFFFFFF, 0xC4C8BC, 0x000000, 0, 0, 0x000000, 0xFFFFFF, 0, 0, 0xC4C8BC, 0xFFF6DC, 0};
inline uint32_t ink565[NINK];
static const float STOPS[7] = {0, 0.10f, 0.28f, 0.48f, 0.68f, 0.86f, 1};
static const Look LOOKS[] = {
    {"YELLOW", {0x000000, 0x1c1002, 0x6a4206, 0xb47e08, 0xe8b81c, 0xffe26a, 0xfff8d0}, 0x6a4606, 0x040b14, 0x0a1014, 0x1b2019, 0x443f2a, 0xfff0a0, 0x7fe0ff, 0x3f7fd0},
    {"CORAL", {0x000000, 0x1e0806, 0x74201a, 0xc2422c, 0xf0744a, 0xffb48a, 0xfff0dc}, 0x66201a, 0x050a16, 0x0b0e16, 0x211b18, 0x48352c, 0xffd8b8, 0x7fe8f0, 0x3f86c8},
    {"GREEN", {0x000000, 0x04180a, 0x0e5426, 0x1e9a48, 0x52d074, 0xaef6a8, 0xf0ffe0}, 0x0e5a30, 0x060a16, 0x0a0f16, 0x171f1c, 0x2c4434, 0xd0ffc0, 0xffb07a, 0xc05a50},
    {"BLUE", {0x000000, 0x04101e, 0x0c3a6c, 0x1a72b8, 0x4cb0ea, 0xa4e2ff, 0xf0fcff}, 0x0e4274, 0x0c070e, 0x120c12, 0x1e1b1e, 0x2c3c4c, 0xc8f0ff, 0xffc062, 0xc06a3c},
};
static const int NLOOK = sizeof LOOKS / sizeof LOOKS[0];
inline float level = 0;                     // 0 = dark: the picture fades between maps
inline uint32_t spread16(uint32_t c) { return (c | c << 16) & 0x07E0F81F; }  // green moved up, room between the colours
inline uint32_t *lut = nullptr;             // [slime, glow, ground][256]: red 10 bits, green 11, blue 11, each 0..1023
inline uint16_t curve[256];                 // thickness to brightness, 0..1023
inline uint8_t thick[CAP / 16 + 2];         // trail to thickness
inline uint32_t blend(uint32_t a, uint32_t b, float t) {
  uint32_t o = 0;
  for (int s = 0; s < 24; s += 8) {
    const float p = a >> s & 255, q = b >> s & 255;
    o |= (uint32_t) (p + (q - p) * t + 0.5f) << s;
  }
  return o;
}
inline void build_look() {
  const Look &l = LOOKS[opt.look];
  static const float GSTOP[6] = {0, 0.10f, 0.20f, 0.33f, 0.45f, 1};
  const uint32_t gcol[6] = {0, l.sea, l.shore, l.land, blend(l.land, l.film, 0.35f), l.film};
  for (int c = 0; c < 3; c++)
    for (int v = 0; v < 256; v++) {
      const float t = v / 255.0f;
      float rgb_[3];
      for (int s = 0; s < 3; s++) {
        const int sh = 16 - 8 * s;
        auto at = [&](uint32_t col) { return (float) (col >> sh & 255); };
        if (c == 0) {
          int i = 0;
          while (i < 5 && t > STOPS[i + 1]) i++;
          const float u = (t - STOPS[i]) / (STOPS[i + 1] - STOPS[i]);
          rgb_[s] = at(l.slime[i]) + (at(l.slime[i + 1]) - at(l.slime[i])) * u;
          const float room = 255 - (1 - t) * (at(l.glow) + at(l.film)) - 9;  // what the other two may add
          rgb_[s] = std::min(rgb_[s], room);
        } else if (c == 1) {
          rgb_[s] = at(l.glow) * t;
        } else {
          int i = 0;
          while (i < 4 && t > GSTOP[i + 1]) i++;
          rgb_[s] = at(gcol[i]) + (at(gcol[i + 1]) - at(gcol[i])) * (t - GSTOP[i]) / (GSTOP[i + 1] - GSTOP[i]);
        }
      }
      const float k = level / 255;            // a little under 1023, so that dither can't carry over
      lut[c * 256 + v] = (uint32_t) (rgb_[0] * 991 * k) << 22 | (uint32_t) (rgb_[1] * 1007 * k) << 11 | (uint32_t) (rgb_[2] * 991 * k);
    }
  for (int s = 0; s < NINK; s++) ink565[s] = spread16(hex(s == SHARED || s == P_REAL ? l.real : s == APART ? l.apart : s == P_SLIME ? l.slime[4] : s == GRAIN ? l.grain : INKS[s]));
}
inline void build_curves() {
  for (int v = 0; v < 256; v++) curve[v] = (uint16_t) (720 * powf(v / 255.0f, 0.75f));
  for (int v = 0; v < CAP / 16 + 2; v++) {
    const float t = std::max(0.0f, v * 16 - 330.0f);
    thick[v] = (uint8_t) std::min(255.0f, 255 * (1 - expf(-t / 1100)));
  }
}
static const int ROW = (D / 8 + 1) * 24;    // a row of cells: eight reds, eight greens, eight blues, and so on
struct Brush {                              // one core's rows, on 16 bytes for the chip's vector instructions
  int16_t cells[3][ROW];
  uint16_t strip[W * BAND];
};
inline Brush *brushes[2] = {};
inline uint32_t noise_seed = 1;
// Lets the slime in row y grow or shrink towards its trail, and notes what it leaves behind. Every other row in a frame.
SLIME_HOT void thicken(int y, uint32_t seed) {
  const uint16_t *t = trail + (y + RIM) * G + RIM;
  uint8_t *b = body + y * D, *f = film + y * D, *s = soil + y * D;
  const uint8_t *g = ground + y * D;
  uint32_t rn = seed | 1;
  for (int x = 0; x < D; x++) {
    rn = rn * 1664525 + 1013904223;
    const int to = thick[t[x] >> 4], was = b[x], v = was + (((to - was) * 5 + (int) (rn >> 28)) >> 4);
    if (v != was) b[x] = (uint8_t) v;
    int o = f[x];
    if (v > o + 4) o += (v - o) >> 1;
    else if (o && (rn & 0x7F00000) == 0) o--;
    else continue;
    f[x] = (uint8_t) o, s[x] = (uint8_t) (g[x] + (o * 3 >> 4));
  }
}
SLIME_HOT void compose(int y, int16_t *out) {
  const uint8_t *b = body + y * D, *up = y ? b - D : b, *dn = y < D - 1 ? b + D : b, *g = soil + y * D;
  const uint8_t *far = y > 1 ? b - 2 * D - 2 : b - 2;  // the slime that shades this ground
  const uint32_t *const slime = lut, *const light = lut + 256, *const earth = lut + 512;
  // glow: between rows and columns of the coarse grid
  const int gy = std::max(0, std::min((C - 1) * 8 - 1, y * 2 - 3)), fy = gy & 7;
  const uint8_t *ga = glow + (gy >> 3) * C, *gb = ga + C;
  int gl = ga[0] * (8 - fy) + gb[0] * fy;
  uint32_t word = 0;
  for (int c = 0; c < C; c++, b += CC, up += CC, dn += CC, g += CC, far += CC) {
    const int gr = ga[c] * (8 - fy) + gb[c] * fy, step = (gr - gl) >> 2;
    int16_t *o = out + (c >> 1) * 24 + (c & 1) * 4;
    const int before = c ? b[-1] : b[0], after = c < C - 1 ? b[CC] : b[CC - 1];
    if (*(const uint32_t *) b | *(const uint32_t *) up | *(const uint32_t *) dn | before | after) {
      int l = before, v = b[0];
      for (int k = 0; k < CC; k++) {
        const int r = k < CC - 1 ? b[k + 1] : after, lit = (r - l) + (dn[k] - up[k]);
        int tone = curve[v] + (lit * (lit > 0 ? 9 : 7) >> 1);
        tone = std::max(0, std::min(1023, tone));
        gl += step;
        const int rest = 1023 - tone, gd = std::max(0, g[k] * 4 - (c ? far[k] >> 1 : 0));
        word = slime[tone >> 2] + light[(std::max(0, gl) >> 1) * rest >> 12] + earth[gd * rest >> 12];
        o[k] = (int16_t) (word >> 22), o[k + 8] = (int16_t) (word >> 11 & 2047), o[k + 16] = (int16_t) (word & 2047);
        l = v, v = r;
      }
    } else {                                // no slime here
      for (int k = 0; k < CC; k++) {
        gl += step;
        const int gd = std::max(0, g[k] * 4 - (c ? far[k] >> 1 : 0));
        word = light[std::max(0, gl) >> 3] + earth[gd >> 2];
        o[k] = (int16_t) (word >> 22), o[k + 8] = (int16_t) (word >> 11 & 2047), o[k + 16] = (int16_t) (word & 2047);
      }
    }
    gl = gr;
  }
  int16_t *o = out + C / 2 * 24;            // one cell more, for the last pixel
  o[0] = (int16_t) (word >> 22), o[8] = (int16_t) (word >> 11 & 2047), o[16] = (int16_t) (word & 2047);
}
// How cells become pixels, for even and odd rows: for red and green what is added before rounding (a 2 x 2 pattern, so
// that steps between shades don't show) and a factor for the pixels on a cell, the same two for those in between, and the
// bits that stay; for blue the same without the bits.
inline int16_t inking[2][16];
inline void build_inking() {
  static const float DITHER[3][4] = {{0.125f, 0.625f, 0.875f, 0.375f}, {0.625f, 0.125f, 0.375f, 0.875f}, {0.875f, 0.375f, 0.125f, 0.625f}};
  static const int STEP[3] = {32, 16, 32}, BY[3] = {8192, 256, 4}, KEEP[2] = {0xF800, 0x07E0};
  for (int r = 0; r < 2; r++) {
    int16_t *k = inking[r];
    for (int c = 0; c < 3; c++) {
      for (int x = 0; x < 2; x++) *k++ = (int16_t) (DITHER[c][r * 2 + x] * (STEP[c] << (r + x))), *k++ = (int16_t) (BY[c] >> (r + x));
      if (c < 2) *k++ = (int16_t) KEEP[c];
    }
  }
}
inline void colour_plain(const int16_t *in, const int16_t *ink, uint16_t *out) {
  for (int x = 0; x < D; x++) {
    const int16_t *k = ink, *a = in + (x >> 3) * 24 + (x & 7), *b = in + ((x + 1) >> 3) * 24 + ((x + 1) & 7);
    uint32_t left = 0, right = 0;
    for (int c = 0; c < 3; c++, a += 8, b += 8) {
      const int keep = c < 2 ? k[4] & 0xFFFF : 0xFFFF;
      left |= (a[0] + k[0]) * k[1] >> 7 & keep, right |= (a[0] + b[0] + k[2]) * k[3] >> 7 & keep;
      k += c < 2 ? 5 : 4;
    }
    *out++ = (uint16_t) left, *out++ = (uint16_t) right;
  }
}
inline void add_plain(const int16_t *a, const int16_t *b, int16_t *out) {
  for (int i = 0; i < ROW; i++) out[i] = (int16_t) (a[i] + b[i]);
}
inline void swap_plain(uint16_t *p) {
  for (int i = 0; i < W * BAND; i++) p[i] = (uint16_t) (p[i] >> 8 | p[i] << 8);
}
#ifdef ESP_PLATFORM
// The same three, with the chip's vector instructions: about three cycles a pixel where plain code took forty.
SLIME_HOT void colour(const int16_t *in, const int16_t *ink, uint16_t *out) {
  int n = D / 8;
  const int16_t *k, *odd = ink + 1;
#define SLIME_SHADE(a, b) /* a: the eight on the cells, b: the eight in between */ \
  "ee.vld.128.ip " a ", %[in], 48\n  ee.vld.128.ip " b ", %[in], -32\n  ee.src.q " b ", " a ", " b "\n  ee.vadds.s16 " b ", " b ", " a "\n" \
  "ee.vldbc.16.ip q7, %[k], 2\n  ee.vadds.s16 " a ", " a ", q7\n  ee.vldbc.16.ip q7, %[k], 2\n  ee.vmul.s16 " a ", " a ", q7\n" \
  "ee.vldbc.16.ip q7, %[k], 2\n  ee.vadds.s16 " b ", " b ", q7\n  ee.vldbc.16.ip q7, %[k], 2\n  ee.vmul.s16 " b ", " b ", q7\n"
  __asm__ volatile(
      "ssai 7\n"
      "ee.ld.128.usar.ip q7, %[odd], 0\n"   // only to set the shift of ee.src.q to two bytes: the next cell
      "1:\n"
      "mov %[k], %[ink]\n"
      SLIME_SHADE("q0", "q1") "ee.vldbc.16.ip q7, %[k], 2\n  ee.andq q0, q0, q7\n  ee.andq q1, q1, q7\n"
      SLIME_SHADE("q2", "q3") "ee.vldbc.16.ip q7, %[k], 2\n  ee.andq q2, q2, q7\n  ee.andq q3, q3, q7\n"
      "ee.orq q0, q0, q2\n  ee.orq q1, q1, q3\n"
      SLIME_SHADE("q2", "q3")
      "ee.orq q0, q0, q2\n  ee.orq q1, q1, q3\n"
      "ee.vzip.16 q0, q1\n"
      "ee.vst.128.ip q0, %[out], 16\n  ee.vst.128.ip q1, %[out], 16\n"
      "addi %[n], %[n], -1\n  bnez %[n], 1b\n"
      : [in] "+r"(in), [out] "+r"(out), [n] "+r"(n), [odd] "+r"(odd), [k] "=&r"(k)
      : [ink] "r"(ink)
      : "memory");
#undef SLIME_SHADE
}
SLIME_HOT void add_rows(const int16_t *a, const int16_t *b, int16_t *out) {
  int n = ROW / 8;
  __asm__ volatile(
      "1:\n"
      "ee.vld.128.ip q0, %[a], 16\n  ee.vld.128.ip q1, %[b], 16\n  ee.vadds.s16 q0, q0, q1\n  ee.vst.128.ip q0, %[out], 16\n"
      "addi %[n], %[n], -1\n  bnez %[n], 1b\n"
      : [a] "+r"(a), [b] "+r"(b), [out] "+r"(out), [n] "+r"(n)
      :
      : "memory");
}
SLIME_HOT void swap_strip(uint16_t *p) {    // the panel wants the high byte first
  int n = W * BAND / 16;
  const uint16_t *from = p;
  __asm__ volatile(
      "1:\n"
      "ee.vld.128.ip q0, %[from], 16\n  ee.vld.128.ip q1, %[from], 16\n"
      "ee.vunzip.8 q0, q1\n  ee.vzip.8 q1, q0\n"
      "ee.vst.128.ip q1, %[p], 16\n  ee.vst.128.ip q0, %[p], 16\n"
      "addi %[n], %[n], -1\n  bnez %[n], 1b\n"
      : [from] "+r"(from), [p] "+r"(p), [n] "+r"(n)
      :
      : "memory");
}
#else
inline void colour(const int16_t *in, const int16_t *ink, uint16_t *out) { colour_plain(in, ink, out); }
inline void add_rows(const int16_t *a, const int16_t *b, int16_t *out) { add_plain(a, b, out); }
inline void swap_strip(uint16_t *p) { swap_plain(p); }
#endif
inline uint16_t swap16(uint32_t c) { return (uint16_t) ((c >> 8 & 255) | c << 8); }
inline void flush(int y, int n, const uint16_t *strip) {
#ifdef ESP_PLATFORM
  panel->draw_pixels_at(0, y, W, n, (const uint8_t *) strip, esphome::display::COLOR_BITNESS_565, true);
#else
  for (int i = 0; i < W * n; i++) buf[y * W + i] = swap16(strip[i]);
#endif
}
// Grains carried along inside the slime: some of the agents, drawn as specks of light. They show which way it flows.
static const int GRAINS = 30, BIN = 120;    // from each box; the most in one band
inline uint16_t *grains = nullptr, *ngrain = nullptr;
SLIME_HOT void sort_grains() {
  memset(ngrain, 0, NBAND * 2);
  for (int b = 0; b < NCHUNK; b++) {
    const uint32_t *a = agents + b * CHUNK;
    for (int i = std::min<int>(people[b], GRAINS); i > 0; i--, a++) {
      const int x = (int) (*a >> 3 & 511) - RIM * 2 - 1, y = (int) (*a >> 15 & 511) - RIM * 2 - 1;
      if (x < 1 || x > W - 2 || y < 0) continue;
      const int band = y / BAND, j = y % BAND;
      if (ngrain[band] >= BIN) continue;
      grains[band * BIN + ngrain[band]++] = (uint16_t) (j << 9 | x);
    }
  }
}
__attribute__((always_inline)) inline uint16_t over(uint32_t p, uint32_t c, uint32_t a) {  // a = 0..32
  p = (p | p << 16) & 0x07E0F81F;
  p = (p + ((c - p) * a >> 5)) & 0x07E0F81F;
  return (uint16_t) (p | p >> 16);
}
SLIME_HOT void draw_grains(int band, uint16_t *strip) {
  const uint16_t *g = grains + band * BIN;
  const uint32_t c = ink565[GRAIN];
  for (int i = ngrain[band]; i > 0; i--, g++) {
    const int j = *g >> 9;
    uint16_t *p = strip + j * W + (*g & 511);
    p[0] = over(p[0], c, 12);
    p[1] = over(p[1], c, 4), p[-1] = over(p[-1], c, 4);
    if (j) p[-W] = over(p[-W], c, 4);
    if (j < BAND - 1) p[W] = over(p[W], c, 4);
  }
}
// The lettering and the lines are drawn by the main loop on `canvas`, a byte a pixel: ink << 4 | strength. What isn't empty
// is listed band by band, so the painter only touches those pixels.
static const int MAXMARK = 90000;
inline uint8_t *canvas = nullptr, *under = nullptr;  // `under`: the coast and the names, which stay for a whole run
inline uint32_t *marks[2] = {};             // x (9 bits), row in the band (4), ink and strength (8)
inline uint32_t *mark_at[2] = {};           // where each band begins
inline int marks_shown = 0;
inline float fade[NINK] = {}, fade_to[NINK] = {};
inline uint8_t amount[NINK * 16];           // for each ink and strength: 0..32
SLIME_HOT void draw_marks(const uint32_t *m, const uint32_t *end, uint16_t *strip) {
  for (; m < end; m++) {
    const uint32_t a = amount[*m & 255];
    if (!a) continue;
    uint16_t *p = strip + (*m >> 8 & 15) * W + (*m >> 12);
    *p = over(*p, ink565[*m >> 4 & 15], a);
  }
}
// Cities and food, as pale discs; a city has a dark edge, and is dimmer until the slime has found it.
SLIME_HOT void draw_food(int band, uint16_t *strip) {
  const int y0 = band * BAND;
  for (int k = 0; k < nfood; k++) {
    const Food &f = food[k];
    const bool city = k < ncity;
    const int y = (int) (f.y * 2), x = (int) (f.x * 2);
    if (y < y0 - 12 || y > y0 + BAND + 12) continue;
    const float r = 0.5f + (city ? 2.0f + 0.7f * f.size : (1.6f + 0.5f * f.size) * (1 + 1.6f * f.left)), o = r + 1.6f;
    const float in = r * r, out = o * o, soft_in = 32 / (2 * r), soft_out = 32 / (2 * o);  // near the edge d - r is (d2 - r2) / 2r
    const int most = (int) ((city ? f.found ? 32 : 17 : 30) * level), dark = city ? 22 : 0, reach = (int) o + 1;
    for (int j = std::max(y0, y - reach); j <= std::min(y0 + BAND - 1, y + reach); j++)
      for (int i = std::max(0, x - reach); i <= std::min(W - 1, x + reach); i++) {
        const float u = i + 0.5f - f.x * 2, v = j + 0.5f - f.y * 2, d2 = u * u + v * v;
        if (d2 >= out) continue;
        uint16_t &p = strip[(j - y0) * W + i];
        if (dark) p = over(p, 0, std::min(32, (int) ((out - d2) * soft_out)) * dark >> 5);
        if (d2 < in) p = over(p, ink565[CITY], std::min(32, (int) ((in - d2) * soft_in)) * most >> 5);
      }
  }
}
// Two bands, as the row of cells where they meet serves both.
inline void draw_bands(int band, int core) {
  Brush &k = *brushes[core];
  int y0 = band * BAND / 2;
  for (int y = y0 + (steps & 1); y < y0 + BAND; y += 2) thicken(y, noise_seed + y * 2654435761u);
  int16_t *now = k.cells[0], *next = k.cells[1];
  compose(y0, now);
  for (const int last = band + 2; band < last; band++, y0 += BAND / 2) {
    for (int j = 0; j < BAND / 2; j++) {
      compose(std::min(D - 1, y0 + j + 1), next);
      add_rows(now, next, k.cells[2]);
      colour(now, inking[0], k.strip + j * 2 * W);
      colour(k.cells[2], inking[1], k.strip + (j * 2 + 1) * W);
      std::swap(now, next);
    }
    draw_grains(band, k.strip);
    draw_food(band, k.strip);
    draw_marks(marks[marks_shown] + mark_at[marks_shown][band], marks[marks_shown] + mark_at[marks_shown][band + 1], k.strip);
    swap_strip(k.strip);
    flush(band * BAND, BAND, k.strip);
  }
}
inline void weigh() {                       // how much slime in each coarse cell, and its soft light
  for (int y = 0; y < C; y++)
    for (int x = 0; x < C; x++) {
      int n = 0;
      for (int j = 0; j < 4; j++) {
        const uint8_t *b = body + (y * 4 + j) * D + x * 4;
        n += b[0] + b[1] + b[2] + b[3];
      }
      mass[y * C + x] = (uint8_t) (n >> 4);
    }
  static uint8_t *const across = (uint8_t *) slow_alloc(C * C);
  static int8_t wave_[256];
  if (!wave_[64])
    for (int i = 0; i < 256; i++) wave_[i] = (int8_t) lroundf(28 * sinf(TAU * i / 256));
  for (int y = 0; y < C; y++)
    for (int x = 0; x < C; x++) {
      const uint8_t *m = mass + y * C;
      auto at = [&](int i) { return (int) m[std::max(0, std::min(C - 1, i))]; };
      across[y * C + x] = (uint8_t) ((at(x) * 6 + (at(x - 1) + at(x + 1)) * 4 + at(x - 2) + at(x + 2)) >> 4);
    }
  for (int y = 0; y < C; y++)
    for (int x = 0; x < C; x++) {
      auto at = [&](int j) { return (int) across[std::max(0, std::min(C - 1, j)) * C + x]; };
      const int v = (at(y) * 6 + (at(y - 1) + at(y + 1)) * 4 + at(y - 2) + at(y + 2)) >> 3;
      // slow waves of light, as real slime mold swells and slackens in waves
      const int pulse = 200 + (wave_[(x * 5 + y * 2 + steps * 2) & 255] + wave_[(y * 6 - x * 3 - steps) & 255]);
      glow[y * C + x] = (uint8_t) std::min(255, v * pulse >> 8);
    }
}

#ifdef ESP_PLATFORM
inline SemaphoreHandle_t mtx = nullptr;
inline std::atomic<int> ui_wants{0};
struct Lock {                               // the main loop's turn: the painter lets it in between two frames
  Lock() {
    ui_wants++;
    xSemaphoreTake(mtx, portMAX_DELAY);
  }
  ~Lock() {
    xSemaphoreGive(mtx);
    ui_wants--;
  }
};
#else
struct Lock {
  Lock() {}
};
#endif

// ---- measuring ---------------------------------------------------------------------------------------------------------
// The slime's network and the real one are put through the same mill: drawn on the same grid, thinned to lines one cell
// wide, and measured along them.
inline uint8_t *bones = nullptr, *real = nullptr, *off_by = nullptr;  // D x D: the slime thinned, the railways thinned, how far off
inline int drawn = 0;                       // the map the lettering is for; the painter may already be on the next
struct Result {
  float km, real_km;                        // lengths
  int shared, chance;                       // % of the real lines with slime close by; % of all ground with slime close by
};
inline Result result;
static const int CLOSE = 4;                 // "close by": within 4 cells, a sixtieth of the picture's width
inline bool none(const uint8_t *row, int x) { return !(x & 3) && !*(const uint32_t *) (row + x); }
// Zhang and Suen's thinning.
inline void thin(uint8_t *g) {
  static const int8_t DX[8] = {0, 1, 1, 1, 0, -1, -1, -1}, DY[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
  for (int y = 0; y < D; y++) g[y * D] = g[y * D + D - 1] = 0;
  memset(g, 0, D), memset(g + (D - 1) * D, 0, D);
  for (int pass = 0, idle = 0; pass < 80 && idle < 2; pass++) {
    int gone = 0;
    for (int y = 1; y < D - 1; y++) {
      uint8_t *r = g + y * D;
      for (int x = 1; x < D - 1; x++) {
        if (none(r, x)) x += 3;             // most of it is empty
        if (!r[x] || x >= D - 1) continue;
        uint32_t bits = 0;
        int n = 0, turns = 0;
        for (int k = 0; k < 8; k++)
          if (r[x + DX[k] + DY[k] * D] & 1) bits |= 1u << k, n++;
        if (n < 2 || n > 6) continue;
        for (int k = 0; k < 8; k++) turns += !(bits >> k & 1) && (bits >> ((k + 1) & 7) & 1);
        if (turns != 1) continue;
        const bool up = bits & 1, right = bits & 4, down = bits & 16, left = bits & 64;
        if (pass & 1 ? (up && right && left) || (up && down && left) : (up && right && down) || (right && down && left)) continue;
        r[x] = 3, gone++;                   // marked, and still there for its neighbours in this pass
      }
    }
    uint32_t *four = (uint32_t *) g;
    for (int i = 0; i < D * D / 4; i++)
      if (const uint32_t m = four[i] >> 1 & 0x01010101) four[i] &= ~(m * 3);
    idle = gone ? 0 : idle + 1;
  }
  // It leaves corners in the stairs of slanting lines, which would count as extra length.
  for (int y = 1; y < D - 1; y++)
    for (int x = 1; x < D - 1; x++) {
      if (none(g + y * D, x)) x += 3;
      uint8_t *p = g + y * D + x;
      if (!*p || x >= D - 1) continue;
      const bool up = p[-D], down = p[D], left = p[-1], right = p[1];
      if (up + down + left + right != 2 || up == down) continue;  // just one of each pair: a corner
      if (!p[(up ? D : -D) + (left ? 1 : -1)]) *p = 0;            // and nothing else hangs on it
    }
}
// Small scraps go; what stays is measured with Kulpa's weights, which make up for the stairs in slanting lines.
inline float measure(uint8_t *g, int least) {
  uint16_t *todo = (uint16_t *) buf;        // the menu's picture, not in use now
  float total = 0;
  for (int s = 0; s < D * D; s++) {
    if (none(g, s)) s += 3;
    if (g[s] != 1) continue;
    int n = 0;
    todo[n++] = (uint16_t) s, g[s] = 2;
    for (int at = 0; at < n; at++)
      for (int v = -1; v <= 1; v++)
        for (int u = -1; u <= 1; u++) {
          const int i = todo[at] + v * D + u;
          if (i >= 0 && i < D * D && g[i] == 1) g[i] = 2, todo[n++] = (uint16_t) i;
        }
    if (n < least) {
      for (int at = 0; at < n; at++) g[todo[at]] = 0;
      continue;
    }
    for (int at = 0; at < n; at++) {
      const int i = todo[at];
      const bool right = g[i + 1], down = g[i + D];
      total += (right + down) * 0.948f;
      if (g[i + D + 1] && !right && !down) total += 1.340f;
      if (g[i + D - 1] && !g[i - 1] && !down) total += 1.340f;
    }
  }
  return total;
}
template <class F> inline void each_line(F &&f) {  // every stretch of the real network, in pixels
  const int16_t *p = MAPS[drawn].line;
  while (int n = *p++) {
    for (int i = 0; i + 1 < n; i++) f(p[i * 2] / 8.0f, p[i * 2 + 1] / 8.0f, p[i * 2 + 2] / 8.0f, p[i * 2 + 3] / 8.0f);
    p += n * 2;
  }
}
// ---- lettering -------------------------------------------------------------------------------------------------------
inline bool dark_ink(int i) { return i == SHADE || i == T_SHADE || i == P_SHADE; }
inline void ink_at(int x, int y, int ink, int a) {  // letters go over shades, whatever came first
  if (x < 0 || x >= W || y < 0 || y >= H || a <= 0) return;
  uint8_t &o = canvas[y * W + x];
  const bool was_dark = dark_ink(o >> 4);
  if (dark_ink(ink) ? was_dark && (o & 15) < a : was_dark || (o & 15) <= a) o = (uint8_t) (ink << 4 | std::min(a, 15));
}
// The real lines never change, so they are drawn and thinned once for each map, and their pixels kept.
static const int MAXLINE = 60000;
inline uint32_t *line_px = nullptr;         // x, y (9 bits each) and strength (4)
inline int nline = 0;
inline float real_km = 0;
inline void trace_real() {
  const float km = MAPS[drawn].km / D;
  memset(real, 0, D * D);
  memset(canvas, 0, W * H);
  each_line([&](float x0, float y0, float x1, float y1) {
    const int n = (int) std::max(fabsf(x1 - x0), fabsf(y1 - y0)) + 1;
    for (int k = 0; k <= n; k++) {          // three cells wide, so tracks side by side become one
      const int x = (int) ((x0 + (x1 - x0) * k / n) / 2), y = (int) ((y0 + (y1 - y0) * k / n) / 2);
      for (int v = std::max(0, y - 1); v <= std::min(D - 1, y + 1); v++)
        for (int u = std::max(0, x - 1); u <= std::min(D - 1, x + 1); u++) real[v * D + u] = 1;
    }
    const float dx = x1 - x0, dy = y1 - y0, l2 = std::max(1e-6f, dx * dx + dy * dy);
    for (int y = std::max(0, (int) (std::min(y0, y1) - 2)); y <= std::min(H - 1, (int) (std::max(y0, y1) + 2)); y++)
      for (int x = std::max(0, (int) (std::min(x0, x1) - 2)); x <= std::min(W - 1, (int) (std::max(x0, x1) + 2)); x++) {
        const float t = std::max(0.0f, std::min(1.0f, ((x - x0) * dx + (y - y0) * dy) / l2));
        const float u = x - x0 - dx * t, v = y - y0 - dy * t, d = 1.5f - sqrtf(u * u + v * v);
        if (d > 0) ink_at(x, y, SHARED, (int) (std::min(1.0f, d) * 15));
      }
  });
  nline = 0;
  for (int i = 0; i < W * H; i++) {
    if (none(canvas, i)) i += 3;
    if (canvas[i] & 15 && nline < MAXLINE) line_px[nline++] = (uint32_t) (i % W << 13 | i / W << 4 | (canvas[i] & 15));
  }
  thin(real);
  real_km = measure(real, 4) * km;
}
inline float slime_km = 0;
inline void trace_slime() {                 // as it stands now
  for (int i = 0; i < D * D; i++) bones[i] = body[i] > 45;
  thin(bones);
  slime_km = measure(bones, 8) * MAPS[drawn].km / D;
}
inline void compare() {
  // how far each cell is from the slime's lines, in two sweeps: 3 for a step and 4 for a slanting one
  for (int i = 0; i < D * D; i++) off_by[i] = bones[i] ? 0 : 250;
  for (int s = 0; s < 2; s++) {
    const int e = s ? 1 : -1;
    for (int k = 0; k < D; k++) {
      const int y = s ? D - 1 - k : k;
      uint8_t *o = off_by + y * D;
      const uint8_t *n = (unsigned) (y + e) < (unsigned) D ? o + e * D : nullptr;
      int last = 250;
      for (int j = 0; j < D; j++) {
        const int x = s ? D - 1 - j : j;
        int m = std::min<int>(o[x], last + 3);
        if (n) {
          m = std::min(m, n[x] + 3);
          if (x) m = std::min(m, n[x - 1] + 4);
          if (x < D - 1) m = std::min(m, n[x + 1] + 4);
        }
        o[x] = (uint8_t) (last = std::min(m, 250));
      }
    }
  }
  int near = 0, all = 0, ground_near = 0, ground_all = 0;
  for (int i = 0; i < D * D; i++) {
    const bool c = off_by[i] <= CLOSE * 3;
    if (real[i]) all++, near += c;
    if (source[i] > -32768) ground_all++, ground_near += c;
  }
  Result r{slime_km, real_km, 0, 0};
  r.shared = all ? (near * 200 + all) / (2 * all) : 0;
  r.chance = ground_all ? (ground_near * 200 + ground_all) / (2 * ground_all) : 0;
  result = r;
}


enum Font { BIG, MID, SMALL };
enum Side { LEFT, RIGHT, MIDDLE };
inline const Glyph &glyph_of(Font f, char c) {
  const int i = c < 32 || c > 126 ? 0 : c - 32;
  return (f == BIG ? FONT_BIG : f == MID ? FONT_MID : FONT_SMALL)[i];
}
inline int width(const std::string &s, Font f) {
  int w = 0;
  for (char c : s) w += glyph_of(f, c).step;
  return w;
}
// Calls put(x, y, strength 1..15) for every inked pixel; y is the line the letters stand on.
template <class F> inline void letters(int x, int y, const std::string &s, Font f, F &&put_) {
  for (char c : s) {
    const Glyph &g = glyph_of(f, c);
    const uint8_t *b = (f == BIG ? BITS_BIG : f == MID ? BITS_MID : BITS_SMALL) + g.at;
    for (int j = 0; j < g.h; j++, b += (g.w + 1) / 2)
      for (int i = 0; i < g.w; i++) {
        const int a = i & 1 ? b[i / 2] & 15 : b[i / 2] >> 4;
        if (a) put_(x + g.x + i, y + g.y + j, a);
      }
    x += g.step;
  }
}
inline void say(int x, int y, const std::string &s, Font f, int ink, int shade, Side side = LEFT) {
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  letters(x, y, s, f, [shade](int i, int j, int a) {  // a dark edge first, so letters hold over the slime
    for (int v = -2; v <= 2; v++)
      for (int u = -2; u <= 2; u++) ink_at(i + u, j + v, shade, a * (abs(u) + abs(v) > 2 ? 7 : 12) >> 4);
  });
  letters(x, y, s, f, [ink](int i, int j, int a) { ink_at(i, j, ink, a); });
}
struct Box {
  int x, y, w, h;
  bool hit(int px_, int py) const { return px_ >= x && px_ < x + w && py >= y && py < y + h; }
  bool meets(const Box &o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
};
inline std::string grouped(int v) {
  std::string s = std::to_string(v);
  for (int i = (int) s.size() - 3; i > 0; i -= 3) s.insert(i, ",");
  return s;
}
inline std::string length(float km) {       // no finer than it can be measured here
  const float v = opt.metric ? km : km * 0.621371f, step = v < 1000 ? 10 : v < 10000 ? 50 : 100;
  return grouped((int) (roundf(v / step) * step)) + (opt.metric ? " KM" : " MI");
}
static const int PANEL_W = 232, PANEL_H = 128;
inline Box panel_box() {
  const char *c = drawn >= NMAPS ? "TL" : MAPS[drawn].title;
  return {c[1] == 'L' ? 6 : W - 6 - PANEL_W, c[0] == 'T' ? 6 : H - 6 - PANEL_H, PANEL_W, PANEL_H};
}
// The coast, and the names of the larger cities where they fit.
inline void draw_under() {
  memset(canvas, 0, W * H);
  if (drawn < NMAPS) {
    const Map &m = MAPS[drawn];
    uint8_t *grow = off_by;                 // not in use while a new map begins
    unpack_grid(m.grow, grow);
    for (int y = 1; y < H - 2; y++)
      for (int x = 1; x < W - 2; x++) {     // where the ground's share crosses a half
        const uint8_t *g = grow + (y - 1) / 2 * D + (x - 1) / 2;
        const int fx = (x - 1) & 1 ? 3 : 1, fy = (y - 1) & 1 ? 3 : 1;
        if (g[0] == g[1] && g[0] == g[D] && g[0] == g[D + 1]) continue;
        const int v = (g[0] * (4 - fx) + g[1] * fx) * (4 - fy) + (g[D] * (4 - fx) + g[D + 1] * fx) * fy;  // 0..240
        ink_at(x, y, COAST, 15 - abs(v - 120) / 6);
      }
    std::vector<Box> taken{panel_box()};
    for (int i = 0; i < m.cities; i++) {
      const int cx = m.city[i].x / 10, cy = m.city[i].y / 10;
      taken.push_back({cx - 4, cy - 4, 9, 9});
    }
    for (int size = 3; size >= 1; size--)
      for (int i = 0; i < m.cities; i++) {
        if (m.city[i].size != size) continue;
        const int cx = m.city[i].x / 10, cy = m.city[i].y / 10, w = width(m.city[i].name, SMALL), d = 6 + size;
        const Box at[4] = {{cx + d, cy - 7, w, 14}, {cx - d - w, cy - 7, w, 14}, {cx - w / 2, cy - d - 13, w, 14}, {cx - w / 2, cy + d, w, 14}};
        for (const Box &b : at) {
          bool free_ = b.x >= 4 && b.x + b.w <= W - 4 && b.y >= 4 && b.y + b.h <= H - 4;
          for (size_t k = 0; free_ && k < taken.size(); k++) free_ = k == (size_t) i + 1 || !b.meets(taken[k]);
          if (!free_) continue;
          say(b.x, b.y + 12, m.city[i].name, SMALL, NAME, SHADE);
          taken.push_back(b);
          break;
        }
      }
  }
  memcpy(under, canvas, W * H);
}
// The line under the map's name.
inline std::string state_line() {
  int found = 0, joined_ = 0;
  for (int i = 0; i < nfood; i++)
    if (open_plate() || i < ncity) found += food[i].found, joined_ += food[i].joined;
  if (phase == DRY || want_map >= 0) return std::string("NEXT: ") + map_name(want_map >= 0 ? want_map : next_map(1));
  const int all = open_plate() ? nfood : ncity;
  if (open_plate()) return "FOOD FOUND " + std::to_string(found) + "/" + std::to_string(all);
  return phase == GROW ? "CITIES FOUND " + std::to_string(found) + "/" + std::to_string(all) : "CITIES JOINED " + std::to_string(joined_) + "/" + std::to_string(all);
}
inline void draw_over(const std::string &line) {
  memcpy(canvas, under, W * H);
  const Box b = panel_box();
  const char *c = drawn >= NMAPS ? "TL" : MAPS[drawn].title;
  const bool top = c[0] == 'T', left = c[1] == 'L', panel_ = phase == COMPARE && want_map < 0 && result.real_km > 0;
  if (drawn < NMAPS && result.real_km > 0) {
    for (int i = 0; i < nline; i++) {
      const int x = line_px[i] >> 13, y = line_px[i] >> 4 & 511;
      ink_at(x, y, off_by[y / 2 * D + x / 2] <= CLOSE * 3 ? SHARED : APART, line_px[i] & 15);
    }
  }
  if (panel_) {
    for (int y = b.y; y < b.y + b.h; y++)
      for (int x = b.x; x < b.x + b.w; x++) canvas[y * W + x] = (uint8_t) (P_SHADE << 4 | 12);
    const int x0 = b.x + 12, x1 = b.x + b.w - 12;
    auto row = [&](int i, const char *name, const std::string &v, int ink) {
      say(x0, b.y + 25 + i * 24, name, i ? SMALL : MID, ink, P_SHADE);
      say(x1, b.y + 25 + i * 24, v, MID, ink, P_SHADE, RIGHT);
    };
    row(0, map_name(drawn), "", P_WHITE);
    row(1, "SLIME", length(result.km), P_SLIME);
    row(2, MAPS[drawn].lines_name, length(result.real_km), P_REAL);
    row(3, "NEAR SLIME", std::to_string(result.shared) + "%", P_REAL);
    row(4, "BY CHANCE", std::to_string(result.chance) + "%", P_GREY);
  } else {
    const int x = left ? 14 : W - 14, y = top ? 28 : H - 36;
    say(x, y, map_name(drawn), MID, TITLE, T_SHADE, left ? LEFT : RIGHT);
    say(x, y + 21, line, SMALL, SUB, T_SHADE, left ? LEFT : RIGHT);
  }
  const int k = !marks_shown;
  uint32_t *m = marks[k];
  int n = 0;
  for (int y = 0; y < H; y++) {
    if (y % BAND == 0) mark_at[k][y / BAND] = n;
    const uint8_t *o = canvas + y * W;
    for (int x = 0; x < W; x++)
      if (o[x] & 15 && n < MAXMARK) m[n++] = (uint32_t) (x << 12 | y % BAND << 8 | o[x]);
  }
  mark_at[k][NBAND] = n;
  Lock lock;
  marks_shown = k;
}

// ---- the menu --------------------------------------------------------------------------------------------------------
struct Save {
  uint32_t magic;
  Opt opt;
};
static const uint32_t MAGIC = 0x51173301;
inline esphome::ESPPreferenceObject pref;
inline void save() {
  Save v{MAGIC, opt};
  pref.save(&v);
}
inline bool menu = false, menu_dirty = false, over_dirty = true;
inline uint32_t menu_ms = 0;
inline void menu_text(int x, int y, const std::string &s, Font f, uint16_t c, Side side = LEFT) {
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  letters(x, y, s, f, [c](int i, int j, int a) { put(i, j, mix(get(i, j), c, a / 15.0f)); });
}
inline Box map_box(int i) { return {14 + i % 2 * 229, 32 + i / 2 * 46, 223, 41}; }
inline Box look_box(int i) { return {14 + i * 114, 336, 110, 41}; }
inline Box tour_box(int i) { return {14 + i * 114, 408, 110, 41}; }
inline Box unit_box(int i) { return {243 + i * 114, 408, 110, 41}; }
inline void draw_menu() {
  fill(hex(0x08090A));
  const uint16_t white = hex(0xFFFFFF), grey = hex(0x9A9E94), cell = hex(0x1A1C18), on = hex(0x4A3C12), pale = hex(0xC8CABE);
  auto button = [&](Box b, const char *s, bool lit) {
    rect(b.x, b.y, b.w, b.h, lit ? on : cell);
    if (lit) rect(b.x, b.y, 4, b.h, hex(0xF0C030));
    menu_text(b.x + b.w / 2 + 1, b.y + b.h / 2 + 6, s, SMALL, lit ? white : pale, MIDDLE);
  };
  menu_text(14, 24, "MAP", SMALL, grey);
  for (int i = 0; i <= NMAPS; i++) button(map_box(i), map_name(i), i == (want_map >= 0 ? want_map : where));
  menu_text(14, 328, "COLOURS", SMALL, grey);
  for (int i = 0; i < NLOOK; i++) button(look_box(i), LOOKS[i].name, i == opt.look);
  menu_text(14, 400, "CHANGE MAP", SMALL, grey);
  for (int i = 0; i < 2; i++) button(tour_box(i), i ? "ON" : "OFF", i == opt.tour);
  menu_text(243, 400, "UNITS", SMALL, grey);
  for (int i = 0; i < 2; i++) button(unit_box(i), i ? "KM" : "MI", i == opt.metric);
  menu_text(14, 470, "MAP DATA: NATURAL EARTH", SMALL, grey);
}

// ---- touch --------------------------------------------------------------------------------------------------------------
inline void open_menu(bool open) {
  Lock lock;
  menu = menu_dirty = open;
  menu_ms = esphome::millis();
  over_dirty = true;
}
inline void show_map(int i) {
  Lock lock;
  want_map = i, over_dirty = true;
  opt.where = (uint8_t) i;
  save();
}
inline void menu_tap(int x, int y) {
  menu_ms = esphome::millis(), menu_dirty = true;
  for (int i = 0; i <= NMAPS; i++)
    if (map_box(i).hit(x, y)) return show_map(i), open_menu(false);
  for (int i = 0; i < NLOOK; i++)
    if (look_box(i).hit(x, y)) {
      Lock lock;
      opt.look = (uint8_t) i;
      build_look();
      return save();
    }
  for (int i = 0; i < 2; i++) {
    if (tour_box(i).hit(x, y)) return opt.tour = (uint8_t) i, save();
    if (unit_box(i).hit(x, y)) return opt.metric = (uint8_t) i, save();
  }
  open_menu(false);
}
inline void drop_food(float x, float y) {   // where the finger was, or on the nearest ground
  Lock lock;
  for (int r = 0; r < 10; r++)
    for (int k = 0; k < (r ? 16 : 1); k++)
      if (add_food(x + r * cosf(TAU * k / 16), y + r * sinf(TAU * k / 16), 2)) return;
}
inline void handle_touch() {
  const Event e = poll();
  if (e == NONE) return;
  if (menu) {
    if (e == TAP) menu_tap(event_x, event_y);
    else if (e != HOLD) open_menu(false);
  }
  else if (e == HOLD) open_menu(true);
  else if (e == TAP) drop_food(event_x / 2.0f, event_y / 2.0f);
  else {
    const int by = e == SWIPE_LEFT || e == SWIPE_UP ? 1 : -1;
    show_map(((want_map >= 0 ? want_map : where) + by + NMAPS + 1) % (NMAPS + 1));
  }
}

// ---- a step and a frame -----------------------------------------------------------------------------------------------
// A job is cut into small pieces and each core takes the next one when it is ready: core 1 also runs the main loop, so
// it can't be counted on for half. Small chores on the coarse grid are a piece of their own.
enum Job { WALK, SPREAD, BANDS, NJOB };
inline Job job = WALK;
static const int BOXES = 4, CLOSED = 1 << 30;
static const int PIECES[NJOB] = {NCHUNK / BOXES, NPIECE + 1, NBAND / 2 + 1};
inline std::atomic<int> next_piece{CLOSED};
inline uint32_t job_us[NJOB] = {}, chore_us = 0;
inline void do_share(int core) {
  for (int i; (i = next_piece++) < PIECES[job];) {
    if (job == WALK) {
      for (int b = i * BOXES; b < (i + 1) * BOXES; b++) people[b] = (uint16_t) walk(agents + b * CHUNK, people[b], seeds[core]);
    } else if (job == SPREAD) {
      if (i) spread(i - 1, rows[core]);
      else if (steps & 1) sniff();
      else lay_scent(steps / 2 % 4 * 60, steps / 2 % 4 * 60 + 60);
    } else {
      if (i) draw_bands(i * 2 - 2, core);
      else weigh();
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
  const uint32_t t0 = esphome::micros();
  job = j;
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
  job_us[j] = (job_us[j] * 15 + (esphome::micros() - t0)) / 16;
}
inline void step_once() {
  const uint32_t t0 = esphome::micros();
  feed();
  creep();
  if (steps % 8 == 0) govern();
  if (steps % 32 == 0) join_up();
  chore_us = (chore_us * 15 + (esphome::micros() - t0)) / 16;
  together(WALK);
  for (int p = 0; p < NPIECE; p++) {
    memcpy(edges + p * 2 * G, trail + (p * PIECE + RIM) * G, G * 2);
    memcpy(edges + (p * 2 + 1) * G, trail + (p * PIECE + PIECE - 1 + RIM) * G, G * 2);
  }
  together(SPREAD);
  steps++;
}
inline void paint() {
  // Between maps the picture goes dark, and the next run starts there.
  const float was = level;
  if (want_map >= 0) {
    level -= 0.08f;
    if (level <= 0) level = 0, where = want_map, want_map = -1, start_run();
  } else {
    level = std::min(1.0f, level + 0.05f);
  }
  if (level != was) build_look();
  for (int i = 0; i < NINK; i++) {
    fade[i] += std::max(-0.06f, std::min(0.03f, fade_to[i] - fade[i]));
    for (int a = 0; a < 16; a++) amount[i * 16 + a] = (uint8_t) (a * fade[i] * level * 32 / 15 + 0.5f);
  }
  noise_seed = rnd();
  sort_grains();
  together(BANDS);
}
inline uint32_t frames = 0;
#ifdef ESP_PLATFORM
static const uint32_t FRAME_US = 33000;     // 30 frames a second at most
inline void paint_task(void *) {
  uint32_t last = esphome::micros(), rested = last;
  for (;;) {
    const uint32_t now = esphome::micros();
    if (ui_wants || menu || now - last < FRAME_US) {
      vTaskDelay(1);
      rested = esphome::micros();
      continue;
    }
    last = now;
    xSemaphoreTake(mtx, portMAX_DELAY);
    step_once();
    paint();
    frames++;
    xSemaphoreGive(mtx);
    if (esphome::micros() - rested > 200000) vTaskDelay(1), rested = esphome::micros();
  }
}
#endif
inline uint32_t slowest_ms = 0;             // the longest the lettering has kept the main loop, for the log
inline void write() {                       // keeps the lettering and the comparison up to date
  static uint32_t run = 0, drawn_ms = 0, measured_at = 0;
  static bool measured = false;
  static Phase was = GROW;
  static std::string shown;
  const uint32_t now = esphome::millis();
  if (run != run_no) {
    {
      Lock lock;
      run = run_no, drawn = where;
    }
    result = Result(), was = GROW;
    for (int i : {SHARED, APART, P_SHADE, P_WHITE, P_SLIME, P_REAL, P_GREY}) fade[i] = fade_to[i] = 0;
    draw_under();
    over_dirty = true;
  }
  if (was != phase) was = phase, over_dirty = true, measured = false;
  const bool set_beside = phase == COMPARE && drawn < NMAPS && want_map < 0;
  // Measured again and again, as the slime goes on moving. In three parts, so that a touch never waits long.
  static int part = 0;
  if (!set_beside) part = 0;
  else if (part || !measured || steps - measured_at > 250) {
    const uint32_t t0 = now;
    if (part == 0 && !measured) trace_real();
    else if (part <= 1) trace_slime(), part = 1;
    else compare();
    slowest_ms = std::max(slowest_ms, esphome::millis() - t0);
    if (run != run_no) return part = 0, void();
    if (++part < 3) return;
    part = 0, measured = true, measured_at = steps, over_dirty = true;
  }
  const std::string line = state_line();
  if (line != shown && now - drawn_ms > 1000) over_dirty = true;
  for (int i : {SHARED, APART, P_SHADE, P_WHITE, P_SLIME, P_REAL, P_GREY}) fade_to[i] = set_beside ? 1 : 0;
  for (int i : {TITLE, SUB, T_SHADE}) fade_to[i] = 1;
  fade_to[COAST] = 0.55f, fade_to[NAME] = set_beside ? 0.0f : 0.85f, fade_to[SHADE] = set_beside ? 0.0f : 0.7f;
  if (!over_dirty) return;
  over_dirty = false, drawn_ms = now, shown = line;
  draw_over(line);
  slowest_ms = std::max(slowest_ms, esphome::millis() - now);
}
inline void frame() {
  handle_touch();
  const uint32_t now = esphome::millis();
  if (menu) {
    if (now - menu_ms > 60000) return open_menu(false);
    if (!menu_dirty) return;
    menu_dirty = false;
    draw_menu();
#ifdef ESP_PLATFORM
    for (int y = 0; y < H; y += BAND) {     // the painter rests while the menu is up, so its strip is free
      for (int i = 0; i < W * BAND; i++) brushes[0]->strip[i] = swap16(buf[y * W + i]);
      flush(y, BAND, brushes[0]->strip);
    }
#endif
    return;
  }
  write();
#ifndef ESP_PLATFORM
  step_once();
  paint();
  frames++;
#else
  static uint32_t rate_ms = 0, f0 = 0;
  if (now - rate_ms >= 20000) {
    ESP_LOGI("slimemold", "%s: %.1f frames/s, %d agents, %d marks, walk %.1f spread %.1f draw %.1f chores %.1f lettering up to %u ms, internal free %u (largest %u), short of %u, PSRAM free %u KB",
             map_name(where), (frames - f0) * 1000.0f / (now - rate_ms), npeople, (int) mark_at[marks_shown][NBAND], job_us[WALK] / 1000.0f,
             job_us[SPREAD] / 1000.0f, job_us[BANDS] / 1000.0f, chore_us / 1000.0f, (unsigned) slowest_ms, (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned) short_of,
             (unsigned) (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    rate_ms = now, f0 = frames, slowest_ms = 0;
  }
#endif
}
inline void update(const std::string &) {}
inline std::string report() {
  char t[300];
  int found = 0;
  for (int i = 0; i < nfood; i++) found += food[i].found;
  snprintf(t, sizeof t, "map %d phase %d steps %u people %d/%d found %d/%d joined %d tips %d menu %d look %d tour %d metric %d marks %d slime %.0f real %.0f near %d chance %d",
           where, phase, (unsigned) steps, npeople, target, found, nfood, joined, ntips, menu, opt.look, opt.tour, opt.metric,
           (int) mark_at[marks_shown][NBAND], result.km, result.real_km, result.shared, result.chance);
  return t;
}
inline void init() {
  for (Brush *&b : brushes) b = (Brush *) (((uintptr_t) fast_alloc(sizeof(Brush) + 15) + 15) & ~(uintptr_t) 15);
  lut = (uint32_t *) fast_alloc(3 * 256 * 4);
  see = (int32_t *) fast_alloc(256 * 4), go = (int32_t *) fast_alloc(256 * 4);
  edges = (uint16_t *) slow_alloc(NPIECE * 2 * G * 2);
  grains = (uint16_t *) slow_alloc(NBAND * BIN * 2), ngrain = (uint16_t *) fast_alloc(NBAND * 2);
  for (Rows *&r : rows) r = (Rows *) fast_alloc(sizeof(Rows));
  people = (uint16_t *) fast_alloc(NCHUNK * 2);
  agents = (uint32_t *) slow_alloc(NCHUNK * CHUNK * 4);
  source = (int16_t *) slow_alloc(D * D * 2);
  for (uint8_t **p : {&body, &film, &ground, &soil, &bones, &real, &off_by}) *p = (uint8_t *) slow_alloc(D * D);
  for (uint8_t **p : {&fresh, &openc, &mass, &glow}) *p = (uint8_t *) slow_alloc(C * C);
  scent = (float *) slow_alloc(C * C * 4), scent2 = (float *) slow_alloc(C * C * 4);
  if (!buf) buf = (uint16_t *) slow_alloc(W * H * 2);
  line_px = (uint32_t *) slow_alloc(MAXLINE * 4);
  canvas = (uint8_t *) slow_alloc(W * H), under = (uint8_t *) slow_alloc(W * H);
  for (int k = 0; k < 2; k++) marks[k] = (uint32_t *) slow_alloc(MAXMARK * 4), mark_at[k] = (uint32_t *) slow_alloc((NBAND + 1) * 4);
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save v{};
  if (pref.load(&v) && v.magic == MAGIC) {
    opt = v.opt;
    opt.where %= NMAPS + 1, opt.look %= NLOOK, opt.tour &= 1, opt.metric &= 1;
  }
  where = opt.where;
  build_moves();
  build_curves();
  build_inking();
  build_look();
  start_run();
#ifdef ESP_PLATFORM
  mtx = xSemaphoreCreateMutex();
  // The helper first, as the painter calls it at once. It has the main loop's own priority, so the two take turns on
  // core 1: above it, touch would wait for seconds.
  xTaskCreatePinnedToCore(helper_task, "slime2", 4096, nullptr, 1, &helper, 1);
  xTaskCreatePinnedToCore(paint_task, "slime", 6144, nullptr, 1, &painter, 0);
#endif
}

}  // namespace slimemold
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
