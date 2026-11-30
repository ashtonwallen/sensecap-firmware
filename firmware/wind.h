// Wind: the real 10 m wind over a set of regions (Maine to Alaska) as flowing particle streams.
// A few thousand particles ride the forecast wind field and leave fading trails, coloured by speed (slow blue
// through green and yellow to red and violet); gusty air makes them surge. Dark map with land, coast, state
// and country lines and towns, drawn on the PC (flow.h). Top: forecast step and its time, view name.
// Bottom strip: step bar, wind at the region's home point (speed, direction, gust), strongest wind in view.
// Touch: tap = next region; hold = the region picker (tap one to show it, anywhere else to close); swipe
// left/right = later/earlier forecast step (now, +3, +6, +12, +24 h); swipe up/down = back to now (also after
// 3 min). The region is remembered across restarts and reported to the PC (View text sensor, "v<index>"), which
// fetches the forecast for the region on screen.
// Full 480x480 through pixels.h (no LVGL). Data: companion/sensecap/wind.py through the set_wind action
// (tab-separated lines: base, places, view, slot, field, meta, info; see wind.py).
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#define FLOW_MAP_H 420
#define FLOW_PARTICLES 2600
#define FLOW_NV 16
#include "pixels.h"
#include "flow.h"

namespace wind {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "wind.h must be included before pixels.h");

static const int MAP_H = flow::MAP_H, NS = 5;
static const uint32_t RESUME_MS = 180000;
// speed classes in mph and their colours
static const float BREAK[7] = {6, 12, 18, 25, 33, 42, 55};
static const uint32_t RAMP[8] = {0x3A6EA8, 0x35A9D6, 0x3FD9B4, 0x9BE35A, 0xF4DA4A, 0xFF9838, 0xFF4B55, 0xF58CFF};

inline uint16_t C_TXT, C_DIM, C_FAINT, C_PANEL, C_RULE, C_SHADOW, C_BAR, C_BARON, C_NONE, C_STEP;
inline flow::Field *fields = nullptr;        // [view][step]
inline std::string view_name[flow::NV], slot_label[NS], line1[flow::NV][NS], line2[flow::NV][NS];
inline std::string status = "WAITING";
inline int view = 0, slot = 0, shown_view = -1;
inline bool picking = false, picker_drawn = false;
inline esphome::ESPPreferenceObject view_pref;
inline uint32_t touch_ms = 0, rx_ms = 0, tick = 0;
inline float pulse_lut[64], k_lut[128];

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

inline int speed_class(float mph) {
  int c = 0;
  while (c < 7 && mph >= BREAK[c]) c++;
  return c;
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
    } else if (n >= 2 && f[0] == "info") {
      status = f[1];
    }
  }
  rx_ms = esphome::millis();
}

// ---- drawing ------------------------------------------------------------------------------------
inline void legend() {
  // bottom-right corner of the map: the speed ramp with its mph marks
  int x0 = 306, y0 = MAP_H - 30, sw = 19;
  for (int j = y0; j < MAP_H - 2; j++)
    for (int i = x0; i < px::W - 4; i++) px::buf[j * px::W + i] = px::quarter(px::buf[j * px::W + i]);
  for (int c = 0; c < 8; c++) px::rect(x0 + 8 + c * sw, y0 + 5, sw - 1, 5, px::hex(RAMP[c]));
  static const char *marks[4] = {"12", "25", "42", "MPH"};
  static const int at[3] = {2, 4, 6};
  for (int m = 0; m < 3; m++) px::text(x0 + 8 + at[m] * sw - 5, y0 + 14, marks[m], C_DIM, 1);
  px::text(x0 + 8 + 7 * sw - 2, y0 + 14, marks[3], C_FAINT, 1);
}

// Rows of the top line, where the slot and view names are drawn over the map.
static const int TOP_ROWS = 28;
// Sends rows [y0, y1) of px::buf to the panel.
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
  int c = 0;
  // colour the home line by its own speed: the first number in it
  const std::string &l1 = line1[view][slot];
  size_t d = l1.find_first_of("0123456789");
  if (d != std::string::npos) c = speed_class((float) atoi(l1.c_str() + d));
  if (l1.empty()) txt(12, MAP_H + 15, rx_ms ? "LOADING" : "WAITING FOR PC", C_DIM, 3);
  else txt(12, MAP_H + 15, fit(l1, 3, px::W - 24), px::mix(px::hex(RAMP[c]), C_TXT, 0.35f), 3);
  txt(12, MAP_H + 42, fit(line2[view][slot], 2, px::W - 24), C_DIM, 2);
}

// ---- region picker ----------------------------------------------------------------------------
static const int PK_COLS = 2, PK_ROWS = 8, PK_Y = 44, PK_H = 54, PK_W = 232, PK_X = 8;

inline int nviews() {
  int n = 0;
  while (n < flow::NV && !view_name[n].empty()) n++;
  return n;
}

inline void draw_picker() {
  px::rect(0, 0, px::W, px::H, C_PANEL);
  txt(PK_X + 4, 14, "REGIONS", C_DIM, 2);
  for (int i = 0; i < nviews() && i < PK_COLS * PK_ROWS; i++) {
    int x = PK_X + (i % PK_COLS) * (PK_W + 8), y = PK_Y + (i / PK_COLS) * PK_H;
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
      int i = r * PK_COLS + c;
      if (px::event_x >= PK_X && px::event_y >= PK_Y && c < PK_COLS && r < PK_ROWS && i < nviews()) set_view(i), slot = 0;
      close_picker();
    } else if (e != px::HOLD) {
      close_picker();
    }
    return;
  }
  if (e == px::HOLD) {
    if (nviews() > 1) picking = true, picker_drawn = false;
    return;
  }
  if (e == px::TAP) set_view(nviews() ? (view + 1) % nviews() : 0);
  else if (e == px::SWIPE_LEFT) slot = std::min(NS - 1, slot + 1);
  else if (e == px::SWIPE_RIGHT) slot = std::max(0, slot - 1);
  else slot = 0;
}

// ---- entry points ---------------------------------------------------------------------------------
inline void init() {
  C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x8A9BB0), C_FAINT = px::hex(0x50627A);
  C_PANEL = px::hex(0x0D1925), C_RULE = px::hex(0x233649), C_SHADOW = px::hex(0x02060A);
  C_BAR = px::hex(0x1B2D40), C_BARON = px::hex(0xEEF2F6), C_NONE = px::hex(0xFF6B5E), C_STEP = px::hex(0xFFB547);
  flow::init();
  flow::set_ramp(RAMP, 1.35f);
  flow::decay = 1;
  fields = (flow::Field *) heap_caps_malloc(sizeof(flow::Field) * flow::NV * NS, MALLOC_CAP_SPIRAM);
  if (fields)
    for (int i = 0; i < flow::NV * NS; i++) fields[i].ok = false;
  view_pref = esphome::global_preferences->make_preference<uint8_t>(0x57494E44u, true);
  uint8_t b;
  if (view_pref.load(&b) && b < flow::NV) view = b;
  for (int i = 0; i < 128; i++) k_lut[i] = 0.20f * powf(i + 0.5f, -0.3f);
  for (int i = 0; i < 64; i++) {
    float s = sinf(i * 6.28318f / 64);
    pulse_lut[i] = s > 0 ? s * s * s : 0;
  }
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
  if (rx_ms && now - rx_ms > 6 * 3600000u) status = "NO DATA";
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
  const uint32_t t = tick;
  flow::step(f, flow::NP, [t](const flow::Sample &s, const flow::Particle &p, float &dx, float &dy, int &c) {
    float sp = sqrtf(s.u * s.u + s.v * s.v);
    c = speed_class(sp);
    if (sp < 0.5f) {
      dx = dy = 0;
      return true;
    }
    // gusts: now and then a particle runs at the gust speed for a moment
    float g = s.a > sp ? (s.a - sp) / sp : 0;
    if (g > 1.5f) g = 1.5f;
    float boost = 1 + g * pulse_lut[((t >> 1) + p.phase) & 63];
    // pixels per frame: slower than linear so light air still drifts and gales stay readable
    float k = k_lut[sp < 127 ? (int) sp : 127] * boost;
    dx = s.u * k, dy = -s.v * k;
    return true;
  });
  // Map rows below the top line go straight to the panel; the top line and the strip go through px::buf.
  bool all = flow::full;
  flow::render_direct(TOP_ROWS);
  draw_top();
  // The strip only changes with the slot, the view or new text from the PC.
  static std::string strip_was;
  std::string sk = std::to_string(view) + "/" + std::to_string(slot) + "/" + line1[view][slot] + "/" + line2[view][slot];
  for (int i = 0; i < NS; i++) sk += fld(view, i).ok ? '1' : '0';
  bool strip_new = all || sk != strip_was;
  if (strip_new) strip_was = sk, draw_strip();
  send_rows(0, TOP_ROWS);
  if (strip_new) send_rows(MAP_H, px::H);
}

}  // namespace wind
