// Autonomous four-handed fixed-limit Texas hold'em. Betting units are 10 / 20.
#pragma once
#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"
#include "esphome/core/preferences.h"
#include <array>
#include <cstdio>
#ifdef ESP_PLATFORM
#include "esp_random.h"
#endif

namespace pokerroom {
constexpr int N = 4, SM = 5, BIG = 10, BUYIN = 500;
constexpr uint32_t MAGIC = 0x504B5201;
constexpr char NAMES[N][6] = {"RUE", "FELIX", "MINA", "OTTO"};
constexpr const char *RANKS[] = {"HIGH CARD", "PAIR",       "TWO PAIR", "TRIPS",          "STRAIGHT",
                                 "FLUSH",     "FULL HOUSE", "QUADS",    "STRAIGHT FLUSH", "BY FOLD"};
constexpr const char *STREETS[] = {"PREFLOP", "FLOP", "TURN", "RIVER", "SHOWDOWN"};
enum Action : uint8_t { QUIET, SMALL_BLIND, BIG_BLIND, CHECK, CALL, BET, RAISE, FOLD, ALL_IN };
constexpr const char *ACTIONS[] = {"",    "SMALL BLIND", "BIG BLIND", "CHECK", "CALL",
                                   "BET", "RAISE",       "FOLD",      "ALL IN"};
struct Seat {
  int32_t chips, paid, wager;
  uint8_t cards[2], action;
  bool folded;
};
struct Result {
  uint32_t hand;
  int32_t pot;
  uint8_t winners, rank;
};
struct Game {
  uint32_t magic, hand, rng;
  Seat seats[N];
  Result history[6];
  uint8_t deck[52], board[5], drawn, board_n, button, street, pending, actor, bets, pace, reveal;
  int32_t price;
};
inline Game g{};
inline esphome::ESPPreferenceObject preference;
inline uint32_t due = 0, saved = 0;
inline int page = 0;
inline bool redraw = true;
inline uint32_t score(int category, const int *ranks, int n) {
  uint32_t value = uint32_t(category) << 20;
  for (int i = 0; i < n; i++)
    value |= uint32_t(ranks[i]) << (16 - 4 * i);
  return value;
}
inline int straight(const int *counts) {
  int run = 0;
  for (int r = 14; r >= 1; r--) {
    run = counts[r == 1 ? 14 : r] ? run + 1 : 0;
    if (run == 5)
      return r + 4;
  }
  return 0;
}
// The score includes every kicker, so the same best five cards always tie.
inline uint32_t evaluate(const uint8_t *cards, int n) {
  int ranks[15]{}, suits[4][15]{}, suited[4]{};
  for (int i = 0; i < n; i++) {
    int r = 2 + cards[i] % 13, s = cards[i] / 13;
    ranks[r]++;
    suits[s][r]++;
    suited[s]++;
  }
  int flush = -1, four = 0, three = 0, pairs[3]{}, np = 0, out[5]{}, length = 0;
  for (int s = 0; s < 4; s++)
    if (suited[s] >= 5)
      flush = s;
  if (flush >= 0 && (out[0] = straight(suits[flush])))
    return score(8, out, 1);
  for (int r = 14; r >= 2; r--) {
    if (ranks[r] == 4)
      four = r;
    else if (ranks[r] == 3 && !three)
      three = r;
    else if (ranks[r] >= 2 && np < 3)
      pairs[np++] = r;
  }
  if (four) {
    out[0] = four;
    for (int r = 14; r >= 2; r--)
      if (r != four && ranks[r]) {
        out[1] = r;
        break;
      }
    return score(7, out, 2);
  }
  if (three && np) {
    out[0] = three;
    out[1] = pairs[0];
    return score(6, out, 2);
  }
  if (flush >= 0) {
    for (int r = 14; r >= 2 && length < 5; r--)
      if (suits[flush][r])
        out[length++] = r;
    return score(5, out, length);
  }
  if ((out[0] = straight(ranks)))
    return score(4, out, 1);
  int cat = three ? 3 : np >= 2 ? 2 : np ? 1 : 0;
  if (three)
    out[length++] = three;
  else
    for (int i = 0; i < std::min(np, 2); i++)
      out[length++] = pairs[i];
  for (int r = 14; r >= 2 && length < (cat == 2 ? 3 : cat == 1 ? 4 : cat == 3 ? 3 : 5); r--) {
    if (ranks[r] && r != three && !(np && r == pairs[0]) && !(np >= 2 && r == pairs[1]))
      out[length++] = r;
  }
  return score(cat, out, length);
}
inline uint32_t strength(int i) {
  uint8_t cards[7]{g.seats[i].cards[0], g.seats[i].cards[1]};
  std::copy(g.board, g.board + g.board_n, cards + 2);
  return evaluate(cards, 2 + g.board_n);
}
inline int live() {
  int n = 0;
  for (auto &s : g.seats)
    n += !s.folded;
  return n;
}
inline int active_mask() {
  int mask = 0;
  for (int i = 0; i < N; i++)
    if (!g.seats[i].folded && g.seats[i].chips)
      mask |= 1 << i;
  return mask;
}
inline int next(int from, int mask) {
  for (int step = 1; step <= N; step++)
    if (mask & (1 << ((from + step) % N)))
      return (from + step) % N;
  return 0;
}
inline int pot() {
  int total = 0;
  for (auto &s : g.seats)
    total += s.paid;
  return total;
}
inline void pay(int i, int amount, Action a) {
  auto &s = g.seats[i];
  amount = std::min<int>(s.chips, amount);
  s.chips -= amount;
  s.paid += amount;
  s.wager += amount;
  s.action = s.chips ? a : ALL_IN;
}
inline void settle() {
  // Return an uncalled excess before forming pots from distinct contribution levels.
  int biggest = 0, second = 0, owner = 0;
  for (int i = 0; i < N; i++) {
    int p = g.seats[i].paid;
    if (p > biggest) {
      second = biggest;
      biggest = p;
      owner = i;
    } else
      second = std::max(second, p);
  }
  g.seats[owner].chips += biggest - second;
  g.seats[owner].paid -= biggest - second;
  uint32_t ranks[N]{};
  bool showdown = live() > 1;
  for (int i = 0; i < N; i++)
    if (!g.seats[i].folded && showdown)
      ranks[i] = strength(i);
  int previous = 0, paid_to = 0, best_rank = 9, total = pot();
  while (true) {
    int level = INT32_MAX;
    for (auto &s : g.seats)
      if (s.paid > previous)
        level = std::min<int>(level, s.paid);
    if (level == INT32_MAX)
      break;
    uint32_t best = 0;
    int winners = 0, count = 0, chips = 0;
    for (int i = 0; i < N; i++) {
      const auto &s = g.seats[i];
      if (s.paid < level)
        continue;
      chips += level - previous;
      if (s.folded)
        continue;
      if (!winners || ranks[i] > best) {
        best = ranks[i];
        winners = 0;
        count = 0;
      }
      if (ranks[i] == best) {
        winners |= 1 << i;
        count++;
      }
    }
    if (count) {
      int odd = chips % count;
      for (int k = 1; k <= N; k++) {
        int i = (g.button + k) % N;
        if (winners & (1 << i)) {
          g.seats[i].chips += chips / count + (odd > 0);
          if (odd > 0)
            odd--;
        }
      }
      if (!previous && showdown)
        best_rank = best >> 20;
      paid_to |= winners;
    }
    previous = level;
  }
  for (int i = 5; i; i--)
    g.history[i] = g.history[i - 1];
  g.history[0] = {g.hand, total, uint8_t(paid_to), uint8_t(best_rank)};
  g.street = 4;
  g.pending = 0;
}
inline void deal() {
  g.hand++;
  g.button = (g.button + 1) % N;
  g.street = 0;
  g.drawn = g.board_n = 0;
  for (int i = 0; i < 52; i++)
    g.deck[i] = i;
  for (int i = 51; i; i--)
    std::swap(g.deck[i], g.deck[px::irange(0, i)]);
  for (auto &s : g.seats) {
    if (s.chips < BIG)
      s.chips = BUYIN;
    s.paid = s.wager = 0;
    s.folded = false;
    s.action = QUIET;
  }
  for (int pass = 0; pass < 2; pass++)
    for (int j = 1; j <= N; j++)
      g.seats[(g.button + j) % N].cards[pass] = g.deck[g.drawn++];
  pay((g.button + 1) % N, SM, SMALL_BLIND);
  pay((g.button + 2) % N, BIG, BIG_BLIND);
  g.price = BIG;
  g.bets = 1;
  g.pending = active_mask();
  g.actor = next((g.button + 2) % N, g.pending);
}
inline void street() {
  if (g.street == 3) {
    settle();
    return;
  }
  ++g.street;
  ++g.drawn; // burn a card before each board street
  int take = g.street == 1 ? 3 : 1;
  while (take--)
    g.board[g.board_n++] = g.deck[g.drawn++];
  for (auto &s : g.seats) {
    s.wager = 0;
    if (!s.folded && s.chips)
      s.action = QUIET;
  }
  g.price = g.bets = 0;
  g.pending = active_mask();
  g.actor = next(g.button, g.pending);
}
inline float confidence(int i) {
  auto &s = g.seats[i];
  int a = s.cards[0] % 13 + 2, b = s.cards[1] % 13 + 2;
  if (!g.board_n)
    return (a + b) / 43.0f + (a == b ? .33f : 0) + (s.cards[0] / 13 == s.cards[1] / 13 ? .09f : 0) +
           (abs(a - b) <= 2 ? .05f : 0);
  uint32_t rank = strength(i);
  return .19f + .17f * (rank >> 20) + .013f * ((rank >> 16) & 15);
}
inline void tick() {
  if (g.street == 4) {
    deal();
    return;
  }
  if (live() == 1) {
    settle();
    return;
  }
  int active = active_mask();
  g.pending &= active;
  if (g.pending && !(active & (active - 1)) && g.seats[next(0, active)].wager >= g.price)
    g.pending = 0;
  if (!g.pending) {
    street();
    return;
  }
  int i = g.actor;
  if (!(g.pending & (1 << i)))
    i = next(i, g.pending);
  auto &s = g.seats[i];
  int call = g.price - s.wager, unit = g.street < 2 ? BIG : 2 * BIG;
  float nerve = confidence(i) + px::frange(-.30f, .30f) + (i - 1.5f) * .035f;
  g.pending &= ~(1 << i);
  if (call && nerve < .29f + g.bets * .035f) {
    s.folded = true;
    s.action = FOLD;
  } else if (g.bets < 4 && (active & ~(1 << i)) && s.chips >= call + unit &&
             (nerve > .70f || px::frand() < .055f)) {
    pay(i, call + unit, g.price ? RAISE : BET);
    g.price = s.wager;
    ++g.bets;
    g.pending = active_mask() & ~(1 << i);
  } else if (call)
    pay(i, call, CALL);
  else
    s.action = CHECK;
  g.actor = next(i, g.pending);
}
// Felt, rail and cards are drawn at 240 square and doubled by the panel.
constexpr uint32_t WOOD = 0x211b24, DARK = 0x14171c, FELT = 0x155244, EDGE = 0x326c59, CREAM = 0xffefd3,
                   GOLD = 0xf5c477, MUTE = 0xb6baae;
inline uint16_t c(uint32_t rgb) { return px::hex(rgb); }
inline void text(int x, int y, const std::string &s, uint32_t color, int zoom = 1) {
  px::text(x, y, s.c_str(), c(color), zoom);
}
inline void center(int x, int y, const std::string &s, uint32_t color, int zoom = 1) {
  px::text_center(x, y, s.c_str(), c(color), zoom);
}
inline void suit(int x, int y, int s, uint16_t color) {
  if (s == 0) {
    px::disc(x - 2, y, 2, color);
    px::disc(x + 2, y, 2, color);
    px::disc(x, y - 3, 2, color);
    px::rect(x - 1, y, 3, 5, color);
  } else if (s == 1) {
    for (int k = -4; k <= 4; k++)
      px::hline(x - (4 - abs(k)), y + k, 2 * (4 - abs(k)) + 1, color);
  } else if (s == 2) {
    px::disc(x - 2, y - 2, 2, color);
    px::disc(x + 2, y - 2, 2, color);
    for (int k = 0; k < 4; k++)
      px::hline(x - 3 + k, y + k, 7 - 2 * k, color);
  } else {
    for (int k = 0; k < 5; k++)
      px::hline(x - k, y - 4 + k, 2 * k + 1, color);
    px::disc(x - 2, y + 1, 2, color);
    px::disc(x + 2, y + 1, 2, color);
    px::rect(x - 1, y + 1, 3, 4, color);
  }
}
inline void card(int x, int y, int value, bool small, bool back) {
  int w = small ? 15 : 20, h = small ? 20 : 28;
  px::rect(x + 1, y + 1, w, h, c(0x112b26));
  px::rect(x, y, w, h, c(CREAM));
  if (back) {
    px::rect(x + 1, y + 1, w - 2, h - 2, c(0x704946));
    for (int yy = 3; yy < h - 2; yy += 3)
      for (int xx = 2 + (yy % 2); xx < w - 2; xx += 3)
        px::put(x + xx, y + yy, c(0xc98e70));
    return;
  }
  static const char *rank[] = {"2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K", "A"};
  int s = value / 13;
  uint32_t ink = s == 1 || s == 2 ? 0xa43537 : 0x252b30;
  text(x + 2, y + 2, rank[value % 13], ink);
  suit(x + w / 2, y + h - 7, s, c(ink));
}
inline std::string winners(int mask) {
  std::string s;
  for (int i = 0; i < N; i++)
    if (mask & (1 << i)) {
      if (!s.empty())
        s += "/";
      s += NAMES[i];
    }
  return s;
}
inline void table() {
  for (int y = 36; y < 170; y++) {
    float t = (y - 103) / 67.f;
    int width = int(118 * sqrtf(std::max(0.f, 1 - t * t)));
    px::hline(120 - width, y, 2 * width, c(0x704741));
    if (width > 7)
      px::hline(126 - width, y, 2 * width - 12, c((y % 7 == 0) ? 0x175447 : FELT));
    if (width > 12) {
      px::put(130 - width, y, c(EDGE));
      px::put(109 + width, y, c(EDGE));
    }
  }
  const int xs[N] = {7, 130, 130, 7}, ys[N] = {28, 28, 145, 145};
  for (int i = 0; i < N; i++) {
    int x = xs[i], y = ys[i];
    const auto &s = g.seats[i];
    bool turn = g.street < 4 && (g.pending & (1 << i)) && g.actor == i;
    px::rect(x, y, 103, 34, c(s.folded ? 0x232b2a : 0x293d39));
    px::vline(x, y, 34, c(turn ? GOLD : s.folded ? 0x504941 : EDGE));
    text(x + 4, y + 3, NAMES[i], s.folded ? MUTE : CREAM);
    if (g.button == i) {
      px::disc(x + 48, y + 7, 5, c(CREAM));
      text(x + 46, y + 4, "D", DARK);
    }
    text(x + 4, y + 15, std::to_string(s.chips), GOLD);
    text(x + 4, y + 25, ACTIONS[s.action], MUTE);
    bool back = s.folded || (!g.reveal && !(g.street == 4 && live() > 1));
    card(x + 68, y + 5, s.cards[0], true, back);
    card(x + 85, y + 5, s.cards[1], true, back);
  }
  center(120, 74, STREETS[g.street], 0xb9d1be);
  for (int i = 0; i < 5; i++) {
    int x = 63 + i * 24;
    if (i < g.board_n)
      card(x, 89, g.board[i], false, false);
    else {
      px::rect(x, 89, 20, 28, c(EDGE));
      px::rect(x + 1, 90, 18, 26, c(FELT));
    }
  }
  center(120, 126, "POT " + std::to_string(g.street == 4 ? g.history[0].pot : pot()), CREAM);
  px::hline(8, 187, 224, c(0x473e3e));
  if (g.street == 4) {
    const auto &r = g.history[0];
    center(120, 193, winners(r.winners) + "  " + std::to_string(r.pot), GOLD);
    center(120, 206, RANKS[r.rank], MUTE);
  } else if (g.pending) {
    center(120, 198, std::string(NAMES[g.actor]) + " TO ACT", CREAM);
  } else
    center(120, 198, live() == 1 || g.street == 3 ? "POT AWARD" : "NEXT STREET", MUTE);
}
inline void history() {
  text(9, 34, "HAND", MUTE);
  text(54, 34, "PAYOUT", MUTE);
  text(174, 34, "POT", MUTE);
  for (int i = 0; i < 6; i++) {
    const auto &r = g.history[i];
    if (!r.hand)
      break;
    int y = 51 + i * 26;
    px::hline(9, y - 5, 222, c(0x433c39));
    text(9, y, std::to_string(r.hand), MUTE);
    text(54, y, winners(r.winners), CREAM);
    text(54, y + 10, RANKS[r.rank], MUTE);
    text(174, y, std::to_string(r.pot), GOLD);
  }
  if (!g.history[0].hand)
    text(10, 62, "FIRST HAND IN PLAY", CREAM);
}
inline const char *paces[] = {"SLOW", "NORMAL", "FAST"};
inline void options() {
  text(12, 42, "BETTING", MUTE);
  text(12, 57, "10 / 20 FIXED LIMIT", CREAM);
  text(12, 81, "BLINDS", MUTE);
  text(12, 96, "5 / 10", CREAM);
  px::hline(10, 119, 220, c(0x433c39));
  text(12, 132, "POCKET CARDS", CREAM);
  text(128, 132, g.reveal ? "FACE UP" : "SHOWDOWN", GOLD);
  px::hline(10, 152, 220, c(0x433c39));
  text(12, 166, "PACE", CREAM);
  text(128, 166, paces[g.pace], GOLD);
  px::hline(10, 186, 220, c(0x433c39));
}
inline void draw() {
  px::fill(c(WOOD));
  text(8, 9, "POKER ROOM", CREAM, 2);
  auto hand = "HAND " + std::to_string(g.hand);
  text(232 - px::text_width(hand.c_str()), 13, hand, MUTE);
  if (page == 0)
    table();
  else if (page == 1)
    history();
  else
    options();
  static const char *tabs[] = {"TABLE", "HANDS", "SETUP"};
  for (int i = 0; i < 3; i++) {
    px::rect(80 * i, 218, 80, 22, c(DARK));
    if (i == page)
      px::hline(80 * i + 8, 218, 64, c(GOLD));
    center(40 + i * 80, 226, tabs[i], i == page ? GOLD : MUTE);
  }
  px::present();
}
inline bool valid() {
  if (g.magic != MAGIC || !g.hand || g.actor >= N || g.button >= N || g.street > 4 || g.board_n > 5 ||
      g.drawn > 52 || g.pace > 2 || g.reveal > 1)
    return false;
  for (auto &s : g.seats)
    if (s.chips < 0 || s.paid < 0 || s.wager < 0 || s.action > ALL_IN || s.cards[0] >= 52 || s.cards[1] >= 52)
      return false;
  for (auto &r : g.history)
    if (r.hand && (r.rank > 9 || r.winners >= 16))
      return false;
  for (auto b : g.deck)
    if (b >= 52)
      return false;
  for (int i = 0; i < g.board_n; i++)
    if (g.board[i] >= 52)
      return false;
  return true;
}
inline void init() {
  preference = esphome::global_preferences->make_preference<Game>(MAGIC);
  if (!preference.load(&g) || !valid()) {
    g = {};
    g.magic = MAGIC;
    g.button = N - 1;
    g.pace = 1;
    g.reveal = 1;
#ifdef ESP_PLATFORM
    px::rng_state = esp_random() | 1;
#endif
    deal();
  } else
    px::rng_state = g.rng | 1;
  saved = esphome::millis();
  due = saved + 1700;
}
inline void frame() {
  if (!px::buf || !px::prev)
    return;
  auto e = px::poll();
  uint32_t t = esphome::millis();
  if (e == px::TAP) {
    if (px::event_y >= 216)
      page = std::min(2, px::event_x / 80);
    else if (page == 2 && px::event_y >= 119 && px::event_y < 153)
      g.reveal = !g.reveal;
    else if (page == 2 && px::event_y >= 153 && px::event_y < 187)
      g.pace = (g.pace + 1) % 3;
    redraw = true;
  } else if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    page = (page + (e == px::SWIPE_LEFT ? 1 : 2)) % 3;
    redraw = true;
  }
  if (int32_t(t - due) >= 0) {
    tick();
    static const int delay[] = {2400, 1350, 550};
    due = t + delay[g.pace] * (g.street == 4 ? 3 : 1);
    redraw = true;
  }
  if (t - saved >= 300000) {
    g.rng = px::rng_state;
    preference.save(&g);
    saved = t;
  }
  if (redraw) {
    draw();
    redraw = false;
  }
}
} // namespace pokerroom
