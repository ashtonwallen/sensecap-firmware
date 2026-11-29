// Tower: Portland Jetport (KPWM) air traffic control voice as text.
// Transcript lines arrive as the controller and pilots speak, newest at the bottom, each with its time and
// frequency; callsigns are picked out, words the speech model was unsure of are faint and in brackets.
// Lines move up as whole entries; nothing scrolls mid-line. A row of frequency buttons along the bottom
// chooses what the PC listens to; a small mark on a button shows activity there.
// Touch: tap a button to listen there; tap an entry for its card (aircraft matched from live traffic, and the
// full text; tap to close); swipe down for older entries, up for newer.
// Full 480x480 through pixels.h (no LVGL), redrawn only when something changes. The PC companion
// (companion/sensecap/tower.py) sends tab-separated lines through the set_tower action:
//   st    <LIVE|WAIT|BUSY|OFF>  selected  receiving 0/1  signal 0-5  note  model
//   act   one character per button: 2 receiving now, 1 heard lately, 0 quiet, - not watched
//   list  n          then n lines, oldest first:  e  id  hh:mm  button  seconds  conf  key  callsign  text
//   ac    key  callsign  type  type name  route  altitude ft  distance nm  direction  climb  speed kt  where
// In the text {..} marks a callsign and (..?) words the model was unsure of. conf: 0 nothing clear (the
// text is then the number of such calls in a row, if more than one), 1 low confidence, 2 normal. A message without list leaves the transcript alone.
// The selected button goes back in the "View" text sensor as its id (TWR, GND, ...).
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace tower {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "tower.h must be included before pixels.h");

struct Button {
  const char *id, *label, *mhz;
};
// KPWM frequencies from the FAA chart supplement (AirNav, FAA data effective 26 Nov 2026). Order matches FREQS
// in companion/sensecap/tower.py.
static const int NBTN = 6;
static const Button BUTTONS[NBTN] = {
    {"TWR", "TOWER", "120.9"},     {"GND", "GROUND", "121.9"}, {"APP", "APPROACH", "119.75"},
    {"ATIS", "ATIS", "119.05"},    {"CTR", "CENTER", "132.4"}, {"GRD", "GUARD", "121.5"},
};

static const int TOP_H = 32, AREA_Y0 = 38, BTN_Y = 422, BTN_H = 54, AREA_Y1 = BTN_Y - 6;
static const int LINE_H = 19, HEAD_H = 20, GAP = 9, X0 = 10, COLS = 38;

inline uint16_t C_BG, C_PANEL, C_RULE, C_TXT, C_DIM, C_FAINT, C_CALL, C_LIVE, C_BTN, C_SEL;

struct Word {
  std::string s;
  bool call = false, unsure = false;
};
struct Entry {
  int id = 0, btn = 0, secs = 0, conf = 0;
  std::string time, key, call, text;
  std::vector<std::vector<Word>> lines;  // wrapped once, when it arrives
};
struct Aircraft {
  std::string key, call, type, type_name, route, dir, climb, where;
  int alt = 0, dist = 0, speed = 0;
};
struct Box {
  int y0, y1, id;
};

inline std::string state = "WAIT", note, model;
inline bool rx = false;
inline int sig = 0;
inline char act[NBTN + 1] = "------";
inline std::vector<Entry> entries;  // oldest first
inline std::vector<Aircraft> planes;
inline std::vector<Box> boxes;
inline int sel = 0;
inline int back = 0;  // newest entries skipped (swipe down to read older ones)
inline int card_id = -1;
inline uint32_t rx_ms = 0, card_ms = 0, back_ms = 0;
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0;
inline bool ready = false, dirty = true, got_data = false;
inline int btn_x[NBTN], btn_w[NBTN];
inline bool view_dirty = true;  // the YAML publishes BUTTONS[sel].id and clears this
inline bool sel_dirty = false;  // the YAML saves sel and clears this

inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
inline int tw(const std::string &s, int sc) { return s.empty() ? 0 : px::text_width(s.c_str(), sc); }
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_r(int xr, int y, const std::string &s, uint16_t c, int sc) { txt(xr - tw(s, sc), y, s, c, sc); }
inline void txt_c(int cx, int y, const std::string &s, uint16_t c, int sc) { txt(cx - tw(s, sc) / 2, y, s, c, sc); }

inline std::string trunc(const std::string &s, int n) {
  if ((int) s.size() <= n) return s;
  if (n <= 2) return s.substr(0, n);
  std::string t = s.substr(0, n - 2);
  while (!t.empty() && t.back() == ' ') t.pop_back();
  return t + "..";
}

// Plain word wrap (cards, notes). More than `max` lines: the last ends in "..".
inline std::vector<std::string> wrap(const std::string &s, int width, int max) {
  std::vector<std::string> out;
  std::string line;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && s[i] == ' ') i++;
    size_t j = s.find(' ', i);
    if (j == std::string::npos) j = s.size();
    if (j == i) break;
    std::string w = s.substr(i, j - i);
    if ((int) w.size() > width) w = w.substr(0, width);
    if (!line.empty() && (int) (line.size() + 1 + w.size()) > width) {
      if ((int) out.size() == max - 1) {
        line = trunc(line + " " + w, width - 2);
        if (line.size() < 2 || line.substr(line.size() - 2) != "..") line += "..";
        out.push_back(line);
        return out;
      }
      out.push_back(line);
      line.clear();
    }
    line += (line.empty() ? "" : " ") + w;
    i = j;
  }
  if (!line.empty()) out.push_back(line);
  return out;
}

// The transcript's words with their style: {..} callsign (braces dropped), (..?) unsure (brackets kept).
inline std::vector<std::vector<Word>> wrap_styled(const std::string &s, int width) {
  std::vector<std::vector<Word>> out(1);
  int used = 0;
  bool call = false, unsure = false;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && s[i] == ' ') i++;
    size_t j = s.find(' ', i);
    if (j == std::string::npos) j = s.size();
    if (j == i) break;
    std::string w = s.substr(i, j - i);
    i = j;
    bool end_call = false, end_unsure = false;
    if (!w.empty() && w.front() == '{') call = true, w.erase(0, 1);
    if (!w.empty() && w.back() == '}') end_call = true, w.pop_back();
    if (!w.empty() && w.front() == '(') unsure = true;
    if (w.size() >= 2 && w.substr(w.size() - 2) == "?)") end_unsure = true;
    if (w.empty()) {
      if (end_call) call = false;
      continue;
    }
    if ((int) w.size() > width) w = w.substr(0, width);
    if (used > 0 && used + 1 + (int) w.size() > width) out.emplace_back(), used = 0;
    out.back().push_back({w, call, unsure});
    used += (used > 0 ? 1 : 0) + (int) w.size();
    if (end_call) call = false;
    if (end_unsure) unsure = false;
  }
  if (out.back().empty() && out.size() > 1) out.pop_back();
  return out;
}

inline void colours() {
  C_BG = px::hex(0x0B0E13), C_PANEL = px::hex(0x141A23), C_RULE = px::hex(0x263040);
  C_TXT = px::hex(0xE8ECF1), C_DIM = px::hex(0x8893A2), C_FAINT = px::hex(0x4A5565);
  C_CALL = px::hex(0xF2C14E), C_LIVE = px::hex(0x5FD0C8), C_BTN = px::hex(0x16202C), C_SEL = px::hex(0x24344A);
}

inline void layout_buttons() {
  int need[NBTN], sum = 0;
  for (int i = 0; i < NBTN; i++) {
    int a = tw(BUTTONS[i].label, 2), b = tw(BUTTONS[i].mhz, 2);
    need[i] = (a > b ? a : b) + 6;
    sum += need[i];
  }
  int gap = 3, room = px::W - 8 - gap * (NBTN - 1);
  int extra = (room - sum) / NBTN, x = 4;
  for (int i = 0; i < NBTN; i++) {
    btn_x[i] = x, btn_w[i] = need[i] + extra;
    x += btn_w[i] + gap;
  }
  btn_w[NBTN - 1] = px::W - 4 - btn_x[NBTN - 1];
}

inline const Aircraft *plane(const std::string &key) {
  for (auto &a : planes)
    if (a.key == key) return &a;
  return nullptr;
}

// ---- top bar --------------------------------------------------------------------------------------------
inline void draw_top() {
  px::rect(0, 0, px::W, TOP_H, C_PANEL);
  px::hline(0, TOP_H - 1, px::W, C_RULE);
  txt(10, 9, "KPWM", C_DIM, 2);
  bool live = state == "LIVE";
  uint16_t nc = live && rx ? C_LIVE : C_TXT;
  txt(70, 9, BUTTONS[sel].label, nc, 2);
  int x = 70 + tw(BUTTONS[sel].label, 2) + 12;
  txt(x, 9, BUTTONS[sel].mhz, C_DIM, 2);
  int xr = px::W - 10;
  if (clock_ok) {
    char b[8];
    snprintf(b, sizeof b, "%02d:%02d", clock_h, clock_m);
    txt_r(xr, 9, b, C_TXT, 2);
    xr -= 72;
  }
  if (live) {  // signal: five small bars, lit only while the selected channel is receiving
    for (int i = 0; i < 5; i++) {
      int h = 4 + i * 3;
      px::rect(xr - 34 + i * 7, 23 - h, 5, h, rx && i < sig ? C_LIVE : C_RULE);
    }
  } else {
    txt_r(xr, 9, state == "WAIT" ? "NO RADIO" : state == "BUSY" ? "RADIO BUSY" : "NO RADIO", C_FAINT, 2);
  }
}

// ---- buttons --------------------------------------------------------------------------------------------
inline void draw_buttons() {
  px::rect(0, BTN_Y - 4, px::W, px::H - BTN_Y + 4, C_BG);
  px::hline(0, BTN_Y - 4, px::W, C_RULE);
  for (int i = 0; i < NBTN; i++) {
    int x = btn_x[i], w = btn_w[i];
    bool on = i == sel;
    px::rect(x, BTN_Y, w, BTN_H, on ? C_SEL : C_BTN);
    if (on) px::rect(x, BTN_Y, w, 2, C_DIM);
    txt_c(x + w / 2, BTN_Y + 10, BUTTONS[i].label, on ? C_TXT : C_DIM, 2);
    txt_c(x + w / 2, BTN_Y + 30, BUTTONS[i].mhz, on ? C_DIM : C_FAINT, 2);
    // activity: a line along the foot of the button, bright while receiving, faint if heard lately
    char a = act[i];
    if (a == '2') px::rect(x + 4, BTN_Y + BTN_H - 5, w - 8, 3, C_LIVE);
    else if (a == '1') px::rect(x + 4, BTN_Y + BTN_H - 4, w - 8, 1, C_FAINT);
  }
}

// ---- transcript -----------------------------------------------------------------------------------------
inline int entry_h(const Entry &e) {
  int n = (e.conf > 0 && !e.text.empty()) ? (int) e.lines.size() : 1;
  return HEAD_H + n * LINE_H + GAP;
}

// A call with no clear words; several in a row arrive as one entry with their count as its text.
inline std::string no_words(const Entry &e) {
  int n = e.conf == 0 ? atoi(e.text.c_str()) : 0;
  if (n < 2) return "NO CLEAR WORDS";
  char b[40];
  snprintf(b, sizeof b, "NO CLEAR WORDS, %d CALLS", n);
  return b;
}

inline void draw_entry(const Entry &e, int y) {
  // header: time, frequency, seconds; a low-confidence entry says so quietly
  txt(X0, y, e.time, C_DIM, 2);
  txt(X0 + 74, y, BUTTONS[clampi(e.btn, 0, NBTN - 1)].label, C_DIM, 2);
  char d[12];
  snprintf(d, sizeof d, "%dS", e.secs);
  txt_r(px::W - 10, y, d, C_FAINT, 2);
  if (e.conf == 1) txt_r(px::W - 10 - tw(d, 2) - 14, y, "LOW", C_FAINT, 2);
  int ty = y + HEAD_H;
  if (e.conf == 0 || e.text.empty()) {
    txt(X0, ty, no_words(e), C_FAINT, 2);
    return;
  }
  bool matched = !e.key.empty() && e.key != "-" && plane(e.key);
  for (auto &ln : e.lines) {
    int x = X0;
    for (auto &w : ln) {
      uint16_t c = w.unsure ? C_FAINT : w.call ? C_CALL : (e.conf == 1 ? C_DIM : C_TXT);
      if (w.call && w.unsure) c = px::half(C_CALL);
      txt(x, ty, w.s, c, 2);
      int ww = tw(w.s, 2);
      if (w.call && matched) px::hline(x, ty + 16, ww + (&w != &ln.back() && (&w + 1)->call ? 12 : 0), C_CALL);
      x += ww + 12;
    }
    ty += LINE_H;
  }
}

inline void draw_area() {
  px::rect(0, TOP_H, px::W, AREA_Y1 - TOP_H + 2, C_BG);
  boxes.clear();
  int n = (int) entries.size();
  back = clampi(back, 0, n > 0 ? n - 1 : 0);
  int bottom = AREA_Y1;
  if (state != "LIVE" && !note.empty()) {  // why there is no radio, quietly, under the newest line
    std::string s = note;
    for (auto &ch : s) ch = toupper(ch);
    txt(X0, bottom - 16, trunc(s, COLS), C_FAINT, 2);
    bottom -= 26;
  }
  if (back > 0) {
    char b[32];
    snprintf(b, sizeof b, "%d NEWER BELOW", back);
    txt_c(px::W / 2, bottom - 16, b, C_FAINT, 2);
    bottom -= 26;
  }
  if (n == 0) {
    txt_c(px::W / 2, AREA_Y0 + 150, got_data ? "NO TRANSMISSIONS YET" : "WAITING FOR PC", C_FAINT, 2);
    if (got_data && state == "LIVE") txt_c(px::W / 2, AREA_Y0 + 176, "QUIET", C_FAINT, 2);
    return;
  }
  int y = bottom;
  for (int i = n - 1 - back; i >= 0; i--) {
    const Entry &e = entries[i];
    int h = entry_h(e);
    if (y - h < AREA_Y0) break;  // only whole entries
    y -= h;
    draw_entry(e, y);
    boxes.push_back({y - 4, y + h - GAP + 4, e.id});
    if (i > 0) px::hline(X0, y + h - GAP / 2 - 1, px::W - 2 * X0, C_PANEL);
  }
  if (boxes.empty()) {  // one entry taller than the area: its last lines, whole
    const Entry &e = entries[n - 1 - back];
    int y2 = bottom;
    int lines = (int) e.lines.size();
    for (int k = lines - 1; k >= 0 && y2 - LINE_H >= AREA_Y0 + HEAD_H; k--) y2 -= LINE_H;
    Entry part = e;
    int fit = (bottom - y2) / LINE_H;
    part.lines.assign(e.lines.end() - fit, e.lines.end());
    draw_entry(part, y2 - HEAD_H);
    boxes.push_back({AREA_Y0, bottom, e.id});
  }
}

// ---- card -----------------------------------------------------------------------------------------------
inline const Entry *find(int id) {
  for (auto &e : entries)
    if (e.id == id) return &e;
  return nullptr;
}

inline void draw_card(const Entry &e) {
  px::rect(0, TOP_H, px::W, AREA_Y1 - TOP_H + 2, C_PANEL);
  px::rect(0, TOP_H, 5, AREA_Y1 - TOP_H, C_CALL);
  const Aircraft *a = (!e.key.empty() && e.key != "-") ? plane(e.key) : nullptr;
  int y = TOP_H + 14;
  std::string call = a ? a->call : e.call;
  if (!call.empty()) {
    txt(18, y, call, C_CALL, 5);
    y += 46;
  }
  if (a) {
    std::string t = a->type.empty() ? std::string("TYPE UNKNOWN") : a->type;
    txt(18, y, t, C_TXT, 3);
    if (!a->type_name.empty()) txt(18 + tw(t, 3) + 14, y + 4, trunc(a->type_name, (px::W - 40 - tw(t, 3)) / 12), C_DIM, 2);
    y += 32;
    if (!a->route.empty()) {
      txt(18, y, a->route, C_TXT, 3);
      y += 32;
    }
    char b[64];
    if (!a->where.empty()) snprintf(b, sizeof b, "%s", a->where.c_str());
    else snprintf(b, sizeof b, "%d FT  %s", a->alt, a->climb.c_str());
    txt(18, y, b, C_TXT, 2);
    y += 22;
    if (a->where.empty() || a->dist > 1) {
      snprintf(b, sizeof b, "%d NM %s OF THE FIELD  %d KT", a->dist, a->dir.c_str(), a->speed);
      txt(18, y, b, C_DIM, 2);
      y += 22;
    }
  } else {
    txt(18, y, call.empty() ? "NO CALLSIGN HEARD" : "NOT IN LIVE TRAFFIC", C_FAINT, 2);
    y += 24;
  }
  y += 6;
  px::hline(18, y, px::W - 36, C_RULE);
  y += 12;
  char h[48];
  snprintf(h, sizeof h, "%s  %s %s  %dS", e.time.c_str(), BUTTONS[clampi(e.btn, 0, NBTN - 1)].label,
           BUTTONS[clampi(e.btn, 0, NBTN - 1)].mhz, e.secs);
  txt(18, y, h, C_DIM, 2);
  if (e.conf == 1) txt_r(px::W - 14, y, "LOW CONFIDENCE", C_FAINT, 2);
  y += 26;
  if (e.conf == 0 || e.text.empty()) {
    txt(18, y, no_words(e), C_FAINT, 2);
    return;
  }
  auto lines = wrap_styled(e.text, 37);
  for (auto &ln : lines) {
    if (y + 16 > AREA_Y1) break;
    int x = 18;
    for (auto &w : ln) {
      txt(x, y, w.s, w.unsure ? C_FAINT : w.call ? C_CALL : C_TXT, 2);
      x += tw(w.s, 2) + 12;
    }
    y += LINE_H;
  }
}

// ---- data from the PC -----------------------------------------------------------------------------------
inline void update(const std::string &data) {
  uint32_t now = esphome::millis();
  rx_ms = now;
  got_data = true;
  std::vector<Entry> fresh;
  std::vector<Aircraft> fplanes;
  bool got_list = false;
  size_t pos = 0;
  std::string f[13];
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 13);
    if (f[0] == "st" && n >= 5) {
      state = f[1], rx = f[3] == "1", sig = clampi(atoi(f[4].c_str()), 0, 5);
      note = n >= 6 ? f[5] : "";
      if (n >= 7) model = f[6];
    } else if (f[0] == "act" && n >= 2) {
      for (int i = 0; i < NBTN; i++) act[i] = i < (int) f[1].size() ? f[1][i] : '-';
    } else if (f[0] == "list") {
      got_list = true;
    } else if (f[0] == "e" && n >= 8 && fresh.size() < 40) {
      Entry e;
      e.id = atoi(f[1].c_str()), e.time = f[2], e.btn = clampi(atoi(f[3].c_str()), 0, NBTN - 1);
      e.secs = atoi(f[4].c_str()), e.conf = clampi(atoi(f[5].c_str()), 0, 2), e.key = f[6], e.call = f[7];
      if (e.call == "-") e.call.clear();
      if (n >= 9) e.text = f[8];
      if (e.conf > 0 && !e.text.empty()) e.lines = wrap_styled(e.text, COLS);
      fresh.push_back(std::move(e));
    } else if (f[0] == "ac" && n >= 12 && fplanes.size() < 40) {
      Aircraft a;
      a.key = f[1], a.call = f[2], a.type = f[3], a.type_name = f[4], a.route = f[5];
      a.alt = atoi(f[6].c_str()), a.dist = atoi(f[7].c_str()), a.dir = f[8], a.climb = f[9];
      a.speed = atoi(f[10].c_str()), a.where = f[11];
      fplanes.push_back(a);
    }
  }
  if (got_list) {
    int newest = entries.empty() ? -1 : entries.back().id;
    entries.swap(fresh);
    planes.swap(fplanes);
    if (back > 0 && !entries.empty() && entries.back().id != newest) {  // keep the reader's place
      int added = 0;
      for (auto &e : entries)
        if (e.id > newest) added++;
      back += added;
    }
  }
  dirty = true;
}

inline void set_time(bool valid, int h, int m, long ts = 0) {
  (void) ts;
  if (valid != clock_ok || h != clock_h || m != clock_m) dirty = true;
  clock_ok = valid, clock_h = h, clock_m = m;
}

inline void choose(int i) {
  if (i == sel) return;
  sel = i, view_dirty = true, sel_dirty = true;
  rx = false, sig = 0;
}

// ---- touch ----------------------------------------------------------------------------------------------
inline void handle_touch(uint32_t now) {
  px::Event e = px::poll();
  if (e == px::NONE) return;
  dirty = true;
  int x = px::event_x, y = px::event_y;
  if (e == px::TAP && y >= BTN_Y - 6) {
    for (int i = 0; i < NBTN; i++)
      if (x >= btn_x[i] - 1 && x < btn_x[i] + btn_w[i] + 2) {
        card_id = -1;
        choose(i);
        return;
      }
    return;
  }
  if (card_id >= 0) {
    if (e == px::TAP) card_id = -1;
    return;
  }
  if (e == px::SWIPE_DOWN) back++, back_ms = now;
  else if (e == px::SWIPE_UP) back = back > 3 ? back - 3 : 0, back_ms = now;
  else if (e == px::TAP)
    for (auto &b : boxes)
      if (y >= b.y0 && y < b.y1) {
        card_id = b.id, card_ms = now;
        return;
      }
}

inline void init(int saved = 0) {
  colours();
  layout_buttons();
  sel = clampi(saved, 0, NBTN - 1);
  ready = true;
}

inline const char *view() { return BUTTONS[sel].id; }

inline void frame() {
  if (!ready) return;
  uint32_t now = esphome::millis();
  handle_touch(now);
  if (rx_ms && now - rx_ms > 30000 && state != "OFF") {
    state = "OFF", note = "NO DATA FROM PC", rx = false, dirty = true;
    for (int i = 0; i < NBTN; i++) act[i] = '-';
  }
  if (card_id >= 0 && now - card_ms > 120000) card_id = -1, dirty = true;
  if (back > 0 && now - back_ms > 90000) back = 0, dirty = true;
  if (!dirty) return;
  dirty = false;
  draw_top();
  const Entry *e = card_id >= 0 ? find(card_id) : nullptr;
  if (card_id >= 0 && !e) card_id = -1;
  if (e) draw_card(*e);
  else draw_area();
  draw_buttons();
  px::present();
}

}  // namespace tower
