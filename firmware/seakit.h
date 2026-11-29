// Shared by the maritime firmwares (straits.h, port.h, lights.h): layout, lazy PSRAM allocation, drawing
// helpers, run-length chart masks, the clock and the real sun. Include after pixels.h at 480x480.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace sea {

static const int W = 480, MAP_Y = 26, MAP_H = 358, STRIP_Y = 384;
static const float DEG = 0.017453293f;

// ---- memory: big arrays live in PSRAM, taken after boot, tried again when an allocation fails ----
template <typename T> inline bool take(T *&p, size_t n) {
  if (!p) {
    p = (T *) heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (p) memset((void *) p, 0, n);
  }
  return p != nullptr;
}

inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float smooth(float t) { t = clampf(t, 0, 1); return t * t * (3 - 2 * t); }
inline uint32_t hash32(uint32_t h) {
  h ^= h >> 16, h *= 0x7feb352du, h ^= h >> 15, h *= 0x846ca68bu, h ^= h >> 16;
  return h;
}
inline uint32_t hash_str(const char *s) {
  uint32_t h = 2166136261u;
  for (; *s; s++) h = (h ^ (uint8_t) *s) * 16777619u;
  return hash32(h);
}

// ---- clock: seconds since 1970 (UTC), from the device's own SNTP or the PC's clock line ----
inline uint32_t epoch = 0, epoch_at = 0;
inline void set_epoch(uint32_t e) {
  uint32_t now = esphome::millis();
  if (e < 1600000000u) return;
  if (epoch) {  // keep the phase steady: only step when the two clocks disagree by more than a second and a half
    int64_t have = (int64_t) epoch * 1000 + (now - epoch_at), want = (int64_t) e * 1000;
    if (have - want < 1500 && want - have < 1500) return;
  }
  epoch = e, epoch_at = now;
}
inline uint32_t now_s() { return epoch ? epoch + (esphome::millis() - epoch_at) / 1000 : 0; }
inline uint64_t now_ms() { return epoch ? (uint64_t) epoch * 1000 + (esphome::millis() - epoch_at) : esphome::millis(); }
inline void hhmm(uint32_t unix, int offset_s, char *b, size_t n) {
  if (!unix) {
    snprintf(b, n, "--:--");
    return;
  }
  uint32_t t = (uint32_t) ((int64_t) unix + offset_s) % 86400;
  snprintf(b, n, "%02u:%02u", (unsigned) (t / 3600), (unsigned) (t / 60 % 60));
}

// Sun elevation in degrees (low-precision almanac, good to a fraction of a degree).
inline float sun_elev(uint32_t unix, float lat, float lon) {
  double d = unix / 86400.0 - 10957.5;
  double g = fmod(357.529 + 0.98560028 * d, 360.0) * 0.017453292519943295;
  double q = fmod(280.459 + 0.98564736 * d, 360.0);
  double lam = (q + 1.915 * sin(g) + 0.020 * sin(2 * g)) * 0.017453292519943295;
  double eps = 23.439 * 0.017453292519943295;
  double ra = atan2(cos(eps) * sin(lam), cos(lam)), dec = asin(sin(eps) * sin(lam));
  double gmst = fmod(280.46061837 + 360.98564736629 * d, 360.0);
  double ha = (gmst + lon) * 0.017453292519943295 - ra, la = lat * 0.017453292519943295;
  return (float) (asin(sin(la) * sin(dec) + cos(la) * cos(dec) * cos(ha)) / 0.017453292519943295);
}
// 0 at night, 1 by day, easing through civil twilight.
inline float daylight(float elev) { return smooth((elev + 6.0f) / 8.0f); }

// ---- drawing ------------------------------------------------------------------------------------
inline void tri(float ax, float ay, float bx, float by, float cx, float cy, uint16_t c) {
  int x0 = std::max(0, (int) floorf(std::min({ax, bx, cx}))), x1 = std::min(px::W - 1, (int) ceilf(std::max({ax, bx, cx})));
  int y0 = std::max(0, (int) floorf(std::min({ay, by, cy}))), y1 = std::min(px::H - 1, (int) ceilf(std::max({ay, by, cy})));
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float qx = x + 0.5f, qy = y + 0.5f;
      float w0 = (bx - ax) * (qy - ay) - (by - ay) * (qx - ax);
      float w1 = (cx - bx) * (qy - by) - (cy - by) * (qx - bx);
      float w2 = (ax - cx) * (qy - cy) - (ay - cy) * (qx - cx);
      if ((w0 >= 0 && w1 >= 0 && w2 >= 0) || (w0 <= 0 && w1 <= 0 && w2 <= 0)) px::buf[y * px::W + x] = c;
    }
}
inline void thick(int x0, int y0, int x1, int y1, uint16_t c, int w) {
  for (int k = 0; k < w; k++) {
    int o = k - w / 2;
    if (abs(x1 - x0) > abs(y1 - y0)) px::line(x0, y0 + o, x1, y1 + o, c);
    else px::line(x0 + o, y0, x1 + o, y1, c);
  }
}
inline void dashed(int x0, int y0, int x1, int y1, uint16_t c, int on, int off) {
  float len = hypotf(x1 - x0, y1 - y0);
  int n = std::max(1, (int) len);
  for (int i = 0; i <= n; i++)
    if (i % (on + off) < on) px::put(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, c);
}
inline void ring(int cx, int cy, int r, uint16_t c) {
  int x = r, y = 0, err = 1 - r;
  while (x >= y) {
    px::put(cx + x, cy + y, c), px::put(cx + y, cy + x, c), px::put(cx - y, cy + x, c), px::put(cx - x, cy + y, c);
    px::put(cx - x, cy - y, c), px::put(cx - y, cy - x, c), px::put(cx + y, cy - x, c), px::put(cx + x, cy - y, c);
    y++;
    if (err < 0) err += 2 * y + 1;
    else x--, err += 2 * (y - x) + 1;
  }
}
inline void darken(int x, int y, int w, int h) {
  int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(px::W, x + w), y1 = std::min(px::H, y + h);
  for (int j = y0; j < y1; j++)
    for (int i = x0; i < x1; i++) px::buf[j * px::W + i] = px::quarter(px::buf[j * px::W + i]);
}
// Soft additive light: brightest at the centre, gone at radius r. k scales the colour (0..1).
inline void glow(float cx, float cy, float r, int cr, int cg, int cb, float k) {
  if (k <= 0.01f || r < 0.5f) return;
  int x0 = std::max(0, (int) (cx - r)), x1 = std::min(px::W - 1, (int) (cx + r + 1));
  int y0 = std::max(0, (int) (cy - r)), y1 = std::min(px::H - 1, (int) (cy + r + 1));
  float inv = 1.0f / (r * r);
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float d = ((x - cx) * (x - cx) + (y - cy) * (y - cy)) * inv;
      if (d >= 1) continue;
      float f = (1 - d) * (1 - d) * k;
      px::add_light(x, y, (int) (cr * f), (int) (cg * f), (int) (cb * f));
    }
}
// A ship seen from above as an arrow: nose at +h, notched stern.
inline void arrow(float sx, float sy, float hx, float hy, float L, float Wd, uint16_t c, uint16_t edge) {
  float nx = -hy, ny = hx;
  float tx = sx + hx * L * 0.55f, ty = sy + hy * L * 0.55f;
  float bx = sx - hx * L * 0.45f, by = sy - hy * L * 0.45f;
  float mx = sx - hx * L * 0.22f, my = sy - hy * L * 0.22f;
  if (edge != c) {
    float e = 1.4f;
    tri(tx + hx * e, ty + hy * e, bx + nx * (Wd + e) - hx * e, by + ny * (Wd + e) - hy * e, mx, my, edge);
    tri(tx + hx * e, ty + hy * e, bx - nx * (Wd + e) - hx * e, by - ny * (Wd + e) - hy * e, mx, my, edge);
  }
  tri(tx, ty, bx + nx * Wd, by + ny * Wd, mx, my, c);
  tri(tx, ty, bx - nx * Wd, by - ny * Wd, mx, my, c);
}

// ---- text: one line, cut to fit, never wrapped ----------------------------------------------------
inline int txt(int x, int y, const char *s, uint16_t c, int sc = 2, int max_px = 480) {
  char b[96];
  int n = std::min((int) strlen(s), std::min(95, std::max(0, (max_px + sc) / (6 * sc))));
  memcpy(b, s, n), b[n] = 0;
  px::text(x, y, b, c, sc);
  return n ? n * 6 * sc - sc : 0;
}
inline int tw(const char *s, int sc = 2) { return *s ? px::text_width(s, sc) : 0; }
inline void txt_r(int xr, int y, const char *s, uint16_t c, int sc = 2) { px::text(xr - tw(s, sc), y, s, c, sc); }
inline void txt_c(int cx, int y, const char *s, uint16_t c, int sc = 2) { px::text(cx - tw(s, sc) / 2, y, s, c, sc); }
inline void txt_sh(int x, int y, const char *s, uint16_t c, uint16_t sh, int sc = 2) {
  px::text(x + 1, y + 1, s, sh, sc), px::text(x, y, s, c, sc);
}
inline void put_str(char *dst, size_t cap, const std::string &s) {
  size_t n = std::min(cap - 1, s.size());
  memcpy(dst, s.data(), n), dst[n] = 0;
}

// ---- chart masks: per row, the number of edges, then the x of each edge (toggles, starting off) ----
// Sets `bit` in mask[MAP_H * 480] where the run is on. Returns the position after this mask.
inline const uint16_t *unrle(const uint16_t *L, uint8_t *mask, uint8_t bit) {
  for (int y = 0; y < MAP_H; y++) {
    int n = *L++;
    bool on = false;
    int last = 0;
    for (int k = 0; k <= n; k++) {
      int x = k < n ? L[k] : W;
      if (on)
        for (int i = last; i < x; i++) mask[y * W + i] |= bit;
      on = !on, last = x;
    }
    L += n;
  }
  return L;
}

// ---- lines from the PC ------------------------------------------------------------------------------
template <typename F> inline void each_line(const std::string &data, F fn) {
  static std::string f[30];
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 30);
    pos = end + 1;
    if (n > 0 && !f[0].empty()) fn(f, n);
  }
}

}  // namespace sea
