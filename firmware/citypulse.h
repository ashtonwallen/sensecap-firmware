// City Pulse: a city's buses, trams, trains, metros and ferries as moving lights whose trails draw the street map.
// Nothing else draws it: a street is there because something drove along it, and is bright because much does.
//
// A day is replayed in about five minutes, from a black screen; then LIVE follows the vehicles in real time. Settings
// are on the page that opens on hold.
//
// The PC (companion/sensecap/citypulse.py) records the vehicles and sends their paths in chunks of time, as pixels:
//   a path     x, y (eighths of a pixel, 16 bits each), start (time steps, 16 bits), kind, number of steps
//   its steps  3 bytes each: time, x, y since the last point
//   flashes    7 bytes each after the paths: time step, x, y, 0 doors opening or 1 a request for a green light
// Lines, tab-separated (one or more a message):
//   C view start seconds unit live vehicles paths flashes bytes offset data   part of a chunk; picture.h's 6-bit text
//   L view start            chunks that end before this are no longer wanted
//   I view now lag utcoffset status     lag: how many seconds the live picture runs behind
//   N count:utcoffset,...   vehicles now and local time for every view
//   T name destination facts            the card of the vehicle that was tapped
// A new chunk replaces the live ones inside it: short ones are joined into longer ones as time goes on, and a finished
// chunk also takes the place of live ones that reach beyond its end.
// The screen reports "v<view> l<replay> m<KB for chunks> b<boot> n<chunks held> k<start>:<seconds>:<path>:<second>".
//
// Trails are four bytes a pixel: red, green and blue light, each the logarithm of its brightness, and one spare. Fading
// is then a plain subtraction that stays even down to the faintest glow. Fresh light fades in about half an hour of
// city time, the last part far more slowly, so a day's traffic stays as a web into the night. Core 0 moves the
// vehicles and draws their trails; then both cores put the picture together, a strip of rows at a time in internal RAM,
// with a glow: the light of every 8 x 8 pixels, blurred and laid over them. flightpatterns.h works much the same way.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "esphome/core/preferences.h"
#include "citypulse_font.h"
#ifdef ESP_PLATFORM
#include "esphome/core/log.h"
#include "esp_attr.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
// Compiled -O2 with the inner loops in IRAM: flash code runs through a cache the display shares.
#define CP_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define CP_HOT inline
#endif
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace citypulse {

static const int W = 480, H = 480, STRIP = 8, BLOCKS = W / 8;
static const int MAX_PATHS = 7000, MAX_HEADS = 8000;
static const int KINDS = 5, LOOPS = 4;
static const char *KIND_NAMES[KINDS] = {"BUS", "TRAM", "TRAIN", "METRO", "FERRY"};
static const int GRAPH_TOP = 424;     // touches from here down are for the timeline

// ---- memory ------------------------------------------------------------------------------------------------
inline void *slow_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {  // internal RAM while there is room, keeping a reserve for Wi-Fi and the API
#ifdef ESP_PLATFORM
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 55000) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
      memset(p, 0, n);
      return p;
    }
  }
#endif
  return slow_alloc(n);
}

// ---- chunks ------------------------------------------------------------------------------------------------
struct Chunk {
  uint32_t t0 = 0;
  int dur = 0, unit = 1000, count = 0, paths = 0, flashes = 0;
  uint32_t size = 0, got = 0;
  bool live = false;
  uint8_t *data = nullptr;  // in PSRAM
  bool whole() const { return got >= size; }
  uint32_t end() const { return t0 + dur; }
};
inline std::vector<Chunk> chunks;  // by start time
inline int view = 0, loop = 3;
inline bool tour = true;
inline int utc_off = 0, lag = 20;
inline std::string status = "WAITING FOR PC";
inline int counts[NV], offsets[NV];
inline bool have_counts = false;
inline double clock_base = 0;      // unix time minus millis()/1000, from the PC
inline uint32_t clock_rx = 0, room_kb = 0, boot_id = 0;
inline double unix_now() { return clock_base + esphome::millis() / 1000.0; }

inline uint32_t playing_t0 = 0;    // the chunk whose paths the vehicles are on, 0 none
inline void drop_chunk(size_t i) {
  free(chunks[i].data);
  chunks.erase(chunks.begin() + i);
  playing_t0 = 0;                  // the vehicles may have been reading it
}

// index of the chunk that covers time t, or -1; a finished one before a live one
inline int chunk_at(double t) {
  int found = -1;
  for (int i = (int) chunks.size() - 1; i >= 0; i--)
    if (chunks[i].whole() && t >= chunks[i].t0 && t < chunks[i].end()) {
      if (!chunks[i].live) return i;
      if (found < 0) found = i;
    }
  return found;
}
inline double newest_end() {
  double e = 0;
  for (auto &c : chunks)
    if (c.whole()) e = std::max(e, (double) c.end());
  return e;
}

// ---- pictures in memory ------------------------------------------------------------------------------------
inline uint32_t *trail = nullptr;   // red, green, blue light from the low byte up
inline uint8_t *over = nullptr;     // text over the map: colour in the high four bits, cover in the low four
inline uint8_t over_row[H] = {};    // rows that have any
// The map is painted in pieces of 16 pixels (a cache line of trails), and only those that hold light, held some in the last frame or are due for
// their regular turn. External memory is what limits the frame rate here.
static const int PIECE = 16, PIECES = W / PIECE;
static const uint32_t ALL = (1u << PIECES) - 1;
inline std::atomic<uint32_t> occupied[H] = {};  // pieces whose trail may hold light
inline uint32_t shown[H] = {};      // pieces with light in the panel's picture
inline uint8_t stale[H] = {};       // rows to paint whole, because their words changed
struct Head {
  int16_t x, y;                     // 1/4 pixel
  uint8_t kind, level;              // vehicle kinds, then RING and SPARK; 0..15
};
enum { RING = KINDS, SPARK, HEADS };
inline Head *loose = nullptr, *heads[2] = {};
inline uint16_t *row_at[2] = {};    // first head of each row in the sorted list

// ---- light ------------------------------------------------------------------------------------------------
// A light value holds red, green and blue as 9 bits each with a spare bit above, so sums can be capped cheaply.
static const float FULL = 150.0f;   // light that gives 63 % of full brightness
static const int OCT = 23;          // steps of a trail byte that double its light
static const int FRESH = 112, WEB = 70;  // a new trail; where the slow fading starts
static const int AMOUNTS = 24;      // amounts of light, each a third of an octave below the one before
static const float HUE[KINDS][3] = {{0.07f, 0.36f, 1.0f},   // bus: blue
                                    {0.10f, 1.05f, 0.34f},  // tram: green
                                    {1.00f, 0.20f, 0.95f},  // train: magenta
                                    {1.30f, 0.46f, 0.04f},  // metro: orange
                                    {0.75f, 0.85f, 0.80f}}; // ferry: white
// What one of them adds to its trail: a metro carries many buses' worth of people and there are few of them.
static const float WEIGHT[KINDS] = {1.0f, 1.15f, 1.9f, 1.9f, 1.6f};
struct Luts {
  uint32_t red[256], green[256], blue[256];  // trail byte to light
  uint32_t tr[512], tg[512], tb[512];        // light to 5 or 6 bits with 4 more for dithering
  uint32_t dither[4][4];
  uint16_t dark[4][4];                       // the ground where there is no light, ready for the panel
  uint8_t add[AMOUNTS][256];                 // trail byte after that much more light
  uint8_t share[KINDS][17][3];               // amount for a kind, sixteenths of a pixel covered, channel; 255 none
  uint32_t head[HEADS][16][16];              // kind, level, weight
  uint8_t sprite[16][25];                    // head shape at quarter-pixel offsets
};
inline Luts *lut = nullptr;
static const float GROUND[3] = {2.0f, 3.5f, 9.0f};
inline uint32_t pack(float r, float g, float b) {
  auto q = [](float v) { return (uint32_t) std::min(511.0f, std::max(0.0f, v + 0.5f)); };
  return q(r) << 20 | q(g) << 10 | q(b);
}
inline uint32_t sum(uint32_t a, uint32_t b) {
  uint32_t s = a + b, o = s & 0x20080200u;
  return o ? (s & ~o) | (o - (o >> 9)) : s;
}
inline uint16_t swap16(uint16_t v) { return (uint16_t) (v >> 8 | v << 8); }
inline uint32_t ground_light = 0;

inline void build_luts() {
  Luts &L = *lut;
  auto curve = [](float v) { return std::min(1.0f, (1 - expf(-v / FULL)) / (1 - expf(-3.1f))); };
  for (int v = 0; v < 512; v++) {
    float y = curve(v);
    L.tr[v] = (uint32_t) (y * 31 * 16 + 0.5f) << 20;
    L.tg[v] = (uint32_t) (y * 63 * 16 + 0.5f) << 10;
    L.tb[v] = (uint32_t) (y * 31 * 16 + 0.5f);
  }
  static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  for (int j = 0; j < 4; j++)
    for (int i = 0; i < 4; i++) {
      uint32_t d = BAYER[j][i];
      L.dither[j][i] = d << 20 | d << 10 | d;
      int r = (int) (curve(GROUND[0]) * 31 + d / 16.0f), g = (int) (curve(GROUND[1]) * 63 + d / 16.0f), b = (int) (curve(GROUND[2]) * 31 + d / 16.0f);
      L.dark[j][i] = swap16((uint16_t) (r << 11 | g << 5 | b));
    }
  ground_light = pack(GROUND[0], GROUND[1], GROUND[2]);
  for (int a = 0; a < AMOUNTS; a++)
    for (int v = 0; v < 256; v++) {
      float more = powf(2.0f, FRESH / (float) OCT + 1.0f - a / 3.0f), have = powf(2.0f, v / (float) OCT) - 1;
      L.add[a][v] = (uint8_t) std::min(255.0f, OCT * log2f(have + more + 1) + 0.5f);
    }
  for (int h = 0; h < HEADS; h++)
    for (int l = 0; l < 16; l++)
      for (int w = 0; w < 16; w++) {
        float a = w / 15.0f * (l + 1) / 16.0f * (h == RING ? 260 : h == SPARK ? 700 : 560), c[3];
        float white = h >= KINDS ? 1.0f : 0.42f * (w / 15.0f) * (w / 15.0f);  // nearly white in the middle, its kind's colour around it
        for (int i = 0; i < 3; i++) c[i] = a * (white * 0.9f + (1 - white) * (h < KINDS ? HUE[h][i] : 0));
        L.head[h][l][w] = pack(c[0], c[1], c[2]);
      }
  for (int p = 0; p < 16; p++)
    for (int j = 0; j < 5; j++)
      for (int i = 0; i < 5; i++) {
        float dx = i - 2 - (p & 3) / 4.0f, dy = j - 2 - (p >> 2) / 4.0f, r2 = dx * dx + dy * dy;
        L.sprite[p][j * 5 + i] = (uint8_t) std::min(15.0f, 15 * (expf(-r2 / 0.7f) + 0.12f * expf(-r2 / 3.0f)) + 0.3f);
      }
}
inline void build_shares() {
  for (int k = 0; k < KINDS; k++)
    for (int w = 0; w < 17; w++)
      for (int c = 0; c < 3; c++) {
        float a = w / 16.0f * HUE[k][c] * WEIGHT[k];
        int n = a > 0 ? (int) lroundf((1 - log2f(a)) * 3) : 255;
        lut->share[k][w][c] = (uint8_t) (n < 0 ? 0 : n >= AMOUNTS ? 255 : n);
      }
}
// Trail bytes to light. Like an eye, the picture opens up when the city is dark and closes when it is bright, but
// only so far: night still looks like night.
inline float exposure = 1.0f;
inline void expose() {
  static float was = 0;
  if (fabsf(exposure - was) < 0.015f) return;
  was = exposure;
  for (int v = 1; v < 256; v++) {
    // above a new trail's brightness light grows at less than half the pace, so that the busiest streets still differ;
    // the last steps before nothing go out gently instead of stopping at a visible edge
    float s = (v - FRESH) / (float) OCT;
    float a = 62.0f * exposure * powf(2.0f, v > FRESH ? s * 0.46f : s * 0.8f) * std::min(1.0f, v / 26.0f);
    lut->red[v] = pack(a, 0, 0), lut->green[v] = pack(0, a, 0), lut->blue[v] = pack(0, 0, a);
  }
}

// ---- moving the vehicles (core 0) ------------------------------------------------------------------------------
struct Walker {              // one path and how far along it the vehicle is
  const uint8_t *next;       // the step after this one
  int16_t x, y;              // where this step starts, 1/8 pixel
  int16_t lx, ly;            // where its trail has got to, 1/16 pixel
  uint16_t t;                // when this step starts
  uint8_t dt;
  int8_t dx, dy;
  uint8_t left;              // steps after this one
  uint8_t kind, on;          // on: 0 not there yet, 1 under way, 2 gone
};
inline Walker *walkers = nullptr;
inline int n_walkers = 0;
inline int playing_dur = 0;
inline int out_now[KINDS] = {}, out_shown[KINDS] = {};   // vehicles in the picture: as counted, as written down
inline int follow_path = -1, follow_x = 0, follow_y = 0, follow_kind = 0;  // the tapped vehicle, 1/16 pixel

// Adds half a pixel's length of trail at x, y (1/16 pixel), shared between the four pixels around it.
CP_HOT void spark(int x, int y, const uint8_t (*share)[3]) {
  x -= 8, y -= 8;
  const int ix = x >> 4, iy = y >> 4;
  if ((unsigned) ix >= W - 1 || (unsigned) iy >= H - 1) return;
  const int fx = x & 15, fy = y & 15, w11 = fx * fy >> 4, w[4] = {16 - fx - fy + w11, fx - w11, fy - w11, w11};
  uint32_t *t = trail + iy * W + ix;
  for (int k = 0; k < 4; k++) {
    if (w[k] < 2) continue;
    uint8_t *q = (uint8_t *) (t + (k & 1) + (k >> 1) * W);
    const uint8_t *s = share[w[k]];
    for (int c = 0; c < 3; c++)
      if (s[c] != 255) q[c] = lut->add[s[c]][q[c]];
  }
  const uint32_t bits = 1u << (ix >> 4) | 1u << ((ix + 1) >> 4);
  for (int j = 0; j < 2; j++)
    if ((occupied[iy + j].load() & bits) != bits) occupied[iy + j].fetch_or(bits);
}
CP_HOT void draw_to(Walker &w, int x, int y) {
  const int dx = x - w.lx, dy = y - w.ly, d = std::max(abs(dx), abs(dy));
  if (d < 8) return;
  const int steps = std::min(96, d >> 3);
  for (int k = 1; k <= steps; k++) spark(w.lx + dx * k / steps, w.ly + dy * k / steps, lut->share[w.kind]);
  w.lx = (int16_t) x, w.ly = (int16_t) y;
}
inline void load_step(Walker &w) { w.dt = w.next[0], w.dx = (int8_t) w.next[1], w.dy = (int8_t) w.next[2], w.next += 3, w.left--; }
// Sets every vehicle of a chunk to its first point.
CP_HOT void start_chunk(const Chunk &c) {
  const uint8_t *p = c.data, *stop = c.data + c.size - c.flashes * 7;
  int n = 0;
  for (; n < c.paths && n < MAX_PATHS && p + 8 <= stop; n++) {
    Walker &w = walkers[n];
    w.x = (int16_t) (p[0] | p[1] << 8), w.y = (int16_t) (p[2] | p[3] << 8), w.t = (uint16_t) (p[4] | p[5] << 8);
    w.kind = (uint8_t) std::min<int>(p[6], KINDS - 1), w.left = p[7], w.next = p + 8, w.on = 0;
    w.lx = (int16_t) (w.x * 2), w.ly = (int16_t) (w.y * 2);
    p += 8 + 3 * w.left;
    if (!w.left || p > stop) w.on = 2, w.left = 0;
    else load_step(w);
  }
  n_walkers = n;
  playing_t0 = c.t0, playing_dur = c.dur;
}
// The vehicle that is being followed goes on in another path: the one that is where it was.
inline void find_followed() {
  if (follow_path < 0) return;
  int best = 40;
  follow_path = -1;
  for (int i = 0; i < n_walkers; i++) {
    const Walker &w = walkers[i];
    if (w.kind != follow_kind || !(w.on == 1 || (w.on == 0 && w.t <= 1))) continue;
    const int d = abs(w.lx - follow_x) + abs(w.ly - follow_y);
    if (d < best) best = d, follow_path = i;
  }
}
// Moves every vehicle to time `at` (time steps and 8 bits of fraction), drawing trails on the way when `draw`, and
// lists the lights when n_heads is not negative.
CP_HOT int move(int at, bool draw, int n_heads, int level) {
  for (int i = 0; i < n_walkers; i++) {
    Walker &w = walkers[i];
    if (w.on == 2 || at < w.t << 8) continue;
    while (at >= (w.t + w.dt) << 8) {
      w.x += w.dx, w.y += w.dy, w.t += w.dt;
      if (draw && w.on) draw_to(w, w.x * 2, w.y * 2);
      else w.lx = (int16_t) (w.x * 2), w.ly = (int16_t) (w.y * 2);
      w.on = 1;
      if (!w.left) {
        w.on = 2;
        break;
      }
      load_step(w);
    }
    if (w.on == 2) continue;
    w.on = 1;
    const int f = at - (w.t << 8);
    const int x = w.x * 2 + (w.dx * f / w.dt >> 7), y = w.y * 2 + (w.dy * f / w.dt >> 7);
    if (draw) draw_to(w, x, y);
    else w.lx = (int16_t) x, w.ly = (int16_t) y;
    if (i == follow_path) follow_x = x, follow_y = y, follow_kind = w.kind;
    if (n_heads < 0 || n_heads >= MAX_HEADS || x < -32 || y < -32 || x >= (W + 2) * 16 || y >= (H + 2) * 16) continue;
    if (x >= 0 && y >= 0 && x < W * 16 && y < H * 16) out_now[w.kind]++;
    loose[n_heads++] = {(int16_t) (x >> 2), (int16_t) (y >> 2), w.kind, (uint8_t) level};
  }
  return n_heads;
}
// Doors opening and requests for a green light: a ring that grows, a light that flares up.
struct Flash {
  int16_t x, y;              // pixels
  uint8_t which;
  uint32_t ms;
};
static const int MAX_FLASHES = 48;
inline Flash flashes[MAX_FLASHES];
inline int flash_no = 0;
inline void light_flashes(const Chunk &c, double from, double to, uint32_t ms) {
  const uint8_t *p = c.data + c.size - c.flashes * 7;
  if (to - from > 2) return;    // after a jump they would all come at once
  const int a = (int) ((from - c.t0) * 1000 / c.unit), b = (int) ((to - c.t0) * 1000 / c.unit);
  for (int i = 0; i < c.flashes; i++, p += 7) {
    const int t = p[0] | p[1] << 8;
    if (t < a || t >= b) continue;
    flashes[flash_no++ % MAX_FLASHES] = {(int16_t) ((int16_t) (p[2] | p[3] << 8) >> 3), (int16_t) ((int16_t) (p[4] | p[5] << 8) >> 3), p[6], ms};
  }
}
inline int add_flashes(int n, uint32_t ms) {
  for (auto &f : flashes) {
    const uint32_t age = ms - f.ms;
    if (!f.ms || age >= 1300) continue;
    if (f.which) {                             // a star with four short points
      if (age >= 600) continue;
      const int fade = 15 - age * 15 / 600;
      for (int i = 0; i < 5 && n < MAX_HEADS; i++) {
        static const int8_t AT[5][2] = {{0, 0}, {-3, 0}, {3, 0}, {0, -3}, {0, 3}};
        loose[n++] = {(int16_t) ((f.x + AT[i][0]) * 4), (int16_t) ((f.y + AT[i][1]) * 4), SPARK, (uint8_t) (i ? fade / 3 : fade)};
      }
      continue;
    }
    const float r = 2.0f + age * 0.0075f;
    const int k = (int) (r * 5);
    for (int i = 0; i < k && n < MAX_HEADS; i++) {
      const float a = 6.2831853f * i / k;
      loose[n++] = {(int16_t) ((f.x + r * cosf(a)) * 4), (int16_t) ((f.y + r * sinf(a)) * 4), RING, (uint8_t) (13 - age / 100)};
    }
  }
  return n;
}
// Sorts the lights by the first row they touch.
CP_HOT void sort_heads(int n, int to) {
  uint16_t *at = row_at[to];
  memset(at, 0, (H + 8) * 2);
  for (int i = 0; i < n; i++) at[std::min(H + 5, std::max(0, loose[i].y >> 2)) + 2]++;
  for (int r = 1; r < H + 8; r++) at[r] += at[r - 1];
  Head *o = heads[to];
  for (int i = 0; i < n; i++) o[at[std::min(H + 5, std::max(0, loose[i].y >> 2)) + 1]++] = loose[i];
}

struct Job {
  double from = 0, to = 0;   // unix time
  bool moving = false;
  bool live = false;
  int out = 0;               // which list of lights to fill
  uint32_t ms = 0;
};
inline Job job;
inline uint32_t move_us = 0;
inline void work() {
  const uint32_t t0 = esphome::micros();
  for (int &o : out_now) o = 0;
  double t = job.from;
  int n = 0;
  for (int guard = 0; guard < 400; guard++) {
    const int k = chunk_at(std::min(t, job.to));
    if (k < 0) break;
    const Chunk &c = chunks[k];
    auto at = [&](double u) { return (int) ((u - c.t0) * 256000.0 / c.unit); };
    if (c.t0 != playing_t0 || c.dur != playing_dur) {
      start_chunk(c);
      const int f = follow_path;
      follow_path = -1;                                // not to be moved along with a path that is another one's now
      if (t > c.t0 + 0.5) move(at(t), false, -1, 0);   // come in halfway, as when a joined-up chunk replaces short ones
      follow_path = f;
      find_followed();
    }
    const double to = std::min(job.to, (double) c.end());
    const bool done = to >= job.to;
    const int got = move(at(to), true, done ? 0 : -1, job.live ? 15 : 9);
    if (job.live && c.flashes) light_flashes(c, t, to, job.ms);
    t = to;
    if (done) {
      n = std::max(0, got);
      break;
    }
  }
  if (job.live) n = add_flashes(n, job.ms);
  sort_heads(n, job.out);
  move_us = (move_us * 7 + (esphome::micros() - t0)) / 8;
}
void paint_strips(int core);
#ifdef ESP_PLATFORM
inline SemaphoreHandle_t go = nullptr, idle = nullptr;
inline void mover(void *) {
  for (;;) {
    xSemaphoreTake(go, portMAX_DELAY);
    if (job.moving) work();
    paint_strips(1);
    xSemaphoreGive(idle);
  }
}
inline void wait_idle() { xSemaphoreTake(idle, portMAX_DELAY), xSemaphoreGive(idle); }
inline void start_work() { xSemaphoreTake(idle, portMAX_DELAY), xSemaphoreGive(go); }
#else
inline bool ready = false;  // the preview stops, as the device would, when something waits before init has made the task
inline void wait_idle() { if (!ready) abort(); }
inline void start_work() {
  wait_idle();
  if (job.moving) work();
  paint_strips(1);
}
#endif

// ---- putting the picture together (both cores) -------------------------------------------------------------------
struct RowBuf {
  uint32_t trail[W], light[W];
  uint32_t glow[W / 4];      // one for every four pixels: it changes slowly
  uint16_t out[W];
  uint8_t lit[BLOCKS];       // blocks of 8 pixels that hold light of their own
  uint8_t warm[BLOCKS];      // and those with a glow over them
  uint32_t rb[BLOCKS], g[BLOCKS];  // light of the strip's blocks, added up: red << 16 | blue, green
  uint16_t blur[3][BLOCKS + 2][3];  // the glow in the strip's row of blocks and the ones above and below
};
inline RowBuf *rows[2] = {};        // one for each core
inline uint16_t *strip = nullptr;
inline uint32_t *blocks = nullptr;  // mean light of every 8 x 8 pixels, in the same form as a light value
// Takes `d` from every byte of a pixel while its strongest colour is above WEB, and `slow` after that: the same from all
// three, so that the colour stays. False when nothing is left.
CP_HOT bool fade_piece(uint32_t *t, int d, int slow) {
  const uint32_t T = 0x80808080u, D = d * 0x01010101u, S = slow * 0x01010101u;
  uint32_t left = 0;
  for (int i = 0; i < PIECE; i++) {
    const uint32_t v = t[i];
    if (!v) continue;
    const uint32_t take = (((v & ~T) + (128 - WEB) * 0x01010101u) | v) & T ? D : S;  // is any byte at least WEB?
    // subtract byte by byte, stopping at zero
    const uint32_t z = (v | T) - take, keep = (z | v) & T, mask = keep | (keep - (keep >> 7));
    left |= t[i] = (z ^ (~v & T)) & mask;
  }
  return left;
}
// Fetches the trails of the pieces in `here`, faded first when it is the row's turn.
CP_HOT void fetch_trails(RowBuf *rb, int r, uint32_t here, int fade, int slow) {
  for (; here; here &= here - 1) {
    const int k = __builtin_ctz(here);
    uint32_t *t = rb->trail + k * PIECE, *from = trail + r * W + k * PIECE;
    if (!(fade | slow)) {
      memcpy(t, from, PIECE * 4);
      continue;
    }
    // off first, then on again if light is left: a vehicle that draws here in the meantime turns it on by itself
    occupied[r].fetch_and(~(1u << k));
    memcpy(t, from, PIECE * 4);
    const bool left = fade_piece(t, fade, slow);
    memcpy(from, t, PIECE * 4);
    if (left) occupied[r].fetch_or(1u << k);
  }
}
// Trail bytes to light, for the pieces in `here`; other blocks that hold a light start from nothing.
CP_HOT void light_row(RowBuf *rb, uint32_t here) {
  const uint32_t *R = lut->red, *G = lut->green, *B = lut->blue;
  const uint32_t *t = rb->trail;
  uint32_t *l = rb->light;
  for (int b = 0; b < BLOCKS; b++, t += 8, l += 8) {
    const bool has = here >> (b >> 1) & 1 && (t[0] | t[1] | t[2] | t[3] | t[4] | t[5] | t[6] | t[7]);
    if (!has) {
      if (rb->lit[b]) memset(l, 0, 32);
      continue;
    }
    rb->lit[b] = 1;
    for (int i = 0; i < 8; i++) {
      const uint32_t q = t[i];
      l[i] = q ? R[q & 255] | G[q >> 8 & 255] | B[q >> 16 & 255] : 0;
    }
  }
}
CP_HOT void add_up(RowBuf *rb) {
  const uint32_t *l = rb->light;
  for (int b = 0; b < BLOCKS; b++, l += 8) {
    if (!rb->lit[b]) continue;
    uint32_t a = 0, g = 0;
    for (int i = 0; i < 8; i++) {
      const uint32_t v = l[i];
      a += (v >> 4 & 0x1FF0000u) | (v & 511), g += v >> 10 & 511;
    }
    rb->rb[b] += a, rb->g[b] += g;
  }
}
// The glow in one row of blocks: their light blurred by about a block's width, and twice as wide at a third of that.
CP_HOT void blur_row(uint16_t (*out)[3], int j) {
  static const uint8_t K[5] = {1, 4, 6, 4, 1};
  uint16_t sum_[BLOCKS + 4][3];
  memset(sum_, 0, sizeof sum_);
  for (int k = -2; k <= 2; k++) {
    if ((unsigned) (j + k) >= (unsigned) (H / 8)) continue;
    const uint32_t *b = blocks + (j + k) * BLOCKS;
    const int w = K[k + 2];
    for (int i = 0; i < BLOCKS; i++) {
      const uint32_t v = b[i];
      if (!v) continue;
      sum_[i + 2][0] += w * (v >> 20), sum_[i + 2][1] += w * (v >> 10 & 511), sum_[i + 2][2] += w * (v & 511);
    }
  }
  for (int i = 0; i < BLOCKS; i++)
    for (int c = 0; c < 3; c++)
      out[i + 1][c] = (uint16_t) ((sum_[i][c] + sum_[i + 4][c] + 4 * (sum_[i + 1][c] + sum_[i + 3][c]) + 6 * sum_[i + 2][c]) >> 3);  // 32 times the light
  for (int c = 0; c < 3; c++) out[0][c] = out[1][c], out[BLOCKS + 1][c] = out[BLOCKS][c];
}
// Spreads the glow over a row, straight lines between the middles of the blocks. The middles of the two halves of a
// block lie a quarter of the way to its neighbours.
static const float GLOW = 0.62f;
CP_HOT void glow_row(RowBuf *rb, int ry, int gain) {  // gain in 1/256
  const int w = ry < 4 ? 9 + ry * 2 : ry * 2 - 7;       // sixteenths towards the lower of the two rows of blocks
  const uint16_t (*a)[3] = ry < 4 ? rb->blur[0] : rb->blur[1], (*b)[3] = ry < 4 ? rb->blur[1] : rb->blur[2];
  uint32_t c[3][3] = {};                                // the blocks to the left, here and to the right; 64 times the light
  auto load = [&](int i) {
    for (int k = 0; k < 3; k++) c[0][k] = c[1][k], c[1][k] = c[2][k], c[2][k] = ((a[i][k] * (16 - w) + b[i][k] * w) * gain) >> 11;
  };
  load(0), load(1);
  for (int i = 0; i < BLOCKS; i++) {
    load(i + 2);
    uint32_t any = 0;
    for (int h = 0; h < 2; h++) {
      const uint32_t *n = c[h * 2], *m = c[1];
      const uint32_t v = ((m[0] * 3 + n[0]) >> 8) << 20 | ((m[1] * 3 + n[1]) >> 8) << 10 | ((m[2] * 3 + n[2]) >> 8);
      rb->glow[i * 2 + h] = v, any |= v;
    }
    rb->warm[i] = any != 0;
  }
}
// Light to the panel's colours, for the pieces in `todo`. Returns the pieces that hold any light of their own.
CP_HOT uint32_t tone_row(RowBuf *rb, int ry, uint32_t todo) {
  const uint32_t *R = lut->tr, *G = lut->tg, *B = lut->tb, *D = lut->dither[ry], base = ground_light;
  const uint16_t *dark = lut->dark[ry];
  uint32_t lit = 0;
  for (; todo; todo &= todo - 1) {
    const int p = __builtin_ctz(todo);
    for (int b = p * 2; b < p * 2 + 2; b++) {
      uint16_t *out = rb->out + b * 8;
      if (!rb->lit[b] && !rb->warm[b]) {
        out[0] = out[4] = dark[0], out[1] = out[5] = dark[1], out[2] = out[6] = dark[2], out[3] = out[7] = dark[3];
        continue;
      }
      const uint32_t *l = rb->light + b * 8;
      const bool own = rb->lit[b];
      if (own) lit |= 1u << p;
      for (int h = 0; h < 2; h++, l += 4, out += 4) {
        const uint32_t under = sum(rb->glow[b * 2 + h], base), t0 = R[under >> 20] + G[under >> 10 & 511] + B[under & 511];
        for (int i = 0; i < 4; i++) {
          uint32_t s = t0;
          if (own && l[i]) {
            const uint32_t v = sum(under, l[i]);
            s = R[v >> 20] + G[v >> 10 & 511] + B[v & 511];
          }
          s += D[i];
          const uint32_t q = (s >> 13 & 0xF800) | (s >> 9 & 0x07E0) | (s >> 4 & 0x1F);
          out[i] = (uint16_t) (q >> 8 | q << 8);
        }
      }
    }
  }
  return lit;
}
// The lights that touch row y: marks their blocks first and returns their pieces, then adds their light.
CP_HOT uint32_t mark_heads(RowBuf *rb, int y, int from) {
  const uint16_t *at = row_at[from];
  const Head *h = heads[from] + at[std::max(0, y - 2)], *e = heads[from] + at[std::min(H + 6, y + 3)];
  uint32_t pieces = 0;
  for (; h < e; h++) {
    const int x = (h->x >> 2) - 2;
    if (x <= -5 || x >= W) continue;
    const int a = std::max(0, x) >> 3, b = std::min(W - 1, x + 4) >> 3;
    rb->lit[a] = rb->lit[b] = 1;
    pieces |= 1u << (a >> 1) | 1u << (b >> 1);
  }
  return pieces;
}
CP_HOT void add_heads(RowBuf *rb, int y, int from) {
  const uint16_t *at = row_at[from];
  const Head *h = heads[from] + at[std::max(0, y - 2)], *e = heads[from] + at[std::min(H + 6, y + 3)];
  for (; h < e; h++) {
    const int x = (h->x >> 2) - 2, j = y - (h->y >> 2) + 2;
    if (x <= -5 || x >= W || (unsigned) j > 4) continue;
    const uint8_t *s = lut->sprite[(h->x & 3) | (h->y & 3) << 2] + j * 5;
    const uint32_t *c = lut->head[h->kind][h->level];
    for (int i = 0; i < 5; i++)
      if (s[i] && (unsigned) (x + i) < (unsigned) W) rb->light[x + i] = sum(rb->light[x + i], c[s[i]]);
  }
}
static const uint32_t INKS[16] = {0,        0xF4F7FA, 0x9AA9BA, 0xFFB45C, 0x66D0FF, 0x02040A, 0x040814, 0xFF7A66,
                                  0x5AA2FF, 0x58E88C, 0xF07CF0, 0xFFA347, 0xE8F0EC, 0x17304A, 0x3E7FB8, 0xBFE6FF};
enum Ink { WHITE = 1, DIM, AMBER, CYAN, DARK, NIGHT, RED, KIND0, FILL = 13, EDGE, EDGE_LIT };
inline uint16_t ink565[16];
inline void over_text(uint16_t *out, const uint8_t *o) {  // one piece
  for (int x = 0; x < PIECE; x++) {
    if (!o[x]) continue;
    uint16_t c = ink565[o[x] >> 4];
    const int a = o[x] & 15;
    if (a < 15) {
      const uint16_t b = swap16(out[x]);
      uint32_t p = (b | (uint32_t) b << 16) & 0x07E0F81Fu;
      const uint32_t q = (c | (uint32_t) c << 16) & 0x07E0F81Fu;
      p = (p + ((q - p) * (a * 2 + 1) >> 5)) & 0x07E0F81Fu;
      c = (uint16_t) (p | p >> 16);
    }
    out[x] = swap16(c);
  }
}
#ifndef ESP_PLATFORM
extern uint16_t sim_screen[480 * 480];  // the preview tool's screen
#endif
inline void flush(int x, int y, int w, int h, const uint16_t *src) {
#ifdef ESP_PLATFORM
  px::panel->draw_pixels_at(x, y, w, h, (const uint8_t *) src, esphome::display::COLOR_BITNESS_565, true);
#else
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) sim_screen[(y + j) * W + x + i] = swap16(src[j * w + i]);
#endif
}
struct Box {
  int x1 = 0, y0 = 0, y1 = 0;                  // from BOX_X0
};
static const int BOX_X0 = 8;
inline Box box;                                // the card of the tapped vehicle, where the map is dimmed
inline double fade_total = 0, web_total = 0;   // steps since the start; every fourth row takes its share in turn
inline int64_t faded[4] = {}, webbed[4] = {};
inline int ring_x = -1, ring_y = 0;            // the tapped vehicle, pixels
struct Paint {
  int from = 0;                                // which list of lights
  int fade[4] = {}, slow[4] = {};              // how much light goes this time, by the row's last two bits
  int round = 0;                               // every row is painted whole once in 32 frames, for the glow
  bool all = false;                            // or every row now; else odd and even rows take turns
  int gain = 0;
  std::atomic<int> next{0};                    // next strip that nobody has taken
};
inline Paint paint;
inline void plan_map(int from, bool all) {     // all: for big steps, which would show between the rows
  paint.round++, paint.all = all;
  const int64_t ft = (int64_t) fade_total, wt = (int64_t) web_total;
  paint.from = from, paint.gain = (int) (GLOW * 256);
  for (int k = 0; k < 4; k++) {
    const bool mine = all || k == (paint.round & 3);
    paint.fade[k] = mine ? (int) std::min<int64_t>(120, ft - faded[k]) : 0;
    paint.slow[k] = mine ? (int) std::min<int64_t>(120, wt - webbed[k]) : 0;
    if (mine) faded[k] = ft, webbed[k] = wt;
  }
  static int ring_was = -1;
  for (int y : {ring_was, ring_x >= 0 ? ring_y : -1})
    if (y >= 0)
      for (int r = std::max(0, y - 12); r <= std::min(H - 1, y + 12); r++) stale[r] = 1;
  ring_was = ring_x >= 0 ? ring_y : -1;
  paint.next = 0;
}
// Both cores run this and take strips in turn until the map is done. No two touch the same rows, and the display
// component copies them straight into its picture.
inline void paint_strips(int core) {
  RowBuf *rb = rows[core];
  for (int y; (y = paint.next.fetch_add(1) * STRIP) < H;) {
    const int row = y >> 3;
    for (int k = 0; k < 3; k++) blur_row(rb->blur[k], row - 1 + k);
    memset(rb->rb, 0, sizeof rb->rb), memset(rb->g, 0, sizeof rb->g);
    int painted = 0;
    for (int r = y; r < y + STRIP; r++) {
      if (!paint.all && !stale[r] && ((r ^ paint.round) & 1)) continue;
      painted++;
      memset(rb->lit, 0, BLOCKS);
      const uint32_t here = occupied[r].load(), lights = mark_heads(rb, r, paint.from);
      const bool whole = stale[r] || !((r + paint.round) & 31);
      uint32_t todo = whole ? ALL : here | lights | shown[r];
      todo |= (todo << 1) & (todo >> 1);   // fewer, longer stretches for the display
      if (!todo) continue;
      stale[r] = 0;
      fetch_trails(rb, r, here, paint.fade[r & 3], paint.slow[r & 3]);
      light_row(rb, here);
      add_heads(rb, r, paint.from);
      add_up(rb);
      glow_row(rb, r & 7, paint.gain);
      shown[r] = tone_row(rb, r & 3, todo);
      if (r >= box.y0 && r < box.y1)
        for (int x = BOX_X0; x < box.x1; x++)
          if (todo >> (x >> 4) & 1) rb->out[x] = swap16(swap16(rb->out[x]) >> 3 & 0x18E3);
      if (over_row[r])
        for (uint32_t m = todo; m; m &= m - 1) over_text(rb->out + __builtin_ctz(m) * PIECE, over + r * W + __builtin_ctz(m) * PIECE);
      if (ring_x >= 0 && abs(r - ring_y) <= 12) {
        const int dy = r - ring_y, a = 140 - dy * dy, b = 98 - dy * dy;
        for (int x = std::max(0, ring_x - 12); x <= std::min(W - 1, ring_x + 12); x++) {
          const int q = (x - ring_x) * (x - ring_x);
          if (q <= a && q >= b) rb->out[x] = swap16(ink565[WHITE]);
        }
      }
      for (uint32_t m = todo; m;) {  // neighbouring pieces go out together
        const int k = __builtin_ctz(m), n = __builtin_ctz(~(m >> k));
        flush(k * PIECE, r, n * PIECE, 1, rb->out + k * PIECE);
        m &= ~(((1u << n) - 1) << k);
      }
    }
    if (!painted) continue;
    const int div = painted * 8;
    for (int b = 0; b < BLOCKS; b++)
      blocks[row * BLOCKS + b] = rb->rb[b] | rb->g[b] ? (rb->rb[b] >> 16) / div << 20 | rb->g[b] / div << 10 | (rb->rb[b] & 0xFFFF) / div : 0;
  }
}
// How bright the picture is, and the exposure that would suit it.
inline void adapt(double dt) {
  static int part = 0;
  static uint32_t total = 0;
  for (int i = 0; i < 8; i++) {                // the whole picture in an eighth of a second or so
    const uint32_t *b = blocks + part * BLOCKS;
    for (int k = 0; k < BLOCKS; k++) total += (b[k] >> 20) + (b[k] >> 10 & 511) + (b[k] & 511);
    if (++part < H / 8) continue;
    part = 0;
    const float mean = total / (float) (BLOCKS * H / 8) / exposure;
    total = 0;
    static float want = 1;
    want = std::min(2.4f, std::max(0.75f, sqrtf(26.0f / std::max(1.0f, mean))));
    exposure += (want - exposure) * 0.06f;
  }
}

// ---- text ------------------------------------------------------------------------------------------------------
inline const Glyph &glyph(const Font &f, char c) {
  if (c >= 'a' && c <= 'z') c -= 32;
  const char *p = strchr(FONT_CHARS, c);
  return f.glyphs[p && c ? p - FONT_CHARS : 0];
}
inline int width(const Font &f, const std::string &s) {
  int w = 0;
  for (char c : s) w += glyph(f, c).adv;
  return w;
}
template <class Put> inline int type(const Font &f, int x, const std::string &s, Put &&put) {
  for (char c : s) {
    const Glyph &g = glyph(f, c);
    const uint8_t *b = f.bits + g.at;
    for (int j = 0; j < f.h; j++, b += g.w / 2)
      for (int i = 0; i < g.w; i++) {
        const int a = b[i >> 1] >> ((i & 1) * 4) & 15;
        if (a) put(x + i, j, a);
      }
    x += g.adv;
  }
  return x;
}
// Words over the map, with a soft dark edge that keeps them readable on bright streets.
inline void clear_words(int y0, int y1) {
  for (int y = y0; y < y1; y++)
    if (over_row[y]) memset(over + y * W, 0, W), over_row[y] = 0, stale[y] = 1;
}
inline int map_text(const Font &f, int x, int y, const std::string &s, int ink) {
  return type(f, x, s, [&](int X, int j, int a) {
    const int Y = y + j;
    if ((unsigned) X >= W || (unsigned) Y >= H) return;
    over[Y * W + X] = (uint8_t) (ink << 4 | a);
    over_row[Y] = stale[Y] = 1;
  });
}
// Dims the map under words that lie on it, softly towards the sides.
inline void shade_words(int y0, int y1, int x0, int x1) {
  for (int y = std::max(0, y0); y < std::min(H, y1); y++) {
    const int v = std::min(8, std::min(y0 ? y - y0 + 1 : 8, y1 - y));
    for (int x = std::max(0, x0); x < std::min(W, x1); x++) {
      uint8_t &o = over[y * W + x];
      const int a = std::min(v, std::min(x0 > 0 ? x - x0 + 1 : 8, x1 < W ? x1 - x : 8));
      if (!o) o = (uint8_t) (NIGHT << 4 | a);
    }
    over_row[y] = stale[y] = 1;
  }
}
inline void edge_words(int y0, int y1, int x0, int x1) {
  x0 = std::max(2, x0), x1 = std::min(W - 2, x1);
  for (int y = std::max(0, y0); y < std::min(H, y1); y++) {
    uint8_t *o = over + y * W;
    for (int x = x0; x < x1; x++) {
      if (o[x]) continue;
      int best = 0;
      for (int dy = -2; dy <= 2; dy++) {
        if ((unsigned) (y + dy) >= H) continue;
        const uint8_t *q = o + dy * W + x;
        for (int dx = -2; dx <= 2; dx++) {
          const int v = q[dx];
          if (v >> 4 == DARK || v >> 4 == NIGHT || (v & 15) < 7) continue;
          const int d = dx * dx + dy * dy;
          best = std::max(best, d <= 2 ? 12 : d <= 5 ? 8 : 4);
        }
      }
      if (best) o[x] = (uint8_t) (DARK << 4 | best), over_row[y] = stale[y] = 1;
    }
  }
}
// On the settings page, which is drawn in px::buf.
inline int page_text(const Font &f, int x, int y, const std::string &s, uint16_t c) {
  return type(f, x, s, [&](int X, int j, int a) {
    if (X >= 0 && y + j >= 0 && X < W && y + j < H) {
      uint16_t &o = px::buf[(y + j) * W + X];
      o = a >= 15 ? c : px::mix(o, c, a / 15.0f);
    }
  });
}
inline void send_page() {
  for (int y = 0; y < H; y += STRIP) {
    for (int i = 0; i < W * STRIP; i++) strip[i] = swap16(px::buf[y * W + i]);
    flush(0, y, W, STRIP, strip);
  }
}
inline std::string thousands(int n) {
  char b[16];
  if (n >= 1000) snprintf(b, sizeof b, "%d,%03d", n / 1000, n % 1000);
  else snprintf(b, sizeof b, "%d", n);
  return b;
}

// ---- time ------------------------------------------------------------------------------------------------------
enum Phase { WAIT, INTRO, NOW, LOOP, CUT };
inline Phase phase = WAIT;
inline double cur = 0;             // the moment on screen
inline double jump_to = 0;         // where to go on after a cut
inline uint32_t phase_ms = 0, first_rx = 0;
inline bool replayed = false;      // this view has had its replay
inline double speed = 1;
inline bool scrubbing = false;

// The timeline counts recorded time only: hours nobody recorded take no room on it.
inline std::vector<std::pair<uint32_t, uint32_t>> spans;  // start and end of unbroken stretches
inline double recorded = 0;
inline void find_spans() {
  spans.clear();
  recorded = 0;
  for (auto &c : chunks) {
    if (!c.whole()) continue;
    if (!spans.empty() && c.t0 <= spans.back().second + 2) spans.back().second = std::max(spans.back().second, c.end());
    else spans.push_back({c.t0, c.end()});
  }
  for (auto &s : spans) recorded += s.second - s.first;
}
inline double along(double t) {    // recorded seconds before time t
  double a = 0;
  for (auto &s : spans) {
    if (t < s.first) break;
    a += std::min(t, (double) s.second) - s.first;
  }
  return a;
}
inline double time_of(double a) {
  for (auto &s : spans) {
    const double n = s.second - s.first;
    if (a < n) return s.first + a;
    a -= n;
  }
  return spans.empty() ? 0 : spans.back().second - 0.01;
}
inline double live_time() { return std::min(unix_now() - lag, newest_end() - 0.01); }
inline bool live_ok() { return clock_base && !spans.empty() && newest_end() > unix_now() - 900; }
inline void clear_trails() {
  memset(trail, 0, W * H * 4);
  for (auto &o : occupied) o = 0;
  for (int k = 0; k < 4; k++) faded[k] = (int64_t) fade_total, webbed[k] = (int64_t) web_total;  // nothing owed
  playing_t0 = 0;
}
inline void set_phase(Phase p) {
  phase = p;
  phase_ms = esphome::millis();
}
inline double replay_speed() { return recorded / (35 + recorded / 3600 * 11); }  // a day in five minutes
inline void start_loop() {
  if (recorded < 600) return set_phase(NOW);
  speed = replay_speed();
  jump_to = time_of(0);
  replayed = true;
  set_phase(CUT);
}
inline double intro_had = 0;       // what there was to draw when it last ran
inline void start_intro() {        // the last twelve hours in as many seconds: late at night the day is still to be seen
  clear_trails();
  if (spans.empty()) return;
  const double a = std::max(0.0, recorded - 43200);
  cur = time_of(a);
  speed = std::max(1.0, (recorded - a) / (7 + (recorded - a) / 8600));
  intro_had = recorded;
  set_phase(INTRO);
}

// ---- the vehicle that was tapped --------------------------------------------------------------------------------
struct Card {
  bool on = false, filled = false;
  uint32_t ms = 0;
  std::string name, to, facts;
};
inline Card card;
inline std::string tapped;
inline void drop_card() { card = Card(), tapped.clear(), follow_path = -1, ring_x = -1; }
inline void pick_vehicle(int tx, int ty) {
  wait_idle();
  drop_card();
  int best = -1, bd = 36 * 36 * 256;
  for (int i = 0; i < n_walkers; i++) {
    const Walker &w = walkers[i];
    if (w.on != 1) continue;
    const int dx = w.lx - tx * 16, dy = w.ly - ty * 16;
    if (abs(dx) < 600 && abs(dy) < 600 && dx * dx + dy * dy < bd) bd = dx * dx + dy * dy, best = i;
  }
  if (best < 0) return;
  card.on = true, card.ms = esphome::millis();
  follow_path = best, follow_x = walkers[best].lx, follow_y = walkers[best].ly, follow_kind = walkers[best].kind;
  char b[48];
  snprintf(b, sizeof b, "%u:%d:%d:%d", (unsigned) playing_t0, playing_dur, best, (int) (cur - playing_t0));
  tapped = b;
}
inline void follow_card() {
  ring_x = -1;
  if (!card.on) return;
  const uint32_t age = esphome::millis() - card.ms;
  if (follow_path < 0 || age > 30000 || (!card.filled && age > 4000) || (follow_path < n_walkers && walkers[follow_path].on == 2)) return drop_card();
  if (follow_x >= 0 && follow_y >= 0 && follow_x < W * 16 && follow_y < H * 16) ring_x = follow_x >> 4, ring_y = follow_y >> 4;
}

// ---- words and the timeline --------------------------------------------------------------------------------------
inline std::string clock_text(double t, int off) {
  const int m = (int) (((int64_t) t + off) % 86400) / 60;
  char b[16];
  snprintf(b, sizeof b, "%02d:%02d", m / 60, m % 60);
  return b;
}
inline std::string day_text(double t, int off) {
  static const char *DAYS[7] = {"THU", "FRI", "SAT", "SUN", "MON", "TUE", "WED"};
  static const char *MONTHS[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
  const int64_t d = ((int64_t) t + off) / 86400;
  int64_t z = d + 719468, era = z / 146097, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365,
          doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
  char b[20];
  snprintf(b, sizeof b, "%s %d %s", DAYS[d % 7], (int) (doy - (153 * mp + 2) / 5 + 1), MONTHS[(mp + 2) % 12]);
  return b;
}
inline std::string head_was, key_was, graph_was, card_was;
inline void redraw() {  // everything, as after another page
  box = Box();
  head_was = key_was = graph_was = card_was = "?";
  clear_words(0, H);
  memset(stale, 1, H);
}
inline void draw_head() {
  static uint32_t counted = 0;
  const uint32_t ms = esphome::millis();
  const bool recount = ms - counted > 400 || head_was == "?";
  if (recount) memcpy(out_shown, out_now, sizeof out_shown), counted = ms;
  const bool live = phase == NOW && live_ok();
  int n = 0;
  for (int o : out_shown) n += o;
  const double t = cur ? cur : 0;
  const std::string clock = t ? clock_text(t, utc_off) : "", day = t ? day_text(t, utc_off) : "";
  std::string word, count = t ? thousands(n) : "";
  int tone = CYAN;
  if (live) {
    const int ago = (int) (unix_now() - cur);
    word = ago < 100 ? "LIVE" : std::to_string(ago / 60) + " MIN AGO";
  } else if (t) {
    word = "REPLAY", tone = AMBER;
  }
  if (!status.empty()) word = status, tone = status[0] == 'N' ? RED : DIM;
  else if (clock_rx && esphome::millis() - clock_rx > 90000) word = "PC NOT CONNECTED", tone = RED;
  static uint32_t drawn = 0;
  const std::string key = std::string(PLACES[view].name) + clock + day + word + count + (live ? "L" : "");
  if (key == head_was) return;
  if (!recount && ms - drawn < 120) return;    // the minutes fly by
  head_was = key, drawn = ms;
  clear_words(0, 88);
  int x = map_text(MID, 12, 10, PLACES[view].name, WHITE), x1 = x;
  if (t) {
    x = map_text(BIG, 11, 36, clock, live ? WHITE : AMBER) + 10;
    x1 = std::max(x1, std::max(map_text(SMALL, x, 37, day, DIM), map_text(SMALL, x, 55, word, tone)));
  } else {
    x1 = std::max(x1, map_text(SMALL, 12, 40, word, tone));
  }
  edge_words(8, 78, 8, x1 + 4);
  shade_words(0, 84, 0, x1 + 16);
  if (t) {
    const int x0 = W - 12 - width(BIG, count);
    map_text(BIG, x0, 8, count, WHITE);
    map_text(SMALL, W - 12 - width(SMALL, "VEHICLES"), 46, "VEHICLES", DIM);
    const int left = std::min(x0, W - 12 - width(SMALL, "VEHICLES"));
    edge_words(6, 68, left - 4, W);
    shade_words(0, 72, left - 16, W);
  }
}
// What the colours stand for, with how many there are of each.
inline void draw_key() {
  std::string key;
  for (int k = 0; k < KINDS; k++) key += std::to_string(out_shown[k]) + ",";
  if (key == key_was) return;
  key_was = key;
  clear_words(402, 424);
  int x = 12;
  for (int k = 0; k < KINDS; k++) {
    if (!out_shown[k]) continue;
    x = map_text(SMALL, x, 404, KIND_NAMES[k], KIND0 + k);
    x = map_text(SMALL, x + 6, 404, thousands(out_shown[k]), WHITE) + 16;
  }
  edge_words(402, 424, 8, x);
}
static const int GX0 = 12, GX1 = 468, GY0 = 432, GY1 = 472;
inline void draw_graph() {
  if (spans.empty()) return;
  const double a = along(cur ? cur : spans.back().second);
  const int cx = GX0 + (int) (std::min(1.0, a / std::max(1.0, recorded)) * (GX1 - GX0));
  const std::string key = std::to_string(cx) + "," + std::to_string((int) (recorded / 120)) + "," + std::to_string(view);
  static uint32_t drawn = 0;
  if (key == graph_was || (graph_was != "?" && !scrubbing && esphome::millis() - drawn < 90)) return;
  graph_was = key, drawn = esphome::millis();
  // vehicles over time, from the middle of one finished chunk to the next
  static std::vector<std::pair<float, float>> mid;
  mid.clear();
  float top = 1;
  for (auto &c : chunks) {
    if (!c.whole() || c.dur < 60) continue;
    mid.push_back({(float) along(c.t0 + c.dur * 0.5), (float) c.count});
    top = std::max(top, (float) c.count);
  }
  for (int y = GY0 - 4; y <= GY1; y++) memset(over + y * W, 0, W), over_row[y] = 1;
  size_t i = 0;
  int was = -1;
  for (int x = GX0; x <= GX1 && !mid.empty(); x++) {
    const float s = (float) ((x - GX0) * recorded / (GX1 - GX0));
    while (i + 1 < mid.size() && mid[i + 1].first <= s) i++;
    float n = mid[i].second;
    if (i + 1 < mid.size() && s > mid[i].first) n += (mid[i + 1].second - n) * (s - mid[i].first) / std::max(1.0f, mid[i + 1].first - mid[i].first);
    const int y = GY1 - 1 - (int) (n / top * (GY1 - GY0 - 3)), y1 = was < 0 ? y : was;
    const bool past = x <= cx;
    for (int q = y; q <= GY1; q++) over[q * W + x] = (uint8_t) (FILL << 4 | (past ? 10 : 5));
    for (int q = std::min(y, y1); q <= std::max(y, y1) + 1; q++) over[q * W + x] = (uint8_t) ((past ? EDGE_LIT : EDGE) << 4 | (past ? 14 : 12));
    was = y;
  }
  for (size_t k = 1; k < spans.size(); k++) {    // where the recording was broken off
    const int x = GX0 + (int) (along(spans[k].first) / recorded * (GX1 - GX0));
    for (int q = GY0; q <= GY1; q += 2) over[q * W + x] = DIM << 4 | 9;
  }
  for (int q = GY0 - 4; q <= GY1; q++) over[q * W + cx] = WHITE << 4 | 15;
  for (int q = GY0 - 4; q < GY0 - 1; q++) over[q * W + cx - 1] = over[q * W + cx + 1] = WHITE << 4 | 15;
  for (int y = GY0 - 4; y <= GY1; y++) stale[y] = 1;
}
inline void draw_card() {
  const std::string key = card.on && card.filled ? card.name + card.to + card.facts : "";
  if (key == card_was) return;
  const bool had = !card_was.empty() && card_was != "?";
  card_was = key;
  const int y0 = 312, y1 = 400;
  if (had) clear_words(y0, y1), box = Box();
  if (key.empty()) return;
  const int w = 28 + std::max(width(MID, card.name), std::max(width(SMALL, card.to), width(SMALL, card.facts)));
  const int h = card.to.empty() ? 60 : 82;
  box.x1 = BOX_X0 + std::min(w, W - 16), box.y0 = y1 - h, box.y1 = y1 - 2;
  for (int y = box.y0; y < box.y1; y++) over_row[y] = stale[y] = 1;
  auto line = [&](const Font &f, int y, const std::string &s, int ink) {
    type(f, 22, s, [&](int X, int j, int a) { if (X < W - 8) over[(y + j) * W + X] = (uint8_t) (ink << 4 | a); });
  };
  int y = y1 - h + 7;
  line(MID, y, card.name, KIND0 + follow_kind), y += 27;
  if (!card.to.empty()) line(SMALL, y, card.to, WHITE), y += 22;
  line(SMALL, y, card.facts, DIM);
}

// ---- the settings page ------------------------------------------------------------------------------------------
inline bool menu = false, menu_dirty = false;
static const int MX = 12, MY = 48, MW2 = 222, MH2 = 64;
struct Save {
  uint32_t magic;
  uint8_t view, loop, tour, spare;
};
static const uint32_t MAGIC = 0x43505531u;
inline esphome::ESPPreferenceObject pref;
inline void save() {
  Save s{MAGIC, (uint8_t) view, (uint8_t) loop, (uint8_t) tour, 0};
  pref.save(&s);
}
inline void draw_menu() {
  const uint16_t back = px::hex(0x040814), cell = px::hex(0x101A28), on = px::hex(0x1D4266), white = px::hex(INKS[WHITE]),
                 dim = px::hex(INKS[DIM]), cyan = px::hex(INKS[CYAN]);
  px::fill(back);
  page_text(MID, MX, 12, "CITY", white);
  page_text(SMALL, W - MX - width(SMALL, "VEHICLES NOW"), 16, "VEHICLES NOW", dim);
  for (int i = 0; i < NV; i++) {
    const int x = MX + i % 2 * (MW2 + 12), y = MY + i / 2 * (MH2 + 8);
    px::rect(x, y, MW2, MH2, i == view ? on : cell);
    page_text(SMALL, x + 12, y + 12, PLACES[i].name, i == view ? white : dim);
    if (!have_counts || !clock_base) continue;
    page_text(SMALL, x + 12, y + 34, clock_text(unix_now(), offsets[i]), i == view ? white : dim);
    if (counts[i] >= 0) {
      const std::string c = thousands(counts[i]);
      page_text(SMALL, x + MW2 - 12 - width(SMALL, c), y + 34, c, cyan);
    }
  }
  const int y = MY + (NV + 1) / 2 * (MH2 + 8) + 12;
  page_text(SMALL, MX, y, "REPLAY", dim);
  static const char *L[LOOPS] = {"OFF", "3 H", "12 H", "24 H"};
  for (int i = 0; i < LOOPS; i++) {
    const int x = MX + i * 70;
    px::rect(x, y + 24, 64, 46, i == loop ? on : cell);
    page_text(SMALL, x + 32 - width(SMALL, L[i]) / 2, y + 38, L[i], i == loop ? white : dim);
  }
  page_text(SMALL, 306, y, "CHANGE CITY", dim);
  for (int i = 0; i < 2; i++) {
    const int x = 306 + i * 82;
    const char *t = i ? "AUTO" : "OFF";
    px::rect(x, y + 24, 80, 46, i == (int) tour ? on : cell);
    page_text(SMALL, x + 40 - width(SMALL, t) / 2, y + 38, t, i == (int) tour ? white : dim);
  }
  const int ky = 440;
  int x = MX;
  for (int k = 0; k < KINDS; k++) {
    px::disc(x + 6, ky + 9, 5, px::hex(INKS[KIND0 + k]));
    x = page_text(SMALL, x + 17, ky, KIND_NAMES[k], dim) + 20;
  }
}
inline int replay_row() { return MY + (NV + 1) / 2 * (MH2 + 8) + 12 + 24; }

inline void set_view(int r) {
  r = (r + NV) % NV;
  if (r == view) return;
  wait_idle();
  view = r;
  while (!chunks.empty()) drop_chunk(chunks.size() - 1);
  find_spans();
  clear_trails();
  n_walkers = 0;
  for (int &o : out_now) o = 0;
  for (auto &f : flashes) f.ms = 0;
  drop_card();
  replayed = false;
  first_rx = 0;
  cur = 0;
  status = "LOADING";
  redraw();
  memset(row_at[0], 0, (H + 8) * 2), memset(row_at[1], 0, (H + 8) * 2);
  set_phase(WAIT);
}

// ---- data from the PC ---------------------------------------------------------------------------------------------
struct Field {        // a piece of a message, read where it lies: a copy of a long one may not fit in internal RAM
  const char *p = "";
  size_t n = 0;
  int num() const { return n ? atoi(p) : 0; }                          // stops at the tab behind it
  uint32_t big() const { return n ? strtoul(p, nullptr, 10) : 0; }
};
inline void take_chunk(const Field *f) {
  Chunk c;
  c.t0 = f[2].big(), c.dur = f[3].num(), c.unit = f[4].num(), c.live = f[5].num(), c.count = f[6].num();
  c.paths = f[7].num(), c.flashes = f[8].num(), c.size = f[9].big();
  const uint32_t at = f[10].big();
  if (c.dur <= 0 || c.unit <= 0 || c.paths < 0 || c.flashes < 0 || c.size > 2000000 || (uint32_t) c.flashes * 7 > c.size) return;
  Chunk *s = nullptr;
  for (auto &q : chunks)
    if (q.t0 == c.t0 && q.dur == c.dur) s = &q;
  if (s && s->live && s->whole() && !c.live) {         // a finished chunk in place of a live one of the same length
    drop_chunk(s - chunks.data());
    s = nullptr;
  }
  if (!s) {
    c.data = (uint8_t *) heap_caps_malloc(c.size + 4, MALLOC_CAP_SPIRAM);
    if (!c.data) return;   // no room: the PC sees the number of chunks held and sends again
    auto it = chunks.begin();
    while (it != chunks.end() && it->t0 < c.t0) ++it;
    s = &*chunks.insert(it, c);
  }
  if (at != s->got) return;  // already have this part, or one before it was lost
  const char *d = f[11].p;
  uint8_t *o = s->data + at, *end = s->data + s->size;
  for (size_t i = 0; i + 4 <= f[11].n && o < end; i += 4) {
    const uint32_t v = (uint32_t) (d[i] - 48) << 18 | (uint32_t) (d[i + 1] - 48) << 12 | (uint32_t) (d[i + 2] - 48) << 6 | (uint32_t) (d[i + 3] - 48);
    *o++ = v >> 16;
    if (o < end) *o++ = v >> 8;
    if (o < end) *o++ = v;
  }
  s->got = o - s->data;
  if (!first_rx) first_rx = esphome::millis();
  if (!s->whole()) return;
  const uint32_t a = s->t0, b = s->end();
  const bool live = s->live;
  for (size_t i = 0; i < chunks.size();) {   // the live ones it replaces; the first of a recording may begin a little earlier
    Chunk &q = chunks[i];
    const bool old = live ? q.t0 >= a && q.end() <= b && (q.t0 != a || q.end() != b) : q.t0 + 60 > a && q.t0 < b;
    if (q.live && old) drop_chunk(i);
    else i++;
  }
  find_spans();
}
inline void update(const char *data, size_t size) {  // zero-terminated
  wait_idle();
  static std::string f[13];
  for (const char *p = data, *stop = data + size; p < stop;) {
    const char *end = (const char *) memchr(p, '\n', stop - p);
    if (!end) end = stop;
    const char *line = p;
    p = end + 1;
    if (end - line > 2 && line[0] == 'C' && line[1] == '\t') {
      Field part[12];
      int k = 0;
      for (const char *q = line; k < 12; k++) {
        const char *tab = k < 11 ? (const char *) memchr(q, '\t', end - q) : nullptr;
        part[k] = {q, (size_t) ((tab ? tab : end) - q)};
        if (!tab) {
          k++;
          break;
        }
        q = tab + 1;
      }
      if (k == 12 && part[1].num() == view) take_chunk(part);
      continue;
    }
    if (end - line > 2000) continue;
    const int n = px::split(std::string(line, end - line), f, 13);
    if (n >= 3 && f[0] == "L" && atoi(f[1].c_str()) == view) {
      const uint32_t from = strtoul(f[2].c_str(), nullptr, 10);
      for (size_t i = 0; i < chunks.size();) {
        if (chunks[i].end() <= from) drop_chunk(i);
        else i++;
      }
      find_spans();
    } else if (n >= 6 && f[0] == "I" && atoi(f[1].c_str()) == view) {
      const double base = strtod(f[2].c_str(), nullptr) - esphome::millis() / 1000.0;
      if (fabs(base - clock_base) > 2) clock_base = base;
      else clock_base += (base - clock_base) * 0.2;       // a message that took longer must not make the city jump
      lag = std::max(0, atoi(f[3].c_str()));
      utc_off = atoi(f[4].c_str());
      clock_rx = esphome::millis();
      status = f[5];
    } else if (n >= 2 && f[0] == "N") {
      const char *c = f[1].c_str();
      for (int i = 0; i < NV && *c; i++) {
        char *e;
        counts[i] = strtol(c, &e, 10);
        offsets[i] = *e == ':' ? strtol(e + 1, &e, 10) : 0;
        c = *e ? e + 1 : e;
      }
      have_counts = true;
      if (menu) menu_dirty = true;
    } else if (n >= 4 && f[0] == "T" && card.on) {
      card.name = f[1], card.to = f[2], card.facts = f[3];
      card.filled = true, card.ms = esphome::millis();
    }
  }
}
inline std::string report() {
  int held = 0;
  for (auto &c : chunks) held += c.whole();
  char b[128];
  snprintf(b, sizeof b, "v%d l%d m%u b%u n%d%s%s", view, loop, (unsigned) room_kb, (unsigned) boot_id, held, tapped.empty() ? "" : " k", tapped.c_str());
  return b;
}

// ---- touch ---------------------------------------------------------------------------------------------------------
inline void menu_tap(int x, int y) {
  const int ry = replay_row();
  if (y >= MY && y < ry - 36) {
    const int i = (y - MY) / (MH2 + 8) * 2 + (x >= MX + MW2 + 6);
    if (i < NV) set_view(i), save(), menu = false;
  } else if (y >= ry - 10 && y < ry + 56) {
    if (x < 298) {
      loop = std::min(LOOPS - 1, std::max(0, x - MX) / 70);
      if (phase != WAIT) loop ? start_loop() : start_intro();
    } else {
      tour = x >= 387;
    }
    save();
    menu_dirty = true;
  } else {
    menu = false;
  }
  if (!menu) redraw();
}
inline void scrub(int x) {
  if (spans.empty()) return;
  const double a = recorded * std::min(1.0f, std::max(0.0f, (x - GX0) / (float) (GX1 - GX0))), t = time_of(a);
  // going back, or far ahead: draw the hour before that moment again
  if (t < cur || a - along(cur) > 5400 || phase == WAIT || !cur) {
    wait_idle();
    clear_trails();
    cur = time_of(std::max(0.0, a - 3600));
  }
  phase = LOOP, phase_ms = esphome::millis();
  speed = replay_speed();
  jump_to = t;  // where this frame's vehicles go
}
inline void handle_touch() {
  if (!menu && px::pressing() && px::touch.down_y >= GRAPH_TOP && esphome::millis() - px::touch.down_ms > 120) {
    scrubbing = true;
    px::touch.held_fired = true;  // a finger resting on the timeline does not open the page
  }
  if (scrubbing) {
    if (px::pressing()) scrub(px::touch.x);
    else scrubbing = false, px::pending = px::NONE;
    return;
  }
  const px::Event e = px::poll();
  if (e == px::NONE) return;
  if (menu) {
    if (e == px::TAP) menu_tap(px::event_x, px::event_y);
    else if (e != px::HOLD) menu = false, redraw();
    return;
  }
  if (e == px::HOLD) menu = menu_dirty = true;
  else if (e == px::SWIPE_LEFT) set_view(view + 1), save();
  else if (e == px::SWIPE_RIGHT) set_view(view - 1), save();
  else if (e == px::SWIPE_UP) start_intro();
  else if (e == px::SWIPE_DOWN) start_loop();
  else if (px::event_y >= GRAPH_TOP) scrub(px::event_x), cur = std::max(cur, jump_to - 3600);
  else pick_vehicle(px::event_x, px::event_y);
}

// ---- driver -------------------------------------------------------------------------------------------------------------
inline uint32_t frames = 0, draw_us = 0, rate_ms = 0, last_ms = 0;
inline int filled = 0;  // the list of lights the last job filled
inline void frame() {
  const uint32_t ms = esphome::millis();
  handle_touch();
  if (menu) {
    last_ms = ms;
    if (menu_dirty) draw_menu(), send_page(), menu_dirty = false;
    return;
  }
  wait_idle();
  const double dt = std::min<uint32_t>(ms - last_ms, 150) / 1000.0;
  last_ms = ms;
  double to = cur, gap = 0;
  float out = 0;             // fading to black, steps
  const bool live = live_ok();
  const double now = live ? live_time() : spans.empty() ? 0 : spans.back().second - 0.01;  // where the recording ends
  const bool moving_on = tour && ms - clock_rx < 45000;  // the PC writes every 15 s; without it there is nothing to show elsewhere
  switch (phase) {
    case WAIT:
      if (!spans.empty() && first_rx && ms - first_rx > 700) start_intro(), to = cur;
      else if (moving_on && ms - phase_ms > 60000) {  // nothing came for this city
        set_view(view + 1);
        return;
      }
      break;
    case INTRO:
    case LOOP: {
      if (scrubbing) to = std::max(cur, jump_to);
      else to = cur + dt * speed;
      if (to >= now) {
        to = std::max(cur, now);
        if (phase == LOOP) replayed = true;
        set_phase(NOW);
      } else if (chunk_at(to) < 0) {           // the end of an unbroken stretch: on with the next one
        const double next = time_of(along(cur) + 0.5);
        if (next > cur + 1 && next < now) gap = next - cur, cur = to = next, playing_t0 = 0;
        else to = now, set_phase(NOW);
      }
      break;
    }
    case NOW: {
      if (!live) {                             // nothing recent: the replay goes round
        if (ms - phase_ms < 6000) break;
        if (moving_on && replayed) {
          set_view(view + 1);
          return;
        }
        loop || !replayed ? start_loop() : start_intro();
        break;
      }
      // catch up gently when the clock and the picture have drifted apart
      const double off = now - cur;
      to = off > 90 ? now : cur + dt * (off > 1.5 ? 1.25 : off < -0.5 ? 0.0 : 1.0);
      to = std::min(to, newest_end() - 0.01);
      if (to < cur) to = cur;
      const uint32_t here = ms - phase_ms;
      if (loop && here > (replayed ? 75000u : 20000u)) {
        if (moving_on && replayed) {
          set_view(view + 1);
          return;
        }
        start_loop();
        if (phase == NOW) replayed = true;     // nothing to replay yet
      } else if (!loop && here > 9000 && intro_had && recorded > intro_had + 3600) {
        start_intro();                         // it began with the few chunks that had arrived by then
        to = cur, intro_had = 0;
      } else if (!loop && moving_on && here > 120000) {
        set_view(view + 1);
        return;
      }
      break;
    }
    case CUT:
      out = (float) (dt * 260);
      if (ms - phase_ms > 1000) {
        clear_trails();
        cur = to = jump_to + 0.5;
        set_phase(LOOP);
      }
      break;
  }
  if (phase == WAIT) to = cur = 0;
  // fresh light takes 36 s a step, the web ten minutes: a day's traffic is still there in the small hours
  double passed = std::max(0.0, to - cur);
  if (passed > 60) {         // perhaps across hours that were not recorded
    const double known = along(to) - along(cur);
    gap += passed - known, passed = known;
  }
  const bool leap = scrubbing || passed > 600;
  // those hours take the fresh light down to the web, but leave the web; after a leap all trails are equally fresh
  fade_total += (leap ? std::min(passed, 360.0) : passed) / 36 + std::min(gap, 1500.0) / 36 + out;
  web_total += (passed + std::min(gap, 4 * 3600.0)) / 600 + out;
  int show = filled;
  job.moving = cur && phase != CUT;
  if (job.moving) {
    job.from = cur, job.to = to, job.live = phase == NOW && live, job.ms = ms;
    job.out = filled ^ 1;
    filled ^= 1;
#ifndef ESP_PLATFORM
    show = filled;
#endif
    cur = to;
  } else {
    memset(row_at[show], 0, (H + 8) * 2);
    for (int &o : out_now) o = 0;
  }
  const uint32_t t0 = esphome::micros();
  expose();
  draw_head();
  draw_key();
  draw_card();
  draw_graph();
  plan_map(show, phase == CUT || leap);
  start_work();      // the other core moves the vehicles, then helps
  paint_strips(0);
  wait_idle();
  adapt(dt);
  draw_us = (draw_us * 7 + (esphome::micros() - t0)) / 8;
  follow_card();
  frames++;
#ifdef ESP_PLATFORM
  static uint32_t f0 = 0;
  if (ms - rate_ms >= 20000) {
    int kb = 0;
    for (auto &c : chunks) kb += c.size / 1024;
    static const char *P[] = {"wait", "intro", "live", "replay", "cut"};
    ESP_LOGI("citypulse", "%s %s: %.1f frames/s, draw %.1f ms, vehicles %.1f ms (%d), %u chunks %d KB, exposure %.2f, internal free %u, PSRAM free %u",
             PLACES[view].name, P[phase], (frames - f0) * 1000.0f / (ms - rate_ms), draw_us / 1000.0f, move_us / 1000.0f, n_walkers,
             (unsigned) chunks.size(), kb, exposure, (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    rate_ms = ms, f0 = frames;
  }
#endif
}

inline void init(esphome::display::Display *display = nullptr) {
  // not px::begin: this firmware has no use for its second full-size copy of the picture
  if (display) px::panel = display;
  if (!px::buf) px::buf = (uint16_t *) slow_alloc(W * H * 2);
  // most-read first: whatever doesn't fit in internal RAM lands in PSRAM
  lut = (Luts *) fast_alloc(sizeof(Luts));
  for (auto &r : rows) r = (RowBuf *) fast_alloc(sizeof(RowBuf));
  blocks = (uint32_t *) fast_alloc(BLOCKS * (H / 8) * 4);
  for (auto &r : row_at) r = (uint16_t *) fast_alloc((H + 8) * 2);
  strip = (uint16_t *) slow_alloc(W * STRIP * 2);
  walkers = (Walker *) slow_alloc(MAX_PATHS * sizeof(Walker));
  trail = (uint32_t *) slow_alloc(W * H * 4);
  over = (uint8_t *) slow_alloc(W * H);
  loose = (Head *) slow_alloc(MAX_HEADS * sizeof(Head));
  for (auto &h : heads) h = (Head *) slow_alloc(MAX_HEADS * sizeof(Head));
  build_luts();
  build_shares();
  for (int i = 0; i < 16; i++) ink565[i] = px::hex(INKS[i]);
  chunks.reserve(160);
  for (int &c : counts) c = -1;
#ifdef ESP_PLATFORM
  room_kb = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024;
  boot_id = esp_random() & 0xFFFFFF;
#else
  room_kb = 4500, boot_id = 1;
#endif
  // the task comes before set_view, which waits for it to be idle
#ifdef ESP_PLATFORM
  go = xSemaphoreCreateBinary(), idle = xSemaphoreCreateBinary();
  xSemaphoreGive(idle);
  xTaskCreatePinnedToCore(mover, "citypulse", 6144, nullptr, 1, nullptr, 0);
#else
  ready = true;
#endif
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save s{};
  int r = 0;
  if (pref.load(&s) && s.magic == MAGIC) r = s.view % NV, loop = s.loop % LOOPS, tour = s.tour & 1;
  view = -1;
  set_view(r);
  status = "WAITING FOR PC";
}

}  // namespace citypulse
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
