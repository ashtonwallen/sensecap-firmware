// Cloud chamber: a dark tank of supersaturated vapour with a magnetic field through it. Each
// charged particle leaves a trail of droplets: alphas short, thick and straight; electrons thin,
// scattering and curling into spirals as they slow; muons long, thin and straight right across;
// now and then a V where something neutral decays, and rarely a shower. The trails spread and
// fade over a couple of seconds, and a fine drizzle falls through the lit layer.
// Tap: a small radioactive source there that sprays alpha tracks for a while.
#pragma once

namespace diorama {
namespace cloud {
static const int NTR = 28, NDROP = 40, X0 = 8, X1 = 152, Y0 = 16, Y1 = 152;
struct Tracer { float x, y, dx, dy, k, left, scatter; uint8_t width, bright, live, delta; };
struct State {
  Tracer tr[NTR];
  float drop[NDROP][2];
  float src_x, src_y; int src_t, next_mu, next_e, next_a, next_v, next_sh;
};
inline State *S = nullptr;
inline uint8_t *ink = nullptr;    // condensation density
inline uint16_t *bg = nullptr, *lut = nullptr;

inline void build() {
  ink = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  lut = (uint16_t *) heap_caps_malloc(256 * 2, MALLOC_CAP_SPIRAM);
  memset(ink, 0, W * H);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint16_t c;
      bool in = x >= X0 && x < X1 && y >= Y0 && y < Y1;
      if (in) {
        float layer = expf(-powf((y - 96) / 40.0f, 2));  // the lit vapour layer
        c = mix(rgb(4, 6, 12), rgb(26, 32, 46), layer * 0.6f);
        if (((x * 2654435761u) ^ (y * 40503u)) % 61 == 0) c = mix(c, rgb(60, 70, 90), 0.4f);
      } else {
        c = rgb(30, 32, 36);  // the tank's frame
        if (x == X0 - 1 || x == X1 || y == Y0 - 1 || y == Y1) c = rgb(110, 116, 126);
        if (y >= Y1 + 2) c = mix(rgb(40, 40, 44), rgb(20, 20, 22), (y - Y1) / 8.0f);
        if (y < Y0 - 1) c = mix(rgb(16, 16, 20), rgb(36, 38, 44), y / (float) Y0);
      }
      bg[y * W + x] = c;
    }
  for (int i = 0; i < 256; i++) {  // droplets catch the light: white with a cold tint
    float t = i / 255.0f;
    lut[i] = rgb(200 * t + 40 * t * t, 210 * t + 40 * t * t, 230 * t + 25 * t * t);
  }
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    build();
  }
  memset(S, 0, sizeof(State));
  memset(ink, 0, W * H);
  for (auto &d : S->drop) d[0] = frange(X0, X1), d[1] = frange(Y0, Y1);
  S->next_mu = 40, S->next_e = 10, S->next_a = 30, S->next_v = 600, S->next_sh = 4000;
}

inline Tracer *spawn(float x, float y, float a, float k, float len, float sc, int width, int bright) {
  for (auto &t : S->tr)
    if (!t.live) {
      t = {x, y, cosf(a), sinf(a), k, len, sc, (uint8_t) width, (uint8_t) bright, 1, 0};
      return &t;
    }
  return nullptr;
}
inline void edge_point(float &x, float &y, float &a) {
  int e = rnd() % 4;
  x = e == 0 ? X0 : (e == 1 ? X1 - 1 : frange(X0, X1)), y = e == 2 ? Y0 : (e == 3 ? Y1 - 1 : frange(Y0, Y1));
  a = atan2f(frange(Y0 + 30, Y1 - 30) - y, frange(X0 + 30, X1 - 30) - x) + frange(-0.5f, 0.5f);
}
inline void alpha(float x, float y) { spawn(x, y, frand() * 6.2832f, 0, frange(10, 18), 0.0f, 3, 255); }
inline void electron(float x, float y, float a, float len) {
  float k = (rnd() % 2 ? 1 : -1) * frange(0.02f, 0.06f);
  Tracer *t = spawn(x, y, a, k, len, 0.12f, 1, 170);
  if (t) t->delta = 1;  // curls tighter as it slows
}

inline void tap(int x, int y) {
  if (x < X0 + 2 || x >= X1 - 2 || y < Y0 + 2 || y >= Y1 - 2) return;
  S->src_x = x, S->src_y = y, S->src_t = 1200;
}

inline void deposit(int x, int y, int w, int b) {
  if (x < X0 || x >= X1 || y < Y0 || y >= Y1) return;
  for (int j = 0; j < w; j++)
    for (int i = 0; i < w; i++) {
      int xx = x + i - w / 2, yy = y + j - w / 2;
      if (xx < X0 || xx >= X1 || yy < Y0 || yy >= Y1) continue;
      uint8_t &p = ink[yy * W + xx];
      int v = (i == w / 2 && j == w / 2) ? b : b * 3 / 4;
      if (rnd() % 5 == 0) v = v * 2 / 3;  // droplets, not a ruled line
      p = std::max<int>(p, v);
    }
}

inline void step() {
  // the background rain of particles
  if (--S->next_mu <= 0) {  // cosmic muons: straight across, mostly from above
    float x = frange(X0, X1), a = 1.5708f + frange(-0.6f, 0.6f);
    Tracer *t = spawn(x, Y0, a, (rnd() % 2 ? 1 : -1) * 0.0008f, 400, 0.0f, 1, 150);
    if (t) t->delta = 2;
    S->next_mu = 30 + rnd() % 70;
  }
  if (--S->next_e <= 0) {
    float x, y, a;
    edge_point(x, y, a);
    if (rnd() % 2) x = frange(X0 + 10, X1 - 10), y = frange(Y0 + 10, Y1 - 10), a = frand() * 6.2832f;
    electron(x, y, a, frange(30, 140));
    S->next_e = 8 + rnd() % 30;
  }
  if (--S->next_a <= 0) {  // radon in the air
    alpha(frange(X0 + 8, X1 - 8), frange(Y0 + 8, Y1 - 8));
    S->next_a = 25 + rnd() % 60;
  }
  if (--S->next_v <= 0) {  // a V: something neutral decays into a pair bent opposite ways
    float x = frange(X0 + 30, X1 - 30), y = frange(Y0 + 30, Y1 - 50), a = 1.5708f + frange(-0.4f, 0.4f), o = frange(0.2f, 0.4f);
    spawn(x, y, a - o, 0.01f, frange(50, 90), 0.01f, 1, 190);
    spawn(x, y, a + o, -0.01f, frange(50, 90), 0.01f, 1, 190);
    S->next_v = 500 + rnd() % 900;
  }
  if (--S->next_sh <= 0) {  // a shower: a spray of tracks from one point up top
    float x = frange(X0 + 30, X1 - 30);
    for (int k = 0; k < 10; k++) {
      Tracer *t = spawn(x + frange(-3, 3), Y0, 1.5708f + frange(-0.35f, 0.35f), (rnd() % 2 ? 1 : -1) * frange(0.002f, 0.02f), frange(60, 140), 0.03f, 1, 200);
      if (t && k % 3 == 0) t->delta = 1;
    }
    S->next_sh = 3000 + rnd() % 4000;
  }
  if (S->src_t > 0) {
    S->src_t--;
    if (rnd() % 12 == 0) {
      float a = frand() * 6.2832f;
      spawn(S->src_x + cosf(a) * 2, S->src_y + sinf(a) * 2, a, 0, frange(12, 22), 0, 3, 255);
    }
  }
  // tracers lay down droplets a few pixels a frame, so each track draws itself
  for (auto &t : S->tr) {
    if (!t.live) continue;
    int steps = t.width == 3 ? 4 : (t.delta == 2 ? 24 : 6);
    for (int s = 0; s < steps && t.live; s++) {
      if (t.delta != 2 || rnd() % 3) deposit((int) t.x, (int) t.y, t.width, t.bright);
      float k = t.k * (t.delta == 1 ? (1 + 30.0f / (t.left + 6)) : 1);
      float nx = t.dx - t.dy * k, ny = t.dy + t.dx * k;
      if (t.scatter > 0) {
        float a = frange(-t.scatter, t.scatter);
        float c = cosf(a), sn = sinf(a);
        float rx = nx * c - ny * sn;
        ny = nx * sn + ny * c, nx = rx;
      }
      float n = sqrtf(nx * nx + ny * ny);
      t.dx = nx / n, t.dy = ny / n;
      t.x += t.dx, t.y += t.dy;
      if (t.delta == 2 && rnd() % 900 == 0) electron(t.x, t.y, atan2f(t.dy, t.dx) + frange(-1.4f, 1.4f), frange(8, 20));  // a knock-on
      if (--t.left <= 0 || t.x < X0 - 1 || t.x > X1 || t.y < Y0 - 1 || t.y > Y1) t.live = 0;
    }
  }
  // trails spread a little and fade; four rows in five rest each frame so not everything changes
  int band = frame_no % 2;
  for (int y = Y0 + band; y < Y1; y += 2) {
    uint8_t *row = ink + y * W;
    for (int x = X0; x < X1; x++) {
      int v = row[x];
      if (!v) continue;
      if (v > 20 && x + 1 < X1 && (frame_no + x + y) % 7 == 0) {  // spread into the neighbours
        uint8_t &r = row[x + (rnd() % 2 ? 1 : -1)];
        r = std::max<int>(r, v / 2);
        if (y + 1 < Y1 && rnd() % 2) ink[(y + 1) * W + x] = std::max<int>(ink[(y + 1) * W + x], v / 3);  // and sink
      }
      v -= v > 120 ? 9 : (v > 40 ? 5 : 3);
      row[x] = v < 0 ? 0 : v;
    }
  }
  for (auto &d : S->drop) {  // drizzle
    d[1] += 0.25f;
    if (d[1] >= Y1) d[0] = frange(X0, X1), d[1] = Y0;
  }
}

inline void draw() {
  memcpy(px, bg, W * H * 2);
  for (int y = Y0; y < Y1; y++) {
    const uint8_t *row = ink + y * W;
    uint16_t *out = px + y * W;
    for (int x = X0; x < X1; x++)
      if (row[x]) {
        int r, g, b, r2, g2, b2;
        unpack(out[x], r, g, b);
        unpack(lut[row[x]], r2, g2, b2);
        out[x] = rgb(std::min(255, r + r2), std::min(255, g + g2), std::min(255, b + b2));
      }
  }
  for (auto &d : S->drop) {
    float layer = expf(-powf((d[1] - 96) / 40.0f, 2));
    if (layer > 0.2f) add_light((int) d[0], (int) d[1], 20 * layer, 22 * layer, 28 * layer);
  }
  if (S->src_t > 0) {  // the source on its little stand
    int x = (int) S->src_x, y = (int) S->src_y;
    rect(x - 1, y - 1, 3, 3, rgb(150, 150, 160)), put(x, y, rgb(220, 200, 120));
  }
}
}  // namespace cloud
}  // namespace diorama
