// Beach Day: Old Orchard Beach, Maine, right now, seen from up the beach toward the Pier - and four other beaches.
// Still camera on the sand. The Pier stands on its pilings with its shops, Palace Playland's Ferris wheel turns
// and lights up on summer evenings (still and dark off-season), motels run along the dunes. The waterline stands
// where the tide is: wide wet sand at low water, a narrow strip at high. The crowd follows the readings: umbrellas,
// towels and chairs fill in with the beach day score; swimmers go in only when the water is warm enough; kids
// build sandcastles that the rising tide washes away; surfers sit outside when there is swell; kites fly when it
// blows; a gull steals a fry now and then. The lifeguard chair flies the rip current flag (green low, yellow
// moderate, red high). Fog fades the far end, a thunderstorm clears the sand, fireworks go up over the Pier on
// summer Thursday nights and July 4. In winter: snow above the tide line, one person walking a dog, sea smoke on
// arctic mornings. Other beaches: Higgins (surfers, the old shipwreck ribs at low tide), Ogunquit (high dunes),
// Hampton NH (seawall and boardwalk), Waikiki (Diamond Head, palms, hotels, outrigger).
// Strip: name and local time, beach day score, rip risk, air, water, UV, wind, surf, tide and next high / low.
// Touch: tap or swipe sideways for the next / previous beach; swipe up for today's hours (score bars and the tide
// curve); swipe down goes back.
// Drawn at 240x240, shown at 2x through pixels.h (no LVGL). Data from companion/sensecap/beachday.py through the
// set_beachday action, one message for the sky line and one per beach:
//   sky  unix_time moon_phase
//   b    id name kind lat lon now_min dow month day atmp feels wtmp wtsrc cloud wcode wspd gst wdir precip vis uv
//        snow_cm wvht wper wvsrc swell_m swell_s tide_m rate next1 next1_min next1_m next2 next2_min next2_m
//        low_all high_all rip rip_src score crowd wheel fireworks sun_el sun_az moon_el moon_az sunrise sunset
//   hs   id s,s,...          score x10 per hour of today
//   ht   id step_min cm,...  tide curve from local midnight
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

namespace beachday {

static_assert(px::W == 240 && px::H == 240, "beachday.h must be included before pixels.h");

static const int W = 240, H = 240, SH = 190, HZ = 78, VPX = 120, GR = SH - HZ;
static const float PI = 3.14159265f, TWO_PI = 6.2831853f, FT = 3.28084f;
static const int NCURVE = 97, NSLOT = 60;
static const int16_t NONE16 = -32768;
static const uint16_t KEY = 0x0020;  // sky shows through here

struct Beach {
  std::string id, name, rip_src;
  char kind = 'O', n1 = 0, n2 = 0, rip = 'L', wtsrc = 'B', wvsrc = 'B';
  int dow = 0, month = 7, day = 1, wheel = 0, fw = 0;
  float lat = 0, lon = 0, now_min = NAN, atmp = NAN, feels = NAN, wtmp = NAN, cloud = NAN, wcode = NAN, wspd = NAN,
        gst = NAN, wdir = NAN, precip = NAN, vis = NAN, uv = NAN, snow = NAN, wvht = NAN, wper = NAN, swh = NAN,
        swp = NAN, tide = NAN, rate = NAN, n1min = NAN, n1h = NAN, n2min = NAN, n2h = NAN, lo_all = NAN, hi_all = NAN,
        score = NAN, crowd = NAN, sun_el = NAN, sun_az = NAN, moon_el = NAN, moon_az = NAN, rise = NAN, set = NAN;
  int16_t hs[24], ht[NCURVE];
  int step = 15;
  uint32_t rx = 0;
  Beach() {
    for (auto &v : hs) v = NONE16;
    for (auto &v : ht) v = NONE16;
  }
};
inline std::vector<Beach> beaches;
inline std::string sel_id = "oob";
inline float moon_phase = 0.5f;
inline uint32_t rx_ms = 0;
inline int view = 0;  // 0 beach, 1 today's hours

// ---- look: everything the scene needs, derived from the selected beach -----------------------------------------
struct Look {
  char kind = 'O';
  float ar = 1, ag = 1, ab = 1;             // ambient light
  int zr = 60, zg = 134, zb = 220, hr = 174, hg = 214, hb = 242;  // sky zenith, horizon
  int fr = 200, fg = 205, fb = 210;         // fog colour
  float sun_el = 40, sun_x = -99, sun_y = -99, moon_x = -99, moon_y = -99, moon_el = -10;
  float night = 0, low_sun = 0, cover = 0.2f, fog = 0, wind = 3, wave = 0.5f, period = 8;
  bool storm = false, rain = false, snowing = false, snow = false, smoke = false, summer = true, cold = false;
  float f = 0.5f, f_wet = 0.6f;             // tide now and the wet-sand line, 0 low .. 1 high
  float crowd = 0, swim = 0;
  int surfers = 0, kites = 0, wheel = 0, fw = 0, month = 7;
  uint16_t sea_far = 0, sea_near = 0, sheen = 0;
};
inline Look look;
inline uint16_t *sky = nullptr, *sky_back = nullptr, *stat = nullptr;
inline uint8_t *over = nullptr, *cloud_tile = nullptr;
inline uint8_t cloud_cdf[256];
inline float PW[SH];                         // depth curve per ground row
inline int16_t xs_row[SH], xh_row[SH], xd_row[SH];
inline uint16_t wrow[SH];
inline uint8_t fog_row[SH];
inline bool stat_dirty = true, sky_first = true;
inline int sky_part = 0, stat_xs = -999;
inline float cloud_x = 0, t_s = 0;
inline uint32_t last_ms = 0, frame_no = 0;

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
// a with k/32 of b
inline uint16_t bl(uint16_t a, uint16_t b, int k) {
  uint32_t rb = (((a & 0xF81F) * (32 - k) + (b & 0xF81F) * k) >> 5) & 0xF81F;
  uint32_t g = (((a & 0x07E0) * (32 - k) + (b & 0x07E0) * k) >> 5) & 0x07E0;
  return (uint16_t) (rb | g);
}
inline void blend(int x, int y, uint16_t c, int k) {
  if (x >= 0 && y >= 0 && x < W && y < SH) px::buf[y * W + x] = bl(px::buf[y * W + x], c, k);
}
// A scene colour lit by the hour.
inline uint16_t C(uint32_t hex, float k = 1) {
  return rgbi((int) (((hex >> 16) & 255) * look.ar * k), (int) (((hex >> 8) & 255) * look.ag * k), (int) ((hex & 255) * look.ab * k));
}
inline uint16_t CM(uint32_t a, uint32_t b, float t, float k = 1) {  // mix of two hex colours, lit
  float r = lerp((a >> 16) & 255, (b >> 16) & 255, t), g = lerp((a >> 8) & 255, (b >> 8) & 255, t), bb = lerp(a & 255, b & 255, t);
  return rgbi((int) (r * look.ar * k), (int) (g * look.ag * k), (int) (bb * look.ab * k));
}
inline void glow(int cx, int cy, int rad, int r, int g, int b) {
  for (int j = -rad; j <= rad; j++)
    for (int i = -rad; i <= rad; i++) {
      int d2 = i * i + j * j;
      if (d2 > rad * rad || cy + j >= SH) continue;
      float k = 1 - sqrtf((float) d2) / rad;
      k *= k;
      px::add_light(cx + i, cy + j, (int) (r * k), (int) (g * k), (int) (b * k));
    }
}
inline Beach *selected() {
  for (auto &b : beaches)
    if (b.id == sel_id) return &b;
  return beaches.empty() ? nullptr : &beaches[0];
}
inline float tof(int y) { return (y - HZ) / (float) GR; }
inline int yof(float t) { return HZ + (int) lroundf(t * GR); }
inline float shore_x(int y, float f) { return VPX + (10 + 85 * f - VPX) * PW[std::max(HZ, std::min(SH - 1, y))]; }
inline float dune_x(int y) { return VPX + 8 + (215 - VPX - 8) * tof(y); }
inline float size_at(float t) { return 4 + 24 * t; }  // a standing person, px

inline void make_clouds() {
  static float acc[256];
  uint32_t hist[256] = {0};
  for (int y = 0; y < 64; y++) {
    for (int x = 0; x < 256; x++) acc[x] = 0;
    float a = 0.5f;
    for (int o = 0; o < 4; o++) {
      int sx = 64 >> o, sy = 16 >> o, nx = 256 / sx, ny = 64 / std::max(1, sy);
      if (sy < 1) sy = 1;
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

// ---- readings -> look ------------------------------------------------------------------------------------------
inline float now_minute(Beach *b) { return nz(b->now_min, 720) + (esphome::millis() - b->rx) / 60000.0f; }
inline float tide_now(Beach *b) { return nz(b->tide, 1) + nz(b->rate, 0) * (esphome::millis() - b->rx) / 3600000.0f; }
inline float heading(char kind) {
  return kind == 'O' ? 215 : kind == 'H' ? 250 : kind == 'G' ? 195 : kind == 'N' ? 190 : 125;
}
inline bool sky_xy(float el, float az, float &x, float &y) {
  float d = fmodf(az - heading(look.kind) + 540, 360) - 180;
  if (look.kind == 'W') d = -d;  // the Waikiki scene is mirrored at the end
  x = W / 2 + d * 3.43f, y = HZ - el * 3.43f;
  return x > -12 && x < W + 12 && y > -12 && y < HZ + 6;
}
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
inline void update_look() {
  Beach *b = selected();
  Look &L = look;
  L.kind = b ? b->kind : 'O';
  float el = b ? nz(b->sun_el, 30) : 30, cloud = b ? nz(b->cloud, 20) : 20, wcode = b ? nz(b->wcode, 0) : 0;
  L.sun_el = el;
  L.month = b ? b->month : 7;
  L.cover = cloud / 100;
  L.storm = wcode >= 95;
  L.rain = (wcode >= 51 && wcode <= 67) || (wcode >= 80 && wcode <= 82) || L.storm;
  L.snowing = (wcode >= 71 && wcode <= 77) || wcode == 85 || wcode == 86;
  L.snow = b && nz(b->snow, 0) >= 1;
  float vis = b ? nz(b->vis, 20000) : 20000;
  if (wcode == 45 || wcode == 48) vis = std::min(vis, 600.0f);
  L.fog = 1 - smooth(150, 9000, vis);
  if (L.rain || L.snowing) L.fog = std::max(L.fog, 0.3f);
  L.wind = b ? nz(b->wspd, 3) : 3;
  L.wave = b ? nz(b->wvht, 0.5f) : 0.5f;
  L.period = clampf(b ? nz(b->wper, 8) : 8, 6, 14);
  L.cold = b && nz(b->feels, 20) < 13;
  L.summer = L.kind == 'W' || (L.month >= 6 && L.month <= 9);
  L.smoke = b && nz(b->atmp, 10) < -11 && nz(b->wtmp, 5) - nz(b->atmp, 10) > 13 && el < 25 && !L.rain;
  // sky and ambient light from the sun's height
  int n = sizeof SKYK / sizeof SKYK[0], i = 0;
  while (i < n - 2 && el > SKYK[i + 1].el) i++;
  float t = clampf((el - SKYK[i].el) / (SKYK[i + 1].el - SKYK[i].el), 0, 1);
  auto ch = [&](uint32_t a, uint32_t c, int sh) { return lerp((a >> sh) & 255, (c >> sh) & 255, t); };
  float zr = ch(SKYK[i].zen, SKYK[i + 1].zen, 16), zg = ch(SKYK[i].zen, SKYK[i + 1].zen, 8), zb = ch(SKYK[i].zen, SKYK[i + 1].zen, 0);
  float hr = ch(SKYK[i].hor, SKYK[i + 1].hor, 16), hg = ch(SKYK[i].hor, SKYK[i + 1].hor, 8), hb = ch(SKYK[i].hor, SKYK[i + 1].hor, 0);
  L.ar = lerp(SKYK[i].r, SKYK[i + 1].r, t), L.ag = lerp(SKYK[i].g, SKYK[i + 1].g, t), L.ab = lerp(SKYK[i].b, SKYK[i + 1].b, t);
  L.night = 1 - smooth(-9, -2, el);
  L.low_sun = smooth(-6, 1, el) * (1 - smooth(4, 14, el));
  // overcast greys the sky and flattens the light; a storm darkens both
  float oc = L.cover * L.cover * 0.85f, dark = L.storm ? 0.5f : (L.rain ? 0.75f : 1);
  float zl = (zr + zg + zb) / 3 * 0.9f, hl = (hr + hg + hb) / 3 * 0.92f;
  L.zr = (int) (lerp(zr, zl, oc) * dark), L.zg = (int) (lerp(zg, zl * 1.02f, oc) * dark), L.zb = (int) (lerp(zb, zl * 1.08f, oc) * dark);
  L.hr = (int) (lerp(hr, hl, oc) * dark), L.hg = (int) (lerp(hg, hl * 1.02f, oc) * dark), L.hb = (int) (lerp(hb, hl * 1.06f, oc) * dark);
  float al = (L.ar + L.ag + L.ab) / 3, k = (1 - 0.22f * L.cover) * (L.storm ? 0.62f : 1);
  L.ar = lerp(L.ar, al, oc) * k, L.ag = lerp(L.ag, al, oc) * k, L.ab = lerp(L.ab, al * 1.04f, oc) * k;
  L.ar = floorf(L.ar * 40) / 40, L.ag = floorf(L.ag * 40) / 40, L.ab = floorf(L.ab * 40) / 40;
  L.fr = (L.hr * 2 + L.zr + 150 * (1 - L.night)) / 4 + 12, L.fg = (L.hg * 2 + L.zg + 155 * (1 - L.night)) / 4 + 12;
  L.fb = (L.hb * 2 + L.zb + 160 * (1 - L.night)) / 4 + 14;
  L.sun_x = L.sun_y = L.moon_x = L.moon_y = -99;
  if (b && !std::isnan(b->sun_az)) sky_xy(el, b->sun_az, L.sun_x, L.sun_y);
  L.moon_el = b ? nz(b->moon_el, -10) : -10;
  if (b && !std::isnan(b->moon_az) && L.moon_el > 0) sky_xy(L.moon_el, b->moon_az, L.moon_x, L.moon_y);
  // sea
  bool winter = L.kind != 'W' && (L.month >= 11 || L.month <= 3);
  uint32_t far_hex = L.kind == 'W' ? 0x1C6CB4 : winter ? 0x1F4460 : 0x285C82, near_hex = L.kind == 'W' ? 0x48D2C2 : winter ? 0x5C8688 : 0x5E9E98;
  auto sea = [&](uint32_t hex, float sk) {
    float lum = (L.ar + L.ag + L.ab) / 3;  // the sea keeps its own colour under a warm sun
    float r = lerp(((hex >> 16) & 255) * lerp(L.ar, lum, 0.7f), (L.hr + L.zr) / 2, sk), g = lerp(((hex >> 8) & 255) * lerp(L.ag, lum, 0.7f), (L.hg + L.zg) / 2, sk),
          bb = lerp((hex & 255) * lerp(L.ab, lum, 0.7f), (L.hb + L.zb) / 2, sk);
    return rgbi((int) r, (int) g, (int) bb);
  };
  float sk = 0.15f + 0.3f * L.cover;
  L.sea_far = sea(far_hex, sk + 0.12f + 0.15f * L.low_sun), L.sea_near = sea(near_hex, sk * 0.6f);
  for (int y = HZ; y < SH; y++) wrow[y] = px::mix(L.sea_far, L.sea_near, powf(tof(y), 0.7f));
  L.sheen = rgbi((L.hr * 3 + L.zr) / 4, (L.hg * 3 + L.zg) / 4, (L.hb * 3 + L.zb) / 4);
  // fog per row: thick at the far end, thin at your feet
  for (int y = 0; y < SH; y++) {
    float d = y < HZ ? 0.75f + 0.25f * y / HZ : 1 - 0.85f * powf(tof(y), 0.6f);
    fog_row[y] = (uint8_t) clampf(L.fog * d * 34, 0, 31);
  }
  // people
  L.crowd = b ? nz(b->crowd, 0) / 100 : 0;
  L.fw = b ? b->fw : 0, L.wheel = b ? b->wheel : 0;
  if (L.fw) L.crowd = std::max(L.crowd, 0.5f);
  if (L.storm) L.crowd = 0;
  float wt = b ? nz(b->wtmp, 10) : 10;
  L.swim = smooth(14.5f, 20, wt);
  bool day = el > -3;
  bool swell = L.wave >= 0.6f && L.period >= 6 && day && !L.storm;
  L.surfers = !swell ? 0 : L.kind == 'H' ? 5 : L.kind == 'W' ? 4 : 2;
  L.kites = (L.wind >= 5.5f && day && !L.rain && L.crowd > 0.04f) ? 1 + (L.crowd > 0.3f) + (L.wind > 8) : 0;
  static uint32_t sig = 0;  // repaint the still layer only when its light or contents change
  uint32_t ns = hash2((int) (L.ar * 40) + (int) (L.ag * 40) * 64 + (int) (L.ab * 40) * 4096, L.kind + L.snow * 256 + (L.night > 0.35f) * 512 + L.month * 1024) ^ L.sheen;
  if (ns != sig) sig = ns, stat_dirty = true;
}
inline void set_level() {
  Beach *b = selected();
  float f = 0.5f, fw = 0.62f;
  if (b && !std::isnan(b->tide) && !std::isnan(b->lo_all) && b->hi_all > b->lo_all) {
    float span = b->hi_all - b->lo_all;
    f = clampf((tide_now(b) - b->lo_all) / span, 0, 1);
    fw = f + 0.03f;
    float nm = now_minute(b);  // the last high leaves the sand wet
    for (int i = 0; i < NCURVE; i++) {
      float m = i * b->step;
      if (b->ht[i] == NONE16 || m > nm || m < nm - 400) continue;
      fw = std::max(fw, (b->ht[i] / 100.0f - b->lo_all) / span);
    }
    if (nm < 400 && nz(b->rate, 0) < 0 && !std::isnan(b->n2h)) fw = std::max(fw, (std::max(b->n1h, b->n2h) - b->lo_all) / span - 0.03f);
  }
  look.f = f, look.f_wet = clampf(fw, 0, 1.04f);
}

// ---- sky -------------------------------------------------------------------------------------------------------
inline void build_sky_rows(int ya, int yb) {
  const Look &L = look;
  int thr = cloud_cdf[(int) clampf((1 - L.cover * 0.97f) * 255, 0, 255)];
  if (L.cover < 0.03f) thr = 256;
  float warm = L.low_sun * (1 - L.cover * 0.7f);
  int cr = (int) (255 * std::min(1.0f, L.ar + 0.12f)), cg = (int) (255 * std::min(1.0f, L.ag + 0.12f)), cb = (int) (255 * std::min(1.0f, L.ab + 0.14f));
  if (L.night > 0.5f) cr = (int) (L.zr * 1.6f + 22), cg = (int) (L.zg * 1.6f + 24), cb = (int) (L.zb * 1.5f + 30);
  cr = (int) lerp(cr, 255, warm * 0.3f), cg = (int) lerp(cg, 170, warm * 0.45f), cb = (int) lerp(cb, 130, warm * 0.5f);
  float thick = 0.35f + 0.5f * L.cover + (L.storm ? 0.25f : 0);
  int cx = (int) cloud_x;
  for (int y = ya; y < yb; y++) {
    float v = (float) y / HZ, vv = powf(v, 1.5f);
    float r0 = lerp(L.zr, L.hr, vv), g0 = lerp(L.zg, L.hg, vv), b0 = lerp(L.zb, L.hb, vv);
    int ty = (int) (63.0f * (HZ - y) / (HZ - y + 26.0f) * 1.33f) & 63;
    float sxs = 0.55f + 0.9f * (HZ - y) / HZ;  // clouds shrink toward the horizon
    for (int x = 0; x < W; x++) {
      float r = r0, g = g0, b = b0;
      if (warm > 0.02f && L.sun_x > -90) {  // glow around a low sun
        float d = fabsf(x - L.sun_x) / 150.0f, k = clampf(1 - d, 0, 1);
        k = k * k * warm * (0.35f + 0.65f * vv);
        r = lerp(r, 255, k * 0.75f), g = lerp(g, 150, k * 0.55f), b = lerp(b, 70, k * 0.5f);
      }
      if (L.night > 0.4f && (hash2(x, y) % 157) == 0) {  // stars
        int s = 60 + (hash2(y, x) & 127);
        float k = L.night * (1 - L.fog) * (1 - vv * 0.7f);
        r += s * k, g += s * k, b += s * k;
      }
      float dx = x - L.sun_x, dy = y - L.sun_y, d2 = dx * dx + dy * dy;
      if (L.sun_el > -1.5f && d2 < 600) {
        if (d2 < 30) r = 255, g = lerp(250, 200, L.low_sun), b = lerp(225, 110, L.low_sun);
        else {
          float k = 1 - sqrtf(d2) / 24.5f;
          k *= k * 0.8f;
          r = lerp(r, 255, k), g = lerp(g, 235, k), b = lerp(b, 190, k);
        }
      }
      dx = x - L.moon_x, dy = y - L.moon_y, d2 = dx * dx + dy * dy;
      if (L.moon_x > -90 && d2 < 24) {
        float px_ = dx + cosf(moon_phase * TWO_PI) * 4.7f * (moon_phase < 0.5f ? -1 : 1);
        bool lit = moon_phase > 0.47f && moon_phase < 0.53f ? true : (moon_phase < 0.5f ? dx > 0 : dx < 0) ? (fabsf(moon_phase - 0.5f) < 0.25f || px_ * px_ + dy * dy > 24)
                                                                                                             : (fabsf(moon_phase - 0.5f) < 0.25f && px_ * px_ + dy * dy < 24);
        float mk = lit ? 1 : 0.12f, day = 1 - L.night * 0.0f;
        r = lerp(r, 236 * day, mk), g = lerp(g, 232 * day, mk), b = lerp(b, 214 * day, mk);
      }
      if (thr < 256) {
        int n = cloud_tile[ty * 256 + (((int) (x * sxs) + cx) & 255)];
        if (n > thr) {
          float a = clampf((n - thr) / 26.0f, 0, 1), sh = clampf((n - thr) / 110.0f, 0, 1) * thick;
          float k = 1 - sh * 0.55f;
          r = lerp(r, cr * k, a * 0.92f), g = lerp(g, cg * k, a * 0.92f), b = lerp(b, cb * (k + 0.03f), a * 0.92f);
        }
      }
      sky_back[y * W + x] = rgbi((int) r, (int) g, (int) b);
    }
  }
}
inline void sky_step() {  // an eighth of the sky per frame, shown when complete
  int rows = HZ + 1, per = (rows + 7) / 8;
  if (sky_first) {
    build_sky_rows(0, rows);
    sky_part = 8;
  } else {
    build_sky_rows(sky_part * per, std::min(rows, (sky_part + 1) * per));
    sky_part++;
  }
  if (sky_part >= 8) std::swap(sky, sky_back), sky_part = 0, sky_first = false;
}

// ---- figures -----------------------------------------------------------------------------------------------------
static const uint32_t SWIM[8] = {0xE8483C, 0x2F7FD8, 0xF2C230, 0x28A070, 0xF08AB0, 0xF4F4F0, 0x8A4FC8, 0xF07828};
static const uint32_t COAT[6] = {0x394B6A, 0x7A3030, 0x2F4F3A, 0x50505A, 0xB8862C, 0x1E2A44};
static const uint32_t SKIN[4] = {0xE8B890, 0xC68A5E, 0x9A6240, 0xF0C8A0};
enum Pose { STAND, WALK, SIT, LIE };
// Feet at (x, y); h is the standing height in pixels.
inline void person(int x, int y, float h, uint32_t top, uint32_t bot, uint32_t skin, Pose pose, int phase = 0, bool flip = false) {
  int Hh = std::max(3, (int) (h + 0.5f));
  uint16_t ct = C(top), cb = C(bot), cs = C(skin), hair = C(0x3A2A20);
  bool coat = look.cold;
  if (pose == LIE) {
    int len = std::max(4, Hh * 8 / 10), th = std::max(1, Hh / 7), d = flip ? -1 : 1;
    px::rect(d > 0 ? x : x - len, y - th + 1, len, th, coat ? ct : cs);
    px::rect(d > 0 ? x + len / 3 : x - len / 3 - len / 4, y - th + 1, len / 4 + 1, th, cb);
    px::rect(d > 0 ? x + len : x - len - th, y - th, th + 1, th + 1, cs);
    return;
  }
  if (Hh <= 5) {
    px::put(x, y - Hh + 1, cs);
    px::rect(x, y - Hh + 2, 1, Hh - 2 - (pose == SIT), coat ? ct : (hash2(x, Hh) & 1 ? ct : cs));
    px::put(x, y - (pose == SIT), cb);
    if (pose == SIT) px::put(x + (flip ? -1 : 1), y, cs);
    return;
  }
  int bw = std::max(2, Hh / 4), head = std::max(2, Hh / 5), legs = Hh * 40 / 100, torso = Hh - legs - head;
  uint16_t leg = coat ? cb : cs, arm = coat ? ct : cs;
  if (pose == SIT) {
    int d = flip ? -1 : 1, seat = y - std::max(1, bw / 2);
    px::rect(d > 0 ? x : x - legs, seat, legs + 1, std::max(1, bw / 2), leg);        // legs out along the sand
    px::rect(x - bw / 2, seat - torso + 1, bw, torso, coat ? ct : cs);
    px::rect(x - bw / 2, seat - torso / 3, bw, torso / 3 + 1, cb);
    if (!coat) px::rect(x - bw / 2, seat - torso + 1 + torso / 5, bw, std::max(1, torso / 4), ct);
    px::rect(x - head / 2, seat - torso - head + 1, head, head, cs);
    px::rect(x - head / 2, seat - torso - head + 1, head, std::max(1, head / 3), hair);
    return;
  }
  int lw = std::max(1, bw / 2), y0 = y - legs + 1, sw = (pose == WALK && bw >= 3) ? (phase & 1) : 0;
  px::rect(x - bw / 2 - sw, y0, lw, legs - sw, leg);
  px::rect(x + bw / 2 - lw + ((bw & 1) ? 1 : 0) + sw, y0, lw, legs - (pose == WALK ? 1 - sw : 0), leg);
  px::rect(x - bw / 2, y0 - torso, bw + (bw & 1 ? 1 : 0), torso, coat ? ct : cs);
  px::rect(x - bw / 2, y0 - torso / 3 - 1, bw + (bw & 1 ? 1 : 0), torso / 3 + 1 + (coat ? 0 : legs / 4), cb);  // shorts
  if (!coat && (hash2((int) top, 3) & 1)) px::rect(x - bw / 2, y0 - torso, bw + (bw & 1 ? 1 : 0), torso * 2 / 3, ct);  // shirt
  else if (!coat) px::rect(x - bw / 2, y0 - torso + torso / 5, bw + (bw & 1 ? 1 : 0), std::max(1, torso / 4), ct);    // swimsuit top
  if (Hh >= 9) {
    px::rect(x - bw / 2 - 1, y0 - torso + 1, 1, torso * 3 / 4, arm);
    px::rect(x + bw / 2 + (bw & 1 ? 1 : 0), y0 - torso + 1, 1, torso * 3 / 4, arm);
  }
  int hx = x - head / 2 + ((bw & 1) ? 0 : 0);
  px::rect(hx, y0 - torso - head, head, head, cs);
  px::rect(hx, y0 - torso - head, head, std::max(1, head / 3), coat ? ct : hair);
  if (head >= 4) px::put(hx, y0 - torso - head, px::get(hx - 1, y0 - torso - head - 1)), px::put(hx + head - 1, y0 - torso - head, px::get(hx + head, y0 - torso - head - 1));
}
inline void shadow(int cx, int cy, int rx, int ry) {
  if (look.night > 0.6f || look.cover > 0.85f) return;
  for (int j = -ry; j <= ry; j++) {
    int w = (int) (rx * sqrtf(1 - (float) (j * j) / (ry * ry + 0.5f)));
    for (int i = -w; i <= w; i++) blend(cx + i, cy + j, 0x0000, 8);
  }
}
inline void umbrella(int x, int y, float s, uint32_t c1, uint32_t c2) {
  int S = (int) s, r = std::max(3, (int) (s * 0.5f)), rh = std::max(2, r * 6 / 10), cy = y - S;
  shadow(x + r * 2 / 3, y, r, std::max(1, r / 4));
  px::vline(x, cy, S + 1, C(0xC8C8C8));
  uint16_t a = C(c1), b = C(c2), ad = C(c1, 0.75f), bd = C(c2, 0.75f);
  for (int j = -rh; j <= 0; j++) {
    int w = (int) (r * sqrtf(1 - (float) (j * j) / (rh * rh + 0.3f)) + 0.5f);
    for (int i = -w; i <= w; i++) {
      int stripe = ((i + r) * 5 / (2 * r + 1)) & 1;
      bool edge = j == 0 || i > w / 2;
      px::put(x + i, cy + j, stripe ? (edge ? bd : b) : (edge ? ad : a));
    }
  }
  px::put(x, cy - rh - 1, C(0xE8E8E8));
}
inline void gull_fly(int x, int y, int span, float flap, uint16_t c) {
  int lift = (int) lroundf(flap * span * 0.5f);
  px::line(x - span, y - lift, x, y, c);
  px::line(x + span, y - lift, x, y, c);
}
inline void gull_stand(int x, int y, bool flip, int sz) {
  uint16_t w = C(0xF4F4F0), g = C(0x9AA2AA), o = C(0xF0A020);
  int d = flip ? -1 : 1;
  px::rect(x - sz, y - sz - 1, sz * 2, sz, w);
  px::rect(flip ? x : x - sz, y - sz - 1, sz, std::max(1, sz / 2), g);
  px::rect(x + d * sz - (flip ? 0 : 1), y - sz * 2 - 1, std::max(1, sz / 2 + 1), sz, w);
  px::put(x + d * (sz + sz / 2 + 1) - (flip ? 0 : 1), y - sz * 2, o);
  px::put(x, y, o);
}

// ---- the still part of the scene ---------------------------------------------------------------------------------
inline void mark_over(int x, int y) {
  if (x >= 0 && x < W && y >= HZ && y < SH) over[y * W + x] = 1;
}
inline void orect(int x, int y, int w, int h, uint16_t c) {  // a rect that stands in front of the water
  px::rect(x, y, w, h, c);
  for (int j = y; j < y + h; j++)
    for (int i = x; i < x + w; i++) mark_over(i, j);
}
inline uint16_t lit_window(int a, int b, uint16_t dark) {
  if (look.night < 0.35f) return dark;
  uint32_t h = hash2(a * 7 + 3, b * 13 + 1) % 10;
  return h < 4 ? px::hex(h < 1 ? 0xFFE9B0 : 0xFFC860) : dark;
}
inline void far_land(int x0, int x1, float hmax, uint32_t hex, uint32_t top_hex, int seed, bool trees) {
  for (int x = x0; x <= x1; x++) {
    float u = (float) (x - x0) / (x1 - x0), prof = sinf(u * PI * 0.5f + 0.25f) * (0.75f + 0.25f * sinf(u * 9 + seed)) + (hashf(x / 3, seed) - 0.5f) * 0.12f;
    int h = std::max(1, (int) lroundf(hmax * prof)), tr = trees ? (int) (hash2(x, seed) % 3) : 0;
    for (int j = 0; j < h + tr; j++) {
      int y = HZ + 1 - j;
      uint16_t c = j < 2 ? C(0x6E665E) : j >= h - 1 ? C(top_hex) : C(hex, 0.9f + 0.2f * hashf(x / 2, j / 2 + seed));
      px::put(x, y, c);
      mark_over(x, y);
    }
  }
}
inline void palm(int x, int y, float s) {
  uint16_t tr = C(0x7A5C40), fr = C(0x2F7A3A), fr2 = C(0x4FA050);
  int top = y - (int) (s * 3.2f), lean = (int) (s * 0.5f);
  for (int j = 0; j <= y - top; j++) {
    float u = (float) j / (y - top);
    px::rect(x + (int) (lean * u * u), y - j, std::max(1, (int) (s / 5)), 1, tr);
  }
  int cx = x + lean, cy = top;
  for (int k = 0; k < 8; k++) {
    float a = -PI * 0.08f - k * PI * 0.84f / 7.0f - 0.2f + (k & 1) * 0.1f, len = s * (1.25f + 0.25f * (k & 1));
    int px0 = cx, py0 = cy;
    for (int i = 1; i <= (int) len; i++) {
      float u = i / len;
      int qx = cx + (int) lroundf(cosf(a) * i), qy = cy + (int) lroundf(sinf(a) * i * 0.6f + u * u * len * 0.75f);
      px::line(px0, py0, qx, qy, k & 1 ? fr : fr2);
      if (s > 7) px::put(qx, qy + 1, fr);
      px0 = qx, py0 = qy;
    }
  }
}
inline void building(int x, int w, int top, int bottom, uint32_t wall, uint32_t roof, int seed, bool gable, float s) {
  uint16_t cw = C(wall), cd = C(wall, 0.8f), cr = C(roof), win = C(0x384858);
  px::rect(x, top, w, bottom - top, cw);
  px::rect(x, top, std::max(1, w / 5), bottom - top, cd);  // the side wall toward us
  int gh = gable ? std::max(2, w / 3) : 1;
  if (gable)
    for (int j = 0; j < gh; j++) px::rect(x + j * w / (2 * gh) - 1, top - j - 1, w - j * w / gh + 2, 1, cr);
  else px::rect(x - 1, top - 1, w + 2, 2, cr);
  int ws = std::max(1, (int) (s * 2.6f)), gap = ws + std::max(1, (int) (s * 2.2f)), fl = ws + std::max(2, (int) (s * 3.5f));
  for (int wy = top + 2 + ws / 2, r = 0; wy + ws < bottom; wy += fl, r++)
    for (int wx = x + w / 5 + 2, c = 0; wx + ws < x + w; wx += gap, c++) px::rect(wx, wy, ws, ws, lit_window(seed * 31 + c, r, win));
}
inline void draw_pier() {
  const int X0 = 6, X1 = 150, DY = 85, BASE = 97;
  uint16_t wood = C(0x6A5440), dark = C(0x3E3228), deck = C(0x9A8468), rail = C(0xD8D4C8);
  for (int x = X0 + 2; x < X1 - 2; x += 7) {  // pilings and bracing
    orect(x, DY + 2, 1, BASE - DY - 1 + ((x / 7) & 1), (x / 7) & 1 ? wood : dark);
  }
  for (int x = X0 + 2; x < X1 - 2; x += 2) px::put(x, DY + 6, dark), mark_over(x, DY + 6);
  orect(X0, DY, X1 - X0, 2, deck);
  px::hline(X0, DY + 2, X1 - X0, dark);
  for (int x = X0; x < X1; x += 2) px::put(x, DY - 2, rail);
  static const uint32_t SHOP[6] = {0xF0E4C8, 0xA8C8E0, 0xD85848, 0xF2D060, 0xF4F4F0, 0x88C0A0};
  static const uint32_t ROOF[4] = {0x705048, 0x485868, 0xA04038, 0x586048};
  int x = 44, n = 0;
  while (x < X1 - 14) {  // the shops along the deck
    int w = 9 + (int) (hash2(n, 5) % 5), h = 6 + (int) (hash2(n, 9) % 3), gh = 3;
    uint16_t wall = C(SHOP[hash2(n, 2) % 6]), roof = C(ROOF[hash2(n, 4) % 4]);
    px::rect(x, DY - h, w, h, wall);
    for (int j = 0; j < gh; j++) px::rect(x - 1 + j * 2, DY - h - 1 - j, w + 2 - j * 4, 1, roof);
    px::rect(x + 1, DY - h, w - 2, 1, C(SHOP[(hash2(n, 2) + 2) % 6], 0.9f));  // awning
    px::rect(x + 2, DY - 4, 2, 4, C(0x3A3030));
    for (int wx = x + 5; wx + 2 < x + w; wx += 3) px::rect(wx, DY - 5, 2, 2, look.night > 0.35f ? px::hex(0xFFD070) : C(0x405060));
    x += w + 1 + (int) (hash2(n, 7) % 3);
    n++;
  }
  // the hall at the seaward end
  px::rect(X0 + 2, DY - 11, 30, 11, C(0xE8DCC0));
  for (int j = 0; j < 6; j++) px::rect(X0 + j * 2, DY - 12 - j, 34 - j * 4, 1, C(0x6A4A44));
  for (int wx = X0 + 5; wx < X0 + 30; wx += 5) px::rect(wx, DY - 8, 3, 4, look.night > 0.35f ? px::hex(0xFFD070) : C(0x405060));
  px::vline(X0 + 17, DY - 25, 8, C(0xD0D0D0));
  px::rect(X0 + 18, DY - 25, 4, 3, C(0xD83838));
}
inline void build_stat() {
  uint16_t *save = px::buf;
  px::buf = stat;
  const Look &L = look;
  char K = L.kind;
  memset(over, 0, W * SH);
  for (int i = 0; i < W * HZ; i++) stat[i] = KEY;
  for (int y = HZ; y < SH; y++) {
    xs_row[y] = (int16_t) lroundf(shore_x(y, L.f));
    xh_row[y] = (int16_t) lroundf(shore_x(y, L.f_wet));
    xd_row[y] = (int16_t) lroundf(dune_x(y));
  }
  stat_xs = xs_row[SH - 1];
  // sand: damp below the last high tide, dry (or snow) above it, a line of weed where the tide turned
  uint32_t dry_hex = K == 'W' ? 0xF2E2B8 : 0xEAD6A6, damp_hex = K == 'W' ? 0xD0B890 : 0xC6AA7C;
  for (int y = HZ; y < SH; y++) {
    float t = tof(y);
    int xh = xh_row[y] + (int) ((hashf(y / 2, 5) - 0.5f) * 5 * t);
    for (int x = 0; x < W; x++) {
      uint16_t c;
      float n = hashf(x, y), n2 = hashf(x / 3, y / 2);
      if (x < xh) {
        float k = clampf((float) (xh - x) / (6 + 40 * t), 0, 1);
        c = px::mix(CM(damp_hex, damp_hex, 0, 0.95f + 0.07f * n2), L.sheen, 0.03f + 0.12f * k);
      } else if (L.snow) {
        c = C(n2 > 0.8f ? 0xD4DCEA : 0xF2F5FA, 0.97f + 0.03f * n);
        if (x < xh + 2 + 4 * t && n > 0.5f) c = C(damp_hex);
      } else {
        c = C(dry_hex, 0.94f + 0.05f * n2 + 0.03f * n);
        if (n > 0.965f && t > 0.2f) c = C(0xCDB688);
        if (x >= xh && x < xh + 1 + 2 * t && hashf(x / 3, y / 3) > 0.72f) c = C(0x7A6C48);  // wrack line
      }
      stat[y * W + x] = c;
    }
  }
  // the far end
  if (K == 'O') {
    far_land(40, VPX + 4, 3.2f, 0x4A6068, 0x3E5660, 3, false);
  } else if (K == 'H') {
    far_land(50, VPX + 6, 10, 0x5E564C, 0x2C4A34, 5, true);
  } else if (K == 'G') {
    far_land(28, VPX + 6, 9, 0x6A6258, 0x4A6A44, 8, false);
    px::rect(78, HZ - 10, 16, 5, C(0xF0EEE8)), px::rect(77, HZ - 12, 18, 2, C(0x7A4A40));   // the hotel on the cliff
    for (int x = 79; x < 93; x += 3) px::rect(x, HZ - 8, 1, 2, lit_window(x, 1, C(0x506070)));
    px::rect(58, HZ - 8, 5, 3, C(0xE0D8C8)), px::rect(102, HZ - 9, 6, 3, C(0xC8B8A0)), px::rect(102, HZ - 10, 6, 1, C(0x504848));
  } else if (K == 'N') {
    far_land(62, VPX + 6, 7, 0x6A6A58, 0x4A6644, 11, false);
    for (int x = 70; x < 116; x += 7) px::rect(x, HZ - 6 - (int) (hash2(x, 1) % 2), 4, 3, C(hash2(x, 2) & 1 ? 0xE8E0D0 : 0xB8A898));
  } else {  // Diamond Head
    static const int16_t DH[11][2] = {{8, 0}, {14, 10}, {24, 27}, {31, 33}, {38, 27}, {52, 24}, {70, 22}, {86, 16}, {100, 10}, {112, 5}, {128, 2}};
    for (int x = 8; x <= VPX + 8; x++) {
      int k = 0;
      while (k < 9 && x > DH[k + 1][0]) k++;
      float rim = lerp(DH[k][1], DH[k + 1][1], clampf((float) (x - DH[k][0]) / (DH[k + 1][0] - DH[k][0]), 0, 1));
      rim += (hashf(x / 2, 77) - 0.5f) * 1.8f + (x > 36 && x < 90 ? 1.2f * sinf(x * 0.8f) : 0);
      int h = std::max(1, (int) rim);
      for (int j = 0; j < h; j++) {
        float ridge = 0.82f + 0.24f * hashf(x / 2 + j / 3, 5) - 0.1f * ((x + j / 2) % 5 == 0);
        px::put(x, HZ + 1 - j, j < 3 ? C(0x3E7A4A) : CM(0x9A8660, 0x667C4C, clampf(1.1f - (float) j / h + 0.25f * hashf(x, j), 0, 1), ridge));
        mark_over(x, HZ + 1 - j);
      }
    }
  }
  // buildings behind the dunes, taller toward us
  static const uint32_t WALLS_O[5] = {0xE8DCC4, 0xC8D4DC, 0xD8B890, 0xF0F0EA, 0xB8C4B0};
  static const uint32_t WALLS_W[4] = {0xF4F0E6, 0xE8D8C8, 0xD8E4EC, 0xF0D8C8};
  static const uint32_t WALLS_H[4] = {0x9A8A78, 0xB8AC98, 0x7E8A90, 0xC8C0B0};
  for (int x = VPX + 6; x < W; x++) {  // scrub behind the back of the beach
    float yg = HZ + (x - VPX - 8) / (float) (215 - VPX - 8) * GR;
    px::rect(x, HZ - 1, 1, std::min(SH, (int) yg + 2) - HZ + 1, K == 'N' ? C(0xB4B0A4, 0.95f + 0.05f * hashf(x / 4, 9)) : C(K == 'W' ? 0x3E7A46 : 0x35523A, 0.9f + 0.2f * hashf(x / 3, 9)));
  }
  if (K != 'G') {
    float hk = K == 'W' ? 95 : K == 'H' ? 17 : K == 'N' ? 28 : 46;
    int x = W, n = 0;
    std::vector<int> xs;
    for (int bx = VPX + 12; bx < W;) {
      float s = (bx - VPX) / 110.0f;
      int w = 4 + (int) (s * 22 * (0.7f + 0.6f * hashf(n, 21)));
      xs.push_back(bx), xs.push_back(w);
      bx += w + (K == 'H' ? (int) (s * 14 * hashf(n, 23)) + 1 : (hash2(n, 23) % 3 == 0 ? 1 + (int) (s * 5) : 0));
      n++;
    }
    for (int i = (int) xs.size() / 2 - 1; i >= 0; i--) {  // far ones first
      int bx = xs[i * 2], w = xs[i * 2 + 1];
      float s = (bx + w - VPX) / 110.0f, hh = hk * powf(s, 1.2f) * (0.65f + 0.5f * hashf(i, 25));
      if (K == 'W' && (hash2(i, 31) % 3) == 0) hh *= 0.45f;
      if (K == 'H' && hashf(i, 33) < 0.25f) {  // a stand of pines instead of a house
        for (int k = 0; k < w; k += 3)
          for (int j = 0; j < (int) (40 * s + 4); j++) px::rect(bx + k - std::min(j, 12) / 4, HZ - (int) (26 * s + 4) + j, 1 + std::min(j, 12) / 2, 1, C(0x2A4A30, 0.9f + 0.2f * hashf(k, j)));
        continue;
      }
      int top = HZ - (int) hh - 2, bottom = std::min(SH, HZ + (int) ((bx + ((K == 'N' || K == 'W') ? w : 0) - VPX - 8) / (float) (215 - VPX - 8) * GR * ((K == 'N' || K == 'W') ? 0.3f : 1)) + 1);
      const uint32_t *pal = K == 'W' ? WALLS_W : K == 'H' ? WALLS_H : WALLS_O;
      building(bx, w, top, bottom, pal[hash2(i, 27) % 4], K == 'H' ? 0x4A4A50 : (hash2(i, 29) & 1 ? 0x6A5048 : 0x505860), i, K == 'H' || (K != 'W' && w < 14), K == 'H' ? s * 0.6f : s);
    }
    (void) x;
  }
  // dune, seawall or berm along the back of the beach; anything taller than your eye stands above the horizon
  bool green = L.kind == 'W' || (L.month >= 5 && L.month <= 9);
  float kd = K == 'G' ? 0.24f : K == 'N' ? -0.5f : K == 'W' ? -0.62f : 0.07f;
  for (int x = VPX + 6; x < W; x++) {
    float t = (x - VPX - 8) / (float) (215 - VPX - 8), yg = HZ + t * GR;
    float rough = (K == 'N' || K == 'W') ? 0 : (hashf(x / 5, 4) * 5 + sinf(x * 0.21f) * 3) * t + 1;
    int crest = (int) (HZ - kd * (yg - HZ) - rough), foot = std::min(SH - 1, (int) yg + 1);
    if (K == 'G' || K == 'H') {  // trees behind
      int th = (int) (t * (K == 'G' ? 26 : 9) * (0.7f + 0.3f * hashf(x / 3, 3)) + 1);
      px::rect(x, crest - th, 1, th, C(0x2E4A34, 0.9f + 0.2f * hashf(x / 2, 9)));
    }
    for (int y = std::max(0, crest); y <= foot; y++) {
      uint16_t c;
      float d = (y - crest) / std::max(1.0f, (float) (foot - crest)), n = hashf(x, y);
      if (K == 'N') c = y <= crest + (int) (2 * t) ? C(0xE0E0DA) : C(0xA8ACB0, (x % (int) (4 + 20 * std::max(0.05f, t)) == 0 ? 0.84f : 0.94f) + 0.05f * d);
      else if (K == 'W') c = y <= crest + 1 ? C(0xC8B890) : C(0xD8C8A0, 0.92f + 0.06f * n);
      else if (L.snow && hashf(x / 3, y / 2) > 0.3f + d * 0.25f) c = C(0xF0F3F8, 0.95f + 0.05f * n);
      else c = C(0xE2CE9E, 0.84f + 0.1f * hashf(x / 7, y / 4) + 0.04f * n - 0.08f * (1 - d));
      stat[y * W + x] = c;
    }
    if (K != 'N' && K != 'W' && crest > 2 && (hash2(x, 61) % 2) == 0) {  // grass standing on the crest
      int gh = 1 + (int) (t * 7 * hashf(x, 62));
      for (int j = 1; j <= gh; j++) px::put(x + (j > 3 ? -1 : 0), crest - j, green ? C(0x5E8A48) : C(0xB09A5C));
    }
    if (K == 'N' && t > 0.05f && (x % (int) (6 + 22 * std::max(0.05f, t))) == 0) px::vline(x, crest - (int) (4 + 12 * t), (int) (4 + 12 * t), C(0x50545C));  // lamp posts
    if (K != 'N' && K != 'W')  // tufts of beach grass, thick along the crest and thinning down the face
      for (int y = std::max(1, crest); y <= foot; y++) {
        float d = (y - crest) / std::max(1.0f, (float) (foot - crest));
        float clump = hashf(x / 7, y / 5 + 3) + (d < 0.12f ? 0.5f : 0);
        if (clump < (L.snow ? 0.72f : 0.5f) || hashf(x * 3 + 1, y * 5 + 2) > (K == 'G' ? 0.2f : 0.14f) * (1.1f - d)) continue;
        int gh = 2 + (int) ((1 + 6 * t) * hashf(x, y + 50));
        uint16_t gc = green ? CM(0x4A7A3C, 0x94AC5C, hashf(x, y)) : CM(0x9A8444, 0xD6C07C, hashf(x, y));
        for (int j = 0; j < gh; j++) px::put(x + (j > gh / 2 ? ((hash2(x, y) & 1) ? 1 : -1) : 0), y - j, gc);
      }
    if (K != 'N' && K != 'W' && t > 0.12f && t < 1.0f && (x % (int) (3 + 5 * t)) == 0) {  // snow fence at the foot of the dune
      int fh = (int) (2 + 6 * t);
      px::vline(x - 2, (int) yg + 1 - fh, fh, C(0x8A7458));
    }
  }
  if (K == 'W') {
    palm(VPX + 24, yof(0.16f), 4), palm(VPX + 36, yof(0.26f), 6), palm(VPX + 52, yof(0.4f), 8);
    palm(190, yof(0.62f), 11), palm(222, yof(0.9f), 16);
  }
  if (K == 'O') draw_pier();
  if (K == 'H' && L.f < 0.5f) {  // ribs of the old schooner in the low-tide sand
    int y = yof(0.5f), x0 = (int) shore_x(y, 0.2f);
    for (int k = 0; k < 9; k++) {
      int h = 2 + (int) (4 * sinf(k * PI / 8));
      if (x0 + k * 4 > xs_row[y] + 2) px::vline(x0 + k * 4, y - h - k / 3, h, C(0x3A2E26)), px::put(x0 + k * 4 + 1, y - k / 3, C(0x3A2E26));
    }
  }
  if (K == 'W') {  // every pixel right of the dune line was painted; nothing more
  }
  px::buf = save;
  stat_dirty = false;
}

// ---- water --------------------------------------------------------------------------------------------------------
inline float swash_amp() { return 3 + 9 * clampf(look.wave / 1.5f, 0, 1); }
inline int16_t xe_row[SH];
inline void draw_water() {
  const Look &L = look;
  float A = swash_amp(), ph = t_s * TWO_PI / L.period;
  uint16_t foam = C(0xFFFFFF, 0.97f), foam2 = bl(L.sea_near, foam, 18);
  int nb = L.wave < 0.3f ? 1 : 2 + (L.wave > 0.8f) + (L.wave > 1.6f);
  const float D0 = 104, speed = 3.2f;
  float d[5];
  for (int k = 0; k < nb; k++) d[k] = D0 - fmodf(t_s * speed + k * D0 / nb + (k & 1) * 9, D0);
  for (int y = HZ; y < SH; y++) {
    float t = tof(y), pw = PW[y];
    float sw = A * t * (0.5f + 0.5f * sinf(ph + y * 0.045f));
    int xe = (int) lroundf(xs_row[y] + sw), xmax = (int) (xs_row[y] + A * t) + 1;
    xe_row[y] = (int16_t) xe;
    uint16_t *row = px::buf + y * W;
    const uint8_t *ov = over + y * W;
    int band = 3 + (int) (16 * t), xa = std::min(W, xe);
    uint16_t base = wrow[y], shallow = bl(base, L.kind == 'W' ? C(0xB8F0E0) : C(0xA8C4B0), 18);
    for (int x = 0; x < xa; x++) {
      if (ov[x]) continue;
      int k = x - (xe - band);
      row[x] = k <= 0 ? base : bl(base, shallow, std::min(32, k * 32 / band));
    }
    int drift = (int) (t_s * 1.2f * (0.3f + t)), cell = 2 + (int) (5 * t);
    for (int x = 0; x < xa - band; x++)  // a slow, faint texture of small waves
      if (!ov[x] && hash2((x + drift) / cell, y) % 9 == 0) row[x] = bl(row[x], foam, 3);
    for (int x = std::max(0, xe); x <= std::min(W - 1, xmax); x++)  // wet shine the last wave left
      if (!ov[x]) row[x] = bl(row[x], L.sheen, 12 - std::min(8, (x - xe)));
    for (int k = 0; k < nb; k++) {  // lines of swell, breaking as they come in
      float dk = d[k];
      int x = xe - (int) (dk * pw + sinf(y * 0.13f + k * 2.1f) * 2.5f * t);
      if (x < 0 || x >= xa) continue;
      float near = 1 - dk / D0;
      int th = std::max(1, (int) ((dk < 22 ? 3.2f : dk < 46 ? 2.2f : 1) * (0.5f + 1.5f * t) * (0.7f + 0.3f * L.wave)));
      uint32_t hsh = hash2(y / (1 + (int) (3 * t)) + k * 57, k * 131 + 7) % 8;
      if (dk > 46 && hsh < 3) continue;       // far swell shows as broken glints
      if (dk <= 46 && hsh < 1) continue;
      int a = dk > 46 ? (int) (6 + 10 * near) : dk < 10 ? (int) (10 + dk * 2) : 30;
      for (int i = 0; i < th; i++)
        if (x - i >= 0 && !ov[x - i]) row[x - i] = bl(row[x - i], foam, a);
      if (dk <= 46 && x + 1 < xa && !ov[x + 1]) row[x + 1] = bl(row[x + 1], 0x0000, 4);
    }
    int fw = std::max(1, (int) (1 + 1.6f * t));  // foam at the edge
    for (int i = 0; i < fw; i++)
      if (xe - i >= 0 && xe - i < W && !ov[xe - i]) row[xe - i] = i == 0 ? foam : foam2;
  }
  // sun or moon on the water
  float gx = L.sun_el > 0 ? L.sun_x : L.moon_x, gk = L.sun_el > 0 ? (1 - L.cover) * (1 - smooth(20, 40, L.sun_el) * 0.6f) : 0.5f * L.night * (1 - L.cover);
  if (gx > -20 && gx < W + 20 && gk > 0.1f && (L.sun_el > 0 || L.moon_el > 2)) {
    int lr = L.sun_el > 0 ? 90 : 50, lg = L.sun_el > 0 ? (int) lerp(80, 50, L.low_sun) : 55, lb = L.sun_el > 0 ? (int) lerp(60, 20, L.low_sun) : 60;
    for (int y = HZ + 1; y < SH; y++) {
      float t = tof(y);
      int w = 2 + (int) (t * 11), slot = (int) (t_s * 0.35f + hashf(y, 7) * 16);
      for (int x = (int) gx - w; x <= (int) gx + w; x++) {
        if (x < 0 || x >= xe_row[y] - 1 || over[y * W + x]) continue;
        if (hash2(x / 2 + slot * 3, y * 31 + slot) % 3 == 0) {
          float k = gk * (1 - fabsf(x - gx) / (w + 1));
          px::add_light(x, y, (int) (lr * k), (int) (lg * k), (int) (lb * k));
        }
      }
    }
  }
}

// ---- the crowd ----------------------------------------------------------------------------------------------------
struct Slot {
  float t, u;
  uint8_t type, rank;
  uint16_t seed;
};
inline Slot slots[NSLOT];
inline void make_slots(int salt) {
  for (int i = 0; i < NSLOT; i++) {
    Slot &s = slots[i];
    s.seed = (uint16_t) hash2(i, salt);
    float a = (i + 0.5f) * 0.7548777f + hashf(salt, 1), b = (i + 0.5f) * 0.5698403f + hashf(salt, 2);
    s.t = 0.2f + 0.62f * powf(a - floorf(a), 1.2f);
    s.u = b - floorf(b);
    uint32_t r = hash2(i, salt + 3) % 20;
    s.type = r < 6 ? 0 : r < 11 ? 1 : r < 14 ? 4 : r < 18 ? 2 : 3;
    s.rank = (uint8_t) i;
  }
  std::sort(slots, slots + NSLOT, [](const Slot &a, const Slot &b) { return a.t < b.t; });
}
inline bool slot_xy(const Slot &s, int &x, int &y) {
  y = yof(s.t);
  if (y >= SH) y = SH - 1;
  float left = xs_row[y] + swash_amp() * s.t + 8 + 22 * s.t, right = xd_row[y] - 2 - 6 * s.t;
  if (right - left < 4 * s.t) return false;
  x = (int) lerp(left, right, s.u);
  return true;
}
inline void draw_group(const Slot &s, int x, int y) {
  float h = size_at(s.t);
  uint32_t a = SWIM[s.seed % 8], b = SWIM[(s.seed >> 3) % 8], sk = SKIN[(s.seed >> 6) % 4], sk2 = SKIN[(s.seed >> 8) % 4];
  uint32_t top = look.cold ? COAT[s.seed % 6] : a, top2 = look.cold ? COAT[(s.seed >> 3) % 6] : b;
  uint32_t bot = look.cold ? 0x2A3040 : b, bot2 = look.cold ? 0x3A3A44 : a;
  bool flip = (s.seed >> 10) & 1;
  int w = (int) (h * 0.9f);
  switch (look.cold || look.fw ? (s.type == 3 ? 3 : (look.fw && s.type != 2 ? 4 : 2)) : s.type) {
    case 0: {  // umbrella, towel, two people
      px::rect(x - w / 2, y - 1, w + 2, std::max(1, (int) (h / 9)), C(SWIM[(s.seed >> 4) % 8], 0.92f));
      umbrella(x, y, h * 1.25f, a, (s.seed >> 9) & 1 ? 0xF4F4F0 : b);
      person(x + (int) (h * 0.45f), y, h, top, bot, sk, SIT, 0, flip);
      if (s.seed & 0x800) person(x - (int) (h * 0.5f), y + 1, h * 0.9f, top2, bot2, sk2, LIE, 0, !flip);
      break;
    }
    case 1:  // towel and sunbather
      px::rect(x - 1, y - std::max(1, (int) (h / 9)), w + 3, std::max(2, (int) (h / 6)), C(a, 0.95f));
      if (h > 9) px::rect(x - 1, y - std::max(1, (int) (h / 9)), w + 3, 1, C(0xF4F4F0));
      person(x, y, h, top2, bot2, sk, LIE, 0, flip);
      break;
    case 4: {  // chair
      int cw = std::max(2, (int) (h / 4)), chh = std::max(2, (int) (h * 0.45f));
      shadow(x + cw, y, cw + 1, 1);
      px::rect(flip ? x + cw / 2 : x - cw / 2 - 1, y - chh, std::max(1, cw / 3), chh, C(b));
      px::rect(x - cw / 2, y - std::max(1, chh / 3), cw + 1, 1, C(b));
      person(x, y, h, top, bot, sk, SIT, 0, flip);
      break;
    }
    case 2:  // two standing
      shadow(x + (int) (h / 4), y, (int) (h / 3), 1);
      person(x, y, h, top, bot, sk, STAND);
      if (s.seed & 0x400) person(x + std::max(3, (int) (h * 0.45f)), y, h * 0.93f, top2, bot2, sk2, STAND);
      break;
    default: {  // kids and a ball
      person(x, y, h * 0.62f, top, bot, sk, STAND);
      person(x + std::max(3, (int) (h * 0.5f)), y + 1, h * 0.55f, top2, bot2, sk2, STAND);
      if (!look.cold) px::disc(x + (int) (h * 0.25f), y - 1, std::max(0, (int) (h / 14)), C(0xF0F0F0));
    }
  }
}
// lifeguard chair with the rip current flag
inline void draw_chair(Beach *b) {
  const float t = 0.5f;
  int y = yof(t), x = xs_row[y] + (int) (swash_amp() * t) + 10;
  if (x > xd_row[y] - 10) x = xd_row[y] - 10;
  uint16_t wh = C(0xF8F8F2), sh = C(0xB4B8BE);
  const int hh = 22;
  shadow(x + 9, y, 10, 1);
  px::line(x - 6, y, x - 3, y - hh + 7, wh), px::line(x + 6, y, x + 3, y - hh + 7, wh);
  px::line(x - 5, y, x - 2, y - hh + 7, sh), px::line(x + 5, y, x + 2, y - hh + 7, sh);
  px::hline(x - 5, y - 5, 11, sh), px::hline(x - 4, y - 10, 9, sh);
  px::rect(x - 5, y - hh + 6, 11, 2, wh);
  px::rect(x - 5, y - hh, 1, 6, wh), px::rect(x + 5, y - hh, 1, 6, wh), px::hline(x - 5, y - hh, 11, wh), px::hline(x - 5, y - hh + 3, 11, sh);
  px::rect(x + 7, y - 6, 2, 6, C(0xE83828));  // rescue can
  float nm = b ? now_minute(b) : 0;
  bool duty = b && look.summer && nm > 9 * 60 && nm < 17 * 60 && !look.storm && look.sun_el > 0;
  if (duty) {
    px::rect(x - 2, y - hh + 1, 4, 5, C(0xD83030));
    px::rect(x - 1, y - hh - 3, 3, 3, C(SKIN[1])), px::hline(x - 1, y - hh - 3, 3, C(0x3A2A20));
    px::rect(x - 2, y - hh + 6, 6, 1, C(SKIN[1]));
  }
  char rip = b ? b->rip : 'L';
  uint16_t fc = rip == 'H' ? C(0xE83030) : rip == 'M' ? C(0xF4D020) : C(0x30B050);
  int fx = x + 5, fy = y - hh - 13;
  px::vline(fx, fy, 13, C(0xE0E0E0));
  int wv = (int) (t_s * (0.4f + std::min(look.wind, 10.0f) * 0.05f)) & 1;  // slow flutter
  bool limp = look.wind < 1.5f;
  for (int i = 0; i < (limp ? 3 : 9); i++) px::rect(fx + 1 + i, fy + (limp ? i : (((i + 1) / 3 + wv) & 1)), 1, limp ? 7 : 6, fc);
}
// sandcastles below the tide line: built while kids are about, slumped and gone when the water reaches them
struct Castle {
  float t, c, prog;
  bool init;
};
inline Castle castles[2] = {{0.52f, 0, 0, false}, {0.74f, 0, 0, false}};
inline void reset_castles() {
  for (auto &c : castles) c.init = false, c.prog = 0;
}
inline void draw_castles(float dt) {
  const Look &L = look;
  for (int i = 0; i < 2; i++) {
    Castle &c = castles[i];
    bool kids = L.crowd > 0.14f && !L.cold && L.sun_el > 2 && !L.rain;
    float margin = swash_amp() / 100.0f;
    if (!c.init) {
      c.c = clampf(L.f_wet - 0.07f - 0.1f * i, 0.1f, 0.95f);
      c.prog = (kids && L.f + margin < c.c - 0.02f) ? 0.6f + 0.4f * hashf(i, 9) : 0;
      c.init = true;
    }
    int y = yof(c.t), x = (int) shore_x(y, c.c);
    bool wet = xe_row[y] >= x - 2;
    if (L.f + margin * 0.3f >= c.c || wet) c.prog -= dt / (wet ? 10.0f : 30.0f);
    else if (kids) c.prog += dt / 150.0f;
    if (c.prog <= 0 && L.f + margin >= c.c) {  // gone; the next one goes up above today's water
      c.prog = 0;
      if (kids && L.f_wet - L.f > 0.2f) c.c = clampf(L.f + 0.12f + 0.06f * i, 0.1f, 0.95f);
    }
    c.prog = clampf(c.prog, 0, 1);
    float s = size_at(c.t) * 0.5f;
    if (c.prog > 0.02f) {
      int w = (int) (s * 1.3f), hh = std::max(1, (int) (s * 0.7f * c.prog));
      uint16_t sand = C(0xC8AC78), dark = C(0xA08858);
      shadow(x + w / 2, y, w / 2 + 1, 1);
      px::rect(x - w / 2, y - hh / 2, w, hh / 2 + 1, sand);
      if (c.prog > 0.35f) {
        int tw = std::max(2, w / 4);
        px::rect(x - w / 2, y - hh, tw, hh, sand), px::rect(x + w / 2 - tw, y - hh, tw, hh, sand);
        px::rect(x - tw / 2, y - hh - (c.prog > 0.7f ? tw : 0), tw, hh, sand);
        px::rect(x - w / 2 + tw - 1, y - hh / 2, 1, hh / 2, dark), px::rect(x + tw / 2, y - hh / 2, 1, hh / 2, dark);
        if (c.prog > 0.85f) px::vline(x, y - hh - tw - 3, 3, C(0x8A7458)), px::rect(x + 1, y - hh - tw - 3, 2, 2, C(0xE83838));
      }
    }
    if (kids && !wet && L.f + margin < c.c && c.prog < 0.98f) {  // the builders
      float h = size_at(c.t) * 0.6f;
      person(x - (int) (s * 1.3f), y + 1, h, SWIM[(i * 3 + 1) % 8], SWIM[(i * 5 + 2) % 8], SKIN[i], SIT, 0, false);
      person(x + (int) (s * 1.4f), y + 2, h * 0.9f, SWIM[(i * 3 + 4) % 8], SWIM[(i + 6) % 8], SKIN[i + 2], STAND);
      px::rect(x + (int) (s * 0.9f), y, 2, 2, C(0xE84838));
    }
  }
}
struct Walker {
  float t;
  int dir;
};
inline Walker walkers[3] = {{0.3f, 1}, {0.62f, -1}, {0.85f, -1}};
inline void draw_walkers(float dt, int from_y, int to_y) {
  const Look &L = look;
  bool day = L.sun_el > -4 && !L.storm;
  int n = !day ? 0 : L.crowd < 0.08f ? 1 : L.crowd < 0.4f ? 2 : 3;
  for (int i = 0; i < n; i++) {
    Walker &w = walkers[i];
    int y = yof(w.t);
    if (y < from_y || y >= to_y) continue;
    w.t += w.dir * dt * 0.011f * (0.4f + w.t);
    if (w.t > 0.97f) w.dir = -1;
    if (w.t < 0.2f) w.dir = 1;
    float h = size_at(w.t);
    int x = xs_row[y] + (int) ((swash_amp() + 3 + i * 4) * w.t) + 2;
    int phase = (int) (t_s * 1.6f + i);
    bool dog = n == 1 || i == 1;
    shadow(x + (int) (h / 4), y, (int) (h / 3), 1);
    person(x, y, h, L.cold ? COAT[i * 2] : SWIM[i * 3 + 1], L.cold ? 0x2A3040 : SWIM[i + 4], SKIN[i], WALK, phase);
    if (dog) {
      int dl = std::max(3, (int) (h * 0.42f)), dh = std::max(1, (int) (h * 0.16f)), dx = x - (int) (h * 0.65f), lg = std::max(1, (int) (h * 0.13f));
      int dy = y + (w.dir > 0 ? 1 : -1);
      uint16_t dc = C(i == 1 ? 0x2A2420 : 0xB07A40);
      px::rect(dx, dy - lg - dh + 1, dl, dh, dc);
      px::rect(dx + (phase & 1), dy - lg + 1, 1, lg, dc), px::rect(dx + dl - 1 - (phase & 1), dy - lg + 1, 1, lg, dc);
      px::rect(dx - dh, dy - lg - dh * 2 + 1, dh + 1, dh + 1, dc);
      px::put(dx + dl, dy - lg - dh, dc);
      if (h > 8) px::line(x - 1, y - (int) (h * 0.5f), dx + 1, dy - lg - dh, C(0x505050));
    }
  }
}
inline void draw_swimmers() {
  const Look &L = look;
  int n = (int) lroundf(L.crowd * 16 * L.swim);
  if (L.sun_el < 0 || L.rain) n = 0;
  for (int i = 0; i < n; i++) {
    float t = 0.24f + 0.62f * hashf(i, 301);
    int y = yof(t);
    float d = (5 + 26 * hashf(i, 302)) * t;
    int x = xs_row[y] - (int) d, s = std::max(1, (int) (size_at(t) / 5));
    int bob = (int) lroundf(sinf(t_s * TWO_PI / L.period + i) * 0.6f * (t + 0.3f));
    if (x < 2 || over[y * W + x]) continue;
    px::rect(x, y - s + bob, s, s, C(SKIN[i % 4]));
    px::rect(x, y - s + bob, s, std::max(1, s / 3), C(0x3A2A20));
    if (s > 1) px::rect(x - 1, y + bob, s + 2, 1, C(SWIM[i % 8]));
    blend(x - 1, y + 1 + bob, 0xFFFF, 14), blend(x + s, y + 1 + bob, 0xFFFF, 14);
  }
}
inline void draw_surfers() {
  const Look &L = look;
  for (int i = 0; i < L.surfers; i++) {
    float t = 0.34f + 0.11f * i + 0.04f * hashf(i, 401);
    float cyc = fmodf(t_s + i * 13.7f, 52.0f + i * 7);  // now and then one takes a wave
    bool ride = cyc < 9 && L.wave > 0.5f;
    float d = ride ? lerp(58, 10, cyc / 9) : 58 + 10 * hashf(i, 402);
    if (ride) t += 0.012f * cyc;
    int y = yof(t), x = xs_row[y] - (int) (d * PW[y]) - 2;
    float h = size_at(t) * 0.8f;
    if (x < 3) continue;
    uint32_t suit = L.kind == 'W' ? SWIM[i * 3 % 8] : 0x1A1C22;
    uint16_t board = C(i & 1 ? 0xF4F0E0 : 0xF0D860);
    int bob = (int) lroundf(sinf(t_s * TWO_PI / L.period + i * 2.0f) * 0.7f);
    int bl_ = std::max(4, (int) (h * 0.9f));
    if (ride) {
      px::rect(x - bl_ / 2, y, bl_, 1, board);
      person(x, y - 1, h * 0.8f, suit, suit, SKIN[i % 4], STAND);
      for (int k = 1; k < bl_; k++) blend(x - bl_ / 2 - k, y + (k & 1), 0xFFFF, 22 - k);
    } else {
      px::rect(x - bl_ / 2, y + bob, bl_, 1, board);
      int th = std::max(2, (int) (h * 0.4f));
      px::rect(x, y - th + bob, std::max(1, (int) (h / 6)), th, C(suit));
      px::rect(x, y - th - 1 + bob, std::max(1, (int) (h / 6)), std::max(1, (int) (h / 6)), C(SKIN[i % 4]));
    }
  }
  if (L.kind == 'W' && L.sun_el > -2) {  // outrigger canoe
    float t = 0.42f;
    int y = yof(t) + 2, x = xs_row[y] - 78 + (int) (sinf(t_s * 0.02f) * 14);
    if (x > 4) {
      px::rect(x, y, 26, 2, C(0xD8C080)), px::rect(x + 1, y + 2, 24, 1, C(0x705030));
      px::hline(x + 6, y + 5, 14, C(0xD8C080));
      px::line(x + 8, y + 1, x + 8, y + 5, C(0x705030)), px::line(x + 18, y + 1, x + 18, y + 5, C(0x705030));
      for (int k = 0; k < 4; k++) px::rect(x + 4 + k * 6, y - 4, 2, 4, C(SWIM[k * 2])), px::rect(x + 4 + k * 6, y - 6, 2, 2, C(SKIN[1]));
    }
  }
}
struct Kite {
  float x, y;
};
inline void draw_kites() {
  static const uint32_t KC[3] = {0xE83838, 0xF4C020, 0x3888E8};
  int k = 0;
  for (int i = 0; i < NSLOT && k < look.kites; i++) {
    const Slot &s = slots[i];
    if (s.rank % 7 != 3 && i < NSLOT - 3) continue;
    int hx, hy;
    if (!slot_xy(s, hx, hy)) continue;
    float kx = 60 + 55 * k + sinf(t_s * 0.55f + k * 2) * 7 + sinf(t_s * 0.23f + k) * 5, ky = 22 + 13 * k + sinf(t_s * 0.4f + k * 1.3f) * 5;
    float h = size_at(s.t);
    person(hx, hy, h, SWIM[k * 2], SWIM[k + 3], SKIN[k], STAND);
    int x0 = hx + 1, y0 = hy - (int) (h * 0.7f);
    for (int j = 1; j < 24; j++) {  // the string sags a little
      float u = j / 24.0f;
      blend((int) lerp(x0, kx, u), (int) (lerp(y0, ky, u) + sinf(u * PI) * 6), 0xFFFF, 14);
    }
    uint16_t c = C(KC[k % 3]), c2 = C(KC[(k + 1) % 3]);
    for (int j = -4; j <= 5; j++) {
      int w = j < 0 ? 4 + j : (5 - j) * 3 / 5;
      px::rect((int) kx - w, (int) ky + j, w, 1, c), px::rect((int) kx, (int) ky + j, w + 1, 1, c2);
    }
    for (int j = 0; j < 9; j++) px::put((int) (kx + sinf(j * 0.9f + t_s * 1.2f) * 1.6f), (int) ky + 6 + j, j % 3 == 0 ? c2 : C(0xF0F0F0));
    k++;
  }
}
// gulls: two soaring, a few standing, and one thief
struct Thief {
  int state = 0;  // 0 waiting, 1 coming, 2 on the towel, 3 leaving
  float t = 20, x0 = 0, y0 = 0, x = 0, y = 0, tx = 0, ty = 0;
};
inline Thief thief;
inline void draw_gulls(float dt) {
  const Look &L = look;
  if (L.sun_el < -4 || L.storm) return;
  uint16_t gc = L.night > 0.3f ? C(0xC0C0C0) : C(0xF8F8F4);
  for (int i = 0; i < 2; i++) {
    float a = t_s * (0.045f + 0.012f * i) + i * 2.4f;
    int x = (int) (70 + 90 * i + cosf(a) * 46), y = (int) (30 + 14 * i + sinf(a * 1.7f) * 10);
    gull_fly(x, y, 3, 0.25f + 0.2f * sinf(t_s * 1.1f + i), gc);
  }
  for (int i = 0; i < 3; i++) {
    float t = 0.3f + 0.25f * i;
    int y = yof(t), x = xs_row[y] + (int) (swash_amp() * t) + 3 + (int) (hashf(i, 71) * 14 * t);
    gull_stand(x, y, i & 1, t > 0.6f ? 2 : 1);
  }
  Thief &g = thief;
  g.t -= dt;
  if (g.state == 0) {
    if (g.t < 0 && L.crowd > 0.2f && !L.cold) {
      for (int k = 0; k < 6; k++) {
        const Slot &s = slots[NSLOT - 1 - (int) (px::rnd() % 24)];
        int x, y;
        if (s.rank < L.crowd * NSLOT && s.type != 2 && slot_xy(s, x, y)) {
          g.tx = x + 4, g.ty = y - 1, g.x0 = -8, g.y0 = 20 + px::rnd() % 30, g.state = 1, g.t = 7;
          break;
        }
      }
      if (g.state == 0) g.t = 10;
    }
    return;
  }
  float u;
  if (g.state == 1) {
    u = 1 - g.t / 7;
    u = u * u * (3 - 2 * u);
    g.x = lerp(g.x0, g.tx, u), g.y = lerp(g.y0, g.ty, u) - sinf(u * PI) * 12;
    gull_fly((int) g.x, (int) g.y, 4, 0.5f * sinf(t_s * 5), gc);
    if (g.t <= 0) g.state = 2, g.t = 2.5f;
  } else if (g.state == 2) {
    gull_stand((int) g.tx, (int) g.ty, false, 2);
    if (g.t < 1.2f) px::rect((int) g.tx + 4, (int) g.ty - 4, 1, 3, C(0xF8D040));
    if (g.t <= 0) g.state = 3, g.t = 8;
  } else {
    u = 1 - g.t / 8;
    g.x = lerp(g.tx, W + 10, u * u), g.y = lerp(g.ty, 18, sqrtf(u));
    gull_fly((int) g.x, (int) g.y, 4, 0.5f * sinf(t_s * 5), gc);
    px::rect((int) g.x + 1, (int) g.y + 1, 1, 3, C(0xF8D040));  // the fry
    if (g.t <= 0) g.state = 0, g.t = 45 + px::rnd() % 50;
  }
}

// ---- Ferris wheel, lights, fireworks -------------------------------------------------------------------------------
inline void sky_put(int x, int y, uint16_t c) {  // only where the sky shows: behind the roofs
  if (x >= 0 && x < W && y >= 0 && y < HZ && stat[y * W + x] == KEY) px::buf[y * W + x] = c;
}
inline void sky_line(int x0, int y0, int x1, int y1, uint16_t c) {
  int n = std::max(abs(x1 - x0), abs(y1 - y0));
  for (int i = 0; i <= n; i++) sky_put(x0 + (x1 - x0) * i / std::max(1, n), y0 + (y1 - y0) * i / std::max(1, n), c);
}
inline float wheel_angle = 0;
inline void draw_wheel(float dt) {
  const Look &L = look;
  const int CX = 170, CY = 44, R = 18;
  bool lit = L.wheel == 2;
  if (L.wheel) wheel_angle += dt * TWO_PI / 70.0f;  // one turn in 70 s
  uint16_t steel = lit ? px::hex(0x5A5A70) : C(0xB8BEC8, L.night > 0.5f ? 1.6f : 1), dark = lit ? px::hex(0x404058) : C(0x8A909C, L.night > 0.5f ? 1.5f : 1);
  sky_line(CX, CY, CX - 8, CY + R + 6, dark), sky_line(CX, CY, CX + 8, CY + R + 6, dark);
  static const uint32_t BULB[4] = {0xFF5050, 0xFFD040, 0x50C8FF, 0xFF70D0};
  for (int k = 0; k < 12; k++) {
    float a = wheel_angle + k * TWO_PI / 12, c = cosf(a), s = sinf(a);
    int ex = CX + (int) lroundf(c * R), ey = CY + (int) lroundf(s * R);
    sky_line(CX, CY, ex, ey, steel);
    if (lit)
      for (int j = 4; j <= R; j += 4) {
        uint32_t bc = BULB[(k + j / 4) & 3];
        int bx = CX + (int) lroundf(c * j), by = CY + (int) lroundf(s * j);
        sky_put(bx, by, px::hex(bc));
      }
  }
  for (int i = 0; i < 72; i++) {
    float a = i * TWO_PI / 72;
    sky_put(CX + (int) lroundf(cosf(a) * R), CY + (int) lroundf(sinf(a) * R), lit ? px::hex(BULB[((i + (int) (t_s * 0.5f)) / 3) & 3]) : steel);
  }
  for (int k = 0; k < 12; k++) {  // gondolas hang level
    float a = wheel_angle + k * TWO_PI / 12;
    int ex = CX + (int) lroundf(cosf(a) * R), ey = CY + (int) lroundf(sinf(a) * R);
    uint16_t gc = lit ? px::hex(BULB[k & 3]) : C(SWIM[k % 8], L.night > 0.5f ? 1.5f : 0.9f);
    sky_put(ex, ey + 1, gc), sky_put(ex - 1, ey + 2, gc), sky_put(ex, ey + 2, gc), sky_put(ex + 1, ey + 2, gc);
  }
  sky_put(CX, CY, lit ? 0xFFFF : steel);
  if (lit) glow(CX, CY, R + 9, 34, 22, 30);
}
inline void night_lights() {
  const Look &L = look;
  if (L.night < 0.35f) return;
  if (L.kind == 'O') {
    for (int x = 8; x < 150; x += 5) {  // bulbs along the Pier rail and their shine on the water
      px::put(x, 82, px::hex(0xFFE0A0));
      px::add_light(x, 81, 50, 36, 10), px::add_light(x - 1, 82, 50, 36, 10), px::add_light(x + 1, 82, 50, 36, 10);
      for (int j = 0; j < 12; j++)
        if (x < xe_row[98 + j] - 1 && ((j + x) % 3)) px::add_light(x, 98 + j, 44 - j * 3, 32 - j * 2, 8);
    }
    glow(23, 76, 14, 60, 44, 14);
  }
  if (L.kind == 'N') {
    for (int x = VPX + 12; x < W; x++) {
      float t = (x - VPX - 8) / (float) (215 - VPX - 8);
      if (t > 0.05f && (x % (int) (6 + 22 * std::max(0.05f, t))) == 0) {
        int y = (int) (HZ + 0.5f * t * GR - (4 + 12 * t));
        px::rect(x - 1, y - 1, 3, 2, px::hex(0xFFE8B0));
        glow(x, y, 4 + (int) (8 * t), 70, 52, 18);
      }
    }
  }
}
struct Shell {
  float age = -1, life = 3, x = 0, y = 0, launch = 1;
  int hue = 0, n = 30, seed = 0;
};
inline Shell shells[4];
inline float next_shell = 0;
inline void draw_fireworks(float dt) {
  if (!look.fw) return;
  static const int HUE[6][3] = {{255, 80, 60}, {255, 200, 60}, {90, 220, 255}, {120, 255, 120}, {255, 120, 230}, {255, 255, 235}};
  next_shell -= dt;
  if (next_shell <= 0) {
    for (auto &s : shells)
      if (s.age < 0) {
        s.age = 0, s.launch = 1.1f, s.life = 3.0f + px::frand();
        s.x = px::irange(20, 130), s.y = px::irange(16, 46), s.hue = px::rnd() % 6, s.n = px::irange(44, 64), s.seed = px::rnd() & 0xFFFF;
        break;
      }
    next_shell = px::frange(2.0f, 3.8f);
  }
  for (auto &s : shells) {
    if (s.age < 0) continue;
    s.age += dt;
    const int *h = HUE[s.hue];
    if (s.age < s.launch) {  // rising
      float u = s.age / s.launch;
      int y = (int) lerp(84, s.y, sqrtf(u));
      for (int j = 0; j < 4; j++) px::add_light((int) s.x, y + j, 150 - j * 35, 120 - j * 30, 60 - j * 15);
      continue;
    }
    float a = s.age - s.launch, k = 1 - a / s.life;
    if (k <= 0) {
      s.age = -1;
      continue;
    }
    k *= k;
    float R = (20 + (s.seed % 12)) * (1 - expf(-2.2f * a)), fall = 2.6f * a * a;
    for (int i = 0; i < s.n; i++) {
      float ang = i * TWO_PI / s.n + (s.seed & 7), rr = R * (i & 1 ? 1.0f : 0.45f + 0.45f * hashf(i, s.seed));
      for (int tr = 0; tr < 5; tr++) {
        float q = 1 - tr * 0.06f, kk = std::min(1.0f, k * 1.8f) * (1 - tr * 0.2f);
        int x = (int) (s.x + cosf(ang) * rr * q), y = (int) (s.y + sinf(ang) * rr * q + fall * q);
        if (y >= SH || y < 0) continue;
        px::add_light(x, y, (int) (h[0] * kk), (int) (h[1] * kk), (int) (h[2] * kk));
        if (tr == 0) px::add_light(x + 1, y, (int) (h[0] * kk * 0.6f), (int) (h[1] * kk * 0.6f), (int) (h[2] * kk * 0.6f));
      }
    }
    if (a < 0.4f) glow((int) s.x, (int) s.y, 12, (int) (h[0] * 0.5f * (1 - a / 0.4f)), (int) (h[1] * 0.5f * (1 - a / 0.4f)), (int) (h[2] * 0.5f * (1 - a / 0.4f)));
    for (int y = 99; y < 132; y++) {  // colour on the water
      int xe = xe_row[y];
      for (int x = (int) s.x - 9; x <= (int) s.x + 9; x++)
        if (x >= 0 && x < xe - 1 && !over[y * W + x] && (hash2(x / 2, y) % 3) == 0) {
          float kk = k * 0.22f * (1 - fabsf(x - s.x) / 10.0f);
          px::add_light(x, y, (int) (h[0] * kk), (int) (h[1] * kk), (int) (h[2] * kk));
        }
    }
  }
}

// ---- weather in front of everything ---------------------------------------------------------------------------------
struct Drop {
  float x, y, v;
};
inline Drop drops[80];
inline float puff_x[18], puff_y[18], puff_a[18] = {-9, -9, -9, -9, -9, -9, -9, -9, -9, -9, -9, -9, -9, -9, -9, -9, -9, -9};
inline uint32_t flash_until = 0, next_flash = 0, flash_seed = 1;
inline void foreground_grass() {
  if (look.kind == 'N' || look.kind == 'W') return;
  bool green = look.month >= 5 && look.month <= 9;
  float sway = sinf(t_s * 0.55f) * (1.5f + std::min(look.wind, 12.0f) * 0.45f) + sinf(t_s * 0.21f) * 1.5f;
  for (int i = 0; i < 26; i++) {
    float bx = 198 + 44 * hashf(i, 81), len = 16 + 26 * hashf(i, 82) * (look.kind == 'G' ? 1.25f : 1), lean = -6 + 14 * hashf(i, 83);
    uint16_t c = green ? CM(0x4E7A3C, 0x9AB060, hashf(i, 84)) : CM(0xA8924E, 0xD8C080, hashf(i, 84));
    int x0 = (int) bx, y0 = SH - 1;
    for (int j = 1; j <= 6; j++) {
      float u = j / 6.0f;
      int x1 = (int) (bx + (lean + sway * (0.6f + 0.4f * hashf(i, 85))) * u * u), y1 = SH - 1 - (int) (len * u * (1 - 0.18f * u));
      px::line(x0, y0, x1, y1, c);
      if (j < 4 && x0 + 1 < W) px::line(x0 + 1, y0, x1 + 1, y1, c);
      x0 = x1, y0 = y1;
    }
    if (look.snow && (i & 3) == 0) px::rect((int) bx - 2, SH - 3, 5, 3, C(0xF0F3F8));
  }
}
inline void weather(float dt) {
  const Look &L = look;
  uint32_t now = esphome::millis();
  if (L.smoke) {  // sea smoke: slow columns drifting off the water
    uint16_t sc = rgbi(L.fr + 34, L.fg + 34, L.fb + 34);
    for (int i = 0; i < 18; i++) {
      if (puff_a[i] <= 0) puff_x[i] = px::frange(-10, 150), puff_y[i] = px::frange(HZ + 1, SH - 8), puff_a[i] = puff_a[i] < -5 ? px::frand() : 1;
      puff_a[i] -= dt / 16.0f, puff_y[i] -= dt * 1.3f, puff_x[i] += dt * 1.6f;
      float t = clampf(tof((int) puff_y[i]) + 0.1f, 0.05f, 1), k = sinf(clampf(puff_a[i], 0, 1) * PI);
      int rx = (int) (6 + 22 * t), ry = (int) (2 + 7 * t);
      for (int j = -ry; j <= ry; j++)
        for (int x = -rx; x <= rx; x++) {
          float d = (float) (x * x) / (rx * rx) + (float) (j * j) / (ry * ry);
          int px_ = (int) puff_x[i] + x + j, py = (int) puff_y[i] + j;
          if (d < 1 && py >= 0 && py < SH && px_ >= 0 && px_ < xe_row[std::max(HZ, py)] + 4) blend(px_, py, sc, (int) (15 * k * (1 - d) + 0.5f));
        }
    }
  }
  if (L.fog > 0.02f) {
    uint16_t fc = rgbi(L.fr, L.fg, L.fb);
    for (int y = 0; y < SH; y++) {
      int k = fog_row[y];
      if (!k) continue;
      uint16_t *row = px::buf + y * W;
      for (int x = 0; x < W; x++) row[x] = bl(row[x], fc, k);
    }
  }
  if (L.rain || L.snowing) {
    int n = L.snowing ? 70 : (L.storm ? 80 : 50);
    uint16_t c = L.snowing ? C(0xFFFFFF, 1.2f) : rgbi(L.fr + 20, L.fg + 22, L.fb + 26);
    float slant = clampf(L.wind * 0.06f, 0, 0.6f);
    for (int i = 0; i < n; i++) {
      Drop &d = drops[i];
      if (d.v == 0 || d.y > SH) d.x = px::frange(-40, W), d.y = d.v == 0 ? px::frange(0, SH) : -4, d.v = L.snowing ? px::frange(9, 17) : px::frange(95, 130);
      d.y += d.v * dt;
      d.x += d.v * dt * slant + (L.snowing ? sinf(t_s * 0.8f + i) * 0.12f : 0);
      if (L.snowing) px::put((int) d.x, (int) d.y, c), (i & 1 ? px::put((int) d.x + 1, (int) d.y, c) : (void) 0);
      else
        for (int j = 0; j < 5; j++) blend((int) (d.x - j * slant), (int) d.y - j, c, 11);
    }
  }
  if (L.storm) {  // a bolt now and then, held for a quarter second
    if (now > next_flash) flash_until = now + 260, next_flash = now + 9000 + px::rnd() % 13000, flash_seed = px::rnd();
    if (now < flash_until) {
      int x = 30 + flash_seed % 150, y = 0;
      for (int yy = 0; yy < HZ; yy++)
        for (int xx = 0; xx < W; xx++) px::buf[yy * W + xx] = bl(px::buf[yy * W + xx], 0xDEFF, 6);
      for (int s = 0; y < HZ - 2; s++) {
        int nx = x + (int) (hash2(s, flash_seed) % 9) - 4, ny = y + 3 + (int) (hash2(s, flash_seed + 1) % 6);
        px::line(x, y, nx, std::min(ny, HZ - 1), 0xFFFF);
        x = nx, y = ny;
      }
    }
  }
}

// ---- strip -------------------------------------------------------------------------------------------------------------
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
inline uint16_t score_colour(float s) {
  return s >= 7 ? px::hex(0x6EDC7A) : s >= 4 ? px::hex(0xFFD15A) : s >= 2 ? px::hex(0xE8A070) : px::hex(0x8FA4BC);
}
inline uint16_t rip_colour(char r) { return r == 'H' ? px::hex(0xFF6A5A) : r == 'M' ? px::hex(0xFFD15A) : px::hex(0x6EDC7A); }
inline int F(float c) { return (int) lroundf(c * 1.8f + 32); }
inline void draw_strip(Beach *s) {
  px::rect(0, SH, W, H - SH, px::hex(0x0A141E));
  px::hline(0, SH, W, px::hex(0x22364A));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C);
  char b[80], t1[12];
  int y = SH + 4;
  if (!s) {
    px::text(3, y, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  clock_str(t1, sizeof t1, now_minute(s));
  int cx = W - 3 - px::text_width(t1);
  px::text(cx, y, t1, dim);
  fit(3, y, s->name.c_str(), white, cx - 6);
  y += 10;
  if (!std::isnan(s->score)) {
    snprintf(b, sizeof b, "BEACH DAY SCORE %d/10", (int) lroundf(s->score));
    px::text(3, y, b, score_colour(s->score));
  }
  snprintf(b, sizeof b, "RIP %s%s", s->rip == 'H' ? "HIGH" : s->rip == 'M' ? "MOD" : "LOW", s->rip_src == "EST" ? " EST" : "");
  px::text(W - 3 - px::text_width(b), y, b, rip_colour(s->rip));
  y += 9;
  std::string l;
  if (!std::isnan(s->atmp)) snprintf(b, sizeof b, "AIR %d*F  ", F(s->atmp)), l += b;
  if (!std::isnan(s->wtmp)) snprintf(b, sizeof b, "WATER %d*F  ", F(s->wtmp)), l += b;
  if (!std::isnan(s->uv)) snprintf(b, sizeof b, "UV %d", (int) lroundf(s->uv)), l += b;
  fit(3, y, l.c_str(), white);
  y += 9;
  l.clear();
  if (!std::isnan(s->wspd)) snprintf(b, sizeof b, "WIND %s %d MPH  ", compass(nz(s->wdir, 0)), (int) lroundf(s->wspd * 2.237f)), l += b;
  if (!std::isnan(s->wvht)) {
    float ft = s->wvht * FT;
    if (ft < 1) snprintf(b, sizeof b, "SURF UNDER 1 FT");
    else if (!std::isnan(s->wper)) snprintf(b, sizeof b, "SURF %d FT %dS", (int) lroundf(ft), (int) lroundf(s->wper));
    else snprintf(b, sizeof b, "SURF %d FT", (int) lroundf(ft));
    l += b;
  }
  fit(3, y, l.c_str(), dim);
  y += 9;
  l.clear();
  if (!std::isnan(s->tide)) {
    float r = nz(s->rate, 0), span = nz(s->hi_all, 3) - nz(s->lo_all, 0);
    snprintf(b, sizeof b, "TIDE %s", fabsf(r) < span * 0.03f ? "SLACK" : r > 0 ? "RISING" : "FALLING"), l += b;
    for (int k = 0; k < 2; k++) {
      char kind = k ? s->n2 : s->n1;
      float mn = k ? s->n2min : s->n1min;
      if (!kind || std::isnan(mn)) continue;
      clock_str(t1, sizeof t1, mn);
      snprintf(b, sizeof b, "  %s %s", kind == 'H' ? "HIGH" : "LOW", t1), l += b;
    }
  } else l = "TIDE -";
  fit(3, y, l.c_str(), px::hex(0x7CC4FF));
  (void) faint;
}

// ---- today's hours ------------------------------------------------------------------------------------------------------
inline void draw_chart() {
  Beach *s = selected();
  uint16_t bg = px::hex(0x0A141E), white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x42566C), grid = px::hex(0x1A2A3A);
  px::fill(bg);
  if (!s) {
    px::text_center(W / 2, 110, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  char b[64], t1[12];
  fit(3, 4, s->name.c_str(), white, W - 50);
  px::text(W - 3 - px::text_width("TODAY"), 4, "TODAY", dim);
  const int X0 = 12, BW = 9, Y0 = 34, Y1 = 118, TY0 = 142, TY1 = 204;
  float nm = now_minute(s);
  auto xm = [&](float minute) { return X0 + (int) lroundf(minute / 1440.0f * (BW * 24)); };
  // night shading from the sun's times
  for (int x = X0; x < X0 + BW * 24; x++) {
    float m = (x - X0) * 1440.0f / (BW * 24);
    bool night = !std::isnan(s->rise) && !std::isnan(s->set) && (m < s->rise || m > s->set);
    if (night) px::vline(x, Y0 - 4, TY1 - Y0 + 8, px::hex(0x060C14));
  }
  px::text(3, 17, "BEACH DAY SCORE BY HOUR", dim);
  for (int g = 0; g <= 10; g += 5) px::hline(X0, Y1 - g * (Y1 - Y0) / 10, BW * 24, grid);
  int best = -1;
  for (int h = 0; h < 24; h++)
    if (s->hs[h] != NONE16 && (best < 0 || s->hs[h] > s->hs[best])) best = h;
  for (int h = 0; h < 24; h++) {
    if (s->hs[h] == NONE16) continue;
    float sc = s->hs[h] / 10.0f;
    int hh = std::max(1, (int) lroundf(sc * (Y1 - Y0) / 10)), x = X0 + h * BW;
    uint16_t c = score_colour(sc);
    if (h < (int) (nm / 60)) c = bl(c, bg, 20);  // hours gone by
    px::rect(x + 1, Y1 - hh, BW - 2, hh, c);
    if (h == best && sc >= 1) px::rect(x + 1, Y1 - hh - 3, BW - 2, 1, white);
  }
  for (int h = 0; h <= 24; h += 6) {
    snprintf(b, sizeof b, "%d%c", h % 12 == 0 ? 12 : h % 12, h % 24 < 12 ? 'A' : 'P');
    int x = X0 + h * BW;
    px::vline(x, Y1 + 1, 3, faint), px::vline(x, TY1 + 1, 3, faint);
    px::text(std::max(1, std::min(W - 1 - px::text_width(b), x - px::text_width(b) / 2)), Y1 + 6, b, faint);
  }
  if (best >= 0) {
    snprintf(b, sizeof b, "BEST %d%c  %d/10", best % 12 == 0 ? 12 : best % 12, best < 12 ? 'A' : 'P', (int) lroundf(s->hs[best] / 10.0f));
    px::text(W - 3 - px::text_width(b), 17, b, score_colour(s->hs[best] / 10.0f));
  }
  // tide curve
  float lo = 1e9, hi = -1e9;
  for (int i = 0; i < NCURVE; i++)
    if (s->ht[i] != NONE16) lo = std::min(lo, (float) s->ht[i]), hi = std::max(hi, (float) s->ht[i]);
  if (hi > lo) {
    int py = -1;
    for (int x = X0; x <= X0 + BW * 24; x++) {
      float fi = (x - X0) * 1440.0f / (BW * 24) / s->step;
      int i = std::min(NCURVE - 2, (int) fi);
      if (s->ht[i] == NONE16 || s->ht[i + 1] == NONE16) continue;
      float v = lerp(s->ht[i], s->ht[i + 1], fi - i);
      int y = TY1 - (int) lroundf((v - lo) / (hi - lo) * (TY1 - TY0));
      px::vline(x, y, TY1 - y + 1, px::hex(0x12304A));
      if (py >= 0) px::line(x - 1, py, x, y, px::hex(0x7CC4FF));
      py = y;
    }
    for (int i = 1; i < NCURVE - 1; i++) {  // label the highs and lows
      if (s->ht[i - 1] == NONE16 || s->ht[i + 1] == NONE16) continue;
      bool top = s->ht[i] >= s->ht[i - 1] && s->ht[i] > s->ht[i + 1], bot = s->ht[i] <= s->ht[i - 1] && s->ht[i] < s->ht[i + 1];
      if (!top && !bot) continue;
      snprintf(b, sizeof b, "%.1f", s->ht[i] / 100.0f * FT);
      int x = xm(i * s->step), tw = px::text_width(b);
      int y = TY1 - (int) lroundf((s->ht[i] - lo) / (hi - lo) * (TY1 - TY0));
      px::text(std::max(1, std::min(W - 1 - tw, x - tw / 2)), top ? y - 9 : y - 10, b, top ? white : dim);
    }
  }
  int nx = xm(nm);
  for (int y = Y0 - 4; y <= TY1; y += 2) px::put(nx, y, white);
  clock_str(t1, sizeof t1, nm);
  snprintf(b, sizeof b, "NOW %s", t1);
  px::text(3, 226, b, white);
  std::string l;
  if (!std::isnan(s->rise)) clock_str(t1, sizeof t1, s->rise), snprintf(b, sizeof b, "SUN %s", t1), l += b;
  if (!std::isnan(s->set)) clock_str(t1, sizeof t1, s->set), snprintf(b, sizeof b, " - %s", t1), l += b;
  px::text(W - 3 - px::text_width(l.c_str()), 226, l.c_str(), dim);
  px::text(3, 214, "TIDE, FEET ABOVE LOW WATER", faint);
}

// ---- data, touch, frame ---------------------------------------------------------------------------------------------------
inline float fnum(const std::string &s) { return s.empty() ? NAN : strtof(s.c_str(), nullptr); }
inline void parse_csv(const std::string &csv, int16_t *out, int n) {
  size_t p = 0;
  for (int i = 0; i < n; i++) {
    out[i] = NONE16;
    if (p > csv.size()) continue;
    size_t e = csv.find(',', p);
    if (e == std::string::npos) e = csv.size();
    if (e > p) out[i] = (int16_t) atoi(csv.c_str() + p);
    p = e + 1;
  }
}
inline Beach *find(const std::string &id) {
  for (auto &b : beaches)
    if (b.id == id) return &b;
  return nullptr;
}
inline void select_changed() {
  Beach *b = selected();
  make_slots(b ? b->kind : 'O');
  set_level();
  update_look();
  reset_castles();
  sky_first = true;
  thief = Thief();
  for (auto &d : drops) d.v = 0;
  for (auto &s : shells) s.age = -1;
}
inline void update(const std::string &data) {
  size_t pos = 0;
  static std::string f[52];
  bool got = false;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 52);
    if (n >= 3 && f[0] == "sky") {
      moon_phase = nz(fnum(f[2]), 0.5f);
    } else if (n >= 50 && f[0] == "b") {
      Beach *s = find(f[1]);
      if (!s) {
        if (beaches.size() >= 8) continue;
        beaches.emplace_back();
        s = &beaches.back();
        s->id = f[1];
      }
      auto ch = [&](int i, char d) { return f[i].empty() ? d : f[i][0]; };
      s->name = f[2], s->kind = ch(3, 'O'), s->lat = fnum(f[4]), s->lon = fnum(f[5]), s->now_min = fnum(f[6]);
      s->dow = atoi(f[7].c_str()), s->month = atoi(f[8].c_str()), s->day = atoi(f[9].c_str());
      s->atmp = fnum(f[10]), s->feels = fnum(f[11]), s->wtmp = fnum(f[12]), s->wtsrc = ch(13, 'B'), s->cloud = fnum(f[14]);
      s->wcode = fnum(f[15]), s->wspd = fnum(f[16]), s->gst = fnum(f[17]), s->wdir = fnum(f[18]), s->precip = fnum(f[19]);
      s->vis = fnum(f[20]), s->uv = fnum(f[21]), s->snow = fnum(f[22]), s->wvht = fnum(f[23]), s->wper = fnum(f[24]);
      s->wvsrc = ch(25, 'B'), s->swh = fnum(f[26]), s->swp = fnum(f[27]), s->tide = fnum(f[28]), s->rate = fnum(f[29]);
      s->n1 = ch(30, 0), s->n1min = fnum(f[31]), s->n1h = fnum(f[32]), s->n2 = ch(33, 0), s->n2min = fnum(f[34]), s->n2h = fnum(f[35]);
      s->lo_all = fnum(f[36]), s->hi_all = fnum(f[37]), s->rip = ch(38, 'L'), s->rip_src = f[39], s->score = fnum(f[40]);
      s->crowd = fnum(f[41]), s->wheel = atoi(f[42].c_str()), s->fw = atoi(f[43].c_str()), s->sun_el = fnum(f[44]);
      s->sun_az = fnum(f[45]), s->moon_el = fnum(f[46]), s->moon_az = fnum(f[47]), s->rise = fnum(f[48]), s->set = fnum(f[49]);
      s->rx = esphome::millis();
      got = true;
    } else if (n >= 3 && f[0] == "hs") {
      Beach *s = find(f[1]);
      if (s) parse_csv(f[2], s->hs, 24);
    } else if (n >= 4 && f[0] == "ht") {
      Beach *s = find(f[1]);
      if (!s) continue;
      s->step = std::max(1, atoi(f[2].c_str()));
      parse_csv(f[3], s->ht, NCURVE);
    }
  }
  if (!got) return;
  bool first = rx_ms == 0;
  rx_ms = esphome::millis();
  Beach *s = selected();
  if (first) select_changed();
  else if (s && s->rx == rx_ms) set_level(), update_look();
}
inline void set_time(bool valid, int h, int m) {}

inline void select_step(int d) {
  if (beaches.empty()) return;
  int i = 0, n = (int) beaches.size();
  for (int k = 0; k < n; k++)
    if (beaches[k].id == sel_id) i = k;
  sel_id = beaches[(i + d + n) % n].id;
  select_changed();
}
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  if (e == px::SWIPE_UP) view = 1;
  else if (e == px::SWIPE_DOWN) view = 0;
  else if (e == px::TAP || e == px::SWIPE_LEFT) select_step(1);
  else if (e == px::SWIPE_RIGHT) select_step(-1);
}

// Boot only asks for a start; the buffers (all in PSRAM) are taken on the first frame, and a failed
// allocation is tried again later instead of drawing through a null pointer.
inline bool want_start = false, ready = false;
inline void init() { want_start = true; }
inline bool start() {
  auto ps = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); };
  if (!sky) sky = (uint16_t *) ps(W * (HZ + 1) * 2);
  if (!sky_back) sky_back = (uint16_t *) ps(W * (HZ + 1) * 2);
  if (!stat) stat = (uint16_t *) ps(W * H * 2);
  if (!over) over = (uint8_t *) ps(W * SH);
  if (!cloud_tile) cloud_tile = (uint8_t *) ps(256 * 64);
  if (!sky || !sky_back || !stat || !over || !cloud_tile) return false;
  for (int y = 0; y < SH; y++) PW[y] = y <= HZ ? 0 : powf(tof(y), 0.8f);
  make_clouds();
  make_slots('O');
  set_level();
  update_look();
  last_ms = esphome::millis();
  return true;
}

inline uint32_t stat_us = 0, stat_max = 0, stat_n = 0, stat_at = 0;

inline void draw_scene(Beach *s, float dt) {
  const Look &L = look;
  if (frame_no % 12 == 0) {
    set_level();
    if ((int) lroundf(shore_x(SH - 1, L.f)) != stat_xs) stat_dirty = true;
  }
  if (frame_no % 750 == 0 && s) update_look();  // the sun moves on between messages
  cloud_x += dt * (0.5f + std::min(L.wind, 14.0f) * 0.12f);
  sky_step();
  if (stat_dirty) build_stat();
  for (int i = 0; i < W * HZ; i++) px::buf[i] = stat[i] == KEY ? sky[i] : stat[i];
  memcpy(px::buf + W * HZ, stat + W * HZ, W * (SH - HZ) * 2);
  if (L.kind == 'O') draw_wheel(dt);
  draw_water();
  night_lights();
  draw_fireworks(dt);
  draw_surfers();
  draw_swimmers();
  // back to front on the sand
  int shown = (int) lroundf(L.crowd * NSLOT), chair_y = yof(0.5f), prev_y = HZ;
  bool chair_done = false;
  for (int i = 0; i <= NSLOT; i++) {
    int y = i < NSLOT ? yof(slots[i].t) : SH;
    draw_walkers(dt, prev_y, y);
    prev_y = y;
    if (!chair_done && y >= chair_y) draw_chair(s), chair_done = true;
    if (i == NSLOT) break;
    const Slot &sl = slots[i];
    int x, yy;
    if (sl.rank < shown && L.sun_el > -5 + (L.fw ? -90 : 0) && slot_xy(sl, x, yy)) draw_group(sl, x, yy);
  }
  draw_castles(dt);
  draw_kites();
  draw_gulls(dt);
  foreground_grass();
  weather(dt);
  if (L.kind == 'W')  // Waikiki looks the other way along the sand: sea on the right
    for (int y = 0; y < SH; y++) std::reverse(px::buf + y * W, px::buf + y * W + W);
  draw_strip(s);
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
  if (rx_ms && now - rx_ms > 3600000) beaches.clear(), rx_ms = 0, select_changed();
  Beach *s = selected();
  if (view == 1) draw_chart();
  else draw_scene(s, dt);
  px::present();
  uint32_t us = esphome::micros() - t0;
  stat_us += us, stat_n++;
  if (us > stat_max) stat_max = us;
  if (now - stat_at > 60000) {
    if (stat_n) ESP_LOGI("beachday", "frame avg %u us, max %u us (%u frames)", (unsigned) (stat_us / stat_n), (unsigned) stat_max, (unsigned) stat_n);
    stat_us = stat_max = stat_n = 0;
    stat_at = now;
  }
}

}  // namespace beachday

#pragma GCC pop_options
