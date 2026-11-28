// Hatchling: a pixel pet that hatches from an egg and grows over real days.
//   Needs (food, mood, energy, clean) drift with the real clock, also while the screen is off
//   (catch-up is capped at 12 hours). It sleeps at night, makes messes, sulks or gets sick when
//   neglected, and after a long stretch of neglect it runs away and leaves a new egg.
//   Stages: egg -> baby (day 0) -> kid (day 1) -> adult (day 3, form set by how it was cared for).
//   Adults move out after two weeks and leave an egg; past pets hang as portraits on the wall.
// Touch: tap the pet to play with it, hold it for its details, tap the floor to call it over,
// bottom row = feed / clean / light / play. Drawn at 160x160 with pixels.h.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>

#include "pixels.h"
#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"

namespace hatch {
using namespace px;

static const int TOP = 11, BAR = 132, FLOOR = 104, FEET = 121;
static const int BOWL_X = 22, BED_X = 122, PLANT_X = 147;
static const int WIN_X = 98, WIN_Y = 22, WIN_W = 40, WIN_H = 38;
static const uint32_t HATCH_SECS = 15 * 60;
static const uint32_t VERSION = 0x48410002;

enum Stage : uint8_t { EGG, BABY, KID, ADULT };
enum Form : uint8_t { NOFORM, LUMEN, BRAMBLE, SCRUFF, SKIPPER };
enum Quirk : uint8_t { CURIOUS, GREEDY, SLEEPY, PLAYFUL, SHY, NQUIRK };
enum Msg : uint8_t { M_NONE, M_HATCHED, M_GREW, M_ADULT, M_LEFT, M_MOVED, M_CURED };

static const char *const NAMES[] = {"PIP",  "MOSS", "TUFT", "NIB",  "BEAN", "KOJI", "FENN", "OLLO",
                                    "SUKI", "BRIO", "WISP", "TOFU", "MIRO", "JUNI", "OAT",  "RUE"};
static const int NNAMES = 16;
static const char *const FORMS[] = {"", "LUMEN", "BRAMBLE", "SCRUFF", "SKIPPER"};
static const char *const QUIRKS[] = {"CURIOUS", "GREEDY", "SLEEPY", "PLAYFUL", "SHY"};
static const char *const STAGES[] = {"EGG", "BABY", "KID", "ADULT"};

// Everything that survives a reboot.
struct Save {
  uint32_t version;
  uint32_t last_ts, laid_ts, hatch_ts, msg_ts;
  float full, mood, energy, clean;
  float neglect_h, sick_h, poop_in, care_sum, care_n, lit_sleep_h;
  uint16_t plays, feeds, warmth;
  uint8_t stage, form, quirk, name, sick, poops, lights_off, sleeping, nap, gen, msg, msg_name;
  uint8_t poop_x[4];
  uint8_t past_n, past_name[4], past_form[4], past_ran[4];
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

// palette
inline const uint16_t INK = hex(0x2b1d2e);
inline const uint16_t WHITE = hex(0xffffff);
inline const uint16_t PINK = hex(0xff8fa8);

inline float clamp100(float v) { return v < 0 ? 0 : (v > 100 ? 100 : v); }
inline uint16_t dark(uint16_t c) { return (((c >> 2) & 0x39E7) + ((c >> 3) & 0x18E3)) | 0x0002; }

inline float local_hour(uint32_t ts) {
  int64_t t = (int64_t) ts + tz_off;
  int32_t d = (int32_t) (((t % 86400) + 86400) % 86400);
  return d / 3600.0f;
}

// =====================================================================================
// animation state (not saved)
// =====================================================================================
enum Act : uint8_t { A_IDLE, A_WALK, A_HOP, A_EAT, A_CHASE, A_JOY, A_NO, A_SULK, A_LOOK, A_SPIN, A_YAWN,
                     A_SLEEP, A_HIDE, A_STRETCH };
inline float pos = 80, tgt = 80;
inline int face = 1, jump = 0;
inline uint8_t act = A_IDLE, after = A_IDLE;
inline uint32_t act_start = 0, act_end = 0, after_dur = 0;
inline int bowl = 0;
inline bool pill = false;
inline uint32_t next_bite = 0, wobble_until = 0, stir_until = 0, info_until = 0, next_z = 0;
inline uint32_t think_next = 0, think_until = 0;
inline int think_icon = -1;
inline float ball_x = 0, ball_y = 0, ball_vx = 0, ball_vy = 0;
inline bool ball_live = false;
inline int kicks = 0;
inline uint32_t ball_end = 0;
inline float sponge_x = -100;
inline int tile_flash = -1;
inline uint32_t tile_flash_until = 0;
inline int taps_recent = 0;
inline uint32_t taps_ms = 0;
inline float pat_budget = 15;
inline uint32_t pat_refill_ms = 0;

enum PK : uint8_t { P_HEART, P_Z, P_SPARK, P_CRUMB, P_SHELL, P_SWEAT, P_BUBBLE, P_BANG };
struct Part {
  float x, y, vx, vy;
  uint8_t kind;
  int16_t life;
};
static const int NPART = 28;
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
  tgt = std::clamp(x, 14, 150);
  after = then;
  after_dur = dur;
  act = A_WALK;
}
inline void hearts(int n) {
  for (int i = 0; i < n; i++) emit(pos + frange(-8, 8), FEET - 30, frange(-0.3f, 0.3f), frange(-0.9f, -0.5f), P_HEART, 30);
}

// =====================================================================================
// simulation
// =====================================================================================
inline void message(uint8_t m, uint8_t who) {
  s.msg = m;
  s.msg_name = who;
  s.msg_ts = cur_ts;
  dirty = urgent = true;
}

inline void lay_egg(uint32_t ts) {
  s.stage = EGG;
  s.form = NOFORM;
  s.laid_ts = ts;
  s.hatch_ts = 0;
  s.warmth = 0;
  s.full = 70, s.mood = 70, s.energy = 80, s.clean = 100;
  s.neglect_h = s.sick_h = s.care_sum = s.care_n = s.lit_sleep_h = 0;
  s.poop_in = 3;
  s.plays = s.feeds = 0;
  s.sick = s.poops = s.lights_off = s.sleeping = s.nap = 0;
  s.quirk = rnd() % NQUIRK;
  uint8_t n;
  do n = rnd() % NNAMES;
  while (n == s.name);
  s.name = n;
  bg_dirty = true;
  dirty = urgent = true;
}

inline void fresh() {
  memset(&s, 0, sizeof s);
  s.version = VERSION;
  s.gen = 1;
  s.name = rnd() % NNAMES;
  lay_egg(0);
}

// The pet leaves (ran away from neglect, or moved out as a grown adult) and an egg is left behind.
inline void depart(bool ran, uint32_t ts) {
  for (int i = 3; i > 0; i--) {
    s.past_name[i] = s.past_name[i - 1];
    s.past_form[i] = s.past_form[i - 1];
    s.past_ran[i] = s.past_ran[i - 1];
  }
  s.past_name[0] = s.name;
  s.past_form[0] = s.stage == ADULT ? s.form : (uint8_t) NOFORM;
  s.past_ran[0] = ran;
  if (s.past_n < 4) s.past_n++;
  uint8_t old = s.name;
  s.gen++;
  lay_egg(ts);
  message(ran ? M_LEFT : M_MOVED, old);
  pos = 80;
  set(A_IDLE, 1000);
}

inline void hatch_now(uint32_t ts) {
  s.stage = BABY;
  s.hatch_ts = ts;
  s.full = 60, s.mood = 80, s.energy = 85, s.clean = 100;
  s.poop_in = 2;
  message(M_HATCHED, s.name);
  pos = 80;
  if (live) {
    for (int i = 0; i < 10; i++) emit(80, FEET - 12, frange(-1.5f, 1.5f), frange(-2.5f, -0.8f), P_SHELL, 60);
    set(A_JOY, 1800);
    hearts(3);
  }
}

inline uint8_t pick_form() {
  float avg = s.care_n > 0.5f ? s.care_sum / s.care_n : 55;
  if (avg < 42) return SCRUFF;
  if (s.plays >= 30) return SKIPPER;
  if (avg >= 68) return LUMEN;
  return BRAMBLE;
}

inline bool bedtime(float h) {
  float bed = s.stage == BABY ? 19.5f : s.stage == KID ? 20.5f : 21.5f;
  float wake = s.stage == BABY ? 7.5f : s.stage == KID ? 7.0f : 6.5f;
  if (s.quirk == SLEEPY) bed -= 0.5f, wake += 1.0f;
  return h >= bed || h < wake;
}

// Advance the pet by dt hours ending at ts.
inline void step(uint32_t ts, float dt) {
  cur_ts = ts;
  if (s.stage == EGG) {
    if (s.laid_ts == 0) s.laid_ts = ts;
    if (ts >= s.laid_ts + HATCH_SECS - std::min<uint32_t>(s.warmth, HATCH_SECS / 2)) hatch_now(ts);
    return;
  }
  float h = local_hour(ts);
  bool bed = bedtime(h);
  if (!s.sleeping && (bed || s.energy < 6)) {
    s.sleeping = 1;
    s.nap = !bed;
    s.lit_sleep_h = 0;
  } else if (s.sleeping) {
    if (s.nap && bed) s.nap = 0;
    bool wake = s.nap ? s.energy >= 60 : !bed;
    if (wake) {
      s.sleeping = 0;
      if (!s.nap) s.lights_off = 0;  // morning: lights come on
      s.nap = 0;
      bg_dirty = true;
      if (live) set(A_STRETCH, 2500);
    }
  }

  if (s.sleeping) {
    bool lit = !s.lights_off;
    s.full -= 1.5f * dt;
    s.mood -= (lit ? 3.0f : 0.3f) * dt;
    s.energy += (lit ? 6.0f : 14.0f) * dt;
    s.clean -= (1 + s.poops) * dt;
    if (lit && !s.nap) {
      s.lit_sleep_h += dt;
      if (s.lit_sleep_h > 1) s.lights_off = 1, bg_dirty = true;  // someone switched it off
    }
  } else {
    s.full -= (s.quirk == GREEDY ? 8.5f : 6.5f) * dt;
    s.mood -= ((s.quirk == PLAYFUL ? 6.0f : 4.5f) + (s.lights_off ? 2.0f : 0)) * dt;
    s.energy -= (s.stage == BABY ? 6.0f : 4.5f) * dt;
    s.clean -= (2 + 3 * s.poops) * dt;
    s.poop_in -= dt;
    if (s.poop_in <= 0) {
      if (s.poops < 4) s.poop_x[s.poops++] = (uint8_t) irange(36, 100);
      s.poop_in = frange(2.5f, 4.5f);
      s.clean -= 8;
      dirty = true;
    }
  }
  if (s.sick) s.mood -= 3 * dt, s.energy -= 2 * dt;
  if (s.poops >= 3) s.mood -= 2 * dt;
  s.full = clamp100(s.full), s.mood = clamp100(s.mood), s.energy = clamp100(s.energy), s.clean = clamp100(s.clean);

  int bad = (s.full < 15) + (s.clean < 20) + (s.poops >= 3) + (s.mood < 10);
  if (!s.sick) {
    s.sick_h = bad ? s.sick_h + dt * bad : std::max(0.0f, s.sick_h - dt);
    if (s.sick_h > 4) s.sick = 1, s.sick_h = 0, dirty = urgent = true;
  }
  int severe = (s.full < 5) + (s.mood < 5) + (s.clean < 10) + s.sick;
  s.neglect_h = severe >= 2 ? s.neglect_h + dt : std::max(0.0f, s.neglect_h - 2 * dt);
  if (s.neglect_h >= 24) {
    depart(true, ts);
    return;
  }
  if (s.stage < ADULT && !s.sleeping) {
    s.care_sum += (s.full + s.mood + s.energy + s.clean) * 0.25f * dt;
    s.care_n += dt;
  }
  float age_h = ts > s.hatch_ts ? (ts - s.hatch_ts) / 3600.0f : 0;
  if (s.stage == BABY && age_h >= 24) {
    s.stage = KID;
    message(M_GREW, s.name);
    if (live) set(A_JOY, 1500), hearts(2);
  } else if (s.stage == KID && age_h >= 72) {
    s.stage = ADULT;
    s.form = pick_form();
    message(M_ADULT, s.name);
    if (live) set(A_JOY, 1500), hearts(3);
  } else if (s.stage == ADULT && age_h >= 24 * 14 && !s.sleeping && h > 9 && h < 17 && s.mood > 50) {
    depart(false, ts);
  }
}

// Bring the pet up to now: a capped catch-up after boot, then small steps every second.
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
    pos = s.sleeping ? BED_X : 80;
    if (s.sleeping) act = A_SLEEP;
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
// Shaded oval with a dark outline, lit from the top left.
inline void oval(int cx, int cy, int rx, int ry, uint16_t fill, uint16_t shade, uint16_t light, bool outline = true) {
  float frx = rx + 0.5f, fry = ry + 0.5f;
  auto in = [&](int i, int j) {
    float a = i / frx, b = j / fry;
    return a * a + b * b <= 1.0f;
  };
  for (int j = -ry; j <= ry; j++)
    for (int i = -rx; i <= rx; i++) {
      if (!in(i, j)) continue;
      uint16_t c;
      float a = i / frx, b = j / fry;
      if (outline && (!in(i - 1, j) || !in(i + 1, j) || !in(i, j - 1) || !in(i, j + 1))) c = INK;
      else if (a * 0.55f + b * 0.85f > 0.48f) c = shade;
      else if ((a + 0.42f) * (a + 0.42f) + (b + 0.48f) * (b + 0.48f) < 0.05f) c = light;
      else c = fill;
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
  static const float K[] = {0, 5, 6.5f, 8, 16.5f, 18, 19.5f, 21, 24};
  static const uint32_t T[] = {0x0b1026, 0x141a3d, 0xf3a683, 0x7ec0ee, 0x7ec0ee, 0xee8a5a, 0x3a2f6b, 0x0b1026, 0x0b1026};
  static const uint32_t B[] = {0x1b2348, 0x2a2f5e, 0xffd3a0, 0xcbe7f7, 0xcbe7f7, 0xffc07a, 0x6a4a8a, 0x1b2348, 0x1b2348};
  const uint32_t *A = top ? T : B;
  for (int i = 0; i < 8; i++)
    if (h < K[i + 1]) return mix(hex(A[i]), hex(A[i + 1]), (h - K[i]) / (K[i + 1] - K[i]));
  return hex(A[8]);
}

// 7x7 meter icons
static const char *const IC_FOOD[] = {"...g...", "..gg...", ".rrrrr.", "rrwrrrr", "rrrrrrr", "rrrrrrr", ".rrrrr."};
static const char *const IC_HEART[] = {".rr.rr.", "rwrrrrr", "rrrrrrr", "rrrrrrr", ".rrrrr.", "..rrr..", "...r..."};
static const char *const IC_BOLT[] = {"...yyy.", "..yyy..", ".yyy...", "yyyyyy.", "...yy..", "..yy...", ".y....."};
static const char *const IC_DROP[] = {"...b...", "..bbb..", ".bbbbb.", ".bwbbb.", "bwbbbbb", "bbbbbbb", ".bbbbb."};
static const char *const *const ICONS7[] = {IC_FOOD, IC_HEART, IC_BOLT, IC_DROP};
inline void icon7(int x, int y, int i, bool dim = false) {
  static const uint16_t on[] = {hex(0xe8506a), hex(0x5fbf5a), hex(0xffffff), hex(0xf6d55c), hex(0x6cc2ee)};
  static const uint16_t off[] = {hex(0x6a5a70), hex(0x5a5068), hex(0x7a6a80), hex(0x6a5a70), hex(0x6a5a70)};
  sprite(x, y, ICONS7[i], 7, "rgwyb", dim ? off : on);
}

// 16x16 button icons
static const char *const BT_FEED[] = {
    "................", ".......g........", "......gg..g.....", ".......g.gg.....", "....rrrrrrr.....",
    "...rrwrrrrwrr...", "...rrrrrrrrrr...", "..rrrrrrrrrrrr..", ".oooooooooooooo.", ".OoooooooooooooO",
    "..OoooooooooooO.", "..OOooooooooOO..", "...OOooooooOO...", "....OOOOOOOO....", "................",
    "................"};
static const char *const BT_CLEAN[] = {
    "..........oo....", ".........o..o...", ".........o..o...", "...oo.....oo....", "..o..o..........",
    "..o..o..........", "...oo...........", "....yyyyyyyyy...", "...yYyyyYyyyy...", "...yyyyyyyyYy...",
    "...yyYyyyyyyy...", "...yyyyyYyyyy...", "...ggggggggggg..", "...GGGGGGGGGGG..", "................",
    "................"};
static const char *const BT_LIGHT[] = {
    "......yyyy......", ".....yYYYYy.....", "....yYwYYYYy....", "....yYwYYYYy....", "....yYYYYYYy....",
    "....yYYYYYYy....", ".....yYYYYy.....", "......yYYy......", "......ssss......", "......SSSS......",
    "......ssss......", ".......SS.......", "................", "................", "................",
    "................"};

inline void beach_ball(int cx, int cy, int r) {
  for (int j = -r; j <= r; j++)
    for (int i = -r; i <= r; i++) {
      int d = i * i + j * j;
      if (d > r * r + r / 2) continue;
      uint16_t c;
      bool edge = d > (r - 1) * (r - 1) + (r - 1) / 2;
      float band = (j + r) / (2.0f * r + 1);
      c = band < 0.36f ? hex(0xe8506a) : band < 0.64f ? hex(0xfff4d6) : hex(0x4a90d9);
      if (edge) c = INK;
      else if (i == -r / 2 && j == -r / 2) c = WHITE;
      put(cx + i, cy + j, c);
    }
}

// =====================================================================================
// room background (redrawn on the minute and when the light changes)
// =====================================================================================
inline void build_bg() {
  uint16_t *keep = buf;
  buf = bg;
  float h = hour + minute / 60.0f;
  // wall
  uint16_t wall = hex(0xf1dfc0), stripe = hex(0xe8d2ad);
  for (int y = TOP; y < FLOOR; y++)
    for (int x = 0; x < W; x++) buf[y * W + x] = (x % 10 == 0 || ((x % 10 == 5) && (y % 6 == 0))) ? stripe : wall;
  rect(0, 88, W, FLOOR - 88, hex(0xc4936a));
  hline(0, 88, W, hex(0x96613f));
  hline(0, 89, W, hex(0xd9aa7e));
  for (int x = 10; x < W; x += 20) vline(x, 91, FLOOR - 92, hex(0xae7c56));
  // floor planks
  for (int y = FLOOR; y < BAR; y++) {
    int band = (y - FLOOR) / 5;
    uint16_t c = band % 2 ? hex(0xad7850) : hex(0xb8835a);
    for (int x = 0; x < W; x++) {
      bool seam = (y - FLOOR) % 5 == 0 || (x + band * 23) % 37 == 0;
      buf[y * W + x] = seam ? hex(0x8a5a3a) : c;
    }
  }
  // rug
  flat_oval(72, 125, 44, 6, hex(0xe9c46a));
  flat_oval(72, 125, 41, 5, hex(0x4f9b93));
  flat_oval(72, 125, 33, 3, hex(0x5fb0a6));
  for (int x = 44; x <= 100; x += 8) put(x, 125, hex(0xe9c46a));
  // window: sky by the real hour
  rect(WIN_X - 3, WIN_Y - 3, WIN_W + 6, WIN_H + 6, hex(0x8a5a3c));
  for (int y = 0; y < WIN_H; y++) {
    uint16_t c = mix(sky_at(h, true), sky_at(h, false), y / (float) WIN_H);
    hline(WIN_X, WIN_Y + y, WIN_W, c);
  }
  bool night = h < 6 || h >= 19.5f;
  if (night) {
    static const uint8_t SX[] = {4, 13, 22, 31, 8, 27, 17, 35}, SY[] = {4, 9, 3, 12, 17, 6, 14, 2};
    for (int i = 0; i < 8; i++) put(WIN_X + SX[i], WIN_Y + SY[i], hex(0xe8e8ff));
    disc(WIN_X + 29, WIN_Y + 9, 4, hex(0xf4f0d0));
    disc(WIN_X + 31, WIN_Y + 8, 3, sky_at(h, true));  // crescent
  } else if (h >= 6.5f && h < 18.5f) {
    float t = (h - 6.5f) / 12.0f;
    int sx = WIN_X + 4 + (int) (t * (WIN_W - 8)), sy = WIN_Y + 20 - (int) (sinf(t * 3.14159f) * 14);
    disc(sx, sy, 4, hex(0xfff1a8));
    disc(sx, sy, 3, hex(0xffe066));
    // a cloud
    int cx = WIN_X + 8 + (minute * 2) % 30;
    flat_oval(cx, WIN_Y + 8, 5, 2, hex(0xffffff));
    flat_oval(cx + 4, WIN_Y + 7, 4, 2, hex(0xffffff));
  }
  // hills and a tree outside
  for (int x = 0; x < WIN_W; x++) {
    int top = WIN_H - 7 - (int) (3 * sinf(x * 0.15f + 1));
    for (int y = top; y < WIN_H; y++)
      buf[(WIN_Y + y) * W + WIN_X + x] = night ? hex(0x1d2a3a) : (y > top + 2 ? hex(0x4f8a4a) : hex(0x6aa85a));
  }
  vline(WIN_X + WIN_W / 2, WIN_Y, WIN_H, hex(0x8a5a3c));
  hline(WIN_X, WIN_Y + WIN_H / 2, WIN_W, hex(0x8a5a3c));
  rect(WIN_X - 5, WIN_Y + WIN_H + 2, WIN_W + 10, 3, hex(0xa8714c));
  // curtains
  for (int side = 0; side < 2; side++) {
    int x0 = side ? WIN_X + WIN_W - 2 : WIN_X - 6;
    for (int y = WIN_Y - 5; y < WIN_Y + WIN_H + 6; y++)
      for (int x = 0; x < 8; x++) {
        int sw = (y > WIN_Y + 28) ? (y - WIN_Y - 28) / 4 : 0;  // tied back near the bottom
        if (side ? x < sw : x > 7 - sw) continue;
        put(x0 + x, y, (x % 3 == 0) ? hex(0xb24e55) : hex(0xd96c6c));
      }
  }
  hline(WIN_X - 9, WIN_Y - 6, WIN_W + 18, hex(0x5a3d2e));
  // wall clock with the real time
  int ccx = 80, ccy = 31;
  disc(ccx, ccy, 8, hex(0x5a3d2e));
  disc(ccx, ccy, 7, hex(0xfff6e0));
  for (int k = 0; k < 12; k += 3) {
    float a = k / 12.0f * 6.2832f;
    put(ccx + (int) roundf(sinf(a) * 6), ccy - (int) roundf(cosf(a) * 6), hex(0x5a3d2e));
  }
  float am = minute / 60.0f * 6.2832f, ah = ((hour % 12) + minute / 60.0f) / 12.0f * 6.2832f;
  line(ccx, ccy, ccx + (int) roundf(sinf(am) * 6), ccy - (int) roundf(cosf(am) * 6), hex(0x2b1d2e));
  line(ccx, ccy, ccx + (int) roundf(sinf(ah) * 4), ccy - (int) roundf(cosf(ah) * 4), hex(0xc0392b));
  // portraits of past pets
  for (int i = 0; i < s.past_n; i++) {
    int fx = 8 + i * 14, fy = 26;
    uint16_t frame = s.past_ran[i] ? hex(0x8a8a8a) : hex(0xd4a64a);
    rect(fx, fy, 12, 15, frame);
    rect(fx + 1, fy + 1, 10, 13, hex(0xcfe3ea));
    static const uint32_t FC[] = {0xf7b08a, 0xc9b5f2, 0x9ad27f, 0x8d8fb3, 0xf6d55c};
    uint8_t f = s.past_form[i] < 5 ? s.past_form[i] : 0;
    oval(fx + 6, fy + 9, 3, 3, hex(FC[f]), mix(hex(FC[f]), INK, 0.3f), WHITE);
    put(fx + 5, fy + 8, INK);
    put(fx + 7, fy + 8, INK);
    vline(fx + 6, fy - 3, 3, hex(0x5a3d2e));  // hanging string
  }
  // floor lamp
  bool lit = !s.lights_off;
  flat_oval(10, FEET, 5, 1, hex(0x5a3d2e));
  vline(10, 70, FEET - 70, hex(0x5a3d2e));
  for (int y = 0; y < 11; y++) hline(10 - 3 - y / 2, 58 + y, 7 + (y / 2) * 2, lit ? hex(0xfff0b0) : hex(0xc9b48a));
  hline(4, 68, 13, hex(0xb08a50));
  if (lit)
    for (int j = -26; j <= 26; j++)
      for (int i = -18; i <= 30; i++) {
        float d = sqrtf(i * i + j * j);
        if (d < 26 && d > 6) add_light(10 + i, 64 + j, (int) (22 * (1 - d / 26)), (int) (16 * (1 - d / 26)), 0);
      }
  // plant
  for (int k = 0; k < 6; k++) {
    float a = -1.9f + k * 0.38f;
    int lx = PLANT_X + (int) (cosf(a) * 10), ly = 100 + (int) (sinf(a) * 14);
    line(PLANT_X, 108, lx, ly, hex(0x3f7d44));
    oval(lx, ly, 3, 2, hex(0x5fa35a), hex(0x3f7d44), hex(0x8fd08a), false);
  }
  rect(PLANT_X - 7, 107, 14, 3, hex(0xd9834f));
  for (int y = 110; y < FEET; y++) hline(PLANT_X - 6 + (y - 110) / 4, y, 12 - ((y - 110) / 4) * 2, hex(0xc4703f));
  // cushion bed
  oval(BED_X, FEET - 1, 16, 4, hex(0xd97a8c), hex(0xb45a70), hex(0xf2a7b5));
  buf = keep;
  bg_dirty = false;
}

// =====================================================================================
// the pet
// =====================================================================================
struct Body {
  int rx, ry;
  uint16_t fill, shade, light, belly;
};
inline Body body_of() {
  uint32_t f = 0xf7b08a, sh = 0xd9805f, li = 0xffd9c2, be = 0xffe6c9;
  Body b{8, 7, 0, 0, 0, 0};
  if (s.stage == KID) b.rx = 10, b.ry = 10;
  if (s.stage == ADULT) switch (s.form) {
      case LUMEN: b.rx = 12, b.ry = 14, f = 0xc9b5f2, sh = 0x8f78c9, li = 0xece3ff, be = 0xf6efff; break;
      case BRAMBLE: b.rx = 15, b.ry = 13, f = 0x9ad27f, sh = 0x5f9a55, li = 0xcdeeb5, be = 0xe8f5d0; break;
      case SCRUFF: b.rx = 13, b.ry = 12, f = 0x8d8fb3, sh = 0x5d5f85, li = 0xb9bbd6, be = 0xc9c4d6; break;
      default: b.rx = 11, b.ry = 11, f = 0xf6d55c, sh = 0xcf9f33, li = 0xfff0a8, be = 0xfff7d6; break;
    }
  b.fill = hex(f), b.shade = hex(sh), b.light = hex(li), b.belly = hex(be);
  if (s.sick) {
    uint16_t g = hex(0xa8c77a);
    b.fill = mix(b.fill, g, 0.4f), b.shade = mix(b.shade, g, 0.3f), b.belly = mix(b.belly, g, 0.3f);
  }
  return b;
}

enum Eye { E_OPEN, E_SHUT, E_HAPPY, E_SAD, E_SLEEP, E_DIZZY, E_UP };
enum Mouth { M_SMILE, M_FROWN, M_OPEN, M_FLAT, M_CHOMP };

inline void eye(int x, int y, int mode, bool big) {
  switch (mode) {
    case E_OPEN:
    case E_SAD:
    case E_UP:
      if (big) {
        rect(x, y, 2, 3, INK);
        put(x + (face > 0 ? 1 : 0), y + (mode == E_UP ? 0 : 0), WHITE);
        if (mode == E_UP) put(x + (face > 0 ? 1 : 0), y + 2, WHITE);
      } else {
        rect(x, y, 1, 2, INK);
      }
      if (mode == E_SAD) {
        int dir = x < (int) pos ? 1 : -1;  // brows slant up toward the middle
        put(x - dir, y - 2 + (dir > 0 ? 1 : 0), INK);
        put(x + 1 - dir, y - 2, INK);
        put(x + 1, y - 2 + (dir > 0 ? 0 : 1), INK);
      }
      break;
    case E_SHUT: hline(x, y + 2, 2, INK); break;
    case E_HAPPY:
      put(x - 1, y + 2, INK), put(x, y + 1, INK), put(x + 1, y + 1, INK), put(x + 2, y + 2, INK);
      break;
    case E_SLEEP:
      put(x - 1, y + 1, INK), put(x, y + 2, INK), put(x + 1, y + 2, INK), put(x + 2, y + 1, INK);
      break;
    case E_DIZZY:
      put(x - 1, y, INK), put(x + 1, y, INK), put(x, y + 1, INK), put(x - 1, y + 2, INK), put(x + 1, y + 2, INK);
      break;
  }
}
inline void mouth(int x, int y, int mode, bool small) {
  switch (mode) {
    case M_SMILE:
      if (small) put(x - 1, y, INK), put(x, y + 1, INK), put(x + 1, y, INK);
      else put(x - 2, y, INK), put(x - 1, y + 1, INK), put(x, y + 1, INK), put(x + 1, y, INK);
      break;
    case M_FROWN:
      if (small) put(x - 1, y + 1, INK), put(x, y, INK), put(x + 1, y + 1, INK);
      else put(x - 2, y + 1, INK), put(x - 1, y, INK), put(x, y, INK), put(x + 1, y + 1, INK);
      break;
    case M_OPEN:
      rect(x - 1, y, 3, 3, INK);
      put(x, y + 1, PINK);
      break;
    case M_FLAT: hline(x - 1, y + 1, 3, INK); break;
    case M_CHOMP:
      if ((esphome::millis() / 200) % 2) rect(x - 1, y, 3, 2, INK), put(x, y + 1, PINK);
      else hline(x - 1, y + 1, 3, INK);
      break;
  }
}

inline void draw_pet(int cx, int feet) {
  Body b = body_of();
  uint32_t ms = esphome::millis();
  bool walking = act == A_WALK || act == A_CHASE;
  bool sleeping = act == A_SLEEP;
  bool small = s.stage == BABY;
  int squash = 0;
  if (sleeping) squash = ((ms / 1300) % 2) ? 2 : 1;
  else if (act == A_SULK || act == A_HIDE) squash = 1;
  else if (!walking && jump == 0) squash = ((ms / 900) % 2) ? 1 : 0;
  if (ms < stir_until) squash = ((ms / 90) % 2) ? 2 : 0;
  int rx = b.rx + (sleeping ? 1 : 0), ry = b.ry - squash;
  int legs = (s.stage == BABY || sleeping) ? 0 : (s.stage == ADULT && s.form == SKIPPER ? 6 : 2);
  int lift = jump + ((walking && (ms / 160) % 2) ? 1 : 0);
  int cy = feet - legs - ry - lift;
  int fdir = sleeping ? 0 : face;
  int fx = fdir * (rx / 4);
  bool adult = s.stage == ADULT;

  // behind the body
  if (adult && s.form == LUMEN) {
    for (int k = 0; k <= 10; k++) {
      float t = k / 10.0f;
      int tx = cx - face * (rx - 2) - (int) (face * t * 9), ty = cy + ry / 2 - (int) (t * t * 14);
      disc(tx, ty, 1, k == 10 ? b.light : b.shade);
    }
    int tx = cx - face * (rx + 7), ty = cy + ry / 2 - 14;
    disc(tx, ty, 2, hex(0xffe98a));
    put(tx, ty, WHITE);
    for (int side = -1; side <= 1; side += 2) {
      oval(cx + side * 6 + fx / 2, cy - ry - 3, 2, 6, b.fill, b.shade, b.light);
      vline(cx + side * 6 + fx / 2, cy - ry - 5, 5, PINK);
    }
  }
  if (s.stage == KID)
    for (int side = -1; side <= 1; side += 2) oval(cx + side * (rx - 3), cy - ry + 2, 2, 3, b.fill, b.shade, b.light);
  if (adult && s.form == SCRUFF)
    for (int k = -2; k <= 2; k++) {
      int sx = cx + k * 4 + fx / 2, sy = cy - ry - 3 + abs(k);
      for (int r = 0; r < 5; r++) hline(sx - r / 2, sy + r, 1 + (r / 2) * 2, r == 0 ? INK : b.shade);
    }
  // legs
  if (legs == 2) {
    int step = walking ? ((ms / 160) % 2) : 0;
    flat_oval(cx - rx / 2, feet - 1 - (step ? 1 : 0), 2, 1, b.shade);
    flat_oval(cx + rx / 2, feet - 1 - (step ? 0 : 1), 2, 1, b.shade);
  } else if (legs == 6) {
    int step = walking ? ((ms / 140) % 2) : 0;
    for (int side = -1; side <= 1; side += 2) {
      int lx = cx + side * 4, up = (side < 0) == (step == 1) ? 1 : 0;
      rect(lx - 1, cy + ry - 1, 2, feet - (cy + ry) - up + 1, b.shade);
      hline(lx - 1 + (face > 0 ? 0 : -1), feet - up, 3, INK);
    }
  }
  // body and belly
  oval(cx, cy, rx, ry, b.fill, b.shade, b.light);
  if (!small) flat_oval(cx + fx / 2, cy + ry / 3 + 1, rx * 6 / 10, ry * 4 / 10, b.belly);
  // on top
  if (s.stage <= KID) {
    int top = cy - ry, stem = s.stage == BABY ? 3 : 4, sx = cx + fx / 2;
    vline(sx, top - stem, stem, hex(0x4c9a4a));
    uint16_t leaf = hex(0x6cc25f);
    put(sx - 1, top - stem, leaf), put(sx - 2, top - stem, leaf), put(sx - 2, top - stem - 1, leaf);
    put(sx + 1, top - stem + 1, leaf), put(sx + 2, top - stem + 1, leaf), put(sx + 2, top - stem, leaf);
    if (s.stage == KID) put(sx - 3, top - stem - 1, leaf), put(sx + 3, top - stem, leaf);
  }
  if (adult && s.form == BRAMBLE) {
    uint16_t lf = hex(0x4f9a46), ld = hex(0x2f6a32), ll = hex(0x8fd08a);
    oval(cx - 6 + fx / 2, cy - ry, 2, 3, lf, ld, ll);
    oval(cx + 6 + fx / 2, cy - ry, 2, 3, lf, ld, ll);
    oval(cx + fx / 2, cy - ry - 2, 2, 4, lf, ld, ll);
    put(cx + fx / 2, cy - ry - 7, hex(0xe8506a));  // a berry
  }
  if (adult && s.form == SKIPPER) {
    int bob = (ms / 250) % 2;
    int ax = cx + fx, ay = cy - ry - 7 + bob;
    line(cx + fx / 2, cy - ry, ax, ay, INK);
    disc(ax, ay - 1, 1, hex(0xff7a59));
  }
  // face
  int ex = small ? 3 : rx * 4 / 10, ey = cy - ry / 5 - (small ? 1 : 2);
  int my = cy + ry / 4 + (small ? 0 : 1);
  int e = E_OPEN, m = M_SMILE;
  bool blink = ((ms + 1234) % 3700) < 130;
  bool low = s.mood < 25 || s.sick;
  switch (act) {
    case A_SLEEP: e = E_SLEEP, m = M_FLAT; break;
    case A_JOY: e = E_HAPPY, m = M_OPEN; break;
    case A_EAT: e = E_HAPPY, m = M_CHOMP; break;
    case A_NO: e = E_SHUT, m = M_FROWN; break;
    case A_SULK: e = E_SAD, m = M_FROWN; break;
    case A_YAWN:
    case A_STRETCH: e = E_SHUT, m = M_OPEN; break;
    case A_LOOK: e = E_UP, m = M_FLAT; break;
    case A_HIDE: e = E_SHUT, m = M_FLAT; break;
    case A_CHASE:
    case A_SPIN:
    case A_HOP: e = E_OPEN, m = M_OPEN; break;
    default:
      e = low ? E_SAD : E_OPEN;
      m = s.sick ? M_FLAT : (s.mood < 25 ? M_FROWN : M_SMILE);
  }
  if (s.sick && e == E_SAD && ((ms / 2000) % 3) == 0) e = E_DIZZY;
  if (blink && (e == E_OPEN || e == E_SAD || e == E_UP)) e = E_SHUT;
  int eyew = small ? 1 : 2;
  eye(cx - ex + fx - (eyew - 1), ey, e, !small);
  eye(cx + ex + fx - (eyew - 1), ey, e, !small);
  mouth(cx + fx, my, m, small);
  if ((e == E_HAPPY || (s.mood > 70 && e == E_OPEN)) && !small) {
    put(cx - ex + fx - 3, ey + 4, PINK), put(cx - ex + fx - 2, ey + 4, PINK);
    put(cx + ex + fx + 2, ey + 4, PINK), put(cx + ex + fx + 3, ey + 4, PINK);
  }
  if (adult && s.form == SCRUFF && !sleeping) {
    // heavy brows and one tooth
    line(cx - ex + fx - 2, ey - 3, cx - ex + fx + 1, ey - 2, INK);
    line(cx + ex + fx + 2, ey - 3, cx + ex + fx - 1, ey - 2, INK);
    if (m != M_OPEN) put(cx + fx + 1, my + 2, WHITE);
  }
  if (adult && s.form == BRAMBLE && !sleeping) {
    put(cx - ex + fx - 2, ey + 5, b.shade), put(cx - ex + fx, ey + 6, b.shade);
    put(cx + ex + fx + 2, ey + 5, b.shade), put(cx + ex + fx, ey + 6, b.shade);
  }
}

inline void draw_egg(int cx, int feet) {
  uint32_t ms = esphome::millis();
  // nest
  flat_oval(cx, feet - 1, 15, 3, hex(0xa07a45));
  for (int i = -13; i <= 13; i += 3) put(cx + i, feet - 2 - (i & 1), hex(0xd4b06a));
  float need = HATCH_SECS - std::min<uint32_t>(s.warmth, HATCH_SECS / 2);
  float p = (time_ok && s.laid_ts) ? std::clamp((now_ts - s.laid_ts) / need, 0.0f, 1.0f) : 0;
  int wob = 0;
  if (ms < wobble_until) wob = ((ms / 80) % 2) ? 1 : -1;
  else if (p > 0.6f && (ms / 2400) % 2 == 0 && (ms / 110) % 2) wob = ((ms / 220) % 2) ? 1 : -1;
  int ex = cx + wob, ey = feet - 13;
  oval(ex, ey, 9, 12, hex(0xf4ead2), hex(0xd8c9a3), hex(0xfffaf0));
  static const int8_t SPX[] = {-4, 3, -1, 5, -6, 1, 4, -3}, SPY[] = {-7, -5, -2, 1, 2, 5, -9, 7};
  for (int i = 0; i < 8; i++) {
    put(ex + SPX[i], ey + SPY[i], hex(0x6cc2b8));
    if (i % 2) put(ex + SPX[i] + 1, ey + SPY[i], hex(0x6cc2b8));
  }
  if (p > 0.5f) {
    static const int8_t CX[] = {-3, -2, -1, 0, 1, 2, 3}, CY[] = {-2, -3, -2, -3, -2, -3, -2};
    int n = p > 0.85f ? 7 : 4;
    for (int i = 0; i < n; i++) put(ex + CX[i], ey + CY[i], INK);
  }
  // a note from the one that left
  if (s.msg == M_LEFT || s.msg == M_MOVED) {
    rect(cx + 14, feet - 6, 8, 6, hex(0xfffaf0));
    hline(cx + 15, feet - 4, 6, hex(0x9a8a7a));
    hline(cx + 15, feet - 2, 4, hex(0x9a8a7a));
  }
}

inline void draw_mess(int x, int y) {
  static const char *const M[] = {"...b...", "..bbb..", ".bbBbb.", "bbbbbbb"};
  static const uint16_t C[] = {hex(0x7a5236), hex(0x5a3a24)};
  sprite(x - 3, y - 4, M, 4, "bB", C);
  int ph = (esphome::millis() / 500) % 2;
  uint16_t g = hex(0x9aa36a);
  put(x - 2 + ph, y - 7, g), put(x - 2 + (1 - ph), y - 8, g);
  put(x + 2 + (1 - ph), y - 7, g), put(x + 2 + ph, y - 9, g);
}

inline void draw_bowl() {
  int x = BOWL_X;
  for (int i = 0; i < bowl; i++) {
    if (pill) {
      rect(x - 2, FEET - 7, 2, 2, hex(0xe8506a));
      rect(x, FEET - 7, 2, 2, WHITE);
    } else {
      disc(x - 4 + i * 4, FEET - 7, 1, hex(0xe8506a));
      put(x - 4 + i * 4, FEET - 9, hex(0x5fbf5a));
    }
  }
  for (int y = 0; y < 5; y++) hline(x - 7 + y / 2, FEET - 5 + y, 15 - (y / 2) * 2, y == 0 ? hex(0x7fb3e0) : hex(0x4a7fb5));
  hline(x - 7, FEET - 5, 15, hex(0x2f5a8a));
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
      case P_CRUMB: put(x, y, hex(0xc0392b)); break;
      case P_SHELL: rect(x, y, 2, 2, hex(0xf4ead2)), put(x, y, hex(0x6cc2b8)); break;
      case P_SWEAT: put(x, y, hex(0x8fd0ff)), put(x, y + 1, hex(0x5fa8e8)); break;
      case P_BUBBLE:
        put(x - 1, y, hex(0xbfe6ff)), put(x + 1, y, hex(0xbfe6ff)), put(x, y - 1, hex(0xbfe6ff));
        put(x, y + 1, hex(0xbfe6ff));
        break;
      case P_BANG: text(x, y, "!", hex(0xe8506a)); break;
    }
  }
}
inline void step_parts() {
  for (auto &p : parts) {
    if (p.life <= 0) continue;
    p.x += p.vx, p.y += p.vy;
    if (p.kind == P_SHELL || p.kind == P_CRUMB) {
      p.vy += 0.15f;
      if (p.y > FEET + 2) p.y = FEET + 2, p.vx *= 0.5f, p.vy = 0;
    }
    if (p.kind == P_Z) p.x += sinf(p.life * 0.25f) * 0.3f;
    p.life--;
  }
}

// =====================================================================================
// behaviour
// =====================================================================================
inline float speed() {
  float v = s.stage == BABY ? 0.5f : s.stage == KID ? 0.8f : 1.0f;
  if (s.stage == ADULT && s.form == SKIPPER) v = 1.4f;
  if (s.sick || s.energy < 20) v *= 0.6f;
  return v;
}

inline void decide() {
  float r = frand();
  if (s.full < 30 && r < 0.35f) return go(BOWL_X + 14, A_LOOK, 2500);
  if (s.mood < 25 && r < 0.5f) return set(A_SULK, irange(4000, 8000));
  if (s.energy < 25 && r < 0.4f) return set(A_YAWN, 2200);
  r = frand();
  float hop = s.quirk == PLAYFUL ? 0.22f : 0.08f, spin = s.quirk == PLAYFUL ? 0.08f : 0.02f;
  float look = s.quirk == CURIOUS ? 0.22f : 0.08f, yawn = s.quirk == SLEEPY ? 0.12f : 0.03f;
  float sniff = s.quirk == GREEDY ? 0.12f : 0.02f;
  if (s.sick) hop = spin = 0;
  if ((r -= hop) < 0) return set(A_HOP, 600);
  if ((r -= spin) < 0) return set(A_SPIN, 900);
  if ((r -= look) < 0) return frand() < 0.5f ? go(112, A_LOOK, 3000) : go(PLANT_X - 12, A_LOOK, 2500);
  if ((r -= yawn) < 0) return set(A_YAWN, 2000);
  if ((r -= sniff) < 0) return go(BOWL_X + 14, A_LOOK, 1800);
  if (r < 0.45f) return go(irange(30, 136), A_IDLE, irange(1200, 3500));
  set(A_IDLE, irange(1500, 4000));
}

inline void step_ball(uint32_t ms) {
  if (!ball_live) return;
  float floor = FEET - 4;
  ball_vy += 0.3f;
  ball_x += ball_vx, ball_y += ball_vy;
  if (ball_y > floor) {
    ball_y = floor;
    ball_vy = -ball_vy * 0.6f;
    if (fabsf(ball_vy) < 0.8f) ball_vy = 0;
    ball_vx *= 0.96f;
  }
  if (ball_x < 16) ball_x = 16, ball_vx = -ball_vx;
  if (ball_x > 146) ball_x = 146, ball_vx = -ball_vx;
  if (act == A_CHASE && fabsf(ball_x - pos) < 7 && ball_y > floor - 7) {
    kicks++;
    ball_vx = (ball_x >= pos ? 1 : -1) * frange(1.6f, 2.8f);
    ball_vy = -frange(2.5f, 4.0f);
    emit(ball_x, ball_y, 0, -0.5f, P_SPARK, 6);
  }
  if (kicks >= 4 || ms > ball_end) {
    ball_live = false;
    if (act == A_CHASE) set(A_JOY, 1300), hearts(2);
  }
}

inline void step_sponge() {
  if (sponge_x < -50) return;
  sponge_x += 3;
  for (int i = 0; i < s.poops; i++)
    if (sponge_x >= s.poop_x[i] + 3) {
      for (int k = i; k < 3; k++) s.poop_x[k] = s.poop_x[k + 1];
      s.poops--;
      i--;
      dirty = true;
    }
  if (esphome::millis() % 3 == 0) emit(sponge_x, FEET - 4, frange(-0.3f, 0.3f), frange(-0.8f, -0.3f), P_BUBBLE, 14);
  if (sponge_x > W + 12) sponge_x = -100;
}

inline void behave() {
  uint32_t ms = esphome::millis();
  jump = 0;
  step_ball(ms);
  step_sponge();
  if (s.stage == EGG) return;
  if (s.sleeping) {
    if (act == A_SLEEP) {
      if (ms > next_z) {
        next_z = ms + 1600;
        emit(pos + 6, FEET - 22, 0.15f, -0.35f, P_Z, 40);
      }
    } else if (fabsf(pos - BED_X) > 1) {
      float d = BED_X - pos;
      face = d > 0 ? 1 : -1;
      pos += std::clamp(d, -0.5f, 0.5f);
      act = A_WALK;
      tgt = BED_X;
    } else {
      pos = BED_X;
      set(A_SLEEP, 0);
    }
    return;
  }
  if (act == A_SLEEP) set(A_STRETCH, 2200);
  if (act == A_WALK || act == A_CHASE) {
    float t = act == A_CHASE ? ball_x : tgt;
    float d = t - pos, v = speed() * (act == A_CHASE ? 1.6f : 1.0f);
    if (fabsf(d) > 0.5f) face = d > 0 ? 1 : -1;
    if (fabsf(d) <= v) {
      pos = t;
      if (act == A_WALK) {
        set(after, after_dur);
        if (after == A_EAT) next_bite = ms + 400;
        if (after == A_LOOK && t > 100) face = 1;
        if (after == A_LOOK && t < 50) face = -1;
      }
    } else {
      pos += d > 0 ? v : -v;
    }
    if (act == A_CHASE && !ball_live) set(A_JOY, 1000);
    return;
  }
  uint32_t el = ms - act_start;
  switch (act) {
    case A_HOP: jump = el < 600 ? (int) (sinf(el / 600.0f * 3.14159f) * 6) : 0; break;
    case A_JOY: jump = (int) (sinf(fmodf(el / 450.0f, 1.0f) * 3.14159f) * 4); break;
    case A_SPIN:
      face = (el / 120) % 2 ? 1 : -1;
      jump = (int) (sinf(el / 900.0f * 3.14159f) * 3);
      break;
    case A_NO: face = (el / 150) % 2 ? 1 : -1; break;
    case A_STRETCH: jump = el > 800 && el < 1600 ? 1 : 0; break;
    case A_EAT:
      face = -1;
      if (ms >= next_bite) {
        next_bite = ms + 700;
        if (bowl > 0) {
          bowl--;
          for (int i = 0; i < 3; i++) emit(pos - 6, FEET - 10, frange(-0.8f, 0.2f), frange(-1.2f, -0.4f), P_CRUMB, 25);
        }
        if (bowl == 0) {
          if (pill) for (int i = 0; i < 5; i++) emit(pos + frange(-8, 8), FEET - 20, 0, -0.4f, P_SPARK, 18);
          pill = false;
          set(A_JOY, 900);
        }
      }
      return;
    case A_SULK:
      if (el % 1500 < 50) emit(pos + frange(-6, 6), FEET - 26, 0, 0.5f, P_SWEAT, 10);
      break;
  }
  if (ms >= act_end) decide();
}

// thought bubbles for the most pressing need
inline void think(uint32_t ms) {
  if (s.stage == EGG || s.sleeping || act == A_EAT || act == A_CHASE) {
    think_icon = -1;
    return;
  }
  if (ms > think_next) {
    think_next = ms + 11000;
    float v[4] = {s.full, s.mood, s.energy, s.clean};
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
inline void stir() {
  stir_until = esphome::millis() + 700;
  s.mood = clamp100(s.mood - 1);
  emit(pos + 8, FEET - 24, 0, -0.3f, P_BANG, 14);
}

inline void tap_pet() {
  uint32_t ms = esphome::millis();
  if (s.stage == EGG) {
    wobble_until = ms + 600;
    if (s.warmth < HATCH_SECS / 2) s.warmth += 20;
    emit(80 + frange(-6, 6), FEET - 26, 0, -0.4f, P_SPARK, 10);
    return;
  }
  if (s.sleeping) return stir();
  if (ms - taps_ms > 8000) taps_recent = 0;
  taps_recent++;
  taps_ms = ms;
  if (s.quirk == SHY && taps_recent >= 4) {
    taps_recent = 0;
    return go(PLANT_X - 4, A_HIDE, 4000);
  }
  if (act == A_EAT || act == A_CHASE) return;
  float gain = std::min(4.0f, pat_budget);
  pat_budget -= gain;
  if (gain < 1) return set(A_NO, 1000);
  s.mood = clamp100(s.mood + gain);
  dirty = true;
  set(A_JOY, 1200);
  hearts(s.quirk == SHY ? 1 : 3);
}

inline void button(int slot) {
  uint32_t ms = esphome::millis();
  tile_flash = slot;
  tile_flash_until = ms + 200;
  if (slot == 2) {  // light works for eggs and sleepers too
    s.lights_off ^= 1;
    s.lit_sleep_h = 0;
    bg_dirty = true;
    dirty = urgent = true;
    return;
  }
  if (s.stage == EGG) {
    wobble_until = ms + 500;
    return;
  }
  if (slot == 1) {  // clean
    sponge_x = -12;
    s.clean = 100;
    s.mood = clamp100(s.mood + 2);
    dirty = urgent = true;
    return;
  }
  if (s.sleeping) return stir();
  if (act == A_EAT || act == A_CHASE) return;
  if (slot == 0) {  // feed (medicine when sick)
    if (s.sick) {
      s.sick = 0, s.sick_h = 0;
      s.mood = clamp100(s.mood - 3);
      pill = true, bowl = 1;
      cur_ts = now_ts;
      message(M_CURED, s.name);
      return go(BOWL_X + 14, A_EAT, 0);
    }
    if (s.full > 92) return set(A_NO, 1200);
    s.full = clamp100(s.full + 25);
    s.mood = clamp100(s.mood + 3);
    s.feeds++;
    s.poop_in = std::min(s.poop_in, frange(1.0f, 2.0f));
    pill = false, bowl = 3;
    dirty = true;
    return go(BOWL_X + 14, A_EAT, 0);
  }
  if (slot == 3) {  // play
    if (s.sick || s.energy < 15) return set(s.sick ? A_NO : A_YAWN, 1500);
    if (s.mood < 25 && frand() < 0.25f) return set(A_SULK, 3000);
    s.mood = clamp100(s.mood + 18);
    s.energy = clamp100(s.energy - 8);
    s.full = clamp100(s.full - 4);
    s.plays++;
    dirty = true;
    ball_live = true;
    ball_x = pos < 80 ? 130 : 30;
    ball_y = TOP + 30;
    ball_vx = (pos < 80 ? -1 : 1) * 0.8f;
    ball_vy = 0;
    kicks = 0;
    ball_end = ms + 7000;
    act = A_CHASE;
  }
}

inline void input() {
  Event e = poll();
  if (e == NONE) return;
  int x = event_x, y = event_y;
  if (e == TAP && y >= BAR) return button(std::clamp(x / 40, 0, 3));
  if (y < TOP || y >= BAR) return;
  int px0 = s.stage == EGG ? 80 : (int) pos;
  bool on_pet = abs(x - px0) <= 17 && y >= FEET - 46 && y <= FEET + 4;
  if (e == HOLD && on_pet) {
    info_until = esphome::millis() + 6000;
    return;
  }
  if (e != TAP) return;
  if (on_pet) return tap_pet();
  if (s.stage != EGG && !s.sleeping && act != A_EAT && act != A_CHASE) go(std::clamp(x, 24, 140), A_LOOK, 1500);
}

// =====================================================================================
// UI
// =====================================================================================
inline const char *status_text(uint16_t &col) {
  static char buf_[28];
  uint32_t age = now_ts >= s.msg_ts ? now_ts - s.msg_ts : 0;
  col = hex(0x5a3d2e);
  bool long_msg = s.msg == M_LEFT || s.msg == M_MOVED;
  if (s.msg != M_NONE && age < (long_msg ? 86400u : 3600u)) {
    col = hex(0x2f6f8a);
    const char *who = NAMES[s.msg_name % NNAMES];
    switch (s.msg) {
      case M_HATCHED: return "HATCHED";
      case M_GREW: return "GREW";
      case M_ADULT: return FORMS[s.form % 5];
      case M_CURED: return "CURED";
      case M_LEFT: snprintf(buf_, sizeof buf_, "%s RAN AWAY", who); return buf_;
      case M_MOVED: snprintf(buf_, sizeof buf_, "%s MOVED OUT", who); return buf_;
    }
  }
  if (s.stage == EGG) return "";
  uint16_t bad = hex(0xc0392b);
  if (s.sick) return col = bad, "SICK";
  if (s.sleeping) return s.nap ? "NAP" : "ASLEEP";
  if (s.neglect_h > 12) return col = bad, "RESTLESS";
  if (s.full < 30) return col = bad, "HUNGRY";
  if (s.poops >= 2 || s.clean < 30) return col = bad, "MESSY";
  if (s.energy < 25) return "TIRED";
  if (s.mood < 25) return col = bad, "GRUMPY";
  if (s.mood > 75 && s.full > 50 && s.energy > 50 && s.clean > 50) return "HAPPY";
  return "CONTENT";
}

inline void draw_wall_text(bool lights_off) {
  uint32_t ms = esphome::millis();
  char line[32];
  if (ms < info_until) {
    uint32_t days = (s.stage != EGG && now_ts > s.hatch_ts) ? (now_ts - s.hatch_ts) / 86400 : 0;
    if (s.stage == EGG) snprintf(line, sizeof line, "EGG  GEN %d", s.gen);
    else
      snprintf(line, sizeof line, "%s  %s  DAY %u", s.stage == ADULT ? FORMS[s.form % 5] : STAGES[s.stage],
               QUIRKS[s.quirk % NQUIRK], (unsigned) days + 1);
    text_center(W / 2, 13, line, lights_off ? hex(0xb0a0c0) : hex(0x5a3d2e));
    return;
  }
  const char *name = s.stage == EGG ? "EGG" : NAMES[s.name % NNAMES];
  text(3, 13, name, lights_off ? hex(0xb0a0c0) : hex(0x5a3d2e));
  uint16_t col;
  const char *st = status_text(col);
  if (lights_off) col = hex(0xb0a0c0);
  text(W - 3 - text_width(st), 13, st, col);
}

inline void draw_meters() {
  rect(0, 0, W, TOP, hex(0x2a2233));
  float v[4] = {s.full, s.mood, s.energy, s.clean};
  bool egg = s.stage == EGG;
  bool flash = (esphome::millis() / 500) % 2;
  for (int i = 0; i < 4; i++) {
    int x0 = i * 40 + 3;
    icon7(x0, 2, i, egg);
    rect(x0 + 10, 4, 26, 3, hex(0x4a3d55));
    if (egg) continue;
    int w = (int) roundf(v[i] * 26 / 100);
    uint16_t c = v[i] > 50 ? hex(0x7ad07a) : v[i] > 25 ? hex(0xf2c94c) : hex(0xe05a5a);
    if (v[i] < 15 && flash) c = hex(0x7a2a2a);
    rect(x0 + 10, 4, w, 3, c);
  }
}

inline void draw_bar() {
  uint32_t ms = esphome::millis();
  rect(0, BAR, W, H - BAR, hex(0x3b2f45));
  hline(0, BAR, W, hex(0x5c4a6b));
  bool attn[4] = {
      s.stage != EGG && !s.sleeping && (s.full < 30 || s.sick),
      s.stage != EGG && (s.poops > 0 || s.clean < 30),
      s.stage != EGG && (s.sleeping ? !s.lights_off : s.lights_off),
      s.stage != EGG && !s.sleeping && s.mood < 30 && !s.sick,
  };
  bool blink = (ms / 600) % 2;
  for (int i = 0; i < 4; i++) {
    int tx = i * 40 + 4, ty = BAR + 4;
    uint16_t tile = (i == tile_flash && ms < tile_flash_until) ? hex(0x8a74a0) : hex(0x4d3d5a);
    rect(tx + 1, ty, 30, 22, tile);
    vline(tx, ty + 1, 20, tile);
    vline(tx + 31, ty + 1, 20, tile);
    int ix = tx + 8, iy = ty + 3;
    if (i == 0) {
      static const uint16_t C[] = {hex(0x5fbf5a), hex(0xe8506a), hex(0xffffff), hex(0x7fb3e0), hex(0x4a7fb5)};
      sprite(ix, iy, BT_FEED, 16, "grwoO", C);
      if (s.sick) rect(ix + 11, iy, 4, 3, hex(0xffffff)), rect(ix + 12, iy - 1, 2, 5, hex(0xffffff)),
          hline(ix + 11, iy + 1, 4, hex(0xe8506a)), vline(ix + 12, iy, 3, hex(0xe8506a));
    } else if (i == 1) {
      static const uint16_t C[] = {hex(0xbfe6ff), hex(0xf6d55c), hex(0xd9a83a), hex(0x5fbf5a), hex(0x3f8f3a)};
      sprite(ix, iy, BT_CLEAN, 16, "oyYgG", C);
    } else if (i == 2) {
      bool on = !s.lights_off;
      static const uint16_t ON[] = {hex(0xd9a83a), hex(0xfff0a0), hex(0xffffff), hex(0xa0a0a8), hex(0x707078)};
      static const uint16_t OFF[] = {hex(0x5a5068), hex(0x7a6a80), hex(0x9a8aa0), hex(0x707078), hex(0x505058)};
      sprite(ix, iy, BT_LIGHT, 16, "yYwsS", on ? ON : OFF);
      if (on) {
        put(ix + 1, iy + 2, hex(0xfff0a0)), put(ix + 14, iy + 2, hex(0xfff0a0));
        put(ix + 2, iy + 6, hex(0xfff0a0)), put(ix + 13, iy + 6, hex(0xfff0a0));
      }
    } else {
      beach_ball(ix + 8, iy + 7, 7);
    }
    if (attn[i] && blink) {
      rect(tx + 25, ty + 2, 4, 4, hex(0xe8506a));
    }
  }
}

inline void draw_bubble(int x, int y, int icon) {
  rect(x, y, 13, 11, WHITE);
  hline(x + 1, y - 1, 11, INK), hline(x + 1, y + 11, 11, INK);
  vline(x - 1, y + 1, 9, INK), vline(x + 13, y + 1, 9, INK);
  put(x - 2, y + 13, INK), put(x - 4, y + 15, INK);
  icon7(x + 3, y + 2, icon);
}

// =====================================================================================
inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(0x5EED0A1u);
  Save t;
  if (pref.load(&t) && t.version == VERSION && t.stage <= ADULT && t.form <= SKIPPER && t.quirk < NQUIRK &&
      t.name < NNAMES && t.poops <= 4 && t.past_n <= 4 && std::isfinite(t.full) && std::isfinite(t.mood) &&
      std::isfinite(t.energy) && std::isfinite(t.clean) && std::isfinite(t.care_sum)) {
    s = t;
  } else {
    fresh();
  }
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  pos = s.sleeping ? BED_X : 80;
  if (s.sleeping) act = A_SLEEP;
  set(s.sleeping ? A_SLEEP : A_IDLE, 1000);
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
  if (ms - pat_refill_ms > 60000) pat_refill_ms = ms, pat_budget = std::min(15.0f, pat_budget + 2);
  advance();
  input();
  behave();
  step_parts();
  think(ms);
  if (bg_dirty) build_bg();

  memcpy(buf, bg, W * H * 2);
  for (int i = 0; i < s.poops; i++) draw_mess(s.poop_x[i], FEET + 4 + (i % 2) * 3);
  draw_bowl();
  if (s.stage == EGG) draw_egg(80, FEET);
  else draw_pet((int) roundf(pos), FEET);
  if (ball_live) beach_ball((int) ball_x, (int) ball_y, 4);
  if (sponge_x > -50) {
    int sx = (int) sponge_x;
    rect(sx - 5, FEET - 3, 10, 5, hex(0xf6d55c));
    rect(sx - 5, FEET + 2, 10, 2, hex(0x5fbf5a));
    put(sx - 3, FEET - 2, hex(0xd9a83a)), put(sx + 2, FEET, hex(0xd9a83a));
  }
  bool off = s.lights_off;
  if (off) {
    for (int y = TOP; y < BAR; y++)
      for (int x = 0; x < W; x++) {
        if (y >= WIN_Y && y < WIN_Y + WIN_H && x >= WIN_X && x < WIN_X + WIN_W) continue;
        buf[y * W + x] = dark(buf[y * W + x]);
      }
  }
  draw_parts();
  if (think_icon >= 0) {
    int bx = std::clamp((int) pos + 8, 2, W - 16);
    int by = FEET - (s.stage == BABY ? 34 : s.stage == KID ? 44 : 52);
    draw_bubble(bx, by, think_icon);
  }
  draw_wall_text(off);
  draw_meters();
  draw_bar();
  present();
  maybe_save();
}

}  // namespace hatch
