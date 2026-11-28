// Radar: the last hour of NEXRAD reflectivity around Portland, Maine, looping over a dark map.
// Map (wxmap.h): coast, lakes, state and country lines, towns, Portland ringed in white. Echoes are
// coloured by type (rain green to red, snow blues to white, hail violet) and intensity; map lines turn dark
// where they cross echoes so they stay readable. Top: time of the frame shown, PAUSED, view width.
// Bottom strip: frame bar, the plain summary for Portland ("RAIN 12 MI NW, MOVING E"), speed and timing.
// Touch: tap anywhere to switch between the 60 mi and 250 mi views; swipe left/right to pause and step
// through the frames (left newer, right older); swipe up/down to play again (also resumes after 2 min).
// Full 480x480 through pixels.h (no LVGL). The PC companion (companion/sensecap/radar.py) sends, one call
// each, through the set_radar action (tab-separated):
//   meta   latest_epoch  epochs(comma, oldest first)  labels(comma)  summary  detail  kind  status
//   frame  view  epoch  row  rle   (240x210 cells of 2x2 px; value 0 empty or type*8+level, run-length coded;
//                                   a big frame comes in pieces of whole rows, row 0 first)
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "wxmap.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace radar {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "radar.h must be included before pixels.h");

// ---- layout ---------------------------------------------------------------------------------
static const int MAP_H = 420, CX = 240, CY = 210;
static const int GW = 240, GH = 210, CELLS = GW * GH;
static const int NSLOT = 15;
static const float HALF[2] = {60, 250};          // miles from Portland to the left/right edge
static const uint32_t STEP_MS = 450, HOLD_MS = 2200, RESUME_MS = 120000;

inline uint16_t C_SEA, C_COAST, C_LAKE, C_STATE, C_NATION, C_WETLINE, C_TOWN, C_HOME, C_TXT, C_DIM, C_FAINT,
    C_PANEL, C_RULE, C_SHADOW, C_PAUSE, C_BAR, C_BARON, C_NONE, C_KIND_R, C_KIND_S, C_KIND_H;
inline uint16_t LUT[24];

inline void colours() {
  C_SEA = px::hex(0x08131F);
  C_COAST = px::hex(0x4F8A78);
  C_LAKE = px::hex(0x3F6F82);
  C_STATE = px::hex(0x34465C);
  C_NATION = px::hex(0x5A6B82);
  C_WETLINE = px::hex(0x061018);
  C_TOWN = px::hex(0x8A9BB0);
  C_HOME = px::hex(0xFFFFFF);
  C_TXT = px::hex(0xEEF2F6);
  C_DIM = px::hex(0x8A9BB0);
  C_FAINT = px::hex(0x50627A);
  C_PANEL = px::hex(0x0D1925);
  C_RULE = px::hex(0x233649);
  C_SHADOW = px::hex(0x02060A);
  C_PAUSE = px::hex(0xFFB547);
  C_BAR = px::hex(0x1B2D40);
  C_BARON = px::hex(0xEEF2F6);
  C_NONE = px::hex(0xFF6B5E);
  C_KIND_R = px::hex(0x6BE38A);
  C_KIND_S = px::hex(0x9CCEFF);
  C_KIND_H = px::hex(0xE58CFF);
  static const uint32_t RAIN[7] = {0x0E4D2A, 0x1F8A3B, 0x3BC24A, 0xE6DC3C, 0xFF9A2E, 0xF03C3C, 0xE347E6};
  static const uint32_t SNOW[7] = {0x1C3566, 0x2A5CA6, 0x4A8EE0, 0x7CC0FF, 0xB8E2FF, 0xE8F6FF, 0xFFFFFF};
  static const uint32_t HAIL[7] = {0x6A2FA0, 0x8A3FC8, 0xA850E0, 0xC468F0, 0xDE88FF, 0xF0B0FF, 0xFFFFFF};
  for (int i = 0; i < 24; i++) LUT[i] = C_SEA;
  for (int l = 0; l < 7; l++) {
    LUT[1 + l] = px::hex(RAIN[l]);
    LUT[9 + l] = px::hex(SNOW[l]);
    LUT[17 + l] = px::hex(HAIL[l]);
  }
}

// ---- state ----------------------------------------------------------------------------------
struct Slot {
  uint32_t epoch = 0;
  uint8_t *cells = nullptr;
};
inline Slot slots[2][NSLOT];
inline std::vector<uint32_t> epochs;          // the loop, oldest first, from the last meta
inline std::vector<std::string> labels;
inline uint32_t latest = 0;
inline std::string summary = "WAITING FOR PC", detail, status = "WAITING";
inline char kind = '-';
inline int view = 0;
inline int pos = 0;                            // index into the frames present for this view
inline bool paused = false;
inline uint32_t step_ms = 0, pause_ms = 0, rx_ms = 0;
inline uint16_t *base = nullptr;               // map + echoes for the frame shown
inline int base_view = -1;
inline uint32_t base_epoch = 1;
inline bool base_dirty = true;

// ---- helpers ----------------------------------------------------------------------------------
inline int tw(const std::string &s, int sc) { return s.empty() ? 0 : px::text_width(s.c_str(), sc); }
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_sh(int x, int y, const std::string &s, uint16_t c, int sc) {
  px::text(x + sc / 2 + 1, y + sc / 2 + 1, s.c_str(), C_SHADOW, sc);
  px::text(x, y, s.c_str(), c, sc);
}
inline void txt_r(int xr, int y, const std::string &s, uint16_t c, int sc) { txt(xr - tw(s, sc), y, s, c, sc); }

inline Slot *find(int v, uint32_t e) {
  for (auto &s : slots[v])
    if (s.cells && s.epoch == e) return &s;
  return nullptr;
}

// frames of the loop that this view actually has, oldest first
inline std::vector<uint32_t> loop_frames() {
  std::vector<uint32_t> out;
  for (auto e : epochs)
    if (find(view, e)) out.push_back(e);
  return out;
}

inline std::string label_of(uint32_t e) {
  for (size_t i = 0; i < epochs.size() && i < labels.size(); i++)
    if (epochs[i] == e) return labels[i];
  return "";
}

// ---- drawing the map --------------------------------------------------------------------------
inline float ppm() { return 240.0f / HALF[view]; }
inline const uint8_t *cur_cells = nullptr;

inline bool wet(int x, int y) {
  return cur_cells && x >= 0 && y >= 0 && x < px::W && y < MAP_H && cur_cells[(y >> 1) * GW + (x >> 1)];
}

// a map line: its colour over open map, near-black where it crosses an echo
inline void mline(int x0, int y0, int x1, int y1, uint16_t c) {
  if ((x0 < 0 && x1 < 0) || (x0 >= px::W && x1 >= px::W) || (y0 < 0 && y1 < 0) || (y0 >= MAP_H && y1 >= MAP_H)) return;
  if (abs(x1 - x0) > 2000 || abs(y1 - y0) > 2000) return;
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
  while (true) {
    if (x0 >= 0 && y0 >= 0 && x0 < px::W && y0 < MAP_H) px::buf[y0 * px::W + x0] = wet(x0, y0) ? C_WETLINE : c;
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) err += dy, x0 += sx;
    if (e2 <= dx) err += dx, y0 += sy;
  }
}

struct Box {
  int x, y, w, h;
  bool hits(const Box &o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
};

inline void draw_lines() {
  float k = ppm(), mpp = 1.0f / k;
  for (int r = 0; r < wxmap::NRUNS; r++) {
    const wxmap::Run &run = wxmap::RUNS[r];
    if ((run.layer == 0 && mpp >= 0.45f) || (run.layer == 1 && mpp < 0.45f)) continue;
    uint16_t c = run.layer <= 1 ? C_COAST : run.layer == 2 ? C_LAKE : run.layer == 3 ? C_STATE : C_NATION;
    int lx = 0, ly = 0;
    for (int i = 0; i < run.count; i++) {
      int sx = (int) lroundf(CX + wxmap::PTS[(run.start + i) * 2] * 0.1f * k);
      int sy = (int) lroundf(CY - wxmap::PTS[(run.start + i) * 2 + 1] * 0.1f * k);
      if (i) mline(lx, ly, sx, sy, c);
      lx = sx, ly = sy;
    }
  }
}

inline void draw_towns() {
  float k = ppm(), mpp = 1.0f / k;
  std::vector<Box> taken = {{0, 0, 200, 30}, {330, 0, 150, 30}, {316, MAP_H - 48, 164, 48}};
  // Portland first so nothing covers it
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < wxmap::NTOWNS; i++) {
      const wxmap::Town &t = wxmap::TOWNS[i];
      bool home = i == 0;
      if ((pass == 0) != home) continue;
      if ((t.tier == 0 && mpp >= 0.45f) || (t.tier == 1 && mpp >= 1.5f)) continue;
      int sx = (int) lroundf(CX + t.x * 0.1f * k), sy = (int) lroundf(CY - t.y * 0.1f * k);
      if (sx < 4 || sy < 4 || sx >= px::W - 4 || sy >= MAP_H - 4) continue;
      std::string n = t.name;
      int w = tw(n, 2) + 4;
      Box cand[2] = {{sx + 7, sy - 7, w, 15}, {sx - 7 - w, sy - 7, w, 15}};
      int pick = -1;
      for (int c = 0; c < 2 && pick < 0; c++) {
        Box &b = cand[c];
        if (b.x < 0 || b.x + b.w > px::W || b.y < 0 || b.y + b.h > MAP_H) continue;
        bool clash = false;
        for (auto &o : taken)
          if (b.hits(o)) clash = true;
        if (!clash) pick = c;
      }
      if (home) {
        px::disc(sx, sy, 2, C_HOME);
        for (int a = 0; a < 32; a++) {  // ring
          float an = a * 0.19635f;
          px::put(sx + (int) lroundf(cosf(an) * 6), sy + (int) lroundf(sinf(an) * 6), C_HOME);
          px::put(sx + (int) lroundf(cosf(an) * 7), sy + (int) lroundf(sinf(an) * 7), C_SHADOW);
        }
        if (pick < 0) pick = 0;
      } else {
        if (pick < 0) continue;
        px::rect(sx - 1, sy - 1, 3, 3, C_SHADOW);
        px::put(sx, sy, C_TOWN);
      }
      Box b = cand[pick];
      taken.push_back(b);
      taken.push_back({sx - 3, sy - 3, 7, 7});
      txt_sh(b.x + 2, b.y + 1, n, home ? C_HOME : C_TOWN, 2);
    }
}

inline void legend() {
  // bottom-right corner of the map: RAIN and SNOW ramps
  int x0 = 324, y0 = MAP_H - 42;
  for (int j = y0; j < MAP_H - 4; j++)
    for (int i = x0; i < px::W - 6; i++) px::buf[j * px::W + i] = px::quarter(px::buf[j * px::W + i]);
  const char *names[2] = {"RAIN", "SNOW"};
  for (int r = 0; r < 2; r++) {
    int y = y0 + 5 + r * 18;
    txt(x0 + 6, y, names[r], C_DIM, 2);
    for (int l = 0; l < 7; l++) px::rect(x0 + 62 + l * 12, y + 1, 11, 12, LUT[r * 8 + 1 + l]);
  }
}

inline void compose(uint32_t e) {
  Slot *s = e ? find(view, e) : nullptr;
  cur_cells = s ? s->cells : nullptr;
  uint16_t *save = px::buf;
  px::buf = base;
  for (int y = 0; y < MAP_H; y++) {
    uint16_t *row = base + y * px::W;
    if (!cur_cells) {
      for (int x = 0; x < px::W; x++) row[x] = C_SEA;
      continue;
    }
    const uint8_t *cr = cur_cells + (y >> 1) * GW;
    for (int x = 0; x < px::W; x += 2) {
      uint8_t v = cr[x >> 1];
      uint16_t c = (v && v < 24) ? LUT[v] : C_SEA;
      row[x] = c, row[x + 1] = c;
    }
  }
  draw_lines();
  draw_towns();
  legend();
  px::buf = save;
  base_view = view, base_epoch = e;
  base_dirty = false;
}

// ---- status ----------------------------------------------------------------------------------
inline uint16_t kind_colour() {
  return kind == 'R' ? C_KIND_R : kind == 'S' ? C_KIND_S : kind == 'H' ? C_KIND_H : C_DIM;
}

inline void draw_top(uint32_t e) {
  if (status == "NO DATA" || status == "WAITING") {
    txt_sh(8, 8, status, status == "WAITING" ? C_DIM : C_NONE, 2);
  } else if (e) {
    std::string l = label_of(e);
    txt_sh(8, 8, l, e == latest ? C_TXT : C_DIM, 2);
    if (e != latest && latest > e) {
      char b[16];
      snprintf(b, sizeof b, "-%d MIN", (int) ((latest - e) / 60));
      txt_sh(8 + tw(l, 2) + 10, 8, b, C_FAINT, 2);
    }
  }
  if (paused) txt_sh(CX - tw("PAUSED", 2) / 2, 8, "PAUSED", C_PAUSE, 2);
  char b[16];
  snprintf(b, sizeof b, "%d MI", (int) HALF[view]);
  txt_sh(px::W - 8 - tw(b, 2), 8, b, C_TXT, 2);
}

inline void draw_strip(const std::vector<uint32_t> &have, uint32_t e) {
  px::rect(0, MAP_H, px::W, px::H - MAP_H, C_PANEL);
  px::hline(0, MAP_H, px::W, C_RULE);
  // frame bar: one segment per frame of the hour, the one shown bright
  int n = std::max<int>(1, (int) epochs.size());
  float sw = (px::W - 24) / (float) n;
  for (int i = 0; i < (int) epochs.size(); i++) {
    bool has = find(view, epochs[i]) != nullptr;
    uint16_t c = epochs[i] == e ? C_BARON : has ? C_BAR : C_PANEL;
    px::rect(12 + (int) (i * sw) + 1, MAP_H + 5, (int) sw - 2, 4, c);
  }
  std::string s = summary;
  if (tw(s, 3) > px::W - 24) s = s.substr(0, (px::W - 24) / 18);
  txt(12, MAP_H + 15, s, kind_colour(), 3);
  txt(12, MAP_H + 42, detail, C_DIM, 2);
  if (status == "NEXRAD") txt_r(px::W - 12, MAP_H + 42, "NEXRAD", C_FAINT, 2);
}

// ---- data from the PC ---------------------------------------------------------------------------
inline std::vector<std::string> csv(const std::string &s) {
  std::vector<std::string> out;
  size_t a = 0;
  if (s.empty()) return out;
  while (true) {
    size_t b = s.find(',', a);
    out.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
    if (b == std::string::npos) break;
    a = b + 1;
  }
  return out;
}

inline void take_frame(int v, uint32_t e, int row, const std::string &r) {
  if (v < 0 || v > 1 || row < 0 || row >= GH) return;
  Slot *s = find(v, e);
  if (!s && row > 0) return;  // missed the first piece
  if (!s) {
    // a free slot, else one not in the loop, else the oldest
    for (auto &c : slots[v])
      if (!c.cells || !c.epoch) { s = &c; break; }
    if (!s)
      for (auto &c : slots[v]) {
        bool used = false;
        for (auto x : epochs) used |= x == c.epoch;
        if (!used) { s = &c; break; }
      }
    if (!s) {
      s = &slots[v][0];
      for (auto &c : slots[v])
        if (c.epoch < s->epoch) s = &c;
    }
    if (!s->cells) s->cells = (uint8_t *) heap_caps_malloc(CELLS, MALLOC_CAP_SPIRAM);
    if (!s->cells) return;
  }
  uint8_t *out = s->cells;
  if (row == 0) memset(out, 0, CELLS);
  int i = row * GW, cnt = 0;
  for (char ch : r) {
    if (ch >= '0' && ch <= '9') {
      cnt = cnt * 10 + (ch - '0');
      continue;
    }
    int k = cnt ? cnt : 1;
    uint8_t val = ch == '.' ? 0 : (uint8_t) std::max(0, std::min(23, ch - 64));
    if (i + k > CELLS) k = CELLS - i;
    memset(out + i, val, k);
    i += k;
    cnt = 0;
    if (i >= CELLS) break;
  }
  s->epoch = e;
  if (v == view && e == base_epoch) base_dirty = true;
}

inline void update(const std::string &data) {
  std::string f[9];
  size_t p = 0;
  while (p < data.size()) {
    size_t end = data.find('\n', p);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(p, end - p);
    p = end + 1;
    int n = px::split(line, f, 9);
    if (n >= 5 && f[0] == "frame") {
      take_frame(atoi(f[1].c_str()), (uint32_t) strtoul(f[2].c_str(), nullptr, 10), atoi(f[3].c_str()), f[4]);
    } else if (n >= 8 && f[0] == "meta") {
      uint32_t shown = 0;
      auto have = loop_frames();
      if (!have.empty()) shown = have[std::min<int>(pos, have.size() - 1)];
      latest = (uint32_t) strtoul(f[1].c_str(), nullptr, 10);
      epochs.clear();
      for (auto &s : csv(f[2])) epochs.push_back((uint32_t) strtoul(s.c_str(), nullptr, 10));
      labels = csv(f[3]);
      summary = f[4], detail = f[5], kind = f[6].empty() ? '-' : f[6][0], status = f[7];
      // keep showing the same frame when paused
      if (paused && shown) {
        auto h = loop_frames();
        for (int i = 0; i < (int) h.size(); i++)
          if (h[i] == shown) pos = i;
      }
      base_dirty = true;
    }
  }
  rx_ms = esphome::millis();
}

// ---- touch ----------------------------------------------------------------------------------
inline void handle_touch(uint32_t now) {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  auto have = loop_frames();
  if (e == px::TAP) {
    uint32_t shown = have.empty() ? 0 : have[std::min<int>(pos, have.size() - 1)];
    view ^= 1;
    auto h = loop_frames();
    pos = (int) h.size() - 1;
    for (int i = 0; i < (int) h.size(); i++)
      if (h[i] == shown) pos = i;
    if (pos < 0) pos = 0;
    base_dirty = true;
    step_ms = now;
    return;
  }
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    if (have.empty()) return;
    paused = true;
    pause_ms = now;
    pos = std::max(0, std::min((int) have.size() - 1, pos + (e == px::SWIPE_LEFT ? 1 : -1)));
    return;
  }
  if (e == px::SWIPE_UP || e == px::SWIPE_DOWN) {
    paused = false;
    step_ms = now;
  }
}

// ---- entry points ---------------------------------------------------------------------------------
inline void init() {
  colours();
  base = (uint16_t *) heap_caps_malloc(px::W * px::H * 2, MALLOC_CAP_SPIRAM);
}

inline void frame() {
  if (!base) return;
  uint32_t now = esphome::millis();
  handle_touch(now);
  if (paused && now - pause_ms > RESUME_MS) paused = false, step_ms = now;
  if (rx_ms && now - rx_ms > 15 * 60000) status = "NO DATA";

  auto have = loop_frames();
  if (have.empty()) pos = 0;
  else if (pos >= (int) have.size()) pos = (int) have.size() - 1;
  if (!paused && !have.empty()) {
    bool last = pos >= (int) have.size() - 1;
    if (now - step_ms >= (last ? HOLD_MS : STEP_MS)) {
      pos = last ? 0 : pos + 1;
      step_ms = now;
    }
  }
  uint32_t e = have.empty() ? 0 : have[pos];
  if (base_dirty || e != base_epoch || view != base_view) compose(e);
  memcpy(px::buf, base, px::W * px::H * 2);
  draw_top(e);
  draw_strip(have, e);
  px::present();
}

}  // namespace radar
