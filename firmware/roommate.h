// Roommate: a little person living in a cutaway studio apartment on their own real-time schedule.
//   Each day gets a plan from the date: wake, coffee, work at the desk (sometimes frustrated), cook,
//   eat, guitar, reading, watering plants, errands out the door; lazy weekends, a friend over some
//   Saturdays, furniture rearranged now and then. Some days are bad (rain cloud, ice cream on the
//   couch), some great (dancing). The weather out the window is invented, plausible for the month.
//   They leave sticky notes on the fridge ("OUT OF MILK", "PLANT LOOKS SAD", "FRIEND OVER SAT").
//   Plants dry out with real time; milk runs out and gets bought. Catch-up after downtime is capped.
// Touch: tap the roommate to wave, the window for the blinds, a plant to water it, the fridge to
// read the latest note (tap again for older ones); hold the roommate for name, mood and activity.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>

#include "pixels.h"
#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"

namespace room {
using namespace px;

static const int TOP = 11, FLOOR = 141, CEIL = 46, ROOF = 22;
static const int FRIDGE_X0 = 4, FRIDGE_X1 = 19, COUNTER_X0 = 20, COUNTER_X1 = 48, DOOR_X0 = 50, DOOR_X1 = 62;
static const int WIN_X = 68, WIN_Y = 58, WIN_W = 34, WIN_H = 36;
static const int SLOT_X[3] = {85, 115, 143};
static const int PLANT_X[3] = {74, 96, 146}, PLANT_Y[3] = {96, 96, 76};
static const int LAMP_X = 112;
static const uint32_t VERSION = 0x524D0001;

enum Act : uint8_t { R_SLEEP, R_WAKE, R_COFFEE, R_BREAKFAST, R_WORK, R_COOK, R_EAT, R_NAP, R_GUITAR, R_READ, R_WATER,
                     R_PHONE, R_OUT, R_FRIEND, R_DANCE, R_ICECREAM, R_REARRANGE, R_STARE, R_CLEAN, R_LAZY, NACT };
static const char *const ACT_NAMES[] = {"SLEEPING", "WAKING UP", "COFFEE",   "BREAKFAST",   "WORKING",
                                        "COOKING",  "EATING",    "NAPPING",  "GUITAR",      "READING",
                                        "WATERING", "ON THE PHONE", "OUT",   "FRIEND OVER", "DANCING",
                                        "ICE CREAM", "REARRANGING", "DAYDREAMING", "CLEANING", "LOUNGING"};
enum Furn : uint8_t { COUCH, DESK, BED };
enum Weather : uint8_t { CLEAR, CLOUDY, RAIN, SNOW, FOG };
static const char *const WEATHER_NAMES[] = {"CLEAR", "CLOUDY", "RAIN", "SNOW", "FOG"};
static const char *const DAYS[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
static const char *const NAMES[] = {"JUNO", "PETRA", "MILO", "AGGIE", "RAFE", "TESS",
                                    "OMAR", "LIV",   "NIKO", "BEA",   "SOL",  "HUGO"};
static const int NNAMES = 12;
// layouts: which furniture sits in slot A (under the window), B, C
static const uint8_t LAYOUT[6][3] = {{COUCH, DESK, BED}, {DESK, COUCH, BED}, {BED, DESK, COUCH},
                                     {COUCH, BED, DESK}, {DESK, BED, COUCH}, {BED, COUCH, DESK}};

// sticky notes: '|' breaks the line, '%' takes the note's number
enum NoteId : uint8_t { N_MILK, N_PLANT, N_FRIEND, N_RENT, N_MOM, N_FRIDAY, N_BACK, N_BOUGHT, N_MOVED_COUCH,
                        N_MOVED_DESK, N_MOVED_BED, N_SONG, N_BAD, N_GREAT, N_THANKS, N_HI, N_LEFTOVERS,
                        N_WELCOME, N_SNOW, N_RAIN, NNOTE };
static const char *const NOTE_TEXT[] = {"OUT OF|MILK",    "PLANT LOOKS|SAD",  "FRIEND OVER|SAT", "RENT DUE",
                                        "CALL MOM|SUN",   "HAPPY|FRIDAY!",    "BACK AT %",       "BOUGHT|MILK",
                                        "MOVED THE|COUCH", "MOVED THE|DESK",  "MOVED THE|BED",   "NEW SONG:|% CHORDS",
                                        "BAD DAY.|ICE CREAM.", "GREAT DAY!",  "THANKS FOR|WATERING", "HI TO YOU|TOO",
                                        "LEFTOVERS|ARE YOURS", "HI! I LIVE|HERE NOW", "SNOW!|FINALLY", "TAKE AN|UMBRELLA"};
struct Note {
  uint8_t id, arg;
  uint16_t pad;
  uint32_t ts;
};

// Everything that survives a reboot.
struct Save {
  uint32_t version;
  uint32_t last_ts, born_ts, blinds_until, salt, day;
  float plant[3], bonus;
  uint16_t guitar_n, waves;
  uint8_t name, hair, hair_col, skin, shirt, friend_look, layout, blinds_user, milk, chords, notes_n, last_act;
  uint8_t thanks_day, hi_day, grocery_due, pad;
  Note notes[6];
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

inline const uint16_t INK = hex(0x241c24);
inline const uint16_t WHITE = hex(0xffffff);

inline float clamp100(float v) { return v < 0 ? 0 : (v > 100 ? 100 : v); }
inline int64_t local_secs(uint32_t ts) { return (int64_t) ts + tz_off; }
inline uint32_t local_day(uint32_t ts) { return (uint32_t) (local_secs(ts) / 86400); }
inline int local_min(uint32_t ts) { return (int) ((local_secs(ts) % 86400 + 86400) % 86400 / 60); }
inline int weekday(uint32_t day) { return (int) ((day + 4) % 7); }  // 1970-01-01 was a Thursday
inline void civil(uint32_t day, int &y, int &m, int &d) {           // days since 1970 -> date
  int32_t z = (int32_t) day + 719468;
  int32_t era = z / 146097;
  uint32_t doe = (uint32_t) (z - era * 146097);
  uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int32_t yy = (int32_t) yoe + era * 400;
  uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  uint32_t mp = (5 * doy + 2) / 153;
  d = (int) (doy - (153 * mp + 2) / 5 + 1);
  m = (int) (mp < 10 ? mp + 3 : mp - 9);
  y = (int) (yy + (m <= 2));
}
inline uint32_t mixh(uint32_t a) {
  a ^= a >> 16, a *= 0x7feb352d, a ^= a >> 15, a *= 0x846ca68b, a ^= a >> 16;
  return a;
}

// =====================================================================================
// the day's plan
// =====================================================================================
struct Plan {
  uint16_t at[28];
  uint8_t act[28];
  int n;
  bool bad, great, friend_, rearrange, weekend;
  uint8_t weather[6];  // per 4-hour block
};
inline Plan plan;
inline uint32_t plan_day = 0xFFFFFFFF;

inline uint8_t day_weather(uint32_t day, int block) {
  int y, m, d;
  civil(day, y, m, d);
  // chances of clear / cloudy / rain / snow / fog by month
  static const uint8_t P[12][5] = {{30, 30, 5, 30, 5},  {30, 30, 10, 25, 5}, {30, 30, 25, 10, 5}, {35, 30, 30, 0, 5},
                                   {45, 25, 25, 0, 5},  {55, 20, 22, 0, 3},  {60, 18, 20, 0, 2},  {55, 22, 20, 0, 3},
                                   {50, 25, 20, 0, 5},  {40, 30, 22, 0, 8},  {30, 32, 25, 8, 5},  {28, 30, 12, 25, 5}};
  uint32_t h = mixh(day * 2654435761u ^ s.salt ^ 0x5EA7);
  auto pick = [&](uint32_t r) {
    int v = (int) (r % 100), acc = 0;
    for (int i = 0; i < 5; i++) {
      acc += P[m - 1][i];
      if (v < acc) return (uint8_t) i;
    }
    return (uint8_t) CLOUDY;
  };
  uint8_t base = pick(h);
  uint32_t hb = mixh(h + (uint32_t) block * 977);
  if (hb % 100 < 30) {  // the sky changes during the day
    uint8_t w = pick(hb >> 8);
    if (!(w == SNOW && base == RAIN && m > 3 && m < 11)) return w;
  }
  if (base == FOG && block >= 3) return CLOUDY;  // fog burns off
  return base;
}

inline void build_plan(uint32_t day) {
  plan_day = day;
  Plan &p = plan;
  p.n = 0;
  uint32_t r = mixh(day * 0x9E3779B9u ^ s.salt);
  auto rr = [&]() { return r = mixh(r + 0x6D2B79F5u); };
  auto j = [&](int a, int b) { return a + (int) (rr() % (uint32_t) (b - a + 1)); };
  auto add = [&](int at, uint8_t a) {
    if (p.n < 28 && at >= 0 && at < 1440 && (p.n == 0 || at > p.at[p.n - 1])) p.at[p.n] = (uint16_t) at, p.act[p.n++] = a;
  };
  for (int b = 0; b < 6; b++) p.weather[b] = day_weather(day, b);
  int wd = weekday(day);
  p.weekend = wd == 0 || wd == 6;
  bool sunny = p.weather[2] == CLEAR;
  int roll = (int) (rr() % 100);
  p.bad = roll < (p.weather[2] == RAIN ? 16 : 10);
  p.great = !p.bad && roll >= 100 - (sunny ? 16 : 10);
  uint32_t week = (day + 3) / 7;  // weeks start on Sunday
  bool friend_week = mixh(week ^ s.salt ^ 0xF00D) % 3 != 0;
  p.friend_ = (wd == 6 && friend_week) || (wd == 5 && rr() % 100 < 12);
  p.rearrange = (p.weekend && rr() % 100 < 14) || rr() % 100 < 2;
  bool groceries = s.milk <= 2 || s.grocery_due;
  bool needs_water = s.plant[0] < 60 || s.plant[1] < 60 || s.plant[2] < 60;
  bool late = (wd == 0 || wd == 6) && rr() % 2;  // up late after Friday / Saturday

  add(0, late ? R_LAZY : R_SLEEP);
  if (late) add(j(30, 75), R_SLEEP);
  int wake = p.weekend ? 9 * 60 + j(0, 70) : 6 * 60 + 50 + j(0, 30) + (p.bad ? 25 : 0);
  add(wake, R_WAKE);
  add(wake + 8, R_COFFEE);
  add(wake + 28, R_BREAKFAST);
  int ev;
  if (!p.weekend) {
    int t = wake + 48;
    if (needs_water && rr() % 2) add(t, R_WATER), t += 12;
    add(std::max(t, 8 * 60 + 25 + j(0, 10)), R_WORK);
    if (rr() % 3 == 0) add(10 * 60 + 30 + j(0, 30), R_STARE), add(10 * 60 + 45 + j(30, 40), R_WORK);
    add(12 * 60 + j(0, 10), R_COOK);
    add(12 * 60 + 22, R_EAT);
    add(12 * 60 + 50, R_WORK);
    if (rr() % 3 == 0) add(15 * 60 + j(0, 30), R_PHONE), add(15 * 60 + 40, R_WORK);
    t = 17 * 60 + 30 + (p.bad ? 30 : 0) + j(0, 10);
    if (groceries && wd != 5) {
      add(t, R_OUT);
      t += 55;
    } else {
      static const uint8_t PICK[] = {R_GUITAR, R_READ, R_CLEAN, R_STARE, R_WATER};
      uint8_t a = PICK[rr() % (needs_water ? 5 : 4)];
      add(t, a);
      t += a == R_WATER ? 15 : 50;
    }
    add(std::max(t, 18 * 60 + 30), R_COOK);
    add(std::max(t, 18 * 60 + 30) + 28, R_EAT);
    ev = std::max(t, 18 * 60 + 30) + 60;
  } else {
    int t = wake + 50;
    add(t, R_LAZY);
    if (needs_water) add(t + 50, R_WATER);
    if (wd == 6 && (groceries || rr() % 3 == 0)) {
      add(11 * 60 + 30, R_OUT);
      add(13 * 60, R_COOK);
    } else {
      add(12 * 60 + 30 + j(0, 20), R_COOK);
    }
    add(13 * 60 + 25, R_EAT);
    if (p.rearrange) add(14 * 60 + 10, R_REARRANGE), add(14 * 60 + 50, R_LAZY);
    else {
      static const uint8_t PICK[] = {R_GUITAR, R_READ, R_CLEAN, R_LAZY};
      add(14 * 60 + 10, PICK[rr() % 4]);
    }
    add(15 * 60 + 30 + j(0, 20), R_NAP);
    add(16 * 60 + 40, wd == 0 ? R_PHONE : (rr() % 2 ? R_GUITAR : R_STARE));
    add(17 * 60 + 30, R_LAZY);
    add(18 * 60 + 40, R_COOK);
    add(19 * 60 + 10, R_EAT);
    ev = 19 * 60 + 40;
  }
  if (p.friend_) {
    add(ev, R_FRIEND);
    ev += 150;
  } else if (p.bad) {
    add(ev, R_ICECREAM);
    ev += 60;
  } else if (p.great) {
    add(ev, R_DANCE);
    add(ev + 20, R_GUITAR);
    ev += 70;
  } else {
    static const uint8_t PICK[] = {R_GUITAR, R_READ, R_PHONE, R_LAZY, R_STARE};
    add(ev, PICK[rr() % 5]);
    ev += 60;
  }
  add(ev, rr() % 2 ? R_READ : R_LAZY);
  int bed = (wd == 5 || wd == 6) ? 23 * 60 + j(20, 50) : 22 * 60 + 30 + j(0, 25);
  add(std::max(bed, ev + 20), R_SLEEP);
}

inline uint8_t act_at(int mins) {
  uint8_t a = R_SLEEP;
  for (int i = 0; i < plan.n; i++)
    if (plan.at[i] <= mins) a = plan.act[i];
  return a;
}
inline int act_end_min(int mins) {
  for (int i = 0; i < plan.n; i++)
    if (plan.at[i] > mins) return plan.at[i];
  return 1440;
}
inline uint8_t weather_now() { return plan.weather[std::clamp(hour / 4, 0, 5)]; }

// =====================================================================================
// notes and state
// =====================================================================================
inline void note(uint8_t id, uint8_t arg = 0) {
  // don't repeat the newest note
  if (s.notes_n && s.notes[0].id == id && s.notes[0].arg == arg && cur_ts - s.notes[0].ts < 86400) return;
  for (int i = 5; i > 0; i--) s.notes[i] = s.notes[i - 1];
  s.notes[0] = {id, arg, 0, cur_ts};
  if (s.notes_n < 6) s.notes_n++;
  dirty = urgent = true;
}
inline bool noted_recently(uint8_t id, uint32_t secs) {
  for (int i = 0; i < s.notes_n; i++)
    if (s.notes[i].id == id && cur_ts - s.notes[i].ts < secs) return true;
  return false;
}

inline uint8_t cur_act = R_SLEEP;
inline bool friend_here() { return cur_act == R_FRIEND; }

inline void fresh() {
  memset(&s, 0, sizeof s);
  s.version = VERSION;
  s.salt = rnd();
  s.name = rnd() % NNAMES;
  s.hair = rnd() % 5;
  s.hair_col = rnd() % 6;
  s.skin = rnd() % 5;
  s.shirt = rnd() % 7;
  s.friend_look = rnd() % 7;
  s.layout = rnd() % 6;
  s.milk = 4;
  s.chords = 2;
  s.plant[0] = 80, s.plant[1] = 65, s.plant[2] = 90;
  s.last_act = 0xFF;
}

// What happens when an activity starts (applies during catch-up too).
inline void enter(uint8_t a, uint8_t prev, int mins) {
  int wd = weekday(local_day(cur_ts));
  if (prev == R_OUT) {
    s.milk = 7;
    s.grocery_due = 0;
    note(N_BOUGHT);
  }
  if (prev == R_REARRANGE) {
    uint8_t old = s.layout % 6, nl = (uint8_t) ((old + 1 + mixh(cur_ts) % 5) % 6);
    // which piece went where it wasn't before
    uint8_t moved = COUCH;
    for (int i = 0; i < 3; i++)
      if (LAYOUT[nl][i] != LAYOUT[old][i]) {
        moved = LAYOUT[nl][i];
        break;
      }
    s.layout = nl;
    note(moved == COUCH ? N_MOVED_COUCH : moved == DESK ? N_MOVED_DESK : N_MOVED_BED);
    bg_dirty = true;
  }
  switch (a) {
    case R_COFFEE:
      if (s.milk > 0) s.milk--;
      if (s.milk == 0) note(N_MILK), s.grocery_due = 1;
      break;
    case R_OUT: note(N_BACK, (uint8_t) ((act_end_min(mins) / 60) % 12 == 0 ? 12 : (act_end_min(mins) / 60) % 12)); break;
    case R_WATER:
      for (auto &p : s.plant)
        if (p < 70) p = 100;
      break;
    case R_GUITAR:
      if (++s.guitar_n % 6 == 0) {
        s.chords = std::min(9, s.chords + 1);
        note(N_SONG, s.chords);
      }
      break;
    case R_ICECREAM: note(N_BAD); break;
    case R_DANCE: note(N_GREAT); break;
    case R_EAT:
      if (mins > 18 * 60 && plan.great && !noted_recently(N_LEFTOVERS, 5 * 86400)) note(N_LEFTOVERS);
      break;
    case R_WAKE: {
      int y, m, d;
      civil(local_day(cur_ts), y, m, d);
      if (d == 1) note(N_RENT);
      else if (wd == 3 && plan.n && (mixh(((local_day(cur_ts) + 3) / 7) ^ s.salt ^ 0xF00D) % 3 != 0)) note(N_FRIEND);
      else if (wd == 5 && mixh(local_day(cur_ts)) % 3 == 0) note(N_FRIDAY);
      else if (wd == 6 && mixh(local_day(cur_ts) ^ 7) % 3 == 0) note(N_MOM);
      else if (plan.weather[2] == SNOW && !noted_recently(N_SNOW, 20 * 86400)) note(N_SNOW);
      else if (plan.weather[2] == RAIN && mixh(local_day(cur_ts) ^ 11) % 4 == 0) note(N_RAIN);
    } break;
    default: break;
  }
  dirty = true;
}

inline void step(uint32_t ts, float dt) {
  cur_ts = ts;
  uint32_t day = local_day(ts);
  if (day != plan_day) build_plan(day);
  if (day != s.day) {
    s.day = day;
    s.waves = 0;
    s.bonus *= 0.3f;
  }
  int mins = local_min(ts);
  uint8_t a = act_at(mins);
  if (s.last_act == 0xFF) s.last_act = a;
  if (a != s.last_act) {
    uint8_t prev = s.last_act;
    s.last_act = a;
    enter(a, prev, mins);
  }
  cur_act = a;
  // plants dry out; the sunny sill faster
  bool sunny = plan.weather[std::clamp(mins / 240, 0, 5)] == CLEAR && mins > 8 * 60 && mins < 17 * 60;
  s.plant[0] -= (sunny ? 2.4f : 1.6f) * dt;
  s.plant[1] -= (sunny ? 2.0f : 1.4f) * dt;
  s.plant[2] -= 1.1f * dt;
  for (auto &p : s.plant) p = std::max(0.0f, p);
  if ((s.plant[0] < 22 || s.plant[1] < 22 || s.plant[2] < 22) && a != R_SLEEP && a != R_OUT && !noted_recently(N_PLANT, 86400))
    note(N_PLANT);
  s.bonus = std::max(-30.0f, std::min(30.0f, s.bonus * (1 - 0.05f * dt)));
}

inline float mood() {
  float m = plan.bad ? 30 : plan.great ? 88 : 64;
  uint8_t w = weather_now();
  if (w == RAIN) m -= 6;
  if (w == CLEAR) m += 4;
  if (friend_here()) m += 15;
  float dry = 0;
  for (float p : s.plant) dry += p < 25 ? 4 : 0;
  return clamp100(m + s.bonus - dry);
}
inline const char *mood_word() {
  float m = mood();
  return m < 35 ? "GLUM" : m < 55 ? "OKAY" : m < 80 ? "GOOD" : "GREAT";
}

inline void advance() {
  if (!time_ok) return;
  if (!caught_up) {
    caught_up = true;
    if (s.born_ts == 0) {
      s.born_ts = now_ts;
      cur_ts = now_ts;
      note(N_WELCOME);
    }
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
    bg_dirty = true;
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
// places
// =====================================================================================
inline int slot_of(uint8_t f) {
  for (int i = 0; i < 3; i++)
    if (LAYOUT[s.layout % 6][i] == f) return i;
  return 0;
}
inline int couch_x() { return SLOT_X[slot_of(COUCH)]; }
inline int desk_x() { return SLOT_X[slot_of(DESK)]; }
inline int bed_x() { return SLOT_X[slot_of(BED)]; }
inline int chair_x() { return desk_x() - 9; }
inline bool asleep() { return cur_act == R_SLEEP || cur_act == R_NAP; }
inline bool blinds_open() {
  if (now_ts < s.blinds_until) return s.blinds_user == 1;
  float h = hour + minute / 60.0f;
  return !asleep() && cur_act != R_OUT && h >= 7 && h < 18.5f;
}
inline bool lamp_on() {
  float h = hour + minute / 60.0f;
  if (cur_act == R_SLEEP || cur_act == R_OUT) return false;
  return h >= 17.0f || h < 7.5f || !blinds_open() || weather_now() == RAIN;
}

// =====================================================================================
// drawing helpers
// =====================================================================================
inline void flat_oval(int cx, int cy, int rx, int ry, uint16_t c) {
  float frx = rx + 0.5f, fry = ry + 0.5f;
  for (int j = -ry; j <= ry; j++)
    for (int i = -rx; i <= rx; i++) {
      float a = i / frx, b = j / fry;
      if (a * a + b * b <= 1.0f) put(cx + i, cy + j, c);
    }
}
inline void box(int x, int y, int w, int h, uint16_t fill, uint16_t edge) {
  rect(x, y, w, h, edge);
  rect(x + 1, y + 1, w - 2, h - 2, fill);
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

// =====================================================================================
// furniture (side views, feet on the floor)
// =====================================================================================
inline void draw_couch(int cx) {
  uint16_t c = hex(0x5a8a8a), d = hex(0x3e6a6a), l = hex(0x7aaaa8);
  box(cx - 16, FLOOR - 15, 32, 8, c, d);               // back
  box(cx - 16, FLOOR - 9, 32, 6, l, d);                // seat
  box(cx - 18, FLOOR - 12, 4, 9, c, d);                // arms
  box(cx + 14, FLOOR - 12, 4, 9, c, d);
  vline(cx, FLOOR - 9, 6, d);
  rect(cx - 15, FLOOR - 3, 2, 3, hex(0x4a3428)), rect(cx + 13, FLOOR - 3, 2, 3, hex(0x4a3428));
  box(cx - 12, FLOOR - 14, 6, 5, hex(0xe8b860), hex(0xb88a40));  // a cushion
}
inline void draw_bed(int cx) {
  box(cx - 15, FLOOR - 9, 30, 6, hex(0x8a6a4a), hex(0x5a4430));  // frame
  rect(cx - 15, FLOOR - 3, 2, 3, hex(0x5a4430)), rect(cx + 13, FLOOR - 3, 2, 3, hex(0x5a4430));
  box(cx - 15, FLOOR - 17, 3, 14, hex(0x8a6a4a), hex(0x5a4430));  // headboard
  rect(cx - 12, FLOOR - 11, 26, 3, hex(0xf0ece4));               // mattress
  box(cx - 12, FLOOR - 13, 7, 3, WHITE, hex(0xc8c0b8));           // pillow
  rect(cx - 4, FLOOR - 11, 18, 3, hex(0x6a7ac8));                // blanket
  hline(cx - 4, FLOOR - 11, 18, hex(0x8a9ae0));
}
inline void draw_desk(int cx) {
  uint16_t w = hex(0xb08458), d = hex(0x7a5838);
  rect(cx - 10, FLOOR - 15, 22, 2, w);
  hline(cx - 10, FLOOR - 13, 22, d);
  rect(cx + 8, FLOOR - 13, 3, 13, d);
  rect(cx - 9, FLOOR - 13, 2, 13, d);
  box(cx + 1, FLOOR - 12, 7, 8, w, d);  // drawers
  hline(cx + 3, FLOOR - 9, 3, d);
  // laptop
  rect(cx - 4, FLOOR - 17, 9, 2, hex(0x8a8a94));
  line(cx + 4, FLOOR - 17, cx + 2, FLOOR - 23, hex(0x5a5a64));
  line(cx + 5, FLOOR - 17, cx + 3, FLOOR - 23, hex(0x5a5a64));
  // mug and a lamp
  rect(cx - 9, FLOOR - 18, 3, 3, hex(0xe86a5a));
  // chair
  int ch = cx - 9 - 9;
  rect(ch - 4, FLOOR - 9, 9, 2, hex(0x4a4a58));
  vline(ch, FLOOR - 7, 7, hex(0x3a3a44));
  hline(ch - 3, FLOOR - 1, 7, hex(0x3a3a44));
  rect(ch - 5, FLOOR - 18, 2, 10, hex(0x4a4a58));
}

inline void draw_plant(int i, bool bg_layer) {
  float w = s.plant[i];
  int x = PLANT_X[i], y = PLANT_Y[i];
  bool sad = w < 25, dry = w < 50;
  uint16_t leaf = sad ? hex(0xa89a4a) : dry ? hex(0x6a9a4a) : hex(0x4aa04a);
  uint16_t leaf2 = sad ? hex(0x8a7a3a) : hex(0x2f7a3a);
  if (i < 2) {
    // pot on the sill
    rect(x - 3, y - 5, 7, 5, hex(0xc8683a));
    hline(x - 4, y - 6, 9, hex(0xd8784a));
    int droop = sad ? 3 : dry ? 1 : 0;
    for (int k = -2; k <= 2; k++) {
      int tx = x + k * 2 + (k < 0 ? -droop : k > 0 ? droop : 0), ty = y - 12 + abs(k) * 2 + droop * 2;
      line(x, y - 6, tx, ty, leaf2);
      flat_oval(tx, ty, 1, 1, leaf);
    }
    if (i == 1 && !sad) put(x, y - 13, hex(0xe8608a)), put(x + 1, y - 12, hex(0xe8608a));  // a flower
  } else {
    // trailing plant on the shelf
    rect(x - 4, y - 5, 8, 5, hex(0xe8e0d0));
    hline(x - 4, y - 5, 8, hex(0xc8c0b0));
    int len = sad ? 8 : dry ? 14 : 20;
    for (int v = 0; v < 3; v++) {
      int vx = x - 3 + v * 3;
      for (int k = 0; k < len - v * 3; k++) {
        int px_ = vx + (int) (sinf(k * 0.5f + v) * 1.5f), py_ = y + k;
        put(px_, py_, leaf2);
        if (k % 3 == 1) put(px_ + 1, py_, leaf);
      }
    }
  }
  (void) bg_layer;
}

// =====================================================================================
// the room (rebuilt on the minute or when something changes)
// =====================================================================================
inline void build_bg() {
  uint16_t *keep = buf;
  buf = bg;
  float h = hour + minute / 60.0f;
  bool open = blinds_open();
  // cutaway shell
  fill(hex(0x2a2228));
  // wallpaper with a small pattern
  for (int y = CEIL; y < FLOOR; y++)
    for (int x = 3; x < W - 3; x++) {
      bool dot = (x % 8 == 4) && (y % 8 == 2 || y % 8 == 6) && ((x / 8 + y / 8) % 2);
      buf[y * W + x] = dot ? hex(0xd8c4a4) : hex(0xeedcbc);
    }
  rect(3, FLOOR - 4, W - 6, 4, hex(0xc8a888));  // baseboard
  hline(3, FLOOR - 4, W - 6, hex(0xa88868));
  // floor
  for (int y = FLOOR; y < 150; y++)
    for (int x = 3; x < W - 3; x++) {
      int band = (y - FLOOR) / 3;
      bool seam = (y - FLOOR) % 3 == 0 || (x + band * 17) % 29 == 0;
      buf[y * W + x] = seam ? hex(0x8a5a3a) : (band % 2 ? hex(0xb07850) : hex(0xbc845a));
    }
  hline(3, 149, W - 6, hex(0x5a3a2a));
  // slab and bricks below
  for (int y = 150; y < H; y++)
    for (int x = 0; x < W; x++) {
      int off = ((y - 150) / 4) % 2 ? 4 : 0;
      bool mortar = (y - 150) % 4 == 3 || (x + off) % 8 == 7;
      buf[y * W + x] = mortar ? hex(0x4a3434) : hex(0x7a4a40);
    }
  // above the ceiling: the roof under the open sky
  uint8_t wth0 = weather_now();
  for (int y = ROOF; y < CEIL - 4; y++) {
    uint16_t c = mix(sky_at(h, true), sky_at(h, false), (y - ROOF) / (float) (CEIL - 4 - ROOF));
    if (wth0 == CLOUDY || wth0 == RAIN || wth0 == SNOW) c = mix(c, hex(h > 7 && h < 18 ? 0x9aa0a8 : 0x2a2c34), 0.5f);
    if (wth0 == FOG) c = mix(c, hex(0xc8ccd0), 0.6f);
    hline(0, y, W, c);
  }
  {
    bool nt = h < 6.2f || h >= 18.5f;
    if (nt && wth0 == CLEAR) {
      for (int i = 0; i < 14; i++) put((i * 37 + 11) % W, ROOF + 1 + (i * 7) % 12, hex(0xe8e8ff));
      disc(30, ROOF + 6, 3, hex(0xf4f0d0)), disc(31, ROOF + 5, 2, sky_at(h, true));
    } else if (!nt && wth0 == CLEAR && h > 6.5f && h < 18) {
      float st = (h - 6.5f) / 11.5f;
      disc(8 + (int) (st * 144), ROOF + 14 - (int) (sinf(st * 3.14159f) * 11), 3, hex(0xfff1a8));
    } else if (wth0 != CLEAR) {
      uint16_t cl = nt ? hex(0x3a3c48) : hex(0xe0e4e8);
      for (int k = 0; k < 3; k++) flat_oval((k * 57 + minute * 2) % (W + 20) - 10, ROOF + 4 + k * 3, 9, 3, cl);
    }
  }
  // roof line, chimney, antenna, the neighbour's water tank
  rect(18, CEIL - 14, 8, 10, hex(0x8a4a3a));
  hline(17, CEIL - 15, 10, hex(0x5a3a2a));
  vline(132, CEIL - 20, 16, hex(0x4a4a50));
  hline(128, CEIL - 18, 9, hex(0x4a4a50)), hline(129, CEIL - 15, 7, hex(0x4a4a50));
  rect(92, CEIL - 12, 14, 8, hex(0x8a7a6a));
  hline(91, CEIL - 13, 16, hex(0x5a4a3a));
  vline(94, CEIL - 4, 4, hex(0x5a4a3a)), vline(103, CEIL - 4, 4, hex(0x5a4a3a));
  rect(0, CEIL - 4, W, 4, hex(0x3a2e30));
  if (wth0 == SNOW) hline(0, CEIL - 5, W, WHITE), hline(17, CEIL - 16, 10, WHITE);
  rect(0, TOP, W, ROOF - TOP, hex(0x2a2228));
  // window: sky, weather, skyline, blinds
  rect(WIN_X - 3, WIN_Y - 3, WIN_W + 6, WIN_H + 6, hex(0xf4f0e8));
  uint8_t wth = weather_now();
  for (int y = 0; y < WIN_H; y++) {
    uint16_t c = mix(sky_at(h, true), sky_at(h, false), y / (float) WIN_H);
    if (wth == CLOUDY || wth == RAIN || wth == SNOW) c = mix(c, hex(h > 7 && h < 18 ? 0x9aa0a8 : 0x2a2c34), 0.55f);
    if (wth == FOG) c = mix(c, hex(0xc8ccd0), 0.6f);
    hline(WIN_X, WIN_Y + y, WIN_W, c);
  }
  bool night = h < 6.2f || h >= 18.5f;
  if (night && wth == CLEAR) {
    static const uint8_t SX[] = {4, 12, 21, 29, 8, 25}, SY[] = {4, 9, 3, 11, 15, 6};
    for (int i = 0; i < 6; i++) put(WIN_X + SX[i], WIN_Y + SY[i], hex(0xe8e8ff));
    disc(WIN_X + 26, WIN_Y + 8, 3, hex(0xf4f0d0));
  } else if (!night && wth == CLEAR && h > 7 && h < 17.5f) {
    float t = (h - 7) / 10.5f;
    disc(WIN_X + 4 + (int) (t * (WIN_W - 8)), WIN_Y + 14 - (int) (sinf(t * 3.14159f) * 9), 3, hex(0xfff1a8));
  }
  if (wth == CLOUDY || wth == RAIN || wth == SNOW) {
    uint16_t cl = night ? hex(0x3a3c48) : hex(0xd8dce0);
    flat_oval(WIN_X + 8 + minute % 10, WIN_Y + 7, 7, 3, cl);
    flat_oval(WIN_X + 22 - minute % 8, WIN_Y + 12, 8, 3, cl);
  }
  // city outside
  static const uint8_t BH[] = {10, 16, 8, 20, 13, 9, 18, 12};
  for (int b = 0; b < 8; b++) {
    int bx = WIN_X + b * 5, top = WIN_H - BH[b];
    for (int y = top; y < WIN_H; y++)
      for (int x = 0; x < 5 && bx + x < WIN_X + WIN_W; x++) {
        uint16_t c = night ? hex(0x1c1e2a) : (wth == FOG ? hex(0xa8acb4) : hex(0x7a7e90));
        bool lit = night && x % 2 == 1 && y % 3 == 1 && (mixh(b * 31 + y * 7 + x) % 3 == 0);
        put(bx + x, WIN_Y + y, lit ? hex(0xf6d88a) : c);
      }
  }
  // blinds
  uint16_t sl = hex(0xf0e8d8), sld = hex(0xc8bca8);
  if (open) {
    rect(WIN_X, WIN_Y, WIN_W, 4, sl);
    hline(WIN_X, WIN_Y + 1, WIN_W, sld), hline(WIN_X, WIN_Y + 3, WIN_W, sld);
  } else {
    for (int y = 0; y < WIN_H; y++) hline(WIN_X, WIN_Y + y, WIN_W, y % 3 == 2 ? sld : sl);
    if (night) for (int y = 1; y < WIN_H; y += 3) hline(WIN_X + 2, WIN_Y + y, WIN_W - 4, hex(0xe8d8b0));  // light behind
  }
  vline(WIN_X + WIN_W - 4, WIN_Y + 4, open ? 8 : WIN_H - 4, hex(0x9a9080));  // cord
  rect(WIN_X - 5, WIN_Y + WIN_H + 1, WIN_W + 10, 3, hex(0xe8e0d0));         // sill
  hline(WIN_X - 5, WIN_Y + WIN_H + 3, WIN_W + 10, hex(0xb8b0a0));
  // kitchen: fridge, counter, cabinets, stove
  box(FRIDGE_X0, FLOOR - 38, FRIDGE_X1 - FRIDGE_X0 + 1, 38, hex(0xe8ecf0), hex(0x9aa4b0));
  hline(FRIDGE_X0 + 1, FLOOR - 26, FRIDGE_X1 - FRIDGE_X0 - 1, hex(0x9aa4b0));
  vline(FRIDGE_X1 - 2, FLOOR - 34, 5, hex(0x9aa4b0)), vline(FRIDGE_X1 - 2, FLOOR - 22, 7, hex(0x9aa4b0));
  box(COUNTER_X0, FLOOR - 22, COUNTER_X1 - COUNTER_X0 + 1, 22, hex(0xb8845a), hex(0x7a5438));
  rect(COUNTER_X0, FLOOR - 23, COUNTER_X1 - COUNTER_X0 + 1, 2, hex(0xe8e4dc));
  vline(COUNTER_X0 + 14, FLOOR - 20, 18, hex(0x7a5438));
  put(COUNTER_X0 + 12, FLOOR - 14, hex(0xe8e4dc)), put(COUNTER_X0 + 16, FLOOR - 14, hex(0xe8e4dc));
  box(COUNTER_X0, FLOOR - 70, COUNTER_X1 - COUNTER_X0 + 1, 16, hex(0xb8845a), hex(0x7a5438));
  vline(COUNTER_X0 + 14, FLOOR - 69, 14, hex(0x7a5438));
  // stove top and pot
  rect(COUNTER_X0 + 18, FLOOR - 24, 9, 1, hex(0x3a3a3a));
  box(COUNTER_X0 + 19, FLOOR - 29, 7, 5, hex(0x8a8e98), hex(0x5a5e68));
  // coffee maker and a kettle
  box(COUNTER_X0 + 3, FLOOR - 32, 6, 9, hex(0x3a3a44), hex(0x22222a));
  rect(COUNTER_X0 + 4, FLOOR - 26, 4, 3, hex(0x9ac0d8));
  // door
  box(DOOR_X0, FLOOR - 38, DOOR_X1 - DOOR_X0 + 1, 38, hex(0x8a5a3a), hex(0x5a3a26));
  box(DOOR_X0 + 2, FLOOR - 35, DOOR_X1 - DOOR_X0 - 3, 14, hex(0x9a6a48), hex(0x6a4a30));
  box(DOOR_X0 + 2, FLOOR - 19, DOOR_X1 - DOOR_X0 - 3, 14, hex(0x9a6a48), hex(0x6a4a30));
  put(DOOR_X1 - 2, FLOOR - 20, hex(0xf0c040));
  // coat hook with a coat (gone when they're out)
  if (cur_act != R_OUT) {
    rect(DOOR_X1 + 2, FLOOR - 40, 2, 2, hex(0x5a3a26));
    for (int y = 0; y < 14; y++) hline(DOOR_X1 + 1 - y / 5, FLOOR - 38 + y, 4 + (y / 5) * 2, hex(0x8a3a3a));
  }
  // picture and shelf
  box(106, 62, 14, 12, hex(0xf8f4ec), hex(0x5a3a26));
  for (int k = 0; k < 10; k++) put(108 + k, 70 - (int) (sinf(k * 0.7f) * 2), hex(0x4a8ac0));
  disc(116, 66, 1, hex(0xf0c040));
  rect(126, 76, 28, 2, hex(0x8a5a3a));
  rect(128, 67, 3, 9, hex(0xc04a4a)), rect(131, 68, 3, 8, hex(0x4a7ac0)), rect(134, 66, 3, 10, hex(0xe8c060));
  rect(137, 69, 2, 7, hex(0x5aa07a));
  // guitar on its stand (when not being played)
  if (cur_act != R_GUITAR) {
    int gx = 152, gy = FLOOR - 4;
    flat_oval(gx, gy - 5, 3, 4, hex(0xc8783a));
    flat_oval(gx, gy - 11, 2, 3, hex(0xc8783a));
    put(gx, gy - 7, hex(0x3a2418));
    vline(gx, gy - 24, 13, hex(0x5a3a26));
    rect(gx - 1, gy - 26, 3, 2, hex(0x3a2418));
  }
  // ceiling lamp
  vline(LAMP_X, CEIL, 5, hex(0x3a3434));
  bool lamp = lamp_on();
  for (int y = 0; y < 5; y++) hline(LAMP_X - 2 - y, CEIL + 5 + y, 5 + y * 2, hex(0x4a8a7a));
  hline(LAMP_X - 2, CEIL + 10, 5, lamp ? hex(0xfff0b0) : hex(0x9a9a90));
  // sill and shelf plants
  for (int i = 0; i < 3; i++) draw_plant(i, true);
  // furniture
  for (int i = 0; i < 3; i++) {
    uint8_t f = LAYOUT[s.layout % 6][i];
    if (f == COUCH) draw_couch(SLOT_X[i]);
    else if (f == BED) draw_bed(SLOT_X[i]);
    else draw_desk(SLOT_X[i]);
  }
  // lamp light as a warm pool; dim sill light from the window by day
  if (lamp)
    for (int j = 0; j < FLOOR - CEIL - 12; j++)
      for (int i = -60; i <= 60; i++) {
        float d = sqrtf(i * i * 0.5f + j * j * 0.8f);
        if (d < 70) add_light(LAMP_X + i, CEIL + 14 + j, (int) (30 * (1 - d / 70)), (int) (20 * (1 - d / 70)), 0);
      }
  if (open && !night && wth == CLEAR)
    for (int j = 0; j < 30; j++)
      for (int i = 0; i < WIN_W + 10; i++) add_light(WIN_X - 5 + i + j / 3, WIN_Y + WIN_H + 4 + j, 10, 9, 4);
  // fridge notes (count)
  static const uint32_t NC[] = {0xf6e36a, 0xf6a6c8, 0x9ae0f0, 0xb8f08a};
  for (int i = 0; i < s.notes_n && i < 4; i++) {
    int nx = FRIDGE_X0 + 3 + (i % 2) * 6, ny = FLOOR - 36 + (i / 2) * 6;
    rect(nx, ny, 5, 5, hex(NC[(s.notes[i].id + i) % 4]));
    put(nx + 2, ny, hex(0xd83a3a));
  }
  buf = keep;
  bg_dirty = false;
}

// =====================================================================================
// people
// =====================================================================================
struct Look {
  uint8_t hair, hair_col, skin, shirt;
};
inline Look me() { return {s.hair, s.hair_col, s.skin, s.shirt}; }
inline Look pal() { return {(uint8_t) ((s.hair + 2) % 5), (uint8_t) ((s.hair_col + 3) % 6), (uint8_t) ((s.skin + 2) % 5), s.friend_look}; }
static const uint32_t SKIN[] = {0xf8d8c0, 0xe8b890, 0xc88a60, 0x9a6440, 0x6a4430};
static const uint32_t HAIRC[] = {0x2a1a14, 0x6a4024, 0xc88a3a, 0xe8d090, 0xb84a2a, 0x5a5a6a};
static const uint32_t SHIRT[] = {0xe85a5a, 0x5a8ae8, 0x5ab87a, 0xe8b84a, 0x9a6ad8, 0xf0f0f0, 0x3a3a48};

enum Pose : uint8_t { STAND, WALK, SIT, SIT_DESK, LIE, ARMS_UP, WAVE, PUSH, HEAD_DOWN };
enum Prop : uint8_t { NO_PROP, MUG, BOWL, BOOK, GUITAR, CAN, PHONE, BROOM, TUB, SPATULA };

// Person with feet at (x, feet), facing dir. Sitting puts the hips at the given seat height.
inline void draw_person(int x, int feet, int dir, uint8_t pose, uint8_t prop, Look lk, int eyes, bool smile) {
  uint32_t ms = esphome::millis();
  uint16_t skin = hex(SKIN[lk.skin % 5]), hair = hex(HAIRC[lk.hair_col % 6]), shirt = hex(SHIRT[lk.shirt % 7]);
  uint16_t sd = mix(shirt, INK, 0.3f), pants = hex(0x3a4a6a), shoe = hex(0x2a2224);
  if (pose == LIE) {
    // lying on its back, head toward -dir side
    int hx = x - dir * 9, hy = feet - 3;
    rect(std::min(x - dir * 5, x + dir * 8) , hy - 1, 14, 3, pants);
    rect(std::min(hx + dir * 3, hx + dir * 10), hy - 2, 8, 4, shirt);
    disc(hx, hy - 1, 3, skin);
    for (int k = -3; k <= 3; k++) put(hx + k, hy - 4 + (abs(k) == 3), hair);
    if (eyes == 1) put(hx + dir, hy - 1, INK);
    return;
  }
  bool sit = pose == SIT || pose == SIT_DESK || pose == HEAD_DOWN;
  int step = pose == WALK ? (int) ((ms / 160) % 2) : 0;
  int hip = sit ? feet : feet - 8;
  // legs
  if (sit) {
    rect(std::min(x, x + dir * 6), hip - 2, 7, 3, pants);
    vline(x + dir * 6, hip, 6, pants);
    put(x + dir * 7, hip + 5, shoe), put(x + dir * 6, hip + 5, shoe);
  } else {
    int lx = x - 1 - (step ? 1 : 0), rx = x + 1 + (step ? 1 : 0);
    vline(lx, hip, 7, pants), vline(rx, hip, 7, pants);
    put(lx - (dir < 0), feet - 1, shoe), put(lx + (dir > 0), feet - 1, shoe);
    put(rx - (dir < 0), feet - 1, shoe), put(rx + (dir > 0), feet - 1, shoe);
  }
  // torso
  int bob = (pose == ARMS_UP) ? (int) ((ms / 250) % 2) : 0;
  int ty = hip - 9 - bob;
  rect(x - 3, ty, 7, 9, shirt);
  vline(x - 3, ty, 9, sd);
  // head
  int hx = x + dir, hy = ty - 5;
  if (pose == HEAD_DOWN) hx += dir * 3, hy += 3;
  disc(hx, hy, 4, skin);
  // hair styles
  switch (lk.hair % 5) {
    case 0:  // short
      for (int k = -4; k <= 4; k++) put(hx + k, hy - 4 + (abs(k) >= 3), hair), put(hx + k, hy - 3, hair);
      put(hx - dir * 4, hy - 2, hair), put(hx - dir * 4, hy - 1, hair);
      break;
    case 1:  // bun
      for (int k = -4; k <= 4; k++) put(hx + k, hy - 3 - (abs(k) < 3), hair);
      disc(hx - dir * 2, hy - 6, 2, hair);
      vline(hx - dir * 4, hy - 2, 3, hair);
      break;
    case 2:  // long
      for (int k = -4; k <= 4; k++) put(hx + k, hy - 4 + (abs(k) >= 3), hair), put(hx + k, hy - 3, hair);
      rect(hx - dir * 5 - (dir < 0 ? 1 : 0), hy - 3, 2, 9, hair);
      break;
    case 3:  // curly
      for (int k = 0; k < 8; k++) disc(hx + (int) (cosf(3.4f + k * 0.42f) * 4), hy + (int) (sinf(3.4f + k * 0.42f) * 4), 1, hair);
      break;
    default:  // beanie
      for (int k = -4; k <= 4; k++) put(hx + k, hy - 4 + (abs(k) >= 3), hex(0xd84a3a)), put(hx + k, hy - 3, hex(0xd84a3a));
      hline(hx - 4, hy - 2, 9, hex(0xb83a2a));
      put(hx, hy - 5, hex(0xf0e8d8));
      break;
  }
  // face
  if (pose != HEAD_DOWN) {
    int ex = hx + dir * 2, ey = hy - 1;
    bool blink = ((ms + x * 37) % 3900) < 130;
    if (eyes == 1 || blink) put(ex, ey + 1, INK), put(ex - dir, ey + 1, mix(skin, INK, 0.4f));
    else if (eyes == 2) put(ex, ey, INK), put(ex - 1, ey + 1, INK), put(ex + 1, ey + 1, INK);
    else put(ex, ey, INK);
    if (smile) put(hx + dir * 3, hy + 2, INK), put(hx + dir * 2, hy + 2, hex(0xc86a6a));
    else put(hx + dir * 3, hy + 2, mix(skin, INK, 0.5f));
  }
  // arms and props
  int sx = x + dir, sy = ty + 2;
  auto arm_to = [&](int tx, int ty2) {
    line(sx, sy, tx, ty2, skin);
    line(sx - dir, sy, tx - dir, ty2, sd);
  };
  switch (pose) {
    case ARMS_UP: {
      int ph = (ms / 250) % 2;
      line(x - 3, sy, x - 5, sy - 6 + ph * 2, skin);
      line(x + 3, sy, x + 5, sy - 4 - ph * 2, skin);
    } break;
    case WAVE: {
      int ph = (ms / 180) % 2;
      line(sx, sy, sx + dir * 3, sy - 6, skin);
      put(sx + dir * (3 + ph), sy - 7, skin), put(sx + dir * (3 + ph), sy - 8, skin);
    } break;
    case PUSH: arm_to(x + dir * 6, sy + 1); break;
    case HEAD_DOWN: arm_to(hx + dir * 2, hy + 1); break;
    default:
      switch (prop) {
        case MUG: {
          int up = ((ms / 2200) % 3 == 0) ? 3 : 0;
          arm_to(x + dir * 4, sy + 2 - up);
          rect(x + dir * 5 - 1, sy - up, 3, 3, hex(0xe86a5a));
          if ((ms / 300) % 3 == 0) put(x + dir * 5, sy - up - 2, hex(0xe8e8e8));
        } break;
        case BOWL:
          arm_to(x + dir * 4, sy + 3);
          rect(x + dir * 4 - 2, sy + 3, 5, 2, hex(0xf0f0f0));
          put(x + dir * 4, sy + 2, hex(0xe8b84a));
          break;
        case TUB:
          arm_to(x + dir * 4, sy + 3);
          rect(x + dir * 4 - 2, sy + 1, 4, 4, hex(0xf0e0c8));
          hline(x + dir * 4 - 2, sy + 1, 4, hex(0xe88aa8));
          if ((ms / 900) % 2) line(sx, sy, hx + dir * 3, hy + 2, skin);  // spoon to mouth
          break;
        case BOOK:
          arm_to(x + dir * 4, sy + 1);
          rect(x + dir * 4 - 2, sy - 2, 5, 4, hex(0x4a7ac0));
          vline(x + dir * 4, sy - 2, 4, WHITE);
          break;
        case GUITAR: {
          int strum = (ms / 200) % 2;
          flat_oval(x + dir * 3, sy + 4, 3, 2, hex(0xc8783a));
          line(x + dir * 3, sy + 3, x + dir * 12, sy - 2, hex(0x5a3a26));
          arm_to(x + dir * 3, sy + 3 + strum);
          break;
        }
        case CAN:
          arm_to(x + dir * 5, sy + 2);
          rect(x + dir * 5 - 1, sy + 1, 4, 3, hex(0x5aa0c8));
          put(x + dir * 8, sy, hex(0x5aa0c8));
          break;
        case PHONE:
          line(sx, sy, hx + dir, hy + 1, skin);
          rect(hx + dir * 2, hy - 1, 1, 3, INK);
          break;
        case BROOM: {
          int sw = (ms / 300) % 2 ? 2 : -1;
          line(x + dir * 2, sy, x + dir * (8 + sw), feet - 1, hex(0x9a6a3a));
          hline(x + dir * (8 + sw) - 2, feet - 1, 5, hex(0xd8b04a));
          arm_to(x + dir * 4, sy + 4);
        } break;
        case SPATULA: {
          int st = (ms / 250) % 2;
          arm_to(x + dir * 5, sy + 1 + st);
          line(x + dir * 5, sy + 1 + st, x + dir * 8, sy + 3 + st, hex(0x3a3a3a));
        } break;
        default:
          if (pose == SIT_DESK) arm_to(x + dir * 6, sy + 3 + ((ms / 140) % 2));  // typing
          else line(sx, sy, sx, sy + 6, skin);
          break;
      }
  }
}

// =====================================================================================
// behaviour (live)
// =====================================================================================
inline float pos = 90, tgt = 90;
inline int face = 1;
inline bool arrived = false, gone = false;
inline uint32_t info_until = 0, note_until = 0, wave_until = 0, flash_until = 0, quirk_until = 0, next_quirk = 0;
inline int note_k = 0, water_i = -1, can_x = -1;
inline uint32_t can_until = 0;
inline uint8_t shown_act = 0xFF, quirk = 0;
inline float friend_pos = -1;
inline int pushed = -1;

enum PK : uint8_t { P_NOTE, P_Z, P_STEAM, P_DROP, P_HEART, P_DUST, P_BANG, P_SCRIBBLE, P_TALK, P_RAIN, P_SNOW };
struct Part {
  float x, y, vx, vy;
  uint8_t kind;
  int16_t life;
};
static const int NPART = 48;
inline Part parts[NPART];
inline void emit(float x, float y, float vx, float vy, uint8_t k, int life) {
  for (auto &p : parts)
    if (p.life <= 0) {
      p = {x, y, vx, vy, k, (int16_t) life};
      return;
    }
}

// Where an activity happens.
inline int spot(uint8_t a) {
  switch (a) {
    case R_SLEEP: return bed_x() + 2;
    case R_WAKE: return bed_x() - 18;
    case R_COFFEE: return COUNTER_X0 + 12;
    case R_BREAKFAST: return COUNTER_X1 + 6;
    case R_COOK: return COUNTER_X0 + 30;
    case R_WORK: return chair_x() - 9;
    case R_EAT:
    case R_GUITAR:
    case R_READ:
    case R_ICECREAM:
    case R_LAZY:
    case R_FRIEND: return couch_x() - 5;
    case R_NAP: return couch_x();
    case R_WATER: return PLANT_X[0] - 6;
    case R_PHONE: return 100;
    case R_OUT: return (DOOR_X0 + DOOR_X1) / 2;
    case R_DANCE: return 100;
    case R_REARRANGE: return SLOT_X[1] - 22;
    case R_STARE: return WIN_X + WIN_W / 2;
    case R_CLEAN: return 70;
    default: return 90;
  }
}

inline void begin_act(uint8_t a) {
  shown_act = a;
  arrived = false;
  tgt = spot(a);
  water_i = -1;
  pushed = -1;
  if (gone && a != R_OUT) {
    gone = false;
    pos = (DOOR_X0 + DOOR_X1) / 2;
    flash_until = esphome::millis() + 600;
  }
  if (a == R_FRIEND && friend_pos < 0) friend_pos = (DOOR_X0 + DOOR_X1) / 2;
  if (a != R_FRIEND) friend_pos = -1;
  bg_dirty = true;  // coat, guitar, lamp
}

inline void behave() {
  uint32_t ms = esphome::millis();
  if (cur_act != shown_act) begin_act(cur_act);
  if (gone) return;
  float v = 0.7f;
  if (!arrived) {
    float d = tgt - pos;
    if (fabsf(d) > 0.5f) face = d > 0 ? 1 : -1;
    if (fabsf(d) <= v) {
      pos = tgt;
      arrived = true;
      if (cur_act == R_OUT) {
        gone = true;
        flash_until = ms + 600;
      }
    } else {
      pos += d > 0 ? v : -v;
    }
  }
  if (friend_pos >= 0) {
    float ft = couch_x() + 7;
    if (fabsf(friend_pos - ft) > 0.7f) friend_pos += friend_pos < ft ? 0.7f : -0.7f;
  }
  if (!arrived) return;
  // facing and per-activity flavour
  switch (cur_act) {
    case R_COFFEE:
    case R_COOK: face = -1; break;
    case R_BREAKFAST: face = -1; break;
    case R_WORK: face = 1; break;
    case R_STARE: face = 1; break;
    case R_FRIEND: face = 1; break;
    case R_REARRANGE: face = 1; break;
    default: break;
  }
  if (cur_act == R_WORK && ms > next_quirk) {
    // a frustrated moment now and then (more often on a bad day)
    next_quirk = ms + (uint32_t) irange(9000, 20000);
    if (frand() < (plan.bad ? 0.5f : 0.2f)) quirk = 1, quirk_until = ms + 3500;
    else if (frand() < 0.15f) quirk = 2, quirk_until = ms + 2500;  // stretch
  }
  if (ms > quirk_until) quirk = 0;
  if (cur_act == R_WATER) {
    // go round the plants that need it
    if (water_i < 0) water_i = 0;
    if (water_i < 3 && fabsf(pos - (PLANT_X[water_i] - 6)) < 1) {
      if (can_until == 0) can_until = ms + 1800, can_x = PLANT_X[water_i];
      if (ms > can_until) {
        can_until = 0;
        water_i++;
        if (water_i < 3) tgt = PLANT_X[water_i] - 6, arrived = false;
      }
    }
  }
  if (cur_act == R_PHONE && ms % 6000 < 60) tgt = irange(80, 128), arrived = false;
  if (cur_act == R_CLEAN && ms % 4000 < 60) tgt = irange(64, 140), arrived = false;
  if (cur_act == R_DANCE && ms % 3000 < 60) tgt = irange(86, 120), arrived = false;
  // particles
  if (cur_act == R_SLEEP || cur_act == R_NAP) {
    static uint32_t nz = 0;
    if (ms > nz) nz = ms + 2200, emit(pos + 4, FLOOR - 18, 0.15f, -0.3f, P_Z, 40);
  }
  if ((cur_act == R_GUITAR || cur_act == R_DANCE) && ms % 900 < 50) emit(pos + face * 8, FLOOR - 24, frange(-0.3f, 0.3f), -0.5f, P_NOTE, 36);
  if (cur_act == R_COOK && ms % 400 < 50) emit(COUNTER_X0 + 22 + frange(-2, 2), FLOOR - 31, 0, -0.4f, P_STEAM, 26);
  if (cur_act == R_FRIEND && ms % 1600 < 50) emit(frand() < 0.5f ? pos + 3 : friend_pos - 3, FLOOR - 30, 0, -0.3f, P_TALK, 24);
  if (cur_act == R_REARRANGE && ms % 500 < 50) emit(pos + 10, FLOOR - 2, frange(-0.5f, 0.5f), -0.3f, P_DUST, 20);
  if (cur_act == R_WORK && quirk == 1 && ms % 700 < 50) emit(pos + 14, FLOOR - 30, frange(-0.4f, 0.4f), -0.4f, P_SCRIBBLE, 20);
  if (can_until && ms % 120 < 50) emit(can_x + frange(-2, 2), PLANT_Y[std::min(water_i, 2)] - 12, 0, 0.5f, P_DROP, 14);
}

// =====================================================================================
// input
// =====================================================================================
inline bool on_person(int x, int y) {
  if (gone) return false;
  if (asleep()) return abs(x - (int) pos) < 14 && y > FLOOR - 18 && y < FLOOR + 2;
  return abs(x - (int) pos) < 8 && y > FLOOR - 30 && y < FLOOR + 2;
}

inline void input() {
  Event e = poll();
  if (e == NONE) return;
  uint32_t ms = esphome::millis();
  int x = event_x, y = event_y;
  if (y < CEIL) return;
  if (e == HOLD && on_person(x, y)) {
    info_until = ms + 6000;
    return;
  }
  if (e != TAP) return;
  if (x >= FRIDGE_X0 - 1 && x <= FRIDGE_X1 + 1 && y > FLOOR - 40) {
    if (ms < note_until) note_k = (note_k + 1) % std::max(1, (int) s.notes_n);
    else note_k = 0;
    note_until = ms + 9000;
    return;
  }
  if (on_person(x, y)) {
    if (asleep()) {
      emit(pos + 6, FLOOR - 20, 0, -0.3f, P_BANG, 12);
      return;
    }
    wave_until = ms + 2200;
    if (s.waves < 40) s.waves++, s.bonus = std::min(30.0f, s.bonus + 1.5f);
    emit(pos + face * 6, FLOOR - 32, 0, -0.4f, P_HEART, 26);
    cur_ts = now_ts;
    if (s.waves == 8 && s.hi_day != (uint8_t) (s.day & 255)) s.hi_day = (uint8_t) (s.day & 255), note(N_HI);
    dirty = true;
    return;
  }
  for (int i = 0; i < 3; i++)
    if (abs(x - PLANT_X[i]) < 7 && y > PLANT_Y[i] - 16 && y < PLANT_Y[i] + (i == 2 ? 20 : 3)) {
      bool needed = s.plant[i] < 50;
      s.plant[i] = 100;
      can_x = PLANT_X[i], water_i = i, can_until = ms + 1500;
      bg_dirty = true;
      cur_ts = now_ts;
      if (needed) s.bonus = std::min(30.0f, s.bonus + 4);
      if (needed && s.thanks_day != (uint8_t) (s.day & 255)) s.thanks_day = (uint8_t) (s.day & 255), note(N_THANKS);
      dirty = true;
      return;
    }
  if (x >= WIN_X - 3 && x < WIN_X + WIN_W + 3 && y >= WIN_Y - 3 && y < WIN_Y + WIN_H) {
    bool open = blinds_open();
    s.blinds_user = open ? 2 : 1;
    s.blinds_until = now_ts + 3 * 3600;
    bg_dirty = true;
    dirty = true;
    return;
  }
}

// =====================================================================================
// drawing per frame
// =====================================================================================
inline void draw_weather(uint32_t ms) {
  uint8_t w = weather_now();
  if (w == RAIN)
    for (int k = 0; k < 24; k++) {
      int x = (k * 29 + (int) (ms / 30)) % W, y = ROOF + ((k * 11 + (int) (ms / 20)) % (CEIL - 6 - ROOF));
      put(x, y, hex(0xb8c8e0));
    }
  if (w == SNOW)
    for (int k = 0; k < 18; k++) {
      int x = (k * 37 + (int) (sinf(ms * 0.001f + k) * 3) + 160) % W, y = ROOF + ((k * 13 + (int) (ms / 80)) % (CEIL - 6 - ROOF));
      put(x, y, WHITE);
    }
  if (!blinds_open()) return;
  if (w == RAIN)
    for (int k = 0; k < 14; k++) {
      int x = WIN_X + (k * 7 + (int) (ms / 40)) % WIN_W, y = WIN_Y + 4 + ((k * 13 + (int) (ms / 25)) % (WIN_H - 6));
      put(x, y, hex(0xb8c8e0)), put(x, y + 1, hex(0x8aa0c8));
    }
  if (w == SNOW)
    for (int k = 0; k < 12; k++) {
      int x = WIN_X + (k * 11 + (int) (sinf(ms * 0.001f + k) * 2) + 40) % WIN_W, y = WIN_Y + 4 + ((k * 17 + (int) (ms / 90)) % (WIN_H - 6));
      put(x, y, WHITE);
    }
}

inline void draw_note_big() {
  uint32_t ms = esphome::millis();
  if (ms > note_until) return;
  int x0 = 22, y0 = 72, w = 74, h = 34;
  static const uint32_t NC[] = {0xf6e36a, 0xf6a6c8, 0x9ae0f0, 0xb8f08a};
  rect(x0 + 2, y0 + 2, w, h, hex(0x6a5a4a));
  if (s.notes_n == 0) {
    rect(x0, y0, w, h, hex(NC[0]));
    text_center(x0 + w / 2, y0 + 13, "NO NOTES", hex(0x3a3040));
    return;
  }
  const Note &n = s.notes[note_k % s.notes_n];
  rect(x0, y0, w, h, hex(NC[(n.id + note_k) % 4]));
  disc(x0 + w / 2, y0 + 2, 2, hex(0xd83a3a));
  char buf2[40];
  const char *src = NOTE_TEXT[n.id % NNOTE];
  int o = 0;
  for (int i = 0; src[i] && o < 38; i++) {
    if (src[i] == '%') o += snprintf(buf2 + o, sizeof buf2 - o, "%d", n.arg);
    else buf2[o++] = src[i];
  }
  buf2[o] = 0;
  char *bar = strchr(buf2, '|');
  uint16_t ink = hex(0x2a2a5a);
  if (bar) {
    *bar = 0;
    text_center(x0 + w / 2, y0 + 7, buf2, ink);
    text_center(x0 + w / 2, y0 + 17, bar + 1, ink);
  } else {
    text_center(x0 + w / 2, y0 + 12, buf2, ink);
  }
  // when it was written
  uint32_t age = now_ts > n.ts ? (now_ts - n.ts) : 0;
  char when[16];
  if (age < 3600) snprintf(when, sizeof when, "NEW");
  else if (age < 86400) snprintf(when, sizeof when, "%uH AGO", (unsigned) (age / 3600));
  else snprintf(when, sizeof when, "%uD AGO", (unsigned) (age / 86400));
  text(x0 + 3, y0 + h - 8, when, mix(ink, hex(NC[0]), 0.4f));
  char k[8];
  snprintf(k, sizeof k, "%d/%d", note_k % s.notes_n + 1, s.notes_n);
  text(x0 + w - 3 - text_width(k), y0 + h - 8, k, mix(ink, hex(NC[0]), 0.4f));
}

inline void draw_cloud_over(int x, int y, uint32_t ms) {
  flat_oval(x, y, 6, 2, hex(0x7a8090));
  flat_oval(x - 3, y - 1, 3, 2, hex(0x8a90a0));
  flat_oval(x + 3, y - 2, 3, 2, hex(0x8a90a0));
  for (int k = 0; k < 3; k++) {
    int dy = (int) ((ms / 80 + k * 5) % 9);
    put(x - 4 + k * 4, y + 3 + dy, hex(0x6a9ae0));
  }
}

inline void draw_people(uint32_t ms) {
  if (gone) return;
  uint8_t a = cur_act;
  uint8_t pose = arrived ? STAND : WALK, prop = NO_PROP;
  int eyes = 0, feet = FLOOR;
  bool smile = mood() > 50;
  if (arrived) switch (a) {
      case R_SLEEP: pose = LIE, eyes = 1, feet = FLOOR - 10; break;
      case R_NAP: pose = LIE, eyes = 1, feet = FLOOR - 9; break;
      case R_WAKE: pose = ARMS_UP, eyes = 1; break;
      case R_COFFEE: prop = MUG; break;
      case R_BREAKFAST: prop = BOWL; break;
      case R_COOK: prop = SPATULA; break;
      case R_WORK:
        pose = quirk == 1 ? HEAD_DOWN : quirk == 2 ? ARMS_UP : SIT_DESK, feet = FLOOR - 7;
        smile = smile && quirk != 1;
        break;
      case R_EAT: pose = SIT, prop = BOWL, feet = FLOOR - 7; break;
      case R_GUITAR: pose = SIT, prop = GUITAR, feet = FLOOR - 7, eyes = (ms / 3000) % 2; break;
      case R_READ: pose = SIT, prop = BOOK, feet = FLOOR - 7; break;
      case R_LAZY: pose = SIT, prop = PHONE, feet = FLOOR - 7; break;
      case R_ICECREAM: pose = SIT, prop = TUB, feet = FLOOR - 7, smile = false; break;
      case R_FRIEND: pose = SIT, feet = FLOOR - 7, smile = true, eyes = (ms / 1600) % 3 == 0 ? 2 : 0; break;
      case R_WATER: prop = CAN; break;
      case R_PHONE: prop = PHONE; break;
      case R_DANCE: pose = ARMS_UP, eyes = 2, smile = true; break;
      case R_REARRANGE: pose = PUSH; break;
      case R_CLEAN: prop = BROOM; break;
      default: break;
    }
  if (ms < wave_until && !asleep()) {
    if (pose == SIT || pose == SIT_DESK || pose == HEAD_DOWN) pose = SIT, prop = NO_PROP;
    else pose = WAVE, prop = NO_PROP;
    eyes = 2, smile = true;
  }
  int dir = face;
  if (pose == LIE) dir = a == R_SLEEP ? 1 : -1;
  draw_person((int) pos, feet, dir, pose, prop, me(), eyes, smile);
  if (a == R_SLEEP && arrived) {  // blanket over them
    int bx = bed_x();
    rect(bx - 4, FLOOR - 14, 18, 4, hex(0x6a7ac8));
    hline(bx - 4, FLOOR - 14, 18, hex(0x8a9ae0));
  }
  if (friend_pos >= 0) {
    bool there = fabsf(friend_pos - (couch_x() + 7)) < 1;
    draw_person((int) friend_pos, there ? FLOOR - 7 : FLOOR, -1, there ? SIT : WALK, there ? MUG : NO_PROP, pal(),
                (ms / 1300) % 3 == 0 ? 2 : 0, true);
  }
  // the bad-day cloud follows them in the evening
  if (plan.bad && a != R_SLEEP && local_min(now_ts) >= 17 * 60) draw_cloud_over((int) pos + dir, FLOOR - 36 - (pose == SIT ? -6 : 0), ms);
}

inline void draw_parts() {
  for (auto &p : parts) {
    if (p.life <= 0) continue;
    int x = (int) p.x, y = (int) p.y;
    switch (p.kind) {
      case P_NOTE:
        vline(x + 2, y - 4, 4, INK), put(x, y, INK), put(x + 1, y, INK), put(x + 1, y - 1, INK), put(x + 3, y - 4, INK);
        break;
      case P_Z: text(x, y, "Z", p.life > 20 ? hex(0x6a7ab0) : hex(0x9aa4c8)); break;
      case P_STEAM: put(x, y, hex(0xf0f0f0)), put(x + (p.life / 6) % 2, y - 1, hex(0xd8d8d8)); break;
      case P_DROP: put(x, y, hex(0x5aa0e8)); break;
      case P_HEART:
        put(x - 1, y, hex(0xe8506a)), put(x + 1, y, hex(0xe8506a)), hline(x - 1, y + 1, 3, hex(0xe8506a)), put(x, y + 2, hex(0xe8506a));
        break;
      case P_DUST: disc(x, y, 1, hex(0xd8c8b0)); break;
      case P_BANG: text(x, y, "!", hex(0xd84a3a)); break;
      case P_SCRIBBLE:
        for (int k = 0; k < 4; k++) put(x + (k * 3) % 4 - 1, y + (k * 5) % 3 - 1, INK);
        break;
      case P_TALK:
        rect(x - 3, y - 2, 7, 5, WHITE);
        put(x - 1, y + 3, WHITE);
        put(x - 1, y, INK), put(x + 1, y, INK);
        break;
      default: break;
    }
  }
}
inline void step_parts() {
  for (auto &p : parts) {
    if (p.life <= 0) continue;
    p.x += p.vx, p.y += p.vy;
    if (p.kind == P_Z || p.kind == P_STEAM) p.x += sinf(p.life * 0.25f) * 0.3f;
    p.life--;
  }
}

inline void draw_top() {
  rect(0, 0, W, TOP, hex(0x2a2228));
  char b[24];
  int h12 = hour % 12 == 0 ? 12 : hour % 12;
  snprintf(b, sizeof b, "%s %d:%02d", time_ok ? DAYS[weekday(local_day(now_ts))] : "---", h12, minute);
  text(3, 2, b, hex(0xf0e4d0));
  const char *w = WEATHER_NAMES[weather_now() % 5];
  text(W - 3 - text_width(w), 2, w, hex(0x9ac8e8));
  // the text row: name and what they're doing
  rect(0, TOP, W, ROOF - TOP, hex(0x2a2228));
  uint16_t ink = hex(0xf0e4d0);
  if (esphome::millis() < info_until) {
    snprintf(b, sizeof b, "%s  %s", NAMES[s.name % NNAMES], mood_word());
    text(3, TOP + 2, b, hex(0xf6d55c));
    const char *an = ACT_NAMES[cur_act % NACT];
    text(W - 3 - text_width(an), TOP + 2, an, hex(0xf6d55c));
    return;
  }
  text(3, TOP + 2, NAMES[s.name % NNAMES], ink);
  const char *an = ACT_NAMES[cur_act % NACT];
  if (cur_act == R_WORK && quirk == 1) an = "STUCK";
  text(W - 3 - text_width(an), TOP + 2, an, plan.bad && cur_act == R_ICECREAM ? hex(0x9ab8e8) : hex(0xb8d8a8));
}

// =====================================================================================
inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(0x2008A7E1u);
  Save t;
  if (pref.load(&t) && t.version == VERSION && t.name < NNAMES && t.layout < 6 && t.notes_n <= 6 &&
      std::isfinite(t.plant[0]) && std::isfinite(t.plant[1]) && std::isfinite(t.plant[2]) && std::isfinite(t.bonus)) {
    s = t;
  } else {
    fresh();
  }
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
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
  advance();
  if (!caught_up) {
    if (bg_dirty) build_bg();
    memcpy(buf, bg, W * H * 2);
    draw_top();
    present();
    return;
  }
  if (shown_act == 0xFF) {
    // first frame after boot: already in place
    begin_act(cur_act);
    pos = tgt, arrived = true;
    gone = cur_act == R_OUT;
    if (cur_act == R_FRIEND) friend_pos = couch_x() + 7;
  }
  input();
  behave();
  step_parts();
  static bool was_lamp = false, was_open = false;
  if (lamp_on() != was_lamp || blinds_open() != was_open) was_lamp = lamp_on(), was_open = blinds_open(), bg_dirty = true;
  if (bg_dirty) build_bg();

  memcpy(buf, bg, W * H * 2);
  draw_weather(ms);
  // laptop screen glows while working
  if (cur_act == R_WORK && arrived) {
    int dx = desk_x();
    line(dx + 3, FLOOR - 18, dx + 2, FLOOR - 22, hex(0x9ad0f0));
  }
  if (ms < flash_until) {  // the door swinging
    rect(DOOR_X0 + 1, FLOOR - 37, DOOR_X1 - DOOR_X0 - 1, 37, hex(0x2a2024));
  }
  draw_people(ms);
  draw_parts();
  draw_note_big();
  draw_top();
  present();
  maybe_save();
}

}  // namespace room

#ifdef ROOM_DEBUG
inline void debug_status() {
  using namespace room;
  printf("%s %02d:%02d %s act %s milk %d plants %.0f %.0f %.0f notes %d layout %d mood %.0f %s%s%s\n",
         DAYS[weekday(local_day(now_ts))], hour, minute, WEATHER_NAMES[weather_now()], ACT_NAMES[cur_act], s.milk,
         s.plant[0], s.plant[1], s.plant[2], s.notes_n, s.layout, mood(), plan.bad ? "BAD " : "", plan.great ? "GREAT " : "",
         plan.friend_ ? "FRIEND" : "");
}
#endif
