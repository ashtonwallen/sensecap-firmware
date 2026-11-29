// Research Fleet: where the world's research ships, icebreakers and ocean robots last reported, and what they
// are doing where a public feed says so. Every vessel is a small sprite by type on a dark map, faded by the age
// of its report, with its track of the last days; Argo floats are faint dots behind, and the sea-ice edge is
// NSIDC's daily extent. Nothing is extrapolated: a ship sits where it last said it was.
// Strip: turns through the notable ones (nearest to Portland, furthest north and south, in the ice, newest
// report, a NOAA ship in the Gulf of Maine).
// Touch: tap a vessel for its card (tap the card to close); swipe sideways for the next map (world, North
// Atlantic, Gulf of Maine, Arctic, Antarctic, robots only); swipe up for the list by distance from Portland
// (sideways = next page, tap a row = that vessel), up again for the ship of the hour drawn side-on in the sea
// and weather at its position (sideways = next vessel); swipe down to go back.
// Full 480x480 through pixels.h (no LVGL). Data from companion/sensecap/fleet.py through set_fleet:
//   clock unix | ice N|S hex | a0/a "lat,lon;..." | b f
//   v key name kind lat_e4 lon_e4 unix sog_x10 cog length ice source operator port purpose mission conditions
//   t key "lat_e2,lon_e2;..." | e f
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include "seakit.h"

#include "seascene.h"

#include "fleet_map.h"

namespace fleet {

static_assert(px::W == 480 && px::SCALE == 1, "fleet.h must be included before pixels.h");

using sea::DEG;
using sea::MAP_H;
using sea::MAP_Y;
using sea::STRIP_Y;

static const int MAXV = 220, TR = 12, MAXA = 1500, NVIEW = 6, ROWS = 16, CARD_H = 232;
static const int16_t NA = -32768;
static const float HOME_LAT = 43.66f, HOME_LON = -70.26f;  // Portland, Maine
static const char *const VIEW_NAME[NVIEW] = {"WORLD", "NORTH ATLANTIC", "GULF OF MAINE", "ARCTIC", "ANTARCTIC", "ROBOTS"};
static const uint16_t *const VIEW_LAND[NVIEW] = {LAND_WORLD, LAND_NATL, LAND_GOM, LAND_ARCTIC, LAND_ANTARCTIC, LAND_WORLD};

struct Vessel {
  uint32_t id, t;
  char name[25], op[27], port[21], purpose[45], mission[61], src[11], kind;
  uint8_t used, ice, nt;
  int16_t len, sog10, cog, gen, sx, sy;
  int16_t cond[8];  // wave dm, wind kn, wind from, sea C, air C, cloud %, period s, wave from
  int16_t tr[TR][2];
  float lat, lon, miles;
};

inline Vessel *ves = nullptr;
inline uint16_t *bg = nullptr;
inline uint8_t *mask = nullptr, *ice = nullptr;  // ice: two bitmaps of 900 bytes, north then south
inline int8_t *argo = nullptr;                   // lat, then lon as two bytes
inline int n_argo = 0, n_argo_in = 0;
inline int view = 0, page = 0, list_page = 0, scene_step = 0;  // page: 0 map, 1 list, 2 ship of the hour
inline int16_t gen = 0;
inline bool ready = false, want_start = false, pc_seen = false, dirty = true;
inline int bg_key = -1, sel = -1, n_ves = 0, card_y = 480 - CARD_H;
inline int order[MAXV];
inline uint32_t rx_ms = 0, sel_ms = 0;
inline scn::Cam cam;
inline scn::Env env;
inline uint16_t C_PANEL, C_RULE, C_TXT, C_DIM, C_FAINT, C_AMBER, C_SHADOW, C_WATER, C_LAND, C_EDGE, C_ICE;

inline uint16_t kind_colour(char k) {
  switch (k) {
    case 'I': return px::hex(0xFF7A4A);
    case 'F': return px::hex(0x7CE38B);
    case 'D': return px::hex(0xC58CFF);
    case 'U': return px::hex(0xFFD23A);
    case 'G': return px::hex(0xFF8AD8);
    default: return px::hex(0x7FD4FF);
  }
}
inline const char *kind_words(char k) {
  switch (k) {
    case 'I': return "ICEBREAKER";
    case 'F': return "FISHERIES SURVEY SHIP";
    case 'D': return "DRILL SHIP";
    case 'U': return "UNCREWED SURFACE VESSEL";
    case 'G': return "OCEAN GLIDER";
    default: return "RESEARCH SHIP";
  }
}
inline bool robot(char k) { return k == 'U' || k == 'G'; }
static const char *const COMPASS[16] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};

// ---- maps ------------------------------------------------------------------------------------------------
inline bool proj(int v, float lat, float lon, float &x, float &y) {
  static const float K = 179.0f / 0.383864f;  // tan(21 deg): latitude 48 on the rim
  switch (v) {
    case 1: x = (lon + 84) * 6.0f, y = MAP_Y + (66.5f - lat) * 8.3f; break;
    case 2: x = (lon + 72.2f) * 46.0f, y = MAP_Y + (46.7f - lat) * 63.0f; break;
    case 3: {
      if (lat < 30) return false;
      float r = K * tanf((90 - lat) * 0.5f * DEG);
      x = 240 + r * sinf((lon + 70) * DEG), y = MAP_Y + 179 + r * cosf((lon + 70) * DEG);
      break;
    }
    case 4: {
      if (lat > -30) return false;
      float r = K * tanf((90 + lat) * 0.5f * DEG);
      x = 240 + r * sinf(lon * DEG), y = MAP_Y + 179 - r * cosf(lon * DEG);
      break;
    }
    default: x = (lon + 180) * 480.0f / 360.0f, y = MAP_Y + 14 + (84 - lat) * 1.95f;
  }
  return x >= 0 && x < 480 && y >= MAP_Y && y < STRIP_Y;
}
inline bool unproj(int v, int x, int y, float &lat, float &lon) {
  static const float K = 179.0f / 0.383864f;
  float fy = y - MAP_Y;
  switch (v) {
    case 1: lon = x / 6.0f - 84, lat = 66.5f - fy / 8.3f; break;
    case 2: lon = x / 46.0f - 72.2f, lat = 46.7f - fy / 63.0f; break;
    case 3: {
      float dx = x - 240, dy = fy - 179;
      lat = 90 - 2 * atanf(hypotf(dx, dy) / K) / DEG, lon = atan2f(dx, dy) / DEG - 70;
      break;
    }
    case 4: {
      float dx = x - 240, dy = 179 - fy;
      lat = -90 + 2 * atanf(hypotf(dx, dy) / K) / DEG, lon = atan2f(dx, dy) / DEG;
      break;
    }
    default: lon = x * 0.75f - 180, lat = 84 - (fy - 14) / 1.95f;
  }
  return true;
}
inline bool ice_cell(bool south, int row, int col) {
  if (row < 0) row = 0;
  if (row >= 40) return false;
  int bit = row * 180 + (col + 360) % 180;
  return ice[(south ? 900 : 0) + bit / 8] >> (bit % 8) & 1;
}
// Sea ice at a point: the 1 x 2 degree cells blended between their centres, so the edge is not a staircase.
inline bool ice_at(float lat, float lon) {
  float r = 89.5f - fabsf(lat), c = (lon + 179.0f) * 0.5f;
  if (r < -0.5f || r > 39.5f) return false;
  int r0 = (int) floorf(r), c0 = (int) floorf(c);
  float fr = r - r0, fc = c - c0;
  bool s = lat < 0;
  float v = ice_cell(s, r0, c0) * (1 - fr) * (1 - fc) + ice_cell(s, r0, c0 + 1) * (1 - fr) * fc + ice_cell(s, r0 + 1, c0) * fr * (1 - fc) +
            ice_cell(s, r0 + 1, c0 + 1) * fr * fc;
  return v >= 0.5f;
}
inline bool shown(const Vessel &p) { return p.used && (view != 5 || robot(p.kind)); }

inline void build_bg() {
  uint16_t *save = px::buf;
  px::buf = bg;
  px::fill(C_PANEL);
  memset(mask, 0, 480 * MAP_H);
  sea::unrle(VIEW_LAND[view], mask, 1);
  int step = (view == 3 || view == 4) ? 2 : 1;  // the polar maps ask for trigonometry per pixel: every other one
  for (int y = 0; y < MAP_H; y++) {
    const uint8_t *m = mask + y * 480;
    uint16_t *row = bg + (MAP_Y + y) * 480;
    for (int x = 0; x < 480; x++) {
      bool edge = m[x] && ((x > 0 && !m[x - 1]) || (x < 479 && !m[x + 1]) || (y > 0 && !m[x - 480]) || (y < MAP_H - 1 && !m[x + 480]));
      row[x] = edge ? C_EDGE : m[x] ? C_LAND : C_WATER;
    }
  }
  for (int y = 0; y < MAP_H; y += step)
    for (int x = 0; x < 480; x += step) {
      float lat, lon;
      unproj(view, x, y + MAP_Y, lat, lon);
      if (fabsf(lat) < 50 || fabsf(lat) > 90 || !ice_at(lat, lon)) continue;
      for (int j = 0; j < step && y + j < MAP_H; j++)
        for (int i = 0; i < step && x + i < 480; i++)
          if (!mask[(y + j) * 480 + x + i]) bg[(MAP_Y + y + j) * 480 + x + i] = C_ICE;
    }
  uint16_t dot = px::mix(C_WATER, px::hex(0x3FB8B0), 0.42f);
  for (int i = 0; i < n_argo; i++) {
    float x, y, lat = argo[i * 3], lon = (int16_t) ((uint8_t) argo[i * 3 + 1] | argo[i * 3 + 2] << 8);
    if (!proj(view, lat, lon, x, y)) continue;
    int xi = (int) x, yi = (int) y;
    if (mask[(yi - MAP_Y) * 480 + xi] || bg[yi * 480 + xi] == C_ICE) continue;
    bg[yi * 480 + xi] = dot;
    if (view != 0 && view != 5 && xi < 479) bg[yi * 480 + xi + 1] = dot;
  }
  float hx, hy;
  if (proj(view, HOME_LAT, HOME_LON, hx, hy)) sea::ring((int) hx, (int) hy, 4, C_AMBER), px::put((int) hx, (int) hy, C_AMBER);
  if (view == 3 || view == 4) sea::txt(8, STRIP_Y - 12, "SEA ICE: NSIDC", C_FAINT, 1);
  if (n_argo) sea::txt_r(472, STRIP_Y - 12, "DOTS: ARGO FLOATS", C_FAINT, 1);
  px::rect(0, 0, 480, MAP_Y, C_PANEL), px::rect(0, STRIP_Y, 480, 480 - STRIP_Y, C_PANEL);
  px::hline(0, MAP_Y - 1, 480, C_RULE), px::hline(0, STRIP_Y, 480, C_RULE);
  px::buf = save;
}

// ---- vessels on the map --------------------------------------------------------------------------------------
static const char *const ICON[6][7] = {
    {"....#....", "....#....", "..#.#....", "..####...", "#########", ".#######.", "..#####.."},   // research ship
    {".....#...", "...###...", "...###.#.", "..######.", "#########", ".########", "..######."},   // icebreaker
    {".#.......", ".##..#...", ".#.#.##..", ".#..###..", "#########", ".#######.", "..#####.."},   // fisheries
    {"....#....", "...###...", "...#.#...", "..#####..", "#########", ".#######.", "..#####.."},   // drill ship
    {"....#....", "....##...", "....###..", "....####.", "....#....", ".#######.", "..#####.."},   // saildrone
    {".........", "......#..", ".##...#..", "..######.", ".##......", ".........", "........."},   // glider
};
inline int icon_of(char k) { return k == 'I' ? 1 : k == 'F' ? 2 : k == 'D' ? 3 : k == 'U' ? 4 : k == 'G' ? 5 : 0; }
inline void icon(int x, int y, char kind, uint16_t c, uint16_t sh, int k = 1) {
  const char *const *rows = ICON[icon_of(kind)];
  for (int pass = 0; pass < 2; pass++)
    for (int j = 0; j < 7; j++)
      for (int i = 0; i < 9; i++)
        if (rows[j][i] == '#') px::rect(x + (i - 4) * k - k / 2 + (pass ? 0 : 1), y + (j - 4) * k + (pass ? 0 : 1), k, k, pass ? c : sh);
}
inline uint32_t age_s(const Vessel &p) {
  uint32_t now = sea::now_s();
  return (!p.t || !now || now < p.t) ? 0 : now - p.t;
}
inline float freshness(const Vessel &p) {  // 1 for a report in the last six hours, down to 0.38 after five days
  if (!p.t) return 0.55f;
  return 1.0f - 0.62f * sea::smooth((age_s(p) / 3600.0f - 6) / 114.0f);
}
inline void age_words(const Vessel &p, char *b, size_t n, bool lng) {
  uint32_t a = age_s(p);
  if (!p.t) snprintf(b, n, lng ? "REPORT TIME NOT GIVEN" : "-");
  else if (!sea::now_s()) snprintf(b, n, lng ? "REPORTED" : "-");
  else if (a < 5400) snprintf(b, n, lng ? "REPORTED %d MIN AGO" : "%dM", (int) (a / 60));
  else if (a < 172800) snprintf(b, n, lng ? "REPORTED %d H AGO" : "%dH", (int) (a / 3600));
  else snprintf(b, n, lng ? "REPORTED %d DAYS AGO" : "%dD", (int) (a / 86400));
}

inline void draw_vessels(int mark) {
  for (int pass = 0; pass < 2; pass++)
    for (int k = n_ves - 1; k >= 0; k--) {  // nearest to home drawn last, on top
      Vessel &p = ves[order[k]];
      if (!shown(p)) continue;
      float x, y;
      bool on = proj(view, p.lat, p.lon, x, y);
      uint16_t c = px::mix(C_WATER, kind_colour(p.kind), freshness(p));
      if (pass == 0) {
        p.sx = on ? (int16_t) x : -99, p.sy = (int16_t) y;
        float qx = x, qy = y;
        bool qon = on;
        for (int i = p.nt - 1; i >= 0; i--) {
          float tx, ty;
          bool ton = proj(view, p.tr[i][0] * 0.01f, p.tr[i][1] * 0.01f, tx, ty);
          if (ton && qon && fabsf(tx - qx) < 160) px::line((int) qx, (int) qy, (int) tx, (int) ty, px::mix(C_WATER, c, 0.5f));
          qx = tx, qy = ty, qon = ton;
        }
      } else if (on && x > 4 && x < 475 && y > MAP_Y + 4 && y < STRIP_Y - 4) {
        int big = (view == 0 || view == 5) ? 1 : 2;  // room for larger sprites on the closer maps
        icon(p.sx, p.sy, p.kind, c, C_SHADOW, big);
        if (order[k] == sel) sea::ring(p.sx, p.sy, 7 + 5 * big, 0xFFFF), sea::ring(p.sx, p.sy, 8 + 5 * big, 0xFFFF);
        else if (order[k] == mark) sea::ring(p.sx, p.sy, 6 + 5 * big, C_AMBER);
      }
    }
}

// ---- the notable ones (strip) ----------------------------------------------------------------------------------
inline int notable(int what, const char *&label) {
  static const char *const L[6] = {"NEAREST TO PORTLAND", "NOAA SHIP, GULF OF MAINE", "FURTHEST NORTH", "FURTHEST SOUTH", "IN SEA ICE", "NEWEST REPORT"};
  label = L[what];
  int best = -1;
  for (int k = 0; k < n_ves; k++) {
    int i = order[k];
    const Vessel &p = ves[i];
    if (!p.used) continue;
    const Vessel *b = best >= 0 ? &ves[best] : nullptr;
    switch (what) {
      case 0: if (!b) best = i; break;
      case 1: if (!b && !strncmp(p.op, "NOAA", 4) && p.lat > 41 && p.lat < 45.6f && p.lon > -71.2f && p.lon < -65) best = i; break;
      case 2: if (!b || p.lat > b->lat) best = i; break;
      case 3: if (!b || p.lat < b->lat) best = i; break;
      case 4: if (p.ice && (!b || fabsf(p.lat) > fabsf(b->lat))) best = i; break;
      default: if (p.t && (!b || p.t > b->t)) best = i;
    }
  }
  return best;
}

inline void pos_words(const Vessel &p, char *b, size_t n) {
  snprintf(b, n, "%.2f %c  %.2f %c", fabsf(p.lat), p.lat < 0 ? 'S' : 'N', fabsf(p.lon), p.lon < 0 ? 'W' : 'E');
}

inline int strip_pick(const char *&label) {
  int slot = (int) (esphome::millis() / 8000);
  for (int tries = 0; tries < 6; tries++) {
    int i = notable((slot + tries) % 6, label);
    if (i >= 0) return i;
  }
  return -1;
}

inline void draw_strip(int i, const char *label) {
  char b[64];
  if (!pc_seen) {
    sea::txt_c(240, 424, "WAITING FOR PC", C_FAINT, 3);
    return;
  }
  if (i < 0) {
    sea::txt_c(240, 424, "NO REPORTS YET", C_FAINT, 3);
    return;
  }
  const Vessel &p = ves[i];
  uint16_t c = kind_colour(p.kind);
  sea::txt(12, 391, label, C_FAINT, 2);
  snprintf(b, sizeof b, "%d MI", (int) p.miles);
  sea::txt_r(468, 391, b, C_DIM, 2);
  icon(20, 421, p.kind, c, C_SHADOW);
  sea::txt(36, 411, p.name, c, 3, 432);
  sea::txt(12, 440, *p.mission ? p.mission : *p.purpose ? p.purpose : kind_words(p.kind), *p.mission ? C_AMBER : C_DIM, 2, 456);
  age_words(p, b, sizeof b, true);
  sea::txt(12, 460, b, C_DIM, 2);
  sea::txt_r(468, 460, p.ice ? "IN SEA ICE" : p.op, p.ice ? px::hex(0xBFE6FF) : C_FAINT, 2);
}

// ---- card ------------------------------------------------------------------------------------------------------
inline void cond_lines(const Vessel &p, char *l1, char *l2, size_t n) {
  const int16_t *c = p.cond;
  char a[24] = "", w[32] = "";
  if (c[0] != NA) snprintf(a, sizeof a, "WAVES %.1f M", c[0] / 10.0f);
  if (c[1] != NA && c[2] != NA) snprintf(w, sizeof w, "WIND %d KN %s", c[1], COMPASS[((int) (c[2] / 22.5f + 0.5f)) & 15]);
  else if (c[1] != NA) snprintf(w, sizeof w, "WIND %d KN", c[1]);
  snprintf(l1, n, "%s%s%s", a, *a && *w ? "   " : "", w);
  char s[16] = "", t[16] = "";
  if (c[3] != NA) snprintf(s, sizeof s, "SEA %d*", c[3]);
  if (c[4] != NA) snprintf(t, sizeof t, "AIR %d*", c[4]);
  snprintf(l2, n, "%s%s%s%s%s", s, *s ? "   " : "", t, *t ? "   " : "", p.ice ? "SEA ICE" : "NO SEA ICE");
}

inline void draw_card(const Vessel &p) {
  uint16_t c = kind_colour(p.kind);
  char b[80], b2[80];
  int y = card_y;
  px::rect(0, y, 480, CARD_H, C_PANEL), px::rect(0, y, 480, 3, c), px::hline(0, y + CARD_H - 1, 480, C_RULE);
  sea::txt(14, y + 12, p.name, c, 3, 452);
  snprintf(b, sizeof b, "%s  %s", kind_words(p.kind), p.op);
  sea::txt(14, y + 42, b, C_TXT, 2, 452);
  if (p.len > 0 && *p.port) snprintf(b, sizeof b, "%d M   HOME PORT %s", p.len, p.port);
  else if (p.len > 0) snprintf(b, sizeof b, "%d M", p.len);
  else snprintf(b, sizeof b, "%s", *p.port ? p.port : "DETAILS NOT IN TABLE");
  sea::txt(14, y + 62, b, C_DIM, 2, 452);
  sea::txt(14, y + 82, p.purpose, C_DIM, 2, 452);
  px::hline(14, y + 103, 452, C_RULE);
  pos_words(p, b, sizeof b);
  sea::txt(14, y + 110, b, C_TXT, 2);
  if (p.sog10 >= 0 && p.sog10 < 5) snprintf(b, sizeof b, "STOPPED");
  else if (p.sog10 >= 0 && p.cog >= 0) snprintf(b, sizeof b, "%.1f KN  %03d*", p.sog10 / 10.0f, p.cog % 360);
  else if (p.sog10 >= 0) snprintf(b, sizeof b, "%.1f KN", p.sog10 / 10.0f);
  else b[0] = 0;
  sea::txt_r(466, y + 110, b, C_TXT, 2);
  age_words(p, b, sizeof b, true);
  sea::txt(14, y + 130, b, C_DIM, 2);
  snprintf(b, sizeof b, "FROM %s", p.src);
  sea::txt_r(466, y + 130, b, C_FAINT, 2);
  sea::txt(14, y + 152, *p.mission ? p.mission : "MISSION NOT PUBLISHED", *p.mission ? C_AMBER : C_FAINT, 2, 452);
  px::hline(14, y + 173, 452, C_RULE);
  bool any = false;
  for (int i = 0; i < 5; i++) any = any || p.cond[i] != NA;
  if (any) {
    cond_lines(p, b, b2, sizeof b);
    sea::txt(14, y + 180, b, C_TXT, 2, 340);
    sea::txt(14, y + 202, b2, C_TXT, 2, 452);
    sea::txt_r(466, y + 187, "MODEL: OPEN-METEO", C_FAINT, 1);
  } else {
    sea::txt(14, y + 190, "CONDITIONS THERE NOT KNOWN YET", C_FAINT, 2);
  }
}

// ---- list ------------------------------------------------------------------------------------------------------
inline void draw_list() {
  char b[32];
  px::rect(0, MAP_Y, 480, 480 - MAP_Y, C_PANEL);
  int pages = std::max(1, (n_ves + ROWS - 1) / ROWS);
  list_page = (list_page % pages + pages) % pages;
  sea::txt(12, 34, "VESSEL", C_FAINT, 1), sea::txt_r(398, 34, "MILES FROM PORTLAND", C_FAINT, 1), sea::txt_r(468, 34, "REPORT", C_FAINT, 1);
  if (!pc_seen) sea::txt_c(240, 220, "WAITING FOR PC", C_FAINT, 3);
  for (int r = 0; r < ROWS; r++) {
    int k = list_page * ROWS + r, y = 48 + r * 26;
    if (k >= n_ves) break;
    const Vessel &p = ves[order[k]];
    uint16_t c = px::mix(C_PANEL, kind_colour(p.kind), freshness(p));
    if (r) px::hline(12, y - 4, 456, px::hex(0x10171F));
    icon(20, y + 8, p.kind, c, C_SHADOW);
    sea::txt(36, y + 1, p.name, order[k] == sel ? 0xFFFF : c, 2, 290);
    snprintf(b, sizeof b, "%d", (int) p.miles);
    sea::txt_r(398, y + 1, b, C_TXT, 2);
    age_words(p, b, sizeof b, false);
    sea::txt_r(468, y + 1, b, C_DIM, 2);
  }
  snprintf(b, sizeof b, "%d/%d", list_page + 1, pages);
  sea::txt_r(468, 466, b, C_FAINT, 1);
  static const char KINDS[] = "RIFDUG";
  static const char *const KW[] = {"RESEARCH", "ICEBREAKER", "FISHERIES", "DRILL", "SAILDRONE", "GLIDER"};
  int x = 12;
  for (int k = 0; k < 6; k++) {
    icon(x + 4, 468, KINDS[k], kind_colour(KINDS[k]), C_SHADOW);
    x += 14 + sea::txt(x + 12, 465, KW[k], C_FAINT, 1) + 10;
  }
}

// ---- ship of the hour --------------------------------------------------------------------------------------------
inline void quad(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy, uint16_t c) {
  sea::tri(ax, ay, bx, by, cx, cy, c), sea::tri(ax, ay, cx, cy, dx, dy, c);
}

// The vessel side-on, bow to the right. cx its middle, wl its waterline row, s pixels per metre, L its length.
inline void draw_ship(char kind, float cx, float wl, float s, float L, float dl, uint32_t now) {
  auto C = [&](uint32_t day, uint32_t night) { return px::mix(px::hex(night), px::hex(day), dl); };
  auto X = [&](float u) { return cx + (u - 0.5f) * L * s; };       // u: 0 stern .. 1 bow
  auto Y = [&](float h) { return wl - h * L * s; };                // h: height as a fraction of the length
  auto box = [&](float u0, float h0, float u1, float h1, uint16_t c) {
    int x0 = (int) lroundf(X(u0)), x1 = (int) lroundf(X(u1)), y0 = (int) lroundf(Y(h1)), y1 = (int) lroundf(Y(h0));
    px::rect(x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0), c);
  };
  auto ln = [&](float u0, float h0, float u1, float h1, uint16_t c, int w) {
    sea::thick((int) X(u0), (int) Y(h0), (int) X(u1), (int) Y(h1), c, w);
  };
  auto lamp = [&](float u, float h, float r) {
    if (dl < 0.45f) sea::glow(X(u), Y(h), r, 255, 226, 160, 1 - dl / 0.45f);
  };
  uint16_t white = C(0xEEF1F3, 0x232B35), cream = C(0xE9E2C8, 0x25272A), grey = C(0x8C97A2, 0x161C23), dark = C(0x39434D, 0x0C1014);
  uint16_t glass = dl < 0.45f ? px::hex(0xF6D98A) : px::hex(0x1F3344), boot = C(0x8C2A22, 0x150B0A), orange = C(0xF08A24, 0x3A2410);
  int lw = std::max(1, (int) (L * s / 110));
  auto hull = [&](float fb, float rake, float stern, uint16_t c) {  // fb freeboard, rake of the bow, slope of the stern
    quad(X(stern), Y(0), X(1 - rake), Y(0), X(1), Y(fb), X(0), Y(fb), c);
    quad(X(stern), Y(0), X(1 - rake), Y(0), X(1 - rake * 0.8f), Y(fb * 0.16f), X(stern * 0.85f), Y(fb * 0.16f), boot);
  };
  auto windows = [&](float u0, float u1, float h, int n) {
    for (int i = 0; i < n; i++) {
      float u = u0 + (u1 - u0) * (i + 0.5f) / n;
      box(u - 0.006f, h, u + 0.006f, h + 0.011f, glass);
    }
  };
  switch (kind) {
    case 'I': {  // icebreaker: tall red hull with a sloping ice bow, a block of a house, helideck aft
      float fb = 0.085f;
      hull(fb, 0.17f, 0.03f, C(0xC63A2C, 0x241110));
      box(0.0f, fb, 0.94f, fb + 0.006f, dark);
      box(0.40f, fb, 0.72f, fb + 0.105f, cream), box(0.44f, fb + 0.105f, 0.70f, fb + 0.145f, cream);
      box(0.47f, fb + 0.145f, 0.69f, fb + 0.175f, cream), box(0.48f, fb + 0.152f, 0.69f, fb + 0.166f, glass);
      for (int k = 0; k < 3; k++) windows(0.42f, 0.71f, fb + 0.022f + k * 0.032f, 11);
      box(0.31f, fb, 0.40f, fb + 0.07f, cream), box(0.33f, fb + 0.07f, 0.39f, fb + 0.20f, C(0xD9B23A, 0x2A2412));
      box(0.33f, fb + 0.17f, 0.39f, fb + 0.20f, dark);
      box(0.03f, fb, 0.27f, fb + 0.02f, grey), box(0.02f, fb + 0.02f, 0.28f, fb + 0.026f, dark);
      ln(0.585f, fb + 0.175f, 0.585f, fb + 0.30f, grey, lw + 1), box(0.572f, fb + 0.235f, 0.598f, fb + 0.262f, white);
      ln(0.56f, fb + 0.21f, 0.61f, fb + 0.21f, grey, lw);
      ln(0.82f, fb, 0.82f, fb + 0.06f, orange, lw + 1), ln(0.82f, fb + 0.06f, 0.93f, fb + 0.10f, orange, lw);
      box(0.45f, fb + 0.062f, 0.52f, fb + 0.082f, orange);
      lamp(0.585f, fb + 0.30f, 7), lamp(0.5f, fb + 0.12f, 12), lamp(0.15f, fb + 0.06f, 9), lamp(0.85f, fb + 0.05f, 8);
      break;
    }
    case 'F': {  // fisheries survey ship: white hull, house forward, trawl gantry and net drum aft, stern ramp
      float fb = 0.07f;
      hull(fb, 0.11f, 0.06f, white);
      box(0.02f, fb * 0.55f, 0.93f, fb * 0.70f, C(0x1F5FA8, 0x0E1A2A));
      box(0.50f, fb, 0.80f, fb + 0.06f, white), box(0.54f, fb + 0.06f, 0.78f, fb + 0.10f, white);
      box(0.58f, fb + 0.10f, 0.76f, fb + 0.135f, white), box(0.59f, fb + 0.108f, 0.76f, fb + 0.126f, glass);
      windows(0.52f, 0.79f, fb + 0.025f, 9), windows(0.56f, 0.77f, fb + 0.072f, 6);
      box(0.50f, fb + 0.06f, 0.54f, fb + 0.15f, C(0x1F5FA8, 0x0E1A2A));
      ln(0.66f, fb + 0.135f, 0.66f, fb + 0.25f, grey, lw + 1), ln(0.63f, fb + 0.20f, 0.69f, fb + 0.20f, grey, lw);
      ln(0.05f, fb, 0.05f, fb + 0.16f, grey, lw + 2), ln(0.16f, fb, 0.16f, fb + 0.16f, grey, lw + 2), ln(0.04f, fb + 0.16f, 0.17f, fb + 0.16f, grey, lw + 2);
      box(0.22f, fb, 0.31f, fb + 0.045f, dark), box(0.34f, fb, 0.37f, fb + 0.09f, grey), ln(0.355f, fb + 0.09f, 0.46f, fb + 0.13f, grey, lw);
      box(0.405f, fb + 0.02f, 0.47f, fb + 0.04f, orange);
      lamp(0.66f, fb + 0.25f, 7), lamp(0.62f, fb + 0.08f, 12), lamp(0.12f, fb + 0.14f, 10);
      break;
    }
    case 'D': {  // drill ship: derrick amidships, helideck over the bow
      float fb = 0.07f;
      hull(fb, 0.10f, 0.03f, C(0x8A3B2A, 0x1C100D));
      box(0.74f, fb, 0.92f, fb + 0.09f, white), box(0.76f, fb + 0.06f, 0.92f, fb + 0.075f, glass), box(0.80f, fb + 0.09f, 0.99f, fb + 0.098f, grey);
      for (int k = 0; k < 9; k++) {
        float h0 = fb + 0.03f + k * 0.035f, h1 = h0 + 0.035f, w0 = 0.055f - k * 0.004f, w1 = w0 - 0.004f;
        ln(0.5f - w0, h0, 0.5f + w1, h1, grey, lw), ln(0.5f + w0, h0, 0.5f - w1, h1, grey, lw);
      }
      ln(0.445f, fb + 0.03f, 0.481f, fb + 0.345f, grey, lw + 1), ln(0.555f, fb + 0.03f, 0.519f, fb + 0.345f, grey, lw + 1);
      box(0.42f, fb, 0.58f, fb + 0.03f, dark), box(0.08f, fb, 0.30f, fb + 0.05f, white), box(0.12f, fb + 0.05f, 0.18f, fb + 0.12f, orange);
      lamp(0.5f, fb + 0.345f, 8), lamp(0.83f, fb + 0.07f, 11), lamp(0.5f, fb + 0.12f, 11);
      break;
    }
    case 'U': {  // saildrone: a narrow orange hull under a tall rigid wing with a tail tab
      float fb = 0.07f;
      quad(X(0.02f), Y(0), X(0.93f), Y(0), X(1), Y(fb), X(0), Y(fb * 0.8f), orange);
      box(0.20f, fb, 0.62f, fb + 0.012f, C(0x1B2430, 0x0A0D12));
      quad(X(0.40f), Y(fb), X(0.56f), Y(fb), X(0.52f), Y(fb + 0.72f), X(0.44f), Y(fb + 0.72f), white);
      quad(X(0.40f), Y(fb + 0.16f), X(0.56f), Y(fb + 0.16f), X(0.552f), Y(fb + 0.24f), X(0.405f), Y(fb + 0.24f), orange);
      ln(0.42f, fb + 0.36f, 0.20f, fb + 0.36f, grey, lw + 1), quad(X(0.16f), Y(fb + 0.26f), X(0.22f), Y(fb + 0.26f), X(0.21f), Y(fb + 0.46f), X(0.17f), Y(fb + 0.46f), white);
      ln(0.80f, fb, 0.80f, fb + 0.10f, grey, lw), box(0.785f, fb + 0.10f, 0.815f, fb + 0.115f, dark);
      lamp(0.48f, fb + 0.72f, 6);
      break;
    }
    case 'G': {  // glider at the surface between dives: the hull awash, the tail antenna up to report
      uint16_t yel = C(0xF2C92E, 0x3A3210), wet = px::mix(yel, scn::c_near, 0.66f);
      float a = 0.06f;  // nose down a little
      quad(X(0.05f), Y(0.035f), X(0.92f), Y(0.035f - a), X(0.92f), Y(-0.05f - a), X(0.05f), Y(-0.05f), wet);
      sea::tri(X(0.92f), Y(0.035f - a), X(1.0f), Y(-0.01f - a * 1.1f), X(0.92f), Y(-0.05f - a), wet);
      quad(X(0.40f), Y(-0.02f - a * 0.4f), X(0.56f), Y(-0.02f - a * 0.55f), X(0.44f), Y(-0.16f - a * 0.5f), X(0.36f), Y(-0.16f - a * 0.4f), px::mix(wet, scn::c_near, 0.35f));
      quad(X(0.05f), Y(0.035f), X(0.30f), Y(0.035f - a * 0.29f), X(0.30f), Y(0.0f), X(0.05f), Y(0.0f), yel);
      quad(X(0.02f), Y(0.02f), X(0.07f), Y(0.02f), X(0.035f), Y(0.26f), X(0.015f), Y(0.26f), yel);
      box(0.012f, 0.26f, 0.04f, 0.275f, dark);
      lamp(0.025f, 0.27f, 6);
      break;
    }
    default: {  // research ship: dark hull, white house forward of amidships, crane and A-frame over the stern
      float fb = 0.068f;
      hull(fb, 0.12f, 0.02f, C(0x1D4273, 0x0B141F));
      box(0.0f, fb * 0.80f, 0.975f, fb * 0.92f, white);
      box(0.66f, fb, 0.96f, fb + 0.018f, C(0x1D4273, 0x0B141F));
      box(0.40f, fb, 0.72f, fb + 0.062f, white), box(0.44f, fb + 0.062f, 0.70f, fb + 0.104f, white);
      box(0.50f, fb + 0.104f, 0.68f, fb + 0.14f, white), box(0.51f, fb + 0.112f, 0.68f, fb + 0.13f, glass);
      windows(0.42f, 0.71f, fb + 0.026f, 10), windows(0.46f, 0.69f, fb + 0.075f, 7);
      box(0.41f, fb + 0.104f, 0.46f, fb + 0.17f, C(0x1D4273, 0x0B141F)), box(0.41f, fb + 0.15f, 0.46f, fb + 0.16f, white);
      ln(0.60f, fb + 0.14f, 0.60f, fb + 0.27f, grey, lw + 1), ln(0.57f, fb + 0.21f, 0.63f, fb + 0.21f, grey, lw);
      px::disc((int) X(0.555f), (int) Y(fb + 0.158f), std::max(2, (int) (0.016f * L * s)), white);
      box(0.455f, fb + 0.064f, 0.52f, fb + 0.084f, orange);
      ln(0.045f, fb, 0.0f, fb + 0.13f, grey, lw + 2), ln(0.10f, fb, 0.055f, fb + 0.13f, grey, lw + 2), ln(-0.005f, fb + 0.13f, 0.06f, fb + 0.13f, grey, lw + 2);
      ln(0.02f, fb + 0.13f, 0.02f, fb + 0.03f, dark, 1);
      box(0.25f, fb, 0.28f, fb + 0.07f, grey), ln(0.265f, fb + 0.07f, 0.37f, fb + 0.125f, C(0xE8B92A, 0x2A2410), lw + 1);
      ln(0.37f, fb + 0.125f, 0.37f, fb + 0.06f, dark, 1), box(0.14f, fb, 0.22f, fb + 0.03f, grey);
      lamp(0.60f, fb + 0.27f, 7), lamp(0.56f, fb + 0.09f, 13), lamp(0.2f, fb + 0.09f, 11), lamp(0.03f, fb + 0.12f, 8);
    }
  }
}

inline int scene_vessel() {
  if (sel >= 0 && ves[sel].used) return sel;
  if (!n_ves) return -1;
  int crewed[MAXV], n = 0;
  for (int k = 0; k < n_ves; k++)
    if (!robot(ves[order[k]].kind) && ves[order[k]].cond[0] != NA) crewed[n++] = order[k];
  uint32_t hour = sea::now_s() / 3600;
  if (scene_step == 0 && n) return crewed[sea::hash32(hour) % n];
  int base = n ? crewed[sea::hash32(hour) % n] : order[0], at = 0;
  for (int k = 0; k < n_ves; k++)
    if (order[k] == base) at = k;
  return order[((at + scene_step) % n_ves + n_ves) % n_ves];
}

inline void draw_scene(uint32_t now) {
  int i = scene_vessel();
  char b[80], b2[80];
  if (i < 0) {
    px::rect(0, MAP_Y, 480, 480 - MAP_Y, C_PANEL);
    sea::txt_c(240, 220, pc_seen ? "NO REPORTS YET" : "WAITING FOR PC", C_FAINT, 3);
    return;
  }
  const Vessel &p = ves[i];
  const int16_t *c = p.cond;
  float L = p.len > 0 ? p.len : robot(p.kind) ? 5 : 70, want = p.kind == 'U' ? 150 : p.kind == 'G' ? 230 : 310;
  float s = want / L;
  cam.hz = 236, cam.h = (p.kind == 'G' ? 34 : 54) / s, cam.foc = 520;
  env.dl = sea::epoch ? sea::daylight(sea::sun_elev(sea::now_s(), p.lat, p.lon)) : 1;
  env.cloud = c[5] != NA ? c[5] / 100.0f : 0.3f, env.hs = c[0] != NA ? c[0] / 10.0f : 0.8f;
  env.period = c[6] != NA ? c[6] : 7, env.wind = c[1] != NA ? c[1] * 0.514f : 5, env.vis_km = 30, env.ice = p.ice;
  env.wave_rel = c[7] != NA ? (c[7] + 180 - (p.cog >= 0 ? p.cog + 90 : 20)) * DEG : 2.5f;
  int key = 1000 + i + ((int) (env.dl * 16 + 0.5f) << 10) + ((int) (env.cloud * 5 + 0.5f) << 15) + (p.ice << 18);
  if (key != bg_key) bg_key = key, env.dl = (int) (env.dl * 16 + 0.5f) / 16.0f, scn::backdrop(bg, cam, env);
  memcpy(px::buf + MAP_Y * 480, bg + MAP_Y * 480, 480 * MAP_H * 2);
  scn::palette(env);
  scn::swell(cam, env, now);
  scn::surface(cam, env, now);
  float heave = sinf(now / 2600.0f) * sea::clampf(env.hs * 0.22f * s, 0.6f, 9) * (p.ice ? 0.3f : 1);
  float wl = cam.hz + cam.h * s + heave;
  draw_ship(p.kind, 240, wl, s, L, env.dl, now);
  if (!p.ice || robot(p.kind)) {  // the sea closes over the waterline in front of the hull
    uint16_t foam = px::mix(scn::c_near, px::mix(px::hex(0x39424C), px::hex(0xEAF2F6), env.dl), 0.55f);
    int x0 = 240 - (int) (L * s * 0.5f), x1 = 240 + (int) (L * s * 0.5f);
    for (int x = x0 - 6; x < x1 + 4; x++) {
      int y = (int) (wl + sinf(x * 0.07f + now / 900.0f) * 1.6f);
      px::put(x, y, foam), px::put(x, y + 1, px::mix(foam, scn::c_near, 0.5f));
    }
  }
  uint16_t ink = px::hex(0xF2F5F8), sh = px::mix(scn::c_top, 0x0000, 0.55f);
  sea::txt_sh(12, MAP_Y + 10, kind_words(p.kind), ink, sh, 2);
  int w = sea::tw(p.op, 2);
  if (32 + sea::tw(kind_words(p.kind), 2) + w <= 468) sea::txt_sh(468 - w, MAP_Y + 10, p.op, ink, sh, 2);
  if (*p.mission) {
    char m[40];
    snprintf(m, sizeof m, "%s", p.mission);
    sea::txt_sh(12, MAP_Y + 32, m, C_AMBER, sh, 2);
  }
  px::rect(0, STRIP_Y, 480, 480 - STRIP_Y, C_PANEL), px::hline(0, STRIP_Y, 480, C_RULE);
  sea::txt(12, 391, p.name, kind_colour(p.kind), 3, 456);
  pos_words(p, b, sizeof b);
  w = sea::txt(12, 420, b, C_TXT, 2);
  age_words(p, b, sizeof b, true);
  sea::txt_r(468, 420, b, C_DIM, 2);
  bool any = false;
  for (int k = 0; k < 5; k++) any = any || c[k] != NA;
  if (any) {
    cond_lines(p, b, b2, sizeof b);
    sea::txt(12, 441, b, C_TXT, 2, 344), sea::txt(12, 461, b2, C_TXT, 2, 456);
    sea::txt_r(468, 448, "MODEL: OPEN-METEO", C_FAINT, 1);
  } else {
    sea::txt(12, 450, "CONDITIONS THERE NOT KNOWN YET", C_FAINT, 2);
  }
}

// ---- top line ---------------------------------------------------------------------------------------------------
inline void draw_top() {
  char b[32];
  px::rect(0, 0, 480, MAP_Y - 1, C_PANEL), px::hline(0, MAP_Y - 1, 480, C_RULE);
  if (page == 2) {
    sea::txt(8, 6, sel >= 0 ? "SELECTED VESSEL" : scene_step ? "VESSEL" : "SHIP OF THE HOUR", C_TXT, 2);
    if (env.dl > 0.5f) px::disc(466, 12, 5, px::hex(0xFFD75A));
    else px::disc(466, 12, 5, px::hex(0xC9D4E4)), px::disc(469, 10, 4, C_PANEL);
    sea::txt_r(452, 6, env.dl > 0.5f ? "DAY THERE" : "NIGHT THERE", C_DIM, 2);
    return;
  }
  sea::txt(8, 6, page == 1 ? "RESEARCH FLEET" : VIEW_NAME[view], C_TXT, 2);
  if (!pc_seen) return;
  int n = 0;
  for (int k = 0; k < n_ves; k++) {
    const Vessel &p = ves[order[k]];
    n += page == 1 ? 1 : (shown(p) && p.sx > -50);
  }
  snprintf(b, sizeof b, page == 1 ? "%d REPORTING" : "%d IN VIEW", n);
  sea::txt_r(472, 6, b, C_DIM, 2);
}

// ---- data from the PC ---------------------------------------------------------------------------------------------
inline void take_vessel(std::string *f, int n) {
  if (n < 17) return;
  uint32_t id = sea::hash_str(f[1].c_str());
  int at = -1, free_ = -1;
  for (int i = 0; i < MAXV; i++) {
    if (ves[i].used && ves[i].id == id) at = i;
    if (!ves[i].used && free_ < 0) free_ = i;
  }
  if (at < 0) at = free_;
  if (at < 0) return;
  Vessel &p = ves[at];
  if (!p.used) memset(&p, 0, sizeof p);
  p.used = 1, p.id = id, p.gen = gen, p.nt = 0;
  sea::put_str(p.name, sizeof p.name, f[2]);
  p.kind = f[3].empty() ? 'R' : f[3][0];
  p.lat = atoi(f[4].c_str()) * 1e-4f, p.lon = atoi(f[5].c_str()) * 1e-4f, p.t = strtoul(f[6].c_str(), nullptr, 10);
  p.sog10 = atoi(f[7].c_str()), p.cog = atoi(f[8].c_str()), p.len = atoi(f[9].c_str()), p.ice = f[10] == "1";
  sea::put_str(p.src, sizeof p.src, f[11]), sea::put_str(p.op, sizeof p.op, f[12]), sea::put_str(p.port, sizeof p.port, f[13]);
  sea::put_str(p.purpose, sizeof p.purpose, f[14]), sea::put_str(p.mission, sizeof p.mission, f[15]);
  const char *s = f[16].c_str();
  for (int k = 0; k < 8; k++) {
    p.cond[k] = (*s && *s != ':' && *s != '-') || (*s == '-' && s[1] >= '0' && s[1] <= '9') ? (int16_t) atoi(s) : NA;
    const char *c = strchr(s, ':');
    s = c ? c + 1 : "";
  }
  float p1 = HOME_LAT * DEG, p2 = p.lat * DEG, dl = (p.lon - HOME_LON) * DEG;
  float a = powf(sinf((p2 - p1) / 2), 2) + cosf(p1) * cosf(p2) * powf(sinf(dl / 2), 2);
  p.miles = 3958.8f * 2 * asinf(sqrtf(sea::clampf(a, 0, 1)));
}

inline void take_track(std::string *f, int n) {
  if (n < 3) return;
  uint32_t id = sea::hash_str(f[1].c_str());
  for (int i = 0; i < MAXV; i++) {
    Vessel &p = ves[i];
    if (!p.used || p.id != id) continue;
    p.nt = 0;
    for (const char *s = f[2].c_str(); s && *s && p.nt < TR;) {
      const char *c = strchr(s, ',');
      if (!c) break;
      p.tr[p.nt][0] = atoi(s), p.tr[p.nt][1] = atoi(c + 1), p.nt++;
      s = strchr(c, ';');
      if (s) s++;
    }
    return;
  }
}

inline void take_argo(const std::string &pts) {
  for (const char *s = pts.c_str(); s && *s && n_argo_in < MAXA;) {
    const char *c = strchr(s, ',');
    if (!c) break;
    int lat = atoi(s), lon = atoi(c + 1);
    argo[n_argo_in * 3] = (int8_t) lat, argo[n_argo_in * 3 + 1] = (int8_t) (lon & 255), argo[n_argo_in * 3 + 2] = (int8_t) (lon >> 8);
    n_argo_in++;
    s = strchr(c, ';');
    if (s) s++;
  }
  n_argo = std::max(n_argo, n_argo_in), dirty = true;
}

inline void resort() {
  n_ves = 0;
  for (int i = 0; i < MAXV; i++)
    if (ves[i].used) order[n_ves++] = i;
  for (int i = 1; i < n_ves; i++)
    for (int k = i; k > 0 && ves[order[k]].miles < ves[order[k - 1]].miles; k--) std::swap(order[k], order[k - 1]);
}

inline void update(const std::string &data) {
  if (!ready) return;
  sea::each_line(data, [](std::string *f, int n) {
    if (f[0] == "clock" && n >= 2) {
      sea::set_epoch(strtoul(f[1].c_str(), nullptr, 10));
    } else if (f[0] == "ice" && n >= 3) {
      uint8_t *dst = ice + (f[1] == "S" ? 900 : 0);
      auto hexv = [](char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
      for (size_t i = 0; i + 1 < f[2].size() && i < 1800; i += 2) {
        uint8_t v = (uint8_t) (hexv(f[2][i]) << 4 | hexv(f[2][i + 1]));
        if (dst[i / 2] != v) dst[i / 2] = v, dirty = true;
      }
    } else if ((f[0] == "a0" || f[0] == "a") && n >= 2) {
      if (f[0] == "a0") n_argo_in = 0, n_argo = 0;
      take_argo(f[1]);
    } else if (f[0] == "b") {
      gen++;
    } else if (f[0] == "v") {
      take_vessel(f, n);
    } else if (f[0] == "t") {
      take_track(f, n);
    } else if (f[0] == "e") {
      for (int i = 0; i < MAXV; i++)
        if (ves[i].used && ves[i].gen != gen) {
          ves[i].used = 0;
          if (sel == i) sel = -1;
        }
      resort();
    }
  });
  pc_seen = true, rx_ms = esphome::millis();
}

// ---- touch ----------------------------------------------------------------------------------------------------
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  int x = px::event_x, y = px::event_y, side = e == px::SWIPE_LEFT ? 1 : e == px::SWIPE_RIGHT ? -1 : 0;
  if (e == px::SWIPE_UP) page = std::min(2, page + 1), scene_step = 0;
  else if (e == px::SWIPE_DOWN) page = std::max(0, page - 1), scene_step = 0;
  else if (side && page == 0) view = (view + side + NVIEW) % NVIEW, sel = -1;
  else if (side && page == 1) list_page += side;
  else if (side && page == 2) {
    int at = scene_vessel();  // step on from whatever is shown
    sel = -1, scene_step = 0;
    for (int k = 0; k < n_ves; k++)
      if (order[k] == at) sel = order[((k + side) % n_ves + n_ves) % n_ves];
    sel_ms = esphome::millis();
  } else if (e == px::TAP && page == 1) {
    int k = list_page * ROWS + (y - 44) / 26;
    if (y >= 44 && y < 44 + ROWS * 26 && k < n_ves) sel = order[k], sel_ms = esphome::millis(), page = 0, view = robot(ves[sel].kind) ? 5 : 0;
  } else if (e == px::TAP && page == 0) {
    if (sel >= 0 && y >= card_y && y < card_y + CARD_H) {
      sel = -1;
      return;
    }
    int best = 26 * 26, hit = -1;
    for (int i = 0; i < MAXV; i++) {
      if (!shown(ves[i]) || ves[i].sx < 0) continue;
      int d = (ves[i].sx - x) * (ves[i].sx - x) + (ves[i].sy - y) * (ves[i].sy - y);
      if (d < best) best = d, hit = i;
    }
    sel = hit, sel_ms = esphome::millis();
  } else if (e == px::TAP && page == 2) {
    sel = -1, scene_step = 0;
  }
}

// ---- entry points ------------------------------------------------------------------------------------------------
inline void init() { want_start = true; }

inline void frame() {
  if (!ready) {
    if (!want_start || !px::buf || esphome::millis() < 1500) return;
    bool ok = sea::take(bg, 480 * 480 * 2);
    ok = sea::take(mask, 480 * MAP_H) && ok, ok = sea::take(ves, sizeof(Vessel) * MAXV) && ok;
    ok = sea::take(ice, 1800) && ok, ok = sea::take(argo, MAXA * 3) && ok;
    ready = ok;
    C_PANEL = px::hex(0x070B11), C_RULE = px::hex(0x1C2A38), C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x9AAABB);
    C_FAINT = px::hex(0x5C6E84), C_AMBER = px::hex(0xFFB547), C_SHADOW = px::hex(0x02050A);
    C_WATER = px::hex(0x071523), C_LAND = px::hex(0x1B252D), C_EDGE = px::hex(0x3E5263), C_ICE = px::hex(0x2C4860);
    if (!ready) {
      px::fill(0);
      px::text_center(240, 232, "RESEARCH FLEET", px::hex(0x9AAABB), 2);
      px::present();
      return;
    }
  }
  uint32_t now = esphome::millis();
  handle_touch();
  static int was_page = -1;
  bool entered = was_page != page;
  was_page = page;
  if (sel >= 0 && (!ves[sel].used || (page == 0 && now - sel_ms > 120000))) sel = -1;
  if (rx_ms && now - rx_ms > 1800000) {  // the PC has been gone half an hour: say so rather than age in silence
    pc_seen = false, rx_ms = 0;
  }
  if (page == 2) {
    draw_scene(now);
  } else if (page == 1) {
    static int drawn_key = -1;  // a still page: drawn when something changes, and every ten seconds for the ages
    int k = list_page ^ sel << 5 ^ (int) (rx_ms * 31) ^ (int) (now / 10000) << 12;
    if (k == drawn_key && !entered) return;
    drawn_key = k;
    draw_list();
  } else {
    if (bg_key != view || dirty) bg_key = view, dirty = false, build_bg();
    memcpy(px::buf, bg, 480 * 480 * 2);
    const char *label = "";
    int pick = strip_pick(label);
    draw_vessels(sel >= 0 ? -1 : pick);
    px::rect(0, STRIP_Y + 1, 480, 479 - STRIP_Y, C_PANEL);
    if (sel >= 0) {
      card_y = ves[sel].sy > 480 - CARD_H - 14 && ves[sel].sx >= 0 ? MAP_Y : 480 - CARD_H;
      if (card_y == MAP_Y) draw_strip(pick, label);
      draw_card(ves[sel]);
    } else {
      draw_strip(pick, label);
    }
  }
  draw_top();
  px::present();
}

}  // namespace fleet
