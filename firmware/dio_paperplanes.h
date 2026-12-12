// Paper planes: kids take turns throwing paper planes off the top of a hill into a long field. Each plane
// flies on simple glider physics (speed and flight-path angle, lift and drag): thrown hard it loops, thrown
// up too steeply it stalls, drops its nose and swoops, and the wind carries it along or holds it back.
// The wind is simulated: a slow drift with gusts, shown by the windsock, the grass and the clouds. Each
// landing gets a little flag in the thrower's colour, with posts every ten metres; the day's best throw
// keeps a gold flag and its distance on the board until the next morning (kept when the scene changes).
// The kid runs down for the plane and walks back up; the dog chases planes. A long throw draws a little
// crowd of passers-by to the spot. Kids play from mid-morning until dusk; winter brings snow and hats.
// Tap: the kid at the top throws right away, as hard as they can.
#pragma once

namespace diorama {
namespace planes {
static const int NKID = 4, NPL = 4, NFLAG = 12, NCR = 7, NCLOUD = 4, THROW_X = 25;
static const float MPP = 0.25f, G = 0.098f;  // metres per pixel; gravity in pixels per frame per frame
static const int HEDGE_X = 152;
enum { K_HOME, K_QUEUE, K_AIM, K_THROW, K_WATCH, K_FETCH, K_PICK, K_BACK, K_LEAVE };
enum { C_OFF, C_STROLL, C_IDLE, C_GATHER, C_CHEER, C_RETURN };
struct Look { uint16_t skin, hair, top, legs, hat; };
struct Kid { float x; int16_t t, plane; uint8_t state, dir; Look look; uint16_t col; };
struct Plane {
  float x, y, V, gam, L, D, wob;  // position; airspeed; flight-path angle (up positive); lift and drag factors
  int16_t t, rest, kid;
  uint8_t on, flying, kind;
};
struct Flag { float x, m; uint16_t col; uint8_t on; };
struct Person { float x, tx, home; int16_t t; uint8_t state, dir; Look look; };
struct Cloud { float x, y, w; };
struct State {
  Kid kid[NKID];
  Plane pl[NPL];
  Flag flag[NFLAG];
  Person cr[NCR];
  Cloud cl[NCLOUD];
  int next_flag, day, queue_t, power;
  float best_m, best_x, last_m, wind, gust, wind_t;
  float dog_x, dog_vx;
  int16_t dog_t;
  uint16_t best_col;
};
inline State *S = nullptr;
inline uint16_t *bg = nullptr;
inline int bg_key = -1;

inline float gy(float x) {  // the ground: a hill on the left, a long field with a gentle roll
  float hill = 22 * expf(-((x - 14) * (x - 14)) / 520.0f);
  if (x < 14) hill = 22;
  return 124 - hill + 1.2f * sinf(x * 0.07f) + 0.6f * sinf(x * 0.19f + 1);
}
inline bool winter() { return month == 12 || month <= 2; }
inline int day_no() { return (int) floor((utc_now() + tz_min * 60.0) / 86400.0); }
inline bool playtime() {
  float r, s, h = local_hours();
  sun_times(r, s);
  return h > std::max(8.5f, r + 1) && h < s + 0.2f;
}
inline float daylight() {
  float r, s, h = local_hours();
  sun_times(r, s);
  if (h < r - 0.6f || h > s + 0.6f) return 0;
  if (h < r + 0.6f) return (h - (r - 0.6f)) / 1.2f;
  if (h > s - 0.6f) return ((s + 0.6f) - h) / 1.2f;
  return 1;
}

inline Look kid_look(int i) {
  static const uint16_t skins[5] = {rgb(240, 200, 170), rgb(210, 160, 120), rgb(170, 120, 80), rgb(120, 80, 50), rgb(250, 214, 186)};
  static const uint16_t hair[4] = {rgb(60, 40, 30), rgb(200, 160, 90), rgb(30, 24, 22), rgb(150, 70, 40)};
  static const uint16_t tops[6] = {rgb(220, 60, 60), rgb(60, 130, 220), rgb(240, 190, 40), rgb(70, 170, 90), rgb(170, 90, 200), rgb(240, 130, 50)};
  static const uint16_t legs[3] = {rgb(50, 60, 100), rgb(70, 70, 76), rgb(110, 80, 60)};
  Look l;
  l.skin = skins[rnd() % 5], l.hair = hair[rnd() % 4], l.top = tops[i % 6], l.legs = legs[rnd() % 3];
  static const uint16_t hats[4] = {rgb(200, 40, 60), rgb(40, 90, 180), rgb(240, 240, 236), rgb(60, 150, 90)};
  l.hat = winter() ? hats[rnd() % 4] : 0;
  return l;
}
inline Look adult_look() {
  static const uint16_t tops[6] = {rgb(90, 100, 120), rgb(140, 60, 50), rgb(60, 90, 70), rgb(180, 160, 120), rgb(50, 60, 90), rgb(120, 110, 140)};
  Look l = kid_look(rnd() % 6);
  l.top = tops[rnd() % 6];
  if (winter()) l.top = mix(l.top, rgb(30, 30, 40), 0.3f);
  return l;
}

inline void person(int x, int fy, const Look &L, int dir, bool kid, bool moving, int ph, int arms) {
  // arms: 0 down, 1 up (cheering), 2 back (aiming), 3 forward (throwing)
  int legs = kid ? 2 : 3, torso = kid ? 3 : 4;
  int stride = moving && ((ph >> 2) & 1);
  for (int r = 0; r < legs; r++) {
    put(x - 1 + (stride && r == 0), fy - r, L.legs);
    put(x + 1 - (stride && r == 0), fy - r, L.legs);
  }
  int ty = fy - legs;
  for (int r = 0; r < torso; r++) rect(x - 1, ty - r, 3, 1, L.top);
  int hy = ty - torso;
  rect(x - 1, hy - 1, 3, 2, L.skin);
  put(x - dir, hy - 1, L.hair);
  rect(x - 1, hy - 2, 3, 1, L.hat ? L.hat : L.hair);
  if (L.hat) put(x, hy - 3, L.hat);
  int sy = ty - torso + 1;  // shoulder row
  if (arms == 1) put(x - 2, sy - 1, L.skin), put(x + 2, sy - 1, L.skin), put(x - 2, sy, L.top), put(x + 2, sy, L.top);
  else if (arms == 2) put(x - 2 * dir, sy - 1, L.top), put(x - 2 * dir, sy - 2, L.skin);
  else if (arms == 3) put(x + 2 * dir, sy, L.top), put(x + 3 * dir, sy - 1, L.skin);
}

// ---- the backdrop: sky, far trees and houses, the hill and field ------------------------------------------------
inline void build_bg(float day) {
  float r, s, h = local_hours();
  sun_times(r, s);
  float dusk = std::max(0.0f, 1 - fabsf(h - s) / 0.8f) + std::max(0.0f, 1 - fabsf(h - r) / 0.8f);
  bool snow = winter();
  uint32_t seed = 4242;
  auto R = [&]() { seed = seed * 1103515245u + 12345u; return seed >> 16; };
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      float t = y / 110.0f;
      uint16_t night = mix(rgb(6, 8, 22), rgb(22, 26, 48), t);
      uint16_t dayc = mix(rgb(70, 140, 220), rgb(180, 214, 240), t * t);
      uint16_t c = mix(night, dayc, day);
      if (dusk > 0) c = mix(c, mix(rgb(120, 90, 150), rgb(250, 160, 90), t * t), std::min(0.7f, dusk * 0.7f) * (0.3f + 0.7f * t));
      if (day < 0.3f && y < 100 && R() % 170 == 0) c = mix(c, rgb(220, 220, 230), 0.6f * (1 - day / 0.3f));
      px[y * W + x] = c;
    }
  // far treeline with a few roofs and a church steeple
  for (int x = 0; x < W; x++) {
    int top = 104 - (int) (3 + 2.5f * sinf(x * 0.21f) + 2 * sinf(x * 0.53f + 2) + (R() % 3));
    if (x > 96 && x < 112) top = std::min(top, 99 - (x > 101 && x < 107 ? 3 : 0));  // a barn
    if (x >= 60 && x <= 62) top = std::min(top, 88 + abs(x - 61) * 4);  // the steeple
    if (x >= 59 && x <= 63) top = std::min(top, 96);
    for (int y = top; y < (int) gy(x); y++) {
      uint16_t far = snow ? rgb(70, 84, 92) : rgb(52, 90, 64);
      if (y >= 106) far = snow ? rgb(205, 212, 226) : rgb(116, 156, 84);  // the far meadows
      if (y == 106 && snow) far = rgb(150, 160, 172);
      if (x > 96 && x < 112 && y < 106) far = snow ? rgb(120, 70, 66) : rgb(150, 60, 50);
      if (x >= 59 && x <= 63 && y > 95 && y < 106) far = rgb(200, 200, 196);
      px[y * W + x] = mix(rgb(8, 10, 18), mix(far, rgb(170, 200, 220), 0.25f), std::max(day, 0.08f));
    }
  }
  // the field and hill
  for (int x = 0; x < W; x++) {
    int g = (int) gy(x);
    for (int y = g; y < H; y++) {
      uint32_t hs = (x * 73856093u) ^ (y * 19349663u);
      hs ^= hs >> 13;
      int d = y - g;
      uint16_t c;
      if (snow) {
        c = mix(rgb(236, 240, 248), rgb(196, 206, 224), std::min(1.0f, d / 30.0f));
        if (hs % 23 == 0) c = rgb(170, 176, 150);  // stalks through the snow
      } else {
        c = mix(rgb(110, 170, 70), rgb(70, 130, 50), std::min(1.0f, d / 34.0f));
        if (hs % 7 == 0) c = mix(c, rgb(40, 90, 30), 0.4f);
        if (hs % 53 == 0) c = rgb(240, 230, 120);  // dandelions
      }
      if (d == 0) c = mix(c, rgb(255, 255, 255), 0.15f);
      px[y * W + x] = mix(rgb(10, 12, 20), c, std::max(day, 0.1f));
    }
  }
  // the hedge at the far end, and distance posts every ten metres
  for (int x = HEDGE_X; x < W; x++)
    for (int y = (int) gy(x) - 9 + (int) (1.5f * sinf(x * 1.3f)); y < (int) gy(x) + 1; y++) {
      uint32_t hs = (x * 2654435761u) ^ (y * 40503u);
      uint16_t c = (hs >> 7) % 3 ? rgb(40, 90, 46) : rgb(30, 70, 36);
      if (snow && (hs >> 9) % 3 == 0) c = rgb(220, 226, 236);
      px[y * W + x] = mix(rgb(6, 8, 14), c, std::max(day, 0.1f));
    }
  for (int k = 1; k * 40 + THROW_X < HEDGE_X; k++) {
    int x = THROW_X + k * 40, g = (int) gy(x);
    for (int y = g - 4; y < g; y++) px[y * W + x] = mix(rgb(20, 20, 26), (y - g) % 2 ? rgb(250, 250, 250) : rgb(220, 60, 50), std::max(day, 0.15f));
    char t[4];
    snprintf(t, sizeof t, "%d", k * 10);
    uint16_t tc = mix(rgb(30, 34, 40), snow ? rgb(90, 100, 120) : rgb(225, 240, 210), std::max(day, 0.2f));
    text(x - (k * 10 >= 10 ? 5 : 2), H - 9, t, tc);
  }
  // the throwing line at the top of the hill and the windsock pole
  for (int y = (int) gy(4) - 16; y < (int) gy(4); y++) px[y * W + 4] = mix(rgb(20, 20, 26), rgb(150, 150, 156), std::max(day, 0.15f));
  // a big tree at the field's edge: bare branches in winter, a full crown otherwise
  {
    int tx = 136, tg = (int) gy(tx);
    uint16_t bark = mix(rgb(10, 10, 14), rgb(70, 56, 46), std::max(day, 0.12f));
    for (int y = tg - 26; y < tg; y++) put(tx, y, bark), put(tx + 1, y, bark);
    uint32_t ts = 99;
    auto TR = [&]() { ts = ts * 1103515245u + 12345u; return ts >> 16; };
    for (int b = 0; b < 14; b++) {  // branches: random walks up and out from the trunk
      float x = tx + 0.5f, y = tg - 14 - (int) (TR() % 12), a = -1.5708f + ((int) (TR() % 200) - 100) / 90.0f;
      int len = 8 + TR() % 12;
      for (int k = 0; k < len; k++) {
        x += cosf(a), y += sinf(a) * 0.8f, a += ((int) (TR() % 100) - 50) / 300.0f;
        put((int) x, (int) y, bark);
        if (!snow) {
          for (int j = -2; j <= 2; j++)
            for (int i = -2; i <= 2; i++)
              if (i * i + j * j <= 5 && (TR() % 3)) put((int) x + i, (int) y + j - 1, mix(rgb(8, 12, 10), (TR() % 3) ? rgb(60, 120, 50) : rgb(80, 150, 60), std::max(day, 0.1f)));
        } else if (k == len - 1 || TR() % 4 == 0) {
          put((int) x, (int) y - 1, mix(rgb(20, 20, 30), rgb(240, 244, 250), std::max(day, 0.1f)));  // snow on the twigs
        }
      }
    }
  }
  // a bench at the field's edge
  int bx = 118, by = (int) gy(bx);
  uint16_t wood = mix(rgb(20, 16, 14), rgb(130, 90, 56), std::max(day, 0.12f));
  rect(bx, by - 3, 9, 1, wood), put(bx + 1, by - 2, wood), put(bx + 1, by - 1, wood), put(bx + 7, by - 2, wood), put(bx + 7, by - 1, wood);
  rect(bx, by - 5, 9, 1, wood);
}

// ---- flying ---------------------------------------------------------------------------------------------
inline void throw_plane(Kid &k, bool hard) {
  Plane &p = S->pl[k.plane];
  float hx = k.x + 2, hy = gy(k.x) - 8;
  int kind = k.plane % 3;  // 0 dart: fast and flat; 1 glider: floaty; 2 stunt: loopy and twitchy
  static const float LIFT[3] = {0.075f, 0.11f, 0.13f}, GLIDE[3] = {2.6f, 3.0f, 2.0f};
  p.x = hx, p.y = hy, p.kind = kind, p.on = 1, p.flying = 1, p.t = 0, p.rest = 0, p.kid = &k - S->kid;
  p.L = LIFT[kind] * frange(0.85f, 1.15f), p.D = p.L / (GLIDE[kind] * frange(0.65f, 1.0f));
  p.V = hard ? frange(2.6f, 3.4f) : frange(1.0f, 2.2f);
  float aim = frange(-0.15f, 0.75f);
  if (rnd() % 7 == 0) aim = frange(0.9f, 1.3f);  // straight up: it will stall
  if (hard) aim = frange(0.2f, 0.6f);
  p.gam = aim, p.wob = kind == 2 ? 0.05f : 0.015f;
}
inline void land(Plane &p) {
  p.flying = 0, p.rest = 0;
  float m = (p.x - THROW_X) * MPP;
  S->last_m = m;
  Kid &k = S->kid[p.kid];
  Flag &f = S->flag[S->next_flag];
  S->next_flag = (S->next_flag + 1) % NFLAG;
  f = {p.x, m, k.col, 1};
  bool record = m > S->best_m;
  if (record) S->best_m = m, S->best_x = p.x, S->best_col = k.col;
  if (m > 27 || (record && m > 15)) {  // people come over to look
    int n = 0;
    for (auto &c : S->cr)
      if ((c.state == C_STROLL || c.state == C_IDLE) && n < 5) {
        c.state = C_GATHER, c.tx = p.x + (n % 2 ? 1 : -1) * (3 + 3 * (n / 2)) + frange(-1, 1), c.t = 0, n++;
      }
  }
}
inline void fly(Plane &p) {
  for (int s = 0; s < 4; s++) {  // four substeps a frame
    float dt = 0.25f, cg = cosf(p.gam), sg = sinf(p.gam);
    float lift = p.L * p.V * p.V;
    p.V += (-G * sg - p.D * p.V * p.V) * dt;
    if (p.V < 0.15f) p.V = 0.15f;
    p.gam += ((lift - G * cg) / p.V) * dt + frange(-p.wob, p.wob) * dt + S->gust * 0.004f * dt;
    if (p.gam > 3.14159f) p.gam -= 6.28318f;
    if (p.gam < -3.14159f) p.gam += 6.28318f;
    p.x += (p.V * cosf(p.gam) + S->wind * 0.12f) * dt;  // near the grass the plane gets a bit over half the wind (1 m/s is 0.2 px a frame)
    p.y -= p.V * sinf(p.gam) * dt;
  }
  p.t++;
  if (p.x >= HEDGE_X - 1 && p.y > gy(HEDGE_X) - 10) {  // into the hedge
    p.x = HEDGE_X - 1, p.y = gy(HEDGE_X) - 8, p.gam = -0.4f;
    land(p);
    return;
  }
  if (p.x < 1) p.x = 1, p.gam = 3.14159f - p.gam;
  if (p.y < 2) p.y = 2, p.gam = -fabsf(p.gam) * 0.5f;
  if (p.y >= gy(p.x) - 0.5f) {
    p.y = gy(p.x) - 0.5f;
    if (p.x < THROW_X + 2 && p.t < 30) p.x = THROW_X + 3;  // fluffed it at the kid's feet
    p.gam = 0;
    land(p);
  }
}

// ---- the people -----------------------------------------------------------------------------------------
inline Kid *thrower() {
  for (auto &k : S->kid)
    if (k.state == K_AIM || k.state == K_THROW) return &k;
  return nullptr;
}
inline void kid_walk(Kid &k, float tx, float sp) {
  float d = tx - k.x;
  if (fabsf(d) <= sp) k.x = tx;
  else k.x += d > 0 ? sp : -sp, k.dir = d > 0 ? 1 : (uint8_t) -1;
}
inline void step_kids() {
  bool play = playtime();
  Kid *th = thrower();
  bool in_air = false;
  for (auto &p : S->pl) in_air |= p.on && p.flying;
  // the queue at the top of the hill
  int qn = 0;
  for (auto &k : S->kid) {
    k.t++;
    switch (k.state) {
      case K_HOME:
        if (play && rnd() % 600 == 0) k.state = K_BACK, k.x = -4, k.look = kid_look(&k - S->kid), k.look.top = k.col;
        break;
      case K_QUEUE: {
        float spot = THROW_X - 5 - 4 * qn++;
        kid_walk(k, spot, 0.35f), k.dir = 1;
        if (!play) k.state = K_LEAVE;
        else if (!th && !in_air && qn == 1 && fabsf(k.x - spot) < 0.5f && --S->queue_t <= 0) {
          k.state = K_AIM, k.t = 0, th = &k;
          S->queue_t = 100 + rnd() % 200;
        }
        break;
      }
      case K_AIM:
        kid_walk(k, THROW_X - 2, 0.35f), k.dir = 1;
        if (k.t > 30 || S->power) k.state = K_THROW, k.t = 0;
        break;
      case K_THROW:
        if (k.t == 3) throw_plane(k, S->power), S->power = 0;
        if (k.t > 10) k.state = K_WATCH, k.t = 0;
        break;
      case K_WATCH:
        if (!S->pl[k.plane].flying && k.t > 12) k.state = K_FETCH, k.t = 0;
        break;
      case K_FETCH: {
        Plane &p = S->pl[k.plane];
        kid_walk(k, p.x - 2, 0.7f);
        if (fabsf(k.x - (p.x - 2)) < 0.5f) k.state = K_PICK, k.t = 0;
        break;
      }
      case K_PICK:
        if (k.t == 10) S->pl[k.plane].on = 0;
        if (k.t > 18) k.state = K_BACK;
        break;
      case K_BACK:
        kid_walk(k, THROW_X - 5, k.x > 60 ? 0.55f : 0.35f);
        if (k.x <= THROW_X - 4) k.state = play ? K_QUEUE : K_LEAVE;
        break;
      case K_LEAVE:
        kid_walk(k, -6, 0.4f);
        if (k.x <= -5) k.state = K_HOME;
        break;
    }
  }
  if (S->power && !thrower()) {  // tap: the first in the queue goes now
    for (auto &k : S->kid)
      if (k.state == K_QUEUE) {
        k.state = K_AIM, k.t = 25;
        break;
      }
  }
}
inline void step_crowd() {
  for (auto &c : S->cr) {
    c.t++;
    switch (c.state) {
      case C_OFF:
        if (daylight() > 0.3f && rnd() % 2400 == 0) {  // someone walks along the field
          c.look = adult_look();
          bool left = rnd() % 2;
          c.x = left ? -4 : W + 4, c.tx = left ? W + 6 : -6, c.state = C_STROLL;
          if (rnd() % 3 == 0) c.home = 115 + rnd() % 12, c.tx = c.home;  // to the bench
        }
        break;
      case C_STROLL:
      case C_RETURN: {
        float d = c.tx - c.x;
        c.dir = d > 0 ? 1 : (uint8_t) -1;
        c.x += d > 0 ? 0.25f : -0.25f;
        if (fabsf(d) < 0.3f) {
          if (c.tx < 0 || c.tx > W) c.state = C_OFF;
          else c.state = C_IDLE, c.t = 0;
        }
        break;
      }
      case C_IDLE:
        if (c.t > 2400 + rnd() % 2000 || daylight() < 0.2f) c.state = C_STROLL, c.tx = c.x < 80 ? -6 : W + 6;
        break;
      case C_GATHER: {
        float d = c.tx - c.x;
        c.dir = d > 0 ? 1 : (uint8_t) -1;
        c.x += d > 0 ? 0.5f : -0.5f;
        if (fabsf(d) < 0.6f) c.state = C_CHEER, c.t = 0, c.dir = (c.x < c.tx + 0.5f) ? 1 : (uint8_t) -1;
        break;
      }
      case C_CHEER:
        if (c.t > 220) {
          c.state = C_RETURN;
          c.tx = c.home > 0 ? c.home : (rnd() % 2 ? -6 : W + 6);
        }
        break;
    }
  }
}
inline void step_dog() {
  float target = S->kid[0].x + 4;
  for (auto &p : S->pl)
    if (p.on && p.flying) target = p.x;
  if (!playtime() && S->kid[0].state == K_HOME) target = -10;
  float d = target - S->dog_x;
  S->dog_vx += std::clamp(d * 0.02f, -0.08f, 0.08f);
  S->dog_vx *= 0.92f;
  S->dog_x += S->dog_vx;
  S->dog_t++;
}

inline void fresh_day() {
  for (auto &f : S->flag) f.on = 0;
  S->best_m = 0, S->best_x = -1, S->last_m = 0;
  S->day = day_no();
}
inline void init() {
  if (S) {  // keep the day's throws when coming back to the scene
    bg_key = -1;
    return;
  }
  S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
  memset(S, 0, sizeof(State));
  static const uint16_t KC[NKID] = {rgb(220, 60, 60), rgb(60, 130, 220), rgb(240, 190, 40), rgb(170, 90, 200)};
  for (int i = 0; i < NKID; i++) {
    Kid &k = S->kid[i];
    k.col = KC[i], k.look = kid_look(i), k.look.top = k.col, k.plane = i, k.dir = 1;
    bool play = playtime();
    k.state = play ? K_QUEUE : K_HOME, k.x = play ? THROW_X - 5 - 4 * i : -6;
  }
  for (int i = 0; i < NCR; i++) {
    Person &c = S->cr[i];
    c.look = adult_look(), c.home = i < 2 ? 119 + i * 5 : 0;
    c.state = (i < 2 && daylight() > 0.3f) ? C_IDLE : C_OFF, c.x = c.home;
  }
  for (int i = 0; i < NCLOUD; i++) S->cl[i] = {frange(0, W), frange(10, 60), frange(14, 30)};
  S->dog_x = THROW_X + 6, S->queue_t = 40, S->wind = 2;
  fresh_day();
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  bg_key = -1;
}
inline void tap(int x, int y) {
  (void) x, (void) y;
  if (playtime()) S->power = 1;
}
inline void step() {
  if (day_no() != S->day && local_hours() > 5) fresh_day();  // a new morning: the flags come up
  // wind in metres a second: a slow drift between a light headwind and a fresh tailwind, with gusts
  S->wind_t += 0.0007f;
  float base = 1.2f + 1.6f * sinf(S->wind_t) + 0.7f * sinf(S->wind_t * 2.7f + 1.3f);
  if (rnd() % 400 == 0) S->gust = frange(-3, 4);
  S->gust *= 0.985f;
  S->wind = base + S->gust * 0.5f;
  for (auto &c : S->cl) {
    c.x += S->wind * 0.012f;
    if (c.x > W + c.w) c.x = -c.w, c.y = frange(10, 60), c.w = frange(14, 30);
    if (c.x < -c.w - 1) c.x = W + c.w;
  }
  step_kids();
  for (auto &p : S->pl) {
    if (!p.on) continue;
    if (p.flying) fly(p);
    else if (++p.rest > 3000) p.on = 0;
  }
  step_crowd();
  step_dog();
}

// ---- drawing --------------------------------------------------------------------------------------------
inline void draw_plane(const Plane &p) {
  uint16_t white = rgb(250, 250, 246), fold = rgb(140, 150, 168), col = S->kid[p.kid].col;
  float day = std::max(0.25f, daylight());
  white = mix(rgb(40, 40, 50), white, day), fold = mix(rgb(30, 30, 40), fold, day);
  if (!p.flying) {  // lying in the grass
    int x = (int) p.x, y = (int) p.y;
    rect(x - 2, y, 5, 1, white), put(x + 2, y, fold), put(x - 2, y - 1, col);
    return;
  }
  float c = cosf(p.gam), s = -sinf(p.gam);
  for (int k = 0; k < 6; k++) put((int) (p.x - c * k), (int) (p.y - s * k), k == 0 ? white : (k < 3 ? white : fold));
  // the wing seen from the side: a thin triangle under the body toward the tail
  for (int k = 2; k < 6; k++) put((int) (p.x - c * k - s * 1.2f), (int) (p.y - s * k + c * 1.2f), k == 5 ? col : fold);
  // its shadow on the ground
  int sx = (int) p.x, sy = (int) gy(p.x);
  if (daylight() > 0.4f && sy - p.y < 40) blend(sx, sy, rgb(0, 0, 0), 0.25f), blend(sx - 1, sy, rgb(0, 0, 0), 0.2f);
}
inline void draw_flag(const Flag &f, bool best) {
  int x = (int) f.x, g = (int) gy(f.x);
  int hgt = best ? 9 : 5;
  for (int y = g - hgt; y < g; y++) put(x, y, rgb(230, 230, 226));
  uint16_t c = best ? rgb(255, 205, 40) : f.col;
  int wave = (frame_no / 6 + x) % 2;
  rect(x + 1, g - hgt, best ? 4 : 3, best ? 3 : 2, c);
  if (wave) put(x + (best ? 4 : 3), g - hgt + 1, c);
  else put(x + (best ? 4 : 3), g - hgt, c);
}
inline void draw_windsock() {
  int x = 4, y = (int) gy(4) - 16;
  float w = std::clamp(S->wind / 6.0f, -1.0f, 1.0f);  // full out at about 6 m/s
  float droop = 1 - fabsf(w);
  for (int k = 0; k < 6; k++) {
    float a = k / 6.0f;
    int sx = x + 1 + (int) (k * (0.3f + 0.7f * fabsf(w)) * (w >= 0 ? 1 : -1));
    int sy = y + (int) (k * droop * 0.9f + sinf(frame_no * 0.3f + k) * 0.4f * fabsf(w));
    put(sx, sy, (k / 2) % 2 ? rgb(250, 250, 250) : rgb(250, 110, 30));
    if (a < 0.6f) put(sx, sy + 1, (k / 2) % 2 ? rgb(220, 220, 220) : rgb(220, 90, 20));
  }
}
inline void draw_cloud(const Cloud &c, float day) {
  uint16_t col = mix(rgb(40, 44, 64), rgb(250, 250, 252), day), sh = mix(rgb(30, 32, 50), rgb(214, 222, 236), day);
  for (int k = 0; k < 4; k++) {
    float cx = c.x - c.w / 2 + c.w * (k + 0.5f) / 4, r = c.w * (k == 1 || k == 2 ? 0.28f : 0.2f);
    for (int j = (int) -r; j <= 0; j++)
      for (int i = (int) -r; i <= (int) r; i++)
        if (i * i + j * j <= r * r) put((int) cx + i, (int) c.y + j, j > -r * 0.35f ? sh : col);
  }
}
inline void draw() {
  float day = daylight();
  int key = (int) (day * 40) * 4 + (winter() ? 1 : 0) + (int) (local_hours() * 4) * 1000;
  if (key != bg_key) build_bg(day), memcpy(bg, px, W * H * 2), bg_key = key;
  memcpy(px, bg, W * H * 2);
  if (day > 0.05f)
    for (auto &c : S->cl) draw_cloud(c, day);
  // grass tufts leaning with the wind
  if (!winter())
    for (int x = 2; x < HEDGE_X; x += 5) {
      int g = (int) gy(x) + 2 + (x * 7) % 5;
      int lean = (int) roundf(std::clamp((S->wind + sinf(frame_no * 0.15f + x) * 1.5f) / 4.0f, -1.0f, 1.0f));
      uint16_t c = mix(rgb(10, 14, 12), rgb(80, 150, 50), std::max(day, 0.1f));
      put(x, g, c), put(x + lean, g - 1, c);
    }
  for (int i = 0; i < NFLAG; i++)
    if (S->flag[i].on && fabsf(S->flag[i].x - S->best_x) > 0.01f) draw_flag(S->flag[i], false);
  if (S->best_x > 0) draw_flag({S->best_x, S->best_m, S->best_col, 1}, true);
  draw_windsock();
  for (auto &c : S->cr) {
    if (c.state == C_OFF) continue;
    bool moving = c.state == C_STROLL || c.state == C_GATHER || c.state == C_RETURN;
    int hop = (c.state == C_CHEER && (c.t / 6) % 3 == 0 && c.t < 160) ? 1 : 0;
    bool seated = c.state == C_IDLE && c.home > 0 && fabsf(c.x - c.home) < 1;
    person((int) c.x, (int) gy(c.x) - hop - (seated ? 2 : 0), c.look, c.dir == 1 ? 1 : -1, false, moving, c.t,
           c.state == C_CHEER && c.t < 160 ? 1 : 0);
  }
  for (auto &k : S->kid) {
    if (k.state == K_HOME) continue;
    bool moving = k.state == K_FETCH || k.state == K_BACK || k.state == K_LEAVE || k.state == K_QUEUE;
    int arms = k.state == K_AIM ? 2 : (k.state == K_THROW && k.t < 8 ? 3 : 0);
    int dir = k.dir == 1 ? 1 : -1;
    int crouch = k.state == K_PICK && k.t > 3 && k.t < 14;
    person((int) k.x, (int) gy(k.x) + crouch, k.look, dir, true, moving, k.t, arms);
    if (k.state == K_AIM) put((int) k.x - 2 * dir, (int) gy(k.x) - 9, rgb(250, 250, 246));  // the plane held back
    if ((k.state == K_BACK || k.state == K_QUEUE) && !S->pl[k.plane].on) put((int) k.x + dir * 2, (int) gy(k.x) - 4, rgb(250, 250, 246));
  }
  // the dog
  if (S->dog_x > -6 && S->dog_x < W + 6) {
    int x = (int) S->dog_x, g = (int) gy(S->dog_x), run = fabsf(S->dog_vx) > 0.3f && (S->dog_t / 3) % 2;
    int d = S->dog_vx >= 0 ? 1 : -1;
    uint16_t c = mix(rgb(20, 16, 14), rgb(150, 100, 50), std::max(day, 0.15f)), dk = mix(rgb(10, 8, 8), rgb(100, 64, 30), std::max(day, 0.15f));
    rect(x - 2, g - 3, 4, 2, c);
    put(x + 2 * d, g - 4, c), put(x + 2 * d, g - 3, c), put(x + 3 * d, g - 3, dk);  // head
    put(x - 3 * d, g - 4 + run, c);  // tail
    put(x - 2 + run, g - 1, dk), put(x + 1 - run, g - 1, dk);
  }
  for (auto &p : S->pl)
    if (p.on) draw_plane(p);
  if (S->best_m > 0) {
    char t[20];
    snprintf(t, sizeof t, "BEST %dM", (int) lroundf(S->best_m));
    int w = (int) strlen(t) * 6 - 1;
    for (int y = 2; y < 13; y++)
      for (int x = W - w - 6; x < W - 2; x++) px[y * W + x] = (px[y * W + x] >> 2) & 0x39E7;
    text(W - w - 4, 4, t, rgb(255, 214, 80));
  }
}
}  // namespace planes
}  // namespace diorama
