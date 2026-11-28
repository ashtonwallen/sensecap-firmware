// Ice Out: five lakes through the ice season, each drawn from its own ice.
// Still camera on the shore looking across the lake to its own skyline: Sebago and the White Mountains, Moosehead
// and Mount Kineo, Rangeley and Saddleback, Champlain and the Adirondacks, Superior with a sandstone cliff of ice
// caves and the ore boats. The lake follows the season: open water and loons; skim ice creeping out from the
// shores and sea smoke on bitter mornings; first safe ice and one angler; then the shack village with stove smoke
// and lit windows, sled tracks, a pressure ridge, a pickup once the ice will carry it, a derby weekend; late in
// the winter grey candled ice and meltwater with the shacks hauled off; the ice letting go of the shore, a lead
// opening and the wind herding the floes onto the lee shore; and ice-out day, when the marker on the ice goes
// through and the first canoe goes in. Real sun, moon, stars, cloud, snow and wind.
// Strip: ice thickness and cover, what the ice will carry, air temperature, days of ice and ice-in against the
// typical date, days to the typical ice-out.
// Touch: tap or swipe sideways for the next / previous lake; swipe up for this winter's chart (ice thickness and
// temperature with typical and record dates); swipe up again for the map of the lakes; swipe down goes back.
// Drawn at 240x240, shown at 2x (vista.h, pixels.h; no LVGL). Data from companion/sensecap/iceout.py through the
// set_iceout action, tab-separated lines:
//   sky  unix_time moon_phase
//   lk   id name kind lat lon sun_el sun_az moon_el moon_az month doy temp_c wind_ms wdir cloud wcode snow_cm stage
//        ice_cm frac cover_pct cover_src ice_in_doy ice_days out_doy typ_in_doy typ_in_src typ_out_doy early_doy
//        early_year late_doy late_year derby ship steam water_c weekend hour weather_text
//   h1 / h2 / h3  id text      ih / tm / cv / ca  id v,v,...  (one a day from 1 October)
// Thickness is an estimate from a degree-day model (EST) except where the strip says otherwise.
#pragma once

#include "vista.h"

#pragma GCC push_options
#pragma GCC optimize("O2")

namespace iceout {
using namespace vista;
using vista::lerp;   // esphome has a lerp of its own

#include "iceout_map.h"

// ---- constants and state ---------------------------------------------------------------------------------
static const int HZ = 84, NEAR = 170, ND = 250, MAXL = 6, SLICES = 19;
static const float IN = 2.54f;

struct Lake {
  std::string id, name, text, h1, h2, h3;
  char kind = 'M', stage = 'O', csrc = 'E', insrc = 'E';
  float lat = 0, lon = 0, sun_el = NAN, sun_az = NAN, moon_el = NAN, moon_az = NAN, temp = NAN, wind = NAN, wdir = NAN,
        cloud = NAN, wcode = NAN, snow = NAN, ice = 0, frac = 0, cover = NAN, in_doy = NAN, ice_days = NAN, out_doy = NAN,
        typ_in = NAN, typ_out = NAN, early = NAN, early_y = NAN, late = NAN, late_y = NAN, water = NAN;
  int month = 1, doy = 1, ship = 0, hour = 12, slot = 0, n_days = 0;
  bool derby = false, steam = false, weekend = false;
  uint32_t rx = 0;
};
inline std::vector<Lake> lakes;
inline int16_t *series = nullptr;   // per lake: ice cm, temp tenths, cover, mean cover; ND each (PSRAM)
inline int16_t *ser(const Lake &l, int which) { return series + (l.slot * 4 + which) * ND; }
inline std::string sel_id = "sebago";
inline uint32_t rx_ms = 0, last_ms = 0, frame_no = 0;
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0, view = 0;   // 0 the lake, 1 chart, 2 map

struct Look {
  Light L;
  char kind = 'M', stage = 'O';
  float head = 80, ice = 0, frac = 0, snow = 0, wind = 3, cross = 0.3f, toward = 0, temp = 5, cover = 0.2f, cover_pct = 0;
  int precip = 0, month = 7, shacks = 0, ship = 0, hour = 12;
  bool truck = false, sleds = false, angler = false, derby = false, marker = false, steam = false, stove = false,
       ridge = false, weekend = false;
  int hzr = 200, hzg = 210, hzb = 225;
};
inline Look look;
inline uint16_t *scene = nullptr, *back = nullptr, *mapbg = nullptr;
inline int16_t far_y[W], shore_y[W], near_y[W], cliff_y[W];
inline int part = 0;
inline bool restart = true, map_dirty = true;
inline float t_s = 0, cloud_x = 0;
inline bool ready = false, built = false;   // buffers allocated; a whole scene drawn
inline bool ensure();

inline Lake *selected() {
  for (auto &l : lakes)
    if (l.id == sel_id) return &l;
  return lakes.empty() ? nullptr : &lakes[0];
}
inline float in_of(float cm) { return cm / IN; }
// What the ice will carry (new clear ice; the usual guidance). Index 0..4.
inline int safe_tier(float cm) {
  float in = in_of(cm);
  return in < 4 ? 0 : in < 5 ? 1 : in < 8 ? 2 : in < 12 ? 3 : 4;
}
static const char *const SAFE[] = {"STAY OFF", "FOOT ONLY", "SNOWMOBILES", "CARS", "TRUCKS"};
static const int SAFE_IN[] = {0, 4, 5, 8, 12};

// ---- look from the readings ----------------------------------------------------------------------------------
inline void update_look() {
  Lake *p = selected();
  Look &K = look;
  Light &L = K.L;
  K.kind = p ? p->kind : 'S';
  K.stage = p ? p->stage : 'O';
  K.head = K.kind == 'S' ? 320 : K.kind == 'M' ? 80 : K.kind == 'R' ? 140 : K.kind == 'C' ? 270 : 330;
  L.sun_el = p ? nz(p->sun_el, 30) : 30, L.sun_az = p ? nz(p->sun_az, 200) : 200;
  L.moon_el = p ? nz(p->moon_el, -20) : -20, L.moon_az = p ? nz(p->moon_az, 0) : 0;
  if (!p) clock_sun(L, clock_ok, clock_h, clock_m);
  K.month = p ? p->month : 7, K.hour = p ? p->hour : 12;
  K.cover = L.cover = p ? clampf(nz(p->cloud, 20) / 100, 0, 1) : 0.2f;
  K.temp = p ? nz(p->temp, 5) : 5;
  K.ice = p ? p->ice : 0, K.frac = p ? clampf(p->frac, 0, 1) : 0;
  K.cover_pct = p ? nz(p->cover, K.frac * 100) : 0;
  K.snow = clampf((p ? nz(p->snow, 0) : 0) / 8.0f, 0, 1);
  int code = p ? (int) nz(p->wcode, 0) : 0;
  bool snowing = (code >= 71 && code <= 77) || code == 85 || code == 86;
  bool rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82) || code >= 95;
  K.precip = snowing ? 2 : rain ? 1 : 0;
  K.wind = p ? nz(p->wind, 3) : 3;
  float wdir = p ? nz(p->wdir, 270) : 270;
  K.cross = -sinf((wdir - K.head) * DEG), K.toward = cosf((wdir - K.head) * DEG);   // wind to screen right; toward the camera
  bool ice = K.stage == 'I';
  int tier = safe_tier(K.ice);
  K.angler = ice && tier >= 1;
  K.shacks = !ice || tier < 2 ? 0 : tier == 2 ? 3 : tier == 3 ? 6 : 10;
  K.sleds = ice && tier >= 2 && K.snow > 0.1f;
  K.truck = ice && tier >= 4;
  K.ridge = ice && K.ice >= 28;
  K.derby = ice && p && p->derby;
  K.weekend = p && p->weekend;
  K.marker = K.stage == 'I' || K.stage == 'L' || K.stage == 'B';
  K.steam = p && p->steam;
  K.stove = K.temp < 4;
  K.ship = p ? p->ship : 0;
  set_light(L);
  float fl = 0.9f * L.l + 0.05f;
  K.hzr = (int) lerp(L.hr, 208 * fl, 0.4f), K.hzg = (int) lerp(L.hg, 216 * fl, 0.4f), K.hzb = (int) lerp(L.hb, 228 * fl, 0.4f);
}

// ---- skylines --------------------------------------------------------------------------------------------------
// Mount Kineo from the west shore: across (u), height, in the same units (after moosehead.h).
static const float KINEO[][2] = {
    {-2.2f, 0.004f}, {-1.8f, 0.012f},  {-1.4f, 0.020f},  {-1.0f, 0.028f},   {-0.8f, 0.036f},  {-0.6f, 0.051f},
    {-0.5f, 0.063f}, {-0.4f, 0.080f},  {-0.36f, 0.092f}, {-0.32f, 0.108f},  {-0.28f, 0.122f}, {-0.24f, 0.130f},
    {-0.20f, 0.134f}, {-0.17f, 0.140f}, {-0.14f, 0.140f}, {-0.12f, 0.135f}, {-0.105f, 0.118f}, {-0.095f, 0.093f},
    {-0.088f, 0.074f}, {-0.075f, 0.062f}, {-0.04f, 0.045f}, {0.0f, 0.032f},  {0.05f, 0.020f},  {0.12f, 0.010f},
    {0.2f, 0.0f},
};
inline float kineo_h(float u) {
  int n = sizeof(KINEO) / sizeof(KINEO[0]);
  if (u <= KINEO[0][0] || u >= KINEO[n - 1][0]) return 0;
  int i = 0;
  while (u > KINEO[i + 1][0]) i++;
  return lerp(KINEO[i][1], KINEO[i + 1][1], (u - KINEO[i][0]) / (KINEO[i + 1][0] - KINEO[i][0]));
}
inline float bump(float x, float c, float w, float h) {
  float d = (x - c) / w;
  return h * expf(-d * d);
}
inline void set_skyline() {
  char k = look.kind;
  for (int x = 0; x < W; x++) {
    float far = 0, shore = 2.5f + 2.0f * fbm1(x * 0.06f, k * 3 + 1, 3);
    if (k == 'S') {   // the White Mountains far off to the north-west, low wooded shores
      far = 5 + bump(x, 74, 20, 15) + bump(x, 50, 14, 9) + bump(x, 106, 22, 8) + bump(x, 170, 40, 5) + 3 * fbm1(x * 0.07f, 11, 3);
      shore += bump(x, 196, 26, 7) + bump(x, 20, 30, 4);
    } else if (k == 'M') {   // Kineo, the long slope up from the north and the cliff to the south
      far = 3 + bump(x, 40, 34, 9) + bump(x, 214, 30, 11) + 3 * fbm1(x * 0.05f, 12, 3);
      shore = std::max(shore, kineo_h((x - 152) / 150.0f) * 236.0f);
    } else if (k == 'R') {   // Saddleback's long ridge, Bald Mountain nearer
      far = 4 + bump(x, 150, 46, 19) + bump(x, 196, 20, 6) + bump(x, 60, 36, 7) + 3 * fbm1(x * 0.06f, 13, 3);
      shore += bump(x, 44, 24, 10);
    } else if (k == 'C') {   // the Adirondack high peaks across the broad lake
      float r = 1 - fabsf(2 * fbm1(x * 0.045f + 3.3f, 14, 3) - 1);
      far = 9 + 15 * r * sqrtf(r) + bump(x, 96, 16, 8) + bump(x, 166, 20, 6);
      shore = 1.5f + 1.5f * fbm1(x * 0.05f, 15, 2) + bump(x, 204, 12, 3);
    } else {   // Superior: the open lake, a low island to the west
      far = 0, shore = x < 78 ? bump(x, 30, 30, 5) : 0;
    }
    far_y[x] = (int16_t) (HZ - far), shore_y[x] = (int16_t) (HZ - shore);
    near_y[x] = (int16_t) (NEAR + 2.5f * sinf(x * 0.021f + 1) + 2 * fbm1(x * 0.08f, 5, 2));
    // Superior's sandstone cliff on the right, running out toward the horizon
    cliff_y[x] = SH;
    if (k == 'U' && x > 150) {
      float u = (x - 150) / 90.0f;
      cliff_y[x] = (int16_t) (HZ - 2 - 44 * powf(u, 1.25f) - 2 * fbm1(x * 0.11f, 21, 2) * u);
    }
  }
}
inline int cliff_base(int x) { return HZ + 3 + (int) ((x - 150) * 0.34f); }   // where the cliff meets the lake

// ---- the lake's surface ---------------------------------------------------------------------------------------
// 0 open water, 1 ice, 2 thin new ice, 3 meltwater pool, 4 bright rim / rubble
inline int surface_kind(int x, int y) {
  float t = (float) (y - HZ) / (NEAR - HZ);
  switch (look.stage) {
    case 'I': return 1;
    case 'L': {
      if (y > near_y[x] - 3 - (int) (2 * noise1(x * 0.1f, 9))) return 0;   // the shore lets go first
      return noise2(x * 0.05f, y * 0.22f, 44) > 0.63f ? 3 : 1;
    }
    case 'F': {
      float edge = 1 - 2 * std::min(t, 1 - t);   // 1 at either shore
      float g = noise2(x * 0.035f, y * 0.16f, 45) * 0.7f + edge * 0.55f;
      return g > 1.22f - look.frac * 1.25f ? 2 : 0;
    }
    case 'B': {
      float lee = 0.5f + 0.5f * (look.toward * (2 * t - 1) * 0.8f + look.cross * ((x - W / 2) / 120.0f) * 0.5f);
      float g = noise2(x * 0.04f, y * 0.17f, 46) * 0.55f + lee * 0.6f;
      float thr = 1.02f - look.frac * 0.95f;
      if (fabsf(x - (70 + (y - HZ) * 1.25f)) < 2 + (1 - look.frac) * 9 + 3 * noise1(y * 0.2f, 8)) return 0;   // the lead
      if (y > near_y[x] - 4 && look.toward < 0.3f) return 0;
      return g > thr + 0.04f ? 1 : g > thr ? 4 : 0;
    }
    default: return 0;
  }
}
inline void surface_rgb(int x, int y, float &r, float &g, float &b) {
  const Light &L = look.L;
  float t = (float) (y - HZ) / (NEAR - HZ);
  int kind = surface_kind(x, y);
  if (kind == 0) {   // water: the sky laid down, darker toward the shore we stand on, quiet bands
    float band = noise2(x * 0.035f + cloud_x * 0.4f, y * 0.8f, 31);
    float k = (0.80f - 0.26f * t) * (0.93f + 0.14f * band);
    r = lerp(L.hr, L.zr, 0.25f + 0.6f * t) * k, g = lerp(L.hg, L.zg, 0.25f + 0.6f * t) * k * 1.01f, b = lerp(L.hb, L.zb, 0.25f + 0.6f * t) * (k + 0.06f);
    int rise = HZ - std::min(shore_y[x], far_y[x]), dy = y - HZ;   // the far shore mirrored, when the wind is light
    if (dy < rise * 0.8f && look.wind < 6) {
      float m = (1 - dy / (rise * 0.8f)) * 0.34f * (1 - look.wind / 6);
      r *= 1 - m, g *= 1 - m * 0.9f, b *= 1 - m * 0.8f;
    }
    return;
  }
  float fr, fg, fb;
  if (kind == 2) {   // new black ice, a duller sky
    lit_rgb(L, 0x8496A8, 0.95f + 0.1f * noise2(x * 0.08f, y * 0.4f, 32), fr, fg, fb);
  } else if (kind == 3) {
    lit_rgb(L, 0x6E8AA6, 1, fr, fg, fb);
  } else if (kind == 4) {
    lit_rgb(L, 0xF4F8FC, 1, fr, fg, fb);
  } else if (look.stage == 'L' || look.stage == 'B') {   // grey, candled, waterlogged
    float n = noise2(x * 0.06f, y * 0.3f, 33);
    lit_rgb(L, 0xB4BCC4, 0.86f + 0.2f * n, fr, fg, fb);
  } else if (look.snow < 0.15f) {   // bare ice: dark and glassy, with cracks
    float n = noise2(x * 0.04f, y * 0.18f, 34);
    lit_rgb(L, 0x7890A8, 0.9f + 0.16f * n, fr, fg, fb);
    float crack = fabsf(noise2(x * 0.022f, y * 0.10f, 35) - 0.5f);
    if (crack < 0.006f && noise2(x * 0.012f, y * 0.05f, 37) > 0.45f)
      fr = lerp(fr, 235 * L.lr, 0.38f), fg = lerp(fg, 240 * L.lg, 0.38f), fb = lerp(fb, 246 * L.lb, 0.38f);
  } else {   // snow on the ice, long blue drifts
    float n = noise2(x * 0.03f, y * 0.33f, 36);
    lit_rgb(L, 0xECF0F6, 1, fr, fg, fb);
    float sh = smooth(0.52f, 0.72f, n) * 0.16f;
    fr *= 1 - sh * 1.2f, fg *= 1 - sh * 0.8f, fb *= 1 - sh * 0.3f;
  }
  float hz = (1 - t) * (1 - t) * 0.45f;   // far ice goes to the colour of the horizon
  r = lerp(fr, look.hzr, hz), g = lerp(fg, look.hzg, hz), b = lerp(fb, look.hzb, hz);
}

inline float cloud_cov(int x, int y) {
  float n = fbm2((x + cloud_x) * 0.022f, y * 0.06f, 41, 3);
  float thr = 1.02f - look.cover * 0.72f;
  return smooth(thr - 0.08f, thr + 0.10f, n + 0.12f * (float) (HZ - y) / HZ);
}
inline void far_rows(int ya, int yb) {
  const Light &L = look.L;
  float fl = 0.9f * L.l + 0.05f;
  bool winter = look.snow > 0.3f || look.stage == 'I';
  float far_r, far_g, far_b, sh_r, sh_g, sh_b, bank_r, bank_g, bank_b;
  lit_rgb(L, winter ? 0x8E9CB4 : 0x56708E, 1, far_r, far_g, far_b);
  lit_rgb(L, winter ? 0x3E4E50 : (look.month == 10 ? 0x5A5230 : 0x26452F), 1, sh_r, sh_g, sh_b);
  lit_rgb(L, look.snow > 0.3f ? 0xE8EEF6 : (look.month >= 11 || look.month <= 4) ? 0x6E6654 : 0x4E6038, 1, bank_r, bank_g, bank_b);
  static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  for (int y = ya; y < yb; y++)
    for (int x = 0; x < W; x++) {
      float r, g, b;
      if (y >= near_y[x]) {   // the bank we stand on
        float n = noise2(x * 0.09f, y * 0.3f, 51);
        float k = 0.86f + 0.2f * n - 0.012f * (y - near_y[x]);
        r = bank_r * k, g = bank_g * k, b = bank_b * (look.snow > 0.3f ? k + 0.05f : k);
        if (y == near_y[x] && look.snow <= 0.3f) r *= 0.7f, g *= 0.7f, b *= 0.7f;
      } else if (y >= HZ && y >= shore_y[x]) {
        surface_rgb(x, y, r, g, b);
      } else if (y >= shore_y[x]) {   // the far shore: timber, snow in the openings
        float n = noise2(x * 0.16f, y * 0.5f, 52);
        float k = 0.88f + 0.22f * n;
        r = sh_r * k, g = sh_g * k, b = sh_b * k;
        if (look.kind == 'M' && x > 136 && x < 172 && shore_y[x] < HZ - 8) {   // Kineo's cliff face
          float rr, rg, rb;
          lit_rgb(L, winter ? 0x7A7C84 : 0x66645E, 0.85f + 0.3f * noise2(x * 0.5f, y * 0.2f, 53), rr, rg, rb);
          r = rr, g = rg, b = rb;
        }
        if (winter && n > 0.60f) r = lerp(r, 226 * L.lr, 0.55f), g = lerp(g, 232 * L.lg, 0.55f), b = lerp(b, 242 * L.lb, 0.55f);
        r = lerp(r, look.hzr, 0.22f), g = lerp(g, look.hzg, 0.22f), b = lerp(b, look.hzb, 0.22f);
      } else if (y >= far_y[x]) {   // the far range, blue with distance
        float k = 1 + 0.06f * (noise2(x * 0.1f, y * 0.3f, 54) - 0.5f);
        r = lerp(far_r * k, look.hzr, 0.5f), g = lerp(far_g * k, look.hzg, 0.5f), b = lerp(far_b * k, look.hzb, 0.5f);
        if (look.kind == 'C' || look.kind == 'S') {   // snow on the high peaks in the cold months
          bool cold = look.month >= 11 || look.month <= 4;
          if (cold && y < HZ - 14 + 4 * noise1(x * 0.3f, 3)) r = lerp(r, 236 * L.lr, 0.6f), g = lerp(g, 240 * L.lg, 0.6f), b = lerp(b, 248 * L.lb, 0.6f);
        }
      } else {   // sky
        float t = clampf((float) y / (HZ + 4), 0, 1);
        t = t * t * (3 - 2 * t);
        r = lerp(L.zr, L.hr, t), g = lerp(L.zg, L.hg, t), b = lerp(L.zb, L.hb, t);
        float c = look.cover > 0.04f ? cloud_cov(x, y) : 0;
        if (c > 0.01f) {
          float shade = 0.80f + 0.2f * noise2((x + cloud_x) * 0.05f, y * 0.11f, 7) - 0.16f * look.cover;
          float cr = lerp(238, 250, L.warm) * fl * shade, cg = lerp(240, 206, L.warm) * fl * shade, cb = lerp(244, 186, L.warm) * fl * shade;
          r = lerp(r, cr, c * 0.9f), g = lerp(g, cg, c * 0.9f), b = lerp(b, cb, c * 0.9f);
        }
        float dz = (BAYER[y & 3][x & 3] - 7.5f) / 16;
        r += dz * 8, g += dz * 4, b += dz * 8;
      }
      px::buf[y * W + x] = rgbi((int) r, (int) g, (int) b);
    }
}

// ---- things on the ice and the shore (drawn once into the scene) ------------------------------------------------
inline float plane_scale(int y) { return 0.42f + 0.78f * clampf((float) (y - HZ) / (NEAR - HZ), 0, 1); }
static const int16_t SHK[10][2] = {{150, 134}, {178, 142}, {126, 148}, {198, 128}, {110, 130},
                                   {162, 120}, {216, 146}, {138, 114}, {90, 142}, {188, 112}};
static const uint32_t SHK_C[] = {0xA83A2E, 0x2E5A8E, 0x4E7A46, 0xB89A5A, 0x7A4A8A, 0xC87832, 0x5A6A72, 0x8E3A4A};
inline bool shack_lit(int k) {
  if (look.L.dark < 0.35f) return false;
  int every = (look.hour >= 23 || look.hour < 5) ? 3 : 1;   // most turn in for the night
  return (k * 7 + 3) % every == 0;
}
inline void shack(int k) {
  const Light &L = look.L;
  int x = SHK[k][0], y = SHK[k][1];
  float s = plane_scale(y);
  int w = (int) (5 + 7 * s), h = (int) (4 + 5 * s);
  uint16_t body = lit(L, SHK_C[k % 8]), dark = lit(L, SHK_C[k % 8], 0.62f), roof = lit(L, look.snow > 0.1f ? 0xF0F4FA : 0x4A4038);
  for (int i = 0; i < w + 3; i++) blend(x - w / 2 + i + 2, y + 1, 60, 80, 110, 70);   // shadow on the ice
  px::rect(x - w / 2, y - h, w, h, body);
  px::rect(x - w / 2 + w * 2 / 3, y - h, w - w * 2 / 3, h, dark);                       // the end wall in shade
  px::rect(x - w / 2 - 1, y - h - 1, w + 2, s > 0.8f ? 2 : 1, roof);
  px::rect(x - w / 2 + 1, y - h + 2, s > 0.8f ? 2 : 1, h - 2, lit(L, 0x3A2E26));         // door
  px::vline(x + w / 2 - 2, y - h - 3, 3, lit(L, 0x2A2A2E));                               // stovepipe
  if (shack_lit(k)) {
    int wx = x - w / 2 + w / 3 + 1, wy = y - h + 1 + (s > 0.8f);
    px::rect(wx, wy, s > 0.8f ? 2 : 1, s > 0.8f ? 2 : 1, px::hex(0xFFD070));
    glow(wx, wy, (int) (5 + 4 * s), 110, 70, 16);
  }
}
inline void person(int x, int y, uint32_t coat, float s = 1, int arms = 0) {   // feet at (x, y)
  const Light &L = look.L;
  int h = s > 0.8f ? 7 : 5;
  px::vline(x, y - h + 2, h - 2, lit(L, coat));
  if (s > 0.8f) px::vline(x + 1, y - h + 2, h - 4, lit(L, coat));
  px::put(x, y - h + 1, lit(L, 0xD8B090)), px::put(x, y - h, lit(L, 0x30343C));
  px::put(x, y - 1, lit(L, 0x22262C)), px::put(x + (s > 0.8f), y - 1, lit(L, 0x22262C));
  if (arms == 1) px::put(x - 1, y - h + 1, lit(L, coat)), px::put(x + 2, y - h + 1, lit(L, coat));
  if (arms == 2) px::put(x - 1, y - h, lit(L, coat)), px::put(x + 2, y - h, lit(L, coat));
}
inline void tipup(int x, int y, bool flag) {
  px::put(x, y, lit(look.L, 0x1E2A38));
  px::vline(x + 1, y - 3, 3, lit(look.L, 0x5A4630));
  if (flag) px::rect(x + 2, y - 3, 2, 1, lit(look.L, 0xFF7A2A));
}
inline void pine(int x, int base, int top) {   // the white pine that frames the view
  const Light &L = look.L;
  px::rect(x, top + 4, 3, base - top - 4, lit(L, 0x3A2C22, 0.8f));
  px::vline(x + 2, top + 4, base - top - 4, lit(L, 0x2A2019, 0.8f));
  for (int k = 0; k < 10; k++) {
    int by = top + 2 + k * 17, dir = k % 2 ? -1 : 1, len = dir > 0 ? 18 + k * 3 : 16;
    for (int i = 0; i < len; i++) {
      int bx = x + 1 + dir * i, yy = by + (i * i) / (len * 3) - i / 6;
      int tuft = 2 + (i % 3 == 0) + (i > len / 3 && i < len - 2 ? 1 : 0) + (i == len / 2 || i == len - 3 ? 2 : 0);
      for (int j = 0; j < tuft; j++) px::put(bx, yy + j, lit(L, (hash2(bx, yy + j) & 3) ? 0x1E3A28 : 0x2E5438, 0.92f));
      if (look.snow > 0.3f && i > 1 && (hash2(bx, k) % 3)) px::put(bx, yy - 1, lit(L, 0xEEF2F8));
    }
  }
  for (int j = 0; j < 9; j++) px::hline(x + 1 - j / 3, top - 5 + j, 1 + 2 * (j / 3), lit(L, 0x1E3A28, 0.92f));   // the leader
}
inline void finish_scene() {
  const Light &L = look.L;
  uint16_t *save = px::buf;
  px::buf = back;
  int sx, sy;
  auto sky_limit = [&](int x) { return x >= 0 && x < W ? std::min<int>(std::min(far_y[x], shore_y[x]), cliff_y[x]) : SH; };
  if (!L.night) {
    if (L.sun_el > -3 && sky_xy(L.sun_el, L.sun_az, look.head, 150, HZ, sx, sy)) draw_sun(L, sx, sy, 0, sky_limit(sx));
  } else {
    draw_stars(L, HZ - 4);
  }
  if (L.moon_el > 0 && sky_xy(L.moon_el, L.moon_az, look.head, 150, HZ, sx, sy)) {
    draw_moon(L, sx, sy, 0, sky_limit(sx));
    if (L.dark > 0.5f && look.stage != 'I' && sx > 4 && sx < W - 4)   // moonlight on open water
      for (int y = HZ + 2; y < NEAR - 4; y += 2) {
        int wd = 1 + (y - HZ) / 16;
        for (int i = -wd; i <= wd; i++)
          if (hash2(sx + i, y) & 1 && surface_kind(sx + i, y) == 0) blend(sx + i + (int) (hash2(y, 3) % 3) - 1, y, 230, 236, 246, 110);
      }
  }
  bool winter = look.snow > 0.3f || look.stage == 'I';
  if (look.kind == 'U') {
    // the sandstone cliff: banded rock, caves at the waterline, spruce on top; in the cold the caves hang with ice
    bool frozen = look.temp < -2 || look.stage == 'I' || look.stage == 'L';
    for (int x = 151; x < W; x++) {
      int base = std::min<int>(cliff_base(x), near_y[x]);
      float ph = powf((float) (x - 150), 0.72f) * 0.52f;      // caves crowd together toward the horizon
      float cxn = (ph - floorf(ph) - 0.5f) * 2;                // -1..1 across one bay of the cliff
      float arch = 0.34f * (1 - cxn * cxn * 1.7f) * (0.7f + 0.5f * hashf((int) floorf(ph), 65));
      int hgt = std::max(1, base - cliff_y[x]);
      for (int y = cliff_y[x]; y < base; y++) {
        float v = (float) (y - cliff_y[x]) / hgt;
        float n = noise1(v * 11 + x * 0.012f, 61);            // strata, running with the cliff
        uint32_t rock = n > 0.62f ? 0xB67850 : n > 0.36f ? 0x9C5E40 : 0x824A34;
        bool hollow = arch > 0.04f && v > 1 - arch;
        uint16_t c = lit(L, rock, hollow ? 0.24f : 0.86f + 0.2f * noise2(x * 0.3f, y * 0.3f, 62));
        if (v < 0.10f || y - cliff_y[x] < 3) c = lit(L, winter ? 0xE4EAF2 : 0x2C4C34);   // turf, or snow, on top
        if (frozen && hollow && v < 1 - arch + arch * (0.25f + 0.6f * hashf(x, 64)) && hash2(x, 63) % 3 != 0) c = lit(L, 0xD4E8F8);   // icicles
        if (frozen && v > 0.95f) c = lit(L, 0xEAF2FA);                                    // the ice foot
        back[y * W + x] = c;
      }
      if (hash2(x, 66) % 4 == 0 && x < W - 1) {   // spruce along the top
        int th = 3 + (int) ((x - 150) * 0.06f) + (int) (hash2(x, 67) % 3);
        for (int j = 0; j < th; j++) px::hline(x - j / 3, cliff_y[x] - th + j, 1 + 2 * (j / 3), lit(L, 0x1C3626));
      }
    }
    if (look.ship == 2) {   // an ore boat held in the ice
      int bx = 70, by = HZ + 3;
      px::rect(bx, by - 3, 34, 3, lit(L, 0x5A2A22)), px::rect(bx + 1, by - 6, 5, 3, lit(L, 0xE8E8E0));
      px::rect(bx + 27, by - 6, 4, 3, lit(L, 0xE8E8E0)), px::rect(bx + 28, by - 9, 2, 3, lit(L, 0x2A2A2E));
      px::hline(bx - 3, by, 42, lit(L, 0xF4F8FC));
    }
  }
  if (look.ridge) {   // a pressure ridge: the ice has buckled along a seam
    int y0 = 122;
    for (int x = 0; x < W; x++) {
      if (cliff_y[x] < SH && cliff_base(x) > y0 - 12) break;
      int y = y0 - x / 20 + (int) (3 * noise1(x * 0.07f, 81));
      int hgt = 1 + (int) (hash2(x / 2, 82) % 3);
      px::vline(x, y - hgt, hgt, lit(L, 0xF6FAFE));
      blend(x, y, 70, 96, 130, 120), blend(x + 1, y + 1, 70, 96, 130, 60);
    }
  }
  if (look.sleds) {   // packed sled tracks out to the village
    for (int i = 0; i < 90; i++) {
      float u = i / 90.0f;
      int x = (int) lerp(96, 150, u * u), y = (int) lerp(near_y[96] - 1, 136, u);
      blend(x, y, 150, 170, 200, 80), blend(x + 2 + (int) (2 * (1 - u)), y, 150, 170, 200, 80);
    }
  }
  // the bet: a marker on the ice, wired to a clock on shore; when it goes through, the clock stops
  if (look.marker) {
    int mx = 44, my = 118, tilt = look.stage == 'B' ? 2 : 0;
    px::line(mx - 3, my, mx + tilt, my - 8, lit(L, 0x3A3028)), px::line(mx + 3, my, mx + tilt, my - 8, lit(L, 0x3A3028));
    px::vline(mx + tilt, my - 12, 5, lit(L, 0x3A3028));
    px::rect(mx + tilt + 1, my - 12, 4, 3, lit(L, 0xE23A2E));
    for (int i = 0; i < 46; i += 2) px::put(mx - i, my - 5 + i * i / 60, lit(L, 0x4A4A4E));   // the wire
  } else if (look.stage == 'X') {
    for (int a = 0; a < 24; a++) blend(44 + (int) (cosf(a * 0.262f) * 7), 118 + (int) (sinf(a * 0.262f) * 2), 236, 242, 250, 150);
    for (int a = 0; a < 24; a++) blend(44 + (int) (cosf(a * 0.262f) * 12), 118 + (int) (sinf(a * 0.262f) * 3.5f), 236, 242, 250, 80);
  }
  // village, far shacks first
  int order[10] = {7, 9, 5, 3, 4, 0, 1, 8, 6, 2};
  for (int q = 0; q < 10; q++)
    if (order[q] < look.shacks && !(look.kind == 'U' && SHK[order[q]][0] > 150)) shack(order[q]);
  if (look.truck) {   // a pickup parked by the village
    int x = look.kind == 'U' ? 96 : 200, y = 156;
    for (int i = 0; i < 20; i++) blend(x + i, y + 1, 60, 80, 110, 80);
    px::rect(x, y - 5, 18, 4, lit(L, 0x2A4A7A)), px::rect(x + 6, y - 9, 7, 4, lit(L, 0x2A4A7A));
    px::rect(x + 7, y - 8, 5, 2, lit(L, 0xA8C4DC)), px::rect(x + 3, y - 2, 3, 2, lit(L, 0x16181C)), px::rect(x + 13, y - 2, 3, 2, lit(L, 0x16181C));
    if (look.snow > 0.1f) px::hline(x + 6, y - 10, 7, lit(L, 0xF0F4FA));
  }
  if (look.angler) {   // jigging over a hole, a trap set beside
    person(62, 152, 0xC8562A, 1);
    px::rect(64, 150, 2, 2, lit(L, 0xE8E4D8));   // bucket
    tipup(74, 151, look.weekend);
    px::put(58, 152, lit(L, 0x1E2A38)), px::put(59, 152, lit(L, 0x1E2A38));
  }
  if (look.derby) {   // derby weekend: traps and flags everywhere, a crowd at the weigh-in
    for (int k = 0; k < 14; k++) tipup(30 + (int) (hash2(k, 91) % 190), 112 + (int) (hash2(k, 92) % 50), hash2(k, 93) % 3 == 0);
    for (int k = 0; k < 9; k++) person(120 + (int) (hash2(k, 94) % 70), 150 + (int) (hash2(k, 95) % 12), SHK_C[k % 8], 1);
    px::vline(118, 138, 14, lit(L, 0x3A3028));
    for (int i = 0; i < 44; i++)
      if (i % 4 < 2) px::put(119 + i, 139 + (int) (3 * sinf(i * 0.071f)), lit(L, i % 8 < 4 ? 0xFF7A2A : 0xF2D24A));   // pennants
    px::vline(163, 138, 14, lit(L, 0x3A3028));
  }
  if (look.stage == 'B' && look.toward > 0.2f)   // wind-driven ice shoved up the shore we stand on
    for (int x = 0; x < W; x++) {
      int hgt = 2 + (int) (hash2(x / 3, 96) % 5);
      px::vline(x, near_y[x] - hgt, hgt + 1, lit(L, (hash2(x / 3, 97) & 1) ? 0xF4F8FC : 0xB8CCE0));
    }
  // the shore: the dock (hauled out for the winter), a canoe, the pine
  uint16_t plank = lit(L, 0x8A7254), post = lit(L, 0x4A3A2A);
  bool hauled = look.stage != 'O' && look.stage != 'X';
  if (look.kind != 'U') {
    if (!hauled) {   // the dock, out over the water
      int by = near_y[186] + 5;
      for (int i = 0; i < 26; i++) {
        int y = by - i, x0 = 172 + i, wd = 17 - i * 2 / 5;
        px::hline(x0, y, wd, i % 3 == 2 ? post : plank);
        if (i == 6 || i == 16 || i == 25) px::vline(x0, y, 5, post), px::vline(x0 + wd - 1, y, 5, post);
      }
    } else {
      for (int k = 0; k < 3; k++) px::rect(182 + k * 2, near_y[190] + 8 - k * 3, 26, 2, k == 2 && look.snow > 0.3f ? lit(L, 0xEEF2F8) : plank);
    }
    // a canoe: bottom up on the bank through the cold months, afloat on ice-out day
    if (look.stage == 'X') {
      int cx = 150, cy = 158;
      px::hline(cx, cy, 18, lit(L, 0xB03A2A)), px::hline(cx + 1, cy + 1, 16, lit(L, 0x7A281E));
      px::put(cx - 1, cy - 1, lit(L, 0xB03A2A)), px::put(cx + 18, cy - 1, lit(L, 0xB03A2A));
      person(cx + 8, cy, 0x2E5A8E, 1);
      for (int i = 0; i < 14; i++) blend(cx - 6 - i, cy + 1 + (i & 1), 236, 242, 250, 90 - i * 5);
    } else if (hauled) {
      int cx = 140, cy = near_y[150] + 8;
      for (int i = 0; i < 22; i++) {
        int hgt = (int) (3.4f * sinf(i / 21.0f * PI) + 0.5f);
        px::vline(cx + i, cy - hgt, hgt, lit(L, 0xB03A2A, 0.8f + 0.2f * (i > 6)));
      }
      if (look.snow > 0.3f) px::hline(cx + 5, cy - 4, 12, lit(L, 0xEEF2F8));
    }
  }
  if (look.stage == 'X') {   // a few neighbours down on the shore, and the flag up
    px::vline(118, near_y[118] - 12, 16, post);
    px::rect(119, near_y[118] - 12, 7, 4, lit(L, 0xE23A2E));
  }
  pine(13, SH, 26);
  px::buf = save;
}
inline void scene_step() {
  if (restart) part = 0, restart = false;
  if (part == 0) set_skyline();
  uint16_t *save = px::buf;
  px::buf = back;
  if (part < SLICES) far_rows(part * SH / SLICES, (part + 1) * SH / SLICES);
  px::buf = save;
  if (part == SLICES) {
    finish_scene();
    std::swap(scene, back);
    built = true;
  }
  part = (part + 1) % (SLICES + 1);
}
inline void build_now() {
  if (!ready) return;
  restart = false, part = 0;
  for (int i = 0; i < SLICES + 1; i++) scene_step();
}

// ---- what moves (slowly) --------------------------------------------------------------------------------------------
struct Flake {
  float x, y, sp;
};
inline Flake flakes[60];
struct Loon {
  float x, y, v, dive;
};
inline Loon loons[2] = {{70, 128, 1.1f, 20}, {150, 146, -0.9f, 45}};
inline float sled_t = 25, boat_x = 30;
inline void actors(float dt) {
  const Light &L = look.L;
  // stove smoke, straight up on a still day and laid over by the wind
  if (look.shacks && look.stove)
    for (int k = 0; k < look.shacks; k++) {
      if (look.kind == 'U' && SHK[k][0] > 150) continue;
      float s = plane_scale(SHK[k][1]);
      int w = (int) (5 + 7 * s), h = (int) (4 + 5 * s);
      float px0 = SHK[k][0] + w / 2 - 2, py0 = SHK[k][1] - h - 4;
      for (int q = 0; q < 3; q++) {
        float u = fmodf(t_s * 0.09f + q / 3.0f + k * 0.37f, 1.0f);
        float lean = clampf(look.cross * look.wind * 0.12f, -1.2f, 1.2f);
        int v = (int) (lerp(150, 215, u) * (0.35f + 0.65f * L.l));
        puff(px0 + lean * u * 12 * s, py0 - u * 11 * s, 1.0f + 2.4f * u * s, v, v, v + 6, 0.5f * (1 - u));
      }
    }
  // sea smoke off open water on a bitter morning
  if (look.steam)
    for (int k = 0; k < 40; k++) {
      float u = fmodf(t_s * 0.05f + hashf(k, 5), 1.0f);
      int x = 10 + (int) (hash2(k, 6) % 220), y = HZ + 6 + (int) (hash2(k, 7) % 70);
      if (y >= near_y[x] - 2 || surface_kind(x, y) != 0 || (cliff_y[x] < SH && y < cliff_base(x))) continue;
      int v = (int) (232 * (0.3f + 0.7f * L.l));
      float s = plane_scale(y);
      puff(x + look.cross * u * 8, y - 2 - u * 13 * s, (4 + 6 * u) * s, v, v, v + 8, 0.15f * sinf(u * PI));
    }
  // loons on open water
  if (look.stage == 'O' && look.kind != 'U' && look.month >= 4 && look.month <= 11)
    for (auto &b : loons) {
      b.x += b.v * dt, b.dive -= dt;
      if (b.x < 30 || b.x > 210) b.v = -b.v;
      if (b.dive < -5) b.dive = px::frange(25, 70);
      if (b.dive < 0) continue;   // under, fishing
      int x = (int) b.x, y = (int) b.y, d = b.v > 0 ? 1 : -1;
      uint16_t c = lit(L, 0x14181C);
      px::hline(x - 2, y, 5, c), px::put(x + 2 * d, y - 1, c), px::put(x + 3 * d, y - 2, c), px::put(x + 4 * d, y - 2, c);
      px::put(x + 2 * d, y - 1, lit(L, 0xE8ECF0));
      for (int i = 1; i < 7; i++) blend(x - d * (2 + i), y + 1, 230, 238, 246, 70 - i * 9);
    }
  // an ore boat under way along the horizon
  if (look.ship == 1) {
    boat_x += 1.3f * dt;
    if (boat_x > 190) boat_x = -40;
    int bx = (int) boat_x, by = HZ + 1;
    if (bx < 148) {
      px::rect(bx, by - 2, 30, 2, lit(L, 0x5A2A22)), px::rect(bx + 25, by - 5, 4, 3, lit(L, 0xE8E8E0));
      px::rect(bx + 1, by - 4, 4, 2, lit(L, 0xE8E8E0)), px::rect(bx + 2, by - 6, 2, 2, lit(L, 0x2A2A2E));
    }
  }
  // a sled out to the village now and then
  if (look.sleds) {
    sled_t -= dt;
    if (sled_t < -12) sled_t = px::frange(40, 90);
    if (sled_t <= 0) {
      float u = clampf(-sled_t / 10.0f, 0, 1);
      int x = (int) lerp(96, 150, u * u) + 1, y = (int) lerp(near_y[96] - 1, 136, u);
      px::rect(x - 1, y - 2, 4, 2, lit(L, 0xE2C02A)), px::put(x, y - 3, lit(L, 0x22262C));
      if (L.dark > 0.4f) glow(x + 1, y - 2, 5, 120, 110, 60);
    }
  }
  // ice-out day: the neighbours wave from the shore
  if (look.stage == 'X') {
    int up = ((int) (t_s * 1.2f)) & 1;
    person(104, near_y[104] + 3, 0xC8562A, 1, 1 + up), person(110, near_y[110] + 4, 0x2E5A8E, 1, 2 - up), person(126, near_y[126] + 3, 0x4E7A46, 1, 1 + up);
  }
  if (look.precip == 2 || (look.stage == 'I' && look.snow > 0.2f && look.wind > 8)) {
    bool drift = look.precip != 2;   // no snowfall: low snow snaking over the ice
    for (auto &f : flakes) {
      if (f.sp <= 0) f.x = px::frange(0, W), f.y = px::frange(drift ? HZ + 6 : 0, drift ? NEAR - 4 : SH), f.sp = px::frange(7, 13);
      if (drift) f.x += look.cross * 6 * dt + (look.cross >= 0 ? 0.5f : -0.5f) * dt;
      else f.y += f.sp * dt, f.x += look.cross * look.wind * 0.8f * dt;
      if (f.y >= SH - 1) f.y = 0, f.x = px::frange(0, W);
      if (f.x < 0) f.x += W;
      if (f.x >= W) f.x -= W;
      if (drift) {
        if (f.y > HZ + 5 && f.y < NEAR - 3)
          for (int i = 0; i < 6; i++) blend((int) f.x + i, (int) f.y, 250, 252, 255, 46);
      } else {
        blend((int) f.x, (int) f.y, 240, 244, 250, (int) (200 * (0.4f + 0.6f * L.l)));
      }
    }
  }
}

// ---- the strip ----------------------------------------------------------------------------------------------------
inline int days_until(int today, float doy) {
  int d = ((int) lroundf(doy) - today) % 365;
  return d < 0 ? d + 365 : d;
}
inline uint16_t stage_colour(char st) {
  return px::hex(st == 'O' ? 0x6AB0F0 : st == 'F' ? 0x9FD8E8 : st == 'I' ? 0xEEF2F6 : st == 'L' ? 0xB8C0C8 : st == 'B' ? 0xF2D24A : 0xFF9A5A);
}
inline void state_text(const Lake &p, char *b, size_t n) {
  int in = (int) lroundf(in_of(p.ice));
  switch (p.stage) {
    case 'O': snprintf(b, n, "OPEN WATER"); break;
    case 'F': snprintf(b, n, "FREEZING UP"); break;
    case 'I': snprintf(b, n, "ICE %d IN EST", in); break;
    case 'L': snprintf(b, n, "LATE ICE %d IN EST", in); break;
    case 'B': snprintf(b, n, "BREAKING UP"); break;
    default: snprintf(b, n, "ICE OUT");
  }
}
inline void draw_strip(Lake *p) {
  int right = strip_begin(clock_ok, clock_h, clock_m);
  uint16_t white = px::hex(C_WHITE), dim = px::hex(C_DIM), faint = px::hex(C_FAINT);
  char b[72], d1[12];
  int y = SH + 4;
  if (!p) {
    px::text(3, y, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  int x = fit(3, y, p->name.c_str(), white, right - 4);
  if (!std::isnan(p->temp)) {
    snprintf(b, sizeof b, "%d*F", fahr(p->temp));
    fit_right(x + 8, y, b, dim, right - 4);
  }
  y += 10;
  // thickness and cover
  state_text(*p, b, sizeof b);
  x = fit(3, y, b, stage_colour(p->stage), 150);
  if (!std::isnan(p->cover)) {
    snprintf(b, sizeof b, "COVER %d%% %s", (int) lroundf(p->cover), p->csrc == 'M' ? "GLERL" : "EST");
    fit_right(x + 8, y, b, dim);
  }
  y += 9;
  // what it will carry
  bool on_ice = p->stage == 'I';
  if (on_ice) {
    int tier = safe_tier(p->ice);
    if (tier == 0) snprintf(b, sizeof b, "UNDER 4 IN: STAY OFF");
    else snprintf(b, sizeof b, "%d IN: %s", SAFE_IN[tier], SAFE[tier]);
    x = fit(3, y, b, px::hex(tier == 0 ? 0xF0584A : tier == 1 ? 0xF2D24A : 0x5CC46A), 150);
  } else if (p->stage == 'L' || p->stage == 'B' || p->stage == 'F') {
    x = fit(3, y, p->stage == 'F' ? "THIN ICE: STAY OFF" : "ROTTEN ICE: STAY OFF", px::hex(0xF0584A), 150);
  } else if (!std::isnan(p->water)) {
    snprintf(b, sizeof b, "WATER %d*F EST", fahr(p->water));
    x = fit(3, y, b, dim, 150);
  } else x = 3;
  if (!p->text.empty()) fit_right(x + 8, y, p->text.c_str(), faint);
  y += 9;
  // days of ice, and ice-in against the typical date
  x = 3;
  if (p->stage == 'X' && !std::isnan(p->out_doy)) {
    snprintf(b, sizeof b, "ICE OUT %s EST", doy_text((int) p->out_doy, d1, sizeof d1));
    x = fit(3, y, b, px::hex(0xFF9A5A), 150);
  } else if (!std::isnan(p->ice_days)) {
    snprintf(b, sizeof b, "%d DAYS OF ICE", (int) p->ice_days);
    x = fit(3, y, b, white, 110);
    if (!std::isnan(p->in_doy) && !std::isnan(p->typ_in)) {
      int late = (int) lroundf(p->in_doy - p->typ_in);
      if (late > 182) late -= 365;
      if (late < -182) late += 365;
      const char *what = p->kind == 'C' ? "CLOSED" : "ICE-IN";
      if (late == 0) snprintf(b, sizeof b, "%s ON TIME", what);
      else snprintf(b, sizeof b, "%s %d DAYS %s", what, abs(late), late > 0 ? "LATE" : "EARLY");
      fit_right(x + 8, y, b, late > 0 ? px::hex(0xFFB878) : px::hex(0x8FD8FF));
    }
  } else if (!std::isnan(p->typ_in) && std::isnan(p->out_doy)) {
    snprintf(b, sizeof b, "TYPICAL %s %s %s", p->kind == 'C' ? "CLOSING" : "ICE-IN", doy_text((int) p->typ_in, d1, sizeof d1), p->insrc == 'R' ? "" : "EST");
    x = fit(3, y, b, dim, 170);
    snprintf(b, sizeof b, "%d DAYS", days_until(p->doy, p->typ_in));
    fit_right(x + 8, y, b, faint);
  } else if (!std::isnan(p->out_doy)) {
    snprintf(b, sizeof b, "ICE WENT OUT %s EST", doy_text((int) p->out_doy, d1, sizeof d1));
    fit(3, y, b, dim);
  }
  y += 9;
  // the typical ice-out
  if (!std::isnan(p->typ_out) && p->stage != 'O') {
    snprintf(b, sizeof b, "TYPICAL ICE-OUT %s%s", doy_text((int) p->typ_out, d1, sizeof d1), std::isnan(p->early) || p->kind == 'C' ? " EST" : "");
    x = fit(3, y, b, dim, 180);
    snprintf(b, sizeof b, "%d DAYS", days_until(p->doy, p->typ_out));
    if (p->stage != 'X') fit_right(x + 8, y, b, faint);
  } else if (!p->h1.empty()) {
    fit(3, y, p->h1.c_str(), dim);
  }
}

// ---- this winter's chart ----------------------------------------------------------------------------------------------
static const int CX0 = 22, CX1 = 236, DAYS = 243;   // 1 October .. 31 May
inline int day_x(float sd) { return CX0 + (int) lroundf(sd * (CX1 - CX0) / (float) DAYS); }
inline float season_day(float doy) { return fmodf(doy - 274 + 365 * 2, 365.0f); }   // days after 1 October
inline void vmark(float doy, int y0, int y1, uint16_t c, bool dashed) {
  if (std::isnan(doy)) return;
  float sd = season_day(doy);
  if (sd > DAYS) return;
  for (int y = y0; y < y1; y++)
    if (!dashed || (y & 3) < 2) px::put(day_x(sd), y, c);
}
inline void draw_chart() {
  px::fill(px::hex(0x08131F));
  Lake *p = selected();
  uint16_t white = px::hex(C_WHITE), dim = px::hex(0x8A9BB0), faint = px::hex(C_FAINT), grid = px::hex(0x1A2A3A);
  px::text(3, 3, "THIS WINTER", dim);
  if (!p) return;
  fit_right(90, 3, p->name.c_str(), faint);
  const int IY0 = 26, IY1 = 110, TY0 = 122, TY1 = 176;
  const int16_t *ih = ser(*p, 0), *tm = ser(*p, 1), *cv = ser(*p, 2), *ca = ser(*p, 3);
  // months along the bottom
  static const int MSTART[] = {0, 31, 61, 92, 123, 151, 182, 212};
  static const char *const MN[] = {"O", "N", "D", "J", "F", "M", "A", "M"};
  for (int m = 0; m < 8; m++) {
    px::vline(day_x(MSTART[m]), IY0, TY1 - IY0, grid);
    px::text(day_x(MSTART[m] + 15) - 2, TY1 + 3, MN[m], faint);
  }
  // ice thickness, inches
  float top_in = 24;
  for (int i = 0; i < ND; i++)
    if (ih[i] != NONE16) top_in = std::max(top_in, in_of(ih[i]) + 2);
  top_in = ceilf(top_in / 6) * 6;
  auto iy = [&](float in) { return IY1 - (int) lroundf(in / top_in * (IY1 - IY0)); };
  px::text(3, 15, p->kind == 'U' ? "ICE IN EST, COVER %" : "ICE THICKNESS IN EST", dim);
  for (int in = 0; in <= (int) top_in; in += 6) {
    char b[8];
    snprintf(b, sizeof b, "%d", in);
    px::hline(CX0, iy(in), CX1 - CX0, grid);
    px::text(CX0 - 3 - px::text_width(b), iy(in) - 3, b, faint);
  }
  for (int x = CX0; x < CX1; x += 3) px::put(x, iy(4), px::hex(0xF2D24A)), px::put(x, iy(12), px::hex(0x5CC46A));
  // the record: earliest to latest ice-out (or closing), and the typical days
  if (!std::isnan(p->early) && !std::isnan(p->late)) {
    int xa = day_x(season_day(p->early)), xb = day_x(season_day(p->late));
    if (xb > xa) px::rect(xa, IY1 - 4, xb - xa, 4, px::hex(p->kind == 'C' ? 0x1E4A6A : 0x5A4A22));
  }
  vmark(p->typ_in, IY0, IY1, px::hex(0x4FA8D8), true);
  vmark(p->typ_out, IY0, IY1, px::hex(0xE0A040), true);
  vmark(p->in_doy, IY0, IY1, px::hex(0x8FD8FF), false);
  vmark(p->out_doy, IY0, IY1, px::hex(0xFFB060), false);
  if (p->kind == 'U')
    for (int pass = 0; pass < 2; pass++) {   // cover: the mean, then this season
      const int16_t *a = pass ? cv : ca;
      int lx = -1, ly = 0;
      for (int i = 0; i < DAYS && i < ND; i++) {
        if (a[i] == NONE16) continue;
        int x = day_x(i), y = IY1 - a[i] * (IY1 - IY0) / 100;
        if (lx >= 0 && x - lx < 8) px::line(lx, ly, x, y, px::hex(pass ? 0xF0A0C8 : 0x6A4A6A));
        lx = x, ly = y;
      }
    }
  int last = -1;
  for (int i = 0; i < DAYS && i < ND; i++) {
    if (ih[i] == NONE16) continue;
    last = i;
    int x = day_x(i), y = iy(in_of(ih[i]));
    if (ih[i] > 0) {
      px::vline(x, y, IY1 - y, px::hex(0x2E5E86));
      px::put(x, y, px::hex(0xBFE6FF));
    }
  }
  // daily mean temperature against freezing
  fit_right(120, 113, "DAILY MEAN *F", dim);
  float lo = -10, hi = 60;
  auto ty = [&](float f) { return TY1 - (int) lroundf((clampf(f, lo, hi) - lo) / (hi - lo) * (TY1 - TY0)); };
  for (int f : {0, 32, 60}) {
    char b[8];
    snprintf(b, sizeof b, "%d", f);
    px::hline(CX0, ty(f), CX1 - CX0, f == 32 ? px::hex(0x3A5A78) : grid);
    px::text(CX0 - 3 - px::text_width(b), ty(f) - 3, b, faint);
  }
  for (int i = 0; i < DAYS && i < ND; i++) {
    if (tm[i] == NONE16) continue;
    float f = tm[i] / 10.0f * 1.8f + 32;
    int x = day_x(i), y = ty(f), z = ty(32);
    if (y < z) px::vline(x, y, z - y, px::hex(0xD8785A));
    else px::vline(x, z, y - z + 1, px::hex(0x5AA0E0));
  }
  if (last >= 0) px::vline(day_x(last), IY0, TY1 - IY0, px::hex(0x8A9BB0));   // today
  // legend and the record lines
  px::rect(0, H - 42, W, 42, px::hex(0x0D1925));
  px::hline(0, H - 42, W, px::hex(0x233649));
  fit(3, H - 39, p->h1.c_str(), white);
  fit(3, H - 29, p->h2.c_str(), dim);
  fit(3, H - 19, p->h3.c_str(), faint);
  int x = 3;
  x = fit(x, H - 9, p->kind == 'C' ? "CLOSING" : "ICE-IN", px::hex(0x8FD8FF)) + 6;
  x = fit(x, H - 9, "ICE-OUT", px::hex(0xFFB060)) + 6;
  x = fit(x, H - 9, "DASHED TYPICAL", faint) + 6;
  if (p->kind == 'U') fit(x, H - 9, "COVER", px::hex(0xF0A0C8));
}

// ---- map of the lakes -----------------------------------------------------------------------------------------------------
inline MapView main_view() { return {-71.5f, 45.0f, 62.0f, 110, 100, 0, 12, W - 1, H - 35}; }
inline MapView inset_view() { return {-88.2f, 47.6f, 14.0f, 186, 174, 136, 150, W - 2, H - 37}; }
inline void lake_xy(const Lake &l, float &x, float &y) { (l.kind == 'U' ? inset_view() : main_view()).xy(l.lon, l.lat, x, y); }
inline void build_map() {
  if (!mapbg) mapbg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  if (!mapbg) return;
  uint16_t *save = px::buf;
  px::buf = mapbg;
  px::fill(px::hex(0x08131F));
  int nruns = sizeof(ICEOUT_RUNS) / sizeof(ICEOUT_RUNS[0]) / 3;
  MapView v = main_view(), q = inset_view();
  draw_runs(v, ICEOUT_PTS, ICEOUT_RUNS, nruns, 1, px::hex(0x2C4A60));
  draw_runs(v, ICEOUT_PTS, ICEOUT_RUNS, nruns, 0, px::hex(0x4F8A78));
  px::rect(q.x0 - 1, q.y0 - 1, q.x1 - q.x0 + 3, q.y1 - q.y0 + 3, px::hex(0x0B1826));
  draw_runs(q, ICEOUT_PTS, ICEOUT_RUNS, nruns, 3, px::hex(0x2C4A60));
  draw_runs(q, ICEOUT_PTS, ICEOUT_RUNS, nruns, 2, px::hex(0x4F8A78));
  uint16_t box = px::hex(0x233649);
  px::hline(q.x0 - 1, q.y0 - 1, q.x1 - q.x0 + 3, box), px::hline(q.x0 - 1, q.y1 + 1, q.x1 - q.x0 + 3, box);
  px::vline(q.x0 - 1, q.y0 - 1, q.y1 - q.y0 + 3, box), px::vline(q.x1 + 1, q.y0 - 1, q.y1 - q.y0 + 3, box);
  px::buf = save;
  map_dirty = false;
}
inline void draw_map() {
  if (map_dirty) build_map();
  if (mapbg) memcpy(px::buf, mapbg, W * H * 2);
  else px::fill(px::hex(0x08131F));
  uint16_t white = px::hex(C_WHITE), dim = px::hex(0x8A9BB0), faint = px::hex(C_FAINT), shadow = px::hex(0x02060A);
  px::rect(0, 0, W, 12, px::hex(0x0D1925));
  px::text(3, 2, "LAKES", dim);
  for (auto &l : lakes) {
    float fx, fy;
    lake_xy(l, fx, fy);
    int x = (int) fx, y = (int) fy;
    px::disc(x, y, 4, shadow);
    px::disc(x, y, 3, stage_colour(l.stage));
    if (l.id == sel_id)
      for (int a = 0; a < 24; a++) px::put((int) (x + cosf(a * 0.262f) * 7.5f), (int) (y + sinf(a * 0.262f) * 7.5f), white);
    char b[20];
    snprintf(b, sizeof b, "%s", l.name.c_str());
    char *sp = strstr(b, " LAKE");   // short names on the map
    if (sp) *sp = 0;
    const char *nm = strncmp(b, "LAKE ", 5) == 0 ? b + 5 : b;
    int tw = px::text_width(nm), tx = l.kind == 'S' || l.kind == 'R' ? x - tw - 8 : x + 8, ty = y - 3;
    if (l.kind == 'U') tx = x - tw / 2, ty = y + 8;
    if (l.kind == 'C') tx = x - tw / 2, ty = y + 9;
    tx = std::max(2, std::min(W - 2 - tw, tx));
    px::text(tx + 1, ty + 1, nm, shadow), px::text(tx, ty, nm, white);
  }
  px::rect(0, H - 34, W, 34, px::hex(0x0D1925));
  px::hline(0, H - 34, W, px::hex(0x233649));
  Lake *p = selected();
  if (p) {
    char b[48];
    px::text(3, H - 31, p->name.c_str(), white);
    state_text(*p, b, sizeof b);
    px::text(3, H - 21, b, stage_colour(p->stage));
    if (!std::isnan(p->cover)) {
      snprintf(b, sizeof b, "COVER %d%% %s", (int) lroundf(p->cover), p->csrc == 'M' ? "GLERL" : "EST");
      fit_right(120, H - 21, b, dim);
    }
  }
  static const char *const LG[] = {"OPEN", "FREEZING", "ICE", "BREAKING UP"};
  static const char LS[] = {'O', 'F', 'I', 'B'};
  int x = 3;
  for (int i = 0; i < 4; i++) {
    px::rect(x, H - 9, 5, 7, stage_colour(LS[i]));
    x = fit(x + 8, H - 9, LG[i], faint) + 8;
  }
}

// ---- data from the PC ------------------------------------------------------------------------------------------
inline Lake *find(const std::string &id) {
  for (auto &l : lakes)
    if (l.id == id) return &l;
  return nullptr;
}
inline void select_changed() {
  update_look();
  for (auto &f : flakes) f.sp = 0;
  build_now();
}
inline void update(const std::string &data) {
  if (!ensure()) return;
  size_t pos = 0;
  static std::string f[42];
  bool got = false, sel_hit = false;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 42);
    if (n >= 3 && f[0] == "sky") {
      look.L.phase = nz(fnum(f[2]), 0.5f);
      got = true;
    } else if (n >= 39 && f[0] == "lk") {
      Lake *p = find(f[1]);
      if (!p) {
        if ((int) lakes.size() >= MAXL) continue;
        lakes.emplace_back();
        p = &lakes.back();
        p->id = f[1], p->slot = (int) lakes.size() - 1;
        for (int i = 0; i < 4 * ND; i++) ser(*p, 0)[i] = NONE16;
      }
      p->name = f[2], p->kind = f[3].empty() ? 'M' : f[3][0], p->lat = fnum(f[4]), p->lon = fnum(f[5]);
      p->sun_el = fnum(f[6]), p->sun_az = fnum(f[7]), p->moon_el = fnum(f[8]), p->moon_az = fnum(f[9]);
      p->month = atoi(f[10].c_str()), p->doy = atoi(f[11].c_str()), p->temp = fnum(f[12]), p->wind = fnum(f[13]);
      p->wdir = fnum(f[14]), p->cloud = fnum(f[15]), p->wcode = fnum(f[16]), p->snow = fnum(f[17]);
      p->stage = f[18].empty() ? 'O' : f[18][0], p->ice = nz(fnum(f[19]), 0), p->frac = nz(fnum(f[20]), 0);
      p->cover = fnum(f[21]), p->csrc = f[22].empty() ? 'E' : f[22][0], p->in_doy = fnum(f[23]), p->ice_days = fnum(f[24]);
      p->out_doy = fnum(f[25]), p->typ_in = fnum(f[26]), p->insrc = f[27].empty() ? 'E' : f[27][0], p->typ_out = fnum(f[28]);
      p->early = fnum(f[29]), p->early_y = fnum(f[30]), p->late = fnum(f[31]), p->late_y = fnum(f[32]);
      p->derby = f[33] == "1", p->ship = atoi(f[34].c_str()), p->steam = f[35] == "1", p->water = fnum(f[36]);
      p->weekend = f[37] == "1", p->hour = atoi(f[38].c_str()), p->text = n > 39 ? f[39] : "";
      p->rx = esphome::millis();
      got = true;
      if (p->id == sel_id || lakes.size() == 1) sel_hit = true;
    } else if (n >= 3 && f[0].size() == 2) {
      Lake *p = find(f[1]);
      if (!p) continue;
      if (f[0] == "h1") p->h1 = f[2];
      else if (f[0] == "h2") p->h2 = f[2];
      else if (f[0] == "h3") p->h3 = f[2];
      else if (f[0] == "ih") parse_series(f[2], ser(*p, 0), ND);
      else if (f[0] == "tm") parse_series(f[2], ser(*p, 1), ND);
      else if (f[0] == "cv") parse_series(f[2], ser(*p, 2), ND);
      else if (f[0] == "ca") parse_series(f[2], ser(*p, 3), ND);
    }
  }
  if (!got) return;
  bool first = rx_ms == 0;
  rx_ms = esphome::millis();
  if (first || sel_hit) {
    char st = look.stage, kd = look.kind;
    int sh = look.shacks;
    update_look();
    if (first || st != look.stage || kd != look.kind || sh != look.shacks) built = false;   // rebuilt over the next frames, a slice each
    restart = true;
  }
}
inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

inline void select_step(int d) {
  if (lakes.empty()) return;
  int i = 0, n = (int) lakes.size();
  for (int k = 0; k < n; k++)
    if (lakes[k].id == sel_id) i = k;
  sel_id = lakes[(i + d + n) % n].id;
  select_changed();
}
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  if (e == px::SWIPE_UP) view = std::min(2, view + 1);
  else if (e == px::SWIPE_DOWN) view = std::max(0, view - 1);
  else if (e == px::TAP && view == 2) {
    float best = 22 * 22;
    std::string hit;
    for (auto &l : lakes) {
      float x, y;
      lake_xy(l, x, y);
      float d = (x - px::event_x) * (x - px::event_x) + (y - px::event_y) * (y - px::event_y);
      if (d < best) best = d, hit = l.id;
    }
    if (!hit.empty()) sel_id = hit, select_changed(), view = 0;
  } else if (e == px::TAP || e == px::SWIPE_LEFT) select_step(1);
  else if (e == px::SWIPE_RIGHT) select_step(-1);
}

// ---- entry points ------------------------------------------------------------------------------------------------
// Nothing is allocated at boot. The scene buffers come from PSRAM the first time a frame is drawn or data
// arrives, and every pointer is checked: with no memory the firmware idles instead of crashing.
inline void init() {}
inline bool ensure() {
  if (ready) return true;
  if (!px::buf || !px::prev) return false;
  auto ps = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); };
  if (!scene) scene = (uint16_t *) ps(W * SH * 2);
  if (!back) back = (uint16_t *) ps(W * SH * 2);
  if (!series) {
    series = (int16_t *) ps(MAXL * 4 * ND * 2);
    if (series)
      for (int i = 0; i < MAXL * 4 * ND; i++) series[i] = NONE16;
  }
  if (!scene || !back || !series) return false;
  memset(scene, 0, W * SH * 2);
  memset(back, 0, W * SH * 2);
  ready = true;
  update_look();
  restart = true, built = false;
  last_ms = esphome::millis();
  return true;
}
inline Stat stat;
inline void frame() {
  if (!ensure()) return;
  uint32_t t0 = esphome::micros();
  uint32_t now = esphome::millis();
  float dt = clampf((now - last_ms) / 1000.0f, 0.0f, 0.25f);
  last_ms = now;
  frame_no++;
  t_s += dt;
  handle_touch();
  if (rx_ms && now - rx_ms > 3 * 3600000u) lakes.clear(), rx_ms = 0, select_changed();
  if (view == 1) {
    draw_chart();
  } else if (view == 2) {
    draw_map();
  } else {
    if (part == 0 && frame_no % 5 == 0) update_look();
    cloud_x += dt * (0.25f + look.wind * 0.05f) * (look.cross >= 0 ? -1 : 1);
    if (frame_no % 3 == 0 || restart || !built) scene_step();
    memcpy(px::buf, scene, W * SH * 2);
    if (built) actors(dt);
    draw_strip(selected());
  }
  px::present();
  stat.add("iceout", esphome::micros() - t0, now);
}

}  // namespace iceout

#pragma GCC pop_options
