// Retrosheet game states, staged on a fixed illustrated diamond. No PC required.
#pragma once
#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"
#include "ballpark_data.h"
#include "esphome/core/preferences.h"
#include <cstdio>
#include <numeric>

namespace ballpark {
using namespace ballpark_data;
using px::hex;
struct Session {
  uint32_t version;
  uint16_t game, play, stride;
  uint8_t pace, page;
};
inline Session s{};
inline esphome::ESPPreferenceObject pref;
inline uint32_t saved = 0, began = 0;
constexpr int FIELD_TOP = 30, FIELD_ROWS = 146;
inline uint16_t *backdrop = nullptr;
inline int cached_game = -1;
inline const uint32_t KEY = 0x42505231;
inline const uint32_t cream = 0xf4e6bd, mint = 0xb6d2ac, amber = 0xffcb70, dark = 0x192d29;
inline const int delays[] = {6500, 3900, 1900};
struct Point {
  int x, y;
};
constexpr Point bases[] = {{120, 167}, {151, 147}, {120, 128}, {89, 147}, {120, 167}};
constexpr Point players[] = {{120, 148}, {120, 147}, {120, 171}, {151, 144}, {135, 130},
                             {88, 142},  {104, 128}, {64, 104},  {120, 92},  {175, 106}};
inline const Game &game() { return games[s.game]; }
inline const Play &play() { return plays[game().start + s.play]; }
inline void label(int x, int y, const std::string &v, int max, uint32_t color, int scale = 1) {
  std::string t = v.size() > size_t(max) ? v.substr(0, max - 3) + "..." : v;
  px::text(x, y, t.c_str(), hex(color), scale);
}
inline void draw_stadium() {
  auto *field = px::buf + FIELD_TOP * px::W;
  size_t bytes = FIELD_ROWS * px::W * sizeof(uint16_t);
  if (backdrop && cached_game == s.game) {
    memcpy(field, backdrop, bytes);
    return;
  }
  bool fenway = std::string(game().park).find("Fenway") != std::string::npos;
  // The low skyline and three banks of seats stay clear of the diamond.
  for (int y = 30; y < 176; y++) {
    if (y < 59)
      px::hline(0, y, 240, px::rgb(94 + (y - 30), 142 + (y - 30), 152 + (y - 30)));
    else
      px::hline(0, y, 240, hex(0x263e39));
  }
  const uint32_t skyline = 0x668885;
  for (int i = 0; i < 26; i++) {
    int x = i * 10 - 4, h = (i * 7 + s.game % 5) % 14 + 4;
    px::rect(x, 61 - h, 8, h, hex(skyline));
    if (i % 4 == 0)
      px::vline(x + 4, 56 - h, 5, hex(skyline));
  }
  for (int x : {14, 222}) {
    px::line(x, 43, x - 4, 70, hex(0x596c66));
    px::line(x, 43, x + 4, 70, hex(0x596c66));
    px::rect(x - 7, 40, 15, 3, hex(0x404c46));
    for (int i = -5; i <= 5; i += 3)
      px::put(x + i, 41, hex(0xf5e0a1));
  }
  // Outfield fence and foul territory project as shallow arcs from the grandstand.
  for (int x = 0; x < 240; x++) {
    int delta = x - 120, wall = 70 + delta * delta / 510;
    for (int y = 55; y < wall; y++) {
      if (y < 59 + delta * delta / 730)
        continue;
      int band = (y + delta * delta / 1100) % 5;
      uint16_t c = hex(band == 0 ? 0x9c8e73 : band == 1 ? 0x4a665f : 0x344e48);
      unsigned grain = (unsigned(x) * 73856093u) ^ (unsigned(y) * 19349663u);
      if (band >= 2 && (grain % 13) == 0)
        c = hex((grain & 128) ? 0xc1b496 : 0xa47965);
      px::put(x, y, c);
    }
    int cap = fenway && x < 69 ? wall - 10 : wall;
    px::vline(x, cap, wall + 5 - cap, hex(fenway && x < 69 ? 0x345b48 : 0x264d40));
    px::put(x, cap, hex(0xe0be73));
    for (int y = wall + 5; y <= 174; y++) {
      bool fair = std::abs(delta) < (169 - y) * 1.61f;
      uint32_t c = fair ? (((y + x / 5) / 9) % 2 ? 0x558355 : 0x4c794e) : 0x997953;
      if (fair && y < wall + 9)
        c = 0xba9564;
      px::put(x, y, hex(c));
    }
  }
  // Infield dirt, pitcher's mound, foul lines and white bags.
  for (int y = 120; y <= 169; y++) {
    int spread = y < 145 ? (y - 120) * 2 : (169 - y) * 2;
    px::hline(120 - spread, y, spread * 2 + 1, hex(0xbd9162));
  }
  for (int y = 132; y <= 163; y++) {
    int span = std::max(0, 15 - std::abs(y - 148)) * 1.4f;
    px::hline(120 - span, y, span * 2 + 1, hex(0x658450));
  }
  px::line(120, 168, 9, 97, hex(0xe8dfb5));
  px::line(120, 168, 231, 97, hex(0xe8dfb5));
  for (int i = 0; i < 4; i++) {
    auto a = bases[i], b = bases[i + 1];
    px::line(a.x, a.y, b.x, b.y, hex(0xdebc83));
  }
  px::rect(116, 145, 9, 4, hex(0xb58d61));
  for (int i = 0; i < 4; i++)
    px::rect(bases[i].x - 1, bases[i].y - 1, 3, 2, hex(cream));
  for (int i = 1; i <= 9; i++) {
    auto p = players[i];
    px::hline(p.x, p.y + 2, 4, hex(0x486047));
    px::rect(p.x - 1, p.y - 1, 3, 3, hex(0xe6d9b1));
    px::put(p.x, p.y - 2, hex(0x283f4b));
  }
  for (int post : {10, 230}) {
    px::vline(post, 83, 15, hex(0xe9bd58));
    px::put(post + 1, 83, hex(0xffe6a0));
  }
  for (int i = 0; i < 3; i++) {
    int x = 101 + i * 18;
    px::vline(x, 49, 13, hex(0x64675b));
    px::hline(x + 1, 49, 7, hex(i == 1 ? 0xe6d29e : 0xa65542));
    px::hline(x + 1, 50, 4, hex(i == 1 ? 0xe6d29e : 0xa65542));
  }
  if (backdrop) {
    memcpy(backdrop, field, bytes);
    cached_game = s.game;
  }
}
inline void navy_runner(float x, float y) {
  int a = int(x), b = int(y);
  px::hline(a, b + 2, 5, hex(0x78573d));
  px::rect(a - 1, b - 3, 4, 4, hex(0x283c55));
  px::rect(a, b - 5, 2, 2, hex(0xf0bf7e));
  px::hline(a - 1, b - 6, 4, hex(0x9b4236));
}
inline void runners(const Play &p, float t) {
  for (int base = 0; base < 4; base++) {
    if (base && !(p.bases & (1 << (base - 1))))
      continue;
    int end = (p.paths >> (base * 3)) & 7;
    if (!end) {
      if (t > .82f)
        continue;
      navy_runner(bases[base].x - 2, bases[base].y);
      continue;
    }
    if (end < base || end > 4)
      continue;
    float route = base + (end - base) * std::clamp((t - .2f) / .62f, 0.f, 1.f);
    int leg = std::min(3, int(route));
    float w = route - leg;
    if (end == 4 && t > .92f)
      continue;
    navy_runner(bases[leg].x * (1 - w) + bases[leg + 1].x * w, bases[leg].y * (1 - w) + bases[leg + 1].y * w);
  }
  bool homer = std::strcmp(labels[p.event], "Home run") == 0;
  if ((homer || (p.fielder > 0 && p.fielder <= 9)) && t > .08f && t < .58f) {
    float w = (t - .08f) * 2;
    Point a = bases[0], b = homer ? Point{p.fielder == 7   ? 61
                                          : p.fielder == 9 ? 177
                                                           : 120,
                                          62}
                                  : players[p.fielder];
    int bx = a.x + (b.x - a.x) * w, by = a.y + (b.y - a.y) * w - 12 * std::sin(w * 3.14159f);
    px::disc(bx, by, 2, hex(0x5a6248));
    px::disc(bx, by - 1, 1, hex(0xfffbe6));
  }
}
inline std::string half_name(int half) {
  return std::string(half % 2 ? "BOT " : "TOP ") + std::to_string(half / 2 + 1);
}
inline void header(const Play &p, bool settled, bool final) {
  int a = p.away + (settled && p.half % 2 == 0 ? p.runs : 0), h = p.home + (settled && p.half % 2 ? p.runs : 0);
  label(6, 5, std::string(game().away) + " " + std::to_string(a) + "  " + game().home + " " + std::to_string(h),
        18, cream, 2);
  auto half = final ? std::string("FINAL") : half_name(p.half);
  label(234 - 6 * half.size(), 5, half, 9, amber);
  label(6, 22, game().date, 12, mint);
  label(94, 22, game().series, 23, mint);
}
inline void linescore(const Play &p, bool settled) {
  int line[2][32] = {}, hit[2] = {}, runners[2] = {};
  for (int i = 0; i < int(s.play) + (settled ? 1 : 0); i++) {
    auto &e = plays[game().start + i];
    int side = e.half % 2;
    if (e.half / 2 < 32)
      line[side][e.half / 2] += e.runs;
    std::string lab = labels[e.event];
    if (lab == "Single" || lab == "Double" || lab == "Triple" || lab == "Home run")
      hit[side]++;
    runners[side] += e.runs;
  }
  int first = std::max(0, p.half / 2 - 8);
  label(7, 43, "LINE SCORE", 18, cream, 2);
  for (int j = 0; j < 9; j++) {
    int x = 45 + j * 18;
    label(x, 80, std::to_string(first + j + 1), 2, mint);
    for (int k = 0; k < 2; k++) {
      int half = (first + j) * 2 + k;
      auto value = half <= p.half ? std::to_string(line[k][first + j]) : "-";
      label(x, 102 + k * 25, value, 2, half == p.half ? amber : cream);
    }
  }
  for (int k = 0; k < 2; k++) {
    label(7, 102 + k * 25, k ? game().home : game().away, 4, mint);
    label(216, 102 + k * 25, std::to_string(runners[k]), 3, amber);
  }
  label(216, 80, "R", 2, amber);
  px::hline(7, 94, 225, hex(0x506b5d));
  px::hline(7, 151, 225, hex(0x506b5d));
  label(7, 166, "HITS", 8, mint);
  label(62, 166,
        std::string(game().away) + " " + std::to_string(hit[0]) + "   " + game().home + " " +
            std::to_string(hit[1]),
        28, cream);
  label(7, 189, "CURRENT PLAY", 14, mint);
  label(7, 202, labels[p.event], 36, amber);
}
inline void program() {
  label(7, 45, "GAME PROGRAM", 20, cream, 2);
  label(7, 65, game().visitors, 37, mint);
  label(7, 77, std::string("AT ") + game().hosts, 37, cream);
  label(7, 91, game().park, 37, amber);
  px::hline(7, 104, 226, hex(0x506b5d));
  label(7, 116, "PLAYBACK", 12, mint);
  const char *pace[] = {"LEISURE", "NORMAL", "FAST"};
  label(123, 116, pace[s.pace], 15, amber);
  label(7, 141, "NEXT GAME", 20, cream);
  label(123, 141, std::to_string(count) + " IN ARCHIVE", 18, mint);
  px::hline(7, 157, 226, hex(0x506b5d));
  label(7, 169, "RETROSHEET", 20, cream);
  label(7, 185, "HISTORICAL PLAY-BY-PLAY", 36, mint);
  label(7, 199, "WWW.RETROSHEET.ORG", 36, mint);
}
inline void advance_game() {
  s.game = (s.game + s.stride) % count;
  s.play = 0;
  began = esphome::millis();
}
inline void init() {
  backdrop = static_cast<uint16_t *>(heap_caps_malloc(FIELD_ROWS * px::W * sizeof(uint16_t), MALLOC_CAP_SPIRAM));
  pref = esphome::global_preferences->make_preference<Session>(KEY);
  if (!pref.load(&s) || s.version != KEY || s.game >= count || s.play >= games[s.game].count || s.pace > 2 ||
      s.page > 2 || !s.stride || s.stride >= count || std::gcd(int(s.stride), count) != 1) {
    s = {KEY, uint16_t(px::irange(0, count - 1)), 0, 1, 1, 0};
    do {
      s.stride = px::irange(1, count - 1);
    } while (std::gcd(int(s.stride), count) != 1);
  }
  began = saved = esphome::millis();
}
inline void frame() {
  if (!px::buf || !px::prev)
    return;
  auto e = px::poll();
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT)
    s.page = (s.page + (e == px::SWIPE_RIGHT ? 2 : 1)) % 3;
  if (e == px::TAP) {
    if (px::event_y >= 219)
      s.page = std::min(2, px::event_x / 80);
    else if (s.page == 2 && px::event_y >= 107 && px::event_y < 135)
      s.pace = (s.pace + 1) % 3;
    else if (s.page == 2 && px::event_y >= 135 && px::event_y < 156)
      advance_game();
  }
  uint32_t now = esphome::millis(), elapsed = now - began, period = delays[s.pace];
  bool last = s.play + 1 == game().count;
  if (elapsed >= period + (last ? 7000 : 0)) {
    if (last)
      advance_game();
    else
      ++s.play;
    began = now;
    elapsed = 0;
    last = s.play + 1 == game().count;
  }
  if (now - saved >= 300000) {
    pref.save(&s);
    saved = now;
  }
  float t = std::min(1.f, elapsed / float(period));
  const Play &p = play();
  bool settled = t >= .83f, final = last && t >= 1;
  px::fill(hex(dark));
  header(p, settled, final);
  if (s.page == 0) {
    draw_stadium();
    runners(p, t);
    label(7, 179, ballpark_data::players[p.batter], 25, cream);
    int pre =
        s.play && plays[game().start + s.play - 1].half == p.half ? plays[game().start + s.play - 1].outs : 0;
    label(172, 179, std::to_string(settled ? p.outs : pre) + " OUT", 9, mint);
    auto detail = std::string(labels[p.event]) + (settled && p.runs ? " +" + std::to_string(p.runs) : "");
    label(7, 192, detail, 19, amber, 2);
    label(7, 209, std::string("P  ") + ballpark_data::players[p.pitcher], 36, mint);
  } else if (s.page == 1)
    linescore(p, settled);
  else
    program();
  const char *tabs[] = {"FIELD", "SCORE", "PROGRAM"};
  px::rect(0, 220, 240, 20, hex(0x243b32));
  px::hline(s.page * 80 + 4, 220, 72, hex(amber));
  for (int j = 0; j < 3; j++)
    px::text_center(40 + j * 80, 228, tabs[j], hex(j == s.page ? amber : mint));
  px::present();
}
} // namespace ballpark
