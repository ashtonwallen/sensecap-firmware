// Village: a tiny harbour village of named neighbours living on real time.
//   They wake, work, eat, wander, chat and sleep by the real clock; the innkeeper lights the lamps
//   at dusk. Saturdays bring a festival on the green. Feuds, a lost cat, newcomers, engagements
//   and weddings happen over days and are kept, with relationships, in flash.
//   Weather is real (from the PC companion, Portland ME); without it the sky is clear.
// Touch: tap a villager for name and activity, tap a house for who is inside,
// swipe up for the village log (swipe left/right for older/newer, down to hide).
#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "pixels.h"
#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"

namespace village {
using namespace px;

static const uint32_t VERSION = 0x56490002;
static const int MAXV = 8;
static const int STREET = 90;  // feet line in front of the doors

enum Role : uint8_t { BAKER, FISHER, SMITH, GARDENER, KID, INNKEEPER, PAINTER, FIDDLER, BEEKEEPER, TAILOR, POTTER, NROLE };
static const char *const NAMES[] = {"BRAM", "MAREN", "OSKAR", "NELL", "TILLY", "HUGO",
                                    "WREN", "IVO",   "PIA",   "ELSA", "RUFUS"};
static const char *const ROLES[] = {"BAKER",     "FISHER",  "SMITH",   "GARDENER", "KID",   "INNKEEPER",
                                    "PAINTER",   "FIDDLER", "BEEKEEPER", "TAILOR", "POTTER"};
enum Bld : uint8_t { HUT, BAKERY, SMITHY, COTTAGE, INN, NBLD };
static const char *const BLD_NAMES[] = {"HUT", "BAKERY", "SMITHY", "COTTAGE", "INN"};
static const int DOOR_X[] = {40, 65, 92, 118, 145};

enum Ev : uint8_t { E_NONE, E_START, E_FESTIVAL, E_FEUD, E_MADEUP, E_ARRIVAL, E_CATLOST, E_CATFOUND, E_ENGAGED,
                    E_WEDDING, E_CATCH, E_BURNT, E_KITE, E_SNOW, E_STORM, E_SNOWMAN, E_LAMPS };
static const char *const FEUD_WHY[] = {"FENCE", "GOAT", "DEBT", "NOISE", "HEDGE", "PIE"};

struct LogE {
  uint32_t ts;
  uint8_t type, a, b, c;
};
struct Save {
  uint32_t version;
  uint8_t n;
  uint8_t role[MAXV], home[MAXV], partner[MAXV];
  int8_t rel[MAXV][MAXV];
  uint8_t feud_a, feud_b, wed_a, wed_b;
  uint32_t feud_until, last_feud, cat_lost_until, last_arrival, founded, wed_day, last_storm, last_snow;
  uint32_t fest_day, kite_day;
  float snow;
  uint8_t snowman, log_n;
  LogE log[8];  // newest at log[0]
};

inline Save s;
inline esphome::ESPPreferenceObject pref;
inline bool dirty = false, urgent = false;
inline uint32_t save_ms = 0;

// ---- time ---------------------------------------------------------------------------
inline uint32_t now_ts = 0;
inline int32_t tz_off = 0;
inline int hour = 12, minute = 0, dow = 4, doy = 170;
inline float hf = 12;  // local hour with fraction
inline bool time_ok = false;
inline uint32_t today = 0;  // local day number
inline float sunrise = 6, sunset = 18;
inline float daylight = 1, dimf = 0, glow = 0;

// ---- weather ------------------------------------------------------------------------
enum Sky : uint8_t { CLEAR, PARTLY, CLOUDY, FOG, RAIN, SNOW, STORM };
static const char *const SKY_NAMES[] = {"CLEAR", "CLOUDS", "OVERCAST", "FOG", "RAIN", "SNOW", "STORM"};
inline uint8_t sky = CLEAR, strength = 1;  // 1 light, 2 moderate, 3 heavy
inline float temp_f = NAN, wind = 0;
inline uint32_t wx_ms = 0;
inline bool has_wx = false;

inline bool wet() { return sky == RAIN || sky == SNOW || sky == STORM; }

// ---- runtime --------------------------------------------------------------------------
enum Kind : uint8_t { K_IN, K_AT, K_FREE, K_FEST, K_LAMPS, K_PLAY };
enum Doing : uint8_t { D_SLEEP, D_HOME, D_INN, D_BAKING, D_SELLING, D_FISHING, D_MENDING, D_FORGING, D_GARDENING,
                       D_WEAVING, D_SWEEPING, D_SERVING, D_PAINTING, D_FIDDLING, D_BEES, D_SEWING, D_POTTING,
                       D_LUNCH, D_DINNER, D_STROLL, D_VISIT, D_CHAT, D_REST, D_WATER, D_SEA, D_FEST, D_DANCE,
                       D_LAMPS, D_PLAY, D_SEARCH, D_CHASE, D_SNOWMAN, D_WALK, D_ARRIVING, D_WEDDING };
static const char *const DOING[] = {
    "ASLEEP",    "AT HOME",  "AT THE INN", "BAKING",    "SELLING BREAD", "FISHING", "MENDING NETS", "FORGING",
    "GARDENING", "WEAVING",  "SWEEPING",   "SERVING",   "PAINTING",      "FIDDLING", "BEEKEEPING",  "SEWING",
    "POTTING",   "LUNCH",    "DINNER",     "STROLLING", "VISITING",      "CHATTING", "RESTING",     "FETCHING WATER",
    "WATCHING THE SEA", "AT THE FESTIVAL", "DANCING", "LIGHTING LAMPS", "PLAYING", "LOOKING FOR SOOT",
    "CHASING SOOT", "BUILDING A SNOWMAN", "WALKING", "ARRIVING", "GETTING MARRIED"};

enum Bub : uint8_t { B_NONE, B_CHAT, B_HEART, B_ANGER, B_ASK, B_NOTE };

struct Plan {
  uint8_t kind;
  int8_t bld;
  int16_t x, y;
  uint8_t doing;
};
struct V {
  float x, y, tx, ty;
  bool inside, placed;
  int8_t bld;
  int8_t face;
  uint8_t doing;
  Plan plan;
  uint32_t free_until, chat_until, chat_cd, bubble_until;
  int8_t chat_with;
  uint8_t bubble;
  bool has_wp;
  float wx, wy;
};
inline V v[MAXV];

struct Cat {
  float x = 100, y = 119, tx = 100, ty = 119;
  int8_t face = 1;
  uint32_t next = 0;
};
inline Cat cat;

static const int LAMP_X[] = {24, 78, 128};
inline bool lamp_lit[3] = {false, false, false};

enum PK : uint8_t { P_SMOKE, P_DARKSMOKE, P_SPARK, P_HEART, P_NOTE, P_CONFETTI };
struct Part {
  float x, y, vx, vy;
  uint8_t kind;
  int16_t life;
  uint16_t col;
};
static const int NPART = 48;
inline Part parts[NPART];

struct Drop {
  float x, y, ph;
};
static const int NDROP = 44;
inline Drop drops[NDROP];

inline uint16_t *bg = nullptr;
inline bool bg_dirty = true;
inline uint32_t bg_key = 0;
inline int sel = -1;  // selected villager, 8 = cat
inline uint32_t sel_until = 0;
inline int sel_bld = -1;
inline uint32_t log_until = 0;
inline int log_idx = 0;
inline uint32_t flash_until = 0, next_flash = 0;
inline uint32_t catch_until = 0, burnt_until = 0;
inline float snowman_prog = 0;
inline int last_min = -1, last_hour = -1;
inline uint32_t last_sec_ms = 0;

inline const uint16_t INK = hex(0x1d1a26);
inline const uint16_t NIGHT = hex(0x0b1030);

inline uint16_t T(uint16_t c) { return dimf > 0.02f ? mix(c, NIGHT, dimf) : c; }
inline uint32_t hash32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352d;
  x ^= x >> 15;
  x *= 0x846ca68b;
  x ^= x >> 16;
  return x;
}
inline float smooth(float a, float b, float x) {
  float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3 - 2 * t);
}

// =====================================================================================
// log
// =====================================================================================
inline void add_log(uint8_t type, uint8_t a = 0, uint8_t b = 0, uint8_t c = 0) {
  for (int i = 7; i > 0; i--) s.log[i] = s.log[i - 1];
  s.log[0] = {now_ts, type, a, b, c};
  if (s.log_n < 8) s.log_n++;
  dirty = urgent = true;
}
inline const char *nm(int i) { return NAMES[s.role[i % MAXV] % NROLE]; }
inline void log_text(const LogE &e, char *out, int n) {
  switch (e.type) {
    case E_START: snprintf(out, n, "VILLAGE FOUNDED"); break;
    case E_FESTIVAL: snprintf(out, n, "FESTIVAL ON THE GREEN"); break;
    case E_FEUD: snprintf(out, n, "%s, %s: %s FEUD", nm(e.a), nm(e.b), FEUD_WHY[e.c % 6]); break;
    case E_MADEUP: snprintf(out, n, "%s + %s MADE UP", nm(e.a), nm(e.b)); break;
    case E_ARRIVAL: snprintf(out, n, "%s THE %s ARRIVED", nm(e.a), ROLES[s.role[e.a % MAXV] % NROLE]); break;
    case E_CATLOST: snprintf(out, n, "SOOT IS MISSING"); break;
    case E_CATFOUND: snprintf(out, n, "%s FOUND SOOT", nm(e.a)); break;
    case E_ENGAGED: snprintf(out, n, "%s + %s ENGAGED", nm(e.a), nm(e.b)); break;
    case E_WEDDING: snprintf(out, n, "%s WED %s", nm(e.a), nm(e.b)); break;
    case E_CATCH: snprintf(out, n, "BIG CATCH FOR %s", nm(e.a)); break;
    case E_BURNT: snprintf(out, n, "%s BURNT THE BREAD", nm(e.a)); break;
    case E_KITE: snprintf(out, n, "KITE STUCK IN THE TREE"); break;
    case E_SNOW: snprintf(out, n, "FIRST SNOW"); break;
    case E_STORM: snprintf(out, n, "STORM OVER THE HARBOUR"); break;
    case E_SNOWMAN: snprintf(out, n, "%s BUILT A SNOWMAN", nm(e.a)); break;
    case E_LAMPS: snprintf(out, n, "%s LIT THE LAMPS", nm(e.a)); break;
    default: out[0] = 0;
  }
}

// =====================================================================================
// setup and persistence
// =====================================================================================
inline int find_role(uint8_t r) {
  for (int i = 0; i < s.n; i++)
    if (s.role[i] == r) return i;
  return -1;
}

inline void fresh() {
  memset(&s, 0, sizeof s);
  s.version = VERSION;
  static const uint8_t R[] = {BAKER, FISHER, SMITH, GARDENER, KID, INNKEEPER};
  static const uint8_t HOME[] = {BAKERY, HUT, SMITHY, COTTAGE, COTTAGE, INN};
  s.n = 6;
  for (int i = 0; i < 6; i++) s.role[i] = R[i], s.home[i] = HOME[i], s.partner[i] = 255;
  for (int i = 0; i < MAXV; i++)
    for (int j = 0; j < MAXV; j++) s.rel[i][j] = i == j ? 0 : (int8_t) irange(10, 40);
  auto pair = [](int a, int b, int r) { s.rel[a][b] = s.rel[b][a] = r; };
  pair(0, 3, 58);  // the baker and the gardener, a slow romance
  pair(1, 5, 45);
  pair(3, 4, 95);  // mother and daughter
  for (int j = 0; j < 6; j++)
    if (j != 4) s.rel[4][j] = std::max<int8_t>(s.rel[4][j], 50);
  s.feud_a = s.feud_b = s.wed_a = s.wed_b = 255;
  s.founded = 0;
}

inline bool valid(const Save &t) {
  if (t.version != VERSION || t.n < 1 || t.n > MAXV || t.log_n > 8 || !std::isfinite(t.snow)) return false;
  for (int i = 0; i < t.n; i++)
    if (t.role[i] >= NROLE || t.home[i] >= NBLD) return false;
  return true;
}

inline void maybe_save() {
  if (!time_ok) return;
  uint32_t ms = esphome::millis();
  if ((dirty && ms - save_ms > 300000) || (urgent && ms - save_ms > 30000)) {
    pref.save(&s);
    save_ms = ms;
    dirty = urgent = false;
  }
}

// =====================================================================================
// weather from the PC: "wx\t<tempF>\t<code>\t<wind mph>[\t<is_day>]"
// =====================================================================================
inline void set_weather(const std::string &data) {
  std::string f[6];
  int n = split(data, f, 6);
  if (n < 4 || f[0] != "wx") return;
  float t = strtof(f[1].c_str(), nullptr);
  int code = atoi(f[2].c_str());
  float w = strtof(f[3].c_str(), nullptr);
  uint8_t old = sky;
  temp_f = t;
  wind = std::isfinite(w) ? w : 0;
  strength = 1;
  if (code <= 1) sky = CLEAR;
  else if (code == 2) sky = PARTLY;
  else if (code == 3) sky = CLOUDY;
  else if (code == 45 || code == 48) sky = FOG;
  else if ((code >= 71 && code <= 77) || code == 85 || code == 86) {
    sky = SNOW;
    strength = (code == 75 || code == 86) ? 3 : (code == 73 ? 2 : 1);
  } else if (code >= 95) {
    sky = STORM;
    strength = 3;
  } else if (code >= 51 && code <= 82) {
    sky = RAIN;
    strength = (code == 65 || code == 82 || code == 67) ? 3 : (code == 63 || code == 81 || code == 55) ? 2 : 1;
  } else {
    sky = CLOUDY;
  }
  has_wx = true;
  wx_ms = esphome::millis();
  if (old != sky) bg_dirty = true;
  if (time_ok && sky == STORM && old != STORM && now_ts - s.last_storm > 12 * 3600) {
    s.last_storm = now_ts;
    add_log(E_STORM);
  }
  if (time_ok && sky == SNOW && old != SNOW) {
    if (now_ts - s.last_snow > 30 * 86400u) add_log(E_SNOW);
    s.last_snow = now_ts;
    dirty = true;
  }
}

// =====================================================================================
// time
// =====================================================================================
inline void update_sun() {
  float daylen = 12.0f + 3.2f * sinf(6.2832f * (doy - 80) / 365.0f);
  float noon = 11.7f + (tz_off == -4 * 3600 ? 1.0f : 0.0f);  // Portland, ME; EDT shifts noon an hour
  sunrise = noon - daylen / 2, sunset = noon + daylen / 2;
  daylight = smooth(sunrise - 0.6f, sunrise + 0.4f, hf) * (1 - smooth(sunset - 0.4f, sunset + 0.6f, hf));
  float d = std::min(fabsf(hf - sunrise), fabsf(hf - sunset));
  glow = std::max(0.0f, 1 - d / 0.9f);
  dimf = (1 - daylight) * 0.62f;
  if (sky == CLOUDY || sky == RAIN || sky == SNOW || sky == FOG) dimf += 0.08f * daylight;
  if (sky == STORM) dimf += 0.18f * daylight;
}

inline void set_time(uint32_t ts, int h, int m, int sec, int day_of_week, int day_of_year) {
  int32_t off = (h * 3600 + m * 60 + sec) - (int32_t) (ts % 86400);
  if (off > 43200) off -= 86400;
  if (off < -43200) off += 86400;
  tz_off = off;
  now_ts = ts;
  hour = h, minute = m, dow = day_of_week, doy = day_of_year;
  hf = h + m / 60.0f + sec / 3600.0f;
  today = (uint32_t) (((int64_t) ts + tz_off) / 86400);
  if (!time_ok) {
    time_ok = true;
    if (s.founded == 0) {
      s.founded = ts;
      add_log(E_START);
    }
  }
  update_sun();
}

// =====================================================================================
// schedules
// =====================================================================================
inline float jitter(int i) { return ((hash32(today * 131 + i * 7919) & 255) / 255.0f - 0.5f) * 0.6f; }
inline bool inn_night(int i) { return (hash32(today * 17 + i) & 3) != 0 || dow == 6 || dow == 7; }
inline bool festival_now() { return dow == 7 && hf >= 14 && hf < 21; }
inline bool wedding_today() { return s.wed_a != 255 && s.wed_day == today; }

static const float WAKE[] = {4.5f, 5.5f, 6.5f, 6.5f, 7.0f, 7.0f, 8.0f, 9.5f, 6.0f, 7.5f, 7.0f};
static const float BED[] = {20.0f, 21.5f, 22.0f, 21.5f, 19.5f, 23.0f, 22.5f, 23.5f, 21.0f, 22.0f, 21.5f};

inline Plan in(int b, uint8_t d) { return {K_IN, (int8_t) b, 0, 0, d}; }
inline Plan at(int x, int y, uint8_t d) { return {K_AT, -1, (int16_t) x, (int16_t) y, d}; }
inline Plan free_plan() { return {K_FREE, -1, 0, 0, D_STROLL}; }

inline Plan plan_for(int i) {
  uint8_t r = s.role[i];
  int home = s.home[i];
  float h = hf, j = jitter(i);
  if (h < WAKE[r] + j || h >= BED[r] + j) return in(home, D_SLEEP);
  bool sun = dow == 1, storm = sky == STORM, w = wet();
  bool dark = daylight < 0.25f;
  // lamps at dusk
  if (r == INNKEEPER && h >= sunset - 0.3f && h < sunset + 1.5f && !(lamp_lit[0] && lamp_lit[1] && lamp_lit[2]))
    return {K_LAMPS, -1, 0, 0, D_LAMPS};
  if (festival_now() && !(storm || (w && strength >= 2))) {
    if (wedding_today() && (i == s.wed_a || i == s.wed_b)) return {K_FEST, -1, 0, 0, D_WEDDING};
    return {K_FEST, -1, 0, 0, r == FIDDLER ? D_FIDDLING : D_DANCE};
  }
  // meals
  if (h >= 12 && h < 13) {
    if (r == SMITH || r == FISHER || r == PAINTER || r == FIDDLER) return in(INN, D_LUNCH);
    if ((r == TAILOR || r == BAKER) && !w) return at(r == BAKER ? 94 : 104, 118, D_LUNCH);
    return in(home, D_LUNCH);
  }
  float dinner = r == KID ? 17.5f : 18.0f;
  if (h >= dinner && h < dinner + 1) return in(r == INNKEEPER ? INN : home, D_DINNER);
  // work
  switch (r) {
    case BAKER:
      if (h < 7.5f) return in(BAKERY, D_BAKING);
      if (h < (sun ? 9.0f : 12.0f)) return at(64, 97, D_SELLING);
      break;
    case FISHER:
      if (sun) break;
      if (h >= 6 && h < 11) return storm ? in(HUT, D_MENDING) : at(8, 87, D_FISHING);
      if (h >= 13 && h < 15) return w ? in(HUT, D_MENDING) : at(48, 94, D_MENDING);
      break;
    case SMITH:
      if (!sun && ((h >= 8 && h < 12) || (h >= 13 && h < 17))) return at(112, 97, D_FORGING);
      break;
    case GARDENER:
      if (!sun && ((h >= 8 && h < 11.5f) || (h >= 13.5f && h < 15.5f)))
        return w ? in(COTTAGE, D_WEAVING) : at(24, 134, D_GARDENING);
      break;
    case INNKEEPER:
      if (h >= 8 && h < 9 && !w) return at(150, 96, D_SWEEPING);
      if (h >= 9 && h < 12) return in(INN, D_SERVING);
      if (h >= 16) return in(INN, D_SERVING);
      break;
    case PAINTER:
      if ((h >= 9 && h < 12) || (h >= 13 && h < 17)) return w ? in(home, D_HOME) : at(64, 142, D_PAINTING);
      break;
    case FIDDLER:
      if (h >= 15 && h < 18 && !w) return at(132, 128, D_FIDDLING);
      if (h >= 19) return in(INN, D_FIDDLING);
      break;
    case BEEKEEPER:
      if (!w && ((h >= 7 && h < 11) || (h >= 14 && h < 16))) return at(146, 146, D_BEES);
      break;
    case TAILOR:
      if (!sun && ((h >= 9 && h < 12) || (h >= 13 && h < 17))) return w ? in(home, D_SEWING) : at(100, 118, D_SEWING);
      break;
    case POTTER:
      if (!sun && ((h >= 8 && h < 12) || (h >= 13 && h < 16))) return w ? in(home, D_POTTING) : at(30, 112, D_POTTING);
      break;
    case KID:
      if (storm || (w && sky != SNOW) || dark) return in(home, D_HOME);
      return {K_PLAY, -1, 0, 0, D_PLAY};
  }
  // evening and free time
  if (h >= 19 && (r == FISHER || r == SMITH || r == FIDDLER) && inn_night(i)) return in(INN, D_INN);
  if (dark || storm || (w && strength >= 2)) return in(home, D_HOME);
  return free_plan();
}

// =====================================================================================
// movement
// =====================================================================================
inline bool on_pier(float x, float y) { return x < 30 && y < 92; }
inline void walk_to(V &p, float x, float y) {
  p.tx = x, p.ty = y;
  p.has_wp = on_pier(x, y) != on_pier(p.x, p.y);
  if (p.has_wp) p.wx = 31, p.wy = 91;
}
inline bool step_toward(float &x, float &y, float tx, float ty, float sp, int8_t &face) {
  float dx = tx - x, dy = ty - y, d = sqrtf(dx * dx + dy * dy);
  if (d <= sp) {
    x = tx, y = ty;
    return true;
  }
  x += dx / d * sp, y += dy / d * sp;
  if (fabsf(dx) > 0.3f) face = dx > 0 ? 1 : -1;
  return false;
}
inline bool arrived(const V &p) { return !p.has_wp && fabsf(p.x - p.tx) < 0.5f && fabsf(p.y - p.ty) < 0.5f; }

inline void green_spot(float &x, float &y) {
  x = frange(40, 140);
  y = frange(104, 150);
  if (x > 132 && y < 126) x -= 20;  // not under the tree trunk
}

inline void ring_pos(int i, float &x, float &y) {
  int k = 0, cnt = 0;
  for (int j = 0; j < s.n; j++) {
    if (j == i) k = cnt;
    cnt++;
  }
  float a = (k + esphome::millis() / 20000) / (float) std::max(1, cnt) * 6.2832f;  // a circle dance, one step every 20 s
  x = 80 + cosf(a) * 22;
  y = 128 + sinf(a) * 9;
}

inline void bubble(int i, uint8_t b, uint32_t dur) {
  v[i].bubble = b;
  v[i].bubble_until = esphome::millis() + dur;
}

inline bool feuding(int a, int b) {
  return s.feud_a != 255 && ((s.feud_a == a && s.feud_b == b) || (s.feud_a == b && s.feud_b == a));
}
inline bool chatty(const V &p) {
  return !p.inside && arrived(p) &&
         (p.plan.kind == K_FREE || p.plan.kind == K_PLAY || (p.plan.kind == K_AT && p.plan.doing == D_LUNCH));
}

inline void place(int i) {
  V &p = v[i];
  p.plan = plan_for(i);
  p.placed = true;
  p.has_wp = false;
  p.chat_with = -1;
  p.doing = p.plan.doing;
  if (p.plan.kind == K_IN) {
    p.inside = true, p.bld = p.plan.bld;
    p.x = p.tx = DOOR_X[p.bld], p.y = p.ty = STREET;
  } else {
    p.inside = false, p.bld = -1;
    if (p.plan.kind == K_AT) p.x = p.plan.x, p.y = p.plan.y;
    else green_spot(p.x, p.y);
    p.tx = p.x, p.ty = p.y;
  }
  p.face = (hash32(i) & 1) ? 1 : -1;
}

// Called about once a second per villager: follow the plan.
inline void think(int i) {
  V &p = v[i];
  uint32_t ms = esphome::millis();
  Plan pl = plan_for(i);
  bool changed = pl.kind != p.plan.kind || pl.bld != p.plan.bld || pl.x != p.plan.x || pl.y != p.plan.y ||
                 pl.doing != p.plan.doing;
  if (changed) p.free_until = 0, p.chat_with = -1;
  p.plan = pl;
  if (p.doing == D_ARRIVING && !arrived(p)) return;
  // leave the house if the plan is outdoors
  if (p.inside && pl.kind != K_IN) {
    p.inside = false;
    p.x = DOOR_X[p.bld], p.y = STREET;
    p.tx = p.x, p.ty = p.y;
    p.bld = -1;
  }
  if (pl.kind == K_IN) {
    if (p.inside && p.bld == pl.bld) {
      p.doing = pl.doing;
      return;
    }
    if (p.inside) {  // inside the wrong building: step out first
      p.inside = false;
      p.x = DOOR_X[p.bld], p.y = STREET;
      p.bld = -1;
    }
    p.doing = pl.doing == D_SLEEP ? D_WALK : pl.doing;
    if (p.tx != DOOR_X[pl.bld] || p.ty != STREET) walk_to(p, DOOR_X[pl.bld], STREET);
    return;
  }
  if (pl.kind == K_AT) {
    if (p.tx != pl.x || p.ty != pl.y) walk_to(p, pl.x, pl.y);
    p.doing = arrived(p) ? pl.doing : D_WALK;
    if (pl.doing == D_FORGING || pl.doing == D_FISHING) {
      if (arrived(p)) p.face = -1;
    }
    return;
  }
  if (pl.kind == K_FEST) {
    float x, y;
    if (pl.doing == D_WEDDING) {
      x = i == s.wed_a ? 76 : 84;
      y = 124;
    } else if (pl.doing == D_FIDDLING) {
      x = 80, y = 132;
    } else {
      ring_pos(i, x, y);
    }
    walk_to(p, x, y);
    p.doing = pl.doing;
    return;
  }
  if (pl.kind == K_LAMPS) {
    int k = -1;
    for (int l = 0; l < 3; l++)
      if (!lamp_lit[l]) {
        k = l;
        break;
      }
    if (k < 0) return;
    float lx = LAMP_X[k] + 3, ly = 99;
    if (p.tx != lx || p.ty != ly) walk_to(p, lx, ly);
    p.doing = D_LAMPS;
    if (arrived(p)) {
      lamp_lit[k] = true;
      bg_dirty = true;
    }
    return;
  }
  if (pl.kind == K_PLAY) {
    bool lost = s.cat_lost_until != 0;
    if (s.snow > 0.5f && !s.snowman) {
      if (p.tx != 58 || p.ty != 138) walk_to(p, 58, 138);
      p.doing = arrived(p) ? D_SNOWMAN : D_WALK;
      if (arrived(p)) {
        snowman_prog += 1.0f / 240;  // about four minutes of rolling
        if (snowman_prog >= 1) {
          s.snowman = 1;
          snowman_prog = 0;
          add_log(E_SNOWMAN, i);
          bg_dirty = true;
        }
      }
      return;
    }
    if (ms > p.free_until && arrived(p)) {
      p.free_until = ms + irange(5000, 15000);
      float x, y;
      if (!lost && frand() < 0.35f) {
        x = cat.x + frange(-6, 6), y = cat.y + 2;
        p.doing = D_CHASE;
      } else {
        green_spot(x, y);
        p.doing = lost ? D_SEARCH : D_PLAY;
      }
      walk_to(p, x, y);
      if (lost) bubble(i, B_ASK, 2500);
    }
    return;
  }
  // free time
  if (p.chat_with >= 0) {
    if (ms < p.chat_until) return;
    p.chat_with = -1;
    p.free_until = 0;
  }
  if (ms > p.free_until && arrived(p)) {
    p.free_until = ms + irange(30000, 90000);
    float r = frand();
    if (r < 0.3f) {
      float x, y;
      green_spot(x, y);
      walk_to(p, x, y);
      p.doing = D_STROLL;
    } else if (r < 0.55f) {
      int best = -1, bv = -128;
      for (int j = 0; j < s.n; j++)
        if (j != i && !v[j].inside && !feuding(i, j) && s.rel[i][j] > bv) bv = s.rel[i][j], best = j;
      if (best >= 0) {
        walk_to(p, v[best].x + (v[best].x > 80 ? -7 : 7), v[best].y);
        p.doing = D_VISIT;
        p.free_until = ms + 25000;
      }
    } else if (r < 0.7f) {
      walk_to(p, frange(95, 106), 118);
      p.doing = D_REST;
    } else if (r < 0.8f) {
      walk_to(p, 52, 120);
      p.doing = D_WATER;
    } else if (r < 0.9f) {
      walk_to(p, frange(10, 22), 87);
      p.doing = D_SEA;
    } else {
      walk_to(p, frange(134, 140), frange(136, 142));
      p.doing = D_REST;
    }
  }
}

inline void meet() {
  uint32_t ms = esphome::millis();
  for (int a = 0; a < s.n; a++) {
    V &A = v[a];
    if (A.inside || A.chat_with >= 0 || ms < A.chat_cd) continue;
    for (int b = a + 1; b < s.n; b++) {
      V &B = v[b];
      if (B.inside || B.chat_with >= 0 || ms < B.chat_cd) continue;
      if (fabsf(A.x - B.x) > 11 || fabsf(A.y - B.y) > 6) continue;
      if (feuding(a, b)) {
        bubble(a, B_ANGER, 2500), bubble(b, B_ANGER, 2500);
        A.chat_cd = B.chat_cd = ms + 30000;
        A.face = B.x > A.x ? 1 : -1, B.face = -A.face;
        float x, y;
        green_spot(x, y);
        if (A.plan.kind == K_FREE) walk_to(A, x, y), A.free_until = ms + 30000;
        continue;
      }
      if (!chatty(A) || !chatty(B)) continue;
      uint32_t d = irange(7000, 14000);
      A.chat_with = b, B.chat_with = a;
      A.chat_until = B.chat_until = ms + d;
      A.chat_cd = B.chat_cd = ms + d + 60000;
      A.face = B.x > A.x ? 1 : -1, B.face = -A.face;
      A.doing = B.doing = D_CHAT;
      bool love = s.rel[a][b] > 70 && s.role[a] != KID && s.role[b] != KID;
      bubble(a, love ? B_HEART : B_CHAT, d / 2), bubble(b, love ? B_HEART : B_CHAT, d / 2);
      s.rel[a][b] = (int8_t) std::min(100, s.rel[a][b] + 2);
      s.rel[b][a] = (int8_t) std::min(100, s.rel[b][a] + 2);
      dirty = true;
      break;
    }
  }
}

inline void move_all() {
  for (int i = 0; i < s.n; i++) {
    V &p = v[i];
    if (p.inside || !p.placed) continue;
    if (p.chat_with >= 0 && esphome::millis() < p.chat_until) continue;
    float sp = s.role[i] == KID ? 0.7f : 0.45f;
    if (wet()) sp *= 1.3f;
    if (p.has_wp) {
      if (step_toward(p.x, p.y, p.wx, p.wy, sp, p.face)) p.has_wp = false;
    } else if (!arrived(p)) {
      step_toward(p.x, p.y, p.tx, p.ty, sp, p.face);
    }
    if (arrived(p) && p.plan.kind == K_IN && fabsf(p.x - DOOR_X[p.plan.bld]) < 0.6f && fabsf(p.y - STREET) < 0.6f) {
      p.inside = true;
      p.bld = p.plan.bld;
      p.doing = p.plan.doing;
      bg_dirty = true;
    }
  }
  // cat
  if (s.cat_lost_until == 0) {
    uint32_t ms = esphome::millis();
    if (ms > cat.next) {
      cat.next = ms + irange(15000, 60000);
      static const int16_t SX[] = {100, 52, 100, 32, 140, 24, 80}, SY[] = {116, 121, 97, 91, 140, 142, 128};
      int k = irange(0, 6);
      int fi = find_role(FISHER);
      if (fi >= 0 && v[fi].doing == D_FISHING && frand() < 0.3f) cat.tx = v[fi].x + 6, cat.ty = 88;
      else if (temp_f < 30 && frand() < 0.5f) cat.tx = 104, cat.ty = 97;  // warm by the forge
      else cat.tx = SX[k] + frange(-4, 4), cat.ty = SY[k];
    }
    step_toward(cat.x, cat.y, cat.tx, cat.ty, 0.5f, cat.face);
  }
}

// =====================================================================================
// events
// =====================================================================================
inline int random_adult(int not1 = -1, int not2 = -1) {
  for (int tries = 0; tries < 20; tries++) {
    int i = irange(0, s.n - 1);
    if (s.role[i] != KID && i != not1 && i != not2) return i;
  }
  return -1;
}

inline void every_minute() {
  if (!time_ok) return;
  // feud ends
  if (s.feud_a != 255 && now_ts > s.feud_until) {
    s.rel[s.feud_a][s.feud_b] = s.rel[s.feud_b][s.feud_a] = 25;
    add_log(E_MADEUP, s.feud_a, s.feud_b);
    int a = s.feud_a, b = s.feud_b;
    s.feud_a = s.feud_b = 255;
    if (!v[a].inside) bubble(a, B_HEART, 4000);
    if (!v[b].inside) bubble(b, B_HEART, 4000);
  }
  // the cat comes back
  if (s.cat_lost_until && now_ts > s.cat_lost_until) {
    int f = -1;
    for (int t = 0; t < 12 && f < 0; t++) {
      int i = irange(0, s.n - 1);
      if (!v[i].inside) f = i;
    }
    if (f < 0) f = irange(0, s.n - 1);
    s.cat_lost_until = 0;
    add_log(E_CATFOUND, f);
    cat.x = v[f].inside ? DOOR_X[v[f].bld] : v[f].x + 5;
    cat.y = v[f].inside ? STREET + 2 : v[f].y;
    cat.tx = cat.x, cat.ty = cat.y;
    if (!v[f].inside) bubble(f, B_HEART, 4000);
  }
  // wedding (on its Saturday, or as soon as possible if that day was missed)
  if (s.wed_a != 255 && (today > s.wed_day || (today == s.wed_day && hf >= 14))) {
    int a = s.wed_a, b = s.wed_b;
    if (s.partner[a] == 255 && s.partner[b] == 255) {
      s.partner[a] = b, s.partner[b] = a;
      // the one at the inn (or the second) moves in with the other
      if (s.home[b] == INN || s.home[a] != INN) s.home[b] = s.home[a];
      else s.home[a] = s.home[b];
      if (s.role[a] == GARDENER || s.role[b] == GARDENER) {  // keep the kid with her mother
        int k = find_role(KID), g = find_role(GARDENER);
        if (k >= 0 && g >= 0) s.home[k] = s.home[g];
      }
      add_log(E_WEDDING, a, b);
      for (int i = 0; i < 18; i++)
        parts[i] = {80 + frange(-10, 10), 112 + frange(-4, 4), frange(-0.6f, 0.6f), frange(-1.2f, -0.3f), P_CONFETTI,
                    (int16_t) irange(30, 60), (uint16_t) (hash32(i * 7 + 1) | 0x8410)};
    }
    if (today > s.wed_day) s.wed_a = s.wed_b = 255;
  }
  if (s.wed_a != 255 && today == s.wed_day && hf >= 21) s.wed_a = s.wed_b = 255;
  // festival
  if (dow == 7 && hf >= 14 && hf < 21 && s.fest_day != today) {
    s.fest_day = today;
    if (!wedding_today() && s.log[0].type != E_WEDDING) add_log(E_FESTIVAL);
    bg_dirty = true;
  }
  // snow on the ground
  float old = s.snow;
  if (sky == SNOW) s.snow = std::min(1.0f, s.snow + 0.004f * strength);
  else if (has_wx && temp_f > 34) s.snow = std::max(0.0f, s.snow - (sky == RAIN ? 0.01f : 0.004f));
  else if (!has_wx) s.snow = std::max(0.0f, s.snow - 0.002f);
  if (s.snow < 0.2f && s.snowman) s.snowman = 0, bg_dirty = true;
  if ((int) (old * 10) != (int) (s.snow * 10)) bg_dirty = true, dirty = true;
  // lamps: lit by the innkeeper at dusk, out at dawn
  bool any = lamp_lit[0] || lamp_lit[1] || lamp_lit[2];
  if (any && hf > sunrise - 0.2f && hf < sunset - 1) {
    lamp_lit[0] = lamp_lit[1] = lamp_lit[2] = false;
    bg_dirty = true;
  }
  if (hf >= sunset + 1.5f || hf < sunrise - 0.2f) {
    if (!(lamp_lit[0] && lamp_lit[1] && lamp_lit[2])) bg_dirty = true;
    lamp_lit[0] = lamp_lit[1] = lamp_lit[2] = true;
  }
  if (!has_wx || esphome::millis() - wx_ms > 3 * 3600 * 1000u) {
    if (sky != CLEAR) bg_dirty = true;
    sky = CLEAR, has_wx = false;
  }
  bg_dirty = true;  // the sky moves on the minute
}

inline void every_hour() {
  if (!time_ok || hf < 8 || hf >= 20) return;
  // engagement
  if (s.wed_a == 255) {
    for (int a = 0; a < s.n; a++)
      for (int b = a + 1; b < s.n; b++) {
        if (s.role[a] == KID || s.role[b] == KID || s.partner[a] != 255 || s.partner[b] != 255) continue;
        if (feuding(a, b) || s.rel[a][b] < 85 || s.rel[b][a] < 85) continue;
        int days = (7 - dow + 7) % 7;  // until Saturday (dow 7)
        if (days == 0 && hf >= 13) days = 7;
        if (days < 2) days += 7;
        s.wed_a = a, s.wed_b = b, s.wed_day = today + days;
        add_log(E_ENGAGED, a, b);
        return;
      }
  }
  float r = frand();
  if (s.feud_a == 255 && now_ts - s.last_feud > 2 * 86400 && (r -= 0.05f) < 0) {
    int a = random_adult(), b = a < 0 ? -1 : random_adult(a, s.partner[a] == 255 ? -1 : s.partner[a]);
    if (a >= 0 && b >= 0 && s.partner[a] != b) {
      s.feud_a = a, s.feud_b = b;
      s.feud_until = now_ts + irange(2 * 86400, 4 * 86400);
      s.last_feud = now_ts;
      s.rel[a][b] = s.rel[b][a] = -60;
      add_log(E_FEUD, a, b, irange(0, 5));
      bubble(a, B_ANGER, 4000), bubble(b, B_ANGER, 4000);
    }
    return;
  }
  if (s.cat_lost_until == 0 && (r -= 0.02f) < 0) {
    s.cat_lost_until = now_ts + irange(6 * 3600, 20 * 3600);
    add_log(E_CATLOST);
    return;
  }
  if (s.n < MAXV && now_ts - s.founded > 2 * 86400 && now_ts - s.last_arrival > 3 * 86400 && (r -= 0.015f) < 0) {
    uint8_t pool[NROLE];
    int np = 0;
    for (uint8_t ro = PAINTER; ro < NROLE; ro++)
      if (find_role(ro) < 0) pool[np++] = ro;
    if (np) {
      int i = s.n++;
      s.role[i] = pool[irange(0, np - 1)];
      s.home[i] = INN;
      s.partner[i] = 255;
      for (int j = 0; j < MAXV; j++) s.rel[i][j] = s.rel[j][i] = (int8_t) irange(5, 25);
      s.rel[i][i] = 0;
      s.last_arrival = now_ts;
      add_log(E_ARRIVAL, i);
      V &p = v[i];
      memset(&p, 0, sizeof p);
      p.placed = true, p.inside = false, p.bld = -1, p.chat_with = -1;
      p.x = 168, p.y = 94;
      p.plan = free_plan();
      walk_to(p, DOOR_X[INN], STREET + 4);
      p.doing = D_ARRIVING;
    }
    return;
  }
  if ((r -= 0.12f) < 0) {
    int f = find_role(FISHER), b = find_role(BAKER), k = find_role(KID);
    int pick = irange(0, 2);
    if (pick == 0 && f >= 0 && v[f].doing == D_FISHING) {
      catch_until = esphome::millis() + 90000;
      add_log(E_CATCH, f);
    } else if (pick == 1 && b >= 0 && v[b].inside && v[b].doing == D_BAKING) {
      burnt_until = esphome::millis() + 600000;
      add_log(E_BURNT, b);
    } else if (pick == 2 && k >= 0 && v[k].plan.kind == K_PLAY && s.kite_day != today && !wet()) {
      s.kite_day = today;
      add_log(E_KITE, k);
      bg_dirty = true;
    }
  }
}

// =====================================================================================
// drawing: background
// =====================================================================================
inline void flat_oval(int cx, int cy, int rx, int ry, uint16_t c) {
  float frx = rx + 0.5f, fry = ry + 0.5f;
  for (int j = -ry; j <= ry; j++)
    for (int i = -rx; i <= rx; i++) {
      float a = i / frx, b = j / fry;
      if (a * a + b * b <= 1.0f) put(cx + i, cy + j, c);
    }
}
inline void roof(int x0, int x1, int base, int peak, uint16_t c, uint16_t edge, bool snow) {
  int mid = (x0 + x1) / 2, half = (x1 - x0) / 2 + 2;
  for (int y = peak; y <= base; y++) {
    int w = (int) ((y - peak) / (float) std::max(1, base - peak) * half);
    for (int x = mid - w; x <= mid + w; x++) {
      bool rim = x == mid - w || x == mid + w || y == base;
      uint16_t col = rim ? edge : ((y - peak) % 3 == 0 ? mix(c, edge, 0.35f) : c);
      if (snow && (y - peak) < 2 + (int) (s.snow * 3)) col = (x + y) % 5 ? hex(0xf4f8ff) : hex(0xd8e2f0);
      put(x, y, col);
    }
  }
}
inline void window_at(int x, int y, int w, int h, bool lit) {
  rect(x - 1, y - 1, w + 2, h + 2, hex(0x4a3526));
  rect(x, y, w, h, lit ? hex(0xffd27a) : hex(0x3a4a66));
  if (!lit) put(x, y, hex(0x8aa0c0));
  vline(x + w / 2, y, h, hex(0x4a3526));
}


inline uint16_t sky_color(float t) {
  // t: 0 at the top, 1 at the horizon
  uint16_t top = mix(hex(0x0a0f2c), hex(0x5aa6e6), daylight), bot = mix(hex(0x1c2450), hex(0xbfe3f7), daylight);
  bot = mix(bot, hex(0xff9a5a), glow * 0.75f);
  top = mix(top, hex(0x6a4a8a), glow * 0.4f);
  float grey = (sky == CLOUDY || sky == RAIN || sky == FOG) ? 0.7f : sky == SNOW ? 0.75f : sky == STORM ? 0.85f
               : sky == PARTLY ? 0.15f : 0.0f;
  if (grey > 0) {
    uint16_t g = mix(hex(0x262a36), sky == STORM ? hex(0x6a7080) : hex(0xa8b0bc), daylight);
    top = mix(top, g, grey);
    bot = mix(bot, mix(g, hex(0xffffff), 0.2f * daylight), grey);
  }
  return mix(top, bot, t);
}

inline bool window_lit(int b) {
  if (daylight > 0.55f && sky != STORM) return false;
  for (int i = 0; i < s.n; i++)
    if (v[i].inside && v[i].bld == b && v[i].doing != D_SLEEP) return true;
  return false;
}
inline bool forge_on() {
  int i = find_role(SMITH);
  return i >= 0 && v[i].plan.doing == D_FORGING;
}
inline uint32_t scene_key() {
  uint32_t k = 0;
  for (int b = 0; b < NBLD; b++) k |= (uint32_t) window_lit(b) << b;
  for (int l = 0; l < 3; l++) k |= (uint32_t) lamp_lit[l] << (5 + l);
  k |= (uint32_t) forge_on() << 8;
  k |= (uint32_t) festival_now() << 9;
  k |= (uint32_t) (festival_now() && wedding_today()) << 10;
  k |= (uint32_t) s.snowman << 11;
  k |= (uint32_t) (find_role(BEEKEEPER) >= 0) << 12;
  k |= (uint32_t) (s.kite_day == today) << 13;
  return k;
}

inline void build_bg() {
  uint16_t *keep = buf;
  buf = bg;
  float snow = s.snow;
  uint16_t white = hex(0xf2f6ff);
  auto snowy = [&](uint16_t c, float k) { return snow > 0.02f ? mix(c, white, snow * k) : c; };
  // sky
  for (int y = 0; y < 100; y++) hline(0, y, W, sky_color(std::min(1.0f, y / 64.0f)));
  bool clearish = sky == CLEAR || sky == PARTLY;
  if (daylight < 0.35f && clearish)
    for (int k = 0; k < 40; k++) {
      uint32_t h = hash32(k * 977 + 3);
      int x = h % W, y = (h >> 8) % 46;
      put(x, y, (h >> 20) & 1 ? hex(0xffffff) : hex(0x9aa4d0));
    }
  if (clearish) {
    if (daylight > 0.05f) {
      float t = std::clamp((hf - sunrise) / (sunset - sunrise), 0.0f, 1.0f);
      int sx = 20 + (int) (t * 120), sy = 52 - (int) (sinf(t * 3.14159f) * 40);
      disc(sx, sy, 5, mix(hex(0xffb060), hex(0xfff3b0), daylight));
      disc(sx, sy, 3, mix(hex(0xff9040), hex(0xffe066), daylight));
    } else {
      float nl = 24 - (sunset - sunrise);
      float t = std::clamp(fmodf(hf - sunset + 24, 24) / nl, 0.0f, 1.0f);
      int mx = 20 + (int) (t * 120), my = 50 - (int) (sinf(t * 3.14159f) * 36);
      disc(mx, my, 4, hex(0xf4f0d0));
      disc(mx + 2, my - 1, 3, sky_color(my / 64.0f));
    }
  }
  // far hills
  for (int x = 28; x < W; x++) {
    int top = 46 + (int) (4 * sinf(x * 0.05f) + 2 * sinf(x * 0.13f));
    for (int y = top; y < 72; y++) put(x, y, snowy(hex(0x7a9a8a), 0.7f));
    int top2 = 56 + (int) (3 * sinf(x * 0.08f + 2));
    for (int y = top2; y < 90; y++) put(x, y, snowy(y < top2 + 2 ? hex(0x6f9f5a) : hex(0x5f8a4f), 0.8f));
    if (hash32(x * 31) % 5 == 0) {
      vline(x, top2 - 3, 3, snowy(hex(0x3f6a3f), 0.5f));
      put(x - 1, top2 - 2, snowy(hex(0x3f6a3f), 0.5f));
    }
  }
  // sea, beach and pier
  for (int y = 48; y < 100; y++)
    for (int x = 0; x < 30 - (y > 90 ? (y - 90) / 2 : 0); x++) {
      uint16_t c = mix(hex(0x5a8aa8), hex(0x2a5070), (y - 48) / 52.0f);
      if (sky == STORM || sky == RAIN) c = mix(c, hex(0x4a5a66), 0.4f);
      if (y > 93) c = snowy(hex(0xd8c49a), 0.9f);
      if (y <= 93 && (hash32(x * 7 + y * 131) & 31) == 0) c = mix(c, hex(0xffffff), 0.35f);
      put(x, y, c);
    }
  rect(0, 85, 33, 3, snowy(hex(0x8a6a4a), 0.8f));
  for (int x = 0; x < 33; x += 4) put(x, 86, hex(0x6a4a32));
  for (int x = 3; x < 33; x += 10) vline(x, 88, 8, hex(0x4a3526));
  // street and green
  for (int y = 88; y < H; y++)
    for (int x = 0; x < W; x++) {
      if (y < 100 && x < 30 - (y > 90 ? (y - 90) / 2 : 0)) continue;
      uint16_t c;
      if (y < 100) {
        c = ((x + (y / 3) * 2) % 6 == 0 || y % 3 == 0) ? hex(0x857a6c) : hex(0x9a8f80);
        if (wet()) c = mix(c, hex(0x4a4a5a), 0.25f);
        c = snowy(c, 0.75f);
      } else {
        c = mix(hex(0x74b356), hex(0x5a9a42), (y - 100) / 60.0f);
        uint32_t h = hash32(x * 151 + y * 7);
        if ((h & 15) == 0) c = hex(0x8ac466);
        if ((h & 31) == 1) c = hex(0x4a8a3a);
        c = snowy(c, 0.95f);
      }
      put(x, y, c);
    }
  // path and square
  for (int y = 100; y < 120; y++) hline(72, y, 16, snowy(hex(0xb08a5a), 0.8f));
  flat_oval(80, 128, 28, 10, snowy(hex(0xc4a070), 0.8f));
  // garden
  rect(8, 128, 32, 14, hex(0x6a4a32));
  for (int y = 130; y < 142; y += 3) {
    hline(9, y, 30, hex(0x5a3a24));
    if (doy > 110 && doy < 290)
      for (int x = 10; x < 39; x += 3)
        put(x, y - 1, hex(0x5fbf5a)), put(x, y - 2, (x * y) % 7 ? hex(0x4f9a46) : hex(0xe8506a));
  }
  if (snow > 0.3f) rect(8, 128, 32, 14, mix(hex(0x6a4a32), white, snow));
  // well
  rect(46, 112, 13, 8, hex(0x8a8a90));
  for (int x = 46; x < 59; x += 3) put(x, 114, hex(0x6a6a70)), put(x + 1, 117, hex(0x6a6a70));
  vline(47, 102, 10, hex(0x5a3d2e)), vline(57, 102, 10, hex(0x5a3d2e));
  for (int y = 0; y < 4; y++) hline(52 - 2 * y - 1, 99 + y, 3 + 4 * y, snowy(hex(0x9a4a3a), y < 2 ? 1.0f : 0.4f));
  hline(48, 105, 9, hex(0x5a3d2e));
  // bench
  hline(93, 115, 14, hex(0x8a5a3a));
  hline(93, 112, 14, hex(0x6a4a32));
  vline(94, 116, 3, hex(0x5a3d2e)), vline(105, 116, 3, hex(0x5a3d2e));
  // tree
  rect(144, 112, 5, 24, hex(0x6a4a32));
  put(143, 135, hex(0x6a4a32)), put(149, 135, hex(0x6a4a32));
  bool bare = doy > 315 || doy < 100;
  if (!bare) {
    uint16_t leaf = doy > 260 ? hex(0xd9822b) : hex(0x3f8a3a), leaf2 = doy > 260 ? hex(0xe8a040) : hex(0x5aa84a);
    flat_oval(146, 104, 13, 11, leaf);
    flat_oval(140, 100, 7, 6, leaf2);
    flat_oval(152, 108, 6, 5, leaf2);
  } else {
    uint16_t br = hex(0x5a3d2e);
    line(146, 112, 136, 96, br), line(146, 112, 156, 98, br), line(146, 112, 146, 92, br);
    line(140, 103, 134, 100, br), line(152, 104, 158, 101, br);
    if (snow > 0.2f) put(136, 95, white), put(146, 91, white), put(156, 97, white);
  }
  if (s.kite_day == today) {
    int kx = 138, ky = 96;
    for (int j = 0; j < 5; j++)
      hline(kx - (2 - abs(j - 2)), ky + j, 1 + 2 * (2 - abs(j - 2)), j < 2 ? hex(0xe8506a) : hex(0xf6d55c));
    line(kx, ky + 5, kx + 4, ky + 12, hex(0xeeeeee));
  }
  if (find_role(BEEKEEPER) >= 0) {
    for (int k = 0; k < 2; k++) {
      int hx = 148 + k * 6;
      rect(hx, 142, 5, 6, hex(0xe9c46a));
      hline(hx, 144, 5, hex(0xc49a4a));
      hline(hx - 1, 141, 7, snowy(hex(0x8a5a3a), 1));
    }
  }
  // ---- buildings ----
  bool cap = snow > 0.15f;
  // hut
  rect(31, 72, 20, 16, hex(0x8a6a4a));
  for (int x = 31; x < 51; x += 3) vline(x, 72, 16, hex(0x7a5a3a));
  roof(30, 51, 72, 61, hex(0xd4b06a), hex(0x8a6a30), cap);
  rect(38, 80, 5, 8, hex(0x4a3526));
  for (int y = 75; y < 83; y += 2) hline(45, y, 5, hex(0xc8c0a8));
  for (int x = 45; x < 50; x += 2) vline(x, 75, 8, hex(0xc8c0a8));
  // bakery
  rect(53, 66, 25, 22, hex(0xf0dcb0));
  vline(53, 66, 22, hex(0x6b4a2e)), vline(77, 66, 22, hex(0x6b4a2e)), hline(53, 76, 25, hex(0x6b4a2e));
  line(54, 67, 60, 75, hex(0x6b4a2e)), line(76, 67, 70, 75, hex(0x6b4a2e));
  rect(71, 48, 4, 10, hex(0xa0503a));
  hline(70, 48, 6, hex(0x7a3a2a));
  roof(52, 78, 66, 52, hex(0xb5523b), hex(0x7a3326), cap);
  rect(63, 79, 5, 9, hex(0x6b3a2a));
  put(66, 84, hex(0xd4a64a));
  flat_oval(65, 74, 3, 1, hex(0xc98a4a));  // loaf sign
  // stall
  rect(56, 94, 18, 3, hex(0x8a5a3a));
  vline(57, 97, 3, hex(0x5a3d2e)), vline(72, 97, 3, hex(0x5a3d2e));
  for (int x = 55; x < 75; x++) {
    put(x, 89, (x / 3) % 2 ? hex(0xe8506a) : hex(0xffffff));
    put(x, 90, (x / 3) % 2 ? hex(0xc03a50) : hex(0xe0e0e0));
  }
  vline(55, 90, 4, hex(0x5a3d2e)), vline(74, 90, 4, hex(0x5a3d2e));
  // smithy
  rect(80, 70, 25, 18, hex(0x8a8a90));
  for (int y = 71; y < 88; y += 3)
    for (int x = 80 + (y % 2) * 2; x < 105; x += 5) put(x, y, hex(0x6a6a72));
  rect(99, 52, 4, 12, hex(0x6a6a72));
  roof(79, 105, 70, 60, hex(0x4a4f5a), hex(0x2f3340), cap);
  rect(85, 76, 15, 12, hex(0x2a2226));
  hline(84, 75, 17, hex(0x5a3d2e));
  // anvil
  rect(104, 95, 6, 2, hex(0x3a3a44));
  rect(106, 97, 2, 2, hex(0x3a3a44));
  rect(105, 99, 4, 1, hex(0x3a3a44));
  // cottage
  rect(107, 70, 23, 18, hex(0xd8e4ec));
  rect(123, 55, 3, 9, hex(0x8a8a90));
  roof(106, 130, 70, 57, hex(0x4a6fa5), hex(0x2f4a75), cap);
  rect(116, 79, 5, 9, hex(0x9a4a3a));
  put(119, 84, hex(0xd4a64a));
  for (int x = 108; x < 115; x++) put(x, 80, (x % 2) ? hex(0xe8506a) : hex(0x5fbf5a));
  for (int x = 122; x < 129; x++) put(x, 80, (x % 2) ? hex(0xf6d55c) : hex(0x5fbf5a));
  // inn
  rect(132, 58, 28, 30, hex(0xf2c98a));
  vline(132, 58, 30, hex(0x6b4a2e)), hline(132, 72, 28, hex(0x6b4a2e));
  for (int x = 138; x < 160; x += 8) vline(x, 58, 14, hex(0x6b4a2e));
  rect(152, 38, 4, 10, hex(0xa0503a));
  roof(131, 163, 58, 42, hex(0x3f6b4a), hex(0x2a4a32), cap);
  rect(143, 78, 5, 10, hex(0x5a3426));
  rect(137, 67, 20, 9, hex(0x5a3d2e));
  text(138, 68, "INN", hex(0xf2e0b0));
  // festival dressing
  if (festival_now()) {
    static const uint32_t FLAG[] = {0xe8506a, 0xf6d55c, 0x4a90d9, 0x5fbf5a, 0xffffff};
    for (int seg = 0; seg < 2; seg++) {
      int x0 = LAMP_X[seg] + 1, x1 = LAMP_X[seg + 1] + 1;
      for (int x = x0; x <= x1; x++) {
        float t = (x - x0) / (float) (x1 - x0);
        int y = 80 + (int) (sinf(t * 3.14159f) * 6);
        put(x, y, hex(0x5a3d2e));
        if ((x - x0) % 4 == 2) {
          uint16_t c = hex(FLAG[((x - x0) / 4) % 5]);
          put(x, y + 1, c), put(x + 1, y + 1, c), put(x, y + 2, c);
        }
      }
    }
    if (wedding_today()) {
      vline(70, 110, 16, hex(0xffffff)), vline(90, 110, 16, hex(0xffffff));
      for (int x = 70; x <= 90; x++) {
        int y = 110 - (int) (sinf((x - 70) / 20.0f * 3.14159f) * 6);
        put(x, y, hex(0xffffff));
        if (x % 3 == 0) put(x, y - 1, x % 2 ? hex(0xff8fa8) : hex(0xf6d55c));
      }
    }
  }
  if (s.snowman) {
    disc(30, 150, 4, hex(0xf8fbff));
    disc(30, 144, 3, hex(0xf8fbff));
    disc(30, 139, 2, hex(0xf8fbff));
    put(29, 138, INK), put(31, 138, INK), put(32, 139, hex(0xff8a3a));
    put(27, 144, hex(0x6a4a32)), put(26, 143, hex(0x6a4a32)), put(33, 144, hex(0x6a4a32)), put(34, 143, hex(0x6a4a32));
    hline(28, 141, 5, hex(0xe8506a));
  }
  // lamp posts
  for (int l = 0; l < 3; l++) {
    int x = LAMP_X[l];
    vline(x + 1, 82, 17, hex(0x2f2f38));
    hline(x, 99, 3, hex(0x2f2f38));
    rect(x, 79, 3, 3, hex(0x4a4a52));
  }
  // fog and night
  if (sky == FOG)
    for (int y = 30; y < H; y++) {
      float f = y < 88 ? 0.55f : 0.3f;
      for (int x = 0; x < W; x++) buf[y * W + x] = mix(buf[y * W + x], hex(0xc0c8d0), f);
    }
  if (dimf > 0.02f)
    for (int i = 0; i < W * H; i++) buf[i] = mix(buf[i], NIGHT, dimf);
  // lights on top of the tint
  bool lw[NBLD];
  for (int b = 0; b < NBLD; b++) lw[b] = window_lit(b);
  window_at(33, 76, 4, 4, lw[HUT]);
  window_at(56, 69, 4, 4, lw[BAKERY]), window_at(70, 69, 4, 4, lw[BAKERY]), window_at(56, 79, 5, 5, lw[BAKERY]);
  window_at(109, 73, 4, 5, lw[COTTAGE]), window_at(124, 73, 4, 5, lw[COTTAGE]);
  window_at(135, 61, 4, 5, lw[INN]), window_at(150, 61, 4, 5, lw[INN]);
  window_at(134, 78, 4, 5, lw[INN]), window_at(152, 78, 4, 5, lw[INN]);
  if (forge_on()) {
    disc(91, 84, 3, hex(0xff8a3a));
    disc(91, 84, 1, hex(0xffe08a));
    for (int j = -8; j <= 4; j++)
      for (int i = -8; i <= 8; i++) {
        int d2 = i * i + j * j;
        if (d2 < 64) add_light(91 + i, 84 + j, (64 - d2) / 3, (64 - d2) / 6, 0);
      }
  } else {
    disc(91, 85, 2, mix(hex(0x6a3a2a), NIGHT, dimf));
  }
  for (int l = 0; l < 3; l++) {
    int x = LAMP_X[l] + 1;
    if (lamp_lit[l]) {
      rect(x - 1, 79, 3, 3, hex(0xffe08a));
      put(x, 80, hex(0xffffff));
      for (int j = -12; j <= 20; j++)
        for (int i = -12; i <= 12; i++) {
          int d2 = i * i + j * j;
          if (d2 < 144 && d2 > 2) add_light(x + i, 80 + j, (144 - d2) / 5, (144 - d2) / 7, (144 - d2) / 18);
        }
    }
  }
  if (festival_now() && daylight < 0.5f)
    for (int x = 30; x < 128; x += 9) put(x, 84 + (x % 2), hex(0xffd27a));
  for (int b = 0; b < NBLD; b++)
    if (lw[b])
      for (int i = -3; i <= 3; i++) add_light(DOOR_X[b] + i, STREET + 1, 18 - abs(i) * 5, 12 - abs(i) * 3, 0);
  buf = keep;
  bg_dirty = false;
  bg_key = scene_key();
}

// =====================================================================================
// drawing: people, cat, effects
// =====================================================================================
enum Hat : uint8_t { H_NONE, H_CHEF, H_SOU, H_STRAW, H_CAP, H_BERET, H_FEATHER, H_VEIL };
enum Extra : uint8_t { X_NONE, X_BEARD, X_MUSTACHE, X_GLASSES, X_PIGTAILS, X_BALD, X_BUN };
struct Look {
  uint32_t skin, hair, shirt, legs, apron, hatc;
  uint8_t hat, extra;
};
static const Look LOOKS[] = {
    {0xf2c6a0, 0x6b4a2e, 0xf4f0e8, 0x5a4a3a, 0xe0d4b8, 0xffffff, H_CHEF, X_NONE},     // baker
    {0xe8b48a, 0xc0582e, 0xffcc33, 0x3a4a6a, 0, 0xffcc33, H_SOU, X_NONE},             // fisher
    {0xd9a07a, 0x2b2b2b, 0x8a4b2a, 0x3a3a3a, 0x5a3a24, 0, H_NONE, X_BEARD},           // smith
    {0xf2c6a0, 0xd9b26a, 0x6aa85a, 0x6aa85a, 0, 0xe9c46a, H_STRAW, X_BUN},            // gardener
    {0xf2c6a0, 0x8a4b2a, 0xe8506a, 0xf2c6a0, 0, 0, H_NONE, X_PIGTAILS},               // kid
    {0xe0a882, 0xa0a0a0, 0xf0ece0, 0x3a3a4a, 0x7a2e3a, 0x5a4a3a, H_CAP, X_MUSTACHE},  // innkeeper
    {0xf2c6a0, 0x3a2a2a, 0xdfe8f0, 0x4a5a7a, 0, 0x3a5ac8, H_BERET, X_NONE},           // painter
    {0xe8b48a, 0x6b4a2e, 0x2f7a5a, 0x4a3a2a, 0, 0x2f4a3a, H_FEATHER, X_NONE},         // fiddler
    {0xf2c6a0, 0xd9b26a, 0xf4f0e0, 0xf4f0e0, 0, 0xe8e4d0, H_VEIL, X_NONE},            // beekeeper
    {0xe0a882, 0x4a2a4a, 0x8a5ac8, 0x8a5ac8, 0, 0, H_NONE, X_GLASSES},                // tailor
    {0xc98a5a, 0xc98a5a, 0xa06a4a, 0x4a3a2a, 0x7a5a3a, 0, H_NONE, X_BALD},            // potter
};
static const uint32_t UMBRELLA[] = {0x3a5ac8, 0xe8506a, 0x5a3d2e, 0x5fbf5a, 0xf6d55c, 0x7a2e3a, 0x8a5ac8, 0x2f7a5a};

enum Pose : uint8_t { PO_STAND, PO_WALK, PO_WORK, PO_SIT, PO_DANCE };

inline void person(int i, int x, int feet, int face, uint8_t pose, uint32_t ms) {
  const Look &L = LOOKS[s.role[i] % NROLE];
  bool kid = s.role[i] == KID;
  int phase = ((ms + i * 97) / 180) % 2;
  int yt = feet - (kid ? 9 : 12);
  if (pose == PO_SIT) yt += 2;
  if (pose == PO_DANCE) yt -= ((ms + i * 97) / 300) % 2;
  auto P = [&](int dx, int dy, uint32_t c) { put(x + (face > 0 ? dx : -1 - dx), yt + dy, T(hex(c))); };
  auto row = [&](int dx0, int dx1, int dy, uint32_t c) {
    for (int d = dx0; d <= dx1; d++) P(d, dy, c);
  };
  uint32_t hair = L.extra == X_BALD ? L.skin : L.hair;
  int o = kid ? -1 : 0;  // kids' heads sit one row higher in their shorter frame
  // head
  row(-2, 1, 1 + o, hair);
  P(-2, 2 + o, hair), row(-1, 1, 2 + o, L.skin);
  P(-2, 3 + o, hair), P(-1, 3 + o, L.skin), P(0, 3 + o, 0x1d1a26), P(1, 3 + o, L.skin);
  row(-1, 1, 4 + o, L.skin);
  if (L.extra == X_BUN) P(-3, 2 + o, hair), P(-3, 1 + o, hair);
  if (L.extra == X_PIGTAILS) P(-3, 2 + o, hair), P(-3, 3 + o, hair), P(2, 2 + o, hair);
  if (L.extra == X_BEARD) row(-1, 1, 4, hair), row(0, 1, 5, hair);
  if (L.extra == X_MUSTACHE) row(0, 1, 4, hair);
  if (L.extra == X_GLASSES) P(0, 3, 0x6a6a7a), P(1, 3, 0x6a6a7a);
  switch (L.hat) {
    case H_CHEF: row(-2, 1, 0, L.hatc), row(-2, 1, -1, L.hatc), row(-1, 1, -2, L.hatc); break;
    case H_SOU: row(-2, 1, 0, L.hatc), row(-3, 2, 1, L.hatc), P(-3, 2, L.hatc); break;
    case H_STRAW: row(-1, 1, 0, L.hatc), row(-4, 3, 1, L.hatc); break;
    case H_CAP: row(-2, 1, 0, L.hatc), P(2, 1, L.hatc); break;
    case H_BERET: row(-3, 1, 0, L.hatc), P(-1, -1, L.hatc); break;
    case H_FEATHER: row(-2, 1, 0, L.hatc), P(2, 1, L.hatc), P(-3, -1, 0xe8506a), P(-4, -2, 0xe8506a); break;
    case H_VEIL:
      row(-2, 1, 0, L.hatc), row(-3, 2, 1, L.hatc);
      for (int r = 2; r <= 4; r++)
        for (int d = -1; d <= 1; d++)
          if ((r + d) % 2 == 0) P(d, r, 0xd8d4c8);
      break;
  }
  int b0 = kid ? 4 : 5, b1 = kid ? 6 : 8;
  // body
  for (int r = b0; r <= b1; r++) row(-2, 1, r, L.shirt);
  if (kid) row(-3, 2, 6, L.shirt);
  if (L.apron) {
    for (int r = b0 + 1; r <= b1; r++) row(-1, 1, r, L.apron);
    if (s.role[i] == INNKEEPER) row(0, 1, b0 + 1, L.shirt);  // shirt front under the vest
  }
  // arms
  uint32_t arm = s.role[i] == INNKEEPER ? 0xf0ece0 : L.shirt;
  uint32_t armc = ((arm & 0xfefefe) >> 1) | 0x101010;  // a darker sleeve so the arm reads
  if (pose == PO_WORK && phase) {
    P(1, b0 - 1, armc), P(2, b0 - 2, armc), P(2, b0 - 3, L.skin);
  } else if (pose == PO_DANCE) {
    P(-3, b0 - 1, armc), P(2, b0 - 1, armc), P(-3, b0 - 2, L.skin), P(2, b0 - 2, L.skin);
  } else {
    int swing = pose == PO_WALK ? (phase ? 1 : -1) : 0;
    P(0, b0, armc), P(0, b0 + 1, armc), P(swing, b0 + 2, armc), P(swing, b0 + 3, L.skin);
  }
  // legs
  int l0 = kid ? 7 : 9, lf = kid ? 9 : 12;
  if (pose == PO_SIT) {
    row(-1, 2, l0, L.legs);
    for (int r = l0 + 1; r < lf - 1; r++) P(2, r, L.legs);
    P(2, lf - 1, 0x2a2226), P(3, lf - 1, 0x2a2226);
  } else {
    bool spread = pose == PO_WALK && phase;
    for (int r = l0; r < lf; r++) {
      if (spread && r > l0) P(-2, r, L.legs), P(1, r, L.legs);
      else P(-1, r, L.legs), P(0, r, L.legs);
    }
    if (spread) P(-2, lf, 0x2a2226), P(1, lf, 0x2a2226), P(2, lf, 0x2a2226);
    else P(-1, lf, 0x2a2226), P(0, lf, 0x2a2226), P(1, lf, 0x2a2226);
  }
}

inline void bubble_draw(int x, int top, uint8_t b) {
  int bx = x - 3, by = top - 8;
  rect(bx, by, 8, 6, hex(0xffffff));
  put(bx + 2, by + 6, hex(0xffffff));
  uint16_t ink = hex(0x2a2226), red = hex(0xe8506a);
  switch (b) {
    case B_CHAT: put(bx + 1, by + 3, ink), put(bx + 3, by + 3, ink), put(bx + 5, by + 3, ink); break;
    case B_HEART:
      put(bx + 2, by + 1, red), put(bx + 4, by + 1, red), hline(bx + 1, by + 2, 5, red), hline(bx + 2, by + 3, 3, red);
      put(bx + 3, by + 4, red);
      break;
    case B_ANGER:
      line(bx + 1, by + 1, bx + 3, by + 4, red), line(bx + 3, by + 4, bx + 4, by + 1, red);
      line(bx + 4, by + 1, bx + 6, by + 4, red);
      break;
    case B_ASK:
      hline(bx + 2, by + 1, 3, ink), put(bx + 5, by + 2, ink), put(bx + 4, by + 3, ink), put(bx + 3, by + 5, ink);
      break;
    case B_NOTE: vline(bx + 4, by + 1, 4, ink), put(bx + 5, by + 1, ink), rect(bx + 2, by + 4, 2, 2, ink); break;
  }
}

inline void draw_cat(uint32_t ms) {
  if (s.cat_lost_until) return;
  int x = (int) cat.x, y = (int) cat.y, f = cat.face;
  bool moving = fabsf(cat.x - cat.tx) > 0.5f || fabsf(cat.y - cat.ty) > 0.5f;
  uint16_t fur = T(hex(0x1e1c24)), eye = hex(0xffe066);
  rect(x - 3, y - 3, 6, 2, fur);
  int st = moving ? ((ms / 150) % 2) : 0;
  put(x - 3 + st, y - 1, fur), put(x + 2 - st, y - 1, fur);
  int hx = x + f * 3;
  rect(hx - 1, y - 5, 3, 3, fur);
  put(hx - 1, y - 6, fur), put(hx + 1, y - 6, fur);
  put(hx + f, y - 4, eye);
  int tw = (ms / 600) % 2;
  put(x - f * 4, y - 4 - tw, fur), put(x - f * 4, y - 3, fur), put(x - f * 5, y - 5 - tw, fur);
}

inline void emit(float x, float y, float vx, float vy, uint8_t k, int life, uint16_t col) {
  for (auto &p : parts)
    if (p.life <= 0) {
      p = {x, y, vx, vy, k, (int16_t) life, col};
      return;
    }
}

inline void props(int i, int x, int feet, int face, uint32_t ms) {
  V &p = v[i];
  int phase = ((ms + i * 97) / 180) % 2;
  uint16_t wood = T(hex(0x8a5a3a));
  switch (p.doing) {
    case D_FISHING: {
      int tx = x + face * 9, ty = feet - 15;
      line(x + face * 2, feet - 8, tx, ty, wood);
      int wy = 94 + (int) ((ms / 700) % 2);
      line(tx, ty, tx + face * 2, wy, T(hex(0xb8c0c8)));
      put(tx + face * 2, wy, hex(0xe8506a));
      if (ms < catch_until) {
        int fx = x - 3, fy = feet - 19;
        rect(fx, fy, 6, 2, T(hex(0xb8c8d8)));
        put(fx + (face > 0 ? 6 : -1), fy, T(hex(0x8aa0b8))), put(fx + (face > 0 ? 6 : -1), fy + 1, T(hex(0x8aa0b8)));
        put(fx + (face > 0 ? 1 : 4), fy, INK);
      }
      break;
    }
    case D_FORGING: {
      bool up = phase;
      int hx = x + face * (up ? 2 : 4), hy = up ? feet - 15 : feet - 7;
      rect(hx - 1, hy, 3, 2, T(hex(0x5a5a64)));
      static uint32_t last_hit = 0;
      if (!up && ms - last_hit > 300) {
        last_hit = ms;
        for (int k = 0; k < 3; k++)
          emit(x + face * 5, feet - 5, frange(-1.2f, 1.2f), frange(-1.8f, -0.6f), P_SPARK, irange(6, 12), 0);
      }
      break;
    }
    case D_SWEEPING:
      line(x + face * 1, feet - 8, x + face * (3 + phase), feet, wood);
      hline(x + face * (3 + phase) - 1, feet, 3, T(hex(0xd4b06a)));
      break;
    case D_GARDENING: line(x + face * 1, feet - 7, x + face * (4 + phase), feet + 1, wood); break;
    case D_PAINTING: {
      int ex = x + face * 7;
      line(ex - 2, feet, ex, feet - 11, wood), line(ex + 2, feet, ex, feet - 11, wood);
      rect(ex - 3, feet - 11, 7, 6, T(hex(0xfaf6ec)));
      put(ex - 2, feet - 9, T(hex(0x4a90d9))), put(ex, feet - 8, T(hex(0x5fbf5a))), put(ex + 1, feet - 10, T(hex(0xf6d55c)));
      put(ex - 1, feet - 7, T(hex(0x5fbf5a))), put(ex + 2, feet - 7, T(hex(0xe8506a)));
      break;
    }
    case D_LAMPS: line(x + face * 2, feet - 8, x + face * 4, feet - 19, wood), put(x + face * 4, feet - 20, hex(0xffc040)); break;
    case D_SELLING: {
      int left = 5 - std::clamp((int) ((hf - 7.5f) / 1.0f), 0, 4);
      for (int k = 0; k < left; k++) {
        rect(58 + k * 3, 92, 3, 2, T(hex(0xc98a4a)));
        put(58 + k * 3 + 1, 92, T(hex(0xe8b070)));
      }
      break;
    }
    case D_FIDDLING:
      rect(x + face * 1, feet - 9, 3, 2, T(hex(0x8a4a2a)));
      line(x + face * 1, feet - 11 + phase, x + face * 4, feet - 8 - phase, T(hex(0xe0d0b0)));
      break;
    case D_SEWING: rect(x + face * 1 - 1, feet - 5, 4, 2, T(hex(0xe8506a))); break;
    case D_POTTING:
      flat_oval(x + face * 6, feet - 2, 3, 1, T(hex(0x6a4a32)));
      rect(x + face * 6 - 1, feet - 5, 3, 3, T(hex(0xc4703f)));
      break;
    case D_WATER: rect(x + face * 2, feet - 4, 2, 3, T(hex(0x8a8a90))); break;
    case D_SNOWMAN: {
      int r = 1 + (int) (snowman_prog * 4);
      disc(x + face * (4 + r), feet - r, r, T(hex(0xf8fbff)));
      break;
    }
    case D_ARRIVING: rect(x - face * 3 - 1, feet - 9, 3, 4, T(hex(0x8a6a4a))); break;
  }
  if (s.role[i] == BEEKEEPER && p.doing == D_BEES && daylight > 0.4f) {
    for (int k = 0; k < 3; k++) {
      float a = ms / 400.0f + k * 2.1f;
      put(151 + (int) (cosf(a) * 7), 140 + (int) (sinf(a * 1.3f) * 4), hex(0xf6d55c));
    }
  }
  if ((sky == RAIN || sky == STORM) && p.doing != D_FISHING && p.doing != D_FORGING) {
    int top = feet - (s.role[i] == KID ? 9 : 12) - 4;
    uint16_t c = T(hex(UMBRELLA[i % 8]));
    hline(x - 4, top + 1, 9, c);
    hline(x - 3, top, 7, c);
    hline(x - 1, top - 1, 3, c);
    vline(x, top + 2, 5, T(hex(0x3a3a3a)));
  }
}

inline void step_parts() {
  for (auto &p : parts) {
    if (p.life <= 0) continue;
    p.x += p.vx, p.y += p.vy;
    if (p.kind == P_SPARK) p.vy += 0.25f;
    if (p.kind == P_CONFETTI) p.vy += 0.04f;
    if (p.kind == P_SMOKE || p.kind == P_DARKSMOKE) p.vx += 0.002f * wind;
    p.life--;
  }
}
inline void draw_parts() {
  for (auto &p : parts) {
    if (p.life <= 0) continue;
    int x = (int) p.x, y = (int) p.y;
    switch (p.kind) {
      case P_SMOKE: {
        uint16_t c = T(mix(hex(0xb8bcc8), hex(0xe8ecf4), p.life / 70.0f));
        put(x, y, c);
        if (p.life < 50) put(x + 1, y, c);
        if (p.life < 30) put(x, y - 1, c);
        break;
      }
      case P_DARKSMOKE: rect(x, y, 2, 2, hex(0x2a2a30)); break;
      case P_SPARK: put(x, y, p.life > 4 ? hex(0xffe08a) : hex(0xff8a3a)); break;
      case P_HEART: put(x, y, hex(0xff6b8a)), put(x + 1, y, hex(0xff6b8a)), put(x, y + 1, hex(0xff6b8a)); break;
      case P_NOTE: {
        uint16_t c = T(hex(0x2a2226));
        vline(x, y - 3, 3, c), put(x - 1, y, c), put(x + 1, y - 3, c);
        break;
      }
      case P_CONFETTI: put(x, y, p.col); break;
    }
  }
}

inline void chimneys(uint32_t ms) {
  static uint32_t next = 0;
  if (ms < next) return;
  next = ms + 500;
  bool cold = has_wx && temp_f < 45;
  struct C {
    int x, y, b;
  };
  static const C CH[] = {{72, 47, BAKERY}, {100, 51, SMITHY}, {124, 54, COTTAGE}, {153, 37, INN}};
  for (auto &c : CH) {
    bool on = false;
    for (int i = 0; i < s.n; i++)
      if (v[i].inside && v[i].bld == c.b && v[i].doing != D_SLEEP) on = true;
    if (c.b == SMITHY && forge_on()) on = true;
    if (cold) on = on || frand() < 0.5f;
    bool burnt = c.b == BAKERY && ms < burnt_until;
    if (!on && !burnt) continue;
    if (frand() < 0.6f)
      emit(c.x + frange(0, 2), c.y, frange(-0.05f, 0.1f), frange(-0.35f, -0.2f), burnt ? P_DARKSMOKE : P_SMOKE, 70, 0);
  }
  int f = find_role(FIDDLER);
  if (f >= 0 && !v[f].inside && v[f].doing == D_FIDDLING && frand() < 0.5f)
    emit(v[f].x + frange(-3, 3), v[f].y - 16, frange(-0.2f, 0.2f), -0.3f, P_NOTE, 30, 0);
  if (festival_now() && wedding_today() && frand() < 0.5f)
    emit(80 + frange(-6, 6), 112, frange(-0.2f, 0.2f), -0.3f, P_HEART, 30, 0);
}

// clouds drift across the sky
struct Cloud {
  float x;
  int y, w;
};
inline Cloud clouds[8];
inline void draw_clouds() {
  int n = sky == CLEAR ? 1 : sky == PARTLY ? 3 : sky == FOG ? 0 : sky == STORM ? 8 : 6;
  float sp = 0.02f + wind * 0.003f;
  bool grey = sky == RAIN || sky == STORM;
  uint16_t c1 = grey ? hex(0x8a909c) : hex(0xf4f6fa), c2 = grey ? hex(0x6a707c) : hex(0xd0d6e0);
  if (sky == STORM) c1 = hex(0x5a606c), c2 = hex(0x40444e);
  c1 = T(c1), c2 = T(c2);
  for (int k = 0; k < n; k++) {
    Cloud &c = clouds[k];
    c.x += sp;
    if (c.x > W + c.w) c.x = -c.w * 2, c.y = irange(4, 34);
    int x = (int) c.x;
    flat_oval(x, c.y + 2, c.w, 3, c2);
    flat_oval(x - c.w / 3, c.y, c.w / 2, 3, c1);
    flat_oval(x + c.w / 3, c.y + 1, c.w / 2, 2, c1);
    flat_oval(x, c.y - 1, c.w / 2, 3, c1);
  }
}

inline void weather_fx(uint32_t ms) {
  if (sky == RAIN || sky == STORM) {
    int n = strength == 1 ? 16 : strength == 2 ? 28 : NDROP;
    float slant = std::clamp(wind / 12.0f, 0.0f, 2.0f);
    uint16_t c = T(hex(0xa8c0dc));
    for (int k = 0; k < n; k++) {
      Drop &d = drops[k];
      d.y += 3.2f, d.x += slant;
      if (d.y > 100 + d.ph * 60) {
        put((int) d.x, (int) d.y, hex(0xd0e0f0));
        d.y = frange(-20, 0), d.x = frange(-20, W), d.ph = frand();
      }
      int x = (int) d.x, y = (int) d.y;
      put(x, y, c), put(x - (slant > 1 ? 1 : 0), y - 1, c), put(x - (slant > 0.5f ? 1 : 0), y - 2, c);
    }
  } else if (sky == SNOW) {
    int n = strength == 1 ? 18 : strength == 2 ? 30 : NDROP;
    for (int k = 0; k < n; k++) {
      Drop &d = drops[k];
      d.y += 0.35f + d.ph * 0.3f;
      d.x += sinf(ms / 700.0f + d.ph * 6) * 0.3f + wind * 0.01f;
      if (d.y > 100 + d.ph * 60 || d.x > W + 2) d.y = frange(-10, 0), d.x = frange(-10, W), d.ph = frand();
      put((int) d.x, (int) d.y, hex(0xffffff));
      if (d.ph > 0.7f) put((int) d.x + 1, (int) d.y, hex(0xe0e8f8));
    }
  }
  if (sky == STORM) {
    if (ms > next_flash) next_flash = ms + irange(15000, 60000), flash_until = ms + 140;
    if (ms < flash_until)
      for (int y = 0; y < 60; y++)
        for (int x = 0; x < W; x++) buf[y * W + x] = mix(buf[y * W + x], hex(0xe8e8ff), 0.55f);
  }
  // glints on the sea
  if (daylight > 0.3f && sky != FOG)
    for (int k = 0; k < 3; k++) {
      uint32_t h = hash32(k * 7 + ms / 900);
      put(h % 26, 52 + (h >> 8) % 32, T(hex(0xe8f4ff)));
    }
}

// =====================================================================================
// UI
// =====================================================================================
static const char *const DAYS[] = {"", "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};

inline void shadow_text(int x, int y, const char *t, uint16_t c) {
  text(x + 1, y + 1, t, hex(0x10101a));
  text(x, y, t, c);
}

inline void draw_top() {
  char t[24];
  if (time_ok) snprintf(t, sizeof t, "%s %02d:%02d", DAYS[dow % 8], hour, minute);
  else snprintf(t, sizeof t, "--:--");
  shadow_text(3, 3, t, hex(0xf4f0e0));
  if (has_wx) {
    snprintf(t, sizeof t, "%d*F %s", (int) roundf(temp_f), SKY_NAMES[sky]);
    shadow_text(W - 4 - text_width(t), 3, t, hex(0xf4f0e0));
  }
}

inline void draw_log() {
  if (esphome::millis() > log_until || s.log_n == 0) return;
  int k = std::clamp(log_idx, 0, s.log_n - 1);
  const LogE &e = s.log[k];
  for (int y = 139; y < H; y++)
    for (int x = 0; x < W; x++) buf[y * W + x] = quarter(buf[y * W + x]);
  hline(0, 139, W, hex(0x5a4a6a));
  char when[32], what[40];
  int64_t lt = (int64_t) e.ts + tz_off;
  int d = (int) (((lt / 86400) + 4) % 7);  // 1970-01-01 was a Thursday
  int hh = (int) ((lt % 86400) / 3600), mm = (int) ((lt % 3600) / 60);
  static const char *const WD[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
  snprintf(when, sizeof when, "%s %02d:%02d  %d/%d", WD[(d + 7) % 7], hh, mm, k + 1, (int) s.log_n);
  log_text(e, what, sizeof what);
  text(3, 142, when, hex(0x9a8ab0));
  text(3, 151, what, hex(0xf4f0e0));
}

inline void draw_labels() {
  uint32_t ms = esphome::millis();
  if (ms > sel_until) sel = -1, sel_bld = -1;
  char t[48];
  if (sel >= 0 && sel < s.n && !v[sel].inside) {
    V &p = v[sel];
    snprintf(t, sizeof t, "%s: %s", nm(sel), DOING[p.doing]);
    int cx = std::clamp((int) p.x, text_width(t) / 2 + 4, W - text_width(t) / 2 - 4);
    label(cx, std::max(14, (int) p.y - 26), t);
  } else if (sel == MAXV && !s.cat_lost_until) {
    bool moving = fabsf(cat.x - cat.tx) > 0.5f;
    snprintf(t, sizeof t, "SOOT: %s", moving ? "PROWLING" : (daylight < 0.3f ? "WATCHING" : "NAPPING"));
    label(std::clamp((int) cat.x, 34, W - 34), (int) cat.y - 16, t);
  } else if (sel_bld >= 0) {
    int len = snprintf(t, sizeof t, "%s:", BLD_NAMES[sel_bld]);
    int cnt = 0;
    for (int i = 0; i < s.n && len < 34; i++)
      if (v[i].inside && v[i].bld == sel_bld) len += snprintf(t + len, sizeof t - len, "%s%s", cnt++ ? ", " : " ", nm(i));
    if (!cnt) snprintf(t + len, sizeof t - len, " EMPTY");
    int cx = std::clamp(DOOR_X[sel_bld], text_width(t) / 2 + 4, W - text_width(t) / 2 - 4);
    label(cx, 44, t);
  }
}

inline void input() {
  Event e = poll();
  if (e == NONE) return;
  uint32_t ms = esphome::millis();
  if (e == SWIPE_UP) {
    log_until = ms + 12000;
    log_idx = 0;
    return;
  }
  if (e == SWIPE_DOWN) {
    log_until = 0;
    return;
  }
  if ((e == SWIPE_LEFT || e == SWIPE_RIGHT) && ms < log_until) {
    log_idx = std::clamp(log_idx + (e == SWIPE_LEFT ? 1 : -1), 0, std::max(0, (int) s.log_n - 1));
    log_until = ms + 12000;
    return;
  }
  if (e != TAP) return;
  int x = event_x, y = event_y;
  int best = -1;
  float bd = 1e9f;
  for (int i = 0; i < s.n; i++) {
    if (v[i].inside) continue;
    float dx = x - v[i].x, dy = y - (v[i].y - 6);
    float d = dx * dx + dy * dy;
    if (fabsf(dx) < 8 && fabsf(dy) < 11 && d < bd) bd = d, best = i;
  }
  if (best < 0 && !s.cat_lost_until && fabsf(x - cat.x) < 7 && fabsf(y - (cat.y - 3)) < 6) best = MAXV;
  if (best >= 0) {
    sel = best, sel_bld = -1, sel_until = ms + 5000;
    return;
  }
  static const int BX0[] = {30, 52, 79, 106, 131}, BX1[] = {51, 78, 105, 130, 160};
  if (y >= 40 && y < 90)
    for (int b = 0; b < NBLD; b++)
      if (x >= BX0[b] && x < BX1[b]) {
        sel = -1, sel_bld = b, sel_until = ms + 5000;
        return;
      }
  sel = -1, sel_bld = -1;
}

// =====================================================================================
inline bool placed_with_time = false;

inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(0x5EED0B2u);
  Save t;
  if (pref.load(&t) && valid(t)) s = t;
  else fresh();
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  update_sun();
  for (int i = 0; i < s.n; i++) place(i);
  for (auto &d : drops) d = {frange(0, W), frange(0, H), frand()};
  for (int k = 0; k < 8; k++) clouds[k] = {frange(-20, W + 20), irange(4, 34), irange(7, 13)};
  bg_dirty = true;
}

inline uint8_t pose_for(int i, uint32_t ms) {
  V &p = v[i];
  bool chatting = p.chat_with >= 0 && ms < p.chat_until;
  if (!arrived(p) && !chatting) return PO_WALK;
  switch (p.doing) {
    case D_DANCE:
    case D_WEDDING: return PO_DANCE;
    case D_REST:
    case D_SEWING: return PO_SIT;
    case D_LUNCH: return p.plan.kind == K_AT ? PO_SIT : PO_STAND;
    case D_FORGING:
    case D_GARDENING:
    case D_SWEEPING:
    case D_PAINTING:
    case D_POTTING:
    case D_SELLING:
    case D_SNOWMAN:
    case D_BEES:
    case D_FIDDLING: return PO_WORK;
    default: return PO_STAND;
  }
}

inline void frame() {
  if (!bg) return;
  uint32_t ms = esphome::millis();
  if (time_ok && !placed_with_time) {
    placed_with_time = true;
    for (int i = 0; i < s.n; i++) place(i);
    last_min = minute, last_hour = hour;
    bg_dirty = true;
  }
  input();
  if (ms - last_sec_ms >= 1000) {
    last_sec_ms = ms;
    for (int i = 0; i < s.n; i++) think(i);
    meet();
    if (scene_key() != bg_key) bg_dirty = true;
    if (time_ok && minute != last_min) {
      last_min = minute;
      every_minute();
    }
    if (time_ok && hour != last_hour) {
      last_hour = hour;
      every_hour();
    }
  }
  move_all();
  chimneys(ms);
  step_parts();
  if (bg_dirty) build_bg();

  memcpy(buf, bg, W * H * 2);
  draw_clouds();
  // people and the cat, back to front
  int order[MAXV + 1], n = 0;
  for (int i = 0; i < s.n; i++)
    if (!v[i].inside && v[i].placed) order[n++] = i;
  order[n++] = MAXV;
  for (int a = 1; a < n; a++)
    for (int b = a; b > 0; b--) {
      float ya = order[b] == MAXV ? cat.y : v[order[b]].y;
      float yb = order[b - 1] == MAXV ? cat.y : v[order[b - 1]].y;
      if (ya < yb) std::swap(order[b], order[b - 1]);
      else break;
    }
  for (int k = 0; k < n; k++) {
    int i = order[k];
    if (i == MAXV) {
      draw_cat(ms);
      continue;
    }
    V &p = v[i];
    int x = (int) roundf(p.x), feet = (int) roundf(p.y);
    person(i, x, feet, p.face, pose_for(i, ms), ms);
    props(i, x, feet, p.face, ms);
    if (ms < p.bubble_until && p.bubble != B_NONE) bubble_draw(x, feet - (s.role[i] == KID ? 11 : 15), p.bubble);
  }
  draw_parts();
  weather_fx(ms);
  draw_top();
  draw_labels();
  draw_log();
  present();
  maybe_save();
}

}  // namespace village
