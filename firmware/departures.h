// Departures: a split-flap (Solari) board for Portland, Maine. One board mixes every way out of town in time
// order: flights from the Jetport, Downeaster trains, Casco Bay Lines ferries. Each row: time, destination,
// carrier and number, status. When a row changes its flaps flip through the drum to the new text, one row after
// another, each cell at its own slightly different pace; a flap is drawn falling in two halves. No sound.
// Trains carry real delays; ferries are the timetable plus the real moment the boat is seen leaving; flights are
// only what has been seen at the airport (DEPARTED, LANDED, TAXIING) or learned from past sightings (EXPECTED).
// Touch: swipe sideways for DEPARTURES / ARRIVALS / BY MODE / NEXT TO LEAVE (a big countdown). Tap a row for
// its details, tap the details to close them.
// Full 480x480 through pixels.h (no LVGL). Data from companion/sensecap/departures.py through set_departures:
//   clock unix utc_offset | b r | e r
//   r key board(D/A) mode(A/R/F) unix time place carrier status tone(G/A/R/D/W) detail_1 detail_2 detail_3
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "esp_heap_caps.h"

namespace departures {

static_assert(px::W == 480 && px::SCALE == 1, "departures.h must be included before pixels.h");

static const int TOP = 26, ROWS = 13, COLS = 37, ROW_Y = 48, ROW_PITCH = 30, CARD_Y = 296, MAXI = 84, BIG = 5;
static const int COL_N[4] = {6, 11, 10, 10}, COL_X[4] = {10, 87, 224, 349};   // time, place, carrier, status
static const uint32_t PINNED = 2147483647u;
static const char DRUM[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:./-'+,";
static const char DRUM_N[] = "9876543210 :";   // the countdown's own drum: counting down is one flap
static const int ND = sizeof(DRUM) - 1, NDN = sizeof(DRUM_N) - 1;

inline uint16_t C_BG, C_TILE, C_FLAP, C_SPLIT, C_TXT, C_DIM, C_FAINT, C_PANEL, C_RULE, C_OK, C_AMBER, C_RED, C_DONE, C_MODE[3];

struct Item {
  char key[18], time[8], place[12], carrier[11], status[11], d[3][40];
  uint8_t used, board, mode, tone;
  uint32_t at;
};
struct Cell { uint8_t cur, tgt, phase, wait, pace; };

inline Item *items = nullptr, *items_in = nullptr;
inline Cell *cells = nullptr;       // [ROWS][COLS]
inline Cell big[BIG];
inline int n_items = 0, n_items_in = 0;
inline int16_t row_item[ROWS];      // which item a row shows: -1 none, -2..-4 a mode heading
inline uint8_t row_tone[ROWS], row_mode[ROWS];
inline bool ready = false, want_start = false, in_set = false;
inline int view = 0;
inline char sel_key[18] = "";
inline uint32_t epoch = 0, clock_ms = 0, rx_ms = 0;
inline int tz = 0;
static const char *const VIEW_NAME[4] = {"DEPARTURES", "ARRIVALS", "BY MODE", "NEXT TO LEAVE"};
static const char *const MODE_NAME[3] = {"FLIGHTS", "TRAINS", "FERRIES"};

// ---- helpers ----------------------------------------------------------------------------------------
inline uint32_t now_s() { return epoch ? epoch + (esphome::millis() - clock_ms) / 1000 : 0; }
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
inline void put_str(char *dst, size_t cap, const std::string &s) {
  size_t n = std::min(cap - 1, s.size());
  memcpy(dst, s.data(), n);
  dst[n] = 0;
}
inline uint8_t drum_at(const char *drum, char ch) {
  if (ch >= 'a' && ch <= 'z') ch -= 32;
  const char *p = strchr(drum, ch);
  return p && ch ? (uint8_t) (p - drum) : (uint8_t) (strchr(drum, ' ') - drum);
}
inline uint16_t tone_col(uint8_t tone) {
  return tone == 'G' ? C_OK : tone == 'A' ? C_AMBER : tone == 'R' ? C_RED : tone == 'D' ? C_DONE : C_TXT;
}

// ---- flaps ---------------------------------------------------------------------------------------------
// Half of a character, drawn into dest_h rows starting at y: half 0 is the upper leaf, 1 the lower. A leaf seen
// part-way through its fall is the same half squeezed into fewer rows.
inline void leaf(int x, int y, int dest_h, int s, int half, char ch, uint16_t paper, uint16_t ink) {
  int tw = 5 * s + 1, pad = std::max(3, s * 5 / 2), hh = (7 * s + 2 * pad) / 2;
  if (dest_h <= 0) return;
  px::rect(x, y, tw, dest_h, paper);
  const uint8_t *g = px::glyph(ch);
  for (int dy = 0; dy < dest_h; dy++) {
    int src = half * hh + dy * hh / dest_h - pad;        // row of the glyph, in pixels
    if (src < 0 || src >= 7 * s) continue;
    uint8_t bits = g[src / s];
    for (int c = 0; c < 5; c++)
      if (bits & (16 >> c)) px::rect(x + (tw - 5 * s + 1) / 2 + c * s, y + dy, s, 1, ink);
  }
}

// One cell: a settled character, or a flap part-way from `a` to `b` (f from 0 to 1).
inline void tile(int x, int y, int s, char a, char b, float f, uint16_t ink) {
  int tw = 5 * s + 1, pad = std::max(3, s * 5 / 2), hh = (7 * s + 2 * pad) / 2;
  if (f <= 0) {
    leaf(x, y, hh, s, 0, a, C_TILE, ink), leaf(x, y + hh, hh, s, 1, a, C_TILE, ink);
  } else if (f < 0.5f) {       // the old upper leaf falls towards us, uncovering the new one behind it
    int h = (int) (hh * (1 - 2 * f));
    leaf(x, y, hh, s, 0, b, C_TILE, ink);
    leaf(x, y + hh - h, h, s, 0, a, C_FLAP, ink);
    leaf(x, y + hh, hh, s, 1, a, C_TILE, ink);
  } else {                     // and carries on down over the old lower leaf, showing its other face
    int h = (int) (hh * (2 * f - 1));
    leaf(x, y, hh, s, 0, b, C_TILE, ink);
    leaf(x, y + hh, hh, s, 1, a, C_TILE, ink);
    leaf(x, y + hh, h, s, 1, b, C_FLAP, ink);
  }
  px::hline(x, y + hh, tw, C_SPLIT);
  if (s > 3) px::hline(x, y + hh - 1, tw, C_SPLIT), px::rect(x - 3, y + hh - s, 3, 2 * s, C_SPLIT), px::rect(x + tw, y + hh - s, 3, 2 * s, C_SPLIT);
}

inline void step(Cell &c, int nd) {
  if (c.cur == c.tgt && !c.phase) return;
  if (c.wait) {
    c.wait--;
    return;
  }
  if (++c.phase >= c.pace) c.phase = 0, c.cur = (c.cur + 1) % nd;
}
inline void aim(Cell &c, uint8_t tgt, int wait) {
  if (c.tgt == tgt) return;
  if (c.cur == c.tgt && !c.phase) c.wait = wait + px::irange(0, 3), c.pace = px::irange(0, 3) ? 3 : 4;   // at rest: start after its turn
  c.tgt = tgt;
}
inline void draw_cell(const Cell &c, const char *drum, int nd, int x, int y, int s, uint16_t ink) {
  tile(x, y, s, drum[c.cur], drum[(c.cur + 1) % nd], c.phase ? (float) c.phase / c.pace : 0, ink);
}

// ---- data from the PC -------------------------------------------------------------------------------------
inline void update(const std::string &data) {
  if (!ready) return;
  std::string f[14];
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 14);
    pos = end + 1;
    if (f[0] == "clock" && n >= 3) {
      epoch = strtoul(f[1].c_str(), nullptr, 10), tz = atoi(f[2].c_str()), clock_ms = esphome::millis();
    } else if (f[0] == "b" && n >= 2) {
      in_set = true, n_items_in = 0;
    } else if (f[0] == "e" && n >= 2 && in_set) {
      std::swap(items, items_in), n_items = n_items_in, in_set = false, rx_ms = esphome::millis();
    } else if (f[0] == "r" && in_set && n >= 10 && n_items_in < MAXI) {
      Item &q = items_in[n_items_in++];
      memset(&q, 0, sizeof q);
      q.used = 1, q.board = f[2].empty() ? 'D' : f[2][0], q.mode = f[3] == "R" ? 1 : f[3] == "F" ? 2 : 0;
      q.at = strtoul(f[4].c_str(), nullptr, 10), q.tone = f[9].empty() ? 'W' : f[9][0];
      put_str(q.key, sizeof q.key, f[1]), put_str(q.time, sizeof q.time, f[5]), put_str(q.place, sizeof q.place, f[6]);
      put_str(q.carrier, sizeof q.carrier, f[7]), put_str(q.status, sizeof q.status, f[8]);
      for (int k = 0; k < 3 && 10 + k < n; k++) put_str(q.d[k], 40, f[10 + k]);
    }
  }
}

// ---- which item goes on which row ------------------------------------------------------------------------------
// Items arrive sorted by time within each board. A pinned item (the LEARNING FLIGHTS line) keeps the last row.
inline void lay_out() {
  int want[ROWS];
  for (int r = 0; r < ROWS; r++) want[r] = -1;
  if (view == 2) {   // a heading and a few rows for each mode
    static const int room[3] = {4, 3, 3};
    int r = 0;
    for (int m = 0; m < 3; m++) {
      want[r++] = -2 - m;
      int put = 0;
      for (int i = 0; i < n_items && put < room[m]; i++)
        if (items[i].board == 'D' && items[i].mode == m) want[r + put++] = i;
      r += room[m];
    }
  } else if (view < 2) {
    char board = view ? 'A' : 'D';
    int r = 0, pin = -1;
    for (int i = 0; i < n_items; i++) {
      if (items[i].board != board) continue;
      if (items[i].at == PINNED) pin = i;
      else if (r < ROWS) want[r++] = i;
    }
    if (pin >= 0) want[std::min(r, ROWS - 1)] = pin;
  }
  int turn = 0;
  for (int r = 0; r < ROWS; r++) {
    char line[COLS + 1];
    memset(line, ' ', COLS), line[COLS] = 0;
    uint8_t tone = 'W', mode = 3;
    if (want[r] >= 0) {
      const Item &q = items[want[r]];
      int tl = (int) strlen(q.time);
      memcpy(line + std::max(0, 6 - tl), q.time, std::min(6, tl));
      memcpy(line + 6, q.place, std::min<size_t>(11, strlen(q.place)));
      memcpy(line + 17, q.carrier, std::min<size_t>(10, strlen(q.carrier)));
      memcpy(line + 27, q.status, std::min<size_t>(10, strlen(q.status)));
      tone = q.tone, mode = q.mode;
    } else if (want[r] <= -2) {
      const char *name = MODE_NAME[-2 - want[r]];
      memcpy(line + 6, name, strlen(name));
      tone = 'H', mode = -2 - want[r];
    }
    bool changed = false;
    Cell *row = cells + r * COLS;
    for (int c = 0; c < COLS; c++) {
      uint8_t t = drum_at(DRUM, line[c]);
      changed |= row[c].tgt != t;
      aim(row[c], t, turn * 5 + c / 6);
    }
    turn += changed;
    row_item[r] = want[r], row_tone[r] = tone, row_mode[r] = mode;
  }
}

// ---- drawing ----------------------------------------------------------------------------------------------------
inline void draw_top(uint32_t now) {
  px::rect(0, 0, 480, TOP, C_PANEL);
  px::hline(0, TOP - 1, 480, C_RULE);
  int x = 8 + txt(8, 6, VIEW_NAME[view], C_TXT, 2) + 14, xr = 474;
  char b[16];
  if (epoch) {
    uint32_t local = now_s() + tz;
    int h = (local / 3600) % 24, m = (local / 60) % 60;
    snprintf(b, sizeof b, "%d:%02d", h % 12 == 0 ? 12 : h % 12, m);
    txt_r(xr, 6, b, C_DIM, 2), xr -= px::text_width(b, 2) + 14;
  }
  const char *s = !rx_ms ? "WAITING FOR PC" : now - rx_ms > 180000 ? "NO DATA" : "PORTLAND, MAINE";
  if (x + px::text_width(s, 2) <= xr) px::text(x, 6, s, rx_ms && now - rx_ms > 180000 ? C_RED : C_FAINT, 2);
}

inline void draw_board() {
  px::text(COL_X[0] + 24, TOP + 8, "TIME", C_FAINT, 1);
  px::text(COL_X[1], TOP + 8, view == 1 ? "FROM" : "TO", C_FAINT, 1);
  px::text(COL_X[2], TOP + 8, "CARRIER", C_FAINT, 1), px::text(COL_X[3], TOP + 8, "STATUS", C_FAINT, 1);
  bool chosen = sel_key[0] != 0;
  for (int r = 0; r < ROWS; r++) {
    int y = ROW_Y + r * ROW_PITCH;
    Cell *row = cells + r * COLS;
    bool head = row_tone[r] == 'H', done = row_tone[r] == 'D';
    bool sel = chosen && row_item[r] >= 0 && !strcmp(items[row_item[r]].key, sel_key);
    if (row_mode[r] < 3) px::rect(1, y + 2, head ? 6 : 4, 20, C_MODE[row_mode[r]]);
    if (sel) px::rect(6, y - 2, 468, 1, C_DIM), px::rect(6, y + 25, 468, 1, C_DIM);
    for (int k = 0, c = 0; k < 4; k++)
      for (int j = 0; j < COL_N[k]; j++, c++) {
        uint16_t ink = head ? C_MODE[row_mode[r]] : done ? C_DONE : k == 3 ? tone_col(row_tone[r]) : C_TXT;
        draw_cell(row[c], DRUM, ND, COL_X[k] + j * 12, y, 2, ink);
      }
  }
  int y = ROW_Y + ROWS * ROW_PITCH + 10, x = 10;   // what the coloured tabs mean
  static const char *const mode[3] = {"AIR", "RAIL", "FERRY"};
  for (int m = 0; m < 3; m++) {
    px::rect(x, y, 4, 9, C_MODE[m]);
    x += 9 + txt(x + 9, y + 1, mode[m], C_FAINT, 1) + 16;
  }
  txt_r(470, y + 1, view == 1 ? "FLIGHTS AS HEARD AT THE AIRPORT" : "FLIGHTS AS HEARD, EXPECTED FROM PAST DAYS", C_FAINT, 1);
}

inline int next_out(int after = -1) {
  uint32_t t = now_s();
  for (int i = after + 1; i < n_items; i++)
    if (items[i].board == 'D' && items[i].at != PINNED && items[i].at + 20 > t && items[i].tone != 'D' && items[i].tone != 'R') return i;
  return -1;
}

inline void draw_now() {
  int i = next_out();
  char want[BIG + 1] = "     ";
  const char *cap = "";
  if (i >= 0) {
    uint32_t t = now_s(), left = items[i].at > t ? items[i].at - t : 0;
    if (left >= 360000) left = 359999;
    if (left >= 3600) snprintf(want, sizeof want, "%2d:%02d", (int) (left / 3600), (int) (left / 60 % 60)), cap = "HOURS     MINUTES";
    else snprintf(want, sizeof want, "%02d:%02d", (int) (left / 60), (int) (left % 60)), cap = "MINUTES   SECONDS";
  }
  const int S = 8, TW = 5 * S + 1, GAP = 9, X0 = (480 - (BIG * TW + (BIG - 1) * GAP)) / 2, Y0 = TOP + 22;
  for (int k = 0; k < BIG; k++) {
    aim(big[k], drum_at(DRUM_N, want[k]), 0);
    draw_cell(big[k], DRUM_N, NDN, X0 + k * (TW + GAP), Y0, S, C_TXT);
  }
  px::text_center(240, Y0 + 104, cap, C_FAINT, 1);
  int y = Y0 + 126;
  if (i < 0) {
    px::text_center(240, y + 6, rx_ms ? "NOTHING DUE TO LEAVE" : "WAITING FOR PC", C_DIM, 2);
    return;
  }
  const Item &q = items[i];
  px::rect(10, y, 6, 28, C_MODE[q.mode]);
  txt(26, y, q.place, C_TXT, 4, 300);
  txt_r(470, y + 7, q.time, C_DIM, 2);
  y += 38;
  int w = txt(26, y, q.carrier, C_DIM, 2, 200);
  txt(26 + w + 18, y, q.status, tone_col(q.tone), 2, 200);
  y += 24;
  txt(26, y, q.d[0], C_FAINT, 2, 444);
  y += 36;
  px::hline(10, y - 10, 460, C_RULE);
  px::text(10, y - 4, "THEN", C_FAINT, 1);
  y += 12;
  for (int k = 0, j = i; k < 5; k++, y += 27) {   // what leaves after it
    j = next_out(j);
    if (j < 0) break;
    const Item &n = items[j];
    px::rect(10, y + 1, 4, 13, C_MODE[n.mode]);
    txt_r(98, y, n.time, C_TXT, 2);
    txt(110, y, n.place, C_TXT, 2, 136);
    txt(250, y, n.carrier, C_DIM, 2, 122);
    txt_r(470, y + 4, n.status, tone_col(n.tone), 1);
  }
}

inline void draw_card() {
  int i = -1;
  for (int k = 0; k < n_items; k++)
    if (!strcmp(items[k].key, sel_key)) i = k;
  if (i < 0) {
    sel_key[0] = 0;
    return;
  }
  const Item &q = items[i];
  px::rect(0, CARD_Y, 480, 480 - CARD_Y, C_PANEL);
  px::hline(0, CARD_Y, 480, C_RULE);
  px::rect(0, CARD_Y + 1, 480, 3, C_MODE[q.mode]);
  int rw = px::text_width(q.status, 2) + 14;
  txt(10, CARD_Y + 14, q.place, C_TXT, 3, 470 - 10 - rw);
  txt_r(470, CARD_Y + 20, q.status, tone_col(q.tone), 2);
  int y = CARD_Y + 48;
  char b[48];
  snprintf(b, sizeof b, "%s  %s  %s", q.board == 'A' ? "ARRIVES" : "LEAVES", q.time, q.carrier);
  if (q.time[0]) txt(10, y, b, C_DIM, 2, 460), y += 28;
  for (int k = 0; k < 3; k++, y += 26)
    if (q.d[k][0]) txt(10, y, q.d[k], k == 2 ? C_FAINT : C_TXT, 2, 460);
}

// ---- touch ----------------------------------------------------------------------------------------------------
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    view = (view + (e == px::SWIPE_LEFT ? 1 : 3)) % 4, sel_key[0] = 0;
    return;
  }
  if (e != px::TAP) return;
  int y = px::event_y;
  if (sel_key[0] && y >= CARD_Y) {
    sel_key[0] = 0;
    return;
  }
  sel_key[0] = 0;
  int i = -1;
  if (view == 3) i = next_out();
  else {
    int r = (y - ROW_Y + 3) / ROW_PITCH;
    if (y >= ROW_Y - 3 && r < ROWS) i = row_item[r];
  }
  if (i >= 0) memcpy(sel_key, items[i].key, sizeof sel_key);
}

// ---- entry points -----------------------------------------------------------------------------------------------
// Nothing big is allocated at boot: the first frames take the PSRAM blocks, and a failed attempt is tried again.
inline void init() { want_start = true; }
template <typename T> inline bool take(T *&p, size_t n) {
  if (!p) {
    p = (T *) heap_caps_malloc(n * sizeof(T), MALLOC_CAP_SPIRAM);
    if (p) memset(p, 0, n * sizeof(T));
  }
  return p != nullptr;
}
inline bool start() {
  bool ok = take(items, MAXI);
  ok = take(items_in, MAXI) && ok, ok = take(cells, ROWS * COLS) && ok;
  if (!ok) return false;
  for (int i = 0; i < ROWS * COLS; i++) cells[i].pace = 3;
  for (int k = 0; k < BIG; k++) big[k].cur = big[k].tgt = drum_at(DRUM_N, ' '), big[k].pace = 3, big[k].phase = big[k].wait = 0;
  for (int r = 0; r < ROWS; r++) row_item[r] = -1, row_tone[r] = 'W', row_mode[r] = 3;
  C_BG = px::hex(0x07080A), C_TILE = px::hex(0x191C21), C_FLAP = px::hex(0x262A31), C_SPLIT = px::hex(0x050607);
  C_TXT = px::hex(0xF3F0E6), C_DIM = px::hex(0xA9ADB3), C_FAINT = px::hex(0x666D77), C_PANEL = px::hex(0x101317);
  C_RULE = px::hex(0x2A2F37), C_OK = px::hex(0x7FE0A2), C_AMBER = px::hex(0xFFC04D), C_RED = px::hex(0xFF6A5E);
  C_DONE = px::hex(0x7C848F), C_MODE[0] = px::hex(0x58B8FF), C_MODE[1] = px::hex(0xFFB547), C_MODE[2] = px::hex(0x4FD6C0);
  return true;
}

inline void frame() {
  if (!ready) {
    if (!want_start || !px::buf || esphome::millis() < 1500) return;
    ready = start();
    if (!ready) {
      px::fill(0x0000);
      px::text_center(240, 100, "DEPARTURES", px::hex(0x9AAABB), 2);
      px::present();
      return;
    }
  }
  uint32_t now = esphome::millis();
  handle_touch();
  if (rx_ms && now - rx_ms > 1200000) n_items = 0, sel_key[0] = 0;   // the PC has been gone twenty minutes
  lay_out();
  for (int i = 0; i < ROWS * COLS; i++) step(cells[i], ND);
  for (int k = 0; k < BIG; k++) step(big[k], NDN);
  px::fill(C_BG);
  if (view == 3) draw_now();
  else draw_board();
  draw_top(now);
  if (sel_key[0]) draw_card();
  px::present();
}

}  // namespace departures
