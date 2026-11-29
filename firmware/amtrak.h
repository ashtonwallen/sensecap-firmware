// Amtrak: every Amtrak, VIA Rail and Brightline train running now, on a dark map of the real route network.
// Each train is an arrow pointing along its track, gliding between position reports, coloured by lateness
// (green on time, amber late, red an hour or more). The night side of the continent is shaded by the real
// terminator. Top line: trains running, share on time, clock. Bottom strip: notable trains, one at a time.
// Touch: swipe sideways for NATIONAL / NORTHEAST CORRIDOR / FOLLOW (one long-distance train as a strip map of
// its whole route; swipe up or down for another) / LATEST (the delay table). Tap a train for its card, a
// station for its board, the strip for the train it names, the card to close it.
// Full 480x480 through pixels.h (no LVGL). Data from companion/sensecap/amtrak.py through set_amtrak, in chunks:
//   clock unix utc_offset | b kind | e kind
//   t id num name prov lat lon heading mph late state long_distance orig dest mi_done mi_total day days
//     last_stop last_time near stop|sched|est x3
//   n kind train_id title detail right | s code time late kind name num place
//   r train_id seq name mi sched actual state late
// Geometry: amtrak_map.h (written by `python -m sensecap.amtrak --make-map`).
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "esp_heap_caps.h"
#include "amtrak_map.h"

namespace amtrak {

static_assert(px::W == 480 && px::SCALE == 1, "amtrak.h must be included before pixels.h");

static const int TOP = 26, STRIP_Y = 384, CARD_Y = 236, MAP_H = STRIP_Y - TOP;
static const int MAXT = 320, MAXN = 8, MAXLD = 44, MAXRS = 46, BROWS = 6, GLIDE_MS = 60000, ONTIME = 10;
static const int NMAJ = sizeof(MAJOR) / sizeof(MAJOR[0]);
static const float D2R = 0.01745329f;

inline uint16_t C_TXT, C_DIM, C_FAINT, C_PANEL, C_RULE, C_SHADOW, C_AMBER, C_RED, C_OK, C_STN, C_NONE;
inline uint16_t C_GROUND[2][16], C_COAST[16], C_BORDER, C_TRACK[3];

struct Train {
  char id[15], num[7], name[23], orig[19], dest[19], last[17], last_time[8], near[26];
  char nx[3][17], nsch[3][8], nest[3][8];
  uint8_t used, prov, pre, ld, day, days, nn, has_late;
  int16_t late, mph, gen, done, total, sx, sy;
  float x, y, fx, fy, dx, dy, ang;   // map position: latest fix, where the glide began, shown now; screen heading
  uint32_t upd_ms;
};
struct Note { char kind[28], id[15], title[30], detail[34], right[24]; };
struct BRow { char time[8], name[23], num[7], place[19]; int16_t late; uint8_t used, has_late, kind; };
struct RStop { char name[16], sch[8], act[8]; int16_t mi, late; uint8_t state, has_late; };
struct Route { char id[15]; uint8_t n; RStop st[MAXRS]; };

inline Train *trains = nullptr;
inline Note *notes = nullptr, *notes_in = nullptr;
inline BRow *boards = nullptr, *boards_in = nullptr;   // [NMAJ][BROWS]
inline Route *routes = nullptr, *routes_in = nullptr;
inline uint16_t *bg = nullptr;
inline int n_notes = 0, n_notes_in = 0, n_routes = 0, n_routes_in = 0;
inline bool ready = false, want_start = false, bg_dirty = true;
inline int view = 0, follow = 0, sel_train = -1, sel_stop = -1, note_train = -1;
inline char cur_kind = 0, follow_id[15] = "";
inline int16_t tgen = 0;
inline uint32_t epoch = 0, clock_ms = 0, rx_ms = 0, bg_ms = 0, follow_ms = 0, hold_ms = 0;
inline int tz = 0;
static const char *const VIEW_NAME[4] = {"NATIONAL", "NORTHEAST CORRIDOR", "FOLLOW", "LATEST"};

// ---- helpers ----------------------------------------------------------------------------------------
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline uint32_t now_s() { return epoch ? epoch + (esphome::millis() - clock_ms) / 1000 : 0; }
inline void albers(float lat, float lon, float &x, float &y) {
  float rho = sqrtf(std::max(0.0f, ALB_C - 2 * ALB_N * sinf(lat * D2R))) / ALB_N, th = ALB_N * (lon * D2R - ALB_L0);
  x = rho * sinf(th), y = ALB_R0 - rho * cosf(th);
}
inline void proj(float x, float y, float &sx, float &sy) {
  const MapView &m = MAPVIEW[view & 1];
  sx = m.ox + x * m.k, sy = m.oy - y * m.k;
}
inline void unproj(float sx, float sy, float &lat, float &lon) {
  const MapView &m = MAPVIEW[view & 1];
  float x = (sx - m.ox) / m.k, y = ALB_R0 - (m.oy - sy) / m.k, rho = hypotf(x, y);
  lat = asinf(clampf((ALB_C - rho * rho * ALB_N * ALB_N) / (2 * ALB_N), -1, 1)) / D2R;
  lon = (ALB_L0 + atan2f(x, y) / ALB_N) / D2R;
}
inline void tri(float ax, float ay, float bx, float by, float cx, float cy, uint16_t c) {
  int x0 = std::max(0, (int) floorf(std::min({ax, bx, cx}))), x1 = std::min(px::W - 1, (int) ceilf(std::max({ax, bx, cx})));
  int y0 = std::max(0, (int) floorf(std::min({ay, by, cy}))), y1 = std::min(px::H - 1, (int) ceilf(std::max({ay, by, cy})));
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float qx = x + 0.5f, qy = y + 0.5f;
      float w0 = (bx - ax) * (qy - ay) - (by - ay) * (qx - ax);
      float w1 = (cx - bx) * (qy - by) - (cy - by) * (qx - bx);
      float w2 = (ax - cx) * (qy - cy) - (ay - cy) * (qx - cx);
      if ((w0 >= 0 && w1 >= 0 && w2 >= 0) || (w0 <= 0 && w1 <= 0 && w2 <= 0)) px::buf[y * px::W + x] = c;
    }
}
inline void ring(int cx, int cy, int r, uint16_t c) {
  for (int a = 0; a < 64; a++) px::put(cx + lroundf(cosf(a * 0.09817f) * r), cy + lroundf(sinf(a * 0.09817f) * r), c);
}
inline void darken(int x, int y, int w, int h) {
  int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(px::W, x + w), y1 = std::min(px::H, y + h);
  for (int j = y0; j < y1; j++)
    for (int i = x0; i < x1; i++) px::buf[j * px::W + i] = px::quarter(px::buf[j * px::W + i]);
}
// one line of text that never runs past max_px: cut with "..." when too long
inline int txt(int x, int y, const char *s, uint16_t c, int sc, int max_px = 480) {
  char b[80];
  int room = std::max(0, std::min(max_px, 480 - x)) / (6 * sc), n = (int) strlen(s);
  if (n > room) {
    if (room < 4) return 0;
    snprintf(b, sizeof b, "%.*s...", std::min(room - 3, 70), s);
    s = b;
  }
  px::text(x, y, s, c, sc);
  return (int) strlen(s) * 6 * sc;
}
inline void txt_r(int xr, int y, const char *s, uint16_t c, int sc) { px::text(xr - px::text_width(s, sc), y, s, c, sc); }
inline void txt_sh(int x, int y, const char *s, uint16_t c, int sc) {
  px::text(x + 1, y + 1, s, C_SHADOW, sc);
  px::text(x, y, s, c, sc);
}
inline void put_str(char *dst, size_t cap, const std::string &s) {
  size_t n = std::min(cap - 1, s.size());
  memcpy(dst, s.data(), n);
  dst[n] = 0;
}
inline uint16_t late_col(const Train &t) {
  if (t.pre || !t.has_late) return C_NONE;
  return t.late >= 60 ? C_RED : t.late >= ONTIME ? C_AMBER : C_OK;
}
inline void late_text(int late, bool has, char *b, size_t n, bool brief = false) {
  if (!has) snprintf(b, n, brief ? "" : "NO ESTIMATE");
  else if (late < ONTIME) snprintf(b, n, brief ? "" : "ON TIME");
  else if (late < 60) snprintf(b, n, brief ? "+%d" : "%d MIN LATE", late);
  else snprintf(b, n, brief ? "+%dH%02d" : "%d H %02d M LATE", late / 60, late % 60);
}
inline int find_train(const char *id) {
  for (int i = 0; i < MAXT; i++)
    if (trains[i].used && !strcmp(trains[i].id, id)) return i;
  return -1;
}
inline int find_major(const std::string &code) {
  for (int i = 0; i < NMAJ; i++)
    if (code == MAJOR[i].code) return i;
  return -1;
}

// ---- data from the PC -------------------------------------------------------------------------------------
inline void place(Train &t, uint32_t now) {
  float e = clampf((float) (now - t.upd_ms) / GLIDE_MS, 0, 1);
  t.dx = t.fx + (t.x - t.fx) * e, t.dy = t.fy + (t.y - t.fy) * e;
}

inline void take_train(std::string *f, int n) {
  if (n < 21) return;
  int slot = -1, spare = -1;
  for (int i = 0; i < MAXT; i++) {
    if (trains[i].used && f[1] == trains[i].id) { slot = i; break; }
    if (!trains[i].used && spare < 0) spare = i;
  }
  bool fresh = slot < 0;
  if (fresh) slot = spare;
  if (slot < 0) return;
  Train &t = trains[slot];
  uint32_t now = esphome::millis();
  if (fresh) {
    memset(&t, 0, sizeof t);
    t.used = 1;
    put_str(t.id, sizeof t.id, f[1]);
  }
  put_str(t.num, sizeof t.num, f[2]), put_str(t.name, sizeof t.name, f[3]);
  t.prov = f[4] == "V" ? 1 : f[4] == "B" ? 2 : 0;
  float lat = strtof(f[5].c_str(), nullptr), lon = strtof(f[6].c_str(), nullptr), x, y;
  albers(lat, lon, x, y);
  t.ang = (strtof(f[7].c_str(), nullptr) - ALB_N * (lon - ALB_L0 / D2R)) * D2R;   // true heading less the map's convergence
  t.mph = atoi(f[8].c_str()), t.has_late = !f[9].empty(), t.late = atoi(f[9].c_str());
  t.pre = f[10] == "P", t.ld = f[11] == "1", t.gen = tgen;
  put_str(t.orig, sizeof t.orig, f[12]), put_str(t.dest, sizeof t.dest, f[13]);
  t.done = atoi(f[14].c_str()), t.total = atoi(f[15].c_str()), t.day = atoi(f[16].c_str()), t.days = atoi(f[17].c_str());
  put_str(t.last, sizeof t.last, f[18]), put_str(t.last_time, sizeof t.last_time, f[19]), put_str(t.near, sizeof t.near, f[20]);
  t.nn = 0;
  for (int k = 21; k < n && t.nn < 3; k++) {
    size_t a = f[k].find('|'), b = a == std::string::npos ? a : f[k].find('|', a + 1);
    if (b == std::string::npos) continue;
    put_str(t.nx[t.nn], 17, f[k].substr(0, a)), put_str(t.nsch[t.nn], 8, f[k].substr(a + 1, b - a - 1));
    put_str(t.nest[t.nn], 8, f[k].substr(b + 1)), t.nn++;
  }
  if (fresh) {
    t.x = t.fx = t.dx = x, t.y = t.fy = t.dy = y, t.upd_ms = now - GLIDE_MS;
    return;
  }
  if (fabsf(x - t.x) < 1e-6f && fabsf(y - t.y) < 1e-6f) return;  // same fix as before
  place(t, now);
  bool jump = hypotf(x - t.dx, y - t.dy) > 0.03f;                   // about 120 miles: not a glide
  t.fx = jump ? x : t.dx, t.fy = jump ? y : t.dy, t.x = x, t.y = y, t.upd_ms = now;
}

inline void take_route(std::string *f, int n) {
  if (n < 9) return;
  Route *r = n_routes_in ? routes_in + n_routes_in - 1 : nullptr;
  if (!r || f[1] != r->id) {
    if (n_routes_in >= MAXLD) return;
    r = routes_in + n_routes_in++;
    memset(r, 0, sizeof *r);
    put_str(r->id, sizeof r->id, f[1]);
  }
  if (r->n >= MAXRS) return;
  RStop &s = r->st[r->n++];
  put_str(s.name, sizeof s.name, f[3]), put_str(s.sch, sizeof s.sch, f[5]), put_str(s.act, sizeof s.act, f[6]);
  s.mi = atoi(f[4].c_str()), s.state = f[7].empty() ? 'E' : f[7][0], s.has_late = !f[8].empty(), s.late = atoi(f[8].c_str());
}

inline void update(const std::string &data) {
  if (!ready) return;
  std::string f[26];
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 26);
    pos = end + 1;
    if (f[0] == "clock" && n >= 3) {
      bool first = !epoch;
      epoch = strtoul(f[1].c_str(), nullptr, 10), tz = atoi(f[2].c_str()), clock_ms = esphome::millis();
      if (first) bg_dirty = true;
    } else if (f[0] == "b" && n >= 2 && !f[1].empty()) {
      cur_kind = f[1][0];
      if (cur_kind == 't') tgen++;
      if (cur_kind == 'n') n_notes_in = 0;
      if (cur_kind == 'r') n_routes_in = 0;
      if (cur_kind == 's') memset(boards_in, 0, sizeof(BRow) * NMAJ * BROWS);
    } else if (f[0] == "e" && n >= 2 && !f[1].empty() && f[1][0] == cur_kind) {
      if (cur_kind == 't') {
        for (int i = 0; i < MAXT; i++)
          if (trains[i].used && trains[i].gen != tgen) {
            trains[i].used = 0;
            if (sel_train == i) sel_train = -1;
          }
        rx_ms = esphome::millis();
      } else if (cur_kind == 'n') {
        std::swap(notes, notes_in), n_notes = n_notes_in;
      } else if (cur_kind == 's') {
        std::swap(boards, boards_in);
      } else if (cur_kind == 'r') {
        std::swap(routes, routes_in), n_routes = n_routes_in;
        for (int i = 0; i < n_routes; i++)
          if (!strcmp(routes[i].id, follow_id)) follow = i;
        if (follow >= n_routes) follow = 0;
      }
      cur_kind = 0;
    } else if (f[0] == "t" && cur_kind == 't') take_train(f, n);
    else if (f[0] == "r" && cur_kind == 'r') take_route(f, n);
    else if (f[0] == "n" && cur_kind == 'n' && n >= 6 && n_notes_in < MAXN) {
      Note &q = notes_in[n_notes_in++];
      put_str(q.kind, sizeof q.kind, f[1]), put_str(q.id, sizeof q.id, f[2]), put_str(q.title, sizeof q.title, f[3]);
      put_str(q.detail, sizeof q.detail, f[4]), put_str(q.right, sizeof q.right, f[5]);
    } else if (f[0] == "s" && cur_kind == 's' && n >= 8) {
      int m = find_major(f[1]);
      if (m < 0) continue;
      BRow *b = boards_in + m * BROWS;
      for (int i = 0; i < BROWS; i++)
        if (!b[i].used) {
          b[i].used = 1, b[i].has_late = !f[3].empty(), b[i].late = atoi(f[3].c_str()), b[i].kind = f[4].empty() ? 'D' : f[4][0];
          put_str(b[i].time, 8, f[2]), put_str(b[i].name, 23, f[5]), put_str(b[i].num, 7, f[6]), put_str(b[i].place, 19, f[7]);
          break;
        }
    }
  }
}

// ---- background: land, night, borders, tracks, stations -------------------------------------------------------
struct Box {
  int x, y, w, h;
  bool hits(const Box &o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
};
inline Box map_boxes[120];   // station dots and names on the map: train names keep clear of them
inline int n_map_boxes = 0;

// where the sun is overhead now (degrees)
inline void subsolar(float &lat, float &lon) {
  double n = (double) now_s() / 86400.0 - 10957.5;
  float g = (float) fmod(357.528 + 0.9856003 * n, 360.0) * D2R;
  float lam = ((float) fmod(280.46 + 0.9856474 * n, 360.0) + 1.915f * sinf(g) + 0.02f * sinf(2 * g)) * D2R, eps = 23.439f * D2R;
  lat = asinf(sinf(eps) * sinf(lam)) / D2R;
  float ra = atan2f(cosf(eps) * sinf(lam), cosf(lam)) / D2R;
  lon = (float) fmod(ra - fmod(280.46061837 + 360.98564736629 * n, 360.0) + 720.0, 360.0);
  if (lon > 180) lon -= 360;
}

inline void polyline(const int16_t (*pt)[2], const MapRun &r, uint16_t c, int w) {
  for (int i = r.first; i < r.first + r.count - 1; i++) {
    int x0 = pt[i][0] >> 3, y0 = pt[i][1] >> 3, x1 = pt[i + 1][0] >> 3, y1 = pt[i + 1][1] >> 3;
    if (std::max(y0, y1) < TOP || std::min(y0, y1) >= STRIP_Y) continue;
    for (int a = 0; a < w; a++)
      for (int b = 0; b < w; b++) px::line(x0 + a, y0 + b, x1 + a, y1 + b, c);
  }
}

inline void build_bg() {
  bg_dirty = false, bg_ms = esphome::millis();
  int v = view & 1;
  const uint8_t *land = v ? LAND1 : LAND0;
  uint16_t *save = px::buf;
  px::buf = bg;
  // how dark each 16 px grid node is: 0 day .. 15 night, from the sun's height there
  static float dark[24][32];
  float slat = 0, slon = 0;
  bool sun = epoch != 0;
  if (sun) subsolar(slat, slon);
  for (int gy = 0; gy < 24; gy++)
    for (int gx = 0; gx < 32; gx++) {
      float lat, lon;
      unproj(gx * 16, TOP + gy * 16, lat, lon);
      float sh = sinf(lat * D2R) * sinf(slat * D2R) + cosf(lat * D2R) * cosf(slat * D2R) * cosf((lon - slon) * D2R);
      dark[gy][gx] = sun ? clampf((0.035f - sh) / 0.21f, 0, 1) * 15 : 0;   // sun 2 degrees up .. 10 degrees down
    }
  static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  auto is_land = [&](int x, int y) {
    if (x < 0 || x > 479 || y < TOP || y >= STRIP_Y) return false;
    return (bool) ((land[(y - TOP) * 60 + (x >> 3)] >> (x & 7)) & 1);
  };
  for (int y = TOP; y < STRIP_Y; y++) {
    int gy = (y - TOP) >> 4;
    float fy = ((y - TOP) & 15) / 16.0f;
    for (int x = 0; x < 480; x++) {
      int gx = x >> 4;
      float fx = (x & 15) / 16.0f;
      float d = (dark[gy][gx] * (1 - fx) + dark[gy][gx + 1] * fx) * (1 - fy) + (dark[gy + 1][gx] * (1 - fx) + dark[gy + 1][gx + 1] * fx) * fy;
      int lv = std::min(15, (int) (d + bayer[y & 3][x & 3] / 16.0f));
      bool l = is_land(x, y);
      bool edge = l && !(is_land(x - 1, y) && is_land(x + 1, y) && is_land(x, y - 1) && is_land(x, y + 1));
      bg[y * 480 + x] = edge ? C_COAST[lv] : C_GROUND[l][lv];
    }
  }
  const MapRun *br = v ? BORDER1_RUN : BORDER0_RUN, *tr = v ? TRACK1_RUN : TRACK0_RUN;
  int nb = v ? sizeof(BORDER1_RUN) / sizeof(MapRun) : sizeof(BORDER0_RUN) / sizeof(MapRun);
  int nt = v ? sizeof(TRACK1_RUN) / sizeof(MapRun) : sizeof(TRACK0_RUN) / sizeof(MapRun);
  for (int i = 0; i < nb; i++) polyline(v ? BORDER1_PT : BORDER0_PT, br[i], C_BORDER, 1);
  for (int i = 0; i < nt; i++) polyline(v ? TRACK1_PT : TRACK0_PT, tr[i], C_TRACK[tr[i].kind], v ? 2 : 1);
  // stations, then their names where they touch nothing
  Box *taken = map_boxes;
  int &ntk = n_map_boxes;
  ntk = 0;
  int bit = v ? 2 : 1;
  for (int i = 0; i < NMAJ; i++) {
    if (!(MAJOR[i].where & bit)) continue;
    float x, y, sx, sy;
    albers(MAJOR[i].lat, MAJOR[i].lon, x, y), proj(x, y, sx, sy);
    if (sx < 4 || sx > 476 || sy < TOP + 4 || sy > STRIP_Y - 4) continue;
    px::disc((int) sx, (int) sy, 3, C_SHADOW), px::disc((int) sx, (int) sy, 2, C_STN);
    taken[ntk++] = {(int) sx - 4, (int) sy - 4, 9, 9};
  }
  taken[ntk++] = {0, STRIP_Y - 16, 480, 16};
  for (int i = 0; i < NMAJ && ntk < 118; i++) {
    if (!(MAJOR[i].where & bit)) continue;
    float x, y, fx, fy;
    albers(MAJOR[i].lat, MAJOR[i].lon, x, y), proj(x, y, fx, fy);
    int sx = (int) fx, sy = (int) fy;
    if (sx < 4 || sx > 476 || sy < TOP + 4 || sy > STRIP_Y - 4) continue;
    int w = px::text_width(MAJOR[i].name, 1) + 2, h = 9, g = 6;
    Box cand[6] = {{sx + g, sy - 4, w, h}, {sx - g - w, sy - 4, w, h}, {sx - w / 2, sy - g - h, w, h},
                   {sx - w / 2, sy + g, w, h}, {sx + g - 2, sy - g - h + 3, w, h}, {sx + g - 2, sy + g - 3, w, h}};
    for (auto &b : cand) {
      if (b.x < 2 || b.y < TOP + 2 || b.x + b.w > 478 || b.y + b.h > STRIP_Y - 2) continue;
      bool clash = false;
      for (int k = 0; k < ntk && !clash; k++) clash = b.hits(taken[k]);
      if (clash) continue;
      taken[ntk++] = b;
      txt_sh(b.x + 1, b.y + 1, MAJOR[i].name, C_DIM, 1);
      break;
    }
  }
  // bottom edge of the map: view name, and what the colours mean
  darken(0, STRIP_Y - 15, 480, 15);
  px::text(8, STRIP_Y - 11, VIEW_NAME[v], C_DIM, 1);
  static const char *const key[3] = {"ON TIME", "LATE", "1 H OR MORE"};
  int x = 472;
  for (int k = 2; k >= 0; k--) {
    x -= px::text_width(key[k], 1);
    px::text(x, STRIP_Y - 11, key[k], C_FAINT, 1);
    px::rect(x - 10, STRIP_Y - 11, 7, 7, k == 0 ? C_OK : k == 1 ? C_AMBER : C_RED);
    x -= 22;
  }
  px::buf = save;
}

// ---- trains --------------------------------------------------------------------------------------------------
inline void draw_arrow(float sx, float sy, float ang, float L, float Wd, uint16_t c, uint16_t edge) {
  float fx = sinf(ang), fy = -cosf(ang), rx = -fy, ry = fx;  // screen forward and right
  for (int pass = 0; pass < 2; pass++) {
    float l = L + (pass ? 0 : 1.4f), w = Wd + (pass ? 0 : 1.4f), nose = l + (pass ? 0 : 0.8f), sh = l - w * 1.9f;
    uint16_t col = pass ? c : edge;
    float ax = sx + fx * nose, ay = sy + fy * nose;
    float bx = sx + fx * sh + rx * w, by = sy + fy * sh + ry * w, cx = sx + fx * sh - rx * w, cy = sy + fy * sh - ry * w;
    float dx = sx - fx * l + rx * w, dy = sy - fy * l + ry * w, ex = sx - fx * l - rx * w, ey = sy - fy * l - ry * w;
    tri(ax, ay, bx, by, cx, cy, col);
    tri(bx, by, cx, cy, dx, dy, col);
    tri(cx, cy, dx, dy, ex, ey, col);
  }
}

inline int rank(const Train &t) { return t.pre ? 0 : !t.has_late || t.late < ONTIME ? 1 : t.late < 60 ? 2 : 3; }

inline void draw_trains(uint32_t now) {
  bool stale = rx_ms && now - rx_ms > 300000;
  float L = view ? 6.5f : 4.6f, Wd = view ? 3.0f : 2.3f;
  for (int i = 0; i < MAXT; i++) {
    Train &t = trains[i];
    if (!t.used) continue;
    place(t, now);
    float sx, sy;
    proj(t.dx, t.dy, sx, sy);
    bool on = sx > -8 && sx < 488 && sy > TOP + 2 && sy < STRIP_Y - 4;
    t.sx = on ? (int16_t) sx : -999, t.sy = on ? (int16_t) sy : -999;
  }
  for (int pass = 0; pass < 5; pass++)   // waiting trains first, the latest on top, the chosen one last
    for (int i = 0; i < MAXT; i++) {
      Train &t = trains[i];
      if (!t.used || t.sx == -999) continue;
      bool sel = i == sel_train;
      if (sel != (pass == 4) || (!sel && rank(t) != pass)) continue;
      float sx, sy;
      proj(t.dx, t.dy, sx, sy);
      uint16_t c = late_col(t);
      if (stale) c = px::mix(C_GROUND[1][8], c, 0.45f);
      if (sel) ring(t.sx, t.sy, 13, C_TXT), ring(t.sx, t.sy, 14, C_TXT);
      else if (i == note_train && sel_train < 0 && sel_stop < 0) ring(t.sx, t.sy, 11, C_DIM);
      if (t.pre) px::disc((int) sx, (int) sy, view ? 3 : 2, C_SHADOW), px::disc((int) sx, (int) sy, view ? 2 : 1, c);
      else draw_arrow(sx, sy, t.ang, L, Wd, c, C_SHADOW);
    }
  // names: the long-distance trains on the national map, the late ones on the corridor; latest first
  static Box taken[200];
  int nt = n_map_boxes;
  memcpy(taken, map_boxes, sizeof(Box) * nt);
  for (int i = 0; i < MAXT && nt < 150; i++)
    if (trains[i].used && trains[i].sx != -999 && (trains[i].ld || view)) taken[nt++] = {trains[i].sx - 6, trains[i].sy - 6, 13, 13};
  for (int pass = 3; pass >= 1; pass--)
    for (int i = 0; i < MAXT && nt < 198; i++) {
      Train &t = trains[i];
      if (!t.used || t.sx == -999 || t.pre || rank(t) != pass) continue;
      if (!(i == sel_train || (view == 0 ? t.ld : t.late >= 30 && t.has_late))) continue;
      char b[40], lt[12];
      late_text(t.late, t.has_late, lt, sizeof lt, true);
      if (view == 0) snprintf(b, sizeof b, "%s", t.name);
      else snprintf(b, sizeof b, "%s %s", t.num, lt);
      int w = px::text_width(b, 1) + 6, h = 11;
      Box cand[4] = {{t.sx + 9, t.sy - 5, w, h}, {t.sx - 9 - w, t.sy - 5, w, h}, {t.sx - w / 2, t.sy - 19, w, h},
                     {t.sx - w / 2, t.sy + 9, w, h}};
      for (auto &bx : cand) {
        if (bx.x < 0 || bx.y < TOP || bx.x + bx.w > 480 || bx.y + bx.h > STRIP_Y - 15) continue;
        bool clash = false;
        for (int k = 0; k < nt && !clash; k++) clash = bx.hits(taken[k]) && !(taken[k].x == t.sx - 6 && taken[k].y == t.sy - 6);
        if (clash) continue;
        taken[nt++] = bx;
        darken(bx.x, bx.y, bx.w, bx.h);
        px::text(bx.x + 3, bx.y + 2, b, px::mix(late_col(t), C_TXT, 0.35f), 1);
        break;
      }
    }
  if (sel_stop >= 0) {
    float x, y, sx, sy;
    albers(MAJOR[sel_stop].lat, MAJOR[sel_stop].lon, x, y), proj(x, y, sx, sy);
    ring((int) sx, (int) sy, 9, C_TXT), ring((int) sx, (int) sy, 10, C_TXT);
  }
}

// ---- top line -------------------------------------------------------------------------------------------------
inline void draw_top(uint32_t now) {
  px::rect(0, 0, 480, TOP, C_PANEL);
  px::hline(0, TOP - 1, 480, C_RULE);
  int total = 0, known = 0, ok = 0;
  for (int i = 0; i < MAXT; i++) {
    if (!trains[i].used || trains[i].pre) continue;
    total++;
    if (trains[i].has_late) known++, ok += trains[i].late < ONTIME;
  }
  char b[40];
  int xr = 474, x = 8;
  if (epoch) {
    uint32_t local = now_s() + tz;
    int h = (local / 3600) % 24, m = (local / 60) % 60;
    snprintf(b, sizeof b, "%d:%02d", h % 12 == 0 ? 12 : h % 12, m);
    txt_r(xr, 6, b, C_DIM, 2);
    xr -= px::text_width(b, 2) + 14;
  }
  if (!rx_ms) {
    px::text(x, 6, "WAITING FOR PC", C_DIM, 2);
    return;
  }
  if (now - rx_ms > 300000) {
    px::text(x, 6, "NO DATA", C_RED, 2);
    return;
  }
  snprintf(b, sizeof b, "%d", total);
  px::text(x, 6, b, C_TXT, 2), x += px::text_width(b, 2) + 8;
  px::text(x, 6, "TRAINS", C_DIM, 2), x += 6 * 12 + 16;
  if (known) {
    snprintf(b, sizeof b, "%d%%", (ok * 100 + known / 2) / known);
    px::text(x, 6, b, C_OK, 2), x += px::text_width(b, 2) + 8;
    if (x + 7 * 12 < xr) px::text(x, 6, "ON TIME", C_DIM, 2);
  }
}

// ---- bottom strip: one notable train at a time -------------------------------------------------------------------
inline uint16_t word_col(const char *s) {
  if (strstr(s, "LATE")) return strstr(s, " H ") ? C_RED : C_AMBER;
  return C_OK;
}
inline int cur_note(uint32_t now) { return n_notes ? (now / 7000) % n_notes : -1; }

inline void draw_strip(uint32_t now) {
  px::rect(0, STRIP_Y, 480, 480 - STRIP_Y, C_PANEL);
  px::hline(0, STRIP_Y, 480, C_RULE);
  int k = cur_note(now);
  note_train = -1;
  if (k < 0) {
    if (rx_ms) px::text(10, STRIP_Y + 34, "NO TRAINS RUNNING", C_FAINT, 2);
    return;
  }
  const Note &q = notes[k];
  note_train = find_train(q.id);
  px::text(10, STRIP_Y + 8, q.kind, C_FAINT, 1);
  for (int i = 0; i < n_notes; i++) px::rect(470 - (n_notes - i) * 9, STRIP_Y + 9, 5, 5, i == k ? C_DIM : C_RULE);
  uint16_t c = note_train >= 0 ? px::mix(late_col(trains[note_train]), C_TXT, 0.3f) : C_TXT;
  txt(10, STRIP_Y + 24, q.title, c, 3, 462);
  int w = txt(10, STRIP_Y + 60, q.right, word_col(q.right), 2, 462);
  if (w && 10 + w + 20 < 440) txt(10 + w + 20, STRIP_Y + 60, q.detail, C_DIM, 2, 470 - (10 + w + 20));
}

// ---- cards ----------------------------------------------------------------------------------------------------
inline void card_frame(uint16_t accent, const char *title, const char *right) {
  px::rect(0, CARD_Y, 480, 480 - CARD_Y, C_PANEL);
  px::hline(0, CARD_Y, 480, C_RULE);
  px::rect(0, CARD_Y + 1, 480, 3, accent);
  int rw = right && right[0] ? px::text_width(right, 2) + 14 : 0;
  txt(10, CARD_Y + 14, title, C_TXT, 3, 470 - 10 - rw);
  if (rw) txt_r(470, CARD_Y + 20, right, C_DIM, 2);
}

inline void draw_train_card(const Train &t) {
  char b[64], c[32];
  uint16_t lc = late_col(t);
  static const char *const prov[3] = {"AMTRAK", "VIA", "BRIGHTLINE"};
  snprintf(b, sizeof b, "%s %s", prov[t.prov], t.num);
  card_frame(lc, t.name, b);
  int y = CARD_Y + 46;
  snprintf(b, sizeof b, "%s > %s", t.orig, t.dest);
  txt(10, y, b, C_TXT, 2, 460), y += 24;
  if (t.pre) snprintf(b, sizeof b, "NOT LEFT YET");
  else late_text(t.late, t.has_late, b, sizeof b);
  int w = txt(10, y, b, lc, 2, 300);
  c[0] = 0;
  if (!t.pre) snprintf(c, sizeof c, "%d MPH", t.mph);
  if (c[0]) w += 18, w += txt(10 + w, y, c, C_DIM, 2, 200);
  if (t.days > 1) snprintf(c, sizeof c, "DAY %d OF %d", t.day, t.days), txt_r(470, y, c, C_DIM, 2);
  y += 26;
  px::rect(10, y, 460, 7, C_RULE);                                       // how far along
  int done = t.total > 0 ? (int) (458.0f * clampf((float) t.done / t.total, 0, 1)) : 0;
  px::rect(11, y + 1, done, 5, lc);
  px::rect(11 + done - 1, y - 2, 3, 11, C_TXT);
  y += 14;
  snprintf(b, sizeof b, "%d OF %d MILES", t.done, t.total);
  txt(10, y, b, C_DIM, 2, 240);
  if (t.last[0]) {
    snprintf(b, sizeof b, "LEFT %s %s", t.last, t.last_time);
    int room = 470 - 240;
    if (px::text_width(b, 1) > room) snprintf(b, sizeof b, "%s %s", t.last, t.last_time);
    txt_r(470, y + 4, b, C_DIM, 1);
  }
  y += 28;
  px::text(10, y, "NEXT STOPS", C_FAINT, 1), txt_r(362, y, "SCHEDULED", C_FAINT, 1), txt_r(470, y, "EXPECTED", C_FAINT, 1);
  y += 13;
  for (int k = 0; k < t.nn; k++, y += 23) {
    txt(10, y, t.nx[k], C_TXT, 2, 270);
    txt_r(362, y, t.nsch[k], C_DIM, 2);
    txt_r(470, y, t.nest[k][0] ? t.nest[k] : "-", strcmp(t.nsch[k], t.nest[k]) && t.nest[k][0] ? lc : C_DIM, 2);
  }
  if (!t.nn) txt(10, y, "LAST STOP REACHED", C_DIM, 2);
}

inline void draw_stop_card(int st) {
  card_frame(C_STN, MAJOR[st].name, "BOARD");
  const BRow *b = boards + st * BROWS;
  int y = CARD_Y + 50, shown = 0;
  for (int i = 0; i < BROWS; i++, y += 31) {
    if (!b[i].used) break;
    shown++;
    char s[48], lt[16];
    txt_r(86, y, b[i].time, C_TXT, 2);
    snprintf(s, sizeof s, "%s %s", b[i].kind == 'A' ? "FROM" : "TO", b[i].place);
    txt(98, y, s, C_TXT, 2, 250);
    snprintf(s, sizeof s, "%s %s", b[i].name, b[i].num);
    txt(98, y + 17, s, C_FAINT, 1, 250);
    late_text(b[i].late, b[i].has_late, lt, sizeof lt, true);
    bool late = b[i].has_late && b[i].late >= ONTIME;
    txt_r(470, y, late ? lt : b[i].has_late ? "ON TIME" : "", late ? (b[i].late >= 60 ? C_RED : C_AMBER) : C_OK, 2);
  }
  if (!shown) txt(10, y, "NO TRAINS DUE", C_DIM, 2);
}

// ---- follow: one long-distance train as a strip map of its whole route ------------------------------------------
inline void draw_follow(uint32_t now) {
  px::rect(0, TOP, 480, 480 - TOP, C_GROUND[0][15]);
  if (!n_routes) {
    px::text(10, TOP + 14, rx_ms ? "NO LONG-DISTANCE TRAINS" : "FOLLOW", C_DIM, 2);
    return;
  }
  if (hold_ms && now - hold_ms > 120000) hold_ms = 0;
  if (!hold_ms && sel_train < 0 && now - follow_ms > 20000) follow = (follow + 1) % n_routes, follow_ms = now;
  const Route &r = routes[follow];
  memcpy(follow_id, r.id, sizeof follow_id);
  int ti = find_train(r.id);
  char b[64];
  uint16_t lc = ti >= 0 ? late_col(trains[ti]) : C_NONE;
  snprintf(b, sizeof b, "%d/%d", follow + 1, n_routes);
  txt_r(472, TOP + 14, b, C_FAINT, 2);
  if (ti >= 0) {
    const Train &t = trains[ti];
    snprintf(b, sizeof b, "%s %s", t.name, t.num);
    txt(10, TOP + 9, b, px::mix(lc, C_TXT, 0.3f), 3, 400);
    if (t.pre) snprintf(b, sizeof b, "NOT LEFT YET");
    else late_text(t.late, t.has_late, b, sizeof b);
    int w = txt(10, TOP + 38, b, lc, 2, 240);
    snprintf(b, sizeof b, "DAY %d OF %d   %d MPH", t.day, t.days, t.mph);
    txt(10 + w + 18, TOP + 38, b, C_DIM, 2, 460 - w - 18);
  } else txt(10, TOP + 9, r.id, C_DIM, 3, 400);
  int n = r.n, cols = n > 23 ? 2 : 1, per = (n + cols - 1) / cols;
  int y0 = TOP + 70, y1 = 468, colw = 480 / cols;
  float pitch = per > 1 ? (float) (y1 - y0) / (per - 1) : 0;
  int sc = cols == 1 && pitch >= 20 ? 2 : 1;
  float mi = ti >= 0 ? trains[ti].done : -1;
  auto spot = [&](int i, int &x, int &y) { x = (i / per) * colw + 16, y = y0 + lroundf((i % per) * pitch); };
  for (int i = 0; i < n; i++) {
    const RStop &s = r.st[i];
    int x, y, x2, y2;
    spot(i, x, y);
    bool passed = s.state == 'D';
    if (i + 1 < n && (i + 1) % per) {
      spot(i + 1, x2, y2);
      px::rect(x - 1, y, 3, y2 - y, r.st[i + 1].state == 'D' ? C_FAINT : C_TRACK[0]);
    }
    px::disc(x, y, 4, C_SHADOW), px::disc(x, y, 3, passed ? C_FAINT : C_STN);
    if (!passed) px::disc(x, y, 1, C_GROUND[0][15]);
    int tx = x + 14, ty = y - (sc == 2 ? 7 : 3), right = (i / per + 1) * colw - 8;
    const char *tm = passed || s.act[0] ? (s.act[0] ? s.act : s.sch) : s.sch;
    char lt[12];
    late_text(s.late, s.has_late, lt, sizeof lt, true);
    int tw = 7 * 6 * sc + (lt[0] ? px::text_width(lt, sc) + 6 * sc : 0);
    txt(tx, ty, s.name, passed ? C_FAINT : C_TXT, sc, right - tw - tx - 4);
    txt_r(right, ty, tm, passed ? C_FAINT : C_DIM, sc);
    if (lt[0]) txt_r(right - 7 * 6 * sc, ty, lt, passed ? px::mix(C_PANEL, C_AMBER, 0.5f) : s.late >= 60 ? C_RED : C_AMBER, sc);
  }
  if (mi >= 0 && n > 1) {   // the train, between the stops either side of its mile
    int i = 0;
    while (i < n - 2 && r.st[i + 1].mi <= mi) i++;
    float f = clampf((mi - r.st[i].mi) / std::max(1, r.st[i + 1].mi - r.st[i].mi), 0, 1);
    if ((i + 1) % per == 0) f = f < 0.5f ? 0 : 1, i += f > 0.5f, f = 0;   // between the columns: sit on the nearer stop
    int x, y;
    spot(i, x, y);
    float yy = y + f * pitch;
    ring(x, (int) yy, 10, C_TXT);
    draw_arrow(x, yy, 3.14159f, 7, 3.6f, lc, C_SHADOW);
    if (ti >= 0) trains[ti].sx = x, trains[ti].sy = (int16_t) yy;
  }
}

// ---- latest: the delay table --------------------------------------------------------------------------------------
static const int LB_ROWS = 14, LB_Y = TOP + 30, LB_PITCH = 30;
inline int lb_order[LB_ROWS], lb_n = 0;

inline void draw_latest(uint32_t now) {
  px::rect(0, TOP, 480, 480 - TOP, C_GROUND[0][15]);
  px::text(10, TOP + 10, "LATEST TRAINS RUNNING", C_FAINT, 1);
  txt_r(470, TOP + 10, "BEHIND SCHEDULE", C_FAINT, 1);
  lb_n = 0;
  for (int i = 0; i < MAXT; i++) {
    const Train &t = trains[i];
    if (!t.used || t.pre || !t.has_late || t.late < ONTIME) continue;
    int k = lb_n;
    if (lb_n == LB_ROWS) {   // table full: only a later train takes the last row
      if (trains[lb_order[LB_ROWS - 1]].late >= t.late) continue;
      k = LB_ROWS - 1;
    } else lb_n++;
    lb_order[k] = i;
    for (; k > 0 && trains[lb_order[k - 1]].late < trains[lb_order[k]].late; k--) std::swap(lb_order[k - 1], lb_order[k]);
  }
  if (!lb_n) {
    px::text(10, LB_Y + 10, rx_ms ? "EVERY TRAIN ON TIME" : "WAITING FOR PC", C_DIM, 2);
    return;
  }
  int worst = std::max(60, (int) trains[lb_order[0]].late);
  for (int k = 0; k < lb_n; k++) {
    const Train &t = trains[lb_order[k]];
    int y = LB_Y + k * LB_PITCH;
    char b[48], lt[16];
    uint16_t lc = late_col(t);
    if (lb_order[k] == sel_train) px::rect(0, y - 5, 480, LB_PITCH - 1, C_PANEL);
    snprintf(b, sizeof b, "%d", k + 1);
    txt_r(30, y, b, C_FAINT, 2);
    snprintf(b, sizeof b, "%s %s", t.name, t.num);
    int w = txt(40, y, b, C_TXT, 2, 300);
    if (t.late < 60) snprintf(lt, sizeof lt, "%d MIN", t.late);
    else snprintf(lt, sizeof lt, "%d H %02d M", t.late / 60, t.late % 60);
    int rw = px::text_width(lt, 2);
    txt_r(470, y, lt, lc, 2);
    txt(40 + w + 12, y + 4, t.near, C_FAINT, 1, 470 - rw - 12 - (40 + w + 12));
    px::rect(40, y + 18, (int) (430.0f * t.late / worst), 2, px::mix(C_PANEL, lc, 0.45f));
  }
}

// ---- touch ----------------------------------------------------------------------------------------------------
inline void handle_touch(uint32_t now) {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  bool card = sel_train >= 0 || sel_stop >= 0;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    view = (view + (e == px::SWIPE_LEFT ? 1 : 3)) % 4;
    sel_train = sel_stop = -1, bg_dirty = true, follow_ms = now;
    return;
  }
  if (e == px::SWIPE_UP || e == px::SWIPE_DOWN) {
    if (view == 2 && n_routes) {
      follow = (follow + (e == px::SWIPE_UP ? 1 : n_routes - 1)) % n_routes;
      follow_ms = hold_ms = now ? now : 1, sel_train = -1;
    }
    return;
  }
  int x = px::event_x, y = px::event_y;
  sel_stop = -1;
  if (card && y >= CARD_Y) {
    sel_train = -1;
    return;
  }
  sel_train = -1;
  if (view == 3) {
    int k = (y - LB_Y + 5) / LB_PITCH;
    if (y >= LB_Y - 5 && k < lb_n) sel_train = lb_order[k];
    return;
  }
  if (view == 2) {
    if (n_routes) sel_train = find_train(routes[follow].id);
    return;
  }
  if (y >= STRIP_Y) {
    sel_train = note_train;
    return;
  }
  int best = 24 * 24;
  for (int i = 0; i < MAXT; i++) {
    if (!trains[i].used || trains[i].sx == -999) continue;
    int d = (trains[i].sx - x) * (trains[i].sx - x) + (trains[i].sy - y) * (trains[i].sy - y);
    if (d < best) best = d, sel_train = i;
  }
  int bs = std::min(best, 22 * 22), bit = view ? 2 : 1;
  for (int i = 0; i < NMAJ; i++) {
    if (!(MAJOR[i].where & bit)) continue;
    float ax, ay, sx, sy;
    albers(MAJOR[i].lat, MAJOR[i].lon, ax, ay), proj(ax, ay, sx, sy);
    int d = (int) ((sx - x) * (sx - x) + (sy - y) * (sy - y));
    if (d < bs && d < 10 * 10) bs = d, sel_stop = i;   // a tap right on a station dot wins over a train beside it
  }
  if (sel_stop < 0 && sel_train < 0) {
    bs = 22 * 22;
    for (int i = 0; i < NMAJ; i++) {
      if (!(MAJOR[i].where & bit)) continue;
      float ax, ay, sx, sy;
      albers(MAJOR[i].lat, MAJOR[i].lon, ax, ay), proj(ax, ay, sx, sy);
      int d = (int) ((sx - x) * (sx - x) + (sy - y) * (sy - y));
      if (d < bs) bs = d, sel_stop = i;
    }
  }
  if (sel_stop >= 0) sel_train = -1;
}

// ---- entry points -----------------------------------------------------------------------------------------------
// Nothing big is allocated at boot: the first frames take the PSRAM blocks, and a failed attempt is tried again.
inline void init() { want_start = true; }
template <typename T> inline bool take(T *&p, size_t n) {
  if (!p) {
    p = (T *) heap_caps_malloc(n * sizeof(T), MALLOC_CAP_SPIRAM);
    if (p) memset(p, 0, n * sizeof(T));
  }
  return p != nullptr;
}
inline bool start() {
  bool ok = take(trains, MAXT);
  ok = take(notes, MAXN) && ok, ok = take(notes_in, MAXN) && ok;
  ok = take(boards, NMAJ * BROWS) && ok, ok = take(boards_in, NMAJ * BROWS) && ok;
  ok = take(routes, MAXLD) && ok, ok = take(routes_in, MAXLD) && ok, ok = take(bg, 480 * 480) && ok;
  if (!ok) return false;
  C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x9AAABB), C_FAINT = px::hex(0x5C6E84), C_PANEL = px::hex(0x0D1722);
  C_RULE = px::hex(0x233649), C_SHADOW = px::hex(0x02050A), C_AMBER = px::hex(0xFFB547), C_RED = px::hex(0xFF5A4E);
  C_OK = px::hex(0x5FE39A), C_STN = px::hex(0xE8EEF4), C_NONE = px::hex(0x8FA3B8), C_BORDER = px::hex(0x33455A);
  C_TRACK[0] = px::hex(0x4F7FB0), C_TRACK[1] = px::hex(0xA08A52), C_TRACK[2] = px::hex(0xB3A23A);
  for (int i = 0; i < 16; i++) {
    float k = i / 15.0f;
    C_GROUND[0][i] = px::mix(px::hex(0x0B1C2D), px::hex(0x04080E), k);   // water: day, night
    C_GROUND[1][i] = px::mix(px::hex(0x24333F), px::hex(0x121B26), k);   // land
    C_COAST[i] = px::mix(px::hex(0x4D6E8A), px::hex(0x2B4259), k);
  }
  return true;
}

inline void frame() {
  if (!ready) {
    if (!want_start || !px::buf || esphome::millis() < 1500) return;
    ready = start();
    if (!ready) {
      px::fill(0x0000);
      px::text_center(240, 100, "AMTRAK", px::hex(0x9AAABB), 2);
      px::present();
      return;
    }
  }
  uint32_t now = esphome::millis();
  handle_touch(now);
  if (rx_ms && now - rx_ms > 1200000) {  // the PC has been gone twenty minutes: nothing shown is true any more
    for (int i = 0; i < MAXT; i++) trains[i].used = 0;
    n_notes = n_routes = 0, sel_train = -1;
    memset(boards, 0, sizeof(BRow) * NMAJ * BROWS);
  }
  if (view == 2) draw_follow(now);
  else if (view == 3) draw_latest(now);
  else {
    if (bg_dirty || now - bg_ms > 600000) build_bg();   // the terminator moves: redraw every ten minutes
    memcpy(px::buf + TOP * 480, bg + TOP * 480, MAP_H * 480 * 2);
    draw_trains(now);
  }
  draw_top(now);
  if (sel_train >= 0 && trains[sel_train].used) draw_train_card(trains[sel_train]);
  else if (sel_stop >= 0) draw_stop_card(sel_stop);
  else if (view < 2) draw_strip(now);
  px::present();
}

}  // namespace amtrak
