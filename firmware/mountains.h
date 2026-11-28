// Mountains: Sunday River, Sugarloaf and Saddleback, one page each, and a page comparing the three.
// A stylised trail map (uphill is up) from OpenStreetMap piste data (mountains_map.h, ODbL): lifts and trails
// lit in their colours when open, dim when closed; peaks named. Top: mountain, open/closed and hours.
// Panel: lifts and trails open, new snow 24 h / 48 h / 7 d and base depth, surface, summit and base
// temperature and wind, snowmaking, grooming and hours. Snow falls over the map when it is snowing at the summit.
// Touch: swipe left/right = next/previous page; tap a lift or trail = its name and status (lit white for a
// while); tap a mountain on the compare page = its page.
// Full 480x480 through pixels.h (no LVGL). Data: companion/sensecap/mountains.py through the set_mountains
// action (tab-separated lines: mtn, st, info; see mountains.py).
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "mountains_map.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace mountains {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "mountains.h must be included before pixels.h");

static const int NM = 3, PAGES = NM + 1, MAP_Y0 = 30, MAP_Y1 = 300, MAX_ITEMS = 256, NFLAKE = 180;
static const uint32_t SELECT_MS = 12000;
static const uint32_t KIND_HEX[5] = {0x4BD97A, 0x4AA8FF, 0xE8EEF5, 0xFF9D3C, 0xFF5548};
static const char *KIND_NAME[5] = {"EASY", "INTERMEDIATE", "ADVANCED", "EXPERT", "LIFT"};

struct Data {
  std::string right, snow, surface, summit, base, extra, compare;
  int lo = -1, lt = -1, to = -1, tt = -1, snowing = 0;
  bool have = false;
  char st[MAX_ITEMS];
};
struct Flake {
  float x, y, vx, vy;
};

inline uint16_t C_BG, C_MAP, C_TXT, C_DIM, C_FAINT, C_PANEL, C_RULE, C_OPEN, C_HOLD, C_NONE, C_SEL, C_UNK, C_BAR;
inline Data data[NM];
inline std::string status = "WAITING", updated;
inline uint16_t *base = nullptr;
inline bool dirty = true;
inline int page = 0, sel = -1;
inline uint32_t sel_ms = 0, rx_ms = 0;
inline Flake *flakes = nullptr;

inline int tw(const std::string &s, int sc) { return s.empty() ? 0 : px::text_width(s.c_str(), sc); }
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_r(int xr, int y, const std::string &s, uint16_t c, int sc) { txt(xr - tw(s, sc), y, s, c, sc); }
inline std::string fit(const std::string &s, int sc, int width) {
  int n = width / (6 * sc);
  return (int) s.size() <= n ? s : s.substr(0, n);
}
inline std::string frac(const char *tag, int a, int b) {
  char buf[32];
  if (a < 0 || b < 0) snprintf(buf, sizeof buf, "%s -", tag);
  else snprintf(buf, sizeof buf, "%s %d/%d", tag, a, b);
  return buf;
}
inline bool is_open(char c) { return c == 'O' || c == 'G'; }
inline const char *st_name(char c) {
  return c == 'O' ? "OPEN" : c == 'G' ? "OPEN GROOMED" : c == 'H' ? "ON HOLD" : c == 'S' ? "SCHEDULED" : c == 'C' ? "CLOSED" : "NO STATUS";
}

// ---- data from the PC ---------------------------------------------------------------------------
inline void update(const std::string &in) {
  std::string f[16];
  size_t p = 0;
  while (p < in.size()) {
    size_t end = in.find('\n', p);
    if (end == std::string::npos) end = in.size();
    std::string line = in.substr(p, end - p);
    p = end + 1;
    int n = px::split(line, f, 16);
    int i = n > 1 ? atoi(f[1].c_str()) : -1;
    auto num = [](const std::string &s) { return s.empty() ? -1 : atoi(s.c_str()); };
    if (n >= 15 && f[0] == "mtn" && i >= 0 && i < NM) {
      Data &d = data[i];
      d.right = f[3];
      d.lo = num(f[4]), d.lt = num(f[5]), d.to = num(f[6]), d.tt = num(f[7]);
      d.snow = f[8], d.surface = f[9], d.summit = f[10], d.base = f[11], d.extra = f[12];
      d.snowing = std::max(0, std::min(3, atoi(f[13].c_str())));
      d.compare = f[14];
      d.have = true;
      dirty = true;
    } else if (n >= 3 && f[0] == "st" && i >= 0 && i < NM) {
      Data &d = data[i];
      for (int k = 0; k < MAX_ITEMS; k++) d.st[k] = k < (int) f[2].size() ? f[2][k] : '?';
      dirty = true;
    } else if (n >= 2 && f[0] == "info") {
      status = f[1];
      updated = n >= 3 ? f[2] : "";
      dirty = true;
    }
  }
  rx_ms = esphome::millis();
}

// ---- trail map ----------------------------------------------------------------------------------
inline void thick(int x0, int y0, int x1, int y1, uint16_t c, int w) {
  px::line(x0, y0, x1, y1, c);
  if (w >= 2) px::line(x0 + 1, y0, x1 + 1, y1, c), px::line(x0, y0 + 1, x1, y1 + 1, c);
  if (w >= 3) px::line(x0 - 1, y0, x1 - 1, y1, c), px::line(x0, y0 - 1, x1, y1 - 1, c);
}

inline void draw_run(const mtnmap::Mountain &m, const mtnmap::Run &r, uint16_t c, int w) {
  const int16_t *p = m.pts + r.start * 2;
  for (int k = 1; k < r.count; k++) thick(p[k * 2 - 2], p[k * 2 - 1], p[k * 2], p[k * 2 + 1], c, w);
  if (m.items[r.item].kind == 4) {  // lift stations
    px::disc(p[0], p[1], w >= 2 ? 2 : 1, c);
    px::disc(p[r.count * 2 - 2], p[r.count * 2 - 1], w >= 2 ? 2 : 1, c);
  }
}

inline uint16_t run_colour(int kind, char st) {
  if (st == '?') return px::mix(C_MAP, C_UNK, kind == 4 ? 0.45f : 0.30f);
  if (st == 'H' || st == 'S') return kind == 4 ? C_HOLD : px::mix(C_MAP, C_HOLD, 0.7f);
  uint16_t full = px::hex(KIND_HEX[kind]);
  return is_open(st) ? full : px::mix(C_MAP, full, kind == 4 ? 0.38f : 0.28f);
}

inline void draw_map(int mi) {
  const mtnmap::Mountain &m = mtnmap::MOUNTAINS[mi];
  const Data &d = data[mi];
  px::rect(0, MAP_Y0, px::W, MAP_Y1 - MAP_Y0, C_MAP);
  // closed first, open on top; trails, then lifts
  for (int pass = 0; pass < 4; pass++)
    for (int k = 0; k < m.nruns; k++) {
      const mtnmap::Run &r = m.runs[k];
      int kind = m.items[r.item].kind;
      char st = d.have && r.item < MAX_ITEMS ? d.st[r.item] : '?';
      bool lit = is_open(st) || st == 'H' || st == 'S';
      if ((pass >> 1) != (kind == 4) || (pass & 1) != lit) continue;
      draw_run(m, r, run_colour(kind, st), lit ? 2 : 1);
    }
  for (int k = 0; k < m.npeaks; k++) {
    const mtnmap::Peak &pk = m.peaks[k];
    if (!pk.name[0]) continue;
    for (int j = 0; j < 4; j++) px::hline(pk.x - j, pk.y - 3 + j, j * 2 + 1, C_DIM);
    int w = px::text_width(pk.name, 1), x = std::max(4, std::min(px::W - 4 - w, pk.x - w / 2));
    px::text(x, std::max(MAP_Y0 + 2, pk.y - 13), pk.name, C_DIM, 1);
  }
  // key
  static const char *key[5] = {"EASY", "MORE", "MOST", "EXPERT", "LIFT"};
  int x = 10;
  for (int k = 0; k < 5; k++) {
    px::rect(x, MAP_Y1 - 10, 8, 3, px::hex(KIND_HEX[k]));
    px::text(x + 11, MAP_Y1 - 12, key[k], C_FAINT, 1);
    x += 16 + px::text_width(key[k], 1) + 6;
  }
  px::text(px::W - 8 - px::text_width("MAP OPENSTREETMAP", 1), MAP_Y1 - 12, "MAP OPENSTREETMAP", C_FAINT, 1);
}

inline void page_dots() {
  for (int i = 0; i < PAGES; i++) px::rect(px::W / 2 - PAGES * 6 + i * 12, 13, 8, 3, i == page ? C_TXT : C_RULE);
}

inline void draw_mountain(int mi) {
  const Data &d = data[mi];
  px::fill(C_BG);
  txt(8, 8, mtnmap::MOUNTAINS[mi].name, C_TXT, 2);
  if (d.have) txt_r(px::W - 8, 8, fit(d.right, 2, 180), d.right.rfind("OPEN", 0) == 0 ? C_OPEN : C_DIM, 2);
  else txt_r(px::W - 8, 8, status, status == "NO DATA" ? C_NONE : C_DIM, 2);
  page_dots();
  draw_map(mi);
  const int y0 = MAP_Y1;
  px::rect(0, y0, px::W, px::H - y0, C_PANEL);
  px::hline(0, y0, px::W, C_RULE);
  if (!d.have) {
    txt(12, y0 + 10, "WAITING FOR PC", C_DIM, 3);
    return;
  }
  // small labels, big numbers: fits "LIFTS 14/19  TRAILS 104/144" on one line
  int x = 12;
  const char *tag[2] = {"LIFTS", "TRAILS"};
  int a[2] = {d.lo, d.to}, b[2] = {d.lt, d.tt};
  for (int k = 0; k < 2; k++) {
    char num[16];
    if (a[k] < 0 || b[k] < 0) snprintf(num, sizeof num, "-");
    else snprintf(num, sizeof num, "%d/%d", a[k], b[k]);
    px::text(x, y0 + 16, tag[k], C_DIM, 2);
    x += px::text_width(tag[k], 2) + 10;
    px::text(x, y0 + 9, num, a[k] > 0 ? C_TXT : C_DIM, 3);
    x += px::text_width(num, 3) + 28;
  }
  txt(12, y0 + 38, fit(d.snow, 2, px::W - 24), C_TXT, 2);
  // row at y0 + 60 is the surface, or the lift/trail that was tapped (drawn every frame)
  txt(12, y0 + 82, fit(d.summit, 2, px::W - 24), C_DIM, 2);
  txt(12, y0 + 104, fit(d.base, 2, px::W - 24), C_DIM, 2);
  txt(12, y0 + 126, fit(d.extra, 2, px::W - 24), C_DIM, 2);
  std::string u = updated.empty() ? "" : "UPDATED " + updated;
  px::text(12, y0 + 160, u.c_str(), C_FAINT, 1);
  if (d.snowing) px::text(px::W - 12 - px::text_width("SNOWING AT THE SUMMIT", 1), y0 + 160, "SNOWING AT THE SUMMIT", C_TXT, 1);
}

inline void bar(int x, int y, int w, int a, int b, uint16_t c) {
  px::rect(x, y, w, 6, C_BAR);
  if (a > 0 && b > 0) px::rect(x, y, std::max(2, w * std::min(a, b) / b), 6, c);
}

inline void draw_compare() {
  px::fill(C_BG);
  txt(8, 8, "MOUNTAINS", C_TXT, 2);
  txt_r(px::W - 8, 8, status == "LIVE" ? updated : status, status == "NO DATA" ? C_NONE : C_DIM, 2);
  page_dots();
  for (int i = 0; i < NM; i++) {
    const Data &d = data[i];
    int y = 34 + i * 149;
    px::hline(0, y, px::W, C_RULE);
    px::rect(0, y + 1, px::W, 148, i & 1 ? C_BG : C_PANEL);
    txt(12, y + 12, mtnmap::MOUNTAINS[i].name, C_TXT, 3);
    if (!d.have) {
      txt(12, y + 46, "WAITING FOR PC", C_DIM, 2);
      continue;
    }
    bool open = d.right.rfind("OPEN", 0) == 0;
    txt_r(px::W - 12, y + 16, fit(d.right, 2, 180), open ? C_OPEN : C_DIM, 2);
    txt(12, y + 46, frac("LIFTS", d.lo, d.lt), C_TXT, 2);
    bar(200, y + 50, 268, d.lo, d.lt, px::hex(KIND_HEX[4]));
    txt(12, y + 70, frac("TRAILS", d.to, d.tt), C_TXT, 2);
    bar(200, y + 74, 268, d.to, d.tt, px::hex(KIND_HEX[0]));
    txt(12, y + 98, fit(d.compare, 2, px::W - 24), C_DIM, 2);
    std::string s = d.snowing ? "SNOWING  " + d.surface : d.surface;
    txt(12, y + 122, fit(s, 2, px::W - 24), d.snowing ? C_TXT : C_FAINT, 2);
  }
}

inline void compose() {
  uint16_t *save = px::buf;
  px::buf = base;
  if (page < NM) draw_mountain(page);
  else draw_compare();
  px::buf = save;
  dirty = false;
}

// ---- touch ----------------------------------------------------------------------------------
inline float seg_dist(float x, float y, float ax, float ay, float bx, float by) {
  float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
  float t = l2 > 0 ? ((x - ax) * dx + (y - ay) * dy) / l2 : 0;
  t = t < 0 ? 0 : t > 1 ? 1 : t;
  float qx = ax + dx * t - x, qy = ay + dy * t - y;
  return sqrtf(qx * qx + qy * qy);
}

inline int pick(int mi, int x, int y) {
  const mtnmap::Mountain &m = mtnmap::MOUNTAINS[mi];
  int best = -1;
  float bd = 22;
  for (int k = 0; k < m.nruns; k++) {
    const mtnmap::Run &r = m.runs[k];
    if (!m.items[r.item].name[0]) continue;
    const int16_t *p = m.pts + r.start * 2;
    for (int j = 1; j < r.count; j++) {
      float d = seg_dist(x, y, p[j * 2 - 2], p[j * 2 - 1], p[j * 2], p[j * 2 + 1]);
      if (m.items[r.item].kind == 4) d -= 2;  // lifts are thin targets: favour them a little
      if (d < bd) bd = d, best = r.item;
    }
  }
  return best;
}

inline void handle_touch(uint32_t now) {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    page = (page + (e == px::SWIPE_LEFT ? 1 : PAGES - 1)) % PAGES;
    sel = -1, dirty = true;
  } else if (e == px::TAP) {
    if (page == NM) {
      int i = (px::event_y - 34) / 149;
      if (px::event_y >= 34 && i >= 0 && i < NM) page = i, sel = -1, dirty = true;
    } else if (px::event_y >= MAP_Y0 && px::event_y < MAP_Y1) {
      sel = pick(page, px::event_x, px::event_y);
      sel_ms = now;
    } else {
      sel = -1;
    }
  }
}

// ---- entry points ---------------------------------------------------------------------------------
inline void init() {
  C_BG = px::hex(0x0A121C), C_MAP = px::hex(0x0C1622), C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x8A9BB0);
  C_FAINT = px::hex(0x50627A), C_PANEL = px::hex(0x0D1925), C_RULE = px::hex(0x233649), C_OPEN = px::hex(0x6BE38A);
  C_HOLD = px::hex(0xFFC247), C_NONE = px::hex(0xFF6B5E), C_SEL = px::hex(0xFFFFFF), C_UNK = px::hex(0x8A9BB0);
  C_BAR = px::hex(0x1B2D40);
  base = (uint16_t *) heap_caps_malloc(px::W * px::H * 2, MALLOC_CAP_SPIRAM);
  flakes = (Flake *) heap_caps_malloc(sizeof(Flake) * NFLAKE, MALLOC_CAP_SPIRAM);
  for (int i = 0; i < NM; i++) memset(data[i].st, '?', MAX_ITEMS);
  if (flakes)
    for (int i = 0; i < NFLAKE; i++)
      flakes[i] = {px::frand() * px::W, MAP_Y0 + px::frand() * (MAP_Y1 - MAP_Y0), px::frange(-0.5f, 0.1f), px::frange(0.8f, 2.0f)};
}

inline void frame() {
  if (!base || !flakes) return;
  uint32_t now = esphome::millis();
  handle_touch(now);
  if (sel >= 0 && now - sel_ms > SELECT_MS) sel = -1;
  if (rx_ms && now - rx_ms > 60 * 60000u && status != "NO DATA") status = "NO DATA", dirty = true;
  if (dirty) compose();
  memcpy(px::buf, base, px::W * px::H * 2);
  if (page < NM) {
    const mtnmap::Mountain &m = mtnmap::MOUNTAINS[page];
    const Data &d = data[page];
    if (d.have) {
      std::string row = d.surface.empty() || d.surface == "-" ? "" : "SURFACE " + d.surface;
      uint16_t c = C_DIM;
      if (sel >= 0 && sel < m.nitems) {
        for (int k = 0; k < m.nruns; k++)
          if (m.runs[k].item == sel) draw_run(m, m.runs[k], C_SEL, 3);
        char st = sel < MAX_ITEMS ? d.st[sel] : '?';
        std::string name = m.items[sel].name, kind = KIND_NAME[m.items[sel].kind], s = st_name(st);
        row = name + "  " + kind + "  " + s;
        if ((int) row.size() > 38) row = name + "  " + s;
        if ((int) row.size() > 38) row = fit(name, 2, (37 - (int) s.size()) * 12) + " " + s;
        c = is_open(st) ? C_OPEN : (st == 'H' || st == 'S') ? C_HOLD : C_TXT;
      }
      txt(12, MAP_Y1 + 60, fit(row, 2, px::W - 24), c, 2);
    }
    // snow over the map while it is really snowing at the summit
    int n = d.snowing * NFLAKE / 3;
    for (int i = 0; i < n; i++) {
      Flake &f = flakes[i];
      f.x += f.vx, f.y += f.vy;
      if (f.y >= MAP_Y1 - 1) f.y = MAP_Y0, f.x = px::frand() * px::W;
      if (f.x < 0) f.x += px::W;
      int x = (int) f.x, y = (int) f.y;
      px::put(x, y, C_TXT);
      if (i % 3 == 0) px::put(x + 1, y, C_DIM), px::put(x, y + 1, C_DIM);
    }
  }
  px::present();
}

}  // namespace mountains
