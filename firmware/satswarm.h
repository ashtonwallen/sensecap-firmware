// Satellite Swarm: every satellite in use round the Earth, about 17,000, each moving along its own orbit.
//
// Views: all orbits (heights squeezed, so the low shells and the ring at 22,000 miles fit together), low orbit, from
// above the north pole, and everything to scale. The camera stands still against the stars, a quarter turn from the
// Sun, so the Earth turns below it with the day on one side and the cities alight on the other.
//
// Touch: tap a satellite = its name, launch year, height and speed, with its orbit drawn; tap anywhere else = next view;
// swipe left/right = next or previous view; swipe up/down = faster or slower; drag slowly = turn the globe; hold = menu.
// View, speed, groups and the other choices are kept across restarts.
// Data: companion/sensecap/satswarm.py through the set_satswarm action (the lines are described there).
//
// How it keeps up. An orbit is an ellipse that drifts slowly (J2, the pull of the Earth's bulge). For every satellite the
// two axes of its ellipse are kept as they lie on the screen, in sixteenths of a pixel; where it is in a frame is then
// two looks at a sine table and six multiplications, about 80 instructions, with no state to carry on. The axes are worked
// out again for a hundred or so satellites each frame, which takes the drift along. Only the few hundred long ellipses
// (e > 0.02) get the full Kepler solution. Then the screen is put together in bands of 16 rows in internal RAM: a stretch
// of the finished Earth from PSRAM, the dots of that band, lettering, and off to the panel. Both cores take bands in
// turn. The Earth itself is drawn anew a few rows each frame, which follows its turning.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "satswarm_font.h"
#include "esphome/core/preferences.h"
#ifdef ESP_PLATFORM
#include "esphome/core/log.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
// Compiled -O2 with the inner loops in IRAM, as inktank.h does: flash code runs through a cache the display shares.
#define SAT_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define SAT_HOT inline
#endif
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>

// The Earth's picture, put in the program as it is. The assembler looks for it from the folder the compiler runs in:
// ESPHome's build folder, next to the src folder that satswarm.yaml's includes are copied to.
#ifdef _WIN32
__asm__(".section .rdata,\"dr\"\n.balign 4\n.globl satswarm_bin\nsatswarm_bin:\n.incbin \"satswarm/satswarm.bin\"\n.text\n");
#else
__asm__(".section .rodata.satswarm_bin,\"a\"\n.balign 4\n.globl satswarm_bin\nsatswarm_bin:\n"
        ".incbin \"../src/satswarm/satswarm.bin\"\n"
        ".previous\n");
#endif
extern "C" const uint8_t satswarm_bin[];

namespace satswarm {
using namespace px;
static const float TAU = 6.2831853f, RE_KM = 6378.137f, MU = 398600.44f;

inline void *slow_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {  // internal RAM while there is room, keeping a reserve for Wi-Fi and the API
#ifdef ESP_PLATFORM
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 46000) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
      memset(p, 0, n);
      return p;
    }
  }
#endif
  return slow_alloc(n);
}

// ---- groups, views, choices ------------------------------------------------------------------------------------------
enum Kind : uint8_t { OTHER = 0, STARLINK, INTERNET, JUNK, NAV, GEO, LANDMARK, MARK, NKIND };  // as the PC numbers them
static const int FIRST_BIG = NAV;  // from here on dots are drawn larger
struct Group {
  const char *name;
  uint32_t colour;
};
static const Group GROUPS[NKIND] = {{"OTHER", 0xE8DCC8},      {"STARLINK", 0x78C8FF},      {"OTHER INTERNET", 0xD07CFF},
                                    {"DEBRIS", 0xFF4A3C},     {"NAVIGATION", 0x52FF86},    {"GEOSTATIONARY", 0xFFB43C},
                                    {"LANDMARK", 0xFFFFFF},   {"", 0xFFFFFF}};
struct View {
  const char *name, *note;
  float re, lat, turn;  // the Earth's radius in pixels; where the camera stands: latitude, and degrees from the Sun
  bool squeeze;
  uint8_t map;          // which size of the Earth's picture
};
static const int NVIEW = 4;
static const View VIEWS[NVIEW] = {{"ALL ORBITS", "HEIGHTS SQUEEZED", 108, 24, -104, true, 1},
                                  {"LOW ORBIT", "TO SCALE", 166, 18, -104, false, 0},
                                  {"NORTH POLE", "TO SCALE", 156, 90, -104, false, 0},
                                  {"FULL SCALE", "TO SCALE", 34, 26, -104, false, 2}};
static const float SQ_K = 0.220f, SQ_H = 300;  // squeezed: 1 + K ln(1 + height / H) Earth radii
static const int NSPEED = 4, NCUT = 3;
static const int SPEEDS[NSPEED] = {1, 10, 60, 200};
static const char *SPEED_NAMES[NSPEED] = {"REAL TIME", "10X", "60X", "200X"};
static const int CUT_MIN[NCUT] = {0, 5, 15};
static const char *CUT_NAMES[NCUT] = {"OFF", "5 MIN", "15 MIN"};

struct Save {
  uint32_t magic;
  uint8_t view, speed, kinds, cut, tour, metric;
};
static const uint32_t MAGIC = 0x53415431;  // SAT1
inline esphome::ESPPreferenceObject pref;
inline Save opt{MAGIC, 0, 2, 0x7F, 1, 1, 0};
inline void save() { pref.save(&opt); }
inline bool shown_kind(int k) { return k >= LANDMARK || opt.kinds >> k & 1; }

// ---- sine ------------------------------------------------------------------------------------------------------------
// 1024 steps round the circle, sine low and cosine high in one word, 32767 = 1, taken at the middle of each step. With
// the rest of the angle times the other one added, that is good to 5 in a million.
inline uint32_t *sines = nullptr;
__attribute__((always_inline)) inline void sincos16(uint32_t turn, int32_t &s, int32_t &c) {
  const uint32_t w = sines[turn >> 22];
  const int32_t s0 = (int16_t) w, c0 = (int32_t) w >> 16;
  const int32_t d = ((int32_t) (turn >> 6 & 0xFFFF) - 32768) * 6434 >> 16;  // radians, 2^20 = 1
  s = s0 + (c0 * d >> 20), c = c0 - (s0 * d >> 20);
}
inline void sincosf_(uint32_t turn, float &s, float &c) {
  int32_t a, b;
  sincos16(turn, a, b);
  s = a * (1 / 32767.0f), c = b * (1 / 32767.0f);
}

// ---- orbits ------------------------------------------------------------------------------------------------------------
// Time runs in ticks of a sixteenth of a second from `epoch`, the time of the first set of orbits.
static const int TICKS = 16, MAXN = 24000, MAXSLOW = 1600;
static const float TICKS_DAY = 86400.0f * TICKS;
struct Orbit {
  uint64_t n;                      // turns a tick, 2^64 = 1
  uint32_t m0;                     // where it was at tick 0, from the low point of its orbit
  float a;                         // half the long axis, km
  uint16_t inc, node, arg, e;      // as in the message
  uint8_t kind, year;
  uint16_t pad;
};
struct Hot {                       // what a frame needs, 24 bytes
  int16_t px, py, pz, qx, qy, qz;  // the ellipse's axes on the screen, 1/16 pixel: right, up, towards us
  uint32_t m0;
  uint16_t n;                      // turns a tick, 2^32 = 1; good enough between two refreshes
  uint16_t beta;                   // how far it runs ahead of an even pace, times 8, plus the group
  int16_t off;                     // how far the middle of the circle lies from the Earth's
  int16_t dark;                    // in shadow when its depth along the sunlight is under this
};
struct Plane {                     // the same in full, for long ellipses and single satellites
  float p[3], q[3], e, b, a;
  uint32_t m0;
};
struct Slow {
  Plane f;
  uint32_t n;
  uint16_t id;
  uint8_t kind;
};
inline Orbit *orbits = nullptr;
inline Hot *hot = nullptr;
inline uint16_t *hot_id = nullptr;
inline Slow *slow = nullptr;
inline int norbit = 0, nhot = 0, nslow = 0, coming = 0;
inline uint32_t epoch = 0;
inline int counts[NKIND];

// ---- clock -------------------------------------------------------------------------------------------------------------
inline double pc_time = 0;         // unix seconds at pc_ms
inline uint32_t pc_ms = 0;
inline int utc_offset = -18000;
inline double sim_time = 0;        // the moment on the screen
inline uint32_t fetched = 0;
inline std::string status, source;
static const double AHEAD = 86400;  // sped up, it runs a day ahead and then starts again from now

inline double now_s() {
  if (pc_time > 0) return pc_time + (esphome::millis() - pc_ms) * 1e-3;
#ifdef ESP_PLATFORM
  const time_t t = ::time(nullptr);  // the network clock, before the PC has said anything
  if (t > 1700000000) return (double) t;
#endif
  return 0;
}
inline int32_t tick_of(double t) { return (int32_t) (int64_t) ((t - epoch) * TICKS); }

// ---- camera ------------------------------------------------------------------------------------------------------------
inline float yaw = 0, pitch = 0;   // turned by hand, degrees
inline float cam[3][3];            // right, up, towards us, in the frame of the stars
inline float sun_cam[3];           // the Sun in the camera's frame
inline int sun14[3];               // the same, 16384 = 1
inline float cam_lat = 0;
inline uint32_t cam_lon = 0;       // where the camera stands among the stars, 2^32 = a turn
inline float re_px = 100;
inline bool squeeze = false;
static const int CX = 240, CY = 240;

inline float wrap(double x) { return (float) (x - floor(x)); }
inline float sun_turn(double t, float &dec) {  // right ascension of the Sun in turns, declination in radians
  const double d = (t - 946728000.0) / 86400;
  const float g = TAU * wrap((357.529 + 0.98560028 * d) / 360), l0 = TAU * wrap((280.459 + 0.98564736 * d) / 360);
  const float l = l0 + 0.033423f * sinf(g) + 0.000349f * sinf(2 * g), eps = 0.40909f;
  dec = asinf(sinf(eps) * sinf(l));
  return atan2f(cosf(eps) * sinf(l), cosf(l)) / TAU;
}
inline uint32_t sidereal(double t) {           // how far the Earth has turned, 2^32 = a turn
  const double d = (t - 946728000.0) / 86400, r = 0.7790572732640 + 1.00273781191135448 * d;
  return (uint32_t) ((r - floor(r)) * 4294967295.0);
}
inline void aim(double t) {
  const View &v = VIEWS[opt.view];
  float dec;
  const float ra = sun_turn(t, dec);
  const float lat = std::max(-90.0f, std::min(90.0f, v.lat + pitch)) * TAU / 360, lon = ra * TAU + (v.turn + yaw) * TAU / 360;
  const float cl = cosf(lat), sl = sinf(lat), co = cosf(lon), so = sinf(lon);
  const float m[3][3] = {{-so, co, 0}, {-sl * co, -sl * so, cl}, {cl * co, cl * so, sl}};
  memcpy(cam, m, sizeof cam);
  const float s[3] = {cosf(dec) * cosf(ra * TAU), cosf(dec) * sinf(ra * TAU), sinf(dec)};
  for (int k = 0; k < 3; k++) {
    sun_cam[k] = cam[k][0] * s[0] + cam[k][1] * s[1] + cam[k][2] * s[2];
    sun14[k] = (int) lroundf(sun_cam[k] * 16384);
  }
  cam_lat = lat, cam_lon = (uint32_t) (int64_t) (wrap(lon / TAU) * 4294967296.0);
  re_px = v.re, squeeze = v.squeeze;
}
// Distance from the Earth's middle on the screen, in Earth radii, and how fast that grows with the real one.
inline float stretch(float r) { return squeeze ? (r <= RE_KM ? r / RE_KM : 1 + SQ_K * logf(1 + (r - RE_KM) / SQ_H)) : r / RE_KM; }
inline float stretch_by(float r) { return squeeze ? SQ_K / (SQ_H + std::max(0.0f, r - RE_KM)) : 1 / RE_KM; }

// The orbit's axes in the camera's frame at tick k, with the drift of its plane and its low point.
inline void plane_of(const Orbit &o, int32_t k, Plane &f) {
  float si, ci, sn, cn, sw, cw;
  const float e = o.e * (1 / 65536.0f), p = RE_KM / (o.a * (1 - e * e)), days = k * (1 / TICKS_DAY);
  const float n = (uint32_t) (o.n >> 32) * (TICKS_DAY / 4294967296.0f);
  sincosf_((uint32_t) o.inc << 15, si, ci);
  const float rate = 1.5f * 1.08262668e-3f * p * p * n * days * 65536;  // 65536 = a turn
  const float node = -rate * ci, arg = rate * (2 - 2.5f * si * si);
  sincosf_(((uint32_t) o.node << 16) + (uint32_t) (int32_t) (node * 65536) - cam_lon, sn, cn);
  sincosf_(((uint32_t) o.arg << 16) + (uint32_t) (int32_t) (arg * 65536), sw, cw);
  // turned so that the camera stands at longitude 0: x towards it along the equator, y right, z north
  const float px_ = cn * cw - sn * ci * sw, py = sn * cw + cn * ci * sw, pz = si * sw;
  const float qx = -cn * sw - sn * ci * cw, qy = -sn * sw + cn * ci * cw, qz = si * cw;
  const float cl = cam[1][2], sl = cam[2][2];
  f.p[0] = py, f.p[1] = pz * cl - px_ * sl, f.p[2] = px_ * cl + pz * sl;
  f.q[0] = qy, f.q[1] = qz * cl - qx * sl, f.q[2] = qx * cl + qz * sl;
  f.e = e, f.b = sqrtf(1 - e * e), f.a = o.a;
  f.m0 = o.m0 + (uint32_t) ((o.n * (uint64_t) (int64_t) k) >> 32);  // exact at tick k
}
inline void refresh_hot(int from, int to, int32_t k) {
  for (int i = from; i < to; i++) {
    const Orbit &o = orbits[hot_id[i]];
    Plane f;
    plane_of(o, k, f);
    Hot &h = hot[i];
    const float big = re_px * 16, r = stretch(o.a) * big;
    const float off = squeeze ? stretch_by(o.a) * o.a * f.e * big / r : f.e;
    h.px = (int16_t) lroundf(f.p[0] * r), h.py = (int16_t) lroundf(f.p[1] * r), h.pz = (int16_t) lroundf(f.p[2] * r);
    h.qx = (int16_t) lroundf(f.q[0] * r), h.qy = (int16_t) lroundf(f.q[1] * r), h.qz = (int16_t) lroundf(f.q[2] * r);
    h.n = (uint16_t) ((o.n + 0x80000000ull) >> 32);
    h.m0 = f.m0 - (uint32_t) h.n * (uint32_t) k;
    const float beta = std::max(0.0f, 2 * f.e - off) * (524288 / TAU);
    h.beta = (uint16_t) (std::min(8191, (int) beta) << 3 | o.kind);
    h.off = (int16_t) (off * 32767);
    const float s = RE_KM / o.a;
    h.dark = (int16_t) std::max(-32760.0f, -r * sqrtf(std::max(0.0f, 1 - s * s)));
  }
}
// While a finger turns the globe, the axes are turned as they stand: many times quicker than working them out anew.
inline int spin[3][3];  // from the last camera to this one, 16384 = 1
inline void spin_hot(Hot *h, const Hot *end) {
  for (; h < end; h++) {
    const int p[3] = {h->px, h->py, h->pz}, q[3] = {h->qx, h->qy, h->qz};
    int v[6];
    for (int k = 0; k < 3; k++) {
      v[k] = (spin[k][0] * p[0] + spin[k][1] * p[1] + spin[k][2] * p[2] + 8192) >> 14;
      v[k + 3] = (spin[k][0] * q[0] + spin[k][1] * q[1] + spin[k][2] * q[2] + 8192) >> 14;
    }
    h->px = (int16_t) v[0], h->py = (int16_t) v[1], h->pz = (int16_t) v[2];
    h->qx = (int16_t) v[3], h->qy = (int16_t) v[4], h->qz = (int16_t) v[5];
  }
}
inline void refresh_slow(int from, int to, int32_t k) {
  for (int i = from; i < to; i++) {
    Slow &s = slow[i];
    plane_of(orbits[s.id], k, s.f);
    s.n = (uint32_t) (orbits[s.id].n >> 32);
    s.f.m0 -= s.n * (uint32_t) k;
  }
}
// Kepler's equation: from the even angle to the one on the circle round the ellipse, in turns (2^32).
inline uint32_t kepler(uint32_t m, float e) {
  float s, c, x = (int32_t) m * (TAU / 4294967296.0f);  // -pi..pi
  const float want = x;
  sincosf_(m, s, c);
  x += e * s / (1 - e * c * 0.9f);
  for (int i = 0; i < 4; i++) {
    sincosf_((uint32_t) (int64_t) (x * (4294967296.0f / TAU)), s, c);
    const float off = x - e * s - want;
    x -= off / (1 - e * c);
    if (fabsf(off) < 2e-4f) break;
  }
  return (uint32_t) (int64_t) (x * (4294967296.0f / TAU));
}
struct Spot {
  float x, y, z;   // pixels from the middle of the Earth: right, up, towards us
  float r;         // km from the middle
  bool lit, seen;  // in sunlight; not behind the Earth
};
inline Spot spot_at(const Plane &f, uint32_t around) {
  float s, c, v[3];
  sincosf_(around, s, c);
  const float x = f.a * (c - f.e), y = f.a * f.b * s, r = f.a * (1 - f.e * c), to = stretch(r) * re_px / r;
  float d = 0;
  for (int k = 0; k < 3; k++) v[k] = f.p[k] * x + f.q[k] * y, d += v[k] * sun_cam[k];
  Spot o{v[0] * to, v[1] * to, v[2] * to, r, d > 0 || r * r - d * d > RE_KM * RE_KM, true};
  o.seen = o.z > 0 || o.x * o.x + o.y * o.y > re_px * re_px;
  return o;
}
inline Spot spot_of(int id, int32_t k) {
  Plane f;
  plane_of(orbits[id], k, f);
  return spot_at(f, kepler(f.m0, f.e));
}

// ---- dots ---------------------------------------------------------------------------------------------------------------
// A dot is one word: y and x in sixteenths of a pixel (13 bits each), its group and how bright it is (3 bits each).
static const int BAND = 16, NBANDS = H / BAND, MAXBIG = 1400, MAXEXTRA = 1500;
struct Pile {                      // what one core has found this frame
  uint32_t *dots;
  int n;
  uint16_t count[NBANDS + 2];
  uint32_t *big;
  int nbig;
};
inline Pile piles[2];
inline uint32_t *sorted = nullptr;
inline uint32_t band_at[NBANDS + 1];
inline uint32_t *shades = nullptr;     // [group][brightness]: colour spread over a word, 5 bits apart
inline uint32_t *small_kernel = nullptr;  // [y][x] sixteenths: four weights, 32 = full
inline uint8_t *big_kernel = nullptr;  // [y][x][16]

__attribute__((always_inline)) inline uint32_t word_of(int x, int y, int kind, int level) {
  return (uint32_t) y << 19 | (uint32_t) x << 6 | (uint32_t) kind << 3 | (uint32_t) level;
}
__attribute__((always_inline)) inline void count_dot(Pile &to, uint32_t w) {
  const uint32_t b = w >> 27;
  to.count[b]++;
  if ((w >> 19 & 255) >= 240) to.count[b + 1]++;  // its lower half falls in the next band
}
SAT_HOT void fly(const Hot *h, const Hot *end, int32_t k, Pile &to) {
  const uint32_t *table = sines;
  uint32_t *out = to.dots + to.n, *big = to.big + to.nbig, *big_end = to.big + MAXBIG;
  const int s0 = sun14[0], s1 = sun14[1], s2 = sun14[2], far = (int) (re_px * 16), edge = far * far;
  const uint32_t t = (uint32_t) k;
  for (; h < end; h++) {
    uint32_t a = h->m0 + h->n * t;
    const uint32_t bk = h->beta;
    a += (uint32_t) ((int32_t) (bk >> 3) * (int16_t) table[a >> 22] >> 2);
    const uint32_t w = table[a >> 22];
    const int32_t sa = (int16_t) w, ca = (int32_t) w >> 16, d = ((int32_t) (a >> 6 & 0xFFFF) - 32768) * 6434 >> 16;
    const int32_t s = sa + (ca * d >> 20), c = ca - (sa * d >> 20) - h->off;
    const int x = (h->px * c + h->qx * s) >> 15;
    if ((unsigned) (x + CX * 16) >= (W - 2) * 16) continue;
    const int y = (h->py * c + h->qy * s) >> 15;
    if ((unsigned) (CY * 16 - y) >= (H - 1) * 16) continue;
    const int z = (h->pz * c + h->qz * s) >> 15;
    if (z < 0 && x * x + y * y < edge) continue;
    int level = 7;
    const int dusk = h->dark + 24 - ((x * s0 + y * s1 + z * s2) >> 14);
    if (dusk > 0) level = dusk > 48 ? 2 : 7 - (dusk * 5 >> 6);
    if (z < 0) level = (level + 1) >> 1;
    const uint32_t dot = word_of(x + CX * 16, CY * 16 - y, bk & 7, level);
    if ((bk & 7) < FIRST_BIG) {
      *out++ = dot;
      count_dot(to, dot);
    } else if (big < big_end) {
      *big++ = dot;
    }
  }
  to.n = out - to.dots, to.nbig = big - to.big;
}
inline void add_dot(Pile &to, float x, float y, int kind, int level) {
  const int ix = (int) lroundf(x * 16), iy = (int) lroundf(y * 16);
  if ((unsigned) ix >= (W - 2) * 16 || (unsigned) iy >= (H - 1) * 16) return;
  const uint32_t w = word_of(ix, iy, kind, level);
  if (kind >= FIRST_BIG && kind < LANDMARK) {
    if (to.nbig < MAXBIG) to.big[to.nbig++] = w;
    return;
  }
  to.dots[to.n++] = w;
  count_dot(to, w);
}
inline void fly_slow(int from, int to_, int32_t k, Pile &to) {
  for (int i = from; i < to_; i++) {
    const Slow &s = slow[i];
    const Spot p = spot_at(s.f, kepler(s.f.m0 + s.n * (uint32_t) k, s.f.e));
    if (p.seen) add_dot(to, CX + p.x, CY - p.y, s.kind, p.lit ? (p.z < 0 ? 4 : 7) : p.z < 0 ? 1 : 2);
  }
}
// Shares one core's dots out over the bands. `at` is where its next dot of each band goes.
SAT_HOT void sort_dots(const uint32_t *w, const uint32_t *end, uint32_t *at, uint32_t *to) {
  for (; w < end; w++) {
    const uint32_t v = *w, b = v >> 27;
    to[at[b]++] = v;
    if ((v >> 19 & 255) >= 240 && b < NBANDS - 1) to[at[b + 1]++] = v;
  }
}

__attribute__((always_inline)) inline uint32_t bswap(uint32_t c) { return (c >> 8 | c << 8) & 0xFFFF; }
static const uint32_t SPREAD = 0x07E0F81Fu;
// Adds light to a pixel as the panel keeps it (565, high byte first), each colour stopping at full.
__attribute__((always_inline)) inline void add_light(uint16_t *at, uint32_t colour, uint32_t weight) {
  uint32_t p = bswap(*at);
  p = ((p | p << 16) & SPREAD) + (colour * weight >> 5 & 0x07C0F81Fu);  // green in steps as coarse as the others, or faint light turns green
  const uint32_t over = p & 0x08010020u;
  p = (p | (over - (over >> 5))) & SPREAD;
  p |= p >> 16;
  *at = (uint16_t) bswap(p & 0xFFFF);
}
SAT_HOT void draw_small(const uint32_t *w, const uint32_t *end, uint16_t *strip, int y0) {
  const uint32_t *k = small_kernel, *tint = shades;
  for (; w < end; w++) {
    const uint32_t v = *w, x = v >> 6 & 8191, y = v >> 19, c = tint[v & 63];
    const uint32_t f = k[(y & 15) << 4 | (x & 15)];
    const int row = (int) (y >> 4) - y0;
    uint16_t *at = strip + row * W + (x >> 4);
    if (row >= 0) {
      add_light(at, c, f & 255);
      add_light(at + 1, c, f >> 8 & 255);
    }
    if (row < BAND - 1) {
      add_light(at + W, c, f >> 16 & 255);
      add_light(at + W + 1, c, f >> 24);
    }
  }
}
SAT_HOT void draw_big(const uint32_t *w, const uint32_t *end, uint16_t *strip, int y0) {
  for (; w < end; w++) {
    const uint32_t v = *w, x = v >> 6 & 8191, y = v >> 19;
    const int top = (int) (y >> 4) - 1 - y0, left = (int) (x >> 4) - 1;
    if (top <= -4 || top >= BAND || left < 0) continue;
    const uint32_t c = shades[v & 63];
    const uint8_t *f = big_kernel + ((y & 15) << 4 | (x & 15)) * 16;
    for (int j = 0; j < 4; j++, f += 4) {
      const int row = top + j;
      if ((unsigned) row >= (unsigned) BAND) continue;
      uint16_t *at = strip + row * W + left;
      for (int i = 0; i < 4; i++)
        if (f[i]) add_light(at + i, c, f[i]);
    }
  }
}
inline void build_shades() {
  const float crowd = VIEWS[opt.view].re < 60 ? 0.3f : 1;  // to scale, the low orbits lie on top of each other
  for (int k = 0; k < NKIND; k++) {
    const uint32_t c = GROUPS[k].colour;
    const float base = k == OTHER ? 0.72f : k == JUNK ? 0.66f : k == INTERNET ? 0.9f : 1.0f, near = k < FIRST_BIG ? crowd : 1;
    for (int l = 0; l < 8; l++) {
      const float f = base * near * (l == 0 ? 0.1f : 0.1f + 0.9f * powf(l / 7.0f, 1.3f));
      const uint16_t v = rgb((uint8_t) ((c >> 16) * f), (uint8_t) ((c >> 8 & 255) * (l < 4 ? f * 0.85f : f)), (uint8_t) ((c & 255) * f));
      shades[k << 3 | l] = (v | (uint32_t) v << 16) & SPREAD;
    }
  }
}
inline void build_kernels() {
  for (int y = 0; y < 16; y++)
    for (int x = 0; x < 16; x++) {
      uint32_t w = 0;  // the light of one and a half pixels, spread over four
      for (int i = 0; i < 4; i++) {
        const float v = (i & 1 ? x : 16 - x) * (i & 2 ? y : 16 - y) * (48 / 256.0f);
        w |= (uint32_t) std::min(32, (int) (v + 0.5f)) << i * 8;
      }
      small_kernel[y << 4 | x] = w;
      for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) {
          const float dx = i - 1 - x / 16.0f, dy = j - 1 - y / 16.0f, v = expf(-(dx * dx + dy * dy) * 0.95f) * 34;
          big_kernel[(y << 4 | x) * 16 + j * 4 + i] = v < 1.2f ? 0 : (uint8_t) std::min(32.0f, v);
        }
    }
}

// ---- the Earth ----------------------------------------------------------------------------------------------------------
inline uint16_t *back = nullptr;       // the picture under the dots, as the panel wants it
inline uint32_t *day_colour = nullptr;  // the palette: red and blue in one word's halves, green in the next word
inline uint16_t *arcs = nullptr, *secs = nullptr, *tilts = nullptr, *tilts_h = nullptr;
struct Light {                         // by the height of the Sun there, -1..1 in 256 steps
  uint8_t r, g, b, lamps;              // how much of the day's colour shows; how much of the cities' light
  uint8_t air, pad[3];                 // light in the air at the edge
};
inline Light *lights = nullptr;
inline uint8_t *rim = nullptr, *glint = nullptr;  // light of the air by how steeply we look; the Sun on the water
inline uint8_t *lamp_rgb = nullptr;    // colour of a city's light
static const int HALO = 13;            // rows of glow round the Earth
inline uint32_t turned = 0;            // how far the Earth has turned (sidereal)
inline bool coarse = false;            // every other pixel and row only, while it is being turned by hand
inline float glow_near[HALO * 8 + 8], glow_far[HALO * 8 + 8];  // by eighths of a pixel beyond the edge

inline float ramp(float a, float b, float x) {
  x = std::max(0.0f, std::min(1.0f, (x - a) / (b - a)));
  return x * x * (3 - 2 * x);
}
inline void build_earth_tables() {
  const uint8_t *p = satswarm_bin;
  for (int i = 0; i < 256; i++) day_colour[i * 2] = p[i * 3] | (uint32_t) p[i * 3 + 2] << 16, day_colour[i * 2 + 1] = p[i * 3 + 1];
  for (int i = 0; i <= 1024; i++) {
    const float t = i / 1024.0f;
    arcs[i] = (uint16_t) (atanf(t) / TAU * 65536 + 0.5f);      // angle with this tangent
    secs[i] = (uint16_t) (sqrtf(1 + t * t) * 32768 / 1.5f);    // and the length of its long side
    tilts[i] = (uint16_t) ((0.5f - asinf(t) / (TAU / 2)) * 65535);      // latitude as a share of the map, from its sine
    tilts_h[i] = (uint16_t) ((0.5f - acosf(t) / (TAU / 2)) * 65535);    // and from its cosine, for near the poles
  }
  for (int i = 0; i <= 256; i++) {
    const float m = (i - 128) / 128.0f, d = 0.30f + 0.80f * powf(std::max(0.0f, m), 0.75f);
    Light &l = lights[i];
    l.r = (uint8_t) std::min(255.0f, 255 * d * ramp(-0.09f, 0.16f, m));  // the last light is red
    l.g = (uint8_t) std::min(255.0f, 255 * d * ramp(-0.05f, 0.19f, m));
    l.b = (uint8_t) std::min(255.0f, 255 * d * ramp(-0.03f, 0.22f, m));
    l.lamps = (uint8_t) (255 * (1 - ramp(-0.14f, 0.08f, m)));
    l.air = (uint8_t) (255 * (0.05f + 0.95f * ramp(-0.22f, 0.5f, m)));
  }
  for (int i = 0; i < 256; i++) {
    rim[i] = (uint8_t) (255 * powf(1 - i / 255.0f, 2.6f));
    const float h = 0.88f + 0.12f * i / 255.0f;  // only the last steps to straight at the Sun
    glint[i] = (uint8_t) (74 * powf(h, 60));
    const float v = i / 255.0f;
    lamp_rgb[i * 3] = (uint8_t) (255 * powf(v, 0.9f)), lamp_rgb[i * 3 + 1] = (uint8_t) (192 * powf(v, 0.95f));
    lamp_rgb[i * 3 + 2] = (uint8_t) (108 * powf(v, 1.2f));
  }
}
struct Look {                          // one picture's worth of numbers for the rows
  int r2_out, re_q;                    // pixels; 16384 / radius
  int cl, sl, sun[3], half[3];         // 16384 = 1
  uint32_t lon;
  const uint8_t *map;
  int wide, high;
};
inline Look look;
inline void set_look() {
  Look &l = look;
  const View &v = VIEWS[opt.view];
  l.cl = (int) lroundf(cosf(cam_lat) * 16384), l.sl = (int) lroundf(sinf(cam_lat) * 16384);
  float h[3] = {sun_cam[0], sun_cam[1], sun_cam[2] + 1}, n = sqrtf(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]) + 1e-6f;
  for (int k = 0; k < 3; k++) l.sun[k] = sun14[k], l.half[k] = (int) lroundf(h[k] / n * 16384);
  l.lon = cam_lon - turned + 0x80000000u;  // the map starts at 180 degrees west
  l.wide = 1024 >> v.map, l.high = 512 >> v.map;
  size_t at = 768;
  for (int k = 0; k < v.map; k++) at += (size_t) (1024 >> k) * (512 >> k) * 2;
  l.map = satswarm_bin + at;
}
__attribute__((always_inline)) inline uint16_t dithered(int r, int g, int b, int x, int y) {
  static const uint8_t D[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  const int d = D[(y & 3) << 2 | (x & 3)];
  r += d >> 1, g += d >> 2, b += d >> 1;
  r = r > 255 ? 255 : r, g = g > 255 ? 255 : g, b = b > 255 ? 255 : b;
  const uint32_t c = (uint32_t) (r >> 3) << 11 | (uint32_t) (g >> 2) << 5 | (uint32_t) b >> 3;
  return (uint16_t) (c >> 8 | c << 8);
}
inline void build_glow() {
  for (int i = 0; i < HALO * 8 + 8; i++) {
    const float d = i / 8.0f;
    glow_near[i] = expf(-d * (re_px > 60 ? 0.34f : 0.8f)), glow_far[i] = 0.05f * expf(-d * 0.9f);
  }
}
// The glow just outside the Earth, d = pixels beyond its edge. Brightest on the side of the Sun.
inline void glow_at(float X, float Y, float d, int &r, int &g, int &b) {
  const float far = re_px + d, m = (X * sun_cam[0] + Y * sun_cam[1]) / far;
  const int k = std::min(HALO * 8 + 7, (int) (d * 8 + 0.5f));
  const float l = ramp(-0.5f, 0.9f, m) * glow_near[k] + glow_far[k];
  r = (int) (70 * l), g = (int) (140 * l), b = (int) (255 * l);
}
SAT_HOT int earth_row(int y, uint16_t *out) {  // gives back how far it reached to each side, -1 for not at all
  const Look &l = look;
  const int re = (int) re_px, q = (int) (16384 / re_px + 0.5f);
  const int dy = CY - y, Y = dy * q, rest = (1 << 28) - Y * Y;
  if (rest <= 0) return -1;
  int half = (int) sqrtf((float) (re * re - dy * dy));
  while (half > 0 && (half * q) * (half * q) >= rest) half--;
  const uint16_t *map = (const uint16_t *) l.map;
  const int wide_shift = l.wide == 1024 ? 6 : l.wide == 512 ? 7 : 8;
  const int step = coarse ? 2 : 1;
  int z = 1000;
  for (int i = -half; i <= half; i += step) {
    const int X = i * q, v = rest - X * X;
    z = (z + v / z) >> 1, z = (z + v / z) >> 1;      // a root, from its neighbour's
    if (i == -half) z = (z + v / z) >> 1, z = (z + v / z) >> 1;
    int mu = (X * l.sun[0] + Y * l.sun[1] + z * l.sun[2]) >> 14;
    const Light &li = lights[(mu + 16384 + 64) >> 7];
    const int T = (z * l.cl - Y * l.sl) >> 14, N = (Y * l.cl + z * l.sl) >> 14;
    // longitude: the angle of (X, T), from the smaller over the larger
    const int ax = X < 0 ? -X : X, at = T < 0 ? -T : T;
    const int lo = ax < at ? ax : at, hi = (ax < at ? at : ax) | 1, tan = (lo << 10) / hi;
    uint32_t turn = arcs[tan];
    if (ax > at) turn = 16384 - turn;
    if (T < 0) turn = 32768 - turn;
    if (X < 0) turn = 0 - turn;
    // latitude: from its sine, or near the poles, where that hardly changes, from its cosine
    uint32_t down;
    const int an = N < 0 ? -N : N;
    if (an < 12000) down = tilts[an >> 4];
    else {
      int h = (hi * (int) secs[tan] >> 15) * 3 >> 1;
      down = tilts_h[h > 16383 ? 1024 : h >> 4];
    }
    if (N < 0) down = 65535 - down;
    const uint32_t u = ((turn << 16) + l.lon) >> 16, col = u >> wide_shift, frac = (u << (11 - wide_shift) >> 6) & 31;
    const uint16_t *m = map + (down * l.high >> 16) * l.wide;
    const uint32_t a = m[col], b = m[(col + 1) & (l.wide - 1)];
    int r = 3, g = 5, bl = 13;                          // the night side is not quite black
    if (li.r | li.g) {
      const uint32_t *ca = day_colour + (a & 255) * 2, *cb = day_colour + (b & 255) * 2;
      const uint32_t rb = (ca[0] * (32 - frac) + cb[0] * frac) >> 5 & 0x00FF00FFu, gg = (ca[1] * (32 - frac) + cb[1] * frac) >> 5;
      r += (rb & 255) * li.r >> 8, g += gg * li.g >> 8, bl += (rb >> 16) * li.b >> 8;
      if ((a & 255) < SEAS) {
        const int shine = ((X * l.half[0] + Y * l.half[1] + z * l.half[2]) >> 14) - 14418;  // 0.88 of 16384
        if (shine > 0) {
          const int s = glint[shine * 133 >> 10 > 255 ? 255 : shine * 133 >> 10] * li.g >> 8;
          r += s, g += s, bl += s * 7 >> 3;
        }
      }
    }
    if (li.lamps) {
      const uint32_t n = ((a >> 8) * (32 - frac) + (b >> 8) * frac) >> 5;
      if (n) {
        const uint8_t *c = lamp_rgb + n * 3;
        r += c[0] * li.lamps >> 8, g += c[1] * li.lamps >> 8, bl += c[2] * li.lamps >> 8;
      }
      if ((a & 255) >= SEAS) r += li.lamps >> 5, g += li.lamps * 9 >> 8, bl += li.lamps >> 4;  // land, faintly
    }
    const int air = rim[z >> 6 > 255 ? 255 : z >> 6] * li.air >> 8;
    r += air * 70 >> 8, g += air * 138 >> 8, bl += air * 240 >> 8;
    out[CX + i] = out[CX + i + step - 1] = dithered(r, g, bl, i, y);
  }
  return half;
}
// The Earth's soft edge in a row, and the glow beyond it. `half` is how far the row's Earth reaches.
inline void paint_edge(int y, int half) {
  uint16_t *out = back + y * W;
  const int dy = CY - y, reach = (int) re_px + HALO;
  if (dy <= -reach || dy >= reach) return;
  const float top = re_px * re_px - dy * dy;
  const int inner = top > 0 ? (int) sqrtf(top) - 1 : -1, outer = (int) sqrtf((float) (reach * reach - dy * dy));
  for (int side = -1; side <= 1; side += 2) {
    const uint16_t edge = out[CX + side * std::max(0, half - 1)];
    for (int i = std::max(side > 0 ? 0 : 1, inner); i <= outer; i++) {
      const float d = sqrtf((float) (i * i + dy * dy)) - re_px, in = std::max(0.0f, std::min(1.0f, 0.5f - d));
      if (in >= 1) continue;
      int r, g, b;
      glow_at(side * i, dy, std::max(0.0f, d), r, g, b);
      uint16_t &p = out[CX + side * i];
      if (in > 0 && half >= 0) {  // the edge itself: part Earth, part glow
        int r1, g1, b1;
        unpack((uint16_t) bswap(i <= half ? p : edge), r1, g1, b1);
        r += (int) ((r1 - r) * in), g += (int) ((g1 - g) * in), b += (int) ((b1 - b) * in);
      }
      p = dithered(r, g, b, i, y);
    }
  }
}
// Rows of the picture under the dots.
inline void paint_back(int y0, int y1) {
  for (int y = y0; y < y1; y++) {
    if (!coarse || y + 1 == y1) {
      paint_edge(y, earth_row(y, back + y * W));
      continue;
    }
    const int longer = y < CY ? y + 1 : y, other = 2 * y + 1 - longer;  // one row for two
    const int half = earth_row(longer, back + longer * W);
    if (half >= 0) memcpy(back + other * W + CX - half, back + longer * W + CX - half, (2 * half + 1) * 2);
    paint_edge(longer, half), paint_edge(other, half);
    y++;
  }
}

// ---- lettering over the picture ----------------------------------------------------------------------------------------
// Two strips, top and bottom, a byte a pixel: colour number << 4 | strength. The main loop draws the spare one and hands
// it over. `ends` holds where each row's lettering starts and stops, left and right half apart, so the rest is skipped.
static const int TOP_H = 86, BOT_H = 104, BOT_Y = H - BOT_H, OROWS = TOP_H + BOT_H;
enum Ink { I_BLACK, I_WHITE, I_DIM, I_AMBER, I_GROUP };  // I_GROUP.. = the groups' colours
inline uint32_t inks[16];
inline uint8_t *overlay[2] = {}, *ov = nullptr;
struct Ends {
  int16_t a, b, c, d;
};
inline Ends *ends[2] = {};
inline std::atomic<int> ov_shown{0};
inline uint8_t *ov_row(int y) { return y < TOP_H ? ov + y * W : y >= BOT_Y ? ov + (TOP_H + y - BOT_Y) * W : nullptr; }
inline void ov_put(int x, int y, int ink, int a) {
  if (x < 0 || x >= W || y < 0 || y >= H || a <= 0) return;
  uint8_t *r = ov_row(y);
  if (!r) return;
  uint8_t &o = r[x];
  if (ink == I_BLACK) {
    if (o >> 4 == I_BLACK && (o & 15) < a) o = a;
  } else if (o >> 4 == I_BLACK || (o & 15) <= a) {
    o = ink << 4 | a;
  }
}
// Mixes a spread-out colour into a pixel as the panel keeps it, a = 0..32.
__attribute__((always_inline)) inline uint16_t over(uint16_t px_, uint32_t c, uint32_t a) {
  uint32_t p = bswap(px_);
  p = (p | p << 16) & SPREAD;
  p = (p + ((c - p) * a >> 5)) & SPREAD;
  p |= p >> 16;
  return (uint16_t) bswap(p & 0xFFFF);
}
SAT_HOT void letter_run(const uint8_t *src, uint16_t *out, int from, int to) {
  for (int k = from; k < to; k++) {
    const int v = src[k];
    if (v) out[k] = over(out[k], inks[v >> 4], ((v & 15) * 34 + 8) >> 4);
  }
}

enum Font { BIG, MID, SMALL };
inline const Glyph *font_of(Font f) { return f == BIG ? FONT_BIG : f == MID ? FONT_MID : FONT_SMALL; }
inline const uint8_t *bits_of(Font f) { return f == BIG ? BITS_BIG : f == MID ? BITS_MID : BITS_SMALL; }
inline int glyph_no(char c) {
  const char *p = strchr(CHARS, c);
  return p && c ? (int) (p - CHARS) : 0;
}
inline int width(const std::string &s, Font f) {
  int w = 0;
  for (char c : s) w += font_of(f)[glyph_no(c)].step;
  return w;
}
// Calls put(x, y, strength 1..15) for every inked pixel; y is the line the letters stand on.
template <class F> inline void letters(int x, int y, const std::string &s, Font f, F &&put) {
  for (char c : s) {
    const Glyph &g = font_of(f)[glyph_no(c)];
    const uint8_t *b = bits_of(f) + g.at;
    for (int j = 0; j < g.h; j++, b += (g.w + 1) / 2)
      for (int i = 0; i < g.w; i++) {
        int a = i & 1 ? b[i / 2] & 15 : b[i / 2] >> 4;
        if (a) put(x + g.x + i, y + g.y + j, a);
      }
    x += g.step;
  }
}
enum Side { LEFT, RIGHT, MIDDLE };
inline void say(int x, int y, const std::string &s, Font f, int ink, Side side = LEFT) {
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  letters(x, y, s, f, [](int i, int j, int a) {  // a dark edge first, so letters hold over dots
    for (int v = -2; v <= 2; v++)
      for (int u = -2; u <= 2; u++) ov_put(i + u, j + v, I_BLACK, a * (abs(u) + abs(v) > 2 ? 5 : 10) >> 4);
  });
  letters(x, y, s, f, [ink](int i, int j, int a) { ov_put(i, j, ink, a); });
}
inline void blob(int x, int y, float r, int ink) {
  for (int j = -7; j <= 7; j++)
    for (int i = -7; i <= 7; i++) {
      const float d = r + 0.5f - sqrtf((float) (i * i + j * j));
      if (d > 0) ov_put(x + i, y + j, ink, (int) (std::min(1.0f, d) * 15));
    }
}
inline void find_ends(Ends *e) {
  for (int r = 0; r < OROWS; r++) {
    const uint32_t *w = (const uint32_t *) (ov + r * W);
    int a = W / 8, b = 0, c = W / 4, d = 0;
    for (int i = 0; i < W / 8; i++)
      if (w[i]) a = std::min(a, i), b = i + 1;
    for (int i = W / 8; i < W / 4; i++)
      if (w[i]) c = std::min(c, i), d = i + 1;
    e[r] = {(int16_t) (a * 4), (int16_t) (b * 4), (int16_t) (c * 4), (int16_t) (d * 4)};
  }
}

// Names beside the landmarks: small stamps, drawn once, that move with them.
static const int STAMP_W = 104, STAMP_H = 20, NSTAMP = 3;
struct Stamp {
  uint8_t *ink;      // dark edge << 4 | letter
  int id, w, x, y;   // the satellite; where the stamp goes this frame, y < -50 when it doesn't
};
inline Stamp stamps[NSTAMP];
inline void make_stamp(Stamp &s, const std::string &name) {
  memset(s.ink, 0, STAMP_W * STAMP_H);
  s.w = std::min(STAMP_W, width(name, SMALL) + 5);
  auto at = [&](int x, int y) -> uint8_t * {
    return x >= 0 && y >= 0 && x < STAMP_W && y < STAMP_H ? s.ink + y * STAMP_W + x : nullptr;
  };
  letters(2, 16, name, SMALL, [&](int i, int j, int a) {
    for (int v = -2; v <= 2; v++)
      for (int u = -2; u <= 2; u++)
        if (uint8_t *p = at(i + u, j + v)) *p = std::max<int>(*p, (a * (abs(u) + abs(v) > 2 ? 5 : 10) >> 4) << 4);
  });
  letters(2, 16, name, SMALL, [&](int i, int j, int a) {
    if (uint8_t *p = at(i, j)) *p = (*p & 0xF0) | a;
  });
}

// ---- the chosen satellite --------------------------------------------------------------------------------------------------
inline char *name_pool = nullptr;
inline uint32_t *name_at = nullptr;        // 0 = not here yet
inline uint32_t name_end = 1;
static const uint32_t POOL = 420000;
struct Known {                             // satellites the screen shows by itself now and then
  int id;
  std::string note;
};
static const int NKNOWN = 24;
inline Known known[NKNOWN];
inline int nknown = 0;
inline int chosen = -1;
inline bool by_hand = false;
inline uint32_t chosen_ms = 0, tour_ms = 0;
inline int tour_at = 0;
inline float chosen_km = 0, chosen_speed = 0;
static const uint32_t CARD_MS = 60000, TOUR_CARD_MS = 22000, TOUR_GAP_MS = 50000;

inline std::string name_of(int id) {
  if (id < 0 || id >= norbit || !name_at[id]) return "";
  const char *p = name_pool + name_at[id];
  return p[0] == '~' ? std::string("STARLINK-") + (p + 1) : p;
}
inline std::string grouped(int v) {       // 17018 -> 17,018
  std::string s = std::to_string(v);
  for (int i = (int) s.size() - 3; i > 0; i -= 3) s.insert(i, ",");
  return s;
}

// ---- a frame ----------------------------------------------------------------------------------------------------------------
inline uint16_t *strips[2] = {};
inline int32_t tick = 0;
inline int fresh_at = 0, fresh_slow = 0, earth_at = 0;  // how far the rolling work has come
inline bool redo = true;                                // everything anew: another view, other groups, a jump in time
inline bool turning = false;                            // a finger has just turned the globe
inline std::atomic<int> next_piece{1 << 30};
static const int PIECE = 512, SLOW_PIECE = 24, CLOSED = 1 << 30;  // CLOSED: between jobs there is nothing to take
inline int pieces = 0, hot_pieces = 0;
enum Job { REFRESH, SPIN, FLY, SORT, BANDS, EARTH };
inline Job job = REFRESH;
inline uint32_t sort_at[2][NBANDS + 2];
inline int work_from = 0, work_to = 0;

inline void flush(int y, int rows, const uint16_t *strip) {
#ifdef ESP_PLATFORM
  panel->draw_pixels_at(0, y, W, rows, (const uint8_t *) strip, esphome::display::COLOR_BITNESS_565, true);
#else
  for (int i = 0; i < W * rows; i++) buf[y * W + i] = (uint16_t) bswap(strip[i]);
#endif
}
inline void draw_band(int b, uint16_t *strip) {
  const int y0 = b * BAND, reach = (int) re_px + HALO;
  memset(strip, 0, W * BAND * 2);
  for (int y = y0; y < y0 + BAND; y++) {  // only the Earth is fetched from PSRAM; round it the sky is black
    const int dy = y - CY, in = reach * reach - dy * dy;
    if (in <= 0) continue;
    const int half = std::min(CX, (int) sqrtf((float) in) + 2);
    memcpy(strip + (y - y0) * W + CX - half, back + y * W + CX - half, half * 4);
  }
  draw_small(sorted + band_at[b], sorted + band_at[b + 1], strip, y0);
  for (const Pile &p : piles) draw_big(p.big, p.big + p.nbig, strip, y0);
  for (const Stamp &s : stamps) {
    if (s.id < 0 || s.y + STAMP_H <= y0 || s.y >= y0 + BAND) continue;
    for (int j = std::max(0, y0 - s.y); j < std::min(STAMP_H, y0 + BAND - s.y); j++) {
      const uint8_t *in = s.ink + j * STAMP_W;
      uint16_t *out = strip + (s.y + j - y0) * W + s.x;
      for (int i = 0; i < s.w; i++)
        if (in[i]) {
          out[i] = over(out[i], 0, in[i] >> 4 << 1);
          if (in[i] & 15) out[i] = over(out[i], inks[I_WHITE], (in[i] & 15) * 2 + 2);
        }
    }
  }
  const int which = ov_shown;
  for (int y = y0; y < y0 + BAND; y++) {
    const int r = y < TOP_H ? y : y >= BOT_Y ? TOP_H + y - BOT_Y : -1;
    if (r < 0) continue;
    const Ends &e = ends[which][r];
    const uint8_t *src = overlay[which] + r * W;
    if (e.b > e.a) letter_run(src, strip + (y - y0) * W, e.a, e.b);
    if (e.d > e.c) letter_run(src, strip + (y - y0) * W, e.c, e.d);
  }
  flush(y0, BAND, strip);
}
// A job is cut into small pieces and each core takes the next one when it is ready: core 1 also runs the main loop, so
// it can't be counted on for half.
inline void do_share(int core) {
  Pile &p = piles[core];
  for (int i; (i = next_piece++) < pieces;) {
    if (job == REFRESH || job == SPIN) {
      if (i < hot_pieces && job == SPIN) spin_hot(hot + i * PIECE, hot + std::min(nhot, (i + 1) * PIECE));
      else if (i < hot_pieces) refresh_hot(i * PIECE, std::min(nhot, (i + 1) * PIECE), tick);
      else refresh_slow((i - hot_pieces) * SLOW_PIECE, std::min(nslow, (i - hot_pieces + 1) * SLOW_PIECE), tick);
    } else if (job == FLY) {
      if (i < hot_pieces) fly(hot + i * PIECE, hot + std::min(nhot, (i + 1) * PIECE), tick, p);
      else fly_slow((i - hot_pieces) * SLOW_PIECE, std::min(nslow, (i - hot_pieces + 1) * SLOW_PIECE), tick, p);
    } else if (job == SORT) {
      sort_dots(piles[i].dots, piles[i].dots + piles[i].n, sort_at[i], sorted);
    } else if (job == BANDS) {
      draw_band(i, strips[core]);
    } else {
      paint_back(work_from + i * 4, std::min(work_to, work_from + i * 4 + 4));
    }
  }
}
#ifdef ESP_PLATFORM
inline TaskHandle_t painter = nullptr, helper = nullptr;
inline std::atomic<int> helping{0};
inline void helper_task(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    helping = 1;
    do_share(1);
    helping = 0;
  }
}
#endif
inline void together(Job j) {
  job = j;
  hot_pieces = (nhot + PIECE - 1) / PIECE;
  pieces = j == SORT ? 2 : j == BANDS ? NBANDS : j == EARTH ? (work_to - work_from + 3) / 4
           : hot_pieces + (nslow + SLOW_PIECE - 1) / SLOW_PIECE;
  next_piece = 0;
#ifdef ESP_PLATFORM
  // If the main loop keeps the helper from starting, this core does it all, and a helper that comes late finds the door
  // closed or joins the next job. Only a piece it has in hand is waited for.
  xTaskNotifyGive(helper);
  do_share(0);
  next_piece = CLOSED;
  while (helping) taskYIELD();
#else
  do_share(0);
  next_piece = CLOSED;
#endif
}

inline void list_orbits(int from, int to) {  // which satellites are drawn, and how
  for (int i = from; i < to; i++) {
    const Orbit &o = orbits[i];
    if (!shown_kind(o.kind)) continue;
    if (o.e > 1310) {                        // 0.02
      if (nslow < MAXSLOW) slow[nslow].id = i, slow[nslow].kind = o.kind, nslow++;
    } else {
      hot_id[nhot++] = i;
    }
  }
}
inline void list_all() { nhot = nslow = 0, list_orbits(0, norbit), redo = true; }

inline void measure(const Plane &f, const Spot &o) {  // for the card
  chosen_km = o.r, chosen_speed = sqrtf(MU * std::max(0.0f, 2 / o.r - 1 / f.a));
}
// The chosen satellite's ring and orbit, the landmarks and their names.
inline void extras(bool fresh) {
  Pile &p = piles[0];
  for (Stamp &s : stamps) {
    s.y = -100;
    if (s.id < 0) continue;
    const Spot o = spot_of(s.id, tick);
    if (!o.seen) continue;
    const float x = CX + o.x, y = CY - o.y;
    if (x < 12 || x > W - 12 || y < 12 || y > H - 12) continue;
    for (int k = 0; k < 24; k++) {  // a landmark is a small bright spot
      const float a = k * (TAU / 8), r = k < 8 ? 0.6f : k < 16 ? 1.5f : 2.3f;
      add_dot(p, x + r * cosf(a), y + r * sinf(a), LANDMARK, o.lit ? (k < 16 ? 6 : 3) : (k < 16 ? 4 : 1));
    }
    if (VIEWS[opt.view].re < 60 || s.id == chosen) continue;
    s.x = x + 7 + s.w > W - 2 ? (int) x - 7 - s.w : (int) x + 7, s.y = std::max(0, std::min(H - STAMP_H, (int) y - 11));
  }
  if (chosen < 0 || chosen >= norbit) return;
  Plane f;
  plane_of(orbits[chosen], tick, f);
  const int kind = orbits[chosen].kind;
  const Spot o = spot_at(f, kepler(f.m0, f.e));
  measure(f, o);
  // The line of its orbit, a dot for every pixel. It hardly moves, so it is worked out about once a second.
  static uint32_t line[1000];
  static int nline = 0, of = -1, age = 0;
  if (of != chosen || ++age > 30 || fresh) {
    of = chosen, age = nline = 0;
    const int steps = std::max(200, std::min(1000, (int) (TAU * stretch(f.a) * re_px)));
    for (int k = 0; k < steps; k++) {
      const Spot s = spot_at(f, (uint32_t) (4294967295.0f / steps * k));
      const int x = (int) lroundf((CX + s.x) * 16), y = (int) lroundf((CY - s.y) * 16);
      if (s.seen && (unsigned) x < (W - 2) * 16 && (unsigned) y < (H - 1) * 16)
        line[nline++] = word_of(x, y, kind < FIRST_BIG || kind == LANDMARK ? kind : MARK, s.z < 0 ? 3 : 5);
    }
  }
  for (int k = 0; k < nline; k++) p.dots[p.n++] = line[k], count_dot(p, line[k]);
  if (!o.seen) return;
  for (int k = 0; k < 72; k++) {
    const float a = k * (TAU / 72);
    for (float r = 8; r < 10; r += 1) add_dot(p, CX + o.x + r * cosf(a), CY - o.y + r * sinf(a), MARK, 7);
  }
  for (int k = 0; k < 12; k++) add_dot(p, CX + o.x + cosf(k * (TAU / 12)), CY - o.y + sinf(k * (TAU / 12)), MARK, 5);
}

inline void advance(float dt) {
  const double now = now_s();
  const int speed = SPEEDS[opt.speed];
  if (sim_time <= 0 || speed == 1 || sim_time > now + AHEAD || sim_time < now - 5) {
    if (fabs(sim_time - now) > 30) redo = true;
    sim_time = now;
  } else {
    sim_time += (double) dt * speed;
  }
}
inline void paint(float dt) {
  advance(dt);
  if (sim_time <= 0) {  // no clock yet: lettering only
    memset(back, 0, W * H * 2);
    for (Pile &p : piles) p.n = p.nbig = 0;
    memset(band_at, 0, sizeof band_at);
    for (Stamp &s : stamps) s.y = -100;
    together(BANDS);
    redo = true;
    return;
  }
  tick = epoch ? tick_of(sim_time) : 0;
  turned = sidereal(sim_time);
  const bool full = redo || turning;
  if (full || fresh_at == 0) {
    float old[3][3];
    memcpy(old, cam, sizeof old);
    aim(sim_time);
    for (int i = 0; i < 3; i++)
      for (int j = 0; j < 3; j++)
        spin[i][j] = (int) lroundf((cam[i][0] * old[j][0] + cam[i][1] * old[j][1] + cam[i][2] * old[j][2]) * 16384);
  }
  set_look();
  if (full) {
    if (redo) memset(back, 0, W * H * 2), build_shades(), build_glow();
    together(redo ? REFRESH : SPIN);
    const int reach = (int) re_px + HALO;
    work_from = CY - reach + 1, work_to = CY + reach;
    coarse = !redo;
    together(EARTH);
    coarse = false;
    fresh_at = fresh_slow = 0, earth_at = work_from;
    redo = turning = false;
  } else {
    // some of the orbits and a few rows of the Earth each frame: all orbits in about six seconds, the Earth in one or two
    const int n = std::min(nhot - fresh_at, 128);
    refresh_hot(fresh_at, fresh_at + n, tick);
    fresh_at = fresh_at + n >= nhot ? 0 : fresh_at + n;
    const int m = std::min(nslow - fresh_slow, 8);
    refresh_slow(fresh_slow, fresh_slow + m, tick);
    fresh_slow = fresh_slow + m >= nslow ? 0 : fresh_slow + m;
  }
  for (Pile &p : piles) p.n = p.nbig = 0, memset(p.count, 0, sizeof p.count);
  together(FLY);
  extras(full);
  uint32_t at = 0;
  for (int b = 0; b < NBANDS; b++) {
    band_at[b] = at;
    sort_at[0][b] = at, at += piles[0].count[b];
    sort_at[1][b] = at, at += piles[1].count[b];
  }
  band_at[NBANDS] = at;
  together(SORT);
  if (!full) {
    const int reach = (int) re_px + HALO, rows = opt.speed == 3 ? 40 : opt.speed == 2 ? 20 : 10;
    if (earth_at < CY - reach + 1 || earth_at >= CY + reach) earth_at = CY - reach + 1;
    work_from = earth_at, work_to = std::min(CY + reach, earth_at + rows);
    together(EARTH);
    earth_at = work_to;
  }
  together(BANDS);
}

// ---- lettering -----------------------------------------------------------------------------------------------------------
inline bool letters_dirty = true;
inline std::string clock_text(double t, std::string &day) {
  static const char *MON[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
  const int64_t s = (int64_t) t + utc_offset;
  const int m = (int) (s / 60 % 1440);
  int z = (int) (s / 86400) + 719468;  // days to a date, after Howard Hinnant
  const int era = z / 146097, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
  day = std::string(MON[mp < 10 ? mp + 2 : mp - 10]) + " " + std::to_string(doy - (153 * mp + 2) / 5 + 1);
  char c[16];
  snprintf(c, sizeof c, "%d:%02d %s", (m / 60 + 11) % 12 + 1, m % 60, m < 720 ? "AM" : "PM");
  return c;
}
inline std::string length_text(float km) {
  return opt.metric ? grouped((int) lroundf(km)) + " KM" : grouped((int) lroundf(km * 0.621371f)) + " MILES";
}
inline std::string speed_text(float kms) {
  char c[24];
  if (opt.metric) {
    snprintf(c, sizeof c, "%.1f KM/S", kms);
    return c;
  }
  return grouped((int) lroundf(kms * 2236.936f / 100) * 100) + " MPH";
}
inline int in_use() { return norbit - counts[JUNK]; }
inline std::string age_text(bool menu_) {
  const double now = now_s();
  if (!fetched || now <= 0) return "";
  const int h = (int) std::max(0.0, (now - fetched) / 3600);
  const std::string a = h < 1 ? "UNDER 1 H" : h < 48 ? std::to_string(h) + " H" : std::to_string(h / 24) + " DAYS";
  return menu_ ? "ORBITS: " + source + ", " + a + " OLD" : h >= 48 ? "ORBITS " + a + " OLD" : "";
}
static const int CARD_DIM = 13;  // of 15
inline void draw_card() {
  const Orbit &o = orbits[chosen];
  const std::string n = name_of(chosen);
  std::string what = GROUPS[o.kind].name;
  for (int i = 0; i < nknown; i++)
    if (known[i].id == chosen) what = known[i].note;
  if (o.kind == JUNK) what = n[0] == 'F' ? "MISSILE TEST OF 2007" : "COLLISION OF 2009";
  for (int y = 0; y < BOT_H; y++) {  // dims the picture behind, more towards the bottom
    uint8_t *r = ov_row(BOT_Y + y);
    for (int x = 0; x < W; x++) r[x] = std::min(CARD_DIM, y / 2);
  }
  say(14, BOT_Y + 42, n.empty() ? "SATELLITE" : n, width(n, BIG) > 452 ? MID : BIG, I_WHITE);
  blob(20, BOT_Y + 61, 5, I_GROUP + o.kind);
  say(34, BOT_Y + 67, what, SMALL, I_DIM);
  if (o.year != 255) say(466, BOT_Y + 67, "LAUNCHED " + std::to_string(1957 + o.year), SMALL, I_DIM, RIGHT);
}
static const int CARD_LOW = BOT_Y + 74;  // below this, the line that changes all the time
// The lettering has three pieces: top left, top right and bottom, where a card's last line is a fourth. `still` keeps them, and only a piece that reads
// differently is drawn again, as the letters' dark edges take a while.
inline uint8_t *still = nullptr;
inline std::string was[4];
inline bool changed(int piece, const std::string &now, int x0, int y0, int x1, int y1) {
  if (was[piece] == now) return false;
  was[piece] = now;
  for (int y = y0; y < y1; y++) memset(ov_row(y) + x0, 0, x1 - x0);
  return true;
}
inline void draw_lettering() {
  const View &v = VIEWS[opt.view];
  const double now = now_s();
  bool any = false;
  ov = still;
  std::string day, time_;
  if (sim_time > 0) {
    time_ = clock_text(sim_time, day);
    const int h = (int) ((sim_time - now) / 3600);
    if (h > 0) day += ", " + std::to_string(h) + " H AHEAD";
  }
  if (changed(0, time_ + day + SPEED_NAMES[opt.speed], 0, 0, 232, TOP_H) && !day.empty()) {
    say(12, 30, time_, MID, I_WHITE);
    say(12, 52, day, SMALL, I_DIM);
    say(12, 73, std::string(SPEED_NAMES[opt.speed]) + (opt.speed ? " SPEED" : ""), SMALL, I_DIM);
    any = true;
  }
  const std::string total = norbit ? grouped(in_use()) + " SATELLITES" : "", old = norbit ? age_text(false) : "";
  if (changed(1, v.name + total + old, 232, 0, W, TOP_H)) {
    say(W - 12, 30, v.name, MID, I_WHITE, RIGHT);
    say(W - 12, 52, total, SMALL, I_DIM, RIGHT);
    if (!old.empty()) say(W - 12, 73, old, SMALL, I_AMBER, RIGHT);
    else if (v.squeeze && norbit) say(W - 12, 73, v.note, SMALL, I_DIM, RIGHT);
    any = true;
  }
  const bool card = chosen >= 0 && chosen < norbit;
  std::string low;
  if (card) low = std::to_string(chosen) + name_of(chosen);
  else if (norbit) low = total + std::to_string(opt.kinds) + "/" + std::to_string(counts[STARLINK]) + "/" + std::to_string(counts[JUNK]);
  else low = status == "NO DATA" ? "NO DATA" : pc_time > 0 ? "LOADING ORBITS" : "WAITING FOR PC";
  if (changed(2, low, 0, BOT_Y, W, H)) {
    any = true;
    was[3] = "";
    if (card) {
      draw_card();
    } else if (norbit) {
      static const uint8_t LEFT_[3] = {STARLINK, INTERNET, OTHER}, RIGHT_[3] = {GEO, NAV, JUNK};
      for (int i = 0; i < 3; i++) {
        const int y = H - 54 + i * 21, l = LEFT_[i], r = RIGHT_[i];
        if (shown_kind(l)) {
          blob(18, y - 6, 4, I_GROUP + l);
          say(30, y, std::string(GROUPS[l].name) + " " + grouped(counts[l]), SMALL, I_WHITE);
        }
        if (shown_kind(r)) {
          blob(W - 18, y - 6, 4, I_GROUP + r);
          say(W - 30, y, std::string(GROUPS[r].name) + " " + grouped(counts[r]), SMALL, I_WHITE, RIGHT);
        }
      }
    } else {
      say(CX, H - 22, low, MID, low[0] == 'N' ? I_AMBER : I_WHITE, MIDDLE);
    }
  }
  if (card) {
    const std::string up = length_text(chosen_km - RE_KM) + " UP", fast = speed_text(chosen_speed);
    if (changed(3, up + fast, 0, CARD_LOW, W, H)) {
      for (int y = CARD_LOW; y < H; y++) memset(ov_row(y), CARD_DIM, W);
      say(14, BOT_Y + 92, up, SMALL, I_WHITE);
      say(466, BOT_Y + 92, fast, SMALL, I_WHITE, RIGHT);
      any = true;
    }
  }
  if (!any) return;
  const int to = 1 - ov_shown;
  ov = overlay[to];
  memcpy(ov, still, OROWS * W);
  find_ends(ends[to]);
  ov_shown = to;
}

// ---- menu ---------------------------------------------------------------------------------------------------------------
inline bool menu = false, menu_dirty = false;
inline uint32_t menu_ms = 0;
inline void menu_text(int x, int y, const std::string &s, Font f, uint16_t c, Side side = LEFT) {
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  letters(x, y, s, f, [c](int i, int j, int a) { put(i, j, mix(get(i, j), c, a / 15.0f)); });
}
struct Box {
  int x, y, w, h;
  bool hit(int px_, int py) const { return px_ >= x && px_ < x + w && py >= y && py < y + h; }
};
static const uint8_t MENU_KINDS[6] = {STARLINK, INTERNET, OTHER, GEO, NAV, JUNK};
inline Box view_box(int i) { return {14 + i % 2 * 229, 30 + i / 2 * 47, 223, 42}; }
inline Box speed_box(int i) { return {14 + i * 114, 150, 110, 42}; }
inline Box kind_box(int i) { return {14 + i % 2 * 229, 222 + i / 2 * 43, 223, 38}; }
inline Box cut_box(int i) { return {14 + i * 77, 378, 74, 42}; }
inline Box tour_box(int i) { return {256 + i * 52, 378, 49, 42}; }
inline Box unit_box(int i) { return {371 + i * 48, 378, 46, 42}; }
inline void draw_menu() {
  fill(hex(0x070910));
  const uint16_t white = hex(0xFFFFFF), grey = hex(0x98A2B4), cell = hex(0x161B29), on = hex(0x2C3A5C), pale = hex(0xC4CAD8);
  auto button = [&](Box b, const char *s, bool lit) {
    rect(b.x, b.y, b.w, b.h, lit ? on : cell);
    if (lit) rect(b.x, b.y, 4, b.h, hex(0x5FD0FF));
    menu_text(b.x + b.w / 2 + 1, b.y + b.h / 2 + 6, s, SMALL, lit ? white : pale, MIDDLE);
  };
  menu_text(14, 22, "VIEW", SMALL, grey);
  for (int i = 0; i < NVIEW; i++) button(view_box(i), VIEWS[i].name, i == opt.view);
  menu_text(14, 142, "SPEED", SMALL, grey);
  for (int i = 0; i < NSPEED; i++) button(speed_box(i), SPEED_NAMES[i], i == opt.speed);
  menu_text(14, 214, "SHOW", SMALL, grey);
  for (int i = 0; i < 6; i++) {
    const Box b = kind_box(i);
    const int k = MENU_KINDS[i];
    const bool lit = shown_kind(k);
    rect(b.x, b.y, b.w, b.h, lit ? on : cell);
    disc(b.x + 16, b.y + b.h / 2, 5, lit ? hex(GROUPS[k].colour) : hex(0x3A4257));
    menu_text(b.x + 30, b.y + b.h / 2 + 6, GROUPS[k].name, SMALL, lit ? white : hex(0x78829A));
  }
  menu_text(14, 370, "CHANGE VIEW", SMALL, grey);
  for (int i = 0; i < NCUT; i++) button(cut_box(i), CUT_NAMES[i], i == opt.cut);
  menu_text(256, 370, "TOUR", SMALL, grey);
  for (int i = 0; i < 2; i++) button(tour_box(i), i ? "ON" : "OFF", i == opt.tour);
  menu_text(371, 370, "UNITS", SMALL, grey);
  for (int i = 0; i < 2; i++) button(unit_box(i), i ? "KM" : "MI", i == opt.metric);
  menu_text(14, 454, norbit ? age_text(true) : status == "NO DATA" ? "NO DATA" : "NO ORBITS YET", SMALL, grey);
}

// ---- touch and the two loops ------------------------------------------------------------------------------------------------
inline volatile bool ui_wants = false;
#ifdef ESP_PLATFORM
inline SemaphoreHandle_t mtx = nullptr;
struct Lock {
  Lock() {
    ui_wants = true;
    xSemaphoreTake(mtx, portMAX_DELAY);
  }
  ~Lock() {
    xSemaphoreGive(mtx);
    ui_wants = false;
  }
};
#else
struct Lock {
  Lock() {}
};
#endif
inline uint32_t view_ms = 0;
inline void show_view(int v) {
  Lock lock;
  opt.view = (uint8_t) ((v + NVIEW) % NVIEW);
  yaw = pitch = 0, redo = letters_dirty = true;
  view_ms = esphome::millis();
  if (!by_hand) chosen = -1;
}
inline void choose(int id, bool hand) {
  Lock lock;
  chosen = id, by_hand = hand, letters_dirty = true;
  chosen_ms = tour_ms = esphome::millis();
  if (id < 0) return;
  Plane f;
  plane_of(orbits[id], tick, f);
  measure(f, spot_at(f, kepler(f.m0, f.e)));
}
inline void set_speed(int s) {
  Lock lock;
  if (s < 0 || s >= NSPEED) return;
  opt.speed = (uint8_t) s, letters_dirty = true;
}
inline void open_menu(bool open) {
  Lock lock;
  menu = menu_dirty = open;
  menu_ms = esphome::millis();
  redo = letters_dirty = true;
}
// The satellite nearest to a touch, the large dots first. -1 when none is near.
inline int nearest(int x, int y) {
  Lock lock;
  int best = -1;
  float least = 20;
  auto weigh = [&](int id, int kind, float sx, float sy) {
    const float d = hypotf(sx - x, sy - y) - (kind == LANDMARK ? 14 : kind >= FIRST_BIG ? 8 : 0);
    if (d < least) least = d, best = id;
  };
  Pile &p = piles[0];
  for (int i = 0; i < nhot; i++) {
    p.n = p.nbig = 0;
    fly(hot + i, hot + i + 1, tick, p);
    if (p.n + p.nbig == 0) continue;
    const uint32_t w = p.n ? p.dots[0] : p.big[0];
    weigh(hot_id[i], w >> 3 & 7, (w >> 6 & 8191) / 16.0f, (w >> 19) / 16.0f);
  }
  for (int i = 0; i < nslow; i++) {
    const Spot o = spot_of(slow[i].id, tick);
    if (o.seen) weigh(slow[i].id, slow[i].kind, CX + o.x, CY - o.y);
  }
  p.n = p.nbig = 0;
  return best;
}
inline void menu_tap(int x, int y) {
  menu_ms = esphome::millis();
  menu_dirty = true;
  for (int i = 0; i < NVIEW; i++)
    if (view_box(i).hit(x, y)) {
      show_view(i), save();
      return open_menu(false);
    }
  for (int i = 0; i < NSPEED; i++)
    if (speed_box(i).hit(x, y)) return set_speed(i), save();
  for (int i = 0; i < 6; i++)
    if (kind_box(i).hit(x, y)) {
      Lock lock;
      opt.kinds ^= 1 << MENU_KINDS[i];
      if (chosen >= 0 && !shown_kind(orbits[chosen].kind)) chosen = -1;
      list_all();
      return save();
    }
  for (int i = 0; i < NCUT; i++)
    if (cut_box(i).hit(x, y)) return opt.cut = i, view_ms = esphome::millis(), save();
  for (int i = 0; i < 2; i++) {
    if (tour_box(i).hit(x, y)) return opt.tour = i, save();
    if (unit_box(i).hit(x, y)) return opt.metric = i, save();
  }
  open_menu(false);
}
inline int drag_x = 0, drag_y = 0;
inline bool dragging = false;
inline void handle_touch() {
  if (!menu && pressing()) {
    const int dx = px::touch.x - px::touch.down_x, dy = px::touch.y - px::touch.down_y;
    // a quick flick is a swipe; a finger that stays on the glass turns the globe
    if (!dragging && !px::touch.held_fired && abs(dx) + abs(dy) > 14 && esphome::millis() - px::touch.down_ms > 260) {
      dragging = true, drag_x = px::touch.x, drag_y = px::touch.y;
    }
    if (dragging && (drag_x != px::touch.x || drag_y != px::touch.y)) {
      Lock lock;
      const float by = 57.3f / std::max(60.0f, re_px);
      yaw -= (px::touch.x - drag_x) * by, pitch += (px::touch.y - drag_y) * by;
      const float lat = VIEWS[opt.view].lat;
      pitch = std::max(-90 - lat, std::min(90 - lat, pitch));
      drag_x = px::touch.x, drag_y = px::touch.y, turning = true;
      view_ms = esphome::millis();
    }
    if (dragging) return;
  }
  if (dragging) {
    Lock lock;
    dragging = turning = false, redo = true, pending = NONE;  // once more in full
    return;
  }
  const Event e = poll();
  if (e == NONE) return;
  if (menu) {
    if (e == TAP) menu_tap(event_x, event_y);
    else if (e != HOLD) open_menu(false);
    return;
  }
  if (e == HOLD) open_menu(true);
  else if (e == SWIPE_LEFT) show_view(opt.view + 1), save();
  else if (e == SWIPE_RIGHT) show_view(opt.view - 1), save();
  else if (e == SWIPE_UP) set_speed(opt.speed + 1), save();
  else if (e == SWIPE_DOWN) set_speed(opt.speed - 1), save();
  else {
    const bool card = chosen >= 0;
    if (card && event_y >= BOT_Y) return choose(-1, false);
    const int id = norbit ? nearest(event_x, event_y) : -1;
    if (id >= 0) choose(id, true);
    else if (card) choose(-1, false);
    else show_view(opt.view + 1), save();
  }
}

// Cards come and go by themselves, and so do views, unless someone has chosen something.
inline void look_around(uint32_t now) {
  if (chosen >= 0 && now - chosen_ms > (by_hand ? CARD_MS : TOUR_CARD_MS)) choose(-1, false);
  if (opt.cut && chosen < 0 && !dragging && now - view_ms > CUT_MIN[opt.cut] * 60000u) show_view(opt.view + 1);
  if (!opt.tour || !nknown || chosen >= 0 || dragging || now - tour_ms < TOUR_GAP_MS) return;
  for (int n = 0; n < nknown; n++) {
    const int id = known[tour_at].id;
    tour_at = (tour_at + 1) % nknown;
    if (id >= norbit || !shown_kind(orbits[id].kind)) continue;
    const float out = stretch(orbits[id].a) * VIEWS[opt.view].re;  // only what this view has room for
    if (out > 236 || (VIEWS[opt.view].re < 60 && out < 60) || !spot_of(id, tick).seen) continue;
    if (!spot_of(id, tick + SPEEDS[opt.speed] * 10 * TICKS).seen) continue;  // nor one about to go behind the Earth
    return choose(id, false);
  }
  tour_ms = now;
}

inline uint32_t frames = 0, paint_us = 0;
#ifdef ESP_PLATFORM
static const uint32_t FRAME_US = 33000;  // 30 frames a second at most
inline void paint_task(void *) {
  uint32_t last = esphome::micros(), rested = last;
  for (;;) {
    const uint32_t now = esphome::micros();
    if (ui_wants || menu || now - last < FRAME_US) {
      vTaskDelay(1);
      rested = esphome::micros();
      if (menu) last = rested;
      continue;
    }
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (!menu) {
      paint(std::min(0.1f, (now - last) * 1e-6f));
      frames++;
      paint_us = (paint_us * 7 + (esphome::micros() - now)) / 8;
    }
    xSemaphoreGive(mtx);
    last = now;
    if (esphome::micros() - rested > 200000) vTaskDelay(1), rested = esphome::micros();
  }
}
#endif

// ---- data from the PC ------------------------------------------------------------------------------------------------------
inline int unbase64(const char *p, size_t n, uint8_t *out, int room) {
  uint32_t acc = 0;
  int bits = 0, k = 0;
  for (size_t i = 0; i < n && k < room; i++) {
    const char c = p[i];
    const int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
                  : c == '+' ? 62 : c == '/' ? 63 : -1;
    if (v < 0) break;
    acc = acc << 6 | v, bits += 6;
    if (bits >= 8) bits -= 8, out[k++] = acc >> bits & 255;
  }
  return k;
}
inline int set_id = -1;
inline double set_days = 0;  // from `epoch` to the time of the set now coming in
inline void take_orbit(const uint8_t *b, Orbit &o) {
  auto u16 = [](const uint8_t *p) { return (uint16_t) (p[0] | p[1] << 8); };
  const uint32_t m24 = b[6] | b[7] << 8 | (uint32_t) b[8] << 16, n24 = b[9] | b[10] << 8 | (uint32_t) b[11] << 16;
  const double n = n24 * (20.0 / 16777216.0);  // turns a day
  o.inc = u16(b), o.node = u16(b + 2), o.arg = u16(b + 4), o.e = u16(b + 12);
  o.kind = std::min<int>(b[14], LANDMARK), o.year = b[15];
  o.n = (uint64_t) (n / TICKS_DAY * 18446744073709551616.0);
  const float w = (float) n * TAU / 86400;     // radians a second
  o.a = cbrtf(MU / (w * w));
  const double m = m24 / 16777216.0 - n * set_days;  // everything is kept for the same moment, `epoch`
  o.m0 = (uint32_t) ((m - floor(m)) * 4294967295.0);
  if (set_days != 0) {
    const float e = o.e / 65536.0f, p = RE_KM / (o.a * (1 - e * e)), i = o.inc * (TAU / 131072);
    const float back_ = 1.5f * 1.08262668e-3f * p * p * (float) (n * set_days) * 65536;
    o.node += (uint16_t) (int32_t) lroundf(back_ * cosf(i));
    o.arg -= (uint16_t) (int32_t) lroundf(back_ * (2 - 2.5f * sinf(i) * sinf(i)));
  }
}
inline void take_set(int id, int n, uint32_t t) {
  set_id = id, coming = std::max(0, std::min(MAXN, n));
  if (!epoch) epoch = t;
  set_days = ((double) t - epoch) / 86400;
  chosen = -1, nknown = 0;
  memset(name_at, 0, MAXN * 4), name_end = 1;
  for (Stamp &s : stamps) s.id = -1;
}
inline void count_kinds() {
  static int done = 0;
  if (done > norbit || norbit == coming) done = 0;  // a new set; or it is whole, and everything is counted once more
  if (!done) memset(counts, 0, sizeof counts);
  for (; done < norbit; done++) counts[orbits[done].kind]++;
}
inline void take_orbits(int from, const char *text, size_t len) {
  static uint8_t raw[16 * 64];
  if (from < 0 || from > norbit || from >= coming) return;
  const bool more = from == norbit;            // the first set: show them as they come
  int k = from;
  for (size_t at = 0; at < len && k < coming;) {  // 48 bytes of text are 36 bytes; 1024 bytes are 64 orbits
    const size_t part = std::min<size_t>(len - at, 1024);
    const int got = unbase64(text + at, part, raw, sizeof raw) / 16;
    for (int i = 0; i < got && k < coming; i++) take_orbit(raw + i * 16, orbits[k++]);
    at += part;
    if (!got) break;
  }
  if (more && k > norbit) {
    Lock lock;
    const int hot0 = nhot, slow0 = nslow;
    norbit = k;
    list_orbits(from, k);
    if (sim_time > 0) tick = tick_of(sim_time), refresh_hot(hot0, nhot, tick), refresh_slow(slow0, nslow, tick);
  }
}
inline void take_names(int from, const char *p, const char *end) {
  for (int i = from; i >= 0 && i < MAXN && p < end; i++) {
    const char *q = (const char *) memchr(p, '|', end - p);
    if (!q) q = end;
    const uint32_t n = q - p;
    if (name_end + n + 1 >= POOL) return;
    memcpy(name_pool + name_end, p, n), name_pool[name_end + n] = 0;
    name_at[i] = name_end, name_end += n + 1;
    p = q + 1;
  }
}
inline void update(const std::string &data) {
  for (size_t p = 0; p < data.size();) {
    size_t end = data.find('\n', p);
    if (end == std::string::npos) end = data.size();
    const char *line = data.c_str() + p, *stop = data.c_str() + end;
    const size_t len = end - p;
    p = end + 1;
    if (len < 3 || line[1] != '\t') continue;
    char *q;
    const char kind = line[0];
    if (kind == 't') {
      const double t = strtod(line + 2, &q);
      if (t < 1.6e9) continue;
      pc_time = t, pc_ms = esphome::millis(), utc_offset = *q == '\t' ? atoi(q + 1) : 0;
      continue;
    }
    if (kind == 'i') {
      std::string f[4];
      const int n = split(data.substr(line - data.c_str(), len), f, 4);
      if (n < 4) continue;
      status = f[1], fetched = strtoul(f[2].c_str(), nullptr, 10), source = f[3];
      letters_dirty = true;
      continue;
    }
    const int id = strtol(line + 2, &q, 10);
    const int first = q < stop && *q == '\t' ? strtol(q + 1, &q, 10) : 0;
    if (kind == 's') {
      const uint32_t t = q < stop && *q == '\t' ? strtoul(q + 1, nullptr, 10) : 0;
      if (!t || first <= 0) continue;
      Lock lock;
      take_set(id, first, t);
      letters_dirty = true;
      continue;
    }
    if (id != set_id) continue;
    if (kind == 'o' && *q == '\t') {
      take_orbits(first, q + 1, stop - q - 1);
    } else if (kind == 'n' && *q == '\t') {
      take_names(first, q + 1, stop);
    } else if (kind == 'e') {
      Lock lock;
      norbit = std::min(norbit, coming);
      list_all();
      int n = 0;
      for (int i = 0; i < norbit && n < NSTAMP; i++)
        if (orbits[i].kind == LANDMARK) stamps[n++].id = i;
      letters_dirty = true;
    } else if (kind == 'h') {
      Lock lock;
      nknown = 0;
      const char *c = line + 2;
      while (c < stop && *c != '\t') c++;
      while (c < stop && nknown < NKNOWN) {
        const int who = strtol(c + 1, &q, 10);
        const char *note = q + 1, *bar = (const char *) memchr(note, '|', stop > note ? stop - note : 0);
        if (!bar) bar = stop;
        if (*q != '=' || who < 0 || who >= norbit || bar < note) break;
        known[nknown++] = {who, std::string(note, bar - note)};
        c = bar;
      }
      for (Stamp &s : stamps)
        if (s.id >= 0) make_stamp(s, name_of(s.id));
      tour_at = 0;
    } else {
      continue;
    }
    if (kind != 'n') count_kinds();
    letters_dirty = letters_dirty || kind != 'o';  // while orbits come in, the lettering follows once a second
  }
}

inline std::string report() {
  return "view " + std::to_string(opt.view) + " speed " + std::to_string(opt.speed) + " orbits " + std::to_string(norbit) +
         " drawn " + std::to_string(nhot) + "+" + std::to_string(nslow) + " kinds " + std::to_string(opt.kinds) + " menu " +
         std::to_string(menu) + " chosen " + (chosen < 0 ? "-" : name_of(chosen)) + " known " + std::to_string(nknown) +
         " dots " + std::to_string(band_at[NBANDS]);
}

inline void frame() {
  handle_touch();
  const uint32_t now = esphome::millis();
  if (menu) {
    if (now - menu_ms > 60000) return open_menu(false);
    if (menu_dirty) {
      menu_dirty = false;
      draw_menu();
#ifdef ESP_PLATFORM
      for (int y = 0; y < H; y += BAND) {  // the painter rests while the menu is up, so its strip is free
        for (int i = 0; i < W * BAND; i++) strips[0][i] = (uint16_t) bswap(buf[y * W + i]);
        flush(y, BAND, strips[0]);
      }
#endif
    }
    return;
  }
  look_around(now);
  static uint32_t drawn_ms = 0;
  if (letters_dirty || now - drawn_ms >= 1000) {
    letters_dirty = false, drawn_ms = now;
    draw_lettering();
  }
#ifndef ESP_PLATFORM
  static uint32_t last = now;
  paint(std::min(0.1f, (now - last) * 1e-3f));
  last = now;
  frames++;
#else
  static uint32_t rate_ms = 0, f0 = 0;
  if (now - rate_ms >= 20000) {
    ESP_LOGI("satswarm", "%s, %s: %.1f frames/s, %.1f ms each, %d orbits, %u dots, internal free %u, PSRAM free %u KB",
             VIEWS[opt.view].name, SPEED_NAMES[opt.speed], (frames - f0) * 1000.0f / (now - rate_ms), paint_us / 1000.0f,
             nhot + nslow, (unsigned) band_at[NBANDS], (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned) (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    rate_ms = now, f0 = frames;
  }
#endif
}

inline void init() {
  // Most-used first: whatever doesn't fit in internal RAM lands in PSRAM.
  for (uint16_t *&s : strips) s = (uint16_t *) fast_alloc(W * BAND * 2);
  sines = (uint32_t *) fast_alloc(1024 * 4);
  shades = (uint32_t *) fast_alloc(NKIND * 8 * 4);
  small_kernel = (uint32_t *) fast_alloc(256 * 4), big_kernel = (uint8_t *) fast_alloc(256 * 16);
  lights = (Light *) fast_alloc(257 * sizeof(Light));
  day_colour = (uint32_t *) fast_alloc(256 * 8);
  arcs = (uint16_t *) fast_alloc(1025 * 2), secs = (uint16_t *) fast_alloc(1025 * 2);
  tilts = (uint16_t *) fast_alloc(1025 * 2), tilts_h = (uint16_t *) fast_alloc(1025 * 2);
  rim = (uint8_t *) fast_alloc(256), glint = (uint8_t *) fast_alloc(256), lamp_rgb = (uint8_t *) fast_alloc(768);
  const size_t room = MAXN + MAXEXTRA;
  for (Pile &p : piles) p.big = (uint32_t *) fast_alloc(MAXBIG * 4);
  // in PSRAM: half the orbits each, and room for the extras, which the first core adds
  piles[0].dots = (uint32_t *) slow_alloc(room * 4), piles[1].dots = (uint32_t *) slow_alloc(room * 4);
  sorted = (uint32_t *) slow_alloc((room + room / 8) * 4);
  if (!buf) buf = (uint16_t *) slow_alloc(W * H * 2);  // the menu is drawn here
  back = (uint16_t *) slow_alloc(W * H * 2);
  orbits = (Orbit *) slow_alloc(MAXN * sizeof(Orbit));
  hot = (Hot *) slow_alloc(MAXN * sizeof(Hot));
  hot_id = (uint16_t *) slow_alloc(MAXN * 2);
  slow = (Slow *) slow_alloc(MAXSLOW * sizeof(Slow));
  name_pool = (char *) slow_alloc(POOL);
  name_at = (uint32_t *) slow_alloc(MAXN * 4);
  still = (uint8_t *) slow_alloc(OROWS * W);
  for (int k = 0; k < 2; k++) overlay[k] = (uint8_t *) slow_alloc(OROWS * W), ends[k] = (Ends *) slow_alloc(OROWS * sizeof(Ends));
  for (Stamp &s : stamps) s.ink = (uint8_t *) slow_alloc(STAMP_W * STAMP_H), s.id = -1, s.y = -100;
  for (int i = 0; i < 1024; i++) {
    const double a = (i + 0.5) / 1024 * 6.283185307179586;
    sines[i] = ((uint32_t) (int32_t) lround(sin(a) * 32767) & 0xFFFF) | (uint32_t) (int32_t) lround(cos(a) * 32767) << 16;
  }
  static const uint32_t COLOURS[I_GROUP] = {0x000000, 0xFFFFFF, 0xB4BED0, 0xFFB547};
  auto wide = [](uint16_t c) { return (c | (uint32_t) c << 16) & SPREAD; };
  for (int i = 0; i < I_GROUP; i++) inks[i] = wide(hex(COLOURS[i]));
  for (int i = 0; i < NKIND; i++) inks[I_GROUP + i] = wide(hex(GROUPS[i].colour));
  build_kernels();
  build_earth_tables();
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save v{};
  if (pref.load(&v) && v.magic == MAGIC) {
    opt = v;
    opt.view %= NVIEW, opt.speed %= NSPEED, opt.cut %= NCUT, opt.tour &= 1, opt.metric &= 1;
  }
  view_ms = tour_ms = esphome::millis();
#ifdef ESP_PLATFORM
  mtx = xSemaphoreCreateMutex();
  // The helper first, as the painter calls it at once. It has the main loop's own priority, so the two take turns on
  // core 1: above it, touch and the data from the PC would wait for seconds.
  xTaskCreatePinnedToCore(helper_task, "satswarm2", 4096, nullptr, 1, &helper, 1);
  xTaskCreatePinnedToCore(paint_task, "satswarm", 6144, nullptr, 1, &painter, 0);
#endif
}

}  // namespace satswarm
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
