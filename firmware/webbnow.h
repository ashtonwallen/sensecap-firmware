// Webb Now: what the James Webb Space Telescope is looking at, as a survey picture of that piece of sky with the
// instrument's field drawn on it at its real size and angle.
//
// On its own the screen goes round: the map of the whole sky with the week's targets, the target's surroundings in visible
// and infrared light, then the instrument's field close up in both. Each step is a cut that grows out of the place it shows
// next, or a wipe between the two kinds of light. In between, a light runs round the field while Webb is observing.
// Touch: tap = details; swipe left/right = the next or earlier target, up/down = back to now; hold = menu (view, light,
// speed), kept across restarts.
// Data: companion/sensecap/webbnow.py through the set_webbnow action (the lines are described there). With the week's list
// on board the screen keeps going without the PC; only new pictures need it.
//
// How it is drawn. Two whole pictures live in PSRAM: the one on the panel and the one being made ready, a band of rows each
// frame. A change then only copies the strip that changes this frame from the second picture to the panel. Whatever moves
// (the light on the field, the rings on the map, the end of the bar) is drawn on a small copy of its surroundings in
// internal RAM and sent as one small rectangle.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "webbnow_art.h"
#include "esphome/core/preferences.h"
#ifdef ESP_PLATFORM
#include "esphome/core/log.h"
#pragma GCC push_options
#pragma GCC optimize("O2")
#endif
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace webbnow {
using namespace px;
static const float TAU = 6.2831853f;

inline void *slow_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}

// ---- data ----------------------------------------------------------------------------------------------------------
static const int MAX_STAYS = 64, MAX_PICS = 12;
static const size_t PIC_BYTES = W * H * 2;
struct Stay {
  bool have;
  uint32_t begin, on, end;  // the turn starts, observing starts, observing ends
  char state;               // D done, P planned, C calibration
  int16_t x, y;             // on the map, tenths of a pixel; -1 without a position
  char name[40], instr[32], kind[32], con[24];
  char d[520];              // the details line as it came
  char set[8];              // its set of pictures
  float wide, close;        // their widths, arcminutes
  char shapes[2][1800];     // the fields on the wide and the close picture
};
inline Stay *stays = nullptr;
inline int nstays = 0;
struct Pic {
  char set[8], id[8], label[128];
  int8_t slot;  // -1: free
  bool ready;
  uint32_t got;
  uint16_t *px;
};
inline Pic pics[MAX_PICS];
inline int npics = 0;
inline std::string status;
inline int late_min = 0;
inline uint32_t known_at = 0;            // end of the last visit STScI has reported
inline float sun[3] = {0, 0, 0};
inline bool have_sun = false;
inline uint32_t clock_base = 0, clock_ms = 0, rx_ms = 0;
inline uint32_t version = 1;             // counts every change of the data
inline uint32_t unix_now() { return clock_base ? clock_base + (esphome::millis() - clock_ms) / 1000 : 0; }

struct Save {
  uint32_t magic;
  uint8_t view, light, pace, spare;
};
static const uint32_t MAGIC = 0x5EBB0001;
inline esphome::ESPPreferenceObject pref;
enum { TOUR, ONLY_MAP, ONLY_WIDE, ONLY_CLOSE, NVIEWS };
enum { BOTH, VISIBLE, INFRARED, NLIGHTS };
static const char *const VIEWS[] = {"Tour", "Map", "Wide", "Close"};
static const char *const LIGHTS[] = {"Both", "Visible", "Infrared"};
static const char *const PACES[] = {"Slow", "Normal", "Fast"};
inline int view_set = TOUR, light_set = BOTH, pace = 1;
inline void save() {
  Save s{MAGIC, (uint8_t) view_set, (uint8_t) light_set, (uint8_t) pace, 0};
  pref.save(&s);
}

inline void copy_text(char *to, size_t size, const std::string &s) {
  size_t n = std::min(size - 1, s.size());
  memcpy(to, s.data(), n);
  to[n] = 0;
}
inline bool placed(int i) { return i >= 0 && i < nstays && stays[i].have && stays[i].x >= 0; }
inline int current() {
  const uint32_t t = unix_now();
  if (!t) return -1;
  for (int i = 0; i < nstays; i++)
    if (stays[i].have && stays[i].end > t) return i;
  return -1;
}
inline int next_placed(int i, int step) {
  for (i += step; i >= 0 && i < nstays; i += step)
    if (placed(i)) return i;
  return -1;
}
inline int browse = -1;                  // the target chosen by swiping, -1: now
inline uint32_t browse_ms = 0;
// The target whose pictures are shown: the chosen one, else the current one, else (calibrations) the next that has a place.
inline int subject() {
  if (browse >= 0) return browse;
  const int c = current();
  return c < 0 || placed(c) ? c : next_placed(c, 1);
}
inline Pic *find_pic(const char *set, int slot) {
  for (int i = 0; i < npics; i++)
    if (pics[i].slot == slot && !strcmp(pics[i].set, set)) return &pics[i];
  return nullptr;
}
inline Pic *whole_pic(const char *set, int slot) {  // only one that has arrived completely
  Pic *p = find_pic(set, slot);
  return p && p->ready ? p : nullptr;
}
inline Pic *ready_pic(int stay, int slot) {
  return placed(stay) && stays[stay].set[0] ? whole_pic(stays[stay].set, slot) : nullptr;
}
// The sets worth having, the most wanted first: on screen, now, next.
inline int wanted(const char *out[3]) {
  int n = 0;
  auto add = [&](int i) {
    if (!placed(i) || !stays[i].set[0]) return;
    for (int k = 0; k < n; k++)
      if (!strcmp(out[k], stays[i].set)) return;
    if (n < 3) out[n++] = stays[i].set;
  };
  const int c = current();
  add(subject());
  add(c);
  int k = c;
  for (int j = 0; j < 3 && n < 3 && c >= 0 && (k = next_placed(k, 1)) >= 0; j++) add(k);
  return n;
}
inline std::string report() {
  const char *w[3];
  const int n = wanted(w);
  std::string s = "w";
  // no more sets than there is room for
  for (int i = 0; i < n && (i + 1) * 4 <= npics; i++) s += (i ? "," : "") + std::string(w[i]);
  s += " h";
  bool first = true;
  for (int i = 0; i < npics; i++)
    if (pics[i].slot >= 0 && pics[i].ready) s += (first ? "" : ",") + std::string(pics[i].set) + char('0' + pics[i].slot), first = false;
  return s;
}
// Room for a picture: a free place, else the one of a set nobody wants, else of the least wanted set.
inline Pic *room_for(const char *set) {
  const char *w[3];
  const int n = wanted(w);
  Pic *best = nullptr;
  int worst = -1;
  for (int i = 0; i < npics; i++) {
    Pic &p = pics[i];
    if (p.slot < 0) return &p;
    int rank = 10;
    for (int k = 0; k < n; k++)
      if (!strcmp(w[k], p.set)) rank = k;
    if (!strcmp(set, p.set)) continue;
    if (rank > worst) worst = rank, best = &p;
  }
  return best;
}
inline void take_picture(const std::string &data, size_t start, size_t end) {
  std::string f[7];
  if (split(data.substr(start, end - start), f, 7) < 7 || end >= data.size()) return;
  const int slot = atoi(f[2].c_str());
  const uint32_t at = strtoul(f[4].c_str(), nullptr, 10), total = strtoul(f[5].c_str(), nullptr, 10);
  if (total != PIC_BYTES || slot < 0 || slot > 3 || f[1].size() > 7) return;
  Pic *p = find_pic(f[1].c_str(), slot);
  if (at == 0) {
    if (!p) p = room_for(f[1].c_str());
    if (!p) return;
    copy_text(p->set, sizeof(p->set), f[1]), copy_text(p->id, sizeof(p->id), f[3]), copy_text(p->label, sizeof(p->label), f[6]);
    p->slot = slot, p->got = 0, p->ready = false;
  }
  if (!p || p->got != at || p->ready || f[3] != p->id) return;
  const uint8_t *c = (const uint8_t *) data.data() + end + 1;
  size_t n = (data.size() - end - 1) / 4 * 3;
  n = std::min<size_t>(n, total - at);
  uint8_t *o = (uint8_t *) p->px + at, *stop = o + n;
  for (; o + 3 <= stop; c += 4, o += 3) {
    const uint32_t v = (uint32_t) (c[0] - 48) << 18 | (uint32_t) (c[1] - 48) << 12 | (uint32_t) (c[2] - 48) << 6 | (c[3] - 48);
    o[0] = v >> 16, o[1] = v >> 8, o[2] = v;
  }
  p->got = at + n;
  if (p->got >= total) p->ready = true, version++;
}
inline void update(const std::string &data) {
  rx_ms = std::max<uint32_t>(1, esphome::millis());
  std::string f[13];
  for (size_t p = 0; p < data.size();) {
    size_t end = data.find('\n', p);
    if (end == std::string::npos) end = data.size();
    if (end - p > 2 && data[p] == 'p' && data[p + 1] == '\t') return take_picture(data, p, end);
    const std::string line = data.substr(p, end - p);
    const int n = split(line, f, 13);
    p = end + 1;
    version++;
    const int i = n > 1 ? atoi(f[1].c_str()) : -1;
    const bool row = i >= 0 && i < MAX_STAYS;
    if (f[0] == "clock" && n > 1) clock_base = strtoul(f[1].c_str(), nullptr, 10), clock_ms = esphome::millis();
    else if (f[0] == "info" && n > 3) status = f[1], late_min = atoi(f[2].c_str()), known_at = strtoul(f[3].c_str(), nullptr, 10);
    else if (f[0] == "sun" && n > 3) {
      for (int k = 0; k < 3; k++) sun[k] = atof(f[k + 1].c_str());
      have_sun = true;
    } else if (f[0] == "n" && n > 1) nstays = std::max(0, std::min(MAX_STAYS, i));
    else if (f[0] == "t" && row && n > 12) {
      Stay &s = stays[i];
      s.begin = strtoul(f[3].c_str(), nullptr, 10), s.on = strtoul(f[4].c_str(), nullptr, 10);
      s.end = strtoul(f[5].c_str(), nullptr, 10), s.state = f[6].empty() ? 'P' : f[6][0];
      s.x = atoi(f[7].c_str()), s.y = atoi(f[8].c_str());
      copy_text(s.name, sizeof(s.name), f[9]), copy_text(s.instr, sizeof(s.instr), f[10]);
      copy_text(s.kind, sizeof(s.kind), f[11]), copy_text(s.con, sizeof(s.con), f[12]);
      if (s.state == 'C' || s.x < 0) s.set[0] = 0;
      if (s.state == 'C') s.d[0] = 0;
      s.have = true;
    } else if (f[0] == "d" && row) copy_text(stays[i].d, sizeof(stays[i].d), line);
    else if (f[0] == "g" && row && n > 6) {
      Stay &s = stays[i];
      copy_text(s.set, sizeof(s.set), f[2]);
      s.wide = atof(f[3].c_str()), s.close = atof(f[4].c_str());
      for (int k = 0; k < 2; k++) copy_text(s.shapes[k], sizeof(s.shapes[k]), f[5 + k]);
    }
  }
}

// ---- drawing on one of the two pictures --------------------------------------------------------------------------------
inline uint16_t *canvas = nullptr;   // drawn on; only the rows clip0 .. clip1 change
inline int clip0 = 0, clip1 = H;
enum Font { BIG, MID, SMALL, TINY };
enum Side { LEFT, RIGHT, MIDDLE };
inline const Glyph &glyph_of(Font f, int c) {
  return (f == BIG ? WN_FONT_BIG : f == MID ? WN_FONT_MID : f == SMALL ? WN_FONT_SMALL : WN_FONT_TINY)[c];
}
inline const uint8_t *bits_of(Font f) {
  return f == BIG ? WN_BITS_BIG : f == MID ? WN_BITS_MID : f == SMALL ? WN_BITS_SMALL : WN_BITS_TINY;
}
// The next character as its place in the font, -1 for one it doesn't have; 0xC2 starts the degree sign and middle dot.
inline int next_char(const char *&s) {
  const uint8_t c = *s++;
  if (c == 0xC2 && *s) return (uint8_t) *s++ == 0xB0 ? 95 : 96;
  return c >= 32 && c < 127 ? c - 32 : -1;
}
inline int width(const char *s, Font f) {
  int w = 0;
  while (*s) {
    const int c = next_char(s);
    if (c >= 0) w += glyph_of(f, c).step;
  }
  return w;
}
inline uint16_t blend(uint16_t a, uint16_t b, int t) {  // t of 32 towards b
  const uint32_t x = (a | (uint32_t) a << 16) & 0x07E0F81F, y = (b | (uint32_t) b << 16) & 0x07E0F81F;
  const uint32_t m = ((x * (32 - t) + y * t) >> 5) & 0x07E0F81F;
  return m | m >> 16;
}
// Text with its baseline at y. Cut with dots when it is wider than room.
inline void write(int x, int y, const std::string &text, Font f, uint16_t c, Side side = LEFT, int room = 0, bool shadow = false) {
  if (y < clip0 - 2 || y - 40 > clip1) return;
  std::string cut = text;
  if (room && width(cut.c_str(), f) > room) {
    while (!cut.empty() && width((cut + "...").c_str(), f) > room) cut.pop_back();
    while (!cut.empty() && (cut.back() == ' ' || (uint8_t) cut.back() == 0xC2)) cut.pop_back();
    cut += "...";
  }
  const char *s = cut.c_str();
  if (side != LEFT) x -= side == RIGHT ? width(s, f) : width(s, f) / 2;
  for (int pass = shadow ? 0 : 1; pass < 2; pass++) {
    int cx = x + (pass ? 0 : 1);
    const int cy = y + (pass ? 0 : 1);
    for (const char *q = s; *q;) {
      const int k = next_char(q);
      if (k < 0) continue;
      const Glyph &g = glyph_of(f, k);
      const uint8_t *b = bits_of(f) + g.at;
      const int stride = (g.w + 1) / 2;
      for (int j = 0; j < g.h; j++) {
        const int py = cy + g.y + j;
        if (py < clip0 || py >= clip1) continue;
        for (int i = 0; i < g.w; i++) {
          const int a = i & 1 ? b[j * stride + i / 2] & 15 : b[j * stride + i / 2] >> 4;
          const int p = cx + g.x + i;
          if (a && p >= 0 && p < W) canvas[py * W + p] = blend(canvas[py * W + p], pass ? c : 0, a * 32 / 15);
        }
      }
      cx += g.step;
    }
  }
}
inline uint16_t lighter(uint16_t c, int r, int g, int b) {  // adds light, each 0 .. 255
  const int R = std::min(31, (c >> 11) + (r >> 3)), G = std::min(63, ((c >> 5) & 63) + (g >> 2)), B = std::min(31, (c & 31) + (b >> 3));
  return R << 11 | G << 5 | B;
}
struct Tint {
  int r, g, b;
};
static const Tint MAIN = {110, 225, 255}, BESIDE = {255, 168, 70}, TILE = {120, 140, 190}, WHITE = {255, 255, 255};
// A glowing line: bright in the middle, a soft halo around it, and with a dark rim so that it holds on a bright galaxy too.
// It works along the longer side of the slope, so a long line costs no more than its length.
inline void glow_line(float x0, float y0, float x1, float y1, Tint c, float core, float halo) {
  const bool steep = fabsf(y1 - y0) > fabsf(x1 - x0);
  if (steep) std::swap(x0, y0), std::swap(x1, y1);
  if (x0 > x1) std::swap(x0, x1), std::swap(y0, y1);
  const float dx = x1 - x0, k = dx > 0.01f ? (y1 - y0) / dx : 0, slope = 1 / sqrtf(1 + k * k);
  const int reach = halo > 0 ? 7 : 2;
  const int a0 = std::max(0, (int) floorf(x0)), a1 = std::min(W - 1, (int) ceilf(x1));
  for (int a = a0; a <= a1; a++) {
    if (steep && (a < clip0 || a >= clip1)) continue;
    const float mid = y0 + (std::max(x0, std::min(x1, (float) a)) - x0) * k;
    const float end = a < x0 ? 1 - (x0 - a) : a > x1 ? 1 - (a - x1) : 1;
    for (int b = (int) mid - reach; b <= (int) mid + reach; b++) {
      const int x = steep ? b : a, y = steep ? a : b;
      if (x < 0 || x >= W || y < clip0 || y >= clip1) continue;
      const float d = fabsf(b - mid) * slope;
      const float mid_line = std::max(0.0f, std::min(1.0f, 1.35f - d)) * core * end, around = halo * expf(-d * d / 9) * end;
      uint16_t &o = canvas[y * W + x];
      if (halo > 0 && d < 3.5f) o = blend(o, 0, 14 * end * (1 - d / 3.5f));
      if (around > 0.01f) o = blend(o, rgb(c.r, c.g, c.b), around * 20);
      if (mid_line > 0.01f) o = blend(o, rgb(c.r, c.g, c.b), mid_line * 32);
    }
  }
}
inline void dot(float cx, float cy, float r, uint16_t c) {
  for (int y = std::max(clip0, (int) (cy - r - 1)); y <= std::min(clip1 - 1, (int) (cy + r + 1)); y++)
    for (int x = std::max(0, (int) (cx - r - 1)); x <= std::min(W - 1, (int) (cx + r + 1)); x++) {
      const float a = r + 0.5f - sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy));
      if (a > 0) canvas[y * W + x] = blend(canvas[y * W + x], c, std::min(1.0f, a) * 32);
    }
}
inline void box(int x, int y, int w, int h, uint16_t c) {
  for (int j = std::max(clip0, y); j < std::min(clip1, y + h); j++)
    for (int i = std::max(0, x); i < std::min(W, x + w); i++) canvas[j * W + i] = c;
}

// The fields as they came: "mNIRCam:x,y,...;pMIRI:...", in quarter pixels.
static const int MAX_CORNERS = 12;
struct Outline {
  char kind, name[16];
  int n;
  float x[MAX_CORNERS], y[MAX_CORNERS];
};
template <class F> inline void each_outline(const char *s, F f) {
  while (*s) {
    Outline o{};
    o.kind = *s++;
    int k = 0;
    while (*s && *s != ':' && *s != ';') {
      if (k < 15) o.name[k++] = *s;
      s++;
    }
    if (*s == ':') s++;
    while (*s && *s != ';') {
      char *e;
      const float x = strtol(s, &e, 10) / 4.0f;
      if (e == s || *e != ',') break;
      s = e + 1;
      const float y = strtol(s, &e, 10) / 4.0f;
      if (e == s) break;
      if (o.n < MAX_CORNERS) o.x[o.n] = x, o.y[o.n] = y, o.n++;
      s = *e == ',' ? e + 1 : e;
    }
    while (*s && *s != ';') s++;
    if (*s == ';') s++;
    if (o.n > 2) f(o);
  }
}

// ---- the two kinds of scene ----------------------------------------------------------------------------------------------
enum View { MAP, WIDE, CLOSE, CARD, MENU };
struct Scene {
  int view = MAP;
  bool ir = false;
  int stay = -1;
  char set[8] = {0};
};
inline Scene shown, coming;
static const int MAP_Y = 112, MAP_H = 240, FOOT = 360, BAR_Y = 448;
inline uint16_t *sky = nullptr;       // the baked map, 480 x 240
inline uint16_t shade[H];             // how bright a photo's rows are under the lettering, of 256

inline int slot_of(const Scene &s) { return (s.view == CLOSE ? 2 : 0) + (s.ir ? 1 : 0); }

inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
// The map's rows. Webb keeps its back to the Sun and can only point 85 to 135 degrees away from it: that band is tinted,
// with a fine line along its edges.
inline void map_rows(int y0, int y1) {
  for (int y = y0; y < y1; y++) {
    uint16_t *o = canvas + y * W;
    const int j = y - MAP_Y;
    if (j < 0 || j >= MAP_H) {
      for (int x = 0; x < W; x++) o[x] = 0;
      continue;
    }
    memcpy(o, sky + j * W, W * 2);
    const float v = 1 - (j + 0.5f) * 2 / MAP_H, c = sqrtf(1 - v * v);
    const int half_w = W / 2 * c, x0 = W / 2 - half_w, x1 = W / 2 + half_w;
    if (have_sun) {
      // The cosine of the angle to the Sun along the row. Galactic longitude is even along a row of this map, so its
      // cosine and sine follow by turning the last ones a little.
      const float t = asinf(v), sl = (2 * t + sinf(2 * t)) / (TAU / 2), cl = sqrtf(std::max(0.0f, 1 - sl * sl));
      const float per = -TAU / W / c, first = per * (x0 + 0.5f - W / 2), cd = cosf(per), sd = sinf(per), up = sl * sun[2];
      float cx = cosf(first), sx = sinf(first);
      for (int x = x0; x < x1; x++) {
        const float k = cl * (cx * sun[0] + sx * sun[1]) + up;
        const float in = std::min(0.0872f - k, k + 0.7071f);   // cos 85 and cos 135 degrees
        const float edge = clamp01(1 - fabsf(in) / 0.012f);
        if (in > 0 || edge > 0) o[x] = lighter(o[x], (in > 0 ? 8 : 0) + edge * 30, (in > 0 ? 26 : 0) + edge * 80, (in > 0 ? 58 : 0) + edge * 120);
        const float n = cx * cd - sx * sd;
        sx = sx * cd + cx * sd, cx = n;
      }
    }
    // the outline of the map
    const float e = 0.30f;
    if (x0 >= 0 && x0 < W) o[x0] = lighter(o[x0], 110 * e, 150 * e, 210 * e);
    if (x1 - 1 >= 0 && x1 - 1 < W) o[x1 - 1] = lighter(o[x1 - 1], 110 * e, 150 * e, 210 * e);
    if (j < 3 || j >= MAP_H - 3)
      for (int x = x0; x < x1; x++) o[x] = lighter(o[x], 30, 42, 60);
  }
}
inline void photo_rows(const uint16_t *from, int y0, int y1) {
  static const uint8_t DITHER[4][4] = {{0, 128, 32, 160}, {192, 64, 224, 96}, {48, 176, 16, 144}, {240, 112, 208, 80}};
  for (int y = y0; y < y1; y++) {
    uint16_t *o = canvas + y * W;
    const uint16_t *i = from + y * W;
    const uint32_t m = shade[y];
    if (m >= 256) {
      memcpy(o, i, W * 2);
      continue;
    }
    for (int x = 0; x < W; x++) {
      const uint32_t c = i[x], t = DITHER[y & 3][x & 3];
      o[x] = (((c >> 11) * m + t) >> 8) << 11 | ((((c >> 5) & 63) * m + t) >> 8) << 5 | (((c & 31) * m + t) >> 8);
    }
  }
}

inline std::string span(uint32_t s) {
  char b[24];
  const uint32_t m = (s + 30) / 60;
  if (m >= 2880) snprintf(b, sizeof(b), "%u d %u h", (unsigned) (m / 1440), (unsigned) (m % 1440 / 60));
  else if (m >= 60) snprintf(b, sizeof(b), "%u h %u min", (unsigned) (m / 60), (unsigned) (m % 60));
  else snprintf(b, sizeof(b), "%u min", (unsigned) std::max<uint32_t>(1, m));
  return b;
}
inline std::string upper_first(std::string s) {
  if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] -= 32;
  return s;
}
inline std::string detail(int i, int field) {
  std::string f[12];
  if (i < 0 || i >= nstays || !stays[i].d[0]) return "";
  return split(stays[i].d, f, 12) > field && f[field] != "-" ? f[field] : "";
}
inline std::string what_and_where(const Stay &s) {
  if (!s.kind[0]) return s.con;
  return upper_first(s.kind) + (s.con[0] ? std::string(" in ") + s.con : "");
}
struct Words {  // everything written on a scene, so that it is drawn again only when something reads differently
  std::string name, sub, photo, label, size, time, part, left, right;
  bool operator==(const Words &o) const {
    return name == o.name && sub == o.sub && label == o.label && size == o.size && time == o.time && part == o.part &&
           left == o.left && right == o.right && photo == o.photo;
  }
};
inline Words words_for(const Scene &sc) {
  Words w;
  const int c = current();
  const uint32_t t = unix_now();
  if (sc.stay < 0 || sc.stay >= nstays || !stays[sc.stay].have || !t) {
    w.name = "Webb Now";
    w.sub = "James Webb Space Telescope";
    w.time = !t || status.empty() ? "Waiting for the PC" : status == "NONE" ? "No schedule yet" : "Schedule ended";
    return w;
  }
  const Stay &s = stays[sc.stay];
  w.name = s.name;
  w.sub = s.state == 'C' ? "Calibration" : std::string(s.instr);
  if (s.state != 'C' && (s.kind[0] || s.con[0])) w.sub += " \xC2\xB7 " + what_and_where(s);
  if (t < s.begin) w.time = "Starts in " + span(s.begin - t);
  else if (t < s.on && s.on - s.begin > 3600) w.time = "Starts in " + span(s.on - t);  // more waiting than turning
  else if (t < s.on) w.time = "Turning: " + span(s.on - t) + " left";
  else if (t < s.end) w.time = span(s.end - t) + " left";
  else w.time = "Ended " + span(t - s.end) + " ago";
  const std::string part = detail(sc.stay, 8);
  if (!part.empty() && t < s.end) w.part = "Visit " + part;
  if (sc.stay == c) {
    const int l = next_placed(c, -1);
    int n = c + 1 < nstays ? c + 1 : -1;
    if (n >= 0 && stays[n].state == 'C' && s.state == 'C') n = next_placed(c, 1);
    if (n >= 0) w.right = std::string("Next: ") + stays[n].name;
    if (l >= 0 && (t < s.on || s.state == 'C')) w.left = std::string("Last: ") + stays[l].name;
    else std::swap(w.left, w.right);
  } else if (c >= 0) w.left = std::string("Now: ") + stays[c].name;
  if (sc.view == MAP) {
    const uint32_t silent = rx_ms ? (esphome::millis() - rx_ms) / 1000 : 0;
    if (silent > 7200) w.label = "No update for " + span(silent);
    else if (s.state != 'C' && !placed(sc.stay)) w.label = "No position" + (detail(sc.stay, 6).empty() ? "" : ": " + detail(sc.stay, 6));
    else if (have_sun) w.label = "Blue: within reach today";
    if (sc.stay == c && status == "OK" && abs(late_min) >= 5)
      w.size = span(abs(late_min) * 60) + (late_min > 0 ? " behind plan" : " ahead of plan");
    else if (sc.stay == c && status == "PLAN") w.size = "Planned times";
  } else {
    const Pic *p = whole_pic(sc.set, slot_of(sc));
    if (p) {
      w.label = p->label;
      const size_t bar = w.label.find('|');  // what it is, then whose it is: the surveys ask for a credit beside the picture
      w.photo = w.label.substr(0, bar), w.label = bar == std::string::npos ? "" : w.label.substr(bar + 1);
    }
    char b[24];
    snprintf(b, sizeof(b), "%.*f arcmin wide", sc.view == WIDE ? 0 : 1, sc.view == WIDE ? s.wide : s.close);
    w.size = b;
  }
  return w;
}
inline Words front_words, back_words;

inline void draw_words(const Words &w, int stay) {
  const uint16_t white = 0xFFFF, soft = hex(0xC6D2E6), dim = hex(0xA9B6CE);
  const Font f = width(w.name.c_str(), BIG) <= W - 40 ? BIG : MID;
  write(20, 44, w.name, f, white, LEFT, W - 40);
  write(20, 70, w.sub, SMALL, soft, LEFT, W - 40, true);
  const int beside_size = W - 52 - width(w.size.c_str(), TINY);
  write(20, 376, w.photo, TINY, dim, LEFT, beside_size, true);
  write(W - 20, w.photo.empty() ? 394 : 376, w.size, TINY, dim, RIGHT, 0, true);
  write(20, 394, w.label, TINY, dim, LEFT, w.photo.empty() ? beside_size : W - 40, true);
  write(20, 432, w.time, MID, white);
  write(W - 20, 432, w.part, SMALL, soft, RIGHT);
  const int room = w.left.empty() || w.right.empty() ? W - 40 : W / 2 - 30;
  write(20, 472, w.left, SMALL, soft, LEFT, room);
  write(W - 20, 472, w.right, SMALL, soft, RIGHT, room);
  // The bar: this observation from start to end; when looking at other targets, the whole list with this one lit.
  const uint32_t t = unix_now();
  if (!t || stay < 0 || stay >= nstays) return;
  const uint16_t track = hex(0x2B3650);
  if (stay == current() && browse < 0) {
    const Stay &s = stays[stay];
    box(20, BAR_Y, W - 40, 3, track);
    const uint32_t a = t < s.on ? s.begin : s.on, b = t < s.on ? s.on : s.end;
    const float done = b > a ? clamp01((t - a) / (float) (b - a)) : 0;
    box(20, BAR_Y, done * (W - 40), 3, t < s.on ? hex(0xFFB24A) : hex(0x6FE1FF));
  } else {
    const uint32_t a = stays[0].begin, b = stays[nstays - 1].end;
    const float k = b > a ? (W - 40) / (float) (b - a) : 0;
    for (int i = 0; i < nstays; i++) {
      if (!stays[i].have) continue;
      const int x0 = 20 + (stays[i].begin - a) * k, x1 = 20 + (stays[i].end - a) * k;
      box(x0, i == stay ? BAR_Y - 3 : BAR_Y, std::max(2, x1 - x0 - 1), i == stay ? 9 : 3,
          i == stay ? 0xFFFF : stays[i].state == 'C' ? hex(0x4A3A20) : stays[i].end < t ? track : hex(0x4A6A9C));
    }
    const int x = 20 + (std::max(a, std::min(b, t)) - a) * k;
    box(x - 1, BAR_Y - 6, 2, 15, hex(0x6FE1FF));
  }
}
inline void map_spot(int i, float &x, float &y) { x = stays[i].x / 10.0f, y = MAP_Y + stays[i].y / 10.0f; }
inline void draw_map(const Scene &sc) {
  const uint32_t t = unix_now();
  const int c = current(), focus = sc.stay;
  // the way from here through the next targets
  int from = placed(c) ? c : next_placed(c, -1);
  for (int k = 0; k < 5 && from >= 0; k++) {
    const int to = next_placed(from, 1);
    if (to < 0) break;
    float x0, y0, x1, y1;
    map_spot(from, x0, y0), map_spot(to, x1, y1);
    const float len = hypotf(x1 - x0, y1 - y0), v = 0.55f - 0.1f * k;
    for (float a = 7; a < len - 7; a += 8)
      glow_line(x0 + (x1 - x0) * a / len, y0 + (y1 - y0) * a / len, x0 + (x1 - x0) * std::min(len - 7, a + 4) / len,
                y0 + (y1 - y0) * std::min(len - 7, a + 4) / len, TILE, v, 0);
    from = to;
  }
  for (int i = 0; i < nstays; i++) {
    if (!placed(i) || i == focus) continue;
    float x, y;
    map_spot(i, x, y);
    if (stays[i].end <= t) dot(x, y, 1.6f, hex(0x66728C));
    else dot(x, y, i == c ? 3.4f : 2.2f, i == c ? hex(0x6FE1FF) : hex(0xC3D4F2));
  }
  const int n = c >= 0 && focus == c ? next_placed(c, 1) : -1;
  const int clear = placed(focus) ? 0 : 24;  // while Webb calibrates, the next target has the rings
  auto name_at = [clear](int i, uint16_t col) {
    float x, y;
    map_spot(i, x, y);
    const int w = width(stays[i].name, TINY);
    const int tx = std::max(6 + w / 2, std::min(W - 6 - w / 2, (int) x));
    write(tx, y > MAP_Y + 20 + clear ? y - 11 - clear : y + 22 + clear, stays[i].name, TINY, col, MIDDLE, 0, true);
  };
  if (n >= 0) {
    float x, y, fx = -99, fy = -99;
    map_spot(n, x, y);
    dot(x, y, 3.2f, 0xFFFF);
    if (placed(focus)) map_spot(focus, fx, fy);
    if (hypotf(x - fx, y - fy) > 30) name_at(n, hex(0xD8E2F4));
  }
  if (placed(focus)) {
    float x, y;
    map_spot(focus, x, y);
    dot(x, y, 4.2f, hex(0x6FE1FF));
    dot(x, y, 2.0f, 0xFFFF);
  }
  if (have_sun) {
    const float lat = asinf(std::max(-1.0f, std::min(1.0f, sun[2]))), lon = atan2f(sun[1], sun[0]);
    float a = lat;
    for (int k = 0; k < 20; k++) a -= (2 * a + sinf(2 * a) - TAU / 2 * sinf(lat)) / std::max(1e-3f, 2 + 2 * cosf(2 * a));
    const float x = (1 - lon / (TAU / 2) * cosf(a)) * W / 2, y = MAP_Y + (1 - sinf(a)) * MAP_H / 2;
    dot(x, y, 6.5f, hex(0x6A4A10));
    dot(x, y, 4.5f, hex(0xFFD25A));
    write(x + (x > W - 60 ? -12 : 12), y + 5, "Sun", TINY, hex(0xFFD25A), x > W - 60 ? RIGHT : LEFT, 0, true);
  }
}
struct Extent {
  float x0 = 1e6f, y0 = 1e6f, x1 = -1e6f, y1 = -1e6f;
  bool any = false;
  void add(const Outline &o) {
    for (int i = 0; i < o.n; i++)
      x0 = std::min(x0, o.x[i]), x1 = std::max(x1, o.x[i]), y0 = std::min(y0, o.y[i]), y1 = std::max(y1, o.y[i]);
    any = true;
  }
  float size() const { return any ? std::max(x1 - x0, y1 - y0) : 0; }
};
inline Extent main_extent(const Stay &s, int which) {
  Extent e;
  each_outline(s.shapes[which], [&](const Outline &o) { if (o.kind == 'm') e.add(o); });
  return e;
}
inline void draw_field(const Scene &sc) {
  const Stay &s = stays[sc.stay];
  const int which = sc.view == CLOSE;
  const Extent e = main_extent(s, which);
  if (sc.view == WIDE && s.wide > 0) {  // corners of the close picture
    const float h = W / 2 * s.close / s.wide, c = W / 2, l = std::max(4.0f, h * 0.3f);
    for (int k = 0; k < 4; k++) {
      const float sx = k & 1 ? 1 : -1, sy = k & 2 ? 1 : -1;
      glow_line(c + sx * h, c + sy * h, c + sx * (h - l), c + sy * h, WHITE, 0.5f, 0);
      glow_line(c + sx * h, c + sy * h, c + sx * h, c + sy * (h - l), WHITE, 0.5f, 0);
    }
  }
  const bool small = e.size() < 9;
  Extent side;
  std::string main_name, side_name;
  each_outline(s.shapes[which], [&](const Outline &o) {
    const bool m = o.kind == 'm', p = o.kind == 'p';
    if (m) main_name = o.name;
    if (m && small && sc.view == WIDE) return;
    if (!m && !p && sc.view == CLOSE) return;  // the mosaic's other tiles overlap too much up close
    if (p) side.add(o), side_name = o.name;
    const Tint t = m ? MAIN : p ? BESIDE : TILE;
    const float core = m ? 1.0f : p ? 0.85f : 0.3f, halo = m ? (small ? 0.15f : 0.35f) : p ? 0.1f : 0;
    for (int i = 0; i < o.n; i++) {
      const int j = (i + 1) % o.n;
      glow_line(o.x[i], o.y[i], o.x[j], o.y[j], t, core, halo);
    }
  });
  if (sc.view == CLOSE && e.size() < 26) {  // too small to catch the eye, or not known: four marks round the target
    const float c = W / 2, a = 24, b = 40;
    glow_line(c - b, c, c - a, c, MAIN, 0.9f, 0.15f), glow_line(c + a, c, c + b, c, MAIN, 0.9f, 0.15f);
    glow_line(c, c - b, c, c - a, MAIN, 0.9f, 0.15f), glow_line(c, c + a, c, c + b, MAIN, 0.9f, 0.15f);
  }
  const float clear = sc.view == CLOSE ? (e.size() < 26 ? W / 2 + 40 : 0) : W / 2 * (1 + s.close / std::max(1.0f, s.wide));
  auto tag = [clear](const Extent &x, const std::string &n, uint16_t col, bool first) {
    const int w = width(n.c_str(), TINY), cx = (x.x0 + x.x1) / 2;
    int y = first ? std::max(x.y1, clear) + 19 : x.y0 + x.y1 < H ? x.y0 - 9 : x.y1 + 19;
    if (y > FOOT - 4) y = x.y0 - 9;
    if (y < 92 || y > FOOT - 4 || cx - w / 2 < 4 || cx + w / 2 > W - 4) return;
    write(cx, y, n, TINY, col, MIDDLE, 0, true);
  };
  if (e.any) tag(e, main_name, hex(0x9CEBFF), true);
  if (side.any) tag(side, side_name, hex(0xFFC078), false);
}

// ---- details and menu, drawn over a dark ground --------------------------------------------------------------------------------
struct Box {
  int x, y, w, h;
  bool hit(int px_, int py) const { return px_ >= x && px_ < x + w && py >= y && py < y + h; }
};
inline void draw_card(const Scene &sc) {
  const uint16_t white = 0xFFFF, grey = hex(0x8C9AB4), soft = hex(0xD5DEEE);
  if (sc.stay < 0 || sc.stay >= nstays) {
    write(20, 44, "No target", BIG, white);
    return;
  }
  const Stay &s = stays[sc.stay];
  write(20, 44, s.name, width(s.name, BIG) <= W - 40 ? BIG : MID, white, LEFT, W - 40);
  write(20, 70, what_and_where(s), SMALL, soft, LEFT, W - 40);
  int y = 106;
  std::string title = detail(sc.stay, 3);
  for (int line = 0; line < 4 && !title.empty(); line++) {  // the programme's title, up to four lines
    size_t n = title.size();
    while (n && width(title.substr(0, n).c_str(), SMALL) > W - 40) {
      const size_t sp = title.rfind(' ', n - 1);
      n = sp == std::string::npos || sp == 0 ? n - 1 : sp;
    }
    write(20, y, line == 3 ? title : title.substr(0, n), SMALL, hex(0x9CEBFF), LEFT, W - 40);
    title.erase(0, n);
    while (!title.empty() && title[0] == ' ') title.erase(0, 1);
    y += 24;
  }
  y += 12;
  auto row = [&](const char *label, const std::string &v) {
    if (v.empty()) return;
    write(20, y, label, SMALL, grey);
    write(150, y, v, SMALL, white, LEFT, W - 170);
    y += 27;
  };
  const uint32_t t = unix_now();
  row("Programme", detail(sc.stay, 2));
  row("Instrument", s.state == 'C' ? s.name : detail(sc.stay, 4));
  row("Filters", detail(sc.stay, 5));
  row("Field", detail(sc.stay, 7));
  row("Position", detail(sc.stay, 6));
  const std::string route = detail(sc.stay, 9);
  row("Source", route == "APT" ? "Programme file" : route == "HORIZONS" ? "JPL Horizons" : "");
  if (t) {
    row("Start", t < s.on ? "In " + span(s.on - t) : span(t - s.on) + " ago");
    row("End", t < s.end ? "In " + span(s.end - t) : span(t - s.end) + " ago");
  }
  if (s.state != 'D' && y < 440)
    row("Schedule", status == "PLAN" ? "Planned times" : abs(late_min) < 1 ? "On time" : span(abs(late_min) * 60) + (late_min > 0 ? " behind plan" : " ahead of plan"));
  if (t && known_at && t > known_at && y < 466) row("Last report", span(t - known_at) + " ago");
}
inline Box view_box(int i) { return {20 + i * 112, 64, 104, 56}; }
inline Box light_box(int i) { return {20 + i * 149, 172, 142, 56}; }
inline Box pace_box(int i) { return {20 + i * 149, 280, 142, 56}; }
inline void draw_menu() {
  const uint16_t white = 0xFFFF, grey = hex(0x8C9AB4);
  auto button = [&](Box b, const char *s, bool lit) {
    box(b.x, b.y, b.w, b.h, lit ? hex(0x24507A) : hex(0x141B2C));
    if (lit) box(b.x, b.y + b.h - 3, b.w, 3, hex(0x6FE1FF));
    write(b.x + b.w / 2, b.y + 35, s, SMALL, lit ? white : hex(0xC4CEE0), MIDDLE);
  };
  write(20, 48, "View", SMALL, grey);
  for (int i = 0; i < NVIEWS; i++) button(view_box(i), VIEWS[i], i == view_set);
  write(20, 156, "Light", SMALL, grey);
  for (int i = 0; i < NLIGHTS; i++) button(light_box(i), LIGHTS[i], i == light_set);
  write(20, 264, "Speed", SMALL, grey);
  for (int i = 0; i < 3; i++) button(pace_box(i), PACES[i], i == pace);
  const uint32_t t = unix_now();
  int n = 0;
  for (int i = 0; i < nstays; i++) {
    bool first = placed(i);      // a target that comes back later in the week counts once
    for (int k = 0; k < i && first; k++) first = !placed(k) || strcmp(stays[k].name, stays[i].name);
    n += first;
  }
  char b[64];
  if (nstays && t) {
    snprintf(b, sizeof(b), "%d targets on the map", n);
    write(20, 384, b, SMALL, grey);
    if (stays[nstays - 1].end > t) write(20, 410, "Schedule ends in " + span(stays[nstays - 1].end - t), SMALL, grey);
    if (known_at && t > known_at) write(20, 436, "Last report on Webb: " + span(t - known_at) + " ago", SMALL, grey);
  } else write(20, 384, "Waiting for the PC", SMALL, grey);
  write(20, 462, "Photos: sky surveys, not Webb", SMALL, grey);
}

// Draws the rows clip0 .. clip1 of a scene.
inline void draw_scene(const Scene &sc, const Words &w) {
  if (sc.view == CARD || sc.view == MENU) {
    box(0, clip0, W, clip1 - clip0, hex(0x060A14));
    if (sc.view == CARD) draw_card(sc);
    else draw_menu();
    return;
  }
  const Pic *p = sc.view == MAP ? nullptr : whole_pic(sc.set, slot_of(sc));
  if (p) photo_rows(p->px, clip0, clip1), draw_field(sc);
  else map_rows(clip0, clip1), draw_map(sc);
  draw_words(w, sc.stay);
}

// ---- to the panel ---------------------------------------------------------------------------------------------------------------
static const int STRIP = 480 * 12;
inline uint16_t strip[STRIP];
inline uint32_t sent_px = 0;
inline void push(const uint16_t *from, int x, int y, int w, int h) {
  if (x < 0) w += x, x = 0;
  if (y < 0) h += y, y = 0;
  w = std::min(w, W - x), h = std::min(h, H - y);
  if (w <= 0 || h <= 0) return;
  const int rows = std::max(1, STRIP / w);
  for (int j = 0; j < h; j += rows) {
    const int n = std::min(rows, h - j);
    uint16_t *o = strip;
    for (int k = 0; k < n; k++) {
      const uint16_t *i = from + (y + j + k) * W + x;
      for (int q = 0; q < w; q++) o[q] = __builtin_bswap16(i[q]);
      o += w;
    }
    panel->draw_pixels_at(x, y + j, w, n, (const uint8_t *) strip, esphome::display::COLOR_BITNESS_565, true);
  }
  sent_px += w * h;
}
inline void push_colour(int x, int y, int w, int h, uint16_t c) {
  if (x < 0) w += x, x = 0;
  if (y < 0) h += y, y = 0;
  w = std::min(w, W - x), h = std::min(h, H - y);
  if (w <= 0 || h <= 0) return;
  c = __builtin_bswap16(c);
  const int rows = std::max(1, STRIP / w);
  for (int j = 0; j < h; j += rows) {
    const int n = std::min(rows, h - j);
    for (int k = 0; k < n * w; k++) strip[k] = c;
    panel->draw_pixels_at(x, y + j, w, n, (const uint8_t *) strip, esphome::display::COLOR_BITNESS_565, true);
  }
}

// A small piece of the picture on screen to draw moving things on.
static const int PATCH = 84;
inline uint16_t patch[PATCH * PATCH];
inline int pax, pay, paw, pah;
inline bool patch_take(float x0, float y0, float x1, float y1) {
  pax = std::max(0, (int) floorf(x0)), pay = std::max(0, (int) floorf(y0));
  paw = std::min({PATCH, W - pax, (int) ceilf(x1) - pax}), pah = std::min({PATCH, H - pay, (int) ceilf(y1) - pay});
  if (paw <= 0 || pah <= 0) return false;
  for (int j = 0; j < pah; j++) memcpy(patch + j * paw, buf + (pay + j) * W + pax, paw * 2);
  return true;
}
inline void patch_send() {
  for (int i = 0; i < paw * pah; i++) patch[i] = __builtin_bswap16(patch[i]);
  panel->draw_pixels_at(pax, pay, paw, pah, (const uint8_t *) patch, esphome::display::COLOR_BITNESS_565, true);
  sent_px += paw * pah;
}
inline void patch_spark(float x, float y, float r, float v, Tint c) {
  for (int j = std::max(0, (int) (y - pay - r * 2)); j <= std::min(pah - 1, (int) (y - pay + r * 2)); j++)
    for (int i = std::max(0, (int) (x - pax - r * 2)); i <= std::min(paw - 1, (int) (x - pax + r * 2)); i++) {
      const float dx = i + pax - x, dy = j + pay - y, a = v * (1 - (dx * dx + dy * dy) / (r * r * 4));
      if (a > 0) patch[j * paw + i] = lighter(patch[j * paw + i], a * a * c.r, a * a * c.g, a * a * c.b);
    }
}
inline void patch_ring(float x, float y, float r, float v, Tint c) {
  for (int j = 0; j < pah; j++)
    for (int i = 0; i < paw; i++) {
      const float dx = i + pax - x, dy = j + pay - y, d = fabsf(sqrtf(dx * dx + dy * dy) - r), a = v * (1.4f - d);
      if (a > 0) patch[j * paw + i] = lighter(patch[j * paw + i], std::min(v, a) * c.r, std::min(v, a) * c.g, std::min(v, a) * c.b);
    }
}

// ---- what moves on a still scene ---------------------------------------------------------------------------------------------------
inline void rings(float x, float y, uint32_t now, bool inwards, Tint c) {
  static const float R = 30;
  if (!patch_take(x - R - 3, y - R - 3, x + R + 4, y + R + 4)) return;
  for (int k = 0; k < 2; k++) {
    float p = fmodf(now / 2600.0f + k * 0.5f, 1);
    const float r = inwards ? R - p * (R - 12) : 5 + p * (R - 5);
    patch_ring(x, y, r, (inwards ? sinf(p * TAU / 2) : 1 - p) * 0.75f, c);
  }
  patch_send();
}
// A light running along the field's outline, with a tail. All parts of a field run together.
inline void run_lights(const Scene &sc, uint32_t now) {
  const float lap = fmodf(now / 7000.0f, 1);
  each_outline(stays[sc.stay].shapes[sc.view == CLOSE], [&](const Outline &o) {
    if (o.kind != 'm') return;
    float len = 0, seg[MAX_CORNERS];
    for (int i = 0; i < o.n; i++) {
      const int j = (i + 1) % o.n;
      seg[i] = hypotf(o.x[j] - o.x[i], o.y[j] - o.y[i]), len += seg[i];
    }
    if (len < 40) return;
    const float tail = std::min(46.0f, len * 0.3f), step = len / 7 * 0.05f + 3;  // and where the last frame's light was
    auto at = [&](float s, float &x, float &y) {
      s = fmodf(s + len * 2, len);
      int i = 0;
      while (i < o.n - 1 && s > seg[i]) s -= seg[i++];
      const int j = (i + 1) % o.n;
      const float k = seg[i] > 0 ? std::min(1.0f, s / seg[i]) : 0;
      x = o.x[i] + (o.x[j] - o.x[i]) * k, y = o.y[i] + (o.y[j] - o.y[i]) * k;
    };
    const float head = lap * len;
    float x, y, x0 = 1e6f, y0 = 1e6f, x1 = -1e6f, y1 = -1e6f;
    for (float s = -tail - step * 2; s <= 0; s += 3) {
      at(head + s, x, y);
      x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
    }
    if (!patch_take(x0 - 7, y0 - 7, x1 + 8, y1 + 8)) return;
    for (float s = -tail; s <= 0; s += 4) {
      at(head + s, x, y);
      const float v = 1 + s / tail;
      patch_spark(x, y, s > -4 ? 3.0f : 2.0f, 0.25f + 0.6f * v, s > -4 ? WHITE : MAIN);
    }
    patch_send();
  });
}
inline void animate(uint32_t now) {
  const int c = current();
  const uint32_t t = unix_now();
  if (shown.view > CLOSE) return;
  if (shown.stay < 0) {  // nothing to show yet: a slow pulse in the middle of the map says it is alive
    if (shown.view == MAP && !nstays) rings(W / 2, MAP_Y + MAP_H / 2, now, false, TILE);
    return;
  }
  const bool live = shown.stay == c && t >= stays[c].on;
  if (shown.view == MAP) {
    int i = placed(shown.stay) ? shown.stay : next_placed(shown.stay, 1);
    if (i >= 0) {
      float x, y;
      map_spot(i, x, y);
      rings(x, y, now, shown.stay != i || !live, live ? MAIN : TILE);
    }
  } else {
    const Extent e = main_extent(stays[shown.stay], shown.view == CLOSE);
    if (live && e.size() >= 26) run_lights(shown, now);
    else if (shown.view == CLOSE && e.size() < 26) rings(W / 2, H / 2, now, true, live ? MAIN : TILE);
    else if (shown.view == WIDE && e.size() < 26) rings(W / 2, H / 2, now, false, live ? MAIN : TILE);
  }
  if (shown.stay == c && browse < 0 && t) {  // the end of the bar glows
    const Stay &s = stays[c];
    const uint32_t a = t < s.on ? s.begin : s.on, b = t < s.on ? s.on : s.end;
    const float x = 20 + (b > a ? clamp01((t - a) / (float) (b - a)) : 0) * (W - 40);
    if (patch_take(x - 12, BAR_Y - 9, x + 13, BAR_Y + 12)) {
      const float v = 0.75f + 0.25f * sinf(now * TAU / 1800);
      patch_spark(x, BAR_Y + 1, 5, v, t < s.on ? BESIDE : MAIN);
      patch_spark(x, BAR_Y + 1, 2, v, WHITE);
      patch_send();
    }
  }
}

// ---- one scene after another ----------------------------------------------------------------------------------------------------------
enum Phase { STILL, MAKING, GROWING, SHRINKING, WIPING, FOLDING };
inline Phase phase = STILL;
inline int made = 0;                 // rows ready of the coming scene
inline uint32_t phase_ms = 0, hold_until = 0;
inline float done = 0;
inline float seed[4];                // the rectangle a cut grows out of or shrinks to
inline bool back_wards = false, quick = false;
inline int tour_step = 0;
inline uint32_t drawn_version = 0;
struct Step {
  int view;
  bool ir;
};
static const Step STEPS[] = {{MAP, false}, {WIDE, false}, {WIDE, true}, {CLOSE, false}, {CLOSE, true}, {CLOSE, false}};
static const int NSTEPS = 6;
inline uint32_t stay_ms(const Scene &s) {
  const int base = s.view == MAP ? 12 : s.view == WIDE ? (s.ir ? 9 : 12) : s.ir ? 11 : 14;
  return base * (pace == 0 ? 2000 : pace == 1 ? 1000 : 500);
}
inline bool allowed(const Step &s) {
  if (s.view == MAP) return view_set == TOUR || view_set == ONLY_MAP;
  if (view_set == ONLY_MAP || (view_set == ONLY_WIDE && s.view != WIDE) || (view_set == ONLY_CLOSE && s.view != CLOSE)) return false;
  return light_set == BOTH || s.ir == (light_set == INFRARED);
}
inline Scene scene_of(int step) {
  Scene s;
  s.view = STEPS[step].view, s.ir = STEPS[step].ir;
  s.stay = s.view == MAP ? (browse >= 0 ? browse : current()) : subject();
  if (s.view == MAP && s.stay < 0) s.stay = -1;
  if (s.view != MAP && s.stay >= 0) copy_text(s.set, sizeof(s.set), stays[s.stay].set);
  return s;
}
inline bool same(const Scene &a, const Scene &b) {
  return a.view == b.view && a.ir == b.ir && a.stay == b.stay && !strcmp(a.set, b.set);
}
inline void start(const Scene &s) {
  coming = s;
  back_words = words_for(s);
  phase = MAKING, made = 0;
}
// The next step that can be shown; the map when no picture is there yet.
inline void next_step() {
  for (int k = 1; k <= NSTEPS; k++) {
    const int i = (tour_step + k) % NSTEPS;
    if (!allowed(STEPS[i])) continue;
    const Scene s = scene_of(i);
    if (s.view != MAP && !ready_pic(s.stay, slot_of(s))) continue;
    tour_step = i;
    if (same(s, shown)) break;
    return start(s);
  }
  if (shown.view != MAP && shown.view != CARD && shown.view != MENU && ready_pic(shown.stay, slot_of(shown)) && !strcmp(shown.set, stays[shown.stay].set)) {
    hold_until = esphome::millis() + 3000;
    return;
  }
  Scene m = scene_of(0);
  if (same(m, shown)) hold_until = esphome::millis() + 1500;
  else tour_step = 0, start(m);
}
inline void go(const Scene &s) { quick = true, start(s); }

inline void begin_change() {
  const bool pages = shown.view > CLOSE || coming.view > CLOSE;
  done = 0, phase_ms = esphome::millis();
  if (pages || quick) {
    phase = FOLDING;
  } else if (shown.view == coming.view && shown.stay == coming.stay && shown.view != MAP) {
    phase = WIPING, back_wards = shown.ir;
  } else if (shown.view == coming.view) {
    phase = FOLDING;
  } else {
    const bool grow = coming.view > shown.view;
    const Scene &wide = grow ? shown : coming;     // the one that shows more sky holds the other's place
    const Scene &near = grow ? coming : shown;
    float x = W / 2, y = H / 2, h = 3;
    if (wide.view == MAP && placed(near.stay)) map_spot(near.stay, x, y);
    else if (wide.view == WIDE && near.stay >= 0 && stays[near.stay].wide > 0) h = W / 2 * stays[near.stay].close / stays[near.stay].wide;
    seed[0] = x - h, seed[1] = y - h, seed[2] = x + h, seed[3] = y + h;
    phase = grow ? GROWING : SHRINKING;
  }
  quick = false;
}
inline void finish_change() {
  std::swap(buf, prev);
  shown = coming, front_words = back_words;
  phase = STILL;
  hold_until = esphome::millis() + stay_ms(shown);
}
// The coming scene between two rectangles, the smaller inside the bigger.
inline void push_between(const int *in, const int *out) {
  push(prev, out[0], out[1], out[2] - out[0], in[1] - out[1]);
  push(prev, out[0], in[3], out[2] - out[0], out[3] - in[3]);
  push(prev, out[0], in[1], in[0] - out[0], in[3] - in[1]);
  push(prev, in[2], in[1], out[2] - in[2], in[3] - in[1]);
}
inline void frame_lines(const int *r, int w, uint16_t c) {
  push_colour(r[0], r[1], r[2] - r[0], w, c), push_colour(r[0], r[3] - w, r[2] - r[0], w, c);
  push_colour(r[0], r[1] + w, w, r[3] - r[1] - 2 * w, c), push_colour(r[2] - w, r[1] + w, w, r[3] - r[1] - 2 * w, c);
}
inline void rect_at(float p, int *r) {
  p = p * p * (3 - 2 * p);
  const float full[4] = {0, 0, (float) W, (float) H};
  for (int i = 0; i < 4; i++) r[i] = lroundf(seed[i] + (full[i] - seed[i]) * p);
}
inline void change_frame(uint32_t now) {
  const float length = phase == WIPING ? 2600 : phase == FOLDING ? 420 : 1100;
  const float p = std::min(1.0f, (now - phase_ms) / length);
  const uint16_t line = hex(0x9CEBFF);
  if (phase == WIPING) {
    const float e = p * p * (3 - 2 * p), e0 = done * done * (3 - 2 * done);
    const int a = lroundf(e0 * W), b = lroundf(e * W);
    if (!back_wards) {
      push(prev, a - 3, 0, b - a + 3, H);
      if (p < 1) push_colour(b - 2, 0, 2, H, line);
    } else {
      push(prev, W - b, 0, b - a + 3, H);
      if (p < 1) push_colour(W - b, 0, 2, H, line);
    }
  } else if (phase == FOLDING) {  // from the middle row outwards
    const int a = done * H / 2, b = p * H / 2;
    push(prev, 0, H / 2 - b, W, b - a), push(prev, 0, H / 2 + a, W, b - a);
  } else {
    int r0[4], r1[4];
    const bool grow = phase == GROWING;
    rect_at(grow ? done : 1 - done, r0), rect_at(grow ? p : 1 - p, r1);
    if (grow) {
      int in[4] = {std::min(r0[0] + 2, r0[2]), std::min(r0[1] + 2, r0[3]), std::max(r0[2] - 2, r0[0]), std::max(r0[3] - 2, r0[1])};
      if (done == 0) in[2] = in[0], in[3] = in[1];   // the first time, the inside too
      push_between(in, r1);
      if (p < 1) frame_lines(r1, 2, line);
    } else {
      const int out[4] = {r0[0] - 2, r0[1] - 2, r0[2] + 2, r0[3] + 2};
      int clip[4] = {std::max(0, out[0]), std::max(0, out[1]), std::min(W, out[2]), std::min(H, out[3])};
      push_between(r1, clip);
      const int edge[4] = {r1[0] - 2, r1[1] - 2, r1[2] + 2, r1[3] + 2};
      if (p < 1) frame_lines(edge, 2, line);
      else push(prev, clip[0], clip[1], clip[2] - clip[0], clip[3] - clip[1]);
    }
  }
  done = p;
  if (p >= 1) finish_change();
}
inline void make_rows() {
  static const int ROWS = 40;
  canvas = prev, clip0 = made, clip1 = std::min(H, made + ROWS);
  draw_scene(coming, back_words);
  made += ROWS;
  if (made >= H) begin_change();
}
// Lettering that reads differently now is drawn again in place: only its rows.
inline void refresh(uint32_t now) {
  static uint32_t looked = 0;
  if (now - looked < 500 && drawn_version == version) return;
  looked = now;
  if (shown.view > CLOSE) {
    static uint32_t page_ms = 0;
    if (drawn_version != version || now - page_ms > 20000) {
      page_ms = now, drawn_version = version;
      canvas = buf, clip0 = 0, clip1 = H;
      draw_scene(shown, front_words);
      push(buf, 0, 0, W, H);
    }
    return;
  }
  const Words w = words_for(shown);
  const bool fresh = drawn_version != version;
  drawn_version = version;
  if (shown.view != MAP && (!placed(shown.stay) || !whole_pic(shown.set, slot_of(shown)))) return;  // its picture has gone: wait for the next step
  static uint32_t bar_ms = 0;
  const bool top = w.name != front_words.name || w.sub != front_words.sub;
  const bool foot = !(w == front_words) || now - bar_ms > 15000;
  if (shown.view == MAP && fresh) {  // dots may have moved: all of it, without a cut
    front_words = w;
    canvas = buf, clip0 = 0, clip1 = H;
    draw_scene(shown, w);
    push(buf, 0, 0, W, H);
    return;
  }
  front_words = w;
  canvas = buf;
  if (top) clip0 = 0, clip1 = 84, draw_scene(shown, w), push(buf, 0, 0, W, 84);
  if (foot) bar_ms = now, clip0 = FOOT, clip1 = H, draw_scene(shown, w), push(buf, 0, FOOT, W, H - FOOT);
}

// ---- touch -------------------------------------------------------------------------------------------------------------------------------
inline uint32_t page_since = 0;
inline void open_page(int view) {
  Scene s;
  s.view = view, s.stay = shown.stay >= 0 ? shown.stay : current();
  page_since = esphome::millis();
  go(s);
}
inline void close_page() {
  tour_step = NSTEPS - 1;
  quick = true;
  next_step();
}
inline void look_at(int i) {
  browse = i, browse_ms = esphome::millis();
  tour_step = 0;
  go(scene_of(0));
}
inline void handle_touch(uint32_t now) {
  const Event e = poll();
  if (e == NONE) return;
  const int view = phase == STILL ? shown.view : coming.view;
  if (view == MENU) {
    page_since = now;
    if (e == TAP) {
      bool hit = false;
      for (int i = 0; i < NVIEWS; i++) if (view_box(i).hit(event_x, event_y)) view_set = i, hit = true;
      for (int i = 0; i < NLIGHTS; i++) if (light_box(i).hit(event_x, event_y)) light_set = i, hit = true;
      for (int i = 0; i < 3; i++) if (pace_box(i).hit(event_x, event_y)) pace = i, hit = true;
      if (hit) {
        save();
        version++;  // drawn again with the new choice
        return;
      }
    }
    if (e != HOLD) close_page();
    return;
  }
  if (view == CARD) {
    if (e == HOLD) return open_page(MENU);
    return close_page();
  }
  if (e == HOLD) return open_page(MENU);
  if (e == TAP) return open_page(CARD);
  if (!nstays) return;
  const int c = current(), at = browse >= 0 ? browse : c >= 0 ? c : nstays - 1;
  if (e == SWIPE_LEFT || e == SWIPE_RIGHT) {
    int i = at + (e == SWIPE_LEFT ? 1 : -1);
    while (i >= 0 && i < nstays && !stays[i].have) i += e == SWIPE_LEFT ? 1 : -1;
    if (i >= 0 && i < nstays) look_at(i == c ? -1 : i);
  } else if (browse >= 0) look_at(-1);
}

// ---- main loop -----------------------------------------------------------------------------------------------------------------------------
inline void frame() {
  const uint32_t now = esphome::millis();
  handle_touch(now);
  if (browse >= 0 && now - browse_ms > 90000) look_at(-1);
  if (browse >= nstays) browse = -1;
  if (shown.view > CLOSE && phase == STILL && now - page_since > 60000) close_page();
  if (phase == MAKING) {
    make_rows();
  } else if (phase != STILL) {
    change_frame(now);
  } else if (shown.view > CLOSE) {
    refresh(now);
  } else {
    // A new target, or a new set of pictures for this one: go on at once, by way of the map for a new target.
    static int last = -2;
    const int c = browse >= 0 ? browse : current();
    if (c != last) {
      const bool first = last == -2;
      last = c;
      if (!first) tour_step = NSTEPS - 1, hold_until = now;
    }
    if ((int32_t) (now - hold_until) >= 0) next_step();
    if (phase == STILL) refresh(now);
  }
  if (phase == STILL || phase == MAKING) animate(now);
#ifdef ESP_PLATFORM
  static uint32_t rate_ms = 0, frames = 0, busy = 0;
  frames++, busy += esphome::millis() - now;
  if (now - rate_ms >= 20000) {
    ESP_LOGI("webbnow", "%.1f frames/s, %.1f ms each, %u kpixels/s, view %d, %d targets, %d pictures, internal free %u, PSRAM free %u",
             frames * 1000.0f / (now - rate_ms), busy / (float) frames, (unsigned) (sent_px / std::max<uint32_t>(1, now - rate_ms)),
             shown.view, nstays, npics, (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    rate_ms = now, frames = busy = sent_px = 0;
  }
#endif
}

inline void init() {
  stays = (Stay *) slow_alloc(sizeof(Stay) * MAX_STAYS);
  sky = (uint16_t *) slow_alloc(W * MAP_H * 2);
  uint32_t at = 0;
  for (uint32_t i = 0; i < WN_SKY_N && at < (uint32_t) W * MAP_H; i++) {
    if (WN_SKY[i]) sky[at++] = WN_SKY_RGB[WN_SKY[i]];
    else at += WN_SKY[++i];
  }
  for (int y = 0; y < H; y++) {
    const float top = y < 104 ? 0.30f + 0.70f * powf(y / 104.0f, 1.6f) : 1, low = y > 356 ? 1 - 0.78f * clamp01((y - 356) / 62.0f) : 1;
    shade[y] = std::min(256.0f, 256 * std::min(top, low));
  }
  // As many pictures as fit, with room left for the messages that bring them.
  for (npics = 0; npics < MAX_PICS; npics++) {
#ifdef ESP_PLATFORM
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < PIC_BYTES + 900 * 1024) break;
#endif
    pics[npics].px = (uint16_t *) slow_alloc(PIC_BYTES);
    if (!pics[npics].px) break;
    pics[npics].slot = -1;
  }
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save v{};
  if (pref.load(&v) && v.magic == MAGIC) view_set = v.view % NVIEWS, light_set = v.light % NLIGHTS, pace = v.pace % 3;
  canvas = buf, clip0 = 0, clip1 = H;
  shown = scene_of(0);
  front_words = words_for(shown);
  draw_scene(shown, front_words);
  push(buf, 0, 0, W, H);
  hold_until = esphome::millis() + 1500;
}

}  // namespace webbnow
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
