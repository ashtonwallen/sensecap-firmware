// Porch light: always night. A lamp on the clapboard wall draws insects in from the dark yard.
// Moths hold a fixed angle to the light and so spiral in, bump the glass, settle on the wall
// or the screen door, rest, and wander off again; beetles blunder into the lamp and drop on
// their backs; mayflies sit for ages; lacewings and mosquitoes dither about; fireflies blink in
// the yard. Two geckos stalk whatever has settled, a spider in the corner wraps what hits her
// web, and now and then a bat cuts through the light. Tap: the lamp goes off for a few seconds,
// everything scatters, and comes back when it lights again.
#pragma once

namespace diorama {
namespace porch {
static const int LX = 84, LY = 44, WALL_X = 46, NI = 72, NF = 9, NGK = 2, NWR = 6;
static const int WEB_X = 159, WEB_Y = 9, WEB_R = 26, DOOR_X0 = 110, DOOR_X1 = 146, DOOR_Y0 = 54, FLOOR_Y = 147;
enum { SMOTH, BMOTH, BEETLE, MAYFLY, LACE, MOSQ };
enum { NONE, FLY, LAND, REST, STUCK, FALLEN, LEAVE };
struct Bug { float x, y, vx, vy, tx, ty, off; int16_t t; uint8_t kind, state, sign; uint16_t col; };
struct Gecko { float x, y, h; int16_t t, target; uint8_t state; };
struct Fly { float x, y, vx, vy; int16_t t, period; };
struct State {
  Bug bug[NI];
  Gecko gk[NGK];
  Fly ff[NF];
  float spx, spy, bx, by; int16_t sp_target, sp_t, bat_t, off_t, bat_on;
  float wrapped[NWR][2]; int nwr;
};
inline State *S = nullptr;
inline uint16_t *bg_on = nullptr, *bg_off = nullptr;

inline float light_at(float x, float y) {
  float d = hypotf(x - LX, (y - LY) * 0.9f);
  float a = std::max(0.0f, 1 - d / 85);
  return a * a * a * 1.3f;
}
inline bool lamp_on() { return S->off_t == 0; }
inline bool in_web(float x, float y) { return x > WALL_X && hypotf(x - WEB_X, y - WEB_Y) < WEB_R && y > WEB_Y; }

inline void build_bg(uint16_t *bg, bool on) {
  uint32_t seed = 4242;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      seed = seed * 1103515245u + 12345u;
      uint16_t c;
      float lt = on ? light_at(x, y) : 0;
      if (x < WALL_X) {  // the yard: sky, a tree line, grass
        float tree = 70 + 10 * sinf(x * 0.21f) + 6 * sinf(x * 0.53f + 1);
        c = mix(rgb(10, 14, 38), rgb(26, 34, 62), y / 90.0f);
        if (((seed >> 16) & 127) == 0 && y < 60) c = rgb(200, 204, 224);
        if (y > tree) c = rgb(8, 14, 16);
        if (y > 118) c = mix(rgb(14, 26, 18), rgb(8, 16, 12), (y - 118) / 40.0f), c = ((seed >> 18) & 3) ? c : rgb(20, 36, 24);
        if (x > WALL_X - 4 && y > 100) c = mix(c, rgb(40, 50, 40), lt * 2);
        c = mix(c, rgb(200, 170, 110), lt * 0.35f);
      } else {
        // clapboard siding, eave at the top, a dark window, the screen door, the porch floor
        uint16_t base = (y % 6 == 0) ? rgb(30, 36, 46) : ((y % 6 == 1) ? rgb(60, 70, 84) : rgb(48, 56, 70));
        uint16_t lit = (y % 6 == 0) ? rgb(150, 140, 120) : ((y % 6 == 1) ? rgb(250, 236, 200) : rgb(226, 212, 180));
        c = mix(base, lit, std::min(1.0f, lt * 1.3f));
        if (x == WALL_X) c = mix(rgb(40, 44, 54), rgb(240, 230, 200), lt);  // corner board
        if (y < WEB_Y) c = mix(rgb(24, 26, 34), rgb(190, 176, 150), lt * 0.7f);  // the eave
        if (x >= 54 && x < 72 && y >= 62 && y < 98) {  // window: dark inside, a curtain glimpse
          c = (x == 54 || x == 71 || y == 62 || y == 97 || x == 63 || y == 80) ? mix(rgb(50, 54, 60), rgb(240, 236, 226), lt * 1.2f)
                                                                                : mix(rgb(10, 12, 20), rgb(40, 40, 52), lt);
          if (x > 64 && y > 81 && (x + y) % 4 == 0) c = mix(c, rgb(110, 60, 60), 0.3f);
        }
        if (x >= DOOR_X0 && x <= DOOR_X1 && y >= DOOR_Y0 && y < FLOOR_Y) {
          bool frame = x - DOOR_X0 < 3 || DOOR_X1 - x < 3 || y - DOOR_Y0 < 3 || abs(y - 102) < 2;
          if (frame) c = mix(rgb(50, 52, 56), rgb(246, 244, 236), std::min(1.0f, lt * 1.4f));
          else {
            c = mix(rgb(8, 10, 14), rgb(34, 32, 30), lt);  // through the screen: the dark hall
            if ((x + y) % 2 == 0) c = mix(c, rgb(120, 120, 120), 0.12f + lt * 0.3f);  // the mesh
          }
          if (x == DOOR_X0 + 4 && y > 98 && y < 106) c = rgb(200, 170, 90);  // handle
        }
        if (y >= FLOOR_Y) {
          c = (x % 14 == 0 || y == FLOOR_Y) ? rgb(30, 22, 18) : mix(rgb(54, 40, 30), rgb(170, 124, 84), lt * 1.4f);
          if (x > DOOR_X0 + 2 && x < DOOR_X1 - 2 && y > FLOOR_Y + 3 && y < FLOOR_Y + 10) c = mix(rgb(40, 30, 20), rgb(150, 110, 60), lt * 1.3f);  // mat
        }
      }
      bg[y * W + x] = c;
    }
  // the web in the corner, catching the light
  for (int k = 0; k < 9; k++) {
    float a = 1.6f + k * 0.17f;
    for (int r = 0; r < WEB_R; r++) {
      int x = WEB_X + (int) (cosf(a) * r), y = WEB_Y + (int) (sinf(a) * r);
      if (x > WALL_X && y >= 0 && x < W) bg[y * W + x] = mix(bg[y * W + x], rgb(220, 220, 230), on ? 0.3f : 0.1f);
    }
  }
  for (float r = 5; r < WEB_R; r += 3.2f)
    for (float a = 1.6f; a < 3.05f; a += 0.03f) {
      int x = WEB_X + (int) (cosf(a) * r), y = WEB_Y + (int) (sinf(a) * r);
      if (x > WALL_X && y >= 0 && x < W) bg[y * W + x] = mix(bg[y * W + x], rgb(220, 220, 230), on ? 0.22f : 0.07f);
    }
  // the lamp: a brass plate and a glass shade
  for (int j = -6; j <= 6; j++)
    for (int i = -3; i <= 3; i++) bg[(LY + j) * W + LX + i] = (abs(i) == 3 || abs(j) == 6) ? rgb(70, 54, 30) : rgb(110, 84, 44);
  for (int j = -3; j <= 4; j++)
    for (int i = -3; i <= 3; i++) {
      if (i * i + (j - 0.5f) * (j - 0.5f) > 13) continue;
      bg[(LY + j) * W + LX + i] = on ? (i * i + j * j < 4 ? rgb(255, 255, 236) : rgb(255, 230, 150)) : rgb(70, 70, 64);
    }
  if (on)  // the glow round it
    for (int j = -10; j <= 10; j++)
      for (int i = -10; i <= 10; i++) {
        float d = hypotf(i, j);
        if (d < 4.5f || d > 10) continue;
        int r, g, b;
        unpack(bg[(LY + j) * W + LX + i], r, g, b);
        float a = (10 - d) / 6 * 0.5f;
        bg[(LY + j) * W + LX + i] = rgb(std::min(255, (int) (r + 120 * a)), std::min(255, (int) (g + 100 * a)), std::min(255, (int) (b + 50 * a)));
      }
}

inline void spawn(Bug &b) {
  int k = rnd() % 20;
  b = {};
  b.kind = k < 7 ? SMOTH : (k < 10 ? BMOTH : (k < 13 ? BEETLE : (k < 15 ? MAYFLY : (k < 17 ? LACE : MOSQ))));
  int e = rnd() % 3;  // in from the yard mostly
  b.x = e == 2 ? frange(WALL_X, W) : -2, b.y = e == 2 ? H + 2 : frange(20, 130);
  if (e == 2) b.y = frange(0, 1) < 0.5f ? -2 : H + 2;
  b.state = FLY, b.sign = rnd() % 2, b.off = frange(0.9f, 1.35f), b.t = 0;
  static const uint16_t SM[] = {0xB4AC, 0xD5F1, 0x8C51, 0xC56C, 0xEF39};
  const uint16_t BM[] = {rgb(150, 230, 170), rgb(250, 190, 200), rgb(240, 230, 200), rgb(170, 120, 80)};
  b.col = b.kind == SMOTH ? SM[rnd() % 5] : (b.kind == BMOTH ? BM[rnd() % 4] : (b.kind == BEETLE ? (rnd() % 2 ? rgb(90, 50, 30) : rgb(40, 60, 40)) : (b.kind == MAYFLY ? rgb(230, 220, 150) : (b.kind == LACE ? rgb(140, 220, 120) : rgb(140, 140, 140)))));
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    bg_on = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    bg_off = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    build_bg(bg_on, true), build_bg(bg_off, false);
  }
  memset(S, 0, sizeof(State));
  for (int i = 0; i < 34; i++) {  // already a crowd when we arrive
    Bug &b = S->bug[i];
    spawn(b);
    float a = frand() * 6.2832f, r = frange(8, 40);
    b.x = LX + cosf(a) * r, b.y = LY + sinf(a) * r * 0.9f;
    if (i % 2 && b.x > WALL_X + 2) b.state = REST, b.t = rnd() % 1500;
  }
  S->gk[0] = {70, 120, -1.2f, 0, -1, 0};
  S->gk[1] = {150, 70, 2.5f, 0, -1, 0};
  for (auto &f : S->ff) f = {frange(4, WALL_X - 4), frange(92, 140), 0, 0, (int16_t) (rnd() % 100), (int16_t) (60 + rnd() % 60)};
  S->spx = WEB_X - 8, S->spy = WEB_Y + 7, S->sp_target = -1, S->bat_t = 600 + rnd() % 900;
}

inline int scare_t = 0;
inline float scare_x = 0, scare_y = 0;

// A touch on the lamp switches it off for a moment; a touch anywhere else scatters the insects near the finger.
inline void tap(int x, int y) {
  if (hypotf(x - LX, y - LY) < 9) { S->off_t = 90; return; }
  scare_t = 50, scare_x = x, scare_y = y;
  for (auto &b : S->bug) {
    if (b.state != FLY && b.state != LAND && b.state != REST) continue;
    float dx = b.x - x, dy = b.y - y, d = hypotf(dx, dy) + 0.01f;
    if (d > 55) continue;
    float a = atan2f(dy, dx) + frange(-0.5f, 0.5f);
    b.state = FLY, b.t = 0, b.vx = cosf(a) * 0.9f, b.vy = sinf(a) * 0.9f;
  }
}

inline void rest_spot(Bug &b) {  // somewhere on the wall or the door near the light
  for (int k = 0; k < 10; k++) {
    float a = frand() * 6.2832f, r = frange(9, b.kind == MAYFLY ? 60 : 40);
    float x = LX + cosf(a) * r, y = LY + sinf(a) * r;
    if (x < WALL_X + 2 || x > W - 2 || y < WEB_Y + 2 || y > FLOOR_Y - 2 || in_web(x, y)) continue;
    if (x > 52 && x < 74 && y > 60 && y < 100) continue;  // not on the glass
    b.tx = x, b.ty = y, b.state = LAND;
    return;
  }
}

inline void bug_step(Bug &b, int idx) {
  bool on = lamp_on();
  switch (b.state) {
    case FLY: {
      float dx = LX - b.x, dy = LY - b.y, r = hypotf(dx, dy) + 0.01f;
      float sp = b.kind == BMOTH ? 0.7f : (b.kind == BEETLE ? 0.9f : (b.kind == MOSQ ? 0.5f : (b.kind == MAYFLY ? 0.4f : 0.6f)));
      float want;
      if (on) {
        float off = b.off * std::min(1.0f, r / 26) + 0.25f;  // a fixed angle to the light: a spiral
        if (b.kind == BEETLE) off *= 0.25f;
        want = atan2f(dy, dx) + (b.sign ? off : -off);
      } else want = atan2f(b.vy, b.vx) + frange(-0.3f, 0.3f);  // lost: blunder off
      if (b.kind == MOSQ || b.kind == LACE) want += frange(-1.2f, 1.2f);
      if (scare_t > 0 && hypotf(b.x - scare_x, b.y - scare_y) < 55)  // startled: away from the finger, fast
        want = atan2f(b.y - scare_y, b.x - scare_x) + frange(-0.4f, 0.4f), sp *= 1.8f;
      float cur = atan2f(b.vy, b.vx), da = atan2f(sinf(want - cur), cosf(want - cur));
      cur += std::clamp(da, -0.35f, 0.35f) + frange(-0.15f, 0.15f);
      b.vx = cosf(cur) * sp, b.vy = sinf(cur) * sp;
      b.x += b.vx, b.y += b.vy;
      if (on && r < 5) {  // bump: off the glass
        b.x -= dx / r * 3, b.y -= dy / r * 3, b.vx = -b.vx, b.vy = -b.vy;
        if (b.kind == BEETLE && rnd() % 3 == 0) b.state = FALLEN, b.vy = 0, b.t = 0;
        else if (rnd() % 5 == 0) rest_spot(b);
      }
      if (on && rnd() % 700 == 0) rest_spot(b);
      if (in_web(b.x, b.y) && rnd() % 20 == 0) b.state = STUCK, b.t = 0;
      if (++b.t > 3000 && rnd() % 500 == 0) b.state = LEAVE;
      if (!on && (b.x < -4 || b.x > W + 4 || b.y < -4 || b.y > H + 4)) b.state = NONE;
      break;
    }
    case LAND: {
      float dx = b.tx - b.x, dy = b.ty - b.y, d = hypotf(dx, dy);
      if (d < 0.7f) b.state = REST, b.t = (b.kind == MAYFLY ? 2000 : 300) + rnd() % 1800, b.vx = b.vy = 0;
      else b.x += dx / d * 0.5f, b.y += dy / d * 0.5f;
      if (!on) b.state = FLY;
      break;
    }
    case REST:
      if (--b.t <= 0) b.state = rnd() % 3 ? FLY : LEAVE, b.vx = frange(-0.5f, 0.5f), b.vy = -0.4f;
      if (b.kind == SMOTH && rnd() % 400 == 0) b.x += frange(-1, 1), b.y += frange(-1, 1);  // a shuffle
      break;
    case FALLEN:  // on its back on the porch floor, legs going
      if (b.y < FLOOR_Y + 2) b.vy += 0.1f, b.y += b.vy;
      else if (++b.t > 200 + idx * 7 % 300) b.state = FLY, b.vy = -0.8f;
      break;
    case STUCK:
      b.t++;
      break;
    case LEAVE: {
      float a = atan2f(b.y - LY, b.x - LX);
      b.vx += cosf(a) * 0.05f, b.vy += sinf(a) * 0.05f;
      float v = hypotf(b.vx, b.vy);
      if (v > 0.8f) b.vx *= 0.8f / v, b.vy *= 0.8f / v;
      b.x += b.vx, b.y += b.vy;
      if (b.x < -4 || b.x > W + 4 || b.y < -4 || b.y > H + 4) b.state = NONE;
      break;
    }
  }
}

inline void step() {
  if (S->off_t > 0) S->off_t--;
  if (scare_t > 0) scare_t--;
  bool on = lamp_on();
  if (S->off_t == 89)  // the light goes: everything flying scatters
    for (auto &b : S->bug)
      if (b.state == FLY || b.state == LAND) {
        float a = frand() * 6.2832f;
        b.state = FLY, b.vx = cosf(a) * 0.8f, b.vy = sinf(a) * 0.8f;
      }
  int n = 0;
  for (auto &b : S->bug) n += b.state != NONE;
  if (on && n < 52 && rnd() % 25 == 0)
    for (auto &b : S->bug)
      if (b.state == NONE) {
        spawn(b);
        break;
      }
  for (int i = 0; i < NI; i++)
    if (S->bug[i].state != NONE) bug_step(S->bug[i], i);
  // geckos: creep up on anything settled near them, then a snap
  for (auto &g : S->gk) {
    if (g.t > 0) {
      g.t--;
      continue;
    }
    if (g.target < 0 || S->bug[g.target].state != REST) {
      g.target = -1;
      float bd = 70;
      for (int i = 0; i < NI; i++) {
        Bug &b = S->bug[i];
        if (b.state != REST) continue;
        float d = hypotf(b.x - g.x, b.y - g.y);
        if (d < bd) bd = d, g.target = i;
      }
      if (g.target < 0) {  // nothing: drift toward the light and wait
        float dx = LX + (g.x > LX ? 22 : -22) - g.x, dy = LY + 20 - g.y, d = hypotf(dx, dy);
        if (d > 2) g.x += dx / d * 0.08f, g.y += dy / d * 0.08f, g.h = atan2f(dy, dx);
        continue;
      }
    }
    Bug &b = S->bug[g.target];
    float dx = b.x - g.x, dy = b.y - g.y, d = hypotf(dx, dy);
    float want = atan2f(dy, dx), da = atan2f(sinf(want - g.h), cosf(want - g.h));
    g.h += std::clamp(da, -0.1f, 0.1f);
    if (d < 5) {  // snap
      g.x += dx * 0.5f, g.y += dy * 0.5f;
      b.state = NONE, g.t = 80 + rnd() % 80, g.target = -1;
    } else if ((frame_no / 20 + (int) g.x) % 3) {  // stop-start stalk
      g.x += cosf(g.h) * 0.22f, g.y += sinf(g.h) * 0.22f;
    }
    g.x = std::clamp(g.x, (float) WALL_X + 4, W - 4.0f), g.y = std::clamp(g.y, (float) WEB_Y + 4, FLOOR_Y - 4.0f);
  }
  // the spider: out to whatever is stuck, wraps it, back to the hub
  if (S->sp_target < 0) {
    for (int i = 0; i < NI; i++)
      if (S->bug[i].state == STUCK && S->bug[i].t > 40) {
        S->sp_target = i, S->sp_t = 0;
        break;
      }
    float dx = WEB_X - 8 - S->spx, dy = WEB_Y + 7 - S->spy, d = hypotf(dx, dy);
    if (d > 0.5f) S->spx += dx / d * 0.15f, S->spy += dy / d * 0.15f;
  } else {
    Bug &b = S->bug[S->sp_target];
    float dx = b.x - S->spx, dy = b.y - S->spy, d = hypotf(dx, dy);
    if (b.state != STUCK) S->sp_target = -1;
    else if (d > 1) S->spx += dx / d * 0.3f, S->spy += dy / d * 0.3f;
    else if (++S->sp_t > 100) {
      S->wrapped[S->nwr % NWR][0] = b.x, S->wrapped[S->nwr % NWR][1] = b.y, S->nwr++;
      b.state = NONE, S->sp_target = -1;
    }
  }
  // the bat
  if (S->bat_on) {
    S->bx += 1.6f;
    S->by = LY + 6 + sinf((S->bx - 0) * 0.04f) * 26 + (S->bx > LX - 30 && S->bx < LX + 30 ? -10 * cosf((S->bx - LX) * 0.05f) : 0);
    for (auto &b : S->bug)
      if ((b.state == FLY || b.state == LEAVE) && fabsf(b.x - S->bx) < 3 && fabsf(b.y - S->by) < 3) b.state = NONE;
    if (S->bx > W + 6) S->bat_on = 0, S->bat_t = 900 + rnd() % 1500;
  } else if (--S->bat_t <= 0) S->bat_on = 1, S->bx = -6;
  // fireflies in the yard
  for (auto &f : S->ff) {
    f.vx += frange(-0.02f, 0.02f), f.vy += frange(-0.02f, 0.02f);
    f.vx *= 0.97f, f.vy *= 0.97f, f.x += f.vx, f.y += f.vy;
    if (f.x < 3) f.vx += 0.03f;
    if (f.x > WALL_X - 4) f.vx -= 0.03f;
    if (f.y < 85) f.vy += 0.03f;
    if (f.y > 142) f.vy -= 0.03f;
    if (++f.t >= f.period) f.t = 0;
  }
  if (S->nwr > NWR && rnd() % 3000 == 0) S->nwr--;
}

inline void draw_bug(const Bug &b, bool on) {
  int x = (int) b.x, y = (int) b.y;
  float lt = on ? std::min(1.0f, light_at(b.x, b.y) * 1.6f + 0.25f) : 0.25f;
  uint16_t c = mix(rgb(20, 22, 30), b.col, lt);
  bool flap = (frame_no + x) & 1, rest = b.state == REST || b.state == LAND && false;
  switch (b.kind) {
    case SMOTH:
      if (b.state == REST) put(x, y, c), put(x - 1, y + 1, c), put(x + 1, y + 1, c), put(x, y + 1, mix(c, rgb(0, 0, 0), 0.3f));
      else put(x, y, c), put(x + (flap ? 1 : -1), y - flap, c);
      break;
    case BMOTH:
      if (b.state == REST) {
        put(x, y - 1, c), put(x - 1, y, c), put(x, y, c), put(x + 1, y, c);
        put(x - 2, y + 1, c), put(x - 1, y + 1, c), put(x + 1, y + 1, c), put(x + 2, y + 1, c), put(x, y + 1, mix(c, rgb(0, 0, 0), 0.4f));
        if (b.col == rgb(150, 230, 170)) put(x - 1, y + 2, c), put(x + 1, y + 2, c);  // luna tails
      } else {
        put(x, y, c), put(x, y + 1, c);
        int w = flap ? -1 : 1;
        put(x - 1, y + w, c), put(x - 2, y + w, c), put(x + 1, y + w, c), put(x + 2, y + w, c);
      }
      break;
    case BEETLE:
      if (b.state == FALLEN) {  // on its back, legs waving
        put(x, y, c), put(x + 1, y, c);
        if (flap) put(x - 1, y - 1, c), put(x + 2, y - 1, c);
        else put(x, y - 1, c), put(x + 1, y - 1, c);
      } else {
        put(x, y, c), put(x + 1, y, c), put(x, y + 1, c), put(x + 1, y + 1, c), put(x, y, mix(c, rgb(255, 255, 255), 0.4f * lt));
        if (b.state == FLY) put(x - 1, y - flap, mix(c, rgb(200, 200, 200), 0.5f)), put(x + 2, y - flap, mix(c, rgb(200, 200, 200), 0.5f));
      }
      break;
    case MAYFLY:
      put(x, y, c), put(x, y - 1, c), put(x - 1, y - 2, mix(c, rgb(255, 255, 255), 0.3f)), put(x + 1, y + 1, c), put(x + 2, y + 2, c), put(x + 3, y + 3, mix(c, rgb(0, 0, 0), 0.3f));
      break;
    case LACE:
      put(x, y, c), put(x + 1, y, c), put(x + 2, y, c);
      put(x, y - 1 + flap * (b.state != REST), mix(c, rgb(220, 255, 220), 0.4f)), put(x + 1, y - 1, mix(c, rgb(220, 255, 220), 0.4f));
      break;
    case MOSQ:
      put(x, y, c);
      if (b.state == REST) put(x - 1, y + 1, mix(c, rgb(0, 0, 0), 0.5f)), put(x + 1, y + 1, mix(c, rgb(0, 0, 0), 0.5f));
      break;
  }
  (void) rest;
  if (on && hypotf(b.x - LX, b.y - LY) < 14 && b.state == FLY) add_light(x, y, 60, 50, 30);  // lit up close to the bulb
}

inline void draw() {
  bool on = lamp_on();
  memcpy(px, on ? bg_on : bg_off, W * H * 2);
  // wrapped parcels in the web, the spider
  for (int k = 0; k < std::min(S->nwr, NWR); k++) {
    int x = (int) S->wrapped[k][0], y = (int) S->wrapped[k][1];
    put(x, y, rgb(220, 220, 214)), put(x, y + 1, rgb(190, 190, 186));
  }
  for (auto &b : S->bug)
    if (b.state == STUCK) {
      int x = (int) b.x + ((frame_no / 3) % 2), y = (int) b.y;
      put(x, y, mix(rgb(20, 22, 30), b.col, on ? 0.8f : 0.3f));
    }
  {
    int x = (int) S->spx, y = (int) S->spy;
    uint16_t sc = on ? rgb(110, 80, 50) : rgb(40, 32, 26);
    put(x, y, sc), put(x + 1, y, sc), put(x, y + 1, sc), put(x + 1, y + 1, on ? rgb(200, 170, 90) : sc);
    for (int k = -1; k <= 2; k += 3) put(x + k, y - 1, sc), put(x + k, y + 2, sc), put(x + k + (k < 0 ? -1 : 1), y, sc);
    if (S->sp_target >= 0 && S->sp_t > 0 && (frame_no / 2) % 2) put(x, y - 1, rgb(240, 240, 240));  // silk
  }
  // insects on the wall first, then the fliers
  for (auto &b : S->bug)
    if (b.state == REST || b.state == FALLEN) draw_bug(b, on);
  // geckos: pale, spotted, head toward where they are going
  for (auto &g : S->gk) {
    float c = cosf(g.h), s = sinf(g.h);
    float lt = on ? std::min(1.0f, light_at(g.x, g.y) * 1.5f + 0.3f) : 0.3f;
    uint16_t sk = mix(rgb(30, 28, 26), rgb(150, 128, 84), lt), sp = mix(rgb(16, 14, 12), rgb(84, 66, 44), lt);
    for (int k = -3; k <= 3; k++) {  // head and a fat body
      put((int) (g.x + c * k), (int) (g.y + s * k), k == 1 || k == -1 ? sp : sk);
      if (k > -3 && k < 2) put((int) (g.x + c * k - s), (int) (g.y + s * k + c), sk);
    }
    for (int k = 4; k <= 9; k++) {  // a curling tail
      float bend = sinf(frame_no * 0.05f + k) * 0.08f * (k - 3);
      put((int) (g.x - c * k - s * bend * k), (int) (g.y - s * k + c * bend * k), k > 7 ? sp : sk);
    }
    for (int k = -1; k <= 1; k += 2) {  // legs
      for (int q : {2, -2}) put((int) (g.x + c * q - s * k * 2), (int) (g.y + s * q + c * k * 2), sk);
    }
    put((int) (g.x + c * 3 - s), (int) (g.y + s * 3 + c), rgb(10, 10, 10));  // eye
    if (g.t > 60) put((int) (g.x + c * 4), (int) (g.y + s * 4), sp);  // still chewing
  }
  for (auto &b : S->bug)
    if (b.state == FLY || b.state == LAND || b.state == LEAVE) draw_bug(b, on);
  // fireflies
  for (auto &f : S->ff) {
    int x = (int) f.x, y = (int) f.y;
    if (f.t < 8) {
      int a = f.t < 4 ? 255 : 255 - (f.t - 4) * 50;
      put(x, y, rgb(a * 230 / 255, a, a * 90 / 255));
      add_light(x - 1, y, a / 5, a / 4, 0), add_light(x + 1, y, a / 5, a / 4, 0), add_light(x, y - 1, a / 5, a / 4, 0), add_light(x, y + 1, a / 5, a / 4, 0);
    } else put(x, y, rgb(30, 34, 20));
  }
  // the bat
  if (S->bat_on) {
    int x = (int) S->bx, y = (int) S->by;
    uint16_t bc = on && light_at(S->bx, S->by) > 0.2f ? rgb(80, 60, 50) : rgb(16, 14, 18);
    put(x, y, bc), put(x + 1, y, bc), put(x + 2, y - 1, bc);
    int up = (frame_no / 2) % 2 ? -1 : 1;
    for (int k = 1; k <= 3; k++) put(x - k, y + up * (k == 2 ? 1 : (k == 3 ? 0 : 0)) - (k == 3 ? up : 0), bc), put(x + 1 + k, y + up * (k == 2 ? 1 : 0) - (k == 3 ? up : 0), bc);
  }
}
}  // namespace porch
}  // namespace diorama
