// Life Lab: Conway's Game of Life and its relatives, run on the ESP32 itself.
// Five modes, picked from a page that opens on hold:
//   FAMOUS PATTERNS  one pattern at a time from the LifeWiki collection, with its discoverer and year,
//                    the generation and the population; moves on when it has run its course, or on tap.
//   SOUP             a random soup on a torus, run until it settles into ash; then the still lifes and
//                    oscillators it left are coloured by kind and counted.
//   OTHER RULES      Life-like rules (HighLife, Day & Night, Seeds, Brian's Brain, Maze, Coral, Anneal,
//                    Replicator, Morley), each with its own colours and a seed that suits it.
//   AGE COLOURS      Life with each cell coloured by how long it has lived, fading as it dies.
//   GUN BATTLE       glider guns aimed at each other.
// Touch: tap = next pattern / seed, swipe left / right = next / previous, swipe up / down = faster /
// slower, hold = the mode page. The mode and where each mode was are kept across restarts.
//
// The grid is bit-packed (32 cells to a word, one bit of padding at each end of a row for the torus
// wrap) and stepped with a bit-sliced neighbour count, so a 1040 x 800 universe steps in a few ms.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "esphome/core/preferences.h"
#include "lifelab_patterns.h"
#include <cstdio>

namespace lifelab {
using namespace px;

// ---- layout -------------------------------------------------------------------------------------
static const int FY = 60, FH = 360;  // field rows 60..419; header above, footer below
static const int MAXW = 1040, MAXH = 800, MAXWPR = (MAXW + 2 + 31) / 32;
static const int SPEEDS[] = {-10, -5, -2, 1, 2, 4, 8, 16, 32};  // < 0: frames per generation
static const int NSPEED = 9, FRAME_MS = 50;

// ---- rules --------------------------------------------------------------------------------------
struct Rule {
  uint16_t b, s;  // bit k set: born / survives with k live neighbours
  bool gen3;      // three states (Brian's Brain): live cells always pass through one dying step
};
static const Rule LIFE = {1 << 3, (1 << 2) | (1 << 3), false};
inline uint16_t bits(const char *digits) {
  uint16_t m = 0;
  for (; *digits; digits++) m |= 1 << (*digits - '0');
  return m;
}

// ---- universe -----------------------------------------------------------------------------------
// Cell x of a row is bit x + 1. On a torus, bit 0 and bit w + 1 are refreshed before each step with
// the opposite edge; on a bounded universe they stay 0 and a 2-cell band at the edge is cleared after
// each step, so whatever flies off is absorbed.
struct Uni {
  int w = 0, h = 0, wpr = 0;
  bool torus = false;
  uint32_t *cur = nullptr, *nxt = nullptr, *dc = nullptr, *dn = nullptr;  // live and dying planes
  int lo = 0, hi = -1;    // rows of cur that may hold cells
  int nlo = 0, nhi = -1;  // rows of nxt written last time
  uint32_t gen = 0, pop = 0;
};
inline Uni U;
inline uint32_t *zero_row = nullptr;

inline void uni_reset(int w, int h, bool torus) {
  U.w = std::min(w, MAXW), U.h = std::min(h, MAXH), U.torus = torus;
  U.wpr = (U.w + 2 + 31) / 32;
  size_t n = (size_t) MAXWPR * MAXH * 4;
  memset(U.cur, 0, n), memset(U.nxt, 0, n), memset(U.dc, 0, n), memset(U.dn, 0, n);
  U.lo = 0, U.hi = -1, U.nlo = 0, U.nhi = -1, U.gen = 0, U.pop = 0;
}
inline bool cell(int x, int y) {
  if (U.torus) x = (x % U.w + U.w) % U.w, y = (y % U.h + U.h) % U.h;
  else if (x < 0 || y < 0 || x >= U.w || y >= U.h) return false;
  int b = x + 1;
  return (U.cur[y * U.wpr + (b >> 5)] >> (b & 31)) & 1;
}
inline bool dying(int x, int y) {
  int b = x + 1;
  return (U.dc[y * U.wpr + (b >> 5)] >> (b & 31)) & 1;
}
inline void set_cell(int x, int y, bool on = true) {
  if (U.torus) x = (x % U.w + U.w) % U.w, y = (y % U.h + U.h) % U.h;
  else if (x < 2 || y < 2 || x >= U.w - 2 || y >= U.h - 2) return;
  int b = x + 1;
  uint32_t &wd = U.cur[y * U.wpr + (b >> 5)];
  if (on) wd |= 1u << (b & 31);
  else wd &= ~(1u << (b & 31));
  if (on) U.lo = U.hi < U.lo ? y : std::min(U.lo, y), U.hi = std::max(U.hi, y);
}
inline uint32_t count_pop() {
  uint32_t p = 0;
  for (int i = 0; i < U.wpr * U.h; i++) p += __builtin_popcount(U.cur[i]);
  return p;
}

// One generation.
inline void step(const Rule &r) {
  const int W = U.wpr, w = U.w;
  if (U.torus) {
    for (int y = 0; y < U.h; y++) {
      uint32_t *row = U.cur + y * W;
      bool left = (row[w >> 5] >> (w & 31)) & 1, right = row[0] & 2;
      row[0] = (row[0] & ~1u) | (left ? 1u : 0u);
      int b = w + 1;
      if (right) row[b >> 5] |= 1u << (b & 31);
      else row[b >> 5] &= ~(1u << (b & 31));
    }
  }
  int y0, y1;
  if (U.torus) y0 = 0, y1 = U.h - 1;
  else {
    if (U.hi < U.lo) {
      U.gen++;
      return;
    }
    y0 = std::max(0, U.lo - 1), y1 = std::min(U.h - 1, U.hi + 1);
  }
  for (int y = U.nlo; y <= U.nhi; y++)
    if (y < y0 || y > y1) memset(U.nxt + y * W, 0, W * 4);
  const bool life = !r.gen3 && r.b == LIFE.b && r.s == LIFE.s;
  uint8_t bk[9], sk[9];
  int nb = 0, ns = 0;
  for (int k = 0; k <= 8; k++) {
    if (r.b >> k & 1) bk[nb++] = k;
    if (r.s >> k & 1) sk[ns++] = k;
  }
  const int last = w >> 5;
  const uint32_t lastmask = (w & 31) == 31 ? 0xFFFFFFFFu : (2u << (w & 31)) - 1;
  int lo = 1 << 30, hi = -1;
  uint32_t pop = 0;
  for (int y = y0; y <= y1; y++) {
    const uint32_t *A = (y > 0) ? U.cur + (y - 1) * W : (U.torus ? U.cur + (U.h - 1) * W : zero_row);
    const uint32_t *C = U.cur + y * W;
    const uint32_t *B = (y < U.h - 1) ? U.cur + (y + 1) * W : (U.torus ? U.cur : zero_row);
    const uint32_t *D = U.dc + y * W;
    uint32_t *N = U.nxt + y * W, *ND = U.dn + y * W;
    uint32_t any = 0;
    uint32_t ap = 0, cp = 0, bp = 0;  // previous words' top bits
    for (int i = 0; i < W; i++) {
      uint32_t a = A[i], c = C[i], b = B[i];
      uint32_t an = i + 1 < W ? A[i + 1] : 0, cn = i + 1 < W ? C[i + 1] : 0, bn = i + 1 < W ? B[i + 1] : 0;
      uint32_t al = (a << 1) | (ap >> 31), ar = (a >> 1) | (an << 31);
      uint32_t cl = (c << 1) | (cp >> 31), cr = (c >> 1) | (cn << 31);
      uint32_t bl = (b << 1) | (bp >> 31), br = (b >> 1) | (bn << 31);
      ap = a, cp = c, bp = b;
      // bit-sliced count of the 8 neighbours: s0..s3
      uint32_t x1 = al ^ a, s_a = x1 ^ ar, c_a = (al & a) | (ar & x1);
      uint32_t x2 = cl ^ cr, s_b = x2 ^ bl, c_b = (cl & cr) | (bl & x2);
      uint32_t s_c = b ^ br, c_c = b & br;
      uint32_t x3 = s_a ^ s_b, s0 = x3 ^ s_c, k1 = (s_a & s_b) | (s_c & x3);
      uint32_t x4 = c_a ^ c_b, t0 = x4 ^ c_c, t1a = (c_a & c_b) | (c_c & x4);
      uint32_t s1 = t0 ^ k1, t1b = t0 & k1;
      uint32_t s2 = t1a ^ t1b, s3 = t1a & t1b;
      uint32_t res;
      if (life) {
        res = s1 & ~s2 & ~s3 & (s0 | c);
      } else {
        uint32_t born = 0, keep = 0;
        for (int j = 0; j < nb; j++) {
          int k = bk[j];
          born |= ((k & 1) ? s0 : ~s0) & ((k & 2) ? s1 : ~s1) & ((k & 4) ? s2 : ~s2) & ((k & 8) ? s3 : ~s3);
        }
        for (int j = 0; j < ns; j++) {
          int k = sk[j];
          keep |= ((k & 1) ? s0 : ~s0) & ((k & 2) ? s1 : ~s1) & ((k & 4) ? s2 : ~s2) & ((k & 8) ? s3 : ~s3);
        }
        if (r.gen3) {
          res = (c & keep) | (~c & ~D[i] & born);
          ND[i] = c & ~keep;
        } else {
          res = (c & keep) | (~c & born);
        }
      }
      N[i] = res;
    }
    N[0] &= ~1u;
    N[last] &= lastmask;
    for (int i = last + 1; i < W; i++) N[i] = 0;
    if (r.gen3) {
      ND[0] &= ~1u;
      ND[last] &= lastmask;
      for (int i = last + 1; i < W; i++) ND[i] = 0;
    }
    if (!U.torus) {  // absorbing band
      if (y < 2 || y >= U.h - 2) memset(N, 0, W * 4);
      else {
        N[0] &= ~6u;  // cells 0, 1
        for (int x = w - 2; x < w; x++) N[(x + 1) >> 5] &= ~(1u << ((x + 1) & 31));
      }
    }
    for (int i = 0; i < W; i++) {
      any |= N[i];
      pop += __builtin_popcount(N[i]);
    }
    if (any) lo = std::min(lo, y), hi = std::max(hi, y);
  }
  std::swap(U.cur, U.nxt);
  if (r.gen3) std::swap(U.dc, U.dn);
  U.nlo = y0, U.nhi = y1;  // nxt now holds the old rows y0..y1 at most
  U.lo = hi >= 0 ? lo : 0, U.hi = hi;
  U.pop = pop;
  U.gen++;
}

// ---- patterns -----------------------------------------------------------------------------------
// Decodes an RLE body and calls put(x, y) for each live cell.
template <class F> inline void rle_cells(const char *s, F put) {
  int x = 0, y = 0, n = 0;
  for (; *s && *s != '!'; s++) {
    char ch = *s;
    if (ch >= '0' && ch <= '9') {
      n = n * 10 + (ch - '0');
      continue;
    }
    int k = n ? n : 1;
    n = 0;
    if (ch == 'b' || ch == '.') x += k;
    else if (ch == '$') y += k, x = 0;
    else if (ch == 'o' || ch == 'A') {
      for (int i = 0; i < k; i++) put(x + i, y);
      x += k;
    }
  }
}
// rot: bit 0 mirror x, bit 1 mirror y, bit 2 swap axes (applied last). Places the top-left at (ox, oy).
inline void place(const char *rle, int w, int h, int ox, int oy, int rot) {
  rle_cells(rle, [&](int x, int y) {
    if (rot & 1) x = w - 1 - x;
    if (rot & 2) y = h - 1 - y;
    if (rot & 4) std::swap(x, y);
    set_cell(ox + x, oy + y);
  });
}
inline void place(const RleData &p, int ox, int oy, int rot = 0) { place(p.rle, p.w, p.h, ox, oy, rot); }
inline int rot_w(const RleData &p, int rot) { return (rot & 4) ? p.h : p.w; }
inline int rot_h(const RleData &p, int rot) { return (rot & 4) ? p.w : p.h; }

// ---- census of the ash ----------------------------------------------------------------------------
struct Obj {
  const char *name, *rle;
  uint8_t period;
  uint32_t col;
};
static const Obj OBJS[] = {
    {"BLOCK", "2o$2o!", 1, 0xe8c547},      {"BEEHIVE", "b2o$o2bo$b2o!", 1, 0xf08a3c},
    {"BLINKER", "3o!", 2, 0x5cc8f0},       {"LOAF", "b2o$o2bo$bobo$2bo!", 1, 0xd5664f},
    {"BOAT", "2o$obo$bo!", 1, 0x7fd67a},   {"SHIP", "2o$obo$b2o!", 1, 0x3fae8c},
    {"TUB", "bo$obo$bo!", 1, 0xc9a2f0},    {"POND", "b2o$o2bo$o2bo$b2o!", 1, 0x6f8ff5},
    {"GLIDER", "bo$2bo$3o!", 4, 0xffffff}, {"TOAD", "b3o$3o!", 2, 0xf06fb0},
    {"BEACON", "2o$2o$2b2o$2b2o!", 2, 0xa8e05a},  {"BARGE", "bo$obo$bobo$2bo!", 1, 0x9c7cd8},
    {"LONG BOAT", "2o$obo$bobo$2bo!", 1, 0x4fc0b0}, {"MANGO", "b2o$o2bo$bo2bo$2b2o!", 1, 0xe09a6a},
    {"SNAKE", "2obo$ob2o!", 1, 0x8fb0c0},
};
static const int NOBJ = sizeof(OBJS) / sizeof(OBJS[0]);
static const uint8_t OTHER = 254;
struct Canon {
  uint8_t w, h, obj;
  uint64_t m;
};
inline Canon canon[200];
inline int ncanon = 0;
inline uint64_t shape_mask(const uint8_t *g, int gw, int x0, int y0, int w, int h, int rot) {
  // rot as in place(); the result is w' x h' row-major in the low bits
  int ow = (rot & 4) ? h : w;
  uint64_t m = 0;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      if (!g[(y0 + y) * gw + x0 + x]) continue;
      int tx = (rot & 1) ? w - 1 - x : x, ty = (rot & 2) ? h - 1 - y : y;
      if (rot & 4) std::swap(tx, ty);
      m |= 1ull << (ty * ow + tx);
    }
  return m;
}
inline void add_canon(uint8_t w, uint8_t h, uint64_t m, uint8_t obj) {
  for (int i = 0; i < ncanon; i++)
    if (canon[i].w == w && canon[i].h == h && canon[i].m == m) return;
  if (ncanon < 200) canon[ncanon++] = {w, h, obj, m};
}
// Every phase and orientation of every object, found by running each on a little grid.
inline void build_canon() {
  static const int G = 14;
  uint8_t g[G * G], t[G * G];
  for (int o = 0; o < NOBJ; o++) {
    memset(g, 0, sizeof g);
    rle_cells(OBJS[o].rle, [&](int x, int y) { g[(y + 5) * G + x + 5] = 1; });
    for (int ph = 0; ph < OBJS[o].period; ph++) {
      int x0 = G, y0 = G, x1 = -1, y1 = -1;
      for (int y = 0; y < G; y++)
        for (int x = 0; x < G; x++)
          if (g[y * G + x]) x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
      int w = x1 - x0 + 1, h = y1 - y0 + 1;
      for (int rot = 0; rot < 8; rot++)
        add_canon((rot & 4) ? h : w, (rot & 4) ? w : h, shape_mask(g, G, x0, y0, w, h, rot), o);
      memset(t, 0, sizeof t);
      for (int y = 1; y < G - 1; y++)
        for (int x = 1; x < G - 1; x++) {
          int n = 0;
          for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) n += (dx || dy) && g[(y + dy) * G + x + dx];
          t[y * G + x] = n == 3 || (n == 2 && g[y * G + x]);
        }
      memcpy(g, t, sizeof g);
    }
  }
}
inline uint8_t *label = nullptr;  // per cell of a torus universe: 0 none, 1 + object, OTHER
inline int16_t *stk = nullptr;    // flood fill stack (x, y pairs)
inline int16_t *comp = nullptr;   // cells of the current component, relative to its first cell
inline uint16_t census[NOBJ + 1];
inline int census_other = 0;
// Labels every 8-connected group of live cells on the torus with the object it matches.
inline void take_census() {
  const int w = U.w, h = U.h, cap = 4096;
  memset(label, 0, w * h);
  memset(census, 0, sizeof census);
  census_other = 0;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      if (label[y * w + x] || !cell(x, y)) continue;
      // flood fill with positions relative to (x, y), so a group across the wrap stays whole
      int sp = 0, nc = 0, mx0 = 0, my0 = 0, mx1 = 0, my1 = 0;
      label[y * w + x] = OTHER;
      stk[sp++] = 0, stk[sp++] = 0;
      while (sp) {
        int ry = stk[--sp], rx = stk[--sp];
        if (nc < cap) comp[2 * nc] = rx, comp[2 * nc + 1] = ry;
        nc++;
        mx0 = std::min(mx0, rx), mx1 = std::max(mx1, rx), my0 = std::min(my0, ry), my1 = std::max(my1, ry);
        for (int dy = -1; dy <= 1; dy++)
          for (int dx = -1; dx <= 1; dx++) {
            if (!dx && !dy) continue;
            int ax = ((x + rx + dx) % w + w) % w, ay = ((y + ry + dy) % h + h) % h;
            if (label[ay * w + ax] || !cell(ax, ay)) continue;
            label[ay * w + ax] = OTHER;
            if (sp < 2 * cap - 2) stk[sp++] = rx + dx, stk[sp++] = ry + dy;
          }
      }
      int bw = mx1 - mx0 + 1, bh = my1 - my0 + 1;
      uint8_t found = OTHER;
      if (nc <= cap && bw <= 8 && bh <= 8) {
        uint64_t m = 0;
        for (int i = 0; i < nc; i++) m |= 1ull << ((comp[2 * i + 1] - my0) * bw + comp[2 * i] - mx0);
        for (int i = 0; i < ncanon; i++)
          if (canon[i].w == bw && canon[i].h == bh && canon[i].m == m) {
            found = canon[i].obj + 1;
            break;
          }
      }
      if (found == OTHER) census_other++;
      else census[found - 1]++;
      if (found != OTHER)
        for (int i = 0; i < nc && i < cap; i++) {
          int ax = ((x + comp[2 * i]) % w + w) % w, ay = ((y + comp[2 * i + 1]) % h + h) % h;
          label[ay * w + ax] = found;
        }
    }
}

// ---- famous patterns ------------------------------------------------------------------------------
struct Famous {
  const char *name, *who;
  int16_t year;
  const char *kind;
  const RleData *p;
  int8_t cp;       // pixels per cell; -2 = two cells per pixel
  bool torus;      // spaceships run on a torus the size of the view
  uint8_t rot;     // orientation (see place())
  int8_t ax, ay;   // where the pattern's centre goes, percent of the view
  int32_t run;     // generations shown
  int8_t spd;      // speed index into SPEEDS
  uint32_t col;
};
// Discoverers and years follow LifeWiki. 0 = year not shown.
static const Famous FAMOUS[] = {
    {"GOSPER GLIDER GUN", "BILL GOSPER", 1970, "GUN  PERIOD 30", &P_GOSPERGLIDERGUN, 3, false, 0, 22, 14, 1500, 4, 0xf2a14a},
    {"R-PENTOMINO", "JOHN CONWAY", 1969, "METHUSELAH  LIFESPAN 1103", &P_RPENTOMINO, 1, false, 0, 50, 50, 1160, 4, 0x8fe07a},
    {"LIGHTWEIGHT SPACESHIP", "JOHN CONWAY", 1970, "SPACESHIP  SPEED C/2", &P_LWSS, 8, true, 0, 30, 50, 600, 2, 0x6fd3f5},
    {"PULSAR", "JOHN CONWAY", 1970, "OSCILLATOR  PERIOD 3", &P_PULSAR, 8, true, 0, 50, 50, 240, 1, 0xc59cf5},
    {"PUFFER 1", "BILL GOSPER", 1971, "PUFFER  SPEED C/2", &P_PUFFER1, 1, false, 0, 50, 92, 900, 4, 0xf27aa8},
    {"ACORN", "CHARLES CORDERMAN", 1971, "METHUSELAH  LIFESPAN 5206", &P_ACORN, 1, false, 0, 50, 50, 5260, 5, 0x8fe07a},
    {"COPPERHEAD", "ZDR", 2016, "SPACESHIP  SPEED C/10", &P_COPPERHEAD, 8, true, 0, 50, 70, 900, 3, 0x6fd3f5},
    {"SIMKIN GLIDER GUN", "MICHAEL SIMKIN", 2015, "GUN  PERIOD 120", &P_SIMKINGLIDERGUN, 3, false, 0, 80, 20, 2400, 4, 0xf2a14a},
    {"PENTADECATHLON", "JOHN CONWAY", 1970, "OSCILLATOR  PERIOD 15", &P_PENTADECATHLON, 8, true, 0, 50, 50, 300, 2, 0xc59cf5},
    {"DIEHARD", "", 0, "METHUSELAH  VANISHES AT 130", &P_DIEHARD, 6, false, 0, 50, 50, 140, 2, 0x8fe07a},
    {"SIR ROBIN", "ADAM P. GOUCHER, TOM ROKICKI", 2018, "KNIGHTSHIP  SPEED (2,1)C/6", &P_SIRROBIN, 2, true, 0, 50, 50, 1800, 4, 0x6fd3f5},
    {"BLINKER PUFFER 1", "ROBERT WAINWRIGHT", 1984, "PUFFER  SPEED C/2", &P_BLINKERPUFFER1, 2, false, 0, 92, 50, 700, 3, 0xf27aa8},
    {"RABBITS", "ANDREW TREVORROW", 1986, "METHUSELAH  LIFESPAN 17331", &P_RABBITS, 1, false, 0, 50, 50, 17400, 7, 0x8fe07a},
    {"WEEKENDER", "DAVID EPPSTEIN", 2000, "SPACESHIP  SPEED 2C/7", &P_WEEKENDER, 6, true, 0, 50, 50, 840, 3, 0x6fd3f5},
    {"QUEEN BEE SHUTTLE", "BILL GOSPER", 1970, "OSCILLATOR  PERIOD 30", &P_QUEENBEESHUTTLE, 6, true, 0, 50, 50, 600, 3, 0xc59cf5},
    {"BREEDER 1", "BILL GOSPER", 1971, "BREEDER  QUADRATIC GROWTH", &P_BREEDER1, -2, false, 0, 40, 50, 700, 4, 0xf27aa8},
    {"LOAFER", "JOSH BALL", 2013, "SPACESHIP  SPEED C/7", &P_LOAFER, 8, true, 0, 50, 50, 1120, 3, 0x6fd3f5},
    {"SWITCH ENGINE", "CHARLES CORDERMAN", 1971, "METHUSELAH  LIFESPAN 3911", &P_SWITCHENGINE, 1, false, 0, 50, 50, 3960, 5, 0x8fe07a},
    {"SPIDER", "DAVID BELL", 1997, "SPACESHIP  SPEED C/5", &P_SPIDER, 5, true, 0, 50, 50, 800, 3, 0x6fd3f5},
    {"NEW GUN 1", "BILL GOSPER", 1971, "GUN  PERIOD 46", &P_NEWGUN1, 3, false, 0, 22, 30, 1800, 4, 0xf2a14a},
    {"LIDKA", "ANDRZEJ OKRASINSKI, DAVID BELL", 0, "METHUSELAH  LIFESPAN 29055", &P_LIDKA, 1, false, 0, 50, 50, 29100, 8, 0x8fe07a},
    {"CANADA GOOSE", "JASON SUMMERS", 1999, "SPACESHIP  SPEED C/4 DIAGONAL", &P_CANADAGOOSE, 6, true, 0, 50, 50, 960, 3, 0x6fd3f5},
    {"MAX", "TIM COE", 1995, "SPACEFILLER", &P_MAX, 1, false, 0, 50, 50, 340, 3, 0xf27aa8},
    {"GLIDER", "RICHARD K. GUY", 1969, "SPACESHIP  SPEED C/4 DIAGONAL", &P_GLIDER, 8, true, 0, 50, 50, 720, 2, 0x6fd3f5},
};
static const int NFAMOUS = sizeof(FAMOUS) / sizeof(FAMOUS[0]);

// ---- other rules ----------------------------------------------------------------------------------
enum Seed : uint8_t { SEED_SOUP, SEED_PATCH, SEED_SPECK, SEED_REPLICATOR };
struct Kind {
  const char *name, *b, *s;
  bool gen3;
  Seed seed;
  uint8_t density;  // percent
  int16_t patch;    // side of a centred random patch (SEED_PATCH)
  uint32_t bg, live, dying;
  int32_t run;
  int8_t spd;
  int8_t cp;  // pixels per cell
};
static const Kind KINDS[] = {
    {"HIGHLIFE", "36", "23", false, SEED_REPLICATOR, 0, 0, 0x070a10, 0xf5a54a, 0, 1500, 3, 3},
    {"DAY AND NIGHT", "3678", "34678", false, SEED_SOUP, 50, 0, 0x0b1230, 0xf3e3a6, 0, 1500, 3, 2},
    {"SEEDS", "2", "", false, SEED_SPECK, 0, 0, 0x060609, 0x7df0c0, 0, 400, 2, 2},
    {"BRIAN'S BRAIN", "2", "", true, SEED_PATCH, 30, 60, 0x05070d, 0xeaf4ff, 0x2f63c8, 1200, 3, 2},
    {"MAZE", "3", "12345", false, SEED_PATCH, 35, 16, 0x0a0807, 0xd9b36c, 0, 700, 3, 2},
    {"CORAL", "3", "45678", false, SEED_PATCH, 35, 44, 0x04121a, 0xf08a7a, 0, 900, 3, 2},
    {"ANNEAL", "4678", "35678", false, SEED_SOUP, 50, 0, 0x101820, 0x9fd6ff, 0, 1200, 3, 2},
    {"REPLICATOR", "1357", "1357", false, SEED_SPECK, 0, 0, 0x07060c, 0xd08cf5, 0, 520, 2, 2},
    {"MORLEY", "368", "245", false, SEED_SOUP, 20, 0, 0x080c08, 0xb8f06a, 0, 900, 3, 3},
};
static const int NKINDS = sizeof(KINDS) / sizeof(KINDS[0]);

// ---- age colours ------------------------------------------------------------------------------------
struct Palette {
  const char *name;
  uint32_t bg, stops[5];  // newborn .. oldest
};
static const Palette PALETTES[] = {
    {"EMBER", 0x07050a, {0xfff4c2, 0xffc24a, 0xf0702f, 0xc8344e, 0x8a3a9a}},
    {"SEA", 0x03080e, {0xe8fbff, 0x7fe3e8, 0x2aa6c8, 0x2f6fd0, 0x4a4ab8}},
    {"MOSS", 0x060805, {0xf6ffd8, 0xc5e86a, 0x6fbf4a, 0x2f9a6a, 0x2a6a6a}},
};
static const int NPAL = sizeof(PALETTES) / sizeof(PALETTES[0]);
static const int FADE = 12;  // generations a dead cell takes to fade out
inline uint8_t *age = nullptr, *fade = nullptr;
inline uint16_t age_lut[256], fade_lut[NPAL][FADE + 1];

// ---- gun battles -----------------------------------------------------------------------------------
struct Piece {
  const RleData *p;
  int16_t x, y;  // top-left in the view, in cells
  uint8_t rot;
};
struct Battle {
  const char *name, *sub;
  Piece pc[4];
  int8_t n;
  int8_t cp;
  int32_t run;
  int8_t spd;
};
// Two Gosper guns, placed by a search over offsets on the PC so that each shows a different outcome.
static const Battle BATTLES[] = {
    {"HEAD ON", "GLIDERS CANCEL", {{&P_GOSPERGLIDERGUN, 8, 8, 0}, {&P_GOSPERGLIDERGUN, 172, 168, 3}}, 2, 2, 1200, 4},
    {"WRECK", "BOTH GUNS DESTROYED", {{&P_GOSPERGLIDERGUN, 8, 8, 0}, {&P_GOSPERGLIDERGUN, 190, 163, 3}}, 2, 2, 1600, 4},
    {"CROSSFIRE", "STREAMS CANCEL", {{&P_GOSPERGLIDERGUN, 8, 8, 0}, {&P_GOSPERGLIDERGUN, 187, 7, 1}}, 2, 2, 1200, 4},
    {"LAST GUN", "ONE GUN DESTROYED", {{&P_GOSPERGLIDERGUN, 8, 8, 0}, {&P_GOSPERGLIDERGUN, 176, 27, 1}}, 2, 2, 1800, 4},
    {"TWOGUN", "V. EVERETT BOYER, DOUG PETRIE", {{&P_TWOGUN, 40, 40, 0}}, 1, 2, 1500, 4},
};
static const int NBATTLES = sizeof(BATTLES) / sizeof(BATTLES[0]);

// ---- state ----------------------------------------------------------------------------------------
enum Mode : uint8_t { FAMOUS_M, SOUP_M, RULES_M, AGE_M, BATTLE_M, NMODES };
static const char *MODE_NAMES[NMODES] = {"FAMOUS PATTERNS", "SOUP", "OTHER RULES", "AGE COLOURS", "GUN BATTLE"};
static const uint32_t MODE_COLS[NMODES] = {0xf2a14a, 0xe8c547, 0xd08cf5, 0xf0702f, 0x6fd3f5};
struct Save {
  uint32_t magic;
  uint8_t mode, famous, kind, pal, battle, pad[3];
};
static const uint32_t MAGIC = 0x4C1FE001u;
inline esphome::ESPPreferenceObject pref;
inline Mode mode = FAMOUS_M;
inline int idx[NMODES] = {0, 0, 0, 0, 0};
inline int spd = 3, cpx = 2;  // speed index, pixels per cell
inline int vx = 0, vy = 0, vw = 240, vh = 180;  // view origin and size in cells
inline Rule rule = LIFE;
inline uint16_t c_bg, c_live, c_dying, c_band;
inline bool menu = false, done = false;
inline uint32_t done_ms = 0, frame_no = 0, soup_no = 0;
inline int32_t run_gens = 0;
inline int slow = 0;  // frames since the last generation at slow speeds
// soup
static const int HIST = 512;
inline uint32_t pop_hist[HIST];
inline bool settled = false;
inline uint32_t settled_gen = 0;
inline uint8_t soup_density = 37;
// age mode
inline uint32_t age_quiet = 0;

inline void save() {
  Save s{};
  s.magic = MAGIC, s.mode = mode, s.famous = idx[FAMOUS_M], s.kind = idx[RULES_M], s.pal = idx[AGE_M],
  s.battle = idx[BATTLE_M];
  pref.save(&s);
}
inline void load() {
  Save s{};
  if (!pref.load(&s) || s.magic != MAGIC) return;
  mode = (Mode) (s.mode < NMODES ? s.mode : 0);
  idx[FAMOUS_M] = s.famous % NFAMOUS, idx[RULES_M] = s.kind % NKINDS, idx[AGE_M] = s.pal % NPAL;
  idx[BATTLE_M] = s.battle % NBATTLES;
}

// ---- scenes ---------------------------------------------------------------------------------------
inline void set_view(int cp, bool torus, int margin = 40) {
  cpx = cp;
  vw = cp > 0 ? 480 / cp : 480 * -cp;
  vh = cp > 0 ? FH / cp : FH * -cp;
  if (torus) uni_reset(vw, vh, true), vx = vy = 0;
  else uni_reset(vw + 2 * margin, vh + 2 * margin, false), vx = vy = margin;
}
inline void random_fill(int x0, int y0, int w, int h, int pct) {
  for (int y = y0; y < y0 + h; y++)
    for (int x = x0; x < x0 + w; x++)
      if ((int) (rnd() % 100) < pct) set_cell(x, y);
}
inline void start_scene() {
  done = false, settled = false, slow = 0;
  memset(pop_hist, 0, sizeof pop_hist);
  rule = LIFE;
  c_bg = hex(0x05070b), c_band = hex(0x0e121a), c_dying = 0;
  switch (mode) {
    case FAMOUS_M: {
      const Famous &f = FAMOUS[idx[FAMOUS_M]];
      set_view(f.cp, f.torus);
      int pw = rot_w(*f.p, f.rot), ph = rot_h(*f.p, f.rot);
      place(*f.p, vx + vw * f.ax / 100 - pw / 2, vy + vh * f.ay / 100 - ph / 2, f.rot);
      run_gens = f.run, spd = f.spd, c_live = hex(f.col);
      break;
    }
    case SOUP_M: {
      set_view(2, true);
      soup_no++;
      soup_density = 30 + rnd() % 21;
      random_fill(0, 0, vw, vh, soup_density);
      run_gens = 30000, spd = 6, c_live = hex(0xe6e1d0);
      break;
    }
    case RULES_M: {
      const Kind &k = KINDS[idx[RULES_M]];
      set_view(k.cp, true);
      rule = {bits(k.b), bits(k.s), k.gen3};
      c_bg = hex(k.bg), c_live = hex(k.live), c_dying = hex(k.dying);
      switch (k.seed) {
        case SEED_SOUP: random_fill(0, 0, vw, vh, k.density); break;
        case SEED_PATCH: random_fill(vw / 2 - k.patch / 2, vh / 2 - k.patch / 2, k.patch, k.patch, k.density); break;
        case SEED_SPECK:  // a few cells near the middle
          for (int i = 0; i < 4; i++) set_cell(vw / 2 + (int) (rnd() % 4), vh / 2 + (int) (rnd() % 4));
          break;
        case SEED_REPLICATOR: place(P_REPLICATOR, vw / 2 - 2, vh / 2 - 2); break;
      }
      run_gens = k.run, spd = k.spd;
      break;
    }
    case AGE_M: {
      set_view(3, true);
      random_fill(0, 0, vw, vh, 33);
      memset(age, 0, vw * vh), memset(fade, 0, vw * vh);
      run_gens = 0x7FFFFFFF, spd = 2, age_quiet = 0;
      const Palette &p = PALETTES[idx[AGE_M]];
      c_bg = hex(p.bg), c_live = hex(p.stops[0]);
      for (int a = 0; a < 256; a++) {  // ages 1..255 spread over the stops on a log-ish scale
        float t = std::min(1.0f, logf(1.0f + a) / logf(256.0f)) * 4.0f;
        int k = std::min(3, (int) t);
        age_lut[a] = mix(hex(p.stops[k]), hex(p.stops[k + 1]), t - k);
      }
      for (int f = 0; f <= FADE; f++) fade_lut[idx[AGE_M]][f] = mix(c_bg, hex(p.stops[3]), f * 0.45f / FADE);
      break;
    }
    case BATTLE_M: {
      const Battle &b = BATTLES[idx[BATTLE_M]];
      set_view(b.cp, false);
      for (int i = 0; i < b.n; i++) place(*b.pc[i].p, vx + b.pc[i].x, vy + b.pc[i].y, b.pc[i].rot);
      run_gens = b.run, spd = b.spd, c_live = hex(0xf2c46a);
      break;
    }
    default: break;
  }
  U.pop = count_pop();
}
inline int count_of(int m) {
  switch (m) {
    case FAMOUS_M: return NFAMOUS;
    case RULES_M: return NKINDS;
    case AGE_M: return NPAL;
    case BATTLE_M: return NBATTLES;
    default: return 1;
  }
}
inline void next(int d) {
  int n = count_of(mode);
  idx[mode] = ((idx[mode] + d) % n + n) % n;
  start_scene();
}

// Ages: newborn cells start at 1 and count up; a cell that dies starts fading.
inline void update_age() {
  const int w = U.w, h = U.h;
  for (int y = 0; y < h; y++) {
    const uint32_t *row = U.cur + y * U.wpr;
    uint8_t *a = age + y * w, *f = fade + y * w;
    for (int x = 0; x < w; x++) {
      int b = x + 1;
      if ((row[b >> 5] >> (b & 31)) & 1) {
        if (a[x] < 255) a[x]++;
        f[x] = 0;
      } else {
        if (a[x]) f[x] = FADE;
        else if (f[x]) f[x]--;
        a[x] = 0;
      }
    }
  }
}
// Population period over the last 240 generations: 0 if none of 1..30.
inline int pop_period() {
  if (U.gen < 300) return 0;
  for (int p = 1; p <= 30; p++) {
    bool ok = true;
    for (int t = 0; t < 240 && ok; t++) ok = pop_hist[(U.gen - t) % HIST] == pop_hist[(U.gen - t - p) % HIST];
    if (ok) return p;
  }
  return 0;
}
inline void after_step() {
  pop_hist[U.gen % HIST] = U.pop;
  if (mode == AGE_M) {
    update_age();
    // keep it alive: when it has settled, drop a fresh random patch somewhere
    if (U.gen % 50 == 0 && pop_period()) {
      int s = 18 + rnd() % 14;
      random_fill(rnd() % U.w, rnd() % U.h, s, s, 40);
    }
  }
  if (mode == SOUP_M && !settled && U.gen % 10 == 0 && (pop_period() || U.gen >= (uint32_t) run_gens - 1)) {
    settled = true, settled_gen = U.gen;
    take_census();
    spd = 2;
  }
  if (mode == SOUP_M && settled) take_census();
}

// ---- drawing --------------------------------------------------------------------------------------
inline void num(char *s, uint32_t v) {  // 12345 -> "12,345"
  char t[16];
  int n = snprintf(t, sizeof t, "%u", (unsigned) v), j = 0;
  for (int i = 0; i < n; i++) {
    if (i && (n - i) % 3 == 0) s[j++] = ',';
    s[j++] = t[i];
  }
  s[j] = 0;
}
inline uint16_t cell_colour(int x, int y, bool on) {
  if (mode == AGE_M) {
    int i = y * U.w + x;
    return on ? age_lut[age[i]] : (fade[i] ? fade_lut[idx[AGE_M]][fade[i]] : c_bg);
  }
  if (on) {
    if (mode == SOUP_M && settled) {
      uint8_t l = label[y * U.w + x];
      return l && l != OTHER ? hex(OBJS[l - 1].col) : hex(0x6a6f7a);
    }
    return c_live;
  }
  if (rule.gen3 && dying(x, y)) return c_dying;
  return c_bg;
}
inline void draw_field() {
  static uint16_t line[480];
  if (cpx < 0) {  // two cells to a pixel: brightness by how many of the four are alive
    uint16_t lv[5];
    for (int k = 0; k <= 4; k++) lv[k] = mix(c_bg, c_live, k == 0 ? 0 : 0.45f + 0.1375f * k);
    for (int py = 0; py < FH; py++) {
      int y = vy + py * 2;
      for (int px_ = 0; px_ < 480; px_++) {
        int x = vx + px_ * 2;
        int n = cell(x, y) + cell(x + 1, y) + cell(x, y + 1) + cell(x + 1, y + 1);
        line[px_] = lv[n];
      }
      memcpy(buf + (FY + py) * 480, line, 960);
    }
    return;
  }
  const int cp = cpx, gap = cp >= 4 ? 1 : 0;
  for (int cy = 0; cy < vh; cy++) {
    int y = vy + cy;
    const uint32_t *row = U.cur + y * U.wpr;
    bool anylive = false;
    for (int cx = 0; cx < vw; cx++) {
      int x = vx + cx, b = x + 1;
      bool on = (row[b >> 5] >> (b & 31)) & 1;
      uint16_t c = (on || mode == AGE_M || rule.gen3) ? cell_colour(x, y, on) : c_bg;
      anylive |= c != c_bg;
      uint16_t *o = line + cx * cp;
      for (int k = 0; k < cp; k++) o[k] = c;
      if (gap && c != c_bg) o[cp - 1] = c_bg;
    }
    uint16_t *dst = buf + (FY + cy * cp) * 480;
    for (int k = 0; k < cp; k++, dst += 480) {
      if (gap && k == cp - 1 && anylive) {
        for (int i = 0; i < 480; i++) dst[i] = c_bg;
      } else memcpy(dst, line, 960);
    }
  }
  for (int y = FY + vh * cp; y < FY + FH; y++)
    for (int i = 0; i < 480; i++) buf[y * 480 + i] = c_bg;
}
inline void speed_text(char *s) {
  int v = SPEEDS[spd];
  snprintf(s, 24, "%d GEN/S", v < 0 ? 1000 / FRAME_MS / -v : 1000 / FRAME_MS * v);
}
inline void draw_bands() {
  rect(0, 0, 480, FY, c_band);
  rect(0, FY + FH, 480, 480 - FY - FH, c_band);
  hline(0, FY - 1, 480, mix(c_band, 0xFFFF, 0.08f));
  hline(0, FY + FH, 480, mix(c_band, 0xFFFF, 0.08f));
  const uint16_t white = hex(0xf0f0f0), grey = hex(0x9aa0aa), dim = hex(0x6c7380);
  char a[64], b[24], c[24], sp[24];
  speed_text(sp);
  num(b, U.gen), num(c, U.pop);
  snprintf(a, sizeof a, "GEN %s   POP %s", b, c);
  switch (mode) {
    case FAMOUS_M: {
      const Famous &f = FAMOUS[idx[FAMOUS_M]];
      text(12, 9, f.name, white, 3);
      char w[64];
      if (f.who[0] && f.year) snprintf(w, sizeof w, "%s  %d", f.who, f.year);
      else snprintf(w, sizeof w, "%s", f.who);
      text(12, 38, w, grey, 2);
      text(12, 430, a, white, 2);
      text(480 - 12 - text_width(sp, 2), 430, sp, dim, 2);
      text(12, 456, f.kind, hex(f.col), 2);
      break;
    }
    case SOUP_M: {
      char t[32];
      snprintf(t, sizeof t, "SOUP %u", (unsigned) soup_no);
      text(12, 9, t, white, 3);
      if (!settled) {
        snprintf(t, sizeof t, "TORUS %dX%d  %d%%", U.w, U.h, soup_density);
        text(12, 38, t, grey, 2);
        text(12, 430, a, white, 2);
        text(480 - 12 - text_width(sp, 2), 430, sp, dim, 2);
        text(12, 456, "RUNNING TO ASH", dim, 2);
      } else {
        char g[24];
        num(g, settled_gen);
        snprintf(t, sizeof t, "ASH AT GEN %s", g);
        text(480 - 12 - text_width(t, 2), 14, t, grey, 2);
        snprintf(t, sizeof t, "POP %s", c);
        text(480 - 12 - text_width(t, 2), 38, t, dim, 2);
        // census: the commonest kinds, three to a row in the footer and two more in the header
        int order[NOBJ], n = 0;
        for (int i = 0; i < NOBJ; i++)
          if (census[i]) order[n++] = i;
        std::sort(order, order + n, [](int x, int y) { return census[x] > census[y]; });
        int slot = 0;
        for (int i = 0; i < n && slot < 9; i++, slot++) {
          int col = slot % 3, rowi = slot / 3;
          int x = 8 + col * 158, y = 424 + rowi * 18;
          if (rowi == 2) y = 460;
          if (y > 466) break;
          rect(x, y + 2, 10, 10, hex(OBJS[order[i]].col));
          snprintf(t, sizeof t, "%s %d", OBJS[order[i]].name, census[order[i]]);
          text(x + 14, y + 2, t, white, 1 + (text_width(t, 2) <= 140));
        }
        if (census_other && slot < 9) {
          int col = slot % 3, rowi = slot / 3, x = 8 + col * 158, y = rowi == 2 ? 460 : 424 + rowi * 18;
          rect(x, y + 2, 10, 10, hex(0x6a6f7a));
          snprintf(t, sizeof t, "OTHER %d", census_other);
          text(x + 14, y + 2, t, grey, 2);
        }
      }
      break;
    }
    case RULES_M: {
      const Kind &k = KINDS[idx[RULES_M]];
      text(12, 9, k.name, hex(k.live), 3);
      char t[40];
      snprintf(t, sizeof t, "B%s/S%s%s", k.b, k.s, k.gen3 ? "/C3" : "");
      text(12, 38, t, grey, 2);
      text(12, 430, a, white, 2);
      text(480 - 12 - text_width(sp, 2), 430, sp, dim, 2);
      static const char *SEEDS[] = {"RANDOM SOUP", "RANDOM PATCH", "FEW CELLS", "REPLICATOR"};
      text(12, 456, SEEDS[k.seed], dim, 2);
      break;
    }
    case AGE_M: {
      const Palette &p = PALETTES[idx[AGE_M]];
      text(12, 9, "AGE COLOURS", hex(p.stops[1]), 3);
      text(12, 38, p.name, grey, 2);
      text(12, 430, a, white, 2);
      text(480 - 12 - text_width(sp, 2), 430, sp, dim, 2);
      // key: newborn .. old
      int x0 = 12;
      text(x0, 456, "NEW", dim, 2);
      for (int i = 0; i < 160; i++) vline(x0 + 44 + i, 456, 14, age_lut[std::min(255, i * 255 / 159)]);
      text(x0 + 212, 456, "OLD", dim, 2);
      break;
    }
    case BATTLE_M: {
      const Battle &bt = BATTLES[idx[BATTLE_M]];
      text(12, 9, bt.name, white, 3);
      text(12, 38, bt.sub, grey, 2);
      text(12, 430, a, white, 2);
      text(480 - 12 - text_width(sp, 2), 430, sp, dim, 2);
      text(12, 456, "GUN BATTLE", hex(MODE_COLS[BATTLE_M]), 2);
      break;
    }
    default: break;
  }
}
inline void draw_menu() {
  fill(hex(0x0a0d13));
  text_center(240, 26, "LIFE LAB", hex(0xf0f0f0), 4);
  for (int i = 0; i < NMODES; i++) {
    int y = 90 + i * 74;
    bool cur = i == mode;
    rect(30, y, 420, 62, cur ? hex(0x232a38) : hex(0x131822));
    rect(30, y, 8, 62, hex(MODE_COLS[i]));
    text(58, y + 20, MODE_NAMES[i], cur ? hex(0xffffff) : hex(0xb8bec8), 3);
  }
}

// ---- main loop -------------------------------------------------------------------------------------
inline void handle_touch() {
  Event e = poll();
  if (e == NONE) return;
  if (menu) {
    if (e == TAP) {
      int i = (event_y - 90) / 74;
      if (event_y >= 90 && i < NMODES && event_y - 90 - i * 74 < 62) {
        mode = (Mode) i;
        start_scene();
        save();
      }
      menu = false;
    } else if (e == HOLD || e == SWIPE_DOWN || e == SWIPE_UP) menu = false;
    return;
  }
  switch (e) {
    case HOLD: menu = true; break;
    case TAP: next(mode == SOUP_M || mode == AGE_M ? 0 : 1), save(); break;
    case SWIPE_LEFT: next(1), save(); break;
    case SWIPE_RIGHT: next(-1), save(); break;
    case SWIPE_UP: spd = std::min(NSPEED - 1, spd + 1); break;
    case SWIPE_DOWN: spd = std::max(0, spd - 1); break;
    default: break;
  }
}
inline void advance() {
  if (done) {
    if (esphome::millis() - done_ms > 6000) {
      if (mode == SOUP_M) start_scene();
      else next(1);
    }
    return;
  }
  int v = SPEEDS[spd], n = 1;
  if (v < 0) {
    if (++slow < -v) return;
    slow = 0;
  } else n = v;
  uint32_t t0 = esphome::micros();
  for (int i = 0; i < n; i++) {
    step(rule);
    after_step();
    if ((int32_t) U.gen >= run_gens) break;
    if (esphome::micros() - t0 > 40000) break;  // keep a frame under about 40 ms of stepping
  }
  bool end = (int32_t) U.gen >= run_gens;
  if (mode == SOUP_M) end = settled && U.gen - settled_gen >= 200;
  if (end) done = true, done_ms = esphome::millis();
}
inline void frame() {
  frame_no++;
  handle_touch();
  if (menu) {
    draw_menu();
    present();
    return;
  }
  advance();
  draw_field();
  draw_bands();
  present();
}
inline void update(const std::string &) {}
inline std::string report() {
  char t[96];
  snprintf(t, sizeof t, "mode %d idx %d gen %u pop %u settled %d", (int) mode, idx[mode], (unsigned) U.gen,
           (unsigned) U.pop, (int) settled);
  return t;
}
inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(0x4C1FE001u);
  size_t n = (size_t) MAXWPR * MAXH * 4;
  U.cur = (uint32_t *) heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  U.nxt = (uint32_t *) heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  U.dc = (uint32_t *) heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  U.dn = (uint32_t *) heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  zero_row = (uint32_t *) heap_caps_malloc(MAXWPR * 4, MALLOC_CAP_SPIRAM);
  memset(zero_row, 0, MAXWPR * 4);
  label = (uint8_t *) heap_caps_malloc(240 * 180, MALLOC_CAP_SPIRAM);
  stk = (int16_t *) heap_caps_malloc(4096 * 4, MALLOC_CAP_SPIRAM);
  comp = (int16_t *) heap_caps_malloc(4096 * 4, MALLOC_CAP_SPIRAM);
  age = (uint8_t *) heap_caps_malloc(160 * 120, MALLOC_CAP_SPIRAM);
  fade = (uint8_t *) heap_caps_malloc(160 * 120, MALLOC_CAP_SPIRAM);
  build_canon();
  load();
  start_scene();
}

}  // namespace lifelab
