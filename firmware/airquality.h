// Air Quality: fine particles (PM2.5) around southern Maine and other regions, from PurpleAir sensors (corrected
// with the US EPA formula) and official AirNow monitors, as dots coloured by the US EPA AQI categories.
// Official AQI from the nearest AirNow monitor in the top-left corner, the region and the reporting time at the
// top right, AQI legend at the bottom right of the map. Bottom strip: median and highest reading in view.
// Swipe left/right steps back through the last hours (now, 1, 2, 3 and 6 hours ago) so smoke can be watched
// arriving town by town; swipe up/down for now (also after 3 min).
// Touch: tap a dot for its card (tap the card to close, swipe left/right on it for the next/previous dot, highest
// first); tap the region name for the next region; hold for the region picker. The region is remembered and
// reported to the PC (View text sensor, "v<index>"), which fetches that region.
// Full 480x480 through pixels.h (no LVGL); base maps from pcmap.h. Data: companion/sensecap/airquality.py
// through the set_airquality action (tab-separated lines: base, places, view, step, pts, val, det, aqi, meta,
// info; see airquality.py).
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#define PCMAP_H 420
#define PCMAP_NV 6
#include "pixels.h"
#include "pcmap.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace airq {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "airquality.h must be included before pixels.h");

static const int MAP_H = pcmap::MAP_H, NV = pcmap::NV, NS = 5, MAXD = 360;
static const int CARD_Y = 296;
static const uint32_t RESUME_MS = 180000, CARD_MS = 90000;
// US EPA AQI categories (2024 PM2.5 breakpoints are applied on the PC); colours softened a little for the panel
static const uint32_t CAT_HEX[7] = {0x5A6A7A, 0x2BD95B, 0xF2E64A, 0xFF8A2A, 0xF23A3A, 0xB25CCC, 0xA8264A};
static const char *CAT_NAME[7] = {"", "GOOD", "MODERATE", "UNHEALTHY FOR SOME", "UNHEALTHY", "VERY UNHEALTHY",
                                  "HAZARDOUS"};
static const char *STEP_SHORT[NS] = {"NOW", "1H", "2H", "3H", "6H"};

struct Dot {
  int16_t x, y;
  uint8_t kind, n;        // kind 0 PurpleAir, 1 AirNow; n sensors merged into this dot
  uint16_t name_at, name_len, det_at, det_len;
};
struct ViewData {
  int nd = 0;
  std::string names, dets;
  std::string name, step_label[NS], line1[NS], line2[NS];
  int off_aqi[NS] = {-1, -1, -1, -1, -1};
  std::string off_param[NS], off_site[NS];
};

inline uint16_t C_LABEL, C_TXT, C_DIM, C_FAINT, C_PANEL, C_RULE, C_SHADOW, C_BAR, C_STEP, C_NONE, C_RING, C_OUT;
inline uint16_t CAT[7], MAP_PAL[7];
inline Dot *dots = nullptr;             // [view][MAXD]
inline uint16_t *pm10 = nullptr;        // [view][step][MAXD] PM2.5 x10, 0xFFFF none
inline uint16_t *aqis = nullptr;        // [view][step][MAXD] AQI, 0xFFFF none
inline uint16_t *bg = nullptr;          // composed map of the view shown
inline ViewData vd[NV];
inline std::string status = "WAITING";
inline int view = 0, step = 0, shown_view = -1, sel = -1;
inline bool picking = false, dirty = true;
inline esphome::ESPPreferenceObject view_pref;
inline uint32_t touch_ms = 0, rx_ms = 0, sel_ms = 0;

inline Dot &dot(int v, int i) { return dots[v * MAXD + i]; }
inline uint16_t &pm_at(int v, int s, int i) { return pm10[(v * NS + s) * MAXD + i]; }
inline uint16_t &aqi_at(int v, int s, int i) { return aqis[(v * NS + s) * MAXD + i]; }

inline int category(int aqi) {
  if (aqi < 0 || aqi == 0xFFFF) return 0;
  return aqi <= 50 ? 1 : aqi <= 100 ? 2 : aqi <= 150 ? 3 : aqi <= 200 ? 4 : aqi <= 300 ? 5 : 6;
}

inline int tw(const std::string &s, int sc) { return s.empty() ? 0 : px::text_width(s.c_str(), sc); }
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_r(int xr, int y, const std::string &s, uint16_t c, int sc) { txt(xr - tw(s, sc), y, s, c, sc); }
inline void txt_sh(int x, int y, const std::string &s, uint16_t c, int sc) {
  px::text(x + 1, y + 1, s.c_str(), C_SHADOW, sc);
  px::text(x, y, s.c_str(), c, sc);
}
inline std::string fit(const std::string &s, int sc, int width) {
  int n = (width + sc) / (6 * sc);
  return (int) s.size() <= n ? s : s.substr(0, std::max(0, n));
}
inline void darken(int x, int y, int w, int h) {
  int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(px::W, x + w), y1 = std::min(px::H, y + h);
  for (int j = y0; j < y1; j++)
    for (int i = x0; i < x1; i++) px::buf[j * px::W + i] = px::quarter(px::buf[j * px::W + i]);
}
inline std::string name_of(int v, int i) {
  const Dot &d = dot(v, i);
  if (d.name_at + d.name_len > vd[v].names.size()) return "";
  return vd[v].names.substr(d.name_at, d.name_len);
}
inline std::string det_of(int v, int i) {
  const Dot &d = dot(v, i);
  if (d.det_at + d.det_len > vd[v].dets.size()) return "";
  return vd[v].dets.substr(d.det_at, d.det_len);
}
inline std::string pm_text(uint16_t p) {
  char b[12];
  if (p == 0xFFFF) return "--";
  if (p >= 1000) snprintf(b, sizeof b, "%d", (p + 5) / 10);
  else snprintf(b, sizeof b, "%d.%d", p / 10, p % 10);
  return b;
}

// ---- data from the PC ---------------------------------------------------------------------------
inline int hexn(const char *s, int n) {
  int v = 0;
  for (int i = 0; i < n; i++) {
    char c = s[i];
    v = v * 16 + (c <= '9' ? c - '0' : (c & 15) + 9);
  }
  return v;
}

// "pts <view> x,y,kind,n,name;..." (names never hold ';')
inline void take_pts(int v, const std::string &s) {
  ViewData &d = vd[v];
  d.names.clear();
  int n = 0;
  size_t a = 0;
  while (a < s.size() && n < MAXD) {
    size_t b = s.find(';', a);
    if (b == std::string::npos) b = s.size();
    int x, y, k, m, used = 0;
    std::string item = s.substr(a, b - a);
    a = b + 1;
    if (sscanf(item.c_str(), "%d,%d,%d,%d,%n", &x, &y, &k, &m, &used) < 4 || !used) continue;
    Dot &o = dot(v, n);
    o.x = x, o.y = y, o.kind = k, o.n = m;
    o.name_at = d.names.size(), o.name_len = item.size() - used;
    d.names += item.substr(used);
    o.det_at = o.det_len = 0;
    n++;
  }
  d.nd = n;
  for (int st = 0; st < NS; st++)
    for (int i = 0; i < MAXD; i++) pm_at(v, st, i) = aqi_at(v, st, i) = 0xFFFF;
  if (v == view) sel = -1;
}

// "det <view> text;text;..." one per dot, same order as pts
inline void take_det(int v, const std::string &s) {
  ViewData &d = vd[v];
  d.dets = s;
  size_t a = 0;
  for (int i = 0; i < d.nd; i++) {
    size_t b = s.find(';', a);
    if (b == std::string::npos) b = s.size();
    Dot &o = dot(v, i);
    o.det_at = a < s.size() ? a : s.size(), o.det_len = b > a ? b - a : 0;
    a = b + 1;
  }
}

// "val <view> <step> hex": seven hex characters per dot: PM2.5 x10 (4), AQI (3); FFFF / FFF = none
inline void take_val(int v, int st, const std::string &h) {
  int n = std::min(vd[v].nd, (int) h.size() / 7);
  for (int i = 0; i < n; i++) {
    const char *p = h.c_str() + i * 7;
    int pm = hexn(p, 4), aq = hexn(p + 4, 3);
    pm_at(v, st, i) = pm;
    aqi_at(v, st, i) = aq == 0xFFF ? 0xFFFF : aq;
  }
}

inline void update(const std::string &data) {
  std::string f[8];
  size_t p = 0;
  while (p < data.size()) {
    size_t end = data.find('\n', p);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(p, end - p);
    p = end + 1;
    int n = px::split(line, f, 8);
    int a = n > 1 ? atoi(f[1].c_str()) : 0, b = n > 2 ? atoi(f[2].c_str()) : 0;
    bool vok = a >= 0 && a < NV, sok = b >= 0 && b < NS;
    if (n >= 4 && f[0] == "base") {
      pcmap::take_base(a, b, f[3]);
      if (a == view) shown_view = -1;
    } else if (n >= 3 && f[0] == "places") {
      pcmap::take_places(a, f[2]);
      if (a == view) shown_view = -1;
    } else if (n >= 3 && f[0] == "view" && vok) {
      vd[a].name = f[2];
    } else if (n >= 4 && f[0] == "step" && vok && sok) {
      vd[a].step_label[b] = f[3];
    } else if (n >= 3 && f[0] == "pts" && vok) {
      take_pts(a, f[2]);
    } else if (n >= 3 && f[0] == "det" && vok) {
      take_det(a, f[2]);
    } else if (n >= 4 && f[0] == "val" && vok && sok) {
      take_val(a, b, f[3]);
    } else if (n >= 6 && f[0] == "aqi" && vok && sok) {
      vd[a].off_aqi[b] = f[3].empty() ? -1 : atoi(f[3].c_str());
      vd[a].off_param[b] = f[4], vd[a].off_site[b] = f[5];
    } else if (n >= 5 && f[0] == "meta" && vok && sok) {
      vd[a].line1[b] = f[3], vd[a].line2[b] = f[4];
    } else if (n >= 2 && f[0] == "info") {
      status = f[1];
    }
  }
  rx_ms = esphome::millis();
  dirty = true;
}

// ---- drawing ------------------------------------------------------------------------------------
inline void draw_dot(const Dot &d, int aq, bool on) {
  int c = category(aq);
  uint16_t col = CAT[c];
  bool small = vd[view].nd > 150;  // a crowded region: smaller marks
  if (d.kind == 1) {  // official monitor: square with a light edge
    int h = small ? 4 : 6;
    px::rect(d.x - h, d.y - h, 2 * h + 1, 2 * h + 1, C_RING);
    px::rect(d.x - h + 1, d.y - h + 1, 2 * h - 1, 2 * h - 1, col);
  } else {
    int r = small ? (d.n > 1 ? 4 : 3) : (d.n > 1 ? 6 : 5);
    px::disc(d.x, d.y, r + 1, C_OUT);
    px::disc(d.x, d.y, r, col);
  }
  if (on) {
    for (int k = 0; k < 64; k++) {
      float t = k * 6.28318f / 64;
      px::put(d.x + (int) lroundf(11 * cosf(t)), d.y + (int) lroundf(11 * sinf(t)), C_RING);
      px::put(d.x + (int) lroundf(12 * cosf(t)), d.y + (int) lroundf(12 * sinf(t)), C_RING);
    }
  }
}

inline void draw_dots() {
  const ViewData &d = vd[view];
  // missing first, then cleanest to worst so the high readings sit on top
  for (int c = 0; c < 7; c++)
    for (int i = 0; i < d.nd; i++) {
      int aq = aqi_at(view, step, i);
      if (category(aq) == c && !(dot(view, i).kind == 1 && aq == 0xFFFF)) {
        if (c == 0) {
          if (dot(view, i).kind == 0) px::disc(dot(view, i).x, dot(view, i).y, 2, C_FAINT);
        } else {
          draw_dot(dot(view, i), aq, false);
        }
      }
    }
  if (sel >= 0 && sel < d.nd) draw_dot(dot(view, sel), aqi_at(view, step, sel), true);
}

inline void legend() {
  int x0 = 296, y0 = MAP_H - 32, sw = 28;
  darken(x0, y0, px::W - x0 - 4, 30);
  static const char *marks[6] = {"0", "50", "100", "150", "200", "300"};
  for (int c = 1; c < 7; c++) px::rect(x0 + 8 + (c - 1) * sw, y0 + 5, sw - 2, 6, CAT[c]);
  for (int c = 0; c < 6; c++) px::text(x0 + 8 + c * sw - (c ? 4 : 0), y0 + 16, marks[c], C_DIM, 1);
  px::text(x0 + 8 + 6 * sw - 10, y0 + 16, "AQI", C_FAINT, 1);
}

inline void draw_official() {
  const ViewData &d = vd[view];
  int aq = d.off_aqi[step];
  if (aq < 0) return;
  int c = category(aq);
  char b[16];
  snprintf(b, sizeof b, "%d", aq);
  std::string cat = CAT_NAME[c], site = fit(d.off_site[step], 1, 200);
  std::string sub = d.off_param[step] + "  AIRNOW";
  int w = std::max({tw(b, 5) + 16 + std::max(tw("AQI", 2), tw(cat, 2)), tw(site, 1), tw(sub, 1)}) + 22;
  darken(6, 6, w, 74);
  px::rect(6, 6, 5, 74, CAT[c]);
  txt(18, 12, b, CAT[c], 5);
  int x2 = 18 + tw(b, 5) + 12;
  txt(x2, 14, "AQI", C_DIM, 2);
  txt(x2, 32, cat, CAT[c], 2);
  txt(18, 56, site, C_TXT, 1);
  txt(18, 68, sub, C_FAINT, 1);
}

inline void draw_top() {
  const ViewData &d = vd[view];
  bool none = status == "NO DATA" || status == "WAITING" || status == "NO KEY";
  std::string t = none ? status : d.step_label[step];
  int bw = std::max(tw(d.name, 2), tw(t, 2)) + 14;
  darken(px::W - bw - 2, 2, bw, 44);
  txt_sh(px::W - 8 - tw(d.name, 2), 8, d.name, C_TXT, 2);
  uint16_t c = none ? (status == "WAITING" ? C_DIM : C_NONE) : step ? C_STEP : C_DIM;
  if (!t.empty()) txt_sh(px::W - 8 - tw(t, 2), 28, t, c, 2);
  if (!none && status != "PURPLEAIR AIRNOW" && !status.empty() && step == 0)
    txt_sh(px::W - 8 - tw(status, 1), 48, status, C_FAINT, 1);
  draw_official();
}

inline void draw_strip() {
  const ViewData &d = vd[view];
  px::rect(0, MAP_H, px::W, px::H - MAP_H, C_PANEL);
  px::hline(0, MAP_H, px::W, C_RULE);
  // step bar: oldest on the left
  float sw = (px::W - 24) / (float) NS;
  for (int i = 0; i < NS; i++) {
    int k = NS - 1 - i;
    px::rect(12 + (int) (i * sw) + 1, MAP_H + 4, (int) sw - 2, 3, k == step ? (step ? C_STEP : C_TXT) : C_BAR);
  }
  const std::string &l1 = d.line1[step];
  if (l1.empty()) {
    txt(12, MAP_H + 14, rx_ms ? "LOADING" : "WAITING FOR PC", C_DIM, 3);
  } else {
    // colour the line by the AQI it names: the number after "AQI "
    int c = 0;
    size_t q = l1.find("AQI ");
    if (q != std::string::npos) c = category(atoi(l1.c_str() + q + 4));
    txt(12, MAP_H + 14, fit(l1, 3, px::W - 24), c ? px::mix(CAT[c], C_TXT, 0.3f) : C_TXT, 3);
  }
  txt(12, MAP_H + 41, fit(d.line2[step], 2, 336), C_DIM, 2);
  txt_r(px::W - 10, MAP_H + 40, "PURPLEAIR", C_FAINT, 1);
  txt_r(px::W - 10, MAP_H + 50, "AIRNOW", C_FAINT, 1);
}

inline void draw_card(int i) {
  const ViewData &d = vd[view];
  const Dot &o = dot(view, i);
  int y = CARD_Y, aq = aqi_at(view, step, i), c = category(aq);
  px::rect(0, y, px::W, px::H - y, C_PANEL);
  px::rect(0, y, px::W, 4, CAT[c]);
  std::string kind = o.kind == 1 ? "AIRNOW" : o.n > 1 ? "PURPLEAIR X" + std::to_string(o.n) : "PURPLEAIR";
  txt_r(466, y + 16, kind, o.kind == 1 ? C_TXT : C_DIM, 2);
  txt(14, y + 14, fit(name_of(view, i), 3, 452 - tw(kind, 2) - 14), C_TXT, 3);
  std::string pm = pm_text(pm_at(view, step, i));
  txt(14, y + 48, pm, CAT[c], 5);
  txt(14 + tw(pm, 5) + 8, y + 50, "PM2.5", C_DIM, 2);
  txt(14 + tw(pm, 5) + 8, y + 68, "UG/M3", C_FAINT, 2);
  if (aq != 0xFFFF) {
    char b[20];
    snprintf(b, sizeof b, "AQI %d", aq);
    txt_r(466, y + 48, b, CAT[c], 3);
    txt_r(466, y + 74, CAT_NAME[c], CAT[c], 2);
  } else {
    txt_r(466, y + 48, "NO READING", C_FAINT, 2);
  }
  txt(14, y + 98, fit(det_of(view, i), 2, 452), C_DIM, 2);
  // the last hours of this dot, oldest on the left
  int bw = 88;
  for (int k = 0; k < NS; k++) {
    int s = NS - 1 - k, x = 14 + k * (bw + 3), yy = y + 126;
    uint16_t p = pm_at(view, s, i);
    int cc = category(aqi_at(view, s, i));
    px::rect(x, yy, bw, 40, s == step ? C_RULE : C_BAR);
    px::rect(x, yy, bw, 4, p == 0xFFFF ? C_BAR : CAT[cc]);
    txt(x + 6, yy + 10, STEP_SHORT[s], C_FAINT, 1);
    txt_r(x + bw - 6, yy + 18, pm_text(p), p == 0xFFFF ? C_FAINT : C_TXT, 2);
  }
}

// ---- region picker ------------------------------------------------------------------------------
static const int PK_Y = 48, PK_H = 62, PK_W = 456, PK_X = 12;

inline int nviews() {
  int n = 0;
  while (n < NV && !vd[n].name.empty()) n++;
  return n;
}

inline void draw_picker() {
  px::rect(0, 0, px::W, px::H, C_PANEL);
  txt(PK_X + 4, 16, "REGIONS", C_DIM, 2);
  for (int i = 0; i < nviews(); i++) {
    int y = PK_Y + i * PK_H;
    bool on = i == view;
    px::rect(PK_X, y, PK_W, PK_H - 8, on ? C_RULE : C_BAR);
    if (on) px::rect(PK_X, y, 4, PK_H - 8, C_STEP);
    txt(PK_X + 16, y + (PK_H - 8) / 2 - 7, vd[i].name, on ? C_TXT : C_DIM, 2);
    // the region's current official AQI, if known
    int aq = vd[i].off_aqi[0];
    if (aq >= 0) {
      char b[20];
      snprintf(b, sizeof b, "AQI %d", aq);
      int c = category(aq);
      px::rect(PK_X + PK_W - 130, y + 12, 8, PK_H - 32, CAT[c]);
      txt(PK_X + PK_W - 114, y + (PK_H - 8) / 2 - 7, b, CAT[c], 2);
    }
  }
}

inline void set_view(int v) {
  if (v == view || v < 0) return;
  view = v, sel = -1, step = 0;
  uint8_t b = (uint8_t) v;
  view_pref.save(&b);
  dirty = true;
}

inline std::string report() { return "v" + std::to_string(view); }

// dots of the view in card order: highest reading first
inline int order(int from, int dir) {
  const ViewData &d = vd[view];
  if (!d.nd) return -1;
  auto val = [&](int i) { return (int) (pm_at(view, step, i) == 0xFFFF ? -1 : pm_at(view, step, i)); };
  // rank of each dot: count of dots before it (higher value, or equal and lower index)
  auto before = [&](int a, int b) { return val(a) > val(b) || (val(a) == val(b) && a < b); };
  int best = -1;
  for (int i = 0; i < d.nd; i++) {
    if (i == from) continue;
    bool after = dir > 0 ? before(from, i) : before(i, from);
    if (!after) continue;
    if (best < 0 || (dir > 0 ? before(i, best) : before(best, i))) best = i;
  }
  return best;
}

inline void handle_touch(uint32_t now) {
  px::Event e = px::poll();
  if (e == px::NONE) return;
  touch_ms = now;
  dirty = true;
  int x = px::event_x, y = px::event_y;
  if (picking) {
    if (e == px::TAP) {
      int i = (y - PK_Y) / PK_H;
      if (y >= PK_Y && i < nviews()) set_view(i);
    }
    if (e != px::HOLD) picking = false;
    return;
  }
  if (e == px::HOLD) {
    if (nviews() > 1) picking = true, sel = -1;
    return;
  }
  bool card = sel >= 0;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    if (card && y >= CARD_Y) {
      int n = order(sel, e == px::SWIPE_LEFT ? 1 : -1);
      if (n >= 0) sel = n, sel_ms = now;
    } else {
      // left = back in time, right = towards now
      step = e == px::SWIPE_LEFT ? std::min(NS - 1, step + 1) : std::max(0, step - 1);
    }
    return;
  }
  if (e == px::SWIPE_UP || e == px::SWIPE_DOWN) {
    step = 0;
    return;
  }
  // tap
  if (card && y >= CARD_Y) {
    sel = -1;
    return;
  }
  if (y < 46 && x > 300) {
    set_view(nviews() ? (view + 1) % nviews() : 0);
    return;
  }
  const ViewData &d = vd[view];
  int best = -1;
  float bd = 26 * 26;
  for (int i = 0; i < d.nd; i++) {
    const Dot &o = dot(view, i);
    if (aqi_at(view, step, i) == 0xFFFF && o.kind == 1) continue;
    float dd = (o.x - x) * (o.x - x) + (o.y - y) * (o.y - y);
    if (dd < bd) bd = dd, best = i;
  }
  sel = best;
  sel_ms = now;
}

// ---- entry points ---------------------------------------------------------------------------------
inline void init() {
  C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x8A9BB0), C_FAINT = px::hex(0x56687E);
  C_PANEL = px::hex(0x0D1925), C_RULE = px::hex(0x233649), C_SHADOW = px::hex(0x02060A);
  C_BAR = px::hex(0x1B2D40), C_STEP = px::hex(0xFFB547), C_NONE = px::hex(0xFF6B5E);
  C_RING = px::hex(0xF4F7FA), C_OUT = px::hex(0x05090E), C_LABEL = px::hex(0x6E8096);
  for (int i = 0; i < 7; i++) CAT[i] = px::hex(CAT_HEX[i]);
  static const uint32_t MAPC[7] = {0x07111C, 0x18211F, 0x4F7F78, 0x2F5870, 0x3A4B5E, 0x5A6C84, 0x232E2C};
  for (int i = 0; i < 7; i++) MAP_PAL[i] = px::hex(MAPC[i]);
  pcmap::init();
  dots = (Dot *) heap_caps_malloc(sizeof(Dot) * NV * MAXD, MALLOC_CAP_SPIRAM);
  pm10 = (uint16_t *) heap_caps_malloc(2 * NV * NS * MAXD, MALLOC_CAP_SPIRAM);
  aqis = (uint16_t *) heap_caps_malloc(2 * NV * NS * MAXD, MALLOC_CAP_SPIRAM);
  bg = (uint16_t *) heap_caps_malloc(2 * px::W * MAP_H, MALLOC_CAP_SPIRAM);
  if (pm10) memset(pm10, 0xFF, 2 * NV * NS * MAXD);
  if (aqis) memset(aqis, 0xFF, 2 * NV * NS * MAXD);
  view_pref = esphome::global_preferences->make_preference<uint8_t>(0x41495251u, true);
  uint8_t b;
  if (view_pref.load(&b) && b < NV) view = b;
}

inline void frame() {
  if (!bg || !dots || !pm10 || !aqis) return;
  uint32_t now = esphome::millis();
  handle_touch(now);
  if (picking) {
    if (dirty) draw_picker(), px::present(), dirty = false;
    return;
  }
  if (step && now - touch_ms > RESUME_MS) step = 0, dirty = true;
  if (sel >= 0 && now - sel_ms > CARD_MS) sel = -1, dirty = true;
  if (rx_ms && now - rx_ms > 3 * 3600000u && status != "NO DATA") status = "NO DATA", dirty = true;
  if (view != shown_view) {
    pcmap::compose(view, bg, MAP_PAL);
    uint16_t *save = px::buf;
    px::buf = bg;
    pcmap::draw_places(view, C_FAINT, C_TXT, C_LABEL, C_SHADOW);
    legend();
    px::buf = save;
    shown_view = view;
    dirty = true;
  }
  if (!dirty) return;
  dirty = false;
  memcpy(px::buf, bg, 2 * px::W * MAP_H);
  draw_dots();
  draw_top();
  if (sel >= 0 && sel < vd[view].nd) draw_card(sel);
  else draw_strip();
  px::present();
}

}  // namespace airq
