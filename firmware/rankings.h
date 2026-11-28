#pragma once
#include "feed_view.h"
#include <vector>

namespace rankings {
using namespace feed_view;
struct Entry { std::string id, title; int value, comments, previous; };
struct Snapshot { std::string period; std::vector<Entry> rows; };
struct Feed { int stamp = 0; std::vector<Snapshot> history; };
inline Feed feeds[2];
inline int source = 0, index = 0;
inline uint32_t changed = 0;
struct Position { std::string id; int y, width; };
inline std::vector<Position> positions, origins;

inline void transition() {
  origins = positions;
  changed = esphome::millis();
}
inline void update(const std::string &data) {
  Feed staged;
  int target = -1;
  lines(data, [&](std::string *f, int n) {
    if (n == 3 && f[0] == "feed") {
      target = f[1] == "wiki" ? 0 : f[1] == "hn" ? 1 : -1;
      staged.stamp = num(f[2]);
    } else if (n == 2 && f[0] == "day" && staged.history.size() < 8) {
      staged.history.push_back({f[1], {}});
    } else if (n == 6 && f[0] == "row" && !staged.history.empty()) {
      auto &rows = staged.history.back().rows;
      if (rows.size() < 7) rows.push_back({f[1], f[2], std::max(0, num(f[3])), std::max(0, num(f[4])), num(f[5])});
    }
  });
  if (target < 0 || staged.stamp <= feeds[target].stamp || staged.history.empty()) return;
  for (const auto &page : staged.history) if (page.rows.empty()) return;
  feeds[target] = std::move(staged);
  if (target == source) { index = feeds[source].history.size() - 1; transition(); }
}
inline void frame(int64_t now) {
  auto event = px::poll();
  if (event == px::SWIPE_LEFT || event == px::SWIPE_RIGHT) {
    source = 1 - source;
    index = std::max(0, (int)feeds[source].history.size() - 1);
    positions.clear();
    transition();
  }
  auto &feed = feeds[source];
  uint32_t elapsed = esphome::millis() - changed;
  if (!source && feed.history.size() > 1 && (elapsed > 12000 || event == px::TAP)) {
    index = (index + 1) % feed.history.size(); transition(); elapsed = 0;
  }
  uint16_t accent = source ? orange : mint;
  std::string period = feed.history.empty() ? "" : feed.history[index].period;
  header(source ? "HACKER NEWS RACE" : "WHAT THE WORLD READS", period, accent);
  if (feed.history.empty()) { waiting(); px::present(); return; }
  const auto &rows = feed.history[index].rows;
  int maximum = 1;
  for (const auto &row : rows) maximum = std::max(maximum, row.value);
  float t = std::min(1.0f, elapsed / 1100.f);
  t = t * t * (3.f - 2.f * t);
  positions.clear();
  int occupied[7], visible = 0;
  for (int i = 0; i < (int)rows.size(); i++) {
    const auto &r = rows[i];
    int y = 46 + i * 25, width = std::max(1, (int)(111.0 * r.value / maximum));
    const auto from = std::find_if(origins.begin(), origins.end(),
                                   [&](const Position &p) { return p.id == r.id; });
    if (from != origins.end()) {
      y = std::lround(from->y + (y - from->y) * t);
      width = std::lround(from->width + (width - from->width) * t);
    } else {
      width = std::lround(width * t);
    }
    positions.push_back({r.id, y, width});
    // Give the higher-ranked row the foreground during a crossover.
    if (std::any_of(occupied, occupied + visible, [y](int other) { return std::abs(other-y) < 18; })) continue;
    occupied[visible++] = y;
    label(7, y, 12, std::to_string(i + 1), muted);
    label(23, y, 210, r.title, ink);
    px::rect(23, y + 12, 111, 3, panel);
    px::rect(23, y + 12, width, 3, accent);
    std::string count = compact(r.value);
    if (source) count += "/" + compact(r.comments);
    label(138, y + 10, 70, count, muted);
    int move = r.previous - i - 1;
    std::string delta = !r.previous ? "" : move > 0 ? "+" + std::to_string(move) : move < 0 ? std::to_string(move) : "";
    label(209, y + 10, 25, delta, move > 0 ? mint : orange);
  }
  px::hline(7, 221, 226, rule);
  label(7, 226, 226, source ? "POINTS/COMMENTS  " + age(now, feed.stamp) : "ENGLISH WIKIPEDIA  DAILY VIEWS", muted);
  px::present();
}
}  // namespace rankings
