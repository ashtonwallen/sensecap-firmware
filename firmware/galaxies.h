// Galaxy Collisions: pairs of real galaxies pulling each other apart, worked out on the chip star by star, from before
// they met until today, and then the photograph of the same pair in the same place.
//
// Touch: tap = on to today and the photograph, then back and forth between model and photograph; swipe left/right = next
// or previous pair; swipe up/down = faster or slower; drag slowly = turn the model (it turns back by itself); hold =
// menu. Pair, speed and order are kept across restarts. Everything is in the program; no PC is needed.
//
// The model is JSPAM (Wallin, Holincheck and Harvey, https://github.com/jfwallin/JSPAM, Academic Free License 3.0), with
// the parameters volunteers of Galaxy Zoo: Mergers arrived at (Holincheck et al. 2016). This is a modified version: the
// stars are moved by leapfrog steps and a table in place of the published fourth-order steps. companion/tools/
// galaxies_model.py has both and the tests compare them. Each star feels the pull of both galaxies (disc, halo and
// bulge) and no star pulls on anything.
//   Copyright 2008 John Wallin; 2008 Anthony Holincheck; 1987, 1989 Starchild Software.
//
// How it keeps up. A star is six numbers in PSRAM. On a time step (six a second) both cores walk through them, give each
// star its push and note where on the screen it is and how it moves there, in a third of the memory. In every frame its
// place between two steps goes on a list as one word. The list is sorted by bands of 8 rows, and each band is put
// together in internal RAM: starlight is added up, one sum for each galaxy, the glow of the last frame is laid over it,
// and tables turn the two sums into colour. The glow is the same light in cells of 8 x 8 pixels, blurred near and wide.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "galaxies_data.h"
#include "galaxies_font.h"
#include "esp_jpeg_dec.h"
#include "esp_random.h"
#include "esphome/core/preferences.h"
#ifdef ESP_PLATFORM
#include "esphome/core/log.h"
#include "esp_attr.h"
#include "installing.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
// Compiled -O2 with the inner loops in IRAM, as inktank.h does: flash code runs through a cache the display shares.
#define GX_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define GX_HOT inline
#endif
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>

// The photographs and paths, put in the program as they are. The assembler looks for the file from the folder the
// compiler runs in: ESPHome's build folder, next to the src folder that galaxies.yaml's includes are copied to.
#ifdef _WIN32
__asm__(".section .rdata,\"dr\"\n.balign 16\n.globl galaxies_bin\ngalaxies_bin:\n.incbin \"galaxies/galaxies.bin\"\n.text\n");
#else
__asm__(".section .rodata.galaxies_bin,\"a\"\n.balign 16\n.globl galaxies_bin\ngalaxies_bin:\n"
        ".incbin \"../src/galaxies/galaxies.bin\"\n"
        ".previous\n");
#endif
extern "C" const uint8_t galaxies_bin[];

namespace galaxies {
using namespace px;
#define GX_INLINE __attribute__((always_inline)) inline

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

// ---- choices -----------------------------------------------------------------------------------------------------------
static const int NSPEED = 3, NORDER = 3;
static const float SPEEDS[NSPEED] = {3, 6, 10};  // time steps a second; a step is about 1.7 million years
static const char *SPEED_NAMES[NSPEED] = {"SLOW", "MEDIUM", "FAST"};
enum Order : uint8_t { IN_ORDER, SHUFFLE, ONE_PAIR };
static const char *ORDER_NAMES[NORDER] = {"IN ORDER", "SHUFFLE", "ONE PAIR"};
struct Save {
  uint32_t magic;
  uint8_t pair, speed, order, spare;
};
static const uint32_t MAGIC = 0x474C5831;  // GLX1
inline esphome::ESPPreferenceObject pref;
inline Save opt{MAGIC, 0, 1, IN_ORDER, 0};
inline void save() { pref.save(&opt); }

// ---- stars ---------------------------------------------------------------------------------------------------------------
static const int NSTAR = 18000, PIECE = 400;
static const float STEP = 0.02f;   // the published time step
struct Star {
  float x, y, z, vx, vy, vz;       // places at step k, speeds half a step later
};
struct Pull {
  float a, b;
};
struct Kick {                      // what a step is the same for every star
  float x, y, z, px, py, pz, keep;  // the second galaxy; its pull on the first; what the friction leaves
};
inline Star *stars = nullptr;
inline Pull *pull = nullptr;
inline const float *path = nullptr;  // {x, y, z, friction} of the second galaxy for each step
inline int first_n = 0;              // stars of the first galaxy
static const int MAXKICK = 8;
inline Kick kicks[MAXKICK];
inline int nkick = 0;
inline float mass_now[2];
inline int part = 0;                 // how far between two steps this frame is, 0..256

// The pull of a galaxy of mass 1 over the distance, by the square of the distance: the top bits of a float number count
// the pieces, 32 to a doubling.
GX_INLINE float over_r(float r2) {
  int32_t k;
  memcpy(&k, &r2, 4);
  k = (k >> 18) - PIECE_LOW;
  k = k < 0 ? 0 : k >= PIECES ? PIECES - 1 : k;
  return pull[k].a + pull[k].b * r2;
}
inline Kick kick_of(const Pair &p, int step) {
  const float *c = path + step * 4, g = p.mass[1] * over_r(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
  return {c[0], c[1], c[2], g * c[0], g * c[1], g * c[2], c[3]};
}
GX_INLINE void push(Star &s, const Kick &k, float m1, float m2, float h, float keep) {
  const float dx = s.x - k.x, dy = s.y - k.y, dz = s.z - k.z;
  const float g1 = m1 * over_r(s.x * s.x + s.y * s.y + s.z * s.z), g2 = m2 * over_r(dx * dx + dy * dy + dz * dz);
  s.vx = (s.vx - h * (g1 * s.x + g2 * dx + k.px)) * keep;
  s.vy = (s.vy - h * (g1 * s.y + g2 * dy + k.py)) * keep;
  s.vz = (s.vz - h * (g1 * s.z + g2 * dz + k.pz)) * keep;
}

// ---- view ----------------------------------------------------------------------------------------------------------------
inline float yaw = 0, pitch = 0;     // turned by hand, radians
struct Aim {
  float xx, xy, xz, x0, yx, yy, yz, y0;  // model to screen, in sixteenths of a pixel
};
inline Aim aim;
inline void set_aim(const Pair &p) {
  const float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch), k = p.scale * 16;
  const float mid = path[p.steps * 4 + 2] / 2;  // turned about the middle of the picture, between the two
  // to north up, then turned about the upright and the level line
  const float ax = cy * p.turn_c, ay = cy * p.turn_s, az = sy;
  const float bx = -cp * p.turn_s + sp * sy * p.turn_c, by = cp * p.turn_c + sp * sy * p.turn_s, bz = -sp * cy;
  aim = {k * ax, k * ay, k * az, 240 * 16 - k * (cy * p.x + sy * mid),
         -k * bx, -k * by, -k * bz, 240 * 16 + k * (cp * p.y + sp * sy * p.x - sp * cy * mid)};
}

// ---- lists of dots ---------------------------------------------------------------------------------------------------------
// A dot is one word: y and x in sixteenths of a pixel (13 bits each), how bright (3 bits), which galaxy (1 bit).
static const int BAND = 8, NBANDS = H / BAND;
struct Pile {                        // what one core has found this frame
  uint32_t *dots = nullptr;
  int n = 0;
  int count[NBANDS + 1];
};
inline Pile piles[2];
inline uint32_t *sorted = nullptr;
struct Spot {                        // a star on the screen at the last step, and how far it goes until the next: 1/16 pixel
  int16_t x, y, dx, dy;
};
inline Spot *spots = nullptr;
inline bool respot = true;           // the view has changed, so they are worked out anew
GX_INLINE int16_t short_of(float v) { return (int16_t) (v < -30000 ? -30000 : v > 30000 ? 30000 : v); }
inline uint32_t band_at[NBANDS + 1], sort_at[2][NBANDS + 1];

// Moves stars on by the steps set in `kicks`, if any, and lists where they are in this frame.
GX_HOT void fly(int from, int to, Pile *pile) {
  const float m1 = mass_now[0], m2 = mass_now[1];
  const Aim a = aim;
  const int nk = nkick, t = part;
  const bool whole = nk || respot;
  uint32_t *out = pile ? pile->dots + pile->n : nullptr;
  for (int i = from; i < to; i++) {
    const bool second = i >= first_n;
    if (whole) {
      Star &s = stars[i];
      for (int k = 0; k < nk; k++) {
        s.x += STEP * s.vx, s.y += STEP * s.vy, s.z += STEP * s.vz;
        push(s, kicks[k], m1, m2, STEP, second ? kicks[k].keep : 1);
      }
      if (!pile) continue;
      spots[i] = {short_of(a.x0 + a.xx * s.x + a.xy * s.y + a.xz * s.z), short_of(a.y0 + a.yx * s.x + a.yy * s.y + a.yz * s.z),
                  short_of(STEP * (a.xx * s.vx + a.xy * s.vy + a.xz * s.vz)), short_of(STEP * (a.yx * s.vx + a.yy * s.vy + a.yz * s.vz))};
    }
    const Spot p = spots[i];
    const int sx = p.x + (p.dx * t >> 8), sy = p.y + (p.dy * t >> 8);
    if ((unsigned) sx >= (W - 1) * 16 || (unsigned) sy >= (H - 1) * 16) continue;
    const int lit = i & 15 ? i & 3 ? 2 : 3 : 7;  // most alike, some brighter, a few that stand out
    *out++ = (uint32_t) sy << 19 | sx << 6 | lit << 1 | second;
    pile->count[sy >> 7]++;
    if ((sy & 127) > 112) pile->count[(sy >> 7) + 1]++;  // reaches into the next band
  }
  if (pile) pile->n = out - pile->dots;
}
GX_HOT void sort_dots(const Pile &p, uint32_t *at) {
  for (const uint32_t *d = p.dots, *end = d + p.n; d < end; d++) {
    const uint32_t w = *d, b = w >> 26;
    sorted[at[b]++] = w;
    if ((w >> 19 & 127) > 112) sorted[at[b + 1]++] = w;
  }
}

// ---- light to colour -------------------------------------------------------------------------------------------------------
// Light is added up in words: the first galaxy in the low half, the second in the high half. 64 = one plain star on one
// pixel, were it all in one. A table for each galaxy gives its colour, red, green and blue 10 bits apart.
static const uint32_t HALVES = 0x1FFF1FFFu;
static const int LIGHT = 1024, CELL = 8, NC = W / CELL;
inline uint32_t *tones[2] = {}, *kernel = nullptr;
inline uint32_t *sums[2] = {};       // one band of light for each core
inline uint16_t *strips[2] = {};     // one band of pixels for each core
inline uint32_t *cells = nullptr, *wide = nullptr, *glow = nullptr;
inline uint32_t dither[4][4];
inline float gain_now = -1;
static const float TINT[2][3] = {{1.00f, 0.48f, 0.15f}, {0.15f, 0.49f, 1.10f}};  // amber and ice blue: first light,
static const float FULL[2][3] = {{1.00f, 0.85f, 0.60f}, {0.62f, 0.86f, 1.00f}};  // and where it is brightest
inline float shine[2] = {1, 1};
inline void build_tones(float gain) {
  if (gain == gain_now) return;
  gain_now = gain;
  for (int g = 0; g < 2; g++)
    for (int i = 0; i < LIGHT; i++) {
      const float x = shine[g] * i / 64;
      uint32_t c = 0;
      for (int k = 0; k < 3; k++) c = c << 10 | (uint32_t) (255 * gain * FULL[g][k] * (1 - expf(-x * TINT[g][k] / FULL[g][k])));
      tones[g][i] = c;
    }
}
GX_HOT void add_dots(const uint32_t *d, const uint32_t *end, uint32_t *sum, int band) {
  uint32_t *cell = cells + band * NC;
  for (; d < end; d++) {
    const uint32_t w = *d, x = w >> 6 & 8191, y = w >> 19, k = kernel[(y & 15) << 4 | (x & 15)];
    const uint32_t lit = (w >> 1 & 7) << ((w & 1) << 4);
    const int row = (int) (y >> 4) - band * BAND;
    uint32_t *o = sum + row * W + (x >> 4);
    if (row >= 0) {
      o[0] += (k & 255) * lit, o[1] += (k >> 8 & 255) * lit;
      cell[x >> 7] += lit;
    }
    if (row < BAND - 1) o[W] += (k >> 16 & 255) * lit, o[W + 1] += (k >> 24) * lit;
  }
}
// The bright middle of each galaxy, where the model has a bulge that pulls but no stars of its own.
struct Heart {
  float x, y, r;
};
inline Heart hearts[2];
inline uint16_t *heart_light = nullptr;  // by the square of the distance, 40 to a radius squared
inline void add_hearts(uint32_t *sum, int band) {
  for (int g = 0; g < 2; g++) {
    const Heart &h = hearts[g];
    const int reach = (int) (h.r * 5), y0 = band * BAND;
    if (h.y + reach < y0 || h.y - reach > y0 + BAND) continue;
    const int x0 = std::max(0, (int) h.x - reach), x1 = std::min(W, (int) h.x + reach + 1);
    const float s = 1 / (h.r * h.r);
    for (int j = 0; j < BAND; j++) {
      const float dy = y0 + j - h.y;
      for (int x = x0; x < x1; x++) {
        const float dx = x - h.x, q = (dx * dx + dy * dy) * s;
        if (q < 25) sum[j * W + x] += (uint32_t) heart_light[(int) (q * 40)] << (g * 16);
      }
    }
  }
}
GX_HOT void colour_row(const uint32_t *sum, const uint32_t *line, const uint32_t *dit, uint16_t *out) {
  const uint32_t *ta = tones[0], *tb = tones[1];
  for (int q = 0; q < W / 4; q++, sum += 4, out += 4) {
    const uint32_t l0 = line[(q + 1) >> 1], l1 = line[((q + 1) >> 1) + 1];
    if (!(l0 | l1 | sum[0] | sum[1] | sum[2] | sum[3])) {
      ((uint32_t *) out)[0] = ((uint32_t *) out)[1] = 0;
      continue;
    }
    const uint32_t d = l1 - l0;  // both halves at once: what one borrows from the other comes back in the sum
    uint32_t s = l0 * 8 + (q & 1 ? 0 : 4 * d);
    for (int i = 0; i < 4; i++, s += d) {
      const uint32_t w = sum[i] + (s >> 3 & HALVES);
      uint32_t a = w & 0xFFFF, b = w >> 16;
      if (a >= LIGHT) a = LIGHT - 1;
      if (b >= LIGHT) b = LIGHT - 1;
      uint32_t c = ta[a] + tb[b] + dit[i];
      const uint32_t over = c & 0x10040100u;
      c |= over - (over >> 8);
      const uint32_t v = (c >> 12 & 0xF800) | (c >> 7 & 0x7E0) | (c >> 3 & 0x1F);
      out[i] = (uint16_t) (v >> 8 | v << 8);
    }
  }
}
// One pass of a blur along a line and back: every cell takes a part of the last one. Works on both halves at once.
GX_INLINE uint32_t ease(uint32_t was, uint32_t in, int by, uint32_t mask) {
  return was - (was >> by & mask) + (in >> by & mask);
}
inline void blur(uint32_t *c, int by) {
  const uint32_t part_ = 0xFFFFu >> by, mask = part_ << 16 | part_;
  for (int y = 0; y < NC; y++) {
    uint32_t *r = c + y * NC, v = 0;
    for (int x = 0; x < NC; x++) r[x] = v = ease(v, r[x], by, mask);
    v = 0;
    for (int x = NC - 1; x >= 0; x--) r[x] = v = ease(v, r[x], by, mask);
  }
  for (int y = 1; y < NC; y++)
    for (uint32_t *r = c + y * NC, *e = r + NC; r < e; r++) *r = ease(r[-NC], *r, by, mask);
  for (int y = NC - 2; y >= 0; y--)
    for (uint32_t *r = c + y * NC, *e = r + NC; r < e; r++) *r = ease(r[NC], *r, by, mask);
}
GX_HOT void make_glow() {
  for (int i = 0; i < NC * NC; i++) {  // brought to a range where little is lost to rounding
    uint32_t a = cells[i] & 0xFFFF, b = cells[i] >> 16;
    a = a > 2047 ? 2047 : a, b = b > 2047 ? 2047 : b;
    cells[i] = wide[i] = b << 21 | a << 5;
  }
  blur(cells, 1), blur(cells, 1), blur(wide, 2), blur(wide, 2);  // twice each, or the glow has corners
  for (int i = 0; i < NC * NC; i++) {
    const uint32_t n = cells[i], w = wide[i];
    uint32_t a = (n & 0xFFFF) * 3 / 256 + (w & 0xFFFF) * 3 / 256, b = (n >> 16) * 3 / 256 + (w >> 16) * 3 / 256;
    a = a > 2 ? a - 2 : 0, b = b > 2 ? b - 2 : 0;  // the far ends cut off, so the sky stays black
    glow[i] = (b > 1000 ? 1000 : b) << 16 | (a > 1000 ? 1000 : a);
    cells[i] = 0;
  }
}

// ---- photograph --------------------------------------------------------------------------------------------------------------
inline uint16_t *photo = nullptr;
inline int photo_of = -1, photo_row = 0;  // whose it is; rows decoded so far
inline bool photo_bad = false;
inline jpeg_dec_handle_t decoder = nullptr;
inline jpeg_dec_io_t jpeg_io;
inline int jpeg_block = 0;
inline uint8_t *jpeg_rgb = nullptr;
inline bool photo_ready(int pair) { return photo_of == pair && photo_row >= H && !photo_bad; }
// Decodes the next 8 or 16 rows, so that the picture keeps moving meanwhile.
inline void load_photo(int pair) {
  if (photo_of != pair) {
    if (decoder) jpeg_dec_close(decoder);
    decoder = nullptr, photo_of = pair, photo_row = 0;
    jpeg_dec_config_t c = DEFAULT_JPEG_DEC_CONFIG();
    c.block_enable = true;
    jpeg_io = {};
    jpeg_io.inbuf = (uint8_t *) galaxies_bin + PAIRS[pair].photo, jpeg_io.inbuf_len = PAIRS[pair].photo_len;
    jpeg_dec_header_info_t info{};
    int block = 0;
    photo_bad = jpeg_dec_open(&c, &decoder) != JPEG_ERR_OK || jpeg_dec_parse_header(decoder, &jpeg_io, &info) != JPEG_ERR_OK ||
                info.width != W || info.height != H || jpeg_dec_get_outbuf_len(decoder, &block) != JPEG_ERR_OK;
    if (!photo_bad && block > jpeg_block) {
      if (jpeg_rgb) heap_caps_free(jpeg_rgb);
      jpeg_rgb = (uint8_t *) heap_caps_aligned_alloc(16, block, MALLOC_CAP_SPIRAM), jpeg_block = block;
    }
    photo_bad = photo_bad || !jpeg_rgb;
    return;
  }
  if (photo_bad || photo_row >= H) return;
  jpeg_io.outbuf = jpeg_rgb;
  if (jpeg_dec_process(decoder, &jpeg_io) != JPEG_ERR_OK) {
    photo_bad = true;
    return;
  }
  const uint8_t *in = jpeg_rgb;
  for (int j = 0; j < jpeg_block / (W * 3) && photo_row < H; j++, photo_row++)
    for (int x = 0; x < W; x++, in += 3) {
      uint32_t c = ((uint32_t) in[0] << 20 | (uint32_t) in[1] << 10 | in[2]) + dither[photo_row & 3][x & 3];
      const uint32_t over = c & 0x10040100u;
      c |= over - (over >> 8);
      const uint32_t v = (c >> 12 & 0xF800) | (c >> 7 & 0x7E0) | (c >> 3 & 0x1F);
      photo[photo_row * W + x] = (uint16_t) (v >> 8 | v << 8);
    }
  if (photo_row >= H) jpeg_dec_close(decoder), decoder = nullptr;
}

// ---- lettering over the picture ------------------------------------------------------------------------------------------------
// Two strips, top and bottom, a byte a pixel: colour number << 4 | strength. The main loop draws the spare one and hands
// it over. `ends` holds where each row's lettering starts and stops, left and right half apart, so the rest is skipped.
static const int TOP_H = 92, BOT_H = 64, BOT_Y = H - BOT_H, OROWS = TOP_H + BOT_H;
enum Ink { I_BLACK, I_WHITE, I_DIM, I_FIRST, I_SECOND, NINK };
static const uint32_t SPREAD = 0x07E0F81Fu;
inline uint32_t inks[NINK];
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
GX_INLINE uint32_t bswap(uint32_t c) { return (c >> 8 & 0xFF) | (c & 0xFF) << 8; }
// Mixes a spread-out colour into a pixel as the panel keeps it, a = 0..32.
GX_INLINE uint16_t over(uint16_t px_, uint32_t c, uint32_t a) {
  uint32_t p = bswap(px_);
  p = (p | p << 16) & SPREAD;
  p = (p + ((c - p) * a >> 5)) & SPREAD;
  p |= p >> 16;
  return (uint16_t) bswap(p & 0xFFFF);
}
GX_HOT void letter_run(const uint8_t *src, uint16_t *out, int from, int to) {
  for (int k = from; k < to; k++) {
    const int v = src[k];
    if (v) out[k] = over(out[k], inks[v >> 4], ((v & 15) * 34 + 8) >> 4);
  }
}
GX_HOT void fade_row(const uint16_t *pic, uint16_t *out, uint32_t a) {
  for (int k = 0; k < W; k++) {
    uint32_t c = bswap(pic[k]);
    out[k] = over(out[k], (c | c << 16) & SPREAD, a);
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
inline int say(int x, int y, const std::string &s, Font f, int ink, Side side = LEFT) {  // gives where the text ends
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  letters(x, y, s, f, [](int i, int j, int a) {  // a dark edge first, so letters hold over stars
    for (int v = -2; v <= 2; v++)
      for (int u = -2; u <= 2; u++) ov_put(i + u, j + v, I_BLACK, a * (abs(u) + abs(v) > 2 ? 5 : 10) >> 4);
  });
  letters(x, y, s, f, [ink](int i, int j, int a) { ov_put(i, j, ink, a); });
  return x + width(s, f);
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

// ---- the run --------------------------------------------------------------------------------------------------------------------
enum Stage { LEAVE, PREPARE, RUN, TODAY };
inline Stage stage = PREPARE;
inline int cur = 0, want = 0;         // the pair on screen; the one to come
inline int step = -1;                 // time steps done; -1: the stars aren't laid out yet
inline float ahead = 0;               // and the part of the next one
inline bool rush = false;             // a tap: on to today as fast as it goes
inline float gain = 0, mixed = 0;     // how bright the model is; how much of the photograph shows
inline float today_s = 0;             // seconds since the run got to today
inline int by_hand = -1;              // a tap has chosen the model (0) or the photograph (1)
inline float hand_s = 0;
inline uint32_t turn_ms = 0;
inline bool turning = false;
// After a run: the model stands, the photograph, the model once more, the photograph, and on to the next pair.
static const float PHOTO_1 = 2.5f, MODEL_2 = 15, PHOTO_2 = 20, NEXT = 32, HAND_S = 45, TURN_BACK_MS = 6000;

inline int next_pair(int by) {
  if (opt.order == SHUFFLE && NPAIR > 1) return (cur + 1 + esp_random() % (NPAIR - 1)) % NPAIR;
  return (cur + by + NPAIR) % NPAIR;
}
inline void go_to(int pair) { want = pair, stage = LEAVE; }
inline float toward(float v, float to, float by) { return v < to ? std::min(to, v + by) : std::max(to, v - by); }
inline float smooth(float t) { return t * t * (3 - 2 * t); }

GX_INLINE uint32_t scramble(uint32_t v) {
  v ^= v >> 16, v *= 0x45D9F3Bu, v ^= v >> 16, v *= 0x45D9F3Bu, v ^= v >> 16;
  return v;
}
// Stars on circles in each galaxy's tilted disc, all with the speed that keeps them there.
inline void lay_out(const Pair &p, int from, int to) {
  float c[2][4];
  for (int g = 0; g < 2; g++) c[g][0] = cosf(p.theta[g]), c[g][1] = sinf(p.theta[g]), c[g][2] = cosf(p.phi[g]), c[g][3] = sinf(p.phi[g]);
  const Kick k0 = kick_of(p, 0);
  for (int i = from; i < to; i++) {
    const int g = i >= first_n;
    const float hole = std::max(std::min(0.05f, 0.1f * p.size[g]), 0.075f * p.size[g]);
    const float r = hole + (p.size[g] - hole) * (scramble(i * 2 + 1) >> 8) / 16777216.0f;
    const float turn = (scramble(i * 2 + 2) >> 8) * (6.2831853f / 16777216.0f), s = sinf(turn), q = cosf(turn);
    const float speed = r * sqrtf(p.mass[g] * over_r(r * r));
    const float *t = c[g];
    auto tilt = [t](float x, float y, float *o) {
      const float u = x * t[0];
      o[0] = u * t[2] - y * t[3], o[1] = u * t[3] + y * t[2], o[2] = -x * t[1];
    };
    float at[3], v[3];
    tilt(q * r, s * r, at), tilt(-speed * s, speed * q, v);
    if (g)
      for (int k = 0; k < 3; k++) at[k] += path[k], v[k] += p.vel[k];
    stars[i] = {at[0], at[1], at[2], v[0], v[1], v[2]};
    push(stars[i], k0, p.mass[0], p.mass[1], STEP / 2, g ? 1 - STEP / 2 * k0.keep : 1);  // speeds half a step ahead
  }
}
inline void start_pair() {
  const Pair &p = PAIRS[cur];
  path = (const float *) (galaxies_bin + p.path);
  mass_now[0] = p.mass[0], mass_now[1] = p.mass[1];
  // The heavier galaxy gets more stars, but neither so few that it looks empty.
  const float a = sqrtf(p.mass[0]), share = std::max(0.36f, std::min(0.64f, a / (a + sqrtf(p.mass[1]))));
  first_n = (int) (NSTAR * share);
  // In a small disc the stars lie closer, so each gives less.
  for (int g = 0; g < 2; g++) shine[g] = 1.35f * std::max(0.45f, std::min(1.1f, powf(p.size[g] * p.scale / 80, 0.8f)));
  gain_now = -1;
  yaw = pitch = 0, ahead = 0, rush = false;
}

// ---- a frame --------------------------------------------------------------------------------------------------------------------
enum Job { LAY_OUT, FLY, FLY_BLIND, SORT, BANDS };
inline Job job = LAY_OUT;
inline std::atomic<int> next_piece{1 << 30};
static const int CLOSED = 1 << 30;    // between jobs there is nothing to take
inline int pieces = 0;
inline uint32_t fade = 0;             // of the photograph, 0..32

struct Span {
  int16_t a, b;
};
inline Span lit_span[NBANDS];         // what of each band on the panel isn't black, in columns of 32 pixels
// Sends the strip to the panel, without the black at its ends if the panel is black there already: much of the sky is
// empty, and the panel's memory is the slowest part of a frame.
inline void flush(int b, uint16_t *strip) {
  static const int COL = 32;
  auto blank = [strip](int c) {
    for (int j = 0; j < BAND; j++)
      for (const uint32_t *w = (const uint32_t *) (strip + j * W + c * COL), *e = w + COL / 2; w < e; w++)
        if (*w) return false;
    return true;
  };
  int a = 0, z = W / COL;
  while (a < z && blank(a)) a++;
  while (z > a && blank(z - 1)) z--;
  const Span was = lit_span[b];
  lit_span[b] = {(int16_t) a, (int16_t) z};
  if (was.b > was.a) a = a < z ? std::min<int>(a, was.a) : was.a, z = std::max<int>(z, was.b);
  if (a >= z) return;
  const int x0 = a * COL, w = (z - a) * COL;
  if (w < W)
    for (int j = 0; j < BAND; j++) memmove(strip + j * w, strip + j * W + x0, w * 2);
#ifdef ESP_PLATFORM
  if (!installing) panel->draw_pixels_at(x0, b * BAND, w, BAND, (const uint8_t *) strip, esphome::display::COLOR_BITNESS_565, true);
#else
  for (int j = 0; j < BAND; j++)
    for (int i = 0; i < w; i++) buf[(b * BAND + j) * W + x0 + i] = (uint16_t) bswap(strip[j * w + i]);
#endif
}
static const int LINE_X = 14, LINE_W = 452, LINE_Y = 466;
inline void draw_line(uint16_t *strip, int y0) {  // the time line: how far the run has come, and the closest approach
  const Pair &p = PAIRS[cur];
  if (y0 > LINE_Y + 6 || y0 + BAND <= LINE_Y - 6) return;
  auto at = [&p](float s) { return LINE_X + (int) (LINE_W * std::max(0.0f, std::min(1.0f, (s - p.start) / (p.steps - p.start)))); };
  const int now = at(step + ahead), near = at(p.near);
  const uint32_t shown = (32 - fade) * (gain > 0 ? 1 : 0);
  auto dot = [&](int x, int y, int ink, int a) {
    if (y >= y0 && y < y0 + BAND && x >= 0 && x < W) strip[(y - y0) * W + x] = over(strip[(y - y0) * W + x], inks[ink], a * shown >> 5);
  };
  for (int x = LINE_X; x < LINE_X + LINE_W; x++)
    for (int y = LINE_Y; y < LINE_Y + 2; y++) dot(x, y, I_DIM, x <= now ? 28 : 9);
  for (int y = LINE_Y - 4; y < LINE_Y + 6; y++) dot(near, y, I_DIM, 24), dot(near + 1, y, I_DIM, 24);
  for (int y = -5; y <= 5; y++)
    for (int x = -5; x <= 5; x++) {
      const float d = 4.6f - sqrtf((float) (x * x + y * y));
      if (d > 0) dot(now + x, LINE_Y + y, I_WHITE, (int) (32 * std::min(1.0f, d)));
    }
}
inline void draw_band(int b, int core) {
  const int y0 = b * BAND;
  uint16_t *strip = strips[core];
  uint32_t *sum = sums[core];
  if (fade < 32) {
    memset(sum, 0, W * BAND * 4);
    add_dots(sorted + band_at[b], sorted + band_at[b + 1], sum, b);
    add_hearts(sum, b);
    uint32_t line[NC + 2];
    for (int j = 0; j < BAND; j++) {
      // cells have their light in the middle: above it a row lies between this cell and the one over it
      const uint32_t *c0 = glow + std::max(0, j < 4 ? b - 1 : b) * NC, *c1 = glow + std::min(NC - 1, j < 4 ? b : b + 1) * NC;
      const uint32_t f = (j + 4) & 7;
      for (int i = 0; i < NC; i++) line[i + 1] = (c0[i] * (8 - f) + c1[i] * f) >> 3 & HALVES;
      line[0] = line[1], line[NC + 1] = line[NC];
      colour_row(sum + j * W, line, dither[(y0 + j) & 3], strip + j * W);
      if (fade) fade_row(photo + (y0 + j) * W, strip + j * W, fade);
    }
  } else {
    memcpy(strip, photo + y0 * W, W * BAND * 2);
  }
  if (fade < 32) draw_line(strip, y0);
  const int which = ov_shown;
  for (int y = y0; y < y0 + BAND; y++) {
    const int r = y < TOP_H ? y : y >= BOT_Y ? TOP_H + y - BOT_Y : -1;
    if (r < 0) continue;
    const Ends &e = ends[which][r];
    const uint8_t *src = overlay[which] + r * W;
    if (e.b > e.a) letter_run(src, strip + (y - y0) * W, e.a, e.b);
    if (e.d > e.c) letter_run(src, strip + (y - y0) * W, e.c, e.d);
  }
  flush(b, strip);
}
// A job is cut into small pieces and each core takes the next one when it is ready: core 1 also runs the main loop, so
// it can't be counted on for half.
inline void do_share(int core) {
  for (int i; (i = next_piece++) < pieces;) {
    if (job == BANDS) draw_band(i, core);
    else if (job == SORT) sort_dots(piles[i], sort_at[i]);
    else if (job == LAY_OUT) lay_out(PAIRS[cur], i * PIECE, std::min(NSTAR, (i + 1) * PIECE));
    else if (job == FLY && !i) make_glow();  // from the light of the last frame
    else if (job == FLY) fly((i - 1) * PIECE, std::min(NSTAR, i * PIECE), &piles[core]);
    else fly(i * PIECE, std::min(NSTAR, (i + 1) * PIECE), nullptr);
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
  pieces = j == SORT ? 2 : j == BANDS ? NBANDS : (NSTAR + PIECE - 1) / PIECE + (j == FLY);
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
inline void set_kicks(int n) {        // the next n steps
  const Pair &p = PAIRS[cur];
  nkick = n;
  for (int k = 0; k < n; k++) {
    kicks[k] = kick_of(p, step + 1 + k);
    kicks[k].keep = 1 - STEP * kicks[k].keep;
  }
  step += n;
}
inline void paint_model() {
  const Pair &p = PAIRS[cur];
  struct Moment {
    int pair, step;
    float ahead, yaw, pitch;
  };
  static Moment drawn{-1, 0, 0, 0, 0};
  const Moment now{cur, step, ahead, yaw, pitch};
  if (!memcmp(&now, &drawn, sizeof now)) return make_glow();  // while it only fades, the sorted dots are still good
  respot = now.pair != drawn.pair || now.step != drawn.step || yaw != drawn.yaw || pitch != drawn.pitch;
  drawn = now;
  set_aim(p);
  part = (int) (ahead * 256);
  for (Pile &q : piles) q.n = 0, memset(q.count, 0, sizeof q.count);
  together(FLY);
  nkick = 0;
  uint32_t at = 0;
  for (int b = 0; b < NBANDS; b++) {
    band_at[b] = at;
    for (int k = 0; k < 2; k++) sort_at[k][b] = at, at += piles[k].count[b];
  }
  band_at[NBANDS] = at, sort_at[0][NBANDS] = sort_at[1][NBANDS] = at;
  together(SORT);
  const float *c0 = path + step * 4, *c1 = path + std::min<int>(step + 1, p.steps) * 4;
  float c[3];
  for (int k = 0; k < 3; k++) c[k] = c0[k] + (c1[k] - c0[k]) * ahead;
  hearts[0] = {aim.x0 / 16, aim.y0 / 16, 0};
  hearts[1] = {(aim.x0 + aim.xx * c[0] + aim.xy * c[1] + aim.xz * c[2]) / 16, (aim.y0 + aim.yx * c[0] + aim.yy * c[1] + aim.yz * c[2]) / 16, 0};
  for (int g = 0; g < 2; g++) hearts[g].r = std::max(1.6f, std::min(7.0f, 0.055f * p.size[g] * p.scale));
}
// Moves the run on by dt seconds. False while there is nothing new to draw.
inline bool advance(float dt) {
  const Pair &p = PAIRS[cur];
  if (stage == LEAVE) {
    rush = false;
    gain = mixed >= 1 ? 0 : toward(gain, 0, dt / 0.35f);
    if (mixed < 1 && mixed > 0) mixed = toward(mixed, 0, dt / 0.35f);
    if (gain > 0 || (mixed > 0 && mixed < 1)) return true;
    stage = PREPARE, step = -1;
    return mixed < 1;
  }
  if (stage == PREPARE) {
    if (step < 0) {
      cur = want, start_pair();
      together(LAY_OUT);
      step = 0;
      return false;
    }
    if (step < p.start) {
      set_kicks(std::min(MAXKICK, p.start - step));
      together(FLY_BLIND);
      nkick = 0;
      return false;
    }
    stage = RUN, by_hand = -1;
  }
  if (!turning && (yaw || pitch) && esphome::millis() - turn_ms > TURN_BACK_MS) {
    const float k = expf(-3.5f * dt);
    yaw *= k, pitch *= k;
    if (fabsf(yaw) + fabsf(pitch) < 0.004f) yaw = pitch = 0;
  }
  if (stage == RUN) {
    gain = mixed > 0 ? 1 : toward(gain, 1, dt / 0.9f);
    mixed = toward(mixed, 0, dt / 2);
    if (mixed <= 0) load_photo(cur);
    int n;
    if (rush) {
      n = 6, ahead = 0;
    } else {
      ahead += std::min(dt * SPEEDS[opt.speed], (float) MAXKICK - 1);
      n = (int) ahead, ahead -= n;
    }
    n = std::min(n, p.steps - step);
    set_kicks(n);
    if (step >= p.steps) stage = TODAY, ahead = 0, today_s = rush ? PHOTO_1 - 0.6f : 0, rush = false, hand_s = 0;
    return true;
  }
  // today
  gain = 1;
  load_photo(cur);
  const bool turned = yaw || pitch;
  bool pic = today_s > PHOTO_1 && !(today_s > MODEL_2 && today_s < PHOTO_2);
  if (by_hand >= 0) {
    pic = by_hand;
    hand_s += dt;
    if (hand_s > HAND_S && !turned) go_to(opt.order == ONE_PAIR ? cur : next_pair(1));
  } else if (!turned && (photo_ready(cur) || photo_bad)) {
    today_s += dt;
    if (today_s > NEXT) go_to(opt.order == ONE_PAIR ? cur : next_pair(1));
  }
  const float was = mixed;
  mixed = toward(mixed, pic && !turned && photo_ready(cur) ? 1 : 0, dt / (turned ? 0.5f : 2));
  return mixed < 1 || was < 1;
}
inline std::atomic<bool> again{true};  // draw even if nothing moves: new lettering, or the menu has closed
inline bool paint(float dt) {
  bool fresh = advance(dt);
  if (again && (stage >= RUN || mixed >= 1)) fresh = true;
  if (!fresh) return false;
  again = false;
  fade = (uint32_t) lroundf(smooth(mixed) * 32);
  build_tones(gain);
  if (fade < 32 && step >= 0) paint_model();
  together(BANDS);
  return true;
}

// ---- lettering ---------------------------------------------------------------------------------------------------------------------
inline bool letters_dirty = true;
inline uint8_t *still = nullptr;
inline std::string was[3];
inline bool changed(int piece, const std::string &now, int x0, int y0, int x1, int y1) {
  if (was[piece] == now) return false;
  was[piece] = now;
  for (int y = y0; y < y1; y++) memset(ov_row(y) + x0, 0, x1 - x0);
  return true;
}
inline std::string grouped(int v) {  // 100000 -> 100,000
  std::string s = std::to_string(v);
  for (int i = (int) s.size() - 3; i > 0; i -= 3) s.insert(i, ",");
  return s;
}
inline std::string far_text(int mly) {
  if (mly < 1000) return std::to_string(mly) + " MILLION";
  const int tenths = (mly + 50) / 100;
  return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " BILLION";
}
static const char *CREDITS[3] = {"Legacy Surveys / D. Lang (Perimeter Institute)", "Sloan Digital Sky Survey, www.sdss.org",
                                "NASA, ESA and the Hubble Heritage Team (STScI/AURA)"};
inline std::string when() {           // to the nearest ten million years
  const Pair &p = PAIRS[cur];
  if (stage == TODAY || step < 0) return "TODAY";
  const int my = (int) lroundf((p.steps - step - ahead) * STEP * p.myr / 10) * 10;
  return std::to_string(std::max(10, my)) + " MILLION YEARS AGO";
}
inline int lettered = -1;             // the pair the words are about
inline void draw_lettering() {
  const bool pic = mixed > 0.5f;
  if (stage >= RUN && !(stage == RUN && pic)) lettered = cur;  // the old photograph keeps its words until it has gone
  ov = still;
  bool any = false;
  const bool blank = lettered < 0 || (stage == LEAVE && gain <= 0 && !pic) || (stage == PREPARE && !pic);
  const Pair &p = PAIRS[std::max(0, lettered)];
  const std::string kind = blank ? "" : pic ? "PHOTO" : "MODEL";
  if (changed(0, blank ? "" : p.title + kind, 0, 0, W, TOP_H)) {
    any = true;
    if (!blank) {
      const int x = say(14, 34, p.title, BIG, I_WHITE);
      if (*p.nick) say(x + 12, 34, p.nick, SMALL, I_DIM);
      int y = 58;
      if (*p.second) {
        const int to = say(14, y, p.first, SMALL, pic ? I_DIM : I_FIRST);
        say(to + 14, y, p.second, SMALL, pic ? I_DIM : I_SECOND), y += 21;
      } else if (*p.first) {
        say(14, y, p.first, SMALL, I_DIM), y += 21;
      }
      say(14, y, far_text(p.mly) + " LIGHT YEARS AWAY", SMALL, I_DIM);
      say(W - 14, 32, kind, SMALL, I_WHITE, RIGHT);
    }
  }
  const std::string time_ = blank ? "" : pic ? "TODAY" : when();
  if (changed(1, time_ + (pic ? CREDITS[p.from] : ""), 0, BOT_Y, W, H)) {
    any = true;
    was[2] = "";
    if (!time_.empty()) say(14, 451, time_, MID, I_WHITE);
    if (!blank && pic) say(14, 472, CREDITS[p.from], SMALL, I_DIM);
  }
  if (changed(2, blank ? "" : "B", 290, BOT_Y, W, 458) && !blank) {
    any = true;
    say(W - 14, 451, grouped(p.bar_ly) + " LIGHT YEARS", SMALL, I_DIM, RIGHT);
    const int x1 = W - 14, x0 = x1 - p.bar_px;
    auto dot = [](int x, int y) {
      for (int v = -1; v <= 1; v++)
        for (int u = -1; u <= 1; u++) ov_put(x + u, y + v, I_BLACK, 9);
    };
    auto ink = [&](auto &&f) {
      for (int x = x0; x < x1; x++) f(x, 430), f(x, 431);
      for (int y = 426; y < 436; y++) f(x0, y), f(x0 + 1, y), f(x1 - 2, y), f(x1 - 1, y);
    };
    ink(dot), ink([](int x, int y) { ov_put(x, y, I_DIM, 15); });
  }
  if (!any) return;
  const int to = 1 - ov_shown;
  ov = overlay[to];
  memcpy(ov, still, OROWS * W);
  find_ends(ends[to]);
  ov_shown = to;
  again = true;
}

// ---- menu --------------------------------------------------------------------------------------------------------------------------
inline bool menu = false, menu_dirty = false;
inline uint32_t menu_ms = 0;
inline int page = 0;
static const int PER_PAGE = 24, NPAGE = (NPAIR + PER_PAGE - 1) / PER_PAGE;
inline void menu_text(int x, int y, const std::string &s, Font f, uint16_t c, Side side = LEFT) {
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  letters(x, y, s, f, [c](int i, int j, int a) { put(i, j, mix(get(i, j), c, a / 15.0f)); });
}
struct Box {
  int x, y, w, h;
  bool hit(int px_, int py) const { return px_ >= x && px_ < x + w && py >= y && py < y + h; }
};
// Four columns of boxes: the pairs, then a row each for speed and order, then the pages and the way out.
inline Box box_at(int column, int y, int h) { return {14 + column * 114, y, 110, h}; }
inline Box pair_box(int i) { return box_at(i % 4, 32 + i / 4 * 43, 39); }
inline Box speed_box(int i) { return box_at(i + 1, 308, 39); }
inline Box order_box(int i) { return box_at(i + 1, 355, 39); }
inline Box page_box(int i) { return box_at(i, 424, 42); }  // the last is for closing
inline void draw_menu() {
  fill(hex(0x08080C));
  const uint16_t white = hex(0xFFFFFF), grey = hex(0x9A9CAA), cell = hex(0x191A22), on = hex(0x3A3326), pale = hex(0xC8C8D0);
  auto button = [&](Box b, const std::string &s, bool lit) {
    rect(b.x, b.y, b.w, b.h, lit ? on : cell);
    if (lit) rect(b.x, b.y, 4, b.h, hex(0xFFB050));
    menu_text(b.x + b.w / 2 + 1, b.y + b.h / 2 + 6, s, SMALL, lit ? white : pale, MIDDLE);
  };
  menu_text(14, 22, "PAIR", SMALL, grey);
  for (int i = 0; i < PER_PAGE && page * PER_PAGE + i < NPAIR; i++) {
    const int k = page * PER_PAGE + i;
    button(pair_box(i), PAIRS[k].title, k == (stage <= PREPARE ? want : cur));
  }
  menu_text(14, 333, "SPEED", SMALL, grey);
  for (int i = 0; i < NSPEED; i++) button(speed_box(i), SPEED_NAMES[i], i == opt.speed);
  menu_text(14, 380, "ORDER", SMALL, grey);
  for (int i = 0; i < NORDER; i++) button(order_box(i), ORDER_NAMES[i], i == opt.order);
  for (int i = 0; i < NPAGE && NPAGE > 1; i++) button(page_box(i), "PAGE " + std::to_string(i + 1), i == page);
  button(page_box(3), "CLOSE", false);
}

// ---- touch and the two loops --------------------------------------------------------------------------------------------------------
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
inline void choose(int pair) {
  Lock lock;
  opt.pair = pair;
  go_to(pair);
  save();
}
inline void set_speed(int s) {
  opt.speed = std::max(0, std::min(NSPEED - 1, s));
  save();
}
inline void open_menu(bool open) {
  Lock lock;
  menu = menu_dirty = open;
  menu_ms = esphome::millis(), page = (stage <= PREPARE ? want : cur) / PER_PAGE;
  again = letters_dirty = true;
}
inline void menu_tap(int x, int y) {
  menu_ms = esphome::millis(), menu_dirty = true;
  for (int i = 0; i < PER_PAGE && page * PER_PAGE + i < NPAIR; i++)
    if (pair_box(i).hit(x, y)) {
      choose(page * PER_PAGE + i);
      return open_menu(false);
    }
  for (int i = 0; i < NSPEED; i++)
    if (speed_box(i).hit(x, y)) return set_speed(i);
  for (int i = 0; i < NORDER; i++)
    if (order_box(i).hit(x, y)) return opt.order = i, save();
  for (int i = 0; i < NPAGE && NPAGE > 1; i++)
    if (page_box(i).hit(x, y)) return (void) (page = i);
  if (page_box(3).hit(x, y)) open_menu(false);
}
inline int drag_x = 0, drag_y = 0;
inline void handle_touch() {
  if (!menu && pressing()) {
    const int dx = px::touch.x - px::touch.down_x, dy = px::touch.y - px::touch.down_y;
    // a quick flick is a swipe; a finger that stays on the glass turns the model
    if (!turning && !px::touch.held_fired && abs(dx) + abs(dy) > 14 && esphome::millis() - px::touch.down_ms > 260 && stage >= RUN) {
      turning = true, drag_x = px::touch.x, drag_y = px::touch.y;
    }
    if (turning && (drag_x != px::touch.x || drag_y != px::touch.y)) {
      Lock lock;
      yaw += (px::touch.x - drag_x) * 0.009f;
      pitch = std::max(-1.55f, std::min(1.55f, pitch + (px::touch.y - drag_y) * 0.009f));
      drag_x = px::touch.x, drag_y = px::touch.y, turn_ms = esphome::millis();
    }
    if (turning) return;
  }
  if (turning) {
    turning = false, turn_ms = esphome::millis(), pending = NONE;
    return;
  }
  const Event e = poll();
  if (e == NONE) return;
  if (menu) {
    if (e == TAP) menu_tap(event_x, event_y);
    else if (e == SWIPE_LEFT || e == SWIPE_RIGHT) page = (page + 1) % NPAGE, menu_dirty = true;
    else if (e != HOLD) open_menu(false);
    return;
  }
  if (e == HOLD) return open_menu(true);
  if (e == SWIPE_LEFT) return choose(next_pair(1));
  if (e == SWIPE_RIGHT) return choose(next_pair(-1));
  if (e == SWIPE_UP) return set_speed(opt.speed + 1);
  if (e == SWIPE_DOWN) return set_speed(opt.speed - 1);
  Lock lock;
  if (yaw || pitch) turn_ms = esphome::millis() - (uint32_t) TURN_BACK_MS;  // turned by hand: back first
  if (stage == RUN) rush = true;
  else if (stage == TODAY) by_hand = (by_hand >= 0 ? by_hand : mixed > 0.5f) ? 0 : 1, hand_s = 0;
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
    if (!menu && paint(std::min(0.1f, (now - last) * 1e-6f))) {
      frames++;
      paint_us = (paint_us * 7 + (esphome::micros() - now)) / 8;
    }
    xSemaphoreGive(mtx);
    last = now;
    if (esphome::micros() - rested > 200000) vTaskDelay(1), rested = esphome::micros();
  }
}
#endif

inline void update(const std::string &) {}  // nothing comes from the PC; the simulator calls it
inline std::string report() {
  static const char *NAMES[] = {"leave", "prepare", "run", "today"};
  char s[200];
  snprintf(s, sizeof s, "pair %d %s stage %s step %d/%d speed %d order %d photo %.2f menu %d page %d turned %.2f %.2f rush %d dots %u", cur,
           PAIRS[cur].title, NAMES[stage], step, PAIRS[cur].steps, opt.speed, opt.order, mixed, menu, page, yaw, pitch, rush,
           (unsigned) band_at[NBANDS]);
  return s;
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
      for (int b = 0; b < NBANDS; b++) {  // the painter rests while the menu is up, so its strip is free
        for (int i = 0; i < W * BAND; i++) strips[0][i] = (uint16_t) bswap(buf[b * BAND * W + i]);
        flush(b, strips[0]);
      }
#else
      for (Span &s : lit_span) s = {0, W / 32};
#endif
    }
    return;
  }
  static uint32_t drawn_ms = 0;
  if (letters_dirty || now - drawn_ms >= 100) {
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
    ESP_LOGI("galaxies", "%s, %s: %.1f frames/s, %.1f ms each, %d stars, %u dots, internal free %u, PSRAM free %u KB", PAIRS[cur].title,
             stage == RUN ? "running" : mixed >= 1 ? "photo" : "today", (frames - f0) * 1000.0f / (now - rate_ms), paint_us / 1000.0f,
             NSTAR, (unsigned) band_at[NBANDS], (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned) (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    rate_ms = now, f0 = frames;
  }
#endif
}

inline void init() {
  // Most-used first: whatever doesn't fit in internal RAM lands in PSRAM.
  for (uint32_t *&s : sums) s = (uint32_t *) fast_alloc(W * BAND * 4);
  for (uint32_t *&t : tones) t = (uint32_t *) fast_alloc(LIGHT * 4);
  pull = (Pull *) fast_alloc(PIECES * sizeof(Pull));
  kernel = (uint32_t *) fast_alloc(256 * 4);
  heart_light = (uint16_t *) fast_alloc(1000 * 2);
  for (uint16_t *&s : strips) s = (uint16_t *) fast_alloc(W * BAND * 2);
  glow = (uint32_t *) fast_alloc(NC * NC * 4), cells = (uint32_t *) fast_alloc(NC * NC * 4), wide = (uint32_t *) fast_alloc(NC * NC * 4);
  stars = (Star *) slow_alloc(NSTAR * sizeof(Star));
  for (Pile &p : piles) p.dots = (uint32_t *) slow_alloc(NSTAR * 4);
  sorted = (uint32_t *) slow_alloc(NSTAR * 2 * 4);
  spots = (Spot *) slow_alloc(NSTAR * sizeof(Spot));
  photo = (uint16_t *) slow_alloc(W * H * 2);
  if (!buf) buf = (uint16_t *) slow_alloc(W * H * 2);  // the menu is drawn here
  still = (uint8_t *) slow_alloc(OROWS * W);
  for (int k = 0; k < 2; k++) overlay[k] = (uint8_t *) slow_alloc(OROWS * W), ends[k] = (Ends *) slow_alloc(OROWS * sizeof(Ends));
  memcpy(pull, galaxies_bin, PIECES * sizeof(Pull));
  for (int i = 0; i < 1000; i++) {
    const float q = (i + 0.5f) / 40;
    heart_light[i] = (uint16_t) (230 * (1 / (1 + q) - 1 / 26.0f) * (1 - q / 25));
  }
  for (int y = 0; y < 16; y++)
    for (int x = 0; x < 16; x++) {  // a star's light over the four pixels it lies on, 64 in all, in halves of a plain star
      const int b = x * y, r = x * (16 - y), d = (16 - x) * y, a = 256 - b - r - d;
      kernel[y << 4 | x] = (uint32_t) ((a + 4) >> 3) | (uint32_t) ((r + 4) >> 3) << 8 | (uint32_t) ((d + 4) >> 3) << 16 | (uint32_t) ((b + 4) >> 3) << 24;
    }
  static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  for (int y = 0; y < 4; y++)
    for (int x = 0; x < 4; x++) dither[y][x] = (uint32_t) (BAYER[y][x] >> 1) << 20 | (uint32_t) (BAYER[y][x] >> 2) << 10 | BAYER[y][x] >> 1;
  static const uint32_t COLOURS[NINK] = {0x000000, 0xFFFFFF, 0xB8BCC8, 0xFFB45C, 0x7CC4FF};
  for (int i = 0; i < NINK; i++) {
    const uint32_t c = hex(COLOURS[i]);
    inks[i] = (c | c << 16) & SPREAD;
  }
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save v{};
  if (pref.load(&v) && v.magic == MAGIC) {
    opt = v;
    opt.pair %= NPAIR, opt.speed %= NSPEED, opt.order %= NORDER;
  }
  for (Span &s : lit_span) s = {0, W / 32};  // whatever the panel shows now
  want = cur = opt.pair;
  start_pair();
#ifdef ESP_PLATFORM
  mtx = xSemaphoreCreateMutex();
  // The helper first, as the painter calls it at once. It has the main loop's own priority, so the two take turns on
  // core 1: above it, touch would wait.
  xTaskCreatePinnedToCore(helper_task, "galaxies2", 4096, nullptr, 1, &helper, 1);
  xTaskCreatePinnedToCore(paint_task, "galaxies", 6144, nullptr, 1, &painter, 0);
#endif
}

}  // namespace galaxies
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
