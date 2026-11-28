// Cupola: the view down from the International Space Station's window, right now.
// Still camera in the cupola. The ground below is drawn from the station's real position and drifts past in the
// true direction at the true rate (north is up; about one screen pixel a second). Land colours and relief, coasts
// and ice come from the baked Natural Earth map; day and night follow the real Sun, so the terminator slides
// across 16 times a day; cities light up on the night side; real cloud (NOAA's hourly infrared mosaic) lies over
// it with shadows; lightning blooms where GOES sees flashes; the auroral oval glows green when Kp is up; the Sun
// glints off the sea.
// Views (swipe sideways): straight down / toward the horizon ahead, with the limb, its glow and stars / world map
// with the track, day and night. Tap: names of cities, regions and seas on or off. Swipe down: hide the strip;
// nothing else moves, the picture just continues where the strip was. Swipe up: bring it back (remembered).
// Strip: what is below, what is coming and when, position, altitude and speed, the next orbital sunrise or
// sunset, Kp, the next pass over Portland, Maine.
// Drawn at 240x240, shown at 2x through pixels.h (no LVGL). The ground is repainted a band of rows per frame into
// a back buffer a few pixels larger than the window and swapped every couple of seconds; in between, every frame
// shows the painted ground slid by the fraction of a pixel it has really moved (blended between neighbours), so it
// glides instead of stepping. Lights and names are painted into the ground, so they move with it. Data from companion/sensecap/cupola.py
// through the set_cupola action (tab-separated lines):
//   now unix | src state age_h | trk t0 step "lat,lon,alt ..." | spd kmh | sun lat lon kind epoch lit
//   lbl text | nxt text epoch | pass kind start max_el dir dir when | kp v | home lat lon name
//   orb t0 step "lat,lon,lit ..." | cld id lat0 lon0 dlat dlon rows cols age | c id row chars | fl "dt,lat,lon ..."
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

// The ground is the hot loop: build this file at -O2 (ESPHome builds at -Os).
#pragma GCC push_options
#pragma GCC optimize("O2")

namespace cupola {

static_assert(px::W == 240 && px::H == 240, "cupola.h must be included before pixels.h");

#include "cupola_map.h"

// ---- constants -------------------------------------------------------------------------------------
static const int W = 240, H = 240, SH = 190;
static const int MARG = 4, GW = W + 2 * MARG, GHMAX = H + 2 * MARG;   // painted ground: the view plus a margin
static const int NS = 4, NX = GW / NS + 1, NY = GHMAX / NS + 2;       // projection nodes every 4 px
static const int ROWS_PER_FRAME = 10;
static const float PI = 3.14159265f, DEG = 0.017453293f, RAD = 57.29578f, RE = 6371.0f;
static const float F_DOWN = 64.0f, F_AHEAD = 171.0f, PITCH = 38.0f * DEG;
inline float CX = 120.0f, CY = 95.0f;                                 // where the camera looks, on screen
inline int vh = SH, win_r = 134, MAP_Y = 24;                          // view height, round window radius, map top
inline bool strip_on = true;
static const int CLN = 128;                                           // cloud patch side
static const float NOISE_PER_DEG = 15.0f;

struct V3 {
  float x, y, z;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 unit(V3 a) {
  float k = 1.0f / sqrtf(dot(a, a) + 1e-12f);
  return a * k;
}
inline V3 ll(float lat, float lon) {
  float c = cosf(lat * DEG);
  return {c * cosf(lon * DEG), c * sinf(lon * DEG), sinf(lat * DEG)};
}
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline int clampi(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
inline float smooth(float a, float b, float v) {
  float t = clampf((v - a) / (b - a), 0, 1);
  return t * t * (3 - 2 * t);
}
inline float wrap180(float d) {
  while (d >= 180) d -= 360;
  while (d < -180) d += 360;
  return d;
}
inline uint32_t hash2(int a, int b) {
  uint32_t h = (uint32_t) a * 374761393u + (uint32_t) b * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
inline uint16_t rgbi(int r, int g, int b) { return px::rgb(clampi(r, 0, 255), clampi(g, 0, 255), clampi(b, 0, 255)); }

// ---- data from the PC --------------------------------------------------------------------------------
struct TrkPt {
  float lat, lon, alt;
};
inline TrkPt trk[64];
inline int trk_n = 0;
inline double trk_t0 = 0, base_unix = 0, sun_unix = 0, ev_epoch = 0, nxt_epoch = 0, pass_start = 0, orb_t0 = 0;
inline float trk_step = 15, sun_lat = 8, sun_lon = 20, speed_kmh = NAN, kp = NAN, pass_el = NAN, orb_step = 90;
inline float home_lat = NAN, home_lon = NAN;
inline uint32_t base_ms = 0, rx_ms = 0;
inline char ev_kind = 0, pass_kind = 0;
inline std::string lbl, nxt, src = "", pass_d1, pass_d2, pass_when, home_name;
struct OrbPt {
  float lat, lon;
  uint8_t lit;
};
inline OrbPt orb[112];
inline int orb_n = 0;
struct CloudGeo {
  float lat0 = 0, lon0 = 0, dlat = 0.4f, dlon = 0.4f, inv_dlat = 2.5f, inv_dlon = 2.5f, age = NAN;
  int id = -1, rows = 0, cols = 0;
};
inline CloudGeo cg, cg_in;
inline uint8_t *cl = nullptr, *cl_in = nullptr;
inline bool cl_ok = false;
inline int cl_rows_in = 0;
struct Flash {
  float lat, lon;
  uint32_t at;
};
inline Flash flashes[64];
inline int flash_w = 0;
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0;

// ---- view state ------------------------------------------------------------------------------------
inline int view = 0;  // 0 straight down, 1 toward the horizon, 2 world map
inline bool labels_on = false;
struct Cam {
  V3 C, right, up, fwd, U, S, M;
  float f = F_DOWN, rho = 1.066f, lat0 = 0, lon0 = 0, hdg = 45, alt = 420, thmax = 1.2f, sun_az = 0, sun_el = 0;
  int mode = 0, shx = 1, shy = 1;
  double t = 0;
};
inline Cam bcam, fcam;
inline uint16_t *front = nullptr, *back = nullptr, *frame_col = nullptr, *mapbg = nullptr, *mapview = nullptr;
inline uint8_t *win = nullptr, *mask = nullptr, *colmap = nullptr, *tile = nullptr;
inline float *tile_acc = nullptr;
inline bool ready = false;
inline float *nd = nullptr;        // nodes: lat, dlon, mu, spec, gm, ce, lim
inline V3 *city_v = nullptr;
inline int16_t row_x0[H], row_x1[H], span0[GHMAX], span1[GHMAX];
inline float vel_x[H], vel_y[H], bvel_x[H], bvel_y[H];  // how the ground slides on each row, px per second
inline int build_y = 0, node_rows = 0, built_view = -1;
inline bool have_front = false, map_dirty = true;
inline uint32_t last_ms = 0, frame_no = 0, map_at = 0;
inline uint8_t DAYF[256], TWI[256], GLINT[256], HAZE[65];
inline uint16_t INTEN[256];
inline float BAND_S[13];
struct Star {
  float a, b;
  uint8_t mag;
};
inline Star stars[260];
struct Lab {
  int16_t x, y;
  const char *s;
  uint8_t kind;
};
inline Lab labs[14];
inline int nlab = 0;

inline double now_unix() { return base_unix + (esphome::millis() - base_ms) / 1000.0; }
inline bool have_data() { return trk_n >= 2 && base_unix > 0; }

// Station position at a time: along the track the PC sent.
inline void state_at(double t, float &lat, float &lon, float &alt, float &hdg) {
  if (trk_n < 2) {
    lat = 12, lon = 18, alt = 420, hdg = 60;
    return;
  }
  auto at = [](double tt, float &la, float &lo, float &al) {
    float k = (float) ((tt - trk_t0) / trk_step);
    k = clampf(k, 0, trk_n - 1.001f);
    int i = (int) k;
    float fr = k - i;
    la = trk[i].lat + (trk[i + 1].lat - trk[i].lat) * fr;
    lo = wrap180(trk[i].lon + wrap180(trk[i + 1].lon - trk[i].lon) * fr);
    al = trk[i].alt + (trk[i + 1].alt - trk[i].alt) * fr;
  };
  double tmax = trk_t0 + trk_step * (trk_n - 1) - 12;
  if (t > tmax) t = tmax;
  if (t < trk_t0) t = trk_t0;
  float la2, lo2, al2;
  at(t, lat, lon, alt);
  at(t + 10, la2, lo2, al2);
  float dl = wrap180(lo2 - lon) * DEG;
  hdg = atan2f(sinf(dl) * cosf(la2 * DEG), cosf(lat * DEG) * sinf(la2 * DEG) - sinf(lat * DEG) * cosf(la2 * DEG) * cosf(dl)) * RAD;
}
inline void sun_now(double t, float &lat, float &lon) {
  lat = sun_lat;
  lon = sun_unix > 0 ? wrap180(sun_lon - (float) ((t - sun_unix) * (360.0 / 86400.0))) : sun_lon;
}

// ---- baked map: base64 -> run lengths / PackBits -> PSRAM ------------------------------------------------
struct B64 {
  const char *p;
  uint32_t acc = 0;
  int bits = 0;
  static int val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
  }
  int next() {
    while (bits < 8) {
      int v = val(*p);
      if (v < 0) return -1;
      p++;
      acc = (acc << 6) | (uint32_t) v;
      bits += 6;
    }
    bits -= 8;
    return (acc >> bits) & 255;
  }
};
inline void unpack_mask() {
  size_t mb = (size_t) CUP_MW * CUP_MH / 8;
  memset(mask, 0, mb);
  B64 r{CUP_MASK};
  uint32_t pos = 0, total = (uint32_t) CUP_MW * CUP_MH;
  int val = 0;
  while (pos < total) {
    uint32_t len = 0;
    int sh = 0, c;
    do {
      c = r.next();
      if (c < 0) break;
      len |= (uint32_t) (c & 127) << sh;
      sh += 7;
    } while (c & 128);
    if (c < 0) break;
    if (val)
      for (uint32_t i = pos; i < pos + len && i < total; i++) mask[i >> 3] |= (uint8_t) (1 << (i & 7));
    pos += len;
    val ^= 1;
  }
}
inline void unpack_colours() {
  B64 q{CUP_COL};
  uint32_t n = 0, ct = (uint32_t) CUP_CW * CUP_CH;
  while (n < ct) {
    int c = q.next();
    if (c < 0) break;
    if (c < 128) {
      for (int i = 0; i <= c && n < ct; i++) colmap[n++] = (uint8_t) q.next();
    } else {
      int v = q.next();
      for (int i = 0; i < 257 - c && n < ct; i++) colmap[n++] = (uint8_t) v;
    }
  }
}
inline int mbit(int x, int y) {
  if (x >= CUP_MW) x -= CUP_MW;
  uint32_t i = (uint32_t) y * CUP_MW + x;
  return (mask[i >> 3] >> (i & 7)) & 1;
}

// Tileable cloud texture, levelled so every value is equally likely (cover then follows the reading).
inline void make_tile() {
  static const int N = 256;
  float *acc = tile_acc;
  for (int i = 0; i < N * N; i++) acc[i] = 0;
  float amp = 1;
  for (int cell = 64; cell >= 2; cell /= 2) {
    int g = N / cell;
    for (int y = 0; y < N; y++) {
      int gy = y / cell;
      float fy = (y % cell) / (float) cell;
      fy = fy * fy * (3 - 2 * fy);
      for (int x = 0; x < N; x++) {
        int gx = x / cell;
        float fx = (x % cell) / (float) cell;
        fx = fx * fx * (3 - 2 * fx);
        auto h = [&](int a, int b) { return (hash2((a % g) + cell * 131, (b % g) + cell * 17) & 1023) / 1023.0f; };
        float v = (h(gx, gy) * (1 - fx) + h(gx + 1, gy) * fx) * (1 - fy) + (h(gx, gy + 1) * (1 - fx) + h(gx + 1, gy + 1) * fx) * fy;
        acc[y * N + x] += v * amp;
      }
    }
    amp *= 0.56f;
  }
  float lo = 1e9f, hi = -1e9f;
  for (int i = 0; i < N * N; i++) lo = std::min(lo, acc[i]), hi = std::max(hi, acc[i]);
  uint32_t hist[256] = {0};
  for (int i = 0; i < N * N; i++) {
    tile[i] = (uint8_t) ((acc[i] - lo) / (hi - lo) * 255.0f);
    hist[tile[i]]++;
  }
  uint8_t cdf[256];
  uint32_t run = 0;
  for (int i = 0; i < 256; i++) {
    run += hist[i];
    cdf[i] = (uint8_t) (run * 255ull / (N * N));
  }
  for (int i = 0; i < N * N; i++) tile[i] = cdf[tile[i]];
  free(tile_acc);
  tile_acc = nullptr;
}

// ---- the window frame -------------------------------------------------------------------------------
// win[]: 0 = frame (frame_col holds the colour), else how much of the ground shows (255 = all).
inline void build_frame(int mode) {
  for (int y = 0; y < vh; y++) {
    int x0 = W, x1 = 0;
    for (int x = 0; x < W; x++) {
      float d;  // distance outside the glass edge, px
      float shade;
      bool bolt = false, bolt_hi = false;
      if (mode == 0) {
        float dx = x - CX + 0.5f, dy = y - CY + 0.5f, r = sqrtf(dx * dx + dy * dy);
        d = r - win_r;
        shade = 0.5f - 0.5f * (dx + dy) / (r + 1);  // lit from the upper left
        float ang = atan2f(dy, dx) * RAD + 360.0f, rel = fmodf(ang + 3.75f, 7.5f) - 3.75f;
        float bd = hypotf(rel * DEG * (win_r + 10), r - (win_r + 10));
        bolt = bd < 1.6f, bolt_hi = bolt && (dx + dy) * 0.02f + rel * 0.2f < 0;
      } else if (mode == 1) {
        float edge = std::max(0.0f, 30.0f - y * 0.24f);  // side mullions lean in toward the top
        float xx = x < W / 2 ? x + 0.5f : W - x - 0.5f;
        d = edge - xx;
        shade = x < W / 2 ? 0.75f : 0.3f;
        bolt = d > 6 && d < 9 && y % 18 >= 8 && y % 18 < 10;
      } else {
        d = -99, shade = 0;
      }
      int i = y * W + x;
      if (d <= 0) {
        win[i] = d > -4 ? (uint8_t) (254 - (4 + d) * 30) : 255;  // the glass darkens into the frame
        x0 = std::min(x0, x), x1 = std::max(x1, x + 1);
        continue;
      }
      win[i] = 0;
      int v = 18 + (int) (shade * 12) + (int) (hash2(x, y) & 3) - 1;
      if (d < 2.2f) v = 44 + (int) (shade * 70);          // the rim catches the light
      else if (d < 3.4f) v = 10;
      if (bolt) v = bolt_hi ? 78 : 52;
      frame_col[i] = rgbi(v, v + 2, v + 6);
    }
    row_x0[y] = x0 < x1 ? x0 : 0, row_x1[y] = x0 < x1 ? x1 : 0;
  }
  for (int by = 0; by < vh + 2 * MARG; by++) {  // what to paint on each ground row: the window rows near it, widened
    int a = GW, b = 0;
    for (int y = std::max(0, by - 2 * MARG); y <= std::min(vh - 1, by); y++)
      if (row_x1[y] > row_x0[y]) a = std::min(a, (int) row_x0[y]), b = std::max(b, row_x1[y] + 2 * MARG);
    span0[by] = a < b ? a : 0, span1[by] = a < b ? b : 0;
  }
}

// ---- camera and projection ---------------------------------------------------------------------------
inline void setup_cam(Cam &c, int mode, double t) {
  float lat, lon, alt, hdg;
  state_at(t, lat, lon, alt, hdg);
  c.t = t, c.mode = mode, c.lat0 = lat, c.lon0 = lon, c.alt = alt, c.hdg = hdg;
  c.U = ll(lat, lon);
  float sl = sinf(lat * DEG), cl_ = cosf(lat * DEG), so = sinf(lon * DEG), co = cosf(lon * DEG);
  V3 N = {-sl * co, -sl * so, cl_}, E = {-so, co, 0};
  if (mode == 1) {
    float h = hdg * DEG;
    V3 Fh = N * cosf(h) + E * sinf(h);
    c.right = E * cosf(h) - N * sinf(h);
    c.fwd = Fh * cosf(PITCH) - c.U * sinf(PITCH);
    c.up = Fh * sinf(PITCH) + c.U * cosf(PITCH);
    c.f = F_AHEAD;
  } else {
    c.fwd = c.U * -1.0f, c.right = E, c.up = N, c.f = F_DOWN;
  }
  c.rho = 1.0f + alt / RE;
  c.C = c.U * c.rho;
  c.thmax = asinf(1.0f / c.rho);
  float s_lat, s_lon;
  sun_now(t, s_lat, s_lon);
  c.S = ll(s_lat, s_lon);
  c.M = ll(80.7f, -72.7f);  // geomagnetic pole
  c.sun_el = asinf(clampf(dot(c.S, c.U), -1, 1)) * RAD;
  float se = dot(c.S, E), sn = dot(c.S, N), k = 1.0f / (sqrtf(se * se + sn * sn) + 1e-6f);
  c.sun_az = atan2f(se, sn) * RAD;
  c.shx = (int) lroundf(se * k * 2.4f), c.shy = (int) lroundf(sn * k * 2.4f);
}
inline void node_at(const Cam &c, int i, int j, float *o) {
  float x = i * NS - MARG, y = j * NS - MARG;
  V3 d = unit(c.fwd * c.f + c.right * (x - CX) + c.up * (CY - y));
  float b = dot(c.C, d), disc = b * b - (c.rho * c.rho - 1.0f);
  V3 P;
  if (disc >= 0) P = unit(c.C + d * (-b - sqrtf(disc)));
  else P = unit(c.C + d * (-b));
  o[0] = asinf(clampf(P.z, -1, 1)) * RAD;
  o[1] = wrap180(atan2f(P.y, P.x) * RAD - c.lon0);
  o[2] = dot(P, c.S);
  V3 v = d * -1.0f;
  o[3] = dot(P, unit(v + c.S));
  o[4] = dot(P, c.M);
  o[5] = std::max(0.0f, dot(P, v));
  o[6] = (acosf(clampf(-dot(c.U, d), -1, 1)) - c.thmax) * RAD;
}
// World point to screen. False when behind the camera or over the horizon.
inline bool project(const Cam &c, V3 P, float &sx, float &sy, float *depth = nullptr) {
  if (dot(P, c.C) < 1.0f) return false;
  V3 r = P - c.C;
  float z = dot(r, c.fwd);
  if (z < 0.01f) return false;
  sx = CX + c.f * dot(r, c.right) / z, sy = CY - c.f * dot(r, c.up) / z;
  if (depth) *depth = z;
  return true;
}
inline bool in_window(int x, int y) { return y >= 0 && y < vh && x >= row_x0[y] && x < row_x1[y] && win[y * W + x] > 200; }

// ---- cloud ------------------------------------------------------------------------------------------
inline int cover(float lat, float lon) {  // 0..256
  if (!cl_ok) return 0;
  float y = (cg.lat0 - lat) * cg.inv_dlat, dx = lon - cg.lon0;
  if (dx < 0) dx += 360;
  float x = dx * cg.inv_dlon;
  if (y < 0 || x < 0 || y >= cg.rows - 1 || x >= cg.cols - 1) return 0;
  int ix = (int) x, iy = (int) y, fx = (int) ((x - ix) * 256), fy = (int) ((y - iy) * 256);
  const uint8_t *p = cl + iy * CLN + ix;
  int top = p[0] * (256 - fx) + p[1] * fx, bot = p[CLN] * (256 - fx) + p[CLN + 1] * fx;
  return (top * (256 - fy) + bot * fy) / (15 * 256);
}
inline int noise(int nx0, int nx1, int ny, int fr) {  // two latitude bands of the texture, cross-faded
  int a = tile[((ny & 255) << 8) | (nx0 & 255)], b = tile[((ny & 255) << 8) | (nx1 & 255)];
  return a + (((b - a) * fr) >> 8);
}

// ---- one ground pixel ---------------------------------------------------------------------------------
inline uint16_t ground_px(const Cam &c, float lat, float dlon, float mu, float spec, float gm, float ce, int glass) {
  float lon = c.lon0 + dlon;
  if (lon >= 180) lon -= 360;
  else if (lon < -180) lon += 360;
  // land or water, smoothed along the coast
  float mxf = (lon + 180.0f) * (CUP_MW / 360.0f) - 0.5f + CUP_MW, myf = (90.0f - lat) * (CUP_MH / 180.0f) - 0.5f;
  if (myf < 0) myf = 0;
  int mx = (int) mxf, my = (int) myf;
  int fx = (int) ((mxf - mx) * 256), fy = (int) ((myf - my) * 256);
  mx -= CUP_MW;
  if (mx < 0) mx += CUP_MW;
  int my1 = my + 1 < CUP_MH ? my + 1 : my;
  int b00 = mbit(mx, my), b10 = mbit(mx + 1, my), b01 = mbit(mx, my1), b11 = mbit(mx + 1, my1);
  int landf = b00 + b10 + b01 + b11;
  if (landf == 4) landf = 256;
  else if (landf) {
    int v = ((b00 * (256 - fx) + b10 * fx) * (256 - fy) + (b01 * (256 - fx) + b11 * fx) * fy) >> 8;
    landf = clampi((v - 40) * 3 / 2, 0, 256);
  }
  // colour cells: the land ones blend among themselves, the water ones give the shelf tint
  float uf = (lon + 180.0f) * (CUP_CW / 360.0f) - 0.5f + CUP_CW, vf = (90.0f - lat) * (CUP_CH / 180.0f) - 0.5f;
  if (vf < 0) vf = 0;
  int u = (int) uf, v = (int) vf, fu = (int) ((uf - u) * 256), fv = (int) ((vf - v) * 256);
  u -= CUP_CW;
  if (u < 0) u += CUP_CW;
  int u1 = u + 1 < CUP_CW ? u + 1 : 0, v1 = v + 1 < CUP_CH ? v + 1 : v;
  int idx[4] = {colmap[v * CUP_CW + u], colmap[v * CUP_CW + u1], colmap[v1 * CUP_CW + u], colmap[v1 * CUP_CW + u1]};
  int wt[4] = {(256 - fu) * (256 - fv), fu * (256 - fv), (256 - fu) * fv, fu * fv};
  int lr = 0, lg = 0, lb = 0, lw = 0, ws = 0, ww = 0;
  for (int k = 0; k < 4; k++) {
    int w = wt[k] >> 6;
    if (idx[k] >= 16) {
      const uint8_t *p = CUP_PAL + (idx[k] - 16) * 3;
      lr += p[0] * w, lg += p[1] * w, lb += p[2] * w, lw += w;
    } else {
      ws += idx[k] * w, ww += w;
    }
  }
  int r, g, b;
  int shelf = ww ? (ws << 4) / ww : 240;  // 0..240
  int trop = (int) (40.0f - fabsf(lat));
  if (trop < 0) trop = 0;
  int wr = 5 + (shelf * 14 >> 8), wg = 20 + (shelf * 50 >> 8) + (trop >> 2), wb = 54 + (shelf * 52 >> 8) + (trop >> 2);
  if (landf && lw) {
    // a fine grain, fixed to the ground, so the blended colours read as terrain
    float gl_ = fabsf(lat) * 0.125f;
    int gk = (int) gl_, gy = (int) (lat * 47.0f + 8192.0f);
    int gr = 234 + (noise((int) (lon * BAND_S[gk] * 3.1f + 65536.0f), (int) (lon * BAND_S[gk + 1] * 3.1f + 65536.0f), gy,
                          (int) ((gl_ - gk) * 256)) * 44 >> 8);
    r = lr / lw * gr >> 8, g = lg / lw * gr >> 8, b = lb / lw * gr >> 8;
    if (landf < 256) r = wr + (((r - wr) * landf) >> 8), g = wg + (((g - wg) * landf) >> 8), b = wb + (((b - wb) * landf) >> 8);
  } else if (landf) {
    r = wr + (((104 - wr) * landf) >> 8), g = wg + (((112 - wg) * landf) >> 8), b = wb + (((78 - wb) * landf) >> 8);
  } else {
    r = wr, g = wg, b = wb;
  }
  // cloud, its shadow on the ground and its own shading
  int cov = cover(lat, lon), a = 0, as = 0, depth = 0;
  if (cov > 6) {
    float al = fabsf(lat) * 0.125f;
    int k = (int) al, fr = (int) ((al - k) * 256);
    int ny = (int) (lat * NOISE_PER_DEG + 4096.0f);
    int nx0 = (int) (lon * BAND_S[k] + 16384.0f) + k * 37, nx1 = (int) (lon * BAND_S[k + 1] + 16384.0f) + (k + 1) * 37;
    int thr = 262 - cov - (cov >> 3);
    depth = noise(nx0, nx1, ny, fr) - thr;
    a = clampi(depth * 6, 0, 256);
    as = clampi((noise(nx0 + c.shx, nx1 + c.shx, ny + c.shy, fr) - thr) * 6, 0, 256);
  }
  int mi = clampi((int) ((mu + 0.30f) * 196.0f), 0, 255);
  int dayf = DAYF[mi];
  int nr = 3 + (landf >> 7) + (a * 13 >> 8), ng = 5 + (landf >> 7) + (a * 14 >> 8), nb = 10 + (a * 18 >> 8);
  if (dayf) {
    if (as) {
      int sh = 256 - ((as * (256 - a)) >> 9);
      r = r * sh >> 8, g = g * sh >> 8, b = b * sh >> 8;
    }
    if (a) {
      int cw = clampi(206 + ((a - as) * 34 >> 8) + (depth >> 2), 150, 255);
      r += ((cw - r) * a) >> 8, g += ((cw - g) * a) >> 8, b += ((std::min(255, cw + 5) - b) * a) >> 8;
    }
    int in = INTEN[mi], tw = TWI[mi];
    r = r * in >> 8, g = (g * in >> 8) * (256 - (tw * 60 >> 8)) >> 8, b = (b * in >> 8) * (256 - (tw * 120 >> 8)) >> 8;
    if (landf < 256 && spec > 0.80f) {  // the Sun's glint off the sea
      int gl = GLINT[clampi((int) ((spec - 0.80f) * 1275.0f), 0, 255)] * (256 - landf) >> 8;
      gl = gl * (256 - a) >> 8;
      r += gl * 250 >> 8, g += gl * 226 >> 8, b += gl * 180 >> 8;
    }
    int hz = HAZE[clampi((int) (ce * 64.0f), 0, 64)];
    if (hz) {
      int hr = 96 + (hz * 96 >> 8), hg = 150 + (hz * 76 >> 8), hb = 232 + (hz * 23 >> 8);
      hr = hr * in >> 8, hg = (hg * in >> 8) * (256 - (tw * 50 >> 8)) >> 8, hb = (hb * in >> 8) * (256 - (tw * 110 >> 8)) >> 8;
      r += ((hr - r) * hz) >> 8, g += ((hg - g) * hz) >> 8, b += ((hb - b) * hz) >> 8;
    }
    r = nr + (((r - nr) * dayf) >> 8), g = ng + (((g - ng) * dayf) >> 8), b = nb + (((b - nb) * dayf) >> 8);
  } else {
    r = nr, g = ng, b = nb;
  }
  // aurora on the night side, strongest along the oval for this Kp
  if (dayf < 250 && kp >= 3.0f) {
    float glat = asinf(clampf(fabsf(gm), 0, 1)) * RAD, oval = 69.5f - 2.0f * kp, x = (glat - oval) / (1.5f + 0.2f * kp);
    if (x > -2.0f && x < 2.0f) {
      float q = 1.0f - x * x * 0.25f;
      // curtains: brighter and dimmer stretches along the oval, drifting slowly
      float ph = (float) fmod(c.t * 0.004, 6.2831853);
      float wv = 0.5f + 0.3f * sinf(lon * 0.55f + lat * 0.21f + ph) + 0.2f * sinf(lon * 1.9f - lat * 0.6f - ph * 2);
      int str = (int) (q * q * clampf((kp - 2.5f) / 5.0f, 0.0f, 1.0f) * (30.0f + 150.0f * wv) * (256 - dayf)) >> 8;
      r += str * (x < -0.8f ? 90 : 20) >> 8, g += str * 230 >> 8, b += str * (x < -0.8f ? 150 : 110) >> 8;
    }
  }
  if (glass < 255) r = r * glass >> 8, g = g * glass >> 8, b = b * glass >> 8;
  return rgbi(r, g, b);
}

// Space above the limb: the air's glow (blue by day, orange through the terminator, a thin airglow at night).
inline uint16_t sky_px(float lim, float mu, int glass) {
  int mi = clampi((int) ((mu + 0.30f) * 196.0f), 0, 255);
  float day = DAYF[mi] / 255.0f, tw = TWI[mi] / 255.0f;
  float i0 = expf(-lim / 0.8f), i1 = expf(-lim / 2.4f), ag = (lim - 1.5f) / 0.45f;
  float r = (150 * i0 + 14 * i1) * day, g = (200 * i0 + 60 * i1) * day, b = (255 * i0 + 170 * i1) * day;
  float low = expf(-lim / 0.55f);
  r += tw * (255 * low + 60 * i1), g += tw * (120 * low + 30 * i1), b += tw * (30 * low + 70 * i1);
  float night = 1.0f - day;
  float airglow = expf(-ag * ag) * night;
  r += 26 * airglow, g += 58 * airglow, b += 30 * airglow;
  r += 2, g += 3, b += 7;
  return rgbi((int) r * glass >> 8, (int) g * glass >> 8, (int) b * glass >> 8);
}

// ---- building the ground a band at a time ----------------------------------------------------------------
inline float *node(int i, int j) { return nd + (j * NX + i) * 7; }
inline void build_rows(int ya, int yb) {  // rows of the painted ground (screen row + MARG)
  const Cam &c = bcam;
  int jn = std::min(NY - 1, (yb + NS - 1) / NS);
  for (; node_rows <= jn; node_rows++)
    for (int i = 0; i < NX; i++) node_at(c, i, node_rows, node(i, node_rows));
  for (int y = ya; y < yb; y++) {
    uint16_t *dst = back + y * GW;
    memset(dst, 0, GW * 2);
    int j = y / NS;
    float fy = (y - j * NS) / (float) NS;
    for (int x = span0[y]; x < span1[y]; x++) {
      int i = x / NS;
      float fx = (x - i * NS) / (float) NS;
      const float *n00 = node(i, j), *n10 = n00 + 7, *n01 = n00 + NX * 7, *n11 = n01 + 7;
      float w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy, v[7];
      for (int k = 0; k < 7; k++) v[k] = n00[k] * w00 + n10[k] * w10 + n01[k] * w01 + n11[k] * w11;
      dst[x] = v[6] > 0 ? sky_px(v[6], v[2], 255) : ground_px(c, v[0], v[1], v[2], v[3], v[4], v[5], 255);
    }
  }
}
// Add light at a screen position, into the painted ground (stride GW) or the frame being shown (stride W).
inline void add(uint16_t *bufp, int x, int y, int r, int g, int b) {
  int i;
  if (bufp == px::buf) {
    if (!in_window(x, y)) return;
    i = y * W + x;
  } else {
    x += MARG, y += MARG;
    if (x < 0 || y < 0 || x >= GW || y >= vh + 2 * MARG) return;
    i = y * GW + x;
  }
  int r0, g0, b0;
  px::unpack(bufp[i], r0, g0, b0);
  bufp[i] = px::rgb(std::min(255, r0 + r), std::min(255, g0 + g), std::min(255, b0 + b));
}
inline void glow(uint16_t *bufp, int cx, int cy, int rad, int r, int g, int b) {
  for (int j = -rad; j <= rad; j++)
    for (int i = -rad; i <= rad; i++) {
      int d2 = i * i + j * j;
      if (d2 > rad * rad) continue;
      float k = 1.0f - sqrtf((float) d2) / (rad + 0.5f);
      k *= k;
      add(bufp, cx + i, cy + j, (int) (r * k), (int) (g * k), (int) (b * k));
    }
}
// City lights, stars and the Sun go on once the ground is done.
inline void finish_build() {
  const Cam &c = bcam;
  float lat_hi = -90, lat_lo = 90;
  for (int k = 0; k < NX * NY; k++) {
    float la = nd[k * 7];
    lat_hi = std::max(lat_hi, la), lat_lo = std::min(lat_lo, la);
  }
  int b0 = clampi((int) floorf(90 - lat_hi) - 1, 0, 180), b1 = clampi((int) floorf(90 - lat_lo) + 2, 0, 181);
  float px_km = c.f / c.alt;  // screen px per km straight below
  for (int k = CUP_BAND[b0]; k < CUP_BAND[b1] && k < CUP_NCITY; k++) {
    const CupPlace &p = CUP_CITY[k];
    V3 P = city_v[k];
    float mu = dot(P, c.S);
    if (mu > 0.04f) continue;
    float sx, sy, z;
    if (!project(c, P, sx, sy, &z)) continue;
    int x = (int) lroundf(sx), y = (int) lroundf(sy);
    if (x < -8 || y < -8 || x > W + 8 || y > vh + 8) continue;
    float lit = clampf((0.04f - mu) / 0.10f, 0, 1), scale = clampf(c.alt / RE / z, 0.25f, 1.2f);
    float clear = 1.0f - 0.8f * cover(p.lat * 0.01f, p.lon * 0.01f) / 256.0f;
    float k0 = lit * clear * (0.55f + 0.45f * scale);
    uint32_t h = hash2(p.lat, p.lon);
    bool white = (h & 7) == 0;
    int cr = white ? 215 : 255, cgn = white ? 220 : 178, cb = white ? 235 : 84;
    float spread = sqrtf((float) p.pop) * 2.3f * px_km * scale + 0.3f;  // rough radius of the lit area, px
    if (p.cls == 0) {
      add(back, x, y, (int) (cr * 0.30f * k0), (int) (cgn * 0.30f * k0), (int) (cb * 0.30f * k0));
    } else if (p.cls == 1 || spread < 1.2f) {
      add(back, x, y, (int) (cr * 0.62f * k0), (int) (cgn * 0.62f * k0), (int) (cb * 0.62f * k0));
      if (p.cls > 1) glow(back, x, y, 2, (int) (90 * k0), (int) (60 * k0), (int) (24 * k0));
    } else {
      int rad = clampi((int) (spread * 1.6f + 1.5f), 2, 9);
      glow(back, x, y, rad, (int) (120 * k0), (int) (78 * k0), (int) (30 * k0));
      int dots = 5 + p.cls * 5 + (int) spread * 3;
      for (int q = 0; q < dots; q++) {  // the built-up area: a scatter that is the same every time
        uint32_t hq = hash2((int) h, q);
        float ang = (hq & 1023) * (2 * PI / 1024.0f), rr = ((hq >> 10) & 255) / 255.0f;
        rr = rr * rr * spread * 1.5f;
        float kk = k0 * (0.35f + 0.5f * (1 - rr / (spread * 1.5f + 0.01f)));
        add(back, x + (int) lroundf(cosf(ang) * rr), y + (int) lroundf(sinf(ang) * rr * (c.mode == 1 ? 0.6f : 1.0f)),
            (int) (cr * kk), (int) (cgn * kk), (int) (cb * kk));
      }
      add(back, x, y, (int) (150 * k0), (int) (140 * k0), (int) (110 * k0));
    }
  }
  if (c.mode == 1) {
    // stars turn about the orbit's axis as the station goes round; hidden while the station is in sunlight
    float dark = clampf((-18.0f - c.sun_el) / 4.0f, 0, 1);
    if (dark > 0.02f) {
      float ph = (float) fmod(c.t, 5560.0) / 5560.0f * 2 * PI;
      V3 Fh = unit(c.fwd * cosf(PITCH) + c.up * sinf(PITCH));
      float cos_lim = cosf(c.thmax + 1.2f * DEG);
      for (auto &s : stars) {
        float a = s.a + ph;
        V3 d = (Fh * cosf(a) + c.U * sinf(a)) * cosf(s.b) + c.right * sinf(s.b);
        float z = dot(d, c.fwd);
        if (z < 0.2f || -dot(d, c.U) > cos_lim) continue;
        int x = (int) lroundf(CX + c.f * dot(d, c.right) / z), y = (int) lroundf(CY - c.f * dot(d, c.up) / z);
        if (x < -MARG || y < -MARG || x >= W + MARG || y >= vh + MARG) continue;
        int r0, g0, b0;
        px::unpack(back[(y + MARG) * GW + x + MARG], r0, g0, b0);
        if (r0 + g0 + b0 > 90) continue;
        int v = (int) (s.mag * dark);
        add(back, x, y, v, v, (int) (v * (0.85f + (s.mag & 3) * 0.05f)));
      }
    }
    // the Sun itself, when it stands clear of the limb inside the window
    float z = dot(c.S, c.fwd);
    if (z > 0.3f && -dot(c.S, c.U) < cosf(c.thmax - 0.3f * DEG)) {
      int x = (int) lroundf(CX + c.f * dot(c.S, c.right) / z), y = (int) lroundf(CY - c.f * dot(c.S, c.up) / z);
      if (x > -30 && x < W + 30 && y > -30 && y < vh) {
        glow(back, x, y, 34, 150, 120, 80);
        glow(back, x, y, 12, 255, 240, 200);
        glow(back, x, y, 4, 255, 255, 255);
      }
    }
  }
}

// Names: big cities, regions, seas, capes and islands, placed so none overlap.
inline void place_labels(const Cam &c) {
  nlab = 0;
  if (!labels_on || c.mode == 2) return;
  struct Cand {
    int16_t x, y;
    const char *s;
    uint8_t kind;
    int score;
  };
  static Cand cand[48];
  int nc = 0;
  auto offer = [&](const CupPlace &p, V3 P, uint8_t kind, int score) {
    float sx, sy;
    if (!p.name || !project(c, P, sx, sy)) return;
    int x = (int) sx, y = (int) sy;
    if (!in_window(x, y) || y < 8 || y > SH - 10) return;  // names stay clear of the strip rows
    Cand cd = {(int16_t) x, (int16_t) y, CUP_NAMES + p.name, kind, score};
    if (nc < 48) cand[nc++] = cd;
    else {
      int worst = 0;
      for (int k = 1; k < 48; k++)
        if (cand[k].score < cand[worst].score) worst = k;
      if (cand[worst].score < score) cand[worst] = cd;
    }
  };
  for (int k = 0; k < CUP_NCITY; k++) {
    const CupPlace &p = CUP_CITY[k];
    if (!p.name || fabsf(p.lat * 0.01f - c.lat0) > 26) continue;
    offer(p, city_v[k], 3, 100 + p.pop);
  }
  for (int k = 0; k < CUP_NFEAT; k++) {
    const CupPlace &p = CUP_FEAT[k];
    if (fabsf(p.lat * 0.01f - c.lat0) > 26) continue;
    offer(p, ll(p.lat * 0.01f, p.lon * 0.01f), p.cls, 190 - p.pop * 30 - (p.cls == 2 ? 60 : 0));
  }
  for (int n = 0; n < nc && nlab < 14; n++) {
    int best = -1;
    for (int k = 0; k < nc; k++)
      if (cand[k].s && (best < 0 || cand[k].score > cand[best].score)) best = k;
    if (best < 0) break;
    Cand cd = cand[best];
    cand[best].s = nullptr;
    int w = px::text_width(cd.s), x0 = cd.kind == 3 ? cd.x + 4 : cd.x - w / 2, y0 = cd.y - 3;
    if (cd.kind == 3 && x0 + w > W - 4) x0 = cd.x - 4 - w;
    bool ok = in_window(x0 - 1, y0) && in_window(x0 + w + 1, y0) && in_window(x0 - 1, y0 + 8) && in_window(x0 + w + 1, y0 + 8);
    for (int k = 0; k < nlab && ok; k++) {
      int w2 = px::text_width(labs[k].s);
      if (x0 < labs[k].x + w2 + 5 && labs[k].x < x0 + w + 5 && abs(y0 - labs[k].y) < 10) ok = false;
    }
    if (!ok) continue;
    labs[nlab++] = {(int16_t) x0, (int16_t) y0, cd.s, cd.kind};
    if (cd.kind == 3) labs[nlab - 1].kind = (uint8_t) (cd.x < x0 ? 3 : 4);  // which side the dot is on
  }
}

inline void ground_text(int x, int y, const char *s, uint16_t c) {  // 5x7 text into the painted ground
  for (int i = 0; s[i]; i++) {
    const uint8_t *g = px::glyph(s[i]);
    for (int r = 0; r < 7; r++)
      for (int k = 0; k < 5; k++)
        if (g[r] & (16 >> k)) {
          int bx = x + i * 6 + k + MARG, by = y + r + MARG;
          if (bx >= 0 && by >= 0 && bx < GW && by < vh + 2 * MARG) back[by * GW + bx] = c;
        }
  }
}
inline void paint_labels() {
  for (int k = 0; k < nlab; k++) {
    const Lab &l = labs[k];
    uint16_t c = l.kind >= 3 ? px::hex(0xFFF2D0) : l.kind == 1 ? px::hex(0x9CCBFF) : l.kind == 2 ? px::hex(0xC8D8C0) : px::hex(0xE8D8A8);
    ground_text(l.x + 1, l.y + 1, l.s, 0x0000);
    ground_text(l.x, l.y, l.s, c);
    if (l.kind >= 3) {
      int dx = (l.kind == 3 ? l.x - 4 : l.x + px::text_width(l.s) + 3) + MARG, dy = l.y + 3 + MARG;
      for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++)
          if (dx + i >= 0 && dx + i < GW && dy + j >= 0 && dy + j < vh + 2 * MARG) back[(dy + j) * GW + dx + i] = (i || j) ? 0x0000 : 0xFFFF;
    }
  }
}
// How fast the painted ground slides on each screen row: where the point seen at the middle of the row now will
// be seen a second later. Rows of sky stay put.
inline void measure_drift() {
  static Cam later;
  setup_cam(later, bcam.mode, bcam.t + 1.0);
  static float vx[NY], vy[NY];
  int ic = clampi((int) ((CX + MARG) / NS), 0, NX - 2);
  for (int j = 0; j < NY; j++) {
    const float *n = node(ic, j);
    float sx, sy, y = j * NS - MARG, x = ic * NS - MARG;
    vx[j] = vy[j] = 0;
    if (j > node_rows - 1 || n[6] > -0.3f || !have_data()) continue;
    if (project(later, ll(n[0], bcam.lon0 + n[1]), sx, sy)) vx[j] = clampf(sx - x, -3, 3), vy[j] = clampf(sy - y, -3, 3);
  }
  for (int y = 0; y < vh; y++) {
    float fj = (y + MARG) / (float) NS;
    int j = clampi((int) fj, 0, NY - 2);
    float fr = fj - j;
    bvel_x[y] = vx[j] + (vx[j + 1] - vx[j]) * fr, bvel_y[y] = vy[j] + (vy[j + 1] - vy[j]) * fr;
  }
}
static const double BUILD_S = 0.08 * ((GHMAX + ROWS_PER_FRAME - 1) / ROWS_PER_FRAME);  // about how long a repaint takes
inline void start_build(double t) {
  if (built_view != view) build_frame(view), built_view = view;
  setup_cam(bcam, view, t);
  build_y = 0, node_rows = 0;
}
inline void swap_build() {
  finish_build();
  place_labels(bcam);
  paint_labels();
  measure_drift();
  std::swap(front, back);
  fcam = bcam;
  memcpy(vel_x, bvel_x, sizeof vel_x), memcpy(vel_y, bvel_y, sizeof vel_y);
  have_front = true;
}
inline void build_now() {  // all at once: after a touch or the first data
  start_build(now_unix());
  build_rows(0, vh + 2 * MARG);
  swap_build();
  start_build(now_unix() + BUILD_S * 1.5);
}
inline void build_step() {
  int gh = vh + 2 * MARG, y1 = std::min(gh, build_y + ROWS_PER_FRAME);
  build_rows(build_y, y1);
  build_y = y1;
  if (build_y >= gh) {
    swap_build();
    start_build(now_unix() + BUILD_S * 1.5);  // painted for the middle of the time it will be on show
  }
}
// The painted ground onto the screen, slid by the fraction of a pixel it has moved since it was painted. Each
// row blends its two source rows, then neighbours along the row (weights in 1/32). The frame is not blended.
inline uint32_t spread(uint16_t c) { return ((uint32_t) c | ((uint32_t) c << 16)) & 0x07E0F81Fu; }
inline void show_ground() {
  float dt = clampf((float) (now_unix() - fcam.t), -4.0f, 4.0f);
  if (!have_data()) dt = 0;
  int rows = strip_on ? SH : vh;  // rows under the strip are not worth blending
  for (int y = 0; y < rows; y++) {
    uint16_t *dst = px::buf + y * W;
    const uint8_t *wn = win + y * W;
    memcpy(dst, frame_col + y * W, W * 2);
    int x0 = row_x0[y], x1 = row_x1[y];
    if (x1 <= x0) continue;
    float sx = MARG - clampf(vel_x[y] * dt, -3.9f, 3.9f), sy = y + MARG - clampf(vel_y[y] * dt, -3.9f, 3.9f);
    int ix = (int) sx, iy = (int) sy;
    uint32_t wx = (uint32_t) ((sx - ix) * 32.0f), wy = (uint32_t) ((sy - iy) * 32.0f);
    const uint16_t *r0 = front + iy * GW + ix, *r1 = r0 + GW;
    uint32_t a = spread(r0[x0]), b2 = spread(r1[x0]);
    uint32_t left = ((a * (32 - wy) + b2 * wy) >> 5) & 0x07E0F81Fu;
    for (int x = x0; x < x1; x++) {
      a = spread(r0[x + 1]), b2 = spread(r1[x + 1]);
      uint32_t right = ((a * (32 - wy) + b2 * wy) >> 5) & 0x07E0F81Fu;
      if (wn[x]) {
        uint32_t m = ((left * (32 - wx) + right * wx) >> 5) & 0x07E0F81Fu;
        if (wn[x] < 255) m = ((m * (uint32_t) (wn[x] >> 3)) >> 5) & 0x07E0F81Fu;
        dst[x] = (uint16_t) (m | (m >> 16));
      }
      left = right;
    }
  }
}

// ---- overlays drawn every frame ---------------------------------------------------------------------------
inline void draw_labels() {
  if (!labels_on || fcam.mode != 0) return;
  uint16_t c = px::hex(0xFFFFFF);  // a small mark straight below
  px::hline((int) CX - 7, (int) CY, 4, c), px::hline((int) CX + 4, (int) CY, 4, c);
  px::vline((int) CX, (int) CY - 7, 4, c), px::vline((int) CX, (int) CY + 4, 4, c);
}
inline void draw_flashes(uint32_t now) {
  for (auto &f : flashes) {
    if (!f.at || now < f.at) continue;
    uint32_t age = now - f.at;
    if (age > 420) {
      f.at = 0;
      continue;
    }
    V3 P = ll(f.lat, f.lon);
    float sx, sy;
    if (!project(fcam, P, sx, sy)) continue;
    int ry = clampi((int) sy, 0, vh - 1);
    float dt = clampf((float) (now_unix() - fcam.t), -4.0f, 4.0f);
    sx += vel_x[ry] * dt, sy += vel_y[ry] * dt;
    float day = DAYF[clampi((int) ((dot(P, fcam.S) + 0.30f) * 196.0f), 0, 255)] / 255.0f;
    float k = (age < 90 ? 1.0f : 1.0f - (age - 90) / 330.0f) * (1.0f - 0.75f * day);
    int rad = 5 + (int) (hash2((int) (f.lat * 100), (int) (f.lon * 100)) & 3);
    glow(px::buf, (int) sx, (int) sy, rad, (int) (170 * k), (int) (185 * k), (int) (255 * k));
  }
}

// ---- strip ----------------------------------------------------------------------------------------
inline void fit(int x, int y, const char *s, uint16_t c, int x_max = W - 3) {
  char b[48];
  int n = std::max(0, std::min((int) sizeof b - 1, (x_max - x + 1) / 6));
  snprintf(b, n + 1, "%s", s);
  px::text(x, y, b, c);
}
inline void commas(char *b, size_t n, long v) {
  if (v >= 1000) snprintf(b, n, "%ld,%03ld", v / 1000, v % 1000);
  else snprintf(b, n, "%ld", v);
}
inline void draw_strip() {
  px::rect(0, SH, W, H - SH, px::hex(0x080C12));
  px::hline(0, SH, W, px::hex(0x232B36));
  uint16_t white = px::hex(0xEEF2F6), dim = px::hex(0x9AAABB), faint = px::hex(0x66788C), amber = px::hex(0xFFC766);
  char b[72], t[24];
  int y = SH + 4;
  if (!have_data()) {
    px::text(3, y, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  double now = now_unix();
  bool stale = now > trk_t0 + trk_step * (trk_n - 1);
  fit(3, y, stale ? "WAITING FOR PC" : lbl.c_str(), white);
  y += 10;
  if (!nxt.empty() && nxt_epoch > now - 20) {
    int s = (int) (nxt_epoch - now);
    if (s < 30) snprintf(b, sizeof b, "%s NOW", nxt.c_str());
    else snprintf(b, sizeof b, "%s IN %d MIN", nxt.c_str(), (s + 30) / 60);
    fit(3, y, b, amber);
  }
  y += 9;
  float lat, lon, alt, hdg;
  state_at(now, lat, lon, alt, hdg);
  snprintf(b, sizeof b, "%.1f%c %.1f%c", fabsf(lat), lat >= 0 ? 'N' : 'S', fabsf(lon), lon >= 0 ? 'E' : 'W');
  px::text(3, y, b, dim);
  commas(t, sizeof t, std::isnan(speed_kmh) ? 0 : (long) lroundf(speed_kmh * 0.621371f / 10) * 10);
  snprintf(b, sizeof b, "%d MI UP  %s MPH", (int) lroundf(alt * 0.621371f), t);
  px::text(W - 3 - px::text_width(b), y, b, dim);
  y += 9;
  if (ev_kind && ev_epoch > now) {
    int s = (int) (ev_epoch - now);
    if (s >= 60) snprintf(b, sizeof b, "%s IN %d MIN", ev_kind == 'R' ? "SUNRISE" : "SUNSET", (s + 30) / 60);
    else snprintf(b, sizeof b, "%s IN %d S", ev_kind == 'R' ? "SUNRISE" : "SUNSET", s / 10 * 10 + 10);
    px::text(3, y, b, ev_kind == 'R' ? px::hex(0x8CC8FF) : px::hex(0xFF9E5A));
  } else {
    px::text(3, y, fcam.sun_el > -20 ? "IN SUNLIGHT" : "IN EARTH'S SHADOW", faint);
  }
  if (src == "OLD TLE") {
    px::text(W - 3 - px::text_width("OLD ORBIT DATA"), y, "OLD ORBIT DATA", px::hex(0xFF8A6A));
  } else if (!std::isnan(kp)) {
    snprintf(b, sizeof b, "%sKP %.1f", kp >= 5 ? "AURORA " : "", kp);
    px::text(W - 3 - px::text_width(b), y, b, kp >= 5 ? px::hex(0x7CFFB0) : kp >= 4 ? px::hex(0xB8E8C8) : faint);
  }
  y += 9;
  if (pass_kind && pass_start > 0) {
    int s = (int) (pass_start - now), x_max = W - 3;
    if (pass_kind == 'V') {
      x_max = W - 3 - px::text_width("VISIBLE");
      px::text(x_max, y, "VISIBLE", px::hex(0x7CFFB0));
      x_max -= 6;
    }
    const char *home = home_name.empty() ? "HOME" : home_name.c_str();
    if (s <= 0) snprintf(b, sizeof b, "OVER %s NOW %d*", home, (int) pass_el);
    else if (s < 3600) snprintf(b, sizeof b, "%s IN %d MIN %d* %s>%s", home, (s + 59) / 60, (int) pass_el, pass_d1.c_str(), pass_d2.c_str());
    else snprintf(b, sizeof b, "%s %s %d* %s>%s", home, pass_when.c_str(), (int) pass_el, pass_d1.c_str(), pass_d2.c_str());
    fit(3, y, b, dim, x_max);
  }
}

// ---- world map ----------------------------------------------------------------------------------------
static const int MAP_H = 120;
inline void build_mapbg() {
  for (int y = 0; y < MAP_H; y++)
    for (int x = 0; x < W; x++) {
      int idx = colmap[(y * 6 + 3) * CUP_CW + x * 6 + 3];
      if (idx >= 16) {
        const uint8_t *p = CUP_PAL + (idx - 16) * 3;
        mapbg[y * W + x] = px::rgb(p[0], p[1], p[2]);
      } else {
        mapbg[y * W + x] = px::rgb(8 + idx, 26 + idx * 2, 60 + idx * 2);
      }
    }
}
inline void map_xy(float lat, float lon, int &x, int &y) {
  x = clampi((int) ((lon + 180.0f) / 1.5f), 0, W - 1);
  y = MAP_Y + clampi((int) ((90.0f - lat) / 1.5f), 0, MAP_H - 1);
}
inline void build_mapview() {
  float s_lat, s_lon;
  double now = now_unix();
  sun_now(now, s_lat, s_lon);
  float sd = sinf(s_lat * DEG), cd = cosf(s_lat * DEG);
  static float cl_[W];
  for (int x = 0; x < W; x++) cl_[x] = cosf(((x + 0.5f) * 1.5f - 180.0f - s_lon) * DEG);
  for (int y = 0; y < MAP_H; y++) {
    float la = (90.0f - (y + 0.5f) * 1.5f) * DEG, sl = sinf(la), cla = cosf(la);
    for (int x = 0; x < W; x++) {
      float mu = sl * sd + cla * cd * cl_[x];
      int k = 70 + (int) (186 * smooth(-0.12f, 0.08f, mu));
      int r, g, b;
      px::unpack(mapbg[y * W + x], r, g, b);
      mapview[y * W + x] = px::rgb(r * k >> 8, g * k >> 8, b * k >> 8);
    }
  }
  V3 S = ll(s_lat, s_lon);
  for (int k = 0; k < CUP_NCITY; k++) {  // the biggest cities, lit on the night side
    const CupPlace &p = CUP_CITY[k];
    if (p.cls < 3 || dot(city_v[k], S) > -0.05f) continue;
    int x, y;
    map_xy(p.lat * 0.01f, p.lon * 0.01f, x, y);
    mapview[(y - MAP_Y) * W + x] = px::hex(0xFFC060);
  }
}
inline void draw_map(uint32_t now_ms) {
  if (map_dirty || now_ms - map_at > 20000) build_mapview(), map_dirty = false, map_at = now_ms;
  px::rect(0, 0, W, vh, px::hex(0x05080D));
  px::text(4, MAP_Y - 16, "GROUND TRACK", px::hex(0x9AAABB));
  memcpy(px::buf + MAP_Y * W, mapview, W * MAP_H * 2);
  double now = now_unix();
  int x, y, x2, y2;
  for (int k = 0; k + 1 < orb_n; k++) {
    double ta = orb_t0 + k * orb_step;
    map_xy(orb[k].lat, orb[k].lon, x, y);
    map_xy(orb[k + 1].lat, orb[k + 1].lon, x2, y2);
    if (abs(x2 - x) > W / 2) continue;
    bool ahead = ta >= now - orb_step;
    uint16_t c = ahead ? (orb[k].lit ? px::hex(0xFFD15A) : px::hex(0x6C8CC8)) : px::hex(0x4A525C);
    px::line(x, y, x2, y2, c);
  }
  if (!std::isnan(home_lat)) {
    map_xy(home_lat, home_lon, x, y);
    px::rect(x - 2, y - 2, 5, 5, 0x0000);
    px::rect(x - 1, y - 1, 3, 3, px::hex(0x7CFFB0));
  }
  if (have_data()) {
    float lat, lon, alt, hdg;
    state_at(now, lat, lon, alt, hdg);
    float psi = acosf(RE / (RE + alt));  // how far the station sees
    for (int a = 0; a < 360; a += 6) {
      float br = a * DEG, la = asinf(sinf(lat * DEG) * cosf(psi) + cosf(lat * DEG) * sinf(psi) * cosf(br));
      float lo = lon * DEG + atan2f(sinf(br) * sinf(psi) * cosf(lat * DEG), cosf(psi) - sinf(lat * DEG) * sinf(la));
      map_xy(la * RAD, wrap180(lo * RAD), x, y);
      px::put(x, y, px::hex(0xC8D2DC));
    }
    map_xy(lat, lon, x, y);
    px::disc(x, y, 3, 0x0000);
    px::disc(x, y, 2, px::hex(0xFFFFFF));
  }
  int ly = MAP_Y + MAP_H + 8;
  px::rect(4, ly + 2, 10, 2, px::hex(0xFFD15A)), px::text(18, ly - 1, "AHEAD", px::hex(0x9AAABB));
  px::rect(60, ly + 2, 10, 2, px::hex(0x6C8CC8)), px::text(74, ly - 1, "IN SHADOW", px::hex(0x9AAABB));
  px::rect(140, ly + 2, 10, 2, px::hex(0x4A525C)), px::text(154, ly - 1, "BEHIND", px::hex(0x9AAABB));
  if (!home_name.empty()) {
    px::rect(4, ly + 13, 3, 3, px::hex(0x7CFFB0));
    px::text(12, ly + 11, home_name.c_str(), px::hex(0x9AAABB));
  }
  px::rect(120, ly + 13, 3, 3, px::hex(0xFFFFFF)), px::text(128, ly + 11, "STATION", px::hex(0x9AAABB));
}

// ---- data in -----------------------------------------------------------------------------------------
inline float fnum(const std::string &s) { return s.empty() ? NAN : strtof(s.c_str(), nullptr); }
inline void update(const std::string &data) {
  size_t pos = 0;
  static std::string f[10];
  bool first = !have_data(), got_trk = false;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 10);
    const std::string &k = f[0];
    if (k == "now" && n >= 2) base_unix = strtod(f[1].c_str(), nullptr), base_ms = esphome::millis(), rx_ms = base_ms;
    else if (k == "src" && n >= 2) src = f[1];
    else if (k == "trk" && n >= 4) {
      trk_t0 = strtod(f[1].c_str(), nullptr), trk_step = std::max(1.0f, fnum(f[2]));
      const char *p = f[3].c_str();
      trk_n = 0;
      while (*p && trk_n < 64) {
        char *e;
        float la = strtof(p, &e);
        if (e == p || *e != ',') break;
        float lo = strtof(e + 1, &e);
        float al = *e == ',' ? strtof(e + 1, &e) : 420;
        trk[trk_n++] = {la, lo, al};
        p = e;
        while (*p == ' ') p++;
      }
      got_trk = true;
    } else if (k == "spd" && n >= 2) speed_kmh = fnum(f[1]);
    else if (k == "sun" && n >= 5) {
      sun_lat = fnum(f[1]), sun_lon = fnum(f[2]), sun_unix = base_unix;
      ev_kind = f[3].empty() ? 0 : f[3][0], ev_epoch = strtod(f[4].c_str(), nullptr);
      map_dirty = true;
    } else if (k == "lbl" && n >= 2) lbl = f[1];
    else if (k == "nxt" && n >= 3) nxt = f[1], nxt_epoch = strtod(f[2].c_str(), nullptr);
    else if (k == "pass" && n >= 7) {
      pass_kind = f[1].empty() ? 0 : f[1][0], pass_start = strtod(f[2].c_str(), nullptr), pass_el = fnum(f[3]);
      pass_d1 = f[4], pass_d2 = f[5], pass_when = f[6];
    } else if (k == "kp" && n >= 2) kp = fnum(f[1]);
    else if (k == "home" && n >= 4) home_lat = fnum(f[1]), home_lon = fnum(f[2]), home_name = f[3];
    else if (k == "orb" && n >= 4) {
      orb_t0 = strtod(f[1].c_str(), nullptr), orb_step = std::max(1.0f, fnum(f[2]));
      const char *p = f[3].c_str();
      orb_n = 0;
      while (*p && orb_n < 112) {
        char *e;
        float la = strtof(p, &e);
        if (e == p || *e != ',') break;
        float lo = strtof(e + 1, &e);
        int lit = *e == ',' ? (int) strtol(e + 1, &e, 10) : 1;
        orb[orb_n++] = {la, lo, (uint8_t) lit};
        p = e;
        while (*p == ' ') p++;
      }
    } else if (k == "cld" && n >= 9) {
      cg_in.id = atoi(f[1].c_str()), cg_in.lat0 = fnum(f[2]), cg_in.lon0 = fnum(f[3]);
      cg_in.dlat = fnum(f[4]), cg_in.dlon = fnum(f[5]);
      cg_in.inv_dlat = 1.0f / cg_in.dlat, cg_in.inv_dlon = 1.0f / cg_in.dlon;
      cg_in.rows = clampi(atoi(f[6].c_str()), 0, CLN), cg_in.cols = clampi(atoi(f[7].c_str()), 0, CLN), cg_in.age = fnum(f[8]);
      cl_rows_in = 0;
      if (cl_in) memset(cl_in, 0, CLN * CLN);
      else cg_in.id = -1;
    } else if (k == "c" && n >= 4 && cl_in) {
      int row = atoi(f[2].c_str());
      if (atoi(f[1].c_str()) != cg_in.id || row < 0 || row >= cg_in.rows) continue;
      size_t len = std::min(f[3].size(), (size_t) cg_in.cols);
      for (size_t i = 0; i < len; i++) cl_in[row * CLN + i] = (uint8_t) clampi(f[3][i] - '0', 0, 15);
      if (++cl_rows_in >= cg_in.rows) {  // a whole patch: use it from the next repaint
        std::swap(cl, cl_in);
        cg = cg_in, cl_ok = true;
        cg_in.id = -1;
      }
    } else if (k == "fl" && n >= 2) {
      const char *p = f[1].c_str();
      uint32_t t0 = esphome::millis() + 400;
      while (*p) {
        char *e;
        float dt = strtof(p, &e);
        if (e == p || *e != ',') break;
        float la = strtof(e + 1, &e);
        if (*e != ',') break;
        float lo = strtof(e + 1, &e);
        flashes[flash_w++ & 63] = {la, lo, t0 + (uint32_t) (clampf(dt, 0, 90) * 1000)};
        p = e;
        while (*p == ' ') p++;
      }
    }
  }
  if (got_trk && first && have_data() && ready) build_now();
}

inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

#if __has_include("esphome/core/preferences.h")
}  // namespace cupola
#include "esphome/core/preferences.h"
namespace cupola {
inline void remember_strip(bool save) {
  static esphome::ESPPreferenceObject pref = esphome::global_preferences->make_preference<uint8_t>(0xC0901A01u);
  uint8_t v = strip_on ? 1 : 0;
  if (save) pref.save(&v);
  else if (pref.load(&v)) strip_on = v != 0;
}
#else
inline void remember_strip(bool) {}
#endif
// The picture is always laid out and painted for the whole screen, centred where it is with the strip showing;
// the strip only covers its lower rows. Hiding it moves nothing: the window, frame and ground simply continue.
inline void layout() { vh = H, CY = SH / 2, win_r = 134, MAP_Y = 24; }
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD || !ready) return;
  int old = view;
  bool old_strip = strip_on, redo = false;
  if (e == px::SWIPE_LEFT) view = (view + 1) % 3;
  else if (e == px::SWIPE_RIGHT) view = (view + 2) % 3;
  else if (e == px::SWIPE_DOWN) strip_on = false;
  else if (e == px::SWIPE_UP) strip_on = true;
  else if (e == px::TAP) labels_on = !labels_on, redo = true;
  if (strip_on != old_strip) remember_strip(true);  // nothing to repaint: the strip just covers or uncovers
  if (view != old) map_dirty = true, redo = true;
  if (redo && view != 2) build_now();
  else if (redo) build_frame(2), built_view = 2;
}

// ---- entry points ------------------------------------------------------------------------------------
inline void make_tables() {
  for (int i = 0; i < 256; i++) {
    float mu = i / 196.0f - 0.30f, m = std::max(0.0f, mu);
    DAYF[i] = (uint8_t) (255 * smooth(-0.11f, 0.05f, mu));
    INTEN[i] = (uint16_t) (256 * (0.32f + 0.64f * powf(m, 0.6f)));
    TWI[i] = (uint8_t) (255 * expf(-(mu - 0.02f) * (mu - 0.02f) / (0.11f * 0.11f)));
    GLINT[i] = (uint8_t) (215 * powf(0.80f + i / 1275.0f, 70.0f));
  }
  for (int i = 0; i <= 64; i++) {
    float ce = std::max(0.015f, i / 64.0f);
    HAZE[i] = (uint8_t) (255 * clampf(1.0f - expf(-0.13f / ce) - 0.10f, 0, 1));
  }
  for (int k = 0; k < 13; k++) BAND_S[k] = NOISE_PER_DEG * cosf(std::min(k * 8.0f, 86.0f) * DEG);
  uint32_t seed = 12345;
  for (auto &s : stars) {
    seed = seed * 1664525u + 1013904223u;
    s.a = (seed >> 8) / 16777216.0f * 2 * PI;
    seed = seed * 1664525u + 1013904223u;
    s.b = ((seed >> 8) / 16777216.0f - 0.5f) * 1.5f;
    seed = seed * 1664525u + 1013904223u;
    int m = (seed >> 24);
    s.mag = (uint8_t) (70 + (m * m * m >> 16) * 185 / 255);
  }
  for (auto &f : flashes) f.at = 0;
}
// Boot only asks for a start. Everything big lives in PSRAM and is taken on the first frames, one step a frame
// (buffers, land mask, colours, tables), so nothing heavy runs at boot and a failed allocation is tried again
// instead of drawing through a null pointer. The first picture needs nothing from the PC.
inline bool want_start = false;
inline int stage = 0;
inline void init() { want_start = true; }
template <typename T> inline bool take(T *&p, size_t n) {
  if (!p) p = (T *) heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  return p != nullptr;
}
inline bool start_step() {
  if (stage == 0) {
    bool ok = take(front, GW * (GHMAX + 1) * 2);
    ok = take(back, GW * (GHMAX + 1) * 2) && ok, ok = take(frame_col, W * H * 2) && ok;
    ok = take(mapbg, W * MAP_H * 2) && ok, ok = take(mapview, W * MAP_H * 2) && ok;
    ok = take(win, W * H) && ok, ok = take(tile, 256 * 256) && ok;
    ok = take(mask, (size_t) CUP_MW * CUP_MH / 8) && ok, ok = take(colmap, (size_t) CUP_CW * CUP_CH) && ok;
    ok = take(nd, NX * (NY + 1) * 7 * sizeof(float)) && ok;
    ok = take(cl, CLN * CLN) && ok, ok = take(cl_in, CLN * CLN) && ok;
    ok = take(city_v, CUP_NCITY * sizeof(V3)) && ok, ok = take(tile_acc, 256 * 256 * sizeof(float)) && ok;
    if (!ok) return false;
    memset(cl, 0, CLN * CLN), memset(cl_in, 0, CLN * CLN);
    memset(front, 0, GW * (GHMAX + 1) * 2), memset(back, 0, GW * (GHMAX + 1) * 2);
    remember_strip(false);
    layout();
    stage = 1;
  } else if (stage == 1) {
    unpack_mask();
    stage = 2;
  } else if (stage == 2) {
    unpack_colours();
    stage = 3;
  } else if (stage == 3) {
    make_tile();
    build_mapbg();
    for (int k = 0; k < CUP_NCITY; k++) city_v[k] = ll(CUP_CITY[k].lat * 0.01f, CUP_CITY[k].lon * 0.01f);
    make_tables();
    stage = 4;
  } else {
    build_now();
    last_ms = esphome::millis();
    return true;
  }
  return false;
}

inline uint32_t stat_us = 0, stat_max = 0, stat_n = 0, stat_at = 0;

inline void frame() {
  if (!ready) {
    if (!want_start || !px::buf || esphome::millis() < 1500) return;
    ready = start_step();
    if (!ready) {
      px::fill(0x0000);
      px::text_center(W / 2, 100, "CUPOLA", px::hex(0x9AAABB), 2);
      px::present();
      return;
    }
  }
  uint32_t t0 = esphome::micros(), now = esphome::millis();
  last_ms = now;
  frame_no++;
  handle_touch();
  if (view == 2) {
    draw_map(now);
  } else {
    build_step();
    show_ground();
    draw_flashes(now);
    draw_labels();
  }
  if (strip_on) draw_strip();
  px::present();
  uint32_t us = esphome::micros() - t0;
  stat_us += us, stat_n++;
  if (us > stat_max) stat_max = us;
  if (now - stat_at > 60000) {
    if (stat_n) ESP_LOGI("cupola", "frame avg %u us, max %u us (%u frames)", (unsigned) (stat_us / stat_n), (unsigned) stat_max, (unsigned) stat_n);
    stat_us = stat_max = stat_n = 0;
    stat_at = now;
  }
}

}  // namespace cupola

#pragma GCC pop_options
