#pragma once
#include "feed_view.h"
#include <vector>

namespace nightwindow {
using namespace feed_view;
struct Sample { int sun, cloud, moon; };
struct Tick { int index; std::string label; };
inline std::vector<Sample> slots;
inline std::vector<Tick> ticks;
inline int start = 0, stamp = 0, best_start = 0, best_end = 0;
inline std::string period, best, conditions;
inline void update(const std::string &data) {
  std::vector<Sample> incoming;
  std::vector<Tick> labels;
  std::string date, window, detail;
  int begin = 0, observed = 0, a = 0, b = 0;
  lines(data, [&](std::string *f, int n) {
    if (n == 4 && f[0] == "night") { begin = num(f[1]); observed = num(f[2]); date = f[3]; }
    if (n == 5 && f[0] == "best") { a = num(f[1]); b = num(f[2]); window = f[3]; detail = f[4]; }
    if (n == 3 && f[0] == "tick") labels.push_back({num(f[1]), f[2]});
    if (n == 4 && f[0] == "s" && incoming.size() < 104) incoming.push_back({num(f[1]), num(f[2]), num(f[3])});
  });
  if (incoming.empty() || begin <= 0 || observed < stamp) return;
  slots.swap(incoming); ticks.swap(labels); start = begin; stamp = observed;
  period = date; best_start = a; best_end = b; best = window; conditions = detail;
}
inline int x(int i) { return 8 + 224 * std::clamp(i, 0, (int)slots.size()) / (int)slots.size(); }
inline void frame(int64_t now) {
  header("NIGHT WINDOW", "PORTLAND / " + period, violet);
  if (slots.empty()) { waiting(); px::present(); return; }
  label(8, 48, 224, "SUNLIGHT", muted);
  label(8, 83, 224, "CLOUD COVER", muted);
  label(8, 118, 224, "MOON ABOVE HORIZON", muted);
  for (int i = 0; i < (int)slots.size(); i++) {
    auto s = slots[i]; int left = x(i), w = x(i + 1) - left;
    px::rect(left, 60, w, 15, s.sun <= -18 ? panel : px::mix(panel, orange, std::clamp((s.sun + 18) / 40.f, .1f, 1.f)));
    px::rect(left, 95, w, 15, panel);
    if (s.cloud >= 0) { int h = 15 * std::min(s.cloud, 100) / 100; px::rect(left, 110-h, w, h, blue); }
    else px::rect(left, 102, w, 1, muted);
    px::rect(left, 130, w, 15, panel);
    if (s.moon >= 0) { int h = std::clamp(2 + s.moon / 4, 2, 15); px::rect(left, 145-h, w, h, violet); }
  }
  for (const auto &t : ticks) label(x(t.index), 151, 21, t.label, muted);
  int64_t current = now - start;
  if (now && current >= 0 && current < (int64_t)slots.size() * 900) {
    int col = x(current / 900);
    for (int y = 59; y < 146; y += 4) px::put(col, y, ink);
  }
  if (best_end > best_start) {
    int l = x(best_start), r = x(best_end);
    px::hline(l, 166, r-l, mint); px::vline(l, 162, 5, mint); px::vline(r-1, 162, 5, mint);
  }
  label(8, 178, 224, "CLEAR DARK WINDOW", muted);
  label(8, 191, 224, best, ink, 2);
  label(8, 210, 224, conditions, muted);
  label(8, 227, 224, "FORECAST  " + age(now, stamp), muted);
  px::present();
}
}  // namespace nightwindow
