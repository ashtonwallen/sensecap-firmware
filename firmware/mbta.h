#pragma once
#include "observations.h"
#include "mbta_tracks.h"
#include <cstring>

namespace mbta {
using namespace observations;
struct Train {
  // The companion limits each text field to 48 ASCII characters.
  char id[49], route[49], number[49], destination[49], stop[49];
  int group, lat, lon;
  uint32_t stamp;
};
inline Train *trains = nullptr;
inline size_t train_count = 0;
inline uint32_t fetched = 0, painted = 0;
inline bool regional = false, dirty = true;
inline std::string selected;
constexpr uint32_t COLORS[] = {0xf35c54, 0xf39c3e, 0x6ea8ff, 0x66cc98, 0xbf92ed};
inline int map_x(int lon) { return 240 + lroundf((lon + (regional ? 3260 : 1030)) * (regional ? .0178f : .107f)); }
inline int map_y(int lat) { return 207 - lroundf((lat - (regional ? 1770 : 3315)) * (regional ? .024f : .128f)); }
inline bool visible(const Train &t) { return (t.group == 4) == regional && age(t.stamp) < 600; }

inline void copy_field(char (&field)[49], const std::string &value) {
  field[value.copy(field, sizeof(field) - 1)] = '\0';
}
inline void update(const std::string &data) {
  size_t capacity = 0;
  for (size_t pos = data.find("\nv\t"); pos != std::string::npos; pos = data.find("\nv\t", pos + 3)) capacity++;
  Train *next = nullptr;
  size_t used = 0;
  uint32_t next_stamp = 0;
  bool complete = false;
  rows(data, [&](int n, std::string *f) {
    if (!complete && n == 2 && f[0] == "feed") {
      next_stamp = strtoul(f[1].c_str(), nullptr, 10);
      if (capacity) {
        next = (Train *)heap_caps_calloc(capacity, sizeof(Train), MALLOC_CAP_SPIRAM);
        if (!next) return;
      }
      complete = true;
    } else if (complete && n == 10 && f[0] == "v" && used < capacity) {
      int group = atoi(f[2].c_str());
      if (group < 0 || group > 4) return;
      auto &t = next[used++];
      copy_field(t.id, f[1]);
      copy_field(t.route, f[6]);
      copy_field(t.number, f[7]);
      copy_field(t.destination, f[8]);
      copy_field(t.stop, f[9]);
      t.group = group;
      t.lat = atoi(f[3].c_str());
      t.lon = atoi(f[4].c_str());
      t.stamp = strtoul(f[5].c_str(), nullptr, 10);
    }
  });
  if (complete) {
    heap_caps_free(trains);
    trains = next;
    train_count = used;
    fetched = next_stamp;
  }
  dirty = true;
}
inline void frame() {
  if (!px::buf) return;
  auto event = px::poll();
  if (event == px::SWIPE_LEFT || event == px::SWIPE_RIGHT || (event == px::TAP && px::event_y < 43)) {
    regional = !regional;
    selected.clear();
  } else if (event == px::TAP) {
    selected.clear();
    int best = 28 * 28;
    for (size_t i = 0; i < train_count; i++) {
      const auto &t = trains[i];
      if (!visible(t) || px::event_y >= 373) continue;
      int dx = map_x(t.lon) - px::event_x, dy = map_y(t.lat) - px::event_y;
      if (dx * dx + dy * dy < best) { best = dx * dx + dy * dy; selected = t.id; }
    }
  }
  uint32_t ms = esphome::millis();
  if (!dirty && event == px::NONE && ms - painted < 1000) return;
  painted = ms;
  dirty = false;
  px::fill(px::hex(PAPER));
  for (const auto &path : PATHS) {
    if ((path.group == 4) != regional) continue;
    uint16_t c = px::mix(px::hex(PAPER), px::hex(COLORS[path.group]), .62f);
    for (int j = path.first + 1; j < path.first + path.count; j++) {
      auto &a = TRACK[j - 1]; auto &b = TRACK[j];
      int x = map_x(a[1]), y = map_y(a[0]), xx = map_x(b[1]), yy = map_y(b[0]);
      px::line(x, y, xx, yy, c);
      px::line(x + 1, y, xx + 1, yy, c);
    }
  }
  struct Landmark { const char *name; int lat, lon, lx, ly; };
  static const Landmark metro[] = {{"ALEWIFE",3958,-1413,113,104},{"WONDERLAND",4144,84,382,78},
    {"RIVERSIDE",3370,-2520,12,229},{"BRAINTREE",2079,-13,373,350}};
  static const Landmark rail[] = {{"WORCESTER",2615,-8000,55,198},{"LOWELL",6354,-3146,177,77},
    {"BOSTON",3551,-551,321,149},{"PROVIDENCE",-1700,-4140,109,298}};
  for (int i = 0; i < 4; i++) {
    const auto &m = regional ? rail[i] : metro[i];
    int x = map_x(m.lon), y = map_y(m.lat);
    int w = px::text_width(m.name), end = x < m.lx ? m.lx - 3 : m.lx + w + 3;
    px::line(x, y, end, m.ly + 3, px::hex(GRID));
    label(m.lx, m.ly, m.name, MUTED, 1);
  }
  const Train *focus = nullptr;
  int count = 0;
  for (size_t i = 0; i < train_count; i++) {
    const auto &t = trains[i];
    if (!visible(t)) continue;
    count++;
    int x = map_x(t.lon), y = map_y(t.lat);
    if (y < 42 || y > 370) continue;
    if (t.id == selected) { focus = &t; px::disc(x, y, 10, px::hex(INK)); }
    px::disc(x, y, 7, px::hex(PAPER));
    px::disc(x, y, 5, px::hex(age(t.stamp) < 90 ? COLORS[t.group] : MUTED));
    px::disc(x, y, 2, px::hex(INK));
  }
  px::rect(0, 0, 480, 44, px::hex(PAPER));
  label(12, 13, "MBTA", INK, 3);
  label(200, 17, regional ? "COMMUTER RAIL >" : "SUBWAY >", MUTED);
  px::hline(12, 42, 456, px::hex(GRID));
  px::rect(0, 373, 480, 107, px::hex(PAPER));
  px::hline(12, 373, 456, px::hex(GRID));
  if (focus) {
    label(14, 384, std::string(focus->route) + "  " + focus->number, COLORS[focus->group], 3);
    label(14, 416, std::string("TO ") + focus->destination, INK);
    label(14, 449, focus->stop, MUTED, 2, 340);
    label(360, 449, age_text(age(focus->stamp)) + " AGO", MUTED, 1);
  } else {
    std::string total = !fetched ? "WAITING FOR MBTA" : age(fetched) >= 600 ? "POSITIONS EXPIRED" : std::to_string(count) + " TRAINS";
    label(14, 393, total, INK, 3);
    std::string status = !fetched ? "" : age(fetched) > 90 ? "STALE  " + age_text(age(fetched)) : "MBTA  " + age_text(age(fetched)) + " AGO";
    label(14, 441, status, fetched && age(fetched) <= 90 ? MUTED : WARN);
  }
  px::present();
}
}
