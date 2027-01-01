// Solar Corona: the last day or two of the Sun's outer atmosphere as a loop, from cameras that hide the Sun behind a
// disc: GOES-19 CCOR-1, SOHO C3 and SOHO C2. The Sun in the middle of the disc is GOES-19 SUVI's, at its true size.
//
// Looks: ERUPTIONS (blue, with light that is new in the last hours in amber), CORONA (blue only) and CHANGE (brighter
// or darker than 45 minutes before, amber and blue). Top left: when the picture on screen was taken. Top right: the
// camera, the look, and how old the newest picture is. Bottom: the Sun's X-rays over the loop with the strongest
// flares, eruptions as amber marks, and where the loop is.
//
// Touch: tap = next look; swipe left/right = camera; swipe up/down = list of flares and eruptions; hold = menu (camera,
// look, loop, speed, changing cameras by itself); drag along the bottom = any time. Choices are kept across restarts.
// Data: companion/sensecap/corona.py through the set_corona action (the lines are described there).
//
// How it plays. The PC sends the loop as JPEGs of 17 to 30 KB, which stay in PSRAM. Their brightness plane is the
// picture; their two colour planes carry "new light" and "change", so one file serves all three looks. A task decodes
// (esp_new_jpeg) two pictures ahead. For every frame another task mixes the two pictures the clock lies between, 30
// times a second, and turns brightness and colour plane into screen colours through a table. Strips of 8 rows are built
// in internal RAM, by both cores in turns, and go straight to the panel.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "corona_art.h"
#include "esphome/core/preferences.h"
#include "esp_jpeg_common.h"
#include "esp_jpeg_dec.h"
#ifdef ESP_PLATFORM
#include "esphome/core/log.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
// Compiled -O2 with the inner loops in IRAM, as inktank.h does: flash code runs through a cache the display shares.
#define CO_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define CO_HOT inline
#endif
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace corona {
using namespace px;

// ---- memory ------------------------------------------------------------------------------------------------------
inline void *slow_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {  // internal RAM while there is room, keeping a reserve for Wi-Fi and the API
#ifdef ESP_PLATFORM
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 42000) {
    void *p = heap_caps_aligned_alloc(16, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
      memset(p, 0, n);
      return p;
    }
  }
  void *p = heap_caps_aligned_alloc(16, n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
#else
  return slow_alloc(n);
#endif
}

// ---- choices -------------------------------------------------------------------------------------------------------
static const int NCAM = 3, NLOOK = 3, NPACE = 3, NROT = 3;
static const char *CAM_NAMES[NCAM] = {"GOES-19", "SOHO C3", "SOHO C2"};
static const char *CAM_VIEWS[NCAM] = {"WIDE", "WIDEST", "CLOSE"};
static const char *LOOK_NAMES[NLOOK] = {"ERUPTIONS", "CORONA", "CHANGE"};
static const char *LOOK_LINES[NLOOK] = {"ERUPTIONS", "CORONA", "45 MIN CHANGE"};
static const char *PACES[NPACE] = {"SLOW", "MEDIUM", "FAST"};
static const float PACE_HZ[NPACE] = {3.5f, 6.5f, 12};  // real pictures a second
static const char *ROTATES[NROT] = {"OFF", "10 MIN", "30 MIN"};
static const uint32_t ROTATE_MS[NROT] = {0, 600000, 1800000};
inline int cam = 0, look = 0, days = 1, pace = 1, rotate_no = 0;

struct Save {
  uint32_t magic;
  uint8_t cam, look, days, pace, rotate_no;
};
static const uint32_t MAGIC = 0x434F5231;  // COR1
inline esphome::ESPPreferenceObject pref;
inline void save() {
  Save s{MAGIC, (uint8_t) cam, (uint8_t) look, (uint8_t) days, (uint8_t) pace, (uint8_t) rotate_no};
  pref.save(&s);
}

// ---- data from the PC ----------------------------------------------------------------------------------------------
struct Pic {
  uint32_t minute = 0;    // since 1970
  uint16_t tag = 0;       // the PC's name for this version of it
  uint32_t serial = 0;    // ours, new for every file that comes in
  uint8_t *data = nullptr;
  uint32_t len = 0;
  bool fresh = false;     // data is the version the PC means
};
static const int MAXP = 124;
inline Pic pics[MAXP];
inline int npics = 0, reel_cam = -1, reel_id = 0;
inline uint32_t serials = 0;
struct Thing {            // a planet or star: where at the loop's start and where at its end
  int cam;
  std::string name;
  int x0, y0, x1, y1;
  int from, to;           // minutes of the loop it can be seen; the disc and its arm hide it otherwise
};
static const int MAXT = 8;
inline Thing things[MAXT];
inline int nthings = 0;
struct Happening {
  uint32_t minute;
  char kind;              // F flare, E eruption
  std::string what;       // class of a flare
  int angle, wide, speed;
};
static const int MAXE = 30;
inline Happening events[MAXE], coming[MAXE];
inline int nevents = 0, ncoming = 0;
inline bool events_known = false;
inline std::string cam_status[NCAM];
inline int disc_r[NCAM] = {51, 35, 91};
static const int NX = 150;
inline int8_t xray[NX];
inline uint32_t xray_first = 0;
inline int xray_per = 0;
inline uint32_t clock_unix = 0, clock_ms = 0, rx_ms = 0;
inline int zone_s = 0;
inline int room_kb = 3300;

inline uint32_t now_minute() { return clock_unix ? (clock_unix + (esphome::millis() - clock_ms) / 1000) / 60 : 0; }
inline uint32_t loop_first() { return npics ? pics[0].minute : 0; }
inline uint32_t loop_last() { return npics ? pics[npics - 1].minute : 0; }
inline int loaded() {
  int n = 0;
  for (int i = 0; i < npics; i++) n += pics[i].data != nullptr;
  return n;
}

// ---- the tasks and their lock --------------------------------------------------------------------------------------
// The lock guards the list of pictures and which decoded picture is where; it is held for microseconds.
#ifdef ESP_PLATFORM
inline SemaphoreHandle_t mtx = nullptr;
struct Lock {
  Lock() { xSemaphoreTake(mtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(mtx); }
};
inline void nap() { vTaskDelay(1); }
#else
struct Lock {
  Lock() {}
};
inline void nap() {}
#endif

// ---- decoded pictures ----------------------------------------------------------------------------------------------
struct Slot {
  uint8_t *y = nullptr, *c[2] = {};  // brightness 480 x 480; new light and change, 240 x 240
  uint32_t serial = 0;
  int cam = 0;
};
static const int NSLOT = 4, HALF = W / 2;
inline Slot slots[NSLOT];
inline int sa = -1, sb = -1;                 // the two being shown
inline uint32_t wants[3] = {};               // serials to have ready, most urgent first
inline std::atomic<const uint8_t *> busy{nullptr};  // the file being decoded
inline uint8_t *block = nullptr;             // 16 rows as the decoder gives them: Cb Y Cr Y
inline uint32_t decode_us = 0, bad_files = 0;
inline float stood_s = 0;                    // how long the loop had to wait for a picture, for the log

inline int slot_of(uint32_t serial) {
  for (int i = 0; i < NSLOT; i++)
    if (serial && slots[i].serial == serial) return i;
  return -1;
}
CO_HOT void part_rows(const uint8_t *from, uint8_t *y, uint8_t *c0, uint8_t *c1, int rows) {
  const uint32_t *s = (const uint32_t *) from;
  for (int r = 0; r < rows; r++) {
    uint32_t *o = (uint32_t *) (y + r * W);
    if (r & 1) {
      for (int i = 0; i < W / 4; i++, s += 2)
        o[i] = (s[0] >> 8 & 255) | (s[0] >> 16 & 0xFF00) | (s[1] << 8 & 0xFF0000) | (s[1] & 0xFF000000u);
      continue;
    }
    for (int i = 0; i < W / 4; i++, s += 2) {
      const uint32_t a = s[0], b = s[1];
      o[i] = (a >> 8 & 255) | (a >> 16 & 0xFF00) | (b << 8 & 0xFF0000) | (b & 0xFF000000u);
      c0[2 * i] = a, c0[2 * i + 1] = b;
      c1[2 * i] = a >> 16, c1[2 * i + 1] = b >> 16;
    }
    c0 += HALF, c1 += HALF;
  }
}
inline bool decode(const uint8_t *data, uint32_t len, Slot &to) {
  jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
  cfg.output_type = JPEG_PIXEL_FORMAT_CbYCrY;
  cfg.block_enable = true;
  jpeg_dec_handle_t dec = nullptr;
  if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) return false;
  jpeg_dec_io_t io{};
  io.inbuf = (uint8_t *) data, io.inbuf_len = (int) len, io.outbuf = block;
  jpeg_dec_header_info_t info{};
  int count = 0;
  bool ok = jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK && info.width == W && info.height == H &&
            jpeg_dec_get_process_count(dec, &count) == JPEG_ERR_OK && count == H / 16;
  for (int k = 0; ok && k < count; k++) {
    ok = jpeg_dec_process(dec, &io) == JPEG_ERR_OK;
    if (ok) part_rows(block, to.y + k * 16 * W, to.c[0] + k * 8 * HALF, to.c[1] + k * 8 * HALF, 16);
  }
  jpeg_dec_close(dec);
  return ok;
}
// Decodes the most urgent picture that isn't ready; false when there is nothing to do.
inline bool decode_next() {
  Pic p;
  int s = -1;
  {
    Lock lock;
    for (uint32_t w : wants) {
      if (!w || slot_of(w) >= 0) continue;
      for (int i = 0; i < npics; i++)
        if (pics[i].serial == w && pics[i].data) p = pics[i];
      if (p.data) break;
    }
    if (!p.data) return false;
    for (int i = 0; i < NSLOT && s < 0; i++) {
      bool used = i == sa || i == sb;
      for (uint32_t w : wants) used |= w && slots[i].serial == w;
      if (!used) s = i;
    }
    if (s < 0) return false;
    slots[s].serial = 0, slots[s].cam = reel_cam;
    busy = p.data;
  }
  const uint32_t t = esphome::micros();
  const bool ok = decode(p.data, p.len, slots[s]);
  decode_us = (decode_us * 7 + (esphome::micros() - t)) / 8;
  Lock lock;
  busy = nullptr;
  if (ok) {
    slots[s].serial = p.serial;
  } else {  // a broken file: forget it, the PC sends it again
    bad_files++;
    for (int i = 0; i < npics; i++)
      if (pics[i].serial == p.serial) heap_caps_free(pics[i].data), pics[i].data = nullptr, pics[i].serial = 0;
  }
  return true;
}
// Frees a file that is no longer in the list, once the decoder is past it.
inline void drop(uint8_t *data) {
  if (!data) return;
  while (busy == data) nap();
  heap_caps_free(data);
}

// ---- the clock of the loop -----------------------------------------------------------------------------------------
static const float REST_S = 2.6f, WRAP_S = 1.3f, SCRUB_S = 0.15f, CUT_S = 0.7f, STAY_S = 4;
inline uint32_t at = 0, to = 0;     // minutes of the picture being left and the one being reached
inline uint32_t goal = 0;           // go there instead of on
inline float goal_s = SCRUB_S;      // how long the fade to it takes
inline float part = 0, span = 1;    // how far between the two, and seconds for the whole way
inline float rest_s = 0;            // standing still, for the newest picture or after a drag
inline bool rested = false;
inline uint32_t loops = 0;          // times round since the camera was chosen
inline int step_min = 15;           // usual gap between pictures

inline int next_of(uint32_t m) {
  for (int i = 0; i < npics; i++)
    if (pics[i].minute > m && pics[i].data) return i;
  return -1;
}
inline int nearest_to(uint32_t m) {
  int best = -1;
  for (int i = 0; i < npics; i++)
    if (pics[i].data && (best < 0 || std::abs((int) (pics[i].minute - m)) < std::abs((int) (pics[best].minute - m)))) best = i;
  return best;
}
inline void want_from(int i) {
  for (uint32_t &w : wants) {
    w = i >= 0 ? pics[i].serial : 0;
    if (i < 0) break;
    const int n = next_of(pics[i].minute);
    i = n >= 0 ? n : next_of(0);
  }
}
// Moves on by dt seconds. False while there is nothing to show.
inline bool advance(float dt) {
  Lock lock;
  for (int turn = 0; turn < 3; turn++) {
    if (sb < 0) {
      if (rest_s > 0 && !goal) {
        rest_s -= dt;
        want_from(sa < 0 ? -1 : next_of(at) >= 0 ? next_of(at) : next_of(0));
        return sa >= 0;
      }
      int k;
      float len;
      if (sa < 0) {
        k = next_of(0), len = 0;
      } else if (goal) {
        k = nearest_to(goal), len = goal_s;
      } else {
        k = next_of(at);
        if (k < 0) {        // at the newest: a rest, then round to the start
          if (!rested) {
            rested = true, rest_s = REST_S;
            continue;
          }
          k = next_of(0), len = WRAP_S;
          if (k >= 0 && pics[k].minute == at) k = -1;
        } else {
          const float gap = (pics[k].minute - at) / (float) step_min;
          len = std::max(0.5f, std::min(2.0f, gap)) / PACE_HZ[pace];  // a hole in the data goes by quickly
        }
      }
      if (k < 0) return sa >= 0;
      want_from(k);
      const int s = slot_of(pics[k].serial);
      if (s < 0) {                    // still being decoded: stand still
        if (sa >= 0) stood_s += dt;
        return sa >= 0;
      }
      if (len == WRAP_S) loops++;
      to = pics[k].minute, sb = s, part = 0, span = std::max(0.001f, len);
      rested = false;
    }
    part += dt / span;
    if (part < 1) return true;
    dt = std::min(dt, (part - 1) * span);
    if (goal && nearest_to(goal) >= 0 && pics[nearest_to(goal)].minute == to) goal = 0;
    sa = sb, sb = -1, at = to, part = 0;
  }
  return true;
}
inline uint32_t shown_minute() { return sb >= 0 && part > 0.5f ? to : at; }
inline float play_minute() { return sb < 0 ? at : (float) at + ((float) to - (float) at) * part; }

// ---- colours -------------------------------------------------------------------------------------------------------
struct Stop {
  float at;
  uint32_t c;
};
static const Stop BLUE[] = {{0, 0x02040C}, {.12f, 0x061230}, {.3f, 0x0C2F78}, {.5f, 0x1766C8}, {.7f, 0x58AEF2}, {.86f, 0xBDE6FF}, {1, 0xFFFFFF}};
static const Stop AMBER[] = {{0, 0x080308}, {.22f, 0x5A1A08}, {.45f, 0xD8641A}, {.7f, 0xFFC45A}, {1, 0xFFFFFF}};
static const Stop MORE[] = {{0, 0}, {.3f, 0x5A2A10}, {.6f, 0xE08A30}, {1, 0xFFF4D0}};
static const Stop LESS[] = {{0, 0}, {.5f, 0x10377C}, {1, 0x3E8CF0}};
static const Stop GOLD[] = {{0, 0x02040C}, {.12f, 0x2A1200}, {.35f, 0x8A4604}, {.6f, 0xE89A18}, {.82f, 0xFFD25A}, {1, 0xFFF6D8}};
inline void ramp(const Stop *s, float v, float *c) {
  while (s[1].at < v && s[1].at < 1) s++;
  const float t = std::max(0.0f, std::min(1.0f, (v - s->at) / (s[1].at - s->at)));
  for (int k = 0; k < 3; k++) {
    const float a = s->c >> (16 - 8 * k) & 255, b = s[1].c >> (16 - 8 * k) & 255;
    c[k] = a + (b - a) * t;
  }
}
inline uint16_t swap16(uint16_t c) { return (uint16_t) (c >> 8 | c << 8); }
inline uint16_t dithered(const float *c, int d) {  // big-endian 565 as the panel wants, d of 4 steps up
  static const uint8_t top[3] = {31, 63, 31}, shift[3] = {11, 5, 0};
  uint16_t v = 0;
  for (int k = 0; k < 3; k++) v |= (uint16_t) std::min<int>(top[k], (int) (c[k] / 255 * top[k] + (d + 0.5f) / 4)) << shift[k];
  return swap16(v);
}
// The table: [dither 4][colour level << yb | brightness]. 16 levels of new light with 128 of brightness, or 32 of
// change with 64: 2048 colours either way.
static const int CELLS = 2048;
inline uint16_t *lut = nullptr, *gold = nullptr, *level_of = nullptr;  // level_of: colour byte -> level << yb
inline int lut_look = -1, y_shift = 1;
inline uint32_t y_mask = 0x7F7F7F7F;
inline void build_lut() {
  const bool change = look == 2;
  const int yb = change ? 6 : 7;
  y_shift = 8 - yb, y_mask = change ? 0x3F3F3F3F : 0x7F7F7F7F;
  for (int i = 0; i < CELLS; i++) {
    const float y = (i & ((1 << yb) - 1)) / (float) ((1 << yb) - 1);
    const int l = i >> yb;
    float c[3], h[3];
    if (change) {
      const float r = (l - 15.5f) / 15.5f;
      const float grey = powf(y, 1.25f) * 190 * (1 - 0.8f * std::min(1.0f, fabsf(r) * 2));
      ramp(r > 0 ? MORE : LESS, powf(std::max(0.0f, fabsf(r) - 0.03f), 1.3f), h);
      c[0] = 3 + h[0] + grey * 0.72f, c[1] = 5 + h[1] + grey * 0.82f, c[2] = 10 + h[2] + grey;
      for (float &v : c) v = std::min(255.0f, v);
    } else {
      float w = std::min(1.0f, l / 15.0f * 1.7f);
      w = w * w * (3 - 2 * w);
      ramp(BLUE, y, c), ramp(AMBER, y, h);
      for (int k = 0; k < 3; k++) c[k] += (h[k] - c[k]) * w;
    }
    for (int d = 0; d < 4; d++) lut[d * CELLS + i] = dithered(c, d);
  }
  for (int b = 0; b < 264; b++) {
    const int v = std::min(255, b);
    level_of[b] = (uint16_t) ((look == 0 ? std::max(0, v - 128) >> 3 : look == 2 ? v >> 3 : 0) << yb);
  }
  lut_look = look;
}
inline void build_gold() {
  for (int i = 0; i < 128; i++) {
    float c[3];
    ramp(GOLD, i / 127.0f, c);
    for (int d = 0; d < 4; d++) gold[d * 128 + i] = dithered(c, d);
  }
}

// ---- lettering -----------------------------------------------------------------------------------------------------
// A layer over the picture, a byte a pixel: ink << 4 | strength. The main loop draws a piece in `draft` and copies it
// to `layer` when it is done; `cells` says which 32-pixel pieces of a row have anything in them.
enum Ink { I_BLACK, I_WHITE, I_DIM, I_AMBER, I_RED, I_BLUE, I_GOLD, NINK };
inline uint32_t inks[16];
inline uint8_t *draft = nullptr, *layer = nullptr;
inline uint16_t *cells = nullptr;
inline uint32_t wide(uint16_t c) { return (c | (uint32_t) c << 16) & 0x07E0F81Fu; }
__attribute__((always_inline)) inline uint16_t over(uint16_t px_, uint32_t c, uint32_t a) {
  uint32_t p = (uint16_t) (px_ >> 8 | px_ << 8);
  p = (p | p << 16) & 0x07E0F81Fu;
  p = (p + ((c - p) * a >> 5)) & 0x07E0F81Fu;
  p |= p >> 16;
  return (uint16_t) ((p & 0xFFFF) >> 8 | p << 8);
}
CO_HOT void letter_row(const uint8_t *src, uint32_t has, uint16_t *out) {
  for (int c = 0; has; c++, has >>= 1) {
    if (!(has & 1)) continue;
    const uint32_t *w = (const uint32_t *) (src + c * 32);
    for (int x = c * 32; x < c * 32 + 32; x += 4, w++) {
      if (!*w) continue;
      for (int k = x; k < x + 4; k++) {
        const int v = src[k];
        if (v) out[k] = over(out[k], inks[v >> 4], ((v & 15) * 34 + 8) >> 4);
      }
    }
  }
}
inline void ov_put(int x, int y, int ink, int a) {
  if (x < 0 || x >= W || y < 0 || y >= H || a <= 0) return;
  uint8_t &o = draft[y * W + x];
  if (ink == I_BLACK) {
    if (o >> 4 == I_BLACK && (o & 15) < a) o = a;
  } else if (o >> 4 == I_BLACK || (o & 15) <= a || o >> 4 == ink) {
    if (o >> 4 == ink && (o & 15) > a) return;
    o = ink << 4 | a;
  }
}
enum Font { BIG, MID, SMALL };
inline const Glyph *font_of(Font f) { return f == BIG ? CO_FONT_BIG : f == MID ? CO_FONT_MID : CO_FONT_SMALL; }
inline const uint8_t *bits_of(Font f) { return f == BIG ? CO_BITS_BIG : f == MID ? CO_BITS_MID : CO_BITS_SMALL; }
inline int glyph_no(char c) {
  const char *p = strchr(CO_CHARS, c);
  return p && c ? (int) (p - CO_CHARS) : 0;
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
  letters(x, y, s, f, [](int i, int j, int a) {  // a dark edge first, so letters hold over a bright corona
    for (int v = -2; v <= 2; v++)
      for (int u = -2; u <= 2; u++) ov_put(i + u, j + v, I_BLACK, a * (abs(u) + abs(v) > 2 ? 4 : 9) >> 4);
  });
  letters(x, y, s, f, [ink](int i, int j, int a) { ov_put(i, j, ink, a); });
}
struct Box {
  int x, y, w, h;
  bool hit(int px_, int py) const { return px_ >= x && px_ < x + w && py >= y && py < y + h; }
  bool touches(const Box &o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
  bool operator==(const Box &o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
};
inline void wipe(const Box &b) {
  for (int y = b.y; y < b.y + b.h; y++) memset(draft + y * W + b.x, 0, b.w);
}
inline void commit(const Box &b) {
  for (int y = b.y; y < b.y + b.h; y++) {
    memcpy(layer + y * W + b.x, draft + y * W + b.x, b.w);
    uint16_t has = 0;
    const uint32_t *w = (const uint32_t *) (layer + y * W);
    for (int c = 0; c < 15; c++, w += 8)
      if (w[0] | w[1] | w[2] | w[3] | w[4] | w[5] | w[6] | w[7]) has |= 1 << c;
    cells[y] = has;
  }
}
// A piece of lettering is drawn again only when what it says (`key`) or where it is has changed.
struct Piece {
  std::string key;
  Box box{0, 0, 0, 0};
};
template <class F> inline void piece(Piece &p, const std::string &key, Box box, F &&draw) {
  box.x = std::max(0, std::min(W - 1, box.x)), box.y = std::max(0, std::min(H - 1, box.y));
  box.w = std::min(box.w, W - box.x), box.h = std::min(box.h, H - box.y);
  if (p.key == key && p.box == box) return;
  wipe(p.box), wipe(box);
  draw();
  commit(p.box), commit(box);
  p.key = key, p.box = box;
}

// ---- words ---------------------------------------------------------------------------------------------------------
static const char *WEEKDAYS[7] = {"THU", "FRI", "SAT", "SUN", "MON", "TUE", "WED"};  // 1970 began on a Thursday
static const char *MONTHS[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
inline int local_minute(uint32_t m) { return (int) m + zone_s / 60; }
inline std::string clock_of(uint32_t m) {
  const int t = local_minute(m) % 1440, h = t / 60;
  char s[16];
  snprintf(s, sizeof s, "%d:%02d %s", (h + 11) % 12 + 1, t % 60, h < 12 ? "AM" : "PM");
  return s;
}
inline std::string weekday_of(uint32_t m) { return WEEKDAYS[local_minute(m) / 1440 % 7]; }
inline std::string date_of(uint32_t m) {
  int z = local_minute(m) / 1440 + 719468, era = z / 146097, doe = z - era * 146097;  // Hinnant's civil_from_days
  int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1;
  return weekday_of(m) + " " + MONTHS[(mp + 2) % 12] + " " + std::to_string(d);
}
inline const char *heading(int angle) {  // from north, counted eastward (to the left on the screen)
  static const char *H8[8] = {"NORTH", "NORTHEAST", "EAST", "SOUTHEAST", "SOUTH", "SOUTHWEST", "WEST", "NORTHWEST"};
  return H8[(angle + 22) / 45 % 8];
}
inline std::string age_of(int min) {
  if (min < 100) return std::to_string(std::max(1, min)) + " MIN OLD";
  if (min < 48 * 60) return std::to_string((min + 30) / 60) + " H OLD";
  return std::to_string((min + 720) / 1440) + " DAYS OLD";
}
inline std::string words_of(const Happening &e) {
  if (e.kind == 'F') return e.what + " FLARE";
  if (e.wide >= 300) return "ERUPTION, ALL ROUND";
  return std::string("ERUPTION, ") + heading(e.angle);
}

// ---- the lettering of the picture ----------------------------------------------------------------------------------
static const int TX0 = 16, TX1 = 463, TY0 = 430, TY1 = 458;  // the strip at the bottom
inline float time_x(float m) {
  const float a = loop_first(), b = loop_last();
  return b > a ? TX0 + (m - a) / (b - a) * (TX1 - TX0) : TX1;
}
inline uint32_t time_at(int x) {
  const float q = std::max(0.0f, std::min(1.0f, (x - TX0) / (float) (TX1 - TX0)));
  return loop_first() + (uint32_t) (q * (loop_last() - loop_first()) + 0.5f);
}
inline int xray_lo = 0, xray_hi = 40;  // what the strip's height covers: the loop's own range, but at least a factor of 16
inline float xray_y(float v) { return TY1 - 3 - (v - xray_lo) * (TY1 - TY0 - 2) / (float) (xray_hi - xray_lo); }
inline float xray_at(float since) {  // minutes after the loop's start; -1 where there is no value
  const float q = xray_per ? (since + (float) ((int) (loop_first() - xray_first))) / xray_per - 0.5f : -1;
  const int i = std::max(0, std::min(NX - 2, (int) q));
  if (q < -0.5f || q > NX || xray[i] < 0) return -1;
  return xray[i + 1] < 0 ? xray[i] : xray[i] + (xray[i + 1] - xray[i]) * std::max(0.0f, std::min(1.0f, q - i));
}
inline float rank_of(const Happening &e) {  // flares by strength
  const float n = atof(e.what.c_str() + 1);
  return e.what[0] == 'X' ? 100 * n : e.what[0] == 'M' ? 10 * n : n;
}
inline void draw_strip() {
  for (int x = TX0; x <= TX1; x++) ov_put(x, TY1, I_DIM, 9);
  // the Sun's X-rays, on a logarithmic scale
  xray_lo = 99, xray_hi = 0;
  for (int8_t v : xray)
    if (v >= 0) xray_lo = std::min<int>(xray_lo, v), xray_hi = std::max<int>(xray_hi, v);
  xray_hi = std::max(xray_hi, xray_lo + 30);
  float before = -1;
  for (int x = TX0; x <= TX1; x++) {
    const float v = xray_at((x - TX0) * (float) (loop_last() - loop_first()) / (TX1 - TX0));
    if (v < 0) {
      before = -1;
      continue;
    }
    const float y = xray_y(v);
    for (int j = (int) y + 1; j < TY1; j++) ov_put(x, j, I_BLUE, 3);
    const float top = before < 0 ? y : std::min(y, before), low = before < 0 ? y : std::max(y, before);
    for (int j = (int) top - 1; j <= (int) low + 1; j++) {
      const float d = std::min(1.0f, std::max(0.0f, 1.2f - std::max(top - j, j - low)));
      ov_put(x, j, I_BLUE, (int) (d * 14));
    }
    before = y;
  }
  const int hours = loop_last() - loop_first() > 1800 ? 12 : 6;
  for (uint32_t m = loop_first() / 60 * 60; m <= loop_last(); m += 60) {
    const int h = local_minute(m) / 60 % 24;
    if (m < loop_first() || h % hours) continue;
    const int x = (int) time_x(m);
    for (int j = TY1; j < TY1 + 5; j++) ov_put(x, j, I_DIM, 12);
    const std::string s = h == 0 ? weekday_of(m) : h == 12 ? "NOON" : h == 6 ? "6 AM" : "6 PM";
    const int half = width(s, SMALL) / 2;
    if (x - half >= 2 && x + half <= W - 2) say(x, H - 3, s, SMALL, h == 0 ? I_WHITE : I_DIM, MIDDLE);
  }
  for (int i = 0; i < nevents; i++) {  // eruptions: a small wedge standing on the line
    if (events[i].kind != 'E' || events[i].minute < loop_first() || events[i].minute > loop_last()) continue;
    const int x = (int) time_x(events[i].minute);
    for (int j = 0; j < 7; j++)
      for (int k = -j / 2; k <= j / 2; k++) ov_put(x + k, TY1 - 7 + j, I_AMBER, 15);
  }
  // the three strongest flares by name, where they fit
  int taken[4][2] = {{TX0, TX0 + width("X-RAYS", SMALL)}}, n = 1;
  if (xray_per && xray_hi) say(TX0, TY0 - 4, "X-RAYS", SMALL, I_BLUE);
  bool used[MAXE] = {};
  for (int round = 0; round < 3; round++) {
    int best = -1;
    for (int i = 0; i < nevents; i++)
      if (events[i].kind == 'F' && !used[i] && events[i].minute >= loop_first() && events[i].minute <= loop_last() &&
          (best < 0 || rank_of(events[i]) > rank_of(events[best]))) best = i;
    if (best < 0) break;
    used[best] = true;
    const int w = width(events[best].what, SMALL);
    const int x = std::max(TX0, std::min(TX1 - w, (int) time_x(events[best].minute) - w / 2));
    bool clash = false;
    for (int k = 0; k < n; k++) clash |= x < taken[k][1] + 6 && x + w > taken[k][0] - 6;
    if (clash) continue;
    say(x, TY0 - 4, events[best].what, SMALL, events[best].what[0] == 'X' ? I_RED : I_WHITE);
    taken[n][0] = x, taken[n++][1] = x + w;
  }
}
// What was happening at a time of the loop: a flare for an hour from its peak, an eruption for two hours.
inline const Happening *happening_at(uint32_t m) {
  const Happening *best = nullptr;
  for (int i = 0; i < nevents; i++) {
    const int since = (int) (m - events[i].minute), lasts = events[i].kind == 'F' ? 60 : 120;
    if (since < -8 || since > lasts) continue;
    if (events[i].kind == 'F' && events[i].what[0] == 'C') continue;  // small flares come several a day
    if (!best || events[i].minute > best->minute) best = &events[i];
  }
  return best;
}
inline bool strip_dirty = true;
inline Piece p_time, p_cam, p_strip, p_word, p_thing[MAXT];
inline void forget_lettering() {
  memset(draft, 0, W * H), memset(layer, 0, W * H), memset(cells, 0, H * 2);
  for (Piece *p : {&p_time, &p_cam, &p_strip, &p_word}) *p = Piece{};
  for (Piece &p : p_thing) p = Piece{};
}
// Where the name of a planet or star goes: beside its dot, on the side with room. Width 0 while it can't be seen.
inline Box spot_of(int i, uint32_t m) {
  const Thing &t = things[i];
  const int since = (int) (m - loop_first()), all = (int) (loop_last() - loop_first());
  if (i >= nthings || t.cam != cam || reel_cam != cam || all <= 0 || since < t.from || since > t.to) return {0, 100, 0, 0};
  const float q = std::min(1.0f, since / (float) all);
  const int w = width(t.name, SMALL);
  const int x = (int) lroundf(t.x0 + (t.x1 - t.x0) * q), y = (int) lroundf(t.y0 + (t.y1 - t.y0) * q);
  return {(x + 12 + w < W - 6 ? x + 11 : x - 11 - w) - 3, y - 11, w + 6, 24};
}
inline void draw_lettering() {
  static Box spots[MAXT];
  const uint32_t m = shown_minute();
  static const Box TIME{0, 0, 236, 72}, CAM{244, 0, W - 244, 82}, STRIP{0, 404, W, H - 404}, WORD{0, 358, 250, 44};
  piece(p_time, clock_of(m) + date_of(m), TIME, [&] {
    say(14, 41, clock_of(m), BIG, I_WHITE);
    say(15, 65, date_of(m), SMALL, I_DIM);
  });
  // the newest picture's age, or how the loading is going
  std::string state;
  int ink = I_DIM;
  const int have_ = loaded(), old = clock_unix && npics ? (int) (now_minute() - loop_last()) : 0;
  const bool moving_in = reel_cam == cam && have_ < npics;
  if (cam_status[cam] == "NO DATA") state = "NO DATA", ink = I_RED;
  else if (reel_cam != cam || moving_in) state = have_ && reel_cam == cam ? "LOADING " + std::to_string(have_ * 100 / npics) + "%" : "LOADING";
  else if (old > 0) state = age_of(old), ink = old > 150 ? I_AMBER : I_DIM;
  piece(p_cam, std::string(CAM_NAMES[cam]) + LOOK_LINES[look] + state, CAM, [&] {
    say(W - 14, 31, CAM_NAMES[cam], MID, I_WHITE, RIGHT);
    say(W - 14, 54, LOOK_LINES[look], SMALL, I_DIM, RIGHT);
    say(W - 14, 75, state, SMALL, ink, RIGHT);
  });
  if (strip_dirty) p_strip.key.clear(), strip_dirty = false;
  piece(p_strip, std::to_string(loop_first()) + ":" + std::to_string(loop_last()), STRIP, [&] { draw_strip(); });
  const Happening *e = happening_at(m);
  const std::string word = e ? words_of(*e) : "";
  const std::string more = e && e->kind == 'E' && e->speed ? std::to_string(e->speed) + " KM/S" : e ? clock_of(e->minute) : "";
  for (int i = 0; i < MAXT; i++) spots[i] = spot_of(i, m);
  if (e)                           // names make way for what is happening
    for (Box &b : spots) if (b.touches(WORD)) b.w = 0;
  for (int i = 0; i < MAXT; i++)   // gone ones first, so that wiping them can't take a bite out of something new
    if (!spots[i].w) piece(p_thing[i], "", {0, 100, 0, 0}, [] {});
  piece(p_word, word + more, WORD, [&] {
    if (e) say(14, 378, word, SMALL, I_WHITE), say(14, 399, more, SMALL, I_DIM);
  });
  for (int i = 0; i < MAXT; i++) {
    const Box &b = spots[i];
    if (b.w && !b.touches(TIME) && !b.touches(CAM) && !b.touches(STRIP))
      piece(p_thing[i], things[i].name, b, [&] { say(b.x + 3, b.y + 17, things[i].name, SMALL, I_GOLD); });
    else piece(p_thing[i], "", {0, 100, 0, 0}, [] {});
  }
}

// ---- a frame -------------------------------------------------------------------------------------------------------
static const int BAND = 8;
struct Bench {             // one core's working memory
  uint16_t *strip, *level;
};
inline Bench bench[2];
struct Shot {              // what the frame being painted shows
  const uint8_t *ya, *yb, *ca, *cb;
  uint32_t f;              // 0..256 from a to b
  int disc;
  float mark;              // x of the place in the loop, or below 0
};
inline Shot shot;

inline void flush(int y, int rows, const uint16_t *strip) {
#ifdef ESP_PLATFORM
  panel->draw_pixels_at(0, y, W, rows, (const uint8_t *) strip, esphome::display::COLOR_BITNESS_565, true);
#else
  for (int i = 0; i < W * rows; i++) buf[y * W + i] = swap16(strip[i]);
#endif
}
static const uint32_t ODD = 0x00FF00FF;
// Four bytes of a and b at once; the two halves can't spill into each other, as 255 * 256 fits in 16 bits.
__attribute__((always_inline)) inline uint32_t mix4(uint32_t a, uint32_t b, uint32_t f, uint32_t g) {
  return (((a & ODD) * g + (b & ODD) * f) >> 8 & ODD) | (((a >> 8 & ODD) * g + (b >> 8 & ODD) * f) & ~ODD);
}
CO_HOT void level_row(const uint32_t *a, const uint32_t *b, uint32_t f, int odd, uint16_t *out) {
  const uint32_t g = 256 - f;
  const uint16_t *t0 = level_of + (odd ? 6 : 1), *t1 = level_of + (odd ? 3 : 5);
  for (int i = 0; i < HALF / 4; i++, out += 4) {
    const uint32_t w = mix4(a[i], b[i], f, g);
    out[0] = t0[w & 255], out[1] = t1[w >> 8 & 255], out[2] = t0[w >> 16 & 255], out[3] = t1[w >> 24];
  }
}
CO_HOT void colour_row(const uint32_t *a, const uint32_t *b, uint32_t f, const uint16_t *level, const uint16_t *l0,
                       const uint16_t *l1, uint32_t *out) {
  const uint32_t g = 256 - f, mask = y_mask;
  const int sh = y_shift;
  for (int i = 0; i < W / 4; i++, out += 2, level += 2) {
    const uint32_t w = mix4(a[i], b[i], f, g) >> sh & mask;
    const uint32_t k0 = level[0], k1 = level[1];
    out[0] = l0[k0 + (w & 255)] | (uint32_t) l1[k0 + (w >> 8 & 255)] << 16;
    out[1] = l0[k1 + (w >> 16 & 255)] | (uint32_t) l1[k1 + (w >> 24)] << 16;
  }
}
CO_HOT void sun_row(const uint8_t *a, const uint8_t *b, uint32_t f, int x0, int x1, const uint16_t *g0, const uint16_t *g1,
                    uint16_t *out) {
  for (int x = x0; x < x1; x++) out[x] = (x & 1 ? g1 : g0)[(a[x] * (256 - f) + b[x] * f) >> 9];
}
CO_HOT void paint_rows(int y0, int y1, const Bench &on) {
  const Shot &s = shot;
  for (int y = y0; y < y1; y++) {
    uint16_t *out = on.strip + (y - y0) * W;
    const uint32_t *ya = (const uint32_t *) (s.ya + y * W), *yb = (const uint32_t *) (s.yb + y * W);
    if (!(y & 1)) level_row((const uint32_t *) (s.ca + y / 2 * HALF), (const uint32_t *) (s.cb + y / 2 * HALF), s.f, y >> 1 & 1, on.level);
    const int d0 = y & 1 ? 3 : 0, d1 = y & 1 ? 1 : 2;
    colour_row(ya, yb, s.f, on.level, lut + d0 * CELLS, lut + d1 * CELLS, (uint32_t *) out);
    const int dy = 2 * y - (H - 1), far = 4 * s.disc * s.disc - dy * dy;
    if (far > 0) {         // the Sun on the disc
      const int half = (int) (sqrtf((float) far) * 0.5f);
      sun_row(s.ya + y * W, s.yb + y * W, s.f, W / 2 - half, W / 2 + half, gold + d0 * 128, gold + d1 * 128, out);
    }
    if (cells[y]) letter_row(layer + y * W, cells[y], out);
    if (s.mark >= 0 && y >= TY0 - 6 && y <= TY1 + 4) {
      for (int x = std::max(0, (int) s.mark - 2); x <= std::min(W - 1, (int) s.mark + 3); x++) {
        const float a = 1.7f - fabsf(x - s.mark);
        if (a > 0) out[x] = over(out[x], inks[I_WHITE], (uint32_t) (std::min(1.0f, a) * 32));
      }
    }
  }
  flush(y0, y1 - y0, on.strip);
}
// Both cores take the next strip until there are none left.
inline std::atomic<int> next_band{0};
inline void paint_bands(const Bench &on) {
  for (int b; (b = next_band++) < H / BAND;) paint_rows(b * BAND, (b + 1) * BAND, on);
}
#ifdef ESP_PLATFORM
inline TaskHandle_t painter = nullptr, helper = nullptr, decoder = nullptr;
inline void helper_task(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    paint_bands(bench[1]);
    xTaskNotifyGive(painter);
  }
}
inline void decoder_task(void *) {
  for (;;) {
    if (!decode_next()) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(40));
  }
}
#endif
inline bool paint(float dt) {
  if (lut_look != look) build_lut();
  if (!advance(dt)) return false;
  const Slot &a = slots[sa], &b = slots[sb < 0 ? sa : sb];
  const int kind = look == 2;
  shot.ya = a.y, shot.yb = b.y, shot.ca = a.c[kind], shot.cb = b.c[kind];
  shot.f = sb < 0 ? 0 : (uint32_t) (part * 256);
  shot.disc = std::min(disc_r[a.cam], disc_r[b.cam]) - 2;
  shot.mark = reel_cam == cam && npics > 1 ? std::max<float>(TX0, std::min<float>(TX1, time_x(play_minute()))) : -1;
  next_band = 0;
#ifdef ESP_PLATFORM
  xTaskNotifyGive(decoder);
  xTaskNotifyGive(helper);
  paint_bands(bench[0]);
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
#else
  paint_bands(bench[0]);
#endif
  return true;
}

// ---- pages: waiting, menu, list ------------------------------------------------------------------------------------
enum Page { PICTURE, MENU, LIST };
inline std::atomic<int> page{PICTURE};
inline std::atomic<bool> painting{false}, picture_up{false};
inline bool page_dirty = true;
inline uint32_t page_ms = 0, cam_ms = 0;
inline int list_top = 0;
static const int ROWS = 8, ROW_H = 50, LIST_Y = 54;

inline void page_text(int x, int y, const std::string &s, Font f, uint16_t c, Side side = LEFT) {
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  letters(x, y, s, f, [c](int i, int j, int a) { put(i, j, mix(get(i, j), c, a / 15.0f)); });
}
struct Row {
  const char *title;
  int n;
  const char *const *names;
  int *value;
};
static const char *LOOPS[2] = {"1 DAY", "2 DAYS"};
inline int loop_no = 0;    // days - 1, for the menu
inline const Row *menu_rows() {
  static const Row R[5] = {{"CAMERA", NCAM, CAM_NAMES, &cam}, {"SHOW", NLOOK, LOOK_NAMES, &look}, {"LOOP", 2, LOOPS, &loop_no},
                           {"SPEED", NPACE, PACES, &pace}, {"CHANGE CAMERA EVERY", NROT, ROTATES, &rotate_no}};
  return R;
}
inline Box menu_box(int row, int i) {
  const int n = menu_rows()[row].n, w = (W - 32 - 8 * (n - 1)) / n;
  return {16 + i * (w + 8), 32 + row * 91, w, 56};
}
inline void draw_menu() {
  fill(hex(0x060910));
  for (int r = 0; r < 5; r++) {
    const Row &row = menu_rows()[r];
    page_text(16, 25 + r * 91, row.title, SMALL, hex(0x98A2B4));
    for (int i = 0; i < row.n; i++) {
      const Box b = menu_box(r, i);
      const bool lit = *row.value == i;
      rect(b.x, b.y, b.w, b.h, lit ? hex(0x1D3F7A) : hex(0x131926));
      if (lit) rect(b.x, b.y, 4, b.h, hex(0xFFB547));
      const uint16_t c = lit ? hex(0xFFFFFF) : hex(0xC4CAD8);
      if (r == 0) {
        page_text(b.x + b.w / 2, b.y + 26, row.names[i], SMALL, c, MIDDLE);
        page_text(b.x + b.w / 2, b.y + 47, CAM_VIEWS[i], SMALL, hex(0x8E99AE), MIDDLE);
      } else {
        page_text(b.x + b.w / 2, b.y + 35, row.names[i], SMALL, c, MIDDLE);
      }
    }
  }
}
inline void draw_list() {
  fill(hex(0x060910));
  page_text(16, 34, "FLARES AND ERUPTIONS", MID, hex(0xFFFFFF));
  if (!nevents) {
    page_text(W / 2, 250, events_known ? "NONE IN 3 DAYS" : "NO DATA YET", MID, hex(0x98A2B4), MIDDLE);
    return;
  }
  for (int i = 0; i < ROWS && list_top + i < nevents; i++) {
    const Happening &e = events[list_top + i];
    const int y = LIST_Y + i * ROW_H;
    const bool in_loop = e.minute >= loop_first() && e.minute <= loop_last();
    rect(8, y, W - 16, ROW_H - 4, in_loop ? hex(0x131E34) : hex(0x0D121D));
    const uint16_t c = e.kind == 'E' ? hex(0xFFB547) : e.what[0] == 'X' ? hex(0xFF5A4A) : hex(0xFFFFFF);
    page_text(20, y + 30, weekday_of(e.minute) + " " + clock_of(e.minute), SMALL, hex(0xA8B2C4));
    page_text(164, y + 30, words_of(e), SMALL, c);
    if (e.kind == 'E') page_text(W - 20, y + 30, std::to_string(e.speed) + " KM/S", SMALL, hex(0xA8B2C4), RIGHT);
  }
  if (nevents > ROWS)
    page_text(W - 16, 473, std::to_string(list_top + 1) + "-" + std::to_string(std::min(nevents, list_top + ROWS)) + " OF " + std::to_string(nevents),
              SMALL, hex(0x98A2B4), RIGHT);
}
inline void draw_waiting() {
  fill(hex(0x02040C));
  const bool none = cam_status[cam] == "NO DATA";
  page_text(W / 2, 222, "SOLAR CORONA", BIG, hex(0xFFFFFF), MIDDLE);
  page_text(W / 2, 262, !rx_ms ? "WAITING FOR PC" : none ? "NO DATA" : "LOADING", MID, none ? hex(0xFF5A4A) : hex(0x98A2B4), MIDDLE);
  page_text(W / 2, 292, CAM_NAMES[cam], SMALL, hex(0x98A2B4), MIDDLE);
}
inline void open_page(Page p) {
  page = p, page_dirty = true, page_ms = esphome::millis();
  while (painting) nap();  // the painter stops before its next frame
}

// ---- touch ---------------------------------------------------------------------------------------------------------
inline void set_cam(int c) {
  if (c == cam) return;
  Lock lock;
  cam = c, loops = 0, cam_ms = esphome::millis();
  page_dirty = true;
  save();
}
inline void go_to(uint32_t m, float fade, float stay) {
  Lock lock;
  goal = m, goal_s = fade, rest_s = stay, rested = false;
}
inline void menu_tap(int x, int y) {
  page_ms = esphome::millis();
  for (int r = 0; r < 5; r++)
    for (int i = 0; i < menu_rows()[r].n; i++) {
      if (!menu_box(r, i).hit(x, y)) continue;
      page_dirty = true;
      if (r == 0) set_cam(i);
      else *menu_rows()[r].value = i;
      days = loop_no + 1;
      if (r == 4) cam_ms = esphome::millis();
      return save();
    }
  open_page(PICTURE);
}
inline void list_tap(int x, int y) {
  const int i = y >= LIST_Y ? list_top + (y - LIST_Y) / ROW_H : -1;
  if (i >= 0 && i < nevents && y < LIST_Y + ROWS * ROW_H && events[i].minute >= loop_first() && events[i].minute <= loop_last())
    go_to(events[i].minute, CUT_S, 1);
  open_page(PICTURE);
}
inline bool scrubbing = false;
inline void handle_touch() {
  if (page == PICTURE && picture_up && pressing() && px::touch.down_y >= TY0 - 14) {  // along the strip at the bottom
    const uint32_t m = time_at(px::touch.x);
    if (!scrubbing || m != goal) go_to(m, SCRUB_S, STAY_S);
    scrubbing = true;
    return;
  }
  if (scrubbing) {
    scrubbing = false, pending = NONE;
    return;
  }
  const Event e = poll();
  if (e == NONE) return;
  if (page == MENU) {
    if (e == TAP) menu_tap(event_x, event_y);
    else if (e != HOLD) open_page(PICTURE);
  } else if (page == LIST) {
    page_ms = esphome::millis(), page_dirty = true;
    if (e == SWIPE_UP && list_top + ROWS < nevents) list_top += ROWS;
    else if (e == SWIPE_DOWN && list_top) list_top = std::max(0, list_top - ROWS);
    else if (e == TAP) list_tap(event_x, event_y);
    else open_page(PICTURE);
  } else if (e == HOLD) {
    open_page(MENU);
  } else if (e == TAP) {
    look = (look + 1) % NLOOK;
    save();
  } else if (e == SWIPE_LEFT || e == SWIPE_RIGHT) {
    set_cam((cam + (e == SWIPE_LEFT ? 1 : NCAM - 1)) % NCAM);
  } else {
    list_top = 0;
    open_page(LIST);
  }
}

// ---- messages ------------------------------------------------------------------------------------------------------
inline void take_reel(std::string *f, int n) {
  if (n < 6) return;
  static Pic fresh[MAXP];          // static: too much for the main loop's stack
  for (Pic &p : fresh) p = Pic{};
  int k = 0;
  const uint32_t first = strtoul(f[4].c_str(), nullptr, 10);
  for (const char *c = f[5].c_str(); *c && k < MAXP;) {
    char *q;
    fresh[k].minute = first + strtoul(c, &q, 10);
    if (*q != ':') break;
    fresh[k++].tag = (uint16_t) strtoul(q + 1, &q, 16);
    c = *q == ',' ? q + 1 : q;
  }
  const int to_cam = atoi(f[2].c_str());
  static uint8_t *gone[MAXP];
  int ngone = 0;
  {
    Lock lock;
    if (to_cam == reel_cam)        // keep what is here, older versions too until the new one comes
      for (int i = 0; i < k; i++)
        for (int j = 0; j < npics; j++)
          if (pics[j].minute == fresh[i].minute && pics[j].data) {
            const uint16_t tag = fresh[i].tag;
            fresh[i] = pics[j];
            fresh[i].fresh = pics[j].fresh && pics[j].tag == tag;
            fresh[i].tag = tag;
            pics[j].data = nullptr;
          }
    for (int j = 0; j < npics; j++)
      if (pics[j].data) gone[ngone++] = pics[j].data;
    for (int i = 0; i < k; i++) pics[i] = fresh[i];
    for (int i = k; i < npics; i++) pics[i] = Pic{};
    npics = k;
    if (to_cam != reel_cam) nthings = 0;
    // another camera's loop comes in at the same time of day
    if (to_cam != reel_cam && at) goal = at, goal_s = CUT_S;
    reel_cam = to_cam, reel_id = atoi(f[1].c_str());
    static int gaps[MAXP];
    int m = 0;
    for (int i = 1; i < k; i++) gaps[m++] = pics[i].minute - pics[i - 1].minute;
    if (m) std::nth_element(gaps, gaps + m / 2, gaps + m), step_min = std::max(5, gaps[m / 2]);
  }
  for (int i = 0; i < ngone; i++) drop(gone[i]);
  strip_dirty = true;
}

struct Incoming {
  int cam = -1;
  uint32_t minute = 0, total = 0, got = 0;
  uint16_t tag = 0;
  uint8_t *data = nullptr;
};
inline Incoming in;
inline void take_jpg(std::string *f, int n, std::string_view body) {
  if (n < 6) return;
  const int c = atoi(f[1].c_str());
  const uint32_t minute = strtoul(f[2].c_str(), nullptr, 10), off = strtoul(f[4].c_str(), nullptr, 10),
                 total = strtoul(f[5].c_str(), nullptr, 10);
  const uint16_t tag = (uint16_t) strtoul(f[3].c_str(), nullptr, 16);
  if (off == 0) {
    if (in.data) heap_caps_free(in.data);
    in = Incoming{c, minute, total, 0, tag, nullptr};
    if (total > 100 && total < 90000) in.data = (uint8_t *) heap_caps_malloc(total + 4, MALLOC_CAP_SPIRAM);
  }
  if (!in.data || c != in.cam || minute != in.minute || tag != in.tag || off != in.got || total != in.total) return;
  for (size_t i = 0; i + 3 < body.size() && in.got < total; i += 4) {
    const uint32_t v = (uint32_t) (body[i] - 48) << 18 | (uint32_t) (body[i + 1] - 48) << 12 |
                       (uint32_t) (body[i + 2] - 48) << 6 | (uint32_t) (body[i + 3] - 48);
    in.data[in.got++] = v >> 16;
    if (in.got < total) in.data[in.got++] = v >> 8;
    if (in.got < total) in.data[in.got++] = v;
  }
  if (in.got < total) return;
  uint8_t *old = in.data;          // thrown away unless it has a place
  if (c == reel_cam && in.data[0] == 0xFF && in.data[1] == 0xD8) {
    Lock lock;
    for (int i = 0; i < npics; i++)
      if (pics[i].minute == minute && pics[i].tag == tag) {
        old = pics[i].data;
        pics[i].data = in.data, pics[i].len = total, pics[i].serial = ++serials, pics[i].fresh = true;
        break;
      }
  }
  in.data = nullptr;
  drop(old);
}

inline void update(std::string_view data) {
  std::string f[9];
  rx_ms = std::max<uint32_t>(1, esphome::millis());
  while (!data.empty()) {
    size_t end = data.find('\n');
    const std::string_view ln = data.substr(0, end);
    data = end == std::string_view::npos ? std::string_view() : data.substr(end + 1);
    const int n = split(std::string(ln), f, 9);
    if (f[0] == "jpg") return take_jpg(f, n, data);  // the rest of the message is the picture
    if (f[0] == "reel") {
      take_reel(f, n);
    } else if (f[0] == "clock" && n > 2) {
      clock_unix = strtoul(f[1].c_str(), nullptr, 10), zone_s = atoi(f[2].c_str()), clock_ms = esphome::millis();
      strip_dirty = true;
    } else if (f[0] == "cam" && n > 4) {
      const int i = atoi(f[1].c_str());
      if (i < 0 || i >= NCAM) continue;
      disc_r[i] = std::max(4, std::min(200, atoi(f[3].c_str())));
      cam_status[i] = f[4];
    } else if (f[0] == "obj" && n > 8) {
      if (nthings < MAXT)
        things[nthings++] = {atoi(f[1].c_str()), f[2], atoi(f[3].c_str()), atoi(f[4].c_str()), atoi(f[5].c_str()),
                             atoi(f[6].c_str()), atoi(f[7].c_str()), atoi(f[8].c_str())};
    } else if (f[0] == "objs") {   // a new list of them follows
      nthings = 0;
    } else if (f[0] == "xray" && n > 3) {
      for (int8_t &v : xray) v = -1;
      xray_first = strtoul(f[1].c_str(), nullptr, 10), xray_per = atoi(f[2].c_str());
      const char *c = f[3].c_str();
      for (int i = 0; i < NX && *c; i++) {
        char *q;
        xray[i] = (int8_t) std::max(-1L, std::min(99L, strtol(c, &q, 10)));
        c = *q == ',' ? q + 1 : q + strlen(q);
      }
      strip_dirty = true;
    } else if (f[0] == "ev" && n > 3) {
      if (ncoming >= MAXE || (f[2] != "F" && f[2] != "E") || (f[2] == "E" && n < 6) || f[3].empty()) continue;
      Happening &e = coming[ncoming++];
      e = {(uint32_t) strtoul(f[1].c_str(), nullptr, 10), f[2][0], "", 0, 0, 0};
      if (e.kind == 'F') e.what = f[3];
      else e.angle = atoi(f[3].c_str()) % 360, e.wide = atoi(f[4].c_str()), e.speed = atoi(f[5].c_str());
    } else if (f[0] == "evend") {
      for (int i = 0; i < ncoming; i++) events[i] = coming[i];
      nevents = ncoming, ncoming = 0, events_known = true;
      list_top = 0, strip_dirty = true;
    }
  }
  if (page != PICTURE || !picture_up) page_dirty = true;
}

inline std::string report() {
  std::string s = "c" + std::to_string(cam) + " d" + std::to_string(days) + " r" + std::to_string(reel_id) + " m" + std::to_string(room_kb) + " b";
  static const char *HEX = "0123456789abcdef";
  for (int i = 0; i < npics; i += 8) {
    int v = 0;
    for (int k = 0; k < 8 && i + k < npics; k++) v |= (pics[i + k].data && pics[i + k].fresh) << k;
    s += HEX[v >> 4], s += HEX[v & 15];
  }
  return s;
}

// ---- the loops -----------------------------------------------------------------------------------------------------
inline uint32_t frames = 0, paint_us = 0;
#ifdef ESP_PLATFORM
static const uint32_t FRAME_US = 33000;  // 30 frames a second at most
inline void paint_task(void *) {
  uint32_t last = esphome::micros(), rested_at = last;
  for (;;) {
    const uint32_t now = esphome::micros();
    if (page != PICTURE || now - last < FRAME_US) {
      vTaskDelay(1);
      rested_at = esphome::micros();
      if (page != PICTURE) last = rested_at;
      continue;
    }
    painting = true;
    if (page == PICTURE && paint(std::min(0.1f, (now - last) * 1e-6f))) {
      picture_up = true;
      frames++;
      paint_us = (paint_us * 7 + (esphome::micros() - now)) / 8;
    }
    painting = false;
    last = now;
    if (esphome::micros() - rested_at > 200000) vTaskDelay(1), rested_at = esphome::micros();
  }
}
#endif

inline void frame() {
  handle_touch();
  const uint32_t now = esphome::millis();
  if (page != PICTURE && now - page_ms > 60000) open_page(PICTURE);
  if (page != PICTURE || !picture_up) {
    if (page_dirty && !(page == PICTURE && picture_up)) {
      page_dirty = false;
      if (page == MENU) draw_menu();
      else if (page == LIST) draw_list();
      else draw_waiting();
#ifdef ESP_PLATFORM
      memset(prev, 0xA5, W * H * 2);  // the panel holds the picture, not the last page
      present();
#endif
    }
  } else {
    static uint32_t drawn_at = 0, drawn_ms = 0;
    static int drawn_look = -1, drawn_cam = -1, drawn_have = -1;
    const uint32_t m = shown_minute();
    const int have_ = loaded();
    if (strip_dirty || m != drawn_at || look != drawn_look || cam != drawn_cam || have_ != drawn_have || now - drawn_ms > 20000) {
      drawn_at = m, drawn_look = look, drawn_cam = cam, drawn_have = have_, drawn_ms = now;
      draw_lettering();
    }
    // by itself to the next camera, at the end of a loop and not while somebody is using it
    if (rotate_no && now - cam_ms > ROTATE_MS[rotate_no] && rested && !scrubbing && have_ == npics)
      set_cam((cam + 1) % NCAM);
  }
#ifndef ESP_PLATFORM
  for (int i = 0; i < 2; i++) decode_next();
  static uint32_t last = now;
  if (page == PICTURE && paint(std::min(0.1f, (now - last) * 1e-3f))) {
    if (!picture_up) picture_up = true, draw_lettering();
    frames++;
  }
  last = now;
#else
  static uint32_t rate_ms = 0, f0 = 0;
  if (now - rate_ms >= 20000) {
    ESP_LOGI("corona", "%s, %d of %d pictures: %.1f frames/s, %.1f ms each, decode %.1f ms, stood %.1f s, bad %u, internal free %u, PSRAM free %u KB",
             CAM_NAMES[cam], loaded(), npics, (frames - f0) * 1000.0f / (now - rate_ms), paint_us / 1000.0f, decode_us / 1000.0f, stood_s,
             (unsigned) bad_files, (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned) (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    rate_ms = now, f0 = frames, stood_s = 0;
  }
#endif
}

inline void init() {
  // Most-used first: whatever doesn't fit in internal RAM lands in PSRAM.
  for (Bench &b : bench) b.strip = (uint16_t *) fast_alloc(BAND * W * 2), b.level = (uint16_t *) fast_alloc(HALF * 2);
  lut = (uint16_t *) fast_alloc(4 * CELLS * 2);
  level_of = (uint16_t *) fast_alloc(264 * 2), gold = (uint16_t *) fast_alloc(4 * 128 * 2);
  cells = (uint16_t *) fast_alloc(H * 2);
  block = (uint8_t *) fast_alloc(W * 16 * 2);
  for (Slot &s : slots) {
    s.y = (uint8_t *) slow_alloc(W * H);
    for (uint8_t *&c : s.c) c = (uint8_t *) slow_alloc(HALF * HALF);
  }
  draft = (uint8_t *) slow_alloc(W * H), layer = (uint8_t *) slow_alloc(W * H);
  forget_lettering();
  for (int8_t &v : xray) v = -1;
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save v{};
  if (pref.load(&v) && v.magic == MAGIC)
    cam = v.cam % NCAM, look = v.look % NLOOK, days = v.days == 2 ? 2 : 1, pace = v.pace % NPACE, rotate_no = v.rotate_no % NROT;
  loop_no = days - 1;
  static const uint32_t COLOURS[NINK] = {0x000000, 0xFFFFFF, 0xB4BED0, 0xFFB547, 0xFF4A3A, 0x8CC4F4, 0xFFD890};
  for (int i = 0; i < NINK; i++) inks[i] = wide(hex(COLOURS[i]));
  build_lut();
  build_gold();
  cam_ms = esphome::millis();
#ifdef ESP_PLATFORM
  // The rest of PSRAM is for pictures, less what Wi-Fi, messages on their way and the decoder need.
  room_kb = std::max(600, std::min(4400, (int) (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024) - 700));
  mtx = xSemaphoreCreateMutex();
  // The helper first, as the painter calls it at once. It goes above the main loop, which shares its core: its bursts
  // are short and the picture waits for them. The decoder takes turns with the painter and the helper picks up the
  // strips left over; on the helper's core a picture took 200 ms instead of 65 and the loop had to stop for it.
  xTaskCreatePinnedToCore(helper_task, "corona2", 3072, nullptr, 2, &helper, 1);
  xTaskCreatePinnedToCore(decoder_task, "corona3", 6144, nullptr, 1, &decoder, 0);
  xTaskCreatePinnedToCore(paint_task, "corona", 5120, nullptr, 1, &painter, 0);
#endif
}

}  // namespace corona
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
