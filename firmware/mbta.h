// MBTA Live: Boston subway and commuter rail right now, on a dark map of the real track geometry.
// Trains are arrows pointing along the track, gliding between position updates, with short trails.
// Alerts are drawn on the stretch or station they affect (amber delay, red closed / shuttle).
// Top line: trains per colour, service state, clock. Bottom strip: alerts, late and notable trains;
// after service ends, the first trains of the morning with a countdown.
// Touch: swipe sideways for DOWNTOWN / SUBWAY / COMMUTER RAIL / LINE (a strip map of one line with every
// train on it and the next arrivals at each station; swipe up or down there for another line).
// Tap a train for its card, tap a station for its next arrivals, tap the card to close it.
// Full 480x480 through pixels.h (no LVGL). Data from companion/sensecap/mbta.py through set_mbta, in chunks:
//   clock unix utc_offset | b kind | e kind
//   v id line lat lon dir status stop dest label mph cars seats late_min revenue
//   p stop_id line dir seconds_1 seconds_2 dest | a line effect severity stop_ids header | f line dir unix dest
// Geometry: mbta_tracks.h (written by `python -m sensecap.mbta --make-map`).
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "mbta_tracks.h"

namespace mbta {

static_assert(px::W == 480 && px::SCALE == 1, "mbta.h must be included before pixels.h");

static const int NL = sizeof(LINES) / sizeof(LINES[0]), NP = sizeof(PATHS) / sizeof(PATHS[0]);
static const int NST = sizeof(STOPS) / sizeof(STOPS[0]), NPT = sizeof(TRACK) / sizeof(TRACK[0]);
static const float UY = 5.566f, UX = 4.1135f;  // metres per coordinate unit, north and east
static const int TOP = 26, STRIP_Y = 384, ROW_H = 28, MAP_CY = 205, CARD_Y = 292;
static const int MAXT = 360, TRAIL = 8, MAXARR = 12, MAXAL = 24, MAXFT = 16, GLIDE_MS = 12000;

struct View { const char *name; float lat, lon, ppk; };
static const View VIEWS[3] = {{"DOWNTOWN", 42.3562f, -71.0640f, 76}, {"SUBWAY", 42.322f, -71.121f, 13.4f},
                              {"COMMUTER RAIL", 42.19f, -71.24f, 2.6f}};

inline uint16_t C_BG, C_COAST, C_TXT, C_DIM, C_FAINT, C_PANEL, C_RULE, C_SHADOW, C_AMBER, C_RED, C_OK, C_STN;

struct Train {
  char id[17], stop[23], dest[23], label[15], seats[13];
  uint8_t line, dir, status, cars, rev, used, along, nt;
  int16_t late, mph, path, gen;
  float x, y, s, fx, fy, fs;      // target and where the glide started, metres (s along the path)
  float dx, dy, hx, hy;           // shown now, and its heading
  float tx[TRAIL], ty[TRAIL];
  uint32_t upd_ms, trail_ms;
  int16_t sx, sy;
};
struct Arr { uint8_t used, line, dir, gen; uint32_t t1, t2; char dest[17]; };
struct Alert { uint8_t line, sev, kind, nstops; uint16_t stops[40]; char text[72]; };
struct First { uint8_t line, dir; uint32_t at; char dest[19]; };

inline Train *trains = nullptr;
inline Arr *arr = nullptr;             // [NST][MAXARR]
inline Alert *alerts = nullptr, *alerts_in = nullptr;
inline First firsts[MAXFT], firsts_in[MAXFT];
inline int n_alerts = 0, n_alerts_in = 0, n_firsts = 0, n_firsts_in = 0;
inline float *TX = nullptr, *TY = nullptr, *CUM = nullptr;
inline uint16_t *bg = nullptr;
inline bool bg_dirty = true;
inline int view = 0, strip_path = 0;
inline char cur_kind = 0;
inline int16_t vgen = 0;
inline uint8_t pgen = 0;
inline uint32_t epoch = 0, clock_ms = 0, rx_ms = 0;
inline int tz = 0;
inline int sel_train = -1, sel_stop = -1;
inline float vcx = 0, vcy = 0, vk = 0.01f;

// ---- helpers ----------------------------------------------------------------------------------------
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline uint32_t now_s() { return epoch ? epoch + (esphome::millis() - clock_ms) / 1000 : 0; }
inline void geo(float lat, float lon, float &x, float &y) {
  x = (lon + 71.2f) * 20000.0f * UX;
  y = (lat - 42.2f) * 20000.0f * UY;
}
inline void proj(float x, float y, float &sx, float &sy) {
  sx = 240 + (x - vcx) * vk;
  sy = MAP_CY - (y - vcy) * vk;
}
inline uint16_t line_col(int l) {
  uint32_t c = LINES[l].rgb;
  if (c == 0x003DA5) c = 0x1F5FD0;  // the official blue and purple are too dark on a black map: same hue, lifted
  if (c == 0x80276C) c = 0x9A3A86;
  return px::hex(c);
}
inline uint16_t tint(int l, float k = 0.5f) { return px::mix(line_col(l), 0xFFFF, k); }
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
inline void thick(int x0, int y0, int x1, int y1, uint16_t c, int w) {
  if (std::max(x0, x1) < -8 || std::min(x0, x1) > 488 || std::max(y0, y1) < -8 || std::min(y0, y1) > 488) return;
  if (abs(x0) > 4000 || abs(x1) > 4000 || abs(y0) > 4000 || abs(y1) > 4000) return;
  int a = -(w / 2), b = a + w - 1;
  for (int i = a; i <= b; i++)
    for (int j = a; j <= b; j++) px::line(x0 + i, y0 + j, x1 + i, y1 + j, c);
}
inline void ring(int cx, int cy, int r, uint16_t c) {
  for (int a = 0; a < 48; a++) px::put(cx + lroundf(cosf(a * 0.1309f) * r), cy + lroundf(sinf(a * 0.1309f) * r), c);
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
inline int find_line(const std::string &id) {
  for (int i = 0; i < NL; i++)
    if (id == LINES[i].id) return i;
  return -1;
}
inline int find_stop(const char *id) {
  for (int i = 0; i < NST; i++)
    if (!strcmp(STOPS[i].id, id)) return i;
  return -1;
}
inline void stop_xy(int i, float &x, float &y) { x = STOPS[i].lon * UX, y = STOPS[i].lat * UY; }

// ---- track geometry ------------------------------------------------------------------------------------
// nearest point of one path: distance off it, distance along it
inline float snap_path(int p, float x, float y, float &s) {
  const Path &pa = PATHS[p];
  float best = 1e18f;
  for (int i = pa.first; i < pa.first + pa.count - 1; i++) {
    float ax = TX[i], ay = TY[i], dx = TX[i + 1] - ax, dy = TY[i + 1] - ay, ll = dx * dx + dy * dy;
    float t = ll > 0 ? clampf(((x - ax) * dx + (y - ay) * dy) / ll, 0, 1) : 0;
    float ex = x - ax - t * dx, ey = y - ay - t * dy, d = ex * ex + ey * ey;
    if (d < best) best = d, s = CUM[i] + t * sqrtf(ll);
  }
  return sqrtf(best);
}
inline void point_at(int p, float s, float &x, float &y, float &hx, float &hy) {
  const Path &pa = PATHS[p];
  int i = pa.first, last = pa.first + pa.count - 2;
  while (i < last && CUM[i + 1] < s) i++;
  float seg = CUM[i + 1] - CUM[i], t = seg > 0 ? clampf((s - CUM[i]) / seg, 0, 1) : 0;
  x = TX[i] + (TX[i + 1] - TX[i]) * t, y = TY[i] + (TY[i + 1] - TY[i]) * t;
  float l = seg > 0 ? seg : 1;
  hx = (TX[i + 1] - TX[i]) / l, hy = (TY[i + 1] - TY[i]) / l;
}
inline float path_len(int p) { return CUM[PATHS[p].first + PATHS[p].count - 1]; }

// where a train is drawn now: gliding from where it was shown to its latest fix, along the track when it can
inline void place(Train &t, uint32_t now) {
  float e = clampf((float) (now - t.upd_ms) / GLIDE_MS, 0, 1);
  float sign = t.dir ? -1.0f : 1.0f;
  if (t.path >= 0 && t.along) {
    point_at(t.path, t.fs + (t.s - t.fs) * e, t.dx, t.dy, t.hx, t.hy);
    t.hx *= sign, t.hy *= sign;
    return;
  }
  t.dx = t.fx + (t.x - t.fx) * e, t.dy = t.fy + (t.y - t.fy) * e;
  if (t.path >= 0) {
    float qx, qy;
    point_at(t.path, t.s, qx, qy, t.hx, t.hy);
    t.hx *= sign, t.hy *= sign;
  } else {
    float mx = t.x - t.fx, my = t.y - t.fy, l = hypotf(mx, my);
    if (l > 20) t.hx = mx / l, t.hy = my / l;
  }
}

// ---- data from the PC -------------------------------------------------------------------------------------
inline void take_vehicle(std::string *f, int n) {
  int line = find_line(f[2]);
  if (line < 0 || n < 15) return;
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
  float x, y;
  geo(strtof(f[3].c_str(), nullptr), strtof(f[4].c_str(), nullptr), x, y);
  if (fresh) {
    memset(&t, 0, sizeof t);
    t.used = 1, t.path = -1, t.hx = 0, t.hy = 0;
    put_str(t.id, sizeof t.id, f[1]);
  }
  t.line = line, t.dir = atoi(f[5].c_str()), t.status = f[6].empty() ? 'T' : f[6][0];
  put_str(t.stop, sizeof t.stop, f[7]), put_str(t.dest, sizeof t.dest, f[8]), put_str(t.label, sizeof t.label, f[9]);
  t.mph = f[10].empty() ? -1 : atoi(f[10].c_str()), t.cars = atoi(f[11].c_str());
  put_str(t.seats, sizeof t.seats, f[12]);
  t.late = f[13].empty() ? INT16_MIN : atoi(f[13].c_str()), t.rev = f[14] != "0", t.gen = vgen;
  // snap to the nearest path of its line (the one it was on wins a tie)
  int path = -1;
  float best = 350, s = 0;
  for (int p = 0; p < NP; p++) {
    if (PATHS[p].line != line) continue;
    float ps, d = snap_path(p, x, y, ps) - (p == t.path ? 25 : 0);
    if (d < best) best = d, path = p, s = ps;
  }
  if (path >= 0) {
    float hx, hy;
    point_at(path, s, x, y, hx, hy);
  }
  if (fresh) {
    t.x = t.fx = t.dx = x, t.y = t.fy = t.dy = y, t.s = t.fs = s, t.path = path, t.upd_ms = now - GLIDE_MS;
    place(t, now);
    return;
  }
  if (fabsf(x - t.x) < 2 && fabsf(y - t.y) < 2 && path == t.path) return;  // same fix as before
  place(t, now);
  bool jump = hypotf(x - t.dx, y - t.dy) > 4000;
  t.along = !jump && path >= 0 && path == t.path;
  if (t.along) snap_path(path, t.dx, t.dy, t.fs);
  t.fx = jump ? x : t.dx, t.fy = jump ? y : t.dy;
  if (jump) t.nt = 0;
  t.x = x, t.y = y, t.s = s, t.path = path, t.upd_ms = now;
}

inline void take_arrival(std::string *f, int n) {
  int st = find_stop(f[1].c_str()), line = find_line(f[2]);
  if (st < 0 || line < 0 || n < 7 || !epoch) return;
  Arr *a = arr + st * MAXARR, *slot = nullptr;
  int dir = atoi(f[3].c_str());
  for (int i = 0; i < MAXARR && !slot; i++)
    if (a[i].used && a[i].line == line && a[i].dir == dir && f[6] == a[i].dest) slot = a + i;
  for (int i = 0; i < MAXARR && !slot; i++)
    if (!a[i].used || a[i].gen != pgen) slot = a + i;
  if (!slot) return;
  uint32_t now = now_s();
  slot->used = 1, slot->line = line, slot->dir = dir, slot->gen = pgen;
  slot->t1 = now + atoi(f[4].c_str()), slot->t2 = f[5].empty() ? 0 : now + atoi(f[5].c_str());
  put_str(slot->dest, sizeof slot->dest, f[6]);
}

inline void take_alert(std::string *f, int n) {
  int line = find_line(f[1]);
  if (line < 0 || n < 6 || n_alerts_in >= MAXAL) return;
  Alert &a = alerts_in[n_alerts_in++];
  a.line = line, a.sev = atoi(f[3].c_str()), a.nstops = 0;
  bool closed = f[2].find("CLOSURE") != std::string::npos;
  bool cut = f[2] == "SUSPENSION" || f[2] == "SHUTTLE" || f[2] == "NO SERVICE" || f[2] == "CANCELLATION";
  a.kind = closed ? 1 : cut ? 2 : 0;
  size_t p = 0;
  while (p < f[4].size() && a.nstops < 40) {
    size_t e = f[4].find(',', p);
    if (e == std::string::npos) e = f[4].size();
    int st = find_stop(f[4].substr(p, e - p).c_str());
    if (st >= 0) a.stops[a.nstops++] = st;
    p = e + 1;
  }
  // strip text: the effect and where, or what the header says after "LINE:"
  int lo = -1, hi = -1;
  float slo = 1e18f, shi = -1;
  for (int q = 0; q < NP && lo < 0; q++) {
    if (PATHS[q].line != line) continue;
    for (int k = PATHS[q].sfirst; k < PATHS[q].sfirst + PATHS[q].scount; k++)
      for (int j = 0; j < a.nstops; j++)
        if (PSTOPS[k].stop == a.stops[j]) {
          if (PSTOPS[k].s < slo) slo = PSTOPS[k].s, lo = a.stops[j];
          if (PSTOPS[k].s > shi) shi = PSTOPS[k].s, hi = a.stops[j];
        }
  }
  size_t colon = f[5].find(": ");
  std::string said = colon != std::string::npos && colon < 40 ? f[5].substr(colon + 2) : f[5];
  if (a.kind && lo >= 0 && a.nstops <= 30) {
    if (lo == hi) snprintf(a.text, sizeof a.text, "%s %s", f[2].c_str(), STOPS[lo].name);
    else snprintf(a.text, sizeof a.text, "%s %s - %s", f[2].c_str(), STOPS[lo].name, STOPS[hi].name);
  } else snprintf(a.text, sizeof a.text, "%s", said.c_str());
}

inline void update(const std::string &data) {
  if (!trains) return;
  std::string f[16];
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 16);
    pos = end + 1;
    if (f[0] == "clock" && n >= 3) {
      epoch = strtoul(f[1].c_str(), nullptr, 10), tz = atoi(f[2].c_str()), clock_ms = esphome::millis();
    } else if (f[0] == "b" && n >= 2 && !f[1].empty()) {
      cur_kind = f[1][0];
      if (cur_kind == 'v') vgen++;
      if (cur_kind == 'p') pgen++;
      if (cur_kind == 'a') n_alerts_in = 0;
      if (cur_kind == 'f') n_firsts_in = 0;
    } else if (f[0] == "e" && n >= 2 && !f[1].empty() && f[1][0] == cur_kind) {
      if (cur_kind == 'v') {
        for (int i = 0; i < MAXT; i++)
          if (trains[i].used && trains[i].gen != vgen) {
            trains[i].used = 0;
            if (sel_train == i) sel_train = -1;
          }
        rx_ms = esphome::millis();
      } else if (cur_kind == 'p') {
        for (int i = 0; i < NST * MAXARR; i++)
          if (arr[i].used && arr[i].gen != pgen) arr[i].used = 0;
      } else if (cur_kind == 'a') {
        std::swap(alerts, alerts_in), n_alerts = n_alerts_in, bg_dirty = true;
      } else if (cur_kind == 'f') {
        memcpy(firsts, firsts_in, sizeof firsts), n_firsts = n_firsts_in;
      }
      cur_kind = 0;
    } else if (f[0] == "v" && cur_kind == 'v') take_vehicle(f, n);
    else if (f[0] == "p" && cur_kind == 'p') take_arrival(f, n);
    else if (f[0] == "a" && cur_kind == 'a') take_alert(f, n);
    else if (f[0] == "f" && cur_kind == 'f' && n >= 5 && n_firsts_in < MAXFT) {
      int line = find_line(f[1]);
      if (line < 0) continue;
      First &q = firsts_in[n_firsts_in++];
      q.line = line, q.dir = atoi(f[2].c_str()), q.at = strtoul(f[3].c_str(), nullptr, 10);
      put_str(q.dest, sizeof q.dest, f[4]);
    }
  }
}

// ---- background: coast, lines, alerts, stations ------------------------------------------------------------
struct Box {
  int x, y, w, h;
  bool hits(const Box &o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
};

inline void draw_path_part(int p, float s0, float s1, uint16_t c, int w, int dash) {
  const Path &pa = PATHS[p];
  float run = 0;
  for (int i = pa.first; i < pa.first + pa.count - 1; i++) {
    if (CUM[i + 1] < s0 || CUM[i] > s1) continue;
    float ax, ay, bx, by;
    proj(TX[i], TY[i], ax, ay), proj(TX[i + 1], TY[i + 1], bx, by);
    if (!dash) {
      thick((int) ax, (int) ay, (int) bx, (int) by, c, w);
      continue;
    }
    float len = hypotf(bx - ax, by - ay);
    for (float d = 0; d < len; d += 1) {
      if (((int) (run + d) / dash) % 2) px::disc((int) (ax + (bx - ax) * d / len), (int) (ay + (by - ay) * d / len), w / 2, c);
    }
    run += len;
  }
}

inline void build_bg() {
  bg_dirty = false;
  const View &v = VIEWS[view];
  geo(v.lat, v.lon, vcx, vcy);
  vk = v.ppk / 1000.0f;
  uint16_t *save = px::buf;
  px::buf = bg;
  px::fill(C_BG);
  // coast and rivers
  bool wide = view == 2;
  int nruns = wide ? sizeof(SHORE_RUNS) / sizeof(SHORE_RUNS[0]) : sizeof(COAST_RUNS) / sizeof(COAST_RUNS[0]);
  for (int r = 0; r < nruns; r++) {
    int a = wide ? SHORE_RUNS[r][0] : COAST_RUNS[r][0], cnt = wide ? SHORE_RUNS[r][1] : COAST_RUNS[r][1];
    float lx = 0, ly = 0;
    for (int i = a; i < a + cnt; i++) {
      const int16_t *q = wide ? SHORE[i] : COAST[i];
      float sx, sy;
      proj(q[1] * UX, q[0] * UY, sx, sy);
      if (i > a && !(std::max(lx, sx) < 0 || std::min(lx, sx) > 480 || std::max(ly, sy) < 0 || std::min(ly, sy) > 480))
        px::line((int) lx, (int) ly, (int) sx, (int) sy, C_COAST);
      lx = sx, ly = sy;
    }
  }
  // alert stretches under the lines, then the lines: commuter rail first (thin beside the subway), subway on top
  for (int i = 0; i < n_alerts; i++) {
    const Alert &a = alerts[i];
    if (a.kind == 1 || (LINES[a.line].rail && view < 2)) continue;
    for (int p = 0; p < NP; p++) {
      if (PATHS[p].line != a.line) continue;
      float s0 = 1e18f, s1 = -1;
      for (int k = PATHS[p].sfirst; k < PATHS[p].sfirst + PATHS[p].scount; k++)
        for (int j = 0; j < a.nstops; j++)
          if (PSTOPS[k].stop == a.stops[j]) s0 = std::min(s0, PSTOPS[k].s), s1 = std::max(s1, PSTOPS[k].s);
      if (!a.nstops) s0 = 0, s1 = path_len(p);
      if (s1 < 0) continue;
      draw_path_part(p, s0 - 1, s1 + 1, px::mix(C_BG, a.kind == 2 ? C_RED : C_AMBER, 0.75f), view == 0 ? 11 : 7, 0);
    }
  }
  for (int pass = 0; pass < 2; pass++)
    for (int p = NP - 1; p >= 0; p--) {
      bool rail = LINES[PATHS[p].line].rail;
      if (rail != (pass == 0)) continue;
      int w = rail ? (view == 2 ? 2 : 1) : view == 0 ? 5 : view == 1 ? 3 : 1;
      uint16_t c = rail == (view < 2) ? px::mix(C_BG, line_col(PATHS[p].line), 0.6f) : line_col(PATHS[p].line);
      draw_path_part(p, -1, 1e18f, c, w, 0);
    }
  for (int i = 0; i < n_alerts; i++) {  // closed or bused stretches: the line broken into dashes
    const Alert &a = alerts[i];
    if (a.kind != 2 || (LINES[a.line].rail && view < 2)) continue;
    for (int p = 0; p < NP; p++) {
      if (PATHS[p].line != a.line) continue;
      float s0 = 1e18f, s1 = -1;
      for (int k = PATHS[p].sfirst; k < PATHS[p].sfirst + PATHS[p].scount; k++)
        for (int j = 0; j < a.nstops; j++)
          if (PSTOPS[k].stop == a.stops[j]) s0 = std::min(s0, PSTOPS[k].s), s1 = std::max(s1, PSTOPS[k].s);
      if (!a.nstops) s0 = 0, s1 = path_len(p);
      if (s1 >= 0) draw_path_part(p, s0, s1, C_BG, view == 0 ? 5 : 3, 5);
    }
  }
  // stations
  static Box taken[160];
  int nt = 0;
  for (int i = 0; i < NST; i++) {
    const Stop &s = STOPS[i];
    bool subway = s.lines & 0xFF;
    if (view < 2 && !subway) continue;
    float sx, sy;
    proj(s.lon * UX, s.lat * UY, sx, sy);
    if (sx < 4 || sx > 476 || sy < TOP + 4 || sy > STRIP_Y - 4) continue;
    int nl = __builtin_popcount(s.lines & 0xFF) + ((s.lines >> 8) ? 1 : 0);
    int r = view == 0 ? (nl > 1 ? 6 : 4) : view == 1 ? (nl > 1 || (s.key & 1) ? 3 : 2) : ((s.key & 2) ? 3 : 1);
    if (view == 2 && subway && !(s.key & 2)) continue;
    px::disc((int) sx, (int) sy, r, r > 1 ? C_SHADOW : C_STN);
    if (r > 1) px::disc((int) sx, (int) sy, r - 1, C_STN);
    if (r > 3) px::disc((int) sx, (int) sy, r - 3, C_BG);
    if (nt < 160) taken[nt++] = {(int) sx - r - 1, (int) sy - r - 1, 2 * r + 3, 2 * r + 3};
  }
  for (int i = 0; i < n_alerts; i++) {  // closed stations: a red cross
    const Alert &a = alerts[i];
    if (a.kind != 1 || (LINES[a.line].rail && view < 2)) continue;
    for (int j = 0; j < a.nstops; j++) {
      float sx, sy;
      proj(STOPS[a.stops[j]].lon * UX, STOPS[a.stops[j]].lat * UY, sx, sy);
      if (sy < TOP + 6 || sy > STRIP_Y - 6) continue;
      int r = view == 0 ? 7 : 5;
      for (int o = -1; o <= 1; o++) {
        px::line((int) sx - r + o, (int) sy - r, (int) sx + r + o, (int) sy + r, C_RED);
        px::line((int) sx - r + o, (int) sy + r, (int) sx + r + o, (int) sy - r, C_RED);
      }
    }
  }
  // names: key stations first, each where it doesn't touch a station or another name
  taken[nt++] = {0, STRIP_Y - 24, 190, 24};
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < NST; i++) {
      const Stop &s = STOPS[i];
      bool key = view == 2 ? (s.key & 2) : (s.key & 1);
      if (key != (pass == 0) || (pass == 1 && view != 0) || nt >= 160) continue;
      if (view < 2 && !(s.lines & 0xFF)) continue;
      float fx, fy;
      proj(s.lon * UX, s.lat * UY, fx, fy);
      int sx = (int) fx, sy = (int) fy, sc = (view == 0 && key) ? 2 : 1;
      if (sx < 4 || sx > 476 || sy < TOP + 4 || sy > STRIP_Y - 4) continue;
      int w = px::text_width(s.name, sc) + 2, h = 7 * sc + 2, g = view == 0 ? 9 : 6;
      Box cand[6] = {{sx + g, sy - h / 2, w, h}, {sx - g - w, sy - h / 2, w, h}, {sx - w / 2, sy - g - h, w, h},
                     {sx - w / 2, sy + g, w, h}, {sx + g - 2, sy - g - h + 3, w, h}, {sx + g - 2, sy + g - 3, w, h}};
      for (auto &b : cand) {
        if (b.x < 2 || b.y < TOP + 2 || b.x + b.w > 478 || b.y + b.h > STRIP_Y - 2) continue;
        bool clash = false;
        for (int k = 0; k < nt && !clash; k++) clash = b.hits(taken[k]);
        if (clash) continue;
        taken[nt++] = b;
        txt_sh(b.x + 1, b.y + 1, s.name, key ? C_TXT : C_DIM, sc);
        break;
      }
    }
  darken(0, STRIP_Y - 24, px::text_width(v.name, 2) + 16, 24);
  txt_sh(8, STRIP_Y - 19, v.name, C_DIM, 2);
  px::buf = save;
}

// ---- trains --------------------------------------------------------------------------------------------------
inline void draw_arrow(float sx, float sy, float hx, float hy, float L, float Wd, uint16_t c, uint16_t edge) {
  if (hx == 0 && hy == 0) {
    px::disc((int) sx, (int) sy, (int) Wd + 1, edge);
    px::disc((int) sx, (int) sy, (int) Wd, c);
    return;
  }
  float fx = hx, fy = -hy, rx = hy, ry = hx;  // screen forward and right (screen y points down)
  for (int pass = 0; pass < 2; pass++) {
    float l = L + (pass ? 0 : 1.5f), w = Wd + (pass ? 0 : 1.5f), nose = l + (pass ? 0 : 1), sh = l - w * 1.9f;
    uint16_t col = pass ? c : edge;
    float ax = sx + fx * nose, ay = sy + fy * nose;
    float bx = sx + fx * sh + rx * w, by = sy + fy * sh + ry * w, cx = sx + fx * sh - rx * w, cy = sy + fy * sh - ry * w;
    float dx = sx - fx * l + rx * w, dy = sy - fy * l + ry * w, ex = sx - fx * l - rx * w, ey = sy - fy * l - ry * w;
    tri(ax, ay, bx, by, cx, cy, col);
    tri(bx, by, cx, cy, dx, dy, col);
    tri(cx, cy, dx, dy, ex, ey, col);
  }
}

inline void status_text(const Train &t, char *b, size_t n) {
  if (!t.stop[0]) snprintf(b, n, "%s", t.rev ? "IN SERVICE" : "NOT IN SERVICE");
  else snprintf(b, n, "%s %s", t.status == 'S' ? "AT" : t.status == 'I' ? "ARRIVING" : "NEXT", t.stop);
}

inline void draw_trains(uint32_t now) {
  int shown = 0;
  bool stale = rx_ms && now - rx_ms > 90000;
  for (int i = 0; i < MAXT; i++) {
    Train &t = trains[i];
    if (!t.used) continue;
    place(t, now);
    if (now - t.trail_ms > 4000) {
      t.trail_ms = now;
      if (!t.nt || hypotf(t.dx - t.tx[t.nt - 1], t.dy - t.ty[t.nt - 1]) > 12) {
        if (t.nt == TRAIL) {
          memmove(t.tx, t.tx + 1, sizeof(float) * (TRAIL - 1)), memmove(t.ty, t.ty + 1, sizeof(float) * (TRAIL - 1));
          t.nt--;
        }
        t.tx[t.nt] = t.dx, t.ty[t.nt] = t.dy, t.nt++;
      }
    }
    float sx, sy;
    proj(t.dx, t.dy, sx, sy);
    t.sx = (int16_t) clampf(sx, -999, 999), t.sy = (int16_t) clampf(sy, -999, 999);
    if (sx < -10 || sx > 490 || sy < TOP - 10 || sy > STRIP_Y + 10) continue;
    if ((LINES[t.line].rail && view < 2 && !t.rev) || (!LINES[t.line].rail && view == 2)) {
      t.sx = t.sy = -999;
      continue;
    }
    shown++;
    float lx = 0, ly = 0;
    for (int k = 0; k <= t.nt; k++) {
      float qx, qy;
      if (k < t.nt) proj(t.tx[k], t.ty[k], qx, qy);
      else qx = sx, qy = sy;
      if (k > 0 && fabsf(qx - lx) + fabsf(qy - ly) < 200)
        px::line((int) lx, (int) ly, (int) qx, (int) qy, px::mix(line_col(t.line), 0xFFFF, 0.25f + 0.6f * k / (t.nt + 1)));
      lx = qx, ly = qy;
    }
  }
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < MAXT; i++) {
      Train &t = trains[i];
      if (!t.used || (i == sel_train) != (pass == 1)) continue;
      if (t.sx < -10 || t.sx > 490 || t.sy < TOP - 10 || t.sy > STRIP_Y + 10) continue;
      bool rail = LINES[t.line].rail;
      if (rail && view < 2 && !t.rev) continue;
      float L = view == 0 ? 8 : view == 1 ? 4.5f : 5, Wd = view == 0 ? 3.6f : view == 1 ? 2.3f : 2.6f;
      uint16_t c = stale || !t.rev ? px::mix(C_BG, tint(t.line, 0.3f), 0.55f) : tint(t.line, 0.45f);
      if (i == sel_train) ring(t.sx, t.sy, 15, C_TXT), ring(t.sx, t.sy, 16, C_TXT);
      draw_arrow(t.sx, t.sy, t.hx, t.hy, L, Wd, c, C_SHADOW);
    }
  // labels when there are few enough to read (late at night, or the commuter rail map), and always the late ones
  bool all = shown <= 16;
  Box taken[48];
  int nt = 0;
  for (int i = 0; i < MAXT && nt < 24; i++)
    if (trains[i].used) taken[nt++] = {trains[i].sx - 8, trains[i].sy - 8, 17, 17};
  for (int i = 0; i < MAXT && nt < 46; i++) {
    Train &t = trains[i];
    if (!t.used || t.sx < 0 || t.sx > 479 || t.sy < TOP || t.sy > STRIP_Y) continue;
    bool late = t.late != INT16_MIN && t.late >= 5;
    if (!(all || late || i == sel_train) || (LINES[t.line].rail && view < 2)) continue;
    char b[40];
    if (late) snprintf(b, sizeof b, "%s +%d", t.label, t.late);
    else snprintf(b, sizeof b, "%s", t.dest[0] ? t.dest : t.label);
    int w = px::text_width(b, 1) + 6, h = 11;
    Box cand[4] = {{t.sx + 11, t.sy - 5, w, h}, {t.sx - 11 - w, t.sy - 5, w, h}, {t.sx - w / 2, t.sy - 22, w, h},
                   {t.sx - w / 2, t.sy + 12, w, h}};
    for (auto &bx : cand) {
      if (bx.x < 0 || bx.y < TOP || bx.x + bx.w > 480 || bx.y + bx.h > STRIP_Y) continue;
      bool clash = false;
      for (int k = 0; k < nt && !clash; k++)
        clash = bx.hits(taken[k]) && !(taken[k].x == t.sx - 8 && taken[k].y == t.sy - 8);
      if (clash) continue;
      taken[nt++] = bx;
      darken(bx.x, bx.y, bx.w, bx.h);
      px::text(bx.x + 3, bx.y + 2, b, late ? C_AMBER : tint(t.line, 0.7f), 1);
      break;
    }
  }
  if (sel_stop >= 0 && view < 3) {
    float sx, sy;
    proj(STOPS[sel_stop].lon * UX, STOPS[sel_stop].lat * UY, sx, sy);
    ring((int) sx, (int) sy, 11, C_TXT), ring((int) sx, (int) sy, 12, C_TXT);
  }
}

// ---- top line -------------------------------------------------------------------------------------------------
inline bool night() { return n_firsts > 0; }

inline void draw_top(uint32_t now) {
  px::rect(0, 0, 480, TOP, C_PANEL);
  px::hline(0, TOP - 1, 480, C_RULE);
  int count[5] = {0, 0, 0, 0, 0}, total = 0;  // red, orange, blue, green, rail
  for (int i = 0; i < MAXT; i++) {
    if (!trains[i].used || !trains[i].rev) continue;
    int l = trains[i].line;
    count[LINES[l].rail ? 4 : l <= 1 ? 0 : l == 2 ? 1 : l == 3 ? 2 : 3]++;
    total++;
  }
  static const int rep[5] = {0, 2, 3, 4, 8};
  int x = 6;
  char b[40];
  for (int k = 0; k < 5; k++) {
    px::rect(x, 7, 10, 12, line_col(rep[k]));
    snprintf(b, sizeof b, "%d", count[k]);
    px::text(x + 14, 6, b, C_TXT, 2);
    x += 14 + px::text_width(b, 2) + 12;
  }
  int xr = 474;
  if (epoch) {
    uint32_t local = now_s() + tz;
    int h = (local / 3600) % 24, m = (local / 60) % 60;
    snprintf(b, sizeof b, "%d:%02d", h % 12 == 0 ? 12 : h % 12, m);
    txt_r(xr, 6, b, C_DIM, 2);
    xr -= px::text_width(b, 2) + 14;
  }
  int big = 0;
  for (int i = 0; i < n_alerts; i++) big += alerts[i].sev >= 3;
  uint16_t c = C_OK;
  if (!rx_ms) snprintf(b, sizeof b, "WAITING FOR PC"), c = C_DIM;
  else if (now - rx_ms > 90000) snprintf(b, sizeof b, "NO DATA"), c = C_RED;
  else if (night()) snprintf(b, sizeof b, "%s", total > 6 ? "LAST TRAINS" : "SERVICE ENDED"), c = C_DIM;
  else if (big) snprintf(b, sizeof b, "%d ALERT%s", big, big == 1 ? "" : "S"), c = C_AMBER;
  else snprintf(b, sizeof b, "NO ALERTS");
  if (xr - px::text_width(b, 2) > x) txt_r(xr, 6, b, c, 2);
}

// ---- bottom strip ---------------------------------------------------------------------------------------------
struct Row { uint8_t line; uint16_t col; char left[72], right[20]; };

inline void draw_strip(uint32_t now) {
  px::rect(0, STRIP_Y, 480, 480 - STRIP_Y, C_PANEL);
  px::hline(0, STRIP_Y, 480, C_RULE);
  static Row rows[48];
  int n = 0;
  const char *head = "ALERTS AND TRAINS";
  if (night()) {
    head = "FIRST TRAINS";
    uint32_t t = now_s();
    for (int i = 0; i < n_firsts && n < 48; i++) {
      const First &f = firsts[i];
      if (f.at + 60 < t) continue;
      Row &r = rows[n++];
      r.line = f.line, r.col = C_TXT;
      snprintf(r.left, sizeof r.left, "%s TO %s", LINES[f.line].name, f.dest);
      uint32_t local = f.at + tz, left = f.at > t ? f.at - t : 0;
      int h = (local / 3600) % 24, m = (local / 60) % 60;
      if (left >= 3600) snprintf(r.right, sizeof r.right, "%d:%02d %dH%02dM", h % 12 ? h % 12 : 12, m, (int) (left / 3600), (int) (left / 60 % 60));
      else snprintf(r.right, sizeof r.right, "%d:%02d %dM", h % 12 ? h % 12 : 12, m, (int) (left / 60));
    }
  } else {
    for (int i = 0; i < n_alerts && n < 40; i++) {
      Row &r = rows[n++];
      r.line = alerts[i].line, r.col = alerts[i].kind ? C_RED : C_AMBER, r.right[0] = 0;
      snprintf(r.left, sizeof r.left, "%s %s", LINES[alerts[i].line].name, alerts[i].text);
    }
    int fast = -1, full = -1;
    for (int i = 0; i < MAXT; i++) {
      const Train &t = trains[i];
      if (!t.used || !t.rev) continue;
      if (t.late != INT16_MIN && t.late >= 5 && n < 46) {
        Row &r = rows[n++];
        r.line = t.line, r.col = C_AMBER;
        snprintf(r.left, sizeof r.left, "%s %s TO %s", LINES[t.line].name, t.label, t.dest);
        snprintf(r.right, sizeof r.right, "+%d MIN", t.late);
      }
      if (t.mph > 0 && (fast < 0 || t.mph > trains[fast].mph)) fast = i;
      if (full < 0 && (!strcmp(t.seats, "CRUSH") || !strcmp(t.seats, "FULL"))) full = i;
    }
    if (full >= 0 && n < 47) {
      const Train &t = trains[full];
      Row &r = rows[n++];
      r.line = t.line, r.col = C_TXT;
      snprintf(r.left, sizeof r.left, "%s TO %s", LINES[t.line].name, t.dest);
      snprintf(r.right, sizeof r.right, "%s", t.seats);
    }
    if (fast >= 0 && n < 48) {
      const Train &t = trains[fast];
      Row &r = rows[n++];
      r.line = t.line, r.col = C_TXT;
      snprintf(r.left, sizeof r.left, "FASTEST %s TO %s", LINES[t.line].name, t.dest);
      snprintf(r.right, sizeof r.right, "%d MPH", t.mph);
    }
  }
  px::text(8, STRIP_Y + 4, head, C_FAINT, 1);
  int pages = (n + 2) / 3, page = pages > 1 ? (now / 6000) % pages : 0;
  if (pages > 1) {
    char b[12];
    snprintf(b, sizeof b, "%d/%d", page + 1, pages);
    txt_r(474, STRIP_Y + 4, b, C_FAINT, 1);
  }
  for (int k = 0; k < 3 && page * 3 + k < n; k++) {
    const Row &r = rows[page * 3 + k];
    int y = STRIP_Y + 15 + k * ROW_H;
    px::rect(8, y + 1, 10, 14, line_col(r.line));
    int rw = r.right[0] ? px::text_width(r.right, 2) + 12 : 0;
    txt(26, y + 1, r.left, r.col, 2, 474 - 26 - rw);
    if (rw) txt_r(474, y + 1, r.right, r.right[0] == '+' ? C_AMBER : C_DIM, 2);
  }
  if (!n && rx_ms) px::text(26, STRIP_Y + 16, "NONE", C_FAINT, 2);
}

// ---- cards ----------------------------------------------------------------------------------------------------
inline void card_frame(int line, const char *title, const char *right) {
  px::rect(0, CARD_Y, 480, 480 - CARD_Y, C_PANEL);
  px::hline(0, CARD_Y, 480, C_RULE);
  px::rect(0, CARD_Y + 1, 480, 3, line >= 0 ? line_col(line) : C_STN);
  int rw = right && right[0] ? px::text_width(right, 2) + 14 : 0;
  txt(10, CARD_Y + 14, title, line >= 0 ? tint(line, 0.45f) : C_TXT, 3, 470 - 10 - rw);
  if (rw) txt_r(470, CARD_Y + 20, right, C_DIM, 2);
}

inline void draw_train_card(const Train &t, uint32_t now) {
  char b[64], c[32];
  card_frame(t.line, LINES[t.line].name, t.label);
  int y = CARD_Y + 48;
  snprintf(b, sizeof b, "TO %s", t.dest[0] ? t.dest : (t.dir ? LINES[t.line].to1 : LINES[t.line].to0));
  txt(10, y, b, C_TXT, 2, 460), y += 26;
  status_text(t, b, sizeof b);
  txt(10, y, b, C_TXT, 2, 460), y += 26;
  b[0] = 0;
  if (t.mph >= 0) snprintf(b, sizeof b, "%d MPH", t.mph);
  if (t.cars) snprintf(c, sizeof c, "%s%d CAR%s", b[0] ? "   " : "", t.cars, t.cars == 1 ? "" : "S"), strncat(b, c, sizeof b - strlen(b) - 1);
  if (t.seats[0]) snprintf(c, sizeof c, "%s%s", b[0] ? "   " : "", t.seats), strncat(b, c, sizeof b - strlen(b) - 1);
  if (b[0]) txt(10, y, b, C_DIM, 2, 460), y += 26;
  if (t.late != INT16_MIN) {
    if (t.late >= 2) snprintf(b, sizeof b, "%d MIN LATE", t.late);
    else if (t.late <= -2) snprintf(b, sizeof b, "%d MIN EARLY", -t.late);
    else snprintf(b, sizeof b, "ON TIME");
    txt(10, y, b, t.late >= 5 ? C_AMBER : C_OK, 2, 460), y += 26;
  } else if (!t.rev) txt(10, y, "NOT IN SERVICE", C_DIM, 2, 460);
}

inline void fmt_wait(uint32_t at, uint32_t t, char *b, size_t n) {
  int s = at > t ? at - t : 0;
  if (s < 45) snprintf(b, n, "NOW");
  else snprintf(b, n, "%d", (s + 30) / 60);
}

inline void draw_stop_card(int st) {
  card_frame(-1, STOPS[st].name, "");
  int x = 470;
  for (int l = NL - 1; l >= 0; l--)  // one square per colour serving the station
    if ((STOPS[st].lines >> l) & 1) {
      bool dup = false;
      for (int m = l + 1; m < NL; m++) dup |= ((STOPS[st].lines >> m) & 1) && line_col(m) == line_col(l);
      if (!dup) px::rect(x - 12, CARD_Y + 18, 12, 16, line_col(l)), x -= 16;
    }
  uint32_t t = now_s();
  Arr *a = arr + st * MAXARR;
  bool used[MAXARR] = {};
  int y = CARD_Y + 48, shown = 0;
  for (int row = 0; row < 5; row++) {
    int best = -1;
    for (int i = 0; i < MAXARR; i++)
      if (a[i].used && !used[i] && a[i].t1 + 30 > t && (best < 0 || a[i].t1 < a[best].t1)) best = i;
    if (best < 0) break;
    used[best] = true, shown++;
    char b[40], w1[8], w2[8];
    fmt_wait(a[best].t1, t, w1, sizeof w1);
    if (a[best].t2) fmt_wait(a[best].t2, t, w2, sizeof w2), snprintf(b, sizeof b, "%s, %s MIN", w1, w2);
    else snprintf(b, sizeof b, strcmp(w1, "NOW") ? "%s MIN" : "%s", w1);
    px::rect(10, y + 1, 10, 14, line_col(a[best].line));
    int rw = px::text_width(b, 2) + 12;
    char d[40];
    snprintf(d, sizeof d, "%s", a[best].dest[0] ? a[best].dest : (a[best].dir ? LINES[a[best].line].to1 : LINES[a[best].line].to0));
    txt(28, y, d, C_TXT, 2, 470 - 28 - rw);
    txt_r(470, y, b, C_OK, 2);
    y += 27;
  }
  if (!shown) txt(10, y, "NO ARRIVALS", C_DIM, 2);
}

// ---- strip map of one line --------------------------------------------------------------------------------------
static const int SM_Y0 = 74, SM_Y1 = 466, SM_X = 112;
inline int strip_rows() { return PATHS[strip_path].scount; }
inline float strip_y(float s) {
  const Path &p = PATHS[strip_path];
  int n = p.scount;
  const PStop *q = PSTOPS + p.sfirst;
  if (n < 2) return SM_Y0;
  int i = 0;
  while (i < n - 2 && q[i + 1].s < s) i++;
  float t = clampf((s - q[i].s) / std::max(1.0f, q[i + 1].s - q[i].s), -0.4f, 1.4f);
  return SM_Y0 + (i + t) * (SM_Y1 - SM_Y0) / (n - 1);
}

inline void draw_line_view(uint32_t now) {
  const Path &p = PATHS[strip_path];
  const Line &ln = LINES[p.line];
  const PStop *q = PSTOPS + p.sfirst;
  int n = p.scount;
  px::fill(C_BG);
  char b[64];
  snprintf(b, sizeof b, "%s  %s - %s", ln.name, STOPS[q[0].stop].name, STOPS[q[n - 1].stop].name);
  px::rect(8, TOP + 8, 10, 14, line_col(p.line));
  txt(26, TOP + 8, b, tint(p.line, 0.45f), 2, 440);
  // column heads: which way each side runs
  snprintf(b, sizeof b, "TO %s", STOPS[q[n - 1].stop].name);
  txt(4, TOP + 31, b, C_FAINT, 1, SM_X - 12);
  snprintf(b, sizeof b, "TO %s", STOPS[q[0].stop].name);
  txt(SM_X + 12, TOP + 31, b, C_FAINT, 1, 200);
  txt_r(404, TOP + 31, "MIN", C_FAINT, 1);
  tri(424, TOP + 31, 432, TOP + 31, 428, TOP + 38, C_FAINT);
  tri(460, TOP + 38, 468, TOP + 38, 464, TOP + 31, C_FAINT);
  px::rect(SM_X - 2, SM_Y0, 5, SM_Y1 - SM_Y0 + 1, line_col(p.line));
  float step = (float) (SM_Y1 - SM_Y0) / std::max(1, n - 1);
  int sc = step >= 20 ? 2 : 1;
  uint32_t t = now_s();
  for (int i = 0; i < n; i++) {
    int y = SM_Y0 + lroundf(i * step), st = q[i].stop;
    px::disc(SM_X, y, 5, C_SHADOW), px::disc(SM_X, y, 4, C_STN), px::disc(SM_X, y, 2, C_BG);
    for (int k = 0; k < n_alerts; k++)
      if (alerts[k].kind == 1 && alerts[k].line == p.line)
        for (int j = 0; j < alerts[k].nstops; j++)
          if (alerts[k].stops[j] == st) px::disc(SM_X, y, 4, C_RED);
    txt(SM_X + 78, y - 3 * sc, STOPS[st].name, st == sel_stop ? C_TXT : C_DIM, sc, 410 - (SM_X + 78));
    uint32_t next[2] = {0, 0};
    Arr *a = arr + st * MAXARR;
    for (int k = 0; k < MAXARR; k++)
      if (a[k].used && a[k].line == p.line && a[k].t1 + 30 > t && (!next[a[k].dir] || a[k].t1 < next[a[k].dir])) next[a[k].dir] = a[k].t1;
    for (int d = 0; d < 2; d++)
      if (next[d]) {
        fmt_wait(next[d], t, b, sizeof b);
        txt_r(d ? 472 : 436, y - 3, b, C_OK, 1);
      }
  }
  // alerts on a stretch: a bar beside the track
  for (int k = 0; k < n_alerts; k++) {
    const Alert &a = alerts[k];
    if (a.line != p.line || a.kind == 1) continue;
    float s0 = 1e18f, s1 = -1;
    for (int i = 0; i < n; i++)
      for (int j = 0; j < a.nstops; j++)
        if (q[i].stop == a.stops[j]) s0 = std::min(s0, q[i].s), s1 = std::max(s1, q[i].s);
    if (!a.nstops) s0 = q[0].s, s1 = q[n - 1].s;
    if (s1 < 0) continue;
    int y0 = (int) strip_y(s0), y1 = (int) strip_y(s1);
    px::rect(SM_X - 5, y0, 2, y1 - y0 + 1, a.kind == 2 ? C_RED : C_AMBER);
    px::rect(SM_X + 4, y0, 2, y1 - y0 + 1, a.kind == 2 ? C_RED : C_AMBER);
  }
  for (int i = 0; i < MAXT; i++) {
    Train &tr = trains[i];
    tr.sx = tr.sy = -999;
    if (!tr.used || tr.line != p.line) continue;
    place(tr, now);
    float s;
    if (snap_path(strip_path, tr.dx, tr.dy, s) > 200) continue;
    int y = (int) strip_y(s), x = tr.dir ? SM_X + 22 : SM_X - 22;
    tr.sx = x, tr.sy = y;
    uint16_t c = tr.rev ? tint(tr.line, 0.45f) : px::mix(C_BG, tint(tr.line, 0.3f), 0.55f);
    if (i == sel_train) ring(x, y, 13, C_TXT);
    draw_arrow(x, y, 0, tr.dir ? 1 : -1, 7, 3.6f, c, C_SHADOW);
    if (tr.late != INT16_MIN && tr.late >= 5) {
      snprintf(b, sizeof b, "+%d", tr.late);
      if (tr.dir) px::text(x + 12, y - 3, b, C_AMBER, 1);
      else txt_r(x - 12, y - 3, b, C_AMBER, 1);
    }
  }
}

// ---- touch ----------------------------------------------------------------------------------------------------
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  bool card = sel_train >= 0 || sel_stop >= 0;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    view = (view + (e == px::SWIPE_LEFT ? 1 : 3)) % 4;
    sel_train = sel_stop = -1, bg_dirty = true;
    return;
  }
  if (e == px::SWIPE_UP || e == px::SWIPE_DOWN) {
    if (view == 3) strip_path = (strip_path + (e == px::SWIPE_UP ? 1 : NP - 1)) % NP, sel_train = sel_stop = -1;
    return;
  }
  int x = px::event_x, y = px::event_y;
  if (card && y >= CARD_Y) {
    sel_train = sel_stop = -1;
    return;
  }
  sel_train = sel_stop = -1;
  int best = 26 * 26;
  for (int i = 0; i < MAXT; i++) {
    if (!trains[i].used) continue;
    int d = (trains[i].sx - x) * (trains[i].sx - x) + (trains[i].sy - y) * (trains[i].sy - y);
    if (d < best) best = d, sel_train = i;
  }
  if (sel_train >= 0) return;
  if (view == 3) {
    const Path &p = PATHS[strip_path];
    float step = (float) (SM_Y1 - SM_Y0) / std::max(1, p.scount - 1);
    int i = lroundf((y - SM_Y0) / step);
    if (i >= 0 && i < p.scount && y > TOP + 36) sel_stop = PSTOPS[p.sfirst + i].stop;
    return;
  }
  best = 24 * 24;
  for (int i = 0; i < NST; i++) {
    if (view < 2 && !(STOPS[i].lines & 0xFF)) continue;
    float sx, sy;
    proj(STOPS[i].lon * UX, STOPS[i].lat * UY, sx, sy);
    if (sy < TOP || sy > STRIP_Y) continue;
    int d = (int) ((sx - x) * (sx - x) + (sy - y) * (sy - y));
    if (d < best) best = d, sel_stop = i;
  }
}

// ---- entry points -----------------------------------------------------------------------------------------------
inline void init() {
  auto ps = [](size_t n) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    memset(p, 0, n);
    return p;
  };
  C_BG = px::hex(0x070B11), C_COAST = px::hex(0x2B4C68), C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x9AAABB);
  C_FAINT = px::hex(0x5C6E84), C_PANEL = px::hex(0x0D1722), C_RULE = px::hex(0x233649), C_SHADOW = px::hex(0x02050A);
  C_AMBER = px::hex(0xFFB547), C_RED = px::hex(0xFF5A4E), C_OK = px::hex(0x6FE0A8), C_STN = px::hex(0xE8EEF4);
  trains = (Train *) ps(sizeof(Train) * MAXT);
  arr = (Arr *) ps(sizeof(Arr) * NST * MAXARR);
  alerts = (Alert *) ps(sizeof(Alert) * MAXAL), alerts_in = (Alert *) ps(sizeof(Alert) * MAXAL);
  TX = (float *) ps(NPT * 4), TY = (float *) ps(NPT * 4), CUM = (float *) ps(NPT * 4);
  bg = (uint16_t *) ps(480 * 480 * 2);
  for (int p = 0; p < NP; p++) {
    float run = 0;
    for (int i = PATHS[p].first; i < PATHS[p].first + PATHS[p].count; i++) {
      TX[i] = TRACK[i][1] * UX, TY[i] = TRACK[i][0] * UY;
      if (i > PATHS[p].first) run += hypotf(TX[i] - TX[i - 1], TY[i] - TY[i - 1]);
      CUM[i] = run;
    }
  }
}

inline void frame() {
  if (!bg) return;
  uint32_t now = esphome::millis();
  handle_touch();
  if (rx_ms && now - rx_ms > 900000) {  // the PC has been gone a quarter of an hour: nothing shown is true any more
    for (int i = 0; i < MAXT; i++) trains[i].used = 0;
    for (int i = 0; i < NST * MAXARR; i++) arr[i].used = 0;
    n_firsts = 0, sel_train = -1;
  }
  if (view == 3) {
    draw_line_view(now);
  } else {
    if (bg_dirty) build_bg();
    memcpy(px::buf, bg, 480 * 480 * 2);
    draw_trains(now);
  }
  draw_top(now);
  if (sel_train >= 0 && trains[sel_train].used) draw_train_card(trains[sel_train], now);
  else if (sel_stop >= 0) draw_stop_card(sel_stop);
  else if (view != 3) draw_strip(now);
  px::present();
}

}  // namespace mbta
