// Motus: tagged birds, bats and insects heard by the Motus Wildlife Tracking System's radio towers (motus.org, run
// by Birds Canada), over Maine, the Gulf of Maine and the Maritimes, New England, the Bay of Fundy, Delaware Bay and
// the Atlantic flyway.
// Towers are small mast symbols: active ones lit, inactive ones dim, towers that heard a tag in the last 7 days
// pulse. Each tagged animal's moves are drawn tower to tower in its group's colour (shorebirds, songbirds,
// seabirds, owls and hawks, bats, insects, other), newer tracks brighter. Top left: the window and its dates; top
// right: the region and LIVE or ARCHIVE. Bottom strip: detections in the last day and week and the latest one.
// Touch: tap a tower for its card (what it heard), tap a track for the animal's card (species, which tower heard
// it and when, where it was heard before and how far it went, the project that tagged it); swipe left/right on a
// track card for the animal's earlier/later moves; tap a card to close it. Swipe left/right on the map for the
// window (7 days, 30 days, 12 months, all years); swipe up/down, or tap the legend, for one group. Tap the strip for
// the list of detections. Tap the region name for the next region; hold for the region picker. The region is
// remembered and reported to the PC (View text sensor, "v<index>"), which sends that region's data.
// Full 480x480 through pixels.h (no LVGL); base maps from pcmap.h. Data: companion/sensecap/motus.py through the
// set_motus action (tab-separated lines: base, places, view, sel, win, tw, an, hop, vis, strip, info).
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#define PCMAP_H 420
#define PCMAP_NV 6
#include "pixels.h"
#include "pcmap.h"
#include "esphome/core/preferences.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace motus {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "motus.h must be included before pixels.h");

static const int MAP_H = pcmap::MAP_H, NV = pcmap::NV, NW = 4, NC = 7;
static const int MAXT = 1000, MAXA = 520, MAXH = 720, MAXS = 920;
static const int CARD_Y = 292, LEG_Y = MAP_H - 24, LIST_Y = 52, ROW_H = 42, ROWS = 10;
static const uint32_t CARD_MS = 120000;
static const int WIN_TOP[NW] = {1, 2, 3, 4};  // highest level shown in each window
static const uint32_t CLS_HEX[NC + 1] = {0x8A9BB0, 0xF2B84B, 0x7BE37B, 0x4FC3F7, 0xFF8A3D, 0xE86AD8, 0xB89CFF, 0xC4CED8};
static const char *CLS_NAME[NC + 1] = {"ALL GROUPS", "SHOREBIRDS", "SONGBIRDS", "SEABIRDS", "OWLS AND HAWKS",
                                       "BATS", "INSECTS", "OTHER"};
static const char *CLS_SHORT[NC + 1] = {"ALL", "SHORE", "SONG", "SEA", "RAPTOR", "BAT", "INSECT", "OTHER"};
static const float LVL_BRIGHT[5] = {1.0f, 1.0f, 0.85f, 0.62f, 0.42f};

struct Tower {
  int16_t x, y;
  uint8_t st;  // bit 0 active, bit 1 heard something in the last 7 days
  char last[10], name[24];
};
struct Animal {
  char name[32], project[42], tagged[26];
  uint8_t cls;
};
struct Hop {
  uint16_t a, f, t, mi;
  uint8_t lvl;
  char dur[10], when[14];
};
struct Vis {
  uint16_t t, a;
  int16_t hop;
  uint8_t lvl;
  char when[14];
};

inline uint16_t C_TXT, C_DIM, C_FAINT, C_PANEL, C_RULE, C_SHADOW, C_BAR, C_STEP, C_NONE, C_LIVE, C_ARCH, C_RING;
inline uint16_t C_MAST_ON, C_MAST_OFF, C_LIGHT, C_LABEL;
inline uint16_t CLS[NC + 1], CLS_LVL[NC + 1][5], CLS_DIM[NC + 1], MAP_PAL[7];
inline std::string view_name[NV];
inline int view_mpp[NV] = {};
inline Tower *tw = nullptr;
inline Animal *an = nullptr;
inline Hop *hops = nullptr;
inline Vis *vis = nullptr;
inline int ntw = 0, nan_ = 0, nhop = 0, nvis = 0;
inline uint16_t *bg = nullptr;
inline int sel_view = -1;
inline std::string win_name[NW], win_dates[NW], strip1, strip2, strip3, status = "WAITING", asof;
inline int strip_cls = 7;
inline int view = 0, win = 2, filter = 0, sel_tower = -1, sel_hop = -1, list_page = 0;
inline bool picking = false, listing = false, dirty = true, bg_dirty = true;
inline esphome::ESPPreferenceObject view_pref;
inline uint32_t rx_ms = 0, card_ms = 0, anim_ms = 0;

inline bool have() { return sel_view == view; }

inline int tw_(const std::string &s, int sc) { return s.empty() ? 0 : px::text_width(s.c_str(), sc); }
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_r(int xr, int y, const std::string &s, uint16_t c, int sc) { txt(xr - tw_(s, sc), y, s, c, sc); }
inline void txt_sh(int x, int y, const std::string &s, uint16_t c, int sc) {
  px::text(x + 1, y + 1, s.c_str(), C_SHADOW, sc);
  px::text(x, y, s.c_str(), c, sc);
}
inline std::string fit(const std::string &s, int sc, int width) {
  int n = (width + sc) / (6 * sc);
  return (int) s.size() <= n ? s : s.substr(0, std::max(0, n));
}
// The largest scale (3, then 2, then 1) at which s fits in width.
inline int scale_for(const std::string &s, int width) {
  for (int sc = 3; sc > 1; sc--)
    if (tw_(s, sc) <= width) return sc;
  return 1;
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
inline bool on_map(int x, int y) { return x >= 0 && y >= 0 && x < px::W && y < LEG_Y; }
inline bool shown(const Hop &h) {
  return h.lvl <= WIN_TOP[win] && h.a < nan_ && (!filter || an[h.a].cls == filter);
}
inline bool shown(const Vis &v) {
  return v.lvl <= WIN_TOP[win] && v.a < nan_ && (!filter || an[v.a].cls == filter);
}

// ---- data from the PC ---------------------------------------------------------------------------
template <class F> inline void each_item(const std::string &s, F f) {
  size_t a = 0;
  while (a < s.size()) {
    size_t b = s.find(';', a);
    if (b == std::string::npos) b = s.size();
    if (b > a) f(s.substr(a, b - a));
    a = b + 1;
  }
}
inline void copy(char *dst, size_t n, const std::string &s) { snprintf(dst, n, "%s", s.c_str()); }

inline void clear_region() {
  ntw = nan_ = nhop = nvis = 0;
  sel_tower = sel_hop = -1;
  listing = false;
  strip1 = strip2 = strip3 = "";
}

// "tw start x,y,state,last,name;..."
inline void take_towers(int start, const std::string &s) {
  int i = start;
  each_item(s, [&](const std::string &it) {
    int x, y, st, used = 0;
    if (i >= MAXT || sscanf(it.c_str(), "%d,%d,%d,%n", &x, &y, &st, &used) < 3 || !used) return;
    Tower &t = tw[i++];
    t.x = (int16_t) std::max(-9999, std::min(9999, x)), t.y = (int16_t) std::max(-9999, std::min(9999, y));
    t.st = (uint8_t) st;
    std::string rest = it.substr(used);
    size_t c = rest.find(',');
    copy(t.last, sizeof t.last, c == std::string::npos ? "" : rest.substr(0, c));
    copy(t.name, sizeof t.name, c == std::string::npos ? rest : rest.substr(c + 1));
  });
  ntw = std::max(ntw, i);
}

// "an start name|class|project|tagged;..."
inline void take_animals(int start, const std::string &s) {
  int i = start;
  each_item(s, [&](const std::string &it) {
    if (i >= MAXA) return;
    std::string f[4];
    int n = 0;
    size_t p = 0;
    while (n < 4) {
      size_t q = it.find('|', p);
      f[n++] = it.substr(p, q == std::string::npos ? std::string::npos : q - p);
      if (q == std::string::npos) break;
      p = q + 1;
    }
    Animal &a = an[i++];
    copy(a.name, sizeof a.name, f[0]);
    a.cls = (uint8_t) std::max(1, std::min(NC, atoi(f[1].c_str())));
    copy(a.project, sizeof a.project, n > 2 ? f[2] : "");
    copy(a.tagged, sizeof a.tagged, n > 3 ? f[3] : "");
  });
  nan_ = std::max(nan_, i);
}

// "hop start animal,from,to,level,miles,dur,when;..."
inline void take_hops(int start, const std::string &s) {
  int i = start;
  each_item(s, [&](const std::string &it) {
    int a, f, t, l, mi, used = 0;
    if (i >= MAXH || sscanf(it.c_str(), "%d,%d,%d,%d,%d,%n", &a, &f, &t, &l, &mi, &used) < 5 || !used) return;
    if (a < 0 || a >= MAXA || f < 0 || f >= MAXT || t < 0 || t >= MAXT) return;
    Hop &h = hops[i++];
    h.a = a, h.f = f, h.t = t, h.lvl = (uint8_t) std::max(0, std::min(4, l)), h.mi = (uint16_t) std::min(65535, mi);
    std::string rest = it.substr(used);
    size_t c = rest.find(',');
    copy(h.dur, sizeof h.dur, rest.substr(0, c));
    copy(h.when, sizeof h.when, c == std::string::npos ? "" : rest.substr(c + 1));
  });
  nhop = std::max(nhop, i);
}

// "vis start tower,animal,level,hop,when;..."
inline void take_vis(int start, const std::string &s) {
  int i = start;
  each_item(s, [&](const std::string &it) {
    int t, a, l, h, used = 0;
    if (i >= MAXS || sscanf(it.c_str(), "%d,%d,%d,%d,%n", &t, &a, &l, &h, &used) < 4 || !used) return;
    if (t < 0 || t >= MAXT || a < 0 || a >= MAXA) return;
    Vis &v = vis[i++];
    v.t = t, v.a = a, v.lvl = (uint8_t) std::max(0, std::min(4, l)), v.hop = (int16_t) (h < MAXH ? h : -1);
    copy(v.when, sizeof v.when, it.substr(used));
  });
  nvis = std::max(nvis, i);
}

inline void update(const std::string &data) {
  std::string f[5];
  size_t p = 0;
  while (p < data.size()) {
    size_t end = data.find('\n', p);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(p, end - p);
    p = end + 1;
    int n = px::split(line, f, 5);
    int a = n > 1 ? atoi(f[1].c_str()) : 0, b = n > 2 ? atoi(f[2].c_str()) : 0;
    bool vok = a >= 0 && a < NV, fresh = sel_view == view;
    if (n >= 4 && f[0] == "base") {
      pcmap::take_base(a, b, f[3]);
      if (a == view) bg_dirty = true;
    } else if (n >= 3 && f[0] == "places" && vok) {
      pcmap::take_places(a, f[2]);
      if (a == view) bg_dirty = true;
    } else if (n >= 3 && f[0] == "view" && vok) {
      view_name[a] = f[2];
      if (n >= 4) view_mpp[a] = atoi(f[3].c_str());
    } else if (n >= 2 && f[0] == "sel" && vok) {
      clear_region();
      sel_view = a;
      bg_dirty = true;
    } else if (n >= 4 && f[0] == "win" && a >= 0 && a < NW) {
      win_name[a] = f[2], win_dates[a] = f[3];
    } else if (n >= 3 && f[0] == "tw") {
      take_towers(a, f[2]), bg_dirty = true;
    } else if (n >= 3 && f[0] == "an") {
      take_animals(a, f[2]), bg_dirty = true;
    } else if (n >= 3 && f[0] == "hop") {
      take_hops(a, f[2]), bg_dirty = true;
    } else if (n >= 3 && f[0] == "vis") {
      take_vis(a, f[2]);
    } else if (n >= 2 && f[0] == "strip") {
      strip1 = f[1];
      std::string s2 = n > 2 ? f[2] : "";
      size_t bar = s2.find('|');
      strip_cls = bar == std::string::npos ? 7 : std::max(1, std::min(NC, atoi(s2.c_str())));
      strip2 = bar == std::string::npos ? s2 : s2.substr(bar + 1);
      strip3 = n > 3 ? f[3] : "";
    } else if (n >= 2 && f[0] == "info") {
      status = f[1];
      asof = n > 2 ? f[2] : "";
    }
    (void) fresh;
  }
  rx_ms = esphome::millis();
  dirty = true;
}

// ---- the map ----------------------------------------------------------------------------------------
inline void mast(int x, int y, uint8_t st) {
  if (!on_map(x, y)) return;
  uint16_t c = (st & 1) ? C_MAST_ON : C_MAST_OFF;
  if (view_mpp[view] > 200) {  // wide views: a dot, lit or not
    if (st & 1) px::rect(x - 1, y - 1, 2, 2, C_LIGHT);
    else px::put(x, y, c);
    return;
  }
  px::line(x - 2, y + 2, x, y - 5, c);
  px::line(x + 2, y + 2, x, y - 5, c);
  px::hline(x - 1, y - 1, 3, c);
  if (st & 1) px::rect(x - 1, y - 7, 3, 2, C_LIGHT);
}

inline void thick_line(int x0, int y0, int x1, int y1, uint16_t c) {
  px::line(x0, y0, x1, y1, c);
  if (abs(x1 - x0) > abs(y1 - y0)) px::line(x0, y0 + 1, x1, y1 + 1, c);
  else px::line(x0 + 1, y0, x1 + 1, y1, c);
}

inline void legend() {
  darken(0, LEG_Y, px::W, MAP_H - LEG_Y);
  int cw = px::W / NC;
  for (int c = 1; c <= NC; c++) {
    int x = (c - 1) * cw + 2;
    bool on = filter == c, dim = filter && !on;
    if (on) px::rect(x, LEG_Y + 2, cw - 4, MAP_H - LEG_Y - 4, C_RULE);
    px::rect(x + 5, LEG_Y + 8, 9, 9, dim ? CLS_DIM[c] : CLS[c]);
    txt(x + 18, LEG_Y + 9, CLS_SHORT[c], on ? C_TXT : dim ? C_FAINT : C_DIM, 1);
  }
}

inline void build_bg() {
  pcmap::compose(view, bg, MAP_PAL);
  uint16_t *save = px::buf;
  px::buf = bg;
  pcmap::draw_places(view, C_FAINT, C_TXT, C_LABEL, C_SHADOW);
  if (have()) {
    int sel_a = sel_hop >= 0 ? hops[sel_hop].a : -1;
    // tracks, oldest first so the newest lie on top; with an animal picked, the rest stay dim
    for (int lv = 4; lv >= 0; lv--)
      for (int i = nhop - 1; i >= 0; i--) {
        const Hop &h = hops[i];
        if (h.lvl != lv || !shown(h)) continue;
        const Tower &a = tw[h.f], &b = tw[h.t];
        uint8_t c = an[h.a].cls;
        px::line(a.x, a.y, b.x, b.y, sel_a >= 0 ? CLS_DIM[c] : CLS_LVL[c][lv]);
      }
    for (int pass = 0; pass < 2; pass++)  // inactive towers first, lit ones on top
      for (int i = 0; i < ntw; i++)
        if ((tw[i].st & 1) == pass) mast(tw[i].x, tw[i].y, tw[i].st);
  }
  legend();
  px::buf = save;
  bg_dirty = false;
}

// ---- overlays ---------------------------------------------------------------------------------------
inline void draw_pulses(uint32_t now) {
  if (!have()) return;
  for (int i = 0; i < ntw; i++) {
    const Tower &t = tw[i];
    if (!(t.st & 2) || !on_map(t.x, t.y)) continue;
    int ph = (int) ((now / 100 + i * 5) % 16);
    uint16_t c = px::mix(MAP_PAL[0], C_LIGHT, 1.0f - ph / 16.0f);
    ring(t.x, t.y - 6, 3 + ph, c);
    px::rect(t.x - 1, t.y - 7, 3, 2, C_LIGHT);
  }
}

inline void draw_selected() {
  if (sel_hop >= 0 && sel_hop < nhop) {
    int a = hops[sel_hop].a;
    uint16_t c = CLS[an[a].cls];
    for (int i = 0; i < nhop; i++) {
      const Hop &h = hops[i];
      if (h.a != a || h.lvl > WIN_TOP[win]) continue;
      thick_line(tw[h.f].x, tw[h.f].y, tw[h.t].x, tw[h.t].y, i == sel_hop ? C_TXT : c);
    }
    for (int i = 0; i < nhop; i++) {
      const Hop &h = hops[i];
      if (h.a != a || h.lvl > WIN_TOP[win]) continue;
      px::disc(tw[h.f].x, tw[h.f].y, 2, c);
      px::disc(tw[h.t].x, tw[h.t].y, 2, c);
    }
    const Hop &h = hops[sel_hop];
    ring(tw[h.t].x, tw[h.t].y, 7, C_RING);
    ring(tw[h.f].x, tw[h.f].y, 5, C_DIM);
  } else if (sel_tower >= 0 && sel_tower < ntw) {
    ring(tw[sel_tower].x, tw[sel_tower].y - 2, 9, C_RING);
  }
}

inline void draw_top() {
  bool none = !have();
  std::string a = none ? std::string(status == "WAITING" ? "WAITING" : "LOADING") : win_name[win];
  // keep the text readable over busy maps
  darken(0, 0, std::max(tw_(a, 2), none ? 0 : tw_(win_dates[win], 2)) + 16, none ? 28 : 46);
  const std::string &vn0 = view_name[view];
  int rw = std::max(tw_(vn0, 2), std::max(tw_(status, 2), tw_(asof, 1))) + 16;
  darken(px::W - rw, 0, rw, asof.empty() ? 46 : 58);
  txt_sh(8, 8, a, none ? C_DIM : C_TXT, 2);
  if (!none) txt_sh(8, 28, win_dates[win], C_DIM, 2);
  const std::string &vn = view_name[view];
  txt_sh(px::W - 8 - tw_(vn, 2), 8, vn, C_TXT, 2);
  if (status == "LIVE" || status == "ARCHIVE") {
    txt_sh(px::W - 8 - tw_(status, 2), 28, status, status == "LIVE" ? C_LIVE : C_ARCH, 2);
    if (!asof.empty()) txt_sh(px::W - 8 - tw_(asof, 1), 48, asof, C_DIM, 1);
  } else if (status == "NO DATA") {
    txt_sh(px::W - 8 - tw_(status, 2), 28, status, C_NONE, 2);
  }
}

inline void draw_strip() {
  px::rect(0, MAP_H, px::W, px::H - MAP_H, C_PANEL);
  px::hline(0, MAP_H, px::W, C_RULE);
  float sw = (px::W - 24) / (float) NW;
  for (int i = 0; i < NW; i++)
    px::rect(12 + (int) (i * sw) + 1, MAP_H + 4, (int) sw - 2, 3, i == win ? C_STEP : C_BAR);
  if (!have() || strip1.empty()) {
    txt(12, MAP_H + 20, rx_ms ? "LOADING" : "WAITING FOR PC", C_DIM, 3);
  } else {
    txt(12, MAP_H + 13, fit(strip1, 2, 456), C_TXT, 2);
    txt(12, MAP_H + 32, fit(strip2, 2, 360), CLS[strip_cls], 2);
    txt(12, MAP_H + 51, fit(strip3, 1, 360), C_DIM, 1);
  }
  txt_r(px::W - 10, MAP_H + 40, "MOTUS", C_FAINT, 1);
  txt_r(px::W - 10, MAP_H + 51, "BIRDS CANADA", C_FAINT, 1);
}

inline void card_top(int y, uint16_t c, const std::string &title) {
  px::rect(0, y, px::W, px::H - y, C_PANEL);
  px::rect(0, y, px::W, 4, c);
  int sc = scale_for(title, 452);
  txt(14, y + 14 + (3 - sc) * 3, fit(title, sc, 452), C_TXT, sc);
}

inline void draw_hop_card(int hi) {
  const Hop &h = hops[hi];
  const Animal &a = an[h.a];
  uint16_t c = CLS[a.cls];
  int y = CARD_Y;
  card_top(y, c, a.name);
  txt(14, y + 44, CLS_NAME[a.cls], c, 1);
  int moves = 0, idx = 0;
  for (int i = nhop - 1; i >= 0; i--)
    if (hops[i].a == h.a && hops[i].lvl <= WIN_TOP[win]) moves++, idx += i >= hi;
  char b[64];
  if (moves > 1) {
    snprintf(b, sizeof b, "MOVE %d OF %d", idx, moves);
    txt_r(466, y + 44, b, C_FAINT, 1);
  }
  txt(14, y + 60, "HEARD AT", C_FAINT, 1);
  txt_r(466, y + 72, h.when, C_TXT, 2);
  txt(14, y + 72, fit(tw[h.t].name, 2, 452 - tw_(h.when, 2) - 12), C_TXT, 2);
  txt(14, y + 94, "BEFORE", C_FAINT, 1);
  txt(14, y + 106, fit(tw[h.f].name, 2, 452), C_DIM, 2);
  snprintf(b, sizeof b, "%u MI IN %s", h.mi, h.dur);
  txt(14, y + 128, b, C_TXT, 2);
  if (a.project[0]) {
    txt(14, y + 152, "PROJECT", C_FAINT, 1);
    txt(68, y + 152, fit(a.project, 1, 398), C_DIM, 1);
  }
  if (a.tagged[0]) {
    txt(14, y + 166, "TAGGED", C_FAINT, 1);
    txt(68, y + 166, a.tagged, C_DIM, 1);
  }
}

inline void draw_tower_card(int ti) {
  const Tower &t = tw[ti];
  int y = CARD_Y;
  card_top(y, (t.st & 1) ? C_LIGHT : C_MAST_OFF, t.name);
  txt(14, y + 46, (t.st & 1) ? "ACTIVE" : "INACTIVE", (t.st & 1) ? C_LIVE : C_DIM, 2);
  if (t.last[0]) {
    std::string l = std::string("LAST DATA ") + t.last;
    txt_r(466, y + 46, l, C_DIM, 2);
  }
  int n = 0;
  for (int i = 0; i < nvis; i++) n += vis[i].t == ti && shown(vis[i]);
  char b[64];
  snprintf(b, sizeof b, "%d DETECTION%s  %s", n, n == 1 ? "" : "S", win_name[win].c_str());
  txt(14, y + 68, b, C_TXT, 2);
  int row = 0;
  for (int i = 0; i < nvis && row < 3; i++) {
    const Vis &v = vis[i];
    if (v.t != ti || !shown(v)) continue;
    int yy = y + 94 + row * 30;
    const Animal &a = an[v.a];
    txt_r(466, yy + 3, v.when, C_DIM, 1);
    txt(14, yy, fit(a.name, 2, 452 - tw_(v.when, 1) - 10), CLS[a.cls], 2);
    if (v.hop >= 0 && v.hop < nhop) {
      snprintf(b, sizeof b, "FROM %s  %u MI", tw[hops[v.hop].f].name, hops[v.hop].mi);
      txt(14, yy + 17, fit(b, 1, 452), C_FAINT, 1);
    }
    row++;
  }
  if (!n) txt(14, y + 98, "NOTHING HEARD IN THIS WINDOW", C_FAINT, 2);
}

inline int list_count() {
  int n = 0;
  for (int i = 0; i < nvis; i++) n += shown(vis[i]);
  return n;
}
inline int list_item(int k) {  // k-th shown detection
  for (int i = 0; i < nvis; i++)
    if (shown(vis[i]) && k-- == 0) return i;
  return -1;
}

inline void draw_list() {
  px::rect(0, 0, px::W, px::H, C_PANEL);
  char b[64];
  snprintf(b, sizeof b, "DETECTIONS  %s", win_name[win].c_str());
  txt(14, 16, b, C_DIM, 2);
  if (filter) txt_r(466, 16, CLS_NAME[filter], CLS[filter], 2);
  int n = list_count();
  if (!n) {
    txt(14, LIST_Y + 20, "NONE IN THIS WINDOW", C_FAINT, 3);
    return;
  }
  int pages = (n + ROWS - 1) / ROWS;
  for (int r = 0; r < ROWS; r++) {
    int i = list_item(list_page * ROWS + r);
    if (i < 0) break;
    const Vis &v = vis[i];
    const Animal &a = an[v.a];
    int y = LIST_Y + r * ROW_H;
    if (r) px::hline(12, y - 1, px::W - 24, C_RULE);
    px::rect(0, y + 4, 6, ROW_H - 8, CLS[a.cls]);
    txt_r(466, y + 8, v.when, C_DIM, 1);
    txt(16, y + 6, fit(a.name, 2, 440 - tw_(v.when, 1)), C_TXT, 2);
    txt(16, y + 26, fit(tw[v.t].name, 1, 440), CLS[a.cls], 1);
  }
  if (pages > 1) {
    snprintf(b, sizeof b, "%d / %d", list_page + 1, pages);
    txt_r(466, px::H - 14, b, C_FAINT, 1);
  }
}

// ---- region picker ----------------------------------------------------------------------------------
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
  view = v, sel_hop = sel_tower = -1, listing = false;
  uint8_t b = (uint8_t) v;
  view_pref.save(&b);
  bg_dirty = dirty = true;
}

inline std::string report() { return "v" + std::to_string(view); }

// ---- touch ------------------------------------------------------------------------------------------
inline float seg_dist2(float px_, float py_, float x0, float y0, float x1, float y1) {
  float dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy;
  float t = l2 > 0 ? ((px_ - x0) * dx + (py_ - y0) * dy) / l2 : 0;
  t = std::max(0.0f, std::min(1.0f, t));
  float ex = x0 + t * dx - px_, ey = y0 + t * dy - py_;
  return ex * ex + ey * ey;
}

inline void pick(int x, int y, uint32_t now) {
  int best = -1;
  long bd = 11 * 11;
  for (int i = 0; i < ntw; i++) {
    if (!on_map(tw[i].x, tw[i].y)) continue;
    long d = (long) (tw[i].x - x) * (tw[i].x - x) + (long) (tw[i].y - 2 - y) * (tw[i].y - 2 - y);
    if (d < bd) bd = d, best = i;
  }
  if (best >= 0) {
    sel_tower = best, sel_hop = -1, card_ms = now, bg_dirty = true;
    return;
  }
  float hd = 8 * 8;
  int hb = -1;
  for (int i = 0; i < nhop; i++) {
    if (!shown(hops[i])) continue;
    const Hop &h = hops[i];
    float d = seg_dist2(x, y, tw[h.f].x, tw[h.f].y, tw[h.t].x, tw[h.t].y);
    if (d < hd) hd = d, hb = i;  // hops come newest first: ties keep the newest
  }
  if (hb >= 0) {
    sel_hop = hb, sel_tower = -1, card_ms = now, bg_dirty = true;
  } else if (sel_hop >= 0 || sel_tower >= 0) {
    sel_hop = sel_tower = -1, bg_dirty = true;
  }
}

// The same animal's next (d = -1, later) or previous (d = +1, earlier) move in the window.
inline void step_hop(int d) {
  int a = hops[sel_hop].a;
  for (int i = sel_hop + d; i >= 0 && i < nhop; i += d)
    if (hops[i].a == a && hops[i].lvl <= WIN_TOP[win]) {
      sel_hop = i;
      return;
    }
}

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
    int pages = std::max(1, (list_count() + ROWS - 1) / ROWS);
    if (e == px::SWIPE_UP) list_page = std::min(pages - 1, list_page + 1);
    else if (e == px::SWIPE_DOWN) list_page = std::max(0, list_page - 1);
    else if (e == px::TAP && y >= LIST_Y) {
      int i = list_item(list_page * ROWS + (y - LIST_Y) / ROW_H);
      if (i >= 0) {
        if (vis[i].hop >= 0 && vis[i].hop < nhop) sel_hop = vis[i].hop, sel_tower = -1;
        else sel_tower = vis[i].t, sel_hop = -1;
        card_ms = now, bg_dirty = true;
      }
      listing = false;
    } else {
      listing = false;
    }
    return;
  }
  bool card = sel_hop >= 0 || sel_tower >= 0;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    if (sel_hop >= 0 && y >= CARD_Y) {
      step_hop(e == px::SWIPE_LEFT ? -1 : 1);
      card_ms = now;
    } else {
      int w = std::max(0, std::min(NW - 1, win + (e == px::SWIPE_LEFT ? 1 : -1)));
      if (w != win) {
        win = w, bg_dirty = true;
        if (sel_hop >= 0 && hops[sel_hop].lvl > WIN_TOP[win]) sel_hop = -1;
      }
    }
    return;
  }
  if (e == px::SWIPE_UP || e == px::SWIPE_DOWN) {
    filter = (filter + (e == px::SWIPE_UP ? 1 : NC)) % (NC + 1);
    if (sel_hop >= 0 && filter && an[hops[sel_hop].a].cls != filter) sel_hop = -1;
    bg_dirty = true;
    return;
  }
  // tap
  if (card && y >= CARD_Y) {
    sel_hop = sel_tower = -1, bg_dirty = true;
    return;
  }
  if (y >= MAP_H) {
    listing = true, list_page = 0;
    return;
  }
  if (y >= LEG_Y) {
    int c = x / (px::W / NC) + 1;
    if (c > NC) c = NC;
    filter = filter == c ? 0 : c;
    if (sel_hop >= 0 && filter && an[hops[sel_hop].a].cls != filter) sel_hop = -1;
    bg_dirty = true;
    return;
  }
  if (y < 44 && x > 260) {
    set_view(nviews() ? (view + 1) % nviews() : 0);
    return;
  }
  if (have()) pick(x, y, now);
}

// ---- entry points -----------------------------------------------------------------------------------
inline void init() {
  C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x8A9BB0), C_FAINT = px::hex(0x56687E);
  C_PANEL = px::hex(0x0D1925), C_RULE = px::hex(0x233649), C_SHADOW = px::hex(0x02060A);
  C_BAR = px::hex(0x1B2D40), C_STEP = px::hex(0xFFB547), C_NONE = px::hex(0xFF6B5E);
  C_LIVE = px::hex(0x7BE37B), C_ARCH = px::hex(0xFFB547), C_RING = px::hex(0xF4F7FA);
  C_MAST_ON = px::hex(0xC8D2DC), C_MAST_OFF = px::hex(0x4A5868), C_LIGHT = px::hex(0xFFD45C);
  C_LABEL = px::hex(0x6E8096);
  static const uint32_t MAPC[7] = {0x06101B, 0x1A2226, 0x4F7F78, 0x2F5870, 0x3A4B5E, 0x5A6C84, 0x232E2C};
  for (int i = 0; i < 7; i++) MAP_PAL[i] = px::hex(MAPC[i]);
  for (int c = 0; c <= NC; c++) {
    CLS[c] = px::hex(CLS_HEX[c]);
    CLS_DIM[c] = px::mix(MAP_PAL[1], CLS[c], 0.28f);
    for (int l = 0; l < 5; l++) CLS_LVL[c][l] = px::mix(MAP_PAL[0], CLS[c], LVL_BRIGHT[l]);
  }
  pcmap::init();
  bg = (uint16_t *) heap_caps_malloc(2 * px::W * px::H, MALLOC_CAP_SPIRAM);  // full height: tracks may run past the map
  tw = (Tower *) heap_caps_malloc(sizeof(Tower) * MAXT, MALLOC_CAP_SPIRAM);
  an = (Animal *) heap_caps_malloc(sizeof(Animal) * MAXA, MALLOC_CAP_SPIRAM);
  hops = (Hop *) heap_caps_malloc(sizeof(Hop) * MAXH, MALLOC_CAP_SPIRAM);
  vis = (Vis *) heap_caps_malloc(sizeof(Vis) * MAXS, MALLOC_CAP_SPIRAM);
  view_pref = esphome::global_preferences->make_preference<uint8_t>(0x4D4F5455u, true);
  uint8_t b;
  if (view_pref.load(&b) && b < NV) view = b;
}

inline void frame() {
  if (!bg || !tw || !an || !hops || !vis) return;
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
  if ((sel_hop >= 0 || sel_tower >= 0) && now - card_ms > CARD_MS) sel_hop = sel_tower = -1, bg_dirty = true;
  if (rx_ms && now - rx_ms > 26 * 3600000u && status != "NO DATA") status = "NO DATA", dirty = true;
  if (sel_hop >= nhop || sel_tower >= ntw) sel_hop = sel_tower = -1, bg_dirty = true;
  if (bg_dirty) build_bg(), dirty = true;
  bool pulsing = false;
  if (have())
    for (int i = 0; i < ntw && !pulsing; i++) pulsing = (tw[i].st & 2) && on_map(tw[i].x, tw[i].y);
  if (pulsing && now - anim_ms >= 200) anim_ms = now, dirty = true;
  if (!dirty) return;
  dirty = false;
  memcpy(px::buf, bg, 2 * px::W * MAP_H);
  draw_pulses(now);
  draw_selected();
  draw_top();
  if (sel_hop >= 0) draw_hop_card(sel_hop);
  else if (sel_tower >= 0) draw_tower_card(sel_tower);
  else draw_strip();
  px::present();
}

}  // namespace motus
