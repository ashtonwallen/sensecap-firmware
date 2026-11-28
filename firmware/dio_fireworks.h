// Fireworks over a lake: a small town across the water, shells going up from a barge. Shows come
// in waves: a few test shells, a run of mixed shells that builds, a finale, then the smoke drifts
// off and it goes quiet for a while. Shell kinds: peony, chrysanthemum, willow, palm, ring,
// crossette, strobe, crackle and comet. Bright sparks show again in the lake, broken by ripples.
// Tap: a shell bursts there.
#pragma once

namespace diorama {
namespace fw {
static const int NP = 700, NSH = 10, NSM = 70, LAKE = 112, BARGE_X = 80;
enum { PEONY, CHRYS, WILLOW, PALM, RING, CROSS, STROBE, CRACKLE, COMET, NKIND };
enum { QUIET, OPENING, MAIN, FINALE, CLEAR };
struct Part { float x, y, vx, vy; int16_t life, max; uint8_t col, kind, trail, flags; };
struct Shell { float x, y, vy, ty; uint8_t live, kind, col, col2; };
struct Smoke { float x, y, r, a; };
struct State {
  Part p[NP];
  Shell sh[NSH];
  Smoke sm[NSM];
  int phase, phase_t, next, flash;
  float wind;
};
inline State *S = nullptr;
inline uint16_t *bg = nullptr;
static const uint8_t PAL[][3] = {{255, 60, 50},  {60, 230, 90},  {80, 120, 255}, {255, 200, 80}, {230, 230, 240},
                                  {200, 80, 255}, {255, 140, 40}, {60, 230, 230}, {255, 110, 190}};
static const int NCOL = 9, GOLD = 3, SILVER = 4;

inline void build_bg() {
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  uint32_t seed = 77;
  auto R = [&]() { seed = seed * 1103515245u + 12345u; return seed >> 16; };
  // the skyline: blocks of different heights, a church spire, a water tower
  static int16_t top[W];
  int x = 0;
  while (x < W) {
    int w = 4 + R() % 9, h = 4 + R() % 12;
    if (x > 60 && x < 100) h = 2 + R() % 5;  // the waterfront park in the middle
    for (int i = x; i < x + w && i < W; i++) top[i] = LAKE - 2 - h;
    x += w;
  }
  for (int i = 0; i < 3; i++) top[118 + i] = LAKE - 30;  // the spire
  for (int k = 0; k < 10; k++) top[117 + k / 3 + 1] = std::min<int>(top[117 + k / 3 + 1], LAKE - 22 + k / 3);
  for (int i = 30; i < 37; i++) top[i] = std::min<int>(top[i], LAKE - 24);  // the water tower
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint16_t c;
      if (y < LAKE) {
        c = mix(rgb(4, 6, 20), rgb(26, 24, 54), powf(y / (float) LAKE, 1.6f));
        if (R() % 260 == 0 && y < 80) c = mix(c, rgb(200, 200, 220), 0.3f + (R() % 50) / 100.0f);
        if (y >= top[x]) {
          c = rgb(10, 10, 18);
          if (x >= 30 && x < 37 && y > LAKE - 20 && y < LAKE - 2 && x != 33) c = rgb(10, 10, 18);
          if (x >= 30 && x < 37 && y >= LAKE - 20 && y < LAKE - 4 && (x == 30 || x == 36)) c = rgb(10, 10, 18);
          if (x > 30 && x < 36 && y >= LAKE - 20 && y < LAKE - 4 && x != 33) c = rgb(4, 6, 20);  // legs
          uint32_t h = ((x / 3) * 7919u) ^ ((y / 3) * 104729u);
          h = (h ^ (h >> 7)) * 2654435761u >> 20;
          if (y > top[x] + 1 && (x % 3) == 1 && (y % 3) == 1 && (h % 5) == 0) c = (h % 3) ? rgb(220, 170, 80) : rgb(150, 190, 220);  // lit windows
        }
        if (y >= LAKE - 2) c = rgb(14, 14, 22);  // the shore
      } else {
        float t = (y - LAKE) / (float) (H - LAKE);
        c = mix(rgb(6, 8, 22), rgb(2, 4, 12), t);
      }
      bg[y * W + x] = c;
    }
  for (int i = -8; i <= 8; i++) bg[(LAKE + 6) * W + BARGE_X + i] = rgb(30, 26, 24), bg[(LAKE + 7) * W + BARGE_X + i] = rgb(20, 18, 16);
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    build_bg();
  }
  memset(S, 0, sizeof(State));
  S->phase = OPENING, S->phase_t = 600, S->next = 20, S->wind = frange(-0.04f, 0.04f);
}

inline Part *spark(float x, float y, float vx, float vy, int life, int col, int kind, int trail) {
  for (int k = 0; k < 40; k++) {  // look a little way for a free slot
    Part &p = S->p[rnd() % NP];
    if (p.life <= 0) {
      p = {x, y, vx, vy, (int16_t) life, (int16_t) life, (uint8_t) col, (uint8_t) kind, (uint8_t) trail, 0};
      return &p;
    }
  }
  return nullptr;
}

inline void puff(float x, float y, float r) {
  Smoke *best = &S->sm[0];
  for (auto &s : S->sm)
    if (s.a < best->a) best = &s;
  *best = {x, y, r, 1.0f};
}

inline void burst(float x, float y, int kind, int col, int col2) {
  S->flash = std::max(S->flash, 6);
  puff(x, y, 6), puff(x + frange(-6, 6), y + frange(-4, 4), 4);
  float sz = frange(0.8f, 1.1f);
  switch (kind) {
    case PEONY:
    case CHRYS:
    case STROBE:
    case CRACKLE: {
      int n = kind == CHRYS ? 70 : 55;
      for (int i = 0; i < n; i++) {
        float a = frand() * 6.2832f, v = sz * (1.4f + 0.3f * frand()) * (i % 2 ? 1 : 0.75f);
        int c = (kind == STROBE || kind == CRACKLE) ? SILVER : (i % 3 == 0 && col2 >= 0 ? col2 : col);
        spark(x, y, cosf(a) * v, sinf(a) * v, 40 + rnd() % 20 + (kind == CHRYS) * 10, c, kind, kind == CHRYS ? 4 : 1);
      }
      break;
    }
    case WILLOW:
      for (int i = 0; i < 60; i++) {
        float a = frand() * 6.2832f, v = sz * (1.0f + 0.5f * frand());
        spark(x, y, cosf(a) * v, sinf(a) * v, 110 + rnd() % 40, GOLD, WILLOW, 6);
      }
      break;
    case PALM:
      for (int arm = 0; arm < 8; arm++) {
        float a = arm * 0.785f + frange(-0.1f, 0.1f) - 1.5708f;
        for (int k = 0; k < 4; k++) spark(x, y, cosf(a) * (1.4f + k * 0.08f) * sz, sinf(a) * (1.4f + k * 0.08f) * sz - 0.2f, 60 + rnd() % 15, k ? GOLD : col, PALM, 6);
      }
      break;
    case RING: {
      float tilt = frange(0.3f, 1.0f), rot = frange(-0.6f, 0.6f);
      for (int i = 0; i < 44; i++) {
        float a = i * 6.2832f / 44, ex = cosf(a), ey = sinf(a) * tilt;
        float vx = ex * cosf(rot) - ey * sinf(rot), vy = ex * sinf(rot) + ey * cosf(rot);
        spark(x, y, vx * sz * 1.5f, vy * sz * 1.5f, 50 + rnd() % 8, col, RING, 1);
      }
      break;
    }
    case CROSS:
      for (int i = 0; i < 14; i++) {
        float a = frand() * 6.2832f;
        spark(x, y, cosf(a) * 1.2f, sinf(a) * 1.2f, 26 + rnd() % 6, col, CROSS, 3);
      }
      break;
  }
}

inline void launch(int kind, float x) {
  for (auto &s : S->sh)
    if (!s.live) {
      int col = rnd() % NCOL;
      s = {x, (float) LAKE + 5, frange(-2.4f, -2.0f), frange(18, 52), 1, (uint8_t) kind, (uint8_t) col, (uint8_t) (rnd() % 2 ? rnd() % NCOL : col)};
      puff(x, LAKE + 3, 3);
      return;
    }
}
inline int pick_kind(bool fancy) {
  static const uint8_t common[] = {PEONY, PEONY, CHRYS, CHRYS, WILLOW, PALM, RING, CROSS, STROBE, CRACKLE, COMET};
  return fancy ? common[rnd() % 11] : (rnd() % 3 ? PEONY : CHRYS);
}

inline void tap(int x, int y) {
  if (y > LAKE - 6) y = LAKE - 20;
  int kind = pick_kind(true);
  if (kind == COMET) kind = PEONY;
  burst(x, y, kind, rnd() % NCOL, rnd() % NCOL);
}

inline void step() {
  // the show: quiet, a few openers, the main run, a finale, then the smoke clears
  if (--S->phase_t <= 0) {
    switch (S->phase) {
      case QUIET: S->phase = OPENING, S->phase_t = 400 + rnd() % 300; break;
      case OPENING: S->phase = MAIN, S->phase_t = 2400 + rnd() % 2400; break;
      case MAIN: S->phase = FINALE, S->phase_t = 260 + rnd() % 160; break;
      case FINALE: S->phase = CLEAR, S->phase_t = 600; break;
      case CLEAR: S->phase = QUIET, S->phase_t = 1800 + rnd() % 4200, S->wind = frange(-0.05f, 0.05f); break;
    }
  }
  if (--S->next <= 0) {
    float x = BARGE_X + frange(-7, 7);
    switch (S->phase) {
      case QUIET:
        if (rnd() % 4 == 0) launch(PEONY, x);  // somebody's own rocket down the shore
        S->next = 400 + rnd() % 600;
        break;
      case OPENING: launch(pick_kind(false), x), S->next = 80 + rnd() % 80; break;
      case MAIN: {
        float build = 1 - S->phase_t / 4800.0f;  // it gets busier as it goes
        launch(pick_kind(true), x);
        if (rnd() % 3 == 0) launch(pick_kind(true), x + frange(-8, 8));
        S->next = (int) (40 - 22 * build) + rnd() % 25;
        break;
      }
      case FINALE:
        for (int k = 0; k < 2 + (int) (rnd() % 2); k++) launch(rnd() % 2 ? PEONY : (rnd() % 2 ? WILLOW : CRACKLE), x + frange(-10, 10));
        S->next = 6 + rnd() % 8;
        break;
      default: S->next = 50;
    }
  }
  // shells rise on a little spark trail, slow, and burst near the top
  for (auto &s : S->sh) {
    if (!s.live) continue;
    s.y += s.vy, s.vy += 0.03f, s.x += S->wind * 2;
    if (rnd() % 2) spark(s.x + frange(-0.4f, 0.4f), s.y + 1, frange(-0.06f, 0.06f), 0.15f, 8 + rnd() % 6 + (s.kind == COMET) * 14, s.kind == COMET ? s.col : GOLD, COMET, s.kind == COMET ? 3 : 0);
    if (s.vy > -0.3f || s.y < s.ty) {
      s.live = 0;
      if (s.kind == COMET) {  // a comet just fizzles into a few stars
        for (int k = 0; k < 10; k++) spark(s.x, s.y, frange(-0.5f, 0.5f), frange(-0.5f, 0.2f), 30, s.col, PEONY, 2);
      } else
        burst(s.x, s.y, s.kind, s.col, s.col2);
    }
  }
  // sparks: drag, gravity, the wind; crossettes split, crackle pops at the end
  for (auto &p : S->p) {
    if (p.life <= 0) continue;
    float drag = p.kind == WILLOW ? 0.95f : (p.kind == PALM ? 0.965f : 0.955f), g = p.kind == WILLOW ? 0.012f : 0.02f;
    p.vx = p.vx * drag + S->wind * 0.05f, p.vy = p.vy * drag + g;
    p.x += p.vx, p.y += p.vy;
    p.life--;
    if (p.kind == CROSS && p.life == 1) {
      for (int k = 0; k < 4; k++) {
        float a = k * 1.5708f + frange(-0.3f, 0.3f);
        spark(p.x, p.y, cosf(a) * 0.6f, sinf(a) * 0.6f, 24 + rnd() % 8, p.col, PEONY, 2);
      }
    }
    if (p.kind == CRACKLE && p.life == 8 && rnd() % 2) p.flags = 1;  // a pop
    if (p.y > LAKE - 1) p.life = 0;
  }
  for (auto &s : S->sm) {  // the smoke drifts with the wind, spreads and thins
    if (s.a <= 0) continue;
    s.x += S->wind * 3 + 0.01f, s.y -= 0.01f, s.r += 0.02f, s.a -= 0.0015f;
  }
  if (S->flash > 0) S->flash--;
}

inline void spark_color(const Part &p, int &r, int &g, int &b) {
  float f = p.life / (float) p.max;  // white hot, then the colour, then a dull red
  const uint8_t *c = PAL[p.col];
  if (f > 0.85f) {
    float t = (f - 0.85f) / 0.15f;
    r = c[0] + (255 - c[0]) * t, g = c[1] + (255 - c[1]) * t, b = c[2] + (255 - c[2]) * t;
  } else if (f > 0.25f)
    r = c[0], g = c[1], b = c[2];
  else {
    float t = f / 0.25f;
    r = (c[0] * t + 120 * (1 - t)) * t, g = c[1] * t * t, b = c[2] * t * t;
  }
}

inline void draw() {
  memcpy(px, bg, W * H * 2);
  // smoke, lit faintly by whatever is bursting near it
  for (auto &s : S->sm) {
    if (s.a <= 0) continue;
    int r = (int) s.r, cx = (int) s.x, cy = (int) s.y;
    float lit = 0.25f + S->flash * 0.08f;
    for (int j = -r; j <= r; j++)
      for (int i = -r; i <= r; i++) {
        float d = (i * i + j * j) / (float) (r * r + 1);
        if (d >= 1 || cy + j >= LAKE - 2) continue;
        int v = (int) (s.a * (1 - d) * 30 * lit);
        if (v > 0 && ((i + j + cx) & 1)) add_light(cx + i, cy + j, v, v, v + 4);
      }
  }
  // sparks: a head and a fading tail back along the path
  for (auto &p : S->p) {
    if (p.life <= 0) continue;
    if (p.kind == STROBE && ((frame_no + (&p - S->p)) / 3) % 2) continue;
    int r, g, b;
    spark_color(p, r, g, b);
    if (p.flags) r = g = b = 255;  // a crackle pop
    int x = (int) p.x, y = (int) p.y;
    add_light(x, y, r, g, b);
    if (p.flags) add_light(x + 1, y, 160, 160, 160), add_light(x - 1, y, 160, 160, 160), add_light(x, y + 1, 160, 160, 160), add_light(x, y - 1, 160, 160, 160);
    if (p.life > p.max - 6 && p.kind != COMET) add_light(x + 1, y, r / 3, g / 3, b / 3), add_light(x, y + 1, r / 3, g / 3, b / 3);
    for (int k = 1; k <= p.trail; k++) {
      float f = 1 - k / (float) (p.trail + 1);
      int tx = (int) (p.x - p.vx * k * 1.6f), ty = (int) (p.y - p.vy * k * 1.6f);
      if (p.kind == WILLOW || p.kind == COMET || p.kind == CHRYS) {
        if ((k + frame_no) % 2 == 0) continue;  // sparkly trails
        add_light(tx, ty, 255 * f * 0.7f, 170 * f * 0.6f, 60 * f * 0.3f);
      } else
        add_light(tx, ty, r * f * 0.5f, g * f * 0.5f, b * f * 0.5f);
    }
  }
  for (auto &s : S->sh)
    if (s.live && s.kind != COMET) add_light((int) s.x, (int) s.y, 200, 170, 120);
  // the lake: bright sky mirrored, shifted by ripples, dimmed and blued
  for (int y = LAKE; y < H; y++) {
    int d = y - LAKE, sy = LAKE - 3 - d * 3 / 2;
    if (sy < 0) break;
    int shift = (int) (sinf(y * 0.9f + frame_no * 0.12f) * (1 + d * 0.06f));
    const uint16_t *src = px + sy * W;
    uint16_t *out = px + y * W;
    for (int x = 0; x < W; x++) {
      int sx = x + shift;
      if (sx < 0 || sx >= W) continue;
      uint16_t c = src[sx];
      int r, g, b;
      unpack(c, r, g, b);
      if (r + g + b < 120) continue;
      if (((x + y + (frame_no >> 2)) & 3) == 0) continue;  // broken up by the ripples
      int r0, g0, b0;
      unpack(out[x], r0, g0, b0);
      out[x] = rgb(std::min(255, r0 + r / 2), std::min(255, g0 + g / 2), std::min(255, b0 + b * 3 / 5));
    }
  }
  // the barge, lit by each launch
  rect(BARGE_X - 8, LAKE + 4, 17, 2, rgb(30, 26, 24));
}
}  // namespace fw
}  // namespace diorama
