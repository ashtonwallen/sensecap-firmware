// A nine-line kaya board, a liberty diagram and a match record. All views follow one game.
#pragma once
#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"
#include <cstdio>

namespace gotv {
using px::hex;
struct Game {
  std::string mode, id, black, white, rules, komi, result, recent, phase;
  std::string stones = std::string(81, '.');
  int ply = 0, last = -1, cb = 0, cw = 0, next = 1;
};
inline Game game;
inline int view = 0;
inline bool dirty = true;
inline uint32_t received = 0;
inline void update(const std::string &data) {
  std::string f[16];
  if (px::split(data, f, 16) != 16 || f[0] != "go" || f[10].size() != 81 ||
      f[10].find_first_not_of(".BW") != std::string::npos)
    return;
  Game g;
  g.mode = f[1];
  g.id = f[2];
  g.black = f[3];
  g.white = f[4];
  g.rules = f[5];
  g.komi = f[6];
  g.ply = atoi(f[7].c_str());
  g.last = atoi(f[8].c_str());
  g.next = atoi(f[9].c_str());
  g.stones = f[10];
  g.cb = atoi(f[11].c_str());
  g.cw = atoi(f[12].c_str());
  g.result = f[13];
  g.recent = f[14];
  g.phase = f[15];
  if (g.last < -1 || g.last > 80 || (g.next != 1 && g.next != 2))
    return;
  game = std::move(g);
  received = esphome::millis();
  dirty = true;
}
inline void label(int x, int y, const std::string &s, int chars, uint32_t c) {
  auto out = s.size() > size_t(chars) ? s.substr(0, chars - 3) + "..." : s;
  px::text(x, y, out.c_str(), hex(c));
}
inline uint32_t ivory = 0xf7efda, muted = 0xaebcb2, gold = 0xf2c872, teal = 0x77d9c2;
inline void stone(int x, int y, int r, bool white) {
  px::disc(x + 1, y + 2, r, hex(0x846035));
  px::disc(x, y, r, hex(white ? 0xaaa896 : 0x111917));
  px::disc(x, y - 1, r - 1, hex(white ? 0xf2ebd8 : 0x222e2c));
  px::hline(x - r / 2, y - r / 2, r - 1, hex(white ? 0xfff9e9 : 0x42504a));
  if (r > 7)
    px::hline(x - r / 2 + 1, y - r / 2 - 1, r / 2, hex(white ? 0xfffbee : 0x56625a));
}
// Count distinct liberties of each connected chain. Mark endangered groups only.
inline void liberties(int out[81]) {
  bool done[81] = {};
  for (int p = 0; p < 81; p++) {
    if (done[p] || game.stones[p] == '.')
      continue;
    int q[81] = {p}, n = 1, free = 0;
    bool seen[81] = {};
    done[p] = true;
    for (int j = 0; j < n; j++) {
      int i = q[j], near[4] = {i % 9 ? i - 1 : -1, i % 9 < 8 ? i + 1 : -1, i - 9, i + 9};
      for (int a : near)
        if (a >= 0 && a < 81) {
          if (game.stones[a] == '.' && !seen[a]) {
            seen[a] = true;
            ++free;
          }
          if (game.stones[a] == game.stones[p] && !done[a]) {
            done[a] = true;
            q[n++] = a;
          }
        }
    }
    for (int j = 0; j < n; j++)
      out[q[j]] = free;
  }
}
inline void board(int x, int y, int step, bool analysis) {
  int margin = step / 2 + 2, span = step * 8, size = span + 2 * margin + 1, left = x - margin, top = y - margin;
  px::rect(left - 2, top - 2, size + 4, size + 6, hex(0x473b2d));
  for (int row = 0; row < size; row++) {
    int grain = (row % 19 == 2 || row % 27 == 7) ? 5 : 0;
    px::hline(left, top + row, size, px::rgb(216 + grain, 169 + grain, 101 + grain));
  }
  // Fine wood grain stays lighter than the grid lines.
  for (int band = 3; band < size - 4; band += 11) {
    for (int dx = 0; dx < size; ++dx) {
      int wave = int(2.2f * std::sin(dx * .032f + band * .13f));
      if ((dx + 2 * band) % 67 < 47)
        px::put(left + dx, top + band + wave, hex(0xd2a465));
    }
  }
  for (int g = 0; g < 9; g++) {
    px::hline(x, y + g * step, span + 1, hex(0x825c3a));
    px::vline(x + g * step, y, span + 1, hex(0x825c3a));
  }
  for (int i : {20, 24, 40, 56, 60})
    px::disc(x + (i % 9) * step, y + (i / 9) * step, 1, hex(0x4d3929));
  int counts[81] = {};
  if (analysis)
    liberties(counts);
  for (int i = 0; i < 81; i++) {
    char c = game.stones[i];
    if (c == '.')
      continue;
    int sx = x + (i % 9) * step, sy = y + (i / 9) * step;
    stone(sx, sy, step / 2 - 1, c == 'W');
    if (analysis && counts[i] <= 2) {
      char t[4];
      snprintf(t, sizeof(t), "%d", counts[i]);
      px::disc(sx, sy, 4, hex(counts[i] <= 1 ? 0x9b392d : 0x416a67));
      px::text_center(sx, sy - 3, t, hex(0xffffff));
    } else if (i == game.last) {
      px::disc(sx, sy, 3, hex(c == 'W' ? 0x454845 : 0xd8d9c9));
      px::disc(sx, sy, 1, hex(c == 'W' ? 0xe8dfc9 : 0x283631));
    }
  }
}
inline void frame() {
  if (!px::buf || !px::prev)
    return;
  auto e = px::poll();
  if (e == px::TAP || e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    view = (view + (e == px::SWIPE_RIGHT ? 2 : 1)) % 3;
    dirty = true;
  }
  bool stale = received && esphome::millis() - received > 35000;
  static bool was_stale = false;
  if (!dirty && stale == was_stale)
    return;
  dirty = false;
  was_stale = stale;
  px::fill(hex(0x182721));
  px::rect(0, 0, 240, 19, hex(0x22382f));
  static const char *titles[] = {"GO TV", "LIBERTIES", "MATCH RECORD"};
  label(7, 6, titles[view], 15, ivory);
  std::string mode = game.id.empty() ? "CONNECTING" : stale ? "SIGNAL LOST" : game.mode;
  px::text(233 - px::text_width(mode.c_str()), 6, mode.c_str(), hex(teal));
  if (game.id.empty()) {
    board(52, 51, 17, false);
    px::text_center(120, 218, "WAITING FOR OGS", hex(muted));
    px::present();
    return;
  }
  std::string pos = game.last < 0 ? (game.ply ? "PASS" : "START")
                                  : std::string(1, "ABCDEFGHJ"[game.last % 9]) + std::to_string(9 - game.last / 9);
  if (view < 2) {
    board(44, 32, 19, view == 1);
    for (int i = 0; i < 9; i++) {
      char rank[2] = {char('9' - i), 0};
      px::text(20, 29 + i * 19, rank, hex(muted));
    }
    label(5, 211, game.black, 17, ivory);
    label(132, 211, game.white, 17, ivory);
    label(5, 224, "B / " + std::to_string(game.cb) + " CAP", 17, muted);
    label(132, 224, "W / " + std::to_string(game.cw) + " CAP", 17, muted);
    auto sub = view == 1             ? std::string("1 ATARI   2 LIBERTIES")
               : game.result.empty() ? "MOVE " + std::to_string(game.ply) + "   " + pos
                                     : game.result;
    px::text_center(120, 198, sub.c_str(), hex(gold));
  } else {
    board(18, 42, 12, false);
    label(132, 34, "MOVE " + std::to_string(game.ply), 17, gold);
    label(132, 51,
          game.result.empty() ? (game.phase == "stone removal" ? "SCORING"
                                 : game.next == 1              ? "BLACK TO PLAY"
                                                               : "WHITE TO PLAY")
                              : game.result,
          17, ivory);
    label(132, 76, game.rules, 17, muted);
    label(132, 90, "KOMI " + game.komi, 17, muted);
    label(132, 114, "CAPTURES", 14, muted);
    label(132, 128, "B " + std::to_string(game.cb) + "  W " + std::to_string(game.cw), 17, ivory);
    px::hline(8, 154, 224, hex(0x47604e));
    label(8, 165, game.black, 18, ivory);
    label(129, 165, game.white, 17, ivory);
    label(8, 188, "RECENT MOVES", 25, muted);
    label(8, 202, game.recent, 37, gold);
    label(8, 222, "OGS " + game.id, 36, muted);
  }
  px::present();
}
} // namespace gotv
