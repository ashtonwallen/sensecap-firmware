// A calm open-sea scene from a still camera, shared by fleet.h and windfarm.h: a sky that follows the real sun
// and cloud, and water in perspective whose swell is drawn from the real wave height, period and direction as
// slow broad bands (no shimmer: two wave trains, faded out before they get finer than the pixel rows), with
// fog by real visibility, a few slow whitecaps in a strong wind and drifting floes in sea ice.
// Include after pixels.h and seakit.h at 480x480.
#pragma once

#include "seakit.h"

namespace scn {

struct Env {
  float dl = 1, cloud = 0.2f, hs = 0.6f, period = 7, wave_rel = 2.6f, wind = 5, vis_km = 30;
  bool ice = false;
};
struct Cam {
  int hz = 232, y0 = 26, y1 = 384;  // horizon row, top of the sky, first row below the sea
  float h = 22, foc = 520;          // eye height in metres, focal length in pixels
};

inline int8_t SIN8[256];
inline bool sin_ready = false;
inline uint16_t c_top, c_hz, c_far, c_near, c_fog, c_hi, c_lo;

inline float fog_at(const Env &e, float z_m) { return 1.0f - expf(-3.0f * z_m / (std::max(0.2f, e.vis_km) * 1000.0f)); }
inline float row_z(const Cam &c, int y) { return c.foc * c.h / std::max(0.6f, (float) (y - c.hz)); }
inline int sea_y(const Cam &c, float z_m) { return c.hz + (int) lroundf(c.foc * c.h / z_m); }

inline void palette(const Env &e) {
  float d = e.dl, tw = sea::clampf(1 - fabsf(2 * d - 1), 0, 1), grey = sea::smooth(e.cloud * 1.15f);
  uint16_t top = px::mix(px::hex(0x060D1A), px::hex(0x2C6DB8), d), hz = px::mix(px::hex(0x14263D), px::hex(0xA9CFE8), d);
  hz = px::mix(hz, px::hex(0xE39A62), tw * 0.75f * (1 - grey));
  top = px::mix(top, px::hex(0x51527E), tw * 0.35f * (1 - grey));
  uint16_t g_top = px::mix(px::hex(0x0B1018), px::hex(0x8D98A4), d), g_hz = px::mix(px::hex(0x182028), px::hex(0xBAC2C9), d);
  c_top = px::mix(top, g_top, grey), c_hz = px::mix(hz, g_hz, grey);
  float haze = sea::clampf(1.2f - e.vis_km / 12.0f, 0, 1);  // thick weather takes the colour out of everything
  c_fog = px::mix(c_hz, px::mix(px::hex(0x1A2028), px::hex(0xC4CACF), d), haze);
  c_top = px::mix(c_top, c_fog, haze * 0.8f), c_hz = px::mix(c_hz, c_fog, haze);
  uint16_t deep = px::mix(px::hex(0x050F1B), px::mix(px::hex(0x0F4160), px::hex(0x35505C), grey), d);
  c_far = px::mix(deep, c_hz, 0.45f), c_near = deep;
  c_hi = px::mix(deep, c_hz, 0.80f), c_lo = px::mix(deep, 0x0000, 0.45f);
}

// Sky and still water into a background buffer (the moving swell is added each frame by swell()).
inline void backdrop(uint16_t *bg, const Cam &c, const Env &e) {
  palette(e);
  for (int y = c.y0; y <= c.hz; y++) {
    float t = (float) (y - c.y0) / (c.hz - c.y0);
    uint16_t col = px::mix(c_top, c_hz, t * t);
    for (int x = 0; x < 480; x++) bg[y * 480 + x] = col;
  }
  float night = (1 - sea::smooth(e.dl * 3)) * (1 - sea::smooth(e.cloud * 1.3f)) * sea::clampf(e.vis_km / 8.0f, 0, 1);
  if (night > 0.05f)
    for (int i = 0; i < 150; i++) {
      uint32_t h = sea::hash32(i * 7919u + 17);
      int x = h % 480, y = c.y0 + 3 + (h >> 9) % (c.hz - c.y0 - 14);
      float b = night * (0.25f + ((h >> 20) & 255) / 340.0f) * sea::clampf((c.hz - y) / 40.0f, 0.15f, 1);
      bg[y * 480 + x] = px::mix(bg[y * 480 + x], px::hex(0xE6ECFF), b);
    }
  for (int y = c.hz + 1; y < c.y1; y++) {
    float z = row_z(c, y), t = sea::smooth((float) (y - c.hz) / 70.0f);
    uint16_t col = px::mix(px::mix(c_far, c_near, t), c_fog, fog_at(e, z));
    for (int x = 0; x < 480; x++) bg[y * 480 + x] = col;
  }
}

// The moving swell, drawn over the still water already in px::buf. About 35 000 table lookups a frame.
// wrote, if given, gets 1 for each row the swell repainted end to end.
inline void swell(const Cam &c, const Env &e, uint32_t ms, uint8_t *wrote = nullptr) {
  if (!sin_ready) {
    for (int i = 0; i < 256; i++) SIN8[i] = (int8_t) lroundf(sinf(i * 6.2831853f / 256) * 127);
    sin_ready = true;
  }
  float T = sea::clampf(e.period, 3.5f, 16), lam[2] = {sea::clampf(1.56f * T * T, 28, 260), 0}, ang[2] = {e.wave_rel, e.wave_rel + 0.55f};
  lam[1] = lam[0] / 3.4f;
  float amp0 = sea::clampf(0.16f + 0.13f * e.hs, 0.14f, 0.60f) * (e.ice ? 0.35f : 1), secs = (float) (ms % 3600000u) / 1000.0f;
  for (int y = c.hz + 2; y < c.y1; y++) {
    float z = row_z(c, y), dzdy = z / (y - c.hz), fogk = 1 - fog_at(e, z);
    uint32_t ph[2], dx[2];
    int a[2];
    bool any = false;
    for (int k = 0; k < 2; k++) {
      float kk = 6.2831853f / lam[k], om = 6.2831853f / (T / (k ? 1.8f : 1)) * 0.55f;  // eased: calm, legible
      float per_row = fabsf(kk * cosf(ang[k]) * dzdy), per_px = fabsf(kk * sinf(ang[k]) * z / c.foc);
      float fade = sea::smooth((1.25f - per_row) / 0.9f) * sea::smooth((0.9f - per_px) / 0.6f) * fogk;
      a[k] = (int) (amp0 * (k ? 0.45f : 1) * fade * 256);
      any = any || a[k] > 6;
      float p0 = kk * (z * cosf(ang[k]) - 240.0f * z / c.foc * sinf(ang[k])) - om * secs;
      ph[k] = (uint32_t) (int64_t) (fmodf(p0, 6.2831853f * 64) / 6.2831853f * 65536.0f);
      dx[k] = (uint32_t) (int32_t) (kk * sinf(ang[k]) * z / c.foc / 6.2831853f * 65536.0f);
    }
    if (!any) continue;
    if (wrote) wrote[y] = 1;
    uint16_t *row = px::buf + y * 480, base = row[0], lut[8];
    for (int i = 0; i < 8; i++) {
      float s = (i - 3.5f) / 3.5f;
      lut[i] = s > 0 ? px::mix(base, c_hi, s * 0.85f) : px::mix(base, c_lo, -s * 0.85f);
    }
    uint32_t p0 = ph[0], p1 = ph[1];
    for (int x = 0; x < 480; x += 2, p0 += dx[0] * 2, p1 += dx[1] * 2) {  // the bands are broad: two pixels at a time
      int s = (SIN8[(p0 >> 8) & 255] * a[0] + SIN8[(p1 >> 8) & 255] * a[1]) >> 8;  // -127..127 times the amplitude
      row[x] = row[x + 1] = lut[std::max(0, std::min(7, (s + 128) >> 5))];
    }
  }
}

inline void ellipse(int cx, int cy, int rx, int ry, uint16_t col, int ymin, int ymax) {
  for (int dy = -ry; dy <= ry; dy++) {
    int y = cy + dy;
    if (y < ymin || y >= ymax) continue;
    int w = ry ? (int) (rx * sqrtf(1 - (float) (dy * dy) / (ry * ry + 0.5f))) : rx;
    px::rect(cx - w, y, w * 2 + 1, 1, col);
  }
}

// Whitecaps in a fresh wind (each lives a few seconds, fading in and out) and floes in sea ice.
inline void surface(const Cam &c, const Env &e, uint32_t ms) {
  if (e.ice) {
    uint16_t snow = px::mix(px::hex(0x1A222C), px::hex(0xEDF3F7), 0.25f + 0.75f * e.dl), shade = px::mix(snow, c_near, 0.55f);
    for (int i = 0; i < 46; i++) {
      uint32_t h = sea::hash32(i * 2654435761u + 99);
      float z = 60 * powf(1.085f, (float) i) + (h & 31), size = 14 + (h >> 5) % 46;
      float x_m = ((int) ((h >> 12) % 2000) - 1000) / 1000.0f * (z * 0.62f + 60) + sinf(ms / 90000.0f + i) * 6;
      int y = c.hz + (int) (c.foc * c.h / z), cx = 240 + (int) (x_m * c.foc / z);
      int rx = (int) (size * c.foc / z), ry = std::max(0, (int) (size * 0.5f * c.foc * c.h / (z * z)));
      if (rx < 1 || y >= c.y1) continue;
      float f = fog_at(e, z);
      ellipse(cx, y + 1 + ry / 3, rx, ry, px::mix(shade, c_fog, f), c.hz + 1, c.y1);
      ellipse(cx, y, rx, ry, px::mix(snow, c_fog, f), c.hz + 1, c.y1);
    }
    return;
  }
  int n = (int) sea::clampf((e.wind - 7.5f) * 5, 0, 60);
  for (int i = 0; i < n; i++) {
    uint32_t life = 5200 + (sea::hash32(i) & 2047), t = ms + sea::hash32(i + 500) % life, gen = t / life;
    float u = (float) (t % life) / life, a = sea::smooth(u * 4) * sea::smooth((1 - u) * 2.5f) * 0.75f;
    uint32_t h = sea::hash32(i * 977u + gen * 131u);
    float z = 70 * powf(40.0f, (h & 1023) / 1023.0f);
    int y = sea_y(c, z), w = std::max(1, (int) (5.0f * c.foc / z)), x = (h >> 10) % 480;
    if (y >= c.y1 || y <= c.hz + 1) continue;
    a *= 1 - fog_at(e, z);
    uint16_t cap = px::mix(px::hex(0x4A5560), px::hex(0xF4F8FA), e.dl);
    for (int r = -1; r <= 1; r++) {  // a soft lens of foam, not a hard dash
      int inset = r ? w / 3 + 1 : 0;
      if (y + r <= c.hz + 1 || y + r >= c.y1) continue;
      for (int k = inset; k < w - inset; k++)
        if (x + k < 480) px::buf[(y + r) * 480 + x + k] = px::mix(px::buf[(y + r) * 480 + x + k], cap, a * (r ? 0.35f : 0.7f));
    }
  }
}

}  // namespace scn
