// Shared by the Air Quality and Fishing Fleet firmwares: base maps drawn on the PC and held in PSRAM.
//
// The PC (companion/sensecap/flowmap.py, raster() and labels()) rasterises each view once and sends it
// run-length coded, one class per pixel: 0 water, 1 land, 2 coast, 3 lake shore, 4 state line, 5 country line,
// 6 county line. Map data: Natural Earth (public domain). It also sends the town labels, already placed.
// compose() paints a view into an RGB565 buffer with a firmware's own colours.
// Define PCMAP_H (map rows) and PCMAP_NV (views held at once) before including.
#pragma once

#include "pixels.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifndef PCMAP_H
#define PCMAP_H 420
#endif
#ifndef PCMAP_NV
#define PCMAP_NV 8
#endif

namespace pcmap {

static const int W = 480, MAP_H = PCMAP_H, NV = PCMAP_NV;

struct Place {
  int16_t x, y;
  uint8_t side, home;
  char name[20];
};

inline uint8_t *cls[NV] = {};
inline bool ok[NV] = {};
inline std::vector<Place> places[NV];

inline bool init() {
  for (int v = 0; v < NV; v++) {
    cls[v] = (uint8_t *) heap_caps_malloc(W * MAP_H, MALLOC_CAP_SPIRAM);
    if (!cls[v]) return false;
    memset(cls[v], 0, W * MAP_H);
  }
  return true;
}

// "base <view> <row> <rle>": classes from <row> on; the view is complete once the last row is filled.
inline void take_base(int v, int row, const std::string &r) {
  if (v < 0 || v >= NV || row < 0 || row >= MAP_H || !cls[v]) return;
  const int total = W * MAP_H;
  int i = row * W, cnt = 0;
  for (char ch : r) {
    if (ch >= '0' && ch <= '9') {
      cnt = cnt * 10 + (ch - '0');
      continue;
    }
    int k = cnt ? cnt : 1;
    uint8_t val = ch == '.' ? 0 : (uint8_t) std::max(0, std::min(6, ch - 64));
    if (i + k > total) k = total - i;
    memset(cls[v] + i, val, k);
    i += k;
    cnt = 0;
    if (i >= total) break;
  }
  if (i >= total) ok[v] = true;
}

// "places <view> x,y,side,home,name;..."
inline void take_places(int v, const std::string &s) {
  if (v < 0 || v >= NV) return;
  places[v].clear();
  size_t a = 0;
  while (a < s.size() && places[v].size() < 40) {
    size_t b = s.find(';', a);
    if (b == std::string::npos) b = s.size();
    std::string item = s.substr(a, b - a);
    a = b + 1;
    int x, y, side, home, used = 0;
    if (sscanf(item.c_str(), "%d,%d,%d,%d,%n", &x, &y, &side, &home, &used) < 4 || !used) continue;
    Place p;
    p.x = x, p.y = y, p.side = side, p.home = home;
    snprintf(p.name, sizeof p.name, "%s", item.c_str() + used);
    places[v].push_back(p);
  }
}

// Paints view v into dst (W x MAP_H) with one colour per class; a view not yet received is plain water.
inline void compose(int v, uint16_t *dst, const uint16_t pal[7]) {
  if (v < 0 || v >= NV || !ok[v]) {
    for (int i = 0; i < W * MAP_H; i++) dst[i] = pal[0];
    return;
  }
  const uint8_t *c = cls[v];
  for (int i = 0; i < W * MAP_H; i++) dst[i] = pal[c[i] < 7 ? c[i] : 0];
}

// Town dots and names into px::buf (which must be the map buffer or a full screen with the map at the top).
inline void draw_places(int v, uint16_t dot, uint16_t home_c, uint16_t label, uint16_t shadow) {
  if (v < 0 || v >= NV) return;
  for (auto &p : places[v]) {
    uint16_t c = p.home ? home_c : label;
    px::rect(p.x - 1, p.y - 1, 3, 3, p.home ? home_c : dot);
    int w = px::text_width(p.name, 2);
    int x = p.side ? p.x - 7 - w : p.x + 7;
    px::text(x + 1, p.y - 6, p.name, shadow, 2);
    px::text(x, p.y - 7, p.name, c, 2);
  }
}

inline bool is_land(int v, int x, int y) {
  if (v < 0 || v >= NV || !ok[v] || x < 0 || y < 0 || x >= W || y >= MAP_H) return false;
  uint8_t c = cls[v][y * W + x];
  return c != 0;
}

}  // namespace pcmap
