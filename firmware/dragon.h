// Dragon: a pocket dragon that hatches from an egg and grows over weeks
//   (hatchling -> whelp at day 3 -> drake at day 8 -> adult at day 21, which lies curled around
//   the whole den). It hoards: trinkets you drop are carried to its pile, which grows and stays.
//   It admires and rearranges the pile, counts it every night and sleeps on it. Steal a trinket
//   (swipe up on the pile) and it notices, sulks, and some hours later fetches it back.
//   Needs (food, warmth, praise) drift with the real clock, also while the screen is off
//   (catch-up capped at 12 hours). It naps by the candle when cold and sneezes smoke or a little
//   flame now and then, which can singe the wall, a trinket, or relight the candle.
// Touch: tap the floor or air to drop a trinket, tap the dragon to praise it, hold it for details,
// swipe up on the pile to steal one; bottom row = food / candle / trinket. Drawn at 160x160.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>

#include "pixels.h"
#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"

namespace dragon {
using namespace px;

static const int TOP = 11, BAR = 134, FEET = 124;
static const int LANTERN_X = 14, FOOD_X = 46;
static const uint32_t HATCH_SECS = 20 * 60;
static const uint32_t VERSION = 0x44520001;
static const int MAXI = 40;

enum Stage : uint8_t { EGG, HATCHLING, WHELP, DRAKE, ADULT };
enum Kind : uint8_t { COIN, SILVER, RUBY, SAPPHIRE, EMERALD, SPOON, BUTTON, KEY, CUP, RING, THIMBLE, MARBLE,
                      CROWN, ORB, CHALICE, NKIND };
enum Msg : uint8_t { M_NONE, M_HATCHED, M_GREW, M_STOLEN, M_RECLAIMED, M_SINGED, M_RELIT, M_FULL };

static const char *const NAMES[] = {"EMBERLY", "SOOT",  "TINDER", "GRISELDA", "PIM",   "CINDERBY",
                                    "MOTT",    "BRAMBA", "FUME",  "OSKAR",    "KINDLE", "VESPERA"};
static const int NNAMES = 12;
static const char *const KIND_NAMES[] = {"COIN", "SILVER", "RUBY",  "SAPPHIRE", "EMERALD", "SPOON", "BUTTON", "KEY",
                                         "CUP",  "RING",   "THIMBLE", "MARBLE", "CROWN",   "ORB",   "CHALICE"};
static const uint8_t KIND_VALUE[] = {1, 2, 5, 5, 5, 3, 2, 4, 3, 6, 3, 4, 10, 9, 8};
static const char *const STAGES[] = {"EGG", "HATCHLING", "WHELP", "DRAKE", "ADULT"};
static const uint32_t SCHEME[][4] = {  // body, shade, belly, wing
    {0x5fae6a, 0x3f7e4a, 0xeee4a8, 0x3f8a58},
    {0xd8563a, 0xa03a28, 0xf6d08a, 0xa83a2a},
    {0x8a6ad0, 0x5e46a0, 0xf0d8f0, 0x6a4aa8},
    {0x4a7ab8, 0x2f5288, 0xd8e8f0, 0x3a5a90},
    {0xe0b040, 0xa87c20, 0xfff0c0, 0xb88a20}};

// Everything that survives a reboot.
struct Save {
  uint32_t version;
  uint32_t last_ts, laid_ts, hatch_ts, msg_ts, grumpy_until, last_count_day;
  float food, warmth, praise, mood, candle, sneeze_in;
  uint32_t steal_ts[4];
  uint8_t stolen[4], n_stolen;
  uint8_t items[MAXI], n_items, sooty[5];
  uint8_t pend[3], pend_n;
  uint8_t scorch_n, scorch_x[6], scorch_y[6];
  uint8_t stage, name, scheme, fav_kind, sleeping, msg, msg_arg, gen, last_count, warm_taps;
  uint16_t collected, thefts, reclaimed;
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

inline const uint16_t INK = hex(0x22161e);
inline const uint16_t WHITE = hex(0xffffff);
inline const uint16_t PINK = hex(0xff8fa8);

inline float clamp100(float v) { return v < 0 ? 0 : (v > 100 ? 100 : v); }
inline float local_hour(uint32_t ts) {
  int64_t t = (int64_t) ts + tz_off;
  int32_t d = (int32_t) (((t % 86400) + 86400) % 86400);
  return d / 3600.0f;
}
inline uint32_t local_day(uint32_t ts) { return (uint32_t) (((int64_t) ts + tz_off) / 86400); }
inline bool is_sooty(int i) { return s.sooty[i / 8] & (1 << (i % 8)); }
inline void set_sooty(int i, bool v) {
  if (v) s.sooty[i / 8] |= 1 << (i % 8);
  else s.sooty[i / 8] &= ~(1 << (i % 8));
}

// =====================================================================================
// animation state (not saved)
// =====================================================================================
enum Act : uint8_t { A_IDLE, A_WALK, A_EAT, A_PICK, A_PLACE, A_ADMIRE, A_PROUD, A_SLEEP, A_NAP, A_COUNT, A_GRUMPY,
                     A_SNEEZE, A_SULK, A_FETCH, A_AWAY, A_ARRANGE, A_HOP, A_NO, A_LOOK, A_YAWN };
inline float pos = 70, tgt = 70;
inline float head_y = 0;  // adult: height of the head above the floor
inline int face = 1, jump = 0;
inline uint8_t act = A_IDLE, after = A_IDLE;
inline uint32_t act_start = 0, act_end = 0, after_dur = 0;
inline int holding = -1;          // trinket kind in its mouth
inline bool holding_food = false;
inline int food_kind = -1;        // food on the floor
inline float food_y = 0, food_vy = 0;
inline uint32_t info_until = 0, next_z = 0, tile_flash_until = 0, wobble_until = 0;
inline uint32_t think_next = 0, think_until = 0, spicy_at = 0, flap_until = 0;
inline int think_icon = -1, tile_flash = -1, count_k = -1;
inline float praise_budget = 24;
inline uint32_t budget_ms = 0;
inline int fetch_i = -1;
struct Loose {
  float x, y, vy;
  int8_t kind;
};
inline Loose loose[3];
struct Fly {
  float x, y, vx, vy;
  int8_t kind;
};
inline Fly fly = {0, 0, 0, 0, -1};

enum PK : uint8_t { P_HEART, P_Z, P_SPARK, P_SMOKE, P_FLAME, P_BANG, P_NUM, P_CRUMB, P_SWEAT, P_SHELL };
struct Part {
  float x, y, vx, vy;
  uint8_t kind;
  int16_t life;
  int16_t val;
};
static const int NPART = 44;
inline Part parts[NPART];
inline void emit(float x, float y, float vx, float vy, uint8_t k, int life, int val = 0) {
  for (auto &p : parts)
    if (p.life <= 0) {
      p = {x, y, vx, vy, k, (int16_t) life, (int16_t) val};
      return;
    }
}
inline void set(uint8_t a, uint32_t dur) {
  act = a;
  act_start = esphome::millis();
  act_end = act_start + dur;
}
inline bool adult() { return s.stage == ADULT; }
inline void go(int x, uint8_t then, uint32_t dur) {
  tgt = std::clamp(x, adult() ? 30 : 16, adult() ? 150 : 148);
  after = then;
  after_dur = dur;
  act = A_WALK;
}
inline void message(uint8_t m, uint8_t arg = 0) {
  s.msg = m;
  s.msg_arg = arg;
  s.msg_ts = cur_ts;
  dirty = urgent = true;
}

// =====================================================================================
// hoard geometry
// =====================================================================================
inline int hoard_x() { return adult() ? 92 : 116; }
inline int hoard_base() { return adult() ? FEET - 13 : FEET; }
inline float hoard_h() { return s.n_items ? std::min(24.0f, 3 + sqrtf((float) s.n_items) * 3.6f) : 0; }
inline float hoard_w() { return std::min(28.0f, 8 + s.n_items * 0.8f); }
inline int hoard_surface(int x) {
  float hw = hoard_w(), d = (x - hoard_x()) / hw;
  if (fabsf(d) >= 1) return hoard_base();
  return hoard_base() - (int) (hoard_h() * powf(1 - d * d, 0.8f));
}
inline void item_pos(int i, int &x, int &y) {
  float u = fmodf(i * 0.618034f + 0.21f, 1.0f) * 2 - 1;
  x = hoard_x() + (int) (u * hoard_w() * 0.78f);
  // newer items sit on top; older ones sink in as the pile grows
  int sink = (int) ((s.n_items - 1 - i) * 0.35f);
  y = std::min(hoard_base(), hoard_surface(x) + 2 + std::min(sink, 8) + (i * 7) % 3);
}
inline int fav_index() {  // most treasured item in the pile
  int best = -1, bv = -1;
  for (int i = 0; i < s.n_items; i++) {
    int v = KIND_VALUE[s.items[i] % NKIND] + (s.items[i] == s.fav_kind ? 6 : 0) - (is_sooty(i) ? 2 : 0);
    if (v > bv) bv = v, best = i;
  }
  return best;
}
inline uint8_t random_kind() {
  float r = frand();
  if (r < 0.05f) return (uint8_t) irange(CROWN, CHALICE);
  if (r < 0.3f) return COIN;
  if (r < 0.4f) return SILVER;
  return (uint8_t) irange(RUBY, MARBLE);
}

// =====================================================================================
// simulation
// =====================================================================================
inline void lay_egg(uint32_t ts) {
  s.stage = EGG;
  s.laid_ts = ts;
  s.hatch_ts = 0;
  s.warm_taps = 0;
  s.food = 70, s.warmth = 80, s.praise = 60, s.mood = 70;
  s.candle = 10;
  s.sneeze_in = 1;
}
inline void fresh() {
  memset(&s, 0, sizeof s);
  s.version = VERSION;
  s.gen = 1;
  s.name = rnd() % NNAMES;
  s.scheme = frand() < 0.08f ? 4 : rnd() % 4;
  s.fav_kind = (uint8_t) irange(SPOON, MARBLE);
  lay_egg(0);
}

inline void add_item(uint8_t k) {
  if (s.n_items >= MAXI) {
    // full: the least loved thing gets nudged off the pile
    int lo = 0, lv = 99;
    for (int i = 0; i < s.n_items; i++) {
      int v = KIND_VALUE[s.items[i] % NKIND] + (s.items[i] == s.fav_kind ? 6 : 0);
      if (v < lv) lv = v, lo = i;
    }
    for (int i = lo; i < s.n_items - 1; i++) s.items[i] = s.items[i + 1], set_sooty(i, is_sooty(i + 1));
    s.n_items--;
  }
  set_sooty(s.n_items, false);
  s.items[s.n_items++] = k;
  s.collected++;
  s.mood = clamp100(s.mood + 4 + KIND_VALUE[k % NKIND]);
  s.last_count = s.n_items;
  dirty = urgent = true;
}

inline void steal(int i) {
  uint8_t k = s.items[i];
  for (int j = i; j < s.n_items - 1; j++) s.items[j] = s.items[j + 1], set_sooty(j, is_sooty(j + 1));
  s.n_items--;
  s.thefts++;
  if (s.n_stolen < 4) {
    s.stolen[s.n_stolen] = k;
    s.steal_ts[s.n_stolen] = cur_ts + (uint32_t) (frange(3, 9) * 3600);
    s.n_stolen++;
  }
  dirty = urgent = true;
}
inline void notice_theft() {
  s.grumpy_until = cur_ts + 2 * 3600;
  s.mood = clamp100(s.mood - 25);
  s.praise = clamp100(s.praise - 15);
  s.last_count = s.n_items;
  message(M_STOLEN, s.n_stolen ? s.stolen[s.n_stolen - 1] : 0);
}
inline void reclaim(int j) {
  uint8_t k = s.stolen[j];
  for (int i = j; i < 3; i++) s.stolen[i] = s.stolen[i + 1], s.steal_ts[i] = s.steal_ts[i + 1];
  s.n_stolen--;
  s.reclaimed++;
  add_item(k);
  s.grumpy_until = 0;
  s.mood = clamp100(s.mood + 15);
  message(M_RECLAIMED, k);
}

inline void hatch_now(uint32_t ts) {
  s.stage = HATCHLING;
  s.hatch_ts = ts;
  s.food = 60, s.warmth = 90, s.praise = 70;
  message(M_HATCHED);
  pos = 52;
  if (live) {
    for (int i = 0; i < 12; i++) emit(44, FEET - 10, frange(-1.5f, 1.5f), frange(-2.5f, -0.8f), P_SHELL, 50);
    set(A_HOP, 1500);
  }
}

inline bool bedtime(float h) {
  float bed = s.stage == HATCHLING ? 20.5f : 22.0f, wake = s.stage == HATCHLING ? 7.5f : 7.0f;
  return h >= bed || h < wake;
}
inline bool grumpy() { return cur_ts < s.grumpy_until; }

inline void step(uint32_t ts, float dt) {
  cur_ts = ts;
  float h = local_hour(ts);
  // the candle burns down
  if (s.candle > 0) s.candle = std::max(0.0f, s.candle - dt);
  if (s.stage == EGG) {
    if (s.laid_ts == 0) s.laid_ts = ts;
    uint32_t need = HATCH_SECS - std::min<uint32_t>(s.warm_taps * 20u, HATCH_SECS / 2);
    if (ts >= s.laid_ts + need) hatch_now(ts);
    return;
  }
  bool bed = bedtime(h);
  if (bed != (bool) s.sleeping) {
    s.sleeping = bed;
    dirty = true;
    if (!bed && s.n_items < s.last_count) notice_theft();  // morning check
  }
  float awake = s.sleeping ? 0.35f : 1.0f;
  s.food -= 4.5f * awake * dt;
  s.praise -= 4.0f * awake * dt;
  bool lit = s.candle > 0;
  bool near = adult() || (live ? pos < 40 : (act == A_NAP || s.sleeping));
  s.warmth += (lit ? (near ? 14.0f : -1.5f) : -4.5f) * dt;
  if (s.sleeping && lit) s.warmth += 3 * dt;  // the den keeps some heat overnight
  // eat dropped food (in the live view it walks over)
  if (!live && food_kind >= 0) s.food = clamp100(s.food + 30), food_kind = -1;
  // pending trinkets go straight on the pile when nobody's watching
  if (!live)
    while (s.pend_n) add_item(s.pend[--s.pend_n]);
  // a stolen thing comes back
  if (!s.sleeping)
    for (int j = 0; j < s.n_stolen; j++)
      if (ts >= s.steal_ts[j]) {
        if (!live) reclaim(j);
        break;
      }
  // nightly count
  uint32_t day = local_day(ts);
  if (!live && !s.sleeping && h >= 21 && s.last_count_day != day) {
    s.last_count_day = day;
    if (s.n_items < s.last_count) notice_theft();
    s.last_count = s.n_items;
  }
  float tm = (s.food + s.warmth + s.praise) / 3 + std::min(20.0f, s.n_items * 0.6f) - (grumpy() ? 30 : 0);
  s.mood += (tm - s.mood) * std::min(1.0f, dt * 0.3f);
  s.food = clamp100(s.food), s.warmth = clamp100(s.warmth), s.praise = clamp100(s.praise), s.mood = clamp100(s.mood);
  // growing up
  float age_d = ts > s.hatch_ts ? (ts - s.hatch_ts) / 86400.0f : 0;
  uint8_t st = age_d >= 21 ? ADULT : age_d >= 8 ? DRAKE : age_d >= 3 ? WHELP : HATCHLING;
  if (st != s.stage) {
    s.stage = st;
    message(M_GREW);
    bg_dirty = true;
    if (live) set(A_PROUD, 2500), pos = std::clamp((int) pos, 40, 130);
  }
}

inline void advance() {
  if (!time_ok) return;
  if (!caught_up) {
    caught_up = true;
    if (s.stage == EGG && s.laid_ts == 0) s.laid_ts = now_ts;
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
    if (s.sleeping) act = A_SLEEP, pos = hoard_x();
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
      else if (a * 0.45f + b * 0.85f > 0.45f) c = shade;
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
inline void tri(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
  int minx = std::min({x0, x1, x2}), maxx = std::max({x0, x1, x2});
  int miny = std::min({y0, y1, y2}), maxy = std::max({y0, y1, y2});
  float d = (float) ((y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2));
  if (fabsf(d) < 0.5f) return;
  for (int y = miny; y <= maxy; y++)
    for (int x = minx; x <= maxx; x++) {
      float a = ((y1 - y2) * (x - x2) + (x2 - x1) * (y - y2)) / d;
      float b = ((y2 - y0) * (x - x2) + (x0 - x2) * (y - y2)) / d;
      if (a >= -0.02f && b >= -0.02f && a + b <= 1.04f) put(x, y, c);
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

// trinkets, drawn with their bottom centre at (x, y)
inline void draw_item(int k, int x, int y, bool sooty, bool glow = false) {
  auto C = [&](uint32_t c) { return sooty ? mix(hex(c), hex(0x2a2220), 0.55f) : hex(c); };
  switch (k) {
    case COIN:
    case SILVER: {
      uint32_t f = k == COIN ? 0xf0c040 : 0xd8dce4, d = k == COIN ? 0xa87818 : 0x8a8e98;
      flat_oval(x, y - 2, 2, 2, C(d));
      flat_oval(x, y - 2, 1, 1, C(f));
      put(x - 1, y - 3, C(0xffffff));
    } break;
    case RUBY:
    case SAPPHIRE:
    case EMERALD: {
      uint32_t f = k == RUBY ? 0xe83a4a : k == SAPPHIRE ? 0x3a6ae8 : 0x2ac87a;
      uint32_t d = k == RUBY ? 0x9a1a2a : k == SAPPHIRE ? 0x1a3a9a : 0x188a4a;
      tri(x - 3, y - 3, x + 3, y - 3, x, y, C(d));
      rect(x - 2, y - 5, 5, 2, C(f));
      put(x - 1, y - 5, C(0xffffff)), put(x - 3, y - 4, C(f)), put(x + 3, y - 4, C(f));
    } break;
    case SPOON:
      line(x - 4, y - 1, x + 1, y - 3, C(0xc8ccd4));
      flat_oval(x + 3, y - 3, 2, 1, C(0xe0e4ec));
      put(x + 3, y - 4, C(0xffffff));
      break;
    case BUTTON:
      flat_oval(x, y - 2, 2, 2, C(0xe86aa0));
      put(x - 1, y - 2, C(0x8a2a5a)), put(x + 1, y - 2, C(0x8a2a5a));
      break;
    case KEY:
      flat_oval(x - 3, y - 2, 1, 1, C(0xd8a840));
      put(x - 3, y - 2, sooty ? C(0) : 0);
      hline(x - 2, y - 2, 5, C(0xd8a840));
      put(x + 2, y - 1, C(0xd8a840)), put(x + 1, y - 1, C(0xd8a840));
      if (!sooty) put(x - 3, y - 2, hex(0x5a4030));
      break;
    case CUP:
      rect(x - 2, y - 4, 4, 4, C(0xf0f0f0));
      hline(x - 2, y - 4, 4, C(0x5a8ad0));
      put(x + 2, y - 3, C(0xf0f0f0)), put(x + 3, y - 2, C(0xf0f0f0)), put(x + 2, y - 1, C(0xf0f0f0));
      break;
    case RING:
      put(x - 1, y - 1, C(0xf0c040)), put(x + 1, y - 1, C(0xf0c040)), put(x - 2, y - 2, C(0xf0c040));
      put(x + 2, y - 2, C(0xf0c040)), put(x - 1, y - 3, C(0xf0c040)), put(x + 1, y - 3, C(0xf0c040));
      put(x, y - 4, C(0x7ae8ff));
      break;
    case THIMBLE:
      rect(x - 2, y - 4, 4, 4, C(0xb0b4bc));
      put(x - 1, y - 3, C(0x6a6e78)), put(x + 1, y - 2, C(0x6a6e78)), hline(x - 1, y - 5, 2, C(0xb0b4bc));
      break;
    case MARBLE:
      flat_oval(x, y - 2, 2, 2, C(0x6ad0e0));
      put(x - 1, y - 3, C(0xffffff)), put(x + 1, y - 1, C(0xe86a4a)), put(x, y - 2, C(0xe86a4a));
      break;
    case CROWN:
      rect(x - 4, y - 3, 9, 3, C(0xf0c040));
      put(x - 4, y - 4, C(0xf0c040)), put(x, y - 5, C(0xf0c040)), put(x + 4, y - 4, C(0xf0c040));
      put(x - 2, y - 4, C(0xf0c040)), put(x + 2, y - 4, C(0xf0c040));
      put(x, y - 2, C(0xe83a4a)), put(x - 3, y - 2, C(0x3a6ae8)), put(x + 3, y - 2, C(0x2ac87a));
      break;
    case ORB:
      flat_oval(x, y - 3, 3, 3, C(0x8a4ad8));
      flat_oval(x - 1, y - 4, 1, 1, C(0xd8b0ff));
      put(x - 1, y - 5, C(0xffffff));
      break;
    default:  // chalice
      rect(x - 3, y - 6, 7, 3, C(0xf0c040));
      hline(x - 2, y - 3, 5, C(0xd8a030));
      vline(x, y - 2, 1, C(0xd8a030));
      hline(x - 2, y - 1, 5, C(0xf0c040));
      put(x - 2, y - 5, C(0xfff0a0)), put(x + 1, y - 5, C(0xe83a4a));
      break;
  }
  if (glow && !sooty && ((esphome::millis() / 300) % 4 == 0)) put(x + 2, y - 5, WHITE);
}

// =====================================================================================
// den background (rebuilt on the minute)
// =====================================================================================
inline void build_bg() {
  uint16_t *keep = buf;
  buf = bg;
  float h = hour + minute / 60.0f;
  // stone wall
  for (int y = TOP; y < 100; y++)
    for (int x = 0; x < W; x++) {
      int row = (y - TOP) / 9, off = (row % 2) * 7;
      bool mortar = (y - TOP) % 9 == 0 || ((x + off) % 14) == 0;
      uint32_t hs = (uint32_t) (((x + off) / 14) * 73856093u) ^ (uint32_t) (row * 19349663u);
      uint16_t stone = mix(hex(0x8a7a70), hex(0x6e625c), (hs % 5) / 5.0f);
      if (!mortar && ((x + off) % 14 == 1 || (y - TOP) % 9 == 1)) stone = mix(stone, WHITE, 0.12f);
      buf[y * W + x] = mortar ? hex(0x4e4440) : stone;
    }
  // window in the rock with the sky
  int wx = 116, wy = 30, ww = 30, wh = 26;
  for (int y = -3; y < wh + 3; y++)
    for (int x = -3; x < ww + 3; x++) {
      float dx = (x - ww / 2.0f) / (ww / 2.0f + 3), dy = y < 8 ? (y - 8) / 11.0f : 0;
      if (dx * dx + dy * dy > 1) continue;
      bool inner = x >= 0 && x < ww && y >= 0 && y < wh && ((x - ww / 2.0f) / (ww / 2.0f)) * ((x - ww / 2.0f) / (ww / 2.0f)) + (y < 8 ? ((y - 8) / 8.0f) * ((y - 8) / 8.0f) : 0) <= 1;
      put(wx + x, wy + y, inner ? mix(sky_at(h, true), sky_at(h, false), y / (float) wh) : hex(0x3a302c));
    }
  bool night = h < 6 || h >= 19.5f;
  if (night) {
    static const uint8_t SX[] = {5, 12, 20, 25, 9, 17}, SY[] = {6, 3, 8, 12, 14, 18};
    for (int i = 0; i < 6; i++) put(wx + SX[i], wy + SY[i], hex(0xe8e8ff));
    disc(wx + 21, wy + 7, 3, hex(0xf4f0d0));
    disc(wx + 22, wy + 6, 2, sky_at(h, true));
  } else if (h >= 6.5f && h < 18.5f) {
    flat_oval(wx + 8 + minute % 14, wy + 8, 4, 1, WHITE);
  }
  for (int x = 0; x < ww; x++) {  // far mountains
    int top = wh - 5 - (int) (4 * fabsf(sinf(x * 0.22f)));
    for (int y = top; y < wh; y++) put(wx + x, wy + y, night ? hex(0x1a2030) : hex(0x6a7a9a));
  }
  // scorch marks
  for (int i = 0; i < s.scorch_n && i < 6; i++) {
    int x = s.scorch_x[i], y = s.scorch_y[i];
    for (int j = -3; j <= 3; j++)
      for (int k = -4; k <= 4; k++)
        if (k * k + j * j * 2 <= 16 && ((x + k + y + j) % 3)) put(x + k, y + j, mix(get(x + k, y + j), hex(0x1a1210), 0.6f));
  }
  // floor
  for (int y = 100; y < BAR; y++)
    for (int x = 0; x < W; x++) {
      uint32_t hs = (uint32_t) (x * 2654435761u) ^ (uint32_t) (y * 40503u);
      uint16_t c = mix(hex(0x6a5a4a), hex(0x54483c), (y - 100) / 34.0f);
      if (y == 100) c = hex(0x3a302a);
      else if ((hs >> 8) % 11 == 0) c = mix(c, hex(0x8a7a66), 0.5f);
      buf[y * W + x] = c;
    }
  // a rug for the hoard
  flat_oval(hoard_x(), hoard_base() + 3, 36, 5, hex(0x8a2a3a));
  flat_oval(hoard_x(), hoard_base() + 3, 33, 4, hex(0xb84050));
  for (int x = hoard_x() - 30; x <= hoard_x() + 30; x += 6) put(x, hoard_base() + 3, hex(0xf0c040));
  // candle lantern on the floor
  int lx = LANTERN_X, ly = FEET;
  rect(lx - 5, ly - 16, 11, 16, hex(0x3a3434));
  rect(lx - 4, ly - 15, 9, 13, s.candle > 0 ? hex(0xf8e0a0) : hex(0x9a8a70));
  hline(lx - 6, ly - 17, 13, hex(0x2a2424));
  tri(lx - 5, ly - 17, lx + 5, ly - 17, lx, ly - 22, hex(0x2a2424));
  vline(lx, ly - 25, 3, hex(0x2a2424));
  vline(lx, ly - 15, 13, hex(0x3a3434));
  hline(lx - 4, ly - 9, 9, hex(0x3a3434));
  if (s.candle > 0)
    for (int j = -36; j <= 30; j++)
      for (int i = -12; i <= 50; i++) {
        float d = sqrtf(i * i + j * j * 1.4f);
        if (d < 46 && d > 5) add_light(lx + i, ly - 8 + j, (int) (34 * (1 - d / 46)), (int) (20 * (1 - d / 46)), 0);
      }
  // food dish spot
  flat_oval(FOOD_X, FEET + 2, 7, 2, hex(0x4a3e34));
  buf = keep;
  bg_dirty = false;
}

// =====================================================================================
// the dragon
// =====================================================================================
struct Col {
  uint16_t body, shade, belly, wing;
};
inline Col cols() {
  const uint32_t *c = SCHEME[s.scheme % 5];
  return {hex(c[0]), hex(c[1]), hex(c[2]), hex(c[3])};
}

// head with its snout pointing toward dir, centred at (hx, hy), scale k
inline void draw_head(int hx, int hy, float k, int dir, int eyes, bool open, bool horns) {
  Col c = cols();
  uint32_t ms = esphome::millis();
  if (horns) {
    for (int sd = 0; sd < 2; sd++) {
      int bx = hx - dir * (int) (k * (1.5f + sd * 1.6f)), by = hy - (int) (k * 2.8f);
      line(bx, by, bx - dir * (int) (k * 2.2f), by - (int) (k * 2.4f), hex(0xf0e4c8));
      line(bx + dir, by, bx - dir * (int) (k * 2.2f) + dir, by - (int) (k * 2.4f), hex(0xd8c8a8));
    }
  }
  oval(hx, hy, k * 4.0f, k * 3.4f, c.body, c.shade);
  int sx = hx + dir * (int) (k * 3.6f), sy = hy + (int) (k * 1.0f);
  oval(sx, sy, k * 2.6f, k * 1.9f, c.body, c.shade);
  put(sx + dir * (int) (k * 1.6f), sy - (int) (k * 0.8f), INK);  // nostril
  if (open) {
    hline(sx - (int) (k * 1.5f), sy + (int) (k * 0.9f), (int) (k * 3), hex(0x8a2a3a));
    put(sx, sy + (int) (k * 1.2f), PINK);
  } else {
    hline(std::min(sx, sx + dir * (int) (k * 1.8f)) - (dir < 0 ? 0 : 0), sy + (int) (k * 1.0f), (int) (k * 1.8f), mix(c.shade, INK, 0.4f));
  }
  // cheek frill
  put(hx - dir * (int) (k * 3.6f), hy + (int) (k * 1.2f), c.belly), put(hx - dir * (int) (k * 4.2f), hy + (int) (k * 0.6f), c.belly);
  // the eye
  int ex = hx + dir * (int) (k * 0.8f), ey = hy - (int) (k * 0.6f);
  int er = std::max(1, (int) (k * 1.2f));
  bool blink = ((ms + 900) % 4300) < 140;
  if (eyes == 1 || blink) {  // shut
    hline(ex - er, ey + 1, 2 * er + 1, INK);
  } else if (eyes == 2) {  // happy arcs
    put(ex - er, ey + 1, INK), hline(ex - er + 1, ey, 2 * er - 1, INK), put(ex + er, ey + 1, INK);
  } else if (eyes == 3) {  // cross
    line(ex - er, ey - er + 1, ex + er, ey - 1 + er, INK);
    line(ex - er, ey - 1 + er, ex + er, ey - er + 1, INK);
    hline(ex - er - 1, ey - er - 1, 2 * er + 3, INK);  // furrowed brow
  } else {
    disc(ex, ey, er, WHITE);
    disc(ex + dir * (er > 1 ? 1 : 0), ey, std::max(1, er - 1), INK);
    put(ex + dir * (er > 1 ? 1 : 0) - 1, ey - 1, WHITE);
  }
}

inline void wing(int sx, int sy, float k, int dir, float flap, uint16_t col, uint16_t rib) {
  int tx = sx - dir * (int) (k * 5), ty = sy - (int) (k * (6 + flap * 4));
  int bx = sx - dir * (int) (k * 7), by = sy + (int) (k * 1);
  tri(sx, sy, tx, ty, bx, by, col);
  tri(tx, ty, bx, by, bx - dir * (int) (k * 1.5f), ty + (int) (k * 3), col);
  line(sx, sy, tx, ty, rib);
  line(tx, ty, bx - dir * (int) (k * 1.5f), ty + (int) (k * 3), rib);
  line(tx, ty, bx, by, rib);
}

inline float stage_k() { return s.stage == HATCHLING ? 1.05f : s.stage == WHELP ? 1.35f : 1.75f; }

// Small dragon standing (hatchling / whelp / drake). cx = middle of the body.
inline void draw_small(int cx, int feet, int eyes, bool open, float flap, bool curled) {
  Col c = cols();
  uint32_t ms = esphome::millis();
  float k = stage_k();
  bool walking = act == A_WALK || act == A_FETCH;
  int lift = jump + (walking && (ms / 150) % 2 ? 1 : 0);
  float rx = 6.5f * k, ry = 5.0f * k;
  if (curled) {
    // asleep: a round loaf with the tail wrapped round and the head tucked in
    int cy = feet - (int) (ry * 0.9f);
    int breathe = (ms / 1400) % 2;
    for (int t = 0; t <= 14; t++) {
      float a = 0.3f + t / 14.0f * 2.6f;
      int x = cx + (int) (cosf(a) * rx * 1.1f), y = cy + (int) (sinf(a) * ry * 0.7f) + 2;
      disc(x, y, std::max(1, (int) (k * (2.6f - t * 0.15f))), t % 3 ? c.body : c.shade);
    }
    oval(cx, cy - breathe, rx * 1.05f, ry * 0.85f + breathe, c.body, c.shade);
    for (int i = -2; i <= 2; i++) put(cx + i * (int) (k * 2.5f), cy - (int) (ry * 0.85f) - breathe - 1, c.shade);
    if (s.stage > HATCHLING) wing(cx - (int) (k * 1), cy - (int) (ry * 0.5f), k * 0.7f, -1, -0.5f, c.wing, mix(c.wing, INK, 0.4f));
    draw_head(cx + (int) (rx * 0.75f), cy + (int) (ry * 0.15f), k * 0.9f, 1, 1, false, s.stage >= WHELP);
    return;
  }
  int cy = feet - (int) (ry + 2.2f * k) - lift;
  int dir = face;
  // tail
  int tx0 = cx - dir * (int) (rx * 0.8f), ty0 = cy + (int) (ry * 0.3f);
  float wag = sinf(ms * 0.004f) * 2;
  int px_ = tx0, py_ = ty0;
  for (int t = 1; t <= 10; t++) {
    float u = t / 10.0f;
    int x = tx0 - dir * (int) (u * 11 * k), y = ty0 + (int) (sinf(u * 3.0f) * 2 * k - u * u * 5 * k + wag * u);
    int r = std::max(0, (int) (k * (2.4f - u * 2.0f)));
    disc(x, y, r, c.shade);
    if (r > 0) disc(x, y - (r > 1), r - 1 > 0 ? r - 1 : 0, c.body);
    px_ = x, py_ = y;
  }
  if (s.stage >= WHELP) tri(px_, py_ - (int) (2 * k), px_ - dir * (int) (3 * k), py_, px_, py_ + (int) (2 * k), c.wing);
  // far legs
  int step = walking ? (int) ((ms / 150) % 2) : 0;
  oval(cx - dir * (int) (rx * 0.55f) + (step ? 1 : -1), feet - (int) (1.5f * k), 1.6f * k, 2.0f * k, c.shade, c.shade, false);
  oval(cx + dir * (int) (rx * 0.5f) + (step ? -1 : 1), feet - (int) (1.5f * k), 1.6f * k, 2.0f * k, c.shade, c.shade, false);
  // body
  oval(cx, cy, rx, ry, c.body, c.shade);
  // belly plates
  for (int j = 0; j < (int) (ry * 1.1f); j++) {
    int y = cy + (int) (ry * 0.05f) + j / 2 * 2 - (int) (ry * 0.1f);
    int half = (int) (rx * 0.42f * sqrtf(std::max(0.0f, 1 - (j / (ry * 1.1f)) * (j / (ry * 1.1f)))));
    if (half <= 0) continue;
    hline(cx + dir * (int) (rx * 0.25f) - half, y, 2 * half + 1, (j % 2) ? mix(c.belly, c.shade, 0.25f) : c.belly);
  }
  // back spines
  if (s.stage >= WHELP)
    for (int i = -2; i <= 1; i++) {
      int x = cx + dir * i * (int) (k * 2.6f), y = cy - (int) (ry * 0.95f) + abs(i) / 2;
      tri(x - 1, y + 1, x + 1, y + 1, x - dir, y - (int) (k * 1.6f), c.wing);
    }
  // near legs
  oval(cx - dir * (int) (rx * 0.45f) + (step ? -1 : 1), feet - (int) (1.6f * k), 1.8f * k, 2.2f * k, c.body, c.shade);
  oval(cx + dir * (int) (rx * 0.6f) + (step ? 1 : -1), feet - (int) (1.6f * k), 1.8f * k, 2.2f * k, c.body, c.shade);
  hline(cx + dir * (int) (rx * 0.6f) + (step ? 1 : -1) - 1, feet, 3, hex(0xf0e4c8));
  // wing on the back
  float wk = s.stage == HATCHLING ? 0.45f : s.stage == WHELP ? 0.75f : 1.0f;
  wing(cx - dir * (int) (k * 0.5f), cy - (int) (ry * 0.55f), k * wk, dir, flap, c.wing, mix(c.wing, INK, 0.45f));
  // neck and head
  int hx = cx + dir * (int) (rx + 2.6f * k), hy = cy - (int) (ry * 0.9f + 1.6f * k);
  if (act == A_EAT || act == A_PICK || act == A_ARRANGE) hy += (int) (ry * 0.9f), hx += dir * (int) k;
  if (act == A_SULK) hy += (int) (k * 2);
  for (int t = 0; t <= 4; t++) {
    int x = cx + dir * (int) (rx * 0.7f) + (hx - cx - dir * (int) (rx * 0.7f)) * t / 4;
    int y = cy - (int) (ry * 0.3f) + (hy - cy + (int) (ry * 0.3f)) * t / 4;
    disc(x, y, (int) (k * 2.4f), c.body);
  }
  draw_head(hx, hy, k, dir, eyes, open, s.stage >= WHELP);
  if (holding >= 0) draw_item(holding, hx + dir * (int) (k * 6), hy + (int) (k * 3.5f), false);
  if (holding_food) disc(hx + dir * (int) (k * 6), hy + (int) (k * 2.5f), 2, hex(0xb8683a));
}

// The adult lies in a ring around the den with its hoard inside; only the head moves.
static const int RCX = 88, RCY = 97, RRX = 64, RRY = 25;
inline void ring_pt(float a, int &x, int &y) {
  x = RCX + (int) (cosf(a) * RRX);
  y = RCY + (int) (sinf(a) * RRY);
}
inline void draw_ring(bool front, float flap) {
  Col c = cols();
  uint32_t ms = esphome::millis();
  const float A0 = 1.05f, A1 = A0 + 6.0f;  // neck base .. tail tip, clockwise
  int breathe = (ms / 1600) % 2;
  // three passes over the coil: spines and outline, body, then belly and scale marks
  for (int pass = 0; pass < 3; pass++)
    for (int i = 140; i >= 0; i--) {
      float t = i / 140.0f, a = A0 + (A1 - A0) * t;
      bool fr = sinf(a) > -0.05f;
      if (fr != front) continue;
      int x, y;
      ring_pt(a, x, y);
      float r = 2 + 9.5f * powf(1 - t, 0.7f) + (t < 0.6f ? breathe : 0);
      int cy = y - (int) (r / 3);
      if (pass == 0) {
        if (r > 3 && i % 7 == 0) tri(x - 2, cy - (int) (r * 0.6f), x + 2, cy - (int) (r * 0.6f), x - 1, cy - (int) r - 4, c.wing);
        flat_oval(x, cy, (int) r + 1, (int) (r * 0.8f) + 1, INK);
      } else if (pass == 1) {
        oval(x, cy, r, r * 0.8f, c.body, c.shade, false);
      } else {
        if (fr) put(x, cy + (int) (r * 0.6f), c.belly), put(x, cy + (int) (r * 0.6f) - 1, mix(c.belly, c.shade, 0.3f));
        if (i % 9 == 0 && r > 4) {
          put(x - 1, cy - (int) (r * 0.3f), c.shade), put(x, cy - (int) (r * 0.35f), c.shade), put(x + 1, cy - (int) (r * 0.3f), c.shade);
        }
        if (i % 13 == 0) put(x - (int) (r / 3), cy - (int) (r / 2), mix(c.body, WHITE, 0.4f));
      }
    }
  if (!front) {
    // folded wings on the far side of the coil
    int wx, wy;
    ring_pt(4.5f, wx, wy);
    wing(wx + 6, wy - 6, 2.2f, 1, flap, c.wing, mix(c.wing, INK, 0.45f));
    ring_pt(5.3f, wx, wy);
    wing(wx + 4, wy - 4, 1.8f, 1, flap * 0.8f - 0.2f, mix(c.wing, c.body, 0.2f), mix(c.wing, INK, 0.45f));
  } else {
    // front paws and the tail tip
    for (float a : {1.5f, 2.45f}) {
      int x, y;
      ring_pt(a, x, y);
      oval(x + 2, FEET - 3, 4.5f, 3.0f, c.body, c.shade);
      for (int k = 0; k < 3; k++) put(x + k * 2, FEET, hex(0xf0e4c8));
    }
    int tx, ty;
    ring_pt(A1, tx, ty);
    tri(tx, ty - 5, tx + 6, ty - 1, tx, ty + 3, c.wing);
  }
}
inline void draw_adult(int hx, int hy, int eyes, bool open) {
  Col c = cols();
  int nx, ny;
  ring_pt(1.05f, nx, ny);
  ny -= 4;
  // neck: a curve from the coil up to the head
  int mx = (nx + hx) / 2 + 6, my = std::min(ny, hy) - 14;
  for (int i = 0; i <= 24; i++) {
    float t = i / 24.0f, u = 1 - t;
    int x = (int) (u * u * nx + 2 * u * t * mx + t * t * hx), y = (int) (u * u * ny + 2 * u * t * my + t * t * hy);
    int r = (int) (8 - t * 3);
    oval(x, y, r, r * 0.85f, c.body, c.shade, false);
    if (i % 3 == 0) put(x + face * (r - 1), y + r / 2, c.belly);
  }
  draw_head(hx, hy, 2.0f, face, eyes, open, true);
  if (holding >= 0) draw_item(holding, hx + face * 12, hy + 7, false);
  if (holding_food) disc(hx + face * 12, hy + 5, 3, hex(0xb8683a));
}

inline void draw_hoard() {
  uint32_t ms = esphome::millis();
  int hx = hoard_x(), base = hoard_base();
  if (s.n_items == 0) return;
  float hw = hoard_w();
  for (int x = hx - (int) hw; x <= hx + (int) hw; x++) {
    int top = hoard_surface(x);
    for (int y = top; y <= base; y++) {
      uint32_t hs = (uint32_t) (x * 2654435761u) ^ (uint32_t) (y * 2246822519u);
      uint16_t c = ((hs >> 7) % 5 == 0) ? hex(0xa87818) : ((hs >> 11) % 7 == 0) ? hex(0xfff0a0) : hex(0xe0b038);
      if (y == top) c = hex(0xf8d860);
      put(x, y, c);
    }
  }
  int fav = fav_index();
  for (int i = 0; i < s.n_items; i++) {
    int x, y;
    item_pos(i, x, y);
    draw_item(s.items[i], x, y, is_sooty(i), i == fav);
    if (i == count_k) {
      put(x - 4, y - 7, WHITE), put(x + 4, y - 7, WHITE), put(x, y - 9, WHITE);
    }
  }
  // glints
  int g = (ms / 350) % 9;
  int gx = hx - (int) hw + 4 + g * (int) (hw * 2 - 8) / 9;
  put(gx, hoard_surface(gx) + 1, WHITE);
}

inline void draw_egg(int cx, int feet) {
  uint32_t ms = esphome::millis();
  flat_oval(cx, feet - 1, 13, 3, hex(0x8a7050));
  for (int i = -11; i <= 11; i += 3) put(cx + i, feet - 2 - (i & 1), hex(0xc8a870));
  int wob = ms < wobble_until ? (((ms / 80) % 2) ? 1 : -1) : 0;
  uint32_t need = HATCH_SECS - std::min<uint32_t>(s.warm_taps * 20u, HATCH_SECS / 2);
  float p = (time_ok && s.laid_ts) ? std::clamp((now_ts - s.laid_ts) / (float) need, 0.0f, 1.0f) : 0;
  if (!wob && p > 0.6f && (ms / 2200) % 2 == 0 && (ms / 100) % 2) wob = ((ms / 200) % 2) ? 1 : -1;
  Col c = cols();
  int ex = cx + wob, ey = feet - 12;
  oval(ex, ey, 8, 11, c.body, c.shade);
  for (int j = -8; j <= 8; j += 4)
    for (int i = -6; i <= 6; i += 4) put(ex + i + ((j / 4) % 2) * 2, ey + j, mix(c.body, WHITE, 0.35f));
  if (p > 0.5f) {
    int n = p > 0.85f ? 7 : 4;
    static const int8_t CX[] = {-3, -2, -1, 0, 1, 2, 3}, CY[] = {-3, -4, -3, -4, -3, -4, -3};
    for (int i = 0; i < n; i++) put(ex + CX[i], ey + CY[i], INK);
  }
}

inline void draw_food_item(int k, int x, int y) {
  switch (k) {
    case 0:  // roast leg
      flat_oval(x, y - 3, 4, 3, hex(0xb8683a));
      flat_oval(x - 1, y - 4, 2, 1, hex(0xd88a50));
      line(x + 3, y - 2, x + 6, y, hex(0xf0e8d8));
      put(x + 6, y - 1, hex(0xf0e8d8)), put(x + 7, y, hex(0xf0e8d8));
      break;
    case 1:  // fish
      flat_oval(x, y - 2, 4, 2, hex(0x8ab0d0));
      tri(x - 4, y - 2, x - 7, y - 5, x - 7, y + 1, hex(0x6a90b0));
      put(x + 2, y - 3, INK);
      break;
    case 2:  // apple
      disc(x, y - 3, 3, hex(0xd83a3a));
      put(x - 1, y - 5, hex(0xff8a8a)), vline(x, y - 7, 2, hex(0x5a3a1a)), put(x + 1, y - 7, hex(0x5aa83a));
      break;
    default:  // chili pepper
      line(x - 4, y - 1, x + 3, y - 3, hex(0xe8301a));
      line(x - 3, y - 1, x + 3, y - 2, hex(0xe8301a));
      line(x - 4, y, x + 2, y - 2, hex(0xb8200a));
      put(x + 4, y - 4, hex(0x3a8a2a)), put(x + 5, y - 4, hex(0x3a8a2a));
      break;
  }
}

// =====================================================================================
// behaviour
// =====================================================================================
inline float speed() {
  float v = s.stage == HATCHLING ? 0.55f : s.stage == WHELP ? 0.8f : 1.0f;
  if (adult()) v = 1.3f;
  if (s.warmth < 25) v *= 0.6f;
  return v;
}
inline int pile_side() { return hoard_x() - (int) hoard_w() - (int) (stage_k() * 8); }

inline void sneeze() {
  set(A_SNEEZE, 900);
  float k = adult() ? 2.0f : stage_k();
  int hx = adult() ? (int) pos : (int) pos + face * (int) (6.5f * k + 6 * k);
  int hy = adult() ? (int) head_y : FEET - (int) (12 * k);
  bool flame = frand() < 0.35f || esphome::millis() < spicy_at + 20000;
  if (!flame) {
    for (int i = 0; i < 5; i++) emit(hx + face * 3, hy, face * frange(0.2f, 0.8f), frange(-0.6f, -0.2f), P_SMOKE, 50);
    return;
  }
  for (int i = 0; i < 14; i++) emit(hx + face * 4, hy + frange(-1, 1), face * frange(1.2f, 2.6f), frange(-0.4f, 0.3f), P_FLAME, 12);
  int fx = hx + face * 20, fy = hy;
  if (s.candle <= 0 && abs(fx - LANTERN_X) < 26) {
    s.candle = 10;
    bg_dirty = true;
    message(M_RELIT);
    return;
  }
  // singe a trinket if the pile is in the way, otherwise the wall
  for (int i = s.n_items - 1; i >= 0; i--) {
    int x, y;
    item_pos(i, x, y);
    if (abs(x - fx) < 10 && abs(y - fy) < 12 && frand() < 0.5f) {
      set_sooty(i, true);
      message(M_SINGED, s.items[i]);
      return;
    }
  }
  if (frand() < 0.5f) {
    int i = s.scorch_n < 6 ? s.scorch_n++ : rnd() % 6;
    s.scorch_x[i] = (uint8_t) std::clamp(fx, 6, 154);
    s.scorch_y[i] = (uint8_t) std::clamp(fy - 4, TOP + 12, 96);
    bg_dirty = true;
    dirty = true;
  }
}

inline void decide() {
  uint32_t ms = esphome::millis();
  float h = hour + minute / 60.0f;
  head_y = FEET - 30;
  uint32_t day = local_day(now_ts);
  // nightly count
  if (h >= 21 && s.last_count_day != day && s.n_items > 0) {
    s.last_count_day = day;
    count_k = -1;
    return go(adult() ? hoard_x() - 18 : pile_side(), A_COUNT, 600 * s.n_items + 1500);
  }
  if (food_kind >= 0 && food_y >= FEET - 1) return go(FOOD_X + (adult() ? 0 : -(int) (14 * stage_k())), A_EAT, 2400);
  for (int i = 0; i < 3; i++)
    if (loose[i].kind >= 0 && loose[i].vy == 0) {
      int off = adult() ? 0 : (int) (12 * stage_k());
      return go((int) loose[i].x - (loose[i].x > pos ? off : -off), A_PICK, 700);
    }
  for (int j = 0; j < s.n_stolen; j++)
    if (now_ts >= s.steal_ts[j]) {
      fetch_i = j;
      return go(adult() ? 40 : -40, A_AWAY, adult() ? 9000 : 14000);
    }
  if (grumpy() && frand() < 0.5f) return set(A_GRUMPY, 2500);
  float r = frand();
  if (s.warmth < 40 && s.candle > 0 && r < 0.6f) return go(LANTERN_X + (adult() ? 30 : 16 + (int) (6 * stage_k())), A_NAP, irange(12000, 25000));
  if (s.praise < 25 && r < 0.3f) return set(A_SULK, irange(4000, 7000));
  if (ms > spicy_at + 6000 && ms < spicy_at + 30000 && r < 0.6f) return sneeze();
  r = frand();
  if (s.n_items && (r -= 0.22f) < 0) return go(adult() ? hoard_x() - 6 : pile_side(), A_ADMIRE, irange(2500, 5000));
  if (s.n_items > 2 && (r -= 0.1f) < 0) return go(adult() ? hoard_x() + irange(-10, 10) : pile_side(), A_ARRANGE, 2200);
  if ((r -= 0.03f) < 0) return sneeze();
  if ((r -= 0.08f) < 0 && !adult()) return set(A_HOP, 700);
  if ((r -= 0.06f) < 0) return set(A_YAWN, 1800);
  if ((r -= 0.06f) < 0) return go(adult() ? 140 : 128, A_LOOK, 2500);
  if (r < 0.4f) return go(irange(adult() ? 40 : 24, adult() ? 140 : 140), A_IDLE, irange(1500, 4000));
  set(A_IDLE, irange(2000, 5000));
}

inline void behave() {
  uint32_t ms = esphome::millis();
  jump = 0;
  // falling things
  for (auto &l : loose)
    if (l.kind >= 0 && l.vy != 0) {
      l.vy += 0.35f;
      l.y += l.vy;
      if (l.y >= FEET) {
        l.y = FEET;
        l.vy = fabsf(l.vy) > 2 ? -l.vy * 0.35f : 0;
        emit(l.x, FEET - 2, 0, -0.3f, P_SPARK, 6);
      }
    }
  if (food_kind >= 0 && food_y < FEET) food_vy += 0.35f, food_y = std::min((float) FEET, food_y + food_vy);
  if (fly.kind >= 0) {
    fly.x += fly.vx, fly.y += fly.vy, fly.vy -= 0.05f;
    if (fly.y < -10) fly.kind = -1;
  }
  if (s.stage == EGG) return;
  if (s.sleeping) {
    if (act == A_COUNT || act == A_WALK) {
    } else if (act != A_SLEEP) {
      int sx = adult() ? hoard_x() - 10 : hoard_x();
      if (fabsf(pos - sx) > 2) return go(sx, A_SLEEP, 0);
      set(A_SLEEP, 0);
    }
    if (act == A_SLEEP && ms > next_z) {
      next_z = ms + 2000;
      int zy = adult() ? FEET - 28 : hoard_base() - (int) hoard_h() - 14;
      emit(pos + 6, zy, 0.15f, -0.3f, P_Z, 40);
    }
    if (act == A_SLEEP) return;
  } else if (act == A_SLEEP) {
    set(A_YAWN, 2000);
  }
  if (act == A_WALK) {
    float d = tgt - pos, v = speed();
    if (fabsf(d) > 0.5f) face = d > 0 ? 1 : -1;
    if (fabsf(d) <= v) {
      pos = tgt;
      set(after, after_dur);
      if (after == A_ADMIRE || after == A_COUNT || after == A_ARRANGE) face = adult() ? 1 : (pos < hoard_x() ? 1 : -1);
      if (after == A_NAP) face = -1;
      if (after == A_EAT && !adult()) face = FOOD_X > pos ? 1 : -1;
      if (after == A_COUNT) count_k = -1;
      if (after == A_PICK && !adult())
        for (auto &l : loose)
          if (l.kind >= 0) face = l.x > pos ? 1 : -1;
    } else {
      pos += d > 0 ? v : -v;
    }
    return;
  }
  uint32_t el = ms - act_start;
  switch (act) {
    case A_EAT:
      if (el > 600 && food_kind >= 0) {
        for (int i = 0; i < 4; i++) emit(FOOD_X, FEET - 4, frange(-0.8f, 0.8f), frange(-1.2f, -0.4f), P_CRUMB, 20);
        if (food_kind == 3) spicy_at = ms;
        food_kind = -1;
        s.food = clamp100(s.food + 30);
        s.mood = clamp100(s.mood + 3);
        dirty = true;
      }
      if (ms >= act_end) set(A_HOP, 600), emit(pos, FEET - 30, 0, -0.5f, P_HEART, 26);
      return;
    case A_PICK:
      if (ms < act_end) return;
      for (auto &l : loose)
        if (l.kind >= 0 && l.vy == 0 && fabsf(l.x - pos) < 30) {
          holding = l.kind;
          l.kind = -1;
          break;
        }
      if (holding < 0) return set(A_LOOK, 800);
      face = hoard_x() > pos ? 1 : -1;
      go(adult() ? hoard_x() - 8 : pile_side(), A_PLACE, 900);
      return;
    case A_PLACE:
      if (ms < act_end) return;
      if (holding >= 0) {
        // take it out of the pending list, then onto the pile
        for (int i = 0; i < s.pend_n; i++)
          if (s.pend[i] == holding) {
            for (int j = i; j < s.pend_n - 1; j++) s.pend[j] = s.pend[j + 1];
            s.pend_n--;
            break;
          }
        add_item((uint8_t) holding);
        if (s.n_items == MAXI) message(M_FULL);
        holding = -1;
        int x, y;
        item_pos(s.n_items - 1, x, y);
        for (int i = 0; i < 6; i++) emit(x, y - 3, frange(-1, 1), frange(-1.2f, -0.3f), P_SPARK, 14);
      }
      set(A_ADMIRE, 2500);
      return;
    case A_ADMIRE:
      if (el % 900 < 50 && s.n_items) {
        int x, y;
        item_pos(irange(0, s.n_items - 1), x, y);
        emit(x, y - 4, 0, -0.3f, P_SPARK, 10);
      }
      break;
    case A_ARRANGE:
      if (ms >= act_end && s.n_items > 2) {
        int a = irange(0, s.n_items - 1), b = irange(0, s.n_items - 1);
        std::swap(s.items[a], s.items[b]);
        bool sa = is_sooty(a), sb = is_sooty(b);
        set_sooty(a, sb), set_sooty(b, sa);
        int x, y;
        item_pos(b, x, y);
        emit(x, y - 4, 0, -0.3f, P_SPARK, 10);
        dirty = true;
      }
      break;
    case A_COUNT: {
      int k = (int) (el / 600);
      if (k != count_k && k < s.n_items) {
        count_k = k;
        int x, y;
        item_pos(k, x, y);
        emit(x, y - 10, 0, -0.25f, P_NUM, 16, k + 1);
      }
      if (ms >= act_end) {
        count_k = -1;
        if (s.n_items < s.last_count) {
          cur_ts = now_ts;
          notice_theft();
          set(A_GRUMPY, 3000);
          emit(pos, FEET - 40, 0, -0.4f, P_BANG, 16);
          return;
        }
        s.last_count = s.n_items;
        dirty = true;
        emit(pos, FEET - 36, 0, -0.5f, P_HEART, 26);
        set(A_PROUD, 2000);
        return;
      }
      return;
    }
    case A_GRUMPY:
      if (el % 500 < 50) emit(pos + face * 8, FEET - 26, face * 0.3f, -0.5f, P_SMOKE, 40);
      if (!adult()) jump = (el / 250) % 2;
      break;
    case A_SULK:
      face = -1;
      if (el % 1800 < 50) emit(pos, FEET - 26, 0, 0.3f, P_SWEAT, 12);
      break;
    case A_NAP:
      if (ms > next_z) next_z = ms + 2400, emit(pos, FEET - 24, 0.15f, -0.3f, P_Z, 40);
      break;
    case A_HOP: jump = el < 700 ? (int) (sinf(el / 700.0f * 3.14159f) * 5) : 0; break;
    case A_PROUD: jump = (int) (sinf(fmodf(el / 500.0f, 1.0f) * 3.14159f) * 3); break;
    case A_NO: face = (el / 160) % 2 ? 1 : -1; break;
    case A_AWAY:
      // off screen (or the adult's head out of sight) looking for the stolen thing
      if (ms >= act_end && fetch_i >= 0 && fetch_i < s.n_stolen) {
        holding = s.stolen[fetch_i];
        uint8_t k = s.stolen[fetch_i];
        for (int i = fetch_i; i < 3; i++) s.stolen[i] = s.stolen[i + 1], s.steal_ts[i] = s.steal_ts[i + 1];
        s.n_stolen--;
        s.reclaimed++;
        s.grumpy_until = 0;
        cur_ts = now_ts;
        message(M_RECLAIMED, k);
        // add_item happens when it's put down; keep it pending so a reboot doesn't lose it
        if (s.pend_n < 3) s.pend[s.pend_n++] = k;
        fetch_i = -1;
        pos = adult() ? 40 : -30;
        go(adult() ? hoard_x() - 8 : pile_side(), A_PLACE, 900);
      }
      return;
    default: break;
  }
  if (ms >= act_end) decide();
}

inline void think(uint32_t ms) {
  if (s.stage == EGG || s.sleeping || act == A_COUNT || act == A_AWAY || holding >= 0) {
    think_icon = -1;
    return;
  }
  if (ms > think_next) {
    think_next = ms + 12000;
    float v[3] = {s.food, s.warmth, s.praise};
    int lo = 0;
    for (int i = 1; i < 3; i++)
      if (v[i] < v[lo]) lo = i;
    if (v[lo] < 30) think_icon = lo, think_until = ms + 3500;
  }
  if (ms > think_until) think_icon = -1;
}

// =====================================================================================
// input
// =====================================================================================
inline void drop_trinket(int x, int y) {
  int slot = -1;
  for (int i = 0; i < 3; i++)
    if (loose[i].kind < 0) slot = i;
  if (slot < 0 || s.pend_n >= 3) return;
  uint8_t k = random_kind();
  loose[slot] = {(float) std::clamp(x, 24, 150), (float) std::clamp(y, TOP + 14, FEET - 4), 0.5f, (int8_t) k};
  s.pend[s.pend_n++] = k;
  emit(loose[slot].x, loose[slot].y - 4, 0, -0.3f, P_SPARK, 10);
  dirty = true;
}
inline void drop_food() {
  if (food_kind >= 0) return;
  food_kind = frand() < 0.18f ? 3 : irange(0, 2);
  food_y = TOP + 20;
  food_vy = 0;
}
inline void new_candle() {
  s.candle = 12;
  bg_dirty = true;
  dirty = urgent = true;
}
inline void praise_tap() {
  uint32_t ms = esphome::millis();
  if (s.stage == EGG) {
    wobble_until = ms + 600;
    if (s.warm_taps < 60) s.warm_taps++;
    emit(44 + frange(-6, 6), FEET - 26, 0, -0.4f, P_SPARK, 10);
    return;
  }
  if (s.sleeping) return emit(pos + 8, FEET - 28, 0, -0.3f, P_SMOKE, 30);
  if (act == A_AWAY || act == A_COUNT) return;
  if (grumpy()) {
    set(A_NO, 1200);
    emit(pos + face * 10, FEET - 26, face * 0.4f, -0.4f, P_SMOKE, 40);
    return;
  }
  float gain = std::min(8.0f, praise_budget);
  praise_budget -= gain;
  if (gain < 1) return set(A_YAWN, 1500);
  s.praise = clamp100(s.praise + gain);
  s.mood = clamp100(s.mood + gain * 0.5f);
  dirty = true;
  flap_until = ms + 1500;
  set(A_PROUD, 1800);
  for (int i = 0; i < 3; i++) emit(pos + frange(-8, 8), adult() ? head_y - 10 : FEET - 34, frange(-0.3f, 0.3f), frange(-0.8f, -0.4f), P_HEART, 30);
}
inline void steal_one(int x) {
  if (s.n_items == 0) return;
  // the one nearest the finger
  int best = s.n_items - 1, bd = 999;
  for (int i = 0; i < s.n_items; i++) {
    int ix, iy;
    item_pos(i, ix, iy);
    if (abs(ix - x) < bd) bd = abs(ix - x), best = i;
  }
  int ix, iy;
  item_pos(best, ix, iy);
  fly = {(float) ix, (float) iy, frange(-0.5f, 0.5f), -2.5f, (int8_t) s.items[best]};
  cur_ts = now_ts;
  steal(best);
  if (!s.sleeping && act != A_AWAY) {
    notice_theft();
    holding = -1;
    set(A_GRUMPY, 3000);
    face = ix > pos ? 1 : -1;
    emit(pos, adult() ? head_y - 14 : FEET - 40, 0, -0.4f, P_BANG, 16);
  }
}

inline void button(int slot) {
  tile_flash = slot;
  tile_flash_until = esphome::millis() + 200;
  if (slot == 1) return new_candle();
  if (s.stage == EGG) {
    wobble_until = esphome::millis() + 400;
    return;
  }
  if (slot == 0) drop_food();
  else drop_trinket(irange(30, 100), TOP + 20);
}

inline bool on_dragon(int x, int y) {
  if (s.stage == EGG) return abs(x - 44) < 12 && y > FEET - 28;
  if (adult()) {
    int hx = (int) pos, hy = (int) head_y;
    if (abs(x - hx) < 14 && abs(y - hy) < 12) return true;
    float dx = (x - RCX) / (float) RRX, dy = (y - RCY) / (float) RRY;
    float d = dx * dx + dy * dy;
    return d > 0.7f && d < 1.35f && y > 70;
  }
  float k = stage_k();
  return abs(x - (int) pos) < 10 * k + 6 && y > FEET - 22 * k - 6 && y <= FEET + 3;
}

inline void input() {
  Event e = poll();
  if (e == NONE) return;
  int x = event_x, y = event_y;
  if (e == TAP && y >= BAR) return button(std::clamp(x * 3 / W, 0, 2));
  if (y < TOP + 10 || y >= BAR) return;
  bool on_pile = s.n_items && abs(x - hoard_x()) < hoard_w() + 4 && y > hoard_base() - hoard_h() - 10 && y <= hoard_base() + 6;
  if (e == SWIPE_UP && on_pile && s.stage != EGG) return steal_one(x);
  bool on = on_dragon(x, y);
  if (e == HOLD && on) {
    info_until = esphome::millis() + 6000;
    return;
  }
  if (e != TAP) return;
  if (abs(x - LANTERN_X) < 8 && y > FEET - 26) return button(1);
  if (on) return praise_tap();
  if (s.stage != EGG && !on_pile) drop_trinket(x, y);
}

// =====================================================================================
// UI
// =====================================================================================
static const char *const IC_FOOD[] = {".....w.", "....w..", ".ooow..", "ooooo..", "oOooo..", ".ooo...", "......."};
static const char *const IC_FIRE[] = {"...y...", "..yy...", "..yry..", ".yrry..", ".yrrry.", "yrrrry.", ".yyyy.."};
static const char *const IC_HEART[] = {".rr.rr.", "rwrrrrr", "rrrrrrr", "rrrrrrr", ".rrrrr.", "..rrr..", "...r..."};
inline void icon7(int x, int y, int i) {
  static const uint16_t F[] = {hex(0xc8784a), hex(0x9a5030), hex(0xf0e8d8)};
  static const uint16_t R[] = {hex(0xf6d55c), hex(0xe8603a)};
  static const uint16_t H[] = {hex(0xe8506a), hex(0xffffff)};
  if (i == 0) sprite(x, y, IC_FOOD, 7, "oOw", F);
  else if (i == 1) sprite(x, y, IC_FIRE, 7, "yr", R);
  else sprite(x, y, IC_HEART, 7, "rw", H);
}

inline const char *status_text(uint16_t &col) {
  static char b[28];
  col = hex(0xf0e0c8);
  uint16_t bad = hex(0xff8a7a), good = hex(0x9ad8f0);
  uint32_t age = now_ts >= s.msg_ts ? now_ts - s.msg_ts : 0;
  if (s.stage == EGG) return "";
  if (act == A_COUNT) return col = good, "COUNTING";
  if (act == A_AWAY) return col = good, "OUT";
  if (s.msg != M_NONE && age < 1800) {
    col = good;
    switch (s.msg) {
      case M_HATCHED: return "HATCHED";
      case M_GREW: return STAGES[s.stage];
      case M_STOLEN: return col = bad, "ROBBED";
      case M_RECLAIMED: snprintf(b, sizeof b, "%s BACK", KIND_NAMES[s.msg_arg % NKIND]); return b;
      case M_SINGED: snprintf(b, sizeof b, "SOOTY %s", KIND_NAMES[s.msg_arg % NKIND]); return b;
      case M_RELIT: return "CANDLE LIT";
      case M_FULL: return "PILE FULL";
    }
  }
  if (grumpy()) return col = bad, "GRUMPY";
  if (s.sleeping) return "ASLEEP";
  if (s.food < 25) return col = bad, "HUNGRY";
  if (s.warmth < 25) return col = bad, "CHILLY";
  if (s.praise < 25) return col = bad, "MOPEY";
  if (act == A_NAP) return "NAP";
  if (s.mood > 75) return "PROUD";
  return "CONTENT";
}

inline void draw_text_row() {
  char line[40];
  uint16_t ink = hex(0xf0e0c8);
  rect(0, TOP, W, 11, hex(0x3a302c));
  if (esphome::millis() < info_until && s.stage != EGG) {
    uint32_t days = now_ts > s.hatch_ts ? (now_ts - s.hatch_ts) / 86400 : 0;
    snprintf(line, sizeof line, "%s DAY %u HOARD %d", NAMES[s.name % NNAMES], (unsigned) days + 1, s.n_items);
    text_center(W / 2, TOP + 2, line, ink);
    int f = fav_index();
    snprintf(line, sizeof line, "%s  LOVES %s", STAGES[s.stage], f >= 0 ? KIND_NAMES[s.items[f] % NKIND] : "NOTHING YET");
    label(W / 2, TOP + 14, line, hex(0xf6d55c));
    return;
  }
  text(3, TOP + 2, s.stage == EGG ? "EGG" : NAMES[s.name % NNAMES], ink);
  uint16_t col;
  const char *st = status_text(col);
  text(W - 3 - text_width(st), TOP + 2, st, col);
}

inline void draw_meters() {
  rect(0, 0, W, TOP, hex(0x241c22));
  float v[3] = {s.food, s.warmth, s.praise};
  bool egg = s.stage == EGG, flash = (esphome::millis() / 500) % 2;
  for (int i = 0; i < 3; i++) {
    int x0 = i * 40 + 3;
    icon7(x0, 2, i);
    rect(x0 + 10, 4, 26, 3, hex(0x4a3d45));
    if (egg) continue;
    int w = (int) roundf(v[i] * 26 / 100);
    uint16_t c = v[i] > 50 ? hex(0x7ad07a) : v[i] > 25 ? hex(0xf2c94c) : hex(0xe05a5a);
    if (v[i] < 15 && flash) c = hex(0x7a2a2a);
    rect(x0 + 10, 4, w, 3, c);
  }
  draw_item(COIN, 126, 8, false);
  char b[8];
  snprintf(b, sizeof b, "%d", s.n_items);
  text(132, 2, b, hex(0xf6d55c));
}

inline void draw_bar() {
  uint32_t ms = esphome::millis();
  rect(0, BAR, W, H - BAR, hex(0x2a2226));
  hline(0, BAR, W, hex(0x4a3c40));
  bool attn[3] = {s.stage != EGG && s.food < 30 && food_kind < 0, s.candle <= 0, false};
  bool blink = (ms / 600) % 2;
  for (int i = 0; i < 3; i++) {
    int tx = i * 53 + 3, ty = BAR + 3;
    uint16_t tile = (i == tile_flash && ms < tile_flash_until) ? hex(0x6a5460) : hex(0x44363c);
    rect(tx + 1, ty, 46, 22, tile);
    vline(tx, ty + 1, 20, tile);
    vline(tx + 47, ty + 1, 20, tile);
    int cx = tx + 24, cy = ty + 11;
    if (i == 0) {
      draw_food_item(0, cx - 1, cy + 5);
      flat_oval(cx, cy + 7, 9, 1, hex(0x6a5a50));
    } else if (i == 1) {
      rect(cx - 3, cy - 3, 6, 11, hex(0xf0e8d0));
      vline(cx - 2, cy - 2, 9, WHITE);
      vline(cx, cy - 6, 3, INK);
      bool f = (ms / 200) % 2;
      flat_oval(cx, cy - 8, 1, 2 + f, hex(0xf6a03a));
      put(cx, cy - 8, hex(0xfff0a0));
      hline(cx - 6, cy + 8, 13, hex(0x8a7a6a));
    } else {
      flat_oval(cx, cy + 3, 7, 6, hex(0x8a5a3a));
      flat_oval(cx, cy + 4, 6, 4, hex(0xa87048));
      hline(cx - 4, cy - 3, 9, hex(0x5a3a2a));
      draw_item(COIN, cx - 3, cy - 2, false);
      draw_item(RUBY, cx + 3, cy - 2, false);
    }
    if (attn[i] && blink) rect(tx + 41, ty + 2, 4, 4, hex(0xe8506a));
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
      case P_SMOKE: {
        int r = p.life > 30 ? 1 : p.life > 12 ? 2 : 3;
        uint16_t c = p.life > 20 ? hex(0xb8b0b0) : hex(0x8a8282);
        disc(x, y, r, c);
      } break;
      case P_FLAME:
        put(x, y, p.life > 8 ? hex(0xfff0a0) : p.life > 4 ? hex(0xf6a03a) : hex(0xd8401a));
        put(x, y - 1, p.life > 6 ? hex(0xf6a03a) : hex(0xa83010));
        break;
      case P_BANG: text(x, y, "!", hex(0xff6a5a)); break;
      case P_NUM: {
        char b[6];
        snprintf(b, sizeof b, "%d", p.val);
        label(x, y, b, hex(0xf6d55c));
      } break;
      case P_CRUMB: put(x, y, hex(0xc8784a)); break;
      case P_SWEAT: put(x, y, hex(0x8fd0ff)), put(x, y + 1, hex(0x5fa8e8)); break;
      case P_SHELL: {
        Col c = cols();
        rect(x, y, 2, 2, c.body), put(x, y, c.shade);
      } break;
    }
  }
}
inline void step_parts() {
  for (auto &p : parts) {
    if (p.life <= 0) continue;
    p.x += p.vx, p.y += p.vy;
    if (p.kind == P_CRUMB || p.kind == P_SHELL) {
      p.vy += 0.15f;
      if (p.y > FEET + 2) p.y = FEET + 2, p.vx *= 0.5f, p.vy = 0;
    }
    if (p.kind == P_SMOKE) p.vx *= 0.96f, p.vy -= 0.01f;
    if (p.kind == P_Z) p.x += sinf(p.life * 0.25f) * 0.3f;
    p.life--;
  }
}

// =====================================================================================
inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(0xD2A60001u);
  Save t;
  if (pref.load(&t) && t.version == VERSION && t.stage <= ADULT && t.name < NNAMES && t.scheme < 5 &&
      t.n_items <= MAXI && t.n_stolen <= 4 && t.pend_n <= 3 && t.scorch_n <= 6 && std::isfinite(t.food) &&
      std::isfinite(t.warmth) && std::isfinite(t.praise) && std::isfinite(t.candle)) {
    s = t;
  } else {
    fresh();
  }
  for (auto &l : loose) l.kind = -1;
  // trinkets dropped before a reboot land on the floor again
  for (int i = 0; i < s.pend_n && i < 3; i++) loose[i] = {(float) (60 + i * 12), (float) FEET, 0, (int8_t) s.pend[i]};
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  pos = 70;
  head_y = FEET - 30;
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
  if (ms - budget_ms > 60000) budget_ms = ms, praise_budget = std::min(24.0f, praise_budget + 2);
  advance();
  input();
  behave();
  step_parts();
  think(ms);
  if (bg_dirty) build_bg();
  static bool was_lit = true;
  if ((s.candle > 0) != was_lit) was_lit = s.candle > 0, bg_dirty = true;

  memcpy(buf, bg, W * H * 2);
  // candle flame flicker
  if (s.candle > 0) {
    int f = (ms / 150) % 3;
    int ch = 4 + (int) std::min(5.0f, s.candle / 2.4f);
    rect(LANTERN_X - 1, FEET - 4 - ch, 3, ch, hex(0xf8f0e0));
    flat_oval(LANTERN_X, FEET - 7 - ch, 1, 2 + (f == 1), hex(0xf6a03a));
    put(LANTERN_X, FEET - 7 - ch, hex(0xfff8c0));
  }
  if (food_kind >= 0) draw_food_item(food_kind, FOOD_X, (int) food_y);
  int eyes = 0;
  bool open = false;
  switch (act) {
    case A_SLEEP:
    case A_NAP: eyes = 1; break;
    case A_PROUD:
    case A_ADMIRE:
    case A_HOP: eyes = 2, open = act != A_ADMIRE; break;
    case A_GRUMPY:
    case A_NO: eyes = 3; break;
    case A_YAWN: eyes = 1, open = true; break;
    case A_SULK: eyes = 1; break;
    case A_SNEEZE: eyes = 1, open = (ms - act_start) > 300; break;
    case A_COUNT: eyes = 0, open = (ms / 300) % 2; break;
    case A_EAT: open = (ms / 200) % 2; break;
    default: eyes = grumpy() ? 3 : 0;
  }
  float flap = ms < flap_until || act == A_PROUD || act == A_HOP ? sinf(ms * 0.03f) : 0;
  if (s.stage == EGG) {
    draw_hoard();
    draw_egg(44, FEET);
  } else if (adult()) {
    // head target: follows pos; rests low when asleep or napping
    float ty = FEET - 30;
    if (act == A_SLEEP) ty = FEET - 12, pos += (hoard_x() - 14 - pos) * 0.05f;
    else if (act == A_PICK || act == A_EAT || act == A_PLACE || act == A_ARRANGE) ty = FEET - 12;
    else if (act == A_AWAY) ty = -30;
    else if (act == A_NAP) ty = FEET - 14;
    head_y += (ty - head_y) * 0.08f;
    draw_ring(false, flap);
    draw_hoard();
    draw_ring(true, flap);
    draw_adult((int) pos, (int) head_y - jump, eyes, open);
  } else {
    draw_hoard();
    int feet = FEET;
    bool curled = act == A_SLEEP || act == A_NAP;
    if (act == A_SLEEP) feet = std::min(FEET, hoard_base() - (int) (hoard_h() * 0.7f) + 3);
    if (act != A_AWAY && pos > -20) draw_small((int) pos, feet, eyes, open, flap, curled);
  }
  for (auto &l : loose)
    if (l.kind >= 0) draw_item(l.kind, (int) l.x, (int) l.y, false, true);
  if (fly.kind >= 0) draw_item(fly.kind, (int) fly.x, (int) fly.y, false);
  draw_parts();
  if (think_icon >= 0) {
    int bx = std::clamp((int) pos + 10, 2, W - 16), by = adult() ? (int) head_y - 26 : FEET - 30 - (int) (stage_k() * 16);
    draw_bubble(bx, std::max(TOP + 14, by), think_icon);
  }
  draw_text_row();
  draw_meters();
  draw_bar();
  present();
  maybe_save();
}

}  // namespace dragon
