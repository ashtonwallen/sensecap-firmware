// Sandpile: coloured sand poured grain by grain into a glass, sand-art style, from a spout that
// wanders. Each grain sits until the slope beside it gets too steep, then slides one place down,
// and may tip its neighbours (an Oslo-model pile, with each column's tipping point re-rolled after
// every slide), so avalanches of every size run down the slopes, lit up as they go. The largest
// avalanche today is kept in the corner. When the glass is full it drains out and starts again.
// Tap: drop a handful of sand there.
#pragma once

namespace diorama {
namespace sand {
static const int X0 = 12, NC = 68, Y_BOT = 153, ROWS = 120, NFALL = 96, NFLASH = 600, QN = 512;
struct Fall { float x, y, v; uint16_t c; uint8_t live; };
struct Flash { uint8_t c, row, age, hue; };

inline uint16_t *bg = nullptr, *grain = nullptr;  // grain colours, column-major [c * ROWS + row]
inline int16_t h[NC];
inline uint8_t z[NC];
inline Fall fall[NFALL];
inline Flash flash[NFLASH];
inline int nflash_i = 0;
inline uint8_t q[QN], inq[NC];
inline int qh = 0, qt = 0, aval = 0, best_today = 0, last_big = 0, day_seen = -1;
inline float spout = 34, spout_goal = 34, spout_v = 0.04f;
inline int hold_t = 0, layer_n = 0, layer_len = 300, pal_i = 0, drain = 0;
inline uint16_t cur_a = 0, cur_b = 0;

static const uint16_t PAL[] = {0xEF39, 0xD3C7, 0xF5EA, 0x5C94, 0x82D2, 0x39E8, 0xE3D1, 0x7D4B, 0x4376, 0xFE6F};

inline void build_bg() {
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  grain = (uint16_t *) heap_caps_malloc(NC * ROWS * 2, MALLOC_CAP_SPIRAM);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint16_t c = mix(rgb(34, 40, 62), rgb(14, 16, 26), y / (float) H);
      if (x >= X0 - 2 && x < X0 + NC * 2 + 2 && y > 26 && y <= Y_BOT + 2) {
        c = mix(rgb(48, 58, 78), rgb(26, 30, 44), y / (float) H);  // inside the glass
        if (x == X0 - 2 || x == X0 + NC * 2 + 1 || y == Y_BOT + 2) c = rgb(150, 176, 196);  // glass walls
        if (x == X0 + 2 && y > 34 && y < 120) c = mix(c, rgb(255, 255, 255), 0.25f);    // a highlight
      }
      bg[y * W + x] = c;
    }
}

inline void push(int c) {
  if (c < 0 || c >= NC || inq[c]) return;
  inq[c] = 1, q[qt] = c, qt = (qt + 1) % QN;
}

inline uint16_t next_colour() {  // layers of colour, blending from one to the next, each grain a little different
  if (++layer_n >= layer_len) {
    layer_n = 0, layer_len = 150 + rnd() % 450;
    cur_a = cur_b, pal_i = (pal_i + 1 + rnd() % 3) % 10, cur_b = PAL[pal_i];
  }
  uint16_t c = mix(cur_a, cur_b, std::min(1.0f, layer_n / 60.0f));
  int r, g, b;
  unpack(c, r, g, b);
  int j = (int) (rnd() % 31) - 15;
  return rgb(std::clamp(r + j, 0, 255), std::clamp(g + j, 0, 255), std::clamp(b + j, 0, 255));
}

inline void reset_glass() {
  for (int c = 0; c < NC; c++) h[c] = 0, z[c] = 1 + rnd() % 2, inq[c] = 0;
  qh = qt = 0, aval = 0, drain = 0;
  for (auto &f : fall) f.live = 0;
  for (auto &f : flash) f.age = 255;
  cur_a = PAL[rnd() % 10], cur_b = PAL[pal_i = rnd() % 10], layer_n = 0;
}

inline void init() {
  if (!bg) build_bg();
  reset_glass();
  spout = spout_goal = frange(8, NC - 8);
}

inline void drop(float x, float y, int n) {
  for (int k = 0; k < n; k++)
    for (auto &f : fall)
      if (!f.live) {
        f = {x + frange(-2.5f, 2.5f), y - frange(0, 6), frange(0.3f, 1.0f), next_colour(), 1};
        break;
      }
}

inline void tap(int x, int y) {
  if (drain) return;
  int c = (x - X0) / 2;
  if (c < 0 || c >= NC) return;
  drop(x, std::min(y, Y_BOT - h[c] - 2), 40);
}

inline void topple(int c) {  // one grain off the top of column c, down the steeper side
  int dl = c > 0 ? h[c] - h[c - 1] : -99, dr = c < NC - 1 ? h[c] - h[c + 1] : -99;
  bool l = dl > z[c], r = dr > z[c];
  if (!l && !r) return;
  int to = (l && r) ? (dl > dr ? c - 1 : (dr > dl ? c + 1 : (rnd() % 2 ? c - 1 : c + 1))) : (l ? c - 1 : c + 1);
  uint16_t col = grain[c * ROWS + h[c] - 1];
  h[c]--;
  if (h[to] < ROWS) grain[to * ROWS + h[to]] = col, h[to]++;
  z[c] = 1 + rnd() % 2;  // a new tipping point for this column
  aval++;
  Flash &f = flash[nflash_i];
  nflash_i = (nflash_i + 1) % NFLASH;
  int lg = 0;
  for (int s = aval; s > 1; s >>= 1) lg++;
  f = {(uint8_t) to, (uint8_t) (h[to] - 1), 0, (uint8_t) std::min(lg, 12)};
  push(c), push(c - 1), push(c + 1), push(to - 1), push(to + 1), push(to);
}

inline void step() {
  if (clock_ok()) {  // a new day clears the record
    int day = (int) ((utc_now() + tz_min * 60.0) / 86400.0);
    if (day != day_seen) day_seen = day, best_today = 0;
  }
  if (drain) {  // emptying out through the bottom
    if (frame_no % 2 == 0) {
      for (int c = 0; c < NC; c++)
        if (h[c] > 0) {
          memmove(grain + c * ROWS, grain + c * ROWS + 1, (h[c] - 1) * 2);
          h[c]--;
        }
      if (--drain == 0) reset_glass();
    }
    return;
  }
  // the spout wanders, or holds still for a while and builds a cone
  if (--hold_t <= 0) {
    int mode = rnd() % 3;
    spout_goal = frange(3, NC - 4), spout_v = mode == 0 ? 0 : frange(0.01f, 0.06f);
    hold_t = 900 + rnd() % 2400;
    if (mode == 0) spout_goal = spout;
  }
  if (fabsf(spout_goal - spout) > spout_v) spout += spout_goal > spout ? spout_v : -spout_v;
  if (frame_no % 2 == 0 && qh == qt) drop(X0 + spout * 2 + 1, 24, 1);  // pour slowly: the next grain waits for the pile to settle
  // falling grains
  for (auto &f : fall) {
    if (!f.live) continue;
    f.v = std::min(3.0f, f.v + 0.12f), f.y += f.v;
    int c = std::clamp((int) ((f.x - X0) / 2), 0, NC - 1);
    if (f.y >= Y_BOT - h[c]) {
      if (h[c] < ROWS) grain[c * ROWS + h[c]] = f.c, h[c]++;
      f.live = 0;
      push(c);
    }
  }
  // relax the pile, a few slides a frame so the avalanches can be seen running
  for (int k = 0; k < 14 && qh != qt; k++) {
    int c = q[qh];
    qh = (qh + 1) % QN, inq[c] = 0;
    topple(c);
  }
  if (qh == qt && aval) {  // the avalanche is over
    if (aval > best_today) best_today = aval;
    if (aval > 20) last_big = aval;
    aval = 0;
  }
  for (auto &f : flash)
    if (f.age < 255) f.age++;
  int full = 0;
  for (int c = 0; c < NC; c++) full = std::max(full, (int) h[c]);
  if (full >= ROWS - 4) drain = ROWS;
}

inline void draw() {
  memcpy(px, bg, W * H * 2);
  for (int c = 0; c < NC; c++) {
    const uint16_t *g = grain + c * ROWS;
    int x = X0 + c * 2;
    for (int r = 0; r < h[c]; r++) {
      uint16_t *p = px + (Y_BOT - r) * W + x;
      p[0] = g[r], p[1] = g[r];
    }
  }
  static const uint16_t HUE[13] = {0xFFF6, 0xFFEC, 0xFF64, 0xFEA0, 0xFD20, 0xFB0A, 0xF8F2, 0xC81F, 0x7A1F, 0x2C9F, 0x07FF, 0x07F0, 0xFFFF};
  for (auto &f : flash) {
    if (f.age >= 24 || f.row >= h[f.c]) continue;
    int y = Y_BOT - f.row, x = X0 + f.c * 2;
    uint16_t c = mix(HUE[f.hue], grain[f.c * ROWS + f.row], f.age / 24.0f);
    put(x, y, c), put(x + 1, y, c);
  }
  for (auto &f : fall)
    if (f.live) put((int) f.x, (int) f.y, f.c);
  if (!drain) {  // the spout
    int sx = X0 + (int) (spout * 2) + 1;
    rect(sx - 3, 14, 7, 3, rgb(160, 150, 130)), rect(sx - 1, 17, 3, 5, rgb(140, 130, 110));
    put(sx, 22, cur_b);
  }
  char buf[24];
  snprintf(buf, sizeof buf, "MAX %d", best_today);
  int w = (int) strlen(buf) * 6 - 1;
  text(W - 4 - w, 4, buf, rgb(220, 214, 196));
}
}  // namespace sand
}  // namespace diorama
