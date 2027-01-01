// Dungeon TV: strangers' live games of Dungeon Crawl Stone Soup, in the game's own 32 x 32 tiles at their own size,
// so 15 x 15 squares fill the screen. Figures glide from square to square, anyone hurt has a health bar, a hit
// flashes, bolts fly, and the game's messages run along the bottom.
//
// Touch: tap = the character's details and the map of the level; swipe left = another game, right = the one before;
// hold = the list of games and the settings. The settings are kept across restarts.
// Data: companion/sensecap/dungeontv.py through the set_dungeontv action (the lines are described there). The PC
// puts each picture together once and says which slot to keep it in; this file only stores, places and moves them.
//
// How it is drawn. The level round the view (24 x 24 squares) is kept as one picture in PSRAM, drawn square by square
// as squares change and wrapped round at its edges, so the view can slide over it. A frame is put together in bands
// of 16 rows in internal RAM: level, light, figures, clouds and bolts, then the lettering, which waits in a picture
// of its own. Only bands where something changed are drawn and sent. A task on core 0 does that; touch and data stay
// in the main loop on core 1.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "dungeontv_font.h"
#include "esp_random.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
// Compiled -O2 with the inner loops in IRAM: flash code runs through a cache the display shares.
#define DTV_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define DTV_HOT inline
#endif
#include <cstdio>
#include <cstdlib>

namespace dungeontv {
using px::H;
using px::W;

// ---- memory ------------------------------------------------------------------------------------------------------
inline void *slow_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {  // internal RAM while there is room, keeping a reserve for Wi-Fi and the API
#ifdef ESP_PLATFORM
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 50000) {
    void *p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
      memset(p, 0, n);
      return p;
    }
  }
#endif
  return slow_alloc(n);
}
#ifdef ESP_PLATFORM
inline SemaphoreHandle_t mtx = nullptr;
struct Lock {  // the main loop changes what the painter reads
  Lock() { xSemaphoreTake(mtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(mtx); }
};
#else
struct Lock {
  Lock() {}
};
#endif

// ---- colours -------------------------------------------------------------------------------------------------------
// The game's sixteen message colours, lightened where they would be hard to read on dark ground. Everything lettered
// on the screen uses these.
static const uint32_t INK_RGB[16] = {0x000000, 0x5B7BFF, 0x4FBF4F, 0x3FBFBF, 0xF04438, 0xD05AD0, 0xC98A3C, 0xCFC9BC,
                                     0x8E8A84, 0x7FA6FF, 0x7CE06A, 0x7CEBEB, 0xFF7A66, 0xFF9CFF, 0xFFD24A, 0xFFFFFF};
enum { BLACK = 0, BLUE = 1, GREEN = 2, RED = 4, BROWN = 6, GREY = 7, DARK = 8, LIGHTRED = 12, YELLOW = 14, WHITE = 15 };
inline uint16_t ink[16];

inline uint32_t spread(uint16_t c) { return (c | (uint32_t) c << 16) & 0x07E0F81F; }  // room between the channels
inline uint16_t gather(uint32_t v) { return (uint16_t) ((v & 0x07E0F81F) | (v & 0x07E0F81F) >> 16); }
inline uint16_t blend(uint16_t under, uint16_t over, uint32_t a) {  // a 0..32
  uint32_t u = spread(under), o = spread(over);
  return gather((u * (32 - a) + o * a) >> 5);
}
inline uint16_t scale(uint16_t c, uint32_t k) { return gather(spread(c) * k >> 5); }  // k 0..32

// ---- pictures from the PC --------------------------------------------------------------------------------------------
static const int SMALL_PX = 32 * 32, BIG_PX = 48 * 48;
struct Slot {
  uint16_t *c;   // colours
  uint8_t *a;    // opacity 0..32
  int8_t x, y;   // where it sits in its square
  uint8_t w, h;  // 0: nothing here yet
  bool solid;    // no see-through pixels
};
inline Slot *slots = nullptr;
inline int nsmall = 0, nbig = 0;

inline int unbase64(const char *p, size_t n, uint8_t *out, int room) {
  uint32_t acc = 0;
  int bits = 0, k = 0;
  for (size_t i = 0; i < n && k < room; i++) {
    char c = p[i];
    int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
            : c == '+' ? 62 : c == '/' ? 63 : -1;
    if (v < 0) break;
    acc = acc << 6 | v, bits += 6;
    if (bits >= 8) bits -= 8, out[k++] = acc >> bits & 255;
  }
  return k;
}
inline uint8_t *scratch = nullptr;  // one unpacked line
static const int SCRATCH = 1 + 3 * 256 + BIG_PX + 64;

inline bool take_picture(int no, int x, int y, int w, int h, const char *b64, size_t len) {
  if (no < 0 || no >= nsmall + nbig || w < 1 || h < 1 || w > 64 || h > 64 || w * h > (no < nsmall ? SMALL_PX : BIG_PX))
    return false;
  const int got = unbase64(b64, len, scratch, SCRATCH), colours = scratch[0] + 1;
  int bits = 1;
  while (1 << bits < colours) bits++;
  const uint8_t *pal = scratch + 1, *in = pal + 3 * colours;
  if (got < 1 + 3 * colours + (w * h * bits + 7) / 8) return false;
  Slot &s = slots[no];
  s.x = x, s.y = y, s.w = w, s.h = h, s.solid = true;
  uint32_t acc = 0;
  int have = 0;
  for (int i = 0; i < w * h; i++) {
    while (have < bits) acc |= (uint32_t) *in++ << have, have += 8;
    int v = acc & ((1 << bits) - 1);
    acc >>= bits, have -= bits;
    if (v >= colours) v = 0;
    s.c[i] = pal[3 * v] | pal[3 * v + 1] << 8;
    s.a[i] = (pal[3 * v + 2] * 32 + 7) / 15;
    if (s.a[i] < 32) s.solid = false;
  }
  return true;
}

// ---- the level ---------------------------------------------------------------------------------------------------------
static const int CELL = 32, WIN = 24, LW = WIN * CELL;  // the level picture, LW pixels each way
struct Square {
  uint8_t n, dim, flash;  // pictures, 0 in sight / 1 remembered / 2 mapped by magic, flash colour
  bool over, stale;       // one more picture on top of figures; waiting to be drawn
  uint16_t id[8];
};
inline Square *squares = nullptr;
inline uint16_t *level = nullptr;
inline int nstale = 0, novers = 0;
inline int wrap(int v, int m) { return (v % m + m) % m; }
inline Square &square(int x, int y) { return squares[wrap(y, WIN) * WIN + wrap(x, WIN)]; }
inline void spoil(Square &s) {
  if (!s.stale) s.stale = true, nstale++;
}
static const uint32_t FLASH_RGB[16] = {0x000000, 0x000080, 0x008000, 0x008080, 0x800000, 0x960096, 0xA55B00, 0x323232,
                                       0x000000, 0x4040FF, 0x40FF40, 0x00FFFF, 0xFF4040, 0xFF40FF, 0x969600, 0xFFFFFF};

inline uint16_t *tile = nullptr;  // one square being drawn, internal RAM

DTV_HOT void lay(const Slot &s) {  // a picture onto the square being drawn
  for (int j = 0; j < s.h; j++) {
    const int y = s.y + j;
    if (y < 0 || y >= CELL) continue;
    const uint16_t *c = s.c + j * s.w;
    const uint8_t *a = s.a + j * s.w;
    int i0 = s.x < 0 ? -s.x : 0, i1 = std::min<int>(s.w, CELL - s.x);
    uint16_t *to = tile + y * CELL + s.x;
    if (s.solid) {
      for (int i = i0; i < i1; i++) to[i] = c[i];
      continue;
    }
    for (int i = i0; i < i1; i++) {
      if (a[i] >= 32) to[i] = c[i];
      else if (a[i]) to[i] = blend(to[i], c[i], a[i]);
    }
  }
}
// Light runs from corner to corner of a square, so the edge of sight is soft. Out of sight is darker and bluer.
inline int light_of(const Square &s) { return s.n == 0 ? -1 : s.dim == 0 ? 256 : s.dim == 1 ? 118 : 88; }
DTV_HOT void shade(int l00, int l10, int l01, int l11) {
  for (int y = 0; y < CELL; y++) {
    int a = (l00 * (CELL - y) + l01 * y) >> 1, b = (l10 * (CELL - y) + l11 * y) >> 1, v = a << 4;  // 1/256 of 1/16
    const int step = (b - a) >> 1;
    uint16_t *p = tile + y * CELL;
    for (int x = 0; x < CELL; x++, v += step) {
      const int k = v >> 8, c = p[x];  // k 0..256
      const int r = (c >> 11) * k >> 8, g = (c >> 5 & 63) * k >> 8, b5 = (c & 31) * (k + ((256 - k) >> 2)) >> 8;
      p[x] = r << 11 | g << 5 | b5;
    }
  }
}
inline void draw_square(int tx, int ty) {
  Square &s = squares[ty * WIN + tx];
  s.stale = false, nstale--;
  memset(tile, 0, CELL * CELL * 2);
  for (int i = 0; i < s.n; i++) lay(slots[s.id[i]]);
  if (s.n) {
    int l[3][3], mine = light_of(s);
    for (int j = 0; j < 3; j++)
      for (int i = 0; i < 3; i++) {
        l[j][i] = light_of(square(tx + i - 1, ty + j - 1));
        if (l[j][i] < 0) l[j][i] = mine * 5 >> 3;  // the unknown takes some light from its neighbours
      }
    auto corner = [&](int x, int y) { return (l[y][x] + l[y][x + 1] + l[y + 1][x] + l[y + 1][x + 1]) >> 2; };
    const int a = corner(0, 0), b = corner(1, 0), c = corner(0, 1), d = corner(1, 1);
    if (std::min(std::min(a, b), std::min(c, d)) < 256) shade(a, b, c, d);
    if (s.flash) {
      const uint16_t f = px::hex(FLASH_RGB[s.flash]);
      for (int i = 0; i < CELL * CELL; i++) tile[i] = blend(tile[i], f, 13);
    }
  }
  for (int y = 0; y < CELL; y++) memcpy(level + (ty * CELL + y) * LW + tx * CELL, tile + y * CELL, CELL * 2);
}

// ---- who is in sight ---------------------------------------------------------------------------------------------------
struct Figure {
  int id;
  int x, y;              // square
  float fx, fy;          // pixels from the level's origin, now
  float sx, sy;          // where the glide began
  uint32_t t0, born, hit, left;  // start of the glide; when it came, was hit, went (0: here)
  uint16_t ms;
  int16_t slot;
  char kind;
  uint8_t hurt, threat;
  bool still, killed, listed;
  int8_t bob;
  int16_t top, bottom;   // rows it covered on the screen in the last frame
  char name[28];
};
static const int MAXF = 80;
inline Figure *figs = nullptr;
inline int nfigs = 0;
inline uint8_t *order = nullptr;  // who to draw first: those further up

struct Bolt {
  int16_t x, y, slot;
  uint16_t ms;
  uint32_t t0;
  bool drawn;
};
static const int MAXB = 400;
inline Bolt *bolts = nullptr;
inline int nbolts = 0;

struct Number {  // health lost or won, rising from the player
  int amount;
  uint32_t t0;
};
inline Number numbers[4];
inline int next_number = 0;
static const int NUMBER_MS = 1100;

// ---- the view and the state -------------------------------------------------------------------------------------------
enum Page { TV, LIST, CARD };
inline int page = TV;
inline bool dirty_ui = true;
inline uint32_t dirty = 0xFFFFFFFF, page_ms = 0;
inline float camx = 0, camy = 0, from_x = 0, from_y = 0, to_x = 0, to_y = 0;
inline uint32_t cam_t0 = 0, cam_ms = 0, fade_t0 = 0, rx_ms = 0, moved_ms = 0;
inline bool have_game = false, changing = false;
inline int quiet_s = 0;                   // seconds the player has done nothing, by the PC
inline uint32_t quiet_at = 0;

inline std::string name, character, place, server, status, over_title, over_text;
inline uint32_t over_until = 0;
inline int hp = 0, hp_max = 1, poison = 0, mp = 0, mp_max = 0, xl = 0, progress = 0, turn = 0;
inline float shown_hp = 0;                // the pale part of the bar follows slowly
static const int MAXM = 8;
inline std::string messages[MAXM];
inline int nmessages = 0;

struct Row {
  std::string name, character, place, server;
  bool here;
};
inline Row rows[8];
inline int nrows = -1;
inline bool automatic = true;
static const int MAXD = 16;
inline std::string labels[MAXD], values[MAXD];
inline int nvalues = 0;
inline uint8_t *map = nullptr;            // the level's map, a byte a square
inline int map_w = 0, map_h = 0, map_x = 0, map_y = 0;

struct Save {
  uint32_t magic;
  uint8_t camera, stay;
};
static const uint32_t MAGIC = 0x44545631;  // DTV1
inline esphome::ESPPreferenceObject pref;
inline int camera = 0, stay = 0;           // 0 still, 1 follow; which of STAYS
static const int STAYS[3] = {0, 10, 30};
inline void save() {
  Save s{MAGIC, (uint8_t) camera, (uint8_t) stay};
  pref.save(&s);
}
inline uint32_t boot_id = 0;
inline int asked = 0;
inline std::string request = "-";
inline void ask(const char *what) { request = what, asked++; }

// ---- lettering -----------------------------------------------------------------------------------------------------------
// The lettering is a picture of a byte a pixel: a colour in the high half, how much of it in the low half, 0 nothing.
inline uint8_t *ui = nullptr;
inline uint8_t *shade_row = nullptr;       // how much of the level shows under each row, 0..32
struct Face {
  const Glyph *g;
  const uint8_t *bits;
};
static const Face BIG{FONT_BIG, BITS_BIG}, MID{FONT_MID, BITS_MID}, TEXT{FONT_TEXT, BITS_TEXT}, SMALL{FONT_SMALL, BITS_SMALL};
inline const Glyph &glyph(const Face &f, char c) { return f.g[c >= 32 && c < 127 ? c - 32 : 0]; }
inline int width(const Face &f, const char *s) {
  int w = 0;
  for (; *s; s++) {
    if (*s == 1 && s[1]) s++;
    else w += glyph(f, *s).step;
  }
  return w;
}
// Calls put(x, y, coverage 1..15) for every pixel of the text; y is the baseline.
template <class P> inline int letter(const Face &f, int x, int y, const char *s, P &&put) {
  for (; *s; s++) {
    if (*s == 1 && s[1]) {
      s++;
      continue;
    }
    const Glyph &g = glyph(f, *s);
    const uint8_t *row = f.bits + g.at;
    for (int j = 0; j < g.h; j++, row += (g.w + 1) / 2)
      for (int i = 0; i < g.w; i++) {
        const int v = i & 1 ? row[i / 2] & 15 : row[i / 2] >> 4;
        if (v) put(x + g.x + i, y + g.y + j, v);
      }
    x += g.step;
  }
  return x;
}
inline int say(const Face &f, int x, int y, const char *s, int colour, int strength = 15) {
  return letter(f, x, y, s, [=](int i, int j, int v) {
    if (i >= 0 && i < W && j >= 0 && j < H) {
      v = (v * strength + 7) / 15;
      if (v) ui[j * W + i] = colour << 4 | v;
    }
  });
}
inline void say_right(const Face &f, int right, int y, const char *s, int colour, int strength = 15) {
  say(f, right - width(f, s), y, s, colour, strength);
}
inline void say_centre(const Face &f, int y, const char *s, int colour) { say(f, (W - width(f, s)) / 2, y, s, colour); }
inline std::string fit(const Face &f, const std::string &s, int room) {  // cut to a width
  if (width(f, s.c_str()) <= room) return s;
  std::string t = s;
  while (!t.empty() && width(f, (t + "...").c_str()) > room) t.pop_back();
  while (!t.empty() && t.back() == ' ') t.pop_back();
  return t + "...";
}
inline void box(int x, int y, int w, int h, int colour, int strength = 15) {
  for (int j = std::max(0, y); j < std::min(H, y + h); j++)
    for (int i = std::max(0, x); i < std::min(W, x + w); i++) ui[j * W + i] = strength ? colour << 4 | strength : 0;
}
inline void frame_box(int x, int y, int w, int h, int colour, int strength = 15) {
  box(x, y, w, 1, colour, strength), box(x, y + h - 1, w, 1, colour, strength);
  box(x, y, 1, h, colour, strength), box(x + w - 1, y, 1, h, colour, strength);
}
// Words into lines no wider than room. Colour marks (\x01 and a hex digit) carry over to the next line.
inline int wrap_text(const Face &f, const std::string &s, int room, std::string *out, int max) {
  int n = 0;
  std::string line, mark;
  for (size_t a = 0; a < s.size() && n < max;) {
    size_t b = s.find(' ', a);
    if (b == std::string::npos) b = s.size();
    const std::string word = s.substr(a, b - a), longer = line.empty() ? word : line + " " + word;
    if (!line.empty() && width(f, longer.c_str()) > room) {
      out[n++] = line;
      line = mark + word;
    } else line = longer;
    for (size_t i = 0; i + 1 < word.size(); i++)
      if (word[i] == 1) mark = word.substr(i, 2);
    a = b + 1;
  }
  if (!line.empty() && n < max) out[n++] = line;
  return n;
}
inline int say_marked(const Face &f, int x, int y, const std::string &s, int &colour, int strength) {
  for (size_t a = 0; a < s.size();) {
    if (s[a] == 1 && a + 1 < s.size()) {
      const char c = s[a + 1];
      colour = c >= 'a' ? c - 'a' + 10 : c - '0';
      if (colour <= 0 || colour > 15) colour = DARK;
      a += 2;
      continue;
    }
    size_t b = s.find('\x01', a + 1);
    if (b == std::string::npos) b = s.size();
    x = say(f, x, y, s.substr(a, b - a).c_str(), colour, strength);
    a = b;
  }
  return x;
}

// ---- pages ---------------------------------------------------------------------------------------------------------------
static const int TOP_H = 50, LOW_Y = 372;
inline void spoil_rows(int y0, int y1) {
  for (int b = std::max(0, y0) / 16; b <= std::min(H - 1, y1) / 16; b++) dirty |= 1u << b;
}
inline void set_shades() {
  for (int y = 0; y < H; y++) {
    int k = 32;
    if (page != TV) k = page == LIST ? 4 : 5;
    else if (!have_game) k = 32;
    else if (y < TOP_H) k = 7 + std::max(0, y - TOP_H + 12) * 2;
    else if (y >= LOW_Y - 12) k = std::max(7, 32 - (y - LOW_Y + 12) * 2);
    shade_row[y] = k;
  }
}
inline const char *state_text(int &colour, char *buf) {
  const uint32_t now = esphome::millis();
  colour = DARK;
  if (now - rx_ms > 30000) return "No signal";
  if (changing) return "Changing game";
  if (!status.empty()) return status.c_str();
  if (!over_title.empty()) return "";
  const int q = quiet_s ? quiet_s + (now - quiet_at) / 1000 : 0;
  if (q >= 8) {
    snprintf(buf, 20, "Paused %d:%02d", q / 60, q % 60);
    colour = YELLOW;
    return buf;
  }
  colour = GREEN;
  return "Live";
}
inline void draw_top() {
  char buf[64];
  memset(ui, 0, TOP_H * W);
  int colour;
  const char *st = state_text(colour, buf);
  say_right(SMALL, 468, 41, st, colour);
  say_right(MID, 468, 23, place.c_str(), YELLOW);
  const int room = 468 - width(MID, place.c_str()) - 24;
  say(BIG, 12, 24, fit(BIG, name, room).c_str(), WHITE);
  char line[80];
  snprintf(line, sizeof line, "Level %d %s", xl, character.c_str());
  say(SMALL, 12, 41, fit(SMALL, line, 440 - width(SMALL, st)).c_str(), GREY);
  spoil_rows(0, TOP_H);
}
static const int BAR_Y = 380, HPX = 64, HPW = 148, MPX = 350, MPW = 58;
inline void draw_bars() {
  char buf[24];
  memset(ui + (LOW_Y + 2) * W, 0, 24 * W);
  say(SMALL, 12, BAR_Y + 11, "Health", GREY);
  box(HPX, BAR_Y, HPW, 12, DARK, 6);
  const int top = std::max(1, hp_max), now = std::max(0, std::min(hp, top)), pale = std::min((int) (shown_hp + 0.5f), top);
  const int colour = now * 4 <= top ? RED : now * 2 <= top ? YELLOW : GREEN;
  box(HPX, BAR_Y, pale * HPW / top, 12, now < pale ? WHITE : LIGHTRED, 9);
  box(HPX, BAR_Y, now * HPW / top, 12, colour);
  if (poison > 0) box(HPX + (now - std::min(now, poison)) * HPW / top, BAR_Y, std::min(now, poison) * HPW / top, 12, BROWN);
  snprintf(buf, sizeof buf, "%d/%d", hp, hp_max);
  say(MID, HPX + HPW + 8, BAR_Y + 12, buf, colour == GREEN ? WHITE : colour);
  if (mp_max > 0) {
    say(SMALL, 302, BAR_Y + 11, "Magic", GREY);
    box(MPX, BAR_Y, MPW, 12, DARK, 6);
    box(MPX, BAR_Y, std::max(0, std::min(mp, mp_max)) * MPW / mp_max, 12, BLUE);
    snprintf(buf, sizeof buf, "%d/%d", mp, mp_max);
    say_right(MID, 468, BAR_Y + 12, buf, WHITE);
  }
  spoil_rows(LOW_Y, LOW_Y + 26);
}
inline void draw_messages() {
  static const int LINES = 4, LH = 19, LAST = 472;
  memset(ui + (LOW_Y + 26) * W, 0, (H - LOW_Y - 26) * W);
  std::string lines[6];
  int y = LAST, room = LINES;
  for (int m = nmessages - 1, age = 0; m >= 0 && room > 0; m--, age++) {
    const int n = wrap_text(TEXT, messages[m], 456, lines, 6), from = std::max(0, n - room);
    if (age && from) break;  // the tail of an older one says nothing by itself
    int colour = GREY;
    std::string all;
    for (int i = 0; i < from; i++) all += lines[i];
    for (size_t i = 0; i + 1 < all.size(); i++)
      if (all[i] == 1) colour = all[i + 1] >= 'a' ? all[i + 1] - 'a' + 10 : all[i + 1] - '0';
    y -= (n - from - 1) * LH;
    for (int i = from; i < n; i++) say_marked(TEXT, 12, y + (i - from) * LH, lines[i], colour, age == 0 ? 15 : age == 1 ? 12 : 9);
    y -= LH, room -= n - from;
  }
  spoil_rows(LOW_Y + 26, H - 1);
}
inline void draw_middle() {  // the end of a game, or why there is none
  memset(ui + TOP_H * W, 0, (LOW_Y + 2 - TOP_H) * W);
  if (!have_game) {
    say_centre(BIG, 226, "Dungeon TV", WHITE);
    say_centre(TEXT, 256, esphome::millis() - rx_ms > 30000 ? "Waiting for the PC" : status.empty() ? "Connecting" : status.c_str(), GREY);
  } else if (!over_title.empty()) {
    std::string lines[4];
    const int n = wrap_text(TEXT, over_text, 380, lines, 4);
    say_centre(BIG, 196, over_title.c_str(), over_title == "Died" ? RED : YELLOW);
    for (int i = 0; i < n; i++) say_centre(TEXT, 224 + i * 20, lines[i].c_str(), WHITE);
  }
  spoil_rows(TOP_H, LOW_Y);
}

static const int ROW_Y = 42, ROW_H = 38, SET_Y = 352, SET_H = 40;
struct Choice {
  int x, w;
  const char *text;
};
static const Choice PICKS[1] = {{92, 176, "Best game going"}};
static const Choice VIEWS[2] = {{92, 176, "Hold still"}, {280, 176, "Follow the player"}};
static const Choice STAY_FOR[3] = {{92, 176, "Until it ends"}, {280, 82, "10 min"}, {374, 82, "30 min"}};
inline void draw_choice(const Choice &c, int line, bool on) {
  const int y = SET_Y + line * SET_H + 5;
  if (on) box(c.x, y, c.w, 30, YELLOW, 15);
  else frame_box(c.x, y, c.w, 30, DARK, 10);
  say(MID, c.x + (c.w - width(MID, c.text)) / 2, y + 21, c.text, on ? BLACK : GREY);
}
inline void draw_list() {
  memset(ui, 0, W * H);
  say(BIG, 12, 28, "Games", WHITE);
  say_right(SMALL, 468, 26, "Best first", DARK);
  if (nrows <= 0) say(TEXT, 12, 70, nrows < 0 ? "Loading" : "No games being played", GREY);
  for (int i = 0; i < nrows; i++) {
    const int y = ROW_Y + i * ROW_H;
    const Row &r = rows[i];
    if (r.here) box(4, y + 1, 472, ROW_H - 2, BROWN, 5);
    say_right(TEXT, 468, y + 16, r.place.c_str(), YELLOW);
    say(MID, 12, y + 17, fit(MID, r.name, 440 - width(TEXT, r.place.c_str())).c_str(), WHITE);
    say_right(SMALL, 468, y + 32, r.server.c_str(), DARK);
    say(SMALL, 12, y + 32, fit(SMALL, r.character, 440 - width(SMALL, r.server.c_str())).c_str(), GREY);
  }
  static const char *NAMES[3] = {"Pick", "View", "Stay"};
  for (int i = 0; i < 3; i++) say(MID, 12, SET_Y + i * SET_H + 26, NAMES[i], GREY);
  draw_choice(PICKS[0], 0, automatic);
  for (int i = 0; i < 2; i++) draw_choice(VIEWS[i], 1, camera == i);
  for (int i = 0; i < 3; i++) draw_choice(STAY_FOR[i], 2, stay == i);
  dirty = 0xFFFFFFFF;
}
static const int PORTRAIT_X = 16, PORTRAIT_Y = 20, MAP_X = 236, MAP_Y = 262;
inline const std::string &value_of(const char *label) {
  static const std::string none = "-";
  for (int i = 0; i < nvalues; i++)
    if (labels[i] == label) return values[i];
  return none;
}
inline void draw_card() {
  memset(ui, 0, W * H);
  const int x = 164;
  say(BIG, x, 40, fit(BIG, name, 304).c_str(), WHITE);
  say(TEXT, x, 64, fit(TEXT, character, 304).c_str(), GREY);
  say(MID, x, 90, place.c_str(), YELLOW);
  say(SMALL, x, 114, "Level", DARK), say(TEXT, x + 52, 114, value_of("Level").c_str(), WHITE);
  say(SMALL, x, 136, "Title", DARK), say(TEXT, x + 52, 136, fit(TEXT, value_of("Title"), 250).c_str(), WHITE);
  static const char *WIDE[3] = {"God", "Weapon", "Effects"};
  for (int i = 0; i < 3; i++) {
    say(SMALL, 16, 180 + i * 24, WIDE[i], DARK);
    say(TEXT, 84, 180 + i * 24, fit(TEXT, value_of(WIDE[i]), 384).c_str(), WHITE);
  }
  static const char *TALL[9] = {"Armour", "Evasion", "Shield", "Strength", "Intelligence", "Dexterity", "Gold", "Turn", ""};
  for (int i = 0; i < 8; i++) {
    say(SMALL, 16, 278 + i * 26, TALL[i], DARK);
    say_right(TEXT, 206, 278 + i * 26, value_of(TALL[i]).c_str(), WHITE);
  }
  // The level as the game's small map shows it, the player a white square.
  if (map_w > 0) {
    static const uint8_t INK[12] = {0, 6, 8, 6, 2, 10, 4, 15, 1, 12, 13, 14}, HOW[12] = {0, 7, 12, 15, 15, 15, 15, 13, 12, 15, 15, 15};
    const int k = std::max(2, std::min(6, std::min(232 / map_w, 206 / map_h)));
    const int ox = MAP_X + (232 - map_w * k) / 2, oy = MAP_Y + (206 - map_h * k) / 2;
    for (int j = 0; j < map_h; j++)
      for (int i = 0; i < map_w; i++) {
        const int v = map[j * map_w + i];
        if (v && v < 12) box(ox + i * k, oy + j * k, k, k, INK[v], HOW[v]);
      }
    box(ox + map_x * k - 2, oy + map_y * k - 2, k + 4, k + 4, BLACK), box(ox + map_x * k - 1, oy + map_y * k - 1, k + 2, k + 2, WHITE);
  }
  dirty = 0xFFFFFFFF;
}
inline bool dirty_top = false, dirty_bars = false, dirty_messages = false, dirty_middle = false;
inline void draw_ui() {
  if (dirty_ui) {
    dirty_ui = false;
    set_shades();
    dirty = 0xFFFFFFFF;
    dirty_top = dirty_bars = dirty_messages = dirty_middle = false;
    if (page == LIST) return draw_list();
    if (page == CARD) return draw_card();
    memset(ui, 0, W * H);
    dirty_middle = true;
    if (have_game) dirty_top = dirty_bars = dirty_messages = true;
  }
  if (page != TV) return;
  if (dirty_top && have_game) draw_top();
  if (dirty_bars && have_game) draw_bars();
  if (dirty_messages && have_game) draw_messages();
  if (dirty_middle) draw_middle();
  dirty_top = dirty_bars = dirty_messages = dirty_middle = false;
}

// ---- painting a band ------------------------------------------------------------------------------------------------------
static const int BAND = 16;
inline uint16_t *band = nullptr;  // W x BAND, internal RAM
inline int band_y = 0;

DTV_HOT void copy_level(int wx, int wy) {  // wx, wy: the band's top left corner in the level picture, wrapped
  for (int j = 0; j < BAND; j++) {
    const uint16_t *row = level + ((wy + j) % LW) * LW;
    const int n = std::min(W, LW - wx);
    memcpy(band + j * W, row + wx, n * 2);
    if (n < W) memcpy(band + j * W + n, row, (W - n) * 2);
  }
}
// A picture at x, y on the screen: strength 0..32, mixed towards tint by amount 0..32.
DTV_HOT void place_picture(const Slot &s, int x, int y, int strength, uint16_t tint, int amount) {
  const int j0 = std::max(0, band_y - y), j1 = std::min<int>(s.h, band_y + BAND - y);
  const int i0 = std::max(0, -x), i1 = std::min<int>(s.w, W - x);
  for (int j = j0; j < j1; j++) {
    const uint16_t *c = s.c + j * s.w;
    const uint8_t *a = s.a + j * s.w;
    uint16_t *to = band + (y + j - band_y) * W + x;
    for (int i = i0; i < i1; i++) {
      int k = a[i];
      if (!k) continue;
      uint16_t v = c[i];
      if (amount) v = blend(v, tint, amount);
      if (strength < 32) k = k * strength >> 5;
      to[i] = k >= 32 ? v : blend(to[i], v, k);
    }
  }
}
inline void big_picture(const Slot &s, int x, int y, int k) {  // k times the size
  for (int j = std::max(0, band_y - y); j < std::min(s.h * k, band_y + BAND - y); j++)
    for (int i = 0; i < s.w * k; i++) {
      const int at = (j / k) * s.w + i / k;
      if (s.a[at] && x + i >= 0 && x + i < W) {
        uint16_t &to = band[(y + j - band_y) * W + x + i];
        to = blend(to, s.c[at], s.a[at]);
      }
    }
}
inline void fill(int x, int y, int w, int h, uint16_t c, int a = 32) {
  for (int j = std::max(y, band_y); j < std::min(y + h, band_y + BAND); j++)
    for (int i = std::max(0, x); i < std::min(W, x + w); i++) {
      uint16_t &to = band[(j - band_y) * W + i];
      to = a >= 32 ? c : blend(to, c, a);
    }
}
inline void say_here(const Face &f, int x, int y, const char *s, uint16_t c, int strength) {
  letter(f, x, y, s, [=](int i, int j, int v) {
    if (i < 0 || i >= W || j < band_y || j >= band_y + BAND) return;
    uint16_t &to = band[(j - band_y) * W + i];
    to = blend(to, c, v * strength / 15);
  });
}
// The player's light: warm, strongest at the feet, so the eye finds the one to follow.
static const int GLOW = 76;
inline uint8_t *glow = nullptr;  // by squared distance / 16
DTV_HOT void glow_at(int cx, int cy) {
  for (int j = 0; j < BAND; j++) {
    const int dy = band_y + j - cy;
    if (dy <= -GLOW || dy >= GLOW) continue;
    uint16_t *row = band + j * W;
    for (int x = std::max(0, cx - GLOW); x < std::min(W, cx + GLOW); x++) {
      const int k = glow[((x - cx) * (x - cx) + dy * dy) >> 4], c = row[x];
      if (!k || !c) continue;
      const int r = (c >> 11) * (64 + k) >> 6, g = (c >> 5 & 63) * (64 + (k * 3 >> 2)) >> 6, b = (c & 31) * (64 + (k >> 2)) >> 6;
      row[x] = std::min(31, r) << 11 | std::min(63, g) << 5 | std::min(31, b);
    }
  }
}
DTV_HOT void letter_band(int dimmer) {  // darken under the lettering, lay it on top, and turn bytes for the panel
  for (int j = 0; j < BAND; j++) {
    uint16_t *row = band + j * W;
    const uint8_t *u = ui + (band_y + j) * W;
    const uint32_t k = (shade_row[band_y + j] * dimmer) >> 5;
    if (k < 32)
      for (int i = 0; i < W; i++) row[i] = scale(row[i], k);
    for (int i = 0; i < W; i += 4) {
      if (*(const uint32_t *) (u + i) == 0) continue;
      for (int n = i; n < i + 4; n++)
        if (u[n]) row[n] = (u[n] & 15) == 15 ? ink[u[n] >> 4] : blend(row[n], ink[u[n] >> 4], (u[n] & 15) * 2 + 1);
    }
  }
}
inline void push_band() {
#ifdef ESP_PLATFORM
  uint32_t *p = (uint32_t *) band;
  for (int i = 0; i < W * BAND / 2; i++) p[i] = (p[i] & 0xFF00FF00) >> 8 | (p[i] & 0x00FF00FF) << 8;
  px::panel->draw_pixels_at(0, band_y, W, BAND, (const uint8_t *) band, esphome::display::COLOR_BITNESS_565, true);
#else
  memcpy(px::buf + band_y * W, band, W * BAND * 2);
#endif
}

struct Tag {  // a name over an enemy
  int x, y, w;
  const char *text;
  uint16_t colour;
};
inline Tag tags[3];
inline int ntags = 0;

static const float HURT_LEFT[6] = {1, 0.9f, 0.7f, 0.5f, 0.3f, 0.1f};  // the game tells watchers health in fifths
inline bool overlap(const Tag &a, const Tag &b) { return abs(a.y - b.y) < 17 && a.x < b.x + b.w + 4 && b.x < a.x + a.w + 4; }

// Names for the nearest enemies, one of each kind, where they don't cover each other.
inline void place_tags(int cx, int cy) {
  ntags = 0;
  const Figure *me = nullptr;
  for (int i = 0; i < nfigs; i++)
    if (figs[i].kind == 'P') me = figs + i;
  if (!me) return;
  const Figure *used[3] = {};
  while (ntags < 3) {
    const Figure *best = nullptr;
    float near = 1e9f;
    for (int i = 0; i < nfigs; i++) {
      const Figure &f = figs[i];
      if (f.kind != 'H' || f.left || !f.name[0]) continue;
      bool again = false;
      for (int k = 0; k < ntags; k++) again |= !strcmp(used[k]->name, f.name);
      const float d = fabsf(f.fx - me->fx) + fabsf(f.fy - me->fy);
      if (!again && d < near) near = d, best = &f;
    }
    if (!best) return;
    used[ntags] = best;
    static const uint8_t BY_THREAT[4] = {GREY, WHITE, YELLOW, LIGHTRED};
    Tag t;
    t.text = best->name, t.w = width(SMALL, best->name) + 10;
    t.x = std::max(2, std::min(W - 2 - t.w, (int) best->fx - cx + 16 - t.w / 2));
    const Slot &s = slots[best->slot];
    t.y = (int) best->fy - cy + std::min<int>(0, s.y) - 18;
    t.colour = ink[BY_THREAT[best->threat & 3]];
    bool clash = true;
    for (int below = 0; below < 2 && clash; below++) {
      if (below) t.y = (int) best->fy - cy + 35;
      clash = t.y < TOP_H - 4 || t.y > LOW_Y - 16;
      for (int k = 0; k < ntags; k++) clash |= overlap(t, tags[k]);
    }
    if (clash) t.w = 0;
    tags[ntags++] = t;
  }
}

inline void paint_figure(const Figure &f, int cx, int cy, uint32_t now) {
  const Slot &s = slots[f.slot];
  if (!s.w) return;
  int x = (int) lrintf(f.fx) - cx, y = (int) lrintf(f.fy) - cy, strength = 32, amount = 0;
  uint16_t tint = 0xFFFF;
  const uint32_t age = now - f.born;
  if (age < 200) strength = age * 32 / 200;
  if (f.hit && now - f.hit < 320) {
    const int t = now - f.hit;
    tint = t < 90 ? 0xFFFF : px::hex(0xFF2A18);
    amount = t < 90 ? 24 : 18 - (t - 90) * 18 / 230;
    x += t < 200 ? (t / 40 % 2 ? 2 : -2) : 0;
  }
  if (f.left) {
    const int t = now - f.left, all = f.killed ? 600 : 200;
    strength = std::max(0, 32 - t * 32 / all);
    if (f.killed) tint = t < 120 ? 0xFFFF : px::hex(0xFF3A1C), amount = t < 120 ? 26 : 18;
  }
  place_picture(s, x + s.x, y + s.y + (f.left ? 0 : f.bob), strength, tint, amount);
  const float left = f.kind == 'P' ? std::max(0, hp) / (float) std::max(1, hp_max) : HURT_LEFT[std::min<int>(5, f.hurt)];
  if ((left < 1 || f.kind == 'P') && !f.left && f.kind != 'N') {  // the player's always shows: it marks who to follow
    fill(x + 2, y + 28, 28, 5, 0);
    const int w = std::max(1, (int) (26 * left + 0.5f));
    fill(x + 3, y + 29, 26, 3, px::hex(0x50181A));
    fill(x + 3, y + 29, w, 3, left > 0.6f ? px::hex(0x62D84A) : left > 0.35f ? px::hex(0xFFC83C) : px::hex(0xFF4030));
  }
}

inline void paint_band(int b, int cx, int cy, uint32_t now, int fade) {
  band_y = b * BAND;
  if (!have_game) memset(band, 0, W * BAND * 2);
  else {
    copy_level(wrap(cx, LW), wrap(cy + band_y, LW));
    for (int i = 0; i < nfigs; i++) {
      const Figure &f = figs[order[i]];
      if (f.kind == 'P') glow_at((int) lrintf(f.fx) - cx + 16, (int) lrintf(f.fy) - cy + 22);
    }
    for (int i = 0; i < nfigs; i++) {
      const Figure &f = figs[order[i]];
      if (f.bottom >= band_y && f.top < band_y + BAND) paint_figure(f, cx, cy, now);
    }
    if (novers) {
      const int y0 = (cy + band_y) >> 5, y1 = (cy + band_y + BAND - 1) >> 5;
      for (int y = y0; y <= y1; y++)
        for (int x = cx >> 5; x <= (cx + W - 1) >> 5; x++) {
          const Square &q = square(x, y);
          if (q.over) {
            const Slot &s = slots[q.id[q.n]];
            place_picture(s, x * CELL - cx + s.x, y * CELL - cy + s.y, 32, 0, 0);
          }
        }
    }
    for (int i = 0; i < nbolts; i++) {
      const Bolt &k = bolts[i];
      if (!k.drawn) continue;
      const Slot &s = slots[k.slot];
      const int age = now - k.t0, left = k.ms - age;
      place_picture(s, k.x * CELL - cx + s.x, k.y * CELL - cy + s.y, std::max(0, std::min(32, left * 32 / 120)), 0, 0);
    }
    if (page == TV) {
      for (int i = 0; i < ntags; i++)
        if (tags[i].w && tags[i].y < band_y + BAND && tags[i].y + 16 > band_y) {
          fill(tags[i].x, tags[i].y, tags[i].w, 16, 0, 20);
          say_here(SMALL, tags[i].x + 5, tags[i].y + 12, tags[i].text, tags[i].colour, 32);
        }
      for (const Number &n : numbers) {
        const int age = now - n.t0;
        if (!n.amount || age >= NUMBER_MS) continue;
        for (int i = 0; i < nfigs; i++) {
          if (figs[i].kind != 'P') continue;
          char buf[16];
          snprintf(buf, sizeof buf, "%+d", n.amount);
          const int x = (int) figs[i].fx - cx + 16 - width(MID, buf) / 2, y = (int) figs[i].fy - cy - 4 - age * 26 / NUMBER_MS;
          if (y + 4 < band_y || y - 16 > band_y + BAND) continue;
          const int how = std::min(32, (NUMBER_MS - age) * 32 / 400);
          for (int k = 0; k < 4; k++) say_here(MID, x + (k == 0) - (k == 1), y + (k == 2) - (k == 3), buf, 0, how);
          say_here(MID, x, y, buf, n.amount < 0 ? px::hex(0xFF5A48) : px::hex(0x8CF07A), how);
        }
      }
    }
  }
  if (page == TV && !over_title.empty() && band_y >= 144 && band_y < 288)
    for (int i = 0; i < W * BAND; i++) band[i] = scale(band[i], 9);
  letter_band(fade);
  if (page == CARD)
    for (int i = 0; i < nfigs; i++)
      if (figs[i].kind == 'P') {
        const Slot &s = slots[figs[i].slot];
        big_picture(s, PORTRAIT_X + s.x * 4, PORTRAIT_Y + s.y * 4, 4);
      }
  push_band();
}

// ---- moving things on --------------------------------------------------------------------------------------------------------
inline uint32_t frames = 0, busy_frames = 0, busy_ms = 0, paint_us = 0, last_busy = 0, bands = 0;

inline void paint(uint32_t now) {
  draw_ui();
  // The level, a share of it each frame so that a new one doesn't stop the picture.
  for (int i = 0, n = 0; nstale > 0 && i < WIN * WIN && n < 130; i++) {
    static int at = 0;
    at = (at + 1) % (WIN * WIN);
    if (!squares[at].stale) continue;
    draw_square(at % WIN, at / WIN), n++;
    const int y = wrap(at / WIN * CELL - (int) lrintf(camy), LW);  // where that is on the screen, if it is
    if (y < H) spoil_rows(y, y + CELL - 1);
    else if (y > LW - CELL) spoil_rows(0, y + CELL - 1 - LW);
  }
  int fade = 32;
  if (now - fade_t0 < 420) fade = std::max(0, (int) (now - fade_t0) - 60) * 32 / 360, dirty = 0xFFFFFFFF;
  else if (now - fade_t0 < 600) dirty = 0xFFFFFFFF;
  // The view.
  const int ox = (int) lrintf(camx), oy = (int) lrintf(camy);
  const float t = cam_ms ? std::min(1.0f, (now - cam_t0) / (float) cam_ms) : 1;
  const float e = camera ? t : t * t * (3 - 2 * t);
  camx = from_x + (to_x - from_x) * e, camy = from_y + (to_y - from_y) * e;
  const int cx = (int) lrintf(camx), cy = (int) lrintf(camy);
  if (cx != ox || cy != oy) dirty = 0xFFFFFFFF;
  // Figures: glide, breathe, flash, leave.
  for (int i = 0; i < nfigs; i++) {
    Figure &f = figs[i];
    if (f.left && now - f.left > (f.killed ? 600u : 200u)) {
      spoil_rows(f.top, f.bottom);
      figs[i--] = figs[--nfigs];
      continue;
    }
    const float was_x = f.fx, was_y = f.fy;
    const float g = f.ms ? std::min(1.0f, (now - f.t0) / (float) f.ms) : 1;
    f.fx = f.sx + (f.x * CELL - f.sx) * g, f.fy = f.sy + (f.y * CELL - f.sy) * g;
    const int8_t was = f.bob;
    f.bob = f.still || f.left || g < 1 ? 0 : ((now + (uint32_t) f.id * 377) / 560) % 2 ? -1 : 0;
    const Slot &s = slots[f.slot];
    const int reach = f.kind == 'P' ? GLOW : 0, y = (int) lrintf(f.fy) - cy;
    const int top = y + std::min<int>(s.y, 0) - 2 - (reach ? reach - 22 : 0), bottom = y + 34 + (reach ? reach - 12 : 0);
    const bool busy = f.left || now - f.born < 260 || (f.hit && now - f.hit < 380);
    if (was_x != f.fx || was_y != f.fy || cy != oy) spoil_rows(f.top, f.bottom), spoil_rows(top, bottom);
    else if (was != f.bob || busy) spoil_rows(y + std::min<int>(s.y, 0) - 2, y + 34);
    f.top = top, f.bottom = bottom;
  }
  for (int i = 0; i < nfigs; i++) {  // those further up first
    int k = i;
    for (; k > 0 && figs[order[k - 1]].fy > figs[i].fy; k--) order[k] = order[k - 1];
    order[k] = i;
  }
  for (int i = 0; i < nbolts; i++) {
    Bolt &b = bolts[i];
    const int age = (int32_t) (now - b.t0);
    const bool on = age >= 0 && age < b.ms;
    if (on || b.drawn) spoil_rows(b.y * CELL - cy, b.y * CELL - cy + 31);
    b.drawn = on;
    if (age >= b.ms) bolts[i--] = bolts[--nbolts];
  }
  for (Number &n : numbers)
    if (n.amount) {
      for (int i = 0; i < nfigs; i++)
        if (figs[i].kind == 'P') spoil_rows((int) figs[i].fy - cy - 50, (int) figs[i].fy - cy + 2);
      if (now - n.t0 >= NUMBER_MS) n.amount = 0;
    }
  Tag was[3];
  const int nwas = ntags;
  memcpy(was, tags, sizeof was);
  place_tags(cx, cy);
  for (int i = 0; i < std::max(nwas, ntags); i++) {
    const bool same = i < nwas && i < ntags && was[i].x == tags[i].x && was[i].y == tags[i].y && was[i].w == tags[i].w &&
                      was[i].text == tags[i].text && was[i].colour == tags[i].colour;
    if (same) continue;
    if (i < nwas) spoil_rows(was[i].y, was[i].y + 16);
    if (i < ntags) spoil_rows(tags[i].y, tags[i].y + 16);
  }
  if (fabsf(shown_hp - hp) > 0.4f) {
    shown_hp = shown_hp < hp ? hp : std::max<float>(hp, shown_hp - std::max(0.3f, hp_max * 0.012f));
    dirty_bars = true;
  }
  const uint32_t todo = dirty & 0x3FFFFFFF;
  dirty = 0;
  if (!todo) {
    last_busy = 0;
    return;
  }
  const uint32_t t0 = esphome::micros();
  for (int b = 0; b < H / BAND; b++)
    if (todo >> b & 1) paint_band(b, cx, cy, now, fade), bands++;
  frames++;
  paint_us = (paint_us * 7 + (esphome::micros() - t0)) / 8;
  if (last_busy) busy_frames++, busy_ms += now - last_busy;
  last_busy = now;
}

// ---- lines from the PC ----------------------------------------------------------------------------------------------------------
inline void take_squares(const std::string *f) {
  int x = atoi(f[1].c_str()), y = atoi(f[2].c_str()), n = atoi(f[3].c_str());
  const int got = unbase64(f[4].c_str(), f[4].size(), scratch, SCRATCH);
  for (int at = 0; n > 0 && at + 2 <= got; n--, x++) {
    Square &s = square(x, y), old = s;
    const int count = scratch[at] & 7, over = scratch[at] >> 3 & 1;
    if (at + 2 + 2 * (count + over) > got) break;
    s.n = count, s.over = over, s.dim = scratch[at] >> 4 & 3, s.flash = scratch[at + 1] & 15;
    at += 2;
    for (int i = 0; i < count + over; i++, at += 2) s.id[i] = std::min(scratch[at] | scratch[at + 1] << 8, nsmall + nbig - 1);
    novers += s.over - old.over;
    if (s.over || old.over) dirty = 0xFFFFFFFF;
    spoil(s);
    if (light_of(s) != light_of(old))
      for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) spoil(square(x + i, y + j));
  }
}
inline void take_figures(const std::string &data, size_t at, size_t end, int ms) {
  const uint32_t now = esphome::millis();
  const bool fresh = nfigs == 0;
  for (int i = 0; i < nfigs; i++) figs[i].listed = false;
  while (at < end) {
    size_t stop = std::min(end, data.find(';', at));
    int v[8] = {};
    char kind = 'H';
    std::string who;
    size_t p = at;
    for (int i = 0; i < 9 && p <= stop; i++) {
      size_t q = std::min(stop, data.find(',', p));
      if (i == 4) kind = data[p];
      else if (i == 8) who = data.substr(p, stop - p);
      else v[i] = atoi(data.c_str() + p);
      p = q + 1;
    }
    at = stop + 1;
    if (v[3] < 0 || v[3] >= nsmall + nbig) continue;
    Figure *f = nullptr;
    for (int i = 0; i < nfigs && !f; i++)
      if (figs[i].id == v[0] && !figs[i].left) f = figs + i;
    if (!f) {
      if (nfigs >= MAXF) continue;
      f = figs + nfigs++;
      memset(f, 0, sizeof *f);
      f->id = v[0], f->x = v[1], f->y = v[2];
      f->fx = f->sx = v[1] * CELL, f->fy = f->sy = v[2] * CELL;
      f->born = fresh ? now - 1000 : now;
    } else if (f->x != v[1] || f->y != v[2]) {
      const bool near = abs(f->x - v[1]) <= 3 && abs(f->y - v[2]) <= 3;
      f->x = v[1], f->y = v[2];
      if (near) f->sx = f->fx, f->sy = f->fy, f->ms = ms;
      else f->sx = v[1] * CELL, f->sy = v[2] * CELL, f->ms = 0, f->born = now;  // blinked or was carried off
      f->t0 = now;
    }
    if (v[5] > f->hurt) f->hit = now;
    if (f->slot != v[3] || f->hurt != v[5]) spoil_rows(f->top, f->bottom);
    f->slot = v[3], f->kind = kind, f->hurt = v[5], f->threat = v[6], f->still = v[7], f->listed = true;
    snprintf(f->name, sizeof f->name, "%s", who.c_str());
  }
  for (int i = 0; i < nfigs; i++)
    if (!figs[i].listed && !figs[i].left) figs[i].left = now;
}
inline void forget_level() {
  for (int i = 0; i < WIN * WIN; i++) squares[i] = Square{};
  memset(level, 0, LW * LW * 2);
  nstale = novers = nfigs = nbolts = ntags = 0;
  for (Number &n : numbers) n.amount = 0;
  fade_t0 = esphome::millis();
  dirty = 0xFFFFFFFF;
}
inline void take_health(const std::string *f) {
  const int was = hp, old_max = hp_max;
  hp = atoi(f[1].c_str()), hp_max = atoi(f[2].c_str()), poison = atoi(f[3].c_str());
  mp = atoi(f[4].c_str()), mp_max = atoi(f[5].c_str());
  const int level_was = xl;
  xl = atoi(f[6].c_str()), progress = atoi(f[7].c_str()), turn = atoi(f[8].c_str());
  dirty_bars = true;
  if (xl != level_was) dirty_top = true;
  if (!have_game || changing) {
    shown_hp = hp;
    return;
  }
  const uint32_t now = esphome::millis();
  // Losses always show; healing only when it is more than the slow natural kind.
  if (hp < was || hp - was >= std::max(5, hp_max / 10)) {
    if (old_max > 1) numbers[next_number] = {hp - was, now}, next_number = (next_number + 1) % 4;
  }
  for (int i = 0; i < nfigs; i++)
    if (figs[i].kind == 'P') {
      if (hp < was) figs[i].hit = now;
      if (hp != was) spoil_rows(figs[i].top, figs[i].bottom);
    }
}

inline void update(const std::string &data) {
  static std::string f[9];
  Lock lock;
  rx_ms = esphome::millis();
  for (size_t p = 0; p < data.size();) {
    size_t end = std::min(data.size(), data.find('\n', p));
    const char kind = data[p];
    if (kind == 'A') {
      const size_t t = data.find('\t', p + 2);
      if (t < end) take_figures(data, t + 1, end, std::max(0, atoi(data.c_str() + p + 2)));
      quiet_s = 0;
      p = end + 1;
      continue;
    }
    const int n = px::split(data.substr(p, end - p), f, 9);
    p = end + 1;
    if (kind == 'T' && n > 6)
      take_picture(atoi(f[1].c_str()), atoi(f[2].c_str()), atoi(f[3].c_str()), atoi(f[4].c_str()), atoi(f[5].c_str()),
                   f[6].c_str(), f[6].size());
    else if (kind == 'W' && n > 4) take_squares(f);
    else if (kind == 'R') forget_level();
    else if (kind == 'C' && n > 3) {
      to_x = atoi(f[1].c_str()) * CELL, to_y = atoi(f[2].c_str()) * CELL;
      cam_ms = atoi(f[3].c_str()), cam_t0 = rx_ms;
      if (cam_ms) from_x = camx, from_y = camy;
      else from_x = to_x, from_y = to_y;
    } else if (kind == 'K' && n > 1) {
      for (int i = 0, id = atoi(f[1].c_str()); i < nfigs; i++)
        if (figs[i].id == id && !figs[i].left) figs[i].killed = true, figs[i].left = rx_ms;
    } else if (kind == 'X' && n > 1) {
      for (size_t a = 0; a < f[1].size() && nbolts < MAXB;) {
        int v[5] = {};
        const char *c = f[1].c_str() + a;
        for (int &x : v) {
          char *q;
          x = strtol(c, &q, 10);
          c = *q == ',' ? q + 1 : q;
        }
        if (v[2] >= 0 && v[2] < nsmall + nbig)
          bolts[nbolts++] = {(int16_t) v[0], (int16_t) v[1], (int16_t) v[2], (uint16_t) std::max(1, v[4]), rx_ms + v[3], false};
        a = std::min(f[1].size(), f[1].find(';', a)) + 1;
      }
    } else if (kind == 'S' && n > 8) take_health(f);
    else if (kind == 'H' && n > 4) {
      if (!have_game || changing || name != f[1]) {
        dirty_ui = true;
        shown_hp = hp;
        for (Number &k : numbers) k.amount = 0;
      }
      name = f[1], character = f[2], place = f[3], server = f[4];
      have_game = true, changing = false, dirty_top = true;
    } else if (kind == 'M' && n > 1) {
      nmessages = 0;
      for (size_t a = 0; a < f[1].size() && nmessages < MAXM;) {
        const size_t b = std::min(f[1].size(), f[1].find('|', a));
        messages[nmessages++] = f[1].substr(a, b - a);
        a = b + 1;
      }
      dirty_messages = true;
    } else if (kind == 'E') {
      over_title = n > 1 ? f[1] : "", over_text = n > 2 ? f[2] : "";
      over_until = rx_ms + (n > 3 ? atoi(f[3].c_str()) * 1000 : 0) + 20000;  // the PC clears it; this is in case it can't
      dirty_middle = dirty_top = true;
    } else if (kind == 'Z') {
      status = n > 1 ? f[1] : "";
      dirty_top = true;
      if (!have_game) dirty_middle = true;
    } else if (kind == 'N' && n > 1) {
      quiet_s = atoi(f[1].c_str()), quiet_at = rx_ms;
      dirty_top = true;
    } else if (kind == 'L') {
      if (n > 6) {
        const int i = atoi(f[1].c_str());
        if (i >= 0 && i < 8) rows[i] = {f[2], f[3], f[4], f[5], f[6] == "1"};
      } else if (n > 2) nrows = std::max(0, std::min(8, atoi(f[1].c_str()))), automatic = f[2] == "1";
      if (page == LIST) dirty_ui = true;
    } else if (kind == 'D') {
      if (n > 3) {
        const int i = atoi(f[1].c_str());
        if (i >= 0 && i < MAXD) labels[i] = f[2], values[i] = f[3];
      } else if (n > 1) nvalues = std::max(0, std::min(MAXD, atoi(f[1].c_str())));
      if (page == CARD) dirty_ui = true;
    } else if (kind == 'Q' && n > 5) {
      const int w = atoi(f[1].c_str()), h = atoi(f[2].c_str()), got = unbase64(f[5].c_str(), f[5].size(), scratch, SCRATCH);
      if (w > 0 && h > 0 && w <= 80 && h <= 70 && got >= (w + 1) / 2 * h) {
        map_w = w, map_h = h, map_x = atoi(f[3].c_str()), map_y = atoi(f[4].c_str());
        for (int j = 0; j < h; j++)
          for (int i = 0; i < w; i++) {
            const uint8_t v = scratch[j * ((w + 1) / 2) + i / 2];
            map[j * w + i] = i & 1 ? v & 15 : v >> 4;
          }
      }
      if (page == CARD) dirty_ui = true;
    }
    if (kind == 'S' || kind == 'X') quiet_s = 0;
  }
}

// What the PC needs to know: "boot page camera switch small big count request".
inline std::string report() {
  static const char *PAGES[3] = {"tv", "list", "card"};
  char buf[96];
  snprintf(buf, sizeof buf, "%08x %s %s %d %d %d %d %s", (unsigned) boot_id, PAGES[page], camera ? "follow" : "still", STAYS[stay],
           nsmall, nbig, asked, request.c_str());
  return buf;
}

// ---- touch --------------------------------------------------------------------------------------------------------------------------
inline void open_page(int p) {
  page = p, page_ms = esphome::millis(), dirty_ui = true;
  if (p == LIST) nrows = -1;
}
inline bool on(const Choice &c, int line, int x, int y) {
  const int top = SET_Y + line * SET_H;
  return x >= c.x - 5 && x < c.x + c.w + 5 && y >= top && y < top + SET_H;
}
inline void list_tap(int x, int y) {
  page_ms = esphome::millis();
  const int i = (y - ROW_Y) / ROW_H;
  if (y >= ROW_Y && i < nrows && i < 8) {
    char buf[8];
    snprintf(buf, sizeof buf, "row%d", i);
    ask(buf);
    if (!rows[i].here) changing = true;
    automatic = false;
    return open_page(TV);
  }
  if (on(PICKS[0], 0, x, y)) ask("auto"), automatic = true;
  for (int k = 0; k < 2; k++)
    if (on(VIEWS[k], 1, x, y)) camera = k, save();
  for (int k = 0; k < 3; k++)
    if (on(STAY_FOR[k], 2, x, y)) stay = k, save();
  if (y < ROW_Y) return open_page(TV);
  dirty_ui = true;
}
inline void handle_touch() {
  const px::Event e = px::poll();
  const uint32_t now = esphome::millis();
  if (page != TV && now - page_ms > 90000) return open_page(TV);
  if (e == px::NONE) return;
  if (page == LIST) {
    if (e == px::TAP) list_tap(px::event_x, px::event_y);
    else open_page(TV);
  } else if (e == px::HOLD) open_page(LIST);
  else if (page == CARD) open_page(TV);
  else if (!have_game) return;
  else if (e == px::TAP) nvalues = 0, map_w = 0, open_page(CARD);
  else if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    ask(e == px::SWIPE_LEFT ? "next" : "prev");
    changing = true, dirty_top = true;
  }
}

inline void frame() {
  const uint32_t now = esphome::millis();
  static uint32_t second = 0, rate_ms = 0;
  {
    Lock lock;
    handle_touch();
    if (now - second >= 1000) {  // the clock of a pause, and what goes stale by itself
      second = now;
      static std::string was;
      int colour;
      char buf[24];
      const std::string is = state_text(colour, buf);
      if (is != was) dirty_top = true, dirty_middle |= !have_game, was = is;
      if (!over_title.empty() && (int32_t) (now - over_until) > 0) over_title.clear(), dirty_middle = true;
    }
#ifndef ESP_PLATFORM
    paint(now);
#endif
  }
  if (now - rate_ms >= 20000) {
#ifdef ESP_PLATFORM
    ESP_LOGI("dungeontv", "%.1f frames/s while moving (%u of them, %.1f bands each), %.1f ms to draw, %d figures, %d squares waiting, internal free %u, PSRAM free %u",
             busy_ms ? busy_frames * 1000.0f / busy_ms : 0.0f, (unsigned) busy_frames, frames ? bands / (float) frames : 0.0f,
             paint_us / 1000.0f, nfigs, nstale, (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
#endif
    rate_ms = now, frames = bands = busy_frames = busy_ms = 0;
  }
}

#ifdef ESP_PLATFORM
inline void paint_task(void *) {
  for (;;) {
    const uint32_t t0 = esphome::millis();
    xSemaphoreTake(mtx, portMAX_DELAY);
    paint(t0);
    xSemaphoreGive(mtx);
    const uint32_t took = esphome::millis() - t0;
    vTaskDelay(pdMS_TO_TICKS(took < 31 ? 33 - took : 2));  // 30 frames a second at most
  }
}
#endif

inline void init() {
  band = (uint16_t *) fast_alloc(W * BAND * 2);
  tile = (uint16_t *) fast_alloc(CELL * CELL * 2);
  shade_row = (uint8_t *) fast_alloc(H);
  glow = (uint8_t *) fast_alloc(GLOW * GLOW * 2 / 16 + 2);
  figs = (Figure *) fast_alloc(MAXF * sizeof(Figure));
  order = (uint8_t *) fast_alloc(MAXF);
  squares = (Square *) fast_alloc(WIN * WIN * sizeof(Square));
  scratch = (uint8_t *) fast_alloc(SCRATCH);
  bolts = (Bolt *) slow_alloc(MAXB * sizeof(Bolt));
  map = (uint8_t *) slow_alloc(80 * 70);
  ui = (uint8_t *) slow_alloc(W * H);
  level = (uint16_t *) slow_alloc(LW * LW * 2);
  for (int i = 0; i < GLOW * GLOW * 2 / 16 + 2; i++) {
    const float d = sqrtf(i * 16.0f) / GLOW;
    glow[i] = d >= 1 ? 0 : (uint8_t) (46 * (1 - d) * (1 - d) * (1 + 2 * d));
  }
  for (int i = 0; i < 16; i++) ink[i] = px::hex(INK_RGB[i]);
  // As many picture slots as the PSRAM allows, a reserve left for everything else. The PC is told how many.
  static const int WANT_SMALL = 640, WANT_BIG = 160;
  slots = (Slot *) slow_alloc((WANT_SMALL + WANT_BIG) * sizeof(Slot));
#ifdef ESP_PLATFORM
  const int room = (int) heap_caps_get_free_size(MALLOC_CAP_SPIRAM) - 400000;
#else
  const int room = 1 << 30;
#endif
  nbig = WANT_BIG;
  nsmall = std::max(160, std::min(WANT_SMALL, (room - nbig * BIG_PX * 3) / (SMALL_PX * 3 + 64)));
  uint8_t *a = (uint8_t *) slow_alloc((size_t) nsmall * SMALL_PX * 3), *b = (uint8_t *) slow_alloc((size_t) nbig * BIG_PX * 3);
  for (int i = 0; i < nsmall + nbig; i++) {
    const int n = i < nsmall ? SMALL_PX : BIG_PX;
    uint8_t *&from = i < nsmall ? a : b;
    slots[i].c = (uint16_t *) from, slots[i].a = from + 2 * n;
    from += 3 * n;
  }
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save v{};
  if (pref.load(&v) && v.magic == MAGIC) camera = v.camera % 2, stay = v.stay % 3;
  boot_id = esp_random();
  rx_ms = esphome::millis();
#ifdef ESP_PLATFORM
  mtx = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(paint_task, "dungeontv", 6144, nullptr, 1, nullptr, 0);
#endif
}

}  // namespace dungeontv
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
