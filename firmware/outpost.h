// Outpost: the desk screen as an instrument console at a remote station. Five locations, each a full panel with
// its own window, instruments, palette and log; something is quietly running and you are just on shift.
//   1 Freighter bridge   forward window, nav plot, reactor, hull, cargo; a voyage of about a week per leg
//   2 Orbital station    porthole onto a gas giant, docking scope, power, radiation, crew watches
//   3 Mars outpost       dunes and a far rim through the sol, dust storms, rover traverse, greenhouse
//   4 Undersea habitat   viewport with marine snow, sonar, scrubbers, a sub out on dives
//   5 Arctic station     frosted window, blowing snow, aurora, ice core log, snowcat traverse
// Touch: swipe sideways = next location; swipe up/down = another layout of the same location (console / window /
// operations). Tap does nothing. No buttons, no sound.
// Calm by design: slow drift drawn at sub-pixel positions, sweeps every several seconds, gauges that ease,
// readouts that change every couple of seconds, logs that move one line when something is entered.
//
// Everything long-running is a function of the real clock (unix time), so a voyage keeps going through restarts
// and downtime and is simply where it should be when the screen comes back. Flash keeps the location, the layouts
// and the last clock (used until Wi-Fi time arrives), written at most every 5 minutes.
//
// Stands alone. With companion/sensecap/outpost.py connected, real numbers quietly drive some readouts; a small
// square pip beside a label is lit when that readout is real. Lines of the set_outpost action (tab-separated):
//   now unix tz_offset_s | pc cpu% gpu% mem% disk% up_kbps down_kbps temp_c
//   wx temp_c wind_kmh gust_kmh dir_deg hpa humidity% cloud% snow_cm code | sun rise_epoch set_epoch
//   kp value | pass kind start_epoch end_epoch max_el from to
// Drawn at 240x240, shown at 2x through pixels.h (no LVGL). Big tables live in PSRAM and are made the first time
// a location is shown, never at boot.
#pragma once

#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "esphome/core/log.h"
#if __has_include("esphome/core/preferences.h")
#include "esphome/core/preferences.h"
#define OUTPOST_PREFS 1
#endif

#pragma GCC push_options
#pragma GCC optimize("O2")

namespace outpost {

static_assert(px::W == 240 && px::H == 240, "outpost.h must be included before pixels.h");

static const int W = 240, H = 240, NLOC = 5, NLAY = 3;
static const float PI = 3.14159265f, TAU = 6.2831853f;
static const double E0 = 1700000000.0;  // every long arc counts from here

// ---- small maths -----------------------------------------------------------------------------------
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline int clampi(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float smooth(float a, float b, float v) {
  float t = clampf((v - a) / (b - a), 0, 1);
  return t * t * (3 - 2 * t);
}
inline float fract(double v) { return (float) (v - floor(v)); }
inline uint32_t h2(uint32_t a, uint32_t b) {
  uint32_t h = a * 374761393u + b * 668265263u + 0x9E3779B9u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
inline float hf(uint32_t a, uint32_t b) { return (h2(a, b) & 0xFFFFFF) / 16777216.0f; }
// Smooth value noise in -1..1; x in any unit, one new value per whole step.
inline float vnoise(double x, uint32_t seed) {
  double fl = floor(x);
  uint32_t i = (uint32_t) (int64_t) fl;
  float f = (float) (x - fl);
  f = f * f * (3 - 2 * f);
  return lerp(hf(i, seed), hf(i + 1, seed), f) * 2 - 1;
}
inline float wander(double t, float period_s, uint32_t seed) { return vnoise(t / period_s, seed); }
// A trapezoid: 0 before a, rises to 1 at b, stays, falls from c to 0 at d.
inline float trap(float v, float a, float b, float c, float d) { return std::min(smooth(a, b, v), 1 - smooth(c, d, v)); }

// ---- colour ----------------------------------------------------------------------------------------
inline uint16_t rgbi(int r, int g, int b) { return px::rgb(clampi(r, 0, 255), clampi(g, 0, 255), clampi(b, 0, 255)); }
inline uint32_t spread(uint16_t c) { return ((uint32_t) c | ((uint32_t) c << 16)) & 0x07E0F81Fu; }
inline uint16_t unspread(uint32_t v) {
  v &= 0x07E0F81Fu;
  return (uint16_t) (v | (v >> 16));
}
inline uint16_t blend(uint16_t a, uint16_t b, int k) {  // k 0..32 of b
  uint32_t x = spread(a), y = spread(b);
  return unspread(x + (((y - x) * (uint32_t) k) >> 5));
}
inline uint16_t dimc(uint16_t c, int k) { return unspread((spread(c) * (uint32_t) k) >> 5); }  // k 0..32
inline uint16_t mixf(uint16_t a, uint16_t b, float t) { return blend(a, b, clampi((int) (t * 32 + 0.5f), 0, 32)); }
struct RGB {
  float r, g, b;
};
inline RGB mix3(RGB a, RGB b, float t) { return {lerp(a.r, b.r, t), lerp(a.g, b.g, t), lerp(a.b, b.b, t)}; }
inline uint16_t c16(RGB c) { return rgbi((int) c.r, (int) c.g, (int) c.b); }

struct Pal {
  uint16_t bg, panel, line, dim, text, acc, acc2, warn;
};
inline Pal P;

// ---- clock -----------------------------------------------------------------------------------------
inline double base_unix = 1764288000.0;  // only until a clock or a saved one arrives
inline uint32_t base_ms = 0;
inline bool clock_ok = false;
inline int tz_off = -18000;
inline double now_unix() { return base_unix + (uint32_t) (esphome::millis() - base_ms) / 1000.0; }
inline void set_clock(double unix) { base_unix = unix, base_ms = esphome::millis(); }
inline void set_time(bool valid, double unix, int h, int m, int s) {
  clock_ok = valid && unix > 1.6e9;
  if (!clock_ok) return;
  set_clock(unix);
  long d = (h * 3600L + m * 60L + s) - (long) fmod(unix, 86400.0);
  while (d > 43200) d -= 86400;
  while (d < -43200) d += 86400;
  tz_off = (int) lround(d / 900.0) * 900;
}

// What the frame knows about the moment; filled once a frame.
struct Now {
  double t = 0;       // unix
  float lh = 12;      // local hour 0..24
  int hh = 12, mm = 0, doy = 1;
  float rise = 6.5f, set = 17.5f, day = 1;  // sunrise and sunset (local hours), daylight 0..1
  float sun = 0.5f;                         // -1 midnight .. 0 horizon .. 1 noon (rough elevation)
  bool tick = false;                        // true on the frames where readouts may change (every 2 s)
};
inline Now N;

// ---- data from the PC ------------------------------------------------------------------------------
struct Link {
  uint32_t pc_ms = 0;
  float cpu = 0, gpu = 0, mem = 0, disk = 0, up = 0, down = 0, temp = -1;
  bool has_wx = false, has_kp = false, has_sun = false, has_pass = false;
  float wt = 0, wwind = 0, wgust = 0, wdir = 0, wpres = 1013, whum = 50, wcloud = 0, wsnow = 0;
  int wcode = 0;
  float kp = 0, pel = 0;
  double rise_e = 0, set_e = 0, p0 = 0, p1 = 0;
  char pkind = 0, pd1[4] = "", pd2[4] = "";
};
inline Link L;
inline bool live() { return L.pc_ms != 0 && (uint32_t) (esphome::millis() - L.pc_ms) < 20000; }
inline bool wx_live() { return live() && L.has_wx; }
inline bool kp_live() { return live() && L.has_kp; }
// The real overhead pass, as seconds until it starts (negative while it is up); false when none is known.
inline bool pass_live(float &until, float &frac) {
  if (!live() || !L.has_pass || N.t > L.p1 || L.p0 - N.t > 86400) return false;
  until = (float) (L.p0 - N.t);
  frac = clampf((float) ((N.t - L.p0) / std::max(1.0, L.p1 - L.p0)), 0, 1);
  return true;
}
inline float fnum(const std::string &s) { return s.empty() ? 0 : strtof(s.c_str(), nullptr); }
inline void update(const std::string &data) {
  size_t pos = 0;
  static std::string f[11];
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 11);
    const std::string &k = f[0];
    if (k == "now" && n >= 2) {
      double u = strtod(f[1].c_str(), nullptr);
      if (!clock_ok && u > 1.6e9) {
        set_clock(u);
        if (n >= 3) tz_off = atoi(f[2].c_str());
      }
    } else if (k == "pc" && n >= 7) {
      L.cpu = fnum(f[1]), L.gpu = fnum(f[2]), L.mem = fnum(f[3]), L.disk = fnum(f[4]);
      L.up = fnum(f[5]), L.down = fnum(f[6]), L.temp = n >= 8 ? fnum(f[7]) : -1;
      L.pc_ms = esphome::millis() | 1;
    } else if (k == "wx" && n >= 9) {
      L.wt = fnum(f[1]), L.wwind = fnum(f[2]), L.wgust = fnum(f[3]), L.wdir = fnum(f[4]), L.wpres = fnum(f[5]);
      L.whum = fnum(f[6]), L.wcloud = fnum(f[7]), L.wsnow = fnum(f[8]), L.wcode = n >= 10 ? atoi(f[9].c_str()) : 0;
      L.has_wx = true;
    } else if (k == "sun" && n >= 3) {
      L.rise_e = strtod(f[1].c_str(), nullptr), L.set_e = strtod(f[2].c_str(), nullptr);
      L.has_sun = L.rise_e > 1.6e9 && L.set_e > L.rise_e;
    } else if (k == "kp" && n >= 2) {
      L.kp = fnum(f[1]), L.has_kp = !f[1].empty();
    } else if (k == "pass") {
      L.has_pass = n >= 5 && !f[2].empty();
      if (L.has_pass) {
        L.pkind = f[1].empty() ? 'N' : f[1][0];
        L.p0 = strtod(f[2].c_str(), nullptr), L.p1 = strtod(f[3].c_str(), nullptr), L.pel = fnum(f[4]);
        snprintf(L.pd1, sizeof L.pd1, "%s", n >= 6 ? f[5].c_str() : "");
        snprintf(L.pd2, sizeof L.pd2, "%s", n >= 7 ? f[6].c_str() : "");
      }
    }
  }
}
// History of the PC numbers for strip charts, one sample every 4 s while the link is up.
static const int HN = 64;
inline float hist[4][HN];  // cpu, gpu, net, mem as 0..1
inline int hist_w = 0;
inline uint32_t hist_ms = 0;
inline bool hist_ok = false;
inline float net_frac() { return clampf(log10f(1 + L.up + L.down) / 5.0f, 0, 1); }  // 0 at idle, 1 near 100 Mbit
inline void hist_step() {
  if (!live()) {
    hist_ok = false;
    return;
  }
  uint32_t now = esphome::millis();
  float v[4] = {L.cpu / 100, L.gpu / 100, net_frac(), L.mem / 100};
  if (!hist_ok) {
    for (int k = 0; k < 4; k++)
      for (int i = 0; i < HN; i++) hist[k][i] = v[k];
    hist_ok = true, hist_ms = now;
  }
  if (now - hist_ms < 4000) return;
  hist_ms = now;
  for (int k = 0; k < 4; k++) hist[k][hist_w] = clampf(v[k], 0, 1);
  hist_w = (hist_w + 1) % HN;
}
inline float hist_at(int k, int back) { return hist[k][((hist_w - 1 - back) % HN + HN) % HN]; }

// ---- clipped drawing ---------------------------------------------------------------------------------
struct R {
  int x, y, w, h;
};
inline int kx0 = 0, ky0 = 0, kx1 = W, ky1 = H;
inline void clip(R r) { kx0 = std::max(0, r.x), ky0 = std::max(0, r.y), kx1 = std::min(W, r.x + r.w), ky1 = std::min(H, r.y + r.h); }
inline void unclip() { kx0 = ky0 = 0, kx1 = W, ky1 = H; }
inline bool inclip(int x, int y) { return x >= kx0 && y >= ky0 && x < kx1 && y < ky1; }
inline void cput(int x, int y, uint16_t c) {
  if (inclip(x, y)) px::buf[y * W + x] = c;
}
inline void cmix(int x, int y, uint16_t c, int k) {
  if (inclip(x, y)) px::buf[y * W + x] = blend(px::buf[y * W + x], c, k);
}
inline void cadd(int x, int y, int r, int g, int b) {
  if (!inclip(x, y)) return;
  uint16_t &p = px::buf[y * W + x];
  int r0 = (p >> 11) << 3, g0 = ((p >> 5) & 63) << 2, b0 = (p & 31) << 3;
  p = px::rgb(std::min(255, r0 + r), std::min(255, g0 + g), std::min(255, b0 + b));
}
inline void crect(int x, int y, int w, int h, uint16_t c) {
  int x0 = std::max(kx0, x), y0 = std::max(ky0, y), x1 = std::min(kx1, x + w), y1 = std::min(ky1, y + h);
  for (int j = y0; j < y1; j++)
    for (int i = x0; i < x1; i++) px::buf[j * W + i] = c;
}
inline void crect_mix(int x, int y, int w, int h, uint16_t c, int k) {
  int x0 = std::max(kx0, x), y0 = std::max(ky0, y), x1 = std::min(kx1, x + w), y1 = std::min(ky1, y + h);
  for (int j = y0; j < y1; j++)
    for (int i = x0; i < x1; i++) px::buf[j * W + i] = blend(px::buf[j * W + i], c, k);
}
// One row of a smooth gradient: a 2x2 ordered dither hides the steps of 16-bit colour in dark skies and water.
inline void grad_row(int x, int y, int w, RGB c) {
  int a = (y & 1) ? 3 : -3, b = (y & 1) ? -1 : 1;
  uint16_t c0 = rgbi((int) c.r + a, (int) (c.g + a * 0.5f), (int) c.b + a), c1 = rgbi((int) c.r + b, (int) (c.g + b * 0.5f), (int) c.b + b);
  int x0 = std::max(kx0, x), x1 = std::min(kx1, x + w);
  if (y < ky0 || y >= ky1) return;
  uint16_t *row = px::buf + y * W;
  for (int i = x0; i < x1; i++) row[i] = (i & 1) ? c1 : c0;
}
inline void cline(int x0, int y0, int x1, int y1, uint16_t c) {
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
  for (int n = 0; n < 700; n++) {
    cput(x0, y0, c);
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) err += dy, x0 += sx;
    if (e2 <= dx) err += dx, y0 += sy;
  }
}
inline void cline_mix(int x0, int y0, int x1, int y1, uint16_t c, int k) {
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
  for (int n = 0; n < 700; n++) {
    cmix(x0, y0, c, k);
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) err += dy, x0 += sx;
    if (e2 <= dx) err += dx, y0 += sy;
  }
}
inline void cdisc(int cx, int cy, int r, uint16_t c) {
  for (int j = -r; j <= r; j++) {
    int y = cy + j;
    if (y < ky0 || y >= ky1) continue;
    int hw = (int) sqrtf((float) (r * r + r / 2 - j * j));
    crect(cx - hw, y, 2 * hw + 1, 1, c);
  }
}
inline void cring(int cx, int cy, int r, uint16_t c) {
  int n = std::max(12, r * 7);
  for (int i = 0; i < n; i++) {
    float a = i * TAU / n;
    cput(cx + (int) lroundf(cosf(a) * r), cy + (int) lroundf(sinf(a) * r), c);
  }
}
// A point of light at a fractional position, shared between the four pixels it touches: slow drift without steps.
inline void splat(float x, float y, int r, int g, int b) {
  int ix = (int) floorf(x), iy = (int) floorf(y);
  int fx = (int) ((x - ix) * 16), fy = (int) ((y - iy) * 16);
  int w00 = (16 - fx) * (16 - fy), w10 = fx * (16 - fy), w01 = (16 - fx) * fy, w11 = fx * fy;
  cadd(ix, iy, r * w00 >> 8, g * w00 >> 8, b * w00 >> 8);
  cadd(ix + 1, iy, r * w10 >> 8, g * w10 >> 8, b * w10 >> 8);
  cadd(ix, iy + 1, r * w01 >> 8, g * w01 >> 8, b * w01 >> 8);
  cadd(ix + 1, iy + 1, r * w11 >> 8, g * w11 >> 8, b * w11 >> 8);
}
// Soft round glow, brightest in the middle.
inline void glow(float cx, float cy, float rad, int r, int g, int b) {
  int x0 = std::max(kx0, (int) (cx - rad)), x1 = std::min(kx1 - 1, (int) (cx + rad) + 1);
  int y0 = std::max(ky0, (int) (cy - rad)), y1 = std::min(ky1 - 1, (int) (cy + rad) + 1);
  float inv = 1.0f / (rad * rad);
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float d = ((x - cx) * (x - cx) + (y - cy) * (y - cy)) * inv;
      if (d >= 1) continue;
      int k = (int) ((1 - d) * (1 - d) * 256);
      cadd(x, y, r * k >> 8, g * k >> 8, b * k >> 8);
    }
}
// Paint the panel colour over everything in rect r that lies outside a circle: makes a round window.
inline void mask_circle(R r, float cx, float cy, float rad, uint16_t c) {
  for (int y = r.y; y < r.y + r.h; y++) {
    float dy = y + 0.5f - cy, q = rad * rad - dy * dy;
    int hw = q > 0 ? (int) sqrtf(q) : -1;
    int a = hw < 0 ? r.x + r.w : (int) (cx - hw), b = hw < 0 ? r.x + r.w : (int) (cx + hw);
    px::rect(r.x, y, std::max(0, a - r.x), 1, c);
    px::rect(b, y, std::max(0, r.x + r.w - b), 1, c);
  }
}
// Rounded corners for a rectangular window.
inline void mask_round(R r, int rad, uint16_t c) {
  for (int j = 0; j < rad; j++) {
    int cut = rad - (int) sqrtf((float) (rad * rad - (rad - j) * (rad - j)));
    px::rect(r.x, r.y + j, cut, 1, c), px::rect(r.x + r.w - cut, r.y + j, cut, 1, c);
    px::rect(r.x, r.y + r.h - 1 - j, cut, 1, c), px::rect(r.x + r.w - cut, r.y + r.h - 1 - j, cut, 1, c);
  }
}

// ---- text ------------------------------------------------------------------------------------------
inline const char *F(const char *fmt, ...) {  // short-lived formatted strings
  static char bufs[6][48];
  static int k = 0;
  char *b = bufs[k = (k + 1) % 6];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, 48, fmt, ap);
  va_end(ap);
  return b;
}
inline void txt(int x, int y, const char *s, uint16_t c) { px::text(x, y, s, c); }
inline void txt_r(int xr, int y, const char *s, uint16_t c) { px::text(xr - px::text_width(s), y, s, c); }
inline void txt_c(int cx, int y, const char *s, uint16_t c) { px::text(cx - px::text_width(s) / 2, y, s, c); }
// One line that never runs past x_max: cut to what fits.
inline void fit(int x, int y, const char *s, uint16_t c, int x_max) {
  int n = std::max(0, (x_max - x + 1) / 6);
  char b[48];
  snprintf(b, std::min((int) sizeof b, n + 1), "%s", s);
  px::text(x, y, b, c);
}
// 3x5 micro type for units, ticks and small captions.
inline uint16_t tiny_glyph(char c) {
  static const uint16_t A[26] = {025755, 065656, 034443, 065556, 074647, 074644, 034553, 055755, 072227,
                                 011152, 055655, 044447, 057755, 065555, 025552, 065644, 025573, 065655,
                                 034216, 072222, 055557, 055552, 055775, 055255, 055222, 071247};
  static const uint16_t D[10] = {075557, 026227, 061247, 061216, 055711, 074616, 034757, 071222, 075757, 075716};
  if (c >= 'a' && c <= 'z') c -= 32;
  if (c >= 'A' && c <= 'Z') return A[c - 'A'];
  if (c >= '0' && c <= '9') return D[c - '0'];
  switch (c) {
    case '.': return 000002; case '-': return 000700; case ':': return 002020; case '/': return 011244;
    case '%': return 051245; case '+': return 002720; case '>': return 042124; case '<': return 012421;
    case '*': return 025200; case '\'': return 022000;
    default: return 0;
  }
}
inline int tiny_w(const char *s) { return (int) strlen(s) * 4 - 1; }
inline void tiny(int x, int y, const char *s, uint16_t c) {
  for (int i = 0; s[i]; i++) {
    uint16_t g = tiny_glyph(s[i]);
    for (int r = 0; r < 5; r++)
      for (int k = 0; k < 3; k++)
        if (g & (1 << (14 - r * 3 - k))) px::put(x + i * 4 + k, y + r, c);
  }
}
inline void tiny_r(int xr, int y, const char *s, uint16_t c) { tiny(xr - tiny_w(s), y, s, c); }
inline void tiny_c(int cx, int y, const char *s, uint16_t c) { tiny(cx - tiny_w(s) / 2, y, s, c); }
// Seven-segment numerals of any size: digits, '-', '.', ':' and space. Returns the x after the text.
inline int seg(int x, int y, const char *s, int w, int h, int th, uint16_t on, uint16_t off = 0) {
  static const uint8_t M[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
  int hh = (h - th) / 2;
  for (; *s; s++) {
    if (*s == '.' || *s == ':') {
      if (*s == ':') px::rect(x, y + h / 3 - th / 2, th, th, on);
      px::rect(x, y + (*s == ':' ? 2 * h / 3 : h - th), th, th, on);
      x += th + 2;
      continue;
    }
    int m = (*s >= '0' && *s <= '9') ? M[*s - '0'] : (*s == '-' ? 0x40 : 0);
    if (*s != ' ' || off) {
      for (int k = 0; k < 7; k++) {
        bool lit = m & (1 << k);
        if (!lit && !off) continue;
        uint16_t c = lit ? on : off;
        switch (k) {
          case 0: px::rect(x + 1, y, w - 2, th, c); break;
          case 1: px::rect(x + w - th, y + 1, th, hh - 1, c); break;
          case 2: px::rect(x + w - th, y + hh + 1, th, h - hh - 2, c); break;
          case 3: px::rect(x + 1, y + h - th, w - 2, th, c); break;
          case 4: px::rect(x, y + hh + 1, th, h - hh - 2, c); break;
          case 5: px::rect(x, y + 1, th, hh - 1, c); break;
          case 6: px::rect(x + 1, y + hh, w - 2, th, c); break;
        }
      }
    }
    x += w + 2;
  }
  return x;
}
inline int seg_w(const char *s, int w, int th) {
  int x = 0;
  for (; *s; s++) x += (*s == '.' || *s == ':') ? th + 2 : w + 2;
  return x - 2;
}

// ---- instruments -----------------------------------------------------------------------------------
// Gauges ease towards their value; readouts are sampled from them every 2 s so digits change at a human pace.
static const int NG = 28;
inline float gz[NLOC][NG], gr[NLOC][NG];
inline bool gset[NLOC][NG];
inline int loc = 0;
inline float gauge(int i, float target, float rate = 0.05f) {
  float &v = gz[loc][i];
  if (!gset[loc][i]) v = gr[loc][i] = target, gset[loc][i] = true;
  v += (target - v) * rate;
  if (N.tick) gr[loc][i] = v;
  return v;
}
inline float shown(int i) { return gr[loc][i]; }
inline void snap_gauges(int l) {
  for (int i = 0; i < NG; i++) gset[l][i] = false;
}
// Small square status light. A real-fed readout carries one beside its label, lit while the PC link is up.
inline void pip(int x, int y, bool on, uint16_t c) {
  if (on) px::rect(x, y, 3, 3, c);
  else px::rect(x, y, 3, 3, P.line), px::put(x + 1, y + 1, P.bg);
}
inline void lamp(int x, int y, bool on, uint16_t c) {
  px::rect(x, y, 5, 5, on ? c : P.line);
  if (!on) px::rect(x + 1, y + 1, 3, 3, P.bg);
}
inline void bar_h(int x, int y, int w, int h, float f, uint16_t c, int cells = 0) {
  px::rect(x, y, w, h, P.line);
  px::rect(x + 1, y + 1, w - 2, h - 2, P.bg);
  int fw = (int) lroundf(clampf(f, 0, 1) * (w - 2));
  px::rect(x + 1, y + 1, fw, h - 2, c);
  for (int k = 1; k < cells; k++) px::vline(x + k * w / cells, y + 1, h - 2, P.bg);
}
inline void bar_v(int x, int y, int w, int h, float f, uint16_t c, int cells = 0) {
  px::rect(x, y, w, h, P.line);
  px::rect(x + 1, y + 1, w - 2, h - 2, P.bg);
  int fh = (int) lroundf(clampf(f, 0, 1) * (h - 2));
  px::rect(x + 1, y + h - 1 - fh, w - 2, fh, c);
  for (int k = 1; k < cells; k++) px::hline(x + 1, y + k * h / cells, w - 2, P.bg);
}
// Ladder of separate cells, lit from the bottom.
inline void ladder(int x, int y, int w, int n, int ch, float f, uint16_t c) {
  int lit = (int) lroundf(clampf(f, 0, 1) * n);
  for (int k = 0; k < n; k++) px::rect(x, y + (n - 1 - k) * (ch + 1), w, ch, k < lit ? c : P.line);
}
// Arc gauge: a0..a1 in degrees clockwise from straight up.
inline void arc(int cx, int cy, int r, int th, float a0, float a1, float f, uint16_t c, uint16_t off) {
  int n = (int) (fabsf(a1 - a0) * r / 40) + 8;
  float fa = a0 + (a1 - a0) * clampf(f, 0, 1);
  for (int i = 0; i <= n; i++) {
    float a = a0 + (a1 - a0) * i / n, s = sinf(a * PI / 180), co = -cosf(a * PI / 180);
    uint16_t col = a <= fa ? c : off;
    for (int k = 0; k < th; k++) px::put(cx + (int) lroundf(s * (r - k)), cy + (int) lroundf(co * (r - k)), col);
  }
}
inline void arc_ticks(int cx, int cy, int r, float a0, float a1, int n, int len, uint16_t c) {
  for (int i = 0; i <= n; i++) {
    float a = (a0 + (a1 - a0) * i / n) * PI / 180, s = sinf(a), co = -cosf(a);
    px::line(cx + (int) lroundf(s * r), cy + (int) lroundf(co * r), cx + (int) lroundf(s * (r + len)),
             cy + (int) lroundf(co * (r + len)), c);
  }
}
inline void needle(int cx, int cy, int r0, int r1, float a_deg, uint16_t c) {
  float a = a_deg * PI / 180, s = sinf(a), co = -cosf(a);
  px::line(cx + (int) lroundf(s * r0), cy + (int) lroundf(co * r0), cx + (int) lroundf(s * r1), cy + (int) lroundf(co * r1), c);
}
// Strip chart from w values in 0..1 (newest last).
inline void plot(int x, int y, int w, int h, const float *v, uint16_t c, bool under = false) {
  int py = 0;
  for (int i = 0; i < w; i++) {
    int yy = y + h - 1 - (int) lroundf(clampf(v[i], 0, 1) * (h - 1));
    if (under)
      for (int j = yy + 1; j < y + h; j++) px::put(x + i, j, blend(px::get(x + i, j), c, 7));
    if (i) px::line(x + i - 1, py, x + i, yy, c);
    else px::put(x, yy, c);
    py = yy;
  }
}
inline void grid(int x, int y, int w, int h, int nx, int ny, uint16_t c) {
  for (int i = 1; i < nx; i++)
    for (int j = y; j < y + h; j += 2) px::put(x + i * w / nx, j, c);
  for (int j = 1; j < ny; j++)
    for (int i = x; i < x + w; i += 2) px::put(i, y + j * h / ny, c);
}
// Round scope with a sweep that takes `period` seconds a turn; contacts brighten as the sweep passes them.
struct Blip {
  float ang, rng;  // radians clockwise from up, 0..1 of the radius
  uint16_t col;
  uint8_t size;
};
inline float sweep_angle(float period) { return fract(N.t / period) * TAU; }
inline void scope(int cx, int cy, int r, float period, const Blip *b, int n, uint16_t col, bool half = false) {
  uint16_t face = blend(P.bg, 0x0000, 10);
  if (half) {
    for (int j = -r; j <= 0; j++) {
      int hw = (int) sqrtf((float) (r * r - j * j));
      px::rect(cx - hw, cy + j, 2 * hw + 1, 1, face);
    }
  } else px::disc(cx, cy, r, face);
  uint16_t ring = blend(face, col, 7);
  R old = {kx0, ky0, kx1 - kx0, ky1 - ky0};
  if (half) clip({cx - r, cy - r, 2 * r + 1, r + 1});
  for (int k = 1; k <= 3; k++) cring(cx, cy, r * k / 3, k == 3 ? blend(face, col, 14) : ring);
  cline(cx - r, cy, cx + r, cy, ring);
  cline(cx, cy - r, cx, cy + (half ? 0 : r), ring);
  float sw = sweep_angle(period);
  if (half) sw = -PI / 2 + fract(N.t / period) * PI;  // left to right across the top
  for (int k = 14; k >= 0; k--) {
    float a = sw - k * 0.035f;
    if (half && a < -PI / 2) continue;
    cline_mix(cx, cy, cx + (int) lroundf(sinf(a) * (r - 1)), cy - (int) lroundf(cosf(a) * (r - 1)), col,
              k == 0 ? 22 : (15 - k) * 12 / 15);
  }
  for (int i = 0; i < n; i++) {
    float d = half ? (sw - b[i].ang) / PI : (sw - b[i].ang) / TAU;
    d -= floorf(d);
    int k = (int) (8 + 24 * (1 - d) * (1 - d));
    int x = cx + (int) lroundf(sinf(b[i].ang) * b[i].rng * (r - 2)), y = cy - (int) lroundf(cosf(b[i].ang) * b[i].rng * (r - 2));
    for (int j = 0; j < b[i].size; j++)
      for (int q = 0; q < b[i].size; q++) cmix(x + q, y + j, b[i].col, k);
  }
  clip(old);
}

// ---- log -------------------------------------------------------------------------------------------
// Each location lists what has happened lately (a function of the clock, so it reads the same after a restart);
// the newest dozen are kept, oldest first.
struct LogE {
  double t;
  char s[36];
};
static const int LOGN = 12;
inline LogE lg[LOGN + 1];
inline int lg_n = 0;
inline double lg_now = 0;
inline bool log_want(double t) { return t <= lg_now && (lg_n < LOGN || t > lg[0].t); }
inline void ev(double t, const char *fmt, ...) {
  if (!log_want(t)) return;
  LogE e;
  e.t = t;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(e.s, sizeof e.s, fmt, ap);
  va_end(ap);
  int i = lg_n;
  while (i > 0 && lg[i - 1].t > t) lg[i] = lg[i - 1], i--;
  lg[i] = e;
  if (lg_n < LOGN) lg_n++;
  else
    for (int k = 0; k < LOGN; k++) lg[k] = lg[k + 1];
}
// Entries made from the PC link (comms chatter follows the real network rate). Kept in RAM only.
struct Chat {
  double t;
  uint8_t loc, kind;
  float v;
};
inline Chat chat[8];
inline int chat_w = 0;
inline float chat_acc = 0;
inline double chat_last = 0;
inline void chat_step() {
  if (!live()) return;
  chat_acc += (0.0012f + 0.02f * net_frac() * net_frac()) * 0.08f;  // per frame: about 14 min at idle, 45 s flat out
  if (chat_acc < 1 || N.t - chat_last < 45) return;
  chat_acc = 0, chat_last = N.t;
  chat[chat_w] = {N.t, (uint8_t) loc, (uint8_t) (L.down >= L.up ? 0 : 1), std::max(L.down, L.up)};
  chat_w = (chat_w + 1) % 8;
}
inline void log_chat(int l, const char *rx, const char *tx) {
  for (auto &c : chat) {
    if (c.t <= 0 || c.loc != l) continue;
    if (c.v >= 1000) ev(c.t, "%s %.1f MBIT", c.kind ? tx : rx, c.v / 1000);
    else ev(c.t, "%s %.0f KBIT", c.kind ? tx : rx, c.v);
  }
}
inline const char *hhmm(double t) {
  int s = (int) fmod(t + tz_off, 86400.0);
  return F("%02d:%02d", s / 3600, s / 60 % 60);
}
// Lines from the bottom up, newest last; the newest is the bright one.
inline void draw_log(int x, int y, int lines, int x_max, uint16_t c_new, uint16_t c_old, uint16_t c_time) {
  int first = std::max(0, lg_n - lines);
  for (int i = first; i < lg_n; i++) {
    int yy = y + (i - first + (lines - (lg_n - first))) * 9;
    bool newest = i == lg_n - 1;
    txt(x, yy, hhmm(lg[i].t), newest ? c_new : c_time);
    fit(x + 34, yy, lg[i].s, newest ? c_new : c_old, x_max);
  }
}

// ---- time helpers for the long arcs ------------------------------------------------------------------
inline const char *dur(float s) {  // "3D 04H", "5H 12M", "12M"
  if (s < 0) s = 0;
  int m = (int) (s / 60);
  if (m >= 1440) return F("%dD %02dH", m / 1440, m / 60 % 24);
  if (m >= 60) return F("%dH %02dM", m / 60, m % 60);
  return F("%dM", m);
}
inline const char *countdown(float s) {  // "T-04:12"
  if (s < 0) s = 0;
  int n = (int) s;
  if (n >= 3600) return F("T-%dH%02d", n / 3600, n / 60 % 60);
  return F("T-%02d:%02d", n / 60, n % 60);
}

}  // namespace outpost

#include "outpost_bridge.h"
#include "outpost_orbit.h"
#include "outpost_mars.h"
#include "outpost_sea.h"
#include "outpost_arctic.h"

namespace outpost {

// ---- locations ---------------------------------------------------------------------------------------
struct Loc {
  const char *name;
  bool (*prep)();            // lazy tables; false = not ready yet (more to make, or no memory): call again
  void (*draw)(int layout);
  void (*gather)();          // log entries up to lg_now
};
inline const Loc LOCS[NLOC] = {
    {"FREIGHTER", bridge::prep, bridge::draw, bridge::gather}, {"ORBITAL", orbit::prep, orbit::draw, orbit::gather},
    {"MARS", mars::prep, mars::draw, mars::gather},            {"UNDERSEA", sea::prep, sea::draw, sea::gather},
    {"ARCTIC", arctic::prep, arctic::draw, arctic::gather},
};
inline uint8_t layout[NLOC] = {0, 0, 0, 0, 0};
inline bool ready = false, want_start = false, prepped[NLOC];

// ---- flash -------------------------------------------------------------------------------------------
struct Save {
  uint32_t magic;
  uint16_t version;
  uint8_t loc, layout[NLOC];
  uint32_t last_unix;
};
static const uint32_t MAGIC = 0x4F555450u;  // "OUTP"
static const uint16_t VERSION = 1;
inline bool dirty = false;
inline uint32_t saved_ms = 0, clock_ms = 0;
#ifdef OUTPOST_PREFS
inline esphome::ESPPreferenceObject &pref() {
  static esphome::ESPPreferenceObject p = esphome::global_preferences->make_preference<Save>(0x0D7B0571u);
  return p;
}
inline void save_now() {
  Save s{};
  s.magic = MAGIC, s.version = VERSION, s.loc = (uint8_t) loc;
  for (int i = 0; i < NLOC; i++) s.layout[i] = layout[i];
  s.last_unix = (uint32_t) now_unix();
  pref().save(&s);
  saved_ms = esphome::millis(), dirty = false;
}
inline void load_saved() {
  Save s{};
  if (!pref().load(&s) || s.magic != MAGIC || s.version != VERSION) return;
  loc = s.loc % NLOC;
  for (int i = 0; i < NLOC; i++) layout[i] = s.layout[i] % NLAY;
  if (!clock_ok && s.last_unix > 1600000000u) set_clock(s.last_unix);  // carry on from there until the clock arrives
}
#else
inline void save_now() { saved_ms = esphome::millis(), dirty = false; }
inline void load_saved() {}
#endif
// At most one write every 5 minutes; a change of location waits its turn.
inline void save_step() {
  uint32_t now = esphome::millis();
  if (now - clock_ms >= 1800000) clock_ms = now, dirty = true;  // keep the stored clock within half an hour
  if (dirty && now - saved_ms >= 300000) save_now();
}

// ---- the moment --------------------------------------------------------------------------------------
inline int day_of_year(double local_unix) {
  long days = (long) floor(local_unix / 86400.0);
  int y = 1970;
  for (;;) {
    int len = (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)) ? 366 : 365;
    if (days < len) break;
    days -= len, y++;
  }
  return (int) days + 1;
}
inline void fill_now() {
  static int last_tick = -1;
  if ((uint32_t) (esphome::millis() - base_ms) > 3000000u) set_clock(now_unix());  // keep the base fresh without a clock
  N.t = now_unix();
  double loc_t = N.t + tz_off;
  int sod = (int) fmod(loc_t, 86400.0);
  N.lh = sod / 3600.0f, N.hh = sod / 3600, N.mm = sod / 60 % 60;
  N.doy = day_of_year(loc_t);
  int tk = (int) fmod(N.t / 2, 100000.0);
  N.tick = tk != last_tick;
  last_tick = tk;
  // Sunrise and sunset: the real ones from the PC when it is there, else worked out for 43.7 N from the date.
  bool real = live() && L.has_sun && fabs(L.rise_e - N.t) < 86400 * 1.5;
  if (real) {
    N.rise = (float) fmod(L.rise_e + tz_off, 86400.0) / 3600, N.set = (float) fmod(L.set_e + tz_off, 86400.0) / 3600;
  } else {
    float decl = -23.44f * cosf(TAU * (N.doy + 10) / 365.0f) * PI / 180;
    float ha = acosf(clampf(-tanf(43.66f * PI / 180) * tanf(decl), -1, 1)) * 12 / PI;
    float noon = 11.7f + (tz_off == -14400 ? 1.0f : 0.0f);
    N.rise = noon - ha, N.set = noon + ha;
  }
  N.day = std::min(smooth(N.rise - 0.5f, N.rise + 0.4f, N.lh), 1 - smooth(N.set - 0.4f, N.set + 0.5f, N.lh));
  float mid = (N.rise + N.set) / 2, half = (N.set - N.rise) / 2;
  float x = (N.lh - mid) / half;  // -1 sunrise .. 1 sunset
  if (fabsf(x) <= 1) N.sun = cosf(x * PI / 2);
  else {
    float nlen = 12 - half, d = (fabsf(N.lh - mid) > 12 ? 24 - fabsf(N.lh - mid) : fabsf(N.lh - mid)) - half;
    N.sun = -sinf(clampf(d / (2 * nlen), 0, 1) * PI);
  }
}

inline void refresh_log() {
  lg_n = 0, lg_now = N.t;
  LOCS[loc].gather();
}

inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD || e == px::TAP) return;
  int old = loc;
  if (e == px::SWIPE_LEFT) loc = (loc + 1) % NLOC;
  else if (e == px::SWIPE_RIGHT) loc = (loc + NLOC - 1) % NLOC;
  else if (e == px::SWIPE_UP) layout[loc] = (layout[loc] + 1) % NLAY;
  else if (e == px::SWIPE_DOWN) layout[loc] = (layout[loc] + NLAY - 1) % NLAY;
  if (loc != old) snap_gauges(loc);
  dirty = true;
}

// ---- entry points ------------------------------------------------------------------------------------
// Boot only asks for a start; nothing is allocated or drawn until the loop is running.
inline void init() { want_start = true; }
inline uint32_t stat_us = 0, stat_max = 0, stat_n = 0, stat_at = 0, log_ms = 0;
inline int log_loc = -1;

inline void frame() {
  if (!ready) {
    if (!want_start || !px::buf || !px::prev || esphome::millis() < 1500) return;
    load_saved();
    saved_ms = clock_ms = esphome::millis();
    ready = true;
  }
  uint32_t t0 = esphome::micros(), now = esphome::millis();
  handle_touch();
  fill_now();
  hist_step();
  chat_step();
  unclip();
  if (!prepped[loc]) {
    prepped[loc] = LOCS[loc].prep();
    if (!prepped[loc]) {  // tables still being made, or memory not there yet: say where we are, carry on next frame
      px::fill(0x0000);
      px::text_center(W / 2, 112, LOCS[loc].name, px::hex(0x8A96A6), 2);
      px::present();
      return;
    }
  }
  if (log_loc != loc || now - log_ms > 4000) refresh_log(), log_loc = loc, log_ms = now;
  LOCS[loc].draw(layout[loc]);
  unclip();
  px::present();
  save_step();
  uint32_t us = esphome::micros() - t0;
  stat_us += us, stat_n++;
  if (us > stat_max) stat_max = us;
  if (now - stat_at > 60000) {
    if (stat_n) ESP_LOGI("outpost", "%s frame avg %u us, max %u us (%u frames)", LOCS[loc].name, (unsigned) (stat_us / stat_n), (unsigned) stat_max, (unsigned) stat_n);
    stat_us = stat_max = stat_n = 0, stat_at = now;
  }
}

}  // namespace outpost

#pragma GCC pop_options
