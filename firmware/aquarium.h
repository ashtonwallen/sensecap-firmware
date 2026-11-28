// Breeding aquarium: guppy-like fish with heritable genes. Fish court, pair, females carry,
// fry are born and grow up over hours, age over days and die. Every fish has a name, a
// generation and a small diploid genome (body colour, tail shape/length/colour, pattern, size,
// a rare recessive platinum gene); fry take one allele per gene from each parent, with rare
// mutation. Tap drops food; hold on a fish shows its name, generation and traits.
// The whole tank (genomes, ages, names, counters) is saved to flash.
#pragma once

#include "pixels.h"
#include "esphome/core/preferences.h"

namespace aquarium {

using namespace px;

// ---- time scale (real seconds) ---------------------------------------------------------
static const uint32_t ADULT_S = 12 * 3600;     // fry -> adult
static const uint32_t GEST_S = 4 * 3600;       // gravid -> birth
static const uint32_t REST_S = 2 * 3600;       // female rest after a birth
static const uint32_t MALE_REST_S = 20 * 60;   // male rest after courting
static const uint32_t LIFE_MIN = 4 * 86400, LIFE_MAX = 7 * 86400;
static const int CAP = 14, MAXF = 16;
static const int TOP = 16, BOTTOM = 132, LEFT = 6, RIGHT = 153;  // swim box

// ---- genome -----------------------------------------------------------------------------
enum { L_BODY, L_TAIL, L_TLEN, L_TCOL, L_PAT, L_SIZE, L_RARE, NL };
static const uint8_t NALLELE[NL] = {6, 4, 4, 6, 3, 4, 2};
struct Genome {
  uint8_t a[NL][2];
};

static const uint32_t BODY_PAL[6] = {0x9c9a74, 0xff8c2a, 0xf5cf40, 0x4f9cff, 0xe8404c, 0x3fd0a0};
static const char *const BODY_NAME[6] = {"WILD", "ORANGE", "GOLD", "BLUE", "RED", "JADE"};
static const uint32_t TAIL_PAL[6] = {0xff7a20, 0xffe24a, 0x3c78ff, 0xdc1e3c, 0xb05ae8, 0x2e2838};
static const char *const TAIL_SHAPE[4] = {"ROUND", "DELTA", "SWORD", "LYRE"};
static const char *const SYL[24] = {"PI", "KO", "MA", "LU", "TI", "NO", "RA", "BE", "ZU", "FI", "LO", "MI",
                                    "SA", "DO", "KE", "VA", "NU", "JO", "RE", "TA", "GU", "PO", "YA", "WI"};

// ---- saved state ------------------------------------------------------------------------
struct FishRec {
  Genome g;
  Genome mate;  // father's genome while gravid
  uint8_t alive, female, hunger, name[3];
  uint16_t gen, mate_gen;
  uint32_t age_s, life_s, gravid_s, rest_s;  // gravid_s: seconds carried (0 = not gravid)
};
struct Save {
  uint32_t magic;
  uint16_t version, max_gen;
  uint32_t births, deaths, last_feed_key;
  FishRec f[MAXF];
};
static const uint32_t MAGIC = 0x41515541u;  // "AQUA"
static const uint16_t VERSION = 1;

// ---- runtime ------------------------------------------------------------------------------
enum State : uint8_t { S_WANDER, S_FOOD, S_COURT, S_COURTED, S_DYING };
struct Fish {
  FishRec r;
  float x, y, vx, vy, tx, ty, phase, fade;
  int face, partner;
  State st;
  uint32_t st_until, seed;
};
struct Flake {
  float x, y, wob;
  uint16_t life;  // frames left once on the bottom
  bool live, sunk;
};
struct Bubble {
  float x, y, wob;
  bool live;
};

inline Fish fish[MAXF];
inline Flake flakes[40];
inline Bubble bubbles[12];
inline uint16_t max_gen = 1;
inline uint32_t births = 0, deaths = 0, last_feed_key = 0;
inline int hour = 12, minute = 0, yday = 0;
inline bool clock_ok = false;
inline uint16_t *bg_day = nullptr, *bg = nullptr;
inline int bg_level = -1;  // light level the current bg was built for
inline uint32_t frame_no = 0, last_sec = 0, last_save = 0, arrival_at = 0;
inline bool dirty = false, show_stats = false;
inline int label_fish = -1;
inline uint32_t label_until = 0;
inline esphome::ESPPreferenceObject pref;

// ---- helpers ----------------------------------------------------------------------------
inline uint16_t shade(uint16_t c, int k) {  // k 0..256
  int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
  return ((r * k >> 8) << 11) | ((g * k >> 8) << 5) | (b * k >> 8);
}
inline uint32_t hash(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352d;
  x ^= x >> 15;
  x *= 0x846ca68b;
  x ^= x >> 16;
  return x;
}
inline float grown(const FishRec &r) { return std::min(1.0f, r.age_s / (float) ADULT_S); }
inline bool adult(const FishRec &r) { return r.age_s >= ADULT_S; }
inline bool old(const FishRec &r) { return r.age_s > r.life_s * 4 / 5; }
inline int count_alive() {
  int n = 0;
  for (auto &f : fish)
    if (f.r.alive) n++;
  return n;
}

// Phenotype
inline bool platinum(const Genome &g) { return g.a[L_RARE][0] == 1 && g.a[L_RARE][1] == 1; }
inline int tail_shape(const Genome &g) { return std::max(g.a[L_TAIL][0], g.a[L_TAIL][1]); }
inline int tail_len(const Genome &g) { return g.a[L_TLEN][0] + g.a[L_TLEN][1]; }  // 0..6
inline int body_size(const Genome &g) { return g.a[L_SIZE][0] + g.a[L_SIZE][1]; }  // 0..6
inline bool spots(const Genome &g) { return g.a[L_PAT][0] == 1 || g.a[L_PAT][1] == 1; }
inline bool bars(const Genome &g) { return g.a[L_PAT][0] == 2 || g.a[L_PAT][1] == 2; }
inline uint16_t body_colour(const Genome &g) {
  if (platinum(g)) return rgb(236, 226, 236);
  return mix(hex(BODY_PAL[g.a[L_BODY][0]]), hex(BODY_PAL[g.a[L_BODY][1]]), 0.5f);
}
inline uint16_t tail_colour(const Genome &g) {
  uint16_t c = mix(hex(TAIL_PAL[g.a[L_TCOL][0]]), hex(TAIL_PAL[g.a[L_TCOL][1]]), 0.5f);
  return platinum(g) ? mix(c, rgb(255, 240, 250), 0.55f) : c;
}

inline void random_genome(Genome &g) {
  for (int l = 0; l < NL; l++)
    for (int k = 0; k < 2; k++) g.a[l][k] = rnd() % NALLELE[l];
  // founders: patterns and fancy tails a bit less common, the rare gene only carried
  for (int k = 0; k < 2; k++) {
    if (rnd() % 3) g.a[L_PAT][k] = 0;
    if (rnd() % 2) g.a[L_TAIL][k] = rnd() % 2;
    g.a[L_RARE][k] = 0;
  }
  if (rnd() % 4 == 0) g.a[L_RARE][rnd() & 1] = 1;
}
inline void make_name(uint8_t *name, int first = -1) {
  name[0] = first >= 0 ? first : rnd() % 24;
  name[1] = rnd() % 24;
  name[2] = rnd() % 3 == 0 ? rnd() % 24 : 255;
}
inline std::string name_of(const FishRec &r) {
  std::string s;
  for (int i = 0; i < 3; i++)
    if (r.name[i] < 24) s += SYL[r.name[i]];
  return s;
}

inline void place(Fish &f, float x, float y) {
  f.x = x, f.y = y;
  f.vx = frange(-0.3f, 0.3f), f.vy = 0;
  f.tx = frange(LEFT + 10, RIGHT - 10), f.ty = frange(TOP + 10, BOTTOM - 10);
  f.face = f.vx < 0 ? -1 : 1;
  f.partner = -1;
  f.st = S_WANDER;
  f.st_until = 0;
  f.phase = frand() * 6.28f;
  f.fade = 0;
  f.seed = rnd();
}
inline int free_slot() {
  for (int i = 0; i < MAXF; i++)
    if (!fish[i].r.alive) return i;
  return -1;
}
inline int add_wild(bool female, uint32_t age) {
  int i = free_slot();
  if (i < 0) return -1;
  Fish &f = fish[i];
  memset(&f.r, 0, sizeof(f.r));
  random_genome(f.r.g);
  f.r.alive = 1;
  f.r.female = female;
  f.r.hunger = 60;
  make_name(f.r.name);
  f.r.gen = 1;
  f.r.age_s = age;
  f.r.life_s = LIFE_MIN + rnd() % (LIFE_MAX - LIFE_MIN);
  if (f.r.age_s > f.r.life_s / 2) f.r.age_s = f.r.life_s / 2;
  place(f, frange(30, 130), frange(30, 110));
  return i;
}

// ---- persistence --------------------------------------------------------------------------
inline void save_now() {
  static Save s;
  memset(&s, 0, sizeof(s));
  s.magic = MAGIC;
  s.version = VERSION;
  s.max_gen = max_gen;
  s.births = births;
  s.deaths = deaths;
  s.last_feed_key = last_feed_key;
  for (int i = 0; i < MAXF; i++) {
    s.f[i] = fish[i].r;
    if (fish[i].st == S_DYING) s.f[i].alive = 0;
  }
  pref.save(&s);
  last_save = esphome::millis();
  dirty = false;
}
inline bool load() {
  static Save s;
  if (!pref.load(&s) || s.magic != MAGIC || s.version != VERSION) return false;
  int n = 0;
  for (int i = 0; i < MAXF; i++) {
    FishRec &r = s.f[i];
    if (!r.alive) continue;
    bool ok = r.life_s >= 3600 && r.age_s <= r.life_s + 3600;
    for (int l = 0; l < NL && ok; l++)
      for (int k = 0; k < 2; k++)
        if (r.g.a[l][k] >= NALLELE[l] || r.mate.a[l][k] >= NALLELE[l]) ok = false;
    for (int k = 0; k < 3; k++)
      if (r.name[k] >= 24 && r.name[k] != 255) ok = false;
    if (!ok) r.alive = 0;
    else n++;
  }
  if (n == 0) return false;
  for (int i = 0; i < MAXF; i++) {
    fish[i].r = s.f[i];
    if (fish[i].r.alive) place(fish[i], frange(30, 130), frange(30, 110));
  }
  max_gen = std::max<uint16_t>(1, s.max_gen);
  births = s.births;
  deaths = s.deaths;
  last_feed_key = s.last_feed_key;
  return true;
}

// ---- background -----------------------------------------------------------------------------
inline void bg_put(int x, int y, uint16_t c) {
  if (x >= 0 && y >= 0 && x < W && y < H) bg_day[y * W + x] = c;
}
inline void blade(int x0, int base, int len, float bend, float ph, uint16_t dark, uint16_t light, int width,
                  uint16_t *dst, float sway = 0) {
  for (int t = 0; t < len; t++) {
    float u = t / (float) len;
    float x = x0 + bend * u * u * len * 0.25f + sinf(ph + u * 3.0f) * 1.5f * u + sway * u;
    int y = base - t;
    uint16_t c = mix(dark, light, u * 0.8f);
    for (int w = 0; w < (u > 0.85f ? 1 : width); w++) {
      int xi = (int) (x + w);
      if (xi >= 0 && xi < W && y >= 0 && y < H) dst[y * W + xi] = w == 0 ? c : shade(c, 200);
    }
  }
}
inline void make_background() {
  bg_day = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  uint32_t save_rng = rng_state;
  rng_state = 0x1234567;
  // water
  for (int y = 0; y < H; y++) {
    float t = std::max(0, y - 10) / 130.0f;
    uint16_t water = mix(rgb(70, 160, 170), rgb(16, 60, 84), t);
    for (int x = 0; x < W; x++) bg_day[y * W + x] = water;
  }
  // soft light shafts from the lamp
  for (int s = 0; s < 5; s++) {
    int x0 = 8 + s * 34 + (s & 1) * 5;
    for (int y = 10; y < 138; y++)
      for (int w = 0; w < 9; w++) {
        int x = x0 + w + (y - 10) / 4;
        if (x < W) bg_day[y * W + x] = mix(bg_day[y * W + x], rgb(170, 230, 220), 0.07f * (1 - (y - 10) / 128.0f));
      }
  }
  // lid and lamp
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < W; x++) bg_day[y * W + x] = y == 7 ? rgb(52, 56, 62) : rgb(24, 26, 30);
  for (int x = 10; x < 150; x++) bg_day[5 * W + x] = rgb(235, 240, 220);
  for (int y = 8; y < 10; y++)
    for (int x = 0; x < W; x++) bg_day[y * W + x] = rgb(120, 170, 180);  // air gap
  // back plants (vallisneria), darker and behind everything
  for (int i = 0; i < 16; i++) {
    int x0 = (i < 9) ? 4 + i * 5 + rnd() % 3 : 104 + (i - 9) * 7 + rnd() % 3;
    blade(x0, 140, 60 + rnd() % 60, frange(-1, 1), frand() * 6, rgb(24, 80, 50), rgb(70, 150, 80), 2, bg_day);
  }
  // driftwood
  for (int t = 0; t < 70; t++) {
    float u = t / 70.0f;
    int x = 62 + t, y = 136 - (int) (u * 26) + (int) (sinf(u * 5) * 2);
    for (int k = -2; k <= 2; k++) bg_put(x, y + k, mix(rgb(96, 64, 40), rgb(50, 32, 22), (k + 2) / 4.0f));
    if (t % 9 == 0) bg_put(x, y - 1, rgb(130, 92, 60));
  }
  for (int t = 0; t < 18; t++) {  // a branch
    for (int k = -1; k <= 1; k++) bg_put(108 + t, 122 - t + k, mix(rgb(90, 60, 38), rgb(50, 32, 22), (k + 1) / 2.0f));
  }
  // java fern on the wood
  for (int l = 0; l < 9; l++) {
    float ang = -2.6f + l * 0.28f, len = 9 + rnd() % 8;
    int bx = 100 + l * 3, by = 118 - l;
    for (int t = 0; t < len; t++) {
      float u = t / len;
      int x = bx + (int) (cosf(ang) * t), y = by + (int) (sinf(ang) * t);
      int wdt = (int) (2.5f * sinf(u * 3.1f)) + 1;
      for (int k = -wdt; k <= wdt; k++)
        bg_put(x + (int) (k * -sinf(ang)), y + (int) (k * cosf(ang)),
               k == 0 ? rgb(40, 90, 40) : mix(rgb(50, 120, 50), rgb(90, 170, 70), u));
    }
  }
  // rock cave
  for (int y = -14; y <= 0; y++)
    for (int x = -18; x <= 18; x++) {
      if (x * x * 196 + y * y * 324 > 324 * 196) continue;
      bool hole = x * x * 49 + (y + 1) * (y + 1) * 100 < 4900 && y > -8;
      uint16_t c = hole ? rgb(10, 22, 30) : mix(rgb(130, 128, 136), rgb(60, 60, 72), (y + 14) / 14.0f);
      if (!hole && (hash(x * 31 + y * 17) & 7) == 0) c = shade(c, 210);
      bg_put(40 + x, 140 + y, c);
    }
  // gravel
  for (int x = 0; x < W; x++) {
    int top = 138 + (int) (2 * sinf(x * 0.07f)) + (x > 100 ? 1 : 0);
    for (int y = top; y < H; y++) {
      uint32_t h = hash(x * 7919 + y * 131);
      int pebble = h % 9;
      uint16_t c = pebble < 3 ? rgb(170, 150, 120) : pebble < 5 ? rgb(120, 104, 86) : pebble < 6 ? rgb(196, 180, 150)
                 : pebble < 7 ? rgb(90, 96, 104) : pebble < 8 ? rgb(150, 110, 80) : rgb(140, 140, 130);
      if (y == top) c = mix(c, rgb(60, 120, 80), 0.4f);  // a bit of growth on top
      bg_day[y * W + x] = shade(c, 140 + (y - top) * 3 > 256 ? 256 : 140 + (y - top) * 4);
    }
  }
  // moss carpet tufts
  for (int i = 0; i < 40; i++) {
    int x = rnd() % W, y = 137 + rnd() % 3;
    if (x > 22 && x < 58) continue;
    bg_put(x, y, rgb(60, 140, 60));
    bg_put(x + 1, y, rgb(80, 170, 70));
    bg_put(x, y - 1, rgb(90, 180, 80));
  }
  // bubbler stone
  for (int x = 8; x < 16; x++) bg_put(x, 139, rgb(70, 70, 80)), bg_put(x, 138, rgb(100, 100, 110));
  rng_state = save_rng;
}

// Lamp light 0..16: on 7:30-21:30 with half-hour ramps; full when the clock is unknown.
inline int light_level() {
  if (!clock_ok) return 16;
  int t = hour * 60 + minute, on = 7 * 60 + 30, off = 21 * 60 + 30;
  float k;
  if (t < on - 30 || t >= off + 30) k = 0;
  else if (t < on + 0) k = (t - (on - 30)) / 30.0f;
  else if (t < off) k = 1;
  else k = 1 - (t - off) / 30.0f;
  return (int) (k * 16 + 0.5f);
}
inline void rebuild_bg(int level) {
  bg_level = level;
  float k = level / 16.0f;
  int kr = (int) (256 * (0.22f + 0.78f * k)), kg = (int) (256 * (0.30f + 0.70f * k)),
      kb = (int) (256 * (0.50f + 0.50f * k));
  for (int i = 0; i < W * H; i++) {
    uint16_t c = bg_day[i];
    int r = ((c >> 11) & 31) * kr >> 8, g = ((c >> 5) & 63) * kg >> 8, b = (c & 31) * kb >> 8;
    bg[i] = (r << 11) | (g << 5) | b;
  }
  if (level == 0)
    for (int x = 10; x < 150; x++) bg[5 * W + x] = rgb(60, 60, 56);  // lamp off
}
inline int fish_light() { return 110 + bg_level * 9; }  // 110..254

// ---- breeding -------------------------------------------------------------------------------
inline uint8_t pass_allele(const Genome &g, int l) {
  uint8_t a = g.a[l][rnd() & 1];
  if (l == L_RARE) {
    if (rnd() % 150 == 0) a = 1;
  } else if (rnd() % 80 == 0) {
    a = rnd() % NALLELE[l];
  }
  return a;
}
inline void give_birth(Fish &mom) {
  int room = CAP - count_alive();
  int n = std::min(irange(1, 3), room);
  for (int k = 0; k < n; k++) {
    int i = free_slot();
    if (i < 0) break;
    Fish &f = fish[i];
    memset(&f.r, 0, sizeof(f.r));
    for (int l = 0; l < NL; l++) {
      f.r.g.a[l][0] = pass_allele(mom.r.g, l);
      f.r.g.a[l][1] = pass_allele(mom.r.mate, l);
    }
    f.r.alive = 1;
    f.r.female = rnd() & 1;
    f.r.hunger = 80;
    make_name(f.r.name, (rnd() & 1) ? mom.r.name[0] : -1);
    f.r.gen = std::max(mom.r.gen, mom.r.mate_gen) + 1;
    f.r.life_s = LIFE_MIN + rnd() % (LIFE_MAX - LIFE_MIN);
    place(f, mom.x - mom.face * 3, mom.y + 2);
    f.vx = -mom.face * frange(0.3f, 0.7f);
    f.vy = frange(-0.3f, 0.3f);
    max_gen = std::max(max_gen, f.r.gen);
    births++;
  }
  mom.r.gravid_s = 0;
  mom.r.rest_s = REST_S;
  dirty = true;
}
inline bool fertile_female(const Fish &f) {
  return f.r.alive && f.st != S_DYING && f.r.female && adult(f.r) && !old(f.r) && f.r.gravid_s == 0 &&
         f.r.rest_s == 0 && f.r.hunger < 150 && f.st != S_COURTED;
}

// Once a second: ageing, hunger, pregnancy, courtship, death, arrivals, autosave.
inline void tick_second() {
  uint32_t now = esphome::millis();
  bool any_m = false, any_f = false;
  for (int i = 0; i < MAXF; i++) {
    Fish &f = fish[i];
    if (!f.r.alive || f.st == S_DYING) continue;
    FishRec &r = f.r;
    r.age_s += r.hunger >= 255 ? 2 : 1;  // starving fish age fast
    if (rnd() % 400 == 0 && r.hunger < 255) r.hunger++;
    if (r.rest_s) r.rest_s--;
    if (r.gravid_s) {
      r.gravid_s++;
      if (r.gravid_s >= GEST_S && count_alive() < CAP) give_birth(f);
    }
    if (r.female) any_f = true;
    else any_m = true;
    if (r.age_s >= r.life_s) {
      f.st = S_DYING;
      f.fade = 0;
      if (label_fish == i) label_fish = -1;
      continue;
    }
    // a male starts courting now and then
    if (!r.female && adult(r) && r.rest_s == 0 && r.hunger < 170 && f.st == S_WANDER && rnd() % 90 == 0) {
      int best = -1;
      float bd = 60 * 60;
      for (int j = 0; j < MAXF; j++)
        if (fertile_female(fish[j])) {
          float d = (fish[j].x - f.x) * (fish[j].x - f.x) + (fish[j].y - f.y) * (fish[j].y - f.y);
          if (d < bd) bd = d, best = j;
        }
      if (best >= 0) {
        f.st = S_COURT;
        f.partner = best;
        f.st_until = now + irange(7000, 14000);
        fish[best].st = S_COURTED;
        fish[best].partner = i;
      }
    }
  }
  // keep the tank going: a new fish arrives if one sex is gone
  if (!any_m || !any_f) {
    if (!arrival_at) arrival_at = now + 20 * 60 * 1000;
    else if ((int32_t) (now - arrival_at) >= 0) {
      if (!any_f) add_wild(true, ADULT_S + 3600);
      if (!any_m) add_wild(false, ADULT_S + 3600);
      arrival_at = 0;
      dirty = true;
    }
  } else {
    arrival_at = 0;
  }
  // auto feeder at 8:30, 13:00 and 18:00, a flake or so per fish
  if (clock_ok) {
    int slot = (hour == 8 && minute >= 30) ? 1 : hour == 13 ? 2 : hour == 18 ? 3 : 0;
    uint32_t key = yday * 4 + slot;
    if (slot && key != last_feed_key) {
      last_feed_key = key;
      for (int k = 0, n = count_alive() + 3; k < n; k++) {
        for (auto &fl : flakes)
          if (!fl.live) {
            fl = {frange(20, 140), frange(10, 12), frand() * 6, 600, true, false};
            break;
          }
      }
    }
  }
  if (now - last_save > 5 * 60 * 1000 || (dirty && now - last_save > 60 * 1000)) save_now();
}

// ---- motion ---------------------------------------------------------------------------------
inline void steer(Fish &f, float tx, float ty, float spd, float acc) {
  float dx = tx - f.x, dy = ty - f.y, d = sqrtf(dx * dx + dy * dy) + 0.01f;
  float s = std::min(spd, d * 0.08f + 0.02f);
  f.vx += (dx / d * s - f.vx) * acc;
  f.vy += (dy / d * s * 0.6f - f.vy) * acc;
}
inline void step(uint32_t now) {
  bool night = bg_level < 4;
  for (auto &fl : flakes) {
    if (!fl.live) continue;
    if (!fl.sunk) {
      fl.wob += 0.08f;
      fl.y += fl.y < 12 ? 0.02f : 0.12f;
      fl.x += sinf(fl.wob) * 0.1f;
      if (fl.y >= 137) fl.sunk = true;
    } else if (--fl.life == 0) {
      fl.live = false;
    }
  }
  if (rnd() % 7 == 0)
    for (auto &b : bubbles)
      if (!b.live) {
        b = {12 + frange(-1, 1), 136, frand() * 6, true};
        break;
      }
  for (auto &b : bubbles)
    if (b.live) {
      b.y -= 0.7f;
      b.wob += 0.2f;
      if (b.y < 11) b.live = false;
    }

  for (int i = 0; i < MAXF; i++) {
    Fish &f = fish[i];
    if (!f.r.alive) continue;
    if (f.st == S_DYING) {
      f.fade += 0.0025f;  // ~20 s to fade
      f.vx *= 0.95f;
      f.vy = -0.12f;
      f.x += f.vx;
      f.y = std::max(12.0f, f.y + f.vy);
      if (f.fade >= 1) {
        f.r.alive = 0;
        deaths++;
        dirty = true;
      }
      continue;
    }
    bool is_fry = !adult(f.r);
    float spd = (is_fry ? 0.32f : 0.45f) * (night ? 0.4f : 1.0f) * (old(f.r) ? 0.7f : 1.0f);
    f.phase += 0.25f + std::fabs(f.vx) * 0.6f;

    // food
    Flake *best = nullptr;
    float bd = 70 * 70;
    if (f.r.hunger > 10 && f.st != S_COURT)
      for (auto &fl : flakes)
        if (fl.live) {
          float d = (fl.x - f.x) * (fl.x - f.x) + (fl.y - f.y) * (fl.y - f.y);
          if (d < bd) bd = d, best = &fl;
        }
    if (best && (f.st == S_WANDER || f.st == S_FOOD)) {
      f.st = S_FOOD;
      steer(f, best->x, best->y, spd * 1.6f, 0.12f);
      if (bd < 5) {
        best->live = false;
        f.r.hunger = f.r.hunger > 60 ? f.r.hunger - 60 : 0;
        f.vx *= 0.3f;
      }
    } else {
      if (f.st == S_FOOD) f.st = S_WANDER;
      if (f.st == S_COURT) {
        Fish &w = fish[f.partner];
        if (!w.r.alive || w.st != S_COURTED) {
          f.st = S_WANDER;
        } else if ((int32_t) (now - f.st_until) >= 0) {
          bool ok = w.r.gravid_s == 0 && w.r.rest_s == 0 && w.r.hunger < 150 && rnd() % 100 < (count_alive() < CAP - 2 ? 35 : 8);
          if (ok) {
            w.r.gravid_s = 1;
            w.r.mate = f.r.g;
            w.r.mate_gen = f.r.gen;
            dirty = true;
          }
          f.st = S_WANDER;
          f.r.rest_s = MALE_REST_S;
          w.st = S_WANDER;
          w.partner = f.partner = -1;
        } else {
          // display in front of her, flaring
          float side = w.face;
          steer(f, w.x + side * 8, w.y + sinf(f.phase * 0.2f) * 2, spd * 1.4f, 0.15f);
          f.phase += 0.5f;
        }
      } else if (f.st == S_COURTED) {
        if (f.partner < 0 || fish[f.partner].st != S_COURT) f.st = S_WANDER;
        steer(f, f.tx, f.ty, spd * 0.4f, 0.04f);
      } else {
        float dx = f.tx - f.x, dy = f.ty - f.y;
        if (dx * dx + dy * dy < 16 || rnd() % 400 == 0) {
          if (night) f.tx = frange(LEFT + 6, RIGHT - 6), f.ty = frange(100, BOTTOM);
          else if (is_fry) f.tx = frange(LEFT + 4, RIGHT - 4), f.ty = frange(90, BOTTOM);
          else f.tx = frange(LEFT + 6, RIGHT - 6), f.ty = frange(TOP + 6, BOTTOM - 8);
        }
        steer(f, f.tx, f.ty, spd, 0.03f);
      }
    }
    // keep a little apart
    for (int j = 0; j < MAXF; j++) {
      if (j == i || !fish[j].r.alive) continue;
      float dx = f.x - fish[j].x, dy = f.y - fish[j].y, d2 = dx * dx + dy * dy;
      if (d2 < 25 && d2 > 0.01f && !(f.st == S_COURT && j == f.partner)) {
        f.vx += dx / d2 * 0.08f;
        f.vy += dy / d2 * 0.05f;
      }
    }
    f.vx += frange(-0.01f, 0.01f);
    f.vy += frange(-0.008f, 0.008f);
    f.x += f.vx;
    f.y += f.vy;
    if (f.x < LEFT) f.x = LEFT, f.vx = std::fabs(f.vx), f.tx = f.x + 30;
    if (f.x > RIGHT) f.x = RIGHT, f.vx = -std::fabs(f.vx), f.tx = f.x - 30;
    if (f.y < TOP) f.y = TOP, f.vy = std::fabs(f.vy);
    if (f.y > BOTTOM + (is_fry ? 2 : 0)) f.y = BOTTOM + (is_fry ? 2 : 0), f.vy = -std::fabs(f.vy);
    if (f.st == S_COURT) f.face = fish[f.partner].x < f.x ? -1 : 1;
    else if (f.vx > 0.06f) f.face = 1;
    else if (f.vx < -0.06f) f.face = -1;
  }
}

// ---- drawing --------------------------------------------------------------------------------
inline void draw_fish(const Fish &f, int lk) {
  const FishRec &r = f.r;
  const Genome &g = r.g;
  bool fem = r.female, dying = f.st == S_DYING, plat = platinum(g);
  int cx = (int) roundf(f.x), cy = (int) roundf(f.y);
  int adultL = 8 + body_size(g) / 2 + (fem ? 2 : 0);  // 8..11, females 10..13
  float gr = grown(r);
  uint16_t body = body_colour(g), tail = tail_colour(g);
  if (fem) body = mix(body, rgb(176, 176, 164), 0.45f), tail = mix(tail, rgb(176, 176, 164), 0.35f);
  if (old(r)) body = mix(body, rgb(140, 140, 140), 0.3f), tail = mix(tail, rgb(140, 140, 140), 0.3f);
  if (dying) body = mix(body, rgb(210, 210, 200), f.fade), tail = mix(tail, rgb(210, 210, 200), f.fade);
  body = shade(body, lk);
  tail = shade(tail, lk);
  uint16_t eye = plat ? rgb(220, 40, 60) : rgb(16, 16, 24);
  int dir = f.face;  // +1 facing right

  if (gr < 0.35f) {
    // fry: a short see-through sliver with a dark eye
    int L = 3 + (int) (gr * 8);
    int hx = cx + dir * L / 2;
    for (int i = 0; i < L; i++) {
      int x = hx - dir * i;
      put(x, cy, mix(get(x, cy), body, 0.55f));
    }
    put(hx, cy, eye);
    if (L >= 4) put(hx - dir * (L), cy, mix(get(hx - dir * L, cy), tail, 0.5f));
    return;
  }
  int L = std::max(5, (int) roundf(adultL * std::min(1.0f, 0.45f + gr * 0.55f)));
  int hx = cx + dir * L / 2;
  int flip = dying ? -1 : 1;
  auto P = [&](int i, int dy, uint16_t c) { put(hx - dir * i, cy + dy * flip, c); };

  // tail first so the body sits on top
  int shape = tail_shape(g), tl = fem ? 2 + tail_len(g) / 2 : 4 + tail_len(g);
  if (gr < 1) tl = std::max(1, (int) (tl * (gr - 0.3f) / 0.7f));
  bool display = f.st == S_COURT;
  float wag = sinf(f.phase) * (display ? 2.0f : 1.0f);
  int hmax = std::min(5, 1 + tl / 2);
  int ext = (shape >= 2 && !fem) ? 3 : (shape >= 2 ? 1 : 0);
  for (int k = 0; k < tl + ext; k++) {
    int off = (int) roundf(wag * (k + 1) / (tl + ext));
    int lo = 1, hi = 0;  // empty
    bool fan = k < tl;
    int h = 0;
    if (fan) {
      if (shape == 0) h = std::max(1, (int) roundf(hmax * sinf(3.14159f * (k + 1) / (tl + 1)) + 0.3f));
      else if (shape == 1) h = 1 + (k * hmax) / std::max(1, tl - 1);
      else if (shape == 2) h = 1 + k / 2;
      else h = std::min(1 + k / 2, hmax - (k > tl / 2 ? 1 : 0));
      lo = -h, hi = h;
      if (shape == 2) hi = h + k / 3;  // sword: lower edge pulls back
    }
    for (int dy = lo; dy <= hi; dy++) {
      uint16_t c = ((k + dy) & 1) ? tail : mix(tail, rgb(255, 255, 255), 0.18f);
      if (dy == lo || dy == hi) c = shade(c, 215);
      P(L + k, dy + off, c);
    }
    if (shape == 2 && !fan) P(L + k, 1 + (tl - 1) / 2 + (tl - 1) / 3 + off, tail);  // sword tip
    if (shape == 3 && !fan) {
      P(L + k, -hmax + off, tail);
      P(L + k, hmax + off, tail);
    }
    if (shape == 3 && fan && k >= tl - 1) {  // lyre streamers start at the fan edge
      P(L + k, -hmax + off, tail);
      P(L + k, hmax + off, tail);
    }
  }
  // body profile: tallest a third of the way back, tapering to the tail
  int up[16] = {0}, dn[16] = {0};
  float hu = gr >= 1 ? 2 : 1.5f, hd = fem ? 3 : 2;
  float gp = r.gravid_s / (float) GEST_S;
  for (int i = 0; i < L; i++) {
    float rel = i / (float) (L - 1);
    float pr = rel < 0.35f ? 0.5f + rel / 0.35f * 0.5f : 1 - (rel - 0.35f) / 0.65f * 0.65f;
    up[i] = (int) roundf(hu * pr);
    dn[i] = (int) roundf(hd * pr);
    if (r.gravid_s && gp > 0.4f && rel > 0.3f && rel < 0.85f) dn[i]++;
  }
  // dorsal fin
  if (!fem && gr >= 1) {
    int d0 = L * 2 / 5;
    for (int i = d0; i < d0 + 3; i++) P(i, -up[i] - 1, tail);
    P(d0 + 1, -up[d0 + 1] - 2, tail);
    if (display) P(d0 + 2, -up[d0 + 2] - 2, tail), P(d0 + 3, -up[d0 + 3] - 1, tail);
  }
  // body
  uint16_t back = shade(body, 170), belly = mix(body, rgb(255, 255, 250), 0.4f);
  uint16_t dark = shade(body, 90);
  bool sp = spots(g), br = bars(g);
  for (int i = 0; i < L; i++) {
    for (int dy = -up[i]; dy <= dn[i]; dy++) {
      uint16_t c = dy == -up[i] && up[i] ? back : (dy == dn[i] && dn[i] ? belly : body);
      if (dy < -up[i] + 2 && up[i] >= 2 && dy != -up[i]) c = mix(body, back, 0.4f);
      uint32_t hsh = hash(f.seed + i * 7 + dy * 131);
      if (sp && i > 2 && i < L - 1 && (hsh % 5) == 0 && dy < dn[i]) c = dark;
      if (br && i > 2 && i < L - 1 && i % 3 == 0 && dy < dn[i]) c = shade(c, 140);
      P(i, dy, c);
    }
  }
  int ey = up[1] >= 1 ? -1 : 0;
  P(1, ey, eye);
  if (gr >= 1) P(1, ey + 1, shade(body, 200));
  if (fem && adult(r)) {  // gravid spot
    int gi = L * 2 / 3;
    uint16_t gc = shade(body, r.gravid_s ? 60 : 130);
    P(gi, dn[gi] - 1, gc);
    if (r.gravid_s && gp > 0.4f) P(gi + 1, dn[gi + 1] - 1, gc), P(gi, dn[gi] - 2, gc);
  }
}

inline void draw_label() {
  if (label_fish < 0 || (int32_t) (esphome::millis() - label_until) >= 0) {
    label_fish = -1;
    return;
  }
  Fish &f = fish[label_fish];
  if (!f.r.alive || f.st == S_DYING) {
    label_fish = -1;
    return;
  }
  const Genome &g = f.r.g;
  char l1[48], l2[48], l3[48];
  snprintf(l1, sizeof l1, "%s  GEN %u", name_of(f.r).c_str(), (unsigned) f.r.gen);
  std::string col;
  if (platinum(g)) col = "PLATINUM";
  else if (g.a[L_BODY][0] == g.a[L_BODY][1]) col = BODY_NAME[g.a[L_BODY][0]];
  else col = std::string(BODY_NAME[g.a[L_BODY][0]]) + "-" + BODY_NAME[g.a[L_BODY][1]];
  const char *pat = spots(g) && bars(g) ? " MOSAIC" : spots(g) ? " SPOTS" : bars(g) ? " BARS" : "";
  snprintf(l2, sizeof l2, "%s %s%s", col.c_str(), TAIL_SHAPE[tail_shape(g)], pat);
  uint32_t a = f.r.age_s;
  char age[24];
  if (a < 86400) snprintf(age, sizeof age, "%u HRS", (unsigned) (a / 3600));
  else snprintf(age, sizeof age, a < 2 * 86400 ? "%u DAY" : "%u DAYS", (unsigned) (a / 86400));
  if (f.r.gravid_s) snprintf(l3, sizeof l3, "%s  GRAVID", f.r.female ? "FEMALE" : "MALE");
  else if (!adult(f.r)) snprintf(l3, sizeof l3, "%s  FRY %s", f.r.female ? "FEMALE" : "MALE", age);
  else snprintf(l3, sizeof l3, "%s  %s", f.r.female ? "FEMALE" : "MALE", age);
  int w = std::max(text_width(l1), std::max(text_width(l2), text_width(l3)));
  int cx = std::clamp((int) f.x, w / 2 + 4, W - w / 2 - 4);
  int y = f.y > 52 ? (int) f.y - 36 : (int) f.y + 9;
  label(cx, y, l1, rgb(255, 240, 200));
  label(cx, y + 9, l2);
  label(cx, y + 18, l3, rgb(200, 220, 230));
}

inline void draw() {
  int lvl = light_level();
  if (lvl != bg_level) rebuild_bg(lvl);
  memcpy(buf, bg, W * H * 2);
  int lk = fish_light();
  // surface glints, moved every few frames
  uint32_t ph = frame_no / 4;
  uint16_t glint = shade(rgb(200, 240, 240), lk);
  for (int k = 0; k < 9; k++) {
    int x = (int) ((hash(k * 977) % W + ph * (1 + (k & 1))) % W);
    put(x, 10, glint);
    put((x + 1) % W, 10, glint);
  }
  // flakes
  for (auto &fl : flakes)
    if (fl.live) {
      put((int) fl.x, (int) fl.y, shade(rgb(230, 160, 70), lk));
      if (!fl.sunk) put((int) fl.x + 1, (int) fl.y, shade(rgb(200, 120, 50), lk));
    }
  // bubbles
  uint16_t bc = shade(rgb(210, 245, 250), lk);
  for (auto &b : bubbles)
    if (b.live) put((int) (b.x + sinf(b.wob) * 1.2f), (int) b.y, bc);
  // fry first, then adults, dying on top
  for (int pass = 0; pass < 3; pass++)
    for (int i = 0; i < MAXF; i++) {
      Fish &f = fish[i];
      if (!f.r.alive) continue;
      int p = f.st == S_DYING ? 2 : adult(f.r) ? 1 : 0;
      if (p == pass) draw_fish(f, lk);
    }
  // foreground grass sways a pixel, updated every 8 frames
  float sw = sinf((frame_no / 8) * 0.12f) * 1.5f;
  int fk = 120 + bg_level * 8;
  blade(2, 140, 46, 0.5f, 0.3f, shade(rgb(40, 120, 50), fk), shade(rgb(110, 200, 90), fk), 2, buf, sw);
  blade(7, 140, 34, -0.3f, 1.7f, shade(rgb(40, 120, 50), fk), shade(rgb(110, 200, 90), fk), 2, buf, sw * 0.8f);
  blade(150, 140, 52, -0.6f, 2.4f, shade(rgb(40, 120, 50), fk), shade(rgb(110, 200, 90), fk), 2, buf, sw);
  blade(155, 140, 30, 0.2f, 0.9f, shade(rgb(40, 120, 50), fk), shade(rgb(110, 200, 90), fk), 2, buf, sw * 1.2f);
  // generation on the gravel
  char s[64];
  snprintf(s, sizeof s, "GEN %u", (unsigned) max_gen);
  int gx = W - text_width(s) - 4;
  if (!show_stats) {
    text(gx + 1, 151, s, shade(rgb(40, 34, 28), 200));
    text(gx, 150, s, shade(rgb(236, 226, 196), 120 + bg_level * 8));
  } else {
    int adults = 0, fry = 0;
    for (auto &f : fish)
      if (f.r.alive && f.st != S_DYING) (adult(f.r) ? adults : fry)++;
    snprintf(s, sizeof s, "FISH %d  FRY %d  GEN %u", adults, fry, (unsigned) max_gen);
    label(W / 2, 146, s);
  }
  draw_label();
}

// ---- entry points -----------------------------------------------------------------------------
inline void set_time(int h, int m, int doy) {
  hour = h, minute = m, yday = doy;
  clock_ok = true;
}

inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(0xA9A1001u);
  make_background();
  for (auto &f : fish) memset(&f, 0, sizeof(f));
  for (auto &fl : flakes) fl.live = false;
  for (auto &b : bubbles) b.live = false;
  if (!load()) {
    // a fresh tank: three pairs of wild-type founders of mixed ages
    for (int k = 0; k < 6; k++) add_wild(k & 1, ADULT_S + rnd() % (2 * 86400));
    max_gen = 1;
    save_now();
  }
  last_sec = last_save = esphome::millis();
}

inline void frame() {
  uint32_t now = esphome::millis();
  frame_no++;
  switch (poll()) {
    case TAP:
      for (int k = 0; k < 5; k++)
        for (auto &fl : flakes)
          if (!fl.live) {
            fl = {std::clamp(event_x + frange(-6, 6), 4.0f, W - 5.0f), frange(10, 12), frand() * 6, 600, true, false};
            break;
          }
      break;
    case HOLD: {
      int best = -1;
      float bd = 14 * 14;
      for (int i = 0; i < MAXF; i++) {
        Fish &f = fish[i];
        if (!f.r.alive || f.st == S_DYING) continue;
        float d = (f.x - event_x) * (f.x - event_x) + (f.y - event_y) * (f.y - event_y);
        if (d < bd) bd = d, best = i;
      }
      if (best >= 0) label_fish = best, label_until = now + 6000;
      break;
    }
    case SWIPE_UP: show_stats = true; break;
    case SWIPE_DOWN: show_stats = false; break;
    default: break;
  }
  for (int n = 0; n < 5 && now - last_sec >= 1000; n++) {
    last_sec += 1000;
    tick_second();
  }
  if (now - last_sec > 5000) last_sec = now;
  step(now);
  draw();
  present();
}

}  // namespace aquarium
