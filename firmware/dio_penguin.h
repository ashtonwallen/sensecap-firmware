// Penguin huddle: emperor penguins on sea ice in a blizzard, seen from above.
// Each bird warms when sheltered and chills when exposed on the windward side; cold birds walk
// round to the lee of the huddle and press in, so the huddle churns and creeps downwind.
// The wind comes and goes; in a calm the huddle loosens and a few waddle off. Tap: a gust from there.
#pragma once

namespace diorama {
namespace penguin {
static const int NP = 44, NCHICK = 6, NSNOW = 220;
struct Bird { float x, y, vx, vy, temp; int16_t wander, chick; float wx, wy; int8_t face; };
struct Flake { float x, y, s; };
inline Bird bird[NP];
inline Flake snow[NSNOW];
inline uint16_t *bg = nullptr;
inline float wind = 0.6f, wind_a = 0, wind_goal_a = 0, gust = 0, gust_a = 0;
inline int gust_t = 0, calm_t = 0, turn_t = 0;
inline uint8_t order[NP];

inline void build_bg() {
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      // sastrugi: wind-carved ridges running across the ice
      float r = sinf(x * 0.11f + y * 0.035f + sinf(y * 0.07f) * 2.2f) + 0.5f * sinf(x * 0.31f - y * 0.09f);
      uint16_t c = r > 1.05f ? rgb(234, 240, 250) : (r > 0.2f ? rgb(208, 220, 236) : rgb(192, 206, 226));
      if ((rnd() & 63) == 0) c = rgb(178, 194, 216);
      bg[y * W + x] = c;
    }
}

inline void init() {
  if (!bg) build_bg();
  for (int i = 0; i < NP; i++) {
    Bird &b = bird[i];
    float a = frand() * 6.2832f, r = sqrtf(frand()) * 16;
    b = {80 + cosf(a) * r, 84 + sinf(a) * r, 0, 0, frange(0.4f, 0.9f), 0, -1, 0, 0, (int8_t) (rnd() % 2)};
  }
  for (int k = 0; k < NCHICK; k++) bird[rnd() % NP].chick = 1;  // a few have a chick on their feet
  for (auto &f : snow) f = {frange(0, W), frange(0, H), frange(0.6f, 1.4f)};
  wind = 0.6f, wind_a = wind_goal_a = 0, gust = 0, gust_t = calm_t = 0, turn_t = 3000;
}

inline void tap(int x, int y) {
  float cx = 0, cy = 0;
  for (auto &b : bird) cx += b.x, cy += b.y;
  cx /= NP, cy /= NP;
  gust_a = atan2f(cy - y, cx - x), gust = 1.0f, gust_t = 160;  // blowing from the tap toward the huddle
}

inline void step() {
  // the weather: a slowly turning wind, calm spells, gusts
  float t = frame_no * 0.001f;
  float base = 0.55f + 0.25f * sinf(t * 0.7f) + 0.15f * sinf(t * 2.3f + 1);
  if (calm_t > 0) calm_t--, base *= 0.1f;
  else if (rnd() % 9000 == 0) calm_t = 1800 + rnd() % 2400;  // a calm of a couple of minutes
  if (gust_t > 0) gust_t--;
  else if (calm_t == 0 && rnd() % 700 == 0) gust_a = wind_a + frange(-0.3f, 0.3f), gust = 0.6f + frand() * 0.4f, gust_t = 60 + rnd() % 100;
  float g = gust_t > 0 ? gust * std::min(1.0f, gust_t / 30.0f) : 0;
  float cx = 0, cy = 0;
  int nh = 0;
  for (auto &b : bird)
    if (!b.wander) cx += b.x, cy += b.y, nh++;
  if (nh) cx /= nh, cy /= nh;
  else cx = cy = 80;
  if (--turn_t <= 0) {  // the wind backs round, mostly toward blowing the huddle back across the ice
    float home = atan2f(80 - cy, 80 - cx);
    wind_goal_a = home + frange(-0.9f, 0.9f), turn_t = 2400 + rnd() % 3600;
  }
  float da = atan2f(sinf(wind_goal_a - wind_a), cosf(wind_goal_a - wind_a));
  wind_a += da * 0.0008f;
  float wx = cosf(wind_a) * base + cosf(gust_a) * g, wy = sinf(wind_a) * base + sinf(gust_a) * g;
  wind = std::min(1.3f, sqrtf(wx * wx + wy * wy));
  float ux = wx / (wind + 1e-3f), uy = wy / (wind + 1e-3f);
  // the birds
  for (int i = 0; i < NP; i++) {
    Bird &b = bird[i];
    float sx = 0, sy = 0, shelter = 0;
    int nn = 0;
    for (int j = 0; j < NP; j++) {
      if (j == i) continue;
      float dx = b.x - bird[j].x, dy = (b.y - bird[j].y) * 1.4f, d2 = dx * dx + dy * dy;
      if (d2 > 100) continue;
      nn++;
      float d = sqrtf(d2) + 0.01f;
      float gap = (bird[j].wander || b.wander || wind < 0.25f) ? 7.5f : 5.4f;  // in a calm they loosen
      if (d < gap) sx += dx / d * (gap - d) * 0.08f, sy += dy / d * (gap - d) * 0.08f;
      if (-(dx * ux + dy * uy) > 1.5f) shelter += 1;  // a neighbour upwind takes the wind
    }
    float exposed = std::max(0.0f, 1 - shelter / 3.0f);
    b.temp += 0.0009f * std::min(nn, 6) - wind * (0.0006f + 0.0035f * exposed) - 0.0003f;
    b.temp = std::clamp(b.temp, 0.0f, 1.0f);
    float fx = sx, fy = sy, vmax = 0.12f;
    if (b.wander) {  // off for a walk in the calm
      b.wander--;
      float dx = b.wx - b.x, dy = b.wy - b.y, d = sqrtf(dx * dx + dy * dy) + 0.01f;
      if (d > 2) fx += dx / d * 0.02f, fy += dy / d * 0.02f;
      if (b.temp < 0.45f || wind > 0.5f) b.wander = 0;  // cold or windy: back to the others
    } else {
      if (wind < 0.25f && b.temp > 0.85f && rnd() % 1500 == 0) {
        float a = frand() * 6.2832f;
        b.wander = 600 + rnd() % 1200, b.wx = std::clamp(b.x + cosf(a) * 40, 12.0f, W - 12.0f),
        b.wy = std::clamp(b.y + sinf(a) * 40, 20.0f, H - 12.0f);
      }
      float cold = 1 - b.temp;
      // the cold walk round to the lee side and push in; the warm stand still
      float tx = cx + ux * 6, ty = cy + uy * 6, dx = tx - b.x, dy = ty - b.y, d = sqrtf(dx * dx + dy * dy) + 0.01f;
      float pull = (wind > 0.25f ? 0.012f : 0.003f) + 0.03f * cold * cold;
      fx += dx / d * pull, fy += dy / d * pull;
      if (exposed > 0.5f && wind > 0.3f) {  // on the windward face: sidle round, not through
        float side = (dx * -uy + dy * ux) > 0 ? 1.0f : -1.0f;
        fx += -uy * side * 0.02f * cold, fy += ux * side * 0.02f * cold;
      }
      if (b.temp > 0.97f) fx -= dx / d * 0.01f, fy -= dy / d * 0.01f;  // too hot inside: ease out
      vmax = 0.08f + 0.12f * cold;
    }
    fx += ux * wind * 0.004f, fy += uy * wind * 0.004f;  // pushed a touch downwind
    if (b.x < 10) fx += 0.02f;
    if (b.x > W - 10) fx -= 0.02f;
    if (b.y < 18) fy += 0.02f;
    if (b.y > H - 10) fy -= 0.02f;
    b.vx = (b.vx + fx) * 0.8f, b.vy = (b.vy + fy) * 0.8f;
    float v = sqrtf(b.vx * b.vx + b.vy * b.vy);
    if (v > vmax) b.vx *= vmax / v, b.vy *= vmax / v;
    if (v > 0.04f && fabsf(b.vx) > 0.03f) b.face = b.vx > 0;
  }
  for (auto &b : bird) b.x += b.vx, b.y += b.vy;
  // blowing snow
  int live = 40 + (int) (wind * 140);
  for (int k = 0; k < NSNOW; k++) {
    Flake &f = snow[k];
    f.x += wx * 2.6f * f.s + 0.3f * sinf(f.y * 0.2f + frame_no * 0.05f) * (k < live ? 1 : 0);
    f.y += wy * 2.6f * f.s + (wind < 0.25f ? 0.25f * f.s : 0);
    if (f.x < -2) f.x += W + 4;
    if (f.x > W + 2) f.x -= W + 4;
    if (f.y < -2) f.y += H + 4;
    if (f.y > H + 2) f.y -= H + 4;
  }
}

inline void draw_bird(const Bird &b) {
  // seen from above and a little in front: black back, white front, gold ear patch
  int x = (int) (b.x + 0.5f), y = (int) (b.y + 0.5f), f = b.face ? 1 : -1;
  uint16_t back = mix(rgb(24, 26, 34), rgb(126, 142, 166), (1 - b.temp) * 0.6f);  // frost on the cold
  uint16_t belly = rgb(242, 242, 234), belly2 = rgb(208, 212, 216), ear = rgb(252, 194, 54);
  put(x, y - 4, back), put(x + f, y - 4, back);
  put(x - f, y - 3, back), put(x, y - 3, back), put(x + f, y - 3, ear), put(x + 2 * f, y - 3, rgb(236, 128, 70));
  for (int r = -2; r <= 2; r++) {
    put(x - f, y + r, back), put(x, y + r, r < 0 ? belly : belly2), put(x + f, y + r, belly);
    if (r > -2 && r < 2) put(x - 2 * f, y + r, back);
  }
  put(x + 2 * f, y - 1, back), put(x + 2 * f, y, back);  // flipper
  if (b.chick >= 0) {  // a grey chick peeping out from the brood pouch
    put(x + f, y + 2, rgb(160, 162, 168)), put(x + 2 * f, y + 2, rgb(160, 162, 168));
    put(x + 2 * f, y + 1, rgb(236, 236, 236)), put(x + 3 * f, y + 1, rgb(30, 30, 34));
  }
}

inline void draw() {
  memcpy(px, bg, W * H * 2);
  // shadows and drift ripples under the huddle
  for (auto &b : bird) rect((int) b.x - 1, (int) b.y + 3, 3, 1, rgb(164, 180, 204));
  for (int i = 0; i < NP; i++) order[i] = i;
  for (int i = 1; i < NP; i++) {  // back to front
    uint8_t k = order[i];
    int j = i - 1;
    while (j >= 0 && bird[order[j]].y > bird[k].y) order[j + 1] = order[j], j--;
    order[j + 1] = k;
  }
  for (int i = 0; i < NP; i++) draw_bird(bird[order[i]]);
  int live = 40 + (int) (wind * 140);
  float cw = cosf(wind_a), sw = sinf(wind_a);
  for (int k = 0; k < live && k < NSNOW; k++) {
    int x = (int) snow[k].x, y = (int) snow[k].y;
    put(x, y, rgb(255, 255, 255));
    int len = (int) (wind * 3 * snow[k].s);  // streaks in the wind
    for (int q = 1; q <= len; q++) put(x - (int) (cw * q), y - (int) (sw * q), rgb(246, 250, 255));
  }
}
}  // namespace penguin
}  // namespace diorama
