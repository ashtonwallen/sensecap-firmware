// Race Tracker: whatever long race is on right now, from free public trackers.
// Map: the course with every competitor as a marker, the first three named, the leader ringed, a flag at the
// finish. Tap the map to switch between the whole course and the fleet; tap a marker for that competitor's card.
// Leader scene: a still camera at the leader's position in the real weather there. Sailing: a cutter in the real
// swell (height and period), reefed as the wind rises, whitecaps from about 15 knots, the sky by the real sun,
// moon, cloud, rain and fog. Mushing: a dog team crossing the snow, or bedded down at a checkpoint cabin.
// Standings: rank, name, distance to go, gap, speed; swipe up or down for more, tap a row for the card.
// Between races: the next race's course and a countdown, and the last race's podium.
// Strip: race and day, leader and distance to go, second place and gap, leader's speed and day's run, conditions.
// Touch: swipe sideways = map / leader scene / standings; tap the race name (the strip) = next race.
// Drawn at 240x240, shown at 2x through pixels.h (no LVGL). Data from companion/sensecap/racetracker.py through
// the set_racetracker action (several messages; tab-separated lines):
//   now   unix
//   races id,id,...
//   race  id name kind(S M C) state(L U F) start end total source age_min when place
//   win   id lat0 lat1 lon0 lon1 lat0 lat1 lon0 lon1      course window, fleet window
//   crs   id "lat,lon lat,lon ..."
//   wx    id wind_kt wdir gust wave_m wave_s wave_dir temp_c cloud wcode vis_km sun_el moon_el moon_phase where
//   pod   id place name detail
//   cmp   id index rank short full boat flag lat lon sog cog to_go gap run24 status(R F X S) age_min note
//   end   id count
#pragma once

#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "esphome/core/log.h"

#pragma GCC push_options
#pragma GCC optimize("O2")

namespace racetracker {

static_assert(px::W == 240 && px::H == 240, "racetracker.h must be included before pixels.h");

#include "racetracker_map.h"

static const int W = 240, H = 240, SH = 190, HZ = 96;
static const float PI = 3.14159265f, TWO_PI = 6.2831853f, DEG = 0.017453293f;
static const int MAXR = 6, MAXC = 120, MAXP = 96, NRIDGE = 9, BOAT_RIDGE = 5;

struct Comp {
  char name[16], full[30], boat[26], flag[4], note[16];
  int16_t rank;
  char status;
  float lat, lon, sog, cog, dtf, gap, d24, age;
};
struct Race {
  char id[16], name[28], src[14], when[14], place[40], where[64];
  char kind, state;
  bool used, has_wx;
  double start, end;
  float total, age;
  float win[8];
  int ncrs, ncomp;
  float crs[MAXP][2];
  float wind, wdir, gust, wave, wper, wvdir, temp, cloud, wcode, vis, sun_el, moon_el, phase;
  char pod[3][16], pod_note[3][16];
  uint32_t rx;
  Comp comps[MAXC];
};
inline Race *races = nullptr;
inline int order[MAXR], nraces = 0;
inline char sel_id[16] = "";
inline double unix_time = 0;
inline uint32_t unix_ms = 0, rx_ms = 0, last_ms = 0, frame_no = 0;
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0;
inline int view = 0, page = 0, card = -1;
inline bool fleet_zoom = false;
inline float t_s = 0;

// ---- small helpers ---------------------------------------------------------------------------------
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float smooth(float a, float b, float v) {
  float t = clampf((v - a) / (b - a), 0, 1);
  return t * t * (3 - 2 * t);
}
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float nz(float v, float d) { return std::isnan(v) ? d : v; }
inline uint16_t rgbi(int r, int g, int b) {
  return px::rgb(r < 0 ? 0 : r > 255 ? 255 : r, g < 0 ? 0 : g > 255 ? 255 : g, b < 0 ? 0 : b > 255 ? 255 : b);
}
inline uint32_t hash2(int a, int b) {
  uint32_t h = (uint32_t) a * 374761393u + (uint32_t) b * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
inline float hashf(int a, int b) { return (hash2(a, b) & 0xFFFF) / 65536.0f; }
inline uint16_t bl(uint16_t a, uint16_t b, int t) {  // a toward b, t 0..32
  uint32_t x = (a | ((uint32_t) a << 16)) & 0x07E0F81F, y = (b | ((uint32_t) b << 16)) & 0x07E0F81F;
  x = ((x * (32 - t) + y * t) >> 5) & 0x07E0F81F;
  return (uint16_t) (x | (x >> 16));
}
inline void blend(int x, int y, uint16_t c, int t) {
  if (x >= 0 && y >= 0 && x < W && y < H) px::buf[y * W + x] = bl(px::buf[y * W + x], c, t);
}
inline void dark_band(int x0, int y0, int x1, int y1) {
  for (int y = std::max(0, y0); y < std::min(H, y1); y++)
    for (int x = std::max(0, x0); x < std::min(W, x1); x++) px::buf[y * W + x] = px::quarter(px::buf[y * W + x]);
}
// One line, cut to fit between x and x_max.
inline void fit(int x, int y, const char *s, uint16_t c, int x_max = W - 3) {
  char b[48];
  int n = std::max(0, std::min((int) sizeof b - 1, (x_max - x + 1) / 6));
  snprintf(b, n + 1, "%s", s);
  px::text(x, y, b, c);
}
inline void rtext(int xr, int y, const char *s, uint16_t c) { px::text(xr - px::text_width(s), y, s, c); }
inline void shadow_text(int x, int y, const char *s, uint16_t c, int x_max = W - 3) {
  fit(x + 1, y + 1, s, 0x0000, x_max + 1);
  fit(x, y, s, c, x_max);
}
inline const char *commas(float v, char *b, size_t n) {
  long k = lroundf(fabsf(v));
  if (k >= 1000) snprintf(b, n, "%s%ld,%03ld", v < 0 ? "-" : "", k / 1000, k % 1000);
  else snprintf(b, n, "%s%ld", v < 0 ? "-" : "", k);
  return b;
}
inline const char *compass(float deg) {
  static const char *N[16] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
  return N[(int) floorf(fmodf(deg + 371.25f, 360.0f) / 22.5f) & 15];
}
inline void tri(float x0, float y0, float x1, float y1, float x2, float y2, uint16_t c) {
  int ya = (int) floorf(std::min(y0, std::min(y1, y2))), yb = (int) ceilf(std::max(y0, std::max(y1, y2)));
  for (int y = std::max(0, ya); y <= std::min(SH - 1, yb); y++) {
    float lo = 1e9f, hi = -1e9f, yc = y + 0.5f;
    auto edge = [&](float ax, float ay, float bx, float by) {
      if ((yc < ay) == (yc < by)) return;
      float x = ax + (bx - ax) * (yc - ay) / (by - ay);
      lo = std::min(lo, x), hi = std::max(hi, x);
    };
    edge(x0, y0, x1, y1), edge(x1, y1, x2, y2), edge(x2, y2, x0, y0);
    if (hi >= lo) px::hline((int) lroundf(lo), y, std::max(1, (int) lroundf(hi) - (int) lroundf(lo)), c);
  }
}

inline double now_unix() { return unix_time + (esphome::millis() - unix_ms) / 1000.0; }
inline Race *find(const char *id) {
  for (int i = 0; i < MAXR; i++)
    if (races[i].used && !strcmp(races[i].id, id)) return &races[i];
  return nullptr;
}
inline Race *selected() {
  if (!nraces) return nullptr;
  Race *r = find(sel_id);
  for (int i = 0; r && i < nraces; i++)
    if (&races[order[i]] == r) return r;
  return &races[order[0]];
}
inline const char *unit(Race *r) { return r->kind == 'S' ? "NM" : "MI"; }
inline const char *spd_unit(Race *r) { return r->kind == 'S' ? "KT" : "MPH"; }
inline uint16_t medal(int rank) {
  return rank == 1 ? px::hex(0xFFD05A) : rank == 2 ? px::hex(0xD6DEE8) : rank == 3 ? px::hex(0xE39A62) : px::hex(0x8CC8FF);
}

// ---- map ---------------------------------------------------------------------------------------------
struct Proj {
  float lon0 = -180, lat1 = 90, kx = 1, ky = 1;
  void xy(float lat, float lon, float &x, float &y) const {
    float l = fmodf(lon - lon0 + 720.0f, 360.0f);
    x = l * kx, y = (lat1 - lat) * ky;
  }
};
inline Proj proj;
inline uint16_t *mapbg = nullptr;
inline uint32_t map_key = 0;
inline int map_top = 0;

inline bool land_bit(int ix, int iy) {
  if (iy < 0 || iy >= LAND_H) return iy >= LAND_H;  // below 90 S: Antarctica
  ix = ((ix % LAND_W) + LAND_W) % LAND_W;
  return LAND[iy * (LAND_W / 8) + (ix >> 3)] & (0x80 >> (ix & 7));
}
inline void set_proj(const float *w, int top) {
  float la0 = w[0], la1 = w[1], lo0 = w[2], lo1 = w[3], ah = SH - top;
  float dlat = std::max(0.2f, la1 - la0), dlon = std::max(0.2f, lo1 - lo0);
  float cm = std::max(0.25f, cosf((la0 + la1) * 0.5f * DEG));
  if (dlon >= 359) {
    proj.kx = W / 360.0f;
    proj.ky = std::min(ah / dlat, proj.kx * 1.5f);
  } else {
    proj.kx = W / dlon, proj.ky = proj.kx / cm;
    if (dlat * proj.ky > ah) proj.ky = ah / dlat, proj.kx = proj.ky * cm;
  }
  proj.lon0 = (lo0 + lo1) * 0.5f - (W * 0.5f) / proj.kx;
  proj.lat1 = (la0 + la1) * 0.5f + (ah * 0.5f) / proj.ky + top / proj.ky;
  map_top = top;
}
inline void build_map(bool snow) {
  static int fx[W * 2];
  float cell = 360.0f / LAND_W;
  for (int i = 0; i < W * 2; i++) fx[i] = (int) floorf((proj.lon0 + (i + 0.5f) * 0.5f / proj.kx + 180.0f) / cell);
  float dpp = 1.0f / proj.kx;
  bool fine = dpp < cell * 1.5f;
  float grid = 1;
  for (float g : {1.0f, 2.0f, 5.0f, 10.0f, 15.0f, 30.0f, 45.0f})
    if (g * proj.kx >= 30) {
      grid = g;
      break;
    } else grid = g;
  uint16_t ice = px::hex(0xD8E0E8), coast = snow ? px::hex(0x8FA0B2) : px::hex(0x93A58E);
  for (int y = 0; y < SH; y++) {
    uint16_t *row = mapbg + y * W;
    float lat = proj.lat1 - (y + 0.5f) / proj.ky;
    if (lat > 90 || lat < -90) {
      for (int x = 0; x < W; x++) row[x] = px::hex(0x050A12);
      continue;
    }
    int fy0 = (int) floorf((90.0f - (proj.lat1 - (y + 0.25f) / proj.ky)) / cell),
        fy1 = (int) floorf((90.0f - (proj.lat1 - (y + 0.75f) / proj.ky)) / cell);
    float al = fabsf(lat);
    uint16_t sea = rgbi(9 + al * 0.05f, 30 - al * 0.08f, 58 - al * 0.12f);
    uint16_t sea_g = bl(sea, px::hex(0x5C7C9C), 5);
    uint16_t land = snow ? px::hex(0xAEB9C6)
                         : (lat < -60 || lat > 78) ? ice
                         : bl(px::hex(0x566A4A), px::hex(0x44564E), (int) clampf((al - 30) * 1.1f, 0, 32));
    float gy = lat / grid;
    bool grow = fabsf(gy - lroundf(gy)) * grid * proj.ky < 0.5f;
    float v = (90.0f - lat) / cell - 0.5f;
    int iv = (int) floorf(v);
    float fv = v - iv;
    for (int x = 0; x < W; x++) {
      int n;
      if (fine) {
        float u = (proj.lon0 + (x + 0.5f) * dpp + 180.0f) / cell - 0.5f;
        int iu = (int) floorf(u);
        float fu = u - iu;
        float cov = (land_bit(iu, iv) * (1 - fu) + land_bit(iu + 1, iv) * fu) * (1 - fv) +
                    (land_bit(iu, iv + 1) * (1 - fu) + land_bit(iu + 1, iv + 1) * fu) * fv;
        n = cov < 0.42f ? 0 : cov > 0.58f ? 4 : 2;
      } else {
        n = land_bit(fx[x * 2], fy0) + land_bit(fx[x * 2 + 1], fy0) + land_bit(fx[x * 2], fy1) + land_bit(fx[x * 2 + 1], fy1);
      }
      uint16_t c;
      if (n == 0) {
        float lon = proj.lon0 + (x + 0.5f) * dpp, gx = lon / grid;
        bool gcol = fabsf(gx - lroundf(gx)) * grid * proj.kx < 0.5f;
        c = ((grow && (x & 1)) || (gcol && (y & 1))) ? sea_g : sea;
      } else if (n == 4) {
        c = land;
      } else {
        c = bl(coast, land, n * 6);
      }
      row[x] = c;
    }
  }
}
inline void ensure_map(Race *r, int top) {
  const float *w = r->win + ((fleet_zoom && r->state == 'L') ? 4 : 0);
  uint32_t key = hash2(top, r->kind);
  for (int i = 0; i < 4; i++) key = hash2(key, (int) lroundf(w[i] * 20));
  set_proj(w, top);
  if (key == map_key) return;
  map_key = key;
  build_map(r->kind == 'M');
}

struct Box {
  int x0, y0, x1, y1;
};
inline Box boxes[12];
inline int nboxes = 0;
inline bool box_free(const Box &b) {
  if (b.x0 < 1 || b.x1 > W - 1 || b.y0 < map_top + 1 || b.y1 > SH - 1) return false;
  for (int i = 0; i < nboxes; i++)
    if (b.x0 < boxes[i].x1 && boxes[i].x0 < b.x1 && b.y0 < boxes[i].y1 && boxes[i].y0 < b.y1) return false;
  return true;
}
inline void map_label(int x, int y, const char *s, uint16_t c) {
  int w = px::text_width(s) + 4;
  const int off[6][2] = {{6, -4}, {-w - 5, -4}, {-w / 2, -15}, {-w / 2, 7}, {6, -14}, {-w - 5, 6}};
  for (auto &o : off) {
    Box b = {x + o[0], y + o[1], x + o[0] + w, y + o[1] + 10};
    if (!box_free(b)) continue;
    if (nboxes < 12) boxes[nboxes++] = b;
    dark_band(b.x0, b.y0, b.x1, b.y1);
    px::text(b.x0 + 2, b.y0 + 2, s, c);
    return;
  }
}
inline void flag(int x, int y) {
  px::vline(x, y - 9, 10, px::hex(0xE8EEF4));
  for (int j = 0; j < 4; j++)
    for (int i = 0; i < 6; i++) px::put(x + 1 + i, y - 9 + j, ((i / 2 + j / 2) & 1) ? px::hex(0x101418) : px::hex(0xF4F6F8));
}
inline void draw_course(Race *r) {
  uint16_t c = r->kind == 'M' ? px::hex(0x35527A) : px::hex(0x6E98C0);
  for (int i = 0; i + 1 < r->ncrs; i++) {
    float x0, y0, x1, y1;
    proj.xy(r->crs[i][0], r->crs[i][1], x0, y0);
    proj.xy(r->crs[i + 1][0], r->crs[i + 1][1], x1, y1);
    if (fabsf(x1 - x0) > W * 0.6f) continue;  // wraps around the map edge
    float len = std::max(fabsf(x1 - x0), fabsf(y1 - y0));
    int n = std::max(1, (int) len);
    for (int k = 0; k <= n; k++) {
      int x = (int) lroundf(x0 + (x1 - x0) * k / n), y = (int) lroundf(y0 + (y1 - y0) * k / n);
      if (((x + y) & 3) < 2 && y >= map_top && y < SH) px::put(x, y, c);
    }
  }
  if (r->ncrs) {
    float x, y;
    proj.xy(r->crs[0][0], r->crs[0][1], x, y);
    if (y >= map_top + 2 && y < SH - 2) px::rect((int) x - 1, (int) y - 1, 3, 3, px::hex(0x7EE08A));
    proj.xy(r->crs[r->ncrs - 1][0], r->crs[r->ncrs - 1][1], x, y);
    if (y >= map_top + 10 && y < SH) {
      flag((int) x, (int) y);
      if (nboxes < 12) boxes[nboxes++] = {(int) x - 1, (int) y - 10, (int) x + 8, (int) y + 1};
    }
  }
}
inline void countdown(char *b, size_t n, double secs) {
  long s = (long) std::max(0.0, secs), d = s / 86400, h = (s % 86400) / 3600, m = (s % 3600) / 60;
  if (d > 0) snprintf(b, n, "%ldD %ldH %02ldM", d, h, m);
  else snprintf(b, n, "%ldH %02ldM", h, m);
}
inline void draw_map(Race *r) {
  int top = r->state == 'L' ? 0 : 58;
  ensure_map(r, top);
  memcpy(px::buf, mapbg, W * SH * 2);
  nboxes = 0;
  char b[64];
  if (r->state != 'L') {  // heading panel: countdown or podium
    px::rect(0, 0, W, top, px::hex(0x0A141E));
    px::hline(0, top - 1, W, px::hex(0x22364A));
    uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB);
    if (r->state == 'U') {
      int sc = px::text_width(r->name, 2) <= W - 8 ? 2 : 1;
      px::text_center(W / 2, 5, r->name, white, sc);
      px::text_center(W / 2, 24, "STARTS IN", dim);
      countdown(b, sizeof b, r->start - now_unix());
      px::text_center(W / 2, 35, b, px::hex(0xFFD05A), 2);
    } else {
      px::text(4, 4, r->name, white);
      rtext(W - 4, 4, "FINAL", dim);
      for (int i = 0; i < 3; i++) {
        if (!r->pod[i][0]) continue;
        int y = 17 + i * 13;
        snprintf(b, sizeof b, "%d", i + 1);
        px::text(6, y, b, medal(i + 1), 1);
        px::text(20, y, r->pod[i], white);
        rtext(W - 4, y, r->pod_note[i], dim);
      }
    }
  }
  draw_course(r);
  int racing = 0, out = 0;
  uint16_t fleet = r->kind == 'M' ? px::hex(0x1C3E6C) : px::hex(0x8CC8FF), gone = px::hex(0x6A7684), edge = px::hex(0x06101A);
  for (int i = r->ncomp - 1; i >= 0; i--) {
    Comp &c = r->comps[i];
    float x, y;
    proj.xy(c.lat, c.lon, x, y);
    int xi = (int) lroundf(x), yi = (int) lroundf(y);
    if (c.status == 'X') out++;
    else if (c.status != 'F') racing++;
    if (yi < top + 1 || yi >= SH - 1) continue;
    if (c.status == 'X') {
      px::put(xi - 1, yi - 1, gone), px::put(xi + 1, yi + 1, gone), px::put(xi, yi, gone), px::put(xi + 1, yi - 1, gone), px::put(xi - 1, yi + 1, gone);
      continue;
    }
    bool top3 = i < 3;
    uint16_t col = top3 ? medal(i + 1) : fleet;
    if (!std::isnan(c.cog) && nz(c.sog, 0) > 0.5f && c.status == 'R') {
      float a = c.cog * DEG;
      int len = top3 ? 6 : 4;
      px::line(xi, yi, xi + (int) lroundf(sinf(a) * len), yi - (int) lroundf(cosf(a) * len), col);
    }
    if (top3) {
      px::disc(xi, yi, 2, edge);
      px::rect(xi - 1, yi - 1, 3, 3, col);
    } else {
      px::rect(xi - 1, yi, 3, 1, col), px::rect(xi, yi - 1, 1, 3, col);
    }
  }
  if (r->ncomp && r->comps[0].status != 'X') {  // the leader: a slow ring, then names for the first three
    float x, y;
    proj.xy(r->comps[0].lat, r->comps[0].lon, x, y);
    float ph = fmodf(t_s / 4.0f, 1.0f);
    int rad = 4 + (int) (ph * 5);
    int a = (int) (22 * (1 - ph));
    if (y >= top + 8 && y < SH - 8)
      for (int k = 0; k < 40; k++) blend((int) lroundf(x + cosf(k * TWO_PI / 40) * rad), (int) lroundf(y + sinf(k * TWO_PI / 40) * rad), px::hex(0xFFD05A), a);
    for (int i = 0; i < std::min(3, r->ncomp); i++) {
      Comp &c = r->comps[i];
      if (c.status == 'X') continue;
      proj.xy(c.lat, c.lon, x, y);
      if (y < top + 1 || y >= SH - 1) continue;
      if (nboxes < 12) boxes[nboxes++] = {(int) x - 3, (int) y - 3, (int) x + 4, (int) y + 4};
    }
    for (int i = 0; i < std::min(3, r->ncomp); i++) {
      Comp &c = r->comps[i];
      if (c.status == 'X') continue;
      proj.xy(c.lat, c.lon, x, y);
      if (y < top + 1 || y >= SH - 1) continue;
      const char *nm = c.name[1] == '.' && c.name[2] == ' ' ? c.name + 3 : c.name;
      snprintf(b, sizeof b, "%d %s", i + 1, nm);
      map_label((int) x, (int) y, b, medal(i + 1));
    }
  }
  if (r->state == 'L') {
    shadow_text(3, 3, fleet_zoom ? "FLEET" : "COURSE", px::hex(0x9AAABB));
    if (out) snprintf(b, sizeof b, "%d RACING  %d OUT", racing, out);
    else snprintf(b, sizeof b, "%d RACING", racing);
    shadow_text(W - 3 - px::text_width(b), 3, b, px::hex(0x9AAABB));
  }
}

// ---- the leader's scene ---------------------------------------------------------------------------------
struct Look {
  float day = 1, cover = 0.3f, wind = 10, wave = 1.5f, per = 8, fog = 0, moon = 0, phase = 0.5f, sun_el = 30, moon_el = -10;
  int precip = 0;  // 0 none, 1 rain, 2 snow
  bool thunder = false;
  uint16_t hor, zen, cloud_c, fog_c;
  float lr, lg, lb;  // light on objects
};
inline Look look;
inline uint8_t *noise = nullptr;  // 128x64 cloud noise
inline uint16_t *sky = nullptr;
inline int sky_shift = -9999;
inline uint32_t sky_key = 0, flash_until = 0, next_flash = 0;
inline float cloud_x = 0, team_x = -60;
struct Flake {
  float x, y, v;
};
inline Flake flakes[70];

inline uint16_t lit(uint32_t hex, float k = 1) {
  return rgbi((int) (((hex >> 16) & 255) * look.lr * k), (int) (((hex >> 8) & 255) * look.lg * k), (int) ((hex & 255) * look.lb * k));
}
inline void make_noise() {
  static float g[17][9];
  for (int j = 0; j < 9; j++)
    for (int i = 0; i < 17; i++) g[i][j] = hashf(i % 16, j * 7 + 3);
  for (int y = 0; y < 64; y++)
    for (int x = 0; x < 128; x++) {
      float v = 0, amp = 0.55f;
      for (int o = 0; o < 3; o++) {
        int cells = 4 << o;  // across the tile
        float fx = x * cells / 128.0f, fy = y * cells / 128.0f;
        int ix = (int) fx, iy = (int) fy;
        float tx = fx - ix, ty = fy - iy;
        tx = tx * tx * (3 - 2 * tx), ty = ty * ty * (3 - 2 * ty);
        auto G = [&](int a, int b) { return hashf((a % cells) + o * 31, b + o * 57); };
        v += amp * lerp(lerp(G(ix, iy), G(ix + 1, iy), tx), lerp(G(ix, iy + 1), G(ix + 1, iy + 1), tx), ty);
        amp *= 0.5f;
      }
      noise[y * 128 + x] = (uint8_t) clampf(v * 270, 0, 255);
    }
}
struct SkyKey {
  float el;
  int hr, hg, hb, zr, zg, zb;
};
static const SkyKey SKYK[] = {
    {-18, 10, 14, 28, 3, 5, 14},     {-8, 30, 38, 70, 8, 13, 34},      {-3, 150, 96, 96, 30, 44, 92},
    {1, 240, 164, 106, 62, 98, 160}, {8, 214, 214, 208, 74, 130, 200}, {25, 176, 208, 232, 54, 114, 200},
    {90, 168, 202, 232, 44, 100, 192},
};
inline void update_look(Race *r) {
  Look &L = look;
  L.sun_el = nz(r->sun_el, 30), L.moon_el = nz(r->moon_el, -10), L.phase = nz(r->phase, 0.5f);
  L.cover = clampf(nz(r->cloud, 30) / 100.0f, 0, 1);
  L.wind = nz(r->wind, 8), L.wave = nz(r->wave, 1.0f), L.per = clampf(nz(r->wper, 8), 4, 16);
  int wc = (int) nz(r->wcode, 0);
  float temp = nz(r->temp, 10);
  L.precip = 0;
  if ((wc >= 71 && wc <= 77) || wc == 85 || wc == 86) L.precip = 2;
  else if ((wc >= 51 && wc <= 67) || (wc >= 80 && wc <= 82) || wc >= 95) L.precip = temp < 0 ? 2 : 1;
  L.thunder = wc >= 95;
  float vis = nz(r->vis, 20);
  L.fog = (wc == 45 || wc == 48) ? 0.8f : clampf(1 - vis / 6.0f, 0, 0.8f);
  if (L.precip) L.fog = std::max(L.fog, 0.3f), L.cover = std::max(L.cover, 0.85f);
  L.day = smooth(-7, 5, L.sun_el);
  float illum = 0.5f - 0.5f * cosf(L.phase * TWO_PI);
  L.moon = L.moon_el > 0 ? illum * (1 - L.cover * 0.8f) : 0;
  int n = sizeof(SKYK) / sizeof(SKYK[0]), i = 1;
  while (i < n - 1 && L.sun_el > SKYK[i].el) i++;
  const SkyKey &a = SKYK[i - 1], &b = SKYK[i];
  float t = clampf((L.sun_el - a.el) / (b.el - a.el), 0, 1);
  float hr = lerp(a.hr, b.hr, t), hg = lerp(a.hg, b.hg, t), hb = lerp(a.hb, b.hb, t);
  float zr = lerp(a.zr, b.zr, t), zg = lerp(a.zg, b.zg, t), zb = lerp(a.zb, b.zb, t);
  float gk = L.cover * L.cover * 0.9f, lum = 34 + 140 * L.day + 10 * L.moon;  // overcast greys the sky
  hr = lerp(hr, lum * 1.02f, gk), hg = lerp(hg, lum * 1.05f, gk), hb = lerp(hb, lum * 1.12f, gk);
  zr = lerp(zr, lum * 0.72f, gk), zg = lerp(zg, lum * 0.76f, gk), zb = lerp(zb, lum * 0.84f, gk);
  L.hor = rgbi(hr, hg, hb), L.zen = rgbi(zr, zg, zb);
  float glow = smooth(-6, 2, L.sun_el) * (1 - smooth(4, 14, L.sun_el)) * (1 - L.cover * 0.7f);  // warm low sun
  float cl = 60 + 190 * L.day - 90 * L.cover * L.day + 14 * L.moon;
  L.cloud_c = rgbi(cl + 40 * glow, cl * (1 - 0.12f * glow), cl * (1.04f - 0.3f * glow) + 8);
  L.fog_c = rgbi((hr + cl) * 0.5f, (hg + cl) * 0.5f, (hb + cl) * 0.5f + 4);
  float amb = 0.24f + 0.76f * L.day + 0.22f * L.moon;
  amb *= 1 - 0.25f * L.cover * L.day;
  L.lr = amb * (1 + 0.18f * glow), L.lg = amb, L.lb = amb * (1 - 0.14f * glow) + (1 - L.day) * 0.05f;
}
inline void moon_disc(int cx, int cy, int rad) {
  float k = cosf(look.phase * TWO_PI);
  bool waxing = look.phase < 0.5f;
  for (int j = -rad; j <= rad; j++) {
    float hw = sqrtf((float) (rad * rad - j * j) + 0.4f);
    for (int i = (int) -hw; i <= (int) hw; i++) {
      float t = i / std::max(0.5f, hw);  // -1..1 across the disc
      bool on = waxing ? t > k : t < -k;
      if (on) px::put(cx + i, cy + j, rgbi(226, 228, 214));
      else blend(cx + i, cy + j, rgbi(60, 66, 84), 8);
    }
  }
}
inline void build_sky(int shift) {
  Look &L = look;
  float thresh = 0.78f - L.cover * 0.62f;
  for (int y = 0; y <= HZ; y++) {
    float v = (float) y / HZ;
    uint16_t base = bl(L.zen, L.hor, (int) (v * v * 32));
    uint16_t *row = sky + y * W;
    const uint8_t *nrow = noise + ((y * 2 / 3) & 63) * 128;
    float fade = 0.35f + 0.65f * (1 - v * v);  // clouds thin toward the horizon
    for (int x = 0; x < W; x++) {
      uint16_t c = base;
      if (L.day < 0.35f && L.cover < 0.9f) {  // stars
        uint32_t h = hash2(x, y * 3 + 11);
        if ((h & 0x3FF) < 5 && y < HZ - 3) {
          int s = (int) ((90 + ((h >> 10) & 127)) * (1 - L.day * 2.8f) * (1 - L.cover));
          if (s > 0) c = rgbi(s, s, s + 10) | c;
        }
      }
      float nv = nrow[((x + shift) / 2 + y / 3) & 127] / 255.0f;
      float a = smooth(thresh, thresh + 0.22f, nv) * fade * std::min(1.0f, L.cover * 3.5f + 0.15f);
      if (a > 0.02f) {
        uint16_t cc = bl(L.cloud_c, px::half(L.cloud_c), (int) (clampf((nv - thresh) * 2.2f, 0, 1) * 14 * L.cover));
        c = bl(c, cc, (int) (a * 30));
      }
      row[x] = c;
    }
  }
}
// wave ridges, far to near
struct Ridge {
  float yb, amp, lam, shift;
  uint16_t shade[24];
};
inline Ridge ridge[NRIDGE];
inline int16_t ridge_y[NRIDGE][W];

inline void sea_setup(float dt) {
  Look &L = look;
  float amp = clampf(L.wave * 3.1f, 0.5f, 15.0f);
  float seaK = 0.13f + 0.87f * L.day + 0.16f * L.moon;
  float g = L.cover * 0.6f;  // grey seas under cloud
  float nr = lerp(14, 44, g) * seaK, ng = lerp(62, 70, g) * seaK, nb = lerp(104, 82, g) * seaK + 6;
  int hr, hg, hb;
  px::unpack(L.hor, hr, hg, hb);
  for (int i = 0; i < NRIDGE; i++) {
    Ridge &R = ridge[i];
    float k = (float) i / (NRIDGE - 1);
    R.yb = HZ + 3 + i * 3.0f + i * i * 1.05f;
    R.amp = amp * (0.12f + 0.88f * powf(k, 1.25f));
    R.lam = (34 + i * 24) * clampf(L.per / 8.0f, 0.75f, 1.5f);
    R.shift += dt * (0.8f + i * 0.42f);  // px per second: far water barely moves, the nearest about 4
    float far = (1 - k) * (1 - k) * 0.75f;  // far water takes the horizon colour
    float fogk = L.fog * (1 - k * 0.75f);
    for (int s = 0; s < 24; s++) {
      float d = s / 23.0f, m = 1.18f - 0.42f * smooth(0, 1, d);  // crest light, face darker
      float r = lerp(nr * m, hr * 0.8f, far), gg = lerp(ng * m, hg * 0.86f, far), b = lerp(nb * m, hb * 0.92f, far);
      R.shade[s] = bl(rgbi(r, gg, b), L.fog_c, (int) (fogk * 32));
    }
    for (int x = 0; x < W; x++) {
      float u = (x + R.shift) / R.lam * TWO_PI + i * 1.9f;
      R.yb += 0;
      ridge_y[i][x] = (int16_t) lroundf(R.yb - R.amp * (sinf(u) + 0.22f * sinf(u * 2.7f + i)));
    }
  }
}
inline void draw_ridge(int i, int sun_x, bool glitter) {
  Ridge &R = ridge[i];
  Look &L = look;
  int y_end = i + 1 < NRIDGE ? (int) (ridge[i + 1].yb + ridge[i + 1].amp * 1.3f) + 2 : SH;
  float foam = clampf((L.wind - 13) / 30.0f, 0, 0.6f) * (0.4f + 0.6f * i / (NRIDGE - 1));
  int cell = 5 + i, sh = (int) floorf(R.shift);
  uint16_t white = bl(lit(0xF0F4F4), L.fog_c, (int) (L.fog * (1 - i / 10.0f) * 32));
  int span = std::max(6, y_end - (int) (R.yb - R.amp));
  for (int x = 0; x < W; x++) {
    int y0 = ridge_y[i][x];
    for (int y = i == 0 ? HZ + 1 : std::max(HZ + 1, y0); y < std::min(SH, y_end); y++) {
      int s = y <= y0 ? 0 : (y - y0) * 23 / span;
      px::buf[y * W + x] = R.shade[s > 23 ? 23 : s];
    }
    int wx = x + sh;
    bool crest = x > 0 && x < W - 1 && ridge_y[i][x] <= ridge_y[i][x - 1] && ridge_y[i][x] <= ridge_y[i][x + 1];
    int cw = ((wx % cell) + cell) % cell, ci = (wx - cw) / cell;
    if (foam > 0 && hashf(ci, i * 13 + 5) < foam && cw < 2 + (int) (hash2(ci, i) % (unsigned) (cell - 2))) {  // whitecaps ride with the wave
      blend(x, y0, white, 24);
      if (i >= 4 && cw > 0 && L.wind > 20) blend(x, y0 + 1, white, 12);
    } else if (glitter && abs(x - sun_x) < 8 + i * 3 && (hash2(wx / 2, i * 7) & 3) == 0) {
      int a = (int) (26 * (L.day > 0.3f ? (1 - L.cover) : L.moon));
      uint16_t gc = L.day > 0.3f ? rgbi(255, 240, 200) : rgbi(200, 210, 230);
      blend(x, y0, gc, a), blend(x + 1, y0, gc, a * 2 / 3);
      if (crest) blend(x, y0 + 1, gc, a / 2);
    }
  }
}
inline void draw_boat(Race *r, float bx, float by, float pitch) {
  Look &L = look;
  float cp = cosf(pitch), sp = sinf(pitch);
  const float SC = 1.35f;
  auto X = [&](float lx, float ly) { return bx + (lx * cp - ly * sp) * SC; };
  auto Y = [&](float lx, float ly) { return by - (lx * sp + ly * cp) * SC; };
  auto T = [&](float ax, float ay, float bx_, float by_, float cx, float cy, uint16_t c) {
    tri(X(ax, ay), Y(ax, ay), X(bx_, by_), Y(bx_, by_), X(cx, cy), Y(cx, cy), c);
  };
  auto Ln = [&](float ax, float ay, float bx_, float by_, uint16_t c) {
    px::line((int) lroundf(X(ax, ay)), (int) lroundf(Y(ax, ay)), (int) lroundf(X(bx_, by_)), (int) lroundf(Y(bx_, by_)), c);
  };
  static const uint32_t HULLS[5] = {0xB8322A, 0x1F4E8C, 0xE8E4D8, 0x1E6B58, 0xD08A22};
  uint32_t hc = HULLS[hash2(r->comps[0].name[0] + r->comps[0].name[3] * 7, 5) % 5];
  uint16_t hull = lit(hc), deck = lit(0xD8D2C0), sail = lit(0xEEE8D8), sail2 = lit(0xD9D2C0), spar = lit(0x5A4A3A), wire = lit(0x707880);
  float w = L.wind;
  // hull: stern to bow, waterline at ly = 0 (drawn a little below so the sea can cover it)
  T(-21, 6, 24, 6.5f, 17, -3, hull), T(-21, 6, 17, -3, -19, -3, hull);
  T(-21, 6, 24, 6.5f, 24, 7.5f, deck), T(-21, 6, 24, 7.5f, -21, 7, deck);
  Ln(-20, 2.2f, 19.5f, 2.6f, lit(0xF4F0E4));  // boot stripe
  T(-9, 7, 6, 7, 6, 10, lit(0xF2EEE2)), T(-9, 7, 6, 10, -8, 10, lit(0xF2EEE2));  // cabin
  uint16_t port = L.day < 0.4f ? rgbi(255, 206, 120) : lit(0x2A3A4A);
  px::put((int) lroundf(X(-4, 8.6f)), (int) lroundf(Y(-4, 8.6f)), port);
  px::put((int) lroundf(X(1, 8.6f)), (int) lroundf(Y(1, 8.6f)), port);
  // rig
  float top = 50, mh = w > 32 ? 28 : w > 22 ? 38 : 48;  // reefs
  Ln(2, 7, 2, top, spar), Ln(2.6f, 7, 2.6f, top, spar);
  Ln(-20.5f, 7, 2, top, wire), Ln(24, 7.5f, 2, top, wire);
  bool slack = w < 3.5f;
  float belly = slack ? 0 : 3.2f;
  T(1.5f, mh, 1.5f, 11, -17, 11, sail), T(1.5f, mh, -17, 11, -6 - belly, (mh + 11) * 0.5f + 3, sail);  // main
  Ln(1.5f, 10.5f, -18, 10.5f, spar);
  if (w > 30) {
    T(3.5f, 26, 15, 8, 5, 8.5f, sail2);  // storm jib
  } else {
    T(3.5f, 34, 14, 8, 5, 8.5f, sail2);                                         // staysail
    T(3.5f, 46, 23.5f, 8.2f, 12 + belly, 20, sail), T(3.5f, 46, 12 + belly, 20, 8, 12, sail);  // jib
    Ln(3.5f, 46, 23.5f, 8.2f, sail2);
  }
  // helm
  px::rect((int) lroundf(X(-15, 11)), (int) lroundf(Y(-15, 11)), 2, 2, lit(0xE0B090));
  px::rect((int) lroundf(X(-15, 9)), (int) lroundf(Y(-15, 9)), 2, 3, lit(0xE8C020));
  // masthead pennant and light
  int mx = (int) lroundf(X(2, top)), my = (int) lroundf(Y(2, top));
  px::hline(mx - 4, my, 4, lit(0xD03020));
  if (L.day < 0.4f) {
    px::put(mx, my - 1, rgbi(255, 250, 230));
    for (int j = -3; j <= 3; j++)
      for (int i = -3; i <= 3; i++)
        if (i * i + j * j <= 10) px::add_light(mx + i, my - 1 + j, 16, 14, 10);
  }
}
inline void weather_fx(float dt, bool land) {
  Look &L = look;
  if (L.fog > 0.05f)  // a veil thickening toward the horizon
    for (int y = HZ - 34; y < SH; y++) {
      float k = y < HZ ? (y - (HZ - 34)) / 34.0f : 1 - (y - HZ) / (float) (SH - HZ) * 0.8f;
      int a = (int) (L.fog * k * 26);
      if (a <= 0) continue;
      uint16_t *row = px::buf + y * W;
      for (int x = 0; x < W; x++) row[x] = bl(row[x], L.fog_c, a);
    }
  if (!L.precip) return;
  bool snow = L.precip == 2;
  int n = snow ? 70 : 46;
  float drift = clampf(L.wind, 0, 40) * (snow ? 0.5f : 1.2f);
  uint16_t c = snow ? lit(0xF4F6FA, 1.1f) : bl(L.fog_c, 0xFFFF, 8);
  for (int i = 0; i < n; i++) {
    Flake &f = flakes[i];
    if (f.v == 0 || f.y > SH || f.x < -12) f.x = px::frange(0, W + 60), f.y = f.v == 0 ? px::frange(0, SH) : -4, f.v = snow ? px::frange(7, 15) : px::frange(55, 80);
    f.y += f.v * dt, f.x -= drift * dt;
    int x = (int) f.x, y = (int) f.y;
    if (snow) {
      px::put(x, y, c);
      if (i % 3 == 0) px::put(x + 1, y, c);
    } else {
      for (int k = 0; k < 4; k++) blend(x + k / 2, y - k, c, 16);
    }
  }
}
inline void sky_objects() {
  Look &L = look;
  if (L.sun_el > -3 && L.cover < 0.92f) {
    int sx = 186, sy = (int) clampf(HZ - 2 - L.sun_el * 1.5f, 12, HZ + 3);
    float k = (1 - L.cover * 0.8f);
    for (int j = -16; j <= 16; j++)
      for (int i = -16; i <= 16; i++) {
        int d2 = i * i + j * j;
        if (d2 > 256 || sy + j > HZ) continue;
        int a = (int) ((1 - sqrtf((float) d2) / 16.0f) * 90 * k);
        px::add_light(sx + i, sy + j, a, (int) (a * 0.8f), (int) (a * 0.5f));
      }
    for (int j = -4; j <= 4; j++)
      for (int i = -4; i <= 4; i++)
        if (i * i + j * j <= 18 && sy + j <= HZ) blend(sx + i, sy + j, rgbi(255, 246, 214), (int) (32 * k));
  }
  if (L.moon_el > 0 && L.day < 0.6f && L.cover < 0.9f) moon_disc(54, (int) clampf(HZ - 6 - L.moon_el * 1.3f, 14, HZ - 8), 5);
}
inline void paint_sky(float dt, Race *r) {
  cloud_x += dt * (0.6f + look.wind * 0.05f);  // clouds: about a pixel a second
  uint32_t key = hash2((int) (look.sun_el * 4), (int) (look.cover * 50)) ^ hash2(look.hor, look.zen);
  if ((int) cloud_x != sky_shift || key != sky_key) sky_shift = (int) cloud_x, sky_key = key, build_sky(sky_shift);
  memcpy(px::buf, sky, W * (HZ + 1) * 2);
  sky_objects();
  if (look.thunder) {  // one soft flash in the cloud now and then
    uint32_t now = esphome::millis();
    if (now > next_flash) flash_until = now + 160, next_flash = now + px::irange(9000, 22000);
    if (now < flash_until) {
      int cx = 40 + (int) (hash2(next_flash, 1) % 160);
      for (int y = 8; y < HZ - 8; y++)
        for (int x = cx - 40; x < cx + 40; x++) {
          int d = abs(x - cx) + abs(y - 40);
          if (d < 46) blend(x, y, rgbi(230, 232, 255), (46 - d) / 4);
        }
    }
  }
}
inline void scene_text(Race *r) {
  char a[64], b[64];
  snprintf(a, sizeof a, "%s", r->where);
  b[0] = 0;
  char *comma = strchr(a, ',');
  if (comma) {
    snprintf(b, sizeof b, "%s", comma + (comma[1] == ' ' ? 2 : 1));
    *comma = 0;
  }
  shadow_text(4, 4, a, px::hex(0xEEF2F6));
  if (b[0]) shadow_text(4, 14, b, px::hex(0xC2CCD8));
  if (r->ncomp) {
    snprintf(a, sizeof a, "1 %s  %s", r->comps[0].full, r->comps[0].boat);
    shadow_text(4, SH - 11, a, px::hex(0xFFD05A));
  }
}
inline void draw_sea_scene(Race *r, float dt) {
  paint_sky(dt * 0.5f, r);
  sea_setup(dt * 0.5f * (8.0f / look.per + 0.5f) * 0.67f);
  px::hline(0, HZ, W, bl(ridge[0].shade[8], look.hor, 12));
  bool glitter = (look.sun_el > 0 && look.cover < 0.8f) || (look.day < 0.3f && look.moon > 0.2f);
  int gx = look.day > 0.3f ? 186 : 54;
  int bxi = 112;
  for (int i = 0; i < NRIDGE; i++) {
    draw_ridge(i, gx, glitter);
    if (i == BOAT_RIDGE && r->ncomp) {
      float y = ridge_y[i][bxi], slope = (ridge_y[i][bxi + 14] - ridge_y[i][bxi - 14]) / 28.0f;
      float moving = nz(r->comps[0].sog, 4);
      draw_boat(r, bxi, y + 6, -atanf(slope) * 0.75f);
      if (moving > 2) {  // bow wave and wake, on the water
        uint16_t wh = lit(0xF0F4F4);
        for (int k = 0; k < 5; k++) px::put(bxi + 24 + k, ridge_y[i][bxi + 24 + k] + 8 - (k == 1), wh);
        for (int k = 0; k < 30; k += 2 + (k > 10)) px::put(bxi - 28 - k, ridge_y[i][std::max(0, bxi - 28 - k)] + 9, wh);
      }
    }
  }
  if (look.day < 0.4f && r->ncomp) {  // cabin light on the water
    for (int k = 0; k < 10; k += 2) blend(bxi - 2 + (k & 2), ridge_y[BOAT_RIDGE + 1][bxi] + 6 + k, rgbi(255, 206, 120), 10 - k / 2);
  }
  weather_fx(dt, false);
  scene_text(r);
}

// mushing
inline void spruce(int x, int y, int h, uint16_t green, uint16_t snow) {
  px::vline(x, y - 2, 3, px::half(green));
  for (int t = 0; t < h; t++) {
    int w = 1 + (t * 2 / 3) % 4 + t / 5;
    px::hline(x - w, y - h + t - 2, 2 * w + 1, green);
    if (t % 3 == 0) px::hline(x - w, y - h + t - 2, w, snow);
  }
}
inline int team_ox = 0, team_oy = 0;
inline void tp(int x, int y, int w, int h, uint16_t c) { px::rect(team_ox + x * 2, team_oy + y * 2, w * 2, h * 2, c); }
inline void dog(int x, int y, int frame, uint16_t coat, uint16_t dark) {  // feet at y, nose toward +x (team units)
  tp(x, y - 5, 7, 3, coat);
  tp(x + 6, y - 7, 3, 3, coat), tp(x + 9, y - 6, 1, 1, dark), tp(x + 6, y - 8, 1, 1, coat);
  tp(x - 1, y - 6, 1, 1, coat), tp(x - 2, y - 7, 1, 1, coat);
  tp(x + 1, y - 4, 4, 1, dark);  // harness
  if (frame == 0) tp(x + 1, y - 2, 1, 2, dark), tp(x + 5, y - 2, 1, 2, dark);
  else if (frame == 1) tp(x, y - 2, 1, 1, dark), tp(x - 1, y - 1, 1, 1, dark), tp(x + 6, y - 2, 1, 1, dark), tp(x + 7, y - 1, 1, 1, dark);
  else tp(x + 2, y - 2, 1, 1, dark), tp(x + 3, y - 1, 1, 1, dark), tp(x + 4, y - 2, 1, 1, dark);
}
inline void draw_snow_scene(Race *r, float dt) {
  Look &L = look;
  paint_sky(dt * 0.5f, r);
  // far range
  uint16_t mtn = bl(lit(0x8C9AB2), L.hor, 12), cap = bl(lit(0xEEF2F8), L.hor, 6);
  for (int x = 0; x < W; x++) {
    float n = noise[(x * 2 + 40) & 127] / 255.0f * 16 + noise[((x * 5) & 127) + 128 * 9] / 255.0f * 7;
    int top = HZ - 4 - (int) n;
    for (int y = top; y <= HZ; y++) px::put(x, y, y < top + 5 + (int) (hashf(x / 3, 2) * 3) ? cap : mtn);
  }
  // snow
  for (int y = HZ; y < SH; y++) {
    float k = (float) (y - HZ) / (SH - HZ);
    uint16_t c = bl(bl(lit(0xD4DEEC), L.hor, 10), lit(0xF2F5FA), (int) (k * 32));
    uint16_t *row = px::buf + y * W;
    for (int x = 0; x < W; x++) row[x] = c;
    if ((y - HZ) % 9 == 5)
      for (int x = 0; x < W; x++)
        if (hashf((x + y * 3) / 14, y) < 0.35f) row[x] = bl(c, lit(0xA8B8D0), 10);  // wind-packed drifts
  }
  uint16_t green = lit(0x24402E), snowc = lit(0xE8EEF6);
  for (int i = 0; i < 22; i++) {  // spruce along the far edge
    int x = (int) (hash2(i, 77) % W), d = hash2(i, 3) % 12;
    spruce(x, HZ + 4 + d, 9 + d / 2, bl(green, L.hor, 10 - d / 2), bl(snowc, L.hor, 8));
  }
  spruce(22, 140, 30, green, snowc), spruce(40, 134, 20, green, snowc), spruce(218, 142, 34, green, snowc);
  int ty = 166;  // the trail
  for (int x = 0; x < W; x++) blend(x, ty + 1, lit(0x90A4C0), 9), blend(x, ty + 2, lit(0x90A4C0), 5), blend(x, ty - 6, lit(0xA8B8D0), 5);
  Comp &c = r->comps[0];
  bool resting = r->ncomp && c.status == 'S';
  uint16_t dark = lit(0x282420);
  static const uint32_t COATS[4] = {0x8A7A68, 0x3A3632, 0xC8C0B0, 0x6A5038};
  team_oy = ty;
  if (resting) {
    // checkpoint cabin, smoke, the team bedded down on straw
    int cx = 150, cy = 146;
    px::rect(cx, cy - 22, 60, 22, lit(0x6A4630));
    for (int j = 0; j < 22; j += 4) px::hline(cx, cy - 22 + j, 60, lit(0x4E3222));
    for (int j = 0; j < 13; j++) px::hline(cx - 5 + j, cy - 23 - j, 70 - 2 * j, j < 4 ? snowc : lit(0xDCE4EE));
    px::rect(cx + 10, cy - 16, 10, 8, L.day < 0.5f ? rgbi(255, 200, 110) : lit(0x34485C));
    px::vline(cx + 15, cy - 16, 8, lit(0x4E3222)), px::hline(cx + 10, cy - 12, 10, lit(0x4E3222));
    px::rect(cx + 38, cy - 15, 10, 15, lit(0x3A2618));
    px::rect(cx + 46, cy - 40, 4, 8, lit(0x4A4A4E));
    if (L.day < 0.5f)
      for (int j = -12; j <= 14; j++)
        for (int i = -14; i <= 14; i++)
          if (i * i + j * j < 190) px::add_light(cx + 15 + i, cy - 12 + j, 13, 9, 3);
    for (int k = 0; k < 9; k++) {  // smoke rises a few pixels a second
      float ph = fmodf(t_s * 0.1f + k / 9.0f, 1.0f);
      int sx = cx + 48 - (int) (ph * ph * (6 + L.wind * 0.6f)), sy = cy - 42 - (int) (ph * 34);
      int a = (int) ((1 - ph) * 12);
      for (int j = -1; j <= 1; j++)
        for (int i = -1 - (int) (ph * 3); i <= 1 + (int) (ph * 3); i++) blend(sx + i, sy + j, lit(0xC8CCD4), a);
    }
    team_ox = 24;
    for (int i = 0; i < 10; i++) {  // curled up, nose to tail
      int x = 6 + (i / 2) * 12 + (i & 1) * 5, y = -2 + (i & 1) * 5;
      tp(x - 2, y + 1, 10, 1, lit(0xC8B060)), tp(x - 1, y + 2, 8, 1, lit(0xB09848));
      uint16_t coat = lit(COATS[hash2(i, 9) & 3]);
      tp(x, y - 2, 6, 3, coat), tp(x + 5, y - 3, 1, 1, coat), tp(x + 1, y - 3, 2, 1, coat);
    }
    tp(66, -1, 14, 1, dark), tp(68, -5, 10, 3, lit(0x2E5A8A)), tp(68, -6, 10, 1, lit(0xD8B040)), tp(79, -9, 1, 9, lit(0x8A5A30));
  } else if (r->ncomp) {
    team_x += dt * 4.0f;  // crosses the view in about a minute and a half
    if (team_x > W + 60) team_x = -190;
    team_ox = (int) team_x;
    int fr = (int) (t_s * 2.5f);
    tp(20, -4, 68, 1, dark);  // gangline
    for (int i = 11; i >= 0; i--) {
      int x = 24 + (i / 2) * 11 + (i & 1) * 3, y = 1 - (i & 1) * 2;
      uint16_t coat = lit(COATS[hash2(i, 9) & 3], (i & 1) ? 0.8f : 1.0f);
      dog(x, y, (fr + i / 2) % 3, coat, dark);
    }
    // sled and musher
    tp(0, 1, 20, 1, dark), tp(20, 0, 1, 1, dark), tp(21, -1, 1, 1, dark);
    tp(4, -4, 14, 4, lit(0x2E5A8A)), tp(4, -5, 14, 1, lit(0xD8B040));
    tp(1, -9, 1, 10, lit(0x8A5A30));
    tp(-3, -6, 2, 7, lit(0x30343C));                                  // legs
    tp(-4, -12, 4, 7, lit(0xC02A22));                                 // parka
    tp(-3, -15, 3, 3, lit(0xE0B090)), tp(-4, -16, 4, 1, lit(0x8A6A40)), tp(-4, -15, 1, 2, lit(0x8A6A40));
    tp(0, -10, 2, 1, lit(0xC02A22));
    if (L.day < 0.4f) {  // headlamp on the team
      tp(0, -14, 1, 1, rgbi(255, 250, 220));
      for (int k = 0; k < 150; k++)
        for (int j = -4 - k / 14; j <= 4 + k / 14; j++) px::add_light(team_ox + 2 + k, ty - 14 + j + k / 16, (150 - k) / 12, (150 - k) / 14, (150 - k) / 22);
    }
    for (int k = 0; k < 6; k++) blend(team_ox - 8 - k * 3, ty + 1 - (int) (hash2(k, fr) & 1), snowc, 20 - k * 3);
  }
  weather_fx(dt, true);
  scene_text(r);
}

// ---- standings and card --------------------------------------------------------------------------------
static const int ROWS = 14, ROW_H = 12, TAB_Y = 17;
inline void draw_table(Race *r) {
  px::rect(0, 0, W, SH, px::hex(0x08111A));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C);
  char b[48], n[16];
  int pages = std::max(1, (r->ncomp + ROWS - 1) / ROWS);
  page = std::max(0, std::min(page, pages - 1));
  bool mush = r->kind != 'S';
  px::text(3, 4, "NAME", faint), rtext(165, 4, mush ? "AT" : "TO GO", faint);
  rtext(208, 4, "GAP", faint), rtext(W - 3, 4, spd_unit(r), faint);
  px::hline(0, 14, W, px::hex(0x22364A));
  for (int k = 0; k < ROWS; k++) {
    int i = page * ROWS + k;
    if (i >= r->ncomp) break;
    Comp &c = r->comps[i];
    int y = TAB_Y + k * ROW_H;
    bool out = c.status == 'X';
    uint16_t col = out ? faint : i < 3 ? medal(i + 1) : white;
    if (k & 1) px::rect(0, y - 2, W, ROW_H, px::hex(0x0C1722));
    if (c.rank > 0) snprintf(b, sizeof b, "%d", c.rank), rtext(17, y, b, col);
    fit(22, y, c.name, col, 22 + 14 * 6);
    if (out) {
      rtext(W - 3, y, "RETIRED", faint);
      continue;
    }
    if (c.status == 'F') {
      rtext(W - 3, y, c.note[0] ? c.note : "FINISHED", dim);
      continue;
    }
    if (mush) fit(110, y, c.note, dim, 165);
    else if (!std::isnan(c.dtf)) rtext(165, y, commas(c.dtf, n, sizeof n), white);
    if (i == 0) rtext(208, y, "LEAD", faint);
    else if (!std::isnan(c.gap)) snprintf(b, sizeof b, "+%s", commas(c.gap, n, sizeof n)), rtext(208, y, b, dim);
    if (!std::isnan(c.sog)) snprintf(b, sizeof b, "%.1f", c.sog), rtext(W - 3, y, b, c.sog < 1 ? faint : dim);
  }
  if (pages > 1)
    for (int p = 0; p < pages; p++) px::rect(W / 2 - pages * 3 + p * 6, SH - 4, 3, 2, p == page ? white : faint);
  if (!r->ncomp) px::text_center(W / 2, 90, r->state == 'U' ? "NOT STARTED" : "NO STANDINGS", dim);
}
inline void latlon(char *b, size_t n, float lat, float lon) {
  float a = fabsf(lat), o = fabsf(fmodf(lon + 540, 360) - 180);
  snprintf(b, n, "%d*%02d'%c  %d*%02d'%c", (int) a, (int) ((a - (int) a) * 60), lat < 0 ? 'S' : 'N', (int) o, (int) ((o - (int) o) * 60),
           fmodf(lon + 540, 360) - 180 < 0 ? 'W' : 'E');
}
inline void draw_card(Race *r, Comp &c) {
  px::rect(0, 0, W, SH, px::hex(0x08111A));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C);
  char b[64], n[16];
  int idx = (int) (&c - r->comps);
  uint16_t col = c.status == 'X' ? faint : idx < 3 ? medal(idx + 1) : px::hex(0x8CC8FF);
  int x = 6;
  if (c.rank > 0) {
    snprintf(b, sizeof b, "%d", c.rank);
    px::text(6, 8, b, col, 3);
    x = 6 + px::text_width(b, 3) + 8;
  }
  int sc = px::text_width(c.full, 2) <= W - 4 - x ? 2 : 1;
  char nm[32];
  snprintf(nm, std::min((int) sizeof nm, (W - 4 - x) / (6 * sc) + 1), "%s", c.full);
  px::text(x, sc == 2 ? 8 : 11, nm, white, sc);
  snprintf(b, sizeof b, "%s%s%s", c.boat, c.flag[0] ? "  " : "", c.flag);
  fit(x, 26, b, dim);
  px::hline(6, 40, W - 12, px::hex(0x22364A));
  int y = 48;
  auto row = [&](const char *k, const char *v, uint16_t vc) {
    px::text(6, y, k, faint);
    fit(78, y, v, vc);
    y += 14;
  };
  latlon(b, sizeof b, c.lat, c.lon);
  row("POSITION", b, white);
  if (!std::isnan(c.sog)) snprintf(b, sizeof b, "%.1f %s", c.sog, spd_unit(r)), row("SPEED", b, white);
  if (!std::isnan(c.cog)) snprintf(b, sizeof b, "%d* %s", (int) c.cog, compass(c.cog)), row("COURSE", b, white);
  if (!std::isnan(c.dtf) && c.status != 'F') snprintf(b, sizeof b, "%s %s", commas(c.dtf, n, sizeof n), unit(r)), row("TO GO", b, white);
  if (idx == 0 && c.status != 'X') row("GAP", "LEADER", medal(1));
  else if (!std::isnan(c.gap)) snprintf(b, sizeof b, "+%s %s", commas(c.gap, n, sizeof n), unit(r)), row("GAP", b, white);
  if (!std::isnan(c.d24)) snprintf(b, sizeof b, "%s %s", commas(c.d24, n, sizeof n), unit(r)), row("24 H RUN", b, white);
  const char *st = c.status == 'X' ? "RETIRED" : c.status == 'F' ? "FINISHED" : c.status == 'S' ? "RESTING" : "RACING";
  if (c.note[0]) snprintf(b, sizeof b, "%s  %s", st, c.note);
  else snprintf(b, sizeof b, "%s", st);
  row("STATUS", b, c.status == 'X' ? px::hex(0xFF8A6A) : white);
  if (!std::isnan(c.age)) {
    float age = c.age + (esphome::millis() - r->rx) / 60000.0f;
    if (age < 120) snprintf(b, sizeof b, "%d MIN AGO", (int) age);
    else if (age < 2880) snprintf(b, sizeof b, "%d H AGO", (int) (age / 60));
    else snprintf(b, sizeof b, "%d DAYS AGO", (int) (age / 1440));
    row("REPORT", b, age > 720 ? px::hex(0xFF8A6A) : dim);
  }
  if (!std::isnan(c.cog) && c.status == 'R') {  // heading dial
    int cx = 204, cy = 84, rad = 20;
    for (int k = 0; k < 72; k++) px::put(cx + (int) lroundf(cosf(k * TWO_PI / 72) * rad), cy + (int) lroundf(sinf(k * TWO_PI / 72) * rad), px::hex(0x2C4258));
    px::text(cx - 2, cy - rad - 9, "N", faint);
    float a = c.cog * DEG;
    int tx = cx + (int) lroundf(sinf(a) * (rad - 4)), ty = cy - (int) lroundf(cosf(a) * (rad - 4));
    px::line(cx - (tx - cx) / 2, cy - (ty - cy) / 2, tx, ty, col);
    px::disc(tx, ty, 2, col);
  }
}

// ---- strip ----------------------------------------------------------------------------------------------
inline Race *last_finished() {
  for (int i = 0; i < nraces; i++)
    if (races[order[i]].state == 'F' && races[order[i]].pod[0][0]) return &races[order[i]];
  return nullptr;
}
inline void draw_strip(Race *r) {
  px::rect(0, SH, W, H - SH, px::hex(0x0A141E));
  px::hline(0, SH, W, px::hex(0x22364A));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C);
  char b[80], n[16];
  int y = SH + 4;
  if (!r) {
    px::text(3, y, rx_ms ? "NO RACES" : "WAITING FOR PC", dim);
    return;
  }
  int idx = 0;
  for (int i = 0; i < nraces; i++)
    if (&races[order[i]] == r) idx = i;
  // race, and which of how many
  int rx_ = W - 3;
  for (int i = nraces - 1; i >= 0 && nraces > 1; i--) rx_ -= 5, px::rect(rx_, y + 2, 3, 3, i == idx ? white : px::hex(0x3A4C60));
  if (r->state == 'L') snprintf(b, sizeof b, "DAY %d", (int) ((now_unix() - r->start) / 86400.0) + 1);
  else snprintf(b, sizeof b, "%s", r->state == 'U' ? "NEXT" : "FINAL");
  rx_ -= 6 + px::text_width(b);
  px::text(rx_, y, b, r->state == 'L' ? px::hex(0x7EE08A) : dim);
  fit(3, y, r->name, white, rx_ - 6);
  y += 10;
  if (r->state == 'U') {
    snprintf(b, sizeof b, "STARTS %s", r->when);
    px::text(3, y, b, white);
    char cd[24];
    countdown(cd, sizeof cd, r->start - now_unix());
    rtext(W - 3, y, cd, px::hex(0xFFD05A));
    y += 9;
    snprintf(b, sizeof b, "%s  %s %s", r->place, commas(r->total, n, sizeof n), unit(r));
    fit(3, y, b, dim);
    y += 9;
    Race *l = last_finished();
    if (l) {
      snprintf(b, sizeof b, "LAST  %s", l->name);
      fit(3, y, b, faint);
      y += 9;
      int x = 3;
      for (int i = 0; i < 3 && l->pod[i][0]; i++) {
        const char *nm = l->pod[i][1] == '.' && l->pod[i][2] == ' ' ? l->pod[i] + 3 : l->pod[i];
        snprintf(b, sizeof b, "%d %s", i + 1, nm);
        if (x + px::text_width(b) > W - 3) break;
        px::text(x, y, b, medal(i + 1));
        x += px::text_width(b) + 10;
      }
    }
    return;
  }
  if (r->state == 'F') {
    for (int i = 0; i < 3; i++, y += 9) {
      if (!r->pod[i][0]) continue;
      snprintf(b, sizeof b, "%d %s", i + 1, r->pod[i]);
      px::text(3, y, b, medal(i + 1));
      rtext(W - 3, y, r->pod_note[i], dim);
    }
    fit(3, y, r->place, faint);
    return;
  }
  if (!r->ncomp) {
    px::text(3, y, strcmp(r->src, "NO FEED") ? "NO POSITIONS YET" : "UNDER WAY  NO PUBLIC TRACKER", dim);
    fit(3, y + 9, r->place, faint);
    return;
  }
  Comp &a = r->comps[0];
  snprintf(b, sizeof b, "1 %s", a.name);
  px::text(3, y, b, medal(1));
  if (!std::isnan(a.dtf)) snprintf(b, sizeof b, "%s %s TO GO", commas(a.dtf, n, sizeof n), unit(r)), rtext(W - 3, y, b, white);
  y += 9;
  if (r->ncomp > 1 && r->comps[1].status != 'X') {
    Comp &s = r->comps[1];
    snprintf(b, sizeof b, "2 %s", s.name);
    px::text(3, y, b, medal(2));
    if (!std::isnan(s.gap)) snprintf(b, sizeof b, "+%s %s", commas(s.gap, n, sizeof n), unit(r)), rtext(W - 3, y, b, dim);
  }
  y += 9;
  std::string l;
  if (a.status == 'S') l = "LEADER RESTING  ";
  else if (!std::isnan(a.sog)) {
    snprintf(b, sizeof b, "LEADER %.1f %s", a.sog, spd_unit(r)), l = b;
    if (!std::isnan(a.cog)) snprintf(b, sizeof b, " %s", compass(a.cog)), l += b;
    l += "  ";
  }
  if (!std::isnan(a.d24)) snprintf(b, sizeof b, "24H %s %s", commas(a.d24, n, sizeof n), unit(r)), l += b;
  else if (a.note[0]) l += a.note;
  fit(3, y, l.c_str(), dim);
  y += 9;
  l.clear();
  if (r->has_wx) {
    if (!std::isnan(r->wind)) snprintf(b, sizeof b, "%s %d KT  ", compass(nz(r->wdir, 0)), (int) lroundf(r->wind)), l += b;
    if (!std::isnan(r->wave)) snprintf(b, sizeof b, "SEAS %d FT  ", (int) lroundf(r->wave * 3.281f)), l += b;
    if (!std::isnan(r->temp)) snprintf(b, sizeof b, "%d*F", (int) lroundf(r->temp * 1.8f + 32)), l += b;
  }
  float age = r->age + (esphome::millis() - r->rx) / 60000.0f;
  if (!std::isnan(a.age)) age = a.age + (esphome::millis() - r->rx) / 60000.0f;
  if (age < 100) snprintf(b, sizeof b, "%dM", (int) age);
  else snprintf(b, sizeof b, "%dH", (int) (age / 60 + 0.5f));
  int ax = W - 3 - px::text_width(b);
  px::text(ax, y, b, age > 360 ? px::hex(0xFF8A6A) : faint);
  fit(3, y, l.c_str(), dim, ax - 6);
}

// ---- data ---------------------------------------------------------------------------------------------------
inline float fnum(const std::string &s) { return s.empty() ? NAN : strtof(s.c_str(), nullptr); }
inline void scopy(char *dst, size_t n, const std::string &s) { snprintf(dst, n, "%s", s.c_str()); }
inline void update(const std::string &data) {
  if (!races) return;
  size_t pos = 0;
  static std::string f[20];
  bool got = false;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    int n = px::split(line, f, 20);
    if (n < 2) continue;
    got = true;
    if (f[0] == "now") {
      unix_time = strtod(f[1].c_str(), nullptr), unix_ms = esphome::millis();
    } else if (f[0] == "races") {
      bool keep[MAXR] = {};
      nraces = 0;
      size_t p = 0;
      while (p <= f[1].size() && nraces < MAXR) {
        size_t e = f[1].find(',', p);
        if (e == std::string::npos) e = f[1].size();
        std::string id = f[1].substr(p, e - p);
        p = e + 1;
        if (id.empty()) continue;
        Race *r = find(id.c_str());
        if (!r) {
          for (int i = 0; i < MAXR && !r; i++)
            if (!races[i].used && !keep[i]) r = &races[i];
          for (int i = 0; i < MAXR && !r; i++)  // every slot taken: reuse one that is no longer listed
            if (!keep[i] && f[1].find(races[i].id) == std::string::npos) r = &races[i];
          if (!r) continue;
          memset(r, 0, sizeof(Race));
          r->used = true, r->kind = 'S', r->state = 'U';
          scopy(r->id, sizeof r->id, id);
        }
        keep[r - races] = true;
        order[nraces++] = (int) (r - races);
      }
      for (int i = 0; i < MAXR; i++)
        if (!keep[i]) races[i].used = false;
    } else {
      Race *r = find(f[1].c_str());
      if (!r) continue;
      if (f[0] == "race" && n >= 12) {
        scopy(r->name, sizeof r->name, f[2]);
        r->kind = f[3].empty() ? 'S' : f[3][0], r->state = f[4].empty() ? 'U' : f[4][0];
        r->start = strtod(f[5].c_str(), nullptr), r->end = strtod(f[6].c_str(), nullptr);
        r->total = fnum(f[7]), r->age = nz(fnum(f[9]), 0);
        scopy(r->src, sizeof r->src, f[8]), scopy(r->when, sizeof r->when, f[10]), scopy(r->place, sizeof r->place, f[11]);
        r->rx = esphome::millis(), r->has_wx = false;
        memset(r->pod, 0, sizeof r->pod), memset(r->pod_note, 0, sizeof r->pod_note);
      } else if (f[0] == "win" && n >= 10) {
        for (int i = 0; i < 8; i++) r->win[i] = nz(fnum(f[2 + i]), 0);
      } else if (f[0] == "crs" && n >= 3) {
        r->ncrs = 0;
        const char *p = f[2].c_str();
        while (*p && r->ncrs < MAXP) {
          char *e;
          float la = strtof(p, &e);
          if (e == p || *e != ',') break;
          float lo = strtof(e + 1, &e);
          r->crs[r->ncrs][0] = la, r->crs[r->ncrs][1] = lo, r->ncrs++;
          p = e;
          while (*p == ' ') p++;
        }
      } else if (f[0] == "wx" && n >= 16) {
        r->wind = fnum(f[2]), r->wdir = fnum(f[3]), r->gust = fnum(f[4]), r->wave = fnum(f[5]), r->wper = fnum(f[6]);
        r->wvdir = fnum(f[7]), r->temp = fnum(f[8]), r->cloud = fnum(f[9]), r->wcode = fnum(f[10]), r->vis = fnum(f[11]);
        r->sun_el = fnum(f[12]), r->moon_el = fnum(f[13]), r->phase = fnum(f[14]);
        scopy(r->where, sizeof r->where, f[15]);
        r->has_wx = true;
      } else if (f[0] == "pod" && n >= 5) {
        int k = atoi(f[2].c_str()) - 1;
        if (k >= 0 && k < 3) scopy(r->pod[k], 16, f[3]), scopy(r->pod_note[k], 16, f[4]);
      } else if (f[0] == "cmp" && n >= 18) {
        int i = atoi(f[2].c_str());
        if (i < 0 || i >= MAXC) continue;
        Comp &c = r->comps[i];
        c.rank = (int16_t) atoi(f[3].c_str());
        scopy(c.name, sizeof c.name, f[4]), scopy(c.full, sizeof c.full, f[5]), scopy(c.boat, sizeof c.boat, f[6]);
        scopy(c.flag, sizeof c.flag, f[7]);
        c.lat = nz(fnum(f[8]), 0), c.lon = nz(fnum(f[9]), 0), c.sog = fnum(f[10]), c.cog = fnum(f[11]), c.dtf = fnum(f[12]);
        c.gap = fnum(f[13]), c.d24 = fnum(f[14]), c.status = f[15].empty() ? 'R' : f[15][0], c.age = fnum(f[16]);
        scopy(c.note, sizeof c.note, f[17]);
        if (i >= r->ncomp) r->ncomp = i + 1;
      } else if (f[0] == "end" && n >= 3) {
        r->ncomp = std::max(0, std::min(MAXC, atoi(f[2].c_str())));
        if (card >= r->ncomp && r == selected()) card = -1;
      }
    }
  }
  if (got) rx_ms = esphome::millis();
}

inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

inline bool view_ok(Race *r, int v) {
  if (!r) return v == 0;
  if (r->state == 'L') return v != 1 || r->ncomp > 0;
  return v == 0 || (v == 2 && r->ncomp > 0);
}
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  Race *r = selected();
  if (!r) return;
  if (e == px::TAP && card >= 0) {
    card = -1;
    return;
  }
  if (e == px::TAP && px::event_y >= SH) {  // the race name: next race
    int idx = 0;
    for (int i = 0; i < nraces; i++)
      if (&races[order[i]] == r) idx = i;
    r = &races[order[(idx + 1) % nraces]];
    snprintf(sel_id, sizeof sel_id, "%s", r->id);
    card = -1, page = 0, fleet_zoom = false;
    if (!view_ok(r, view)) view = 0;
    return;
  }
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    card = -1;
    for (int k = 0; k < 3; k++) {
      view = (view + (e == px::SWIPE_LEFT ? 1 : 2)) % 3;
      if (view_ok(r, view)) break;
    }
    return;
  }
  if (view == 2) {
    if (e == px::SWIPE_UP) page++;
    else if (e == px::SWIPE_DOWN) page = std::max(0, page - 1);
    else if (e == px::TAP) {
      int k = (px::event_y - TAB_Y + 2) / ROW_H, i = page * ROWS + k;
      if (px::event_y >= TAB_Y - 2 && k < ROWS && i < r->ncomp) card = i;
    }
  } else if (view == 0 && e == px::TAP) {
    ensure_map(r, r->state == 'L' ? 0 : 58);
    float best = 11 * 11;
    int hit = -1;
    for (int i = 0; i < r->ncomp; i++) {
      float x, y;
      proj.xy(r->comps[i].lat, r->comps[i].lon, x, y);
      float d = (x - px::event_x) * (x - px::event_x) + (y - px::event_y) * (y - px::event_y);
      if (d < best) best = d, hit = i;
    }
    if (hit >= 0) card = hit;
    else if (r->state == 'L') fleet_zoom = !fleet_zoom;
  } else if (view == 1 && e == px::TAP && r->ncomp) {
    card = 0;
  }
}

// ---- entry points ------------------------------------------------------------------------------------------
// Boot only asks for a start; the buffers (all in PSRAM) are taken on the first frame, and a failed
// allocation is tried again later instead of drawing through a null pointer.
inline bool want_start = false, ready = false;
inline void init() { want_start = true; }
inline bool start() {
  auto ps = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); };
  if (!races) {
    races = (Race *) ps(sizeof(Race) * MAXR);
    if (races) memset(races, 0, sizeof(Race) * MAXR);
  }
  if (!mapbg) mapbg = (uint16_t *) ps(W * SH * 2);
  if (!sky) sky = (uint16_t *) ps(W * (HZ + 1) * 2);
  if (!noise) noise = (uint8_t *) ps(128 * 64);
  if (!races || !mapbg || !sky || !noise) return false;
  make_noise();
  for (auto &fl : flakes) fl.v = 0;
  last_ms = esphome::millis();
  return true;
}

inline uint32_t stat_us = 0, stat_max = 0, stat_n = 0, stat_at = 0;

inline void frame() {
  if (!ready) {
    if (!want_start || !px::buf || esphome::millis() < 1500 || frame_no++ % 25) return;
    if (!(ready = start())) return;
  }
  uint32_t t0 = esphome::micros();
  uint32_t now = esphome::millis();
  float dt = clampf((now - last_ms) / 1000.0f, 0.0f, 0.25f);
  last_ms = now;
  frame_no++;
  t_s += dt;
  handle_touch();
  if (rx_ms && now - rx_ms > 6 * 3600000u) nraces = 0, rx_ms = 0;
  Race *r = selected();
  if (r && !view_ok(r, view)) view = 0;
  if (!r) {
    px::rect(0, 0, W, SH, px::hex(0x08111A));
    px::text_center(W / 2, 84, "RACE TRACKER", px::hex(0x9AAABB), 2);
  } else if (card >= 0 && card < r->ncomp) {
    draw_card(r, r->comps[card]);
  } else if (view == 2) {
    draw_table(r);
  } else if (view == 1) {
    if (frame_no % 25 == 1 || sky_key == 0) update_look(r);
    if (r->kind == 'S') draw_sea_scene(r, dt);
    else draw_snow_scene(r, dt);
  } else {
    draw_map(r);
  }
  draw_strip(r);
  px::present();
  uint32_t us = esphome::micros() - t0;
  stat_us += us, stat_n++;
  if (us > stat_max) stat_max = us;
  if (now - stat_at > 60000) {
    if (stat_n) ESP_LOGI("racetracker", "frame avg %u us, max %u us (%u frames)", (unsigned) (stat_us / stat_n), (unsigned) stat_max, (unsigned) stat_n);
    stat_us = stat_max = stat_n = 0;
    stat_at = now;
  }
}

}  // namespace racetracker

#pragma GCC pop_options
