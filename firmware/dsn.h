// Deep Space Network: which NASA dish is talking to which spacecraft, right now.
// EARTH view: the Earth seen from above the north pole, Sun to the left, turning in real time, with
// Goldstone, Madrid and Canberra on it. Every spacecraft a dish is pointed at sits around the Earth in its
// real direction (worked out from the dish's azimuth and elevation) at a log-scaled distance, next to the
// Moon, Sun, Mars, Jupiter and Saturn. Orange pulses run out along an uplink, teal pulses run in along a
// downlink; the faster and denser the stream, the higher the data rate. Spacecraft heard in the last
// 12 hours stay as dim sprites.
// SCALE view: the same spacecraft on one log distance ruler, with one-way light time along the bottom.
// DISHES view: every dish at the three complexes, side on, at its real elevation, with its target.
// Bottom strip: spacecraft in contact with distance, round-trip light time and downlink rate.
// Touch: swipe left/right (or tap the view name) for the next view; tap a spacecraft, a strip row or a
// dish for its card (tap again to close); tap a complex on the Earth for the dish board.
// Full 480x480 through pixels.h (no LVGL). Data: companion/sensecap/dsn.py through the set_dsn action.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "dsn_earth.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace dsn {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "dsn.h must be included before pixels.h");

static const float DEG = 0.017453293f;
static const int TOP_H = 30, AREA_B = 380, HEAD_Y = 382, ROW_Y = 392, ROW_H = 29, ROWS = 3;
static const int CX = 240, CY = 205, RE = 64, R_IN = 88, R_OUT = 168;
static const int CARD_Y = 190;
static const char *const SITE_NAME[3] = {"GOLDSTONE", "MADRID", "CANBERRA"};
static const float SITE_LAT[3] = {35.24f, 40.24f, -35.22f}, SITE_LON[3] = {-116.89f, -4.25f, 148.98f};
static const float SITE_RHO[3] = {0.476f, 0.436f, 0.919f};  // radius on the Earth disc (Lambert, edge at 60 S)

inline uint16_t C_BG, C_PANEL, C_ROW, C_RULE, C_TXT, C_DIM, C_FAINT, C_SHADOW, C_UP, C_DOWN, C_LIVE, C_WARN, C_BAD,
    C_RING, C_LINK, C_FOCUS, C_SUN, C_MOON, C_MARS, C_JUP, C_SAT;
inline uint16_t SEA[8], LANDC[8];

inline void colours() {
  C_BG = px::hex(0x04070D);
  C_PANEL = px::hex(0x0C1622);
  C_ROW = px::hex(0x14273A);
  C_RULE = px::hex(0x22364A);
  C_TXT = px::hex(0xEEF2F6);
  C_DIM = px::hex(0x8FA1B6);
  C_FAINT = px::hex(0x566A82);
  C_SHADOW = px::hex(0x010306);
  C_UP = px::hex(0xFFA85C);
  C_DOWN = px::hex(0x5FE6D0);
  C_LIVE = px::hex(0x7CF08A);
  C_WARN = px::hex(0xFFB547);
  C_BAD = px::hex(0xFF6B5E);
  C_RING = px::hex(0x1B2B40);
  C_LINK = px::hex(0x2C4666);
  C_FOCUS = px::hex(0xFFE08A);
  C_SUN = px::hex(0xFFD66B);
  C_MOON = px::hex(0xC9CED6);
  C_MARS = px::hex(0xE0704A);
  C_JUP = px::hex(0xD9B38C);
  C_SAT = px::hex(0xE6D08A);
  for (int i = 0; i < 8; i++) {
    float t = i / 7.0f;
    SEA[i] = px::mix(px::hex(0x071326), px::hex(0x1C4E86), t);
    LANDC[i] = px::mix(px::hex(0x10201C), px::hex(0x4E9A6A), t);
  }
}

// ---- data ---------------------------------------------------------------------------------------------
struct Craft {
  std::string code, name, about;
  int sprite = 0, launched = 0;
  float ang = 0, dec = 0, rtlt = 0;
  double km = 0;
  uint32_t last = 0, start = 0;
  bool tracked = false, up = false, down = false;
  double bps = 0;
  int sx = 0, sy = 0;  // where the EARTH view drew it
};
struct Dish {
  int site = 0, size = 34, state = 0;
  float az = 0, el = 90;
  std::string name, activity, target;
  int x = 0, y = 0, w = 0;  // DISHES view cell
};
struct Link {
  std::string dish, code, up_band, down_band;
  bool up = false, down = false;
  float kw = 0, dbm = 0;
  double bps = 0;
};
struct Body {
  std::string name;
  float ang = 0;
  double km = 0;
};
struct Data {
  std::vector<Craft> craft;
  std::vector<Dish> dishes;
  std::vector<Link> links;
  std::vector<Body> bodies;
  int wind[3] = {-1, -1, -1}, tz[3] = {-480, 60, 660};
  double epoch = 0;
  float sub_lon = 0, sun_dec = 0;
};
inline Data cur, inc;
inline bool have = false;
inline uint32_t rx_ms = 0;
inline std::vector<int> rows;  // craft in contact (then pointed at, no signal), nearest first

enum View { EARTH = 0, SCALE, DISHES };
inline View view = EARTH;
inline std::string sel;       // craft card
inline int sel_dish = -1;     // dish card
inline uint32_t card_ms = 0, focus_ms = 0;
inline int focus = 0;         // index into rows
inline uint16_t *bg = nullptr;
inline bool bg_dirty = true;
inline float bg_sub = 999;

inline double pc_epoch = 0, sntp_epoch = 0;
inline uint32_t pc_ms = 0, sntp_ms = 0;
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0;

inline double now_epoch() {
  uint32_t ms = esphome::millis();
  if (sntp_epoch > 0) return sntp_epoch + (ms - sntp_ms) / 1000.0;
  if (pc_epoch > 0) return pc_epoch + (ms - pc_ms) / 1000.0;
  return 0;
}
inline float sub_now() {  // longitude under the Sun now: 15 degrees west every hour
  double dt = cur.epoch > 0 ? now_epoch() - cur.epoch : 0;
  return cur.sub_lon - (float) (dt * (360.0 / 86400.0));
}

// ---- helpers ------------------------------------------------------------------------------------------
inline int tw(const std::string &s, int sc) { return s.empty() ? 0 : px::text_width(s.c_str(), sc); }
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_sh(int x, int y, const std::string &s, uint16_t c, int sc) {
  px::text(x + 1, y + 1, s.c_str(), C_SHADOW, sc);
  px::text(x, y, s.c_str(), c, sc);
}
inline void txt_r(int xr, int y, const std::string &s, uint16_t c, int sc) { txt(xr - tw(s, sc), y, s, c, sc); }
inline void txt_c(int cx, int y, const std::string &s, uint16_t c, int sc) { txt(cx - tw(s, sc) / 2, y, s, c, sc); }
inline std::string fit(const std::string &s, int chars) {  // whole words first, then a hard cut
  if ((int) s.size() <= chars) return s;
  size_t cut = s.rfind(' ', chars);
  if (cut != std::string::npos && cut >= 3) return s.substr(0, cut);
  return s.substr(0, chars);
}
inline std::string clip(const std::string &s, int chars) { return (int) s.size() <= chars ? s : s.substr(0, chars); }

inline void circle(int cx, int cy, int r, uint16_t c, int dash = 0) {
  int x = r, y = 0, err = 1 - r, n = 0;
  while (x >= y) {
    if (!dash || (n / dash) % 2 == 0) {
      px::put(cx + x, cy + y, c); px::put(cx + y, cy + x, c); px::put(cx - y, cy + x, c); px::put(cx - x, cy + y, c);
      px::put(cx - x, cy - y, c); px::put(cx - y, cy - x, c); px::put(cx + y, cy - x, c); px::put(cx + x, cy - y, c);
    }
    y++, n++;
    if (err < 0) err += 2 * y + 1;
    else x--, err += 2 * (y - x) + 1;
  }
}
inline void thick(int x0, int y0, int x1, int y1, uint16_t c) {
  px::line(x0, y0, x1, y1, c);
  if (abs(x1 - x0) > abs(y1 - y0)) px::line(x0, y0 + 1, x1, y1 + 1, c);
  else px::line(x0 + 1, y0, x1 + 1, y1, c);
}
inline void tri_up(int x, int y, bool up, uint16_t c) {  // 9 wide, 6 tall arrow head
  for (int j = 0; j < 5; j++) {
    int w = up ? j : 4 - j;
    px::hline(x + 4 - w, y + j, 2 * w + 1, c);
  }
}

inline std::string dist_text(double km) {
  char b[24];
  if (km < 1e6) snprintf(b, sizeof b, "%d,%03d KM", (int) (km / 1000), (int) fmod(km, 1000.0));
  else if (km < 1e9) snprintf(b, sizeof b, km < 9.95e7 ? "%.1f M KM" : "%.0f M KM", km / 1e6);
  else snprintf(b, sizeof b, "%.1f B KM", km / 1e9);
  return b;
}
inline std::string light_text(float s) {
  char b[24];
  if (s < 60) snprintf(b, sizeof b, "%.1f S", s);
  else if (s < 3600) snprintf(b, sizeof b, "%dM %02dS", (int) s / 60, (int) s % 60);
  else snprintf(b, sizeof b, "%dH %02dM", (int) (s / 3600), ((int) s % 3600) / 60);
  return b;
}
inline std::string rate_text(double bps, bool units) {
  char b[24];
  if (bps <= 0) return units ? "CARRIER ONLY" : "-";
  if (bps < 1000) snprintf(b, sizeof b, units ? "%.0f BPS" : "%.0f", bps);
  else if (bps < 1e6) snprintf(b, sizeof b, units ? "%.3g KBPS" : "%.3gK", bps / 1e3);
  else snprintf(b, sizeof b, units ? "%.3g MBPS" : "%.3gM", bps / 1e6);
  return b;
}
inline std::string span_text(double s) {
  char b[24];
  long v = (long) std::max(0.0, s);
  if (v < 3600) snprintf(b, sizeof b, "%ld MIN", v / 60);
  else snprintf(b, sizeof b, "%ld H %02ld MIN", v / 3600, (v % 3600) / 60);
  return b;
}

// ---- spacecraft sprites ---------------------------------------------------------------------------------
struct Sprite {
  int w, h;
  const char *const *rows;
};
static const char *const S_PROBE[] = {"..........W..........", ".........WWW.........", "BBBBBB..YYYYY..BBBBBB",
                                      "BCBCBBDDYYYYYDDBBCBCB", "BBBBBB..YYYYY..BBBBBB", "BCBCBB..YYYYY..BBCBCB",
                                      "..........D.........."};
static const char *const S_VOYAGER[] = {"......WWWWWWWWW......", "....WWGGGGGGGGGWW....", "...WGGGGGGWGGGGGGW...",
                                        "....WWGGGGGGGGGWW....", "......WWWWWWWWW......", "........DYYYD........",
                                        "DDDDDDDDDYYYDDDDDDDDD", "........DYYYD.....G..", ".........DDD......G..",
                                        "..................GG."};
static const char *const S_WEBB[] = {".......YYYYYYY.......", "......YYYYYYYYY......", ".....YYYYKYKYYYY.....",
                                     "......YYYYYYYYY......", ".......YYYYYYY.......", "..........D..........",
                                     ".WWWWWWWWWWWWWWWWWWW.", "..RRRRRRRRRRRRRRRRR..", "...WWWWWWWWWWWWWWW...",
                                     "....RRRRRRRRRRRRR...."};
static const char *const S_ORBITER[] = {".......WWWWWWW.......", "......WGGGGGGGW......", ".......WWGGGWW.......",
                                        ".........WDW.........", "BBBBBB..YYYYY..BBBBBB", "BCBBCBDDYYYYYDDBCBBCB",
                                        "BBBBBB..YYYYY..BBBBBB", "........YYYYY........"};
static const char *const S_ROVER[] = {"..............WW.....", "..............WC.....", "..............D......",
                                      "...WWWWWWWWWWWDW.....", "..WWGGGGGGGGGGGWW....", "..WWWWWWWWWWWWWWW....",
                                      "...D.....D.....D.....", "..DDD...DDD...DDD....", "..DGD...DGD...DGD....",
                                      "..DDD...DDD...DDD...."};
static const char *const S_JUNO[] = {"BB...................", ".BBB.................", "..BCBB...............",
                                     "....BBBB.WWW.........", "......BBWGGGWBBBBBBBB", "........WGYGWBCBBCBBC",
                                     "......BBWGGGWBBBBBBBB", "....BBBB.WWW.........", "..BCBB...............",
                                     ".BBB.................", "BB..................."};
static const char *const S_HORIZONS[] = {"......WWWWWWWWW......", ".....WGGGGGGGGGW.....", "......WWGGGGGWW......",
                                         "........WWWWW........", ".......YYYYYYY.......", "......YYYYYYYYYDDGGGG",
                                         ".....YYYYYYYYYYY....."};
static const char *const S_CLIPPER[] = {".........WWW.........", "BBBBBBB.WGGGW.BBBBBBB", "BCBCBCB.WGGGW.BCBCBCB",
                                        "BBBBBBBDDYYYDDBBBBBBB", "BCBCBCB..YYY..BCBCBCB", "BBBBBBB..YYY..BBBBBBB"};
static const char *const S_PARKER[] = {"WWWW.................", "WWWW......B..........", "WWWWGGGG.BB..........",
                                       "WWWWGGGGGGGGDD.......", "WWWWGGGGGGGGGGDDD....", "WWWWGGGGGGGGDD.......",
                                       "WWWWGGGG.BB..........", "WWWW......B..........", "WWWW................."};
static const char *const S_LUNAR[] = {".............WWW.....", "............WGGGW....", ".............WDW.....",
                                      "BBBBBBBB..YYYYY......", "BCBCBCBBDDYYYYY......", "BBBBBBBB..YYYYY......",
                                      "..........YYYYY......"};
static const char *const S_SOLAR[] = {"..........D..........", "..........D..........", "BBBBB...YYYYY...BBBBB",
                                      "BCBCBDDDYYRYYDDDBCBCB", "BBBBB...YYYYY...BBBBB", "..........D..........",
                                      "..........D.........."};
static const char *const S_SCOPE[] = {"BBBB.................", "BCBB..WWWWWWWWWWWW...", "BBBBDDWGGGGGGGGGGDD..",
                                      "BCBB..WGGGGGGGGGGDD..", "BBBBDDWGGGGGGGGGGDD..", "BCBB..WWWWWWWWWWWW...",
                                      "BBBB................."};
static const char *const S_CREW[] = {"BB.................BB", ".BBB.............BBB.", "...BBB...W.....BBB...",
                                     ".....BB.WWW..BB......", ".......WWWWWGG.......", "......WWWWWWWGGG.....",
                                     ".......WWWWWGG.......", ".....BB.WWW..BB......", "...BBB...W.....BBB...",
                                     ".BBB.............BBB.", "BB.................BB"};
static const Sprite SPRITES[13] = {{21, 7, S_PROBE},   {21, 10, S_VOYAGER}, {21, 10, S_WEBB},  {21, 8, S_ORBITER},
                                   {21, 10, S_ROVER},  {21, 11, S_JUNO},    {21, 7, S_HORIZONS}, {21, 6, S_CLIPPER},
                                   {21, 9, S_PARKER},  {21, 7, S_LUNAR},    {21, 7, S_SOLAR},  {21, 7, S_SCOPE},
                                   {21, 11, S_CREW}};

inline void draw_sprite(int kind, int cx, int cy, int sc, bool dim) {
  const Sprite &s = SPRITES[kind < 0 || kind > 12 ? 0 : kind];
  static uint16_t pal[8], pal_dim[8];
  static bool ready = false;
  if (!ready) {
    const uint32_t raw[8] = {0xF4F6FA, 0xA9B4C2, 0x66748A, 0xE9B44C, 0x2F6FD0, 0x7FB4FF, 0xE8866A, 0x1A222E};
    for (int i = 0; i < 8; i++) pal[i] = px::hex(raw[i]), pal_dim[i] = px::mix(C_BG, px::hex(raw[i]), 0.42f);
    ready = true;
  }
  int x0 = cx - s.w * sc / 2, y0 = cy - s.h * sc / 2;
  for (int j = 0; j < s.h; j++)
    for (int i = 0; i < s.w; i++) {
      int k;
      switch (s.rows[j][i]) {
        case 'W': k = 0; break;
        case 'G': k = 1; break;
        case 'D': k = 2; break;
        case 'Y': k = 3; break;
        case 'B': k = 4; break;
        case 'C': k = 5; break;
        case 'R': k = 6; break;
        case 'K': k = 7; break;
        default: continue;
      }
      px::rect(x0 + i * sc, y0 + j * sc, sc, sc, dim ? pal_dim[k] : pal[k]);
    }
}

// ---- lookups ------------------------------------------------------------------------------------------
inline Craft *craft_by(const std::string &code) {
  for (auto &c : cur.craft)
    if (c.code == code) return &c;
  return nullptr;
}
inline const Dish *dish_by(const std::string &name) {
  for (auto &d : cur.dishes)
    if (d.name == name) return &d;
  return nullptr;
}
inline float pulse_speed(double bps) { return 30.0f + 16.0f * log10f(1.0f + (float) bps); }
inline float pulse_gap(double bps) { return std::max(12.0f, 46.0f - 5.0f * log10f(1.0f + (float) bps)); }

// Dashes travelling along a line: out from (x0,y0) when out is set, in towards it otherwise.
inline void pulses(float x0, float y0, float x1, float y1, uint16_t c, float speed, float gap, bool out, float side,
                   uint32_t ms) {
  float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
  if (len < 6) return;
  dx /= len, dy /= len;
  float ox = -dy * side, oy = dx * side;
  float phase = fmodf(ms / 1000.0f * speed, gap);
  for (float d = phase; d < len - 3; d += gap) {
    float a = out ? d : len - d - 4;
    if (a < 0) continue;
    int ax = lroundf(x0 + dx * a + ox), ay = lroundf(y0 + dy * a + oy);
    int bx = lroundf(x0 + dx * (a + 4) + ox), by = lroundf(y0 + dy * (a + 4) + oy);
    thick(ax, ay, bx, by, c);
  }
}

// ---- EARTH view ---------------------------------------------------------------------------------------
inline float radius(double km) {
  float r = R_IN + (log10f((float) std::max(km, 1e5)) - 5.3f) * ((R_OUT - R_IN) / 5.1f);
  return std::clamp(r, (float) R_IN - 8, (float) R_OUT);
}
inline void place(float ang, float r, float &x, float &y) {
  float p = (180.0f + ang) * DEG;
  x = CX + r * cosf(p), y = CY - r * sinf(p);
}
inline void site_pos(int s, float sub, float &x, float &y) { place(SITE_LON[s] - sub, RE * SITE_RHO[s], x, y); }
inline bool site_day(int s, float sub) {
  float lat = SITE_LAT[s] * DEG, d = cur.sun_dec * DEG;
  return sinf(lat) * sinf(d) + cosf(lat) * cosf(d) * cosf((SITE_LON[s] - sub) * DEG) > -0.02f;
}
inline uint16_t body_colour(const std::string &n) {
  return n == "SUN" ? C_SUN : n == "MOON" ? C_MOON : n == "MARS" ? C_MARS : n == "JUPITER" ? C_JUP : C_SAT;
}

// Writes a name in the first free spot around an object at (ox, oy) and claims that spot.
struct Box;
inline bool label_near(int ox, int oy, int half, const std::string &n, uint16_t col, std::vector<Box> &boxes);
struct Box {
  int x, y, w, h;
  bool hits(const Box &o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
};
inline std::vector<Box> body_boxes;

inline void build_earth_bg() {
  px::fill(C_BG);
  body_boxes.clear();
  uint32_t seed = 0x1234567;
  for (int i = 0; i < 150; i++) {  // fixed star field
    seed = seed * 1664525u + 1013904223u;
    int x = (seed >> 8) % 480, y = TOP_H + (seed >> 18) % (AREA_B - TOP_H);
    px::put(x, y, (seed & 7) == 0 ? px::hex(0x6A7C96) : px::hex(0x2A3648));
  }
  static const double RINGS[3] = {1e6, 1e8, 1e10};
  static const char *const RING_NAME[3] = {"1 MILLION KM", "100 MILLION KM", "10 BILLION KM"};
  for (int i = 0; i < 3; i++) {
    int r = lroundf(radius(RINGS[i]));
    circle(CX, CY, r, C_RING, 3);
    int w = tw(RING_NAME[i], 1);
    px::rect(CX - w / 2 - 4, CY + r - 4, w + 8, 9, C_BG);
    txt_c(CX, CY + r - 3, RING_NAME[i], C_FAINT, 1);
  }
  for (auto &b : cur.bodies) {
    float x, y;
    place(b.ang, radius(b.km), x, y);
    uint16_t c = body_colour(b.name);
    int r = b.name == "SUN" ? 7 : b.name == "JUPITER" ? 5 : 4;
    if (b.name == "SUN")
      for (int k = 0; k < 8; k++)
        px::line(x + 10 * cosf(k * 45 * DEG), y + 10 * sinf(k * 45 * DEG), x + 13 * cosf(k * 45 * DEG),
                 y + 13 * sinf(k * 45 * DEG), c);
    px::disc(x, y, r, c);
    if (b.name == "SATURN") px::line(x - 8, y + 2, x + 8, y - 2, c);
    if (b.name == "JUPITER") px::hline(x - 4, y - 1, 9, px::hex(0xA8805C)), px::hline(x - 4, y + 2, 9, px::hex(0xA8805C));
    body_boxes.push_back({(int) x - r - 2, (int) y - r - 2, 2 * r + 4, 2 * r + 4});
  }
  // the Earth: land rotated to the hour, lit from the left
  float sub = sub_now(), th = (sub - 180.0f) * DEG, c = cosf(th), s = sinf(th);
  float sd = sinf(cur.sun_dec * DEG), cd = cosf(cur.sun_dec * DEG);
  const float k75 = 0.9659258f;
  for (int dy = -RE - 2; dy <= RE + 2; dy++)
    for (int dx = -RE - 2; dx <= RE + 2; dx++) {
      float r = sqrtf(dx * dx + dy * dy);
      if (r > RE + 2) continue;
      uint16_t *out = bg + (CY + dy) * px::W + CX + dx;
      if (r > RE) {
        if (r <= RE + 1.6f) *out = dx < 0 ? px::hex(0x3E6FA8) : px::hex(0x16263C);  // limb
        continue;
      }
      float rho = r / RE, h = rho * k75;                       // h = sin(colatitude / 2)
      float sin_lat = 1 - 2 * h * h, cos_lat = 2 * h * sqrtf(std::max(0.0f, 1 - h * h));
      float cos_h = r > 0.5f ? -dx / r : 0;
      float z = sin_lat * sd + cos_lat * cd * cos_h;          // cosine of the Sun's zenith angle
      float t = (z + 0.12f) / 0.24f;
      int lvl = t <= 0 ? 0 : t >= 1 ? 7 : (int) (t * 7.99f);
      float tu = c * dx + s * dy, tv = s * dx - c * dy;
      int U = (int) floorf(80 + tu * 80.0f / RE), V = (int) floorf(80 - tv * 80.0f / RE);
      bool land = U >= 0 && V >= 0 && U < 160 && V < 160 && ((EARTH_LAND[(V * 160 + U) >> 3] >> (7 - (U & 7))) & 1);
      *out = land ? LANDC[lvl] : SEA[lvl];
    }
  px::disc(CX, CY, 1, px::hex(0x9FB6CF));  // the pole
  bg_sub = sub;
}

inline bool label_near(int ox, int oy, int half, const std::string &n, uint16_t col, std::vector<Box> &boxes) {
  int w = tw(n, 1), g = half + 3;
  int out = ox < CX ? ox - g - w : ox + g, in = ox < CX ? ox + g : ox - g - w, mid = ox - w / 2;
  const int cand[10][2] = {{out, oy - 3}, {mid, oy - 17}, {mid, oy + 10}, {out, oy - 13}, {out, oy + 7},
                           {in, oy - 3},  {mid, oy - 27}, {mid, oy + 20}, {out, oy - 23}, {out, oy + 17}};
  for (auto &p : cand) {
    Box b{p[0] - 2, p[1] - 1, w + 4, 9};
    if (b.x < 0 || b.x + b.w > 480 || b.y < TOP_H || b.y + b.h > AREA_B) continue;
    bool clash = false;
    for (auto &o : boxes) clash |= b.hits(o);
    if (clash) continue;
    txt_sh(p[0], p[1], n, col, 1);
    boxes.push_back(b);
    return true;
  }
  return false;
}

inline void layout_craft() {  // screen places; spacecraft that share a spot fan out sideways
  for (size_t i = 0; i < cur.craft.size(); i++) {
    Craft &c = cur.craft[i];
    float r = radius(c.km), x, y;
    place(c.ang, r, x, y);
    for (int k = 0; k < 9; k++) {
      float a = c.ang + ((k + 1) / 2) * (k % 2 ? 1 : -1) * (26.0f / r) / DEG;
      place(a, r, x, y);
      bool clash = false;
      for (size_t j = 0; j < i && !clash; j++)
        clash = abs(cur.craft[j].sx - (int) x) < 24 && abs(cur.craft[j].sy - (int) y) < 14;
      for (auto &b : cur.bodies) {  // and stand beside their planet, not on it
        float bx, by;
        place(b.ang, radius(b.km), bx, by);
        clash |= fabsf(bx - x) < 18 && fabsf(by - y) < 13;
      }
      if (!clash) break;
    }
    c.sx = lroundf(x), c.sy = lroundf(y);
  }
}

inline void draw_site(int s, float sub, bool active) {
  float x, y;
  site_pos(s, sub, x, y);
  int ix = lroundf(x), iy = lroundf(y);
  uint16_t c = active ? C_TXT : C_FAINT;
  if (active) circle(ix, iy, 6, C_FOCUS);
  px::disc(ix, iy, 3, C_SHADOW);
  px::disc(ix, iy, 2, c);
  const char *n = SITE_NAME[s];
  int lx = std::clamp(ix - tw(n, 1) / 2, CX - RE, CX + RE - tw(n, 1));
  txt_sh(lx, iy + (y > CY ? -14 : 8), n, active ? C_TXT : C_DIM, 1);
}

inline void draw_earth(uint32_t ms) {
  float sub = sub_now();
  bool site_on[3] = {false, false, false};
  const Craft *fc = !rows.empty() ? &cur.craft[rows[focus % rows.size()]] : nullptr;
  for (auto &l : cur.links) {
    const Dish *d = dish_by(l.dish);
    const Craft *c = craft_by(l.code);
    if (!d || !c) continue;
    site_on[d->site] = true;
    float x, y;
    site_pos(d->site, sub, x, y);
    px::line(x, y, c->sx, c->sy, c == fc ? px::hex(0x4A6E9C) : C_LINK);
    if (l.up) pulses(x, y, c->sx, c->sy, C_UP, 62, 30, true, l.down ? 2.0f : 0, ms);
    if (l.down) pulses(x, y, c->sx, c->sy, C_DOWN, pulse_speed(l.bps), pulse_gap(l.bps), false, l.up ? -2.0f : 0, ms);
  }
  for (int s = 0; s < 3; s++) draw_site(s, sub, site_on[s]);
  std::vector<Box> boxes = body_boxes;
  boxes.push_back({CX - RE, CY - RE, 2 * RE, 2 * RE});
  for (auto &c : cur.craft) {
    if (&c == fc) continue;
    for (int j = -7; j <= 7; j++)  // clear the ring and stars behind the sprite
      for (int i = -12; i <= 12; i++) px::put(c.sx + i, c.sy + j, px::half(px::get(c.sx + i, c.sy + j)));
    draw_sprite(c.sprite, c.sx, c.sy, 1, !(c.up || c.down));
    boxes.push_back({c.sx - 12, c.sy - 7, 24, 14});
  }
  if (fc) {  // the spacecraft in focus: twice the size, ringed and named
    for (int j = -13; j <= 13; j++)
      for (int i = -23; i <= 23; i++) px::put(fc->sx + i, fc->sy + j, px::quarter(px::get(fc->sx + i, fc->sy + j)));
    draw_sprite(fc->sprite, fc->sx, fc->sy, 2, false);
    circle(fc->sx, fc->sy, 27, C_FOCUS, 2);
    boxes.push_back({fc->sx - 24, fc->sy - 14, 48, 28});
    std::string n = fit(fc->name, 14);
    int w = tw(n, 2), lx = std::clamp(fc->sx - w / 2, 4, 476 - w);
    int ly = fc->sy > CY ? fc->sy + 31 : fc->sy - 45;
    ly = std::clamp(ly, TOP_H + 4, AREA_B - 18);
    for (int j = ly - 3; j < ly + 17; j++)
      for (int i = lx - 4; i < lx + w + 4; i++) px::put(i, j, px::quarter(px::get(i, j)));
    txt(lx, ly, n, C_FOCUS, 2);
    boxes.push_back({lx - 4, ly - 3, w + 8, 20});
  }
  for (auto &b : cur.bodies) {
    float x, y;
    place(b.ang, radius(b.km), x, y);
    label_near(x, y, b.name == "SUN" ? 14 : 7, b.name, px::mix(C_BG, body_colour(b.name), 0.8f), boxes);
  }
  for (auto &c : cur.craft)
    if (&c != fc) label_near(c.sx, c.sy, 12, fit(c.name, 12), (c.up || c.down) ? C_DIM : C_FAINT, boxes);
}

// ---- SCALE view ---------------------------------------------------------------------------------------
static const int LANE_Y = 66, LANE_H = 30, LANES = 9;
inline int scale_x(double km) { return 36 + (int) lroundf((log10f((float) std::max(km, 1e5)) - 5.0f) * 77.0f); }

inline void build_scale_bg() {
  px::fill(C_BG);
  struct Mark { const char *name; double km; uint16_t c; };
  std::vector<Mark> marks = {{"MOON", 384400, C_MOON}, {"WEBB / L2", 1.5e6, C_DIM}, {"NEPTUNE", 4.5e9, px::hex(0x6F9BFF)},
                             {"HELIOPAUSE", 1.8e10, C_DIM}};
  for (auto &b : cur.bodies)
    if (b.name != "MOON") marks.push_back({b.name.c_str(), b.km, body_colour(b.name)});
  std::sort(marks.begin(), marks.end(), [](const Mark &a, const Mark &b) { return a.km < b.km; });
  for (size_t i = 0; i < marks.size(); i++) {
    int x = scale_x(marks[i].km), w = tw(marks[i].name, 1), row = i % 3;
    for (int y = TOP_H + 8 + row * 10 + 10; y < 340; y += 4) px::put(x, y, C_RING);
    txt(std::clamp(x - w / 2, 2, 478 - w), TOP_H + 6 + row * 10, marks[i].name, px::mix(C_BG, marks[i].c, 0.8f), 1);
  }
  // one-way light time
  px::hline(24, 342, 444, C_RULE);
  static const double LT[4] = {299792.458, 299792.458 * 60, 299792.458 * 3600, 299792.458 * 86400};
  static const char *const LT_NAME[4] = {"1 S", "1 MIN", "1 H", "1 DAY"};
  for (int i = 0; i < 4; i++) {
    int x = scale_x(LT[i]), w = tw(LT_NAME[i], 2);
    px::vline(x, 338, 9, C_DIM);
    txt(std::clamp(x - w / 2, 2, 476 - w), 350, LT_NAME[i], C_DIM, 2);
  }
  txt(24, 368, "LIGHT TIME, ONE WAY", C_FAINT, 1);
  // the Earth at the left end
  px::disc(13, LANE_Y + LANES * LANE_H / 2, 9, SEA[6]);
  px::disc(11, LANE_Y + LANES * LANE_H / 2 - 2, 3, LANDC[7]);
  px::vline(24, LANE_Y, LANES * LANE_H, C_RULE);
}

inline std::vector<int> scale_page() {  // craft indexes on the page shown now
  std::vector<int> all;
  for (size_t i = 0; i < cur.craft.size(); i++) all.push_back(i);
  int pages = std::max(1, ((int) all.size() + LANES - 1) / LANES);
  int page = (esphome::millis() / 9000) % pages;
  std::vector<int> out(all.begin() + page * LANES, all.begin() + std::min((int) all.size(), (page + 1) * LANES));
  return out;
}

inline void draw_scale(uint32_t ms) {
  const Craft *fc = !rows.empty() ? &cur.craft[rows[focus % rows.size()]] : nullptr;
  std::vector<int> page = scale_page();
  for (size_t i = 0; i < page.size(); i++) {
    const Craft &c = cur.craft[page[i]];
    int top = LANE_Y + i * LANE_H, ly = top + 20, x = scale_x(c.km);
    bool on = c.up || c.down;
    px::hline(24, ly, x - 24, &c == fc ? px::hex(0x4A6E9C) : C_LINK);
    if (c.up) pulses(24, ly, x, ly, C_UP, 62, 30, true, c.down ? 2.0f : 0, ms);
    if (c.down) pulses(24, ly, x, ly, C_DOWN, pulse_speed(c.bps), pulse_gap(c.bps), false, c.up ? -2.0f : 0, ms);
    px::rect(x - 12, ly - 8, 25, 15, C_BG);
    draw_sprite(c.sprite, x, ly - 1, 1, !on);
    uint16_t col = &c == fc ? C_FOCUS : on ? C_TXT : C_FAINT;
    bool right = x <= 240;
    int room = right ? 476 - (x + 18) : x - 18 - 28;
    std::string s = fit(c.name, 14) + "  " + dist_text(c.km);
    if (tw(s, 2) > room) s = fit(c.name, std::max(3, room / 12));
    if (right) txt(x + 18, top + 2, s, col, 2);
    else {
      int w = tw(s, 2);
      px::rect(x - 20 - w, top + 1, w + 4, 16, C_BG);
      txt(x - 18 - w, top + 2, s, col, 2);
    }
  }
  if (cur.craft.empty()) txt_c(240, 190, have ? "NO SPACECRAFT IN VIEW" : "WAITING FOR THE COMPANION", C_DIM, 2);
}

// ---- DISHES view --------------------------------------------------------------------------------------
static const int BAND_H = 116;

inline void build_dishes_bg() {
  px::fill(C_BG);
  float sub = sub_now();
  for (int s = 0; s < 3; s++) {
    int y0 = TOP_H + 2 + s * BAND_H;
    bool day = site_day(s, sub);
    uint16_t top = day ? px::hex(0x12365C) : px::hex(0x060B16), low = day ? px::hex(0x2A5C8A) : px::hex(0x0E1A2C);
    for (int y = y0 + 22; y < y0 + 86; y++) px::hline(0, y, 480, px::mix(top, low, (y - y0 - 22) / 64.0f));
    if (!day) {
      uint32_t seed = 77 + s * 911;
      for (int i = 0; i < 26; i++) {
        seed = seed * 1664525u + 1013904223u;
        px::put((seed >> 8) % 480, y0 + 24 + (seed >> 20) % 44, px::hex(0x51627A));
      }
    }
    px::rect(0, y0 + 86, 480, 3, day ? px::hex(0x6B5A3C) : px::hex(0x241F18));  // ground
    px::hline(0, y0 + BAND_H - 1, 480, C_RULE);
  }
}

// A dish side on: pivot at (x, y), opening tilted to the elevation, facing right or left.
inline void draw_dish(int x, int y, int half, float el, bool right, uint16_t c, uint16_t frame, float &fx, float &fy) {
  float a = el * DEG, dx = cosf(a) * (right ? 1 : -1), dy = -sinf(a);
  float nx = -dy, ny = dx;  // along the rim
  int base = y + (half > 18 ? 24 : 22);
  for (int k = -1; k <= 1; k++) px::line(x + k, y, x - 7 + k, base, frame), px::line(x + k, y, x + 7 + k, base, frame);
  px::hline(x - 10, base - 1, 21, frame);
  float depth = half * 0.42f;
  int px0 = 0, py0 = 0;
  for (int t = -half; t <= half; t++) {
    float bend = depth * t * t / (float) (half * half);
    int xx = lroundf(x + dx * bend + nx * t), yy = lroundf(y + dy * bend + ny * t);
    if (t > -half) {
      thick(px0, py0, xx, yy, c);
      px::line(px0 - (int) lroundf(dx), py0 - (int) lroundf(dy), xx - (int) lroundf(dx), yy - (int) lroundf(dy), c);
    }
    px0 = xx, py0 = yy;
  }
  fx = x + dx * (depth + half * 0.55f), fy = y + dy * (depth + half * 0.55f);
  px::line(lroundf(x + dx * depth + nx * half), lroundf(y + dy * depth + ny * half), fx, fy, frame);
  px::line(lroundf(x + dx * depth - nx * half), lroundf(y + dy * depth - ny * half), fx, fy, frame);
  px::disc(lroundf(fx), lroundf(fy), 2, c);
  px::disc(x, y, 3, frame);
}

inline std::string site_clock(int s) {
  double e = now_epoch();
  if (e <= 0) return "";
  long m = (long) floor(e / 60.0) + cur.tz[s];
  int mm = (int) (((m % 1440) + 1440) % 1440);
  char b[12];
  snprintf(b, sizeof b, "%d:%02d", mm / 60, mm % 60);
  return b;
}

inline void draw_dishes(uint32_t ms) {
  float sub = sub_now();
  for (int s = 0; s < 3; s++) {
    int y0 = TOP_H + 2 + s * BAND_H;
    bool day = site_day(s, sub);
    txt(8, y0 + 4, SITE_NAME[s], C_TXT, 2);
    int x = 8 + tw(SITE_NAME[s], 2) + 14;
    std::string t = site_clock(s);
    if (!t.empty()) t += day ? "  DAY" : "  NIGHT";
    else t = day ? "DAY" : "NIGHT";
    txt(x, y0 + 4, t, day ? C_SUN : C_DIM, 2);
    if (cur.wind[s] >= 0) txt_r(472, y0 + 4, "WIND " + std::to_string(cur.wind[s]) + " KM/H", C_FAINT, 2);
    int n = 0;
    for (auto &d : cur.dishes) n += d.site == s;
    if (!n) {
      txt(8, y0 + 50, have ? "NO DISH DATA" : "WAITING FOR THE COMPANION", C_FAINT, 2);
      continue;
    }
    int w = 480 / std::max(n, 4), i = 0, x0 = (480 - w * n) / 2;
    for (auto &d : cur.dishes) {
      if (d.site != s) continue;
      int cx = x0 + i * w + w / 2, py = y0 + 62;
      d.x = x0 + i * w, d.y = y0, d.w = w, i++;
      bool right = d.az < 180;
      uint16_t c = d.state == 2 ? C_TXT : d.state == 1 ? px::hex(0xA9B4C2) : px::hex(0x5C6A7E);
      uint16_t frame = d.state ? px::hex(0x7C8898) : px::hex(0x414C5C);
      float fx, fy;
      draw_dish(cx, py, d.size == 70 ? 23 : 16, d.el, right, c, frame, fx, fy);
      if (d.state == 2) {
        float a = d.el * DEG, len = 34, ex = fx + cosf(a) * (right ? 1 : -1) * len, ey = fy - sinf(a) * len;
        ey = std::max(ey, (float) y0 + 24);
        for (auto &l : cur.links) {
          if (l.dish != d.name) continue;
          if (l.up) pulses(fx, fy, ex, ey, C_UP, 40, 14, true, l.down ? 2.0f : 0, ms);
          if (l.down) pulses(fx, fy, ex, ey, C_DOWN, pulse_speed(l.bps) * 0.6f, std::min(16.0f, pulse_gap(l.bps)), false,
                             l.up ? -2.0f : 0, ms);
          break;
        }
      }
      txt_r(cx - 14, y0 + 76, d.name.size() > 4 ? d.name.substr(4) : d.name, d.state ? C_DIM : C_FAINT, 1);
      if (d.state) txt_c(cx, y0 + 93, clip(d.target, w / 12), d.state == 2 ? C_FOCUS : C_DIM, 2);
      else txt_c(cx, y0 + 93, d.activity == "UPGRADE" || d.activity == "MAINTENANCE" ? "OFF" : "IDLE", C_FAINT, 2);
    }
  }
}

// ---- strip, top line, card ----------------------------------------------------------------------------
inline void draw_top() {
  px::rect(0, 0, 480, TOP_H, C_BG);
  px::hline(0, TOP_H - 1, 480, C_RULE);
  uint32_t ms = esphome::millis();
  std::string src = !have ? "WAITING" : ms - rx_ms > 120000 ? "NO DATA" : "LIVE";
  uint16_t sc = src == "LIVE" ? C_LIVE : src == "WAITING" ? C_DIM : C_BAD;
  txt(8, 8, src, sc, 2);
  if (have) {
    int n = 0;
    for (auto &c : cur.craft) n += c.up || c.down;
    txt(8 + tw(src, 2) + 14, 8, std::to_string(n) + " IN CONTACT", C_DIM, 2);
  }
  if (clock_ok) {
    char b[16];
    snprintf(b, sizeof b, "%d:%02d", clock_h % 12 == 0 ? 12 : clock_h % 12, clock_m);
    txt(300 - tw(b, 2) / 2, 8, b, C_FAINT, 2);
  }
  static const char *const VIEW_NAME[3] = {"EARTH", "SCALE", "DISHES"};
  txt_r(472, 8, VIEW_NAME[view], C_TXT, 2);
}

inline void draw_strip() {
  px::rect(0, AREA_B, 480, 480 - AREA_B, C_PANEL);
  px::hline(0, AREA_B, 480, C_RULE);
  txt(28, HEAD_Y, "SPACECRAFT", C_FAINT, 1);
  txt_r(300, HEAD_Y, "DISTANCE", C_FAINT, 1);
  txt_r(398, HEAD_Y, "LIGHT BOTH WAYS", C_FAINT, 1);
  txt_r(474, HEAD_Y, "BITS/S DOWN", C_FAINT, 1);
  if (rows.empty()) {
    txt(30, ROW_Y + 8, have ? "NO DISH IS POINTED AT A SPACECRAFT" : "WAITING FOR THE COMPANION", C_DIM, 2);
    return;
  }
  int f = focus % rows.size(), first = f / ROWS * ROWS;
  for (int i = 0; i < ROWS && first + i < (int) rows.size(); i++) {
    const Craft &c = cur.craft[rows[first + i]];
    int y = ROW_Y + i * ROW_H;
    bool on = c.up || c.down;
    if (first + i == f) px::rect(0, y, 480, ROW_H - 1, C_ROW), px::rect(0, y, 3, ROW_H - 1, C_FOCUS);
    tri_up(8, y + 5, true, c.up ? C_UP : C_RULE);
    tri_up(8, y + 16, false, c.down ? C_DOWN : C_RULE);
    uint16_t col = on ? C_TXT : C_FAINT;
    std::string dist = dist_text(c.km);
    txt(28, y + 7, fit(c.name, (300 - tw(dist, 2) - 6 - 28) / 12), first + i == f ? C_FOCUS : col, 2);
    txt_r(300, y + 7, dist, col, 2);
    txt_r(398, y + 7, light_text(c.rtlt), on ? C_DIM : C_FAINT, 2);
    txt_r(474, y + 7, on ? (c.down ? rate_text(c.bps, false) : "UP") : "QUIET", c.down ? C_DOWN : on ? C_UP : C_FAINT, 2);
  }
  int pages = (rows.size() + ROWS - 1) / ROWS;
  for (int p = 0; p < pages && pages > 1; p++) px::rect(22, ROW_Y + 4 + p * 7, 3, 4, p == f / ROWS ? C_DIM : C_RULE);
}

inline void card_line(int y, const char *key, const std::string &value, uint16_t c) {
  txt(14, y, key, C_FAINT, 2);
  txt(122, y, clip(value, 29), c, 2);
}

inline void draw_card() {
  int y = CARD_Y;
  px::rect(0, y, 480, 480 - y, C_PANEL);
  const Craft *c = sel.empty() ? nullptr : craft_by(sel);
  const Dish *d = sel_dish >= 0 && sel_dish < (int) cur.dishes.size() ? &cur.dishes[sel_dish] : nullptr;
  char b[64];
  if (c) {
    bool on = c->up || c->down;
    px::rect(0, y, 480, 4, on ? C_FOCUS : C_FAINT);
    draw_sprite(c->sprite, 46, y + 34, 3, false);
    txt(90, y + 14, clip(c->name, 19), C_TXT, c->name.size() > 15 ? 2 : 3);
    std::string sub = c->launched ? "LAUNCHED " + std::to_string(c->launched) : std::string("SPACECRAFT ") + c->code;
    txt(90, y + 42, sub, C_DIM, 2);
    if (c->about.size() > 1) txt(14, y + 68, clip(c->about, 38), C_DIM, 2);
    snprintf(b, sizeof b, "%s  %.4g AU", dist_text(c->km).c_str(), c->km / 149597870.7);
    card_line(y + 94, "DISTANCE", b, C_TXT);
    card_line(y + 116, "LIGHT", light_text(c->rtlt / 2) + " OUT, " + light_text(c->rtlt) + " BACK", C_TXT);
    const Link *first = nullptr;
    int n = 0;
    for (auto &l : cur.links)
      if (l.code == c->code) {
        if (!first) first = &l;
        n++;
      }
    if (first) {
      const Dish *fd = dish_by(first->dish);
      std::string where = first->dish;
      if (fd) {
        snprintf(b, sizeof b, " %s %d M  EL %d*", SITE_NAME[fd->site], fd->size, (int) fd->el);
        where += b;
      }
      card_line(y + 138, "DISH", where, C_TXT);
      const Link *u = nullptr, *dn = nullptr;
      for (auto &l : cur.links)
        if (l.code == c->code) {
          if (l.up && !u) u = &l;
          if (l.down && (!dn || l.bps > dn->bps)) dn = &l;
        }
      if (u) snprintf(b, sizeof b, "%s BAND  %.3g KW SENT", u->up_band.c_str(), u->kw);
      card_line(y + 160, "UPLINK", u ? b : "NONE", u ? C_UP : C_FAINT);
      if (dn) snprintf(b, sizeof b, "%s BAND  %s", dn->down_band.c_str(), rate_text(dn->bps, true).c_str());
      card_line(y + 182, "DOWNLINK", dn ? b : "NONE", dn ? C_DOWN : C_FAINT);
      if (dn && dn->dbm > -900) {
        snprintf(b, sizeof b, "%d DBM RECEIVED", (int) dn->dbm);
        card_line(y + 204, "SIGNAL", b, C_DIM);
      }
      double e = now_epoch();
      std::string contact = c->start && e > c->start + 60 ? span_text(e - c->start) : "JUST NOW";
      if (n > 1) contact += "  " + std::to_string(n) + " DISHES";
      card_line(y + 226, "CONTACT", contact, C_DIM);
    } else {
      double e = now_epoch();
      card_line(y + 138, "DISH", c->tracked ? "POINTED, NO SIGNAL" : "NONE", C_DIM);
      if (!c->tracked && e > c->last) card_line(y + 160, "LAST SEEN", span_text(e - c->last) + " AGO", C_DIM);
    }
  } else if (d) {
    px::rect(0, y, 480, 4, d->state == 2 ? C_FOCUS : C_FAINT);
    float fx, fy;
    draw_dish(46, y + 44, d->size == 70 ? 23 : 16, d->el, d->az < 180, C_TXT, px::hex(0x7C8898), fx, fy);
    txt(90, y + 14, d->name, C_TXT, 3);
    snprintf(b, sizeof b, "%s  %d M DISH", SITE_NAME[d->site], d->size);
    txt(90, y + 42, b, C_DIM, 2);
    card_line(y + 94, "ACTIVITY", d->state ? d->activity : d->activity + " (IDLE)", d->state ? C_TXT : C_DIM);
    snprintf(b, sizeof b, "EL %d*  AZ %d*", (int) d->el, (int) d->az);
    card_line(y + 116, "POINTING", d->el > 89 ? "STOWED, STRAIGHT UP" : b, C_TXT);
    card_line(y + 138, "TARGET", d->target == "-" ? "NONE" : d->target, C_TXT);
    if (cur.wind[d->site] >= 0) card_line(y + 160, "WIND", std::to_string(cur.wind[d->site]) + " KM/H", C_DIM);
    card_line(y + 182, "TIME", site_clock(d->site), C_DIM);
  }
}

// ---- data in ------------------------------------------------------------------------------------------
inline void commit() {
  for (auto &c : inc.craft) {
    c.up = c.down = false, c.bps = 0;
    for (auto &l : inc.links)
      if (l.code == c.code) c.up |= l.up, c.down |= l.down, c.bps = std::max(c.bps, l.bps);
  }
  std::string focus_code = !rows.empty() ? cur.craft[rows[focus % rows.size()]].code : "";
  bool moved = cur.bodies.size() != inc.bodies.size() || cur.dishes.size() != inc.dishes.size();
  for (size_t i = 0; !moved && i < inc.bodies.size(); i++) moved = fabsf(inc.bodies[i].ang - cur.bodies[i].ang) > 0.3f;
  cur = inc;
  inc = Data();
  rows.clear();
  for (size_t i = 0; i < cur.craft.size(); i++)
    if (cur.craft[i].up || cur.craft[i].down) rows.push_back(i);
  for (size_t i = 0; i < cur.craft.size(); i++)
    if (cur.craft[i].tracked && !(cur.craft[i].up || cur.craft[i].down)) rows.push_back(i);
  focus = 0;
  for (size_t i = 0; i < rows.size(); i++)
    if (cur.craft[rows[i]].code == focus_code) focus = i;
  layout_craft();
  pc_epoch = cur.epoch, pc_ms = esphome::millis();
  if (!have || moved) bg_dirty = true;
  have = true;
  rx_ms = esphome::millis();
}

inline void update(const std::string &data) {
  size_t pos = 0;
  std::string f[14];
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 14);
    pos = end + 1;
    const std::string &k = f[0];
    if (k == "begin" && n >= 4) {
      inc = Data();
      inc.epoch = strtod(f[1].c_str(), nullptr);
      inc.sub_lon = strtof(f[2].c_str(), nullptr), inc.sun_dec = strtof(f[3].c_str(), nullptr);
    } else if (k == "body" && n >= 4 && inc.bodies.size() < 8) {
      inc.bodies.push_back({f[1], strtof(f[2].c_str(), nullptr), strtod(f[3].c_str(), nullptr)});
    } else if (k == "site" && n >= 4) {
      int s = atoi(f[1].c_str());
      if (s >= 0 && s < 3) inc.wind[s] = atoi(f[2].c_str()), inc.tz[s] = atoi(f[3].c_str());
    } else if (k == "dish" && n >= 9 && inc.dishes.size() < 20) {
      Dish d;
      d.site = std::clamp(atoi(f[1].c_str()), 0, 2), d.name = f[2], d.size = atoi(f[3].c_str());
      d.az = strtof(f[4].c_str(), nullptr), d.el = std::clamp(strtof(f[5].c_str(), nullptr), 0.0f, 90.0f);
      d.state = atoi(f[6].c_str()), d.activity = f[7], d.target = f[8];
      inc.dishes.push_back(d);
    } else if (k == "craft" && n >= 13 && inc.craft.size() < 28) {
      Craft c;
      c.code = f[1], c.name = f[2], c.sprite = atoi(f[3].c_str());
      c.ang = strtof(f[4].c_str(), nullptr), c.dec = strtof(f[5].c_str(), nullptr);
      c.km = strtod(f[6].c_str(), nullptr), c.rtlt = strtof(f[7].c_str(), nullptr);
      c.launched = atoi(f[8].c_str()), c.about = f[9];
      c.last = strtoul(f[10].c_str(), nullptr, 10), c.start = strtoul(f[11].c_str(), nullptr, 10);
      c.tracked = f[12] == "1";
      inc.craft.push_back(c);
    } else if (k == "link" && n >= 10 && inc.links.size() < 32) {
      Link l;
      l.dish = f[1], l.code = f[2], l.up = f[3] == "1", l.down = f[4] == "1";
      l.up_band = f[5], l.kw = strtof(f[6].c_str(), nullptr);
      l.down_band = f[7], l.bps = strtod(f[8].c_str(), nullptr), l.dbm = strtof(f[9].c_str(), nullptr);
      inc.links.push_back(l);
    } else if (k == "end" && inc.epoch > 0) {
      commit();
    }
  }
}

inline void set_time(bool valid, int h, int m, long ts) {
  clock_ok = valid, clock_h = h, clock_m = m;
  if (valid && (double) ts != sntp_epoch) sntp_epoch = (double) ts, sntp_ms = esphome::millis();
}

// ---- touch --------------------------------------------------------------------------------------------
inline void set_view(int v) {
  view = (View) ((v + 3) % 3);
  bg_dirty = true;
  sel.clear(), sel_dish = -1;
}
inline void open_craft(const std::string &code) {
  sel = code, sel_dish = -1, card_ms = esphome::millis();
  for (size_t i = 0; i < rows.size(); i++)
    if (cur.craft[rows[i]].code == code) focus = i, focus_ms = esphome::millis() + 60000;
}

inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  int x = px::event_x, y = px::event_y;
  if (e == px::SWIPE_LEFT) return set_view(view + 1);
  if (e == px::SWIPE_RIGHT) return set_view(view - 1);
  if (e != px::TAP) return;
  if (y < TOP_H && x > 340) return set_view(view + 1);
  if (!sel.empty() || sel_dish >= 0) {  // a card is open: any tap closes it
    sel.clear(), sel_dish = -1;
    return;
  }
  if (y >= ROW_Y) {
    if (rows.empty()) return;
    int i = focus % rows.size() / ROWS * ROWS + (y - ROW_Y) / ROW_H;
    if (i < (int) rows.size()) open_craft(cur.craft[rows[i]].code);
    return;
  }
  if (y >= AREA_B || y < TOP_H) return;
  if (view == EARTH) {
    const Craft *best = nullptr;
    float bd = 26;
    for (auto &c : cur.craft) {
      float d = hypotf(x - c.sx, y - c.sy);
      if (d < bd) bd = d, best = &c;
    }
    if (best) return open_craft(best->code);
    float sub = sub_now();
    for (int s = 0; s < 3; s++) {
      float sx, sy;
      site_pos(s, sub, sx, sy);
      if (hypotf(x - sx, y - sy) < 22) return set_view(DISHES);
    }
  } else if (view == SCALE) {
    std::vector<int> page = scale_page();
    int i = (y - LANE_Y) / LANE_H;
    if (y >= LANE_Y && i < (int) page.size()) open_craft(cur.craft[page[i]].code);
  } else {
    for (size_t i = 0; i < cur.dishes.size(); i++) {
      const Dish &d = cur.dishes[i];
      if (x >= d.x && x < d.x + d.w && y >= d.y + 20 && y < d.y + BAND_H) {
        if (d.state && craft_by(d.target)) open_craft(d.target);
        else sel_dish = i, sel.clear(), card_ms = esphome::millis();
        return;
      }
    }
  }
}

// ---- entry points -------------------------------------------------------------------------------------
inline void init() {
  colours();
  bg = (uint16_t *) heap_caps_malloc(px::W * px::H * 2, MALLOC_CAP_SPIRAM);
  bg_dirty = true;
}

inline void frame() {
  if (!bg) return;
  uint32_t ms = esphome::millis();
  handle_touch();
  if ((!sel.empty() || sel_dish >= 0) && ms - card_ms > 60000) sel.clear(), sel_dish = -1;
  if (!sel.empty() && !craft_by(sel)) sel.clear();
  if (!rows.empty() && (int32_t) (ms - focus_ms) > 6000) focus = (focus + 1) % rows.size(), focus_ms = ms;
  if (fabsf(sub_now() - bg_sub) > 0.5f) bg_dirty = true;  // the Earth has turned (every 2 minutes)
  if (bg_dirty) {
    uint16_t *keep = px::buf;
    px::buf = bg;
    if (view == EARTH) build_earth_bg();
    else if (view == SCALE) build_scale_bg(), bg_sub = sub_now();
    else build_dishes_bg(), bg_sub = sub_now();
    px::buf = keep;
    bg_dirty = false;
  }
  memcpy(px::buf, bg, px::W * px::H * 2);
  if (view == EARTH) draw_earth(ms);
  else if (view == SCALE) draw_scale(ms);
  else draw_dishes(ms);
  draw_strip();
  if (!sel.empty() || sel_dish >= 0) draw_card();
  draw_top();
  px::present();
}

}  // namespace dsn
