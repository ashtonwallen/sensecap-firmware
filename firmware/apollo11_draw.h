// Apollo 11: drawing. The screen is made of two layers: the scene (a photograph, a globe or the ground going by) and the
// ink on top of it (lettering and line drawings, one byte a pixel). Rows that changed are put together in internal RAM,
// half of them on each core, and sent straight to the panel.
#pragma once
#include "apollo11_core.h"
#ifdef ESP_PLATFORM
#include "installing.h"
#endif
#include <atomic>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

namespace apollo11 {

// ---- two cores ------------------------------------------------------------------------------------------------------
static const int STRIP = 8;
inline uint16_t *strip_of[2] = {nullptr, nullptr};
typedef void (*Work)(int lane, int piece);
inline Work work = nullptr;
inline int pieces = 0;
inline std::atomic<int> next_piece{0};
A11_HOT void do_pieces(int lane) {
  for (int i; (i = next_piece.fetch_add(1)) < pieces;) work(lane, i);
}
#ifdef ESP_PLATFORM
inline TaskHandle_t player = nullptr, helper = nullptr;
inline void helper_task(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    do_pieces(1);
    xTaskNotifyGive(player);
  }
}
#endif
// Runs w for pieces 0 to n - 1 on both cores and waits for all of them.
inline void share(Work w, int n) {
  work = w, pieces = n, next_piece = 0;
#ifdef ESP_PLATFORM
  xTaskNotifyGive(helper);
  do_pieces(0);
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
#else
  do_pieces(0);
#endif
}

// ---- ink ------------------------------------------------------------------------------------------------------------
// The colours of the drawings in Moonwalk One, NASA's film of 1970: chalk white, cyan for the Earth, gold for the Moon, red
// for an engine that is burning. The crew speak in gold and Houston in cyan.
enum Ink : uint8_t { CLEAR, WHITE, GREY, DIM, CHALK, EARTH, MOON, FIRE, RULE, NINKS };
static const uint32_t INK_RGB[NINKS] = {0, 0xF6F6EC, 0xBCC0B6, 0x858A82, 0xE6F2E6, 0x8FDCE2, 0xF0CC7A, 0xF4664C, 0x4A4E48};
inline uint16_t ink_565[16];
inline uint8_t *ink = nullptr;       // strength in the high four bits, colour in the low four
inline uint16_t *scene = nullptr;
inline uint8_t dirty[480], inked[480], shade[480];  // shade: how much of the scene shows through, 0 to 128
inline void touch_rows(int y0, int y1) {
  y0 = std::max(0, y0), y1 = std::min(H, y1);
  if (y1 > y0) memset(dirty + y0, 1, y1 - y0);
}
inline void ink_rect(int x, int y, int w, int h, int c, int strength = 15) {
  const int x0 = std::max(0, x), x1 = std::min(W, x + w), y0 = std::max(0, y), y1 = std::min(H, y + h);
  if (x1 <= x0) return;
  for (int j = y0; j < y1; j++) {
    memset(ink + j * W + x0, c ? strength << 4 | c : 0, x1 - x0);
    dirty[j] = 1;
    if (c) inked[j] = 1;
  }
}
inline void wipe(int y0, int y1) {
  for (int y = std::max(0, y0); y < std::min(H, y1); y++)
    if (inked[y]) memset(ink + y * W, 0, W), inked[y] = 0, dirty[y] = 1;
}

struct Glyph { int8_t x, y; uint8_t w, h, advance, spare; uint16_t at; };
struct Type {
  uint8_t line, ascent, figure, space;
  Glyph glyph[NLETTER];
  const uint8_t *rows() const { return (const uint8_t *) (glyph + NLETTER); }
};
inline const Type &type(Face f) { return *(const Type *) (part(P_LETTERS) + ((const uint32_t *) part(P_LETTERS))[f]); }
inline const Glyph &glyph(const Type &t, char ch) {
  uint8_t c = ch;
  if (c >= 'a' && c <= 'z' && !t.glyph[c - 32].advance) c -= 32;  // a face with capitals only
  return t.glyph[c >= 32 && c < 127 ? c - 32 : c == 0xA2 ? 95 : c == 0xB0 ? 96 : c == 0xB7 ? 97 : c == 0xE9 ? 98 : 0];
}
inline int step_of(const Type &t, char c, bool even) { return even && c >= '0' && c <= '9' ? t.figure : glyph(t, c).advance; }
inline int width(Face f, const char *s, int n = -1, bool even = false) {
  const Type &t = type(f);
  int w = 0;
  for (int i = 0; n < 0 ? s[i] != 0 : i < n; i++) w += step_of(t, s[i], even);
  return w ? w - t.space : 0;
}
// Writes s with the top of its line at y; align 0 left, 1 centre, 2 right. even: figures all take the same room, so
// counting numbers stand still.
inline int write(Face f, int x, int y, const char *s, int c, int align = 0, int n = -1, bool even = false) {
  const Type &t = type(f);
  const int w = width(f, s, n, even);
  x -= align == 1 ? w / 2 : align == 2 ? w : 0;
  for (int i = 0; n < 0 ? s[i] != 0 : i < n; i++) {
    const Glyph &g = glyph(t, s[i]);
    const int st = step_of(t, s[i], even), gx = x + g.x + (st - g.advance) / 2;
    const uint8_t *p = t.rows() + g.at * 2;
    for (int j = 0; j < g.h; j++, p += g.w / 2) {
      const int yy = y + g.y + j;
      if (yy < 0 || yy >= H) continue;
      uint8_t *o = ink + yy * W;
      for (int k = 0; k < g.w; k++) {
        const int a = k & 1 ? p[k >> 1] & 15 : p[k >> 1] >> 4, xx = gx + k;
        if (a && xx >= 0 && xx < W && (a >= o[xx] >> 4 || (c && a > 4 && !(o[xx] & 15)))) o[xx] = a << 4 | c;
      }
      inked[yy] = dirty[yy] = 1;
    }
    x += st;
  }
  return w;
}
// Breaks s into lines no wider than w; returns how many, and where each begins and ends.
struct Line { int from, to; };
inline int wrap(Face f, const char *s, int n, int w, Line *out, int most) {
  const Type &t = type(f);
  int lines = 0, i = 0;
  while (i < n && lines < most) {
    while (i < n && s[i] == ' ') i++;
    int k = i, room = w, stop = -1;
    for (; k < n; k++) {
      if (s[k] == ' ') stop = k;
      room -= glyph(t, s[k]).advance;
      if (room < 0) break;
    }
    if (k >= n) stop = n;
    else if (stop <= i) stop = std::max(i + 1, k);  // one very long word
    if (stop > i) out[lines++] = {i, stop};
    i = stop;
  }
  return lines;
}

// ---- lines in ink -----------------------------------------------------------------------------------------------------
// Drawings are lines of one width with a faint glow beside them, as on a cel lit from behind.
inline int clip0 = 0, clip1 = 480;   // rows the lines may use
static constexpr float GLOW = 3.6f;
A11_HOT void stroke(float x0, float y0, float x1, float y1, int c, float wide = 2.6f, float glow = 1) {
  const float dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy, l = sqrtf(l2), il2 = l2 > 1e-6f ? 1 / l2 : 0;
  const float core = wide * 0.5f + 0.5f, reach = core + (glow > 0 ? GLOW : 0), full = std::max(0.0f, core - 1), r2 = reach * reach;
  const int ya = std::max(clip0, (int) floorf(std::min(y0, y1) - reach)), yb = std::min(clip1 - 1, (int) ceilf(std::max(y0, y1) + reach));
  for (int y = ya; y <= yb; y++) {
    const float py = y + 0.5f - y0;
    float a = std::min(0.0f, dx) - reach, b = std::max(0.0f, dx) + reach;
    if (fabsf(dy) > 0.01f) {
      const float m = py * dx / dy, h = reach * l / fabsf(dy);
      a = std::max(a, m - h), b = std::min(b, m + h);
    }
    const int xa = std::max(0, (int) floorf(x0 + a)), xb = std::min(W - 1, (int) ceilf(x0 + b));
    if (xb < xa) continue;
    uint8_t *o = ink + y * W;
    for (int x = xa; x <= xb; x++) {
      const float px = x + 0.5f - x0, t = std::max(0.0f, std::min(1.0f, (px * dx + py * dy) * il2));
      const float ex = px - t * dx, ey = py - t * dy, d2 = ex * ex + ey * ey;
      if (d2 >= r2) continue;
      int k = 15;
      if (d2 > full * full) {
        const float d = sqrtf(d2), g = (reach - d) * (1 / GLOW);
        k = d < core ? (int) (15 * std::min(1.0f, core - d) + 0.5f) : 0;
        if (glow > 0) k = std::max(k, (int) (3.4f * glow * g * g));
      }
      if (!c) { if (k > 7) o[x] = 0; }
      else if (k > o[x] >> 4) o[x] = k << 4 | c;
    }
    inked[y] = dirty[y] = 1;
  }
}
// A line of dashes along a path that is given point by point; the dashes run on across the corners.
struct Dashes {
  float on, off;
  int c;
  float wide, glow, x = 0, y = 0, at = 0;
  bool begun = false;
  void to(float nx, float ny) {
    if (!begun) {
      x = nx, y = ny, begun = true;
      return;
    }
    const float dx = nx - x, dy = ny - y, l = sqrtf(dx * dx + dy * dy);
    for (float s = 0; s < l;) {
      const float left = (at < on ? on : on + off) - at, e = std::min(l, s + left);
      if (at < on) stroke(x + dx * s / l, y + dy * s / l, x + dx * e / l, y + dy * e / l, c, wide, glow);
      at += e - s + 1e-4f, s = e + 1e-4f;
      if (at >= on + off) at = 0;
    }
    x = nx, y = ny;
  }
};
inline void ring(float cx, float cy, float r, int c, float wide = 2.6f, float a0 = 0, float a1 = 360, float glow = 1) {
  const int n = std::max(6, (int) (r * fabsf(a1 - a0) / 360));
  for (int i = 0; i < n; i++) {
    const float a = (a0 + (a1 - a0) * i / n) / DEG, b = (a0 + (a1 - a0) * (i + 1) / n) / DEG;
    stroke(cx + r * cosf(a), cy - r * sinf(a), cx + r * cosf(b), cy - r * sinf(b), c, wide, glow);
  }
}
// Fills a closed shape: with black to hide what is behind it, or with a colour.
struct P2 { float x, y; };
inline void fill(const P2 *p, int n, int c) {
  float lo = 1e9f, hi = -1e9f;
  for (int i = 0; i < n; i++) lo = std::min(lo, p[i].y), hi = std::max(hi, p[i].y);
  for (int y = std::max(clip0, (int) ceilf(lo - 0.5f)); y <= std::min(clip1 - 1, (int) floorf(hi - 0.5f)); y++) {
    float x[16];
    int k = 0;
    for (int i = 0; i < n && k < 16; i++) {
      const P2 a = p[i], b = p[(i + 1) % n];
      if ((a.y <= y + 0.5f) != (b.y <= y + 0.5f)) x[k++] = a.x + (b.x - a.x) * (y + 0.5f - a.y) / (b.y - a.y);
    }
    std::sort(x, x + k);
    for (int i = 0; i + 1 < k; i += 2) {
      const int a = std::max(0, (int) ceilf(x[i] - 0.5f)), b = std::min(W - 1, (int) floorf(x[i + 1] - 0.5f));
      if (b >= a) memset(ink + y * W + a, c ? 0xF0 | c : 0, b - a + 1), inked[y] = dirty[y] = 1;
    }
  }
}
// A body seen from above its pole or its orbit: an outline, filled where the Sun shines on it.
inline void half_lit(float cx, float cy, float r, V3 sun, int c) {
  ring(cx, cy, r, c, 2.2f);
  for (int y = (int) (cy - r); y <= (int) (cy + r); y++)
    for (int x = (int) (cx - r); x <= (int) (cx + r); x++) {
      const float dx = (x + 0.5f - cx) / r, dy = (cy - y - 0.5f) / r, q = 1 - dx * dx - dy * dy;
      if (q <= 0 || x < 0 || x >= W || y < clip0 || y >= clip1) continue;
      const float k = (dx * sun.x + dy * sun.y + sqrtf(q) * sun.z) * r;
      if (k > 0) ink[y * W + x] = std::max(ink[y * W + x] >> 4, (int) std::min(15.0f, 15 * k)) << 4 | c, inked[y] = dirty[y] = 1;
    }
}

// ---- small lights over the scene: the ships, and radio on its way ------------------------------------------------------
struct Spark { float x, y, r; uint8_t red, green, blue; float strength; };
inline Spark sparks[24];
inline int nsparks = 0;

// the whole-globe maps, 1024 x 512
inline uint16_t *earth_tex = nullptr;
inline uint8_t *moon_tex = nullptr, *moon_lean = nullptr;

// ---- the ground under Columbia ----------------------------------------------------------------------------------------
// The view ahead from Columbia: the horizon near the top, the ground coming toward the screen. Where each pixel looks is
// the same all the way round, so it is worked out every 8 pixels only when the height changes. The ground itself is kept
// as columns running north to south, because a row of the screen reads it that way. Both are made ahead of time, a little
// in every frame: a piece of ground or a new height all at once would hold the picture up for a quarter of a second.
static const int RING = 1024, DEEP = 480, KNOT = 8, NKNOT = W / KNOT + 1, FINE = 60, LEVELS = 5;
static const int32_t NONE = INT32_MIN;
static constexpr float ROWS_A_DEGREE = DEEP / (2 * GROUND_LAT);
struct Shape {                  // where the pixels look from one height
  int16_t *along = nullptr, *across = nullptr;  // per row and knot, 32nds of a texel
  int16_t *fine = nullptr;      // the same for every pixel of the rows at the horizon, where it bends too fast for that
  uint8_t *level = nullptr;     // and which of the averaged maps those pixels read
  int16_t x0[480], x1[480];
  int top = H;                  // the first row with any ground
  float height = -1;
};
struct Ground {
  uint8_t *tex[LEVELS] = {};    // [column along the orbit][480 rows], lit; each level has half the columns of the last
  uint8_t *light = nullptr;     // how light the ground is, at half the pieces' detail
  Shape shapes[2];
  int shown = 0, row = H;       // the shape in use, and the next row of the other one
  uint16_t *tone = nullptr;     // 8 shades of dither by 256 greys
  int32_t have[4] = {NONE, NONE, NONE, NONE}, making = NONE;
  int made = 0;                 // rows of the piece being made
  bool reading = false;
  Picture picture;
  double u = 0;
  float v = 0;
  const Shape &shape() const { return shapes[shown]; }
};
inline Ground ground;
static constexpr float LENS = 594, LOOK_DOWN = 20.0f / DEG + 0.19f;  // 44 degrees across the screen; horizon high up

// Camera in the craft's own directions: ahead, up, right.
inline V3 ray(float x, float y) {
  const float s = sinf(LOOK_DOWN), c = cosf(LOOK_DOWN), a = (x - 240) / LENS, b = (240 - y) / LENS;
  return unit({c + b * s, -s + b * c, a});
}
// Where a pixel meets the ground: degrees along the orbit and across it, as texels. False above the horizon.
inline bool ground_hit(float x, float y, float height, float &al, float &ac) {
  const float rr = R_MOON + height, c2 = rr * rr - R_MOON * R_MOON;
  const V3 d = ray(x, y);
  const float b = -rr * d.y, q = b * b - c2;
  if (q < 0 || b < 0) return false;
  const float s = b - sqrtf(q);
  const V3 p{d.x * s, rr + d.y * s, d.z * s};
  al = atan2f(p.x, p.y) * DEG * PPD, ac = asinf(std::max(-1.0f, std::min(1.0f, p.z / R_MOON))) * DEG * ROWS_A_DEGREE;
  return true;
}
inline void shape_row(Shape &g, int y) {
  float al, ac;
  g.x0[y] = W, g.x1[y] = 0;
  for (int x = 0; x < W / 2; x++)
    if (ground_hit(x + 0.5f, y, g.height, al, ac)) {
      g.x0[y] = x, g.x1[y] = W - x;  // the view is the same on both sides
      g.top = std::min(g.top, y);
      break;
    }
  for (int k = 0; k < NKNOT; k++) {
    // beyond the horizon: the nearest ground, so the knots next to the edge still join up
    float x = k * KNOT;
    if (g.x1[y] > g.x0[y]) x = std::max(g.x0[y] + 0.5f, std::min(g.x1[y] - 0.5f, x));
    if (!ground_hit(x, y, g.height, al, ac)) al = ac = 0;
    g.along[y * NKNOT + k] = (int16_t) lroundf(al * 32), g.across[y * NKNOT + k] = (int16_t) lroundf(ac * 32);
  }
  if (y < g.top || y >= g.top + FINE) return;
  int16_t *f = g.fine + (y - g.top) * W * 2;
  uint8_t *l = g.level + (y - g.top) * W;
  for (int x = g.x0[y]; x < W / 2; x++) {
    float next, side;
    if (!ground_hit(x + 0.5f, y, g.height, al, ac)) continue;
    const float many = ground_hit(x + 0.5f, y + 1, g.height, next, side) ? al - next : 0;  // columns this row stands for
    const int m = W - 1 - x;
    f[x * 2] = f[m * 2] = (int16_t) lroundf(al * 32), f[x * 2 + 1] = (int16_t) lroundf(ac * 32), f[m * 2 + 1] = -f[x * 2 + 1];
    l[x] = l[m] = many <= 1 ? 0 : many <= 2 ? 1 : many <= 4 ? 2 : many <= 8 ? 3 : 4;
  }
}
// Keeps the shape up with the height. Rows at the horizon take ten times as long as the others.
inline void shape_step(float height, bool now) {
  Ground &g = ground;
  Shape &n = g.shapes[1 - g.shown];
  if (g.row >= H) {
    if (fabsf(height - g.shape().height) < 0.2f) return;
    n.height = height, n.top = H, g.row = 0;
  } else if (now) {
    n.height = height, n.top = H, g.row = 0;
  }
  for (int cost = 0; g.row < H && (now || cost < 30); g.row++) {
    shape_row(n, g.row);
    cost += g.row >= n.top && g.row < n.top + FINE ? 10 : 1;
  }
  if (g.row < H) return;
  touch_rows(std::min(n.top, g.shape().top), H);
  g.shown = 1 - g.shown;
}
// One piece of ground is 8 degrees of it. k counts pieces from GROUND_LON eastward and may be negative: the longitude keeps
// falling as the turns go by.
inline float noon[256], lean[256], glow[256];  // for each column of the piece: the Sun's height, its side, and earthshine
inline int tile_of(int32_t k) { return ((k % 45) + 45) % 45; }
inline void piece_begin(int32_t k, const Sky &s) {
  Ground &g = ground;
  const V3 sun = into(s.moon_axes, s.sun), home = unit(into(s.moon_axes, s.moon * -1.0f));
  for (int x = 0; x < 256; x++) {
    const float lon = (GROUND_LON + tile_of(k) * 8 + (x + 0.5f) / PPD);
    const V3 up = ball(0, lon), east{-sinf(lon / DEG), cosf(lon / DEG), 0};
    const float from = dot(east, sun);
    noon[x] = dot(up, sun), lean[x] = -(from < 0 ? std::min(-0.25f, from) : std::max(0.25f, from)) * (0.8f / 110);
    glow[x] = 16 * std::max(0.0f, dot(up, home));
  }
  g.have[k & 3] = NONE, g.making = k, g.made = 0;
  g.reading = tile_of(k) < GROUND_TILES && g.picture.begin(P_TILE + tile_of(k), 256, DEEP);
}
// Lights and stores 16 more rows of the piece. True when it is finished.
inline bool piece_step() {
  Ground &g = ground;
  const int tile = tile_of(g.making), y0 = g.made;
  const bool mapped = tile < GROUND_TILES;
  static uint8_t lit[16][256];  // gathered here first: in the map, neighbours in a row are far apart
  static float pale[128];
  auto light = [&](int y, const uint8_t *row) {
    const int ya = y >> 1, yb = std::max(0, std::min(239, y & 1 ? ya + 1 : ya - 1)), wide = GROUND_TILES * 128;
    for (int x = 0; x < 128; x++) {
      if (mapped) {
        pale[x] = g.light[ya * wide + tile * 128 + x] * 0.75f + g.light[yb * wide + tile * 128 + x] * 0.25f;
      } else {  // never in sunlight while they were there: the small map of the whole Moon will do
        const float lat = GROUND_LAT * (1 - (y + 0.5f) / 240), lon = GROUND_LON + tile * 8 + (x + 0.5f) / 16 + 180;
        pale[x] = moon_tex[(int) ((90 - lat) * 512 / 180) * 1024 + ((int) (lon * 1024 / 360) & 1023)];
      }
    }
    for (int x = 0; x < 256; x++) {
      const int xa = x >> 1, xb = std::max(0, std::min(127, x & 1 ? xa + 1 : xa - 1));
      const float mu = noon[x] + (row ? (row[x * 3 + 1] - 128) * lean[x] : 0);
      float b = glow[x];
      if (mu > 0) b += 400 * mu / (mu + 0.5f) * std::min(1.0f, noon[x] * 12 + 0.55f);
      lit[y - y0][x] = (uint8_t) std::min(255.0f, b * (pale[xa] * 0.75f + pale[xb] * 0.25f) * (1 / 225.0f));
    }
  };
  if (g.reading) g.reading = g.picture.next(light);
  if (!g.reading)
    for (int y = y0; y < y0 + 16; y++) light(y, nullptr);
  uint16_t sum[16] = {};
  uint8_t *to = g.tex[0] + (g.making & 3) * 256 * DEEP + y0;
  for (int x = 0; x < 256; x++)
    for (int j = 0; j < 16; j++) to[x * DEEP + j] = lit[j][x];
  for (int l = 1; l < LEVELS; l++) {  // averages of 2, 4, 8 and 16 columns
    to = g.tex[l] + (g.making & 3) * (256 >> l) * DEEP + y0;
    for (int x = 0; x < 256 >> l; x++) {
      for (int j = 0; j < 16; j++) {
        sum[j] = 0;
        for (int i = x << l; i < (x + 1) << l; i++) sum[j] += lit[j][i];
        to[x * DEEP + j] = sum[j] >> l;
      }
    }
  }
  g.made += 16;
  if (g.made < DEEP) return false;
  g.have[g.making & 3] = g.making, g.making = NONE;
  return true;
}
// Keeps the ground ready. In view it is finished at once if it isn't there; otherwise the next piece is made in the quarter
// of the map that is free, `steps` blocks a frame, in time for when it comes over the horizon.
inline void ground_ready(const Now &n, bool in_view, int steps) {
  Ground &g = ground;
  shape_step(n.turn.alt, g.shape().height < 0 || fabsf(n.turn.alt - g.shape().height) > 4);
  g.u = (n.turn.lon - GROUND_LON) * (double) PPD, g.v = (GROUND_LAT - n.turn.lat) * ROWS_A_DEGREE;
  const int32_t a = (int32_t) floor(g.u / 256), b = (int32_t) floor((g.u - 21 * PPD) / 256);
  for (;;) {
    int32_t want = NONE;
    for (int32_t k = a; k >= b && want == NONE; k--)
      if (g.have[k & 3] != k) want = k;
    const bool missed = want != NONE && in_view;
    if (want == NONE && a - b < 3 && g.have[(b - 1) & 3] != b - 1) want = b - 1;
    if (want == NONE) return;
    if (g.making != want) piece_begin(want, n.sky);
    while (!piece_step() && (missed || --steps > 0)) {}
    if (!missed) return;
  }
}
A11_HOT void ground_row(int y, uint16_t *out) {
  const Ground &g = ground;
  const Shape &s = g.shapes[g.shown];
  const int x0 = s.x0[y], x1 = s.x1[y];
  if (x1 <= x0) return;
  const int32_t u0 = (int32_t) ((int64_t) (g.u * 256) & (RING * 256 - 1)), v0 = (int32_t) (g.v * 256);
  const uint8_t *bay = BAYER + (y & 3) * 4;
  const uint16_t *tone[4] = {g.tone + (bay[0] >> 1) * 256, g.tone + (bay[1] >> 1) * 256, g.tone + (bay[2] >> 1) * 256, g.tone + (bay[3] >> 1) * 256};
  if (y < s.top + FINE) {
    // a row here stands for many columns of the map, so it reads one where they are averaged: single ones would glitter
    const int16_t *f = s.fine + (y - s.top) * W * 2;
    const uint8_t *level = s.level + (y - s.top) * W;
    for (int x = x0; x < x1; x++) {
      const int l = level[x];
      const int32_t u = (u0 - f[x * 2] * 8 - ((1 << l) - 1) * 128) >> l;
      int iv = (v0 - f[x * 2 + 1] * 8) >> 8;
      iv = iv < 0 ? 0 : iv > DEEP - 1 ? DEEP - 1 : iv;
      const int mask = (RING >> l) - 1, iu = (u >> 8) & mask, fu = (u >> 2) & 63;
      const uint8_t *t = g.tex[l] + iv;
      const int a = t[iu * DEEP], b = t[((iu + 1) & mask) * DEEP];
      out[x] = tone[x & 3][(a * 64 + (b - a) * fu) >> 6];
    }
    return;
  }
  const uint8_t *tex = g.tex[0];
  const int16_t *al = s.along + y * NKNOT, *ac = s.across + y * NKNOT;
  for (int k = x0 / KNOT; k * KNOT < x1; k++) {
    int32_t u = (u0 - al[k] * 8) * 8, v = (v0 - ac[k] * 8) * 8;  // in 2048ths, so steps of an eighth stay whole
    const int32_t du = -(al[k + 1] - al[k]) * 8, dv = -(ac[k + 1] - ac[k]) * 8;
    const int x = k * KNOT;
    if (x >= x0 && x + KNOT <= x1 && du > -64 && du < 64) {
      // Close by, a texel covers several pixels and four neighbours look at the same two columns: read each pair once
      uint16_t *o = out + x;
      for (int half = 0; half < 2; half++, o += 4) {
        const int32_t um = u + du * (half * 4 + 2);
        const int iu = (um >> 11) & (RING - 1), fu = (um >> 5) & 63;
        const uint8_t *p = tex + iu * DEEP, *q = tex + ((iu + 1) & (RING - 1)) * DEEP;
        int was = INT32_MIN, from = 0, rise = 0;
        for (int i = 0; i < 4; i++, v += dv) {
          const int at = v >> 11;
          if (at != was) {
            was = at;
            const int iv = at < 0 ? 0 : at > DEEP - 2 ? DEEP - 2 : at;
            from = p[iv] * 64 + (q[iv] - p[iv]) * fu;
            rise = p[iv + 1] * 64 + (q[iv + 1] - p[iv + 1]) * fu - from;
          }
          o[i] = tone[i][(from * 64 + rise * ((v >> 5) & 63)) >> 12];
        }
      }
      continue;
    }
    for (int i = 0; i < KNOT; i++, u += du, v += dv) {
      if (x + i < x0 || x + i >= x1) continue;
      const int iu = (u >> 11) & (RING - 1), fu = (u >> 5) & 63, fv = (v >> 5) & 63;
      int iv = v >> 11;
      iv = iv < 0 ? 0 : iv > DEEP - 2 ? DEEP - 2 : iv;
      const uint8_t *p = tex + iu * DEEP + iv, *q = tex + ((iu + 1) & (RING - 1)) * DEEP + iv;
      const int a = p[0] * (64 - fv) + p[1] * fv, b = q[0] * (64 - fv) + q[1] * fv;
      out[x + i] = tone[i & 3][(a * (64 - fu) + b * fu) >> 12];
    }
  }
}

// ---- putting rows together ---------------------------------------------------------------------------------------------
inline bool over_ground = false;     // the ground is drawn over the scene's lower part
inline uint8_t strip_rows[H / STRIP];
inline uint32_t pushed = 0;
A11_HOT void flush(int y, int rows, uint16_t *s) {
#ifdef ESP_PLATFORM
  if (px::installing) return;
  for (uint32_t *p = (uint32_t *) s, *end = p + W * rows / 2; p < end; p++) *p = (*p >> 8 & 0x00FF00FF) | (*p & 0x00FF00FF) << 8;
  px::panel->draw_pixels_at(0, y, W, rows, (const uint8_t *) s, esphome::display::COLOR_BITNESS_565, true);
#else
  memcpy(px::buf + y * W, s, W * rows * 2);
#endif
}
A11_HOT void paint_strip(int lane, int i) {
  const int y0 = strip_rows[i] * STRIP;
  uint16_t *s = strip_of[lane];
  for (int j = 0; j < STRIP; j++) {
    const int y = y0 + j;
    uint16_t *o = s + j * W;
    const int sh = shade[y];
    if (!sh) memset(o, 0, W * 2);
    else {
      if (!over_ground || y < ground.shape().top + 60) memcpy(o, scene + y * W, W * 2);
      if (over_ground) ground_row(y, o);
      if (sh < 128) {
        const uint32_t k = sh >> 2;  // both pixels' colours at once, in fifths and sixths of a word
        for (int x = 0; x < W; x++) {
          const uint32_t c = o[x], m = ((c | c << 16) & 0x07E0F81F) * k >> 5 & 0x07E0F81F;
          o[x] = m | m >> 16;
        }
      }
    }
    for (int q = 0; q < nsparks; q++) {
      const Spark &p = sparks[q];
      const float dy = y + 0.5f - p.y;
      if (fabsf(dy) >= p.r) continue;
      const int a = std::max(0, (int) (p.x - p.r)), b = std::min(W - 1, (int) (p.x + p.r) + 1);
      for (int x = a; x <= b; x++) {
        const float dx = x + 0.5f - p.x, d = 1 - (dx * dx + dy * dy) / (p.r * p.r);
        if (d <= 0) continue;
        const int w = (int) (256 * p.strength * d * d);
        int r, g, bl;
        px::unpack(o[x], r, g, bl);
        o[x] = px::rgb(std::min(255, r + (p.red * w >> 8)), std::min(255, g + (p.green * w >> 8)), std::min(255, bl + (p.blue * w >> 8)));
      }
    }
    if (!inked[y]) continue;
    const uint8_t *k = ink + y * W;
    for (int x = 0; x < W; x++) {
      if (!(x & 3) && !*(const uint32_t *) (k + x)) {  // four empty pixels at once
        x += 3;
        continue;
      }
      const int a = k[x] >> 4;
      if (!a) continue;
      const uint32_t c = ink_565[k[x] & 15];
      if (a == 15) {
        o[x] = c;
        continue;
      }
      const uint32_t b = o[x], w = a * 2 + 1, B = (b | b << 16) & 0x07E0F81F, C = (c | c << 16) & 0x07E0F81F;
      const uint32_t m = (B * (32 - w) + C * w) >> 5 & 0x07E0F81F;
      o[x] = m | m >> 16;
    }
  }
  flush(y0, STRIP, s);
}
inline void paint() {
  int n = 0;
  for (int i = 0; i < H / STRIP; i++) {
    bool any = false;
    for (int j = 0; j < STRIP; j++) any |= dirty[i * STRIP + j];
    if (any) strip_rows[n++] = i;
  }
  memset(dirty, 0, sizeof(dirty));
  if (n) share(paint_strip, n);
  pushed += n;
}

// ---- globes --------------------------------------------------------------------------------------------------------------
struct Disc {
  bool on = false, moon = false;
  float x = 0, y = 0;       // where its middle is on the screen
  float lens = 0;           // pixels per unit of slope
  float far_ = 0, radius = 1;
  float edge = 0;           // its radius on the screen
  V3 ahead, right, down;    // the camera, in the body's own axes
  V3 sun;                   // in the body's axes
  float glow = 0.02f;       // light on its night side
};
inline Disc discs[2];
inline int disc_y0 = 0, disc_y1 = 0;  // rows of the scene they may use

// Looks at a body from `from` (kilometres from its middle, in its own axes), north up.
inline void aim(Disc &d, bool moon, V3 from, V3 sun, float lens, float x, float y) {
  d.on = true, d.moon = moon, d.radius = moon ? R_MOON : R_EARTH, d.lens = lens, d.x = x, d.y = y;
  d.far_ = std::max(d.radius * 1.02f, len(from));
  d.ahead = unit(from * -1.0f);
  const V3 up = unit(V3{0, 0, 1} - d.ahead * d.ahead.z);
  d.right = cross(d.ahead, up), d.down = up * -1.0f;
  d.sun = sun;
  d.edge = lens * d.radius / sqrtf(d.far_ * d.far_ - d.radius * d.radius);
  d.glow = moon ? 0.13f : 0.045f;
}
inline __attribute__((always_inline)) float fast_atan2(float y, float x) {  // good to a five-hundredth of a degree, in turns
  const float ax = fabsf(x), ay = fabsf(y), a = std::min(ax, ay) / std::max(1e-9f, std::max(ax, ay)), s = a * a;
  float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
  if (ay > ax) r = 1.57079637f - r;
  if (x < 0) r = 3.14159274f - r;
  return (y < 0 ? -r : r) * 0.159154943f;
}
inline float *lat_row = nullptr;  // from the sine of the latitude, in 1024 steps, to a map row
A11_HOT void disc_row(const Disc &d, int y, uint16_t *out) {
  const float dy = y + 0.5f - d.y, e = d.edge + 1;
  if (dy * dy >= e * e) return;
  const float half = sqrtf(e * e - dy * dy);
  const int x0 = std::max(0, (int) (d.x - half)), x1 = std::min(W - 1, (int) (d.x + half) + 1);
  const float il = 1 / d.lens, py = dy * il, c0 = d.far_ * d.far_ - d.radius * d.radius, ir = 1 / d.radius;
  for (int x = x0; x <= x1; x++) {
    const float dx = x + 0.5f - d.x, rr = sqrtf(dx * dx + dy * dy), cover = d.edge - rr + 0.5f;
    if (cover <= 0) continue;
    const float px = dx * il, a = 1 + px * px + py * py;
    const float s = (d.far_ - sqrtf(std::max(0.0f, d.far_ * d.far_ - a * c0))) / a;
    const float f = (s - d.far_) * ir, g = s * px * ir, h = s * py * ir;  // the spot's own up, in the camera's directions
    const V3 n{d.ahead.x * f + d.right.x * g + d.down.x * h, d.ahead.y * f + d.right.y * g + d.down.y * h,
               d.ahead.z * f + d.right.z * g + d.down.z * h};
    const float mu = n.x * d.sun.x + n.y * d.sun.y + n.z * d.sun.z;
    const float lon = (fast_atan2(n.y, n.x) + 0.5f) * 1024;
    const float row = lat_row[(int) ((std::max(-1.0f, std::min(1.0f, n.z)) + 1) * 511.5f)];
    const int ix = (int) lon & 1023, iy = (int) row, at = iy * 1024 + ix, bt = iy * 1024 + ((ix + 1) & 1023);
    const int down = iy < 511 ? 1024 : 0;
    const float fx = lon - (int) lon, fy = row - iy;
    int r, gr, b;
    if (d.moon) {
      const float side = std::max(1e-3f, sqrtf(n.x * n.x + n.y * n.y));
      const float east = (n.x * d.sun.y - n.y * d.sun.x) / side;
      const float le = (moon_lean[at] * (1 - fx) + moon_lean[bt] * fx - 128) * (1 / 512.0f);
      const float m = mu - le * east * 1.6f;
      float l = d.glow;
      if (m > 0 && mu > -0.05f) {
        const float back = std::max(0.05f, -f);
        l += 1.45f * m / (m + back + 0.15f) * std::min(1.0f, (mu + 0.05f) * 9);
      }
      const float top = moon_tex[at] * (1 - fx) + moon_tex[bt] * fx, bot = moon_tex[at + down] * (1 - fx) + moon_tex[bt + down] * fx;
      const float v = (top * (1 - fy) + bot * fy) * l * 0.95f;
      r = (int) v, gr = (int) (v * 0.985f), b = (int) (v * 0.95f);
    } else {
      float R[4], G[4], B[4];
      const int w[4] = {at, bt, at + down, bt + down};
      for (int i = 0; i < 4; i++) {
        const int c = earth_tex[w[i]];
        R[i] = (c >> 11) * 8.2f, G[i] = (c >> 5 & 63) * 4.05f, B[i] = (c & 31) * 8.2f;
      }
      const float w0 = (1 - fx) * (1 - fy), w1 = fx * (1 - fy), w2 = (1 - fx) * fy, w3 = fx * fy;
      float l = d.glow;
      if (mu > -0.06f) l += std::min(1.0f, (mu + 0.06f) * 1.55f);
      const float air = std::max(0.0f, std::min(1.0f, mu + 0.1f)) * (1 + f) * (1 + f) * 0.75f;  // haze thickens at the edge
      r = (int) ((R[0] * w0 + R[1] * w1 + R[2] * w2 + R[3] * w3) * l * (1 - air * 0.6f) + 70 * air);
      gr = (int) ((G[0] * w0 + G[1] * w1 + G[2] * w2 + G[3] * w3) * l * (1 - air * 0.5f) + 130 * air);
      b = (int) ((B[0] * w0 + B[1] * w1 + B[2] * w2 + B[3] * w3) * l * (1 - air * 0.35f) + 215 * air);
    }
    if (cover < 1) {
      int r0, g0, b0;
      px::unpack(out[x], r0, g0, b0);
      r = (int) (r * cover + r0 * (1 - cover)), gr = (int) (gr * cover + g0 * (1 - cover)), b = (int) (b * cover + b0 * (1 - cover));
    }
    out[x] = dither(x, y, r, gr, b);
  }
}
A11_HOT void disc_strip(int, int i) {
  const int y = disc_y0 + i;
  uint16_t *o = scene + y * W;
  memset(o, 0, W * 2);
  for (const Disc &d : discs)
    if (d.on) disc_row(d, y, o);
}
inline void draw_discs(int y0, int y1) {
  disc_y0 = y0, disc_y1 = y1;
  share(disc_strip, y1 - y0);
  touch_rows(y0, y1);
}

// ---- dots on the scene ----------------------------------------------------------------------------------------------------
inline void blend(int x, int y, uint32_t c, float a) {
  if (x < 0 || y < 0 || x >= W || y >= H || a <= 0) return;
  int r, g, b;
  uint16_t &o = scene[y * W + x];
  px::unpack(o, r, g, b);
  a = std::min(1.0f, a);
  o = px::rgb(r + (int) (((int) (c >> 16) - r) * a), g + (int) (((int) (c >> 8 & 255) - g) * a), b + (int) (((int) (c & 255) - b) * a));
}
inline void dot_at(float x, float y, float r, uint32_t c, float a = 1) {
  for (int j = (int) (y - r - 1); j <= (int) (y + r + 1); j++)
    for (int i = (int) (x - r - 1); i <= (int) (x + r + 1); i++) {
      const float dx = i + 0.5f - x, dy = j + 0.5f - y;
      blend(i, j, c, a * (r - sqrtf(dx * dx + dy * dy) + 0.5f));
    }
}

// ---- start ------------------------------------------------------------------------------------------------------------------
inline void draw_begin() {
  scene = (uint16_t *) slow_alloc(W * H * 2), ink = (uint8_t *) slow_alloc(W * H);
  for (uint16_t *&s : strip_of) s = (uint16_t *) fast_alloc(W * STRIP * 2);
  for (int i = 0; i < NINKS; i++) ink_565[i] = px::hex(INK_RGB[i]);
  memset(dirty, 1, sizeof(dirty));
  lat_row = (float *) fast_alloc(1025 * sizeof(float));
  for (int i = 0; i < 1025; i++) lat_row[i] = std::max(0.0f, std::min(511.0f, (0.5f - asinf(std::min(1.0f, i / 511.5f - 1)) / 3.14159265f) * 512 - 0.5f));
  Ground &g = ground;
  for (int l = 0; l < LEVELS; l++) g.tex[l] = (uint8_t *) slow_alloc((RING >> l) * DEEP);
  g.light = (uint8_t *) slow_alloc(GROUND_TILES * 128 * 240);
  for (Shape &n : g.shapes) {
    n.along = (int16_t *) slow_alloc(H * NKNOT * 2), n.across = (int16_t *) slow_alloc(H * NKNOT * 2);
    n.fine = (int16_t *) slow_alloc(FINE * W * 4), n.level = (uint8_t *) slow_alloc(FINE * W);
  }
  g.tone = (uint16_t *) fast_alloc(8 * 256 * 2);
  for (int d = 0; d < 8; d++)
    for (int v = 0; v < 256; v++) {
      const int r = std::min(255, v + d), gr = std::min(255, (int) (v * 0.985f) + d / 2), b = std::min(255, (int) (v * 0.94f) + d);
      g.tone[d * 256 + v] = (r & 0xF8) << 8 | (gr & 0xFC) << 3 | b >> 3;
    }
}
// The maps take a second to open, so they come after the first picture is up.
inline bool maps_open = false;
inline void maps_begin() {
  Picture wide;  // the maps are wider than anything after them, so this one's room is given back
  earth_tex = (uint16_t *) slow_alloc(1024 * 512 * 2), moon_tex = (uint8_t *) slow_alloc(1024 * 512), moon_lean = (uint8_t *) slow_alloc(1024 * 512);
  open_jpeg(wide, P_EARTH, 1024, 512, [](int y, const uint8_t *p) {
    for (int x = 0; x < 1024; x++) earth_tex[y * 1024 + x] = dither(x, y, p[x * 3], p[x * 3 + 1], p[x * 3 + 2]);
  });
  auto grey = [](uint8_t *to, int w) { return [to, w](int y, const uint8_t *p) { for (int x = 0; x < w; x++) to[y * w + x] = p[x * 3 + 1]; }; };
  open_jpeg(wide, P_MOON, 1024, 512, grey(moon_tex, 1024));
  open_jpeg(wide, P_MOON_LEAN, 1024, 512, grey(moon_lean, 1024));
  open_jpeg(wide, P_GROUND, GROUND_TILES * 128, 240, grey(ground.light, GROUND_TILES * 128));
  wide.close();
  maps_open = true;
}

}  // namespace apollo11
