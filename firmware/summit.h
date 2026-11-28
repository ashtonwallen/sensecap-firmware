// Summit: Mount Washington's summit right now, and four other summits to flip through.
// Still camera on the summit cone. Mount Washington has the observatory tower and summit building, the old
// Tip-Top House under its chains, the summit sign, the radio masts and the cog railway (a train climbs in on fair
// days in season; hikers in summer). The weather is the subject: in cloud the buildings fade by distance and fog
// streams past on the real wind; in freezing fog rime feathers grow into the wind on every edge, and shed when it
// clears or thaws; snow blows flat at the wind's speed and side; an observer leans into it on the tower to knock
// ice off the instruments. Clear of cloud, ridges run to the horizon (the ocean shows past 100 miles), or a sea of
// cloud lies below with peaks through it. Alpenglow, stars, the Moon and the lights at night.
// Katahdin has its cairn, sign and the Knife Edge; Mansfield the ridge to the Nose and its masts; Whiteface the
// round summit house and the castle; Mauna Kea the domes above the cloud.
// Strip: temperature, wind and gust, wind chill, visibility, IN THE CLOUDS / UNDERCAST / CLEAR, today's peak gust
// and (Mount Washington) how it compares with the 231 mph record of April 1934.
// Touch: tap or swipe sideways for the next / previous summit; swipe up for 48 hour charts (temperature, wind,
// gusts); swipe up again for the map with every summit's wind (tap one to pick it); swipe down goes back one view.
// Drawn at 240x240, shown at 2x through pixels.h (no LVGL). Data from companion/sensecap/summit.py through the
// set_summit action, one message for the sky line and one per summit:
//   sky  unix_time moon_phase
//   pk   id name kind lat lon elev_ft source age_min temp_c wind_ms gust_ms wdir vis_m wcode cloud_above
//        cloud_below snow_cm snowfall_cm_h peak_gust_ms rime sun_el sun_az moon_el moon_az now_min state month
//        cog hikers weather_text
//   ht / hw / hg   id v,v,...   48 hourly values (tenths), index 24 is now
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

namespace summit {

static_assert(px::W == 240 && px::H == 240, "summit.h must be included before pixels.h");

#include "summit_map.h"

// ---- constants -----------------------------------------------------------------------------------------
static const int W = 240, H = 240, SH = 190, HZ = 96;
static const float FOC = 150.0f;
static const float PI = 3.14159265f, TWO_PI = 6.2831853f, DEG = 0.017453293f, MPH = 2.23694f;
static const int NH = 48;
static const int16_t NONE16 = -32768;
static const int SLICES = 10;

struct Peak {
  std::string id, name, text;
  char kind = 'W', src = 'M', state = 'K';
  float lat = 0, lon = 0, elev = 0, age = NAN, temp = NAN, wind = NAN, gust = NAN, wdir = NAN, vis = NAN, wcode = NAN,
        above = NAN, below = NAN, snow = NAN, snowfall = NAN, peak = NAN, rime = 0, sun_el = NAN, sun_az = NAN,
        moon_el = NAN, moon_az = NAN, now_min = NAN;
  int month = 6;
  bool cog = false, hikers = false;
  int16_t ht[NH], hw[NH], hg[NH];
  uint32_t rx = 0;
  Peak() {
    for (int i = 0; i < NH; i++) ht[i] = hw[i] = hg[i] = NONE16;
  }
};
inline std::vector<Peak> peaks;
inline std::string sel_id = "washington";
inline float moon_phase = 0.5f;
inline uint32_t rx_ms = 0;
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0;
inline int view = 0;  // 0 summit, 1 charts, 2 map

struct Look {
  char kind = 'W', state = 'K';
  float light = 1, lr = 1, lg = 1, lb = 1;
  float cover = 0.2f, under = 0, vis_m = 60000, pint = 0, rime = 0, snow = 0, temp = 5;
  int precip = 0;                 // 0 none, 1 rain, 2 snow
  bool night = false, blowing = false, shedding = false, cog = false, hikers = false;
  float sun_el = 30, sun_az = 200, moon_el = -20, moon_az = 0, head = 250;
  int hr = 180, hg = 200, hb = 220, zr = 60, zg = 110, zb = 190;   // horizon and zenith sky
  int fr = 200, fg = 205, fb = 210;                                   // fog colour
  float wind = 8, gust = 10, wdir = 290, fx = 1, fz = 0;              // flow to screen right, toward the camera
  int month = 6;
};
inline Look look;
inline uint16_t *scene = nullptr, *back = nullptr, *mapbg = nullptr;
inline uint8_t *mask = nullptr, *cloud_tile = nullptr;
inline uint8_t cloud_cdf[256];
inline int16_t gnd[W], crest[5][W];
inline int part = 0;
inline bool map_dirty = true, restart = true;
inline float cloud_x = 0, t_s = 0, fog_x = 0;
inline uint32_t last_ms = 0, frame_no = 0;

// ---- helpers ---------------------------------------------------------------------------------------------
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
inline uint16_t avg(uint16_t a, uint16_t b) { return (uint16_t) (((a & 0xF7DE) >> 1) + ((b & 0xF7DE) >> 1)); }
inline uint16_t mix25(uint16_t a, uint16_t b) { return avg(a, avg(a, b)); }
inline float fogw(float d) { return clampf(1 - expf(-2.6f * d / look.vis_m), 0, 0.985f); }
// A scene colour at a distance in metres: lit by the hour, faded into the cloud.
inline uint16_t col(uint32_t hex, float d = 10, float k = 1) {
  float r = ((hex >> 16) & 255) * look.lr * k, g = ((hex >> 8) & 255) * look.lg * k, b = (hex & 255) * look.lb * k;
  float f = fogw(d);
  return rgbi((int) lerp(r, look.fr, f), (int) lerp(g, look.fg, f), (int) lerp(b, look.fb, f));
}
inline uint16_t lamp(uint32_t hex, float d = 10) {
  float f = fogw(d) * 0.6f;
  return rgbi((int) lerp((hex >> 16) & 255, look.fr, f), (int) lerp((hex >> 8) & 255, look.fg, f), (int) lerp(hex & 255, look.fb, f));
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
inline Peak *selected() {
  for (auto &p : peaks)
    if (p.id == sel_id) return &p;
  return peaks.empty() ? nullptr : &peaks[0];
}

// structures: drawn into the scene and noted in the mask (so rime can find their edges)
inline void sput(int x, int y, uint32_t hex, float d, float k = 1) {
  if (x < 0 || y < 0 || x >= W || y >= SH) return;
  px::buf[y * W + x] = col(hex, d, k);
  mask[y * W + x] = (uint8_t) clampf(d / 2, 1, 255);
}
inline void srect(int x, int y, int w, int h, uint32_t hex, float d, float k = 1) {
  for (int j = y; j < y + h; j++)
    for (int i = x; i < x + w; i++) sput(i, j, hex, d, k);
}
inline void sline(int x0, int y0, int x1, int y1, uint32_t hex, float d, float k = 1) {
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
  while (true) {
    sput(x0, y0, hex, d, k);
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) err += dy, x0 += sx;
    if (e2 <= dx) err += dx, y0 += sy;
  }
}
inline void slit(int x, int y, uint32_t hex, float d) {  // a light: not dimmed by the hour
  if (x < 0 || y < 0 || x >= W || y >= SH) return;
  px::buf[y * W + x] = lamp(hex, d);
}
static const uint8_t TINY[36][5] = {
    {2, 5, 7, 5, 5}, {6, 5, 6, 5, 6}, {3, 4, 4, 4, 3}, {6, 5, 5, 5, 6}, {7, 4, 6, 4, 7}, {7, 4, 6, 4, 4}, {3, 4, 5, 5, 3},
    {5, 5, 7, 5, 5}, {7, 2, 2, 2, 7}, {1, 1, 1, 5, 2}, {5, 5, 6, 5, 5}, {4, 4, 4, 4, 7}, {5, 7, 5, 5, 5}, {6, 5, 5, 5, 5},
    {2, 5, 5, 5, 2}, {6, 5, 6, 4, 4}, {2, 5, 5, 7, 3}, {6, 5, 6, 5, 5}, {3, 4, 2, 1, 6}, {7, 2, 2, 2, 2}, {5, 5, 5, 5, 7},
    {5, 5, 5, 5, 2}, {5, 5, 5, 7, 5}, {5, 5, 2, 5, 5}, {5, 5, 2, 2, 2}, {7, 1, 2, 4, 7}, {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7},
    {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1}, {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7},
    {7, 5, 7, 1, 7}};
inline void tiny(int x, int y, const char *s, uint16_t c) {
  for (; *s; s++, x += 4) {
    int i = (*s >= 'A' && *s <= 'Z') ? *s - 'A' : (*s >= '0' && *s <= '9') ? 26 + *s - '0' : -1;
    if (i < 0) continue;
    for (int r = 0; r < 5; r++)
      for (int k = 0; k < 3; k++)
        if (TINY[i][r] & (4 >> k)) px::put(x + k, y + r, c);
  }
}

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

// ---- look from the readings ----------------------------------------------------------------------------------
struct Key {
  float el;
  uint8_t hr, hg, hb, zr, zg, zb;
};
static const Key SKYK[] = {
    {-18, 12, 18, 34, 4, 7, 18},       {-12, 22, 28, 52, 8, 12, 28},     {-7, 60, 56, 92, 14, 22, 52},
    {-3, 196, 110, 104, 40, 54, 108},  {0, 244, 152, 106, 62, 92, 156},  {4, 248, 200, 144, 78, 126, 194},
    {10, 196, 216, 228, 62, 126, 208}, {30, 170, 204, 232, 44, 104, 198}, {90, 164, 200, 232, 34, 90, 188},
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
  if (fabsf(rel) > 60) return false;
  x = W / 2 + (int) (tanf(rel * DEG) * FOC);
  y = HZ - (int) (tanf(el_deg * DEG) * FOC);
  return x > -12 && x < W + 12 && y > -12;
}

inline void update_look() {
  Peak *p = selected();
  Look &L = look;
  L.kind = p ? p->kind : 'W';
  L.state = p ? p->state : 'K';
  L.head = L.kind == 'K' ? 110 : L.kind == 'M' ? 200 : L.kind == 'F' ? 240 : L.kind == 'U' ? 265 : 250;
  L.sun_el = p ? nz(p->sun_el, 30) : 30, L.sun_az = p ? nz(p->sun_az, 200) : 200;
  L.moon_el = p ? nz(p->moon_el, -20) : -20, L.moon_az = p ? nz(p->moon_az, 0) : 0;
  if (!p && clock_ok) {
    float hr = clock_h + clock_m / 60.0f;
    L.sun_el = 40 * sinf((hr - 6.5f) / 12 * PI) - (hr < 6.5f || hr > 18.5f ? 10 : 0);
    L.sun_az = 180 + (hr - 12) * 15;
  }
  L.month = p ? p->month : 6;
  L.temp = p ? nz(p->temp, 5) : 5;
  L.cover = p ? clampf(nz(p->above, 20) / 100, 0, 1) : 0.2f;
  L.under = p ? clampf(nz(p->below, 0) / 100, 0, 1) : 0;
  if (L.state == 'U') L.under = std::max(L.under, 0.7f);
  float vis = p ? nz(p->vis, 60000) : 60000;
  if (L.state == 'C') vis = std::min(vis, 320.0f), L.cover = 1;
  L.vis_m = clampf(vis, 75, 200000);
  int code = p ? (int) nz(p->wcode, 0) : 0;
  bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86;
  bool rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82) || code >= 95;
  L.precip = 0, L.pint = 0;
  if (snow || rain) {
    L.precip = (snow || L.temp <= 0.5f) ? 2 : 1;
    L.pint = (code == 51 || code == 61 || code == 71 || code == 80 || code == 85 || code == 56 || code == 66) ? 0.35f
             : (code == 53 || code == 63 || code == 73 || code == 81 || code == 57) ? 0.6f : 0.95f;
  }
  L.wind = p ? nz(p->wind, 8) : 8, L.gust = p ? nz(p->gust, L.wind) : 10, L.wdir = p ? nz(p->wdir, 290) : 290;
  L.fx = -sinf((L.wdir - L.head) * DEG), L.fz = cosf((L.wdir - L.head) * DEG);
  if (fabsf(L.fx) < 0.3f) L.fx = L.fx < 0 ? -0.3f : 0.3f;
  L.rime = p ? clampf(p->rime, 0, 1) : 0;
  float cm = p ? nz(p->snow, 0) : 0;
  L.snow = clampf(cm / 22.0f, 0, 1);
  if (L.temp < -1 && (L.month >= 11 || L.month <= 4) && L.kind != 'U') L.snow = std::max(L.snow, 0.35f);
  if (L.temp < 0 && L.precip == 2) L.snow = std::max(L.snow, 0.3f);
  L.blowing = L.snow > 0.2f && L.temp < 0 && L.wind > 11;
  L.shedding = L.rime > 0.04f && (L.temp > 0.5f || (L.state != 'C' && L.sun_el > 4));
  L.cog = p && p->cog, L.hikers = p && p->hikers;
  float se = L.sun_el;
  float l = se > 8 ? 1.0f : se > 0 ? lerp(0.68f, 1.0f, se / 8) : se > -6 ? lerp(0.40f, 0.68f, (se + 6) / 6)
            : se > -12 ? lerp(0.28f, 0.40f, (se + 12) / 6) : 0.28f;
  if (L.moon_el > 0 && se < -6) l += 0.14f * sinf(moon_phase * PI) * (1 - L.cover * 0.8f);
  l *= 1.0f - (L.state == 'C' ? 0.10f : 0.28f * L.cover * L.cover);
  L.light = clampf(l, 0.24f, 1);
  L.night = se < -5;
  float warm = (se > -6 && se < 9) ? clampf(1 - fabsf(se - 1) / 7, 0, 1) * (1 - L.cover * 0.6f) : 0;
  float cool = smooth(0, -9, se);
  L.lr = L.light * (1 + 0.16f * warm - 0.22f * cool), L.lg = L.light * (1 - 0.06f * warm - 0.06f * cool);
  L.lb = L.light * (1 - 0.20f * warm + 0.30f * cool);
  sky_key(se, L.hr, L.hg, L.hb, L.zr, L.zg, L.zb);
  if (L.kind == 'U' && se > 6) L.zr *= 0.6f, L.zg *= 0.75f, L.zb *= 0.9f;      // thin air: a darker zenith
  float grey = (L.hr + L.hg + L.hb) / 3.0f, ov = L.cover * L.cover * 0.8f;
  L.hr = lerp(L.hr, grey * 0.9f, ov), L.hg = lerp(L.hg, grey * 0.92f, ov), L.hb = lerp(L.hb, grey * 0.97f, ov);
  grey = (L.zr + L.zg + L.zb) / 3.0f;
  L.zr = lerp(L.zr, grey, ov), L.zg = lerp(L.zg, grey, ov), L.zb = lerp(L.zb, grey * 1.05f, ov);
  // cloud we stand in: bright by day, tinted at the ends of the day, slate at night
  float fl = 0.88f * L.light + 0.06f;
  if (L.state == 'C') {
    L.fr = (int) (lerp(226, 250, warm) * fl * (1 - 0.18f * cool)), L.fg = (int) (lerp(230, 214, warm) * fl * (1 - 0.06f * cool));
    L.fb = (int) (lerp(236, 204, warm) * fl * (1 + 0.20f * cool));
  } else {
    L.fr = (int) lerp(L.hr, 215 * fl, 0.5f), L.fg = (int) lerp(L.hg, 220 * fl, 0.5f), L.fb = (int) lerp(L.hb, 226 * fl, 0.5f);
  }
}

// ---- the far view: sky, ridges, the cloud sea, or the inside of the cloud -------------------------------------
inline void set_crests() {
  char k = look.kind;
  for (int l = 0; l < 5; l++) {
    float base = HZ + 3 + l * (k == 'U' ? 5 : 8) + (l == 4 ? 6 : 0);
    float amp = 3 + l * 2.2f;
    for (int x = 0; x < W; x++) {
      float u = x + l * 53 + k * 7;
      float h = amp * (0.55f * sinf(u * (0.021f + l * 0.004f) + l) + 0.3f * sinf(u * 0.057f + l * 2.1f) + 0.25f * sinf(u * 0.13f + l)) +
                (hashf(x / 2, l + 40) - 0.5f) * 1.6f;
      if (k == 'U') h = l == 1 ? 9 * expf(-(x - 150) * (x - 150) / 5200.0f) - 2 : -30;   // one great shield volcano
      crest[l][x] = (int16_t) (base - h);
    }
  }
}
inline void far_rows(int ya, int yb) {
  Look &L = look;
  float se = L.sun_el;
  int sx = -999, sy = -999, mx = -999, my = -999;
  bool sun_vis = sky_xy(se, L.sun_az, sx, sy) && se > -2;
  bool moon_vis = sky_xy(L.moon_el, L.moon_az, mx, my) && L.moon_el > -1;
  float lit_t = smooth(-4, 6, se);
  float warm = clampf((se > -6 && se < 9) ? (1 - fabsf(se - 1) / 7) : 0, 0, 1);
  // cloud colours, lit and shaded
  int cr = lerp(44, 244, lit_t), cg = lerp(46, 244, lit_t), cb = lerp(60, 248, lit_t);
  cr = lerp(cr, 255, warm * 0.8f), cg = lerp(cg, 176, warm * 0.8f), cb = lerp(cb, 150, warm * 0.8f);
  int dr = lerp(22, 128, lit_t), dg = lerp(24, 138, lit_t), db = lerp(36, 160, lit_t);
  dr = lerp(dr, 120, warm * 0.6f), dg = lerp(dg, 96, warm * 0.6f), db = lerp(db, 130, warm * 0.6f);
  int thr = cloud_cdf[(int) clampf((1 - L.cover) * 255, 0, 255)];
  int uthr = cloud_cdf[(int) clampf((1 - L.under) * 235, 0, 255)];
  bool stars = se < -7;
  bool winter = L.snow > 0.25f;
  int yc = HZ + (L.kind == 'U' ? 4 : 9);
  for (int y = ya; y < yb; y++) {
    uint16_t *row = back + y * W;
    if (L.state == 'C') {   // inside the cloud: soft light from above, slow mottling, the sun as a pale patch
      for (int x = 0; x < W; x++) {
        int v = cloud_tile[((y * 2) & 255) * 256 + ((x + (int) cloud_x) & 255)] - 128;
        float k = 1.04f - 0.16f * y / SH + v * 0.0007f;
        float r = L.fr * k, g = L.fg * k, b = L.fb * k;
        if (sun_vis && L.cover < 2) {
          float d2 = (float) ((x - sx) * (x - sx) + (y - sy) * (y - sy));
          float gl = 46 * L.light / (1 + d2 * 0.0016f);
          r += gl, g += gl * 0.96f, b += gl * 0.86f;
        }
        row[x] = rgbi(r, g, b);
      }
      continue;
    }
    if (y <= HZ) {
      float el = (HZ - y + 0.5f) / FOC;
      float t = powf(clampf(el / 0.6f, 0, 1), 0.6f);
      int r0 = lerp(L.hr, L.zr, t), g0 = lerp(L.hg, L.zg, t), b0 = lerp(L.hb, L.zb, t);
      float D = el > 0.004f ? 1500.0f / el : 375000.0f;
      int tz = (int) (D * 0.012f);
      float near = smooth(0.012f, 0.10f, el);
      for (int x = 0; x < W; x++) {
        int tx = (int) (((x - W / 2) / FOC * D + cloud_x * 6) * 0.012f);
        int v = cloud_tile[(tz & 255) * 256 + (tx & 255)];
        int dens = (int) lerp(128 + (128 - thr) * 0.9f, v, near);
        float a = clampf((dens - thr) / 40.0f, 0, 1);
        int r = r0, g = g0, b = b0;
        if (sun_vis) {
          float d2 = (float) ((x - sx) * (x - sx) + (y - sy) * (y - sy));
          float gl = (1 - L.cover * 0.7f) * (se > 6 ? 80 : 130) / (1 + d2 * 0.005f);
          r += gl, g += gl * (se > 6 ? 0.95f : 0.66f), b += gl * (se > 6 ? 0.8f : 0.42f);
        }
        if (stars && a < 0.5f) {
          uint32_t hsh = hash2(x * 7 + 3, y * 13 + 1);
          int dens_s = L.kind == 'U' ? 22 : 9;
          if (L.kind == 'U' && abs((y - 20) - (x - 120) / 3) < 14) dens_s = 46;          // the Milky Way
          if ((int) (hsh & 1023) < dens_s) {
            int sb = 70 + (hsh >> 12 & 127);
            float vv = (1 - a * 2) * smooth(-7, -13, se) * (0.4f + 0.6f * smooth(0.0f, 0.08f, el));
            r += sb * vv, g += sb * vv, b += (sb + 24) * vv;
          }
        }
        if (a > 0) {
          float sh = clampf((dens - thr) / 90.0f, 0, 1);
          r = lerp(r, lerp(cr, dr, sh), a), g = lerp(g, lerp(cg, dg, sh), a), b = lerp(b, lerp(cb, db, sh), a);
        }
        row[x] = rgbi(r, g, b);
      }
      continue;
    }
    // below the horizon: ridge beyond ridge, or the cloud sea
    float D = 2600.0f / (y - HZ + 1.5f);
    int tz = (int) (D * 0.9f);
    for (int x = 0; x < W; x++) {
      int layer = -1;
      for (int l = 4; l >= 0; l--)
        if (y >= crest[l][x]) {
          layer = l;
          break;
        }
      float r, g, b;
      if (layer < 0) {    // lowlands and, on the clearest days, the sea
        float hz = clampf((y - HZ) / 6.0f, 0, 1);
        r = lerp(L.hr, 120 * L.lr, hz * 0.5f), g = lerp(L.hg, 140 * L.lg, hz * 0.5f), b = lerp(L.hb, 170 * L.lb, hz * 0.5f);
        if (L.vis_m > 150000 && y <= HZ + 2 && x > 96 && L.kind != 'U' && L.kind != 'F') {
          float gl = (hash2(x / 3, y) & 3) ? 1.0f : 0.8f;
          r = lerp(r, 236 * L.lr * gl, 0.75f), g = lerp(g, 240 * L.lg * gl, 0.75f), b = lerp(b, 246 * L.lb * gl, 0.75f);
        }
      } else {
        float depth = y - crest[layer][x];
        float far = 1 - layer / 4.0f;                           // 1 at the horizon
        float fr0 = winter ? 150 : 46, fg0 = winter ? 160 : 78, fb0 = winter ? 176 : 70;
        if (L.kind == 'U') fr0 = 96, fg0 = 62, fb0 = 60;
        bool snowcap = winter && depth < 3 + layer && (hash2(x / 2, y) & 3);
        if (snowcap) fr0 = 236, fg0 = 240, fb0 = 246;
        float shade = 0.82f + 0.3f * hashf(x / 3 + layer * 9, (int) (y + x * 0.4f) / 3) - clampf(depth * 0.012f, 0, 0.25f);
        r = fr0 * L.lr * shade, g = fg0 * L.lg * shade, b = fb0 * L.lb * shade;
        float haze = clampf(0.25f + far * 0.62f + 14000.0f / L.vis_m * (0.15f + far * 0.5f), 0, 0.96f);
        r = lerp(r, L.hr * 0.9f, haze), g = lerp(g, L.hg * 0.93f, haze), b = lerp(b, std::min(255.0f, L.hb * 1.02f), haze);
      }
      if (L.under > 0.05f && y > yc && (layer < 3 || y > crest[layer][x] + 5)) {
        int tx = (int) ((x - W / 2) * D * 0.035f + cloud_x * 2);
        int v = cloud_tile[(tz & 255) * 256 + (tx & 255)], v2 = cloud_tile[((tz + 3) & 255) * 256 + ((tx + 2) & 255)];
        float a = clampf((v - uthr) / 26.0f + 0.25f * L.under, 0, 1) * clampf((y - yc) / 3.0f, 0, 1);
        if (a > 0) {
          float sh = clampf(0.5f + (v - v2) * 0.035f, 0, 1);    // lumps: lit on top, shaded behind
          float hz = clampf(1 - (y - yc) / 34.0f, 0, 1);
          float tr = lerp(dr, cr, sh), tg = lerp(dg, cg, sh), tb = lerp(db, cb, sh);
          tr = lerp(tr, L.hr, hz * 0.55f), tg = lerp(tg, L.hg, hz * 0.55f), tb = lerp(tb, L.hb, hz * 0.55f);
          r = lerp(r, tr, a), g = lerp(g, tg, a), b = lerp(b, tb, a);
        }
      }
      row[x] = rgbi(r, g, b);
    }
  }
  if (yb < SH || L.state == 'C') return;
  auto over = [&](int x, int y, int r, int g, int b, float k) {
    if (x < 0 || x >= W || y < 0 || y > HZ) return;
    int r0, g0, b0;
    px::unpack(back[y * W + x], r0, g0, b0);
    k *= 1 - 0.9f * smooth(0.6f, 1.0f, L.cover);
    back[y * W + x] = rgbi(lerp(r0, r, k), lerp(g0, g, k), lerp(b0, b, k));
  };
  if (sun_vis) {
    int r = 255, g = se > 8 ? 250 : 196 + se * 6, b = se > 8 ? 232 : 110 + se * 10;
    for (int j = -5; j <= 5; j++)
      for (int i = -5; i <= 5; i++)
        if (i * i + j * j <= 27) over(sx + i, sy + j, r, g, b, 1);
  }
  if (moon_vis) {
    float k = cosf(moon_phase * TWO_PI);
    bool waxing = moon_phase < 0.5f;
    float day = smooth(-4, 6, se);
    for (int j = -5; j <= 5; j++)
      for (int i = -5; i <= 5; i++) {
        if (i * i + j * j > 27) continue;
        float xn = i / 5.2f, yn = j / 5.2f, lim = sqrtf(std::max(0.0f, 1 - yn * yn));
        bool lit = (waxing ? xn : -xn) >= k * lim;
        if (lit) over(mx + i, my + j, 240, 240, 226, 1 - day * 0.5f);
        else over(mx + i, my + j, 58, 64, 84, 0.3f * (1 - day));
      }
  }
}

// ---- the summit itself -------------------------------------------------------------------------------------------
inline void set_ground() {
  static const int16_t GW[][2] = {{0, 152}, {40, 146}, {90, 141}, {128, 143}, {150, 138}, {166, 127}, {180, 122}, {194, 126}, {208, 136}, {239, 139}};
  static const int16_t GK[][2] = {{0, 132}, {36, 121}, {64, 114}, {96, 119}, {128, 136}, {180, 148}, {239, 154}};
  static const int16_t GM[][2] = {{0, 152}, {50, 143}, {104, 137}, {160, 143}, {239, 156}};
  static const int16_t GF[][2] = {{0, 148}, {50, 139}, {100, 129}, {140, 124}, {172, 128}, {210, 142}, {239, 150}};
  static const int16_t GU[][2] = {{0, 153}, {60, 147}, {120, 143}, {180, 149}, {239, 144}};
  const int16_t (*g)[2] = GW;
  int n = 10;
  switch (look.kind) {
    case 'K': g = GK, n = 7; break;
    case 'M': g = GM, n = 5; break;
    case 'F': g = GF, n = 7; break;
    case 'U': g = GU, n = 5; break;
  }
  int k = 0;
  for (int x = 0; x < W; x++) {
    while (k < n - 2 && x > g[k + 1][0]) k++;
    float t = clampf((x - g[k][0]) / (float) (g[k + 1][0] - g[k][0]), 0, 1);
    t = t * t * (3 - 2 * t);
    float rough = look.kind == 'U' ? 0.6f : look.kind == 'M' ? 1.2f : 2.6f;
    gnd[x] = (int16_t) (lerp(g[k][1], g[k + 1][1], t) + (hashf(x / 3, 17 + look.kind) - 0.5f) * rough);
  }
}
// A mid-distance ridge: crest(x) down to the ground, lit on one side.
template <typename F> inline void ridge(int x0, int x1, F crest_fn, uint32_t lit, uint32_t dark, float d, bool snow, bool soft = false) {
  for (int x = x0; x <= x1 && x < W; x++) {
    int c = (int) crest_fn(x);
    float slope = crest_fn(x + 4) - crest_fn(x - 4);
    for (int y = c; y < SH; y++) {
      int depth = y - c;
      bool face = soft ? (hash2(x / 2, y) % 7) != 0 : (slope + (hashf((x + depth) / 5, (y - x / 2) / 6) - 0.5f) * 9 + depth * 0.05f < 0);
      uint32_t hex = face ? lit : dark;
      float k = 1 - clampf(depth * 0.006f, 0, 0.3f);
      if (snow && (depth < 2 || (hash2(x / 2, y / 2) % 3 == 0 && face))) hex = face ? 0xEEF2F6 : 0xB8C6D8;
      if (x >= 0) px::buf[y * W + x] = col(hex, d, k);
    }
  }
}
inline void draw_ground() {
  Look &L = look;
  char kind = L.kind;
  uint32_t rock = kind == 'K' ? 0xA08C7E : kind == 'F' ? 0x9C9EA0 : kind == 'M' ? 0x747A70 : kind == 'U' ? 0x7C402E : 0x827C70;
  float snow_k = std::max(L.snow, L.temp < 0.5f ? L.rime * 0.8f : 0.0f);   // heavy rime whitens the rocks like snow
  for (int x = 0; x < W; x++) {
    for (int y = gnd[x]; y < SH; y++) {
      int depth = y - gnd[x];
      float d = 6 + 60.0f * (SH - y) / (float) (SH - 112);
      int s = 4 + std::max(0, y - 116) / 9;
      int cy = y / s, sw = s + 1 + (int) (hash2(cy, 71) % 3), off = (int) (hash2(cy, 5) % 9);
      int cx = (x + off) / sw, lx = (x + off) % sw, ly = y % s;
      if (hash2(cx >> 1, cy + 900) & 1) lx = (cx & 1) ? sw - 2 : (lx == 0 ? 0 : 1), cx >>= 1;   // some blocks run long
      uint32_t h = hash2(cx, cy);
      uint32_t hex = rock;
      float k = 0.86f + 0.24f * ((h >> 8) & 255) / 255.0f;
      bool snowy = 0.45f * ((h >> 16) & 255) / 255.0f + 0.55f * hashf(x / 14, y / 7 + 300) < snow_k * 1.2f - 0.08f;
      if (kind == 'U') {
        k = 0.9f + 0.16f * hashf(x / 2, y) - 0.08f * ((y / 5) & 1);
        if ((hash2(x, y) % 23) == 0) hex = 0x4A2A22;
        snowy = hashf(x / 9, y / 4) < L.snow;
      } else if (kind == 'M' && (h & 3) != 0) {      // alpine tundra between the ledges
        hex = (L.month >= 6 && L.month <= 9) ? 0x6C8244 : 0x8C8250;
        k = 0.85f + 0.25f * hashf(x, y);
      } else {
        if ((h & 7) == 0 && kind != 'F') hex = 0x86906A;                 // lichen
        if (ly == 0 || lx == 0) k *= 1.10f;
        if (ly == s - 1 || lx == sw - 1) k *= 0.74f;
      }
      if (snowy) {
        hex = 0xF0F4F8, k = 0.93f + 0.07f * hashf(cx / 2, cy / 2);
        if (ly == s - 1 && (h & 3) == 0 && kind != 'U') hex = 0xC4D2E2, k = 1;
        else if (L.wind > 8 && ((y * 3 + x) % 23) == 0 && (h & 1)) hex = 0xD8E2EE, k = 1;   // wind-carved
      } else if (snow_k > 0.05f && ly == 0 && kind != 'U') {
        hex = 0xE8EEF4, k = 1;
      }
      if (depth == 0) k *= 1.12f;
      px::buf[y * W + x] = col(hex, d, k);
    }
  }
}
inline void cairn(int cx, int base, int h, float d) {
  for (int j = 0; j < h; j++) {
    int half = 1 + (h - j) * 6 / h;
    for (int i = -half; i <= half; i++) {
      uint32_t hh = hash2((cx + i) / 3, (base - j) / 2);
      sput(cx + i, base - j, (hh & 3) ? 0x8E867A : 0x6E685E, d, ((base - j) % 2 ? 1.1f : 0.8f) * (i < 0 ? 1.08f : 0.9f));
    }
  }
}
struct Lettering {
  int x, y;
  const char *s;
  uint32_t hex;
  float d;
};
inline Lettering letters[4];
inline int n_letters = 0;
inline void letter(int x, int y, const char *s, uint32_t hex, float d) {
  if (n_letters < 4) letters[n_letters++] = {x, y, s, hex, d};
}
inline void sign_board(int x, int y, int w, int h, const char *l1, const char *l2, float d) {
  srect(x + 3, y + h, 2, 9, 0x5A4630, d), srect(x + w - 5, y + h, 2, 9, 0x5A4630, d);
  srect(x, y, w, h, 0x5E4428, d);
  srect(x, y, w, 1, 0x7A5C38, d);
  letter(x + (w - (int) strlen(l1) * 4 + 1) / 2, y + 2, l1, 0xF4D66A, d);
  if (l2) letter(x + (w - (int) strlen(l2) * 4 + 1) / 2, y + 9, l2, 0xF4D66A, d);
}
inline void mast(int x, int base, int top, float d) {
  for (int y = top; y < base; y++) {
    sput(x - 1, y, 0x8A3A30, d, (y / 6) & 1 ? 1 : 1.5f), sput(x + 1, y, 0x8A3A30, d, (y / 6) & 1 ? 1 : 1.5f);
    if ((y & 3) == 0) sput(x, y, 0x70747A, d);
  }
  sline(x, top + 8, x - 9, base, 0x5A5E64, d), sline(x, top + 8, x + 9, base, 0x5A5E64, d);
}
inline void dome(int cx, int base, int r, int wall, uint32_t hex, float d, bool open) {
  srect(cx - r, base - wall, 2 * r + 1, wall, hex, d, 0.82f);
  for (int j = -r; j <= 0; j++)
    for (int i = -r; i <= r; i++)
      if (i * i + j * j <= r * r) sput(cx + i, base - wall + j, hex, d, i < -r / 3 ? 1.06f : (i > r / 2 ? 0.74f : 0.92f));
  if (open)
    for (int j = -r + 1; j <= -1; j++) sput(cx + 1, base - wall + j, 0x1A1E26, d), sput(cx + 2, base - wall + j, 0x1A1E26, d);
}

inline void structures() {
  Look &L = look;
  bool night = L.night;
  if (L.kind == 'W') {
    // radio masts behind everything
    mast(134, gnd[134], 38, 95), mast(149, gnd[149], 52, 110);
    // the summit building: long, low, a band of windows
    int by = gnd[60] - 17;
    srect(8, by, 112, 20, 0x8C8A84, 34);
    srect(8, by, 112, 2, 0x5C5E62, 34);
    for (int x = 12; x < 116; x += 6) {
      if (night && (hash2(x, 5) % 3) != 0) slit(x, by + 6, 0xFFD27A, 34), slit(x + 1, by + 6, 0xFFD27A, 34), slit(x, by + 7, 0xFFD27A, 34), slit(x + 1, by + 7, 0xFFD27A, 34);
      else srect(x, by + 6, 3, 3, 0x2C3844, 34);
    }
    srect(8, by + 13, 112, 7, 0x6E6A62, 34, 0.9f);
    // the observatory tower: parapet, instrument mast, vane
    int tx = 88, top = 72;
    for (int y = top; y < by + 14; y++)
      for (int i = 0; i < 13; i++) sput(tx + i, y, 0xA6A49C, 30, i < 3 ? 1.1f : (i > 9 ? 0.72f : 0.94f));
    srect(tx - 3, top - 4, 19, 4, 0x7C7A74, 30);
    for (int i = 0; i < 19; i += 3) sput(tx - 3 + i, top - 6, 0x50545A, 30), sput(tx - 3 + i, top - 5, 0x50545A, 30);
    srect(tx - 3, top - 7, 19, 1, 0x50545A, 30);
    for (int y = top + 8; y < by; y += 12) {
      if (night) slit(tx + 5, y, 0xFFD27A, 30), slit(tx + 6, y, 0xFFD27A, 30), slit(tx + 5, y + 1, 0xFFD27A, 30), slit(tx + 6, y + 1, 0xFFD27A, 30);
      else srect(tx + 5, y, 2, 3, 0x2C3844, 30);
    }
    for (int y = top - 24; y < top - 4; y++) sput(tx + 10, y, 0x60646A, 30);
    srect(tx + 7, top - 20, 7, 1, 0x60646A, 30);
    sput(tx + 7, top - 21, 0x30343A, 30), sput(tx + 13, top - 21, 0x30343A, 30);
    srect(tx + 8, top - 25, 5, 1, 0x30343A, 30);
    // the Tip-Top House: stone, low, chained to the mountain
    int hx = 196, hy = gnd[214] - 13;
    for (int y = hy; y < hy + 15; y++)
      for (int x = hx; x < W; x++) sput(x, y, (hash2(x / 3, y / 2) & 3) ? 0x77736A : 0x5E5A52, 26, 0.9f + 0.2f * hashf(x / 3, y / 2));
    for (int j = 0; j < 6; j++) srect(hx - 2 + j, hy - 6 + j, W - hx + 2 - j, 1, L.snow > 0.3f ? 0xE4EAF0 : 0x4A4C50, 26);
    for (int x = hx + 6; x < W - 4; x += 11) srect(x, hy + 4, 3, 4, night ? 0x1E222A : 0x2C3844, 26), sput(x + 1, hy + 4, 0xD8D4C8, 26);
    for (int x = hx + 3; x < W; x += 12) sline(x, hy - 7, x - 9, hy + 15, 0x33363C, 26);
    // the summit sign on the highest rocks
    sign_board(150, gnd[180] - 26, 58, 16, "MT WASHINGTON", "SUMMIT 6288 FT", 11);
  } else if (L.kind == 'K') {
    cairn(60, gnd[60] + 2, 15, 14);
    int sx = 84, sy = gnd[100] - 24;
    sline(sx + 2, sy + 11, sx - 3, sy + 24, 0x5A4630, 10), sline(sx + 38, sy + 11, sx + 43, sy + 24, 0x5A4630, 10);
    sline(sx + 6, sy + 11, sx + 9, sy + 24, 0x4A3A28, 10), sline(sx + 34, sy + 11, sx + 31, sy + 24, 0x4A3A28, 10);
    srect(sx, sy, 41, 12, 0x5E4428, 10), srect(sx, sy, 41, 1, 0x7A5C38, 10);
    letter(sx + 5, sy + 1, "KATAHDIN", 0xF2F0E6, 10);
    letter(sx + 7, sy + 7, "5267 FT", 0xD8CCA8, 10);
  } else if (L.kind == 'M') {
    // string fence around the alpine plants, a low cairn, the benchmark
    for (int x = 18; x < 150; x += 22) {
      srect(x, gnd[x] - 6, 1, 7, 0x6A5A40, 12);
      if (x + 22 < 150) sline(x, gnd[x] - 5, x + 22, gnd[x + 22] - 5, 0xD8D0B8, 12);
    }
    cairn(176, gnd[176] + 1, 8, 12);
    srect(120, gnd[120] - 1, 3, 1, 0xB89A4A, 9);
  } else if (L.kind == 'F') {
    // the round stone summit house, its weather mast, the stair rail down the ridge
    int bx = 104, by = gnd[130] - 12;
    for (int y = by; y < by + 16; y++)
      for (int x = bx; x < bx + 52; x++) sput(x, y, (hash2(x / 3, y / 2) & 3) ? 0x8A8880 : 0x6C6A64, 26, 0.9f + 0.2f * hashf(x / 3, y / 2));
    srect(bx - 1, by - 2, 54, 2, L.snow > 0.3f ? 0xE4EAF0 : 0x4E5258, 26);
    for (int x = bx + 5; x < bx + 50; x += 8) {
      if (night && (x & 8)) slit(x, by + 5, 0xFFD27A, 26), slit(x + 1, by + 5, 0xFFD27A, 26);
      else srect(x, by + 5, 2, 4, 0x2C3844, 26);
    }
    int tx = 124;
    for (int y = by - 26; y < by; y++)
      for (int i = 0; i < 16; i++) sput(tx + i, y, (hash2((tx + i) / 3, y / 2) & 3) ? 0x94928A : 0x74726A, 26, i < 4 ? 1.1f : (i > 11 ? 0.7f : 0.92f));
    srect(tx - 2, by - 29, 20, 3, 0x5A5E64, 26);
    for (int i = 0; i < 20; i += 2) sput(tx - 2 + i, by - 31, 0x44484E, 26);
    srect(tx - 2, by - 32, 20, 1, 0x44484E, 26);
    for (int y = by - 20; y < by - 4; y += 8) srect(tx + 7, y, 2, 3, night ? 0xFFD27A : 0x2C3844, 26);
    for (int y = by - 50; y < by - 32; y++) sput(tx + 8, y, 0x60646A, 26);
    srect(tx + 5, by - 46, 7, 1, 0x60646A, 26), sput(tx + 5, by - 47, 0x30343A, 26), sput(tx + 11, by - 47, 0x30343A, 26);
    for (int x = 160; x < 236; x += 9) {
      srect(x, gnd[x] - 6, 1, 6, 0x50545A, 16);
      if (x + 9 < 236) sline(x, gnd[x] - 5, x + 9, gnd[x + 9] - 5, 0x70747A, 16);
    }
  } else {
    // road posts on the cinder
    for (int x = 10; x < W; x += 34) srect(x, gnd[x] - 4, 1, 5, 0xD8D8D0, 18), sput(x, gnd[x] - 4, 0xC84030, 18);
  }
}
// Things between the far view and the summit ground.
inline void middle() {
  Look &L = look;
  bool snow = L.snow > 0.25f;
  if (L.kind == 'K') {
    // the Knife Edge running out to Pamola
    ridge(96, 239, [](int x) {
      float t = (x - 96) / 143.0f;
      float y = 126 - 22 * sinf(t * PI * 0.5f) + 10 * t * t;
      y -= 4.0f * fabsf(sinf(x * 0.21f)) * (0.3f + 0.7f * hashf(x / 9, 2)) + (x > 196 ? 9 * expf(-(x - 214) * (x - 214) / 150.0f) : 0);
      return y;
    }, 0xA89684, 0x5E5650, 520, snow);
  } else if (L.kind == 'M') {
    // down the ridge: the Nose with its masts, the Forehead beyond
    ridge(0, 239, [](int x) {
      float y = 131 - 13 * expf(-(x - 150) * (x - 150) / 900.0f) - 8 * expf(-(x - 212) * (x - 212) / 500.0f) -
                5 * expf(-(x - 70) * (x - 70) / 1600.0f) + (hashf(x / 2, 9) - 0.5f) * 1.5f;
      if (x > 138 && x < 162) y = std::min(y, 119.0f);
      return y;
    }, snow ? 0x8A9488 : 0x56684A, 0x38463A, 1300, snow);
    for (int k = 0; k < 3; k++) {
      int x = 143 + k * 7;
      for (int y = 98 + k * 3; y < 119; y++) px::put(x, y, col(0xB04A3E, 1300, (y / 4) & 1 ? 1 : 1.4f));
    }
    for (int j = 0; j < 3; j++) px::hline(154, 116 + j, 6, col(0x8A8A84, 1300));
  } else if (L.kind == 'F') {
    // the castle at the end of the road, on its spur below
    ridge(150, 239, [](int x) { return 150 - 14 * expf(-(x - 206) * (x - 206) / 1400.0f) + (hashf(x / 2, 4) - 0.5f) * 2; }, snow ? 0xA0A8B0 : 0x5E6A56, 0x3C4640, 380, snow);
    for (int y = 124; y < 138; y++)
      for (int x = 192; x < 222; x++) px::put(x, y, col((hash2(x / 2, y / 2) & 3) ? 0x8E8A80 : 0x6E6A62, 380, x < 198 ? 1.1f : 0.9f));
    for (int x = 192; x < 222; x += 4) px::rect(x, 122, 2, 2, col(0x8E8A80, 380));
    px::rect(214, 114, 8, 10, col(0x86827A, 380)), px::rect(214, 112, 2, 2, col(0x86827A, 380)), px::rect(220, 112, 2, 2, col(0x86827A, 380));
    for (int x = 197; x < 212; x += 5) px::rect(x, 129, 2, 4, L.night ? lamp(0xFFD27A, 380) : col(0x2C3844, 380));
    if (L.vis_m > 20000 && L.under < 0.4f)      // the lakes below
      for (int x = 20; x < 110; x++)
        for (int y = HZ + 22; y < HZ + 27; y++)
          if (fabsf((x - 64) / 44.0f) + fabsf((y - HZ - 24) / 2.6f) < 1 && y < gnd[x]) px::put(x, y, rgbi(look.hr * 0.9f, look.hg * 0.95f, look.hb));
  } else if (L.kind == 'U') {
    // two cinder ridges with the observatories along them
    auto ra = [](int x) { return 133 - 12 * expf(-(x - 62) * (x - 62) / 2600.0f) + (hashf(x / 3, 5) - 0.5f); };
    auto rb = [](int x) { return 128 - 11 * expf(-(x - 178) * (x - 178) / 3000.0f) + (hashf(x / 3, 6) - 0.5f); };
    ridge(96, 239, rb, snow ? 0xD8DEE6 : 0x8A4A34, snow ? 0x8E98AA : 0x5A2E24, 900, false, true);
    bool open = L.night;
    dome(150, (int) rb(150), 7, 9, 0xECEEF0, 900, open);
    srect(170, (int) rb(178) - 13, 13, 14, 0xB4BAC2, 900), srect(170, (int) rb(178) - 15, 13, 2, 0x8A9098, 900);
    if (open) srect(175, (int) rb(178) - 12, 3, 8, 0x1A1E26, 900);
    dome(203, (int) rb(203), 5, 5, 0xECEEF0, 900, open), dome(222, (int) rb(222) + 1, 4, 4, 0xDCE0E4, 900, false);
    ridge(0, 150, ra, snow ? 0xE4E8EE : 0x94503A, snow ? 0x98A2B4 : 0x62342A, 520, false, true);
    dome(38, (int) ra(38) + 1, 10, 8, 0xF2F3F4, 520, open), dome(64, (int) ra(64) + 1, 10, 8, 0xF2F3F4, 520, open);
    srect(47, (int) ra(50) - 5, 9, 6, 0xD8DCE0, 520);
    dome(104, (int) ra(104) + 1, 8, 7, 0xB8C0CA, 520, open);
  }
}
// Rime: feathers grow into the wind from every windward edge; faces frost over.
inline void rime_pass() {
  Look &L = look;
  if (L.rime < 0.03f) return;
  int ux = L.fx >= 0 ? -1 : 1;
  for (int y = 20; y < SH; y++)
    for (int x = 1; x < W - 1; x++) {
      int m = mask[y * W + x];
      if (!m) continue;
      float d = m * 2.0f;
      uint32_t h = hash2(x, y);
      if (!mask[y * W + x + ux]) {
        int len = (int) (L.rime * (2.2f + (h % 6)) + 0.5f);
        for (int i = 1; i <= len; i++) {
          int yy = y + (i > 2 ? (int) ((h >> 8) % 3) - 1 : 0), xx = x + ux * i;
          if (xx < 0 || xx >= W || yy < 0 || yy >= SH || mask[yy * W + xx]) break;
          px::buf[yy * W + xx] = col(i == len && len > 2 ? 0xC8D8EA : 0xF4F8FC, d);
        }
      }
      if ((h >> 4) % 100 < L.rime * (m <= 6 ? 22 : 48)) px::buf[y * W + x] = avg(px::buf[y * W + x], col(0xF4F8FC, d));
      if (L.rime > 0.35f && y > 0 && !mask[(y - 1) * W + x]) px::buf[y * W + x] = col(0xF4F8FC, d);
    }
}
inline void foreground() {
  // a few big rocks in front, so the summit has a near edge
  Look &L = look;
  if (L.kind == 'U') return;
  static const int ROCKS[4][3] = {{16, 184, 13}, {74, 187, 9}, {150, 186, 11}, {222, 183, 14}};
  uint32_t rock = L.kind == 'K' ? 0x94806E : L.kind == 'F' ? 0x8E9092 : 0x6E6A60;
  for (auto &r : ROCKS) {
    for (int j = -r[2]; j <= 0; j++)
      for (int i = -r[2] - 4; i <= r[2] + 4; i++) {
        float e = (i * i) / (float) ((r[2] + 4) * (r[2] + 4)) + (j * j) / (float) (r[2] * r[2] * 0.42f);
        if (e > 1) continue;
        int x = r[0] + i, y = r[1] + j;
        if (x < 0 || x >= W || y < 0 || y >= SH) continue;
        bool top = e > 0.62f && j < -r[2] / 4;
        uint32_t hex = (top && L.snow > 0.15f) ? 0xF0F4F8 : (top && L.rime > 0.4f) ? 0xE4EAF2 : rock;
        float k = (i < -2 ? 1.12f : 0.82f) * (0.92f + 0.16f * hashf(x / 4, y / 3)) * (e > 0.8f && j > -r[2] / 4 ? 0.7f : 1);
        px::buf[y * W + x] = col(hex, 4, hex == rock ? k : 1);
      }
  }
}
inline void finish_scene(int half) {
  uint16_t *save = px::buf;
  px::buf = back;
  if (half == 0) {
    middle();
    draw_ground();
    px::buf = save;
    return;
  }
  memset(mask, 0, W * SH);
  n_letters = 0;
  structures();
  rime_pass();
  for (int i = 0; i < n_letters; i++) tiny(letters[i].x, letters[i].y, letters[i].s, col(letters[i].hex, letters[i].d));
  foreground();
  px::buf = save;
}
// The scene is rebuilt a slice a frame and swapped in when complete.
inline void scene_step() {
  if (restart) part = 0, restart = false;
  if (part == 0) set_crests(), set_ground();
  if (part < SLICES) far_rows(part * SH / SLICES, (part + 1) * SH / SLICES);
  else {
    finish_scene(part - SLICES);
    if (part == SLICES + 1) std::swap(scene, back);
  }
  part = (part + 1) % (SLICES + 2);
}
inline void build_now() {
  restart = false, part = 0;
  for (int i = 0; i < SLICES + 2; i++) scene_step();
}

// ---- what moves ------------------------------------------------------------------------------------------------------
struct Flake {
  float x, y, sp, h;
};
inline Flake flakes[170];
struct Chunk {
  float x, y, vx, vy, life;
};
inline Chunk chunks[24];
inline float train_t = 30;

inline void person(int x, int y, uint32_t coat, uint32_t legs, float d, int lean = 0, int arm = 0) {   // feet at (x, y)
  uint16_t skin = col(0xE0B090, d), bt = col(0x2A2A2C, d);
  px::put(x, y, bt), px::put(x + 2, y, bt);
  px::vline(x, y - 3, 3, col(legs, d)), px::vline(x + 2, y - 3, 3, col(legs, d));
  px::rect(x + lean / 2, y - 6, 3, 3, col(coat, d));
  px::rect(x + lean, y - 8, 3, 2, col(coat, d));
  px::put(x + 1 + lean, y - 9, skin), px::put(x + 1 + lean, y - 10, col(coat, d, 0.8f));
  if (arm == 1) px::line(x + 1 + lean, y - 7, x + 1 + lean + (lean <= 0 ? -3 : 3), y - 11, col(coat, d));
  if (arm == 2) px::put(x - 1 + lean, y - 9, col(coat, d)), px::put(x + 3 + lean, y - 9, col(coat, d));
}

inline void draw_actors(float dt) {
  Look &L = look;
  if (L.kind == 'W') {
    // the cog railway: track up from the left on its trestle, a train on fair days in season
    auto ty = [](float x) { return 177.0f - x * 0.36f; };
    for (int x = 0; x < 92; x++) {
      int y = (int) ty(x);
      px::put(x, y, col(0x3C3E42, 16)), px::put(x, y + 1, col(0x5A4A38, 16));
      if (x % 3 == 0) px::put(x, y + 2, col(0x4A3C2E, 16));
      if (x % 12 == 4)
        for (int j = y + 2; j < std::min(SH, y + 9); j++) px::put(x, j, col(0x4A3C2E, 16));
    }
    px::rect(84, (int) ty(88) - 1, 14, 2, col(0x6E6A62, 16));
    if (L.cog) {
      train_t += dt;
      float ph = fmodf(train_t, 240.0f);
      float tx = ph < 50 ? -46 + ph * 2.2f : ph < 170 ? 64 : ph < 220 ? 64 - (ph - 170) * 2.2f : -99;
      if (tx > -46) {
        for (int i = 0; i < 24; i++) {         // coach uphill, pushed by the engine
          int x = (int) tx + i, y = (int) ty(tx + i);
          for (int j = 1; j <= 9; j++) px::put(x, y - j, col(j >= 8 ? 0xD8D4C4 : (j >= 4 && j <= 6 && i % 4 != 0) ? 0x2C3844 : 0xB03A2E, 16));
        }
        for (int i = 0; i < 13; i++) {
          int x = (int) tx - 15 + i, y = (int) ty(tx - 15 + i);
          for (int j = 1; j <= (i > 7 ? 9 : 6); j++) px::put(x, y - j, col(i > 7 && j > 5 && j < 9 ? 0x2C3844 : 0x2E5E8A, 16));
        }
        if (ph < 50 || ph > 170)
          for (int i = 0; i < 6; i++) {
            float a = fmodf(t_s * 0.9f + i / 6.0f, 1.0f);
            int x = (int) (tx - 12 + a * L.fx * 14), y = (int) ty(tx - 12) - 8 - (int) (a * 9);
            if (x >= 0 && x < W && y >= 0) px::buf[y * W + x] = avg(px::buf[y * W + x], col(0xE8E8E8, 16));
          }
      }
    }
    // the observer on the tower: out to clear ice when it is building, and for the hourly observation
    bool icing = L.rime > 0.1f && L.temp < 0 && L.state == 'C';
    if (icing || (clock_ok && clock_m >= 44 && clock_m < 54)) {
      int lean = (int) clampf(L.wind / 12.0f, 0, 3) * (L.fx >= 0 ? -1 : 1);
      bool swing = icing && fmodf(t_s, 1.1f) < 0.45f;
      person(90, 67, 0xE8742A, 0x2E3A4A, 30, lean, 0);
      if (icing) px::line(92 + lean, 61, swing ? 97 : 95, swing ? 55 : 51, col(0x30343A, 30));     // the crowbar
      if (swing && px::frand() < 0.5f)
        for (auto &c : chunks)
          if (c.life <= 0) {
            c = {98, 53, L.fx * 20 + px::frange(-4, 4), -px::frange(2, 10), px::frange(0.5f, 1.1f)};
            break;
          }
    }
    if (((uint32_t) (t_s * 1000) % 2400) < 700 && (L.night || L.state == 'C')) {
      px::put(134, 38, lamp(0xFF4030, 95)), px::put(149, 52, lamp(0xFF4030, 110));
      if (L.night) glow(134, 38, 7, (int) (90 * (1 - fogw(95) * 0.5f)), 20, 14), glow(149, 52, 6, (int) (80 * (1 - fogw(110) * 0.5f)), 18, 12);
    }
    if (L.night) glow(94, 82, 11, 50, 38, 16), glow(60, gnd[60] - 10, 16, 40, 30, 12);
  }
  if (L.kind == 'M' && L.night && ((uint32_t) (t_s * 1000) % 2400) < 700)
    for (int k = 0; k < 3; k++) px::put(143 + k * 7, 98 + k * 3, lamp(0xFF4030, 600));
  if (L.kind == 'F' && L.night) glow(132, gnd[130] - 24, 9, 44, 34, 14);
  if (L.hikers) {
    int bx = L.kind == 'W' ? 138 : L.kind == 'K' ? 118 : L.kind == 'F' ? 176 : L.kind == 'U' ? 96 : 190;
    for (int k = 0; k < 3; k++) {
      static const uint32_t COAT[3] = {0xC83A2E, 0x2E7AC8, 0xE8C030};
      float walk = k == 2 ? sinf(t_s * 0.25f) * 9 : 0;
      int x = bx + k * 8 + (int) walk;
      x = std::max(2, std::min(W - 4, x));
      bool cheer = k == 0 && fmodf(t_s, 14.0f) < 3;
      person(x, gnd[x + 1] - 1, COAT[k], 0x3A4250, 12, 0, cheer ? 2 : 0);
    }
  }
}

inline void weather(float dt) {
  Look &L = look;
  float lightk = std::max(L.light, 0.3f);
  // snow in the air: falling, or lifted off the ground by the wind
  int n = 0;
  if (L.precip == 2) n = (int) (60 + L.pint * 110);
  else if (L.blowing) n = (int) clampf((L.wind - 9) * 7, 20, 120);
  if (L.precip == 1) n = (int) (L.pint * 110);
  float speed = L.wind * 6.5f;                         // px/s across the screen
  uint16_t c1 = rgbi(244 * lightk + 10, 247 * lightk + 10, 250 * lightk + 12), c2 = avg(c1, rgbi(L.fr, L.fg, L.fb));
  for (int i = 0; i < 170; i++) {
    Flake &f = flakes[i];
    if (i >= n) {
      f.sp = 0;
      continue;
    }
    bool low = L.precip != 2 && L.precip != 1;          // spindrift hugs the ground
    if (f.sp == 0) f = {px::frange(0, W), px::frange(0, SH), px::frange(0.6f, 1.3f), px::frange(0, 1)};
    float vx = L.fx * speed * f.sp, vy = (L.precip == 1 ? 150 : 9 + f.h * 10) + fabsf(L.fz) * speed * 0.10f;
    if (low) vy = sinf(t_s * 3 + i) * 6;
    f.x += vx * dt, f.y += vy * dt;
    if (f.x < -10 || f.x > W + 10 || f.y > SH + 4 || f.y < -6) {
      f.sp = px::frange(0.6f, 1.3f), f.h = px::frange(0, 1);
      bool side = fabsf(vx) > fabsf(vy) * 0.8f;
      f.x = side ? (vx > 0 ? -8 : W + 8) : px::frange(-10, W + 10);
      f.y = side ? px::frange(0, SH) : -4;
      if (low) {
        int gx = (int) clampf(px::frange(0, W - 1), 0, W - 1);
        f.y = gnd[gx] - f.h * f.h * 34 + px::frange(0, 40) * (px::frand() < 0.4f ? 1 : 0);
      }
    }
    int len = (int) clampf(fabsf(vx) * 0.045f, 0, 9);
    int x = (int) f.x, y = (int) f.y;
    if (y < 0 || y >= SH) continue;
    if (L.precip == 1) {
      px::line(x, y, x - (int) (vx * 0.03f), std::max(0, y - 4), c2);
    } else {
      for (int k = 0; k <= len; k++) {
        int xx = x - (vx > 0 ? k : -k);
        if (xx >= 0 && xx < W) px::buf[y * W + xx] = k < 2 ? c1 : avg(px::buf[y * W + xx], c1);
      }
    }
  }
  // rime letting go in the sun: pieces drop from the tower and masts
  if (L.shedding && L.kind == 'W' && px::frand() < dt * (0.6f + L.rime * 2)) {
    static const int SRC[4][2] = {{94, 70}, {98, 50}, {134, 60}, {149, 70}};
    const int *s = SRC[px::irange(0, 3)];
    for (auto &c : chunks)
      if (c.life <= 0) {
        c = {(float) s[0] + px::frange(-3, 3), (float) s[1] + px::frange(0, 20), L.fx * 6, 0, 1.6f};
        break;
      }
  }
  for (auto &c : chunks) {
    if (c.life <= 0) continue;
    c.life -= dt;
    c.vy += 60 * dt;
    c.x += c.vx * dt, c.y += c.vy * dt;
    if (c.y < SH && c.y >= 0 && c.x >= 0 && c.x < W - 1) px::put((int) c.x, (int) c.y, c1), px::put((int) c.x + 1, (int) c.y, c1);
  }
}
// Cloud streaming past the camera on the wind; drifting snow near the ground.
inline void veil(float dt) {
  Look &L = look;
  bool cloud = L.state == 'C';
  if (!cloud && !L.blowing) return;
  fog_x -= L.fx * L.wind * 3.2f * dt;
  int ox = (int) fog_x, ox2 = (int) (fog_x * 0.55f), oy = (int) (t_s * 2.2f);
  uint16_t fc = rgbi(L.fr, L.fg, L.fb);
  float dens = cloud ? clampf(1.15f - L.vis_m / 420.0f, 0.35f, 1) : clampf((L.wind - 11) / 22.0f, 0.1f, 0.6f);
  int t1 = (int) lerp(330, 232, dens), t2 = (int) lerp(400, 290, dens);
  if (!cloud) {
    float lk = std::max(L.light, 0.3f);
    fc = rgbi(240 * lk, 244 * lk, 250 * lk);
  }
  for (int y = 0; y < SH; y++) {
    uint16_t *row = px::buf + y * W;
    const uint8_t *ta = cloud_tile + ((y * 2 + oy) & 255) * 256, *tb = cloud_tile + ((y + 77) & 255) * 256;
    int lift = 0;
    if (!cloud) {            // only near the ground
      int g = gnd[120];
      if (y < g - 34) continue;
      lift = (g + 10 - y) * 5;
      if (lift < 0) lift = 0;
    }
    for (int x = 0; x < W; x++) {
      int s = ta[(x + ox) & 255] + tb[((x >> 1) + ox2) & 255] - lift;
      if (s > t2) row[x] = avg(row[x], fc);
      else if (s > t1) row[x] = mix25(row[x], fc);
    }
  }
}

// ---- the strip ----------------------------------------------------------------------------------------------------
inline const char *compass(float deg) {
  static const char *N[16] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
  return N[(int) floorf(fmodf(deg + 371.25f, 360.0f) / 22.5f) & 15];
}
inline int fahr(float c) { return (int) lroundf(c * 1.8f + 32); }
inline float chill_f(float temp_c, float wind_ms) {
  float t = temp_c * 1.8f + 32, v = wind_ms * MPH;
  if (t > 50 || v < 3) return t;
  float p = powf(v, 0.16f);
  return 35.74f + 0.6215f * t - 35.75f * p + 0.4275f * t * p;
}
inline uint16_t wind_colour(float mph) {
  if (mph < 25) return px::hex(0x6FE0B8);
  if (mph < 50) return px::hex(0x7CC4FF);
  if (mph < 74) return px::hex(0xFFD15A);
  if (mph < 100) return px::hex(0xFF8A4C);
  return px::hex(0xFF5FCB);
}
inline void fit(int x, int y, const char *s, uint16_t c, int x_max = W - 3) {
  char b[48];
  int n = std::max(0, std::min((int) sizeof b - 1, (x_max - x + 1) / 6));
  snprintf(b, n + 1, "%s", s);
  px::text(x, y, b, c);
}
inline void state_text(Peak *p, char *b, size_t n) {
  if (p->state == 'C') snprintf(b, n, "IN THE CLOUDS");
  else if (p->state == 'U') snprintf(b, n, "UNDERCAST");
  else if (!std::isnan(p->vis)) snprintf(b, n, "CLEAR %d MI", (int) lroundf(std::min(130.0f, p->vis / 1609.34f)));
  else snprintf(b, n, "CLEAR");
}
inline uint16_t state_colour(Peak *p) {
  return p->state == 'C' ? px::hex(0xC8D2DC) : p->state == 'U' ? px::hex(0xFFC9A0) : px::hex(0x8FD8FF);
}
inline void draw_strip(Peak *p) {
  px::rect(0, SH, W, H - SH, px::hex(0x0A141E));
  px::hline(0, SH, W, px::hex(0x22364A));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C);
  char b[64];
  int y = SH + 4, right = W - 3;
  if (clock_ok) {
    snprintf(b, sizeof b, "%d:%02d", clock_h % 12 == 0 ? 12 : clock_h % 12, clock_m);
    right -= px::text_width(b);
    px::text(right, y, b, dim);
    right -= 6;
  }
  if (!p) {
    px::text(3, y, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  if (p->src == 'O' && !std::isnan(p->age)) {
    float age = p->age + (esphome::millis() - p->rx) / 60000.0f;
    if (age < 100) snprintf(b, sizeof b, "%dM", (int) age);
    else snprintf(b, sizeof b, "%dH", (int) (age / 60 + 0.5f));
    right -= px::text_width(b);
    px::text(right, y, b, age > 130 ? px::hex(0xFF8A6A) : faint);
  } else {
    right -= px::text_width("MODEL");
    px::text(right, y, "MODEL", faint);
  }
  px::text(3, y, p->name.c_str(), white);
  snprintf(b, sizeof b, "%d FT", (int) p->elev);
  fit(3 + px::text_width(p->name.c_str()) + 8, y, b, faint, right - 6);
  y += 10;
  // temperature, wind and gust
  int x = 3;
  if (!std::isnan(p->temp)) {
    snprintf(b, sizeof b, "%d*F", fahr(p->temp));
    px::text(x, y, b, white);
    x += px::text_width(b) + 10;
  }
  if (!std::isnan(p->wind)) {
    int w = (int) lroundf(p->wind * MPH), g = (int) lroundf(nz(p->gust, p->wind) * MPH);
    const char *dir = std::isnan(p->wdir) ? "" : compass(p->wdir);
    if (g > w + 1) snprintf(b, sizeof b, "WIND %s %d GUST %d MPH", dir, w, g);
    else snprintf(b, sizeof b, "WIND %s %d MPH", dir, w);
    fit(x, y, b, wind_colour(std::max(w, g)));
  }
  y += 9;
  // wind chill, visibility
  if (!std::isnan(p->temp) && !std::isnan(p->wind) && p->temp < 10 && p->wind * MPH >= 3) {
    snprintf(b, sizeof b, "WIND CHILL %d*F", (int) lroundf(chill_f(p->temp, p->wind)));
    px::text(3, y, b, dim);
  } else if (!std::isnan(p->snow) && p->snow >= 1) {
    snprintf(b, sizeof b, "SNOW DEPTH %d IN", (int) lroundf(p->snow / 2.54f));
    px::text(3, y, b, dim);
  }
  if (!std::isnan(p->vis)) {
    float mi = p->vis / 1609.34f;
    if (mi < 0.1f) snprintf(b, sizeof b, "VIS %d FT", (int) (p->vis * 3.281f / 50 + 0.5f) * 50);
    else if (mi < 3) snprintf(b, sizeof b, "VIS %.1f MI", mi);
    else snprintf(b, sizeof b, "VIS %d MI", (int) lroundf(std::min(130.0f, mi)));
    px::text(W - 3 - px::text_width(b), y, b, dim);
  }
  y += 9;
  // in the clouds, undercast or clear; the weather
  state_text(p, b, sizeof b);
  px::text(3, y, b, state_colour(p));
  int sx = 3 + px::text_width(b) + 10;
  if (!p->text.empty()) {
    int tw = px::text_width(p->text.c_str());
    if (W - 3 - tw >= sx) px::text(W - 3 - tw, y, p->text.c_str(), dim);
    else fit(sx, y, p->text.c_str(), dim);
  }
  y += 9;
  // today's peak gust, and how it stands against the record
  if (!std::isnan(p->peak)) {
    int pk = (int) lroundf(p->peak * MPH);
    snprintf(b, sizeof b, "PEAK GUST TODAY %d MPH", pk);
    px::text(3, y, b, wind_colour(pk));
    if (p->kind == 'W') {
      snprintf(b, sizeof b, "%d%% OF 231", (int) lroundf(pk * 100.0f / 231));
      px::text(W - 3 - px::text_width(b), y, b, faint);
    }
  }
}

// ---- 48 hour charts ------------------------------------------------------------------------------------------------
inline void chart(Peak *p, int y0, int y1, const int16_t *a, const int16_t *b2, float scale, float offset, const char *title,
                  const char *unit, uint16_t ca, uint16_t cb, bool zero_floor) {
  uint16_t dim = px::hex(0x9AAABB), faint = px::hex(0x66788C), grid = px::hex(0x16283C), white = px::hex(0xEEF2F6);
  const int X0 = 26, X1 = 236;
  float lo = 1e9f, hi = -1e9f;
  for (int i = 0; i < NH; i++)
    for (const int16_t *s : {a, b2})
      if (s && s[i] != NONE16) lo = std::min(lo, s[i] * scale + offset), hi = std::max(hi, s[i] * scale + offset);
  if (lo > hi) lo = 0, hi = 10;
  if (zero_floor) lo = 0;
  float step = (hi - lo) > 80 ? 40 : (hi - lo) > 36 ? 20 : (hi - lo) > 16 ? 10 : 5;
  lo = floorf(lo / step) * step, hi = ceilf(hi / step + 0.01f) * step;
  auto X = [&](float i) { return X0 + (int) lroundf(i / (NH - 1) * (X1 - X0)); };
  auto Y = [&](float v) { return y1 - (int) lroundf((v - lo) / (hi - lo) * (y1 - y0)); };
  char t[24];
  px::text(3, y0 - 11, title, white);
  for (float v = lo; v <= hi + 0.1f; v += step) {
    for (int x = X0; x <= X1; x += 3) px::put(x, Y(v), grid);
    snprintf(t, sizeof t, "%d", (int) v);
    px::text(X0 - 3 - px::text_width(t), Y(v) - 3, t, faint);
  }
  for (int k = 0; k < 2; k++) {
    const int16_t *s = k ? a : b2;        // gusts underneath, then the main line
    if (!s) continue;
    uint16_t c = k ? ca : cb;
    int px0 = -1, py0 = 0;
    for (int i = 0; i < NH; i++) {
      if (s[i] == NONE16) {
        px0 = -1;
        continue;
      }
      int x = X(i), y = Y(s[i] * scale + offset);
      if (px0 >= 0) {
        if (i <= 24) px::line(px0, py0, x, y, c), px::line(px0, py0 + (k ? 1 : 0), x, y + (k ? 1 : 0), c);
        else
          for (int q = 0; q <= x - px0; q++)
            if (((px0 + q) & 3) < 2) px::put(px0 + q, py0 + (y - py0) * q / std::max(1, x - px0), c);   // forecast: dashed
      }
      px0 = x, py0 = y;
    }
  }
  int nx = X(24);
  for (int y = y0; y <= y1; y += 2) px::put(nx, y, white);
  const int16_t *s = a;
  if (s[24] != NONE16) {
    snprintf(t, sizeof t, "%d%s", (int) lroundf(s[24] * scale + offset), unit);
    px::text(W - 3 - px::text_width(t), y0 - 11, t, ca);
  }
  (void) p, (void) dim;
}
inline void draw_charts() {
  Peak *p = selected();
  px::fill(px::hex(0x08131F));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C);
  if (!p) {
    px::text(3, 4, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  px::text(3, 4, p->name.c_str(), white);
  px::text(W - 3 - px::text_width("48 HOURS"), 4, "48 HOURS", dim);
  chart(p, 34, 100, p->ht, nullptr, 0.18f, 32, "TEMPERATURE", "*F", px::hex(0xFFB07A), 0, false);
  chart(p, 130, 204, p->hw, p->hg, 0.223694f, 0, "WIND AND GUSTS", " MPH", px::hex(0x7CC4FF), px::hex(0xFFD15A), true);
  static const char *LAB[5] = {"-24H", "-12H", "NOW", "+12H", "+24H"};
  for (int k = 0; k < 5; k++) {
    int x = 26 + (int) lroundf(k * 12 / 47.0f * 210), tw = px::text_width(LAB[k]);
    px::text(std::max(2, std::min(W - 2 - tw, x - tw / 2)), 209, LAB[k], k == 2 ? white : faint);
  }
  px::hline(3, 226, 8, px::hex(0x7CC4FF)), px::text(14, 223, "WIND", dim);
  px::hline(48, 226, 8, px::hex(0xFFD15A)), px::text(59, 223, "GUSTS", dim);
  const char *src = p->src == 'O' ? "OBSERVED, THEN FORECAST" : "MODEL AT SUMMIT LEVEL";
  px::text(W - 3 - px::text_width(src), 223, src, faint);
}

// ---- map ------------------------------------------------------------------------------------------------------------
static const float MAP_LAT0 = 44.75f, MAP_LON0 = -71.40f, MAP_DPP = 0.0180f;   // same view as summit.py
static const float INS_LAT0 = 19.60f, INS_LON0 = -155.50f, INS_DPP = 0.040f;
static const int INS_CX = 34, INS_CY = 178;
inline void map_xy(const Peak &p, float &x, float &y) {
  if (p.kind == 'U') {
    x = INS_CX + (p.lon - INS_LON0) * 0.94206f / INS_DPP, y = INS_CY - (p.lat - INS_LAT0) / INS_DPP;
  } else {
    x = 120 + (p.lon - MAP_LON0) * 0.71019f / MAP_DPP, y = 120 - (p.lat - MAP_LAT0) / MAP_DPP;
  }
}
inline void build_map() {
  uint16_t *save = px::buf;
  px::buf = mapbg;
  px::fill(px::hex(0x08131F));
  uint16_t coast = px::hex(0x4F8A78), border = px::hex(0x2C4A60), box = px::hex(0x233649);
  for (int pass = 0; pass < 3; pass++) {
    if (pass == 2) {
      px::rect(INS_CX - 29, INS_CY - 27, 59, 55, px::hex(0x0B1826));
      for (int i = 0; i < 59; i++) px::put(INS_CX - 29 + i, INS_CY - 27, box), px::put(INS_CX - 29 + i, INS_CY + 27, box);
      for (int j = 0; j < 55; j++) px::put(INS_CX - 29, INS_CY - 27 + j, box), px::put(INS_CX + 29, INS_CY - 27 + j, box);
    }
    int nruns = sizeof(MAP_RUNS) / sizeof(MAP_RUNS[0]) / 3;
    for (int r = 0; r < nruns; r++) {
      int start = MAP_RUNS[r * 3], count = MAP_RUNS[r * 3 + 1], kind = MAP_RUNS[r * 3 + 2];
      if ((pass == 0 && kind != 1) || (pass == 1 && kind != 0) || (pass == 2 && kind != 2)) continue;
      int x0 = MAP_PTS[start * 2] / 8, y0 = MAP_PTS[start * 2 + 1] / 8;
      for (int i = 1; i < count; i++) {
        int x1 = MAP_PTS[(start + i) * 2] / 8, y1 = MAP_PTS[(start + i) * 2 + 1] / 8;
        px::line(x0, y0, x1, y1, kind == 1 ? border : coast);
        x0 = x1, y0 = y1;
      }
    }
  }
  px::buf = save;
  map_dirty = false;
}
inline void draw_map() {
  if (map_dirty) build_map();
  memcpy(px::buf, mapbg, W * H * 2);
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x8A9BB0), shadow = px::hex(0x02060A), faint = px::hex(0x66788C);
  px::text(3, 3, "SUMMITS", dim);
  px::text(INS_CX - 26, INS_CY - 24, "HAWAII", faint);
  for (auto &p : peaks) {
    float fx, fy;
    map_xy(p, fx, fy);
    int x = (int) fx, y = (int) fy;
    float mph = nz(p.wind, 0) * MPH;
    uint16_t c = std::isnan(p.wind) ? dim : wind_colour(std::max(mph, nz(p.gust, 0) * MPH));
    if (!std::isnan(p.wdir) && mph > 2) {   // an arrow downwind, longer with the wind
      float to = (p.wdir + 180) * DEG, len = 7 + std::min(22.0f, mph * 0.3f);
      float ex = x + sinf(to) * len, ey = y - cosf(to) * len;
      px::line(x, y, (int) ex, (int) ey, c);
      for (float a : {to + 2.6f, to - 2.6f}) px::line((int) ex, (int) ey, (int) (ex + sinf(a) * 4), (int) (ey - cosf(a) * 4), c);
    }
    for (int j = 0; j < 5; j++) px::hline(x - j, y - 4 + j, 1 + 2 * j, j == 0 && p.state != 'K' ? white : c);   // a peak
    if (p.id == sel_id)
      for (int a = 0; a < 28; a++) px::put((int) (x + cosf(a * 0.2244f) * 8.5f), (int) (y - 1 + sinf(a * 0.2244f) * 8.5f), white);
    char b[12];
    snprintf(b, sizeof b, "%d", (int) lroundf(mph));
    int tw = px::text_width(b), tx = std::max(2, std::min(W - 2 - tw, x - tw / 2)), ty = y + 4;
    if (!std::isnan(p.wdir) && cosf((p.wdir + 180) * DEG) < -0.3f) ty = y - 15;      // keep clear of the arrow
    px::text(tx + 1, ty + 1, b, shadow), px::text(tx, ty, b, white);
  }
  Peak *p = selected();
  px::rect(0, H - 22, W, 22, px::hex(0x0D1925));
  px::hline(0, H - 22, W, px::hex(0x233649));
  if (p) {
    char b[64];
    px::text(3, H - 19, p->name.c_str(), white);
    state_text(p, b, sizeof b);
    px::text(W - 3 - px::text_width(b), H - 19, b, state_colour(p));
    if (!std::isnan(p->wind)) {
      int w = (int) lroundf(p->wind * MPH), g = (int) lroundf(nz(p->gust, p->wind) * MPH);
      snprintf(b, sizeof b, "%s %d GUST %d MPH", std::isnan(p->wdir) ? "" : compass(p->wdir), w, g);
      px::text(3, H - 9, b, wind_colour(std::max(w, g)));
    }
    if (!std::isnan(p->temp)) {
      snprintf(b, sizeof b, "%d*F", fahr(p->temp));
      px::text(W - 3 - px::text_width(b), H - 9, b, dim);
    }
  }
}

// ---- data from the PC ------------------------------------------------------------------------------------------
inline float fnum(const std::string &s) { return s.empty() ? NAN : strtof(s.c_str(), nullptr); }
inline void parse_series(const std::string &csv, int16_t *out) {
  size_t p = 0;
  for (int i = 0; i < NH; i++) {
    out[i] = NONE16;
    if (p > csv.size()) continue;
    size_t e = csv.find(',', p);
    if (e == std::string::npos) e = csv.size();
    if (e > p) out[i] = (int16_t) atoi(csv.c_str() + p);
    p = e + 1;
  }
}
inline Peak *find(const std::string &id) {
  for (auto &p : peaks)
    if (p.id == id) return &p;
  return nullptr;
}
inline void select_changed() {
  update_look();
  for (auto &f : flakes) f.sp = 0;
  for (auto &c : chunks) c.life = 0;
  build_now();
}
inline void update(const std::string &data) {
  size_t pos = 0;
  static std::string f[34];
  bool got = false;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 34);
    if (n >= 3 && f[0] == "sky") {
      moon_phase = fnum(f[2]);
      got = true;
    } else if (n >= 30 && f[0] == "pk") {
      Peak *p = find(f[1]);
      if (!p) {
        if (peaks.size() >= 8) continue;
        peaks.emplace_back();
        p = &peaks.back();
        p->id = f[1];
      }
      p->name = f[2], p->kind = f[3].empty() ? 'W' : f[3][0];
      p->lat = fnum(f[4]), p->lon = fnum(f[5]), p->elev = nz(fnum(f[6]), 0), p->src = f[7].empty() ? 'M' : f[7][0];
      p->age = fnum(f[8]), p->temp = fnum(f[9]), p->wind = fnum(f[10]), p->gust = fnum(f[11]), p->wdir = fnum(f[12]);
      p->vis = fnum(f[13]), p->wcode = fnum(f[14]), p->above = fnum(f[15]), p->below = fnum(f[16]), p->snow = fnum(f[17]);
      p->snowfall = fnum(f[18]), p->peak = fnum(f[19]), p->rime = nz(fnum(f[20]), 0), p->sun_el = fnum(f[21]);
      p->sun_az = fnum(f[22]), p->moon_el = fnum(f[23]), p->moon_az = fnum(f[24]), p->now_min = fnum(f[25]);
      p->state = f[26].empty() ? 'K' : f[26][0], p->month = atoi(f[27].c_str());
      p->cog = f[28] == "1", p->hikers = f[29] == "1", p->text = n > 30 ? f[30] : "";
      p->rx = esphome::millis();
      got = true;
    } else if (n >= 3 && (f[0] == "ht" || f[0] == "hw" || f[0] == "hg")) {
      Peak *p = find(f[1]);
      if (p) parse_series(f[2], f[0] == "ht" ? p->ht : f[0] == "hw" ? p->hw : p->hg);
    }
  }
  if (!got) return;
  bool first = rx_ms == 0;
  rx_ms = esphome::millis();
  Peak *p = selected();
  if (first || (p && p->rx == rx_ms)) {
    char st = look.state, kd = look.kind;
    update_look();
    if (first || st != look.state || kd != look.kind) build_now();
  }
}
inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

inline void select_step(int d) {
  if (peaks.empty()) return;
  int i = 0, n = (int) peaks.size();
  for (int k = 0; k < n; k++)
    if (peaks[k].id == sel_id) i = k;
  sel_id = peaks[(i + d + n) % n].id;
  select_changed();
}
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  if (e == px::SWIPE_UP) view = std::min(2, view + 1);
  else if (e == px::SWIPE_DOWN) view = std::max(0, view - 1);
  else if (e == px::TAP && view == 2) {
    float best = 26 * 26;
    std::string hit;
    for (auto &p : peaks) {
      float x, y;
      map_xy(p, x, y);
      float d = (x - px::event_x) * (x - px::event_x) + (y - px::event_y) * (y - px::event_y);
      if (d < best) best = d, hit = p.id;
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
  scene = (uint16_t *) ps(W * SH * 2);
  back = (uint16_t *) ps(W * SH * 2);
  mask = (uint8_t *) ps(W * SH);
  mapbg = (uint16_t *) ps(W * H * 2);
  cloud_tile = (uint8_t *) ps(256 * 256);
  make_clouds();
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
  if (rx_ms && now - rx_ms > 3600000) peaks.clear(), rx_ms = 0, select_changed();
  Peak *p = selected();
  if (view == 2) {
    draw_map();
  } else if (view == 1) {
    draw_charts();
  } else {
    if (frame_no % 25 == 0 && part == 0) update_look();
    cloud_x += dt * (0.4f + look.wind * 0.12f) * (look.fx >= 0 ? -1 : 1);
    scene_step();
    memcpy(px::buf, scene, W * SH * 2);
    draw_actors(dt);
    weather(dt);
    veil(dt);
    draw_strip(p);
  }
  px::present();
  uint32_t us = esphome::micros() - t0;
  stat_us += us, stat_n++;
  if (us > stat_max) stat_max = us;
  if (now - stat_at > 60000) {
    if (stat_n) ESP_LOGI("summit", "frame avg %u us, max %u us (%u frames)", (unsigned) (stat_us / stat_n), (unsigned) stat_max, (unsigned) stat_n);
    stat_us = stat_max = stat_n = 0;
    stat_at = now;
  }
}

}  // namespace summit

#pragma GCC pop_options
