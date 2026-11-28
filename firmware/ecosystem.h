// Pocket ecosystem: a sealed jar on a desk. Algae grows on the glass with daylight from the real
// clock; cherry shrimp graze it and breed when well fed; ramshorn snails eat detritus; plants
// take up nutrients and drop leaves. Too many nutrients and too much algae turn the water green,
// and a green jar at night can suffocate shrimp; too many shrimp strip the algae and starve.
// Tap = a flash of extra light. Hold = shake the jar and stir the detritus.
// Swipe up shows a stats line, swipe down hides it. Populations and the day count are saved.
#pragma once

#include "pixels.h"
#include "esphome/core/preferences.h"

namespace ecosystem {

using namespace px;

// ---- geometry --------------------------------------------------------------------------------
static const int CX = 80, CY = 86, RX = 54, RY = 50;  // jar body (outer)
static const int NECK_L = 60, NECK_R = 100, NECK_TOP = 24;
static const int WATER_Y = 52, DESK_Y = 124;
enum : uint8_t { M_OUT, M_GLASS, M_AIR, M_WATER, M_SUB, M_CORK };
static const int MAXSITE = 256, MAXSHRIMP = 32, MAXSNAIL = 8, NPLANT = 3;
static const int PLANT_X[NPLANT] = {50, 68, 114};

// ---- life (real seconds) ---------------------------------------------------------------------
static const uint32_t SHRIMP_ADULT = 3 * 86400, SNAIL_ADULT = 3 * 86400;
static const uint32_t BERRY_S = 30 * 3600, SNAIL_EGG_S = 48 * 3600;

// ---- saved state -----------------------------------------------------------------------------
struct ShrimpRec {
  uint32_t age_s, life_s, berried_s;
  float energy;
  uint8_t alive, female, tint, pad;
};
struct SnailRec {
  uint32_t age_s, life_s, egg_s;
  float energy;
  uint8_t alive, shell, pad[2];  // shell: empty shell left behind (hours left)
  uint16_t site, egg_site;
};
struct Save {
  uint32_t magic;
  uint16_t version, nsite;
  uint32_t day, sec_today;
  int32_t last_yday;
  uint32_t shrimp_gone_s, snail_gone_s;
  float nutrients, detritus, green, cloud;
  float plant[NPLANT];
  uint8_t algae[MAXSITE];
  ShrimpRec shrimp[MAXSHRIMP];
  SnailRec snail[MAXSNAIL];
};
static const uint32_t MAGIC = 0x45434F53u;  // "ECOS"
static const uint16_t VERSION = 1;

// ---- runtime ---------------------------------------------------------------------------------
enum ShState : uint8_t { SH_IDLE, SH_MOVE, SH_GRAZE, SH_REST, SH_DART };
struct Shrimp {
  ShrimpRec r;
  float x, y, tx, ty, bob;
  int site, face;
  ShState st;
  uint32_t until;
};
struct Snail {
  SnailRec r;
  float move;  // progress to the next site
  int dir;
};
struct Site {
  uint8_t x, y;
  int8_t nx, ny;  // inward direction
};
struct Mote {
  float x, y, vy;
  bool live;
};

inline uint8_t *mask = nullptr;
inline uint16_t *raw = nullptr, *base = nullptr;
inline Site sites[MAXSITE];
inline int nsite = 0;
inline uint8_t algae[MAXSITE];
inline uint8_t sub_top[160];
inline Shrimp shrimp[MAXSHRIMP];
inline Snail snails[MAXSNAIL];
inline Mote motes[48], bubbles[10];
inline float nutrients = 350, detritus = 150, green = 0.05f, cloud = 0, plant[NPLANT];
inline uint32_t day = 1, sec_today = 0, shrimp_gone_s = 0, snail_gone_s = 0;
inline int32_t last_yday = -1;
inline int hour = 12, minute = 0, yday = 0;
inline bool clock_ok = false, show_stats = false, dirty = false;
inline uint32_t frame_no = 0, last_sec = 0, last_save = 0, flash_until = 0, shake_until = 0;
inline float growth_acc = 0, dieback_acc = 0;
inline int base_key = -1;
inline float light = 1;  // daylight 0..1, refreshed every second
inline esphome::ESPPreferenceObject pref;

// ---- helpers ---------------------------------------------------------------------------------
inline uint16_t shade(uint16_t c, int k) {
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
inline bool in_ellipse(float x, float y, float rx, float ry) {
  float dx = (x - CX) / rx, dy = (y - CY) / ry;
  return dx * dx + dy * dy <= 1;
}
inline uint8_t M(int x, int y) { return (x < 0 || y < 0 || x >= W || y >= H) ? (uint8_t) M_OUT : mask[y * W + x]; }
inline bool water(int x, int y) { return M(x, y) == M_WATER; }
inline int count_shrimp() {
  int n = 0;
  for (auto &s : shrimp) n += s.r.alive;
  return n;
}
inline int count_snails() {
  int n = 0;
  for (auto &s : snails) n += s.r.alive && !s.r.shell;
  return n;
}
// A timer is a deadline in millis(), 0 = off. Cleared when it passes, so millis() wrap is harmless.
inline bool active(uint32_t &t) {
  if (!t) return false;
  if ((int32_t) (esphome::millis() - t) >= 0) t = 0;
  return t != 0;
}
inline int lit() { return 60 + (int) (light * 196); }  // sprite light 60..256

// daylight from the real clock: sun from 6:00 to 20:00, peak at 13:00
inline float daylight() {
  if (!clock_ok) return 0.8f;
  float t = hour + minute / 60.0f;
  if (t < 6 || t > 20) return 0;
  return std::max(0.0f, sinf(3.14159f * (t - 6) / 14));
}

// ---- scene -----------------------------------------------------------------------------------
inline void make_scene() {
  mask = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  raw = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  base = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  // substrate surface: a mound to the right
  for (int x = 0; x < W; x++) {
    float m = expf(-((x - 100) * (x - 100)) / 300.0f);
    sub_top[x] = (uint8_t) (122 - 7 * m + (int) (1.2f * sinf(x * 0.45f)));
  }
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint8_t m = M_OUT;
      bool outer = in_ellipse(x, y, RX, RY) || (x >= NECK_L && x <= NECK_R && y >= NECK_TOP && y < CY);
      bool inner = in_ellipse(x, y, RX - 2, RY - 2) || (x >= NECK_L + 2 && x <= NECK_R - 2 && y >= NECK_TOP && y < CY);
      if (outer) m = inner ? (y >= sub_top[x] ? M_SUB : y > WATER_Y ? M_WATER : M_AIR) : M_GLASS;
      if (y >= NECK_TOP - 3 && y < NECK_TOP && x >= NECK_L - 2 && x <= NECK_R + 2) m = M_GLASS;  // lip
      if (x >= NECK_L + 3 && x <= NECK_R - 3 && y >= 10 && y < 30) m = M_CORK;
      mask[y * W + x] = m;
    }
  // raw (unlit) colours for everything that is not water
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint32_t h = hash(x * 7919 + y * 104729);
      uint16_t wall = mix(rgb(150, 140, 128), rgb(118, 110, 104), y / (float) DESK_Y);
      if ((x / 2) % 9 == 0) wall = shade(wall, 244);  // faint wallpaper stripe
      uint16_t desk = rgb(132, 88, 54);
      if (y >= DESK_Y) {
        int plank = (y - DESK_Y) < 14 ? 0 : 1;
        desk = plank ? rgb(120, 80, 50) : rgb(140, 94, 58);
        if (y == DESK_Y) desk = rgb(170, 120, 78);
        if (y == DESK_Y + 14) desk = rgb(80, 52, 34);
        if (((x + (int) (4 * sinf(y * 0.7f))) / 5 + plank * 3) % 7 == 0) desk = shade(desk, 225);
      }
      uint16_t back = y >= DESK_Y ? desk : wall;
      uint16_t c = back;
      switch (mask[y * W + x]) {
        case M_GLASS: c = mix(back, rgb(190, 225, 220), 0.45f); break;
        case M_AIR: c = mix(back, rgb(170, 200, 200), 0.18f); break;
        case M_CORK: {
          c = (h & 7) == 0 ? rgb(150, 110, 70) : (h & 7) == 1 ? rgb(210, 170, 120) : rgb(186, 144, 96);
          if (y == 10) c = rgb(214, 176, 128);
          if (y >= 22) c = mix(c, rgb(170, 200, 200), 0.3f);  // seen through the neck
          break;
        }
        case M_SUB: {
          int d = y - sub_top[x];
          if (d < 3) {
            int p = h % 6;
            c = p < 2 ? rgb(176, 156, 124) : p < 4 ? rgb(140, 124, 100) : p < 5 ? rgb(200, 186, 160) : rgb(110, 110, 112);
          } else {
            c = (h % 11 == 0) ? rgb(150, 140, 126) : mix(rgb(84, 60, 42), rgb(52, 38, 28), std::min(1.0f, d / 12.0f));
            if (h % 23 == 0) c = rgb(120, 96, 70);
          }
          break;
        }
        default: break;
      }
      raw[y * W + x] = c;
    }
  // shadow under the jar
  for (int y = DESK_Y; y < H; y++)
    for (int x = 0; x < W; x++) {
      float dx = (x - CX - 6) / 64.0f, dy = (y - 138) / 9.0f;
      if (dx * dx + dy * dy < 1 && mask[y * W + x] == M_OUT) raw[y * W + x] = shade(raw[y * W + x], 170);
    }
  // a stone on the substrate
  for (int y = -6; y <= 2; y++)
    for (int x = -8; x <= 8; x++)
      if (x * x * 36 + y * y * 64 <= 36 * 64) {
        int px_ = 122 + x, py = sub_top[122] + y;
        if (M(px_, py) == M_WATER || M(px_, py) == M_SUB) {
          mask[py * W + px_] = M_SUB;
          raw[py * W + px_] = mix(rgb(150, 150, 156), rgb(80, 80, 90), (y + 6) / 8.0f);
        }
      }
  for (int x = 114; x <= 130; x++) {  // the stone raises the surface
    for (int y = 0; y < H; y++)
      if (mask[y * W + x] == M_SUB) {
        sub_top[x] = y;
        break;
      }
  }
  // algae sites: left wall top->bottom, substrate left->right, right wall bottom->top
  nsite = 0;
  auto add = [](int x, int y, int nx, int ny) {
    if (nsite < MAXSITE && water(x, y)) sites[nsite++] = {(uint8_t) x, (uint8_t) y, (int8_t) nx, (int8_t) ny};
  };
  int lx_bottom = 0, rx_bottom = W - 1;
  for (int y = WATER_Y + 1; y < H; y++) {
    int x = 0;
    while (x < W && M(x, y) != M_WATER && M(x, y) != M_SUB) x++;
    if (x >= W || M(x, y) == M_SUB) break;
    add(x, y, 1, 0);
    lx_bottom = x;
  }
  for (int y = WATER_Y + 1; y < H; y++) {
    int x = W - 1;
    while (x >= 0 && M(x, y) != M_WATER && M(x, y) != M_SUB) x--;
    if (x < 0 || M(x, y) == M_SUB) break;
    rx_bottom = x;
  }
  for (int x = lx_bottom + 1; x < rx_bottom; x++) add(x, sub_top[x] - 1, 0, -1);
  int right_start = nsite;
  for (int y = H - 1; y > WATER_Y; y--) {
    int x = W - 1;
    while (x >= 0 && M(x, y) != M_WATER && M(x, y) != M_SUB) x--;
    if (x < 0 || M(x, y) == M_SUB) continue;
    if (x >= rx_bottom - 1 && y <= sub_top[x] - 1) add(x, y, -1, 0);
  }
  (void) right_start;
}

// Rebuild the lit background when light or water colour changes noticeably.
inline void rebuild_base() {
  float L = light;
  int lv = (int) (L * 16), gv = (int) (green * 20), cv = (int) (cloud * 10);
  int key = lv * 10000 + gv * 100 + cv;
  if (key == base_key) return;
  base_key = key;
  float k = 0.22f + 0.78f * lv / 16.0f;
  int kr = (int) (256 * k * (0.85f + 0.15f * lv / 16.0f)), kg = (int) (256 * k),
      kb = (int) (256 * std::min(1.0f, k * (1.25f - 0.25f * lv / 16.0f)));
  uint16_t row[H];
  float g = std::min(1.0f, green), cl = std::min(1.0f, cloud);
  for (int y = 0; y < H; y++) {
    float t = std::max(0, y - WATER_Y) / 70.0f;
    uint16_t c = mix(rgb(130, 196, 190), rgb(52, 116, 118), t);
    uint16_t gc = mix(rgb(128, 176, 70), rgb(48, 96, 36), t);
    c = mix(c, gc, g * 0.85f);
    c = mix(c, rgb(150, 138, 108), cl * 0.55f);
    row[y] = c;
  }
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int i = y * W + x;
      uint16_t c = mask[i] == M_WATER ? row[y] : raw[i];
      if (mask[i] == M_SUB && g > 0.3f && y - sub_top[x] < 4) c = mix(c, row[y], (g - 0.3f) * 0.5f);
      int r = ((c >> 11) & 31) * kr >> 8, gg = ((c >> 5) & 63) * kg >> 8, b = (c & 31) * kb >> 8;
      base[i] = (std::min(r, 31) << 11) | (std::min(gg, 63) << 5) | std::min(b, 31);
    }
  // window light on the wall by day
  if (lv > 8)
    for (int y = 4; y < 80; y++)
      for (int x = 112 + y / 3; x < 146 + y / 3 && x < W; x++)
        if (mask[y * W + x] == M_OUT) base[y * W + x] = mix(base[y * W + x], rgb(255, 230, 180), (lv - 8) / 8.0f * 0.18f);
  // water surface and glass highlights
  uint16_t surf = shade(rgb(190, 230, 225), (int) (256 * k));
  for (int x = 0; x < W; x++)
    if (M(x, WATER_Y + 1) == M_WATER) base[(WATER_Y + 1) * W + x] = surf;
  int hk = 120 + lv * 8;
  for (int y = 50; y < 112; y++) {
    float u = (y - 50) / 62.0f;
    int x = CX - RX + 6 + (int) (6 * (2 * u - 1) * (2 * u - 1));
    uint16_t c = shade(rgb(235, 250, 250), hk);
    if (M(x, y) != M_OUT) base[y * W + x] = mix(base[y * W + x], c, 0.55f);
    if (y % 3 && M(x + 1, y) != M_OUT) base[y * W + x + 1] = mix(base[y * W + x + 1], c, 0.3f);
  }
  for (int y = 64; y < 84; y++) {
    int x = CX + RX - 7 - (y - 64) / 6;
    if (M(x, y) != M_OUT) base[y * W + x] = mix(base[y * W + x], shade(rgb(235, 250, 250), hk), 0.35f);
  }
  for (int y = NECK_TOP + 2; y < 44; y++) base[y * W + NECK_L + 4] = mix(base[y * W + NECK_L + 4], shade(rgb(235, 250, 250), hk), 0.4f);
}

// ---- persistence -----------------------------------------------------------------------------
inline void save_now() {
  static Save s;
  memset(&s, 0, sizeof(s));
  s.magic = MAGIC;
  s.version = VERSION;
  s.nsite = nsite;
  s.day = day;
  s.sec_today = sec_today;
  s.last_yday = last_yday;
  s.shrimp_gone_s = shrimp_gone_s;
  s.snail_gone_s = snail_gone_s;
  s.nutrients = nutrients;
  s.detritus = detritus;
  s.green = green;
  s.cloud = cloud;
  for (int i = 0; i < NPLANT; i++) s.plant[i] = plant[i];
  memcpy(s.algae, algae, sizeof(algae));
  for (int i = 0; i < MAXSHRIMP; i++) s.shrimp[i] = shrimp[i].r;
  for (int i = 0; i < MAXSNAIL; i++) s.snail[i] = snails[i].r;
  pref.save(&s);
  last_save = esphome::millis();
  dirty = false;
}
inline bool finite_in(float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; }
inline void place_shrimp(Shrimp &s) {
  int k = rnd() % nsite;
  s.x = sites[k].x + sites[k].nx * 2;
  s.y = sites[k].y + sites[k].ny * 2;
  s.tx = s.x, s.ty = s.y;
  s.site = k;
  s.face = (rnd() & 1) ? 1 : -1;
  s.st = SH_IDLE;
  s.until = 0;
  s.bob = 0;
}
inline bool load() {
  static Save s;
  if (!pref.load(&s) || s.magic != MAGIC || s.version != VERSION || s.nsite != nsite) return false;
  if (!finite_in(s.nutrients, 0, 3000) || !finite_in(s.detritus, 0, 3000) || !finite_in(s.green, 0, 1) ||
      !finite_in(s.cloud, 0, 1) || s.day > 100000)
    return false;
  for (int i = 0; i < NPLANT; i++)
    if (!finite_in(s.plant[i], 0, 1)) return false;
  nutrients = s.nutrients, detritus = s.detritus, green = s.green, cloud = s.cloud;
  day = std::max<uint32_t>(1, s.day);
  sec_today = s.sec_today % 86400;
  last_yday = s.last_yday;
  shrimp_gone_s = s.shrimp_gone_s, snail_gone_s = s.snail_gone_s;
  for (int i = 0; i < NPLANT; i++) plant[i] = s.plant[i];
  for (int i = 0; i < MAXSITE; i++) algae[i] = std::min<uint8_t>(15, s.algae[i]);
  for (int i = 0; i < MAXSHRIMP; i++) {
    shrimp[i].r = s.shrimp[i];
    ShrimpRec &r = shrimp[i].r;
    if (r.alive && (!finite_in(r.energy, 0, 100) || r.life_s == 0)) r.alive = 0;
    if (r.alive) place_shrimp(shrimp[i]);
  }
  for (int i = 0; i < MAXSNAIL; i++) {
    snails[i].r = s.snail[i];
    SnailRec &r = snails[i].r;
    if (r.alive && (!finite_in(r.energy, 0, 100) || r.site >= nsite || r.egg_site >= nsite)) r.alive = 0;
    snails[i].move = 0;
    snails[i].dir = (rnd() & 1) ? 1 : -1;
  }
  return true;
}

// ---- population ------------------------------------------------------------------------------
inline int add_shrimp(uint32_t age, float energy, float x = -1, float y = -1) {
  for (int i = 0; i < MAXSHRIMP; i++) {
    Shrimp &s = shrimp[i];
    if (s.r.alive) continue;
    memset(&s, 0, sizeof(s));
    s.r.alive = 1;
    s.r.female = rnd() & 1;
    s.r.age_s = age;
    s.r.life_s = 12 * 86400 + rnd() % (8 * 86400);
    s.r.energy = energy;
    s.r.tint = rnd() % 4;
    place_shrimp(s);
    if (x >= 0) s.x = s.tx = x, s.y = s.ty = y;
    return i;
  }
  return -1;
}
inline int add_snail(uint32_t age, int site) {
  for (int i = 0; i < MAXSNAIL; i++) {
    Snail &s = snails[i];
    if (s.r.alive) continue;
    memset(&s, 0, sizeof(s));
    s.r.alive = 1;
    s.r.age_s = age;
    s.r.life_s = 20 * 86400 + rnd() % (15 * 86400);
    s.r.energy = 70;
    s.r.site = site;
    s.dir = (rnd() & 1) ? 1 : -1;
    return i;
  }
  return -1;
}
inline void fresh_start() {
  for (auto &s : shrimp) s.r.alive = 0;
  for (auto &s : snails) s.r.alive = 0;
  for (int i = 0; i < MAXSITE; i++) algae[i] = 0;
  // patches of algae
  for (int p = 0; p < 9; p++) {
    int c = rnd() % nsite, len = irange(6, 20);
    for (int k = -len / 2; k < len / 2; k++)
      if (c + k >= 0 && c + k < nsite) algae[c + k] = irange(3, 9);
  }
  nutrients = 350, detritus = 150, green = 0.04f, cloud = 0;
  for (int i = 0; i < NPLANT; i++) plant[i] = frange(0.3f, 0.5f);
  for (int k = 0; k < 10; k++) add_shrimp(k < 6 ? SHRIMP_ADULT + rnd() % (4 * 86400) : rnd() % SHRIMP_ADULT, 70);
  for (int k = 0; k < 3; k++) add_snail(SNAIL_ADULT + rnd() % (5 * 86400), rnd() % nsite);
  day = 1;
  sec_today = 0;
  last_yday = -1;
}

// ---- simulation ------------------------------------------------------------------------------
inline int find_food(const Shrimp &s) {
  int best = -1;
  float bs = 0;
  for (int k = 0; k < 14; k++) {
    int i = rnd() % nsite;
    if (algae[i] < 2) continue;  // a thin film is left alone
    float dx = sites[i].x - s.x, dy = sites[i].y - s.y;
    float sc = algae[i] / (20.0f + sqrtf(dx * dx + dy * dy));
    if (sc > bs) bs = sc, best = i;
  }
  return best;
}
inline void go_to(Shrimp &s, int site) {
  s.site = site;
  s.tx = sites[site].x + sites[site].nx * 2;
  s.ty = sites[site].y + sites[site].ny * 2;
  s.st = SH_MOVE;
}

// Every 10 s: algae growth and dieback, nutrients, green water, plants.
// Mass is conserved in algae units: free nutrients <-> algae, green water, plants -> detritus -> nutrients.
static const float GREEN_UNITS = 400, PLANT_UNITS = 100;
inline void ecology(float dt_h) {
  float flash = active(flash_until) ? 0.6f : 0;
  float L = std::min(1.2f, light + flash);
  float Leff = L * (1 - 0.6f * green);
  float nf = nutrients / (nutrients + 150);
  int total = 0;
  for (int i = 0; i < nsite; i++) total += algae[i];
  float cover = total / (15.0f * nsite);
  // growth: spreads from existing algae, now and then a new spot
  growth_acc += 600 * dt_h * Leff * nf;
  while (growth_acc >= 1) {
    growth_acc -= 1;
    int i = rnd() % nsite;
    bool near = algae[i] || (i > 0 && algae[i - 1]) || (i + 1 < nsite && algae[i + 1]);
    if ((near || rnd() % 40 == 0) && algae[i] < 15 && nutrients >= 1) {
      algae[i]++;
      nutrients -= 1;
    }
  }
  // dieback, mostly at night
  dieback_acc += (L < 0.1f ? 30 : 8) * dt_h * (0.3f + cover);
  while (dieback_acc >= 1) {
    dieback_acc -= 1;
    int i = rnd() % nsite;
    if (algae[i]) algae[i]--, detritus += 1;
  }
  // bacteria turn detritus into nutrients
  float m = detritus * 0.03f * dt_h;
  detritus -= m;
  nutrients += m;
  // green water blooms on spare nutrients and heavy algae, and settles out slowly
  float gu = green * GREEN_UNITS;
  float bloom = (40 * L * std::max(0.0f, (nutrients - 250) / 250) + 30 * L * cover * cover) * dt_h;
  bloom = std::min(bloom, nutrients);
  float settle = 0.04f * gu * dt_h;
  gu += bloom - settle;
  nutrients -= bloom;
  detritus += settle;
  green = std::clamp(gu / GREEN_UNITS, 0.0f, 1.0f);
  cloud *= expf(-dt_h / 0.25f);
  // plants
  for (int p = 0; p < NPLANT; p++) {
    float g = std::min(nutrients, 3 * Leff * nf * (1 - plant[p]) * dt_h);
    plant[p] += g / PLANT_UNITS;
    nutrients -= g;
    if (plant[p] > 0.6f && rnd() % 2000 == 0) {  // drops a leaf
      plant[p] -= 0.03f;
      detritus += 0.03f * PLANT_UNITS;
    }
  }
  nutrients = std::clamp(nutrients, 0.0f, 1200.0f);
  detritus = std::clamp(detritus, 0.0f, 3000.0f);
}

// Every second: shrimp and snail life.
inline void life_second() {
  bool any_male = false;
  for (auto &s : shrimp)
    if (s.r.alive && !s.r.female && s.r.age_s >= SHRIMP_ADULT) any_male = true;
  int ns = std::max(1, count_shrimp());
  int total = 0;
  for (int i = 0; i < nsite; i++) total += algae[i];
  float cover = total / (15.0f * nsite);
  for (int i = 0; i < MAXSHRIMP; i++) {
    Shrimp &s = shrimp[i];
    ShrimpRec &r = s.r;
    if (!r.alive) continue;
    r.age_s++;
    bool juv = r.age_s < SHRIMP_ADULT;
    r.energy -= (r.berried_s ? 6.0f : juv ? 2.5f : 4.0f) / 3600;
    r.energy += 24.0f / 3600 / ns;  // biofilm on every surface, shared by all
    if (s.st == SH_GRAZE && s.site >= 0 && rnd() % 60 == 0) {
      if (algae[s.site] >= 2) {
        algae[s.site]--;
        r.energy += 0.5f;
        detritus += 0.6f;  // waste
        nutrients += 0.4f;
      } else if (sites[s.site].ny < 0 && detritus > 30) {  // scavenge on the bottom
        detritus -= 1;
        nutrients += 1;
        r.energy += 0.4f;
      }
    }
    r.energy = std::min(100.0f, r.energy);
    if (r.berried_s) {
      if (++r.berried_s >= BERRY_S) {
        int n = irange(2, 5);
        for (int k = 0; k < n && count_shrimp() < MAXSHRIMP; k++) add_shrimp(0, 55, s.x + frange(-3, 3), s.y);
        r.berried_s = 0;
        r.energy -= 15;
        dirty = true;
      }
    } else if (r.female && !juv && r.energy > 80 && cover > 0.2f && any_male && ns < MAXSHRIMP - 3 &&
               rnd() % (8 * 3600) == 0) {
      r.berried_s = 1;
    }
    bool dead = r.energy <= 0 || r.age_s >= r.life_s;
    if (!dead && light < 0.05f && green > 0.6f && rnd() % 1000000 < (uint32_t) (40 * (green - 0.6f)))
      dead = true;  // the green jar runs out of oxygen at night
    if (dead) {
      r.alive = 0;
      detritus += 6;
      dirty = true;
    }
  }
  for (auto &sn : snails) {
    SnailRec &r = sn.r;
    if (!r.alive) continue;
    if (r.shell) {
      if (rnd() % 3600 == 0 && --r.shell == 0) r.alive = 0, detritus += 4;
      continue;
    }
    r.age_s++;
    r.energy -= 1.5f / 3600;
    if (rnd() % 600 == 0) {
      if (detritus > 1) detritus -= 1, r.energy += 1.2f, nutrients += 1;
      else if (algae[r.site] >= 2) algae[r.site]--, r.energy += 0.8f, nutrients += 1;
    }
    r.energy = std::min(100.0f, r.energy);
    if (r.egg_s) {
      if (++r.egg_s >= SNAIL_EGG_S) {
        int n = irange(1, 2);
        for (int k = 0; k < n; k++) add_snail(0, r.egg_site);
        r.egg_s = 0;
        dirty = true;
      }
    } else if (r.age_s >= SNAIL_ADULT && r.energy > 70 && detritus > 40 && count_snails() < MAXSNAIL - 1 && rnd() % (30 * 3600) == 0) {
      r.egg_s = 1;
      r.egg_site = r.site;
      r.energy -= 10;
    }
    if (r.energy <= 0 || r.age_s >= r.life_s) {
      r.shell = 12;  // the empty shell stays for about 12 hours
      dirty = true;
    }
  }
  // a sealed jar keeps surprises: hidden eggs in the moss
  if (count_shrimp() == 0) {
    if (++shrimp_gone_s > 48 * 3600) {
      for (int k = 0; k < 2; k++) {
        int i = add_shrimp(0, 60, 92, sub_top[92] - 6);
        if (i >= 0) shrimp[i].r.female = k;
      }
      shrimp_gone_s = 0;
      dirty = true;
    }
  } else {
    shrimp_gone_s = 0;
  }
  if (count_snails() == 0) {
    bool shells = false;
    for (auto &sn : snails) shells |= sn.r.alive && sn.r.shell;
    if (++snail_gone_s > 72 * 3600 && !shells) {
      add_snail(0, nsite / 2);
      snail_gone_s = 0;
      dirty = true;
    }
  } else {
    snail_gone_s = 0;
  }
  // day counter: from the clock, or a day of uptime without it
  if (clock_ok) {
    if (last_yday < 0) last_yday = yday;
    else if (yday != last_yday) {
      last_yday = yday;
      day++;
      dirty = true;
    }
  } else if (++sec_today >= 86400) {
    sec_today = 0;
    day++;
  }
}

inline void tick_second() {
  light = daylight();
  life_second();
  static int ec = 0;
  if (++ec >= 10) {
    ec = 0;
    ecology(10 / 3600.0f);
  }
  uint32_t now = esphome::millis();
  if (now - last_save > 5 * 60 * 1000 || (dirty && now - last_save > 60 * 1000)) save_now();
}

// ---- motion ----------------------------------------------------------------------------------
inline void stir() {
  shake_until = esphome::millis() + 700;
  float moved = detritus * 0.08f;
  detritus -= moved;
  nutrients += moved;
  cloud = std::min(1.0f, cloud + 0.35f);
  int n = std::min(48, 12 + (int) (detritus * 0.15f));
  for (int k = 0; k < n; k++) {
    Mote &m = motes[k];
    int x = irange(CX - RX + 6, CX + RX - 6);
    m = {(float) x, (float) sub_top[x] - 1, -frange(0.3f, 1.2f), true};
  }
  for (auto &s : shrimp)
    if (s.r.alive) s.st = SH_DART, s.until = esphome::millis() + 1200;
}
inline void move_shrimp(Shrimp &s, uint32_t now) {
  bool night = light < 0.08f;
  bool juvenile = s.r.age_s < SHRIMP_ADULT;
  switch (s.st) {
    case SH_IDLE: {
      int f = -1;
      if (s.r.energy < 96) f = find_food(s);
      if (f < 0 && s.r.energy < 96 && detritus > 30 && rnd() % 3 == 0) {
        int x = irange(CX - RX + 10, CX + RX - 10);
        for (int i = 0; i < nsite; i++)
          if (sites[i].ny < 0 && sites[i].x == x) f = i;
      }
      if (night && rnd() % 2) {
        // rest on a plant or the moss
        int p = rnd() % (NPLANT + 1);
        s.tx = p < NPLANT ? PLANT_X[p] + frange(-2, 2) : 92 + frange(-4, 4);
        s.ty = p < NPLANT ? sub_top[PLANT_X[p]] - 4 - plant[p] * 40 * frand() : sub_top[92] - 9;
        s.site = -1;
        s.st = SH_MOVE;
      } else if (f < 0) {
        f = rnd() % nsite;
      }
      if (s.st != SH_MOVE) go_to(s, f);
      break;
    }
    case SH_MOVE: {
      float dx = s.tx - s.x, dy = s.ty - s.y, d = sqrtf(dx * dx + dy * dy);
      float sp = (juvenile ? 0.16f : 0.24f) * (night ? 0.5f : 1.0f);
      if (d < sp + 0.1f) {
        s.x = s.tx, s.y = s.ty;
        s.st = s.site >= 0 ? SH_GRAZE : SH_REST;
        s.until = now + (s.site >= 0 ? irange(8000, 30000) : irange(20000, 90000));
      } else {
        s.x += dx / d * sp;
        s.y += dy / d * sp + sinf(s.bob) * 0.05f;
        s.bob += 0.3f;
        if (std::fabs(dx) > 0.3f) s.face = dx > 0 ? 1 : -1;
      }
      break;
    }
    case SH_GRAZE:
      s.bob += 0.4f;
      if ((int32_t) (now - s.until) >= 0 || (s.site >= 0 && algae[s.site] < 2 && rnd() % 200 == 0) ||
          (s.r.energy >= 99 && rnd() % 100 == 0))
        s.st = SH_IDLE;
      break;
    case SH_REST:
      if ((int32_t) (now - s.until) >= 0) s.st = SH_IDLE;
      break;
    case SH_DART: {
      s.x += frange(-1.2f, 1.2f);
      s.y += frange(-1.0f, 0.6f);
      if ((int32_t) (now - s.until) >= 0) s.st = SH_IDLE;
      break;
    }
  }
  // stay in the water
  if (!water((int) s.x, (int) s.y)) {
    float dx = CX - s.x, dy = (CY + 10) - s.y, d = sqrtf(dx * dx + dy * dy) + 0.01f;
    s.x += dx / d, s.y += dy / d;
    if (s.st == SH_DART) s.st = SH_IDLE;
  }
}
inline void step(uint32_t now) {
  for (auto &s : shrimp)
    if (s.r.alive) move_shrimp(s, now);
  for (auto &sn : snails) {
    if (!sn.r.alive || sn.r.shell) continue;
    float sp = sn.r.age_s < SNAIL_ADULT ? 0.006f : 0.01f;
    if (light < 0.08f) sp *= 0.5f;
    sn.move += sp;
    if (sn.move >= 1) {
      sn.move = 0;
      int nx = (int) sn.r.site + sn.dir;
      if (nx < 0 || nx >= nsite || rnd() % 150 == 0) sn.dir = -sn.dir;
      else sn.r.site = nx;
    }
  }
  for (auto &m : motes)
    if (m.live) {
      m.y += m.vy;
      m.vy = std::min(0.12f, m.vy + 0.02f);
      m.x += frange(-0.3f, 0.3f);
      if (!water((int) m.x, (int) m.y) && m.vy > 0) m.live = false;
      if (m.y < WATER_Y + 2) m.vy = 0.05f;
    }
  // oxygen bubbles from the plants in bright light
  float L = light + (active(flash_until) ? 0.6f : 0);
  if (L > 0.5f && rnd() % 40 == 0)
    for (auto &b : bubbles)
      if (!b.live) {
        int p = rnd() % NPLANT;
        b = {(float) PLANT_X[p] + frange(-3, 3), (float) sub_top[PLANT_X[p]] - 6 - plant[p] * 40 * frand(), -0.3f, true};
        break;
      }
  for (auto &b : bubbles)
    if (b.live) {
      b.y += b.vy;
      b.x += frange(-0.15f, 0.15f);
      if (b.y < WATER_Y + 2) b.live = false;
    }
}

// ---- drawing ---------------------------------------------------------------------------------
inline void draw_algae(int lk) {
  uint16_t a1 = shade(rgb(96, 170, 70), lk), a2 = shade(rgb(52, 120, 40), lk), hair = shade(rgb(120, 190, 80), lk);
  for (int i = 0; i < nsite; i++) {
    int lv = algae[i];
    if (!lv) continue;
    const Site &s = sites[i];
    int x = s.x, y = s.y;
    uint16_t c = lv > 8 ? a2 : a1;
    buf[y * W + x] = mix(buf[y * W + x], c, std::min(1.0f, 0.25f + lv / 12.0f));
    if (lv > 6) put(x + s.nx, y + s.ny, mix(get(x + s.nx, y + s.ny), a1, (lv - 6) / 12.0f));
    if (lv > 11 && (hash(i) & 1)) put(x + s.nx * 2 - s.ny * ((i & 2) - 1), y + s.ny * 2, hair);
  }
}
inline void draw_plants(int lk) {
  uint16_t stem = shade(rgb(60, 120, 50), lk), leaf = shade(rgb(90, 170, 70), lk), leaf2 = shade(rgb(140, 200, 90), lk),
           tip = shade(rgb(200, 120, 90), lk);
  for (int p = 0; p < NPLANT; p++) {
    int x0 = PLANT_X[p], base_y = sub_top[x0], hgt = 6 + (int) (plant[p] * 44);
    for (int t = 0; t < hgt; t++) {
      int x = x0 + (int) (sinf(t * 0.12f + p) * 1.5f), y = base_y - t;
      put(x, y, stem);
      if (t % 4 == 2) {
        bool top = t > hgt - 6;
        put(x - 1, y, top ? tip : leaf);
        put(x - 2, y + 1, top ? tip : leaf2);
        put(x + 1, y, top ? tip : leaf);
        put(x + 2, y + 1, top ? tip : leaf2);
      }
    }
  }
  // moss ball
  int mx = 92, my = sub_top[92] - 4;
  for (int j = -4; j <= 4; j++)
    for (int i = -5; i <= 5; i++)
      if (i * i * 16 + j * j * 25 <= 400) {
        uint32_t h = hash(i * 31 + j * 7 + 5);
        uint16_t c = (h & 3) == 0 ? rgb(40, 96, 40) : (h & 3) == 1 ? rgb(70, 140, 60) : rgb(56, 120, 50);
        if (j < -2) c = mix(c, rgb(110, 170, 80), 0.3f);
        put(mx + i, my + j, shade(c, lk));
      }
}
inline void draw_detritus(int lk) {
  int n = std::min(80, (int) (detritus * 0.25f));
  uint16_t d1 = shade(rgb(70, 50, 30), lk), d2 = shade(rgb(100, 76, 46), lk);
  for (int k = 0; k < n; k++) {
    uint32_t h = hash(k * 2654435761u + 17);
    int x = CX - RX + 6 + h % (2 * RX - 12);
    int y = sub_top[x] - 1 + (int) ((h >> 12) % 3);
    if (M(x, y) == M_OUT || M(x, y) == M_GLASS) continue;
    put(x, y, (h >> 20) & 1 ? d1 : d2);
  }
  uint16_t mc = shade(rgb(120, 96, 66), lk);
  for (auto &m : motes)
    if (m.live) put((int) m.x, (int) m.y, mc);
}
inline void draw_snail(const Snail &sn, int lk) {
  const Site &s = sites[sn.r.site];
  int x = s.x + s.nx * 2, y = s.y + s.ny * 2;
  bool baby = sn.r.age_s < SNAIL_ADULT;
  uint16_t shell = sn.r.shell ? shade(rgb(214, 196, 170), lk) : shade(rgb(176, 70, 46), lk);
  uint16_t dark = sn.r.shell ? shade(rgb(150, 130, 110), lk) : shade(rgb(110, 40, 28), lk);
  uint16_t foot = shade(rgb(200, 120, 100), lk);
  if (baby) {
    put(x, y, shell);
    put(x + 1, y, dark);
    return;
  }
  // ramshorn: a disc with a spiral, foot along the surface
  for (int j = -2; j <= 1; j++)
    for (int i = -2; i <= 1; i++)
      if (!((i == -2 || i == 1) && (j == -2 || j == 1))) put(x + i, y + j, shell);
  put(x - 1, y - 1, dark);
  put(x, y, dark);
  if (!sn.r.shell) {
    int fx = s.ny ? sn.dir : 0, fy = s.ny ? 0 : sn.dir;
    put(x + fx * 2 - s.nx, y + fy * 2 - s.ny + (s.ny ? 2 : 0), foot);
    put(x + fx * 3 - s.nx, y + fy * 3 - s.ny + (s.ny ? 2 : 0), foot);
  }
}
inline void draw_shrimp(const Shrimp &s, int lk) {
  static const uint32_t TINT[4] = {0xd8303a, 0xe84a3c, 0xc02848, 0xb86a50};
  bool juv = s.r.age_s < SHRIMP_ADULT;
  int x = (int) roundf(s.x), y = (int) roundf(s.y), f = s.face;
  uint16_t body = hex(TINT[s.r.tint & 3]);
  if (juv) body = mix(body, rgb(220, 200, 190), 0.5f);
  body = shade(body, lk);
  uint16_t dark = shade(body, 170), pale = shade(rgb(240, 200, 190), lk), eye = rgb(10, 10, 10);
  int peck = (s.st == SH_GRAZE && sinf(s.bob) > 0.3f) ? 1 : 0;
  if (juv) {
    put(x, y, body);
    put(x - f, y, body);
    put(x + f, y + peck, eye);
    return;
  }
  // tail at -2, head at +2 (in facing direction)
  put(x - 3 * f, y + 1, dark);  // tail fan
  put(x - 2 * f, y, body);
  put(x - f, y, body);
  put(x, y, body);
  put(x + f, y + peck, body);
  put(x + 2 * f, y + peck, body);
  put(x - f, y - 1, dark);  // arched back
  put(x, y - 1, dark);
  put(x + f, y - 1 + peck, eye);
  put(x + 3 * f, y - 1 + peck, pale);  // antennae
  put(x + 4 * f, y - 2 + peck, pale);
  int leg = ((int) (s.bob * 2)) & 1;
  put(x - leg * f, y + 1, dark);
  put(x + (1 + leg) * f, y + 1, dark);
  if (s.r.berried_s) put(x - f, y + 1, shade(rgb(240, 200, 60), lk)), put(x, y + 1, shade(rgb(250, 220, 80), lk));
}

inline void draw() {
  uint32_t now = esphome::millis();
  rebuild_base();
  // the shake moves the whole jar a pixel side to side
  int sx = active(shake_until) ? ((frame_no / 2) & 1 ? 1 : -1) : 0;
  if (!sx) memcpy(buf, base, W * H * 2);
  else
    for (int y = 0; y < H; y++) {
      uint16_t *d = buf + y * W;
      const uint16_t *s = base + y * W;
      if (y >= DESK_Y + 16) memcpy(d, s, W * 2);
      else if (sx > 0) memcpy(d + 1, s, (W - 1) * 2), d[0] = s[0];
      else memcpy(d, s + 1, (W - 1) * 2), d[W - 1] = s[W - 1];
    }
  int lk = lit();
  // surface glints
  uint16_t gl = shade(rgb(230, 250, 245), 120 + (int) (light * 136));
  for (int k = 0; k < 5; k++) {
    int x = CX - 40 + (int) ((hash(k * 31) % 80 + frame_no / 6 * (k & 1 ? 1 : -1) + 800) % 80);
    if (water(x, WATER_Y + 1)) put(x, WATER_Y + 1, gl);
  }
  draw_algae(lk);
  draw_detritus(lk);
  draw_plants(lk);
  for (auto &sn : snails)
    if (sn.r.alive) draw_snail(sn, lk);
  for (auto &sn : snails)
    if (sn.r.alive && sn.r.egg_s) {  // clutch of eggs on the glass
      const Site &s = sites[sn.r.egg_site];
      put(s.x + s.nx, s.y + s.ny, shade(rgb(230, 220, 170), lk));
      put(s.x + s.nx, s.y + s.ny + 1, shade(rgb(210, 200, 150), lk));
    }
  for (auto &s : shrimp)
    if (s.r.alive) draw_shrimp(s, lk);
  uint16_t bc = shade(rgb(220, 250, 250), lk);
  for (auto &b : bubbles)
    if (b.live) put((int) b.x, (int) b.y, bc);
  // flash of light: a beam from the top left, fading
  if (active(flash_until)) {
    int32_t left = (int32_t) (flash_until - now);
    int a = left * 60 / 4000;
    for (int y = WATER_Y - 20; y < 130; y++)
      for (int x = 20 + (y - 30) / 3; x < 70 + (y - 30) / 2 && x < W; x++)
        if (M(x, y) == M_WATER || M(x, y) == M_AIR) add_light(x, y, a, a, a * 3 / 4);
  }
  if (show_stats) {
    char s[48];
    snprintf(s, sizeof s, "SHRIMP %d  SNAILS %d  DAY %u", count_shrimp(), count_snails(), (unsigned) day);
    if (text_width(s) > W - 8)
      snprintf(s, sizeof s, "SHRIMP %d SNAILS %d DAY %u", count_shrimp(), count_snails(), (unsigned) day);
    label(W / 2, 148, s);
  }
}

// ---- entry points ----------------------------------------------------------------------------
inline void set_time(int h, int m, int doy) {
  hour = h, minute = m, yday = doy;
  clock_ok = true;
}
inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(0xEC051001u);
  make_scene();
  for (auto &m : motes) m.live = false;
  for (auto &b : bubbles) b.live = false;
  if (!load()) {
    fresh_start();
    save_now();
  }
  light = daylight();
  last_sec = last_save = esphome::millis();
}
inline void frame() {
  uint32_t now = esphome::millis();
  frame_no++;
  switch (poll()) {
    case TAP:
      flash_until = now + 4000;
      for (auto &s : shrimp)
        if (s.r.alive && s.st == SH_REST) s.st = SH_IDLE;
      break;
    case HOLD: stir(); break;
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

}  // namespace ecosystem
