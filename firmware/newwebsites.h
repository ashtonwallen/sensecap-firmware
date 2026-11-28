#pragma once
#include "feed_view.h"
#include <vector>

namespace newwebsites {
using namespace feed_view;
struct Domain { std::string name, clock; };
struct Suffix { std::string name; int count; };
inline std::vector<Domain> domains;
inline std::vector<Suffix> suffixes;
inline int last = 0, total = 0;
inline std::string operator_name;
inline void update(const std::string &data) {
  std::vector<Domain> names;
  std::vector<Suffix> bars;
  int stamp = 0, today = 0;
  std::string source;
  lines(data, [&](std::string *f, int n) {
    if (n == 4 && f[0] == "sample") { stamp = num(f[1]); today = num(f[2]); source = f[3]; }
    if (n == 3 && f[0] == "name" && names.size() < 8) names.push_back({f[1], f[2]});
    if (n == 3 && f[0] == "tld" && bars.size() < 4) bars.push_back({f[1], num(f[2])});
  });
  if (stamp <= 0 || stamp < last) return;
  domains.swap(names); suffixes.swap(bars); last = stamp; total = today; operator_name = source;
}
inline void frame(int64_t now) {
  header("NEW WEBSITES", "CERTIFICATE LOG / " + operator_name, mint);
  if (!last) { waiting(); px::present(); return; }
  label(7, 48, 164, "FIRST SEEN IN SAMPLE", muted);
  label(192, 48, 41, "UTC", muted);
  int y = 63;
  for (const auto &name : domains) {
    label(7, y, 180, name.name, ink);
    label(193, y, 40, name.clock, muted); y += 12;
  }
  px::hline(7, 162, 226, rule);
  label(7, 169, 226, compact(total) + " DOMAINS / LAST 24H", ink);
  int max_count = suffixes.empty() ? 1 : std::max(1, suffixes.front().count);
  for (int i = 0; i < (int)suffixes.size(); i++) {
    const auto &s = suffixes[i]; y = 182 + i * 10;
    label(7, y, 65, "." + s.name, muted);
    px::rect(77, y + 2, 106, 3, panel);
    px::rect(77, y + 2, (int)(106.0 * s.count / max_count), 3, mint);
    label(190, y, 43, compact(s.count), ink);
  }
  label(7, 227, 226, "LOG SAMPLE  " + age(now, last), muted);
  px::present();
}
}  // namespace newwebsites
