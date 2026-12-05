// Fishing Fleet: where fishing boats have recently been working, from Global Fishing Watch's AIS-based apparent
// fishing effort, as a heat layer coloured by gear (trawlers, dredges, longlines, pots and traps, nets and seines,
// other) over the Gulf of Maine and five other regions, with the fishing grounds named on the water.
// The public data runs a few days behind, so each window (last day, 7 days, 30 days) ends on the last day that
// has data and its dates are shown at the top left. Bottom strip: fishing hours and the main gear, or one gear.
// Touch: swipe left/right for the window; swipe up/down (or tap a gear in the legend) to show one gear only;
// tap the map for what was fishing around that spot; tap the bottom strip for the vessel list, a vessel for its
// card and where it fished (tap the card to close, swipe left/right on it for the next one); tap the region name
// for the next region; hold for the region picker. The region is remembered and reported to the PC (View text
// sensor, "v<index>"), which sends that region's data.
// Full 480x480 through pixels.h (no LVGL); base maps from pcmap.h. Data: companion/sensecap/fishing.py through
// the set_fishing action (tab-separated lines: base, places, grounds, view, sel, win, scale, heat, meta, ves, evs,
// info; see fishing.py). Powered by Global Fishing Watch.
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
#include <vector>

namespace fishing {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "fishing.h must be included before pixels.h");

static const int MAP_H = pcmap::MAP_H, NV = pcmap::NV, NW = 3, NC = 6, CELL = 2;
static const int GW = 480 / CELL, GH = MAP_H / CELL, GC = GW * GH;
static const int MAXV = 40, MAXE = 600, ROWS = 10, ROW_H = 42, LIST_Y = 52;
static const int CARD_Y = 330, LEG_Y = MAP_H - 24, SPOT_R = 16;
static const uint32_t CARD_MS = 120000;
static const uint32_t GEAR_HEX[NC + 1] = {0x8A9BB0, 0xFF8A3D, 0xF2D24A, 0x4FC3F7, 0xE86AD8, 0x7BE37B, 0xC4CED8};
static const char *GEAR_NAME[NC + 1] = {"ALL GEAR", "TRAWLERS", "DREDGES", "LONGLINES", "POTS AND TRAPS",
                                        "NETS AND SEINES", "OTHER GEAR"};
static const char *GEAR_SHORT[NC + 1] = {"ALL", "TRAWL", "DREDGE", "LONGLINE", "POTS", "NETS", "OTHER"};

struct Ground {
  int16_t x, y;
  char name[24];
};
struct Vessel {
  char name[24], flag[4], days[20];
  uint8_t cls;
  int hours;
};
struct Event {
  uint8_t v;
  int16_t x, y;
};

inline uint16_t C_TXT, C_DIM, C_FAINT, C_PANEL, C_RULE, C_SHADOW, C_BAR, C_STEP, C_NONE, C_RING, C_GROUND, C_LABEL;
inline uint16_t GEAR[NC + 1], MAP_PAL[7], LUT[NC + 1][16];
inline std::vector<Ground> grounds[NV];
inline std::string view_name[NV];
inline int view_mpp[NV] = {};            // miles per pixel x100
inline uint8_t *lvl = nullptr;           // [window][class][cell], the region in sel_view
inline uint16_t *bg = nullptr;
inline int sel_view = -1;
inline bool win_ok[NW] = {};
inline std::string win_name[NW], win_dates[NW], meta1[NW][NC + 1], meta2[NW][NC + 1];
inline float h0[NW], hmax[NW];
inline Vessel *ves = nullptr;            // [window][MAXV]
inline int nves[NW] = {};
inline Event *evs = nullptr;             // [window][MAXE]
inline int nevs[NW] = {};
inline std::string status = "WAITING";
inline int view = 0, win = 1, filter = 0, sel_v = -1, spot_x = -1, spot_y = -1, list_page = 0;
inline bool picking = false, listing = false, dirty = true, bg_dirty = true;
inline esphome::ESPPreferenceObject view_pref;
inline uint32_t rx_ms = 0, card_ms = 0;

inline uint8_t *layer(int w, int c) { return lvl + ((size_t) w * NC + (c - 1)) * GC; }
inline Vessel &vessel(int w, int i) { return ves[w * MAXV + i]; }
inline Event &event(int w, int i) { return evs[w * MAXE + i]; }
inline bool have() { return sel_view == view && win_ok[win]; }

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
inline void ring(int cx, int cy, int r, uint16_t c) {
  for (int k = 0; k < 8 * r; k++) {
    float t = k * 6.28318f / (8 * r);
    px::put(cx + (int) lroundf(r * cosf(t)), cy + (int) lroundf(r * sinf(t)), c);
  }
}
inline float hours_of(int w, int level) {
  if (level <= 0 || h0[w] <= 0) return 0;
  return h0[w] * (expf(level / 15.0f * log1pf(hmax[w] / h0[w])) - 1);
}

// ---- data from the PC ---------------------------------------------------------------------------
inline void clear_region() {
  for (int w = 0; w < NW; w++) win_ok[w] = false, nves[w] = nevs[w] = 0;
  if (lvl) memset(lvl, 0, (size_t) NW * NC * GC);
  sel_v = -1, spot_x = -1, listing = false;
}

inline void take_grounds(int v, const std::string &s) {
  grounds[v].clear();
  size_t a = 0;
  while (a < s.size() && grounds[v].size() < 16) {
    size_t b = s.find(';', a);
    if (b == std::string::npos) b = s.size();
    std::string item = s.substr(a, b - a);
    a = b + 1;
    int x, y, used = 0;
    if (sscanf(item.c_str(), "%d,%d,%n", &x, &y, &used) < 2 || !used) continue;
    Ground g;
    g.x = x, g.y = y;
    snprintf(g.name, sizeof g.name, "%s", item.c_str() + used);
    grounds[v].push_back(g);
  }
}

inline void take_heat(int w, int c, int row, const std::string &r) {
  if (w < 0 || w >= NW || c < 1 || c > NC || row < 0 || row >= GH) return;
  uint8_t *L = layer(w, c);
  int i = row * GW, cnt = 0;
  for (char ch : r) {
    if (ch >= '0' && ch <= '9') {
      cnt = cnt * 10 + (ch - '0');
      continue;
    }
    int k = cnt ? cnt : 1;
    uint8_t val = ch == '.' ? 0 : (uint8_t) std::max(0, std::min(15, ch - 64));
    if (i + k > GC) k = GC - i;
    memset(L + i, val, k);
    i += k;
    cnt = 0;
    if (i >= GC) break;
  }
  if (c == NC && i >= GC) win_ok[w] = true;
}

// "ves w name|flag|class|hours|days;..."
inline void take_ves(int w, const std::string &s) {
  nves[w] = 0;
  size_t a = 0;
  while (a < s.size() && nves[w] < MAXV) {
    size_t b = s.find(';', a);
    if (b == std::string::npos) b = s.size();
    std::string item = s.substr(a, b - a);
    a = b + 1;
    std::string f[5];
    int n = 0;
    size_t p = 0;
    while (n < 5) {
      size_t q = item.find('|', p);
      f[n++] = item.substr(p, q == std::string::npos ? std::string::npos : q - p);
      if (q == std::string::npos) break;
      p = q + 1;
    }
    if (n < 4) continue;
    Vessel &o = vessel(w, nves[w]++);
    snprintf(o.name, sizeof o.name, "%s", f[0].c_str());
    snprintf(o.flag, sizeof o.flag, "%s", f[1].c_str());
    o.cls = (uint8_t) std::max(1, std::min(NC, atoi(f[2].c_str())));
    o.hours = atoi(f[3].c_str());
    snprintf(o.days, sizeof o.days, "%s", n > 4 ? f[4].c_str() : "");
  }
}

// "evs w vessel,x,y;..."
inline void take_evs(int w, const std::string &s) {
  nevs[w] = 0;
  size_t a = 0;
  while (a < s.size() && nevs[w] < MAXE) {
    size_t b = s.find(';', a);
    if (b == std::string::npos) b = s.size();
    int vi, x, y;
    if (sscanf(s.c_str() + a, "%d,%d,%d", &vi, &x, &y) == 3 && vi >= 0 && vi < MAXV) {
      Event &e = event(w, nevs[w]++);
      e.v = vi, e.x = x, e.y = y;
    }
    a = b + 1;
  }
}

inline void update(const std::string &data) {
  std::string f[7];
  size_t p = 0;
  while (p < data.size()) {
    size_t end = data.find('\n', p);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(p, end - p);
    p = end + 1;
    int n = px::split(line, f, 7);
    int a = n > 1 ? atoi(f[1].c_str()) : 0, b = n > 2 ? atoi(f[2].c_str()) : 0;
    bool vok = a >= 0 && a < NV, wok = a >= 0 && a < NW;
    if (n >= 4 && f[0] == "base") {
      pcmap::take_base(a, b, f[3]);
      if (a == view) bg_dirty = true;
    } else if (n >= 3 && f[0] == "places" && vok) {
      pcmap::take_places(a, f[2]);
      if (a == view) bg_dirty = true;
    } else if (n >= 3 && f[0] == "grounds" && vok) {
      take_grounds(a, f[2]);
      if (a == view) bg_dirty = true;
    } else if (n >= 3 && f[0] == "view" && vok) {
      view_name[a] = f[2];
      if (n >= 4) view_mpp[a] = atoi(f[3].c_str());
    } else if (n >= 2 && f[0] == "sel" && vok) {
      clear_region();
      sel_view = a;
      bg_dirty = true;
    } else if (n >= 4 && f[0] == "win" && wok) {
      win_name[a] = f[2], win_dates[a] = f[3];
    } else if (n >= 4 && f[0] == "scale" && wok) {
      h0[a] = atoi(f[2].c_str()) / 100.0f, hmax[a] = atoi(f[3].c_str()) / 100.0f;
      if (h0[a] <= 0) h0[a] = 0.01f;
    } else if (n >= 5 && f[0] == "heat" && wok) {
      take_heat(a, b, atoi(f[3].c_str()), f[4]);
      if (a == win) bg_dirty = true;
    } else if (n >= 5 && f[0] == "meta" && wok && b >= 0 && b <= NC) {
      meta1[a][b] = f[3], meta2[a][b] = f[4];
    } else if (n >= 3 && f[0] == "ves" && wok) {
      take_ves(a, f[2]);
    } else if (n >= 2 && f[0] == "ves" && wok) {
      nves[a] = 0;
    } else if (n >= 3 && f[0] == "evs" && wok) {
      take_evs(a, f[2]);
    } else if (n >= 2 && f[0] == "evs" && wok) {
      nevs[a] = 0;
    } else if (n >= 2 && f[0] == "info") {
      status = f[1];
    }
  }
  rx_ms = esphome::millis();
  dirty = true;
}

// ---- the map with its heat layer (redrawn when the view, window, gear or data change) -------------
inline void legend() {
  darken(0, LEG_Y, px::W, MAP_H - LEG_Y);
  int cw = px::W / NC;
  for (int c = 1; c <= NC; c++) {
    int x = (c - 1) * cw;
    bool on = filter == c, dim = filter && !on;
    if (on) px::rect(x + 2, LEG_Y + 2, cw - 4, MAP_H - LEG_Y - 4, C_RULE);
    px::rect(x + 8, LEG_Y + 8, 9, 9, dim ? px::half(GEAR[c]) : GEAR[c]);
    txt(x + 22, LEG_Y + 9, GEAR_SHORT[c], on ? C_TXT : dim ? C_FAINT : C_DIM, 1);
  }
}

inline void build_bg() {
  pcmap::compose(view, bg, MAP_PAL);
  if (have()) {
    const uint8_t *cls = pcmap::ok[view] ? pcmap::cls[view] : nullptr;
    for (int j = 0; j < GH; j++)
      for (int i = 0; i < GW; i++) {
        int k = j * GW + i, c = 0, L = 0;
        if (filter) {
          c = filter, L = layer(win, filter)[k];
        } else {
          for (int g = 1; g <= NC; g++) {
            int l = layer(win, g)[k];
            if (l > L) L = l, c = g;
          }
        }
        if (!L) continue;
        for (int dy = 0; dy < CELL; dy++)
          for (int dx = 0; dx < CELL; dx++) {
            int idx = (j * CELL + dy) * px::W + i * CELL + dx;
            if (cls && cls[idx] != 0) continue;  // keep the coast and land clear
            bg[idx] = LUT[c][L];
          }
      }
  }
  uint16_t *save = px::buf;
  px::buf = bg;
  for (auto &g : grounds[view]) {
    int w = tw(g.name, 1);
    txt(g.x - w / 2 + 1, g.y - 3 + 1, g.name, C_SHADOW, 1);
    txt(g.x - w / 2, g.y - 3, g.name, C_GROUND, 1);
  }
  pcmap::draw_places(view, C_FAINT, C_TXT, C_LABEL, C_SHADOW);
  legend();
  px::buf = save;
  bg_dirty = false;
}

// ---- overlays -------------------------------------------------------------------------------------
inline void draw_top() {
  bool none = !have();
  std::string a = none ? (status == "GLOBAL FISHING WATCH" || status == "OLD DATA" ? std::string("LOADING") : status)
                       : win_name[win];
  txt_sh(8, 8, a, none ? (status == "WAITING" || status == "GLOBAL FISHING WATCH" ? C_DIM : C_NONE) : C_TXT, 2);
  if (!none) txt_sh(8, 28, win_dates[win], C_DIM, 2);
  if (!none && status == "OLD DATA") txt_sh(8 + tw(win_dates[win], 2) + 10, 32, "OLD DATA", C_NONE, 1);
  const std::string &vn = view_name[view];
  txt_sh(px::W - 8 - tw(vn, 2), 8, vn, C_TXT, 2);
  std::string g = GEAR_NAME[filter];
  txt_sh(px::W - 8 - tw(g, 2), 28, g, filter ? GEAR[filter] : C_DIM, 2);
}

inline void draw_strip() {
  px::rect(0, MAP_H, px::W, px::H - MAP_H, C_PANEL);
  px::hline(0, MAP_H, px::W, C_RULE);
  float sw = (px::W - 24) / (float) NW;
  for (int i = 0; i < NW; i++)
    px::rect(12 + (int) (i * sw) + 1, MAP_H + 4, (int) sw - 2, 3, i == win ? C_STEP : C_BAR);
  const std::string &l1 = have() ? meta1[win][filter] : std::string();
  if (l1.empty()) txt(12, MAP_H + 14, rx_ms ? "LOADING" : "WAITING FOR PC", C_DIM, 3);
  else txt(12, MAP_H + 14, fit(l1, 3, px::W - 24), filter ? GEAR[filter] : C_TXT, 3);
  if (have()) txt(12, MAP_H + 41, fit(meta2[win][filter], 2, 324), C_DIM, 2);
  txt_r(px::W - 10, MAP_H + 40, "POWERED BY", C_FAINT, 1);
  txt_r(px::W - 10, MAP_H + 50, "GLOBAL FISHING WATCH", C_FAINT, 1);
}

inline void draw_events(int vi) {
  for (int i = 0; i < nevs[win]; i++) {
    const Event &e = event(win, i);
    if (e.v != vi) continue;
    ring(e.x, e.y, 5, C_RING);
    px::disc(e.x, e.y, 2, GEAR[vessel(win, vi).cls]);
  }
}

inline int count_events(int vi) {
  int n = 0;
  for (int i = 0; i < nevs[win]; i++) n += event(win, i).v == vi;
  return n;
}

inline void draw_vessel_card(int vi) {
  const Vessel &o = vessel(win, vi);
  int y = CARD_Y;
  uint16_t c = GEAR[o.cls];
  px::rect(0, y, px::W, px::H - y, C_PANEL);
  px::rect(0, y, px::W, 4, c);
  txt_r(466, y + 16, o.flag, C_DIM, 2);
  txt(14, y + 14, fit(o.name, 3, 440 - tw(o.flag, 2)), C_TXT, 3);
  txt(14, y + 46, GEAR_NAME[o.cls], c, 2);
  char b[48];
  snprintf(b, sizeof b, "%d FISHING HOURS", o.hours);
  txt(14, y + 72, b, C_TXT, 3);
  txt(14, y + 102, o.days, C_DIM, 2);
  int ne = count_events(vi);
  if (ne) snprintf(b, sizeof b, "%d FISHING EVENTS ON THE MAP", ne);
  else snprintf(b, sizeof b, "NO EVENTS IN VIEW");
  txt(14, y + 126, b, C_FAINT, 2);
}

// Nearest named ground or town to a map point.
inline std::string nearest_name(int x, int y) {
  std::string best;
  long bd = 1L << 30;
  for (auto &g : grounds[view]) {
    long d = (long) (g.x - x) * (g.x - x) + (long) (g.y - y) * (g.y - y);
    if (d < bd) bd = d, best = g.name;
  }
  for (auto &p : pcmap::places[view]) {
    long d = (long) (p.x - x) * (p.x - x) + (long) (p.y - y) * (p.y - y);
    if (d < bd) bd = d, best = p.name;
  }
  return best;
}

inline void draw_spot_card() {
  int y = CARD_Y;
  px::rect(0, y, px::W, px::H - y, C_PANEL);
  px::rect(0, y, px::W, 4, C_RULE);
  float sum[NC + 1] = {}, tot = 0;
  int ci = spot_x / CELL, cj = spot_y / CELL, r = SPOT_R / CELL;
  for (int j = cj - r; j <= cj + r; j++)
    for (int i = ci - r; i <= ci + r; i++) {
      if (i < 0 || j < 0 || i >= GW || j >= GH || (i - ci) * (i - ci) + (j - cj) * (j - cj) > r * r) continue;
      for (int c = 1; c <= NC; c++) {
        float h = hours_of(win, layer(win, c)[j * GW + i]);
        sum[c] += h, tot += h;
      }
    }
  std::string nm = nearest_name(spot_x, spot_y);
  txt(14, y + 14, fit(nm.empty() ? std::string("OPEN WATER") : "NEAR " + nm, 3, 452), C_TXT, 3);
  char b[64];
  float mi = SPOT_R * view_mpp[view] / 100.0f;
  if (tot < 0.5f) {
    snprintf(b, sizeof b, "NO FISHING WITHIN %.0f MI", mi);
    txt(14, y + 46, b, C_DIM, 2);
  } else {
    snprintf(b, sizeof b, "ABOUT %.0f HOURS WITHIN %.0f MI", tot, mi < 1 ? 1.0f : mi);
    txt(14, y + 46, b, C_DIM, 2);
    // gear shares, largest first, as bars
    int shown = 0, yy = y + 70;
    bool used[NC + 1] = {};
    while (shown < 3) {
      int bc = 0;
      for (int c = 1; c <= NC; c++)
        if (!used[c] && sum[c] > 0 && (!bc || sum[c] > sum[bc])) bc = c;
      if (!bc || sum[bc] / tot < 0.03f) break;
      used[bc] = true;
      int pct = (int) lroundf(100 * sum[bc] / tot);
      px::rect(14, yy + 2, std::max(2, pct * 160 / 100), 10, GEAR[bc]);
      snprintf(b, sizeof b, "%d%%", pct);
      txt(184, yy, b, C_TXT, 2);
      txt(240, yy, GEAR_NAME[bc], GEAR[bc], 2);
      yy += 20, shown++;
    }
  }
  // vessels that fished near here in this window
  std::string names;
  int found = 0;
  for (int vi = 0; vi < nves[win] && found < 3; vi++)
    for (int i = 0; i < nevs[win]; i++) {
      const Event &e = event(win, i);
      if (e.v == vi && (e.x - spot_x) * (e.x - spot_x) + (e.y - spot_y) * (e.y - spot_y) <= SPOT_R * SPOT_R) {
        names += (found ? ", " : "") + std::string(vessel(win, vi).name);
        found++;
        break;
      }
    }
  if (found) txt(14, y + 134, fit(names, 1, 452), C_FAINT, 1);
}

inline void draw_list() {
  px::rect(0, 0, px::W, px::H, C_PANEL);
  char b[48];
  snprintf(b, sizeof b, "VESSELS  %s", win_name[win].c_str());
  txt(14, 16, b, C_DIM, 2);
  txt_r(466, 16, win_dates[win], C_FAINT, 2);
  if (!nves[win]) {
    txt(14, LIST_Y + 20, "NO VESSELS", C_FAINT, 3);
    return;
  }
  int pages = (nves[win] + ROWS - 1) / ROWS;
  for (int r = 0; r < ROWS; r++) {
    int i = list_page * ROWS + r;
    if (i >= nves[win]) break;
    const Vessel &o = vessel(win, i);
    int y = LIST_Y + r * ROW_H;
    if (r) px::hline(12, y - 1, px::W - 24, C_RULE);
    px::rect(0, y + 4, 6, ROW_H - 8, GEAR[o.cls]);
    txt(16, y + 6, fit(o.name, 2, 300), C_TXT, 2);
    txt(16, y + 26, GEAR_NAME[o.cls], GEAR[o.cls], 1);
    txt(16 + tw(GEAR_NAME[o.cls], 1) + 12, y + 26, o.flag, C_FAINT, 1);
    snprintf(b, sizeof b, "%d H", o.hours);
    txt_r(466, y + 12, b, C_DIM, 2);
  }
  if (pages > 1) {
    snprintf(b, sizeof b, "%d / %d", list_page + 1, pages);
    txt_r(466, px::H - 14, b, C_FAINT, 1);
  }
}

// ---- region picker ------------------------------------------------------------------------------
static const int PK_Y = 48, PK_H = 62, PK_W = 456, PK_X = 12;

inline int nviews() {
  int n = 0;
  while (n < NV && !view_name[n].empty()) n++;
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
    txt(PK_X + 16, y + (PK_H - 8) / 2 - 7, view_name[i], on ? C_TXT : C_DIM, 2);
  }
}

inline void set_view(int v) {
  if (v == view || v < 0) return;
  view = v, sel_v = -1, spot_x = -1, listing = false;
  uint8_t b = (uint8_t) v;
  view_pref.save(&b);
  bg_dirty = dirty = true;
}

inline std::string report() { return "v" + std::to_string(view); }

// ---- touch ----------------------------------------------------------------------------------
inline void handle_touch(uint32_t now) {
  px::Event e = px::poll();
  if (e == px::NONE) return;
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
    if (nviews() > 1) picking = true, listing = false;
    return;
  }
  if (listing) {
    int pages = std::max(1, (nves[win] + ROWS - 1) / ROWS);
    if (e == px::SWIPE_UP) list_page = std::min(pages - 1, list_page + 1);
    else if (e == px::SWIPE_DOWN) list_page = std::max(0, list_page - 1);
    else if (e == px::TAP && y >= LIST_Y) {
      int i = list_page * ROWS + (y - LIST_Y) / ROW_H;
      if (i < nves[win]) sel_v = i, spot_x = -1, card_ms = now;
      listing = false;
    } else {
      listing = false;
    }
    return;
  }
  bool card = sel_v >= 0 || spot_x >= 0;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    int d = e == px::SWIPE_LEFT ? 1 : -1;
    if (sel_v >= 0 && y >= CARD_Y && nves[win]) {
      sel_v = (sel_v + d + nves[win]) % nves[win], card_ms = now;
    } else {
      int w = std::max(0, std::min(NW - 1, win + d));
      if (w != win) win = w, sel_v = -1, bg_dirty = true;
    }
    return;
  }
  if (e == px::SWIPE_UP || e == px::SWIPE_DOWN) {
    filter = (filter + (e == px::SWIPE_UP ? 1 : NC) ) % (NC + 1);
    bg_dirty = true;
    return;
  }
  // tap
  if (card && y >= CARD_Y) {
    sel_v = -1, spot_x = -1;
    return;
  }
  if (y >= MAP_H) {
    listing = true, list_page = 0;
    return;
  }
  if (y >= LEG_Y) {
    int c = x / (px::W / NC) + 1;
    filter = filter == c ? 0 : c;
    bg_dirty = true;
    return;
  }
  if (y < 48 && x > 260) {
    set_view(nviews() ? (view + 1) % nviews() : 0);
    return;
  }
  sel_v = -1;
  spot_x = x, spot_y = y, card_ms = now;
}

// ---- entry points ---------------------------------------------------------------------------------
inline void init() {
  C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x8A9BB0), C_FAINT = px::hex(0x56687E);
  C_PANEL = px::hex(0x0D1925), C_RULE = px::hex(0x233649), C_SHADOW = px::hex(0x02060A);
  C_BAR = px::hex(0x1B2D40), C_STEP = px::hex(0xFFB547), C_NONE = px::hex(0xFF6B5E);
  C_RING = px::hex(0xF4F7FA), C_GROUND = px::hex(0x5F8FA8), C_LABEL = px::hex(0x6E8096);
  static const uint32_t MAPC[7] = {0x06101B, 0x1A2226, 0x4F7F78, 0x2F5870, 0x3A4B5E, 0x5A6C84, 0x232E2C};
  for (int i = 0; i < 7; i++) MAP_PAL[i] = px::hex(MAPC[i]);
  for (int c = 0; c <= NC; c++) {
    GEAR[c] = px::hex(GEAR_HEX[c]);
    for (int l = 0; l < 16; l++) LUT[c][l] = px::mix(MAP_PAL[0], GEAR[c], l ? 0.22f + 0.78f * l / 15.0f : 0);
  }
  pcmap::init();
  lvl = (uint8_t *) heap_caps_malloc((size_t) NW * NC * GC, MALLOC_CAP_SPIRAM);
  bg = (uint16_t *) heap_caps_malloc(2 * px::W * MAP_H, MALLOC_CAP_SPIRAM);
  ves = (Vessel *) heap_caps_malloc(sizeof(Vessel) * NW * MAXV, MALLOC_CAP_SPIRAM);
  evs = (Event *) heap_caps_malloc(sizeof(Event) * NW * MAXE, MALLOC_CAP_SPIRAM);
  if (lvl) memset(lvl, 0, (size_t) NW * NC * GC);
  view_pref = esphome::global_preferences->make_preference<uint8_t>(0x46495348u, true);
  uint8_t b;
  if (view_pref.load(&b) && b < NV) view = b;
}

inline void frame() {
  if (!bg || !lvl || !ves || !evs) return;
  uint32_t now = esphome::millis();
  handle_touch(now);
  if (picking) {
    if (dirty) draw_picker(), px::present(), dirty = false;
    return;
  }
  if (listing) {
    if (dirty) draw_list(), px::present(), dirty = false;
    return;
  }
  if ((sel_v >= 0 || spot_x >= 0) && now - card_ms > CARD_MS) sel_v = -1, spot_x = -1, dirty = true;
  if (rx_ms && now - rx_ms > 26 * 3600000u && status != "NO DATA") status = "NO DATA", dirty = true;
  if (bg_dirty) build_bg(), dirty = true;
  if (!dirty) return;
  dirty = false;
  memcpy(px::buf, bg, 2 * px::W * MAP_H);
  if (sel_v >= 0 && sel_v < nves[win]) draw_events(sel_v);
  if (spot_x >= 0) ring(spot_x, spot_y, SPOT_R, C_RING);
  draw_top();
  if (sel_v >= 0 && sel_v < nves[win]) draw_vessel_card(sel_v);
  else if (spot_x >= 0 && have()) draw_spot_card();
  else draw_strip();
  px::present();
}

}  // namespace fishing
