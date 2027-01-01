// Jupiter: its cloud tops moving, from Hubble's newest global map, carried by winds measured on that map.
// Six views: the whole disk turning, close on the Great Red Spot, the equator, the northern belts, the southern
// ovals, and a third of the planet laid flat. Nothing comes from the PC.
// Touch: flick left/right = next/previous view; drag = move the map or turn the globe; tap = facts; hold = menu.
//
// How the clouds move. companion/tools/jupiter_pack.py measured the wind everywhere on the map from two Hubble maps
// taken 9.4 hours apart. Carrying the map along with it for long would draw every cloud out into a thread, so:
//   - The planet is cut into ten strips of latitude. Each slides round at its own steady speed for ever, which takes
//     care of most of the wind: belts pass each other and never come back to where they were.
//   - Inside a strip two copies of the map are carried by what is left of the wind, and by a few small made-up eddies.
//     A copy fades in up to 18 hours before the moment it matches Hubble's map, is exact at that moment, and has faded
//     out 18 hours after; while one fades the other is at its best. So nothing is ever drawn out for longer than that,
//     and no picture is made from an older picture: every pixel is read from Hubble's map, however long it runs.
// Where a cloud was at its copy's moment is worked out for a net of points 8 pixels apart, every 0.4 seconds
// (trace_nodes), and every pixel in between from that. Nothing is added up over time, so nothing can drift or smear.
//
// How it runs: core 0 works out the net, and draws its share of the rows; core 1 draws the rest. Every other row each
// frame. Rows are put together in internal RAM in short passes: where to read, read, mix, colour. Mixing and colouring
// use the S3's vector instructions, eight pixels at a time. That makes about 29 frames a second, and what holds it
// back then is reading the map from the slow PSRAM. The map is two JPEGs in jupiter/jupiter.bin, unpacked to PSRAM at
// the start: the whole planet first, then the sharp middle.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "esphome/core/preferences.h"
#include "jupiter_data.h"
#include "jupiter_font.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_jpeg_common.h"
#include "esp_jpeg_dec.h"
#include "esphome/core/log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
// Compiled -O2 with the inner loops in IRAM: flash code runs through a cache the display shares.
#define JUP_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define JUP_HOT inline
#endif
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>

// The packed map and winds, put in the program as they are. The assembler looks for them from the folder the compiler
// runs in: ESPHome's build folder, next to the src folder that jupiter.yaml's includes are copied to.
#ifdef _WIN32
__asm__(".section .rdata,\"dr\"\n.balign 16\n.globl jupiter_bin\njupiter_bin:\n.incbin \"jupiter/jupiter.bin\"\n.text\n");
#else
__asm__(".section .rodata.jupiter_bin,\"a\"\n.balign 16\n.globl jupiter_bin\njupiter_bin:\n"
        ".incbin \"../src/jupiter/jupiter.bin\"\n"
        ".previous\n");
#endif
extern "C" const uint8_t jupiter_bin[];

namespace jupiter {

static const int W = 480, H = 480;
static const float DEG = 46603.378f;          // a degree in the chip's angles, where a turn is 2^24
static const int32_t TURN = 1 << 24;

inline void *slow_alloc(size_t n) {           // on 16-byte boundaries, for the vector instructions
#ifdef ESP_PLATFORM
  void *p = heap_caps_aligned_alloc(16, n, MALLOC_CAP_SPIRAM);
#else
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
#endif
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {           // internal RAM while that leaves enough for Wi-Fi
#ifdef ESP_PLATFORM
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 55000) {
    void *p = heap_caps_aligned_alloc(16, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
      memset(p, 0, n);
      return p;
    }
  }
#endif
  return slow_alloc(n);
}
inline int32_t wrap24(int32_t a) { return (int32_t) ((uint32_t) a << 8) >> 8; }   // to half a turn either way
inline int32_t angle(double deg) {
  deg = fmod(deg, 360.0);
  return (int32_t) lround(deg * (TURN / 360.0)) & (TURN - 1);
}
inline float smooth(float t) {
  t = std::max(0.0f, std::min(1.0f, t));
  return t * t * (3 - 2 * t);
}

// ---- views and choices --------------------------------------------------------------------------------------------------
enum View : uint8_t { GLOBE = 0, SPOT, EQUATOR, NORTHERN, SOUTHERN, WIDE, NVIEWS };
struct ViewDef {
  const char *name;
  float lat, lon;                             // what is in the middle; the longitude moves with this strip:
  int strip;
  float drift;                                // the camera's own way east, degrees an hour
  float ppd;                                  // pixels a degree
};
static const ViewDef VIEWS[NVIEWS] = {
    {"Jupiter", 0, 80, 6, 0, 0},
    {"Great Red Spot", -24.5f, 38.2f, 6, STRIP_SPEED[6], 12},
    {"Equator", 2, 250, 4, 0.13f, 12},        // half as fast as the equator: it slides right, the belts slide left
    {"Northern belts", 20, 280, 2, 0.10f, 12},
    {"Southern ovals", -29.8f, 147, 7, -0.012f, 12},
    {"Belts and zones", 0, 62, 6, 0, 4},
};
static const int SPEED_X[3] = {5000, 10000, 25000};           // times real speed
static const int TOUR_MIN[4] = {0, 2, 5, 15};
static const float DAY_S = 35730, SPIN_X = 300;               // one turn of the real planet, and how much faster here
inline int view = GLOBE, speed = 1, tour = 1;
struct Save {
  uint32_t magic;
  uint8_t view, speed, tour;
};
static const uint32_t MAGIC = 0x4A555031;  // JUP1
inline esphome::ESPPreferenceObject pref;
inline void save() {
  Save s{MAGIC, (uint8_t) view, (uint8_t) speed, (uint8_t) tour};
  pref.save(&s);
}

// ---- the map ------------------------------------------------------------------------------------------------------------
// Brightness is kept in two sizes, each with a few columns repeated at both ends so a row can be read across the seam.
// Colour (red and blue less brightness) and a blurred brightness sit in TINT, read in place.
struct Map {
  uint8_t *pix = nullptr;
  int w, rows, top, left, stride;
  std::atomic<bool> ready{false};
};
inline Map mid, full;
inline bool broken = false;                  // a map can't be unpacked, or there is no room for it
inline const uint8_t *wind = nullptr;         // east and north by turns, 128 for none, the first column again at the end
inline const uint8_t *tint = nullptr;         // rows of red, of blue, of blurred brightness, likewise
inline uint8_t *eddy = nullptr;               // the two patterns, laid out like wind, in internal RAM
static const int WIND_STRIDE = (COLS + 1) * 2, EDDY_STRIDE = 65 * 2, EDDY_SIZE = EDDY_STRIDE * 65;

inline void finish_row(Map &m, int r) {       // repeats the ends
  uint8_t *p = m.pix + r * m.stride;
  memcpy(p, p + m.w, m.left);
  memcpy(p + m.left + m.w, p + m.left, m.stride - m.left - m.w);
}
#ifdef ESP_PLATFORM
struct Unpacker {
  jpeg_dec_handle_t dec = nullptr;
  jpeg_dec_io_t io{};
  uint8_t *out = nullptr;
  int row = 0, which = 0;                     // 0: the whole planet, 1: the sharp middle, 2: done
};
inline Unpacker un;
// Unpacks the next eight rows.
inline void unpack_step() {
  Map &m = un.which ? full : mid;
  if (!un.dec) {
    jpeg_dec_config_t c = DEFAULT_JPEG_DEC_CONFIG();
    c.output_type = JPEG_PIXEL_FORMAT_CbYCrY, c.block_enable = true;
    jpeg_dec_header_info_t info{};
    un.io = {}, un.row = 0;
    un.io.inbuf = (uint8_t *) jupiter_bin + (un.which ? FULL_AT : MID_AT), un.io.inbuf_len = un.which ? FULL_LEN : MID_LEN;
    const size_t need = m.w * 2 * 8;
    const bool inside = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > need + 70000;
    un.out = (uint8_t *) heap_caps_aligned_alloc(16, need, inside ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
    un.io.outbuf = un.out;
    if (!un.out || jpeg_dec_open(&c, &un.dec) != JPEG_ERR_OK || jpeg_dec_parse_header(un.dec, &un.io, &info) != JPEG_ERR_OK ||
        info.width != m.w || info.height != m.rows) {
      ESP_LOGE("jupiter", "map %d can't be read: %d x %d", un.which, info.width, info.height);
      broken = broken || !un.which;           // without the sharp one the other stands in
      un.which = 2;
      return;
    }
  }
  if (jpeg_dec_process(un.dec, &un.io) != JPEG_ERR_OK) ESP_LOGE("jupiter", "map %d broken at row %d", un.which, un.row);
  for (int r = 0; r < 8; r++) {
    const uint8_t *s = un.out + r * m.w * 2 + 1;
    uint8_t *d = m.pix + (un.row + r) * m.stride + m.left;
    for (int x = 0; x < m.w; x++) d[x] = s[x * 2];
    finish_row(m, un.row + r);
  }
  un.row += 8;
  if (un.row < m.rows) return;
  jpeg_dec_close(un.dec), un.dec = nullptr;
  heap_caps_free(un.out), un.out = nullptr;
  m.ready = true, un.which++;
  ESP_LOGI("jupiter", "map %d unpacked %u ms after the start", un.which, (unsigned) esphome::millis());
}
#else
inline void unpack_all() {  // on the PC the preview tool unpacks the JPEGs and names the file with both maps in it
  FILE *f = getenv("JUPITER_RAW") ? fopen(getenv("JUPITER_RAW"), "rb") : nullptr;
  for (Map *m : {&mid, &full}) {
    for (int r = 0; f && r < m->rows; r++) {
      if (fread(m->pix + r * m->stride + m->left, 1, m->w, f) != (size_t) m->w) break;
      finish_row(*m, r);
      m->ready = r == m->rows - 1;
    }
  }
  if (f) fclose(f);
}
#endif

// ---- where the clouds came from --------------------------------------------------------------------------------------------
static const double LIFE = 48;                // hours from one copy's start to its next, see copy_weight
static const int STEPS = 4;
static const int GRID = 8, NODES = 66, MAX_SLOTS = 112;
struct Node {
  int16_t x[2], y[2];                         // how far off its cloud was, for the two copies, in 1/2^19 of a turn
};
struct State {                                // the net at one moment
  double t = 0;
  int i0 = 0, j0 = 0;                         // the first node's place, in steps of GRID pixels from the view's middle
  int8_t slot[NODES][STRIPS];                 // the row of nodes for a screen row and a strip, or -1
  Node *n = nullptr;                          // [slot][node]
};
struct Camera {
  int view = GLOBE;
  double lon = 0;                             // of the middle, before panx
  float lat = 0, ppd = 0;
  int panx = 0, pany = 0;                     // pixels dragged
  bool globe() const { return ppd == 0; }
};

inline int32_t *disk_x = nullptr;             // [row 0-239][0-60]: longitude from the middle, every 8 pixels
inline int32_t disk_y[H];                     // latitude of each row
inline float disk_half[H];                    // half the disk's width on each row, 0 outside
static const float RX = 229, RY = 229 * 66854.0f / 71492;     // Jupiter is flattened by a fifteenth

inline double cut_y(int i) { return (90 - STRIP_CUT[i]) * DEG; }
// The strips at a latitude and their weights out of 256: one, or two next to a cut.
inline int strips_at(int32_t y, int *k, int *w) {
  static int32_t cut[STRIPS];
  static bool made = false;
  if (!made) {
    for (int i = 0; i + 1 < STRIPS; i++) cut[i] = (int32_t) cut_y(i);
    made = true;
  }
  const int32_t h = (int32_t) (CUT_HALF * DEG);
  int i = 0;
  while (i < STRIPS - 1 && y > cut[i] + h) i++;
  k[0] = i, w[0] = 256;
  if (i == STRIPS - 1 || y < cut[i] - h) return 1;
  w[1] = (int) lroundf(256 * smooth((y - cut[i] + h) / (float) (2 * h)));
  w[0] = 256 - w[1], k[1] = i + 1;
  if (w[1] < 3) return w[0] = 256, 1;
  if (w[0] < 3) return k[0] = i + 1, w[0] = 256, 1;
  return 2;
}
inline float copy_age(int k, int p, double t) {               // 0 to 1 through the life of copy p in strip k
  double a = t / LIFE + p * 0.5 + k * 0.37;
  return (float) (a - floor(a));
}

// How much of copy p of strip k shows, 0 to 1; the other copy makes up the rest. Each has a while on its own, which is
// less to draw, and is never seen more than 18 hours from its moment.
inline float copy_weight(int k, int p, double t) {
  return smooth((1 - fabsf(2 * copy_age(k, p, t) - 1) - 0.12f) / 0.76f);
}

// The wind (1/256 of a step) at a place in the map.
struct Trace {
  int32_t hour;                               // distance for one unit of wind in one step, 1/1024
  int32_t speed;                              // the strip's own, to be taken off
  int32_t ex[STEPS][2], ey[STEPS][2];         // how far the two patterns of eddies have slid by each step
  const Vortex *v;                            // eddies stay out of this
};
// A pair of numbers from the four round a place: two bytes of each pair, and two columns, are worked on in one word.
#define JUP_INLINE inline __attribute__((always_inline))
JUP_INLINE void pair_at(const uint8_t *p, int stride, int fx, int fy, int &u, int &v) {
  const uint32_t a = *(const uint32_t *) p, b = *(const uint32_t *) (p + stride), M = 0xFF00FF;
  const uint32_t e = (a & M) * (256 - fy) + (b & M) * fy, n = (a >> 8 & M) * (256 - fy) + (b >> 8 & M) * fy;
  const int e0 = e & 0xFFFF, n0 = n & 0xFFFF;
  u += e0 - 32768 + (((int) (e >> 16) - e0) * fx >> 8), v += n0 - 32768 + (((int) (n >> 16) - n0) * fx >> 8);
}
JUP_INLINE void wind_at(int32_t x, int32_t y, int &u, int &v) {
  x -= 1 << 14, y -= 1 << 13;
  const int fy = y >> 6 & 255;
  int r = y >> 14;
  r = r < 0 ? 0 : (r > 510 ? 510 : r);
  u = JET[r] + ((JET[r + 1] - JET[r]) * fy >> 8), v = 0;
  r -= WIND_TOP;
  if (r < 0 || r >= WIND_ROWS - 1) return;
  pair_at(wind + r * WIND_STRIDE + (x >> 15 & (COLS - 1)) * 2, WIND_STRIDE, x >> 7 & 255, fy, u, v);
}
JUP_INLINE void eddy_at(const uint8_t *t, int32_t x, int32_t y, int &u, int &v) {
  pair_at(t + (y >> 15 & 63) * EDDY_STRIDE + (x >> 15 & 63) * 2, EDDY_STRIDE, x >> 7 & 255, y >> 7 & 255, u, v);
}
// For a row of places at latitude y: where the cloud there now was when copy p matched the map.
JUP_HOT void trace_nodes(const Trace &q, const int32_t *xs, int32_t y0, int n, int p, Node *out) {
  const int gain = EDDY_GAIN[std::max(0, std::min(511, (int) (y0 >> 14)))];
  for (int i = 0; i < n; i++) {
    int32_t x = xs[i], y = y0;
    int g = gain;
    if (q.v) {                                // weaker near a vortex, none to speak of in it
      const float a = wrap24(x - q.v->x) / (float) q.v->a, b = (y - q.v->y) / (float) q.v->b;
      const float s = (a * a + b * b - 1.44f) * 0.26f;
      g = (int) (g * (s < 0 ? 0.12f : (s > 1 ? 1.0f : 0.12f + 0.88f * s)));
    }
    for (int s = 0; s < STEPS; s++) {         // halfway with the wind here, then all the way with the wind there
      int eu = 0, ev = 0, u, v;
      if (g) {
        eddy_at(eddy, x - q.ex[s][0], y - q.ey[s][0], eu, ev);
        eddy_at(eddy + EDDY_SIZE, x - q.ex[s][1], y - q.ey[s][1], eu, ev);
        eu = eu * g >> 10, ev = ev * g >> 10;
      }
      eu -= q.speed;
      wind_at(x, y, u, v);
      const int32_t xm = x - ((u + eu) * q.hour >> 11), ym = y + ((v + ev) * q.hour >> 11);
      wind_at(xm, ym, u, v);
      x -= (u + eu) * q.hour >> 10, y += (v + ev) * q.hour >> 10;
    }
    const int32_t dx = (x - xs[i]) >> 5, dy = (y - y0) >> 5;
    out[i].x[p] = (int16_t) (dx < -32767 ? -32767 : (dx > 32767 ? 32767 : dx));
    out[i].y[p] = (int16_t) (dy < -32767 ? -32767 : (dy > 32767 ? 32767 : dy));
  }
}
inline double strip_lon(int k, double t) { return fmod(STRIP_SPEED[k] * t, 360.0); }

// A net being worked out, one row of nodes at a time.
struct Build {
  std::atomic<bool> on{false}, done{false};
  Camera cam;
  State *st = nullptr;
  int j = 0, slots = 0;
  double reach = 0;                           // hours either way in which this net may be used
  uint32_t began = 0;
};
inline Build build;
inline void build_start(const Camera &cam, double t, double reach, State *st) {
  st->t = t, build.reach = reach;
  if (cam.globe()) st->i0 = st->j0 = 0;
  else st->i0 = (int) floorf((cam.panx - W / 2) / (float) GRID) - 2, st->j0 = (int) floorf((cam.pany - H / 2) / (float) GRID) - 2;
  memset(st->slot, -1, sizeof st->slot);
  build.cam = cam, build.st = st, build.j = build.slots = 0, build.began = esphome::millis(), build.done = false, build.on = true;
}
inline int32_t lat_y(const Camera &c, int j, int half) {      // latitude of a node row, or half a row above or below
  if (c.globe()) return disk_y[std::max(0, std::min(H - 1, j * GRID + half))];
  return (int32_t) ((90 - c.lat + (j * GRID + half) / c.ppd) * DEG);
}
inline void build_step() {
  Build &b = build;
  State &st = *b.st;
  const int j = b.j, row = st.j0 + j;
  static int32_t lon[NODES], xs[NODES];
  static Trace q;
  const bool disk = b.cam.globe();
  const int n = disk ? W / GRID + 1 : NODES;
  if (j < (disk ? H / GRID + 1 : NODES)) {
    const int32_t y = lat_y(b.cam, row, 0);
    const int line = std::min(H - 1, j * GRID);
    for (int i = 0; i < n; i++)
      lon[i] = disk ? angle(b.cam.lon) + disk_x[(line < H / 2 ? line : H - 1 - line) * 61 + i]
                    : angle(b.cam.lon + (st.i0 + i) * GRID / b.cam.ppd);
    // the strips of this row, and of any pixel row that leans on it
    bool want[STRIPS] = {};
    for (int d = -GRID; d <= GRID; d += GRID / 2) {
      int k[2], w[2];
      for (int m = strips_at(lat_y(b.cam, row, d), k, w) - 1; m >= 0; m--) want[k[m]] = true;
    }
    for (int k = 0; k < STRIPS; k++) {
      if (!want[k] || b.slots >= MAX_SLOTS) continue;
      Node *out = st.n + b.slots * NODES;
      const int32_t slid = angle(strip_lon(k, st.t));
      for (int i = 0; i < n; i++) xs[i] = (lon[i] - slid) & (TURN - 1);
      for (int p = 0; p < 2; p++) {
        if (copy_weight(k, p, st.t) + copy_weight(k, p, st.t - b.reach) + copy_weight(k, p, st.t + b.reach) == 0) continue;
        const double back = (copy_age(k, p, st.t) - 0.5) * LIFE, h = back / STEPS;   // hours since it matched
        q.hour = (int32_t) lround(h * WIND_STEP * DEG / 256 * 1024);
        q.speed = (int32_t) lroundf(STRIP_SPEED[k] / WIND_STEP * 256);
        q.v = k == 6 ? &VORTEX[0] : (k == 7 ? &VORTEX[1] : nullptr);
        for (int s = 0; s < STEPS; s++) {
          const double at = st.t - (s + 0.5) * h;
          q.ex[s][0] = angle(0.045 * at), q.ey[s][0] = angle(0.011 * at + 11), q.ex[s][1] = angle(-0.04 * at + 17), q.ey[s][1] = angle(-0.013 * at);
        }
        trace_nodes(q, xs, y, n, p, out);
      }
      st.slot[j][k] = (int8_t) b.slots++;
    }
    b.j++;
    return;
  }
  b.on = false, b.done = true;
}

// ---- one frame ---------------------------------------------------------------------------------------------------------------
struct Scene {
  Camera cam;
  const State *a = nullptr, *b = nullptr;     // the nets before and after this moment
  int f = 0;                                  // how far between them, out of 256
  int32_t slid[STRIPS];                       // how far each strip has gone round
  int w[STRIPS][2], lift[STRIPS];             // weights of its two copies out of 256, and the extra contrast
  const Map *map = nullptr;
  int32_t lon = 0;                            // of the left edge, or of the middle of the globe
  float top = 0, row = 0;                     // close views: latitude of the first row, and from one to the next
  int dim = 0;                                // how much the bottom is darkened for lettering, out of 256
  int dim_from = 0;
  int ring = 0;                               // Earth's radius in pixels while the facts are open
};
inline Scene scene;
// Each core's working rows, in internal RAM. A row is worked on in 60 pieces of 8 pixels. Brightness and colour are in
// 64ths, so 0 to 16320.
struct alignas(16) Lane {
  uint16_t line[W];                           // what goes to the panel
  int16_t sum[W];                             // brightness
  struct Piece8 {                             // for 8 pixels: the map's pixels round each (left and right in one
    uint16_t top[8], low[8];                  // number), and how far it is between them
    int16_t fx[8], fy[8];
  } got[60];
  int16_t limb[W * 2];                        // darkening towards the globe's edge: for red, for blue
  int16_t off[NODES * 4];
  int16_t pool[14][8];                        // constants for the vector instructions
  struct Ink {
    int16_t r, dr, g, dg, b, db;              // colour less brightness at the start of 8 pixels, and its change over them
  } ink[60];
  int32_t ang[61], lat[61], tu[61], tv[61];
  alignas(16) int16_t red[64], green[64], blue[64];       // colour every 8 pixels, from the left end of the row
  int tint_for, tint_sum;                     // the rows that ink is for, and the weights that went into it
};
inline Lane *lane[2];
inline uint32_t *limb = nullptr;              // [0-511]: brightness of the disk in red, and in blue << 16, out of 2048
inline uint16_t *across = nullptr;            // squares for that, by column
inline int32_t flat_x[61];                    // close views: longitude from the left edge, every 8 pixels

inline uint16_t swap16(uint16_t c) { return (uint16_t) (c >> 8 | c << 8); }
// The vector unit works on eight 16-bit numbers at once. On the PC the same sums are done one by one.
enum { RAMP = 0, GAIN_RB, GAIN_G, DITHER_RB, DITHER_G, TOP, X32, RED, ONE, X1024, BLUE, GREEN_LOW, MIX_R, MIX_B };
static const float TO_RB = 2048 * 31 / 32.0f * 256 / 255, TO_G = 2048 * 63 / 64.0f * 256 / 255;
static const float GREEN_R = 0.69f, GREEN_B = 0.31f;          // green darkens between red and blue
inline void fill(int16_t *p, int v) {
  for (int i = 0; i < 8; i++) p[i] = (int16_t) v;
}
inline void build_tables() {
  for (Lane *l : lane) {
    for (int i = 0; i < 8; i++) l->pool[RAMP][i] = (int16_t) (i * 256);
    fill(l->pool[TOP], 16383), fill(l->pool[X32], 32), fill(l->pool[RED], 0xF8), fill(l->pool[ONE], 1);
    fill(l->pool[X1024], 1024), fill(l->pool[BLUE], 0x1F00), fill(l->pool[GREEN_LOW], 0xE000);
    fill(l->pool[MIX_R], lroundf(2048 * GREEN_R * TO_G / TO_RB)), fill(l->pool[MIX_B], lroundf(2048 * GREEN_B * TO_G / TO_RB));
  }
  // The way the disk darkens to its edge, from the same numbers the map was flattened with (Minnaert, readme of the
  // maps): red 0.999, green 0.95, violet 0.85; seen with the Sun behind the camera that is mu to the power 2k - 1.
  for (int i = 0; i < 512; i++) {
    const float mu = sqrtf((i + 0.5f) / 512), up = 1.055f * TO_RB;
    limb[i] = (uint32_t) lroundf(up * mu) | (uint32_t) lroundf(up * powf(mu, 0.7f)) << 16;
  }
  for (int x = 0; x < W; x++) across[x] = (uint16_t) std::min(65535.0f, (x - 239.5f) * (x - 239.5f) / (RX * RX) * 65536);
  for (int y = 0; y < H; y++) {
    const float s = (239.5f - y) / RY;
    disk_half[y] = fabsf(s) < 1 ? RX * sqrtf(1 - s * s) : 0;
    const float flat = asinf(std::max(-1.0f, std::min(1.0f, s)));     // then to the map's latitudes
    disk_y[y] = (int32_t) ((90 - atanf(tanf(flat) * RX / RY) * 57.29578f) * DEG);
  }
  for (int y = 0; y < H / 2; y++)
    for (int i = 0; i <= 60; i++) {
      const float half = std::max(1.0f, disk_half[y]);
      disk_x[y * 61 + i] = (int32_t) (asinf(std::max(-1.0f, std::min(1.0f, (i * 8 - 239.5f) / half))) * 57.29578f * DEG);
    }
}

// out = (a wa + b wb + c wc + d wd) / 256, for a row of nodes.
#ifdef ESP_PLATFORM
JUP_HOT void blend_nodes(const int16_t *a, const int16_t *b, const int16_t *c, const int16_t *d, const int16_t *w, int16_t *out) {
  int n = NODES / 2;
  __asm__ volatile(
      "ssai 8\n"
      "ee.vldbc.16.ip q4, %[w], 2\n  ee.vldbc.16.ip q5, %[w], 2\n  ee.vldbc.16.ip q6, %[w], 2\n  ee.vldbc.16.ip q7, %[w], 2\n"
      "1:\n"
      "ee.vld.128.ip q0, %[a], 16\n  ee.vld.128.ip q1, %[b], 16\n  ee.vld.128.ip q2, %[c], 16\n  ee.vld.128.ip q3, %[d], 16\n"
      "ee.vmul.s16 q0, q0, q4\n  ee.vmul.s16 q1, q1, q5\n  ee.vmul.s16 q2, q2, q6\n  ee.vmul.s16 q3, q3, q7\n"
      "ee.vadds.s16 q0, q0, q1\n  ee.vadds.s16 q2, q2, q3\n  ee.vadds.s16 q0, q0, q2\n"
      "ee.vst.128.ip q0, %[out], 16\n"
      "addi %[n], %[n], -1\n  bnez %[n], 1b\n"
      : [a] "+r"(a), [b] "+r"(b), [c] "+r"(c), [d] "+r"(d), [w] "+r"(w), [out] "+r"(out), [n] "+r"(n)
      :
      : "memory");
}
#else
inline void blend_nodes(const int16_t *a, const int16_t *b, const int16_t *c, const int16_t *d, const int16_t *w, int16_t *out) {
  for (int i = 0; i < NODES * 4; i++) out[i] = (int16_t) ((a[i] * w[0] >> 8) + (b[i] * w[1] >> 8) + (c[i] * w[2] >> 8) + (d[i] * w[3] >> 8));
}
#endif
// The displacements along pixel row y for strip k, every 8 pixels: four numbers each, like a Node's.
inline const int16_t *offsets_row(Lane &l, int y, int k) {
  const Scene &s = scene;
  const bool disk = s.cam.globe();
  const int py = disk ? y : s.cam.pany + y - H / 2, px = disk ? 0 : s.cam.panx - W / 2;
  const int16_t *from[4];
  alignas(4) int16_t w[4];
  for (int m = 0; m < 2; m++) {
    const State &st = m ? *s.b : *s.a;
    const int wm = m ? s.f : 256 - s.f, low = (py & 7) * wm >> 3;
    int j = (py >> 3) - st.j0;
    j = j < 0 ? 0 : (j > NODES - 2 ? NODES - 2 : j);
    int s0 = st.slot[j][k], s1 = st.slot[j + 1][k];
    if (s0 < 0) s0 = s1;
    if (s1 < 0) s1 = s0;
    if (s0 < 0) s0 = s1 = MAX_SLOTS;          // dragged past the edge of the net: undisturbed for a moment
    from[m * 2] = st.n[s0 * NODES].x, from[m * 2 + 1] = st.n[s1 * NODES].x;
    w[m * 2] = (int16_t) (wm - low), w[m * 2 + 1] = (int16_t) low;
  }
  blend_nodes(from[0], from[1], from[2], from[3], w, l.off);
  if (disk) return l.off;
  int first = (px >> 3) - s.b->i0;
  const int fx = px & 7;
  first = first < 0 ? 0 : (first > NODES - 62 ? NODES - 62 : first);
  int16_t *o = l.off + first * 4;
  if (fx)
    for (int i = 0; i < 61 * 4; i++) o[i] = (int16_t) (o[i] + ((o[i + 4] - o[i]) * fx >> 3));
  return o;
}
// Collects the map's pixels round every pixel of the row. The chip reads two bytes at once from any address. By hand
// because the compiler, short of registers, took twice as long.
JUP_HOT void gather_row(Lane &l, const Map &m, int i0, int i1) {
  const int stride = m.stride;
  for (int i = i0; i < i1; i++) {
    int32_t u = l.tu[i], v = l.tv[i];
    const int32_t du = wrap24(l.ang[i + 1] - l.ang[i]) * m.w >> 11, dv = (l.tv[i + 1] - v) >> 3;
    Lane::Piece8 *g = &l.got[i];
    const uint8_t *pix = m.pix + m.left;
    if ((v ^ (v + dv * 7)) >> 16) {           // these eight aren't all from the same two rows
      for (int k = 0; k < 8; k++, u += du, v += dv) {
        const uint8_t *q = pix + (v >> 16) * stride + (u >> 16);
        g->top[k] = *(const uint16_t *) q, g->low[k] = *(const uint16_t *) (q + stride);
        g->fx[k] = (int16_t) (u >> 2 & 0x3FFF), g->fy[k] = (int16_t) (v >> 8 & 255);
      }
      continue;
    }
    pix += (v >> 16) * stride;
    alignas(4) const int16_t down[3] = {(int16_t) ((v & 0xFFFF) >> 1), (int16_t) (dv >> 1), 2};
#ifdef ESP_PLATFORM
    const int16_t *c = down, *ramp = l.pool[RAMP];
    int16_t *fy = g->fy;
    int q, a, b;
#define JUP_GET(k) \
  "srai %[a], %[u], 16\n  add %[q], %[pix], %[a]\n  l16ui %[a], %[q], 0\n  add %[q], %[q], %[stride]\n  l16ui %[b], %[q], 0\n" \
  "s16i %[a], %[g], 2*" #k "\n  extui %[a], %[u], 2, 14\n  s16i %[b], %[g], 16+2*" #k "\n  s16i %[a], %[g], 32+2*" #k "\n" \
  "add %[u], %[u], %[du]\n"
    __asm__ volatile(
        "ssai 8\n"
        "ee.vld.128.ip q2, %[ramp], 0\n"
        "ee.vldbc.16.ip q0, %[c], 2\n  ee.vldbc.16.ip q1, %[c], 2\n  ee.vldbc.16.ip q3, %[c], 2\n"
        "ee.vmul.s16 q1, q1, q2\n  ee.vadds.s16 q0, q0, q1\n  ee.vmul.s16 q0, q0, q3\n  ee.vst.128.ip q0, %[fy], 0\n"
        JUP_GET(0) JUP_GET(1) JUP_GET(2) JUP_GET(3) JUP_GET(4) JUP_GET(5) JUP_GET(6) JUP_GET(7)
        : [u] "+r"(u), [c] "+r"(c), [ramp] "+r"(ramp), [fy] "+r"(fy), [q] "=&r"(q), [a] "=&r"(a), [b] "=&r"(b)
        : [pix] "r"(pix), [stride] "r"(stride), [du] "r"(du), [g] "r"(g)
        : "memory");
#undef JUP_GET
#else
    for (int k = 0; k < 8; k++, u += du) {
      const uint8_t *q = pix + (u >> 16);
      g->top[k] = *(const uint16_t *) q, g->low[k] = *(const uint16_t *) (q + stride);
      g->fx[k] = (int16_t) (u >> 2 & 0x3FFF), g->fy[k] = (int16_t) ((down[0] + k * down[1]) >> 7);
    }
#endif
  }
}
// Mixes those four pixels for every pixel, and adds w / 256 of the result to the row.
#ifdef ESP_PLATFORM
JUP_HOT void mix_row(const Lane::Piece8 *g, int16_t *sum, int n, int w) {
  alignas(4) int16_t k[2] = {16384, (int16_t) w};
  const int16_t *c = k;
  __asm__ volatile(
      "ssai 8\n"
      "ee.vldbc.16.ip q5, %[c], 2\n  ee.vldbc.16.ip q6, %[c], 2\n"
      "1:\n"
      "ee.vld.128.ip q0, %[g], 16\n  ee.vld.128.ip q1, %[g], 16\n"
      "ee.vunzip.8 q0, q1\n"                  // left pixels above and below, right pixels above and below
      "ee.zero.q q2\n  ee.zero.q q3\n"
      "ee.vzip.8 q0, q2\n  ee.vzip.8 q1, q3\n"   // to 16 bits: q0 q1 above, q2 q3 below
      "ee.vsubs.s16 q1, q1, q0\n  ee.vsubs.s16 q3, q3, q2\n"
      "ee.vld.128.ip q4, %[g], 16\n"          // fx
      "ee.vmul.s16 q1, q1, q4\n  ee.vmul.s16 q3, q3, q4\n"
      "ee.vmul.s16 q0, q0, q5\n  ee.vmul.s16 q2, q2, q5\n"
      "ee.vadds.s16 q0, q0, q1\n  ee.vadds.s16 q2, q2, q3\n"
      "ee.vld.128.ip q4, %[g], 16\n"          // fy
      "ee.vsubs.s16 q2, q2, q0\n  ee.vmul.s16 q2, q2, q4\n  ee.vadds.s16 q0, q0, q2\n"
      "ee.vld.128.ip q1, %[sum], 0\n"
      "ee.vmul.s16 q0, q0, q6\n  ee.vadds.s16 q0, q0, q1\n"
      "ee.vst.128.ip q0, %[sum], 16\n"
      "addi %[n], %[n], -1\n  bnez %[n], 1b\n"
      : [g] "+r"(g), [sum] "+r"(sum), [n] "+r"(n), [c] "+r"(c)
      :
      : "memory");
}
#else
inline void mix_row(const Lane::Piece8 *g, int16_t *sum, int n, int w) {
  for (; n--; g++)
    for (int i = 0; i < 8; i++) {
      const int a = g->top[i] & 255, b = g->top[i] >> 8, c = g->low[i] & 255, d = g->low[i] >> 8;
      const int top = a * 64 + ((b - a) * g->fx[i] >> 8), low = c * 64 + ((d - c) * g->fx[i] >> 8);
      *sum++ += (int16_t) ((top + ((low - top) * g->fy[i] >> 8)) * w >> 8);
    }
}
#endif
// Adds the colour of the map every 8 pixels, and the part of the blurred brightness that the extra contrast takes off.
JUP_HOT void tint_row(Lane &l, int i0, int i1, int w, int rest) {
  const int S = TINT_STRIDE;
  for (int i = i0; i <= i1; i++) {
    const int32_t x = l.ang[i] - (1 << 14), y = l.lat[i] - (1 << 13);
    int r = (y >> 14) - TINT_TOP, fy = y >> 6 & 255;
    if (r < 0) r = fy = 0;
    if (r > TINT_ROWS - 2) r = TINT_ROWS - 2, fy = 255;
    const uint8_t *p = tint + r * S * 3 + (x >> 15 & (COLS - 1));
    const int fx = x >> 1 & 0x3FFF, k = (i - i0) & 7;
    Lane::Piece8 *g = l.got + ((i - i0) >> 3);                // red, then blue 8 pieces on, then brightness
    g[0].top[k] = *(const uint16_t *) p, g[0].fx[k] = (int16_t) fx, g[0].fy[k] = (int16_t) fy, p += S;
    g[8].top[k] = *(const uint16_t *) p, g[8].fx[k] = (int16_t) fx, g[8].fy[k] = (int16_t) fy, p += S;
    g[16].top[k] = *(const uint16_t *) p, g[16].fx[k] = (int16_t) fx, g[16].fy[k] = (int16_t) fy, p += S;
    g[0].low[k] = *(const uint16_t *) p, p += S;
    g[8].low[k] = *(const uint16_t *) p, p += S;
    g[16].low[k] = *(const uint16_t *) p;
  }
  const int n = ((i1 - i0) >> 3) + 1;
  mix_row(l.got, l.red, n, w), mix_row(l.got + 8, l.blue, n, w), mix_row(l.got + 16, l.green, n, rest);
  l.tint_sum += w;
}
// Brightness and colour to what the panel takes, dithered. With limb, darkened towards the globe's edge.
#ifdef ESP_PLATFORM
#define JUP_INK \
  "ee.vld.128.ip q7, %[sum], 16\n" \
  "mov %[c], %[pool]\n" \
  "ee.vld.128.ip q6, %[c], 16\n" \
  "ee.vldbc.16.ip q0, %[ink], 2\n  ee.vldbc.16.ip q1, %[ink], 2\n  ee.vmul.s16 q1, q1, q6\n  ee.vadds.s16 q0, q0, q1\n  ee.vadds.s16 q0, q0, q7\n" \
  "ee.vldbc.16.ip q2, %[ink], 2\n  ee.vldbc.16.ip q3, %[ink], 2\n  ee.vmul.s16 q3, q3, q6\n  ee.vadds.s16 q2, q2, q3\n  ee.vadds.s16 q2, q2, q7\n" \
  "ee.vldbc.16.ip q4, %[ink], 2\n  ee.vldbc.16.ip q5, %[ink], 2\n  ee.vmul.s16 q5, q5, q6\n  ee.vadds.s16 q4, q4, q5\n  ee.vadds.s16 q4, q4, q7\n"
#define JUP_PACK \
  "ee.vld.128.ip q6, %[c], 16\n  ee.vadds.s16 q0, q0, q6\n  ee.vadds.s16 q4, q4, q6\n"                 /* dither */ \
  "ee.vld.128.ip q6, %[c], 16\n  ee.vadds.s16 q2, q2, q6\n" \
  "ee.vld.128.ip q6, %[c], 16\n  ee.zero.q q7\n" \
  "ee.vmin.s16 q0, q0, q6\n  ee.vmin.s16 q2, q2, q6\n  ee.vmin.s16 q4, q4, q6\n" \
  "ee.vmax.s16 q0, q0, q7\n  ee.vmax.s16 q2, q2, q7\n  ee.vmax.s16 q4, q4, q7\n" \
  "ee.vld.128.ip q6, %[c], 16\n  ee.vmul.s16 q0, q0, q6\n  ee.vld.128.ip q5, %[c], 16\n  ee.andq q0, q0, q5\n"   /* red */ \
  "ee.vld.128.ip q5, %[c], 16\n  ee.vmul.s16 q3, q2, q5\n  ee.orq q0, q0, q3\n"                        /* green's top three bits */ \
  "ee.vld.128.ip q5, %[c], 16\n  ee.vmul.s16 q4, q4, q5\n  ee.vld.128.ip q5, %[c], 16\n  ee.andq q4, q4, q5\n  ee.orq q0, q0, q4\n" \
  "ssai 0\n  ee.vmul.s16 q2, q2, q6\n  ssai 11\n"                                                      /* and its lower three */ \
  "ee.vld.128.ip q5, %[c], 16\n  ee.andq q2, q2, q5\n  ee.orq q0, q0, q2\n" \
  "ee.vst.128.ip q0, %[out], 16\n" \
  "addi %[n], %[n], -1\n  bnez %[n], 1b\n"
JUP_HOT void colour_row(const int16_t *sum, const Lane::Ink *ink, const int16_t *pool, const int16_t *shade, uint16_t *out, int n) {
  const int16_t *c;
  if (!shade) {
    __asm__ volatile(
        "ssai 11\n"
        "1:\n" JUP_INK
        "ee.vld.128.ip q6, %[c], 16\n  ee.vmul.s16 q0, q0, q6\n  ee.vmul.s16 q4, q4, q6\n"
        "ee.vld.128.ip q6, %[c], 16\n  ee.vmul.s16 q2, q2, q6\n" JUP_PACK
        : [sum] "+r"(sum), [ink] "+r"(ink), [out] "+r"(out), [n] "+r"(n), [c] "=&r"(c)
        : [pool] "r"(pool)
        : "memory");
    return;
  }
  const int16_t *mix = pool + MIX_R * 8;
  __asm__ volatile(
      "ssai 11\n"
      "1:\n" JUP_INK
      "ee.vld.128.ip q1, %[shade], 16\n  ee.vld.128.ip q3, %[shade], 16\n  ee.vunzip.16 q1, q3\n"      // for red, for blue
      "ee.vmul.s16 q0, q0, q1\n  ee.vmul.s16 q4, q4, q3\n"
      "ee.vld.128.ip q6, %[mix], 16\n  ee.vmul.s16 q1, q1, q6\n"
      "ee.vld.128.ip q6, %[mix], -16\n  ee.vmul.s16 q3, q3, q6\n"
      "ee.vadds.s16 q1, q1, q3\n  ee.vmul.s16 q2, q2, q1\n"
      "addi %[c], %[c], 32\n" JUP_PACK
      : [sum] "+r"(sum), [ink] "+r"(ink), [shade] "+r"(shade), [mix] "+r"(mix), [out] "+r"(out), [n] "+r"(n), [c] "=&r"(c)
      : [pool] "r"(pool)
      : "memory");
}
#undef JUP_INK
#undef JUP_PACK
#else
inline void colour_row(const int16_t *sum, const Lane::Ink *ink, const int16_t *pool, const int16_t *shade, uint16_t *out, int n) {
  auto at = [&](int k, int i) { return (int) pool[k * 8 + i]; };
  for (; n--; ink++)
    for (int i = 0; i < 8; i++, sum++) {
      int r = *sum + ink->r + (ink->dr * i >> 3), g = *sum + ink->g + (ink->dg * i >> 3), b = *sum + ink->b + (ink->db * i >> 3);
      if (shade) {
        const int sr = *shade++, sb = *shade++;
        r = r * sr >> 11, b = b * sb >> 11, g = g * ((sr * at(MIX_R, i) >> 11) + (sb * at(MIX_B, i) >> 11)) >> 11;
      } else {
        r = r * at(GAIN_RB, i) >> 11, b = b * at(GAIN_RB, i) >> 11, g = g * at(GAIN_G, i) >> 11;
      }
      r = std::max(0, std::min(16383, r + at(DITHER_RB, i))), b = std::max(0, std::min(16383, b + at(DITHER_RB, i)));
      g = std::max(0, std::min(16383, g + at(DITHER_G, i)));
      *out++ = (uint16_t) ((r >> 6 & 0xF8) | g >> 11 | (b >> 1 & 0x1F00) | (g << 5 & 0xE000));
    }
}
#endif
JUP_HOT void limb_row(int16_t *out, int y, int x0, int x1, int dim) {
  const int down = 65536 - (int) ((y - 239.5f) * (y - 239.5f) / (RY * RY) * 65536);
  uint32_t *o = (uint32_t *) out + x0;
  const uint16_t *cross = across + x0, *end = across + x1;
  while (cross < end) {
    const int mu = (down - *cross++) >> 7;
    *o++ = mu <= 0 ? 0 : limb[mu > 511 ? 511 : mu];
  }
  if (dim < 256)
    for (int x = x0 * 2; x < x1 * 2; x++) out[x] = (int16_t) (out[x] * dim >> 8);
}

// ---- lettering and the menu ----------------------------------------------------------------------------------------------------
// What is written is a short list; every row draws the pieces it crosses.
struct Font {
  const Glyph *g;
  const uint8_t *bits;
};
static const Font FONTS[3] = {{FONT_BIG, BITS_BIG}, {FONT_MID, BITS_MID}, {FONT_SMALL, BITS_SMALL}};
enum FontId : uint8_t { BIG = 0, MIDDLE, SMALL };
struct Piece {
  int16_t x, y, w, h;                         // a box, or the start of a line of text on its baseline (h = 0)
  uint16_t ink;
  uint8_t font;
  char s[52];
};
static const int MAX_PIECES = 40;
inline Piece pieces[MAX_PIECES];
inline int npieces = 0;
inline int lettering = 0;                     // how clearly the list shows, out of 256

inline const Glyph &glyph_of(int font, char c) {
  int i = (uint8_t) c - 32;
  return FONTS[font].g[i < 0 || i > 96 ? 0 : i];
}
inline int width_of(int font, const char *s) {
  int w = 0;
  for (; *s; s++) w += glyph_of(font, *s).step;
  return w;
}
inline void box(int x, int y, int w, int h, uint16_t c) {
  if (npieces < MAX_PIECES) pieces[npieces++] = {(int16_t) x, (int16_t) y, (int16_t) w, (int16_t) h, c, 0, ""};
}
inline void put_text(int x, int y, int font, uint16_t c, const char *s) {
  if (npieces >= MAX_PIECES) return;
  Piece &p = pieces[npieces++] = {(int16_t) x, (int16_t) y, (int16_t) width_of(font, s), 0, c, (uint8_t) font, ""};
  snprintf(p.s, sizeof p.s, "%s", s);
}
inline uint16_t blend(uint16_t under, uint16_t over, int a) {   // a of 32; both as the chip likes them
  uint32_t u = (under | (uint32_t) under << 16) & 0x07E0F81Fu, o = (over | (uint32_t) over << 16) & 0x07E0F81Fu;
  u = (u + ((o - u) * a >> 5)) & 0x07E0F81Fu;
  return (uint16_t) (u | u >> 16);
}
JUP_HOT void pieces_row(uint16_t *line, int y) {
  for (int k = 0; k < npieces; k++) {
    const Piece &p = pieces[k];
    if (p.h) {
      if (y < p.y || y >= p.y + p.h) continue;
      const uint16_t c = swap16(p.ink);
      for (int x = p.x; x < p.x + p.w; x++) line[x] = c;
      continue;
    }
    if (y < p.y - 32 || y > p.y + 12) continue;
    const Font &f = FONTS[p.font];
    int x = p.x;
    for (const char *s = p.s; *s; s++) {
      const Glyph &g = glyph_of(p.font, *s);
      const int r = y - p.y - g.y;
      if (r >= 0 && r < g.h) {
        const uint8_t *bits = f.bits + g.at + r * ((g.w + 1) / 2);
        for (int i = 0; i < g.w; i++) {
          const int a = (bits[i >> 1] >> (i & 1 ? 0 : 4) & 15) * lettering >> 7, at = x + g.x + i;
          if (a && at >= 0 && at < W) line[at] = swap16(blend(swap16(line[at]), p.ink, std::min(32, a)));
        }
      }
      x += g.step;
    }
  }
}
inline void ring_row(uint16_t *line, int y) {                 // Earth to scale
  const int r = scene.ring, cx = W - 20 - r, cy = 20 + r, dy = y - cy;
  if (dy < -r || dy > r) return;
  const float out = sqrtf((r + 0.5f) * (r + 0.5f) - dy * dy), in2 = (r - 2.0f) * (r - 2.0f) - dy * dy, in = in2 > 0 ? sqrtf(in2) : 0;
  for (int side = -1; side <= 1; side += 2)
    for (int q = (int) in; q <= (int) out; q++) {
      const float cover = std::min(1.0f, std::min(q + 1 - in, out - q + 0.3f));
      const int x = cx + side * q;
      if (cover > 0 && x >= 0 && x < W) line[x] = swap16(blend(swap16(line[x]), 0xFFFF, (int) (cover * 32 * lettering / 256)));
    }
}

inline void send_row(const Lane &l, int y) {
#ifdef ESP_PLATFORM
  px::panel->draw_pixels_at(0, y, W, 1, (const uint8_t *) l.line, esphome::display::COLOR_BITNESS_565, true);
#else
  for (int x = 0; x < W; x++) px::buf[y * W + x] = swap16(l.line[x]);
#endif
}

// Puts pixel row y together from the one or two strips and two copies it is made of.
JUP_HOT void picture_row(Lane &l, int y) {
  const Scene &s = scene;
  const Map &m = *s.map;
  const bool disk = s.cam.globe();
  int i0 = 0, i1 = 60;
  if (disk) {
    const float half = disk_half[y];
    memset(l.line, 0, sizeof l.line);
    if (half < 1) return;
    i0 = std::max(0, (int) (239.5f - half) >> 3), i1 = std::min(60, ((int) (239.5f + half) >> 3) + 1);
  }
  const int32_t lat = disk ? disk_y[y] : (int32_t) (s.top + s.row * y);
  const int32_t *dx = disk ? disk_x + (y < H / 2 ? y : H - 1 - y) * 61 : flat_x;
  memset(l.sum + i0 * 8, 0, (i1 - i0) * 8 * sizeof(int16_t));
  int k[2], w[2];
  const int n = strips_at(lat, k, w);
  // Colour is softer than brightness in the map, and to the eye: two drawn rows share it, except where strips meet.
  const bool fresh = n > 1 || l.tint_for != y >> 2;
  if (fresh) memset(l.red, 0, sizeof l.red * 3), l.tint_sum = 0;
  for (int b = 0; b < n; b++) {
    const int16_t *off = offsets_row(l, y, k[b]);
    const int32_t base = s.lon - s.slid[k[b]], low = (m.rows - 1) * 65536 - 1024, top = m.top * 65536 + 32768;
    const int lift = s.lift[k[b]], wide = m.w;
    for (int p = 0; p < 2; p++) {
      const int wp = s.w[k[b]][p] * w[b] >> 8;
      if (!wp) continue;
      const int16_t *o = off + i0 * 4 + p;
      for (int i = i0; i <= i1; i++, o += 4) {
        const int32_t a = base + dx[i] + o[0] * 32, c = lat + o[2] * 32;
        l.ang[i] = a, l.lat[i] = c;
        l.tu[i] = (int32_t) (((uint32_t) (a & (TURN - 1)) >> 4) * wide >> 4) - 32768;
        const int32_t v = (int32_t) (((uint32_t) c >> 4) * wide >> 4) - top;
        l.tv[i] = v < 0 ? 0 : (v > low ? low : v);
      }
      if (fresh) tint_row(l, i0, i1, wp, wp - (wp * lift >> 8));
      gather_row(l, m, i0, i1);
      mix_row(l.got + i0, l.sum + i0 * 8, i1 - i0, wp * lift >> 8);
    }
  }
  if (fresh) {
    l.tint_for = n > 1 ? -1 : y >> 2;
    const int zero = l.tint_sum * 32;         // red and blue are kept with 128 added
    int r = 0, g = 0, b = 0;
    for (int i = i0; i <= i1; i++) {          // green from the other two, as brightness is made of all three
      const int rest = l.green[i - i0], cr = l.red[i - i0] - zero, cb = l.blue[i - i0] - zero;
      const int r1 = cr + rest, g1 = rest - ((cr * 130 + cb * 50) >> 8), b1 = cb + rest;
      if (i > i0) l.ink[i - 1] = {(int16_t) r, (int16_t) (r1 - r), (int16_t) g, (int16_t) (g1 - g), (int16_t) b, (int16_t) (b1 - b)};
      r = r1, g = g1, b = b1;
    }
  }
  // darker towards the bottom, under lettering
  const int bright = s.dim && y > s.dim_from ? 256 - std::min(256, (y - s.dim_from) * 256 / 70) * s.dim / 256 : 256;
  static const uint8_t ORDER[2][2] = {{0, 2}, {3, 1}};
  const int even = ORDER[y & 1][0] * 128 + 64, odd = ORDER[y & 1][1] * 128 + 64;
  for (int i = 0; i < 8; i += 2) {
    l.pool[DITHER_RB][i] = (int16_t) even, l.pool[DITHER_RB][i + 1] = (int16_t) odd;
    l.pool[DITHER_G][i] = (int16_t) (even / 2), l.pool[DITHER_G][i + 1] = (int16_t) (odd / 2);
  }
  if (disk) limb_row(l.limb, y, i0 * 8, i1 * 8, bright);
  else fill(l.pool[GAIN_RB], (int) (TO_RB * bright / 256)), fill(l.pool[GAIN_G], (int) (TO_G * bright / 256));
  colour_row(l.sum + i0 * 8, l.ink + i0, l.pool[0], disk ? l.limb + i0 * 16 : nullptr, l.line + i0 * 8, i1 - i0);
}
inline uint32_t draws = 0;
inline bool whole = false;                    // this frame draws every row: just after a cut
inline void draw_rows(Lane &l, int from, int to) {
  const int by = whole ? 1 : 2;
  l.tint_for = -1;
  for (int y = whole ? from : from + ((from ^ draws) & 1); y < to; y += by) {
    picture_row(l, y);
    if (scene.ring) ring_row(l.line, y);
    if (lettering) pieces_row(l.line, y);
    send_row(l, y);
  }
}

// ---- core 0 ------------------------------------------------------------------------------------------------------------------------
inline int share = 200;                       // rows above this one are core 0's
inline uint32_t help_us = 0, build_us = 0, build_sum = 0;
#ifdef ESP_PLATFORM
inline SemaphoreHandle_t go = nullptr, ready = nullptr;
inline void side_task(void *) {
  uint32_t rested = esphome::micros();
  TickType_t wait = 0;
  for (;;) {
    if (xSemaphoreTake(go, wait) == pdTRUE) {
      const uint32_t t0 = esphome::micros();
      draw_rows(*lane[0], 0, share);
      help_us = esphome::micros() - t0;
      xSemaphoreGive(ready);
    }
    wait = 0;
    const bool unpacking = un.which < 2;      // the sharp map and the nets by turns
    if (unpacking) unpack_step();
    if (build.on) {
      const uint32_t t0 = esphome::micros();
      build_step();
      build_sum += esphome::micros() - t0;
      if (build.done) build_us = build_sum, build_sum = 0;
    } else if (!unpacking) {
      wait = pdMS_TO_TICKS(20);
      rested = esphome::micros();
    }
    if (esphome::micros() - rested > 100000) vTaskDelay(1), rested = esphome::micros();
  }
}
#endif

// ---- what is written ----------------------------------------------------------------------------------------------------------------
enum Mode : uint8_t { RUN = 0, MENU };
inline Mode mode = RUN;
inline bool facts = false, menu_dirty = false;
inline uint32_t facts_ms = 0, view_ms = 0, touch_ms = 0, menu_ms = 0;
static const uint16_t WHITE = 0xFFFF;
inline uint16_t grey() { return px::hex(0xB9C0C8); }

inline const char *commas(int v, char *t, size_t n) {
  if (v >= 1000) snprintf(t, n, "%d,%03d", v / 1000, v % 1000);
  else snprintf(t, n, "%d", v);
  return t;
}
inline int tens(float v, int by) { return (int) lroundf(v / by) * by; }
inline void write_title() {
  char n[12], s[52];
  npieces = 0;
  put_text(18, 436, BIG, WHITE, VIEWS[view].name);
  snprintf(s, sizeof s, "%s%s\x80 real time", view == GLOBE ? "Clouds " : "", commas(SPEED_X[speed], n, sizeof n));
  put_text(19, 462, MIDDLE, grey(), s);
}
inline void write_facts() {
  struct Line {
    char name[20], value[40];
  } lines[5];
  int k = 0;
  char n[12];
  auto add = [&](const char *name, const char *fmt, auto... v) {
    snprintf(lines[k].name, sizeof lines[k].name, "%s", name);
    snprintf(lines[k++].value, sizeof lines[0].value, fmt, v...);
  };
  switch (view) {
    case GLOBE:
      add("Diameter", "88,846 miles, 11 Earths");
      add("Day", "9 h 56 min");
      add("Turning", "%d\x80 real time", (int) SPIN_X);
      break;
    case SPOT:
      add("Width", "%s miles, %.1f Earths", commas(tens(SPOT_WIDE, 100), n, sizeof n), SPOT_WIDE / 7918);
      add("One turn", "%.0f days", SPOT_HOURS / 24);
      add("Wind at the rim", "%d mph", tens(SPOT_MPH, 10));
      break;
    case EQUATOR:
      add("Jet at 8\x7f N", "%d mph east", tens(EQ_N_MPH, 10));
      add("Jet at 7\x7f S", "%d mph east", tens(EQ_S_MPH, 10));
      break;
    case NORTHERN:
      add("Jet at 24\x7f N", "%d mph east", tens(NORTH_JET_MPH, 10));
      break;
    case SOUTHERN:
      add("Oval BA", "%s miles wide", commas(tens(OVAL_WIDE, 100), n, sizeof n));
      add("White ovals", "40\x7f S");
      break;
    default:
      add("Shown", "a third of the way round");
      add("Latitudes", "60\x7f N to 60\x7f S");
  }
  add("Clouds", "%s\x80 real time", commas(SPEED_X[speed], n, sizeof n));
  add("Map", "Hubble, 11 December 2025");
  npieces = 0;
  const int top = 464 - (k - 1) * 25;
  put_text(18, top - 32, BIG, WHITE, VIEWS[view].name);
  for (int i = 0; i < k; i++) {
    put_text(19, top + i * 25, MIDDLE, grey(), lines[i].name);
    put_text(184, top + i * 25, MIDDLE, WHITE, lines[i].value);
  }
  if (view != GLOBE && view != WIDE) put_text(0, 0, MIDDLE, WHITE, "Earth");   // placed in the ring by frame()
}
struct Button {
  int x, y, w, h;
};
inline Button view_button(int i) { return {16 + i % 3 * 152, 84 + i / 3 * 66, 144, 58}; }
inline Button speed_button(int i) { return {16 + i * 152, 250, 144, 50}; }
inline Button tour_button(int i) { return {16 + i * 114, 338, 106, 50}; }
inline bool in(const Button &b, int x, int y) { return x >= b.x - 4 && x < b.x + b.w + 4 && y >= b.y - 4 && y < b.y + b.h + 4; }
inline void draw_page() {                     // the written pieces on a dark screen
  lettering = 256;
  Lane &l = *lane[1];
  for (int y = 0; y < H; y++) {
    for (int x = 0; x < W; x++) l.line[x] = swap16(px::hex(0x0C0D10));
    pieces_row(l.line, y);
    send_row(l, y);
  }
}
inline void draw_menu() {
  npieces = 0;
  const uint16_t on = px::hex(0xE9E1D2), off = px::hex(0x23262C), dark = px::hex(0x14161A);
  auto button = [&](const Button &b, const char *s, bool chosen) {
    box(b.x, b.y, b.w, b.h, chosen ? on : off);
    put_text(b.x + (b.w - width_of(SMALL, s)) / 2, b.y + b.h / 2 + 6, SMALL, chosen ? dark : WHITE, s);
  };
  put_text(17, 42, BIG, WHITE, "Jupiter");
  put_text(17, 74, SMALL, grey(), "View");
  for (int i = 0; i < NVIEWS; i++) button(view_button(i), i == GLOBE ? "Whole planet" : VIEWS[i].name, i == view);
  put_text(17, 240, SMALL, grey(), "Cloud speed, times real");
  for (int i = 0; i < 3; i++) {
    char n[12], s[16];
    snprintf(s, sizeof s, "%s\x80", commas(SPEED_X[i], n, sizeof n));
    button(speed_button(i), s, i == speed);
  }
  put_text(17, 328, SMALL, grey(), "Change view");
  for (int i = 0; i < 4; i++) {
    char s[12];
    if (TOUR_MIN[i]) snprintf(s, sizeof s, "%d min", TOUR_MIN[i]);
    else snprintf(s, sizeof s, "Off");
    button(tour_button(i), s, i == tour);
  }
  put_text(17, 430, SMALL, grey(), "Map: NASA/ESA Hubble, OPAL, 11 December 2025");
  put_text(17, 454, SMALL, grey(), "Winds: measured between two Hubble maps");
  draw_page();
}

// ---- driver -----------------------------------------------------------------------------------------------------------------------------
inline double clock_h = 0;                    // hours of Jupiter's weather since the start
inline Camera cam;                            // what is on the screen
inline Camera next_cam;                       // what will be, once its net is ready
inline bool cutting = false;
inline State states[3];
inline State *st_a = nullptr, *st_b = nullptr, *st_c = nullptr;
static const float NET_MS = 400;               // between two nets, if core 0 keeps up
inline float span_ms = NET_MS;
inline uint32_t last_ms = 0, rate_ms = 0, total = 0, draw_us = 0;
inline float pan_from_x = 0, pan_from_y = 0;
inline double lon_from = 0;
inline bool dragging = false;
inline uint32_t down_for = 0;

inline float hours_ms() { return SPEED_X[speed] / 3600000.0f; }
inline float spin_ms() { return 360.0f * SPIN_X / DAY_S / 1000; }              // degrees a millisecond
inline bool sharp() { return full.ready; }
inline void go_to(int v) {
  view = (v + NVIEWS) % NVIEWS;
  const ViewDef &d = VIEWS[view];
  next_cam = {};
  next_cam.view = view, next_cam.lat = d.lat, next_cam.ppd = d.ppd;
  next_cam.lon = fmod(d.lon + strip_lon(d.strip, clock_h) + 720, 360);
  cutting = true;
  facts = false;
  view_ms = esphome::millis();
}
// How far up and down a close view can be dragged: as far as the sharp map goes.
inline void keep_inside(Camera &c) {
  if (c.globe()) return;
  const float top = c.ppd > 8 ? 90 - FULL_TOP / 10.0f : 78, low = c.ppd > 8 ? 90 - (FULL_TOP + FULL_ROWS) / 10.0f : -78;
  c.pany = std::max((int) ((c.lat - top) * c.ppd) + H / 2, std::min((int) ((c.lat - low) * c.ppd) - H / 2, c.pany));
}
inline void show_menu(bool yes) {
  mode = yes ? MENU : RUN;
  menu_dirty = yes, menu_ms = esphome::millis();
  whole = !yes;
  if (!yes) view_ms = menu_ms;
}
inline void menu_tap(int x, int y) {
  for (int i = 0; i < NVIEWS; i++)
    if (in(view_button(i), x, y)) {
      go_to(i), save(), show_menu(false);
      return;
    }
  for (int i = 0; i < 3; i++)
    if (in(speed_button(i), x, y) && speed != i) speed = i, next_cam = cam, cutting = true;   // the nets were made for the old speed
  for (int i = 0; i < 4; i++)
    if (in(tour_button(i), x, y)) tour = i;
  save();
  menu_dirty = true, menu_ms = esphome::millis();
}
inline void touches(uint32_t now) {
  px::Touch &t = px::touch;
  if (px::pressing()) {
    touch_ms = now, down_for = now - t.down_ms;
    const int dx = t.x - t.down_x, dy = t.y - t.down_y;
    if (mode == RUN && !cutting && !dragging && !t.held_fired && (abs(dx) > 14 || abs(dy) > 14)) {
      dragging = true, t.held_fired = true;   // neither a tap nor a hold any more
      pan_from_x = cam.panx + dx, pan_from_y = cam.pany + dy, lon_from = cam.lon;
    }
    if (dragging) {
      if (cam.globe()) cam.lon = lon_from - dx / 4.0;
      else cam.panx = (int) pan_from_x - dx, cam.pany = (int) pan_from_y - dy, keep_inside(cam);
      return;
    }
  }
  const px::Event e = px::poll();
  const bool flick = down_for < 400;
  if (!px::pressing()) dragging = false;
  if (e == px::NONE) return;
  const int x = px::event_x, y = px::event_y;
  if (mode == MENU) {
    if (e == px::TAP) menu_tap(x, y);
    else show_menu(false);
  } else if (e == px::HOLD) {
    facts = false;
    show_menu(true);
  } else if ((e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) && flick) {
    go_to(view + (e == px::SWIPE_LEFT ? 1 : -1));
    save();
  } else if (e == px::TAP) {
    facts = !facts, facts_ms = now;
    if (!facts) view_ms = now - 60000;        // no title after the facts
  }
}
// Keeps a net ready on either side of the moment on the screen, and has the one after that worked out in time.
inline bool st_ready = false;                 // st_c holds the net after st_b
inline void spare_state() {
  for (State &s : states)
    if (&s != st_a && &s != st_b) st_c = &s;
}
inline void tend_nets() {
  if (build.done) {
    build.done = false;
    if (!cutting) {
      st_ready = true;
#ifdef ESP_PLATFORM
      const float took = esphome::millis() - build.began;     // core 0 draws as well: leave it a little longer than that
      span_ms += (std::max(NET_MS, std::min(1500.0f, took * 1.3f)) - span_ms) * 0.3f;
#endif
    } else if (build.cam.view == next_cam.view && build.cam.lon == next_cam.lon) {  // not one begun before a second flick
      cam = next_cam, cutting = false, whole = true, st_ready = false;
      st_a = st_b = build.st;
      spare_state();
    }
  }
  if (st_ready && !cutting && clock_h >= st_b->t) {
    st_a = st_b, st_b = st_c, st_ready = false;
    spare_state();
  }
  if (build.on) return;
  if (cutting) {
    st_ready = false;
    build_start(next_cam, clock_h, span_ms * 2 * hours_ms(), st_c);
  } else if (st_a && !st_ready) {
    Camera c = cam;
    const double at = std::max(clock_h, st_b->t) + span_ms * hours_ms();
    c.lon = cam.lon + (c.globe() ? -spin_ms() / hours_ms() : VIEWS[c.view].drift) * (at - clock_h);
    build_start(c, at, span_ms * 2 * hours_ms(), st_c);
  }
}
inline void set_scene(uint32_t now) {
  Scene &s = scene;
  s.cam = cam, s.a = st_a, s.b = st_b;
  const double d = st_b->t - st_a->t;
  s.f = d > 0 ? (int) std::max(0.0, std::min(300.0, (clock_h - st_a->t) / d * 256)) : 0;
  s.map = !cam.globe() && cam.ppd > 8 && sharp() ? &full : &mid;
  if (cam.globe()) {
    s.lon = angle(cam.lon);
  } else {
    s.lon = angle(cam.lon + (cam.panx - W / 2) / cam.ppd);
    s.top = (90 - cam.lat + (cam.pany - H / 2) / cam.ppd) * DEG, s.row = DEG / cam.ppd;
    for (int i = 0; i <= 60; i++) flat_x[i] = (int32_t) lroundf(i * GRID / cam.ppd * DEG);
  }
  for (int k = 0; k < STRIPS; k++) {
    s.slid[k] = angle(strip_lon(k, clock_h));
    int w = (int) lroundf(256 * copy_weight(k, 0, clock_h));
    if (w < 3) w = 0;
    if (w > 253) w = 256;
    s.w[k][0] = w, s.w[k][1] = 256 - w;
    // Two pictures mixed half and half look duller than either, so the detail is raised a little while they are.
    const float q = w / 256.0f;
    s.lift[k] = (int) lroundf(256 * powf(q * q + (1 - q) * (1 - q), -0.2f));
  }
  // The title for a few seconds after a cut, the facts while they are open.
  const uint32_t age = now - view_ms;
  const float title = age < 8000 ? std::min(1.0f, std::min(age / 400.0f, (8000 - age) / 800.0f)) : 0;
  const bool close = !cam.globe() && cam.view != WIDE;
  lettering = facts ? 256 : (int) (256 * title), s.ring = 0;
  if (facts) {
    write_facts();
    if (close) {
      const float lat = (cam.lat - cam.pany / cam.ppd) * 0.0174533f;
      const float e2 = 0.12552f, sl = sinf(lat), miles_deg = 44423 * cosf(lat) / sqrtf(1 - e2 * sl * sl) * 0.0174533f;
      s.ring = (int) lroundf(3959 / miles_deg * cam.ppd);
      Piece &p = pieces[npieces - 1];
      p.x = (int16_t) (W - 20 - s.ring - p.w / 2), p.y = (int16_t) (20 + s.ring + 7);
    }
    s.dim = 215, s.dim_from = std::max(0, pieces[0].y - 62);
  } else if (lettering) {
    write_title();
    s.dim = cam.globe() ? 0 : lettering * 190 / 256, s.dim_from = 376;
  } else {
    npieces = 0, s.dim = 0;
  }
}

inline void frame() {
  if (!lane[0] || !lane[1]) return;
  if (broken) {
    if (!npieces) put_text(18, 246, MIDDLE, WHITE, "The map can't be loaded"), draw_page();
    return;
  }
  const uint32_t now = esphome::millis();
  const uint32_t dt = std::min<uint32_t>(200, now - last_ms);
  last_ms = now;
  touches(now);
  if (!mid.ready) return;                     // the first second: still unpacking
  if (mode == MENU) {
    if (menu_dirty) draw_menu(), menu_dirty = false;
    if (now - menu_ms > 60000) show_menu(false);
    return;
  }
  if (st_a) {
    const double was = clock_h;
    clock_h += dt * hours_ms();
    clock_h = std::min(clock_h, st_b->t + (st_b->t - st_a->t) * 0.17);   // wait if core 0 is late, and just after a cut
    if (!dragging) cam.lon += cam.globe() ? -spin_ms() * dt : VIEWS[cam.view].drift * (clock_h - was);
    cam.lon = fmod(cam.lon + 720, 360);
  }
  if (facts && now - facts_ms > 30000) facts = false, view_ms = now - 60000;
  if (TOUR_MIN[tour] && !facts && !cutting && std::min(now - view_ms, now - touch_ms) > TOUR_MIN[tour] * 60000u) go_to(view + 1);
  tend_nets();
#ifndef ESP_PLATFORM
  while (build.on) build_step();
  tend_nets();
#endif
  if (!st_a) return;
  set_scene(now);
  const uint32_t t0 = esphome::micros();
#ifdef ESP_PLATFORM
  xSemaphoreGive(go);
  draw_rows(*lane[1], share, H);
  const uint32_t mine = esphome::micros() - t0;
  xSemaphoreTake(ready, portMAX_DELAY);
  // Move the line between the two cores towards where they finish together, with core 0's part of a net counted in.
  static float period = 40;
  period += (dt - period) * 0.05f;
  const uint32_t his = help_us + (uint32_t) (build_us * std::min(0.6f, period / NET_MS * 1.2f));
  if (his + 800 < mine) share = std::min(H - 40, share + 4);
  else if (his > mine + 800) share = std::max(40, share - 4);
#else
  draw_rows(*lane[0], 0, share);
  draw_rows(*lane[1], share, H);
#endif
  whole = false;
  draws++, total++;
  draw_us = (draw_us * 7 + (esphome::micros() - t0)) / 8;
#ifdef ESP_PLATFORM
  static uint32_t was = 0;
  if (now - rate_ms >= 20000) {
    ESP_LOGI("jupiter", "%s: %.1f frames/s, drawing %.1f ms, net %.1f ms every %.0f, %d rows on core 0, hour %.0f, internal free %u, PSRAM free %u",
             VIEWS[view].name, (total - was) * 1000.0f / (now - rate_ms), draw_us / 1000.0f, build_us / 1000.0f, span_ms, share, clock_h,
             (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    rate_ms = now, was = total;
  }
#endif
}

inline void update(const std::string &) {}
inline std::string report() {
  char t[160];
  snprintf(t, sizeof t, "view %d speed %d tour %d facts %d mode %d hour %.2f lon %.2f pan %d %d slots %d sharp %d", view, speed, tour,
           facts, mode, clock_h, cam.lon, cam.panx, cam.pany, build.slots, sharp());
  return t;
}
inline void init() {
#ifdef ESP_PLATFORM
  heap_caps_free(px::buf), heap_caps_free(px::prev);          // rows go straight to the panel
  px::buf = px::prev = nullptr;
#endif
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save s{};
  if (pref.load(&s) && s.magic == MAGIC) view = s.view % NVIEWS, speed = s.speed % 3, tour = s.tour % 4;
  wind = jupiter_bin + WIND_AT, tint = jupiter_bin + TINT_AT;
  // Most-read first: whatever doesn't fit in internal RAM lands in PSRAM.
  for (Lane *&l : lane) l = (Lane *) fast_alloc(sizeof(Lane));
  limb = (uint32_t *) fast_alloc(512 * 4), across = (uint16_t *) fast_alloc(W * 2);
  eddy = (uint8_t *) fast_alloc(EDDY_SIZE * 2);
  for (int i = 0; eddy && i < EDDY_SIZE * 2; i++) {
    const int k = i % EDDY_SIZE, r = k / EDDY_STRIDE & 63, c = k % EDDY_STRIDE & 127;
    eddy[i] = jupiter_bin[EDDY_AT + i / EDDY_SIZE * 8192 + r * 128 + c];
  }
  mid.w = MID_W, mid.rows = MID_ROWS, mid.top = MID_TOP, mid.left = 32, mid.stride = MID_W + 32 + 128;
  full.w = FULL_W, full.rows = FULL_ROWS, full.top = FULL_TOP, full.left = 32, full.stride = FULL_W + 32 + 80;
  for (Map *m : {&mid, &full}) m->pix = (uint8_t *) slow_alloc(m->stride * m->rows);
  for (State &t : states) t.n = (Node *) slow_alloc((MAX_SLOTS + 1) * NODES * sizeof(Node));   // and one that stays at rest
  disk_x = (int32_t *) slow_alloc(H / 2 * 61 * 4);
#ifdef ESP_PLATFORM
  if (!mid.pix || !full.pix || !states[2].n || !disk_x) {
    ESP_LOGE("jupiter", "not enough PSRAM: %u free", (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    broken = true;
    return;
  }
#endif
  build_tables();
  st_c = &states[0];
  last_ms = esphome::millis();
  go_to(view);
#ifdef ESP_PLATFORM
  go = xSemaphoreCreateBinary(), ready = xSemaphoreCreateBinary();
  xTaskCreatePinnedToCore(side_task, "jupiter", 8192, nullptr, 1, nullptr, 0);
#else
  unpack_all();
#endif
}

}  // namespace jupiter
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
