#pragma once
#include "observations.h"
#include <cstdio>

namespace seismograph {
using namespace observations;
constexpr int ROWS = 6, BINS = 150;
using Envelope = uint8_t[BINS][2];
inline Envelope *trace = nullptr;
inline uint32_t start = 0, last = 0, painted = 0;
inline int scale = 0, zoom = -1;
inline bool dirty = true;
inline int hexval(char c) { return c >= 'a' && c <= 'f' ? c - 'a' + 10 : (c >= '0' && c <= '9' ? c - '0' : 0); }
inline void update(const std::string &data) {
  if (!trace) trace = (Envelope *) heap_caps_calloc(ROWS, sizeof(Envelope), MALLOC_CAP_SPIRAM);
  if (!trace) return;
  rows(data, [&](int n, std::string *f) {
    if (n == 1 && f[0] == "empty") { last = 0; memset(trace, 0, ROWS * sizeof(Envelope)); }
    if (n == 4 && f[0] == "wave") {
      start = strtoul(f[1].c_str(), nullptr, 10);
      last = strtoul(f[2].c_str(), nullptr, 10);
      scale = atoi(f[3].c_str());
    }
    if (n != 3 || f[0] != "row" || f[2].size() != BINS * 4) return;
    int i = atoi(f[1].c_str());
    if (i < 0 || i >= ROWS) return;
    for (int j = 0; j < BINS * 2; j++) {
      trace[i][j / 2][j % 2] = hexval(f[2][2 * j]) * 16 + hexval(f[2][2 * j + 1]);
    }
  });
  dirty = true;
}
inline std::string hhmm(uint32_t t) {
  char buffer[8];
  snprintf(buffer, sizeof(buffer), "%02u:%02u", (unsigned)(t / 3600 % 24), (unsigned)(t / 60 % 60));
  return buffer;
}
inline void line_record(int row, int left, int top, int w, int h) {
  int mid = top + h / 2;
  uint16_t grid = px::hex(GRID), color = px::hex(row % 2 ? 0x83d2c7 : 0xc1ded2);
  px::hline(left, mid, w, grid);
  for (int tick = 0; tick <= 10; tick++) px::vline(left + (w - 1) * tick / 10, top, h, grid);
  if (!trace || !last) return;
  int previous = -1, last_x = 0;
  for (int j = 0; j < BINS; j++) {
    int lo = trace[row][j][0], hi = trace[row][j][1];
    if (!lo || !hi) { previous = -1; continue; }
    int x = left + (w - 1) * j / (BINS - 1);
    int y1 = mid - (hi - 128) * (h / 2 - 2) / 127;
    int y2 = mid - (lo - 128) * (h / 2 - 2) / 127;
    if (previous >= 0) px::line(last_x, previous, x, (y1 + y2) / 2, color);
    px::vline(x, y1, std::max(1, y2 - y1 + 1), color);
    previous = (y1 + y2) / 2;
    last_x = x;
  }
}
inline void frame() {
  if (!px::buf) return;
  auto event = px::poll();
  if (event == px::TAP) {
    if (zoom >= 0) zoom = -1;
    else if (px::event_y >= 77 && px::event_y < 407 && last) zoom = (px::event_y - 77) / 55;
  } else if (zoom >= 0 && (event == px::SWIPE_LEFT || event == px::SWIPE_RIGHT)) {
    zoom = (zoom + (event == px::SWIPE_LEFT ? 1 : ROWS - 1)) % ROWS;
  }
  uint32_t ms = esphome::millis();
  if (!dirty && event == px::NONE && ms - painted < 1000) return;
  painted = ms;
  dirty = false;
  px::fill(px::hex(PAPER));
  label(12, 13, "SEISMOGRAPH", INK, 3);
  label(12, 48, "HARVARD MA   IU.HRV.00.LHZ", MUTED);
  if (zoom < 0) {
    for (int i = 0; i < ROWS; i++) {
      int top = 77 + i * 55;
      label(8, top + 18, last ? hhmm(start + i * 600) : "--:--", MUTED, 1);
      line_record(i, 47, top, 422, 49);
    }
    label(14, 414, "UTC   10 MIN / ROW", MUTED);
  } else {
    label(13, 90, hhmm(start + zoom * 600) + " - " + hhmm(start + (zoom + 1) * 600) + " UTC", INK);
    line_record(zoom, 15, 130, 450, 234);
    label(14, 389, "+/-" + std::to_string(scale) + " COUNTS", MUTED);
  }
  if (last) {
    label(14, 451, "LAST SAMPLE " + hhmm(last) + " UTC", INK);
    label(300, 451, age_text(age(last)) + " AGO", age(last) > 600 ? WARN : MUTED, 2);
  } else label(14, 451, "WAITING FOR STATION", WARN);
  px::present();
}
}
