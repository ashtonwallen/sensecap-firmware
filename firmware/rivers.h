#pragma once
#include "observations.h"
#include "river_paths.h"
#include <cstdio>
#include <limits>

namespace rivers {
using namespace observations;
struct Station { const char *name, *place; int x, y, lx, ly; };
constexpr Station SITES[] = {
  {"ST. JOHN", "FORT KENT", 302,68,355,69},
  {"ST. CROIX", "VANCEBORO", 365,183,393,162},
  {"PENOBSCOT", "WEST ENFIELD", 298,205,372,218},
  {"KENNEBEC", "NORTH SIDNEY", 241,257,348,267},
  {"ANDROSCOGGIN", "AUBURN", 212,283,38,268},
  {"PRESUMPSCOT", "WEST FALMOUTH", 207,307,305,333},
  {"SACO", "CORNISH", 181,301,95,314}
};
constexpr int NSITE = sizeof(SITES) / sizeof(SITES[0]), HOURS = 48;
struct Reading { float flow = 0, height = 0, history[HOURS]{}; uint32_t flow_at = 0, height_at = 0; };
inline Reading *g = nullptr;
inline int selected = 5;
inline bool detail = false;
inline uint32_t fetched = 0, painted = 0;
constexpr uint32_t WATER = 0x63b7c8, HIGHLIGHT = 0xaeead6, COAST = 0x455852;

inline void update(const std::string &data) {
  if (!g) g = (Reading *)heap_caps_calloc(NSITE, sizeof(Reading), MALLOC_CAP_SPIRAM);
  if (!g) return;
  rows(data, [&](int n, std::string *f) {
    if (n == 2 && f[0] == "feed") fetched = strtoul(f[1].c_str(), nullptr, 10);
    if (n != 7 || f[0] != "g") return;
    int i = atoi(f[1].c_str());
    if (i < 0 || i >= NSITE) return;
    auto &v = g[i];
    v.flow_at = strtoul(f[2].c_str(), nullptr, 10);
    v.flow = strtof(f[3].c_str(), nullptr);
    v.height_at = strtoul(f[4].c_str(), nullptr, 10);
    v.height = strtof(f[5].c_str(), nullptr);
    size_t pos = 0;
    for (int j = 0; j < HOURS; j++) {
      size_t end = f[6].find(',', pos);
      auto cell = f[6].substr(pos, end == std::string::npos ? end : end - pos);
      v.history[j] = cell.empty() || cell == "-" ? NAN : strtof(cell.c_str(), nullptr);
      pos = end == std::string::npos ? f[6].size() : end + 1;
    }
  });
}
inline std::string value(float v, int digits) {
  char s[30];
  snprintf(s, sizeof(s), "%.*f", digits, v);
  return s;
}
inline void chart(int x, int y, int w, int h) {
  if (!g) return;
  const auto &v = g[selected];
  float low = std::numeric_limits<float>::infinity(), high = -low;
  if (v.flow_at) for (float p : v.history) if (std::isfinite(p)) { low = std::min(low, p); high = std::max(high, p); }
  px::hline(x, y + h - 1, w, px::hex(GRID));
  for (int tick = 0; tick <= 4; tick++) px::vline(x + (w - 1) * tick / 4, y, h, px::hex(GRID));
  if (!std::isfinite(low)) return;
  int previous = -1;
  for (int j = 0; j < HOURS; j++) {
    float p = v.history[j];
    if (!std::isfinite(p)) { previous = -1; continue; }
    int xx = x + (w - 1) * j / (HOURS - 1);
    int yy = y + h - 2 - lroundf((high > low ? (p - low) / (high - low) : .5f) * (h - 3));
    if (previous >= 0) px::line(x + (w - 1) * (j - 1) / (HOURS - 1), previous, xx, yy, px::hex(HIGHLIGHT));
    px::put(xx, yy, px::hex(HIGHLIGHT));
    previous = yy;
  }
  if (detail) {
    label(x, y - 18, value(high, 0) + " CFS", MUTED, 1);
    label(x, y + h + 6, value(low, 0) + " CFS", MUTED, 1);
  }
}
inline void map(uint32_t ms) {
  for (const auto &path : PATHS) {
    bool border = path.site >= NSITE;
    bool current = !border && g && g[path.site].flow_at && age(g[path.site].flow_at) < 7200;
    float flow = current ? std::fabs(g[path.site].flow) : 0;
    int width = current ? std::clamp((int)log10f(flow + 1), 1, 5) : 1;
    uint16_t color = px::hex(border ? COAST : !current ? GRID : path.site == selected ? HIGHLIGHT : WATER);
    float travelled = 0;
    float offset = fmodf(ms * .001f * (4 + width * 1.5f), 19.f);
    for (int j = path.first + 1; j < path.first + path.count; j++) {
      auto &a = POINTS[j - 1]; auto &b = POINTS[j];
      int dx = b[0] - a[0], dy = b[1] - a[1];
      bool horizontal = std::abs(dx) > std::abs(dy);
      for (int d = 0; d < width; d++) {
        int ox = horizontal ? 0 : d - width / 2, oy = horizontal ? d - width / 2 : 0;
        px::line(a[0] + ox, a[1] + oy, b[0] + ox, b[1] + oy, color);
      }
      if (current) {
        float len = hypotf(dx, dy);
        for (; offset < travelled + len; offset += 19) {
          float t = (offset - travelled) / len;
          px::disc(a[0] + lroundf(dx * t), a[1] + lroundf(dy * t), 1, px::hex(0xe3f6ed));
        }
        travelled += len;
      }
    }
  }
  for (int i = 0; i < NSITE; i++) {
    const auto &s = SITES[i];
    int anchor = s.lx > s.x ? s.lx - 3 : s.lx + strlen(s.name) * 6 + 2;
    px::line(s.x, s.y, anchor, s.ly + 3, px::hex(COAST));
    px::disc(s.x, s.y, i == selected ? 6 : 4, px::hex(PAPER));
    px::disc(s.x, s.y, i == selected ? 4 : 2, px::hex(i == selected ? HIGHLIGHT : INK));
    label(s.lx, s.ly, s.name, i == selected ? HIGHLIGHT : MUTED, 1);
  }
}
inline void frame() {
  if (!px::buf) return;
  auto event = px::poll();
  if (event == px::SWIPE_LEFT || event == px::SWIPE_RIGHT) {
    selected = (selected + (event == px::SWIPE_LEFT ? 1 : NSITE - 1)) % NSITE;
  } else if (event == px::TAP) {
    int x = px::event_x, y = px::event_y;
    if (detail || y >= 365) detail = !detail;
    else {
      int best = 25 * 25;
      for (int i = 0; i < NSITE; i++) {
        const auto &s = SITES[i];
        int dx = x - s.x, dy = y - s.y, d = dx * dx + dy * dy;
        if (x >= s.lx - 4 && x <= s.lx + (int)strlen(s.name) * 6 + 4 && abs(y - s.ly - 3) < 10) d = 0;
        if (d < best) { best = d; selected = i; }
      }
    }
  }
  uint32_t ms = esphome::millis();
  if (ms - painted < 145 && event == px::NONE) return;
  painted = ms;
  px::fill(px::hex(PAPER));
  if (!detail) map(ms);
  label(12, 12, detail ? SITES[selected].name : "MAINE RIVERS", INK, 3);
  label(340, 18, detail ? "GAUGE" : "USGS", MUTED);
  px::hline(12, 42, 456, px::hex(GRID));
  const Reading empty{};
  const Reading &v = g ? g[selected] : empty;
  if (detail) {
    label(14, 69, SITES[selected].place, INK, 3);
    label(14, 115, "DISCHARGE", MUTED);
    label(14, 143, v.flow_at ? value(v.flow, v.flow < 10 ? 1 : 0) + " CFS" : "--", HIGHLIGHT, 3);
    label(265, 151, v.flow_at ? age_text(age(v.flow_at)) + " AGO" : "NO DATA", MUTED);
    label(14, 191, "GAUGE HEIGHT", MUTED);
    label(14, 219, v.height_at ? value(v.height, 2) + " FT" : "--", INK, 3);
    label(265, 227, v.height_at ? age_text(age(v.height_at)) + " AGO" : "NO DATA", MUTED);
    label(14, 280, "24 HOUR DISCHARGE", MUTED);
    chart(18, 325, 445, 96);
    label(14, 454, "USGS PROVISIONAL", MUTED, 1);
  } else {
    px::rect(0, 365, 480, 115, px::hex(PAPER));
    px::hline(12, 365, 456, px::hex(GRID));
    label(14, 377, SITES[selected].name, HIGHLIGHT, 3, 250);
    label(14, 410, v.flow_at ? value(v.flow, v.flow < 10 ? 1 : 0) + " CFS" : "-- CFS", INK, 2, 235);
    std::string when = !v.flow_at ? "NO DATA" : age_text(age(v.flow_at)) + " AGO";
    label(14, 445, when, !v.flow_at || age(v.flow_at) > 7200 ? WARN : MUTED);
    chart(275, 381, 192, 56);
    label(275, 448, "24 HOUR FLOW", MUTED, 1);
  }
  px::present();
}
}
