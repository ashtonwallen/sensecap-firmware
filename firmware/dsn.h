// NASA's three Deep Space Network stations. Each row rotates through its active links.
#pragma once
#include "pixels.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace dsn {
struct Link {
  std::string dish, target, direction, band, rate;
  int elevation;
};
inline std::vector<Link> sites[3];
inline unsigned offsets[3]{};
inline std::string observed;
inline uint32_t received_ms = 0;
inline unsigned initial_age = 0;
inline const char *const names[] = {"GOLDSTONE", "MADRID", "CANBERRA"};
inline const uint16_t ink = px::hex(0xe9f1f2), muted = px::hex(0x96aac1);
inline const uint16_t send_c = px::hex(0xf6b277), recv_c = px::hex(0x77dac9);

inline void update(const std::string &data) {
  std::vector<Link> incoming[3];
  std::string stamp;
  unsigned age = 0;
  size_t begin = 0;
  while (begin < data.size()) {
    size_t end = data.find('\n', begin);
    std::string f[9];
    int n = px::split(data.substr(begin, end - begin), f, 9);
    if (f[0] == "observation" && n == 3) {
      stamp = f[1].substr(0, 15);
      age = strtoul(f[2].c_str(), nullptr, 10);
    }
    if (f[0] == "link" && n == 8) {
      int s = atoi(f[1].c_str());
      if (s >= 0 && s < 3 && incoming[s].size() < 24)
        incoming[s].push_back({f[2], f[3], f[4], f[5], f[6], std::clamp(atoi(f[7].c_str()), 0, 90)});
    }
    if (end == std::string::npos) break;
    begin = end + 1;
  }
  if (stamp.empty()) return;
  for (int i = 0; i < 3; ++i) sites[i].swap(incoming[i]);
  observed = stamp;
  initial_age = age;
  received_ms = esphome::millis();
}

inline void dish(int x, int y, int elevation, bool active) {
  // Cross section of a parabolic dish. Rotate the opening to its reported elevation.
  float a = elevation * .017453293f, dx = cosf(a), dy = -sinf(a);
  px::line(x, y, x - 6, y + 11, muted);
  px::line(x, y, x + 5, y + 11, muted);
  px::hline(x - 9, y + 12, 18, muted);
  int prev_x = x, prev_y = y;
  for (int t = -11; t <= 11; t++) {
    float bend = t * t / 19.f;
    int xx = lroundf(x + dx * bend - dy * t);
    int yy = lroundf(y + dy * bend + dx * t);
    if (t > -11) px::line(prev_x, prev_y, xx, yy, active ? ink : muted);
    if (abs(t) == 11) px::line(xx, yy, lroundf(x + dx * 9), lroundf(y + dy * 9), muted);
    prev_x = xx;
    prev_y = yy;
  }
  px::disc(lroundf(x + dx * 9), lroundf(y + dy * 9), 1, active ? recv_c : muted);
}

inline void frame() {
  uint32_t ms = esphome::millis();
  px::Event e = px::poll();
  if (e == px::TAP && px::event_y >= 19 && px::event_y < 145)
    ++offsets[(px::event_y - 19) / 42];
  px::fill(px::hex(0x0a1420));
  px::text(4, 4, "DEEP SPACE NETWORK", ink);
  px::hline(4, 15, 152, muted);
  for (int s = 0; s < 3; ++s) {
    int y = 20 + s * 42;
    auto &list = sites[s];
    const Link *l = list.empty() ? nullptr : &list[(ms / 7000 + offsets[s]) % list.size()];
    dish(17, y + 19, l ? l->elevation : 76, l);
    px::text(37, y, names[s], muted);
    if (l) {
      std::string target = l->target;
      if (target.size() > 20) target = target.substr(0, 17) + "...";
      px::text(37, y + 11, target.c_str(), ink);
      std::string line = l->dish + " " + l->direction + " " + l->band;
      px::text(37, y + 22, line.c_str(), l->direction == "TX" ? send_c : recv_c);
      px::text(37, y + 32, l->rate.c_str(), muted);
    } else {
      px::text(37, y + 17, observed.empty() ? "WAITING FOR DATA" : "NO ACTIVE LINK", muted);
    }
    px::hline(4, y + 40, 152, px::hex(0x293a49));
  }
  if (!observed.empty()) {
    bool stale = initial_age + (ms - received_ms) / 1000 > 120;
    px::text(4, 150, (observed + (stale ? "  STALE" : "  UTC")).c_str(), stale ? send_c : muted);
  }
  px::present();
}
}  // namespace dsn
