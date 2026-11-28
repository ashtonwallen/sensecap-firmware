// Lighthouse: a keeper's life on a rocky point on the Maine coast, under Portland's real sky.
//   The keeper lights the lamp at sunset, keeps watch and logs the weather through the night,
//   runs the fog horn in fog, puts the lamp out after dawn and sleeps, then spends the afternoon
//   painting, fishing and drinking coffee on the bench. Weather, sunrise/sunset and the ships really
//   in Casco Bay come from the PC (companion/sensecap/lighthouse.py). Without it the weather is calm
//   and two lobster boats work the water.
// Touch: tap a ship = name and type; tap the keeper (or the house/tower he is in) = what he is doing;
//   tap the sky = weather; swipe up = log book; tap or swipe down closes it.
#pragma once

#include <strings.h>

#include "pixels.h"

namespace lighthouse {
using namespace px;

static const int HZ = 84;  // horizon row
static const int CX = 122, LAMP_Y = 43;
static const int HOUSE_DOOR = 145, TOWER_DOOR = 122, SHED_DOOR = 131;
static const int FISH_X = 95, POINT_X = 101, PAINT_X = 111, BENCH_X = 152;
static const int BOB_X = 84, BOB_Y = 127;

inline uint16_t *bg = nullptr;    // static scene for the current light
inline uint8_t *mask = nullptr;   // 1 = rocks and buildings (ships and waves stay behind them)
inline uint32_t frame_no = 0, last_ms = 0, built_ms = 0;
inline float tsec = 0;
inline bool need_rebuild = true;

inline uint32_t hsh(uint32_t a) {
  a ^= a >> 16;
  a *= 0x7feb352du;
  a ^= a >> 15;
  a *= 0x846ca68bu;
  a ^= a >> 16;
  return a;
}
inline uint16_t C(uint32_t c) { return hex(c); }
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline bool masked(int x, int y) { return x < 0 || y < 0 || x >= W || y >= H || mask[y * W + x]; }
inline void mput(int x, int y, uint16_t c) {
  if (!masked(x, y)) buf[y * W + x] = c;
}
inline uint16_t avg(uint16_t a, uint16_t b) { return ((a >> 1) & 0x7BEF) + ((b >> 1) & 0x7BEF); }

// ---- clock ----------------------------------------------------------------------------
inline bool time_ok = false;
inline int hh = 13, mi = 0, se = 0, mon = 11, doy = 0, last_doy = -1;
inline uint32_t epoch = 0;
inline int sunrise = 390, sunset = 975;
inline bool sun_from_pc = false;
// Portland, Maine, mid-month local clock time (minutes) used until the PC sends the real ones.
static const int16_t SR[12] = {430, 405, 415, 365, 325, 300, 310, 340, 375, 410, 390, 425};
static const int16_t SS[12] = {985, 1025, 1120, 1155, 1190, 1220, 1220, 1190, 1140, 1085, 975, 965};
static const char *const MON[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};

inline float now_f() { return hh * 60 + mi + se / 60.0f; }
inline bool in_window(float m, float a, float b) {
  a = fmodf(a + 1440, 1440);
  b = fmodf(b + 1440, 1440);
  return a <= b ? (m >= a && m < b) : (m >= a || m < b);
}
inline bool lamp_time() { return in_window(now_f(), sunset - 8, sunrise + 12); }
inline bool sleep_time() { return in_window(now_f(), sunrise + 35, sunrise + 35 + 320); }

// ---- weather --------------------------------------------------------------------------
struct Wx {
  float temp = 45, wind = 7, dir = 200, vis = 24000;
  int code = 1;
  bool have = false;
};
inline Wx wx;
inline bool rain() {
  int c = wx.code;
  return (c >= 51 && c <= 67) || (c >= 80 && c <= 82) || c >= 95;
}
inline bool snow() {
  int c = wx.code;
  return (c >= 71 && c <= 77) || c == 85 || c == 86;
}
inline bool fog() { return wx.code == 45 || wx.code == 48 || wx.vis < 1200; }
inline bool storm() { return wx.code >= 95; }
inline float cloudiness() {
  int c = wx.code;
  if (c == 0) return 0.08f;
  if (c == 1) return 0.3f;
  if (c == 2) return 0.55f;
  if (c == 45 || c == 48) return 1;
  return 0.9f;
}
inline const char *code_word(int c) {
  if (c >= 95) return "THUNDER";
  if ((c >= 71 && c <= 77) || c == 85 || c == 86) return "SNOW";
  if (c >= 80 && c <= 82) return "SHOWERS";
  if (c >= 61 && c <= 67) return "RAIN";
  if (c >= 51 && c <= 57) return "DRIZZLE";
  if (c == 45 || c == 48) return "FOG";
  if (c == 3) return "OVERCAST";
  if (c == 2) return "CLOUDY";
  if (c == 1) return "FAIR";
  return "CLEAR";
}
inline const char *sky_word() { return (fog() && wx.code < 51) ? "FOG" : code_word(wx.code); }
static const char *const DIR8[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
inline int dir8(float d) { return ((int) floorf((d + 22.5f) / 45.0f)) & 7; }
// Screen x component of the wind: the view faces east, so north is left and south is right.
inline float wind_x() { return cosf(wx.dir * 0.0174533f) * wx.wind; }
inline float wave_k() { return clampf(0.4f + wx.wind / 10.0f, 0.4f, 3.2f); }

// ---- light ----------------------------------------------------------------------------
inline float dl = 1, golden = 0, oc = 0;  // daylight 0..1, sunrise/sunset glow, overcast
inline uint16_t sky_top, sky_hor, sea_far, sea_near, fogc, glint_c, cloud_c, cloud_s, cloud_hi;
inline uint16_t sky_row[H], sea_row[H], glint_row[H], trough_row[H];
inline int16_t shore_x[H];

inline void compute_light() {
  float m = now_f();
  dl = std::min(clampf((m - (sunrise - 30)) / 55.0f, 0, 1), clampf(((sunset + 30) - m) / 55.0f, 0, 1));
  golden = std::max(1 - clampf(fabsf(m - sunrise) / 55.0f, 0, 1), 1 - clampf(fabsf(m - sunset) / 55.0f, 0, 1));
  oc = clampf((cloudiness() - 0.45f) / 0.45f, 0, 1);
  golden *= 1 - 0.75f * oc;
  sky_top = mix(C(0x060a1a), C(0x3b7bcc), dl);
  sky_hor = mix(C(0x17203c), C(0xb2d6ec), dl);
  sky_top = mix(sky_top, C(0x3d3f7e), golden * 0.55f);
  sky_hor = mix(sky_hor, C(0xf0965e), golden * 0.8f);
  sky_top = mix(sky_top, mix(C(0x11151d), C(0x7d8894), dl), oc);
  sky_hor = mix(sky_hor, mix(C(0x1d2128), C(0xa9b2bb), dl), oc * 0.9f);
  sea_far = mix(C(0x111a30), C(0x5b8ca6), dl);
  sea_near = mix(C(0x050b17), C(0x1c4d68), dl);
  sea_far = mix(sea_far, C(0xb07466), golden * 0.45f);
  sea_near = mix(sea_near, C(0x3a3050), golden * 0.3f);
  sea_far = mix(sea_far, mix(C(0x151a22), C(0x6e808a), dl), oc * 0.8f);
  sea_near = mix(sea_near, mix(C(0x070b12), C(0x2f4855), dl), oc * 0.8f);
  fogc = mix(C(0x1c2328), C(0xb6bfc3), dl);
  glint_c = mix(mix(C(0x4c5c80), C(0xdcecf6), dl), C(0xffc890), golden * 0.7f);
  cloud_c = mix(mix(C(0x1e2433), C(0xf3f5f8), dl), C(0xf6b69a), golden * 0.6f);
  cloud_s = mix(mix(C(0x141a26), C(0xc3cbd5), dl), C(0x8a6f8e), golden * 0.5f);
  cloud_hi = mix(mix(C(0x2c3348), C(0xffffff), dl), C(0xffd0a8), golden * 0.7f);
  if (oc > 0) {
    cloud_c = mix(cloud_c, mix(C(0x22262e), C(0xb9c0c7), dl), oc * 0.7f);
    cloud_s = mix(cloud_s, mix(C(0x161a20), C(0x8c959e), dl), oc * 0.7f);
    cloud_hi = mix(cloud_hi, cloud_c, oc * 0.6f);
  }
}
// A daylight colour as it looks now (darker at night, warmer at sunset, flatter when overcast).
inline uint16_t lit(uint32_t c) {
  uint16_t v = mix(C(c), C(0x0b1020), (1 - dl) * 0.72f);
  if (golden > 0.05f) v = mix(v, C(0xff9a5a), golden * 0.15f);
  if (oc > 0) v = mix(v, C(0x6a7078), oc * 0.12f * dl);
  return v;
}

// ---- background -----------------------------------------------------------------------
inline int rock_top(int x) {
  float t;
  if (x >= 114) t = 106;
  else if (x >= 92) t = 106 + (114 - x) * 0.68f;
  else t = 121 + (92 - x) * 1.2f;
  int j = (x < 113) ? (int) (hsh((x >> 1) ^ 0x51) % 3) - 1 : 0;
  return (int) t + j;
}
inline int ground(float x) {
  if (x >= 114) return 106;
  if (x >= 92) return (int) (106 + (114 - x) * 0.68f);
  return (int) (121 + (92 - x) * 1.2f);
}
inline void S(int x, int y, uint16_t c) {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  bg[y * W + x] = c;
  mask[y * W + x] = 1;
}
inline void SR_(int x, int y, int w, int h, uint16_t c) {
  for (int j = y; j < y + h; j++)
    for (int i = x; i < x + w; i++) S(i, j, c);
}

inline void build_bg() {
  compute_light();
  built_ms = millis();
  need_rebuild = false;
  memset(mask, 0, W * H);
  bool fg = fog();
  // sky
  for (int y = 0; y < HZ; y++) {
    float t = powf(y / (float) HZ, 1.4f);
    uint16_t c = mix(sky_top, sky_hor, t);
    if (fg) c = mix(c, fogc, 0.6f + 0.38f * t);
    sky_row[y] = c;
    for (int x = 0; x < W; x++) bg[y * W + x] = c;
  }
  // sea, lighter and hazier toward the horizon
  for (int y = HZ; y < H; y++) {
    float t = (y - HZ) / (float) (H - 1 - HZ);
    uint16_t c = mix(sea_far, sea_near, powf(t, 0.7f));
    uint16_t g = mix(c, glint_c, 0.55f - 0.2f * t);
    uint16_t tr = mix(c, C(0x000610), 0.3f);
    if (y == HZ) c = mix(c, sky_hor, 0.3f);
    if (fg) {
      float f = 0.97f - 0.6f * t;
      c = mix(c, fogc, f), g = mix(g, fogc, f), tr = mix(tr, fogc, f);
    }
    sea_row[y] = c, glint_row[y] = g, trough_row[y] = tr;
    for (int x = 0; x < W; x++) bg[y * W + x] = c;
  }
  // stars
  if (!fg && dl < 0.6f) {
    float b = (0.6f - dl) / 0.6f * (1 - cloudiness() * 0.85f);
    for (uint32_t i = 0; i < 80; i++) {
      uint32_t h = hsh(i * 2654435761u + 7);
      int x = h % W, y = (h >> 8) % (HZ - 10);
      float s = b * (0.3f + ((h >> 16) % 70) / 100.0f);
      bg[y * W + x] = mix(bg[y * W + x], C(0xffffff), clampf(s, 0, 1));
    }
  }
  // far island with its small light on the left horizon
  if (!fg) {
    uint16_t isl = mix(sky_hor, lit(0x2e3c3c), 0.55f);
    for (int x = 3; x <= 37; x++) {
      int h = 1 + (int) (2.5f * sinf((x - 3) / 34.0f * 3.14159f)) + (int) (hsh(x * 13) % 2);
      for (int y = HZ - h; y < HZ; y++) bg[y * W + x] = isl;
    }
    uint16_t tw = mix(sky_hor, lit(0xd8d4cc), 0.6f);
    for (int y = HZ - 8; y < HZ - 3; y++) bg[y * W + 31] = tw;
  }
  // rocks: granite with rockweed at the waterline and grass (or snow) on top
  bool snowy = snow() || (wx.have && wx.temp < 31 && wx.code >= 71 && wx.code <= 86);
  uint16_t rl = lit(0xb3a79c), rm = lit(0x857a72), rd = lit(0x544c49), weed = lit(0x6b5a2a), snowc = lit(0xe9eef2);
  uint16_t grass = (mon >= 5 && mon <= 9) ? lit(0x5d8a3c) : lit(0x9b8f5c), grass2 = (mon >= 5 && mon <= 9) ? lit(0x47702e) : lit(0x7d7148);
  for (int x = 54; x < W; x++) {
    int top = rock_top(x);
    for (int y = top; y < H; y++) {
      uint32_t h = hsh((uint32_t) (((x + (y / 3) * 2) / 4) * 977 + (y / 3) * 131));
      int v = h % 10, d = y - top;
      uint16_t c = v < 1 ? rd : (v < 7 ? rm : rl);
      if ((y % 3) == 2 && (h & 1)) c = rd;  // ledges
      if (hsh(x * 31 + (y >> 2) * 17) % 29 == 0) c = rd;
      if (y > 140 && v < 5) c = rd;
      if (d == 0) c = rl;
      if (x >= 111 && d < 2) c = snowy ? snowc : ((h & 4) ? grass : grass2);
      else if (snowy && d == 0) c = snowc;
      else if (x < 98 && d < 3 && (h & 3)) c = weed;
      S(x, y, c);
    }
  }
  // bench
  uint16_t wood = lit(0x6b4a2e);
  SR_(149, 103, 7, 1, wood);
  S(150, 104, wood), S(150, 105, wood), S(155, 104, wood), S(155, 105, wood);
  // tower
  uint16_t wh = lit(0xf2f0ea), wsh = lit(0xc4c1ba), whi = lit(0xffffff), dark = lit(0x26262a);
  for (int y = 50; y <= 105; y++) {
    int a = (int) roundf(4 + (y - 50) * (2.0f / 55));
    for (int i = -a; i <= a; i++) S(CX + i, y, i > a / 2 ? wsh : (i == -a ? whi : wh));
  }
  SR_(CX - 6, 48, 13, 2, dark);                      // gallery
  SR_(CX - 6, 44, 13, 1, dark);                      // rail
  for (int i = -6; i <= 6; i += 2) SR_(CX + i, 45, 1, 3, dark);
  SR_(CX - 3, 40, 7, 8, dark);                       // lantern frame (glass drawn per frame)
  SR_(CX - 3, 38, 7, 2, dark);                       // dome
  SR_(CX - 2, 37, 5, 1, dark);
  SR_(CX - 1, 36, 3, 1, dark);
  S(CX, 35, lit(0x5a5a60));
  SR_(CX, 32, 1, 3, dark);
  uint16_t door = lit(0x3a2f2a), win = lit(0x3a3f48);
  SR_(CX - 2, 100, 4, 6, door);
  SR_(CX - 1, 99, 2, 1, door);
  for (int wy : {90, 76, 62}) SR_(CX - 1, wy, 2, 3, win);
  // fog horn shed
  SR_(129, 100, 6, 6, wh);
  SR_(128, 98, 8, 2, lit(0xa8352d));
  SR_(130, 102, 2, 4, door);
  // keeper's house: white with a red roof and brick chimney
  SR_(136, 96, 22, 10, wh);
  for (int r = 0; r < 7; r++) SR_(139 - r / 2 - (r == 6), 89 + r, 16 + r + (r == 6) * 2, 1, (r & 1) ? lit(0x8f2b25) : lit(0xa8352d));
  SR_(149, 84, 3, 5, lit(0x8a3b2b));
  SR_(148, 83, 5, 1, lit(0x4a3a35));
  SR_(144, 99, 3, 7, lit(0x2f4a3a));
  SR_(137, 96, 1, 10, wsh);
  if (snowy) SR_(139, 88, 16, 1, snowc);
  if (fg)
    for (int i = 0; i < W * H; i++)
      if (mask[i]) bg[i] = mix(bg[i], fogc, i / W < 100 ? 0.35f : 0.18f);
  // where sea meets rock on each row, for the surf
  for (int y = 0; y < H; y++) {
    shore_x[y] = -1;
    if (y < 107) continue;
    for (int x = 50; x < 120; x++)
      if (mask[y * W + x]) {
        shore_x[y] = x;
        break;
      }
  }
}

// ---- ships ----------------------------------------------------------------------------
enum SType { T_TANKER, T_CARGO, T_FERRY, T_FISHING, T_SAILING, T_TUG, T_PASSENGER, T_BOAT, T_N };
static const char *const TYPE_NAME[T_N] = {"TANKER", "CARGO", "FERRY", "FISHING", "SAILING", "TUG", "PASSENGER", "BOAT"};
static const char *const SP_TANKER[] = {"..m...........", ".wy...........", ".ww...........", "hhhhhhhhhhhhhh",
                                        ".rrrrrrrrrrrr."};
static const char *const SP_CARGO[] = {"..m............", ".wy............", ".ww.cgocgocgo..", "hhhhhhhhhhhhhhh",
                                       ".rrrrrrrrrrrrr."};
static const char *const SP_FERRY[] = {"....m.....", "...wyyw...", ".wwwwwwww.", "wyywyywyyw", ".hhhhhhhh."};
static const char *const SP_FISHING[] = {".....m..", "....wy..", "....ww..", "wwwwwwww", ".hhhhhh."};
static const char *const SP_SAILING[] = {"...m...", "..sm...", "..sms..", ".ssms..", ".ssmss.", "sssmss.", "hhhhhhh",
                                         ".hhhhh."};
static const char *const SP_TUG[] = {".....m..", "....wy..", "...www..", "rrrrrrrr", ".hhhhhh."};
static const char *const SP_PASSENGER[] = {"........mm........", "....wwwwwwwwww....", "...wyyyyyyyyyyw...",
                                           "..wwwwwwwwwwwwww..", "wwyyyyyyyyyyyyyyww", ".hhhhhhhhhhhhhhhh."};
static const char *const SP_BOAT[] = {"...w..", "wwwww.", ".hhhh."};
static const char *const *const SPR[T_N] = {SP_TANKER, SP_CARGO, SP_FERRY, SP_FISHING, SP_SAILING, SP_TUG, SP_PASSENGER, SP_BOAT};
static const uint8_t SPR_N[T_N] = {5, 5, 5, 5, 8, 5, 6, 3};
static const char *const SKEYS = "hrwymcgos";
static const uint32_t SPAL[T_N][9] = {
    {0x2b2f36, 0x8a2e2a, 0xe8e6e0, 0x4a5666, 0x3a3a3a, 0, 0, 0, 0},
    {0x2c3e5a, 0x8a2e2a, 0xe8e6e0, 0x4a5666, 0x3a3a3a, 0xc0503a, 0x3f7a5a, 0xd09a3a, 0},
    {0x1f4f6f, 0, 0xf0f0ea, 0x34485a, 0x333333, 0, 0, 0, 0},
    {0x2f5f7a, 0x8a2e2a, 0xe8e4da, 0x4a5666, 0x3a3a3a, 0, 0, 0, 0},
    {0xe0ddd5, 0, 0xf4f2ea, 0, 0x5a4a3a, 0, 0, 0, 0xf4f2ea},
    {0x222222, 0xb03a2e, 0xeeeeee, 0x4a5666, 0x222222, 0, 0, 0, 0},
    {0x1d2633, 0x8a2e2a, 0xf6f6f2, 0x2f3f55, 0x8a2e2a, 0, 0, 0, 0},
    {0x5a6a7a, 0, 0xe4e2dc, 0, 0x444444, 0, 0, 0, 0},
};

struct Ship {
  bool live = false, seen = false, left = false, fake = false;
  uint32_t mmsi = 0;
  char name[24] = {0};
  uint8_t type = T_BOAT;
  float x = 0, y = 0, tx = 0, ty = 0, vx = 0, vy = 0, sog = 0, wait = 0;
  int bx = 0, by = 0, bw = 0, bh = 0;  // where it was drawn, for taps
  bool drawn = false;
};
static const int MAXS = 16;
inline Ship ships[MAXS];
inline Ship fakes[2];
inline uint32_t ships_ms = 0;
inline uint32_t seen_today[128];
inline int seen_n = 0;
inline bool use_fakes() { return !ships_ms || millis() - ships_ms > 600000; }

inline int ship_sx(float x01) { return 4 + (int) (x01 * 152); }
inline int ship_sy(float y01) { return HZ + 2 + (int) (powf(clampf(y01, 0, 1), 1.3f) * 70); }

inline void note_seen(uint32_t mmsi) {
  for (int i = 0; i < seen_n; i++)
    if (seen_today[i] == mmsi) return;
  if (seen_n < 128) seen_today[seen_n++] = mmsi;
}

inline void msprite(int x, int y, const char *const *rows, int n, const char *keys, const uint16_t *cols, bool flip) {
  int nk = strlen(keys);
  for (int j = 0; j < n; j++) {
    int w = strlen(rows[j]);
    for (int i = 0; i < w; i++) {
      char ch = rows[j][flip ? w - 1 - i : i];
      if (ch == '.') continue;
      for (int k = 0; k < nk; k++)
        if (keys[k] == ch) {
          mput(x + i, y + j, cols[k]);
          break;
        }
    }
  }
}

inline void draw_ship(Ship &s) {
  s.drawn = false;
  int t = s.type < T_N ? s.type : T_BOAT;
  const char *const *rows = SPR[t];
  int n = SPR_N[t], w = strlen(rows[0]);
  int sx = ship_sx(s.x), sy = ship_sy(s.y);
  int left = sx - w / 2, top = sy - n + 1;
  bool fg = fog();
  float fa = fg ? clampf(1.05f - 0.8f * s.y, 0, 1) : clampf(0.4f * (1 - s.y * 2.5f), 0, 0.4f);
  if (fa > 0.9f) return;
  bool night = dl < 0.35f;
  uint16_t haze = fg ? fogc : sea_far;
  uint16_t cols[9];
  for (int k = 0; k < 9; k++) {
    uint16_t c = lit(SPAL[t][k]);
    if (k == 3 && night) c = C(0xffcf6a);  // windows lit
    cols[k] = fa > 0 ? mix(c, haze, fa) : c;
  }
  bool moving = s.fake ? s.wait <= 0 : s.sog > 0.8f;
  // wake behind the stern
  if (moving && sy < H) {
    int st = s.left ? left + w : left - 1, dir = s.left ? 1 : -1;
    for (int i = 0; i < 4 + (int) (s.y * 4); i++)
      if (hsh(i * 7 + (frame_no >> 2) + s.mmsi) & 1) mput(st + dir * i, sy - (i & 1), glint_row[std::min(H - 1, sy)]);
  }
  msprite(left, top, rows, n, SKEYS, cols, s.left);
  if (night && fa < 0.7f) {
    // masthead light, side light and a streak of it on the water
    int mx = -1;
    for (int i = 0; i < w; i++)
      if (rows[0][i] != '.') mx = s.left ? left + w - 1 - i : left + i;
    if (mx >= 0) mput(mx, top - 1, C(0xfff4d0));
    int bow = s.left ? left : left + w - 1;
    mput(bow, sy - 1, s.left ? C(0xff4030) : C(0x30ff70));
    if ((frame_no >> 3) & 1) mput(mx, sy + 2, avg(C(0xfff4d0), sea_row[std::min(H - 1, sy + 2)]));
  }
  if (s.fake && s.wait > 0) {  // lobster buoy beside the boat while hauling
    int bx = s.left ? left - 2 : left + w + 1;
    mput(bx, sy - 1, lit(0xe0c030)), mput(bx, sy, lit(0xc03a2a));
  }
  s.bx = left, s.by = top, s.bw = w, s.bh = n, s.drawn = true;
}

inline void sim_ships(float dt) {
  for (auto &s : ships) {
    if (!s.live) continue;
    float ddx = s.vx / 60 * dt, ddy = s.vy / 60 * dt;
    s.tx += ddx, s.ty += ddy, s.x += ddx, s.y += ddy;
    float a = std::min(1.0f, dt * 0.3f);
    s.x += (s.tx - s.x) * a, s.y += (s.ty - s.y) * a;
    if (s.vx < -0.002f) s.left = true;
    else if (s.vx > 0.002f) s.left = false;
  }
  if (!use_fakes()) return;
  for (auto &s : fakes) {
    if (s.wait > 0) {
      s.wait -= dt;
      continue;
    }
    float dx = s.tx - s.x, dy = s.ty - s.y, d = sqrtf(dx * dx + dy * dy);
    if (d < 0.01f) {
      s.wait = frange(25, 80);
      s.tx = frange(0.04f, 0.45f), s.ty = frange(0.35f, 0.85f);
      continue;
    }
    float sp = 0.012f * dt;
    s.x += dx / d * sp, s.y += dy / d * sp * 0.6f;
    s.left = dx < 0;
  }
}

// ---- keeper ---------------------------------------------------------------------------
enum Loc { L_GROUND, L_HOUSE, L_GALLERY, L_SHED, L_UP, L_DOWN };
enum Act { A_SLEEP, A_LIGHT, A_DOUSE, A_TEND, A_WATCH, A_LOG, A_HORN, A_PAINT, A_FISH, A_COFFEE, A_READ, A_WALK, A_COUNT };
static const char *const ACT_NAME[A_COUNT] = {"SLEEP",   "LAMP LIGHTING", "LAMP OUT", "LAMP CARE", "WATCH",   "WEATHER LOG",
                                              "FOG HORN", "PAINTING",      "FISHING",  "COFFEE",    "READING", "WALK"};
enum Pose { P_STAND, P_WALK, P_SIT, P_WAVE, P_GLASS, P_WRITE, P_FISH, P_PAINT, P_MUG, P_REACH };
struct Keeper {
  Loc loc = L_HOUSE;
  float x = HOUSE_DOOR, gx = 0, climb = 0, t = 0, dur = 0, walk_x = 0, wait = 0;
  bool right = true;
  int act = -1, last = -1, pose = P_STAND;
  int bx = 0, by = 0;
};
inline Keeper k;
inline bool lamp_on = false;
inline int log_slot = -1;
inline float paint_p = 0;
inline int fish_stage = 0, fish_today = 0, fish_lost = 0, paintings = 0;
inline float fish_t = 0;

struct LogE {
  int16_t min;
  int8_t temp;
  uint8_t code, wind, dir;
  bool have;
};
inline LogE logs[8];
inline int log_n = 0;
inline void add_log() {
  for (int i = 7; i > 0; i--) logs[i] = logs[i - 1];
  logs[0] = {(int16_t) (hh * 60 + mi), (int8_t) clampf(wx.temp, -99, 120), (uint8_t) wx.code,
             (uint8_t) clampf(wx.wind, 0, 199), (uint8_t) dir8(wx.dir), wx.have};
  if (log_n < 8) log_n++;
}

inline bool near_ship() {
  if (use_fakes()) {
    for (auto &s : fakes)
      if (s.y > 0.55f) return true;
    return false;
  }
  for (auto &s : ships)
    if (s.live && s.y > 0.55f && ship_sx(s.x) < 100) return true;
  return false;
}

inline void start(int a) {
  if (k.act >= 0) k.last = k.act;
  k.act = a, k.t = 0, k.wait = 0, k.pose = P_STAND;
  switch (a) {
    case A_TEND: k.dur = frange(40, 70), k.walk_x = frange(-5, 5); break;
    case A_WATCH: k.dur = frange(50, 100); break;
    case A_PAINT: k.dur = frange(240, 420), paint_p = 0; break;
    case A_FISH: k.dur = frange(240, 480), fish_stage = 0, fish_t = frange(15, 40); break;
    case A_COFFEE: k.dur = frange(120, 240); break;
    case A_READ: k.dur = frange(150, 300); break;
    case A_WALK: k.dur = 3, k.walk_x = frange(96, 158); break;
    default: k.dur = 0;
  }
}
inline void done() { k.last = k.act, k.act = -1; }

inline int urgent() {
  bool lt = lamp_time();
  if (lt && !lamp_on) return A_LIGHT;
  if (!lt && lamp_on) return A_DOUSE;
  if (fog()) return A_HORN;
  if (sleep_time()) return A_SLEEP;
  return -1;
}
inline int decide() {
  int u = urgent();
  if (u >= 0) return u;
  if ((int) (now_f() / 180) != log_slot) return A_LOG;
  bool night = lamp_time(), wet = rain() || snow(), windy = wx.wind > 22;
  int w[A_COUNT] = {0};
  if (night) {
    w[A_WATCH] = 3, w[A_TEND] = 2, w[A_READ] = 2, w[A_COFFEE] = wet ? 0 : 1;
  } else {
    w[A_PAINT] = (wet || windy) ? 0 : 2, w[A_FISH] = (wet || windy) ? 0 : 3, w[A_COFFEE] = wet ? 0 : 2;
    w[A_WALK] = wet ? 0 : 1, w[A_WATCH] = 1, w[A_READ] = wet ? 4 : 1;
  }
  if (k.last >= 0 && k.last < A_COUNT) w[k.last] = 0;
  int sum = 0;
  for (int i = 0; i < A_COUNT; i++) sum += w[i];
  if (sum <= 0) return A_READ;
  int r = (int) (rnd() % sum);
  for (int i = 0; i < A_COUNT; i++)
    if ((r -= w[i]) < 0) return i;
  return A_READ;
}

// Moves the keeper one step toward a place. True once there.
inline bool travel(Loc dest, float dx, float dt) {
  switch (k.loc) {
    case L_HOUSE:
      if (dest == L_HOUSE) return true;
      k.loc = L_GROUND, k.x = HOUSE_DOOR;
      return false;
    case L_SHED:
      if (dest == L_SHED) return true;
      k.loc = L_GROUND, k.x = SHED_DOOR;
      return false;
    case L_GALLERY:
      if (dest == L_GALLERY) return true;
      if (fabsf(k.gx) > 0.3f) {
        k.right = k.gx < 0;
        k.gx -= copysignf(std::min(fabsf(k.gx), 3 * dt), k.gx);
        k.pose = P_WALK;
        return false;
      }
      k.loc = L_DOWN, k.climb = 1;
      return false;
    case L_UP:
      k.climb += dt / 10;
      if (k.climb >= 1) k.loc = L_GALLERY, k.gx = 0;
      return false;
    case L_DOWN:
      k.climb -= dt / 10;
      if (k.climb <= 0) k.loc = L_GROUND, k.x = TOWER_DOOR;
      return false;
    case L_GROUND: {
      float target = dest == L_HOUSE ? HOUSE_DOOR : dest == L_GALLERY ? TOWER_DOOR : dest == L_SHED ? SHED_DOOR : dx;
      float d = target - k.x;
      if (fabsf(d) < 0.5f) {
        k.x = target;
        if (dest == L_GROUND) return true;
        if (dest == L_HOUSE) k.loc = L_HOUSE;
        else if (dest == L_GALLERY) k.loc = L_UP, k.climb = 0;
        else k.loc = L_SHED;
        return false;
      }
      k.right = d > 0;
      k.x += copysignf(std::min(fabsf(d), 5 * dt), d);
      k.pose = P_WALK;
      return false;
    }
  }
  return false;
}

// ---- gulls ----------------------------------------------------------------------------
enum { G_CIRCLE, G_TO_PERCH, G_PERCH, G_TO_CIRCLE, G_DIVE, G_FLEE, G_AWAY };
struct Gull {
  float x = 0, y = 0, tx = 0, ty = 0, a = 0, cx = 60, cy = 40, r = 25, spd = 0.5f, t = 0;
  int st = G_CIRCLE, perch = -1;
  bool carry = false, left = false;
};
inline Gull gulls[3];
inline void perch_pos(int i, float &x, float &y) {
  switch (i) {
    case 0: x = 141, y = 88; break;
    case 1: x = 148, y = 88; break;
    case 2: x = 132, y = 97; break;
    case 3: x = 127, y = 43; break;
    default: x = 76, y = rock_top(76) - 1; break;
  }
}
inline bool perch_free(int p, int self) {
  if (p == 3 && (k.loc == L_GALLERY || lamp_on)) return false;
  for (int i = 0; i < 3; i++)
    if (i != self && gulls[i].perch == p && (gulls[i].st == G_PERCH || gulls[i].st == G_TO_PERCH)) return false;
  return true;
}
inline void gull_circle(Gull &g) {
  g.cx = frange(20, 110), g.cy = frange(18, 60), g.r = frange(14, 34), g.a = frand() * 6.283f;
  g.spd = frange(0.35f, 0.7f) * ((rnd() & 1) ? 1 : -1);
  g.tx = g.cx + g.r * cosf(g.a), g.ty = g.cy + g.r * 0.4f * sinf(g.a);
  g.st = G_TO_CIRCLE, g.perch = -1;
}
inline bool gull_steal(float hx, float hy) {
  for (auto &g : gulls)
    if (g.st == G_CIRCLE) {
      g.st = G_DIVE, g.tx = hx, g.ty = hy;
      return true;
    }
  return false;
}
inline void sim_gulls(float dt) {
  bool rest = dl < 0.25f || storm() || (rain() && wx.wind > 20);
  for (int i = 0; i < 3; i++) {
    Gull &g = gulls[i];
    switch (g.st) {
      case G_CIRCLE:
        g.a += g.spd * dt;
        g.left = (g.spd > 0) == (sinf(g.a) > 0);
        g.x = g.cx + g.r * cosf(g.a), g.y = g.cy + g.r * 0.4f * sinf(g.a);
        g.t -= dt;
        if (rest || g.t < 0) {
          for (int tries = 0; tries < 6; tries++) {
            int p = irange(0, 4);
            if (perch_free(p, i)) {
              g.perch = p;
              perch_pos(p, g.tx, g.ty);
              g.st = G_TO_PERCH;
              break;
            }
          }
          if (g.st == G_CIRCLE) g.t = 10;
        }
        break;
      case G_PERCH:
        g.t -= dt;
        if (g.perch == 3 && !perch_free(3, i)) g.t = -1;
        if (!rest && g.t < 0) gull_circle(g);
        break;
      case G_AWAY:
        g.t -= dt;
        if (g.t < 0) g.x = -10, g.y = 30, g.carry = false, gull_circle(g);
        break;
      default: {
        float dx = g.tx - g.x, dy = g.ty - g.y, d = sqrtf(dx * dx + dy * dy);
        float sp = (g.st == G_DIVE ? 30 : 18) * dt;
        if (d <= sp + 0.3f) {
          g.x = g.tx, g.y = g.ty;
          if (g.st == G_TO_PERCH) g.st = G_PERCH, g.t = frange(40, 150);
          else if (g.st == G_TO_CIRCLE) g.st = G_CIRCLE, g.t = frange(30, 90);
          else if (g.st == G_DIVE) g.carry = true, fish_lost++, g.st = G_FLEE, g.tx = -15, g.ty = frange(10, 40);
          else if (g.st == G_FLEE) g.st = G_AWAY, g.t = frange(20, 40);
        } else {
          g.x += dx / d * sp, g.y += dy / d * sp;
          g.left = dx < 0;
        }
      }
    }
  }
}

// ---- weather effects, smoke, little things ----------------------------------------------
struct Cloud {
  float x = 0, y = 0;
  int w = 0, h = 0;
  uint32_t seed = 0;
  bool live = false;
};
inline Cloud clouds[8];
inline float cloud_vx() {
  float v = wind_x() * 0.04f;
  if (fabsf(v) < 0.12f) v = v < 0 ? -0.12f : 0.12f;
  return v;
}
inline void spawn_cloud(Cloud &c, bool anywhere) {
  bool big = oc > 0.3f;
  c.w = big ? irange(34, 64) : irange(16, 40);
  c.h = big ? irange(6, 11) : irange(4, 8);
  c.y = frange(8, HZ - 16), c.seed = rnd(), c.live = true;
  c.x = anywhere ? frange(-20, 150) : (cloud_vx() >= 0 ? -c.w : W);
}
inline int cloud_target() { return fog() ? 0 : (int) (cloudiness() * 8 + 0.5f); }
inline float cloud_spawn_t = 0;
inline void sim_clouds(float dt) {
  int live = 0, want = cloud_target();
  float vx = cloud_vx();
  for (auto &c : clouds) {
    if (!c.live) continue;
    c.x += vx * dt * (0.7f + (c.seed % 5) * 0.1f);
    if (c.x > W + 2 || c.x < -c.w - 2) {
      c.live = false;
      continue;
    }
    live++;
  }
  cloud_spawn_t -= dt;
  if (live < want && cloud_spawn_t < 0) {
    for (auto &c : clouds)
      if (!c.live) {
        spawn_cloud(c, false);
        break;
      }
    cloud_spawn_t = frange(8, 30) / std::max(0.3f, fabsf(vx) * 3);
  }
  if (live > want + 1)  // weather cleared: let one go (it drifts off on its own)
    for (auto &c : clouds)
      if (c.live && (c.x < -c.w / 2 || c.x > W - c.w / 2)) {
        c.live = false;
        break;
      }
}
inline void draw_cloud(const Cloud &c) {
  for (int i = 0; i < c.w; i++) {
    float u = (i + 0.5f) / c.w;
    int ht = (int) (c.h * powf(sinf(u * 3.14159f), 0.6f)) + (int) (hsh(c.seed + i / 4) % 3);
    int x = (int) c.x + i, yb = (int) c.y;
    for (int j = 0; j < ht; j++) {
      int y = yb - j;
      if (y >= HZ - 1) continue;
      mput(x, y, j == 0 ? cloud_s : (j == ht - 1 ? cloud_hi : cloud_c));
    }
  }
}

struct Particle {
  float x = 0, y = 0, vx = 0, vy = 0, life = 0;
};
inline Particle drops[40], puffs[10], spray[12], zs[4];
inline float puff_t = 0, z_t = 0, spray_t = 0, flash_t = 20, horn_t = 0;
inline int flash_frames = 0, bolt_x = 50;

inline int precip_n() {
  int c = wx.code;
  if (c >= 95) return 40;
  if (c == 75 || c == 86) return 40;
  if (c == 65 || c == 82) return 36;
  if (c == 73) return 28;
  if (c == 63 || c == 81 || c == 66 || c == 67) return 26;
  if (c == 61 || c == 80 || c == 85) return 18;
  if (c == 71 || c == 77) return 16;
  if (c >= 51 && c <= 57) return 10;
  return 0;
}
inline void sim_precip(float dt) {
  int n = precip_n();
  bool sn = snow();
  float wxv = wind_x();
  for (int i = 0; i < n; i++) {
    Particle &p = drops[i];
    if (p.life <= 0) {
      p.x = frange(-20, W + 20), p.y = frange(-10, H), p.life = 1;
      continue;
    }
    if (sn) p.x += (wxv * 0.5f + sinf(tsec * 1.3f + i) * 4) * dt, p.y += (10 + (i % 3) * 4) * dt;
    else p.x += wxv * 1.5f * dt, p.y += 110 * dt;
    if (p.y > H || p.x < -25 || p.x > W + 25) p.x = frange(-20, W + 20), p.y = frange(-12, -2);
  }
}
inline void draw_precip() {
  int n = precip_n();
  if (!n) return;
  bool sn = snow();
  uint16_t c = sn ? mix(C(0xf4f8ff), C(0x6a7488), 1 - dl) : mix(C(0x9fb4c8), C(0x3a4658), 1 - dl);
  float sl = wind_x() * 1.5f / 110;
  for (int i = 0; i < n; i++) {
    Particle &p = drops[i];
    int x = (int) p.x, y = (int) p.y;
    if (sn) {
      put(x, y, c);
      if (i % 4 == 0) put(x + 1, y, c);
    } else {
      put(x, y, c), put(x - (int) (sl * 2), y - 1, c), put(x - (int) (sl * 3), y - 2, c);
    }
  }
}

// ---- state ----------------------------------------------------------------------------
struct Label {
  char a[30] = {0}, b[30] = {0};
  int x = 80, y = 10;
  uint32_t until = 0;
};
inline Label lab;
inline bool log_open = false;
inline uint32_t log_until = 0;
inline float sun_x = -100, moon_x = -100;
inline bool sun_vis = false, moon_vis = false;

inline void show_label(const char *a, const char *b, int x, int y) {
  snprintf(lab.a, sizeof lab.a, "%s", a);
  snprintf(lab.b, sizeof lab.b, "%s", b ? b : "");
  int w = std::max(text_width(lab.a), text_width(lab.b));
  lab.x = std::max(w / 2 + 4, std::min(W - w / 2 - 4, x));
  lab.y = std::max(4, std::min(H - 24, y));
  lab.until = millis() + 5000;
}

inline void init() {
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  mask = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  const char *names[2] = {"MARY ELLEN", "SEA SMOKE"};
  for (int i = 0; i < 2; i++) {
    Ship &s = fakes[i];
    s.live = s.fake = true, s.type = T_FISHING, s.mmsi = 1 + i;
    snprintf(s.name, sizeof s.name, "%s", names[i]);
    s.x = s.tx = frange(0.05f, 0.4f), s.y = s.ty = frange(0.4f, 0.8f), s.wait = frange(5, 40);
  }
  for (int i = 0; i < 3; i++) gull_circle(gulls[i]), gulls[i].x = gulls[i].tx, gulls[i].y = gulls[i].ty;
  gulls[2].st = G_PERCH, gulls[2].perch = 0, gulls[2].t = 60;
  perch_pos(0, gulls[2].x, gulls[2].y);
  for (auto &c : clouds) c.live = false;
  build_bg();
  for (int i = 0; i < cloud_target(); i++) spawn_cloud(clouds[i], true);
}

// Called once a second from YAML with the local time.
inline void set_time(bool valid, int h, int m, int s, int month, int day_of_year, uint32_t ts) {
  if (!valid) return;
  bool was = time_ok;
  time_ok = true, hh = h, mi = m, se = s, mon = month, doy = day_of_year, epoch = ts;
  if (!sun_from_pc && mon >= 1 && mon <= 12) sunrise = SR[mon - 1], sunset = SS[mon - 1];
  if (!was) need_rebuild = true;
  if (last_doy != doy) {
    if (last_doy >= 0) fish_today = fish_lost = paintings = seen_n = 0;
    last_doy = doy;
  }
}

// Lines from lighthouse.py:
//   wx <TAB> tempF code is_day wind_mph wind_dir_deg visibility_m sunrise_min sunset_min
//   ships <TAB> count            (starts a full list; ships missing from it are dropped)
//   ship <TAB> mmsi name type x01 y01 vx01_per_min vy01_per_min speed_kn
inline void update(const std::string &data) {
  size_t s = 0;
  bool batch = false;
  while (s < data.size()) {
    size_t e = data.find('\n', s);
    if (e == std::string::npos) e = data.size();
    std::string line = data.substr(s, e - s);
    s = e + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::string f[10];
    int n = split(line, f, 10);
    if (f[0] == "wx" && n >= 9) {
      wx.temp = strtof(f[1].c_str(), nullptr), wx.code = atoi(f[2].c_str());
      wx.wind = strtof(f[4].c_str(), nullptr), wx.dir = strtof(f[5].c_str(), nullptr);
      wx.vis = strtof(f[6].c_str(), nullptr), wx.have = true;
      int sr = atoi(f[7].c_str()), ss = atoi(f[8].c_str());
      if (sr > 0 && ss > sr) sunrise = sr, sunset = ss, sun_from_pc = true;
      need_rebuild = true;
    } else if (f[0] == "ships") {
      batch = true, ships_ms = millis();
      for (auto &sh : ships) sh.seen = false;
    } else if (f[0] == "ship" && n >= 9) {
      uint32_t mmsi = strtoul(f[1].c_str(), nullptr, 10);
      Ship *sh = nullptr;
      for (auto &x : ships)
        if (x.live && x.mmsi == mmsi) sh = &x;
      bool fresh = !sh;
      if (!sh)
        for (auto &x : ships)
          if (!x.live) {
            sh = &x;
            break;
          }
      if (!sh) continue;
      sh->live = sh->seen = true, sh->mmsi = mmsi, sh->fake = false;
      snprintf(sh->name, sizeof sh->name, "%s", f[2].c_str());
      sh->type = T_BOAT;
      for (int t = 0; t < T_N; t++)
        if (strcasecmp(f[3].c_str(), TYPE_NAME[t]) == 0) sh->type = t;
      sh->tx = strtof(f[4].c_str(), nullptr), sh->ty = strtof(f[5].c_str(), nullptr);
      sh->vx = strtof(f[6].c_str(), nullptr), sh->vy = strtof(f[7].c_str(), nullptr);
      sh->sog = strtof(f[8].c_str(), nullptr);
      if (fresh) sh->x = sh->tx, sh->y = sh->ty, sh->left = sh->vx < 0;
      note_seen(mmsi);
    }
  }
  if (batch)
    for (auto &sh : ships)
      if (sh.live && !sh.seen) sh.live = false;
}

// ---- simulation -----------------------------------------------------------------------
inline void hand_pos(float &hx, float &hy) {
  int by = ground(k.x) - 1;
  hx = k.x + (k.right ? 2 : -2), hy = by - 3;
}

inline void sim_fish(float dt) {
  fish_t -= dt;
  switch (fish_stage) {
    case 0:
      if (fish_t < 0) fish_stage = 1, fish_t = 1.6f;  // a bite
      break;
    case 1:
      if (fish_t < 0) {
        if (rnd() % 100 < 60) fish_stage = 2, fish_t = 1.0f;
        else fish_stage = 0, fish_t = frange(20, 60);  // got away
      }
      break;
    case 2:
      if (fish_t < 0) {
        float hx, hy;
        hand_pos(hx, hy);
        if (rnd() % 100 < 35 && gull_steal(hx, hy - 1)) fish_stage = 3, fish_t = 8;
        else fish_today++, fish_stage = 0, fish_t = frange(25, 70);
      }
      break;
    case 3:
      if (fish_t < 0) fish_stage = 0, fish_t = frange(25, 70);
      break;
  }
}

inline void sim_keeper(float dt) {
  int u = urgent();
  if (u >= 0 && u != k.act && k.act != A_LIGHT && k.act != A_DOUSE) start(u);
  if (k.act < 0) start(decide());
  switch (k.act) {
    case A_SLEEP:
      if (!travel(L_HOUSE, 0, dt)) break;
      if (!sleep_time()) done();
      break;
    case A_LIGHT:
    case A_DOUSE:
      if (!travel(L_GALLERY, 0, dt)) break;
      k.right = false, k.pose = P_REACH, k.t += dt;
      if (k.t > 4) {
        lamp_on = k.act == A_LIGHT;
        done();
      }
      break;
    case A_TEND:
      if (!travel(L_GALLERY, 0, dt)) break;
      k.t += dt;
      if (fabsf(k.gx - k.walk_x) > 0.3f) {
        k.right = k.walk_x > k.gx;
        k.gx += copysignf(std::min(fabsf(k.walk_x - k.gx), 2.5f * dt), k.walk_x - k.gx);
        k.pose = P_WALK;
      } else {
        k.pose = P_REACH;
        k.wait -= dt;
        if (k.wait < 0) k.walk_x = frange(-5, 5), k.wait = frange(3, 8);
      }
      if (k.t > k.dur) done();
      break;
    case A_WATCH:
      if (!travel(lamp_time() ? L_GALLERY : L_GROUND, POINT_X, dt)) break;
      k.t += dt, k.right = false;
      k.pose = (near_ship() && fmodf(k.t, 9) < 3) ? P_WAVE : P_GLASS;
      if (k.t > k.dur) done();
      break;
    case A_LOG:
      if (!travel(L_GROUND, POINT_X, dt)) break;
      k.right = false, k.t += dt;
      k.pose = k.t < 4 ? P_GLASS : P_WRITE;
      if (k.t > 10) {
        add_log();
        log_slot = (int) (now_f() / 180);
        done();
      }
      break;
    case A_HORN:
      if (!travel(L_SHED, 0, dt)) break;
      if (!fog()) done();
      break;
    case A_PAINT:
      if (!travel(L_GROUND, PAINT_X, dt)) break;
      k.right = false, k.pose = P_PAINT, k.t += dt;
      paint_p = k.t / k.dur;
      if (k.t > k.dur) paintings++, done();
      break;
    case A_FISH:
      if (!travel(L_GROUND, FISH_X, dt)) break;
      k.right = false, k.t += dt;
      sim_fish(dt);
      k.pose = fish_stage == 3 ? P_WAVE : P_FISH;
      if (k.t > k.dur && fish_stage == 0) done();
      break;
    case A_COFFEE:
      if (!travel(L_GROUND, BENCH_X, dt)) break;
      k.right = false, k.pose = P_SIT, k.t += dt;
      if (k.t > k.dur) done();
      break;
    case A_READ:
      if (!travel(L_HOUSE, 0, dt)) break;
      k.t += dt;
      if (k.t > k.dur) done();
      break;
    case A_WALK:
      if (!travel(L_GROUND, k.walk_x, dt)) break;
      k.pose = P_STAND, k.t += dt;
      if (k.t > 6) {
        k.t = 0;
        if (--k.dur <= 0) done();
        else k.walk_x = frange(96, 158);
      }
      break;
  }
}

inline bool awake() { return !(k.act == A_SLEEP && k.loc == L_HOUSE); }
inline bool horn_on() { return k.act == A_HORN && k.loc == L_SHED; }

inline void sim_bits(float dt) {
  // chimney smoke when it's cold
  bool cold = wx.have ? wx.temp < 62 : (mon <= 5 || mon >= 10);
  puff_t -= dt;
  if (cold && puff_t < 0) {
    for (auto &p : puffs)
      if (p.life <= 0) {
        p.x = 150, p.y = 82, p.life = 5, p.vx = wind_x() * 0.15f, p.vy = -3;
        break;
      }
    puff_t = 1.3f;
  }
  for (auto &p : puffs)
    if (p.life > 0) p.x += p.vx * dt + sinf(tsec + p.life) * 0.3f * dt, p.y += p.vy * dt, p.life -= dt;
  // z's from the bedroom window
  z_t -= dt;
  if (!awake() && z_t < 0) {
    for (auto &p : zs)
      if (p.life <= 0) {
        p.x = 153, p.y = 96, p.life = 3.5f;
        break;
      }
    z_t = 2.5f;
  }
  for (auto &p : zs)
    if (p.life > 0) p.x += 2 * dt, p.y -= 4 * dt, p.life -= dt;
  // spray on the rocks in a blow
  spray_t -= dt;
  if (wx.wind > 16 && spray_t < 0) {
    int y = irange(112, 155);
    if (shore_x[y] > 0)
      for (int i = 0; i < 4; i++)
        for (auto &p : spray)
          if (p.life <= 0) {
            p.x = shore_x[y] - 1, p.y = y, p.vx = frange(-4, 2), p.vy = frange(-14, -6), p.life = 0.9f;
            break;
          }
    spray_t = frange(1, 5) * 20 / wx.wind;
  }
  for (auto &p : spray)
    if (p.life > 0) p.x += p.vx * dt, p.y += p.vy * dt, p.vy += 25 * dt, p.life -= dt;
  // thunder storms: a bolt now and then
  if (storm()) {
    flash_t -= dt;
    if (flash_t < 0) flash_frames = 3, bolt_x = irange(10, 90), flash_t = frange(15, 50);
  }
  if (horn_on()) horn_t += dt;
  else horn_t = 0;
}

// ---- drawing --------------------------------------------------------------------------
static const char *const K_STAND[] = {"..cc.", ".cccc", "..ss.", "..ww.", ".bbb.", "bbbbb", "sbbbs", ".k.k.", ".k.k."};
static const char *const K_WALK[] = {"..cc.", ".cccc", "..ss.", "..ww.", ".bbb.", "bbbbb", "sbbbs", ".k.k.", "k...k"};
static const char *const K_SIT[] = {"..cc.", ".cccc", "..ss.", "..ww.", ".bbb.", "bbbbb", ".bbkk", "...k.", "...k."};

inline void draw_keeper() {
  if (k.loc != L_GROUND && k.loc != L_GALLERY) return;
  int cx = k.loc == L_GALLERY ? CX + (int) lroundf(k.gx) : (int) lroundf(k.x);
  int by = k.loc == L_GALLERY ? 47 : ground(k.x) - 1;
  int x0 = cx - 2, y0 = by - 8;
  const char *const *rows = K_STAND;
  if (k.pose == P_WALK) rows = ((int) (tsec * 5) & 1) ? K_WALK : K_STAND;
  else if (k.pose == P_SIT) rows = K_SIT;
  bool wet = rain() || snow() || fog();
  uint16_t skin = lit(0xe2b48c), coat = lit(wet ? 0xe0b02a : 0x2f4468), dark = lit(0x2a2622);
  uint16_t pal[5] = {lit(wet ? 0xc89a20 : 0x1f2a44), skin, lit(0xe6e3da), coat, dark};
  sprite(x0, y0, rows, 9, "cswbk", pal, !k.right);
  auto X = [&](int i) { return k.right ? x0 + i : x0 + 4 - i; };
  bool odd = (int) (tsec * 3) & 1;
  switch (k.pose) {
    case P_GLASS:
      put(X(4), y0 + 4, coat), put(X(5), y0 + 3, coat);
      put(X(4), y0 + 2, lit(0xb08a3a)), put(X(5), y0 + 2, lit(0xb08a3a)), put(X(6), y0 + 1, lit(0xc8a050));
      break;
    case P_WRITE:
      put(X(5), y0 + 5, lit(0xf0ece0)), put(X(5), y0 + 6, lit(0xf0ece0)), put(X(6), y0 + 5, lit(0xf0ece0));
      put(X(4), y0 + (odd ? 5 : 6), skin);
      break;
    case P_WAVE:
      put(X(4), y0 + 6, coat), put(X(5), y0 + 4, coat), put(X(5), y0 + (odd ? 2 : 3), skin);
      break;
    case P_REACH:
      put(X(4), y0 + 6, coat), put(X(4), y0 + 3, coat), put(X(4), y0 + 2, coat), put(X(5), y0 + 1, skin);
      break;
    case P_FISH: {
      uint16_t rod = lit(0x6b4a2e);
      int tx = X(8), ty = y0 - 3;
      line(X(4), y0 + 6, tx, ty, rod);
      int bob_y = BOB_Y + (fish_stage == 1 && odd ? 1 : 0);
      line(tx, ty, BOB_X, bob_y - 1, mix(sky_row[std::min(HZ - 1, std::max(0, ty))], C(0xffffff), 0.35f));
      if (fish_stage != 2) put(BOB_X, bob_y - 1, lit(0xd03a2a)), put(BOB_X, bob_y, lit(0xf0f0f0));
      break;
    }
    case P_PAINT: {
      int ex = PAINT_X - 7, ey = ground(ex) - 1;
      uint16_t wood = lit(0x7a5838), canvas = lit(0xf2ecdc);
      line(ex, ey, ex + 2, ey - 9, wood), line(ex + 4, ey, ex + 2, ey - 9, wood);
      rect(ex, ey - 9, 5, 5, canvas);
      // the picture fills in: sky, sea, then a tiny lighthouse
      static const uint32_t PIC[5][5] = {{0x6fa0d8, 0x6fa0d8, 0x6fa0d8, 0x6fa0d8, 0xf0f0f0},
                                          {0x9cc4e8, 0x9cc4e8, 0x9cc4e8, 0xf0f0f0, 0xf0f0f0},
                                          {0x2f6f8f, 0x2f6f8f, 0x2f6f8f, 0xf0f0f0, 0xd04030},
                                          {0x2f6f8f, 0x3f7f9f, 0x857a72, 0x857a72, 0x857a72},
                                          {0x857a72, 0x857a72, 0x857a72, 0x6a605a, 0x6a605a}};
      int npx = (int) (paint_p * 25);
      for (int i = 0; i < npx && i < 25; i++) put(ex + i % 5, ey - 9 + i / 5, lit(PIC[i / 5][i % 5]));
      put(X(4), y0 + 6, coat), put(X(5), y0 + (odd ? 4 : 5), skin), put(X(6), y0 + (odd ? 3 : 4), lit(0x6b4a2e));
      break;
    }
    case P_SIT:
      put(X(4), y0 + 5, lit(0xeeeeee)), put(X(4), y0 + 6, lit(0xeeeeee));  // mug
      if (((int) (tsec * 2)) % 3 != 0) put(X(4) + ((int) (tsec * 2) & 1), y0 + 3 - ((int) (tsec * 4) & 1), mix(lit(0xd0d0d0), sky_row[HZ - 1], 0.4f));
      break;
    default: break;
  }
  k.bx = x0, k.by = y0;
}

inline void draw_gulls() {
  uint16_t w = lit(0xf4f4f0), g = lit(0x8a9098), y = lit(0xd8a030);
  uint16_t pal[3] = {w, g, y};
  static const char *const UP[] = {"g...g", ".wgw."};
  static const char *const GLIDE[] = {"gwwwg"};
  static const char *const PERCHED[] = {"..wy", "gww.", ".y.."};
  for (int i = 0; i < 3; i++) {
    Gull &gu = gulls[i];
    int x = (int) gu.x, yy = (int) gu.y;
    if (gu.st == G_AWAY) continue;
    if (gu.st == G_PERCH) {
      sprite(x - 2, yy - 2, PERCHED, 3, "wgy", pal, gu.left);
      continue;
    }
    bool flap = gu.st != G_CIRCLE || fmodf(tsec + i * 1.3f, 3) < 0.9f;
    if (flap && ((int) (tsec * 6 + i) & 1)) sprite(x - 2, yy - 1, UP, 2, "wgy", pal);
    else sprite(x - 2, yy, GLIDE, 1, "wgy", pal);
    if (gu.carry) put(x, yy + 1, lit(0xc8d0d8)), put(x + 1, yy + 1, lit(0xc8d0d8));
  }
}

inline void draw_sky_bodies() {
  sun_vis = moon_vis = false;
  if (fog() || oc > 0.85f) return;
  float m = now_f();
  if (m > sunrise - 10 && m < sunset + 10) {
    float t = clampf((m - sunrise) / (float) (sunset - sunrise), -0.05f, 1.05f);
    float sx = 22 + 125 * t, sy = HZ + 1 - sinf(clampf(t, 0, 1) * 3.14159f) * 66;
    uint16_t c = mix(C(0xfff4c8), C(0xff8a3a), golden);
    for (int j = -4; j <= 4; j++)
      for (int i = -4; i <= 4; i++)
        if (i * i + j * j <= 18 && sy + j < HZ) mput((int) sx + i, (int) sy + j, c);
    sun_x = sx, sun_vis = sy < HZ + 3;
    return;
  }
  if (!epoch) return;
  float phase = fmodf((epoch - 947182440u) / 86400.0f / 29.530588f, 1.0f);
  if (phase < 0.12f || phase > 0.88f) return;
  // the moon crosses the night sky between sunset and sunrise
  float span = 1440 - (sunset - sunrise), t = fmodf(m - sunset + 1440, 1440) / span;
  float mx = 20 + 125 * t, my = HZ - 6 - sinf(clampf(t, 0, 1) * 3.14159f) * 60;
  float c2 = cosf(phase * 6.28318f);
  for (int j = -3; j <= 3; j++)
    for (int i = -3; i <= 3; i++) {
      if (i * i + j * j > 11) continue;
      float nx = i / 3.4f, w = sqrtf(std::max(0.0f, 1 - (j / 3.4f) * (j / 3.4f))), tt = w * c2;
      bool on = phase < 0.5f ? nx > tt : nx < -tt;
      mput((int) mx + i, (int) my + j, on ? C(0xf0f0e0) : mix(sky_top, C(0x30384a), 0.5f));
    }
  moon_x = mx, moon_vis = true;
}

inline void draw_sea() {
  float kw = wave_k();
  float dir = wind_x() >= 0 ? 1 : -1;
  bool caps = wx.wind > 14;
  uint16_t white = mix(glint_c, C(0xffffff), 0.6f);
  for (int y = HZ + 1; y < H; y++) {
    float depth = (y - HZ) / (float) (H - HZ);
    int p = (int) ((frame_no + (y & 3)) >> 2);
    int n = 1 + (int) (kw * (0.6f + depth * 1.6f));
    int len = 1 + (int) (depth * (2 + kw * 2));
    for (int i = 0; i < n; i++) {
      uint32_t h = hsh(y * 131 + i * 7919);
      float spd = (0.4f + (h >> 8 & 3) * 0.3f) * (0.3f + depth);
      int x = ((int) ((h % 997) + dir * p * spd) % 200 + 200) % 200 - 20;
      bool cap = caps && (h & 7) == 0;
      uint16_t c = cap ? white : glint_row[y];
      for (int j = 0; j < len; j++) mput(x + j, y, c);
      if (depth > 0.35f && y + 1 < H)
        for (int j = 1; j < len + 1; j++) mput(x + j, y + 1, trough_row[y + 1]);
    }
    // a road of light under the sun or moon
    if (sun_vis || moon_vis) {
      float bx = sun_vis ? sun_x : moon_x;
      int wd = 1 + (int) (depth * 9);
      uint32_t h = hsh(y * 733 + p);
      if (h & 16) {
        int x = (int) bx + (int) (h % (2 * wd + 1)) - wd;
        uint16_t c = sun_vis ? mix(C(0xfff0c0), C(0xffa050), golden) : C(0xc8ccd8);
        mput(x, y, c);
        if (depth > 0.3f) mput(x + 1, y, c);
      }
    }
  }
  // surf along the rocks
  uint16_t foam = mix(lit(0xf0f4f4), fogc, fog() ? 0.4f : 0);
  for (int y = 107; y < H; y++) {
    int sx = shore_x[y];
    if (sx < 0) continue;
    float depth = (y - HZ) / (float) (H - HZ);
    float s = sinf(tsec * 1.1f + y * 0.33f) * 0.5f + 0.5f;
    int w = (int) (s * (1 + kw * 1.2f) * (0.5f + depth));
    for (int i = 1; i <= w; i++)
      if ((hsh(y * 7 + i + (frame_no >> 2)) & 3) != 0) mput(sx - i, y, foam);
  }
}

inline void draw_fog_bands() {
  if (!fog()) return;
  uint16_t fl = mix(fogc, C(0xffffff), 0.2f * dl);
  for (int b = 0; b < 4; b++) {
    float sp = 1.2f + b * 0.5f;
    int len = 70 + b * 15;
    int x0 = ((int) (tsec * sp) + b * 53) % (W + len) - len;
    int y0 = HZ - 16 + b * 12;
    for (int y = y0; y < y0 + 3; y++)
      for (int x = std::max(0, x0); x < std::min(W, x0 + len); x++) buf[y * W + x] = avg(buf[y * W + x], fl);
  }
}

inline void draw_buildings_live() {
  // lamp glass
  if (lamp_on) {
    rect(CX - 2, 41, 5, 6, C(0xfff2c0));
    rect(CX - 1, 42, 3, 3, C(0xffffff));
  } else {
    rect(CX - 2, 41, 5, 6, lit(0x334450));
    put(CX - 1, 42, lit(0x8aa0b0));
  }
  // a lantern moving up or down the tower stairs
  if (k.loc == L_UP || k.loc == L_DOWN) {
    static const int WY[3] = {90, 76, 62};
    int i = std::min(2, std::max(0, (int) (k.climb * 3)));
    rect(CX - 1, WY[i], 2, 3, C(0xffd27a));
  }
  // house windows
  bool home = k.loc == L_HOUSE && awake();
  bool lights = awake() && (home || lamp_time()) && dl < 0.8f;
  uint16_t wl = lights ? C(0xffd27a) : (home ? mix(lit(0x41505c), C(0xe8c070), 0.5f) : lit(0x41505c));
  rect(139, 98, 3, 3, wl), rect(151, 98, 3, 3, wl);
  if (lights && dl < 0.4f) {
    for (int i = 0; i < 3; i++) add_light(139 + i, 106, 40, 32, 10), add_light(151 + i, 106, 40, 32, 10);
  }
  // fog horn light
  if (horn_on() && fmodf(tsec, 2) < 1) put(131, 97, C(0xff3a2a)), put(132, 97, C(0xff3a2a));
  // horn blast every 15 s: rings going out to sea
  if (horn_on()) {
    float ph = fmodf(horn_t, 15);
    if (ph < 2.5f) {
      uint16_t c = mix(fogc, C(0xffffff), 0.45f);
      for (int r = 0; r < 3; r++) {
        float rad = 4 + ph * 14 - r * 5;
        if (rad < 3) continue;
        for (float a = 2.5f; a < 3.8f; a += 0.6f / rad) put(128 + (int) (rad * cosf(a)), 101 + (int) (rad * 0.6f * sinf(a)), c);
      }
    }
  }
  // far light on the island
  if (!fog() && dl < 0.5f) {
    uint32_t t = millis() % 6000;
    if (t < 300 || (t > 800 && t < 1100)) put(31, HZ - 9, C(0xfff0c0)), put(31, HZ - 10, C(0x806850));
  }
}

inline void draw_bits() {
  uint16_t smoke = mix(lit(0xb8b8b8), sky_row[40], 0.3f);
  for (auto &p : puffs)
    if (p.life > 0) {
      int x = (int) p.x, y = (int) p.y;
      uint16_t c = p.life < 1.5f ? avg(smoke, sky_row[std::max(0, std::min(HZ - 1, y))]) : smoke;
      put(x, y, c);
      if (p.life < 3.8f) put(x + 1, y, c), put(x, y - 1, c);
    }
  uint16_t zc = lit(0xe8eef8);
  for (auto &p : zs)
    if (p.life > 0) {
      int x = (int) p.x, y = (int) p.y;
      put(x, y, zc), put(x + 1, y, zc), put(x + 2, y, zc), put(x + 1, y + 1, zc), put(x, y + 2, zc), put(x + 1, y + 2, zc),
          put(x + 2, y + 2, zc);
    }
  uint16_t sp = mix(lit(0xf4f8f8), fogc, fog() ? 0.4f : 0);
  for (auto &p : spray)
    if (p.life > 0) put((int) p.x, (int) p.y, sp);
  // the fish on its way up, or in the keeper's hand waiting for a gull
  if (k.act == A_FISH && (fish_stage == 2 || fish_stage == 3) && k.loc == L_GROUND) {
    float hx, hy;
    hand_pos(hx, hy);
    bool carried = false;
    for (auto &g : gulls) carried |= g.carry;
    if (fish_stage == 2) {
      float t = clampf(1 - fish_t, 0, 1);
      hx = BOB_X + (hx - BOB_X) * t, hy = BOB_Y + (hy - BOB_Y) * t - sinf(t * 3.14159f) * 12;
    }
    if (!(fish_stage == 3 && carried)) {
      uint16_t f = lit(0xc8d0d8);
      put((int) hx, (int) hy, f), put((int) hx + 1, (int) hy, f), put((int) hx - 1, (int) hy + (((int) (tsec * 8)) & 1), lit(0x8a96a0));
    }
  }
}

inline void draw_beam() {
  if (!lamp_on) return;
  float kk = clampf(1.15f - dl, 0.15f, 1) * (fog() ? 1.3f : 1);
  float th = (millis() % 4000) / 4000.0f * 6.28318f;  // Portland Head: one white flash every 4 s
  float ex = cosf(th), toward = sinf(th);
  int len = (int) (fabsf(ex) * 95);
  if (len > 3) {
    int dir = ex > 0 ? 1 : -1;
    for (int i = 3; i < len; i++) {
      float f = 1 - (float) i / len;
      int hw = (int) (0.6f + i * 0.055f);
      int a = (int) (kk * f * 75);
      for (int j = -hw; j <= hw; j++) {
        float e = 1 - fabsf((float) j) / (hw + 1);
        int v = (int) (a * e);
        add_light(CX + dir * i, LAMP_Y + j, v, (int) (v * 0.95f), (int) (v * 0.7f));
      }
    }
  }
  float glow = toward > 0 ? powf(toward, 6) : 0;
  int r = 3 + (int) (glow * 6);
  for (int j = -r; j <= r; j++)
    for (int i = -r; i <= r; i++) {
      float d = sqrtf((float) (i * i + j * j)) / (r + 1);
      if (d >= 1) continue;
      int v = (int) ((1 - d) * (30 + 200 * glow) * kk);
      add_light(CX + i, LAMP_Y + j, v, v, (int) (v * 0.8f));
    }
}

inline void draw_lightning() {
  if (flash_frames <= 0) return;
  flash_frames--;
  if (flash_frames == 2)
    for (int i = 0; i < HZ * W; i++) buf[i] = avg(buf[i], C(0xdde4ff));
  int x = bolt_x;
  for (int y = 12; y < HZ; y += 3) {
    int nx = x + irange(-2, 2);
    line(x, y, nx, y + 3, C(0xffffff));
    x = nx;
  }
}

inline void draw_log() {
  uint16_t paper = C(0xe6dcc3), rule = C(0xb9c4cc), ink = C(0x3b2f25), red = C(0xc86a5a);
  fill(paper);
  for (int y = 18; y < H; y += 11) hline(0, y + 9, W, rule);
  vline(13, 0, H, red);
  text(18, 5, "LOG", ink);
  char buf2[40];
  if (time_ok) {
    snprintf(buf2, sizeof buf2, "%s %02d:%02d", MON[(mon + 11) % 12], hh, mi);
    text(W - 4 - text_width(buf2), 5, buf2, ink);
  }
  for (int i = 0; i < log_n && i < 8; i++) {
    const LogE &e = logs[i];
    char t[8], d[6];
    snprintf(t, sizeof t, "%02d:%02d", e.min / 60, e.min % 60);
    if (e.have) {
      const char *sw = code_word(e.code);
      snprintf(d, sizeof d, "%s", DIR8[e.dir & 7]);
      snprintf(buf2, sizeof buf2, "%s %d* %s%d %s", t, e.temp, d, e.wind, sw);
    } else {
      snprintf(buf2, sizeof buf2, "%s FAIR", t);
    }
    text(17, 20 + i * 11, buf2, ink);
  }
  if (!log_n) text(17, 20, "NO ENTRIES", ink);
  snprintf(buf2, sizeof buf2, "SHIPS %d  FISH %d", use_fakes() ? 0 : seen_n, fish_today);
  text(17, 120, buf2, ink);
  snprintf(buf2, sizeof buf2, "GULLS %d  PAINTINGS %d", fish_lost, paintings);
  text(17, 131, buf2, ink);
  snprintf(buf2, sizeof buf2, "LAMP %s", lamp_on ? "LIT" : "OUT");
  text(17, 142, buf2, ink);
}

inline void handle_touch() {
  Event e = poll();
  if (e == NONE) return;
  if (log_open) {
    if (e == TAP || e == SWIPE_DOWN || e == HOLD) log_open = false;
    return;
  }
  if (e == SWIPE_UP) {
    log_open = true, log_until = millis() + 30000;
    return;
  }
  if (e != TAP) return;
  int x = event_x, y = event_y;
  char b[30];
  // ships
  Ship *best = nullptr;
  int bd = 999;
  auto check = [&](Ship &s) {
    if (!s.live || !s.drawn) return;
    if (x < s.bx - 3 || x > s.bx + s.bw + 3 || y < s.by - 3 || y > s.by + s.bh + 3) return;
    int d = abs(x - (s.bx + s.bw / 2)) + abs(y - (s.by + s.bh / 2));
    if (d < bd) bd = d, best = &s;
  };
  for (auto &s : ships) check(s);
  if (use_fakes())
    for (auto &s : fakes) check(s);
  // keeper
  bool kvis = k.loc == L_GROUND || k.loc == L_GALLERY;
  if (kvis && x >= k.bx - 3 && x <= k.bx + 8 && y >= k.by - 3 && y <= k.by + 12) {
    show_label("KEEPER", k.act >= 0 ? ACT_NAME[k.act] : "", k.bx + 2, k.by - 22);
    return;
  }
  if (best) {
    if (best->fake) snprintf(b, sizeof b, "LOBSTER BOAT");
    else if (best->sog >= 0.8f) snprintf(b, sizeof b, "%s %.0f KN", TYPE_NAME[best->type], best->sog);
    else snprintf(b, sizeof b, "%s", TYPE_NAME[best->type]);
    show_label(best->name, b, best->bx + best->bw / 2, best->by - 22);
    return;
  }
  bool on_house = x >= 134 && y >= 82 && y <= 106;
  bool on_tower = x >= 114 && x <= 134 && y >= 30 && y <= 106;
  if (on_house || on_tower) {
    bool inside = k.loc == L_HOUSE || k.loc == L_SHED || k.loc == L_UP || k.loc == L_DOWN;
    if (inside) show_label("KEEPER", k.act >= 0 ? ACT_NAME[k.act] : "", x, y - 24);
    else show_label(on_house ? "KEEPER'S HOUSE" : "LIGHTHOUSE", lamp_on ? "LAMP LIT" : "", x, y - 24);
    return;
  }
  if (y < HZ) {
    if (wx.have) snprintf(b, sizeof b, "%.0f*F %s %.0f MPH", wx.temp, DIR8[dir8(wx.dir)], wx.wind);
    else snprintf(b, sizeof b, "WEATHER");
    show_label(b, sky_word(), x, y + 6);
  } else {
    int n = 0;
    for (auto &s : ships) n += s.live;
    if (use_fakes()) snprintf(b, sizeof b, "LOBSTER BOATS");
    else snprintf(b, sizeof b, "SHIPS %d", n);
    show_label("CASCO BAY", b, x, y - 24);
  }
}

inline void frame() {
  if (!bg || !buf) return;
  uint32_t ms = millis();
  float dt = last_ms ? (ms - last_ms) / 1000.0f : 0.05f;
  last_ms = ms;
  dt = clampf(dt, 0, 0.25f);
  tsec += dt;
  frame_no++;
  if (!time_ok) {  // until SNTP answers, run a pretend afternoon
    uint32_t s = 13 * 3600 + ms / 1000;
    hh = (s / 3600) % 24, mi = (s / 60) % 60, se = s % 60;
  }
  if (need_rebuild || ms - built_ms > 20000) build_bg();
  handle_touch();
  if (log_open && ms > log_until) log_open = false;

  sim_keeper(dt);
  sim_ships(dt);
  sim_gulls(dt);
  sim_clouds(dt);
  sim_precip(dt);
  sim_bits(dt);

  if (log_open) {
    draw_log();
    present();
    return;
  }
  memcpy(buf, bg, W * H * 2);
  draw_sky_bodies();
  for (auto &c : clouds)
    if (c.live) draw_cloud(c);
  draw_sea();
  // far ships first so near ones overlap them
  Ship *order[MAXS + 2];
  int n = 0;
  for (auto &s : ships)
    if (s.live) order[n++] = &s;
    else s.drawn = false;
  if (use_fakes())
    for (auto &s : fakes) order[n++] = &s;
  else
    for (auto &s : fakes) s.drawn = false;
  std::sort(order, order + n, [](Ship *a, Ship *b) { return a->y < b->y; });
  for (int i = 0; i < n; i++) draw_ship(*order[i]);
  draw_fog_bands();
  draw_buildings_live();
  draw_keeper();
  draw_bits();
  draw_gulls();
  draw_beam();
  draw_precip();
  draw_lightning();
  if (ms < lab.until) {
    label(lab.x, lab.y, lab.a);
    if (lab.b[0]) label(lab.x, lab.y + 11, lab.b, C(0xd8dde4));
  }
  present();
}

}  // namespace lighthouse
