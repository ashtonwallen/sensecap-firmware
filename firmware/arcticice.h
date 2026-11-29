// Arctic Ice: the NSIDC Sea Ice Index, drawn as a polar map and three charts. Swipe sideways between them.
//   MAP     today's ice by concentration on the 25 km grid (pale = solid pack, blue-grey = loose ice),
//           the orange 1981-2010 median edge for the date, latitude circles at 80/70/60 N. Tap a sea for its
//           card: extent (5-day average), change in a week, 1981-2010 average, rank among all years and a
//           year-long line against the average. Tap the card or the sea again to close it.
//   30 DAYS the last thirty daily maps, one a second; ice that formed since the day before is cyan, ice that
//           went is amber. Tap the map to pause; tap the strip of days to jump to one.
//   SEASON  this year's daily extent against last year, the record-low year and the 1981-2010 10-90% band.
//           Tap the chart for the values on that day.
//   YEARS   every year's extent on today's date, and every year's minimum. Tap a year for its card.
// Drawn at 240x240, shown at 2x through pixels.h (no LVGL). Nothing is redrawn unless the view changes.
// Data from companion/sensecap/arcticice.py through set_arcticice (tab-separated lines):
//   stat date ext med rank n low_year low_ext week_ago   (extents in 0.01 million km2)
//   grat pole_x pole_y r80 r70 r60 | ser NAME year v,v,... (every 2nd day) | yr year on min mm-dd max mm-dd partial
//   rg code name mm-dd ext ext7 avg rank n cur,... clim,...  (thousand km2, every 4th day)
//   begin tag days | reg tag offset rle | day tag i date ext med | map tag i offset rle | med tag i hex | end tag
// Map classes: 0 water, 1-7 ice (15/30/45/60/75/90/97% and up), 8 land, 9 coast, 10 lake, 11 pole hole,
// 12 missing, 13 Greenland. Credit: Sea Ice Index, National Snow and Ice Data Center.
#pragma once

#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace arcticice {

static_assert(px::W == 240 && px::SCALE == 2, "arcticice.h must be included before pixels.h");

static const int N = 240, CELLS = N * N, PACK = CELLS / 2, DAYS = 30, MEDMAX = 900, NSER = 6, NS = 184, NRS = 92;
enum { V_MAP, V_REPLAY, V_SEASON, V_YEARS, NVIEW };
enum { S_CUR, S_PREV, S_REC, S_P10, S_P50, S_P90 };

// ---- colours ------------------------------------------------------------------------------------------------
inline const uint16_t C_BG = px::hex(0x08141d), C_PANEL = px::hex(0x0d1d29), C_RULE = px::hex(0x23394a);
inline const uint16_t C_INK = px::hex(0xeef5f4), C_DIM = px::hex(0x9db3bc), C_FAINT = px::hex(0x587080);
inline const uint16_t C_SEA = px::hex(0x0d2638), C_SEA_EDGE = px::hex(0x143650), C_SEA_SEL = px::hex(0x1b4766);
inline const uint16_t C_LAND = px::hex(0x343a33), C_LAND_DK = px::hex(0x2d322c), C_RIM = px::hex(0x4d5547);
inline const uint16_t C_LAKE = px::hex(0x1a2f3c), C_HATCH = px::hex(0x4a5862), C_HATCH_LT = px::hex(0x75858f);
inline const uint16_t C_SHEET = px::hex(0xb3bec4), C_SHEET_DK = px::hex(0xa3afb6), C_SHEET_RIM = px::hex(0x7f8c93);
inline const uint16_t C_MED = px::hex(0xf39a3c), C_GAIN = px::hex(0x5fe0ff), C_LOSS = px::hex(0xe8794a);
inline const uint16_t C_GRAT = px::hex(0x3c6178), C_SEL = px::hex(0xfff3c4);
inline const uint16_t C_BAND = px::hex(0x163447), C_MEDLINE = px::hex(0x5d8aa0), C_PREV = px::hex(0x7f93a8);
inline const uint16_t C_REC = px::hex(0xe0a050);
inline const uint16_t ICE[8] = {0, px::hex(0x35607a), px::hex(0x4f7d97), px::hex(0x6c99b1), px::hex(0x8cb5c8),
                                px::hex(0xadcfdc), px::hex(0xcfe5ec), px::hex(0xf1f8fa)};
static const char *const MON[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
static const int MDAYS[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365};

// ---- data ---------------------------------------------------------------------------------------------------
struct Day { char date[11]; int ext, med; };
struct Stat { bool ok; char date[11]; int ext, med, rank, n, low_year, low_ext, week; };
struct Series { int year; int16_t v[NS]; };
struct Year { int16_t on, mn, mx; char mnd[6], mxd[6]; bool used, partial; };
struct Region { bool ok; char name[22], date[6]; int ext, ext7, avg, rank, n; int16_t cur[NRS], clim[NRS]; };

inline uint8_t *frames = nullptr, *incoming = nullptr;   // nibble-packed class maps, DAYS each
inline uint8_t *regions = nullptr, *reg_in = nullptr;    // nibble-packed region codes
inline uint8_t *meds = nullptr, *med_in = nullptr;       // per day MEDMAX points (x, y); 255,255 breaks a line
inline uint8_t *grid = nullptr, *prevgrid = nullptr;     // one decoded day, and the day before it
inline uint16_t med_n[DAYS], med_n_in[DAYS];
inline Day days[DAYS], staged[DAYS];
inline int filled[DAYS], reg_filled = 0, count = 0, expected = 0;
inline std::string tag;
inline Stat stat{};
inline Series ser[NSER];
inline bool ser_ok[NSER];
inline Year years[64];
inline int nyears = 0;
inline Region reg[16];
inline float pole_x = 121.6f, pole_y = 142.1f, rings[3] = {34.3f, 69.1f, 104.9f};

inline int card_y = 138;  // the region card sits away from the sea it describes
inline int view = V_MAP, sel_region = 0, rp = 0, cursor_i = -1, sel_year = -1, decoded = -1, decoded_prev = -1;
inline bool playing = true, dirty = true;
inline uint32_t step_ms = 0;

// ---- helpers ------------------------------------------------------------------------------------------------
inline int cls(const uint8_t *packed, int i) { uint8_t b = packed[i >> 1]; return (i & 1) ? b >> 4 : b & 15; }
inline void setcls(uint8_t *packed, int i, int c) {
  uint8_t &b = packed[i >> 1];
  b = (i & 1) ? (uint8_t) ((b & 0x0F) | (c << 4)) : (uint8_t) ((b & 0xF0) | c);
}
inline void copy(char *dst, size_t cap, const std::string &s) {
  size_t n = std::min(cap - 1, s.size());
  memcpy(dst, s.data(), n);
  dst[n] = 0;
}
inline int ival(const std::string &s, int missing = -1) { return s.empty() ? missing : atoi(s.c_str()); }
template <typename T> inline int csv(const std::string &s, T *out, int max) {
  int n = 0;
  size_t p = 0;
  while (n < max && p <= s.size()) {
    size_t q = s.find(',', p);
    if (q == std::string::npos) q = s.size();
    out[n++] = (T) (q > p ? atoi(s.c_str() + p) : -1);
    p = q + 1;
  }
  for (int i = n; i < max; i++) out[i] = -1;
  return n;
}
inline void millions(char *b, size_t n, int v) { snprintf(b, n, "%d.%02dM", v / 100, v % 100); }
inline void thousands(char *b, size_t n, int k) {
  if (k >= 1000) snprintf(b, n, "%d.%02dM", k / 1000, std::min(99, (k % 1000 + 5) / 10));
  else snprintf(b, n, "%dK", k);
}
inline void ordinal(char *b, size_t n, int rank, int total) {
  bool high = rank > (total + 1) / 2;
  int r = high ? total - rank + 1 : rank;
  const char *word = high ? "HIGHEST" : "LOWEST";
  if (r == 1) { snprintf(b, n, "%s OF %d", word, total); return; }
  const char *suf = (r % 100 >= 11 && r % 100 <= 13) ? "TH" : r % 10 == 1 ? "ST" : r % 10 == 2 ? "ND" : r % 10 == 3 ? "RD" : "TH";
  snprintf(b, n, "%d%s %s OF %d", r, suf, word, total);
}
inline void short_date(char *b, size_t n, const char *iso) {  // "2026-11-28" -> "NOV 28"
  int m = atoi(iso + 5), d = atoi(iso + 8);
  snprintf(b, n, "%s %d", MON[std::max(1, std::min(12, m)) - 1], d);
}
inline void md_date(char *b, size_t n, const char *md) {  // "11-28" -> "NOV 28"
  int m = atoi(md), d = atoi(md + 3);
  snprintf(b, n, "%s %d", MON[std::max(1, std::min(12, m)) - 1], d);
}
inline int text_r(int xr, int y, const char *s, uint16_t c, int sc = 1) {
  int x = xr - px::text_width(s, sc);
  px::text(x, y, s, c, sc);
  return x;
}
inline void darken_rows(int y0, int y1) {
  for (int i = y0 * N; i < y1 * N; i++) px::buf[i] = px::quarter(px::buf[i]);
}

// ---- receiving ------------------------------------------------------------------------------------------------
inline void drop_transfer() {
  heap_caps_free(incoming), heap_caps_free(reg_in), heap_caps_free(med_in);
  incoming = reg_in = med_in = nullptr;
  expected = 0;
}

// Letters 'a'..'p' are classes, digits after a letter repeat it. Returns the new cursor or -1.
inline int unrle(uint8_t *packed, int cursor, const std::string &s) {
  size_t i = 0;
  while (i < s.size()) {
    int c = s[i++] - 'a';
    if (c < 0 || c > 15) return -1;
    int run = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9' && run < 100000) run = run * 10 + (s[i++] - '0');
    if (run == 0) run = 1;
    if (run > CELLS - cursor) return -1;
    for (int k = 0; k < run; k++) setcls(packed, cursor + k, c);
    cursor += run;
  }
  return cursor;
}

inline void receive(const std::string &line) {
  std::string f[12];
  int n = px::split(line, f, 12);
  const std::string &k = f[0];
  if (k == "stat" && n >= 9) {
    copy(stat.date, sizeof stat.date, f[1]);
    stat.ext = ival(f[2]), stat.med = ival(f[3]), stat.rank = ival(f[4]), stat.n = ival(f[5]);
    stat.low_year = ival(f[6]), stat.low_ext = ival(f[7]), stat.week = ival(f[8]);
    stat.ok = stat.ext > 0 && stat.date[0];
  } else if (k == "grat" && n >= 6) {
    pole_x = atof(f[1].c_str()), pole_y = atof(f[2].c_str());
    for (int i = 0; i < 3; i++) rings[i] = atof(f[3 + i].c_str());
  } else if (k == "ser" && n >= 4) {
    static const char *const names[NSER] = {"CUR", "PREV", "REC", "P10", "P50", "P90"};
    for (int i = 0; i < NSER; i++)
      if (f[1] == names[i]) ser[i].year = ival(f[2], 0), csv(f[3], ser[i].v, NS), ser_ok[i] = true;
  } else if (k == "yr" && n >= 8) {
    int y = ival(f[1]) - 1979;
    if (y < 0 || y >= 64) return;
    Year &r = years[y];
    r.on = ival(f[2]), r.mn = ival(f[3]), r.mx = ival(f[5]), r.partial = f[7] == "1", r.used = true;
    copy(r.mnd, sizeof r.mnd, f[4]), copy(r.mxd, sizeof r.mxd, f[6]);
    nyears = std::max(nyears, y + 1);
  } else if (k == "rg" && n >= 11) {
    int c = ival(f[1]);
    if (c < 2 || c > 15) return;
    Region &r = reg[c];
    copy(r.name, sizeof r.name, f[2]), copy(r.date, sizeof r.date, f[3]);
    r.ext = ival(f[4]), r.ext7 = ival(f[5]), r.avg = ival(f[6]), r.rank = ival(f[7]), r.n = ival(f[8]);
    csv(f[9], r.cur, NRS), csv(f[10], r.clim, NRS);
    r.ok = r.ext >= 0;
  } else if (k == "begin" && n >= 3) {
    int total = ival(f[2]);
    drop_transfer();
    if (total < 1 || total > DAYS) return;
    incoming = (uint8_t *) heap_caps_malloc((size_t) total * PACK, MALLOC_CAP_SPIRAM);
    reg_in = (uint8_t *) heap_caps_malloc(PACK, MALLOC_CAP_SPIRAM);
    med_in = (uint8_t *) heap_caps_malloc((size_t) DAYS * MEDMAX * 2, MALLOC_CAP_SPIRAM);
    if (!incoming || !reg_in || !med_in) { drop_transfer(); return; }
    memset(incoming, 0, (size_t) total * PACK);
    memset(reg_in, 0, PACK);
    expected = total, tag = f[1], reg_filled = 0;
    for (int i = 0; i < DAYS; i++) filled[i] = 0, med_n_in[i] = 0, staged[i] = Day{};
  } else if (!incoming || n < 2 || f[1] != tag) {
    return;
  } else if (k == "end") {
    if (reg_filled != CELLS) { drop_transfer(); return; }
    for (int i = 0; i < expected; i++)
      if (filled[i] != CELLS || !staged[i].date[0]) { drop_transfer(); return; }
    heap_caps_free(frames), heap_caps_free(regions), heap_caps_free(meds);
    frames = incoming, regions = reg_in, meds = med_in;
    incoming = reg_in = med_in = nullptr;
    count = expected, expected = 0;
    for (int i = 0; i < DAYS; i++) days[i] = staged[i], med_n[i] = med_n_in[i];
    rp = count - 1, decoded = decoded_prev = -1, step_ms = esphome::millis();
  } else if (k == "reg" && n >= 4) {
    if (ival(f[2]) != reg_filled) return;
    int c = unrle(reg_in, reg_filled, f[3]);
    if (c > 0) reg_filled = c;
  } else if (n >= 4) {
    int idx = ival(f[2]);
    if (idx < 0 || idx >= expected) return;
    if (k == "day" && n >= 6) {
      copy(staged[idx].date, sizeof staged[idx].date, f[3]);
      staged[idx].ext = ival(f[4]), staged[idx].med = ival(f[5]);
    } else if (k == "map" && n >= 5) {
      if (ival(f[3]) != filled[idx]) return;
      int c = unrle(incoming + (size_t) idx * PACK, filled[idx], f[4]);
      if (c > 0) filled[idx] = c;
    } else if (k == "med") {
      uint8_t *out = med_in + (size_t) idx * MEDMAX * 2;
      int m = 0;
      const std::string &s = f[3];
      auto hex = [](char ch) { return ch >= 'a' ? ch - 'a' + 10 : ch - '0'; };
      for (size_t i = 0; i < s.size() && m < MEDMAX;) {
        if (s[i] == ',') { out[2 * m] = out[2 * m + 1] = 255, m++, i++; continue; }
        if (i + 4 > s.size()) break;
        out[2 * m] = hex(s[i]) * 16 + hex(s[i + 1]), out[2 * m + 1] = hex(s[i + 2]) * 16 + hex(s[i + 3]);
        m++, i += 4;
      }
      med_n_in[idx] = m;
    }
  }
}

inline void update(const std::string &data) {
  size_t start = 0;
  while (start < data.size()) {
    size_t end = data.find('\n', start);
    receive(data.substr(start, end == std::string::npos ? std::string::npos : end - start));
    if (end == std::string::npos) break;
    start = end + 1;
  }
  dirty = true;
}

// ---- map ------------------------------------------------------------------------------------------------------
inline bool decode(int idx, uint8_t *&dst, int &which) {
  if (!dst) dst = (uint8_t *) heap_caps_malloc(CELLS, MALLOC_CAP_SPIRAM);
  if (!dst || !frames || idx < 0 || idx >= count) return false;
  if (which == idx) return true;
  const uint8_t *src = frames + (size_t) idx * PACK;
  for (int i = 0; i < PACK; i++) dst[2 * i] = src[i] & 15, dst[2 * i + 1] = src[i] >> 4;
  which = idx;
  return true;
}
inline bool is_sea(int c) { return c <= 7; }
inline bool is_ice(int c) { return c >= 1 && c <= 7; }
inline uint32_t speckle(int x, int y) { return ((uint32_t) (x * 73856093) ^ (uint32_t) (y * 19349663)) % 11; }

// Draws day idx over the whole canvas. prev >= 0 marks ice gained and lost since that day.
inline void draw_map(int idx, int prev, int sel) {
  if (!decode(idx, grid, decoded)) return;
  bool changes = prev >= 0 && decode(prev, prevgrid, decoded_prev);
  for (int y = 0; y < N; y++) {
    const uint8_t *row = grid + y * N;
    uint16_t *out = px::buf + y * N;
    for (int x = 0; x < N; x++) {
      int c = row[x];
      int l = x > 0 ? row[x - 1] : c, r = x < N - 1 ? row[x + 1] : c;
      int u = y > 0 ? row[x - N] : c, d = y < N - 1 ? row[x + N] : c;
      uint16_t col;
      if (c == 0) {
        col = (is_ice(l) || is_ice(r) || is_ice(u) || is_ice(d)) ? C_SEA_EDGE : C_SEA;
        if (sel && regions && cls(regions, y * N + x) == sel) col = C_SEA_SEL;
        if (changes && is_ice(prevgrid[y * N + x])) col = C_LOSS;
      } else if (c <= 7) {
        col = ICE[c];
        if (changes && prevgrid[y * N + x] == 0) col = C_GAIN;
      } else if (c == 8 || c == 9) {
        bool rim = c == 9 || is_sea(l) || is_sea(r) || is_sea(u) || is_sea(d);
        col = rim ? C_RIM : speckle(x, y) == 0 ? C_LAND_DK : C_LAND;
      } else if (c == 13) {
        bool rim = l != 13 || r != 13 || u != 13 || d != 13;
        col = rim ? C_SHEET_RIM : speckle(x, y) == 0 ? C_SHEET_DK : C_SHEET;
      } else if (c == 10) {
        col = C_LAKE;
      } else {
        col = ((x + y) & 3) == 0 ? C_HATCH_LT : C_HATCH;  // pole hole or missing: no reading
      }
      out[x] = col;
    }
  }
  // Latitude circles: dotted, over the sea only.
  for (int k = 0; k < 3; k++) {
    float r = rings[k];
    int steps = (int) (6.2832f * r / 3.0f);
    for (int s = 0; s < steps; s++) {
      float a = s * 6.2832f / steps;
      int x = (int) (pole_x + r * cosf(a)), y = (int) (pole_y + r * sinf(a));
      if (x < 0 || y < 0 || x >= N || y >= N || !is_sea(grid[y * N + x])) continue;
      px::buf[y * N + x] = grid[y * N + x] >= 5 ? ICE[4] : C_GRAT;
    }
  }
  int qx = (int) pole_x, qy = (int) pole_y;
  px::put(qx, qy, C_FAINT), px::put(qx - 1, qy, C_FAINT), px::put(qx + 1, qy, C_FAINT);
  px::put(qx, qy - 1, C_FAINT), px::put(qx, qy + 1, C_FAINT);
  // Selected sea: outline where it meets another sea.
  if (sel && regions) {
    for (int y = 1; y < N - 1; y++)
      for (int x = 1; x < N - 1; x++) {
        int i = y * N + x;
        if (cls(regions, i) != sel || !is_sea(grid[i])) continue;
        int a = cls(regions, i - 1), b = cls(regions, i + 1), c = cls(regions, i - N), d = cls(regions, i + N);
        if ((a != sel && a) || (b != sel && b) || (c != sel && c) || (d != sel && d)) px::buf[i] = C_SEL;
      }
  }
  // 1981-2010 median edge for the date.
  if (meds && med_n[idx] > 1) {
    const uint8_t *p = meds + (size_t) idx * MEDMAX * 2;
    for (int i = 1; i < med_n[idx]; i++) {
      if (p[2 * i] == 255 || p[2 * i - 2] == 255) continue;
      px::line(p[2 * i - 2], p[2 * i - 1], p[2 * i], p[2 * i + 1], C_MED);
    }
  }
}

// ---- chrome ---------------------------------------------------------------------------------------------------
inline void header(const char *title, const char *right, bool over_map) {
  if (over_map) darken_rows(0, 16);
  else px::rect(0, 0, N, 16, C_PANEL);
  px::text(6, 5, title, C_INK);
  if (right && *right) text_r(234, 5, right, C_DIM);
  for (int i = 0; i < NVIEW; i++) px::rect(120 - NVIEW * 4 + i * 8 + 2, 7, 3, 3, i == view ? C_INK : C_FAINT);
}

inline void region_card(const Region &r) {
  char b[48], c[32];
  const int Y = card_y;
  px::rect(0, Y, N, 102, C_PANEL);
  px::rect(0, Y == 138 ? Y : Y + 100, N, 2, C_SEL);
  int sc = px::text_width(r.name, 2) <= 228 ? 2 : 1;
  px::text(6, Y + 7 + (sc == 1 ? 4 : 0), r.name, C_INK, sc);
  if (!r.ok) {
    px::text(6, Y + 30, "NO REGIONAL VALUE", C_DIM);
    return;
  }
  thousands(c, sizeof c, r.ext);
  snprintf(b, sizeof b, "%s KM2", c);
  px::text(6, Y + 26, b, C_INK, 2);
  md_date(c, sizeof c, r.date);
  snprintf(b, sizeof b, "5 DAY AVG %s", c);
  text_r(234, Y + 30, b, C_DIM);
  if (r.ext7 >= 0) {
    int d = r.ext - r.ext7;
    thousands(c, sizeof c, abs(d));
    snprintf(b, sizeof b, d == 0 ? "NO CHANGE IN 7 DAYS" : "%s%s KM2 IN 7 DAYS", d > 0 ? "+" : "-", c);
    px::text(6, Y + 46, b, d > 0 ? C_GAIN : d < 0 ? C_LOSS : C_DIM);
  }
  if (r.avg >= 0) {
    thousands(c, sizeof c, r.avg);
    snprintf(b, sizeof b, "1981-2010 AVG %s", c);
    px::text(6, Y + 58, b, C_DIM);
  }
  if (r.rank > 0) {
    ordinal(b, sizeof b, r.rank, r.n);
    text_r(234, Y + 58, b, r.rank <= 3 ? C_REC : C_DIM);
  }
  // A year of it: this year against the 1981-2010 average.
  const int x0 = 6, w = 228, top = Y + 72, h = 24;
  int hi = 1;
  for (int i = 0; i < NRS; i++) hi = std::max<int>(hi, std::max(r.cur[i], r.clim[i]));
  px::hline(x0, top + h, w, C_RULE);
  for (int m = 0; m <= 12; m++) px::vline(x0 + MDAYS[m] * w / 365, top + h - 1, 2, C_RULE);
  auto yv = [&](int v) { return top + h - v * h / hi; };
  for (int i = 1; i < NRS; i++) {
    int xa = x0 + (i - 1) * 4 * w / 365, xb = x0 + i * 4 * w / 365;
    if (r.clim[i - 1] >= 0 && r.clim[i] >= 0) px::line(xa, yv(r.clim[i - 1]), xb, yv(r.clim[i]), C_MEDLINE);
  }
  int last = -1;
  for (int i = 1; i < NRS; i++) {
    int xa = x0 + (i - 1) * 4 * w / 365, xb = x0 + i * 4 * w / 365;
    if (r.cur[i - 1] >= 0 && r.cur[i] >= 0) {
      px::line(xa, yv(r.cur[i - 1]), xb, yv(r.cur[i]), C_INK);
      px::line(xa, yv(r.cur[i - 1]) - 1, xb, yv(r.cur[i]) - 1, C_INK);
      last = i;
    }
  }
  if (last >= 0) px::disc(x0 + last * 4 * w / 365, yv(r.cur[last]), 2, C_INK);
}

inline void map_footer() {
  char b[40], c[32];
  darken_rows(212, N);
  if (!stat.ok) return;
  millions(c, sizeof c, stat.ext);
  c[strlen(c) - 1] = 0;
  px::text(6, 218, c, C_INK, 2);
  px::text(8 + px::text_width(c, 2), 225, "M KM2", C_DIM);
  ordinal(b, sizeof b, stat.rank, stat.n);
  text_r(234, 215, b, stat.rank <= 3 ? C_REC : C_DIM);
  millions(c, sizeof c, stat.med);
  snprintf(b, sizeof b, "MEDIAN %s", c);
  int x = text_r(234, 227, b, C_DIM);
  px::rect(x - 11, 230, 7, 2, C_MED);
}

inline void waiting(const char *what) {
  px::fill(C_BG);
  for (int y = 151; y < N; y++) px::hline(0, y, N, (y & 1) ? C_SEA : C_SEA_EDGE);
  static const char *const floe[] = {
      "......aaaaaa..........", "...aaabbbbbbaaa.......", ".aabbbbbbbbbbbbaaa....", "abbbbbbbbbbbbbbbbbaa..",
      "cccccccccccccccccccccc", ".dddddddddddddddddddd.", "....dddddddddddddd....",
  };
  static const uint16_t cols[] = {C_INK, ICE[6], ICE[4], C_SEA_SEL};
  px::sprite(109, 147, floe, 7, "abcd", cols);
  px::text_center(120, 60, "ARCTIC SEA ICE", C_INK, 2);
  px::text_center(120, 100, what, C_DIM);
}

// ---- views ----------------------------------------------------------------------------------------------------
inline void view_map() {
  char b[24] = "";
  if (!frames) {
    waiting(stat.ok ? "LOADING MAPS" : "WAITING FOR PC");
    header("ARCTIC SEA ICE", "", false);
    if (stat.ok) map_footer();
    return;
  }
  draw_map(count - 1, -1, sel_region);
  short_date(b, sizeof b, days[count - 1].date);
  header("ARCTIC SEA ICE", b, true);
  if (sel_region && reg[sel_region].name[0]) {
    if (card_y == 138) region_card(reg[sel_region]);
    else map_footer(), region_card(reg[sel_region]);
  } else {
    map_footer();
  }
}

inline void view_replay() {
  char b[40], c[16];
  if (!frames) {
    waiting(stat.ok ? "LOADING MAPS" : "WAITING FOR PC");
    header("30 DAYS", "", false);
    return;
  }
  rp = std::max(0, std::min(rp, count - 1));
  draw_map(rp, rp > 0 ? rp - 1 : -1, 0);
  short_date(b, sizeof b, days[rp].date);
  header("30 DAYS", b, true);
  darken_rows(208, N);
  millions(c, sizeof c, days[rp].ext);
  snprintf(b, sizeof b, "%s KM2", c);
  px::text(6, 212, b, C_INK);
  if (!playing) px::text(12 + px::text_width(b), 212, "PAUSED", C_DIM);
  int x = text_r(234, 212, "LOST", C_DIM);
  px::rect(x - 8, 213, 5, 5, C_LOSS);
  x = text_r(x - 13, 212, "NEW ICE", C_DIM);
  px::rect(x - 8, 213, 5, 5, C_GAIN);
  // Strip of days: one tick per map, the shown one tall.
  for (int i = 0; i < count; i++) {
    int tx = 6 + i * 228 / count, tw = std::max(2, 228 / count - 2);
    bool on = i == rp;
    px::rect(tx, on ? 224 : 228, tw, on ? 10 : 4, on ? C_INK : (i > rp ? C_FAINT : C_DIM));
  }
}

// Season chart geometry: samples every 2nd day, extents 2..17 million km2.
static const int SX0 = 22, SX1 = 234, SY0 = 24, SY1 = 186;
inline int sx(int i) { return SX0 + i * 2 * (SX1 - SX0) / 366; }
inline int sy(int v) { return SY1 - (v - 200) * (SY1 - SY0) / 1500; }
inline void series_line(const Series &s, uint16_t c, bool thick) {
  for (int i = 1; i < NS; i++) {
    if (s.v[i - 1] < 0 || s.v[i] < 0) continue;
    px::line(sx(i - 1), sy(s.v[i - 1]), sx(i), sy(s.v[i]), c);
    if (thick) px::line(sx(i - 1), sy(s.v[i - 1]) - 1, sx(i), sy(s.v[i]) - 1, c);
  }
}

inline void view_season() {
  char b[48], c[16], d[16] = "";
  px::fill(C_BG);
  if (stat.ok) short_date(d, sizeof d, stat.date);
  header("SEASON", d, false);
  if (!ser_ok[S_CUR]) {
    px::text_center(120, 100, "WAITING FOR PC", C_DIM);
    return;
  }
  for (int m = 4; m <= 16; m += 4) {
    px::hline(SX0, sy(m * 100), SX1 - SX0, C_RULE);
    snprintf(b, sizeof b, "%d", m);
    text_r(SX0 - 4, sy(m * 100) - 3, b, C_FAINT);
  }
  for (int m = 0; m < 12; m++) {
    int x = SX0 + MDAYS[m] * (SX1 - SX0) / 366;
    px::vline(x, SY1 + 1, 2, C_RULE);
    char l[2] = {MON[m][0], 0};
    px::text(x + (SX1 - SX0) / 24 - 2, SY1 + 4, l, C_FAINT);
  }
  if (ser_ok[S_P10] && ser_ok[S_P90])
    for (int i = 0; i < NS; i++)
      if (ser[S_P10].v[i] > 0 && ser[S_P90].v[i] > 0) {
        int x0 = sx(i), x1 = std::max(x0 + 1, sx(i + 1));
        int y0 = sy(ser[S_P90].v[i]), y1 = sy(ser[S_P10].v[i]);
        px::rect(x0, y0, x1 - x0, y1 - y0 + 1, C_BAND);
      }
  if (ser_ok[S_P50]) series_line(ser[S_P50], C_MEDLINE, false);
  if (ser_ok[S_REC]) series_line(ser[S_REC], C_REC, false);
  if (ser_ok[S_PREV]) series_line(ser[S_PREV], C_PREV, false);
  series_line(ser[S_CUR], C_INK, true);
  int last = -1;
  for (int i = 0; i < NS; i++) if (ser[S_CUR].v[i] > 0) last = i;
  if (last >= 0) px::disc(sx(last), sy(ser[S_CUR].v[last]), 2, C_INK);
  // Legend.
  const uint16_t kc[3] = {C_INK, C_PREV, C_REC};
  const int ky[3] = {ser[S_CUR].year, ser[S_PREV].year, ser[S_REC].year};
  for (int k = 0; k < 4; k++) {
    int x = k % 2 ? 122 : 8, y = k / 2 ? 226 : 212;
    if (k == 3) {
      px::rect(x, y, 10, 7, C_BAND), px::hline(x, y + 3, 10, C_MEDLINE);
      px::text(x + 14, y, "1981-2010 10-90%", C_DIM);
      continue;
    }
    px::rect(x, y + 2, 10, 3, kc[k]);
    snprintf(b, sizeof b, k == 2 ? "%d RECORD LOW" : "%d", ky[k]);
    px::text(x + 14, y, b, k == 0 ? C_INK : C_DIM);
  }
  // Cursor readout.
  if (cursor_i >= 0 && cursor_i < NS) {
    int x = sx(cursor_i);
    for (int y = SY0 + 22; y <= SY1; y += 2) px::put(x, y, C_DIM);
    int doy = cursor_i * 2, m = 0;
    while (m < 11 && doy >= MDAYS[m + 1]) m++;
    snprintf(b, sizeof b, "%s %d", MON[m], doy - MDAYS[m] + 1);
    px::rect(SX0, SY0 - 2, SX1 - SX0, 22, C_PANEL);
    px::text(SX0 + 4, SY0 + 1, b, C_INK);
    int v = ser[S_CUR].v[cursor_i];
    if (v > 0) millions(c, sizeof c, v), snprintf(b, sizeof b, "%d %s", ser[S_CUR].year, c);
    else snprintf(b, sizeof b, "%d -", ser[S_CUR].year);
    text_r(SX1 - 4, SY0 + 1, b, C_INK);
    int med = ser_ok[S_P50] ? ser[S_P50].v[cursor_i] : -1;
    if (med > 0) {
      millions(c, sizeof c, med);
      snprintf(b, sizeof b, "MEDIAN %s", c);
      text_r(SX1 - 4, SY0 + 11, b, C_MEDLINE);
    }
    int pv = ser_ok[S_PREV] ? ser[S_PREV].v[cursor_i] : -1;
    if (pv > 0) {
      millions(c, sizeof c, pv);
      snprintf(b, sizeof b, "%d %s", ser[S_PREV].year, c);
      px::text(SX0 + 4, SY0 + 11, b, C_PREV);
    }
  }
}

// Years: one dot column per year, for the extent on today's date and for the year's minimum.
static const int YX0 = 26, YW = 4;
inline int year_x(int i) { return YX0 + i * YW + 1; }
inline void dot_chart(int top, int bottom, bool minimum, const char *label) {
  char b[24];
  int lo = 9999, hi = 0, lowest = -1;
  for (int i = 0; i < nyears; i++) {
    int v = minimum ? years[i].mn : years[i].on;
    if (!years[i].used || v <= 0) continue;
    lo = std::min(lo, v), hi = std::max(hi, v);
    if (lowest < 0 || v < (minimum ? years[lowest].mn : years[lowest].on)) lowest = i;
  }
  px::text(6, top - 15, label, C_DIM);
  if (hi == 0) return;
  int a = lo / 100, z = (hi + 99) / 100;
  if (z - a < 2) z = a + 2;
  auto yv = [&](int v) { return bottom - (v - a * 100) * (bottom - top) / ((z - a) * 100); };
  for (int m = a; m <= z; m++) {
    int y = yv(m * 100);
    for (int x = YX0; x < YX0 + nyears * YW; x += 2) px::put(x, y, C_RULE);
    snprintf(b, sizeof b, "%d", m);
    if (m == a || m == z || z - a <= 5) text_r(YX0 - 4, y - 3, b, C_FAINT);
  }
  for (int i = 0; i < nyears; i++) {
    int v = minimum ? years[i].mn : years[i].on;
    if (!years[i].used || v <= 0) continue;
    int x = year_x(i), y = yv(v);
    bool cur = i == nyears - 1, picked = i == sel_year;
    if (picked) px::rect(x - 1, top - 2, 4, bottom - top + 3, C_RULE);
    px::vline(x, y + 2, bottom - y - 1, picked ? C_DIM : C_RULE);
    uint16_t c = cur || picked ? C_INK : i == lowest ? C_REC : C_MEDLINE;
    if (cur && minimum && years[i].partial && atoi(stat.date + 5) < 10) c = C_DIM;  // the melt season is not over
    if (cur) px::rect(x - 1, y - 1, 4, 4, c);
    else px::rect(x, y, 2, 2, c);
  }
}

inline void year_card(int i) {
  char b[48], c[32], d[16];
  const Year &y = years[i];
  const int Y = 150;
  px::rect(0, Y, N, N - Y, C_PANEL);
  px::rect(0, Y, N, 2, i == nyears - 1 ? C_INK : C_MEDLINE);
  snprintf(b, sizeof b, "%d", 1979 + i);
  px::text(6, Y + 8, b, C_INK, 2);
  if (y.on > 0) {
    millions(c, sizeof c, y.on);
    short_date(d, sizeof d, stat.date);
    snprintf(b, sizeof b, "%s  %s KM2", d, c);
    text_r(234, Y + 12, b, C_INK);
  }
  millions(c, sizeof c, y.mn), md_date(d, sizeof d, y.mnd);
  snprintf(b, sizeof b, "MINIMUM  %s KM2  %s", c, d);
  px::text(6, Y + 32, b, C_DIM);
  millions(c, sizeof c, y.mx), md_date(d, sizeof d, y.mxd);
  snprintf(b, sizeof b, "MAXIMUM  %s KM2  %s", c, d);
  px::text(6, Y + 46, b, C_DIM);
  int rank = 1, total = 0;
  for (int k = 0; k < nyears; k++)
    if (years[k].used && years[k].on > 0) total++, rank += years[k].on < y.on;
  if (y.on > 0) {
    short_date(d, sizeof d, stat.date);
    ordinal(c, sizeof c, rank, total);
    snprintf(b, sizeof b, "%s ON %s", c, d);
    px::text(6, Y + 62, b, rank <= 3 ? C_REC : C_DIM);
  }
  if (y.partial) px::text(6, Y + 76, "SO FAR THIS YEAR", C_FAINT);
}

inline void view_years() {
  char b[40], d[16] = "";
  px::fill(C_BG);
  if (stat.ok) short_date(d, sizeof d, stat.date);
  header("YEARS", d, false);
  if (!nyears) {
    px::text_center(120, 100, "WAITING FOR PC", C_DIM);
    return;
  }
  snprintf(b, sizeof b, "EXTENT ON %s, M KM2", d);
  dot_chart(42, 104, false, b);
  dot_chart(134, 186, true, "YEARLY MINIMUM, M KM2");
  for (int y = 1980; y <= 1978 + nyears; y += 10) {
    snprintf(b, sizeof b, "%d", y);
    px::text_center(year_x(y - 1979), 195, b, C_FAINT);
    px::vline(year_x(y - 1979), 190, 3, C_RULE);
  }
  if (sel_year >= 0 && sel_year < nyears && years[sel_year].used) {
    year_card(sel_year);
  } else if (stat.ok) {
    char c[32];
    px::hline(6, 208, 228, C_RULE);
    ordinal(c, sizeof c, stat.rank, stat.n);
    snprintf(b, sizeof b, "%d: %s", 1978 + nyears, c);
    px::text(6, 214, b, stat.rank <= 3 ? C_REC : C_INK);
    millions(c, sizeof c, stat.low_ext);
    snprintf(b, sizeof b, "LOWEST ON %s: %d, %s", d, stat.low_year, c);
    px::text(6, 227, b, C_DIM);
  }
}

// ---- touch and frame ------------------------------------------------------------------------------------------
inline void touch(px::Event e) {
  if (e == px::NONE || e == px::HOLD) return;
  int x = px::event_x, y = px::event_y;
  dirty = true;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    view = (view + (e == px::SWIPE_LEFT ? 1 : NVIEW - 1)) % NVIEW;
    sel_region = 0, sel_year = -1, cursor_i = -1;
    if (view == V_REPLAY) rp = 0, playing = true, step_ms = esphome::millis();
    return;
  }
  if (e != px::TAP) return;
  if (view == V_MAP) {
    if (sel_region && y >= card_y && y < card_y + 102) { sel_region = 0; return; }
    int r = regions && y >= 0 && y < N && x >= 0 && x < N ? cls(regions, y * N + x) : 0;
    sel_region = (r >= 2 && r != sel_region) ? r : 0;
    if (sel_region) {
      long sum = 0, n = 0;
      for (int i = 0; i < CELLS; i++) if (cls(regions, i) == sel_region) sum += i / N, n++;
      card_y = n && sum / n > 118 ? 16 : 138;
    }
  } else if (view == V_REPLAY) {
    if (y >= 220 && count) rp = std::max(0, std::min(count - 1, (x - 6) * count / 228)), playing = false;
    else playing = !playing;
    step_ms = esphome::millis();
  } else if (view == V_SEASON) {
    int i = (x - SX0) * 366 / (SX1 - SX0) / 2;
    cursor_i = (y >= SY0 - 4 && y <= SY1 + 10 && i >= 0 && i < NS && i != cursor_i) ? i : -1;
  } else if (view == V_YEARS) {
    if (sel_year >= 0 && y >= 150) { sel_year = -1; return; }
    int i = (x - YX0) / YW;
    sel_year = (y < 200 && x >= YX0 && i < nyears && years[i].used && i != sel_year) ? i : -1;
  }
}

inline void frame() {
  if (!px::buf) return;
  uint32_t now = esphome::millis();
  touch(px::poll());
  if (view == V_REPLAY && playing && count > 1 && now - step_ms >= (rp == count - 1 ? 3000u : 1000u)) {
    rp = (rp + 1) % count, step_ms = now, dirty = true;
  }
  if (!dirty) return;
  dirty = false;
  switch (view) {
    case V_MAP: view_map(); break;
    case V_REPLAY: view_replay(); break;
    case V_SEASON: view_season(); break;
    default: view_years(); break;
  }
  px::present();
}

}  // namespace arcticice
