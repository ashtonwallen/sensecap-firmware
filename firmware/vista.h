// Shared pieces for the still-camera scene firmwares drawn at 240x240 (lookout.h, iceout.h, volcano.h):
// the canvas size, small maths, hour-of-day light and sky colours, sun, moon and stars, soft puffs for smoke
// and steam, a tiny 3x5 font, strip helpers, line maps stored as longitude / latitude, and data parsing.
// Include from the firmware header before anything else; it sets the canvas and pulls in pixels.h.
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

namespace vista {

static_assert(px::W == 240 && px::H == 240, "vista.h must be included before pixels.h");

static const int W = 240, H = 240, SH = 190;   // scene height; the strip is below
static const float PI = 3.14159265f, TWO_PI = 6.2831853f, DEG = 0.017453293f, MPH = 2.23694f;
static const int16_t NONE16 = -32768;

inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float smooth(float a, float b, float v) {
  float t = clampf((v - a) / (b - a), 0, 1);
  return t * t * (3 - 2 * t);
}
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float nz(float v, float d) { return std::isnan(v) ? d : v; }
// RGB565 with greys kept neutral: 5-6-5 rounding otherwise bands cloud and snow in green and pink.
inline uint16_t rgbi(int r, int g, int b) {
  r = r < 0 ? 0 : (r > 255 ? 255 : r), g = g < 0 ? 0 : (g > 255 ? 255 : g), b = b < 0 ? 0 : (b > 255 ? 255 : b);
  int r5 = r >> 3, g6 = g >> 2, b5 = b >> 3;
  if (abs(g6 - r5 - b5) <= 2 && abs(r5 - b5) <= 3) g6 = r5 + b5;
  return (uint16_t) ((r5 << 11) | (g6 << 5) | b5);
}
inline uint32_t hash2(int a, int b) {
  uint32_t h = (uint32_t) a * 374761393u + (uint32_t) b * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
inline float hashf(int a, int b) { return (hash2(a, b) & 0xFFFF) / 65536.0f; }
// value noise, 0..1
inline float noise1(float x, int seed) {
  int i = (int) floorf(x);
  float f = x - i;
  f = f * f * (3 - 2 * f);
  return lerp(hashf(i, seed), hashf(i + 1, seed), f);
}
inline float noise2(float x, float y, int seed) {
  int i = (int) floorf(x), j = (int) floorf(y);
  float fx = x - i, fy = y - j;
  fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
  return lerp(lerp(hashf(i, j * 131 + seed), hashf(i + 1, j * 131 + seed), fx),
              lerp(hashf(i, (j + 1) * 131 + seed), hashf(i + 1, (j + 1) * 131 + seed), fx), fy);
}
inline float fbm1(float x, int seed, int oct = 4) {
  float s = 0, a = 0.5f, n = 0;
  for (int o = 0; o < oct; o++) s += a * noise1(x, seed + o * 17), n += a, x *= 2.03f, a *= 0.5f;
  return s / n;
}
inline float fbm2(float x, float y, int seed, int oct = 3) {
  float s = 0, a = 0.5f, n = 0;
  for (int o = 0; o < oct; o++) s += a * noise2(x, y, seed + o * 19), n += a, x *= 2.03f, y *= 2.03f, a *= 0.5f;
  return s / n;
}
inline uint16_t avg(uint16_t a, uint16_t b) { return (uint16_t) (((a & 0xF7DE) >> 1) + ((b & 0xF7DE) >> 1)); }

// ---- light by the hour ---------------------------------------------------------------------------------
struct Light {
  float sun_el = 30, sun_az = 180, moon_el = -20, moon_az = 0, phase = 0.5f, cover = 0.2f;
  float l = 1, lr = 1, lg = 1, lb = 1, warm = 0, dark = 0;   // dark: 0 day .. 1 full night
  bool night = false;
  int hr = 180, hg = 200, hb = 220, zr = 60, zg = 110, zb = 190;   // horizon and zenith sky
};
struct SkyKey {
  float el;
  uint8_t hr, hg, hb, zr, zg, zb;
};
static const SkyKey SKYK[] = {
    {-18, 12, 18, 34, 4, 7, 18},       {-12, 22, 28, 52, 8, 12, 28},      {-7, 60, 56, 92, 14, 22, 52},
    {-3, 196, 110, 104, 40, 54, 108},  {0, 244, 152, 106, 62, 92, 156},   {4, 248, 200, 144, 78, 126, 194},
    {10, 196, 216, 228, 62, 126, 208}, {30, 170, 204, 232, 44, 104, 198}, {90, 164, 200, 232, 34, 90, 188},
};
// Fills in the light and the sky colours from the sun, moon and cloud cover already set in L.
inline void set_light(Light &L) {
  float se = L.sun_el;
  int n = sizeof(SKYK) / sizeof(SKYK[0]), i = 1;
  while (i < n - 1 && se > SKYK[i].el) i++;
  const SkyKey &a = SKYK[i - 1], &b = SKYK[i];
  float t = clampf((se - a.el) / (b.el - a.el), 0, 1);
  L.hr = lerp(a.hr, b.hr, t), L.hg = lerp(a.hg, b.hg, t), L.hb = lerp(a.hb, b.hb, t);
  L.zr = lerp(a.zr, b.zr, t), L.zg = lerp(a.zg, b.zg, t), L.zb = lerp(a.zb, b.zb, t);
  float l = se > 8 ? 1.0f : se > 0 ? lerp(0.68f, 1.0f, se / 8) : se > -6 ? lerp(0.40f, 0.68f, (se + 6) / 6)
            : se > -12 ? lerp(0.27f, 0.40f, (se + 12) / 6) : 0.27f;
  if (L.moon_el > 0 && se < -6) l += 0.13f * sinf(L.phase * PI) * (1 - L.cover * 0.8f);
  l *= 1.0f - 0.26f * L.cover * L.cover;
  L.l = clampf(l, 0.23f, 1);
  L.night = se < -5;
  L.dark = smooth(2, -10, se);
  L.warm = (se > -6 && se < 9) ? clampf(1 - fabsf(se - 1) / 7, 0, 1) * (1 - L.cover * 0.6f) : 0;
  float cool = smooth(0, -9, se);
  L.lr = L.l * (1 + 0.16f * L.warm - 0.22f * cool), L.lg = L.l * (1 - 0.06f * L.warm - 0.06f * cool);
  L.lb = L.l * (1 - 0.20f * L.warm + 0.30f * cool);
  float grey = (L.hr + L.hg + L.hb) / 3.0f, ov = L.cover * L.cover * 0.8f;
  L.hr = lerp(L.hr, grey * 0.9f, ov), L.hg = lerp(L.hg, grey * 0.92f, ov), L.hb = lerp(L.hb, grey * 0.97f, ov);
  grey = (L.zr + L.zg + L.zb) / 3.0f;
  L.zr = lerp(L.zr, grey, ov), L.zg = lerp(L.zg, grey, ov), L.zb = lerp(L.zb, grey * 1.05f, ov);
}
// A stand-in sun from the clock while no data has arrived.
inline void clock_sun(Light &L, bool ok, int h, int m) {
  if (!ok) return;
  float hr = h + m / 60.0f;
  L.sun_el = 40 * sinf((hr - 6.5f) / 12 * PI) - (hr < 6.5f || hr > 18.5f ? 10 : 0);
  L.sun_az = 180 + (hr - 12) * 15;
}
inline void lit_rgb(const Light &L, uint32_t hex, float k, float &r, float &g, float &b) {
  r = ((hex >> 16) & 255) * L.lr * k, g = ((hex >> 8) & 255) * L.lg * k, b = (hex & 255) * L.lb * k;
}
inline uint16_t lit(const Light &L, uint32_t hex, float k = 1) {
  float r, g, b;
  lit_rgb(L, hex, k, r, g, b);
  return rgbi((int) r, (int) g, (int) b);
}
// Where a sky body sits for a camera heading (degrees), focal length (pixels) and horizon row.
inline bool sky_xy(float el_deg, float az_deg, float head, float foc, int hz, int &x, int &y) {
  float rel = az_deg - head;
  while (rel > 180) rel -= 360;
  while (rel < -180) rel += 360;
  if (fabsf(rel) > 70) return false;
  x = W / 2 + (int) (tanf(rel * DEG) * foc);
  y = hz - (int) (tanf(clampf(el_deg, -30, 80) * DEG) * foc);
  return x > -14 && x < W + 14 && y > -14;
}

// ---- blending ---------------------------------------------------------------------------------------------
inline void blend(int x, int y, int r, int g, int b, int a) {   // a 0..256
  if (x < 0 || y < 0 || x >= W || y >= SH || a <= 0) return;
  uint16_t c = px::buf[y * W + x];
  int r0 = (c >> 11) << 3, g0 = ((c >> 5) & 63) << 2, b0 = (c & 31) << 3;
  px::buf[y * W + x] = rgbi(r0 + (((r - r0) * a) >> 8), g0 + (((g - g0) * a) >> 8), b0 + (((b - b0) * a) >> 8));
}
// A soft round puff: opaque-ish centre fading to nothing at the rim. alpha 0..1 at the centre.
inline void puff(float cx, float cy, float rad, int r, int g, int b, float alpha) {
  int x0 = (int) (cx - rad), x1 = (int) (cx + rad) + 1, y0 = (int) (cy - rad), y1 = (int) (cy + rad) + 1;
  float inv = 1.0f / (rad * rad);
  for (int y = std::max(0, y0); y <= y1 && y < SH; y++)
    for (int x = std::max(0, x0); x <= x1 && x < W; x++) {
      float d = ((x - cx) * (x - cx) + (y - cy) * (y - cy)) * inv;
      if (d >= 1) continue;
      float k = 1 - d;
      blend(x, y, r, g, b, (int) (alpha * 256 * k * (2 - k)));
    }
}
inline void glow(int cx, int cy, int rad, int r, int g, int b) {   // additive light, scene only
  for (int j = -rad; j <= rad; j++)
    for (int i = -rad; i <= rad; i++) {
      int d2 = i * i + j * j;
      if (d2 > rad * rad || cy + j >= SH) continue;
      float k = 1 - sqrtf((float) d2) / rad;
      k *= k;
      px::add_light(cx + i, cy + j, (int) (r * k), (int) (g * k), (int) (b * k));
    }
}

// ---- sun, moon, stars -----------------------------------------------------------------------------------------
// redden 0..1: smoke or ash between here and the sun (an orange, then red, rayless disc).
inline void draw_sun(const Light &L, int x, int y, float redden = 0, int y_max = SH) {
  float low = smooth(12, -1, L.sun_el);
  int r = 255, g = (int) lerp(lerp(246, 150, low), 70, redden), b = (int) lerp(lerp(214, 70, low), 30, redden);
  int halo = (int) (lerp(26, 18, low) * (1 - redden) * (1 - L.cover * 0.7f));
  for (int j = -halo; j <= halo; j++)
    for (int i = -halo; i <= halo; i++) {
      float d = sqrtf((float) (i * i + j * j));
      if (d >= halo || y + j >= y_max) continue;
      float k = 1 - d / halo;
      blend(x + i, y + j, r, g, b, (int) (150 * k * k));
    }
  int rad = 5;
  for (int j = -rad; j <= rad; j++)
    for (int i = -rad; i <= rad; i++)
      if (i * i + j * j <= rad * rad + 2 && y + j < y_max && y + j >= 0) px::put(x + i, y + j, rgbi(r, g, b));
}
inline void draw_moon(const Light &L, int x, int y, float redden = 0, int y_max = SH) {
  int rad = 5;
  float lim = (L.phase < 0.5f ? L.phase : 1 - L.phase) * 4 - 1;   // -1 new .. 1 full, terminator position
  bool waxing = L.phase < 0.5f;
  float day = 1 - L.dark;
  for (int j = -rad; j <= rad; j++)
    for (int i = -rad; i <= rad; i++) {
      if (i * i + j * j > rad * rad + 2 || y + j >= y_max) continue;
      float half = sqrtf((float) (rad * rad + 2 - j * j));
      float u = (waxing ? i : -i) / half;   // 1 at the lit limb
      bool on = u > -lim;
      if (on) blend(x + i, y + j, 244, (int) lerp(240, 170, redden), (int) lerp(226, 110, redden), (int) lerp(256, 150, day));
      else if (day < 0.5f) blend(x + i, y + j, 40, 46, 62, 120);
    }
}
inline void draw_stars(const Light &L, int y_max, float clear = 1) {
  float a = L.dark * (1 - L.cover) * clear;
  if (a < 0.15f) return;
  for (int i = 0; i < 90; i++) {
    int x = hash2(i, 77) % W, y = hash2(i, 78) % std::max(1, y_max);
    int v = 90 + (int) (hash2(i, 79) % 150);
    v = (int) (v * a);
    px::add_light(x, y, v, v, (int) (v * 1.1f));
  }
}

// ---- small text -------------------------------------------------------------------------------------------------
static const uint8_t TINY[36][5] = {
    {2, 5, 7, 5, 5}, {6, 5, 6, 5, 6}, {3, 4, 4, 4, 3}, {6, 5, 5, 5, 6}, {7, 4, 6, 4, 7}, {7, 4, 6, 4, 4}, {3, 4, 5, 5, 3},
    {5, 5, 7, 5, 5}, {7, 2, 2, 2, 7}, {1, 1, 1, 5, 2}, {5, 5, 6, 5, 5}, {4, 4, 4, 4, 7}, {5, 7, 5, 5, 5}, {6, 5, 5, 5, 5},
    {2, 5, 5, 5, 2}, {6, 5, 6, 4, 4}, {2, 5, 5, 7, 3}, {6, 5, 6, 5, 5}, {3, 4, 2, 1, 6}, {7, 2, 2, 2, 2}, {5, 5, 5, 5, 7},
    {5, 5, 5, 5, 2}, {5, 5, 5, 7, 5}, {5, 5, 2, 5, 5}, {5, 5, 2, 2, 2}, {7, 1, 2, 4, 7}, {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7},
    {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1}, {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7},
    {7, 5, 7, 1, 7}};
inline int tiny_width(const char *s) { return (int) strlen(s) * 4 - 1; }
inline void tiny(int x, int y, const char *s, uint16_t c) {
  for (; *s; s++, x += 4) {
    char ch = (*s >= 'a' && *s <= 'z') ? *s - 32 : *s;
    int i = (ch >= 'A' && ch <= 'Z') ? ch - 'A' : (ch >= '0' && ch <= '9') ? 26 + ch - '0' : -1;
    if (ch == '-') px::hline(x, y + 2, 3, c);
    if (ch == '.') px::put(x + 1, y + 4, c);
    if (ch == '%') px::put(x, y, c), px::put(x + 2, y + 4, c), px::put(x + 2, y + 1, c), px::put(x + 1, y + 2, c), px::put(x, y + 3, c);
    if (i < 0) continue;
    for (int r = 0; r < 5; r++)
      for (int k = 0; k < 3; k++)
        if (TINY[i][r] & (4 >> k)) px::put(x + k, y + r, c);
  }
}
// One line of 5x7 text that stops at x_max: cut, never wrapped.
inline int fit(int x, int y, const char *s, uint16_t c, int x_max = W - 3) {
  char b[64];
  int n = std::max(0, std::min((int) sizeof b - 1, (x_max - x + 1) / 6));
  snprintf(b, n + 1, "%s", s);
  px::text(x, y, b, c);
  return x + px::text_width(b);
}
inline void fit_right(int x_min, int y, const char *s, uint16_t c, int x_right = W - 3) {
  int w = px::text_width(s);
  if (x_right - w >= x_min) px::text(x_right - w, y, s, c);
  else fit(x_min, y, s, c, x_right);
}
inline const char *compass(float deg) {
  static const char *N[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  return N[((int) lroundf(deg / 45.0f) % 8 + 8) % 8];
}
inline int fahr(float c) { return (int) lroundf(c * 1.8f + 32); }
inline const char *commas(long v, char *b, size_t n) {   // 12345 -> 12,345
  char raw[16];
  snprintf(raw, sizeof raw, "%ld", labs(v));
  int len = strlen(raw), o = 0;
  if (v < 0 && o < (int) n - 1) b[o++] = '-';
  for (int i = 0; i < len && o < (int) n - 2; i++) {
    b[o++] = raw[i];
    if ((len - 1 - i) % 3 == 0 && i != len - 1) b[o++] = ',';
  }
  b[o] = 0;
  return b;
}
static const char *const MONTHS[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
// "MAY 5" from a day of the year (1 = January 1, no leap day).
inline const char *doy_text(int doy, char *b, size_t n) {
  static const int LEN[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  int m = 0;
  doy = ((doy - 1) % 365 + 365) % 365;
  while (doy >= LEN[m]) doy -= LEN[m++];
  snprintf(b, n, "%s %d", MONTHS[m], doy + 1);
  return b;
}

// ---- the strip ---------------------------------------------------------------------------------------------------
static const uint32_t C_WHITE = 0xEEF2F6, C_DIM = 0x9AAABB, C_FAINT = 0x66788C, C_BG = 0x0A141E, C_RULE = 0x22364A;
// Clears the strip, draws the clock at the right of its first line; returns the x the first line may run to.
inline int strip_begin(bool clock_ok, int h, int m) {
  px::rect(0, SH, W, H - SH, px::hex(C_BG));
  px::hline(0, SH, W, px::hex(C_RULE));
  int right = W - 3;
  if (clock_ok) {
    char b[12];
    snprintf(b, sizeof b, "%d:%02d", h % 12 == 0 ? 12 : h % 12, m);
    right -= px::text_width(b);
    px::text(right, SH + 4, b, px::hex(C_DIM));
    right -= 6;
  }
  return right;
}
// Small dots under the scene edge: which place of n is showing.
inline void pager(int n, int i, int y) {
  for (int k = 0; k < n; k++) px::rect(W / 2 - n * 3 + k * 6, y, 2, 2, px::hex(k == i ? 0xEEF2F6 : 0x4A5A6C));
}

// ---- line maps: points are longitude, latitude in 1/100 degree; runs are start, count, kind ----------------------------
struct MapView {
  float lon0, lat0, ppd;   // centre and pixels per degree of latitude
  int cx, cy, x0, y0, x1, y1;   // screen centre and the clip box
  float kx() const { return cosf(lat0 * DEG) * ppd; }
  void xy(float lon, float lat, float &x, float &y) const { x = cx + (lon - lon0) * kx(), y = cy - (lat - lat0) * ppd; }
};
inline void clip_line(const MapView &v, int ax, int ay, int bx, int by, uint16_t c) {
  if ((ax < v.x0 && bx < v.x0) || (ax > v.x1 && bx > v.x1) || (ay < v.y0 && by < v.y0) || (ay > v.y1 && by > v.y1)) return;
  int dx = abs(bx - ax), sx = ax < bx ? 1 : -1, dy = -abs(by - ay), sy = ay < by ? 1 : -1, err = dx + dy;
  if (dx - dy > 2000) return;
  while (true) {
    if (ax >= v.x0 && ax <= v.x1 && ay >= v.y0 && ay <= v.y1) px::put(ax, ay, c);
    if (ax == bx && ay == by) break;
    int e2 = 2 * err;
    if (e2 >= dy) err += dy, ax += sx;
    if (e2 <= dx) err += dx, ay += sy;
  }
}
inline void draw_runs(const MapView &v, const int16_t *pts, const uint16_t *runs, int nruns, int kind, uint16_t c) {
  float kx = v.kx();
  for (int r = 0; r < nruns; r++) {
    if (runs[r * 3 + 2] != kind) continue;
    int start = runs[r * 3], count = runs[r * 3 + 1];
    int px0 = 0, py0 = 0;
    for (int i = 0; i < count; i++) {
      int x = v.cx + (int) lroundf((pts[(start + i) * 2] * 0.01f - v.lon0) * kx);
      int y = v.cy - (int) lroundf((pts[(start + i) * 2 + 1] * 0.01f - v.lat0) * v.ppd);
      if (i) clip_line(v, px0, py0, x, y, c);
      px0 = x, py0 = y;
    }
  }
}

// ---- data from the PC ------------------------------------------------------------------------------------------------
inline float fnum(const std::string &s) { return s.empty() ? NAN : strtof(s.c_str(), nullptr); }
inline int parse_series(const std::string &csv, int16_t *out, int max) {
  size_t p = 0;
  int n = 0;
  for (int i = 0; i < max; i++) {
    out[i] = NONE16;
    if (p > csv.size()) continue;
    size_t e = csv.find(',', p);
    if (e == std::string::npos) e = csv.size();
    if (e > p) out[i] = (int16_t) atoi(csv.c_str() + p), n = i + 1;
    p = e + 1;
  }
  return n;
}

// ---- frame timing in the log -------------------------------------------------------------------------------------------
struct Stat {
  uint32_t us = 0, max = 0, n = 0, at = 0;
  void add(const char *tag, uint32_t t, uint32_t now) {
    us += t, n++;
    if (t > max) max = t;
    if (now - at > 60000) {
      if (n) ESP_LOGI(tag, "frame avg %u us, max %u us (%u frames)", (unsigned) (us / n), (unsigned) max, (unsigned) n);
      us = max = n = 0, at = now;
    }
  }
};

}  // namespace vista

#pragma GCC pop_options
