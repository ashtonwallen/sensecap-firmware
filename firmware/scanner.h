// Scanner: what a Uniden handheld scanner on the PC's USB port is doing right now.
// Top half: the channel it is stopped on in large type, with its category (colour + icon), group,
// frequency, talk time, signal bars and audio level; or SCANNING with the channel sweep and the last hit.
// Bottom half: recent transmissions, newest first (time, channel, seconds), with up to two lines of the
// transcript under each. A new one is added at the top and the rest shift down; nothing crawls.
// Touch: tap a transmission for its full transcript (tap again to close); swipe left/right to filter by
// category; swipe up/down for today's busiest channels; HOLD / SCAN / SKIP press the scanner's own keys.
// Full 480x480 through pixels.h (no LVGL). The PC companion (companion/sensecap/scanner.py) sends
// tab-separated lines through the set_scanner action:
//   st    <RX|SCAN|HOLD|OFF>  <USB|APP|->  audio 0/1  keys 0/1  banks (10 x 0/1, 1 = scanned)  note
//   now   channel  MHz  cat  name  group  talk_s  signal 0-5  level 0-9  open 0/1
//   last  hh:mm  cat  name
//   hist  n          then n lines:  h  id  hh:mm  cat  seconds  conf  MHz  name  transcript
//   tops  n          then n lines:  top  cat  count  seconds  name
// conf: 0 no transcript, 1 low confidence, 2 normal. A message without hist/tops leaves those lists alone.
// cat is an index into CATS below. Key presses go back in the "Key" text sensor as hold#n, scan#n, skip#n.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace scanner {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "scanner.h must be included before pixels.h");

struct Cat {
  const char *label;
  uint32_t rgb;
  uint8_t icon[8];
};
static const int NCAT = 12;
static const Cat CATS[NCAT] = {
    {"AIR", 0x7FC8FF, {0x18, 0x18, 0x7E, 0xFF, 0x18, 0x18, 0x3C, 0x00}},
    {"MARINE", 0x2EC4A0, {0x18, 0x24, 0x18, 0x7E, 0x18, 0x99, 0x5A, 0x3C}},
    {"RAIL", 0xF2A33A, {0x42, 0xFF, 0x42, 0x42, 0xFF, 0x42, 0x42, 0xFF}},
    {"FIRE", 0xFF5545, {0x10, 0x30, 0x3A, 0x7E, 0xEF, 0xC7, 0xC6, 0x7C}},
    {"EMS", 0xF1F4F7, {0x3C, 0x3C, 0xFF, 0xFF, 0xFF, 0xFF, 0x3C, 0x3C}},
    {"POLICE", 0x6F86FF, {0xFF, 0xFF, 0xDB, 0xFF, 0xFF, 0x7E, 0x3C, 0x18}},
    {"MUTUAL AID", 0xB58CFF, {0x18, 0x3C, 0x66, 0xC3, 0xC3, 0x66, 0x3C, 0x18}},
    {"WORKS", 0xE6D25A, {0x99, 0x7E, 0x66, 0xC3, 0xC3, 0x66, 0x7E, 0x99}},
    {"HAM", 0x8BD450, {0x99, 0x5A, 0x3C, 0x18, 0x18, 0x18, 0x3C, 0x7E}},
    {"FRS", 0xFF8FC0, {0x40, 0x40, 0x7C, 0x44, 0x7C, 0x7C, 0x6C, 0x7C}},
    {"WEATHER", 0x9FB8C8, {0x00, 0x38, 0x7E, 0xFF, 0xFF, 0x00, 0x54, 0xA8}},
    {"OTHER", 0x8893A2, {0x00, 0x00, 0x18, 0x3C, 0x3C, 0x18, 0x00, 0x00}},
};

static const int TOP_H = 26, NOW_Y = 26, NOW_H = 202, LIST_Y = 228;
static const int BTN_Y = 186, BTN_H = 36, BTN_W = 92, BTN1_X = 280, BTN2_X = 380;

inline uint16_t C_BG, C_PANEL, C_RULE, C_TXT, C_DIM, C_FAINT, C_BTN, C_SCAN, C_WARN;
inline uint16_t C_CAT[NCAT];

struct Now {
  bool valid = false, open = false;
  int ch = 0, cat = NCAT - 1, sig = 0, lvl = 0;
  std::string freq, name, group;
  uint32_t base_ms = 0;  // millis() when the talk time was zero
};
struct Entry {
  int id = 0, cat = NCAT - 1, dur = 0, conf = 0;
  std::string time, freq, name, text;
};
struct Top {
  int cat = NCAT - 1, count = 0, secs = 0;
  std::string name;
};
struct Box {
  int y0, y1, id;
};

inline std::string state = "OFF", link = "-", note = "WAITING FOR PC", banks = "0000000000";
inline bool audio = false, keys = false;
inline Now cur;
inline bool last_valid = false;
inline std::string last_time, last_name;
inline int last_cat = NCAT - 1;
inline std::vector<Entry> hist;
inline std::vector<Top> tops;
inline std::vector<Box> boxes;
inline int filter = -1;  // -1 all, else a category
inline int page = 0;     // 0 transmissions, 1 busiest
inline int card_id = -1;
inline int newest_id = -1;
inline uint32_t newest_ms = 0, rx_ms = 0, card_ms = 0, btn_ms = 0;
inline int btn_hit = 0;
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0;
inline bool ready = false;
// A key press for the PC to pass on to the scanner (the YAML publishes it).
inline std::string key_out;
inline bool key_dirty = false;
inline int key_n = 0;

inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
inline int cat_of(const std::string &s) { return clampi(atoi(s.c_str()), 0, NCAT - 1); }
inline int tw(const std::string &s, int sc) { return s.empty() ? 0 : px::text_width(s.c_str(), sc); }
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_r(int xr, int y, const std::string &s, uint16_t c, int sc) { txt(xr - tw(s, sc), y, s, c, sc); }
inline void txt_c(int cx, int y, const std::string &s, uint16_t c, int sc) { txt(cx - tw(s, sc) / 2, y, s, c, sc); }

// Cut to at most n characters; a cut ends in "..".
inline std::string trunc(const std::string &s, int n) {
  if ((int) s.size() <= n) return s;
  if (n <= 2) return s.substr(0, n);
  std::string t = s.substr(0, n - 2);
  while (!t.empty() && t.back() == ' ') t.pop_back();
  return t + "..";
}

// Word wrap to lines of at most `width` characters. More text than `max` lines: the last ends in "..".
inline std::vector<std::string> wrap(const std::string &s, int width, int max, bool *cut = nullptr) {
  std::vector<std::string> out;
  std::string line;
  size_t i = 0;
  bool more = false;
  while (i < s.size()) {
    while (i < s.size() && s[i] == ' ') i++;
    size_t j = s.find(' ', i);
    if (j == std::string::npos) j = s.size();
    if (j == i) break;
    std::string word = s.substr(i, j - i);
    if ((int) word.size() > width) word = word.substr(0, width), j = i + width;  // hard break
    if (!line.empty() && (int) (line.size() + 1 + word.size()) > width) {
      if ((int) out.size() == max - 1) {
        more = true;
        break;
      }
      out.push_back(line);
      line.clear();
    }
    line += (line.empty() ? "" : " ") + word;
    i = j;
  }
  if (more) {
    while (!line.empty() && (int) line.size() > width - 2) {
      size_t sp = line.rfind(' ');
      line = sp == std::string::npos ? line.substr(0, width - 2) : line.substr(0, sp);
    }
    line += "..";
  }
  if (!line.empty()) out.push_back(line);
  if (cut) *cut = more;
  return out;
}

inline void icon(int x, int y, int cat, int sc, uint16_t c) {
  for (int r = 0; r < 8; r++)
    for (int k = 0; k < 8; k++)
      if (CATS[cat].icon[r] & (128 >> k)) px::rect(x + k * sc, y + r * sc, sc, sc, c);
}

inline void frame_rect(int x, int y, int w, int h, uint16_t c) {
  px::hline(x, y, w, c), px::hline(x, y + h - 1, w, c);
  px::vline(x, y, h, c), px::vline(x + w - 1, y, h, c);
}

inline void colours() {
  C_BG = px::hex(0x0B0E13), C_PANEL = px::hex(0x141A23), C_RULE = px::hex(0x263040);
  C_TXT = px::hex(0xE8ECF1), C_DIM = px::hex(0x8893A2), C_FAINT = px::hex(0x4A5565);
  C_BTN = px::hex(0x1E2836), C_SCAN = px::hex(0x5FD0C8), C_WARN = px::hex(0xE0A040);
  for (int i = 0; i < NCAT; i++) C_CAT[i] = px::hex(CATS[i].rgb);
}

inline std::string mmss(int s) {
  char b[16];
  snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
  return b;
}

// ---- top bar --------------------------------------------------------------------------------
inline void draw_top() {
  px::rect(0, 0, px::W, TOP_H, C_PANEL);
  px::hline(0, TOP_H - 1, px::W, C_RULE);
  txt(8, 6, "SCANNER", C_DIM, 2);
  txt(120, 6, link == "-" ? "" : link, C_FAINT, 2);
  txt(180, 6, "AUDIO", audio ? C_DIM : C_FAINT, 2);
  if (!audio) px::hline(178, 12, 64, C_FAINT);  // struck through: no audio input
  if (clock_ok) {
    char b[8];
    snprintf(b, sizeof b, "%02d:%02d", clock_h, clock_m);
    txt_r(px::W - 8, 6, b, C_TXT, 2);
  }
}

// ---- now panel ------------------------------------------------------------------------------
inline void button(int x, const char *label, int which, uint32_t now) {
  bool lit = btn_hit == which && now - btn_ms < 400;
  px::rect(x, BTN_Y, BTN_W, BTN_H, lit ? C_FAINT : C_BTN);
  frame_rect(x, BTN_Y, BTN_W, BTN_H, C_FAINT);
  txt_c(x + BTN_W / 2, BTN_Y + 11, label, C_TXT, 2);
}

// The channel name as large as fits: one line at 6x/5x/4x, else two lines at 4x or 3x.
inline void big_name(const std::string &name, int x, int y, int h, int wmax, uint16_t c) {
  for (int sc = 6; sc >= 4; sc--)
    if (tw(name, sc) <= wmax) {
      txt(x, y + (h - 7 * sc) / 2, name, c, sc);
      return;
    }
  for (int sc = 4; sc >= 3; sc--) {
    bool cut = false;
    auto lines = wrap(name, wmax / (6 * sc), 2, &cut);
    if (cut && sc > 3) continue;
    int lh = 7 * sc + 8, y0 = y + (h - ((int) lines.size() * lh - 8)) / 2;
    for (size_t i = 0; i < lines.size(); i++) txt(x, y0 + (int) i * lh, lines[i], c, sc);
    return;
  }
}

inline void draw_last(int y) {
  if (!last_valid) return;
  txt(14, y, "LAST", C_FAINT, 2);
  txt(74, y, last_time, C_DIM, 2);
  icon(146, y - 1, last_cat, 2, C_CAT[last_cat]);
  txt(170, y, trunc(last_name, 25), C_TXT, 2);
}

inline void draw_now(uint32_t now) {
  px::rect(0, NOW_Y, px::W, NOW_H, C_BG);
  bool rx = state == "RX", hold = state == "HOLD";
  if ((rx || hold) && cur.valid) {
    uint16_t cc = C_CAT[cur.cat];
    px::rect(0, NOW_Y, 6, NOW_H - 1, cur.open ? cc : px::half(cc));
    icon(16, 36, cur.cat, 3, cc);
    txt(48, 38, CATS[cur.cat].label, cc, 3);
    if (hold) txt(48 + tw(CATS[cur.cat].label, 3) + 18, 42, "HOLD", C_WARN, 2);
    if (cur.open) txt_r(px::W - 12, 38, mmss((int) ((now - cur.base_ms) / 1000)), C_TXT, 3);
    big_name(cur.name, 16, 68, 82, px::W - 28, C_TXT);
    txt(16, 156, trunc(cur.group, 37), C_DIM, 2);
    // audio level: ten segments
    for (int i = 0; i < 10; i++)
      px::rect(16 + i * 25, 176, 22, 4, cur.open && i < cur.lvl ? cc : C_RULE);
    txt(16, 193, cur.freq, C_TXT, 3);
    char b[12];
    snprintf(b, sizeof b, "CH%d", cur.ch);
    if (cur.ch > 0) txt(16 + tw(cur.freq, 3) + 12, 198, b, C_DIM, 2);
    for (int i = 0; i < 5; i++) {  // signal bars
      int h = 6 + i * 5;
      px::rect(240 + i * 7, 214 - h, 5, h, cur.open && i < cur.sig ? C_TXT : C_RULE);
    }
  } else if (state == "SCAN") {
    txt(16, 40, "SCANNING", C_SCAN, 5);
    // which channel the sweep is on: the scanner doesn't report it, so this follows its scan order
    int on[10], n = 0;
    for (int i = 0; i < 10 && i < (int) banks.size(); i++)
      if (banks[i] == '1') on[n++] = i;
    int bank = -1;
    if (n) {
      int k = (int) ((now / 150) % (uint32_t) (n * 30));
      bank = on[k / 30];
      char b[12];
      snprintf(b, sizeof b, "CH%d", bank * 30 + k % 30 + 1);
      txt_r(px::W - 12, 47, b, C_DIM, 3);
    }
    for (int i = 0; i < 10; i++) {
      int x = 16 + i * 45;
      bool en = i < (int) banks.size() && banks[i] == '1';
      if (i == bank) px::rect(x, 96, 40, 30, C_SCAN);
      else frame_rect(x, 96, 40, 30, en ? C_FAINT : C_RULE);
      char b[4];
      snprintf(b, sizeof b, "%d", i + 1);
      txt_c(x + 20, 104, b, i == bank ? C_BG : en ? C_DIM : C_RULE, 2);
    }
    draw_last(150);
  } else {
    txt(16, 44, "NO SCANNER", C_DIM, 4);
    auto lines = wrap(note, 37, 2);
    for (size_t i = 0; i < lines.size(); i++) txt(16, 92 + (int) i * 20, lines[i], C_FAINT, 2);
    draw_last(150);
  }
  if (keys && state != "OFF") {
    if (hold) button(BTN1_X, "SCAN", 1, now);
    else button(BTN1_X, "HOLD", 1, now);
    if (rx) button(BTN2_X, "SKIP", 2, now);
  }
  px::hline(0, NOW_Y + NOW_H - 1, px::W, C_RULE);
}

// ---- transmissions --------------------------------------------------------------------------
inline void draw_filter_row(const char *title, uint16_t c) {
  px::rect(0, LIST_Y, px::W, 22, C_PANEL);
  px::hline(0, LIST_Y + 22, px::W, C_RULE);
  txt(8, LIST_Y + 4, title, c, 2);
}

inline void draw_list(uint32_t now) {
  px::rect(0, LIST_Y, px::W, px::H - LIST_Y, C_BG);
  draw_filter_row(filter < 0 ? "ALL" : CATS[filter].label, filter < 0 ? C_DIM : C_CAT[filter]);
  // one mark per category heard, the chosen one full height
  bool seen[NCAT] = {};
  for (auto &e : hist) seen[e.cat] = true;
  int x = px::W - 10;
  for (int i = NCAT - 1; i >= 0; i--)
    if (seen[i]) {
      x -= 14;
      bool on = filter < 0 || filter == i;
      px::rect(x, LIST_Y + (on ? 5 : 9), 10, on ? 12 : 4, on ? C_CAT[i] : px::half(C_CAT[i]));
    }
  boxes.clear();
  int y = LIST_Y + 26;
  bool any = false;
  for (auto &e : hist) {
    if (filter >= 0 && e.cat != filter) continue;
    any = true;
    std::vector<std::string> lines;
    if (e.conf > 0 && !e.text.empty()) lines = wrap(e.text, 38, 2);
    int h = 22 + (int) lines.size() * 18 + 4;
    if (y + h > px::H) break;
    if (e.id == newest_id && now - newest_ms < 4000) px::rect(0, y - 2, 4, h - 2, C_CAT[e.cat]);
    txt(8, y, e.time, C_DIM, 2);
    icon(74, y - 1, e.cat, 2, C_CAT[e.cat]);
    char d[12];
    snprintf(d, sizeof d, "%dS", e.dur);
    txt_r(px::W - 8, y, d, C_DIM, 2);
    int room = (px::W - 8 - tw(d, 2) - 12 - 98) / 12;
    txt(98, y, trunc(e.name, room), C_TXT, 2);
    for (size_t i = 0; i < lines.size(); i++)
      txt(8, y + 20 + (int) i * 18, lines[i], e.conf == 1 ? C_FAINT : C_DIM, 2);
    boxes.push_back({y - 3, y + h - 3, e.id});
    y += h;
    px::hline(8, y - 4, px::W - 16, C_PANEL);
  }
  if (!any) txt(8, LIST_Y + 34, "NO TRANSMISSIONS", C_FAINT, 2);
}

inline void draw_tops() {
  px::rect(0, LIST_Y, px::W, px::H - LIST_Y, C_BG);
  draw_filter_row("BUSIEST TODAY", C_DIM);
  int best = 1;
  for (auto &t : tops) best = t.count > best ? t.count : best;
  int y = LIST_Y + 30;
  for (auto &t : tops) {
    if (y + 26 > px::H) break;
    icon(8, y, t.cat, 2, C_CAT[t.cat]);
    txt(32, y + 1, trunc(t.name, 20), C_TXT, 2);
    int w = 150 * t.count / best;
    px::rect(282, y + 2, 150, 12, C_PANEL);
    px::rect(282, y + 2, w < 2 ? 2 : w, 12, C_CAT[t.cat]);
    char b[12];
    snprintf(b, sizeof b, "%d", t.count);
    txt_r(px::W - 6, y + 1, b, C_DIM, 2);
    y += 27;
  }
  if (tops.empty()) txt(8, LIST_Y + 34, "NO TRANSMISSIONS", C_FAINT, 2);
}

inline const Entry *find(int id) {
  for (auto &e : hist)
    if (e.id == id) return &e;
  return nullptr;
}

inline void draw_card(const Entry &e) {
  px::rect(0, NOW_Y, px::W, px::H - NOW_Y, C_PANEL);
  uint16_t cc = C_CAT[e.cat];
  px::rect(0, NOW_Y, 6, px::H - NOW_Y, cc);
  icon(16, 36, e.cat, 3, cc);
  txt(48, 38, CATS[e.cat].label, cc, 3);
  txt_r(px::W - 12, 38, e.time, C_TXT, 3);
  auto name = wrap(e.name, 25, 2);
  int y = 72;
  for (auto &l : name) txt(16, y, l, C_TXT, 3), y += 28;
  char b[40];
  snprintf(b, sizeof b, "%s   %dS", e.freq.c_str(), e.dur);
  txt(16, y + 2, b, C_DIM, 2);
  if (e.conf == 1) txt_r(px::W - 12, y + 2, "LOW CONFIDENCE", C_WARN, 2);
  y += 26;
  px::hline(16, y, px::W - 28, C_RULE);
  y += 10;
  if (e.conf == 0 || e.text.empty()) {
    txt(16, y, "NO TRANSCRIPT", C_FAINT, 2);
    return;
  }
  int max = (px::H - 6 - y) / 18;
  auto lines = wrap(e.text, 37, max);
  for (auto &l : lines) txt(16, y, l, C_TXT, 2), y += 18;
}

// ---- data from the PC -----------------------------------------------------------------------
inline void update(const std::string &data) {
  uint32_t now = esphome::millis();
  rx_ms = now;
  std::vector<Entry> fresh;
  std::vector<Top> ftops;
  bool got_hist = false, got_tops = false, got_now = false, got_last = false;
  size_t pos = 0;
  std::string f[10];
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 10);
    if (f[0] == "st" && n >= 6) {
      state = f[1], link = f[2], audio = f[3] == "1", keys = f[4] == "1", banks = f[5];
      note = n >= 7 ? f[6] : "";
    } else if (f[0] == "now" && n >= 10) {
      got_now = true;
      cur.valid = true;
      cur.ch = atoi(f[1].c_str()), cur.freq = f[2], cur.cat = cat_of(f[3]), cur.name = f[4], cur.group = f[5];
      cur.base_ms = now - (uint32_t) (atof(f[6].c_str()) * 1000);
      cur.sig = clampi(atoi(f[7].c_str()), 0, 5), cur.lvl = clampi(atoi(f[8].c_str()), 0, 10);
      cur.open = f[9] == "1";
    } else if (f[0] == "last" && n >= 4) {
      got_last = true;
      last_valid = true, last_time = f[1], last_cat = cat_of(f[2]), last_name = f[3];
    } else if (f[0] == "hist") {
      got_hist = true;
    } else if (f[0] == "tops") {
      got_tops = true;
    } else if (f[0] == "h" && n >= 8 && fresh.size() < 30) {
      Entry e;
      e.id = atoi(f[1].c_str()), e.time = f[2], e.cat = cat_of(f[3]), e.dur = atoi(f[4].c_str());
      e.conf = clampi(atoi(f[5].c_str()), 0, 2), e.freq = f[6], e.name = f[7];
      if (n >= 9) e.text = f[8];
      fresh.push_back(e);
    } else if (f[0] == "top" && n >= 5 && ftops.size() < 9) {
      Top t;
      t.cat = cat_of(f[1]), t.count = atoi(f[2].c_str()), t.secs = atoi(f[3].c_str()), t.name = f[4];
      ftops.push_back(t);
    }
  }
  if (!got_now) cur.valid = false;
  (void) got_last;
  if (got_hist) {
    if (!fresh.empty() && fresh[0].id != newest_id) {
      if (newest_id >= 0) newest_ms = now;
      newest_id = fresh[0].id;
    }
    hist.swap(fresh);
  }
  if (got_tops) tops.swap(ftops);
}

inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

// ---- touch ----------------------------------------------------------------------------------
inline void press(const char *key, int which, uint32_t now) {
  char b[24];
  snprintf(b, sizeof b, "%s#%d", key, ++key_n);
  key_out = b, key_dirty = true;
  btn_hit = which, btn_ms = now;
}

inline void step_filter(int d) {
  bool seen[NCAT] = {};
  for (auto &e : hist) seen[e.cat] = true;
  for (int k = 0; k < NCAT + 1; k++) {
    filter += d;
    if (filter >= NCAT) filter = -1;
    if (filter < -1) filter = NCAT - 1;
    if (filter < 0 || seen[filter]) return;
  }
  filter = -1;
}

inline void handle_touch(uint32_t now) {
  px::Event e = px::poll();
  if (e == px::NONE) return;
  int x = px::event_x, y = px::event_y;
  if (card_id >= 0) {
    if (e == px::TAP) card_id = -1;
    return;
  }
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    page = 0;
    step_filter(e == px::SWIPE_LEFT ? 1 : -1);
  } else if (e == px::SWIPE_UP || e == px::SWIPE_DOWN) {
    page = 1 - page;
  } else if (e == px::TAP) {
    if (keys && state != "OFF" && y >= BTN_Y - 6 && y < BTN_Y + BTN_H + 6) {
      if (x >= BTN1_X - 4 && x < BTN1_X + BTN_W + 4) return press(state == "HOLD" ? "scan" : "hold", 1, now);
      if (state == "RX" && x >= BTN2_X - 4 && x < BTN2_X + BTN_W + 4) return press("skip", 2, now);
    }
    if (page == 0 && y >= LIST_Y + 22)
      for (auto &b : boxes)
        if (y >= b.y0 && y < b.y1) {
          card_id = b.id, card_ms = now;
          return;
        }
  }
}

inline void init() {
  colours();
  ready = true;
}

inline void frame() {
  if (!ready) return;
  uint32_t now = esphome::millis();
  handle_touch(now);
  if (rx_ms && now - rx_ms > 30000 && state != "OFF") state = "OFF", note = "NO DATA FROM PC", link = "-";
  if (card_id >= 0 && now - card_ms > 120000) card_id = -1;
  draw_top();
  const Entry *e = card_id >= 0 ? find(card_id) : nullptr;
  if (card_id >= 0 && !e) card_id = -1;
  if (e) {
    draw_card(*e);
  } else {
    draw_now(now);
    if (page == 0) draw_list(now);
    else draw_tops();
  }
  px::present();
}

}  // namespace scanner
