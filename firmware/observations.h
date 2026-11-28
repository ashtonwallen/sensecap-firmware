// Shared drawing and source-clock helpers for the three observation displays.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace observations {
inline uint32_t epoch = 0, clock_ms = 0;
inline uint32_t now() { return epoch + (esphome::millis() - clock_ms) / 1000; }
inline uint32_t age(uint32_t stamp) { return now() > stamp ? now() - stamp : 0; }
inline std::string age_text(uint32_t seconds) {
  if (seconds < 60) return std::to_string(seconds) + "S";
  if (seconds < 3600) return std::to_string(seconds / 60) + "M";
  return std::to_string(seconds / 3600) + "H";
}
template <class Callback>
inline void rows(const std::string &data, Callback accept) {
  std::string f[12];
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 12);
    if (n == 2 && f[0] == "clock") {
      epoch = strtoul(f[1].c_str(), nullptr, 10);
      clock_ms = esphome::millis();
    } else accept(n, f);
    pos = end + 1;
  }
}
inline void label(int x, int y, std::string s, uint32_t color, int size = 2, int width = 0) {
  int count = (width > 0 ? width : px::W - 10 - x) / (6 * size);
  if ((int)s.size() > count && count >= 3) s = s.substr(0, count - 3) + "...";
  px::text(x, y, s.c_str(), px::hex(color), size);
}
constexpr uint32_t PAPER = 0x0d1920, GRID = 0x263942, INK = 0xf2f3e6, MUTED = 0xa6b9b6, WARN = 0xf0b16d;
}
