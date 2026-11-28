// Tides: a working wharf right now, at five tide stations from Boston to the Bay of Fundy.
// Still camera looking across the water at the wharf. The water stands where the gauge says it does: the pilings
// show their stain, barnacle and rockweed bands, the gangway steepens as the float drops, the lobster boat and the
// skiff ride their lines (the skiff grounds out on the flats), the tide staff and ladder go under rung by rung,
// mud and a half-tide ledge uncover for clammers, gulls, a heron and a hauled-out seal. The current streams past
// the pilings toward shore on the flood and seaward on the ebb, and goes glassy at slack. When the observed water
// runs well above the prediction the sea gets up, and if it reaches the deck it slops over. Each station's scale
// follows its own range (Eastport and Saint John stand on tall pilings). Sky, sun, Moon with its phase, cloud,
// rain, snow, fog and harbour ice follow the readings.
// Strip: name and stage, height now against the prediction, rate, next high and low, today's range, water and air.
// Touch: tap or swipe sideways for the next / previous station; swipe up for today's curve (prediction, observed,
// now, sun and moon); swipe up again for the coast map with every station's stage (tap one to pick it); swipe
// down goes back one view.
// Drawn at 240x240, shown at 2x through pixels.h (no LVGL). Data from companion/sensecap/tides.py through the
// set_tides action, one message for the sky line and one per station:
//   sky  unix_time moon_phase
//   st   id name kind lat lon age_min obs_m pred_m rate_m_per_h next1 next1_min next1_m next2 next2_min next2_m
//        day_low_m day_high_m low_all_m high_all_m mean_range_m wtmp atmp wspd gst wdir pres cloud_pct wcode
//        precip_mm vis_m ice sun_el sun_az moon_el moon_az now_min sunrise_min sunset_min moonrise_min moonset_min
//   cp   id step_min cm,cm,...   predicted curve from local midnight
//   co   id step_min cm,cm,...   observed on the same grid
// Not to be used for navigation.
#pragma once

#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "esphome/core/log.h"

// The water is the hot loop: build this file at -O2 (ESPHome builds at -Os).
#pragma GCC push_options
#pragma GCC optimize("O2")

namespace tides {

static_assert(px::W == 240 && px::H == 240, "tides.h must be included before pixels.h");

#include "tides_map.h"

// ---- scene constants -------------------------------------------------------------------------------
static const int W = 240, H = 240, SH = 190, HZ = 84;   // scene height (the strip is below), horizon row
static const float FOC = 150.0f, HEAD = 140.0f;          // focal length px; the camera looks south-east
static const float PI = 3.14159265f, TWO_PI = 6.2831853f, DEG = 0.017453293f, FT = 3.28084f;
static const int NCURVE = 97;
static const int16_t NONE16 = -32768;
static const uint16_t KEY = 0x0020;                      // transparent in the wharf layer
static const int PILES[6] = {14, 36, 58, 80, 102, 124};
static const int GUIDES[2] = {160, 198};
static const int FLOAT_X0 = 152, FLOAT_X1 = 204, BOAT_X = 87, BOAT_L = 38, SKIFF_X = 40, LADDER_X = 66;

// ---- station data ------------------------------------------------------------------------------
struct Station {
  std::string id, name;
  char kind = 'P', n1 = 0, n2 = 0;
  float lat = 0, lon = 0, age = NAN, obs = NAN, pred = NAN, rate = NAN, n1min = NAN, n1h = NAN, n2min = NAN, n2h = NAN,
        lo = NAN, hi = NAN, lo_all = NAN, hi_all = NAN, mean_range = NAN, wtmp = NAN, atmp = NAN, wspd = NAN, gst = NAN,
        wdir = NAN, pres = NAN, cloud = NAN, wcode = NAN, precip = NAN, vis = NAN, ice = 0, sun_el = NAN, sun_az = NAN,
        moon_el = NAN, moon_az = NAN, now_min = NAN, rise = NAN, set = NAN, mrise = NAN, mset = NAN;
  int16_t cp[NCURVE], co[NCURVE];
  int step = 15;
  uint32_t rx = 0;
  Station() {
    for (int i = 0; i < NCURVE; i++) cp[i] = co[i] = NONE16;
  }
};
inline std::vector<Station> stations;
inline std::string sel_id = "8418150";
inline float moon_phase = 0.5f;
inline double unix_time = 0;
inline uint32_t rx_ms = 0;
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0;
inline int view = 0;  // 0 wharf, 1 curve, 2 map

// ---- what the scene is drawn with -------------------------------------------------------------------
struct Look {
  float light = 1, lr = 1, lg = 1, lb = 1;   // ambient light and its tint
  float cover = 0.3f, vis_m = 20000, pint = 0;
  int precip = 0;                            // 0 none, 1 rain, 2 snow
  bool thunder = false, snowy = false, night = false;
  float sun_el = 30, sun_az = 150, moon_el = -20, moon_az = 0;
  int hr = 180, hg = 200, hb = 220;          // horizon sky colour
  int fr = 150, fg = 160, fb = 170;          // fog colour
  float fog[4] = {0, 0, 0, 0};               // fog weight by depth class: wharf, float, far water, far shore
  int month = 6;
  float wind = 3, wdir = 220, rough = 0.2f, amp = 0.6f;
  float cur = 0;                             // current: -1 full flood (toward shore, left) .. +1 full ebb
  float ice = 0;
};
inline Look look;
struct Geom {
  float ppf = 4, y0 = 166, hi = 11.5f, lo = -1, deck_ft = 15;
  int deck_y = 100;
  float level = 5, pred = 5, wet = 6, surge = 0;   // feet
  int yw = 140, wet_y = 136;
};
inline Geom geo;
inline int16_t bed_y[W];
inline int16_t ywx[W];
inline uint16_t *sky = nullptr, *sky_back = nullptr, *stat = nullptr, *mapbg = nullptr;
inline uint8_t *cloud_tile = nullptr;
inline uint8_t cloud_cdf[256];
inline int16_t row_x0[SH], row_x1[SH];
inline uint16_t wrow[SH], whi[SH], wlo[SH], wgl[SH];
inline int8_t SINT[256];
inline int sky_part = 0, stat_yw = -999;
inline bool sky_first = true, stat_dirty = true, map_dirty = true;
inline float cloud_x = 0, t_s = 0;
inline uint32_t last_ms = 0, frame_no = 0, flash_until = 0, next_flash = 0;
inline int glint_x = -999, glint_r = 255, glint_g = 240, glint_b = 200;

// ---- helpers ---------------------------------------------------------------------------------------------
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float smooth(float a, float b, float v) {
  float t = clampf((v - a) / (b - a), 0, 1);
  return t * t * (3 - 2 * t);
}
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float nz(float v, float d) { return std::isnan(v) ? d : v; }
inline uint16_t rgbi(int r, int g, int b) {
  uint16_t c = px::rgb(r < 0 ? 0 : (r > 255 ? 255 : r), g < 0 ? 0 : (g > 255 ? 255 : g), b < 0 ? 0 : (b > 255 ? 255 : b));
  return c == KEY ? (uint16_t) (KEY + 1) : c;
}
inline uint32_t hash2(int a, int b) {
  uint32_t h = (uint32_t) a * 374761393u + (uint32_t) b * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
inline float hashf(int a, int b) { return (hash2(a, b) & 0xFFFF) / 65536.0f; }
inline uint16_t avg(uint16_t a, uint16_t b) { return (uint16_t) (((a & 0xF7DE) >> 1) + ((b & 0xF7DE) >> 1)); }
inline uint16_t mix25(uint16_t a, uint16_t b) { return avg(a, avg(a, b)); }  // a with a quarter of b

// A scene colour: daylight colour -> lit by the hour -> faded by fog for its depth class.
inline uint16_t col(uint32_t hex, int cls = 0, float k = 1) {
  float r = ((hex >> 16) & 255) * look.lr * k, g = ((hex >> 8) & 255) * look.lg * k, b = (hex & 255) * look.lb * k;
  float f = look.fog[cls];
  return rgbi((int) lerp(r, look.fr, f), (int) lerp(g, look.fg, f), (int) lerp(b, look.fb, f));
}
// A light source: not dimmed by the hour, only by fog.
inline uint16_t lamp(uint32_t hex, int cls = 0) {
  float f = look.fog[cls] * 0.7f;
  return rgbi((int) lerp((hex >> 16) & 255, look.fr, f), (int) lerp((hex >> 8) & 255, look.fg, f), (int) lerp(hex & 255, look.fb, f));
}
inline void glow(int cx, int cy, int rad, int r, int g, int b) {
  for (int j = -rad; j <= rad; j++)
    for (int i = -rad; i <= rad; i++) {
      int d2 = i * i + j * j;
      if (d2 > rad * rad) continue;
      float k = 1 - sqrtf((float) d2) / rad;
      k *= k;
      px::add_light(cx + i, cy + j, (int) (r * k), (int) (g * k), (int) (b * k));
    }
}

inline Station *selected() {
  for (auto &s : stations)
    if (s.id == sel_id) return &s;
  return stations.empty() ? nullptr : &stations[0];
}
inline float yf(float ft) { return geo.y0 - ft * geo.ppf; }
inline int yi(float ft) { return (int) lroundf(yf(ft)); }
inline float ft_of(float y) { return (geo.y0 - y) / geo.ppf; }

// ---- tables ----------------------------------------------------------------------------------------------
inline void make_clouds() {
  static float acc[256];
  uint32_t hist[256] = {0};
  for (int y = 0; y < 256; y++) {
    for (int x = 0; x < 256; x++) acc[x] = 0;
    float a = 0.5f;
    for (int o = 0; o < 5; o++) {
      int s = 64 >> o, n = 256 / s;
      int gy = y / s;
      float fy = (y % s) / (float) s;
      fy = fy * fy * (3 - 2 * fy);
      for (int x = 0; x < 256; x++) {
        int gx = x / s;
        float fx = (x % s) / (float) s;
        fx = fx * fx * (3 - 2 * fx);
        float v00 = hashf(gx % n + o * 977, gy % n), v10 = hashf((gx + 1) % n + o * 977, gy % n);
        float v01 = hashf(gx % n + o * 977, (gy + 1) % n), v11 = hashf((gx + 1) % n + o * 977, (gy + 1) % n);
        acc[x] += a * lerp(lerp(v00, v10, fx), lerp(v01, v11, fx), fy);
      }
      a *= 0.5f;
    }
    for (int x = 0; x < 256; x++) {
      int v = (int) clampf((acc[x] - 0.2f) / 0.75f * 255, 0, 255);
      cloud_tile[y * 256 + x] = v;
      hist[v]++;
    }
  }
  uint32_t run = 0;
  int q = 0;
  for (int v = 0; v < 256 && q < 256; v++) {
    run += hist[v];
    while (q < 256 && run >= (uint32_t) q * 256) cloud_cdf[q++] = v;
  }
  while (q < 256) cloud_cdf[q++] = 255;
}

// ---- the tide now ------------------------------------------------------------------------------------------
inline float curve_at(const int16_t *c, int step, float minute) {  // metres, NAN when missing
  float f = minute / step;
  int i = (int) floorf(f);
  if (i < 0 || i >= NCURVE - 1 || c[i] == NONE16) return NAN;
  if (c[i + 1] == NONE16) return c[i] / 100.0f;
  return (c[i] + (c[i + 1] - c[i]) * (f - i)) / 100.0f;
}
inline float now_minute(Station *s) { return nz(s->now_min, 720) + (esphome::millis() - s->rx) / 60000.0f; }

// Scale, deck height and the bottom profile for the selected station.
inline void set_geometry() {
  Station *s = selected();
  float hi = s ? nz(s->hi_all, 3.5f) * FT : 11.5f, lo = s ? nz(s->lo_all, -0.3f) * FT : -1.0f;
  if (lo > 0) lo = 0;
  float total = hi + 3.5f - lo, pxs = 40 + 1.5f * total;
  geo.ppf = pxs / total, geo.hi = hi, geo.lo = lo;
  geo.y0 = 166 + lo * geo.ppf;
  geo.deck_ft = hi + 3.5f;
  geo.deck_y = yi(geo.deck_ft);
  static const float BED[][2] = {{0, 1.42f},   {8, 1.33f},   {16, 1.02f},  {22, 0.84f},  {30, 0.62f},  {50, 0.41f},
                                 {70, 0.21f},  {86, 0.03f},  {94, -0.22f}, {104, -0.34f}, {120, -0.5f}, {150, -0.9f},
                                 {204, -0.9f}, {214, -0.25f}, {221, 0.34f}, {228, 0.45f}, {234, 0.40f}, {239, 0.22f}};
  int n = sizeof(BED) / sizeof(BED[0]), k = 0;
  for (int x = 0; x < W; x++) {
    while (k < n - 2 && x > BED[k + 1][0]) k++;
    float t = clampf((x - BED[k][0]) / (BED[k + 1][0] - BED[k][0]), 0, 1);
    float f = lerp(BED[k][1], BED[k + 1][1], t);
    if (x >= 47 && x <= 54) f += 0.07f * sinf((x - 47) / 7.0f * PI);     // a boulder on the flat
    float y = yf(f * hi) + (hashf(x / 2, 77) - 0.5f) * (x < 26 || x > 212 ? 2.2f : 0.9f);
    bed_y[x] = (int16_t) clampf(y, 0, 400);
  }
  stat_dirty = true;
}

inline void set_level() {
  Station *s = selected();
  if (!s) {
    geo.level = geo.pred = geo.hi * 0.45f, geo.wet = geo.hi * 0.9f, geo.surge = 0;
    look.cur = 0.5f;
  } else {
    float m = now_minute(s), p_now = curve_at(s->cp, s->step, m), p_rx = curve_at(s->cp, s->step, nz(s->now_min, 720));
    float drift = (std::isnan(p_now) || std::isnan(p_rx)) ? 0 : p_now - p_rx;
    float pred = nz(s->pred, 1.5f) + drift, obs = std::isnan(s->obs) ? pred : s->obs + drift;
    geo.level = obs * FT, geo.pred = pred * FT, geo.surge = (obs - pred) * FT;
    float wet = obs;
    for (float back = 0; back <= 390; back += 15) {
      float v = curve_at(s->co, s->step, m - back);
      if (std::isnan(v)) v = curve_at(s->cp, s->step, m - back);
      if (!std::isnan(v) && v > wet) wet = v;
    }
    geo.wet = wet * FT;
    float full = nz(s->mean_range, 3) * 0.25f;   // about the fastest the tide moves, m/h
    look.cur = clampf(-nz(s->rate, 0) / full, -1, 1);
  }
  geo.yw = (int) clampf(lroundf(yf(geo.level)), HZ + 4, SH - 6);
  geo.wet_y = std::min(geo.yw - 1, yi(geo.wet));
}

// ---- scene look from the readings ---------------------------------------------------------------------------
struct Key {
  float el;
  uint8_t hr, hg, hb, zr, zg, zb;
};
static const Key SKYK[] = {
    {-18, 14, 20, 34, 5, 8, 18},      {-12, 22, 28, 48, 8, 12, 26},     {-7, 48, 52, 84, 14, 20, 46},
    {-3, 170, 100, 96, 40, 52, 100},  {0, 236, 150, 104, 66, 92, 150},  {4, 246, 196, 140, 84, 128, 190},
    {10, 200, 214, 222, 74, 132, 205}, {30, 176, 204, 228, 52, 110, 196}, {90, 170, 200, 228, 40, 96, 186},
};
inline void sky_key(float el, int &hr, int &hg, int &hb, int &zr, int &zg, int &zb) {
  int n = sizeof(SKYK) / sizeof(SKYK[0]);
  if (el <= SKYK[0].el) {
    hr = SKYK[0].hr, hg = SKYK[0].hg, hb = SKYK[0].hb, zr = SKYK[0].zr, zg = SKYK[0].zg, zb = SKYK[0].zb;
    return;
  }
  for (int i = 1; i < n; i++)
    if (el <= SKYK[i].el || i == n - 1) {
      const Key &a = SKYK[i - 1], &b = SKYK[i];
      float t = clampf((el - a.el) / (b.el - a.el), 0, 1);
      hr = lerp(a.hr, b.hr, t), hg = lerp(a.hg, b.hg, t), hb = lerp(a.hb, b.hb, t);
      zr = lerp(a.zr, b.zr, t), zg = lerp(a.zg, b.zg, t), zb = lerp(a.zb, b.zb, t);
      return;
    }
}
inline bool sky_xy(float el_deg, float az_deg, int &x, int &y) {
  float rel = az_deg - HEAD;
  while (rel > 180) rel -= 360;
  while (rel < -180) rel += 360;
  if (fabsf(rel) > 60) return false;
  x = W / 2 + (int) (tanf(rel * DEG) * FOC);
  y = HZ - (int) (tanf(el_deg * DEG) * FOC);
  return x > -12 && x < W + 12 && y > -12;
}

inline void update_look() {
  Station *s = selected();
  Look &L = look;
  L.sun_el = s ? nz(s->sun_el, 30) : 30, L.sun_az = s ? nz(s->sun_az, 150) : 150;
  L.moon_el = s ? nz(s->moon_el, -20) : -20, L.moon_az = s ? nz(s->moon_az, 0) : 0;
  if (!s && clock_ok) {   // without the PC: the sun from the clock, roughly
    float hr = clock_h + clock_m / 60.0f;
    L.sun_el = 40 * sinf((hr - 6.5f) / 12 * PI) - (hr < 6.5f || hr > 18.5f ? 10 : 0);
    L.sun_az = 180 + (hr - 12) * 15;
  }
  float cover = s ? nz(s->cloud, 40) / 100.0f : 0.4f;
  int code = s ? (int) nz(s->wcode, 0) : 0;
  float vis = s ? nz(s->vis, 20000) : 20000;
  if (code == 45 || code == 48) vis = std::min(vis, 500.0f);
  L.vis_m = clampf(vis, 90, 40000);
  L.cover = clampf(cover, 0, 1);
  float atmp = s ? nz(s->atmp, 8) : 8, mm = s ? nz(s->precip, 0) : 0;
  bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86;
  bool rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82) || code >= 95;
  L.precip = 0, L.pint = 0;
  if (snow || rain || mm > 0.05f) {
    L.precip = (snow || (atmp <= 0.5f && code < 95)) ? 2 : 1;
    float lvl = (code == 51 || code == 61 || code == 71 || code == 80 || code == 85 || code == 56 || code == 66) ? 0.3f
                : (code == 53 || code == 63 || code == 73 || code == 81 || code == 57) ? 0.6f : 0.9f;
    if (!(snow || rain)) lvl = 0.25f;
    L.pint = clampf(std::max(lvl, mm / 4.0f), 0.15f, 1.0f);
  }
  L.thunder = code >= 95;
  L.ice = s ? clampf(nz(s->ice, 0), 0, 1) : 0;
  L.snowy = atmp < -0.5f && (L.precip == 2 || L.ice > 0.1f);
  L.month = 1 + (int) (fmod(unix_time / 86400.0 / 365.2425, 1.0) * 12);
  if (unix_time == 0) L.month = 6;
  float se = L.sun_el;
  float l = se > 8 ? 1.0f : se > 0 ? lerp(0.66f, 1.0f, se / 8) : se > -6 ? lerp(0.40f, 0.66f, (se + 6) / 6)
            : se > -12 ? lerp(0.30f, 0.40f, (se + 12) / 6) : 0.30f;
  if (L.moon_el > 0 && se < -6) l += 0.12f * sinf(moon_phase * PI) * (1 - cover * 0.8f);
  l *= 1.0f - 0.32f * cover * cover;
  if (L.precip) l *= 1.0f - 0.15f * L.pint;
  L.light = clampf(l, 0.24f, 1);
  L.night = se < -5;
  float warm = (se > -5 && se < 9) ? clampf(1 - fabsf(se - 2) / 7, 0, 1) * (1 - cover * 0.7f) : 0;
  float cool = smooth(0, -9, se);
  L.lr = L.light * (1 + 0.10f * warm - 0.22f * cool), L.lg = L.light * (1 - 0.02f * warm - 0.06f * cool);
  L.lb = L.light * (1 - 0.16f * warm + 0.30f * cool);
  int hr, hg, hb, zr, zg, zb;
  sky_key(se, hr, hg, hb, zr, zg, zb);
  float grey = (hr + hg + hb) / 3.0f, ov = cover * cover * 0.8f;
  L.hr = lerp(hr, grey * 0.9f, ov), L.hg = lerp(hg, grey * 0.92f, ov), L.hb = lerp(hb, grey * 0.97f, ov);
  float fl = 0.62f * L.light + 0.05f;
  L.fr = (int) lerp(L.hr, 208 * fl, 0.6f), L.fg = (int) lerp(L.hg, 212 * fl, 0.6f), L.fb = (int) lerp(L.hb, 216 * fl, 0.6f);
  static const float DIST[4] = {45, 85, 700, 2600};
  for (int i = 0; i < 4; i++) L.fog[i] = clampf(1 - expf(-2.6f * DIST[i] / L.vis_m), 0, 0.97f);
  L.wind = s ? nz(s->wspd, 3) : 3, L.wdir = s ? nz(s->wdir, 220) : 220;
  L.rough = clampf(L.wind / 13.0f + fabsf(look.cur) * 0.30f + std::max(0.0f, geo.surge - 1) * 0.12f, 0.02f, 1);
  L.amp = clampf(0.2f + L.wind * 0.11f + std::max(0.0f, geo.surge - 0.8f) * 0.5f, 0.2f, 4.0f);
  // the water, row by row: sky colour far away, the harbour's own colour close in
  char kind = s ? s->kind : 'P';
  uint32_t body = kind == 'F' ? 0x6E5238 : kind == 'S' ? 0x24443F : kind == 'B' ? 0x163F58 : kind == 'E' ? 0x184A52 : 0x1C4A4C;
  float br = ((body >> 16) & 255) * L.lr, bg = ((body >> 8) & 255) * L.lg, bb = (body & 255) * L.lb;
  float bgrey = (br + bg + bb) / 3, dull = 0.55f * cover * cover;
  br = lerp(br, bgrey, dull), bg = lerp(bg, bgrey * 1.04f, dull), bb = lerp(bb, bgrey * 1.06f, dull);
  float sr = lerp(L.hr, zr, 0.35f), sg = lerp(L.hg, zg, 0.35f), sb = lerp(L.hb, zb, 0.35f);
  for (int y = HZ; y < SH; y++) {
    float d = (y - HZ) / (float) (SH - HZ), k = 0.80f - 0.5f * powf(d, 0.6f);   // share of sky in the colour
    if (kind == 'F') k *= 0.7f;
    float r = lerp(br, sr, k), g = lerp(bg, sg, k), b = lerp(bb, sb, k);
    float dist = 45.0f * (SH - HZ) / (y - HZ + 1.5f);
    float f = clampf(1 - expf(-2.6f * dist / L.vis_m), 0, 0.97f);
    r = lerp(r, L.fr, f), g = lerp(g, L.fg, f), b = lerp(b, L.fb, f);
    wrow[y] = rgbi(r, g, b);
    float hk = 0.32f * (1 - f);
    whi[y] = rgbi(lerp(r, std::max((float) L.hr, 255 * L.light), hk), lerp(g, std::max((float) L.hg, 255 * L.light), hk),
                  lerp(b, std::max((float) L.hb, 255 * L.light), hk));
    wlo[y] = rgbi(r * (1 - 0.22f * (1 - f)), g * (1 - 0.2f * (1 - f)), b * (1 - 0.16f * (1 - f)));
  }
  // sun or moon glitter path
  glint_x = -999;
  int gx, gy;
  if (L.cover < 0.85f && L.vis_m > 1500) {
    if (se > -1 && se < 40 && sky_xy(se, L.sun_az, gx, gy)) {
      glint_x = gx, glint_r = 255, glint_g = se > 8 ? 244 : 190 + se * 6, glint_b = se > 8 ? 214 : 110 + se * 10;
    } else if (se < -6 && L.moon_el > 1 && L.moon_el < 45 && sinf(moon_phase * PI) > 0.35f && sky_xy(L.moon_el, L.moon_az, gx, gy)) {
      float k = 0.5f + 0.5f * sinf(moon_phase * PI);
      glint_x = gx, glint_r = 120 * k, glint_g = 130 * k, glint_b = 150 * k;
    }
  }
  for (int y = HZ; y < SH; y++) {
    int r, g, b;
    px::unpack(wrow[y], r, g, b);
    wgl[y] = rgbi((r + glint_r * 2) / 3, (g + glint_g * 2) / 3, (b + glint_b * 2) / 3);
  }
  stat_dirty = true;
}

// ---- sky and the far shore ------------------------------------------------------------------------------------
inline void far_put(int x, int y, uint16_t c) {
  if (x >= 0 && x < W && y >= 0 && y <= HZ) sky_back[y * W + x] = c;
}
inline void far_rect(int x, int y, int w, int h, uint16_t c) {
  for (int j = y; j < y + h; j++)
    for (int i = x; i < x + w; i++) far_put(i, j, c);
}
// A silhouette along the horizon: height(x) px above it.
template <typename F> inline void far_hill(F height, uint32_t hex, uint32_t top_hex, bool trees) {
  for (int x = 0; x < W; x++) {
    int h = (int) height(x);
    if (h <= 0) continue;
    if (trees && (hash2(x, 5) & 3) == 0) h++;
    for (int j = 0; j < h; j++) far_put(x, HZ - j, col(j >= h - 2 ? top_hex : hex, 3, 1 - 0.1f * hashf(x, j)));
  }
}
inline void far_shore() {
  Station *s = selected();
  char kind = s ? s->kind : 'P';
  bool night = look.night;
  uint32_t spruce = look.snowy ? 0x4A5A58 : 0x2E4A3C, spruce_top = look.snowy ? 0x8FA0A0 : 0x3A5A46;
  uint16_t lit = lamp(0xFFD890, 3), red = lamp(0xFF5040, 3);
  if (kind == 'P') {          // low spruce islands, a stone fort, a breakwater light
    far_hill([](int x) { return x < 96 ? 3 + 3.5f * sinf(x * 0.045f + 0.6f) + 2 * hashf(x / 5, 1) : 0.0f; }, spruce, spruce_top, true);
    far_hill([](int x) { return x > 150 ? 2 + 4 * sinf((x - 150) * 0.033f) + 2 * hashf(x / 6, 2) : 0.0f; }, spruce, spruce_top, true);
    far_rect(112, HZ - 3, 17, 4, col(0x7E7A72, 3));
    far_rect(113, HZ - 4, 15, 1, col(0x696660, 3));
    for (int i = 0; i < 5; i++) far_put(114 + i * 3, HZ - 2, col(0x3A3A38, 3));
    far_rect(180, HZ - 1, 34, 2, col(0x6A6862, 3));
    far_rect(212, HZ - 7, 3, 7, col(0xE8E6DE, 3));
    far_rect(212, HZ - 8, 3, 1, col(0x303030, 3));
  } else if (kind == 'B') {   // the dome islands, steep on their seaward side
    far_hill([](int x) { return 4 + 3 * sinf(x * 0.021f + 2); }, 0x5A7088, 0x6A8098, false);
    static const int ISL[4][3] = {{44, 30, 13}, {98, 26, 10}, {150, 34, 15}, {214, 24, 9}};
    for (auto &i : ISL)
      far_hill([&](int x) {
        float t = (x - i[0]) / (float) i[1];
        if (t < -1 || t > 0.72f) return 0.0f;
        return i[2] * powf(std::max(0.0f, 1 - t * t), t > 0 ? 0.35f : 0.8f);
      }, spruce, spruce_top, true);
  } else if (kind == 'E') {   // a long island across the passage: fields, houses, a light on the head
    far_hill([](int x) { return 5 + 4 * sinf(x * 0.017f + 1) + 2.5f * sinf(x * 0.06f) + hashf(x / 4, 3); }, spruce, spruce_top, true);
    for (int x = 60; x < 140; x++)
      if (hashf(x / 9, 8) > 0.5f) far_put(x, HZ - 2, col(look.snowy ? 0xC8D0D0 : 0x6E8A4A, 3)), far_put(x, HZ - 1, col(look.snowy ? 0xC8D0D0 : 0x6E8A4A, 3));
    static const int HOUSE[5] = {70, 88, 101, 124, 160};
    for (int hx : HOUSE) {
      far_rect(hx, HZ - 4, 4, 3, col(0xD8D4C8, 3));
      far_rect(hx, HZ - 5, 4, 1, col(0x4A4040, 3));
      if (night) far_put(hx + 1, HZ - 3, lit);
    }
    far_rect(8, HZ - 14, 3, 8, col(0xECEAE2, 3));
    far_rect(8, HZ - 11, 3, 2, col(0xB03A30, 3));
    far_rect(8, HZ - 15, 3, 1, col(0x2A2A2A, 3));
  } else if (kind == 'S') {   // a city skyline behind low harbour islands
    for (int i = 0; i < 26; i++) {
      int x = 46 + i * 6 + (int) (hash2(i, 4) % 3), w = 4 + (int) (hash2(i, 5) % 4);
      int h = 6 + (int) (hash2(i, 6) % 14) + (i > 8 && i < 18 ? 9 : 0);
      uint32_t c = (hash2(i, 7) & 1) ? 0x62707E : 0x75808A;
      far_rect(x, HZ - h, w, h + 1, col(c, 3));
      if ((hash2(i, 9) & 3) == 0) far_rect(x + w / 2, HZ - h - 3, 1, 3, col(0x62707E, 3));
      for (int j = 2; j < h - 1; j += 2)
        for (int k = 1; k < w - 1; k++)
          if (night ? (hash2(x + k, j) % 5) < 2 : (hash2(x + k, j) % 7) == 0) far_put(x + k, HZ - j, night ? lit : col(0x93A0AC, 3));
      if (night && h > 20) far_put(x + w / 2, HZ - h - 1, red);
    }
    far_hill([](int x) { return x < 60 ? 2 + 2.5f * sinf(x * 0.06f + 1) : (x > 200 ? 3 + 2 * sinf(x * 0.08f) : 0.0f); }, spruce, spruce_top, true);
  } else {                    // a port under the hills: gantry cranes, a stack
    far_hill([](int x) { return 9 + 5 * sinf(x * 0.019f + 0.4f) + 3 * sinf(x * 0.05f + 2) + hashf(x / 4, 6); }, spruce, spruce_top, true);
    far_rect(60, HZ - 3, 120, 4, col(0x70706C, 3));
    for (int i = 0; i < 3; i++) {
      int x = 84 + i * 26;
      uint16_t c = col(i == 1 ? 0xC0442E : 0x2E6A9A, 3);
      far_rect(x, HZ - 15, 1, 12, c), far_rect(x + 6, HZ - 15, 1, 12, c);
      far_rect(x - 9, HZ - 16, 22, 1, c), far_rect(x, HZ - 9, 7, 1, c);
      for (int k = 0; k < 4; k++) far_put(x + 3 - k * 3, HZ - 17 - k, c);
      if (night) far_put(x + 3, HZ - 17, red), far_put(x - 8, HZ - 15, lit);
    }
    for (int i = 0; i < 9; i++) far_rect(64 + i * 5 + (i > 4 ? 44 : 0), HZ - 5, 4, 2, col((hash2(i, 3) & 1) ? 0xA0522E : 0x3E6E8E, 3));
    far_rect(194, HZ - 22, 2, 14, col(0xB8B4AC, 3));
    far_rect(194, HZ - 22, 2, 2, col(0xB03A30, 3));
  }
  if (night && kind != 'S')
    for (int i = 0; i < 14; i++) {
      int x = (int) (hash2(i, 31 + kind) % W);
      if (sky_back[(HZ - 1) * W + x] != sky_back[(HZ - 12) * W + x]) far_put(x, HZ - 1 - (int) (hash2(i, 5) % 2), lit);
    }
}

inline void build_sky_rows(int ya, int yb, bool finish) {
  int hr, hg, hb, zr, zg, zb;
  float se = look.sun_el;
  sky_key(se, hr, hg, hb, zr, zg, zb);
  float cover = look.cover, L = look.light;
  float grey = (zr + zg + zb) / 3.0f, ov = cover * cover * 0.8f;
  zr = lerp(zr, grey, ov), zg = lerp(zg, grey, ov), zb = lerp(zb, grey * 1.05f, ov);
  hr = look.hr, hg = look.hg, hb = look.hb;
  int sx = -999, sy = -999, mx = -999, my = -999;
  bool sun_vis = sky_xy(se, look.sun_az, sx, sy) && se > -2;
  bool moon_vis = sky_xy(look.moon_el, look.moon_az, mx, my) && look.moon_el > -1;
  float lit_t = smooth(-4, 6, se);
  float warm = (se > -5 && se < 9) ? (1 - fabsf(se - 2) / 7) : 0;
  warm = clampf(warm, 0, 1) * (1 - cover * 0.6f);
  int cr = lerp(40, 240, lit_t), cg = lerp(40, 240, lit_t), cb = lerp(50, 244, lit_t);
  cr = lerp(cr, 255, warm * 0.8f), cg = lerp(cg, 170, warm * 0.8f), cb = lerp(cb, 134, warm * 0.8f);
  float dull = 1 - 0.42f * cover;
  cr *= dull, cg *= dull, cb *= dull;
  int dr = lerp(26, 118, lit_t) * (1 - 0.3f * cover), dg = lerp(26, 124, lit_t) * (1 - 0.3f * cover),
      db = lerp(34, 136, lit_t) * (1 - 0.3f * cover);
  if (look.precip) dr *= 0.78f, dg *= 0.78f, db *= 0.8f;
  int thr = cloud_cdf[(int) clampf((1 - cover) * 255, 0, 255)];
  bool stars = se < -7;
  float fogk = clampf(1.25f - look.vis_m / 4000.0f, 0, 1);
  for (int y = ya; y < yb; y++) {
    float el = (HZ - y + 0.5f) / FOC;
    float t = powf(clampf(el / 0.55f, 0, 1), 0.6f);
    int r0 = lerp(hr, zr, t), g0 = lerp(hg, zg, t), b0 = lerp(hb, zb, t);
    float D = el > 0.004f ? 1500.0f / el : 375000.0f;
    int tz = (int) (D * 0.012f);
    float near = smooth(0.012f, 0.10f, el);
    float fog_y = clampf(fogk * expf(-el * 9) + clampf(1.1f - look.vis_m / 500.0f, 0, 0.9f), 0, 1);
    uint16_t *row = sky_back + y * W;
    for (int x = 0; x < W; x++) {
      float X = (x - W / 2) / FOC * D;
      int tx = (int) ((X + cloud_x) * 0.012f);
      int v = cloud_tile[(tz & 255) * 256 + (tx & 255)];
      int dens = (int) lerp(128 + (128 - thr) * 0.9f, v, near);
      float a = clampf((dens - thr) / 40.0f, 0, 1);
      int r = r0, g = g0, b = b0;
      if (sun_vis) {
        int ddx = x - sx, ddy = y - sy;
        float d2 = (float) (ddx * ddx + ddy * ddy);
        float gl = (1 - cover * 0.7f) * (se > 6 ? 80 : 120) / (1 + d2 * 0.005f);
        r += gl, g += gl * (se > 6 ? 0.95f : 0.7f), b += gl * (se > 6 ? 0.8f : 0.45f);
      }
      if (moon_vis && se < -4) {
        int ddx = x - mx, ddy = y - my;
        float gl = 26 * sinf(moon_phase * PI) / (1 + (ddx * ddx + ddy * ddy) * 0.012f);
        r += gl * 0.8f, g += gl * 0.9f, b += gl;
      }
      if (stars && a < 0.5f) {
        uint32_t hsh = hash2(x * 7 + 3, y * 13 + 1);
        if ((hsh & 1023) < 6 && el > 0.03f) {
          int sb = 80 + (hsh >> 12 & 127);
          float vv = (1 - a * 2) * smooth(-7, -13, se);
          r += sb * vv, g += sb * vv, b += (sb + 20) * vv;
        }
      }
      if (a > 0) {
        float sh = clampf((dens - thr) / 90.0f, 0, 1);
        int ccr = lerp(cr, dr, sh), ccg = lerp(cg, dg, sh), ccb = lerp(cb, db, sh);
        r = lerp(r, ccr, a), g = lerp(g, ccg, a), b = lerp(b, ccb, a);
      }
      if (fog_y > 0) r = lerp(r, look.fr, fog_y), g = lerp(g, look.fg, fog_y), b = lerp(b, look.fb, fog_y);
      row[x] = rgbi(r, g, b);
    }
  }
  if (!finish) return;
  auto over = [&](int x, int y, int r, int g, int b, float k) {
    if (x < 0 || x >= W || y < 0 || y > HZ) return;
    float el = (HZ - y + 0.5f) / FOC;
    float D = 1500.0f / std::max(el, 0.004f);
    int tz = (int) (D * 0.012f), tx = (int) (((x - W / 2) / FOC * D + cloud_x) * 0.012f);
    int v = cloud_tile[(tz & 255) * 256 + (tx & 255)];
    float a = clampf((v - thr) / 40.0f, 0, 1) * smooth(0.012f, 0.10f, el) + (el < 0.012f ? cover : 0);
    float vis = k * (1 - clampf(a, 0, 1) * 0.85f) * (1 - clampf(1.2f - look.vis_m / 2500.0f, 0, 0.9f)) * (1 - 0.96f * smooth(0.75f, 1.0f, cover));
    int r0, g0, b0;
    px::unpack(sky_back[y * W + x], r0, g0, b0);
    sky_back[y * W + x] = rgbi(lerp(r0, r, vis), lerp(g0, g, vis), lerp(b0, b, vis));
  };
  if (sun_vis) {
    int r = 255, g = se > 8 ? 250 : 200 + se * 6, b = se > 8 ? 232 : 120 + se * 10;
    for (int j = -5; j <= 5; j++)
      for (int i = -5; i <= 5; i++)
        if (i * i + j * j <= 27) over(sx + i, sy + j, r, g, b, 1);
  }
  if (moon_vis) {  // the Moon with its phase: it sets the range
    float k = cosf(moon_phase * TWO_PI);
    bool waxing = moon_phase < 0.5f;
    float day = smooth(-4, 6, se);
    for (int j = -6; j <= 6; j++)
      for (int i = -6; i <= 6; i++) {
        if (i * i + j * j > 38) continue;
        float xn = i / 6.2f, yn = j / 6.2f, lim = sqrtf(std::max(0.0f, 1 - yn * yn));
        float xx = waxing ? xn : -xn;
        bool lit = xx >= k * lim;
        bool mare = (hash2((i + 9) / 3, (j + 9) / 3) % 5) < 2;
        if (lit) over(mx + i, my + j, mare ? 206 : 240, mare ? 208 : 240, mare ? 204 : 226, 1 - day * 0.5f);
        else over(mx + i, my + j, 58, 64, 84, 0.35f * (1 - day));
      }
  }
  far_shore();
}
inline void build_sky() {
  build_sky_rows(0, HZ + 1, true);
  std::swap(sky, sky_back);
  sky_part = 0;
}
inline void sky_step() {  // an eighth of the sky per frame; shown when complete
  int rows = HZ + 1, a = sky_part * rows / 8, b = (sky_part + 1) * rows / 8;
  build_sky_rows(a, b, sky_part == 7);
  if (++sky_part == 8) {
    std::swap(sky, sky_back);
    sky_part = 0;
  }
}

// ---- the wharf layer: everything that stands still, down to the bottom --------------------------------------
static const uint8_t DIG[10][5] = {{7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1},
                                   {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7}};
inline void tiny_num(int x, int y, int v, uint16_t c) {
  char b[6];
  snprintf(b, sizeof b, "%d", v);
  for (int i = 0; b[i]; i++, x += 4)
    for (int r = 0; r < 5; r++)
      for (int k = 0; k < 3; k++)
        if (b[i] >= '0' && (DIG[b[i] - '0'][r] & (4 >> k))) px::put(x + k, y + r, c);
}
// Colour of something standing in the tide, by its height: dry, stain, barnacles, rockweed, kelp.
inline uint16_t zone(int x, int y, uint32_t dry, int cls = 0, float k = 1) {
  float f = ft_of(y) / geo.hi;
  uint32_t h = hash2(x, y);
  uint32_t c = dry;
  if (f < 1.02f && f >= 0.93f) c = 0x34322E;                                    // the black line
  else if (f < 0.93f && f >= 0.56f) c = (h % 5) < 3 ? 0xC6C2B2 : ((h >> 4) % 3 ? 0x9C9684 : dry);   // barnacles
  else if (f < 0.56f && f >= 0.16f) c = (h % 6) == 0 ? 0x74662C : ((h >> 3) % 3 ? 0x4C4A22 : 0x3A3A1E);  // rockweed
  else if (f < 0.16f) c = (h % 3) ? 0x3A2C22 : 0x2A2A30;                        // kelp and mussels
  if (y > geo.wet_y && f > 0.5f) k *= 0.72f;                                    // still wet from the last high
  return col(c, cls, k);
}
inline void pile(int x, int w, int top, int cls, bool cap) {
  int bot = std::min(SH - 1, (int) bed_y[std::min(W - 1, x + w / 2)] + 2);
  for (int y = top; y <= bot; y++)
    for (int i = 0; i < w; i++) {
      uint32_t wood = i == 0 ? 0x9C8C76 : (i == w - 1 ? 0x5E5244 : 0x7E705E);
      px::put(x + i, y, zone(x + i, y, wood, cls, i == 0 ? 1.05f : (i == w - 1 ? 0.8f : 1)));
    }
  // rockweed fronds hang past the edges
  for (int y = yi(geo.hi * 0.54f); y < yi(geo.hi * 0.18f) && y <= bot; y++) {
    if ((hash2(x, y) & 3) == 0) px::put(x - 1, y, col(0x54501F, cls));
    if ((hash2(x + 9, y) & 3) == 0) px::put(x + w, y, col(0x3E3C1A, cls));
  }
  if (cap) px::rect(x - 1, top - 2, w + 2, 2, look.snowy ? col(0xF2F4F6, cls) : col(0xE4E0D4, cls));
}
inline void build_stat() {
  uint16_t *save = px::buf;
  px::buf = stat;
  for (int i = 0; i < W * SH; i++) stat[i] = KEY;
  Station *s = selected();
  char kind = s ? s->kind : 'P';
  int dy = geo.deck_y;
  bool winter = look.month <= 3 || look.month == 12;
  uint16_t sky_c = rgbi(look.hr, look.hg, look.hb);
  // the bottom: ledge on the left bank and the half-tide rock, mud flats between
  for (int x = 0; x < W; x++) {
    bool rock = x < 27 || x > 211 || (x >= 47 && x <= 54);
    for (int y = bed_y[x]; y < SH; y++) {
      int depth = y - bed_y[x];
      float f = ft_of(y) / geo.hi;
      uint32_t h = hash2(x, y);
      uint16_t c;
      if (rock) {
        if (f > 1.12f) {
          uint32_t g = look.snowy ? 0xECF0F2 : winter ? 0x8C8658 : 0x5C7C3A;
          c = depth < 3 ? col(g, 0, 0.9f + 0.2f * hashf(x, y)) : col(0x6A5A48, 0, 0.9f + 0.2f * hashf(x / 2, y / 2));
        } else {
          uint32_t gran = (hash2(x / 3, y / 2) % 4) == 0 ? 0x918B82 : 0xA8A298;
          c = zone(x, y, gran, x > 200 ? 1 : 0, depth == 0 ? 1.1f : (hash2(x / 4 + y / 3, 3) % 6 == 0 ? 0.7f : 1));
        }
      } else {
        bool wet = y > geo.wet_y;
        uint32_t mud = wet ? 0x6C6052 : 0x857868;
        if (f > 0.7f) mud = (h % 3) ? 0x8A8478 : 0x6A655C;                       // cobble near the top
        else if ((hash2(x / 3, y) % 9) == 0) mud = wet ? 0x574C40 : 0x716658;    // ripple marks
        c = col(mud, 0, depth == 0 ? 1.12f : 1);
        if (wet && f <= 0.7f) {
          if ((hash2(x / 5, y / 2 + 40) % 9) == 0 || depth < 2) c = avg(c, sky_c);   // sheen and little pools
          else c = mix25(c, sky_c);
        }
        if (f <= 0.7f && (h % 97) == 0) c = col(0x2E2A26, 0);                    // clam holes, stones
      }
      px::put(x, y, c);
    }
    if (rock && x > 2 && x < 24 && !look.snowy && (hash2(x, 91) % 3) == 0 && ft_of(bed_y[x]) > geo.hi * 1.12f)
      px::put(x, bed_y[x] - 1, col(winter ? 0x9A9060 : 0x6E9040, 0));            // grass tufts
  }
  // cross-bracing, pilings, deck
  int wy = yi(geo.hi * 0.50f);
  uint16_t brace = col(0x4E4438, 0);
  for (int i = 0; i < 5; i++) {
    int a = PILES[i] + 2, b = PILES[i + 1] + 2;
    if (bed_y[a] < wy + 3) continue;
    if (i & 1) px::line(a, dy + 4, b, wy, brace);
    else px::line(a, wy, b, dy + 4, brace);
  }
  for (int x = PILES[1]; x < PILES[5] + 4; x++)
    if (bed_y[x] > wy + 2) px::put(x, wy, zone(x, wy, 0x5E5244)), px::put(x, wy + 1, zone(x, wy + 1, 0x4A4034));
  for (int p : PILES) pile(p, 4, dy + 3, 0, false);
  for (int g : GUIDES) pile(g, 3, yi(geo.hi + 5.0f), 1, true);
  // ladder
  uint16_t steel = col(0x5A5E62, 0), rust = col(0x7A4A30, 0);
  for (int y = dy - 3; y <= std::min(SH - 1, (int) bed_y[LADDER_X + 2]); y++) {
    bool low = ft_of(y) < geo.hi * 0.95f;
    px::put(LADDER_X, y, low ? rust : steel), px::put(LADDER_X + 4, y, low ? rust : steel);
    if ((y - dy) % 3 == 0 && y > dy) px::hline(LADDER_X + 1, y, 3, low ? zone(LADDER_X, y, 0x7A4A30) : steel);
  }
  // tide staff on the end piling, a number every few feet
  int sx = PILES[5] + 4, every = geo.ppf >= 3.5f ? 2 : 5;
  int top_ft = (int) floorf(geo.hi + 2.5f), bot_ft = (int) floorf(geo.lo);
  px::rect(sx, yi(top_ft) - 2, 3, yi(bot_ft) - yi(top_ft) + 4, col(0xF0EEE4, 0));
  for (int ft = bot_ft; ft <= top_ft; ft++) {
    int y = yi(ft);
    bool major = ft % every == 0;
    px::hline(sx, y, major ? 3 : 1, col(ft % 5 == 0 ? 0xC03020 : 0x202020, 0));
    if (major && ft >= 0) {
      uint16_t nc = col(0xF0EEE4, 0);
      px::rect(sx + 4, y - 3, ft >= 10 ? 9 : 5, 7, col(0x2A2620, 0));
      tiny_num(sx + 5, y - 2, ft, nc);
    }
  }
  // deck, fascia, bollards
  px::rect(0, dy, 134, 1, look.snowy ? col(0xF2F4F6, 0) : col(0xB8AA92, 0));
  px::rect(0, dy + 1, 134, 2, col(0x7A6C5A, 0));
  px::rect(0, dy + 3, 134, 1, col(0x4A4034, 0));
  for (int x = 4; x < 134; x += 7) px::put(x, dy + 1, col(0x5A5044, 0));
  for (int bx : {92, 114}) px::rect(bx, dy - 3, 2, 3, col(0x2E2E30, 0)), px::rect(bx - 1, dy - 3, 4, 1, col(0x2E2E30, 0));
  // bait shack: weathered shingles, a red door, pot buoys on the wall
  int bx0 = 6, bw = 38, wh = 15, by = dy - wh;
  for (int y = by; y < dy; y++)
    for (int x = bx0; x < bx0 + bw; x++)
      px::put(x, y, col(((y - by) % 3 == 2) ? 0x6E675C : ((hash2(x / 2, y / 3) % 5) == 0 ? 0x8A8376 : 0x979082), 0));
  for (int j = 0; j < 9; j++) {
    int y = by - 9 + j, half = 2 + j * (bw / 2 + 2) / 9;
    px::hline(bx0 + bw / 2 - half, y, half * 2, look.snowy && j < 7 ? col(0xF2F4F6, 0) : col(j == 8 ? 0x2E3034 : 0x4E5258, 0));
  }
  px::rect(bx0 + 26, by + 4, 7, wh - 4, col(0xA23A2C, 0));
  px::rect(bx0 + 25, by + 3, 9, 1, col(0xE6E2D6, 0));
  px::put(bx0 + 31, by + 9, col(0x202020, 0));
  px::rect(bx0 + 5, by + 4, 9, 7, col(0xE6E2D6, 0));
  px::rect(bx0 + 6, by + 5, 7, 5, look.night ? lamp(0xFFC866) : col(0x2A3A48, 0));
  px::vline(bx0 + 9, by + 5, 5, col(0xE6E2D6, 0));
  static const uint32_t BUOY[4] = {0xE8542E, 0xF2C230, 0x3E9A5E, 0x3A78C0};
  for (int i = 0; i < 4; i++) {
    int x = bx0 + 16 + i * 3;
    px::vline(x, by + 3, 2, col(0xD8D4C8, 0));
    px::rect(x, by + 5, 2, 4, col(BUOY[(i + kind) % 4], 0));
    px::put(x, by + 6, col(0xF0EEE4, 0));
  }
  px::vline(bx0 + bw - 6, by - 12, 8, col(0x3A3A3C, 0));          // stovepipe
  // traps stacked on the deck, a hoist over the water, a lamp
  for (int k = 0; k < 5; k++) {
    int x = 50 + (k % 2) * 9 + (k >= 4 ? 4 : 0) + (k >= 2 && k < 4 ? 1 : 0), y = dy - 5 - (k / 2) * 5;
    uint32_t tc = (k % 3) ? 0xC8A836 : 0x4E8E5A;
    px::rect(x, y, 8, 5, col(0x2E2A24, 0));
    for (int i = 0; i < 8; i++) px::put(x + i, y, col(tc, 0)), px::put(x + i, y + 4, col(tc, 0));
    for (int i = 0; i < 8; i += 2) px::vline(x + i, y, 5, col(tc, 0));
  }
  uint16_t iron = col(0x3C4046, 0);
  px::vline(96, dy - 16, 16, iron), px::vline(97, dy - 16, 16, iron);
  px::line(97, dy - 16, 108, dy - 20, iron), px::line(97, dy - 9, 108, dy - 20, iron);
  px::vline(108, dy - 20, 5, col(0x8A8C8E, 0));
  px::vline(122, dy - 20, 20, iron);
  px::hline(118, dy - 20, 5, iron);
  px::rect(117, dy - 19, 3, 2, look.night ? lamp(0xFFE2A0) : col(0xD8D4C0, 0));
  // which columns of each row are used
  for (int y = 0; y < SH; y++) {
    int a = W, b = 0;
    const uint16_t *row = stat + y * W;
    for (int x = 0; x < W; x++)
      if (row[x] != KEY) {
        if (x < a) a = x;
        b = x + 1;
      }
    row_x0[y] = a, row_x1[y] = b;
  }
  px::buf = save;
  stat_dirty = false;
  stat_yw = geo.yw;
}

// ---- the water --------------------------------------------------------------------------------------------------
struct Water {
  int thr_hi = 200, thr_lo = 200, wob = 0, r1 = 40, r2 = 80;
  uint32_t ph = 0;
};
inline Water wat;
inline uint8_t KX1[SH], KX2[SH];
inline uint8_t PH1[SH], PH2[SH];

inline void water_setup() {
  float rough = look.rough;
  wat.thr_hi = (int) lerp(236, 92, powf(rough, 0.6f));
  wat.thr_lo = (int) lerp(244, 110, powf(rough, 0.6f));
  wat.wob = (int) (rough * 40);
  wat.r1 = (int) lerp(60, 8, rough), wat.r2 = (int) lerp(105, 26, rough);
  // px/s near the camera. Kept slow: the surface should read as water sliding by, not as flicker.
  float drift = look.cur * 9 + sinf((look.wdir - HEAD - 90) * DEG) * look.wind * 0.25f;
  for (int y = HZ; y < SH; y++) {
    float d = (y - HZ) / (float) (SH - HZ);
    KX1[y] = (uint8_t) lerp(120, 17, powf(d, 0.55f));
    KX2[y] = (uint8_t) lerp(71, 7, powf(d, 0.55f));
    float sp = drift * (0.15f + 0.85f * d);
    PH1[y] = (uint8_t) ((int) (hash2(y, 11) & 255) - (int) (t_s * sp * KX1[y] / 8) + (int) (t_s * 3));
    PH2[y] = (uint8_t) ((int) (hash2(y, 12) & 255) - (int) (t_s * sp * KX2[y] * 0.7f / 8) - (int) (t_s * 2));
  }
  float a = look.amp;
  for (int x = 0; x < W; x++) {
    float w = SINT[(uint8_t) (x * 7 + (int) (t_s * 26))] * 0.6f + SINT[(uint8_t) (x * 17 - (int) (t_s * 38))] * 0.4f;
    ywx[x] = (int16_t) (geo.yw + (int) lroundf(w * a / 127.0f));
  }
}
inline uint16_t water_shade(int x, int y) {
  int s = SINT[(uint8_t) (x * KX1[y] / 8 + PH1[y])] + SINT[(uint8_t) (x * KX2[y] / 8 + PH2[y])];
  if (glint_x > -900) {
    int dx = abs(x - glint_x), wdt = 5 + (y - HZ) / 5;
    if (dx < wdt && s > wat.thr_hi - 150 + dx * 150 / wdt - ((int) (hash2(x, y + (int) (t_s * 2.5f)) & 63))) return wgl[y];
  }
  if (s > wat.thr_hi) return whi[y];
  if (s < -wat.thr_lo) return wlo[y];
  return wrow[y];
}
// Far water, between the horizon and the waterline.
inline void water_far() {
  int y1 = std::min(SH, geo.yw + 9);
  for (int y = HZ + 1; y < y1; y++) {
    uint16_t *row = px::buf + y * W;
    for (int x = 0; x < W; x++) row[x] = water_shade(x, y);
  }
}
// Near water: covers everything below the waterline, mirrors what stands above it.
inline void water_near() {
  int y0 = std::max(HZ + 1, geo.yw - 5);
  for (int y = y0; y < SH; y++) {
    uint16_t *row = px::buf + y * W;
    int wob = (SINT[(uint8_t) (y * 23 + (int) (t_s * 30))] * wat.wob) >> 9;
    for (int x = 0; x < W; x++) {
      int d = y - ywx[x];
      if (d <= 0) continue;
      uint16_t c = water_shade(x, y);
      if (d < wat.r2) {
        int my = ywx[x] - d, mx = x + ((wob * (d + 6)) >> 5);
        if (my >= 0 && mx >= 0 && mx < W) {
          uint16_t src = px::buf[my * W + mx];
          c = d < wat.r1 ? avg(c, src) : mix25(c, src);
        }
      }
      if (d <= 2) c = avg(c, row[x]);          // the shallows show what's under them
      else if (d <= 5) c = mix25(c, row[x]);
      row[x] = c;
    }
  }
}

// ---- things that move ---------------------------------------------------------------------------------------------
inline int bob(int x) { return ywx[std::max(0, std::min(W - 1, x))] - geo.yw; }
inline bool daylight() { return look.sun_el > -3; }
// A rope from (x0,y0) to (x1,y1) of the given length: hangs slack when the ends are close.
inline void rope(int x0, int y0, int x1, int y1, float len, uint16_t c) {
  float d = hypotf((float) (x1 - x0), (float) (y1 - y0));
  float sag = d < len ? sqrtf(len * len - d * d) * 0.42f : 0;
  int px0 = x0, py0 = y0;
  for (int i = 1; i <= 10; i++) {
    float t = i / 10.0f;
    int x = (int) lroundf(lerp(x0, x1, t)), y = (int) lroundf(lerp(y0, y1, t) + sag * 4 * t * (1 - t));
    px::line(px0, py0, x, y, c);
    px0 = x, py0 = y;
  }
}

inline void draw_lobster_boat() {
  Station *s = selected();
  char kind = s ? s->kind : 'P';
  int shift = (int) lroundf(look.cur * 2);
  int x0 = BOAT_X + shift, wl = geo.yw + (bob(x0 + 8) + bob(x0 + 28)) / 2;
  uint32_t stripe = kind == 'B' ? 0x2E8A5A : kind == 'E' ? 0xB03A30 : kind == 'S' ? 0x26426E : kind == 'F' ? 0xD08A2A : 0x2E6FA8;
  uint16_t hull = col(0xECEAE0), shade = col(0xC4C2B8), bottom = col(0x7A2A26), house = col(0xE2E0D6), dark = col(0x26303A);
  uint16_t line_c = col(0xC8BEA0);
  // lines up to the bollards: made fast for the lowest water, so they hang slack near high
  float low_y = yf(geo.lo) - 4;
  rope(92, geo.deck_y - 2, x0 + 2, wl - 5, hypotf(x0 + 2 - 92.0f, low_y - geo.deck_y) + 1, line_c);
  rope(114, geo.deck_y - 2, x0 + BOAT_L - 3, wl - 8, hypotf(x0 + BOAT_L - 3 - 114.0f, low_y - 3 - geo.deck_y) + 1, line_c);
  for (int i = 0; i < BOAT_L; i++) {
    float t = i / (float) (BOAT_L - 1);
    int free = 4 + (int) lroundf(4.2f * t * t * t + 0.4f);           // sheer rises to the bow
    int bot = i < 2 ? 0 : (t > 0.9f ? (int) ((1 - t) * 20) : 2);
    for (int j = -free; j <= bot; j++) {
      if (t > 0.93f && j > -free + (1 - t) * 60) continue;           // the stem rakes forward
      uint16_t c = j == -free ? hull : (j == -free + 1 || j == -free + 2) ? col(stripe) : j >= 1 ? bottom : (j == 0 ? shade : hull);
      px::put(x0 + i, wl + j, c);
    }
  }
  // wheelhouse forward, open cockpit aft
  int hx = x0 + 19, hy = wl - 15;
  px::rect(hx, hy + 1, 10, 9, house);
  px::rect(hx - 2, hy, 14, 1, col(0x5A6068));
  px::rect(hx + 1, hy + 2, 3, 3, look.night ? lamp(0xFFD890) : dark), px::rect(hx + 5, hy + 2, 4, 3, look.night ? lamp(0xFFD890) : dark);
  px::line(hx + 10, hy + 1, hx + 12, hy + 6, house);
  px::vline(hx + 3, hy - 7, 7, col(0x6A6E72));                       // antenna and stack
  px::vline(hx - 3, hy + 2, 6, col(0x3A3C40));
  px::put(hx + 3, hy - 8, look.night ? lamp(0xFFFFFF) : col(0xD0D0D0));
  // traps and a tote on the stern
  for (int k = 0; k < 3; k++) {
    int tx = x0 + 3 + (k % 2) * 7 + (k == 2 ? 3 : 0), ty = wl - 9 - (k / 2) * 4;
    px::rect(tx, ty, 6, 4, col(0x2E2A24));
    for (int i = 0; i < 6; i += 2) px::vline(tx + i, ty, 4, col(0xC8A836));
    px::hline(tx, ty, 6, col(0xC8A836));
  }
  px::rect(x0 + 13, wl - 7, 4, 3, col(0x3A78C0));
}

inline void draw_skiff() {
  int cx = SKIFF_X + 7, by = bed_y[cx];
  bool aground = by <= geo.yw + 1;
  int shift = aground ? 0 : (int) lroundf(look.cur * 2);
  int x0 = SKIFF_X + shift, wl = aground ? by : geo.yw + bob(cx);
  uint16_t hull = col(0x4E8E7A), rail = col(0xE6E2D2), inside = col(0x6A5A46);
  int ringx = PILES[2] + 1, ringy = yi(geo.hi + 1.2f);
  rope(ringx, ringy, x0 + 13, wl - 3, hypotf(ringx - (SKIFF_X + 13.0f), bed_y[cx] - 3.0f - ringy) * 0.93f + 2, col(0xC8BEA0));
  for (int i = 0; i < 14; i++) {
    int tilt = aground ? (i * (bed_y[std::min(W - 1, x0 + 13)] - bed_y[x0])) / 13 + (by - bed_y[x0]) * 0 : 0;
    if (aground) tilt = (i - 7) * (bed_y[std::min(W - 1, x0 + 13)] - bed_y[x0]) / 13;
    int top = wl - 3 + tilt - (i > 11 ? 1 : 0);
    px::put(x0 + i, top, rail);
    px::put(x0 + i, top + 1, hull);
    if (i > 0 && i < 13) px::put(x0 + i, top + 2, hull);
    if (i > 1 && i < 12 && aground) px::put(x0 + i, top + 3, col(0x3A6A5C));
  }
  px::rect(x0 + 5, wl - 4, 2, 1, inside);
  px::rect(x0 - 1, wl - 5 + (aground ? -(bed_y[std::min(W - 1, x0 + 13)] - bed_y[x0]) / 2 : 0), 2, 4, col(0x2A2C30));   // outboard
}

inline void draw_float() {
  int top = geo.yw - 4 + (bob(FLOAT_X0 + 10) + bob(FLOAT_X1 - 10)) / 2;
  // gangway from the wharf: steeper as the float drops
  int gx0 = 133, gy0 = geo.deck_y, gx1 = FLOAT_X0 + 8, gy1 = top - 1;
  uint16_t al = col(0xB4B8BC, 0), al_d = col(0x7C8086, 0);
  px::line(gx0, gy0, gx1, gy1, al), px::line(gx0, gy0 + 1, gx1, gy1 + 1, al_d);
  px::line(gx0, gy0 - 5, gx1, gy1 - 5, al);
  for (int k = 0; k <= 4; k++) {
    int x = gx0 + (gx1 - gx0) * k / 4, y = gy0 + (gy1 - gy0) * k / 4;
    px::vline(x, y - 5, 5, al_d);
  }
  px::rect(FLOAT_X0, top, FLOAT_X1 - FLOAT_X0, 2, look.snowy ? col(0xE8ECEE, 1) : col(0xA89A82, 1));
  px::rect(FLOAT_X0, top + 2, FLOAT_X1 - FLOAT_X0, 1, col(0x6A5E4E, 1));
  px::rect(FLOAT_X0 + 1, top + 3, FLOAT_X1 - FLOAT_X0 - 2, 3, col(0x26282C, 1));
  for (int g : GUIDES) px::rect(g - 1, top - 1, 5, 1, col(0x3A3C40, 1)), px::rect(g - 1, top + 1, 5, 1, col(0x3A3C40, 1));
  // bait barrel, crates, a coil of line
  px::rect(FLOAT_X0 + 18, top - 5, 4, 5, col(0x3A78C0, 1)), px::hline(FLOAT_X0 + 18, top - 3, 4, col(0x2A5890, 1));
  px::rect(FLOAT_X0 + 24, top - 3, 5, 3, col(0xC8A836, 1)), px::rect(FLOAT_X0 + 25, top - 6, 5, 3, col(0x4E8E5A, 1));
  px::rect(FLOAT_X1 - 9, top - 2, 4, 2, col(0xD8CCA8, 1));
  for (int cx : {FLOAT_X0 + 3, FLOAT_X1 - 3}) px::hline(cx - 1, top - 1, 3, col(0x2E2E30, 1));
}

inline void person(int x, int y, uint32_t coat, uint32_t legs, bool bent, bool flip) {  // feet at (x, y)
  uint16_t skin = col(0xE0B090), boots = col(0x2A2A2C);
  int d = flip ? -1 : 1;
  px::put(x, y, boots), px::put(x + d * 2, y, boots);
  px::vline(x, y - 3, 3, col(legs)), px::vline(x + d * 2, y - 3, 3, col(legs));
  if (bent) {
    px::rect(std::min(x, x + d * 4), y - 5, 5, 2, col(coat));
    px::put(x + d * 5, y - 4, skin), px::put(x + d * 5, y - 5, col(0x8A2A2A));
    px::line(x + d * 4, y - 3, x + d * 5, y, col(0x4A4034));       // clam hoe
  } else {
    px::rect(std::min(x, x + d * 2), y - 7, 3, 4, col(coat));
    px::put(x + d, y - 8, skin), px::put(x + d, y - 9, col(0x8A2A2A));
  }
}
inline void gull(int x, int y, float flap, int cls) {
  uint16_t w = col(0xF0F2F2, cls), g = col(0x9AA4AC, cls);
  int d = flap > 0.3f ? -1 : (flap < -0.3f ? 1 : 0);
  px::put(x, y, w);
  px::put(x - 1, y + d, w), px::put(x + 1, y + d, w);
  px::put(x - 2, y + 2 * d, g), px::put(x + 2, y + 2 * d, g);
}
inline void standing_gull(int x, int y, bool flip, int cls = 0) {  // feet at (x, y)
  int d = flip ? -1 : 1;
  px::put(x, y, col(0xE0A030, cls));
  px::hline(std::min(x - d, x + d * 2), y - 2, 4, col(0x9AA4AC, cls));
  px::hline(std::min(x, x + d * 2), y - 1, 3, col(0xF0F2F2, cls));
  px::put(x + d * 2, y - 3, col(0xF0F2F2, cls)), px::put(x + d * 3, y - 3, col(0xE8B020, cls));
}

struct Bird {
  float x, y, vx, vy, ph;
};
inline Bird birds[3];
struct Fleck {
  float x;
  int16_t dy;
  uint8_t kind, w;
};
inline Fleck flecks[22];
struct Drop {
  float x, y, v, ph;
};
inline Drop drops[110];
struct Spray {
  float x, y, vx, vy, life;
};
inline Spray spray[60];
inline float ferry_x = -60, seal_t = 0, smoke_t = 0;

inline void spawn_spray(float x, float y, float vx, float vy, float life) {
  for (auto &s : spray)
    if (s.life <= 0) {
      s = {x, y, vx, vy, life};
      return;
    }
}

// Before the wharf goes on: things out on the far water.
inline void draw_far(float dt) {
  Station *s = selected();
  char kind = s ? s->kind : 'P';
  int hour = clock_ok ? clock_h : 12;
  bool running = hour >= 6 && hour < 23 && look.vis_m > 600;
  if (kind == 'P' || kind == 'S') {      // the island ferry crosses every few minutes
    float period = 170;
    float ph = fmodf(t_s, period);
    ferry_x = running && ph < 110 ? -40 + ph * 2.9f : -99;
    if (ferry_x > -40) {
      int x = (int) ferry_x, y = HZ + 5;
      bool dir = ((int) (t_s / period) & 1) != 0;
      if (dir) x = W - x - 30;
      uint16_t hull = col(0x23303C, 2), wht = col(0xF0EEE6, 2), yel = col(0xE8B830, 2);
      px::rect(x, y - 3, 30, 3, hull);
      px::rect(x + 3, y - 6, 23, 3, wht);
      px::rect(x + 7, y - 9, 13, 3, wht);
      px::rect(x + 12, y - 12, 4, 3, yel), px::hline(x + 12, y - 12, 4, col(0x202020, 2));
      for (int i = 0; i < 10; i++) px::put(x + 5 + i * 2, y - 5, look.night ? lamp(0xFFD890, 2) : col(0x3A4A5A, 2));
      for (int i = 0; i < 5; i++) px::put(x + 8 + i * 2, y - 8, look.night ? lamp(0xFFD890, 2) : col(0x3A4A5A, 2));
      for (int i = 0; i < 9; i++)
        if ((hash2(i, frame_no / 3) & 1)) px::put(dir ? x + 30 + i : x - 1 - i, y, col(0xE8F0F0, 2));
    }
  }
  if (look.night) {                      // lights that flash: the breakwater light, the head light, a channel buoy
    int period_ms = kind == 'E' ? 5000 : 4000;
    bool on = ((uint32_t) (t_s * 1000) % period_ms) < 900;
    if (kind == 'P' && on) px::put(213, HZ - 8, lamp(0x70FF90, 3)), glow(213, HZ - 8, 4, 30, 90, 40);
    if (kind == 'E' && on) px::put(9, HZ - 15, lamp(0xFF5040, 3)), glow(9, HZ - 15, 4, 90, 30, 20);
    if (((uint32_t) (t_s * 1000) % 2500) < 500) px::put(176, HZ + 3, lamp(0xFF4030, 2));
  }
  px::rect(176, HZ + 2, 1, 2, col(0xB03020, 2));   // the channel buoy
}

inline void draw_wildlife(float dt) {
  Station *s = selected();
  int yw = geo.yw;
  bool day = daylight(), fair = look.pint < 0.5f && look.wind < 13 && look.vis_m > 300;
  bool warm_season = look.month >= 4 && look.month <= 10;
  // clammers on the flats at low water
  if (day && fair && geo.level < geo.hi * 0.30f) {
    static const int CX[2] = {42, 76};
    for (int k = 0; k < 2; k++) {
      int x = CX[k];
      if (bed_y[x] > yw - 4) continue;
      bool bent = fmodf(t_s + k * 2.3f, 5.0f) < 3.6f;
      bool dig = bent && fmodf(t_s * 1.6f + k, 1.0f) < 0.5f;
      person(x, bed_y[x] - 1 - (dig ? 0 : 0), k ? 0x3A5A8A : 0xC83A2E, k ? 0xD8A020 : 0x4A5A3A, bent, k == 1);
      int hx = x + (k ? 7 : -8);
      px::rect(hx, bed_y[hx] - 4, 4, 4, col(0xA8905A)), px::hline(hx, bed_y[hx] - 5, 4, col(0x6A5A3A));   // the hod
    }
  }
  // gulls on the mud, a heron at the edge of the water
  int edge = -1;
  for (int x = 28; x < 96; x++)
    if (bed_y[x] <= yw && bed_y[x + 1] > yw) edge = x;
  if (edge > 0 && fair) {
    for (int k = 0; k < 3; k++) {
      int x = edge - 9 - k * 13 - (int) (hash2(k, 3) % 5);
      if (x < 28 || bed_y[x] > yw - 2) continue;
      int hop = ((int) (t_s * 0.7f + k * 1.3f) % 7) == 0 ? 1 : 0;
      standing_gull(x + hop, bed_y[x] - 1, k & 1);
    }
    if (warm_season && day && edge > 34) {
      int x = edge - 2, y = yw;
      bool strike = fmodf(t_s, 23.0f) > 22.2f;
      uint16_t grey = col(0x7C8CA0), dark = col(0x3A4656), bill = col(0xE0B040);
      px::vline(x, y - 5, 6, dark), px::vline(x + 2, y - 5, 6, dark);
      px::rect(x - 2, y - 9, 6, 4, grey), px::hline(x - 3, y - 8, 2, dark);
      if (strike) px::line(x + 3, y - 8, x + 6, y - 3, grey), px::put(x + 7, y - 2, bill);
      else px::vline(x + 3, y - 13, 5, grey), px::put(x + 4, y - 14, grey), px::put(x + 3, y - 14, dark), px::hline(x + 5, y - 13, 2, bill);
    }
  }
  // the half-tide rock: a seal hauled out when it shows, a cormorant drying its wings
  int rock_top = bed_y[228];
  bool out = rock_top < yw - 4 && look.wind < 12;
  seal_t += dt;
  if (out) {
    int x = 222, y = rock_top;
    uint16_t sc = col(0x6E6A64, 1), sd = col(0x4A4844, 1), sl = col(0x9A948A, 1);
    bool up = fmodf(t_s, 17.0f) < 5;
    px::hline(x, y - 1, 11, sd), px::hline(x + 1, y - 2, 10, sc), px::hline(x + 2, y - 3, 7, sc);
    px::hline(x + 3, y - 2, 4, sl);
    px::put(x - 1, y - 2, sd), px::put(x - 2, y - 3, sd);                               // flippers up
    if (up) px::rect(x + 9, y - 5, 3, 3, sc), px::put(x + 11, y - 4, sd);
    else px::rect(x + 10, y - 3, 3, 2, sc);
  }
  if (warm_season && rock_top < yw - 2 && fair) {
    int x = 233, y = bed_y[233];
    uint16_t bk = col(0x1E2226, 1);
    px::vline(x, y - 6, 6, bk), px::put(x + 1, y - 7, bk), px::put(x + 2, y - 7, col(0xC89A30, 1));
    if (fmodf(t_s, 40.0f) < 26) px::line(x - 1, y - 5, x - 3, y - 2, bk), px::line(x + 1, y - 5, x + 3, y - 2, bk);
  }
  // a gull on a guide pile, others in the air
  int cap_y = yi(geo.hi + 5.0f) - 2;
  if (look.wind < 15) standing_gull(GUIDES[1] + 1, cap_y - 1, false, 1);
  int nb = fair ? (day ? 3 : 0) : 1;
  for (int i = 0; i < nb; i++) {
    Bird &b = birds[i];
    if (b.vx == 0) b = {px::frange(0, W), px::frange(12, 70), px::frange(9, 17) * (i & 1 ? 1 : -1), 0, px::frange(0, 6)};
    b.ph += dt * (5 + look.wind * 0.2f);
    b.x += (b.vx + sinf((look.wdir - HEAD + 90) * DEG) * look.wind * 0.7f) * dt;
    b.y += sinf(b.ph * 0.23f + i) * 4 * dt;
    if (b.x < -8) b.x = W + 6, b.y = px::frange(10, 70);
    if (b.x > W + 8) b.x = -6, b.y = px::frange(10, 70);
    gull((int) b.x, (int) b.y, sinf(b.ph), 1);
  }
}

// After the water: what rides on it or shows through it.
inline void draw_on_water(float dt) {
  int yw = geo.yw;
  float cur = look.cur;
  // eelgrass: lies on the mud when it's dry, streams with the current when covered
  uint16_t eg = col(0x2E5A2E), eg2 = col(0x3E7038);
  for (int k = 0; k < 26; k++) {
    int x = 30 + k * 3 + (int) (hash2(k, 21) % 3), by = bed_y[x], depth = by - ywx[x];
    if (x >= 46 && x <= 55) continue;
    int len = 5 + (int) (hash2(k, 22) % 6);
    if (depth <= 0) {
      px::line(x, by, x + 3, by, (k & 1) ? eg : eg2);
    } else if (depth < len + 9) {
      float lean = cur * (2 + depth * 0.5f) + sinf(t_s * 1.3f + k) * (0.6f + 0.6f * (1 - fabsf(cur)));
      int ty = std::max(ywx[x] + 1, by - len);
      px::line(x, std::min(by, ty + 7), x + (int) lroundf(lean), ty, (k & 1) ? eg : eg2);
      if (ty == ywx[x] + 1) px::hline(x + (int) lroundf(lean) + (cur > 0 ? 0 : -2), ty, 3, eg2);
    }
  }
  // the current: a wake behind every pile, foam and weed drifting by
  float speed = fabsf(cur);
  if (speed > 0.12f) {
    int dir = cur > 0 ? 1 : -1;
    uint16_t wk = whi[std::min(SH - 1, yw + 2)];
    auto wake = [&](int x, int w) {
      if (bed_y[x] <= yw + 1) return;
      int len = 3 + (int) (speed * 11);
      int ax = dir > 0 ? x + w : x - 1;
      for (int i = 0; i < len; i++) {
        int spread = 1 + i / 4;
        if ((hash2(i + x, (int) (t_s * 2.5f)) % 4) != 0) px::put(ax + dir * i, ywx[x] + 1 + spread, wk);
        if (i < len * 2 / 3 && (hash2(i + x, (int) (t_s * 2) + 5) % 3) != 0) px::put(ax + dir * i, ywx[x] + 1, wk);
      }
      px::put(dir > 0 ? x - 1 : x + w, ywx[x], wk);
    };
    for (int p : PILES) wake(p, 4);
    for (int g : GUIDES) wake(g, 3);
    wake(PILES[5] + 4, 3);
  }
  for (int i = 0; i < 22; i++) {
    Fleck &f = flecks[i];
    bool ice_cake = i < (int) (look.ice * 16);
    if (f.w == 0) f = {px::frange(0, W), (int16_t) px::irange(3, 60), (uint8_t) (px::rnd() % 3), (uint8_t) px::irange(1, 3)};
    float depth_k = 0.35f + 0.65f * clampf(f.dy / 50.0f, 0, 1);
    f.x += cur * 9 * depth_k * dt + sinf((look.wdir - HEAD - 90) * DEG) * look.wind * 0.1f * dt;
    if (f.x < -14) f.x = W + 12;
    if (f.x > W + 14) f.x = -12;
    int x = (int) f.x, y = yw + f.dy + bob(x);
    if (y >= SH - 1 || y <= ywx[std::max(0, std::min(W - 1, x))]) continue;
    if (ice_cake) {
      int w = 5 + f.w * 3 + f.dy / 8;
      px::hline(x, y, w, col(0xF4F8FA)), px::hline(x + 1, y - 1, w - 2, col(0xF4F8FA)), px::hline(x + 1, y + 1, w - 2, col(0xA8C4D0));
    } else if (speed > 0.1f || look.rough > 0.4f) {
      if (f.kind == 0) px::hline(x, y, f.w + 1, col(0x6A5A22));
      else px::hline(x, y, f.w, whi[y]);
    }
  }
  if (look.ice > 0.15f)   // cakes left on the flats by the ebb
    for (int k = 0; k < 5; k++) {
      int x = 34 + k * 11;
      if (bed_y[x] < yw - 1) px::hline(x, bed_y[x] - 1, 6, col(0xF4F8FA)), px::hline(x + 1, bed_y[x] - 2, 4, col(0xDCE8EE));
    }
  // a seal looking around when the rock is under
  bool out = bed_y[228] < yw - 4;
  if (!out && look.rough < 0.8f) {
    float ph = fmodf(seal_t, 26.0f);
    int x = 212 - (int) (seal_t / 26) % 3 * 14, y = yw + 13 + bob(x);
    if (ph < 9 && y < SH - 3) {
      int up = ph < 0.6f ? 1 : (ph > 8.4f ? 1 : 0);
      uint16_t sc = col(0x4E4C4A), sl = col(0x86827A);
      px::rect(x, y - 3 + up, 4, 4 - up, sc), px::put(x + 3, y - 2 + up, sl), px::put(x + 4, y - 1 + up, sc);
      px::put(x + 1, y - 2 + up, col(0x101010));
      px::hline(x - 2, y + 1, 9, whi[y]);
    } else if (ph < 10.5f && y < SH - 3) {
      int r = (int) ((ph - 9) * 6) + 2;
      px::hline(x + 2 - r, y + 1, 2, whi[y]), px::hline(x + 2 + r - 1, y + 1, 2, whi[y]);
    }
  }
  // surge: spray along the wharf when the sea is at the deck
  float gap = geo.deck_ft - geo.level;
  if (gap < 2.6f) {
    float rate = (2.6f - gap) * 16 * dt * (0.6f + 0.6f * sinf(t_s * 1.9f) * sinf(t_s * 0.7f));
    while (rate > 0) {
      if (px::frand() < rate) {
        int x = px::irange(0, 5) == 0 ? 134 : px::irange(48, 134);
        spawn_spray(x, std::min(geo.yw, geo.deck_y + 3), px::frange(-9, 9), -px::frange(10, 26), px::frange(0.5f, 1.1f));
      }
      rate -= 1;
    }
    if (gap < 1.2f)
      for (int x = 44; x < 134; x++)
        if ((hash2(x / 3, (int) (t_s * 5)) % 3) == 0) px::put(x, geo.deck_y - 1, whi[SH - 1]), px::put(x, geo.deck_y, avg(whi[SH - 1], px::get(x, geo.deck_y)));
  }
  if (look.amp > 2.2f) {   // a sea running: it breaks on the piles
    float rate = (look.amp - 2.2f) * 5 * dt;
    if (px::frand() < rate) {
      int p = PILES[px::irange(2, 5)];
      if (bed_y[p] > yw + 2) spawn_spray(p + px::irange(0, 3), yw, px::frange(-6, 6), -px::frange(8, 16), px::frange(0.4f, 0.8f));
    }
  }
}

inline void weather(float dt) {
  float lat = sinf((look.wdir - HEAD - 90) * DEG) * look.wind;  // drift to screen right, m/s
  float L = std::max(look.light, 0.2f);
  int n = (int) (look.pint * 105);
  if (look.precip == 1) {
    uint16_t c = rgbi(lerp(look.hr, 215, 0.5f) * L + 22, lerp(look.hg, 220, 0.5f) * L + 22, lerp(look.hb, 230, 0.5f) * L + 26);
    for (int i = 0; i < n; i++) {
      Drop &d = drops[i];
      if (d.v == 0) d = {px::frange(0, W), px::frange(0, SH), px::frange(150, 210), 0};
      d.y += d.v * dt;
      d.x += lat * 6 * dt;
      if (d.y > SH || d.x < -12 || d.x > W + 12) d = {px::frange(-30, W + 30), px::frange(-30, 0), px::frange(150, 210), 0};
      float sl = lat * 6 / d.v;
      int y1 = std::min(SH - 1, (int) d.y);
      px::line((int) d.x, y1, (int) (d.x - sl * 4), y1 - 4, c);
    }
  } else if (look.precip == 2) {
    uint16_t c = rgbi(238 * L + 14, 240 * L + 14, 244 * L + 16);
    for (int i = 0; i < n; i++) {
      Drop &d = drops[i];
      if (d.v == 0) d = {px::frange(0, W), px::frange(0, SH), px::frange(14, 30), px::frange(0, 6)};
      d.y += d.v * dt;
      d.ph += dt * 2;
      d.x += (lat * 5 + sinf(d.ph) * 5) * dt;
      if (d.y > SH || d.x < -12 || d.x > W + 12) d = {px::frange(-30, W + 30), px::frange(-12, 0), px::frange(14, 30), px::frange(0, 6)};
      if (d.y < SH) px::put((int) d.x, (int) d.y, c);
      if (i % 4 == 0 && d.y < SH - 1) px::put((int) d.x + 1, (int) d.y, c);
    }
  } else {
    for (auto &d : drops) d.v = 0;
  }
  uint16_t sc = rgbi(232 * L + 16, 238 * L + 16, 240 * L + 18);
  for (auto &s : spray) {
    if (s.life <= 0) continue;
    s.life -= dt;
    s.vy += 46 * dt;
    s.vx += (lat * 4 - s.vx) * dt;
    s.x += s.vx * dt, s.y += s.vy * dt;
    if (s.y < SH) px::put((int) s.x, (int) s.y, sc);
    if (s.life > 0.4f && s.y < SH - 1) px::put((int) s.x, (int) s.y + 1, sc);
  }
  // wood smoke from the shack on a cold day
  Station *s = selected();
  if (s && nz(s->atmp, 10) < 6) {
    int sx = 6 + 38 - 6, sy = geo.deck_y - 15 - 13;
    for (int i = 0; i < 9; i++) {
      float a = fmodf(t_s * 0.5f + i / 9.0f, 1.0f);
      int x = sx + (int) (a * (lat * 3 + sinf(t_s + i) * 2)), y = sy - (int) (a * 16 / (1 + fabsf(lat) * 0.15f));
      if (y > 0 && x >= 0 && x < W && a < 0.9f) px::buf[y * W + x] = mix25(px::buf[y * W + x], rgbi(200 * L, 200 * L, 205 * L));
    }
  }
  // flag on the shack: which way and how hard it blows
  int fx = 10, fy = geo.deck_y - 15 - 16;
  px::vline(fx, fy, 12, col(0xD8D8D8));
  float to = sinf((look.wdir - HEAD - 90) * DEG);
  int dir = to >= 0 ? 1 : -1, len = look.wind < 1 ? 2 : 7;
  for (int i = 1; i <= len; i++) {
    int droop = look.wind < 3 ? i : (int) lroundf(sinf(t_s * (4 + look.wind * 0.5f) - i * 0.9f) * 1.2f);
    px::vline(fx + dir * i, fy + droop, 4, col(i < 4 ? 0x2E4E9A : 0xC83A30));
  }
  // lightning
  uint32_t now = (uint32_t) (t_s * 1000);
  if (look.thunder) {
    if (next_flash == 0 || now > next_flash + 120000) next_flash = now + px::irange(8000, 40000);
    if (now >= next_flash) flash_until = now + 160, next_flash = now + px::irange(12000, 60000);
    if (now < flash_until)
      for (int i = 0; i < W * HZ; i++) {
        int r, g, b;
        px::unpack(px::buf[i], r, g, b);
        px::buf[i] = rgbi(r + 70, g + 70, b + 90);
      }
  }
}

// ---- the strip -------------------------------------------------------------------------------------------------
inline const char *compass(float deg) {
  static const char *N[16] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
  return N[(int) floorf(fmodf(deg + 371.25f, 360.0f) / 22.5f) & 15];
}
inline void clock_str(char *b, size_t n, float minutes) {
  int m = ((int) lroundf(minutes) % 1440 + 1440) % 1440, h = m / 60;
  snprintf(b, n, "%d:%02d%c", h % 12 == 0 ? 12 : h % 12, m % 60, h < 12 ? 'A' : 'P');
}
inline const char *stage(Station *s) {
  float full = nz(s->mean_range, 3) * 0.25f, r = nz(s->rate, 0);
  if (fabsf(r) < full * 0.12f) return "SLACK";
  return r > 0 ? "FLOOD" : "EBB";
}
inline uint16_t stage_colour(Station *s) {
  const char *st = stage(s);
  return st[0] == 'S' ? px::hex(0xC8D2DC) : st[0] == 'F' ? px::hex(0x7CC4FF) : px::hex(0xFFD15A);
}
// One line, cut to fit between x and x_max.
inline void fit(int x, int y, const char *s, uint16_t c, int x_max = W - 3) {
  char b[48];
  int n = std::max(0, std::min((int) sizeof b - 1, (x_max - x + 1) / 6));
  snprintf(b, n + 1, "%s", s);
  px::text(x, y, b, c);
}
inline void tri_arrow(int x, int y, bool up, uint16_t c) {
  for (int r = 0; r < 3; r++) {
    int w = up ? r : 2 - r;
    px::rect(x + 2 - w, y + r * 2, 1 + 2 * w, 2, c);
  }
}
inline void draw_strip(Station *s) {
  px::rect(0, SH, W, H - SH, px::hex(0x0A141E));
  px::hline(0, SH, W, px::hex(0x22364A));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C);
  char b[64], t1[12];
  int y = SH + 4;
  if (clock_ok) {
    snprintf(b, sizeof b, "%d:%02d", clock_h % 12 == 0 ? 12 : clock_h % 12, clock_m);
    px::text(W - 3 - px::text_width(b), y, b, dim);
  }
  if (!s) {
    px::text(3, y, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  px::text(3, y, s->name.c_str(), white);
  int nx = 3 + px::text_width(s->name.c_str()) + 8;
  px::text(nx, y, stage(s), stage_colour(s));
  y += 10;
  // height now, against the prediction
  float level = geo.level, surge = geo.surge;
  snprintf(b, sizeof b, "%.1f FT", level);
  px::text(3, y, b, white);
  int x = 3 + px::text_width(b) + 8;
  if (!std::isnan(s->obs) && !std::isnan(s->pred)) {
    snprintf(b, sizeof b, "PREDICTED %.1f", geo.pred);
    px::text(x, y, b, dim);
    snprintf(b, sizeof b, "%+.1f", surge);
    uint16_t sc = fabsf(surge) < 0.5f ? faint : surge > 2 ? px::hex(0xFF8A6A) : surge > 0 ? px::hex(0xFFD15A) : px::hex(0x7CC4FF);
    px::text(W - 3 - px::text_width(b), y, b, sc);
  } else {
    px::text(x, y, "PREDICTED", faint);
  }
  y += 9;
  // rate, range today
  float r = nz(s->rate, 0) * FT;
  bool slack = stage(s)[0] == 'S';
  if (slack) snprintf(b, sizeof b, "SLACK WATER");
  else snprintf(b, sizeof b, "%s %.1f FT/H", r > 0 ? "RISING" : "FALLING", fabsf(r));
  px::text(3, y, b, stage_colour(s));
  if (!std::isnan(s->hi) && !std::isnan(s->lo)) {
    float range = (s->hi - s->lo) * FT, rel = std::isnan(s->mean_range) ? 1 : (s->hi - s->lo) / s->mean_range;
    snprintf(b, sizeof b, "RANGE %.1f%s", range, rel > 1.12f ? " SPRING" : rel < 0.88f ? " NEAP" : " FT");
    px::text(W - 3 - px::text_width(b), y, b, rel > 1.12f ? px::hex(0xFFD15A) : dim);
  }
  y += 9;
  // next high and low
  b[0] = 0;
  for (int k = 0; k < 2; k++) {
    char kind = k ? s->n2 : s->n1;
    float mn = k ? s->n2min : s->n1min, h = k ? s->n2h : s->n1h;
    if (!kind || std::isnan(mn)) continue;
    clock_str(t1, sizeof t1, mn);
    size_t l = strlen(b);
    snprintf(b + l, sizeof b - l, "%s%s %s %.1f", k ? "   " : "", kind == 'H' ? "HIGH" : "LOW", t1, h * FT);
  }
  fit(3, y, b[0] ? b : "NEXT TIDE -", white);
  y += 9;
  // water and air, wind; age of the reading
  std::string l;
  if (!std::isnan(s->wtmp)) snprintf(b, sizeof b, "WATER %d*F  ", (int) lroundf(s->wtmp * 1.8f + 32)), l += b;
  if (!std::isnan(s->atmp)) snprintf(b, sizeof b, "AIR %d*F  ", (int) lroundf(s->atmp * 1.8f + 32)), l += b;
  if (!std::isnan(s->wspd)) snprintf(b, sizeof b, "%s %d KT", compass(nz(s->wdir, 0)), (int) (s->wspd * 1.944f + 0.5f)), l += b;
  int age_x = W - 3;
  if (!std::isnan(s->age)) {
    float age = s->age + (esphome::millis() - s->rx) / 60000.0f;
    if (age < 100) snprintf(b, sizeof b, "%dM", (int) age);
    else snprintf(b, sizeof b, "%dH", (int) (age / 60 + 0.5f));
    age_x = W - 3 - px::text_width(b);
    px::text(age_x, y, b, age > 45 ? px::hex(0xFF8A6A) : faint);
  }
  fit(3, y, l.c_str(), dim, age_x - 6);
}

// ---- today's curve ------------------------------------------------------------------------------------------------
inline void moon_icon(int cx, int cy, int rad) {
  float k = cosf(moon_phase * TWO_PI);
  bool waxing = moon_phase < 0.5f;
  for (int j = -rad; j <= rad; j++)
    for (int i = -rad; i <= rad; i++) {
      if (i * i + j * j > rad * rad + rad / 2) continue;
      float xn = i / (rad + 0.2f), yn = j / (rad + 0.2f), lim = sqrtf(std::max(0.0f, 1 - yn * yn));
      bool lit = (waxing ? xn : -xn) >= k * lim;
      px::put(cx + i, cy + j, lit ? px::hex(0xECECDD) : px::hex(0x2A3444));
    }
}
inline const char *phase_name() {
  static const char *N[8] = {"NEW MOON", "WAXING CRESCENT", "FIRST QUARTER", "WAXING GIBBOUS", "FULL MOON", "WANING GIBBOUS",
                             "LAST QUARTER", "WANING CRESCENT"};
  return N[(int) floorf(moon_phase * 8 + 0.5f) & 7];
}
inline void draw_curve() {
  Station *s = selected();
  px::fill(px::hex(0x08131F));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C), grid = px::hex(0x16283C);
  uint16_t pc = px::hex(0x4F8FC8), oc = px::hex(0xFFE08A);
  char b[64], t1[12], t2[12];
  if (!s) {
    px::text(3, 4, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  px::text(3, 4, s->name.c_str(), white);
  px::text(W - 3 - px::text_width("TODAY"), 4, "TODAY", dim);
  const int X0 = 22, X1 = 236, Y0 = 30, Y1 = 150;
  float lo = 1e9f, hi = -1e9f;
  for (int i = 0; i < NCURVE; i++) {
    if (s->cp[i] != NONE16) lo = std::min(lo, s->cp[i] * 0.0328084f), hi = std::max(hi, s->cp[i] * 0.0328084f);
    if (s->co[i] != NONE16) lo = std::min(lo, s->co[i] * 0.0328084f), hi = std::max(hi, s->co[i] * 0.0328084f);
  }
  if (lo > hi) lo = 0, hi = 10;
  {
    float pad = (hi - lo) * 0.2f + 0.5f;
    lo = floorf(std::min(lo, 0.0f) - pad), hi = ceilf(hi + pad);
  }
  auto X = [&](float minute) { return X0 + (int) lroundf(minute / 1440.0f * (X1 - X0)); };
  auto Y = [&](float ft) { return Y1 - (int) lroundf((ft - lo) / (hi - lo) * (Y1 - Y0)); };
  // night shading from the sun, then the grid
  if (!std::isnan(s->rise) && !std::isnan(s->set)) {
    px::rect(X0, Y0, X(s->rise) - X0, Y1 - Y0 + 1, px::hex(0x050C14));
    px::rect(X(s->set), Y0, X1 - X(s->set) + 1, Y1 - Y0 + 1, px::hex(0x050C14));
  }
  int stepft = (hi - lo) > 16 ? 5 : 2;
  for (int ft = (int) ceilf(lo / stepft) * stepft; ft <= hi; ft += stepft) {
    for (int x = X0; x <= X1; x += 3) px::put(x, Y(ft), ft == 0 ? faint : grid);
    snprintf(b, sizeof b, "%d", ft);
    px::text(X0 - 3 - px::text_width(b), Y(ft) - 3, b, faint);
  }
  static const char *HOURS[5] = {"12A", "6A", "12P", "6P", "12A"};
  for (int k = 0; k <= 4; k++) {
    int x = X(k * 360);
    for (int y = Y0; y <= Y1; y += 3) px::put(x, y, grid);
    int tw = px::text_width(HOURS[k]);
    px::text(std::max(X0 - 8, std::min(W - 2 - tw, x - tw / 2)), Y1 + 4, HOURS[k], faint);
  }
  // prediction, then what the gauge saw
  int px0 = -1, py0 = 0;
  for (int x = X0; x <= X1; x++) {
    float v = curve_at(s->cp, s->step, (x - X0) * 1440.0f / (X1 - X0));
    if (std::isnan(v)) {
      px0 = -1;
      continue;
    }
    int y = Y(v * FT);
    for (int j = y + 2; j <= Y1; j += 2) px::put(x, j + (x & 1), px::hex(0x12304A));
    if (px0 >= 0) px::line(px0, py0, x, y, pc);
    px0 = x, py0 = y;
  }
  px0 = -1;
  for (int x = X0; x <= X1; x++) {
    float v = curve_at(s->co, s->step, (x - X0) * 1440.0f / (X1 - X0));
    if (std::isnan(v)) {
      px0 = -1;
      continue;
    }
    int y = Y(v * FT);
    if (px0 >= 0) px::line(px0, py0, x, y, oc), px::line(px0, py0 - 1, x, y - 1, oc);
    px0 = x, py0 = y;
  }
  // highs and lows of the prediction
  int last_label = -99;
  for (int i = 1; i < NCURVE - 1; i++) {
    int a = s->cp[i - 1], v = s->cp[i], c = s->cp[i + 1];
    if (a == NONE16 || v == NONE16 || c == NONE16) continue;
    bool top = v > a && v >= c, bot = v < a && v <= c;
    if (!top && !bot) continue;
    int x = X(i * s->step), y = Y(v * 0.0328084f);
    if (x - last_label < 40) continue;
    last_label = x;
    clock_str(t1, sizeof t1, i * s->step);
    snprintf(b, sizeof b, "%.1f", v * 0.0328084f);
    int tw = px::text_width(b), tx = std::max(X0 + 1, std::min(X1 - tw, x - tw / 2));
    px::text(tx, top ? y - 10 : y + 4, b, white);
    tw = px::text_width(t1), tx = std::max(X0 + 1, std::min(X1 - tw, x - tw / 2));
    px::text(tx, top ? y - 19 : y + 13, t1, faint);
  }
  // now
  float m = now_minute(s);
  if (m <= 1440) {
    int x = X(m), y = Y(geo.level);
    for (int j = Y0; j <= Y1; j += 2) px::put(x, j, white);
    px::disc(x, y, 2, oc), px::put(x, y, px::hex(0x08131F));
  }
  // legend, the day, the moon
  int y = Y1 + 17;
  px::hline(3, y + 3, 8, pc), px::text(14, y, "PREDICTED", dim);
  px::rect(78, y + 2, 8, 2, oc), px::text(89, y, "OBSERVED", dim);
  snprintf(b, sizeof b, "%.1f FT %+.1f", geo.level, geo.surge);
  if (!std::isnan(s->obs)) px::text(W - 3 - px::text_width(b), y, b, white);
  y += 12;
  px::disc(7, y + 3, 3, px::hex(0xFFD15A));
  if (!std::isnan(s->rise) && !std::isnan(s->set)) {
    clock_str(t1, sizeof t1, s->rise), clock_str(t2, sizeof t2, s->set);
    snprintf(b, sizeof b, "SUN %s - %s", t1, t2);
  } else snprintf(b, sizeof b, "SUN -");
  px::text(15, y, b, dim);
  y += 11;
  moon_icon(7, y + 3, 4);
  if (std::isnan(s->mrise) && std::isnan(s->mset)) snprintf(b, sizeof b, "MOON -");
  else {
    if (!std::isnan(s->mrise)) clock_str(t1, sizeof t1, s->mrise);
    else snprintf(t1, sizeof t1, "-");
    if (!std::isnan(s->mset)) clock_str(t2, sizeof t2, s->mset);
    else snprintf(t2, sizeof t2, "-");
    snprintf(b, sizeof b, "MOON RISE %s SET %s", t1, t2);
  }
  px::text(15, y, b, dim);
  y += 11;
  fit(15, y, phase_name(), white, 140);
  if (!std::isnan(s->hi) && !std::isnan(s->lo) && !std::isnan(s->mean_range)) {
    float rel = (s->hi - s->lo) / s->mean_range;
    const char *t = rel > 1.12f ? "SPRING TIDES" : rel < 0.88f ? "NEAP TIDES" : "MEAN TIDES";
    px::text(W - 3 - px::text_width(t), y, t, rel > 1.12f ? px::hex(0xFFD15A) : dim);
  }
  px::text_center(W / 2, H - 10, "NOT FOR NAVIGATION", px::hex(0x44566A));
}

// ---- map view ---------------------------------------------------------------------------------------------------
static const float MAP_LAT0 = 43.85f, MAP_LON0 = -68.55f, MAP_DPP = 0.0165f;  // same view as tides.py
inline void map_xy(float lat, float lon, float &x, float &y) {
  x = 120 + (lon - MAP_LON0) * 0.72116f / MAP_DPP;
  y = 120 - (lat - MAP_LAT0) / MAP_DPP;
}
inline void build_map() {
  uint16_t *save = px::buf;
  px::buf = mapbg;
  px::fill(px::hex(0x08131F));
  uint16_t grid = px::hex(0x12233A), coast = px::hex(0x4F8A78);
  for (int lat = 42; lat <= 46; lat++) {
    float x, y;
    map_xy(lat, MAP_LON0, x, y);
    for (int i = 0; i < W; i += 3) px::put(i, (int) y, grid);
  }
  for (int lon = -72; lon <= -65; lon++) {
    float x, y;
    map_xy(MAP_LAT0, lon, x, y);
    for (int j = 0; j < H; j += 3) px::put((int) x, j, grid);
  }
  int nruns = sizeof(MAP_RUNS) / sizeof(MAP_RUNS[0]) / 2;
  for (int r = 0; r < nruns; r++) {
    int start = MAP_RUNS[r * 2], count = MAP_RUNS[r * 2 + 1];
    int x0 = MAP_PTS[start * 2] / 8, y0 = MAP_PTS[start * 2 + 1] / 8;
    for (int i = 1; i < count; i++) {
      int x1 = MAP_PTS[(start + i) * 2] / 8, y1 = MAP_PTS[(start + i) * 2 + 1] / 8;
      if (x1 != x0 || y1 != y0) px::line(x0, y0, x1, y1, coast);
      x0 = x1, y0 = y1;
    }
  }
  px::buf = save;
  map_dirty = false;
}
inline void draw_map() {
  if (map_dirty) build_map();
  memcpy(px::buf, mapbg, W * H * 2);
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x8A9BB0), shadow = px::hex(0x02060A);
  px::text(3, 3, "GULF OF MAINE AND FUNDY", dim);
  for (auto &s : stations) {
    float fx, fy;
    map_xy(s.lat, s.lon, fx, fy);
    int x = (int) fx, y = (int) fy;
    // the gauge sits seaward of the dot: a column from today's low to high, filled to the water now
    bool left = s.kind == 'F' || s.kind == 'E';
    float lo = nz(s.lo, 0), hi = nz(s.hi, lo + 3), lvl = std::isnan(s.obs) ? nz(s.pred, lo) : s.obs;
    float fill = clampf((lvl - lo) / std::max(0.2f, hi - lo), 0, 1);
    int gh = (int) clampf(8 + (hi - lo) * 3.2f, 10, 36), fh = (int) lroundf(fill * (gh - 2));
    int gx = left ? x - 17 : x + 9, gy = std::max(14, std::min(H - 36 - gh, s.kind == 'E' ? y + 3 : s.kind == 'F' ? y - 18 : y - gh / 2));
    uint16_t sc = stage_colour(&s);
    px::line(x, y, gx + (left ? 6 : 0), gy + gh / 2, px::hex(0x2A4058));
    px::rect(gx, gy, 7, gh, px::hex(0x0E1C2A));
    px::rect(gx + 1, gy + gh - 1 - fh, 5, fh, px::hex(0x2F6FA8));
    px::hline(gx + 1, gy + gh - 1 - fh, 5, px::hex(0xBFE0FF));
    for (int i = 0; i < 7; i++) px::put(gx + i, gy, dim), px::put(gx + i, gy + gh - 1, dim);
    px::vline(gx, gy, gh, dim), px::vline(gx + 6, gy, gh, dim);
    const char *st = stage(&s);
    int ax = left ? gx - 7 : gx + 9;
    if (st[0] == 'S') px::rect(ax, gy + gh / 2 - 1, 5, 2, sc);
    else tri_arrow(ax, gy + gh / 2 - 3, st[0] == 'F', sc);
    char b[12];
    snprintf(b, sizeof b, "%.0f", lvl * FT);
    int tw = px::text_width(b), tx = gx + 3 - tw / 2;
    px::text(tx + 1, gy + gh + 3, b, shadow), px::text(tx, gy + gh + 2, b, white);
    px::disc(x, y, 2, sc), px::put(x, y, shadow);
    if (s.id == sel_id)
      for (int a = 0; a < 24; a++) px::put((int) (x + cosf(a * 0.262f) * 5.5f), (int) (y + sinf(a * 0.262f) * 5.5f), white);
  }
  Station *s = selected();
  px::rect(0, H - 22, W, 22, px::hex(0x0D1925));
  px::hline(0, H - 22, W, px::hex(0x233649));
  if (s) {
    char b[64], t1[12];
    px::text(3, H - 19, s->name.c_str(), white);
    float lvl = std::isnan(s->obs) ? nz(s->pred, 0) : s->obs;
    snprintf(b, sizeof b, "%s %.1f FT", stage(s), lvl * FT);
    px::text(W - 3 - px::text_width(b), H - 19, b, stage_colour(s));
    if (s->n1 && !std::isnan(s->n1min)) {
      clock_str(t1, sizeof t1, s->n1min);
      snprintf(b, sizeof b, "%s %s %.1f FT", s->n1 == 'H' ? "HIGH" : "LOW", t1, s->n1h * FT);
      px::text(3, H - 9, b, dim);
    }
    if (!std::isnan(s->hi) && !std::isnan(s->lo)) {
      snprintf(b, sizeof b, "RANGE %.1f FT", (s->hi - s->lo) * FT);
      px::text(W - 3 - px::text_width(b), H - 9, b, dim);
    }
  }
}

// ---- data from the PC ------------------------------------------------------------------------------------------
inline float fnum(const std::string &s) { return s.empty() ? NAN : strtof(s.c_str(), nullptr); }
inline void parse_curve(const std::string &csv, int16_t *out) {
  size_t p = 0;
  for (int i = 0; i < NCURVE; i++) {
    out[i] = NONE16;
    if (p > csv.size()) continue;
    size_t e = csv.find(',', p);
    if (e == std::string::npos) e = csv.size();
    if (e > p) out[i] = (int16_t) atoi(csv.c_str() + p);
    p = e + 1;
  }
}
inline Station *find(const std::string &id) {
  for (auto &s : stations)
    if (s.id == id) return &s;
  return nullptr;
}
inline void select_changed() {
  set_geometry();
  set_level();
  update_look();
  build_sky();
  for (auto &f : flecks) f.w = 0;
}
inline void update(const std::string &data) {
  size_t pos = 0;
  static std::string f[44];
  bool got = false;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 44);
    if (n >= 3 && f[0] == "sky") {
      unix_time = strtod(f[1].c_str(), nullptr), moon_phase = fnum(f[2]);
      got = true;
    } else if (n >= 41 && f[0] == "st") {
      Station *s = find(f[1]);
      if (!s) {
        if (stations.size() >= 8) continue;
        stations.emplace_back();
        s = &stations.back();
        s->id = f[1];
      }
      s->name = f[2], s->kind = f[3].empty() ? 'P' : f[3][0];
      s->lat = fnum(f[4]), s->lon = fnum(f[5]), s->age = fnum(f[6]), s->obs = fnum(f[7]), s->pred = fnum(f[8]);
      s->rate = fnum(f[9]);
      s->n1 = f[10].empty() ? 0 : f[10][0], s->n1min = fnum(f[11]), s->n1h = fnum(f[12]);
      s->n2 = f[13].empty() ? 0 : f[13][0], s->n2min = fnum(f[14]), s->n2h = fnum(f[15]);
      s->lo = fnum(f[16]), s->hi = fnum(f[17]), s->lo_all = fnum(f[18]), s->hi_all = fnum(f[19]), s->mean_range = fnum(f[20]);
      s->wtmp = fnum(f[21]), s->atmp = fnum(f[22]), s->wspd = fnum(f[23]), s->gst = fnum(f[24]), s->wdir = fnum(f[25]);
      s->pres = fnum(f[26]), s->cloud = fnum(f[27]), s->wcode = fnum(f[28]), s->precip = fnum(f[29]), s->vis = fnum(f[30]);
      s->ice = nz(fnum(f[31]), 0), s->sun_el = fnum(f[32]), s->sun_az = fnum(f[33]), s->moon_el = fnum(f[34]);
      s->moon_az = fnum(f[35]), s->now_min = fnum(f[36]), s->rise = fnum(f[37]), s->set = fnum(f[38]);
      s->mrise = fnum(f[39]), s->mset = fnum(f[40]);
      s->rx = esphome::millis();
      got = true;
    } else if (n >= 4 && (f[0] == "cp" || f[0] == "co")) {
      Station *s = find(f[1]);
      if (!s) continue;
      s->step = std::max(1, atoi(f[2].c_str()));
      parse_curve(f[3], f[0] == "cp" ? s->cp : s->co);
    }
  }
  if (!got) return;
  bool first = rx_ms == 0;
  rx_ms = esphome::millis();
  Station *s = selected();
  if (first || (s && s->rx == rx_ms)) {
    float hi = geo.hi, lo = geo.lo;
    set_geometry();
    set_level();
    update_look();
    if (first || hi != geo.hi || lo != geo.lo) build_sky();
  }
}

inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

inline void select_step(int d) {
  if (stations.empty()) return;
  int i = 0, n = (int) stations.size();
  for (int k = 0; k < n; k++)
    if (stations[k].id == sel_id) i = k;
  sel_id = stations[(i + d + n) % n].id;
  select_changed();
}

inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  if (e == px::SWIPE_UP) view = std::min(2, view + 1);
  else if (e == px::SWIPE_DOWN) view = std::max(0, view - 1);
  else if (e == px::TAP && view == 2) {
    float best = 30 * 30;
    std::string hit;
    for (auto &s : stations) {
      float x, y;
      map_xy(s.lat, s.lon, x, y);
      float d = (x - px::event_x) * (x - px::event_x) + (y - px::event_y) * (y - px::event_y);
      if (d < best) best = d, hit = s.id;
    }
    if (!hit.empty()) {
      sel_id = hit;
      select_changed();
      view = 0;
    }
  } else if (e == px::TAP || e == px::SWIPE_LEFT) select_step(1);
  else if (e == px::SWIPE_RIGHT) select_step(-1);
}

// ---- entry points ------------------------------------------------------------------------------------------------
inline void init() {
  auto ps = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); };
  for (int i = 0; i < 256; i++) SINT[i] = (int8_t) lroundf(sinf(i * TWO_PI / 256) * 127);
  sky = (uint16_t *) ps(W * (HZ + 1) * 2);
  sky_back = (uint16_t *) ps(W * (HZ + 1) * 2);
  stat = (uint16_t *) ps(W * SH * 2);
  mapbg = (uint16_t *) ps(W * H * 2);
  cloud_tile = (uint8_t *) ps(256 * 256);
  make_clouds();
  set_geometry();
  set_level();
  update_look();
  build_sky();
  last_ms = esphome::millis();
}

inline uint32_t stat_us = 0, stat_max = 0, stat_n = 0, stat_at = 0;

inline void frame() {
  if (!sky) return;
  uint32_t t0 = esphome::micros();
  uint32_t now = esphome::millis();
  float dt = clampf((now - last_ms) / 1000.0f, 0.0f, 0.25f);
  last_ms = now;
  frame_no++;
  t_s += dt;
  handle_touch();
  if (rx_ms && now - rx_ms > 3600000) stations.clear(), rx_ms = 0, select_changed();
  Station *s = selected();
  if (frame_no % 12 == 0) set_level();
  if (view == 2) {
    draw_map();
  } else if (view == 1) {
    draw_curve();
  } else {
    if (frame_no % 25 == 0) update_look();
    cloud_x += dt * (4 + look.wind * 1.5f);
    sky_step();
    if (stat_dirty || stat_yw != geo.yw) build_stat();
    water_setup();
    memcpy(px::buf, sky, W * (HZ + 1) * 2);
    water_far();
    draw_far(dt);
    for (int y = 0; y < SH; y++) {
      const uint16_t *src = stat + y * W;
      uint16_t *dst = px::buf + y * W;
      for (int x = row_x0[y]; x < row_x1[y]; x++)
        if (src[x] != KEY) dst[x] = src[x];
    }
    draw_skiff();
    draw_lobster_boat();
    draw_float();
    draw_wildlife(dt);
    if (look.night) glow(118, geo.deck_y - 17, 13, 96, 80, 44);
    water_near();
    draw_on_water(dt);
    weather(dt);
    draw_strip(s);
  }
  px::present();
  uint32_t us = esphome::micros() - t0;
  stat_us += us, stat_n++;
  if (us > stat_max) stat_max = us;
  if (now - stat_at > 60000) {
    if (stat_n) ESP_LOGI("tides", "frame avg %u us, max %u us (%u frames)", (unsigned) (stat_us / stat_n), (unsigned) stat_max, (unsigned) stat_n);
    stat_us = stat_max = stat_n = 0;
    stat_at = now;
  }
}

}  // namespace tides

#pragma GCC pop_options
