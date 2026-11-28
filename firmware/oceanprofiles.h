// Real Argo ascents. Replays measurements from deep to shallow against the same float's prior dive.
#pragma once
#include "pixels.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace oceanprofiles {
struct Sample { int depth, temp; };  // metres and hundredths of a Celsius degree
struct Dive {
  std::string date, cycle;
  std::vector<Sample> points;
};
struct Float {
  std::string wmo, position;
  Dive current, prior;
};
inline std::vector<Float> fleet;
inline size_t selected = 0;
inline uint32_t started = 0;
inline const uint16_t ink = px::hex(0xe4f3ef), muted = px::hex(0x9bb2bd);
inline const uint16_t live_line = px::hex(0x75ebdc), old_line = px::hex(0xe2aa78);

inline Dive parse_dive(const std::string *fields) {
  Dive result{fields[1], fields[2], {}};
  const std::string &pairs = fields[3];
  size_t pos = 0;
  while (pos < pairs.size() && result.points.size() < 96) {
    size_t end = pairs.find(',', pos), cut = pairs.find(':', pos);
    if (cut == std::string::npos || cut > end) break;
    int depth = atoi(pairs.substr(pos, cut - pos).c_str()), temp = atoi(pairs.c_str() + cut + 1);
    if (depth >= 0 && depth <= 12000 && temp >= -400 && temp <= 4200 &&
        (result.points.empty() || depth > result.points.back().depth)) result.points.push_back({depth, temp});
    if (end == std::string::npos) break;
    pos = end + 1;
  }
  return result;
}

inline void update(const std::string &data) {
  std::vector<Float> fresh;
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    std::string f[4];
    int n = px::split(data.substr(pos, end - pos), f, 4);
    if (f[0] == "float" && n == 3 && fresh.size() < 4) fresh.push_back({f[1], f[2], {}, {}});
    else if (!fresh.empty() && n == 4) {
      if (f[0] == "current") fresh.back().current = parse_dive(f);
      if (f[0] == "previous") fresh.back().prior = parse_dive(f);
    }
    if (end == std::string::npos) break;
    pos = end + 1;
  }
  for (auto &f : fresh) if (f.current.points.size() < 2 || f.prior.points.size() < 2) return;
  if (fresh.empty()) return;
  fleet.swap(fresh);
  selected %= fleet.size();
  started = esphome::millis();
}

inline void frame() {
  uint32_t now = esphome::millis();
  auto gesture = px::poll();
  px::fill(px::hex(0x0b1b28));
  px::text(4, 4, "OCEAN PROFILES", ink);
  if (fleet.empty()) {
    px::text_center(80, 76, "WAITING FOR ARGO", muted);
    px::present();
    return;
  }
  uint32_t elapsed = now - started;
  if (elapsed >= 32000 || gesture == px::TAP || gesture == px::SWIPE_LEFT || gesture == px::SWIPE_RIGHT) {
    selected = (selected + (gesture == px::SWIPE_RIGHT ? fleet.size() - 1 : 1)) % fleet.size();
    started = now;
    elapsed = 0;
  }
  const auto &f = fleet[selected];
  char label[48];
  snprintf(label, sizeof(label), "%u/%u", (unsigned)selected + 1, (unsigned)fleet.size());
  px::text(156 - px::text_width(label), 4, label, muted);
  px::text(4, 15, ("FLOAT " + f.wmo + "  " + f.position).c_str(), muted);

  int cold = 4200, warm = -400, bottom = 0;
  for (const auto *d : {&f.current, &f.prior}) {
    bottom = std::max(bottom, d->points.back().depth);
    for (const auto &p : d->points) { cold = std::min(cold,p.temp); warm = std::max(warm,p.temp); }
  }
  cold = (int)floorf(cold / 500.f) * 500;
  warm = std::max(cold + 500, (int)ceilf(warm / 500.f) * 500);
  bottom = std::max(100, ((bottom + 99) / 100) * 100);
  constexpr int left = 28, right = 155, top = 36, base = 119;
  auto x = [&](int temp) { return left + (temp - cold) * (right - left) / (warm - cold); };
  auto y = [&](int depth) { return top + depth * (base - top) / bottom; };
  for (int row = top; row <= base; ++row)
    px::hline(left, row, right - left + 1, px::mix(px::hex(0x164451), px::hex(0x101f38), (row - top) / float(base - top)));
  for (int c = cold; c <= warm; c += 500) px::vline(x(c), top, base - top + 1, px::hex(0x35505c));
  snprintf(label, sizeof(label), "%d*C", cold / 100); px::text(left, top - 10, label, muted);
  snprintf(label, sizeof(label), "%d*C", warm / 100); px::text(right - px::text_width(label), top - 10, label, muted);
  px::text(3, top, "0 M", muted);
  snprintf(label, sizeof(label), "%d", bottom); px::text(1, base - 8, label, muted);
  px::text(1, base, "M", muted);

  float progress = std::clamp(elapsed / 24500.f, 0.f, 1.f);
  int head = f.current.points.back().depth * (1.f - progress);
  auto draw = [&](const Dive &d, bool replay) {
    Sample last = d.points.back();
    for (auto it = d.points.rbegin() + 1; it != d.points.rend(); ++it) {
      Sample p = *it;
      if (replay && p.depth < head) {
        p.temp = last.temp + (p.temp - last.temp) * (last.depth - head) / (last.depth - p.depth);
        p.depth = head;
      }
      px::line(x(last.temp),y(last.depth),x(p.temp),y(p.depth),replay ? live_line : old_line);
      last = p;
      if (replay && p.depth == head) break;
    }
    return last;
  };
  draw(f.prior, false);
  Sample marker = draw(f.current, true);
  px::disc(x(marker.temp), y(marker.depth), 2, ink);
  snprintf(label, sizeof(label), "%d M   %.1f*C", marker.depth, marker.temp / 100.f);
  px::text(4, 128, label, ink);
  px::text(4, 139, ("DIVE " + f.current.cycle + " " + f.current.date).c_str(), live_line);
  px::text(4, 150, ("PREV " + f.prior.cycle + " " + f.prior.date).c_str(), old_line);
  px::present();
}
}  // namespace oceanprofiles
