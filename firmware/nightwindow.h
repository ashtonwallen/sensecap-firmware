// Night Window: Portland's observing night. Cloud forecast from Open-Meteo, sun and moon positions worked out on
// the PC (companion/sensecap/nightwindow.py). Four views to swipe between: the sky now over the bay, the night hour
// by hour, sun and moon times on a 24-hour dial, and the next seven nights. Tap the sky, the moon, an hour, a time or
// a night for its card. Drawn at 240x240 (2x) through pixels.h; only changed rows go to the panel.
#pragma once
#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"
#include <cstdio>
#include <string>

namespace nightwindow {
constexpr int N = 240, MAXS = 104, MAXE = 16, MAXN = 7, NV = 4, HZ = 146;
enum { V_SKY, V_HOURS, V_TIMES, V_NIGHTS };
struct Sample { int16_t sun, saz, moon, maz, cloud, low, mid, high, temp, dew, wind; };
struct Ev { char code[6]; int64_t t; };
struct Night {
  int64_t start, dark_a, dark_b;
  int16_t clear, illum, phase, cloud;
  char best[16], date[8], bar[29];
};
struct Data {
  Sample s[MAXS];
  Ev ev[MAXE];
  Night n[MAXN];
  int ns, ne, nn, tz, best_a, best_b, phase, illum;
  int64_t start, stamp;
  char date[12], best[20], detail[40], phase_name[20];
};
inline Data *cur = nullptr, *stage = nullptr;

inline const uint16_t C_BG = px::hex(0x070d18), C_PANEL = px::hex(0x0e1828), C_RULE = px::hex(0x22324a);
inline const uint16_t C_INK = px::hex(0xeef1f5), C_DIM = px::hex(0x9aa7ba), C_FAINT = px::hex(0x55637a);
inline const uint16_t C_MINT = px::hex(0x65d5bb), C_AMBER = px::hex(0xf2b866), C_MOON = px::hex(0xe9e4cf);
inline const uint16_t C_CLOUD = px::hex(0x8b97a8), C_BLUE = px::hex(0x86bbef), C_SEL = px::hex(0xfff3c4);

inline int view = V_SKY, card = 0, sel_slot = -1, sel_ev = -1, sel_night = -1;
inline bool dirty = true;
inline uint32_t drawn_ms = 0;
inline int64_t drawn_min = -1;

// ---- small helpers ------------------------------------------------------------------------------------------
inline float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline uint16_t lerp_hex(uint32_t a, uint32_t b, float t) {
  return px::rgb(lerpf(a >> 16, b >> 16, t), lerpf((a >> 8) & 255, (b >> 8) & 255, t), lerpf(a & 255, b & 255, t));
}
inline int text_r(int xr, int y, const char *s, uint16_t c, int sc = 1) {
  int x = xr - px::text_width(s, sc);
  px::text(x, y, s, c, sc);
  return x;
}
inline void copy(char *dst, size_t cap, const std::string &s) {
  size_t n = std::min(cap - 1, s.size());
  memcpy(dst, s.data(), n);
  dst[n] = 0;
}
inline int64_t local(int64_t t) { return t + (cur ? cur->tz : 0); }
inline void hhmm(char *b, size_t n, int64_t t) {
  int64_t l = ((local(t) % 86400) + 86400) % 86400;
  snprintf(b, n, "%02d:%02d", int(l / 3600), int(l / 60 % 60));
}
inline uint32_t hash(uint32_t a, uint32_t b) {
  uint32_t n = a * 374761393u + b * 668265263u;
  n = (n ^ (n >> 13)) * 1274126177u;
  return n ^ (n >> 16);
}
inline float hval(int x, int y) { return (hash(x, y) & 1023) / 1023.f; }
inline float vnoise(float x, float y) {
  int xi = (int) floorf(x), yi = (int) floorf(y);
  float fx = x - xi, fy = y - yi;
  fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
  float a = lerpf(hval(xi, yi), hval(xi + 1, yi), fx), b = lerpf(hval(xi, yi + 1), hval(xi + 1, yi + 1), fx);
  return lerpf(a, b, fy);
}
inline const char *phase_name(int milli) {
  static const char *const names[] = {"NEW MOON", "WAXING CRESCENT", "FIRST QUARTER", "WAXING GIBBOUS",
                                      "FULL MOON", "WANING GIBBOUS", "LAST QUARTER", "WANING CRESCENT"};
  // quarters and full or new only within about a day of the exact phase
  for (int q = 0; q < 4; q++) {
    int d = abs(milli - q * 250);
    if (d <= 35 || (q == 0 && milli >= 965)) return names[q * 2];
  }
  return names[(milli / 250) * 2 + 1];
}

// ---- receiving ----------------------------------------------------------------------------------------------
inline void update(const std::string &data) {
  if (!stage) stage = (Data *) heap_caps_calloc(1, sizeof(Data), MALLOC_CAP_SPIRAM);
  if (!stage) return;
  Data &d = *stage;
  memset(&d, 0, sizeof d);
  std::string f[14];
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 14);
    pos = end + 1;
    auto I = [&](int i) { return atoi(f[i].c_str()); };
    auto L = [&](int i) { return (int64_t) atoll(f[i].c_str()); };
    if (f[0] == "night" && n >= 5) {
      d.start = L(1), d.stamp = L(2), d.tz = I(4);
      copy(d.date, sizeof d.date, f[3]);
    } else if (f[0] == "best" && n >= 5) {
      d.best_a = I(1), d.best_b = I(2);
      copy(d.best, sizeof d.best, f[3]);
      copy(d.detail, sizeof d.detail, f[4]);
    } else if (f[0] == "moon" && n >= 4) {
      d.phase = I(1), d.illum = I(2);
      copy(d.phase_name, sizeof d.phase_name, f[3]);
    } else if (f[0] == "ev" && n >= 3 && d.ne < MAXE) {
      Ev &e = d.ev[d.ne++];
      copy(e.code, sizeof e.code, f[1]);
      e.t = L(2);
    } else if (f[0] == "n" && n >= 11 && d.nn < MAXN) {
      Night &g = d.n[d.nn++];
      g.start = L(1), g.dark_a = L(2), g.dark_b = L(3);
      g.clear = I(4), g.illum = I(5), g.phase = I(6), g.cloud = I(7);
      copy(g.best, sizeof g.best, f[8]);
      copy(g.date, sizeof g.date, f[9]);
      copy(g.bar, sizeof g.bar, f[10]);
    } else if (f[0] == "s" && n >= 12 && d.ns < MAXS) {
      Sample &s = d.s[d.ns++];
      s.sun = I(1), s.saz = I(2), s.moon = I(3), s.maz = I(4), s.cloud = I(5), s.low = I(6);
      s.mid = I(7), s.high = I(8), s.temp = I(9), s.dew = I(10), s.wind = I(11);
    }
  }
  if (d.ns < 8 || d.start <= 0) return;
  if (cur && d.stamp < cur->stamp) return;
  d.best_a = std::max(0, std::min(d.best_a, d.ns)), d.best_b = std::max(d.best_a, std::min(d.best_b, d.ns));
  d.phase = ((d.phase % 1000) + 1000) % 1000;
  std::swap(cur, stage);
  if (sel_slot >= cur->ns) sel_slot = -1;
  if (sel_ev >= cur->ne) sel_ev = -1;
  if (sel_night >= cur->nn) sel_night = -1;
  dirty = true;
}

// ---- the sky at a moment ------------------------------------------------------------------------------------
struct Look { float sun, saz, moon, maz, cloud, low, mid, high, temp, dew, wind; };
inline float angle_lerp(float a, float b, float t) {
  float d = fmodf(b - a + 540.f, 360.f) - 180.f;
  return fmodf(a + d * t + 360.f, 360.f);
}
inline Look look_at(int64_t now) {
  Look k{-30, 0, -30, 0, 0, 0, 0, 0, -999, -999, 0};
  if (!cur || !cur->ns) return k;
  float f = now ? (now - cur->start) / 900.f - 0.5f : cur->ns / 2.f;
  f = clampf(f, 0, cur->ns - 1.001f);
  int i = (int) f;
  float t = f - i;
  const Sample &a = cur->s[i], &b = cur->s[std::min(i + 1, cur->ns - 1)];
  k.sun = lerpf(a.sun, b.sun, t), k.moon = lerpf(a.moon, b.moon, t);
  k.saz = angle_lerp(a.saz, b.saz, t), k.maz = angle_lerp(a.maz, b.maz, t);
  const Sample &c = t < 0.5f ? a : b;
  k.cloud = c.cloud, k.low = c.low, k.mid = c.mid, k.high = c.high, k.temp = c.temp, k.dew = c.dew, k.wind = c.wind;
  return k;
}
struct Key { float el; uint32_t hz, zn; };
inline const Key SKYK[] = {{-18, 0x0b1222, 0x04070e}, {-12, 0x17203a, 0x060a16}, {-8, 0x3a3354, 0x0c1430},
                           {-4, 0x9a5a52, 0x1a2850}, {-1, 0xe08a50, 0x2c4272}, {3, 0xf2b070, 0x4a6fae},
                           {10, 0xb5cde0, 0x4f86c6}, {30, 0xc4dcec, 0x3d7ac6}};
// zenith (h=0) to horizon (h=1) colour for a sun elevation
inline uint16_t sky_color(float el, float h) {
  const int n = sizeof(SKYK) / sizeof(SKYK[0]);
  int i = 1;
  while (i < n - 1 && el > SKYK[i].el) i++;
  float t = clampf((el - SKYK[i - 1].el) / (SKYK[i].el - SKYK[i - 1].el), 0, 1);
  uint16_t hz = lerp_hex(SKYK[i - 1].hz, SKYK[i].hz, t), zn = lerp_hex(SKYK[i - 1].zn, SKYK[i].zn, t);
  return px::mix(zn, hz, h);
}
// The scene faces south: east on the left edge, west on the right, the horizon at HZ.
inline int az_x(float az) { return (int) lroundf((az - 90.f) * N / 180.f); }
inline int el_y(float el) { return (int) lroundf(HZ - el * (HZ - 22) / 70.f); }

inline void moon_disc(int cx, int cy, int r, int milli, float strength) {
  float k = cosf(milli / 1000.f * 6.2831853f);
  bool waxing = milli < 500;
  for (int j = -r; j <= r; j++)
    for (int i = -r; i <= r; i++) {
      if (i * i + j * j > r * r + r / 2) continue;
      float xn = (i + 0.5f) / (r + 0.5f), yn = (j + 0.5f) / (r + 0.5f);
      float lim = sqrtf(std::max(0.f, 1 - yn * yn));
      float xx = waxing ? xn : -xn;  // facing south, a waxing moon is lit on the right
      bool lit = xx >= k * lim;
      bool sea = ((i + r / 3) * (i + r / 3) + (j + r / 5) * (j + r / 5) <= r * r / 6) ||
                 ((i - r / 3) * (i - r / 3) + (j - r / 3) * (j - r / 3) <= r * r / 10);
      uint16_t c = lit ? (sea ? px::hex(0xbdb7a2) : C_MOON) : px::hex(0x262c3c);
      px::put(cx + i, cy + j, px::mix(px::get(cx + i, cy + j), c, lit ? strength : 0.5f));
    }
}

// ---- view: the sky now --------------------------------------------------------------------------------------
inline void draw_scene(int64_t now) {
  Look k = look_at(now);
  const float dark = clampf((-4 - k.sun) / 14.f, 0, 1), day = clampf((k.sun + 6) / 12.f, 0, 1);
  const float lowmid = clampf(std::max(k.low, k.mid) / 100.f, 0, 1), high = clampf(k.high / 100.f, 0, 1);
  const float illum = cur ? cur->illum / 100.f : 0;
  const float drift = (now ? (float) (now % 864000) : 0) / 600.f;  // clouds creep a few pixels a minute
  const int sx = az_x(k.saz), sy = el_y(k.sun), mx = az_x(k.maz), my = el_y(k.moon);
  const bool moon_up = k.moon > -1 && mx > -8 && mx < N + 8;
  const float glow = k.sun > -14 && k.sun < 8 ? clampf(1 - fabsf(k.sun + 2) / 12.f, 0, 1) : 0;
  for (int y = 16; y <= HZ; y++) {
    float h = clampf((y - 16) / float(HZ - 16), 0, 1);
    uint16_t row = sky_color(k.sun, powf(h, 1.6f));
    uint16_t *p = px::buf + y * N;
    for (int x = 0; x < N; x++) p[x] = row;
    if (glow > 0 && h > 0.45f)
      for (int x = 0; x < N; x++) {
        float g = glow * (h - 0.45f) * 1.8f * clampf(1 - fabsf(x - sx) / 150.f, 0, 1);
        if (g > 0.02f) p[x] = px::mix(p[x], px::hex(0xf09a5a), clampf(g, 0, 0.7f));
      }
  }
  // stars fixed on screen, faintly twinkling, and a band of fainter ones for the Milky Way
  if (dark > 0.05f) {
    uint32_t tick = now ? (uint32_t) (now / 3) : 0;
    for (int i = 0; i < 260; i++) {
      uint32_t h = hash(i, 77);
      int x, y;
      float b;
      if (i < 150) {
        x = h % N, y = 18 + (h >> 9) % (HZ - 22);
        b = 0.35f + ((h >> 20) & 7) / 10.f;
      } else {
        float u = ((h >> 4) & 1023) / 1023.f, v = (((h >> 14) & 255) / 255.f - 0.5f) * 0.5f;
        x = (int) (10 + u * 220), y = (int) (HZ - 10 - u * 115 + v * 60);
        b = 0.22f + ((h >> 23) & 3) / 14.f;
        if (y < 18 || y > HZ - 4) continue;
      }
      b *= 0.82f + 0.18f * ((hash(i, tick + (h & 7)) & 255) / 255.f);
      b *= dark * (y > HZ - 12 ? (HZ - y) / 12.f : 1.f);
      if (moon_up && k.moon > 0) b *= clampf(1 - illum * 0.5f, 0.4f, 1);
      uint16_t c = (h >> 28) == 0 ? px::hex(0xffd9a8) : (h >> 28) == 1 ? px::hex(0xbcd4ff) : px::hex(0xf2f4ff);
      px::put(x, y, px::mix(px::get(x, y), c, clampf(b, 0, 1)));
      if (b > 0.85f && i < 150 && (h & 3) == 0) {
        uint16_t soft = px::mix(px::get(x + 1, y), c, b * 0.3f);
        px::put(x + 1, y, soft), px::put(x - 1, y, soft), px::put(x, y + 1, soft), px::put(x, y - 1, soft);
      }
    }
  }
  if (k.sun > -1.5f && sx > -10 && sx < N + 10) {
    for (int j = -16; j <= 16; j++)
      for (int i = -16; i <= 16; i++) {
        float r = sqrtf(i * i + j * j);
        if (sy + j > HZ) continue;
        if (r <= 5.2f) px::put(sx + i, sy + j, k.sun > 6 ? px::hex(0xfffbe8) : px::hex(0xffe0a0));
        else if (r < 16) {
          int a = (int) (60 * (1 - r / 16) * (1 - r / 16));
          px::add_light(sx + i, sy + j, a, a * 4 / 5, a / 2);
        }
      }
  }
  if (moon_up) {
    for (int j = -18; j <= 18; j++)
      for (int i = -18; i <= 18; i++) {
        float r = sqrtf(i * i + j * j);
        if (r < 7 || r > 18 || my + j > HZ) continue;
        int a = (int) (34 * illum * (1 - day) * (1 - (r - 7) / 11) * (1 - (r - 7) / 11));
        if (a > 0) px::add_light(mx + i, my + j, a * 3 / 4, a * 4 / 5, a);
      }
    moon_disc(mx, my, 6, cur ? cur->phase : 500, 1 - day * 0.55f);
    for (int x = mx - 7; x <= mx + 7; x++)  // the horizon cuts a rising moon
      for (int y = HZ + 1; y <= my + 7; y++) px::put(x, y, 0);
  }
  // clouds: puffy low and middle cloud, streaky high cloud; lit by day, by the moon or the town at night
  if (lowmid > 0.02f || high > 0.02f) {
    const uint16_t night_c = px::hex(0x2a2e3c), day_c = px::hex(0xe8ecf2), dusk_c = px::hex(0xc88f7e);
    uint16_t base = px::mix(night_c, day_c, day);
    if (glow > 0) base = px::mix(base, dusk_c, glow * 0.6f);
    const uint16_t under = px::mix(base, px::hex(0x10141e), 0.45f + 0.3f * (1 - day));
    const float thr = 0.80f - 0.62f * lowmid, thr_h = 0.78f - 0.5f * high;
    for (int y = 16; y <= HZ; y++) {
      uint16_t *p = px::buf + y * N;
      float hy = (y - 16) / float(HZ - 16), sc = 9.f + 9.f * hy;  // flatter towards the horizon
      for (int x = 0; x < N; x++) {
        if (high > 0.02f) {
          float nh = vnoise(x / 46.f + drift * 0.6f, y / 3.5f) * 0.7f + vnoise(x / 13.f + drift, y / 2.f) * 0.3f;
          float a = clampf((nh - thr_h) / 0.16f, 0, 1) * 0.5f;
          if (a > 0) p[x] = px::mix(p[x], base, a);
        }
        if (lowmid > 0.02f) {
          float n = vnoise(x / 30.f + drift, y / sc) * 0.62f + vnoise(x / 10.f + drift * 1.7f, y / 6.f) * 0.38f;
          if (lowmid > 0.96f) n = std::max(n, thr + 0.2f);
          float d = clampf((n - thr) / 0.10f, 0, 1);
          if (d <= 0) continue;
          float up = vnoise(x / 30.f + drift, (y - 3) / sc) * 0.62f + vnoise(x / 10.f + drift * 1.7f, (y - 3) / 6.f) * 0.38f;
          float lit = clampf((n - up) * 5 + 0.5f, 0, 1);  // tops lit, bases in shade
          uint16_t c = px::mix(under, base, lit);
          if (moon_up && k.moon > 0 && day < 0.5f) {
            float dm = sqrtf((float) ((x - mx) * (x - mx) + (y - my) * (y - my)));
            float m = illum * clampf(1 - dm / 55.f, 0, 1) * 0.5f;
            if (m > 0) c = px::mix(c, px::hex(0xb9bfd0), m);
          }
          if (day < 0.3f && hy > 0.7f) c = px::mix(c, px::hex(0x4a3c3c), (hy - 0.7f) * 1.3f * (1 - day));
          p[x] = px::mix(p[x], c, 0.55f + 0.45f * d);
        }
      }
    }
  }
  // the bay, far islands and a headland with a light
  const uint16_t hz = sky_color(k.sun, 1);
  for (int y = HZ + 1; y < 172; y++) {
    float t = (y - HZ) / 26.f;
    uint16_t w = px::mix(px::mix(hz, px::hex(0x0a1626), 0.45f), px::hex(0x050b14), t);
    px::hline(0, y, N, w);
    if ((y & 1) == 0)
      for (int x = (y * 7) % 11; x < N; x += 9 + (y % 5)) px::put(x, y, px::mix(w, hz, 0.25f * (1 - t)));
  }
  if (moon_up && k.moon > 0 && mx > 0 && mx < 150) {
    uint32_t tick = now ? (uint32_t) (now / 4) : 0;
    for (int y = HZ + 2; y < 172; y += 2) {  // broken glints on the water under the moon
      int spread = 2 + (y - HZ) / 5;
      for (int n = 0; n < 2; n++) {
        uint32_t h = hash(y * 4 + n, tick);
        int x = mx - spread + (int) (h % (2 * spread + 1)), w = 1 + (h >> 8) % 3;
        float a = (0.2f + 0.5f * illum) * (1 - (y - HZ) / 34.f) * clampf(k.moon / 10.f, 0.3f, 1);
        for (int i = 0; i < w; i++) px::put(x + i, y, px::mix(px::get(x + i, y), C_MOON, a));
      }
    }
  }
  if (k.sun > 0 && sx > 0 && sx < 150)
    for (int y = HZ + 2; y < 172; y += 2) px::hline(sx - 3 + (y & 2), y, 5, px::mix(px::get(sx, y), px::hex(0xffe2a8), 0.6f));
  const uint16_t land = px::mix(px::hex(0x0d1418), hz, 0.12f + 0.1f * day), land2 = px::mix(land, 0, 0.35f);
  for (int x = 4; x < 120; x++) {  // far islands
    int h = (int) (2.4f * vnoise(x / 9.f, 3.5f) + (x > 40 && x < 70 ? 1.5f : 0) - 0.7f);
    if (h > 0) px::vline(x, HZ + 1 - h, h, px::mix(land, hz, 0.45f));
  }
  for (int x = 118; x < N; x++) {  // the headland
    float u = (x - 118) / 122.f;
    int top = (int) (166 - 22 * sqrtf(u) + 2.5f * vnoise(x / 6.f, 1.5f));
    px::vline(x, top, 172 - top, land);
    if (x % 3 == 0) px::put(x, top + 2, land2);
  }
  for (int i = 0; i < 9; i++) {  // pines
    int x = 196 + i * 5 + (int) (hash(i, 3) % 3), base = 150 - (i & 1), h = 9 + (int) (hash(i, 9) % 7);
    for (int j = 0; j < h; j++) px::hline(x - j / 3, base - h + j, 1 + 2 * (j / 3), land2);
  }
  px::rect(164, 146, 14, 8, land2);  // keeper's house
  for (int j = 0; j < 5; j++) px::hline(163 + j, 141 + j, 16 - 2 * j, land2);
  for (int j = 0; j < 5; j++) px::hline(171 - j, 141 + j, 1, land2);
  uint16_t win = dark > 0.3f ? px::hex(0xf2c27a) : px::mix(land2, hz, 0.3f);
  px::rect(167, 148, 2, 2, win), px::rect(173, 148, 2, 2, win);
  const uint16_t tower = px::mix(px::hex(0xdedad0), land, 0.25f + 0.55f * (1 - day));
  for (int y = 124; y < 152; y++) {
    int w = 4 + (y - 124) / 8;
    px::hline(153 - w / 2, y, w, tower);
    px::put(153 - w / 2, y, px::mix(tower, land2, 0.5f));
  }
  px::rect(150, 120, 7, 4, land2);
  px::hline(149, 124, 9, land2);
  px::rect(151, 116, 5, 1, land2), px::rect(152, 115, 3, 1, land2);
  bool lamp = k.sun < 1;
  px::rect(151, 121, 5, 2, lamp ? px::hex(0xffe6a0) : px::mix(land2, hz, 0.4f));
  if (lamp)
    for (int j = -9; j <= 9; j++)
      for (int i = -12; i <= 12; i++) {
        float r = sqrtf(i * i * 0.6f + j * j * 1.4f);
        if (r < 10 && r > 1.5f) {
          int a = (int) (40 * (1 - r / 10) * (1 - r / 10) * (0.3f + 0.7f * dark));
          px::add_light(153 + i, 122 + j, a, a * 4 / 5, a / 2);
        }
      }
}

inline void header(const char *title, const char *right) {
  px::rect(0, 0, N, 16, C_PANEL);
  px::text(6, 5, title, C_INK);
  if (right && *right) text_r(234, 5, right, C_DIM);
  for (int i = 0; i < NV; i++) px::rect(120 - NV * 4 + i * 8 + 2, 7, 3, 3, i == view ? C_INK : C_FAINT);
}
inline void age(char *b, size_t n, int64_t now) {
  if (!cur || now <= 0) { b[0] = 0; return; }
  int64_t m = std::max<int64_t>(0, now - cur->stamp) / 60;
  if (m < 1) snprintf(b, n, "JUST NOW");
  else if (m < 60) snprintf(b, n, "%d MIN AGO", (int) m);
  else if (m < 1440) snprintf(b, n, "%d HR AGO", (int) (m / 60));
  else snprintf(b, n, "%d DAYS AGO", (int) (m / 1440));
}
inline const Ev *find_ev(const char *code) {
  if (!cur) return nullptr;
  for (int i = 0; i < cur->ne; i++) if (!strcmp(cur->ev[i].code, code)) return &cur->ev[i];
  return nullptr;
}
inline void card_box() {
  px::rect(0, 16, N, 80, C_PANEL);
  px::hline(0, 95, N, C_SEL);
}
inline void now_card(int64_t now) {
  Look k = look_at(now);
  char b[48], c[16];
  card_box();
  hhmm(c, sizeof c, now);
  px::text(6, 23, now ? c : "NOW", C_INK, 2);
  if (k.cloud < 0) snprintf(b, sizeof b, "NO CLOUD FORECAST");
  else snprintf(b, sizeof b, "CLOUD %d%%", (int) k.cloud);
  text_r(234, 27, b, C_INK);
  if (k.cloud >= 0) {
    snprintf(b, sizeof b, "LOW %d%%  MID %d%%  HIGH %d%%", (int) k.low, (int) k.mid, (int) k.high);
    px::text(6, 45, b, C_DIM);
  }
  snprintf(b, sizeof b, "SUN %d*   MOON %d*", (int) lroundf(k.sun), (int) lroundf(k.moon));
  px::text(6, 58, b, C_DIM);
  if (k.temp > -999) {
    snprintf(b, sizeof b, "%d*F  DEW %d*F  WIND %d MPH", (int) k.temp, (int) k.dew, (int) k.wind);
    px::text(6, 71, b, C_DIM);
    if (k.temp - k.dew <= 4) px::text(6, 83, "DEW LIKELY ON OPTICS", C_AMBER);
  }
}
inline void moon_card(int64_t now) {
  Look k = look_at(now);
  char b[48], r[8], s[8];
  card_box();
  px::text(6, 23, cur->phase_name, C_INK, px::text_width(cur->phase_name, 2) <= 196 ? 2 : 1);
  moon_disc(224, 30, 8, cur->phase, 1);
  snprintf(b, sizeof b, "%d%% LIT", cur->illum);
  px::text(6, 45, b, C_INK);
  snprintf(b, sizeof b, "ALTITUDE %d*  BEARING %d*", (int) lroundf(k.moon), (int) lroundf(k.maz));
  px::text(6, 58, b, C_DIM);
  const Ev *up = find_ev("MRISE"), *dn = find_ev("MSET");
  if (up) hhmm(r, sizeof r, up->t);
  if (dn) hhmm(s, sizeof s, dn->t);
  if (up && dn) snprintf(b, sizeof b, "RISES %s   SETS %s", r, s);
  else if (up || dn) snprintf(b, sizeof b, "%s %s", up ? "RISES" : "SETS", up ? r : s);
  else snprintf(b, sizeof b, "NO RISE OR SET TONIGHT");
  px::text(6, 71, b, C_DIM);
}

inline void view_sky(int64_t now) {
  draw_scene(now);
  char b[48], c[24];
  if (now && cur) hhmm(c, sizeof c, now);
  header("TONIGHT", now && cur ? c : "PORTLAND");
  px::rect(0, 172, N, 68, C_PANEL);
  px::hline(0, 172, N, C_RULE);
  if (!cur) {
    px::text(6, 180, "PORTLAND NIGHT SKY", C_INK);
    px::text(6, 196, "WAITING FOR PC", C_DIM);
  } else {
    px::text(6, 178, "CLEAR DARK WINDOW", C_DIM);
    age(c, sizeof c, now);
    text_r(234, 178, c, C_FAINT);
    px::text(6, 190, cur->best, cur->best_b > cur->best_a ? C_MINT : C_INK, 2);
    px::text(6, 209, cur->detail, C_DIM);
    Look k = look_at(now);
    if (k.cloud >= 0) snprintf(b, sizeof b, "CLOUD %d%%", (int) k.cloud);
    else snprintf(b, sizeof b, "CLOUD --");
    px::text(6, 224, b, C_INK);
    if (k.temp > -999) {
      snprintf(b, sizeof b, "%d*F", (int) k.temp);
      px::text(78, 224, b, C_INK);
    }
    snprintf(b, sizeof b, "MOON %d%%", cur->illum);
    text_r(234, 224, b, C_MOON);
  }
  if (cur && card == 1) now_card(now);
  if (cur && card == 2) moon_card(now);
}

// ---- view: hour by hour -------------------------------------------------------------------------------------
constexpr int HX = 40, HW = 192;
inline int hx(int i) { return HX + i * HW / std::max(1, cur->ns); }
inline void view_hours(int64_t now) {
  char b[48], c[16];
  px::fill(C_BG);
  header("HOURS", cur->date);
  const int ns = cur->ns;
  struct Row { const char *name; int y, h; };
  static const Row rows[] = {{"SKY", 22, 12}, {"HIGH", 39, 8}, {"MID", 49, 8}, {"LOW", 59, 8},
                             {"CLOUD", 71, 22}, {"MOON", 98, 22}, {"TEMP", 126, 24}};
  for (const Row &r : rows) px::text(6, r.y + r.h / 2 - 3, r.name, C_DIM);
  int tmin = 999, tmax = -999;
  for (int i = 0; i < ns; i++) {
    const Sample &s = cur->s[i];
    if (s.temp > -999) tmin = std::min<int>(tmin, std::min(s.dew, s.temp)), tmax = std::max<int>(tmax, s.temp);
  }
  if (tmax - tmin < 6) tmax = tmin + 6;
  auto ty = [&](int v) { return 147 - (v - tmin) * 20 / (tmax - tmin); };
  for (int i = 0; i < ns; i++) {
    const Sample &s = cur->s[i];
    int x = hx(i), w = hx(i + 1) - x;
    px::rect(x, 22, w, 12, sky_color(s.sun, 0.6f));
    const int16_t layers[3] = {s.high, s.mid, s.low};
    for (int l = 0; l < 3; l++) {
      int y = 39 + l * 10;
      if (layers[l] < 0) { px::rect(x, y, w, 8, ((x / 2) & 1) ? C_RULE : C_PANEL); continue; }
      px::rect(x, y, w, 8, px::mix(px::hex(0x132034), C_CLOUD, layers[l] / 100.f));
    }
    px::rect(x, 71, w, 22, px::hex(0x0b1422));
    if (s.cloud >= 0) {
      int h = s.cloud * 22 / 100;
      px::rect(x, 93 - h, w, h, s.sun <= -18 ? px::hex(0x7d8aa0) : px::hex(0x56627a));
    }
    if (s.sun <= -18 && s.cloud >= 0 && s.cloud <= 35) px::rect(x, 91, w, 2, C_MINT);
    px::rect(x, 98, w, 22, px::hex(0x0b1422));
    if (s.moon > 0) {
      int h = std::min(22, std::max(1, s.moon * 22 / 70));
      px::rect(x, 120 - h, w, h, px::mix(C_FAINT, C_MOON, cur->illum / 100.f * (s.sun < -6 ? 1.f : 0.5f)));
    }
    px::rect(x, 126, w, 24, px::hex(0x0b1422));
    if (s.temp > -999 && s.temp - s.dew <= 4) px::rect(x, 148, w, 2, C_AMBER);
  }
  for (int i = 1; i < ns; i++) {
    const Sample &a = cur->s[i - 1], &s = cur->s[i];
    if (a.temp <= -999 || s.temp <= -999) continue;
    px::line(hx(i - 1) + 1, ty(a.dew), hx(i) + 1, ty(s.dew), C_BLUE);
    px::line(hx(i - 1) + 1, ty(a.temp), hx(i) + 1, ty(s.temp), C_INK);
  }
  for (int i = 0; i < ns; i++) {
    int64_t l = ((local(cur->start + i * 900) % 86400) + 86400) % 86400;
    if (l % 3600) continue;
    int h = (int) (l / 3600);
    px::vline(hx(i), 151, 2, C_FAINT);
    if (h % 4 == 0 && hx(i) < 226) {
      snprintf(c, sizeof c, "%02d", h);
      px::text(hx(i) - 5, 155, c, C_DIM);
    }
  }
  if (cur->best_b > cur->best_a) {
    int l = hx(cur->best_a), r = hx(cur->best_b);
    px::hline(l, 167, r - l, C_MINT);
    px::vline(l, 164, 4, C_MINT), px::vline(r - 1, 164, 4, C_MINT);
  }
  if (now) {
    int64_t at = now - cur->start;
    if (at >= 0 && at < (int64_t) ns * 900) {
      int x = HX + (int) (at * HW / ((int64_t) ns * 900));
      for (int y = 20; y < 151; y += 3) px::put(x, y, C_INK);
    }
  }
  px::rect(0, 170, N, 70, C_PANEL);
  px::hline(0, 170, N, C_RULE);
  if (sel_slot >= 0) {
    const Sample &s = cur->s[sel_slot];
    int x = hx(sel_slot) + (hx(sel_slot + 1) - hx(sel_slot)) / 2;
    px::vline(x, 20, 131, C_SEL);
    hhmm(c, sizeof c, cur->start + sel_slot * 900);
    px::text(6, 177, c, C_INK, 2);
    if (s.cloud < 0) snprintf(b, sizeof b, "NO CLOUD FORECAST");
    else snprintf(b, sizeof b, "CLOUD %d%%", s.cloud);
    text_r(234, 181, b, C_INK);
    if (s.cloud >= 0) {
      snprintf(b, sizeof b, "LOW %d%%  MID %d%%  HIGH %d%%", s.low, s.mid, s.high);
      px::text(6, 197, b, C_DIM);
    }
    snprintf(b, sizeof b, "SUN %d*   MOON %d*", s.sun, s.moon);
    px::text(6, 210, b, C_DIM);
    if (s.temp > -999) {
      snprintf(b, sizeof b, "%d*F  DEW %d*F  WIND %d MPH", s.temp, s.dew, s.wind);
      px::text(6, 223, b, s.temp - s.dew <= 4 ? C_AMBER : C_DIM);
    }
  } else {
    px::text(6, 177, "CLEAR DARK WINDOW", C_DIM);
    px::text(6, 190, cur->best, cur->best_b > cur->best_a ? C_MINT : C_INK, 2);
    px::text(6, 209, cur->detail, C_DIM);
    px::rect(6, 226, 6, 2, C_MINT);
    px::text(15, 223, "CLEAR DARK", C_DIM);
    px::rect(84, 226, 6, 2, C_AMBER);
    px::text(93, 223, "DEW LIKELY", C_DIM);
    px::rect(162, 226, 6, 2, C_BLUE);
    px::text(171, 223, "DEW POINT", C_DIM);
  }
}

// ---- view: sun and moon times -------------------------------------------------------------------------------
constexpr int RX = 64, RY = 98;
inline const char *ev_name(const char *code) {
  static const char *const codes[][2] = {{"SET", "SUNSET"}, {"CIV", "CIVIL DUSK"}, {"NAU", "NAUT DUSK"},
                                         {"AST", "DARK"}, {"ASTD", "DARK ENDS"}, {"NAUD", "NAUT DAWN"},
                                         {"CIVD", "CIVIL DAWN"}, {"RISE", "SUNRISE"}, {"MRISE", "MOONRISE"},
                                         {"MSET", "MOONSET"}};
  for (auto &c : codes) if (!strcmp(c[0], code)) return c[1];
  return code;
}
inline uint16_t ev_color(const char *code) {
  if (code[0] == 'M') return C_MOON;
  if (!strcmp(code, "SET") || !strcmp(code, "RISE")) return C_AMBER;
  if (!strcmp(code, "AST") || !strcmp(code, "ASTD")) return C_MINT;
  return px::hex(0xb08aa8);
}
// a 24-hour dial with local noon at the top, running clockwise
inline float dial_angle(int64_t t) {
  int64_t l = ((local(t) - 43200) % 86400 + 86400) % 86400;
  return l / 86400.f * 6.2831853f;
}
inline void spoke(float a, int r0, int r1, uint16_t c) {
  for (int r = r0; r <= r1; r++) px::put(RX + (int) lroundf(sinf(a) * r), RY - (int) lroundf(cosf(a) * r), c);
}
inline void view_times(int64_t now) {
  char b[48], c[16];
  px::fill(C_BG);
  header("SUN AND MOON", cur->date);
  const int ns = cur->ns;
  for (int y = RY - 50; y <= RY + 50; y++)
    for (int x = RX - 50; x <= RX + 50; x++) {
      int dx = x - RX, dy = y - RY, r2 = dx * dx + dy * dy;
      if (r2 > 50 * 50 || r2 < 30 * 30) continue;
      float a = atan2f((float) dx, (float) -dy);
      if (a < 0) a += 6.2831853f;
      int i = std::min(ns - 1, (int) (a / 6.2831853f * ns));
      const Sample &s = cur->s[i];
      if (r2 >= 38 * 38) px::put(x, y, s.sun < -17 ? px::hex(0x17233d) : sky_color(s.sun, 0.55f));
      else if (r2 <= 35 * 35)
        px::put(x, y, s.moon > 0 ? px::mix(px::hex(0x1c2436), C_MOON, 0.25f + 0.6f * cur->illum / 100.f) : px::hex(0x111a2a));
    }
  static const char *const marks[] = {"12", "18", "00", "06"};
  for (int q = 0; q < 4; q++) {
    float a = q * 1.5707963f;
    int x = RX + (int) lroundf(sinf(a) * 58), y = RY - (int) lroundf(cosf(a) * 57);
    px::text(x - 5, y - 3, marks[q], C_DIM);
  }
  for (int h = 0; h < 24; h++) spoke(h / 24.f * 6.2831853f, 51, h % 6 ? 52 : 53, C_FAINT);
  for (int i = 0; i < cur->ne; i++) {
    const Ev &e = cur->ev[i];
    bool moon = e.code[0] == 'M';
    spoke(dial_angle(e.t), moon ? 30 : 38, moon ? 35 : 50, i == sel_ev ? C_SEL : ev_color(e.code));
  }
  if (sel_ev >= 0) spoke(dial_angle(cur->ev[sel_ev].t), 26, 54, C_SEL);
  if (now) {
    float a = dial_angle(now);
    spoke(a, 17, 49, C_INK);
    px::disc(RX + (int) lroundf(sinf(a) * 44), RY - (int) lroundf(cosf(a) * 44), 2, C_INK);
  }
  moon_disc(RX, RY, 12, cur->phase, 1);
  for (int i = 0; i < cur->ne && i < 11; i++) {
    const Ev &e = cur->ev[i];
    int y = 24 + i * 13;
    if (i == sel_ev) px::rect(126, y - 3, 112, 13, C_RULE);
    px::rect(128, y + 1, 3, 5, ev_color(e.code));
    px::text(135, y, ev_name(e.code), i == sel_ev ? C_INK : C_DIM);
    hhmm(c, sizeof c, e.t);
    text_r(234, y, c, C_INK);
  }
  px::rect(0, 170, N, 70, C_PANEL);
  px::hline(0, 170, N, C_RULE);
  px::text(6, 177, cur->phase_name, C_INK);
  snprintf(b, sizeof b, "%d%% LIT", cur->illum);
  text_r(234, 177, b, C_MOON);
  const Ev *a = find_ev("AST"), *z = find_ev("ASTD");
  if (a && z && z->t > a->t) {
    int m = (int) ((z->t - a->t) / 60);
    snprintf(b, sizeof b, "DARK SKY %dH %02dM", m / 60, m % 60);
  } else snprintf(b, sizeof b, "NO FULL DARKNESS");
  px::text(6, 191, b, C_DIM);
  int moon_dark = 0;
  for (int i = 0; i < ns; i++) moon_dark += cur->s[i].sun <= -18 && cur->s[i].moon > 0;
  snprintf(b, sizeof b, "MOON UP IN THE DARK %dH %02dM", moon_dark * 15 / 60, moon_dark * 15 % 60);
  px::text(6, 204, b, C_DIM);
  age(c, sizeof c, now);
  snprintf(b, sizeof b, "OPEN-METEO  %s", c);
  px::text(6, 223, b, C_FAINT);
}

// ---- view: the coming nights --------------------------------------------------------------------------------
constexpr int NX = 46, NY = 34, NH = 26;
inline void night_card(int i) {
  const Night &g = cur->n[i];
  char b[48], c[8], d[8];
  const int Y = i < 4 ? NY + 4 * NH - 3 : 16;
  px::rect(0, Y, N, i < 4 ? N - Y : NY + 3 * NH - 3 - Y, C_PANEL);
  px::hline(0, i < 4 ? Y : NY + 3 * NH - 4, N, C_SEL);
  px::text(6, Y + 8, g.date, C_INK, 2);
  snprintf(b, sizeof b, "%d.%dH CLEAR AND DARK", g.clear / 60, g.clear % 60 / 6);
  text_r(234, Y + 12, b, g.clear >= 60 ? C_MINT : C_DIM);
  snprintf(b, sizeof b, "BEST  %s", g.best);
  px::text(6, Y + 31, b, C_INK);
  if (g.dark_b > g.dark_a) {
    hhmm(c, sizeof c, g.dark_a), hhmm(d, sizeof d, g.dark_b);
    snprintf(b, sizeof b, "DARK  %s - %s", c, d);
    px::text(6, Y + 44, b, C_DIM);
  }
  if (g.cloud >= 0) snprintf(b, sizeof b, "AVERAGE CLOUD IN THE DARK %d%%", g.cloud);
  else snprintf(b, sizeof b, "NO CLOUD FORECAST");
  px::text(6, Y + 57, b, C_DIM);
  snprintf(b, sizeof b, "MOON %d%%  %s", g.illum, phase_name(g.phase));
  px::text(6, Y + 70, b, C_DIM);
}
inline void view_nights(int64_t now) {
  char b[24];
  px::fill(C_BG);
  header("NIGHTS", "PORTLAND");
  static const char *const ticks[] = {"18", "00", "06"};
  for (int t = 0; t < 3; t++) {
    int x = NX + (2 + t * 12) * 4;
    px::text(x - 5, 21, ticks[t], C_DIM);
    px::vline(x - 1, 30, NH * cur->nn - 4, C_RULE);
  }
  for (int i = 0; i < cur->nn; i++) {
    const Night &g = cur->n[i];
    int y = NY + i * NH;
    if (i == sel_night) px::rect(0, y - 3, N, NH - 2, C_RULE);
    px::text(6, y + 5, g.date, i == 0 ? C_INK : C_DIM);
    for (int k = 0; k < 28 && g.bar[k]; k++) {
      char ch = g.bar[k];
      int x = NX + k * 4;
      uint16_t col;
      int c = ch >= 'a' ? ch - 'a' : ch - '0';
      if (ch == '-') col = px::hex(0x2a3552);
      else if (ch == '?') col = C_PANEL;
      else {
        col = c <= 3 ? px::hex(0x0d2246) : px::mix(px::hex(0x1b2a44), C_CLOUD, c / 9.f);
        if (ch >= 'a') col = px::mix(col, px::hex(0x8d96b0), 0.18f + 0.3f * g.illum / 100.f);
      }
      px::rect(x, y + 1, 3, 15, col);
      if (ch != '-' && ch != '?' && c <= 3) {
        uint32_t h = hash(i * 31 + k, 5);
        px::put(x + (h & 1) + (h & 2 ? 1 : 0), y + 3 + (h >> 4) % 11, px::hex(0xdfe6ff));
      }
    }
    snprintf(b, sizeof b, "%d.%dH", g.clear / 60, g.clear % 60 / 6);
    text_r(208, y + 5, b, g.clear >= 60 ? C_MINT : C_FAINT);
    moon_disc(225, y + 8, 5, g.phase, 1);
  }
  if (now && cur->nn) {
    int64_t at = now - (cur->n[0].start + 5 * 3600);  // the bars start at 17:00
    if (at >= 0 && at < 14 * 3600) {
      int x = NX + (int) (at * 112 / (14 * 3600));
      for (int y = NY - 2; y < NY + NH - 6; y += 2) px::put(x, y, C_INK);
    }
  }
  if (sel_night >= 0) { night_card(sel_night); return; }
  const int y = 222;
  px::rect(6, y, 6, 7, px::hex(0x0d2246));
  px::text(15, y, "CLEAR", C_DIM);
  px::rect(52, y, 6, 7, px::mix(px::hex(0x1b2a44), C_CLOUD, 0.8f));
  px::text(61, y, "CLOUD", C_DIM);
  px::rect(98, y, 6, 7, px::mix(px::hex(0x0d2246), px::hex(0x8d96b0), 0.4f));
  px::text(107, y, "MOON UP", C_DIM);
  px::rect(156, y, 6, 7, px::hex(0x2a3552));
  px::text(165, y, "TWILIGHT", C_DIM);
}

// ---- touch and frame ----------------------------------------------------------------------------------------
inline void touch(px::Event e, int64_t now) {
  if (e == px::NONE || e == px::HOLD) return;
  int x = px::event_x, y = px::event_y;
  dirty = true;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    view = (view + (e == px::SWIPE_LEFT ? 1 : NV - 1)) % NV;
    card = 0, sel_slot = sel_ev = sel_night = -1;
    return;
  }
  if (e != px::TAP || !cur) return;
  if (view == V_SKY) {
    if (card) { card = 0; return; }
    Look k = look_at(now);
    int mx = az_x(k.maz), my = el_y(k.moon);
    if (k.moon > -1 && abs(x - mx) < 18 && abs(y - my) < 18) card = 2;
    else if (y >= 16 && y < 172) card = 1;
  } else if (view == V_HOURS) {
    int i = (x - HX) * cur->ns / HW;
    sel_slot = (y >= 16 && y < 168 && x >= HX && i < cur->ns && i != sel_slot) ? i : -1;
  } else if (view == V_TIMES) {
    int i = (y - 21) / 13;
    sel_ev = (x >= 124 && y >= 21 && i < cur->ne && i < 11 && i != sel_ev) ? i : -1;
  } else {
    if (sel_night >= 0) { sel_night = -1; return; }
    int i = (y - NY + 3) / NH;
    sel_night = (y >= NY - 3 && i < cur->nn) ? i : -1;
  }
}

inline void frame(int64_t now) {
  if (!px::buf) return;
  touch(px::poll(), now);
  uint32_t ms = esphome::millis();
  if (view == V_SKY && ms - drawn_ms >= 2000) dirty = true;  // stars and clouds move slowly
  if (now / 60 != drawn_min) dirty = true;
  if (!dirty) return;
  dirty = false, drawn_ms = ms, drawn_min = now / 60;
  if (!cur && view != V_SKY) {
    px::fill(C_BG);
    header(view == V_HOURS ? "HOURS" : view == V_TIMES ? "SUN AND MOON" : "NIGHTS", "");
    px::text_center(120, 110, "WAITING FOR PC", C_DIM);
  } else switch (view) {
    case V_SKY: view_sky(now); break;
    case V_HOURS: view_hours(now); break;
    case V_TIMES: view_times(now); break;
    default: view_nights(now); break;
  }
  px::present();
}
}  // namespace nightwindow
