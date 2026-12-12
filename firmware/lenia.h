// Lenia Creatures: Bert Wang-Chak Chan's Lenia (a continuous Game of Life) running on the ESP32 itself.
// Four modes, picked from a page that opens on hold:
//   GALLERY  one creature at a time on a 128 x 128 torus, with its name and parameters.
//   EVOLVE   four arenas side by side, each holding one variant. A variant that fades away, bursts to fill its
//            arena or stops moving is replaced by a mutated copy of a survivor (older survivors are picked more
//            often). Now and then a storm of noise hits one arena. Every variant is named after its species,
//            lineage letter and number (ORBIUM A-12); the longest-lived are ranked on the second page.
//   SOUP     random noise under one species' rule, which sometimes condenses into creatures.
//   SCHOOL   several copies of one glider let loose together; they collide, merge and die.
// Touch: tap = reseed (in EVOLVE: the card of the tapped variant), swipe left / right = previous / next species
// (in EVOLVE: arenas / ranking), swipe up / down = faster / slower, hold = the mode page with the colour maps.
// The mode, colours, species and the evolved variants are kept across restarts.
//
// The world is float32 and stepped with a 2-D FFT: the ring kernel is convolved in the frequency domain (two real
// rows packed into one complex FFT, half the columns), with growth applied in the same pass. The cost does not
// depend on the kernel radius. A 128 x 128 step takes about 0.3 ms on a desktop core; see the PC tests.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "esphome/core/preferences.h"
#include "lenia_seeds.h"
#ifdef ESP_PLATFORM
#include "esphome/core/log.h"
#endif
#include <cmath>
#include <cstdio>

// Speed on the ESP32: ESPHome builds with -Os and runs code from flash through a cache shared with the display,
// so this file is compiled -O2 and the FFT and the step are kept in IRAM (as evolution_core.h does).
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_memory_utils.h"
#define LENIA_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define LENIA_HOT inline
#endif

namespace lenia {
using namespace px;
static const double LPI = 3.14159265358979323846;

// ---- memory -----------------------------------------------------------------------------------------
inline void *slow_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {
  // Internal RAM when there is room, keeping a reserve for Wi-Fi and the API: the FFT scratch, the kernel
  // spectrum and the growth table are read on every step, and PSRAM goes through a cache shared with the display.
#ifdef ESP_PLATFORM
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 90000) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
      memset(p, 0, n);
      return p;
    }
  }
#endif
  return slow_alloc(n);
}

// ---- FFT ------------------------------------------------------------------------------------------------
struct Cpx {
  float r, i;
};
struct Fft {
  int n = 0;
  Cpx *tw = nullptr;  // e^(-2 pi i k / n), k < n / 2
  uint16_t *rev = nullptr;
};
inline void fft_init(Fft &f, int n) {
  f.n = n;
  f.tw = (Cpx *) fast_alloc(n / 2 * sizeof(Cpx));
  f.rev = (uint16_t *) fast_alloc(n * 2);
  int lg = 0;
  while ((1 << lg) < n) lg++;
  for (int i = 0; i < n; i++) {
    int r = 0;
    for (int b = 0; b < lg; b++)
      if (i & (1 << b)) r |= 1 << (lg - 1 - b);
    f.rev[i] = r;
  }
  for (int k = 0; k < n / 2; k++) f.tw[k] = {(float) cos(2 * LPI * k / n), (float) -sin(2 * LPI * k / n)};
}
// In place, unscaled, on input already in bit-reversed order (the callers scatter it there as they load it).
// inv: the conjugate twiddles. The first two stages need no multiplies and are done together.
LENIA_HOT void fft_br(const Fft &f, Cpx *a, bool inv) {
  const int n = f.n;
  const float sg = inv ? 1.0f : -1.0f;  // the len-4 twiddle is -i forward, +i inverse
  for (int i = 0; i < n; i += 4) {
    Cpx a0 = a[i], a1 = a[i + 1], a2 = a[i + 2], a3 = a[i + 3];
    Cpx b0 = {a0.r + a1.r, a0.i + a1.i}, b1 = {a0.r - a1.r, a0.i - a1.i};
    Cpx b2 = {a2.r + a3.r, a2.i + a3.i}, b3 = {a2.r - a3.r, a2.i - a3.i};
    Cpx t3 = {-sg * b3.i, sg * b3.r};  // b3 times the twiddle
    a[i] = {b0.r + b2.r, b0.i + b2.i}, a[i + 2] = {b0.r - b2.r, b0.i - b2.i};
    a[i + 1] = {b1.r + t3.r, b1.i + t3.i}, a[i + 3] = {b1.r - t3.r, b1.i - t3.i};
  }
  for (int len = 8, st = n / 8; len <= n; len <<= 1, st >>= 1) {
    const int h = len >> 1;
    for (int j = 0; j < h; j++) {
      const float wr = f.tw[j * st].r, wi = inv ? -f.tw[j * st].i : f.tw[j * st].i;
      for (int i = j; i < n; i += len) {
        Cpx &u = a[i], &v = a[i + h];
        float tr = v.r * wr - v.i * wi, ti = v.r * wi + v.i * wr;
        v.r = u.r - tr, v.i = u.i - ti;
        u.r += tr, u.i += ti;
      }
    }
  }
}
// The same on input in natural order (used only when building kernels).
inline void fft(const Fft &f, Cpx *a, bool inv) {
  for (int i = 0; i < f.n; i++) {
    int j = f.rev[i];
    if (j > i) std::swap(a[i], a[j]);
  }
  fft_br(f, a, inv);
}

// ---- worlds ----------------------------------------------------------------------------------------------
struct Params {
  uint8_t R, T, nb;
  float b[3];
  float m, s;
};
static const int LUT = 4096;
struct World {
  int n = 0;
  const Fft *f = nullptr;
  float *A = nullptr;     // n * n cell states 0..1
  float *khat = nullptr;  // n * (n / 2 + 1): the kernel's spectrum (real: the kernel is symmetric)
  float *lut = nullptr;   // growth / T for potential u = i / (LUT - 1)
  Params p{};
  float mass = 0;
};
inline Fft F128, F64;
inline Cpx *S = nullptr, *zrow = nullptr, *zrow2 = nullptr;  // spectrum scratch (128 x 65) and two rows
inline float *kbuf = nullptr;                // 128 x 128 real scratch for building kernels
inline float *cosn = nullptr, *sinn = nullptr;  // for torus centroids, per size

inline void world_alloc(World &w, int n) {
  w.n = n;
  w.f = n == 128 ? &F128 : &F64;
  w.A = (float *) slow_alloc(n * n * 4);
  w.khat = (float *) fast_alloc(n * (n / 2 + 1) * 4);
  w.lut = (float *) (n == 128 ? fast_alloc(LUT * 4) : slow_alloc(LUT * 4));
}

// Forward half spectrum of a real n x n array into S (rows of n / 2 + 1).
LENIA_HOT void rows_forward(const World &w, const float *src) {
  const int n = w.n, H = n / 2 + 1;
  const uint16_t *rev = w.f->rev;
  for (int r = 0; r < n; r += 2) {
    const float *a0 = src + r * n, *a1 = a0 + n;
    for (int x = 0; x < n; x++) zrow[rev[x]] = {a0[x], a1[x]};
    fft_br(*w.f, zrow, false);
    Cpx *s0 = S + r * H, *s1 = s0 + H;
    for (int k = 0; k <= n / 2; k++) {
      Cpx zk = zrow[k], zn = zrow[(n - k) & (n - 1)];
      s0[k] = {(zk.r + zn.r) * 0.5f, (zk.i - zn.i) * 0.5f};
      s1[k] = {(zk.i + zn.i) * 0.5f, (zn.r - zk.r) * 0.5f};
    }
  }
}

// Chan's kernel shell with the polynomial core (kn = 1): peaks b over rings of the disc of radius R.
inline float kernel_at(const Params &p, float d) {
  float D = d / p.R;
  if (D >= 1) return 0;
  float Br = D * p.nb;
  int i = std::min((int) Br, p.nb - 1);
  float r = Br - (int) Br, c = 4 * r * (1 - r);
  c = c * c;
  return p.b[i] * c * c;
}
inline float climate = 0;  // EVOLVE: a slow drift added to every arena's growth centre m
inline void build_growth(World &w, float dm = 0) {
  const float m = w.p.m + dm, s = w.p.s, T = w.p.T;
  for (int i = 0; i < LUT; i++) {
    float u = (float) i / (LUT - 1), q = 1 - (u - m) * (u - m) / (9 * s * s);
    q = q > 0 ? q * q : 0;
    w.lut[i] = (2 * q * q - 1) / T;  // gn = 1: polynomial growth
  }
}
inline void build_kernel(World &w) {
  const int n = w.n, H = n / 2 + 1;
  float sum = 0;
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++) {
      int dx = std::min(x, n - x), dy = std::min(y, n - y);
      float k = kernel_at(w.p, sqrtf((float) (dx * dx + dy * dy)));
      kbuf[y * n + x] = k, sum += k;
    }
  for (int i = 0; i < n * n; i++) kbuf[i] /= sum;
  rows_forward(w, kbuf);
  for (int k = 0; k < H; k++) {
    for (int y = 0; y < n; y++) zrow[y] = S[y * H + k];
    fft(*w.f, zrow, false);
    for (int y = 0; y < n; y++) w.khat[y * H + k] = zrow[y].r;
  }
  build_growth(w);
}
inline void set_params(World &w, const Params &p) {
  w.p = p;
  build_kernel(w);
}

// One step: U = K * A by FFT, A += G(U) / T, clipped to 0..1.
LENIA_HOT void step(World &w) {
  const int n = w.n, H = n / 2 + 1, half = n / 2;
  const uint16_t *rev = w.f->rev;
  rows_forward(w, w.A);
  for (int k = 0; k < H; k++) {
    for (int y = 0; y < n; y++) zrow[rev[y]] = S[y * H + k];
    fft_br(*w.f, zrow, false);
    const float *kh = w.khat + k;
    for (int y = 0; y < n; y++) {
      float g = kh[y * H];
      zrow2[rev[y]] = {zrow[y].r * g, zrow[y].i * g};
    }
    fft_br(*w.f, zrow2, true);
    for (int y = 0; y < n; y++) S[y * H + k] = zrow2[y];
  }
  const float scale = 1.0f / (n * n) * (LUT - 1);
  const float *lut = w.lut;
  float mass = 0;
  for (int r = 0; r < n; r += 2) {
    const Cpx *s0 = S + r * H, *s1 = s0 + H;
    for (int k = 0; k <= half; k++) zrow[rev[k]] = {s0[k].r - s1[k].i, s0[k].i + s1[k].r};
    for (int k = half + 1; k < n; k++) {
      const Cpx a = s0[n - k], b = s1[n - k];
      zrow[rev[k]] = {a.r + b.i, b.r - a.i};
    }
    fft_br(*w.f, zrow, true);
    float *a0 = w.A + r * n, *a1 = a0 + n;
    for (int x = 0; x < n; x++) {
      int i0 = (int) (zrow[x].r * scale + 0.5f), i1 = (int) (zrow[x].i * scale + 0.5f);
      i0 = i0 < 0 ? 0 : (i0 >= LUT ? LUT - 1 : i0);
      i1 = i1 < 0 ? 0 : (i1 >= LUT ? LUT - 1 : i1);
      float v0 = a0[x] + lut[i0], v1 = a1[x] + lut[i1];
      v0 = v0 < 0 ? 0 : (v0 > 1 ? 1 : v0);
      v1 = v1 < 0 ? 0 : (v1 > 1 ? 1 : v1);
      a0[x] = v0, a1[x] = v1;
      mass += v0 + v1;
    }
  }
  w.mass = mass;
}

// Torus-aware centre of mass (circular mean), in cells.
LENIA_HOT void centroid(const World &w, float &cx, float &cy) {
  const int n = w.n;
  const float *cs = cosn + (n == 128 ? 0 : 128), *sn = sinn + (n == 128 ? 0 : 128);
  float xc = 0, xs = 0, yc = 0, ys = 0;
  for (int y = 0; y < n; y++) {
    const float *row = w.A + y * n;
    float rs = 0;
    for (int x = 0; x < n; x++) {
      float v = row[x];
      rs += v, xc += v * cs[x], xs += v * sn[x];
    }
    yc += rs * cs[y], ys += rs * sn[y];
  }
  float ax = atan2f(xs, xc), ay = atan2f(ys, yc);
  if (ax < 0) ax += 2 * LPI;
  if (ay < 0) ay += 2 * LPI;
  cx = ax * n / (2 * LPI), cy = ay * n / (2 * LPI);
}
inline float wrapd(float d, int n) {
  while (d > n / 2) d -= n;
  while (d < -n / 2) d += n;
  return d;
}

inline Params species_params(int i) {
  const Species &s = SPECIES[i];
  Params p{};
  p.R = s.R, p.T = s.T, p.nb = s.nb, p.m = s.m, p.s = s.s;
  for (int k = 0; k < 3; k++) p.b[k] = s.b[k];
  return p;
}
inline int hexv(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }
// Drops species i's seed at (x, y) (its centre), turned by rot quarter turns and scaled by zoom.
inline void place_seed(World &w, int i, int x, int y, int rot, float zoom = 1.0f, bool add = false) {
  const Species &s = SPECIES[i];
  const int n = w.n;
  int ow = (int) (s.w * zoom + 0.5f), oh = (int) (s.h * zoom + 0.5f);
  for (int j = 0; j < oh; j++)
    for (int k = 0; k < ow; k++) {
      int sx = std::min(s.w - 1, (int) (k / zoom)), sy = std::min(s.h - 1, (int) (j / zoom));
      const char *c = s.cells + 2 * (sy * s.w + sx);
      float v = (hexv(c[0]) * 16 + hexv(c[1])) / 255.0f;
      int dx = k - ow / 2, dy = j - oh / 2, rx, ry;
      switch (rot & 3) {
        case 0: rx = dx, ry = dy; break;
        case 1: rx = -dy, ry = dx; break;
        case 2: rx = -dx, ry = -dy; break;
        default: rx = dy, ry = -dx; break;
      }
      int X = ((x + rx) % n + n) % n, Y = ((y + ry) % n + n) % n;
      float &a = w.A[Y * n + X];
      a = add ? std::min(1.0f, a + v) : std::max(a, v);
    }
}
inline float mass_of(const World &w) {
  float m = 0;
  for (int i = 0; i < w.n * w.n; i++) m += w.A[i];
  return m;
}
inline bool is_mover(int i) { return SPECIES[i].speed > 0.02f; }

// ---- evolution -----------------------------------------------------------------------------------------
enum Cause : uint8_t { LIVING = 0, FADED, BURST, STILL };
static const char *CAUSES[] = {"ALIVE", "FADED", "BURST", "STILL"};
struct Variant {
  uint8_t sp = 0, letter = 0, gen = 0, cause = LIVING;  // species, lineage (0 = A), generation, how it ended
  uint16_t num = 1, pnum = 0;                             // number within its lineage; its parent's (0: founder)
  Params p{};
  uint32_t age = 0;  // steps lived
};
static const int NAR = 4, NHALL = 9, AN = 64;
struct Arena {
  World w;
  Variant v;
  float path = 0, lx = 0, ly = 0;  // path length of the centre over the last window
  uint32_t window = 0;
  uint32_t flash = 0;  // frames left of the storm or birth highlight
  uint16_t flash_col = 0;
};
inline Arena AR[NAR];
inline Variant hall[NHALL];
inline int nhall = 0;
inline uint16_t next_num[26];
inline uint8_t next_letter = 0;
inline uint32_t births = 0, deaths = 0, evo_steps = 0, next_storm = 900, last_death = 0;
inline bool evo_dirty = false;
#ifndef STORM_EVERY
#define STORM_EVERY 500
#endif
static const float IMMIGRANTS = 0.15f, CLIMATE_STEP = 0.0012f, CLIMATE_MAX = 0.03f;
static const float STORM_BITE = 0.4f, STORM_LO = 0.4f, STORM_HI = 0.9f;

inline void name_of(const Variant &v, char *out, int len) {
  snprintf(out, len, "%s %c-%d", SPECIES[v.sp].name, 'A' + v.letter, v.num);
}
inline float frnd() { return frand(); }
inline float gauss() {  // about N(0, 1)
  return (frnd() + frnd() + frnd() + frnd() - 2.0f) * 1.732f;
}

// A creature that grows past three times its species' mass (scaled with R squared) has burst into a band or a
// sheet, which a small torus lets live for ever.
inline float burst_mass(const Variant &v) {
  float z = (float) v.p.R / SPECIES[v.sp].R;
  return std::min(0.4f * AN * AN, 3.0f * SPECIES[v.sp].mass * z * z);
}
inline void arena_reset_track(Arena &a) {
  centroid(a.w, a.lx, a.ly);
  a.path = 0, a.window = 0;
}
// A fresh founder of species sp with a new lineage letter.
inline void found(Arena &a, int sp) {
  a.v = Variant{};
  a.v.sp = sp, a.v.letter = next_letter, a.v.num = 1, a.v.p = species_params(sp);
  next_num[next_letter] = 2;
  next_letter = (next_letter + 1) % 26;
  memset(a.w.A, 0, AN * AN * 4);
  set_params(a.w, a.v.p);
  build_growth(a.w, climate);
  place_seed(a.w, sp, irange(0, AN - 1), irange(0, AN - 1), irange(0, 3));
  a.w.mass = mass_of(a.w);
  arena_reset_track(a);
  births++;
}
// Seeds an arena from a saved variant (after a restart) with its species' pattern.
inline void revive(Arena &a, const Variant &v) {
  a.v = v;
  memset(a.w.A, 0, AN * AN * 4);
  set_params(a.w, a.v.p);
  float z = (float) v.p.R / SPECIES[v.sp].R;
  place_seed(a.w, v.sp, irange(0, AN - 1), irange(0, AN - 1), irange(0, 3), z);
  a.w.mass = mass_of(a.w);
  arena_reset_track(a);
}
inline void mutate(Params &p) {
  p.m *= 1 + 0.03f * gauss();
  p.s *= 1 + 0.04f * gauss();
  p.m = std::max(0.05f, std::min(0.6f, p.m));
  p.s = std::max(0.004f, std::min(0.12f, p.s));
  if (p.nb > 1)
    for (int k = 0; k < p.nb; k++) p.b[k] = std::max(0.05f, std::min(1.0f, p.b[k] + 0.04f * gauss()));
  if (frnd() < 0.12f) p.R = std::max(8, std::min(18, p.R + (frnd() < 0.5f ? -1 : 1)));
}
inline void hall_add(const Variant &v) {
  int i;
  if (nhall < NHALL) i = nhall++;
  else if (v.age <= hall[NHALL - 1].age) return;
  else i = NHALL - 1;
  hall[i] = v;
  for (; i > 0 && hall[i].age > hall[i - 1].age; i--) std::swap(hall[i], hall[i - 1]);
}
// Arena k died: a mutated copy of a survivor (picked by age) takes its place.
inline void replace(int k) {
  Arena &d = AR[k];
  float tot = 0;
  for (int i = 0; i < NAR; i++)
    if (i != k && AR[i].v.cause == LIVING) tot += 200.0f + AR[i].v.age;
  if (tot == 0 || frnd() < IMMIGRANTS) {  // nobody left, or now and then: a new founder of a gliding species
    int movers[16], nm = 0;
    for (int i = 0; i < NSPECIES && nm < 16; i++)
      if (is_mover(i)) movers[nm++] = i;
    found(d, movers[irange(0, nm - 1)]);
    d.flash = 20, d.flash_col = hex(0xffffff);
    return;
  }
  float pick = frnd() * tot;
  int pi = -1;
  for (int i = 0; i < NAR; i++)
    if (i != k && AR[i].v.cause == LIVING) {
      pi = i;
      pick -= 200.0f + AR[i].v.age;
      if (pick <= 0) break;
    }
  Arena &par = AR[pi];
  Variant c = par.v;
  c.pnum = par.v.num, c.num = next_num[c.letter]++, c.gen = std::min(255, par.v.gen + 1), c.age = 0, c.cause = LIVING;
  mutate(c.p);
  d.v = c;
  // copy the parent's world, shifted and turned
  int ox = irange(0, AN - 1), oy = irange(0, AN - 1), rot = irange(0, 3);
  for (int y = 0; y < AN; y++)
    for (int x = 0; x < AN; x++) {
      int sx, sy;
      switch (rot) {
        case 0: sx = x, sy = y; break;
        case 1: sx = y, sy = AN - 1 - x; break;
        case 2: sx = AN - 1 - x, sy = AN - 1 - y; break;
        default: sx = AN - 1 - y, sy = x; break;
      }
      d.w.A[((y + oy) % AN) * AN + (x + ox) % AN] = par.w.A[sy * AN + sx];
    }
  if (c.p.R != par.v.p.R) {  // rescale the copy about its centre
    float cx, cy, z = (float) par.v.p.R / c.p.R;
    centroid(d.w, cx, cy);
    memcpy(kbuf, d.w.A, AN * AN * 4);
    for (int y = 0; y < AN; y++)
      for (int x = 0; x < AN; x++) {
        float sx = cx + wrapd(x - cx, AN) * z, sy = cy + wrapd(y - cy, AN) * z;
        int ix = ((int) floorf(sx + 0.5f) % AN + AN) % AN, iy = ((int) floorf(sy + 0.5f) % AN + AN) % AN;
        d.w.A[y * AN + x] = kbuf[iy * AN + ix];
      }
  }
  set_params(d.w, c.p);
  build_growth(d.w, climate);
  d.w.mass = mass_of(d.w);
  arena_reset_track(d);
  d.flash = 20, d.flash_col = hex(0x9fe8ff);
  births++;
}
inline void evo_step() {
  for (int k = 0; k < NAR; k++) step(AR[k].w);
  evo_steps++;
  for (int k = 0; k < NAR; k++) {
    Arena &a = AR[k];
    a.v.age++;
    Cause c = LIVING;
    if (a.w.mass < 2.0f) c = FADED;
    else if (a.w.mass > burst_mass(a.v)) c = BURST;
    if (evo_steps % 10 == 0 && c == LIVING) {
      float x, y;
      centroid(a.w, x, y);
      a.path += hypotf(wrapd(x - a.lx, AN), wrapd(y - a.ly, AN));
      a.lx = x, a.ly = y;
      a.window += 10;
      if (a.window >= 1200) {
        if (a.path < 6.0f) c = STILL;
        a.path = 0, a.window = 0;
      }
    }
    if (c != LIVING) {
      a.v.cause = c;
      hall_add(a.v);
      deaths++;
      last_death = evo_steps;
      evo_dirty = true;
      replace(k);
    }
  }
  if (evo_steps % 100 == 0) {  // the climate wanders, pulled gently back towards 0
    climate = climate * 0.97f + CLIMATE_STEP * gauss();
    climate = std::max(-CLIMATE_MAX, std::min(CLIMATE_MAX, climate));
    for (int k = 0; k < NAR; k++) build_growth(AR[k].w, climate);
  }
  if (evo_steps >= next_storm) {  // a storm: noise splashed onto one creature, or a bite taken out of it
    Arena &a = AR[irange(0, NAR - 1)];
    float x, y;
    centroid(a.w, x, y);
    int R = a.v.p.R, cx = (int) x + irange(-R / 2, R / 2), cy = (int) y + irange(-R / 2, R / 2);
    // the longer nobody has died, the harder the storms
    float press = std::min(1.0f, (evo_steps - last_death) / 8000.0f);
    int r = irange(R / 3, R * 2 / 3) + (int) (press * R / 2);
    bool bite = frnd() < STORM_BITE;
    float amp = std::min(1.0f, frange(STORM_LO, STORM_HI) * (1 + press));
    for (int dy = -r; dy <= r; dy++)
      for (int dx = -r; dx <= r; dx++)
        if (dx * dx + dy * dy <= r * r) {
          float &v = a.w.A[((cy + dy + AN) % AN) * AN + (cx + dx + AN) % AN];
          v = bite ? v * (1 - amp) : std::min(1.0f, v + amp * frnd());
        }
    a.flash = 12, a.flash_col = bite ? hex(0xff7060) : hex(0xffc860);
    int every = (int) (STORM_EVERY * (1 - 0.5f * press));
    next_storm = evo_steps + irange(every / 2, every * 3 / 2);
  }
}
inline void evo_start(bool fresh) {
  if (fresh) {
    memset(next_num, 0, sizeof next_num);
    next_letter = 0, nhall = 0, births = deaths = 0;
    int movers[16], nm = 0;
    for (int i = 0; i < NSPECIES && nm < 16; i++)
      if (is_mover(i)) movers[nm++] = i;
    for (int k = 0; k < NAR; k++) found(AR[k], movers[k % nm]);
  } else {
    for (int k = 0; k < NAR; k++) revive(AR[k], AR[k].v);
  }
  evo_steps = 0, next_storm = 900, last_death = 0;
}

// ---- colour ----------------------------------------------------------------------------------------------
static const int NPAL = 4;
static const char *PAL_NAMES[NPAL] = {"DEEP SEA", "EMBER", "AURORA", "INK"};
static const uint32_t PAL_STOPS[NPAL][6] = {
    {0x02040c, 0x0a1f4f, 0x1767b5, 0x2cc8d8, 0xb8f5c8, 0xffffff},
    {0x060202, 0x3a0a10, 0x9a2414, 0xf06a1c, 0xffc45a, 0xfff6e0},
    {0x03030a, 0x20104a, 0x5b2a9a, 0x2fa6a0, 0x8ff08a, 0xf8ffe8},
    {0x050505, 0x1c1e24, 0x4a5058, 0x9aa2aa, 0xdfe4e8, 0xffffff},
};
inline uint16_t pal[256];
inline void build_palette(int k) {
  for (int i = 0; i < 256; i++) {
    float t = i / 255.0f * 5;
    int s = std::min(4, (int) t);
    float f = t - s;
    uint32_t a = PAL_STOPS[k][s], b = PAL_STOPS[k][s + 1];
    int r = (int) (((a >> 16) & 255) * (1 - f) + ((b >> 16) & 255) * f);
    int g = (int) (((a >> 8) & 255) * (1 - f) + ((b >> 8) & 255) * f);
    int bl = (int) ((a & 255) * (1 - f) + (b & 255) * f);
    pal[i] = rgb(r, g, bl);
  }
}

// ---- state -------------------------------------------------------------------------------------------------
enum Mode : uint8_t { GALLERY, EVOLVE, SOUP, SCHOOL, NMODES };
static const char *MODE_NAMES[NMODES] = {"GALLERY", "EVOLVE", "SOUP", "SCHOOL"};
static const uint32_t MODE_COLS[NMODES] = {0x2cc8d8, 0x8ff08a, 0xf0a040, 0xd08cf5};
struct Save {
  uint32_t magic;
  uint8_t mode, palette, gallery, soup, school, speed, pad[2];
};
struct EvoSave {
  uint32_t magic;
  Variant arena[NAR];
  Variant hall[NHALL];
  uint16_t next_num[26];
  uint8_t next_letter, nhall, pad[2];
  uint32_t births, deaths;
};
static const uint32_t MAGIC = 0x1E41A002u, EVO_MAGIC = 0x1E41A102u;
inline esphome::ESPPreferenceObject pref, evo_pref;
inline Mode mode = GALLERY;
inline int palette = 0, gal = 0, soup_sp = 0, school_sp = 0, spd = 4;
static const int SPEEDS[] = {2, 5, 10, 15, 20, 40, 80};  // steps a second wanted (the ESP32 tops out lower)
static const int NSPEED = 7;
inline World G;  // the 128 x 128 world of GALLERY, SOUP and SCHOOL
inline uint32_t g_steps = 0, dead_since = 0, slow = 0, frame_no = 0;
inline float g_travel = 0, g_lx = 0, g_ly = 0;
inline bool menu = false;
inline int card = -1;  // EVOLVE: arena whose card is open
inline uint32_t card_ms = 0;
inline int evo_page = 0;  // 0 arenas, 1 ranking
inline uint32_t last_evo_save = 0;
inline uint32_t rate_ms = 0, rate_steps = 0, steps_total = 0;
inline float rate = 0;
// 128 x 128 display values: img is written by the simulation after each step, view is the display's copy;
// then the glow and the two added together
inline uint8_t *img = nullptr, *view = nullptr, *blur = nullptr, *comb_buf = nullptr;
inline uint16_t *glow_tmp = nullptr;
inline int soup_list[16], nsoup = 0, school_list[16], nschool = 0;

inline void save() {
  Save s{};
  s.magic = MAGIC, s.mode = mode, s.palette = palette, s.gallery = gal, s.soup = soup_sp, s.school = school_sp,
  s.speed = spd;
  pref.save(&s);
}
inline void save_evo() {
  EvoSave e{};
  e.magic = EVO_MAGIC;
  for (int k = 0; k < NAR; k++) e.arena[k] = AR[k].v;
  for (int i = 0; i < NHALL; i++) e.hall[i] = hall[i];
  memcpy(e.next_num, next_num, sizeof next_num);
  e.next_letter = next_letter, e.nhall = nhall, e.births = births, e.deaths = deaths;
  evo_pref.save(&e);
  last_evo_save = esphome::millis();
  evo_dirty = false;
}
inline bool load_evo() {
  EvoSave e{};
  if (!evo_pref.load(&e) || e.magic != EVO_MAGIC) return false;
  for (int k = 0; k < NAR; k++) {
    AR[k].v = e.arena[k];
    if (AR[k].v.sp >= NSPECIES) return false;
    AR[k].v.cause = LIVING;
  }
  nhall = std::min<int>(e.nhall, NHALL);
  for (int i = 0; i < nhall; i++) hall[i] = e.hall[i];
  memcpy(next_num, e.next_num, sizeof next_num);
  next_letter = e.next_letter % 26, births = e.births, deaths = e.deaths;
  return true;
}

// ---- scenes ------------------------------------------------------------------------------------------------
inline void g_track_reset() {
  centroid(G, g_lx, g_ly);
  g_travel = 0;
}
inline void gallery_start() {
  memset(G.A, 0, 128 * 128 * 4);
  set_params(G, species_params(gal));
  place_seed(G, gal, irange(40, 88), irange(40, 88), irange(0, 3));
  G.mass = mass_of(G);
  g_steps = 0, dead_since = 0;
  g_track_reset();
}
// A few patches of coarse noise (3 x 3 blocks): mostly it fades, sometimes it condenses into creatures, and
// sometimes it spreads into a maze of worms.
inline void soup_start() {
  int sp = soup_list[soup_sp % nsoup];
  memset(G.A, 0, 128 * 128 * 4);
  set_params(G, species_params(sp));
  int patches = irange(2, 5), R = SPECIES[sp].R;
  for (int p = 0; p < patches; p++) {
    int w = irange(R * 3 / 2, R * 5 / 2), h = irange(R * 3 / 2, R * 5 / 2), x0 = irange(0, 127), y0 = irange(0, 127);
    float d = frange(0.6f, 1.0f);
    for (int by = 0; by < h; by += 3)
      for (int bx = 0; bx < w; bx += 3) {
        float v = frnd() * d;
        for (int y = by; y < std::min(h, by + 3); y++)
          for (int x = bx; x < std::min(w, bx + 3); x++) G.A[((y0 + y) & 127) * 128 + ((x0 + x) & 127)] = v;
      }
  }
  G.mass = mass_of(G);
  g_steps = 0, dead_since = 0;
  g_track_reset();
}
inline void school_start() {
  int sp = school_list[school_sp % nschool];
  memset(G.A, 0, 128 * 128 * 4);
  set_params(G, species_params(sp));
  int k = irange(4, 6);
  for (int i = 0; i < k; i++) {
    int x = (i % 3) * 43 + irange(10, 30), y = (i / 3) * 64 + irange(12, 40);
    place_seed(G, sp, x, y, irange(0, 3));
  }
  G.mass = mass_of(G);
  g_steps = 0, dead_since = 0;
  g_track_reset();
}
inline void start_scene() {
  card = -1, evo_page = 0;
  switch (mode) {
    case GALLERY: gallery_start(); break;
    case SOUP: soup_start(); break;
    case SCHOOL: school_start(); break;
    default: break;
  }
}
inline void next(int d) {
  switch (mode) {
    case GALLERY: gal = (gal + d + NSPECIES) % NSPECIES; break;
    case SOUP: soup_sp = (soup_sp + d + nsoup) % nsoup; break;
    case SCHOOL: school_sp = (school_sp + d + nschool) % nschool; break;
    case EVOLVE: evo_page ^= 1, card = -1; return;
    default: break;
  }
  start_scene();
}

inline void g_step() {
  step(G);
  g_steps++;
  if (g_steps % 10 == 0) {
    float x, y;
    centroid(G, x, y);
    g_travel += hypotf(wrapd(x - g_lx, 128), wrapd(y - g_ly, 128));
    g_lx = x, g_ly = y;
  }
}
// After a death or burst the scene is kept a few seconds, then reseeded.
inline void g_check() {
  bool dead = G.mass < 2.0f || G.mass > 0.45f * 128 * 128;
  uint32_t wait = 4000;
  if (mode == GALLERY && G.mass > 3.0f * SPECIES[gal].mass) dead = true;
  if (mode == SOUP) {
    if (g_steps > 6000) dead = true, wait = 0;
    if (g_steps > 600 && G.mass > 15.0f * SPECIES[soup_list[soup_sp % nsoup]].mass) dead = true, wait = 10000;  // worms
  }
  if (mode == SCHOOL && G.mass > 12.0f * SPECIES[school_list[school_sp % nschool]].mass) dead = true, wait = 10000;
  if (!dead) {
    dead_since = 0;
    return;
  }
  if (!dead_since) dead_since = esphome::millis();
  else if (esphome::millis() - dead_since > wait) start_scene();
}

// ---- drawing -----------------------------------------------------------------------------------------------
// Glow: a wide blur of the field, added under it.
inline void make_glow() {
  uint16_t *tmp = glow_tmp;
  const int n = 128, r = 4, win = 2 * r + 1;
  for (int y = 0; y < n; y++) {
    const uint8_t *row = view + y * n;
    int s = 0;
    for (int k = -r; k <= r; k++) s += row[(k + n) & 127];
    for (int x = 0; x < n; x++) {
      tmp[y * n + x] = s;
      s += row[(x + r + 1) & 127] - row[(x - r + n) & 127];
    }
  }
  for (int x = 0; x < n; x++) {
    int s = 0;
    for (int k = -r; k <= r; k++) s += tmp[((k + n) & 127) * n + x];
    for (int y = 0; y < n; y++) {
      blur[y * n + x] = (uint8_t) std::min(255, s / (win * win));
      s += tmp[((y + r + 1) & 127) * n + x] - tmp[((y - r + n) & 127) * n + x];
    }
  }
}
// The 128 x 128 view, with glow, scaled up to the full screen with bilinear filtering. Each source row is
// interpolated across once (into one of two cached rows); each screen row then blends two of them.
LENIA_HOT void draw_field() {
  make_glow();
  uint8_t *comb = comb_buf;
  for (int i = 0; i < 128 * 128; i++) {
    int v = view[i] + blur[i] * 9 / 8;
    comb[i] = (uint8_t) (v > 255 ? 255 : v);
  }
  static int16_t x0[480];
  static uint8_t fx[480];
  static bool tab = false;
  if (!tab) {
    for (int x = 0; x < 480; x++) {
      float s = (x + 0.5f) * 128 / 480 - 0.5f;
      int i = (int) floorf(s);
      x0[x] = i, fx[x] = (uint8_t) ((s - i) * 256);
    }
    tab = true;
  }
  static uint16_t hr[2][480];
  int tag[2] = {-1, -1};
  auto across = [&](int j) -> const uint16_t * {
    j &= 127;
    uint16_t *h = hr[j & 1];
    if (tag[j & 1] != j) {
      tag[j & 1] = j;
      const uint8_t *r = comb + j * 128;
      for (int x = 0; x < 480; x++) {
        int i = (x0[x] + 128) & 127, i1 = (x0[x] + 1) & 127, f = fx[x];
        h[x] = (uint16_t) (r[i] * (256 - f) + r[i1] * f);
      }
    }
    return h;
  };
  for (int y = 0; y < 480; y++) {
    float s = (y + 0.5f) * 128 / 480 - 0.5f;
    int j = (int) floorf(s), fy = (int) ((s - j) * 256);
    const uint16_t *h0 = across(j + 128), *h1 = across(j + 1);
    uint16_t *out = buf + y * 480;
    const int gy = 256 - fy;
    for (int x = 0; x < 480; x++) out[x] = pal[(h0[x] * gy + h1[x] * fy) >> 16];
  }
}
inline void shade(int x, int y, int w, int h) {
  int x1 = std::min(480, x + w), y1 = std::min(480, y + h);
  for (int j = std::max(0, y); j < y1; j++)
    for (int i = std::max(0, x); i < x1; i++) buf[j * 480 + i] = half(buf[j * 480 + i]);
}
inline void shaded_text(int x, int y, const char *s, uint16_t c, int sc) {
  shade(x - 4, y - 4, text_width(s, sc) + 8, 7 * sc + 8);
  text(x, y, s, c, sc);
}
inline void fmt_b(const Params &p, char *out, int len) {
  int o = snprintf(out, len, "B");
  for (int k = 0; k < p.nb && o < len; k++) o += snprintf(out + o, len - o, " %.2f", p.b[k]);
}
inline void draw_world_bands() {
  const uint16_t white = hex(0xf2f4f6), grey = hex(0xb0b8c0), dim = hex(0x8a929a);
  char a[64], b[64], c[48];
  int sp = mode == GALLERY ? gal : mode == SOUP ? soup_list[soup_sp % nsoup] : school_list[school_sp % nschool];
  const Species &s = SPECIES[sp];
  const Params &p = G.p;
  if (mode == GALLERY) {
    shaded_text(14, 14, s.name, white, 3);
    shaded_text(14, 46, s.latin, grey, 2);
  } else {
    snprintf(a, sizeof a, "%s %s", MODE_NAMES[mode], s.name);
    shaded_text(14, 14, a, white, 3);
    shaded_text(14, 46, s.latin, grey, 2);
  }
  snprintf(a, sizeof a, "R %d  T %d  M %.3f  S %.4f", p.R, p.T, p.m, p.s);
  shaded_text(14, 430, a, white, 2);
  fmt_b(p, c, sizeof c);
  if (mode == GALLERY) snprintf(b, sizeof b, "%s  STEP %u", c, (unsigned) g_steps);
  else snprintf(b, sizeof b, "%s  STEP %u  MASS %d", c, (unsigned) g_steps, (int) G.mass);
  shaded_text(14, 456, b, grey, 2);
  snprintf(c, sizeof c, "%d STEPS/S", (int) (rate + 0.5f));
  shaded_text(480 - 14 - text_width(c, 2), 18, c, dim, 2);
}

inline void compose_world() {
  for (int i = 0; i < 128 * 128; i++) img[i] = (uint8_t) (G.A[i] * 255.0f + 0.5f);
}
inline void compose_arenas() {
  for (int k = 0; k < NAR; k++) {
    const float *A = AR[k].w.A;
    int ox = (k & 1) * 64, oy = (k >> 1) * 64;
    for (int y = 0; y < 64; y++)
      for (int x = 0; x < 64; x++) img[(oy + y) * 128 + ox + x] = (uint8_t) (A[y * 64 + x] * 255.0f + 0.5f);
  }
}
inline void fmt_pct(char *out, int len, const char *lab, float v, float base, const char *f) {
  char num[16];
  snprintf(num, sizeof num, f, v);
  float d = (v / base - 1) * 100;
  if (fabsf(d) < 0.05f) snprintf(out, len, "%s %s", lab, num);
  else snprintf(out, len, "%s %s  %+.1f%%", lab, num, d);
}
inline void draw_arenas() {
  const uint16_t white = hex(0xf2f4f6), grey = hex(0xb0b8c0), line = hex(0x000000);
  for (int i = 0; i < 480; i++) {
    buf[239 * 480 + i] = buf[240 * 480 + i] = line;
    buf[i * 480 + 239] = buf[i * 480 + 240] = line;
  }
  char a[48];
  for (int k = 0; k < NAR; k++) {
    Arena &ar = AR[k];
    int ox = (k & 1) * 240, oy = (k >> 1) * 240;
    if (ar.flash) {  // a frame around a newborn or a storm-hit arena
      ar.flash--;
      for (int t = 0; t < 3; t++) {
        for (int i = 0; i < 238; i++) {
          buf[(oy + 1 + t) * 480 + ox + 1 + i] = ar.flash_col;
          buf[(oy + 236 - t) * 480 + ox + 1 + i] = ar.flash_col;
          buf[(oy + 1 + i) * 480 + ox + 1 + t] = ar.flash_col;
          buf[(oy + 1 + i) * 480 + ox + 236 - t] = ar.flash_col;
        }
      }
    }
    name_of(ar.v, a, sizeof a);
    shaded_text(ox + 10, oy + 10, a, white, 2);
    snprintf(a, sizeof a, "AGE %u", (unsigned) ar.v.age);
    shaded_text(ox + 10, oy + 240 - 26, a, grey, 2);
  }
}
inline void draw_card() {
  Arena &ar = AR[card];
  const Variant &v = ar.v;
  const Species &s = SPECIES[v.sp];
  const uint16_t white = hex(0xf2f4f6), grey = hex(0xb0b8c0), edge = hex(MODE_COLS[EVOLVE]);
  rect(40, 70, 400, 340, hex(0x0a0e16));
  rect(40, 70, 400, 3, edge);
  char a[64], b[48];
  name_of(v, a, sizeof a);
  text(60, 90, a, white, 3);
  if (v.pnum) snprintf(a, sizeof a, "FROM %s %c-%d", s.name, 'A' + v.letter, v.pnum);
  else snprintf(a, sizeof a, "FOUNDER");
  text(60, 128, a, grey, 2);
  snprintf(a, sizeof a, "GENERATION %d", v.gen);
  text(60, 156, a, grey, 2);
  snprintf(a, sizeof a, "AGE %u STEPS", (unsigned) v.age);
  text(60, 184, a, white, 2);
  snprintf(a, sizeof a, "R %d  T %d", v.p.R, v.p.T);
  if (v.p.R != s.R) snprintf(a + strlen(a), sizeof a - strlen(a), "  (SPECIES R %d)", s.R);
  text(60, 222, a, white, 2);
  fmt_pct(a, sizeof a, "M", v.p.m, s.m, "%.4f");
  text(60, 250, a, white, 2);
  fmt_pct(a, sizeof a, "S", v.p.s, s.s, "%.4f");
  text(60, 278, a, white, 2);
  fmt_b(v.p, b, sizeof b);
  text(60, 306, b, white, 2);
  snprintf(a, sizeof a, "SPECIES %s", s.name);
  text(60, 344, a, grey, 2);
  snprintf(a, sizeof a, "MASS %d", (int) ar.w.mass);
  text(60, 372, a, grey, 2);
}
inline void draw_ranking() {
  fill(hex(0x070a10));
  const uint16_t white = hex(0xf2f4f6), grey = hex(0x9aa2aa), live = hex(MODE_COLS[EVOLVE]), gone = hex(0xe07060);
  text(20, 16, "LONGEST LIVED", white, 3);
  char a[64];
  snprintf(a, sizeof a, "BORN %u  DIED %u  CLIMATE %+.4f", (unsigned) births, (unsigned) deaths, climate);
  text(20, 48, a, grey, 2);
  // living variants and the hall of fame, merged by age
  Variant rows[NHALL + NAR];
  int n = 0;
  for (int k = 0; k < NAR; k++) rows[n++] = AR[k].v;
  for (int i = 0; i < nhall; i++) rows[n++] = hall[i];
  for (int i = 1; i < n; i++)
    for (int j = i; j > 0 && rows[j].age > rows[j - 1].age; j--) std::swap(rows[j], rows[j - 1]);
  n = std::min(n, 8);
  for (int i = 0; i < n; i++) {
    const Variant &v = rows[i];
    int y = 84 + i * 48;
    snprintf(a, sizeof a, "%d", i + 1);
    text(20, y, a, grey, 2);
    name_of(v, a, sizeof a);
    text(50, y, a, white, 2);
    snprintf(a, sizeof a, "%u", (unsigned) v.age);
    text(330 - text_width(a, 2), y, a, white, 2);
    text(350, y, CAUSES[v.cause], v.cause == LIVING ? live : gone, 2);
    if (v.pnum) snprintf(a, sizeof a, "FROM %c-%d  M %.4f  S %.4f", 'A' + v.letter, v.pnum, v.p.m, v.p.s);
    else snprintf(a, sizeof a, "FOUNDER  M %.4f  S %.4f", v.p.m, v.p.s);
    text(50, y + 19, a, grey, 2);
  }
}
inline void draw_menu() {
  fill(hex(0x070a10));
  text_center(240, 22, "LENIA", hex(0xf0f0f0), 4);
  for (int i = 0; i < NMODES; i++) {
    int y = 76 + i * 66;
    bool cur = i == mode;
    rect(30, y, 420, 56, cur ? hex(0x1e2533) : hex(0x11161f));
    rect(30, y, 8, 56, hex(MODE_COLS[i]));
    text(58, y + 18, MODE_NAMES[i], cur ? hex(0xffffff) : hex(0xb8bec8), 3);
  }
  // colour maps: four swatches
  for (int k = 0; k < NPAL; k++) {
    int x = 30 + k * 108, y = 350;
    const uint32_t *st = PAL_STOPS[k];
    for (int i = 0; i < 96; i++) {
      float t = i / 95.0f * 5;
      int s = std::min(4, (int) t);
      float f = t - s;
      uint32_t a = st[s], b = st[s + 1];
      uint16_t c = rgb((uint8_t) (((a >> 16) & 255) * (1 - f) + ((b >> 16) & 255) * f),
                       (uint8_t) (((a >> 8) & 255) * (1 - f) + ((b >> 8) & 255) * f),
                       (uint8_t) ((a & 255) * (1 - f) + (b & 255) * f));
      vline(x + i, y, 48, c);
    }
    if (k == palette) {
      rect(x - 3, y - 3, 102, 3, 0xFFFF), rect(x - 3, y + 48, 102, 3, 0xFFFF);
      rect(x - 3, y, 3, 48, 0xFFFF), rect(x + 96, y, 3, 48, 0xFFFF);
    }
    text_center(x + 48, y + 60, PAL_NAMES[k], k == palette ? hex(0xffffff) : hex(0x9aa2aa), 2);
  }
}

// ---- simulation driver -------------------------------------------------------------------------------------
// On the ESP32 the simulation runs in its own task on core 0 and the display (this loop, core 1) draws the latest
// step it finished. A mutex guards the worlds; the display takes it only to copy the 16 KB view and to act on a
// touch. On the PC (fw_sim) frame() runs the steps itself.
inline volatile bool fresh = false, ui_wants = false;
inline bool ui_dirty = true;
inline uint32_t step_us = 0, draw_us = 0, rank_ms = 0;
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
struct Lock {};
#endif

inline void sim_once() {
  uint32_t t0 = esphome::micros();
  if (mode == EVOLVE) {
    evo_step();
    compose_arenas();
  } else {
    g_step();
    g_check();
    compose_world();
  }
  steps_total++;
  fresh = true;
  step_us = (step_us * 7 + (esphome::micros() - t0)) / 8;
}

#ifdef ESP_PLATFORM
inline void sim_task(void *) {
  uint32_t due = esphome::micros(), yielded = due;
  for (;;) {
    uint32_t now = esphome::micros();
    if (ui_wants || (int32_t) (now - due) < 0) {
      vTaskDelay(1);
      continue;
    }
    due += 1000000u / SPEEDS[spd];
    if ((int32_t) (now - due) > 300000) due = now;  // running behind: don't try to catch up
    xSemaphoreTake(mtx, portMAX_DELAY);
    sim_once();
    xSemaphoreGive(mtx);
    // Wi-Fi and the network run above this on core 0 anyway; a short pause now and then lets idle run too.
    if (esphome::micros() - yielded > 100000) vTaskDelay(1), yielded = esphome::micros();
  }
}
#else
inline float owed = 0;
inline void advance() {
  owed += SPEEDS[spd] * 0.05f;  // fw_sim runs frame() every 50 ms
  for (int n = 0; owed >= 1 && n < 8; n++) sim_once(), owed -= 1;
  if (owed > 1) owed = 1;
}
#endif

// ---- main loop -----------------------------------------------------------------------------------------------
inline void handle_touch() {
  Event e = poll();
  if (e == NONE) return;
  Lock lock;
  ui_dirty = true;
  if (menu) {
    if (e == TAP) {
      int i = (event_y - 76) / 66;
      if (event_y >= 76 && i < NMODES && event_y - 76 - i * 66 < 56) {
        mode = (Mode) i;
        start_scene();
        save();
        menu = false;
      } else if (event_y >= 340 && event_y < 430) {
        palette = std::max(0, std::min(NPAL - 1, (event_x - 30) / 108));
        build_palette(palette);
        save();
      } else menu = false;
    } else if (e == HOLD || e == SWIPE_DOWN || e == SWIPE_UP) menu = false;
    if (!menu) fresh = false;  // wait for a step of the (maybe new) scene
    return;
  }
  switch (e) {
    case HOLD: menu = true; break;
    case TAP:
      if (mode == EVOLVE) {
        if (evo_page == 1) evo_page = 0;
        else if (card >= 0) card = -1;
        else card = (event_x >= 240 ? 1 : 0) + (event_y >= 240 ? 2 : 0), card_ms = esphome::millis();
      } else start_scene(), fresh = false;
      break;
    case SWIPE_LEFT: next(1), save(), fresh = false; break;
    case SWIPE_RIGHT: next(-1), save(), fresh = false; break;
    case SWIPE_UP: spd = std::min(NSPEED - 1, spd + 1), save(); break;
    case SWIPE_DOWN: spd = std::max(0, spd - 1), save(); break;
    default: break;
  }
}
inline void frame() {
  frame_no++;
  handle_touch();
  uint32_t now = esphome::millis();
  if (now - rate_ms >= 2000) {
    rate = (steps_total - rate_steps) * 1000.0f / (now - rate_ms);
    rate_ms = now, rate_steps = steps_total;
#ifdef ESP_PLATFORM
    static uint32_t log_ms = 0;
    if (now - log_ms >= 60000) {
      log_ms = now, ESP_LOGI("lenia", "mode %d, %.1f steps/s", (int) mode, rate);
      ESP_LOGI("lenia", "step %.1f ms, draw %.1f ms, target %d/s, internal free %u", step_us / 1000.0f,
               draw_us / 1000.0f, SPEEDS[spd], (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
#endif
  }
  if (menu) {
    if (ui_dirty) draw_menu(), present(), ui_dirty = false;
    return;
  }
#ifndef ESP_PLATFORM
  advance();
#endif
  if (mode == EVOLVE) {
    if (evo_dirty && now - last_evo_save > 600000) {
      Lock lock;
      save_evo();
    }
    if (card >= 0 && now - card_ms > 30000) card = -1, ui_dirty = true;
    if (evo_page == 1) {
      if (ui_dirty || now - rank_ms >= 1000) {
        Lock lock;
        draw_ranking();
        rank_ms = now, ui_dirty = false;
      }
      present();
      return;
    }
  }
  if (!fresh && !ui_dirty) return;  // nothing new to show
  {
    Lock lock;
    memcpy(view, img, 128 * 128);
    fresh = false;
  }
  ui_dirty = false;
  uint32_t t0 = esphome::micros();
  draw_field();
  if (mode == EVOLVE) {
    draw_arenas();
    if (card >= 0) draw_card();
  } else draw_world_bands();
  present();
  draw_us = (draw_us * 7 + (esphome::micros() - t0)) / 8;
}
inline void update(const std::string &) {}
inline std::string report() {
  char t[200];
  if (mode == EVOLVE) {
    int alive = 0;
    for (int k = 0; k < NAR; k++) alive += AR[k].v.cause == LIVING && AR[k].w.mass > 2;
    snprintf(t, sizeof t, "mode %d steps %u births %u deaths %u alive %d best %u", (int) mode, (unsigned) evo_steps,
             (unsigned) births, (unsigned) deaths, alive, (unsigned) (nhall ? hall[0].age : 0));
  } else {
    snprintf(t, sizeof t, "mode %d steps %u mass %.1f travel %.1f at %.1f %.1f", (int) mode, (unsigned) g_steps,
             G.mass, g_travel, g_lx, g_ly);
  }
  return t;
}
inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  evo_pref = esphome::global_preferences->make_preference<EvoSave>(EVO_MAGIC);
  fft_init(F128, 128);
  fft_init(F64, 64);
  S = (Cpx *) fast_alloc(128 * 65 * sizeof(Cpx));
  zrow = (Cpx *) fast_alloc(128 * sizeof(Cpx));
  zrow2 = (Cpx *) fast_alloc(128 * sizeof(Cpx));
  kbuf = (float *) slow_alloc(128 * 128 * 4);
  cosn = (float *) fast_alloc(192 * 4);
  sinn = (float *) fast_alloc(192 * 4);
  for (int i = 0; i < 128; i++) cosn[i] = cosf(2 * LPI * i / 128), sinn[i] = sinf(2 * LPI * i / 128);
  for (int i = 0; i < 64; i++) cosn[128 + i] = cosf(2 * LPI * i / 64), sinn[128 + i] = sinf(2 * LPI * i / 64);
  img = (uint8_t *) slow_alloc(128 * 128);
  view = (uint8_t *) slow_alloc(128 * 128);
  blur = (uint8_t *) slow_alloc(128 * 128);
  comb_buf = (uint8_t *) slow_alloc(128 * 128);
  glow_tmp = (uint16_t *) slow_alloc(128 * 128 * 2);
  world_alloc(G, 128);
  for (int k = 0; k < NAR; k++) world_alloc(AR[k].w, AN);
  for (int i = 0; i < NSPECIES; i++) {
    if (is_mover(i)) school_list[nschool++] = i;
    if (SPECIES[i].soup) soup_list[nsoup++] = i;
  }
  Save s{};
  if (pref.load(&s) && s.magic == MAGIC) {
    mode = (Mode) (s.mode < NMODES ? s.mode : 0);
    palette = s.palette % NPAL, gal = s.gallery % NSPECIES, soup_sp = s.soup % nsoup, school_sp = s.school % nschool;
    spd = std::min<int>(s.speed, NSPEED - 1);
  }
  build_palette(palette);
  evo_start(!load_evo());
  start_scene();
  if (mode == EVOLVE) compose_arenas();
  else compose_world();
  fresh = true;
#ifdef ESP_PLATFORM
  ESP_LOGI("lenia", "internal RAM: spectrum %d, kernel %d, growth %d; %u bytes left", !esp_ptr_external_ram(S),
           !esp_ptr_external_ram(G.khat), !esp_ptr_external_ram(G.lut),
           (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  mtx = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(sim_task, "lenia", 8192, nullptr, 1, nullptr, 0);
#endif
}

}  // namespace lenia
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
