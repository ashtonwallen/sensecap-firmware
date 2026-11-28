// Crab: a hermit crab in a little tank (sand, driftwood, water dish, a shell shop corner).
//   Needs (food, humidity, fun) drift with the real clock, also while the screen is off
//   (catch-up capped at 12 hours). Every few days it molts: digs in, stays buried for a few hours,
//   comes out bigger and pale, and is then too big for its shell. Cramped crabs go shopping on the
//   shell mat: they inspect what is on offer, try shells on (a naked, nervous moment), keep the best
//   or go back. If nothing on the mat suits it, it sulks and decorates its old shell with barnacles,
//   pebbles and junk. Each crab has a favourite colour, a favourite shape and a shape it hates.
// Touch: tap the dish or FOOD to feed, MIST to spray, the shell mat or SHELL to put out a new shell,
// TOY for something to climb and dig, tap the crab to startle it, hold it for its details,
// swipe up for the shell collection. Drawn at 160x160 with pixels.h.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>

#include "pixels.h"
#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"

namespace crab {
using namespace px;

static const int TOP = 11, BAR = 134, FEET = 123;
static const int TANK_X0 = 4, TANK_X1 = 155, TANK_Y0 = 26, TANK_Y1 = 131;
static const int WATER_X = 17, DISH_X = 39, LOG_X0 = 50, LOG_X1 = 84, LOG_H = 22;
static const int MAT_X0 = 100, MAT_X1 = 155, MOUND_X = 92, LAMP_X = 128;
static const int SLOT_X[3] = {112, 129, 146};
static const uint32_t VERSION = 0x43520001;
static const float MAX_SIZE = 6.0f;

enum Shape : uint8_t { ROUND, TALL, CONE, FLAT, SPIKY, CUP, NSHAPE };
enum Pat : uint8_t { PLAIN, BANDS, SPOTS, ZIGZAG, STARS, RAINBOW, PEARL, GOLD, NPAT };
enum Msg : uint8_t { M_NONE, M_NEWSHELL, M_MOLTED, M_DECOR, M_UPGRADE };

static const char *const NAMES[] = {"NUB",   "WINKLE", "DUNE",  "SKERRY", "PIPKIN", "CLEM",
                                    "BRISK", "MARLO",  "TOGGLE", "OKRA",  "FIDGET", "ROSCO"};
static const int NNAMES = 12;
static const uint32_t SHELL_COL[] = {0xf2e3c6, 0xd9b98a, 0xe8846a, 0xe8a0b4, 0xa8a060,
                                     0x8a9ab0, 0xb8673a, 0xb8a0d8, 0x9ad0b0, 0x6a6470};
static const int NCOL = 10;
static const uint32_t BODY_COL[][3] = {  // body, claw, dark
    {0x9a5cc0, 0x6e3a96, 0x4a2468},
    {0xe8643c, 0xc0402a, 0x80281c},
    {0xd8a060, 0xb87838, 0x7a4c20},
    {0x5a86c8, 0x3a5e9e, 0x243c6a}};

struct Shell {
  uint8_t shape, pat, c1, c2, size10, deco_n;
  uint8_t deco[6], deco_a[6];
};

// Everything that survives a reboot.
struct Save {
  uint32_t version;
  uint32_t last_ts, born_ts, next_molt_ts, molt_end_ts, pale_until_ts, msg_ts, swap_ts;
  float food, humid, fun, mood, size, decor_in, toy_fresh, cramped_h;
  Shell shell;
  Shell tray[3];
  Shell past[12];
  uint16_t shells_total, molts, offers;
  uint8_t tray_n, tray_seen, past_n, name, hue, fav_col, fav_shape, hate_shape;
  uint8_t molting, dish, dish_kind, toy, toy_x, msg, sulking, sleeping;
};

inline Save s;
inline esphome::ESPPreferenceObject pref;
inline bool dirty = false, urgent = false;
inline uint32_t save_ms = 0;

inline uint32_t now_ts = 0, cur_ts = 0;
inline int32_t tz_off = 0;
inline int hour = 12, minute = 0;
inline bool time_ok = false, caught_up = false, live = false;
inline bool bg_dirty = true;
inline uint16_t *bg = nullptr;

inline const uint16_t INK = hex(0x241a22);
inline const uint16_t WHITE = hex(0xffffff);
inline const uint16_t PINK = hex(0xff8fa8);

inline float clamp100(float v) { return v < 0 ? 0 : (v > 100 ? 100 : v); }
inline float local_hour(uint32_t ts) {
  int64_t t = (int64_t) ts + tz_off;
  int32_t d = (int32_t) (((t % 86400) + 86400) % 86400);
  return d / 3600.0f;
}
inline float shell_size(const Shell &sh) { return sh.size10 / 10.0f; }
inline float shell_r(const Shell &sh) { return 6.0f + 1.6f * shell_size(sh); }
inline bool rare(const Shell &sh) { return sh.pat >= STARS || sh.shape == CUP; }

// =====================================================================================
// animation state (not saved)
// =====================================================================================
enum Act : uint8_t { A_IDLE, A_WALK, A_EAT, A_DRINK, A_HIDE, A_SLEEP, A_DIG, A_BURIED, A_CLIMB, A_PERCH,
                     A_DOWN, A_INSPECT, A_NAKED, A_WIGGLE, A_STRUGGLE, A_SULK, A_PICK, A_STICK, A_JOY,
                     A_TOY, A_PEER, A_EMERGE, A_BACK, A_DRAG };
inline float pos = 80, tgt = 80, climb = 0;
inline int face = 1;
inline uint8_t act = A_IDLE, after = A_IDLE;
inline uint32_t act_start = 0, act_end = 0, after_dur = 0;
inline uint32_t info_until = 0, next_z = 0, fog_until = 0, think_next = 0, think_until = 0, next_bite = 0;
inline uint32_t view_until = 0, tile_flash_until = 0;
inline int think_icon = -1, tile_flash = -1;
inline bool view = false, pending_deco = false;
inline float fun_budget = 10;
inline uint32_t budget_ms = 0;
// shopping
inline bool shop = false;
inline int shop_k = 0, shop_best = -1, try_slot = -1, wear = -1;  // wear: -1 own shell, 0..2 tray slot, -2 naked
inline uint8_t shop_order[3];
inline int shop_n = 0;
inline bool shop_keep = false;
inline float loose_x = -1;  // own shell lying on the sand during a swap
inline float drag_x = -1;   // the shell being tried, out on the open sand
inline int slide_slot = -1;  // a shell sliding back onto the mat
inline float slide_x = 0;
static const int TRY_X = 88;
inline uint32_t skin_until = 0;

enum PK : uint8_t { P_HEART, P_Z, P_SPARK, P_DROP, P_SAND, P_BANG, P_SWEAT, P_CRUMB, P_Q };
struct Part {
  float x, y, vx, vy;
  uint8_t kind;
  int16_t life;
};
static const int NPART = 40;
inline Part parts[NPART];
inline void emit(float x, float y, float vx, float vy, uint8_t k, int life) {
  for (auto &p : parts)
    if (p.life <= 0) {
      p = {x, y, vx, vy, k, (int16_t) life};
      return;
    }
}
inline void set(uint8_t a, uint32_t dur) {
  act = a;
  act_start = esphome::millis();
  act_end = act_start + dur;
}
inline void go(int x, uint8_t then, uint32_t dur) {
  tgt = std::clamp(x, 12, 150);
  after = then;
  after_dur = dur;
  act = A_WALK;
}
inline void hearts(int n, int y) {
  for (int i = 0; i < n; i++) emit(pos + frange(-6, 6), y, frange(-0.3f, 0.3f), frange(-0.8f, -0.4f), P_HEART, 30);
}
inline void message(uint8_t m) {
  s.msg = m;
  s.msg_ts = cur_ts;
  dirty = urgent = true;
}

// =====================================================================================
// shells
// =====================================================================================
inline Shell random_shell(float around) {
  Shell sh{};
  float r = frand();
  sh.shape = r < 0.28f ? ROUND : r < 0.48f ? TALL : r < 0.64f ? CONE : r < 0.8f ? FLAT : r < 0.97f ? SPIKY : CUP;
  r = frand();
  sh.pat = r < 0.3f ? PLAIN : r < 0.55f ? BANDS : r < 0.75f ? SPOTS : r < 0.91f ? ZIGZAG : (uint8_t) irange(STARS, GOLD);
  sh.c1 = rnd() % NCOL;
  do sh.c2 = rnd() % NCOL;
  while (sh.c2 == sh.c1);
  float sz = around + frange(-1.0f, 1.9f);
  sh.size10 = (uint8_t) std::clamp((int) roundf(sz * 10), 10, 80);
  return sh;
}

inline float fit_score(const Shell &sh) {
  float d = shell_size(sh) - s.size;
  if (d < -0.05f) return -100;
  if (d < 0.25f) return 1;
  if (d <= 1.5f) return 3;
  if (d <= 2.5f) return 1;
  return -2;
}
inline float score(const Shell &sh) {
  float v = fit_score(sh);
  if (sh.c1 == s.fav_col) v += 2;
  if (sh.shape == s.fav_shape) v += 2;
  if (sh.shape == s.hate_shape) v -= 3.5f;
  if (rare(sh)) v += 3;
  else if (sh.pat != PLAIN) v += 0.5f;
  return v;
}
inline bool cramped() { return s.size > shell_size(s.shell) + 0.05f; }

// Whorls of each shape: centre (dx, dy) and radii, in units of the shell radius, aperture to the right.
struct Whorl {
  float dx, dy, rx, ry;
};
static const Whorl WH[NSHAPE][4] = {
    {{0, 0, 1, 1}, {-0.38f, -0.62f, 0.52f, 0.5f}, {-0.56f, -0.98f, 0.24f, 0.22f}, {0, 0, 0, 0}},
    {{0.05f, 0.12f, 0.86f, 0.86f}, {-0.28f, -0.6f, 0.62f, 0.6f}, {-0.48f, -1.1f, 0.42f, 0.4f}, {-0.6f, -1.45f, 0.24f, 0.22f}},
    {{0, 0.1f, 0.9f, 0.9f}, {-0.48f, -0.32f, 0.66f, 0.62f}, {-0.9f, -0.62f, 0.42f, 0.4f}, {-1.2f, -0.82f, 0.24f, 0.22f}},
    {{0, 0.22f, 1.2f, 0.78f}, {-0.48f, 0.02f, 0.62f, 0.46f}, {-0.76f, -0.1f, 0.3f, 0.24f}, {0, 0, 0, 0}},
    {{0, 0, 1, 1}, {-0.36f, -0.6f, 0.5f, 0.48f}, {0, 0, 0, 0}, {0, 0, 0, 0}},
    {{0, 0.15f, 1.1f, 0.9f}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}},
};

inline uint16_t hue_col(float h) {  // 0..1 around a soft rainbow
  static const uint32_t R[] = {0xf07a7a, 0xf2b25a, 0xf2e06a, 0x7ad08a, 0x6ab0e8, 0xb08ae0};
  int i = ((int) (h * 6) % 6 + 6) % 6;
  return hex(R[i]);
}

// Which part of the shell a point is in: -1 outside, otherwise whorl index (0 = body whorl).
inline int shell_hit(int shape, float u, float v) {
  if (shape == CUP) {
    // bowl: lower half of an ellipse with a flat rim, plus a handle at the back
    if (v >= -0.25f) {
      float a = u / 1.1f, b = (v + 0.25f) / 1.05f;
      if (a * a + b * b <= 1) return 0;
    }
    float hx = u + 1.12f, hy = v - 0.15f, d = hx * hx + hy * hy;
    if (d <= 0.2f && d >= 0.07f) return 1;
    return -1;
  }
  for (int k = 0; k < 4; k++) {
    const Whorl &w = WH[shape][k];
    if (w.rx <= 0) break;
    float a = (u - w.dx) / w.rx, b = (v - w.dy) / w.ry;
    if (a * a + b * b <= 1) return k;
  }
  if (shape == SPIKY && v < 0.1f) {
    float d = sqrtf(u * u + v * v), ang = atan2f(v, u);
    float t = fmodf(fabsf(ang) * 7 / 3.14159f, 1.0f);
    float spike = 1 - fabsf(t - 0.5f) * 2;
    if (d <= 1 + 0.38f * spike * spike) return 0;
  }
  return -1;
}

// Draws a shell centred at (cx, cy) with radius r; dir = 1 aperture faces right. empty = show the opening.
inline void draw_shell(int cx, int cy, float r, const Shell &sh, int dir, bool empty, bool deco = true) {
  uint32_t ms = esphome::millis();
  uint16_t c1 = hex(SHELL_COL[sh.c1 % NCOL]), c2 = hex(SHELL_COL[sh.c2 % NCOL]);
  if (sh.pat == STARS) c1 = hex(0x2a3a78), c2 = hex(0xffe88a);
  if (sh.pat == GOLD) c1 = hex(0xe0b040), c2 = hex(0xfff0a0);
  if (sh.pat == PEARL) c1 = hex(0xf0e8f0);
  int x0 = (int) floorf(-1.6f * r) - 1, x1 = (int) ceilf(1.4f * r) + 1;
  int y0 = (int) floorf(-1.75f * r) - 1, y1 = (int) ceilf(1.15f * r) + 1;
  float inv = 1.0f / r;
  for (int j = y0; j <= y1; j++)
    for (int i = x0; i <= x1; i++) {
      float u = i * inv, v = j * inv;
      int k = shell_hit(sh.shape, u, v);
      if (k < 0) continue;
      int x = cx + i * dir, y = cy + j;
      bool edge = shell_hit(sh.shape, u + inv, v) < 0 || shell_hit(sh.shape, u - inv, v) < 0 ||
                  shell_hit(sh.shape, u, v + inv) < 0 || shell_hit(sh.shape, u, v - inv) < 0;
      if (edge) {
        put(x, y, INK);
        continue;
      }
      // suture line where a smaller whorl meets the bigger one below it
      if (k > 0 && sh.shape != CUP) {
        int below = shell_hit(sh.shape, u + inv * 0.9f, v + inv * 0.9f);
        if (below >= 0 && below < k) {
          put(x, y, mix(c1, INK, 0.55f));
          continue;
        }
      }
      uint16_t c = c1;
      const Whorl &w = WH[sh.shape][k];
      float a = (u - w.dx) / (w.rx > 0 ? w.rx : 1), b = (v - w.dy) / (w.ry > 0 ? w.ry : 1);
      float d = sqrtf(a * a + b * b);
      switch (sh.pat) {
        case BANDS:
          if (((int) (d * 3.2f + k * 1.5f)) % 2) c = c2;
          break;
        case SPOTS:
          if (((i * 7 + j * 13 + 40) % 9) == 0 || ((i * 5 - j * 11 + 70) % 13) == 0) c = c2;
          break;
        case ZIGZAG: {
          int zz = ((j % 6) + 6) % 6;
          if ((((i + (zz < 3 ? zz : 6 - zz)) % 5) + 5) % 5 == 0) c = c2;
        } break;
        case STARS: {
          uint32_t hsh = (uint32_t) ((i + 31) * 73856093u) ^ (uint32_t) ((j + 31) * 19349663u);
          if (hsh % 23 == 0) c = ((ms / 400 + hsh) % 5) ? c2 : WHITE;
        } break;
        case RAINBOW: c = hue_col(d * 1.8f + k * 0.5f); break;
        case PEARL: {
          float t = sinf((i + j) * 0.5f + ms * 0.003f);
          c = t > 0.6f ? hex(0xd8f0ff) : t < -0.6f ? hex(0xf8d8e8) : c1;
        } break;
        case GOLD:
          if (((i - j + (int) (ms / 120)) % 11 + 11) % 11 == 0) c = c2;
          break;
        default: break;
      }
      // light from the top left
      float sh_ = u * 0.5f + v * 0.85f;
      if (sh_ > 0.5f) c = mix(c, INK, 0.28f);
      else if (k == 0 && (u + 0.35f) * (u + 0.35f) + (v + 0.4f) * (v + 0.4f) < 0.04f) c = mix(c, WHITE, 0.7f);
      put(x, y, c);
    }
  if (sh.shape == CUP) {  // rim
    int rw = (int) (1.1f * r);
    hline(cx - rw, cy - (int) (0.25f * r), 2 * rw + 1, mix(c1, WHITE, 0.4f));
  }
  if (empty) {
    float ax = sh.shape == CUP ? 0.2f : 0.45f, ay = sh.shape == CUP ? -0.3f : 0.32f;
    float rx = sh.shape == CUP ? 0.75f : 0.4f, ry = sh.shape == CUP ? 0.16f : 0.34f;
    int ex = (int) (rx * r), ey = std::max(1, (int) (ry * r));
    for (int j = -ey; j <= ey; j++)
      for (int i = -ex; i <= ex; i++) {
        float a = i / (rx * r + 0.5f), b = j / (ry * r + 0.5f);
        float q = a * a + b * b;
        if (q > 1) continue;
        put(cx + (int) (ax * r * dir) + i, cy + (int) (ay * r) + j, q > 0.55f ? hex(0xf0c4b0) : hex(0x3a2626));
      }
  }
  if (!deco) return;
  for (int k = 0; k < sh.deco_n && k < 6; k++) {
    float ang = 3.3f + sh.deco_a[k] / 255.0f * 2.9f;
    int dx = cx + (int) (cosf(ang) * r * 0.85f) * dir, dy = cy + (int) (sinf(ang) * r * 0.85f);
    switch (sh.deco[k]) {
      case 0:  // barnacle
        put(dx, dy - 2, hex(0xe8e4dc)), hline(dx - 1, dy - 1, 3, hex(0xd8d4cc)), hline(dx - 1, dy, 3, hex(0xb8b4ac));
        put(dx, dy - 1, hex(0x6a6460));
        break;
      case 1: disc(dx, dy - 1, 1, hex(0x9a9a96)), put(dx - 1, dy - 2, hex(0xc8c8c4)); break;
      case 2: disc(dx, dy - 1, 1, hex(0x8a6a4a)); break;
      case 3: disc(dx, dy - 1, 2, hex(0xc83a3a)), disc(dx, dy - 1, 1, hex(0xe86a5a)); break;  // bottle cap
      case 4:  // seaweed
        put(dx, dy, hex(0x3a8a4a)), put(dx + 1, dy - 1, hex(0x4aa05a)), put(dx, dy - 2, hex(0x3a8a4a)),
            put(dx + 1, dy - 3, hex(0x5ab86a));
        break;
      case 5: rect(dx - 1, dy - 2, 2, 2, hex(0x4a7ae0)), put(dx - 1, dy - 2, hex(0xb0d0ff)); break;  // bead
      default: rect(dx - 1, dy - 2, 3, 2, hex(0xf0c040)), put(dx, dy - 2, hex(0x8a6a20)); break;      // button
    }
  }
}

// =====================================================================================
// simulation
// =====================================================================================
inline void fresh() {
  memset(&s, 0, sizeof s);
  s.version = VERSION;
  s.name = rnd() % NNAMES;
  s.hue = rnd() % 4;
  s.fav_col = rnd() % NCOL;
  s.fav_shape = rnd() % 5;
  do s.hate_shape = rnd() % 5;
  while (s.hate_shape == s.fav_shape);
  s.size = 1.2f;
  s.shell = random_shell(1.6f);
  s.shell.size10 = 18;
  if (s.shell.shape == s.hate_shape || s.shell.shape == CUP) s.shell.shape = s.fav_shape == ROUND ? TALL : ROUND;
  s.food = 70, s.humid = 75, s.fun = 60, s.mood = 70;
  s.decor_in = 1;
  s.shells_total = 1;
  s.tray_n = 1;
  s.tray[0] = random_shell(2.0f);
  s.tray_seen = 0;
}

inline void push_past(const Shell &sh) {
  for (int i = 11; i > 0; i--) s.past[i] = s.past[i - 1];
  s.past[0] = sh;
  if (s.past_n < 12) s.past_n++;
}

// The crab moves into tray[slot]; its old shell goes onto the mat in that slot.
inline void commit_swap(int slot) {
  Shell old = s.shell;
  float sc = score(s.tray[slot]);
  bool upgrade = !cramped();
  s.shell = s.tray[slot];
  s.tray[slot] = old;
  s.tray_seen |= 1 << slot;
  push_past(old);
  s.shells_total++;
  s.sulking = 0;
  s.cramped_h = 0;
  s.swap_ts = cur_ts;
  s.mood = clamp100(s.mood + 10 + sc * 3);
  s.fun = clamp100(s.fun + 10);
  message(upgrade ? M_UPGRADE : M_NEWSHELL);
}

inline int best_slot(bool need) {
  int best = -1;
  float bs = need ? 1.9f : score(s.shell) + 3;
  for (int i = 0; i < s.tray_n; i++) {
    if (s.tray_seen & (1 << i)) continue;
    float v = score(s.tray[i]);
    if (fit_score(s.tray[i]) < 0 && need) continue;
    if (v >= bs) bs = v, best = i;
  }
  return best;
}
inline bool unseen() {
  for (int i = 0; i < s.tray_n; i++)
    if (!(s.tray_seen & (1 << i))) return true;
  return false;
}

inline void add_deco() {
  if (s.shell.deco_n >= 6) return;
  float r = frand();
  uint8_t k = r < 0.3f ? 0 : r < 0.48f ? 1 : r < 0.62f ? 2 : r < 0.74f ? 4 : r < 0.84f ? 3 : r < 0.93f ? 5 : 6;
  s.shell.deco[s.shell.deco_n] = k;
  s.shell.deco_a[s.shell.deco_n] = (uint8_t) (s.shell.deco_n * 45 + irange(0, 30));
  s.shell.deco_n++;
  s.fun = clamp100(s.fun + 8);
  s.mood = clamp100(s.mood + 5);
  message(M_DECOR);
}

inline bool night_rest(float h) { return h >= 1.5f && h < 7.0f; }
inline bool lamp_on(float h) { return h >= 7.0f && h < 21.0f; }

inline void step(uint32_t ts, float dt) {
  cur_ts = ts;
  float h = local_hour(ts);
  if (s.molting) {
    s.food -= 1.0f * dt, s.humid -= 3 * dt;
    if (ts >= s.molt_end_ts) {
      s.molting = 0;
      s.molts++;
      s.size = std::min(MAX_SIZE, s.size + frange(0.7f, 1.0f));
      s.pale_until_ts = ts + 10 * 3600;
      s.next_molt_ts = ts + (uint32_t) (frange(3.0f, 4.2f) * 86400);
      message(M_MOLTED);
      if (live) set(A_EMERGE, 1800), skin_until = esphome::millis() + 40 * 60000;
    }
  } else {
    bool asleep = night_rest(h) && !shop;
    if (asleep != (bool) s.sleeping) s.sleeping = asleep, dirty = true;
    float awake = asleep ? 0.3f : 1.0f;
    s.food -= 3.5f * awake * dt;
    s.humid -= (lamp_on(h) ? 6.0f : 4.0f) * dt;
    s.fun -= 3.0f * awake * dt;
    if (s.toy && s.toy_fresh > 0) {
      if (!asleep) s.fun += 3.0f * s.toy_fresh * dt;
      s.toy_fresh = std::max(0.0f, s.toy_fresh - dt / 30.0f);
    }
    // eat from the dish when hungry (in the live view the crab walks over and does it)
    if (!live && !asleep && s.dish > 0 && s.food < 85) {
      s.food = clamp100(s.food + 14 * s.dish);
      s.dish = 0;
    }
    // molt when due and fed
    if (s.size < MAX_SIZE && s.next_molt_ts && ts >= s.next_molt_ts && s.food > 25 && !shop) {
      s.molting = 1;
      s.sleeping = 0;
      s.molt_end_ts = ts + (uint32_t) (frange(2.5f, 3.5f) * 3600);
      dirty = urgent = true;
      if (live) go(MOUND_X, A_DIG, 3500);
    }
    // shopping and sulking
    bool cr = cramped();
    if (cr) s.cramped_h += dt;
    if (!s.molting && !asleep) {
      if (!live) {
        int b = best_slot(cr);
        if (b >= 0) commit_swap(b);
        else if (cr && unseen()) s.sulking = 1;
        for (int i = 0; i < s.tray_n; i++) s.tray_seen |= 1 << i;
      }
      if (cr && !unseen() && s.cramped_h > 0.5f) {
        if (!s.sulking) s.sulking = 1, dirty = true;
        s.decor_in -= dt;
        if (s.decor_in <= 0 && s.shell.deco_n < 6) {
          s.decor_in = frange(0.8f, 1.8f);
          if (live) pending_deco = true;
          else add_deco();
        }
      }
      if (!cr) s.sulking = 0;
    }
  }
  float tgt_mood = (s.food + s.humid + s.fun) / 3 - (cramped() ? 22 : 0) - (s.sulking ? 8 : 0);
  s.mood += (tgt_mood - s.mood) * std::min(1.0f, dt * 0.25f);
  s.food = clamp100(s.food), s.humid = clamp100(s.humid), s.fun = clamp100(s.fun), s.mood = clamp100(s.mood);
}

inline void advance() {
  if (!time_ok) return;
  if (!caught_up) {
    caught_up = true;
    if (s.born_ts == 0) s.born_ts = now_ts, s.next_molt_ts = now_ts + (uint32_t) (1.5f * 86400);
    if (s.last_ts == 0 || s.last_ts > now_ts) s.last_ts = now_ts;
    if (now_ts - s.last_ts > 12 * 3600) s.last_ts = now_ts - 12 * 3600;
    live = false;
    while (now_ts - s.last_ts >= 60) {
      uint32_t t = s.last_ts + 60;
      step(t, 60 / 3600.0f);
      s.last_ts = t;
    }
    live = true;
    dirty = urgent = true;
    if (s.molting) act = A_BURIED, pos = MOUND_X;
    else if (s.sleeping) act = A_SLEEP, pos = 66;
  }
  if (now_ts > s.last_ts) {
    step(now_ts, (now_ts - s.last_ts) / 3600.0f);
    s.last_ts = now_ts;
  }
}

inline void set_time(uint32_t ts, int h, int m, int sec) {
  int32_t off = (h * 3600 + m * 60 + sec) - (int32_t) (ts % 86400);
  if (off > 43200) off -= 86400;
  if (off < -43200) off += 86400;
  tz_off = off;
  if (m != minute || h != hour) bg_dirty = true;
  hour = h, minute = m;
  now_ts = ts;
  time_ok = true;
}

// =====================================================================================
// drawing helpers
// =====================================================================================
inline void oval(int cx, int cy, float rx, float ry, uint16_t fill, uint16_t shade, bool outline = true) {
  int irx = (int) ceilf(rx), iry = (int) ceilf(ry);
  float frx = rx + 0.5f, fry = ry + 0.5f;
  auto in = [&](int i, int j) {
    float a = i / frx, b = j / fry;
    return a * a + b * b <= 1.0f;
  };
  for (int j = -iry; j <= iry; j++)
    for (int i = -irx; i <= irx; i++) {
      if (!in(i, j)) continue;
      float a = i / frx, b = j / fry;
      uint16_t c = fill;
      if (outline && (!in(i - 1, j) || !in(i + 1, j) || !in(i, j - 1) || !in(i, j + 1))) c = INK;
      else if (a * 0.5f + b * 0.85f > 0.45f) c = shade;
      put(cx + i, cy + j, c);
    }
}
inline void flat_oval(int cx, int cy, int rx, int ry, uint16_t c) {
  float frx = rx + 0.5f, fry = ry + 0.5f;
  for (int j = -ry; j <= ry; j++)
    for (int i = -rx; i <= rx; i++) {
      float a = i / frx, b = j / fry;
      if (a * a + b * b <= 1.0f) put(cx + i, cy + j, c);
    }
}
inline uint16_t sky_at(float h, bool top) {
  static const float K[] = {0, 5, 6.5f, 8, 16, 17.2f, 18.3f, 19.5f, 24};
  static const uint32_t T[] = {0x0b1026, 0x141a3d, 0xf3a683, 0x7ec0ee, 0x7ec0ee, 0xee8a5a, 0x3a2f6b, 0x0b1026, 0x0b1026};
  static const uint32_t B[] = {0x1b2348, 0x2a2f5e, 0xffd3a0, 0xcbe7f7, 0xcbe7f7, 0xffc07a, 0x6a4a8a, 0x1b2348, 0x1b2348};
  const uint32_t *A = top ? T : B;
  for (int i = 0; i < 8; i++)
    if (h < K[i + 1]) return mix(hex(A[i]), hex(A[i + 1]), (h - K[i]) / (K[i + 1] - K[i]));
  return hex(A[8]);
}
inline int sand_top(int x) { return 105 + (int) (2.5f * sinf(x * 0.06f) + 1.5f * sinf(x * 0.17f + 2)); }

// =====================================================================================
// tank background (rebuilt on the minute)
// =====================================================================================
inline void build_bg() {
  uint16_t *keep = buf;
  buf = bg;
  float h = hour + minute / 60.0f;
  bool lamp = lamp_on(h);
  fill(hex(0xe6d6bc));
  // room wall above the tank (text row)
  rect(0, TOP, W, TANK_Y0 - TOP, hex(0xe6d6bc));
  for (int x = 0; x < W; x += 8) vline(x, TOP, TANK_Y0 - TOP - 4, hex(0xdccaa8));
  // tank frame and lid
  rect(TANK_X0 - 2, TANK_Y0 - 4, TANK_X1 - TANK_X0 + 5, TANK_Y1 - TANK_Y0 + 6, hex(0x2c2a30));
  for (int x = TANK_X0 - 1; x <= TANK_X1 + 1; x++)
    for (int y = TANK_Y0 - 3; y < TANK_Y0; y++) put(x, y, ((x + y) % 3 == 0) ? hex(0x5a5e66) : hex(0x8a909a));
  // back of the tank: the room seen through glass, with the window
  uint16_t wall = mix(hex(0xd8cbb4), hex(0x7fb8b0), 0.18f), wall2 = mix(hex(0xcabda4), hex(0x7fb8b0), 0.18f);
  for (int y = TANK_Y0; y < 112; y++)
    for (int x = TANK_X0; x <= TANK_X1; x++) buf[y * W + x] = (x % 12 == 0) ? wall2 : wall;
  int wx = 56, wy = 34, ww = 44, wh = 34;
  rect(wx - 3, wy - 3, ww + 6, wh + 6, mix(hex(0xf4efe6), hex(0x7fb8b0), 0.15f));
  for (int y = 0; y < wh; y++) hline(wx, wy + y, ww, mix(sky_at(h, true), sky_at(h, false), y / (float) wh));
  bool night = h < 6 || h >= 19.5f;
  if (night) {
    static const uint8_t SX[] = {4, 13, 22, 33, 8, 39, 17, 28}, SY[] = {4, 9, 3, 12, 17, 6, 14, 2};
    for (int i = 0; i < 8; i++) put(wx + SX[i], wy + SY[i], hex(0xe8e8ff));
    disc(wx + 33, wy + 9, 4, hex(0xf4f0d0));
    disc(wx + 35, wy + 8, 3, sky_at(h, true));
  } else if (h >= 6.5f && h < 18.5f) {
    float t = (h - 6.5f) / 12.0f;
    disc(wx + 4 + (int) (t * (ww - 8)), wy + 18 - (int) (sinf(t * 3.14159f) * 12), 3, hex(0xfff1a8));
    int cx = wx + 6 + (minute * 2) % 32;
    flat_oval(cx, wy + 8, 5, 2, WHITE);
    flat_oval(cx + 4, wy + 7, 4, 2, WHITE);
  }
  // rooftops outside
  for (int x = 0; x < ww; x++) {
    int top = wh - 6 - ((x / 9) % 3) * 3;
    for (int y = top; y < wh; y++) buf[(wy + y) * W + wx + x] = night ? hex(0x1a2030) : hex(0x8a7f8f);
    if (night && (x % 5) == 2 && ((x / 5) % 2)) put(wx + x, wy + top + 2, hex(0xf6d88a));
  }
  vline(wx + ww / 2, wy, wh, mix(hex(0xf4efe6), hex(0x7fb8b0), 0.15f));
  // shelf with a book and a jar behind the tank
  rect(110, 62, 34, 2, mix(hex(0x9a6a44), hex(0x7fb8b0), 0.15f));
  rect(113, 52, 5, 10, mix(hex(0x5a7ab0), hex(0x7fb8b0), 0.15f));
  rect(119, 54, 4, 8, mix(hex(0xc06050), hex(0x7fb8b0), 0.15f));
  rect(130, 55, 8, 7, mix(hex(0xe8e0c8), hex(0x7fb8b0), 0.2f));
  // sand
  for (int x = TANK_X0; x <= TANK_X1; x++) {
    int t = sand_top(x);
    for (int y = t; y < TANK_Y1; y++) {
      uint32_t hs = (uint32_t) (x * 2654435761u) ^ (uint32_t) (y * 40503u);
      float depth = (y - t) / 26.0f;
      uint16_t c = mix(hex(0xf0d8a4), hex(0xd8b47a), std::min(1.0f, depth));
      if (y == t) c = hex(0xf8e8c0);
      else if ((hs >> 7) % 9 == 0) c = mix(c, hex(0xa88050), 0.45f);
      else if ((hs >> 11) % 13 == 0) c = hex(0xfff4d8);
      buf[y * W + x] = c;
    }
  }
  // water dish (shallow, slate)
  oval(WATER_X, FEET + 1, 11, 4, hex(0x7a8088), hex(0x5a6068));
  flat_oval(WATER_X, FEET, 8, 2, hex(0x5aa0d0));
  hline(WATER_X - 4, FEET - 1, 4, hex(0xb8e0f8));
  // food dish (terracotta)
  oval(DISH_X, FEET + 2, 7, 3, hex(0xc8704a), hex(0x9a5032));
  flat_oval(DISH_X, FEET + 1, 5, 1, hex(0x7a3c24));
  // driftwood
  for (int k = 0; k <= 40; k++) {
    float t = k / 40.0f;
    int x = LOG_X0 + (int) (t * (LOG_X1 - LOG_X0)), y = FEET + 1 - (int) (t * LOG_H);
    for (int d = -2; d <= 2; d++) put(x, y + d, d == -2 ? hex(0xc8b090) : d == 2 ? hex(0x6a5038) : ((x + d) % 4 ? hex(0x9a7a58) : hex(0x82664a)));
  }
  line(LOG_X0 + 20, FEET - 12, LOG_X0 + 14, FEET - 22, hex(0x82664a));
  line(LOG_X0 + 21, FEET - 12, LOG_X0 + 15, FEET - 22, hex(0x9a7a58));
  // shell shop corner: a woven mat and a little sign
  for (int y = FEET - 1; y <= FEET + 4; y++)
    for (int x = MAT_X0; x <= MAT_X1; x++) put(x, y, ((x + y * 2) % 4 < 2) ? hex(0xc89a5a) : hex(0xa87a40));
  vline(MAT_X0 + 4, 84, FEET - 85, hex(0x7a5a3a));
  rect(MAT_X0 - 2, 76, 41, 11, hex(0x9a6a44));
  rect(MAT_X0 - 1, 77, 39, 9, hex(0xf0e0c0));
  text(MAT_X0 + 1, 78, "SHELLS", hex(0x6a4028));
  // heat lamp clamped inside the lid
  rect(LAMP_X - 9, TANK_Y0, 18, 4, hex(0x3a3a42));
  for (int y = 0; y < 4; y++) hline(LAMP_X - 7 + y, TANK_Y0 + 4 + y, 14 - 2 * y, hex(0x55555e));
  hline(LAMP_X - 3, TANK_Y0 + 8, 6, lamp ? hex(0xfff2b0) : hex(0x8a8a80));
  if (lamp)
    for (int j = 0; j < 70; j++)
      for (int i = -44; i <= 44; i++) {
        float d = sqrtf(i * i * 0.6f + j * j);
        if (d < 70 && d > 3) add_light(LAMP_X + i, TANK_Y0 + 9 + j, (int) (26 * (1 - d / 70)), (int) (16 * (1 - d / 70)), 0);
      }
  // glass glints
  for (int k = 0; k < 9; k++) put(TANK_X0 + 4 + k, TANK_Y0 + 14 - k, mix(wall, WHITE, 0.5f));
  for (int k = 0; k < 6; k++) put(TANK_X0 + 4 + k, TANK_Y0 + 20 - k, mix(wall, WHITE, 0.35f));
  buf = keep;
  bg_dirty = false;
}

// =====================================================================================
// the crab
// =====================================================================================
inline bool pale() { return now_ts < s.pale_until_ts; }
inline void body_cols(uint16_t &body, uint16_t &claw, uint16_t &dk) {
  const uint32_t *C = BODY_COL[s.hue % 4];
  body = hex(C[0]), claw = hex(C[1]), dk = hex(C[2]);
  if (pale()) {
    float t = std::clamp((s.pale_until_ts - now_ts) / 36000.0f, 0.0f, 1.0f) * 0.6f;
    body = mix(body, hex(0xfff0ea), t), claw = mix(claw, hex(0xfff0ea), t), dk = mix(dk, hex(0xf0d8d0), t);
  }
}

// Body of the crab poking out of its shell. bx = front of body, out: 0 tucked in .. 1 fully out.
inline void draw_body(int bx, int feet, float sz, float out, bool walking, bool naked, int claw_up, bool sulky) {
  uint32_t ms = esphome::millis();
  uint16_t body, claw, dk;
  body_cols(body, claw, dk);
  float b = 3.0f + 0.95f * sz;
  int by = feet - (int) (b * 0.95f) - 1;
  if (out < 0.5f) {
    // tucked in: only the big claw blocks the opening, eyes peek when out > 0.25
    oval(bx - face * (int) (b * 0.3f), by + 1, b * 0.7f, b * 0.6f, claw, dk);
    if (out > 0.25f) {
      put(bx - face * 1, by - (int) (b * 0.6f) - 1, INK);
      put(bx + face * 1, by - (int) (b * 0.6f) - 1, INK);
    }
    return;
  }
  if (naked) {  // the soft curled tail
    int ax = bx - face * (int) (b * 1.5f), ay = by + 1;
    oval(ax, ay, b * 1.15f, b * 0.85f, hex(0xf6cabc), hex(0xe0a898));
    for (int k = 0; k < 3; k++) put(ax - face * k, ay - 1 + (k == 2), hex(0xc88878));
  }
  // legs
  int stepph = walking ? (int) ((ms / 130) % 2) : 0;
  int legs = sz < 2 ? 2 : 3;
  for (int k = 0; k < legs; k++) {
    int hx = bx - face * (int) ((k - 0.5f) * b * 0.55f), hy = by + (int) (b * 0.35f);
    int kx = hx + face * (int) ((1.2f - k * 0.45f) * b * 0.7f), ky = by - (int) (b * 0.25f) + ((k + stepph) % 2);
    int fx = kx + face * (int) (b * 0.4f) - face * k, fy = feet;
    line(hx, hy, kx, ky, dk);
    line(kx, ky, fx, fy - ((k + stepph) % 2), dk);
    put(fx, fy - ((k + stepph) % 2), INK);
  }
  // body
  oval(bx, by, b, b * 0.8f, body, dk);
  if (b > 3) put(bx - face * (int) (b * 0.3f), by - 1, mix(body, WHITE, 0.4f));
  // eyestalks and antennae
  int stalk = 2 + (int) (sz * 0.7f);
  if (sulky) stalk = std::max(1, stalk - 2);
  for (int e = 0; e < 2; e++) {
    int ex = bx + face * (int) (b * 0.25f) + (e ? face * 2 : 0), ey = by - (int) (b * 0.7f);
    vline(ex, ey - stalk, stalk, dk);
    bool blink = ((ms + e * 300) % 4100) < 120;
    if (blink) put(ex, ey - stalk - 1, dk);
    else rect(ex - (face < 0), ey - stalk - 2, 2, 2, INK), put(ex - (face < 0) + (face > 0), ey - stalk - 2, WHITE);
  }
  float wv = sinf(ms * 0.006f) * 1.5f;
  int ax0 = bx + face * (int) (b * 0.6f), ay0 = by - (int) (b * 0.6f);
  line(ax0, ay0, ax0 + face * (int) (4 + sz * 1.6f), ay0 - 3 - (int) (sz + wv), hex(0xb88a6a));
  line(ax0, ay0 + 1, ax0 + face * (int) (5 + sz * 1.8f), ay0 - 1 - (int) (sz * 0.6f - wv), hex(0xb88a6a));
  // claws
  int cx = bx + face * (int) (b * 0.95f + b * 0.35f), cy = by + (int) (b * 0.25f) - claw_up;
  oval(cx, cy, b * 0.62f, b * 0.5f, claw, dk);
  if (b > 2.5f) put(cx + face * (int) (b * 0.35f), cy, INK), put(cx + face * (int) (b * 0.15f), cy, INK);
  oval(bx + face * (int) (b * 0.85f), by - (int) (b * 0.35f) - claw_up / 2, b * 0.32f, b * 0.28f, claw, dk);
}

// Crab standing with its centre at cx. sh = shell worn (nullptr = naked).
inline void draw_crab(int cx, int feet, const Shell *sh, float out, bool walking, int claw_up, int wob) {
  float R = sh ? shell_r(*sh) : 0;
  float sz = s.size;
  bool sulky = s.sulking || s.mood < 25;
  if (!sh) {
    draw_body(cx, feet, sz, 1, walking, true, claw_up, true);
    return;
  }
  int sx = cx - face * (int) (R * 0.3f), sy = feet - (int) (R * 0.92f) - (walking ? (int) ((esphome::millis() / 130) % 2) : 0);
  if (sh->shape == FLAT) sy = feet - (int) (R * 0.9f);
  if (sh->shape == CUP) sy = feet - (int) (R * 1.05f);
  // a cramped crab bulges out of the opening; a loose shell rocks
  float B = 3.0f + 0.95f * sz;
  int bx = cx + face * (int) (R * 0.38f + std::max(0.0f, B - R * 0.45f) * 0.6f);
  int lean = wob;
  if (out < 0.5f) {
    draw_shell(sx + lean, sy, R, *sh, face, true);
    draw_body(sx + lean + face * (int) (R * 0.45f), sy + (int) (R * 0.32f) + (int) (B * 0.95f) + 1, sz, out, false, false, 0, sulky);
    return;
  }
  draw_shell(sx + lean, sy, R, *sh, face, false);
  draw_body(bx, feet, sz, out, walking, false, claw_up, sulky);
}

inline void draw_skin(int cx, int feet) {  // the shed exoskeleton, pale and see-through
  uint16_t c = hex(0xf4ece4), d = hex(0xd8ccc0);
  float b = 3.0f + 0.95f * (s.size - 0.8f);
  int by = feet - (int) b - 1;
  for (int k = 0; k < 3; k++) line(cx - k * 2, by + 2, cx - k * 2 + 3, feet, d);
  flat_oval(cx, by, (int) b, (int) (b * 0.7f), c);
  flat_oval(cx + (int) (b * 1.2f), by + 1, (int) (b * 0.5f), (int) (b * 0.4f), c);
  put(cx + 1, by - 1, d), put(cx - 1, by, d);
}

inline void draw_mound(int cx, int feet, uint32_t ms) {
  int tw = ((ms / 2600) % 5 == 0) ? 1 : 0;  // something stirs underneath now and then
  for (int i = -17; i <= 17; i++) {
    float q = 1 - (i / 17.5f) * (i / 17.5f);
    int hgt = (int) (8 * sqrtf(q)) + (abs(i) < 5 ? tw : 0);
    for (int j = 0; j <= hgt; j++) {
      uint32_t hs = (uint32_t) ((cx + i) * 2654435761u) ^ (uint32_t) (j * 40503u);
      uint16_t c = j == hgt ? hex(0xf8e8c0) : ((hs >> 9) % 7 == 0 ? hex(0xc8a070) : hex(0xe8cc94));
      put(cx + i, feet + 2 - j, c);
    }
  }
}

inline void draw_food(uint32_t ms) {
  static const uint32_t FC[] = {0xc89058, 0xf2a03a, 0xf8f0e0, 0x6ab04a};
  for (int i = 0; i < s.dish && i < 4; i++) {
    int x = DISH_X - 3 + i * 2, y = FEET - (i % 2);
    uint16_t c = hex(FC[s.dish_kind % 4]);
    rect(x, y, 2, 2, c);
    put(x, y, mix(c, WHITE, 0.4f));
  }
}

inline void draw_toy(int x, uint32_t ms) {
  switch (s.toy) {
    case 1:  // oak leaf
      for (int k = -6; k <= 6; k++) {
        int w = 3 - abs(k) / 3 + ((k & 1) ? 1 : 0);
        vline(x + k, FEET - 1 - w, w + 1, hex(0xc87a32));
      }
      hline(x - 7, FEET - 2, 15, hex(0x8a4a1a));
      break;
    case 2:  // hollow wood log with holes
      rect(x - 10, FEET - 8, 20, 9, hex(0xb8986a));
      for (int k = 0; k < 4; k++) flat_oval(x - 6 + k * 4, FEET - 4 - (k % 2) * 2, 1, 1, hex(0x5a4028));
      vline(x - 10, FEET - 8, 9, hex(0x8a6a48)), vline(x + 9, FEET - 8, 9, hex(0x8a6a48));
      break;
    case 3:  // moss clump
      for (int k = 0; k < 14; k++) put(x - 7 + k, FEET - 3 - (k * 5 % 3), hex(k % 2 ? 0x5a9a4a : 0x7ab85a));
      flat_oval(x, FEET - 1, 8, 2, hex(0x4a8a3a));
      break;
    case 4:  // pine cone
      for (int j = 0; j < 9; j++) hline(x - 4 + abs(j - 4) / 2, FEET - 9 + j, 9 - abs(j - 4), j % 2 ? hex(0x7a5230) : hex(0x9a6a40));
      break;
    case 5:  // coral chunk
      for (int k = -2; k <= 2; k++) line(x + k * 2, FEET, x + k * 3, FEET - 7 + abs(k), hex(0xf09080));
      break;
  }
}

// =====================================================================================
// behaviour
// =====================================================================================
inline float speed() {
  float v = 0.35f + s.size * 0.06f;
  if (s.humid < 25) v *= 0.6f;
  if (fit_score(s.shell) <= -2) v *= 0.7f;  // dragging a huge shell
  return v;
}

inline int mat_x(int slot) { return std::min(SLOT_X[slot], TANK_X1 - (int) (shell_r(s.tray[slot]) * 1.5f)); }
inline int inspect_x(int slot) { return mat_x(slot) - (int) (shell_r(s.tray[slot]) + shell_r(s.shell) * 0.5f) - 4; }
inline void start_shop() {
  shop = true;
  shop_n = 0;
  shop_k = 0;
  shop_best = best_slot(cramped());
  for (int i = 0; i < s.tray_n; i++)
    if (!(s.tray_seen & (1 << i))) shop_order[shop_n++] = i;
  try_slot = -1;
  go(inspect_x(shop_order[0]), A_INSPECT, 1800);
}

inline void end_shop() {
  shop = false;
  try_slot = -1;
  wear = -1;
  loose_x = -1;
  drag_x = -1;
  for (int i = 0; i < s.tray_n; i++) s.tray_seen |= 1 << i;
  dirty = true;
}

inline void decide() {
  uint32_t ms = esphome::millis();
  float h = hour + minute / 60.0f;
  if (s.dish > 0 && s.food < 85) return go(DISH_X + 10, A_EAT, 0);
  if (unseen()) return start_shop();
  if (pending_deco) return go(irange(70, 100), A_PICK, 1400);
  float r = frand();
  if (s.humid < 30 && r < 0.4f) return go(WATER_X + 14, A_DRINK, 2500);
  if (s.sulking && r < 0.5f) {
    face = -1;
    return set(A_SULK, irange(4000, 8000));
  }
  if (cramped() && r < 0.6f) return go(irange(84, 100), A_PEER, 2000);
  r = frand();
  float climb_p = (h >= 18 || h < 2) ? 0.3f : 0.12f;
  if ((r -= climb_p) < 0) return go(LOG_X0 + 2, A_CLIMB, 0);
  if (s.toy && (r -= 0.15f + 0.2f * s.toy_fresh) < 0) return go(s.toy_x - 12, A_TOY, 3500);
  if ((r -= 0.08f) < 0) return go(WATER_X + 14, A_DRINK, 2000);
  if (s.tray_n && (r -= 0.07f) < 0) return go(MAT_X0 - 4, A_PEER, 2500);
  if ((r -= 0.08f) < 0) return set(A_DIG, 1800);
  if (r < 0.5f) return go(irange(60, 100), A_IDLE, irange(1500, 4000));
  set(A_IDLE, irange(2000, 5000));
  (void) ms;
}

// Next step of a shopping trip once the crab has finished inspecting a slot.
inline void shop_next() {
  shop_k++;
  if (shop_k < shop_n) return go(inspect_x(shop_order[shop_k]), A_INSPECT, 1800);
  // done: nothing kept
  bool need = cramped();
  end_shop();
  if (need) {
    s.sulking = 1;
    face = -1;
    set(A_SULK, 5000);
    emit(pos, FEET - 30, 0, -0.2f, P_SWEAT, 20);
  } else {
    set(A_IDLE, 1500);
  }
}

inline void behave() {
  uint32_t ms = esphome::millis();
  // the molt: dig, stay buried, emerge
  if (s.molting) {
    if (act == A_WALK && after == A_DIG) {
    } else if (act != A_DIG && act != A_BURIED) {
      go(MOUND_X, A_DIG, 3500);
    } else if (act == A_DIG && ms >= act_end) {
      set(A_BURIED, 0);
    }
    if (act == A_DIG && ms % 4 == 0) emit(pos + frange(-8, 8), FEET - 2, frange(-1, 1), frange(-1.5f, -0.5f), P_SAND, 18);
  } else if (act == A_BURIED) {
    set(A_EMERGE, 1800);
  } else if (!s.sleeping && act == A_SLEEP) {
    set(A_HIDE, 2500);
  } else if (s.sleeping && !shop) {
    if (act != A_SLEEP && act != A_WALK) go(66, A_SLEEP, 0);
    if (act == A_WALK && after != A_SLEEP) go(66, A_SLEEP, 0);
    if (act == A_SLEEP && ms > next_z) next_z = ms + 2200, emit(pos + 4, FEET - 22, 0.15f, -0.3f, P_Z, 40);
  }
  if (act == A_WALK) {
    float d = tgt - pos, v = speed() * (shop ? 1.3f : 1.0f);
    if (wear == -2) v *= 1.7f;  // naked crabs hurry
    if (fabsf(d) > 0.5f) face = d > 0 ? 1 : -1;
    if (fabsf(d) <= v) {
      pos = tgt;
      set(after, after_dur);
      if (after == A_EAT) next_bite = ms + 500, face = -1;
      if (after == A_DRINK || after == A_TOY) face = after == A_DRINK ? -1 : 1;
      if (after == A_INSPECT) face = 1;
      if (after == A_PEER) face = 1;
    } else {
      pos += d > 0 ? v : -v;
    }
    return;
  }
  uint32_t el = ms - act_start;
  switch (act) {
    case A_EAT:
      if (ms >= next_bite) {
        next_bite = ms + 900;
        if (s.dish > 0) {
          s.dish--;
          s.food = clamp100(s.food + 14);
          dirty = true;
          emit(DISH_X, FEET - 2, frange(-0.4f, 0.4f), -0.6f, P_CRUMB, 14);
        } else {
          s.mood = clamp100(s.mood + 3);
          return set(A_IDLE, 1200);
        }
      }
      return;
    case A_CLIMB:
      climb = std::min((float) LOG_H, climb + 0.25f);
      pos = LOG_X0 + 2 + climb / LOG_H * (LOG_X1 - LOG_X0 - 6);
      face = 1;
      if (climb >= LOG_H - 0.1f) set(A_PERCH, irange(4000, 9000)), s.fun = clamp100(s.fun + 3);
      return;
    case A_DOWN:
      climb = std::max(0.0f, climb - 0.3f);
      pos = LOG_X0 + 2 + climb / LOG_H * (LOG_X1 - LOG_X0 - 6);
      face = -1;
      if (climb <= 0) set(A_IDLE, 800);
      return;
    case A_TOY:
      if (el % 900 < 60) emit(s.toy_x + frange(-5, 5), FEET - 4, frange(-0.6f, 0.6f), -0.8f, s.toy == 3 ? P_SAND : P_CRUMB, 12);
      if (ms >= act_end) s.fun = clamp100(s.fun + 4 * (0.4f + s.toy_fresh)), dirty = true;
      break;
    case A_DRINK:
      if (ms >= act_end) s.humid = clamp100(s.humid + 2);
      break;
    case A_DIG:
      if (ms % 5 == 0) emit(pos + face * 6, FEET - 1, face * frange(0.3f, 1.2f), frange(-1.4f, -0.5f), P_SAND, 16);
      break;
    case A_EMERGE:
      if (el < 300) for (int i = 0; i < 6; i++) emit(pos + frange(-10, 10), FEET - 3, frange(-1, 1), frange(-1.8f, -0.6f), P_SAND, 20);
      break;
    case A_PICK:
      if (ms >= act_end) {
        set(A_STICK, 1400);
        emit(pos, FEET - 12, 0, -0.4f, P_SPARK, 10);
      }
      return;
    case A_STICK:
      if (ms >= act_end) {
        pending_deco = false;
        add_deco();
        hearts(1, FEET - 26);
        set(A_IDLE, 1200);
      }
      return;
    case A_INSPECT: {
      int slot = shop_order[shop_k];
      if (ms < act_end) return;
      const Shell &sh = s.tray[slot];
      float fs = fit_score(sh);
      bool keep = slot == shop_best;
      bool need = cramped();
      bool tryon = keep || (need && fs > -100 && score(sh) > 0 && frand() < 0.5f) || (need && fs <= -100 && frand() < 0.4f);
      if (!tryon) {
        emit(pos + 6, FEET - 26, 0, -0.3f, P_Q, 16);
        s.tray_seen |= 1 << slot;
        return shop_next();
      }
      // pull it out onto the open sand to try it
      try_slot = slot;
      shop_keep = keep;
      drag_x = mat_x(slot);
      set(A_DRAG, 0);
      return;
    }
    case A_DRAG: {
      float rt = shell_r(s.tray[try_slot]);
      drag_x -= 0.45f;
      face = 1;
      pos = drag_x - rt - shell_r(s.shell) * 0.5f - 3;
      if (drag_x > TRY_X) return;
      // out of the old shell: it stays on the sand and the crab dashes over naked
      loose_x = pos;
      wear = -2;
      emit(pos, FEET - 30, 0, -0.4f, P_BANG, 14);
      after = A_WIGGLE;
      set(A_NAKED, 900);
      return;
    }
    case A_NAKED:  // a bare, nervous moment out in the open
      if (el % 400 < 50) emit(pos + frange(-4, 4), FEET - 18, 0, -0.5f, P_SWEAT, 10);
      face = (el / 220) % 2 ? 1 : -1;
      if (ms < act_end) return;
      if (after == A_WIGGLE) go((int) drag_x, A_WIGGLE, 1800);
      else go((int) loose_x, A_BACK, 10);
      return;
    case A_WIGGLE:
      if (wear == -2) {
        wear = try_slot;
        face = 1;
        if (fit_score(s.tray[try_slot]) <= -100) set(A_STRUGGLE, 1800);
      }
      if (ms < act_end) return;
      if (shop_keep) {
        commit_swap(try_slot);  // the old shell goes back to the mat in that slot
        slide_slot = try_slot, slide_x = loose_x;
        end_shop();
        set(A_JOY, 2400);
        hearts(score(s.shell) >= 6 ? 4 : 2, FEET - 34);
        return;
      }
      // not this one: back to the old shell
      wear = -2;
      drag_x = pos;
      emit(pos, FEET - 30, 0, -0.4f, P_BANG, 14);
      after = A_BACK;
      set(A_NAKED, 600);
      return;
    case A_STRUGGLE:
      if (ms % 6 == 0) emit(pos + frange(-4, 4), FEET - 24, 0, -0.5f, P_SWEAT, 10);
      if (ms >= act_end) {
        wear = -2;
        drag_x = pos;
        after = A_BACK;
        set(A_NAKED, 600);
      }
      return;
    case A_SULK:
      if (el % 2000 < 50) emit(pos - 4, FEET - 24, 0, 0.3f, P_SWEAT, 12);
      break;
    case A_JOY: break;
    default: break;
  }
  // after a rejected try-on the crab is back at its own shell
  if (shop && act == A_BACK && wear == -2 && fabsf(pos - loose_x) < 1) {
    wear = -1;
    loose_x = -1;
    s.tray_seen |= 1 << try_slot;
    slide_slot = try_slot, slide_x = drag_x;  // nudges the reject back to the mat
    try_slot = -1;
    drag_x = -1;
    return shop_next();
  }
  if (act == A_PERCH && ms >= act_end) return set(A_DOWN, 0);
  if (act == A_SLEEP || act == A_BURIED || shop) return;
  if (ms >= act_end) decide();
}

inline void think(uint32_t ms) {
  if (s.molting || s.sleeping || shop || act == A_EAT || view) {
    think_icon = -1;
    return;
  }
  if (ms > think_next) {
    think_next = ms + 12000;
    float v[4] = {s.food, s.humid, s.fun, cramped() ? 10.0f : 100.0f};
    int lo = 0;
    for (int i = 1; i < 4; i++)
      if (v[i] < v[lo]) lo = i;
    if (v[lo] < 30) think_icon = lo, think_until = ms + 3500;
  }
  if (ms > think_until) think_icon = -1;
}

// =====================================================================================
// input
// =====================================================================================
inline void feed() {
  if (s.dish >= 4) return;
  s.dish = 4;
  s.dish_kind = rnd() % 4;
  dirty = true;
}
inline void mist() {
  uint32_t ms = esphome::millis();
  s.humid = clamp100(s.humid + 30);
  fog_until = ms + 25000;
  for (int i = 0; i < 26; i++)
    emit(frange(TANK_X0 + 6, TANK_X1 - 6), frange(TANK_Y0 + 2, TANK_Y0 + 16), frange(-0.2f, 0.2f), frange(0.6f, 1.4f), P_DROP, 60);
  dirty = true;
}
inline void offer_shell() {
  Shell sh = random_shell(s.size);
  int slot;
  if (s.tray_n < 3) slot = s.tray_n++;
  else {
    slot = (s.offers) % 3;
    if (shop) return;  // don't swap the mat while it's shopping
  }
  s.tray[slot] = sh;
  s.tray_seen &= ~(1 << slot);
  s.offers++;
  if (!s.sleeping && !s.molting) s.fun = clamp100(s.fun + 4);
  emit(SLOT_X[slot], FEET - 14, 0, -0.3f, P_SPARK, 12);
  dirty = urgent = true;
}
inline void give_toy() {
  uint8_t t;
  do t = (uint8_t) irange(1, 5);
  while (t == s.toy);
  s.toy = t;
  s.toy_x = (uint8_t) irange(70, 96);
  s.toy_fresh = 1;
  dirty = true;
}
inline void startle() {
  if (s.molting) return;
  if (s.sleeping) return emit(pos + 6, FEET - 24, 0, -0.3f, P_BANG, 12);
  if (shop || act == A_CLIMB || act == A_PERCH || act == A_DOWN) return;
  set(A_HIDE, irange(2500, 4500));
  emit(pos + 6, FEET - 28, 0, -0.3f, P_BANG, 12);
  float gain = std::min(2.0f, fun_budget);
  fun_budget -= gain;
  s.fun = clamp100(s.fun + gain);
}

inline void button(int slot) {
  tile_flash = slot;
  tile_flash_until = esphome::millis() + 200;
  if (slot == 0) feed();
  else if (slot == 1) mist();
  else if (slot == 2) offer_shell();
  else give_toy();
}

inline void input() {
  Event e = poll();
  if (e == NONE) return;
  uint32_t ms = esphome::millis();
  int x = event_x, y = event_y;
  if (view) {
    if (e == SWIPE_DOWN || e == TAP || e == SWIPE_UP) view = false;
    return;
  }
  if (e == SWIPE_UP) {
    view = true;
    view_until = ms + 25000;
    return;
  }
  if (e == TAP && y >= BAR) return button(std::clamp(x / 40, 0, 3));
  if (y < TANK_Y0 || y >= BAR) return;
  int cy = FEET - (int) climb;
  int cx = s.molting ? MOUND_X : (int) pos;
  bool on_crab = abs(x - cx) <= 6 + (int) (s.size * 2.5f) && y >= cy - 14 - (int) (s.size * 4) && y <= cy + 4;
  if (e == HOLD && on_crab) {
    info_until = ms + 6000;
    return;
  }
  if (e != TAP) return;
  if (abs(x - DISH_X) <= 8 && y >= FEET - 8 && y <= FEET + 6) return button(0);
  if (x >= MAT_X0 && y >= FEET - 20 && y <= FEET + 6 && !on_crab) return button(2);
  if (x >= MAT_X0 - 2 && x <= MAT_X0 + 39 && y >= 76 && y <= 87) return button(2);
  if (abs(x - 16) <= 8 && abs(y - 40) <= 9) return button(1);
  if (on_crab) return startle();
}

// =====================================================================================
// UI
// =====================================================================================
static const char *const IC_FOOD[] = {".......", "..o.o..", ".ooooo.", "bbbbbbb", ".bbbbb.", "..bbb..", "......."};
static const char *const IC_DROP[] = {"...b...", "..bbb..", ".bbbbb.", ".bwbbb.", "bwbbbbb", "bbbbbbb", ".bbbbb."};
static const char *const IC_STAR[] = {"...y...", "...y...", "yyyyyyy", ".yyyyy.", "..yyy..", ".yy.yy.", "yy...yy"};
static const char *const IC_SHELL[] = {"..ooo..", ".oOOOo.", "oOoooOo", "oOoOoOo", "oOOoOo.", ".ooooo.", "......."};
inline void icon7(int x, int y, int i, uint16_t tint = 0) {
  static const uint16_t C[] = {hex(0xd8a060), hex(0x9a6a44), hex(0x6cc2ee), hex(0xffffff), hex(0xf6d55c), hex(0xf0c8a8), hex(0xb07858)};
  switch (i) {
    case 0: sprite(x, y, IC_FOOD, 7, "ob", C); break;
    case 1: sprite(x, y, IC_DROP, 7, "bw", C + 2); break;
    case 2: sprite(x, y, IC_STAR, 7, "y", C + 4); break;
    default: sprite(x, y, IC_SHELL, 7, "oO", C + 5); break;
  }
  (void) tint;
}

inline const char *status_text(uint16_t &col) {
  col = hex(0x5a3d2e);
  uint16_t bad = hex(0xc0392b), good = hex(0x2f6f8a);
  uint32_t age = now_ts >= s.msg_ts ? now_ts - s.msg_ts : 0;
  if (shop) return col = good, "SHOPPING";
  if (s.molting) return "MOLTING";
  if (s.msg != M_NONE && age < 1800) {
    col = good;
    switch (s.msg) {
      case M_NEWSHELL: return "NEW SHELL";
      case M_UPGRADE: return "UPGRADE";
      case M_MOLTED: return "NEW SKIN";
      case M_DECOR: return "DECORATING";
    }
  }
  if (s.sleeping) return "ASLEEP";
  if (s.sulking) return col = bad, "SULKING";
  if (cramped()) return col = bad, "CRAMPED";
  if (pale()) return "SOFT SHELL";
  if (s.food < 25) return col = bad, "HUNGRY";
  if (s.humid < 25) return col = bad, "DRY";
  if (s.fun < 25) return col = bad, "BORED";
  if (s.mood > 75) return "HAPPY";
  return "CONTENT";
}

inline void draw_text_row() {
  char line[40];
  if (esphome::millis() < info_until) {
    uint32_t days = now_ts > s.born_ts ? (now_ts - s.born_ts) / 86400 : 0;
    snprintf(line, sizeof line, "%s  DAY %u  SHELLS %u", NAMES[s.name % NNAMES], (unsigned) days + 1, (unsigned) s.shells_total);
    text_center(W / 2, 14, line, hex(0x5a3d2e));
    return;
  }
  text(3, 14, NAMES[s.name % NNAMES], hex(0x5a3d2e));
  uint16_t col;
  const char *st = status_text(col);
  text(W - 3 - text_width(st), 14, st, col);
}

inline void draw_meters() {
  rect(0, 0, W, TOP, hex(0x2a2430));
  float fit = 100;
  if (cramped()) fit = std::max(0.0f, 40 - (s.size - shell_size(s.shell)) * 40);
  else fit = std::min(100.0f, 60 + (shell_size(s.shell) - s.size) * 30);
  float v[4] = {s.food, s.humid, s.fun, fit};
  bool flash = (esphome::millis() / 500) % 2;
  for (int i = 0; i < 4; i++) {
    int x0 = i * 40 + 3;
    icon7(x0, 2, i);
    rect(x0 + 10, 4, 26, 3, hex(0x4a3d55));
    int w = (int) roundf(v[i] * 26 / 100);
    uint16_t c = v[i] > 50 ? hex(0x7ad07a) : v[i] > 25 ? hex(0xf2c94c) : hex(0xe05a5a);
    if (v[i] < 15 && flash) c = hex(0x7a2a2a);
    rect(x0 + 10, 4, w, 3, c);
  }
}

inline void draw_bar() {
  uint32_t ms = esphome::millis();
  rect(0, BAR, W, H - BAR, hex(0x2e3440));
  hline(0, BAR, W, hex(0x4c566a));
  bool attn[4] = {s.food < 30 && !s.dish, s.humid < 30, cramped() && !unseen(), s.fun < 30};
  bool blink = (ms / 600) % 2;
  for (int i = 0; i < 4; i++) {
    int tx = i * 40 + 4, ty = BAR + 3;
    uint16_t tile = (i == tile_flash && ms < tile_flash_until) ? hex(0x6a7894) : hex(0x434c5e);
    rect(tx + 1, ty, 30, 22, tile);
    vline(tx, ty + 1, 20, tile);
    vline(tx + 31, ty + 1, 20, tile);
    int cx = tx + 16, cy = ty + 11;
    if (i == 0) {
      oval(cx, cy + 4, 9, 3, hex(0xc8704a), hex(0x9a5032));
      for (int k = 0; k < 5; k++) rect(cx - 6 + k * 3, cy - (k % 2), 2, 2, hex(0xd8a060));
    } else if (i == 1) {  // spray bottle
      rect(cx - 4, cy - 2, 8, 11, hex(0x7ac0e8));
      rect(cx - 3, cy - 1, 2, 8, hex(0xb8e4fa));
      rect(cx - 2, cy - 6, 4, 4, hex(0xe8e8e8));
      rect(cx + 2, cy - 6, 4, 2, hex(0xe8e8e8));
      put(cx + 7, cy - 6, hex(0xb8e4fa)), put(cx + 8, cy - 8, hex(0xb8e4fa)), put(cx + 8, cy - 4, hex(0xb8e4fa));
    } else if (i == 2) {
      Shell ic{};
      ic.shape = TALL, ic.pat = BANDS, ic.c1 = 3, ic.c2 = 0, ic.size10 = 30;
      draw_shell(cx, cy + 3, 6.5f, ic, 1, true, false);
    } else {  // leaf
      for (int k = -7; k <= 7; k++) {
        int w = 4 - abs(k) / 2;
        vline(cx + k, cy - w + 2, 2 * w, k % 3 ? hex(0x6ab04a) : hex(0x5a9a3a));
      }
      hline(cx - 8, cy + 2, 17, hex(0x3a6a2a));
    }
    if (attn[i] && blink) rect(tx + 25, ty + 2, 4, 4, hex(0xe8506a));
  }
}

inline void draw_bubble(int x, int y, int icon) {
  rect(x, y, 13, 11, WHITE);
  hline(x + 1, y - 1, 11, INK), hline(x + 1, y + 11, 11, INK);
  vline(x - 1, y + 1, 9, INK), vline(x + 13, y + 1, 9, INK);
  put(x - 2, y + 13, INK), put(x - 4, y + 15, INK);
  icon7(x + 3, y + 2, icon);
}

inline void draw_parts() {
  static const char *const HEART[] = {".r.r.", "rrrrr", ".rrr.", "..r.."};
  static const uint16_t HC[] = {hex(0xff6b8a)};
  for (auto &p : parts) {
    if (p.life <= 0) continue;
    int x = (int) p.x, y = (int) p.y;
    switch (p.kind) {
      case P_HEART: sprite(x - 2, y - 2, HEART, 4, "r", HC); break;
      case P_Z: text(x, y, "Z", p.life > 20 ? hex(0xcfd8ff) : hex(0x8a94c0)); break;
      case P_SPARK:
        put(x, y, WHITE), put(x - 1, y, hex(0xffe98a)), put(x + 1, y, hex(0xffe98a));
        put(x, y - 1, hex(0xffe98a)), put(x, y + 1, hex(0xffe98a));
        break;
      case P_DROP: put(x, y, hex(0xbfe6ff)), put(x, y + 1, hex(0x8ac8f0)); break;
      case P_SAND: put(x, y, hex(0xe8cc94)); break;
      case P_CRUMB: put(x, y, hex(0xd8a060)); break;
      case P_BANG: text(x, y, "!", hex(0xe8506a)); break;
      case P_Q: text(x, y, "?", hex(0x5a3d2e)); break;
      case P_SWEAT: put(x, y, hex(0x8fd0ff)), put(x, y + 1, hex(0x5fa8e8)); break;
    }
  }
}
inline void step_parts() {
  for (auto &p : parts) {
    if (p.life <= 0) continue;
    p.x += p.vx, p.y += p.vy;
    if (p.kind == P_SAND || p.kind == P_CRUMB) {
      p.vy += 0.12f;
      if (p.y > FEET + 2) p.life = 0;
    }
    if (p.kind == P_DROP && p.y > sand_top((int) p.x)) p.life = 0;
    if (p.kind == P_Z) p.x += sinf(p.life * 0.25f) * 0.3f;
    p.life--;
  }
}

inline void draw_hygrometer() {
  int cx = 16, cy = 40;
  disc(cx, cy, 7, hex(0x3a3a42));
  disc(cx, cy, 6, hex(0xf6f2e8));
  for (int k = 0; k <= 4; k++) {
    float a = 3.14159f * (1.1f + k * 0.2f);
    put(cx + (int) roundf(cosf(a) * 5), cy + (int) roundf(sinf(a) * 5), k < 1 ? hex(0xc0392b) : hex(0x5a5a62));
  }
  float a = 3.14159f * (1.1f + s.humid / 100.0f * 0.8f);
  line(cx, cy, cx + (int) roundf(cosf(a) * 5), cy + (int) roundf(sinf(a) * 5), s.humid < 30 ? hex(0xc0392b) : INK);
  char b[8];
  snprintf(b, sizeof b, "%d%%", (int) s.humid);
  text_center(cx, cy + 9, b, hex(0x3a4a5a));
}

inline void draw_fog(uint32_t ms) {
  if (ms >= fog_until) return;
  float t = (fog_until - ms) / 25000.0f;
  for (int y = TANK_Y0 + 2; y < FEET - 10; y += 3)
    for (int x = TANK_X0 + ((y / 3) % 2) * 2; x <= TANK_X1; x += 4) {
      uint32_t hs = (uint32_t) (x * 73856093u) ^ (uint32_t) (y * 19349663u);
      if ((hs % 100) < (uint32_t) (t * 45)) buf[y * W + x] = mix(buf[y * W + x], WHITE, 0.45f);
    }
}

inline void draw_collection() {
  rect(TANK_X0, TANK_Y0, TANK_X1 - TANK_X0 + 1, TANK_Y1 - TANK_Y0, hex(0x3a3040));
  char t[24];
  snprintf(t, sizeof t, "SHELLS %u", (unsigned) s.shells_total);
  text_center(W / 2, TANK_Y0 + 3, t, hex(0xf0e0c0));
  // the one it's wearing, then the past ones, newest first
  for (int i = 0; i <= s.past_n && i < 13; i++) {
    int col = i % 4, row = i / 4;
    if (row > 3) break;
    int cx = 24 + col * 37, cy = TANK_Y0 + 24 + row * 25;
    const Shell &sh = i == 0 ? s.shell : s.past[i - 1];
    if (i == 0) rect(cx - 15, cy - 13, 30, 23, hex(0x5a4a60));
    draw_shell(cx + 2, cy + 1, 7.5f, sh, 1, true);
  }
}

// =====================================================================================
inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(0xC4AB0001u);
  Save t;
  if (pref.load(&t) && t.version == VERSION && t.name < NNAMES && t.hue < 4 && t.tray_n <= 3 && t.past_n <= 12 &&
      t.shell.shape < NSHAPE && t.shell.pat < NPAT && std::isfinite(t.food) && std::isfinite(t.humid) &&
      std::isfinite(t.fun) && std::isfinite(t.size) && t.size >= 0.5f && t.size <= MAX_SIZE + 0.1f) {
    s = t;
  } else {
    fresh();
  }
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  pos = 80;
  set(A_IDLE, 1000);
  bg_dirty = true;
}

inline void maybe_save() {
  if (!caught_up) return;
  uint32_t ms = esphome::millis();
  if (ms - save_ms > 300000 || (urgent && ms - save_ms > 20000)) {
    pref.save(&s);
    save_ms = ms;
    dirty = urgent = false;
  }
}

inline void frame() {
  if (!bg) return;
  uint32_t ms = esphome::millis();
  if (ms - budget_ms > 60000) budget_ms = ms, fun_budget = std::min(10.0f, fun_budget + 1);
  advance();
  input();
  if (view && ms > view_until) view = false;
  behave();
  if (slide_slot >= 0) {
    float d = mat_x(slide_slot) - slide_x;
    if (fabsf(d) < 1.2f) slide_slot = -1;
    else slide_x += d > 0 ? 1.2f : -1.2f;
  }
  step_parts();
  think(ms);
  if (bg_dirty) build_bg();

  memcpy(buf, bg, W * H * 2);
  draw_hygrometer();
  if (view) {
    draw_collection();
  } else {
    draw_food(ms);
    if (s.toy) draw_toy(s.toy_x, ms);
    if (ms < skin_until && !s.molting) draw_skin(MOUND_X + 14, FEET);
    // shells on the mat (not the one being tried on)
    for (int i = 0; i < s.tray_n; i++) {
      if (shop && i == wear) continue;
      const Shell &sh = s.tray[i];
      float r = shell_r(sh);
      int sy = FEET - (int) (r * 0.9f), sx = mat_x(i);
      if (i == try_slot && drag_x >= 0) sx = (int) drag_x;
      else if (i == slide_slot) sx = (int) slide_x;
      draw_shell(sx, sy, r, sh, -1, true);
      if (!(s.tray_seen & (1 << i)) && (ms / 700) % 2) emit(sx + frange(-r, r), sy - r, 0, -0.3f, P_SPARK, 6);
    }
    if (loose_x >= 0) {
      float r = shell_r(s.shell);
      draw_shell((int) loose_x, FEET - (int) (r * 0.9f), r, s.shell, face, true);
    }
    int feet = FEET - (int) climb;
    if (s.molting && act == A_BURIED) {
      draw_mound(MOUND_X, FEET, ms);
    } else {
      const Shell *worn = wear == -2 ? nullptr : wear >= 0 ? &s.tray[wear] : &s.shell;
      float out = 1;
      uint32_t el = ms - act_start;
      if (act == A_HIDE) out = el < 1500 ? 0 : 0.3f;
      if (act == A_SLEEP) out = 0;
      if (s.molting && act == A_DIG) out = 1;
      bool walking = act == A_WALK || act == A_CLIMB || act == A_DOWN;
      int claw = 0, wob = 0;
      if (act == A_INSPECT || act == A_TOY || act == A_PICK) claw = ((ms / 180) % 2) ? 2 : 0;
      if (act == A_EAT) claw = ((ms / 300) % 2) ? 1 : 0;
      if (act == A_JOY) claw = ((ms / 150) % 2) ? 3 : 0;
      if (act == A_WIGGLE || act == A_STICK) wob = ((ms / 110) % 3) - 1;
      if (act == A_STRUGGLE) wob = ((ms / 70) % 3) - 1, claw = 2;
      if (worn && fit_score(*worn) <= -2 && walking) wob = ((ms / 300) % 2);
      if (act == A_DIG && s.molting) {
        float t = std::min(1.0f, el / 3500.0f);
        feet = FEET + (int) (t * 10);
        draw_crab((int) pos, feet, worn, out, false, claw, ((ms / 90) % 3) - 1);
        // the sand closes over it
        for (int y = FEET + 2; y < TANK_Y1; y++)
          for (int x = std::max(0, (int) pos - 20); x <= std::min(W - 1, (int) pos + 20); x++) buf[y * W + x] = bg[y * W + x];
        draw_mound(MOUND_X, FEET + (int) ((1 - t) * 6), ms);
      } else {
        draw_crab((int) pos, feet, worn, out, walking, claw, wob);
      }
    }
    draw_parts();
    draw_fog(ms);
    if (think_icon >= 0) {
      int bx = std::clamp((int) pos + 8, 2, W - 16);
      draw_bubble(bx, FEET - 30 - (int) (s.size * 5) - (int) climb, think_icon);
    }
  }
  draw_text_row();
  draw_meters();
  draw_bar();
  present();
  maybe_save();
}

}  // namespace crab
