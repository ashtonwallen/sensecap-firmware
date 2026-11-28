// Dandelion field: a meadow from the side. Rosettes send up buds that open yellow in the day and
// shut at night, close again to ripen, then open as seed clocks. Gusts pull the seeds off; they
// drift on the wind, settle, and some take root, so over hours the patches creep downwind. The
// wind wanders in strength and direction. Now and then someone mows a strip and it starts over
// from the rosettes. Tap: blow on that spot.
#pragma once

namespace diorama {
namespace dandy {
static const int NP = 150, NS = 220, NROW = 4;
static const int ROW_Y[NROW] = {112, 123, 137, 154};
static const float ROW_S[NROW] = {0.5f, 0.65f, 0.82f, 1.0f};

enum { EMPTY, ROSETTE, BUD, FLOWER, RIPEN, CLOCK, BARE };
struct Plant { float x; int16_t t, len; uint8_t row, stage, seeds, cut; int8_t dy, top; };
struct Seed { float x, y, vx, vy; uint8_t row, live; };
struct State {
  Plant p[NP];
  Seed sd[NS];
  float wind, wind_goal, gust; int gust_t, mow_t, mow_row; float mow_x; int dark_was;
};
inline State *S = nullptr;
inline uint16_t *bg_day = nullptr, *bg_night = nullptr;

inline bool dark_now() {
  float lh = local_hours(), r, s;
  sun_times(r, s);
  return lh < r - 0.2f || lh > s + 0.3f;
}

inline void build_bg(uint16_t *bg, bool dark) {
  uint32_t seed = 2024;
  auto R = [&]() { seed = seed * 1103515245u + 12345u; return seed >> 16; };
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint16_t c = dark ? mix(rgb(6, 10, 28), rgb(24, 32, 60), y / 100.0f) : mix(rgb(100, 160, 226), rgb(206, 228, 240), y / 100.0f);
      if (dark && (R() & 255) == 0 && y < 90) c = rgb(210, 210, 230);
      float trees = 96 + 5 * sinf(x * 0.07f) + 3 * sinf(x * 0.21f + 1);
      if (y > trees) c = dark ? rgb(8, 16, 14) : (((x + y) % 3) ? rgb(54, 96, 60) : rgb(44, 82, 52));
      if (y > 106) {  // the meadow, lighter toward the front
        float t = (y - 106) / 54.0f;
        c = dark ? mix(rgb(10, 22, 16), rgb(16, 32, 20), t) : mix(rgb(96, 150, 70), rgb(70, 130, 50), t);
        uint32_t r = R();
        if (r % 4 == 0) c = mix(c, dark ? rgb(4, 10, 6) : rgb(40, 90, 30), 0.5f);
        if (r % 9 == 0) c = mix(c, dark ? rgb(30, 50, 30) : rgb(150, 196, 100), 0.5f);
      }
      bg[y * W + x] = c;
    }
  if (dark) {
    for (int j = -3; j <= 3; j++)
      for (int i = -3; i <= 3; i++)
        if (i * i + j * j <= 9) bg[(18 + j) * W + 128 + i] = rgb(236, 234, 214);
  } else {
    for (int j = -5; j <= 5; j++)
      for (int i = -5; i <= 5; i++)
        if (i * i + j * j <= 25) bg[(16 + j) * W + 24 + i] = rgb(255, 246, 200);
  }
}

inline float head_y(const Plant &p) { return ROW_Y[p.row] + p.dy - p.len * ROW_S[p.row] * 1.4f - 2 - ROW_S[p.row] * 2; }

inline void plant_at(Plant &p, float x, int row, int stage) {
  p = {x, (int16_t) (rnd() % 400), (int16_t) 0, (uint8_t) row, (uint8_t) stage, 0, 0, (int8_t) (rnd() % 7 - 3), (int8_t) (8 + rnd() % 8)};
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    bg_day = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    bg_night = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    build_bg(bg_day, false), build_bg(bg_night, true);
  }
  memset(S, 0, sizeof(State));
  // a couple of patches to start from
  for (int k = 0; k < 6; k++) {
    float cx = 12 + k * 26 + frange(-6, 6);
    int row = rnd() % NROW;
    for (int i = 0; i < 7; i++)
      for (auto &p : S->p)
        if (p.stage == EMPTY) {
          plant_at(p, std::clamp(cx + frange(-14, 14), 2.0f, W - 3.0f), (row + (i % 3 == 0)) % NROW, 1 + rnd() % 5);
          if (p.stage >= BUD) p.len = 6 + rnd() % 6;
          if (p.stage == CLOCK) p.seeds = 30;
          break;
        }
  }
  S->wind = 0.2f, S->wind_goal = 0.3f, S->mow_t = 6000 + rnd() % 12000, S->dark_was = dark_now();
}

inline void launch(Plant &p, float x0, float y0, float vx, float vy) {
  for (auto &s : S->sd)
    if (!s.live) {
      float sc = ROW_S[p.row];
      s = {p.x + frange(-2, 2) * sc, head_y(p) + frange(-2, 2) * sc, vx + frange(-0.1f, 0.1f), vy + frange(-0.06f, 0.03f), p.row, 1};
      (void) x0, (void) y0;
      p.seeds--;
      return;
    }
}

inline void tap(int x, int y) {
  for (auto &p : S->p) {
    if (p.stage != CLOCK || !p.seeds) continue;
    float hx = p.x, hy = head_y(p);
    float dx = hx - x, dy = hy - y, d = hypotf(dx, dy) + 0.5f;
    if (d > 18) continue;
    int n = std::min<int>(p.seeds, 10 + rnd() % 10);
    for (int k = 0; k < n; k++) launch(p, x, y, dx / d * 0.8f + frange(-0.3f, 0.3f), dy / d * 0.6f - 0.2f);
  }
}

inline void step() {
  bool dark = dark_now();
  S->dark_was = dark;
  // the wind: wanders in strength and direction, gusts now and then
  if (rnd() % 1500 == 0) S->wind_goal = frange(-0.6f, 0.9f);  // mostly from the left
  S->wind += (S->wind_goal - S->wind) * 0.001f;
  if (S->gust_t > 0) S->gust_t--, S->gust = std::max(0.0f, S->gust - 0.004f);
  else if (rnd() % 500 == 0) S->gust_t = 120 + rnd() % 160, S->gust = frange(0.3f, 0.9f);
  float w = S->wind + S->gust * (S->wind >= 0 ? 1 : -1);
  // plants grow through their stages; flowers shut at night
  for (auto &p : S->p) {
    if (p.stage == EMPTY) continue;
    p.t++;
    switch (p.stage) {
      case ROSETTE:
        if (p.t > 1800 + (int) (rnd() % 400) && !p.cut && rnd() % 600 == 0) p.stage = BUD, p.t = 0, p.len = 2;
        if (p.cut && p.t > 3000) p.cut = 0;
        break;
      case BUD:
        if (p.t % 60 == 0 && p.len < p.top) p.len++;
        if (p.t > 900 && !dark) p.stage = FLOWER, p.t = 0;
        break;
      case FLOWER:
        if (p.t > 4000) p.stage = RIPEN, p.t = 0;
        break;
      case RIPEN:
        if (p.t % 80 == 0 && p.len < p.top + 4) p.len++;  // the stalk keeps growing while the seeds ripen
        if (p.t > 2400) p.stage = CLOCK, p.t = 0, p.seeds = 26 + rnd() % 10;
        break;
      case CLOCK: {
        float pull = fabsf(w) - 0.25f;
        if (pull > 0 && p.seeds && rnd() % (int) (40 / pull + 1) == 0) launch(p, 0, 0, w * 0.6f, -0.04f - pull * 0.08f);
        else if (p.seeds && rnd() % 500 == 0) launch(p, 0, 0, w * 0.6f, -0.03f);
        if (!p.seeds || p.t > 9000) p.stage = BARE, p.t = 0;
        break;
      }
      case BARE:
        if (p.t > 1200) p.stage = ROSETTE, p.t = 0, p.len = 0;
        break;
    }
  }
  if (fabsf(w) > 0.3f && rnd() % 700 == 0)  // a seed from the next field over
    for (auto &sd : S->sd)
      if (!sd.live) {
        sd = {w > 0 ? -4.0f : W + 4.0f, frange(60, 110), w * 0.6f, 0, (uint8_t) (rnd() % NROW), 1};
        break;
      }
  // seeds drift and settle; some take root where there is room
  for (auto &s : S->sd) {
    if (!s.live) continue;
    float sc = ROW_S[s.row];
    s.vx += (w * 0.7f - s.vx) * 0.02f + frange(-0.02f, 0.02f);
    s.vy += (0.07f * sc - s.vy) * 0.02f + frange(-0.02f, 0.02f) - (S->gust > 0.3f ? 0.002f : 0);
    s.x += s.vx * sc, s.y += s.vy;
    if (s.x < -6 || s.x > W + 6 || s.y < -10) s.live = 0;
    else if (s.y >= ROW_Y[s.row]) {
      s.live = 0;
      if (rnd() % 3 == 0) {
        bool room = true;
        for (auto &p : S->p)
          if (p.stage != EMPTY && p.row == s.row && fabsf(p.x - s.x) < 4) room = false;
        if (room)
          for (auto &p : S->p)
            if (p.stage == EMPTY) {
              plant_at(p, s.x, s.row, ROSETTE), p.t = 0;
              break;
            }
      }
    }
  }
  // old plants die off when it gets crowded, so the field keeps turning over
  if (rnd() % 200 == 0) {
    Plant &p = S->p[rnd() % NP];
    if (p.stage == ROSETTE && p.t > 20000) p.stage = EMPTY;
  }
  // the mower: one strip, left to right
  if (S->mow_t > 0) {
    if (!dark) S->mow_t--;
    if (S->mow_t == 0) S->mow_x = -10, S->mow_row = rnd() % NROW;
  } else {
    S->mow_x += 0.35f;
    for (auto &p : S->p)
      if (p.stage != EMPTY && p.row == S->mow_row && fabsf(p.x - S->mow_x - 6) < 3) {
        if (p.stage > ROSETTE) p.stage = ROSETTE, p.len = 0, p.t = 0, p.cut = 1, p.seeds = 0;
      }
    if (S->mow_x > W + 12) S->mow_t = 12000 + rnd() % 24000;
  }
}

inline void draw_plant(const Plant &p, bool dark, float w) {
  float sc = ROW_S[p.row];
  int x = (int) p.x, y = ROW_Y[p.row] + p.dy;
  uint16_t leaf = dark ? rgb(20, 44, 26) : rgb(50, 120, 40), leaf2 = dark ? rgb(14, 34, 20) : rgb(36, 96, 30);
  int lw = (int) (2 + 3 * sc);
  for (int i = 1; i <= lw; i++) {  // jagged leaves either side
    int up = (i % 2) + (i < lw / 2);
    put(x - i, y - up, leaf), put(x + i, y - up, leaf2), put(x - i, y, leaf2), put(x + i, y, leaf);
  }
  if (p.stage == ROSETTE || p.stage == EMPTY) return;
  int len = (int) (p.len * sc * 1.4f);
  float bend = w * 0.35f + sinf(frame_no * 0.04f + p.x) * 0.15f * fabsf(w);
  uint16_t stalk = dark ? rgb(30, 60, 30) : rgb(110, 160, 70);
  int hx = x, hy = y - len;
  for (int k = 1; k <= len; k++) {
    float f = k / (float) len;
    hx = x + (int) (bend * f * f * len * 0.25f), hy = y - k;
    put(hx, hy, stalk);
  }
  int r = (int) (1 + 2 * sc);
  switch (p.stage) {
    case BUD:
    case RIPEN:  // closed: green, a tuft of yellow (or brown) at the tip
      put(hx, hy - 1, leaf), put(hx, hy - 2, leaf), put(hx - 1, hy - 1, leaf2), put(hx + 1, hy - 1, leaf2);
      put(hx, hy - 3, p.stage == BUD ? (dark ? rgb(120, 110, 30) : rgb(250, 220, 40)) : (dark ? rgb(70, 60, 40) : rgb(170, 150, 110)));
      break;
    case FLOWER:
      if (dark) {  // shut for the night
        put(hx, hy - 1, leaf), put(hx, hy - 2, rgb(120, 110, 40)), put(hx - 1, hy - 1, leaf2), put(hx + 1, hy - 1, leaf2);
      } else
        for (int j = -r; j <= r; j++)
          for (int i = -r - 1; i <= r + 1; i++)
            if (i * i + j * j * 1.6f <= (r + 0.6f) * (r + 0.6f)) put(hx + i, hy - r + j, (i * i + j * j < 2) ? rgb(240, 170, 20) : rgb(255, 222, 40));
      break;
    case CLOCK: {  // a ball of seeds; the gaps show how many have gone
      int rr = r + 2;
      for (int k = 0; k < 36; k++) {
        if ((k * 7) % 36 >= p.seeds) continue;
        float a = k * 0.1745f;
        int sx = hx + (int) roundf(cosf(a) * rr), sy = hy - rr + (int) roundf(sinf(a) * rr);
        put(sx, sy, dark ? rgb(150, 156, 170) : rgb(250, 250, 250));
        if (rr > 2 && k % 2) put(hx + (int) roundf(cosf(a) * (rr - 1)), hy - rr + (int) roundf(sinf(a) * (rr - 1)), dark ? rgb(110, 116, 130) : rgb(226, 226, 220));
      }
      put(hx, hy - rr, dark ? rgb(90, 80, 60) : rgb(160, 140, 100));
      break;
    }
    case BARE:
      put(hx, hy - 1, dark ? rgb(70, 60, 40) : rgb(170, 150, 110));
      break;
  }
}

inline void draw() {
  bool dark = S->dark_was;
  memcpy(px, dark ? bg_night : bg_day, W * H * 2);
  float w = S->wind + S->gust * (S->wind >= 0 ? 1 : -1);
  for (int row = 0; row < NROW; row++) {
    for (auto &p : S->p)
      if (p.stage != EMPTY && p.row == row) draw_plant(p, dark, w);
    for (auto &s : S->sd)  // seeds drifting at this depth: a dot under a little parachute
      if (s.live && s.row == row) {
        int x = (int) s.x, y = (int) s.y;
        uint16_t c = dark ? rgb(160, 166, 180) : rgb(255, 255, 255);
        put(x, y, dark ? rgb(80, 70, 50) : rgb(120, 100, 70));
        put(x, y - 1, c);
        if (row > 0) put(x - 1, y - 2, c), put(x + 1, y - 2, c);
      }
    if (S->mow_t == 0 && S->mow_row == row) {  // someone pushing a mower
      float sc = ROW_S[row];
      int x = (int) S->mow_x, y = ROW_Y[row], h = (int) (12 * sc);
      rect(x + 3, y - (int) (3 * sc), (int) (6 * sc) + 1, (int) (3 * sc), rgb(200, 40, 30));
      for (int k = 0; k < h; k++) put(x - 1, y - (int) (3 * sc) - k, k < h / 2 ? rgb(40, 50, 90) : rgb(230, 230, 220));
      put(x - 1, y - (int) (3 * sc) - h, rgb(230, 190, 150));
      for (int k = 0; k < 4; k++) put(x + k, y - (int) (5 * sc) - k / 2, rgb(60, 60, 60));
      for (int k = 0; k < 6; k++) put(x - 2 - k * 3, y + 1, dark ? rgb(30, 50, 30) : rgb(150, 200, 110));  // the cut stripe
    }
  }
}
}  // namespace dandy
}  // namespace diorama
