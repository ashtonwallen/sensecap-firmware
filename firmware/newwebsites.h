// New Websites: the world's HTTPS certificates as they are written to the public transparency logs.
// STREAM names fall down the screen as they are logged: a site's own domain is large, a subdomain small,
//        the ending coloured by kind (.com/.net/.org, a country, one of the new endings, a hosted page).
// MAP    each certificate in the sample rings its country; endings without a country sit underneath.
// CHARTS the busiest endings and issuers of the last hour racing, and the rate over the last day.
// Bottom strip: log entries a second across all logs, the last hour, the log being read.
// Touch: swipe left/right (or tap a name at the top) for the view; tap a name, a country or an ending for
// its card, tap again to close.
// Full 480x480 through pixels.h (no LVGL). Data comes from companion/sensecap/newwebsites.py through the
// set_newwebsites action; the line formats are listed at the top of that file.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "newwebsites_map.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace newwebsites {

static_assert(px::W == 480 && px::SCALE == 1, "newwebsites.h must be included before pixels.h");

constexpr int TOP = 26, STRIP = 412, LANES = 14, LANE_H = 25, LANE_Y = 32;
constexpr int MAP_Y = 30, GEN_Y = 232, NGEN = 10;

struct Name {
  std::string name, issuer, log;
  int off = 0, sans = 1, group = 0;
  char kind = 'A';
  uint32_t t = 0, born = 0;
};
struct Count { std::string key; int n; };
struct Bar { std::string key; int n = 0; float y = 0, w = 0; bool live = false; };
struct Pulse { char tld[14]; uint32_t at; };

inline std::vector<Name> waiting, lanes;
inline std::vector<Count> tlds, issuers, ccs;
inline std::vector<Bar> tld_bars, iss_bars;
inline std::vector<Pulse> pulses;
inline int sample = 0, minute[60], day[144], logs = 0, utc_off = 0, view = 0;
inline float rate = 0, shown_rate = 0, slide = 0;
inline std::string log_name;
inline uint32_t epoch0 = 0, ms0 = 0, next_ms = 0, last_ms = 0, card_ms = 0;
inline bool have = false, card = false;
inline Name card_name;
inline std::string card_tld;  // a country or ending card when card_name is empty
inline uint16_t *map_layer = nullptr;

inline uint16_t C_BG, C_PANEL, C_RULE, C_TXT, C_DIM, C_FAINT, C_LAND, C_GROUP[4], C_ISS;
inline void colours() {
  C_BG = px::hex(0x0A0F15), C_PANEL = px::hex(0x151E27), C_RULE = px::hex(0x283542), C_TXT = px::hex(0xEEF2EA);
  C_DIM = px::hex(0x9AA9AE), C_FAINT = px::hex(0x5A6A72), C_LAND = px::hex(0x1B2A35), C_ISS = px::hex(0x8FA6F2);
  C_GROUP[0] = px::hex(0xF2CC60);  // .com .net .org and the other old endings
  C_GROUP[1] = px::hex(0x58D0E4);  // a country
  C_GROUP[2] = px::hex(0xEE86C6);  // the new endings
  C_GROUP[3] = px::hex(0x8CD878);  // a page on someone else's service
}

// ---- helpers -------------------------------------------------------------------------------------------
inline uint32_t now_s() { return epoch0 + (esphome::millis() - ms0) / 1000; }
inline int tw(const std::string &s, int sc = 1) { return (int) s.size() * 6 * sc - sc; }
inline std::string fit(const std::string &s, int width, int sc = 1) {
  int n = std::max(0, (width + sc) / (6 * sc));
  return (int) s.size() > n ? s.substr(0, n) : s;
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
inline std::string clock_text(uint32_t t, bool seconds) {
  uint32_t s = (uint32_t) ((int64_t) t + utc_off) % 86400;
  return seconds ? fmt("%02u:%02u:%02u", s / 3600, s / 60 % 60, s % 60) : fmt("%02u:%02u", s / 3600, s / 60 % 60);
}
inline std::string upper(std::string s) {
  for (auto &c : s)
    if (c >= 'a' && c <= 'z') c -= 32;
  return s;
}
inline const Country *country(const std::string &tld) {
  if (tld.size() != 2) return nullptr;
  for (const auto &c : COUNTRIES)
    if (tld == c.code) return &c;
  return nullptr;
}
inline int group_of(const std::string &tld) {
  static const char *old[] = {"com", "net", "org", "info", "biz", "edu", "gov", "mil", "int"};
  for (auto o : old)
    if (tld == o) return 0;
  return country(tld) ? 1 : 2;
}
inline std::string ending(const std::string &name) {
  size_t dot = name.rfind('.');
  return dot == std::string::npos ? name : name.substr(dot + 1);
}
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

// ---- data ----------------------------------------------------------------------------------------------
inline void pairs(const std::string &field, std::vector<Count> &out, size_t most) {
  out.clear();
  size_t pos = 0;
  while (pos < field.size() && out.size() < most) {
    size_t end = field.find(',', pos);
    if (end == std::string::npos) end = field.size();
    size_t colon = field.rfind(':', end);
    if (colon != std::string::npos && colon > pos) out.push_back({field.substr(pos, colon - pos), atoi(field.c_str() + colon + 1)});
    pos = end + 1;
  }
}
inline void numbers(const std::string &field, int *out, int n) {
  size_t pos = 0;
  for (int i = 0; i < n; i++) {
    out[i] = pos < field.size() ? atoi(field.c_str() + pos) : -1;
    size_t end = field.find(',', pos);
    pos = end == std::string::npos ? field.size() : end + 1;
  }
}
inline void race(std::vector<Bar> &bars, const std::vector<Count> &now, size_t rows) {
  for (auto &b : bars) b.live = false;
  for (size_t i = 0; i < now.size() && i < rows; i++) {
    Bar *found = nullptr;
    for (auto &b : bars)
      if (b.key == now[i].key) found = &b;
    if (!found) {
      Bar b;
      b.key = now[i].key, b.y = rows;  // a newcomer climbs in from the bottom
      bars.push_back(b);
      found = &bars.back();
    }
    found->n = now[i].n, found->live = true;
  }
  for (size_t i = 0; i < bars.size();)
    if (!bars[i].live && bars[i].y >= rows - 0.05f) bars.erase(bars.begin() + i);
    else i++;
}
inline void update(const std::string &data) {
  std::string f[8];
  size_t pos = 0;
  uint32_t ms = esphome::millis();
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 8);
    pos = end + 1;
    if (f[0] == "now" && n >= 3) {
      epoch0 = strtoul(f[1].c_str(), nullptr, 10), ms0 = ms, utc_off = atoi(f[2].c_str()), have = true;
    } else if (f[0] == "rate" && n >= 4) {
      rate = atoi(f[1].c_str()) / 10.0f, logs = atoi(f[2].c_str()), log_name = f[3];
    } else if (f[0] == "n" && n >= 7 && waiting.size() < 40) {
      Name m;
      m.name = f[1], m.off = std::max(0, std::min((int) f[1].size(), atoi(f[2].c_str()))), m.kind = f[3].empty() ? 'A' : f[3][0];
      m.issuer = f[4], m.sans = std::max(1, atoi(f[5].c_str())), m.t = strtoul(f[6].c_str(), nullptr, 10);
      m.group = m.kind == 'H' ? 3 : group_of(ending(m.name)), m.log = log_name;
      waiting.push_back(m);
    } else if (f[0] == "tick" && n >= 2) {
      std::vector<Count> got;
      pairs(f[1], got, 40);
      for (const auto &g : got)
        for (int k = 0; k < std::min(g.n, 8) && pulses.size() < 90; k++) {  // spread over the time until the next sample
          Pulse p;
          snprintf(p.tld, sizeof(p.tld), "%s", g.key.c_str());
          p.at = ms + px::rnd() % 11500;
          pulses.push_back(p);
        }
    } else if (f[0] == "tlds" && n >= 3) {
      sample = atoi(f[1].c_str());
      pairs(f[2], tlds, 24);
      race(tld_bars, tlds, 8);
    } else if (f[0] == "iss" && n >= 2) {
      pairs(f[1], issuers, 8);
      race(iss_bars, issuers, 6);
    } else if (f[0] == "cc" && n >= 2) {
      pairs(f[1], ccs, 60);
    } else if (f[0] == "min" && n >= 2) {
      numbers(f[1], minute, 60);
    } else if (f[0] == "day" && n >= 2) {
      numbers(f[1], day, 144);
    }
  }
}

// ---- stream --------------------------------------------------------------------------------------------
inline void step_stream(uint32_t ms) {
  if (card || waiting.empty() || ms < next_ms) return;
  Name m = waiting.front();
  waiting.erase(waiting.begin());
  m.born = ms;
  lanes.insert(lanes.begin(), m);
  if ((int) lanes.size() > LANES + 1) lanes.pop_back();
  slide = 1;
  // keep pace with what is waiting: quicker when the queue is long, never a blur
  next_ms = ms + std::max(450, std::min(2600, 12000 / ((int) waiting.size() + 1)));
}
inline void draw_name(const Name &m, int x, int y, float fade, bool flash) {
  int sc = m.kind == 'S' ? 1 : 2, room = px::W - 12 - x - (tw(m.issuer) + 14);
  std::string s = fit(m.name, room, sc);
  int yy = y + (sc == 1 ? 9 : 5);
  size_t dot = m.name.rfind('.');
  uint16_t dim = px::mix(C_DIM, C_BG, fade * 0.8f + 0.15f), bright = px::mix(flash ? px::hex(0xFFFFFF) : C_TXT, C_BG, fade);
  uint16_t tint = px::mix(C_GROUP[m.group], C_BG, fade);
  for (size_t i = 0; i < s.size(); i++) {  // subdomain quiet, the registered name bright, the ending in its colour
    char one[2] = {s[i], 0};
    uint16_t c = (int) i < m.off ? dim : (dot != std::string::npos && i >= dot ? tint : bright);
    px::text(x + (int) i * 6 * sc, yy, one, c, sc);
  }
  txt_r(px::W - 8, y + 9, m.issuer, px::mix(C_FAINT, C_BG, fade * 0.7f));
}
inline void draw_stream(uint32_t ms) {
  px::rect(0, TOP, px::W, STRIP - TOP, C_BG);
  float s = ease(slide);
  for (int i = 0; i < (int) lanes.size(); i++) {
    const Name &m = lanes[i];
    int y = LANE_Y + (int) lroundf((i - s) * LANE_H);
    if (y < TOP - LANE_H || y + LANE_H > LANE_Y + LANES * LANE_H + 2) continue;
    float fade = std::max(0.0f, (i - s - 6) / 10.0f);
    uint32_t age = ms - m.born;
    int r = 3 + std::min(5, (int) (log2f((float) m.sans) * 1.6f));
    int cx = 14, cy = y + LANE_H / 2;
    soft_disc(cx, cy, r, C_GROUP[m.group], 1 - fade);
    if (age < 700) ring(cx, cy, r + 2 + age / 50.0f, C_GROUP[m.group], 0.9f * (1 - age / 700.0f));  // pop
    draw_name(m, 30, y, fade, age < 220);
  }
  px::rect(0, 0, px::W, TOP, C_BG);  // the newest slides in from under the top bar
  int y = STRIP - 24;
  px::hline(8, y - 4, px::W - 16, C_RULE);
  static const char *what[4] = {".COM .NET .ORG", "COUNTRY", "NEW ENDING", "HOSTED PAGE"};
  int x = 8;
  for (int g = 0; g < 4; g++) {
    px::disc(x + 3, y + 3, 3, C_GROUP[g]);
    txt(x + 10, y, what[g], C_DIM);
    x += tw(what[g]) + 28;
  }
  txt(8, y + 12, "LARGE: A SITE'S OWN DOMAIN   SMALL: SUBDOMAIN   DOT: NAMES ON THE CERTIFICATE", C_FAINT);
}

// ---- map -----------------------------------------------------------------------------------------------
inline void build_map() {
  for (int y = 0; y < MAP_H; y++)
    for (int x = 0; x < MAP_W; x++) {
      int i = y * MAP_W + x;
      bool land = (MAP_LAND[i >> 3] >> (i & 7)) & 1;
      map_layer[i] = land ? ((x + y) & 1 ? C_LAND : px::hex(0x1F303C)) : C_BG;
    }
}
inline int count_of(const std::vector<Count> &list, const std::string &key) {
  for (const auto &c : list)
    if (c.key == key) return c.n;
  return 0;
}
inline std::vector<Count> generic_endings() {
  std::vector<Count> out;
  for (const auto &t : tlds)
    if (!country(t.key) && (int) out.size() < NGEN) out.push_back(t);
  return out;
}
inline void generic_spot(int i, int &x, int &y) { x = 48 + (i % 5) * 96, y = GEN_Y + 42 + (i / 5) * 86; }
struct Box { int x0, y0, x1, y1; };
inline void draw_map(uint32_t ms) {
  px::rect(0, TOP, px::W, STRIP - TOP, C_BG);
  memcpy(px::buf + MAP_Y * px::W, map_layer, MAP_W * MAP_H * 2);
  std::vector<Count> gen = generic_endings();
  int top = 1;
  for (const auto &c : ccs) top = std::max(top, country(c.key) ? c.n : 0);
  // countries: a dot sized by the last hour, the busiest named
  std::vector<Box> boxes;
  int named = 0;
  for (const auto &c : ccs) {
    const Country *k = country(c.key);
    if (!k) continue;
    int r = 1 + std::min(7, (int) (log2f(c.n + 1.0f) * 1.3f));
    soft_disc(k->x, MAP_Y + k->y, r + 2, C_GROUP[1], 0.25f);
    px::disc(k->x, MAP_Y + k->y, r, C_GROUP[1]);
    if (named >= 12) continue;
    std::string label = upper(c.key);
    int lx = k->x + r + 3, ly = MAP_Y + k->y - 3, w = tw(label);
    if (lx + w > px::W - 2) lx = k->x - r - 3 - w;
    bool clear = true;
    for (const auto &b : boxes) clear = clear && !(lx < b.x1 && lx + w > b.x0 && ly < b.y1 && ly + 8 > b.y0);
    if (!clear) continue;
    boxes.push_back({lx - 2, ly - 2, lx + w + 2, ly + 9});
    txt(lx, ly, label, C_TXT);
    named++;
  }
  // endings that belong to no country
  px::hline(8, GEN_Y - 12, px::W - 16, C_RULE);
  txt(8, GEN_Y - 6, "ENDINGS WITHOUT A COUNTRY, SHARE OF THE LAST HOUR", C_FAINT);
  for (int i = 0; i < (int) gen.size(); i++) {
    int x, y, g = group_of(gen[i].key);
    generic_spot(i, x, y);
    float share = sample ? gen[i].n / (float) sample : 0;
    int r = 5 + (int) (sqrtf(share) * 36);
    soft_disc(x, y, r + 3, C_GROUP[g], 0.22f);
    px::disc(x, y, r, px::mix(C_GROUP[g], C_BG, 0.25f));
    std::string label = "." + upper(gen[i].key);
    txt_c(x, y + 34, fit(label, 92), C_TXT);
    txt_c(x, y + 45, share >= 0.1f ? fmt("%.0f%%", share * 100) : fmt("%.1f%%", share * 100), C_DIM);
  }
  // one ring per certificate in the sample
  for (size_t i = 0; i < pulses.size();) {
    const Pulse &p = pulses[i];
    if ((int32_t) (ms - p.at) < 0) { i++; continue; }
    uint32_t age = ms - p.at;
    if (age > 1300) { pulses.erase(pulses.begin() + i); continue; }
    int x = -1, y = 0, g = 1;
    std::string tld = p.tld;
    if (const Country *k = country(tld)) x = k->x, y = MAP_Y + k->y;
    else
      for (int j = 0; j < (int) gen.size(); j++)
        if (gen[j].key == tld) generic_spot(j, x, y), g = group_of(tld);
    if (x >= 0) {
      float t = age / 1300.0f;
      ring(x, y, 3 + t * 22, C_GROUP[g], 0.95f * (1 - t));
      ring(x, y, 4 + t * 22, C_GROUP[g], 0.5f * (1 - t));
    }
    i++;
  }
  if (!sample) txt(8, GEN_Y + 60, "COUNTING THE FIRST SAMPLES", C_DIM, 2);
}

// ---- charts --------------------------------------------------------------------------------------------
inline void draw_bars(std::vector<Bar> &bars, int rows, int y0, int label_w, bool endings, float dt) {
  int top = 1;
  for (const auto &b : bars)
    if (b.live) top = std::max(top, b.n);
  // rank among the live ones
  for (auto &b : bars) {
    int rank = rows;
    if (b.live) {
      rank = 0;
      for (const auto &o : bars)
        if (o.live && (o.n > b.n || (o.n == b.n && &o < &b))) rank++;
    }
    float k = std::min(1.0f, dt * 5);
    b.y += (rank - b.y) * k;
    b.w += ((b.live ? b.n / (float) top : 0) - b.w) * k;
  }
  int x0 = 12 + label_w, room = px::W - 78 - x0;
  for (const auto &b : bars) {
    int y = y0 + (int) lroundf(b.y * 19);
    if (b.y > rows - 0.6f) continue;
    uint16_t c = endings ? C_GROUP[group_of(b.key)] : C_ISS;
    txt(8, y + 1, fit(endings ? "." + upper(b.key) : b.key, label_w, 2), C_TXT, 2);
    px::rect(x0, y + 1, room, 14, C_PANEL);
    px::rect(x0, y + 1, std::max(2, (int) (b.w * room)), 14, c);
    float share = sample ? b.n * 100.0f / sample : 0;
    txt_r(px::W - 8, y + 1, share >= 10 ? fmt("%.0f%%", share) : fmt("%.1f%%", share), C_DIM, 2);
  }
}
inline void draw_charts(uint32_t ms, float dt) {
  px::rect(0, TOP, px::W, STRIP - TOP, C_BG);
  txt(8, TOP + 6, "BUSIEST ENDINGS, LAST HOUR", C_DIM);
  draw_bars(tld_bars, 8, TOP + 18, 72, true, dt);
  int y = TOP + 18 + 8 * 19 + 6;
  px::hline(8, y - 3, px::W - 16, C_RULE);
  txt(8, y + 2, "WHO ISSUED THEM", C_DIM);
  draw_bars(iss_bars, 6, y + 14, 160, false, dt);
  y += 14 + 6 * 19 + 6;
  px::hline(8, y - 3, px::W - 16, C_RULE);
  txt(8, y + 2, "LOG ENTRIES A SECOND, LAST 24 HOURS", C_DIM);
  // 144 ten-minute readings, 3 px each
  int gx = 8, gy = y + 14, gh = STRIP - 14 - gy, lo = 1 << 30, hi = 0;
  for (int v : day)
    if (v >= 0) lo = std::min(lo, v), hi = std::max(hi, v);
  if (hi <= 0) {
    txt(gx, gy + gh / 2 - 4, "FILLS IN OVER THE FIRST DAY", C_FAINT);
  } else {
    int base = std::max(0, lo - (hi - lo) / 3 - 1), span = std::max(1, hi - base);
    uint32_t ten = now_s() / 600;
    for (int i = 0; i < 144; i++) {
      uint32_t local = (uint32_t) ((int64_t) (ten - 143 + i) * 600 + utc_off) % 86400;
      if (local % 21600 == 0) {
        px::vline(gx + i * 3, gy, gh, C_RULE);
        if (i < 134) txt(gx + i * 3 + 3, gy + gh + 3, fmt("%02u:00", local / 3600), C_FAINT);
      }
      if (day[i] < 0) continue;
      int h = 2 + (day[i] - base) * (gh - 4) / span;
      px::rect(gx + i * 3, gy + gh - h, 3, h, px::mix(C_GROUP[1], C_BG, 0.55f));
      px::rect(gx + i * 3, gy + gh - h, 3, 2, C_GROUP[1]);
    }
    txt_r(px::W - 4, gy, thousands(hi), C_DIM), txt_r(px::W - 4, gy + gh - 8, thousands(lo), C_FAINT);
  }
}

// ---- top, strip, card ----------------------------------------------------------------------------------
inline void draw_top() {
  px::rect(0, 0, px::W, TOP, C_BG);
  px::hline(0, TOP - 1, px::W, C_RULE);
  static const char *names[3] = {"STREAM", "MAP", "CHARTS"};
  int x = 8;
  for (int v = 0; v < 3; v++) {
    txt(x, 6, names[v], v == view ? C_TXT : C_FAINT, 2);
    if (v == view) px::rect(x, 22, tw(names[v], 2), 2, C_GROUP[0]);
    x += tw(names[v], 2) + 16;
  }
  if (have) txt_r(px::W - 8, 6, clock_text(now_s(), true), C_DIM, 2);
}
inline void draw_strip() {
  px::rect(0, STRIP, px::W, px::H - STRIP, C_BG);
  px::hline(0, STRIP, px::W, C_RULE);
  if (!have) {
    txt(8, STRIP + 26, "WAITING FOR COMPANION", C_GROUP[0], 2);
    return;
  }
  txt(8, STRIP + 8, rate > 0 ? thousands((int) shown_rate) : "-", C_TXT, 4);
  int x = 8 + tw(rate > 0 ? thousands((int) shown_rate) : "-", 4) + 10;
  txt(x, STRIP + 10, "LOG ENTRIES", C_DIM), txt(x, STRIP + 22, "A SECOND", C_DIM);
  txt(8, STRIP + 44, fit(thousands((int) (shown_rate * 60)) + fmt(" A MINUTE, %d LOGS", logs), 270), C_DIM);
  txt(8, STRIP + 56, fit("READING " + log_name, 270), C_FAINT);
  // the last hour, a bar a minute
  int gx = 292, gy = STRIP + 8, gh = 40, lo = 1 << 30, hi = 0;
  for (int v : minute)
    if (v >= 0) lo = std::min(lo, v), hi = std::max(hi, v);
  int base = hi > 0 ? std::max(0, lo - (hi - lo) / 2 - hi / 20) : 0, span = std::max(1, hi - base);
  for (int i = 0; i < 60; i++) {
    px::rect(gx + i * 3, gy + gh - 1, 2, 1, C_RULE);
    if (minute[i] < 0) continue;
    int h = 2 + (minute[i] - base) * (gh - 2) / span;
    px::rect(gx + i * 3, gy + gh - h, 2, h, i == 59 ? C_GROUP[0] : px::mix(C_GROUP[0], C_BG, 0.45f));
  }
  txt(gx, STRIP + 56, "LAST HOUR", C_FAINT);
  if (hi > 0) txt_r(gx + 179, STRIP + 56, thousands(lo) + " - " + thousands(hi), C_FAINT);
}
inline void card_row(int y, const char *key, const std::string &value, uint16_t c) {
  txt(24, y + 4, key, C_FAINT);
  txt(150, y, fit(value, 306, 2), c, 2);
}
inline void draw_card() {
  int y = 130, h = card_name.name.empty() ? 150 : 214;
  px::rect(10, y, px::W - 20, h, C_PANEL);
  for (int k = 0; k < 2; k++) {
    px::hline(10, y + k, px::W - 20, C_RULE), px::hline(10, y + h - 1 - k, px::W - 20, C_RULE);
    px::vline(10 + k, y, h, C_RULE), px::vline(px::W - 11 - k, y, h, C_RULE);
  }
  if (card_name.name.empty()) {  // a country or an ending
    const Country *k = country(card_tld);
    int g = group_of(card_tld), n = count_of(k ? ccs : tlds, card_tld);
    txt(24, y + 14, "." + upper(card_tld), C_GROUP[g], 3);
    card_row(y + 52, "KIND", k ? k->name : g == 0 ? "ONE OF THE FIRST ENDINGS" : "NEWER ENDING", C_TXT);
    card_row(y + 78, "LAST HOUR", thousands(n) + " OF " + thousands(sample) + " SAMPLED", C_TXT);
    card_row(y + 104, "SHARE", sample ? fmt("%.1f%%", n * 100.0f / sample) : std::string("-"), C_DIM);
    return;
  }
  const Name &m = card_name;
  std::string tld = ending(m.name), site = m.name.substr(m.off);
  bool wide = tw(m.name, 2) > 432;
  if (!wide) {
    Name copy = m;
    copy.kind = 'A', copy.issuer.clear();
    draw_name(copy, 24, y + 9, 0, false);
  } else {
    txt(24, y + 16, fit(m.name, 432), C_TXT);
  }
  const Country *k = country(tld);
  card_row(y + 44, "KIND", m.kind == 'S' ? "SUBDOMAIN" : m.kind == 'H' ? "PAGE ON A HOSTING SERVICE" : "A SITE'S OWN DOMAIN", C_TXT);
  card_row(y + 70, m.kind == 'S' ? "OF" : "ENDING", m.kind == 'S' ? site : "." + upper(tld) + (k ? std::string("  ") + k->name : ""), C_GROUP[m.group]);
  card_row(y + 96, "ISSUED BY", m.issuer, C_TXT);
  card_row(y + 122, "LOGGED", clock_text(m.t, true), C_TXT);
  card_row(y + 148, "NAMES ON IT", m.sans == 1 ? "THIS ONE ONLY" : fmt("%d", m.sans), C_DIM);
  card_row(y + 174, "LOG", m.log, C_DIM);
}

// ---- touch ---------------------------------------------------------------------------------------------
inline void set_view(int v) { view = (v + 3) % 3, card = false; }
inline void handle_touch(uint32_t ms) {
  px::Event e = px::poll();
  if (e == px::NONE) return;
  int x = px::event_x, y = px::event_y;
  if (card) {
    if (e == px::TAP) card = false;
    return;
  }
  if (e == px::SWIPE_LEFT) set_view(view + 1);
  else if (e == px::SWIPE_RIGHT) set_view(view - 1);
  else if (e == px::TAP) {
    if (y < TOP + 6) {
      set_view(x < 96 ? 0 : x < 150 ? 1 : x < 250 ? 2 : view);
    } else if (view == 0 && y >= LANE_Y && y < LANE_Y + LANES * LANE_H) {
      int i = (y - LANE_Y) / LANE_H;
      if (i < (int) lanes.size()) card_name = lanes[i], card = true, card_ms = ms;
    } else if (view == 1 && y < STRIP) {
      int best = 30 * 30;
      std::string hit;
      for (const auto &c : ccs)
        if (const Country *k = country(c.key)) {
          int dx = k->x - x, dy = MAP_Y + k->y - y, d = dx * dx + dy * dy;
          if (d < best) best = d, hit = c.key;
        }
      std::vector<Count> gen = generic_endings();
      for (int j = 0; j < (int) gen.size(); j++) {
        int gx, gy;
        generic_spot(j, gx, gy);
        int d = (gx - x) * (gx - x) + (gy - y) * (gy - y);
        if (d < best + 500) best = d - 500, hit = gen[j].key;
      }
      if (!hit.empty()) card_name = Name(), card_tld = hit, card = true, card_ms = ms;
    }
  }
}

// ---- frame ---------------------------------------------------------------------------------------------
inline void init() {
  colours();
  for (int &v : minute) v = -1;
  for (int &v : day) v = -1;
  map_layer = (uint16_t *) heap_caps_malloc(MAP_W * MAP_H * 2, MALLOC_CAP_SPIRAM);
  if (map_layer) build_map();
}
inline void frame() {
  if (!px::buf || !map_layer) return;
  uint32_t ms = esphome::millis();
  float dt = std::min(0.5f, (ms - last_ms) / 1000.0f);
  last_ms = ms;
  handle_touch(ms);
  if (card && ms - card_ms > 60000) card = false;
  step_stream(ms);
  slide = std::max(0.0f, slide - dt * 3.5f);
  shown_rate += (rate - shown_rate) * std::min(1.0f, dt * 1.5f);
  if (view == 0) draw_stream(ms);
  else if (view == 1) draw_map(ms);
  else draw_charts(ms, dt);
  if (view != 1)  // rings only show on the map; let the rest expire quietly
    for (size_t i = 0; i < pulses.size();)
      if ((int32_t) (ms - pulses[i].at) > 1300) pulses.erase(pulses.begin() + i);
      else i++;
  draw_top();
  draw_strip();
  if (card) draw_card();
  px::present();
}

}  // namespace newwebsites
