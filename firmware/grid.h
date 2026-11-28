// Grid: ISO New England's live power system as a small still landscape.
// Left to right: hydro dam spilling, nuclear dome steaming, gas plant smoking, wood/refuse burner, oil peaker
// (fires only when oil is running), wind turbines on the ridge, solar field. Each is animated in proportion to
// its live share of supply. Imports arrive on the pylon lines (Quebec and New York from the left, New Brunswick
// from the right); pulses run toward the city for imports and away for exports. The city's lit windows follow
// demand. Night is drawn from the clock. Bottom panel: demand, prices (hub and Maine), CO2, forecast peak.
// Touch: tap a plant, a tie line or the city for its numbers (tap again to close); swipe left/right for charts
// (today's demand curve with the forecast, fuel mix bars, ties).
// 240x240 at 2x through pixels.h (no LVGL). companion/sensecap/grid.py sends tab-separated lines through the
// set_grid action; see that file for the line formats.
#pragma once

#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace grid {

static_assert(px::W == 240 && px::SCALE == 2, "grid.h must be included before pixels.h");

enum Fuel { GAS, NUC, HYD, WND, SOL, BIO, OIL, COL, OTH, NFUEL };
static const char *const KEY[NFUEL] = {"GAS", "NUC", "HYD", "WND", "SOL", "BIO", "OIL", "COL", "OTH"};
static const char *const LONG[NFUEL] = {"NATURAL GAS", "NUCLEAR", "HYDRO", "WIND", "SOLAR", "WOOD AND REFUSE",
                                        "OIL", "COAL", "OTHER"};
static const uint32_t FCOL[NFUEL] = {0xE08A3C, 0xB48CE0, 0x4AA3E8, 0x7FD6C2, 0xF2D34B, 0x9BB85A, 0xD9534F, 0x8A8A8A, 0x6C7A89};
static const char *const TIE_KEY[3] = {"QC", "NY", "NB"};
static const char *const TIE_LONG[3] = {"QUEBEC", "NEW YORK", "NEW BRUNSWICK"};

struct State {
  float mw[NFUEL] = {0};
  bool marginal[NFUEL] = {false};
  float tie[3] = {0, 0, 0}, tie_all = 0;
  bool has_tie = false;
  float demand = 0, peak = 0, gen = 0, hub = 0, maine = 0, co2 = -1, co2_tpm = 0;
  int peak_h = 0;
  std::string at;
  int16_t load[48], fc[24];  // tens of MW; -1 = none
};
inline State S;
inline uint32_t rx_ms = 0, sel_ms = 0;
inline int page = 0, sel = -1;  // sel: 0..NFUEL-1 plant, 20..22 tie, 30 city
inline bool clock_ok = false;
inline int clock_h = 12, clock_m = 0, clock_mon = 6;
inline float spin = 0;

static const uint16_t K_TXT = 0xF79C, K_DIM = 0x8C92, K_PANEL = 0x0863, K_RULE = 0x2969;

// pixels.h has no dollar sign; this draws text with one.
inline void txt(int x, int y, const char *s, uint16_t c, int sc = 1) {
  static const uint8_t D[7] = {4, 15, 20, 14, 5, 30, 4};
  char one[2] = {0, 0};
  for (int i = 0; s[i]; i++) {
    if (s[i] == '$') {
      for (int r = 0; r < 7; r++)
        for (int k = 0; k < 5; k++)
          if (D[r] & (16 >> k)) px::rect(x + (i * 6 + k) * sc, y + r * sc, sc, sc, c);
    } else one[0] = s[i], px::text(x + i * 6 * sc, y, one, c, sc);
  }
}

inline float supply() {
  float s = S.gen;
  for (float t : S.tie)
    if (t > 0) s += t;
  if (!S.has_tie && S.tie_all > 0) s += S.tie_all;
  return std::max(1.0f, s);
}
inline float share(int f) { return S.mw[f] / supply(); }
inline float imports() { return S.has_tie ? S.tie[0] + S.tie[1] + S.tie[2] : S.tie_all; }

// 0 night .. 1 day, from the clock; sunrise/sunset by month for Portland, Maine (local time, rough).
inline float daylight() {
  static const float RISE[12] = {7.2f, 6.6f, 6.8f, 5.9f, 5.2f, 5.0f, 5.2f, 5.7f, 6.3f, 6.9f, 6.5f, 7.1f};
  static const float SET[12] = {16.5f, 17.2f, 18.8f, 19.4f, 20.0f, 20.4f, 20.3f, 19.6f, 18.7f, 17.8f, 16.2f, 16.0f};
  if (!clock_ok) return 1;
  float h = clock_h + clock_m / 60.0f, r = RISE[(clock_mon + 11) % 12], s = SET[(clock_mon + 11) % 12];
  float a = (h - (r - 0.5f)), b = ((s + 0.5f) - h);
  return std::max(0.0f, std::min(1.0f, std::min(a, b)));
}

inline uint16_t sky_at(int y, float d) {
  uint16_t top = px::mix(px::hex(0x070B1A), px::hex(0x5B9BD8), d), low = px::mix(px::hex(0x16203A), px::hex(0xCFE4F2), d);
  if (d > 0.02f && d < 0.98f) low = px::mix(low, px::hex(0xF0A060), 1 - fabsf(d - 0.5f) * 2);
  return px::mix(top, low, std::min(1.0f, y / 110.0f));
}

inline void smoke(int x, int y, float amount, uint16_t c, float d, int seed, float drift = 0.35f) {
  if (amount <= 0.004f) return;
  uint32_t now = esphome::millis();
  int n = 2 + (int) (amount * 14), life = 26 + (int) (amount * 30);
  for (int k = 0; k < n; k++) {
    int t = (now / 70 + k * life / n + seed * 7) % life;
    float u = t / (float) life;
    int r = 1 + (int) (u * (2 + amount * 5));
    int xx = x + (int) (t * drift + sinf(t * 0.35f + k + seed) * 1.5f), yy = y - t;
    if (yy < 14) continue;
    px::disc(xx, yy, r, px::mix(c, sky_at(yy, d), 0.25f + u * 0.7f));
  }
}

inline void label(int cx, int f) {
  char b[8];
  snprintf(b, sizeof b, "%d%%", (int) lroundf(share(f) * 100));
  px::text_center(cx, 131, KEY[f], S.marginal[f] ? px::hex(0xFFD24A) : K_DIM);
  px::text_center(cx, 140, b, K_TXT);
}

inline void pylon(int x, int y, uint16_t c) {
  px::line(x - 3, y + 14, x, y, c), px::line(x + 3, y + 14, x, y, c);
  px::hline(x - 4, y + 2, 9, c), px::hline(x - 3, y + 6, 7, c), px::hline(x - 2, y + 10, 5, c);
}

// wire from (x0,y) to (x1,y) with sag; pulses run from x0 to x1 when mw > 0, back when negative
inline void wire(int x0, int x1, int y, float mw, uint16_t c) {
  uint32_t now = esphome::millis();
  int w = abs(x1 - x0), d = x1 > x0 ? 1 : -1;
  auto wy = [&](int i) { float u = (i % 34) / 34.0f; return y + (int) lroundf(4 * u * (1 - u) * 3); };
  for (int i = 0; i <= w; i++) px::put(x0 + i * d, wy(i), c);
  float a = fabsf(mw);
  if (a < 20) return;
  int n = 1 + (int) std::min(5.0f, a / 350), gap = w / n;
  int off = (int) ((now / (uint32_t) (90 - std::min(60.0f, a / 30))) % (uint32_t) std::max(1, gap));
  for (int k = 0; k < n; k++) {
    int i = k * gap + (mw > 0 ? off : gap - 1 - off);
    if (i < 0 || i > w) continue;
    px::rect(x0 + i * d - 1, wy(i) - 1, 3, 3, px::hex(0xFFF2A0)), px::put(x0 + i * d, wy(i), 0xFFFF);
  }
}

inline void draw_scene() {
  uint32_t now = esphome::millis();
  float d = daylight();
  for (int y = 12; y < 150; y++) px::hline(0, y, 240, sky_at(y, d));
  if (d < 0.4f)
    for (int k = 0; k < 40; k++) {
      int sx = (k * 97 + 13) % 240, sy = 14 + (k * 53) % 70;
      if ((now / 900 + k) % 9) px::put(sx, sy, px::mix(sky_at(sy, d), 0xFFFF, 0.7f * (1 - d / 0.4f)));
    }
  uint16_t hill_far = px::mix(px::hex(0x0D1420), px::hex(0x6E8FA6), d), hill = px::mix(px::hex(0x0A1612), px::hex(0x3F6B4A), d),
           ground = px::mix(px::hex(0x0B140F), px::hex(0x4F7F4A), d), dark = px::mix(px::hex(0x0A0D12), px::hex(0x39424E), d),
           wall = px::mix(px::hex(0x141A22), px::hex(0x9AA3AE), d), lit = px::hex(0xFFD98A);
  for (int x = 0; x < 240; x++) {
    int h1 = 84 + (int) (sinf(x * 0.031f) * 9 + sinf(x * 0.083f + 1) * 4);
    px::vline(x, h1, 128 - h1, hill_far);
    int h2 = x < 60 ? 96 - (int) (sinf(x * 0.052f) * 10) : x > 170 ? 106 - (int) (sinf((x - 170) * 0.045f) * 9) : 118 + (int) (sinf(x * 0.2f) * 2);
    px::vline(x, h2, 128 - h2, hill);
  }
  px::rect(0, 126, 240, 3, ground), px::rect(0, 129, 240, 21, px::hex(0x0E141A));

  // hydro dam in the left valley
  float hy = share(HYD);
  px::rect(2, 108, 12, 18, px::mix(px::hex(0x0E1B2A), px::hex(0x3F8FCF), d));  // reservoir
  for (int j = 0; j < 22; j++) px::hline(14 + j / 3, 106 + j, 22 - j / 3, wall);
  px::hline(12, 105, 26, px::mix(wall, 0xFFFF, 0.2f));
  int gates = hy > 0.001f ? 1 + (int) std::min(3.0f, hy * 40) : 0;
  for (int g = 0; g < gates; g++) {
    int gx = 17 + g * 5;
    for (int j = 0; j < 19; j++) px::rect(gx, 108 + j, 3, 1, (j + now / 60 + g) % 4 < 2 ? px::hex(0xDCEFFF) : px::hex(0x8CC6F0));
    px::disc(gx + 1 + (int) ((now / 110 + g) % 3) - 1, 127, 2, px::hex(0xDCEFFF));
  }
  px::rect(14, 127, 28, 2, px::mix(px::hex(0x0E1B2A), px::hex(0x3F8FCF), d));
  label(22, HYD);

  // nuclear dome
  float nu = share(NUC);
  px::rect(46, 112, 12, 16, wall), px::rect(60, 104, 16, 24, wall);
  px::disc(68, 104, 8, wall), px::disc(66, 102, 3, px::mix(wall, 0xFFFF, 0.25f));
  px::rect(48, 116, 2, 2, lit), px::rect(53, 116, 2, 2, lit), px::rect(48, 121, 2, 2, nu > 0 ? lit : dark);
  px::rect(42, 122, 4, 6, dark);
  px::put(68, 95, (now / 800) % 2 ? px::hex(0xFF4040) : dark);
  smoke(52, 110, nu * 2.2f, 0xFFFF, d, 1, 0.2f);
  label(60, NUC);

  // gas plant: stacks light up with its share
  float ga = share(GAS);
  px::rect(82, 112, 44, 16, dark), px::rect(82, 110, 20, 4, wall);
  for (int i = 0; i < 6; i++) px::rect(85 + i * 7, 117, 3, 3, i < 1 + ga * 8 ? lit : px::half(wall));
  int stacks = ga > 0.005f ? 1 + (int) std::min(3.0f, ga * 6.5f) : 0;
  for (int i = 0; i < 4; i++) {
    int sx = 88 + i * 10;
    px::rect(sx, 90, 4, 22, wall), px::rect(sx, 90, 4, 2, px::hex(0xC0483A)), px::rect(sx, 96, 4, 1, px::hex(0xC0483A));
    if (i < stacks) smoke(sx + 2, 88, ga * 1.4f, px::mix(px::hex(0x70757C), px::hex(0xB8BCC2), d), d, 10 + i);
  }
  label(104, GAS);

  // wood and refuse burner
  float bi = share(BIO);
  px::rect(132, 116, 18, 12, px::mix(px::hex(0x1A130C), px::hex(0x8A5A34), d));
  for (int i = 0; i < 9; i++) px::hline(132 + i, 115 - i, 18 - 2 * i, px::mix(px::hex(0x120D08), px::hex(0x5E3B22), d));
  px::rect(145, 100, 3, 16, dark), px::rect(135, 121, 3, 3, bi > 0 ? px::hex(0xFF9A30) : dark);
  for (int i = 0; i < 3; i++) px::rect(151 + (i % 2), 125 - i * 2, 5, 2, px::hex(0x7A4A22));  // log pile
  smoke(146, 99, bi * 3.0f, px::mix(px::hex(0x6E665C), px::hex(0xA89E90), d), d, 20);
  label(142, BIO);

  // oil peaker (with coal folded in): tank and a stack that flares only when running
  float oi = share(OIL) + share(COL);
  px::rect(158, 116, 12, 12, wall), px::hline(158, 119, 12, dark), px::hline(158, 123, 12, dark);
  px::rect(172, 98, 3, 30, dark);
  if (oi > 0.001f) {
    int fh = 3 + (int) std::min(8.0f, oi * 80) + (int) (now / 90 % 2);
    for (int j = 0; j < fh; j++) px::rect(172 - (j < fh / 2 ? 1 : 0), 97 - j, j < fh / 2 ? 5 : 3, 1, j < fh / 2 ? px::hex(0xFFE27A) : px::hex(0xFF7A20));
    smoke(173, 96 - fh, oi * 6, px::hex(0x2A2A2A), d, 30);
  }
  px::text_center(166, 131, "OIL", (S.marginal[OIL] || S.marginal[COL]) ? px::hex(0xFFD24A) : K_DIM);
  char b[24];
  snprintf(b, sizeof b, "%d%%", (int) lroundf(oi * 100));
  px::text_center(166, 140, b, K_TXT);

  // wind turbines on the right ridge
  float wi = share(WND);
  static uint32_t last = 0;
  spin += (last ? std::min<uint32_t>(300, now - last) : 80) * 0.001f * (wi > 0.002f ? 0.6f + wi * 22 : 0);
  last = now;
  for (int k = 0; k < 3; k++) {
    int tx = 186 + k * 19, ty = 78 + (k == 1 ? -5 : 0) + k * 2;
    px::rect(tx, ty, 1, 104 - ty + k * 2, px::mix(px::hex(0x8A9099), 0xFFFF, d * 0.8f));
    for (int bl = 0; bl < 3; bl++) {
      float a = spin * (1 + k * 0.13f) + bl * 2.0944f + k;
      px::line(tx, ty, tx + (int) lroundf(cosf(a) * 9), ty + (int) lroundf(sinf(a) * 9), px::mix(px::hex(0xA0A6AE), 0xFFFF, d));
    }
    if (d < 0.5f) px::put(tx, ty - 1, (now / 1000) % 2 ? px::hex(0xFF4040) : dark);
  }
  label(193, WND);

  // solar field
  float so = share(SOL);
  for (int r = 0; r < 2; r++)
    for (int c = 0; c < 4; c++) {
      int sx = 210 + c * 7, sy = 114 + r * 7;
      bool on = so > 0.002f && (r * 4 + c) < 1 + so * 40;
      uint16_t pc = on ? px::mix(px::hex(0x3A6FD0), px::hex(0xFFF2A0), 0.25f + 0.2f * sinf(now * 0.003f + c + r)) : px::mix(px::hex(0x0C1424), px::hex(0x2A3F6A), d);
      px::rect(sx, sy, 6, 4, pc), px::hline(sx, sy + 4, 6, dark), px::put(sx + 3, sy + 5, dark);
    }
  label(224, SOL);

  // transmission corridor and city
  px::rect(0, 150, 240, 48, px::mix(px::hex(0x05080C), px::hex(0x2C3A30), d));
  uint16_t steel = px::mix(px::hex(0x4A5560), px::hex(0xC8D0D8), d * 0.6f);
  pylon(8, 151, steel), pylon(8, 172, steel), pylon(232, 151, steel);
  px::rect(60, 150, 5, 8, steel), px::rect(60, 171, 5, 8, steel), px::rect(175, 150, 5, 8, steel);  // substations
  wire(0, 62, 152, S.tie[0], steel), wire(0, 62, 173, S.tie[1], steel), wire(239, 178, 152, S.tie[2], steel);
  auto tl = [&](int x, int y, int i, bool right) {
    snprintf(b, sizeof b, "%s %d", TIE_KEY[i], (int) lroundf(S.tie[i]));
    px::text(right ? x - px::text_width(b) : x, y, b, S.tie[i] >= 0 ? K_TXT : K_DIM);
  };
  if (S.has_tie) tl(16, 161, 0, false), tl(16, 183, 1, false), tl(224, 161, 2, true);
  // skyline: windows lit in proportion to demand (8,000 MW dark-ish .. 24,000 MW blazing)
  float dem = std::min(1.0f, std::max(0.08f, (S.demand - 7000) / 17000));
  uint32_t r = 12345;
  for (int x = 68; x < 172;) {
    r = r * 1103515245u + 12345u;
    int w = 6 + (r >> 16) % 7, h = 12 + (r >> 20) % 26;
    if (x + w > 172) w = 172 - x;
    uint16_t bc = px::mix(px::hex(0x10141C), px::hex(0x5A6470), d);
    px::rect(x, 196 - h, w, h, bc);
    for (int wy = 196 - h + 2; wy < 194; wy += 4)
      for (int wx = x + 1; wx < x + w - 1; wx += 3) {
        r = r * 1103515245u + 12345u;
        float thr = ((r >> 16) & 255) / 255.0f;
        bool on = thr < dem * (d > 0.5f ? 0.7f : 1.0f);
        if (on && ((r >> 8) & 63) == (now / 4000) % 64) on = false;  // a few flick off and on
        px::put(wx, wy, on ? lit : px::half(bc)), px::put(wx, wy + 1, on ? lit : px::half(bc));
      }
    x += w + 1;
  }
}

inline void header(const char *t) {
  px::rect(0, 0, 240, 12, K_PANEL);
  px::text(4, 2, t, px::hex(0xFFD24A));
  char b[24];
  if (!rx_ms || esphome::millis() - rx_ms > 900000) px::text(236 - px::text_width("NO DATA"), 2, "NO DATA", px::hex(0xE2504A));
  else {
    snprintf(b, sizeof b, "ISO-NE %s", S.at.c_str());
    px::text(236 - px::text_width(b), 2, b, K_DIM);
  }
}

inline void draw_panel() {
  px::rect(0, 198, 240, 42, K_PANEL), px::hline(0, 198, 240, K_RULE);
  char b[48];
  if (sel >= 0) {
    std::string a, l2, l3;
    if (sel < NFUEL) {
      int f = sel;
      float mw = S.mw[f] + (f == OIL ? S.mw[COL] : 0);
      a = LONG[f];
      snprintf(b, sizeof b, "%.0f MW  %.1f%% OF SUPPLY", mw, mw / supply() * 100), l2 = b;
      l3 = S.marginal[f] ? "SETTING THE PRICE NOW" : mw <= 0 ? "NOT RUNNING" : "";
    } else if (sel >= 20 && sel < 23) {
      float t = S.tie[sel - 20];
      a = std::string("TIE LINE ") + TIE_LONG[sel - 20];
      snprintf(b, sizeof b, "%.0f MW %s", fabsf(t), t >= 0 ? "IMPORT" : "EXPORT"), l2 = b;
      snprintf(b, sizeof b, "%.1f%% OF SUPPLY", std::max(0.0f, t) / supply() * 100), l3 = b;
    } else {
      a = "NEW ENGLAND DEMAND";
      snprintf(b, sizeof b, "%.0f MW NOW  PEAK %.0f AT %d:00", S.demand, S.peak, S.peak_h), l2 = b;
      snprintf(b, sizeof b, "GENERATION %.0f  IMPORTS %.0f", S.gen, imports()), l3 = b;
    }
    px::text(6, 203, a.c_str(), px::hex(0xFFD24A)), px::text(6, 215, l2.c_str(), K_TXT), px::text(6, 227, l3.c_str(), K_DIM);
    return;
  }
  snprintf(b, sizeof b, "%.0f", S.demand);
  px::text(6, 203, b, K_TXT, 2);
  int x = 6 + px::text_width(b, 2) + 4;
  px::text(x, 210, "MW", K_DIM);
  snprintf(b, sizeof b, "$%.0f", S.hub);
  int w = px::text_width(b, 2);
  txt(234 - w, 203, b, S.hub > 150 ? px::hex(0xE2504A) : S.hub < 0 ? px::hex(0x7FD6C2) : K_TXT, 2);
  px::text(234 - w - 4 - px::text_width("HUB"), 210, "HUB", K_DIM);
  snprintf(b, sizeof b, "MAINE $%.0f", S.maine);
  txt(6, 222, b, K_TXT);
  if (S.co2 >= 0) {
    snprintf(b, sizeof b, "CO2 %.0f LB/MWH", S.co2);
    px::text(234 - px::text_width(b), 222, b, K_TXT);
  }
  snprintf(b, sizeof b, "PEAK %.0f MW AT %d:00", S.peak, S.peak_h);
  px::text(6, 231, b, K_DIM);
}

inline void draw_charts() {
  px::fill(px::hex(0x0A0E14));
  header("GRID CHARTS");
  char b[40];
  // demand curve, midnight to midnight
  int x0 = 26, y0 = 26, w = 206, h = 64;
  float lo = 1e9f, hi = 0;
  for (int i = 0; i < 48; i++)
    if (S.load[i] >= 0) lo = std::min(lo, S.load[i] * 10.0f), hi = std::max(hi, S.load[i] * 10.0f);
  for (int i = 0; i < 24; i++)
    if (S.fc[i] >= 0) lo = std::min(lo, S.fc[i] * 10.0f), hi = std::max(hi, S.fc[i] * 10.0f);
  if (hi <= lo) lo = 8000, hi = 16000;
  lo = floorf(lo / 1000) * 1000, hi = ceilf(hi / 1000) * 1000;
  auto yy = [&](float mw) { return y0 + h - 1 - (int) ((h - 1) * (mw - lo) / (hi - lo)); };
  px::text(x0, 15, "DEMAND TODAY  MW", K_DIM);
  for (int g = 0; g <= 2; g++) {
    float v = lo + (hi - lo) * g / 2;
    px::hline(x0, yy(v), w, K_RULE);
    snprintf(b, sizeof b, "%dK", (int) (v / 1000));
    px::text(x0 - 3 - px::text_width(b), yy(v) - 3, b, K_DIM);
  }
  for (int hr = 0; hr <= 24; hr += 6) {
    int x = x0 + hr * (w - 1) / 24;
    px::vline(x, y0, h, K_RULE);
    snprintf(b, sizeof b, "%d", hr);
    px::text(std::min(232 - px::text_width(b), x - px::text_width(b) / 2), y0 + h + 2, b, K_DIM);
  }
  int pxl = -1, pyl = 0;
  for (int i = 0; i < 24; i++) {  // forecast, dotted
    if (S.fc[i] < 0) continue;
    int x = x0 + (int) ((i + 0.5f) * (w - 1) / 24), y = yy(S.fc[i] * 10.0f);
    if (pxl >= 0)
      for (int k = 0; k <= x - pxl; k += 2) px::put(pxl + k, pyl + (y - pyl) * k / std::max(1, x - pxl), px::hex(0x6C7A89));
    pxl = x, pyl = y;
    if (i == S.peak_h) px::disc(x, y, 2, px::hex(0xFFD24A));
  }
  pxl = -1;
  for (int i = 0; i < 48; i++) {
    if (S.load[i] < 0) continue;
    int x = x0 + (int) ((i + 0.5f) * (w - 1) / 48), y = yy(S.load[i] * 10.0f);
    if (pxl >= 0) px::line(pxl, pyl, x, y, px::hex(0x7FD6C2)), px::line(pxl, pyl + 1, x, y + 1, px::hex(0x7FD6C2));
    pxl = x, pyl = y;
  }
  if (pxl >= 0) px::disc(pxl, pyl, 2, 0xFFFF);
  // fuel mix bars, largest first
  int order[NFUEL + 1], n = 0;
  float val[NFUEL + 1];
  for (int f = 0; f < NFUEL; f++)
    if (S.mw[f] > 0.5f) order[n] = f, val[n++] = S.mw[f];
  float imp = imports();
  if (imp > 0.5f) order[n] = NFUEL, val[n++] = imp;
  for (int i = 0; i < n; i++)
    for (int j = i + 1; j < n; j++)
      if (val[j] > val[i]) std::swap(val[i], val[j]), std::swap(order[i], order[j]);
  n = std::min(n, 8);
  float top = n ? val[0] : 1;
  for (int i = 0; i < n; i++) {
    int y = 106 + i * 12, f = order[i];
    px::text(6, y, f == NFUEL ? "IMP" : KEY[f], f < NFUEL && S.marginal[f] ? px::hex(0xFFD24A) : K_TXT);
    int bw = std::max(1, (int) (118 * val[i] / top));
    px::rect(28, y, bw, 7, px::hex(f == NFUEL ? 0xE8E8E8 : FCOL[f]));
    snprintf(b, sizeof b, "%.0f  %d%%", val[i], (int) lroundf(val[i] / supply() * 100));
    px::text(234 - px::text_width(b), y, b, K_TXT);
  }
  px::hline(0, 204, 240, K_RULE);
  snprintf(b, sizeof b, "HUB $%.2f  MAINE $%.2f", S.hub, S.maine);
  txt(6, 209, b, K_TXT);
  if (S.co2 >= 0) snprintf(b, sizeof b, "CO2 %.0f LB/MWH  %.1f T/MIN", S.co2, S.co2_tpm), px::text(6, 219, b, K_TXT);
  if (S.has_tie) snprintf(b, sizeof b, "QC %.0f  NY %.0f  NB %.0f MW", S.tie[0], S.tie[1], S.tie[2]), px::text(6, 229, b, K_DIM);
}

// ---- data, touch, entry points --------------------------------------------------------------------
inline void csv(const std::string &s, int16_t *out, int n) {
  size_t p = 0;
  for (int i = 0; i < n; i++) {
    size_t e = s.find(',', p);
    std::string v = s.substr(p, e == std::string::npos ? std::string::npos : e - p);
    out[i] = v.empty() ? -1 : (int16_t) (atoi(v.c_str()) / 10);
    if (e == std::string::npos) {
      for (int k = i + 1; k < n; k++) out[k] = -1;
      break;
    }
    p = e + 1;
  }
}

inline void update(const std::string &data) {
  State n;
  for (auto &v : n.load) v = -1;
  for (auto &v : n.fc) v = -1;
  size_t pos = 0;
  std::string f[8];
  bool ok = false;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int k = px::split(data.substr(pos, end - pos), f, 8);
    pos = end + 1;
    auto num = [&](int i) { return i < k ? (float) atof(f[i].c_str()) : 0.0f; };
    if (f[0] == "sys" && k >= 6) n.demand = num(1), n.at = f[2], n.peak = num(3), n.peak_h = (int) num(4), n.gen = num(5), ok = true;
    else if (f[0] == "price" && k >= 3) n.hub = num(1), n.maine = num(2);
    else if (f[0] == "co2" && k >= 3) n.co2 = num(1), n.co2_tpm = num(2);
    else if (f[0] == "fuel" && k >= 4) {
      for (int i = 0; i < NFUEL; i++)
        if (f[1] == KEY[i]) n.mw[i] = num(2), n.marginal[i] = f[3] == "1";
    } else if (f[0] == "tie" && k >= 3) {
      if (f[1] == "ALL") n.tie_all = num(2);
      for (int i = 0; i < 3; i++)
        if (f[1] == TIE_KEY[i]) n.tie[i] = num(2), n.has_tie = true;
    } else if (f[0] == "load" && k >= 2) csv(f[1], n.load, 48);
    else if (f[0] == "fc" && k >= 2) csv(f[1], n.fc, 24);
  }
  if (!ok) return;
  S = n;
  rx_ms = esphome::millis();
}

inline void set_time(bool valid, int h, int m, int month) { clock_ok = valid, clock_h = h, clock_m = m, clock_mon = month; }

inline int hit(int x, int y) {
  if (y < 12 || y >= 198) return -1;
  if (y >= 150) return x < 66 ? (y < 170 ? 20 : 21) : x > 174 ? 22 : 30;
  if (x < 40) return HYD;
  if (x < 79) return NUC;
  if (x < 130) return GAS;
  if (x < 155) return BIO;
  if (x < 178) return OIL;
  return (x > 208 && y > 108) ? SOL : WND;
}

inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE) return;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) page ^= 1, sel = -1;
  else if (e == px::TAP && page == 0) {
    int h = hit(px::event_x, px::event_y);
    sel = (h == sel) ? -1 : h;
    sel_ms = esphome::millis();
  } else if (e == px::TAP) page = 0;
}

inline void init() {
  for (auto &v : S.load) v = -1;
  for (auto &v : S.fc) v = -1;
}

inline void frame() {
  handle_touch();
  if (sel >= 0 && esphome::millis() - sel_ms > 45000) sel = -1;
  if (page == 0) {
    draw_scene();
    header("GRID");
    draw_panel();
  } else draw_charts();
  px::present();
}

}  // namespace grid
