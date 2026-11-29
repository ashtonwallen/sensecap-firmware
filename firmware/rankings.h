// Rankings: what English Wikipedia read yesterday and what Hacker News is reading now. Swipe sideways:
//   WIKIPEDIA    yesterday's ten most-read articles with views and the move since the day before.
//                Tap one for its card: full title, short description, views, and a bar for each day of the week.
//   WEEK         the top eight of each of the last seven days as bars that trade places, six seconds a day.
//                Tap to pause.
//   HACKER NEWS  the front page's top ten: points, comments, age and site. Tap one for its card: points an hour
//                since it was posted and its rank at every two-minute check the PC has made.
//   POINTS       the top thirty as dots by age and points (log scale), sized by comments. Tap a dot for its card.
// Drawn at 240x240, shown at 2x through pixels.h (no LVGL). Only redrawn when something on screen changes.
// Data from companion/sensecap/rankings.py through set_rankings, one block per source:
//   wiki date day,day,..  | w rank title views prev_rank description v,v,v (week) days_in_top10
//   rd day label | rr day rank title views
//   hn samples | h rank title host by points comments age_min rank,rank,.. kind
#pragma once

#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace rankings {

static_assert(px::W == 240 && px::SCALE == 2, "rankings.h must be included before pixels.h");

static const int N = 240, ROW_Y = 20, ROW_H = 20, NHIST = 60;
enum { V_WIKI, V_RACE, V_HN, V_DOTS, NVIEW };

inline const uint16_t C_BG = px::hex(0x0b141b), C_PANEL = px::hex(0x15232d), C_RULE = px::hex(0x263844);
inline const uint16_t C_INK = px::hex(0xeef2ee), C_DIM = px::hex(0x9aabb0), C_FAINT = px::hex(0x5a6b74);
inline const uint16_t C_WIKI = px::hex(0x6fd0c0), C_HN = px::hex(0xf0a060), C_UP = px::hex(0x86dc9e);
inline const uint16_t C_DOWN = px::hex(0xe8907a), C_BAR = px::hex(0x2b4a52), C_TRACK = px::hex(0x16262e);
inline const uint16_t RACE[8] = {px::hex(0x6fd0c0), px::hex(0x86b8ef), px::hex(0xc59bd6), px::hex(0xf0c070),
                                 px::hex(0xe89a8a), px::hex(0x9ad48a), px::hex(0x7fc8e8), px::hex(0xd8b8a0)};

struct Article { std::string title, desc; int views = 0, prev = 0, in_top = 0; int week[7]; };
struct RaceRow { std::string title; int views = 0; };
struct RaceDay { std::string label; RaceRow rows[8]; int n = 0; };
struct Story {
  std::string title, host, by, kind;
  int points = 0, comments = 0, age = 0, nh = 0;
  uint8_t hist[NHIST];
};

inline std::vector<Article> wiki;
inline std::string wiki_date, week_days[7];
inline RaceDay race[7];
inline int nrace = 0, nweek = 0;
inline std::vector<Story> hn;
inline int hn_samples = 0;
inline uint32_t hn_rx = 0;

inline int view = V_WIKI, sel = -1, race_day = 0, last_minute = -1;
inline bool dirty = true, race_paused = false;
inline uint32_t race_ms = 0;

// ---- text -----------------------------------------------------------------------------------------------------
inline std::string fit(const std::string &s, int width, int scale = 1) {
  size_t limit = (size_t) std::max(0, (width + scale) / (6 * scale));
  if (s.size() <= limit) return s;
  return limit > 3 ? s.substr(0, limit - 3) + "..." : s.substr(0, limit);
}
inline void label(int x, int y, int width, const std::string &s, uint16_t c, int scale = 1) {
  px::text(x, y, fit(s, width, scale).c_str(), c, scale);
}
inline int label_r(int xr, int y, const std::string &s, uint16_t c, int scale = 1) {
  int x = xr - px::text_width(s.c_str(), scale);
  px::text(x, y, s.c_str(), c, scale);
  return x;
}
// Word wrap into at most max_lines lines of `chars`; the last line ends in "..." if the text does not fit.
inline int wrap(const std::string &s, int chars, std::string *out, int max_lines) {
  int n = 0;
  size_t p = 0;
  while (p < s.size() && n < max_lines) {
    while (p < s.size() && s[p] == ' ') p++;
    if (s.size() - p <= (size_t) chars) { out[n++] = s.substr(p); p = s.size(); break; }
    size_t cut = s.rfind(' ', p + chars);
    if (cut == std::string::npos || cut <= p) cut = p + chars;
    out[n++] = s.substr(p, cut - p);
    p = cut;
  }
  if (p < s.size() && n) out[n - 1] = fit(out[n - 1] + " " + s.substr(p), chars * 6 - 1);
  return n;
}
inline std::string compact(int v) {
  char b[16];
  if (v >= 1000000) snprintf(b, sizeof b, "%.2fM", v / 1e6);
  else if (v >= 10000) snprintf(b, sizeof b, "%dK", (v + 500) / 1000);
  else if (v >= 1000) snprintf(b, sizeof b, "%.1fK", v / 1e3);
  else snprintf(b, sizeof b, "%d", v);
  return b;
}
inline std::string with_commas(int v) {
  std::string s = std::to_string(v);
  for (int i = (int) s.size() - 3; i > 0; i -= 3) s.insert(i, ",");
  return s;
}
inline std::string ordinal(int n) {
  const char *suf = (n % 100 >= 11 && n % 100 <= 13) ? "TH" : n % 10 == 1 ? "ST" : n % 10 == 2 ? "ND" : n % 10 == 3 ? "RD" : "TH";
  return std::to_string(n) + suf;
}
inline std::string age_text(int minutes) {
  char b[24];
  if (minutes < 60) snprintf(b, sizeof b, "%d MIN", minutes);
  else if (minutes < 48 * 60) snprintf(b, sizeof b, "%d HR", minutes / 60);
  else snprintf(b, sizeof b, "%d DAYS", minutes / 1440);
  return b;
}
inline int story_age(const Story &s) { return s.age + (int) ((esphome::millis() - hn_rx) / 60000); }
inline uint16_t race_colour(const std::string &t) {
  uint32_t h = 2166136261u;
  for (char c : t) h = (h ^ (uint8_t) c) * 16777619u;
  return RACE[h % 8];
}
inline std::string short_date(const std::string &iso) {  // 2026-11-28 -> NOV 28
  static const char *const M[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
  if (iso.size() < 10) return iso;
  int m = std::max(1, std::min(12, atoi(iso.c_str() + 5)));
  return std::string(M[m - 1]) + " " + std::to_string(atoi(iso.c_str() + 8));
}

// ---- icons ----------------------------------------------------------------------------------------------------
inline void icon_book(int x, int y, uint16_t c) {
  static const char *const rows[] = {".aaa.aaa.", "abbbabbba", "abbbabbba", "abbbabbba", "abbbabbba", "aaaaaaaaa"};
  const uint16_t cols[] = {c, C_PANEL};
  px::sprite(x, y, rows, 6, "ab", cols);
}
inline void icon_up(int x, int y, uint16_t c) {  // the upvote arrow
  px::put(x + 2, y, c), px::hline(x + 1, y + 1, 3, c), px::hline(x, y + 2, 5, c);
}
inline void icon_talk(int x, int y, uint16_t c) {  // a speech bubble for comments
  px::hline(x + 1, y, 4, c), px::rect(x, y + 1, 6, 2, c), px::hline(x + 1, y + 3, 4, c), px::put(x + 1, y + 4, c);
}

// ---- receiving ------------------------------------------------------------------------------------------------
inline int ival(const std::string &s) { return atoi(s.c_str()); }
inline int csv(const std::string &s, int *out, int max) {
  int n = 0;
  size_t p = 0;
  while (n < max && p < s.size()) {
    size_t q = s.find(',', p);
    if (q == std::string::npos) q = s.size();
    out[n++] = q > p ? atoi(s.c_str() + p) : -1;
    p = q + 1;
  }
  return n;
}

inline void update(const std::string &data) {
  std::vector<Article> w;
  std::vector<Story> h;
  RaceDay rd[7];
  int nrd = 0, samples = 0, kind = 0;
  std::string date, days[7];
  int ndays = 0;
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    std::string line = data.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    pos = end == std::string::npos ? data.size() : end + 1;
    std::string f[10];
    int n = px::split(line, f, 10);
    if (f[0] == "wiki" && n >= 3) {
      kind = 1, date = f[1];
      size_t p = 0;
      ndays = 0;
      while (ndays < 7 && p <= f[2].size()) {
        size_t q = f[2].find(',', p);
        if (q == std::string::npos) q = f[2].size();
        days[ndays++] = f[2].substr(p, q - p);
        p = q + 1;
      }
    } else if (f[0] == "w" && n >= 8 && kind == 1 && w.size() < 10) {
      Article a;
      a.title = f[2], a.views = ival(f[3]), a.prev = ival(f[4]), a.desc = f[5], a.in_top = ival(f[7]);
      for (int &v : a.week) v = -1;
      csv(f[6], a.week, 7);
      w.push_back(a);
    } else if (f[0] == "rd" && n >= 3 && kind == 1) {
      int k = ival(f[1]);
      if (k >= 0 && k < 7) rd[k].label = f[2], rd[k].n = 0, nrd = std::max(nrd, k + 1);
    } else if (f[0] == "rr" && n >= 5 && kind == 1) {
      int k = ival(f[1]), r = ival(f[2]) - 1;
      if (k >= 0 && k < 7 && r >= 0 && r < 8) rd[k].rows[r] = {f[3], ival(f[4])}, rd[k].n = std::max(rd[k].n, r + 1);
    } else if (f[0] == "hn" && n >= 2) {
      kind = 2, samples = ival(f[1]);
    } else if (f[0] == "h" && n >= 10 && kind == 2 && h.size() < 30) {
      Story s;
      s.title = f[2], s.host = f[3], s.by = f[4], s.points = ival(f[5]), s.comments = ival(f[6]), s.age = ival(f[7]);
      s.kind = n >= 10 ? f[9] : "";
      int hist[NHIST];
      s.nh = csv(f[8], hist, NHIST);
      for (int i = 0; i < s.nh; i++) s.hist[i] = (uint8_t) std::max(0, std::min(255, hist[i]));
      h.push_back(s);
    }
  }
  if (kind == 1 && !w.empty()) {
    wiki = std::move(w), wiki_date = date, nweek = ndays;
    for (int i = 0; i < 7; i++) week_days[i] = days[i];
    for (int i = 0; i < 7; i++) race[i] = rd[i];
    if (nrd != nrace) race_day = 0, race_ms = esphome::millis();
    nrace = nrd;
    if (view == V_WIKI) sel = -1;
    dirty = true;
  } else if (kind == 2 && !h.empty()) {
    // Keep a card open on the same story if it is still there.
    std::string keep = (view == V_HN || view == V_DOTS) && sel >= 0 && sel < (int) hn.size() ? hn[sel].title : "";
    hn = std::move(h), hn_samples = samples, hn_rx = esphome::millis();
    if (!keep.empty()) {
      sel = -1;
      for (int i = 0; i < (int) hn.size(); i++) if (hn[i].title == keep) sel = i;
    }
    dirty = true;
  }
}

// ---- chrome ---------------------------------------------------------------------------------------------------
inline void header(const char *title, const std::string &right, uint16_t accent, bool book) {
  px::rect(0, 0, N, 15, C_PANEL);
  if (book) icon_book(6, 5, accent);
  else px::rect(6, 4, 8, 8, accent), icon_up(7, 6, C_PANEL);
  px::text(19, 5, title, C_INK);
  if (!right.empty()) label_r(234, 5, right, C_DIM);
  for (int i = 0; i < NVIEW; i++) px::rect(132 - NVIEW * 4 + i * 8 + 2, 7, 3, 3, i == view ? C_INK : C_FAINT);
}
inline void waiting() {
  static const char *const stack[] = {
      "..aaaaaaaaaaaaaa..", "..abbbbbbbbbbbba..", "..aaaaaaaaaaaaaa..", "cccccccccccccc....",
      "cddddddddddddc....", "cccccccccccccc....", "....eeeeeeeeeeeeee", "....effffffffffffe", "....eeeeeeeeeeeeee",
  };
  const uint16_t cols[] = {C_WIKI, C_PANEL, C_HN, C_PANEL, px::hex(0x86b8ef), C_PANEL};
  px::sprite(111, 92, stack, 9, "abcdef", cols);
  px::text_center(120, 120, "WAITING FOR PC", C_DIM);
}
// Cards cover whole list rows: below the tapped row when it is in the top half, above it otherwise.
inline int card_top(int row_y) { return row_y < 118 ? 118 : 15; }
inline int card_h(int top) { return top == 15 ? 143 : N - 118; }

// ---- WIKIPEDIA ------------------------------------------------------------------------------------------------
inline void wiki_card(const Article &a, int rank) {
  const int Y = card_top(ROW_Y + rank * ROW_H), H = card_h(Y);
  std::string lines[3];
  px::rect(0, Y, N, H, C_PANEL);
  px::rect(0, Y == 15 ? Y + H - 2 : Y, N, 2, C_WIKI);
  int y = Y + 7, n = wrap(a.title, 19, lines, 2);
  bool big = n == 1 || px::text_width(lines[1].c_str(), 2) <= 228;
  if (lines[n - 1].size() >= 3 && lines[n - 1].substr(lines[n - 1].size() - 3) == "...") big = false;
  if (!big) n = wrap(a.title, 38, lines, 2);
  for (int i = 0; i < n; i++) px::text(6, y, lines[i].c_str(), C_INK, big ? 2 : 1), y += big ? 16 : 10;
  if (!a.desc.empty()) {
    int m = wrap(a.desc, 38, lines, 2);
    for (int i = 0; i < m; i++) px::text(6, y, lines[i].c_str(), C_DIM), y += 10;
  }
  y = std::max(y + 2, Y + 50);
  std::string v = with_commas(a.views) + " VIEWS";
  px::text(6, y, v.c_str(), C_INK);
  char b[40];
  int move = a.prev ? a.prev - (rank + 1) : 0;
  if (!a.prev) snprintf(b, sizeof b, "NEW TO THE TOP 30");
  else if (move > 0) snprintf(b, sizeof b, "UP %d FROM %s", move, ordinal(a.prev).c_str());
  else if (move < 0) snprintf(b, sizeof b, "DOWN %d FROM %s", -move, ordinal(a.prev).c_str());
  else snprintf(b, sizeof b, "SAME AS THE DAY BEFORE");
  label_r(234, y, b, !a.prev || move > 0 ? C_UP : move < 0 ? C_DOWN : C_DIM);
  snprintf(b, sizeof b, "TOP 10 ON %d OF %d DAYS", a.in_top, nweek);
  if (nweek) px::text(6, y + 11, b, C_FAINT);
  // A bar per day of the week, yesterday last.
  int top = y + 24, bottom = Y + H - 14, hi = 1;
  for (int i = 0; i < nweek; i++) hi = std::max(hi, a.week[i]);
  int bw = 228 / std::max(1, nweek);
  for (int i = 0; i < nweek; i++) {
    int x = 6 + i * bw;
    if (a.week[i] > 0) {
      int h = std::max(1, a.week[i] * (bottom - top) / hi);
      px::rect(x + 2, bottom - h, bw - 6, h, i == nweek - 1 ? C_WIKI : C_BAR);
    } else {
      px::hline(x + 2, bottom - 1, bw - 6, C_RULE);
    }
    px::text(x + (bw - 4) / 2 - 5, bottom + 3, week_days[i].c_str(), i == nweek - 1 ? C_INK : C_FAINT);
  }
}

inline void view_wiki() {
  px::fill(C_BG);
  header("WIKIPEDIA", short_date(wiki_date), C_WIKI, true);
  if (wiki.empty()) { waiting(); return; }
  int hi = 1;
  for (auto &a : wiki) hi = std::max(hi, a.views);
  for (int i = 0; i < (int) wiki.size(); i++) {
    const Article &a = wiki[i];
    int y = ROW_Y + i * ROW_H;
    if (i == sel) px::rect(0, y - 2, N, ROW_H, C_PANEL);
    label_r(16, y + 2, std::to_string(i + 1), C_FAINT);
    std::string v = compact(a.views);
    int vx = label_r(234, y + 2, v, C_INK);
    label(22, y + 2, vx - 28, a.title, C_INK);
    px::rect(22, y + 12, 180, 3, C_TRACK);
    px::rect(22, y + 12, std::max(1, a.views * 180 / hi), 3, C_WIKI);
    int move = a.prev ? a.prev - (i + 1) : 0;
    std::string m = !a.prev ? "NEW" : move > 0 ? "+" + std::to_string(move) : move < 0 ? std::to_string(move) : "=";
    label_r(234, y + 11, m, !a.prev || move > 0 ? C_UP : move < 0 ? C_DOWN : C_FAINT);
  }
  if (sel >= 0 && sel < (int) wiki.size()) wiki_card(wiki[sel], sel);
  else px::text(6, 228, "ENGLISH WIKIPEDIA, VIEWS YESTERDAY UTC", C_FAINT);
}

// ---- WEEK -----------------------------------------------------------------------------------------------------
static const uint32_t DAY_MS = 6000, MOVE_MS = 1200;
inline void view_race(uint32_t now) {
  px::fill(C_BG);
  if (!nrace) {
    header("WIKIPEDIA WEEK", "", C_WIKI, true);
    waiting();
    return;
  }
  race_day = std::max(0, std::min(race_day, nrace - 1));
  const RaceDay &d = race[race_day];
  header("WIKIPEDIA WEEK", d.label, C_WIKI, true);
  float t = race_paused ? 1.f : std::min(1.f, (now - race_ms) / (float) MOVE_MS);
  t = t * t * (3 - 2 * t);
  const RaceDay *p = race_day > 0 ? &race[race_day - 1] : nullptr;
  int hi = 1, phi = 1;
  for (int i = 0; i < d.n; i++) hi = std::max(hi, d.rows[i].views);
  if (p) for (int i = 0; i < p->n; i++) phi = std::max(phi, p->rows[i].views);
  float scale_now = 1.f / hi, scale_was = 1.f / phi;
  float scale = p ? scale_was + (scale_now - scale_was) * t : scale_now;
  // Rows leaving the top eight slide down behind the others; rows arriving slide up from below.
  struct Bar { const std::string *title; float y, views; bool moving; };
  Bar bars[16];
  int nb = 0;
  for (int i = 0; i < d.n; i++) {
    float from = 8.5f, was = 0;
    if (p) for (int j = 0; j < p->n; j++) if (p->rows[j].title == d.rows[i].title) from = j, was = p->rows[j].views;
    if (!p) from = i, was = d.rows[i].views;
    bars[nb++] = {&d.rows[i].title, from + (i - from) * t, was + (d.rows[i].views - was) * t, from != i && t < 1};
  }
  if (p)
    for (int j = 0; j < p->n; j++) {
      bool stays = false;
      for (int i = 0; i < d.n; i++) stays |= d.rows[i].title == p->rows[j].title;
      if (!stays && t < 1) bars[nb++] = {&p->rows[j].title, j + (8.5f - j) * t, (float) p->rows[j].views, true};
    }
  for (int pass = 0; pass < 2; pass++)
    for (int k = 0; k < nb; k++) {
      const Bar &b = bars[k];
      bool behind = b.y > 7.6f;
      if ((pass == 0) != behind) continue;
      int y = 22 + (int) (b.y * 23 + 0.5f);
      if (y > 206) continue;
      uint16_t c = race_colour(*b.title);
      int w = std::max(2, (int) (b.views * scale * 226));
      px::rect(6, y + 9, w, 8, c);
      px::hline(6, y + 16, w, px::half(c));
      if (b.moving) continue;  // names come back once the bars have settled, so text never crosses text
      label(6, y, 228 - 40, *b.title, C_INK);
      label_r(234, y, compact((int) b.views), C_DIM);
    }
  for (int i = 0; i < nrace; i++) px::rect(6 + i * 14, 226, 10, 4, i == race_day ? C_INK : i < race_day ? C_DIM : C_FAINT);
  label_r(234, 224, race_paused ? "PAUSED" : "VIEWS PER DAY", C_FAINT);
}

// ---- HACKER NEWS ----------------------------------------------------------------------------------------------
inline void story_meta(int x, int y, int xr, const Story &s, bool host_first) {
  char b[16];
  int age = story_age(s);
  std::string a = age_text(age);
  int ax = label_r(xr, y, a, C_FAINT);
  snprintf(b, sizeof b, "%d", s.comments);
  int cx = label_r(ax - 8, y, b, C_DIM);
  icon_talk(cx - 8, y + 1, C_FAINT);
  snprintf(b, sizeof b, "%d", s.points);
  int px_ = label_r(cx - 14, y, b, C_HN);
  icon_up(px_ - 7, y + 2, C_HN);
  if (host_first) label(x, y, px_ - 12 - x, s.kind.empty() ? s.host : s.kind + " HN", C_FAINT);
}

inline void hn_card(const Story &s, int row_y) {
  const int Y = card_top(row_y), H = card_h(Y);
  std::string lines[3];
  px::rect(0, Y, N, H, C_PANEL);
  px::rect(0, Y == 15 ? Y + H - 2 : Y, N, 2, C_HN);
  int y = Y + 7, n = wrap(s.title, 19, lines, 3);
  bool big = n <= 2 && !(lines[n - 1].size() >= 3 && lines[n - 1].substr(lines[n - 1].size() - 3) == "...");
  if (!big) n = wrap(s.title, 38, lines, 3);
  for (int i = 0; i < n; i++) px::text(6, y, lines[i].c_str(), C_INK, big ? 2 : 1), y += big ? 16 : 10;
  std::string by = s.by.empty() ? s.host : s.host + "  BY " + s.by;
  label(6, y + 1, 228, by, C_DIM);
  y = std::max(y + 14, Y + 50);
  char b[48];
  snprintf(b, sizeof b, "%d POINTS  %d COMMENTS", s.points, s.comments);
  px::text(6, y, b, C_INK);
  int age = story_age(s);
  snprintf(b, sizeof b, "%s OLD", age_text(age).c_str());
  label_r(234, y, b, C_DIM);
  if (age >= 10) {
    snprintf(b, sizeof b, "%.0f POINTS AN HOUR SINCE POSTED", s.points * 60.f / age);
    px::text(6, y + 11, b, C_HN);
  }
  // Rank at each check the PC made, #1 at the top.
  int top = y + 33, bottom = Y + H - 6, x0 = 24, x1 = 230;
  label_r(x0 - 4, top - 3, "1", C_FAINT);
  label_r(x0 - 4, bottom - 3, "30", C_FAINT);
  px::hline(x0, top, x1 - x0, C_RULE), px::hline(x0, bottom, x1 - x0, C_RULE);
  if (s.nh >= 2) {
    auto yr = [&](int r) { return top + (r - 1) * (bottom - top) / 29; };
    for (int i = 1; i < s.nh; i++) {
      int xa = x0 + (i - 1) * (x1 - x0) / (NHIST - 1), xb = x0 + i * (x1 - x0) / (NHIST - 1);
      if (s.hist[i - 1] && s.hist[i]) px::line(xa, yr(s.hist[i - 1]), xb, yr(s.hist[i]), C_HN);
    }
    int last = x0 + (s.nh - 1) * (x1 - x0) / (NHIST - 1);
    if (s.hist[s.nh - 1]) px::disc(last, yr(s.hist[s.nh - 1]), 1, C_INK);
    snprintf(b, sizeof b, "RANK, LAST %d MIN", (s.nh - 1) * 2);
    px::text(6, top - 11, b, C_FAINT);
  } else {
    px::text(6, top - 11, "RANK", C_FAINT);
  }
}

inline void view_hn() {
  px::fill(C_BG);
  header("HACKER NEWS", hn.empty() ? "" : "TOP 10", C_HN, false);
  if (hn.empty()) { waiting(); return; }
  int shown = std::min<int>(10, hn.size());
  for (int i = 0; i < shown; i++) {
    const Story &s = hn[i];
    int y = ROW_Y + i * ROW_H;
    if (i == sel) px::rect(0, y - 2, N, ROW_H, C_PANEL);
    label_r(16, y + 2, std::to_string(i + 1), C_FAINT);
    label(22, y + 2, 212, s.title, C_INK);
    story_meta(22, y + 11, 234, s, true);
  }
  if (sel >= 0 && sel < shown) hn_card(hn[sel], ROW_Y + sel * ROW_H);
  else px::text(6, 228, "FRONT PAGE, CHECKED EVERY 2 MIN", C_FAINT);
}

// POINTS: age across, points up on a log scale.
static const int DX0 = 28, DX1 = 232, DY0 = 24, DY1 = 196;
inline int dot_x(int age_min) { return DX0 + std::min(age_min, 24 * 60) * (DX1 - DX0) / (24 * 60); }
inline int dot_y(int points) { return DY1 - (int) (log10f(std::max(1, points)) / 3.3f * (DY1 - DY0)); }
inline void view_dots() {
  px::fill(C_BG);
  header("POINTS", hn.empty() ? "" : "TOP 30", C_HN, false);
  if (hn.empty()) { waiting(); return; }
  for (int p : {1, 10, 100, 1000}) {
    int y = dot_y(p);
    for (int x = DX0; x < DX1; x += 2) px::put(x, y, C_RULE);
    label_r(DX0 - 4, y - 3, std::to_string(p), C_FAINT);
  }
  for (int hr = 0; hr <= 24; hr += 6) {
    int x = dot_x(hr * 60);
    px::vline(x, DY1 + 1, 2, C_RULE);
    std::string l = std::to_string(hr) + (hr ? "H" : "");
    if (hr == 24) label_r(DX1 + 2, DY1 + 5, l, C_FAINT);
    else px::text_center(x, DY1 + 5, l.c_str(), C_FAINT);
  }
  int lx[3], ly[3], nl = 0;
  for (int pass = 0; pass < 2; pass++)
    for (int i = (int) hn.size() - 1; i >= 0; i--) {
      const Story &s = hn[i];
      bool top = i < 10;
      if ((pass == 1) != (top || i == sel)) continue;
      int x = dot_x(story_age(s)), y = dot_y(s.points), r = s.comments >= 300 ? 3 : s.comments >= 100 ? 2 : 1;
      if (i == sel) px::disc(x, y, r + 2, C_INK);
      px::disc(x, y, r, top ? C_HN : C_DIM);
      if (i >= 3) continue;
      bool clear = true;
      for (int k = 0; k < nl; k++) clear &= abs(lx[k] - x) > 10 || abs(ly[k] - y) > 9;
      if (clear) px::text(x + r + 2, y - 3, std::to_string(i + 1).c_str(), C_INK), lx[nl] = x, ly[nl++] = y;
    }
  if (sel >= 0 && sel < (int) hn.size()) {
    hn_card(hn[sel], dot_y(hn[sel].points));
  } else {
    px::disc(9, 226, 2, C_HN);
    px::text(15, 223, "TOP 10", C_DIM);
    px::disc(63, 226, 1, C_DIM);
    px::text(68, 223, "11-30", C_DIM);
    px::text(110, 223, "SIZE: COMMENTS", C_FAINT);
  }
}

// ---- touch and frame ------------------------------------------------------------------------------------------
inline void touch(px::Event e) {
  if (e == px::NONE || e == px::HOLD) return;
  int x = px::event_x, y = px::event_y;
  dirty = true;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    view = (view + (e == px::SWIPE_LEFT ? 1 : NVIEW - 1)) % NVIEW;
    sel = -1;
    if (view == V_RACE) race_day = 0, race_paused = false, race_ms = esphome::millis();
    return;
  }
  if (e != px::TAP) return;
  if (view == V_RACE) {
    race_paused = !race_paused;
    race_ms = esphome::millis() - (race_paused ? 0 : MOVE_MS);
    return;
  }
  int count = view == V_WIKI ? (int) wiki.size() : view == V_HN ? std::min<int>(10, hn.size()) : (int) hn.size();
  if (sel >= 0) {
    int row_y = view == V_DOTS ? dot_y(hn[sel].points) : ROW_Y + sel * ROW_H, top = card_top(row_y);
    if (y >= top && y < top + card_h(top)) { sel = -1; return; }
  }
  if (view == V_DOTS) {
    int best = 14 * 14, hit = -1;
    for (int i = 0; i < count; i++) {
      int dx = dot_x(story_age(hn[i])) - x, dy = dot_y(hn[i].points) - y;
      if (dx * dx + dy * dy < best) best = dx * dx + dy * dy, hit = i;
    }
    sel = hit == sel ? -1 : hit;
    return;
  }
  int row = (y - ROW_Y + 2) / ROW_H;
  sel = (y >= ROW_Y - 2 && row >= 0 && row < count && row != sel) ? row : -1;
}

inline void frame() {
  if (!px::buf) return;
  uint32_t now = esphome::millis();
  touch(px::poll());
  if (view == V_RACE && nrace > 1 && !race_paused) {
    if (now - race_ms >= DAY_MS + (race_day == nrace - 1 ? 4000u : 0u)) {
      race_day = (race_day + 1) % nrace, race_ms = now;
    }
    if (now - race_ms <= MOVE_MS + 120) dirty = true;
  }
  int minute = (int) ((now - hn_rx) / 60000);
  if ((view == V_HN || view == V_DOTS) && minute != last_minute) last_minute = minute, dirty = true;
  if (!dirty) return;
  dirty = false;
  switch (view) {
    case V_WIKI: view_wiki(); break;
    case V_RACE: view_race(now); break;
    case V_HN: view_hn(); break;
    default: view_dots(); break;
  }
  px::present();
}

}  // namespace rankings
