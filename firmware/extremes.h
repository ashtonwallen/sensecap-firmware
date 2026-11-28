// Extremes: live weather at nine of the harshest places on Earth, each its own still scene.
// South Pole (the station on its stilts, the ceremonial pole and its flags, diamond dust and a halo round a sun
// that circles the horizon for six months, aurora in the six months of dark), Vostok (half-buried huts, the drill
// tower, exhaust lying flat), Death Valley (salt polygons, the Panamints, the Furnace Creek thermometer reading
// the real temperature, shimmer and a mirage when it is hot, the Milky Way at night), Utqiagvik (the whale-bone
// arch, sea ice or open water, polar night and aurora), In Salah in the Sahara (dunes, palms round a pool, a red
// mud ksar, a caravan, blowing sand), Oymyakon (log houses under snow, smoke going straight up, ice fog below
// -40), Mawsynram (the Khasi cliffs and their waterfalls, fed by the real rain), Cape Denison (Mawson's hut,
// penguins, snow streaming off the ice cap) and the Drake Passage (a swell as high and as slow as the real one,
// a ship riding it, an albatross). Every scene takes its light from the place's own sun and moon and its
// weather from the real numbers: temperature, wind, cloud, precipitation, visibility.
// Top band: the hottest, coldest, windiest and wettest places reporting right now; tap one for a plain scene
// (a weather station in that kind of country) with its numbers.
// Strip: place, local time, temperature in F and C, feels-like, wind, what makes it extreme and the record.
// A place is observed where a station reports; otherwise the strip says MODEL.
// Touch: tap or swipe sideways for the next / previous place; swipe up for the board (top five of each on a world
// map; tap a row or a dot to go there); swipe up again for this place's year (normal highs, lows and rain by
// month, today marked); swipe down goes back one view.
// Drawn at 240x240, shown at 2x through pixels.h (no LVGL). Data from companion/sensecap/extremes.py through the
// set_extremes action:
//   sky  unix_time kp
//   pl   id name kind lat lon source age_min temp_c feels_c wind_ms gust_ms wdir precip_mm_h cloud_pct wcode vis_m
//        sun_el sun_az moon_el moon_az moon_phase local_min month day_of_year wave_m wave_s snow_cm claim record
//        weather_text
//   yr   id highs lows rain      (12 values each: tenths C, tenths C, mm)
//   rec  cat rank name country lat lon value source temp_c wind_ms wdir cloud_pct precip_mm_h wcode sun_el sun_az
//        local_min biome month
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

namespace extremes {

static_assert(px::W == 240 && px::H == 240, "extremes.h must be included before pixels.h");

#include "extremes_map.h"

// ---- constants -----------------------------------------------------------------------------------------
static const int W = 240, H = 240, TOP = 19, SH = 188;
static const float FOC = 115.0f;
static const float PI = 3.14159265f, DEG = 0.017453293f, MPH = 2.23694f;
static const int SKY_PARTS = 4, FG_PARTS = 6;

struct Place {
  std::string id, name, claim, record, text;
  char kind = 'G', src = 'M', biome = 'L';
  float lat = 0, lon = 0, age = NAN, temp = NAN, feels = NAN, wind = NAN, gust = NAN, wdir = NAN, rain = NAN, cloud = NAN,
        wcode = NAN, vis = NAN, sun_el = NAN, sun_az = NAN, moon_el = NAN, moon_az = NAN, phase = 0.5f, now_min = NAN,
        wave = NAN, wave_s = NAN, snow = NAN;
  int month = 6, doy = 180;
  int16_t hi[12], lo[12], pr[12];
  bool has_yr = false;
  uint32_t rx = 0;
};
struct Rec {
  bool ok = false;
  std::string name, cc;
  char src = 'O', biome = 'L';
  float lat = 0, lon = 0, value = 0, temp = NAN, wind = NAN, wdir = NAN, cloud = NAN, rain = NAN, wcode = NAN, sun_el = NAN,
        sun_az = NAN, now_min = NAN;
  int month = 6;
};
inline std::vector<Place> places;
inline Rec recs[20];                 // hot, cold, wind, rain: five each
inline Place generic;
inline std::string sel_id = "pole";
inline int sel_rec = -1;             // >= 0: the plain scene for that board entry
inline float kp = 0;
inline uint32_t rx_ms = 0;
inline int view = 0;                 // 0 scene, 1 board, 2 year

struct Look {
  char kind = 'P', biome = 'I';
  float light = 1, lr = 1, lg = 1, lb = 1;
  float cover = 0.2f, vis_m = 50000, pint = 0, temp = -30, wind = 5, gust = 5, fx = 1, fz = 0, head = 0, aurora = 0, wave = 3,
        wave_s = 10, rain = 0, dust = 0;
  int precip = 0, month = 6, HZ = 112;
  bool night = false, dark = false, snowy = true, icefog = false, crystals = false, thunder = false, water = false, monsoon = false;
  float sun_el = 30, sun_az = 200, moon_el = -20, moon_az = 0, phase = 0.5f;
  int hr = 180, hg = 200, hb = 220, zr = 60, zg = 110, zb = 190, fr = 200, fg = 205, fb = 210;
};
inline Look look;
inline uint16_t *scene = nullptr, *back = nullptr, *mapbg = nullptr;
inline uint8_t *mask = nullptr, *mask_back = nullptr, *cloud_tile = nullptr;   // mask: 1 where something stands in front of the sky
inline uint8_t cloud_cdf[256];
inline int8_t sin_lut[256];
inline int part = 0, clip0 = 0, clip1 = SH;
inline bool map_dirty = true, restart = true;
inline float cloud_x = 0, t_s = 0, gust_now = 0, flash = 0, bolt_t = 3;
inline uint32_t last_ms = 0, frame_no = 0;

// ---- helpers ---------------------------------------------------------------------------------------------
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float smooth(float a, float b, float v) {
  float t = clampf((v - a) / (b - a), 0, 1);
  return t * t * (3 - 2 * t);
}
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float nz(float v, float d) { return std::isnan(v) ? d : v; }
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
inline uint16_t avg(uint16_t a, uint16_t b) { return (uint16_t) (((a & 0xF7DE) >> 1) + ((b & 0xF7DE) >> 1)); }
inline float fogw(float d) { return clampf(1 - expf(-2.4f * d / look.vis_m), 0, 0.985f); }
inline uint16_t col(uint32_t hex, float d = 10, float k = 1) {
  float r = ((hex >> 16) & 255) * look.lr * k, g = ((hex >> 8) & 255) * look.lg * k, b = (hex & 255) * look.lb * k;
  float f = fogw(d);
  return rgbi((int) lerp(r, look.fr, f), (int) lerp(g, look.fg, f), (int) lerp(b, look.fb, f));
}
inline float lampk(float d) { return expf(-1.3f * d / look.vis_m); }
inline uint16_t lamp(uint32_t hex, float d = 10) {
  float f = 1 - lampk(d);
  return rgbi((int) lerp((hex >> 16) & 255, look.fr, f), (int) lerp((hex >> 8) & 255, look.fg, f), (int) lerp(hex & 255, look.fb, f));
}
inline float ridge(int x, int seed, float freq) {
  float u = x * freq;
  int i = (int) floorf(u);
  float f = u - i;
  f = f * f * (3 - 2 * f);
  float a = lerp(hashf(i, seed), hashf(i + 1, seed), f);
  u = x * freq * 2.7f + 9, i = (int) floorf(u), f = u - i;
  float b = lerp(hashf(i, seed + 5), hashf(i + 1, seed + 5), f);
  u = x * freq * 7.1f + 3, i = (int) floorf(u), f = u - i;
  return a * 0.62f + b * 0.27f + lerp(hashf(i, seed + 9), hashf(i + 1, seed + 9), f) * 0.11f;
}
// Building the scene: everything goes through the clip band, so a rebuild is spread over several frames.
inline bool in_clip(int x, int y) { return x >= 0 && x < W && y >= clip0 && y < clip1; }
inline void cput(int x, int y, uint32_t hex, float d, float k = 1) {
  if (!in_clip(x, y)) return;
  px::buf[y * W + x] = col(hex, d, k), mask_back[y * W + x] = 1;
}
inline void craw(int x, int y, uint16_t c) {
  if (!in_clip(x, y)) return;
  px::buf[y * W + x] = c, mask_back[y * W + x] = 1;
}
inline void crect(int x, int y, int w, int h, uint32_t hex, float d, float k = 1) {
  for (int j = std::max(y, clip0); j < std::min(y + h, clip1); j++)
    for (int i = std::max(0, x); i < std::min(W, x + w); i++) px::buf[j * W + i] = col(hex, d, k), mask_back[j * W + i] = 1;
}
inline void cline(int x0, int y0, int x1, int y1, uint32_t hex, float d, float k = 1) {
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
  while (true) {
    cput(x0, y0, hex, d, k);
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) err += dy, x0 += sx;
    if (e2 <= dx) err += dx, y0 += sy;
  }
}
inline void cdisc(int cx, int cy, int r, uint32_t hex, float d, float k = 1) {
  for (int j = -r; j <= r; j++)
    for (int i = -r; i <= r; i++)
      if (i * i + j * j <= r * r + r / 2) cput(cx + i, cy + j, hex, d, k);
}
inline void clamp_light(int x, int y, uint32_t hex, float d) {
  if (in_clip(x, y)) px::buf[y * W + x] = lamp(hex, d), mask_back[y * W + x] = 1;
}
// A window: lit when it is dark out.
inline void cwin(int x, int y, float d) {
  if (look.dark) clamp_light(x, y, 0xFFD080, d);
  else cput(x, y, 0x26384A, d);
}
inline void cadd(int x, int y, int r, int g, int b) {
  if (in_clip(x, y)) px::add_light(x, y, r, g, b);
}
inline void cglow(int cx, int cy, int rad, int r, int g, int b) {
  for (int j = std::max(-rad, clip0 - cy); j <= rad && cy + j < clip1; j++)
    for (int i = -rad; i <= rad; i++) {
      int d2 = i * i + j * j;
      if (d2 > rad * rad) continue;
      float k = 1 - sqrtf((float) d2) / rad;
      k *= k;
      px::add_light(cx + i, cy + j, (int) (r * k), (int) (g * k), (int) (b * k));
    }
}
inline void glow(int cx, int cy, int rad, int r, int g, int b) {
  for (int j = -rad; j <= rad; j++)
    for (int i = -rad; i <= rad; i++) {
      int d2 = i * i + j * j;
      if (d2 > rad * rad || cy + j >= SH || cy + j < TOP) continue;
      float k = 1 - sqrtf((float) d2) / rad;
      k *= k;
      px::add_light(cx + i, cy + j, (int) (r * k), (int) (g * k), (int) (b * k));
    }
}
// Things that move, drawn each frame over the built scene.
inline void aput(int x, int y, uint32_t hex, float d, float k = 1) {
  if (x >= 0 && x < W && y >= TOP && y < SH) px::buf[y * W + x] = col(hex, d, k);
}
inline void ablend(int x, int y, uint16_t c) {
  if (x >= 0 && x < W && y >= TOP && y < SH) px::buf[y * W + x] = avg(px::buf[y * W + x], c);
}
static const uint8_t TINY[36][5] = {
    {2, 5, 7, 5, 5}, {6, 5, 6, 5, 6}, {3, 4, 4, 4, 3}, {6, 5, 5, 5, 6}, {7, 4, 6, 4, 7}, {7, 4, 6, 4, 4}, {3, 4, 5, 5, 3},
    {5, 5, 7, 5, 5}, {7, 2, 2, 2, 7}, {1, 1, 1, 5, 2}, {5, 5, 6, 5, 5}, {4, 4, 4, 4, 7}, {5, 7, 5, 5, 5}, {6, 5, 5, 5, 5},
    {2, 5, 5, 5, 2}, {6, 5, 6, 4, 4}, {2, 5, 5, 7, 3}, {6, 5, 6, 5, 5}, {3, 4, 2, 1, 6}, {7, 2, 2, 2, 2}, {5, 5, 5, 5, 7},
    {5, 5, 5, 5, 2}, {5, 5, 5, 7, 5}, {5, 5, 2, 5, 5}, {5, 5, 2, 2, 2}, {7, 1, 2, 4, 7}, {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7},
    {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1}, {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7},
    {7, 5, 7, 1, 7}};
inline void tiny(int x, int y, const char *s, uint16_t c, bool clip = false) {
  for (; *s; s++, x += 4) {
    int i = (*s >= 'A' && *s <= 'Z') ? *s - 'A' : (*s >= '0' && *s <= '9') ? 26 + *s - '0' : -1;
    if (*s == '-') {
      for (int k = 0; k < 3; k++)
        if (!clip || in_clip(x + k, y + 2)) px::put(x + k, y + 2, c);
      continue;
    }
    if (i < 0) continue;
    for (int r = 0; r < 5; r++)
      for (int k = 0; k < 3; k++)
        if ((TINY[i][r] & (4 >> k)) && (!clip || in_clip(x + k, y + r))) px::put(x + k, y + r, c);
  }
}

inline void make_tables() {
  static float acc[256];
  uint32_t hist[256] = {0};
  for (int i = 0; i < 256; i++) sin_lut[i] = (int8_t) lroundf(sinf(i * 2 * PI / 256) * 127);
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
inline float slut(float turns) { return sin_lut[(int) (turns * 256) & 255] / 127.0f; }

// ---- which place ---------------------------------------------------------------------------------------------
static const char *CAT_WORD[4] = {"HOTTEST", "COLDEST", "WINDIEST", "WETTEST"};
inline void fill_generic() {
  const Rec &r = recs[sel_rec];
  Place &g = generic;
  char b[48];
  g.id = "rec", g.name = r.name, g.kind = 'G', g.src = r.src, g.biome = r.biome;
  g.lat = r.lat, g.lon = r.lon, g.age = NAN, g.temp = r.temp, g.feels = NAN, g.wind = r.wind, g.gust = NAN, g.wdir = r.wdir;
  g.rain = r.rain, g.cloud = r.cloud, g.wcode = r.wcode, g.vis = NAN, g.sun_el = r.sun_el, g.sun_az = r.sun_az;
  g.moon_el = NAN, g.now_min = r.now_min, g.month = r.month, g.has_yr = false;
  int cat = sel_rec / 5, rank = sel_rec % 5 + 1;
  if (rank == 1) snprintf(b, sizeof b, "%s PLACE REPORTING NOW", CAT_WORD[cat]);
  else snprintf(b, sizeof b, "NO. %d %s RIGHT NOW", rank, CAT_WORD[cat]);
  g.claim = b;
  snprintf(b, sizeof b, "%.1f %s %.1f %s  %s", fabsf(r.lat), r.lat < 0 ? "S" : "N", fabsf(r.lon), r.lon < 0 ? "W" : "E", r.cc.c_str());
  g.record = b, g.text = "";
  if (!g.rx) g.rx = esphome::millis();
}
inline Place *selected() {
  if (sel_rec >= 0 && recs[sel_rec].ok) return &generic;
  for (auto &p : places)
    if (p.id == sel_id) return &p;
  return places.empty() ? nullptr : &places[0];
}

// ---- look from the numbers -----------------------------------------------------------------------------------
struct Key {
  float el;
  uint8_t hr, hg, hb, zr, zg, zb;
};
static const Key SKYK[] = {
    {-18, 9, 13, 28, 2, 4, 14},        {-12, 18, 24, 50, 6, 10, 28},      {-7, 56, 56, 98, 12, 20, 54},
    {-3, 204, 114, 100, 38, 52, 112},  {0, 248, 158, 104, 62, 92, 160},   {4, 250, 208, 152, 78, 130, 200},
    {10, 200, 220, 234, 62, 130, 214}, {30, 174, 208, 238, 44, 108, 206}, {90, 164, 204, 238, 34, 92, 198},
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
  float rel = az_deg - look.head;
  while (rel > 180) rel -= 360;
  while (rel < -180) rel += 360;
  if (fabsf(rel) > 62) return false;
  x = W / 2 + (int) (tanf(rel * DEG) * FOC);
  y = look.HZ - (int) (tanf(clampf(el_deg, -30, 60) * DEG) * FOC);
  return x > -14 && x < W + 14 && y > TOP - 14;
}

inline void update_look() {
  Place *p = selected();
  Look &L = look;
  L.kind = p ? p->kind : 'P', L.biome = p ? p->biome : 'I';
  // the way each camera faces, and where its horizon sits
  switch (L.kind) {
    case 'P': L.head = 0, L.HZ = 112; break;
    case 'V': L.head = 20, L.HZ = 114; break;
    case 'D': L.head = 250, L.HZ = 104; break;
    case 'U': L.head = 350, L.HZ = 110; break;
    case 'S': L.head = 200, L.HZ = 102; break;
    case 'O': L.head = 180, L.HZ = 106; break;
    case 'M': L.head = 190, L.HZ = 92; break;
    case 'C': L.head = 20, L.HZ = 104; break;
    case 'W': L.head = 270, L.HZ = 96; break;
    default: L.head = p && p->lat < 0 ? 0 : 180, L.HZ = 110;
  }
  L.sun_el = p ? nz(p->sun_el, 30) : 30, L.sun_az = p ? nz(p->sun_az, L.head + 20) : L.head + 20;
  L.moon_el = p ? nz(p->moon_el, -20) : -20, L.moon_az = p ? nz(p->moon_az, 0) : 0, L.phase = p ? p->phase : 0.5f;
  L.month = p ? p->month : 6, L.temp = p ? nz(p->temp, 0) : -30;
  L.cover = p ? clampf(nz(p->cloud, 20) / 100, 0, 1) : 0.2f;
  L.wind = p ? nz(p->wind, 3) : 4, L.gust = p ? nz(p->gust, L.wind * 1.3f) : 5;
  float wdir = p ? nz(p->wdir, L.head + 90) : L.head + 90;
  L.fx = -sinf((wdir - L.head) * DEG), L.fz = cosf((wdir - L.head) * DEG);
  if (fabsf(L.fx) < 0.3f) L.fx = L.fx < 0 ? -0.3f : 0.3f;
  int code = p ? (int) nz(p->wcode, 0) : 0;
  L.rain = p ? nz(p->rain, 0) : 0;
  bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86;
  bool rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82) || code >= 95;
  L.thunder = code >= 95;
  L.precip = 0, L.pint = 0;
  if (snow || rain || L.rain > 0.3f) {
    L.precip = (snow || L.temp <= 0.5f) ? 2 : 1;
    L.pint = clampf(std::max(L.rain / 8.0f, (code == 65 || code == 75 || code == 82 || code >= 95) ? 0.9f : (code == 63 || code == 73 || code == 81) ? 0.6f : 0.3f), 0.2f, 1);
  }
  float vis = p ? nz(p->vis, 90000) : 90000;
  if (code == 45 || code == 48) vis = std::min(vis, 500.0f);
  bool sandy = L.kind == 'S' || L.kind == 'D' || (L.kind == 'G' && L.biome == 'D');
  L.dust = sandy ? smooth(7, 16, L.wind) : 0;
  if (L.dust > 0) vis = std::min(vis, lerp(20000, 900, L.dust));
  bool icy = L.kind == 'P' || L.kind == 'V' || L.kind == 'C' || L.kind == 'O' || L.kind == 'U' || (L.kind == 'G' && L.biome == 'I');
  if (icy && L.wind > 13 && L.temp < -2) vis = std::min(vis, lerp(6000, 250, smooth(13, 28, L.wind)));     // a ground blizzard
  if (L.precip) vis = std::min(vis, lerp(9000, 2400, L.pint));
  L.icefog = L.kind == 'O' && L.temp < -40;
  L.vis_m = clampf(vis, 120, 90000);
  L.snowy = (icy && !(L.kind == 'U' && L.temp > 1 && L.month >= 6 && L.month <= 9)) || (L.kind == 'G' && L.temp < -3);
  L.crystals = (L.kind == 'P' || L.kind == 'V') && L.temp < -25 && L.cover < 0.6f && L.wind < 9;
  L.water = L.kind == 'U' && L.temp > 0.5f && L.month >= 7 && L.month <= 10;
  L.monsoon = L.kind == 'M' && L.month >= 5 && L.month <= 9;
  L.wave = p ? nz(p->wave, 3) : 3, L.wave_s = p ? nz(p->wave_s, 10) : 10;
  float se = L.sun_el;
  float l = se > 8 ? 1.0f : se > 0 ? lerp(0.66f, 1.0f, se / 8) : se > -6 ? lerp(0.38f, 0.66f, (se + 6) / 6)
            : se > -12 ? lerp(0.24f, 0.38f, (se + 12) / 6) : 0.24f;
  if (L.moon_el > 0 && se < -6) l += 0.14f * sinf(L.phase * PI) * (1 - L.cover * 0.8f) * (L.snowy ? 1.4f : 1);
  l *= 1.0f - 0.28f * L.cover * L.cover - (L.precip ? 0.07f : 0);
  L.light = clampf(l, L.snowy ? 0.33f : 0.26f, 1);
  L.night = se < -5, L.dark = se < -2 || (L.cover > 0.8f && se < 3);
  float thr = L.kind == 'U' ? 2 : L.kind == 'P' ? 3 : L.kind == 'V' || L.kind == 'C' ? 4 : L.kind == 'O' ? 6 : 99;
  if (L.kind == 'G' && p && fabsf(p->lat) > 62) thr = 4;
  L.aurora = se < -9 ? clampf((kp - thr + 1) / 4.0f, 0, 1) * (1 - L.cover) : 0;
  float warm = (se > -6 && se < 9) ? clampf(1 - fabsf(se - 1) / 7, 0, 1) * (1 - L.cover * 0.6f) : 0;
  float cool = smooth(0, -9, se);
  L.lr = L.light * (1 + 0.18f * warm - 0.24f * cool), L.lg = L.light * (1 - 0.05f * warm - 0.06f * cool);
  L.lb = L.light * (1 - 0.22f * warm + 0.34f * cool);
  sky_key(se, L.hr, L.hg, L.hb, L.zr, L.zg, L.zb);
  if ((L.kind == 'P' || L.kind == 'V') && se > 4) L.zr *= 0.7f, L.zg *= 0.8f, L.zb *= 0.92f;     // thin dry air: a deeper blue
  float grey = (L.hr + L.hg + L.hb) / 3.0f, ov = L.cover * L.cover * 0.85f;
  L.hr = lerp(L.hr, grey * 0.93f, ov), L.hg = lerp(L.hg, grey * 0.95f, ov), L.hb = lerp(L.hb, grey, ov);
  grey = (L.zr + L.zg + L.zb) / 3.0f * lerp(1.0f, 1.25f, ov);
  L.zr = lerp(L.zr, grey, ov), L.zg = lerp(L.zg, grey, ov), L.zb = lerp(L.zb, grey * 1.06f, ov);
  if (L.dust > 0) {       // sand in the air: the whole sky goes the colour of the ground
    float k = L.dust * 0.8f, dl = 0.3f + 0.7f * L.light;
    L.hr = lerp(L.hr, 214 * dl, k), L.hg = lerp(L.hg, 172 * dl, k), L.hb = lerp(L.hb, 120 * dl, k);
    L.zr = lerp(L.zr, 190 * dl, k * 0.8f), L.zg = lerp(L.zg, 160 * dl, k * 0.8f), L.zb = lerp(L.zb, 124 * dl, k * 0.8f);
  }
  float fl = se > 0 ? 0.50f + 0.42f * L.light : 0.84f * L.light + 0.05f;
  float white = smooth(12000, 1200, L.vis_m) * (1 - L.dust);
  L.fr = (int) lerp(lerp(L.hr, 214 * fl, 0.4f), lerp(226, 248, warm) * fl * (1 - 0.2f * cool), white);
  L.fg = (int) lerp(lerp(L.hg, 218 * fl, 0.4f), lerp(230, 216, warm) * fl * (1 - 0.06f * cool), white);
  L.fb = (int) lerp(lerp(L.hb, 224 * fl, 0.4f), lerp(236, 206, warm) * fl * (1 + 0.2f * cool), white);
  if (L.dust > 0) L.fr = lerp(L.fr, L.hr, L.dust), L.fg = lerp(L.fg, L.hg, L.dust), L.fb = lerp(L.fb, L.hb, L.dust);
}

// ---- sky -------------------------------------------------------------------------------------------------------
inline void sky_rows(int ya, int yb) {
  Look &L = look;
  int HZ = L.HZ;
  float fo = smooth(9000, 600, L.vis_m);
  uint16_t dbase = 0, dtop = 0;
  float ck = clampf(L.light * 1.05f, 0.22f, 1), se = L.sun_el;
  float warm = (se > -6 && se < 9) ? clampf(1 - fabsf(se - 1) / 7, 0, 1) * (1 - L.cover * 0.6f) : 0, cool = smooth(0, -9, se);
  int cr = (int) (lerp(246, 255, warm) * ck * (1 - 0.3f * cool)), cg = (int) (lerp(247, 208, warm) * ck * (1 - 0.14f * cool)), cb = (int) (lerp(250, 184, warm) * ck * (1 + 0.1f * cool));
  float dk = ck * lerp(0.66f, 0.48f, L.cover) * (L.precip ? 0.88f : 1);
  int dr = (int) (lerp(212, 220, warm) * dk), dg = (int) (lerp(218, 180, warm) * dk), db = (int) (lerp(230, 190, warm) * dk * (1 + 0.2f * cool));
  (void) dbase, (void) dtop;
  int thr = cloud_cdf[(int) clampf((1 - L.cover) * 255, 0, 255)];
  int drift = (int) cloud_x;
  for (int y = std::max(ya, 0); y < yb; y++) {
    float t = clampf(1 - (y - TOP) / (float) (HZ - TOP), 0, 1);
    t = powf(t, 0.75f);
    float f2 = fo * lerp(1.0f, 0.7f, t);
    int r0 = (int) lerp(lerp(L.hr, L.zr, t), L.fr, f2), g0 = (int) lerp(lerp(L.hg, L.zg, t), L.fg, f2), b0 = (int) lerp(lerp(L.hb, L.zb, t), L.fb, f2);
    uint16_t c = rgbi(r0, g0, b0);
    uint16_t *row = px::buf + y * W;
    uint8_t *mrow = mask_back + y * W;
    for (int x = 0; x < W; x++) row[x] = c, mrow[x] = 0;
    if (y >= HZ + 2) continue;
    if (se < -5 && L.cover < 0.9f) {
      float sk = smooth(-5, -12, se) * (1 - L.cover) * (1 - fo);
      for (int i = 0; i < 6; i++) {
        int x = hash2(y, i + 40) % (W * 5);       // a star about every other row, more in the desert's dark sky
        if (x >= W) continue;
        int b = (int) ((70 + hash2(y, i + 50) % 170) * sk);
        px::add_light(x, y, b, b, b + 14);
      }
      if ((L.kind == 'D' || L.kind == 'S' || L.kind == 'P') && L.moon_el < 5)       // the Milky Way
        for (int x = 0; x < W; x++) {
          int u = (x + (HZ - y)) * 2, v = (x - (HZ - y) * 2 + 400);
          float band = clampf(1 - fabsf(v - 470) / 46.0f, 0, 1);
          if (band <= 0) continue;
          int n = cloud_tile[((u / 2) & 255) * 256 + (v & 255)];
          int b = (int) (band * band * (n - 84) * 0.62f * sk);
          if (b > 0) px::add_light(x, y, b, b * 15 / 16, b + b / 4);
        }
    }
    // clouds: a layer seen from below, closing up toward the horizon
    if (L.cover > 0.04f) {
      int v = HZ - y + 5;
      int zi = 5200 / v;
      const uint8_t *tr = cloud_tile + ((zi + 31) & 255) * 256, *tr2 = cloud_tile + ((zi * 3 + 97) & 255) * 256;
      int sx = 16384 / v;                               // 8.8 fixed: tile step per screen pixel
      float haze = clampf(1 - v / 46.0f, 0, 1) * 0.75f + f2 * 0.6f;
      haze = clampf(haze, 0, 1);
      for (int x = 0; x < W; x++) {
        int u = (((x - 120) * sx) >> 8) + drift * 40 / v;
        int n = (tr[u & 255] * 3 + tr2[(u * 3) & 255]) >> 2;
        int over = n - thr;
        if (over <= 0) continue;
        float s = clampf(over / 46.0f, 0, 1);
        s = L.cover > 0.85f ? 0.25f + 0.4f * s : s;      // a full deck is all underside
        int rr = (int) lerp(dr, cr, s), gg = (int) lerp(dg, cg, s), bb = (int) lerp(db, cb, s);
        rr = (int) lerp(rr, r0, haze), gg = (int) lerp(gg, g0, haze), bb = (int) lerp(bb, b0, haze);
        row[x] = over < 6 ? avg(row[x], rgbi(rr, gg, bb)) : rgbi(rr, gg, bb);
        mrow[x] = 2;
      }
    }
  }
  int saved0 = clip0, saved1 = clip1;
  clip0 = std::max(ya, TOP), clip1 = std::min(yb, HZ + 1);
  bool veiled = L.cover > 0.93f || L.vis_m < 2000;
  int x, y;
  if (L.moon_el > -1 && !veiled && sky_xy(L.moon_el, L.moon_az, x, y)) {
    float k = (1 - L.cover * 0.5f) * (se > 0 ? 0.5f : 1);
    for (int j = -4; j <= 4; j++)
      for (int i = -4; i <= 4; i++) {
        if (i * i + j * j > 18) continue;
        float lim = cosf(L.phase * 2 * PI) * sqrtf(std::max(0.0f, 18.0f - j * j));
        bool lit = L.phase < 0.5f ? i > lim : i < -lim;
        if (lit) cadd(x + i, y + j, (int) (210 * k), (int) (210 * k), (int) (196 * k));
      }
  }
  if (se > -3 && !veiled && sky_xy(se, L.sun_az, x, y)) {
    float k = (1 - L.cover * 0.7f) * (1 - L.dust * 0.6f);
    float low = smooth(12, 0, se);
    cglow(x, y, 28, (int) (130 * k), (int) (lerp(104, 60, low) * k), (int) (lerp(70, 18, low) * k));
    for (int j = -4; j <= 4; j++)
      for (int i = -4; i <= 4; i++)
        if (i * i + j * j <= 18 && in_clip(x + i, y + j))
          px::buf[(y + j) * W + x + i] = px::mix(px::buf[(y + j) * W + x + i], rgbi(255, (int) lerp(250, 186, low), (int) lerp(228, 100, low)), clampf(k * 1.2f, 0, 1));
    if (L.crystals && se > 0) {          // diamond dust: the 22 degree halo, sundogs either side, a pillar
      int rad = (int) (tanf(22 * DEG) * FOC);
      for (int a = 0; a < 200; a++) {
        float an = a * 0.031416f;
        for (int w = 0; w < 2; w++) cadd(x + (int) lroundf(cosf(an) * (rad + w)), y - (int) lroundf(sinf(an) * (rad + w)), w ? 26 : 44, w ? 30 : 34, w ? 40 : 28);
      }
      for (int s = -1; s <= 1; s += 2) cglow(x + s * rad, y, 5, 120, 100, 70);
      for (int j = 5; j < 22; j++) cadd(x, y - j, 60 - j * 2, 56 - j * 2, 40 - j);
    }
  }
  clip0 = saved0, clip1 = saved1;
}

// ---- pieces shared by the scenes ----------------------------------------------------------------------------------
inline float gdist(int y) { return 14.0f * (SH - look.HZ) / (y - look.HZ + 0.12f); }
inline int band0(int y) { return std::max(y, clip0); }
inline int band1(int y) { return std::min(y, clip1); }
// A range on the horizon: crests, lit faces, gullies, snow above a line, something else low down.
inline void mountains(int seed, float freq, int lo, int hi, uint32_t rock, uint32_t low, float d, int snowline, int base_off = 1, float lowfrac = 0.4f) {
  int HZ = look.HZ + base_off;
  static int16_t hh[W + 8];
  for (int x = -4; x < W + 4; x++) {
    float r = ridge(x, seed, freq);
    r = r * 0.7f + 0.3f * (1 - fabsf(2 * ridge(x, seed + 3, freq * 2.2f) - 1));
    r = r * r * 1.75f;
    hh[x + 4] = lo + (int) (clampf(r, 0, 1) * (hi - lo));
  }
  int sun = look.sun_el > -6 && sinf((look.sun_az - look.head) * DEG) < 0 ? -1 : 1;
  for (int x = 0; x < W; x++) {
    int h = hh[x + 4], top = HZ - h;
    float slope = clampf((hh[x + 4 - 3 * sun] - hh[x + 4 + 3 * sun]) * 0.02f, -0.14f, 0.14f);
    bool gully = ridge(x, seed + 21, freq * 9) < 0.34f;
    int sl = snowline + (int) (ridge(x, seed + 31, 0.21f) * 9), lowh = (int) (h * lowfrac + ridge(x, seed + 41, 0.3f) * 6);
    for (int y = band0(top); y < band1(HZ + 1); y++) {
      int alt = HZ - y;
      float patch = (cloud_tile[((y * 3 + seed) & 255) * 256 + ((x * 2 + seed) & 255)] - 128) / 128.0f * 0.10f;
      float face = clampf(0.93f + slope + (gully ? -0.07f * clampf(alt / (float) h * 1.6f, 0, 1) : 0) + patch, 0.70f, 1.14f);
      bool snow = snowline >= 0 && alt > sl - (face > 0.95f ? 3 : 0);
      uint32_t hex = alt < lowh ? low : snow ? 0xE6ECF4 : rock;
      px::buf[y * W + x] = col(hex, d, face), mask_back[y * W + x] = 1;
    }
  }
}
// Snow or ice to the horizon: wind-cut ridges, long shadows when the sun is low.
inline void snow_ground(int y0, uint32_t snow = 0xEEF3F8, uint32_t shade = 0xC2D2E4) {
  int HZ = look.HZ;
  for (int y = band0(std::max(y0, HZ)); y < band1(SH); y++) {
    float d = gdist(y);
    int v = y - HZ + 3;
    const uint8_t *tr = cloud_tile + ((5200 / v) & 255) * 256, *tr2 = cloud_tile + ((1900 / v + 80) & 255) * 256;
    int sx = 3600 / v;
    float near = clampf(v / 40.0f, 0.25f, 1);
    for (int x = 0; x < W; x++) {
      int n = (tr[(((x - 120) * sx) >> 8) & 255] + tr2[(((x - 120) * sx) >> 7) & 255]) >> 1;
      float k = n > 136 ? 1 - (n - 136) * 0.007f * near : 1.0f + (n < 110 ? 0.02f : 0);
      px::buf[y * W + x] = n > 152 && near > 0.4f ? col(shade, d, 1.02f) : col(snow, d, clampf(k, 0.88f, 1.03f)), mask_back[y * W + x] = 1;
    }
  }
}
inline void flat_ground(int y0, uint32_t a, uint32_t b, float contrast = 0.2f) {
  int HZ = look.HZ;
  for (int y = band0(std::max(y0, HZ)); y < band1(SH); y++) {
    float d = gdist(y);
    int v = y - HZ + 3;
    const uint8_t *tr = cloud_tile + ((2600 / v + 60) & 255) * 256;
    int sx = 12000 / v;
    for (int x = 0; x < W; x++) {
      int n = tr[(((x - 120) * sx) >> 8) & 255];
      px::buf[y * W + x] = col(n > 140 ? b : a, d, 1 - contrast / 2 + hashf(x, y) * contrast), mask_back[y * W + x] = 1;
    }
  }
}
inline void house(int x, int y, int w, int h, uint32_t wall, uint32_t roof, float d, bool snow, int stilts = 0) {   // (x, y) = bottom left
  crect(x, y - h - stilts, w, h, wall, d);
  for (int i = -1; i <= w; i++) {
    int rh = std::min(i + 2, w - i + 1);
    rh = std::min(rh, 4);
    for (int j = 0; j < rh; j++) cput(x + i, y - h - stilts - 1 - j, snow && j >= rh - 2 ? 0xEEF3F8 : roof, d, j == 0 ? 0.85f : 1);
  }
  cwin(x + 2, y - stilts - h / 2 - 1, d), cwin(x + 3, y - stilts - h / 2 - 1, d);
  if (w > 9) cwin(x + w - 4, y - stilts - h / 2 - 1, d);
  for (int i = 0; i < w && stilts; i += 4) crect(x + i, y - stilts, 1, stilts, 0x3A3028, d);
}
inline void palm(int x, int y, int h, float d, int lean) {
  for (int j = 0; j < h; j++) cput(x + lean * j * j / (h * h / 3 + 1), y - j, 0x6A5236, d, j % 2 ? 1 : 0.85f);
  int tx = x + lean * h * h / (h * h / 3 + 1), ty = y - h;
  for (int k = 0; k < 7; k++) {
    float a = -2.9f + k * 0.45f + (k % 2) * 0.1f;
    for (int s = 1; s <= 7; s++) {
      float u = s / 7.0f;
      cput(tx + (int) lroundf(cosf(a) * s * 1.1f), ty + (int) lroundf(sinf(a) * s * 0.8f + u * u * 5), k % 2 ? 0x3E6A2E : 0x2E5626, d);
    }
  }
}
inline void rock(int x, int y, int w, int h, uint32_t hex, float d, bool snowcap) {
  for (int i = 0; i < w; i++) {
    int top = (int) (h * sqrtf(1 - powf((i - w / 2.0f) / (w / 2.0f + 0.5f), 2)));
    for (int j = 0; j < top; j++) cput(x + i, y - j, snowcap && j >= top - 2 ? 0xEEF3F8 : hex, d, i < w / 2 ? 1.05f : 0.82f);
  }
}

// ---- the nine places, and the plain one ---------------------------------------------------------------------------
inline void fg_pole() {
  int HZ = look.HZ;
  snow_ground(HZ);
  // the elevated station, a kilometre off
  float d = 900;
  crect(16, HZ - 14, 104, 9, 0x4E6478, d), crect(16, HZ - 15, 104, 1, 0x8A9CAE, d);
  crect(28, HZ - 19, 18, 14, 0x58708A, d), crect(84, HZ - 19, 18, 14, 0x58708A, d);
  crect(28, HZ - 20, 18, 1, 0x9AAAB8, d), crect(84, HZ - 20, 18, 1, 0x9AAAB8, d);
  crect(120, HZ - 16, 5, 17, 0x8A9098, d);
  for (int x = 18; x < 118; x += 3) cwin(x, HZ - 11, d);
  for (int x = 30; x < 44; x += 3) cwin(x, HZ - 16, d), cwin(x + 56, HZ - 16, d);
  for (int x = 19; x < 120; x += 7) crect(x, HZ - 5, 1, 6, 0x2A3038, d);
  crect(132, HZ - 3, 9, 4, 0xC8342E, d + 200), crect(146, HZ - 2, 6, 3, 0xE8B020, d + 200);
  crect(196, HZ - 8, 16, 9, 0x3A4654, 1600), cdisc(214, HZ - 12, 5, 0xD8DCE0, 1600), crect(209, HZ - 12, 11, 6, 0x3A4654, 1600);
  cline(60, HZ - 20, 60, HZ - 30, 0x5A5E64, d);
  // the ceremonial pole: barber stripes and a mirrored ball
  int cx = 170, cy = 156;
  for (int j = 0; j < 13; j++) cput(cx, cy - j, ((j + 1) / 2) % 2 ? 0xC8342E : 0xF4F4F0, 12), cput(cx + 1, cy - j, ((j + 1) / 2) % 2 ? 0x9A2A24 : 0xD0D0CC, 12);
  cdisc(cx, cy - 16, 3, 0x8AA0B8, 12), cput(cx - 1, cy - 18, 0xFFFFFF, 12, 1.2f), cput(cx, cy - 18, 0xE8F0F8, 12);
  for (int i = -3; i <= 3; i++) cput(cx + i, cy - 14, 0x3A4654, 12);
  for (int i = -5; i <= 6; i++) cput(cx + i, cy + 1, 0xC2D2E4, 12);
}
inline void fg_vostok() {
  int HZ = look.HZ;
  snow_ground(HZ);
  float d = 500;
  bool left = look.fx > 0;      // drifts pile on the side the wind comes from
  auto hut = [&](int x, int w, int h, uint32_t hex) {
    crect(x, HZ + 2 - h, w, h, hex, d), crect(x, HZ + 1 - h, w, 2, 0xEEF3F8, d);
    for (int i = 0; i < h + 4; i++)
      for (int j = 0; j < h - i * h / (h + 4); j++) cput(left ? x - 1 - i : x + w + i, HZ + 1 - j, 0xEEF3F8, d);
    for (int i = 3; i < w - 2; i += 5) cwin(x + i, HZ + 2 - h + 3, d);
  };
  hut(38, 36, 10, 0x7A3A30), hut(86, 22, 8, 0x3E5A50), hut(116, 14, 7, 0x6A6E74);
  crect(50, HZ - 13, 2, 6, 0x4A4E54, d);
  cline(140, HZ + 2, 146, HZ - 30, 0x6A6E74, d), cline(152, HZ + 2, 146, HZ - 30, 0x6A6E74, d);     // the drill tower
  for (int k = 0; k < 4; k++) cline(141 + k, HZ - 4 - k * 7, 151 - k, HZ - 4 - k * 7, 0x6A6E74, d), cline(141 + k, HZ - 4 - k * 7, 150 - k, HZ - 11 - k * 7, 0x5A5E64, d);
  crect(136, HZ - 5, 20, 7, 0x5A6470, d);
  cline(180, HZ + 2, 180, HZ - 44, 0x8A8E94, d);                                                     // the mast and its guys
  cline(180, HZ - 40, 166, HZ + 2, 0x6A7480, d), cline(180, HZ - 40, 194, HZ + 2, 0x6A7480, d);
  crect(200, HZ + 6, 15, 6, 0xE8742A, 200), crect(203, HZ + 3, 8, 3, 0xE8742A, 200), crect(204, HZ + 4, 5, 2, 0x26384A, 200);
  crect(199, HZ + 12, 17, 2, 0x2A2E34, 200);
  for (int k = 0; k < 6; k++) crect(14 + k * 4, HZ + 7 - (k % 2), 3, 4, k % 3 ? 0x3A4654 : 0xC8342E, 260);
  // the signpost, near
  int sx = 36;
  for (int j = 0; j < 26; j++) cput(sx, 174 - j, (j / 3) % 2 ? 0xC8342E : 0xF4F4F0, 10), cput(sx + 1, 174 - j, (j / 3) % 2 ? 0x9A2A24 : 0xD0D0CC, 10);
  crect(sx - 12, 147, 27, 7, 0xF0F0E8, 10), crect(sx - 12, 153, 27, 1, 0xA8A8A0, 10);
  tiny(sx - 10, 148, "VOSTOK", col(0x1E3A6E, 10), true);
  crect(sx + 2, 157, 20, 5, 0xE8D8A0, 10), crect(sx - 18, 163, 18, 5, 0xE8D8A0, 10);
  for (int i = -6; i <= 8; i++) cput(sx + i, 175, 0xC2D2E4, 10);
}
inline void fg_death() {
  Look &L = look;
  int HZ = L.HZ;
  bool win = L.month >= 12 || L.month <= 3;
  mountains(81, 0.017f, 16, 50, 0x7A6258, 0x8E7460, 16000, win ? 36 : -1, 1, 0.3f);
  mountains(87, 0.045f, 3, 9, 0x8A7460, 0x9A8468, 9000, -1);
  // the salt pan: polygons heaved up at their edges, smaller with distance
  for (int y = band0(HZ + 2); y < band1(SH); y++) {
    float d = gdist(y), v = y - HZ + 2.5f;
    float z = 430.0f / v, sx = 2.9f / v;
    float sharp = smooth(10, 26, v);
    const uint8_t *tr = cloud_tile + (((int) (z * 9)) & 255) * 256;
    for (int x = 0; x < W; x++) {
      float u = (x - 120) * sx + 400, w2 = z;
      uint32_t hex = 0xE6DECE;
      float k = 0.96f + (tr[((int) (u * 22)) & 255] - 128) * 0.0007f;
      if (sharp > 0) {
        int cu = (int) floorf(u), cw = (int) floorf(w2);
        float d1 = 9, d2 = 9;
        for (int j = 0; j <= 1; j++)
          for (int i = 0; i <= 1; i++) {
            int gx = cu + i - (u - cu < 0.5f ? 1 : 0), gy = cw + j - (w2 - cw < 0.5f ? 1 : 0);
            uint32_t h = hash2(gx, gy);
            float ddx = gx + 0.25f + (h & 255) / 512.0f - u, ddy = gy + 0.25f + ((h >> 8) & 255) / 512.0f - w2;
            float dd = ddx * ddx + ddy * ddy;
            if (dd < d1) d2 = d1, d1 = dd;
            else if (dd < d2) d2 = dd;
          }
        float edge = sqrtf(d2) - sqrtf(d1);
        if (edge < 0.05f + 0.6f / v) hex = sharp > 0.6f ? 0xA89A84 : 0xCEC4B2;             // the crack
        else if (edge < 0.13f + 1.2f / v) hex = 0xF8F5EC;                                  // its raised rim
      }
      px::buf[y * W + x] = col(hex, d, k), mask_back[y * W + x] = 1;
    }
  }
  if (L.temp > 40 && L.sun_el > 10)        // a mirage: sky lying on the pan under the mountains
    for (int y = band0(HZ + 2); y < band1(HZ + 5); y++)
      for (int x = 0; x < W; x++)
        if (hash2(x / 5, y) % 4) craw(x, y, rgbi(L.hr - 10, L.hg - 6, L.hb));
  static const int BX[5] = {22, 58, 96, 130, 216};
  for (int k = 0; k < 5; k++) rock(BX[k], HZ + 9 + (k * 7) % 12, 7 + k % 3 * 2, 4 + k % 2, 0x5E6A3E, 300, false);
  // the thermometer sign
  crect(174, 124, 3, 48, 0x5A4636, 9), crect(221, 124, 3, 48, 0x5A4636, 9);
  crect(169, 120, 60, 32, 0x6E563E, 9), crect(171, 122, 56, 28, 0x2A2420, 9);
  crect(169, 119, 60, 1, 0x8A7050, 9);
  tiny(173, 124, "FURNACE CREEK", col(0xD8C8A0, 9), true);
  for (int i = 170; i < 230; i++) cput(i, 172 + (int) (hashf(i, 3) * 2), 0xC8BEA8, 9);
}
inline void fg_utq() {
  Look &L = look;
  int HZ = L.HZ, shore = HZ + 26;
  if (L.water) {
    for (int y = band0(HZ); y < band1(shore); y++)
      for (int x = 0; x < W; x++) {
        bool floe = cloud_tile[((y * 9) & 255) * 256 + ((x * 2 + y * 3) & 255)] > 196;
        cput(x, y, floe ? 0xE6ECF2 : 0x24384E, gdist(y), floe ? 1 : 0.9f + hashf(x / 3, y) * 0.2f);
      }
  } else {
    snow_ground(HZ, 0xE8EEF4, 0xB8CCE0);
    for (int k = 0; k < 9; k++) {                 // pressure ridges and a dark lead
      int y = HZ + 2 + k * 3, x0 = (int) (hash2(k, 5) % 200);
      for (int i = 0; i < 30 + (int) (hash2(k, 6) % 40); i++) cput(x0 + i, y - (int) (hashf(i / 3, k) * 2.2f), i % 5 ? 0xD0DCEA : 0x9AB2CC, gdist(y));
    }
    for (int i = 0; i < 70; i++) cput(120 + i, HZ + 8 + i / 24, 0x1E2E42, gdist(HZ + 8));
  }
  for (int y = band0(shore); y < band1(SH); y++)        // the gravel beach, drifted
    for (int x = 0; x < W; x++) {
      int n = cloud_tile[((y * 5) & 255) * 256 + ((x * 3) & 255)];
      bool gravel = !L.snowy || n > 206;
      cput(x, y, gravel ? (hash2(x, y) % 7 ? 0x5E5A52 : 0x7A746A) : 0xEEF3F8, gdist(y), gravel ? 0.92f + (n & 31) * 0.005f : 0.95f + (n & 15) * 0.004f);
    }
  // houses on their piles, a pole line, the old radar dome
  static const uint32_t HC[4] = {0x9A3A2E, 0x2E5E8A, 0x4E7A52, 0x8A7A5A};
  for (int k = 0; k < 4; k++) house(142 + k * 24, shore + 6 + (k % 2) * 4, 15, 8, HC[k], 0x4A4E54, 120, L.snowy, 3);
  for (int k = 0; k < 4; k++) {
    int x = 134 + k * 30;
    cline(x, shore + 4, x, shore - 14, 0x4A3E30, 140), cline(x - 3, shore - 12, x + 3, shore - 12, 0x4A3E30, 140);
    if (k < 3)
      for (int i = 0; i < 30; i++) cput(x + i, shore - 12 + (int) (sinf(i / 30.0f * PI) * 3), 0x2A2E34, 140);
  }
  cdisc(222, HZ - 6, 6, 0xE0E6EC, 900), crect(218, HZ - 1, 9, 5, 0x8A9098, 900);
  // the whale-bone arch and the umiak frames
  for (int s = -1; s <= 1; s += 2)
    for (int j = 0; j < 46; j++) {
      float u = j / 45.0f;
      int x = 66 + s * (int) lroundf(20 * powf(1 - u, 0.5f)), y = 176 - j * 58 / 45;
      for (int w = 0; w < (j < 26 ? 4 : j < 38 ? 3 : 2); w++) cput(x + (s > 0 ? -w : w), y, 0xF2EAD6, 8, w == 0 ? 0.95f : 1.3f), cput(x + (s > 0 ? -w : w), y + 1, 0xF2EAD6, 8, w == 0 ? 0.95f : 1.3f);
    }
  for (int f = 0; f < 2; f++) {
    int x0 = 98 + f * 6, y0 = 172 - f * 7;
    for (int i = 0; i < 34; i++) {
      float u = i / 33.0f;
      int sag = (int) lroundf(sinf(u * PI) * 5);
      cput(x0 + i, y0 - 6 + sag / 3 - (int) (fabsf(u - 0.5f) * 6), 0xC8B890, 9), cput(x0 + i, y0 - 1 + sag / 2 - (int) (fabsf(u - 0.5f) * 8), 0x9A8A68, 9);
      if (i % 5 == 2) cline(x0 + i, y0 - 6, x0 + i, y0 - 1 + sag / 2 - (int) (fabsf(u - 0.5f) * 8), 0xB0A078, 9);
    }
  }
}
inline void fg_sahara() {
  Look &L = look;
  int HZ = L.HZ;
  int sun = L.sun_el > -6 && sinf((L.sun_az - L.head) * DEG) < 0 ? -1 : 1;
  // three ranks of dunes: a lit face and a slip face in shadow
  static const int BASE[3] = {2, 16, 58}, AMP[3] = {10, 16, 22}, SEED[3] = {101, 107, 113};
  static const float FREQ[3] = {0.035f, 0.022f, 0.012f}, DIST[3] = {7000, 2200, 60};
  static float top[3][W + 2];
  for (int k = 0; k < 3; k++)
    for (int x = -1; x <= W; x++) top[k][x + 1] = HZ + BASE[k] - ridge(x + (k == 2 ? 60 : 0), SEED[k], FREQ[k]) * AMP[k];
  for (int k = 0; k < 3; k++) {
    int until = k == 0 ? HZ + BASE[1] + 6 : SH;
    for (int x = 0; x < W; x++) {
      int t = (int) top[k][x + 1];
      int xa = std::max(0, std::min(W + 1, x - 4 * sun + 1)), xb = std::max(0, std::min(W + 1, x + 4 * sun + 1));
      float slope = clampf((top[k][xa] - top[k][xb]) / 3.0f, -1, 1);   // > 0: this face looks at the sun
      int rip = (int) (ridge(x, 7 + k, 0.05f) * 5);
      for (int y = band0(t); y < band1(until); y++) {
        float depth = clampf((y - t) / (k == 2 ? 26.0f : 15.0f), 0, 1);
        float k2 = 1.0f + (slope > 0 ? slope * 0.14f : slope * 0.30f) * (1 - depth * 0.8f) - depth * 0.04f;
        if ((y + rip) % 4 == 0 && k > 0) k2 -= 0.035f;
        if (y == t) k2 += 0.08f;
        px::buf[y * W + x] = col(0xE2AC64, DIST[k] * (k == 2 ? 1 : lerp(1.0f, 0.45f, depth)), k2), mask_back[y * W + x] = 1;
      }
    }
    if (k != 1) continue;
    // the oasis lies between the middle dunes and the near one
    int oy = HZ + 44;
    for (int j = -3; j <= 3; j++)
      for (int i = -22; i <= 22; i++)
        if (i * i * 9 + j * j * 484 <= 4356) craw(96 + i, oy + j, rgbi((int) (L.hr * 0.8f), (int) (L.hg * 0.86f), (int) (L.hb * 0.9f)));
    for (int i = -30; i <= 30; i++) cput(96 + i, oy + 4 + (abs(i) > 20 ? -1 : 0), 0x5A7A36, 300), cput(96 + i * 4 / 5, oy - 4, 0x4E6E30, 320);
    // the ksar: red mud walls, a tower, crenellations
    crect(144, oy - 20, 50, 18, 0xB4502E, 380), crect(144, oy - 20, 50, 2, 0xC8643A, 380);
    crect(180, oy - 30, 12, 28, 0xA84628, 380), crect(180, oy - 31, 12, 1, 0xC8643A, 380);
    for (int i = 0; i < 50; i += 3) cput(144 + i, oy - 21, 0xB4502E, 380), cput(145 + i, oy - 21, 0xB4502E, 380);
    for (int i = 0; i < 12; i += 3) cput(180 + i, oy - 32, 0xA84628, 380);
    crect(160, oy - 9, 5, 7, 0x3A1E14, 380), cput(161, oy - 10, 0x3A1E14, 380), cput(162, oy - 10, 0x3A1E14, 380), cput(163, oy - 10, 0x3A1E14, 380);
    for (int i = 0; i < 4; i++) cwin(150 + i * 8, oy - 14, 380);
    cwin(185, oy - 24, 380), cwin(186, oy - 24, 380);
    crect(120, oy - 7, 24, 5, 0xA85030, 360);
    static const int PX[8] = {62, 74, 84, 100, 112, 126, 134, 206}, PH[8] = {20, 26, 17, 28, 22, 18, 24, 21};
    for (int i = 0; i < 8; i++) palm(PX[i], oy + 3 + (i % 3), PH[i], 300, i % 2 ? 1 : -1);
  }
}
inline void fg_oym() {
  Look &L = look;
  int HZ = L.HZ;
  bool winter = L.temp < 0;
  mountains(121, 0.02f, 10, 36, winter ? 0xD4DEE8 : 0x6E7A62, winter ? 0x8A8E8A : 0x4E6A40, 6000, winter ? 0 : -1, 1, 0.55f);
  for (int x = 0; x < W; x++)                      // larch on the slopes: bare, thin, dark
    for (int k = 0; k < 2; k++) {
      uint32_t h = hash2(x, 400 + k);
      if (h % 3) continue;
      int y = HZ - (int) (h >> 8) % 16, len = 2 + (h >> 4) % 3;
      for (int j = 0; j < len; j++) cput(x, y - j, winter ? 0x4A4038 : 0x3A5A30, 5000);
    }
  if (winter) snow_ground(HZ + 1);
  else flat_ground(HZ + 1, 0x5E7A42, 0x6E8A4A);
  for (int y = band0(HZ + 8); y < band1(HZ + 13); y++)          // the Indigirka, frozen
    for (int x = 0; x < W; x++)
      if (abs(y - (HZ + 10) - (int) (slut(x / 180.0f) * 2)) < 2) cput(x, y, winter ? 0xBCD2E6 : 0x3A5E86, gdist(y));
  static const int HX[6] = {14, 52, 84, 126, 168, 206}, HY[6] = {138, 148, 134, 152, 140, 156}, HW[6] = {17, 20, 14, 22, 16, 19};
  for (int k = 0; k < 6; k++) {
    float d = gdist(HY[k]);
    house(HX[k], HY[k], HW[k], 7, k % 2 ? 0x5E4430 : 0x6E5238, 0x3E2E24, d, winter);
    for (int j = 1; j < 7; j += 2) crect(HX[k], HY[k] - j, HW[k], 1, 0x4E3828, d);          // logs
    crect(HX[k] + HW[k] - 5, HY[k] - 15, 2, 5, 0x5A4A40, d);
    if (L.dark || L.temp < -30) clamp_light(HX[k] + 2, HY[k] - 4, 0xFFD080, d), clamp_light(HX[k] + 3, HY[k] - 4, 0xFFD080, d);
    for (int i = -6; i < HW[k] + 8; i += 4) cput(HX[k] + i, HY[k] + 2, 0x4A3E30, d), cput(HX[k] + i, HY[k] + 1, 0x4A3E30, d);
    for (int i = -6; i < HW[k] + 6; i++) cput(HX[k] + i, HY[k] + 1, 0x5A4A3A, d);
  }
  // the Pole of Cold monument
  crect(108, 164, 9, 3, 0x8A8E94, 14), crect(110, 142, 5, 22, 0xA8ACB0, 14), crect(111, 144, 3, 14, 0xE8E8E8, 14);
  crect(112, 150, 1, 8, 0xC8342E, 14), cdisc(112, 159, 1, 0xC8342E, 14);
  crect(109, 140, 7, 2, winter ? 0xEEF3F8 : 0x8A8E94, 14);
  // two Yakut horses, shaggy and unbothered
  for (int k = 0; k < 2; k++) {
    int x = 150 + k * 22, y = 172 - k * 5;
    uint32_t coat = k ? 0xB8A88A : 0x7A6248;
    crect(x, y - 6, 9, 4, coat, 16), crect(x + 8, y - 8, 3, 4, coat, 16), cput(x + 11, y - 6, coat, 16);
    crect(x + 1, y - 2, 1, 3, coat, 16, 0.8f), crect(x + 7, y - 2, 1, 3, coat, 16, 0.8f), crect(x + 3, y - 2, 1, 2, coat, 16, 0.7f);
    cput(x - 1, y - 5, 0x3A2E24, 16), cput(x - 1, y - 4, 0x3A2E24, 16), cput(x + 8, y - 9, 0x3A2E24, 16);
  }
}
inline void fg_maw() {
  Look &L = look;
  int HZ = L.HZ;
  // the plains of Bangladesh far below, then the plateau's edge: cliffs with jungle on top
  for (int y = band0(HZ); y < band1(HZ + 40); y++)
    for (int x = 0; x < W; x++) cput(x, y, (x / 11 + y * 2) % 7 == 0 ? 0x6A9098 : y > HZ + 12 ? 0x4E7E52 : 0x5E8A6A, std::max(2500.0f, 24000.0f - (y - HZ) * 900));
  static int16_t top[W];
  for (int x = 0; x < W; x++) {
    float a = x < 88 ? 26 - x * 0.05f : x < 122 ? lerp(21.6f, -16, smooth(88, 122, x)) : x < 152 ? lerp(-16, 12, smooth(128, 152, x)) : 12 + (x - 152) * 0.11f;
    top[x] = HZ - (int) a - (int) (ridge(x, 131, 0.07f) * 7);
  }
  for (int x = 0; x < W; x++) {
    bool gorge = top[x] > HZ + 2;
    float d = gorge ? 3200 : x < 104 ? 800 : 1100;
    int foot = HZ + (gorge ? 14 : 30) + (int) (ridge(x, 137, 0.08f) * 6);
    for (int y = band0(top[x]); y < band1(foot); y++) {
      int dep = y - top[x];
      uint32_t hex = gorge ? 0x4E7A4A : dep < 5 + (int) (hashf(x / 2, 1) * 3) ? ((x + dep) % 3 ? 0x2E6230 : 0x3E7A3A) : (dep / 3 + x / 7) % 3 ? 0x8A7E6E : 0x6E6458;
      if (!gorge && dep > 20 && hash2(x / 2, y / 2) % 3 == 0) hex = 0x3A6A34;
      cput(x, y, hex, d, 0.9f + hashf(x, y) * 0.2f);
    }
  }
  // the near hillside and the village
  for (int y = band0(HZ + 24); y < band1(SH); y++)
    for (int x = 0; x < W; x++) {
      int edge = HZ + 34 - (int) (ridge(x, 141, 0.03f) * 12);
      if (y < edge) continue;
      bool path = abs(x - 120 - (int) (slut((y - HZ) / 90.0f) * 26)) < 2 + (y - edge) / 14;
      cput(x, y, path ? 0x9A8A6A : (x + y * 2) % 7 == 0 ? 0x3E7A34 : 0x4E8E3E, gdist(y) * 0.3f, 0.88f + hashf(x, y) * 0.22f);
    }
  static const int HX[4] = {30, 66, 150, 192}, HY[4] = {162, 150, 156, 168};
  static const uint32_t RC[4] = {0xA8463A, 0x3A6E9A, 0x8A8E94, 0xA8463A};
  for (int k = 0; k < 4; k++) house(HX[k], HY[k], 18, 7, 0xC8BEA0, RC[k], 40, false, 2);
  for (int k = 0; k < 6; k++) palm(10 + k * 43 + (k % 2) * 9, 158 + (k * 5) % 16, 24 + (k % 3) * 5, 30, k % 2 ? 1 : -1);
}
inline void fg_denison() {
  Look &L = look;
  int HZ = L.HZ;
  // the sea, with bergs; the ice cap coming down to it on the left
  for (int y = band0(HZ); y < band1(HZ + 30); y++)
    for (int x = 0; x < W; x++) cput(x, y, 0x1E3248, gdist(y), 0.85f + hashf(x / 4, y) * 0.3f);
  for (int k = 0; k < 3; k++) {
    int x0 = 150 + k * 32, w = 16 - k * 3, h = 5 + (k % 2) * 3;
    crect(x0, HZ + 2 + k * 2 - h, w, h, 0xE8F0F8, 4000 - k * 800), crect(x0, HZ + 1 + k * 2, w, 1, 0x8AB8D8, 4000 - k * 800);
  }
  for (int x = 0; x < 170; x++) {
    int top = HZ - 40 + (int) (x * x * 0.0016f) + (int) (ridge(x, 151, 0.05f) * 4);
    for (int y = band0(top); y < band1(HZ + 22 - x / 12); y++) {
      int n = cloud_tile[((y * 5 - x) & 255) * 256 + ((x + y) & 255)];
      bool crev = n > 196 && y > top + 5;
      cput(x, y, crev ? 0x9AC0E0 : 0xE8F0F8, 2500, y - top < 2 ? 1.06f : 0.90f + (y - top) * 0.002f + n * 0.0003f);
    }
  }
  // the cape: dark rock, old snow in the hollows
  for (int y = band0(HZ + 18); y < band1(SH); y++)
    for (int x = 0; x < W; x++) {
      int edge = HZ + 28 - (int) (ridge(x, 157, 0.04f) * 12);
      if (y < edge) continue;
      int n = cloud_tile[((y * 2) & 255) * 256 + (x & 255)];
      bool snow = n > 150 || y == edge;
      cput(x, y, snow ? 0xEEF3F8 : n > 96 ? 0x4A4038 : 0x5E5248, gdist(y) * 0.4f, snow ? 0.94f + (n - 150) * 0.0006f : 0.9f + hashf(x / 2, y / 2) * 0.16f);
    }
  // Mawson's hut: boards gone silver, a pyramid roof, drift against the weather side
  int hx = 122, hy = 158;
  crect(hx, hy - 9, 34, 9, 0x8A7C66, 40), crect(hx + 34, hy - 6, 12, 6, 0x7A6C58, 40);
  for (int j = 0; j < 12; j++) crect(hx - 1 + j * 3 / 2, hy - 10 - j, 36 - j * 3, 1, j > 9 ? 0xEEF3F8 : 0x6E6252, 40, 0.9f + (j % 2) * 0.1f);
  crect(hx + 14, hy - 6, 4, 6, 0x3A3028, 40), cwin(hx + 5, hy - 5, 40), cwin(hx + 26, hy - 5, 40);
  for (int i = 0; i < 12; i++)
    for (int j = 0; j < 6 - i / 2; j++) cput(L.fx > 0 ? hx - 1 - i : hx + 46 + i, hy - j, 0xEEF3F8, 40);
  rock(190, 150, 30, 12, 0x4A4038, 60, true);
  cline(204, 138, 204, 124, 0x5A4636, 60), cline(200, 128, 208, 128, 0x5A4636, 60);            // the memorial cross
}
inline void fg_generic() {
  Look &L = look;
  int HZ = L.HZ;
  char b = L.biome;
  bool cold = L.temp < 2;
  if (b == 'I') {
    mountains(161, 0.02f, 4, 18, 0xC8D4E0, 0xE6ECF4, 14000, 0);
    snow_ground(HZ);
  } else if (b == 'D') {
    mountains(163, 0.02f, 5, 22, 0x9A7458, 0xB08A64, 16000, -1);
    flat_ground(HZ, 0xD8B078, 0xC89E68, 0.12f);
    for (int k = 0; k < 7; k++) rock(12 + k * 34, HZ + 8 + (k * 11) % 40, 5 + k % 3 * 3, 3 + k % 2 * 2, 0x8A6A4E, 200, false);
  } else if (b == 'T') {
    mountains(165, 0.025f, 5, 20, 0x3E6A40, 0x2E5A34, 9000, -1);
    flat_ground(HZ, 0x4E8A3E, 0x5E9A46);
    for (int k = 0; k < 5; k++) palm(18 + k * 22 + (k % 2) * 6, HZ + 22 + (k * 7) % 12, 22 + (k % 3) * 4, 80, k % 2 ? 1 : -1);
  } else {
    mountains(167, 0.02f, 4, 20, cold ? 0xC8D2DC : 0x5E7A52, cold ? 0x6A6E62 : 0x3E6238, 12000, cold && L.temp < -3 ? 2 : -1);
    if (L.temp < -3) snow_ground(HZ);
    else flat_ground(HZ, cold ? 0x8A8656 : 0x5E8A42, cold ? 0x7A7A4E : 0x6E9A4A);
    for (int k = 0; k < 6; k++) {                 // a line of trees: bare when it is cold
      int x = 8 + k * 17, y = HZ + 12 + (k * 5) % 6;
      cline(x, y, x, y - 9, 0x4A3A2A, 400);
      if (cold)
        for (int j = 0; j < 4; j++) cline(x, y - 4 - j, x + (j % 2 ? 3 : -3), y - 8 - j, 0x4A3A2A, 400);
      else cdisc(x, y - 11, 5, 0x3E6E34, 400), cdisc(x - 2, y - 13, 3, 0x4E8240, 400);
    }
  }
  uint32_t snowc = 0xEEF3F8;
  // the instrument enclosure: screen on its stand, rain gauge, the anemometer mast
  int sx = 142, sy = 160;
  for (int i : {0, 9}) cline(sx + i, sy, sx + i, sy - 8, 0xC8CCD0, 12);
  crect(sx - 1, sy - 18, 12, 10, 0xF4F4F0, 12);
  for (int j = 0; j < 4; j++) crect(sx, sy - 16 + j * 2, 10, 1, 0xB8BCC0, 12);
  crect(sx - 2, sy - 19, 14, 1, L.snowy ? snowc : 0xD8D8D4, 12);
  crect(sx + 22, sy - 7, 4, 7, 0xB8BCC0, 12), crect(sx + 21, sy - 8, 6, 1, 0x8A8E94, 12);
  cline(196, 166, 196, 116, 0xB8BCC0, 14), cline(196, 130, 186, 166, 0x7A828A, 14), cline(196, 130, 206, 166, 0x7A828A, 14);
  crect(60, 150, 26, 12, b == 'D' ? 0xD8C8A8 : 0x8E9AA6, 30), crect(59, 148, 28, 2, L.snowy ? snowc : 0x4A5460, 30);
  crect(70, 154, 5, 8, 0x3A3028, 30), cwin(79, 154, 30), cwin(80, 154, 30);
  for (int i = 0; i < 10; i++) crect(92 + i, 153 - i / 2, 1, 2, 0x26384A, 30);          // a solar panel
  cline(92, 153, 92, 162, 0x5A5E64, 30), cline(101, 149, 101, 162, 0x5A5E64, 30);
  for (int x = 126; x < 218; x += 13) cline(x, 172, x, 163, 0x8A8E94, 10);              // the fence round it
  for (int x = 126; x < 205; x++) cput(x, 165, 0x8A8E94, 10), cput(x, 169, 0x8A8E94, 10);
}

inline void fg_all() {
  switch (look.kind) {
    case 'P': fg_pole(); break;
    case 'V': fg_vostok(); break;
    case 'D': fg_death(); break;
    case 'U': fg_utq(); break;
    case 'S': fg_sahara(); break;
    case 'O': fg_oym(); break;
    case 'M': fg_maw(); break;
    case 'C': fg_denison(); break;
    case 'W': break;                                   // all sea: drawn every frame
    default: fg_generic();
  }
}
// The scene is rebuilt a slice a frame (sky first, then everything in front of it) and swapped in when complete.
inline void scene_step() {
  if (restart) part = 0, restart = false;
  uint16_t *save = px::buf;
  px::buf = back;
  int n = SKY_PARTS + FG_PARTS;
  if (part < SKY_PARTS) sky_rows(part * SH / SKY_PARTS, (part + 1) * SH / SKY_PARTS);
  else {
    int k = part - SKY_PARTS, y0 = look.HZ - 60;
    clip0 = k == 0 ? TOP : y0 + k * (SH - y0) / FG_PARTS, clip1 = y0 + (k + 1) * (SH - y0) / FG_PARTS;
    fg_all();
    clip0 = 0, clip1 = SH;
  }
  px::buf = save;
  if (part == n - 1) std::swap(scene, back), std::swap(mask, mask_back);
  part = (part + 1) % n;
}
inline void build_now() {
  restart = false, part = 0;
  for (int i = 0; i < SKY_PARTS + FG_PARTS; i++) scene_step();
}

// ---- what moves ------------------------------------------------------------------------------------------------------
struct Drop {
  float x, y, sp, h;
};
inline Drop drops[180];
struct Puff {
  float x, y, vx, vy, life;
};
inline Puff puffs[48];
inline void puff(float x, float y, float vx, float vy, float life) {
  for (auto &p : puffs)
    if (p.life <= 0) {
      p = {x, y, vx, vy, life};
      return;
    }
}
inline void flag(int x, int y, int w, int h, uint32_t a, uint32_t b, uint32_t c, float d, int phase) {     // (x, y) = top of the staff
  Look &L = look;
  float sp = L.wind + (L.gust - L.wind) * gust_now;
  int dir = L.fx >= 0 ? 1 : -1;
  float out = clampf(sp / 6.0f, 0.12f, 1);
  for (int i = 0; i < w; i++) {
    float u = i / (float) w;
    int droop = (int) lroundf((1 - out) * i * 0.9f + slut(t_s * (0.6f + sp * 0.08f) + u * 0.8f + phase * 0.17f) * out * 1.3f * u);
    int xx = x + dir * (1 + (int) (i * (0.35f + 0.65f * out)));
    for (int j = 0; j < h; j++) aput(xx, y + j + droop, j * 3 / h == 0 ? a : j * 3 / h == 1 ? b : c, d, 0.9f + 0.1f * (i % 2));
  }
}
// Smoke or vapour from a stack: straight up in still air, laid over by any wind, spreading where it stalls.
inline void plume(int x, int y, float rise, uint16_t c, int seed) {
  Look &L = look;
  float sp = L.wind + (L.gust - L.wind) * gust_now;
  float lean = L.fx * sp * 1.6f;
  for (int k = 0; k < 40; k++) {
    float u = fmodf(k / 40.0f + t_s * 0.05f + seed * 0.13f, 1.0f);
    float hgt = rise * (1 - expf(-u * (2.6f - clampf(sp * 0.12f, 0, 1.6f)))) / (1 + sp * 0.12f);
    float xx = x + lean * u * u * 3 + slut(u * 1.3f + seed * 0.3f + t_s * 0.04f) * (0.4f + u * 2.2f) + (u > 0.75f ? (u - 0.75f) * 60 * (L.fx >= 0 ? 1 : -1) * (sp < 2 ? 1 : 0.3f) : 0);
    int yy = y - (int) hgt, wd = 1 + (int) (u * 3);
    for (int i = -wd; i <= wd; i++) ablend((int) xx + i, yy, c);
    if (u > 0.3f) ablend((int) xx, yy - 1, c);
  }
}
inline void person(int x, int y, uint32_t coat, float d) {
  aput(x, y, 0x202428, d), aput(x + 2, y, 0x202428, d);
  for (int j = 1; j <= 3; j++) aput(x, y - j, 0x2E3A4A, d), aput(x + 2, y - j, 0x2E3A4A, d);
  for (int j = 4; j <= 8; j++)
    for (int i = 0; i < 3; i++) aput(x + i, y - j, coat, d);
  aput(x + 1, y - 9, 0xE0B090, d), aput(x + 1, y - 10, coat, d, 0.8f), aput(x, y - 10, coat, d, 0.8f), aput(x + 2, y - 10, coat, d, 0.8f);
}

// The Drake Passage: ranks of swell, far to near, each a crest line that rises and falls on the real period.
inline void draw_sea(float dt) {
  Look &L = look;
  int HZ = L.HZ;
  float hs = clampf(L.wave, 0.5f, 12), per = clampf(L.wave_s, 5, 18);
  float wspd = L.wind + (L.gust - L.wind) * gust_now;
  int dir = L.fx >= 0 ? 1 : -1;
  const int NB = 16;
  static int16_t crest[NB + 1][W];
  uint16_t deep = col(0x0E2030, 5), mid = col(0x1C3C4E, 5), lightc = col(0x3E6E7C, 5), foam = col(0xE8F0F4, 5);
  uint16_t skyc = rgbi((int) (L.hr * 0.7f), (int) (L.hg * 0.74f), (int) (L.hb * 0.78f)), fogc = rgbi(L.fr, L.fg, L.fb);
  int ship_x = 150, ship_band = 5;
  float amps[NB];
  for (int b = 0; b < NB; b++) {
    float u = b / (float) (NB - 1);                         // 0 far .. 1 near
    float base = HZ + 2 + u * u * (SH - HZ + 18);
    float wl = (22 + u * u * 200) * clampf(per / 10.0f, 0.7f, 1.6f);   // wavelength in px, with perspective
    float amp = std::min(hs * (0.35f + u * u * 5.4f), wl * 0.12f);     // no wave steeper than a wave can be
    float ph = t_s / per + b * 0.37f;
    amps[b] = amp;
    int k1 = (int) (65536 / wl), k2 = (int) (65536 / (wl * 0.41f)), k3 = (int) (65536 / (wl * 2.3f));
    int p1 = (int) (-ph * dir * 65536), p2 = (int) ((-ph * 1.7f * dir + b * 0.7f) * 65536), p3 = (int) ((ph * 0.4f + b) * 65536);
    for (int x = 0; x < W; x++) {
      int h = sin_lut[((x * k1 + p1) >> 8) & 255] * 62 + sin_lut[((x * k2 + p2) >> 8) & 255] * 20 + sin_lut[((x * k3 + p3) >> 8) & 255] * 30;
      crest[b][x] = (int16_t) lroundf(base - amp * (h / 12700.0f + 0.4f));
    }
  }
  for (int x = 0; x < W; x++) crest[NB][x] = SH;
  for (int b = 0; b < NB; b++) {
    float u = b / (float) (NB - 1), amp = amps[b];
    float fw = fogw(lerp(2200, 20, u));
    uint16_t trough = px::mix(px::mix(deep, skyc, 0.25f + 0.2f * (1 - u)), fogc, fw);
    uint16_t top = px::mix(px::mix(u > 0.5f ? lightc : mid, skyc, 0.3f * (1 - u)), fogc, fw);
    uint16_t face = avg(top, trough), fm = px::mix(foam, fogc, fw), wavelet = avg(trough, top);
    int band = 5 + (int) (amp * 0.5f), shift = (int) (t_s * 6) * dir, fq = (int) clampf((wspd - 7) / 3, 1, 6);
    bool caps = wspd > 9, streaks = wspd > 12 && u > 0.3f;
    int peak_y = (int) (HZ + 2 + u * u * (SH - HZ + 18) - amp * 0.95f);
    for (int x = 0; x < W; x++) {
      int c0 = crest[b][x], y0 = std::max(TOP, c0), y1 = std::min(SH, (int) crest[b + 1][x] + (b < NB - 1 ? 0 : 0));
      if (b < NB - 1 && y1 < y0) continue;                   // hidden behind the wave in front
      for (int bb = b + 2; bb <= NB && bb < b + 4; bb++) y1 = std::min(y1, std::max((int) crest[bb][x], y0));
      bool facing = (crest[b][std::min(W - 1, x + 3)] - crest[b][std::max(0, x - 3)]) * dir > 0;
      const uint8_t *tr = cloud_tile + ((b * 37) & 255) * 256;
      for (int y = y0; y < y1; y++) {
        int dep = y - c0;
        uint16_t c = dep < 2 ? top : dep < band ? (facing ? face : top) : trough;
        if (dep > 1 && tr[((x - shift) * 5 + y * 23) & 255] > 200) c = wavelet;                 // wavelets on the faces
        px::buf[y * W + x] = c;
      }
      if (c0 >= TOP && c0 < SH && y1 > y0) {
        bool peak = c0 < peak_y;                               // only the tops break
        if (caps && peak && (hash2(x / 3 + (int) (t_s * 3), b) % 7) < (uint32_t) fq) px::buf[c0 * W + x] = fm, px::buf[std::min(SH - 1, c0 + 1) * W + x] = avg(px::buf[std::min(SH - 1, c0 + 1) * W + x], fm);
        if (streaks && peak && ((x + (int) (t_s * 9) * dir) % 5 == 0))
          for (int y = c0 + 3; y < std::min(y1, c0 + 8); y++) px::buf[y * W + x] = avg(px::buf[y * W + x], fm);
      }
    }
    if (b == ship_band) {          // a research ship, riding it
      float d = 1200;
      int ship_y = crest[b][ship_x], ship_tilt = crest[b][ship_x + 8] - crest[b][ship_x - 8];
      for (int i = -11; i <= 11; i++) {
        int yy = ship_y + 1 + (int) lroundf(i * ship_tilt / 22.0f);
        for (int j = 0; j < 4; j++)
          if (abs(i) < 11 - j / 2 + (i > 0 ? 1 : 0)) aput(ship_x + i, yy - j, j < 1 ? 0x8A2A22 : 0xD8742A, d);
        if (i >= -6 && i <= 0)
          for (int j = 4; j < 8; j++) aput(ship_x + i, yy - j, 0xECECE4, d);
        if (i == -3)
          for (int j = 8; j < 14; j++) aput(ship_x + i, yy - j, 0x5A5E64, d);
        if (i == 5)
          for (int j = 4; j < 11; j++) aput(ship_x + i, yy - j, 0xE8B020, d);
      }
      if (L.dark) px::put(ship_x - 3, ship_y - 14, lamp(0xFFFFFF, d)), px::put(ship_x - 5, ship_y - 5, lamp(0xFFD080, d)), px::put(ship_x - 2, ship_y - 5, lamp(0xFFD080, d));
    }
    if (b >= 9 && wspd > 14)       // spindrift torn off the near crests
      for (int k = 0; k < 3; k++) {
        int x = (int) (hash2(frame_no / 2 + k, b) % W);
        for (int i = 0; i < 6; i++) ablend(x + dir * i, crest[b][x] - 1 - i / 3, fm);
      }
  }
  // an albatross, wings locked, tracing the swell
  if (!L.night) {
    float a = t_s * 0.11f;
    int x = 120 + (int) (slut(a) * 100), y = HZ - 6 + (int) (slut(a * 2.3f + 0.2f) * 22);
    int bank = (int) lroundf(slut(a * 2.3f + 0.45f) * 2);
    uint16_t wing = col(0x2A2E34, 200), body = col(0xF0F0EC, 200);
    for (int i = 1; i <= 7; i++) px::put(x - i, y - bank * i / 4 - (i > 5 ? 1 : 0), wing), px::put(x + i, y + bank * i / 4 - (i > 5 ? 1 : 0), wing);
    px::put(x, y, body), px::put(x + (slut(a + 0.25f) > 0 ? 1 : -1), y, body), px::put(x, y + 1, body);
  }
}

inline void draw_actors(float dt) {
  Look &L = look;
  int HZ = L.HZ;
  uint32_t ms = (uint32_t) (t_s * 1000);
  float sp = L.wind + (L.gust - L.wind) * gust_now;
  uint16_t vapour = rgbi(L.fr + 30, L.fg + 30, L.fb + 34);
  switch (L.kind) {
    case 'P': {
      // twelve flags in a half circle behind the pole
      static const uint32_t FC[12][3] = {{0xC8342E, 0xF4F4F0, 0x2E4E9A}, {0x2E4E9A, 0xF4F4F0, 0xC8342E}, {0xF4F4F0, 0xC8342E, 0xF4F4F0},
                                         {0x2E7A4A, 0xF4F4F0, 0xC8342E}, {0x2E4E9A, 0xE8C030, 0x2E4E9A}, {0xC8342E, 0xC8342E, 0xF4F4F0},
                                         {0x1E3A6E, 0xF4F4F0, 0x1E3A6E}, {0xF4F4F0, 0x2E4E9A, 0xC8342E}, {0x2E2E2E, 0xC8342E, 0xE8C030},
                                         {0x6AA8D8, 0xF4F4F0, 0x6AA8D8}, {0xC8342E, 0xF4F4F0, 0xC8342E}, {0x2E7A4A, 0xE8C030, 0x2E4E9A}};
      for (int k = 0; k < 12; k++) {
        float a = PI * k / 11.0f;
        int x = 170 - (int) lroundf(cosf(a) * 50), y = 158 - (int) lroundf(sinf(a) * 15);
        for (int j = 0; j < 17; j++) aput(x, y - j, 0xB8BCC0, 20);
        flag(x, y - 17, 8, 5, FC[k][0], FC[k][1], FC[k][2], 20, k);
      }
      if (ms % 2000 < 300 && L.dark) px::put(60, HZ - 31, lamp(0xFF3020, 900));
      if (L.dark) glow(70, HZ - 6, 14, 30, 24, 10);
      break;
    }
    case 'V':
      plume(51, HZ - 14, 34, vapour, 1), plume(96, HZ - 6, 20, vapour, 4);
      for (int j = 0; j < 12; j++) aput(118, HZ - 5 - j, 0xB8BCC0, 500);
      flag(118, HZ - 17, 9, 5, 0xF4F4F0, 0x2E4E9A, 0xC8342E, 500, 0);
      if (ms % 1800 < 300) px::put(180, HZ - 45, lamp(0xFF3020, 500));
      if (ms % 1800 > 900 && ms % 1800 < 1200) px::put(146, HZ - 31, lamp(0xFF3020, 500));
      break;
    case 'D': {
      // the sign reads the real temperature
      Place *p = selected();
      if (p && !std::isnan(p->temp)) {
        char b[12];
        uint16_t c = L.temp >= 43 ? px::hex(0xFF5A3A) : L.temp >= 32 ? px::hex(0xFFA040) : px::hex(0xFFD070);
        snprintf(b, sizeof b, "%d*F", (int) lroundf(p->temp * 1.8f + 32));
        px::text_center(199, 132, b, c);
        snprintf(b, sizeof b, "%d*C", (int) lroundf(p->temp));
        px::text_center(199, 141, b, px::hex(0xC8A070));
      }
      break;
    }
    case 'U':
      if (L.dark) glow(160, HZ + 26, 12, 34, 26, 10), glow(210, HZ + 28, 12, 34, 26, 10);
      if (ms % 2400 < 400) px::put(222, HZ - 13, lamp(0xFF3020, 900));
      if (L.temp < -5)
        for (int k = 0; k < 4; k++) plume(152 + k * 24, HZ + 26 + (k % 2) * 4 - 16, 12, vapour, k + 7);
      break;
    case 'S':
      if (!L.night && sp < 11) {             // a caravan along the middle dune
        for (int k = 0; k < 4; k++) {
          float u = fmodf(t_s * 0.004f + k * 0.035f, 1.0f);
          int x = (int) (u * (W + 40)) - 20;
          int y = HZ + 16 - (int) (ridge(x, 107, 0.022f) * 16) + 1;
          uint16_t c = col(0x4A3220, 2200);
          int bob = ((int) (t_s * 2 + k) % 2);
          for (int i = 0; i < 5; i++) px::put(x + i, y - 4 - bob, c);
          px::put(x + 2, y - 5 - bob, c), px::put(x + 5, y - 5 - bob, c), px::put(x + 6, y - 6 - bob, c), px::put(x + 6, y - 7 - bob, c);
          px::put(x, y - 3, c), px::put(x + 4, y - 3, c), px::put(x + (bob ? 1 : 0), y - 2, c), px::put(x + (bob ? 3 : 4), y - 2, c);
          if (k == 3) px::put(x + 9, y - 3, c), px::put(x + 9, y - 4, c), px::put(x + 9, y - 5, col(0x2E4E8A, 2200));
        }
      }
      break;
    case 'O': {
      static const int HX[6] = {14, 52, 84, 126, 168, 206}, HY[6] = {138, 148, 134, 152, 140, 156}, HW[6] = {17, 20, 14, 22, 16, 19};
      if (L.temp < 8)
        for (int k = 0; k < 6; k++) plume(HX[k] + HW[k] - 4, HY[k] - 16, 46 + (k % 3) * 8, vapour, k);
      if (L.temp < -15 && ms % 3000 < 900)          // the horses' breath
        for (int k = 0; k < 2; k++) ablend(162 + k * 22 + (ms % 3000) / 300, 164 - k * 5 - (ms % 3000) / 450, vapour);
      break;
    }
    case 'M': {
      // waterfalls off the plateau: threads in the dry months, torrents in the monsoon or after rain
      float flow = clampf((L.monsoon ? 0.6f : 0.15f) + L.rain / 12.0f, 0.12f, 1);
      static const int FX[5] = {22, 58, 88, 168, 208}, FT[5] = {70, 72, 74, 82, 76}, FL[5] = {44, 40, 36, 38, 44};
      uint16_t wc = col(0xF0F6FA, 500);
      for (int k = 0; k < 5; k++) {
        if (k % 2 && flow < 0.3f) continue;
        int wd = 1 + (int) (flow * 3.4f);
        for (int j = 0; j < FL[k]; j++) {
          int y = FT[k] + j, x = FX[k] + (int) (slut(j / 50.0f + k) * 2);
          for (int i = 0; i < wd; i++)
            if ((j + i * 3 - (int) (t_s * 22)) % 5 != 0 || flow > 0.7f) ablend(x + i, y, wc);
          if (flow > 0.5f)
            for (int i = 0; i < wd - 1; i++)
              if ((j + i) % 3) px::put(x + i, y, wc);
        }
        for (int i = -3 - wd; i <= 3 + wd; i++) ablend(FX[k] + i, FT[k] + FL[k] - (int) (hash2(i + frame_no / 2, k) % 4), wc);
      }
      // cloud lying in the gorge
      int ox = (int) (t_s * (1 + L.wind * 0.3f));
      uint16_t fc = rgbi(L.fr + 16, L.fg + 16, L.fb + 16);
      float mist = clampf(L.cover * 0.8f + (L.precip ? 0.3f : 0), 0, 1);
      if (mist > 0.2f)
        for (int y = HZ - 14; y < HZ + 22; y++)
          for (int x = 96; x < 160; x++)
            if (cloud_tile[((y * 4) & 255) * 256 + ((x * 2 + ox) & 255)] > 250 - (int) (mist * 110) - abs(x - 128) * -1) ablend(x, y, fc);
      person(108, 172, 0xC8A050, 16);
      // the knup: a woven shell worn against the rain
      for (int i = -2; i <= 4; i++) aput(108 + i, 161 + abs(i - 1) / 2, 0xB89A5A, 16);
      break;
    }
    case 'C': {
      // penguins by the hut, shuffling round to keep their backs to it
      for (int k = 0; k < 7; k++) {
        int x = 52 + (k * 11) % 44 + (int) lroundf(slut(t_s * 0.03f + k * 0.21f) * 2), y = 170 + (k * 5) % 12;
        int lean = sp > 12 ? (L.fx >= 0 ? 1 : -1) : 0;
        for (int j = 0; j < 6; j++) aput(x + (j > 3 ? lean : 0), y - j, 0x16181C, 14), aput(x + 1 + (j > 3 ? lean : 0), y - j, j < 4 && j > 0 ? 0xF4F4F0 : 0x16181C, 14);
        aput(x + 2 + lean, y - 5, 0xE88A2A, 14);
      }
      if (L.dark) glow(128, 152, 8, 30, 22, 8);
      // whitecaps running out to sea, away from the ice
      for (int k = 0; k < (int) clampf(sp * 1.6f, 4, 40); k++) {
        int y = HZ + 3 + (int) (hash2(k, 1) % 24);
        int x = (int) (fmodf(hash2(k, 2) % W + t_s * (4 + sp * 0.5f), W + 20.0f)) - 10;
        if (x > 170 - (y - HZ) || y < HZ + 14) aput(x, y, 0xE6EEF6, gdist(y)), aput(x + 1, y, 0xE6EEF6, gdist(y));
      }
      break;
    }
    case 'G': {
      // cups turn with the wind, the vane points into it
      int cup = (int) lroundf(slut(t_s * (0.2f + sp * 0.22f)) * 5);
      for (int i = -abs(cup); i <= abs(cup); i++) aput(196 + i, 115, 0x5A5E64, 14);
      aput(196 + cup, 114, 0x202428, 14), aput(196 - cup, 114, 0x202428, 14), aput(196 + cup, 115, 0x202428, 14), aput(196 - cup, 115, 0x202428, 14);
      int vd = L.fx >= 0 ? -1 : 1;
      for (int i = 0; i < 7; i++) aput(196 + vd * i - vd * 2, 122, 0xC8342E, 14);
      aput(196 - vd * 3, 121, 0xC8342E, 14), aput(196 - vd * 3, 123, 0xC8342E, 14), aput(196 - vd * 4, 120, 0xC8342E, 14), aput(196 - vd * 4, 124, 0xC8342E, 14);
      if (L.dark) glow(80, 154, 9, 34, 26, 10);
      break;
    }
  }
}

inline void weather(float dt) {
  Look &L = look;
  int HZ = L.HZ;
  float lightk = std::max(L.light, 0.34f);
  float sp = L.wind + (L.gust - L.wind) * gust_now;
  // aurora: curtains over the dark half of the sky, brighter and further down the sky as Kp climbs
  if (L.aurora > 0.02f) {
    for (int rb = 0; rb < 2; rb++) {
      float drift = t_s * (0.012f + rb * 0.007f);
      for (int x = 0; x < W; x++) {
        // the ribbon's lower edge wanders; rays along it brighten and fade
        float edge = HZ - 22 - rb * 20 - L.aurora * 12 + slut(x / 190.0f + drift + rb * 0.4f) * 13 + slut(x / 61.0f - drift * 2.3f) * 5;
        int ray = cloud_tile[((rb * 90 + (int) (t_s * 4)) & 255) * 256 + ((x * 3 + (int) (t_s * 7) * (rb ? -1 : 1)) & 255)];
        int fold = cloud_tile[((40 + rb * 50) & 255) * 256 + ((x + (int) (t_s * 2)) & 255)];
        float inten = L.aurora * clampf((fold - 70) / 90.0f, 0, 1) * (0.45f + 0.55f * clampf((ray - 60) / 120.0f, 0, 1)) * (rb ? 0.7f : 1);
        if (inten < 0.03f) continue;
        int bot = (int) edge, len = 16 + (int) (inten * 44) + (ray >> 4);
        for (int j = -2; j < len; j++) {
          int y = bot - j;
          if (y < TOP || y >= HZ || mask[y * W + x] == 1) continue;
          float u = j / (float) len;
          float k = inten * (j < 0 ? 0.35f : (1 - u) * (1 - u)) * (mask[y * W + x] == 2 ? 0.3f : 1);
          px::add_light(x, y, (int) (k * (20 + 150 * u * L.aurora)), (int) (k * 215 * (1 - u * 0.6f)), (int) (k * (60 + 110 * u)));
        }
      }
    }
  }
  // diamond dust: ice crystals falling out of a clear sky, catching the light
  if (L.crystals)
    for (int k = 0; k < 46; k++) {
      uint32_t h = hash2(k, (int) (t_s * 2.5f) + k * 7);
      int x = h % W, y = TOP + (h >> 8) % (SH - TOP);
      int b = (int) (150 * lightk + 60);
      if ((h >> 20) % 3 == 0) px::add_light(x, y, b, b, b + 10);
    }
  // rain or snow
  int n = L.precip == 2 ? (int) (40 + L.pint * 130) : L.precip == 1 ? (int) (30 + L.pint * 150) : 0;
  bool drift = L.snowy && L.temp < -1 && sp > 8;          // snow lifted off the ground
  bool sand = L.dust > 0.05f;
  if (!n && drift) n = (int) clampf((sp - 7) * 9, 12, 170);
  if (!n && sand) n = (int) (L.dust * 150);
  bool low = L.precip == 0;
  float speed = sp * (low ? 7.5f : 3.4f);
  uint16_t c1 = sand ? col(0xF0C080, 6) : rgbi(244 * lightk + 10, 247 * lightk + 10, 250 * lightk + 12), c2 = avg(c1, rgbi(L.fr, L.fg, L.fb));
  for (int i = 0; i < 180; i++) {
    Drop &f = drops[i];
    if (i >= n) {
      f.sp = 0;
      continue;
    }
    if (f.sp == 0) f = {px::frange(0, W), px::frange(low ? HZ : TOP, SH), px::frange(0.6f, 1.3f), px::frange(0, 1)};
    float vx = L.fx * speed * f.sp, vy = L.precip == 1 ? 175 * f.sp : low ? slut(t_s * 0.5f + i * 0.13f) * 5 : 14 + f.h * 14;
    f.x += vx * dt, f.y += vy * dt;
    if (f.x < -10 || f.x > W + 10 || f.y > SH + 4 || f.y < TOP - 6) {
      f.sp = px::frange(0.6f, 1.3f), f.h = px::frange(0, 1);
      bool side = low || fabsf(vx) > fabsf(vy) * 0.9f;
      f.x = side ? (vx > 0 ? -8 : W + 8) : px::frange(-20, W + 20);
      f.y = low ? SH - f.h * f.h * (SH - HZ + (sp > 18 ? 40 : 6)) : side ? px::frange(TOP, SH) : TOP - 3;
    }
    int x = (int) f.x, y = (int) f.y;
    if (y < TOP || y >= SH) continue;
    if (L.precip == 1) {
      int x2 = x - (int) (vx * 0.035f);
      for (int k = 0; k < 5; k++) ablend(x + (x2 - x) * k / 5, y - k, c2);
    } else {
      int len = low ? (int) clampf(fabsf(vx) * 0.05f, 1, 9) : 0;
      for (int k = 0; k <= len; k++) {
        int xx = x - (vx > 0 ? k : -k);
        if (xx >= 0 && xx < W) px::buf[y * W + xx] = k < 1 ? c1 : avg(px::buf[y * W + xx], c1);
      }
    }
  }
  // ice fog pooled over the village; heat shimmer over hot ground
  if (L.icefog) {
    uint16_t fc = rgbi(L.fr + 14, L.fg + 14, L.fb + 18);
    int ox = (int) (t_s * 1.5f);
    for (int y = HZ - 8; y < SH; y++) {
      int thr = 150 - (y - HZ) / 2 + (y < HZ + 6 ? (HZ + 6 - y) * 9 : 0);
      const uint8_t *tr = cloud_tile + ((y * 2 + 11) & 255) * 256;
      for (int x = 0; x < W; x++)
        if (tr[(x + ox) & 255] > thr) px::buf[y * W + x] = avg(px::buf[y * W + x], fc);
    }
  }
  if ((L.kind == 'D' || L.kind == 'S' || (L.kind == 'G' && L.biome == 'D')) && L.temp > 35 && L.sun_el > 5) {
    static uint16_t tmp[W];
    for (int y = HZ - 7; y < HZ + 12; y++) {
      int sh = (int) lroundf(slut(t_s * 0.9f + y * 0.21f) * 1.3f + slut(t_s * 1.7f + y * 0.37f) * 0.6f);
      if (!sh) continue;
      uint16_t *row = px::buf + y * W;
      memcpy(tmp, row, W * 2);
      for (int x = 0; x < W; x++) row[x] = tmp[std::max(0, std::min(W - 1, x + sh))];
    }
  }
  if (L.thunder) {
    bolt_t -= dt;
    if (bolt_t <= 0) bolt_t = px::frange(3, 10), flash = 1;
    if (flash > 0) {
      int add = (int) (64 * flash);
      for (int y = TOP; y < HZ; y++)
        for (int x = 0; x < W; x++)
          if (mask[y * W + x] != 1) px::add_light(x, y, add, add, add + 10);
      flash -= dt * 5;
    }
  }
}

// ---- top band and strip --------------------------------------------------------------------------------------------
inline int fahr(float c) { return (int) lroundf(c * 1.8f + 32); }
inline const char *compass(float deg) {
  static const char *N[16] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
  return N[(int) floorf(fmodf(deg + 371.25f, 360.0f) / 22.5f) & 15];
}
inline void fit(int x, int y, const char *s, uint16_t c, int x_max = W - 3) {
  char b[48];
  int n = std::max(0, std::min((int) sizeof b - 1, (x_max - x + 1) / 6));
  snprintf(b, n + 1, "%s", s);
  px::text(x, y, b, c);
}
static const uint32_t CAT_COL[4] = {0xFF7A4A, 0x7CC8FF, 0x6FE0B8, 0x5C9CFF};
inline void rec_value(int cat, const Rec &r, char *b, size_t n) {
  if (cat < 2) snprintf(b, n, "%d*F", fahr(r.value));
  else if (cat == 2) snprintf(b, n, "%d MPH", (int) lroundf(r.value * MPH));
  else snprintf(b, n, "%.2f IN", r.value / 25.4f);
}
inline void draw_band() {
  px::rect(0, 0, W, TOP, px::hex(0x0A141E));
  px::hline(0, TOP - 1, W, px::hex(0x22364A));
  static const char *TAG[4] = {"HOT", "COLD", "WIND", "RAIN"};
  for (int cat = 0; cat < 4; cat++) {
    const Rec &r = recs[cat * 5];
    int x = (cat % 2) * 120 + 3, y = 1 + (cat / 2) * 9;
    uint16_t c = px::hex(CAT_COL[cat]);
    px::text(x, y, TAG[cat], c);
    if (!r.ok) continue;
    char b[40], v[14];
    rec_value(cat, r, v, sizeof v);
    snprintf(b, sizeof b, "%s %s", v, r.name.c_str());
    fit(x + px::text_width(TAG[cat]) + 5, y, b, sel_rec == cat * 5 ? px::hex(0xFFFFFF) : px::hex(0xC8D2DC), (cat % 2) * 120 + 117);
  }
}
inline void draw_strip(Place *p) {
  px::rect(0, SH, W, H - SH, px::hex(0x0A141E));
  px::hline(0, SH, W, px::hex(0x22364A));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C);
  char b[64];
  int y = SH + 4, right = W - 3;
  if (!p) {
    px::text(3, y, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  if (p->src == 'O' && !std::isnan(p->age)) {
    float age = p->age + (esphome::millis() - p->rx) / 60000.0f;
    if (age < 100) snprintf(b, sizeof b, "%dM", (int) age);
    else snprintf(b, sizeof b, "%dH", (int) (age / 60 + 0.5f));
  } else snprintf(b, sizeof b, "%s", p->src == 'O' ? "" : "MODEL");
  right -= px::text_width(b);
  px::text(right, y, b, faint);
  right -= 7;
  if (!std::isnan(p->now_min)) {
    int m = ((int) (p->now_min + (esphome::millis() - p->rx) / 60000.0f)) % 1440;
    int h = m / 60;
    snprintf(b, sizeof b, "%d:%02d %s", h % 12 == 0 ? 12 : h % 12, m % 60, h < 12 ? "AM" : "PM");
    right -= px::text_width(b);
    px::text(right, y, b, dim);
    right -= 7;
  }
  fit(3, y, p->name.c_str(), white, right);
  y += 11;
  if (!std::isnan(p->temp)) {
    snprintf(b, sizeof b, "%d*F", fahr(p->temp));
    px::text(3, y, b, white);
    int x = 3 + px::text_width(b) + 8;
    snprintf(b, sizeof b, "%d*C", (int) lroundf(p->temp));
    px::text(x, y, b, dim);
  }
  if (!std::isnan(p->feels) && fabsf(p->feels - p->temp) >= 1.5f) {
    snprintf(b, sizeof b, "FEELS %d*F", fahr(p->feels));
    px::text(W - 3 - px::text_width(b), y, b, p->feels < -40 ? px::hex(0x7CC8FF) : p->feels > 40 ? px::hex(0xFF7A4A) : dim);
  }
  y += 9;
  int x = 3;
  if (!std::isnan(p->wind)) {
    int w = (int) lroundf(p->wind * MPH), g = (int) lroundf(nz(p->gust, p->wind) * MPH);
    const char *dir = std::isnan(p->wdir) || w == 0 ? "" : compass(p->wdir);
    if (w == 0) snprintf(b, sizeof b, "WIND CALM");
    else if (g > w + 2) snprintf(b, sizeof b, "WIND %s %d GUST %d MPH", dir, w, g);
    else snprintf(b, sizeof b, "WIND %s %d MPH", dir, w);
    px::text(x, y, b, w >= 40 || g >= 50 ? px::hex(0xFFD15A) : dim);
    x += px::text_width(b) + 8;
  }
  const char *t = p->text.c_str();
  char rb[24];
  if (p->kind == 'G' && !std::isnan(p->rain) && p->rain >= 0.25f) snprintf(rb, sizeof rb, "RAIN %.2f IN/H", p->rain / 25.4f), t = rb;
  if (*t && W - 3 - px::text_width(t) >= x) px::text(W - 3 - px::text_width(t), y, t, dim);
  y += 9;
  uint32_t accent = p->kind == 'D' || p->kind == 'S' ? 0xFF9A5A : p->kind == 'M' ? 0x6CB0FF : p->kind == 'W' || p->kind == 'C' ? 0x6FE0B8 : 0x8FD8FF;
  if (p->kind == 'G' && sel_rec >= 0) accent = CAT_COL[sel_rec / 5];
  fit(3, y, p->claim.c_str(), px::hex(accent));
  y += 9;
  fit(3, y, p->record.c_str(), faint);
}

// ---- the board: top five of each on a map of the world ----------------------------------------------------------------
inline void build_map() {
  uint16_t *save = px::buf;
  px::buf = mapbg;
  px::fill(px::hex(0x08131F));
  uint16_t coast = px::hex(0x3E6E62);
  int nruns = sizeof(MAP_RUNS) / sizeof(MAP_RUNS[0]) / 2;
  for (int r = 0; r < nruns; r++) {
    int start = MAP_RUNS[r * 2], count = MAP_RUNS[r * 2 + 1];
    int x0 = MAP_PTS[start * 2] / 8, y0 = MAP_PTS[start * 2 + 1] / 8 + 11;
    for (int i = 1; i < count; i++) {
      int x1 = MAP_PTS[(start + i) * 2] / 8, y1 = MAP_PTS[(start + i) * 2 + 1] / 8 + 11;
      if (abs(x1 - x0) < 100) px::line(x0, y0, x1, y1, coast);
      x0 = x1, y0 = y1;
    }
  }
  px::buf = save;
  map_dirty = false;
}
inline void map_xy(float lat, float lon, int &x, int &y) { x = (int) ((lon + 180) / 1.5f), y = 11 + (int) ((90 - lat) / 1.5f); }
inline int board_row_y(int cat, int rank) { return 134 + (cat / 2) * 53 + 10 + rank * 8; }
inline void draw_board() {
  if (map_dirty) build_map();
  memcpy(px::buf, mapbg, W * H * 2);
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C), shadow = px::hex(0x02060A);
  px::text(3, 2, "RIGHT NOW", dim);
  for (auto &p : places) {                    // the nine places, as small crosses
    int x, y;
    map_xy(p.lat, p.lon, x, y);
    px::put(x, y, faint), px::put(x - 1, y, faint), px::put(x + 1, y, faint), px::put(x, y - 1, faint), px::put(x, y + 1, faint);
  }
  static const char *HEAD[4] = {"HOTTEST", "COLDEST", "WINDIEST", "WETTEST"};
  for (int cat = 3; cat >= 0; cat--)
    for (int k = 4; k >= 0; k--) {
      const Rec &r = recs[cat * 5 + k];
      if (!r.ok) continue;
      int x, y;
      map_xy(r.lat, r.lon, x, y);
      uint16_t c = px::hex(CAT_COL[cat]);
      px::disc(x, y, k == 0 ? 3 : 2, shadow), px::disc(x, y, k == 0 ? 2 : 1, c);
      if (sel_rec == cat * 5 + k)
        for (int a = 0; a < 20; a++) px::put((int) lroundf(x + cosf(a * 0.314f) * 5), (int) lroundf(y + sinf(a * 0.314f) * 5), white);
    }
  px::hline(0, 132, W, px::hex(0x1B2C3D));
  for (int cat = 0; cat < 4; cat++) {
    int x0 = (cat % 2) * 120 + 3, y0 = 134 + (cat / 2) * 53;
    px::text(x0, y0, HEAD[cat], px::hex(CAT_COL[cat]));
    for (int k = 0; k < 5; k++) {
      const Rec &r = recs[cat * 5 + k];
      if (!r.ok) continue;
      char v[14], b[40];
      rec_value(cat, r, v, sizeof v);
      int y = board_row_y(cat, k);
      px::text(x0, y, v, sel_rec == cat * 5 + k ? white : dim);
      snprintf(b, sizeof b, "%s", r.name.c_str());
      fit(x0 + (cat == 3 ? 48 : cat == 2 ? 42 : 36), y, b, r.src == 'M' ? faint : white, (cat % 2) * 120 + 116);
    }
  }
}

// ---- this place's year -----------------------------------------------------------------------------------------------
inline void draw_year() {
  px::fill(px::hex(0x08131F));
  Place *p = selected();
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C), rule = px::hex(0x1B2C3D);
  if (!p || !p->has_yr) {
    px::text(3, 4, p ? p->name.c_str() : "NO DATA", white);
    px::text(3, 20, "NO NORMALS FOR THIS PLACE", dim);
    return;
  }
  char b[40];
  px::text(3, 4, p->name.c_str(), white);
  px::text(W - 3 - px::text_width("NORMAL YEAR"), 4, "NORMAL YEAR", faint);
  int lo = 9999, hi = -9999, pmax = 1;
  for (int m = 0; m < 12; m++) lo = std::min(lo, (int) p->lo[m]), hi = std::max(hi, (int) p->hi[m]), pmax = std::max(pmax, (int) p->pr[m]);
  int now10 = (int) (p->temp * 10);
  lo = std::min(lo, now10) - 30, hi = std::max(hi, now10) + 30;
  int y0 = 22, y1 = 150, x0 = 34, cw = 17;
  auto ty = [&](float t10) { return y1 - (int) ((t10 - lo) * (y1 - y0) / (float) (hi - lo)); };
  // a line every 20 F
  for (int f = -140; f <= 140; f += 20) {
    float c10 = (f - 32) / 1.8f * 10;
    if (c10 < lo || c10 > hi) continue;
    int y = ty(c10);
    px::hline(x0 - 2, y, 12 * cw + 2, f == 0 || f == 32 ? px::hex(0x2C4A60) : rule);
    snprintf(b, sizeof b, "%d", f);
    px::text(x0 - 5 - px::text_width(b), y - 3, b, faint);
  }
  static const char *MON = "JFMAMJJASOND";
  for (int m = 0; m < 12; m++) {
    int x = x0 + m * cw, ya = ty(p->hi[m]), yb = ty(p->lo[m]);
    for (int y = ya; y <= yb; y++) {
      float c = (lo + (y1 - y) * (hi - lo) / (float) (y1 - y0)) / 10.0f;
      uint16_t col = c > 35 ? px::hex(0xFF5A3A) : c > 22 ? px::hex(0xFFA040) : c > 8 ? px::hex(0xE8D060) : c > -5 ? px::hex(0x7CD0C0)
                     : c > -25 ? px::hex(0x6CA8F0) : c > -50 ? px::hex(0x7A7AE8) : px::hex(0xB06AE0);
      px::hline(x + 3, y, cw - 6, col);
    }
    char s[2] = {MON[m], 0};
    px::text(x + cw / 2 - 2, y1 + 6, s, m + 1 == p->month ? white : faint);
    int ph = (int) (p->pr[m] * 33.0f / pmax);
    px::rect(x + 3, 216 - ph, cw - 6, ph, px::hex(0x3C78D8));
  }
  // today: where we are in the year, and what it is doing now
  int days = 365, tx = x0 + (int) ((p->doy - 0.5f) * 12 * cw / days), tyy = ty(now10);
  for (int y = y0; y <= y1; y += 2) px::put(tx, y, dim);
  px::disc(tx, tyy, 3, px::hex(0x02060A)), px::disc(tx, tyy, 2, white);
  snprintf(b, sizeof b, "NOW %d*F", fahr(p->temp));
  int lx = tx + 7 + px::text_width(b) > W - 2 ? tx - 7 - px::text_width(b) : tx + 7;
  int ly = std::max(y0, std::min(y1 - 8, tyy - 3));
  px::rect(lx - 2, ly - 2, px::text_width(b) + 4, 11, px::hex(0x08131F));
  px::text(lx, ly, b, white);
  px::hline(0, 168, W, rule);
  px::text(3, 172, "PRECIPITATION", faint);
  snprintf(b, sizeof b, "MOST %.1f IN A MONTH", pmax / 25.4f);
  px::text(W - 3 - px::text_width(b), 172, b, faint);
  px::text(3, 228, "HIGH TO LOW *F", faint);
  px::text(W - 3 - px::text_width("ERA5 2015-2024"), 228, "ERA5 2015-2024", faint);
}

// ---- data from the PC ------------------------------------------------------------------------------------------
inline float fnum(const std::string &s) { return s.empty() ? NAN : strtof(s.c_str(), nullptr); }
inline Place *find(const std::string &id) {
  for (auto &p : places)
    if (p.id == id) return &p;
  return nullptr;
}
inline void parse12(const std::string &csv, int16_t *out) {
  size_t p = 0;
  for (int i = 0; i < 12; i++) {
    size_t e = csv.find(',', p);
    if (e == std::string::npos) e = csv.size();
    out[i] = e > p ? (int16_t) atoi(csv.c_str() + p) : 0;
    p = std::min(csv.size(), e + 1);
  }
}
inline void select_changed() {
  if (sel_rec >= 0 && recs[sel_rec].ok) fill_generic();
  update_look();
  for (auto &f : drops) f.sp = 0;
  build_now();
}
inline void update(const std::string &data) {
  size_t pos = 0;
  static std::string f[32];
  bool got = false, got_rec = false;
  std::string touched;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 32);
    if (n >= 2 && f[0] == "sky") {
      kp = n > 2 ? nz(fnum(f[2]), 0) : 0;
      got = true;
    } else if (n >= 30 && f[0] == "pl") {
      Place *p = find(f[1]);
      if (!p) {
        if (places.size() >= 12) continue;
        places.emplace_back();
        p = &places.back();
        p->id = f[1];
      }
      p->name = f[2], p->kind = f[3].empty() ? 'G' : f[3][0], p->lat = fnum(f[4]), p->lon = fnum(f[5]);
      p->src = f[6].empty() ? 'M' : f[6][0], p->age = fnum(f[7]), p->temp = fnum(f[8]), p->feels = fnum(f[9]);
      p->wind = fnum(f[10]), p->gust = fnum(f[11]), p->wdir = fnum(f[12]), p->rain = fnum(f[13]), p->cloud = fnum(f[14]);
      p->wcode = fnum(f[15]), p->vis = fnum(f[16]), p->sun_el = fnum(f[17]), p->sun_az = fnum(f[18]), p->moon_el = fnum(f[19]);
      p->moon_az = fnum(f[20]), p->phase = nz(fnum(f[21]), 0.5f), p->now_min = fnum(f[22]), p->month = atoi(f[23].c_str());
      p->doy = atoi(f[24].c_str()), p->wave = fnum(f[25]), p->wave_s = fnum(f[26]), p->snow = fnum(f[27]);
      p->claim = f[28], p->record = f[29], p->text = n > 30 ? f[30] : "";
      p->rx = esphome::millis();
      touched = p->id;
      got = true;
    } else if (n >= 5 && f[0] == "yr") {
      Place *p = find(f[1]);
      if (p) parse12(f[2], p->hi), parse12(f[3], p->lo), parse12(f[4], p->pr), p->has_yr = true;
    } else if (n >= 20 && f[0] == "rec") {
      int cat = f[1] == "H" ? 0 : f[1] == "C" ? 1 : f[1] == "W" ? 2 : 3, rank = atoi(f[2].c_str());
      if (rank < 1 || rank > 5) continue;
      if (!got_rec) {
        for (auto &r : recs) r.ok = false;
        got_rec = true;
      }
      Rec &r = recs[cat * 5 + rank - 1];
      r.ok = true, r.name = f[3], r.cc = f[4], r.lat = fnum(f[5]), r.lon = fnum(f[6]), r.value = nz(fnum(f[7]), 0);
      r.src = f[8].empty() ? 'O' : f[8][0], r.temp = fnum(f[9]), r.wind = fnum(f[10]), r.wdir = fnum(f[11]), r.cloud = fnum(f[12]);
      r.rain = fnum(f[13]), r.wcode = fnum(f[14]), r.sun_el = fnum(f[15]), r.sun_az = fnum(f[16]), r.now_min = fnum(f[17]);
      r.biome = f[18].empty() ? 'L' : f[18][0], r.month = atoi(f[19].c_str());
    }
  }
  if (!got) return;
  bool first = rx_ms == 0;
  rx_ms = esphome::millis();
  if (got_rec && sel_rec >= 0) {
    if (!recs[sel_rec].ok) sel_rec = -1;
    else generic.rx = 0, fill_generic();
  }
  Place *p = selected();
  if (first || got_rec || (p && p->id == touched)) {
    Look was = look;
    update_look();
    if (first || was.kind != look.kind || was.snowy != look.snowy || was.water != look.water) build_now();
  }
}
inline void set_time(bool, int, int) {}

inline void select_step(int d) {
  if (places.empty()) return;
  int i = 0, n = (int) places.size();
  if (sel_rec >= 0) sel_rec = -1, d = 0;
  for (int k = 0; k < n; k++)
    if (places[k].id == sel_id) i = k;
  sel_id = places[(i + d + n) % n].id;
  select_changed();
}
inline void pick_rec(int i) {
  if (i < 0 || i >= 20 || !recs[i].ok) return;
  sel_rec = i, generic.rx = 0;
  select_changed();
  view = 0;
}
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  if (e == px::SWIPE_UP) view = std::min(sel_rec >= 0 ? 1 : 2, view + 1);
  else if (e == px::SWIPE_DOWN) view = std::max(0, view - 1);
  else if (e == px::TAP && view == 0 && px::event_y < TOP) pick_rec(((px::event_y >= 10 ? 2 : 0) + (px::event_x >= 120 ? 1 : 0)) * 5);
  else if (e == px::TAP && view == 1) {
    int hit = -1;
    if (px::event_y >= 134) {
      int cat = (px::event_y >= 187 ? 2 : 0) + (px::event_x >= 120 ? 1 : 0);
      int k = (px::event_y - (134 + (cat / 2) * 53) - 8) / 8;
      if (k >= 0 && k < 5) hit = cat * 5 + k;
    } else {
      int best = 14 * 14;
      for (int i = 0; i < 20; i++) {
        if (!recs[i].ok) continue;
        int x, y;
        map_xy(recs[i].lat, recs[i].lon, x, y);
        int d = (x - px::event_x) * (x - px::event_x) + (y - px::event_y) * (y - px::event_y);
        if (d < best) best = d, hit = i;
      }
    }
    pick_rec(hit);
  } else if (e == px::TAP && view == 2) view = 0;
  else if (e == px::TAP || e == px::SWIPE_LEFT) select_step(1);
  else if (e == px::SWIPE_RIGHT) select_step(-1);
}

// ---- entry points ------------------------------------------------------------------------------------------------
inline void init() {
  auto ps = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); };
  scene = (uint16_t *) ps(W * SH * 2);
  back = (uint16_t *) ps(W * SH * 2);
  mask = (uint8_t *) ps(W * SH);
  mask_back = (uint8_t *) ps(W * SH);
  mapbg = (uint16_t *) ps(W * H * 2);
  cloud_tile = (uint8_t *) ps(256 * 256);
  memset(mask, 0, W * SH), memset(mask_back, 0, W * SH);
  make_tables();
  update_look();
  build_now();
  last_ms = esphome::millis();
}

inline uint32_t stat_us = 0, stat_max = 0, stat_n = 0, stat_at = 0;

inline void frame() {
  if (!scene) return;
  uint32_t t0 = esphome::micros();
  uint32_t now = esphome::millis();
  float dt = clampf((now - last_ms) / 1000.0f, 0.0f, 0.25f);
  last_ms = now;
  frame_no++;
  t_s += dt;
  handle_touch();
  if (rx_ms && now - rx_ms > 3 * 3600000) places.clear(), rx_ms = 0, sel_rec = -1, select_changed();
  Place *p = selected();
  float g = sinf(t_s * 0.61f) * 0.5f + sinf(t_s * 1.37f + 1) * 0.3f + sinf(t_s * 3.1f) * 0.2f;
  gust_now = clampf(g * 1.3f, 0, 1);
  if (view == 1) {
    draw_board();
  } else if (view == 2) {
    draw_year();
  } else {
    if (frame_no % 25 == 0 && part == 0) update_look();
    cloud_x += dt * (0.6f + look.wind * 0.12f) * (look.fx >= 0 ? -1 : 1);
    scene_step();
    memcpy(px::buf, scene, W * SH * 2);
    if (look.kind == 'W') draw_sea(dt);
    draw_actors(dt);
    weather(dt);
    draw_band();
    draw_strip(p);
  }
  px::present();
  uint32_t us = esphome::micros() - t0;
  stat_us += us, stat_n++;
  if (us > stat_max) stat_max = us;
  if (now - stat_at > 60000) {
    if (stat_n) ESP_LOGI("extremes", "frame avg %u us, max %u us (%u frames)", (unsigned) (stat_us / stat_n), (unsigned) stat_max, (unsigned) stat_n);
    stat_us = stat_max = stat_n = 0;
    stat_at = now;
  }
}

}  // namespace extremes

#pragma GCC pop_options
