// NSIDC daily extents in the original polar stereographic projection. Snapshot transfers
// are staged in PSRAM so a failed download or a reconnect cannot mix two replays.
#pragma once
#include "pixels.h"
#include <array>
#include <cstdio>
#include <cstdlib>

namespace arcticice {
constexpr int side = 124, area = side * side, limit = 30;
struct Day { std::string date, extent; };
inline uint8_t *frames = nullptr, *incoming = nullptr;
inline std::array<Day, limit> days, staged;
inline std::array<int, limit> filled{};
inline int count = 0, expected = 0, selected = 0;
inline uint32_t last_step = 0;
inline std::string transfer;
inline bool paused = false;
inline const uint16_t sea = px::hex(0x103c58), land = px::hex(0x5b6b73), ice = px::hex(0xe5f4f3);
inline const uint16_t median = px::hex(0xf6af5a), ink = px::hex(0xe8eeed), muted = px::hex(0x9cb4bb);
inline const uint16_t colors[] = {sea, land, ice, median, px::hex(0x28383f), px::hex(0x859498)};

inline int nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

inline void receive(const std::string &line) {
  std::string f[5];
  int n = px::split(line, f, 5);
  if (f[0] == "begin" && n == 3) {
    int total = atoi(f[2].c_str());
    if (total < 1 || total > limit) return;
    heap_caps_free(incoming);
    incoming = static_cast<uint8_t *>(heap_caps_malloc(total * area, MALLOC_CAP_SPIRAM));
    expected = total;
    transfer = f[1];
    filled.fill(0);
    for (auto &d : staged) d = {};
    return;
  }
  if (!incoming || n < 2 || f[1] != transfer) return;
  if (f[0] == "end") {
    for (int i = 0; i < expected; ++i) if (filled[i] != area || staged[i].date.empty()) return;
    auto old_date = days[selected].date;
    heap_caps_free(frames);
    frames = incoming;
    incoming = nullptr;
    count = expected;
    days.swap(staged);
    selected = count - 1;
    for (int i = 0; i < count; ++i) if (days[i].date == old_date) selected = i;
    last_step = esphome::millis();
    return;
  }
  if (n != 5) return;
  int idx = atoi(f[2].c_str());
  if (idx < 0 || idx >= expected) return;
  if (f[0] == "day") {
    staged[idx] = {f[3].substr(0, 10), f[4].substr(0, 12)};
  } else if (f[0] == "strip") {
    int cursor = atoi(f[3].c_str());
    if (cursor != filled[idx] || f[4].size() % 2) return;
    for (size_t i = 0; i < f[4].size(); i += 2) {
      int hi = nibble(f[4][i]), lo = nibble(f[4][i+1]);
      if (hi < 0 || lo < 0) return;
      int run = hi * 16 + lo, color = run >> 5, length = 1 + (run & 31);
      if (color > 5 || length > area - cursor) return;
      memset(incoming + idx * area + cursor, color, length);
      cursor += length;
    }
    filled[idx] = cursor;
  }
}

inline void update(const std::string &data) {
  size_t start = 0;
  while (start < data.size()) {
    size_t end = data.find('\n', start);
    receive(data.substr(start, end - start));
    if (end == std::string::npos) break;
    start = end + 1;
  }
}

inline void frame() {
  px::Event e = px::poll();
  uint32_t now = esphome::millis();
  px::fill(px::hex(0x0a1c2a));
  px::text(4, 4, "ARCTIC ICE", ink);
  if (count == 0) {
    px::text_center(80, 76, incoming ? "LOADING ICE MAPS" : "WAITING FOR NSIDC", muted);
    px::present();
    return;
  }
  if (e == px::TAP) { paused = !paused; last_step = now; }
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    selected = (selected + (e == px::SWIPE_LEFT ? 1 : count - 1)) % count;
    paused = true;
  } else if (!paused && now - last_step >= (selected == count - 1 ? 3600u : 1150u)) {
    selected = (selected + 1) % count;
    last_step = now;
  }
  px::text(156 - px::text_width(days[selected].date.c_str()), 4, days[selected].date.c_str(), muted);
  const uint8_t *map = frames + selected * area;
  for (int y = 0; y < side; ++y)
    for (int x = 0; x < side; ++x) px::put((px::W - side) / 2 + x, 16 + y, colors[*map++]);
  px::text(4, 143, days[selected].extent.c_str(), ice);
  char page[20];
  snprintf(page, sizeof(page), "%s %d/%d", paused ? "HOLD" : "DAY", selected+1, count);
  px::text(156 - px::text_width(page), 143, page, muted);
  px::hline(4, 156, 8, median);
  px::text(16, 152, "1981-2010 MEDIAN EDGE", muted);
  px::present();
}
}  // namespace arcticice
