// Common layout for the 240-square data panels. Text is clipped to its own column.
#pragma once
#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>

namespace feed_view {
inline const uint16_t bg = px::hex(0x0c171f), panel = px::hex(0x172b37), rule = px::hex(0x29404b);
inline const uint16_t ink = px::hex(0xedf4ee), muted = px::hex(0xa7bcbc), mint = px::hex(0x65d5bb);
inline const uint16_t orange = px::hex(0xf6aa70), blue = px::hex(0x86bbef), violet = px::hex(0xba9ecc);

inline void label(int x, int y, int width, std::string value, uint16_t color, int scale = 1) {
  size_t limit = static_cast<size_t>(std::max(0, (width + scale) / (6 * scale)));
  if (value.size() > limit) value = limit > 3 ? value.substr(0, limit - 3) + "..." : std::string(limit, '.');
  px::text(x, y, value.c_str(), color, scale);
}

template <typename Fn> inline void lines(const std::string &data, Fn parse) {
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    std::string fields[10];
    int count = px::split(data.substr(pos, end == std::string::npos ? end : end - pos), fields, 10);
    parse(fields, count);
    if (end == std::string::npos) break;
    pos = end + 1;
  }
}

inline int num(const std::string &s) { return std::atoi(s.c_str()); }
inline std::string compact(int n) {
  if (n < 1000) return std::to_string(n);
  char buf[20];
  if (n < 1000000) std::snprintf(buf, sizeof(buf), "%.1fK", n / 1000.);
  else std::snprintf(buf, sizeof(buf), "%.1fM", n / 1000000.);
  return buf;
}

inline std::string age(int64_t now, int64_t sample) {
  if (now <= 0 || sample <= 0) return "";
  int64_t minutes = std::max<int64_t>(0, now - sample) / 60;
  if (minutes < 1) return "JUST NOW";
  if (minutes < 60) return std::to_string(minutes) + " MIN AGO";
  if (minutes < 1440) return std::to_string(minutes / 60) + " HR AGO";
  return std::to_string(minutes / 1440) + " DAYS AGO";
}
inline void header(const char *title, const std::string &subtitle, uint16_t accent) {
  px::fill(bg);
  int scale = px::text_width(title, 2) <= 226 ? 2 : 1;
  label(7, scale == 2 ? 6 : 10, 226, title, ink, scale);
  label(7, 28, 226, subtitle, muted);
  px::hline(7, 40, 226, rule);
  px::hline(7, 40, 26, accent);
}
inline void waiting() { label(9, 104, 222, "WAITING FOR COMPANION", muted); }
}  // namespace feed_view
