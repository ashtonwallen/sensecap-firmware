// Snow Day: a main street in Portland, Maine, under the real weather right now.
// Still camera across the street from four shops: a brick bookshop, a white clapboard cafe with a front gable, a
// tall brick hardware store and a yellow bakery, with the church steeple and the houses on the hill behind. Snow
// builds on the roofs, sills, lintels, awnings, lamps, bench, mailbox, tree, parked cars, sidewalk and road at the
// real snowfall rate (the companion runs the surfaces and their rate of change; the screen carries them on between
// messages), settles and melts on the real thaw, turns to slush on salted pavement. The plow comes when the
// companion's road model says so: about 2 inches on the road while it snows, and a clean-up pass after. It scrapes
// the lane and throws a windrow onto the bank and against the parked cars. A shopkeeper comes out and shovels the
// sidewalk in shop hours. People walk by (umbrellas in rain, hats and boots in the cold, a dog, a kid towing a sled
// on fresh snow), leaving a trodden track; parked cars come and go, get buried and are brushed off before they
// leave. Falling snow drifts with the real wind; rain streaks and the wet street mirrors the lights. Shop windows
// and street lamps light at dusk; wreaths and string lights from late November to Epiphany. Summer brings leaves,
// flower boxes and a cafe table.
// Strip: snowfall or rain rate and temperature; snow depth, storm total, wind; road and sidewalk; last plow; source.
// Touch: tap or swipe up for the last 24 hours and the next 12 (snowfall and rain bars, temperature, depth, plow
// and shovel times); tap or swipe down to go back (it returns by itself after 90 seconds).
// Drawn at 240x240, shown at 2x through pixels.h (no LVGL). Data from companion/sensecap/snowday.py through the
// set_snowday action, one message of three lines:
//   s   unix now_min month day dow sun_el sun_az moon_el moon_az moon_phase sunrise sunset temp feels rh cloud wcode
//       wspd gust wdir vis precip rain snow depth roof d_roof car d_car walk d_walk road d_road bank d_bank slush
//       icicles fresh24 storm last_plow last_shovel plows24 wet holiday
//   h   start_min snow_mm,... rain_mm,... temp_c10,... depth_cm,...      (36 hours)
//   ev  plow_min,... shovel_min,...                                     (today)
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

#pragma GCC push_options
#pragma GCC optimize("O2")

namespace snowday {

static_assert(px::W == 240 && px::H == 240, "snowday.h must be included before pixels.h");

static const int W = 240, H = 240, SH = 190, SKY_H = 101;
static const int Y_WALK = 140, Y_CURB = 151, Y_PARK = 154, Y_LANE = 169, CAR_Y = 167, MOVE_Y = 186;
static const float PI = 3.14159265f, TWO_PI = 6.2831853f, IN = 2.54f;
static const uint16_t KEY = 0x0020;  // sky shows through here
static const int NH = 40;
static const int16_t NONE16 = -32768;

// ---- data from the PC ---------------------------------------------------------------------------------------
struct Surf {
  float v = 0, dv = 0;  // cm, cm per hour
};
struct Data {
  bool have = false;
  uint32_t rx = 0;
  double unix = 0, last_plow = 0, last_shovel = 0;
  float now_min = 720, sun_el = 35, sun_az = 180, moon_el = -10, moon_az = 0, moon_phase = 0.5f, rise = NAN, set = NAN;
  int month = 1, day = 15, dow = 2, slush = 0, icicles = 0, plows24 = 0, wet = 0, holiday = 0;
  float temp = NAN, feels = NAN, rh = NAN, cloud = NAN, wcode = NAN, wspd = NAN, gust = NAN, wdir = NAN, vis = NAN,
        precip = NAN, rain = NAN, snow = NAN, depth = NAN, fresh24 = NAN, storm = NAN;
  Surf roof, car, walk, road, bank;
  float h_start = 0;
  int nh = 0, n_plow = 0, n_shovel = 0;
  int16_t h_snow[NH], h_rain[NH], h_temp[NH], h_depth[NH], ev_plow[24], ev_shovel[24];
};
inline Data D;
inline int view = 0;
inline uint32_t view_ms = 0;

// ---- look: everything the scene needs, from the readings ----------------------------------------------------
struct Look {
  float ar = 1, ag = 1, ab = 1;  // ambient light
  float sr = 1, sg = 1, sb = 1;  // light on snow (town glow keeps it from going black)
  int zr = 70, zg = 130, zb = 210, hr = 170, hg = 205, hb = 235;
  int fr = 190, fg = 196, fb = 204;
  float el = 35, night = 0, low_sun = 0, cover = 0.3f, fog_back = 0, fog_front = 0, wind_x = 0, gust = 0;
  float snow_rate = 0, rain_rate = 0, temp = 5;
  bool snowing = false, raining = false, storm = false, cold = false, warm = false, lamps = false, wet = false;
  bool shop_open = true, display_lit = false, holiday = false, slush = false, icicles = false, dirty = false;
  int season = 0;  // 0 winter, 1 spring, 2 summer, 3 autumn
  float apt = 0.3f, hour = 12;
};
inline Look L;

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
inline uint16_t bl(uint16_t a, uint16_t b, int k) {  // a with k/32 of b
  uint32_t rb = (((a & 0xF81F) * (32 - k) + (b & 0xF81F) * k) >> 5) & 0xF81F;
  uint32_t g = (((a & 0x07E0) * (32 - k) + (b & 0x07E0) * k) >> 5) & 0x07E0;
  return (uint16_t) (rb | g);
}
inline void blend(int x, int y, uint16_t c, int k) {
  if (x >= 0 && y >= 0 && x < W && y < SH) px::buf[y * W + x] = bl(px::buf[y * W + x], c, k);
}
inline void put(int x, int y, uint16_t c) {
  if (x >= 0 && y >= 0 && x < W && y < SH) px::buf[y * W + x] = c;
}
inline void rect(int x, int y, int w, int h, uint16_t c) {
  if (y + h > SH) h = SH - y;
  if (h > 0) px::rect(x, y, w, h, c);
}
inline uint16_t C(uint32_t hex, float k = 1) {  // a surface lit by the hour
  return rgbi((int) (((hex >> 16) & 255) * L.ar * k), (int) (((hex >> 8) & 255) * L.ag * k), (int) ((hex & 255) * L.ab * k));
}
inline uint16_t S(uint32_t hex, float k = 1) {  // snow, lit by the hour and the town's glow
  return rgbi((int) (((hex >> 16) & 255) * L.sr * k), (int) (((hex >> 8) & 255) * L.sg * k), (int) ((hex & 255) * L.sb * k));
}
inline float street_k() { return 1 + 0.9f * L.night; }  // the street is lit by its lamps and windows at night
inline uint16_t CS(uint32_t hex, float k = 1) { return C(hex, k * street_k()); }
inline uint16_t CM(uint32_t a, uint32_t b, float t, float k = 1) {
  float r = lerp((a >> 16) & 255, (b >> 16) & 255, t), g = lerp((a >> 8) & 255, (b >> 8) & 255, t), bb = lerp(a & 255, b & 255, t);
  return rgbi((int) (r * L.ar * k), (int) (g * L.ag * k), (int) (bb * L.ab * k));
}
inline void glow(int cx, int cy, int rad, int r, int g, int b) {
  for (int j = -rad; j <= rad; j++) {
    if (cy + j < 0 || cy + j >= SH) continue;
    for (int i = -rad; i <= rad; i++) {
      int d2 = i * i + j * j;
      if (d2 > rad * rad) continue;
      float k = 1 - sqrtf((float) d2) / rad;
      k *= k;
      px::add_light(cx + i, cy + j, (int) (r * k), (int) (g * k), (int) (b * k));
    }
  }
}
inline float hours_since_rx() { return D.rx ? std::min(0.5f, (esphome::millis() - D.rx) / 3600000.0f) : 0; }
inline float sv(const Surf &s) { return std::max(0.0f, s.v + s.dv * hours_since_rx()); }
inline float now_minute() { return D.rx ? fmodf(D.now_min + (esphome::millis() - D.rx) / 60000.0f, 1440) : 720; }
inline double now_unix() { return D.rx ? D.unix + (esphome::millis() - D.rx) / 1000.0 : 0; }

// ---- everything big lives in PSRAM ---------------------------------------------------------------------------
struct Flake {
  float x, y, z, ph;
};
struct Part {
  float x, y, vx, vy, life;
  uint16_t c;
  uint8_t kind;  // 0 snow lump, 1 sand, 2 slush
};
struct Big {
  float road_off[W], walk_off[W], park_off[W], bank_off[W], gap[W];
  uint8_t trod[W], sanded[W];
  Flake flakes[260];
  Part parts[120];
};
inline Big *big = nullptr;
inline uint16_t *sky = nullptr, *stat = nullptr;
inline uint8_t *cloud_tile = nullptr;
inline uint8_t cloud_cdf[256];
inline float cloud_x = 0, t_s = 0, ruts = 0;
inline uint32_t last_ms = 0, frame_no = 0;
inline bool stat_dirty = true;

// geometry the frame needs from the still layer
enum { K_ROOF, K_SILL, K_AWN, K_SIGN, K_STEEPLE };
struct Ledge {
  int16_t x, w, y, eave;
  uint8_t cap, kind;
};
inline Ledge ledges[80];
inline int nledge = 0;
inline void ledge(int x, int w, int y, int eave, int cap, int kind) {
  if (nledge < 80) ledges[nledge++] = {(int16_t) x, (int16_t) w, (int16_t) y, (int16_t) eave, (uint8_t) cap, (uint8_t) kind};
}
struct Glass {
  int16_t x, y, w, h;
  uint8_t lit;  // 0 dark, 1 apartment, 2 shop display
};
inline Glass glass[48];
inline int nglass = 0;

// ---- readings -> look ----------------------------------------------------------------------------------------
struct SkyKey {
  float el;
  uint32_t zen, hor;
  float r, g, b;
};
static const SkyKey SKYK[] = {
    {-18, 0x04060E, 0x0A101E, 0.20f, 0.24f, 0.40f}, {-7, 0x0E1834, 0x2C2C4C, 0.30f, 0.32f, 0.50f},
    {-2, 0x24386E, 0xD87858, 0.55f, 0.48f, 0.58f},  {3, 0x4470B8, 0xF4BC84, 0.98f, 0.82f, 0.66f},
    {12, 0x4A88D4, 0xC4DCEE, 1.0f, 0.97f, 0.92f},   {60, 0x3A82DA, 0xA8D2F0, 1.0f, 1.0f, 1.0f},
};
inline bool is_snow_code(float c) { return (c >= 71 && c <= 77) || c == 85 || c == 86; }
inline bool is_rain_code(float c) { return (c >= 51 && c <= 67) || (c >= 80 && c <= 82) || c >= 95; }

inline void update_look() {
  float el = D.sun_el, wcode = nz(D.wcode, 0);
  L.el = el;
  L.cover = nz(D.cloud, 30) / 100;
  L.temp = nz(D.temp, 5);
  L.snow_rate = nz(D.snow, 0), L.rain_rate = nz(D.rain, 0);
  L.snowing = D.have && (L.snow_rate >= 0.04f || is_snow_code(wcode));
  L.raining = D.have && !L.snowing && (L.rain_rate >= 0.05f || is_rain_code(wcode));
  if (L.snowing && L.rain_rate > 0.3f && L.temp > 0.5f) L.raining = true;  // a wintry mix
  L.storm = wcode >= 95;
  L.cold = nz(D.feels, L.temp) < 9, L.warm = L.temp > 18;
  float vis = nz(D.vis, 20000);
  if (wcode == 45 || wcode == 48) vis = std::min(vis, 500.0f);
  L.fog_back = 1 - smooth(200, 6000, vis);
  L.fog_front = (1 - smooth(40, 700, vis)) * 0.6f;
  float wd = nz(D.wdir, 270) * PI / 180, ws = nz(D.wspd, 2);
  L.wind_x = clampf(-sinf(wd) * ws * 2.6f, -70, 70);
  L.gust = nz(D.gust, ws) * 2.6f;
  int m = D.month;
  L.season = (m == 12 || m <= 3) ? 0 : m <= 5 ? 1 : m <= 9 ? 2 : 3;
  // light from the sun's height, greyed by cloud
  int n = sizeof SKYK / sizeof SKYK[0], i = 0;
  while (i < n - 2 && el > SKYK[i + 1].el) i++;
  float t = clampf((el - SKYK[i].el) / (SKYK[i + 1].el - SKYK[i].el), 0, 1);
  auto ch = [&](uint32_t a, uint32_t c, int sh) { return lerp((a >> sh) & 255, (c >> sh) & 255, t); };
  float zr = ch(SKYK[i].zen, SKYK[i + 1].zen, 16), zg = ch(SKYK[i].zen, SKYK[i + 1].zen, 8), zb = ch(SKYK[i].zen, SKYK[i + 1].zen, 0);
  float hr = ch(SKYK[i].hor, SKYK[i + 1].hor, 16), hg = ch(SKYK[i].hor, SKYK[i + 1].hor, 8), hb = ch(SKYK[i].hor, SKYK[i + 1].hor, 0);
  L.ar = lerp(SKYK[i].r, SKYK[i + 1].r, t), L.ag = lerp(SKYK[i].g, SKYK[i + 1].g, t), L.ab = lerp(SKYK[i].b, SKYK[i + 1].b, t);
  L.night = 1 - smooth(-9, -2, el);
  L.low_sun = smooth(-6, 1, el) * (1 - smooth(4, 14, el));
  float oc = L.cover * L.cover * 0.85f, dark = L.storm ? 0.55f : ((L.raining || L.snowing) ? 0.8f : 1);
  float zl = (zr + zg + zb) / 3 * 0.9f, hl = (hr + hg + hb) / 3 * 0.92f;
  L.zr = (int) (lerp(zr, zl, oc) * dark), L.zg = (int) (lerp(zg, zl * 1.02f, oc) * dark), L.zb = (int) (lerp(zb, zl * 1.08f, oc) * dark);
  L.hr = (int) (lerp(hr, hl, oc) * dark), L.hg = (int) (lerp(hg, hl * 1.02f, oc) * dark), L.hb = (int) (lerp(hb, hl * 1.06f, oc) * dark);
  if (L.night > 0.3f && L.cover > 0.6f) {  // low cloud over a town glows pink-orange at night
    float k = L.night * (L.cover - 0.6f) / 0.4f * (L.snowing ? 1.0f : 0.7f);
    L.zr += (int) (34 * k), L.zg += (int) (22 * k), L.zb += (int) (26 * k);
    L.hr += (int) (78 * k), L.hg += (int) (48 * k), L.hb += (int) (44 * k);
  }
  float al = (L.ar + L.ag + L.ab) / 3, k = (1 - 0.2f * L.cover) * (L.storm ? 0.65f : 1);
  L.ar = lerp(L.ar, al, oc) * k, L.ag = lerp(L.ag, al, oc) * k, L.ab = lerp(L.ab, al * 1.04f, oc) * k;
  L.ar = floorf(L.ar * 40) / 40, L.ag = floorf(L.ag * 40) / 40, L.ab = floorf(L.ab * 40) / 40;
  float glow_k = L.night * (0.36f + 0.1f * L.cover);
  L.sr = std::max(L.ar, glow_k * 1.02f), L.sg = std::max(L.ag, glow_k * 0.97f), L.sb = std::max(L.ab, glow_k * 1.16f);
  L.fr = (L.hr * 2 + L.zr) / 3 + 10, L.fg = (L.hg * 2 + L.zg) / 3 + 10, L.fb = (L.hb * 2 + L.zb) / 3 + 12;
  // the street's hours
  L.hour = now_minute() / 60;
  float h = L.hour;
  L.shop_open = D.dow == 6 ? (h >= 10 && h < 17) : (h >= 8 && h < 20);
  L.display_lit = L.shop_open || (h >= 15 && h < 23);
  L.apt = h < 5.5f ? 0.06f : h < 8 ? 0.4f : h < 16 ? 0.12f : h < 23 ? 0.55f : 0.25f;
  L.lamps = el < 2 || (el < 9 && L.cover > 0.85f && (L.snowing || L.raining));
  L.holiday = D.holiday;
  L.slush = D.slush, L.icicles = D.icicles;
  L.wet = D.wet || L.raining || (L.slush && L.temp > 1);
  L.dirty = nz(D.fresh24, 0) < 0.5f;
  static uint32_t sig = 0;  // repaint the still layer only when its light or contents change
  int hill_snow = (int) std::min(3.0f, sv(D.roof) / 1.5f);
  uint32_t ns = hash2((int) (L.ar * 40) + (int) (L.ag * 40) * 64 + (int) (L.ab * 40) * 4096,
                      (int) h + L.season * 32 + L.holiday * 256 + hill_snow * 512 + L.display_lit * 4096 + L.shop_open * 8192 +
                          (int) (L.fog_back * 8) * 16384 + (L.night > 0.3f) * 262144 + L.lamps * 524288) ^
                (uint32_t) (L.hr * 7 + L.hb * 31) ^ ((uint32_t) (now_minute() / 5) << 20);  // the steeple clock
  if (ns != sig) sig = ns, stat_dirty = true;
}

// ---- sky ---------------------------------------------------------------------------------------------------------
inline void make_clouds() {
  static float acc[256];
  uint32_t hist[256] = {0};
  for (int y = 0; y < 64; y++) {
    for (int x = 0; x < 256; x++) acc[x] = 0;
    float a = 0.5f;
    for (int o = 0; o < 4; o++) {
      int sx = 64 >> o, sy = std::max(1, 16 >> o), nx = 256 / sx, ny = 64 / sy;
      int gy = y / sy;
      float fy = (y % sy) / (float) sy;
      fy = fy * fy * (3 - 2 * fy);
      for (int x = 0; x < 256; x++) {
        int gx = x / sx;
        float fx = (x % sx) / (float) sx;
        fx = fx * fx * (3 - 2 * fx);
        float v00 = hashf(gx % nx + o * 977, gy % ny), v10 = hashf((gx + 1) % nx + o * 977, gy % ny);
        float v01 = hashf(gx % nx + o * 977, (gy + 1) % ny), v11 = hashf((gx + 1) % nx + o * 977, (gy + 1) % ny);
        acc[x] += a * lerp(lerp(v00, v10, fx), lerp(v01, v11, fx), fy);
      }
      a *= 0.5f;
    }
    for (int x = 0; x < 256; x++) {
      int v = (int) clampf((acc[x] - 0.2f) / 0.6f * 255, 0, 255);
      cloud_tile[y * 256 + x] = v;
      hist[v]++;
    }
  }
  uint32_t run = 0;
  int q = 0;
  for (int v = 0; v < 256 && q < 256; v++) {
    run += hist[v];
    while (q < 256 && run >= (uint32_t) q * 64) cloud_cdf[q++] = v;
  }
  while (q < 256) cloud_cdf[q++] = 255;
}
inline void build_sky() {
  int thr = cloud_cdf[(int) clampf((1 - L.cover * 0.97f) * 255, 0, 255)];
  if (L.cover < 0.03f) thr = 256;
  int cr = (int) (255 * std::min(1.0f, L.ar + 0.1f)), cg = (int) (255 * std::min(1.0f, L.ag + 0.1f)), cb = (int) (255 * std::min(1.0f, L.ab + 0.12f));
  if (L.night > 0.5f) cr = (L.zr * 3 + L.hr) / 4 + 16, cg = (L.zg * 3 + L.hg) / 4 + 16, cb = (L.zb * 3 + L.hb) / 4 + 18;
  float warm = L.low_sun * (1 - L.cover * 0.6f);
  cr = (int) lerp(cr, 255, warm * 0.35f), cg = (int) lerp(cg, 175, warm * 0.4f), cb = (int) lerp(cb, 150, warm * 0.45f);
  float thick = 0.35f + 0.5f * L.cover + (L.storm ? 0.25f : 0);
  int cx = (int) cloud_x;
  float mx = -99, my = -99;
  if (L.night > 0.2f && D.moon_el > 2) {  // the camera faces north: the moon shows only when it is there
    float d = fmodf(D.moon_az + 540, 360) - 180;
    if (fabsf(d) < 36) mx = W / 2 + d * 3.3f, my = 92 - D.moon_el * 3.3f;
  }
  for (int y = 0; y < SKY_H; y++) {
    float v = (float) y / SKY_H, vv = powf(v, 1.4f);
    float r0 = lerp(L.zr, L.hr, vv), g0 = lerp(L.zg, L.hg, vv), b0 = lerp(L.zb, L.hb, vv);
    int ty = (int) (63.0f * (SKY_H - y) / (SKY_H - y + 30.0f) * 1.3f) & 63;
    float sxs = 0.55f + 0.9f * (SKY_H - y) / SKY_H;
    for (int x = 0; x < W; x++) {
      float r = r0, g = g0, b = b0;
      if (L.night > 0.4f && L.cover < 0.8f && (hash2(x, y) % 173) == 0) {
        int s = 50 + (hash2(y, x) & 127);
        float k = L.night * (1 - L.fog_back) * (1 - vv * 0.6f);
        r += s * k, g += s * k, b += s * k;
      }
      float dx = x - mx, dy = y - my;
      if (mx > -90 && dx * dx + dy * dy < 20) {
        float ph = D.moon_phase, sh = cosf(ph * TWO_PI) * 4.4f * (ph < 0.5f ? -1 : 1), qx = dx + sh;
        bool lit = fabsf(ph - 0.5f) < 0.04f || ((ph < 0.5f ? dx > 0 : dx < 0) ? (fabsf(ph - 0.5f) < 0.25f || qx * qx + dy * dy > 20)
                                                                                : (fabsf(ph - 0.5f) < 0.25f && qx * qx + dy * dy < 20));
        float mk = lit ? 1 : 0.1f;
        r = lerp(r, 236, mk), g = lerp(g, 232, mk), b = lerp(b, 214, mk);
      }
      if (thr < 256) {
        int nv = cloud_tile[ty * 256 + (((int) (x * sxs) + cx) & 255)];
        if (nv > thr) {
          float a = clampf((nv - thr) / 26.0f, 0, 1), shd = clampf((nv - thr) / 110.0f, 0, 1) * thick, kk = 1 - shd * 0.5f;
          r = lerp(r, cr * kk, a * 0.92f), g = lerp(g, cg * kk, a * 0.92f), b = lerp(b, cb * (kk + 0.03f), a * 0.92f);
        }
      }
      sky[y * W + x] = rgbi((int) r, (int) g, (int) b);
    }
  }
}

// ---- the still layer: hill, steeple, buildings, bare ground ------------------------------------------------------
inline uint16_t haze(uint16_t c, float k) { return k <= 0 ? c : bl(c, rgbi(L.fr, L.fg, L.fb), (int) (clampf(k, 0, 1) * 31)); }
inline void bricks(int x, int y, int w, int h, uint32_t hex, int seed) {
  uint16_t a = C(hex), m = C(hex, 0.8f), b2 = C(hex, 1.08f), b3 = C(hex, 0.92f);
  for (int j = 0; j < h; j++) {
    int yy = y + j;
    for (int i = 0; i < w; i++) {
      int xx = x + i;
      uint32_t hh = hash2((xx + ((yy / 3) & 1) * 3) / 6 + seed * 131, yy / 3);
      put(xx, yy, yy % 3 == 2 ? m : ((hh & 7) == 0 ? b2 : (hh & 7) == 1 ? b3 : a));
    }
  }
}
inline void clapboard(int x, int y, int w, int h, uint32_t hex) {
  uint16_t a = C(hex), s = C(hex, 0.84f);
  for (int j = 0; j < h; j++) rect(x, y + j, w, 1, (y + j) % 3 == 2 ? s : a);
}
inline bool window_lit(int a, int b) {
  if (L.night < 0.3f) return false;
  int hr = (int) L.hour;
  return hashf(a * 31 + b, hr / 2 + 7) < L.apt;
}
inline void upper_window(int x, int y, int w, int h, int seed, uint32_t trim = 0xE8E4DA, bool granite = true) {
  uint16_t tc = C(trim), gl = C(0x2C3644), gr = C(0xBDB7AA);
  bool lit = window_lit(x, y + seed);
  uint32_t warm = hash2(x, y) % 5 == 0 ? 0xF8E4B0 : (hash2(x, y) % 7 == 0 ? 0x9CC0F0 : 0xFFCC74);
  rect(x - 1, y - 1, w + 2, h + 2, tc);
  rect(x, y, w, h, lit ? px::hex(warm) : gl);
  if (!lit && L.night < 0.5f) put(x + 1, y + 1, C(0x8094A8)), put(x + 2, y + 1, C(0x6A7C90));  // sky in the glass
  if (lit && (hash2(x, 99) & 1)) rect(x, y, std::max(1, w / 4), h, px::hex(0xC88A4A));          // a curtain
  rect(x, y + h / 2, w, 1, tc);
  rect(x + w / 2, y, 1, h, tc);
  if (granite) rect(x - 2, y - 3, w + 4, 2, gr), ledge(x - 2, w + 4, y - 3, y - 1, 2, K_SILL);
  rect(x - 2, y + h + 1, w + 4, 1, gr);
  ledge(x - 2, w + 4, y + h + 1, y + h + 2, 3, K_SILL);
  if (lit && nglass < 48) glass[nglass++] = {(int16_t) x, (int16_t) y, (int16_t) w, (int16_t) h, 1};
}
inline void cornice(int x, int w, int y, uint32_t hex) {
  rect(x - 1, y, w + 2, 2, C(hex, 1.05f));
  rect(x, y + 2, w, 2, C(hex, 0.8f));
  for (int i = x + 1; i < x + w; i += 3) put(i, y + 3, C(hex, 1.1f));
  ledge(x - 1, w + 2, y, y + 4, 14, K_ROOF);
}
// The four shops, left to right.
struct Shop {
  int x0, x1;
  const char *name;
  uint32_t band, letters, frame, door;
  int wa, wb, da, db, wc, wd;  // window, door, window x ranges
  int kind;                    // 0 books, 1 cafe, 2 hardware, 3 bakery
};
static const Shop SHOPS[4] = {
    {0, 55, "BOOKS", 0x1E3A2C, 0xE2C878, 0x2A4434, 0x5A2A22, 3, 29, 33, 42, 45, 53, 0},
    {56, 103, "CAFE", 0x2E5E44, 0xF4F0E4, 0x30573F, 0x2A4434, 59, 83, 87, 96, 98, 101, 1},
    {104, 169, "HARDWARE", 0x5A1E1C, 0xF0D890, 0x3A2420, 0x2E3438, 107, 132, 135, 145, 148, 166, 2},
    {170, 239, "BAKERY", 0x2C3A5A, 0xF6E6C0, 0x3A4A6A, 0x6A2E28, 173, 198, 202, 211, 214, 236, 3},
};
inline void interior(const Shop &s, int x0, int x1, int y0, int y1) {
  bool lit = L.display_lit && L.night > 0.25f, open_day = L.shop_open && !lit;
  int w = x1 - x0, h = y1 - y0;
  uint16_t dark = C(0x26303C);
  if (!lit && !open_day) {  // closed: dark glass, a little sky in it
    rect(x0, y0, w, h, L.night > 0.5f ? px::hex(0x10141A) : dark);
    for (int i = 0; i < std::min(w, h); i += 1) put(x0 + w / 3 + i, y0 + i, C(0x4A5A6C));
    return;
  }
  auto col = [&](uint32_t hex) { return lit ? px::hex(hex) : C(hex, 0.62f); };
  rect(x0, y0, w, h, col(0xF6CC7C));
  rect(x0, y1 - 4, w, 4, col(0xB07A48));  // floor and counter line
  for (int x = x0; x < x1; x++) {
    uint32_t hh = hash2(x, s.kind * 17 + 3);
    if (s.kind == 0) {  // bookshelves
      for (int r = 0; r < 3; r++) {
        int sy = y0 + 2 + r * 5;
        static const uint32_t SP[6] = {0x8A2E2A, 0x2E5A8A, 0x3A6A3A, 0xC89A3A, 0x6A3A6A, 0xE8E0D0};
        if (sy + 4 < y1 - 4) put(x, sy, col(0x7A4A2A)), rect(x, sy + 1, 1, 3, col(SP[(hh >> (r * 3)) % 6]));
      }
    } else if (s.kind == 1) {  // pendant lamps and tables
      if ((x - x0) % 8 == 4) put(x, y0 + 2, px::hex(lit ? 0xFFFFE0 : 0xC8B890)), rect(x, y0, 1, 2, col(0x3A2A20));
      if ((x - x0) % 8 >= 2 && (x - x0) % 8 <= 6) put(x, y1 - 8, col(0x5A3A26));
      if ((x - x0) % 8 == 4) rect(x, y1 - 7, 1, 3, col(0x5A3A26));
      if ((x - x0) % 16 == 9) rect(x, y1 - 12, 2, 2, col(0x3A2A24)), rect(x, y1 - 10, 2, 4, col(0x5A4A6A));  // someone at a table
    } else if (s.kind == 2) {  // shelves of goods
      for (int r = 0; r < 3; r++) {
        int sy = y0 + 3 + r * 5;
        static const uint32_t GD[5] = {0xC83A2A, 0x3A7AC8, 0xD8C040, 0x6A6A70, 0x3A8A4A};
        if (sy + 3 < y1 - 4) rect(x, sy + 3, 1, 1, col(0x5A5048)), ((hh >> r) & 1 ? rect(x, sy + 1, 1, 2, col(GD[(hh >> (r * 4)) % 5])) : (void) 0);
      }
    } else {  // bread and cakes on the counter and shelves
      if (((x - x0) % 5) < 3) put(x, y0 + 5, col(0xB8783A)), put(x, y0 + 4, col((x - x0) % 5 == 1 ? 0xD8984A : 0xB8783A));
      if (((x - x0) % 6) < 4) put(x, y1 - 6, col((hh & 1) ? 0xF4E8E0 : 0xE8A0B0)), put(x, y1 - 7, col(0xF8F0E8));
      put(x, y1 - 5, col(0x7A5A48));
    }
  }
  if (lit && nglass < 48) glass[nglass++] = {(int16_t) x0, (int16_t) y0, (int16_t) w, (int16_t) h, 2};
}
inline void storefront(const Shop &s) {
  int x0 = s.x0, w = s.x1 - s.x0 + 1;
  uint16_t fr = C(s.frame), kick = C(s.frame, 0.7f);
  rect(x0, 112, w, Y_WALK - 112, fr);  // the wooden front
  interior(s, s.wa, s.wb, 115, 135);
  if (s.wc < s.wd) interior(s, s.wc, s.wd, 115, 135);
  rect(s.wa, 136, s.wb - s.wa, Y_WALK - 137, kick);
  if (s.wc < s.wd) rect(s.wc, 136, s.wd - s.wc, Y_WALK - 137, kick);
  // door with a glass pane and a transom
  rect(s.da, 114, s.db - s.da, Y_WALK - 114, C(s.door));
  bool in_lit = (L.display_lit && L.night > 0.25f);
  rect(s.da + 2, 117, s.db - s.da - 4, 9, in_lit ? px::hex(0xF0C070) : C(0x30404E));
  put(s.db - 3, 129, C(0xD8C070));
  rect(s.da, 112, s.db - s.da, 2, in_lit ? px::hex(0xF8D898) : C(0x40505E));
  rect(s.da - 1, Y_WALK - 1, s.db - s.da + 2, 1, C(0x9A968E));  // granite step
  // sign band
  if (s.kind == 1 || s.kind == 3) return;  // these two have awnings, drawn after the walls
  rect(x0 + 1, 102, w - 2, 10, C(s.band));
  bool sign_lit = L.display_lit && L.night > 0.3f;  // lamps over the sign in the evening
  px::text_center(x0 + w / 2, 104, s.name, sign_lit ? px::hex(s.letters) : C(s.letters));
  rect(x0, 100, w, 2, C(0xC8C0B0));
  ledge(x0, w, 100, 102, 3, K_SIGN);
}
inline void awning(int x0, int x1, int y, uint32_t a, uint32_t b, bool stripes, const char *name, uint32_t letters) {
  for (int j = 0; j < 7; j++) {
    int xa = x0 - j / 2, xb = x1 + j / 2;
    for (int x = xa; x <= xb; x++) {
      bool s = stripes && (((x - x0) / 4) & 1);
      put(x, y + j, C(s ? b : a, 1 - j * 0.04f));
    }
  }
  for (int x = x0 - 3; x <= x1 + 3; x++) {  // scalloped valance
    bool s = stripes && (((x - x0) / 4) & 1);
    rect(x, y + 7, 1, 2 + ((x - x0) % 4 == 1 || (x - x0) % 4 == 2), C(s ? b : a, 0.82f));
  }
  if (name) px::text_center((x0 + x1) / 2 + 1, y + 1, name, L.display_lit && L.night > 0.3f ? px::hex(letters) : C(letters));
  ledge(x0, x1 - x0 + 1, y, y + 9, 5, K_AWN);
}
inline void hill_and_steeple() {
  // houses on the hill: hazed toward the horizon
  float hz = 0.3f + 0.65f * L.fog_back;
  int x = -6, n = 0;
  float hsnow = std::min(3.0f, sv(D.roof) / 1.5f);
  static const uint32_t HC[5] = {0x8A6A58, 0x6A7A8A, 0xB8B0A0, 0x7A5A4A, 0x5A6A5A};
  while (x < W) {
    // the hill climbs to the right, so its houses show over the bakery's roof
    int w = 10 + (int) (hash2(n, 41) % 9), wall = 8 + (int) (hash2(n, 42) % 7);
    int base = 76 - (int) (std::max(0, x - 110) * 0.17f) - (int) (hash2(n, 43) % 4);
    int top = base - wall, gh = 3 + (int) (hash2(n, 44) % 4);
    uint16_t c = haze(C(HC[hash2(n, 45) % 5]), hz), r = haze(C(0x4A4C54), hz), sn = haze(S(0xEEF2F8), hz * 0.8f);
    rect(x, top, w, SKY_H - top, c);
    for (int j = 0; j < gh; j++) {  // gable, with snow on its upper rows
      int xa = x - 1 + j * (w + 2) / (2 * gh), xb = x + w + 1 - j * (w + 2) / (2 * gh);
      bool white = hsnow > 0.4f && j >= gh - 1 - (int) hsnow;
      for (int i = xa; i < xb; i++) put(i, top - j - 1, white ? sn : r);
    }
    if (hsnow > 0.4f)  // snow on the slopes, a line along each
      for (int j = 0; j < gh; j++) put(x - 1 + j * (w + 2) / (2 * gh), top - j - 1, sn), put(x + w - j * (w + 2) / (2 * gh), top - j - 1, sn);
    for (int wy = top + 2, r = 0; wy < SKY_H - 2; wy += 5, r++)  // windows, floor by floor
      for (int wx = x + 2; wx + 2 < x + w; wx += 4) {
        bool lit = window_lit(wx, n + 100 * r);
        rect(wx, wy, 2, 2, lit ? haze(px::hex(0xFFC870), hz * 0.4f) : haze(C(0x3A4250), hz));
      }
    if (hash2(n, 46) % 3 == 0) {  // a tree between houses
      int tx = x + w + 2, th = 10 + (int) (hash2(n, 47) % 8);
      uint16_t tc = haze(L.season == 0 || (L.season == 3 && D.month == 11) ? C(0x4A4440) : C(L.season == 3 ? 0xB86A2A : 0x3A6A34), hz);
      for (int j = 0; j < th; j++) {
        int hw = j < 3 ? 0 : (int) ((th - j) * 0.35f + 1);
        rect(tx - hw, base - j, hw * 2 + 1, 1, j < 3 ? haze(C(0x3A3028), hz) : tc);
      }
      x += 5;
    }
    x += w + 1;
    n++;
  }
  // the steeple
  uint16_t wh = haze(C(0xECEAE2), hz * 0.6f), sh = haze(C(0xC8C6BE), hz * 0.6f), dk = haze(C(0x3A3A40), hz * 0.6f);
  rect(72, 44, 15, 56, wh);
  rect(72, 44, 3, 56, sh);
  for (int y = 48; y < 100; y += 12) rect(76, y, 2, 5, dk), rect(81, y, 2, 5, dk);
  rect(71, 42, 17, 2, wh);
  ledge(71, 17, 42, 44, 3, K_STEEPLE);
  rect(74, 30, 11, 12, wh);  // belfry
  rect(76, 32, 2, 8, dk), rect(81, 32, 2, 8, dk);
  rect(73, 28, 13, 2, wh);
  ledge(73, 13, 28, 30, 2, K_STEEPLE);
  for (int j = 0; j < 24; j++) {  // spire
    int hw = (24 - j) * 5 / 24;
    rect(79 - hw, 27 - j, hw * 2 + 1, 1, j & 1 ? wh : sh);
  }
  put(79, 2, dk), put(79, 1, dk), put(78, 2, dk), put(80, 2, dk);
  // clock face
  for (int j = -3; j <= 3; j++)
    for (int i = -3; i <= 3; i++)
      if (i * i + j * j <= 10) put(79 + i, 50 + j, i * i + j * j >= 8 ? dk : haze(C(0xF4F0E0), hz * 0.6f));
  int hr = (int) L.hour % 12, mn = (int) fmodf(now_minute(), 60);
  float ah = (hr + mn / 60.0f) / 12 * TWO_PI, am = mn / 60.0f * TWO_PI;
  put(79, 50, dk), put(79 + (int) lroundf(sinf(ah) * 1.5f), 50 - (int) lroundf(cosf(ah) * 1.5f), dk);
  put(79 + (int) lroundf(sinf(am) * 2.4f), 50 - (int) lroundf(cosf(am) * 2.4f), dk);
}
inline void build_stat() {
  uint16_t *save = px::buf;
  px::buf = stat;
  nledge = 0, nglass = 0;
  for (int i = 0; i < W * SKY_H; i++) stat[i] = KEY;
  rect(0, SKY_H, W, SH - SKY_H, C(0x5A6068));
  hill_and_steeple();
  // B0: books, red brick, three floors, flat roof
  bricks(0, 50, 56, 62, 0x8E4433, 1);
  cornice(0, 56, 46, 0x6A3226);
  for (int c = 0; c < 3; c++) upper_window(6 + c * 17, 58, 9, 14, c), upper_window(6 + c * 17, 81, 9, 14, c + 3);
  // B1: cafe, white clapboard with a front gable
  clapboard(56, 76, 48, 36, 0xE4E0D4);
  for (int y = 52; y < 77; y++) {
    int hw = (y - 52) * 24 / 24;
    clapboard(80 - hw, y, hw * 2, 1, 0xE4E0D4);
  }
  for (int y = 50; y < 78; y++) {  // the rake trim
    int hw = (y - 50) * 26 / 26;
    put(80 - hw - 1, y, C(0x5A5650)), put(80 - hw, y, C(0x8A8680)), put(79 + hw, y, C(0x8A8680)), put(80 + hw, y, C(0x5A5650));
  }
  rect(54, 77, 52, 2, C(0x8A8680));
  ledge(54, 52, 77, 79, 4, K_ROOF);
  upper_window(76, 62, 7, 8, 9, 0xE8E4DA, false);
  upper_window(63, 84, 9, 14, 7, 0xE8E4DA, false), upper_window(88, 84, 9, 14, 8, 0xE8E4DA, false);
  // B2: hardware, dark brick, four floors
  bricks(104, 38, 66, 74, 0x6A3A2C, 2);
  cornice(104, 66, 34, 0x4A2A20);
  for (int r = 0; r < 3; r++)
    for (int c = 0; c < 4; c++) upper_window(110 + c * 15, 43 + r * 20, 8, 13, r * 4 + c + 10);
  // B3: bakery, yellow clapboard, side-gabled slate roof
  clapboard(170, 80, 70, 32, 0xD9BE6A);
  for (int y = 64; y <= 80; y++) {
    float u = (y - 64) / 16.0f;
    int xa = (int) lerp(178, 168, u), xb = (int) lerp(232, 240, u);
    for (int x = xa; x < xb; x++) put(x, y, C(0x4C5260, (y & 1) ? 0.92f : 1.0f));
  }
  rect(176, 63, 58, 1, C(0x3A3E48));
  ledge(167, 74, 81, 82, 5, K_ROOF);
  rect(207, 52, 6, 12, C(0x8E4433)), rect(206, 51, 8, 2, C(0x5A5A5A));  // chimney
  ledge(206, 8, 51, 53, 4, K_ROOF);
  for (int c = 0; c < 3; c++) upper_window(178 + c * 21, 83, 10, 9, c + 30, 0xF2EEE4, false);
  // shop fronts and awnings
  for (int i = 0; i < 4; i++) storefront(SHOPS[i]);
  awning(59, 101, 103, 0x2E6A4A, 0xF0F0E8, false, "CAFE", 0xF4F0E4);
  awning(173, 236, 103, 0xC8382E, 0xF4F0E8, true, nullptr, 0);
  rect(184, 95, 42, 8, C(0x2C3A5A));
  px::text_center(205, 96, "BAKERY", L.display_lit && L.night > 0.3f ? px::hex(0xF6E6C0) : C(0xF6E6C0));
  rect(183, 94, 44, 1, C(0xC8C0B0));
  ledge(183, 44, 94, 95, 2, K_SIGN);
  rect(55, 50, 1, 62, C(0x3A2A22)), rect(103, 38, 1, 74, C(0x2A1E18)), rect(169, 38, 1, 74, C(0x2A1E18));
  // sidewalk (brick), curb, parking lane and road, bare
  for (int y = Y_WALK; y < Y_CURB; y++)
    for (int x = 0; x < W; x++) {
      uint32_t hh = hash2((x + ((y - Y_WALK) / 2 & 1) * 2) / 4, y / 2);
      put(x, y, (y & 1) && (x & 3) == 0 ? C(0x7A4A3A) : C(0xA06048, 0.9f + 0.12f * ((hh & 3) / 3.0f)));
    }
  rect(0, Y_CURB, W, 1, C(0xC4C0B8));
  rect(0, Y_CURB + 1, W, 2, C(0x8A8680));
  for (int y = Y_PARK - 1; y < SH; y++)
    for (int x = 0; x < W; x++) put(x, y, C(0x4C4E52, 0.94f + 0.08f * hashf(x / 2, y)));
  for (int x = 4; x < W; x += 12) rect(x, SH - 2, 7, 1, C(0xD8B040));  // the center line
  px::buf = save;
  stat_dirty = false;
}

// ---- snow on everything --------------------------------------------------------------------------------------
inline uint16_t snow_col(float shade = 1) { return S(0xF2F5FA, shade); }
inline uint16_t slush_col() { return C(0x9E9A8E); }
inline void snow_cap(int x, int w, int y, float hpx, int seed) {  // a mound sitting on row y
  if (hpx <= 0.02f) return;
  uint16_t top = snow_col(1.04f), mid = snow_col(0.97f), low = snow_col(0.82f);
  for (int i = 0; i < w; i++) {
    float e = std::min(i, w - 1 - i), taper = e < 1 ? 0.45f : e < 2 ? 0.8f : 1;
    float h = hpx * taper * (hpx > 3 ? 0.85f + 0.3f * hashf(x + i, seed) : 1);
    int hi = (int) h;
    float fr = h - hi;
    if (hi == 0) {
      if (hashf(x + i, seed + 5) < fr) put(x + i, y - 1, mid);
      continue;
    }
    rect(x + i, y - hi, 1, hi, mid);
    put(x + i, y - hi, top);
    if (hi >= 3) put(x + i, y - 1, low);
    if (fr > 0.5f) put(x + i, y - hi - 1, mid);
  }
}
inline void icicles(int x, int w, int y, float k, int seed) {
  uint16_t ic = S(0xD8ECF8, 1.05f);
  for (int i = 1; i < w - 1; i++) {
    uint32_t h = hash2(x + i, seed);
    if (h % 4) continue;
    int len = (int) ((1 + (h >> 4) % 5) * k);
    for (int j = 0; j < len; j++) put(x + i, y + j, j == len - 1 ? S(0xFFFFFF) : ic);
    if (L.temp > 0 && ((h >> 9) + frame_no / 3) % 47 == 0) put(x + i, y + len + 1 + (int) (frame_no % 6), ic);  // a drip
  }
}
inline void roof_snow() {
  float roof = sv(D.roof);
  float px_ = roof / 2.2f;
  if (roof > 0.05f) {
    for (int i = 0; i < nledge; i++) {
      const Ledge &l = ledges[i];
      float k = l.kind == K_ROOF ? 1 : l.kind == K_AWN ? 0.75f : l.kind == K_SIGN ? 0.6f : 0.45f;
      snow_cap(l.x, l.w, l.y, std::min((float) l.cap, px_ * k), i * 7 + 3);
    }
    // the cafe's gable rakes
    float t = std::min(4.0f, roof / 3.0f);
    for (int y = 50; y < 78; y++) {
      int hw = y - 50, hi = (int) t;
      float fr = t - hi;
      for (int s = -1; s <= 1; s += 2) {
        int x = s < 0 ? 80 - hw - 1 : 80 + hw;
        for (int j = 1; j <= hi + (hashf(x, y) < fr); j++) put(x, y - j, snow_col(j == 1 ? 0.9f : 1.0f));
        if (hi >= 1) put(x - s, y - hi, snow_col(1.0f));
      }
    }
    // the bakery's slate roof face
    float cov = clampf(roof / 1.2f, 0, 1);
    for (int y = 64; y <= 80; y++) {
      float u = (y - 64) / 16.0f;
      int xa = (int) lerp(178, 168, u), xb = (int) lerp(232, 240, u);
      for (int x = xa; x < xb; x++)
        if (hashf(x / 2 + y * 3, 9) < cov * (L.temp > 0.5f ? 0.85f + 0.15f * hashf(x, 3) : 1.05f)) put(x, y, snow_col(0.92f + 0.08f * (1 - u)));
    }
    float ridge = std::min(3.0f, roof / 4.0f);
    if (ridge >= 0.5f) rect(178, 64 - (int) ridge, 54, (int) ridge, snow_col(1.04f));
  }
  if (L.icicles && roof > 2) {
    float k = std::min(1.0f, roof / 8);
    for (int i = 0; i < nledge; i++) {
      const Ledge &l = ledges[i];
      if (l.kind == K_ROOF || l.kind == K_AWN || l.kind == K_SIGN) icicles(l.x, l.w, l.eave, k, i);
    }
  }
}
// Snow lying on a band of ground: a thin cover lets the ground show through in streaks, a full one is white.
inline void lay_band(int y0, int y1, int x, float d, uint16_t c, uint16_t edge, int salt) {
  if (d < 0.03f) return;
  float cov = clampf(d / 1.0f, 0, 1);
  for (int y = y0; y < y1; y++) {
    float n = hashf((x + (y * 5 & 7)) / 5 + y * 13, salt);
    uint16_t cc = y == y1 - 1 ? edge : (n < 0.12f ? bl(c, edge, 12) : c);
    if (cov >= 1) put(x, y, cc);
    else blend(x, y, cc, (int) (cov * (0.45f + 0.55f * n) * 32));
  }
}
inline void ground_snow() {
  Big &B = *big;
  float wv = sv(D.walk), pv = sv(D.car), rv = sv(D.road), bv = sv(D.bank);
  uint16_t fresh = snow_col(1), shade = snow_col(0.86f), slush = slush_col(), track = S(0xC4C8D0);
  uint16_t dirt = CM(0xB8B2A4, 0x8A8274, L.dirty ? 0.4f : 0.0f);
  float slush_k = L.slush ? 0.65f : 0;
  for (int x = 0; x < W; x++) {
    // sidewalk
    float d = std::max(0.0f, wv + B.walk_off[x]);
    if (d > 0.03f) {
      uint16_t c = slush_k > 0 ? bl(fresh, slush, (int) (slush_k * 32)) : fresh;
      lay_band(Y_WALK, Y_CURB, x, d, c, shade, 11);
      if (B.trod[x] > 20 && d > 0.3f) {
        int k = std::min(24, B.trod[x] / 8);
        for (int y = Y_WALK + 4; y < Y_WALK + 8; y++)
          if ((x + y) % 3) blend(x, y, track, k);
      }
      if (d > 2) put(x, Y_CURB, c), put(x, Y_CURB + 1, d > 5 ? c : shade);
    }
    // parking lane: open snow, the cars' parked spots and the plow's windrow
    d = std::max(0.0f, pv + B.park_off[x]);
    if (d > 0.03f) lay_band(Y_PARK, Y_LANE, x, d, slush_k > 0 ? bl(fresh, slush, (int) (slush_k * 20)) : fresh, shade, 23);
    // the road
    d = std::max(0.0f, rv + B.road_off[x]);
    if (d > 0.03f) {
      uint16_t c = slush_k > 0 ? bl(fresh, slush, (int) (slush_k * 32)) : fresh;
      if (B.sanded[x]) c = bl(c, C(0x8A6A4A), 5);
      lay_band(Y_LANE, SH, x, d, c, c, 37);
      if (ruts > 0.1f && d > 0.3f) {
        uint16_t rc = bl(C(0x4C4E52), slush, slush_k > 0 ? 18 : 8);
        int k = (int) (clampf(ruts, 0, 1) * 26);
        for (int y : {175, 176, 183, 184}) blend(x, y, rc, k);
      }
    }
    // the bank along the curb
    float b = (bv + B.bank_off[x]) * (1 - B.gap[x]);
    if (b > 0.3f) {
      float h = std::min(14.0f, b / 3.5f) * (0.8f + 0.4f * (0.5f + 0.5f * sinf(x * 0.21f + 1.3f) * hashf(x / 5, 61)));
      int hi = (int) h, base = Y_PARK + 2;
      if (hi < 1) {
        if (hashf(x, 63) < h) put(x, base - 1, fresh);
      } else {
        uint16_t body = L.dirty ? bl(fresh, dirt, 10) : fresh, low = bl(body, shade, 20);
        for (int j = 0; j < hi; j++) put(x, base - 1 - j, j < hi / 2 ? low : body);
        put(x, base - hi, snow_col(1.06f));
        put(x, base - hi - 1, bl(px::get(x, base - hi - 1), shade, 14));  // its outline against the snow behind
        put(x, base - 1, bl(low, dirt, 14));
        if (hi > 4 && L.dirty && hashf(x, 64) < 0.3f) put(x, base - hi / 2, dirt);
      }
    }
  }
}
// Light from lit windows onto the snow and wet ground, and the wet street's reflections.
inline void spill_and_reflections() {
  if (L.night < 0.25f) return;
  float k = L.night;
  for (int g = 0; g < nglass; g++) {
    const Glass &gl = glass[g];
    if (gl.lit != 2) continue;
    for (int x = gl.x; x < gl.x + gl.w; x++)
      for (int y = Y_WALK; y < Y_CURB; y++) {
        int a = (int) ((40 - (y - Y_WALK) * 3) * k);
        if (a > 0) px::add_light(x, y, a, a * 3 / 4, a / 3);
      }
  }
  if (!L.wet) return;
  for (int g = 0; g < nglass; g++) {
    const Glass &gl = glass[g];
    int amt = gl.lit == 2 ? 20 : 8;
    for (int x = gl.x; x < gl.x + gl.w; x += 2)
      for (int y = Y_PARK + 1; y < SH; y++) {
        int a = (int) (amt * k * (1 - (y - Y_PARK) / 36.0f) * (0.3f + 0.7f * hashf(x / 3, y + (int) (t_s * 4))));
        if (a > 0) px::add_light(x, y, a, a * 3 / 4, a / 3);
      }
  }
}

// ---- street furniture and the tree ---------------------------------------------------------------------------
static const int LAMPS[2] = {46, 164};
inline void lamp(int x) {
  uint16_t iron = C(0x1E2226, L.night > 0.5f ? 1.6f : 1);
  rect(x - 1, 108, 2, Y_CURB - 108, iron);
  rect(x - 2, Y_CURB - 5, 4, 5, iron);
  rect(x - 2, 107, 4, 2, iron);
  uint16_t gl = L.lamps ? px::hex(0xFFE6A8) : C(0xA8B4BC);
  rect(x - 2, 100, 5, 7, gl);
  rect(x, 100, 1, 7, iron);
  rect(x - 3, 98, 7, 2, iron);
  put(x, 97, iron);
  float roof = sv(D.roof);
  if (roof > 0.05f) snow_cap(x - 3, 7, 98, std::min(3.0f, roof / 5), x);
  if (L.holiday) {  // a wreath with a red bow
    uint16_t gr = C(0x2E5A2E), red = C(0xC82828);
    for (int j = -3; j <= 3; j++)
      for (int i = -3; i <= 3; i++) {
        int d = i * i + j * j;
        if (d >= 4 && d <= 10) put(x + i, 121 + j, (hash2(i + x, j) % 5 == 0) ? red : gr);
      }
    put(x - 1, 124, red), put(x + 1, 124, red), put(x, 125, red);
    if (roof > 1) put(x - 1, 118, snow_col()), put(x, 118, snow_col()), put(x + 1, 118, snow_col());
  }
}
inline void lamp_glow() {
  if (!L.lamps) return;
  for (int x : LAMPS) {
    for (int j = -36; j <= 36; j++)  // a soft halo, wider in falling snow or rain
      for (int i = -36; i <= 36; i++) {
        float d = sqrtf((float) (i * i + j * j)) / (L.snowing || L.raining || L.fog_front > 0.1f ? 36 : 26);
        if (d < 1) {
          float k = (1 - d) * (1 - d * 0.5f);
          px::add_light(x + i, 103 + j, (int) (64 * k), (int) (50 * k), (int) (22 * k));
        }
      }
    glow(x, 103, 9, 80, 70, 40);
    for (int y = Y_WALK; y < Y_LANE + 6; y++) {  // the pool of light on the ground
      int ry = abs(y - (Y_CURB + 2));
      for (int i = -26; i <= 26; i++) {
        float d = sqrtf(i * i + ry * ry * 6.0f) / 26;
        if (d < 1) {
          int a = (int) (48 * (1 - d) * (1 - d));
          px::add_light(x + i, y, a, a * 4 / 5, a / 2);
        }
      }
    }
    if (L.wet)
      for (int y = Y_PARK; y < SH; y++) {
        int a = (int) (50 * (1 - (y - Y_PARK) / 38.0f) * (0.5f + 0.5f * hashf(y, (int) (t_s * 5))));
        if (a > 0) px::add_light(x + (y & 1) - 1, y, a, a * 4 / 5, a / 2), px::add_light(x, y, a, a * 4 / 5, a / 2);
      }
  }
}
inline void hydrant(int x) {
  uint16_t r = C(0xB8302A), d = C(0x8A221E);
  rect(x - 2, 142, 5, 9, r);
  rect(x - 3, 143, 7, 2, d);
  rect(x - 1, 140, 3, 2, d);
  put(x, 139, d);
  float roof = sv(D.roof);
  if (roof > 0.1f) snow_cap(x - 2, 5, 140, std::min(2.0f, roof / 6), 51);
}
inline void mailbox(int x) {
  uint16_t b = C(0x2A4C8A), d = C(0x1A3260);
  rect(x, 137, 8, 9, b);
  rect(x, 137, 8, 1, C(0x4A6CAA));
  rect(x + 1, 146, 1, 5, d), rect(x + 6, 146, 1, 5, d);
  rect(x + 2, 139, 4, 1, d);
  float roof = sv(D.roof);
  if (roof > 0.1f) snow_cap(x, 8, 137, std::min(3.0f, roof / 4), 52);
}
inline void bench(int x) {
  uint16_t w = C(0x6A4A30), ir = C(0x222428);
  rect(x, 134, 20, 1, w), rect(x, 136, 20, 1, w);  // back slats
  rect(x, 141, 20, 2, w);                            // seat
  rect(x + 1, 134, 1, 12, ir), rect(x + 18, 134, 1, 12, ir);
  float roof = sv(D.roof);
  if (roof > 0.1f) snow_cap(x, 20, 141, std::min(4.0f, roof / 3.5f), 53), snow_cap(x, 20, 134, std::min(2.0f, roof / 6), 54);
}
struct Seg {
  int8_t x0, y0, x1, y1;  // relative to the trunk's top
  uint8_t depth;
};
inline Seg segs[64];
inline int nseg = 0;
inline void grow(float x, float y, float a, float len, int depth) {
  if (depth > 4 || nseg >= 64) return;
  float x1 = x + cosf(a) * len, y1 = y + sinf(a) * len;
  segs[nseg++] = {(int8_t) lroundf(x), (int8_t) lroundf(y), (int8_t) lroundf(x1), (int8_t) lroundf(y1), (uint8_t) depth};
  float spread = 0.5f + 0.12f * hashf(depth, nseg);
  grow(x1, y1, a - spread, len * 0.72f, depth + 1);
  grow(x1, y1, a + spread * 0.9f, len * 0.7f, depth + 1);
}
static const int TREE_X = 112, TREE_TOP = 114;
inline void tree() {
  uint16_t bark = C(0x3E3430), grate = C(0x2A2A2C);
  rect(TREE_X - 6, Y_WALK + 2, 13, 3, grate);
  rect(TREE_X - 1, TREE_TOP, 3, Y_WALK + 3 - TREE_TOP, bark);
  float roof = sv(D.roof);
  bool bare = L.season == 0 || (L.season == 3 && D.month == 11);
  uint16_t sn = snow_col(1.02f);
  for (int i = 0; i < nseg; i++) {
    const Seg &s = segs[i];
    int x0 = TREE_X + s.x0, y0 = TREE_TOP + s.y0, x1 = TREE_X + s.x1, y1 = TREE_TOP + s.y1;
    px::line(x0, y0, x1, y1, bark);
    if (s.depth < 2) px::line(x0 + 1, y0, x1 + 1, y1, bark);
    if (bare && roof > 0.6f && s.depth >= 1) {  // snow along the top of the branches
      int n = std::max(abs(x1 - x0), abs(y1 - y0));
      for (int k = 0; k <= n; k++)
        if (hashf(i * 31 + k, 7) < std::min(0.9f, roof / 6)) put(x0 + (x1 - x0) * k / std::max(1, n), y0 + (y1 - y0) * k / std::max(1, n) - 1, sn);
    }
  }
  if (!bare) {
    static const uint32_t LEAF[4][2] = {{0, 0}, {0x7AB04A, 0xB8D870}, {0x2E6A2E, 0x4A8A3A}, {0xC86A2A, 0xE0A040}};
    for (int i = 0; i < nseg; i++) {
      const Seg &s = segs[i];
      if (s.depth < 2) continue;
      int cx = TREE_X + s.x1, cy = TREE_TOP + s.y1;
      for (int j = -4; j <= 4; j++)
        for (int k = -5; k <= 5; k++)
          if (k * k + j * j * 2 < 26 && hashf(cx + k, cy + j) < 0.8f)
            put(cx + k, cy + j, CM(LEAF[L.season][0], LEAF[L.season][1], hashf(cx + k * 3, cy + j)));
    }
  }
  if (L.holiday) {  // little lights in the branches
    static const uint32_t BUL[4] = {0xFF5040, 0x50E070, 0xFFD040, 0x60A0FF};
    for (int i = 0; i < nseg; i++) {
      const Seg &s = segs[i];
      if (s.depth < 1) continue;
      int x = TREE_X + (s.x0 + s.x1) / 2, y = TREE_TOP + (s.y0 + s.y1) / 2;
      uint32_t c = BUL[hash2(i, 3) & 3];
      bool on = L.night > 0.3f && ((hash2(i, 5) + (uint32_t) (t_s * 1.5f)) % 7 != 0);
      put(x, y, on ? px::hex(c) : C(c, 0.55f));
      if (on) px::add_light(x - 1, y, 30, 24, 10), px::add_light(x + 1, y, 30, 24, 10);
    }
  }
}
inline void string_lights() {  // across the shop fronts in the holiday season
  if (!L.holiday) return;
  static const uint32_t BUL[5] = {0xFF5040, 0x50E070, 0xFFD040, 0x60A0FF, 0xFFFFFF};
  for (int x = 2; x < W - 2; x += 4) {
    int y = 101 + (int) (2.5f * sinf((x % 50) / 50.0f * PI));
    if (x > 56 && x < 104) y = 112 + (int) (2 * sinf((x - 56) / 48.0f * PI));
    if (x > 170) y = 112 + (int) (2 * sinf((x - 170) / 70.0f * PI));
    uint32_t c = BUL[hash2(x, 9) % 5];
    bool on = L.night > 0.3f || L.cover > 0.8f;
    put(x, y, on ? px::hex(c) : C(c, 0.6f));
    if (on && L.night > 0.3f) px::add_light(x, y + 1, 26, 20, 10), px::add_light(x, y - 1, 16, 12, 6);
  }
}
inline void cafe_table() {  // summer, dry and warm, in shop hours
  if (L.season != 2 || !L.warm || L.raining || !L.shop_open) return;
  uint16_t t = C(0xE8E4DA), um = C(0x2E6A4A);
  rect(64, 138, 9, 1, t), rect(68, 139, 1, 6, t);
  for (int j = 0; j < 4; j++) rect(62 + j, 127 - j, 13 - j * 2, 1, um);
  rect(68, 128, 1, 10, t);
  rect(60, 141, 2, 4, C(0x3A3A3A)), rect(75, 141, 2, 4, C(0x3A3A3A));
}
inline void flower_boxes() {
  if (L.season != 1 && L.season != 2) return;
  for (int i = 0; i < nledge; i++) {
    const Ledge &l = ledges[i];
    if (l.kind != K_SILL || l.y < 80 || l.y > 100 || (hash2(l.x, 2) & 1)) continue;
    rect(l.x + 1, l.y - 2, l.w - 2, 2, C(0x6A4A30));
    for (int x = l.x + 1; x < l.x + l.w - 1; x++) put(x, l.y - 3, CM(0x3A7A3A, hash2(x, 3) % 3 ? 0x3A7A3A : 0xE84A6A, 0.9f));
  }
}

// ---- people -----------------------------------------------------------------------------------------------------
static const uint32_t COAT[8] = {0x2E3E5E, 0x7A2E2E, 0x2E4E3A, 0x4E4E56, 0xB8862C, 0x1E2A44, 0x6A4A7A, 0xC8C0B0};
static const uint32_t SKIN[4] = {0xE8B890, 0xC68A5E, 0x9A6240, 0xF0C8A0};
static const uint32_t HAT[5] = {0xC83A3A, 0x2E5E9E, 0xE8E4DA, 0xD8A030, 0x3A7A4A};
enum { P_PLAIN, P_UMB, P_DOG, P_SLED, P_BAG, P_SHOVEL, P_BRUSH };
struct Walker {
  bool on = false;
  float x = 0, speed = 8, phase = 0;
  int dir = 1, row = 0, kind = P_PLAIN, coat = 0, skin = 0, hat = 0, lastx = -1;
  float action = 0;
};
inline Walker walkers[6];
inline float next_walker = 2;

inline void figure(int x, int y, int h, int coat, int skin, int hat, bool flip, int step, bool kid = false) {
  bool cold = L.cold, warm = L.warm && !L.raining;
  uint16_t cc = CS(warm ? (COAT[coat] | 0x303030) : COAT[coat]), cs = CS(SKIN[skin]), pants = CS(warm ? 0x6A7A9A : 0x2A2A34);
  uint16_t boot = CS(cold ? 0x3A2A1E : 0x2A2A2A), hc = CS(HAT[hat]);
  int legs = h * 2 / 5, head = kid ? 3 : 3, torso = h - legs - head;
  int y0 = y - legs + 1;
  int sw = step & 1;
  rect(x - 1 - sw, y0, 1, legs - 1, warm ? cs : pants), rect(x + 1 + sw, y0, 1, legs - 1, warm ? cs : pants);
  if (!warm) rect(x - 1 - sw, y0, 1, legs / 2, pants), rect(x + 1 + sw, y0, 1, legs / 2, pants);
  put(x - 1 - sw, y, boot), put(x + 1 + sw, y, boot);
  if (cold) put(x - 1 - sw, y - 1, boot), put(x + 1 + sw, y - 1, boot);
  rect(x - 1, y0 - torso, 3 + (h > 12), torso + (cold ? 1 : 0), cc);  // coat (down to the knee in the cold)
  int arm = flip ? x + 2 + (h > 12) : x - 2;
  rect(arm, y0 - torso + 1, 1, torso - 1, cc);
  rect(x - 1, y0 - torso - head, 3, head, cs);
  if (cold) rect(x - 1, y0 - torso - head, 3, 1, hc), put(x, y0 - torso - head - 1, hc), rect(x - 1, y0 - torso, 3, 1, CS(HAT[(hat + 2) % 5]));  // hat, scarf
  else put(flip ? x + 1 : x - 1, y0 - torso - head, CS(0x3A2A20)), put(x, y0 - torso - head, CS(0x3A2A20));
}
inline void spawn_walker(int kind_hint = -1) {
  for (auto &w : walkers) {
    if (w.on) continue;
    w = Walker();
    w.on = true;
    w.dir = px::rnd() & 1 ? 1 : -1;
    w.x = w.dir > 0 ? -6 : W + 6;
    w.row = px::rnd() & 1;
    w.coat = px::rnd() % 8, w.skin = px::rnd() % 4, w.hat = px::rnd() % 5;
    w.speed = px::frange(7, 11);
    float r = px::frand(), fresh = sv(D.walk) + sv(D.car);
    if (kind_hint >= 0) w.kind = kind_hint;
    else if (L.raining && r < 0.75f) w.kind = P_UMB;
    else if (L.snowing && L.temp > -1 && r < 0.35f) w.kind = P_UMB;
    else if (r < 0.18f) w.kind = P_DOG;
    else if (fresh > 3 && L.el > 0 && r < 0.4f && !L.raining) w.kind = P_SLED;
    else if (L.shop_open && r < 0.55f) w.kind = P_BAG;
    if (w.kind == P_SLED) w.speed = 6;
    if (sv(D.walk) > 6) w.speed *= 0.7f;  // wading
    return;
  }
}
inline void draw_walker(Walker &w) {
  int x = (int) lroundf(w.x), y = w.row ? Y_CURB - 2 : Y_WALK + 5;
  int step = (int) (w.phase * 2);
  bool flip = w.dir > 0;
  if (w.kind == P_SLED) {  // a parent and a kid towing a sled
    int kx = x - w.dir * 7, sx = kx - w.dir * 7;
    uint16_t sled = C(0xC8302A), rope = C(0x5A4A3A);
    rect(sx - 3, y - 2, 7, 2, sled);
    rect(sx - 3, y, 7, 1, C(0x7A7A80));
    px::line(sx + w.dir * 3, y - 2, kx, y - 5, rope);
    figure(kx, y, 10, (w.coat + 3) % 8, w.skin, (w.hat + 1) % 5, flip, step, true);
    figure(x, y, 15, w.coat, w.skin, w.hat, flip, step);
    return;
  }
  if (w.kind == P_DOG) {
    int dx = x + w.dir * 8;
    uint16_t dc = C(w.coat & 1 ? 0x8A5A2A : 0x2A2420);
    rect(dx - 3, y - 4, 6, 2, dc);
    put(dx + w.dir * 3, y - 5, dc), put(dx + w.dir * 3, y - 4, dc), put(dx + w.dir * 4, y - 4, dc);
    put(dx - w.dir * 3, y - 5, dc);
    put(dx - 2 + (step & 1), y - 2, dc), put(dx - 2 + (step & 1), y - 1, dc), put(dx + 2 - (step & 1), y - 2, dc), put(dx + 2 - (step & 1), y - 1, dc);
    px::line(x + w.dir * 2, y - 8, dx + w.dir * 3, y - 5, C(0xC83A3A));
  }
  figure(x, y, 15, w.coat, w.skin, w.hat, flip, step);
  if (w.kind == P_UMB) {
    static const uint32_t UC[5] = {0x2A2A30, 0xC83A3A, 0x2E5E9E, 0xE8C040, 0x3A7A4A};
    uint16_t u = C(UC[w.coat % 5]);
    rect(x - 4, y - 18, 10, 1, u), rect(x - 3, y - 19, 8, 1, u), rect(x - 1, y - 20, 4, 1, u);
    rect(x + 1, y - 17, 1, 5, C(0x2A2A2A));
    float roof = sv(D.roof);
    if (L.snowing && roof > 0.2f) rect(x - 2, y - 20 - (roof > 4), 6, 1 + (roof > 4), snow_col());
  }
  if (w.kind == P_BAG) rect(x + (flip ? 2 : -3), y - 7, 2, 3, C(0xC8A878));
}
inline void tick_walkers(float dt) {
  float h = L.hour;
  int target = h < 6 ? 0 : h < 7 ? 1 : h < 10 ? 2 : h < 18 ? 4 : h < 21 ? 3 : h < 23 ? 1 : 0;
  if (L.storm || L.snow_rate > 2.5f || L.rain_rate > 6) target = std::max(0, target - 2);
  else if (L.snowing || L.raining) target = std::max(0, target - 1);
  if (h >= 0.5f && h < 5.5f && hashf((int) (now_minute() / 7), 3) < 0.15f) target = 1;  // the odd night walker
  int n = 0;
  for (auto &w : walkers) n += w.on && w.kind != P_SHOVEL && w.kind != P_BRUSH;
  next_walker -= dt;
  if (n < target && next_walker <= 0) spawn_walker(), next_walker = px::frange(3, 12);
  Big &B = *big;
  for (auto &w : walkers) {
    if (!w.on || w.kind == P_SHOVEL || w.kind == P_BRUSH) continue;
    w.x += w.dir * w.speed * dt;
    w.phase += dt * w.speed / 6;
    int xi = (int) w.x;
    if (xi != w.lastx && xi >= 0 && xi < W) {
      w.lastx = xi;
      float d = std::max(0.0f, sv(D.walk) + B.walk_off[xi]);
      if (d > 0.3f) B.trod[xi] = (uint8_t) std::min(255, B.trod[xi] + (w.kind == P_SLED ? 50 : 34));
    }
    if (w.x < -24 || w.x > W + 24) w.on = false;
  }
}

// ---- particles --------------------------------------------------------------------------------------------------
inline void particle(float x, float y, float vx, float vy, uint16_t c, int kind, float life = 1.2f) {
  for (auto &p : big->parts)
    if (p.life <= 0) {
      p = {x, y, vx, vy, life, c, (uint8_t) kind};
      return;
    }
}
inline void tick_particles(float dt) {
  for (auto &p : big->parts) {
    if (p.life <= 0) continue;
    p.life -= dt;
    p.vy += 90 * dt;
    p.x += p.vx * dt, p.y += p.vy * dt;
    put((int) p.x, (int) p.y, p.c);
    if (p.kind == 0) put((int) p.x + 1, (int) p.y, p.c);
  }
}

// ---- the shopkeeper's shovel --------------------------------------------------------------------------------------
inline bool shovel_pending = false;
inline Walker *shoveller() {
  for (auto &w : walkers)
    if (w.on && w.kind == P_SHOVEL) return &w;
  return nullptr;
}
inline void tick_shovel(float dt) {
  Walker *w = shoveller();
  if (!w && shovel_pending) {
    for (auto &s : walkers)
      if (!s.on) {
        s = Walker();
        s.on = true, s.kind = P_SHOVEL, s.x = 36, s.dir = 1, s.row = 0, s.coat = 1, s.skin = 0, s.hat = 0, s.speed = 4;
        s.action = 0;
        w = &s;
        break;
      }
    if (!w) {  // the street is full: make room
      walkers[5].on = false;
      return;
    }
    shovel_pending = false;
  }
  if (!w) return;
  Big &B = *big;
  // out of the bookshop to the right edge, back to the left edge, back in
  w->action += dt;
  bool toss = fmodf(w->action, 1.6f) > 1.1f;
  if (!toss) w->x += w->dir * w->speed * dt, w->phase += dt * 2;
  int xi = (int) w->x;
  for (int x = xi - 3; x <= xi + 3; x++)
    if (x >= 0 && x < W && B.walk_off[x] > 0) {
      float before = B.walk_off[x];
      B.walk_off[x] = 0;
      if (hashf(x, (int) t_s) < 0.3f && before > 0.3f) B.bank_off[x] += before * 0.1f;
    }
  static bool tossed = false;
  if (toss && !tossed && sv(D.walk) + 0.1f < 50) {
    for (int k = 0; k < 6; k++) particle(w->x + w->dir * 4, Y_WALK + 3, px::frange(-8, 8), px::frange(-40, -25), snow_col(), 0, 0.5f);
    tossed = true;
  }
  if (!toss) tossed = false;
  if (w->dir > 0 && w->x > W - 6) w->dir = -1;
  if (w->dir < 0 && w->x < 4) w->dir = 1, w->speed = 12, w->action = -999;  // done: walk back to the shop
  if (w->action < -900 && w->x >= 36) w->on = false;
}
inline void draw_shoveller() {
  Walker *w = shoveller();
  if (!w) return;
  int x = (int) w->x, y = Y_WALK + 5;
  bool toss = w->action > 0 && fmodf(w->action, 1.6f) > 1.1f;
  figure(x, y, 15, 1, 0, 0, w->dir > 0, (int) (w->phase * 2));
  uint16_t handle = C(0x8A6A3A), blade = C(0x3A6AC8);
  if (w->action < -900) return;
  if (toss) px::line(x, y - 9, x + w->dir * 2, y - 14, handle), rect(x + w->dir * 2 - 1, y - 16, 3, 2, blade);
  else px::line(x, y - 8, x + w->dir * 5, y - 1, handle), rect(x + w->dir * 5 - 1, y - 1, 3, 2, blade);
}

// ---- cars -------------------------------------------------------------------------------------------------------
static const uint32_t PAINT[8] = {0xB8BCC4, 0x2A2C30, 0x8A1E22, 0x2E4A7A, 0xE8E8EA, 0x4A5A4A, 0x7A6A5A, 0x3A6A8A};
inline void car_body(int x, int y, uint32_t paint, bool left, bool moving, float snow, float buried) {
  uint16_t p = CS(paint), pd = CS(paint, 0.72f), glass_c = CS(0x2A3440), tire = C(0x16181A), hub = CS(0x8A8E94);
  rect(x + 2, y - 10, 32, 1, CS(paint, 1.15f));  // shine along the shoulder
  bool covered = snow > 5;
  rect(x + 1, y - 10, 34, 6, p);
  rect(x, y - 8, 36, 4, p);
  rect(x, y - 4, 36, 1, pd);
  for (int j = 0; j < 6; j++) {  // cabin
    int xa = x + 9 - (j > 1 ? 1 : 0) - (j > 3 ? 1 : 0), xb = x + 27 + (j > 1 ? 1 : 0) + (j > 3 ? 1 : 0);
    rect(xa, y - 16 + j, xb - xa, 1, p);
  }
  uint16_t g = covered ? snow_col(0.95f) : glass_c;
  rect(x + 10, y - 15, 8, 4, g), rect(x + 19, y - 15, 8, 4, g);
  if (!covered && L.night < 0.4f) put(x + 11, y - 15, C(0x6A8098));
  for (int wx : {x + 7, x + 28}) {
    rect(wx - 3, y - 4, 6, 4, tire);
    rect(wx - 2, y - 5, 4, 1, tire);
    put(wx, y - 3, hub), put(wx - 1, y - 2, hub);
  }
  int fx = left ? x : x + 35, bx = left ? x + 35 : x;
  bool lights = moving && (L.night > 0.2f || L.snowing || L.raining || L.fog_front > 0.2f);
  put(fx, y - 8, lights ? px::hex(0xFFF4D0) : C(0xE8E4D0));
  put(bx, y - 8, lights ? px::hex(0xFF3020) : C(0x8A2020));
  if (lights) {
    glow(bx, y - 8, 4, 40, 4, 2);
    if (L.night > 0.2f)
      for (int i = 1; i < 40; i++)  // headlight beam along the road
        for (int j = -1 - i / 10; j <= 1 + i / 10; j++) {
          int a = (int) (36 * (1 - i / 40.0f));
          px::add_light(fx + (left ? -i : i), y - 7 + j + i / 8, a, a, a * 4 / 5);
        }
  }
  if (snow > 0.05f) {
    snow_cap(x + 9, 19, y - 16, std::min(8.0f, snow / 2.0f), x + 1);
    snow_cap(left ? x + 1 : x + 27, 8, y - 10, std::min(5.0f, snow / 2.8f), x + 2);
    snow_cap(left ? x + 27 : x + 1, 8, y - 10, std::min(5.0f, snow / 2.8f), x + 3);
  }
  if (buried > 0.3f) {  // the plow's windrow against the street side
    float h = std::min(11.0f, buried / 2.4f);
    uint16_t body = L.dirty ? bl(snow_col(), C(0x9A9488), 8) : snow_col();
    for (int i = -3; i < 39; i++) {
      float e = std::min(i + 3, 38 - i), hh = h * std::min(1.0f, e / 4.0f) * (0.85f + 0.3f * hashf(x + i, 71));
      int hi = (int) hh;
      if (hi > 0) rect(x + i, y + 1 - hi, 1, hi, body), put(x + i, y + 1 - hi, snow_col(1.05f));
    }
  }
}
enum { C_EMPTY, C_PARKED, C_ARRIVING, C_BRUSHING, C_LEAVING };
struct Car {
  int st = C_EMPTY;
  float x = 0, y = CAR_Y, snow = 0, buried = 0, t = 0;
  int paint = 0, slot = 0;
  bool left = true;
};
static const int SLOTS[3] = {4, 66, 184};
inline Car cars[3];
inline bool cars_seeded = false;
inline void seed_cars() {
  float h = L.hour;
  for (int i = 0; i < 3; i++) {
    Car &c = cars[i];
    c = Car();
    c.slot = SLOTS[i], c.x = SLOTS[i], c.paint = hash2(i, D.day) % 8, c.left = hash2(i, 7) & 1;
    bool there = hashf(i, D.day + (int) h) < (h < 7 || h > 20 ? 0.75f : 0.6f);
    if (there) c.st = C_PARKED, c.snow = sv(D.car) * hashf(i, 3) * 0.6f + sv(D.car) * 0.4f, c.buried = std::min(sv(D.bank), 30.0f) * hashf(i, 4);
  }
  cars_seeded = true;
}
struct Mover {
  bool on = false, plow = false;
  float x = 0, speed = 30, spray = 0;
  int paint = 0;
};
inline Mover mover;
inline float next_mover = 6;
inline bool plow_pending = false;
inline uint32_t plow_shown_ms = 0;
inline void tick_cars(float dt) {
  Big &B = *big;
  float h = L.hour, pv = sv(D.car);
  bool day = h >= 7 && h < 20;
  float leave_pm = day ? 0.07f : (h >= 20 && h < 23) ? 0.03f : 0.004f, arrive_pm = day ? 0.18f : (h >= 20 && h < 23) ? 0.06f : 0.01f;
  if (L.snow_rate > 1) leave_pm *= 0.4f, arrive_pm *= 0.4f;
  for (auto &c : cars) {
    c.t += dt;
    switch (c.st) {
      case C_EMPTY:
        if (!mover.on && !plow_pending && px::frand() < arrive_pm * dt / 60) {
          c.st = C_ARRIVING, c.x = W + 8, c.y = MOVE_Y, c.snow = 0, c.buried = 0, c.left = true, c.paint = px::rnd() % 8, c.t = 0;
        }
        break;
      case C_PARKED:
        c.snow = std::max(0.0f, c.snow + D.car.dv * dt / 3600);
        if (px::frand() < leave_pm * dt / 60 && !mover.on && !plow_pending) c.st = (c.snow > 1.5f || c.buried > 3) ? C_BRUSHING : C_LEAVING, c.t = 0;
        break;
      case C_BRUSHING:  // someone brushes the car off and digs it out
        c.snow = std::max(0.0f, c.snow - dt * 1.2f);
        c.buried = std::max(0.0f, c.buried - dt * 1.5f);
        if (((int) (c.t * 5)) % 2 == 0)
          particle(c.x + (c.left ? 30 : 6), CAR_Y - 16, px::frange(-25, 25), px::frange(-30, -10), snow_col(), 0, 0.6f);
        if (c.snow <= 0 && c.buried <= 0) c.st = C_LEAVING, c.t = 0;
        break;
      case C_LEAVING: {
        if (c.t < 0.05f) {  // leaves a bare patch and a gap in the bank
          for (int x = (int) c.x; x < (int) c.x + 36 && x < W; x++)
            if (x >= 0) B.park_off[x] = -pv, B.gap[x] = 0.85f;
        }
        float u = clampf(c.t / 1.6f, 0, 1);
        c.y = lerp(CAR_Y, MOVE_Y, u * u * (3 - 2 * u));
        c.x -= dt * (8 + 30 * u);
        c.left = true;
        if (c.x < -45) c.st = C_EMPTY, c.t = 0;
        break;
      }
      case C_ARRIVING: {
        float d = c.x - c.slot;
        c.x -= dt * std::max(6.0f, std::min(30.0f, d * 1.2f));
        c.y = d < 30 ? lerp(CAR_Y, MOVE_Y, clampf(d / 30, 0, 1)) : MOVE_Y;
        if (c.x <= c.slot + 0.5f) {
          c.x = c.slot, c.y = CAR_Y, c.st = C_PARKED, c.t = 0;
          for (int x = c.slot; x < c.slot + 36 && x < W; x++) B.park_off[x] = std::min(B.park_off[x], 0.0f);
        }
        break;
      }
    }
  }
  // through traffic and the plow, right to left
  bool busy = false;
  for (auto &c : cars) busy |= (c.st == C_LEAVING && c.x > -40) || c.st == C_ARRIVING;
  next_mover -= dt;
  if (!mover.on && !busy) {
    if (plow_pending) {
      mover = Mover();
      mover.on = mover.plow = true, mover.x = W + 4, mover.speed = 22;
      plow_pending = false;
      plow_shown_ms = esphome::millis();
    } else if (next_mover <= 0) {
      mover = Mover();
      mover.on = true, mover.x = W + 4, mover.paint = px::rnd() % 8;
      mover.speed = (sv(D.road) > 1 ? 20 : 34) * px::frange(0.85f, 1.15f);
      float gap = day ? px::frange(6, 22) : (h >= 20 || h < 1) ? px::frange(15, 50) : px::frange(40, 180);
      next_mover = gap * (L.snow_rate > 1 ? 1.8f : 1);
    }
  }
  if (!mover.on) return;
  mover.x -= mover.speed * dt;
  int front = (int) mover.x;
  if (mover.plow) {
    float rv = sv(D.road);
    for (int x = front - 2; x < front + 4; x++)
      if (x >= 0 && x < W) {
        float cleared = B.road_off[x];
        B.road_off[x] = 0, B.bank_off[x] = 0, B.gap[x] = 0, B.sanded[x] = 1;
        if (cleared > 0.5f && B.park_off[x] < 0) B.park_off[x] = 0;
        for (auto &c : cars)
          if (c.st == C_PARKED && x == (int) c.x + 18) c.buried += std::max(cleared, rv) * 0.8f + 1.0f;
        if (cleared > 0.3f && (x & 1))
          particle(x - 2, Y_LANE + 6, px::frange(-20, -6), px::frange(-55, -30), snow_col(), 0, 0.45f);
      }
    if ((frame_no & 3) == 0) particle(mover.x + 50, MOVE_Y - 8, px::frange(4, 16), px::frange(-6, 6), C(0x7A5A3A), 1, 0.4f);
  } else if (L.slush && sv(D.road) > 0.3f && (frame_no & 1))
    particle(mover.x + 30, MOVE_Y - 2, px::frange(10, 25), px::frange(-25, -10), slush_col(), 2, 0.4f);
  if (!mover.plow && sv(D.road) > 0.3f) ruts = std::min(1.0f, ruts + 0.08f * dt * mover.speed / 30);
  if (mover.x < -60) mover.on = false;
}
inline void plow_truck(int x, int y) {
  uint16_t o = CS(0xE87A1E, 1.1f), od = CS(0xB85A12, 1.1f), blk = C(0x1A1C1E), gl = CS(0x2A3440), steel = CS(0x8A8E94), tire = C(0x16181A);
  // blade, angled, with the snow rolling off it
  for (int j = 0; j < 9; j++) rect(x + j / 3, y - 10 + j, 3, 1, j < 2 ? steel : CS(0xD86A1A, 1.1f));
  float rv = sv(D.road) + big->road_off[std::max(0, std::min(W - 1, x + 4))];
  if (rv > 0.3f) {
    int hh = (int) std::min(8.0f, 2 + rv / 2);
    for (int j = 0; j < hh; j++) rect(x - 4 + j / 2, y - j - 1, 5 - j / 2, 1, snow_col(1 - j * 0.02f));
  }
  rect(x + 3, y - 7, 6, 3, blk);  // hitch
  // cab
  rect(x + 8, y - 20, 14, 15, o);
  rect(x + 10, y - 18, 6, 5, gl);
  rect(x + 8, y - 20, 14, 1, od);
  bool on = ((esphome::millis() / 350) & 1);
  put(x + 12, y - 22, on ? px::hex(0xFFB020) : C(0x8A5A10)), put(x + 18, y - 22, on ? C(0x8A5A10) : px::hex(0xFFB020));
  rect(x + 11, y - 21, 9, 1, blk);
  glow(x + (on ? 12 : 18), y - 22, L.night > 0.3f ? 22 : 8, 80, 52, 6);
  // dump body with sand
  rect(x + 23, y - 18, 28, 12, o);
  rect(x + 23, y - 18, 28, 1, od);
  for (int i = 0; i < 6; i++) rect(x + 25 + i * 4, y - 16, 1, 9, od);
  rect(x + 24, y - 19, 26, 1, C(0x7A5A3A));
  rect(x + 8, y - 6, 44, 2, blk);
  for (int wx : {x + 15, x + 38, x + 46}) rect(wx - 3, y - 5, 7, 5, tire), put(wx, y - 3, steel);
  if (L.night > 0.2f || L.snowing)
    for (int i = 1; i < 30; i++)
      for (int j = -1; j <= 1 + i / 12; j++) px::add_light(x - i, y - 9 + j + i / 6, (int) (34 * (1 - i / 30.0f)), (int) (34 * (1 - i / 30.0f)), 24);
}

// ---- falling weather -----------------------------------------------------------------------------------------------
inline void precip(float dt) {
  Big &B = *big;
  int n = 0;
  if (L.snowing) n = (int) clampf(30 + L.snow_rate * 95, 30, 260);
  float gust = L.wind_x * (1 + 0.35f * sinf(t_s * 0.7f) * clampf((L.gust - fabsf(L.wind_x)) / 20, 0, 1));
  uint16_t base = S(0xFFFFFF, 1.08f);
  for (int i = 0; i < n; i++) {
    Flake &f = B.flakes[i];
    if (f.z == 0 || f.z > 1.5f) f = {px::frange(0, W), px::frange(0, SH), px::frange(0.05f, 1), px::frange(0, 6.28f)};
    f.y += (9 + 14 * f.z) * dt;
    f.x += (gust * (0.45f + 0.75f * f.z) + sinf(t_s * 1.3f + f.ph) * 3) * dt;
    if (f.y > SH - 50 * (1 - f.z) || f.y > SH) f.y = -2, f.x = px::frange(-20, W + 20);
    if (f.x < -20) f.x += W + 40;
    if (f.x > W + 20) f.x -= W + 40;
    int x = (int) f.x, y = (int) f.y;
    uint16_t c = base;
    if (L.lamps)
      for (int lx : LAMPS) {
        int dx = x - lx, dy = y - 103;
        if (dx * dx + dy * dy < 900) c = px::hex(0xFFF0C8);
      }
    if (f.z < 0.35f) blend(x, y, c, 20);
    else if (f.z < 0.75f) put(x, y, c), blend(x + 1, y, c, 14);
    else put(x, y, c), put(x + 1, y, c), put(x, y + 1, c), blend(x + 1, y + 1, c, 18);
  }
  if (L.raining) {
    int m = (int) clampf(40 + L.rain_rate * 30, 40, 160);
    uint16_t rc = rgbi(L.fr + 30, L.fg + 34, L.fb + 40);
    float slant = clampf(L.wind_x / 120, -0.6f, 0.6f);
    for (int i = 0; i < m; i++) {
      Flake &f = B.flakes[(n + i) % 260];
      if (f.z == 0 || f.z > 2) f = {px::frange(-20, W + 20), px::frange(0, SH), 2.5f, 0};
      f.y += 150 * dt, f.x += 150 * dt * slant;
      if (f.y > SH) {
        if (px::frand() < 0.5f) put((int) f.x, px::irange(Y_PARK, SH - 1), px::hex(0xB0C0D0));  // a splash
        f.y = -6, f.x = px::frange(-20, W + 20);
      }
      for (int j = 0; j < 5; j++) blend((int) (f.x - j * slant), (int) f.y - j, rc, 12);
    }
  }
  // gusts lift snow off the roofs
  if (fabsf(L.wind_x) > 18 && sv(D.roof) > 1 && L.temp < -1 && (frame_no % 3) == 0) {
    int lx = L.wind_x > 0 ? px::irange(0, 160) : px::irange(80, 239);
    particle(lx, px::irange(34, 80), L.wind_x * 1.4f, -12, S(0xFFFFFF), 0, 0.8f);
  }
}
inline void fog_front() {
  if (L.fog_front < 0.05f) return;
  uint16_t fc = rgbi(L.fr, L.fg, L.fb);
  int k = (int) (L.fog_front * 10);
  for (int i = 0; i < W * SH; i++) px::buf[i] = bl(px::buf[i], fc, k);
}

// ---- strip ------------------------------------------------------------------------------------------------------
inline const char *compass(float deg) {
  static const char *N[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  return N[(int) floorf(fmodf(deg + 382.5f, 360.0f) / 45) & 7];
}
inline void clock_str(char *b, size_t n, float minutes) {
  int m = ((int) lroundf(minutes) % 1440 + 1440) % 1440, h = m / 60;
  snprintf(b, n, "%d:%02d%c", h % 12 == 0 ? 12 : h % 12, m % 60, h < 12 ? 'A' : 'P');
}
inline void fit(int x, int y, const char *s, uint16_t c, int x_max = W - 3) {
  char b[48];
  int n = std::max(0, std::min((int) sizeof b - 1, (x_max - x + 1) / 6));
  snprintf(b, n + 1, "%s", s);
  px::text(x, y, b, c);
}
inline int F(float c) { return (int) lroundf(c * 1.8f + 32); }
inline void inches(char *b, size_t n, float cm) {
  float in = cm / IN;
  if (in < 0.05f) snprintf(b, n, "0");
  else if (in < 10) snprintf(b, n, "%.1f", in);
  else snprintf(b, n, "%d", (int) lroundf(in));
}
inline void rate_str(char *b, size_t n) {
  char v[12];
  if (L.snowing) {
    float in = L.snow_rate / IN;
    if (in < 0.05f) snprintf(b, n, "FLURRIES");
    else snprintf(v, sizeof v, "%.1f", in), snprintf(b, n, "SNOW %s IN/H", v);
  } else if (L.raining) {
    float in = L.rain_rate / 25.4f;
    if (in < 0.01f) snprintf(b, n, "DRIZZLE");
    else snprintf(b, n, "RAIN %.2f IN/H", in);
  } else snprintf(b, n, "%s", L.cover > 0.85f ? "OVERCAST" : L.cover > 0.4f ? "CLOUDY" : L.night > 0.5f ? "CLEAR NIGHT" : "CLEAR");
}
inline void draw_strip() {
  px::rect(0, SH, W, H - SH, px::hex(0x0A121C));
  px::hline(0, SH, W, px::hex(0x22344A));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C), snowc = px::hex(0xDDEBFF), rainc = px::hex(0x7CC4FF);
  char b[64], t1[12], v1[12], v2[12];
  int y = SH + 4;
  bool stale = D.rx && esphome::millis() - D.rx > 2 * 3600000u;
  if (!D.have || stale) {
    px::text(3, y, "PORTLAND, MAINE", white);
    px::text(3, y + 10, D.rx ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  clock_str(t1, sizeof t1, now_minute());
  px::text(W - 3 - px::text_width(t1), y, t1, dim);
  px::text(3, y, "PORTLAND, MAINE", white);
  y += 10;
  rate_str(b, sizeof b);
  px::text(3, y, b, L.snowing ? snowc : L.raining ? rainc : white);
  if (!std::isnan(D.temp)) {
    snprintf(t1, sizeof t1, "%d*F", F(D.temp));
    px::text(W - 3 - px::text_width(t1), y, t1, D.temp <= 0 ? snowc : white);
  }
  y += 9;
  inches(v1, sizeof v1, nz(D.depth, 0));
  inches(v2, sizeof v2, nz(D.storm, 0));
  if (nz(D.storm, 0) > 0.05f) snprintf(b, sizeof b, "DEPTH %s IN  STORM %s IN", v1, v2);
  else snprintf(b, sizeof b, "DEPTH %s IN", v1);
  px::text(3, y, b, white);
  if (!std::isnan(D.wspd)) {
    snprintf(t1, sizeof t1, "%s %d", compass(nz(D.wdir, 0)), (int) lroundf(D.wspd * 2.237f));
    px::text(W - 3 - px::text_width(t1), y, t1, dim);
  }
  y += 9;
  inches(v1, sizeof v1, sv(D.road) + (plow_pending ? big->road_off[W / 2] : 0));
  inches(v2, sizeof v2, sv(D.walk));
  snprintf(b, sizeof b, "ROAD %s IN  WALK %s IN", v1, v2);
  px::text(3, y, b, dim);
  if (D.last_plow > 0 && now_unix() - D.last_plow < 12 * 3600) {
    float m = now_minute() - (float) (now_unix() - D.last_plow) / 60;
    clock_str(t1, sizeof t1, m);
    snprintf(b, sizeof b, "PLOW %s", t1);
    px::text(W - 3 - px::text_width(b), y, b, px::hex(0xFFB547));
  }
  y += 9;
  fit(3, y, "OPEN-METEO   PLOWS FOLLOW SNOWFALL", faint);
}

// ---- the last 24 hours and the next 12 -----------------------------------------------------------------------------
inline void draw_chart() {
  uint16_t bg = px::hex(0x0A121C), white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x42566C), grid = px::hex(0x1A2A3A);
  uint16_t snowc = px::hex(0xDDEBFF), rainc = px::hex(0x4A9CE8), tempc = px::hex(0xFF9A4A), depc = px::hex(0x8AD0FF), plowc = px::hex(0xFFB547);
  px::fill(bg);
  char b[64], t1[12], v1[12];
  px::text(3, 3, "PORTLAND, MAINE", white);
  clock_str(t1, sizeof t1, now_minute());
  px::text(W - 3 - px::text_width(t1), 3, t1, dim);
  px::text(3, 13, "LAST 24 HOURS AND NEXT 12", dim);
  const int X0 = 12, CW = 6, Y0 = 26, Y1 = 106;
  int n = std::min(D.nh, 36);
  px::rect(X0, Y0, n * CW, Y1 - Y0, grid);
  float smax = 1, rmax = 2, tmin = 1e9, tmax = -1e9, dmax = 5;
  for (int i = 0; i < n; i++) {
    if (D.h_snow[i] != NONE16) smax = std::max(smax, D.h_snow[i] / 10.0f);
    if (D.h_rain[i] != NONE16) rmax = std::max(rmax, D.h_rain[i] / 10.0f);
    if (D.h_temp[i] != NONE16) tmin = std::min(tmin, D.h_temp[i] / 10.0f), tmax = std::max(tmax, D.h_temp[i] / 10.0f);
    if (D.h_depth[i] != NONE16) dmax = std::max(dmax, (float) D.h_depth[i]);
  }
  if (tmin > tmax) tmin = -5, tmax = 5;
  tmin = std::min(tmin, -1.0f) - 1, tmax = std::max(tmax, 1.0f) + 1;
  int h = Y1 - Y0;
  int fy = Y1 - (int) ((0 - tmin) / (tmax - tmin) * h);
  for (int x = X0; x < X0 + n * CW; x += 3) px::put(x, fy, faint);  // freezing
  px::text(X0 + n * CW + 2, fy - 3, "32", faint);
  int now_i = 23;
  for (int i = 0; i < n; i++) {
    int x = X0 + i * CW;
    if (D.h_rain[i] != NONE16 && D.h_rain[i] > 0) {
      int bh = std::max(1, (int) (D.h_rain[i] / 10.0f / rmax * h * 0.6f));
      px::rect(x + 1, Y1 - bh, CW - 2, bh, rainc);
    }
    if (D.h_snow[i] != NONE16 && D.h_snow[i] > 0) {
      int bh = std::max(1, (int) (D.h_snow[i] / 10.0f / smax * h * 0.85f));
      px::rect(x + 1, Y1 - bh, CW - 2, bh, i > now_i ? px::hex(0x7A8A9C) : snowc);
    }
  }
  int px0 = -1, py0 = -1, dx0 = -1, dy0 = -1;
  for (int i = 0; i < n; i++) {
    int x = X0 + i * CW + CW / 2;
    if (D.h_temp[i] != NONE16) {
      int y = Y1 - (int) ((D.h_temp[i] / 10.0f - tmin) / (tmax - tmin) * h);
      if (px0 >= 0) px::line(px0, py0, x, y, tempc);
      px0 = x, py0 = y;
    }
    if (D.h_depth[i] != NONE16) {
      int y = Y1 - (int) (D.h_depth[i] / dmax * h * 0.9f);
      if (dx0 >= 0) px::line(dx0, dy0, x, y, depc);
      dx0 = x, dy0 = y;
    }
  }
  int nx = X0 + (int) ((now_i + fmodf(now_minute(), 60) / 60) * CW);
  for (int y = Y0; y < Y1; y += 2) px::put(nx, y, white);
  // plow times on the time axis
  for (int k = 0; k < D.n_plow; k++) {
    float i = (D.ev_plow[k] - D.h_start) / 60.0f;
    int x = X0 + (int) (i * CW);
    if (x >= X0 && x < X0 + n * CW) px::rect(x - 1, Y1 + 1, 3, 3, plowc);
  }
  px::text(X0, Y1 + 6, "-24H", faint);
  px::text_center(nx, Y1 + 6, "NOW", faint);
  px::text(X0 + n * CW - px::text_width("+12H"), Y1 + 6, "+12H", faint);
  int y = Y1 + 17;
  px::rect(3, y, 5, 5, snowc), px::text(10, y, "SNOW", dim);
  px::rect(44, y, 5, 5, rainc), px::text(51, y, "RAIN", dim);
  px::rect(85, y + 2, 5, 1, tempc), px::text(92, y, "TEMP", dim);
  px::rect(126, y + 2, 5, 1, depc), px::text(133, y, "DEPTH", dim);
  px::rect(172, y, 3, 3, plowc), px::text(178, y, "PLOW", dim);
  y += 12;
  char v2[12];
  inches(v1, sizeof v1, nz(D.fresh24, 0)), inches(v2, sizeof v2, nz(D.storm, 0));
  snprintf(b, sizeof b, "SNOW 24H %s IN  STORM %s IN", v1, v2);
  px::text(3, y, b, white);
  y += 10;
  inches(v1, sizeof v1, sv(D.roof)), inches(v2, sizeof v2, sv(D.car));
  snprintf(b, sizeof b, "ROOFS %s IN  CARS %s IN", v1, v2);
  px::text(3, y, b, dim);
  y += 9;
  char v3[12];
  inches(v1, sizeof v1, sv(D.walk)), inches(v2, sizeof v2, sv(D.road)), inches(v3, sizeof v3, sv(D.bank));
  snprintf(b, sizeof b, "WALK %s  ROAD %s  BANK %s IN", v1, v2, v3);
  px::text(3, y, b, dim);
  y += 11;
  auto times = [&](const char *label, const int16_t *ev, int cnt, uint16_t c) {
    std::string l = label;
    if (!cnt) l += " -";
    for (int k = std::max(0, cnt - 4); k < cnt; k++) {
      clock_str(t1, sizeof t1, ev[k]);
      l += " ", l += t1;
    }
    fit(3, y, l.c_str(), c);
    y += 9;
  };
  times("PLOWED TODAY", D.ev_plow, D.n_plow, plowc);
  times("SHOVELLED", D.ev_shovel, D.n_shovel, dim);
  y += 3;
  px::text(3, y, "NO LIVE PLOW POSITIONS ARE", faint);
  px::text(3, y + 9, "PUBLISHED FOR PORTLAND: PLOWING", faint);
  px::text(3, y + 18, "HERE FOLLOWS THE REAL SNOWFALL.", faint);
  px::text(3, y + 30, "WEATHER: OPEN-METEO", faint);
}

// ---- data, touch, frame --------------------------------------------------------------------------------------------
inline float fnum(const std::string &s) { return s.empty() ? NAN : strtof(s.c_str(), nullptr); }
inline int parse_csv(const std::string &csv, int16_t *out, int n, float scale = 1) {
  size_t p = 0;
  int k = 0;
  for (int i = 0; i < n; i++) out[i] = NONE16;
  while (k < n && p <= csv.size() && !csv.empty()) {
    size_t e = csv.find(',', p);
    if (e == std::string::npos) e = csv.size();
    if (e > p) out[k] = (int16_t) lroundf(strtof(csv.c_str() + p, nullptr) * scale);
    k++;
    p = e + 1;
    if (e == csv.size()) break;
  }
  return k;
}
inline double seen_plow = 0, seen_shovel = 0;
inline void update(const std::string &data) {
  static std::string f[48];
  size_t pos = 0;
  bool got = false;
  float old_road = sv(D.road), old_walk = sv(D.walk), old_bank = sv(D.bank);
  bool first = !D.have;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 48);
    if (n >= 45 && f[0] == "s") {
      D.unix = strtod(f[1].c_str(), nullptr), D.now_min = nz(fnum(f[2]), 720);
      D.month = atoi(f[3].c_str()), D.day = atoi(f[4].c_str()), D.dow = atoi(f[5].c_str());
      D.sun_el = nz(fnum(f[6]), 30), D.sun_az = nz(fnum(f[7]), 180), D.moon_el = nz(fnum(f[8]), -10), D.moon_az = nz(fnum(f[9]), 0);
      D.moon_phase = nz(fnum(f[10]), 0.5f), D.rise = fnum(f[11]), D.set = fnum(f[12]);
      D.temp = fnum(f[13]), D.feels = fnum(f[14]), D.rh = fnum(f[15]), D.cloud = fnum(f[16]), D.wcode = fnum(f[17]);
      D.wspd = fnum(f[18]), D.gust = fnum(f[19]), D.wdir = fnum(f[20]), D.vis = fnum(f[21]), D.precip = fnum(f[22]);
      D.rain = fnum(f[23]), D.snow = fnum(f[24]), D.depth = fnum(f[25]);
      Surf *s[5] = {&D.roof, &D.car, &D.walk, &D.road, &D.bank};
      for (int k = 0; k < 5; k++) s[k]->v = nz(fnum(f[26 + k * 2]), 0), s[k]->dv = nz(fnum(f[27 + k * 2]), 0);
      D.slush = atoi(f[36].c_str()), D.icicles = atoi(f[37].c_str()), D.fresh24 = fnum(f[38]), D.storm = fnum(f[39]);
      D.last_plow = strtod(f[40].c_str(), nullptr), D.last_shovel = strtod(f[41].c_str(), nullptr);
      D.plows24 = atoi(f[42].c_str()), D.wet = atoi(f[43].c_str()), D.holiday = atoi(f[44].c_str());
      D.rx = esphome::millis();
      got = true;
    } else if (n >= 6 && f[0] == "h") {
      D.h_start = nz(fnum(f[1]), 0);
      D.nh = parse_csv(f[2], D.h_snow, NH);
      parse_csv(f[3], D.h_rain, NH, 10);
      parse_csv(f[4], D.h_temp, NH);
      parse_csv(f[5], D.h_depth, NH);
    } else if (n >= 1 && f[0] == "ev") {
      int16_t tmp[24];
      D.n_plow = n > 1 && !f[1].empty() ? parse_csv(f[1], tmp, 24) : 0;
      memcpy(D.ev_plow, tmp, sizeof tmp);
      D.n_shovel = n > 2 && !f[2].empty() ? parse_csv(f[2], tmp, 24) : 0;
      memcpy(D.ev_shovel, tmp, sizeof tmp);
    }
  }
  if (!got) return;
  D.have = true;
  if (!big) {
    seen_plow = D.last_plow, seen_shovel = D.last_shovel;
    return;
  }
  Big &B = *big;
  // a plow or a shovelling the screen hasn't shown yet: keep the old depth until it passes
  if (D.last_plow > seen_plow) {
    if (D.unix - D.last_plow < 1800) {
      plow_pending = true;
      if (!first)
        for (int x = 0; x < W; x++) B.road_off[x] += std::max(0.0f, old_road - sv(D.road)), B.bank_off[x] += std::min(0.0f, old_bank - sv(D.bank));
    }
    seen_plow = D.last_plow;
  }
  if (D.last_shovel > seen_shovel) {
    if (D.unix - D.last_shovel < 1800) {
      shovel_pending = true;
      if (!first)
        for (int x = 0; x < W; x++) B.walk_off[x] += std::max(0.0f, old_walk - sv(D.walk));
    }
    seen_shovel = D.last_shovel;
  }
  update_look();
  if (first) cars_seeded = false;
}
inline void handle_touch() {
  px::Event e = px::poll();
  if (view == 1 && esphome::millis() - view_ms > 90000) view = 0;
  if (e == px::NONE || e == px::HOLD) return;
  if (view == 0 && (e == px::TAP || e == px::SWIPE_UP)) view = 1, view_ms = esphome::millis();
  else if (view == 1 && (e == px::TAP || e == px::SWIPE_DOWN)) view = 0;
}

inline bool want_start = false, ready = false;
inline void init() { want_start = true; }
inline bool start() {
  auto ps = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); };
  if (!sky) sky = (uint16_t *) ps(W * SKY_H * 2);
  if (!stat) stat = (uint16_t *) ps(W * SH * 2);
  if (!cloud_tile) cloud_tile = (uint8_t *) ps(256 * 64);
  if (!big) {
    big = (Big *) ps(sizeof(Big));
    if (big) memset(big, 0, sizeof(Big));
  }
  if (!sky || !stat || !cloud_tile || !big) return false;
  make_clouds();
  nseg = 0;
  grow(0, 0, -PI / 2 - 0.08f, 12, 0);
  if (D.have) seen_plow = D.last_plow, seen_shovel = D.last_shovel;
  update_look();
  last_ms = esphome::millis();
  return true;
}

inline uint32_t stat_us = 0, stat_max = 0, stat_n = 0, stat_at = 0;

inline void relax(float dt) {
  Big &B = *big;
  float k = dt / 900, k2 = dt / 2400;
  bool plowing = plow_pending || (mover.on && mover.plow);
  bool shovelling = shovel_pending || shoveller();
  float rate = std::max(0.0f, L.snow_rate);
  for (int x = 0; x < W; x++) {
    if (!plowing) B.road_off[x] -= B.road_off[x] * k, B.bank_off[x] -= B.bank_off[x] * k;
    if (!shovelling) B.walk_off[x] -= B.walk_off[x] * k;
    B.park_off[x] -= B.park_off[x] * k2;
    B.gap[x] -= B.gap[x] * k2;
    if (B.trod[x] && (rate > 0.2f || sv(D.walk) < 0.3f) && px::frand() < dt * (0.05f + rate * 0.2f)) B.trod[x]--;  // fresh snow fills the track
    if (B.sanded[x] && rate > 0.3f && px::frand() < dt * 0.002f) B.sanded[x] = 0;
  }
  if (rate > 0.2f) ruts = std::max(0.0f, ruts - dt * rate / 2400);
  if (sv(D.road) < 0.3f) ruts = 0;
  if (mover.on && mover.plow) ruts = 0;
}
inline void draw_scene(float dt) {
  if (frame_no % 750 == 0) update_look();
  cloud_x += dt * (0.4f + std::min(fabsf(L.wind_x), 40.0f) * 0.03f);
  if (frame_no % 6 == 0) build_sky();
  if (stat_dirty) build_stat();
  for (int i = 0; i < W * SKY_H; i++) px::buf[i] = stat[i] == KEY ? sky[i] : stat[i];
  memcpy(px::buf + W * SKY_H, stat + W * SKY_H, W * (SH - SKY_H) * 2);
  if (!cars_seeded && D.have) seed_cars();
  relax(dt);
  flower_boxes();
  roof_snow();
  string_lights();
  if (L.wet && !L.slush) {  // a wet street is darker
    for (int y = Y_PARK; y < SH; y++)
      for (int x = 0; x < W; x++) px::buf[y * W + x] = bl(px::buf[y * W + x], 0x0000, 7);
  }
  ground_snow();
  spill_and_reflections();
  cafe_table();
  bench(196);
  tick_walkers(dt);
  tick_shovel(dt);
  for (auto &w : walkers)
    if (w.on && w.row == 0 && w.kind != P_SHOVEL) draw_walker(w);
  draw_shoveller();
  tree();
  mailbox(56);
  hydrant(152);
  for (int x : LAMPS) lamp(x);
  for (auto &w : walkers)
    if (w.on && w.row == 1 && w.kind != P_SHOVEL) draw_walker(w);
  tick_cars(dt);
  for (auto &c : cars)
    if (c.st != C_EMPTY && c.y < CAR_Y + 4) {
      car_body((int) c.x, (int) c.y, PAINT[c.paint], c.left, c.st != C_PARKED && c.st != C_BRUSHING, c.snow, c.st == C_PARKED || c.st == C_BRUSHING ? c.buried : 0);
      if (c.st == C_BRUSHING) {
        int bx = (int) c.x + (c.left ? 38 : -3);
        figure(bx, CAR_Y + 1, 15, 3, 1, 2, !c.left, (int) (t_s * 3));
        px::line(bx, CAR_Y - 9, bx + (c.left ? -4 : 4), CAR_Y - 15 - ((int) (t_s * 6) & 1), C(0x2E5E9E));
      }
    }
  for (auto &c : cars)
    if (c.st != C_EMPTY && c.y >= CAR_Y + 4) car_body((int) c.x, (int) c.y, PAINT[c.paint], true, true, c.snow, 0);
  if (mover.on) {
    if (mover.plow) plow_truck((int) mover.x, MOVE_Y);
    else car_body((int) mover.x, MOVE_Y, PAINT[mover.paint], true, true, L.snowing ? std::min(3.0f, L.snow_rate) : 0, 0);
  }
  tick_particles(dt);
  precip(dt);
  fog_front();
  lamp_glow();
  draw_strip();
}

inline void frame() {
  if (!ready) {
    if (!want_start || !px::buf || esphome::millis() < 1500 || frame_no++ % 25) return;
    if (!(ready = start())) return;
  }
  uint32_t t0 = esphome::micros();
  uint32_t now = esphome::millis();
  float dt = clampf((now - last_ms) / 1000.0f, 0.0f, 0.25f);
  last_ms = now;
  frame_no++;
  t_s += dt;
  handle_touch();
  static int shown = -1;
  if (view == 1) {
    if (frame_no % 12 == 0 || shown != 1) draw_chart();
  } else draw_scene(dt);
  shown = view;
  px::present();
  uint32_t us = esphome::micros() - t0;
  stat_us += us, stat_n++;
  if (us > stat_max) stat_max = us;
  if (now - stat_at > 60000) {
    if (stat_n) ESP_LOGI("snowday", "frame avg %u us, max %u us (%u frames)", (unsigned) (stat_us / stat_n), (unsigned) stat_max, (unsigned) stat_n);
    stat_us = stat_max = stat_n = 0;
    stat_at = now;
  }
}

}  // namespace snowday

#pragma GCC pop_options
