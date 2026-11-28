// Moosehead: the view across Moosehead Lake from Rockwood, Maine to Mount Kineo, drawn from live readings.
// Still camera. Mount Kineo's long slope and cliff, the pine island beside it, far hills, the lake, and a
// foreground that depends on the viewpoint. The sky, light, clouds, low cloud on Kineo, fog, rain and snow
// follow the real weather and the real sun and moon; the wind sets the water (glass with reflections,
// ripples, whitecaps) and flies the flags; the season sets the foliage, the snow and the ice; and what is
// out on the lake (loons, a moose at dawn, pontoon boats, the Kineo shuttle, the float plane, anglers,
// snowmobiles, ice shacks, a groomer, northern lights, fireworks on the Fourth) follows the date, the hour
// and the weather, decided by the companion.
// Touch: swipe sideways for the next viewpoint (Dock, Lawn, Float plane); swipe up for the lake map, down to
// leave it; tap for the next strip page (weather, level, flows, sun and moon, season, sky); tap the plane, a boat, the
// moose or a loon for its name.
// Drawn at 160x160, shown at 3x through pixels.h (no LVGL). Lake outline in moosehead_map.h (OpenStreetMap,
// ODbL). Data from companion/sensecap/moosehead.py through the set_moosehead action (tab-separated):
//   sky   sun_el sun_az moon_el moon_az moon_phase unix_time
//   now   day_of_year month day minute_of_day sunrise_min sunset_min
//   wx    temp_c wind_ms gust_ms wind_dir cloud low mid high vis_m precip_mm snowfall_cm snow_depth_m wcode
//         ceiling_m rain_3h_mm snow_24h_cm
//   lake  state(O F I B) ice_cm ice_frac water_c level_ft full_ft east_cfs west_cfs moose_cfs
//   life  loons moose pontoons shuttle plane anglers sleds shacks groomer fireworks aurora stars milky_way
//         leaf colour kp
//   txt   ice_line season_line foliage_word
#pragma once

#define PX_W 160
#define PX_H 160
#define PX_SCALE 3
#include "pixels.h"
#include "moosehead_map.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#if __has_include("esphome/core/log.h")
#include "esphome/core/log.h"
#define MOOSE_LOG 1
#endif

// The water is the hot loop: build this file at -O2 (ESPHome builds at -Os).
#pragma GCC push_options
#pragma GCC optimize("O2")

namespace moosehead {

static_assert(px::W == 160 && px::H == 160, "moosehead.h must be included before pixels.h");

static const int W = 160, H = 160, STRIP_Y = 138, WY1 = 137;
static const float PI = 3.14159265f, DEG = 0.017453293f;
static const float AZ0 = 62.0f;        // compass bearing of the island, from Rockwood
static const float DEG_PER_U = 34.0f;  // one scene unit of width, in degrees
static const float KINEO_M = 232.0f;   // summit above the lake

// A viewpoint: horizon row, the screen x of scene u = 0 (the island's left end) and pixels per unit.
struct View {
  int hz, cx;
  float z;
  const char *name;
};
static constexpr View VIEWS[3] = {{76, 84, 150.0f, "DOCK"}, {68, 108, 160.0f, "LAWN"}, {72, 46, 112.0f, "FLOAT PLANE"}};
inline int view_i = 0;
inline bool map_open = false;
inline int page = 0;
static const int PAGES = 6;

// ---- data ---------------------------------------------------------------------------------------
struct Data {
  float sun_el = 38, sun_az = 215, moon_el = -30, moon_az = 0, moon_phase = 0.5f;
  int yday = 200, month = 7, day = 19, minute = 840, rise = -1, set = -1;
  float temp = NAN, wind = 3.0f, gust = NAN, wdir = 315, cloud = 35, low = 0, mid = 0, high = 0, vis = 30000;
  float precip = 0, snowfall = 0, snow_depth = 0, wcode = 1, ceil = NAN, rain3 = 0, snow24 = 0;
  char ice_state = 'O';
  float ice_cm = 0, ice_frac = 0, water_c = NAN, level = NAN, full = 1029, east = NAN, west = NAN, moose_cfs = NAN;
  int loons = 0, moose = 0, pontoons = 0, shuttle = 0, plane = 1, anglers = 0, sleds = 0, shacks = 0, groomer = 0;
  int fireworks = 0, aurora = 0, stars = 0, milky = 0;
  float leaf = 1, colour = 0, kp = NAN;
  std::string ice_line, season, foliage;
};
inline Data D;
inline bool have_data = false, clock_ok = false;
inline int clock_h = 0, clock_m = 0;
inline uint32_t rx_ms = 0;

// ---- buffers (PSRAM) ------------------------------------------------------------------------------
inline uint8_t *tile = nullptr;        // 128x128 tileable noise
inline uint8_t cover_q[101];           // tile value under which k % of the tile lies
inline uint16_t *bg = nullptr, *bg_back = nullptr;   // sky and far land, rows above the horizon
inline uint16_t *fg = nullptr;         // foreground of the viewpoint, 0 = clear
inline uint16_t *mapbg = nullptr;
inline uint8_t *mapdist = nullptr;     // map: 0 land, else distance from shore in px
inline int16_t landtop[W], landtop_back[W];
inline bool bg_dirty = true, fg_dirty = true, map_dirty = true;
inline int bg_step = 0, bg_wait = 0;
inline uint32_t last_ms = 0, frame_no = 0;
inline float t_s = 0, cloud_off = 0;

// ---- helpers --------------------------------------------------------------------------------------
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float smooth(float a, float b, float v) {
  float t = clampf((v - a) / (b - a), 0, 1);
  return t * t * (3 - 2 * t);
}
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float nz(float v, float d) { return std::isnan(v) ? d : v; }
inline uint16_t rgbi(int r, int g, int b) {
  return px::rgb(r < 0 ? 0 : (r > 255 ? 255 : r), g < 0 ? 0 : (g > 255 ? 255 : g), b < 0 ? 0 : (b > 255 ? 255 : b));
}
inline uint32_t hash2(int a, int b) {
  uint32_t h = (uint32_t) a * 374761393u + (uint32_t) b * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
inline float hashf(int a, int b) { return (hash2(a, b) & 0xFFFF) / 65536.0f; }
inline int T(int x, int y) { return tile[((y & 127) << 7) | (x & 127)]; }
// a + (b - a) * t / 32 on RGB565
inline uint16_t blend(uint16_t a, uint16_t b, int t) {
  uint32_t x = (a | ((uint32_t) a << 16)) & 0x07E0F81F, y = (b | ((uint32_t) b << 16)) & 0x07E0F81F;
  uint32_t r = (x + (((y - x) * (uint32_t) t) >> 5)) & 0x07E0F81F;
  return (uint16_t) (r | (r >> 16));
}
inline float wrap180(float d) {
  while (d > 180) d -= 360;
  while (d < -180) d += 360;
  return d;
}
inline void tri(float ax, float ay, float bx, float by, float cx, float cy, uint16_t c) {
  int x0 = std::max(0, (int) floorf(std::min(ax, std::min(bx, cx)))), x1 = std::min(W - 1, (int) ceilf(std::max(ax, std::max(bx, cx))));
  int y0 = std::max(0, (int) floorf(std::min(ay, std::min(by, cy)))), y1 = std::min(H - 1, (int) ceilf(std::max(ay, std::max(by, cy))));
  float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
  if (area == 0) return;
  float s = area < 0 ? -1.0f : 1.0f;
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float px_ = x + 0.5f, py_ = y + 0.5f;
      float w0 = ((bx - ax) * (py_ - ay) - (by - ay) * (px_ - ax)) * s;
      float w1 = ((cx - bx) * (py_ - by) - (cy - by) * (px_ - bx)) * s;
      float w2 = ((ax - cx) * (py_ - cy) - (ay - cy) * (px_ - cx)) * s;
      if (w0 >= 0 && w1 >= 0 && w2 >= 0) px::buf[y * W + x] = c;
    }
}
inline void quad(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy, uint16_t c) {
  tri(ax, ay, bx, by, cx, cy, c);
  tri(ax, ay, cx, cy, dx, dy, c);
}
inline void thick(int x0, int y0, int x1, int y1, uint16_t c) {
  px::line(x0, y0, x1, y1, c);
  if (abs(x1 - x0) > abs(y1 - y0)) px::line(x0, y0 + 1, x1, y1 + 1, c);
  else px::line(x0 + 1, y0, x1 + 1, y1, c);
}

inline bool make_tile() {
  static const int per[4] = {32, 16, 8, 4}, wt[4] = {8, 4, 2, 1};
  int lo = 1 << 30, hi = 0;
  int *acc = (int *) heap_caps_malloc(128 * 128 * sizeof(int), MALLOC_CAP_SPIRAM);
  if (!acc) return false;
  for (int y = 0; y < 128; y++)
    for (int x = 0; x < 128; x++) {
      float v = 0;
      for (int o = 0; o < 4; o++) {
        int p = per[o], n = 128 / p, gx = x / p, gy = y / p;
        float fx = (x % p) / (float) p, fy = (y % p) / (float) p;
        fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
        float a = hashf(gx % n + o * 97, gy % n), b = hashf((gx + 1) % n + o * 97, gy % n);
        float c = hashf(gx % n + o * 97, (gy + 1) % n), d = hashf((gx + 1) % n + o * 97, (gy + 1) % n);
        v += wt[o] * lerp(lerp(a, b, fx), lerp(c, d, fx), fy);
      }
      int iv = (int) (v * 1000);
      acc[y * 128 + x] = iv;
      lo = std::min(lo, iv), hi = std::max(hi, iv);
    }
  int hist[256] = {0};
  for (int i = 0; i < 128 * 128; i++) {
    tile[i] = (uint8_t) ((acc[i] - lo) * 255 / (hi - lo));
    hist[tile[i]]++;
  }
  free(acc);
  int run = 0, k = 0;
  for (int v = 0; v < 256 && k <= 100; v++) {
    run += hist[v];
    while (k <= 100 && run * 100 >= k * 128 * 128) cover_q[k++] = (uint8_t) v;
  }
  while (k <= 100) cover_q[k++] = 255;
  return true;
}

// ---- the look, from the readings ------------------------------------------------------------------
struct Look {
  int LR = 256, LG = 256, LB = 256;             // light on the land
  int zen[3] = {26, 86, 190}, hor[3] = {112, 170, 232};
  int cl_lit[3] = {255, 255, 255}, cl_sh[3] = {165, 180, 205};
  int fogc[3] = {200, 205, 210};
  int haze_i = 0, haze_k = 30, haze_s = 70, haze_h = 130;   // island, Kineo, far shore, far hills (0-256)
  uint16_t deep = 0, fog565 = 0, white = 0xFFFF;
  float dl = 1, ov = 0, sd = 0, night = 0, moonlight = 0, fog = 0, tw = 0;
  bool wet = false, raining = false, snowing = false, ice = false;
  int amp = 60;                                  // wave amplitude 0-256
  float windx = 0.5f;                            // wind along the screen, -1 left .. 1 right
};
inline Look L;

struct Key {
  float el;
  uint8_t z[3], h[3];
};
static const Key SKYK[] = {
    {-18, {9, 14, 34}, {22, 32, 62}},        {-10, {18, 28, 60}, {50, 58, 96}},
    {-5.5f, {84, 102, 160}, {186, 158, 180}}, {-2.5f, {136, 158, 208}, {226, 188, 198}},
    {0.5f, {112, 152, 216}, {240, 206, 184}}, {8, {52, 112, 206}, {150, 196, 236}},
    {25, {26, 86, 190}, {112, 170, 232}},
};

inline uint16_t lit(int r, int g, int b, int haze = 0) {
  r = r * L.LR >> 8, g = g * L.LG >> 8, b = b * L.LB >> 8;
  if (haze) r += (L.fogc[0] - r) * haze >> 8, g += (L.fogc[1] - g) * haze >> 8, b += (L.fogc[2] - b) * haze >> 8;
  uint16_t c = rgbi(r, g, b);
  return c ? c : 0x0841;
}

inline void update_look() {
  float el = D.sun_el;
  int n = sizeof(SKYK) / sizeof(SKYK[0]), i = 0;
  while (i < n - 2 && el > SKYK[i + 1].el) i++;
  float t = clampf((el - SKYK[i].el) / (SKYK[i + 1].el - SKYK[i].el), 0, 1);
  for (int c = 0; c < 3; c++) {
    L.zen[c] = (int) lerp(SKYK[i].z[c], SKYK[i + 1].z[c], t);
    L.hor[c] = (int) lerp(SKYK[i].h[c], SKYK[i + 1].h[c], t);
  }
  // the sun's side of the sky is orange at twilight, the far side pink
  float sunside = clampf(1 - fabsf(wrap180(D.sun_az - AZ0)) / 80, 0, 1);
  float tw = smooth(-9, -3, el) * (1 - smooth(1, 8, el));
  L.tw = tw;
  static const int WARM[3] = {252, 170, 104};
  for (int c = 0; c < 3; c++) L.hor[c] = (int) lerp(L.hor[c], WARM[c], sunside * tw * 0.8f);
  bool wetcode = D.wcode >= 51;
  L.snowing = D.snowfall > 0 || (D.wcode >= 71 && D.wcode <= 77) || D.wcode == 85 || D.wcode == 86;
  L.raining = !L.snowing && (D.precip > 0.02f || (wetcode && D.wcode != 45 && D.wcode != 48 && D.wcode < 71) || D.wcode >= 80);
  L.ov = clampf(smooth(55, 100, D.cloud) + (L.raining || L.snowing ? 0.3f : 0), 0, 1);
  L.dl = smooth(-7, 12, el);
  L.night = 1 - smooth(-12, -4, el);
  L.moonlight = D.moon_el > 0 ? sinf(D.moon_el * DEG) * powf(1 - fabsf(D.moon_phase - 0.5f) * 2, 1.5f) * (1 - 0.7f * L.ov) : 0;
  float glow = 0.26f + 0.74f * L.dl + 0.05f * L.moonlight;      // an overcast night still shows its shapes
  static const int GZ[3] = {112, 118, 130}, GH[3] = {168, 172, 178};
  for (int c = 0; c < 3; c++) {
    L.zen[c] = (int) lerp(L.zen[c], GZ[c] * glow, L.ov * 0.94f);
    L.hor[c] = (int) lerp(L.hor[c], GH[c] * glow, L.ov * 0.94f);
  }
  // light on the land: silhouettes at dusk, blue at night, warm when the sun is low
  float base = 0.14f + 0.86f * L.dl + 0.10f * L.moonlight * (1 - L.dl);
  float warm = smooth(-1, 3, el) * (1 - smooth(6, 16, el)) * (1 - L.ov);
  float cold = 1 - smooth(-6, 3, el);
  float tr = lerp(1, 1.10f, warm) * lerp(1, 0.70f, cold), tg = lerp(1, 0.98f, warm) * lerp(1, 0.84f, cold);
  float tb = lerp(1, 0.82f, warm) * lerp(1, 1.14f, cold);
  float dim = base * (1 - 0.28f * L.ov * L.dl);
  L.LR = (int) (256 * dim * tr), L.LG = (int) (256 * dim * tg), L.LB = (int) (256 * dim * tb);
  // clouds
  float clf = 0.20f + 0.80f * smooth(-9, 5, el) + 0.06f * L.moonlight;
  static const int CW[3] = {255, 255, 255}, CG[3] = {186, 190, 196}, CS[3] = {160, 176, 204}, CSG[3] = {112, 118, 128};
  for (int c = 0; c < 3; c++) {
    float lt = lerp(lerp(CW[c], L.hor[c] / clf, tw * 0.55f), CG[c], L.ov);
    float sh = lerp(lerp(CS[c], (L.zen[c] * 0.7f + 30) / clf, tw * 0.7f), CSG[c], L.ov);
    L.cl_lit[c] = (int) clampf(lt * clf, 0, 255), L.cl_sh[c] = (int) clampf(sh * clf, 0, 255);
  }
  // air
  float vis_km = clampf(nz(D.vis, 30000) / 1000, 0.15f, 60);
  auto hz = [&](float km, float least) { return (int) (256 * std::max(least, 1 - expf(-1.1f * km / vis_km))); };
  L.haze_i = hz(0.7f, 0.0f), L.haze_k = hz(2.8f, 0.10f), L.haze_s = hz(6, 0.24f), L.haze_h = hz(18, 0.5f);
  L.fog = 1 - smooth(0.6f, 5.0f, vis_km);
  for (int c = 0; c < 3; c++) L.fogc[c] = (int) lerp(L.hor[c], GH[c] * glow, std::max(L.fog, L.ov * 0.5f));
  L.fog565 = rgbi(L.fogc[0], L.fogc[1], L.fogc[2]);
  L.deep = rgbi((int) (L.zen[0] * 0.24f + 3 * base), (int) (L.zen[1] * 0.25f + 9 * base), (int) (L.zen[2] * 0.30f + 22 * base));
  L.sd = smooth(0.0f, 0.22f, nz(D.snow_depth, 0));
  L.wet = L.raining || (D.rain3 > 0.3f && nz(D.temp, 10) > 0.5f);
  L.ice = D.ice_state != 'O' && D.ice_frac > 0.02f;
  L.amp = (int) (8 + 248 * smooth(0.2f, 6.5f, D.wind));
  L.windx = sinf((D.wdir + 180 - AZ0) * DEG);
  L.white = lit(236, 242, 250);
}

// ---- the far scene --------------------------------------------------------------------------------
// Mount Kineo seen from Rockwood: scene units across (u), height in the same units.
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
inline float hills_h(float u) {
  float a = (u - 0.42f) / 0.055f, b = (u - 0.80f) / 0.22f, c = (u + 2.0f) / 0.5f;
  return 0.010f + 0.036f * expf(-a * a) + 0.020f * expf(-b * b) + 0.022f * expf(-c * c) + 0.006f * sinf(u * 9) * sinf(u * 4.3f);
}
struct Pine {
  float u, h;
};
static const Pine PINES[] = {{0.258f, 0.128f}, {0.060f, 0.082f}, {0.090f, 0.132f}, {0.226f, 0.158f}, {0.146f, 0.120f},
                             {0.118f, 0.166f}, {0.192f, 0.176f}, {0.168f, 0.142f}, {0.276f, 0.086f}, {0.034f, 0.066f}};

inline void lput(int x, int y, uint16_t c) {
  if (x < 0 || x >= W || y < 0 || y >= H) return;
  px::buf[y * W + x] = c;
  if (y < landtop_back[x]) landtop_back[x] = y;
}
static const int AUT[3][3] = {{206, 112, 38}, {170, 58, 40}, {220, 172, 52}};   // orange, red, gold

// hardwood leaf colour for a clump, by season; shade 0 dark .. 2 light
inline void leaf_rgb(uint32_t clump, int shade, int &r, int &g, int &b) {
  static const int GRN[3][3] = {{30, 72, 32}, {54, 106, 42}, {98, 148, 58}};
  r = GRN[shade][0], g = GRN[shade][1], b = GRN[shade][2];
  if (D.colour > 0 && (int) (clump & 255) < D.colour * 255) {
    const int *a = AUT[(clump >> 8) % 3];
    float k = shade == 0 ? 0.62f : (shade == 1 ? 0.86f : 1.08f);
    r = (int) (a[0] * k), g = (int) (a[1] * k), b = (int) (a[2] * k);
  } else if (D.colour == 0 && D.leaf < 1) {   // spring
    r += 34, g += 30, b += 6;
  }
}

inline void draw_pine(int xc, int yb, int hp, int seed, int haze) {
  // a white pine: bare trunk below, plumes of branches in uneven tiers above
  int n = hp * 78 / 100;
  float maxhw = std::max(1.5f, hp * 0.19f);
  uint16_t dark = lit(14, 40, 28, haze), mid = lit(26, 60, 38, haze), light = lit(46, 90, 52, haze);
  uint16_t snow = lit(232, 238, 246, haze), trunk = lit(48, 38, 32, haze);
  for (int y = yb - hp + n - 1; y < yb; y++) lput(xc, y, trunk);
  for (int r = 0; r < n; r++) {
    int y = yb - hp + r;
    uint32_t h = hash2(seed, r / 2);
    float f = r / (float) n;
    float env = maxhw * (0.22f + 0.78f * sinf(clampf(f * 1.3f, 0, 1) * PI / 2)) * (f > 0.8f ? 0.7f : 1.0f);
    bool plume = ((r + seed) % 3) != 0;                 // every third row is a gap between tiers
    float hw = plume ? env * (0.62f + 0.38f * ((h >> 2 & 7) / 7.0f)) : env * 0.28f;
    int off = plume && hw > 1.5f ? (int) (h & 3) - 1 : 0;
    if (off > 1) off = 0;
    int x0 = xc - (int) (hw + 0.5f) + off, x1 = xc + (int) (hw + 0.5f) + off;
    for (int x = x0; x <= x1; x++) {
      uint32_t hp_ = hash2(x + seed * 13, y);
      uint16_t c = (x == x0 && plume) || (hp_ & 7) == 0 ? light : ((hp_ & 3) == 1 ? mid : dark);
      if (L.sd > 0 && plume && ((r + seed) % 3) == 1 && (hp_ >> 4 & 255) < L.sd * 210) c = snow;
      lput(x, y, c);
    }
  }
}

// Everything above the waterline beyond the near water: hills, far shore, Kineo, low cloud, the island.
inline void draw_far(const View &v) {
  int hz = v.hz;
  float z = v.z;
  uint16_t rock_dark = lit(84, 78, 74, L.haze_k);
  for (int x = 0; x < W; x++) {
    float u = (x - v.cx) / z;
    // far hills
    int hh = (int) (hills_h(u) * z + 0.5f);
    uint16_t hc = lit(lerp(52, 200, L.sd * 0.5f), lerp(76, 210, L.sd * 0.5f), lerp(92, 222, L.sd * 0.5f), L.haze_h);
    for (int y = hz - hh; y < hz; y++) lput(x, y, hc);
    // far shore tree line
    int sh = (int) ((0.011f + 0.006f * hashf((int) floorf(u * 60), 5) + 0.004f * sinf(u * 21)) * z + 0.5f);
    for (int y = hz - sh; y < hz; y++) lput(x, y, lit(30, 58, 42, L.haze_s));
    // Kineo
    float kh = kineo_h(u) * z;
    int ih = (int) (kh + 0.5f);
    for (int r = 0; r < ih; r++) {
      int y = hz - ih + r;
      float f = r / kh, up = (kh - r) / z;     // 0 at the top; height above the water in units
      uint32_t hp_ = hash2(x * 7 + view_i, y);
      int cr, cg, cb;
      bool cliff = u > -0.128f && u < -0.066f && f > 0.04f && f < 0.66f && (hash2((int) floorf(u * 400), (int) (up * 90)) & 7) > 1;
      if (cliff) {
        int s = (int) (hash2((int) floorf(u * 420), 3) & 31) - 12 + (int) (hp_ & 15) - 8;
        cr = 132 + s, cg = 122 + s, cb = 112 + s;
        if ((hp_ >> 6 & 7) == 0) cr -= 40, cg -= 36, cb -= 34;
        if (L.sd > 0 && (hp_ >> 9 & 7) < 2) cr = 220, cg = 226, cb = 236;
      } else {
        uint32_t cell = hash2((int) floorf(u * 64), (int) (up * 110));
        bool hard = (int) (cell & 255) < (f > 0.45f ? 150 : 64) && !(u > -0.14f && f < 0.7f);
        int shade = (hp_ & 3) == 0 ? 2 : ((hp_ & 3) == 1 ? 0 : 1);
        if (r <= 1 && (hp_ & 4)) shade = 2;
        if (!hard) {
          static const int CON[3][3] = {{20, 50, 34}, {28, 64, 40}, {42, 84, 50}};
          cr = CON[shade][0], cg = CON[shade][1], cb = CON[shade][2];
          if (L.sd > 0 && (hp_ >> 5 & 255) < L.sd * 56) cr = 214, cg = 222, cb = 234;
        } else if (D.leaf > 0.05f && (int) (hp_ >> 12 & 255) < D.leaf * 255 + 40) {
          leaf_rgb(cell >> 8, shade, cr, cg, cb);
          cr = cr * 7 / 8, cg = cg * 7 / 8, cb = cb * 7 / 8;
        } else {
          cr = 76 + shade * 8, cg = 66 + shade * 8, cb = 64 + shade * 8;
          if (L.sd > 0 && (hp_ >> 5 & 255) < L.sd * 150) cr = 224, cg = 230, cb = 240;
        }
      }
      lput(x, y, lit(cr, cg, cb, L.haze_k));
    }
    if (ih > 2 && (x & 3) == 0) lput(x, hz - 1, rock_dark);
  }
  // camp lights on the far shore after dark (drawn before the low cloud so fog softens them)
  if (D.sun_el < -2.5f) {
    static const float LIGHTS[] = {-0.62f, -0.47f, -0.41f, 0.36f, 0.47f, 0.52f, 0.68f, 0.81f, 0.95f, 1.12f, -1.3f};
    for (unsigned i = 0; i < sizeof(LIGHTS) / sizeof(LIGHTS[0]); i++) {
      int x = v.cx + (int) lroundf(LIGHTS[i] * z);
      if (x < 1 || x >= W - 1) continue;
      int k = 256 - (LIGHTS[i] < 0.2f ? L.haze_k : L.haze_s);
      uint16_t c = rgbi(255 * k >> 8, (hash2(i, 9) & 1 ? 190 : 214) * k >> 8, 120 * k >> 8);
      px::buf[(hz - 2) * W + x] = blend(px::buf[(hz - 2) * W + x], c, 30);
      px::add_light(x - 1, hz - 2, 50 * k >> 8, 34 * k >> 8, 12 * k >> 8);
      px::add_light(x + 1, hz - 2, 50 * k >> 8, 34 * k >> 8, 12 * k >> 8);
    }
  }
  // low cloud on Kineo
  if (!std::isnan(D.ceil) && D.ceil < KINEO_M * 1.25f) {
    float yc = hz - D.ceil / KINEO_M * 0.14f * z;
    uint16_t cc = rgbi((L.cl_lit[0] + L.cl_sh[0]) / 2, (L.cl_lit[1] + L.cl_sh[1]) / 2, (L.cl_lit[2] + L.cl_sh[2]) / 2);
    for (int x = 0; x < W; x++) {
      float edge = yc + (T(x * 2 + (int) cloud_off, 9) - 128) / 22.0f + (T(x * 5, 40) - 128) / 60.0f;
      int y1 = std::min(hz - 1, (int) edge + 5);
      for (int y = 0; y <= y1; y++) {
        int a = (int) ((edge + 5 - y) * 6.5f);
        if (a <= 0) continue;
        px::buf[y * W + x] = blend(px::buf[y * W + x], cc, a > 31 ? 31 : a);
      }
    }
  }
  // the island: rock, brush, white pines
  int ix0 = v.cx + (int) (0.012f * z), ix1 = v.cx + (int) (0.288f * z);
  uint16_t rock = lit(lerp(126, 226, L.sd), lerp(120, 232, L.sd), lerp(112, 240, L.sd), L.haze_i), rock2 = lit(78, 74, 70, L.haze_i);
  for (int x = ix0; x <= ix1; x++) {
    float f = (x - ix0) / (float) (ix1 - ix0);
    // At the last column sinf(float(PI)) rounds slightly below zero.
    float e = clampf(sinf(f * PI), 0.0f, 1.0f);
    float bh = (0.016f + 0.034f * powf(e, 0.6f) + 0.014f * hashf(x / 2, 7)) * z;
    if (f < 0.3f) bh *= 0.9f + 0.6f * f;
    int ih = (int) clampf(bh + 0.5f, 0.0f, (float) v.hz);
    for (int r = 0; r < ih; r++) {
      int y = v.hz - 1 - ih + r;
      uint32_t hp_ = hash2(x * 3, y * 5 + 1);
      int cr, cg, cb, shade = (hp_ & 3) == 0 ? 2 : ((hp_ & 3) == 1 ? 1 : 0);
      bool hard = f < 0.26f || (hash2(x / 3, 77) & 3) == 0;
      if (hard && D.leaf > 0.05f && (int) (hp_ >> 12 & 255) < D.leaf * 255 + 30) leaf_rgb(hash2(x / 3, y / 3), shade, cr, cg, cb);
      else if (hard) cr = 80 + shade * 10, cg = 72 + shade * 9, cb = 66 + shade * 8;
      else cr = 20 + shade * 9, cg = 48 + shade * 14, cb = 32 + shade * 7;
      if (L.sd > 0 && (hp_ >> 5 & 255) < L.sd * 110) cr = 226, cg = 232, cb = 242;
      lput(x, y, lit(cr, cg, cb, L.haze_i));
    }
    lput(x, v.hz - 1, (hash2(x, 4) & 3) ? rock : rock2);
    if (hash2(x / 2, 3) & 1) lput(x, v.hz - 2, (hash2(x, 3) & 1) ? rock : rock2);
  }
  for (unsigned i = 0; i < sizeof(PINES) / sizeof(PINES[0]); i++)
    draw_pine(v.cx + (int) lroundf(PINES[i].u * z), v.hz - 1, (int) (PINES[i].h * z + 0.5f), 31 + i, L.haze_i);
}

// ---- sky ------------------------------------------------------------------------------------------
inline bool sky_xy(const View &v, float el, float az, int &x, int &y) {
  float d = wrap180(az - AZ0);
  x = v.cx + (int) lroundf(d / DEG_PER_U * v.z);
  y = v.hz - (int) lroundf(el / DEG_PER_U * v.z);
  return fabsf(d) < 120;
}

inline void build_sky_rows(const View &v, uint16_t *dst, int ya, int yb) {
  int hz = v.hz;
  int thr = cover_q[100 - (int) clampf(D.cloud, 0, 100)];
  bool clouds = D.cloud > 1;
  int sx, sy;
  bool sun_on = sky_xy(v, D.sun_el, D.sun_az, sx, sy) && D.sun_el > -8;
  float star_k = D.stars / 100.0f;
  int coff = (int) cloud_off;
  float soft = 3.0f + 5.0f * L.ov;           // cloud edge softness in tile units
  for (int y = ya; y < yb; y++) {
    float t = powf(y / (float) (hz - 1), 1.3f + 0.9f * L.tw * (1 - L.ov));
    int br = (int) lerp(L.zen[0], L.hor[0], t), bgc = (int) lerp(L.zen[1], L.hor[1], t), bb = (int) lerp(L.zen[2], L.hor[2], t);
    int vv = hz - y;
    int q = 2400 / (vv + 14);
    for (int x = 0; x < W; x++) {
      int r = br, g = bgc, b = bb;
      if (sun_on) {
        int dx = x - sx, dy = y - sy, d2 = dx * dx + dy * dy;
        int gl = (int) (5200 * (0.25f + 0.75f * L.dl) * (1 - L.ov)) / (d2 + 26);
        if (D.sun_el > -1.5f && d2 <= 10) gl = 255;
        r += gl, g += gl * 7 / 8, b += gl * 5 / 8;
      }
      float ca = 0;
      int dens = 0;
      if (clouds) {
        dens = T(((x - 80) * q >> 5) + coff, q * 2 + (coff >> 2));
        ca = clampf((dens - thr) / soft, 0, 1);
      }
      if (star_k > 0 && ca < 0.5f) {
        uint32_t h = hash2(x + view_i * 211, y);
        if ((h & 1023) < 14) {
          int s = (int) ((90 + (h >> 10 & 127)) * star_k * (0.5f + 0.5f * hashf(x + (int) (t_s * 3), y)));
          r += s, g += s, b += s + 10;
        }
        if (D.milky) {
          float band = (x - 46 - (hz - y) * 0.75f) / 15.0f;
          float m = expf(-band * band) * (0.45f + T(x * 3, y * 3) / 255.0f);
          int s = (int) (m * 26 * star_k);
          r += s, g += s, b += s + s / 3;
          if ((h >> 18 & 255) < m * 26) r += 60, g += 60, b += 66;
        }
      }
      if (ca > 0) {
        float sh = clampf((dens - thr - 14) / 60.0f, 0, 1);
        sh = std::max(sh * 0.5f, clampf((T(((x - 80) * q >> 5) + coff, q * 2 + (coff >> 2) - 7) - thr) / 34.0f, 0, 1));
        int cr = (int) lerp(L.cl_lit[0], L.cl_sh[0], sh), cg = (int) lerp(L.cl_lit[1], L.cl_sh[1], sh), cb = (int) lerp(L.cl_lit[2], L.cl_sh[2], sh);
        float far = clampf((12 - vv) / 16.0f, 0, 0.6f);   // distant clouds fade into the horizon
        cr = (int) lerp(cr, L.hor[0], far), cg = (int) lerp(cg, L.hor[1], far), cb = (int) lerp(cb, L.hor[2], far);
        r = (int) lerp(r, cr, ca), g = (int) lerp(g, cg, ca), b = (int) lerp(b, cb, ca);
      }
      dst[y * W + x] = rgbi(r, g, b);
    }
  }
}

inline void draw_moon(const View &v) {
  int mx, my;
  if (D.moon_el < -1 || !sky_xy(v, D.moon_el, D.moon_az, mx, my)) return;
  float k = 0.35f + 0.65f * (1 - L.dl);
  uint16_t lite = rgbi((int) (236 * k + L.zen[0] * (1 - k)), (int) (236 * k + L.zen[1] * (1 - k)), (int) (224 * k + L.zen[2] * (1 - k)));
  float ph = D.moon_phase;                 // 0 new, .5 full
  float term = cosf(ph * 2 * PI);          // 1 new .. -1 full
  for (int j = -3; j <= 3; j++)
    for (int i = -3; i <= 3; i++) {
      if (i * i + j * j > 10) continue;
      float lim = sqrtf(std::max(0.0f, 10.0f - j * j)) * term;
      bool on = ph < 0.5f ? (i > lim) : (i < -lim);
      if (!on) continue;
      int x = mx + i, y = my + j;
      if (x >= 0 && x < W && y >= 0 && y < v.hz) px::buf[y * W + x] = lite;
    }
}

// ---- foreground of each viewpoint (cached) --------------------------------------------------------
inline void crown(int cx, int cy, int rx, int ry, int seed, bool dark = false) {
  for (int y = cy - ry - 2; y <= cy + ry + 2; y++)
    for (int x = cx - rx - 2; x <= cx + rx + 2; x++) {
      if (x < 0 || x >= W || y < 0 || y >= STRIP_Y) continue;
      float nx = (x - cx) / (float) rx, ny = (y - cy) / (float) ry, d = nx * nx + ny * ny;
      float edge = 0.50f + T(x * 5 + seed * 37, y * 5 + seed * 11) / 255.0f * 0.85f;
      if (d > edge) continue;
      uint32_t h = hash2(x + seed * 131, y);
      if ((int) (h & 255) >= D.leaf * 256) continue;
      if ((h >> 8 & 15) == 0 && d > edge * 0.45f) continue;
      int n2 = T(x * 9 + 7, y * 9 + seed) + (ny < 0 ? 26 : -10) + (nx < 0 ? 12 : -8);
      int shade = n2 < 112 ? 0 : (n2 < 168 ? 1 : 2), r, g, b;
      leaf_rgb(hash2(T(x * 4 + seed * 9, y * 4 + seed) >> 4, seed + ((x + y / 2) / 9)), shade, r, g, b);
      if (dark) r = r * 5 / 8, g = g * 5 / 8, b = b * 5 / 8;
      px::buf[y * W + x] = lit(r, g, b);
    }
}
// bare limbs for the leafless months, and under thin crowns
inline void limbs(int x, int y, int reach, int seed, uint16_t c) {
  if (D.leaf > 0.6f) return;
  uint16_t snow = lit(236, 240, 248);
  for (int i = 0; i < 9; i++) {
    float a = (-90 + (i - 4) * 19 + (hashf(seed, i) - 0.5f) * 14) * DEG;
    float len = reach * (0.55f + 0.45f * hashf(seed + 5, i));
    int x1 = x + (int) (cosf(a) * len), y1 = y + (int) (sinf(a) * len * 1.25f);
    px::line(x, y, x1, y1, c);
    if (L.sd > 0.2f) px::put(x1, y1, snow);
    for (int k = 0; k < 2; k++) {
      float b = a + (k ? 0.6f : -0.6f), f = 0.45f + 0.3f * k;
      int mx = x + (int) ((x1 - x) * f), my = y + (int) ((y1 - y) * f);
      px::line(mx, my, mx + (int) (cosf(b) * len * 0.4f), my + (int) (sinf(b) * len * 0.45f), c);
    }
  }
}
inline void trunk(int x0, int y0, int x1, int y1, int w, bool birch) {
  uint16_t c = birch ? lit(214, 208, 192) : lit(74, 58, 46), dk = birch ? lit(60, 56, 52) : lit(46, 36, 30);
  for (int k = 0; k < w; k++) px::line(x0 + k, y0, x1 + k, y1, k == w - 1 && w > 1 ? dk : c);
  if (birch)
    for (int y = std::min(y0, y1) + 2; y < std::max(y0, y1); y += 3 + (hash2(y, x0) & 3)) {
      int x = x0 + (x1 - x0) * (y - y0) / (y1 - y0 == 0 ? 1 : y1 - y0);
      px::put(x + (hash2(y, 2) & 1), y, dk);
    }
}

// the small float plane, side on: 18 x 8, nose right unless flipped
inline void plane_sprite(int x, int y, bool flip) {
  static const char *const R[] = {
      "......wwwwwwwww...", "b.......ggw.......", "tt.wwwwwggwwwk....", ".tooooooooooww....",
      "...ssswwwwwss.....", "......d...d.......", "..fffffffffffff...", "...eeeeeeeeeee....",
  };
  uint16_t c[] = {lit(240, 242, 246), lit(52, 72, 80), lit(214, 118, 40), lit(92, 46, 32), lit(232, 234, 240),
                  lit(206, 210, 218), lit(150, 156, 166), lit(236, 238, 242), lit(160, 166, 176), lit(40, 40, 46)};
  px::sprite(x, y, R, 8, "wgobtsdfek", c, flip);
}

inline void fg_dock() {
  // grassy bank and the big shore tree at the left edge
  for (int y = 92; y < STRIP_Y; y++) {
    int xe = 9 + (y - 92) / 5 + (int) (hash2(y, 3) & 1);
    for (int x = 0; x < xe; x++) {
      uint32_t h = hash2(x, y);
      if (L.sd > 0.15f) px::buf[y * W + x] = lit(226 + (int) (h & 7), 232, 242);
      else px::buf[y * W + x] = (h & 3) ? lit(58, 104, 42) : lit(92, 138, 54);
    }
  }
  trunk(5, 97, 8, 38, 3, false);
  px::line(8, 62, 15, 50, lit(74, 58, 46));
  limbs(8, 46, 26, 3, lit(60, 48, 40));
  crown(9, 26, 22, 22, 1);
  crown(22, 44, 13, 13, 2);
  crown(1, 56, 9, 18, 3, true);
  crown(18, 14, 16, 11, 4);
  crown(30, 30, 8, 9, 5);
  crown(13, 93, 7, 4, 6, true);
  // two floating docks
  uint16_t top = L.wet ? lit(70, 58, 52) : lit(128, 106, 86), top2 = L.wet ? lit(48, 42, 40) : lit(92, 76, 62);
  uint16_t side = lit(64, 48, 38), side2 = lit(40, 30, 26), sheen = blend(top, rgbi(L.zen[0], L.zen[1], L.zen[2]), 14);
  uint16_t snow = lit(238, 242, 250), snow2 = lit(196, 208, 230);
  struct Dk { int x1, y, th, sh; };
  static const Dk DK[2] = {{46, 103, 3, 3}, {62, 110, 4, 6}};
  for (int k = 0; k < 2; k++) {
    const Dk &d = DK[k];
    for (int y = d.y; y < d.y + d.th; y++)
      for (int x = 0; x <= d.x1 - (y - d.y); x++) {
        bool seam = (x + k * 2) % 5 == 0;
        uint16_t c = seam ? top2 : top;
        if (L.wet && (hash2(x, y) & 7) < 3) c = sheen;
        if (L.sd > 0) c = (hash2(x / 2, y) & 7) == 0 ? snow2 : snow;
        px::buf[y * W + x] = c;
      }
    for (int y = d.y + d.th; y < d.y + d.th + d.sh; y++)
      for (int x = 0; x <= d.x1 - d.th + 1; x++) px::buf[y * W + x] = (y == d.y + d.th + d.sh - 1 || x % 9 == 8) ? side2 : side;
    if (L.sd > 0.3f) px::hline(0, d.y - 1, d.x1 - 1, snow);
    px::rect(d.x1 - 6, d.y - 1, 3, 1, side2);   // cleats
    px::rect(d.x1 - 26, d.y - 1, 3, 1, side2);
    // shadow on the water under the dock
    for (int x = 0; x <= d.x1 - d.th; x++)
      if ((hash2(x / 2, k) & 3) != 0) px::buf[(d.y + d.th + d.sh) * W + x] = L.deep ? L.deep : 0x0841;
  }
}

inline void fg_lawn() {
  uint16_t snow = lit(236, 240, 248), snow2 = lit(190, 204, 230);
  // dark trees on the left
  trunk(3, 106, 5, 58, 2, false);
  limbs(5, 62, 22, 8, lit(52, 42, 36));
  crown(5, 58, 15, 22, 11, true);
  crown(12, 82, 10, 14, 12, true);
  // the birches and maples that frame Kineo
  trunk(42, 108, 49, 52, 3, true);
  trunk(50, 108, 47, 50, 2, true);
  trunk(67, 106, 69, 40, 3, true);
  limbs(49, 58, 20, 13, lit(70, 60, 54));
  limbs(70, 48, 18, 14, lit(70, 60, 54));
  crown(46, 40, 19, 16, 13);
  crown(70, 29, 21, 13, 14);
  crown(32, 52, 9, 10, 15);
  crown(58, 20, 12, 8, 16);
  // the tree on the right
  trunk(155, 116, 154, 22, 3, false);
  limbs(155, 30, 26, 17, lit(52, 42, 36));
  crown(150, 22, 18, 24, 17, true);
  crown(160, 50, 7, 14, 18, true);
  crown(136, 10, 13, 9, 19, true);
  // lawn with the brush along its edge
  for (int x = 0; x < W; x++) {
    int yt = 106 + (int) (2.2f * sinf(x * 0.045f + 0.6f)) - (x > 118 ? (x - 118) / 14 : 0);
    int sh = 2 + (int) (hash2(x / 3, 21) % 4) + (int) (hash2(x, 22) & 1);
    for (int y = yt - sh; y < yt; y++) {
      uint32_t h = hash2(x, y);
      int r, g, b;
      if (D.leaf > 0.3f) leaf_rgb(hash2(x / 4, 5), (h & 3) == 0 ? 1 : 0, r, g, b);
      else r = 78, g = 66, b = 58;
      px::buf[y * W + x] = (L.sd > 0.2f && y == yt - sh) ? snow : lit(r * 3 / 4, g * 3 / 4, b * 3 / 4);
    }
    int shade_y = 124 + (int) (5 * sinf(x * 0.03f + 1)) + (x < 40 ? -6 : 0);
    for (int y = yt; y < STRIP_Y; y++) {
      uint32_t h = hash2(x, y);
      bool shadow = y > shade_y + (int) (h & 1);
      if (L.sd > 0.1f) px::buf[y * W + x] = shadow ? snow2 : ((h & 15) == 0 ? snow2 : snow);
      else if (shadow) px::buf[y * W + x] = (h & 3) ? lit(36, 64, 30) : lit(46, 78, 34);
      else px::buf[y * W + x] = (h & 3) == 0 ? lit(128, 168, 66) : ((h & 3) == 1 ? lit(88, 132, 50) : lit(104, 148, 56));
      if (L.sd <= 0.1f && D.colour > 0.5f && (h >> 8 & 63) == 0) px::buf[y * W + x] = lit(AUT[h >> 16 & 1][0], AUT[h >> 16 & 1][1], AUT[h >> 16 & 1][2]);
    }
  }
  // flagpole (the flags are drawn every frame)
  uint16_t pole = lit(150, 136, 116), pole2 = lit(96, 86, 74);
  px::vline(25, 36, 80, pole);
  px::vline(26, 36, 80, pole2);
  px::rect(24, 35, 3, 1, pole);
  px::rect(23, 110, 5, 10, lit(184, 186, 180));
  px::vline(27, 110, 10, lit(120, 124, 122));
}

inline bool plane_tied();

inline void fg_plane() {
  // wet dock in the lower left, planks running across
  uint16_t dry = lit(134, 112, 90), dry2 = lit(96, 78, 62), wet = lit(64, 52, 46), wet2 = lit(38, 32, 30);
  uint16_t sky = rgbi(L.zen[0], L.zen[1], L.zen[2]), snow = lit(236, 240, 248), snow2 = lit(196, 208, 230);
  for (int y = 96; y < STRIP_Y; y++) {
    int xr = 58 + (y - 97) * 9 / 5;
    for (int x = 0; x <= xr && x < W; x++) {
      int yt = 100 - x * 3 / 58;
      if (y < yt) continue;
      int dy = y - yt;
      float pk = sqrtf(dy * 2.6f + x * 0.02f);          // plank index, wider toward the camera
      bool seam = (int) pk != (int) sqrtf((dy + 1) * 2.6f + x * 0.02f);
      uint32_t h = hash2(x / 3, (int) pk);
      uint16_t c;
      if (L.sd > 0.05f) c = seam && L.sd < 0.6f ? snow2 : snow;
      else if (L.wet) {
        c = seam ? wet2 : blend(wet, sky, 6 + (int) (h & 7) + (x > xr - 14 ? 8 : 0));
        if ((hash2(x, y) & 63) == 0) c = blend(c, L.white, 14);
      } else c = seam ? dry2 : ((h & 3) == 0 ? blend(dry, dry2, 10) : dry);
      px::buf[y * W + x] = c;
    }
  }
  uint16_t cleat = lit(34, 34, 38), rope = lit(226, 224, 214);
  px::rect(52, 97, 4, 2, cleat);
  px::rect(74, 108, 4, 2, cleat);
  px::rect(6, 100, 4, 2, cleat);
  if (!plane_tied()) {
    px::line(54, 98, 60, 101, rope);
    return;
  }
  uint16_t wh = lit(240, 242, 246), wh2 = lit(204, 208, 216), wh3 = lit(156, 162, 174), glass = lit(58, 82, 88);
  uint16_t glass2 = lit(110, 140, 146), brown = lit(96, 48, 34), orange = lit(218, 122, 42), dark = lit(30, 30, 34);
  // far float, then struts
  quad(112, 97, 160, 99, 160, 103, 116, 101, wh3);
  thick(107, 86, 91, 99, wh2);
  thick(111, 86, 105, 100, wh);
  thick(119, 86, 134, 101, wh2);
  px::line(107, 87, 104, 100, wh3);
  // near float
  quad(68, 96, 160, 102, 160, 113, 86, 109, wh);
  tri(68, 96, 86, 109, 70, 100, wh);
  quad(70, 96, 160, 102, 160, 104, 72, 98, dark);
  quad(86, 107, 160, 111, 160, 113, 88, 109, wh3);
  quad(78, 99, 86, 100, 88, 104, 80, 103, orange);
  px::line(55, 98, 70, 97, rope);
  px::line(76, 108, 90, 104, rope);
  // wing, strut and the rope hanging from it
  quad(0, 39, 127, 43, 127, 49, 0, 45, wh2);
  px::line(0, 39, 127, 43, wh);
  px::line(0, 45, 127, 49, wh3);
  px::line(6, 42, 100, 46, wh3);
  thick(44, 47, 105, 86, wh2);
  px::line(44, 48, 105, 87, wh3);
  px::vline(42, 46, 20, lit(180, 170, 140));
  px::put(41, 66, lit(180, 170, 140));
  // fuselage
  quad(104, 44, 160, 44, 160, 86, 104, 86, wh);
  quad(94, 60, 100, 55, 106, 44, 106, 86, wh);
  tri(94, 60, 106, 86, 97, 83, wh);
  tri(94, 60, 97, 83, 93, 74, wh);
  quad(98, 84, 160, 86, 160, 80, 100, 79, wh2);
  quad(99, 57, 106, 46, 116, 46, 116, 61, glass);
  px::line(101, 56, 107, 47, glass2);
  px::line(104, 57, 110, 48, glass2);
  px::rect(119, 48, 13, 13, glass);
  px::rect(120, 49, 4, 6, glass2);
  px::rect(135, 49, 13, 12, glass);
  px::rect(136, 50, 3, 5, glass2);
  px::rect(151, 50, 9, 10, glass);
  px::vline(117, 46, 39, wh2);
  px::vline(133, 46, 39, wh2);
  px::hline(95, 65, 56, brown);
  px::rect(94, 66, 57, 5, orange);
  px::hline(94, 71, 57, brown);
  quad(150, 66, 156, 59, 160, 59, 160, 66, orange);
  px::rect(150, 66, 10, 5, wh);
  px::line(150, 65, 156, 58, brown);
  px::hline(156, 58, 4, brown);
  px::line(150, 71, 156, 64, brown);
  px::hline(156, 64, 4, brown);
  px::line(120, 44, 117, 30, wh3);
  px::line(128, 44, 128, 33, wh3);
  px::line(156, 44, 159, 35, wh3);
  // propeller and exhaust
  thick(92, 68, 81, 76, dark);
  px::disc(93, 67, 2, lit(170, 174, 182));
  px::rect(100, 86, 2, 3, dark);
  if (L.sd > 0.3f) px::line(0, 38, 127, 42, snow);
}

inline void build_fg() {
  uint16_t *save = px::buf;
  px::buf = fg;
  memset(fg, 0, W * H * 2);
  if (view_i == 0) fg_dock();
  else if (view_i == 1) fg_lawn();
  else fg_plane();
  px::buf = save;
  fg_dirty = false;
}

// Rebuild the sky and far land a few rows a frame, then swap; all at once when something big changed.
inline void bg_work(bool all) {
  const View &v = VIEWS[view_i];
  do {
    int rows = 13, ya = bg_step * rows;
    if (ya < v.hz) {
      build_sky_rows(v, bg_back, ya, std::min(v.hz, ya + rows));
      bg_step++;
    } else {
      uint16_t *save = px::buf;
      px::buf = bg_back;
      for (int x = 0; x < W; x++) landtop_back[x] = v.hz;
      draw_moon(v);
      draw_far(v);
      px::buf = save;
      std::swap(bg, bg_back);
      memcpy(landtop, landtop_back, sizeof(landtop));
      bg_step = 0, bg_wait = 18, bg_dirty = false;
      return;
    }
  } while (all);
}

// ---- water ----------------------------------------------------------------------------------------
static constexpr int WATER_ROWS = WY1 - std::min({VIEWS[0].hz, VIEWS[1].hz, VIEWS[2].hz}) + 1;
inline int16_t w_sx[WATER_ROWS], w_fr[WATER_ROWS];
inline int32_t w_ty[WATER_ROWS];
inline void water_tables() {
  float ty = 0;
  for (int dy = 0; dy < WATER_ROWS; dy++) {
    float k = dy / 62.0f;
    w_sx[dy] = (int16_t) (256 * lerp(2.2f, 0.45f, powf(k, 0.6f)));
    ty += lerp(6.5f, 3.4f, powf(k, 0.5f));
    w_ty[dy] = (int32_t) (ty * 256);
    w_fr[dy] = (int16_t) (11 + 19 * expf(-dy / 15.0f));
  }
}

inline bool ice_at(int x, int dy) {
  if (D.ice_frac >= 0.99f) return true;
  return T((x * 3 >> 2) + 40 + dy, dy * 2 + 9) < cover_q[(int) (D.ice_frac * 100)] + (dy < 4 ? 30 : 0);
}

inline void render_water(const View &v) {
  int hz = v.hz;
  int wind_q = (int) (256 * (1.2f + D.wind * 1.1f));
  int o1x = (int) (t_s * L.windx * wind_q), o1y = (int) (t_s * (0.8f + D.wind * 0.5f) * 256);
  int o2x = (int) (t_s * (0.6f + D.wind * 0.3f) * 256), o2y = (int) (t_s * 150);
  int wc = D.wind > 5.5f ? std::max(13, 30 - (int) ((D.wind - 5.5f) * 2.4f)) : 999;
  int gx = -1000, gy, gs = 0;
  if (D.sun_el > -1 && D.sun_el < 22 && sky_xy(v, D.sun_el, D.sun_az, gx, gy)) gs = (int) (150 * (1 - L.ov));
  else if (D.moon_el > 1 && D.moon_el < 22 && L.night > 0.5f && sky_xy(v, D.moon_el, D.moon_az, gx, gy)) gs = (int) (110 * L.moonlight);
  if (gs < 8) gx = -1000;
  uint16_t ice_lit = lit(lerp(196, 236, L.sd), lerp(212, 240, L.sd), lerp(228, 248, L.sd));
  uint16_t ice_sh = lit(lerp(150, 204, L.sd), lerp(174, 214, L.sd), lerp(200, 236, L.sd)), ice_blue = lit(120, 152, 184);
  bool ice = L.ice;
  int amp = L.amp, rough = (int) (256 * smooth(0.3f, 4.5f, D.wind));
  for (int y = hz; y <= WY1; y++) {
    int dy = y - hz, sx = w_sx[dy], fr = w_fr[dy];
    int ty1 = (w_ty[dy] + o1y) >> 8, ty2 = ((w_ty[dy] * 3 >> 2) - o2y) >> 8;
    int fade = dy < 6 ? 60 + dy * 33 : 256;        // far rows go smooth
    int a = amp * fade >> 8;
    uint16_t *row = px::buf + y * W;
    int mw = (256 - (int) (rough * (1 - expf(-dy / 4.0f)))) >> 3;      // how much of the mirror image survives the ripples
    float st = powf(std::max(0, hz - 1 - dy) / (float) (hz - 1), 1.3f);
    uint16_t skyref = rgbi((int) lerp(L.zen[0], L.hor[0], st), (int) lerp(L.zen[1], L.hor[1], st), (int) lerp(L.zen[2], L.hor[2], st));
    int fog = L.fog > 0 ? (int) (L.fog * 30 * expf(-dy / (3.0f + 40 * L.fog))) : 0;
    for (int x = 0; x < W; x++) {
      int cxp = (x - 80) * sx;
      if (ice && ice_at(x, dy)) {
        int n = T((x * 5 >> 2) + 9, dy * 4 + (dy * dy >> 4));
        uint16_t c = blend(ice_sh, ice_lit, n >> 3);
        if (L.sd < 0.5f && T(x + dy * 3, dy * 5 + 60) > 178) c = blend(c, ice_blue, 16);
        if (fog) c = blend(c, L.fog565, fog);
        row[x] = c;
        continue;
      }
      int tx1 = (cxp + o1x) >> 8, tx2 = ((cxp * 3 >> 2) - o2x) >> 8;
      int n1 = T(tx1, ty1), n2 = T(tx2, ty2 + 31);
      int sl = (n1 - T(tx1 + 1, ty1 + 2)) + (n2 - T(tx2 - 1, ty2 + 33));     // slope of two crossing ripple trains
      int ry = hz - 1 - dy - ((sl * a * (dy + 3)) >> 16);
      if (ry < 0) ry = 0;
      else if (ry >= hz) ry = hz - 1;
      int rx = x + ((sl * a) >> 13);
      if (rx < 0) rx = 0;
      else if (rx >= W) rx = W - 1;
      int t = fr + ((sl * a) >> 8);
      t = t < 2 ? 2 : (t > 32 ? 32 : t);
      uint16_t c = blend(L.deep, blend(skyref, bg[ry * W + rx], mw), t);
      if (n1 - T(tx1 + 1, ty1 + 2) > wc && dy > 2 && n2 > 96) c = blend(c, L.white, 27);
      if (gx > -1000) {
        int ddx = x - gx;
        if (ddx < 0) ddx = -ddx;
        int wdt = 2 + dy / 5;
        if (ddx <= wdt && sl * (a + 40) > 900) c = blend(c, 0xFFDF, std::min(30, gs * (wdt + 1 - ddx) / (wdt + 1) / 5));
      }
      if (fog) c = blend(c, L.fog565, fog);
      row[x] = c;
    }
  }
}

// ---- things on the lake ---------------------------------------------------------------------------
struct Hit {
  int16_t x, y, r;
  const char *label;
};
inline Hit hits[28];
inline int nhits = 0;
inline void hit(int x, int y, int r, const char *l) {
  if (nhits < 28) hits[nhits++] = {(int16_t) x, (int16_t) y, (int16_t) r, l};
}
inline const char *label_text = nullptr;
inline uint32_t label_until = 0;
inline int ax(const View &v, float u) { return v.cx + (int) lroundf(u * v.z); }
inline int ay(const View &v, float d) {
  float k = 1 - d;
  return v.hz + 1 + (int) ((WY1 - v.hz - 1) * k * k);
}
inline bool is_dark() { return D.sun_el < -4; }
inline void wake(int x, int y, int dir, int len) {
  for (int i = 1; i <= len; i++)
    if ((i + frame_no / 3) & 1) px::put(x - dir * i, y, blend(px::get(x - dir * i, y), L.white, 20 - i));
}

// channel markers; the red one carries a light
inline void draw_markers(const View &v) {
  if (L.ice && D.ice_frac > 0.5f) return;
  struct M { float u, d; int kind; };
  static const M MK[] = {{0.13f, 0.60f, 0}, {0.31f, 0.80f, 1}, {-0.40f, 0.84f, 2}, {0.44f, 0.44f, 0}, {-0.20f, 0.72f, 1}};
  for (unsigned i = 0; i < sizeof(MK) / sizeof(MK[0]); i++) {
    int x = ax(v, MK[i].u), y = ay(v, MK[i].d), hgt = MK[i].d < 0.5f ? 5 : (MK[i].d < 0.7f ? 3 : 2);
    uint16_t c = MK[i].kind == 0 ? lit(238, 240, 240) : (MK[i].kind == 1 ? lit(212, 50, 44) : lit(40, 150, 80));
    px::vline(x, y - hgt, hgt, c);
    if (MK[i].kind == 0 && hgt > 2) px::put(x, y - hgt + 1, lit(230, 120, 40));
    px::put(x, y, px::half(px::get(x, y)));
    if (i == 1 && is_dark() && (int) (t_s * 2) % 8 < 2) {
      px::put(x, y - hgt, rgbi(255, 70, 50));
      px::add_light(x - 1, y - hgt, 110, 20, 14), px::add_light(x + 1, y - hgt, 110, 20, 14);
      px::add_light(x, y - hgt - 1, 110, 20, 14), px::add_light(x, y + 1, 90, 16, 10);
    }
  }
}

// float plane: tied down, or out on a round trip when the weather allows
enum { P_TIED, P_TAXI_OUT, P_RUN, P_CLIMB, P_AWAY, P_APPROACH, P_ROLL, P_TAXI_IN };
inline int plane_st = P_TIED;
inline float plane_t = 60;       // seconds in the state
static const float P_DUR[] = {150, 26, 13, 10, 130, 14, 9, 30};
static const float P0U = -0.06f, P0D = 0.20f, P1U = -0.40f, P1D = 0.52f;
inline bool plane_tied() { return D.plane >= 1 && plane_st == P_TIED; }
inline void plane_pos(float &u, float &d, float &alt, bool &flip, bool &spray) {
  float f = clampf(plane_t / P_DUR[plane_st], 0, 1);
  alt = 0, flip = false, spray = false;
  switch (plane_st) {
    case P_TAXI_OUT: u = lerp(P0U, P1U, f), d = lerp(P0D, P1D, f), flip = true; break;
    case P_RUN: u = lerp(P1U, 0.45f, f * f), d = P1D, spray = f > 0.15f, alt = f > 0.82f ? (f - 0.82f) * 18 : 0; break;
    case P_CLIMB: u = lerp(0.45f, 1.75f, f), d = P1D, alt = 3.2f + f * 46; break;
    case P_APPROACH: u = lerp(1.75f, 0.50f, f), d = P1D, alt = (1 - f) * (1 - f) * 48, flip = true; break;
    case P_ROLL: u = lerp(0.50f, -0.25f, 1 - (1 - f) * (1 - f)), d = P1D, flip = true, spray = f < 0.6f; break;
    case P_TAXI_IN: u = lerp(-0.25f, P0U, f), d = lerp(P1D, P0D, f), flip = f < 0.8f; break;
    default: u = P0U, d = P0D; break;
  }
}
inline void step_plane(float dt) {
  if (D.plane == 0) {     // hauled out for the winter
    plane_st = P_TIED, plane_t = 0;
    return;
  }
  plane_t += dt;
  if (plane_t < P_DUR[plane_st]) return;
  if (plane_st == P_TIED && D.plane != 2) {
    plane_t = P_DUR[P_TIED] * 0.5f;
    return;
  }
  plane_t = 0;
  plane_st = (plane_st + 1) % 8;
  if (plane_st == P_TIED || plane_st == P_TAXI_OUT) fg_dirty = true;
}
inline void draw_plane(const View &v) {
  if (D.plane == 0 || plane_st == P_AWAY) return;
  if (plane_st == P_TIED) {
    if (view_i == 2) {
      hit(122, 70, 40, "FLOAT PLANE");
      return;
    }
    int x = ax(v, P0U) - 9, y = ay(v, P0D) - 8 + (((int) (t_s * 0.7f)) & 1 && D.wind > 3 ? 1 : 0);
    plane_sprite(x, y, false);
    hit(x + 9, y + 4, 12, "FLOAT PLANE");
    return;
  }
  float u, d, alt;
  bool flip, spray;
  plane_pos(u, d, alt, flip, spray);
  int x = ax(v, u) - 9, y = ay(v, d) - 8 - (int) alt;
  plane_sprite(x, y, flip);
  if (spray)
    for (int i = 0; i < 6; i++) px::put(x + (flip ? 16 + (int) (px::rnd() % 5) : 2 - (int) (px::rnd() % 5)), y + 6 + (int) (px::rnd() % 3), L.white);
  else if (alt == 0) wake(flip ? x + 14 : x + 3, y + 8, flip ? -1 : 1, 5);
  if ((frame_no & 1) && alt > 0) px::put(flip ? x + 4 : x + 13, y + 2, lit(120, 120, 126));
  hit(x + 9, y + 4, 13, "FLOAT PLANE");
}

struct Boat {
  float u, d, v;
};
inline Boat pontoon[2] = {{-0.5f, 0.70f, 0.026f}, {0.6f, 0.56f, -0.021f}};
inline Boat angler = {0.40f, 0.47f, -0.006f};
inline void draw_boats(const View &v, float dt) {
  static const char *const PB[] = {"..ccccccccc..", "..p.......p..", "..p.o.a.o.p..", ".rrrrrrrrrrr.", "wwwwwwwwwwwww", ".sssssssssss."};
  for (int i = 0; i < D.pontoons && i < 2; i++) {
    Boat &b = pontoon[i];
    b.u += b.v * dt;
    if (b.u > 1.0f) b.u = -0.9f;
    if (b.u < -0.9f) b.u = 1.0f;
    int x = ax(v, b.u) - 6, y = ay(v, b.d) - 5;
    uint16_t c[] = {i ? lit(196, 176, 130) : lit(52, 104, 168), lit(150, 154, 160), lit(206, 70, 60), lit(60, 90, 170),
                    lit(236, 238, 240), lit(246, 246, 246), lit(120, 128, 138)};
    px::sprite(x, y, PB, 6, "cpoarws", c, b.v < 0);
    wake(b.v > 0 ? x : x + 12, y + 5, b.v > 0 ? 1 : -1, 6);
    hit(x + 6, y + 3, 10, "PONTOON BOAT");
  }
  if (D.shuttle) {
    // Rockwood landing (off to the right, near) to the Kineo dock and back, about a quarter hour a round
    float ph = fmodf(t_s / 420.0f, 1.0f), f = ph < 0.42f ? ph / 0.42f : (ph < 0.5f ? 1 : (ph < 0.92f ? 1 - (ph - 0.5f) / 0.42f : 0));
    if (ph < 0.92f && f < 0.995f) {
      bool out = ph < 0.46f;
      float u = lerp(1.45f, -0.30f, f), d = lerp(0.30f, 0.955f, powf(f, 0.7f));
      int x = ax(v, u), y = ay(v, d), s = (int) lerp(11, 3, d * d);
      uint16_t hull = lit(240, 240, 236), cab = lit(206, 210, 214), glass = lit(50, 70, 90), red = lit(170, 40, 40);
      px::rect(x - s / 2, y - std::max(1, s / 4), s, std::max(1, s / 4), hull);
      if (s >= 5) {
        px::rect(x - s / 4, y - s / 4 - s / 3, s / 2 + 1, s / 3, cab);
        px::hline(x - s / 4, y - s / 4 - s / 3 + 1, s / 2 + 1, glass);
        px::hline(x - s / 2, y - 1, s, red);
      } else px::put(x, y - 2, cab);
      wake(out ? x + s / 2 : x - s / 2, y, out ? -1 : 1, std::max(2, s / 2));
      hit(x, y - 2, 9, "KINEO SHUTTLE");
    }
  }
  if (D.anglers) {
    static const char *const AB[] = {"...o...../", "..jj..../.", "hhhhhhhhh.", ".kkkkkkk.."};
    angler.u += angler.v * dt;
    if (angler.u < -0.75f) angler.u = 0.8f;
    int x = ax(v, angler.u) - 4, y = ay(v, angler.d) - 3;
    uint16_t c[] = {lit(220, 180, 150), lit(190, 60, 50), lit(120, 150, 110), lit(50, 70, 56), lit(200, 200, 200)};
    px::sprite(x, y, AB, 4, "ojhk/", c, true);
    hit(x + 4, y + 1, 9, "ANGLER TROLLING");
  }
}

struct Loon {
  float u, d, t, vu;
  int st;       // 0 swimming, 1 under
  float call;   // seconds left of a call
};
inline Loon loons[2] = {{0.30f, 0.42f, 14, 0.006f, 0, 0}, {-0.16f, 0.50f, 31, -0.005f, 0, 0}};
inline void draw_loons(const View &v, float dt) {
  for (int i = 0; i < D.loons && i < 2; i++) {
    Loon &l = loons[i];
    l.t -= dt;
    int x = ax(v, l.u), y = ay(v, l.d);
    if (l.st == 1) {
      if (l.t > 0) {
        float age = (i ? 9 : 7) - l.t;
        if (age < 2.2f) {
          int r = 1 + (int) (age * 2.5f);
          px::put(x - r, y, blend(px::get(x - r, y), L.white, 14)), px::put(x + r, y, blend(px::get(x + r, y), L.white, 14));
        }
        continue;
      }
      l.st = 0, l.t = px::frange(18, 50), l.u = clampf(l.u + px::frange(-0.16f, 0.16f), -0.38f, 0.48f);
      l.vu = px::frange(-0.008f, 0.008f);
      continue;
    }
    if (l.t <= 0) {
      l.st = 1, l.t = i ? 9 : 7;
      continue;
    }
    l.u = clampf(l.u + l.vu * dt, -0.40f, 0.50f);
    if (l.call > 0) l.call -= dt;
    else if (D.sun_el < 3 && px::rnd() % 420 == 0) l.call = 3.5f;
    bool right = l.vu >= 0;
    uint16_t k = lit(20, 22, 24), w = lit(226, 228, 226);
    px::hline(x - 2, y - 1, 5, k);
    px::put(x - 1, y - 1, w), px::put(x + 1, y - 1, w);
    int hx = right ? x + 3 : x - 3;
    px::put(hx, y - 2, k);
    px::put(right ? hx + 1 : hx - 1, l.call > 0 ? y - 3 : y - 2, k);
    if (l.call > 0) px::put(hx, y - 3, k);
    px::put(x, y, px::half(px::get(x, y)));
    hit(x, y - 1, 8, l.call > 0 ? "LOON CALLING" : "LOON");
  }
}

inline void draw_moose(const View &v) {
  if (!D.moose) return;
  static const char *const M1[] = {"aa.a.....", ".mmm..mm.", "..mmmmmmm", "..mmmmmmm", "..m.m.m.m"};
  static const char *const M2[] = {".........", "a.....mm.", "amm.mmmmm", ".mmmmmmmm", ".mm.m.m.m"};
  float u = -0.44f + 0.04f * sinf(t_s / 37.0f);
  bool feed = fmodf(t_s, 19.0f) > 11.0f;
  int x = ax(v, u) - 4, y = v.hz - 4;
  uint16_t c[] = {lit(58, 40, 30, L.haze_k / 2), lit(190, 170, 130, L.haze_k / 2)};
  px::sprite(x, y, feed ? M2 : M1, 5, "ma", c, cosf(t_s / 37.0f) > 0);
  if (feed && (frame_no & 4)) px::put(x - 1, y + 4, L.white);
  hit(x + 4, y + 2, 10, feed ? "MOOSE FEEDING" : "MOOSE");
}

// winter on the ice
inline void draw_winter(const View &v, float dt) {
  bool dark = is_dark();
  if (D.sleds || D.groomer) {   // the packed trail to Kineo
    uint16_t tc = blend(px::get(ax(v, 0.5f), ay(v, 0.5f)), lit(150, 164, 190), 10);
    for (int i = 0; i < 60; i++) {
      float f = i / 60.0f;
      px::put(ax(v, lerp(1.25f, -0.30f, f)), ay(v, lerp(0.20f, 0.96f, powf(f, 0.7f))), tc);
    }
  }
  static const float SH[][2] = {{0.40f, 0.50f}, {0.22f, 0.66f}, {-0.05f, 0.58f}, {-0.30f, 0.72f}, {0.47f, 0.38f}};
  static const int SHC[][3] = {{150, 60, 50}, {60, 90, 130}, {120, 110, 90}, {50, 100, 70}, {170, 140, 60}};
  for (int i = 0; i < D.shacks && i < 5; i++) {
    int x = ax(v, SH[i][0]), y = ay(v, SH[i][1]), s = SH[i][1] < 0.6f ? 5 : 4;
    px::rect(x - s / 2, y - s + 1, s, s - 1, lit(SHC[i][0], SHC[i][1], SHC[i][2]));
    px::hline(x - s / 2 - (s > 4), y - s, s + 2 * (s > 4), L.sd > 0.1f ? lit(236, 240, 248) : lit(60, 56, 54));
    px::hline(x - s / 2, y, s, px::half(px::get(x, y)));
    if (dark) {
      px::put(x, y - 2, rgbi(255, 214, 120));
      px::add_light(x - 1, y - 2, 60, 40, 10), px::add_light(x + 1, y - 2, 60, 40, 10), px::add_light(x, y + 1, 70, 50, 16);
    } else px::put(x, y - 2, lit(40, 44, 50));
    int sm = (int) (t_s * 1.5f + i * 3) % 5;
    px::put(x + s / 2 + (sm > 2), y - s - 1 - sm, blend(px::get(x + s / 2, y - s - 1 - sm), lit(200, 200, 204), 12));
    hit(x, y - 2, 7, "ICE SHACK");
  }
  for (int i = 0; i < D.sleds && i < 2; i++) {
    float f = fmodf(t_s / 46.0f + i * 0.47f, 1.0f);
    bool out = i == 0;
    if (!out) f = 1 - f;
    float u = lerp(1.25f, -0.30f, f), d = lerp(0.20f, 0.96f, powf(f, 0.7f));
    int x = ax(v, u), y = ay(v, d), dir = out ? -1 : 1;
    bool big = d < 0.62f;
    uint16_t body = i ? lit(210, 190, 40) : lit(190, 40, 40), rider = lit(26, 28, 34);
    px::hline(x - (big ? 2 : 1), y - 1, big ? 4 : 2, body);
    px::put(x, y - 2, rider);
    if (big) px::put(x, y - 3, rider), px::put(x - dir, y - 2, rider);
    if (dark) {
      int hx = x + dir * (big ? 3 : 2);
      px::put(hx, y - 1, rgbi(255, 250, 220));
      for (int k = 1; k <= (big ? 5 : 2); k++) px::add_light(hx + dir * k, y - (k > 2 ? 0 : 1), 90 - k * 14, 86 - k * 14, 60 - k * 10);
      px::put(x - dir * (big ? 2 : 1), y - 1, rgbi(230, 30, 30));
    } else if (L.sd > 0.1f && (frame_no & 2)) px::put(x - dir * 3, y - 1, L.white);
    hit(x, y - 2, 8, "SNOWMOBILE");
  }
  if (D.groomer) {
    static const char *const GR[] = {"..b......", ".rrrr....", "rrgrr.ddd", "kkkkk-ddd"};
    float u = 1.3f - fmodf(t_s * 0.011f, 2.6f);
    int x = ax(v, u) - 4, y = ay(v, 0.56f) - 3;
    bool on = (int) (t_s * 3) & 1;
    uint16_t c[] = {on ? rgbi(255, 170, 30) : lit(120, 80, 20), lit(196, 48, 40), lit(70, 100, 120), lit(30, 30, 34), lit(90, 94, 100), lit(60, 60, 64)};
    px::sprite(x, y, GR, 4, "brgk-d", c, false);
    if (on && dark) px::add_light(x + 1, y, 80, 50, 0), px::add_light(x + 3, y, 80, 50, 0), px::add_light(x + 2, y - 1, 80, 50, 0);
    if (dark) px::add_light(x - 1, y + 3, 110, 104, 80), px::add_light(x - 2, y + 3, 80, 76, 56), px::add_light(x - 3, y + 3, 50, 48, 36);
    hit(x + 4, y + 2, 9, "TRAIL GROOMER");
  }
}

// ---- sky events -----------------------------------------------------------------------------------
inline void draw_aurora(const View &v) {
  if (D.aurora <= 0) return;
  float k = D.aurora / 100.0f;
  for (int x = 0; x < 124; x++) {
    float env = clampf((124 - x) / 50.0f, 0, 1) * k;
    float yb = v.hz - 15 - 7 * sinf(x * 0.05f + t_s * 0.06f) - 4 * sinf(x * 0.13f - t_s * 0.045f);
    float ray = T(x * 3 + (int) (t_s * 2.5f), 17 + (int) (t_s * 1.2f)) / 255.0f;
    ray = ray * ray * 1.7f;
    int top = landtop[x];
    for (int j = 0; j < 30; j++) {
      int y = (int) yb - j;
      if (y < 0 || y >= top) continue;
      float fall = j < 3 ? j / 3.0f : 1 - (j - 3) / 27.0f;
      int g = (int) (env * ray * fall * 190);
      if (g < 4) continue;
      px::add_light(x, y, j > 18 ? g * 5 / 8 : g / 5, j > 18 ? g / 2 : g, j > 18 ? g * 5 / 8 : g * 3 / 8);
    }
  }
}

struct Burst {
  float x, y, age, life;
  uint16_t seed;
};
inline Burst bursts[4];
inline float next_burst = 0;
inline void draw_fireworks(const View &v, float dt) {
  if (!D.fireworks) return;
  next_burst -= dt;
  static const int FC[][3] = {{255, 80, 60}, {255, 220, 120}, {120, 200, 255}, {160, 255, 140}, {255, 140, 240}, {255, 255, 255}};
  for (auto &b : bursts) {
    if (b.life <= 0) {
      if (next_burst <= 0) {
        b.x = ax(v, px::frange(0.16f, 0.5f)), b.y = v.hz - px::frange(20, 46), b.age = -0.7f, b.life = 2.2f, b.seed = px::rnd();
        next_burst = px::frange(0.7f, 2.4f);
      }
      continue;
    }
    b.age += dt;
    const int *c = FC[b.seed % 6];
    if (b.age < 0) {   // rising shell
      int y = (int) lerp(v.hz - 3, b.y, 1 + b.age / 0.7f);
      if (b.x >= 0 && b.x < W && y < landtop[(int) b.x]) px::add_light((int) b.x, y, 150, 130, 90);
      continue;
    }
    if (b.age > b.life) {
      b.life = 0;
      continue;
    }
    float r = 16 * (1 - expf(-b.age * 2.6f)), fade = 1 - b.age / b.life;
    int n = 18 + b.seed % 8;
    for (int i = 0; i < n; i++) {
      float a = i * 2 * PI / n + (b.seed & 7), rr = r * (0.72f + 0.28f * hashf(b.seed, i));
      for (int k = 0; k < 2; k++) {
        float q = rr * (1 - k * 0.22f);
        int x = (int) (b.x + cosf(a) * q), y = (int) (b.y + sinf(a) * q + b.age * b.age * 2.2f);
        if (x < 0 || x >= W || y < 0 || y >= landtop[x]) continue;
        float f = fade * (k ? 0.45f : 1.0f);
        px::add_light(x, y, (int) (c[0] * f), (int) (c[1] * f), (int) (c[2] * f));
      }
    }
  }
}

// ---- the flags ------------------------------------------------------------------------------------
// kind 0: United States; 1: Maine 1901 (buff, green pine, blue star)
inline uint16_t flag_px(int kind, float u, float v, int fw, int fh) {
  if (kind == 0) {
    if (u < 0.42f && v < 7.0f / 13) {
      int i = (int) (u * fw), j = (int) (v * fh);
      return ((i + j) & 1) && (i & 1) ? lit(236, 236, 240) : lit(44, 54, 116);
    }
    return ((int) (v * 13) & 1) ? lit(238, 236, 232) : lit(190, 44, 54);
  }
  float du = u - 0.5f;
  if (v > 0.14f && v < 0.74f && fabsf(du) < 0.03f + 0.20f * (v - 0.14f) / 0.6f * (0.55f + 0.45f * ((int) (v * fh) & 1))) return lit(44, 104, 56);
  if (v >= 0.74f && v < 0.90f && fabsf(du) < 0.035f) return lit(86, 64, 44);
  float su = (u - 0.15f) * fw, sv = (v - 0.20f) * fh;
  if (fabsf(su) + fabsf(sv) < 1.6f) return lit(44, 64, 150);
  return lit(228, 208, 152);
}
inline void draw_flag(int x0, int y0, int fw, int fh, int kind) {
  float stiff = smooth(0.0f, 6.5f, D.wind), side = L.windx;
  float reach = std::max(0.30f, fabsf(side));         // a flag blowing toward or away from us looks short
  int sgn = side >= 0 ? 1 : -1;
  float droop = (1 - stiff) * (1 - stiff) * 80 * DEG, ca = cosf(droop), sa = sinf(droop);
  float amp = 0.5f + 2.3f * stiff, speed = 2.5f + 7.5f * stiff + 2 * hashf((int) (t_s / 3), 5) * stiff;
  int n = fw;
  float px_ = 0, py_ = 0;
  for (int i = 0; i < n; i++) {
    float f = i / (float) n;
    float wave = sinf(f * 7.5f - t_s * speed + kind) * amp * f + sinf(f * 3.1f - t_s * speed * 0.6f) * amp * 0.5f * f;
    float slope = cosf(f * 7.5f - t_s * speed + kind);
    int x = x0 + sgn * (int) lroundf(px_), y = y0 + (int) lroundf(py_ + wave);
    for (int j = 0; j < fh; j++) {
      uint16_t c = flag_px(kind, f, j / (float) fh, fw, fh);
      if (slope * stiff > 0.45f) c = blend(c, 0, 7);
      else if (slope * stiff < -0.6f) c = blend(c, 0xFFFF, 5);
      px::put(x, y + j, c);
    }
    px_ += ca * reach, py_ += sa * (1 + 0.4f * f);
  }
}

// ---- weather in the air ---------------------------------------------------------------------------
struct Drop {
  float x, y, vx, vy;
};
inline Drop drops[90];
inline void fog_bank(const View &v) {   // a bank drifting along the water
  if (L.fog <= 0.05f) return;
  int off = (int) (t_s * (1.5f + D.wind));
  for (int y = v.hz - 9; y <= v.hz + 12; y++) {
    float band = 1 - fabsf(y - v.hz - 1) / 11.0f;
    for (int x = 0; x < W; x++) {
      int a = (int) (L.fog * band * (T(x + off, y * 3) + 40) / 7);
      if (a > 0) px::buf[y * W + x] = blend(px::buf[y * W + x], L.fog565, a > 30 ? 30 : a);
    }
  }
}
inline void weather(const View &v, float dt) {
  int n = 0;
  if (L.raining) n = (int) clampf(26 + D.precip * 26, 26, 90);
  else if (L.snowing) n = (int) clampf(34 + D.snowfall * 60, 34, 90);
  if (!n) return;
  uint16_t rc = blend(L.fog565, 0xFFFF, 8), sc = lit(240, 244, 250);
  if (L.night > 0.5f) sc = rgbi(150, 160, 180);
  for (int i = 0; i < n; i++) {
    Drop &d = drops[i];
    if (d.vy == 0 || d.y >= STRIP_Y || d.x < -4 || d.x > W + 4) {
      d.x = px::frange(-20, W + 20), d.y = d.vy == 0 ? px::frange(0, STRIP_Y) : -2;
      if (L.raining) d.vy = px::frange(150, 200), d.vx = L.windx * D.wind * 9;
      else d.vy = px::frange(13, 26), d.vx = L.windx * D.wind * 4 + px::frange(-3, 3);
    }
    d.x += d.vx * dt, d.y += d.vy * dt;
    int x = (int) d.x, y = (int) d.y;
    if (L.raining) {
      int sx = d.vx > 40 ? 1 : (d.vx < -40 ? -1 : 0);
      for (int k = 0; k < 5; k++) {
        int xx = x - sx * k / 2, yy = y - k;
        if (xx >= 0 && xx < W && yy >= 0 && yy < STRIP_Y) px::buf[yy * W + xx] = blend(px::buf[yy * W + xx], rc, 13 - k * 2);
      }
    } else if (x >= 0 && x < W && y >= 0 && y < STRIP_Y) {
      px::buf[y * W + x] = sc;
      if (i % 5 == 0 && x + 1 < W) px::buf[y * W + x + 1] = sc;
    }
  }
  if (L.raining && !L.ice)   // rings where drops land
    for (int i = 0; i < 4; i++) {
      int x = px::irange(2, W - 3), y = px::irange(v.hz + 8, WY1);
      px::put(x - 1, y, blend(px::get(x - 1, y), 0xFFFF, 10)), px::put(x + 1, y, blend(px::get(x + 1, y), 0xFFFF, 10));
    }
}

// ---- the strip ------------------------------------------------------------------------------------
inline const char *compass(float deg) {
  static const char *N[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  return N[((int) ((deg + 22.5f) / 45)) & 7];
}
inline const char *sky_word() {
  int c = (int) nz(D.wcode, 0);
  if (c >= 95) return "THUNDERSTORM";
  if (c == 85 || c == 86) return "SNOW SHOWERS";
  if (c >= 80) return "SHOWERS";
  if (c >= 71) return "SNOW";
  if (c >= 61) return "RAIN";
  if (c >= 51) return "DRIZZLE";
  if (c == 45 || c == 48) return "FOG";
  if (c == 3) return "OVERCAST";
  if (c == 2) return "PARTLY CLOUDY";
  return c == 1 ? "MOSTLY CLEAR" : "CLEAR";
}
inline void clock12(char *b, size_t n, int minutes) {
  int h = minutes / 60 % 24, m = minutes % 60;
  snprintf(b, n, "%d:%02d %s", h % 12 == 0 ? 12 : h % 12, m, h < 12 ? "AM" : "PM");
}
inline void strip_line(int y, const char *s, uint16_t c) {
  char b[27];
  snprintf(b, sizeof b, "%s", s);     // one line, 26 characters at most
  px::text(3, y, b, c);
}
inline void draw_strip() {
  px::rect(0, STRIP_Y, W, H - STRIP_Y, px::hex(0x0A1018));
  px::hline(0, STRIP_Y, W, px::hex(0x1C2836));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x4A5A6C);
  int y1 = STRIP_Y + 3, y2 = STRIP_Y + 12;
  char a[48] = "", b[48] = "", t1[16], t2[16];
  for (int i = 0; i < PAGES; i++) px::rect(W - 5 - (PAGES - 1 - i) * 5, STRIP_Y, 3, 1, i == page ? white : faint);
  if (!have_data) {
    strip_line(y1, "MOOSEHEAD LAKE", white);
    strip_line(y2, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  switch (page) {
    case 0: {
      float mph = D.wind * 2.237f, gust = nz(D.gust, D.wind) * 2.237f;
      char w[28];
      if (mph < 1) snprintf(w, sizeof w, "CALM");
      else if (gust >= mph + 4) snprintf(w, sizeof w, "%s %.0f G %.0f MPH", compass(D.wdir), mph, gust);
      else snprintf(w, sizeof w, "%s %.0f MPH", compass(D.wdir), mph);
      if (std::isnan(D.temp)) snprintf(a, sizeof a, "%s", w);
      else snprintf(a, sizeof a, "%.0f*F  %s", D.temp * 1.8f + 32, w);
      if (D.ice_line == "OPEN WATER" && !std::isnan(D.water_c)) snprintf(b, sizeof b, "OPEN WATER %.0f*F EST", D.water_c * 1.8f + 32);
      else snprintf(b, sizeof b, "%s", D.ice_line.empty() ? "LAKE -" : D.ice_line.c_str());
      break;
    }
    case 1:
      if (std::isnan(D.level)) snprintf(a, sizeof a, "LAKE LEVEL -");
      else {
        snprintf(a, sizeof a, "LAKE LEVEL %.1f FT", D.level);
        float d = D.full - D.level;
        if (fabsf(d) < 0.05f) snprintf(b, sizeof b, "AT FULL POND");
        else snprintf(b, sizeof b, "%.1f FT %s FULL POND", fabsf(d), d > 0 ? "BELOW" : "ABOVE");
      }
      break;
    case 2:
      if (std::isnan(D.moose_cfs)) snprintf(a, sizeof a, "MOOSE RIVER -");
      else snprintf(a, sizeof a, "MOOSE RIVER IN %.0f CFS", D.moose_cfs);
      if (std::isnan(D.east)) snprintf(b, sizeof b, "EAST OUTLET -");
      else if (std::isnan(D.west)) snprintf(b, sizeof b, "EAST OUTLET %.0f CFS", D.east);
      else snprintf(b, sizeof b, "EAST %.0f WEST %.0f CFS", D.east, D.west);
      break;
    case 3:
      if (D.rise >= 0 && D.set >= 0) {
        clock12(t1, sizeof t1, D.rise), clock12(t2, sizeof t2, D.set);
        snprintf(a, sizeof a, "SUN %s - %s", t1, t2);
      } else snprintf(a, sizeof a, "SUN -");
      if (std::isnan(D.kp)) snprintf(b, sizeof b, "MOON %d%%", (int) lroundf((1 - cosf(D.moon_phase * 2 * PI)) * 50));
      else snprintf(b, sizeof b, "MOON %d%%  KP %.1f", (int) lroundf((1 - cosf(D.moon_phase * 2 * PI)) * 50), D.kp);
      break;
    case 4:
      snprintf(a, sizeof a, "%s", D.season.empty() ? "SEASON -" : D.season.c_str());
      snprintf(b, sizeof b, "FOLIAGE %s", D.foliage.empty() ? "-" : D.foliage.c_str());
      break;
    default: {
      float mi = nz(D.vis, NAN) / 1609.0f;
      if (std::isnan(mi)) snprintf(a, sizeof a, "%s", sky_word());
      else if (mi < 1) snprintf(a, sizeof a, "%s  VIS %.1f MI", sky_word(), mi);
      else snprintf(a, sizeof a, "%s  VIS %.0f MI", sky_word(), std::min(mi, 30.0f));
      float in = nz(D.snow_depth, 0) * 39.37f;
      if (in >= 0.5f) snprintf(b, sizeof b, "SNOW DEPTH %.0f IN", in);
      else snprintf(b, sizeof b, "NO SNOW ON GROUND");
    }
  }
  strip_line(y1, a, white);
  strip_line(y2, b, dim);
  snprintf(t1, sizeof t1, "%d:%02d", clock_h % 12 == 0 ? 12 : clock_h % 12, clock_m);
  if (clock_ok && page == 0 && px::text_width(a) + px::text_width(t1) + 12 <= W) px::text(W - 3 - px::text_width(t1), y1, t1, dim);
}

// ---- map view -------------------------------------------------------------------------------------
// Same projection as moosehead.py --make-map; points are in 1/8 px.
static const float MAP_LAT0 = 45.6725f, MAP_LON0 = -69.6715f, MAP_DPP = 0.0036f;
static const int MAP_CX = 74, MAP_CY = 71;
inline void map_xy(float lat, float lon, int &x, int &y) {
  x = MAP_CX + (int) lroundf((lon - MAP_LON0) * 0.69877f / MAP_DPP);
  y = MAP_CY - (int) lroundf((lat - MAP_LAT0) / MAP_DPP);
}
inline void build_map() {
  int nruns = sizeof(MAP_RUNS) / sizeof(MAP_RUNS[0]) / 2;
  memset(mapdist, 0, W * H);
  // even-odd fill of the lake from every shore and island segment
  for (int y = 0; y < STRIP_Y; y++) {
    float sy = (y + 0.5f) * 8;
    static int16_t xs[64];
    int n = 0;
    for (int r = 0; r < nruns; r++) {
      int start = MAP_RUNS[r * 2], count = MAP_RUNS[r * 2 + 1];
      for (int i = 0; i + 1 < count; i++) {
        float x0 = MAP_PTS[(start + i) * 2], y0 = MAP_PTS[(start + i) * 2 + 1];
        float x1 = MAP_PTS[(start + i + 1) * 2], y1 = MAP_PTS[(start + i + 1) * 2 + 1];
        if ((y0 <= sy) == (y1 <= sy)) continue;
        if (n < 64) xs[n++] = (int16_t) lroundf((x0 + (x1 - x0) * (sy - y0) / (y1 - y0)) / 8);
      }
    }
    std::sort(xs, xs + n);
    for (int k = 0; k + 1 < n; k += 2)
      for (int x = std::max(0, (int) xs[k]); x < std::min(W, (int) xs[k + 1]); x++) mapdist[y * W + x] = 255;
  }
  // distance from shore, a few passes
  for (int pass = 1; pass <= 9; pass++)
    for (int y = 1; y < STRIP_Y - 1; y++)
      for (int x = 1; x < W - 1; x++)
        if (mapdist[y * W + x] == 255 &&
            (mapdist[y * W + x - 1] == pass - 1 || mapdist[y * W + x + 1] == pass - 1 || mapdist[(y - 1) * W + x] == pass - 1 || mapdist[(y + 1) * W + x] == pass - 1))
          mapdist[y * W + x] = pass;
  uint16_t land = px::hex(0x14241C), land2 = px::hex(0x182B21), water = px::hex(0x1B4C86), shore = px::hex(0x5E8F72);
  uint16_t ice = px::hex(0xD6E2EE), ice2 = px::hex(0xB4C8DC);
  int reach = D.ice_state == 'O' ? 0 : (D.ice_frac >= 0.99f ? 999 : 1 + (int) (D.ice_frac * 7));
  for (int y = 0; y < STRIP_Y; y++)
    for (int x = 0; x < W; x++) {
      int d = mapdist[y * W + x];
      uint16_t c = (hash2(x / 2, y / 2) & 3) ? land : land2;
      if (d) c = d <= reach ? ((hash2(x, y) & 7) ? ice : ice2) : (d == 1 ? px::hex(0x2A62A0) : water);
      mapbg[y * W + x] = c;
    }
  uint16_t *save = px::buf;
  px::buf = mapbg;
  for (int r = 0; r < nruns; r++) {
    int start = MAP_RUNS[r * 2], count = MAP_RUNS[r * 2 + 1];
    for (int i = 0; i + 1 < count; i++) {
      int x0 = (MAP_PTS[(start + i) * 2] + 4) / 8, y0 = (MAP_PTS[(start + i) * 2 + 1] + 4) / 8;
      int x1 = (MAP_PTS[(start + i + 1) * 2] + 4) / 8, y1 = (MAP_PTS[(start + i + 1) * 2 + 1] + 4) / 8;
      if (y0 < STRIP_Y && y1 < STRIP_Y && mapdist[y0 * W + std::min(W - 1, std::max(0, x0))] == 0) px::line(x0, y0, x1, y1, shore);
    }
  }
  px::buf = save;
  map_dirty = false;
}
inline void map_label(int x, int y, const char *s, uint16_t c) {
  px::text(x + 1, y + 1, s, px::hex(0x04080C));
  px::text(x, y, s, c);
}
inline void draw_map() {
  if (map_dirty) build_map();
  memcpy(px::buf, mapbg, W * STRIP_Y * 2);
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), amber = px::hex(0xFFC24A);
  // wind: dashes drifting downwind over the water
  float to = (D.wdir + 180) * DEG, dx = sinf(to), dy = -cosf(to);
  float sp = 3 + D.wind * 1.6f;
  for (int i = 0; i < 26; i++) {
    float ph = fmodf(t_s * sp / 26 + hashf(i, 1), 1.0f);
    int x = (int) (hashf(i, 2) * W + dx * ph * 26 - dx * 13), y = (int) (hashf(i, 3) * STRIP_Y + dy * ph * 26 - dy * 13);
    if (x < 6 || x >= W - 6 || y < 6 || y >= STRIP_Y - 6 || mapdist[y * W + x] < 2 || D.wind < 0.5f) continue;
    int len = std::min(5, 2 + (int) (D.wind / 3));
    uint16_t c = blend(px::buf[y * W + x], white, (int) (22 * sinf(ph * PI)));
    for (int k = 0; k < len; k++) {
      int xx = x - (int) (dx * k), yy = y - (int) (dy * k);
      if (mapdist[yy * W + xx]) px::put(xx, yy, c);
    }
  }
  int rx, ry, kx, ky, gx, gy;
  map_xy(45.68f, -69.74f, rx, ry);
  map_xy(45.70f, -69.73f, kx, ky);
  map_xy(45.46f, -69.59f, gx, gy);
  // what is out
  bool blink = (int) (t_s * 2) & 1;
  if (D.shuttle) {
    float ph = fmodf(t_s / 420.0f, 1.0f), f = ph < 0.42f ? ph / 0.42f : (ph < 0.5f ? 1 : (ph < 0.92f ? 1 - (ph - 0.5f) / 0.42f : 0));
    px::rect((int) lerp(rx + 2, kx, f), (int) lerp(ry, ky + 2, f), 2, 2, white);
  }
  for (int i = 0; i < D.pontoons && i < 2; i++) px::put(rx + 4 + i * 3 + (int) (2 * sinf(t_s / 9 + i)), ry + 4 + i * 4, amber);
  if (D.plane && plane_st != P_TIED) {
    float a = t_s / 20.0f, f = plane_st == P_AWAY ? 1 : 0.25f;
    int x = rx + 5 + (int) (sinf(a) * 22 * f), y = ry + 6 + (int) ((1 - cosf(a)) * 24 * f);
    if (blink) px::hline(x - 2, y, 5, amber), px::vline(x, y - 1, 3, amber);
  }
  if (D.sleds) px::put((int) lerp(rx + 2, kx, fmodf(t_s / 46.0f, 1.0f)), (int) lerp(ry, ky + 2, fmodf(t_s / 46.0f, 1.0f)), px::hex(0xE04040));
  // places
  px::rect(rx - 1, ry - 1, 3, 3, white);
  map_label(rx - 5 - px::text_width("ROCKWOOD"), ry - 2, "ROCKWOOD", white);
  px::line(kx - 2, ky + 1, kx, ky - 2, amber), px::line(kx, ky - 2, kx + 2, ky + 1, amber), px::hline(kx - 2, ky + 1, 5, amber);
  map_label(kx + 5, ky - 8, "KINEO", amber);
  px::rect(gx - 1, gy - 1, 3, 3, white);
  map_label(gx - 5 - px::text_width("GREENVILLE"), gy, "GREENVILLE", white);
  map_label(3, 3, "MOOSEHEAD LAKE", dim);
  // wind rose, top right
  int cx = 143, cy = 16;
  px::disc(cx, cy, 10, px::hex(0x0C1620));
  int ax_ = cx + (int) (dx * 7), ay_ = cy + (int) (dy * 7), bx = cx - (int) (dx * 7), by = cy - (int) (dy * 7);
  px::line(bx, by, ax_, ay_, white);
  px::line(ax_, ay_, ax_ - (int) (dx * 4 - dy * 3), ay_ - (int) (dy * 4 + dx * 3), white);
  px::line(ax_, ay_, ax_ - (int) (dx * 4 + dy * 3), ay_ - (int) (dy * 4 - dx * 3), white);
  char b[24];
  snprintf(b, sizeof b, "%s %.0f", compass(D.wdir), D.wind * 2.237f);
  map_label(cx - px::text_width(b) / 2, 30, b, dim);
  if (D.ice_state != 'O') {
    snprintf(b, sizeof b, "ICE %d%%", (int) (D.ice_frac * 100));
    map_label(W - 3 - px::text_width(b), 44, b, px::hex(0xD6E2EE));
  }
}

// ---- data from the PC -----------------------------------------------------------------------------
inline float fnum(const std::string &s) { return s.empty() ? NAN : strtof(s.c_str(), nullptr); }
inline int inum(const std::string &s, int d = 0) { return s.empty() ? d : atoi(s.c_str()); }

inline void update(const std::string &data) {
  size_t pos = 0;
  std::string f[20];
  Data n = D;
  bool got = false;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int k = px::split(line, f, 20);
    if (f[0] == "sky" && k >= 6) {
      n.sun_el = fnum(f[1]), n.sun_az = fnum(f[2]), n.moon_el = fnum(f[3]), n.moon_az = fnum(f[4]), n.moon_phase = fnum(f[5]);
      got = true;
    } else if (f[0] == "now" && k >= 7) {
      n.yday = inum(f[1]), n.month = inum(f[2]), n.day = inum(f[3]), n.minute = inum(f[4]), n.rise = inum(f[5], -1), n.set = inum(f[6], -1);
    } else if (f[0] == "wx" && k >= 17) {
      n.temp = fnum(f[1]), n.wind = nz(fnum(f[2]), 0), n.gust = fnum(f[3]), n.wdir = nz(fnum(f[4]), 315), n.cloud = nz(fnum(f[5]), 0);
      n.low = nz(fnum(f[6]), 0), n.mid = nz(fnum(f[7]), 0), n.high = nz(fnum(f[8]), 0), n.vis = fnum(f[9]), n.precip = nz(fnum(f[10]), 0);
      n.snowfall = nz(fnum(f[11]), 0), n.snow_depth = nz(fnum(f[12]), 0), n.wcode = nz(fnum(f[13]), 0), n.ceil = fnum(f[14]);
      n.rain3 = nz(fnum(f[15]), 0), n.snow24 = nz(fnum(f[16]), 0);
    } else if (f[0] == "lake" && k >= 10) {
      n.ice_state = f[1].empty() ? 'O' : f[1][0];
      n.ice_cm = nz(fnum(f[2]), 0), n.ice_frac = nz(fnum(f[3]), 0), n.water_c = fnum(f[4]), n.level = fnum(f[5]), n.full = nz(fnum(f[6]), 1029);
      n.east = fnum(f[7]), n.west = fnum(f[8]), n.moose_cfs = fnum(f[9]);
    } else if (f[0] == "life" && k >= 17) {
      n.loons = inum(f[1]), n.moose = inum(f[2]), n.pontoons = inum(f[3]), n.shuttle = inum(f[4]), n.plane = inum(f[5]);
      n.anglers = inum(f[6]), n.sleds = inum(f[7]), n.shacks = inum(f[8]), n.groomer = inum(f[9]), n.fireworks = inum(f[10]);
      n.aurora = inum(f[11]), n.stars = inum(f[12]), n.milky = inum(f[13]), n.leaf = nz(fnum(f[14]), 1), n.colour = nz(fnum(f[15]), 0);
      n.kp = fnum(f[16]);
    } else if (f[0] == "txt" && k >= 3) {
      n.ice_line = f[1], n.season = f[2], n.foliage = k > 3 ? f[3] : "";
    }
  }
  if (!got) return;
  bool first = !have_data;
  bool big = first || n.ice_state != D.ice_state || fabsf(n.ice_frac - D.ice_frac) > 0.01f || fabsf(n.sun_el - D.sun_el) > 3 ||
             fabsf(n.cloud - D.cloud) > 25 || n.plane != D.plane;
  D = n;
  have_data = true;
  rx_ms = esphome::millis();
  update_look();
  map_dirty = true, fg_dirty = true;
  if (!bg_dirty && big) bg_step = 0, bg_wait = 0;
  if (first) bg_dirty = true;
}

inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

inline void set_view(int i) {
  view_i = (i + 3) % 3;
  water_tables();
  bg_step = 0, bg_dirty = true, fg_dirty = true;
  for (auto &d : drops) d.vy = 0;
  label_text = VIEWS[view_i].name;
  label_until = esphome::millis() + 1800;
}

inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  uint32_t now = esphome::millis();
  if (map_open) {
    if (e == px::SWIPE_DOWN) map_open = false, bg_dirty = true;
    else if (e == px::TAP) page = (page + 1) % PAGES;
    return;
  }
  if (e == px::SWIPE_UP) map_open = true, label_text = nullptr;
  else if (e == px::SWIPE_LEFT) set_view(view_i + 1);
  else if (e == px::SWIPE_RIGHT) set_view(view_i - 1);
  else if (e == px::TAP) {
    if (label_text && now < label_until) {   // a tap puts a label away
      label_text = nullptr;
      return;
    }
    int best = 1 << 30;
    const char *found = nullptr;
    for (int i = 0; i < nhits; i++) {
      int dx = hits[i].x - px::event_x, dy = hits[i].y - px::event_y, d = dx * dx + dy * dy;
      if (d <= hits[i].r * hits[i].r && d < best) best = d, found = hits[i].label;
    }
    if (found && px::event_y < STRIP_Y) label_text = found, label_until = now + 5000;
    else page = (page + 1) % PAGES;
  }
}

// ---- entry points ---------------------------------------------------------------------------------
inline void init() {
  if (!px::buf || !px::prev) return;
  auto ps = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); };
  tile = (uint8_t *) ps(128 * 128);
  bg = (uint16_t *) ps(W * H * 2), bg_back = (uint16_t *) ps(W * H * 2), fg = (uint16_t *) ps(W * H * 2);
  mapbg = (uint16_t *) ps(W * H * 2), mapdist = (uint8_t *) ps(W * H);
  if (!tile || !bg || !bg_back || !fg || !mapbg || !mapdist || !make_tile()) {
    free(tile); free(bg); free(bg_back); free(fg); free(mapbg); free(mapdist);
    tile = mapdist = nullptr;
    bg = bg_back = fg = mapbg = nullptr;
#ifdef MOOSE_LOG
    ESP_LOGE("moosehead", "Insufficient PSRAM for the lake scene");
#endif
    px::fill(0);
    px::text_center(W / 2, H / 2, "SCENE MEMORY UNAVAILABLE", px::hex(0xeeeee0));
    px::present();
    return;
  }
  memset(bg, 0, W * H * 2), memset(bg_back, 0, W * H * 2), memset(fg, 0, W * H * 2);
  water_tables();
  update_look();
  bg_work(true);
  last_ms = esphome::millis();
}

inline uint32_t stat_us = 0, stat_max = 0, stat_n = 0, stat_at = 0;

inline void frame() {
  if (!bg) return;
#ifdef MOOSE_LOG
  uint32_t t0 = esphome::micros();
#endif
  uint32_t now = esphome::millis();
  float dt = clampf((now - last_ms) / 1000.0f, 0.0f, 0.25f);
  last_ms = now;
  frame_no++;
  t_s += dt;
  cloud_off += dt * (0.25f + D.wind * 0.12f) * (L.windx >= 0 ? 1 : -1);
  handle_touch();
  if (rx_ms && now - rx_ms > 3600000) have_data = false, rx_ms = 0;
  step_plane(dt);
  nhits = 0;
  if (map_open) {
    draw_map();
  } else {
    const View &v = VIEWS[view_i];
    if (bg_dirty) bg_work(true), build_fg();     // first frame and viewpoint changes: all at once
    else if (fg_dirty) build_fg();
    else if (bg_wait > 0) bg_wait--;
    else bg_work(false);
    memcpy(px::buf, bg, W * v.hz * 2);
    draw_aurora(v);
    draw_fireworks(v, dt);
    render_water(v);
    if (L.ice && D.ice_frac > 0.9f) draw_winter(v, dt);
    else {
      draw_moose(v);
      draw_markers(v);
      draw_boats(v, dt);
      draw_loons(v, dt);
    }
    draw_plane(v);
    fog_bank(v);
    for (int i = 0; i < W * STRIP_Y; i++)
      if (fg[i]) px::buf[i] = fg[i];
    if (view_i == 1) {
      draw_flag(27, 39, 25, 13, 0);
      draw_flag(27, 57, 23, 13, 1);
    }
    weather(v, dt);
    if (label_text && now < label_until) px::label(W / 2, 4, label_text);
  }
  draw_strip();
  px::present();
#ifdef MOOSE_LOG
  uint32_t us = esphome::micros() - t0;
  stat_us += us, stat_n++;
  if (us > stat_max) stat_max = us;
  if (now - stat_at > 60000) {
    if (stat_n) ESP_LOGI("moosehead", "frame avg %u us, max %u us (%u frames)", (unsigned) (stat_us / stat_n), (unsigned) stat_max, (unsigned) stat_n);
    stat_us = stat_max = stat_n = 0;
    stat_at = now;
  }
#endif
}

}  // namespace moosehead

#pragma GCC pop_options
