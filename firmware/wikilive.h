// Wikipedia Live: every edit to every language edition of Wikipedia, as it happens.
// STREAM article titles as they are edited, newest at the top: large for a big change, coloured by kind
//        (added, removed, new article, revert), bots dim, the edition's language tag in front.
// PULSE  edits a minute, who is editing (registered, anonymous, bots), the last hour and the last 24 hours.
// HOT    pages several different people are editing right now, racing; English or all languages.
// MAP    the busiest editions as circles placed where each language is mostly spoken (approximate, one
//        point per language, never an editor's location), over the day and night of this moment.
// Bottom strip: edits a second, and the latest milestone (new English article, a page passing many edits
// in an hour, English Wikipedia's article count passing a round thousand).
// Touch: swipe left/right (or tap a name at the top) for the view; swipe up/down on STREAM for the filter
// and on HOT for English / all languages; tap a title, a page or a circle for its card, tap again to close.
// Editors are never named: an edit is by a registered editor, an anonymous editor or a bot, nothing more.
// Full 480x480 through pixels.h (no LVGL). Data comes from companion/sensecap/wikilive.py through the
// set_wikilive action; the line formats are listed at the top of that file.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "wikilive_map.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace wikilive {

static_assert(px::W == 480 && px::SCALE == 1, "wikilive.h must be included before pixels.h");

constexpr int TOP = 26, STRIP = 412, LANES = 14, LANE_H = 25, LANE_Y = 32;
constexpr int MAP_Y = 30, LIST_Y = 236, BUSY_Y = 50, BUSY_H = 45, BUSY_ROWS = 8, BUBBLES = 18;
enum View { V_STREAM, V_PULSE, V_BUSY, V_MAP, VIEWS };

struct Edit {
  std::string key, wiki, title, note;
  const Lang *lang = nullptr;
  char kind = 'A', who = 'R';
  int delta = 0, size = 0, page = 1;
  bool minor = false;
  uint32_t t = 0, born = 0;
};
struct Busy {
  std::string key, wiki, title;
  const Lang *lang = nullptr;
  int edits = 0, editors = 0;
  uint8_t trace[15] = {0};
  float y = BUSY_ROWS, w = 0;
  bool live = false;
};
struct Wiki {
  std::string code;
  const Lang *lang = nullptr;
  int rate = 0, bot = 0, anon = 0, fresh = 0;  // rate: edits a minute x10
  float x = 0, y = 0, r = 0;
  bool live = false, placed = false;
};
struct Pulse { const Lang *lang; uint32_t at; };
struct Mile { char kind = 0; uint32_t t = 0, at = 0; std::string wiki, title; int n = 0; };
struct Row { const char *key; std::string value; uint16_t c; };
struct Card { bool open = false; std::string title, note; uint16_t c = 0; std::vector<Row> rows; uint32_t ms = 0; };

inline std::vector<Edit> waiting, lanes;
inline std::vector<Busy> busy[2];  // English, all languages
inline std::vector<Wiki> wikis;
inline std::vector<Pulse> pulses;
inline Mile mile;
inline Card card;
inline int view = V_STREAM, filter = 0, scope = 0, utc_off = 0;
inline int rate10 = 0, last60 = 0, pct_reg = 0, pct_anon = 0, pct_bot = 0, editions = 0, fresh = 0, articles = 0;
inline int minh[60], minb[60], dayh[144], dayb[144];
inline float shown_rate = 0, slide = 0;
inline uint32_t epoch0 = 0, ms0 = 0, rx_ms = 0, next_ms = 0, last_ms = 0;
inline bool have = false, want_start = false, ready = false;
inline uint16_t *map_layer = nullptr;

inline uint16_t C_BG, C_PANEL, C_RULE, C_TXT, C_DIM, C_FAINT, C_TAG, C_ADD, C_CUT, C_NEW, C_UNDO, C_BOT, C_PEOPLE,
    C_ANON, C_LAND_N, C_LAND_D, C_SEA_D;
inline void colours() {
  C_BG = px::hex(0x0A0F15), C_PANEL = px::hex(0x151E27), C_RULE = px::hex(0x283542), C_TXT = px::hex(0xEEF2EA);
  C_DIM = px::hex(0x9AA9AE), C_FAINT = px::hex(0x5A6A72), C_TAG = px::hex(0x58B8CC);
  C_ADD = px::hex(0x6FD08C), C_CUT = px::hex(0xF0806A), C_NEW = px::hex(0xF2CC60), C_UNDO = px::hex(0xC89BF0);
  C_BOT = px::hex(0x6C8FD8), C_PEOPLE = px::hex(0xF2B84B), C_ANON = px::hex(0x58D0C0);
  C_LAND_N = px::hex(0x17232D), C_LAND_D = px::hex(0x2F4756), C_SEA_D = px::hex(0x101B26);
}

// ---- helpers -------------------------------------------------------------------------------------------
inline uint32_t now_s() { return epoch0 + (esphome::millis() - ms0) / 1000; }
inline int tw(const std::string &s, int sc = 1) { return (int) s.size() * 6 * sc - sc; }
inline std::string fit(const std::string &s, int width, int sc = 1) {
  int n = std::max(0, (width + sc) / (6 * sc));
  if ((int) s.size() <= n) return s;
  if (n < 6) return s.substr(0, n);
  std::string cut = s.substr(0, n - 2);  // a cut title says so
  while (!cut.empty() && cut.back() == ' ') cut.pop_back();
  return cut + "..";
}
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc = 1) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_r(int xr, int y, const std::string &s, uint16_t c, int sc = 1) { txt(xr - tw(s, sc), y, s, c, sc); }
inline void txt_c(int cx, int y, const std::string &s, uint16_t c, int sc = 1) { txt(cx - tw(s, sc) / 2, y, s, c, sc); }
inline std::string fmt(const char *f, ...) {
  char b[64];
  va_list a;
  va_start(a, f);
  vsnprintf(b, sizeof(b), f, a);
  va_end(a);
  return b;
}
inline std::string thousands(int v) {
  return v >= 1000000 ? fmt("%d,%03d,%03d", v / 1000000, v / 1000 % 1000, v % 1000) : v >= 1000 ? fmt("%d,%03d", v / 1000, v % 1000) : fmt("%d", v);
}
inline std::string signed_bytes(int d) {
  int a = abs(d);
  return (d < 0 ? "-" : d ? "+" : "") + (a >= 100000 ? fmt("%dK", a / 1000) : thousands(a));
}
inline std::string clock_text(uint32_t t, bool seconds) {
  uint32_t s = (uint32_t) ((int64_t) t + utc_off) % 86400;
  return seconds ? fmt("%02u:%02u:%02u", s / 3600, s / 60 % 60, s % 60) : fmt("%02u:%02u", s / 3600, s / 60 % 60);
}
inline std::string upper(std::string s) {
  for (auto &c : s)
    if (c >= 'a' && c <= 'z') c -= 32;
  return s;
}
inline const Lang *lang_of(const std::string &code) {
  for (const auto &l : LANGS)
    if (code == l.code) return &l;
  return nullptr;
}
inline std::string tag_of(const Lang *l, const std::string &code) { return l ? l->tag : upper(code.substr(0, 3)); }
inline std::string name_of(const Lang *l, const std::string &code) { return l ? l->name : upper(code); }
// a toward c by t/32, straight on the 565 word
inline uint16_t mix32(uint16_t a, uint16_t c, int t) {
  uint32_t x = (a | ((uint32_t) a << 16)) & 0x07E0F81F, y = (c | ((uint32_t) c << 16)) & 0x07E0F81F;
  uint32_t r = (x + (((y - x) * t) >> 5)) & 0x07E0F81F;
  return (uint16_t) (r | (r >> 16));
}
inline void blend(int x, int y, uint16_t c, float a) {
  if (x < 0 || y < TOP || x >= px::W || y >= STRIP) return;
  uint16_t &p = px::buf[y * px::W + x];
  p = mix32(p, c, (int) (a * 32 + 0.5f));
}
inline void ring(int cx, int cy, float r, uint16_t c, float a) {
  if (r < 1 || a <= 0.02f) return;
  int n = std::max(12, (int) (r * 6.3f));
  for (int i = 0; i < n; i++) {
    float t = i * 6.2832f / n;
    blend(cx + (int) lroundf(cosf(t) * r), cy + (int) lroundf(sinf(t) * r), c, a);
  }
}
inline void soft_disc(int cx, int cy, int r, uint16_t c, float a) {
  for (int j = -r; j <= r; j++)
    for (int i = -r; i <= r; i++)
      if (i * i + j * j <= r * r + r / 2) blend(cx + i, cy + j, c, a);
}
inline float ease(float t) { return t * t * (3 - 2 * t); }
inline uint16_t kind_colour(const Edit &m) {
  return m.who == 'B' ? C_BOT : m.kind == 'N' ? C_NEW : m.kind == 'V' ? C_UNDO : m.kind == 'R' ? C_CUT : C_ADD;
}
inline std::string title_of(const std::string &title, const Lang *l, const std::string &code) {
  return title.empty() ? "ARTICLE IN " + name_of(l, code) : title;
}
// underlined words in a row; the active one bright. Returns the x after the last.
inline int chips(int x, int y, const char *const *names, int n, int active) {
  for (int i = 0; i < n; i++) {
    txt(x, y, names[i], i == active ? C_TXT : C_FAINT);
    if (i == active) px::hline(x, y + 9, tw(names[i]), C_NEW);
    x += tw(names[i]) + 16;
  }
  return x;
}
inline int chip_hit(int x0, int x, const char *const *names, int n) {
  for (int i = 0; i < n; i++) {
    int w = tw(names[i]) + 16;
    if (x >= x0 - 8 && x < x0 + w - 8) return i;
    x0 += w;
  }
  return -1;
}
static const char *const FILTERS[3] = {"ALL WIKIS", "ENGLISH ONLY", "NO BOTS"};
static const char *const SCOPES[2] = {"ENGLISH", "ALL LANGUAGES"};

// ---- data ----------------------------------------------------------------------------------------------
inline void numbers(const std::string &field, int *out, int n) {
  size_t pos = 0;
  for (int i = 0; i < n; i++) {
    out[i] = pos < field.size() ? atoi(field.c_str() + pos) : -1;
    size_t end = field.find(',', pos);
    pos = end == std::string::npos ? field.size() : end + 1;
  }
}
inline bool passes(const Edit &m) { return filter == 0 || (filter == 1 ? m.wiki == "en" : m.who != 'B'); }
inline void update(const std::string &data) {
  std::string f[13];
  size_t pos = 0;
  bool ranked = false;
  uint32_t ms = esphome::millis();
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 13);
    pos = end + 1;
    if (f[0] == "now" && n >= 3) {
      epoch0 = strtoul(f[1].c_str(), nullptr, 10), ms0 = rx_ms = ms, utc_off = atoi(f[2].c_str()), have = true;
    } else if (f[0] == "rate" && n >= 9) {
      rate10 = atoi(f[1].c_str()), last60 = atoi(f[2].c_str()), pct_reg = atoi(f[3].c_str());
      pct_anon = atoi(f[4].c_str()), pct_bot = atoi(f[5].c_str()), editions = atoi(f[6].c_str());
      fresh = atoi(f[7].c_str()), articles = atoi(f[8].c_str());
      for (auto &w : wikis) w.live = false;  // the editions that follow are the busy ones now
    } else if (f[0] == "e" && n >= 10 && waiting.size() < 40) {
      Edit m;
      m.key = f[1], m.wiki = f[2], m.kind = f[3].empty() ? 'A' : f[3][0], m.who = f[4].empty() ? 'R' : f[4][0];
      m.delta = atoi(f[5].c_str()), m.size = atoi(f[6].c_str()), m.t = strtoul(f[7].c_str(), nullptr, 10);
      m.page = std::max(1, atoi(f[8].c_str())), m.minor = f[9] == "1", m.title = n >= 11 ? f[10] : "", m.note = n >= 12 ? f[11] : "";
      m.lang = lang_of(m.wiki);
      waiting.push_back(m);
    } else if (f[0] == "m" && n >= 5) {
      char kind = f[1].empty() ? 0 : f[1][0];
      bool keep = mile.kind && mile.kind != 'N' && kind == 'N' && ms - mile.at < 120000;  // the rarer one stays a while
      if (kind && !keep) {
        mile.kind = kind, mile.t = strtoul(f[2].c_str(), nullptr, 10), mile.wiki = f[3], mile.n = atoi(f[4].c_str());
        mile.title = n >= 6 ? f[5] : "", mile.at = ms;
      }
    } else if (f[0] == "hc" && n >= 2) {
      for (auto &b : busy[f[1] == "A"]) b.live = false;
    } else if (f[0] == "h" && n >= 7) {
      auto &list = busy[f[1] == "A"];
      Busy *found = nullptr;
      for (auto &b : list)
        if (b.key == f[2]) found = &b;
      if (!found && list.size() < 24) {
        list.push_back(Busy());
        found = &list.back();
        found->key = f[2];
      }
      if (found) {
        found->wiki = f[3], found->lang = lang_of(f[3]), found->edits = atoi(f[4].c_str());
        found->editors = atoi(f[5].c_str()), found->title = n >= 8 ? f[7] : "", found->live = true;
        for (int i = 0; i < 15; i++) {
          char c = i < (int) f[6].size() ? f[6][i] : '0';
          found->trace[i] = c >= 'a' ? c - 'a' + 10 : c - '0';
        }
      }
    } else if (f[0] == "w" && n >= 6) {
      Wiki *found = nullptr;
      for (auto &w : wikis)
        if (w.code == f[1]) found = &w;
      if (!found && wikis.size() < 40) {
        wikis.push_back(Wiki());
        found = &wikis.back();
        found->code = f[1], found->lang = lang_of(f[1]);
      }
      if (found)
        found->rate = atoi(f[2].c_str()), found->bot = atoi(f[3].c_str()), found->anon = atoi(f[4].c_str()),
        found->fresh = atoi(f[5].c_str()), found->live = true, ranked = true;
    } else if (f[0] == "tick" && n >= 2) {
      size_t p = 0;
      while (p < f[1].size() && pulses.size() < 36) {  // a few rings per edition, spread over the next cycle
        size_t e = f[1].find(',', p), colon = f[1].find(':', p);
        if (e == std::string::npos) e = f[1].size();
        if (colon != std::string::npos && colon < e)
          if (const Lang *l = lang_of(f[1].substr(p, colon - p)))
            for (int k = 0; k < std::min(3, (atoi(f[1].c_str() + colon + 1) + 5) / 6); k++)
              pulses.push_back({l, ms + px::rnd() % 9500});
        p = e + 1;
      }
    } else if (f[0] == "minh" && n >= 2) {
      numbers(f[1], minh, 60);
    } else if (f[0] == "minb" && n >= 2) {
      numbers(f[1], minb, 60);
    } else if (f[0] == "dayh" && n >= 2) {
      numbers(f[1], dayh, 144);
    } else if (f[0] == "dayb" && n >= 2) {
      numbers(f[1], dayb, 144);
    }
  }
  if (ranked)  // busiest first; the map and its list both read them in this order
    std::sort(wikis.begin(), wikis.end(), [](const Wiki &a, const Wiki &b) {
      return a.live != b.live ? a.live : a.rate != b.rate ? a.rate > b.rate : a.code < b.code;
    });
}

// ---- stream --------------------------------------------------------------------------------------------
inline void step_stream(uint32_t ms) {
  if (card.open || ms < next_ms) return;
  while (!waiting.empty() && !passes(waiting.front())) waiting.erase(waiting.begin());
  if (waiting.empty()) return;
  Edit m = waiting.front();
  waiting.erase(waiting.begin());
  m.born = ms;
  lanes.insert(lanes.begin(), m);
  if ((int) lanes.size() > LANES + 1) lanes.pop_back();
  slide = 1;
  // an unhurried pace: a new row every one to three seconds, quicker only when many are waiting
  next_ms = ms + std::max(1100, std::min(3000, 11000 / ((int) waiting.size() + 1)));
}
inline void draw_edit(const Edit &m, int y, float fade) {
  bool bot = m.who == 'B', big = m.kind == 'N' || abs(m.delta) >= 400;
  uint16_t kc = px::mix(kind_colour(m), C_BG, fade);
  int cy = y + LANE_H / 2, r = 2 + std::min(6, (int) (log2f(abs(m.delta) + 1.0f) * 0.5f));
  soft_disc(14, cy, r, kc, bot ? 0.6f : 1.0f);
  txt(28, y + 9, fit(tag_of(m.lang, m.wiki), 17), px::mix(bot ? C_FAINT : C_TAG, C_BG, fade));
  // right: what happened, then the bytes
  const char *mark = bot ? "BOT" : m.kind == 'N' ? "NEW ARTICLE" : m.kind == 'V' ? "REVERT" : "";
  txt_r(px::W - 8, y + 9, signed_bytes(m.delta), px::mix(bot ? C_FAINT : m.delta < 0 ? C_CUT : C_ADD, C_BG, fade));
  int edge = px::W - 8 - 48;
  if (*mark) txt_r(edge - 4, y + 9, mark, kc), edge -= tw(mark) + 4;
  int sc = big ? 2 : 1, x = 52;
  uint16_t c = m.title.empty() ? C_DIM : bot ? C_DIM : m.kind == 'N' ? C_NEW : C_TXT;
  if (m.title.empty() && sc == 2) c = px::hex(0xB8C4C6);
  txt(x, y + (sc == 1 ? 9 : 5), fit(title_of(m.title, m.lang, m.wiki), edge - 10 - x, sc), px::mix(c, C_BG, fade + (bot ? 0.25f : 0)), sc);
}
inline void draw_stream(uint32_t ms) {
  px::rect(0, TOP, px::W, STRIP - TOP, C_BG);
  float s = ease(slide);
  for (int i = 0; i < (int) lanes.size(); i++) {
    const Edit &m = lanes[i];
    int y = LANE_Y + (int) lroundf((i - s) * LANE_H);
    if (y < TOP - LANE_H || y + LANE_H > LANE_Y + LANES * LANE_H + 2) continue;
    float fade = std::max(0.0f, (i - s - 7) / 9.0f);
    uint32_t age = ms - m.born;
    if (age < 600) fade = std::max(fade, 1 - age / 600.0f);  // eases in
    draw_edit(m, y, std::min(0.92f, fade));
  }
  px::rect(0, 0, px::W, TOP, C_BG);  // the newest slides in from under the top bar
  if (lanes.empty()) txt(8, LANE_Y + 8, have ? "HOLDING EDITS FOR A MOMENT" : "NO EDITS YET", C_FAINT, 2);
  int y = STRIP - 25;
  px::rect(0, y - 4, px::W, STRIP - y + 4, C_BG);
  px::hline(8, y - 4, px::W - 16, C_RULE);
  static const char *what[5] = {"ADDED", "REMOVED", "NEW ARTICLE", "REVERT", "BOT"};
  uint16_t cols[5] = {C_ADD, C_CUT, C_NEW, C_UNDO, C_BOT};
  int x = 8;
  for (int g = 0; g < 5; g++) {
    px::disc(x + 3, y + 3, 3, cols[g]);
    txt(x + 10, y, what[g], C_DIM);
    x += tw(what[g]) + 24;
  }
  txt_r(px::W - 8, y, "LARGE: BIG CHANGE", C_FAINT);
  chips(8, y + 13, FILTERS, 3, filter);
  txt_r(px::W - 8, y + 13, "NUMBER: BYTES CHANGED", C_FAINT);
}

// ---- pulse ---------------------------------------------------------------------------------------------
inline void stacked(int gx, int gy, int gh, const int *people, const int *bots, int n, int pitch, int bw, int &hi) {
  hi = 0;
  for (int i = 0; i < n; i++)
    if (people[i] >= 0) hi = std::max(hi, people[i] + std::max(0, bots[i]));
  for (int i = 0; i < n; i++) {
    px::rect(gx + i * pitch, gy + gh - 1, bw, 1, C_RULE);
    if (people[i] < 0 || hi <= 0) continue;
    int hb = std::max(0, bots[i]) * (gh - 2) / hi, hp = std::max(1, people[i] * (gh - 2) / hi);
    px::rect(gx + i * pitch, gy + gh - hp, bw, hp, C_PEOPLE);  // people at the foot, bots stacked above
    px::rect(gx + i * pitch, gy + gh - hp - hb, bw, hb, px::mix(C_BOT, C_BG, 0.35f));
  }
}
inline void draw_pulse() {
  px::rect(0, TOP, px::W, STRIP - TOP, C_BG);
  int y = TOP + 8;
  txt(8, y, "EDITS A MINUTE", C_DIM), txt(170, y, "NEW ARTICLES, LAST HOUR", C_DIM), txt(346, y, "EDITIONS ACTIVE", C_DIM);
  txt(8, y + 13, have ? thousands(last60) : "-", C_TXT, 4);
  txt(170, y + 13, have ? thousands(fresh) : "-", C_NEW, 4);
  txt(346, y + 13, have ? thousands(editions) : "-", C_TXT, 4);
  y += 52;
  px::hline(8, y, px::W - 16, C_RULE);
  txt(8, y + 7, "WHO IS EDITING, LAST 5 MINUTES", C_DIM);
  int bx = 8, bw = px::W - 16, by = y + 20, total = std::max(1, pct_reg + pct_anon + pct_bot);
  px::rect(bx, by, bw, 14, C_PANEL);
  if (have) {
    int w1 = bw * pct_reg / total, w2 = bw * pct_anon / total;
    px::rect(bx, by, w1, 14, C_PEOPLE);
    px::rect(bx + w1 + 1, by, std::max(0, w2 - 1), 14, C_ANON);
    px::rect(bx + w1 + w2 + 1, by, bw - w1 - w2 - 1, 14, C_BOT);
    static const char *who[3] = {"REGISTERED EDITORS", "ANONYMOUS EDITORS", "BOTS"};
    int pct[3] = {pct_reg, pct_anon, pct_bot}, xs[3] = {8, 186, 362};
    uint16_t cols[3] = {C_PEOPLE, C_ANON, C_BOT};
    for (int i = 0; i < 3; i++) {
      px::disc(xs[i] + 3, by + 25, 3, cols[i]);
      txt(xs[i] + 10, by + 22, fmt("%s %d%%", who[i], pct[i]), C_TXT);
    }
  }
  y = by + 40;
  px::hline(8, y, px::W - 16, C_RULE);
  txt(8, y + 7, "EDITS A MINUTE, LAST HOUR", C_DIM);
  px::rect(330, y + 8, 6, 6, C_PEOPLE), txt(340, y + 7, "PEOPLE", C_DIM);
  px::rect(392, y + 8, 6, 6, px::mix(C_BOT, C_BG, 0.35f)), txt(402, y + 7, "BOTS", C_DIM);
  int hi, gy = y + 22, gh = 78;
  stacked(8, gy, gh, minh, minb, 60, 7, 6, hi);
  if (hi > 0) txt_r(px::W - 8, gy, thousands(hi), C_DIM), txt_r(px::W - 8, gy + gh - 8, "0", C_FAINT);
  else txt(8, gy + gh / 2 - 4, "FILLS IN A MINUTE AT A TIME", C_FAINT);
  y = gy + gh + 8;
  px::hline(8, y, px::W - 16, C_RULE);
  txt(8, y + 7, "EDITS A MINUTE, LAST 24 HOURS", C_DIM);
  gy = y + 22, gh = STRIP - 16 - gy;
  stacked(8, gy, gh, dayh, dayb, 144, 3, 3, hi);
  if (hi > 0) {
    uint32_t ten = now_s() / 600;
    for (int i = 0; i < 144; i++) {
      uint32_t local = (uint32_t) ((int64_t) (ten - 143 + i) * 600 + utc_off) % 86400;
      if (local % 21600 == 0 && i < 134) {
        px::vline(8 + i * 3, gy + gh, 3, C_FAINT);
        txt(8 + i * 3 + 3, gy + gh + 4, fmt("%02u:00", local / 3600), C_FAINT);
      }
    }
    txt_r(px::W - 4, gy, thousands(hi), C_DIM);
    int filled = 0;
    for (int v : dayh) filled += v >= 0;
    if (filled < 85) txt(8, gy + 2, "FILLS IN OVER THE FIRST DAY", C_FAINT);
  } else {
    txt(8, gy + gh / 2 - 4, "FILLS IN OVER THE FIRST DAY", C_FAINT);
  }
}

// ---- hot pages -----------------------------------------------------------------------------------------
// Every frame, for both lists: rows ease to their rank (k = 1 off screen, so a list is in order when opened).
inline void step_busy(std::vector<Busy> &list, float k) {
  int top = 1;
  for (const auto &b : list)
    if (b.live) top = std::max(top, b.edits);
  for (size_t i = 0; i < list.size();)  // one that left has slid to the bottom: forget it
    if (!list[i].live && list[i].y >= BUSY_ROWS - 0.05f) list.erase(list.begin() + i);
    else i++;
  for (auto &b : list) {
    int rank = BUSY_ROWS;
    if (b.live) {
      rank = 0;
      for (const auto &o : list)
        if (o.live && (o.editors > b.editors || (o.editors == b.editors && (o.edits > b.edits || (o.edits == b.edits && &o < &b))))) rank++;
    }
    b.y += (std::min(rank, BUSY_ROWS) - b.y) * k;
    b.w += ((b.live ? b.edits / (float) top : 0) - b.w) * k;
  }
}
inline void draw_busy() {
  px::rect(0, TOP, px::W, STRIP - TOP, C_BG);
  auto &list = busy[scope];
  int live = 0;
  for (const auto &b : list) live += b.live;
  for (const auto &b : list) {
    if (b.y > BUSY_ROWS - 0.6f) continue;
    int y = BUSY_Y + (int) lroundf(b.y * BUSY_H), x = 8;
    if (scope == 1) {
      std::string tag = tag_of(b.lang, b.wiki);
      txt(x, y + 2, tag, C_TAG, 2);
      x += tw(tag, 2) + 10;
    }
    txt(x, y + 2, fit(title_of(b.title, b.lang, b.wiki), 384 - x, 2), b.title.empty() ? C_DIM : C_TXT, 2);
    int peak = 1;
    for (int v : b.trace) peak = std::max(peak, (int) v);
    for (int i = 0; i < 15; i++) {  // two minutes a bar, now at the right
      int h = b.trace[i] * 20 / peak;
      px::rect(397 + i * 5, y + 23, 4, 1, C_RULE);
      if (h) px::rect(397 + i * 5, y + 23 - h, 4, h, i == 14 ? C_PEOPLE : px::mix(C_PEOPLE, C_BG, 0.4f));
    }
    int w = std::max(3, (int) (b.w * 200));
    px::rect(8, y + 22, w, 8, C_PEOPLE);
    txt(8 + w + 8, y + 22, fmt("%d EDITS  %d EDITORS", b.edits, b.editors), C_DIM);
  }
  px::rect(0, TOP, px::W, BUSY_Y - TOP - 2, C_BG);
  txt(8, TOP + 8, "EDITED BY SEVERAL PEOPLE, LAST 30 MINUTES", C_DIM);
  chips(px::W - 8 - tw("ENGLISH") - 16 - tw("ALL LANGUAGES"), TOP + 8, SCOPES, 2, scope);
  if (!live) txt(8, BUSY_Y + 10, have ? "NO BUSY PAGES YET" : "NO PAGES YET", C_FAINT, 2);
}

// ---- map -----------------------------------------------------------------------------------------------
// The land, lit by where the Sun is now. A few rows a frame, so the whole map is redone every few seconds.
inline void shade_rows(int rows) {
  static int row = 0;
  static float lon_cos[MAP_W], sd = 0, cd = 1;
  static bool sunny = false;
  const float DEG = 0.0174533f;
  for (int k = 0; k < rows; k++) {
    if (row == 0) {
      sunny = have;
      if (sunny) {
        uint32_t t = now_s();
        float decl = -0.4091f * cosf(6.2832f * (fmodf((float) (t / 86400), 365.2425f) + 10) / 365.2425f);
        float noon_lon = 180 - (t % 86400) / 240.0f;
        sd = sinf(decl), cd = cosf(decl);
        for (int x = 0; x < MAP_W; x++) lon_cos[x] = cosf((-180 + 0.75f * (x + 0.5f) - noon_lon) * DEG);
      }
    }
    float lat = (80 - 0.75f * (row + 0.5f)) * DEG, a = sinf(lat) * sd, b = cosf(lat) * cd;
    for (int x = 0; x < MAP_W; x++) {
      int i = row * MAP_W + x, day = 10;
      if (sunny) day = std::max(0, std::min(32, (int) ((a + b * lon_cos[x] + 0.12f) * 133)));
      bool land = (MAP_LAND[i >> 3] >> (i & 7)) & 1;
      map_layer[i] = land ? mix32(C_LAND_N, C_LAND_D, day) : mix32(C_BG, C_SEA_D, day);
    }
    row = (row + 1) % MAP_H;
  }
}
inline float radius_of(const Wiki &w) {
  float r = 5 + sqrtf(w.rate / 10.0f) * 2.1f;
  return std::max(tw(tag_of(w.lang, w.code)) / 2 + 3.0f, std::min(34.0f, r));
}
// circles keep to their place on the map but never sit on one another
inline void settle(float dt) {
  int shown = 0;
  for (auto &w : wikis) {
    bool on = w.live && w.lang && w.lang->x >= 0 && shown < BUBBLES;
    shown += on;
    if (on && !w.placed) w.x = w.lang->x, w.y = MAP_Y + w.lang->y, w.r = 0, w.placed = true;
    if (w.placed) w.r += ((on ? radius_of(w) : 0) - w.r) * std::min(1.0f, dt * 2);
    if (w.placed && !on && w.r < 1) w.placed = false;
  }
  for (int pass = 0; pass < 2; pass++)
  for (auto &w : wikis) {
    if (!w.placed) continue;
    float fx = (w.lang->x - w.x) * 0.02f, fy = (MAP_Y + w.lang->y - w.y) * 0.02f;
    for (auto &o : wikis) {
      if (&o == &w || !o.placed) continue;
      float dx = w.x - o.x, dy = w.y - o.y, d = sqrtf(dx * dx + dy * dy), need = w.r + o.r + 3;
      if (d >= need) continue;
      if (d < 0.5f) dx = (&w < &o) ? 1 : -1, dy = 0.4f, d = 1;
      float push = (need - d) * 0.5f * (o.r / (w.r + o.r + 0.1f) + 0.15f);  // the small one gives way
      fx += dx / d * push, fy += dy / d * push;
    }
    w.x = std::max(w.r + 2, std::min(px::W - w.r - 2, w.x + fx));
    w.y = std::max(MAP_Y + w.r, std::min(LIST_Y - 8 - w.r, w.y + fy));
  }
}
inline uint16_t share_colour(int bot) { return px::mix(C_PEOPLE, C_BOT, std::min(100, bot) / 100.0f); }
inline void draw_map(uint32_t ms) {
  px::rect(0, TOP, px::W, STRIP - TOP, C_BG);
  memcpy(px::buf + MAP_Y * px::W, map_layer, MAP_W * MAP_H * 2);
  for (const auto &w : wikis) {  // a thin line back to where the language belongs
    if (!w.placed) continue;
    int ax = w.lang->x, ay = MAP_Y + w.lang->y;
    float dx = ax - w.x, dy = ay - w.y, d = sqrtf(dx * dx + dy * dy);
    if (d <= w.r + 1) continue;
    for (float t = w.r; t < d; t += 1) blend((int) (w.x + dx / d * t), (int) (w.y + dy / d * t), C_DIM, 0.45f);
    px::disc(ax, ay, 1, C_DIM);
  }
  for (size_t i = 0; i < pulses.size();) {  // slow rings as edits arrive
    const Pulse &p = pulses[i];
    if ((int32_t) (ms - p.at) < 0) { i++; continue; }
    uint32_t age = ms - p.at;
    if (age > 2400) { pulses.erase(pulses.begin() + i); continue; }
    for (const auto &w : wikis)
      if (w.placed && w.lang == p.lang) {
        float t = age / 2400.0f;
        ring((int) w.x, (int) w.y, w.r + 2 + t * 12, share_colour(w.bot), 0.55f * (1 - t));
      }
    i++;
  }
  for (const auto &w : wikis) {
    if (!w.placed || w.r < 2) continue;
    int r = (int) lroundf(w.r), x = (int) lroundf(w.x), y = (int) lroundf(w.y);
    uint16_t c = share_colour(w.bot);
    soft_disc(x, y, r, px::mix(c, C_BG, 0.5f), 0.92f);
    ring(x, y, r, c, 1), ring(x, y, r - 1, c, 0.6f);
    std::string tag = tag_of(w.lang, w.code);
    if (tw(tag, 2) + 6 <= 2 * r) txt_c(x + 1, y - 7, tag, C_TXT, 2);
    else if (tw(tag) + 2 <= 2 * r) txt_c(x + 1, y - 3, tag, C_TXT);
  }
  // the busiest, in figures
  px::rect(0, LIST_Y - 6, px::W, STRIP - LIST_Y + 6, C_BG);
  px::hline(8, LIST_Y - 6, px::W - 16, C_RULE);
  txt(8, LIST_Y, "BUSIEST EDITIONS, EDITS A MINUTE", C_DIM);
  txt_r(px::W - 8, LIST_Y, "LAST 5 MINUTES", C_FAINT);
  int n = 0;
  for (const auto &w : wikis) {
    if (!w.live || n >= 10) continue;
    int x = 8 + (n / 5) * 240, y = LIST_Y + 14 + (n % 5) * 22;
    txt(x, y, fit(tag_of(w.lang, w.code), 34, 2), share_colour(w.bot), 2);
    txt(x + 44, y + 4, fit(name_of(w.lang, w.code), 96), C_DIM);
    px::rect(x + 146, y + 4, 40, 6, C_BOT);
    px::rect(x + 146, y + 4, 40 * (100 - std::min(100, w.bot)) / 100, 6, C_PEOPLE);
    txt_r(x + 228, y, w.rate >= 100 ? fmt("%d", w.rate / 10) : fmt("%d.%d", w.rate / 10, w.rate % 10), C_TXT, 2);
    n++;
  }
  if (!n) txt(8, LIST_Y + 20, have ? "COUNTING THE FIRST MINUTE" : "NO EDITIONS YET", C_FAINT, 2);
  int y = STRIP - 44;
  px::hline(8, y - 5, px::W - 16, C_RULE);
  txt(8, y, "PEOPLE", C_DIM);
  for (int i = 0; i < 60; i++) px::rect(50 + i, y, 1, 7, px::mix(C_PEOPLE, C_BOT, i / 59.0f));
  txt(116, y, "BOTS", C_DIM);
  txt_r(px::W - 8, y, "CIRCLE SIZE: EDITS A MINUTE", C_FAINT);
  txt(8, y + 13, "CIRCLES SIT WHERE EACH LANGUAGE IS MOSTLY SPOKEN, APPROXIMATE.", C_FAINT);
  txt(8, y + 26, "NOT WHERE EDITORS ARE. SHADING: DAY AND NIGHT NOW.", C_FAINT);
}

// ---- top, strip, card ----------------------------------------------------------------------------------
static const char *const VIEW_NAMES[VIEWS] = {"STREAM", "PULSE", "HOT", "MAP"};
inline void draw_top() {
  px::rect(0, 0, px::W, TOP, C_BG);
  px::hline(0, TOP - 1, px::W, C_RULE);
  int x = 8;
  for (int v = 0; v < VIEWS; v++) {
    txt(x, 6, VIEW_NAMES[v], v == view ? C_TXT : C_FAINT, 2);
    if (v == view) px::rect(x, 22, tw(VIEW_NAMES[v], 2), 2, C_NEW);
    x += tw(VIEW_NAMES[v], 2) + 16;
  }
  if (have) txt_r(px::W - 8, 6, clock_text(now_s(), true), C_DIM, 2);
}
inline void draw_strip(uint32_t ms) {
  px::rect(0, STRIP, px::W, px::H - STRIP, C_BG);
  px::hline(0, STRIP, px::W, C_RULE);
  if (!have) {
    txt(8, STRIP + 18, "WAITING FOR PC", C_NEW, 2);
    txt(8, STRIP + 42, "WIKIPEDIA LIVE", C_FAINT);
    return;
  }
  std::string big = fmt("%.1f", shown_rate);
  txt(8, STRIP + 8, big, C_TXT, 4);
  int x = 8 + tw(big, 4) + 10;
  txt(x, STRIP + 10, "EDITS A", C_DIM), txt(x, STRIP + 22, "SECOND", C_DIM);
  txt(8, STRIP + 44, "ALL WIKIPEDIAS", C_DIM);
  txt(8, STRIP + 56, fmt("PEOPLE %d%%  BOTS %d%%", 100 - pct_bot, pct_bot), C_FAINT);
  px::vline(166, STRIP + 8, 54, C_RULE);
  x = 176;
  int room = px::W - 8 - x;
  if (articles) txt(x, STRIP + 56, "ENGLISH WIKIPEDIA: " + thousands(articles) + " ARTICLES", C_FAINT);
  if (!mile.kind) {
    txt(x, STRIP + 8, "MILESTONES", C_FAINT);
    txt(x, STRIP + 24, "NONE YET", C_FAINT, 2);
    return;
  }
  // a new one arrives bright and settles over a few seconds
  float fresh_t = std::max(0.0f, 1 - (ms - mile.at) / 6000.0f);
  uint16_t base = mile.kind == 'N' ? C_NEW : mile.kind == 'C' ? C_PEOPLE : C_ADD;
  uint16_t lc = px::mix(px::mix(base, C_BG, 0.3f), base, fresh_t), tc = px::mix(C_DIM, C_TXT, 0.6f + 0.4f * fresh_t);
  std::string label, title = mile.title, detail;
  if (mile.kind == 'N') {
    label = "NEW ARTICLE, ENGLISH WIKIPEDIA", detail = thousands(mile.n) + " BYTES";
  } else if (mile.kind == 'C') {
    label = fmt("PASSED %d EDITS IN AN HOUR", mile.n), detail = name_of(lang_of(mile.wiki), mile.wiki) + " WIKIPEDIA";
  } else {
    label = "ENGLISH WIKIPEDIA PASSED", title = thousands(mile.n) + " ARTICLES";
  }
  txt(x, STRIP + 8, fit(label, room - 40), lc);
  txt_r(px::W - 8, STRIP + 8, clock_text(mile.t, false), C_FAINT);
  if (tw(title, 2) <= room) txt(x, STRIP + 21, title, tc, 2);
  else txt(x, STRIP + 25, fit(title, room), tc);
  txt(x, STRIP + 43, fit(detail, room), C_DIM);
}
inline void open_card(const std::string &title, uint16_t c, uint32_t ms) {
  card = Card();
  card.open = true, card.title = title, card.c = c, card.ms = ms;
}
inline void card_for(const Edit &m, uint32_t ms) {
  open_card(title_of(m.title, m.lang, m.wiki), m.kind == 'N' ? C_NEW : C_TXT, ms);
  card.rows.push_back({"WIKI", name_of(m.lang, m.wiki) + " WIKIPEDIA", C_TXT});
  card.rows.push_back({"KIND", m.kind == 'N' ? "NEW ARTICLE" : m.kind == 'V' ? "REVERT" : m.minor ? "MINOR EDIT" : "EDIT",
                       m.kind == 'N' || m.kind == 'V' ? kind_colour(m) : C_TXT});
  card.rows.push_back({"EDITOR", m.who == 'B' ? "BOT" : m.who == 'A' ? "ANONYMOUS EDITOR" : "REGISTERED EDITOR",
                       m.who == 'B' ? C_BOT : m.who == 'A' ? C_ANON : C_PEOPLE});
  card.rows.push_back({"CHANGE", signed_bytes(m.delta) + " BYTES", m.delta < 0 ? C_CUT : C_ADD});
  card.rows.push_back({"SIZE NOW", thousands(m.size) + " BYTES", C_TXT});
  card.rows.push_back({"TIME", clock_text(m.t, true), C_TXT});
  card.rows.push_back({"THIS PAGE", m.page == 1 ? "1 EDIT IN THE LAST HOUR" : fmt("%d EDITS IN THE LAST HOUR", m.page), C_DIM});
  card.note = m.note;
}
inline void card_for(const Busy &b, uint32_t ms) {
  open_card(title_of(b.title, b.lang, b.wiki), C_TXT, ms);
  card.rows.push_back({"WIKI", name_of(b.lang, b.wiki) + " WIKIPEDIA", C_TXT});
  card.rows.push_back({"EDITS", fmt("%d IN THE LAST 30 MINUTES", b.edits), C_PEOPLE});
  card.rows.push_back({"EDITORS", fmt("%d DIFFERENT, NOT COUNTING BOTS", b.editors), C_TXT});
  int last = 0;
  for (int i = 0; i < 15; i++)
    if (b.trace[i]) last = (14 - i) * 2;
  card.rows.push_back({"LATEST", last ? fmt("ABOUT %d MINUTES AGO", last) : std::string("IN THE LAST 2 MINUTES"), C_DIM});
}
inline void card_for(const Wiki &w, uint32_t ms) {
  open_card(name_of(w.lang, w.code) + " WIKIPEDIA", share_colour(w.bot), ms);
  card.rows.push_back({"EDITS A MINUTE", fmt("%d.%d", w.rate / 10, w.rate % 10), C_TXT});
  card.rows.push_back({"BY PEOPLE", fmt("%d%%", 100 - w.bot), C_PEOPLE});
  card.rows.push_back({"ANONYMOUS", fmt("%d%%", w.anon), C_ANON});
  card.rows.push_back({"BY BOTS", fmt("%d%%", w.bot), C_BOT});
  card.rows.push_back({"NEW ARTICLES", thousands(w.fresh) + " IN THE LAST HOUR", C_NEW});
}
inline void draw_card() {
  bool note = !card.note.empty(), two = card.note.size() > 51;
  int h = 48 + (int) card.rows.size() * 26 + (note ? (two ? 30 : 20) : 0) + 6, y = TOP + (STRIP - TOP - h) / 2;
  px::rect(10, y, px::W - 20, h, C_PANEL);
  for (int k = 0; k < 2; k++) {
    px::hline(10, y + k, px::W - 20, C_RULE), px::hline(10, y + h - 1 - k, px::W - 20, C_RULE);
    px::vline(10 + k, y, h, C_RULE), px::vline(px::W - 11 - k, y, h, C_RULE);
  }
  if (tw(card.title, 2) <= 432) txt(24, y + 14, card.title, card.c, 2);
  else txt(24, y + 18, fit(card.title, 432), card.c);
  px::hline(24, y + 38, 432, C_RULE);
  int ry = y + 48;
  for (const auto &r : card.rows) {
    txt(24, ry + 4, r.key, C_FAINT);
    txt(150, ry, fit(r.value, 306, 2), r.c, 2);
    ry += 26;
  }
  if (note) {  // the edit summary, on one or two lines, broken at a space
    txt(24, ry + 2, "SUMMARY", C_FAINT);
    size_t cut = card.note.size();
    if (two) {
      cut = card.note.rfind(' ', 51);
      if (cut == std::string::npos || cut < 20) cut = 51;
    }
    txt(150, ry + 2, card.note.substr(0, cut), C_DIM);
    if (two) txt(150, ry + 13, fit(card.note.substr(card.note[cut] == ' ' ? cut + 1 : cut), 306), C_DIM);
  }
}

// ---- touch ---------------------------------------------------------------------------------------------
inline void set_view(int v) { view = (v + VIEWS) % VIEWS, card.open = false; }
inline void set_filter(int v) {
  filter = (v + 3) % 3;
  for (size_t i = 0; i < lanes.size();)
    if (!passes(lanes[i])) lanes.erase(lanes.begin() + i);
    else i++;
  next_ms = 0;
}
inline void handle_touch(uint32_t ms) {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  int x = px::event_x, y = px::event_y;
  if (card.open) {
    if (e == px::TAP) card.open = false;
    return;
  }
  if (e == px::SWIPE_LEFT) set_view(view + 1);
  else if (e == px::SWIPE_RIGHT) set_view(view - 1);
  else if (e == px::SWIPE_UP || e == px::SWIPE_DOWN) {
    if (view == V_STREAM) set_filter(filter + (e == px::SWIPE_UP ? 1 : -1));
    else if (view == V_BUSY) scope ^= 1;
  } else if (e == px::TAP) {
    if (y < TOP + 4) {
      int x0 = 8;
      for (int v = 0; v < VIEWS; v++) {
        int w = tw(VIEW_NAMES[v], 2) + 16;
        if (x >= x0 - 8 && x < x0 + w - 8) set_view(v);
        x0 += w;
      }
    } else if (view == V_STREAM) {
      if (y >= STRIP - 22) {
        int hit = chip_hit(8, x, FILTERS, 3);
        if (hit >= 0) set_filter(hit);
      } else if (y >= LANE_Y && y < LANE_Y + LANES * LANE_H) {
        int i = (y - LANE_Y) / LANE_H;
        if (i < (int) lanes.size()) card_for(lanes[i], ms);
      }
    } else if (view == V_BUSY && y < STRIP) {
      if (y < BUSY_Y) {
        int hit = chip_hit(px::W - 8 - tw("ENGLISH") - 16 - tw("ALL LANGUAGES"), x, SCOPES, 2);
        if (hit >= 0) scope = hit;
        return;
      }
      int row = (y - BUSY_Y) / BUSY_H;
      for (const auto &b : busy[scope])
        if (b.live && (int) lroundf(b.y) == row) { card_for(b, ms); break; }
    } else if (view == V_MAP && y < STRIP) {
      const Wiki *hit = nullptr;
      if (y < LIST_Y - 6) {
        float best = 1e9f;
        for (const auto &w : wikis) {
          if (!w.placed) continue;
          float d = sqrtf((w.x - x) * (w.x - x) + (w.y - y) * (w.y - y)) - w.r;
          if (d < 12 && d < best) best = d, hit = &w;
        }
      } else if (y >= LIST_Y + 12 && y < LIST_Y + 12 + 5 * 22) {
        int want = (x >= 240 ? 5 : 0) + (y - LIST_Y - 12) / 22, n = 0;
        for (const auto &w : wikis)
          if (w.live && n++ == want) hit = &w;
      }
      if (hit) card_for(*hit, ms);
    }
  }
}

// ---- frame ---------------------------------------------------------------------------------------------
// Boot only asks for a start; the map's memory is taken on a later frame and tried again if it is refused.
inline void init() {
  colours();
  for (int &v : minh) v = -1;
  for (int &v : minb) v = -1;
  for (int &v : dayh) v = -1;
  for (int &v : dayb) v = -1;
  want_start = true;
}
inline bool start_step() {
  if (!map_layer) map_layer = (uint16_t *) heap_caps_malloc(MAP_W * MAP_H * 2, MALLOC_CAP_SPIRAM);
  if (!map_layer) return false;
  shade_rows(MAP_H);
  return true;
}
inline void frame() {
  if (!px::buf || !px::prev || !want_start) return;
  uint32_t ms = esphome::millis();
  float dt = std::min(0.5f, (ms - last_ms) / 1000.0f);
  last_ms = ms;
  if (!ready) ready = start_step();
  if (have && ms - rx_ms > 120000) have = false;  // the PC has gone quiet
  handle_touch(ms);
  if (card.open && ms - card.ms > 60000) card.open = false;
  step_stream(ms);
  slide = std::max(0.0f, slide - dt * 2.2f);
  shown_rate += (rate10 / 10.0f - shown_rate) * std::min(1.0f, dt * 1.2f);
  if (ready) shade_rows(8), settle(dt);
  for (int s = 0; s < 2; s++) step_busy(busy[s], view == V_BUSY && scope == s ? std::min(1.0f, dt * 3) : 1.0f);
  if (view == V_STREAM) draw_stream(ms);
  else if (view == V_PULSE) draw_pulse();
  else if (view == V_BUSY) draw_busy();
  else if (ready) draw_map(ms);
  else px::rect(0, TOP, px::W, STRIP - TOP, C_BG);
  if (view != V_MAP)  // rings only show on the map; let the rest expire quietly
    for (size_t i = 0; i < pulses.size();)
      if ((int32_t) (ms - pulses[i].at) > 2400) pulses.erase(pulses.begin() + i);
      else i++;
  draw_top();
  draw_strip(ms);
  if (card.open) draw_card();
  px::present();
}

}  // namespace wikilive
