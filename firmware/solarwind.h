// Solar Wind: the wind measured just upstream of Earth, streaming in from the left and bending around the magnetic
// field, seen from the evening side with the Sun to the left and north up.
//
// Measured (companion/sensecap/solarwind.py, from NOAA): speed, density, temperature and magnetic field of the wind,
// with the time each parcel reaches Earth; Kp, NOAA's storm scales, electrons over 2 MeV at GOES.
// Worked out from those with published formulas:
//   magnetopause   Shue et al. 1998, from the pressure and Bz
//   bow shock      Farris and Russell 1994, from the magnetosonic Mach number; conic of Farris et al. 1991
//   dipole tilt    from the date and time
// Modelled: the flow between shock and magnetopause (it conserves mass and energy between those two edges), and
// everything inside: field lines are a dipole squeezed to the magnetopause and drawn out into the tail, and the lines
// of the wind's own field ride the flow. When that field points south, lines that reach the nose join Earth's and
// are carried over the poles into the tail.
//
// Touch: tap the picture = names and distances, tap the numbers = all the data, swipe left/right = next view,
// swipe up/down = back to now, drag along the strip = an earlier time, which then plays forward to now,
// hold = the menu. The choices are kept across restarts.
//
// How it is drawn: a picture of the slow glow (`bg`, full width and half height) is redrawn a few rows at a time on
// core 0, which also moves the particles and lines; those mark an 8-bit trail buffer (colour class in the high 4 bits,
// brightness in the low 4) that core 1 adds onto the glow, sends to the panel and fades.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "solarwind_earth.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
// -O2 with the inner loops in IRAM, as inktank.h does: flash code runs through a cache the display shares.
#define SW_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define SW_HOT inline
#endif
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace solarwind {
using namespace px;
static const float PI_F = 3.14159265f;
static const int SH = 408;                 // rows of the picture; the strip is below
static const int HW = 240, HH = SH / 2;    // the glow is worked out at half size

inline void *slow_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {  // internal RAM while there is room, keeping a reserve for Wi-Fi and the API
#ifdef ESP_PLATFORM
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 60000) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
      memset(p, 0, n);
      return p;
    }
  }
#endif
  return slow_alloc(n);
}
inline float clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
inline float smooth(float a, float b, float x) {
  x = clampf((x - a) / (b - a), 0, 1);
  return x * x * (3 - 2 * x);
}
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

// ---- choices ---------------------------------------------------------------------------------------------------
struct View {
  const char *name;
  float scale, ex, ey;  // panel pixels per Earth radius, and where Earth is
};
static const int NVIEWS = 3;
static const View VIEWS[NVIEWS] = {{"WHOLE", 9.0f, 214, 210}, {"DAYSIDE", 16.0f, 336, 212}, {"TAIL", 7.0f, 96, 206}};
static const uint8_t CUT_MIN[4] = {0, 1, 5, 15}, REPLAY_MIN[4] = {0, 15, 30, 60};
struct Save {
  uint32_t magic;
  uint8_t view, cut, replay, lines, miles, week, pad[2];
  float v, n, t, bx, by, bz;  // the last conditions shown live, for a start without the PC
  uint32_t at;
};
static const uint32_t MAGIC = 0x53574E33;
inline Save cfg{MAGIC, 0, 2, 2, 1, 1, 0, {0, 0}, 0, 0, 0, 0, 0, 0, 0};
inline esphome::ESPPreferenceObject pref;
inline void save() { pref.save(&cfg); }

// ---- data from the PC ----------------------------------------------------------------------------------------------
static const int SLOT = 180, NSLOT = 3600;  // three-minute averages by arrival time: a week and a bit
struct Slot {
  uint32_t id;
  uint16_t v, n, t;  // km/s, protons per cubic centimetre x 100, K / 100
  int16_t bx, by, bz;
  uint8_t kp, lag;  // Kp x 10 (255 unknown); minutes from L1 to Earth
};
inline Slot *slots = nullptr;
inline uint32_t newest = 0;       // newest slot with data
inline uint32_t clock_unix = 0, clock_ms = 0, rx_ms = 0;
inline int utc_off = 0;
inline int kp100 = -1, sc_g = -1, sc_r = -1, sc_s = -1;
inline float electrons = -1;
inline char status[24] = "";
inline uint32_t data_rev = 0;
inline uint32_t unix_now() { return clock_unix ? clock_unix + (esphome::millis() - clock_ms) / 1000 : 0; }
inline const Slot *slot_at(uint32_t id) {
  const Slot &s = slots[id % NSLOT];
  return s.id == id && s.v ? &s : nullptr;
}
inline int hexv(char c) { return c <= '9' ? c - '0' : (c & 15) + 9; }

// Lines of tab-separated fields, read where they lie: a history line is long, and internal RAM has no room for copies.
inline void update(const char *data, size_t size) {
  const char *p = data, *end = data + size;
  while (p < end) {
    const char *e = (const char *) memchr(p, '\n', end - p);
    if (!e) e = end;
    const char *f[6];  // where each field starts; f[n] is one past the line
    int n = 0;
    f[n++] = p;
    for (const char *q = p; q < e && n < 6; q++)
      if (*q == '\t') f[n++] = q + 1;
    auto num = [&](int i) {  // a short number, copied out because the line has no end mark of its own
      char t[16];
      size_t k = 0;
      for (const char *q = f[i]; q < e && *q != '\t' && k < sizeof t - 1; q++) t[k++] = *q;
      t[k] = 0;
      return atof(t);
    };
    const char kind = p + 1 < e && p[1] == '\t' ? *p : 0;
    p = e + 1;
    if (kind == 't' && n >= 3) {
      double t = num(1);
      if (t > 1700000000.0 && t < 4294967295.0) clock_unix = (uint32_t) t, clock_ms = esphome::millis(), utc_off = (int) num(2);
    } else if (kind == 'h' && n >= 3) {
      double first = num(1);
      if (first < 9000000.0 || first > 23000000.0) continue;
      uint32_t id = (uint32_t) first;
      for (const char *h = f[2]; h + 28 <= e; h += 28, id++) {
        int b[14];
        for (int i = 0; i < 14; i++) b[i] = (hexv(h[2 * i]) << 4 | hexv(h[2 * i + 1])) & 255;
        Slot &s = slots[id % NSLOT];
        s.v = b[0] << 8 | b[1], s.n = b[2] << 8 | b[3], s.t = b[4] << 8 | b[5];
        s.bx = (int16_t) (b[6] << 8 | b[7]), s.by = (int16_t) (b[8] << 8 | b[9]), s.bz = (int16_t) (b[10] << 8 | b[11]);
        s.kp = b[12], s.lag = b[13], s.id = id;
        if (s.v && id > newest) newest = id;
      }
    } else if (kind == 's' && n >= 6) {
      kp100 = (int) num(1), sc_g = (int) num(2), sc_r = (int) num(3), sc_s = (int) num(4), electrons = (float) num(5);
    } else if (kind == 'i') {
      snprintf(status, sizeof status, "%.*s", n >= 2 ? (int) std::min<ptrdiff_t>(e - f[1], sizeof status - 1) : 0, n >= 2 ? f[1] : "");
    }
  }
  rx_ms = esphome::millis();
  data_rev++;
}
inline void update(const std::string &data) { update(data.data(), data.size()); }

// ---- conditions ----------------------------------------------------------------------------------------------------
struct Cond {
  float v, n, t, bx, by, bz;
  int kp10, lag;  // -1 unknown; minutes the wind took from L1
};
// The wind at a moment of arrival, interpolated between the slots around it; gaps up to half an hour are bridged.
inline bool cond_at(double when, Cond &c) {
  double x = when / SLOT - 0.5;
  uint32_t i = (uint32_t) x;
  const Slot *a = nullptr, *b = nullptr;
  uint32_t ia = i, ib = i + 1;
  for (int k = 0; k <= 10 && !a; k++) ia = i - k, a = slot_at(ia);
  for (int k = 1; k <= 11 && !b; k++) ib = i + k, b = slot_at(ib);
  if (!a && !b) return false;
  if (!a) a = b;
  if (!b) b = a;
  float f = a == b ? 0 : (float) ((x - ia) / (double) (ib - ia));
  c.v = lerp(a->v, b->v, f), c.n = lerp(a->n, b->n, f) * 0.01f, c.t = lerp(a->t, b->t, f) * 100;
  c.bx = lerp(a->bx, b->bx, f) * 0.1f, c.by = lerp(a->by, b->by, f) * 0.1f, c.bz = lerp(a->bz, b->bz, f) * 0.1f;
  c.kp10 = a->kp != 255 ? a->kp : -1, c.lag = a->lag;
  return true;
}
inline Cond target{400, 5, 100000, -3, 3, 1, -1, 0}, cur = target;
inline bool have_data = false;
enum Mode : uint8_t { LIVE, SCRUB, REPLAY };
inline Mode mode = LIVE;

// What follows from them. Lengths in Earth radii, angles in radians.
struct Shape {
  float pdyn, mach, r0, alpha, rs, tilt, south, v0;
};
inline Shape sh{};
inline float dipole_tilt(double t) {
  // Angle of the dipole axis out of the plane square to the Sun's direction: + when its north end leans sunward.
  double d = t / 86400.0 - 10957.5;  // days since 2000-01-01 12:00
  float g = (float) fmod(357.529 + 0.98560028 * d, 360.0) * PI_F / 180;
  float q = (float) fmod(280.459 + 0.98564736 * d, 360.0);
  float l = (q + 1.915f * sinf(g) + 0.020f * sinf(2 * g)) * PI_F / 180, ob = 23.437f * PI_F / 180;
  float dec = asinf(sinf(ob) * sinf(l)), ra = atan2f(cosf(ob) * sinf(l), cosf(l));
  float gmst = (float) fmod(280.46062 + 360.98564737 * d, 360.0) * PI_F / 180;
  float lon = ra - gmst;                                                    // where the Sun is overhead
  static const float PLAT = 80.9f * PI_F / 180, PLON = -72.8f * PI_F / 180;  // geomagnetic pole, IGRF 2025
  return asinf(sinf(dec) * sinf(PLAT) + cosf(dec) * cosf(PLAT) * cosf(lon - PLON));
}
inline Shape shape_of(const Cond &c, double when) {
  Shape s;
  s.v0 = c.v;
  s.pdyn = std::max(0.05f, 2.0e-6f * c.n * c.v * c.v);  // nPa, with the usual allowance for helium
  float cs2 = 1.38e-23f * 1.6667f * (c.t + 1.4e5f) / 1.673e-27f * 1e-6f;  // sound, electrons taken as 140,000 K
  float b2 = c.bx * c.bx + c.by * c.by + c.bz * c.bz, va2 = 475.0f * b2 / std::max(0.1f, c.n);
  s.mach = clampf(c.v / sqrtf(cs2 + va2), 1.5f, 20);
  s.r0 = (10.22f + 1.29f * tanhf(0.184f * (c.bz + 8.14f))) * powf(s.pdyn, -1 / 6.6f);
  s.alpha = (0.58f - 0.007f * c.bz) * (1 + 0.024f * logf(s.pdyn));
  float m2 = s.mach * s.mach;
  s.rs = s.r0 * (1 + 1.1f * (0.6667f * m2 + 2) / (2.6667f * (m2 - 1)));
  s.tilt = when > 1e9 ? dipole_tilt(when) : -0.3f;
  s.south = smooth(0.5f, 9, -c.bz);
  return s;
}

// ---- view geometry ---------------------------------------------------------------------------------------------------
// Angles around Earth are 16-bit turns from the nose, north positive. Radii are in 1/256 Earth radius.
inline const View *vw = &VIEWS[0];
inline uint16_t *pol = nullptr;  // [HH][HW][2]: radius and angle of each half-size pixel
inline void build_polar() {
  for (int j = 0; j < HH; j++)
    for (int i = 0; i < HW; i++) {
      float x = (vw->ex - (i * 2 + 0.5f)) / vw->scale, z = (vw->ey - (j * 2 + 0.5f)) / vw->scale;
      uint16_t *p = pol + (j * HW + i) * 2;
      p[0] = (uint16_t) std::min(65535.0f, sqrtf(x * x + z * z) * 256);
      p[1] = (uint16_t) (int) lroundf(atan2f(z, x) * 32768 / PI_F);
    }
}
static const int NT = 512;  // steps in the half turn from nose to tail
struct Edges {
  uint16_t mp[NT + 2], bs[NT + 2], inv[NT + 2], imp[NT + 2];  // radii; 2^24 / (bs - mp); 2^24 / mp / 256
  int16_t lean[256];   // by radius / 64: turn from the dipole's frame to the picture, with the tail's slow wave
  float zmp[64];       // half height of the magnetopause by distance down the tail (1 Earth radius a step)
};
inline Edges *ed = nullptr;
inline float *sin_t = nullptr;  // 1024 steps a turn
inline float tsin(float turns) {
  float x = turns * 1024 + 1048576.0f;
  int i = (int) x;
  float a = sin_t[i & 1023];
  return a + (sin_t[(i + 1) & 1023] - a) * (x - i);
}
inline float clock_s = 0;  // seconds of animation
static const float HINGE = 8.5f;
inline float lean_of(float r) {  // radians added to the dipole frame's angle (north positive on the dayside)
  float a = -sh.tilt * std::min(1.0f, HINGE / std::max(r, 0.1f));
  if (r > 9) a += 0.55f * (1 + sh.south) * smooth(9, 20, r) * tsin(r * 0.045f - clock_s * 0.11f) / r;
  return a;
}
inline float mp_at(float th) { return sh.r0 * powf(2 / (1 + cosf(th) + 1e-4f), sh.alpha); }
inline void build_edges() {
  const float ecc = 0.81f, L = sh.rs * (1 + ecc);
  for (int i = 0; i <= NT + 1; i++) {
    float th = std::min(i, NT) * PI_F / NT;
    float m = std::min(200.0f, mp_at(th)), b = std::min(250.0f, std::max(m + 1.0f, L / (1 + ecc * cosf(th))));
    ed->mp[i] = (uint16_t) (m * 256), ed->bs[i] = (uint16_t) (b * 256);
    ed->inv[i] = (uint16_t) std::min(65535, (1 << 24) / (ed->bs[i] - ed->mp[i]));
    ed->imp[i] = (uint16_t) std::min(65535, (1 << 24) / ed->mp[i]);
  }
  for (int i = 0; i < 256; i++) ed->lean[i] = (int16_t) (lean_of(i * 0.25f + 0.1f) * 32768 / PI_F);
  float th = PI_F / 2;
  for (int k = 0; k < 64; k++) {  // walk the angle until the boundary is k radii behind Earth
    while (th < PI_F * 0.985f && -mp_at(th) * cosf(th) < k) th += 0.01f;
    ed->zmp[k] = mp_at(th) * sinf(th);
  }
}
inline float mp_turn(uint16_t ph) {  // magnetopause radius (Earth radii) at a turn
  uint32_t a = ph & 0x8000 ? 65536 - ph : ph;
  int i = a >> 6;
  return (ed->mp[i] + ((int) (ed->mp[i + 1] - ed->mp[i]) * (int) (a & 63) >> 6)) * (1 / 256.0f);
}
inline float zmp_at(float back) {  // half height at `back` radii behind Earth
  back = clampf(back, 0, 62.9f);
  int i = (int) back;
  return lerp(ed->zmp[i], ed->zmp[i + 1], back - i);
}

// ---- colour -------------------------------------------------------------------------------------------------------------
// Trail classes: 0-10 temperature, a quarter of a power of ten each from 20,000 K, then the kinds of line and light.
enum Cls { C_CLOSED = 11, C_WIND, C_OPEN, C_BELT, C_FLASH };
static const uint32_t RAMP[16] = {0x2450E8, 0x2C74FF, 0x3A98FF, 0x54BCFF, 0x78D6FF, 0xB4DCFF, 0xEADCFF, 0xFFD494,
                                  0xFFAA30, 0xFF7E20, 0xFF5232, 0x66C4F4, 0xC8D4F0, 0xFF4FA8, 0x9A6CFF, 0xFFE6F2};
inline float heat_of(float t) { return clampf((log10f(t) - 4.3f) * 4, 0, 10.9f); }
inline uint32_t *lut = nullptr, *lut_dim = nullptr;  // 256 trail values as 565 spread over 32 bits, green in the high half
inline uint32_t spread(uint16_t c) { return (c | (uint32_t) c << 16) & 0x07E0F81Fu; }
static const int VEIL_LEVEL = 13;  // how bright the picture is right behind the numbers, of 32
inline void build_lut() {
  for (int c = 0; c < 16; c++)
    for (int b = 0; b < 16; b++) {
      float t = powf(b / 15.0f, 1.35f);
      for (int k = 0; k < 2; k++, t *= VEIL_LEVEL / 32.0f)
        (k ? lut_dim : lut)[c * 16 + b] = spread(rgb((RAMP[c] >> 16) * t, ((RAMP[c] >> 8) & 255) * t, (RAMP[c] & 255) * t));
    }
}
// Glow colours: three 9-bit channels with a guard bit above each (blue 0-8, green 10-18, red 20-28).
static const uint32_t GUARD = 1u << 29 | 1u << 19 | 1u << 9;
inline uint32_t pk(float r, float g, float b) {
  return (uint32_t) clampf(r, 0, 511) << 20 | (uint32_t) clampf(g, 0, 511) << 10 | (uint32_t) clampf(b, 0, 511);
}
inline uint32_t pkh(uint32_t c, float k) { return pk((c >> 16) * 2 * k, ((c >> 8) & 255) * 2 * k, (c & 255) * 2 * k); }
inline uint32_t ramp_mix(float h, float k) {  // the temperature ramp at a fractional class
  int i = (int) h;
  float f = h - i;
  uint32_t a = RAMP[i], b = RAMP[std::min(10, i + 1)];
  return pk(lerp(a >> 16, b >> 16, f) * 2 * k, lerp((a >> 8) & 255, (b >> 8) & 255, f) * 2 * k,
            lerp(a & 255, b & 255, f) * 2 * k);
}
__attribute__((always_inline)) inline uint32_t add_sat(uint32_t a, uint32_t b) {
  uint32_t s = a + b, m = s & GUARD;
  return (s | (m - (m >> 9))) & ~GUARD;
}

// ---- flow ------------------------------------------------------------------------------------------------------------------
// A node every 4 pixels: velocity in hundredths of the free wind's speed, temperature class x 16, and the strength of
// the eddies; the top bit marks the inside of the magnetosphere, where wind particles are taken out.
struct Node {
  int8_t vx, vy;
  uint8_t heat, eddy;
};
static const int GC = 4, GW = 480 / GC + 2, GH = SH / GC + 2;
inline Node *grid = nullptr;
struct Radial {  // along the shock, one entry per 2 steps of Edges
  float st, ct, rb2, drb2, dmp, dbs, n, tmp;  // sin, cos, (rho at the shock)^2 / 2 and its slope, slopes, density jump
};
static const int NR = NT / 2;
inline Radial *rad = nullptr;
inline uint8_t eddy_at[2][NR + 1];  // by hemisphere (north first)
static const float GA = 0.7f;       // how evenly the flow fills the sheath from magnetopause (slow) to shock
inline float sheath_density(float th, float f) {  // relative to the jump at the shock
  float w = lerp(1.15f, 0.42f, smooth(0.3f, 2.2f, th));
  return w + (1 - w) * f;
}
inline float flow_warm = 12.1f;  // K per (km/s)^2 lost: m / 10 k, for protons and electrons sharing the heat
inline void build_radial() {
  const float step = PI_F / NR;
  float bl = sqrtf(cur.bx * cur.bx + cur.by * cur.by + cur.bz * cur.bz) + 0.01f;
  for (int i = 0; i <= NR; i++) {
    Radial &q = rad[i];
    float th = std::max(0.3f, (float) i) * step;
    q.st = sinf(th), q.ct = cosf(th);
    auto bs = [](int k) { return ed->bs[std::min(NT, std::max(0, k))] / 256.0f; };
    auto mp = [](int k) { return ed->mp[std::min(NT, std::max(0, k))] / 256.0f; };
    int k = i * 2, lo = std::max(0, k - 4), hi = std::min(NT, k + 4);
    float w = (hi - lo) * PI_F / NT, b = bs(k);
    q.dbs = i ? (bs(hi) - bs(lo)) / w : 0, q.dmp = i ? (mp(hi) - mp(lo)) / w : 0;
    q.rb2 = 0.5f * b * b * q.st * q.st;
    q.drb2 = b * q.dbs * q.st * q.st + b * b * q.st * q.ct;
    // shock normal, and from it the part of the Mach number that counts
    float nl = sqrtf(1 + q.dbs * q.dbs / (b * b)), nr = 1 / nl, nt = -q.dbs / b / nl;
    float nx = nr * q.ct - nt * q.st, nz = nr * q.st + nt * q.ct, mn = std::max(1.25f, sh.mach * fabsf(nx));
    q.n = (2.6667f * mn * mn) / (0.6667f * mn * mn + 2);
    for (int s = 0; s < 2; s++) {
      // where the wind's field runs along the normal (a quasi-parallel shock) the sheath behind is rougher
      float c = fabsf(nx * cur.bx + (s ? -nz : nz) * cur.bz) / bl;
      eddy_at[s][i] = (uint8_t) (14 + 34 * smooth(0.45f, 0.95f, c));
    }
  }
}
// Velocity (units of the free wind, x sunward, z away from the axis) at fraction f across the sheath; returns the
// density against the free wind's. Everything that crosses the shock is carried along: where that would take more than
// the wind's own speed, the gas is denser instead.
inline float sheath_flow(int i, float r, float f, float &vx, float &vz) {
  const Radial &q = rad[i];
  float d = (ed->bs[i * 2] - ed->mp[i * 2]) / 256.0f, th = i * PI_F / NR;
  float g = f * (GA + (1 - GA) * f), dg = GA + 2 * (1 - GA) * f;
  float ft = -(q.dmp + f * (q.dbs - q.dmp)) / d;
  float n = q.n * sheath_density(th, f);
  float vt = q.rb2 * dg / (r * q.st * d) / n, vr = -(q.drb2 * g + q.rb2 * dg * ft) / (r * r * q.st) / n;
  vx = vr * q.ct - vt * q.st, vz = vr * q.st + vt * q.ct;
  float s = sqrtf(vx * vx + vz * vz);
  if (s > 1.05f) vx *= 1.05f / s, vz *= 1.05f / s, n *= s / 1.05f;
  return n;
}
inline void build_grid_row(int gy) {
  Node *o = grid + gy * GW;
  const float up_heat = heat_of(cur.t), v2 = cur.v * cur.v;
  for (int gx = 0; gx < GW; gx++, o++) {
    int hx = std::min(HW - 1, gx * 2), hy = std::min(HH - 1, gy * 2);
    const uint16_t *p = pol + (hy * HW + hx) * 2;
    float r = p[0] / 256.0f;
    bool south = p[1] & 0x8000;
    uint32_t a = south ? 65536 - p[1] : p[1];
    int i = a >> 7, k = i * 2;
    float mp = ed->mp[k] / 256.0f, bs = ed->bs[k] / 256.0f;
    if (r >= bs) {
      *o = {100, 0, (uint8_t) (up_heat * 16), (uint8_t) 2};
      continue;
    }
    float f = (r - mp) / (bs - mp), vx, vz;
    sheath_flow(i, std::max(r, mp), std::max(f, 0.03f), vx, vz);
    float sp2 = vx * vx + vz * vz;
    uint8_t eddy = eddy_at[south][i];
    if (f < 0) {  // just inside: the same flow with a push back out, so nothing seeps in
      vx += 0.35f * rad[i].ct, vz += 0.35f * rad[i].st;
      eddy = (mp - r) * vw->scale > 10 ? 128 : 4;
    }
    o->vx = (int8_t) lroundf(-vx * 100), o->vy = (int8_t) lroundf((south ? vz : -vz) * 100);
    o->heat = (uint8_t) (heat_of(cur.t + flow_warm * v2 * std::max(0.0f, 1 - sp2)) * 16);
    o->eddy = eddy;
  }
}
struct Flow {
  float vx, vy;
  bool in;
};
inline Flow flow_at(float x, float y) {  // panel pixels; velocity as a share of the free wind
  if (x < 0) return {1, 0, false};
  float gx = clampf(x, 0, 479) / GC, gy = clampf(y, 0, SH - 1) / GC;
  int i = (int) gx, j = (int) gy;
  gx -= i, gy -= j;
  const Node *p = grid + j * GW + i;
  float a = (1 - gx) * (1 - gy), b = gx * (1 - gy), c = (1 - gx) * gy, d = gx * gy;
  return {(p[0].vx * a + p[1].vx * b + p[GW].vx * c + p[GW + 1].vx * d) * 0.01f,
          (p[0].vy * a + p[1].vy * b + p[GW].vy * c + p[GW + 1].vy * d) * 0.01f, (p[0].eddy & 128) != 0};
}

// ---- trails ---------------------------------------------------------------------------------------------------------------------
inline uint8_t *trail = nullptr;
__attribute__((always_inline)) inline void mark(int x, int y, uint8_t t) {
  if ((unsigned) x >= 480 || (unsigned) y >= (unsigned) SH) return;
  uint8_t &o = trail[y * 480 + x];
  if ((o & 15) <= (t & 15)) o = t;
}
// A smooth line: two pixels share each step by how near they are.
SW_HOT void draw_line(float x0, float y0, float x1, float y1, int cls, float b) {
  if ((x0 < 0 && x1 < 0) || (x0 > 479 && x1 > 479) || (y0 < 0 && y1 < 0) || (y0 > SH - 1 && y1 > SH - 1)) return;
  float dx = x1 - x0, dy = y1 - y0;
  const bool steep = fabsf(dy) > fabsf(dx);
  if (steep) std::swap(x0, y0), std::swap(x1, y1), std::swap(dx, dy);
  if (dx < 0) std::swap(x0, x1), std::swap(y0, y1);
  int a = (int) ceilf(x0), e = (int) floorf(x1);
  if (a > e) return;
  const int lim = steep ? SH - 1 : 479;
  float g = x1 > x0 ? (y1 - y0) / (x1 - x0) : 0;
  if (a < 0) a = 0;
  if (e > lim) e = lim;
  int32_t y = (int32_t) ((y0 + g * (a - x0)) * 65536), dq = (int32_t) (g * 65536);
  const int ib = (int) (b * 256);
  const uint8_t c = cls << 4;
  for (; a <= e; a++, y += dq) {
    int i = y >> 16, f = (y >> 8) & 255;
    uint8_t p = (ib * (256 - f) + 24000) >> 16, q = (ib * f + 24000) >> 16;
    if (steep) {
      if (p) mark(i, a, c | p);
      if (q) mark(i + 1, a, c | q);
    } else {
      if (p) mark(a, i, c | p);
      if (q) mark(a, i + 1, c | q);
    }
  }
}

// ---- wind particles ----------------------------------------------------------------------------------------------------------------
struct Part {
  int16_t x, y;  // 1/64 pixel
  uint8_t seed, life;
};
static const int NPART = 6000;
inline Part *parts = nullptr;
inline int active = 4000;
inline int8_t *wob = nullptr;  // 256 steps of a rough wave
inline int wind_count() { return (int) clampf(3300 + 900 * log2f(std::max(0.25f, cur.n) / 1.5f), 2400, NPART); }
inline void scatter() {  // a full field at once after a change of view; the flow sorts it out within seconds
  active = wind_count();
  for (int i = 0; i < active; i++) {
    Part &p = parts[i];
    for (int k = 0; k < 6; k++) {
      p.x = (int16_t) ((int) (rnd() % (736 * 64)) - 256 * 64), p.y = (int16_t) (rnd() % (SH * 64));
      if (p.x < 0 || !(grid[(p.y >> 8) * GW + (p.x >> 8)].eddy & 128)) break;
    }
    p.seed = rnd(), p.life = rnd();
  }
}
inline void match_density() {  // thins out anywhere, thickens from the left
  const int want = wind_count();
  for (int k = 0; k < 120 && active > want; k++) active--, parts[rnd() % (active + 1)] = parts[active];
  for (int k = 0; k < 120 && active < want; k++) {
    Part &p = parts[active++];
    p.x = -(int) (rnd() & 16383), p.y = (int16_t) (rnd() % (SH * 64)), p.seed = rnd(), p.life = 90 + (rnd() & 127);
  }
}
// Particles of the same row side by side in the array share cache lines of the trail picture, which saves trips to PSRAM.
inline Part *sorted = nullptr;
inline void sort_wind() {
  static uint16_t at[SH + 1];
  memset(at, 0, sizeof at);
  for (int i = 0; i < active; i++) at[(parts[i].y >> 6) + 1]++;
  for (int y = 0; y < SH; y++) at[y + 1] += at[y];
  for (int i = 0; i < active; i++) sorted[at[parts[i].y >> 6]++] = parts[i];
  memcpy(parts, sorted, active * sizeof(Part));
}
SW_HOT void step_wind(int n, int k, int t1, int t2) {
  // k: pixels a frame at full speed, x 64 / 100 x 1024
  uint32_t rn = rng_state | 1;
  for (Part *p = parts, *end = parts + n; p < end; p++) {
    int x = p->x, y = p->y;
    const uint32_t seed = p->seed;
    int vx = 100, vy = 0, heat, boost = 0;
    if (x < 0) {
      heat = grid[(y >> 8) * GW].heat;
    } else {
      const Node *g = grid + (y >> 8) * GW + (x >> 8);
      const int fx = x & 255, fy = y & 255;
      const Node a = g[0], b = g[1], c = g[GW], d = g[GW + 1];
      if (a.eddy & 128) goto fresh;
      vx = ((a.vx * (256 - fx) + b.vx * fx) * (256 - fy) + (c.vx * (256 - fx) + d.vx * fx) * fy) >> 16;
      vy = ((a.vy * (256 - fx) + b.vy * fx) * (256 - fy) + (c.vy * (256 - fx) + d.vy * fx) * fy) >> 16;
      heat = a.heat;
      const int e = a.eddy;
      const int w1 = wob[((x >> 7) + (wob[((y >> 6) + t2) & 255] >> 1) - t1) & 255];
      const int w2 = wob[((y >> 7) + (wob[((x >> 6) - t1) & 255] >> 1) + t2) & 255];
      vx += (w1 * e) >> 8, vy += (w2 * e) >> 7;
      if (vx < 97) boost = a.vx > 96 || b.vx > 96 ? 5 : 2;  // at the shock; behind it
    }
    {
      const int pace = k + ((k * ((int) seed - 128)) >> 10);  // the gas has a spread of speeds
      const int nx = x + ((vx * pace) >> 10), ny = y + ((vy * pace) >> 10);
      if (nx >= 480 * 64 || (unsigned) ny >= (unsigned) SH * 64) goto fresh;
      if (vx < 30 && --p->life == 0) goto fresh;  // the slowest water at the nose gets renewed too
      int cls = (heat + (seed & 15)) >> 4;
      int br = 5 + (seed >> 5) + boost;
      if (br > 15) br = 15;
      const uint8_t t = (cls > 10 ? 10 : cls) << 4 | br;
      int x0 = x >> 6, y0 = y >> 6;
      const int x1 = nx >> 6, y1 = ny >> 6, ax = abs(x1 - x0), ay = abs(y1 - y0), s = ax > ay ? ax : ay;
      if (s <= 1) {
        mark(x1, y1, t);
      } else {
        const int qx = ((x1 - x0) << 8) / s, qy = ((y1 - y0) << 8) / s;
        int px_ = (x0 << 8) + 128, py_ = (y0 << 8) + 128;
        for (int i = 0; i < s; i++) px_ += qx, py_ += qy, mark(px_ >> 8, py_ >> 8, t);
      }
      p->x = nx, p->y = ny;
      continue;
    }
  fresh:
    // in again at the left, up to 256 pixels off the edge so that bunches even out
    rn ^= rn << 13, rn ^= rn >> 17, rn ^= rn << 5;
    p->x = -(int) (rn & 16383), p->y = (rn >> 14) % (SH * 64), p->seed = rn >> 24, p->life = 90 + (rn >> 16 & 127);
  }
  rng_state = rn;
}

// ---- magnetosphere geometry --------------------------------------------------------------------------------------------------------
struct Pt {
  float x, y;
};
// A point given in the dipole's own frame (radius, angle from the nose side of its equator, north positive) to the panel,
// squeezed so that nothing leaves the magnetopause.
inline Pt place(float r, float ang) {
  float a = ang + lean_of(r);
  uint16_t ph = (uint16_t) (int) (a * (32768 / PI_F));
  float mp = mp_turn(ph), u = r / mp;
  if (u > 0.8f) r = mp * (0.8f + 0.18f * (1 - expf((0.8f - u) / 0.18f)));
  return {vw->ex - r * cosf(a) * vw->scale, vw->ey - r * sinf(a) * vw->scale};
}
inline float powq(float x, float p) { return x <= 0 ? 0 : powf(x, p); }
// Closed line, dayside: L is where it crosses the equator. Outer ones fill out towards the boundary and its cusps.
inline Pt day_line(float L, float lam, float lamf) {
  float c = cosf(lam), rd = L * c * c, q = L / sh.r0, w = smooth(0.4f, 1, q) * 0.92f;
  if (w > 0) {
    float a = lam + lean_of(L);
    float m = mp_turn((uint16_t) (int) (a * (32768 / PI_F)));
    float e = fabsf(lam) / lamf;
    float e2 = e * e, ro = m * std::min(q, 1.0f) * powq(1 - e2 * e2 * e2 * e2, 0.6f);
    rd = lerp(rd, std::max(ro, rd), w);
  }
  return place(std::max(1.0f, rd), lam);
}
// Closed line, nightside: X is how far down the tail it closes. Long ones are drawn out and thinned.
inline Pt night_line(float X, float lam, float thin) {
  float Ld = X <= 6 ? X : 6 + (X - 6) * (0.40f - 0.10f * thin), c = cosf(lam);
  float rho = Ld * c * c * c, z = Ld * c * c * sinf(lam);
  if (X > 6) {
    float k = std::max(0.0f, rho - 4) / (Ld - 4);
    rho += (X - Ld) * k * k, z *= 1 - 0.25f * k;
  }
  float r = sqrtf(rho * rho + z * z);
  return place(std::max(1.0f, r), PI_F - atan2f(z, rho));
}
// Open line in a tail lobe: w is how far it lies from the sheet (0) to the magnetopause (1).
inline Pt lobe_line(float w, float s, int hemi, float end) {
  float back = -0.35f + 0.6f * w + (end + 1) * powf(s, 1.8f);  // starts over the pole
  float b = std::max(0.0f, back), top = zmp_at(b), mid = b * sinf(-lean_of(std::max(b, 1.0f)));  // the tail's middle
  float z = mid + hemi * w * (top - hemi * mid);
  float rise = 1 - powf(1 - s, 7);
  return {vw->ex + back * vw->scale, vw->ey - lerp(hemi, z, rise) * vw->scale};
}
// The inside part of a line joined to the wind, from the pole (s = 0) out to where it crosses the boundary at angle th.
inline Pt joined_line(float th, float s, int hemi) {
  float foot = PI_F * 0.5f + hemi * lean_of(1);  // the pole, as an angle on this side
  foot = lerp(foot - 0.20f, foot + 0.15f, smooth(0.6f, 2.2f, th));
  float a = foot + (th - foot) * s * s;
  float m = mp_turn((uint16_t) (int) (hemi * a * (32768 / PI_F)));
  float u0 = 1 / m, u = u0 + (1 - u0) * (1 - (1 - s) * (1 - s));
  float r = u * m;
  return {vw->ex - r * cosf(a) * vw->scale, vw->ey - hemi * r * sinf(a) * vw->scale};
}

// ---- lines carried by the wind --------------------------------------------------------------------------------------------------------
static const int NL = 26, LN = 64;
struct Line {
  uint8_t state;  // 0 free, 1 in the wind, 2 joined to Earth's field
  uint8_t n;
  int8_t hemi;    // joined: +1 north, -1 south; the first node sits on the boundary
  bool south;
  float th, age, x[LN], y[LN];
};
inline Line *lines = nullptr;
static const float LINE_GAP = 74, LINE_FROM = -430;
inline float since_line = 0, join_glow = 0;
inline int jets_due = 0;
inline Line *free_line() {
  for (int i = 0; i < NL; i++)
    if (!lines[i].state) return &lines[i];
  return nullptr;
}
inline void spawn_line(float xc) {
  Line *l = free_line();
  if (!l) return;
  float bz = fabsf(cur.bz) < 0.15f ? (cur.bz < 0 ? -0.15f : 0.15f) : cur.bz;
  float k = clampf(cur.bx / bz, -1.7f, 1.7f);  // lean from the vertical, up to 60 degrees
  l->state = 1, l->south = cur.bz < -1, l->age = 0, l->n = 29;
  for (int i = 0; i < l->n; i++) {
    l->y[i] = -20 + i * 16.0f;
    l->x[i] = xc + (l->y[i] - vw->ey) * k;
  }
}
inline void start_lines() {
  for (int i = 0; i < NL; i++) lines[i].state = 0;
  float shock = vw->ex - sh.rs * vw->scale;
  for (float x = shock - 8; x > LINE_FROM; x -= LINE_GAP) spawn_line(x);
  since_line = 0;
}
inline void line_node_step(Line &l, int i, float d) {
  Flow f = flow_at(l.x[i], l.y[i]);
  l.x[i] += f.vx * d, l.y[i] += f.vy * d;
}
inline void step_lines(float d) {  // d: pixels the free wind moves this frame
  since_line += d;
  while (since_line >= LINE_GAP) since_line -= LINE_GAP, spawn_line(LINE_FROM + since_line);
  for (int q = 0; q < NL; q++) {
    Line &l = lines[q];
    if (!l.state) continue;
    if (l.state == 2) {  // the crossing point slides along the boundary with the sheath flow
      int i = std::min(NR, (int) (l.th * NR / PI_F));
      float vx, vz, r = ed->mp[i * 2] / 256.0f;
      sheath_flow(i, r, 0.06f, vx, vz);
      l.th += std::max(0.13f, sqrtf(vx * vx + vz * vz)) * d / vw->scale / r;
      Pt c = joined_line(l.th, 1, l.hemi);
      l.x[0] = c.x, l.y[0] = c.y;
      if (c.x > 520 || l.th > 2.9f) {
        l.state = 0;
        continue;
      }
    }
    int near = -1;
    float best = 0.11f;
    for (int i = l.state == 2 ? 1 : 0; i < l.n; i++) {
      line_node_step(l, i, d);
      if (l.state == 1 && l.x[i] > 0 && l.x[i] < 480 && l.y[i] > 0 && l.y[i] < SH) {
        const uint16_t *p = pol + (((int) l.y[i] >> 1) * HW + ((int) l.x[i] >> 1)) * 2;
        uint32_t a = p[1] & 0x8000 ? 65536 - p[1] : p[1];
        if (a < 7500) {  // within 40 degrees of the nose
          int k = a >> 6;
          float f = (float) (p[0] - ed->mp[k]) / (ed->bs[k] - ed->mp[k]);
          if (f < best) best = f, near = i;
        }
      }
    }
    for (int i = l.n - 2; i >= 0 && l.n < LN; i--) {  // keep the nodes close where the flow stretches the line
      float dx = l.x[i + 1] - l.x[i], dy = l.y[i + 1] - l.y[i];
      if (dx * dx + dy * dy < 22 * 22) continue;
      for (int k = l.n; k > i + 1; k--) l.x[k] = l.x[k - 1], l.y[k] = l.y[k - 1];
      l.x[i + 1] = (l.x[i] + l.x[i + 2]) / 2, l.y[i + 1] = (l.y[i] + l.y[i + 2]) / 2;
      l.n++;
      if (near > i) near++;
    }
    if (l.state == 1 && near >= 0) {
      if (l.age == 0) l.age = 0.001f;
      if (l.south && near > 1 && near < l.n - 2) {  // southward: it breaks here and each half joins a pole
        Line *o = free_line();
        float at = (vw->ey - l.y[near]) / vw->scale / sh.r0;
        join_glow = 1, jets_due += 26;
        if (o) {
          o->state = 2, o->hemi = -1, o->south = true, o->age = 0, o->th = std::max(0.03f, -at), o->n = l.n - near;
          for (int i = 0; i < o->n; i++) o->x[i] = l.x[near + i], o->y[i] = l.y[near + i];
        }
        int n = near + 1;
        for (int i = 0; i < n / 2; i++) std::swap(l.x[i], l.x[n - 1 - i]), std::swap(l.y[i], l.y[n - 1 - i]);
        l.state = 2, l.hemi = 1, l.age = 0, l.th = std::max(0.03f, at), l.n = n;
      }
    }
    if (l.state == 1 && l.age > 0) {
      l.age += d;
      if (l.age > 420) l.state = 0;  // northward: it slips round the sides and is let go
    }
  }
}
inline void draw_lines() {
  for (int q = 0; q < NL; q++) {
    const Line &l = lines[q];
    if (!l.state) continue;
    if (l.state == 1) {
      float b = l.south ? 12 : 10;
      if (l.age > 0) b *= 1 - l.age / 420;
      if (b < 1) continue;
      for (int i = 0; i + 1 < l.n; i++) draw_line(l.x[i], l.y[i], l.x[i + 1], l.y[i + 1], l.south ? C_OPEN : C_WIND, b);
    } else {
      float b = lerp(15, 7, smooth(0.5f, 2.6f, l.th));
      for (int i = 0; i + 1 < l.n; i++) draw_line(l.x[i], l.y[i], l.x[i + 1], l.y[i + 1], C_OPEN, b);
      Pt a = joined_line(l.th, 0, l.hemi);
      for (int i = 1; i <= 18; i++) {
        Pt p = joined_line(l.th, i / 18.0f, l.hemi);
        draw_line(a.x, a.y, p.x, p.y, C_OPEN, b);
        a = p;
      }
    }
  }
}

// Earth's own lines. Under southward field the closed ones drift: sunward on the day side to be opened at the nose,
// towards Earth on the night side as the tail closes them again.
static const int NDAY = 7, NNIGHT = 9, NLOBE = 5, CN = 17;
inline float drift = 0;
inline float breathe(int i, float s) { return 1 + 0.012f * tsin(clock_s * 0.13f + i * 0.21f + s * 0.4f); }
// Their shapes change slowly and cost far more to work out than to draw, so a third of them is renewed each step.
struct Curve {
  float b;
  uint8_t cls;
  int16_t x[2 * CN + 1], y[2 * CN + 1];  // 1/16 pixel
};
static const int NCURVE = NDAY + NNIGHT + 2 * NLOBE;
inline Curve *curves = nullptr;
inline void build_curve(int i) {
  Curve &v = curves[i];
  const float turn = drift - floorf(drift), end = (486 - vw->ex) / vw->scale;
  v.cls = C_CLOSED;
  auto fill = [&](auto at) {
    for (int k = 0; k <= 2 * CN; k++) {
      Pt p = at(k);
      v.x[k] = (int16_t) clampf(p.x * 16, -32000, 32000), v.y[k] = (int16_t) clampf(p.y * 16, -32000, 32000);
    }
  };
  if (i < NDAY) {
    float t = (i + turn) / NDAY, L = 3.2f + (std::max(5.0f, sh.r0 * 0.99f) - 3.2f) * t, lf = acosf(sqrtf(1 / L));
    v.b = 11 * smooth(0, 0.12f, t) * (sh.south > 0 ? 1 - smooth(0.93f, 1, t) * sh.south : 1);
    fill([&](int k) {
      float s = (k - CN) / (float) CN;
      return day_line(L * breathe(i, s), lf * s * (1.35f - 0.35f * fabsf(s)), lf);
    });
  } else if (i < NDAY + NNIGHT) {
    const int j = i - NDAY;
    float t = (j + 1 - turn) / NNIGHT, X = 3.2f + 27 * t * t;
    v.b = 11 * smooth(0, 0.12f, t) * (1 - smooth(0.9f, 1.0f, t) * (0.3f + 0.7f * sh.south));
    float Ld = X <= 6 ? X : 6 + (X - 6) * (0.40f - 0.10f * sh.south), lf = acosf(sqrtf(1 / Ld));
    fill([&](int k) {
      float s = (k - CN) / (float) CN;
      return night_line(X * breathe(j + 9, s), lf * s * (0.55f + 0.45f * fabsf(s)), sh.south);
    });
  } else {
    const int j = (i - NDAY - NNIGHT) / 2, hemi = i & 1 ? 1 : -1;
    float w = 0.36f + 0.145f * j + 0.008f * tsin(clock_s * 0.09f + j * 0.3f);
    v.b = 7 + 2 * sh.south;
    if (sh.south > 0.25f) v.cls = C_OPEN;
    fill([&](int k) { return lobe_line(w, k / (2.0f * CN), hemi, end); });
  }
}
inline void build_curves() {
  for (int i = 0; i < NCURVE; i++) build_curve(i);
}
inline void draw_closed() {
  static int part = 0;
  part = (part + 1) % 3;
  for (int i = part; i < NCURVE; i += 3) build_curve(i);
  for (int i = 0; i < NCURVE; i++) {
    const Curve &v = curves[i];
    if (v.b < 1) continue;
    for (int k = 0; k < 2 * CN; k++)
      draw_line(v.x[k] * 0.0625f, v.y[k] * 0.0625f, v.x[k + 1] * 0.0625f, v.y[k + 1] * 0.0625f, v.cls, v.b);
  }
}

// ---- particles inside --------------------------------------------------------------------------------------------------------------------
enum Kind : uint8_t { K_BELT, K_SHEET, K_CUSP, K_JET, K_LOBE };
struct Mote {
  uint8_t kind, seed, t;
  int16_t x, y;  // where a lobe or cusp one was last marked
  float a, b, c, v;
};
static const int NMOTE = 1180, NBELT = 480, NSHEET = 300, NCUSP = 110, NJET = 40;
inline Mote *motes = nullptr;
inline float belt_level = 0.6f;
inline void new_mote(Mote &m, bool first) {
  m.seed = rnd();
  if (m.kind == K_BELT) {  // bouncing along its line between two mirror points
    bool inner = m.seed % 5 == 0;
    m.a = inner ? 1.35f + 0.75f * frand() : 3.3f + 1.6f * (frand() + frand());
    m.b = frand(), m.c = 0.25f + 0.75f * frand(), m.v = 0.10f + 0.16f * frand();
  } else if (m.kind == K_SHEET) {
    m.a = 6 + ((486 - vw->ex) / vw->scale - 6) * frand();
    m.b = (frand() + frand() + frand()) * 1.34f - 2, m.v = 0.5f + frand();
    m.c = first ? 5 * frand() : 0;  // age: each glows up and out again within five seconds
  } else if (m.kind == K_LOBE) {  // sheath gas that came in over the poles, drifting down the tail lobes
    m.a = first ? frand() : 0, m.b = 0.30f + 0.68f * sqrtf(frand()), m.c = (m.seed & 1) ? 1 : -1, m.v = 0.6f + 0.8f * frand();
  } else if (m.kind == K_CUSP) {
    m.a = first ? frand() : 1, m.b = frange(-1, 1), m.c = (m.seed & 1) ? 1 : -1, m.v = 0.5f + frand();
  } else {
    m.a = 9;  // a jet mote waits until lines join at the nose
  }
}
inline void step_motes(float dt, float d) {
  const float re = d / vw->scale;  // Earth radii the free wind moves this frame
  static int odd = 0;  // the slow ones in the lobes and cusps are moved every other step, and only marked in between
  odd ^= 1;
  const float xline = lerp(30, 17, sh.south), lobe_end = (486 - vw->ex) / vw->scale;
  for (int i = 0; i < NMOTE; i++) {
    Mote &m = motes[i];
    Pt p;
    uint8_t t;
    if ((m.kind == K_LOBE || m.kind == K_CUSP) && (i & 1) == odd) {
      mark(m.x, m.y, m.t);
      continue;
    }
    if (m.kind == K_BELT) {
      if ((m.seed >> 3) / 32.0f > belt_level && m.a > 2.6f) continue;
      m.b += m.v * dt;
      if (m.b > 1) m.b -= 1;
      float lam = m.c * tsin(m.b), c = cosf(lam), r = m.a * c * c;
      if (m.a > sh.r0 * 0.93f) continue;
      p = place(r, m.seed & 1 ? lam : PI_F - lam);
      t = C_BELT << 4 | (6 + (m.seed >> 5));
    } else if (m.kind == K_SHEET) {
      // earthward inside the place where the tail's lines rejoin, away from Earth beyond it, faster under south field
      m.a += (m.a > xline ? 1 : -1) * (0.16f + 0.5f * sh.south) * m.v * re;
      m.c += dt;
      if (m.a < 6 || m.c > 5 || vw->ex + m.a * vw->scale > 486) {
        new_mote(m, false);
        continue;
      }
      float z = m.b * (1.5f - 0.5f * sh.south) * 0.5f * smooth(4, 9, m.a), a = lean_of(m.a);
      p = {vw->ex + m.a * cosf(a) * vw->scale, vw->ey + (m.a * sinf(a) - z) * vw->scale};
      float glow = smooth(0, 1, m.c) * (1 - smooth(4, 5, m.c)) * smooth(6, 10, m.a);
      t = (m.seed & 3 ? 10 : 9) << 4 | (int) ((5 + 3 * sh.south + (m.seed >> 5) * 0.7f) * glow);
    } else if (m.kind == K_LOBE) {
      m.a += m.v * m.b * m.b * (0.35f + 0.3f * sh.south) * 2 * re / lobe_end / (1.8f * powf(m.a + 0.02f, 0.8f));
      if (m.a > 1) {
        new_mote(m, false);
        continue;
      }
      p = lobe_line(m.b, m.a, m.c > 0 ? 1 : -1, lobe_end);
      t = (sh.south > 0.25f && (m.seed & 6) ? (int) C_OPEN : 3 + (m.seed >> 1 & 1)) << 4 | (4 + (m.seed >> 6) + (int) (3 * smooth(0, 0.2f, m.a)));
    } else if (m.kind == K_CUSP) {  // sheath gas let in where the field dips to the poles
      m.a -= 0.30f * 2 * re / sh.r0 * m.v * (1.6f - m.a) * 2;
      if (m.a < 0.02f) {
        new_mote(m, false);
        continue;
      }
      float a = PI_F * 0.5f - 0.16f - 0.12f * m.a + m.b * (0.03f + 0.16f * m.a * m.a);
      float r = 1 + (mp_turn((uint16_t) (int) ((m.c * a + lean_of(8)) * (32768 / PI_F))) * 0.99f - 1) * m.a;
      a = m.c * a + lean_of(r);
      p = {vw->ex - r * cosf(a) * vw->scale, vw->ey - r * sinf(a) * vw->scale};
      t = (m.seed & 4 ? 7 : 8) << 4 | (4 + (m.seed >> 6) + (int) (4 * sh.south));
    } else {
      if (m.a > 1.3f) {
        if (jets_due <= 0) continue;
        jets_due--;
        m.a = 0.01f + 0.05f * frand(), m.b = frange(0, 0.05f), m.c = rnd() & 1 ? 1 : -1, m.v = 0.5f + 0.6f * frand();
      }
      m.a += m.v * (0.25f + m.a) * re / sh.r0 * 1.4f;
      uint16_t ph = (uint16_t) (int) (m.c * m.a * (32768 / PI_F));
      float r = mp_turn(ph) * (1 - m.b);
      p = {vw->ex - r * cosf(m.a) * vw->scale, vw->ey - m.c * r * sinf(m.a) * vw->scale};
      t = (m.seed & 3 ? C_FLASH : C_OPEN) << 4 | (int) (15 - 7 * m.a);
    }
    m.x = (int16_t) clampf(p.x, -1, 480), m.y = (int16_t) clampf(p.y, -1, SH), m.t = t;
    mark(m.x, m.y, t);
  }
}

// ---- glow -------------------------------------------------------------------------------------------------------------------------------------
struct Glow {
  uint32_t space[HW], sun[HW];  // open space, and the Sun's light from the left, by column
  uint32_t sheath[64][33];      // by angle and by fraction across
  uint32_t shock[16][48];       // by strength and by distance, half pixels, 16 = on it
  uint32_t edge[40];            // just inside the magnetopause, half pixels
  uint32_t inner[65];           // by radius over the magnetopause's
  uint32_t belt[8][256];        // by latitude and L (1/32)
  uint32_t sheet[64];           // by height off the tail's middle, 1/16 radius
  uint32_t cusp[64];            // by angle off the cusp
  uint8_t icos[256], lat[256];  // 64 / cos^2 and latitude step, by angle in the dipole's frame
};
inline Glow *gl = nullptr;
inline void build_glow() {
  const float dens = clampf(0.62f + 0.16f * log2f(std::max(0.3f, cur.n) / 3), 0.35f, 1.15f), S = sh.south;
  const float uh = heat_of(cur.t);
  for (int x = 0; x < HW; x++) {
    float sun = expf(-x / 26.0f);
    gl->space[x] = add_sat(ramp_mix(uh, 0.06f * dens + 0.02f), pk(4, 8, 26));
    gl->sun[x] = pk(230 * sun, 120 * sun * sun + 20 * sun, 40 * sun * sun);
  }
  for (int a = 0; a < 64; a++) {
    int i = std::min(NR, a * 4 + 2);
    for (int k = 0; k <= 32; k++) {
      float f = k / 32.0f, vx, vz, r = lerp(ed->mp[i * 2], ed->bs[i * 2], f) / 256.0f;
      float n = sheath_flow(i, r, std::max(f, 0.03f), vx, vz);
      float h = heat_of(cur.t + flow_warm * cur.v * cur.v * std::max(0.0f, 1 - vx * vx - vz * vz));
      gl->sheath[a][k] = add_sat(ramp_mix(h, 0.066f * dens * n * (0.7f + 0.6f * f * f)), pk(8, 6, 16));
    }
  }
  for (int k = 0; k < 16; k++)
    for (int x = 0; x < 48; x++) {
      float d = (x - 16) * 0.5f, g = d > 0 ? expf(-d / 3.2f) : expf(d / 2.2f), s = (0.18f + 0.95f * k / 15.0f) * g * (0.35f + 0.65f * dens);
      gl->shock[k][x] = pk(440 * s, 330 * s + 20 * s, 230 * s);
    }
  for (int x = 0; x < 40; x++) {
    float d = x * 0.5f, g = expf(-d / 1.6f) + 0.35f * expf(-d / 7);
    gl->edge[x] = pk((60 + 300 * S) * g, (150 - 50 * S) * g, (270 - 30 * S) * g);
  }
  for (int k = 0; k <= 64; k++) {
    float u = k / 64.0f, e = u * u * u * u;
    gl->inner[k] = pk(20 + 10 * u + (24 + 70 * S) * e, 24 + 14 * u + 34 * e, 58 + 34 * u + (80 + 10 * S) * e);
  }
  const float out = electrons > 0 ? clampf(0.25f + 0.22f * log10f(electrons + 1), 0.25f, 1.2f) : 0.6f;
  for (int a = 0; a < 8; a++)
    for (int k = 0; k < 256; k++) {
      float L = k / 32.0f, lat = a / 7.0f, cut = 1 - smooth(0.55f, 1, lat);
      float o = out * expf(-powf((L - 4.7f) / 1.05f, 2)) * (1 - smooth(0.25f, 0.95f, lat));
      float in = 0.9f * expf(-powf((L - 1.75f) / 0.38f, 2)) * cut, psp = 0.20f * (1 - smooth(3.6f, 5.2f, L));
      if (L < 1.02f) o = in = psp = 0;
      gl->belt[a][k] = pk(215 * o + 420 * in, 90 * o + 130 * in + 120 * psp, 400 * o + 190 * in + 210 * psp);
    }
  for (int k = 0; k < 64; k++) {
    float z = k / 16.0f, h = 0.95f - 0.35f * S, g = expf(-(z / h) * (z / h));
    gl->sheet[k] = pk((120 + 130 * S) * g, (34 + 20 * S) * g, (78 + 20 * S) * g);
    float c = k / 20.0f;
    g = expf(-c * c);
    gl->cusp[k] = pk((200 + 190 * S) * g, (128 - 10 * S) * g, (70 + 80 * S) * g);
  }
  for (int k = 0; k < 256; k++) {
    float c = cosf((k + 0.5f) * 2 * PI_F / 256), l = fabsf(asinf(clampf(fabsf(sinf((k + 0.5f) * 2 * PI_F / 256)), 0, 1)));
    gl->icos[k] = (uint8_t) std::min(255.0f, 16 / std::max(0.05f, c * c));
    gl->lat[k] = (uint8_t) std::min(7.0f, l / (PI_F / 2) * 9);
  }
}
inline uint32_t scale_pk(uint32_t w, int k) {  // k of 16
  return (((w >> 4) & 0x01F07C1Fu) * k) & 0x1FF7FDFFu;
}
inline int nose_shine = 0;  // light at the nose while lines join, 0-16
SW_HOT void glow_row(int j, uint32_t *out) {
  const uint16_t *p = pol + j * HW * 2;
  const int sc = (int) (vw->scale * 2);  // half pixels per radius
  const Edges &E = *ed;
  const Glow &G = *gl;
  const float sy = (j * 2 - vw->ey) / 115.0f;
  const int sun_k = (int) (16 / (1 + sy * sy * (1 + sy * sy)));
  const int cusp_at = 13900;  // where the cusps lie in the dipole's frame, in turns
  for (int x = 0; x < HW; x++, p += 2) {
    const int r = p[0];
    const uint32_t ph = p[1], a = ph & 0x8000 ? 65536 - ph : ph;
    const int i = a >> 6, fr = a & 63;
    const int bs = E.bs[i] + (((int) E.bs[i + 1] - E.bs[i]) * fr >> 6);
    const int grain = ((x * 5 + j * 3) & 7);  // spreads the steps of the coarse tables
    uint32_t w;
    if (r >= bs) {
      w = add_sat(G.space[x], scale_pk(G.sun[x], sun_k));
      const int d = ((r - bs) * sc >> 8) + 16;
      if (d < 48) w = add_sat(w, G.shock[15 - std::min(15, (int) ((a + grain * 128) >> 10))][d]);
      out[x] = w;
      continue;
    }
    const int mp = E.mp[i] + (((int) E.mp[i + 1] - E.mp[i]) * fr >> 6);
    if (r >= mp) {
      const int f = ((uint32_t) (r - mp) * E.inv[i] >> 19) + (grain > 3);
      w = G.sheath[std::min(63, (int) ((a + grain * 64) >> 9))][f > 32 ? 32 : f];
      const int d = 16 - ((bs - r) * sc >> 8);
      if (d >= 0) w = add_sat(w, G.shock[15 - std::min(15, (int) ((a + grain * 128) >> 10))][d]);
      const int e = ((r - mp) * sc >> 8) * 3;
      if (e < 40) w = add_sat(w, G.edge[e]);
      out[x] = w;
      continue;
    }
    w = G.inner[std::min(64, (int) ((uint32_t) r * E.imp[i] >> 18))];
    const int e = (mp - r) * sc >> 8;
    if (e < 40) w = add_sat(w, G.edge[e]);
    const uint32_t dp = (ph - E.lean[std::min(255, r >> 6)]) & 0xFFFF;  // angle in the dipole's frame
    if (r < 9 * 256) {
      const int k = ((dp + grain * 32) >> 8) & 255, L = r * G.icos[k] >> 7;
      if (L < 256) w = add_sat(w, G.belt[G.lat[k]][L]);
    }
    const uint32_t da = dp & 0x8000 ? 65536 - dp : dp;
    if (da > 24576 && r > 5 * 256) {  // near the middle of the tail
      const int z = ((uint32_t) (32768 - da) * (uint32_t) (r >> 2)) >> 16;  // turn x radius: pi/32768 x r x 16
      const int k = z * 201 >> 8 >> 1;
      if (k < 64) {
        uint32_t s = G.sheet[k];
        if (r < 9 * 256) s = scale_pk(s, (r - 5 * 256) >> 6);
        w = add_sat(w, s);
      }
    }
    if (r > 320) {  // the cusps: funnels narrowing towards the poles
      int q = (int) da - cusp_at - (mp - r) / 8;
      if (q < 0) q = -q;
      const int k = q * 24 / (700 + (r >> 1));
      if (k < 64) w = add_sat(w, scale_pk(G.cusp[k], std::min(14, r >> 7) - 8 * r / mp));
    }
    if (nose_shine && a < 4096) {
      const int k = e + (int) (a >> 6);
      if (k < 40) w = add_sat(w, scale_pk(G.edge[k], nose_shine));
    }
    out[x] = w;
  }
}

// Earth, lit from the left, turned as it is at the moment shown.
static const int ER = 20;  // half width of its picture
inline uint16_t *earth = nullptr;
inline uint8_t *earth_a = nullptr;
inline void build_earth(double when) {
  double d = when / 86400.0 - 10957.5;
  float g = (float) fmod(357.529 + 0.98560028 * d, 360.0) * PI_F / 180;
  float l = ((float) fmod(280.459 + 0.98564736 * d, 360.0) + 1.915f * sinf(g)) * PI_F / 180, ob = 0.40905f;
  float dec = asinf(sinf(ob) * sinf(l)), ra = atan2f(cosf(ob) * sinf(l), cosf(l));
  float lon = ra - (float) fmod(280.46062 + 360.98564737 * d, 360.0) * PI_F / 180;
  const float sx[3] = {cosf(dec) * cosf(lon), cosf(dec) * sinf(lon), sinf(dec)};
  static const float PLAT = 80.9f * PI_F / 180, PLON = -72.8f * PI_F / 180;
  const float m[3] = {cosf(PLAT) * cosf(PLON), cosf(PLAT) * sinf(PLON), sinf(PLAT)};
  float y[3] = {m[1] * sx[2] - m[2] * sx[1], m[2] * sx[0] - m[0] * sx[2], m[0] * sx[1] - m[1] * sx[0]};
  float yl = sqrtf(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
  for (float &c : y) c /= yl;
  const float z[3] = {sx[1] * y[2] - sx[2] * y[1], sx[2] * y[0] - sx[0] * y[2], sx[0] * y[1] - sx[1] * y[0]};
  const float R = vw->scale * 1.03f;
  for (int j = 0; j < ER * 2; j++)
    for (int i = 0; i < ER * 2; i++) {
      float X = -(i - ER + 0.5f) / R, Z = -(j - ER + 0.5f) / R, q = X * X + Z * Z, rr = sqrtf(q);
      float cover = clampf((1 - rr) * R + 0.5f, 0, 1);
      earth_a[j * ER * 2 + i] = (uint8_t) (cover * 16);
      if (cover <= 0) continue;
      float Y = sqrtf(std::max(0.0f, 1 - q)), e[3];
      for (int k = 0; k < 3; k++) e[k] = X * sx[k] + Y * y[k] + Z * z[k];
      float la = asinf(clampf(e[2], -1, 1)), lo = atan2f(e[1], e[0]);
      int cx = ((int) ((lo + PI_F) / (2 * PI_F) * 128)) & 127, cy = std::min(63, std::max(0, (int) ((PI_F / 2 - la) / PI_F * 64)));
      bool land = LAND[cy][cx >> 3] >> (7 - (cx & 7)) & 1;
      float ice = smooth(1.13f, 1.22f, fabsf(la)) * (land ? 1 : 0.6f);
      float cr = land ? 92 : 20, cg = land ? 128 : 84, cb = land ? 62 : 190;
      cr = lerp(cr, 235, ice), cg = lerp(cg, 242, ice), cb = lerp(cb, 250, ice);
      float day = 0.10f + 1.05f * smooth(-0.08f, 0.55f, X), rim = rr * rr * rr * rr * (X > -0.1f ? 0.5f : 0.16f);
      earth[j * ER * 2 + i] = rgb((uint8_t) std::min(255.0f, cr * day + 60 * rim), (uint8_t) std::min(255.0f, cg * day + 130 * rim),
                                  (uint8_t) std::min(255.0f, cb * day + 255 * rim));
    }
}

inline uint16_t *bg = nullptr;
inline uint32_t *row_a = nullptr;
SW_HOT void glow_out(const uint32_t *a, int y, uint16_t *out) {
  // One row at the panel's full width from a half-size one, with a 4 x 4 dither from 9 bits down to the panel's 5 or 6.
  static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  const uint32_t LOW = ~(1u | 1u << 10 | 1u << 20);
  uint32_t th[4];
  for (int k = 0; k < 4; k++) {
    uint32_t t = BAYER[y & 3][k];
    th[k] = t << 20 | (t >> 1) << 10 | t;
  }
#define SW_AVG(p, q) (((p) & (q)) + ((((p) ^ (q)) & LOW) >> 1))
#define SW_565(w) (uint16_t) (((w) >> 13 & 0xF800) | ((w) >> 8 & 0x07E0) | ((w) >> 4 & 0x1F))
  uint32_t p = a[0];
  for (int x = 0; x < HW; x++) {
    uint32_t q = x < HW - 1 ? a[x + 1] : p;
    uint32_t m = SW_AVG(p, q), u = add_sat(p, th[(x * 2) & 3]), v = add_sat(m, th[(x * 2 + 1) & 3]);
    *out++ = SW_565(u), *out++ = SW_565(v);
    p = q;
  }
#undef SW_AVG
#undef SW_565
}
inline uint16_t star_xy[2][90];
// The top rows are darker, behind the numbers: evenly down to FULL_VEIL, where it is done in the glow and by lut_dim, then less
// and less to VEIL, where each finished row is dimmed as it is drawn.
static const int VEIL = 84, FULL_VEIL = 50;
inline uint8_t star_first[SH], star_next[90], star_seen[90];
inline void find_stars() {  // the few far from everything bright; they only show inside the magnetosphere
  for (int k = 0; k < 90; k++) {
    const uint16_t *p = pol + ((star_xy[1][k] >> 1) * HW + (star_xy[0][k] >> 1)) * 2;
    star_seen[k] = star_xy[1][k] >= FULL_VEIL && p[0] > 7 * 256 && p[0] < ed->mp[(p[1] & 0x8000 ? 65536 - p[1] : p[1]) >> 6] * 9 / 10;
  }
}
inline bool has_details(int y) { return star_first[y] != 255 || abs(y - (int) vw->ey) <= ER; }
inline void add_details(int y, uint16_t *o) {  // Earth and the stars, on a full row of the glow
  for (int k = star_first[y]; k != 255; k = star_next[k])
    if (star_seen[k]) o[star_xy[0][k]] = hex(k % 4 ? 0x46506E : 0x98A4C4);
  int ej = y - ((int) vw->ey - ER);
  if (ej < 0 || ej >= ER * 2) return;
  for (int i = 0; i < ER * 2; i++) {
    int a = earth_a[ej * ER * 2 + i], x = (int) vw->ex - ER + i;
    if (a) o[x] = a >= 16 ? earth[ej * ER * 2 + i] : mix(o[x], earth[ej * ER * 2 + i], a / 16.0f);
  }
}
inline int glow_y = 0;  // next half-size row to redraw
inline uint8_t veil[VEIL];  // brightness, of 32
SW_HOT void dim_row(uint16_t *o, uint32_t k, bool swapped) {
  for (int x = 0; x < 480; x++) {
    uint32_t c = swapped ? (uint16_t) (o[x] >> 8 | o[x] << 8) : o[x];
    c = ((((c | c << 16) & 0x07E0F81Fu) * k) >> 5) & 0x07E0F81Fu;
    c = (c | c >> 16) & 0xFFFF;
    o[x] = swapped ? (uint16_t) (c >> 8 | c << 8) : (uint16_t) c;
  }
}
inline void glow_some(int rows) {
  while (rows-- > 0) {
    uint16_t *o = bg + glow_y * 480;
    glow_row(glow_y, row_a);
    glow_out(row_a, glow_y, o);
    if (glow_y * 2 < FULL_VEIL) dim_row(o, veil[glow_y * 2], false);
    if (++glow_y >= HH) {
      glow_y = 0;
      return;
    }
  }
}

// ---- simulation ------------------------------------------------------------------------------------------------------------------------------------
static const float WARP = 125;  // how much faster than life the wind is shown
inline volatile bool view_dirty = true, paused = false;
inline volatile double shown_time = 0;
inline uint32_t sim_us = 0, total_sims = 0;
inline int grid_y = 0;
inline float eddy_t = 0;
// Everything that hangs on the conditions is rebuilt in turn, a piece a frame: edges, then the flow a few rows at a
// time, while the glow's tables follow when its own sweep comes round to the top.
inline void rebuild_all() {
  sh = shape_of(cur, shown_time);
  build_edges();
  build_radial();
  for (int y = 0; y < GH; y++) build_grid_row(y);
  build_glow();
  find_stars();
  build_earth(shown_time);
  grid_y = glow_y = 0;
}
inline void sim_step(float dt) {
  if (view_dirty) {
    vw = &VIEWS[cfg.view];
    build_polar();
    rebuild_all();
    memset(trail, 0, 480 * SH);
    scatter();
    start_lines();
    build_curves();
    for (int i = 0; i < NMOTE; i++) new_mote(motes[i], true);
    glow_some(HH);
    view_dirty = false;
  }
  dt = clampf(dt, 0.005f, 0.09f);
  clock_s += dt;
  const float d = cur.v / 6371.2f * vw->scale * WARP * dt;  // pixels the free wind moves
  if (grid_y == 0) {
    sh = shape_of(cur, shown_time);
    build_edges();
    build_radial();
  }
  const int rows = mode == LIVE ? 6 : 9;  // the live wind changes slowly
  for (int k = 0; k < rows && grid_y < GH; k++) build_grid_row(grid_y++);
  if (grid_y >= GH) grid_y = 0;
  match_density();
  static int turn = 0;
  if (++turn % 40 == 0) sort_wind();
  belt_level = electrons > 0 ? clampf(0.2f + 0.22f * log10f(electrons + 1), 0.15f, 1) : 0.6f;
  eddy_t += d * 0.5f;
  step_wind(active, (int) (d * 64 * 10.24f), (int) eddy_t, (int) (clock_s * 9));
  drift += dt * 0.10f * sh.south;
  step_lines(d);
  if (cfg.lines) {
    draw_closed();
    draw_lines();
  }
  step_motes(dt, d);
  join_glow = std::max(0.0f, join_glow - dt * 0.8f);
  nose_shine = (int) (16 * join_glow);
  if (glow_y == 0) {
    static uint32_t n = 0;
    build_glow();
    find_stars();
    if (n++ % 20 == 0) build_earth(shown_time);
  }
}

// ---- drawing ------------------------------------------------------------------------------------------------------------------------------------------
static const int STRIP = 8;
inline uint16_t *strip = nullptr;
inline uint8_t *hud = nullptr;       // text over the picture: 0 none, 1 dimmed ground, 2 and up a colour
inline uint8_t hud_on[SH];
inline uint16_t hud_col[12];
inline uint8_t fade_due = 0;
SW_HOT void compose(const uint16_t *b, uint8_t *tr, uint16_t *out, const uint32_t *L, int fade) {
  const uint32_t LO = 0x0F0F0F0Fu, ONE = 0x01010101u;
  const uint32_t *B = (const uint32_t *) b;
  uint32_t *T = (uint32_t *) tr, *O = (uint32_t *) out;
  for (int x = 0; x < 120; x++, B += 2, O += 2) {
    uint32_t t = T[x], p = B[0], q = B[1];
    if (t & LO) {
#define SW_ADD(c, v)                                             \
  {                                                              \
    uint32_t s = ((((c) | (c) << 16) & 0x07E0F81Fu) + L[v]), m = s & 0x08010020u; \
    s = (s | (m - (m >> 5))) & 0x07E0F81Fu;                      \
    c = (s | s >> 16) & 0xFFFF;                                  \
  }
      uint32_t c0 = p & 0xFFFF, c1 = p >> 16, c2 = q & 0xFFFF, c3 = q >> 16;
      if (t & 0x0F) SW_ADD(c0, t & 255)
      if (t & 0x0F00) SW_ADD(c1, t >> 8 & 255)
      if (t & 0x0F0000) SW_ADD(c2, t >> 16 & 255)
      if (t & 0x0F000000) SW_ADD(c3, t >> 24)
      p = c0 | c1 << 16, q = c2 | c3 << 16;
      for (int k = 0; k < fade; k++) t -= (((t & LO) + LO) >> 4) & ONE;
      T[x] = t;
    }
    O[0] = (p & 0x00FF00FFu) << 8 | (p >> 8 & 0x00FF00FFu);  // the panel wants the high byte first
    O[1] = (q & 0x00FF00FFu) << 8 | (q >> 8 & 0x00FF00FFu);
  }
}
inline uint16_t swap16(uint16_t c) { return (uint16_t) (c >> 8 | c << 8); }
inline void flush(int y, int rows, const uint16_t *src) {
#ifdef ESP_PLATFORM
  panel->draw_pixels_at(0, y, 480, rows, (const uint8_t *) src, esphome::display::COLOR_BITNESS_565, true);
#else
  for (int i = 0; i < 480 * rows; i++) buf[y * 480 + i] = swap16(src[i]);
#endif
}
inline void overlay(int y, uint16_t *o) {
  const uint32_t *h = (const uint32_t *) (hud + y * 480);
  for (int x = 0; x < 480; x += 4, h++) {
    if (!*h) continue;
    for (int k = x; k < x + 4; k++) {
      uint8_t v = ((const uint8_t *) h)[k - x];
      if (v == 1) {
        uint16_t c = swap16(o[k]);
        o[k] = swap16(quarter(c) + quarter(half(c)));
      } else if (v) {
        o[k] = hud_col[v];
      }
    }
  }
}
inline uint16_t *ground[3];  // rows of the glow in internal RAM: two stored ones and the one made from them
SW_HOT void mix_rows(const uint16_t *a, const uint16_t *b, uint16_t *o) {
  const uint32_t *A = (const uint32_t *) a, *B = (const uint32_t *) b;
  uint32_t *O = (uint32_t *) o;
  for (int x = 0; x < 240; x++) O[x] = (A[x] & B[x]) + (((A[x] ^ B[x]) & 0xF7DEF7DEu) >> 1);
}
inline void draw_picture(int fade) {
  uint16_t *here = ground[0], *next = ground[1], *made = ground[2];
  memcpy(next, bg, 960);
  for (int y = 0; y < SH; y += STRIP) {
    for (int j = y; j < y + STRIP; j++) {
      // the glow is stored at half the height: the rows between are the average of their neighbours
      const uint16_t *g = here;
      if (!(j & 1)) {
        std::swap(here, next);
        g = here;
        if (j + 2 < SH) memcpy(next, bg + (j / 2 + 1) * 480, 960);
      } else if (j != FULL_VEIL - 1 && j + 1 < SH) {
        mix_rows(here, next, made);
        g = made;
      }
      if (has_details(j)) {
        if (g != made) memcpy(made, g, 960);
        add_details(j, made);
        g = made;
      }
      uint16_t *o = strip + (j - y) * 480;
      compose(g, trail + j * 480, o, j < FULL_VEIL ? lut_dim : lut, fade);
      if (j >= FULL_VEIL && j < VEIL) dim_row(o, veil[j], true);
      if (hud_on[j]) overlay(j, o);
    }
    flush(y, STRIP, strip);
  }
}
inline void send_rows(int y0, int y1) {  // rows of px::buf as they are
#ifdef ESP_PLATFORM
  for (int y = y0; y < y1; y++) {
    for (int i = 0; i < 480; i++) strip[i] = swap16(buf[y * 480 + i]);
    flush(y, 1, strip);
  }
#endif
}

// ---- text over the picture -----------------------------------------------------------------------------------------------------------------------------------
enum Ink : uint8_t { I_DIM = 1, I_WHITE, I_GREY, I_PINK, I_BLUE, I_AMBER, I_RED, I_BLACK };
inline void hud_box(int x, int y, int w, int h) {
  for (int j = std::max(0, y); j < std::min(SH, y + h); j++) {
    for (int i = std::max(0, x); i < std::min(480, x + w); i++) hud[j * 480 + i] = I_DIM;
    hud_on[j] = 1;
  }
}
inline void hud_text(int x, int y, const char *s, uint8_t c, int scale) {
  for (int i = 0; s[i]; i++) {
    const uint8_t *g = glyph(s[i]);
    for (int r = 0; r < 7 * scale; r++)
      for (int k = 0; k < 5 * scale; k++)
        if (g[r / scale] & (16 >> (k / scale))) {
          int X = x + i * 6 * scale + k, Y = y + r;
          if (X >= 0 && X < 480 && Y >= 0 && Y < SH) hud[Y * 480 + X] = c, hud_on[Y] = 1;
        }
  }
}
inline void hud_shadowed(int x, int y, const char *s, uint8_t c, int scale) {
  hud_text(x + 2, y + 2, s, I_BLACK, scale);
  hud_text(x, y, s, c, scale);
}
inline void commas(char *o, size_t n, uint32_t v) {
  if (v >= 1000000) snprintf(o, n, "%u,%03u,%03u", (unsigned) (v / 1000000), (unsigned) (v / 1000 % 1000), (unsigned) (v % 1000));
  else if (v >= 1000) snprintf(o, n, "%u,%03u", (unsigned) (v / 1000), (unsigned) (v % 1000));
  else snprintf(o, n, "%u", (unsigned) v);
}
inline void speed_text(char *o, size_t n, float v) {
  if (cfg.miles) snprintf(o, n, "%.2f MILLION MPH", v * 2236.94f / 1e6f);
  else snprintf(o, n, "%.0f KM/S", v);
}
inline void far_text(char *o, size_t n, float re) {  // Earth radii to miles or km, to the nearest hundred
  char c[16];
  commas(c, sizeof c, (uint32_t) (re * (cfg.miles ? 39.589f : 63.712f) + 0.5f) * 100);
  snprintf(o, n, "%s %s", c, cfg.miles ? "MI" : "KM");
}
inline void time_text(char *o, size_t n, uint32_t t, bool day) {
  static const char *D[] = {"THU", "FRI", "SAT", "SUN", "MON", "TUE", "WED"};
  uint32_t l = t + utc_off, m = l / 60 % 1440, h = m / 60;
  snprintf(o, n, "%s%s%u:%02u %s", day ? D[l / 86400 % 7] : "", day ? " " : "", (unsigned) ((h + 11) % 12 + 1), (unsigned) (m % 60),
           h < 12 ? "AM" : "PM");
}
struct Level {
  const char *name;
  uint8_t ink;
};
inline Level level_of(int kp10) {  // NOAA's G scale starts at Kp 5
  int k = (kp10 + 5) / 10;  // 4.67 counts as 5
  if (kp10 < 0) return {"", I_GREY};
  if (k >= 9) return {"G5 STORM", I_RED};
  if (k == 8) return {"G4 STORM", I_RED};
  if (k == 7) return {"G3 STORM", I_RED};
  if (k == 6) return {"G2 STORM", I_AMBER};
  if (k == 5) return {"G1 STORM", I_AMBER};
  if (k == 4) return {"ACTIVE", I_WHITE};
  return {k == 3 ? "UNSETTLED" : "QUIET", I_GREY};
}

// ---- time shown ----------------------------------------------------------------------------------------------------------------------------------------------------
inline double play_at = 0;  // the arrival time shown while not live
inline uint32_t let_go_ms = 0, replay_ms = 0, cut_ms = 0, labels_ms = 0, saved_ms = 0;
inline bool labels = false, hud_dirty = true, chart_dirty = true;
inline uint32_t span_s() { return cfg.week ? 7 * 86400 : 86400; }
static const int CH_X = 10, CH_W = 460, CH_Y = 434, CH_H = 34;
static const uint32_t AHEAD = 3600;  // the strip runs an hour past now: wind already measured but still on its way
inline uint32_t chart_from() { return unix_now() - span_s() + (cfg.week ? 6 : 1) * AHEAD; }
inline uint32_t chart_len() { return span_s(); }
inline uint32_t last_arrival() { return (newest + 1) * SLOT; }

inline void draw_hud(double when) {
  for (int y = 0; y < SH; y++)
    if (hud_on[y]) memset(hud + y * 480, 0, 480), hud_on[y] = 0;
  char a[40];
  const bool known = have_data || cfg.at;
  if (known) {
    speed_text(a, sizeof a, cur.v);
    hud_shadowed(10, 7, a, I_WHITE, 3);
    char t[16];
    commas(t, sizeof t, (uint32_t) (cur.t / 1000 + 0.5f) * 1000);
    snprintf(a, sizeof a, "%.1f/CC  %s K", cur.n, t);
    hud_shadowed(10, 35, a, I_GREY, 2);
    bool s = cur.bz < 0;
    snprintf(a, sizeof a, "FIELD %.1f NT %s", fabsf(cur.bz), s ? "SOUTH" : "NORTH");
    hud_shadowed(10, 55, a, cur.bz < -1 ? I_PINK : I_BLUE, 2);
  }
  int kp = mode == LIVE && kp100 >= 0 ? kp100 / 10 : target.kp10;
  if (have_data && kp >= 0) {
    Level l = level_of(kp);
    snprintf(a, sizeof a, "KP %d", (kp + 5) / 10);
    int w = text_width(a, 3), w2 = text_width(l.name, 2);
    hud_shadowed(470 - w, 7, a, l.ink == I_GREY ? (uint8_t) I_WHITE : l.ink, 3);
    hud_shadowed(470 - w2, 35, l.name, l.ink, 2);
  }
  if (labels) {
    const float ang = vw == &VIEWS[1] ? 0.62f : 0.95f;
    auto tag = [&](float x, float y, const char *s, const char *s2, uint8_t ink, bool right) {
      int w = std::max(text_width(s, 2), s2 ? text_width(s2, 2) : 0), h = s2 ? 36 : 18;
      int bx = right ? (int) x + 10 : (int) x - w - 14, by = (int) y - h / 2;
      bx = std::max(4, std::min(472 - w, bx)), by = std::max(78, std::min(SH - h - 4, by));
      hud_box(bx - 4, by - 3, w + 8, h + 2);
      hud_text(bx, by, s, ink, 2);
      if (s2) hud_text(bx, by + 18, s2, I_GREY, 2);
      for (int k = -2; k <= 2; k++)
        for (int q = -2; q <= 2; q++) {
          int X = (int) x + k, Y = (int) y + q;
          if (X >= 0 && X < 480 && Y >= 0 && Y < SH) hud[Y * 480 + X] = ink, hud_on[Y] = 1;
        }
    };
    auto at = [&](float r, float th) { return Pt{vw->ex - r * cosf(th) * vw->scale, vw->ey + r * sinf(th) * vw->scale}; };
    char m[24], b[24];
    far_text(b, sizeof b, sh.rs), far_text(m, sizeof m, sh.r0);
    Pt p = at(sh.rs * 1.81f / (1 + 0.81f * cosf(ang)), ang);
    tag(p.x, p.y, "BOW SHOCK", b, I_AMBER, false);
    p = at(mp_at(ang + 0.35f), ang + 0.35f);
    tag(p.x, p.y, "MAGNETOPAUSE", m, I_BLUE, true);
    if (vw != &VIEWS[2]) tag(vw->ex + 4.7f * vw->scale, vw->ey - 2.0f * vw->scale, "BELTS", nullptr, I_WHITE, true);
    if (vw != &VIEWS[1]) {
      float back = vw == &VIEWS[2] ? 32 : 19;
      tag(vw->ex + back * vw->scale, vw->ey + back * sinf(lean_of(back)) * vw->scale, "PLASMA SHEET", nullptr, I_PINK, true);
    }
  }
}

inline void draw_chart(double when) {
  const uint16_t ground = hex(0x080B14), white = hex(0xF2F5FA), grey = hex(0x98A6BC), faint = hex(0x2A3448);
  const uint16_t pink = hex(0xFF4FA8), blue = hex(0x3C7CC8), amber = hex(0xFFB83C), red = hex(0xFF6B5E);
  rect(0, SH, 480, 480 - SH, ground);
  hline(0, SH, 480, faint);
  char a[40], t[24];
  const uint32_t now = unix_now();
  uint16_t c = white;
  if (!have_data) {
    snprintf(a, sizeof a, "%s", cfg.at ? "LAST DATA" : "NO DATA YET"), c = amber;
  } else if (mode != LIVE) {
    if (when > now + 90) snprintf(a, sizeof a, "DUE IN %d MIN", (int) ((when - now) / 60 + 0.5));
    else time_text(t, sizeof t, (uint32_t) when, true), snprintf(a, sizeof a, "%s%s", mode == REPLAY ? "REPLAY " : "", t);
    c = amber;
  } else if (now > last_arrival() + 900) {
    uint32_t m = (now - last_arrival()) / 60;
    if (m < 120) snprintf(a, sizeof a, "DATA %u MIN OLD", (unsigned) m);
    else snprintf(a, sizeof a, "DATA %u H OLD", (unsigned) (m / 60));
    c = red;
  } else {
    snprintf(a, sizeof a, "AT EARTH NOW");
  }
  text(CH_X, SH + 7, a, c, 2);
  if (status[0] || !rx_ms) snprintf(a, sizeof a, "%s", rx_ms ? status : "WAITING FOR PC"), c = red;
  else snprintf(a, sizeof a, "%s", cfg.week ? "7 DAYS" : "24 HOURS"), c = grey;
  text(470 - text_width(a, 2), SH + 7, a, c, 2);
  const int mid = CH_Y + CH_H / 2;
  if (!have_data || !now) return;
  const uint32_t from = chart_from(), len = chart_len();
  // field: bars up in blue for north, down in pink for south; speed: a line over them
  float vmin = 1e9, vmax = 0, bmax = 8;
  static float col_v[CH_W], col_b[CH_W];
  for (int x = 0; x < CH_W; x++) {
    uint32_t s0 = (from + (uint32_t) ((uint64_t) len * x / CH_W)) / SLOT, s1 = (from + (uint32_t) ((uint64_t) len * (x + 1) / CH_W)) / SLOT;
    float v = 0, b = 0;
    int n = 0;
    for (uint32_t s = s0; s < std::max(s1, s0 + 1); s++)
      if (const Slot *q = slot_at(s)) v += q->v, b += q->bz * 0.1f, n++;
    col_v[x] = n ? v / n : 0, col_b[x] = n ? b / n : 0;
    if (n) vmin = std::min(vmin, col_v[x]), vmax = std::max(vmax, col_v[x]), bmax = std::max(bmax, fabsf(col_b[x]));
  }
  hline(CH_X, mid, CH_W, faint);
  const int nx = CH_X + (int) ((uint64_t) (now - from) * CH_W / len);
  for (int x = 0; x < CH_W; x++) {
    int h = (int) lroundf(col_b[x] / bmax * (CH_H / 2));
    uint16_t k = h > 0 ? blue : pink;
    if (CH_X + x > nx) k = half(k);
    if (h > 0) vline(CH_X + x, mid - h, h, k);
    else if (h < 0) vline(CH_X + x, mid + 1, -h, k);
  }
  vmin = std::min(vmin, 350.0f), vmax = std::max(vmax, vmin + 250);
  int py = -1;
  for (int x = 0; x < CH_W; x++) {
    if (!col_v[x]) {
      py = -1;
      continue;
    }
    int y = CH_Y + CH_H - 1 - (int) ((col_v[x] - vmin) / (vmax - vmin) * (CH_H - 2));
    int y0 = py < 0 ? y : std::min(py, y), y1 = py < 0 ? y : std::max(py, y);
    vline(CH_X + x, y0, y1 - y0 + 1, CH_X + x > nx ? grey : white);
    py = y;
  }
  const uint32_t every = cfg.week ? 86400 : 6 * 3600;  // midnights, or every six hours
  for (uint32_t k = ((from + utc_off) / every + 1) * every - utc_off; k < from + len; k += every) {
    int x = CH_X + (int) ((uint64_t) (k - from) * CH_W / len);
    time_text(t, sizeof t, k, true);
    char o[10];
    uint32_t h = (k + utc_off) / 3600 % 24;
    if (cfg.week) snprintf(o, sizeof o, "%.3s", t);
    else snprintf(o, sizeof o, "%u %s", (unsigned) ((h + 11) % 12 + 1), h < 12 ? "AM" : "PM");
    if (x > CH_X + 14 && x < 470 - 16) vline(x, CH_Y + CH_H, 3, grey), text_center(x, CH_Y + CH_H + 5, o, grey, 1);
  }
  int x = mode == LIVE ? nx : CH_X + (int) ((when - from) * CH_W / len);
  x = std::max(CH_X, std::min(CH_X + CH_W - 1, x));
  uint16_t m = mode == LIVE ? white : amber;
  rect(x - 1, CH_Y - 2, 3, CH_H + 4, m);
  if (mode != LIVE) vline(nx, CH_Y - 2, CH_H + 4, grey);
}

// ---- pages -----------------------------------------------------------------------------------------------------------------------------------------------------------------
enum Page : uint8_t { P_PICTURE, P_MENU, P_DATA };
inline Page page = P_PICTURE;
inline bool page_dirty = false;
inline void button(int x, int y, int w, int h, const char *s, bool on) {
  rect(x, y, w, h, hex(on ? 0x2E4A78 : 0x141A28));
  text_center(x + w / 2, y + h / 2 - 7, s, hex(on ? 0xFFFFFF : 0xC4CCDA), 2);
}
inline void draw_menu() {
  const uint16_t grey = hex(0x98A6BC), white = hex(0xFFFFFF);
  fill(hex(0x080B14));
  text(16, 14, "SOLAR WIND", white, 3);
  button(376, 8, 92, 34, "CLOSE", false);
  text(16, 56, "VIEW", grey, 2);
  for (int i = 0; i < NVIEWS; i++) button(16 + i * 152, 76, 144, 48, VIEWS[i].name, cfg.view == i);
  text(16, 138, "CHANGE VIEW", grey, 2);
  text(16, 220, "REPLAY", grey, 2);
  for (int i = 0; i < 4; i++) {
    char a[16];
    snprintf(a, sizeof a, CUT_MIN[i] ? "%d MIN" : "OFF", CUT_MIN[i]);
    button(16 + i * 114, 158, 106, 48, a, cfg.cut == i);
    snprintf(a, sizeof a, REPLAY_MIN[i] ? "%d MIN" : "OFF", REPLAY_MIN[i]);
    button(16 + i * 114, 240, 106, 48, a, cfg.replay == i);
  }
  text(16, 302, "TIMELINE", grey, 2);
  button(16, 322, 106, 48, "24 H", !cfg.week), button(130, 322, 106, 48, "7 DAYS", cfg.week);
  text(252, 302, "FIELD LINES", grey, 2);
  button(244, 322, 106, 48, "ON", cfg.lines), button(358, 322, 106, 48, "OFF", !cfg.lines);
  text(16, 384, "UNITS", grey, 2);
  button(16, 404, 106, 48, "MILES", cfg.miles), button(130, 404, 106, 48, "KM", !cfg.miles);
  button(244, 404, 220, 48, "REPLAY NOW", false);
}
inline void draw_data(double when) {
  const uint16_t grey = hex(0x98A6BC), white = hex(0xF2F5FA), head = hex(0xFFB83C), blue = hex(0x62C8FF);
  fill(hex(0x080B14));
  char a[48], t[24];
  auto row = [&](int y, const char *k, const char *v, uint16_t c) {
    text(16, y, k, grey, 2);
    text(464 - text_width(v, 2), y, v, c, 2);
  };
  int y = 12;
  text(16, y, "MEASURED BY SPACECRAFT", head, 2);
  if (have_data) time_text(t, sizeof t, (uint32_t) when - target.lag * 60, false), text(464 - text_width(t, 2), y, t, grey, 2);
  y += 22;
  speed_text(a, sizeof a, cur.v), row(y, "SPEED", a, white), y += 19;
  snprintf(a, sizeof a, "%.1f PROTONS/CC", cur.n), row(y, "DENSITY", a, white), y += 19;
  commas(t, sizeof t, (uint32_t) (cur.t / 1000 + 0.5f) * 1000), snprintf(a, sizeof a, "%s K", t), row(y, "TEMPERATURE", a, white), y += 19;
  snprintf(a, sizeof a, "%.1f NT %s", fabsf(cur.bz), cur.bz < 0 ? "SOUTH" : "NORTH");
  row(y, "FIELD BZ", a, cur.bz < -1 ? hex(0xFF4FA8) : blue), y += 19;
  snprintf(a, sizeof a, "%.1f NT", sqrtf(cur.bx * cur.bx + cur.by * cur.by + cur.bz * cur.bz)), row(y, "FIELD TOTAL", a, white), y += 30;
  text(16, y, "MEASURED NEAR EARTH", head, 2);
  if (have_data) time_text(t, sizeof t, (uint32_t) when, false), text(464 - text_width(t, 2), y, t, grey, 2);
  y += 22;
  int kp = mode == LIVE && kp100 >= 0 ? kp100 / 10 : target.kp10;
  if (kp >= 0) snprintf(a, sizeof a, "%.1f %s", kp / 10.0f, level_of(kp).name);
  else snprintf(a, sizeof a, "-");
  row(y, "KP INDEX", a, white), y += 19;
  if (electrons >= 0) commas(t, sizeof t, (uint32_t) electrons), snprintf(a, sizeof a, "%s PFU", t);
  else snprintf(a, sizeof a, "-");
  row(y, "ELECTRONS 2 MEV", a, white), y += 19;
  if (sc_g >= 0) snprintf(a, sizeof a, "G%d S%d R%d", sc_g, std::max(0, sc_s), std::max(0, sc_r));
  else snprintf(a, sizeof a, "-");
  row(y, "NOAA SCALES", a, white), y += 30;
  text(16, y, "WORKED OUT", head, 2), y += 22;
  snprintf(a, sizeof a, "%.1f NPA", sh.pdyn), row(y, "PRESSURE", a, white), y += 19;
  snprintf(a, sizeof a, "%.1f", sh.mach), row(y, "MACH NUMBER", a, white), y += 19;
  far_text(t, sizeof t, sh.r0), row(y, "MAGNETOPAUSE", t, white), y += 19;
  far_text(t, sizeof t, sh.rs), row(y, "BOW SHOCK", t, white), y += 19;
  snprintf(a, sizeof a, "%.0f* %s", fabsf(sh.tilt) * 57.2958f, sh.tilt < 0 ? "FROM SUN" : "TO SUN"), row(y, "DIPOLE TILT", a, white), y += 30;
  text(16, y, "MODELLED", head, 2), y += 22;
  text(16, y, "FLOW, FIELD LINES, BELTS, TAIL", grey, 2), y += 19;
  snprintf(a, sizeof a, "SHOWN %.0f X FASTER THAN REAL", WARP), text(16, y, a, grey, 2);
}

// ---- touch -----------------------------------------------------------------------------------------------------------------------------------------------------------------------
inline bool scrubbing = false;
inline void go_live() { mode = LIVE, replay_ms = esphome::millis(), hud_dirty = chart_dirty = true; }
inline void start_replay() {
  if (!have_data) return;
  mode = REPLAY, play_at = chart_from(), hud_dirty = chart_dirty = true;
}
inline void set_view(int v) { cfg.view = (v + NVIEWS) % NVIEWS, view_dirty = true, cut_ms = esphome::millis(), hud_dirty = true; }
inline void close_page() { page = P_PICTURE, hud_dirty = chart_dirty = true; }
inline void menu_tap(int x, int y) {
  auto hit = [&](int y0) { return y >= y0 - 2 && y < y0 + 50; };
  int q = std::min(3, std::max(0, x - 12) / 114);
  bool close = false;
  if (y < 50) close = x > 360;
  else if (hit(76)) set_view(std::min(2, std::max(0, x - 12) / 152)), close = true;
  else if (hit(158)) cfg.cut = q, cut_ms = esphome::millis();
  else if (hit(240)) cfg.replay = q, replay_ms = esphome::millis();
  else if (hit(322) && q < 2) cfg.week = q;
  else if (hit(322)) cfg.lines = q == 2;
  else if (hit(404) && q < 2) cfg.miles = q == 0;
  else if (hit(404)) start_replay(), close = true;
  else return;
  save();
  page_dirty = true;
  if (close) close_page();
}
inline void handle_touch(uint32_t now) {
  Event e = poll();
  if (page != P_PICTURE) {
    if (e == NONE) return;
    if (page == P_MENU && e == TAP) menu_tap(event_x, event_y);
    else close_page();
    return;
  }
  const bool on_strip = pressing() && px::touch.down_y >= SH - 6;
  if (on_strip && have_data) {  // the strip follows the finger
    scrubbing = true, mode = SCRUB, let_go_ms = now;
    double t = chart_from() + (double) chart_len() * clampf((px::touch.x - CH_X) / (float) CH_W, 0, 1);
    play_at = std::min(t, (double) last_arrival() - SLOT);
    hud_dirty = chart_dirty = true;
    return;
  }
  if (scrubbing) {  // let go; near now means back to now
    scrubbing = false, let_go_ms = now;
    if (fabs(play_at - unix_now()) < span_s() / 90.0) go_live();
    return;
  }
  if (e == NONE || event_y >= SH - 6) return;
  if (e == HOLD) page = P_MENU, page_dirty = true;
  else if (e == SWIPE_LEFT) set_view(cfg.view + 1), save();
  else if (e == SWIPE_RIGHT) set_view(cfg.view - 1), save();
  else if (e == SWIPE_UP || e == SWIPE_DOWN) go_live();
  else if (event_y < 74 && (have_data || cfg.at)) page = P_DATA, page_dirty = true;
  else labels = !labels, labels_ms = now, hud_dirty = true;
}

// ---- driver ------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// Core 1 draws and handles touch. Core 0 makes one step of the simulation for each frame drawn, while it is being drawn,
// and redraws some of the glow. More steps than frames would not be seen, and would slow the drawing down: the cores
// share the way to PSRAM.
#ifdef ESP_PLATFORM
inline TaskHandle_t sim_handle = nullptr;
inline void sim_task(void *) {
  uint32_t last = esphome::micros();
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
    uint32_t t0 = esphome::micros();
    if (!paused) {
      sim_step((t0 - last) * 1e-6f);
      glow_some(mode == LIVE ? 4 : 10);  // keeps up with the quicker changes of a replay
      sim_us = (sim_us * 7 + (esphome::micros() - t0)) / 8;
      total_sims++;
    }
    last = t0;
    vTaskDelay(1);  // the idle task needs a turn even when steps take longer than frames
  }
}
#endif
inline double when_shown() { return mode == LIVE ? (double) unix_now() : play_at; }
inline void choose_time(float dt, uint32_t now) {
  if (mode == SCRUB && !scrubbing && now - let_go_ms > 2500) mode = play_at > unix_now() ? LIVE : REPLAY, hud_dirty = chart_dirty = true;
  if (mode == REPLAY) {
    play_at += dt * span_s() / (cfg.week ? 210.0f : 90.0f);
    if (play_at >= unix_now()) go_live();
  }
  double t = when_shown();
  Cond c;
  if (mode == LIVE && newest && t > last_arrival() - SLOT) t = last_arrival() - SLOT;  // nothing newer: hold the last
  if (newest && clock_unix && cond_at(t, c)) target = c, have_data = true;
  const float k = 1 - expf(-dt / (mode == SCRUB ? 0.25f : mode == REPLAY ? 0.4f : 2.5f));
  cur.v += (target.v - cur.v) * k, cur.n += (target.n - cur.n) * k, cur.t += (target.t - cur.t) * k;
  cur.bx += (target.bx - cur.bx) * k, cur.by += (target.by - cur.by) * k, cur.bz += (target.bz - cur.bz) * k;
  shown_time = when_shown();
}
inline uint32_t draw_us = 0, total_draws = 0, rate_ms = 0;
inline void frame() {
  static uint32_t last = 0, hud_ms = 0, rev = 0;
  uint32_t now = esphome::millis();
  float dt = clampf((now - last) * 0.001f, 0.001f, 0.2f);
  if (!last) dt = 0.03f;
  last = now;
  handle_touch(now);
  choose_time(dt, now);
  now = esphome::millis();  // those two may have just restarted the timers below, which must not look ahead of the clock
  if (rev != data_rev) rev = data_rev, chart_dirty = true, hud_dirty = true, page_dirty = page_dirty || page == P_DATA;
  paused = page != P_PICTURE;
  if (page != P_PICTURE) {
    if (page == P_DATA && now - hud_ms > 1000) hud_ms = now, page_dirty = true;
    if (page_dirty) {
      page_dirty = false;
      if (page == P_MENU) draw_menu();
      else draw_data(shown_time);
      send_rows(0, 480);
    }
    return;
  }
  if (mode == LIVE) {
    const uint32_t now_s = unix_now();
    if (cfg.cut && now - cut_ms > CUT_MIN[cfg.cut] * 60000u) set_view(cfg.view + 1);
    if (cfg.replay && have_data && now_s < last_arrival() + 3600 && now - replay_ms > REPLAY_MIN[cfg.replay] * 60000u) start_replay();
    if (have_data && now - saved_ms > 3600000u) {  // for the next start; once an hour spares the flash
      saved_ms = now;
      cfg.v = cur.v, cfg.n = cur.n, cfg.t = cur.t, cfg.bx = cur.bx, cfg.by = cur.by, cfg.bz = cur.bz, cfg.at = unix_now();
      save();
    }
  }
  if (labels && now - labels_ms > 30000) labels = false, hud_dirty = true;
  const uint32_t every = mode == LIVE ? 2000 : mode == SCRUB ? 120 : 250;
  if (hud_dirty || now - hud_ms > every) {
    if (mode != LIVE || now - hud_ms > 15000) chart_dirty = true;
    hud_ms = now, hud_dirty = false;
    draw_hud(shown_time);
  }
  static uint32_t chart_ms = 0;
  if (chart_dirty || now - chart_ms > 15000) {
    chart_ms = now, chart_dirty = false;
    draw_chart(shown_time);
    send_rows(SH, 480);
  }
#ifndef ESP_PLATFORM
  sim_step(dt);
  glow_some(26);
#endif
#ifdef ESP_PLATFORM
  xTaskNotifyGive(sim_handle);
#endif
  if (view_dirty) return;
  uint32_t t0 = esphome::micros();
  static float owed = 0;
  owed += dt / 0.036f;  // trails lose a step of brightness every 36 ms
  int fade = std::min(4, (int) owed);
  owed -= fade;
  if (owed > 1) owed = 1;
  draw_picture(fade);
  total_draws++;
  draw_us = (draw_us * 7 + (esphome::micros() - t0)) / 8;
#ifdef ESP_PLATFORM
  static uint32_t s0 = 0, d0 = 0;
  if (now - rate_ms >= 20000) {
    float s = (now - rate_ms) / 1000.0f;
    ESP_LOGI("solarwind", "%s: %.1f frames/s, %.1f steps/s, draw %.1f ms, step %.1f ms, %d particles, %.0f km/s, Bz %.1f, %s, internal free %u",
             vw->name, (total_draws - d0) / s, (total_sims - s0) / s, draw_us / 1000.0f, sim_us / 1000.0f, active, cur.v, cur.bz,
             have_data ? "data" : "no data", (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    rate_ms = now, s0 = total_sims, d0 = total_draws;
  }
#endif
}
inline std::string report() {
  char t[220];
  int lit = 0, joined = 0, wind = 0;
  for (int i = 0; i < 480 * SH; i++) lit += (trail[i] & 15) != 0;
  for (int i = 0; i < NL; i++) joined += lines[i].state == 2, wind += lines[i].state == 1;
  snprintf(t, sizeof t, "page %d view %d mode %d v %.0f n %.2f bz %.2f r0 %.2f rs %.2f mach %.1f tilt %.1f lit %.3f joined %d wind %d labels %d data %d",
           page, cfg.view, mode, cur.v, cur.n, cur.bz, sh.r0, sh.rs, sh.mach, sh.tilt * 57.3f, lit / (480.0f * SH), joined, wind, labels, have_data);
  return t;
}
inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save s{};
  if (pref.load(&s) && s.magic == MAGIC) {
    cfg = s;
    cfg.view %= NVIEWS, cfg.cut &= 3, cfg.replay &= 3;
    if (cfg.at && cfg.v > 100) target = {cfg.v, cfg.n, cfg.t, cfg.bx, cfg.by, cfg.bz, -1, 0}, cur = target;
    else cfg.at = 0;
  }
  // Most-read first: whatever doesn't fit in internal RAM lands in PSRAM.
  strip = (uint16_t *) fast_alloc(480 * STRIP * 2);
  lut = (uint32_t *) fast_alloc(256 * 4), lut_dim = (uint32_t *) fast_alloc(256 * 4);
  row_a = (uint32_t *) fast_alloc((HW + 1) * 4);
  for (auto &r : ground) r = (uint16_t *) fast_alloc(960);
  wob = (int8_t *) fast_alloc(256);
  ed = (Edges *) fast_alloc(sizeof(Edges));
  grid = (Node *) fast_alloc(GW * GH * sizeof(Node));
  parts = (Part *) fast_alloc(NPART * sizeof(Part));
  sin_t = (float *) fast_alloc(1024 * 4);
  gl = (Glow *) fast_alloc(sizeof(Glow));
  curves = (Curve *) fast_alloc(NCURVE * sizeof(Curve));
  lines = (Line *) fast_alloc(NL * sizeof(Line));
  motes = (Mote *) fast_alloc(NMOTE * sizeof(Mote));
  rad = (Radial *) fast_alloc((NR + 1) * sizeof(Radial));
  sorted = (Part *) slow_alloc(NPART * sizeof(Part));
  pol = (uint16_t *) slow_alloc(HW * HH * 4);
  bg = (uint16_t *) slow_alloc(480 * HH * 2);
  trail = (uint8_t *) slow_alloc(480 * SH);
  hud = (uint8_t *) slow_alloc(480 * SH);
  slots = (Slot *) slow_alloc(NSLOT * sizeof(Slot));
  earth = (uint16_t *) slow_alloc(ER * ER * 8), earth_a = (uint8_t *) slow_alloc(ER * ER * 4);
  for (int i = 0; i < 1024; i++) sin_t[i] = sinf(i * 2 * PI_F / 1024);
  for (int i = 0; i < 256; i++) {
    float a = i * 2 * PI_F / 256;
    wob[i] = (int8_t) (62 * sinf(a * 3) + 38 * sinf(a * 7 + 1) + 24 * sinf(a * 13 + 2));
  }
  for (int y = 0; y < VEIL; y++) veil[y] = (uint8_t) lerp(VEIL_LEVEL, 31, smooth(FULL_VEIL, VEIL, y));
  memset(star_first, 255, sizeof star_first);
  for (int i = 0; i < 90; i++) {
    int y = rnd() % SH;
    star_xy[0][i] = rnd() % 480, star_xy[1][i] = y, star_next[i] = star_first[y], star_first[y] = i;
  }
  static const uint32_t HC[] = {0, 0, 0xFFFFFF, 0xC4CEDE, 0xFF7CBE, 0x8CD2FF, 0xFFC04C, 0xFF6A5C, 0x02040A};
  for (int i = 0; i < 9; i++) hud_col[i] = swap16(hex(HC[i]));
  for (int i = 0; i < NMOTE; i++) motes[i].kind = i < NBELT ? K_BELT : i < NBELT + NSHEET ? K_SHEET : i < NBELT + NSHEET + NCUSP ? K_CUSP
                      : i < NBELT + NSHEET + NCUSP + NJET ? K_JET : K_LOBE;
  build_lut();
#ifdef ESP_PLATFORM
  xTaskCreatePinnedToCore(sim_task, "solarwind", 8192, nullptr, 1, &sim_handle, 0);
#endif
}

}  // namespace solarwind
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
