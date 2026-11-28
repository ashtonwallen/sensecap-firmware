// Volcano: five volcanoes drawn from their reported status.
// Still camera on each: Kilauea across the caldera to Halema'uma'u with Mauna Loa behind; Mount St. Helens from
// the north, into the 1980 crater with its dome and glacier; Etna above the roofs of Catania; the Reykjanes lava
// field with its crater row and the steam of the power plant; and a stratovolcano for the most active volcano
// today. The drawing follows the report and no more: quiet is a thin steam wisp with visitors and animals about;
// unrest is a stronger gas plume and dust from small rockfalls; a paused eruption glows at the vent after dark;
// an eruption is fountains and a lava lake (Kilauea), a curtain of fire and fresh flows (Reykjanes), bursts and
// a flow down the flank (Etna) or an ash column leaning on the real wind, with lightning at the highest level.
// A little drum in the corner carries a tick for each earthquake of the last 24 hours. Real sun, moon, stars,
// cloud and snow.
// Strip: alert level and colour code (or the weekly report's word), earthquakes in 24 hours, the last eruption,
// gas or ash notes, wind, the newest update.
// Touch: tap or swipe sideways for the next / previous volcano; swipe up for the world map of volcanoes in the
// weekly report and at raised US alert levels; swipe up again for this volcano's recent history; swipe down
// goes back one view.
// Drawn at 240x240, shown at 2x (vista.h, pixels.h; no LVGL). Data from companion/sensecap/volcano.py through
// the set_volcano action, tab-separated lines:
//   sky  unix_time moon_phase report_week us_elevated weekly_count
//   wv   k name lat lon code
//   vo   id name kind lat lon sun_el sun_az moon_el moon_az month now_min temp_c wind_ms wdir cloud wcode snow
//        level erupt alert colour src quakes_24h quake_src last_text gas_text place
//   u1 / u2 / u3  id text     hi  id k text     qd  id v,v,...     al  id digits
#pragma once

#include "vista.h"

#include <new>

#pragma GCC push_options
#pragma GCC optimize("O2")

namespace volcano {
using namespace vista;
using vista::lerp;   // esphome has a lerp of its own

#include "volcano_map.h"

// ---- constants and state ---------------------------------------------------------------------------------
static const int SLICES = 19, NDAYS = 30, MAXDOT = 40;

struct Volc {
  std::string id, name, alert, colour, qsrc, last, gas, place, up[3], hist[4], al;
  char kind = 'A', src = 'N';
  float lat = 0, lon = 0, sun_el = NAN, sun_az = NAN, moon_el = NAN, moon_az = NAN, temp = NAN, wind = NAN, wdir = NAN,
        cloud = NAN, wcode = NAN, q24 = NAN, now_min = NAN;
  int month = 6, level = 0, erupt = 0;
  bool snow = false;
  int16_t qd[NDAYS];
  uint32_t rx = 0;
  Volc() {
    for (int i = 0; i < NDAYS; i++) qd[i] = NONE16;
  }
};
struct Dot {
  std::string name;
  float lat, lon;
  char code;
};
inline std::vector<Volc> volcs;
inline Dot *dots = nullptr;   // PSRAM
inline int n_dots = 0;
inline std::string sel_id = "kilauea", week;
inline float us_elevated = NAN, weekly_count = NAN;
inline uint32_t rx_ms = 0, last_ms = 0, frame_no = 0;
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0, view = 0;   // 0 the volcano, 1 world map, 2 history

struct Look {
  Light L;
  char kind = 'K';
  float head = 235, wind = 3, cross = 0.3f, cover = 0.2f, temp = 10, q24 = 0, now_min = 720;
  int level = 0, erupt = 0, month = 6, precip = 0, hz = 78;
  bool snow = false, quiet = true;
  int hzr = 200, hzg = 210, hzb = 225;
};
inline Look look;
inline uint16_t *scene = nullptr, *back = nullptr, *mapbg = nullptr;
inline int16_t far_y[W], main_y[W], near_y[W];
inline int part = 0;
inline bool restart = true, map_dirty = true;
inline float t_s = 0, cloud_x = 0;
inline bool ready = false, built = false;   // buffers allocated; a whole scene drawn
inline bool ensure();

inline Volc *selected() {
  for (auto &v : volcs)
    if (v.id == sel_id) return &v;
  return volcs.empty() ? nullptr : &volcs[0];
}
inline uint32_t level_hex(int level) { return level >= 3 ? 0xF0584A : level == 2 ? 0xF59A3A : level == 1 ? 0xF2D24A : 0x5CC46A; }
inline uint32_t code_hex(char c) {
  return c == 'R' ? 0xF0584A : c == 'O' ? 0xF59A3A : c == 'Y' ? 0xF2D24A : c == 'G' ? 0x5CC46A : c == 'E' ? 0xFF7A4A : 0xD8C870;
}

// ---- look from the readings ----------------------------------------------------------------------------------
inline void update_look() {
  Volc *p = selected();
  Look &K = look;
  Light &L = K.L;
  K.kind = p ? p->kind : 'K';
  K.head = K.kind == 'K' ? 235 : K.kind == 'H' ? 165 : K.kind == 'E' ? 350 : K.kind == 'R' ? 40 : 0;
  K.hz = K.kind == 'K' ? 78 : K.kind == 'H' ? 96 : K.kind == 'E' ? 122 : K.kind == 'R' ? 96 : 112;
  L.sun_el = p ? nz(p->sun_el, 30) : 30, L.sun_az = p ? nz(p->sun_az, 200) : 200;
  L.moon_el = p ? nz(p->moon_el, -20) : -20, L.moon_az = p ? nz(p->moon_az, 0) : 0;
  if (!p) clock_sun(L, clock_ok, clock_h, clock_m);
  K.month = p ? p->month : 6;
  K.cover = L.cover = p ? clampf(nz(p->cloud, 20) / 100, 0, 1) : 0.2f;
  K.temp = p ? nz(p->temp, 10) : 10;
  K.snow = p && p->snow;
  K.level = p ? p->level : 0, K.erupt = p ? p->erupt : 0;
  K.quiet = K.level == 0 && K.erupt == 0;
  K.q24 = p ? nz(p->q24, 0) : 0, K.now_min = p ? nz(p->now_min, 720) : 720;
  int code = p ? (int) nz(p->wcode, 0) : 0;
  bool snowing = (code >= 71 && code <= 77) || code == 85 || code == 86;
  K.precip = snowing ? 2 : 0;
  K.wind = p ? nz(p->wind, 3) : 3;
  float wdir = p ? nz(p->wdir, 270) : 270;
  K.cross = -sinf((wdir - K.head) * DEG) * clampf(K.wind / 8.0f, 0.12f, 1.4f);
  set_light(L);
  float fl = 0.9f * L.l + 0.05f;
  K.hzr = (int) lerp(L.hr, 206 * fl, 0.4f), K.hzg = (int) lerp(L.hg, 214 * fl, 0.4f), K.hzb = (int) lerp(L.hb, 228 * fl, 0.4f);
}

// ---- profiles ----------------------------------------------------------------------------------------------------
inline float bump(float x, float c, float w, float h) {
  float d = (x - c) / w;
  return h * expf(-d * d);
}
static const int16_t HELENS[][2] = {{0, 93}, {28, 85}, {58, 69}, {82, 53}, {91, 47}, {100, 50}, {112, 55}, {124, 57},
                                    {138, 54}, {149, 49}, {158, 54}, {180, 70}, {210, 85}, {240, 93}};
inline float helens_y(float x) {
  int n = sizeof(HELENS) / sizeof(HELENS[0]), i = 0;
  while (i < n - 2 && x > HELENS[i + 1][0]) i++;
  float t = clampf((x - HELENS[i][0]) / (float) (HELENS[i + 1][0] - HELENS[i][0]), 0, 1);
  return lerp(HELENS[i][1], HELENS[i + 1][1], t);
}
// Kilauea: the pit of Halema'uma'u, seen from the caldera rim
static const float KCX = 116, KCY = 116, KRX = 66, KRY = 14;
inline int k_zone(int x, int y) {   // 0 outside, 1 far wall, 2 floor, 3 near wall in shadow
  float ex = (x - KCX) / KRX, ey = (y - KCY) / KRY;
  if (ex * ex + ey * ey > 1) return 0;
  float fx = (x - KCX) / (KRX - 5), fy = (y - (KCY + 4.5f)) / (KRY - 5.5f);
  if (fx * fx + fy * fy <= 1) return 2;
  return y < KCY + 4 ? 1 : 3;
}
inline void set_profiles() {
  char k = look.kind;
  int hz = look.hz;
  for (int x = 0; x < W; x++) {
    float far = 0, mn = 0, nr = 152;
    if (k == 'K') {
      far = 5 + 16 * expf(-powf(fabsf(x - 176) / 135.0f, 2.2f)) + 0.8f * fbm1(x * 0.05f, 3, 2);   // Mauna Loa
      mn = -6 - 1.5f * fbm1(x * 0.09f, 4, 2);                                                       // the far caldera wall
      nr = 152 + 5 * fbm1(x * 0.035f, 5, 3) - bump(x, 205, 40, 5);
    } else if (k == 'H') {
      far = 3 + bump(x, 214, 15, 16) + 2 * fbm1(x * 0.07f, 6, 2);   // Mount Adams beyond
      mn = hz - helens_y(x) + 1.5f * (fbm1(x * 0.2f, 7, 2) - 0.5f);
      nr = 150 + 6 * fbm1(x * 0.03f, 8, 3);
    } else if (k == 'E') {
      mn = 70 * expf(-powf(fabsf(x - 128) / 92.0f, 1.65f)) + bump(x, 116, 4, 2.5f) + bump(x, 124, 4, 4) + bump(x, 134, 4.5f, 6) + 1.2f * fbm1(x * 0.15f, 9, 2);
      far = 0;
      // the roofs of Catania
      int blk = x / 9;
      nr = 150 - (int) (hash2(blk, 31) % 14) - (hash2(blk, 32) % 5 == 0 ? 8 : 0);
      float dome = 18 * sqrtf(std::max(0.0f, 1 - (x - 70) * (x - 70) / 196.0f));   // the cathedral's dome
      if (dome > 0) nr = std::min(nr, 148 - dome);
      if (x >= 68 && x <= 71) nr = std::min(nr, 148 - 25.0f);
      if (x >= 176 && x <= 183) nr = std::min(nr, 118.0f);                          // a bell tower
    } else if (k == 'R') {
      float r = 1 - fabsf(2 * fbm1(x * 0.03f + 2.2f, 10, 3) - 1);
      far = 5 + 10 * r;
      mn = 1.5f * fbm1(x * 0.06f, 11, 2) + bump(x, 198, 22, 14);   // the lava plain and Thorbjorn
      static const int CONES[] = {84, 99, 112, 126, 141, 156};
      for (int c = 0; c < 6; c++) mn = std::max(mn, bump(x, CONES[c], 4.5f, 3.5f + (c * 37 % 4)));
      nr = 156 + 5 * fbm1(x * 0.05f, 12, 3);
    } else {
      far = 4 + 7 * fbm1(x * 0.04f, 13, 3);
      float u = std::max(0.0f, 1 - fabsf(x - 120) / 118.0f);
      mn = std::min(64 * powf(u, 1.6f), 60.0f + 1.5f * fbm1(x * 0.4f, 14, 2));   // a cone with its top taken off
      mn += 1.2f * (fbm1(x * 0.12f, 15, 2) - 0.5f);
      nr = 152 + 5 * fbm1(x * 0.04f, 16, 3);
    }
    far_y[x] = (int16_t) (hz - far), main_y[x] = (int16_t) (hz - mn), near_y[x] = (int16_t) nr;
  }
}
// where the action is: the main vent of each scene
inline void vent_xy(float &x, float &y) {
  switch (look.kind) {
    case 'K': x = 104, y = 114; break;
    case 'H': x = 121, y = 74; break;
    case 'E': x = 134, y = main_y[134] + 1; break;
    case 'R': x = 120, y = main_y[120]; break;
    default: x = 120, y = main_y[120] + 1;
  }
}

inline float cloud_cov(int x, int y) {
  float n = fbm2((x + cloud_x) * 0.022f, y * 0.06f, 41, 3);
  float thr = 1.02f - look.cover * 0.72f;
  return smooth(thr - 0.08f, thr + 0.10f, n + 0.12f * (float) (look.hz - y) / look.hz);
}
inline void mix_rgb(float &r, float &g, float &b, const Light &L, uint32_t hex, float k) {
  float r2, g2, b2;
  lit_rgb(L, hex, 1, r2, g2, b2);
  r = lerp(r, r2, k), g = lerp(g, g2, k), b = lerp(b, b2, k);
}
inline void ground_rgb(int x, int y, float &r, float &g, float &b) {
  const Light &L = look.L;
  char k = look.kind;
  int hz = look.hz;
  bool erupting = look.erupt == 1;
  float n = noise2(x * 0.11f, y * 0.35f, 51), haze = 0;
  if (k == 'K') {
    if (y < 96 + (int) (1.5f * noise1(x * 0.1f, 52))) {   // the far caldera wall: cliffs with talus
      lit_rgb(L, 0x8A7A66, 0.8f + 0.3f * noise2(x * 0.6f, y * 0.15f, 53), r, g, b);
      haze = 0.25f;
    } else {
      int z = k_zone(x, y);
      if (z == 1) lit_rgb(L, 0x7A6A5A, 0.7f + 0.4f * noise2(x * 0.7f, y * 0.2f, 54) - 0.03f * (y - (KCY - KRY)), r, g, b);
      else if (z == 3) lit_rgb(L, 0x2A2420, 1, r, g, b);
      else if (z == 2) {
        lit_rgb(L, 0x26221F, 0.8f + 0.5f * noise2(x * 0.2f, y * 0.6f, 55), r, g, b);   // black lava
        if (erupting) {   // a lava lake: bright seams between dark plates
          float seam = fabsf(noise2(x * 0.16f + t_s * 0.01f, y * 0.5f, 56) - 0.5f);
          if (seam < 0.05f) r = 255, g = 150 + 80 * (1 - seam / 0.05f), b = 40;
          else if (seam < 0.11f) r = 190, g = 60, b = 20;
        }
      } else lit_rgb(L, 0x4A4038, 0.85f + 0.3f * n, r, g, b);   // the caldera floor: old flows
    }
  } else if (k == 'H') {
    float ry = helens_y(x);
    bool inside = x > 92 && x < 150 && y < 91 + 5 * powf((x - 121) / 29.0f, 2);
    if (y >= hz - 4 + (int) (2 * noise1(x * 0.07f, 57))) {   // the pumice plain, Spirit Lake to the left
      lit_rgb(L, look.snow ? 0xE4EAF2 : 0x9A9080, 0.9f + 0.2f * n, r, g, b);
      float ex = (x - 44) / 36.0f, ey = (y - 116) / 4.5f;
      if (ex * ex + ey * ey < 1) lit_rgb(L, look.snow ? 0xD0DCEA : 0x4A6E9A, 1, r, g, b);
      haze = 0.12f;
    } else {
      float gully = noise2(x * 0.45f, (y - ry) * 0.08f, 58);
      lit_rgb(L, inside ? 0x5E5952 : 0x8C857A, (inside ? 0.62f + 0.012f * (y - ry) : 0.78f) + 0.4f * gully, r, g, b);
      float snow = look.snow ? 0.85f : (look.month >= 11 || look.month <= 6 ? 0.5f : 0.15f);
      if (gully > 1 - snow * (inside ? 0.6f : 1) && y < hz - 8 - (look.snow ? -8 : 14 * (1 - snow))) mix_rgb(r, g, b, L, 0xECF0F6, 0.9f);
      if (inside) {
        float dx = (x - 121) / 14.0f, dy = (y - 82) / 8.0f;
        if (dx * dx + dy * dy < 1 && y <= 86) lit_rgb(L, 0x45403C, 0.8f + 0.4f * noise2(x * 0.5f, y * 0.5f, 59), r, g, b);   // the dome
        else if (y > 80 + 3 * fabsf(dx) - 2 * noise1(x * 0.3f, 69)) mix_rgb(r, g, b, L, 0xE8EEF4, 0.85f);                   // Crater Glacier
      }
      haze = 0.18f;
    }
  } else if (k == 'E') {
    float my = main_y[x];
    float up = (hz - y) / 70.0f;   // 0 at the foot, 1 at the top
    lit_rgb(L, up > 0.55f + 0.1f * n ? 0x4A4440 : up > 0.25f + 0.1f * n ? 0x4E5A48 : 0x56624E, 0.78f + 0.36f * noise2(x * 0.22f + (x - 128) * 0.002f * y, y * 0.05f, 60), r, g, b);
    if (look.snow && y < 74 + 5 * noise1(x * 0.12f, 61) + fabsf(x - 128) * 0.05f) mix_rgb(r, g, b, L, 0xEEF2F8, 0.9f);
    if (y > hz - 3) lit_rgb(L, 0x3E4A3C, 0.9f, r, g, b);
    if (y >= hz + 4) {   // the plain between the mountain and the city: orchards, villages
      lit_rgb(L, 0x4A563E, 0.8f + 0.3f * n, r, g, b);
      if (L.dark > 0.4f && hash2(x, y) % 37 == 0) r = 255 * L.dark, g = 200 * L.dark, b = 110 * L.dark;
    }
    haze = y < hz + 4 ? 0.34f : 0.14f;
    (void) my;
  } else if (k == 'R') {
    float moss = noise2(x * 0.13f, y * 0.7f, 62) * 0.6f + noise2(x * 0.04f, y * 0.2f, 74) * 0.4f;
    lit_rgb(L, 0x2C2D30, 0.8f + 0.4f * n, r, g, b);
    if (moss > 0.5f) mix_rgb(r, g, b, L, look.month >= 11 || look.month <= 3 ? 0x6A6650 : 0x66744A, clampf((moss - 0.5f) * 5, 0, 0.6f));
    if (look.snow && noise2(x * 0.1f, y * 0.4f, 63) > 0.42f) mix_rgb(r, g, b, L, 0xE8EEF4, 0.85f);
    if (erupting) {   // fresh lava spreading from the fissure toward us
      float tongue = noise2(x * 0.035f, y * 0.06f, 64) + 0.5f - fabsf(x - 122) / 90.0f - (y - hz) / 70.0f;
      if (y > hz + 1 && y < hz + 46 && tongue > 0.62f) {
        float seam = fabsf(noise2(x * 0.2f, y * 0.5f + t_s * 0.01f, 65) - 0.5f);
        if (seam < 0.07f || tongue < 0.66f) r = 255, g = 140 + 90 * (seam < 0.03f), b = 30;
        else if (seam < 0.14f) r = 170, g = 50, b = 18;
        else r = 26, g = 22, b = 22;
      }
    }
    haze = clampf((float) (128 - y) / 60, 0, 0.3f);
  } else {
    float up = (hz - y) / 64.0f + 0.12f * (noise1(x * 0.09f, 66) - 0.5f);   // 0 at the foot, 1 at the top
    float gully = noise2(x * 0.3f, (y - main_y[x]) * 0.06f, 68);
    lit_rgb(L, up > 0.5f ? 0x5A524C : up > 0.22f ? 0x465640 : 0x34503A, 0.78f + 0.36f * gully, r, g, b);
    bool cap = look.snow || fabsf(selected() ? selected()->lat : 0) > 45;
    if (cap && up > (look.snow ? 0.3f : 0.62f) + 0.25f * (gully - 0.5f)) mix_rgb(r, g, b, L, 0xEEF2F8, 0.9f);
    if (y >= hz) lit_rgb(L, look.snow ? 0xDCE4EE : 0x3E5A3A, 0.85f + 0.25f * n, r, g, b);
    haze = y < hz ? 0.22f : 0.08f;
  }
  r = lerp(r, look.hzr, haze), g = lerp(g, look.hzg, haze), b = lerp(b, look.hzb, haze);
}
inline void far_rows(int ya, int yb) {
  const Light &L = look.L;
  float fl = 0.9f * L.l + 0.05f;
  char k = look.kind;
  static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  for (int y = ya; y < yb; y++)
    for (int x = 0; x < W; x++) {
      float r, g, b;
      if (y >= near_y[x]) {   // the ground we stand on (Etna: the city's walls and roofs)
        float n = noise2(x * 0.09f, y * 0.3f, 71);
        if (k == 'E') {
          bool roof = y < near_y[x] + 3;
          int blk = x / 9;
          static const uint32_t WALL[] = {0xD8C8A0, 0xC8A888, 0xE0D4B8, 0xB89878, 0xD0B890};
          lit_rgb(L, roof ? 0xA85A3A : WALL[hash2(blk, 33) % 5], roof ? 0.9f : 0.82f - 0.004f * (y - near_y[x]), r, g, b);
          if ((x >= 56 && x <= 84 && y < 150) || (x >= 176 && x <= 183)) lit_rgb(L, 0x9A8E82, x < 70 || x < 180 ? 1.0f : 0.8f, r, g, b);   // stone
          if (!roof && (x % 9) % 3 == 1 && (y - near_y[x]) % 6 == 4) {   // windows, lit after dark
            bool on = L.dark > 0.35f && hash2(x, y) % 3 != 0;
            if (on) r = 255, g = 206, b = 120;
            else lit_rgb(L, 0x3A3A44, 1, r, g, b);
          }
        } else {
          uint32_t base = look.snow ? 0xE6ECF4 : k == 'K' ? 0x4A5A3A : k == 'H' ? 0x7A8458 : k == 'R' ? 0x34363A : 0x2E4A30;
          lit_rgb(L, base, 0.84f + 0.26f * n - 0.006f * (y - near_y[x]), r, g, b);
          if (k == 'R' && !look.snow && noise2(x * 0.12f, y * 0.5f, 72) > 0.52f) mix_rgb(r, g, b, L, 0x6A7A4C, 0.55f);
          if (k == 'H' && !look.snow && look.month >= 6 && look.month <= 8 && hash2(x, y) % 23 == 0)
            lit_rgb(L, hash2(x, y) & 64 ? 0x8A6AD0 : 0xE0503A, 1, r, g, b);   // lupine and paintbrush
          if (k == 'K' && hash2(x, y) % 173 == 0 && y > near_y[x] + 2) lit_rgb(L, 0xD03A3A, 1, r, g, b);   // ohia in flower
        }
      } else if (y >= main_y[x]) {
        ground_rgb(x, y, r, g, b);
      } else if (y >= far_y[x]) {
        lit_rgb(L, 0x6A7C98, 1, r, g, b);
        if (k == 'H' || (k == 'K' && look.temp < 2 && y < far_y[176] + 5)) {
          if (y < far_y[x] + 9 + 3 * noise1(x * 0.3f, 73) && x > 190) mix_rgb(r, g, b, L, 0xEEF2F8, 0.8f);
        }
        r = lerp(r, look.hzr, 0.5f), g = lerp(g, look.hzg, 0.5f), b = lerp(b, look.hzb, 0.5f);
      } else {
        float t = clampf((float) y / (look.hz + 4), 0, 1);
        t = t * t * (3 - 2 * t);
        r = lerp(L.zr, L.hr, t), g = lerp(L.zg, L.hg, t), b = lerp(L.zb, L.hb, t);
        float c = look.cover > 0.04f ? cloud_cov(x, y) : 0;
        if (c > 0.01f) {
          float shade = 0.80f + 0.2f * noise2((x + cloud_x) * 0.05f, y * 0.11f, 7) - 0.16f * look.cover;
          float cr = lerp(238, 250, L.warm) * fl * shade, cg = lerp(240, 206, L.warm) * fl * shade, cb = lerp(244, 186, L.warm) * fl * shade;
          r = lerp(r, cr, c * 0.9f), g = lerp(g, cg, c * 0.9f), b = lerp(b, cb, c * 0.9f);
        }
        float dz = (BAYER[y & 3][x & 3] - 7.5f) / 16;
        r += dz * 8, g += dz * 4, b += dz * 8;
      }
      px::buf[y * W + x] = rgbi((int) r, (int) g, (int) b);
    }
}

// ---- small things drawn once into the scene ----------------------------------------------------------------------
inline void person(int x, int y, uint32_t coat) {
  const Light &L = look.L;
  px::vline(x, y - 5, 4, lit(L, coat)), px::put(x, y - 6, lit(L, 0xD8B090)), px::put(x, y - 1, lit(L, 0x22262C));
}
inline void beast(int x, int y, uint32_t hex, int size, bool neck_up) {   // elk, sheep, nene: a body, legs, a head
  const Light &L = look.L;
  uint16_t c = lit(L, hex);
  px::rect(x, y - size - 1, size * 2 + 1, size, c);
  px::put(x, y - 1, c), px::put(x + size * 2, y - 1, c);
  if (neck_up) px::vline(x + size * 2 + 1, y - size - 3, 3, c), px::put(x + size * 2 + 2, y - size - 3, c);
  else px::put(x + size * 2 + 1, y - size, c), px::put(x + size * 2 + 2, y - size + 1, c);
}
inline void spruce(int x, int base, int h) {
  const Light &L = look.L;
  for (int j = 0; j < h; j++) {
    int half = j / 3 + (j % 3 == 2);
    px::hline(x - half, base - h + j, half * 2 + 1, lit(L, look.snow && j % 3 == 0 ? 0xDCE6F0 : 0x16301E));
  }
}
// The seismograph drum: three lines of eight hours, a tick for each earthquake of the last 24 hours.
inline void draw_drum() {
  const int X = 4, Y = SH - 31, DW = 54, DH = 27;
  px::rect(X, Y, DW, DH, px::hex(0x10161C));
  px::rect(X + 1, Y + 1, DW - 2, DH - 2, px::hex(0xE8E4D4));
  uint16_t ink = px::hex(0x2A2A30), red = px::hex(0xC03A2A);
  int n = (int) std::min(look.q24, 400.0f);
  float now_h = look.now_min / 60.0f;
  int cur_row = 2, cur_x = (int) (fmodf(now_h, 8.0f) / 8 * (DW - 6));
  for (int row = 0; row < 3; row++) {
    int y = Y + 6 + row * 8;
    int upto = row < cur_row ? DW - 6 : cur_x;
    px::hline(X + 3, y, upto, ink);
  }
  for (int q = 0; q < n; q++) {   // quakes placed across the 24 hours the drum holds
    float h = hashf(q, 201 + (int) (look.q24)) * 24.0f;   // hours ago
    float pos = (16 + fmodf(now_h, 8.0f)) - h;             // hours from the drum's start
    if (pos < 0) continue;
    int row = (int) (pos / 8), x = X + 3 + (int) (fmodf(pos, 8.0f) / 8 * (DW - 6));
    int amp = 1 + (int) (hash2(q, 202) % 3) + (hash2(q, 203) % 9 == 0 ? 2 : 0);
    px::vline(x, Y + 6 + row * 8 - amp, amp * 2 + 1, ink);
  }
  px::rect(X + 3 + cur_x, Y + 6 + cur_row * 8 - 1, 2, 3, red);   // the pen
}
inline void finish_scene() {
  const Light &L = look.L;
  uint16_t *save = px::buf;
  px::buf = back;
  char k = look.kind;
  int sx, sy;
  auto sky_limit = [&](int x) { return x >= 0 && x < W ? std::min<int>(std::min(far_y[x], main_y[x]), near_y[x]) : SH; };
  float veil = look.erupt == 1 ? 0.35f + 0.2f * (look.level >= 3) : 0;
  if (!L.night) {
    if (L.sun_el > -3 && sky_xy(L.sun_el, L.sun_az, look.head, 150, look.hz, sx, sy)) draw_sun(L, sx, sy, veil, sky_limit(sx));
  } else {
    draw_stars(L, look.hz - 6);
  }
  if (L.moon_el > 0 && sky_xy(L.moon_el, L.moon_az, look.head, 150, look.hz, sx, sy)) draw_moon(L, sx, sy, veil, sky_limit(sx));
  bool calm = look.erupt != 1 && look.level <= 1;
  if (k == 'K') {
    // the overlook: a rail, visitors when things are calm, nene on the rim
    int rx0 = 166, ry = near_y[190] - 1;
    for (int x = rx0; x < 226; x++) px::put(x, ry - 6 + (x - rx0) / 30, lit(L, 0x3A3028));
    for (int x = rx0; x < 226; x += 10) px::vline(x, ry - 6 + (x - rx0) / 30, 7, lit(L, 0x3A3028));
    if (calm && !L.night) person(180, ry + 1, 0xC8562A), person(186, ry + 1, 0x2E5A8E), person(206, ry + 2, 0xE0C040);
    if (look.quiet) beast(40, near_y[40] + 6, 0x6A5A48, 2, true), beast(52, near_y[52] + 8, 0x6A5A48, 2, false);
    for (int i = 0; i < 16; i++) {   // ohia scrub along the rim
      int x = hash2(i, 81) % W, y = near_y[x] + 1;
      px::disc(x, y - 2, 2 + (int) (hash2(i, 82) % 2), lit(L, 0x2A4A30));
      if (hash2(i, 83) & 1) px::put(x, y - 3, lit(L, 0xD03A3A));
    }
  } else if (k == 'H') {
    // Johnston Ridge: logs still lying where the blast left them, elk on the pumice plain
    for (int i = 0; i < 12; i++) {
      int x = 10 + (int) (hash2(i, 84) % 220), y = near_y[x] + 4 + (int) (hash2(i, 85) % 26);
      px::hline(x, y, 6 + (int) (hash2(i, 86) % 8), lit(L, look.snow ? 0xB8C0C8 : 0xA8A49A));
    }
    if (look.quiet) beast(70, 138, 0x7A5A3A, 3, true), beast(92, 140, 0x7A5A3A, 3, false), beast(60, 141, 0x8A6A46, 2, false);
    if (calm && !L.night) person(196, near_y[196] + 1, 0xC8562A), person(202, near_y[202] + 1, 0x4E7A46);
  } else if (k == 'E') {
    // a cross on the dome, aerials on the roofs, a palm
    px::vline(70, near_y[70] - 4, 4, lit(L, 0x3A3A40)), px::hline(69, near_y[70] - 3, 3, lit(L, 0x3A3A40));
    for (int i = 0; i < 9; i++) {
      int x = 10 + (int) (hash2(i, 87) % 220);
      px::vline(x, near_y[x] - 5, 5, lit(L, 0x2A2A30)), px::hline(x - 1, near_y[x] - 5, 3, lit(L, 0x2A2A30));
    }
    px::vline(222, near_y[222] - 14, 14, lit(L, 0x4A3A2A));
    for (int a = 0; a < 7; a++) px::line(222, near_y[222] - 14, 222 + (int) (cosf(a * 0.9f) * 7), near_y[222] - 14 - (int) (sinf(a * 0.9f) * 4) + 2, lit(L, 0x2E5A34));
  } else if (k == 'R') {
    // the power plant at the left with its pipes; walkers on the old lava when it is quiet; sheep in summer
    int bx = 28, by = main_y[30] + 1;
    px::rect(bx, by - 5, 14, 5, lit(L, 0xB8BCC0)), px::rect(bx + 15, by - 3, 8, 3, lit(L, 0x9AA0A6)), px::vline(bx + 4, by - 9, 4, lit(L, 0x8A9096));
    if (L.dark > 0.4f) px::put(bx + 2, by - 3, px::hex(0xFFD070)), px::put(bx + 8, by - 3, px::hex(0xFFD070));
    if (look.quiet && !L.night) person(150, 148, 0xE0C040), person(156, 149, 0xC8562A), person(170, 151, 0x2E5A8E);
    if (look.quiet && look.month >= 5 && look.month <= 9) beast(60, near_y[60] + 8, 0xE8E4D8, 2, false), beast(74, near_y[74] + 10, 0xE8E4D8, 2, false);
  } else {
    for (int i = 0; i < 40; i++) {
      int x = (int) (hash2(i, 88) % W);
      spruce(x, near_y[x] + 4 + (int) (hash2(i, 89) % 20), 9 + (int) (hash2(i, 90) % 12));
    }
  }
  // lava that stays put: Etna's flow down the flank, the glow in a vent
  if (look.erupt == 1 && k == 'E') {
    static const int16_t FLOW[][2] = {{134, 47}, {138, 56}, {146, 64}, {150, 73}, {158, 82}, {160, 92}};
    for (int i = 0; i < 5; i++) {
      px::line(FLOW[i][0], FLOW[i][1], FLOW[i + 1][0], FLOW[i + 1][1], px::hex(0xFF8A2A));
      px::line(FLOW[i][0] + 1, FLOW[i][1], FLOW[i + 1][0] + 1, FLOW[i + 1][1], px::hex(i < 3 ? 0xFFC060 : 0xE0501E));
      if (L.dark > 0.3f) glow(FLOW[i + 1][0], FLOW[i + 1][1], 7, 120, 40, 8);
    }
  }
  draw_drum();
  px::buf = save;
}
inline void scene_step() {
  if (restart) part = 0, restart = false;
  if (part == 0) set_profiles();
  uint16_t *save = px::buf;
  px::buf = back;
  if (part < SLICES) far_rows(part * SH / SLICES, (part + 1) * SH / SLICES);
  px::buf = save;
  if (part == SLICES) {
    finish_scene();
    std::swap(scene, back);
    built = true;
  }
  part = (part + 1) % (SLICES + 1);
}
inline void build_now() {
  if (!ready) return;
  restart = false, part = 0;
  for (int i = 0; i < SLICES + 1; i++) scene_step();
}

// ---- what moves ----------------------------------------------------------------------------------------------------------
// A rising chain of puffs: steam, gas or ash. shade 0 white .. 1 dark ash; under: lit orange from below (0..1).
inline void plume(float x0, float y0, float h, float wide, float shade, float alpha, float rate, int seed, float under) {
  const Light &L = look.L;
  static const int NP = 24;
  float phase = t_s * rate * NP;
  int id0 = (int) floorf(phase);
  float s0 = phase - id0;
  float want = h;
  h = std::min(h, y0 - 7);
  float spread = want / std::max(8.0f, h);   // what it cannot climb, it travels
  float lean = look.cross + (spread > 1.2f && fabsf(look.cross) < 0.25f ? (look.cross < 0 ? -0.25f : 0.25f) : 0);
  for (int k = NP - 1; k >= 0; k--) {
    float s = (k + s0) / NP;
    int id = id0 - k;
    float rise = 1 - (1 - s) * (1 - s);
    float y = y0 - h * rise;
    float x = x0 + lean * want * 1.0f * s * s * (spread > 1 ? 1.5f : 1) + sinf(s * 7 + id * 1.7f) * h * 0.03f + (hashf(id, seed) - 0.5f) * wide * s;
    float rad = std::max(1.3f, (1.5f + wide * 0.5f * (0.25f + s)) * (0.85f + 0.3f * hashf(id, seed + 1)));
    float a = std::min(1.0f, s * 8) * (1 - smooth(0.6f, 1.0f, s)) * alpha;
    float tone = 1 - 0.12f * hashf(id, seed + 2);
    float v = lerp(236, 78, shade) * tone * (0.25f + 0.75f * L.l);
    float r = v * (shade > 0.5f ? 1.0f : 0.98f), g = v * 0.98f, b = v * (shade > 0.5f ? 0.96f : 1.04f);
    if (under > 0) {
      float u = (1 - s) * (1 - s) * under * (0.35f + 0.65f * L.dark);
      r += 230 * u, g += 96 * u, b += 20 * u;
    }
    if (y < 1) continue;
    puff(x, y, rad, (int) r, (int) g, (int) b, a);
  }
}
// Lava thrown from a vent: each drop rides its own arc over and over. No stored particles.
inline void fountain(float x0, float y0, float h, float spread, int n, int seed, float gate = 1) {
  for (int k = 0; k < n; k++) {
    float T = 1.5f + 1.2f * hashf(k, seed);
    float u = fmodf(t_s / T + hashf(k, seed + 1), 1.0f);
    int cyc = (int) (t_s / T + hashf(k, seed + 1));
    float hk = h * (0.45f + 0.55f * hashf(k + cyc * 7, seed + 2)) * gate;
    if (hk < 1) continue;
    float x = x0 + (hashf(k + cyc * 3, seed + 3) - 0.5f) * spread * u * 2, y = y0 - 4 * hk * u * (1 - u);
    int g = (int) lerp(230, 70, u), b = (int) lerp(110, 10, u * 1.5f);
    px::put((int) x, (int) y, rgbi(255, g, b < 0 ? 0 : b));
    if (u < 0.5f) px::put((int) x, (int) y + 1, rgbi(255, g, 30));
  }
  for (int j = 0; j < (int) (h * 0.5f * gate); j++) px::hline((int) x0 - (j < h * 0.2f), (int) y0 - j, j < h * 0.2f ? 3 : 1 + (j & 1), rgbi(255, 240 - j * 4, 150 - j * 5));   // the core
  glow((int) x0, (int) y0 - 2, (int) (5 + h * 0.3f * gate), 120, 46, 8);
}
struct Flake {
  float x, y, sp;
};
inline Flake flakes[50];
inline float bolt_t = 4, bolt_age = 9;
inline int bolt_seed = 1;
inline void actors(float dt) {
  const Light &L = look.L;
  char k = look.kind;
  float vx, vy;
  vent_xy(vx, vy);
  int lv = look.level;
  bool erupting = look.erupt == 1, paused = look.erupt == 2;
  if (k == 'R') plume(34, main_y[34] - 8, 26, 9, 0.0f, 0.5f, 0.03f, 301, 0);   // the plant's steam, always
  if (!erupting) {
    // steam at rest; a heavier gas plume in unrest or between episodes
    float strong = paused ? 1.0f : lv >= 2 ? 1.0f : lv == 1 ? 0.6f : 0.0f;
    float h = lerp(k == 'R' ? 0 : 13, 46, strong), a = lerp(0.34f, 0.6f, strong);
    if (h > 1) plume(vx, vy, h, lerp(5, 14, strong), 0.04f + 0.1f * strong, a, 0.022f, 311, paused ? 0.3f : 0);
    if (k == 'K' && strong > 0) plume(128, 113, h * 0.7f, 8, 0.05f, a * 0.8f, 0.02f, 313, paused ? 0.25f : 0);
    if (paused && L.dark > 0.3f) {
      glow((int) vx, (int) vy, 6, 150, 60, 10);
      if (k == 'K') glow(128, 113, 4, 110, 44, 8);
    }
    if ((k == 'H' || k == 'A') && lv >= 1) {   // dust from small rockfalls on the crater wall
      for (int q = 0; q < (lv >= 2 ? 3 : 1); q++) {
        float T = 14 + q * 5, u = fmodf(t_s / T + q * 0.37f, 1.0f);
        if (u > 0.5f) continue;
        float sx = vx + (q == 0 ? -20 : q == 1 ? 18 : -8), sy = vy - 14 + q * 3;
        puff(sx + (q == 1 ? 1 : -1) * u * 5, sy + u * 26, 2 + 5 * u, 150, 138, 120, 0.5f * (1 - u * 2));
      }
    }
  } else if (k == 'K') {
    plume(vx + 10, vy - 6, 78, 20, 0.12f, 0.55f, 0.03f, 321, 1);
    fountain(vx, vy, lv >= 3 ? 44 : 30, 12, 46, 331);
    fountain(128, 113, lv >= 3 ? 26 : 16, 8, 26, 341);
  } else if (k == 'R') {
    plume(118, main_y[118] - 8, 72, 30, 0.14f, 0.5f, 0.03f, 322, 1);
    for (int q = 0; q < 9; q++) fountain(82 + q * 9.5f, main_y[82 + q * 9] + 1, 9 + 9 * hashf(q, 350), 5, 12, 351 + q * 5);
  } else if (k == 'E') {
    plume(vx, vy - 2, 60, 16, 0.55f, 0.6f, 0.03f, 323, 0.7f);
    float cyc = fmodf(t_s / 7.0f, 1.0f);   // a burst every few seconds
    fountain(vx, vy, 22, 14, 40, 361, cyc < 0.45f ? sinf(cyc / 0.45f * PI) : 0);
    if (L.dark > 0.3f) glow((int) vx, (int) vy, 7, 150, 60, 10);
  } else {
    // an ash column: taller and darker at the highest level, with lightning in it
    bool big = lv >= 3;
    plume(vx, vy, big ? 118 : 60, big ? 34 : 18, big ? 0.9f : 0.62f, 0.86f, 0.035f, 324, big ? 0.9f : 0.6f);
    plume(vx + 3, vy, big ? 80 : 38, big ? 22 : 12, big ? 0.8f : 0.5f, 0.8f, 0.045f, 325, 0.8f);
    if (L.dark > 0.3f || big) glow((int) vx, (int) vy, 8, 160, 60, 10);
    if (big) {
      bolt_t -= dt, bolt_age += dt;
      if (bolt_t <= 0) bolt_t = px::frange(5, 10), bolt_age = 0, bolt_seed = px::rnd() & 0xFFFF;
      if (bolt_age < 0.7f) {
        int a = (int) (256 * (bolt_age < 0.2f ? 1.0f : 1 - (bolt_age - 0.2f) / 0.5f));
        int x = (int) vx + (bolt_seed % 24) - 12 + (int) (look.cross * 20), y = (int) vy - 70 + (bolt_seed % 20);
        for (int j = 0; j < 30; j++) {
          x += (int) (hash2(j, bolt_seed) % 3) - 1, y++;
          blend(x, y, 250, 240, 255, a);
        }
      }
    }
  }
  if (look.precip == 2)
    for (auto &f : flakes) {
      if (f.sp <= 0) f.x = px::frange(0, W), f.y = px::frange(0, SH), f.sp = px::frange(7, 13);
      f.y += f.sp * dt, f.x += look.cross * 8 * dt;
      if (f.y >= SH - 1) f.y = 0, f.x = px::frange(0, W);
      if (f.x < 0) f.x += W;
      if (f.x >= W) f.x -= W;
      blend((int) f.x, (int) f.y, 240, 244, 250, (int) (200 * (0.4f + 0.6f * L.l)));
    }
}

// ---- the strip ----------------------------------------------------------------------------------------------------
inline void status_text(const Volc &v, char *b, size_t n) {
  if (v.src == 'U') snprintf(b, n, "ALERT %s COLOUR %s", v.alert.c_str(), v.colour.c_str());
  else if (v.src == 'G') snprintf(b, n, "%s %s", v.erupt ? "ERUPTIVE ACTIVITY" : "UNREST", week.c_str());
  else snprintf(b, n, "NOT IN WEEKLY REPORT");
}
inline void draw_strip(Volc *p) {
  int right = strip_begin(clock_ok, clock_h, clock_m);
  uint16_t white = px::hex(C_WHITE), dim = px::hex(C_DIM), faint = px::hex(C_FAINT);
  char b[72];
  int y = SH + 4;
  if (!p) {
    px::text(3, y, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  int x = fit(3, y, p->name.c_str(), white, right - 4);
  fit_right(x + 8, y, p->place.c_str(), faint, right - 4);
  y += 10;
  status_text(*p, b, sizeof b);
  fit(3, y, b, p->src == 'N' ? dim : px::hex(level_hex(p->level)));
  y += 9;
  x = 3;
  if (!std::isnan(p->q24)) {
    snprintf(b, sizeof b, "%d QUAKES 24 H", (int) p->q24);
    x = fit(3, y, b, white, 110);
  }
  fit_right(x + 8, y, p->last.c_str(), p->erupt == 1 ? px::hex(0xFF9A5A) : dim);
  y += 9;
  x = fit(3, y, p->gas.empty() ? "NO GAS OR ASH NOTE" : p->gas.c_str(), p->gas.empty() ? faint : px::hex(0xD8C8A0), 150);
  if (!std::isnan(p->wind)) {
    snprintf(b, sizeof b, "%s %d MPH", std::isnan(p->wdir) ? "WIND" : compass(p->wdir), (int) lroundf(p->wind * MPH));
    fit_right(x + 8, y, b, dim);
  }
  y += 9;
  fit(3, y, p->up[0].c_str(), faint);
}

// ---- the world map ----------------------------------------------------------------------------------------------------
static const int MY0 = 16;
inline void world_xy(float lat, float lon, int &x, int &y) {
  x = (int) ((lon + 180) / 360 * W), y = MY0 + (int) ((78 - lat) / 138 * VOLCANO_LAND_H);
}
inline void build_map() {
  if (!mapbg) mapbg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  if (!mapbg) return;
  uint16_t *save = px::buf;
  px::buf = mapbg;
  px::fill(px::hex(0x08131F));
  for (int y = 0; y < VOLCANO_LAND_H; y++)
    for (int x = 0; x < W; x++)
      if (VOLCANO_LAND_BITS[y * (W / 8) + x / 8] & (0x80 >> (x & 7))) mapbg[(MY0 + y) * W + x] = px::hex(0x1E3A46);
  px::buf = save;
  map_dirty = false;
}
inline void draw_map() {
  if (map_dirty) build_map();
  if (mapbg) memcpy(px::buf, mapbg, W * H * 2);
  else px::fill(px::hex(0x08131F));
  uint16_t white = px::hex(C_WHITE), dim = px::hex(0x8A9BB0), faint = px::hex(C_FAINT);
  char b[64];
  px::text(3, 3, "ACTIVE VOLCANOES", dim);
  if (!week.empty()) fit_right(110, 3, week.c_str(), faint);
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < n_dots; i++) {
      bool usgs = dots[i].code != 'E' && dots[i].code != 'U';
      if (usgs != (pass == 1)) continue;
      int x, y;
      world_xy(dots[i].lat, dots[i].lon, x, y);
      uint16_t c = px::hex(code_hex(dots[i].code));
      for (int j = 0; j < 3; j++) px::hline(x - j, y - 2 + j, 1 + 2 * j, px::hex(0x02060A));
      for (int j = 0; j < 3; j++) px::hline(x - j, y - 3 + j, 1 + 2 * j, c);
      if (usgs) px::put(x, y - 4, white);
    }
  Volc *p = selected();
  if (p) {
    int x, y;
    world_xy(p->lat, p->lon, x, y);
    for (int a = 0; a < 20; a++) px::put((int) (x + cosf(a * 0.314f) * 6.5f), (int) (y - 1 + sinf(a * 0.314f) * 6.5f), white);
  }
  // the US volcanoes at raised levels, then the new eruptions of the week
  int row = 0, y0 = MY0 + VOLCANO_LAND_H + 5;
  px::hline(0, y0 - 3, W, px::hex(0x233649));
  for (int pass = 0; pass < 2 && row < 8; pass++)
    for (int i = 0; i < n_dots && row < 8; i++) {
      bool usgs = dots[i].code != 'E' && dots[i].code != 'U';
      if (usgs != (pass == 0) || dots[i].code == 'U') continue;
      int x = 3 + (row % 2) * 120, y = y0 + (row / 2) * 10;
      px::rect(x, y, 3, 7, px::hex(code_hex(dots[i].code)));
      fit(x + 6, y, dots[i].name.c_str(), usgs ? white : dim, x + 114);
      row++;
    }
  px::rect(0, H - 22, W, 22, px::hex(0x0D1925));
  px::hline(0, H - 22, W, px::hex(0x233649));
  snprintf(b, sizeof b, "%d IN THE WEEKLY REPORT", (int) nz(weekly_count, 0));
  px::text(3, H - 19, b, white);
  snprintf(b, sizeof b, "%d US RAISED", (int) nz(us_elevated, 0));
  fit_right(150, H - 19, b, dim);
  int x = 3;
  static const char *const LG[] = {"ERUPTING", "UNREST", "US COLOUR CODE"};
  static const char LC[] = {'E', 'U', 'O'};
  for (int i = 0; i < 3; i++) {
    px::rect(x, H - 9, 4, 7, px::hex(code_hex(LC[i])));
    x = fit(x + 7, H - 9, LG[i], faint) + 8;
  }
}

// ---- recent history -----------------------------------------------------------------------------------------------------
inline void draw_history() {
  px::fill(px::hex(0x08131F));
  Volc *p = selected();
  uint16_t white = px::hex(C_WHITE), dim = px::hex(0x8A9BB0), faint = px::hex(C_FAINT), grid = px::hex(0x1A2A3A);
  px::text(3, 3, "RECENT HISTORY", dim);
  if (!p) return;
  fit_right(96, 3, p->name.c_str(), faint);
  char b[48];
  // earthquakes a day, 30 days
  const int X0 = 22, X1 = 232, Y0 = 28, Y1 = 84;
  int top = 5;
  for (int i = 0; i < NDAYS; i++)
    if (p->qd[i] != NONE16) top = std::max<int>(top, p->qd[i]);
  top = top <= 5 ? 5 : top <= 10 ? 10 : top <= 20 ? 20 : top <= 50 ? 50 : top <= 100 ? 100 : ((top + 199) / 200) * 200;
  snprintf(b, sizeof b, "QUAKES A DAY %s", p->qsrc.c_str());
  px::text(3, 15, b, dim);
  for (int g = 0; g <= 2; g++) {
    int y = Y1 - g * (Y1 - Y0) / 2;
    px::hline(X0, y, X1 - X0, grid);
    snprintf(b, sizeof b, "%d", top * g / 2);
    px::text(X0 - 3 - px::text_width(b), y - 3, b, faint);
  }
  for (int i = 0; i < NDAYS; i++) {
    int x = X0 + i * 7;
    if (p->qd[i] != NONE16 && p->qd[i] > 0) {
      int hgt = std::max(1, std::min(Y1 - Y0, p->qd[i] * (Y1 - Y0) / top));
      px::rect(x, Y1 - hgt, 6, hgt, px::hex(i == NDAYS - 1 ? 0xE8E4D4 : 0x9A948A));
    }
    char c = i < (int) p->al.size() ? p->al[i] : '-';   // the level this feed saw that day
    px::rect(x, Y1 + 3, 6, 4, c == '-' ? grid : px::hex(level_hex(c - '0')));
  }
  px::text(X0, Y1 + 10, "30 DAYS AGO", faint);
  fit_right(150, Y1 + 10, "TODAY", faint, X1);
  // the newest update, then the longer story
  px::hline(0, 106, W, px::hex(0x233649));
  status_text(*p, b, sizeof b);
  fit(3, 110, b, p->src == 'N' ? dim : px::hex(level_hex(p->level)));
  for (int i = 0; i < 3; i++) fit(3, 121 + i * 10, p->up[i].c_str(), white);
  px::hline(0, 153, W, px::hex(0x233649));
  for (int i = 0; i < 4; i++) fit(3, 157 + i * 10, p->hist[i].c_str(), dim);
  px::rect(0, H - 22, W, 22, px::hex(0x0D1925));
  px::hline(0, H - 22, W, px::hex(0x233649));
  fit(3, H - 19, p->last.c_str(), white);
  fit(3, H - 9, p->gas.empty() ? "NO GAS OR ASH NOTE" : p->gas.c_str(), faint);
}

// ---- data from the PC ------------------------------------------------------------------------------------------
inline Volc *find(const std::string &id) {
  for (auto &v : volcs)
    if (v.id == id) return &v;
  return nullptr;
}
inline void select_changed() {
  update_look();
  for (auto &f : flakes) f.sp = 0;
  build_now();
}
inline void update(const std::string &data) {
  if (!ensure()) return;
  size_t pos = 0;
  static std::string f[30];
  bool got = false, sel_hit = false;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 30);
    if (n >= 6 && f[0] == "sky") {
      look.L.phase = nz(fnum(f[2]), 0.5f), week = f[3], us_elevated = fnum(f[4]), weekly_count = fnum(f[5]);
      n_dots = 0;
      got = true;
    } else if (n >= 6 && f[0] == "wv") {
      if (n_dots < MAXDOT) {
        Dot &d = dots[n_dots++];
        d.name = f[2], d.lat = nz(fnum(f[3]), 0), d.lon = nz(fnum(f[4]), 0), d.code = f[5].empty() ? 'U' : f[5][0];
      }
    } else if (n >= 27 && f[0] == "vo") {
      Volc *p = find(f[1]);
      if (!p) {
        if (volcs.size() >= 6) continue;
        volcs.emplace_back();
        p = &volcs.back();
        p->id = f[1];
      }
      p->name = f[2], p->kind = f[3].empty() ? 'A' : f[3][0], p->lat = nz(fnum(f[4]), 0), p->lon = nz(fnum(f[5]), 0);
      p->sun_el = fnum(f[6]), p->sun_az = fnum(f[7]), p->moon_el = fnum(f[8]), p->moon_az = fnum(f[9]);
      p->month = atoi(f[10].c_str()), p->now_min = fnum(f[11]), p->temp = fnum(f[12]), p->wind = fnum(f[13]);
      p->wdir = fnum(f[14]), p->cloud = fnum(f[15]), p->wcode = fnum(f[16]), p->snow = f[17] == "1";
      p->level = atoi(f[18].c_str()), p->erupt = atoi(f[19].c_str()), p->alert = f[20], p->colour = f[21];
      p->src = f[22].empty() ? 'N' : f[22][0], p->q24 = fnum(f[23]), p->qsrc = f[24], p->last = f[25], p->gas = f[26];
      p->place = n > 27 ? f[27] : "";
      for (auto &h : p->hist) h.clear();
      p->rx = esphome::millis();
      got = true;
      if (p->id == sel_id || volcs.size() == 1) sel_hit = true;
    } else if (n >= 3) {
      Volc *p = find(f[1]);
      if (!p) continue;
      if (f[0] == "u1") p->up[0] = f[2];
      else if (f[0] == "u2") p->up[1] = f[2];
      else if (f[0] == "u3") p->up[2] = f[2];
      else if (f[0] == "qd") parse_series(f[2], p->qd, NDAYS);
      else if (f[0] == "al") p->al = f[2];
      else if (f[0] == "hi" && n >= 4) {
        int k = atoi(f[2].c_str());
        if (k >= 0 && k < 4) p->hist[k] = f[3];
      }
    }
  }
  if (!got) return;
  bool first = rx_ms == 0;
  rx_ms = esphome::millis();
  if (first || sel_hit) {
    char kd = look.kind;
    int lv = look.level, er = look.erupt;
    bool sn = look.snow;
    update_look();
    if (first || kd != look.kind || lv != look.level || er != look.erupt || sn != look.snow) built = false;   // rebuilt over the next frames, a slice each
    restart = true;
  }
}
inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

inline void select_step(int d) {
  if (volcs.empty()) return;
  int i = 0, n = (int) volcs.size();
  for (int k = 0; k < n; k++)
    if (volcs[k].id == sel_id) i = k;
  sel_id = volcs[(i + d + n) % n].id;
  select_changed();
}
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  if (e == px::SWIPE_UP) view = std::min(2, view + 1);
  else if (e == px::SWIPE_DOWN) view = std::max(0, view - 1);
  else if (e == px::TAP || e == px::SWIPE_LEFT) select_step(1);
  else if (e == px::SWIPE_RIGHT) select_step(-1);
}

// ---- entry points ------------------------------------------------------------------------------------------------
// Nothing is allocated at boot. The scene buffers come from PSRAM the first time a frame is drawn or data
// arrives, and every pointer is checked: with no memory the firmware idles instead of crashing.
inline void init() {}
inline bool ensure() {
  if (ready) return true;
  if (!px::buf || !px::prev) return false;
  auto ps = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); };
  if (!scene) scene = (uint16_t *) ps(W * SH * 2);
  if (!back) back = (uint16_t *) ps(W * SH * 2);
  if (!dots) {
    dots = (Dot *) ps(sizeof(Dot) * MAXDOT);
    if (dots)
      for (int i = 0; i < MAXDOT; i++) new (&dots[i]) Dot();
  }
  if (!scene || !back || !dots) return false;
  memset(scene, 0, W * SH * 2);
  memset(back, 0, W * SH * 2);
  ready = true;
  update_look();
  restart = true, built = false;
  last_ms = esphome::millis();
  return true;
}
inline Stat stat;
inline void frame() {
  if (!ensure()) return;
  uint32_t t0 = esphome::micros();
  uint32_t now = esphome::millis();
  float dt = clampf((now - last_ms) / 1000.0f, 0.0f, 0.25f);
  last_ms = now;
  frame_no++;
  t_s += dt;
  handle_touch();
  if (rx_ms && now - rx_ms > 3 * 3600000u) volcs.clear(), n_dots = 0, rx_ms = 0, select_changed();
  if (view == 1) {
    draw_map();
  } else if (view == 2) {
    draw_history();
  } else {
    if (part == 0 && frame_no % 5 == 0) update_look();
    cloud_x += dt * (0.25f + look.wind * 0.05f) * (look.cross >= 0 ? -1 : 1);
    if (frame_no % 3 == 0 || restart || !built) scene_step();
    memcpy(px::buf, scene, W * SH * 2);
    if (built) actors(dt);
    draw_strip(selected());
  }
  px::present();
  stat.add("volcano", esphome::micros() - t0, now);
}

}  // namespace volcano

#pragma GCC pop_options
