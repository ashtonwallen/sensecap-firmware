// Shared by the Ocean Currents, Jet Stream, Fronts, Swell and Smoke firmwares: Wind's screen (wind.h) made
// general. A set of regions with PC-drawn base maps (flow.h), a forecast field per region and step, particles
// riding it, a top line with the step and region, a bottom strip with a step bar and two lines of text, and the
// hold-to-open region picker. Each firmware header sets the colour ramp, legend, steps and the particle style,
// then includes this file. wind.h stays on its own copy so Wind does not change.
//
// Touch: tap = next region; hold = region picker; swipe left/right = later/earlier step; swipe up/down = back to
// the first step (also after 3 min). The region is remembered across restarts and reported to the PC (View text
// sensor, "v<index>").
//
// Lines from the PC (tab-separated, one or more per call):
//   base view row rle / places view list / view view name / slot step label
//   field view step hex           three bytes per node (u+128, v+128, extra); meaning is the firmware's
//   meta view step line1 line2 [class]   class: colour of line1 (0..7 on the ramp); none = 0
//   info status
#pragma once

#include "pixels.h"
#include "flow.h"

#ifndef FFW_NS
#define FFW_NS 5
#endif

namespace ffw {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "set the 480x480 canvas before pixels.h");

static const int MAP_H = flow::MAP_H, NS = FFW_NS;
static const uint32_t RESUME_MS = 180000;

// `style(sample, particle, dx, dy, colour)`: the step in pixels and colour class (0..7); false where nothing flies.
using Style = bool (*)(const flow::Sample &, const flow::Particle &, float &, float &, int &);

struct Config {
  const uint32_t *ramp = nullptr;      // 8 colours
  float gamma = 1.35f;
  int decay = 1;
  const char *marks[8] = {};           // legend: a mark under the start of swatch i (nullptr = none)
  const char *unit = "";               // after the ramp
  Style style = nullptr;
  void (*custom_step)(const flow::Field &) = nullptr;  // replaces flow::step when set (Swell's crests)
  bool sea_only = false;               // particles only over water pixels (class 0)
  int particles = flow::NP;
  uint32_t pref_key = 0;
  const uint32_t *map_cols = nullptr;  // 7 base map colours, or nullptr for flow.h's
};

inline Config cfg;
inline uint16_t C_TXT, C_DIM, C_FAINT, C_PANEL, C_RULE, C_SHADOW, C_BAR, C_BARON, C_NONE, C_STEP;
inline flow::Field *fields = nullptr;  // [view][step]
inline std::string view_name[flow::NV], slot_label[NS], line1[flow::NV][NS], line2[flow::NV][NS];
inline uint8_t line1_cls[flow::NV][NS];
inline std::string status = "WAITING";
inline int view = 0, slot = 0, shown_view = -1;
inline bool picking = false, picker_drawn = false;
inline int pick_page = 0;
inline esphome::ESPPreferenceObject view_pref;
inline uint32_t touch_ms = 0, rx_ms = 0, tick = 0;
inline const flow::Field *cur = nullptr;  // the field the particles ride this frame
inline float k_lut[256];

// Step length: `scale` * (speed in real units)^`power` pixels per frame, with field values in steps of `unit`
// real units. Then dx = u * k(|u,v|), so light flows still drift and strong ones stay readable (Wind's rule).
inline void make_k(float scale, float unit, float power) {
  for (int i = 0; i < 256; i++) k_lut[i] = scale * powf((i + 0.5f) * unit, power) / (i + 0.5f);
}
inline float k_of(float spu) { return k_lut[spu < 255 ? (int) spu : 255]; }

// The extra byte at one of the four nodes around (x, y), picked with odds equal to the bilinear weights by the
// particle's own phase. Classes that must not blend (smoke next to dust) stay whole, with soft edges.
inline uint8_t pick_a(const flow::Field &f, float x, float y, uint8_t phase) {
  float fx = (x - flow::CELL / 2) / flow::CELL, fy = (y - flow::CELL / 2) / flow::CELL;
  if (fx < 0) fx = 0;
  if (fy < 0) fy = 0;
  if (fx > flow::GW - 1.001f) fx = flow::GW - 1.001f;
  if (fy > flow::GH - 1.001f) fy = flow::GH - 1.001f;
  int i = (int) fx, j = (int) fy;
  if (fx - i > ((phase & 15) + 0.5f) / 16) i++;
  if (fy - j > ((phase >> 4) + 0.5f) / 16) j++;
  return f.a[j * flow::GW + i];
}

inline flow::Field &fld(int v, int s) { return fields[v * NS + s]; }
inline int tw(const std::string &s, int sc) { return s.empty() ? 0 : px::text_width(s.c_str(), sc); }
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_sh(int x, int y, const std::string &s, uint16_t c, int sc) {
  px::text(x + 1, y + 1, s.c_str(), C_SHADOW, sc);
  px::text(x, y, s.c_str(), c, sc);
}
inline std::string fit(const std::string &s, int sc, int width) {
  int n = width / (6 * sc);
  return (int) s.size() <= n ? s : s.substr(0, n);
}

// True over open water in the view on screen.
inline bool wet(float x, float y) {
  int ix = (int) x, iy = (int) y;
  if (ix < 0 || iy < 0 || ix >= flow::W || iy >= MAP_H || !flow::cls[view]) return false;
  return flow::cls_at(view, iy * flow::W + ix) == 0;
}

// ---- data from the PC ---------------------------------------------------------------------------
inline void update(const std::string &data) {
  std::string f[6];
  size_t p = 0;
  while (p < data.size()) {
    size_t end = data.find('\n', p);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(p, end - p);
    p = end + 1;
    int n = px::split(line, f, 6);
    int a = n > 1 ? atoi(f[1].c_str()) : 0, b = n > 2 ? atoi(f[2].c_str()) : 0;
    if (n >= 4 && f[0] == "base") {
      flow::take_base(a, b, f[3]);
      if (a == view && flow::cls_ok[a]) shown_view = -1;
    } else if (n >= 3 && f[0] == "places") {
      flow::take_places(a, f[2]);
      if (a == view) shown_view = -1;
    } else if (n >= 3 && f[0] == "view" && a >= 0 && a < flow::NV) {
      view_name[a] = f[2];
    } else if (n >= 3 && f[0] == "slot" && a >= 0 && a < NS) {
      slot_label[a] = f[2];
    } else if (n >= 4 && f[0] == "field" && a >= 0 && a < flow::NV && b >= 0 && b < NS) {
      flow::take_field(fld(a, b), f[3]);
    } else if (n >= 5 && f[0] == "meta" && a >= 0 && a < flow::NV && b >= 0 && b < NS) {
      line1[a][b] = f[3], line2[a][b] = f[4];
      line1_cls[a][b] = n >= 6 ? (uint8_t) std::max(0, std::min(7, atoi(f[5].c_str()))) : 0;
    } else if (n >= 2 && f[0] == "info") {
      status = f[1];
    }
  }
  rx_ms = esphome::millis();
}

// ---- drawing ------------------------------------------------------------------------------------
inline void legend() {
  int x0 = 306, y0 = MAP_H - 30, sw = 19;
  for (int j = y0; j < MAP_H - 2; j++)
    for (int i = x0; i < px::W - 4; i++) px::buf[j * px::W + i] = px::quarter(px::buf[j * px::W + i]);
  for (int c = 0; c < 8; c++) px::rect(x0 + 8 + c * sw, y0 + 5, sw - 1, 5, px::hex(cfg.ramp[c]));
  for (int m = 0; m < 8; m++)
    if (cfg.marks[m]) px::text(x0 + 8 + m * sw - px::text_width(cfg.marks[m], 1) / 2, y0 + 14, cfg.marks[m], C_DIM, 1);
  if (cfg.unit && *cfg.unit) px::text(px::W - 6 - px::text_width(cfg.unit, 1), y0 + 14, cfg.unit, C_FAINT, 1);
}

static const int TOP_ROWS = 28;
inline void send_rows(int y0, int y1) {
  alignas(4) static uint16_t line[480];
  for (int y = y0; y < y1; y++) {
    const uint32_t *s = (const uint32_t *) (px::buf + y * px::W);
    uint32_t *w = (uint32_t *) line;
    for (int i = 0; i < px::W / 2; i++) w[i] = ((s[i] & 0x00FF00FFu) << 8) | ((s[i] >> 8) & 0x00FF00FFu);
    px::panel->draw_pixels_at(0, y, px::W, 1, (const uint8_t *) line, esphome::display::COLOR_BITNESS_565, true);
  }
}

inline void draw_top() {
  bool none = status == "NO DATA" || status == "WAITING";
  if (none) txt_sh(8, 8, status, status == "WAITING" ? C_DIM : C_NONE, 2);
  else txt_sh(8, 8, fit(slot_label[slot], 2, 300), slot == 0 ? C_TXT : C_STEP, 2);
  const std::string &vn = view_name[view];
  txt_sh(px::W - 8 - tw(vn, 2), 8, vn, C_TXT, 2);
}

inline void draw_strip() {
  px::rect(0, MAP_H, px::W, px::H - MAP_H, C_PANEL);
  px::hline(0, MAP_H, px::W, C_RULE);
  float sw = (px::W - 24) / (float) NS;
  for (int i = 0; i < NS; i++)
    px::rect(12 + (int) (i * sw) + 1, MAP_H + 5, (int) sw - 2, 4,
             i == slot ? (slot == 0 ? C_BARON : C_STEP) : fld(view, i).ok ? C_BAR : C_PANEL);
  const std::string &l1 = line1[view][slot];
  if (l1.empty()) txt(12, MAP_H + 15, rx_ms ? "LOADING" : "WAITING FOR PC", C_DIM, 3);
  else txt(12, MAP_H + 15, fit(l1, 3, px::W - 24), px::mix(px::hex(cfg.ramp[line1_cls[view][slot] & 7]), C_TXT, 0.35f), 3);
  txt(12, MAP_H + 42, fit(line2[view][slot], 2, px::W - 24), C_DIM, 2);
}

// ---- region picker ----------------------------------------------------------------------------
static const int PK_COLS = 2, PK_ROWS = 8, PK_Y = 44, PK_H = 54, PK_W = 232, PK_X = 8, PK_N = PK_COLS * PK_ROWS;

inline int nviews() {
  int n = 0;
  while (n < flow::NV && !view_name[n].empty()) n++;
  return n;
}

inline void draw_picker() {
  px::rect(0, 0, px::W, px::H, C_PANEL);
  txt(PK_X + 4, 14, "REGIONS", C_DIM, 2);
  int pages = (nviews() + PK_N - 1) / PK_N;
  if (pages > 1) {
    std::string pg = std::to_string(pick_page + 1) + "/" + std::to_string(pages) + "  MORE >";
    txt(px::W - 12 - tw(pg, 2), 14, pg, C_STEP, 2);
  }
  for (int k = 0; k < PK_N && pick_page * PK_N + k < nviews(); k++) {
    int i = pick_page * PK_N + k;
    int x = PK_X + (k % PK_COLS) * (PK_W + 8), y = PK_Y + (k / PK_COLS) * PK_H;
    bool on = i == view;
    px::rect(x, y, PK_W, PK_H - 6, on ? C_RULE : C_BAR);
    if (on) px::rect(x, y, 4, PK_H - 6, C_STEP);
    txt(x + 14, y + (PK_H - 6) / 2 - 7, fit(view_name[i], 2, PK_W - 20), on ? C_TXT : C_DIM, 2);
  }
}

inline void set_view(int v) {
  if (v == view) return;
  view = v;
  uint8_t b = (uint8_t) v;
  view_pref.save(&b);
}

inline void close_picker() {
  picking = false;
  shown_view = -1;
  flow::full = true;
}

inline std::string report() { return "v" + std::to_string(view); }

// ---- touch ----------------------------------------------------------------------------------
inline void handle_touch(uint32_t now) {
  px::Event e = px::poll();
  if (e == px::NONE) return;
  touch_ms = now;
  if (picking) {
    if (e == px::TAP) {
      int c = (px::event_x - PK_X) / (PK_W + 8), r = (px::event_y - PK_Y) / PK_H;
      int i = pick_page * PK_N + r * PK_COLS + c;
      if (px::event_y < PK_Y && nviews() > PK_N) {   // the top row turns the page
        pick_page = (pick_page + 1) % ((nviews() + PK_N - 1) / PK_N);
        picker_drawn = false;
        return;
      }
      if (px::event_x >= PK_X && px::event_y >= PK_Y && c < PK_COLS && r < PK_ROWS && i < nviews()) set_view(i), slot = 0;
      close_picker();
    } else if (e != px::HOLD) {
      close_picker();
    }
    return;
  }
  if (e == px::HOLD) {
    if (nviews() > 1) picking = true, picker_drawn = false, pick_page = view / PK_N;
    return;
  }
  if (e == px::TAP) set_view(nviews() ? (view + 1) % nviews() : 0);
  else if (e == px::SWIPE_LEFT) slot = std::min(NS - 1, slot + 1);
  else if (e == px::SWIPE_RIGHT) slot = std::max(0, slot - 1);
  else slot = 0;
}

// ---- entry points ---------------------------------------------------------------------------------
// The firmware fills `cfg` first, then calls this.
inline void init() {
  C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x8A9BB0), C_FAINT = px::hex(0x50627A);
  C_PANEL = px::hex(0x0D1925), C_RULE = px::hex(0x233649), C_SHADOW = px::hex(0x02060A);
  C_BAR = px::hex(0x1B2D40), C_BARON = px::hex(0xEEF2F6), C_NONE = px::hex(0xFF6B5E), C_STEP = px::hex(0xFFB547);
  if (cfg.map_cols)
    for (int i = 0; i < 7; i++) flow::COL[i] = cfg.map_cols[i];
  flow::init();
  flow::set_ramp(cfg.ramp, cfg.gamma);
  flow::decay = cfg.decay;
  fields = (flow::Field *) heap_caps_malloc(sizeof(flow::Field) * flow::NV * NS, MALLOC_CAP_SPIRAM);
  if (fields)
    for (int i = 0; i < flow::NV * NS; i++) fields[i].ok = false;
  view_pref = esphome::global_preferences->make_preference<uint8_t>(cfg.pref_key, true);
  uint8_t b;
  if (view_pref.load(&b) && b < flow::NV) view = b;
}

inline void frame() {
  if (!flow::base || !fields) return;
  uint32_t now = esphome::millis();
  handle_touch(now);
  if (picking) {
    if (!picker_drawn) draw_picker(), send_rows(0, px::H), picker_drawn = true;
    return;
  }
  if (slot && now - touch_ms > RESUME_MS) slot = 0;
  if (rx_ms && now - rx_ms > 7 * 3600000u) status = "NO DATA";
  if (view != shown_view) {
    flow::compose_base(view);
    uint16_t *save = px::buf;
    px::buf = flow::base;
    legend();
    px::buf = save;
    flow::clear_trails();
    shown_view = view;
  }
  tick++;
  const flow::Field &f = fld(view, slot);
  cur = &f;
  if (cfg.custom_step) {
    cfg.custom_step(f);
  } else if (cfg.style) {
    const Style st = cfg.style;
    const bool sea = cfg.sea_only;
    flow::step(f, cfg.particles, [st, sea](const flow::Sample &s, const flow::Particle &p, float &dx, float &dy, int &c) {
      if (sea && !wet(p.x, p.y)) return false;
      return st(s, p, dx, dy, c);
    });
  }
  bool all = flow::full;
  flow::render_direct(TOP_ROWS);
  draw_top();
  static std::string strip_was;
  std::string sk = std::to_string(view) + "/" + std::to_string(slot) + "/" + line1[view][slot] + "/" + line2[view][slot];
  for (int i = 0; i < NS; i++) sk += fld(view, i).ok ? '1' : '0';
  bool strip_new = all || sk != strip_was;
  if (strip_new) strip_was = sk, draw_strip();
  send_rows(0, TOP_ROWS);
  if (strip_new) send_rows(MAP_H, px::H);
}

}  // namespace ffw
