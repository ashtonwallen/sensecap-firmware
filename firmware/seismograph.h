// Seismograph: live ground motion from three seismometers, drawn the way an observatory would.
// DRUM  a paper helicorder: one row per 15 (or 30) minutes, newest at the bottom, the pen at the end of the
//       last row. Pale shading is everything the ground does (mostly ocean waves and traffic); the ink line is
//       the slow 15-80 s waves that distant earthquakes send. Predicted P, S and surface arrivals of listed
//       earthquakes are ticked on the paper ahead of time; detections are flagged where they happened.
// PEN   the last 100 seconds on a strip chart, a few seconds behind the ground.
// NOISE a day of the spectrum: ocean swell and waves, traffic by day and night, against what is typical.
// Bottom strip: station, ground velocity now, noise against typical, last detection.
// Touch: swipe left/right (or tap a name at the top) for the view, swipe up/down (or tap the station) for the
// station, tap ROW for 15 or 30 minute rows, tap a flag or tick for its card, tap again to close.
// Full 480x480 through pixels.h (no LVGL). Everything arrives from companion/sensecap/seismograph.py through
// the set_seismograph action; the line formats are listed at the top of that file.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace seismograph {

static_assert(px::W == 480 && px::SCALE == 1, "seismograph.h must be included before pixels.h");

constexpr int NS = 3, DN = 14400, PN = 2048, SN = 360, NB = 28;
constexpr int TOP = 26, STRIP = 412;                 // views draw between these rows
constexpr int DX = 34, DW = 446, ROWS = 16, PITCH = 23, DY = TOP + 19;
constexpr int PEN_X = 396, PEN_T = 44, PEN_B = 300;  // strip chart
constexpr int WX = 120, WY = 36, BH = 9;             // waterfall

struct Quake {
  std::string id, region, place;
  float mag = 0, km = 0, deg = 0;
  uint32_t t = 0, at[3] = {0, 0, 0};  // origin; predicted P, S, surface
};
struct Event {
  uint32_t t = 0;
  char kind = 'S', phase = '-';
  int amp = 0, ratio10 = 0, dur = 0;
  std::string quake;
};
struct Station {
  std::string code, name;
  int km = 0, scale = 500, scale_lp = 100;
  uint8_t *dlo = nullptr, *dhi = nullptr, *dlp = nullptr, *plo = nullptr, *phi = nullptr, *spec = nullptr;
  uint64_t d_head = 0, p_head = 0, s_head = 0;
  std::vector<Quake> quakes;
  std::vector<Event> events;
  float delay = 20, level[4] = {0, 0, 0, 0}, typical[4] = {0, 0, 0, 0};  // dB: far quakes, ocean, traffic, everything
  bool levels = false;
};
struct Hit { int x, y, ev, q, phase; };

inline Station st[NS];
inline uint16_t *layer = nullptr, *paper = nullptr;
inline float EXPAND[256];
inline uint16_t HEAT[64];
inline uint32_t epoch0 = 0, ms0 = 0, layer_ms = 0, card_ms = 0;
inline int utc_off = 0, view = 0, sel = 0, row_min = 15, layer_view = -1;
inline bool have = false, dirty = true;
inline float delay_s = 20, pen_scale = 2000;
inline std::vector<Hit> hits;
inline int card_ev = -1, card_q = -1, card_phase = 0;

// ---- colours -------------------------------------------------------------------------------------------
inline uint16_t C_BG, C_PANEL, C_RULE, C_TXT, C_DIM, C_FAINT, C_AMBER, C_PAPER, C_MINOR, C_MAJOR, C_PRINT, C_PRINT2;
inline uint16_t C_INK[4], C_PHASE[3], C_PHASE_D[3];
inline void colours() {
  C_BG = px::hex(0x0E1418), C_PANEL = px::hex(0x182229), C_RULE = px::hex(0x2B3943), C_TXT = px::hex(0xECEEE2);
  C_DIM = px::hex(0x9DACAC), C_FAINT = px::hex(0x5F6E72), C_AMBER = px::hex(0xF2B55A);
  C_PAPER = px::hex(0xEEE5CC), C_MINOR = px::hex(0xE0D5B8), C_MAJOR = px::hex(0xCDBF9C);
  C_PRINT = px::hex(0x4A4638), C_PRINT2 = px::hex(0x8F876F);
  C_INK[0] = px::hex(0x1C2230), C_INK[1] = px::hex(0x8E2A22), C_INK[2] = px::hex(0x1C4C8C), C_INK[3] = px::hex(0x1C6444);
  C_PHASE[0] = px::hex(0x1458C8), C_PHASE[1] = px::hex(0xC8401A), C_PHASE[2] = px::hex(0x7A2FA8);    // on paper
  C_PHASE_D[0] = px::hex(0x6FB4FF), C_PHASE_D[1] = px::hex(0xFF9060), C_PHASE_D[2] = px::hex(0xD79CFF);  // on dark
  const int stops[6][3] = {{8, 10, 28}, {40, 22, 96}, {124, 36, 120}, {214, 72, 70}, {248, 160, 50}, {252, 240, 170}};
  for (int i = 0; i < 64; i++) {
    float f = i / 63.0f * 5;
    int k = std::min(4, (int) f);
    f -= k;
    HEAT[i] = px::rgb(stops[k][0] + (stops[k + 1][0] - stops[k][0]) * f, stops[k][1] + (stops[k + 1][1] - stops[k][1]) * f,
                      stops[k][2] + (stops[k + 1][2] - stops[k][2]) * f);
  }
  for (int i = 0; i < 256; i++) {
    int d = i - 128;
    EXPAND[i] = (d < 0 ? -1.0f : 1.0f) * 2.0f * (expf(abs(d) / 10.0f) - 1.0f);
  }
}

// ---- helpers -------------------------------------------------------------------------------------------
inline double nowf() { return epoch0 + (esphome::millis() - ms0) / 1000.0; }
inline int tw(const std::string &s, int sc = 1) { return (int) s.size() * 6 * sc - sc; }
inline std::string fit(const std::string &s, int width, int sc = 1) {
  int n = std::max(0, (width + sc) / (6 * sc));
  return (int) s.size() > n ? s.substr(0, n) : s;
}
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc = 1) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_r(int xr, int y, const std::string &s, uint16_t c, int sc = 1) { txt(xr - tw(s, sc), y, s, c, sc); }
inline std::string fmt(const char *f, ...) {
  char b[64];
  va_list a;
  va_start(a, f);
  vsnprintf(b, sizeof(b), f, a);
  va_end(a);
  return b;
}
inline std::string clock_text(uint32_t t, bool seconds = false) {
  uint32_t s = (uint32_t) ((int64_t) t + utc_off) % 86400;
  return seconds ? fmt("%02u:%02u:%02u", s / 3600, s / 60 % 60, s % 60) : fmt("%02u:%02u", s / 3600, s / 60 % 60);
}
inline std::string thousands(int v) {
  return v >= 1000000 ? fmt("%d,%03d,%03d", v / 1000000, v / 1000 % 1000, v % 1000) : v >= 1000 ? fmt("%d,%03d", v / 1000, v % 1000) : fmt("%d", v);
}
inline std::string velocity(float v) { return v < 10000 ? thousands((int) v) + " NM/S" : fmt("%.1f UM/S", v / 1000); }
inline std::string span_text(int s) {
  if (s < 90) return fmt("%d S", s);
  if (s < 5400) return fmt("%d MIN", (s + 30) / 60);
  return fmt("%d H %02d MIN", s / 3600, s / 60 % 60);
}
inline const char *phase_name(char p, char kind) {
  return p == 'P' ? "P WAVE" : p == 'S' ? "S WAVE" : p == 'L' ? "SURFACE WAVES" : kind == 'L' ? "LONG WAVES" : "SHORT SIGNAL";
}
inline int phase_index(char p) { return p == 'P' ? 0 : p == 'S' ? 1 : 2; }
inline const Quake *find_quake(const Station &s, const std::string &id) {
  for (const auto &q : s.quakes)
    if (q.id == id) return &q;
  return nullptr;
}
// a toward c by t/32, straight on the 565 word
inline uint16_t mix32(uint16_t a, uint16_t c, int t) {
  uint32_t x = (a | ((uint32_t) a << 16)) & 0x07E0F81F, y = (c | ((uint32_t) c << 16)) & 0x07E0F81F;
  uint32_t r = (x + (((y - x) * t) >> 5)) & 0x07E0F81F;
  return (uint16_t) (r | (r >> 16));
}
inline void blend(int x, int y, uint16_t c, float a) {
  if (x < 0 || y < 0 || x >= px::W || y >= px::H) return;
  uint16_t &p = px::buf[y * px::W + x];
  p = mix32(p, c, (int) (a * 32 + 0.5f));
}
// Rings hold the newest N bins by id; anything skipped is cleared so stale data never shows.
template <class Clear> inline bool ring(uint64_t &head, uint64_t id, int n, Clear clear) {
  if (id + n <= head) return false;
  if (id > head) {
    uint64_t from = id - head > (uint64_t) n ? id - n + 1 : head + 1;
    for (uint64_t k = from; k < id; k++) clear(k % n);
    clear(id % n);
    head = id;
  }
  return true;
}
inline bool d_ok(const Station &s, int64_t id) { return id > 0 && (uint64_t) id <= s.d_head && (uint64_t) id + DN > s.d_head && s.dlo[id % DN]; }
inline bool p_ok(const Station &s, int64_t id) { return id > 0 && (uint64_t) id <= s.p_head && (uint64_t) id + PN > s.p_head && s.plo[id % PN]; }

// ---- data ----------------------------------------------------------------------------------------------
inline void decode(const std::string &f, std::vector<uint8_t> &out) {
  out.clear();
  out.reserve(f.size() * 3 / 4);
  for (size_t i = 0; i + 3 < f.size(); i += 4) {
    uint32_t v = ((f[i] - 48) & 63) << 18 | ((f[i + 1] - 48) & 63) << 12 | ((f[i + 2] - 48) & 63) << 6 | ((f[i + 3] - 48) & 63);
    out.push_back(v >> 16), out.push_back(v >> 8), out.push_back(v);
  }
}
inline void levels(Station &s) {
  // dB in three bands for the newest column, and the median over the day
  static const int lo[4] = {0, 5, 15, 5}, hi[4] = {2, 10, 27, 27};
  static float vals[SN];
  s.levels = false;
  if (!s.s_head) return;
  for (int g = 0; g < 4; g++) {
    int n = 0;
    float newest = 0;
    bool got = false;
    for (int k = 0; k < SN && k < (int) s.s_head; k++) {
      const uint8_t *col = s.spec + ((s.s_head - k) % SN) * NB;
      int sum = 0, m = 0;
      for (int b = lo[g]; b <= hi[g]; b++)
        if (col[b]) sum += col[b], m++;
      if (!m) continue;
      float v = sum * 0.5f / m - 220;
      if (!got && k < 4) newest = v, got = true;
      vals[n++] = v;
    }
    if (!got || n < 8) return;
    std::nth_element(vals, vals + n / 2, vals + n);
    s.level[g] = newest, s.typical[g] = vals[n / 2];
  }
  s.levels = true;
}
inline void update(const std::string &data) {
  if (!st[0].dlo) return;
  static std::vector<uint8_t> raw;
  std::string f[12];
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 12);
    pos = end + 1;
    if (n >= 3 && f[0] == "now") {
      epoch0 = strtoul(f[1].c_str(), nullptr, 10), ms0 = esphome::millis(), utc_off = atoi(f[2].c_str()), have = true;
      continue;
    }
    int i = n >= 2 ? atoi(f[1].c_str()) : -1;
    if (i < 0 || i >= NS) continue;
    Station &s = st[i];
    if (i == sel) dirty = true;
    if (f[0] == "sta" && n >= 7) {
      s.code = f[2], s.name = f[3], s.km = atoi(f[4].c_str());
      s.scale = std::max(1, atoi(f[5].c_str())), s.scale_lp = std::max(1, atoi(f[6].c_str()));
    } else if (f[0] == "qs") {
      s.quakes.clear();
    } else if (f[0] == "evs") {
      s.events.clear();
    } else if (f[0] == "q" && n >= 12 && s.quakes.size() < 10) {
      Quake q;
      q.id = f[2], q.mag = atof(f[3].c_str()), q.t = strtoul(f[4].c_str(), nullptr, 10), q.km = atof(f[5].c_str());
      q.deg = atof(f[6].c_str());
      for (int k = 0; k < 3; k++) q.at[k] = strtoul(f[7 + k].c_str(), nullptr, 10);
      q.region = f[10], q.place = f[11];
      s.quakes.push_back(q);
    } else if (f[0] == "ev" && n >= 9 && s.events.size() < 20) {
      Event e;
      e.t = strtoul(f[2].c_str(), nullptr, 10), e.kind = f[3].empty() ? 'S' : f[3][0], e.amp = atoi(f[4].c_str());
      e.ratio10 = atoi(f[5].c_str()), e.dur = atoi(f[6].c_str()), e.phase = f[7].empty() ? '-' : f[7][0], e.quake = f[8];
      s.events.push_back(e);
    } else if ((f[0] == "d" || f[0] == "p" || f[0] == "s") && n >= 4) {
      uint64_t first = strtoull(f[2].c_str(), nullptr, 10);
      decode(f[3], raw);
      int size = f[0] == "d" ? 3 : f[0] == "p" ? 2 : NB, count = raw.size() / size;
      while (count > 0) {  // padding at the end is not data
        bool zero = true;
        for (int k = 0; k < size; k++) zero = zero && !raw[(count - 1) * size + k];
        if (!zero) break;
        count--;
      }
      if (f[0] == "p" && count > 0 && s.p_head) {  // how far behind the ground the newest sample was
        float lag = nowf() - s.p_head / 10.0;
        if (lag > 0 && lag < 120) s.delay = std::max(s.delay - 0.02f, std::min(90.0f, lag + 2.5f));
      }
      for (int k = 0; k < count; k++) {
        const uint8_t *b = raw.data() + k * size;
        uint64_t id = first + k;
        if (f[0] == "d") {
          if (ring(s.d_head, id, DN, [&](int j) { s.dlo[j] = s.dhi[j] = s.dlp[j] = 0; })) {
            int j = id % DN;
            if (b[0]) s.dlo[j] = b[0], s.dhi[j] = b[1];
            if (b[2]) s.dlp[j] = b[2];
          }
        } else if (f[0] == "p") {
          if (ring(s.p_head, id, PN, [&](int j) { s.plo[j] = s.phi[j] = 0; }) && b[0]) s.plo[id % PN] = b[0], s.phi[id % PN] = b[1];
        } else if (ring(s.s_head, id, SN, [&](int j) { memset(s.spec + j * NB, 0, NB); })) {
          memcpy(s.spec + (id % SN) * NB, b, NB);
        }
      }
      if (f[0] == "s") levels(s);
    }
  }
}

// ---- paper ---------------------------------------------------------------------------------------------
inline void make_paper() {
  uint32_t h = 0x1234567;
  for (int y = 0; y < px::H; y++) {
    int fibre = 0;
    for (int x = 0; x < px::W; x++) {
      h = h * 1664525u + 1013904223u;
      if ((h >> 24) < 6) fibre = 3 + ((h >> 16) & 7);  // short darker fibres
      int d = ((h >> 20) & 3) - 1 - (fibre > 0 ? 2 : 0);
      if (fibre > 0) fibre--;
      paper[y * px::W + x] = px::rgb(0xEE + d * 2, 0xE5 + d * 2, 0xCC + d * 3);
    }
  }
}
inline void paper_rows(int y0, int y1) { memcpy(px::buf + y0 * px::W, paper + y0 * px::W, (y1 - y0) * px::W * 2); }
inline void ink(int x, int y0, int y1, uint16_t c, float a) {  // vertical stroke, darkening what is there
  if (y0 > y1) std::swap(y0, y1);
  for (int y = std::max(TOP + 1, y0); y <= std::min(STRIP - 1, y1); y++) blend(x, y, c, a);
}
struct Box { int x0, y0, x1, y1; };
inline bool place(std::vector<Box> &boxes, int x, int y, int w, int h) {
  if (x < DX + 2 || x + w > px::W - 2 || y < TOP + 2 || y + h > STRIP - 2) return false;
  for (const auto &b : boxes)
    if (x < b.x1 && x + w > b.x0 && y < b.y1 && y + h > b.y0) return false;
  boxes.push_back({x, y, x + w, y + h});
  return true;
}
inline void paper_label(std::vector<Box> &boxes, int x, int y, const std::string &s, uint16_t c) {
  std::string t = fit(s, px::W - 4 - x);
  if (t.size() < 1 || !place(boxes, x - 1, y - 1, tw(t) + 3, 9)) return;
  px::rect(x - 1, y - 1, tw(t) + 3, 9, C_PAPER);
  txt(x, y, t, c);
}

// ---- drum ----------------------------------------------------------------------------------------------
inline uint32_t row_start(int r, uint32_t now) {
  uint32_t len = row_min * 60;
  return (uint32_t) (((int64_t) now + utc_off) / len * len - utc_off) - (ROWS - 1 - r) * len;
}
inline bool drum_xy(uint32_t t, uint32_t now, int &x, int &y) {
  uint32_t len = row_min * 60, first = row_start(0, now);
  if (t < first || t >= first + ROWS * len) return false;
  int r = (t - first) / len;
  x = DX + (int) ((uint64_t) (t - first - r * len) * DW / len), y = DY + r * PITCH;
  return true;
}
inline void build_drum(uint32_t now) {
  Station &s = st[sel];
  paper_rows(TOP, STRIP);
  uint32_t len = row_min * 60;
  for (int m = 0; m <= row_min; m++) {
    int x = std::min(px::W - 1, DX + m * DW / row_min);
    px::vline(x, TOP + 12, STRIP - TOP - 12, m % 5 ? C_MINOR : C_MAJOR);
    if (m % 5 == 0 && m < row_min) txt(x + 3, TOP + 3, fmt(m ? "%d" : "%d MIN", m), C_PRINT2);
  }
  px::vline(DX - 1, TOP, STRIP - TOP, px::hex(0xD9A79A));
  int bins = len / 2;  // drum bins in a row, one or two to the pixel
  for (int r = 0; r < ROWS; r++) {
    uint32_t t0 = row_start(r, now);
    int base = DY + r * PITCH;
    uint32_t local = (uint32_t) ((int64_t) t0 + utc_off) % 86400;
    bool hour = local % 3600 == 0;
    txt_r(DX - 3, base - 3, hour ? fmt("%02u:00", local / 3600) : fmt(":%02u", local / 60 % 60), hour ? C_PRINT : C_PRINT2);
    uint16_t c = C_INK[(local / len) & 3];
    int prev_lo = 0, prev_hi = 0, prev_y = 0;
    bool run = false, line = false;
    for (int i = 0; i < DW; i++) {
      float lo = 1e9f, hi = -1e9f, lp = 0;
      bool got = false, got_lp = false;
      for (int64_t id = (int64_t) t0 / 2 + i * bins / DW; id < (int64_t) t0 / 2 + (i + 1) * bins / DW; id++) {
        if (!d_ok(s, id)) continue;
        int j = id % DN;
        lo = std::min(lo, EXPAND[s.dlo[j]]), hi = std::max(hi, EXPAND[s.dhi[j]]), got = true;
        if (s.dlp[j]) lp = EXPAND[s.dlp[j]], got_lp = true;
      }
      int x = DX + i;
      if (got) {  // pencil shading: the whole swing of the ground in this slice of time
        int y0 = base - std::max(-15, std::min(15, (int) lroundf(hi * 10 / s.scale)));
        int y1 = base - std::max(-15, std::min(15, (int) lroundf(lo * 10 / s.scale)));
        if (run) y0 = std::min(y0, prev_hi), y1 = std::max(y1, prev_lo);
        float a = 0.27f + ((x * 7 + r * 13) % 5) * 0.025f;
        ink(x, y0, y1, c, y1 - y0 > 20 ? a * 0.75f : a);
        prev_lo = base - std::max(-15, std::min(15, (int) lroundf(hi * 10 / s.scale)));
        prev_hi = base - std::max(-15, std::min(15, (int) lroundf(lo * 10 / s.scale)));
      }
      run = got;
      if (got_lp) {  // ink: the slow waves
        int y = base - std::max(-36, std::min(36, (int) lroundf(lp * 10 / s.scale_lp)));
        int a = line ? std::min(prev_y, y) : y, b = line ? std::max(prev_y, y) : y;
        float wet = b - a > 8 ? 0.72f : 0.95f;  // a fast stroke leaves less ink
        ink(x, a, b + 1, c, wet);
        if (b - a <= 8) ink(x - 1, a, b, c, 0.25f);
        prev_y = y;
      }
      line = got_lp;
    }
  }
  // predicted arrivals and detections
  hits.clear();
  std::vector<Box> boxes;
  for (int e = 0; e < (int) s.events.size(); e++) {
    const Event &ev = s.events[e];
    int x, y;
    if (!drum_xy(ev.t, now, x, y)) continue;
    const Quake *q = find_quake(s, ev.quake);
    uint16_t c = q ? C_PHASE[phase_index(ev.phase)] : C_PRINT;
    for (int k = 0; k < 5; k++) px::hline(x - k, y - 10 - k, 2 * k + 1, c);  // flag above the trace
    px::vline(x, y - 10, 8, c);
    hits.push_back({x, y - 10, e, -1, 0});
    if (q) paper_label(boxes, x + 7, y - 19, fmt("%c M%.1f ", ev.phase == 'L' ? 'L' : ev.phase, q->mag) + q->region, c);
  }
  for (int qi = 0; qi < (int) s.quakes.size(); qi++) {
    const Quake &q = s.quakes[qi];
    for (int p = 0; p < 3; p++) {
      int x, y;
      if (!q.at[p] || !drum_xy(q.at[p], now, x, y)) continue;
      bool seen = false;
      for (const auto &ev : s.events) seen = seen || (ev.quake == q.id && phase_index(ev.phase) == p && ev.phase != '-');
      for (int k = -9; k <= 9; k++)
        if ((k + 9) % 3 != 2) px::put(x, y + k, C_PHASE[p]);
      if (seen) continue;
      hits.push_back({x, y, -1, qi, p});
      if (q.at[p] > now) paper_label(boxes, x + 4, y - 10, fmt("%s M%.1f ", p == 0 ? "P" : p == 1 ? "S" : "SURFACE", q.mag) + q.region, C_PHASE[p]);
    }
  }
}
inline float pen_value(const Station &s, double t, bool &ok) {
  int64_t id = (int64_t) (t * 10);
  ok = p_ok(s, id);
  return ok ? (EXPAND[s.plo[id % PN]] + EXPAND[s.phi[id % PN]]) / 2 : 0;
}
inline void draw_nib(uint32_t now) {
  Station &s = st[sel];
  double t = nowf() - delay_s;
  int x, y;
  if (!s.d_head || !drum_xy((uint32_t) std::min<double>(t, s.d_head * 2.0), now, x, y)) return;
  bool ok;
  float v = pen_value(s, t, ok);
  int py = y - std::max(-15, std::min(15, (int) lroundf(v * 10 / s.scale)));
  uint16_t metal = px::hex(0x3A4048), tip = px::hex(0xB02A20);
  px::line(x + 2, py - 2, x + 15, py - 15, metal), px::line(x + 3, py - 2, x + 16, py - 15, metal);
  px::line(x + 2, py - 3, x + 15, py - 16, px::hex(0x6A727C));
  px::disc(x + 16, py - 16, 2, metal);
  px::rect(x, py - 1, 3, 3, tip);
}

// ---- pen -----------------------------------------------------------------------------------------------
inline void draw_pen(uint32_t now) {
  Station &s = st[sel];
  px::rect(0, TOP, px::W, STRIP - TOP, C_BG);
  paper_rows(PEN_T, PEN_B);
  int mid = (PEN_T + PEN_B) / 2, half = (PEN_B - PEN_T) / 2 - 14;
  double t = nowf() - delay_s;
  for (int k = 0; k <= 4; k++) {  // fixed scale lines
    int y = mid + (k - 2) * half / 2;
    px::hline(0, y, PEN_X + 1, k == 2 ? C_MAJOR : C_MINOR);
  }
  for (int sec = 20; sec < 100; sec += 20) {
    int x = PEN_X - sec * 4;
    px::vline(x, PEN_T, PEN_B - PEN_T, C_MINOR);
    txt(x + 3, PEN_B - 10, fmt("%d S AGO", sec), C_PRINT2);
  }
  for (int64_t ten = (int64_t) (t / 10); ten > (int64_t) (t / 10) - 11; ten--) {  // notches that travel with the paper
    int x = PEN_X - (int) ((t - ten * 10) * 4);
    if (x >= 0) px::rect(x, PEN_T, 1, ten % 6 == 0 ? 9 : 5, C_PRINT2);
  }
  txt(4, PEN_T + 12, "+" + velocity(pen_scale), C_PRINT2), txt(4, PEN_B - 22, "-" + velocity(pen_scale), C_PRINT2);
  // trace: 2.5 bins per pixel
  float peak = 1, now_v = 0;
  int prev_a = 0, prev_b = 0, tip_y = mid;
  bool run = false;
  uint16_t c = C_INK[0];
  for (int x = 0; x <= PEN_X; x++) {
    double t1 = t - (PEN_X - x) / 4.0;
    int64_t a = (int64_t) ((t1 - 0.25) * 10), b = (int64_t) (t1 * 10);
    float lo = 1e9f, hi = -1e9f;
    for (int64_t id = a + 1; id <= b; id++)
      if (p_ok(s, id)) lo = std::min(lo, EXPAND[s.plo[id % PN]]), hi = std::max(hi, EXPAND[s.phi[id % PN]]);
    if (hi < lo) { run = false; continue; }
    peak = std::max(peak, std::max(fabsf(lo), fabsf(hi)));
    if (x > PEN_X - 12) now_v = std::max(now_v, std::max(fabsf(lo), fabsf(hi)));
    int y0 = mid - std::max(-half - 12, std::min(half + 12, (int) lroundf(hi * half / pen_scale)));
    int y1 = mid - std::max(-half - 12, std::min(half + 12, (int) lroundf(lo * half / pen_scale)));
    int a0 = y0, b0 = y1;
    if (run) y0 = std::min(y0, prev_b), y1 = std::max(y1, prev_a);
    for (int y = y0; y <= y1; y++) blend(x, y, c, y1 - y0 > 24 ? 0.7f : 0.92f);
    blend(x, y0 - 1, c, 0.3f), blend(x, y1 + 1, c, 0.3f);
    prev_a = a0, prev_b = b0, run = true, tip_y = (a0 + b0) / 2;
  }
  // scale follows the ground slowly, in 1-2-5 steps
  static uint32_t scale_ms = 0;
  if (esphome::millis() - scale_ms > 1500) {
    scale_ms = esphome::millis();
    float want = peak * 1.15f, step = 1;
    for (int p = 0; p < 21 && step < want; p++) step = (p % 3 == 0 ? 2.0f : p % 3 == 1 ? 2.5f : 2.0f) * step;
    if (step > pen_scale || step < pen_scale * 0.45f) pen_scale = step;
  }
  // stylus: arm from a pivot at the right edge
  uint16_t metal = px::hex(0x3A4048), light = px::hex(0x767F8A);
  px::rect(PEN_X + 1, PEN_T, px::W - PEN_X - 1, PEN_B - PEN_T, px::hex(0xE4DABD));
  px::vline(PEN_X + 1, PEN_T, PEN_B - PEN_T, C_MAJOR);
  for (int k = -1; k <= 1; k++) px::line(PEN_X + 2, tip_y + k, px::W - 14, mid + k, k ? metal : light);
  px::disc(px::W - 12, mid, 7, metal), px::disc(px::W - 12, mid, 2, light);
  px::rect(PEN_X - 1, tip_y - 2, 5, 5, px::hex(0xB02A20));
  px::hline(0, PEN_T - 1, px::W, C_RULE), px::hline(0, PEN_B, px::W, C_RULE);
  txt(8, TOP + 5, "GROUND MOVING UP AND DOWN, LAST 100 SECONDS", C_DIM);
  txt_r(px::W - 8, TOP + 5, fmt("%d S BEHIND", (int) delay_s), C_FAINT);
  // readouts
  int y = PEN_B + 14;
  txt(10, y, thousands((int) now_v), C_TXT, 4);
  txt(10, y + 34, "NANOMETRES A SECOND, NOW", C_DIM);
  txt(10, y + 50, "PEAK, 100 S  " + velocity(peak), C_DIM);
  txt(10, y + 66, fmt("A HAIR IS %d,000 NM WIDE", 70), C_FAINT);
  const char *what[3] = {"OCEAN WAVES", "TRAFFIC, MACHINES, WIND", "EARTHQUAKE OR BLAST"};
  const char *how[3] = {"SLOW ROLL", "FINE FUZZ", "SUDDEN BURST"};
  for (int k = 0; k < 3; k++) {
    int gx = 232, gy = y + 8 + k * 30;
    for (int i = 0; i < 34; i++) {  // a small picture of each kind of motion
      int d = k == 0 ? (int) lroundf(6 * sinf(i * 0.37f)) : k == 1 ? ((i * 37 + 11) % 7) - 3 : (i > 12 && i < 24 ? (int) (((i * 53) % 17 - 8) * (24 - i) / 9.0f) : 0);
      px::rect(gx + i, gy + std::min(0, d), 1, abs(d) + 1, C_AMBER);
    }
    txt(gx + 44, gy - 8, how[k], C_TXT), txt(gx + 44, gy + 3, what[k], C_DIM);
  }
}

// ---- noise ---------------------------------------------------------------------------------------------
inline void build_noise(uint32_t now) {
  Station &s = st[sel];
  px::rect(0, TOP, px::W, STRIP - TOP, C_BG);
  // colour range from what is on screen
  int hist[256] = {0}, total = 0;
  for (int i = 0; i < SN * NB; i++)
    if (s.spec[i]) hist[s.spec[i]]++, total++;
  int lo = 1, hi = 255, acc = 0;
  for (int v = 1; v < 256 && total; v++) {
    acc += hist[v];
    if (acc < total * 0.02f) lo = v;
    if (acc < total * 0.995f) hi = v + 1;
  }
  if (hi - lo < 20) hi = lo + 20;
  uint64_t newest = now / 240 - 1;
  for (int x = 0; x < SN; x++) {
    uint64_t id = newest - (SN - 1 - x);
    bool ok = s.s_head && id <= s.s_head && id + SN > s.s_head;
    const uint8_t *col = s.spec + (id % SN) * NB;
    for (int b = 0; b < NB; b++) {
      int v = ok ? col[b] : 0, y = WY + (NB - 1 - b) * BH;
      px::rect(WX + x, y, 1, BH, v ? HEAT[std::max(0, std::min(63, (v - lo) * 63 / (hi - lo)))] : C_PANEL);
    }
    uint32_t t = (uint32_t) id * 240, local = (uint32_t) ((int64_t) t + utc_off) % 86400;
    bool day = local >= 7 * 3600 && local < 19 * 3600;
    px::rect(WX + x, WY + NB * BH + 3, 1, 4, day ? px::hex(0xE8C870) : px::hex(0x27406A));
    if (local % 21600 < 240) {
      px::vline(WX + x, WY + NB * BH + 3, 9, C_DIM);
      if (x < SN - 14) txt(WX + x + 3, WY + NB * BH + 10, fmt("%02u:00", local / 3600), C_DIM);
    }
  }
  txt(4, WY + NB * BH + 2, "DAY", px::hex(0xE8C870)), txt(28, WY + NB * BH + 2, "NIGHT", px::hex(0x5F86C8));
  txt(4, WY + NB * BH + 11, "LAST 24 HOURS", C_FAINT);
  // what lives in each band (bands are a third of an octave from 0.03 Hz)
  struct Band { int b0, b1; const char *a, *b; };
  static const Band bands[4] = {{15, 27, "TRAFFIC", "MACHINES 1-16 HZ"}, {5, 10, "OCEAN WAVES", "3-10 S"},
                                {3, 4, "SWELL 10-17 S", ""}, {0, 2, "FAR QUAKES", "20-33 S"}};
  for (const auto &g : bands) {
    int y0 = WY + (NB - 1 - g.b1) * BH, y1 = WY + (NB - g.b0) * BH - 1, mid = (y0 + y1) / 2;
    px::vline(WX - 5, y0 + 1, y1 - y0 - 1, C_DIM), px::hline(WX - 5, y0 + 1, 3, C_DIM), px::hline(WX - 5, y1 - 1, 3, C_DIM);
    if (g.b[0]) txt(4, mid - 9, g.a, C_TXT), txt(4, mid + 2, g.b, C_DIM);
    else txt(4, mid - 3, g.a, C_TXT);
  }
  txt(4, TOP + 2, "PITCH OF THE SHAKING", C_FAINT), txt(4, TOP + 12, "BRIGHTER IS STRONGER", C_FAINT);
  hits.clear();
  for (int e = 0; e < (int) s.events.size(); e++) {
    int64_t x = (int64_t) (s.events[e].t / 240) - (int64_t) (newest - (SN - 1));
    if (x < 0 || x >= SN) continue;
    uint16_t c = s.events[e].phase == '-' ? C_DIM : C_PHASE_D[phase_index(s.events[e].phase)];
    for (int k = 0; k < 4; k++) px::hline(WX + x - k, WY - 2 - k, 2 * k + 1, c);
    if (s.events[e].phase != '-') hits.push_back({WX + (int) x, WY, e, -1, 0});
  }
  // now against a typical day
  int y = WY + NB * BH + 26;
  px::hline(0, y - 5, px::W, C_RULE);
  static const char *names[3] = {"FAR QUAKES", "OCEAN WAVES", "TRAFFIC"};
  static const int order[3] = {2, 1, 0};
  int cx = 300;
  txt(150, y, "QUIETER", C_FAINT), txt_r(450, y, "LOUDER", C_FAINT), txt(cx - 20, y, "TYPICAL", C_DIM);
  txt(8, y, "NOW", C_DIM);
  for (int k = 0; k < 3; k++) {
    int g = order[k], yy = y + 14 + k * 26;
    txt(8, yy + 2, names[g], C_TXT, 2);
    px::rect(150, yy + 5, 300, 8, C_PANEL), px::vline(cx, yy, 18, C_DIM);
    if (!s.levels) continue;
    float db = std::max(-18.0f, std::min(18.0f, s.level[g] - s.typical[g]));
    int w = (int) lroundf(db * 150 / 18);
    uint16_t c = db > 6 ? C_AMBER : db < -6 ? px::hex(0x6FA8D8) : px::hex(0xB8C8B0);
    px::rect(w < 0 ? cx + w : cx + 1, yy + 5, abs(w), 8, c);
    txt_r(px::W - 2, yy + 5, fmt("%.1fX", powf(10, (s.level[g] - s.typical[g]) / 20)), c);
  }
}

// ---- top, strip, card ----------------------------------------------------------------------------------
inline void draw_top(uint32_t now) {
  px::rect(0, 0, px::W, TOP, C_BG);
  px::hline(0, TOP - 1, px::W, C_RULE);
  static const char *names[3] = {"DRUM", "PEN", "NOISE"};
  int x = 8;
  for (int v = 0; v < 3; v++) {
    txt(x, 6, names[v], v == view ? C_TXT : C_FAINT, 2);
    if (v == view) px::rect(x, 22, tw(names[v], 2), 2, C_AMBER);
    x += tw(names[v], 2) + 16;
  }
  for (int i = 0; i < NS; i++) px::rect(232 + i * 11, 10, 7, 7, i == sel ? C_AMBER : C_RULE);
  if (view == 0) txt(282, 9, fmt("ROW %d MIN", row_min), C_DIM);
  if (have) txt_r(px::W - 8, 6, clock_text(now, true), C_DIM, 2);
}
inline void draw_strip(uint32_t now) {
  Station &s = st[sel];
  px::rect(0, STRIP, px::W, px::H - STRIP, C_BG);
  px::hline(0, STRIP, px::W, C_RULE);
  if (!have || s.name.empty()) {
    txt(8, STRIP + 26, "WAITING FOR COMPANION", C_AMBER, 2);
    return;
  }
  txt(8, STRIP + 6, fit(s.name, 250, 2), C_TXT, 2);
  txt(8, STRIP + 26, fit(s.code + "  " + thousands(s.km) + " KM FROM PORTLAND", 250), C_DIM);
  double t = nowf() - delay_s;
  float v = 0;
  bool any = false;
  for (int k = 0; k < 30; k++) {
    int64_t id = (int64_t) (t * 10) - k;
    if (p_ok(s, id)) v = std::max(v, std::max(fabsf(EXPAND[s.plo[id % PN]]), fabsf(EXPAND[s.phi[id % PN]]))), any = true;
  }
  txt_r(px::W - 8, STRIP + 6, any ? velocity(v) : "NO SIGNAL", any ? C_TXT : C_AMBER, 2);
  if (s.levels) {
    float r = powf(10, (s.level[3] - s.typical[3]) / 20);
    txt_r(px::W - 8, STRIP + 26, fmt("NOISE %.1fX TYPICAL", r), r > 2 ? C_AMBER : C_DIM);
  } else txt_r(px::W - 8, STRIP + 26, "NOISE", C_FAINT);
  px::hline(8, STRIP + 40, px::W - 16, C_RULE);
  const Event *last = s.events.empty() ? nullptr : &s.events.back();
  for (const auto &e : s.events)  // an identified arrival in the last hour outranks a later unexplained blip
    if (e.phase != '-' && e.t + 3600 > now && (!last || last->phase == '-' || e.t > last->t)) last = &e;
  if (!last) {
    txt(8, STRIP + 48, "NO EVENTS IN 8 HOURS", C_FAINT, 2);
    return;
  }
  const Quake *q = find_quake(s, last->quake);
  std::string line = clock_text(last->t) + " " + phase_name(q ? last->phase : '-', last->kind);
  if (q) line += fmt(" M%.1f ", q->mag) + q->region;
  txt(8, STRIP + 48, fit(line, px::W - 16, 2), q ? C_PHASE_D[phase_index(last->phase)] : C_DIM, 2);
}
inline void card_row(int y, const char *key, const std::string &value, uint16_t c) {
  txt(22, y + 4, key, C_FAINT);
  txt(150, y, fit(value, 310, 2), c, 2);
}
inline void draw_card(uint32_t now) {
  Station &s = st[sel];
  const Event *e = card_ev >= 0 && card_ev < (int) s.events.size() ? &s.events[card_ev] : nullptr;
  const Quake *q = e ? find_quake(s, e->quake) : (card_q >= 0 && card_q < (int) s.quakes.size() ? &s.quakes[card_q] : nullptr);
  if (!e && !q) { card_ev = card_q = -1; return; }
  int y = 96, h = 306;
  px::rect(10, y, px::W - 20, h, C_PANEL);
  for (int k = 0; k < 2; k++) {
    px::hline(10, y + k, px::W - 20, C_RULE), px::hline(10, y + h - 1 - k, px::W - 20, C_RULE);
    px::vline(10 + k, y, h, C_RULE), px::vline(px::W - 11 - k, y, h, C_RULE);
  }
  char phase = e ? (q ? e->phase : '-') : "PSL"[card_phase];
  uint32_t at = e ? e->t : q->at[card_phase];
  uint16_t c = phase == '-' ? C_TXT : C_PHASE_D[phase_index(phase)];
  std::string title = phase_name(phase, e ? e->kind : 'S');
  if (q) title += fmt(" FROM M%.1f ", q->mag) + q->region;
  txt(22, y + 12, fit(title, 436, 2), c, 2);
  int yy = y + 36;
  if (q && e) txt(22, yy, fit(span_text(e->t > q->t ? e->t - q->t : 0) + " AFTER ORIGIN", 436, 2), C_TXT, 2);
  else if (q) txt(22, yy, at > now ? "EXPECTED IN " + span_text(at - now) : "EXPECTED, NOT DETECTED", C_AMBER, 2);
  else txt(22, yy, "NO LISTED EARTHQUAKE FITS", C_DIM, 2);
  // the record around it, eight minutes wide
  int gy = y + 62, gh = 70, gx = 22, gw = 436, mid = gy + gh / 2;
  px::rect(gx, gy, gw, gh, C_BG);
  float top = 1, top_lp = 1;
  int64_t first = ((int64_t) at - 120) / 2;
  for (int i = 0; i < 240; i++)
    if (d_ok(s, first + i)) {
      int j = (first + i) % DN;
      top = std::max(top, std::max(fabsf(EXPAND[s.dlo[j]]), fabsf(EXPAND[s.dhi[j]])));
      top_lp = std::max(top_lp, fabsf(EXPAND[s.dlp[j]]));
    }
  int px_prev = mid;
  for (int x = 0; x < gw; x++) {
    int64_t id = first + x * 240 / gw;
    if (!d_ok(s, id)) continue;
    int j = id % DN;
    int y0 = mid - (int) (EXPAND[s.dhi[j]] * (gh / 2 - 3) / top), y1 = mid - (int) (EXPAND[s.dlo[j]] * (gh / 2 - 3) / top);
    px::vline(gx + x, y0, y1 - y0 + 1, C_FAINT);
    int yl = mid - (int) (EXPAND[s.dlp[j]] * (gh / 2 - 3) / top_lp);
    px::vline(gx + x, std::min(yl, px_prev), abs(yl - px_prev) + 1, C_TXT);
    px_prev = yl;
  }
  int ax = gx + 120 * gw / 480;
  for (int k = 0; k < gh; k += 3) px::put(ax, gy + k, c);
  txt(gx + 3, gy + gh + 3, "2 MIN BEFORE", C_FAINT), txt_r(gx + gw - 3, gy + gh + 3, "6 MIN AFTER", C_FAINT);
  yy = gy + gh + 20;
  card_row(yy, e ? "ARRIVED" : "EXPECTED", clock_text(at, true), C_TXT);
  if (q) {
    card_row(yy + 24, "EARTHQUAKE", q->place, C_TXT);
    card_row(yy + 48, "DISTANCE", thousands((int) q->km) + fmt(" KM, %.0f DEGREES", q->deg), C_TXT);
    card_row(yy + 72, "ORIGIN", clock_text(q->t, true), C_DIM);
  } else {
    card_row(yy + 24, "KIND", e->kind == 'L' ? "SLOW WAVES, 15-80 S" : "SHARP, 1-4 HZ", C_TXT);
    card_row(yy + 48, "LASTED", span_text(e->dur), C_TXT);
  }
  if (e) {
    card_row(yy + 96, "PEAK", velocity(e->amp), C_TXT);
    card_row(yy + 120, "STRENGTH", fmt("%.0fX THE BACKGROUND", sqrtf(e->ratio10 / 10.0f)), C_DIM);
  } else {
    int p = card_phase;
    card_row(yy + 96, "WAVE", p == 0 ? "FIRST AND FASTEST" : p == 1 ? "SIDEWAYS SHAKE, SLOWER" : "ROLLS ROUND THE SURFACE", C_DIM);
  }
}

// ---- touch ---------------------------------------------------------------------------------------------
inline void set_view(int v) { view = (v + 3) % 3, dirty = true, card_ev = card_q = -1; }
inline void set_station(int i) { sel = (i + NS) % NS, dirty = true, card_ev = card_q = -1; }
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE) return;
  int x = px::event_x, y = px::event_y;
  if (card_ev >= 0 || card_q >= 0) {
    if (e == px::TAP) card_ev = card_q = -1;
    return;
  }
  if (e == px::SWIPE_LEFT) set_view(view + 1);
  else if (e == px::SWIPE_RIGHT) set_view(view - 1);
  else if (e == px::SWIPE_UP) set_station(sel + 1);
  else if (e == px::SWIPE_DOWN) set_station(sel - 1);
  else if (e == px::TAP) {
    if (y < TOP + 6) {
      if (x < 70) set_view(0);
      else if (x < 122) set_view(1);
      else if (x < 210) set_view(2);
      else if (x < 276) set_station(sel + 1);
      else if (x < 360 && view == 0) row_min = row_min == 15 ? 30 : 15, dirty = true;
    } else if (y >= STRIP) {
      if (y < STRIP + 40) set_station(sel + 1);
      else {  // the last event's card
        Station &s = st[sel];
        if (!s.events.empty()) card_ev = (int) s.events.size() - 1, card_q = -1, card_ms = esphome::millis();
      }
    } else if (view != 1) {
      int best = -1, bd = 26 * 26;
      for (int i = 0; i < (int) hits.size(); i++) {
        int dx = hits[i].x - x, dy = hits[i].y - y, d = dx * dx + dy * dy;
        if (d < bd) bd = d, best = i;
      }
      if (best >= 0) card_ev = hits[best].ev, card_q = hits[best].q, card_phase = hits[best].phase, card_ms = esphome::millis();
    }
  }
}

// ---- frame ---------------------------------------------------------------------------------------------
inline void init() {
  colours();
  auto grab = [](size_t n) { return (uint8_t *) heap_caps_calloc(n, 1, MALLOC_CAP_SPIRAM); };
  for (auto &s : st) {
    s.dlo = grab(DN), s.dhi = grab(DN), s.dlp = grab(DN), s.plo = grab(PN), s.phi = grab(PN), s.spec = grab(SN * NB);
  }
  layer = (uint16_t *) heap_caps_malloc(px::W * px::H * 2, MALLOC_CAP_SPIRAM);
  paper = (uint16_t *) heap_caps_malloc(px::W * px::H * 2, MALLOC_CAP_SPIRAM);
  if (paper) make_paper();
}
inline void frame() {
  if (!px::buf || !layer || !paper || !st[NS - 1].spec) return;
  handle_touch();
  delay_s += std::max(-0.05f, std::min(0.05f, st[sel].delay - delay_s));  // ease, so the paper never jumps
  uint32_t ms = esphome::millis(), now = (uint32_t) nowf();
  if ((card_ev >= 0 || card_q >= 0) && ms - card_ms > 60000) card_ev = card_q = -1;
  if (view == 1) {
    draw_pen(now);
  } else {
    if (dirty || layer_view != view || ms - layer_ms > 2000) {  // the still part, redrawn when data lands
      uint16_t *save = px::buf;
      px::buf = layer;
      if (view == 0) build_drum(now);
      else build_noise(now);
      px::buf = save;
      layer_ms = ms, layer_view = view, dirty = false;
    }
    memcpy(px::buf + TOP * px::W, layer + TOP * px::W, (STRIP - TOP) * px::W * 2);
    if (view == 0 && have) draw_nib(now);
  }
  draw_top(now);
  draw_strip(now);
  if (card_ev >= 0 || card_q >= 0) draw_card(now);
  px::present();
}

}  // namespace seismograph
