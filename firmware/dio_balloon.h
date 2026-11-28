// Hot-air balloons: a launch field in farm country. Crews lay out the envelopes, blow them up
// cold with a fan, then fire the burners until they stand and lift. Up there the wind blows
// different ways at different heights, so each pilot climbs or sinks to find the layer that
// carries them toward a field, lands, and the chase truck drives out to pack them up. Most go
// up just after sunrise, a few in the evening (real clock); after dark there is a night glow, a
// line of tethered balloons lit by their burners. Tap: a burner blast on the nearest balloon.
#pragma once

namespace diorama {
namespace balloon {
static const int NB = 7, GROUND = 140, ROAD = 150, FIELD_X0 = 14;
enum { PARKED, LAYOUT, COLD, HEAT, FLY, LAND, DOWN, PACK, GLOW };
struct Balloon {
  float x, y, vy, heat, s, tx;  // s: size (and depth)
  int16_t t, burn; uint8_t state, pat, ngore; uint16_t c1, c2, c3;
  float truck_x; uint8_t truck;  // chase truck on the road
};
struct State { Balloon b[NB]; int dark_was, sky_key; float wind_phase; };
inline State *S = nullptr;
inline uint16_t *bg = nullptr;

inline float lh_now() { return local_hours(); }
inline int sky_mode() {  // 0 night, 1 dawn/dusk, 2 day
  float lh = lh_now(), r, s;
  sun_times(r, s);
  if (lh < r - 0.6f || lh > s + 0.6f) return 0;
  if (fabsf(lh - r) < 0.8f || fabsf(lh - s) < 0.8f) return 1;
  return 2;
}
inline float wind_at(float y) {  // three layers, each its own way, slowly changing through the day
  float p = S->wind_phase;
  if (y > 112) return 0.06f * sinf(p) + 0.035f;
  if (y > 72) return -0.07f * cosf(p * 0.7f) - 0.015f;
  return 0.09f * sinf(p * 1.3f + 2);
}

inline void build_bg(int mode) {
  uint32_t seed = 555;
  auto R = [&]() { seed = seed * 1103515245u + 12345u; return seed >> 16; };
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint16_t c;
      float t = std::min(1.0f, y / 110.0f);
      if (mode == 0) c = mix(rgb(4, 8, 24), rgb(24, 30, 60), t);
      else if (mode == 1) c = t < 0.5f ? mix(rgb(70, 90, 150), rgb(230, 150, 140), t * 2) : mix(rgb(230, 150, 140), rgb(250, 210, 140), (t - 0.5f) * 2);
      else c = mix(rgb(90, 150, 220), rgb(200, 226, 240), t);
      if (mode == 0 && (R() & 255) == 0 && y < 100) c = rgb(210, 210, 230);
      // far hills, then the patchwork of fields
      float hill = 112 + 6 * sinf(x * 0.03f + 1) + 3 * sinf(x * 0.09f);
      if (y > hill) c = mode == 0 ? rgb(12, 18, 26) : (mode == 1 ? rgb(90, 90, 110) : rgb(110, 140, 150));
      if (y > 120) {
        int fx = (x + (y - 120) * 2) / 26, fy = (y - 120) / 7;
        static const uint16_t F[] = {0x6D07, 0x8D26, 0xAD69, 0x5C86, 0x9CE8, 0x7546};
        c = F[(fx * 7 + fy * 3) % 6];
        if (((x + (y - 120) * 2) % 26) == 0) c = rgb(60, 90, 50);  // hedgerows
        if (mode == 0) c = mix(c, rgb(8, 12, 20), 0.75f);
        else if (mode == 1) c = mix(c, rgb(120, 80, 90), 0.25f);
      }
      if (y >= ROAD && y < ROAD + 3) c = mode == 0 ? rgb(20, 20, 24) : rgb(90, 86, 80);
      if (y >= GROUND - 2 && y < ROAD && x >= FIELD_X0 - 4 && x < 150) c = mode == 0 ? rgb(16, 26, 18) : (mode == 1 ? rgb(90, 120, 70) : rgb(110, 160, 80));  // the launch field
      if (y > ROAD + 3) c = mode == 0 ? rgb(10, 16, 12) : rgb(80, 120, 60);
      bg[y * W + x] = c;
    }
  for (int k = 0; k < 18; k++) {  // trees along the far hedges
    int x = R() % W, y = 122 + R() % 14;
    uint16_t c = mode == 0 ? rgb(6, 10, 10) : rgb(40, 76, 44);
    for (int j = -3; j <= 0; j++)
      for (int i = -2; i <= 2; i++)
        if (i * i + j * j < 6) bg[(y + j) * W + x + i] = c;
  }
}

inline void colours(Balloon &b) {
  const uint16_t P[] = {rgb(230, 40, 40), rgb(250, 200, 40), rgb(40, 110, 220), rgb(250, 250, 250), rgb(40, 170, 90),
                        rgb(240, 120, 30), rgb(150, 60, 170), rgb(20, 30, 60), rgb(240, 120, 170)};
  b.c1 = P[rnd() % 9];
  do b.c2 = P[rnd() % 9];
  while (b.c2 == b.c1);
  b.c3 = P[rnd() % 9], b.pat = rnd() % 4, b.ngore = 6 + 2 * (rnd() % 3);
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  }
  memset(S, 0, sizeof(State));
  S->sky_key = -1, S->wind_phase = frand() * 6.28f;
  for (int i = 0; i < NB; i++) {
    Balloon &b = S->b[i];
    colours(b);
    b.s = frange(0.7f, 1.0f), b.x = FIELD_X0 + 8 + i * 18, b.y = GROUND, b.state = PARKED, b.t = rnd() % 400, b.truck_x = b.x;
  }
  // part way through a morning: a couple already up
  float lh = lh_now(), r, s;
  sun_times(r, s);
  if (lh > r && lh < r + 3)
    for (int i = 0; i < 3; i++) S->b[i].state = FLY, S->b[i].y = frange(60, 110), S->b[i].x = frange(20, 140), S->b[i].heat = 0.6f, S->b[i].tx = frange(10, 150), S->b[i].truck = 0;
}

inline void tap(int x, int y) {
  Balloon *best = nullptr;
  float bd = 1e9f;
  for (auto &b : S->b)
    if (b.state == FLY || b.state == HEAT || b.state == GLOW || b.state == LAND) {
      float d = hypotf(b.x - x, b.y - 12 * b.s - y);
      if (d < bd) bd = d, best = &b;
    }
  if (best) {
    best->burn = 60;
    if (best->state == FLY || best->state == LAND) best->state = FLY, best->vy -= 0.15f, best->t = 300;
  }
}

inline void step() {
  int sm = sky_mode();
  if (sm != S->sky_key) S->sky_key = sm, build_bg(sm);
  S->wind_phase += 0.00004f;
  float lh = lh_now(), r, s;
  sun_times(r, s);
  bool morning = lh > r - 0.3f && lh < r + 2.5f, evening = lh > s - 2.5f && lh < s - 0.6f;
  bool glow = lh > s + 0.4f && lh < 23;
  for (int i = 0; i < NB; i++) {
    Balloon &b = S->b[i];
    if (b.burn > 0) b.burn--;
    switch (b.state) {
      case PARKED:  // waiting at the field: lay out when it is time, or stand up for the night glow
        b.x += (FIELD_X0 + 8 + i * 18 - b.x) * 0.02f;
        if (glow && i < 5) b.state = GLOW, b.heat = 0, b.y = GROUND;
        else if (--b.t <= 0) {
          b.t = 300 + rnd() % 900;
          int chance = morning ? 2 : (evening ? 8 : (sm == 2 ? 40 : 0));
          if (chance && rnd() % chance == 0) colours(b), b.state = LAYOUT, b.t = 200, b.heat = 0;
        }
        break;
      case LAYOUT:
        if (--b.t <= 0) b.state = COLD, b.t = 300;
        break;
      case COLD:  // the fan: it fills out on its side
        b.heat = std::min(0.4f, b.heat + 0.0015f);
        if (--b.t <= 0) b.state = HEAT, b.t = 0;
        break;
      case HEAT:  // burners: it stands up, then lifts
        if (rnd() % 30 == 0) b.burn = 20 + rnd() % 20;
        if (b.burn) b.heat += 0.004f;
        if (b.heat > 1.05f) b.state = FLY, b.vy = -0.1f, b.tx = frange(20, 140), b.truck = 0, b.t = 4000 + rnd() % 5000, b.truck_x = b.x;
        break;
      case FLY: {
        // the pilot picks the height whose wind goes toward the field he wants
        float best_y = b.y, bd = 1e9f;
        for (float y = 40; y < 128; y += 8) {
          float w = wind_at(y), d = fabsf(b.tx - (b.x + w * 1500));
          if (d < bd) bd = d, best_y = y;
        }
        if (--b.t <= 0 || (fabsf(b.tx - b.x) < 6 && b.t < 1500)) b.state = LAND;
        if (b.y > best_y + 3 || b.burn) {
          if (rnd() % 25 == 0 && !b.burn) b.burn = 15 + rnd() % 25;
        }
        float lift = (b.burn ? 0.012f : -0.004f) + (b.y < 36 ? 0.01f : 0);
        b.vy = std::clamp(b.vy - lift, -0.35f, 0.35f) * 0.98f;
        b.y += b.vy, b.x += wind_at(b.y);
        if (b.y > GROUND - 2) b.y = GROUND - 2, b.vy = -0.05f;
        if (b.x < 12 || b.x > W - 12) b.state = LAND;  // running out of room: put down
        break;
      }
      case LAND:  // let it cool and come down in the nearest field
        b.vy = std::min(0.25f, b.vy + 0.002f);
        if (b.burn == 0 && b.vy > 0.2f && rnd() % 40 == 0) b.burn = 8;  // a touch to soften it
        if (b.burn) b.vy -= 0.01f;
        b.y += b.vy, b.x += wind_at(b.y);
        if (b.y >= GROUND + 2 - (b.x > FIELD_X0 && b.x < 150 ? 2 : 0)) b.y = GROUND, b.state = DOWN, b.t = 300, b.x = std::clamp(b.x, 8.0f, W - 8.0f);
        break;
      case DOWN:  // deflating on the grass
        b.heat = std::max(0.0f, b.heat - 0.004f);
        if (--b.t <= 0 && b.truck == 2) b.state = PACK, b.t = 300;
        break;
      case PACK:
        if (--b.t <= 0) b.state = PARKED, b.truck = 3, b.t = 600 + rnd() % 2000;
        break;
      case GLOW:  // night glow: standing on the field, burners in turn
        b.heat = std::min(1.0f, b.heat + 0.004f);
        if (rnd() % 120 == 0) b.burn = 20 + rnd() % 40;
        if (!glow) b.state = DOWN, b.t = 200, b.truck = 2;
        break;
    }
    // chase truck: out along the road to the balloon, then home
    if ((b.state == FLY || b.state == LAND || b.state == DOWN || b.state == PACK) && b.truck < 2) {
      b.truck = 1;
      float goal = std::clamp(b.x, 4.0f, W - 4.0f), d = goal - b.truck_x;
      b.truck_x += std::clamp(d, -0.6f, 0.6f);
      if (b.state == DOWN && fabsf(d) < 1) b.truck = 2;
    } else if (b.truck == 3) {
      float d = FIELD_X0 + 8 + i * 18 - b.truck_x;
      b.truck_x += std::clamp(d, -0.6f, 0.6f);
      if (fabsf(d) < 1) b.truck = 0;
      b.x = b.truck_x;  // the packed envelope rides home in it
    }
  }
}

inline uint16_t gore_col(const Balloon &b, float u, float v) {  // u -1..1 across, v 0..1 top to bottom
  int g = (int) ((u + 1) * 0.5f * b.ngore);
  switch (b.pat) {
    case 0: return g % 2 ? b.c1 : b.c2;                                  // gores
    case 1: return v < 0.3f ? b.c1 : (v < 0.55f ? b.c2 : (v < 0.75f ? b.c3 : b.c1));  // bands
    case 2: return ((int) (v * 8 + fabsf(u) * 3) % 2) ? b.c1 : b.c2;  // chevrons
    default: return ((g + (int) (v * 7)) % 2) ? b.c1 : b.c3;          // checks
  }
}

inline void draw_balloon(const Balloon &b, int sm) {
  float R = 11 * b.s;
  int cx = (int) b.x, base = (int) b.y;
  bool lit_inside = b.burn > 0;
  if (b.state == LAYOUT || b.state == COLD || b.state == DOWN || b.state == PACK || b.state == PARKED) {
    if (b.state == PARKED && b.truck == 3) return;
    if (b.state == PARKED) {  // basket on a trailer
      rect(cx - 2, base - 2, 4, 3, sm ? rgb(130, 90, 50) : rgb(40, 30, 20));
      return;
    }
    // lying on the grass, crown downwind, fattening as the fan blows
    float hgt = (b.state == LAYOUT ? 0.5f : 1 + b.heat * 10) * b.s * (b.state == PACK ? b.t / 300.0f : 1);
    int len = (int) (R * 2.6f);
    for (int i = 0; i < len; i++) {
      float t = i / (float) len, h = hgt * sinf(3.1416f * std::min(1.0f, t * 1.4f));
      for (int j = 0; j <= (int) h; j++) {
        uint16_t c = gore_col(b, (j / (h + 0.01f)) * 2 - 1, 1 - t);
        if (sm == 0) c = mix(c, rgb(10, 12, 20), 0.7f);
        put(cx - 4 + i, base - j, c);
      }
    }
    rect(cx - 7, base - 2, 3, 3, rgb(120, 84, 48));  // the basket on its side
    if (b.state == COLD) rect(cx - 10, base - 2, 2, 2, rgb(60, 60, 60));  // the fan
    return;
  }
  // upright: a teardrop with a throat, then the basket below
  float stand = b.state == HEAT ? std::min(1.0f, b.heat) : 1;
  int top = base - 4 - (int) (R * 2.6f * stand) - 2;
  for (int y = top; y < base - 4; y++) {
    float v = (y - top) / (float) (base - 4 - top), w;
    w = R * (1 - (v - 0.62f) / 0.38f * 0.75f);
    if (v < 0.62f) {
      float dy = (0.62f - v) / 0.62f;
      w = R * sqrtf(std::max(0.0f, 1 - dy * dy));
    }
    for (int x = (int) -w; x <= (int) w; x++) {
      float u = x / (w + 0.01f);
      uint16_t c = gore_col(b, u, v);
      if (sm == 0) c = lit_inside ? mix(c, rgb(255, 210, 120), 0.25f) : mix(c, rgb(10, 12, 24), 0.75f);
      else c = mix(c, u > 0.3f ? rgb(0, 0, 0) : rgb(255, 255, 255), u > 0.3f ? (u - 0.3f) * 0.4f : (u < -0.5f ? 0.15f : 0));
      if (sm == 1 && u < -0.2f) c = mix(c, rgb(255, 170, 120), 0.2f);
      put(cx + x, y, c);
    }
  }
  uint16_t rope = sm == 0 ? rgb(40, 40, 40) : rgb(70, 60, 50);
  put(cx - 2, base - 4, rope), put(cx + 2, base - 4, rope), put(cx - 1, base - 3, rope), put(cx + 1, base - 3, rope);
  rect(cx - 2, base - 2, 5, 3, sm == 0 ? rgb(50, 36, 24) : rgb(130, 90, 50));
  if (b.burn) {  // the burner flame
    bool f = (frame_no / 2) % 2;
    put(cx, base - 4, rgb(255, 240, 160)), put(cx, base - 5, rgb(255, 180, 60)), put(cx + (f ? 1 : -1), base - 6, rgb(255, 120, 40));
    if (sm == 0) add_light(cx, base - 7, 80, 60, 20), add_light(cx - 1, base - 6, 60, 40, 10), add_light(cx + 1, base - 6, 60, 40, 10);
  }
}

inline void draw() {
  int sm = S->sky_key;
  memcpy(px, bg, W * H * 2);
  // smaller (further) ones first
  static uint8_t ord[NB];
  for (int i = 0; i < NB; i++) ord[i] = i;
  for (int i = 1; i < NB; i++) {
    uint8_t k = ord[i];
    int j = i - 1;
    while (j >= 0 && S->b[ord[j]].s > S->b[k].s) ord[j + 1] = ord[j], j--;
    ord[j + 1] = k;
  }
  for (int i = 0; i < NB; i++) draw_balloon(S->b[ord[i]], sm);
  for (auto &b : S->b)
    if (b.truck == 1 || b.truck == 2 || b.truck == 3 || b.state == DOWN || b.state == PACK) {  // chase trucks
      int x = (int) b.truck_x;
      if (b.truck == 0) continue;
      rect(x - 3, ROAD - 2, 6, 2, sm == 0 ? rgb(30, 30, 40) : rgb(230, 230, 236));
      put(x + 3, ROAD - 2, sm == 0 ? rgb(255, 240, 180) : rgb(80, 120, 160));
      put(x - 2, ROAD, rgb(20, 20, 20)), put(x + 2, ROAD, rgb(20, 20, 20));
      if (b.truck == 3) rect(x - 3, ROAD - 3, 3, 1, b.c1);  // the bag in the back
    }
  if (sm == 0)  // people watching the glow
    for (int k = 0; k < 14; k++) put(10 + k * 10 + (k % 3), GROUND + 6, rgb(4, 6, 8)), put(10 + k * 10 + (k % 3), GROUND + 5, rgb(4, 6, 8));
}
}  // namespace balloon
}  // namespace diorama
