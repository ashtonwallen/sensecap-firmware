// Lightning: the last hour of lightning around Portland, Maine, from GOES-19's Geostationary Lightning Mapper.
// Map (wxmap.h): coast, lakes, state and country lines, towns, range rings around Portland (the 30 mi ring,
// about as far as thunder carries, in amber). New strikes pop in as white flashes with a widening ring, at the
// rhythm they happened (each 20 s batch is replayed), then fade white > yellow > orange > red > plum over the hour.
// Top: source and strikes in view this hour, clock, range. Bottom strip: within 30 mi, distance/bearing of
// the latest strike and a live thunder countdown; otherwise the nearest strike within 300 mi and where it is;
// when it's quiet, NO STRIKES WITHIN 300 MI and the last one's time and place. Strikes-per-minute sparkline.
// Touch: tap anywhere for 50 / 150 / 400 mi.
// Full 480x480 through pixels.h (no LVGL). The PC companion (companion/sensecap/lightning.py) sends lines
// through the set_lightning action (tab-separated):
//   src <GLM|NO DATA> age_s / spark c50 c150 c400 / last label where / nearest id where / s id,x,y,age;...
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "wxmap.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace lightning {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "lightning.h must be included before pixels.h");

// ---- layout ---------------------------------------------------------------------------------
static const int MAP_H = 380, CX = 240, CY = 190;
static const float RANGES[3] = {50, 150, 400};
static const float SOUND_S_PER_MI = 4.69f;   // 343 m/s
static const float CLOSE_MI = 30, QUIET_MI = 300;
static const float DEG = 0.017453293f;

inline uint16_t C_SEA, C_RING, C_RING_T, C_THUNDER, C_COAST, C_LAKE, C_STATE, C_NATION, C_TOWN, C_HOME, C_TXT,
    C_DIM, C_FAINT, C_PANEL, C_RULE, C_SHADOW, C_OK, C_NONE, C_AMBER, C_SPARK, C_SPARK_NOW;
static const uint32_t AGE_COL[6] = {0xFFFFFF, 0xFFE45C, 0xFFB13C, 0xFF6A3C, 0xD8345A, 0x5A2A6A};
static const float AGE_MIN[6] = {0, 1, 5, 15, 30, 60};
inline uint16_t AGE_C[6];

inline void colours() {
  C_SEA = px::hex(0x08131F);
  C_RING = px::hex(0x1B2D40);
  C_RING_T = px::hex(0x3E5670);
  C_THUNDER = px::hex(0x5A4420);
  C_COAST = px::hex(0x4F8A78);
  C_LAKE = px::hex(0x3F6F82);
  C_STATE = px::hex(0x34465C);
  C_NATION = px::hex(0x5A6B82);
  C_TOWN = px::hex(0x8A9BB0);
  C_HOME = px::hex(0xFFFFFF);
  C_TXT = px::hex(0xEEF2F6);
  C_DIM = px::hex(0x8A9BB0);
  C_FAINT = px::hex(0x50627A);
  C_PANEL = px::hex(0x0D1925);
  C_RULE = px::hex(0x233649);
  C_SHADOW = px::hex(0x02060A);
  C_OK = px::hex(0x7CF08A);
  C_NONE = px::hex(0xFF6B5E);
  C_AMBER = px::hex(0xFFB547);
  C_SPARK = px::hex(0xC9A23A);
  C_SPARK_NOW = px::hex(0xFFE45C);
  for (int i = 0; i < 6; i++) AGE_C[i] = px::hex(AGE_COL[i]);
}

// ---- state ----------------------------------------------------------------------------------
struct Strike {
  uint32_t id;
  float x, y, d;        // miles east/north of Portland, distance
  uint32_t t_ms;        // when it happened, in millis()
  uint32_t reveal_ms;   // when it pops in on screen
};
inline std::vector<Strike> strikes;   // sorted by id
inline uint32_t max_id = 0;
inline bool got_batch = false;
inline std::string source = "WAITING", last_label, last_where, near_where;
inline uint32_t near_id = 0;
inline int spark[3][60];
inline int range_i = 1;
inline bool bg_dirty = true;
inline uint16_t *bg = nullptr;
inline uint32_t rx_ms = 0;
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0;

// ---- helpers ----------------------------------------------------------------------------------
inline int tw(const std::string &s, int sc) { return s.empty() ? 0 : px::text_width(s.c_str(), sc); }
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_sh(int x, int y, const std::string &s, uint16_t c, int sc) {
  px::text(x + sc / 2 + 1, y + sc / 2 + 1, s.c_str(), C_SHADOW, sc);
  px::text(x, y, s.c_str(), c, sc);
}
inline void txt_r(int xr, int y, const std::string &s, uint16_t c, int sc) { txt(xr - tw(s, sc), y, s, c, sc); }
inline std::string fit(const std::string &s, int sc, int w) {
  int n = (w + sc) / (6 * sc);
  return (int) s.size() > n ? s.substr(0, n) : s;
}

inline float ppm() { return 240.0f / RANGES[range_i]; }
inline void proj(float x, float y, float &sx, float &sy) {
  float k = ppm();
  sx = CX + x * k;
  sy = CY - y * k;
}

inline void circle(int cx, int cy, int r, uint16_t c, bool dashed = false) {
  int x = r, y = 0, err = 1 - r, n = 0;
  while (x >= y) {
    if (!dashed || (n / 3) % 2 == 0) {
      px::put(cx + x, cy + y, c); px::put(cx + y, cy + x, c); px::put(cx - y, cy + x, c); px::put(cx - x, cy + y, c);
      px::put(cx - x, cy - y, c); px::put(cx - y, cy - x, c); px::put(cx + y, cy - x, c); px::put(cx + x, cy - y, c);
    }
    y++, n++;
    if (err < 0) err += 2 * y + 1;
    else x--, err += 2 * (y - x) + 1;
  }
}

inline const char *compass(float x, float y) {
  static const char *N[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  float deg = atan2f(x, y) / DEG;
  if (deg < 0) deg += 360;
  return N[(int) ((deg + 22.5f) / 45) % 8];
}

inline std::string ago(uint32_t ms) {
  char b[24];
  uint32_t s = ms / 1000;
  if (s < 60) snprintf(b, sizeof b, "%u S AGO", (unsigned) s);
  else if (s < 3600) snprintf(b, sizeof b, "%u MIN AGO", (unsigned) (s / 60));
  else snprintf(b, sizeof b, "%u H AGO", (unsigned) (s / 3600));
  return b;
}

inline uint16_t age_colour(float mins) {
  if (mins <= 0) return AGE_C[0];
  for (int i = 1; i < 6; i++)
    if (mins < AGE_MIN[i]) return px::mix(AGE_C[i - 1], AGE_C[i], (mins - AGE_MIN[i - 1]) / (AGE_MIN[i] - AGE_MIN[i - 1]));
  return AGE_C[5];
}

// ---- background: map, rings, towns ---------------------------------------------------------------
inline void mline(int x0, int y0, int x1, int y1, uint16_t c) {
  if ((x0 < 0 && x1 < 0) || (x0 >= px::W && x1 >= px::W) || (y0 < 0 && y1 < 0) || (y0 >= MAP_H && y1 >= MAP_H)) return;
  if (abs(x1 - x0) > 2000 || abs(y1 - y0) > 2000) return;
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
  while (true) {
    if (x0 >= 0 && y0 >= 0 && x0 < px::W && y0 < MAP_H) px::buf[y0 * px::W + x0] = c;
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) err += dy, x0 += sx;
    if (e2 <= dx) err += dx, y0 += sy;
  }
}

struct Box {
  int x, y, w, h;
  bool hits(const Box &o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
};

inline void build_bg() {
  uint16_t *save = px::buf;
  px::buf = bg;
  px::fill(C_SEA);
  float k = ppm(), mpp = 1.0f / k;

  // range rings, 30 mi in amber
  static const float RINGS[3][4] = {{10, 30, 50, 0}, {30, 75, 150, 0}, {100, 200, 300, 400}};
  std::vector<Box> taken = {{0, 0, 170, 30}, {150, 0, 180, 30}, {330, 0, 150, 30}};
  for (int i = 0; i < 4; i++) {
    float r = RINGS[range_i][i];
    if (r <= 0) continue;
    bool thunder = r == CLOSE_MI;
    circle(CX, CY, (int) (r * k), thunder ? C_THUNDER : C_RING, !thunder && r < RANGES[range_i]);
    char b[8];
    snprintf(b, sizeof b, "%d", (int) r);
    int lx = CX + (int) (r * k * 0.707f) + 3, ly = CY + (int) (r * k * 0.707f) + 2;
    if (lx < px::W - 40 && ly < MAP_H - 16) {
      px::text(lx, ly, b, thunder ? C_AMBER : C_RING_T, 2);
      taken.push_back({lx, ly, tw(b, 2), 14});
    }
  }

  // lines
  for (int r = 0; r < wxmap::NRUNS; r++) {
    const wxmap::Run &run = wxmap::RUNS[r];
    if ((run.layer == 0 && mpp >= 0.45f) || (run.layer == 1 && mpp < 0.45f)) continue;
    uint16_t c = run.layer <= 1 ? C_COAST : run.layer == 2 ? C_LAKE : run.layer == 3 ? C_STATE : C_NATION;
    int lx = 0, ly = 0;
    for (int i = 0; i < run.count; i++) {
      int sx = (int) lroundf(CX + wxmap::PTS[(run.start + i) * 2] * 0.1f * k);
      int sy = (int) lroundf(CY - wxmap::PTS[(run.start + i) * 2 + 1] * 0.1f * k);
      if (i) mline(lx, ly, sx, sy, c);
      lx = sx, ly = sy;
    }
  }

  // towns, Portland first
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < wxmap::NTOWNS; i++) {
      const wxmap::Town &t = wxmap::TOWNS[i];
      bool home = i == 0;
      if ((pass == 0) != home) continue;
      if ((t.tier == 0 && mpp >= 0.45f) || (t.tier == 1 && mpp >= 1.5f)) continue;
      int sx = (int) lroundf(CX + t.x * 0.1f * k), sy = (int) lroundf(CY - t.y * 0.1f * k);
      if (sx < 4 || sy < 4 || sx >= px::W - 4 || sy >= MAP_H - 4) continue;
      std::string n = t.name;
      int w = tw(n, 2) + 4;
      Box cand[2] = {{sx + 8, sy - 7, w, 15}, {sx - 8 - w, sy - 7, w, 15}};
      int pick = -1;
      for (int c = 0; c < 2 && pick < 0; c++) {
        Box &b = cand[c];
        if (b.x < 0 || b.x + b.w > px::W || b.y < 0 || b.y + b.h > MAP_H) continue;
        bool clash = false;
        for (auto &o : taken)
          if (b.hits(o)) clash = true;
        if (!clash) pick = c;
      }
      if (home) {
        px::disc(sx, sy, 2, C_HOME);
        circle(sx, sy, 6, C_HOME);
        if (pick < 0) pick = 0;
      } else {
        if (pick < 0) continue;
        px::rect(sx - 1, sy - 1, 3, 3, C_TOWN);
      }
      Box b = cand[pick];
      taken.push_back(b);
      taken.push_back({sx - 3, sy - 3, 7, 7});
      txt_sh(b.x + 2, b.y + 1, n, home ? C_HOME : C_TOWN, 2);
    }

  px::rect(0, MAP_H, px::W, px::H - MAP_H, C_PANEL);
  px::hline(0, MAP_H, px::W, C_RULE);
  px::buf = save;
  bg_dirty = false;
}

// ---- strikes ----------------------------------------------------------------------------------
inline void draw_strikes(uint32_t now) {
  // oldest first so the newest sit on top
  for (auto it = strikes.begin(); it != strikes.end(); ++it) {
    const Strike &s = *it;
    if ((int32_t) (now - s.reveal_ms) < 0) continue;
    float sx, sy;
    proj(s.x, s.y, sx, sy);
    int x = (int) lroundf(sx), y = (int) lroundf(sy);
    if (x < -30 || x > px::W + 30 || y < -30 || y > MAP_H + 30) continue;
    float mins = (now - s.t_ms) / 60000.0f;
    uint16_t c = age_colour(mins);
    uint32_t since = now - s.reveal_ms;
    if (since < 1200) {
      // the flash: a white burst and a widening ring
      float t = since / 1200.0f;
      int r = 4 + (int) (t * 22);
      uint16_t rc = px::mix(C_HOME, C_SEA, t);
      circle(x, y, r, rc);
      circle(x, y, r + 1, px::mix(rc, C_SEA, 0.5f));
      if (since < 300) {
        for (int j = -6; j <= 6; j++)
          for (int i = -6; i <= 6; i++) {
            int dd = i * i + j * j;
            if (dd <= 36 && y + j < MAP_H) px::add_light(x + i, y + j, 200 - dd * 5, 200 - dd * 5, 160 - dd * 4);
          }
      }
      px::disc(x, y, 3, C_HOME);
      continue;
    }
    if (y < 0 || y >= MAP_H) continue;
    if (mins < 10) {
      px::rect(x - 2, y - 1, 6, 4, C_SHADOW);
      px::rect(x - 1, y - 2, 4, 6, C_SHADOW);
      px::hline(x - 2, y, 5, c);
      px::vline(x, y - 2, 5, c);
      px::put(x, y, C_HOME);
    } else if (mins < 30) {
      px::rect(x - 1, y - 1, 3, 3, c);
    } else {
      px::rect(x, y, 2, 2, c);
    }
  }
}

// ---- readouts ----------------------------------------------------------------------------------
inline int in_view(uint32_t now) {
  int n = 0;
  for (auto &s : strikes)
    if (s.d <= RANGES[range_i] && (int32_t) (now - s.reveal_ms) >= 0) n++;
  return n;
}

inline void draw_top(uint32_t now) {
  uint16_t sc = source == "GLM" ? C_OK : source == "WAITING" ? C_DIM : C_NONE;
  txt_sh(8, 8, source, sc, 2);
  if (source == "GLM") txt_sh(8 + tw(source, 2) + 12, 8, std::to_string(in_view(now)), C_DIM, 2);
  char b[16];
  snprintf(b, sizeof b, "%d MI", (int) RANGES[range_i]);
  txt_sh(px::W - 8 - tw(b, 2), 8, b, C_TXT, 2);
  if (clock_ok) {
    snprintf(b, sizeof b, "%d:%02d", clock_h % 12 == 0 ? 12 : clock_h % 12, clock_m);
    txt_sh(CX - tw(b, 2) / 2, 8, b, C_DIM, 2);
  }
}

inline void draw_spark() {
  int y0 = MAP_H + 66, h = 28, x0 = 118;
  txt(12, y0 + 8, "PER MIN", C_FAINT, 2);
  int peak = 1;
  for (int i = 0; i < 60; i++) peak = std::max(peak, spark[range_i][i]);
  int scale = std::max(peak, 5);
  for (int i = 0; i < 60; i++) {
    int v = spark[range_i][i];
    int bh = v ? std::max(2, v * h / scale) : 1;
    px::rect(x0 + i * 5, y0 + h - bh, 4, bh, v ? (i >= 55 ? C_SPARK_NOW : C_SPARK) : C_RULE);
  }
  char b[16];
  snprintf(b, sizeof b, "%d", peak > 1 || spark[range_i][59] ? peak : 0);
  int now_v = spark[range_i][59] + spark[range_i][58];
  txt_r(px::W - 12, y0 + 8, b, now_v ? C_SPARK_NOW : C_DIM, 2);
}

inline void draw_strip(uint32_t now) {
  int y1 = MAP_H + 10, y2 = MAP_H + 38;
  if (source == "WAITING") {
    txt(12, y1, "WAITING FOR PC", C_FAINT, 3);
    return;
  }
  // the latest strike within 30 mi in the last 15 min, and the next thunder to arrive
  const Strike *close = nullptr, *thunder = nullptr;
  float next = 1e9;
  int nclose = 0;
  const Strike *nearest = nullptr;
  for (auto &s : strikes) {
    if ((int32_t) (now - s.reveal_ms) < 0) continue;
    float age = (now - s.t_ms) / 1000.0f;
    if (s.d <= CLOSE_MI && age < 900) {
      nclose++;
      if (!close || s.t_ms > close->t_ms) close = &s;
      float rem = s.d * SOUND_S_PER_MI - age;
      if (rem > 0 && rem < next) next = rem, thunder = &s;
    }
  }
  // nearest within 300 mi: from the last 15 min if any, else from the hour
  for (int pass = 0; pass < 2 && !nearest; pass++)
    for (auto &s : strikes) {
      if ((int32_t) (now - s.reveal_ms) < 0 || s.d > QUIET_MI) continue;
      if (pass == 0 && now - s.t_ms >= 900000) continue;
      if (!nearest || s.d < nearest->d) nearest = &s;
    }
  char b[64];
  if (close) {
    float mins = (now - close->t_ms) / 60000.0f;
    snprintf(b, sizeof b, "%d MI %s", (int) lroundf(close->d), compass(close->x, close->y));
    txt(12, y1, b, age_colour(std::min(mins, 10.0f)), 3);
    txt_r(px::W - 12, y1 + 4, ago(now - close->t_ms), C_DIM, 2);
    if (thunder) {
      snprintf(b, sizeof b, "THUNDER IN %d S", (int) ceilf(next));
      txt(12, y2, b, C_AMBER, 3);
    } else {
      snprintf(b, sizeof b, "%d WITHIN 30 MI, 15 MIN", nclose);
      txt(12, y2 + 4, b, C_DIM, 2);
    }
  } else if (nearest) {
    snprintf(b, sizeof b, "NEAREST %d MI %s", (int) lroundf(nearest->d), compass(nearest->x, nearest->y));
    float mins = (now - nearest->t_ms) / 60000.0f;
    txt(12, y1, b, age_colour(std::max(mins, 1.0f)), 3);
    txt_r(px::W - 12, y1 + 4, ago(now - nearest->t_ms), C_DIM, 2);
    if (nearest->id == near_id && !near_where.empty()) txt(12, y2 + 4, fit(near_where, 2, px::W - 24), C_DIM, 2);
  } else {
    txt(12, y1, "NO STRIKES WITHIN 300 MI", C_DIM, 3);
    std::string l = last_label.empty() || last_label == "-" ? std::string("LAST NONE ON RECORD")
                                                             : "LAST " + last_label + "  " + last_where;
    txt(12, y2 + 4, fit(l, 2, px::W - 24), C_FAINT, 2);
  }
  draw_spark();
}

// ---- data from the PC ---------------------------------------------------------------------------
inline void take_strikes(const std::string &body, uint32_t now) {
  std::vector<Strike> old;
  old.swap(strikes);  // sorted by id
  bool first = !got_batch;
  uint32_t new_max = 0;
  std::vector<Strike> fresh;
  size_t a = 0;
  while (a < body.size()) {
    size_t e = body.find(';', a);
    if (e == std::string::npos) e = body.size();
    const char *p = body.c_str() + a;
    char *q;
    Strike s;
    s.id = strtoul(p, &q, 10);
    if (*q == ',') s.x = strtof(q + 1, &q);
    if (*q == ',') s.y = strtof(q + 1, &q);
    float age = 0;
    if (*q == ',') age = strtof(q + 1, &q);
    a = e + 1;
    if (!s.id) continue;
    s.d = hypotf(s.x, s.y);
    auto it = std::lower_bound(old.begin(), old.end(), s.id, [](const Strike &o, uint32_t id) { return o.id < id; });
    if (it != old.end() && it->id == s.id) {
      s.t_ms = it->t_ms, s.reveal_ms = it->reveal_ms;
    } else {
      s.t_ms = now - (uint32_t) (age * 1000);
      s.reveal_ms = 0;  // set below for new ones
    }
    new_max = std::max(new_max, s.id);
    fresh.push_back(s);
  }
  if (!first && !fresh.empty() && new_max < max_id) first = true;  // the PC started numbering again
  // new strikes replay at the rhythm they happened, spread over the next ~20 s
  uint32_t t_min = 0xFFFFFFFF;
  for (auto &s : fresh)
    if (s.id > max_id && !first) t_min = std::min(t_min, s.t_ms);
  for (auto &s : fresh) {
    if (!first && s.id <= max_id) continue;
    if (first || now - s.t_ms > 120000) {
      s.reveal_ms = now - 2000;  // already old: shown at once, no burst
    } else {
      uint32_t off = s.t_ms - t_min;
      s.reveal_ms = now + std::min<uint32_t>(off, 25000);
    }
  }
  std::sort(fresh.begin(), fresh.end(), [](const Strike &l, const Strike &r) { return l.id < r.id; });
  strikes.swap(fresh);
  if (!fresh.empty()) max_id = new_max;
  got_batch = true;
}

inline void update(const std::string &data) {
  uint32_t now = esphome::millis();
  std::string f[5];
  size_t p = 0;
  while (p < data.size()) {
    size_t end = data.find('\n', p);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(p, end - p);
    p = end + 1;
    int n = px::split(line, f, 5);
    if (n >= 2 && f[0] == "src") {
      source = f[1];
    } else if (n >= 4 && f[0] == "spark") {
      for (int r = 0; r < 3; r++) {
        const char *s = f[1 + r].c_str();
        for (int i = 0; i < 60; i++) {
          char *q;
          spark[r][i] = (int) strtol(s, &q, 10);
          s = *q == ',' ? q + 1 : q;
        }
      }
    } else if (n >= 3 && f[0] == "last") {
      last_label = f[1], last_where = f[2];
    } else if (n >= 3 && f[0] == "nearest") {
      near_id = strtoul(f[1].c_str(), nullptr, 10), near_where = f[2];
    } else if (n >= 1 && f[0] == "s") {
      take_strikes(n >= 2 ? f[1] : std::string(), now);
    }
  }
  rx_ms = now;
}

inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

// ---- entry points ---------------------------------------------------------------------------------
inline void init() {
  colours();
  bg = (uint16_t *) heap_caps_malloc(px::W * px::H * 2, MALLOC_CAP_SPIRAM);
  bg_dirty = true;
}

inline void frame() {
  if (!bg) return;
  uint32_t now = esphome::millis();
  px::Event e = px::poll();
  if (e == px::TAP) {
    range_i = (range_i + 1) % 3;
    bg_dirty = true;
  }
  if (rx_ms && now - rx_ms > 180000) source = "NO DATA";
  // drop strikes older than an hour on our own if the PC goes quiet
  if (!strikes.empty() && now - strikes.front().t_ms > 3600000)
    strikes.erase(std::remove_if(strikes.begin(), strikes.end(), [now](const Strike &s) { return now - s.t_ms > 3600000; }),
                  strikes.end());
  if (bg_dirty) build_bg();
  memcpy(px::buf, bg, px::W * px::H * 2);
  draw_strikes(now);
  draw_top(now);
  px::rect(0, MAP_H + 1, px::W, px::H - MAP_H - 1, C_PANEL);
  draw_strip(now);
  px::present();
}

}  // namespace lightning
