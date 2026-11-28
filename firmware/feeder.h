// Feeder Window: a view out a window onto a bird feeder in a Maine backyard.
//   Birds that are really being seen around Portland this month (counts from iNaturalist, sent by
//   companion/sensecap/feeder.py; without it a built-in list by month) fly in, wait on the birch,
//   take the ports, tray and suet, squabble (jays and cardinals push the small birds off), and the
//   ground birds pick up what gets spilled. A squirrel raids now and then, and a hawk sometimes
//   clears the yard. Light and snow/rain follow the real clock and Portland's weather.
// Touch: tap a bird = its name; tap the squirrel = shoo it; tap anywhere else = refill the feeder;
//   swipe up = today's tally (tap or swipe down closes it). The tally and seed level survive reboots.
#pragma once

#include <strings.h>

#include "esphome/core/preferences.h"
#include "pixels.h"

namespace feeder {
using namespace px;

inline uint16_t *bg = nullptr;
inline uint8_t *mask = nullptr;  // window frame and sill: outdoor things are drawn behind them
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

// ---- layout ---------------------------------------------------------------------------
static const int FRAME = 5, MULL = 55, SILL = 148, GROUND_Y = 84;
static const int POLE_X = 99, TUBE_X0 = 109, TUBE_X1 = 115, TUBE_TOP = 41, TUBE_BOT = 83;
static const int UPPER_PORT = 57, LOWER_PORT = 75, TRAY_Y = 85;

// ---- clock & weather ----------------------------------------------------------------------
inline bool time_ok = false;
inline int hh = 10, mi = 0, se = 0, mon = 11, doy = 0, year = 2026;
inline uint32_t epoch = 0;
inline int sunrise = 390, sunset = 975;
inline bool sun_from_pc = false;
static const int16_t SR[12] = {430, 405, 415, 365, 325, 300, 310, 340, 375, 410, 390, 425};
static const int16_t SS[12] = {985, 1025, 1120, 1155, 1190, 1220, 1220, 1190, 1140, 1085, 975, 965};
inline float now_f() { return hh * 60 + mi + se / 60.0f; }
inline int season() { return mon == 12 || mon <= 2 ? 0 : (mon <= 5 ? 1 : (mon <= 8 ? 2 : 3)); }

struct Wx {
  float temp = 40, wind = 5;
  int code = 2;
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
inline bool fog() { return wx.code == 45 || wx.code == 48; }
inline float cloudiness() {
  int c = wx.code;
  if (c == 0) return 0.08f;
  if (c == 1) return 0.3f;
  if (c == 2) return 0.55f;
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
inline bool snowy_ground() {
  if (snow()) return true;
  bool cold = wx.have ? wx.temp < 36 : true;
  return cold && (mon == 12 || mon <= 3);
}

// ---- light ----------------------------------------------------------------------------
inline float dl = 1, golden = 0, oc = 0;
inline uint16_t sky_top, sky_hor;
inline void compute_light() {
  float m = now_f();
  dl = std::min(clampf((m - (sunrise - 30)) / 55.0f, 0, 1), clampf(((sunset + 30) - m) / 55.0f, 0, 1));
  golden = std::max(1 - clampf(fabsf(m - sunrise) / 55.0f, 0, 1), 1 - clampf(fabsf(m - sunset) / 55.0f, 0, 1));
  oc = clampf((cloudiness() - 0.45f) / 0.45f, 0, 1);
  golden *= 1 - 0.75f * oc;
  sky_top = mix(C(0x070b1c), C(0x4a88d0), dl);
  sky_hor = mix(C(0x1a2340), C(0xbcdcee), dl);
  sky_top = mix(sky_top, C(0x46447e), golden * 0.5f);
  sky_hor = mix(sky_hor, C(0xf0a070), golden * 0.75f);
  sky_top = mix(sky_top, mix(C(0x12161e), C(0x8a949e), dl), oc);
  sky_hor = mix(sky_hor, mix(C(0x1e2229), C(0xb4bcc4), dl), oc * 0.9f);
  if (fog()) sky_top = mix(sky_top, sky_hor, 0.7f);
}
inline uint16_t lit(uint32_t c) {
  uint16_t v = mix(C(c), C(0x0a0f1e), (1 - dl) * 0.75f);
  if (golden > 0.05f) v = mix(v, C(0xff9a5a), golden * 0.15f);
  if (oc > 0) v = mix(v, C(0x6a7078), oc * 0.12f * dl);
  return v;
}
// Indoor colours: daylight from the window by day, a warm lamp at night.
inline uint16_t indoor(uint32_t c) { return mix(mix(C(c), C(0x4a3424), (1 - dl) * 0.55f), C(0x1a1410), (1 - dl) * 0.25f); }

// ---- species ----------------------------------------------------------------------------
enum Shape { SH_SMALL, SH_JAY, SH_DOVE, SH_ROBIN, SH_WOODY, SH_NUTH };
enum Pref { PF_PORT = 1, PF_TRAY = 2, PF_SUET = 4, PF_GROUND = 8 };
static const uint32_t NO = 0x1000000;  // transparent
static const char *const KEYS = "hcepftbwkulq";  // head crest eye beak face throat back wing wingmark under tail legs
struct Species {
  const char *name, *key;
  uint8_t shape, prefs, rank, flock;
  uint8_t season[4];  // weight in winter, spring, summer, fall
  uint8_t alt_mode;   // 0 none, 1 female sometimes, 2 winter plumage Oct-Apr
  uint32_t c[12], alt[12];
};
// clang-format off
static const Species SPECIES[] = {
  {"BLACK-CAPPED CHICKADEE", "black-capped chickadee", SH_SMALL, PF_PORT | PF_SUET, 1, 2, {10, 8, 6, 9}, 0,
   {0x1a1a1a, NO, 0x1a1a1a, 0x2a2a2a, 0xf2f2ee, 0x1a1a1a, 0x8a8f94, 0x6a6f75, 0xdcdcdc, 0xe8dcc8, 0x6a6f75, 0x3a3a3a}, {}},
  {"TUFTED TITMOUSE", "tufted titmouse", SH_SMALL, PF_PORT, 2, 1, {4, 4, 3, 4}, 0,
   {0x9aa0a8, 0x9aa0a8, 0x111111, 0x3a3a3a, 0xe8e8e4, 0xe8e8e4, 0x9aa0a8, 0x8a9098, 0x8a9098, 0xe4d4c4, 0x8a9098, 0x4a4a4a}, {}},
  {"BLUE JAY", "blue jay", SH_JAY, PF_PORT | PF_TRAY | PF_GROUND, 5, 2, {6, 4, 3, 7}, 0,
   {0x4a78c8, 0x5a86d0, 0x111111, 0x1a1a1a, 0xe8eef2, 0x1a1a2a, 0x5a86d0, 0x3a6ac0, 0xf4f4f4, 0xdfe4e8, 0x3a68c0, 0x2a2a2a}, {}},
  {"NORTHERN CARDINAL", "northern cardinal", SH_SMALL, PF_TRAY | PF_PORT | PF_GROUND, 4, 2, {5, 5, 4, 5}, 1,
   {0xc82a2a, 0xc82a2a, 0x111111, 0xf08a3a, 0x1a1a1a, 0x1a1a1a, 0xa82424, 0x942020, 0x7a1a1a, 0xd0342c, 0x8a1c1c, 0x5a3a3a},
   {0xb89a7a, 0xc0603a, 0x111111, 0xf08a3a, 0x5a4a3a, 0xb8a080, 0xa08870, 0xc06048, 0x9a7a5a, 0xc8b090, 0xb05a40, 0x5a4a3a}},
  {"AMERICAN GOLDFINCH", "american goldfinch", SH_SMALL, PF_PORT, 2, 4, {6, 7, 8, 6}, 2,
   {0x1a1a1a, NO, 0x111111, 0xf0b080, 0xf4d01a, 0xf4d01a, 0xf0c818, 0x1a1a1a, 0xf0f0f0, 0xf6d830, 0x1a1a1a, 0x6a5a4a},
   {0x9a9060, NO, 0x111111, 0xc8b8a0, 0xb8ae78, 0xc0b47a, 0x8a8460, 0x2a2a2a, 0xe8e8e8, 0xc8c098, 0x2a2a2a, 0x6a5a4a}},
  {"WHITE-BREASTED NUTHATCH", "white-breasted nuthatch", SH_NUTH, PF_SUET | PF_PORT, 2, 1, {5, 4, 3, 5}, 0,
   {0x1a1a1a, NO, 0x1a1a1a, 0x3a3a3a, 0xf2f2f2, 0xf2f2f2, 0x7f8ea0, 0x6a7a8c, 0x6a7a8c, 0xf0f0f0, 0x3a3a3a, 0x4a4a4a}, {}},
  {"RED-BREASTED NUTHATCH", "red-breasted nuthatch", SH_NUTH, PF_SUET | PF_PORT, 1, 1, {3, 2, 1, 4}, 0,
   {0x1a1a1a, NO, 0x1a1a1a, 0x3a3a3a, 0xffffff, 0xf0e0d0, 0x7a8ea8, 0x6a7a90, 0x6a7a90, 0xd8884e, 0x3a3a3a, 0x4a4a4a}, {}},
  {"DOWNY WOODPECKER", "downy woodpecker", SH_WOODY, PF_SUET, 3, 1, {5, 4, 3, 5}, 1,
   {0x1a1a1a, 0xd02a2a, 0x111111, 0x3a3a3a, 0xf2f2f2, 0xf2f2f2, 0x1a1a1a, 0x1a1a1a, 0xf0f0f0, 0xeeeeea, 0x1a1a1a, 0x4a4a4a},
   {0x1a1a1a, 0x1a1a1a, 0x111111, 0x3a3a3a, 0xf2f2f2, 0xf2f2f2, 0x1a1a1a, 0x1a1a1a, 0xf0f0f0, 0xeeeeea, 0x1a1a1a, 0x4a4a4a}},
  {"HAIRY WOODPECKER", "hairy woodpecker", SH_WOODY, PF_SUET, 3, 1, {2, 2, 1, 2}, 1,
   {0x1a1a1a, 0xd02a2a, 0x111111, 0x4a4a4a, 0xf2f2f2, 0xf2f2f2, 0x1a1a1a, 0x1a1a1a, 0xf8f8f8, 0xf4f4f0, 0x1a1a1a, 0x4a4a4a},
   {0x1a1a1a, 0x1a1a1a, 0x111111, 0x4a4a4a, 0xf2f2f2, 0xf2f2f2, 0x1a1a1a, 0x1a1a1a, 0xf8f8f8, 0xf4f4f0, 0x1a1a1a, 0x4a4a4a}},
  {"RED-BELLIED WOODPECKER", "red-bellied woodpecker", SH_WOODY, PF_SUET, 4, 1, {1, 1, 1, 1}, 0,
   {0xe03a2a, 0xe03a2a, 0x111111, 0x3a3a3a, 0xe8e0d0, 0xe8e0d0, 0x2a2a2a, 0x2a2a2a, 0xf0f0f0, 0xe4dccc, 0x2a2a2a, 0x4a4a4a}, {}},
  {"DARK-EYED JUNCO", "dark-eyed junco", SH_SMALL, PF_GROUND | PF_TRAY, 2, 4, {8, 5, 0, 6}, 0,
   {0x4a4e56, NO, 0x111111, 0xf0c8c0, 0x4a4e56, 0x4a4e56, 0x4a4e56, 0x3e424a, 0x3e424a, 0xf2f2f0, 0x3a3e46, 0x8a7a70}, {}},
  {"MOURNING DOVE", "mourning dove", SH_DOVE, PF_GROUND | PF_TRAY, 3, 3, {6, 5, 4, 6}, 0,
   {0xb8a898, NO, 0x222222, 0x2a2a2a, 0xc0b0a0, 0xd0bca8, 0xa89888, 0x9a8a7a, 0x2a2a2a, 0xd8c4b0, 0x8a7a6a, 0xc06a6a}, {}},
  {"HOUSE FINCH", "house finch", SH_SMALL, PF_PORT | PF_TRAY, 2, 3, {4, 4, 4, 4}, 1,
   {0xc83a3a, NO, 0x111111, 0xa8a098, 0xd04848, 0xd04848, 0x8a6a5a, 0x7a5a4a, 0xd8c8b8, 0xe0d0c0, 0x6a4a3a, 0x6a5a4a},
   {0x8a7a6a, NO, 0x111111, 0xa8a098, 0x9a8a7a, 0xa89888, 0x8a7a6a, 0x7a6a5a, 0xd0c4b4, 0xd8ccbc, 0x6a5a4a, 0x6a5a4a}},
  {"PURPLE FINCH", "purple finch", SH_SMALL, PF_PORT, 2, 2, {1, 3, 2, 2}, 1,
   {0xb8406a, NO, 0x111111, 0xa8a098, 0xb8406a, 0xc0507a, 0x9a5a6a, 0x7a4a5a, 0xd0b8c0, 0xe8d8dc, 0x6a4a5a, 0x6a5a4a},
   {0x7a6a5a, NO, 0x111111, 0xa8a098, 0xe8e0d8, 0xd8ccbc, 0x8a7a6a, 0x6a5a4a, 0xd0c4b4, 0xe0d8cc, 0x6a5a4a, 0x6a5a4a}},
  {"AMERICAN ROBIN", "american robin", SH_ROBIN, PF_GROUND, 3, 2, {1, 6, 6, 3}, 0,
   {0x2a2a2a, NO, 0xf0f0f0, 0xf0c020, 0x2a2a2a, 0x2a2a2a, 0x5a5654, 0x4a4644, 0x5a5654, 0xd0602a, 0x2a2a2a, 0x8a6a4a}, {}},
  {"HOUSE SPARROW", "house sparrow", SH_SMALL, PF_PORT | PF_TRAY | PF_GROUND, 3, 4, {4, 4, 4, 4}, 1,
   {0x8a8a8a, NO, 0x111111, 0x2a2a2a, 0xd8d8d0, 0x1a1a1a, 0x9a6a3a, 0x7a4a2a, 0xf0f0f0, 0xc8c4bc, 0x6a4a2a, 0x8a6a5a},
   {0x9a8a6a, NO, 0x111111, 0xb8a888, 0xc8bca8, 0xc8bca8, 0x9a7a4a, 0x7a5a3a, 0xe0d8c8, 0xd0c8b8, 0x7a5a3a, 0x8a6a5a}},
  {"WHITE-THROATED SPARROW", "white-throated sparrow", SH_SMALL, PF_GROUND | PF_TRAY, 2, 2, {2, 3, 0, 4}, 0,
   {0x2a2a2a, NO, 0x111111, 0x5a5a5a, 0xf2f2f2, 0xf8f8f8, 0x9a6a3a, 0x8a5a2a, 0xe0d0b0, 0xb8b8b0, 0x7a5a3a, 0x9a7a6a}, {}},
  {"SONG SPARROW", "song sparrow", SH_SMALL, PF_GROUND | PF_TRAY, 2, 1, {1, 4, 4, 3}, 0,
   {0x8a5a3a, NO, 0x111111, 0x6a5a4a, 0xd8ccbc, 0xe8e0d4, 0x8a6a4a, 0x7a4a2a, 0xc8b8a0, 0xe4dcd0, 0x7a5a3a, 0x9a7a6a}, {}},
  {"AMERICAN TREE SPARROW", "american tree sparrow", SH_SMALL, PF_GROUND | PF_TRAY, 2, 3, {2, 1, 0, 1}, 0,
   {0xb05a30, NO, 0x111111, 0xf0c040, 0xc8ccd0, 0xc8ccd0, 0x9a6a3a, 0x7a4a2a, 0xf0f0f0, 0xd0d4d4, 0x6a4a2a, 0x8a6a5a}, {}},
  {"PINE SISKIN", "pine siskin", SH_SMALL, PF_PORT, 2, 4, {2, 1, 0, 1}, 0,
   {0x8a7a5a, NO, 0x111111, 0xa09080, 0xa89a7a, 0xc8bca0, 0x7a6a4a, 0x3a3a2a, 0xe8d040, 0xd8d0c0, 0x3a3a2a, 0x6a5a4a}, {}},
  {"REDPOLL", "redpoll", SH_SMALL, PF_PORT, 2, 4, {2, 0, 0, 0}, 0,
   {0xc8203a, NO, 0x111111, 0xe0c060, 0xd8d0c0, 0x2a2a2a, 0x9a8a7a, 0x4a4038, 0xf0f0f0, 0xeae0e0, 0x4a4038, 0x5a4a3a}, {}},
  {"RED-WINGED BLACKBIRD", "red-winged blackbird", SH_ROBIN, PF_GROUND | PF_TRAY, 4, 3, {0, 6, 3, 1}, 1,
   {0x1a1a1a, NO, 0x1a1a1a, 0x2a2a2a, 0x1a1a1a, 0x1a1a1a, 0x1a1a1a, 0x1a1a1a, 0xe03020, 0x1a1a1a, 0x1a1a1a, 0x3a3a3a},
   {0x6a4a2a, NO, 0x111111, 0x5a5a5a, 0xd8c0a0, 0xd8c0a0, 0x6a4a2a, 0x5a3a1a, 0xb89a7a, 0xc8b49a, 0x5a3a1a, 0x5a4a3a}},
  {"COMMON GRACKLE", "common grackle", SH_ROBIN, PF_GROUND | PF_TRAY, 4, 3, {0, 4, 2, 1}, 0,
   {0x3a2a5a, NO, 0xf0e040, 0x1a1a1a, 0x3a2a5a, 0x3a2a5a, 0x3a3420, 0x2a2a3a, 0x2a2a3a, 0x2a2a38, 0x1a1a2a, 0x2a2a2a}, {}},
  {"EUROPEAN STARLING", "european starling", SH_ROBIN, PF_SUET | PF_GROUND | PF_TRAY, 4, 4, {2, 2, 2, 2}, 0,
   {0x2a2a30, NO, 0x111111, 0xe0c040, 0x2a2a30, 0x2a2a30, 0x2a3038, 0x3a3a40, 0xe8e0c0, 0x30303a, 0x1a1a20, 0xa06a5a}, {}},
  {"EASTERN BLUEBIRD", "eastern bluebird", SH_SMALL, PF_TRAY | PF_GROUND, 2, 2, {1, 2, 1, 1}, 0,
   {0x3a6ad0, NO, 0x111111, 0x2a2a2a, 0x3a6ad0, 0xc86a3a, 0x3a6ad0, 0x2a5ac0, 0x2a5ac0, 0xc86a3a, 0x2a5ac0, 0x3a3a3a}, {}},
  {"CAROLINA WREN", "carolina wren", SH_SMALL, PF_SUET | PF_GROUND, 2, 1, {1, 1, 1, 1}, 0,
   {0x9a5a2a, NO, 0x111111, 0x7a6a5a, 0xf0e8d0, 0xf0e8d0, 0x9a5a2a, 0x8a4a1a, 0xc8a070, 0xd8a060, 0x8a4a1a, 0x8a6a5a}, {}},
};
// clang-format on
static const int NSP = sizeof(SPECIES) / sizeof(SPECIES[0]);

// ---- sprites (facing right; '.' transparent) ----------------------------------------------
struct Tpl {
  const char *const *rows;
  uint8_t n, foot;  // foot = column of the feet (or grip) facing right
};
static const char *const T_SMALL[] = {"......cc..", ".....hhhh.", ".....hfehp", "...bbfftt.", ".lbbwwuuu.",
                                      "llbwwkuuu.", "l..wwkuu..", "......q..."};
static const char *const T_JAY[] = {".......cc....", "......ccchh..", "......hhfepp.", ".....bbfttt..", "...bbbwwuuuu.",
                                    ".lbbwkwkuuuu.", "llbwkwkwuuu..", "lll.wwwuuu...", "ll.....q.....", "l......q....."};
static const char *const T_DOVE[] = {".........hh.", "........hhep", "......bbhh..", "...bbbwkwuu.", ".llbwkwwuuu.",
                                     "lllwwwwuuu..", "ll....uu....", ".......q...."};
static const char *const T_ROBIN[] = {".......hhh.", "......hhehp", "......hhhh.", "....bbbuuu.", "..bbbwkuuu.",
                                      ".lbwwwwuuu.", "llwwwwuuu..", "ll....uu...", "......q...."};
static const char *const T_WOODY[] = {"..cc...", ".hhhh..", ".ffepp.", ".hhff..", "bkbuu..", "bkbuu..",
                                      "kbkuu..", "bkbuq..", "bbuu...", ".lq....", ".l....."};
static const char *const T_NUTH[] = {"..ll..", ".bbl..", "bbwwq.", "bwwwu.", "bwwwuq", "bwwuu.",
                                     ".bwuu.", ".hhff.", ".hhef.", "..hfp.", "....p."};
static const char *const F_UP[] = {"..ww.....", "...www...", "llbbbbhhp", "....uuu.."};
static const char *const F_DN[] = {".........", "llbbbbhhp", "...wwwu..", "..ww....."};
static const char *const FL_UP[] = {"...www......", "....wwww....", "lllbbbbbbhhp", ".....uuuu..."};
static const char *const FL_DN[] = {"............", "lllbbbbbbhhp", "....wwwwuu..", "...www......"};
static const Tpl TPL[6] = {{T_SMALL, 8, 6}, {T_JAY, 10, 7}, {T_DOVE, 8, 7}, {T_ROBIN, 9, 6}, {T_WOODY, 11, 4}, {T_NUTH, 11, 5}};

// ---- feeding places -----------------------------------------------------------------------
enum Kind { K_PORT_HI, K_PORT_LO, K_TRAY, K_SUET, K_BRANCH, K_TRUNK, K_POLE };
struct Slot {
  int16_t x, y;
  uint8_t kind;
  bool face_left;
  int8_t who;
};
inline Slot slots[] = {
    {104, UPPER_PORT, K_PORT_HI, false, -1}, {120, UPPER_PORT, K_PORT_HI, true, -1},
    {104, LOWER_PORT, K_PORT_LO, false, -1}, {120, LOWER_PORT, K_PORT_LO, true, -1},
    {102, TRAY_Y, K_TRAY, false, -1},        {122, TRAY_Y, K_TRAY, true, -1},
    {84, 65, K_SUET, false, -1},             {94, 65, K_SUET, true, -1},
    {26, 44, K_BRANCH, false, -1},           {36, 43, K_BRANCH, true, -1},
    {47, 41, K_BRANCH, false, -1},           {16, 70, K_TRUNK, true, -1},
    {16, 96, K_TRUNK, true, -1},             {POLE_X, 24, K_POLE, false, -1},
};
static const int NSLOT = sizeof(slots) / sizeof(slots[0]);
inline bool feeding_kind(int k) { return k <= K_SUET; }
inline bool cling_kind(int k) { return k == K_SUET || k == K_TRUNK; }

// ---- state ----------------------------------------------------------------------------
inline float seed = 1.0f, seed_shown = 1.0f, tray_seed = 0.3f;
inline float weight_pc[NSP];
inline bool have_pc_birds = false;
inline int pc_matched = 0;
inline uint16_t tally[NSP];
inline uint16_t squirrels_today = 0, hawks_today = 0;
inline bool dirty = false;
inline uint32_t saved_ms = 0;
inline int32_t day_key = -1;

struct Saved {
  uint32_t version;
  int32_t day;
  uint16_t tally[NSP];
  uint16_t squirrels, hawks;
  float seed;
};
static const uint32_t SAVE_VER = 0xFEED0000u + NSP;
inline esphome::ESPPreferenceObject pref;

inline void save_now() {
  Saved s{};
  s.version = SAVE_VER, s.day = day_key, s.squirrels = squirrels_today, s.hawks = hawks_today, s.seed = seed;
  memcpy(s.tally, tally, sizeof tally);
  pref.save(&s);
  esphome::global_preferences->sync();
  dirty = false, saved_ms = millis();
}

// ---- birds ----------------------------------------------------------------------------
enum BState { B_IN, B_WAIT, B_FEED, B_GROUND, B_OUT };
struct Bird {
  bool live = false, left = false, alt = false;
  uint8_t sp = 0, st = B_IN;
  float x = 0, y = 0, tx = 0, ty = 0, t = 0, peck = 0, next_peck = 0, flutter = 0, bob = 0;
  int slot = -1;
  bool to_ground = false, fleeing = false;
  int bx = 0, by = 0, bw = 0, bh = 0;
};
static const int MAXB = 14;
inline Bird birds[MAXB];
inline float spawn_t = 3;
inline float calm_until = 0;  // after a hawk, no one comes for a while

struct Seedling {
  int16_t x, y;
  bool live;
};
inline Seedling spill[48];

inline void add_spill(float x, float y) {
  for (auto &s : spill)
    if (!s.live) {
      s.x = (int16_t) std::max(30.0f, std::min(150.0f, x)), s.y = (int16_t) std::max(112.0f, std::min(138.0f, y)), s.live = true;
      return;
    }
}
inline int spill_count() {
  int n = 0;
  for (auto &s : spill) n += s.live;
  return n;
}

inline bool slot_has_food(int i) {
  switch (slots[i].kind) {
    case K_PORT_HI: return seed >= 0.6f;
    case K_PORT_LO: return seed >= 0.2f;
    case K_TRAY: return tray_seed > 0.02f || seed > 0.03f;
    case K_SUET: return true;
    default: return false;
  }
}
inline bool kind_ok(const Species &s, int kind) {
  switch (kind) {
    case K_PORT_HI:
    case K_PORT_LO: return s.prefs & PF_PORT;
    case K_TRAY: return s.prefs & PF_TRAY;
    case K_SUET: return s.prefs & PF_SUET;
    case K_TRUNK: return s.shape == SH_WOODY || s.shape == SH_NUTH;
    case K_BRANCH: return s.shape != SH_WOODY && s.shape != SH_NUTH;
    case K_POLE: return s.shape == SH_JAY || s.shape == SH_ROBIN;
  }
  return false;
}

// Squirrel and hawk (declared here; simulated further down).
enum { Q_OFF, Q_IN, Q_UP, Q_EAT, Q_DOWN, Q_OUT };
struct Squirrel {
  int st = Q_OFF;
  float x = -20, y = 136, t = 0, next = 900;
  bool left = false;
};
inline Squirrel sq;
enum { H_OFF, H_SWOOP, H_PERCH, H_LEAVE };
struct Hawk {
  int st = H_OFF;
  float x = 0, y = 0, t = 0, next = 3600, sx = 0;
};
inline Hawk hawk;
inline bool feeder_blocked() { return sq.st == Q_UP || sq.st == Q_EAT; }

inline void release_slot(Bird &b) {
  if (b.slot >= 0 && slots[b.slot].who == (int8_t) (&b - birds)) slots[b.slot].who = -1;
  b.slot = -1;
}
inline void fly_off(Bird &b, bool flee) {
  release_slot(b);
  b.st = B_OUT, b.fleeing = flee;
  b.tx = (b.x < 80 ? -14 : W + 14) + (flee ? 0 : frange(-5, 5));
  b.ty = frange(-10, 40);
  if (rnd() & 1) b.tx = b.x < 80 ? W + 14 : -14;
  if (flee) b.tx = b.x < 80 ? -14 : W + 14;
}
inline void go_slot(Bird &b, int i) {
  release_slot(b);
  b.slot = i, slots[i].who = (int8_t) (&b - birds);
  b.st = B_IN, b.to_ground = false;
  b.tx = slots[i].x, b.ty = slots[i].y;
}
inline void go_ground(Bird &b) {
  release_slot(b);
  b.st = B_IN, b.to_ground = true;
  b.tx = frange(40, 146), b.ty = frange(112, 138);
}
// Find a free place for a bird; prefers food, then a waiting perch. -1 if none.
inline int pick_slot(const Bird &b, bool food) {
  const Species &s = SPECIES[b.sp];
  int best = -1, n = 0;
  for (int i = 0; i < NSLOT; i++) {
    int k = slots[i].kind;
    if (slots[i].who >= 0 || !kind_ok(s, k)) continue;
    if (food != feeding_kind(k)) continue;
    if (food && (!slot_has_food(i) || (feeder_blocked() && k != K_SUET))) continue;
    if (hawk.st == H_PERCH && k == K_BRANCH) continue;
    if (rnd() % (++n) == 0) best = i;
  }
  return best;
}
// A bigger bird takes a place from a smaller one.
inline int bully_slot(const Bird &b) {
  const Species &s = SPECIES[b.sp];
  for (int i = 0; i < NSLOT; i++) {
    int k = slots[i].kind;
    if (!feeding_kind(k) || slots[i].who < 0 || !kind_ok(s, k) || !slot_has_food(i)) continue;
    if (feeder_blocked() && k != K_SUET) continue;
    Bird &o = birds[slots[i].who];
    if (SPECIES[o.sp].rank + 1 < s.rank || (SPECIES[o.sp].rank < s.rank && (rnd() & 1))) return i;
  }
  return -1;
}
inline void scare_near(Bird &b) {
  int r = SPECIES[b.sp].rank;
  for (auto &o : birds) {
    if (!o.live || &o == &b || o.st == B_OUT || o.st == B_IN) continue;
    if (SPECIES[o.sp].rank + 2 > r) continue;
    if (fabsf(o.x - b.tx) > 30 || fabsf(o.y - b.ty) > 30) continue;
    o.flutter = 0.5f;
    int p = pick_slot(o, false);
    if (p >= 0 && (rnd() % 3)) go_slot(o, p);
    else fly_off(o, true);
  }
}

inline int pick_species() {
  float w[NSP], sum = 0;
  int s = season();
  for (int i = 0; i < NSP; i++) {
    // recent local sightings lead; the seasonal list keeps the regulars around at a trickle
    w[i] = have_pc_birds && pc_matched >= 4 ? weight_pc[i] * 2 + SPECIES[i].season[s] * 0.15f
                                            : SPECIES[i].season[s] + weight_pc[i];
    sum += w[i];
  }
  if (sum <= 0) return 0;
  float r = frand() * sum;
  for (int i = 0; i < NSP; i++)
    if ((r -= w[i]) < 0) return i;
  return 0;
}

inline void spawn_bird(int sp, float delay) {
  for (int i = 0; i < MAXB; i++) {
    Bird &b = birds[i];
    if (b.live) continue;
    b = Bird();
    b.live = true, b.sp = sp;
    const Species &s = SPECIES[sp];
    b.alt = s.alt_mode == 1 ? (rnd() % 100 < 40) : (s.alt_mode == 2 ? (mon >= 10 || mon <= 4) : false);
    b.left = rnd() & 1;
    b.x = b.left ? W + 12 + delay * 30 : -12 - delay * 30;
    b.y = frange(8, 50);
    b.bob = frand() * 6;
    tally[sp]++, dirty = true;
    // where to: ground, a feeding place, a place to wait, or a bully's claim
    bool ground_ok = (s.prefs & PF_GROUND) && (spill_count() > 3 || s.shape == SH_ROBIN || !(s.prefs & (PF_PORT | PF_TRAY | PF_SUET)));
    if (ground_ok && (!(s.prefs & ~PF_GROUND) || (rnd() % 100) < 45)) {
      go_ground(b);
      return;
    }
    int p = pick_slot(b, true);
    if (p < 0) {
      p = bully_slot(b);
      if (p >= 0) {
        Bird &o = birds[slots[p].who];
        o.flutter = 0.6f;
        int q = pick_slot(o, false);
        if (q >= 0) go_slot(o, q);
        else fly_off(o, true);
      }
    }
    if (p < 0) p = pick_slot(b, false);
    if (p < 0) {
      if (s.prefs & PF_GROUND) go_ground(b);
      else fly_off(b, false), b.live = true;
      return;
    }
    go_slot(b, p);
    return;
  }
}

inline void sim_birds(float dt) {
  bool day = dl > 0.12f;
  // new visitors
  spawn_t -= dt;
  int live = 0;
  for (auto &b : birds) live += b.live;
  if (spawn_t < 0) {
    float base = frange(6, 22);
    if (rain() || snow()) base *= 1.4f;
    if (seed < 0.03f && tray_seed < 0.02f) base *= 2.5f;
    if (dl < 0.5f) base *= 2;
    spawn_t = base;
    if (day && live < MAXB - 2 && tsec > calm_until && hawk.st == H_OFF) {
      int sp = pick_species();
      int n = 1 + (int) (rnd() % SPECIES[sp].flock);
      for (int i = 0; i < n; i++) spawn_bird(sp, i * 0.6f);
    }
  }
  for (int i = 0; i < MAXB; i++) {
    Bird &b = birds[i];
    if (!b.live) continue;
    const Species &s = SPECIES[b.sp];
    b.flutter = std::max(0.0f, b.flutter - dt);
    if (!day && b.st != B_OUT) fly_off(b, false);
    switch (b.st) {
      case B_IN:
      case B_OUT: {
        float dx = b.tx - b.x, dy = b.ty - b.y, d = sqrtf(dx * dx + dy * dy);
        float sp = (b.fleeing ? 70 : 42) * dt;
        if (d < sp + 0.5f) {
          b.x = b.tx, b.y = b.ty;
          if (b.st == B_OUT) {
            b.live = false;
            break;
          }
          if (b.to_ground) b.st = B_GROUND, b.t = frange(15, 60);
          else if (b.slot >= 0 && feeding_kind(slots[b.slot].kind)) {
            b.st = B_FEED;
            b.t = b.sp == 0 ? frange(2, 5) : frange(10, 40);  // chickadees grab a seed and go
            if (s.shape == SH_WOODY || s.shape == SH_NUTH) b.t = frange(15, 45);
            b.left = slots[b.slot].face_left;
            scare_near(b);
          } else {
            b.st = B_WAIT, b.t = frange(5, 20);
            if (b.slot >= 0) b.left = slots[b.slot].face_left;
          }
          b.next_peck = frange(0.3f, 1.2f);
        } else {
          b.x += dx / d * sp, b.y += dy / d * sp;
          if (!b.fleeing && s.shape == SH_SMALL) b.y += sinf(tsec * 9 + b.bob) * 0.6f;  // finch bounce
          b.left = dx < 0;
          if (b.slot >= 0 && slots[b.slot].who != i) b.slot = -1;  // lost the place on the way
        }
        break;
      }
      case B_WAIT: {
        b.t -= dt;
        int p = pick_slot(b, true);
        if (p >= 0 && rnd() % 30 == 0) go_slot(b, p);
        else if (b.t < 0) {
          if (rnd() % 3 == 0 && s.prefs & PF_GROUND) go_ground(b);
          else fly_off(b, false);
        }
        break;
      }
      case B_FEED: {
        b.t -= dt;
        int k = b.slot >= 0 ? slots[b.slot].kind : K_TRAY;
        if (b.slot < 0 || (!slot_has_food(b.slot)) || (feeder_blocked() && k != K_SUET)) {
          fly_off(b, feeder_blocked());
          break;
        }
        b.next_peck -= dt;
        if (b.next_peck < 0) {
          b.peck = 0.25f, b.next_peck = frange(0.5f, 1.5f);
          if (k == K_PORT_HI || k == K_PORT_LO) {
            seed = std::max(0.0f, seed - 0.00004f), dirty = true;
            if (rnd() % 8 == 0) tray_seed = std::min(1.0f, tray_seed + 0.01f);
            if (rnd() % 10 == 0) add_spill(b.x + frange(-12, 12), frange(112, 138));
          } else if (k == K_TRAY) {
            if (tray_seed > 0.02f) tray_seed -= 0.004f;
            else seed = std::max(0.0f, seed - 0.00005f);
            if (rnd() % 6 == 0) add_spill(b.x + frange(-14, 14), frange(112, 138));
          }
        }
        b.peck = std::max(0.0f, b.peck - dt);
        // neighbours of the same size squabble now and then
        if (rnd() % 2400 == 0) {
          for (auto &o : birds)
            if (o.live && &o != &b && o.st == B_FEED && SPECIES[o.sp].rank <= s.rank && fabsf(o.x - b.x) < 25 && fabsf(o.y - b.y) < 25) {
              b.flutter = 0.6f, o.flutter = 0.6f;
              int q = pick_slot(o, true);
              if (q >= 0) go_slot(o, q);
              else fly_off(o, true);
              break;
            }
        }
        if (b.t < 0) {
          int p = (b.sp == 0 && rnd() % 2) ? pick_slot(b, false) : -1;  // chickadee takes it to the branch
          if (p >= 0) go_slot(b, p);
          else if ((s.prefs & PF_GROUND) && rnd() % 3 == 0) go_ground(b);
          else fly_off(b, false);
        }
        break;
      }
      case B_GROUND: {
        b.t -= dt;
        b.next_peck -= dt;
        b.peck = std::max(0.0f, b.peck - dt);
        if (b.next_peck < 0) {
          if (rnd() % 3 == 0) {  // hop
            float nx = clampf(b.x + frange(-8, 8), 30, 148);
            b.left = nx < b.x;
            b.x = nx, b.y = clampf(b.y + frange(-2, 2), 112, 138);
          } else {
            b.peck = 0.3f;
            for (auto &sd : spill)
              if (sd.live && fabsf(sd.x - b.x) < 8 && fabsf(sd.y - b.y) < 4 && rnd() % 3 == 0) {
                sd.live = false;
                break;
              }
          }
          b.next_peck = frange(0.4f, 1.6f);
        }
        if (b.t < 0) {
          int p = pick_slot(b, true);
          if (p >= 0 && s.prefs != PF_GROUND && rnd() % 2) go_slot(b, p);
          else fly_off(b, false);
        }
        break;
      }
    }
  }
}

// ---- squirrel & hawk --------------------------------------------------------------------
inline void scare_all() {
  for (auto &b : birds)
    if (b.live && b.st != B_OUT) fly_off(b, true);
}
inline void sim_squirrel(float dt) {
  switch (sq.st) {
    case Q_OFF:
      sq.next -= dt;
      if (sq.next < 0 && dl > 0.3f && seed > 0.1f) {
        sq.st = Q_IN, sq.left = rnd() & 1, sq.x = sq.left ? W + 14 : -14, sq.y = 136;
        squirrels_today++, dirty = true;
      }
      if (sq.next < 0) sq.next = frange(900, 2700);
      break;
    case Q_IN: {
      float d = POLE_X - 1 - sq.x;
      sq.left = d < 0;
      if (fabsf(d) < 1) sq.st = Q_UP;
      else sq.x += copysignf(std::min(fabsf(d), 30 * dt), d);
      break;
    }
    case Q_UP:
      sq.y -= 18 * dt;
      if (sq.y <= TRAY_Y) {
        sq.y = TRAY_Y, sq.st = Q_EAT, sq.t = frange(30, 70), sq.x = 110;
        for (auto &b : birds)
          if (b.live && (b.st == B_FEED || b.st == B_IN) && b.slot >= 0 && slots[b.slot].kind != K_SUET) fly_off(b, true);
      }
      break;
    case Q_EAT:
      sq.t -= dt;
      seed = std::max(0.0f, seed - 0.0025f * dt), dirty = true;
      if (rnd() % 12 == 0) add_spill(frange(80, 140), frange(112, 138));
      if (sq.t < 0 || seed <= 0) sq.st = Q_DOWN, sq.x = POLE_X - 1;
      break;
    case Q_DOWN:
      sq.y += 26 * dt;
      if (sq.y >= 136) sq.y = 136, sq.st = Q_OUT, sq.left = rnd() & 1;
      break;
    case Q_OUT:
      sq.x += (sq.left ? -40 : 40) * dt;
      if (sq.x < -16 || sq.x > W + 16) sq.st = Q_OFF;
      break;
  }
}
inline void shoo_squirrel() {
  if (sq.st == Q_EAT || sq.st == Q_UP) sq.st = Q_DOWN, sq.x = POLE_X - 1;
  else if (sq.st == Q_IN) sq.st = Q_OUT, sq.left = !sq.left;
}
inline void sim_hawk(float dt) {
  switch (hawk.st) {
    case H_OFF:
      hawk.next -= dt;
      if (hawk.next < 0) {
        hawk.next = frange(2700, 9000);
        if (dl > 0.4f && !rain()) {
          hawk.st = H_SWOOP, hawk.x = -18, hawk.y = 18, hawk.t = 0;
          hawks_today++, dirty = true;
          scare_all();
        }
      }
      break;
    case H_SWOOP:
      // a fast dive past the feeder, then up into the birch
      hawk.t += dt;
      hawk.x = -18 + hawk.t * 70;
      hawk.y = 18 + sinf(clampf(hawk.x / 120, 0, 1) * 3.14159f) * 55;
      if (hawk.x > 120) hawk.st = H_LEAVE, hawk.sx = hawk.x;
      break;
    case H_LEAVE:
      hawk.x += 60 * dt, hawk.y -= 25 * dt;
      if (hawk.x > W + 20) hawk.st = H_PERCH, hawk.t = frange(25, 45), hawk.x = 40, hawk.y = 41;
      break;
    case H_PERCH:
      // it comes back to sit in the birch for a while; everyone stays away
      hawk.t -= dt;
      if (hawk.t < 0) hawk.st = H_OFF, calm_until = tsec + 40, hawk.x = -100;
      break;
  }
}

// ---- weather particles ------------------------------------------------------------------
struct Particle {
  float x = 0, y = 0, life = 0;
};
inline Particle drops[40], steam[6];
inline float steam_t = 0;
inline int precip_n() {
  int c = wx.code;
  if (c >= 95 || c == 75 || c == 86) return 40;
  if (c == 65 || c == 82) return 34;
  if (c == 73 || c == 63 || c == 81 || c == 66 || c == 67) return 26;
  if (c == 61 || c == 80 || c == 85) return 18;
  if (c == 71 || c == 77) return 16;
  if (c >= 51 && c <= 57) return 10;
  return 0;
}
inline void sim_precip(float dt) {
  int n = precip_n();
  bool sn = snow();
  for (int i = 0; i < n; i++) {
    Particle &p = drops[i];
    if (p.life <= 0) {
      p.x = frange(0, W), p.y = frange(0, SILL), p.life = 1;
      continue;
    }
    if (sn) p.x += (wx.wind * 0.3f + sinf(tsec * 1.3f + i) * 4) * dt, p.y += (9 + (i % 3) * 4) * dt;
    else p.x += wx.wind * 0.6f * dt, p.y += 100 * dt;
    if (p.y > SILL || p.x > W + 10) p.x = frange(-20, W), p.y = frange(-10, 0);
  }
  // steam from the mug in the morning
  bool morning = hh >= 6 && hh < 10;
  steam_t -= dt;
  if (morning && steam_t < 0) {
    for (auto &p : steam)
      if (p.life <= 0) {
        p.x = 139 + frange(-1, 1), p.y = 139, p.life = 2.5f;
        break;
      }
    steam_t = 0.8f;
  }
  for (auto &p : steam)
    if (p.life > 0) p.y -= 5 * dt, p.x += sinf(tsec * 3 + p.life * 2) * 2 * dt, p.life -= dt;
}

// ---- background -----------------------------------------------------------------------
inline void S(int x, int y, uint16_t c) {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  bg[y * W + x] = c;
}
inline void M(int x, int y, uint16_t c) {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  bg[y * W + x] = c;
  mask[y * W + x] = 1;
}
inline void SR_(int x, int y, int w, int h, uint16_t c, bool m = false) {
  for (int j = y; j < y + h; j++)
    for (int i = x; i < x + w; i++) m ? M(i, j, c) : S(i, j, c);
}
inline void SL(int x0, int y0, int x1, int y1, uint16_t c) {
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
  while (true) {
    S(x0, y0, c);
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) err += dy, x0 += sx;
    if (e2 <= dx) err += dx, y0 += sy;
  }
}

inline void build_bg() {
  compute_light();
  built_ms = millis();
  need_rebuild = false;
  memset(mask, 0, W * H);
  int sea = season();
  bool snowg = snowy_ground();
  // sky
  for (int y = 0; y < GROUND_Y; y++) {
    uint16_t c = mix(sky_top, sky_hor, powf(y / (float) GROUND_Y, 1.2f));
    for (int x = 0; x < W; x++) bg[y * W + x] = c;
  }
  // stars
  if (dl < 0.5f && cloudiness() < 0.7f)
    for (uint32_t i = 0; i < 50; i++) {
      uint32_t h = hsh(i * 2654435761u + 3);
      int x = h % W, y = (h >> 8) % 50;
      bg[y * W + x] = mix(bg[y * W + x], C(0xffffff), (0.5f - dl) * 1.6f * (0.3f + ((h >> 16) % 60) / 100.0f));
    }
  // far woods: spruce and pine against the sky, bare hardwoods between them out of season
  uint16_t far = mix(sky_hor, lit(0x24382e), 0.75f), far2 = mix(sky_hor, lit(0x2c4636), 0.6f);
  uint16_t hard = sea == 2 ? mix(sky_hor, lit(0x4a6a3a), 0.6f) : (mon == 10 ? mix(sky_hor, lit(0xb0603a), 0.55f) : mix(sky_hor, lit(0x6a6058), 0.45f));
  for (int x = 0; x < W; x++) {
    int h = 6 + (int) (hsh(x / 7 + 11) % 6);
    for (int y = GROUND_Y - h; y < GROUND_Y; y++) S(x, y, hard);
  }
  for (int t = 0; t < 22; t++) {
    uint32_t h = hsh(t * 977 + 5);
    int cx = (int) (h % 170) - 5, ht = 14 + (int) ((h >> 8) % 18), base = GROUND_Y + 1;
    uint16_t c = (h >> 20) & 1 ? far : far2;
    for (int j = 0; j < ht; j++) {
      int w = (j * 5) / ht + ((j % 3) == 0 ? 1 : 0);
      for (int i = -w; i <= w; i++) S(cx + i, base - ht + j, c);
    }
    if (snowg)
      for (int j = 3; j < ht; j += 4) S(cx - (j * 5) / ht, base - ht + j, mix(c, C(0xe8eef4), 0.5f));
  }
  // a red barn across the field
  uint16_t barn = lit(0x9a3328), barnd = lit(0x7a2820), trim = lit(0xe8e4dc);
  SR_(132, 72, 18, 11, barn);
  for (int r = 0; r < 5; r++) SR_(141 - (6 + 3 * r) / 2, 67 + r, 6 + 3 * r, 1, snowg && r < 2 ? C(0xe0e6ec) : barnd);
  SR_(139, 76, 4, 7, barnd);
  SL(139, 76, 142, 82, trim), SL(142, 76, 139, 82, trim);
  // ground: lawn or snow, darker nearer the window
  for (int y = GROUND_Y; y < H; y++) {
    float t = (y - GROUND_Y) / (float) (H - GROUND_Y);
    uint32_t a, b;
    if (snowg) a = 0xdfe6ee, b = 0xc4cfdc;
    else if (sea == 2) a = 0x6f9a4a, b = 0x4a7a32;
    else if (sea == 1) a = 0x8a9a56, b = 0x6a7a3e;
    else a = 0x9a8f62, b = 0x7a6e48;
    uint16_t c0 = lit(a), c1 = lit(b);
    for (int x = 0; x < W; x++) {
      uint32_t h = hsh(x * 31 + y * 977);
      uint16_t c = mix(c0, c1, t);
      if ((h & 15) == 0) c = mix(c, snowg ? lit(0xffffff) : lit(0x5a5032), 0.35f);
      bg[y * W + x] = c;
    }
  }
  // fence
  uint16_t fw = lit(0x8a8070), fwd = lit(0x6a6054), fs = snowg ? lit(0xeef2f6) : fw;
  SR_(0, 90, W, 1, fw), SR_(0, 96, W, 1, fwd);
  for (int x = 4; x < W; x += 14) SR_(x, 86, 2, 13, fwd), S(x, 86, fs), S(x + 1, 86, fs);
  if (snowg) SR_(0, 89, W, 1, fs);
  // paper birch on the left with its branch
  uint16_t bark = lit(0xe8e4dc), barkd = lit(0xb8b2a8), barkk = lit(0x2a2622);
  for (int y = 0; y < H; y++)
    for (int x = 6; x <= 14; x++) {
      uint32_t h = hsh(x / 2 * 31 + y / 2 * 7);
      uint16_t c = x >= 13 ? barkd : bark;
      if ((h % 23) == 0 || ((y % 9) == 0 && (h & 3) == 0)) c = barkk;
      S(x, y, c);
    }
  auto branch_y = [](int x) { return 46 - (x - 14) / 6; };
  for (int x = 14; x <= 52; x++) {
    int y = branch_y(x), th = x < 30 ? 2 : 1;
    for (int j = 0; j < th; j++) S(x, y + j, j ? barkd : bark);
  }
  uint16_t twig = lit(0x5a4a40);
  SL(30, branch_y(30), 34, 34, twig), SL(42, branch_y(42), 46, 33, twig), SL(50, branch_y(50), 56, 36, twig);
  SL(22, branch_y(22), 20, 52, twig), SL(38, branch_y(38) + 1, 40, 50, twig);
  if (sea == 1 || sea == 2) {  // leaves in the warm months
    uint16_t lf = lit(sea == 1 ? 0x8ac050 : 0x4a8a3a), lf2 = lit(sea == 1 ? 0x6aa040 : 0x3a6a2a);
    for (int i = 0; i < 60; i++) {
      uint32_t h = hsh(i * 131 + 9);
      int x = 18 + (int) (h % 40), y = 30 + (int) ((h >> 8) % 22);
      S(x, y, (h >> 16) & 1 ? lf : lf2);
    }
  } else if (snowg) {
    for (int x = 14; x <= 52; x++) S(x, branch_y(x) - 1, C(0xf0f4f8));
  }
  // shepherd's hook, tube feeder, tray and suet cage
  uint16_t pole = lit(0x23262a), poleh = lit(0x4a5058);
  SR_(POLE_X, 26, 2, 120, pole);
  SR_(POLE_X, 26, 1, 120, poleh);
  SL(POLE_X, 26, POLE_X + 3, 22, pole), SL(POLE_X + 3, 22, 110, 21, pole), SL(110, 21, 113, 23, pole), SL(113, 23, 113, 27, pole);
  SL(POLE_X, 50, 88, 50, pole), SL(88, 50, 88, 53, pole);
  uint16_t wire = lit(0x6a6e74);
  SL(112, 27, 112, 35, wire);
  uint16_t cap = lit(0x2e6a3a), caph = lit(0x4a8a52);
  SR_(107, 36, 11, 4, cap), SR_(108, 36, 9, 1, caph);
  for (int y = TUBE_TOP; y <= TUBE_BOT; y++) {
    S(TUBE_X0 - 1, y, lit(0xcfd8de));
    S(TUBE_X1 + 1, y, lit(0x9aa4ac));
    for (int x = TUBE_X0; x <= TUBE_X1; x++) bg[y * W + x] = mix(bg[y * W + x], lit(0xdfe8ee), 0.45f);
  }
  uint16_t metal = lit(0x8a9098), metald = lit(0x5a6068);
  for (int py : {UPPER_PORT - 2, LOWER_PORT - 2}) {
    SR_(TUBE_X0 - 2, py - 1, 2, 3, metal), SR_(TUBE_X1 + 1, py - 1, 2, 3, metal);
    SR_(TUBE_X0 - 6, py + 2, 4, 1, metald), SR_(TUBE_X1 + 3, py + 2, 4, 1, metald);  // perches
  }
  SR_(107, TUBE_BOT + 1, 11, 2, cap);
  uint16_t tray = lit(0x3a5a3a), trayh = lit(0x5a7a52);
  SR_(98, TRAY_Y + 1, 29, 2, tray), SR_(98, TRAY_Y, 1, 1, trayh), SR_(126, TRAY_Y, 1, 1, trayh);
  SL(112, TUBE_BOT + 3, 112, TRAY_Y, metald);
  uint16_t suet = lit(0xd8c08a), suetd = lit(0xb89a60), cage = lit(0x2a2c30);
  SR_(85, 54, 7, 11, suet);
  for (int y = 54; y < 65; y++)
    for (int x = 85; x < 92; x++)
      if ((hsh(x * 7 + y * 13) & 3) == 0) S(x, y, suetd);
  for (int x = 84; x <= 92; x += 2) SR_(x, 53, 1, 13, cage);
  for (int y = 53; y <= 65; y += 3) SR_(84, y, 9, 1, cage);
  // window: painted frame, centre mullion, sill with a plant and a mug
  uint16_t fr = indoor(0xece6da), frs = indoor(0xc8c0b2), frd = indoor(0xa89e8e);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      bool edge = x < FRAME || x >= W - FRAME || y < FRAME || y >= SILL;
      bool mull = x >= MULL && x <= MULL + 2;
      if (edge || mull) M(x, y, (x == FRAME - 1 || y == FRAME - 1 || x == MULL + 2) ? frs : fr);
    }
  for (int x = 0; x < W; x++) M(x, SILL, frd), M(x, SILL + 1, indoor(0xf4f0e8));
  for (int y = SILL + 2; y < H; y++)
    for (int x = 0; x < W; x++) M(x, y, mix(fr, frd, (y - SILL) / 12.0f));
  for (int y = FRAME; y < SILL; y++) M(W - FRAME, y, frs), M(MULL, y, frs);
  // frost on the panes in deep cold
  if (wx.have && wx.temp < 20) {
    uint16_t fz = C(0xf0f6fc);
    int cs[4][2] = {{FRAME, FRAME}, {FRAME, SILL - 1}, {W - FRAME - 1, SILL - 1}, {MULL + 3, SILL - 1}};
    for (auto &c : cs)
      for (int j = -14; j <= 14; j++)
        for (int i = -14; i <= 14; i++) {
          int x = c[0] + i, y = c[1] + j;
          if (masked(x, y)) continue;
          int d2 = i * i + j * j;
          if (d2 < 196 && (int) (hsh(x * 977 + y * 31) % 196) > d2 + 20) bg[y * W + x] = mix(bg[y * W + x], fz, 0.55f);
        }
  }
  // plant and mug on the sill
  uint16_t pot = indoor(0xb8603a), potd = indoor(0x8a4428), leaf = indoor(0x3a7a3a), leaf2 = indoor(0x5a9a4a);
  SR_(12, 141, 10, 7, pot, true), SR_(11, 140, 12, 2, potd, true);
  for (int i = 0; i < 26; i++) {
    uint32_t h = hsh(i * 37 + 1);
    int x = 10 + (int) (h % 14), y = 128 + (int) ((h >> 8) % 12);
    M(x, y, (h >> 16) & 1 ? leaf : leaf2), M(x, y + 1, leaf);
  }
  uint16_t mug = indoor(0x3a6a9a), mugh = indoor(0x5a8aba);
  SR_(135, 141, 8, 7, mug, true), SR_(136, 141, 1, 7, mugh, true), SR_(143, 142, 2, 1, mug, true), SR_(144, 143, 1, 2, mug, true),
      SR_(143, 145, 2, 1, mug, true);
  // a faint reflection of the room lamp in the glass at night
  if (dl < 0.3f)
    for (int j = -7; j <= 7; j++)
      for (int i = -7; i <= 7; i++) {
        int x = 140 + i, y = 18 + j;
        float d = sqrtf((float) (i * i + j * j)) / 8;
        if (d < 1 && !masked(x, y)) {
          int r0, g0, b0;
          unpack(bg[y * W + x], r0, g0, b0);
          float a = (1 - d) * 50;
          bg[y * W + x] = rgb(std::min(255, r0 + (int) a), std::min(255, g0 + (int) (a * 0.7f)), std::min(255, b0 + (int) (a * 0.3f)));
        }
      }
}

// ---- drawing --------------------------------------------------------------------------
inline void draw_tpl(const char *const *rows, int n, int x, int y, const uint16_t *cols, const bool *skip, bool flip,
                     int head_dx = 0, int head_dy = 0, int head_rows = 0, bool rotate = false) {
  for (int j = 0; j < n; j++) {
    int w = strlen(rows[j]);
    int ox = j < head_rows ? head_dx : 0, oy = j < head_rows ? head_dy : 0;
    for (int i = 0; i < w; i++) {
      char ch = rows[j][flip ? w - 1 - i : i];
      if (ch == '.') continue;
      const char *kp = strchr(KEYS, ch);
      if (!kp) continue;
      int k = kp - KEYS;
      if (skip[k]) continue;
      if (rotate) mput(x + j, y - i, cols[k]);
      else mput(x + i + (flip ? -ox : ox), y + j + oy, cols[k]);
    }
  }
}

inline void bird_colors(const Bird &b, uint16_t *cols, bool *skip) {
  const Species &s = SPECIES[b.sp];
  const uint32_t *src = b.alt && s.alt[0] ? s.alt : s.c;
  for (int k = 0; k < 12; k++) {
    skip[k] = src[k] == NO;
    cols[k] = skip[k] ? 0 : lit(src[k]);
  }
}

inline void draw_bird(Bird &b) {
  const Species &s = SPECIES[b.sp];
  uint16_t cols[12];
  bool skip[12];
  bird_colors(b, cols, skip);
  int x = (int) lroundf(b.x), y = (int) lroundf(b.y);
  bool big = s.shape == SH_JAY || s.shape == SH_DOVE || s.shape == SH_ROBIN;
  bool flying = b.st == B_IN || b.st == B_OUT || b.flutter > 0;
  if (flying) {
    bool up = ((int) (tsec * (b.fleeing ? 16 : 11) + b.bob) & 1);
    const char *const *rows = big ? (up ? FL_UP : FL_DN) : (up ? F_UP : F_DN);
    int w = big ? 12 : 9;
    draw_tpl(rows, 4, x - w / 2, y - 3, cols, skip, b.left);
    b.bx = x - w / 2, b.by = y - 4, b.bw = w, b.bh = 5;
    return;
  }
  int kind = b.slot >= 0 ? slots[b.slot].kind : -1;
  int shape = s.shape;
  if ((shape == SH_WOODY || shape == SH_NUTH) && !(kind == K_SUET || kind == K_TRUNK)) shape = SH_SMALL;
  const Tpl &t = TPL[shape];
  int w = strlen(t.rows[0]);
  int ox = b.left ? x - (w - 1 - t.foot) : x - t.foot;
  int oy = y - t.n + 1;
  bool pk = b.peck > 0;
  if (shape == SH_WOODY || shape == SH_NUTH) {
    // clingers: woodpeckers hitch with the beak tapping, nuthatches hang head-down
    int tap = pk ? 1 : 0;
    draw_tpl(t.rows, t.n, ox + (b.left ? -tap : tap), oy, cols, skip, b.left);
  } else {
    int hr = shape == SH_SMALL ? 4 : (shape == SH_JAY ? 4 : 3);
    draw_tpl(t.rows, t.n, ox, oy, cols, skip, b.left, pk ? 1 : 0, pk ? 2 : 0, hr);
  }
  b.bx = ox, b.by = oy, b.bw = w, b.bh = t.n;
}

static const char *const SQ_RUN1[] = {".ll.........", "llll.....g..", "lll.l...gggk", "ll..lggggggn",
                                      ".l.ggggggww.", "...gggggwww.", "...gg.gg.gg.", "..gg.......g"};
static const char *const SQ_RUN2[] = {".ll.........", "llll.....g..", "lll.l...gggk", "ll..lggggggn",
                                      ".l.ggggggww.", "...gggggwww.", "....ggg.gg..", "...g....g..."};
static const char *const SQ_SIT[] = {"......g.g.", ".....gggk.", "ll...ggggn", "lll.gggw..", "l.l.ggwwh.",
                                     "l..lggww..", "l..lgggw..", ".l.lgggg..", "..llggg...", "....gg.gg."};
inline void draw_sq_tpl(const char *const *rows, int n, int x, int y, bool flip, bool rotate) {
  uint16_t pal[6] = {lit(0x7a7a80), lit(0x9c9a98), lit(0xe8e2d6), lit(0x111111), lit(0x3a3030), lit(0xc0a080)};
  static const char *keys = "glwknh";
  for (int j = 0; j < n; j++) {
    int w = strlen(rows[j]);
    for (int i = 0; i < w; i++) {
      char ch = rows[j][flip ? w - 1 - i : i];
      if (ch == '.') continue;
      const char *kp = strchr(keys, ch);
      if (!kp) continue;
      if (rotate) mput(x + j, y - i, pal[kp - keys]);
      else mput(x + i, y + j, pal[kp - keys]);
    }
  }
}
inline int sq_bx = 0, sq_by = 0, sq_bw = 0, sq_bh = 0;
inline void draw_squirrel() {
  sq_bw = 0;
  if (sq.st == Q_OFF) return;
  int x = (int) sq.x, y = (int) sq.y;
  if (sq.st == Q_IN || sq.st == Q_OUT) {
    bool f = ((int) (tsec * 10)) & 1;
    draw_sq_tpl(f ? SQ_RUN1 : SQ_RUN2, 8, x - 6, y - 7, sq.left, false);
    sq_bx = x - 6, sq_by = y - 7, sq_bw = 12, sq_bh = 8;
  } else if (sq.st == Q_UP || sq.st == Q_DOWN) {
    // on the pole, head up going up and down going down
    bool f = ((int) (tsec * 10)) & 1;
    if (sq.st == Q_UP) draw_sq_tpl(f ? SQ_RUN1 : SQ_RUN2, 8, x - 7, y + 4, false, true);
    else draw_sq_tpl(f ? SQ_RUN1 : SQ_RUN2, 8, x - 7, y - 8, true, true);
    sq_bx = x - 8, sq_by = y - 9, sq_bw = 10, sq_bh = 14;
  } else {
    draw_sq_tpl(SQ_SIT, 10, x - 5, y - 9, true, false);
    sq_bx = x - 5, sq_by = y - 9, sq_bw = 10, sq_bh = 10;
  }
}

static const char *const HK_FLY[] = {"......ww........", ".......www......", "lllbbbbbbbbbhhp.", "......uuuu......", "......www.......",
                                     ".....ww........."};
static const char *const HK_PERCH[] = {".....hh...", "....hhhh..", "....hfepp.", "....ffp...", "...bbuuu..", "..bbwukuu.",
                                       "..bwwuuku.", ".bbwwukuu.", ".bwwwuuku.", ".bwwwuuu..", "..wwwuu...", "...llll...",
                                       "...lkll...", "...llll...", "...lkll...", "...ll.q..."};
inline void draw_hawk() {
  if (hawk.st == H_OFF) return;
  uint16_t cols[12] = {lit(0x2a2f38), 0, lit(0xe08a20), lit(0x6a6a5a), lit(0xd8d0c0), lit(0xe8e0d0),
                       lit(0x5a6a7a), lit(0x4a5868), lit(0xa05a30), lit(0xd89a70), lit(0x6a7480), lit(0xd8b040)};
  bool skip[12] = {false, true, false, false, false, false, false, false, false, false, false, false};
  if (hawk.st == H_PERCH) draw_tpl(HK_PERCH, 16, (int) hawk.x - 4, (int) hawk.y - 15, cols, skip, true);
  else draw_tpl(HK_FLY, 6, (int) hawk.x - 8, (int) hawk.y - 3, cols, skip, false);
}

inline void draw_seed() {
  // the tube fills from the bottom; the shown level eases toward the real one (refills pour in)
  int top = TUBE_BOT - (int) (seed_shown * (TUBE_BOT - TUBE_TOP));
  uint16_t s1 = lit(0x3a3530), s2 = lit(0x6a6058), s3 = lit(0xc8a870);
  for (int y = std::max(TUBE_TOP, top); y <= TUBE_BOT; y++)
    for (int x = TUBE_X0; x <= TUBE_X1; x++) {
      uint32_t h = hsh(x * 13 + y * 101) % 5;
      put(x, y, h < 2 ? s1 : (h < 4 ? s2 : s3));
    }
  // seed on the tray
  int nt = (int) (tray_seed * 14);
  for (int i = 0; i < nt; i++) {
    uint32_t h = hsh(i * 7 + 1);
    put(100 + (int) (h % 25), TRAY_Y, (h >> 8) & 1 ? s1 : s3);
  }
  // spilled on the ground
  for (auto &s : spill)
    if (s.live) mput(s.x, s.y, (s.x + s.y) & 1 ? s1 : s3);
}

inline void draw_precip() {
  int n = precip_n();
  if (!n) return;
  bool sn = snow();
  uint16_t c = sn ? mix(C(0xf4f8ff), C(0x6a7488), 1 - dl) : mix(C(0xa8bccc), C(0x3a4658), 1 - dl);
  for (int i = 0; i < n; i++) {
    int x = (int) drops[i].x, y = (int) drops[i].y;
    if (sn) {
      mput(x, y, c);
      if (i % 4 == 0) mput(x + 1, y, c);
    } else {
      mput(x, y, c), mput(x, y - 1, c), mput(x - 1, y - 2, c);
    }
  }
  // drops running down the glass
  if (!sn)
    for (int i = 0; i < 6; i++) {
      int x = 10 + (int) (hsh(i * 77) % 140);
      int y = FRAME + (int) (fmodf(tsec * (4 + i % 3) + i * 37, SILL - FRAME));
      mput(x, y, mix(c, C(0xffffff), 0.3f));
    }
}

inline void draw_bits() {
  uint16_t st = indoor(0xe8e8e8);
  for (auto &p : steam)
    if (p.life > 0) put((int) p.x, (int) p.y, p.life < 0.8f ? avg(st, get((int) p.x, (int) p.y)) : st);
}

// ---- tally page -------------------------------------------------------------------------
inline bool page_open = false;
inline uint32_t page_until = 0;
inline void draw_page() {
  uint16_t paper = C(0xeee6d4), ink = C(0x2f3a2a), dim = C(0x8a8a78), rule = C(0xc8cfc0);
  fill(paper);
  text(6, 5, "TODAY", ink);
  int total = 0;
  for (int i = 0; i < NSP; i++) total += tally[i];
  char b[40];
  snprintf(b, sizeof b, "%d", total);
  text(W - 6 - text_width(b), 5, b, ink);
  hline(4, 15, W - 8, rule);
  int order[NSP], n = 0;
  for (int i = 0; i < NSP; i++)
    if (tally[i]) order[n++] = i;
  std::sort(order, order + n, [](int a, int b2) { return tally[a] > tally[b2]; });
  int y = 19;
  for (int i = 0; i < n && y < 128; i++, y += 10) {
    const char *nm = SPECIES[order[i]].name;
    char sh[24];
    snprintf(sh, sizeof sh, "%.20s", nm);
    text(6, y, sh, ink);
    snprintf(b, sizeof b, "%d", tally[order[i]]);
    text(W - 6 - text_width(b), y, b, ink);
  }
  if (!n) text(6, 19, "NO VISITORS", dim);
  hline(4, 130, W - 8, rule);
  snprintf(b, sizeof b, "SQUIRREL %d  HAWK %d", squirrels_today, hawks_today);
  text(6, 134, b, ink);
  if (wx.have) snprintf(b, sizeof b, "SEED %d%%  %.0f*F %s", (int) (seed * 100 + 0.5f), wx.temp, code_word(wx.code));
  else snprintf(b, sizeof b, "SEED %d%%", (int) (seed * 100 + 0.5f));
  text(6, 145, b, ink);
}

// ---- labels, touch ----------------------------------------------------------------------
struct Label {
  char a[30] = {0}, b[30] = {0};
  int x = 80, y = 10;
  uint32_t until = 0;
};
inline Label lab;
inline void show_label(const char *a, const char *b, int x, int y) {
  snprintf(lab.a, sizeof lab.a, "%s", a);
  snprintf(lab.b, sizeof lab.b, "%s", b ? b : "");
  int w = std::max(text_width(lab.a), text_width(lab.b));
  lab.x = std::max(w / 2 + 4, std::min(W - w / 2 - 4, x));
  lab.y = std::max(4, std::min(H - 24, y));
  lab.until = millis() + 5000;
}

inline void handle_touch() {
  Event e = poll();
  if (e == NONE) return;
  if (page_open) {
    if (e == TAP || e == SWIPE_DOWN || e == HOLD) page_open = false;
    return;
  }
  if (e == SWIPE_UP) {
    page_open = true, page_until = millis() + 30000;
    return;
  }
  if (e != TAP) return;
  int x = event_x, y = event_y;
  Bird *best = nullptr;
  int bd = 999;
  for (auto &b : birds) {
    if (!b.live || b.bw == 0) continue;
    if (x < b.bx - 3 || x > b.bx + b.bw + 3 || y < b.by - 3 || y > b.by + b.bh + 3) continue;
    int d = abs(x - (b.bx + b.bw / 2)) + abs(y - (b.by + b.bh / 2));
    if (d < bd) bd = d, best = &b;
  }
  if (best) {
    char t[20];
    snprintf(t, sizeof t, "TODAY %d", tally[best->sp]);
    show_label(SPECIES[best->sp].name, t, best->bx + best->bw / 2, best->by - 22);
    return;
  }
  if (sq_bw && x >= sq_bx - 4 && x <= sq_bx + sq_bw + 4 && y >= sq_by - 4 && y <= sq_by + sq_bh + 4) {
    show_label("GRAY SQUIRREL", "", sq_bx + sq_bw / 2, sq_by - 12);
    shoo_squirrel();
    return;
  }
  if (hawk.st == H_PERCH && fabsf(x - hawk.x) < 9 && y > hawk.y - 18 && y < hawk.y + 3) {
    show_label("COOPER'S HAWK", "", (int) hawk.x, (int) hawk.y - 30);
    return;
  }
  // anywhere else: top up the feeder
  if (seed < 0.98f || tray_seed < 0.3f) {
    seed = 1.0f, tray_seed = std::max(tray_seed, 0.4f), dirty = true;
  }
}

// ---- data from the PC -------------------------------------------------------------------
//   wx <TAB> tempF code is_day wind_mph wind_dir_deg visibility_m sunrise_min sunset_min
//   birds <TAB> count          (starts a new list of recent sightings)
//   bird <TAB> common name <TAB> observations in the last 30 days
inline void update(const std::string &data) {
  size_t s = 0;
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
      wx.wind = strtof(f[4].c_str(), nullptr), wx.have = true;
      int sr = atoi(f[7].c_str()), ss = atoi(f[8].c_str());
      if (sr > 0 && ss > sr) sunrise = sr, sunset = ss, sun_from_pc = true;
      need_rebuild = true;
    } else if (f[0] == "birds") {
      for (int i = 0; i < NSP; i++) weight_pc[i] = 0;
      have_pc_birds = true, pc_matched = 0;
    } else if (f[0] == "bird" && n >= 3) {
      std::string nm = f[1];
      for (auto &ch : nm) ch = tolower(ch);
      float cnt = strtof(f[2].c_str(), nullptr);
      for (int i = 0; i < NSP; i++)
        if (nm.find(SPECIES[i].key) != std::string::npos) {
          if (weight_pc[i] == 0) pc_matched++;
          weight_pc[i] += sqrtf(std::max(0.0f, cnt));
        }
    }
  }
}

// ---- setup and frame --------------------------------------------------------------------
inline void init() {
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  mask = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  memset(tally, 0, sizeof tally);
  for (int i = 0; i < NSP; i++) weight_pc[i] = 0;
  pref = esphome::global_preferences->make_preference<Saved>(0x46454544u, true);
  Saved sv{};
  if (pref.load(&sv) && sv.version == SAVE_VER) {
    day_key = sv.day;
    memcpy(tally, sv.tally, sizeof tally);
    squirrels_today = sv.squirrels, hawks_today = sv.hawks;
    seed = clampf(sv.seed, 0, 1);
  }
  seed_shown = seed;
  sq.next = frange(300, 1500);
  hawk.next = frange(1800, 6000);
  saved_ms = millis();
  build_bg();
}

inline void set_time(bool valid, int h, int m, int s, int month, int day_of_year, int yr, uint32_t ts) {
  if (!valid) return;
  bool was = time_ok;
  time_ok = true, hh = h, mi = m, se = s, mon = month, doy = day_of_year, year = yr, epoch = ts;
  if (!sun_from_pc && mon >= 1 && mon <= 12) sunrise = SR[mon - 1], sunset = SS[mon - 1];
  if (!was) need_rebuild = true;
  int32_t key = yr * 1000 + day_of_year;
  if (key != day_key) {
    if (day_key >= 0) {  // a new day: fresh tally
      memset(tally, 0, sizeof tally);
      squirrels_today = hawks_today = 0;
    }
    day_key = key, dirty = true;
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
  if (!time_ok) {
    uint32_t s = 10 * 3600 + ms / 1000;
    hh = (s / 3600) % 24, mi = (s / 60) % 60, se = s % 60;
  }
  if (need_rebuild || ms - built_ms > 30000) build_bg();
  handle_touch();
  if (page_open && ms > page_until) page_open = false;

  sim_birds(dt);
  sim_squirrel(dt);
  sim_hawk(dt);
  sim_precip(dt);
  if (seed_shown < seed) seed_shown = std::min(seed, seed_shown + dt * 0.5f);
  else seed_shown = seed;
  if (dirty && time_ok && ms - saved_ms > 300000) save_now();

  if (page_open) {
    draw_page();
    present();
    return;
  }
  memcpy(buf, bg, W * H * 2);
  draw_seed();
  // ground birds and the squirrel first, then the feeder birds, then anyone flying
  for (auto &b : birds)
    if (b.live && b.st == B_GROUND) draw_bird(b);
  draw_squirrel();
  for (auto &b : birds)
    if (b.live && (b.st == B_FEED || b.st == B_WAIT) && b.flutter <= 0) draw_bird(b);
  for (auto &b : birds)
    if (b.live && (b.st == B_IN || b.st == B_OUT || b.flutter > 0)) draw_bird(b);
  for (auto &b : birds)
    if (!b.live) b.bw = 0;
  draw_hawk();
  draw_precip();
  draw_bits();
  if (ms < lab.until) {
    label(lab.x, lab.y, lab.a);
    if (lab.b[0]) label(lab.x, lab.y + 11, lab.b, C(0xd8dde4));
  }
  present();
}

}  // namespace feeder
