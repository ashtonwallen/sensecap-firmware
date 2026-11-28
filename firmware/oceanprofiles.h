// Ocean Profiles: the Argo robot floats in the western North Atlantic, as live as they get.
// An Argo float drifts about 1000 m down, sinks to 2000 m, rises measuring temperature and salinity, and
// reports from the surface by satellite, usually every 10 days. Nothing is heard from it in between.
// MAP view: every float at its latest reported position on a depth-shaded chart, with its drift track.
// Floats that surfaced in the last day are yellow and pulse. Under the map: the selected float in plain
// words, and where it probably is in its dive cycle right now (estimated from its own reporting rhythm).
// PROFILE view: the selected float's latest temperature and salinity against depth (square-root depth
// axis, so the upper ocean has room), the profile before it, the thermocline, and a replay of the dive
// that measured it, labelled as history with its date.
// REPORTS view: the newest reports as a list.
// Touch: swipe left/right (or tap the view name) for the next view; tap a float on the map or a row in
// the list to select it; tap the lower part of the map view for its profile; tap the profile for the
// next float; swipe up/down in the list for more. Left alone it steps through the newest floats.
// Full 480x480 through pixels.h (no LVGL). Data: companion/sensecap/oceanprofiles.py (set_oceanprofiles).
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "oceanprofiles_map.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace oceanprofiles {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "oceanprofiles.h must be included before pixels.h");

static const int TOP_H = 30, MAP_Y = 30, MAP_H = 312, CAP_Y = 342, STRIP_Y = 388;
static const float WEST = -77.0f, EAST = -41.0f, SOUTH = 32.5f, NORTH = 50.0f;
static const int MAX_FLOATS = 64, MAX_PTS = 40, MAX_TRACK = 8;
static const int PY0 = 102, PY1 = 396, TX0 = 58, TX1 = 300, SX0 = 314, SX1 = 402, DX0 = 414, DX1 = 472;
static const int RPT_Y = 68, RPT_H = 34, RPT_ROWS = 12;

inline uint16_t C_BG, C_PANEL, C_ROW, C_RULE, C_TXT, C_DIM, C_FAINT, C_SHADOW, C_FRESH, C_WEEK, C_OLD, C_CUR, C_PREV,
    C_SAL, C_LIVE, C_WARN, C_BAD, C_TRACK, C_FLOAT;
inline uint16_t C_SEA[5];

inline void colours() {
  C_BG = px::hex(0x050B14);
  C_PANEL = px::hex(0x0B1622);
  C_ROW = px::hex(0x14283A);
  C_RULE = px::hex(0x22384C);
  C_TXT = px::hex(0xEEF2F6);
  C_DIM = px::hex(0x93A6BA);
  C_FAINT = px::hex(0x5A6F86);
  C_SHADOW = px::hex(0x02060A);
  C_FRESH = px::hex(0xFFD84A);
  C_WEEK = px::hex(0x6FE3C4);
  C_OLD = px::hex(0x7F97B4);
  C_CUR = px::hex(0x5FE6D0);
  C_PREV = px::hex(0xF0A060);
  C_SAL = px::hex(0xC9A2F2);
  C_LIVE = px::hex(0x7CF08A);
  C_WARN = px::hex(0xFFB547);
  C_BAD = px::hex(0xFF6B5E);
  C_TRACK = px::hex(0x3C6488);
  C_FLOAT = px::hex(0xFFC83C);
  const uint32_t sea[5] = {0x232F29, 0x27708C, 0x1A5578, 0x113F63, 0x0B2D4E};
  for (int i = 0; i < 5; i++) C_SEA[i] = px::hex(sea[i]);
}

// ---- data ---------------------------------------------------------------------------------------------
struct Pt {
  int16_t z, t, s;  // metres, 0.01 C, 0.01 PSU (-1 none)
};
struct Float {
  char wmo[10], compass[4];
  float lat, lon;
  uint32_t epoch, prev_epoch, period;
  int cycle, miles, sst, thermo;
  int16_t n_cur, n_prev, n_track;
  int16_t track[MAX_TRACK][2];
  int16_t sx, sy;
  Pt cur[MAX_PTS], prev[MAX_PTS];
};
inline Float *fleet = nullptr, *staging = nullptr;  // PSRAM
inline int count = 0, staged = 0;
inline bool have = false, staging_open = false;
inline uint32_t rx_ms = 0;
inline uint8_t *depth_class = nullptr;  // PSRAM, 480 x MAP_H
inline uint16_t *bg = nullptr;
inline bool bg_dirty = true;

enum View { MAP = 0, PROFILE, REPORTS };
inline View view = MAP;
inline int sel = 0, page = 0;
inline uint32_t sel_ms = 0, hold_ms = 0, replay_ms = 0;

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

// ---- helpers ------------------------------------------------------------------------------------------
inline int tw(const std::string &s, int sc) { return s.empty() ? 0 : px::text_width(s.c_str(), sc); }
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_sh(int x, int y, const std::string &s, uint16_t c, int sc) {
  px::text(x + 1, y + 1, s.c_str(), C_SHADOW, sc);
  px::text(x, y, s.c_str(), c, sc);
}
inline void txt_r(int xr, int y, const std::string &s, uint16_t c, int sc) { txt(xr - tw(s, sc), y, s, c, sc); }
inline void txt_c(int cx, int y, const std::string &s, uint16_t c, int sc) { txt(cx - tw(s, sc) / 2, y, s, c, sc); }
inline std::string clip(const std::string &s, int chars) { return (int) s.size() <= chars ? s : s.substr(0, chars); }
inline void circle(int cx, int cy, int r, uint16_t c) {
  int x = r, y = 0, err = 1 - r;
  while (x >= y) {
    px::put(cx + x, cy + y, c); px::put(cx + y, cy + x, c); px::put(cx - y, cy + x, c); px::put(cx - x, cy + y, c);
    px::put(cx - x, cy - y, c); px::put(cx - y, cy - x, c); px::put(cx + y, cy - x, c); px::put(cx + x, cy - y, c);
    y++;
    if (err < 0) err += 2 * y + 1;
    else x--, err += 2 * (y - x) + 1;
  }
}
inline void thick(int x0, int y0, int x1, int y1, uint16_t c) {
  px::line(x0, y0, x1, y1, c);
  if (abs(x1 - x0) > abs(y1 - y0)) px::line(x0, y0 + 1, x1, y1 + 1, c);
  else px::line(x0 + 1, y0, x1 + 1, y1, c);
}
inline void proj(float lat, float lon, int &x, int &y) {
  x = lroundf((lon - WEST) / (EAST - WEST) * 480.0f);
  y = MAP_Y + lroundf((NORTH - lat) / (NORTH - SOUTH) * MAP_H);
}
inline long age_s(const Float &f) {
  double e = now_epoch();
  return e > f.epoch ? (long) (e - f.epoch) : 0;
}
inline std::string age_text(long s) {
  char b[24];
  if (s < 3600) snprintf(b, sizeof b, "%ld MIN AGO", s / 60);
  else if (s < 48 * 3600) snprintf(b, sizeof b, "%ld H AGO", s / 3600);
  else snprintf(b, sizeof b, "%ld D AGO", s / 86400);
  return b;
}
inline std::string date_text(uint32_t epoch) {  // "27 NOV", UTC
  static const char *const MONTH[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
  long z = epoch / 86400 + 719468, era = z / 146097, doe = z - era * 146097;
  long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  long mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
  char b[16];
  snprintf(b, sizeof b, "%ld %s", d, MONTH[m - 1]);
  return b;
}
inline std::string temp_text(int c100) {
  char b[16];
  snprintf(b, sizeof b, "%.1f*C", c100 / 100.0f);
  return b;
}
inline uint16_t age_colour(long s) { return s < 86400 ? C_FRESH : s < 7 * 86400 ? C_WEEK : C_OLD; }

// The float itself: a yellow tube with an antenna, top at (x, y).
inline void draw_float(int x, int y, int sc) {
  px::rect(x, y - 3 * sc, sc, 3 * sc, C_DIM);                 // antenna
  px::rect(x - sc, y, 3 * sc, 8 * sc, C_FLOAT);
  px::rect(x - sc, y, 3 * sc, sc, px::hex(0x3A4656));          // sensor head
  px::rect(x - sc, y + 7 * sc, 3 * sc, sc, px::hex(0x9A6A1C));
}

// ---- the dive cycle -----------------------------------------------------------------------------------
// f = fraction of one cycle since the last report. Returns depth in metres and which stage it is.
enum Stage { SENDING = 0, SINK1, DRIFT, SINK2, RISE };
inline float cycle_depth(float f, float deep, Stage &stage) {
  float park = std::min(1000.0f, deep);
  if (f < 0.012f || f >= 0.992f) return stage = SENDING, 0;
  if (f < 0.04f) return stage = SINK1, park * (f - 0.012f) / 0.028f;
  if (f < 0.90f) return stage = DRIFT, park;
  if (f < 0.93f) return stage = SINK2, park + (deep - park) * (f - 0.90f) / 0.03f;
  return stage = RISE, deep * (0.992f - f) / 0.062f;
}
inline float deepest(const Float &f) { return f.n_cur ? std::max(300.0f, (float) f.cur[f.n_cur - 1].z) : 2000.0f; }

// ---- MAP view -----------------------------------------------------------------------------------------
inline void decode_map() {
  int i = 0, n = sizeof(MAP_RUNS) / sizeof(MAP_RUNS[0]), total = 480 * MAP_H;
  for (int r = 0; r < n && i < total; r++) {
    int cls = MAP_RUNS[r] >> 12, len = MAP_RUNS[r] & 0xFFF;
    for (int k = 0; k < len && i < total; k++) depth_class[i++] = cls;
  }
}

inline void map_label(float lat, float lon, const char *s, uint16_t c) {
  int x, y;
  proj(lat, lon, x, y);
  txt_c(x, y - 3, s, c, 1);
}

inline void build_map_bg() {
  px::fill(C_BG);
  for (int y = 0; y < MAP_H; y++) {
    const uint8_t *row = depth_class + y * 480;
    uint16_t *out = px::buf + (MAP_Y + y) * 480;
    for (int x = 0; x < 480; x++) {
      uint8_t c = row[x];
      if (c == 0) {
        bool coast = (x > 0 && row[x - 1]) || (x < 479 && row[x + 1]) || (y > 0 && row[x - 480]) || (y < MAP_H - 1 && row[x + 480]);
        out[x] = coast ? px::hex(0x6E8C78) : C_SEA[0];
      } else out[x] = C_SEA[c];
    }
  }
  for (int lon = -75; lon <= -45; lon += 5) {  // graticule
    int x, y;
    proj(NORTH, lon, x, y);
    for (int j = MAP_Y; j < MAP_Y + MAP_H; j += 4)
      if (depth_class[(j - MAP_Y) * 480 + x]) px::put(x, j, px::hex(0x2C6486));
    char b[8];
    snprintf(b, sizeof b, "%dW", -lon);
    txt_sh(x + 3, MAP_Y + MAP_H - 24, b, px::hex(0x5C9CBC), 1);
  }
  for (int lat = 35; lat <= 45; lat += 5) {
    int x, y;
    proj(lat, WEST, x, y);
    for (int i = 0; i < 480; i += 4)
      if (depth_class[(y - MAP_Y) * 480 + i]) px::put(i, y, px::hex(0x2C6486));
    char b[8];
    snprintf(b, sizeof b, "%dN", lat);
    txt_sh(460, y + 3, b, px::hex(0x5C9CBC), 1);
  }
  uint16_t land = px::hex(0x7C8C82), water = px::hex(0x5C9CBC);
  map_label(45.25f, -63.6f, "NOVA SCOTIA", land);
  map_label(48.7f, -56.2f, "NEWFOUNDLAND", land);
  map_label(46.6f, -72.5f, "QUEBEC", land);
  map_label(44.9f, -69.3f, "MAINE", land);
  map_label(42.75f, -68.0f, "GULF OF MAINE", water);
  map_label(45.0f, -50.5f, "GRAND BANKS", water);
  map_label(34.6f, -75.0f, "C. HATTERAS", water);
  map_label(40.6f, -72.2f, "NEW YORK", water);
  int hx, hy;
  proj(43.66f, -70.26f, hx, hy);
  px::rect(hx - 3, hy - 3, 7, 7, C_SHADOW);
  px::rect(hx - 2, hy - 2, 5, 5, C_TXT);
  txt_sh(hx - 56, hy - 3, "PORTLAND", C_TXT, 1);
  // key along the bottom of the chart
  int ky = MAP_Y + MAP_H - 13;
  for (int j = ky; j < MAP_Y + MAP_H; j++)
    for (int i = 0; i < 480; i++) px::buf[j * 480 + i] = px::half(px::buf[j * 480 + i]);
  int x = 6;
  auto key_dot = [&](uint16_t c, const char *s) {
    px::disc(x + 3, ky + 6, 3, c);
    txt(x + 10, ky + 3, s, C_DIM, 1);
    x += 10 + tw(s, 1) + 12;
  };
  key_dot(C_FRESH, "SURFACED TODAY");
  key_dot(C_WEEK, "THIS WEEK");
  key_dot(C_OLD, "EARLIER");
  static const char *const DEPTH_NAME[4] = {"200 M", "2000 M", "4000 M", "DEEPER"};
  x = 474;
  for (int i = 3; i >= 0; i--) {
    x -= tw(DEPTH_NAME[i], 1);
    txt(x, ky + 3, DEPTH_NAME[i], C_DIM, 1);
    x -= 12;
    px::rect(x, ky + 2, 9, 9, C_SEA[i + 1]);
    x -= 8;
  }
  px::rect(0, CAP_Y, 480, 480 - CAP_Y, C_PANEL);
  px::hline(0, CAP_Y, 480, C_RULE);
  px::hline(0, STRIP_Y - 2, 480, C_RULE);
}

inline void draw_cycle_strip(const Float &f, uint32_t ms) {
  const int X0 = 10, X1 = 470, Y0 = 420, Y1 = 470;
  float deep = deepest(f), scale = (Y1 - Y0) / std::max(2000.0f, deep);
  double e = now_epoch();
  float frac = e > f.epoch && f.period ? (float) ((e - f.epoch) / f.period) : 0;
  // what it is probably doing now
  Stage st;
  static const char *const NOW[5] = {"AT THE SURFACE, SENDING", "LIKELY SINKING TO 1000 M", "LIKELY DRIFTING AT 1000 M",
                                     "LIKELY SINKING DEEPER", "LIKELY RISING, MEASURING"};
  char b[48];
  float days = f.period / 86400.0f;
  if (frac >= 1.25f) {
    snprintf(b, sizeof b, "REPORT OVERDUE");
    txt(8, STRIP_Y + 4, b, C_WARN, 2);
  } else if (frac >= 0.992f) {
    txt(8, STRIP_Y + 4, "DUE TO SURFACE ABOUT NOW", C_FRESH, 2);
  } else {
    cycle_depth(frac, deep, st);
    txt(8, STRIP_Y + 4, NOW[st], st == SENDING ? C_FRESH : C_TXT, 2);
  }
  if (days >= 2) snprintf(b, sizeof b, "DAY %d OF %d", (int) (frac * days) + 1, (int) lroundf(days));
  else snprintf(b, sizeof b, "HOUR %d OF %d", (int) (frac * days * 24) + 1, (int) lroundf(days * 24));
  if (frac < 1.25f) txt_r(472, STRIP_Y + 4, b, C_DIM, 2);
  // the cycle drawn against time: water, surface, the path, and the float where it should be now
  for (int y = Y0; y <= Y1 + 6; y++) px::hline(X0, y, X1 - X0 + 1, px::mix(px::hex(0x154A6C), px::hex(0x081C34), (y - Y0) / 56.0f));
  px::hline(X0, Y0 - 1, X1 - X0 + 1, px::hex(0x7FC4E6));
  for (int d = 1; d < (int) days + 1 && days >= 2; d++) px::vline(X0 + (int) ((X1 - X0) * d / days), Y0 - 4, 3, C_FAINT);
  float shown = std::min(frac, 1.0f);
  int py = Y0;
  for (int x = X0; x <= X1; x++) {
    float fx = (x - X0) / (float) (X1 - X0);
    int y = Y0 + lroundf(cycle_depth(fx, deep, st) * scale);
    uint16_t c = fx <= shown ? C_CUR : px::hex(0x3A6C8C);
    if (x > X0) px::line(x - 1, py, x, y, c);
    if (fx <= shown) px::put(x, y + 1, c);
    py = y;
  }
  int park_y = Y0 + lroundf(std::min(1000.0f, deep) * scale);
  txt(X0 + 70, park_y + 12, "DRIFT NEAR 1000 M, MOST OF THE CYCLE", px::hex(0x6FA4C4), 1);
  txt(X0 + 26, Y0 + 5, "SINK", px::hex(0x6FA4C4), 1);
  txt_r(X1 - 40, Y0 + 5, "DIVE, RISE MEASURING, REPORT", px::hex(0x6FA4C4), 1);
  int fx = X0 + lroundf(shown * (X1 - X0));
  float depth = cycle_depth(std::min(shown, 0.999f), deep, st);
  int fy = Y0 + lroundf(depth * scale) - 4 + (st == SENDING ? ((ms / 500) % 2) : 0);
  for (int j = -7; j <= 10; j++) px::hline(fx - 4, fy + j, 9, px::half(px::get(fx, fy + j)));
  draw_float(fx, fy, 1);
  if (st == SENDING && frac < 1.25f && (ms / 400) % 3) {
    px::put(fx - 4, fy - 6, C_FRESH), px::put(fx + 4, fy - 6, C_FRESH);
    px::put(fx - 6, fy - 9, C_FRESH), px::put(fx + 6, fy - 9, C_FRESH);
  }
}

inline void draw_map(uint32_t ms) {
  for (int i = count - 1; i >= 0; i--) {  // tracks first, newest on top
    Float &f = fleet[i];
    if (i == sel) continue;
    int px0 = 0, py0 = 0;
    for (int k = 0; k <= f.n_track; k++) {
      int x = k < f.n_track ? f.track[k][0] : f.sx, y = k < f.n_track ? f.track[k][1] : f.sy;
      if (k) px::line(px0, py0, x, y, C_TRACK);
      px0 = x, py0 = y;
    }
  }
  for (int i = count - 1; i >= 0; i--) {
    Float &f = fleet[i];
    if (i == sel) continue;
    long age = age_s(f);
    uint16_t c = age_colour(age);
    if (age < 86400) {
      int r = 5 + (ms / 120 + i * 5) % 12;
      circle(f.sx, f.sy, r, px::mix(C_FRESH, C_SEA[3], (r - 5) / 12.0f));
    }
    px::disc(f.sx, f.sy, 4, C_SHADOW);
    px::disc(f.sx, f.sy, 3, c);
  }
  if (count == 0) {
    txt_c(240, CAP_Y + 12, have ? "NO FLOATS REPORTING" : "WAITING FOR THE COMPANION", C_DIM, 2);
    return;
  }
  Float &f = fleet[sel];
  long age = age_s(f);
  uint16_t c = age_colour(age);
  int px0 = 0, py0 = 0;
  for (int k = 0; k <= f.n_track; k++) {
    int x = k < f.n_track ? f.track[k][0] : f.sx, y = k < f.n_track ? f.track[k][1] : f.sy;
    if (k) thick(px0, py0, x, y, C_TXT);
    px0 = x, py0 = y;
  }
  for (int k = 0; k < f.n_track; k++) px::disc(f.track[k][0], f.track[k][1], 2, C_TXT);
  int r = 9 + (ms / 300) % 2;
  circle(f.sx, f.sy, r, C_TXT);
  circle(f.sx, f.sy, r + 1, C_TXT);
  px::disc(f.sx, f.sy, 5, C_SHADOW);
  px::disc(f.sx, f.sy, 4, c);
  // the float in plain words
  std::string line = std::string("FLOAT ") + f.wmo + " SURFACED " + age_text(age);
  txt(8, CAP_Y + 6, clip(line, 38), age < 86400 ? C_FRESH : C_TXT, 2);
  char b[64];
  snprintf(b, sizeof b, "%d MI %s OF PORTLAND", f.miles, f.compass);
  txt(8, CAP_Y + 26, b, C_DIM, 2);
  if (f.sst > -9000) txt_r(472, CAP_Y + 26, "SEA " + temp_text(f.sst), C_CUR, 2);
  draw_cycle_strip(f, ms);
}

// ---- PROFILE view -------------------------------------------------------------------------------------
inline float interp(const Pt *p, int n, float z, bool sal) {  // value at a depth, -1e9 outside
  if (n < 2 || z < p[0].z - 20 || z > p[n - 1].z) return -1e9f;
  for (int i = 1; i < n; i++)
    if (z <= p[i].z) {
      float a = sal ? p[i - 1].s : p[i - 1].t, b = sal ? p[i].s : p[i].t;
      if (sal && (p[i - 1].s < 0 || p[i].s < 0)) return -1e9f;
      float t = p[i].z == p[i - 1].z ? 0 : (z - p[i - 1].z) / (float) (p[i].z - p[i - 1].z);
      return a + (b - a) * std::clamp(t, 0.0f, 1.0f);
    }
  return -1e9f;
}

inline void draw_profile(uint32_t ms) {
  px::rect(0, TOP_H, 480, 480 - TOP_H, C_BG);
  if (count == 0) {
    txt_c(240, 220, have ? "NO FLOATS REPORTING" : "WAITING FOR THE COMPANION", C_DIM, 2);
    return;
  }
  const Float &f = fleet[sel];
  long age = age_s(f);
  txt(8, 36, std::string("FLOAT ") + f.wmo, C_TXT, 2);
  txt_r(472, 36, "SURFACED " + age_text(age), age < 86400 ? C_FRESH : C_DIM, 2);
  char b[64];
  snprintf(b, sizeof b, "%d MI %s OF PORTLAND", f.miles, f.compass);
  txt(8, 56, b, C_DIM, 2);
  if (f.sst > -9000) txt_r(472, 56, "SEA " + temp_text(f.sst), C_CUR, 2);
  if (f.n_cur < 2) {
    txt_c(240, 220, "NO PROFILE FROM THIS FLOAT YET", C_DIM, 2);
    return;
  }
  // ranges
  int zmax = 0, tmin = 9999, tmax = -9999, smin = 9999, smax = -9999;
  for (int k = 0; k < 2; k++) {
    const Pt *p = k ? f.prev : f.cur;
    int n = k ? f.n_prev : f.n_cur;
    for (int i = 0; i < n; i++) {
      zmax = std::max(zmax, (int) p[i].z), tmin = std::min(tmin, (int) p[i].t), tmax = std::max(tmax, (int) p[i].t);
      if (p[i].s >= 0) smin = std::min(smin, (int) p[i].s), smax = std::max(smax, (int) p[i].s);
    }
  }
  zmax = std::max(500, (zmax + 499) / 500 * 500);
  tmin = (int) floorf(tmin / 500.0f) * 500, tmax = std::max(tmin + 500, (int) ceilf(tmax / 500.0f) * 500);
  bool sal = smax > 0;
  if (sal) smin = smin / 100 * 100, smax = std::max(smin + 100, (smax + 99) / 100 * 100);
  auto Y = [&](float z) { return PY0 + (int) lroundf(sqrtf(std::clamp(z, 0.0f, (float) zmax) / zmax) * (PY1 - PY0)); };
  auto XT = [&](float t) { return TX0 + (int) lroundf((t - tmin) / (float) (tmax - tmin) * (TX1 - TX0)); };
  auto XS = [&](float s) { return SX0 + (int) lroundf((s - smin) / (float) (smax - smin) * (SX1 - SX0)); };
  // panels: water gets darker with depth
  for (int y = PY0; y <= PY1; y++) {
    uint16_t c = px::mix(px::hex(0x123E5C), px::hex(0x07182C), (y - PY0) / (float) (PY1 - PY0));
    px::hline(TX0, y, TX1 - TX0 + 1, c);
    px::hline(SX0, y, SX1 - SX0 + 1, c);
    px::hline(DX0, y, DX1 - DX0 + 1, c);
  }
  static const int DEPTHS[7] = {0, 100, 250, 500, 1000, 1500, 2000};
  txt(4, 74, "DEPTH M", C_FAINT, 1);
  for (int d : DEPTHS) {
    if (d > zmax) break;
    int y = Y(d);
    if (d) {
      for (int x = TX0; x <= TX1; x += 3) px::put(x, y, px::hex(0x2A5878));
      for (int x = SX0; x <= SX1; x += 3) px::put(x, y, px::hex(0x2A5878));
      for (int x = DX0; x <= DX1; x += 3) px::put(x, y, px::hex(0x2A5878));
    }
    txt_r(TX0 - 6, std::clamp(y - 7, PY0 - 2, PY1 - 13), std::to_string(d), C_DIM, 2);
  }
  txt(TX0, 74, "TEMPERATURE *C", C_FAINT, 1);
  int step = tmax - tmin > 2000 ? 1000 : 500;
  for (int t = tmin; t <= tmax; t += step) {
    int x = XT(t);
    for (int y = PY0; y <= PY1; y += 3) px::put(x, y, px::hex(0x2A5878));
    std::string s = std::to_string(t / 100);
    txt(std::clamp(x - tw(s, 2) / 2, TX0, TX1 - tw(s, 2)), 85, s, C_DIM, 2);
  }
  if (sal) {
    txt(SX0, 74, "SALINITY PSU", C_FAINT, 1);
    txt(SX0, 85, std::to_string(smin / 100), C_DIM, 2);
    txt_r(SX1, 85, std::to_string(smax / 100), C_DIM, 2);
    for (int s = smin + 100; s < smax; s += 100)
      for (int y = PY0; y <= PY1; y += 3) px::put(XS(s), y, px::hex(0x2A5878));
  } else txt(SX0, 85, "NO SALT", C_FAINT, 1);
  txt(DX0, 74, "THE DIVE", C_FAINT, 1);
  // thermocline
  if (f.thermo > 0) {
    int y = Y(f.thermo);
    for (int x = TX0; x <= TX1; x++)
      if ((x / 4) % 2) px::put(x, y, C_WARN);
    snprintf(b, sizeof b, "THERMOCLINE %d M", f.thermo);
    txt_r(TX1 - 4, y + 4, b, C_WARN, 1);
  }
  // curves: the profile before (thin), then the latest
  for (int k = 1; k >= 0; k--) {
    const Pt *p = k ? f.prev : f.cur;
    int n = k ? f.n_prev : f.n_cur;
    for (int i = 1; i < n; i++) {
      if (k) px::line(XT(p[i - 1].t), Y(p[i - 1].z), XT(p[i].t), Y(p[i].z), C_PREV);
      else thick(XT(p[i - 1].t), Y(p[i - 1].z), XT(p[i].t), Y(p[i].z), C_CUR);
      if (sal && p[i - 1].s >= 0 && p[i].s >= 0) {
        if (k) px::line(XS(p[i - 1].s), Y(p[i - 1].z), XS(p[i].s), Y(p[i].z), px::mix(C_BG, C_PREV, 0.7f));
        else thick(XS(p[i - 1].s), Y(p[i - 1].z), XS(p[i].s), Y(p[i].z), C_SAL);
      }
    }
  }
  px::disc(XT(f.cur[0].t), Y(f.cur[0].z), 3, C_TXT);
  // replay of the dive that measured it
  float t = ((ms - replay_ms) % 26000) / 1000.0f, deep = f.cur[f.n_cur - 1].z, park = std::min(1000.0f, deep), depth;
  Stage st;
  if (t < 3) st = SENDING, depth = 0;
  else if (t < 6) st = SINK1, depth = park * (t - 3) / 3;
  else if (t < 10) st = DRIFT, depth = park;
  else if (t < 12) st = SINK2, depth = park + (deep - park) * (t - 10) / 2;
  else if (t < 23) st = RISE, depth = deep * (23 - t) / 11;
  else st = SENDING, depth = 0;
  int fy = Y(depth), fxc = (DX0 + DX1) / 2;
  px::hline(DX0, PY0 - 1, DX1 - DX0 + 1, px::hex(0x7FC4E6));
  if (st == RISE)
    for (int y = fy + 18; y <= PY1; y += 2) px::put(fxc, y, C_CUR);  // where it has measured
  if (st == DRIFT)
    for (int k = 0; k < 3; k++) px::hline(DX0 + 4 + (int) ((ms / 60 + k * 19) % (DX1 - DX0 - 12)), fy + 4 + k * 5, 4, px::hex(0x4C88AC));
  draw_float(fxc + (st == DRIFT ? (int) ((ms / 400) % 3) - 1 : 0), std::min(fy, PY1 - 9) + (st == SENDING ? (ms / 500) % 2 : 0), 2);
  if (st == SENDING && (ms / 300) % 3) {
    for (int k = 1; k <= 3; k++) px::put(fxc - 3 * k - 2, PY0 - 4 * k - 4, C_FRESH), px::put(fxc + 3 * k + 3, PY0 - 4 * k - 4, C_FRESH);
  }
  std::string what;
  if (st == RISE) {
    px::hline(TX0, fy, TX1 - TX0 + 1, px::hex(0x4C88AC));
    if (sal) px::hline(SX0, fy, SX1 - SX0 + 1, px::hex(0x4C88AC));
    float tv = interp(f.cur, f.n_cur, depth, false), sv = interp(f.cur, f.n_cur, depth, true);
    if (tv > -1e8f) px::disc(XT(tv), fy, 4, C_SHADOW), px::disc(XT(tv), fy, 3, C_TXT);
    if (sal && sv > -1e8f) px::disc(XS(sv), fy, 4, C_SHADOW), px::disc(XS(sv), fy, 3, C_TXT);
    if (tv > -1e8f) snprintf(b, sizeof b, "RISING, MEASURING  %d M  %.1f*C", (int) depth, tv / 100);
    else snprintf(b, sizeof b, "RISING, MEASURING  %d M", (int) depth);
    what = b;
  } else {
    snprintf(b, sizeof b, "DRIFTING NEAR %d M FOR %d DAYS", (int) park, std::max(1, (int) lroundf(f.period / 86400.0f * 0.86f)));
    what = st == SENDING ? "AT THE SURFACE, SENDING BY SATELLITE" : st == SINK1 ? "SINKING TO ITS DRIFT DEPTH"
           : st == DRIFT ? (f.period >= 2 * 86400 ? b : "DRIFTING WITH THE DEEP CURRENT") : "SINKING TO START THE PROFILE";
  }
  // key and captions
  px::rect(8, 409, 18, 4, C_CUR);
  txt(32, 404, date_text(f.epoch), C_CUR, 2);
  int x = 32 + tw(date_text(f.epoch), 2) + 20;
  if (f.n_prev > 1) {
    px::rect(x, 410, 18, 2, C_PREV);
    txt(x + 24, 404, date_text(f.prev_epoch) + ", THE DIVE BEFORE", C_PREV, 2);
  }
  txt(8, 430, clip(what, 38), st == RISE ? C_TXT : C_DIM, 2);
  snprintf(b, sizeof b, "REPLAY OF ITS %s DIVE, CYCLE %d", date_text(f.epoch).c_str(), f.cycle);
  txt(8, 456, clip(b, 38), C_FAINT, 2);
}

// ---- REPORTS view -------------------------------------------------------------------------------------
inline void draw_reports() {
  px::rect(0, TOP_H, 480, 480 - TOP_H, C_BG);
  int pages = std::max(1, (count + RPT_ROWS - 1) / RPT_ROWS);
  page = std::clamp(page, 0, pages - 1);
  txt(8, 36, "NEWEST REPORTS", C_TXT, 2);
  char b[48];
  snprintf(b, sizeof b, "%d/%d", page + 1, pages);
  if (pages > 1) txt_r(472, 36, b, C_DIM, 2);
  txt(8, 57, "SURFACED", C_FAINT, 1);
  txt(136, 57, "FLOAT", C_FAINT, 1);
  txt(240, 57, "FROM PORTLAND", C_FAINT, 1);
  txt_r(472, 57, "SEA SURFACE", C_FAINT, 1);
  if (count == 0) {
    txt(8, RPT_Y + 10, have ? "NO FLOATS REPORTING" : "WAITING FOR THE COMPANION", C_DIM, 2);
    return;
  }
  for (int i = 0; i < RPT_ROWS && page * RPT_ROWS + i < count; i++) {
    int n = page * RPT_ROWS + i, y = RPT_Y + i * RPT_H;
    const Float &f = fleet[n];
    long age = age_s(f);
    if (n == sel) px::rect(0, y, 480, RPT_H - 2, C_ROW), px::rect(0, y, 3, RPT_H - 2, C_TXT);
    else px::hline(8, y + RPT_H - 2, 464, px::hex(0x121E2C));
    txt(8, y + 9, age_text(age), age_colour(age), 2);
    txt(136, y + 9, f.wmo, C_TXT, 2);
    snprintf(b, sizeof b, "%d MI %s", f.miles, f.compass);
    txt(240, y + 9, b, C_DIM, 2);
    if (f.sst > -9000) txt_r(472, y + 9, temp_text(f.sst), C_CUR, 2);
  }
}

inline void draw_top() {
  px::rect(0, 0, 480, TOP_H, C_BG);
  px::hline(0, TOP_H - 1, 480, C_RULE);
  uint32_t ms = esphome::millis();
  std::string src = !have ? "WAITING" : ms - rx_ms > 3 * 3600000u ? "NO LINK" : "LIVE";
  txt(8, 8, src, src == "LIVE" ? C_LIVE : src == "WAITING" ? C_DIM : C_WARN, 2);
  if (have) {
    int fresh = 0;
    for (int i = 0; i < count; i++) fresh += age_s(fleet[i]) < 86400;
    char b[40];
    snprintf(b, sizeof b, "%d FLOATS  %d TODAY", count, fresh);
    txt(8 + tw(src, 2) + 14, 8, b, C_DIM, 2);
  }
  if (clock_ok && !have) {
    char b[16];
    snprintf(b, sizeof b, "%d:%02d", clock_h % 12 == 0 ? 12 : clock_h % 12, clock_m);
    txt_c(240, 8, b, C_FAINT, 2);
  }
  static const char *const VIEW_NAME[3] = {"MAP", "PROFILE", "REPORTS"};
  txt_r(472, 8, VIEW_NAME[view], C_TXT, 2);
}

// ---- data in ------------------------------------------------------------------------------------------
inline int parse_points(const std::string &s, Pt *out) {
  int n = 0;
  const char *p = s.c_str();
  while (*p && n < MAX_PTS) {
    char *e;
    long z = strtol(p, &e, 10);
    if (*e != ':') break;
    long t = strtol(e + 1, &e, 10);
    if (*e != ':') break;
    long sal = strtol(e + 1, &e, 10);
    if (z >= 0 && z <= 6000 && t >= -400 && t <= 4200 && (n == 0 || z > out[n - 1].z))
      out[n++] = {(int16_t) z, (int16_t) t, (int16_t) (sal >= 2000 && sal <= 4200 ? sal : -1)};
    if (*e != ',') break;
    p = e + 1;
  }
  return n;
}

inline void commit() {
  std::string keep = count ? fleet[sel].wmo : "";
  std::swap(fleet, staging);
  count = staged, staged = 0;
  sel = 0;
  for (int i = 0; i < count; i++)
    if (keep == fleet[i].wmo) sel = i;
  have = true;
  rx_ms = esphome::millis();
}

inline void update(const std::string &data) {
  if (!staging) return;
  size_t pos = 0;
  std::string f[12];
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 12);
    pos = end + 1;
    const std::string &k = f[0];
    if (k == "begin" && n >= 2) {
      staged = 0, staging_open = true;
      pc_epoch = strtod(f[1].c_str(), nullptr), pc_ms = esphome::millis();
    } else if (!staging_open) {
      continue;
    } else if (k == "float" && n >= 12 && staged < MAX_FLOATS) {
      Float &o = staging[staged++];
      memset(&o, 0, sizeof o);
      strncpy(o.wmo, f[1].c_str(), sizeof o.wmo - 1);
      o.lat = strtof(f[2].c_str(), nullptr), o.lon = strtof(f[3].c_str(), nullptr);
      o.epoch = strtoul(f[4].c_str(), nullptr, 10), o.cycle = atoi(f[5].c_str());
      o.period = std::clamp((int) strtoul(f[6].c_str(), nullptr, 10), 21600, 20 * 86400);
      o.miles = atoi(f[7].c_str());
      strncpy(o.compass, f[8].c_str(), sizeof o.compass - 1);
      o.sst = atoi(f[9].c_str()), o.thermo = atoi(f[10].c_str());
      o.prev_epoch = strtoul(f[11].c_str(), nullptr, 10);
      int x, y;
      proj(o.lat, o.lon, x, y);
      o.sx = std::clamp(x, 4, 475), o.sy = std::clamp(y, MAP_Y + 4, MAP_Y + MAP_H - 18);
    } else if (k == "track" && n >= 2 && staged) {
      Float &o = staging[staged - 1];
      const char *p = f[1].c_str();
      while (*p && o.n_track < MAX_TRACK) {
        char *e;
        float lat = strtof(p, &e);
        if (*e != ',') break;
        float lon = strtof(e + 1, &e);
        int x, y;
        proj(lat, lon, x, y);
        if (x >= 0 && x < 480 && y >= MAP_Y && y < MAP_Y + MAP_H) o.track[o.n_track][0] = x, o.track[o.n_track][1] = y, o.n_track++;
        if (*e != ';') break;
        p = e + 1;
      }
    } else if (k == "cur" && n >= 2 && staged) {
      staging[staged - 1].n_cur = parse_points(f[1], staging[staged - 1].cur);
    } else if (k == "prev" && n >= 2 && staged) {
      staging[staged - 1].n_prev = parse_points(f[1], staging[staged - 1].prev);
    } else if (k == "end") {
      staging_open = false;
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
  replay_ms = esphome::millis();
  if (view == REPORTS) page = sel / RPT_ROWS;
}
inline void select(int i, bool by_hand) {
  if (count == 0) return;
  sel = (i % count + count) % count;
  sel_ms = replay_ms = esphome::millis();
  if (by_hand) hold_ms = sel_ms;
}

inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  int x = px::event_x, y = px::event_y;
  if (e == px::SWIPE_LEFT) return set_view(view + 1);
  if (e == px::SWIPE_RIGHT) return set_view(view - 1);
  if (view == REPORTS && (e == px::SWIPE_UP || e == px::SWIPE_DOWN)) {
    page += e == px::SWIPE_UP ? 1 : -1;
    return;
  }
  if (e != px::TAP) return;
  if (y < TOP_H) {
    if (x > 340) set_view(view + 1);
    return;
  }
  if (view == MAP) {
    if (y >= CAP_Y) return set_view(PROFILE);
    int best = -1;
    float bd = 26;
    for (int i = 0; i < count; i++) {
      float d = hypotf(x - fleet[i].sx, y - fleet[i].sy);
      if (d < bd) bd = d, best = i;
    }
    if (best >= 0) select(best, true);
  } else if (view == PROFILE) {
    select(sel + 1, true);
  } else if (y >= RPT_Y) {
    int n = page * RPT_ROWS + (y - RPT_Y) / RPT_H;
    if (n < count) select(n, true), set_view(MAP);
  }
}

// ---- entry points -------------------------------------------------------------------------------------
inline void init() {
  colours();
  bg = (uint16_t *) heap_caps_malloc(px::W * px::H * 2, MALLOC_CAP_SPIRAM);
  depth_class = (uint8_t *) heap_caps_malloc(480 * MAP_H, MALLOC_CAP_SPIRAM);
  fleet = (Float *) heap_caps_malloc(sizeof(Float) * MAX_FLOATS, MALLOC_CAP_SPIRAM);
  staging = (Float *) heap_caps_malloc(sizeof(Float) * MAX_FLOATS, MALLOC_CAP_SPIRAM);
  if (depth_class) decode_map();
  bg_dirty = true;
}

inline void frame() {
  if (!bg || !depth_class || !fleet || !staging) return;
  uint32_t ms = esphome::millis();
  handle_touch();
  // left alone, step through the eight newest floats
  uint32_t dwell = view == PROFILE ? 52000 : 20000;
  bool held = hold_ms && ms - hold_ms < 180000;
  if (count && view != REPORTS && !held && ms - sel_ms > dwell) select(sel + 1 >= std::min(count, 8) ? 0 : sel + 1, false);
  if (view == MAP) {
    if (bg_dirty) {
      build_map_bg();
      memcpy(bg, px::buf, px::W * px::H * 2);
      bg_dirty = false;
    } else memcpy(px::buf, bg, px::W * px::H * 2);
    draw_map(ms);
  } else if (view == PROFILE) draw_profile(ms);
  else draw_reports();
  draw_top();
  px::present();
}

}  // namespace oceanprofiles
