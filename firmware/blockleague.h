// Autonomous Tetris. The planner only considers rotation/movement paths it can perform.
#pragma once
#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"
#include "esphome/core/preferences.h"
#ifdef ESP_PLATFORM
#include "esp_random.h"
#endif
#include <array>
#include <cstdio>

namespace blockleague {
constexpr int W = 10, H = 20;
constexpr uint32_t MAGIC = 0x45545201;
constexpr char PIECES[] = "IJLOSTZ";
constexpr uint16_t START[] = {0x00f0, 0x0071, 0x0074, 0x0066, 0x0036, 0x0072, 0x0063};
constexpr uint32_t COLORS[] = {0x58cadc, 0x6589e0, 0xf8a16b, 0xf7d36e, 0x82d78a, 0xb794df, 0xeb7889};
struct Cell {
  int8_t x, y;
};
inline Cell shapes[7][4][4]{};
using Board = std::array<std::array<uint8_t, W>, H>;
struct Event {
  uint32_t piece;
  uint8_t id, clears, height;
};
struct Run {
  uint32_t id, points, lines;
};
enum Phase : uint8_t { FALLING, CLEARING, OVER };
struct Game {
  uint32_t magic, run, points, lines, locks, best, rng, full;
  Board board;
  uint8_t bag[7], bag_at, queue[3], id, rotation, target_r, phase, pace, guide, flash;
  int8_t x, y, target_x;
  Event events[6];
  Run past[3];
};
inline Game g{};
inline esphome::ESPPreferenceObject pref;
inline uint32_t due = 0, saved = 0;
inline bool dirty = true;
inline int page = 0;
inline void geometry() {
  for (int id = 0; id < 7; id++) {
    int count = 0;
    for (int y = 0; y < 4; y++)
      for (int x = 0; x < 4; x++)
        if (START[id] & (1 << (4 * y + x))) {
          int xx = x, yy = y;
          for (int r = 0; r < 4; r++) {
            shapes[id][r][count] = {int8_t(xx), int8_t(yy)};
            if (id != 3) {
              int nx = (id == 0 ? 3 : 2) - yy;
              yy = xx;
              xx = nx;
            }
          }
          ++count;
        }
  }
}
inline int take() {
  if (g.bag_at >= 7) {
    for (int i = 0; i < 7; i++)
      g.bag[i] = i;
    for (int i = 6; i > 0; i--)
      std::swap(g.bag[i], g.bag[px::irange(0, i)]);
    g.bag_at = 0;
  }
  return g.bag[g.bag_at++];
}
inline bool fits(const Board &b, int id, int rot, int x, int y) {
  for (auto v : shapes[id][rot]) {
    int xx = x + v.x, yy = y + v.y;
    if (xx < 0 || xx >= W || yy >= H || (yy >= 0 && b[yy][xx]))
      return false;
  }
  return true;
}
inline int floor(const Board &b, int id, int rot, int x, int y) {
  while (fits(b, id, rot, x, y + 1))
    ++y;
  return y;
}
inline bool placed(Board &b, int id, int rot, int x, int y) {
  for (auto v : shapes[id][rot])
    if (y + v.y < 0)
      return false;
  for (auto v : shapes[id][rot])
    b[y + v.y][x + v.x] = id + 1;
  return true;
}
inline uint32_t full_rows(const Board &b) {
  uint32_t rows = 0;
  for (int y = 0; y < H; y++)
    if (std::all_of(b[y].begin(), b[y].end(), [](uint8_t c) { return c != 0; }))
      rows |= 1u << y;
  return rows;
}
inline int compress(Board &b, uint32_t rows) {
  int target = H - 1;
  for (int y = H - 1; y >= 0; y--)
    if (!(rows & (1u << y))) {
      if (target != y)
        b[target] = b[y];
      --target;
    }
  int n = target + 1;
  while (target >= 0)
    b[target--].fill(0);
  return n;
}
inline int columns(const Board &b, int *heights, int &holes) {
  int tallest = 0;
  holes = 0;
  for (int x = 0; x < W; x++) {
    int top = 0;
    while (top < H && !b[top][x])
      ++top;
    heights[x] = H - top;
    tallest = std::max(tallest, H - top);
    for (int y = top + 1; y < H; y++)
      holes += !b[y][x];
  }
  return tallest;
}
inline int cost(const Board &b, int clears) {
  int h[W], holes, top = columns(b, h, holes), rough = 0, total = 0, wells = 0;
  for (int x = 0; x < W; x++) {
    total += h[x];
    if (x)
      rough += abs(h[x] - h[x - 1]);
    int lip = std::min(x ? h[x - 1] : H, x + 1 < W ? h[x + 1] : H);
    if (lip > h[x] + 2)
      wells += lip - h[x] - 2;
  }
  static const int reward[] = {0, 9, 26, 52, 110};
  return holes * 79 + rough * 5 + total * 2 + top * 4 + wells * 3 + std::max(0, top - 12) * 12 - reward[clears];
}
struct Move {
  int x = 0, r = 0, y = 0, score = 1000000;
};
template <class F> inline void placements(const Board &b, int id, F accept) {
  constexpr int sx = 3, sy = -1;
  for (int r = 0; r < (id == 3 ? 1 : 4); r++) {
    // Each rotation happens at spawn before horizontal travel.
    if (!fits(b, id, r, sx, sy))
      break;
    int left = sx, right = sx;
    while (fits(b, id, r, left - 1, sy))
      --left;
    while (fits(b, id, r, right + 1, sy))
      ++right;
    for (int x = left; x <= right; x++) {
      int y = floor(b, id, r, x, sy);
      Board state = b;
      if (!placed(state, id, r, x, y))
        continue;
      int n = compress(state, full_rows(state));
      accept(Move{x, r, y, cost(state, n)}, state);
    }
  }
}
inline bool plan() {
  Move shortlist[3]{};
  placements(g.board, g.id, [&](const Move &m, const Board &) {
    for (int k = 0; k < 3; k++)
      if (m.score < shortlist[k].score) {
        for (int j = 2; j > k; j--)
          shortlist[j] = shortlist[j - 1];
        shortlist[k] = m;
        break;
      }
  });
  int best = INT32_MAX;
  for (auto m : shortlist) {
    if (m.score == 1000000)
      continue;
    Board b = g.board;
    placed(b, g.id, m.r, m.x, m.y);
    compress(b, full_rows(b));
    int next = 1000000;
    placements(b, g.queue[0], [&](const Move &v, const Board &) { next = std::min(next, v.score); });
    int combined = m.score * 2 + next * 3;
    if (combined < best) {
      best = combined;
      g.target_x = m.x;
      g.target_r = m.r;
    }
  }
  return best != INT32_MAX;
}
inline int level() { return 1 + g.lines / 10; }
inline void spawn() {
  g.id = g.queue[0];
  g.queue[0] = g.queue[1];
  g.queue[1] = g.queue[2];
  g.queue[2] = take();
  g.x = 3;
  g.y = -1;
  g.rotation = 0;
  g.phase = FALLING;
  if (!plan()) {
    g.phase = OVER;
    g.flash = 10;
    for (int i = 2; i > 0; i--)
      g.past[i] = g.past[i - 1];
    g.past[0] = {g.run, g.points, g.lines};
    g.best = std::max(g.best, g.points);
  }
}
inline void new_run() {
  ++g.run;
  for (auto &row : g.board)
    row.fill(0);
  g.points = g.lines = g.locks = g.full = 0;
  for (auto &e : g.events)
    e = {};
  g.bag_at = 7;
  for (auto &v : g.queue)
    v = take();
  spawn();
}
inline void award() {
  int clears = compress(g.board, g.full);
  static const int points[] = {0, 100, 300, 500, 800};
  g.points += points[clears] * level();
  g.lines += clears;
  g.best = std::max(g.best, g.points);
  int h[W], holes, top = columns(g.board, h, holes);
  for (int i = 5; i > 0; i--)
    g.events[i] = g.events[i - 1];
  g.events[0] = {++g.locks, g.id, uint8_t(clears), uint8_t(top)};
  g.full = 0;
  spawn();
}
inline void tick() {
  if (g.phase == OVER) {
    if (--g.flash == 0)
      new_run();
    return;
  }
  if (g.phase == CLEARING) {
    if (--g.flash == 0)
      award();
    return;
  }
  if (g.rotation != g.target_r) {
    g.rotation = (g.rotation + 1) % 4;
    return;
  }
  if (g.x != g.target_x) {
    g.x += g.x < g.target_x ? 1 : -1;
    return;
  }
  int steps = 1 + std::min(2, level() / 3);
  while (steps-- && fits(g.board, g.id, g.rotation, g.x, g.y + 1))
    ++g.y;
  if (fits(g.board, g.id, g.rotation, g.x, g.y + 1))
    return;
  placed(g.board, g.id, g.rotation, g.x, g.y);
  g.full = full_rows(g.board);
  if (g.full) {
    g.phase = CLEARING;
    g.flash = 4;
  } else
    award();
}
constexpr uint32_t BG = 0x171823, PANEL = 0x1e2030, LINE = 0x353650, INK = 0xf6f0dc, MUTED = 0xa2a3ba,
                   ACCENT = 0x90e6d3;
inline uint16_t c(uint32_t v) { return px::hex(v); }
inline void text(int x, int y, const std::string &s, uint32_t col, int sz = 1) {
  px::text(x, y, s.c_str(), c(col), sz);
}
inline void center(int x, int y, const std::string &s, uint32_t col, int sz = 1) {
  px::text_center(x, y, s.c_str(), c(col), sz);
}
inline void tile(int x, int y, int size, int id) {
  uint16_t col = c(COLORS[id]), light = px::mix(col, c(0xffffff), .46f), shade = px::mix(col, c(BG), .50f);
  px::rect(x, y, size - 1, size - 1, col);
  px::hline(x, y, size - 1, light);
  px::vline(x, y, size - 1, light);
  px::hline(x + 1, y + size - 2, size - 2, shade);
  px::vline(x + size - 2, y + 1, size - 2, shade);
}
inline void preview(int x, int y, int id, int scale) {
  int minx = 3, miny = 3, maxx = 0, maxy = 0;
  for (auto v : shapes[id][0]) {
    minx = std::min<int>(minx, v.x);
    miny = std::min<int>(miny, v.y);
    maxx = std::max<int>(maxx, v.x);
    maxy = std::max<int>(maxy, v.y);
  }
  int xx = x - (maxx - minx + 1) * scale / 2, yy = y - (maxy - miny + 1) * scale / 2;
  for (auto v : shapes[id][0])
    tile(xx + (v.x - minx) * scale, yy + (v.y - miny) * scale, scale, id);
}
inline void board() {
  constexpr int ox = 11, oy = 28, cell = 9;
  px::rect(ox - 2, oy - 2, 94, 184, c(LINE));
  px::rect(ox, oy, 90, 180, c(0x111521));
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int xx = ox + x * cell, yy = oy + y * cell;
      if (g.board[y][x]) {
        if ((g.full & (1u << y)) && g.flash % 2)
          px::rect(xx, yy, 8, 8, c(INK));
        else
          tile(xx, yy, cell, g.board[y][x] - 1);
      } else
        px::put(xx + 8, yy + 8, c(0x363749));
    }
  if (g.phase == FALLING) {
    if (g.guide) {
      int gy = floor(g.board, g.id, g.target_r, g.target_x, -1);
      for (auto v : shapes[g.id][g.target_r]) {
        int xx = ox + (g.target_x + v.x) * cell, yy = oy + (gy + v.y) * cell;
        if (yy < oy)
          continue;
        uint16_t edge = px::mix(c(COLORS[g.id]), c(BG), .49f);
        px::hline(xx, yy, 8, edge);
        px::hline(xx, yy + 7, 8, edge);
        px::vline(xx, yy, 8, edge);
        px::vline(xx + 7, yy, 8, edge);
      }
    }
    for (auto v : shapes[g.id][g.rotation])
      if (g.y + v.y >= 0)
        tile(ox + (g.x + v.x) * cell, oy + (g.y + v.y) * cell, cell, g.id);
  }
  text(115, 30, "NEXT", MUTED);
  px::rect(114, 43, 114, 32, c(PANEL));
  for (int i = 0; i < 3; i++)
    preview(134 + i * 36, 59, g.queue[i], i == 0 ? 6 : 5);
  text(115, 88, "SCORE", MUTED);
  text(115, 102, std::to_string(g.points), INK, g.points < 100000000u ? 2 : 1);
  px::hline(114, 124, 114, c(LINE));
  text(115, 136, "LINES", MUTED);
  text(178, 136, "LEVEL", MUTED);
  text(115, 149, std::to_string(g.lines), INK, g.lines < 1000 ? 2 : 1);
  text(178, 149, std::to_string(level()), INK, level() < 1000 ? 2 : 1);
  px::hline(114, 173, 114, c(LINE));
  if (g.phase == OVER)
    text(115, 184, "TOP OUT", COLORS[6]);
  else if (g.phase == CLEARING)
    text(115, 184, "LINE CLEAR", ACCENT);
  else
    text(115, 184, "PIECE " + std::to_string(g.locks + 1), MUTED);
  if (g.events[0].clears)
    text(115, 199, std::to_string(g.events[0].clears) + " CLEARED", ACCENT);
}
inline void records() {
  text(10, 31, "BEST SCORE", MUTED);
  text(112, 29, std::to_string(g.best), ACCENT, 2);
  px::hline(10, 51, 220, c(LINE));
  text(11, 61, "RECENT PIECES", MUTED);
  text(136, 61, "LINES", MUTED);
  text(191, 61, "HEIGHT", MUTED);
  for (int i = 0; i < 4; i++) {
    const auto &v = g.events[i];
    if (!v.piece)
      break;
    int y = 75 + i * 18;
    preview(20, y + 4, v.id, 3);
    text(38, y, std::string(1, PIECES[v.id]) + "  " + std::to_string(v.piece), INK);
    text(142, y, std::to_string(v.clears), v.clears ? ACCENT : MUTED);
    text(199, y, std::to_string(v.height), INK);
  }
  px::hline(10, 149, 220, c(LINE));
  text(11, 158, "RUN", MUTED);
  text(90, 158, "SCORE", MUTED);
  text(183, 158, "LINES", MUTED);
  for (int i = 0; i < 3; i++) {
    const auto &r = g.past[i];
    if (!r.id)
      break;
    int y = 174 + i * 13;
    text(11, y, std::to_string(r.id), INK);
    text(90, y, std::to_string(r.points), INK);
    text(183, y, std::to_string(r.lines), INK);
  }
  if (!g.past[0].id)
    text(11, 178, "FIRST RUN IN PLAY", MUTED);
}
inline const char *speed[] = {"SLOW", "NORMAL", "FAST"};
inline void options() {
  text(12, 43, "PACE", MUTED);
  text(12, 59, speed[g.pace], INK, 2);
  px::hline(10, 89, 220, c(LINE));
  text(12, 105, "LANDING OUTLINE", MUTED);
  text(12, 121, g.guide ? "ON" : "OFF", ACCENT, 2);
  px::hline(10, 150, 220, c(LINE));
  text(12, 171, "PIECE DRAW", MUTED);
  text(12, 187, "SEVEN-PIECE BAG", INK);
}
inline void draw() {
  px::fill(c(BG));
  text(9, 9, "ENDLESS TETRIS", INK);
  auto id = "RUN " + std::to_string(g.run);
  text(231 - px::text_width(id.c_str()), 9, id, MUTED);
  px::hline(9, 21, 222, c(LINE));
  if (page == 0)
    board();
  else if (page == 1)
    records();
  else
    options();
  static const char *tabs[] = {"WELL", "RECORDS", "SETUP"};
  for (int i = 0; i < 3; i++) {
    px::rect(i * 80, 216, 80, 24, c(PANEL));
    if (page == i)
      px::hline(i * 80 + 10, 216, 60, c(ACCENT));
    center(i * 80 + 40, 225, tabs[i], i == page ? ACCENT : MUTED);
  }
  px::present();
}
inline bool valid() {
  if (g.magic != MAGIC || !g.run || g.pace > 2 || g.guide > 1 || g.phase > OVER || g.bag_at > 7 || g.id > 6 ||
      g.rotation > 3 || g.target_r > 3 || g.full >= (1u << H))
    return false;
  for (auto &row : g.board)
    for (auto v : row)
      if (v > 7)
        return false;
  for (auto v : g.queue)
    if (v > 6)
      return false;
  for (auto v : g.bag)
    if (v > 6)
      return false;
  for (auto &e : g.events)
    if (e.piece && e.id > 6)
      return false;
  if (g.phase == FALLING) {
    if (g.x < -3 || g.x >= W || g.y < -1 || g.y >= H || g.target_x < -3 || g.target_x >= W)
      return false;
    return fits(g.board, g.id, g.rotation, g.x, g.y) && fits(g.board, g.id, g.target_r, g.target_x, -1);
  }
  return g.flash > 0;
}
inline void init() {
  geometry();
  pref = esphome::global_preferences->make_preference<Game>(MAGIC);
  if (!pref.load(&g) || !valid()) {
    g = {};
    g.magic = MAGIC;
    g.pace = 1;
    g.guide = 1;
#ifdef ESP_PLATFORM
    px::rng_state = esp_random() | 1;
#endif
    new_run();
  } else
    px::rng_state = g.rng | 1;
  saved = esphome::millis();
  due = saved + 300;
}
inline void frame() {
  if (!px::buf || !px::prev)
    return;
  auto e = px::poll();
  uint32_t t = esphome::millis();
  if (e == px::TAP) {
    if (px::event_y >= 216)
      page = std::min(2, px::event_x / 80);
    else if (page == 2 && px::event_y >= 27 && px::event_y < 90)
      g.pace = (g.pace + 1) % 3;
    else if (page == 2 && px::event_y >= 90 && px::event_y < 151)
      g.guide = !g.guide;
    dirty = true;
  } else if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    page = (page + (e == px::SWIPE_LEFT ? 1 : 2)) % 3;
    dirty = true;
  }
  if (int32_t(t - due) >= 0) {
    tick();
    static const int timing[] = {310, 180, 100};
    due = t + (g.phase == OVER ? 350 : timing[g.pace]);
    dirty = true;
  }
  if (t - saved >= 300000) {
    g.rng = px::rng_state;
    pref.save(&g);
    saved = t;
  }
  if (dirty) {
    draw();
    dirty = false;
  }
}
} // namespace blockleague
