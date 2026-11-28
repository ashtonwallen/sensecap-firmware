// Rivers: Maine's rivers right now, from the USGS stream gauges, as a living river scene.
// Still camera looking upstream at each gauge's falls, rapids, dam or bend. The amount of water over the
// ledge, its speed, the whitewater and spray and how far it climbs the banks and the marker post follow the
// live flow against that gauge's normal for the date (USGS daily percentiles). Ice grows from the banks in a
// cold week and closes over when the gauge reports ice; trees and ground follow the season and the snow depth;
// sky, light, rain, snow and fog are the real ones. Anglers, a kayaker, a heron or a moose turn up when the
// conditions suit them; logs come down in high water; the red band on the post is the NWS flood stage.
// Bottom strip: river and place, flow and height, percent of normal with the trend, water and air temperature.
// Touch: tap or swipe sideways for the next / previous gauge; swipe up for the map of Maine (dots coloured by
// percent of normal, river lines as wide as their flow; tap a gauge to open it); swipe down for the gauge's
// seven-day hydrograph against the normal band. Left alone for a quarter of an hour it returns to whichever
// gauge is most unusual.
// Drawn at 160x160, shown at 3x through pixels.h (no LVGL). Data from companion/sensecap/rivers.py through
// set_rivers (one message per gauge):
//   sky  sun_el sun_az moon_el moon_az moon_phase unix_time day_of_year utc_offset_s
//   g    id name place kind lat lon heading wild age_min flow stage water_c pct class change_6h ice air_c cloud
//        wcode precip snow_cm wind mean7_c action_ft minor_ft flood_cat crest_ft crest_h unusual p10 p25 p50 p75 p90
//   h    id 84 flows, 2 h apart, oldest first      n   id p25 x8 ; p75 x8 ; p50 x8
#pragma once

#define PX_W 160
#define PX_H 160
#define PX_SCALE 3
#include "pixels.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "esphome/core/log.h"
#include "river_paths.h"

#pragma GCC push_options
#pragma GCC optimize("O2")

namespace rivers {

static_assert(px::W == 160 && px::H == 160, "rivers.h must be included before pixels.h");

static const int W = 160, H = 160, STRIP_Y = 124, VH = 124, MAXG = 24, NH = 84;
static const float PI = 3.14159265f, DEG = 0.017453293f;

struct Gauge {
  char id[10], name[24], place[18], cat[10], kind;
  float lat, lon, head, age, flow, stage, wtemp, pct, cls, chg, air, cloud, wcode, precip, snow, wind, mean7;
  float action, minor, crest, crest_h, unusual, p[5], hist[NH], lo[8], hi[8], med[8];
  uint8_t wild, ice, has_hist, has_band;
};
inline Gauge *gs = nullptr;
inline int ng = 0, sel = 0;
inline bool picked = false;          // a gauge has been chosen (by touch or as the most unusual)
inline float sun_el = 30, sun_az = 180, moon_el = -20, moon_az = 0, moon_phase = 0.5f;
inline int doy = 180, tz = -18000;
inline uint32_t unix0 = 0, rx_ms = 0, touch_ms = 0, last_ms = 0, frame_no = 0;
inline int view = 0;                 // 0 scene, 1 map, 2 hydrograph
inline bool dirty = true, map_dirty = true;
inline float t_s = 0;

// ---- buffers (PSRAM) ------------------------------------------------------------------------------------
inline uint16_t *stat = nullptr, *wb = nullptr, *wu = nullptr, *wv = nullptr, *mapbg = nullptr;
inline uint8_t *wk = nullptr, *wf = nullptr, *wsp = nullptr, *wa = nullptr, *tile = nullptr;
inline uint16_t skyrow[H];
inline int8_t lipdy[W];

// ---- what the scene is drawn with -------------------------------------------------------------------------
struct Cond {
  float ff, lvl, speed, ice, light, lr, lg, lb, cover, fog, pint, turbid, air;
  int season, precip, seed;       // season 0 winter, 1 spring, 2 summer, 3 autumn colour, 4 bare autumn
  bool snow, night, flood_mark, thunder;
  char kind;
};
inline Cond cd;
inline int far_y = 50, f0 = 50, f1 = 50;   // far shore row, top and foot of the falls or dam
inline uint16_t c_foam, c_hl, c_dk, c_veil, c_deep;

// ---- helpers ---------------------------------------------------------------------------------------------
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float smooth(float a, float b, float v) {
  float t = clampf((v - a) / (b - a), 0, 1);
  return t * t * (3 - 2 * t);
}
inline float nz(float v, float d) { return std::isnan(v) ? d : v; }
inline uint32_t hash2(int a, int b) {
  uint32_t h = (uint32_t) a * 374761393u + (uint32_t) b * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
inline float hashf(int a, int b) { return (hash2(a, b) & 0xFFFF) / 65536.0f; }
inline float n1(float x, int seed) {  // smooth 1-D noise, 0..1
  int i = (int) floorf(x);
  float f = x - i, a = hashf(i, seed), b = hashf(i + 1, seed);
  return a + (b - a) * f * f * (3 - 2 * f);
}
inline uint16_t rgbi(int r, int g, int b) {
  return px::rgb(r < 0 ? 0 : r > 255 ? 255 : r, g < 0 ? 0 : g > 255 ? 255 : g, b < 0 ? 0 : b > 255 ? 255 : b);
}
inline uint16_t lit(float r, float g, float b) { return rgbi(r * cd.lr, g * cd.lg, b * cd.lb); }
inline uint16_t bl(uint16_t a, uint16_t b, int k) {  // k 0..32
  if (k <= 0) return a;
  if (k >= 32) return b;
  uint32_t x = (a | ((uint32_t) a << 16)) & 0x07E0F81F, y = (b | ((uint32_t) b << 16)) & 0x07E0F81F;
  uint32_t r = (x + (((y - x) * k) >> 5)) & 0x07E0F81F;
  return (uint16_t) (r | (r >> 16));
}
// static painting: into stat[], clearing any water there
inline void P(int x, int y, uint16_t c) {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  stat[y * W + x] = c, wk[y * W + x] = 0;
}
inline void sdisc(int cx, int cy, int r, uint16_t c) {
  for (int j = -r; j <= r; j++)
    for (int i = -r; i <= r; i++)
      if (i * i + j * j <= r * r + r / 2) P(cx + i, cy + j, c);
}
inline void sline(int x0, int y0, int x1, int y1, uint16_t c) {
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
  while (true) {
    P(x0, y0, c);
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) err += dy, x0 += sx;
    if (e2 <= dx) err += dx, y0 += sy;
  }
}
inline Gauge *cur() { return ng ? gs + (sel < ng ? sel : 0) : nullptr; }

inline void make_tile() {
  static const int per[4] = {64, 32, 16, 8};
  static const float amp[4] = {0.5f, 0.27f, 0.15f, 0.08f};
  for (int y = 0; y < 256; y++)
    for (int x = 0; x < 256; x++) {
      float v = 0;
      for (int o = 0; o < 4; o++) {
        int p = per[o], n = 256 / p, xi = x / p, yi = y / p;
        float fx = (x % p) / (float) p, fy = (y % p) / (float) p;
        fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
        float a = hashf(xi % n, yi % n + o * 97), b = hashf((xi + 1) % n, yi % n + o * 97);
        float c = hashf(xi % n, (yi + 1) % n + o * 97), d = hashf((xi + 1) % n, (yi + 1) % n + o * 97);
        v += amp[o] * (a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy);
      }
      tile[y * 256 + x] = (uint8_t) clampf((v - 0.5f) * 2.3f * 255 + 128, 0, 255);
    }
}

// ---- conditions from the readings ---------------------------------------------------------------------------
inline void set_cond() {
  Gauge *g = cur();
  float ratio = g && !std::isnan(g->pct) ? g->pct / 100.0f : 1.0f;
  float lg2 = log2f(std::max(ratio, 0.02f));
  cd.kind = g ? g->kind : 'F';
  cd.seed = g ? (int) (hash2(atoi(g->id), 7) & 0xFFF) : 1;
  cd.ff = clampf(0.45f + 0.22f * lg2, 0.08f, 1.0f);
  cd.lvl = clampf(0.4f + 0.2f * lg2, 0.05f, 0.84f);
  cd.flood_mark = g && !std::isnan(g->action);
  if (cd.flood_mark && !std::isnan(g->stage) && g->stage >= g->action) {
    float top = !std::isnan(g->minor) && g->minor > g->action ? g->minor : g->action + 2;
    cd.lvl = 0.85f + 0.15f * clampf((g->stage - g->action) / (top - g->action + 1), 0, 1);
    cd.ff = std::max(cd.ff, 0.92f);
  }
  cd.speed = 0.45f + 1.3f * cd.ff;
  cd.turbid = clampf((lg2 - 0.8f) / 1.6f, 0, 1);
  if (cd.lvl > 0.84f) cd.turbid = std::max(cd.turbid, 0.85f);
  cd.air = g ? nz(g->air, 8) : 8;
  float mean7 = g ? nz(g->mean7, 8) : 8, snow = g ? nz(g->snow, 0) : 0;
  cd.ice = clampf((-1.0f - mean7) / 6.0f, 0, 1);
  if (g && g->ice) cd.ice = std::max(cd.ice, 0.9f);
  if (g && !std::isnan(g->wtemp) && g->wtemp > 2) cd.ice = 0;
  cd.snow = snow >= 2;
  cd.season = doy < 95 ? 0 : doy < 140 ? 1 : doy < 262 ? 2 : doy < 303 ? 3 : doy < 335 ? 4 : 0;
  cd.cover = g ? clampf(nz(g->cloud, 40) / 100.0f, 0, 1) : 0.4f;
  int code = g ? (int) nz(g->wcode, 0) : 0;
  bool snowing = (code >= 71 && code <= 77) || code == 85 || code == 86;
  bool raining = (code >= 51 && code <= 67) || (code >= 80 && code <= 82) || code >= 95;
  float mm = g ? nz(g->precip, 0) : 0;
  cd.precip = 0, cd.pint = 0;
  if (snowing || raining || mm > 0.05f) {
    cd.precip = (snowing || (cd.air <= 0.5f && code < 95)) ? 2 : 1;
    float lvl = (code == 51 || code == 61 || code == 71 || code == 80 || code == 85) ? 0.3f
                : (code == 53 || code == 63 || code == 73 || code == 81) ? 0.6f : 0.9f;
    if (!(snowing || raining)) lvl = 0.25f;
    cd.pint = clampf(std::max(lvl, mm / 4.0f), 0.15f, 1.0f);
  }
  cd.thunder = code >= 95;
  cd.fog = (code == 45 || code == 48) ? 0.8f : cd.precip ? 0.25f * cd.pint : 0;
  // light: level and colour from the sun, a little from the moon
  float el = sun_el, day = smooth(-6, 8, el), warm = clampf(1 - fabsf(el - 2) / 9, 0, 1) * (1 - cd.cover * 0.7f);
  float moon = moon_el > 0 ? 0.09f * sinf(moon_phase * PI) * (1 - cd.cover * 0.8f) : 0;
  float nr = 0.27f + moon * 1.6f, ng_ = 0.33f + moon * 1.7f, nb = 0.50f + moon * 1.9f;
  float dim = 1 - 0.3f * cd.cover * cd.cover - (cd.precip ? 0.15f * cd.pint : 0);
  cd.lr = lerp(nr, dim * lerp(1.0f, 1.0f, warm), day), cd.lg = lerp(ng_, dim * lerp(1.0f, 0.84f, warm), day);
  cd.lb = lerp(nb, dim * lerp(1.0f, 0.68f, warm), day);
  cd.light = (cd.lr + cd.lg + cd.lb) / 3;
  cd.night = el < -5;
}

// ---- sky ----------------------------------------------------------------------------------------------------
struct Key { float el; uint8_t hr, hg, hb, zr, zg, zb; };
static const Key SKYK[] = {
    {-18, 14, 20, 34, 5, 8, 18},      {-12, 22, 28, 48, 8, 12, 26},      {-7, 48, 52, 84, 14, 20, 46},
    {-3, 170, 100, 96, 40, 52, 100},  {0, 236, 150, 104, 66, 92, 150},   {4, 246, 196, 140, 84, 128, 190},
    {10, 200, 214, 222, 74, 132, 205}, {30, 176, 204, 228, 52, 110, 196}, {90, 170, 200, 228, 40, 96, 186},
};
inline int sky_h[3], sky_z[3];
inline void sky_key() {
  int n = sizeof(SKYK) / sizeof(SKYK[0]), i = 1;
  while (i < n - 1 && sun_el > SKYK[i].el) i++;
  const Key &a = SKYK[i - 1], &b = SKYK[i];
  float t = clampf((sun_el - a.el) / (b.el - a.el), 0, 1);
  sky_h[0] = lerp(a.hr, b.hr, t), sky_h[1] = lerp(a.hg, b.hg, t), sky_h[2] = lerp(a.hb, b.hb, t);
  sky_z[0] = lerp(a.zr, b.zr, t), sky_z[1] = lerp(a.zg, b.zg, t), sky_z[2] = lerp(a.zb, b.zb, t);
  float ov = cd.cover * cd.cover * 0.8f;
  for (int k = 0; k < 3; k++) {
    float gh = (sky_h[0] + sky_h[1] + sky_h[2]) / 3.0f, gz = (sky_z[0] + sky_z[1] + sky_z[2]) / 3.0f;
    sky_h[k] = lerp(sky_h[k], gh * 0.94f, ov), sky_z[k] = lerp(sky_z[k], gz, ov);
  }
}
inline uint16_t haze(uint16_t c, float k) {  // toward the horizon colour
  return bl(c, rgbi(sky_h[0], sky_h[1], sky_h[2]), (int) (clampf(k + cd.fog * (0.3f + k), 0, 0.95f) * 32));
}
inline bool sky_xy(float el, float az, float head, int &x, int &y) {
  float rel = az - head;
  while (rel > 180) rel -= 360;
  while (rel < -180) rel += 360;
  if (fabsf(rel) > 60) return false;
  x = 80 + (int) (tanf(rel * DEG) * 120);
  y = far_y - (int) (tanf(el * DEG) * 120);
  return y > -6;
}
inline void paint_sky(float head) {
  sky_key();
  float lit_t = smooth(-4, 6, sun_el);
  float warm = clampf(sun_el > -5 && sun_el < 9 ? 1 - fabsf(sun_el - 2) / 7 : 0, 0, 1) * (1 - cd.cover * 0.6f);
  float dull = 1 - 0.45f * cd.cover;
  int cr = lerp(lerp(34, 238, lit_t), 255, warm * 0.8f) * dull, cg = lerp(lerp(33, 238, lit_t), 168, warm * 0.8f) * dull;
  int cb = lerp(lerp(40, 242, lit_t), 130, warm * 0.8f) * dull;
  int dr = lerp(22, 112, lit_t) * (1 - 0.3f * cd.cover), dg = lerp(22, 118, lit_t) * (1 - 0.3f * cd.cover);
  int db = lerp(28, 128, lit_t) * (1 - 0.3f * cd.cover);
  int thr = (int) (250 - cd.cover * 215);
  bool stars = sun_el < -7;
  int sx = -99, sy = -99, mx = -99, my = -99;
  bool sun_vis = sun_el > -2 && sky_xy(sun_el, sun_az, head, sx, sy);
  bool moon_vis = moon_el > -1 && sky_xy(moon_el, moon_az, head, mx, my);
  for (int y = 0; y < VH; y++) {
    float t = powf(clampf((float) (far_y - y) / (far_y + 6), 0, 1), 0.6f);
    int r0 = lerp(sky_h[0], sky_z[0], t), g0 = lerp(sky_h[1], sky_z[1], t), b0 = lerp(sky_h[2], sky_z[2], t);
    int ar = 0, ag = 0, ab = 0;
    for (int x = 0; x < W; x++) {
      int v = tile[(((y * 5 + cd.seed) & 255) << 8) | ((x * 3 / 2 + y + cd.seed * 3) & 255)];
      float a = clampf((v - thr) / 34.0f, 0, 1) * clampf((far_y - y) / 8.0f + 0.4f, 0, 1);
      int r = r0, g = g0, b = b0;
      if (sun_vis) {
        float d2 = (x - sx) * (x - sx) + (y - sy) * (y - sy);
        float glow = (1 - cd.cover * 0.7f) * (sun_el > 6 ? 70 : 110) / (1 + d2 * 0.012f);
        r += glow, g += glow * (sun_el > 6 ? 0.95f : 0.7f), b += glow * (sun_el > 6 ? 0.8f : 0.45f);
      }
      if (stars && a < 0.5f) {
        uint32_t h = hash2(x * 7 + 3, y * 13 + 1);
        if ((h & 1023) < 6) {
          float s = (90 + (h >> 12 & 127)) * (1 - a * 2) * smooth(-7, -13, sun_el);
          r += s, g += s, b += s + 16;
        }
      }
      if (a > 0) {
        float sh = clampf((v - thr) / 80.0f, 0, 1);
        r = lerp(r, lerp(cr, dr, sh), a), g = lerp(g, lerp(cg, dg, sh), a), b = lerp(b, lerp(cb, db, sh), a);
      }
      stat[y * W + x] = rgbi(r, g, b), wk[y * W + x] = 0;
      ar += r, ag += g, ab += b;
    }
    skyrow[y] = rgbi(ar / W, ag / W, ab / W);
  }
  auto body = [&](int cx, int cy, bool moon) {
    for (int j = -3; j <= 3; j++)
      for (int i = -3; i <= 3; i++) {
        if (i * i + j * j > 10 || cx + i < 0 || cx + i >= W || cy + j < 0 || cy + j >= VH) continue;
        int v = tile[((((cy + j) * 5 + cd.seed) & 255) << 8) | (((cx + i) * 3 / 2 + cy + j + cd.seed * 3) & 255)];
        int k = (int) (32 * (1 - clampf((v - thr) / 34.0f, 0, 1) * 0.9f));
        uint16_t c = rgbi(255, sun_el > 8 ? 250 : 200 + sun_el * 6, sun_el > 8 ? 232 : 120 + sun_el * 10);
        if (moon) {
          float kk = cosf(moon_phase * 2 * PI), xn = i / 3.2f, yn = j / 3.2f, lim = sqrtf(std::max(0.0f, 1 - yn * yn));
          bool lt = (moon_phase < 0.5f ? xn : -xn) >= kk * lim;
          c = lt ? rgbi(236, 236, 222) : rgbi(50, 56, 74);
          if (!lt) k /= 4;
          k = (int) (k * (1 - 0.55f * smooth(-4, 6, sun_el)));
        }
        stat[(cy + j) * W + cx + i] = bl(stat[(cy + j) * W + cx + i], c, k);
      }
  };
  if (sun_vis) body(sx, sy, false);
  if (moon_vis) body(mx, my, true);
}

// ---- trees, rocks ---------------------------------------------------------------------------------------------
inline uint16_t snow_c(float shade) { return lit(lerp(232, 168, shade), lerp(238, 184, shade), lerp(246, 214, shade)); }
inline uint16_t ground_c(int x, int y) {
  float n = hashf(x, y * 3 + cd.seed);
  if (cd.snow) return snow_c(n * 0.35f + (hashf(x / 5, y / 3) > 0.8f ? 0.3f : 0));
  static const uint8_t G[5][3] = {{104, 96, 76}, {96, 122, 62}, {66, 100, 50}, {124, 106, 58}, {108, 96, 70}};
  const uint8_t *g = G[cd.season];
  float k = 0.82f + n * 0.36f;
  return lit(g[0] * k, g[1] * k, g[2] * k);
}
inline void spruce(int x, int base, int h, float hz) {
  int w = std::max(2, h * 2 / 5);
  for (int j = 0; j < h; j++) {
    int tier = j % 4;
    int hw = (int) ((float) j / h * w * 0.8f + tier * 0.45f + 0.3f);
    for (int i = -hw; i <= hw; i++) {
      float k = 0.8f + 0.4f * hashf(x + i, base - j) - (i > 0 ? 0.18f : 0);
      uint16_t c = lit(20 * k, 54 * k, 40 * k);
      if (cd.snow && tier == 0 && i <= 0 && j > 1) c = snow_c(0.2f);
      P(x + i, base - h + j, haze(c, hz));
    }
  }
  P(x, base, haze(lit(50, 38, 30), hz));
}
inline void leafy(int x, int base, int h, int seed, float hz) {
  bool birch = seed % 3 == 0;
  uint16_t trunk = haze(birch ? lit(214, 212, 200) : lit(74, 60, 50), hz);
  int th = h * 55 / 100;
  for (int j = 0; j <= th; j++) {
    P(x, base - j, birch && (j * 7 + seed) % 5 == 0 ? haze(lit(40, 40, 40), hz) : trunk);
    if (h > 16) P(x + 1, base - j, haze(birch ? lit(170, 170, 164) : lit(54, 44, 38), hz));
  }
  bool bare = cd.season == 0 || cd.season == 4;
  if (bare) {
    uint16_t tw = haze(birch ? lit(170, 166, 158) : lit(92, 80, 74), hz);
    int nb = 5 + seed % 3;
    for (int b = 0; b < nb; b++) {
      float a = -PI / 2 + (b - (nb - 1) / 2.0f) * 0.42f + (hashf(seed, b) - 0.5f) * 0.3f;
      float len = h * (0.34f + 0.2f * hashf(seed, b + 9));
      int y0 = base - th + (int) (b % 2 ? h * 0.12f : 0), ex = x + (int) (cosf(a) * len), ey = y0 + (int) (sinf(a) * len);
      sline(x, y0, ex, ey, tw);
      if (h > 12) {
        sline((x + ex) / 2, (y0 + ey) / 2, (x + ex) / 2 + (int) (cosf(a + 0.7f) * len * 0.4f), (y0 + ey) / 2 + (int) (sinf(a + 0.7f) * len * 0.4f), tw);
        sline((x + ex) / 2, (y0 + ey) / 2, (x + ex) / 2 + (int) (cosf(a - 0.6f) * len * 0.4f), (y0 + ey) / 2 + (int) (sinf(a - 0.6f) * len * 0.4f), tw);
      }
    }
    return;
  }
  static const uint8_t AUT[4][3] = {{206, 92, 34}, {224, 156, 44}, {172, 52, 36}, {214, 184, 64}};
  int r0 = 48, g0 = 108, b0 = 48;
  if (cd.season == 1) r0 = 122, g0 = 168, b0 = 78;
  if (cd.season == 3) r0 = AUT[seed % 4][0], g0 = AUT[seed % 4][1], b0 = AUT[seed % 4][2];
  if (birch && cd.season == 3) r0 = 226, g0 = 190, b0 = 60;
  int cr = std::max(2, h * 26 / 100), cy = base - h * 68 / 100;
  for (int b = 0; b < 5; b++) {
    int ox = (int) ((hashf(seed, b + 20) - 0.5f) * cr * 2.2f), oy = (int) ((hashf(seed, b + 30) - 0.5f) * cr * 1.6f), r = cr - (b > 2);
    for (int j = -r; j <= r; j++)
      for (int i = -r; i <= r; i++) {
        if (i * i + j * j > r * r + r / 2) continue;
        float k = 0.78f + 0.3f * hashf(x + ox + i, cy + oy + j) - (i + j) * 0.05f;
        P(x + ox + i, cy + oy + j, haze(lit(r0 * k, g0 * k, b0 * k), hz));
      }
  }
}
// a boulder: light on top, dark at the waterline, snow cap in winter
inline void rock(int cx, int cy, int rx, int ry, bool wet) {
  for (int j = -ry; j <= 0; j++)
    for (int i = -rx; i <= rx; i++) {
      float d = (float) (i * i) / (rx * rx + 0.5f) + (float) (j * j) / (ry * ry + 0.5f);
      if (d > 1.05f) continue;
      float k = 0.62f + 0.5f * (-j / (float) (ry + 1)) - i * 0.04f + 0.14f * hashf(cx + i, cy + j);
      if (wet && j > -2) k *= 0.6f;
      uint16_t c = lit(118 * k, 114 * k, 110 * k);
      if (cd.snow && j <= -ry + (ry > 2 ? 1 : 0) && d < 0.9f) c = snow_c(0.1f);
      P(cx + i, cy + j, c);
    }
}
// foam around something standing in the current: a pillow upstream (above), a wake trailing below
inline void wake(int cx, int cy, int r, int strength) {
  for (int j = -3; j <= 4 + r * 3; j++)
    for (int i = -r - 3 - j / 3; i <= r + 3 + j / 3; i++) {
      int x = cx + i, y = cy + j;
      if (x < 0 || x >= W || y < 0 || y >= VH || wk[y * W + x] != 1) continue;
      float edge = fabsf((float) i) / (r + 2 + j * 0.3f);
      float a = j <= 0 ? (1 - edge) * (1 + j / 4.0f) : (0.3f + 0.7f * edge) * expf(-j / (2.5f + r)) * (edge < 1.1f);
      int v = wf[y * W + x] + (int) (strength * clampf(a, 0, 1));
      wf[y * W + x] = v > 255 ? 255 : v;
    }
}

// ---- the river ----------------------------------------------------------------------------------------------------
// one water pixel: texture coordinates in perspective, speed, foam
inline void water(int x, int y, int foam, float speed) {
  if (x < 0 || x >= W || y < 0 || y >= VH) return;
  int i = y * W + x;
  float Z = 620.0f / (y - (far_y - 8) + 1);
  wk[i] = 1;
  wu[i] = (uint16_t) (int) ((x - 80) * Z * 5.6f);
  wv[i] = (uint16_t) (int) (Z * 640);
  wsp[i] = (uint8_t) clampf(speed * 64, 4, 255);
  wf[i] = (uint8_t) clampf(foam, 0, 255);
  wa[i] = (uint8_t) clampf(160 / (Z * 0.25f + 1), 6, 64);
}
struct Edge { float l, r; };
inline float top0, bot_l, bot_r, top_l, top_r;   // lower river: its top row and its edges there and at the bottom
inline Edge edge(int y) {
  float t = clampf((y - top0) / (VH - top0), 0, 1), s = powf(t, 1.25f);
  float spread = (cd.lvl - 0.4f) * (10 + 42 * t);
  return {lerp(top_l, bot_l, s) - spread + (n1(y * 0.21f, cd.seed) - 0.5f) * 5 * (0.4f + t),
          lerp(top_r, bot_r, s) + spread + (n1(y * 0.19f, cd.seed + 5) - 0.5f) * 5 * (0.4f + t)};
}
inline Edge edge_normal(int y) {
  float keep = cd.lvl;
  cd.lvl = 0.4f;
  Edge e = edge(y);
  cd.lvl = keep;
  return e;
}

inline void curtain(int x, int ya, int yb, float cov, uint16_t glass) {
  for (int y = ya; y < yb; y++) {
    if (x < 0 || x >= W || y < 0 || y >= VH) continue;
    int i = y * W + x;
    wk[i] = 2, wsp[i] = (uint8_t) std::min(255, y - ya), wf[i] = (uint8_t) clampf(cov * 255, 0, 255), wb[i] = glass;
  }
}

inline void paint_land(float rise_l, float rise_r, float reach_l, float reach_r) {
  // far hills
  bool green = cd.season == 1 || cd.season == 2;
  for (int x = 0; x < W; x++) {
    int y1 = far_y - 13 - (int) (10 * n1(x * 0.021f, cd.seed + 1) + 4 * n1(x * 0.08f, cd.seed + 2));
    int y2 = far_y - 5 - (int) (8 * n1(x * 0.034f + 4, cd.seed + 3) + 2 * n1(x * 0.2f, cd.seed + 4));
    for (int y = y1; y < far_y; y++) {
      bool near = y >= y2;
      float k = 0.85f + 0.3f * hashf(x, y);
      uint16_t c = cd.snow ? (tile[((y * 9) & 255) << 8 | ((x * 6) & 255)] + 40 * hashf(x, y) > (near ? 118 : 96) ? snow_c(0.45f) : lit(52 * k, 70 * k, 68 * k))
                           : green ? lit(40 * k, 80 * k, 52 * k) : cd.season == 3 && hashf(x / 2, y / 2) > 0.5f ? lit(150 * k, 96 * k, 44 * k)
                                                                                                         : lit(62 * k, 70 * k, 58 * k);
      P(x, y, haze(c, near ? 0.42f : 0.68f));
    }
  }
  // the far bank's trees
  for (int x = 0; x < W; x++) {
    bool leaf = n1(x * 0.11f, cd.seed + 8) > 0.55f;
    int h = leaf ? 5 + (int) (3 * n1(x * 0.4f, cd.seed + 9)) : 4 + (int) (7 * fabsf(fmodf(x * 0.37f + hashf(x / 3, 5), 1.0f) - 0.5f) + 3 * hashf(x / 3, cd.seed));
    for (int y = far_y - h; y < far_y; y++) {
      float k = 0.75f + 0.4f * hashf(x, y);
      uint16_t c = lit(22 * k, 54 * k, 42 * k);
      if (leaf) {
        if (cd.season == 0 || cd.season == 4) c = hashf(x, y * 5) > 0.45f ? stat[y * W + x] : lit(92 * k, 82 * k, 76 * k);
        else if (cd.season == 3) c = hash2(x / 3, 2) % 3 == 0 ? lit(206 * k, 96 * k, 36 * k) : lit(222 * k, 160 * k, 48 * k);
        else if (cd.season == 1) c = lit(116 * k, 160 * k, 76 * k);
        else c = lit(48 * k, 104 * k, 50 * k);
      } else if (cd.snow && hashf(x, y * 9) > 0.7f) c = snow_c(0.3f);
      P(x, y, haze(c, 0.24f));
    }
  }
  // the land: the valley sides rise toward the edges of the picture
  for (int x = 0; x < W; x++) {
    float el = clampf((reach_l - x) / reach_l, 0, 1), er = clampf((x - reach_r) / (W - reach_r), 0, 1);
    int top = far_y - (int) (rise_l * powf(el, 1.4f) + rise_r * powf(er, 1.4f) + 2 * n1(x * 0.3f, cd.seed + 6) * (el + er > 0));
    for (int y = top; y < VH; y++) P(x, y, haze(ground_c(x, y), clampf(0.2f - (y - far_y) * 0.01f, 0, 0.2f)));
  }
}

inline void plant(float rise_l, float rise_r) {
  // trees on both banks, far ones first; they keep their place when the water rises around them
  struct T { int16_t x, y, h; uint8_t kind, seed; };
  T list[40];
  int n = 0;
  Gauge *g = cur();
  bool north = g && g->wild;
  for (int k = 0; k < 64 && n < 40; k++) {
    int y = far_y - 6 + (int) (hashf(k, cd.seed + 40) * (VH - far_y - 2));
    bool left = k % 2;
    Edge e = edge_normal(std::max(y, (int) top0));
    float room = left ? e.l : W - e.r;
    if (room < 5) continue;
    float d = 4 + hashf(k, cd.seed + 41) * (room - 4);
    int x = left ? (int) (e.l - d) : (int) (e.r + d);
    if (x < -6 || x > W + 6 || (x > 122 && y > 96)) continue;
    int h = (int) (9 + (y - far_y) * 0.42f + hashf(k, cd.seed + 42) * 8);
    list[n++] = {(int16_t) x, (int16_t) y, (int16_t) h, (uint8_t) (hashf(k, cd.seed + 43) < (north ? 0.7f : 0.45f)), (uint8_t) (hash2(k, cd.seed) & 255)};
  }
  for (int i = 1; i < n; i++)
    for (int j = i; j > 0 && list[j].y < list[j - 1].y; j--) std::swap(list[j], list[j - 1]);
  for (int i = 0; i < n; i++) {
    float hz = clampf(0.18f - (list[i].y - far_y) * 0.006f, 0, 0.2f);
    if (list[i].kind) spruce(list[i].x, list[i].y, list[i].h, hz);
    else leafy(list[i].x, list[i].y, list[i].h, list[i].seed, hz);
  }
}

// lower river from its top row to the bottom, with shore rocks along both edges
inline void lower_river(float speed, int base_foam) {
  for (int y = (int) top0; y < VH; y++) {
    Edge e = edge(y);
    float t = (y - top0) / (VH - top0);
    for (int x = std::max(0, (int) e.l); x <= std::min(W - 1, (int) e.r); x++) {
      float c = 1 - fabsf((x - (e.l + e.r) / 2) / ((e.r - e.l) / 2 + 1));
      int edge_foam = 0;
      water(x, y, base_foam + edge_foam, speed * (0.45f + 0.75f * sqrtf(c)));
    }
    if (cd.lvl > 0.72f) continue;  // high water is in the grass and the trees: no rock margin left
    for (int side = 0; side < 2; side++) {
      int x0 = side ? (int) e.r + 1 : (int) e.l - 1, dir = side ? 1 : -1, wd = 1 + (int) (3 * t + 3 * n1(y * 0.23f, side * 9 + cd.seed));
      for (int k = 0; k < wd; k++) {
        float kk = 0.55f + 0.5f * hashf(x0 + dir * k, y) - (k == 0 ? 0.25f : 0);
        P(x0 + dir * k, y, cd.snow && k > 1 ? snow_c(0.25f) : lit(112 * kk, 108 * kk, 102 * kk));
      }
      if (hash2(y, side + cd.seed * 3) % 13 == 0) rock(x0 + dir * (1 + (int) (hash2(y, 5) % 4)), y, 1 + (int) ((1 + 4 * hashf(y, side + 77)) * (0.4f + t)), 1 + (int) (3 * t * hashf(y, 78) + 0.9f), true);
    }
  }
}

inline void boulders(int count, float foam) {
  for (int k = 0; k < count; k++) {
    int y = (int) top0 + 5 + (int) (hashf(k, cd.seed + 60) * (VH - top0 - 9));
    Edge e = edge(y);
    float t = (y - top0) / (VH - top0);
    int x = (int) lerp(e.l + 6, e.r - 6, hashf(k, cd.seed + 61));
    float hgt = 0.2f + 0.75f * hashf(k, cd.seed + 62);       // how much water it takes to cover it
    if (x > 126 && y > 100) continue;
    int rx = 2 + (int) ((2 + 6 * hashf(k, cd.seed + 63)) * (0.35f + t));
    float out = clampf((hgt - cd.lvl) / 0.3f, 0, 1);
    if (out > 0.05f) {
      int r = std::max(1, (int) (rx * (0.45f + 0.55f * out)));
      rock(x, y, r, std::max(1, (int) (r * 0.75f * out + 0.5f)), true);
      wake(x, y, r, (int) (foam * 130));
    } else wake(x, y, 1, (int) (foam * 110));               // drowned: only a boil shows where it is
  }
}

inline void build_falls() {
  int drop = 22 + cd.seed % 9, tiers = 1 + (cd.seed >> 3) % 2;
  far_y = 44, f0 = 50, f1 = f0 + drop;
  top0 = f1, top_l = 20, top_r = 140, bot_l = -16, bot_r = 178;
  paint_land(34, 30, 46, 114);
  uint16_t glass = bl(lit(30, 52, 50), skyrow[std::max(0, far_y - 12)], 14);
  // upper pool: a sliver of smooth water running to the lip
  for (int y = far_y; y < f0 + 3; y++)
    for (int x = 36 - (y - far_y); x <= 124 + (y - far_y); x++) water(x, y, 0, cd.speed * 0.5f);
  // the ledge and the water coming over it
  for (int x = (int) top_l - 2; x <= (int) top_r + 2; x++) {
    float tilt = ((cd.seed >> 5) % 5 - 2) * 0.022f;
    int lip = f0 - 2 + (int) (5.5f * n1(x * 0.045f, cd.seed + 20) + 2.4f * n1(x * 0.19f, cd.seed + 21) + (x - 80) * tilt);
    int foot = f1 - 1 + (int) (4 * n1(x * 0.05f, cd.seed + 22) + 1.5f * n1(x * 0.3f, cd.seed + 26));
    lipdy[x < 0 ? 0 : x >= W ? W - 1 : x] = (int8_t) lip;
    for (int y = lip; y <= foot; y++) {
      int bed = y + (int) (5 * n1(x * 0.035f, cd.seed + 27));   // the strata dip across the face
      float k = 0.55f + tile[((y * 3 + cd.seed) & 255) << 8 | ((x * 2) & 255)] / 330.0f + 0.14f * hashf(x, y);
      if (bed % 6 == 0 && hashf(x / 5, bed) > 0.25f) k -= 0.22f;
      if (hashf(x / 4 + bed / 6 * 7, bed / 6) > 0.86f && x % 4 == 0) k -= 0.2f;      // joints
      if (y == lip) k += 0.35f;
      if (y >= foot - 1) k *= 0.6f;
      uint16_t c = lit(84 * k, 78 * k, 72 * k);
      if ((cd.season == 1 || cd.season == 2) && tile[(y * 7 & 255) << 8 | ((x * 5 + 90) & 255)] > 196) c = lit(52 * k, 84 * k, 44 * k);
      if (cd.snow && y == lip) c = snow_c(0.15f);
      P(x, y, c);
    }
    float edge_k = clampf(std::min(x - top_l, top_r - x) / 7.0f, 0, 1);
    float chute = n1(x * 0.085f, cd.seed + 23) * 0.65f + n1(x * 0.31f, cd.seed + 24) * 0.35f;
    float cov = smooth(1 - cd.ff - 0.16f, 1 - cd.ff + 0.2f, chute * (0.5f + 0.5f * edge_k) + cd.ff * 0.25f) * (0.35f + 0.65f * edge_k);
    if (cov > 0.04f) {
      curtain(x, lip, foot + 1, cov, glass);
      if (tiers == 2) {  // a shelf part-way down throws the water out
        int mid = lip + (foot - lip) * 45 / 100 + (int) (2 * n1(x * 0.09f, cd.seed + 25));
        if (cd.ff < 0.8f && x >= 0 && x < W) wsp[mid * W + x] = 0, wsp[(mid + 1) * W + x] = 1;
      }
    }
  }
  lower_river(cd.speed, 0);
  // the boil under the falls: widest and whitest under the heaviest water, thinning into streaks downstream
  float cov[W], covb[W];
  for (int x = 0; x < W; x++) {
    cov[x] = 0;
    for (int yy = f1 - 5; yy > f0; yy -= 5)
      if (wk[yy * W + x] == 2) cov[x] = std::max(cov[x], wf[yy * W + x] / 255.0f);
  }
  for (int x = 0; x < W; x++) {
    float a = 0;
    for (int k = -7; k <= 7; k++) a += cov[std::min(W - 1, std::max(0, x + k))] * (8 - abs(k));
    covb[x] = std::max(a / 64.0f, cov[x]);
  }
  for (int y = f1 - 4; y < VH; y++)
    for (int x = 0; x < W; x++) {
      int i = y * W + x;
      if (wk[i] != 1) continue;
      float d = std::max(0, y - f1 + 2), c2 = clampf(covb[x], 0, 1);
      float a = c2 * (250 * expf(-d / (5 + 13 * cd.ff)) + 62 * cd.ff * expf(-d / 40.0f));
      wf[i] = (uint8_t) clampf(wf[i] + a, 0, 255);
    }
  plant(34, 30);
  boulders(7, 0.2f + cd.ff * 0.7f);
}

inline void build_rapids() {
  far_y = 50, f0 = f1 = far_y;
  top0 = far_y, top_l = 58, top_r = 106, bot_l = -18, bot_r = 180;
  paint_land(30, 34, 60, 104);
  lower_river(cd.speed * 1.1f, (int) (8 + 14 * cd.ff));
  // ledges across the river: a line of broken water, bare rock showing when it is low
  int rows[3] = {far_y + 12 + cd.seed % 4, far_y + 30 + (cd.seed >> 2) % 5, far_y + 54 + (cd.seed >> 4) % 6};
  for (int l = 0; l < 3; l++)
    for (int x = 0; x < W; x++) {
      int y = rows[l] + (int) ((4 + l * 2) * (n1(x * 0.05f, cd.seed + 30 + l) - 0.5f) + 2 * n1(x * 0.3f, cd.seed + 33));
      int thick = 2 + l;
      float chute = n1(x * 0.12f, cd.seed + 34 + l);
      for (int d = -1; d < thick + 5; d++) {
        int i = (y + d) * W + x;
        if (y + d < 0 || y + d >= VH || wk[i] != 1) continue;
        if (d >= 0 && d < thick && chute > cd.ff + 0.25f) {
          float k = 0.55f + 0.5f * hashf(x / 2, y + d);
          P(x, y + d, lit(84 * k, 80 * k, 76 * k));
        } else {
          int add = d < 0 ? 40 : d < thick ? 230 : (int) (150 * expf(-(d - thick) / (2.0f + 3 * cd.ff)));
          wf[i] = (uint8_t) clampf(wf[i] + add * (0.5f + 0.3f * cd.ff), 0, 255);
        }
      }
    }
  // standing waves down the tongue
  for (int y = (int) top0; y < VH; y++) {
    Edge e = edge(y);
    float Z = 620.0f / (y - (far_y - 8) + 1);
    for (int x = std::max(0, (int) e.l); x <= std::min(W - 1, (int) e.r); x++) {
      int i = y * W + x;
      if (wk[i] != 1) continue;
      float c = 1 - fabsf((x - (e.l + e.r) / 2) / ((e.r - e.l) / 2 + 1));
      float wave = powf(std::max(0.0f, sinf(Z * 1.1f + n1(x * 0.07f, cd.seed + 37) * 4)), 3);
      wf[i] = (uint8_t) clampf(wf[i] + wave * c * 95 * cd.ff, 0, 255);
    }
  }
  plant(30, 34);
  boulders(16, 0.4f + cd.ff * 0.6f);
}

inline void build_dam() {
  far_y = 46, f0 = 48, f1 = 80;
  top0 = f1, top_l = 8, top_r = 152, bot_l = -20, bot_r = 182;
  paint_land(26, 30, 30, 132);
  int xl = 22, xr = 128, bays = 5, bw = (xr - xl) / bays;
  int open = (int) lroundf(cd.ff * bays * 1.05f);
  uint16_t glass = bl(lit(30, 52, 50), skyrow[std::max(0, far_y - 12)], 16);
  for (int x = xl - 3; x <= xr + 3; x++) {
    int b = (x - xl) / bw, in = (x - xl) % bw;
    bool pier = x < xl || x >= xr || in < 2;
    for (int y = f0 - (pier ? 4 : 0); y <= f1 + 1; y++) {
      float k = 0.8f + 0.16f * hashf(x, y) - (hashf(x, 11) > 0.7f ? 0.12f : 0) - ((y - f0) % 7 == 6 ? 0.1f : 0) + (pier ? 0.12f : 0);
      if (pier && in == 1) k -= 0.2f;
      P(x, y, cd.snow && y == f0 - (pier ? 4 : 0) ? snow_c(0.1f) : lit(150 * k, 146 * k, 136 * k));
    }
    // spill: the middle bays open first
    static const int order[5] = {2, 1, 3, 0, 4};
    bool spill = false;
    for (int k = 0; k < open && k < bays; k++) spill |= order[k] == b;
    if (!pier && x >= xl && x < xr) {
      if (spill) curtain(x, f0 + 1, f1 + 1, 0.82f + 0.18f * cd.ff, glass);
      else if (hashf(x, 13) > 0.55f) curtain(x, f0 + 2, f1 + 1, 0.12f + 0.2f * cd.ff, glass);  // leakage
    }
  }
  for (int x = xl - 3; x <= xr + 3; x++) {  // deck and railing along the crest, hoists over the piers
    P(x, f0 - 5, lit(52, 54, 58));
    if (x % 3 == 0) P(x, f0 - 6, lit(80, 82, 86));
    if ((x - xl) % bw == 0 && x <= xr)
      for (int j = 0; j < 4; j++)
        for (int i = -1; i <= 2; i++) P(x + i, f0 - 7 - j, lit(72 + 20 * (i < 1), 78 + 14 * (i < 1), 84));
  }
  // powerhouse on the right bank: brick, lit windows after dark, tailrace boiling out underneath
  int px0 = xr + 4, py0 = f1 - 24;
  for (int y = py0; y <= f1 + 2; y++)
    for (int x = px0; x < px0 + 26; x++) {
      float k = 0.82f + 0.2f * hashf(x, y) - ((y % 3 == 0) ? 0.1f : 0);
      uint16_t c = lit(128 * k, 66 * k, 54 * k);
      bool win = (x - px0) % 6 >= 2 && (x - px0) % 6 <= 3 && y >= py0 + 5 && y <= py0 + 11;
      if (win) c = cd.light < 0.55f ? rgbi(255, 214, 120) : lit(40, 52, 64);
      if (y == py0 || y == py0 + 1) c = cd.snow ? snow_c(0.1f) : lit(60, 58, 60);
      if (y >= f1 - 3 && ((x - px0) % 9 >= 3 && (x - px0) % 9 <= 6)) c = lit(14, 16, 18);
      P(x, y, c);
    }
  lower_river(cd.speed * 0.8f, 0);
  for (int y = f1; y < VH; y++)
    for (int x = 0; x < W; x++) {
      int i = y * W + x;
      if (wk[i] != 1) continue;
      float d = y - f1, cov = x >= xl && x < xr && wk[(f1 - 4) * W + x] == 2 ? wf[(f1 - 4) * W + x] / 255.0f : 0;
      float tail = x >= px0 && x < px0 + 26 ? 0.75f : 0;   // the turbines always run
      float a = 235 * cov * expf(-d / (4 + 14 * cd.ff)) + 170 * tail * expf(-d / 6.0f) + 50 * cd.ff * cov * expf(-d / 36.0f);
      wf[i] = (uint8_t) clampf(wf[i] + a, 0, 255);
    }
  plant(26, 30);
  boulders(5, 0.4f + cd.ff * 0.4f);
}

inline void build_bend() {
  far_y = 56, f0 = f1 = far_y;
  top0 = far_y, top_l = -30, top_r = 168, bot_l = -40, bot_r = 132;
  paint_land(20, 26, 22, 138);
  lower_river(cd.speed * 0.45f, 0);
  // a wooded point reaching in from the left, the river coming round behind it
  for (int x = 0; x < 78; x++) {
    float t = x / 78.0f;
    int top = far_y + 1 - (int) (5 * (1 - t) * (0.7f + 0.3f * n1(x * 0.2f, cd.seed + 50)));
    int bot = far_y + 3 + (int) (5 * (1 - t * t) - cd.lvl * 4);
    for (int y = top; y <= bot; y++) P(x, y, y >= bot - 1 ? lit(150, 140, 112) : ground_c(x, y));
  }
  for (int k = 0; k < 9; k++) {
    int x = 2 + (int) (hashf(k, cd.seed + 51) * 62), h = 12 + (int) (hashf(k, cd.seed + 52) * 9);
    if (k % 3) spruce(x, far_y + 2, h, 0.1f);
    else leafy(x, far_y + 2, h, k + cd.seed, 0.1f);
  }
  // gravel bar on the inside of the bend: wide at low water, gone in a flood
  for (int y = far_y + 20; y < VH; y++) {
    Edge e = edge(y);
    int wd = (int) ((0.75f - cd.lvl) * 46 * (y - far_y - 20) / (float) (VH - far_y - 20));
    for (int k = 1; k <= wd; k++) {
      float kk = 0.8f + 0.3f * hashf((int) e.r + k, y);
      P((int) e.r + k, y, cd.snow ? snow_c(0.2f) : hash2((int) e.r + k, y) % 9 == 0 ? lit(120, 116, 108) : lit(176 * kk, 162 * kk, 128 * kk));
    }
  }
  plant(20, 26);
  boulders(3, 0);
}

// ice from the banks inward; a hard week closes the river over
inline void freeze() {
  float amt = cd.ice * (cd.kind == 'B' || cd.kind == 'D' ? 1.0f : 0.8f);
  if (amt < 0.05f) return;
  for (int y = far_y; y < VH; y++) {
    int x = 0;
    while (x < W) {
      while (x < W && wk[y * W + x] != 1) x++;
      int a = x;
      while (x < W && wk[y * W + x] == 1) x++;
      int b = x - 1, len = b - a + 1;
      if (len < 2) continue;
      bool fast = y < top0 + 10 && (cd.kind == 'F' || cd.kind == 'D');   // the plunge pool stays open
      float reach = amt >= 0.88f && !fast ? 0.52f : amt * (fast ? 0.2f : 0.42f);
      for (int xx = a; xx <= b; xx++) {
        float d = std::min(xx - a, b - xx) / (float) len, lim = reach * (0.75f + 0.5f * n1(xx * 0.13f + y * 0.31f, cd.seed + 70));
        if (a == 0 && xx - a < b - xx) d = 0.5f;
        if (b == W - 1 && b - xx < xx - a) d = 0.5f;
        if ((a == 0 || b == W - 1) && amt >= 0.88f && !fast) d = 0;
        if (d > lim) continue;
        bool rim = d > lim - 0.02f - 1.0f / len;
        float k = hashf(xx, y * 7);
        P(xx, y, rim ? lit(150, 176, 196) : cd.snow || amt > 0.6f ? snow_c(k * 0.25f + (hashf(xx / 6, y / 2) > 0.85f ? 0.3f : 0))
                                                                  : lit(196 + 20 * k, 214 + 16 * k, 226));
        wk[y * W + xx] = 3;
      }
    }
  }
  if (amt > 0.5f)  // the falls freeze into columns from the edges of each chute
    for (int i = 0; i < W * VH; i++)
      if (wk[i] == 2 && n1((i % W) * 0.5f, cd.seed + 71) < (amt - 0.4f) * 1.3f) {
        float k = 0.8f + 0.2f * hashf(i % W, 3);
        stat[i] = lit(196 * k, 222 * k, 238 * k), wk[i] = 0;
      }
}

// the marker post: white with black marks, a red band at flood stage; the river climbs it
inline int post_wl() { return 120 - (int) (cd.lvl * 32); }
inline void paint_post() {
  int x = 143, top = 78, wl = post_wl();
  if (cd.lvl < 0.3f) rock(x + 4, 122, 7, 5, true);
  for (int y = top; y < wl; y++) {
    bool mark = (y - top) % 4 == 0;
    for (int i = 0; i < 3; i++) {
      uint16_t c = lit(i == 2 ? 190 : 236, i == 2 ? 190 : 234, i == 2 ? 186 : 226);
      if (mark && i < 2) c = lit(24, 24, 28);
      if (cd.flood_mark && (y == 92 || y == 93)) c = lit(214, 44, 40);
      P(x + i, y, c);
    }
  }
  if (cd.snow) P(x, top - 1, snow_c(0)), P(x + 1, top - 1, snow_c(0)), P(x + 2, top - 1, snow_c(0.1f));
  wake(x + 1, wl, 1, (int) (90 + 120 * cd.ff));
}

// water colour before the moving light: the bank and sky mirrored, deeper and browner close to the camera
inline void base_colours() {
  float t = cd.turbid;
  c_deep = lit(lerp(26, 126, t), lerp(40, 88, t), lerp(40, 46, t));
  {
    float up = cd.night ? 1.0f : clampf(0.86f / cd.lg, 1.0f, 1.45f);   // foam stays bright under a grey sky
    c_foam = lit(lerp(244, 242, t) * up, lerp(248, 232, t) * up, lerp(250, 208, t) * up);
  }
  c_veil = lit(lerp(128, 176, t), lerp(158, 142, t), lerp(170, 96, t));
  c_hl = bl(skyrow[std::max(0, far_y - 20)], rgbi(255, 255, 255), cd.night ? 6 : 12);
  c_dk = bl(c_deep, 0, 10);
  float reach = cd.kind == 'B' ? 20 : 6;
  for (int x = 0; x < W; x++) {
    int top = -1, main_top = -1, last_water = -99, obj = 0;
    uint8_t prev = 0;
    for (int y = 0; y < VH; y++) {
      int i = y * W + x;
      uint8_t k = wk[i];
      if (k == 1) {
        if (prev != 1) {
          top = y, obj = y - last_water - 1;
          if (main_top < 0 || obj > 16 || obj <= 0) main_top = y, obj = 0;   // a new stretch of river, not a rock in it
        }
        int d = y - main_top, src = main_top - 1 - d;
        uint16_t ref = src >= 0 ? (wk[src * W + x] == 2 ? bl(c_veil, c_foam, 20) : stat[src * W + x]) : skyrow[0];
        uint16_t sky = skyrow[(int) clampf(far_y - 6 - (y - far_y) * 0.5f, 0, VH - 1)];
        float fres = lerp(0.8f, 0.3f, clampf((y - far_y) / (float) (VH - far_y), 0, 1)) * (1 - 0.75f * t);
        uint16_t c = bl(c_deep, sky, (int) (fres * 32));
        c = bl(c, ref, (int) (26 * expf(-d / reach) * (1 - 0.6f * t)));
        int od = y - top;
        if (obj && od < obj + 2 && top - 1 - od >= 0)                          // the rock or post standing in it
          c = bl(c, stat[(top - 1 - od) * W + x], (int) (22 * (1 - od / (float) (obj + 2)) * (1 - 0.6f * t)));
        wb[i] = c;
        last_water = y;
      } else if (k == 2) stat[i] = bl(stat[i], bl(c_veil, c_foam, 20), wf[i] >> 3);
      else if (k == 3) last_water = y;
      prev = k;
    }
  }
  for (int i = 0; i < W * VH; i++)
    if (wk[i] == 1) stat[i] = wb[i];
}

inline void build_scene() {
  dirty = false;
  set_cond();
  Gauge *g = cur();
  // rows are laid out by the kind, but the sky needs the far shore row first
  far_y = cd.kind == 'F' ? 44 : cd.kind == 'R' ? 50 : cd.kind == 'D' ? 46 : 56;
  memset(wk, 0, W * H), memset(wf, 0, W * H);
  paint_sky(g ? g->head : 0);
  if (cd.kind == 'R') build_rapids();
  else if (cd.kind == 'D') build_dam();
  else if (cd.kind == 'B') build_bend();
  else build_falls();
  freeze();
  paint_post();
  base_colours();
  for (int i = VH * W; i < W * H; i++) stat[i] = stat[i - (i / W - VH + 1) * W];
}

// ---- moving things ------------------------------------------------------------------------------------------------
inline void draw_water() {
  uint32_t tt = (uint32_t) (t_s * 1100), tf = (uint32_t) (t_s * 9000);
  for (int y = far_y; y < VH; y++) {
    uint16_t *out = px::buf + y * W;
    int base = y * W;
    for (int x = 0; x < W; x++) {
      int i = base + x;
      uint8_t k = wk[i];
      if (k == 1) {
        uint16_t u = wu[i], v = (uint16_t) (wv[i] + ((tt * wsp[i]) >> 6));
        int n = tile[((v >> 8) << 8) | (u >> 8)];
        int m = tile[((((u * 4) >> 8) + 57) & 255) << 8 | ((((v * 4) >> 8) + 131) & 255)];
        uint16_t c = wb[i];
        int d = n - 128, amp = wa[i];
        if (d > 30) c = bl(c, c_hl, std::min(20, ((d - 30) * amp) >> 7));
        else if (d < -30) c = bl(c, c_dk, std::min(14, ((-d - 30) * amp) >> 7));
        int w0 = wf[i], f = w0 + (((m - 150) * (w0 > 32 ? 32 : w0)) >> 5);
        if (f > 40) c = bl(c, bl(c_foam, c_veil, n < 128 ? (128 - n) >> 3 : 0), std::min(30, (f - 40) >> 1));
        out[x] = c;
      } else if (k == 2) {
        int dy = wsp[i];
        uint32_t vv = (uint32_t) (y * 700) - tf;
        int n = tile[(((vv >> 8) & 255) << 8) | ((x * 13 + (dy >> 3)) & 255)];
        uint16_t c = dy < 2 ? wb[i] : bl(c_veil, c_foam, std::max(0, std::min(32, 4 + dy * 2 + ((n - 120) >> 1))));
        int a = wf[i] + ((n - 128) >> 1);
        if (dy < 2) a += 60;
        out[x] = bl(stat[i], c, a <= 0 ? 0 : a >> 3);
      }
    }
  }
}

struct Bit { float x, y, vx, vy, life; };
inline Bit spray[70], drops[70];
struct Log { float s, x; int len; };
inline Log logs[3];

inline void draw_spray(float dt) {
  if (cd.kind == 'B' || cd.kind == 'R') return;
  int want = (int) (cd.ff * cd.ff * 10) + 1;
  for (int k = 0; k < want; k++) {
    int x = 12 + (int) (px::rnd() % 136), y = f1 - 3;
    if (wk[y * W + x] != 2 || wf[y * W + x] < 90) continue;
    for (auto &s : spray)
      if (s.life <= 0) {
        s = {(float) x, (float) f1 + 1, px::frange(-9, 9), px::frange(-20, -6) * (0.5f + cd.ff), px::frange(0.35f, 0.9f)};
        break;
      }
  }
  for (auto &s : spray) {
    if (s.life <= 0) continue;
    s.life -= dt, s.x += s.vx * dt, s.y += s.vy * dt, s.vy += 34 * dt;
    int x = (int) s.x, y = (int) s.y;
    if (x >= 0 && x < W && y >= 0 && y < VH) px::buf[y * W + x] = bl(px::buf[y * W + x], c_foam, 22);
  }
  // mist hanging over the foot of the falls
  int tm = (int) (t_s * 14);
  for (int y = f1 - 10; y < f1 + 5; y++)
    for (int x = 0; x < W; x++) {
      if (wk[(f1 - 3) * W + x] != 2) continue;
      int n = tile[(((y * 5 + tm) & 255) << 8) | ((x * 4 + tm / 3) & 255)];
      int a = (int) ((n - 138) * cd.ff * (wf[(f1 - 3) * W + x] / 255.0f) * 0.5f) - abs(y - f1 + 2);
      if (a > 0) px::buf[y * W + x] = bl(px::buf[y * W + x], c_foam, std::min(20, a));
    }
}

inline void draw_weather(float dt) {
  if (!cd.precip) return;
  int want = (int) (cd.pint * 70);
  uint16_t rain = lit(170, 186, 204), snow = lit(240, 244, 250);
  for (int k = 0; k < 70; k++) {
    Bit &d = drops[k];
    if (k >= want) continue;
    if (d.life <= 0) d = {px::frange(-10, W), px::frange(-20, 0), cd.precip == 2 ? px::frange(-6, 6) : 14, cd.precip == 2 ? px::frange(14, 26) : px::frange(150, 210), 5};
    d.x += d.vx * dt, d.y += d.vy * dt;
    if (cd.precip == 2) d.x += sinf(t_s * 2 + k) * 0.25f;
    if (d.y >= VH) {
      d.life = 0;
      continue;
    }
    int x = (int) d.x, y = (int) d.y;
    if (cd.precip == 2) px::put(x, y, snow);
    else
      for (int j = 0; j < 4; j++)
        if (y - j >= 0 && y - j < VH && x >= 0 && x < W) px::buf[(y - j) * W + x] = bl(px::buf[(y - j) * W + x], rain, 12);
  }
}

// logs and brush riding a flood
inline void draw_logs(float dt) {
  Gauge *g = cur();
  bool high = g && cd.ice < 0.5f && (cd.lvl > 0.72f || (!std::isnan(g->chg) && g->chg > 25 && cd.lvl > 0.5f));
  for (int k = 0; k < 3; k++) {
    Log &l = logs[k];
    if (l.s <= 0 || l.s >= 1) {
      if (!high || px::rnd() % 90) {
        l.s = 0;
        continue;
      }
      l = {0.02f, px::frange(0.25f, 0.75f), 5 + (int) (px::rnd() % 6)};
    }
    l.s += dt * cd.speed * 0.05f * (0.4f + l.s * 2);
    int y = (int) (top0 + 3 + l.s * l.s * (VH - top0 + 6));
    if (y >= VH) {
      l.s = 0;
      continue;
    }
    Edge e = edge(y);
    int x = (int) lerp(e.l + 8, e.r - 8, l.x), len = (int) (l.len * (0.4f + l.s * 1.4f)), bob = (int) (sinf(t_s * 3 + k * 2) * 0.8f);
    for (int i = 0; i < len; i++) {
      int xx = x + i, yy = y + bob + (i * (k - 1)) / 5;
      if (xx < 0 || xx >= W || yy < 0 || yy >= VH || wk[yy * W + xx] != 1) continue;
      px::buf[yy * W + xx] = lit(98, 70, 44);
      if (yy > 0 && l.s > 0.4f) px::buf[(yy - 1) * W + xx] = lit(140, 104, 66);
    }
  }
}

// who is at the river: decided from the season, the hour, the weather and the water
inline void draw_life() {
  Gauge *g = cur();
  if (!g || cd.night && sun_el < -8) return;
  float pct = nz(g->pct, 100);
  bool day = sun_el > -2, open = cd.ice < 0.3f, fair = cd.precip == 0 || cd.pint < 0.4f;
  bool angler = day && open && fair && doy > 100 && doy < 306 && cd.air > 4 && pct > 30 && pct < 170 && (cd.seed & 1 || cd.kind == 'D');
  bool kayak = day && open && fair && cd.air > 8 && doy > 110 && doy < 300 && ((cd.kind == 'R' && pct > 75 && pct < 320) || (cd.kind == 'B' && pct < 150 && (cd.seed & 2)));
  bool heron = day && open && doy > 105 && doy < 300 && pct < 135 && (cd.kind == 'B' || cd.kind == 'R' || (cd.seed & 4)) && !kayak;
  bool moose = g->wild && open && sun_el > -7 && sun_el < 14 && doy > 125 && doy < 325 && pct < 150 && fair;
  uint16_t ink = lit(40, 34, 30);
  if (angler) {
    int y = (int) top0 + 22;
    Edge e = edge(y);
    int x = (int) e.l + 3;
    static const char *R[] = {".hhh.", "hhhhh", ".sss.", ".rrr.", "rrrrr", "rrrrr", ".rrr.", ".ggg.", ".g.g.", ".g.g."};
    uint16_t cols[] = {lit(96, 84, 60), lit(224, 180, 150), lit(176, 52, 44), lit(58, 78, 62)};
    px::sprite(x, y - 9, R, 10, "hsrg", cols);
    float cast = sinf(t_s * 0.5f);
    int tx = x + 12 + (int) (cast * 2), ty = y - 15;
    px::line(x + 4, y - 5, tx, ty, ink);
    px::line(tx, ty, tx + 9, y + 2, lit(210, 214, 220));
    px::put(tx + 9, y + 3, lit(230, 60, 50));
  }
  if (kayak) {
    int y = (int) top0 + 40 + (int) (sinf(t_s * 0.9f) * 1.5f), x = 70 + (int) (sinf(t_s * 0.13f) * 22);
    static const char *R[] = {"....hh......", "....ss......", "...jjjj.....", "kkkkkkkkkkkk", ".kkkkkkkkkk."};
    uint16_t cols[] = {lit(230, 230, 80), lit(224, 180, 150), lit(240, 120, 40), lit(214, 50, 44)};
    px::sprite(x, y, R, 5, "hsjk", cols, sinf(t_s * 0.13f + 1.57f) < 0);
    bool side = ((int) (t_s * 2.2f)) & 1;
    px::line(x + (side ? 0 : 10), y + 4, x + (side ? 10 : 0), y - 1, ink);
  }
  if (heron) {
    int y = (int) top0 + (cd.kind == 'B' ? 46 : 34);
    Edge e = edge(y);
    int x = (int) e.r - 16;
    bool dip = fmodf(t_s, 11.0f) > 9.6f;
    static const char *A[] = {"......bb.", ".....bbby", ".....b...", "....bb...", "....b....", "...bbb...", "..bbbbb..", ".bbbbbb..", ".wbbbb...", "...l.l...", "...l.l..."};
    static const char *B[] = {".........", ".........", ".........", ".........", "...bbbb..", "..bbbbbb.", ".bbbbbbbb", ".wbbbb.by", "...l.l..y", "...l.l...", "...l.l..."};
    uint16_t cols[] = {lit(176, 188, 206), lit(236, 190, 70), lit(226, 232, 240), lit(70, 62, 50)};
    px::sprite(x, y - 10, dip ? B : A, 11, "bywl", cols);
  }
  if (moose) {
    int y = cd.kind == 'B' ? far_y + 9 : (int) top0 + 9;
    Edge e = edge(y);
    int x = cd.kind == 'B' ? 84 : (int) e.l + 1;
    bool drink = fmodf(t_s, 17.0f) > 12;
    static const char *A[] = {"..a...a..........", ".aaa.aaa.........", "..dddd...........", ".ddddd.ddddddddd.", ".dd.ddddddddddddd", "....ddddddddddddd", "....dddddddddddd.", "....dd.dd...dd.dd", "....dd.dd...dd.dd"};
    static const char *B[] = {".................", ".................", ".......ddddddddd.", "..a.a.ddddddddddd", ".aaaadddddddddddd", ".ddddd.ddddddddd.", ".dddd..dd...dd.dd", "..dd...dd...dd.dd", "..d....dd...dd.dd"};
    uint16_t cols[] = {lit(62, 44, 34), lit(176, 146, 104)};
    px::sprite(x, y - 8, drink ? B : A, 9, "da", cols);
  }
  // rings from rising fish on smooth water on a mild evening
  if (cd.kind == 'B' && open && doy > 120 && doy < 290 && cd.air > 8) {
    float ph = fmodf(t_s, 7.0f);
    if (ph < 1.6f) {
      int k = (int) (t_s / 7), cx = 30 + (int) (hashf(k, 1) * 70), cy = far_y + 22 + (int) (hashf(k, 2) * 30), r = 1 + (int) (ph * 4);
      for (int a = 0; a < 24; a++) {
        int x = cx + (int) (cosf(a * 0.262f) * r), y = cy + (int) (sinf(a * 0.262f) * r * 0.4f);
        if (x >= 0 && x < W && y >= 0 && y < VH && wk[y * W + x] == 1) px::buf[y * W + x] = bl(px::buf[y * W + x], c_hl, (int) (20 * (1 - ph / 1.6f)));
      }
    }
  }
}

// ---- the strip -----------------------------------------------------------------------------------------------------
inline uint16_t class_colour(const Gauge &g) {
  if (g.cat[0] && strcmp(g.cat, "ACTION")) return px::hex(0xFF5FCB);
  if (g.ice && std::isnan(g.flow)) return px::hex(0xDDE8F4);
  if (std::isnan(g.cls)) return px::hex(0x9AAABB);
  static const uint32_t C[5] = {0xE8875A, 0xE8C06A, 0x6FE0B8, 0x7CC4FF, 0xA898FF};
  return px::hex(C[(int) clampf(g.cls, 0, 4)]);
}
inline void tri_arrow(int x, int y, bool up, uint16_t c) {
  for (int r = 0; r < 3; r++) {
    int w = up ? r : 2 - r;
    px::rect(x + 2 - w, y + r * 2, 1 + 2 * w, 2, c);
  }
}
inline void fit(int x, int y, const char *s, uint16_t c, int max_px) {
  char b[40];
  int room = max_px / 6, n = (int) strlen(s);
  if (n > room) {
    if (room < 4) return;
    snprintf(b, sizeof b, "%.*s...", std::min(room - 3, 34), s);
    s = b;
  }
  px::text(x, y, s, c);
}
inline void flow_text(float cfs, char *b, size_t n) {
  if (cfs >= 100) snprintf(b, n, "%d", (int) lroundf(cfs));
  else snprintf(b, n, "%.1f", cfs);
}
inline const char *trend_word(const Gauge &g, int &dir, bool &fast) {
  dir = 0, fast = false;
  if (std::isnan(g.chg)) return "";
  fast = fabsf(g.chg) >= 25;
  if (g.chg >= 5) return dir = 1, fast ? "RISING FAST" : "RISING";
  if (g.chg <= -5) return dir = -1, fast ? "FALLING FAST" : "FALLING";
  return "STEADY";
}

inline void draw_strip() {
  px::rect(0, STRIP_Y, W, H - STRIP_Y, px::hex(0x0A1018));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C);
  Gauge *g = cur();
  int y = STRIP_Y + 2;
  if (!g) {
    px::text(3, y, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  char b[48], c[24];
  int nw = px::text_width(g->name) + 6;
  px::text(3, y, g->name, white);
  if (nw + px::text_width(g->place) <= W - 6) px::text(W - 3 - px::text_width(g->place), y, g->place, dim);
  uint16_t col = class_colour(*g);
  y += 9;
  if (std::isnan(g->flow)) snprintf(b, sizeof b, g->ice ? "ICE AFFECTED" : "FLOW -");
  else flow_text(g->flow, c, sizeof c), snprintf(b, sizeof b, "%s CFS", c);
  px::text(3, y, b, col);
  if (!std::isnan(g->stage)) {
    snprintf(b, sizeof b, "%.2f FT", g->stage);
    px::text(W - 3 - px::text_width(b), y, b, white);
  }
  y += 9;
  int dir;
  bool fast;
  const char *tw = trend_word(*g, dir, fast);
  int phase = (int) (t_s / 6);
  const char *note = nullptr;
  char nb[40];
  if (g->cat[0] && phase % 2) snprintf(nb, sizeof nb, strcmp(g->cat, "ACTION") ? "%s FLOOD STAGE" : "NEAR FLOOD STAGE", g->cat), note = nb;
  else if (!std::isnan(g->crest) && phase % 3 == 1) snprintf(nb, sizeof nb, "CREST %.1f FT IN %d H", g->crest, (int) nz(g->crest_h, 0)), note = nb;
  else if (!std::isnan(g->action) && phase % 3 == 2) snprintf(nb, sizeof nb, "FLOOD STAGE %.0f FT", g->action), note = nb;
  if (note) fit(3, y, note, g->cat[0] ? px::hex(0xFF5FCB) : dim, W - 6);
  else {
    if (std::isnan(g->pct)) b[0] = 0;
    else snprintf(b, sizeof b, "%d%% OF NORMAL", (int) lroundf(g->pct));
    px::text(3, y, b, col);
    int x = W - 3 - px::text_width(tw) - (dir ? (fast ? 14 : 8) : 0);
    if (x > 3 + px::text_width(b) + 3) {
      uint16_t tc = dir > 0 ? px::hex(fast ? 0xFFD15A : 0x7CC4FF) : dir < 0 ? dim : faint;
      px::text(x + (dir ? (fast ? 14 : 8) : 0), y, tw, tc);
      if (dir) tri_arrow(x, y + 1, dir > 0, tc);
      if (dir && fast) tri_arrow(x + 6, y + 1, dir > 0, tc);
    } else if (dir) tri_arrow(W - 9, y + 1, dir > 0, dim);
  }
  y += 9;
  b[0] = 0;
  if (!std::isnan(g->wtemp)) snprintf(b, sizeof b, "WATER %d*F ", (int) lroundf(g->wtemp * 1.8f + 32));
  if (!std::isnan(g->air)) snprintf(c, sizeof c, "AIR %d*F", (int) lroundf(g->air * 1.8f + 32)), strncat(b, c, sizeof b - strlen(b) - 1);
  px::text(3, y, b, dim);
  if (!std::isnan(g->age)) {
    float age = g->age + (rx_ms ? (esphome::millis() - rx_ms) / 60000.0f : 0);
    if (age < 100) snprintf(b, sizeof b, "%dM", (int) age);
    else snprintf(b, sizeof b, "%dH", (int) (age / 60 + 0.5f));
    px::text(W - 3 - px::text_width(b), y, b, age > 180 ? px::hex(0xFF8A6A) : faint);
  }
}

// ---- map of Maine --------------------------------------------------------------------------------------------------
inline void map_xy(float lat, float lon, float &x, float &y) {
  x = 76 + (lon - MAP_LON0) * MAP_PPD * MAP_KX, y = 3 + (MAP_LAT0 - lat) * MAP_PPD;
}
inline int most_unusual() {
  int best = 0;
  for (int i = 1; i < ng; i++)
    if (nz(gs[i].unusual, 0) > nz(gs[best].unusual, 0)) best = i;
  return best;
}
inline void build_map() {
  map_dirty = false;
  uint16_t *save = px::buf;
  px::buf = mapbg;
  uint16_t sea = px::hex(0x0A1622), land = px::hex(0x1A2B30), shore = px::hex(0x486878);
  px::fill(sea);
  int nruns = sizeof(STATE_RUNS) / sizeof(STATE_RUNS[0]);
  for (int y = 0; y < H; y++) {  // fill the state: crossings of each row with the outline
    float xs[40];
    int n = 0;
    for (int r = 0; r < nruns; r++) {
      int a = STATE_RUNS[r][0], cnt = STATE_RUNS[r][1];
      for (int i = 0; i < cnt; i++) {
        const int16_t *p = STATE[a + i], *q = STATE[a + (i + 1) % cnt];
        float y0 = p[1] / 8.0f, y1 = q[1] / 8.0f, yy = y + 0.5f;
        if ((y0 <= yy) != (y1 <= yy) && n < 40) xs[n++] = p[0] / 8.0f + (q[0] - p[0]) / 8.0f * (yy - y0) / (y1 - y0);
      }
    }
    for (int i = 1; i < n; i++)
      for (int j = i; j > 0 && xs[j] < xs[j - 1]; j--) std::swap(xs[j], xs[j - 1]);
    for (int i = 0; i + 1 < n; i += 2) px::hline((int) xs[i], y, (int) xs[i + 1] - (int) xs[i] + 1, land);
  }
  for (int r = 0; r < nruns; r++) {
    int a = STATE_RUNS[r][0], cnt = STATE_RUNS[r][1];
    for (int i = 0; i < cnt; i++) {
      const int16_t *p = STATE[a + i], *q = STATE[a + (i + 1) % cnt];
      px::line(p[0] / 8, p[1] / 8, q[0] / 8, q[1] / 8, shore);
    }
  }
  // rivers: thin ones first so the big water ends up on top
  int rr = sizeof(RIVER_RUNS) / sizeof(RIVER_RUNS[0]);
  for (int width = 1; width <= 3; width++)
    for (int r = 0; r < rr; r++) {
      float flow = NAN;
      const Gauge *gg = nullptr;
      for (int i = 0; i < ng; i++)
        if (!strcmp(gs[i].id, RIVER_RUNS[r].id)) gg = gs + i, flow = gs[i].flow;
      int w = std::isnan(flow) ? 1 : flow < 500 ? 1 : flow < 4000 ? 2 : 3;
      if (w != width) continue;
      uint16_t c = px::mix(px::hex(0x3F8FCC), gg ? class_colour(*gg) : px::hex(0x3F8FCC), 0.25f);
      for (int i = RIVER_RUNS[r].first + 1; i < RIVER_RUNS[r].first + RIVER_RUNS[r].count; i++) {
        int x0 = RIVER[i - 1][0] / 8, y0 = RIVER[i - 1][1] / 8, x1 = RIVER[i][0] / 8, y1 = RIVER[i][1] / 8;
        px::line(x0, y0, x1, y1, c);
        if (w >= 2) px::line(x0 + 1, y0, x1 + 1, y1, c);
        if (w >= 3) px::line(x0, y0 + 1, x1, y1 + 1, c);
      }
    }
  px::buf = save;
}
inline void draw_map() {
  if (map_dirty) build_map();
  memcpy(px::buf, mapbg, W * H * 2);
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x8A9BB0), shadow = px::hex(0x02060A);
  px::text(W - 3 - px::text_width("MAINE RIVERS"), 3, "MAINE RIVERS", dim);
  int odd = ng ? most_unusual() : -1;
  for (int i = 0; i < ng; i++) {
    float x, y;
    map_xy(gs[i].lat, gs[i].lon, x, y);
    px::rect((int) x - 2, (int) y - 2, 5, 5, shadow);
    px::rect((int) x - 1, (int) y - 1, 3, 3, class_colour(gs[i]));
    if (i == sel)
      for (int a = 0; a < 20; a++) px::put((int) (x + cosf(a * 0.314f) * 5.5f), (int) (y + sinf(a * 0.314f) * 5.5f), white);
    else if (i == odd && (int) (t_s * 1.5f) % 2)
      for (int a = 0; a < 16; a++) px::put((int) (x + cosf(a * 0.393f) * 4.5f), (int) (y + sinf(a * 0.393f) * 4.5f), class_colour(gs[i]));
  }
  // key: percent of normal, low to high
  static const uint32_t C[5] = {0xE8875A, 0xE8C06A, 0x6FE0B8, 0x7CC4FF, 0xA898FF};
  px::text(104, 118, "LOW", dim);
  for (int k = 0; k < 5; k++) px::rect(104 + k * 7, 127, 6, 4, px::hex(C[k]));
  px::text(W - 3 - px::text_width("HIGH"), 118, "HIGH", dim);
  px::rect(0, H - 20, W, 20, px::hex(0x0D1925));
  px::hline(0, H - 20, W, px::hex(0x233649));
  Gauge *g = cur();
  if (!g) {
    px::text(3, H - 14, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  char b[48], c[16];
  snprintf(b, sizeof b, "%s  %s", g->name, g->place);
  fit(3, H - 17, b, white, W - 6);
  if (std::isnan(g->flow)) snprintf(b, sizeof b, g->ice ? "ICE" : "-");
  else flow_text(g->flow, c, sizeof c), snprintf(b, sizeof b, "%s CFS", c);
  px::text(3, H - 8, b, class_colour(*g));
  if (!std::isnan(g->pct)) {
    snprintf(b, sizeof b, "%d%% OF NORMAL", (int) lroundf(g->pct));
    px::text(W - 3 - px::text_width(b), H - 8, b, class_colour(*g));
  }
}

// ---- seven-day hydrograph ----------------------------------------------------------------------------------------
inline void draw_graph() {
  uint16_t bgc = px::hex(0x0A1622), white = px::hex(0xEEF2F6), dim = px::hex(0x8A9BB0), faint = px::hex(0x33485C);
  px::fill(bgc);
  Gauge *g = cur();
  if (!g) {
    px::text(3, 3, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  char b[48], c[16];
  snprintf(b, sizeof b, "%s  %s", g->name, g->place);
  fit(3, 3, b, white, W - 6);
  uint16_t col = class_colour(*g);
  if (std::isnan(g->flow)) snprintf(b, sizeof b, g->ice ? "ICE" : "-");
  else flow_text(g->flow, c, sizeof c), snprintf(b, sizeof b, "%s", c);
  px::text(3, 15, b, col, 2);
  px::text(3 + px::text_width(b, 2) + 4, 22, "CFS", col);
  int dir;
  bool fast;
  const char *tw = trend_word(*g, dir, fast);
  px::text(W - 3 - px::text_width(tw), 22, tw, dim);
  const int X0 = 4, X1 = 155, Y0 = 40, Y1 = 132;
  float lo = 1e30f, hi = -1e30f;
  for (int i = 0; i < NH; i++)
    if (g->has_hist && !std::isnan(g->hist[i])) lo = std::min(lo, g->hist[i]), hi = std::max(hi, g->hist[i]);
  for (int i = 0; i < 8; i++)
    if (g->has_band) {
      if (!std::isnan(g->lo[i])) lo = std::min(lo, g->lo[i]);
      if (!std::isnan(g->hi[i])) hi = std::max(hi, g->hi[i]);
    }
  if (lo > hi) {
    px::text(3, 80, "NO RECORD", dim);
    return;
  }
  lo = std::max(lo * 0.8f, 0.5f), hi *= 1.12f;
  float llo = logf(lo), lhi = logf(std::max(hi, lo * 1.5f));   // log scale: a flood and a drought both fit
  auto yy = [&](float v) { return Y1 - (logf(std::max(v, lo)) - llo) / (lhi - llo) * (Y1 - Y0); };
  auto band = [&](const float *a, float fx) {
    float p = clampf(fx * 7, 0, 6.999f);
    int k = (int) p;
    float u = nz(a[k], NAN), v = nz(a[k + 1], u);
    return std::isnan(u) ? NAN : u + (v - u) * (p - k);
  };
  // days: the grid falls on local midnights
  uint32_t end = unix0 / 7200 * 7200 + 7200;
  for (int d = 0; d < 8; d++) {
    int32_t mid = ((int32_t) ((end + tz) / 86400) - d) * 86400 - tz;
    float fx = 1 - (float) ((int32_t) end - mid) / (7 * 86400.0f);
    if (fx < 0 || fx > 1) continue;
    int x = X0 + (int) (fx * (X1 - X0));
    for (int y = Y0; y <= Y1; y += 2) px::put(x, y, faint);
    static const char *D[7] = {"TH", "F", "SA", "SU", "M", "TU", "W"};
    const char *name = D[(((end + tz) / 86400) - d) % 7];
    if (x + 3 + px::text_width(name) < X1) px::text(x + 3, Y1 + 4, name, dim);
  }
  if (g->has_band)
    for (int x = X0; x <= X1; x++) {
      float fx = (float) (x - X0) / (X1 - X0), a = band(g->lo, fx), bb = band(g->hi, fx), m = band(g->med, fx);
      if (std::isnan(a) || std::isnan(bb)) continue;
      for (int y = (int) yy(bb); y <= (int) yy(a); y++) px::put(x, y, px::hex(0x1C3A46));
      if (!std::isnan(m) && x % 3 == 0) px::put(x, (int) yy(m), px::hex(0x4E8C8C));
    }
  int lx = -1, ly = -1;
  for (int i = 0; i < NH && g->has_hist; i++) {
    if (std::isnan(g->hist[i])) {
      lx = -1;
      continue;
    }
    int x = X0 + i * (X1 - X0) / (NH - 1), y = (int) yy(g->hist[i]);
    if (lx >= 0) px::line(lx, ly, x, y, col), px::line(lx, ly + 1, x, y + 1, col);
    lx = x, ly = y;
  }
  if (lx >= 0) px::disc(lx, ly, 2, white);
  px::hline(X0, Y1 + 1, X1 - X0 + 1, faint);
  flow_text(hi / 1.12f, c, sizeof c);
  px::text(X0 + 1, Y0 - 9 + 9, c, dim);
  flow_text(lo / 0.8f, c, sizeof c);
  px::text(X0 + 1, Y1 - 8, c, dim);
  px::rect(3, 149, 8, 6, px::hex(0x1C3A46));
  px::text(14, 149, "NORMAL", dim);
  if (!std::isnan(g->pct)) {
    snprintf(b, sizeof b, "%d%% OF NORMAL", (int) lroundf(g->pct));
    px::text(W - 3 - px::text_width(b), 149, b, col);
  }
}

// ---- data from the PC ------------------------------------------------------------------------------------------------
inline float fnum(const std::string &s) { return s.empty() ? NAN : strtof(s.c_str(), nullptr); }
inline void put_str(char *dst, size_t cap, const std::string &s) {
  size_t n = std::min(cap - 1, s.size());
  memcpy(dst, s.data(), n);
  dst[n] = 0;
}
inline Gauge *find(const std::string &id, bool add) {
  for (int i = 0; i < ng; i++)
    if (id == gs[i].id) return gs + i;
  if (!add || ng >= MAXG) return nullptr;
  Gauge *g = gs + ng++;
  memset(g, 0, sizeof *g);
  put_str(g->id, sizeof g->id, id);
  return g;
}
inline void series(const std::string &s, float *out, int n) {
  size_t p = 0;
  for (int i = 0; i < n; i++) {
    size_t e = s.find(',', p);
    if (e == std::string::npos) e = s.size();
    out[i] = p <= s.size() ? fnum(s.substr(p, e - p)) : NAN;
    p = e + 1;
  }
}
inline void update(const std::string &data) {
  if (!gs) return;
  std::string f[40];
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 40);
    pos = end + 1;
    if (f[0] == "sky" && n >= 9) {
      sun_el = fnum(f[1]), sun_az = fnum(f[2]), moon_el = fnum(f[3]), moon_az = fnum(f[4]), moon_phase = fnum(f[5]);
      unix0 = strtoul(f[6].c_str(), nullptr, 10), doy = atoi(f[7].c_str()), tz = atoi(f[8].c_str());
      rx_ms = esphome::millis();
      dirty = true;
    } else if (f[0] == "g" && n >= 35) {
      Gauge *g = find(f[1], true);
      if (!g) continue;
      put_str(g->name, sizeof g->name, f[2]), put_str(g->place, sizeof g->place, f[3]);
      g->kind = f[4].empty() ? 'F' : f[4][0];
      g->lat = fnum(f[5]), g->lon = fnum(f[6]), g->head = fnum(f[7]), g->wild = f[8] == "1", g->age = fnum(f[9]);
      g->flow = fnum(f[10]), g->stage = fnum(f[11]), g->wtemp = fnum(f[12]), g->pct = fnum(f[13]), g->cls = fnum(f[14]);
      g->chg = fnum(f[15]), g->ice = f[16] == "1", g->air = fnum(f[17]), g->cloud = fnum(f[18]), g->wcode = fnum(f[19]);
      g->precip = fnum(f[20]), g->snow = fnum(f[21]), g->wind = fnum(f[22]), g->mean7 = fnum(f[23]);
      g->action = fnum(f[24]), g->minor = fnum(f[25]);
      put_str(g->cat, sizeof g->cat, f[26]);
      g->crest = fnum(f[27]), g->crest_h = fnum(f[28]), g->unusual = fnum(f[29]);
      for (int k = 0; k < 5; k++) g->p[k] = fnum(f[30 + k]);
      if (g == cur()) dirty = true;
      map_dirty = true;
    } else if (f[0] == "h" && n >= 3) {
      Gauge *g = find(f[1], false);
      if (g) series(f[2], g->hist, NH), g->has_hist = 1;
    } else if (f[0] == "n" && n >= 3) {
      Gauge *g = find(f[1], false);
      if (!g) continue;
      size_t a = f[2].find(';'), b = a == std::string::npos ? a : f[2].find(';', a + 1);
      if (b == std::string::npos) continue;
      series(f[2].substr(0, a), g->lo, 8), series(f[2].substr(a + 1, b - a - 1), g->hi, 8), series(f[2].substr(b + 1), g->med, 8);
      g->has_band = 1;
    }
  }
}

// ---- touch -------------------------------------------------------------------------------------------------------------
inline void choose(int i) {
  if (!ng) return;
  sel = (i % ng + ng) % ng, picked = true, dirty = true;
  for (auto &s : spray) s.life = 0;
  for (auto &l : logs) l.s = 0;
}
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  touch_ms = esphome::millis();
  if (e == px::SWIPE_LEFT) return choose(sel + 1);
  if (e == px::SWIPE_RIGHT) return choose(sel - 1);
  if (view == 1) {
    if (e == px::SWIPE_DOWN) view = 0;
    else if (e == px::TAP) {
      float best = 16 * 16;
      int hit = -1;
      for (int i = 0; i < ng; i++) {
        float x, y;
        map_xy(gs[i].lat, gs[i].lon, x, y);
        float d = (x - px::event_x) * (x - px::event_x) + (y - px::event_y) * (y - px::event_y);
        if (d < best) best = d, hit = i;
      }
      if (hit >= 0) choose(hit), view = 0;
    }
  } else if (view == 2) {
    if (e == px::SWIPE_UP) view = 0;
    else if (e == px::TAP) choose(sel + 1);
  } else {
    if (e == px::SWIPE_UP) view = 1;
    else if (e == px::SWIPE_DOWN) view = 2;
    else if (e == px::TAP) choose(sel + 1);
  }
}

// ---- entry points -----------------------------------------------------------------------------------------------------
inline void init() {
  auto ps = [](size_t n) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    memset(p, 0, n);
    return p;
  };
  gs = (Gauge *) ps(sizeof(Gauge) * MAXG);
  stat = (uint16_t *) ps(W * H * 2), wb = (uint16_t *) ps(W * H * 2), wu = (uint16_t *) ps(W * H * 2), wv = (uint16_t *) ps(W * H * 2);
  mapbg = (uint16_t *) ps(W * H * 2);
  wk = (uint8_t *) ps(W * H), wf = (uint8_t *) ps(W * H), wsp = (uint8_t *) ps(W * H), wa = (uint8_t *) ps(W * H);
  tile = (uint8_t *) ps(256 * 256);
  make_tile();
  build_scene();
  last_ms = esphome::millis();
}

inline uint32_t stat_us = 0, stat_max = 0, stat_n = 0, stat_at = 0;

inline void frame() {
  if (!stat) return;
  uint32_t t0 = esphome::micros(), now = esphome::millis();
  float dt = clampf((now - last_ms) / 1000.0f, 0, 0.25f);
  last_ms = now, frame_no++, t_s += dt;
  handle_touch();
  if (rx_ms && now - rx_ms > 3 * 3600000u) ng = 0, rx_ms = 0, picked = false, dirty = true;
  // nothing chosen yet, or left alone for a quarter of an hour: show whichever gauge is most unusual
  if (ng >= 3 && now - rx_ms > 4000 && (!picked || (now - touch_ms > 900000 && view == 0 && frame_no % 256 == 0))) {
    int odd = most_unusual();
    if (!picked || odd != sel) choose(odd);
  }
  if (view == 1) draw_map();
  else if (view == 2) draw_graph();
  else {
    if (dirty) build_scene();
    memcpy(px::buf, stat, W * H * 2);
    draw_water();
    draw_logs(dt);
    draw_spray(dt);
    draw_life();
    draw_weather(dt);
    draw_strip();
  }
  px::present();
  uint32_t us = esphome::micros() - t0;
  stat_us += us, stat_n++;
  if (us > stat_max) stat_max = us;
  if (now - stat_at > 60000) {
    if (stat_n) ESP_LOGI("rivers", "frame avg %u us, max %u us", (unsigned) (stat_us / stat_n), (unsigned) stat_max);
    stat_us = stat_max = stat_n = 0, stat_at = now;
  }
}

}  // namespace rivers

#pragma GCC pop_options
