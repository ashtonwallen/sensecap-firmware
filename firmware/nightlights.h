// Night Lights: last night's Earth from orbit, the whole screen: city lights, moonlit cloud, fishing fleets.
//
// Fifty places. Each has the last seven good nights, NASA's latest map without cloud and the map of 2016, and they
// dissolve into each other: last night, the maps, then the week from its oldest night back to last night. After that
// the next place comes in from the north, as the satellite sees it. The PC (companion/sensecap/nightlights.py) picks
// the nights and grades them.
//
// Touch: tap = facts; swipe left/right = next/previous place; swipe up/down = a night later/earlier; drag along the
// bottom = blend through the week by hand; hold = menu (places by group; settings). Choices are kept across restarts.
//
// A picture is two bytes a pixel, not colors: electric light, then moonlight (cloud, land, sea). Blending pictures and
// darkening them behind the lettering is done on those, and two tables turn them into gold and blue, which are added up.
// So a dissolve between two nights moves through real brightness, and lights don't go grey halfway. About twelve pictures
// fit in PSRAM: nine for the place on the screen, the rest for the start of the next. The two cores paint strips of eight
// rows in internal RAM, straight to the panel.
//
// Messages to the set_nightlights action (fields split by tabs):
//   P groups                            places follow, a line each: group number, name. Groups: NAME#RRGGBB|...
//   L set place note size fact          the pictures of a place follow, oldest night first, maps last, a line each: code,
//                                       kind (0 night, 1 map, 2 old map), Unix time, short name, name (a map's date after |),
//                                       facts split by |, percent of the moon lit, waxing 0/1, its height in degrees
//   D set picture offset total          piece of a picture; the bytes follow after a newline, 3 to 4 characters (+48)
//   S now place note                    Unix time, and what is wrong with a place, if anything
// View text sensor: "v<place> n<place after it> k<boot> c<pictures that fit> g<pieces taken in> s<set>:<hex, a bit for
// each picture held>", the last part once for each of up to two sets. The PC waits for g before it sends on: with many
// pieces in line, the main loop would take them all in one go and miss touches.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "nightlights_font.h"
#include "esp_random.h"
#include "esphome/core/preferences.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#ifdef ESP_PLATFORM
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
// Compiled -O2 with the inner loops in IRAM, as inktank.h does: flash code runs through a cache the display shares.
#define NL_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define NL_HOT inline
#endif

namespace nightlights {
using namespace px;

// ---- memory and locks ---------------------------------------------------------------------------------------------
inline void *slow_alloc(size_t n) {
#ifdef ESP_PLATFORM
  void *p = heap_caps_aligned_alloc(64, n, MALLOC_CAP_SPIRAM);
#else
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
#endif
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {
#ifdef ESP_PLATFORM
  void *p = heap_caps_aligned_alloc(16, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (p) {
    memset(p, 0, n);
    return p;
  }
#endif
  return slow_alloc(n);
}
#ifdef ESP_PLATFORM
inline SemaphoreHandle_t data_mtx = nullptr;
struct Lock {  // the pictures' list, the choices and the words on screen
  Lock() { xSemaphoreTake(data_mtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(data_mtx); }
};
#else
struct Lock { Lock() {} };
#endif

// ---- choices --------------------------------------------------------------------------------------------------------
static const int MAX_PLACES = 64, MAX_GROUPS = 7;
struct Place {
  int group;
  std::string name;
};
inline Place places[MAX_PLACES];
inline int nplaces = 0, ngroups = 0;
inline std::string group_name[MAX_GROUPS];
inline int want = 0, after = -1;  // the place asked for, and the one to have ready after it
enum { T_OFF, T_LOOP, T_5, T_30 };
inline int tour = T_LOOP, scope = 0, speed = 1, maps = 1, brief = 0;
static const char *TOURS[4] = {"OFF", "1 LOOP", "5 MIN", "30 MIN"}, *SCOPES[2] = {"ALL", "SAME GROUP"};
static const char *SPEEDS[3] = {"SLOW", "NORMAL", "FAST"}, *MAPS[2] = {"OFF", "ON"}, *TEXTS[2] = {"ON", "BRIEF"};
static const float PACE[3] = {1.8f, 1.0f, 0.6f};
struct Save {
  uint32_t magic;
  uint8_t want, tour, scope, speed, maps, brief;
};
static const uint32_t MAGIC = 0x4E4C5431;  // NLT1
inline esphome::ESPPreferenceObject pref;
inline void save() {
  Save s{MAGIC, (uint8_t) want, (uint8_t) tour, (uint8_t) scope, (uint8_t) speed, (uint8_t) maps, (uint8_t) brief};
  pref.save(&s);
}
// The place `by` steps on. Through all places the step is a long one, so that a city is followed by a desert or a sea.
inline int place_after(int p, int by) {
  if (nplaces < 2 || p >= nplaces) return -1;
  if (scope) {
    for (int i = (p + by + nplaces) % nplaces; i != p; i = (i + by + nplaces) % nplaces)
      if (places[i].group == places[p].group) return i;
    return -1;
  }
  auto shared = [](int a, int b) {
    while (b) std::swap(a %= b, b);
    return a;
  };
  int step = std::max(1, nplaces * 38 / 100);
  while (shared(step, nplaces) > 1) step--;
  return (p + by * step + nplaces) % nplaces;
}

// ---- pictures ------------------------------------------------------------------------------------------------------
static const int BYTES = W * H * 2, MAX_SLOTS = 14, MAX_FRAMES = 9;
enum Kind { NIGHT, MAP, OLD_MAP };
struct Frame {
  uint32_t code = 0, t = 0;
  int kind = NIGHT, lit = 0, height = 0, slot = -1;
  bool waxing = false, ready = false;
  std::string brief_name, name, info;
};
struct Set {
  uint32_t seq = 0;  // 0: nothing here
  int place = -1, n = 0;
  std::string note, size, fact;
  Frame f[MAX_FRAMES];
  int newest() const {  // the newest night, or the map where there are no nights
    int i = 0;
    while (i + 1 < n && f[i + 1].kind == NIGHT) i++;
    return i;
  }
};
struct Slot {
  uint8_t *data = nullptr;
  int set = -1, frame = -1;  // whose; -1: free
};
inline Set sets[2];  // the one playing and the one to come
inline int cur = 0;
inline Slot slots[MAX_SLOTS];
inline int nslots = 0, on_a = -1, on_b = -1;  // on_a, on_b: slots being painted from
inline uint32_t boot_id = 0, now_base = 0, now_at = 0, rx_ms = 0, got_ms = 0;
inline std::string trouble;  // why the place asked for isn't here

inline uint32_t unix_now() { return now_base ? now_base + (esphome::millis() - now_at) / 1000 : 0; }
inline bool quiet() { return !rx_ms || esphome::millis() - rx_ms > 240000; }  // the PC has gone silent
inline void drop(Frame &f) {
  if (f.slot >= 0) slots[f.slot].set = slots[f.slot].frame = -1;
  f.slot = -1, f.ready = false;
}
// A slot for picture `i` of set `k`: its own, a free one, or for the place asked for one of the other set's.
inline int slot_for(int k, int i) {
  Frame &f = sets[k].f[i];
  if (f.slot < 0) {
    for (int s = 0; s < nslots && f.slot < 0; s++)
      if (slots[s].set < 0 && s != on_a && s != on_b) f.slot = s;
    Set &other = sets[1 - k];
    const int keep = other.newest();
    for (int j = other.n - 1; j >= 0 && f.slot < 0 && sets[k].place == want; j--) {
      const int s = other.f[j].slot;
      if (s < 0 || s == on_a || s == on_b || (k == cur && j == keep)) continue;
      drop(other.f[j]);
      f.slot = s;
    }
    if (f.slot < 0) return -1;
    slots[f.slot].set = k, slots[f.slot].frame = i;
  }
  f.ready = false;
  return f.slot;
}

// ---- from light and moonlight to color -----------------------------------------------------------------------------
// The two tables hold red, green and blue in ten bits each, so that a sum of both and the dither still fits; bit 8 of
// a channel then says that it has run over. nightlights.py has the same colors (GOLD, BLUE).
static const uint8_t GOLD[7][3] = {{0, 0, 0}, {51, 19, 3}, {140, 64, 11}, {224, 128, 36}, {255, 194, 92}, {255, 237, 184}, {255, 255, 247}};
static const uint8_t BLUE[7][3] = {{2, 3, 8}, {8, 12, 27}, {22, 32, 57}, {48, 66, 102}, {92, 115, 153}, {153, 176, 207}, {217, 232, 247}};
inline uint32_t *gold = nullptr, *blue = nullptr;
inline void make_table(uint32_t *to, const uint8_t stops[7][3]) {
  for (int i = 0; i < 256; i++) {
    const float at = i * 6 / 255.0f;
    const int k = std::min(5, (int) at);
    uint32_t v = 0;
    for (int c = 0; c < 3; c++) v = v << 10 | (uint32_t) (stops[k][c] + (stops[k + 1][c] - stops[k][c]) * (at - k) + 0.5f);
    to[i] = v;
  }
}
static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
inline uint32_t dither[4][4];
inline uint16_t swap16(uint16_t c) { return (uint16_t) (c >> 8 | c << 8); }

__attribute__((always_inline)) inline uint32_t pixel(uint32_t s) {  // as the panel takes it, high byte first
  const uint32_t over = s >> 8 & 0x00100401u;
  s |= (over << 8) - over;
  const uint32_t c = (s >> 12 & 0xF800) | (s >> 7 & 0x07E0) | (s >> 3 & 0x001F);
  return (c >> 8 | c << 8) & 0xFFFF;
}
static const uint32_t EVEN = 0x00FF00FFu;
// `words` pairs of pixels: picture a times wa plus picture b times wb, of 256. Two pixels' light are blended in one
// multiplication, and their moonlight in another.
NL_HOT void blend(const uint32_t *a, const uint32_t *b, uint32_t *out, int words, uint32_t wa, uint32_t wb, const uint32_t *d, uint32_t glow) {
  const uint32_t *g = gold, *m = blue;
  for (int i = 0; i < words; i++) {
    const uint32_t p = a[i], q = b[i];
    const uint32_t l = ((p & EVEN) * wa + (q & EVEN) * wb) >> 8 & EVEN, c = ((p >> 8 & EVEN) * wa + (q >> 8 & EVEN) * wb) >> 8 & EVEN;
    const uint32_t *e = d + (i & 1) * 2;
    out[i] = pixel(g[l & 255] + m[c & 255] + e[0] + glow) | pixel(g[l >> 16] + m[c >> 16] + e[1] + glow) << 16;
  }
}
NL_HOT void single(const uint32_t *a, uint32_t *out, int words, uint32_t w, const uint32_t *d) {
  const uint32_t *g = gold, *m = blue;
  for (int i = 0; i < words; i++) {
    const uint32_t p = a[i], l = (p & EVEN) * w >> 8 & EVEN, c = (p >> 8 & EVEN) * w >> 8 & EVEN;
    const uint32_t *e = d + (i & 1) * 2;
    out[i] = pixel(g[l & 255] + m[c & 255] + e[0]) | pixel(g[l >> 16] + m[c >> 16] + e[1]) << 16;
  }
}

// ---- lettering over the picture ------------------------------------------------------------------------------------
// A byte a pixel: color number << 4 | strength. Only rows with something on them are looked at.
inline uint8_t *overlay = nullptr;
inline bool row_used[H];
enum Ink { I_BLACK, I_WHITE, I_SOFT, I_DIM, I_AMBER, I_MOON, I_BOX, I_ON, I_GROUP, N_INKS = I_GROUP + MAX_GROUPS };
static const uint32_t INK_RGB[I_GROUP] = {0x000000, 0xFFFFFF, 0xC9D4E4, 0x8393AC, 0xFFC46B, 0xF1F4FA, 0x1B2A44, 0x3D5D8C};
inline uint32_t inks[16];
inline uint32_t wide(uint16_t c) { return (c | (uint32_t) c << 16) & 0x07E0F81Fu; }
__attribute__((always_inline)) inline uint16_t over(uint16_t px_, uint32_t c, uint32_t a) {  // a of 32
  const uint32_t p = (px_ >> 8 | px_ << 8) & 0xFFFF, m = (((p | p << 16) & 0x07E0F81Fu) * (32 - a) + c * a) >> 5 & 0x07E0F81Fu;
  const uint32_t o = (m | m >> 16) & 0xFFFF;
  return (uint16_t) (o >> 8 | o << 8);
}
NL_HOT void letter_row(uint16_t *out, const uint8_t *r) {
  const uint32_t *q = (const uint32_t *) r;
  for (int x = 0; x < W; x += 4, q++) {
    if (!*q) continue;
    for (int k = x; k < x + 4; k++)
      if (const int v = r[k]) out[k] = over(out[k], inks[v >> 4], ((v & 15) * 34 + 8) >> 4);
  }
}
inline void ov_put(int x, int y, int ink, int a) {
  if (y < 0 || y >= H || x < 0 || x >= W || a <= 0) return;
  uint8_t &r = overlay[y * W + x];
  const int was = r >> 4;
  row_used[y] = true;
  if (ink == I_BLACK) {  // the dark edge round letters never covers anything else
    if (was == I_BLACK && a > (r & 15)) r = a;
  } else if (was == I_BLACK || a >= (was == I_BOX || was == I_ON ? 6 : r & 15)) {
    r = ink << 4 | a;
  }
}
inline void ov_clear(int y0, int y1) {
  memset(overlay + y0 * W, 0, (y1 - y0) * W);
  memset(row_used + y0, 0, y1 - y0);
}
struct Box { int x, y, w, h; };
inline bool within(const Box &b, int x, int y) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; }
inline void ov_rect(const Box &b, int ink, int a) {
  for (int y = b.y; y < b.y + b.h; y++) memset(overlay + y * W + b.x, ink << 4 | a, b.w), row_used[y] = true;
}

enum Font { BIG, MID, SMALL, TINY };
static const Glyph *const GLYPHS[4] = {NL_FONT_BIG, NL_FONT_MID, NL_FONT_SMALL, NL_FONT_TINY};
static const uint8_t *const BITS[4] = {NL_BITS_BIG, NL_BITS_MID, NL_BITS_SMALL, NL_BITS_TINY};
inline const Glyph &glyph_of(char c, Font f) {
  const char *p = c ? strchr(NL_CHARS, c) : nullptr;
  int i = p ? (int) (p - NL_CHARS) : 0;
  if (i >= NL_CAPS && f != SMALL) i = (int) (strchr(NL_CHARS, c - 32) - NL_CHARS);
  return GLYPHS[f][i];
}
inline int width(const std::string &s, Font f) {
  int w = 0;
  for (char c : s) w += glyph_of(c, f).step;
  return w;
}
template <class F> inline void letters(int x, int y, const std::string &s, Font f, F &&put) {
  for (char c : s) {
    const Glyph &g = glyph_of(c, f);
    const uint8_t *b = BITS[f] + g.at;
    for (int j = 0; j < g.h; j++, b += (g.w + 1) / 2)
      for (int i = 0; i < g.w; i++) {
        int a = i & 1 ? b[i / 2] & 15 : b[i / 2] >> 4;
        if (a) put(x + g.x + i, y + g.y + j, a);
      }
    x += g.step;
  }
}
enum Side { LEFT, RIGHT, MIDDLE };
inline int across(int x, const std::string &s, Font f, Side side) {
  return side == LEFT ? x : side == RIGHT ? x - width(s, f) : x - width(s, f) / 2;
}
inline void plain(int x, int y, const std::string &s, Font f, int ink, Side side = LEFT) {  // on a box
  letters(across(x, s, f, side), y, s, f, [ink](int i, int j, int a) { ov_put(i, j, ink, a); });
}
inline void say(int x, int y, const std::string &s, Font f, int ink, Side side = LEFT) {  // y: the line letters stand on
  // A soft dark edge round each letter, so that it holds over white cloud and city centers.
  letters(across(x, s, f, side), y, s, f, [](int i, int j, int a) {
    if (a < 6) return;
    for (int dy = -2; dy <= 2; dy++)
      for (int dx = -2; dx <= 2; dx++) ov_put(i + dx, j + dy, I_BLACK, abs(dx) + abs(dy) < 2 ? 9 : abs(dx) + abs(dy) < 4 ? 4 : 0);
  });
  plain(x, y, s, f, ink, side);
}

// ---- painting -------------------------------------------------------------------------------------------------------
static const int ROWS = 8;  // painted and sent to the panel at a time
struct Job {
  const uint8_t *a = nullptr, *b = nullptr;  // pictures; b null: a alone; both null: black
  int f = 0;                                 // how much of b, of 256
  bool sweep = false;
  float front = 0;  // the edge between them when b comes in from the north
};
inline Job job;
inline uint16_t *strip[2] = {nullptr, nullptr};
inline uint8_t shade[H];  // how bright the picture is on a row, 255 = as it is
inline std::atomic<int> next_strip{0};
inline int last_strip = 0;
inline const uint8_t *black_row = nullptr;

// The satellite comes down from the north, a little west of south, and looks left and right: a slanted line.
static const float SLANT = 0.2f, SOFT = 90;
inline void paint_row(int y, uint16_t *out) {
  const Job &j = job;
  const uint32_t w = shade[y] + (shade[y] >> 7);
  const uint32_t *d = dither[y & 3], *a = (const uint32_t *) (j.a ? j.a + y * W * 2 : black_row);
  uint32_t *to = (uint32_t *) out;
  if (!j.b) {
    single(a, to, W / 2, w, d);
  } else if (!j.sweep) {
    const uint32_t wb = w * j.f >> 8;
    blend(a, (const uint32_t *) (j.b + y * W * 2), to, W / 2, w - wb, wb, d, 0);
  } else {
    const uint32_t *b = (const uint32_t *) (j.b + y * W * 2);
    for (int x = 0; x < W; x += 16) {
      const float f = std::max(0.0f, std::min(1.0f, (j.front - y + x * SLANT) / SOFT));
      const int k = x / 2;
      if (f <= 0) {
        single(a + k, to + k, 8, w, d);
      } else if (f >= 1) {
        single(b + k, to + k, 8, w, d);
      } else {
        const uint32_t wb = (uint32_t) (w * f), g = (uint32_t) ((1 - fabsf(2 * f - 1)) * 10);
        blend(a + k, b + k, to + k, 8, w - wb, wb, d, (g / 2) << 20 | (g * 3 / 4) << 10 | g);  // with a faint light on the edge
      }
    }
  }
  if (row_used[y]) letter_row(out, overlay + y * W);
}
inline void paint_strips(int core) {
  for (int k; (k = next_strip.fetch_add(1)) < last_strip;) {
    const int y = k * ROWS;
    for (int i = 0; i < ROWS; i++) paint_row(y + i, strip[core] + i * W);
#ifdef ESP_PLATFORM
    panel->draw_pixels_at(0, y, W, ROWS, (const uint8_t *) strip[core], esphome::display::COLOR_BITNESS_565, true);
#else
    for (int i = 0; i < W * ROWS; i++) buf[y * W + i] = swap16(strip[core][i]);
#endif
  }
}
#ifdef ESP_PLATFORM
inline TaskHandle_t player = nullptr, helper = nullptr;
inline void helper_task(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    paint_strips(1);
    xTaskNotifyGive(player);
  }
}
#endif
inline void paint(int y0, int y1) {
  next_strip = y0 / ROWS, last_strip = (y1 + ROWS - 1) / ROWS;
#ifdef ESP_PLATFORM
  xTaskNotifyGive(helper);
  paint_strips(0);
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
#else
  paint_strips(0);
#endif
}

// ---- playing ------------------------------------------------------------------------------------------------------
enum Mode { EMPTY, STAY, DISSOLVE, SWEEP };
inline Mode mode = EMPTY;
inline int at = 0, to = 0;  // pictures of sets[cur]; during a sweep `to` is one of the other set
inline uint32_t since = 0, lasts = 0;      // start and length of what is going on
inline uint32_t place_since = 0;           // when this place came
inline bool round_done = false;            // the week has been shown once
inline bool menu = false, card = false, scrubbing = false;
inline int scrub_x = 0;
inline uint32_t card_ms = 0, menu_ms = 0, text_ms = 0;  // text_ms: of the last thing worth reading, for brief lettering
inline bool words_dirty = true, redraw = true;
inline int step_by = 0;  // nights to go, from a swipe
inline uint32_t frames = 0, moving_frames = 0, moving_ms = 0, paint_us = 0;

inline bool waiting() { return mode == EMPTY || want != sets[cur].place; }
inline const Frame &shown() {  // what the words are about
  return mode == SWEEP && job.front > H * 0.6f ? sets[1 - cur].f[to] : mode == DISSOLVE && job.f >= 128 ? sets[cur].f[to] : sets[cur].f[at];
}
inline const Set &shown_set() { return mode == SWEEP && job.front > H * 0.6f ? sets[1 - cur] : sets[cur]; }
inline uint32_t stay_for(const Set &s, int i) {
  const float ms = i == s.newest() ? (round_done ? 3000 : 5000) : s.f[i].kind == NIGHT ? 1400 : 2800;
  return (uint32_t) (ms * PACE[speed]);
}
inline int first_ready(const Set &s) {
  const int from = s.newest();
  for (int k = 0; k < s.n; k++)
    if (s.f[(from + k) % s.n].ready) return (from + k) % s.n;
  return -1;
}
// The picture after `i` in the loop, or -1 to wait for one that is still coming.
inline int next_in_loop(const Set &s, int i) {
  const uint32_t now = esphome::millis();
  const bool coming = now - got_ms < 8000 || now - place_since < 15000;
  for (int k = 1; k < s.n; k++) {
    const int j = (i + k) % s.n;
    if (s.f[j].kind != NIGHT && !maps && s.f[s.newest()].kind == NIGHT) continue;
    if (s.f[j].ready) return j;
    if (coming) return -1;
  }
  return -1;
}
inline void go(Mode m, int target, uint32_t ms) { mode = m, to = target, since = esphome::millis(), lasts = std::max<uint32_t>(1, ms); }
inline void choose(int place) {
  if (place < 0 || place >= nplaces) return;
  want = place, after = place_after(want, 1);
  card = false, trouble.clear();
  text_ms = esphome::millis(), words_dirty = true;
  save();
}
inline bool tour_due() {
  static const uint32_t MS[4] = {0, 0, 300000, 1800000};
  return tour != T_OFF && after >= 0 && round_done && esphome::millis() - place_since >= MS[tour];
}

// ---- words on the picture -----------------------------------------------------------------------------------------
static const int X0 = 18, X1 = 462, NAME_Y = 396, LINE_Y = 425, BAR_Y = 442, TICK_Y = 466, SCRUB_Y = 432, CARD_Y = 150;
inline std::string age_text(uint32_t s) {
  if (s < 36 * 3600) return std::to_string(std::max<uint32_t>(1, (s + 1800) / 3600)) + " HOURS AGO";
  return std::to_string((s + 43200) / 86400) + " DAYS AGO";
}
// The moon as it stood: lit from the right while it grows (as seen from the north), the dark part faint.
inline void draw_moon(float cx, float cy, float r, int lit, bool waxing) {
  const float edge = 1 - lit * 0.02f;
  for (int y = (int) (cy - r - 1); y <= cy + r + 1; y++)
    for (int x = (int) (cx - r - 1); x <= cx + r + 1; x++) {
      int in = 0, bright = 0;
      for (int k = 0; k < 16; k++) {
        const float u = (x + (k % 4) * 0.25f - 0.375f - cx) / r, v = (y + (k / 4) * 0.25f - 0.375f - cy) / r, h = 1 - v * v;
        if (h < u * u) continue;
        in++;
        bright += (waxing ? u : -u) > edge * sqrtf(h);
      }
      if (!in) continue;
      if (bright) ov_put(x, y, I_MOON, std::min(15, bright));
      if (bright < 8) ov_put(x, y, I_DIM, in * 6 / 16);
    }
}
inline void wrap(const std::string &text, std::string *lines, int &n, int most) {
  std::string line, word;
  for (size_t i = 0; i <= text.size() && n < most; i++) {
    if (i < text.size() && text[i] != ' ') {
      word += text[i];
      continue;
    }
    if (!line.empty() && width(line + " " + word, SMALL) > X1 - X0) lines[n++] = line, line.clear();
    line += (line.empty() ? "" : " ") + word, word.clear();
  }
  if (n < most && !line.empty()) lines[n++] = line;
}
inline Box tick_box(const Set &s, int i) {
  const int w = (X1 - X0 + 6) / std::max(1, s.n);
  return {X0 + i * w, BAR_Y, w - 6, 4};
}
inline bool text_on() { return !brief || card || scrubbing || waiting() || esphome::millis() - text_ms < 7000; }

inline void draw_menu();
// Draws what has changed; true when the whole picture has to be painted again.
inline bool draw_words() {
  static std::string was_low, was_card, was_top;
  static bool was_menu = false;
  if (menu) {
    ov_clear(0, H);
    memset(shade, 46, H);
    draw_menu();
    was_menu = true;
    return true;
  }
  if (was_menu) was_low = was_card = was_top = "?", was_menu = false, ov_clear(0, H);
  const Set &s = shown_set();
  const bool none = mode == EMPTY, other = waiting() && mode != SWEEP, text = text_on();
  // The top line says only what is wrong.
  const std::string note = quiet() && rx_ms ? "NO PC" : !s.note.empty() && !none ? s.note : "";
  // The bottom: the place, the night, its moon; and the week.
  const std::string name = want < nplaces && (other || none) ? places[want].name : none ? "NIGHT LIGHTS" : places[s.place].name;
  std::string line, age, moon;
  int lit = -1, held = 0;
  const Frame *f = none ? nullptr : &shown();
  if (none || other) {
    line = !rx_ms ? "WAITING FOR PC" : trouble.empty() ? "LOADING" : trouble;
  } else {
    const size_t bar = std::min(f->name.find('|'), f->name.size());  // a map has its date after this
    line = f->name.substr(0, bar), age = bar < f->name.size() ? f->name.substr(bar + 1) : "";
    if (f->kind == NIGHT) {
      const uint32_t now = unix_now();
      if (now > f->t) age = age_text(now - f->t);
      moon = f->height > 0 ? "MOON " + std::to_string(f->lit) + "%" : "NO MOON", lit = f->height > 0 ? f->lit : 0;
    }
    for (int i = 0; i < s.n; i++) held |= s.f[i].ready << i;
  }
  const std::string low = !text ? "" : name + '|' + line + '|' + age + '|' + moon + '|' + std::to_string(held) + '|' + (f ? f->brief_name : "") + (other ? "o" : "");
  const std::string facts = card && f && !other ? s.fact + '|' + f->info + '|' + s.size : "";
  bool changed = false;
  if (note != was_top) {
    was_top = note, changed = true;
    ov_clear(0, 48);
    say(X1, 32, note, SMALL, I_AMBER, RIGHT);
  }
  if (low != was_low) {
    was_low = low, changed = true;
    ov_clear(NAME_Y - 38, H);
    if (text) {
      say(X0 - 1, NAME_Y, name, width(name, BIG) > X1 - X0 ? MID : BIG, I_WHITE);
      say(X0, LINE_Y, line, MID, none || other ? I_AMBER : I_WHITE);
      if (!age.empty()) say(X0 + width(line, MID) + 12, LINE_Y, age, SMALL, I_SOFT);
      if (!moon.empty()) {
        draw_moon(X1 - 11, LINE_Y - 7, 11, lit, f->waxing);
        say(X1 - 30, LINE_Y, moon, SMALL, I_SOFT, RIGHT);
      }
      for (int i = 0; !none && !other && i < s.n; i++) {
        const Box b = tick_box(s, i);
        const bool on = &s.f[i] == f;
        ov_rect(b, on ? I_SOFT : I_DIM, on ? 7 : s.f[i].ready ? 7 : 2);
        say(b.x + b.w / 2, TICK_Y, s.f[i].brief_name, TINY, on ? I_WHITE : s.f[i].ready ? I_SOFT : I_DIM, MIDDLE);
      }
    }
  }
  static int card_top = H;
  if (facts != was_card) {
    was_card = facts, changed = true;
    ov_clear(CARD_Y, NAME_Y - 38);
    card_top = H;
    if (!facts.empty()) {
      std::string lines[8];
      int n = 0, bold = 0;
      wrap(s.fact, lines, n, 4), bold = n;
      for (size_t a = 0; a <= f->info.size() && n < 7;) {
        const size_t b = std::min(f->info.find('|', a), f->info.size());
        lines[n++] = f->info.substr(a, b - a), a = b + 1;
      }
      lines[n++] = s.size;
      card_top = NAME_Y - 46 - (n - 1) * 24 - 8;
      for (int i = 0; i < n; i++) say(X0, card_top + i * 24 + (i >= bold ? 8 : 0), lines[i], SMALL, i < bold ? I_WHITE : I_SOFT);
    }
  }
  if (changed) {  // darker behind lettering, and while another place is on its way, so that nobody takes this one for it
    const float all = other && !none ? 0.4f : 1, from = text ? std::min(NAME_Y - 80, card_top - 70) : H, full = std::min(NAME_Y - 10, card_top + 10);
    for (int y = 0; y < H; y++) {
      const float t = std::max(0.0f, std::min(1.0f, (y - from) / (full - from)));
      shade[y] = (uint8_t) (255 * all * (1 - 0.5f * t * t * (3 - 2 * t)));
    }
  }
  return changed;
}
// The running mark under the night on the screen: it fills while the night stays. True when it has moved.
inline bool draw_mark() {
  static int was = -1;
  const Set &s = shown_set();
  if (menu || mode == EMPTY || !text_on() || waiting()) return false;
  const Frame &f = shown();
  const int i = (int) (&f - s.f);
  const Box b = tick_box(s, i);
  const float t = (esphome::millis() - since) / (float) lasts;
  const int w = mode == STAY ? (int) (b.w * std::min(1.0f, std::max(0.0f, t))) : mode == DISSOLVE && job.f < 128 ? b.w : 0, now = i * 1000 + w;
  if (now == was) return false;
  was = now;
  for (int y = b.y; y < b.y + b.h; y++) {
    memset(overlay + y * W + b.x, I_SOFT << 4 | 7, b.w);
    memset(overlay + y * W + b.x, I_WHITE << 4 | 15, w);
  }
  return true;
}

// ---- menu ---------------------------------------------------------------------------------------------------------
enum { GROUPS = -1, SETTINGS = -2 };
inline int page = GROUPS;  // or the number of the group whose places are listed
static const int NSET = 5;
struct Setting { const char *name; const char **values; int n; int *value; };
inline Setting OPTIONS[NSET] = {{"NEXT PLACE", TOURS, 4, &tour}, {"PLACES", SCOPES, 2, &scope}, {"SPEED", SPEEDS, 3, &speed},
                                {"MAPS IN THE LOOP", MAPS, 2, &maps}, {"TEXT", TEXTS, 2, &brief}};
inline Box row_box(int i) { return {12, 10 + i * 58, 456, 52}; }
static const Box BACK_BOX = {12, 10, 110, 44};
inline Box place_box(int i) { return {12 + i % 2 * 231, 64 + i / 2 * 58, 225, 52}; }
inline Box value_box(int row, int i) {
  const int n = OPTIONS[row].n, w = (456 - (n - 1) * 6) / n;
  return {12 + i * (w + 6), 88 + row * 80, w, 46};
}
inline int place_in(int group, int k) {  // the k-th place of a group, or -1
  for (int i = 0; i < nplaces; i++)
    if (places[i].group == group && k-- == 0) return i;
  return -1;
}
inline void menu_box(const Box &b, bool on, int mark) {
  ov_rect(b, on ? I_ON : I_BOX, 14);
  if (mark) ov_rect({b.x, b.y, 4, b.h}, mark, 15);
}
inline void draw_menu() {
  if (page == GROUPS) {
    for (int g = 0; g < ngroups; g++) {
      const Box b = row_box(g);
      int n = 0;
      while (place_in(g, n) >= 0) n++;
      menu_box(b, want < nplaces && places[want].group == g, I_GROUP + g);
      plain(b.x + 18, b.y + 34, group_name[g], MID, I_WHITE);
      plain(b.x + b.w - 16, b.y + 33, std::to_string(n), SMALL, I_SOFT, RIGHT);
    }
    if (!ngroups) plain(W / 2, 220, "WAITING FOR PC", SMALL, I_SOFT, MIDDLE);
    const Box b = row_box(MAX_GROUPS);
    menu_box(b, false, 0);
    plain(b.x + 18, b.y + 34, "SETTINGS", MID, I_WHITE);
    return;
  }
  menu_box(BACK_BOX, false, 0);
  plain(BACK_BOX.x + BACK_BOX.w / 2, BACK_BOX.y + 28, "BACK", SMALL, I_WHITE, MIDDLE);
  plain(140, 40, page == SETTINGS ? "SETTINGS" : group_name[page], MID, I_WHITE);
  if (page == SETTINGS) {
    for (int r = 0; r < NSET; r++) {
      plain(14, value_box(r, 0).y - 8, OPTIONS[r].name, TINY, I_SOFT);
      for (int i = 0; i < OPTIONS[r].n; i++) {
        const Box b = value_box(r, i);
        const bool on = *OPTIONS[r].value == i;
        menu_box(b, on, on ? I_AMBER : 0);
        plain(b.x + b.w / 2, b.y + 29, OPTIONS[r].values[i], SMALL, on ? I_WHITE : I_SOFT, MIDDLE);
      }
    }
    return;
  }
  for (int k = 0, i; (i = place_in(page, k)) >= 0 && k < 14; k++) {
    const Box b = place_box(k);
    menu_box(b, i == want, I_GROUP + page);
    plain(b.x + 16, b.y + 32, places[i].name, SMALL, I_WHITE);
  }
}

// ---- one step of the show -----------------------------------------------------------------------------------------------
// Paints what is due; returns how long to wait, in milliseconds.
inline int step() {
  const uint32_t now = esphome::millis();
  bool moving = false;
  int y0 = 0, y1 = 0;
  {
    Lock lock;
    Set &s = sets[cur], &o = sets[1 - cur];
    // Where to go next.
    if (mode == EMPTY) {
      for (int k = 0; k < 2; k++) {
        const int i = sets[k].seq && sets[k].place == want ? first_ready(sets[k]) : -1;
        if (i < 0) continue;
        cur = k, at = i, place_since = now, round_done = false;
        go(STAY, i, stay_for(sets[k], i));
        text_ms = now, words_dirty = redraw = true;
        break;
      }
    } else if (menu) {
      since = now - std::min(now - since, lasts / 2);  // the show waits behind the menu
    } else if (mode == STAY) {
      const int i = o.seq && o.place == want && want != s.place ? first_ready(o) : -1;
      if (i >= 0) {
        go(SWEEP, i, 2400);
      } else if (scrubbing) {
        // follows the finger, below
      } else if (step_by) {
        for (int j = at + step_by; j >= 0 && j < s.n; j += step_by)
          if (s.f[j].ready) {
            go(DISSOLVE, j, 500);
            break;
          }
        text_ms = now, step_by = 0;
      } else if (now - since >= lasts && !card && want == s.place) {
        if (at == s.newest() && tour_due() && o.seq && o.place == after && o.f[o.newest()].ready) {
          choose(after);
        } else {
          const int j = next_in_loop(s, at);
          if (j >= 0) go(DISSOLVE, j, (uint32_t) (1600 * PACE[speed]));
        }
      }
    } else if (now - since >= lasts) {  // a dissolve or a sweep has arrived
      if (mode == SWEEP) cur = 1 - cur, place_since = now, round_done = false, text_ms = now;
      at = to;
      if (mode == DISSOLVE && at == sets[cur].newest()) round_done = true;
      const bool by_hand = mode == DISSOLVE && lasts == 500;
      go(STAY, at, by_hand ? 20000 : stay_for(sets[cur], at));
      redraw = true;
    }
    // What is on the screen now.
    const Set &p = sets[cur];
    job.b = nullptr, job.sweep = false, job.f = 0, on_b = -1;
    if (mode == EMPTY) {
      job.a = nullptr, on_a = -1;
    } else if (scrubbing && mode == STAY) {
      const float pos = std::max(0.0f, std::min(p.n - 1.0f, (scrub_x - X0) / (float) (X1 - X0) * p.n - 0.5f));
      int lo = (int) pos, hi = std::min(p.n - 1, lo + 1);
      while (lo > 0 && !p.f[lo].ready) lo--;
      while (hi < p.n - 1 && !p.f[hi].ready) hi++;
      if (!p.f[lo].ready) lo = hi;
      if (!p.f[hi].ready) hi = lo;
      const float u = std::max(0.0f, std::min(1.0f, (pos - (int) pos - 0.2f) / 0.6f));
      const int mix = (int) (256 * u * u * (3 - 2 * u));
      if (p.f[lo].ready) {
        const int a = mix >= 128 ? hi : lo, b = mix >= 128 ? lo : hi;
        static int was = -1;
        redraw |= was != lo * 1000 + mix, was = lo * 1000 + mix;
        at = a, on_a = p.f[a].slot, job.a = slots[on_a].data;
        if (a != b && mix && mix < 256) on_b = p.f[b].slot, job.b = slots[on_b].data, job.f = mix >= 128 ? 256 - mix : mix;
        since = now, lasts = 20000, text_ms = now;
      }
      moving = true;
    } else {
      on_a = p.f[at].slot, job.a = on_a < 0 ? nullptr : slots[on_a].data;
      if (mode != STAY) {
        const float u = std::min(1.0f, (now - since) / (float) lasts);
        on_b = (mode == SWEEP ? sets[1 - cur] : p).f[to].slot;
        job.b = on_b < 0 ? nullptr : slots[on_b].data;
        if (mode == SWEEP) job.sweep = true, job.front = -W * SLANT + u * (H + W * SLANT + SOFT);
        else job.f = (int) (256 * u * u * (3 - 2 * u));
        moving = redraw = true;
      }
    }
    // A different night has different words; halfway through is the moment.
    static const Frame *was = nullptr;
    static uint32_t age_ms = 0;
    static bool was_text = true;
    const Frame *is = mode == EMPTY ? nullptr : &shown();
    if (is != was || now - age_ms > 20000 || text_on() != was_text) was = is, age_ms = now, was_text = text_on(), words_dirty = true;
    if (words_dirty) words_dirty = false, redraw |= draw_words();
    if (draw_mark()) y0 = BAR_Y, y1 = BAR_Y + 4;
    if (redraw) redraw = false, y0 = 0, y1 = H;
  }
  static uint32_t last_moving = 0;
  if (moving && last_moving && y1 == H) moving_ms += now - last_moving, moving_frames++;
  last_moving = moving ? now : 0;
  if (y1 > y0) {
    const uint32_t t0 = esphome::micros();
    paint(y0, y1);
    if (y1 == H) paint_us = (paint_us * 7 + (esphome::micros() - t0)) / 8, frames++;
  }
  return moving ? 33 : 50;
}

// ---- touch -----------------------------------------------------------------------------------------------------------
inline void open_menu(bool open) {
  menu = open, menu_ms = esphome::millis(), page = GROUPS;
  words_dirty = true;
}
inline void menu_tap(int x, int y) {
  menu_ms = esphome::millis(), words_dirty = true;
  if (page == GROUPS) {
    for (int g = 0; g < ngroups; g++)
      if (within(row_box(g), x, y)) page = g;
    if (within(row_box(MAX_GROUPS), x, y)) page = SETTINGS;
    return;
  }
  if (within(BACK_BOX, x, y)) {
    page = GROUPS;
  } else if (page == SETTINGS) {
    for (int r = 0; r < NSET; r++)
      for (int i = 0; i < OPTIONS[r].n; i++)
        if (within(value_box(r, i), x, y)) {
          *OPTIONS[r].value = i;
          after = place_after(want, 1);
          save();
        }
  } else {
    for (int k = 0, i; (i = place_in(page, k)) >= 0 && k < 14; k++)
      if (within(place_box(k), x, y)) {
        choose(i);
        open_menu(false);
        return;
      }
  }
}
inline void handle_touch() {
  if (!menu && pressing() && px::touch.down_y >= SCRUB_Y && mode != EMPTY && !waiting()) {
    Lock lock;
    scrub_x = px::touch.x;
    if (!scrubbing) scrubbing = words_dirty = true, card = false;
    return;
  }
  const Event e = poll();
  if (scrubbing) {
    scrubbing = false;
    redraw = true;
    return;
  }
  if (e == NONE) return;
  Lock lock;
  text_ms = esphome::millis();
  if (menu) {
    if (e == TAP) menu_tap(event_x, event_y);
    else if (e != HOLD && page != GROUPS) page = GROUPS, words_dirty = true;
    else open_menu(false);
  } else if (e == HOLD) {
    open_menu(true);
  } else if (e == TAP) {
    card = !card && !waiting(), card_ms = esphome::millis(), words_dirty = true;
  } else if (e == SWIPE_LEFT || e == SWIPE_RIGHT) {
    choose(place_after(want, e == SWIPE_LEFT ? 1 : -1));
  } else {
    step_by = e == SWIPE_UP ? 1 : -1;
  }
}

// ---- messages ---------------------------------------------------------------------------------------------------------
inline int rx_set = -1, rx_frame = -1;
inline uint32_t rx_seq = 0, rx_got = 0, pieces = 0;

inline void take_piece(const std::string &head, const char *p, size_t n) {
  pieces++;
  std::string f[5];
  if (split(head, f, 5) < 5) return;
  const uint32_t seq = strtoul(f[1].c_str(), nullptr, 10), off = strtoul(f[3].c_str(), nullptr, 10);
  const int i = atoi(f[2].c_str());
  if (strtoul(f[4].c_str(), nullptr, 10) != (uint32_t) BYTES) return;
  uint8_t *out;
  {
    Lock lock;
    const int k = seq && sets[0].seq == seq ? 0 : seq && sets[1].seq == seq ? 1 : -1;
    if (k < 0 || i < 0 || i >= sets[k].n) return;
    if (off == 0) {
      if (sets[k].f[i].ready || slot_for(k, i) < 0) {  // not needed, or no room
        rx_set = -1;
        return;
      }
      rx_set = k, rx_frame = i, rx_seq = seq, rx_got = 0;
    }
    if (rx_set != k || rx_frame != i || rx_seq != seq || off != rx_got || sets[k].f[i].slot < 0) return;  // not the piece that is next
    out = slots[sets[k].f[i].slot].data;
  }
  uint32_t got = rx_got;
  for (size_t j = 0; j + 3 < n && got + 3 <= (uint32_t) BYTES; j += 4, got += 3) {
    const uint32_t v = ((uint32_t) (p[j] - 48) << 18) | ((uint32_t) (p[j + 1] - 48) << 12) | ((uint32_t) (p[j + 2] - 48) << 6) | (uint32_t) (p[j + 3] - 48);
    out[got] = v >> 16, out[got + 1] = v >> 8, out[got + 2] = v;
  }
  rx_got = got, got_ms = esphome::millis();
  if (rx_got < (uint32_t) BYTES) return;
  Lock lock;
  if (sets[rx_set].seq == rx_seq && sets[rx_set].f[rx_frame].slot >= 0) sets[rx_set].f[rx_frame].ready = true;
  rx_set = -1, words_dirty = true;
}
inline void take_places(const std::string &data) {
  Lock lock;
  const size_t nl = data.find('\n');
  std::string head[2], g[MAX_GROUPS];
  if (nl == std::string::npos || split(data.substr(0, nl), head, 2) < 2) return;
  ngroups = 0;
  for (size_t a = 0; a < head[1].size() && ngroups < MAX_GROUPS;) {
    const size_t b = std::min(head[1].find('|', a), head[1].size()), c = head[1].find('#', a);
    if (c == std::string::npos || c > b) break;
    group_name[ngroups] = head[1].substr(a, c - a);
    inks[I_GROUP + ngroups] = wide(hex(strtoul(head[1].substr(c + 1, 6).c_str(), nullptr, 16)));
    ngroups++, a = b + 1;
  }
  int n = 0;
  for (size_t a = nl + 1; a < data.size() && n < MAX_PLACES;) {
    const size_t b = std::min(data.find('\n', a), data.size());
    std::string f[2];
    if (split(data.substr(a, b - a), f, 2) == 2 && !f[1].empty()) places[n++] = {std::max(0, std::min(MAX_GROUPS - 1, atoi(f[0].c_str()))), f[1]};
    a = b + 1;
  }
  if (!n) return;
  nplaces = n;
  if (want >= n) want = 0;
  after = place_after(want, 1);
  words_dirty = true;
}
inline void take_set(const std::string &data) {
  static Set in;  // static: too large for the stack
  in = Set();
  const size_t nl = data.find('\n');
  std::string h[6];
  if (nl == std::string::npos || split(data.substr(0, nl), h, 6) < 6) return;
  in.seq = strtoul(h[1].c_str(), nullptr, 10), in.place = atoi(h[2].c_str()), in.note = h[3], in.size = h[4], in.fact = h[5];
  for (size_t a = nl + 1; a < data.size() && in.n < MAX_FRAMES;) {
    const size_t b = std::min(data.find('\n', a), data.size());
    std::string f[9];
    if (split(data.substr(a, b - a), f, 9) == 9) {
      Frame &x = in.f[in.n++];
      x.code = strtoul(f[0].c_str(), nullptr, 10), x.kind = atoi(f[1].c_str()), x.t = strtoul(f[2].c_str(), nullptr, 10);
      x.brief_name = f[3], x.name = f[4], x.info = f[5];
      x.lit = atoi(f[6].c_str()), x.waxing = f[7] == "1", x.height = atoi(f[8].c_str());
    }
    a = b + 1;
  }
  Lock lock;
  if (!in.seq || !in.n || in.place < 0 || in.place >= nplaces) return;
  const bool playing = mode != EMPTY;
  const int k = playing && sets[cur].place == in.place ? cur : in.place == want || in.place == after ? (playing ? 1 - cur : in.place == want ? cur : 1 - cur) : -1;
  if (k < 0 || (mode == SWEEP && sets[k].place != in.place)) return;  // the PC asks again when its number isn't reported
  Set &s = sets[k];
  int shown_as = -1, going_to = -1;
  for (int i = 0; i < s.n; i++) {  // pictures that are here already stay
    Frame &was = s.f[i];
    int j = 0;
    while (j < in.n && (s.place != in.place || in.f[j].code != was.code)) j++;
    if (j == in.n) {
      drop(was);
      continue;
    }
    in.f[j].slot = was.slot, in.f[j].ready = was.ready;
    if (was.slot >= 0) slots[was.slot].set = k, slots[was.slot].frame = j;
    if (i == at) shown_as = j;
    if (i == to) going_to = j;
  }
  s = in;
  if (playing && k == cur) {  // a new night has come, or an old one has gone
    if (shown_as < 0) {
      shown_as = first_ready(s);
      if (shown_as < 0) mode = EMPTY, shown_as = 0;
      else go(STAY, shown_as, stay_for(s, shown_as));
    } else if (mode == DISSOLVE) {
      if (going_to >= 0) to = going_to;
      else go(STAY, shown_as, stay_for(s, shown_as));
    }
    at = shown_as;
  } else if (mode == SWEEP) {
    if (going_to >= 0) to = going_to;
    else go(STAY, at, 1000);
  }
  trouble.clear();
  words_dirty = redraw = true;
}
// The message is read in place: copying 24 KB for every piece breaks up the heap over hours.
inline void update(std::string_view data) {
  if (data.size() < 2) return;
  rx_ms = std::max<uint32_t>(1, esphome::millis());
  const size_t nl = data.find('\n');
  if (data[0] == 'D' && nl != std::string_view::npos) {
    take_piece(std::string(data.substr(0, nl)), data.data() + nl + 1, data.size() - nl - 1);
  } else if (data[0] == 'P') {
    take_places(std::string(data));
  } else if (data[0] == 'L') {
    take_set(std::string(data));
  } else if (data[0] == 'S') {
    std::string f[4];
    if (split(std::string(data), f, 4) < 4) return;
    Lock lock;
    now_base = strtoul(f[1].c_str(), nullptr, 10), now_at = esphome::millis();
    if (atoi(f[2].c_str()) == want) trouble = f[3];
    words_dirty = true;
  }
}
inline std::string report() {
  Lock lock;
  char b[120];
  int n = snprintf(b, sizeof b, "v%d n%d k%u c%d g%u", want, after, (unsigned) boot_id, nslots, (unsigned) pieces);
  for (const Set &s : sets) {
    unsigned held = 0;
    for (int i = 0; i < s.n; i++) held |= (unsigned) s.f[i].ready << i;
    if (s.seq) n += snprintf(b + n, sizeof b - n, " s%u:%x", (unsigned) s.seq, held);
  }
  return b;
}

// ---- the main loop's part ---------------------------------------------------------------------------------------------
#ifdef ESP_PLATFORM
inline void play_task(void *) {
  for (;;) {
    const uint32_t t0 = esphome::millis();
    const int stay = step(), spent = (int) (esphome::millis() - t0);
    vTaskDelay(std::max<TickType_t>(1, pdMS_TO_TICKS(std::max(1, stay - spent))));
  }
}
#endif

inline void frame() {
  handle_touch();
  const uint32_t now = esphome::millis();
  {
    Lock lock;
    if (menu && now - menu_ms > 60000) open_menu(false);
    if (card && now - card_ms > 30000) card = false, words_dirty = true;
  }
#ifndef ESP_PLATFORM
  static uint32_t due = 0;
  if ((int32_t) (now - due) >= 0) due = now + step();
#else
  static esphome::HighFrequencyLoopRequester no_pause;  // while a picture comes in, the main loop doesn't sleep between rounds
  if (got_ms && now - got_ms < 1000) no_pause.start();
  else no_pause.stop();
  static uint32_t rate_ms = 0;
  if (now - rate_ms >= 20000) {
    int held = 0;
    for (int i = 0; i < nslots; i++) held += slots[i].set >= 0 && sets[slots[i].set].f[slots[i].frame].ready;
    ESP_LOGI("nightlights", "%.1f fps in motion, %.1f ms a picture, %d pictures held of %d, internal free %u (largest %u), PSRAM free %u",
             moving_frames * 1000.0f / std::max<uint32_t>(1, moving_ms), paint_us / 1000.0f, held, nslots,
             (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    rate_ms = now, moving_frames = moving_ms = 0;
  }
#endif
}

inline void init() {
#ifdef ESP_PLATFORM
  heap_caps_free(px::buf), heap_caps_free(px::prev);  // pictures go straight to the panel
  px::buf = px::prev = nullptr;
  data_mtx = xSemaphoreCreateMutex();
#endif
  boot_id = esp_random() & 0xFFFFFF;
  gold = (uint32_t *) fast_alloc(1024), blue = (uint32_t *) fast_alloc(1024);
  make_table(gold, GOLD), make_table(blue, BLUE);
  for (int y = 0; y < 4; y++)
    for (int x = 0; x < 4; x++) dither[y][x] = (uint32_t) (BAYER[y][x] / 2) << 20 | (uint32_t) (BAYER[y][x] / 4) << 10 | (uint32_t) (BAYER[y][x] / 2);
  for (uint16_t *&s : strip) s = (uint16_t *) fast_alloc(W * ROWS * 2);
  black_row = (const uint8_t *) fast_alloc(W * 2);
  overlay = (uint8_t *) slow_alloc(W * H);
  for (int i = 0; i < I_GROUP; i++) inks[i] = wide(hex(INK_RGB[i]));
  memset(shade, 255, H);
  for (; nslots < MAX_SLOTS; nslots++) {  // as many pictures as fit, leaving room for Wi-Fi and the API's messages
#ifdef ESP_PLATFORM
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < BYTES + 330000) break;
#endif
    slots[nslots].data = (uint8_t *) slow_alloc(BYTES);
    if (!slots[nslots].data) break;
  }
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save v{};
  if (pref.load(&v) && v.magic == MAGIC)
    want = v.want % MAX_PLACES, tour = v.tour & 3, scope = v.scope & 1, speed = v.speed % 3, maps = v.maps & 1, brief = v.brief & 1;
#ifdef ESP_PLATFORM
  // The helper first, as the player calls it at once. It goes above the main loop, which shares its core: its bursts
  // are short and the picture waits for them.
  xTaskCreatePinnedToCore(helper_task, "nightlights2", 4096, nullptr, 2, &helper, 1);
  xTaskCreatePinnedToCore(play_task, "nightlights", 8192, nullptr, 1, &player, 0);
#endif
}

}  // namespace nightlights
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
