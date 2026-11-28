// Airfield: an airport seen from the perimeter fence, drawn from its live weather report.
// Still camera square to the active runway. The windsock stands at the wind's true direction against the runway
// and stiffens a stripe every three knots, snapping in the gusts. Cloud layers sit at their reported bases on a
// height scale the tower shares (200 ft is the tower cab, 25,000 ft the top of the screen): few and scattered as
// flat-bottomed cumulus, broken and overcast as decks that swallow whatever stands above them, towering cumulus
// and thunderclouds built up tall. Visibility is real haze: everything fades at its own distance, so a quarter
// mile of fog takes the hangars, then the runway lights. Rain, snow, freezing rain that glazes the fence, and
// lightning. Runway edge and approach lights and the green and white beacon come on at night or below VFR.
// Aircraft are real and only real: each arrival or departure the PC companion sees at the field being shown (the
// local plane service at Portland, adsb.fi open data everywhere else) plays as it happens on the runway it is
// using, crabbed in a crosswind, with its callsign, type and runway on the strip. The tab on the strip says
// LIVE TRAFFIC while that data is coming in and NO LIVE TRAFFIC DATA when it is not; then no aircraft are shown.
// Nothing is invented. Ploughs and a de-icing truck work when it is freezing with precipitation; a fuel truck
// does its rounds (those are simulated from the weather). Portland, Bangor, Boston (harbour and skyline), Nantucket, Denver
// (the Front Range), Aspen (one way in, the other way out) and the Greenville seaplane base on Moosehead Lake.
// Strip: field and flight category, raw wind and the crosswind on the active runway, visibility and ceiling,
// temperature and dew point, altimeter, the TAF's next change in plain words.
// Touch: tap or swipe sideways for the next / previous field; swipe up for the decoded report and forecast with
// a day of category colours either side of now; swipe up again for the map (tap a field to pick it); swipe down
// goes back one view.
// Drawn at 240x240, shown at 2x through pixels.h (no LVGL). Data from companion/sensecap/airfield.py through the
// set_airfield action, one message for the sky line and one per field:
//   sky  unix_time moon_phase
//   ap   id name icao kind lat lon cat age_min wdir wind_kt gust_kt vis_sm ceiling_ft temp_c dew_c altim_inhg
//        precip intensity thunder fog snow_on_ground runway runway_heading camera_heading headwind_kt
//        crosswind_kt below_minimums one_way live sun_el sun_az moon_el moon_az local_min month raw_wind
//        next_change weather_text
//   cl   id cover:base_ft:type,...
//   tl   id observed24 forecast24
//   dl   id kind text
//   ev   id kind(A|D) callsign type shape(J|R|B|P or empty) runway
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

namespace airfield {

static_assert(px::W == 240 && px::H == 240, "airfield.h must be included before pixels.h");

#include "airfield_map.h"

// ---- constants -----------------------------------------------------------------------------------------
static const int W = 240, H = 240, SH = 190, HZ = 118;
static const int GY = 125, TXY = 128, RY0 = 131, RY1 = 143, RWC = 138, FY = 165;   // apron, taxiway, runway, fence
static const float FOC = 150.0f;
static const float PI = 3.14159265f, DEG = 0.017453293f;
static const float D_FENCE = 10, D_SOCK = 90, D_RWY = 240, D_APRON = 420, D_TERM = 520;
static const int PARTS = 7;

struct Layer {
  char cover = 0, type = 0;   // F S B O V ; T towering cumulus, C thundercloud
  int base = 0;
};
struct Field {
  std::string id, name, icao, rwy, raw_wind, change, text;
  char kind = 'P', cat = '-';
  float lat = 0, lon = 0, age = NAN, wdir = NAN, wspd = 0, gust = NAN, vis = NAN, ceil = NAN, temp = NAN, dew = NAN,
        altim = NAN, pint = 0, rwy_hdg = 270, cam = 0, headwind = 0, xwind = 0, sun_el = NAN, sun_az = NAN,
        moon_el = NAN, moon_az = NAN;
  int precip = 0, month = 6, ncl = 0, ndl = 0;
  bool ts = false, fog = false, snow = false, below = false, oneway = false, live = false;
  Layer cl[4];
  char past[25] = "", ahead[25] = "";
  std::string dl[16];
  char dk[16];
  uint32_t rx = 0;
};
inline std::vector<Field> fields;
inline std::string sel_id = "pwm";
inline float moon_phase = 0.5f;
inline uint32_t rx_ms = 0, sel_ms = 0;   // last message; when the shown field last changed
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0;
inline int view = 0;  // 0 airfield, 1 report, 2 map

struct Look {
  char kind = 'P', cat = 'V';
  float light = 1, lr = 1, lg = 1, lb = 1;
  float vis_m = 60000, pint = 0, temp = 10, cover = 0;
  int precip = 0, month = 6, dir = 1, deck_y = -99, ncl = 0;
  bool night = false, lights = false, ts = false, snow = false, glaze = false, freezing = false, below = false,
       oneway = false, wet = false, ice = false, obscured = false;
  Layer cl[4];
  float sun_el = 30, sun_az = 200, moon_el = -20, moon_az = 0, head = 0;
  int hr = 180, hg = 200, hb = 220, zr = 60, zg = 110, zb = 190;
  int fr = 200, fg = 205, fb = 210, cr = 230, cg = 232, cb = 236, dr = 120, dg = 124, db = 132;   // fog, cloud top, cloud base
  float wind = 5, gust = 5, fx = 1, fz = 0, xwind = 0;
};
inline Look look;
inline uint16_t *scene = nullptr, *back = nullptr, *mapbg = nullptr;
inline uint8_t *cloud_tile = nullptr;
inline uint8_t cloud_cdf[256];
inline int part = 0;
inline bool map_dirty = true, restart = true;
inline float cloud_x = 0, t_s = 0, gust_now = 0, flash = 0;
inline uint32_t last_ms = 0, frame_no = 0;

// ---- helpers ---------------------------------------------------------------------------------------------
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float smooth(float a, float b, float v) {
  float t = clampf((v - a) / (b - a), 0, 1);
  return t * t * (3 - 2 * t);
}
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float nz(float v, float d) { return std::isnan(v) ? d : v; }
// RGB565 with greys kept neutral: 5-6-5 rounding otherwise bands cloud and fog in green and pink.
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
inline float fogw(float d) { return clampf(1 - expf(-2.4f * d / look.vis_m), 0, 0.985f); }
// A scene colour at a distance in metres: lit by the hour, faded into the haze.
inline uint16_t col(uint32_t hex, float d = 10, float k = 1) {
  float r = ((hex >> 16) & 255) * look.lr * k, g = ((hex >> 8) & 255) * look.lg * k, b = (hex & 255) * look.lb * k;
  float f = fogw(d);
  return rgbi((int) lerp(r, look.fr, f), (int) lerp(g, look.fg, f), (int) lerp(b, look.fb, f));
}
// A light: not dimmed by the hour, and it carries further through fog than a wall does.
inline float lampk(float d) { return expf(-1.3f * d / look.vis_m); }
inline uint16_t lamp(uint32_t hex, float d = 10) {
  float f = 1 - lampk(d);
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
// A small light with its halo; the halo grows in mist.
inline void light(int x, int y, uint32_t hex, float d, float k = 1) {
  float a = lampk(d) * k;
  if (a < 0.06f || y >= SH) return;
  int r = (hex >> 16) & 255, g = (hex >> 8) & 255, b = hex & 255;
  px::put(x, y, px::mix(px::get(x, y), rgbi(r, g, b), clampf(a * 1.3f, 0, 1)));
  int h = (int) (70 * a);
  px::add_light(x - 1, y, r * h / 255, g * h / 255, b * h / 255), px::add_light(x + 1, y, r * h / 255, g * h / 255, b * h / 255);
  px::add_light(x, y - 1, r * h / 255, g * h / 255, b * h / 255), px::add_light(x, y + 1, r * h / 255, g * h / 255, b * h / 255);
}
inline Field *selected() {
  for (auto &p : fields)
    if (p.id == sel_id) return &p;
  return fields.empty() ? nullptr : &fields[0];
}
// Height above the field in feet to pixels above the horizon; the tower cab is at 200 ft.
inline float yh(float ft) {
  static const float K[6][2] = {{0, 0}, {200, 27}, {1000, 50}, {3000, 73}, {10000, 97}, {25000, 113}};
  if (ft <= 0) return 0;
  for (int i = 1; i < 6; i++)
    if (ft <= K[i][0]) return lerp(K[i - 1][1], K[i][1], (ft - K[i - 1][0]) / (K[i][0] - K[i - 1][0]));
  return 116;
}
// Things that stand up: faded by distance, and lost in a low deck above its base.
inline void sput(int x, int y, uint32_t hex, float d, float k = 1) {
  if (x < 0 || y < 0 || x >= W || y >= SH) return;
  uint16_t c = col(hex, d, k);
  if (y < look.deck_y) c = px::mix(c, rgbi(look.dr, look.dg, look.db), clampf((look.deck_y - y) * 0.3f, 0, 0.94f));
  px::buf[y * W + x] = c;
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
// A window: warm and lit at night, dark glass by day.
inline void wput(int x, int y, float d, int seed = 0) {
  if (x < 0 || y < 0 || x >= W || y >= SH || y < look.deck_y - 2) return;
  if (look.night && hash2(x + seed, y) % 5 != 0) px::buf[y * W + x] = lamp(hash2(x, y + seed) % 3 ? 0xFFD890 : 0xE8F0FF, d * 0.7f);
  else sput(x, y, 0x26384A, d);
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

// ---- look from the report ------------------------------------------------------------------------------------
struct Key {
  float el;
  uint8_t hr, hg, hb, zr, zg, zb;
};
static const Key SKYK[] = {
    {-18, 10, 15, 30, 3, 6, 16},       {-12, 20, 26, 50, 7, 11, 27},      {-7, 58, 56, 94, 13, 21, 52},
    {-3, 200, 112, 100, 40, 54, 110},  {0, 246, 156, 104, 64, 94, 158},   {4, 248, 204, 150, 80, 130, 198},
    {10, 198, 218, 232, 66, 132, 212}, {30, 176, 208, 236, 50, 112, 204}, {90, 168, 204, 236, 40, 98, 196},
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
inline float cover_frac(char c) { return c == 'F' ? 0.20f : c == 'S' ? 0.42f : c == 'B' ? 0.74f : 1.0f; }

inline void update_look() {
  Field *p = selected();
  Look &L = look;
  L.kind = p ? p->kind : 'P', L.cat = p ? p->cat : 'V';
  L.head = p ? p->cam : 0;
  L.sun_el = p ? nz(p->sun_el, 30) : 30, L.sun_az = p ? nz(p->sun_az, 200) : 200;
  L.moon_el = p ? nz(p->moon_el, -20) : -20, L.moon_az = p ? nz(p->moon_az, 0) : 0;
  if (!p && clock_ok) {
    float hr = clock_h + clock_m / 60.0f;
    L.sun_el = 40 * sinf((hr - 6.5f) / 12 * PI) - (hr < 6.5f || hr > 18.5f ? 10 : 0);
    L.sun_az = L.head + (hr - 12) * 8;
  }
  L.month = p ? p->month : 6, L.temp = p ? nz(p->temp, 10) : 10;
  L.ncl = p ? p->ncl : 0;
  for (int i = 0; i < 4; i++) L.cl[i] = p ? p->cl[i] : Layer();
  if (!p) L.ncl = 1, L.cl[0].cover = 'F', L.cl[0].base = 4500;
  float sm = p ? nz(p->vis, 10) : 10;
  L.vis_m = sm >= 10 ? 60000 : clampf(sm * 1609.34f, 90, 16000);
  L.cover = 0, L.deck_y = -99, L.obscured = false;
  for (int i = 0; i < L.ncl; i++) {
    char c = L.cl[i].cover;
    float cf = c == 'O' || c == 'V' ? 1.0f : c == 'B' ? 0.7f : c == 'S' ? 0.25f : 0.08f;
    L.cover = std::max(L.cover, cf);
    if (c == 'V') L.obscured = true, L.vis_m = std::min(L.vis_m, 900.0f);
    if ((c == 'O' || c == 'B') && L.cl[i].base <= 1500 && L.deck_y < 0) L.deck_y = HZ - (int) yh(L.cl[i].base) + (c == 'B' ? -3 : 0);
  }
  L.precip = p ? p->precip : 0, L.pint = p ? p->pint : 0, L.ts = p && p->ts;
  L.freezing = L.temp <= 0.5f && L.precip > 0;
  L.glaze = L.precip == 3;
  L.snow = p && (p->snow || (L.precip == 2 && L.temp <= 0.5f));
  L.wet = L.precip == 1 || L.precip == 3;
  L.ice = L.kind == 'G' && L.temp < -3 && (L.month == 12 || L.month <= 3);
  L.below = p && p->below, L.oneway = p && p->oneway;
  L.wind = p ? p->wspd : 5, L.gust = p ? nz(p->gust, L.wind) : 5, L.xwind = p ? p->xwind : 0;
  float wdir = p ? nz(p->wdir, L.head + 90) : L.head + 90;
  L.fx = -sinf((wdir - L.head) * DEG), L.fz = cosf((wdir - L.head) * DEG);
  L.dir = p && sinf((p->rwy_hdg - L.head) * DEG) < 0 ? -1 : 1;
  float se = L.sun_el;
  float l = se > 8 ? 1.0f : se > 0 ? lerp(0.66f, 1.0f, se / 8) : se > -6 ? lerp(0.36f, 0.66f, (se + 6) / 6)
            : se > -12 ? lerp(0.22f, 0.36f, (se + 12) / 6) : 0.22f;
  if (L.moon_el > 0 && se < -6) l += 0.12f * sinf(moon_phase * PI) * (1 - L.cover * 0.8f);
  l *= 1.0f - 0.30f * L.cover * L.cover - (L.precip ? 0.08f : 0);
  if (se < -4 && L.cover >= 0.7f) l = std::max(l, L.snow ? 0.34f : 0.27f);
  L.light = clampf(l, 0.20f, 1);
  L.night = se < -4;
  L.lights = se < -1 || sm < 3 || (p && !std::isnan(p->ceil) && p->ceil < 1000);
  float warm = (se > -6 && se < 9) ? clampf(1 - fabsf(se - 1) / 7, 0, 1) * (1 - L.cover * 0.7f) : 0;
  float cool = smooth(0, -9, se);
  L.lr = L.light * (1 + 0.16f * warm - 0.24f * cool), L.lg = L.light * (1 - 0.05f * warm - 0.06f * cool);
  L.lb = L.light * (1 - 0.20f * warm + 0.32f * cool);
  sky_key(se, L.hr, L.hg, L.hb, L.zr, L.zg, L.zb);
  float grey = (L.hr + L.hg + L.hb) / 3.0f, ov = L.cover * L.cover * 0.88f;
  L.hr = lerp(L.hr, grey * 0.93f, ov), L.hg = lerp(L.hg, grey * 0.95f, ov), L.hb = lerp(L.hb, grey * 1.0f, ov);
  grey = (L.zr + L.zg + L.zb) / 3.0f * lerp(1.0f, 1.25f, ov);
  L.zr = lerp(L.zr, grey, ov), L.zg = lerp(L.zg, grey, ov), L.zb = lerp(L.zb, grey * 1.06f, ov);
  // haze takes the horizon's colour, whiter by day; clouds are lit from above and grey beneath
  float fl = L.sun_el > 0 ? 0.50f + 0.42f * L.light : 0.84f * L.light + 0.05f;
  float white = smooth(12000, 1500, L.vis_m);
  L.fr = (int) lerp(lerp(L.hr, 212 * fl, 0.45f), lerp(224, 246, warm) * fl * (1 - 0.2f * cool), white);
  L.fg = (int) lerp(lerp(L.hg, 216 * fl, 0.45f), lerp(227, 214, warm) * fl * (1 - 0.06f * cool), white);
  L.fb = (int) lerp(lerp(L.hb, 222 * fl, 0.45f), lerp(232, 204, warm) * fl * (1 + 0.2f * cool), white);
  float ck = clampf(L.light * 1.05f, 0.2f, 1);
  L.cr = (int) (lerp(246, 255, warm) * ck * (1 - 0.3f * cool)), L.cg = (int) (lerp(247, 214, warm) * ck * (1 - 0.14f * cool));
  L.cb = (int) (lerp(250, 190, warm) * ck * (1 + 0.1f * cool));
  float dk = ck * lerp(0.62f, 0.46f, L.cover) * (L.ts ? 0.7f : 1) * (L.precip ? 0.9f : 1);
  if (se < -4 && L.cover >= 0.7f) dk *= 1.5f, warm = 0.5f;
  L.dr = (int) (lerp(214, 226, warm) * dk), L.dg = (int) (lerp(220, 196, warm) * dk), L.db = (int) (lerp(232, 200, warm) * dk * (1 + 0.2f * cool));
}

// ---- sky, what stands on the horizon, and the cloud layers -------------------------------------------------------
inline float ridge(int x, int seed, float freq) {       // 0..1, smooth, the same every time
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
inline void bput(int x, int y, uint32_t hex, float d, float k = 1) {
  if (x >= 0 && x < W && y >= 0 && y < SH) px::buf[y * W + x] = col(hex, d, k);
}
inline void treeline(int base, int lo, int hi, int seed, uint32_t hex, float d, bool pines) {
  for (int x = 0; x < W; x++) {
    int h = lo + (int) (ridge(x, seed, 0.09f) * (hi - lo));
    if (pines && hash2(x, seed) % 3 == 0) h += 1 + hash2(x, seed + 1) % 3;
    for (int j = 0; j < h; j++) bput(x, base - j, look.snow && j == h - 1 && hash2(x, 7) % 2 ? 0xC8D4DC : hex, d, 0.85f + 0.3f * hashf(x, j + seed));
  }
}
inline void mountains(int seed, float freq, int lo, int hi, uint32_t rock, uint32_t wood, float d, int snowline, float shape = 0) {
  static int16_t hh[W + 8];
  for (int x = -4; x < W + 4; x++) {
    float r = ridge(x, seed, freq);
    r = r * 0.7f + 0.3f * (1 - fabsf(2 * ridge(x, seed + 3, freq * 2.2f) - 1));       // sharper crests
    if (shape > 0) r *= lerp(1.0f, 0.3f + 0.9f * smooth(0, 110, fabsf(x - 128.0f)), shape);   // a valley down the middle
    r = r * r * 1.75f;
    hh[x + 4] = lo + (int) (clampf(r, 0, 1) * (hi - lo));
  }
  int sun = look.sun_el > -6 && sinf((look.sun_az - look.head) * DEG) < 0 ? -1 : 1;     // which side the light is on
  for (int x = 0; x < W; x++) {
    int h = hh[x + 4], top = HZ - h;
    bool gul = ridge(x, seed + 21, freq * 9) < 0.34f;
    int sl = snowline + (int) (ridge(x, seed + 31, 0.21f) * 9), tl = (int) (h * 0.5f + ridge(x, seed + 41, 0.3f) * 7);
    float slope = clampf((hh[x + 4 - 3 * sun] - hh[x + 4 + 3 * sun]) * 0.02f, -0.14f, 0.14f);
    for (int y = std::max(0, top); y <= HZ + 1; y++) {
      int alt = HZ - y;
      float gully = gul ? -0.07f * clampf(alt / (float) h * 1.6f, 0, 1) : 0;
      float patch = (cloud_tile[((y * 3 + seed) & 255) * 256 + ((x * 2 + seed) & 255)] - 128) / 128.0f * 0.10f;
      float face = clampf(0.93f + slope + gully + patch, 0.70f, 1.14f);
      bool snow = snowline >= 0 && alt > sl - (face > 0.95f ? 4 : 0);
      bool trees = alt < tl;
      uint32_t hex = trees ? wood : snow ? 0xE6ECF4 : rock;
      float k = face * (trees ? 0.9f + 0.16f * hashf(x, y) : snow ? 1.0f : 0.94f + 0.1f * hashf(x / 2, y / 2));
      if (trees && snowline >= 0 && snowline < 40 && hash2(x / 2, y) % 9 == 0) hex = 0xB8C4CC;                  // snow in the timber
      bput(x, y, hex, d, k);
    }
  }
}
inline void block(int x, int w, int h, uint32_t hex, float d, int seed) {
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) {
      int y = HZ - 3 - j;
      bool lit = look.night && (i % 2 == 0) && (j % 2 == 1) && hash2(x + i, j + seed) % 3 == 0;
      if (lit && y >= look.deck_y) px::put(x + i, y, lamp(0xFFD890, d * 0.5f));
      else {
        uint16_t c = col(hex, d, i == w - 1 ? 0.82f : 1);
        if (y < look.deck_y) c = px::mix(c, rgbi(look.dr, look.dg, look.db), 0.9f);
        px::put(x + i, y, c);
      }
    }
}

inline void sky_and_backdrop() {
  Look &L = look;
  for (int y = 0; y < SH; y++) {
    float t = clampf(1 - y / (float) HZ, 0, 1);
    t = powf(t, 0.75f);
    float fo = smooth(9000, 700, L.vis_m) * lerp(1.0f, 0.75f, t);
    uint16_t c = rgbi((int) lerp(lerp(L.hr, L.zr, t), L.fr, fo), (int) lerp(lerp(L.hg, L.zg, t), L.fg, fo), (int) lerp(lerp(L.hb, L.zb, t), L.fb, fo));
    for (int x = 0; x < W; x++) px::buf[y * W + x] = c;
  }
  bool veiled = L.cover > 0.95f || L.obscured || L.vis_m < 2500;
  if (L.sun_el < -5 && L.cover < 0.9f)
    for (int i = 0; i < 90; i++) {
      int x = hash2(i, 11) % W, y = hash2(i, 12) % HZ;
      int b = (int) ((90 + hash2(i, 13) % 150) * smooth(-5, -12, L.sun_el) * (1 - L.cover) * (1 - fogw(9000)));
      px::add_light(x, y, b, b, b + 12);
    }
  int x, y;
  if (L.moon_el > -1 && !veiled && sky_xy(L.moon_el, L.moon_az, x, y)) {
    float k = (1 - L.cover * 0.6f) * (1 - fogw(15000) * 0.8f) * (L.sun_el > 0 ? 0.55f : 1);
    for (int j = -4; j <= 4; j++)
      for (int i = -4; i <= 4; i++) {
        if (i * i + j * j > 18) continue;
        float lim = cosf(moon_phase * 2 * PI) * sqrtf(std::max(0.0f, 18.0f - j * j));
        bool lit = moon_phase < 0.5f ? i > lim : i < -lim;
        if (lit && y + j < HZ) px::add_light(x + i, y + j, (int) (200 * k), (int) (200 * k), (int) (190 * k));
      }
  }
  if (L.sun_el > -2 && !veiled && sky_xy(L.sun_el, L.sun_az, x, y)) {
    float k = (1 - L.cover * 0.75f) * (1 - smooth(9000, 800, L.vis_m) * 0.85f);
    float low = smooth(12, 0, L.sun_el);
    glow(x, y, 26, (int) (120 * k), (int) (lerp(100, 60, low) * k), (int) (lerp(70, 20, low) * k));
    if (k > 0.2f)
      for (int j = -4; j <= 4; j++)
        for (int i = -4; i <= 4; i++)
          if (i * i + j * j <= 18 && y + j < HZ && y + j >= 0 && x + i >= 0 && x + i < W)
            px::buf[(y + j) * W + x + i] = px::mix(px::buf[(y + j) * W + x + i], rgbi(255, (int) lerp(250, 190, low), (int) lerp(226, 110, low)), k);
  }
  // the far side of the field
  int win = (L.month >= 11 || L.month <= 3) ? 1 : 0;
  uint32_t wood = win ? 0x4A4438 : 0x355A34, pine = 0x24402E;
  switch (L.kind) {
    case 'S': {   // Boston: the harbour, then downtown
      static const uint8_t B[][3] = {{12, 9, 14},  {22, 7, 22},  {30, 8, 17},  {40, 6, 30},  {47, 9, 21},  {58, 5, 44}, {64, 8, 26},
                                    {74, 7, 34},  {82, 10, 19}, {94, 6, 39},  {101, 9, 24}, {112, 7, 30}, {121, 9, 16}, {132, 6, 23},
                                    {140, 10, 13}, {152, 7, 18}, {162, 9, 11}, {176, 8, 9},  {190, 12, 7}, {206, 9, 8}, {220, 12, 6}};
      for (int x0 = 0; x0 < W; x0++) bput(x0, HZ - 3, 0x3A4038, 4200), bput(x0, HZ - 4, hash2(x0, 3) % 3 ? 0x3A4038 : 0x505448, 4200);
      for (auto &b : B) block(b[0], b[1], b[2], (b[0] * 7) % 3 == 0 ? 0x6C7C8C : (b[0] * 7) % 3 == 1 ? 0x8A8478 : 0x56687C, 4500, b[0]);
      for (int j = 0; j < 9; j++) sput(60, HZ - 47 - j, 0x8A8E94, 4500);                 // a mast on the tallest
      for (int j = 0; j < 5; j++) sput(97 - j / 2, HZ - 42 - j, 0x8A8478, 4500), sput(97 + j / 2, HZ - 42 - j, 0x8A8478, 4500);
      for (int y0 = HZ - 2; y0 <= HZ + 1; y0++)
        for (int x0 = 0; x0 < W; x0++) bput(x0, y0, hash2(x0 / 3, y0 + (int) (t_s)) % 5 ? 0x4A6A86 : 0x6A8AA4, 2600);
      break;
    }
    case 'N':
      for (int y0 = HZ - 2; y0 <= HZ; y0++)
        for (int x0 = 0; x0 < W; x0++) bput(x0, y0, hash2(x0 / 4, y0) % 4 ? 0x44688A : 0x6A8CA8, 3500);
      treeline(HZ + 1, 2, 5, 31, win ? 0x5A5640 : 0x4A6A3C, 1200, false);
      break;
    case 'D':
      mountains(41, 0.035f, 9, 25, 0x5A6478, 0x48546A, 52000, 15);
      mountains(47, 0.06f, 3, 9, 0x6A6A58, 0x6A6A58, 24000, -1);
      break;
    case 'A':
      mountains(61, 0.026f, 30, 100, 0x6A6E78, pine, 9000, win || L.snow ? 30 : 70, 0.7f);
      mountains(67, 0.03f, 14, 40, 0x5A5E60, pine, 3500, win || L.snow ? 22 : -1, 0.5f);
      treeline(HZ + 1, 3, 7, 33, pine, 1400, true);
      break;
    case 'G':
      mountains(71, 0.022f, 10, 34, 0x56646E, win ? 0x4A4A44 : 0x3A5A40, 11000, win || L.snow ? 20 : -1);
      mountains(77, 0.04f, 4, 12, 0x3E5244, win ? 0x3E4238 : 0x2E4E36, 5000, -1);
      treeline(HZ + 2, 3, 7, 35, pine, 2600, true);
      break;
    case 'B':
      mountains(51, 0.03f, 3, 9, 0x4E5A58, win ? 0x4A4840 : 0x3A5A3C, 9000, -1);
      treeline(HZ + 1, 4, 9, 37, pine, 1500, true);
      break;
    default:
      treeline(HZ + 1, 3, 6, 38, wood, 2200, false);
      treeline(HZ + 2, 4, 9, 39, pine, 1400, true);
  }
}

// One slice of sky rows: the layers, highest first, each with its base at its reported height.
inline void cloud_rows(int ya, int yb) {
  Look &L = look;
  if (L.obscured) {      // sky hidden: nothing but the fog
    uint16_t fc = rgbi(L.fr, L.fg, L.fb);
    for (int y = ya; y < yb; y++)
      for (int x = 0; x < W; x++) px::buf[y * W + x] = px::mix(px::buf[y * W + x], fc, 0.9f);
    return;
  }
  for (int li = L.ncl - 1; li >= 0; li--) {
    const Layer &c = L.cl[li];
    if (!c.cover || c.cover == 'V') continue;
    int base = HZ - (int) yh(c.base);
    bool deck = c.cover == 'B' || c.cover == 'O';
    float cf = cover_frac(c.cover);
    int ox = (int) (cloud_x * (1.0f - li * 0.18f)) + li * 71, seed = li * 53 + 17;
    float haze = fogw(lerp(2500, 9000, clampf(c.base / 8000.0f, 0, 1))) * 0.8f;
    int thr = cloud_cdf[(int) clampf((1 - cf) * 255, 0, 255)];
    float hmax = (c.type == 'C' ? 76 : c.type == 'T' ? 40 : 21) * lerp(1.15f, 0.6f, clampf(yh(c.base) / 100.0f, 0, 1));
    for (int x = 0; x < W; x++) {
      int n1 = cloud_tile[((seed * 7) & 255) * 256 + (((x + ox) * 5 / 4) & 255)];
      int n3 = cloud_tile[((seed * 5 + 90) & 255) * 256 + (((x + ox) * 3 / 2) & 255)];
      int rip = (cloud_tile[((seed * 3 + 40) & 255) * 256 + (((x + ox) * 2) & 255)] - 128) / 40;
      int top;
      bool flat = deck && c.type == 0;                                // a deck has no top we can see
      if (flat) top = 0;
      else if (n1 <= thr && !deck) continue;
      else {
        float dome = sqrtf(clampf((n1 - thr) / 36.0f, 0, 1));
        if (deck) dome = 0.35f + 0.65f * clampf((n1 - 60) / 150.0f, 0, 1);
        top = base - 2 - (int) (hmax * dome * (0.5f + 0.5f * n3 / 255.0f));
        if (c.type == 'C' && dome > 0.8f) top = std::max(3, std::min(top, base - (int) hmax + 6));   // the anvil spreads flat
      }
      int y0 = std::max(ya, top - 3);
      for (int y = y0; y < yb && y <= base + rip; y++) {
        int n2 = cloud_tile[((y * 2 + seed) & 255) * 256 + ((x + ox) & 255)];
        if (flat && c.cover == 'B' && cloud_tile[((y * 3 + seed) & 255) * 256 + (((x + ox) / 2) & 255)] < thr - 4) continue;   // a gap
        if (!flat && y < top + (n2 - 128) / 22) continue;
        float s;
        if (flat) {
          float up = clampf((base + rip - y) / 18.0f, 0, 1);
          int n4 = cloud_tile[((y * 4 + seed + 99) & 255) * 256 + (((x + ox) / 3) & 255)];
          s = up * 0.42f + (n4 - 128) / 128.0f * 0.22f + (n2 - 128) / 128.0f * 0.08f + 0.06f;
        } else {
          float up = clampf((base + rip - y) / (float) std::max(5, base - top), 0, 1);
          float ab = clampf((base - y) / std::max(7.0f, hmax * 0.6f), 0, 1);
          int n4 = cloud_tile[((y * 3 + seed + 99) & 255) * 256 + (((x + ox) * 2) & 255)];
          s = 0.14f + 0.86f * powf(0.45f * up + 0.55f * ab, 0.8f) + (n4 - 128) / 128.0f * 0.30f;
          if (deck) s *= 0.75f;
        }
        s = clampf(s, 0, 1);
        int r = (int) lerp(L.dr, L.cr, s), g = (int) lerp(L.dg, L.cg, s), b = (int) lerp(L.db, L.cb, s);
        float a = haze;
        if (y >= base + rip) a = 0.45f + haze * 0.55f;        // soft bottoms
        uint16_t &p = px::buf[y * W + x];
        p = px::mix(rgbi(r, g, b), flat || y < base + rip ? rgbi(L.fr, L.fg, L.fb) : p, a);
      }
    }
  }
}

// ---- aircraft, drawn from the side ---------------------------------------------------------------------------
enum { JET, RJ, BIZ, PROP, FLOAT };
struct Craft {
  int type = JET, phase = 0, dir = 1;   // 1 approach, 2 rollout, 3 going around, 4 lined up, 5 rolling, 6 climbing
  float x = 0, h = 0, v = 0, t = 0, pitch = 0;
  uint32_t tail = 0x2E5E9A;
  bool real = false, decided = false;
  char call[10] = "";
};
inline Craft craft;
inline float call_t = 0;
inline char call_text[48] = "";
struct Pending {
  char kind, shape, call[10], type[6], rwy[10];
};
inline Pending pend[4];   // real movements waiting for the runway
inline int npend = 0;
inline bool act_fog = true;   // false while drawing parked aircraft into the scene

inline void aput(int x, int y, uint32_t hex, float d, bool lampc = false) {
  if (x < 0 || y < 0 || x >= W || y >= SH) return;
  uint16_t c = lampc ? lamp(hex, d) : col(hex, d);
  if (act_fog && y < look.deck_y + 4) {          // climbing into the deck
    float f = clampf((look.deck_y + 4 - y) / 6.0f, 0, 1);
    if (f >= 1) return;
    c = px::mix(c, px::buf[y * W + x], f);
  }
  px::buf[y * W + x] = c;
}
// (x, y) is where the wheels (or floats) meet the ground; pitch lifts the nose; crab opens the wings out.
inline void draw_plane(int type, int X, int Y, int dir, float pitch, bool gear, float crab, uint32_t tail, float d, bool flying, int roll = 0) {
  static const int LEN[5] = {30, 22, 16, 13, 13};
  int L = LEN[type], hl = L / 2;
  int gh = type == JET ? 4 : type == RJ ? 3 : 2, bh = type == JET ? 4 : 3;
  if (type == FLOAT) gh = 3;
  if (!gear && type < PROP) Y += gh - 1;                       // gear up: the belly is what we place
  auto P = [&](int i, int j, uint32_t hex, bool lampc = false) {
    aput(X + dir * i, Y - j - (int) lroundf(pitch * i / hl), hex, d, lampc);
  };
  uint32_t body = type == PROP || type == FLOAT ? (tail & 0xFFFFFF) : 0xE6EAEE, belly = 0xA8B0B8, dark = 0x3A4048, glass = 0x1E2A36;
  if (type >= PROP) body = 0xECE8DC;
  bool night = look.night;
  // fuselage
  for (int i = -hl; i < hl; i++)
    for (int j = 0; j < bh; j++) {
      if (i >= hl - 2 && (j == bh - 1 || (i == hl - 1 && j == 0))) continue;        // nose
      if (i < -hl + 3 && j < (-hl + 3 - i)) continue;                                // tail sweeps up
      uint32_t c = j == 0 ? belly : body;
      if (type >= PROP && j == 1) c = tail;                                          // a stripe
      if (type < PROP && j == bh - 2 && i > -hl + 5 && i < hl - 5 && (i & 1)) c = night ? 0xFFE0A0 : glass;
      if (j == bh - 2 && i >= hl - 4 && i < hl - 2) c = glass;
      P(i, gh + j, c, night && c == 0xFFE0A0);
    }
  // fin and tailplane
  int fh = type == JET ? 6 : type == RJ ? 5 : type == BIZ ? 4 : 3;
  for (int j = 0; j < fh; j++)
    for (int i = 0; i < (type >= PROP ? 3 : 4); i++) P(-hl + 1 + i - (j + 1) / 2, gh + bh + j, tail);
  if (type == RJ || type == BIZ)
    for (int i = -3; i <= 1; i++) P(-hl - fh / 2 + 1 + i, gh + bh + fh, belly);                   // T-tail
  else
    for (int i = 0; i < 4; i++) P(-hl + i, gh + bh - 1, belly);
  // wing, opened out by the crab
  int cw = (int) lroundf(fabsf(crab));
  if (type >= PROP) {
    for (int i = -2 - cw; i <= 3 + cw; i++) P(i, gh + bh + (roll && i > 0 ? roll : 0), 0xD8D4C8), P(i, gh + bh - 1, dark);
    P(hl, gh + 1, dark);
    if (flying || craft.v > 1)
      for (int j = -2; j <= 3; j++)
        if ((frame_no + j) % 3 != 0) P(hl + 1, gh + j, 0x8A8E94);
    for (int i : {-2, 3}) P(i, gh - 1, dark);
    if (type == FLOAT) {
      for (int i = -hl + 2; i <= hl - 1; i++) P(i, 0, 0xC8CCD0), P(i, 1, i > hl - 3 ? 0x00000000 + 0xC8CCD0 : 0xE0E4E8);
      P(-2, 2, dark), P(3, 2, dark);
    } else {
      P(-1, 0, 0x202428), P(3, 0, 0x202428), P(-1, 1, dark), P(3, 1, dark);
    }
  } else {
    for (int i = -3 - cw; i <= 2 + cw; i++) P(i, gh + (i < -3 ? 1 : i > 2 ? -1 + roll : 0), i < -3 || i > 2 ? 0x8A929A : dark);
    if (type == JET) {
      for (int i = 0; i <= 3; i++) P(i, gh - 1, i == 3 ? 0xB0B8C0 : 0x4A525A), P(i, gh - 2, i == 3 ? 0xB0B8C0 : 0x4A525A);
    } else {
      for (int i = -hl + 5; i <= -hl + 8; i++) P(i, gh + bh - 1, i == -hl + 8 ? 0xB0B8C0 : 0x4A525A);
    }
    if (gear) {
      for (int j = 1; j < gh; j++) P(hl - 5, j, dark), P(-2, j, dark);
      P(hl - 5, 0, 0x202428), P(-2, 0, 0x202428), P(-3, 0, 0x202428);
    }
  }
  if (!flying && !look.lights) return;
  // lights: beacon, strobe, the side we see (green starboard, red port), landing light
  uint32_t ms = (uint32_t) (t_s * 1000);
  if (ms % 1100 < 140) P(-1, gh + bh, 0xFF3020, true);
  if (look.lights) {
    P(1 + cw, gh, dir > 0 ? 0x30FF50 : 0xFF3020, true);
    if (ms % 1300 < 90) P(-hl, gh + bh - 1, 0xFFFFFF, true);
    if (gear && flying) {
      int lx = X + dir * (hl - 4), ly = Y - gh + 1 - (int) lroundf(pitch * (hl - 4) / hl);
      float k = lampk(d);
      glow(lx + dir * 3, ly, 6, (int) (150 * k), (int) (150 * k), (int) (130 * k));
      aput(lx, ly, 0xFFFFF0, d, true);
    }
  }
}

// ---- the field -------------------------------------------------------------------------------------------------
inline int thr_x() { return look.dir > 0 ? 44 : W - 44; }
inline int sock_x() { return look.dir > 0 ? 200 : 40; }

inline void hangar(int x, int w, int h, uint32_t hex, float d, bool arch) {
  for (int i = 0; i < w; i++) {
    int top = arch ? (int) (h * sqrtf(1 - powf((i - w / 2.0f) / (w / 2.0f), 2) * 0.75f)) : h - abs(i - w / 2) * 3 / w;
    for (int j = 0; j < top; j++) sput(x + i, GY - j, look.snow && j >= top - 1 ? 0xE8EEF4 : hex, d, j > top - 3 ? 1.08f : (i % 4 == 0 ? 0.92f : 1));
  }
  srect(x + w / 4, GY - h / 2, w / 2, h / 2 + 1, 0x4A525A, d);
  if (look.night) px::put(x + w / 2, GY - h / 2 - 2, lamp(0xFFE8B0, d)), glow(x + w / 2, GY - h / 2, 6, 40, 32, 14);
}
inline void tower(int x, int h, int style, float d) {
  int top = GY - h;
  if (style == 1) {          // Boston: two pylons with the cab bridging them
    srect(x - 4, top + 6, 3, h - 6, 0x9A9EA4, d), srect(x + 2, top + 6, 3, h - 6, 0x9A9EA4, d, 0.86f);
    srect(x - 6, top + 9, 13, 3, 0x7E848C, d);
    srect(x - 6, top, 13, 6, 0x8A9098, d);
    for (int i = -5; i <= 5; i++) wput(x + i, top + 2, d), wput(x + i, top + 3, d);
  } else if (style == 2) {   // Denver: a slender shaft and a wide cab
    srect(x - 1, top + 7, 3, h - 7, 0xD8D8D0, d);
    srect(x - 2, top + 16, 5, 2, 0xB8B8B0, d);
    srect(x - 4, top + 3, 9, 4, 0xC8C8C0, d), srect(x - 3, top, 7, 3, 0xA8ACB0, d);
    for (int i = -3; i <= 3; i++) wput(x + i, top + 4, d);
  } else {
    srect(x - 2, top + 6, 5, h - 6, style == 3 ? 0x8A7A66 : 0xB4B6B8, d), srect(x + 2, top + 6, 1, h - 6, 0x8A8C90, d);
    srect(x - 4, top + 1, 9, 5, 0x9A9EA4, d), srect(x - 3, top, 7, 1, 0x6A6E74, d);
    for (int i = -3; i <= 3; i++) wput(x + i, top + 2, d), wput(x + i, top + 3, d);
  }
  if (look.snow) srect(x - 3, top - 1, 7, 1, 0xE8EEF4, d);
  sline(x, top - 1, x, top - 5, 0x5A5E64, d);
}
inline int tower_x() { return look.kind == 'S' ? 150 : look.kind == 'D' ? 170 : look.kind == 'B' ? 58 : look.kind == 'G' ? -99 : look.kind == 'A' ? 172 : look.kind == 'N' ? 70 : 166; }
inline int tower_h() { return look.kind == 'S' ? 38 : look.kind == 'D' ? 44 : look.kind == 'N' ? 22 : look.kind == 'A' ? 24 : 34; }

inline void terminal(int x, int w, int h, uint32_t wall, uint32_t roof, float d) {
  srect(x, GY - h, w, h + 1, wall, d);
  srect(x - 1, GY - h - 1, w + 2, 2, look.snow ? 0xE8EEF4 : roof, d);
  for (int i = 2; i < w - 2; i++)
    if (i % 5 != 4)
      for (int j = 2; j < h - 2; j++) wput(x + i, GY - h + j + 1, d, x);
}

inline void ground_and_structures() {
  Look &L = look;
  int win = (L.month >= 11 || L.month <= 3) ? 1 : 0;
  uint32_t grass = L.snow ? 0xE4EAF0 : L.kind == 'D' ? 0x9A8C5E : L.kind == 'N' ? (win ? 0x8A8456 : 0x6E8A4A) : win ? 0x7C7A4C : 0x4F7C3A;
  bool water = L.kind == 'G';
  // ground, far to near
  for (int y = HZ + 2; y < SH; y++) {
    float d = y < RY0 ? lerp(1300, 280, (y - HZ) / (float) (RY0 - HZ)) : lerp(D_RWY, 14, clampf((y - RY1) / (float) (SH - RY1), 0, 1));
    for (int x = 0; x < W; x++) {
      float n = hashf(x / 2, y) * 0.16f + hashf(x / 7, y / 3) * 0.12f;
      uint32_t hex = grass;
      float k = 0.86f + n + (y > RY1 && ((y - RY1) / 7) % 2 ? 0.05f : 0);
      if (water && y < 172) {
        if (L.ice) hex = ridge(x + y * 3, 300 + y / 2, 0.06f) > 0.66f ? 0xC9D8E4 : 0xE9EEF3, k = 0.97f + n * 0.12f;
        else {
          float t = (y - HZ) / 54.0f;
          int rr = (int) lerp(L.hr * 0.75f, 30, t), gg = (int) lerp(L.hg * 0.8f, 62, t), bb = (int) lerp(L.hb * 0.85f, 84, t);
          float ww = fogw(d);
          px::buf[y * W + x] = rgbi((int) lerp(rr * (0.5f + 0.5f * L.light), L.fr, ww), (int) lerp(gg * (0.5f + 0.5f * L.light), L.fg, ww),
                                    (int) lerp(bb * (0.5f + 0.5f * L.light), L.fb, ww));
          continue;
        }
      } else if (!water && y >= RY0 && y <= RY1) {
        hex = L.snow ? (abs(y - RWC) < 4 ? 0x5A6068 : 0xC8D0D8) : L.wet ? 0x2C3036 : 0x40444A;
        k = 0.94f + n * 0.4f;
        if ((y == RY0 + 1 || y == RY1 - 1) && !L.snow) hex = 0xC8C8C0;
        if (y == RWC && (x / 7) % 2 == 0) hex = 0xD8D8D0;
        int t0 = thr_x();
        if ((L.dir > 0 ? x < t0 : x > t0)) hex = y == RY0 || y == RY1 ? grass : (L.snow ? 0xC8D0D8 : 0x4A4C4E);     // the overrun
        else if (abs(x - t0 - L.dir * 4) < 4 && (y - RY0) % 2 == 0 && y > RY0 + 1 && y < RY1 - 1 && !L.snow) hex = 0xE0E0D8;   // threshold bars
        else if (abs(x - t0 - L.dir * 34) < 5 && (y == RWC - 3 || y == RWC + 3) && !L.snow) hex = 0xE0E0D8;         // aiming point
      } else if (!water && (y == TXY || y == TXY - 1)) {
        hex = L.snow ? 0xB8C0C8 : 0x505458;
        if (y == TXY && x % 9 < 4 && !L.snow) hex = 0xC8B040;
      } else if (!water && y >= GY - 1 && y < TXY - 1) hex = L.snow ? 0xD0D8E0 : 0x6A6C6E;
      px::buf[y * W + x] = col(hex, d, k);
    }
  }
  // buildings
  float d = D_TERM;
  bool night = L.night;
  switch (L.kind) {
    case 'P':
      hangar(196, 38, 15, 0x9AA4AE, d + 120, false), hangar(4, 30, 12, 0xB0A898, d + 160, true);
      terminal(52, 96, 12, 0xC2C6C8, 0x5A6470, d);
      srect(84, GY - 17, 34, 6, 0xAEB6BC, d), srect(83, GY - 18, 36, 1, L.snow ? 0xE8EEF4 : 0x4A5460, d);
      for (int i = 0; i < 32; i++) wput(85 + i, GY - 15, d), wput(85 + i, GY - 14, d);
      break;
    case 'B':
      hangar(96, 60, 22, 0x8E9AA0, d + 200, true), hangar(164, 52, 19, 0xA0A8A4, d + 160, true);
      terminal(4, 40, 10, 0xB8B4A8, 0x5E5648, d);
      break;
    case 'S':
      terminal(0, 132, 11, 0xB4BCC4, 0x4A5462, d);
      srect(20, GY - 16, 60, 6, 0x9AA6B2, d);
      for (int i = 0; i < 58; i++) wput(21 + i, GY - 14, d), wput(21 + i, GY - 13, d);
      terminal(176, 64, 9, 0xA8ACA8, 0x5A5E60, d + 80);
      break;
    case 'N': {   // grey shingles, white trim
      terminal(92, 70, 9, 0x8E8A80, 0x5E5E60, d - 80);
      for (int i = 0; i < 26; i++)
        for (int j = 0; j < 7 - abs(i - 13) / 2; j++) sput(114 + i, GY - 10 - j, L.snow && j >= 6 - abs(i - 13) / 2 ? 0xE8EEF4 : 0x6E6A62, d - 80);
      srect(92, GY - 9, 70, 1, 0xE8E8E0, d - 80);
      hangar(196, 34, 11, 0x9A968A, d, false);
      break;
    }
    case 'D': {   // white tent peaks
      srect(40, GY - 5, 112, 6, 0xC8CCD0, d + 300);
      for (int k = 0; k < 14; k++)
        for (int j = 0; j < 10; j++)
          for (int i = -(9 - j) / 2; i <= (9 - j) / 2; i++) sput(47 + k * 8 + i, GY - 6 - j - (k % 2 ? 2 : 0) * (j > 6), 0xF4F4F0, d + 300, i > 0 ? 0.86f : 1);
      for (int i = 0; i < 108; i += 2) wput(42 + i, GY - 3, d + 300);
      hangar(196, 44, 12, 0xA8AEB4, d + 100, false);
      break;
    }
    case 'A':
      terminal(60, 62, 8, 0x8A6E52, 0x4E4034, d - 60);
      for (int i = 0; i < 30; i++)
        for (int j = 0; j < 6 - abs(i - 15) * 2 / 5; j++) sput(76 + i, GY - 9 - j, L.snow && j >= 5 - abs(i - 15) * 2 / 5 ? 0xE8EEF4 : 0x5E4A3A, d - 60);
      hangar(196, 40, 11, 0x8E9498, d, false);
      break;
    case 'G': {   // a red hangar and a shed on the near shore, left
      break;
    }
  }
  if (!water) {
    tower(tower_x(), tower_h(), L.kind == 'S' ? 1 : L.kind == 'D' ? 2 : L.kind == 'A' || L.kind == 'N' ? 3 : 0, d);
    // parked on the apron
    act_fog = false;
    static const uint32_t TAILS[6] = {0x2E5E9A, 0xC8342E, 0x1E3A5E, 0xE88A2A, 0x2A8A7A, 0x6A3A8A};
    int n = L.kind == 'S' || L.kind == 'D' ? 3 : 2;
    for (int k = 0; k < n; k++) {
      int type = L.kind == 'N' ? PROP : L.kind == 'A' ? BIZ : (L.kind == 'S' || L.kind == 'D') && k < 2 ? JET : RJ;
      int x0 = L.kind == 'S' ? 30 + k * 40 : L.kind == 'D' ? 62 + k * 36 : L.kind == 'B' ? 20 + k * 110 : L.kind == 'N' ? 108 + k * 24 : L.kind == 'A' ? 96 + k * 22 : 76 + k * 44;
      bool was = L.lights;
      L.lights = false;
      draw_plane(type, x0, GY + 1, k % 2 ? 1 : -1, 0, true, 0, TAILS[(k + L.kind) % 6], D_APRON, false);
      L.lights = was;
    }
    act_fog = true;
    if (night || L.lights)
      for (int k = 0; k < 4; k++) {          // apron floodlights
        int x0 = 30 + k * 58;
        if (abs(x0 - tower_x()) < 8) continue;
        sline(x0, GY, x0, GY - 14, 0x6A6E74, D_APRON);
        if (night) glow(x0, GY - 10, 12, (int) (60 * lampk(D_APRON)), (int) (52 * lampk(D_APRON)), (int) (30 * lampk(D_APRON)));
        px::put(x0, GY - 14, lamp(0xFFF0C0, D_APRON)), px::put(x0 - 1, GY - 14, lamp(0xFFF0C0, D_APRON));
      }
  } else {
    // Greenville: the shore, a red hangar, the dock
    for (int y = 172; y < SH; y++)
      for (int x = 0; x < W; x++) {
        int edge = 172 + (int) (ridge(x, 91, 0.05f) * 6);
        if (y >= edge) px::buf[y * W + x] = col(L.snow ? 0xE4EAF0 : y == edge ? 0x8A7E62 : grass, 16, 0.86f + hashf(x / 2, y) * 0.2f);
      }
    for (int i = 0; i < 34; i++)
      for (int j = 0; j < 16 - abs(i - 17) * 6 / 17; j++) px::put(8 + i, 172 - j, col(L.snow && j >= 15 - abs(i - 17) * 6 / 17 ? 0xE8EEF4 : j > 9 ? 0x6A2A22 : 0x9A3A2E, 40, i % 3 ? 1 : 0.9f));
    px::rect(18, 163, 14, 10, col(0x3A2E28, 40));
    if (night) px::put(25, 161, lamp(0xFFE8B0, 40)), glow(25, 164, 9, 50, 40, 18);
    for (int x = 40; x < 150; x++) {          // the dock, on its posts
      px::put(x, 166, col(0x9A8462, 30)), px::put(x, 167, col(0x7A6648, 30));
      if (x % 14 == 3)
        for (int j = 168; j < 173; j++) px::put(x, j, col(0x4A3E30, 30));
    }
    if (L.snow) px::hline(40, 165, 110, col(0xE8EEF4, 30));
    if (L.ice) {                                    // ice-fishing shacks out on the lake
      static const int SX[4] = {62, 96, 109, 200};
      static const uint32_t SC[4] = {0xA83A2E, 0x3A6A9A, 0x5A7A3A, 0xC8A030};
      for (int k = 0; k < 4; k++) {
        int y = 128 + (k * 5) % 9;
        px::rect(SX[k], y - 3, 4, 3, col(SC[k], 900)), px::hline(SX[k], y - 4, 4, col(0xE8EEF4, 900));
        if (night) px::put(SX[k] + 1, y - 2, lamp(0xFFD890, 900));
      }
    }
    act_fog = false;
    bool was = L.lights;
    L.lights = false;
    if (!L.ice) draw_plane(FLOAT, 164, 168, -1, 0, true, 0, 0xC8342E, 34, false);
    L.lights = was;
    act_fog = true;
  }
}

inline void scene_step() {
  if (restart) part = 0, restart = false;
  uint16_t *save = px::buf;
  px::buf = back;
  int rows = HZ + 4;
  if (part == 0) sky_and_backdrop();
  else if (part < PARTS - 1) cloud_rows((part - 1) * rows / (PARTS - 2), part * rows / (PARTS - 2));
  else ground_and_structures();
  px::buf = save;
  if (part == PARTS - 1) std::swap(scene, back);
  part = (part + 1) % PARTS;
}
inline void build_now() {
  restart = false, part = 0;
  for (int i = 0; i < PARTS; i++) scene_step();
}

// ---- what moves ------------------------------------------------------------------------------------------------------
struct Drop {
  float x, y, sp, h;
};
inline Drop drops[170];
struct Puff {
  float x, y, vx, vy, life;
  uint16_t c;
};
inline Puff puffs[40];
inline float plow_x = -99, fuel_x = 20, fuel_to = 20, fuel_wait = 8, bolt_t = 0;
inline int bolt_x = 0, plow_dir = 1;

inline void puff(float x, float y, float vx, float vy, float life, uint16_t c) {
  for (auto &p : puffs)
    if (p.life <= 0) {
      p = {x, y, vx, vy, life, c};
      return;
    }
}
inline int surface_y() { return look.kind == 'G' ? 141 : RWC; }

inline void new_movement(const Pending &m) {
  bool arrival = m.kind == 'A';
  Look &L = look;
  Craft &c = craft;
  c = Craft();
  static const uint32_t TAILS[8] = {0x2E5E9A, 0xC8342E, 0x1E3A5E, 0xE88A2A, 0x2A8A7A, 0x6A3A8A, 0xD8B020, 0x2A2E36};
  c.tail = TAILS[px::irange(0, 7)];
  int r = px::irange(0, 99);
  switch (L.kind) {
    case 'S': c.type = r < 72 ? JET : RJ; break;
    case 'D': c.type = r < 80 ? JET : RJ; break;
    case 'N': c.type = r < 65 ? PROP : r < 85 ? RJ : BIZ; break;
    case 'A': c.type = r < 50 ? BIZ : RJ; break;
    case 'G': c.type = FLOAT; break;
    case 'B': c.type = r < 40 ? JET : r < 80 ? RJ : PROP; break;
    default: c.type = r < 25 ? JET : r < 75 ? RJ : r < 90 ? PROP : BIZ;
  }
  if (L.kind != 'G' && m.shape) c.type = m.shape == 'J' ? JET : m.shape == 'R' ? RJ : m.shape == 'B' ? BIZ : m.shape == 'P' ? PROP : c.type;
  snprintf(c.call, sizeof c.call, "%s", m.call), c.real = true;
  bool water = L.kind == 'G';
  if (arrival) {
    c.dir = L.dir, c.phase = 1;
    float td = water ? 120 - c.dir * 30 : thr_x() + c.dir * 44;
    c.x = td - c.dir * 215, c.v = c.type >= PROP ? 26 : 36;
    c.h = 215 * 0.15f;
  } else {
    c.dir = L.oneway ? -L.dir : L.dir, c.phase = 4, c.t = 3.5f;
    c.x = L.oneway || water ? 120 - c.dir * 150 : thr_x() + c.dir * 16;
    if (L.oneway || water) c.phase = 5;
  }
  snprintf(call_text, sizeof call_text, "%s%s%s%s%s%s%s", m.call, *m.call ? " " : "", m.type, *m.type ? " " : "",
           arrival ? "LANDING" : "DEPARTING", *m.rwy ? " " : "", m.rwy);
  call_t = 40;
}

inline void step_traffic(float dt) {
  Look &L = look;
  Craft &c = craft;
  Field *p = selected();
  bool water = L.kind == 'G';
  if (c.phase == 0) {                         // only real aircraft: the next one the companion reported, if any
    if (!npend || !p) return;
    Pending m = pend[0];
    for (int k = 1; k < npend; k++) pend[k - 1] = pend[k];
    npend--;
    new_movement(m);
    return;
  }
  float td = water ? 120 - c.dir * 30 : thr_x() + c.dir * 44;
  int sy = surface_y();
  uint16_t spray = rgbi(L.fr + 20, L.fg + 20, L.fb + 22), smoke = col(0xD8D8D8, D_RWY);
  if (c.phase == 1) {
    c.x += c.dir * c.v * dt;
    float dist = (td - c.x) * c.dir;
    c.h = dist > 20 ? dist * 0.15f : std::max(0.0f, c.h - (1.2f + c.h * 0.9f) * dt);
    c.pitch = dist < 30 ? 1.2f : 0.4f;
    if (!c.decided && dist < 46) {
      c.decided = true;
      float spread = L.gust - L.wind;
      float pr = (spread >= 10 ? 0.3f : spread >= 6 ? 0.08f : 0) + (L.xwind > 20 ? 0.25f : 0);
      if (!c.real && px::frand() < pr) c.phase = 3;
    }
    if (c.h <= 0.3f && c.phase == 1) {
      c.phase = 2, c.h = 0;
      for (int k = 0; k < (water ? 10 : 4); k++) puff(c.x - c.dir * 2, sy - 1, -c.dir * px::frange(2, 12), -px::frange(2, water ? 14 : 6), 0.9f, water ? spray : smoke);
    }
  } else if (c.phase == 2) {
    float slow = water ? 3 : 8;
    c.v = std::max(slow, c.v - (water ? 9 : 6.5f) * dt);
    c.pitch = std::max(0.0f, c.pitch - 1.5f * dt);
    c.x += c.dir * c.v * dt;
    if ((L.wet || water || L.snow) && c.v > 10 && px::frand() < 0.7f) puff(c.x - c.dir * 4, sy - 1, -c.dir * px::frange(4, 14), -px::frange(2, 9), 0.7f, spray);
    if (c.x < -40 || c.x > W + 40) c.phase = 0;
  } else if (c.phase == 3) {
    c.v = std::min(44.0f, c.v + 6 * dt);
    c.pitch = std::min(2.4f, c.pitch + 3 * dt);
    c.h += (5 + c.t * 5) * dt, c.t = std::min(3.0f, c.t + dt);
    c.x += c.dir * c.v * dt;
    if (c.x < -40 || c.x > W + 40 || c.h > 150) c.phase = 0;
  } else if (c.phase == 4) {
    c.t -= dt;
    if (c.t <= 0) c.phase = 5;
  } else if (c.phase == 5) {
    float vr = c.type >= PROP ? 26 : 38;
    c.v = std::min(vr + 6, c.v + (c.type >= PROP ? 5.0f : 7.5f) * dt);
    c.x += c.dir * c.v * dt;
    if ((L.wet || water || L.snow) && c.v > 8 && px::frand() < 0.8f) puff(c.x - c.dir * 5, sy - 1, -c.dir * px::frange(2, 12), -px::frange(2, water ? 12 : 8), 0.8f, spray);
    float gone = L.oneway || water ? (120 - c.x) * c.dir : 99;
    if (c.v >= vr && gone < 70) c.pitch = std::min(2.2f, c.pitch + 2.5f * dt);
    if (c.pitch >= 2.0f) c.phase = 6, c.t = 0;
    if (c.x < -60 || c.x > W + 60) c.phase = 0;
  } else if (c.phase == 6) {
    c.t += dt;
    c.v = std::min(50.0f, c.v + 4 * dt);
    c.h += std::min(11.0f, 2 + c.t * 5) * dt;
    c.x += c.dir * c.v * dt;
    if (c.x < -40 || c.x > W + 40 || c.h > 150) c.phase = 0;
  }
}
inline void draw_traffic() {
  Craft &c = craft;
  if (c.phase == 0) return;
  Look &L = look;
  bool flying = c.phase == 1 || c.phase == 3 || c.phase == 6;
  float crab = 0;
  int roll = 0;
  if (flying && c.h > 1.5f) {
    crab = clampf(L.xwind / 5.0f, 0, 4) * clampf(c.h / 6.0f, 0, 1);
    if (L.gust - L.wind >= 6 || L.xwind >= 12) roll = (int) lroundf(sinf(t_s * 3.1f) * 0.8f + sinf(t_s * 5.3f) * 0.6f);
  }
  float bump = flying && L.gust - L.wind >= 8 ? sinf(t_s * 2.3f) * 1.2f + sinf(t_s * 4.1f) * 0.7f : 0;
  bool gear = c.phase != 6 || c.t < 1.6f;
  if (c.phase == 3) gear = c.t < 1.5f;
  int y = surface_y() - (int) lroundf(c.h + (c.h > 6 ? bump : 0));
  if (!flying && L.kind != 'G' && !L.night) {   // a shadow on the runway
    for (int i = -8; i <= 8; i++) {
      int x = (int) c.x + i;
      if (x >= 0 && x < W) px::buf[(RWC + 1) * W + x] = avg(px::buf[(RWC + 1) * W + x], 0);
    }
  }
  draw_plane(c.type, (int) lroundf(c.x), y, c.dir, c.pitch, gear, crab, c.tail, D_RWY, flying, roll);
}

// The windsock: five stripes, one more standing out for every three knots, toward wherever the wind is going.
inline void draw_windsock() {
  Look &L = look;
  bool water = L.kind == 'G';
  int x0 = water ? 146 : sock_x(), base = water ? 166 : 159, top = base - 31;
  uint16_t pole = col(0xB8BCC0, D_SOCK), dark = col(0x5A5E64, D_SOCK);
  for (int y = top; y <= base; y++) px::put(x0, y, y % 6 < 3 && !water ? col(0xE86A2A, D_SOCK) : pole);
  if (!water)
    for (int a = 0; a < 20; a++) px::put(x0 + (int) lroundf(cosf(a * 0.314f) * 9), base + 1 + (int) lroundf(sinf(a * 0.314f) * 2), col(L.snow ? 0xC8D0D8 : 0xE8E8E0, D_SOCK));
  px::put(x0, top - 1, dark);
  if (L.lights) px::put(x0, top - 2, lamp(0xFF3020, D_SOCK));
  float sp = L.wind + (L.gust - L.wind) * gust_now;
  float hx = L.fx, hz = L.fz;
  float flat = sqrtf(hx * hx + 0.12f * hz * hz);                      // toward or away from us it foreshortens
  float px0 = x0, py0 = top + 1;
  for (int s = 0; s < 5; s++) {
    float stiff = clampf((sp - 3 * s) / 3.0f, 0, 1);
    float flut = sinf(t_s * (7 + sp * 0.5f) + s * 1.3f) * clampf(sp / 30.0f, 0.02f, 0.6f) * (s + 1) * 0.07f;
    float ang = (1 - stiff) * 1.5f + flut;                                  // below the horizontal
    float len = 5.2f;
    float dx = cosf(ang) * len * (hx >= 0 ? 1 : -1) * std::max(0.18f, flat), dy = sinf(ang) * len + cosf(ang) * hz * 0.5f;
    float wd = 3.6f - s * 0.42f;
    uint32_t hex = s % 2 == 0 ? 0xF0641E : 0xF4F4EC;
    if (L.night) hex = s % 2 == 0 ? 0xFF7A30 : 0xFFFFF0;
    int steps = 6;
    for (int k = 0; k <= steps; k++) {
      float u = k / (float) steps, cx = px0 + dx * u, cy = py0 + dy * u;
      for (float w = -wd; w <= wd; w += 0.8f) {
        int xx = (int) lroundf(cx + (-dy / len) * w * 0.5f), yy = (int) lroundf(cy + w * (0.5f + 0.5f * fabsf(dx) / len) + (fabsf(dx) < 1 ? 0 : 0));
        if (xx >= 0 && xx < W && yy >= 0 && yy < SH) px::buf[yy * W + xx] = L.night ? lamp(hex, D_SOCK) : col(hex, D_SOCK, w > wd * 0.4f ? 0.82f : 1);
      }
    }
    px0 += dx, py0 += dy;
  }
  if (flat < 0.3f && sp >= 6) {            // straight at us or away: the mouth is a ring
    for (int a = 0; a < 12; a++) px::put(x0 + (int) lroundf(cosf(a * 0.5236f) * 3), top + 2 + (int) lroundf(sinf(a * 0.5236f) * 3), col(0xF0641E, D_SOCK));
  }
}

// The PAPI beside the aiming point (two white, two red: on the glide path), the weather station's mast, a crow.
inline void draw_details() {
  Look &L = look;
  if (L.kind == 'G') return;
  int ax = thr_x() + L.dir * 34;
  for (int k = 0; k < 4; k++) {
    int x = ax - 5 + k * 3, y = RY1 + 4;
    px::put(x, y + 1, col(0x3A3E44, D_RWY - 30));
    light(x, y, k < 2 ? 0xFFFFFF : 0xFF2A1A, D_RWY - 30, L.lights ? 1.3f : 0.75f);
  }
  int mx = L.dir > 0 ? 226 : 12, my = RY1 + 9;                  // anemometer and vane on a mast
  for (int y = my - 16; y <= my; y++) px::put(mx, y, col(0xC8CCD0, 160));
  px::rect(mx - 2, my - 5, 5, 4, col(0xE8E8E0, 160));
  float sp = L.wind + (L.gust - L.wind) * gust_now;
  int cup = (int) lroundf(sinf(t_s * (1 + sp * 0.9f)) * 3);
  px::hline(mx - abs(cup), my - 17, 2 * abs(cup) + 1, col(0x5A5E64, 160));
  px::put(mx + cup, my - 17, col(0x202428, 160)), px::put(mx - cup, my - 17, col(0x202428, 160));
  int vx = L.fx >= 0 ? -1 : 1;
  px::line(mx, my - 13, mx + vx * 4, my - 13, col(0xC8342E, 160));
  if (L.lights) light(mx, my - 18, 0xFF3020, 160, 0.9f);
  // the crow keeps to its post unless it blows or pours
  if (sp < 17 && L.pint < 0.6f && !L.night) {
    int cx = 73, cy = FY - 4;
    uint16_t bk = col(0x16181C, D_FENCE);
    bool look_r = fmodf(t_s, 9.0f) < 4.5f, peck = fmodf(t_s, 13.0f) > 12.4f;
    px::rect(cx - 2, cy - 2, 5, 3, bk), px::put(cx - 3, cy - 1, bk), px::put(cx - 4, cy, bk);
    int hx = look_r ? cx + 2 : cx - 1, hy = cy - 4 + (peck ? 2 : 0);
    px::rect(hx, hy, 2, 2, bk), px::put(look_r ? hx + 2 : hx - 1, hy + 1, col(0x3A3A40, D_FENCE));
    px::put(cx, cy + 1, bk), px::put(cx + 1, cy + 1, bk);
  }
}

inline void field_lights() {
  Look &L = look;
  if (L.kind == 'G') {
    if (L.lights && ((uint32_t) (t_s * 1000) % 2000) < 250) light(150, 163, 0xFFFFFF, 60);
    return;
  }
  uint32_t ms = (uint32_t) (t_s * 1000);
  int t0 = thr_x();
  if (L.lights) {
    for (int x = 3; x < W; x += 13) {
      if (L.dir > 0 ? x < t0 : x > t0) continue;
      light(x, RY0, 0xFFF4D8, D_RWY + 25);
      if (L.wet) px::add_light(x, RY0 + 2, (int) (30 * lampk(D_RWY)), (int) (28 * lampk(D_RWY)), (int) (22 * lampk(D_RWY)));
    }
    for (int x = 8; x < W; x += 17) {
      if (L.dir > 0 ? x < t0 : x > t0) continue;
      light(x, RY1, 0xFFF4D8, D_RWY - 20);
    }
    for (int y = RY0; y <= RY1; y += 3) light(t0, y, 0x30FF60, D_RWY);           // threshold
    for (int k = 1; k <= 5; k++) {                                              // approach bars
      int x = t0 - L.dir * k * 8;
      for (int y = RWC - 2; y <= RWC + 2; y += 2) light(x, y, 0xFFFFFF, D_RWY, 0.8f);
    }
    int seq = (ms / 90) % 14;                                                  // the strobes run in to the threshold
    if (seq < 5) {
      int x = t0 - L.dir * (5 - seq) * 8;
      light(x, RWC, 0xFFFFFF, D_RWY, 1.6f);
      float k = lampk(D_RWY);
      glow(x, RWC, 5, (int) (120 * k), (int) (120 * k), (int) (130 * k));
    }
    for (int x = 5; x < W; x += 11) light(x, TXY + 1, 0x3060FF, D_RWY + 60, 0.8f);  // taxiway
  }
  // the beacon: white, then green
  bool on = L.lights || L.cat == 'I' || L.cat == 'L' || L.cat == 'M';
  if (on) {
    int bx = tower_x(), by = GY - tower_h() - 5;
    float ph = fmodf(t_s, 2.6f);
    bool white = ph < 0.22f, green = ph > 1.3f && ph < 1.52f;
    if ((white || green) && by >= look.deck_y - 2) {
      float k = lampk(D_TERM);
      uint32_t hex = white ? 0xFFFFFF : 0x30FF60;
      light(bx, by, hex, D_TERM, 1.5f);
      glow(bx, by, 8, white ? (int) (150 * k) : (int) (30 * k), (int) (150 * k), white ? (int) (150 * k) : (int) (60 * k));
      for (int i = 2; i < 16; i++) px::add_light(bx + (white ? i : -i), by, white ? (int) (60 * k) : (int) (10 * k), (int) (60 * k), white ? (int) (60 * k) : (int) (24 * k));
    }
  }
}

inline void vehicle(int x, int y, uint32_t cab, uint32_t body, float d, int dir, bool beacon) {
  for (int i = 0; i < 6; i++) px::put(x - dir * i, y - 2, col(body, d)), px::put(x - dir * i, y - 1, col(body, d, 0.85f));
  px::put(x + dir, y - 1, col(cab, d)), px::put(x + dir, y - 2, col(cab, d)), px::put(x + dir * 2, y - 1, col(cab, d));
  px::put(x + dir, y, col(0x202428, d)), px::put(x - dir * 4, y, col(0x202428, d));
  if (beacon && ((uint32_t) (t_s * 1000) % 700) < 300) light(x, y - 3, 0xFFA020, d, 1.4f);
}
inline void draw_vehicles(float dt) {
  Look &L = look;
  if (L.kind == 'G') return;
  // the fuel truck does its rounds along the apron
  fuel_wait -= dt;
  if (fuel_wait <= 0 && fabsf(fuel_x - fuel_to) < 1) fuel_to = px::frange(16, W - 16), fuel_wait = px::frange(25, 60);
  if (fabsf(fuel_x - fuel_to) >= 1) fuel_x += (fuel_to > fuel_x ? 1 : -1) * 7 * dt;
  vehicle((int) fuel_x, GY + 2, 0xD8D030, 0xE8E8E4, D_APRON, fuel_to >= fuel_x ? 1 : -1, L.lights);
  if (!L.freezing) {
    plow_x = -99;
    return;
  }
  // de-icing: a boom over the first parked aircraft, glycol drifting off on the wind
  int px0 = L.kind == 'S' ? 30 : L.kind == 'D' ? 62 : L.kind == 'B' ? 20 : L.kind == 'N' ? 108 : L.kind == 'A' ? 96 : 76;
  vehicle(px0 + 16, GY + 2, 0xE8E8E4, 0xE8782A, D_APRON, -1, true);
  px::line(px0 + 14, GY - 1, px0 + 6, GY - 11, col(0xD8D8D8, D_APRON));
  px::put(px0 + 6, GY - 12, col(0xE8782A, D_APRON)), px::put(px0 + 5, GY - 12, col(0xE8782A, D_APRON));
  if (px::frand() < 0.8f) puff(px0 + 5, GY - 10, px::frange(-5, 5) + L.fx * 4, px::frange(2, 9), 0.9f, col(0xF0A070, D_APRON));
  // ploughs work the runway between movements
  if (craft.phase != 0 || (npend > 0 && plow_x < -50)) {
    if (plow_x > -50) plow_x += plow_dir * 30 * dt;          // clear off for the traffic
    if (plow_x < -30 || plow_x > W + 30) plow_x = -99;
    else vehicle((int) plow_x, RWC + 1, 0xE8B020, 0xD8A020, D_RWY, plow_dir, true);
    return;
  }
  if (plow_x < -50) plow_dir = px::frand() < 0.5f ? 1 : -1, plow_x = plow_dir > 0 ? -12 : W + 12;
  plow_x += plow_dir * 13 * dt;
  if (plow_x < -20 || plow_x > W + 20) plow_x = -99;
  int x = (int) plow_x;
  for (int k = 0; k < 2; k++) {
    int xx = x - plow_dir * k * 16, yy = RWC + 1 + k * 3;
    vehicle(xx, yy, 0xE8B020, 0xD8A020, D_RWY, plow_dir, true);
    px::line(xx + plow_dir * 3, yy, xx + plow_dir * 5, yy - 3, col(0x8A8E94, D_RWY));
    if (L.snow || L.precip == 2)
      for (int n = 0; n < 2; n++) puff(xx + plow_dir * 4, yy - 2, plow_dir * px::frange(4, 12), -px::frange(6, 18), 0.8f, col(0xF4F6FA, D_RWY));
  }
}

inline void weather(float dt) {
  Look &L = look;
  float lightk = std::max(L.light, L.lights ? 0.55f : 0.3f);
  int n = L.precip == 2 ? (int) (50 + L.pint * 120) : L.precip ? (int) (30 + L.pint * 130) : 0;
  float speed = (L.wind + (L.gust - L.wind) * gust_now) * 3.2f;
  uint16_t c1 = rgbi(244 * lightk + 10, 247 * lightk + 10, 250 * lightk + 12), c2 = avg(c1, rgbi(L.fr, L.fg, L.fb));
  bool rain = L.precip == 1 || L.precip == 3 || L.precip == 4;
  for (int i = 0; i < 170; i++) {
    Drop &f = drops[i];
    if (i >= n) {
      f.sp = 0;
      continue;
    }
    if (f.sp == 0) f = {px::frange(0, W), px::frange(0, SH), px::frange(0.6f, 1.3f), px::frange(0, 1)};
    float vx = L.fx * speed * f.sp, vy = rain ? 170 * f.sp : 16 + f.h * 16;
    f.x += vx * dt, f.y += vy * dt;
    if (f.x < -10 || f.x > W + 10 || f.y > SH + 4) {
      f.sp = px::frange(0.6f, 1.3f), f.h = px::frange(0, 1);
      bool side = fabsf(vx) > vy * 0.9f;
      f.x = side ? (vx > 0 ? -8 : W + 8) : px::frange(-20, W + 20);
      f.y = side ? px::frange(0, SH) : -4;
    }
    int x = (int) f.x, y = (int) f.y;
    if (y < 0 || y >= SH) continue;
    if (rain) {
      px::line(x, y, x - (int) (vx * 0.035f), std::max(0, y - (L.precip == 4 ? 2 : 5)), L.precip == 4 ? c1 : c2);
    } else {
      px::put(x, y, c1);
      if (f.h > 0.6f) px::put(x + 1, y, avg(px::get(x + 1, y), c1));
    }
  }
  for (auto &p : puffs) {
    if (p.life <= 0) continue;
    p.life -= dt;
    p.vy += 14 * dt, p.vx += L.fx * L.wind * 0.5f * dt;
    p.x += p.vx * dt, p.y += p.vy * dt;
    int x = (int) p.x, y = (int) p.y;
    if (x < 0 || x >= W - 1 || y < 0 || y >= SH) continue;
    px::buf[y * W + x] = avg(px::buf[y * W + x], p.c);
    if (p.life > 0.4f) px::buf[y * W + x + 1] = avg(px::buf[y * W + x + 1], p.c);
  }
  // lightning: the sky lifts for a frame or two, and now and then a stroke comes down beyond the field
  if (L.ts) {
    bolt_t -= dt;
    if (bolt_t <= 0) bolt_t = px::frange(3, 11), flash = 1, bolt_x = px::frand() < 0.6f ? px::irange(10, W - 10) : -1;
    if (flash > 0) {
      int add = (int) (70 * flash);
      for (int y = 0; y < HZ; y++)
        for (int x = 0; x < W; x++) px::add_light(x, y, add, add, add + 10);
      if (bolt_x >= 0 && flash > 0.5f) {
        int x = bolt_x, y = HZ - (int) yh(L.ncl ? L.cl[0].base : 3000);
        uint32_t seed = (uint32_t) (bolt_t * 1000);
        while (y < HZ + 2) {
          int nx = x + (int) (hash2(y, seed) % 5) - 2;
          px::line(x, y, nx, y + 3, 0xFFFF);
          x = nx, y += 3;
        }
      }
      flash -= dt * 5;
    }
  }
}

// The fence, nearest of all: posts, three strands, the mesh shivering in the wind. At Greenville, a rope rail.
inline void draw_fence() {
  Look &L = look;
  float sp = L.wind + (L.gust - L.wind) * gust_now;
  float amp = clampf((sp - 6) / 14.0f, 0, 1.6f);
  uint16_t post = col(0x5E6268, D_FENCE), wire = col(0x7C8188, D_FENCE), dark = col(0x3A3E44, D_FENCE), snow = col(0xF0F4F8, D_FENCE);
  if (L.kind == 'G') {
    for (int x = 6; x < W; x += 38) {
      px::rect(x, 176, 3, 14, col(0x6A5438, D_FENCE)), px::vline(x + 2, 176, 14, col(0x4A3A28, D_FENCE));
      if (L.snow) px::hline(x, 175, 3, snow);
      if (x + 38 < W + 30)
        for (int i = 0; i < 38; i++) {
          float u = i / 38.0f;
          int y = 178 + (int) (sinf(u * PI) * (5 + amp * sinf(t_s * 2 + x)));
          px::put(x + 2 + i, y, col(0xC8B890, D_FENCE));
        }
    }
    return;
  }
  for (int y = FY + 2; y < SH; y++) {
    uint16_t *row = px::buf + y * W;
    for (int x = 0; x < W; x++) {
      int sway = (int) lroundf(sinf(t_s * 9 + (x / 60) * 2.1f + y * 0.15f) * amp * sinf(((x + 48) % 60) / 60.0f * PI));
      int u = x + sway;
      if ((u + y) % 7 == 0 || (u - y + 700) % 7 == 0) row[x] = avg(row[x], wire);
    }
  }
  for (int x = 0; x < W; x++) {
    px::put(x, FY + 1, wire), px::put(x, FY + 2, dark);
    for (int k = 0; k < 3; k++)
      if ((x + k * 3) % 11 != 0) px::put(x, FY - 2 - k * 2 + ((x + k) % 23 == 0), wire);
      else px::put(x, FY - 3 - k * 2, wire);                       // barbs
    if (L.snow && hash2(x, 5) % 4) px::put(x, FY, snow);
    if (L.glaze && hash2(x, 9) % 3 == 0)                              // icicles off the top rail
      for (int j = 0; j < 1 + (int) (hash2(x, 4) % 4); j++) px::put(x, FY + 3 + j, col(0xD8ECFF, D_FENCE));
  }
  for (int x = 12; x < W; x += 60) {
    px::rect(x, FY - 2, 2, SH - FY + 2, post), px::vline(x + 2, FY - 1, SH - FY + 1, dark);
    px::line(x, FY - 2, x - 3, FY - 8, post);
    if (L.snow) px::put(x, FY - 3, snow), px::put(x + 1, FY - 3, snow);
    if (L.glaze) px::put(x, FY - 2, col(0xD8ECFF, D_FENCE));
  }
  // a sign on the wire, lifting in the gusts
  int lift = (int) lroundf(clampf(amp, 0, 1) * (sinf(t_s * 11) > 0.2f ? 1 : 0));
  px::rect(96, FY + 6 - lift, 13, 9, col(0xE8E8E0, D_FENCE));
  px::rect(97, FY + 7 - lift, 11, 2, col(0xC8342E, D_FENCE));
  px::hline(98, FY + 11 - lift, 9, dark), px::hline(98, FY + 13 - lift, 7, dark);
}

// ---- the strip ----------------------------------------------------------------------------------------------------
inline int fahr(float c) { return (int) lroundf(c * 1.8f + 32); }
inline uint16_t cat_colour(char c) {
  return c == 'V' ? px::hex(0x3CCB5A) : c == 'M' ? px::hex(0x4C8DFF) : c == 'I' ? px::hex(0xFF4A4A) : c == 'L' ? px::hex(0xE55AE0) : px::hex(0x66788C);
}
inline const char *cat_name(char c) { return c == 'V' ? "VFR" : c == 'M' ? "MVFR" : c == 'I' ? "IFR" : c == 'L' ? "LIFR" : "-"; }
inline void fit(int x, int y, const char *s, uint16_t c, int x_max = W - 3) {
  char b[48];
  int n = std::max(0, std::min((int) sizeof b - 1, (x_max - x + 1) / 6));
  snprintf(b, n + 1, "%s", s);
  px::text(x, y, b, c);
}
inline void vis_text(Field *p, char *b, size_t n) {
  if (std::isnan(p->vis)) snprintf(b, n, "VIS -");
  else if (p->vis >= 10) snprintf(b, n, "VIS 10 MI");
  else if (p->vis < 1) snprintf(b, n, "VIS %s MI", p->vis <= 0.07f ? "1/16" : p->vis < 0.19f ? "1/8" : p->vis < 0.38f ? "1/4" : p->vis < 0.63f ? "1/2" : "3/4");
  else if (p->vis == floorf(p->vis)) snprintf(b, n, "VIS %d MI", (int) p->vis);
  else snprintf(b, n, "VIS %.1f MI", p->vis);
}
inline void badge(int right, int y, char cat) {
  const char *s = cat_name(cat);
  int w = px::text_width(s) + 6;
  px::rect(right - w, y - 2, w, 11, cat_colour(cat));
  px::text(right - w + 3, y, s, px::hex(0x06101A));
}
inline void draw_strip(Field *p) {
  px::rect(0, SH, W, H - SH, px::hex(0x0A141E));
  px::hline(0, SH, W, px::hex(0x22364A));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C), amber = px::hex(0xFFC860);
  char b[96];
  int y = SH + 4, right = W - 3;
  if (!p) {
    px::text(3, y, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  badge(right, y, p->cat);
  right -= px::text_width(cat_name(p->cat)) + 6 + 6;
  if (!std::isnan(p->age)) {
    float age = p->age + (esphome::millis() - p->rx) / 60000.0f;
    if (age < 100) snprintf(b, sizeof b, "%dM", (int) age);
    else snprintf(b, sizeof b, "%dH", (int) (age / 60 + 0.5f));
    right -= px::text_width(b);
    px::text(right, y, b, age > 100 ? px::hex(0xFF8A6A) : faint);
    right -= 6;
  }
  snprintf(b, sizeof b, "%s %s", p->name.c_str(), p->icao.c_str());
  if (3 + px::text_width(b) > right) snprintf(b, sizeof b, "%s", p->name.c_str());
  fit(3, y, b, white, right);
  y += 11;
  // raw wind; the crosswind on the active runway
  px::text(3, y, p->raw_wind.c_str(), white);
  snprintf(b, sizeof b, "RWY %s XWIND %d", p->rwy.c_str(), (int) lroundf(p->xwind));
  int tw = px::text_width(b);
  if (3 + px::text_width(p->raw_wind.c_str()) + 8 > W - 3 - tw) snprintf(b, sizeof b, "XW %d", (int) lroundf(p->xwind)), tw = px::text_width(b);
  px::text(W - 3 - tw, y, b, p->xwind >= 20 ? px::hex(0xFF8A4C) : p->xwind >= 12 ? amber : dim);
  y += 9;
  vis_text(p, b, sizeof b);
  px::text(3, y, b, !std::isnan(p->vis) && p->vis < 3 ? white : dim);
  if (std::isnan(p->ceil)) snprintf(b, sizeof b, "NO CEILING");
  else snprintf(b, sizeof b, "CEILING %d FT", (int) p->ceil);
  px::text(W - 3 - px::text_width(b), y, b, !std::isnan(p->ceil) && p->ceil < 1000 ? white : dim);
  y += 9;
  int x = 3;
  if (!std::isnan(p->temp)) {
    if (!std::isnan(p->dew)) snprintf(b, sizeof b, "%d*F DEW %d", fahr(p->temp), fahr(p->dew));
    else snprintf(b, sizeof b, "%d*F", fahr(p->temp));
    px::text(x, y, b, dim);
    x += px::text_width(b) + 10;
  }
  if (!std::isnan(p->altim)) {
    snprintf(b, sizeof b, "ALT %.2f", p->altim);
    px::text(x, y, b, dim);
    x += px::text_width(b) + 10;
  }
  if (!p->text.empty() && W - 3 - px::text_width(p->text.c_str()) >= x) px::text(W - 3 - px::text_width(p->text.c_str()), y, p->text.c_str(), white);
  y += 9;
  // the forecast's next change; a real aircraft's callsign while it is on the runway
  right = W - 3;
  if (clock_ok) {
    snprintf(b, sizeof b, "%d:%02d", clock_h % 12 == 0 ? 12 : clock_h % 12, clock_m);
    right -= px::text_width(b);
    px::text(right, y, b, faint);
    right -= 6;
  }
  // whether the aircraft are real: a tab on the strip's top edge
  bool live = p->live && esphome::millis() - p->rx < 150000;
  if (live || esphome::millis() - sel_ms > 15000) {
    const char *tag = live ? "LIVE TRAFFIC" : "NO LIVE TRAFFIC DATA";
    int tw = px::text_width(tag);
    px::rect(0, SH - 10, tw + 6, 10, px::hex(0x0A141E));
    px::hline(0, SH - 10, tw + 6, px::hex(0x22364A));
    px::vline(tw + 6, SH - 10, 10, px::hex(0x22364A));
    px::text(3, SH - 8, tag, live ? px::hex(0x7FD88F) : px::hex(0xFF8A6A));
  }
  if (call_t > 0) fit(3, y, call_text, px::hex(0x8FD8FF), right);
  else if (p->below) fit(3, y, "BELOW MINIMUMS", px::hex(0xE55AE0), right);
  else fit(3, y, p->change.c_str(), amber, right);
}

// ---- the decoded report --------------------------------------------------------------------------------------------
inline void draw_report() {
  px::fill(px::hex(0x08131F));
  Field *p = selected();
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C), rule = px::hex(0x1B2C3D);
  if (!p) {
    px::text(3, 4, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  char b[48];
  snprintf(b, sizeof b, "%s %s", p->icao.c_str(), p->name.c_str());
  badge(W - 3, 4, p->cat);
  fit(3, 4, b, white, W - 12 - px::text_width(cat_name(p->cat)));
  px::hline(0, 15, W, rule);
  int y = 19;
  char last = 'o';
  for (int i = 0; i < p->ndl && y < 172; i++) {
    if (p->dk[i] != last) {
      y += 2;
      px::hline(0, y, W, rule);
      y += 4;
      px::text(3, y, "FORECAST", faint);
      y += 10;
      last = p->dk[i];
    }
    fit(3, y, p->dl[i].c_str(), i == 0 ? faint : p->dk[i] == 'f' ? dim : white);
    y += 9;
  }
  // a day either side of now, an hour a cell
  int ty = 186;
  px::hline(0, ty - 8, W, rule);
  px::text(3, ty - 3, "LAST 24 H", faint);
  px::text(W - 3 - px::text_width("NEXT 24 H"), ty - 3, "NEXT 24 H", faint);
  px::text_center(W / 2, ty - 3, "NOW", dim);
  for (int k = 0; k < 48; k++) {
    char c = k < 24 ? p->past[k] : p->ahead[k - 24];
    int x = k * 5 + (k >= 24 ? 1 : -1);
    uint16_t cc = c == 'V' || c == 'M' || c == 'I' || c == 'L' ? cat_colour(c) : px::hex(0x1B2C3D);
    px::rect(x, ty + 8, 4, k < 24 ? 14 : 10, cc);
  }
  px::vline(W / 2 - 1, ty + 5, 20, white);
  static const char *KEY[4] = {"VFR", "MVFR", "IFR", "LIFR"};
  static const char KC[4] = {'V', 'M', 'I', 'L'};
  int x = 3;
  for (int k = 0; k < 4; k++) {
    px::rect(x, 228, 5, 7, cat_colour(KC[k]));
    px::text(x + 8, 228, KEY[k], dim);
    x += 8 + px::text_width(KEY[k]) + 12;
  }
}

// ---- map ------------------------------------------------------------------------------------------------------------
static const float MAP_LAT0 = 43.55f, MAP_LON0 = -70.05f, MAP_DPP = 0.0270f;   // same view as airfield.py
static const float INS_LAT0 = 39.0f, INS_LON0 = -105.55f, INS_DPP = 0.105f;
static const int INS_CX = 36, INS_CY = 150;
inline void map_xy(const Field &p, float &x, float &y) {
  if (p.lon < -90) x = INS_CX + (p.lon - INS_LON0) * 0.77715f / INS_DPP, y = INS_CY - (p.lat - INS_LAT0) / INS_DPP;
  else x = 120 + (p.lon - MAP_LON0) * 0.72477f / MAP_DPP, y = 112 - (p.lat - MAP_LAT0) / MAP_DPP;
}
inline void build_map() {
  uint16_t *save = px::buf;
  px::buf = mapbg;
  px::fill(px::hex(0x08131F));
  uint16_t coast = px::hex(0x4F8A78), border = px::hex(0x2C4A60), box = px::hex(0x233649);
  for (int pass = 0; pass < 3; pass++) {
    if (pass == 2) {
      px::rect(INS_CX - 34, INS_CY - 28, 69, 57, px::hex(0x0B1826));
      for (int i = 0; i < 69; i++) px::put(INS_CX - 34 + i, INS_CY - 28, box), px::put(INS_CX - 34 + i, INS_CY + 28, box);
      for (int j = 0; j < 57; j++) px::put(INS_CX - 34, INS_CY - 28 + j, box), px::put(INS_CX + 34, INS_CY - 28 + j, box);
    }
    int nruns = sizeof(MAP_RUNS) / sizeof(MAP_RUNS[0]) / 3;
    for (int r = 0; r < nruns; r++) {
      int start = MAP_RUNS[r * 3], count = MAP_RUNS[r * 3 + 1], kind = MAP_RUNS[r * 3 + 2];
      if ((pass == 0 && kind != 1) || (pass == 1 && kind != 0) || (pass == 2 && kind != 2)) continue;
      int x0 = MAP_PTS[start * 2] / 8, y0 = MAP_PTS[start * 2 + 1] / 8;
      for (int i = 1; i < count; i++) {
        int x1 = MAP_PTS[(start + i) * 2] / 8, y1 = MAP_PTS[(start + i) * 2 + 1] / 8;
        px::line(x0, y0, x1, y1, kind == 0 ? coast : border);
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
  px::text(3, 3, "AIRFIELDS", dim);
  px::text(INS_CX - 31, INS_CY - 25, "COLORADO", faint);
  for (auto &p : fields) {
    float fx, fy;
    map_xy(p, fx, fy);
    int x = (int) fx, y = (int) fy;
    uint16_t c = cat_colour(p.cat);
    if (!std::isnan(p.wdir) && p.wspd > 2) {   // an arrow downwind, longer with the wind
      float to = (p.wdir + 180) * DEG, len = 7 + std::min(14.0f, p.wspd * 0.5f);
      float ex = x + sinf(to) * len, ey = y - cosf(to) * len;
      px::line(x, y, (int) ex, (int) ey, dim);
      for (float a : {to + 2.6f, to - 2.6f}) px::line((int) ex, (int) ey, (int) (ex + sinf(a) * 3), (int) (ey - cosf(a) * 3), dim);
    }
    px::disc(x, y, 4, shadow), px::disc(x, y, 3, c);
    if (p.id == sel_id)
      for (int a = 0; a < 28; a++) px::put((int) lroundf(x + cosf(a * 0.2244f) * 7), (int) lroundf(y + sinf(a * 0.2244f) * 7), white);
    const char *s = p.icao.size() == 4 ? p.icao.c_str() + 1 : p.icao.c_str();
    int tw = px::text_width(s), tx = x + 9, ty = y - 3;
    if (p.kind == 'A') tx = x - tw / 2, ty = y + 8;
    if (tx + tw > W - 2 || p.kind == 'P') tx = x - 9 - tw;
    px::text(tx + 1, ty + 1, s, shadow), px::text(tx, ty, s, white);
  }
  Field *p = selected();
  px::rect(0, H - 22, W, 22, px::hex(0x0D1925));
  px::hline(0, H - 22, W, px::hex(0x233649));
  if (p) {
    char b[64];
    badge(W - 3, H - 18, p->cat);
    fit(3, H - 19, p->name.c_str(), white, W - 12 - px::text_width(cat_name(p->cat)));
    px::text(3, H - 9, p->raw_wind.c_str(), dim);
    if (!std::isnan(p->temp)) {
      snprintf(b, sizeof b, "%d*F", fahr(p->temp));
      px::text(W - 3 - px::text_width(b), H - 9, b, dim);
    }
  }
}

// ---- data from the PC ------------------------------------------------------------------------------------------
inline float fnum(const std::string &s) { return s.empty() ? NAN : strtof(s.c_str(), nullptr); }
inline Field *find(const std::string &id) {
  for (auto &p : fields)
    if (p.id == id) return &p;
  return nullptr;
}
inline void parse_layers(Field *p, const std::string &s) {
  p->ncl = 0;
  size_t pos = 0;
  while (pos < s.size() && p->ncl < 4) {
    size_t e = s.find(',', pos);
    if (e == std::string::npos) e = s.size();
    std::string item = s.substr(pos, e - pos);
    pos = e + 1;
    size_t a = item.find(':'), b = item.find(':', a + 1);
    if (a == std::string::npos || b == std::string::npos) continue;
    Layer &l = p->cl[p->ncl++];
    l.cover = item[0], l.base = atoi(item.c_str() + a + 1);
    l.type = item.size() > b + 1 ? (item[b + 1] == 'T' ? 'T' : 'C') : 0;
  }
}
inline void select_changed() {
  update_look();
  for (auto &f : drops) f.sp = 0;
  for (auto &c : puffs) c.life = 0;
  craft.phase = 0, plow_x = -99, call_t = 0, npend = 0;
  sel_ms = esphome::millis();
  build_now();
}
inline void update(const std::string &data) {
  size_t pos = 0;
  static std::string f[40];
  bool got = false;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 40);
    if (n >= 3 && f[0] == "sky") {
      moon_phase = fnum(f[2]);
      got = true;
    } else if (n >= 37 && f[0] == "ap") {
      Field *p = find(f[1]);
      if (!p) {
        if (fields.size() >= 8) continue;
        fields.emplace_back();
        p = &fields.back();
        p->id = f[1];
      }
      p->name = f[2], p->icao = f[3], p->kind = f[4].empty() ? 'P' : f[4][0];
      p->lat = fnum(f[5]), p->lon = fnum(f[6]), p->cat = f[7].empty() ? '-' : f[7][0], p->age = fnum(f[8]);
      p->wdir = fnum(f[9]), p->wspd = nz(fnum(f[10]), 0), p->gust = fnum(f[11]), p->vis = fnum(f[12]), p->ceil = fnum(f[13]);
      p->temp = fnum(f[14]), p->dew = fnum(f[15]), p->altim = fnum(f[16]), p->precip = atoi(f[17].c_str());
      p->pint = nz(fnum(f[18]), 0), p->ts = f[19] == "1", p->fog = f[20] == "1", p->snow = f[21] == "1", p->rwy = f[22];
      p->rwy_hdg = nz(fnum(f[23]), 270), p->cam = nz(fnum(f[24]), 0), p->headwind = nz(fnum(f[25]), 0), p->xwind = nz(fnum(f[26]), 0);
      p->below = f[27] == "1", p->oneway = f[28] == "1", p->live = f[29] == "1";
      p->sun_el = fnum(f[30]), p->sun_az = fnum(f[31]), p->moon_el = fnum(f[32]), p->moon_az = fnum(f[33]);
      p->month = atoi(f[35].c_str()), p->raw_wind = f[36], p->change = n > 37 ? f[37] : "", p->text = n > 38 ? f[38] : "";
      p->ndl = 0;
      p->rx = esphome::millis();
      got = true;
    } else if (n >= 2 && f[0] == "cl") {
      Field *p = find(f[1]);
      if (p) parse_layers(p, n > 2 ? f[2] : "");
    } else if (n >= 4 && f[0] == "tl") {
      Field *p = find(f[1]);
      if (p) snprintf(p->past, sizeof p->past, "%s", f[2].c_str()), snprintf(p->ahead, sizeof p->ahead, "%s", f[3].c_str());
    } else if (n >= 4 && f[0] == "dl") {
      Field *p = find(f[1]);
      if (p && p->ndl < 16) p->dk[p->ndl] = f[2].empty() ? 'o' : f[2][0], p->dl[p->ndl++] = f[3];
    } else if (n >= 3 && f[0] == "ev") {
      if (f[1] == sel_id && !f[2].empty() && npend < 4) {
        Pending &m = pend[npend++];
        m.kind = f[2][0], m.shape = n > 5 && !f[5].empty() ? f[5][0] : 0;
        snprintf(m.call, sizeof m.call, "%s", n > 3 ? f[3].c_str() : "");
        snprintf(m.type, sizeof m.type, "%s", n > 4 ? f[4].c_str() : "");
        snprintf(m.rwy, sizeof m.rwy, "%s", n > 6 ? f[6].c_str() : "");
      }
    }
  }
  if (!got) return;
  bool first = rx_ms == 0;
  rx_ms = esphome::millis();
  Field *p = selected();
  if (first || (p && p->rx == rx_ms)) {
    Look was = look;
    update_look();
    if (first || was.kind != look.kind || was.dir != look.dir || was.snow != look.snow || was.night != look.night ||
        was.deck_y != look.deck_y || was.lights != look.lights)
      build_now();
  }
}
inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

inline void select_step(int d) {
  if (fields.empty()) return;
  int i = 0, n = (int) fields.size();
  for (int k = 0; k < n; k++)
    if (fields[k].id == sel_id) i = k;
  sel_id = fields[(i + d + n) % n].id;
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
    for (auto &p : fields) {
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
  if (rx_ms && now - rx_ms > 3600000) fields.clear(), rx_ms = 0, select_changed();
  Field *p = selected();
  // gusts come and go: a slow swell with sharper peaks
  float g = sinf(t_s * 0.61f) * 0.5f + sinf(t_s * 1.37f + 1) * 0.3f + sinf(t_s * 3.1f) * 0.2f;
  gust_now = clampf(g * 1.3f, 0, 1);
  if (call_t > 0) call_t -= dt;
  if (view == 2) {
    draw_map();
  } else if (view == 1) {
    draw_report();
  } else {
    if (frame_no % 25 == 0 && part == 0) update_look();
    cloud_x += dt * (0.5f + look.wind * 0.10f) * (look.fx >= 0 ? -1 : 1);
    scene_step();
    memcpy(px::buf, scene, W * SH * 2);
    field_lights();
    draw_vehicles(dt);
    step_traffic(dt);
    draw_traffic();
    draw_windsock();
    draw_details();
    weather(dt);
    draw_fence();
    draw_strip(p);
  }
  px::present();
  uint32_t us = esphome::micros() - t0;
  stat_us += us, stat_n++;
  if (us > stat_max) stat_max = us;
  if (now - stat_at > 60000) {
    if (stat_n) ESP_LOGI("airfield", "frame avg %u us, max %u us (%u frames)", (unsigned) (stat_us / stat_n), (unsigned) stat_max, (unsigned) stat_n);
    stat_us = stat_max = stat_n = 0;
    stat_at = now;
  }
}

}  // namespace airfield

#pragma GCC pop_options
