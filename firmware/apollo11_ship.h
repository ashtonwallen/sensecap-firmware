// Apollo 11: the ships as line drawings, in the manner of the animation in Moonwalk One (NASA, 1970), which the film
// Apollo 11 (2019) drew its graphics from. ship_scene(t) draws whatever the spacecraft was doing at that second: the
// rocket losing its stages, the turn to fetch Eagle, the slow roll, every engine firing, the landing, the docking and the
// parachutes. It depends on nothing but the mission time, so a jump or a restart lands in the right place.
//
// Times: NASA's Apollo 11 timeline (SP-4029, Apollo by the Numbers) and, for the slow roll, what the crew reported. Sizes
// are the real ones in metres; the rocket is drawn 1.3 times as wide as it was, so that it isn't all outline.
#pragma once
#include "apollo11_draw.h"
#ifdef ESP_PLATFORM
#pragma GCC optimize("Os")  // from here on small matters more than fast: the lines themselves are drawn in apollo11_draw.h
#endif

namespace apollo11 {

constexpr double at(int h, int m, double s) { return h * 3600 + m * 60 + s; }

// ---- when the engines burned ------------------------------------------------------------------------------------------------
enum Engine : uint8_t { STAGE1, STAGE2, STAGE3, SERVICE, DESCENT_ENGINE, ASCENT_ENGINE, THRUSTERS };
struct Burn { double on, off; Engine engine; };
static const Burn BURNS[] = {
    {-6.4, at(0, 2, 41.63), STAGE1}, {at(0, 2, 44), at(0, 9, 8.22), STAGE2}, {at(0, 9, 12.2), at(0, 11, 39.33), STAGE3},
    {at(2, 44, 16.2), at(2, 50, 3), STAGE3}, {at(4, 40, 1.7), at(4, 40, 4.7), SERVICE}, {at(26, 44, 58.6), at(26, 45, 1.8), SERVICE},
    {at(75, 49, 50.4), at(75, 55, 47.9), SERVICE}, {at(80, 11, 36.8), at(80, 11, 53.6), SERVICE},
    {at(100, 39, 52.9), at(100, 40, 1.9), THRUSTERS}, {at(101, 36, 14), at(101, 36, 44), DESCENT_ENGINE},
    {at(102, 33, 5), at(102, 45, 41.4), DESCENT_ENGINE}, {at(124, 22, 0.8), at(124, 29, 15.7), ASCENT_ENGINE},
    {at(125, 19, 35), at(125, 20, 22), THRUSTERS}, {at(126, 17, 49.6), at(126, 18, 29.2), THRUSTERS},
    {at(127, 3, 51.8), at(127, 4, 14.5), THRUSTERS}, {at(127, 46, 9.8), at(127, 46, 38.2), THRUSTERS},
    {at(135, 23, 42.3), at(135, 26, 13.7), SERVICE}, {at(150, 29, 57.4), at(150, 30, 7.4), THRUSTERS}};
inline const Burn *burning(double t) {
  for (const Burn &b : BURNS)
    if (t >= b.on && t < b.off) return &b;
  return nullptr;
}
inline const Burn *next_burn(double t) {
  for (const Burn &b : BURNS)
    if (b.on > t) return &b;
  return nullptr;
}
inline bool burning(double t, Engine e) { const Burn *b = burning(t); return b && b->engine == e; }

// The slow roll that kept the Sun's heat even, three turns an hour.
static const Span ROLLS[] = {{39499, 86533}, {99359, 121677}, {128520, 197391}, {208800, 215700}, {217259, 262140},
                             {492746, 536760}, {553187, 637775}, {643260, 687120}};
inline bool rolling(double t) {
  for (const Span &s : ROLLS)
    if (t >= s.from && t < s.to) return true;
  return false;
}
struct Alarm { double t; const char *code; };
static const Alarm ALARMS[] = {{at(102, 38, 22), "1202"}, {at(102, 39, 2), "1202"}, {at(102, 42, 18), "1201"},
                               {at(102, 42, 43), "1202"}, {at(102, 42, 58), "1202"}};
inline const char *alarm_at(double t) {
  for (const Alarm &a : ALARMS)
    if (t >= a.t && t < a.t + 14) return a.code;
  return nullptr;
}

static const double STAGING1 = at(0, 2, 42.3), RING_OFF = at(0, 3, 12.3), TOWER_OFF = at(0, 3, 17.9), STAGING2 = at(0, 9, 9),
                    APART = at(3, 17, 4.6), DOCKED = at(3, 24, 3.7), EJECTED = at(4, 17, 3), UNDOCKED = at(100, 12, 0),
                    LEFT_COLUMBIA = at(100, 39, 52.9), TOUCHDOWN = at(102, 45, 39.9), FLAG_UP = at(110, 9, 43), LIFTOFF2 = at(124, 22, 0.8),
                    STATION = at(127, 52, 5), DOCKED2 = at(128, 3, 0), EAGLE_GONE = at(130, 9, 31.2), SM_GONE = at(194, 49, 12.7),
                    DROGUES = at(195, 12, 6.9), MAINS = at(195, 12, 57), UPRIGHT = at(195, 26, 15), COLLAR = at(195, 32, 0);

// Moments worth cutting to the drawing for.
inline bool eventful(double t) {
  static const struct { double from, to; } WHEN[] = {
      {-20, INSERTION + 20}, {TLI - 60, TLI_END + 20}, {APART - 20, DOCKED + 40}, {EJECTED - 20, EJECTED + 120},
      {UNDOCKED - 20, UNDOCKED + 700}, {LIFTOFF2 - 25, at(124, 29, 40)}, {STATION - 30, DOCKED2 + 40}, {EAGLE_GONE - 20, EAGLE_GONE + 90},
      {SM_GONE - 20, SM_GONE + 90}, {ENTRY - 30, SPLASH + 90}, {UPRIGHT - 10, UPRIGHT + 30}};
  for (const auto &w : WHEN)
    if (t >= w.from && t < w.to) return true;
  for (const Burn &b : BURNS)
    if (b.engine != THRUSTERS && t >= b.on - 30 && t < b.off + 15) return true;
  return false;
}

// ---- drawing with a pose -------------------------------------------------------------------------------------------------
// Along x is toward the nose, y to its left. deg turns the nose: 0 is right on the screen, 90 up.
struct Pose {
  float x, y, scale, c = 1, s = 0, zero = 0, fat = 1;  // zero: the point of the ship that stands at x, y
  P2 at(float u, float v) const {
    u = (u - zero) * scale, v *= scale * fat;
    return {x + u * c - v * s, y - u * s - v * c};
  }
  Pose moved(float u, float v, float turn = 0) const {  // the same ship part, pushed off along its own directions
    Pose q = *this;
    const P2 p = at(zero + u, v);
    q.x = p.x, q.y = p.y;
    const float a = atan2f(s, c) + turn / DEG;
    q.c = cosf(a), q.s = sinf(a);
    return q;
  }
};
inline Pose pose(float x, float y, float scale, float deg, float zero = 0, float fat = 1) {
  return {x, y, scale, cosf(deg / DEG), sinf(deg / DEG), zero, fat};
}
static constexpr float UP = 9e5f;  // in a list of points: lift the pen
template <int N> inline void lines(const Pose &q, const P2 (&p)[N], int c = CHALK, float wide = 2.6f) {
  P2 a{};
  bool down = false;
  for (const P2 &k : p) {
    if (k.x == UP) {
      down = false;
      continue;
    }
    const P2 b = q.at(k.x, k.y);
    if (down) stroke(a.x, a.y, b.x, b.y, c, wide);
    a = b, down = true;
  }
}
template <int N> inline void both(const Pose &q, const P2 (&p)[N], int c = CHALK, float wide = 2.6f) {  // and its mirror image
  P2 m[N];
  for (int i = 0; i < N; i++) m[i] = {p[i].x, -p[i].y};
  lines(q, p, c, wide), lines(q, m, c, wide);
}
template <int N> inline void hide(const Pose &q, const P2 (&p)[N]) {  // black inside, so that nothing shows through
  P2 m[N];
  for (int i = 0; i < N; i++) m[i] = q.at(p[i].x, p[i].y);
  fill(m, N, CLEAR);
}
inline void box(const Pose &q, float x0, float x1, float r0, float r1, int c = CHALK) {  // a cylinder, or a cone
  const P2 p[] = {{x0, -r0}, {x1, -r1}, {x1, r1}, {x0, r0}, {x0, -r0}};
  lines(q, p, c);
}
inline uint32_t cel = 0;       // which drawing this is: they change twelve times a second
inline bool lively = false;    // something in the scene moves
inline float flicker(int k) {
  uint32_t h = (cel * 2654435761u) ^ (k * 40503u + 0x9E37u);
  h ^= h >> 13, h *= 0x5BD1E995u, h ^= h >> 15;
  return (h & 1023) / 1023.0f;
}
// A nozzle from its throat at x0 to its mouth at x1. Burning, it turns red and throws a few strokes of flame.
inline void nozzle(const Pose &q, float x0, float x1, float r0, float r1, float y, bool on, float flame) {
  const P2 p[] = {{x0, y - r0}, {x1, y - r1}, {x1, y + r1}, {x0, y + r0}, {x0, y - r0}};
  lines(q, p, on ? FIRE : CHALK, on ? 2.8f : 2.4f);
  if (!on) return;
  lively = true;
  const float d = x1 < x0 ? -1 : 1;
  for (int i = -1; i <= 1; i++) {
    const float a = flame * (i ? 0.45f : 0.7f) + flame * 0.35f * flicker(i + 5 + (int) (y * 7)), from = r1 * 0.35f;
    const P2 u = q.at(x1 + d * from, y + i * r1 * 0.72f), v = q.at(x1 + d * (from + a), y + i * r1 * 0.95f);
    stroke(u.x, u.y, v.x, v.y, FIRE, 2);
  }
}

// ---- the Saturn V, in metres from its engines' level ---------------------------------------------------------------------------
enum : int { S1 = 1, BETWEEN = 2, S2 = 4, S4 = 8, NOSE = 16, TOWER = 32, ALL = 63 };
static constexpr float R1 = 5.05f, R3 = 3.3f, RC = 1.95f;
inline void first_stage(const Pose &q, bool on, bool middle) {
  for (int i = -1; i <= 1; i++) nozzle(q, 2.5f, -2, 0.7f, 1.5f, i * 3.4f, on && (i || middle), 14);
  box(q, 2.5f, 42, R1, R1);
  static const P2 FIN[] = {{11, R1}, {5, 8.3f}, {1, 8.3f}, {2.5f, R1}}, BANDS[] = {{16, -R1}, {16, R1}, {UP, 0}, {29, -R1}, {29, R1}};
  both(q, FIN), lines(q, BANDS);
}
inline void second_stage(const Pose &q, bool on, bool middle, bool ring) {
  if (!ring)
    for (int i = -1; i <= 1; i++) nozzle(q, 47.5f, 44, 0.5f, 1.3f, i * 3.1f, on && (i || middle), 10);
  box(q, 47.5f, 61, R1, R1), box(q, 61, 66.9f, R1, R3);
}
inline void third_stage(const Pose &q, bool on, bool bare) {  // bare: its engine is out in the open
  if (bare) nozzle(q, 67.6f, 64, 0.5f, 1.5f, 0, on, 9), box(q, 67.6f, 70, 0.9f, R3);
  box(q, bare ? 70 : 66.9f, 85.6f, R3, R3);
}
static const P2 CONE[] = {{98.7f, RC}, {101.6f, 0.75f}, {102.1f, 0}};
inline void front(const Pose &q, bool tower) {  // the adapter with Eagle inside, and Columbia
  box(q, 85.6f, 94.1f, R3, RC), box(q, 94.1f, 98.7f, RC, RC), both(q, CONE);
  if (tower) {
    static const P2 T[] = {{101, 0.9f}, {105.6f, 0.4f}, {110, 0.4f}, {111.5f, 0}};
    both(q, T, CHALK, 2);
  }
}
inline void saturn(const Pose &q, int parts, double t) {
  if (parts & S1) first_stage(q, burning(t, STAGE1), t < at(0, 2, 15.2));
  if (parts & BETWEEN) box(q, 42, 47.5f, R1, R1);
  if (parts & S2) second_stage(q, burning(t, STAGE2), t < at(0, 7, 40.6), parts & BETWEEN);
  if (parts & S4) third_stage(q, burning(t, STAGE3), !(parts & S2));
  if (parts & NOSE) front(q, parts & TOWER);
}

// ---- Columbia: the two modules meet at 0 -----------------------------------------------------------------------------------------
static const P2 CAPSULE[] = {{0, RC}, {2.9f, 0.72f}, {3.4f, 0.55f}, {3.4f, -0.55f}, {2.9f, -0.72f}, {0, -RC}, {0, RC}};
static const P2 SERVICE_BOX[] = {{-4.6f, -RC}, {0, -RC}, {0, RC}, {-4.6f, RC}};
inline void puffs(const Pose &q, float x, float r) {  // the small thrusters on its sides
  lively = true;
  for (int i = 0; i < 4; i++) {
    const float side = i & 1 ? 1 : -1, d = i & 2 ? 1 : -1;
    const P2 u = q.at(x + d * 0.7f, side * (r + 0.45f)), v = q.at(x + d * (1.3f + 0.9f * flicker(i)), side * (r + 0.7f));
    stroke(u.x, u.y, v.x, v.y, FIRE, 2);
  }
}
inline void columbia(const Pose &q, bool engine, bool service = true, float roll = 0, bool thrusters = false) {
  hide(q, CAPSULE);
  if (service) {
    hide(q, SERVICE_BOX);
    nozzle(q, -4.6f, -7.2f, 0.5f, 1.35f, 0, engine, 6);
    box(q, -4.6f, 0, RC, RC);
    for (int i = 0; i < 4; i++) {  // the four thruster blocks go round as it rolls
      const float a = roll + i * 1.5708f;
      if (cosf(a) < -0.05f) continue;
      const P2 u = q.at(-2.0f, RC * sinf(a)), v = q.at(-1.1f, RC * sinf(a));
      stroke(u.x, u.y, v.x, v.y, CHALK, 2.2f);
    }
    if (thrusters) puffs(q, -1.5f, RC);
  }
  lines(q, CAPSULE);
}

// ---- Eagle: footpads at 0, the hatch to Columbia at 6.8 ---------------------------------------------------------------------------
static const P2 CABIN[] = {{3.5f, 1.3f}, {3.9f, 2.0f}, {5.5f, 2.0f}, {6.3f, 1.2f}, {6.3f, -1.15f}, {5.85f, -1.75f}, {5.1f, -1.75f},
                           {5.1f, -2.3f}, {4.2f, -2.3f}, {4.2f, -1.5f}, {3.5f, -1.2f}, {3.5f, 1.3f}};
static const P2 HATCH[] = {{6.3f, -0.45f}, {6.8f, -0.45f}, {6.8f, 0.45f}, {6.3f, 0.45f}};
static const P2 BASE[] = {{1.8f, -2.1f}, {3.5f, -2.1f}, {3.5f, 2.1f}, {1.8f, 2.1f}, {1.8f, -2.1f}};
inline void eagle(const Pose &q, bool base, bool cabin, bool on, bool folded = false, bool thrusters = false) {
  if (base) {
    hide(q, BASE);
    nozzle(q, 1.8f, 0.85f, 0.35f, 0.8f, 0, on, 4.5f);
    static const P2 OUT[] = {{3.3f, 2.1f}, {0.1f, 4.4f}, {UP, 0}, {1.9f, 2.1f}, {1.25f, 3.55f}, {UP, 0}, {0, 3.9f}, {0, 4.9f}},
                    IN[] = {{3.3f, 2.1f}, {0.6f, 2.75f}, {0.6f, 2.2f}};
    if (folded) both(q, IN);
    else both(q, OUT);
    lines(q, BASE);
  } else if (cabin) {
    nozzle(q, 3.5f, 2.9f, 0.3f, 0.6f, 0, on, 3.5f);
  }
  if (cabin) {
    hide(q, CABIN), lines(q, CABIN), lines(q, HATCH);
    if (thrusters) puffs(q, 4.9f, 2.1f);
  }
}
// Eagle on Columbia's nose, upside down against it. q is Columbia's pose.
inline Pose on_nose(const Pose &q, float gap = 0, float turn = 0) {
  Pose e = q.moved(0, 0, 180);
  const P2 p = q.at(3.4f + gap + 6.8f - 3.4f, 0);  // its middle
  e.x = p.x, e.y = p.y, e.zero = 3.4f;
  const float a = atan2f(e.s, e.c) + turn / DEG;
  e.c = cosf(a), e.s = sinf(a);
  return e;
}

// ---- grounds ------------------------------------------------------------------------------------------------------------------------
static const int TOP = 96, LOW = 289;     // the rows drawings may use
inline void horizon(float y, int c, float r = 1000, bool dashed = false) {  // the edge of a world below
  float x0 = -4, y0 = y + r - sqrtf(r * r - 244 * 244);
  Dashes d{10, 9, c, 2.2f, 1};
  for (int i = 1; i <= 24; i++) {
    const float x = -4 + i * 488 / 24.0f, yy = y + r - sqrtf(r * r - (x - 240) * (x - 240));
    if (dashed) d.to(x, yy);
    else stroke(x0, y0, x, yy, c, 3.2f);
    x0 = x, y0 = yy;
  }
}
inline float ease(double x) { const float v = (float) std::max(0.0, std::min(1.0, x)); return v * v * (3 - 2 * v); }
inline void tag(float x, float y, const char *s, int c = GREY) { write(SMALL, (int) x, (int) y, s, c, 1); }

inline void astronaut(float x, float y, float h, float step, bool away) {  // standing at x with his boots at y
  const float w = h * 0.3f, d = away ? -1 : 1, k = h * 0.11f * step;
  const auto line = [&](float a, float b, float c, float e) { stroke(x + a * d, y - b, x + c * d, y - e, CHALK, 1.8f, 0.6f); };
  ring(x, y - h * 0.86f, h * 0.13f, CHALK, 1.8f, 0, 360, 0.6f);
  line(-w * 0.45f, h * 0.7f, w * 0.45f, h * 0.7f), line(w * 0.45f, h * 0.7f, w * 0.4f, h * 0.36f), line(w * 0.4f, h * 0.36f, -w * 0.4f, h * 0.36f);
  line(-w * 0.4f, h * 0.36f, -w * 0.45f, h * 0.7f);
  line(-w * 0.5f, h * 0.78f, -w * 0.95f, h * 0.78f), line(-w * 0.95f, h * 0.78f, -w * 0.95f, h * 0.42f), line(-w * 0.95f, h * 0.42f, -w * 0.45f, h * 0.42f);
  line(-w * 0.2f, h * 0.36f, -w * 0.3f - k, 0), line(w * 0.2f, h * 0.36f, w * 0.35f + k, 0), line(w * 0.4f, h * 0.64f, w * 0.95f, h * 0.45f);
}
inline void flag(float x, float y, float fall) {  // fall: 0 standing, 1 down
  const float a = (90 - 88 * fall) / DEG, c = cosf(a), s = sinf(a);
  const auto p = [&](float u, float v) { return P2{x + u * c + v * s, y - u * s + v * c}; };
  const P2 k[] = {p(0, 0), p(34, 0), p(34, 20), p(21, 20), p(21, 0)};
  for (int i = 0; i < 4; i++) stroke(k[i].x, k[i].y, k[i + 1].x, k[i + 1].y, CHALK, 1.8f, 0.6f);
  const P2 u = p(27.5f, 0), v = p(27.5f, 20);
  stroke(u.x, u.y, v.x, v.y, CHALK, 1.2f, 0);
}

// ---- the shots -----------------------------------------------------------------------------------------------------------------------
// On the pad and going up past the tower. The rocket is 111 metres, the tower 120.
inline void shot_pad(double t, float up_m) {
  const float k = 1.58f, ground = 284;
  const Pose q = pose(232, ground - 5 - up_m * k, k, 90, 0, 1.35f);
  stroke(20, ground, 460, ground, EARTH, 2.6f);
  const float away = ease((t + 1) / 2.5) * 9, x0 = 160, x1 = 182;
  stroke(x0, ground, x0, ground - 182, CHALK, 2), stroke(x1, ground, x1, ground - 182, CHALK, 2);
  for (int i = 0; i < 9; i++) {
    const float a = ground - i * 20.2f, b = a - 20.2f;
    stroke(x0, b, x1, b, CHALK, 1.6f, 0.6f), stroke(i & 1 ? x0 : x1, a, i & 1 ? x1 : x0, b, CHALK, 1.4f, 0.5f);
    if (i == 7 && t > -300) continue;                 // the crew's arm swung away five minutes before
    stroke(x1, b + 6, x1 + 34 - away * 3.2f, b + 6, CHALK, 1.8f, 0.6f);
  }
  stroke(x0 + 11, ground - 182, x0 + 11, ground - 187, CHALK, 1.6f, 0.6f);
  saturn(q, ALL, t);
}
// Climbing. tilt: how far its nose is above the horizon.
inline void shot_climb(double t, float tilt) {
  int parts = ALL;
  if (t >= STAGING1) parts &= ~S1;
  if (t >= RING_OFF) parts &= ~BETWEEN;
  if (t >= TOWER_OFF) parts &= ~TOWER;
  if (t >= STAGING2) parts &= ~S2;
  // three cuts: the whole rocket, then closer as it gets shorter
  const float tail = t < STAGING1 + 14 ? -15 : t < STAGING2 + 12 ? 32 : 55, nose = t < TOWER_OFF + 12 ? 112 : 103;
  const float s = std::max(0.02f, sinf(tilt / DEG)), c = std::max(0.02f, cosf(tilt / DEG));
  const float length = std::min(330.0f, std::min(168 / s, 420 / c)), k = length / (nose - tail);
  const Pose q = pose(240, 191, k, tilt, (nose + tail) / 2, 1.3f);
  const auto falls = [&](double since, float a, float b) { const float d = (float) (t - since); return a * d + b * d * d; };
  if (t >= STAGING1 && t < STAGING1 + 14) {
    Pose p = q.moved(-falls(STAGING1, 2.5f, 1.3f), -falls(STAGING1, 0, 0.1f), (float) (t - STAGING1) * 1.5f);
    first_stage(p, false, false), lively = true;
  }
  if (t >= RING_OFF && t < RING_OFF + 12) box(q.moved(-falls(RING_OFF, 2, 0.9f), 0, (float) (t - RING_OFF) * 3), 42, 47.5f, R1, R1), lively = true;
  if (t >= TOWER_OFF && t < TOWER_OFF + 8) {
    const Pose p = q.moved(falls(TOWER_OFF, 4, 5), falls(TOWER_OFF, 0, 1.1f), (float) (t - TOWER_OFF) * 2);
    static const P2 T[] = {{101, 0.9f}, {105.6f, 0.4f}, {110, 0.4f}, {111.5f, 0}};
    both(p, T, CHALK, 2), lively = true;
  }
  if (t >= STAGING2 && t < STAGING2 + 12) second_stage(q.moved(-falls(STAGING2, 2, 0.8f), 0, (float) (t - STAGING2)), false, false, false), lively = true;
  saturn(q, parts, t);
}
// Turning round to fetch Eagle out of the third stage.
inline void shot_fetch(double t) {
  const float k = 7.1f;
  const Pose q = pose(240, 190, k, 0, 94.5f, 1.1f);
  const double d = t - APART;
  const bool out = t >= EJECTED;
  const float leave = out ? (float) std::min(40.0, (t - EJECTED) * 0.25) : 0;
  const float top = 92;                                          // where Eagle's hatch is
  const float x = d < 215 ? 98.7f + 19 * ease(d / 75) : 117.7f - (117.7f - top - 3.4f) * ease((t - APART - 215) / (DOCKED - APART - 215));
  const float turn = 180 * ease((d - 70) / 130);
  third_stage(q, false, true);
  if (d < 150) {                                                 // the adapter's panels
    const float w = (float) d, away = w * 0.25f + w * w * 0.004f;
    for (int i = -1; i <= 1; i += 2) {
      static const P2 PANEL[] = {{85.6f, 0.2f}, {94.1f, 0.2f}, {94.1f, 2.4f}, {85.6f, 3.1f}, {85.6f, 0.2f}};
      P2 m[5];
      for (int j = 0; j < 5; j++) m[j] = {PANEL[j].x, PANEL[j].y * i};
      Pose p = q.moved(-4.7f + away * 0.5f, i * (1 + away), i * (20 + w * 0.8f));
      p.zero = 89.8f;
      lines(p, m);
    }
  }
  Pose e = q;
  e.zero = 0;
  const P2 foot = q.at(85.2f + leave, 0);
  e.x = foot.x, e.y = foot.y;
  eagle(e, true, true, false, t < EJECTED + 60);
  const P2 c = q.at(x + leave, 0);
  columbia(pose(c.x, c.y, k, turn, 0, 1.1f), false, true, 0, !out && d > 2 && d < 75 && fmod(d, 9) < 1);
  lively = lively || t < DOCKED || (out && leave < 40);
}
// Columbia and Eagle joined, on the way or round the Moon; then Columbia alone.
inline void shot_cruise(double t, bool two, bool cabin_only) {
  const bool on = burning(t, SERVICE), small = burning(t, THRUSTERS), moon = t > LOI - 400 && t < TEI_END + 300;
  if (rolling(t)) {  // upright, as the film had it, with an arrow round the waist
    lively = true;
    const float k = two ? 9.8f : 13.5f, turn = (float) fmod(t, 24) / 24 * 6.2832f;  // drawn fifty times as fast as it was
    const Pose q = pose(240, two ? 216 : 196, k, 90);
    const float y = q.y + 2.3f * k, rx = 4.3f * k, ry = 1.05f * k;
    const auto arc = [&](float a0, float a1, float wide) {
      for (int i = 0; i < 14; i++) {
        const float a = (a0 + (a1 - a0) * i / 14) / DEG, b = (a0 + (a1 - a0) * (i + 1) / 14) / DEG;
        stroke(240 + rx * cosf(a), y - ry * sinf(a), 240 + rx * cosf(b), y - ry * sinf(b), CHALK, wide, 0);
      }
    };
    arc(0, 180, 5.5f);                                          // behind the ship
    if (two) eagle(on_nose(q), true, true, false, false);
    columbia(q, false, true, turn);
    arc(180, 318, 6.5f);                                        // and in front of it, to the arrow's head
    const float a = 322 / DEG, hx = 240 + rx * cosf(a), hy = y - ry * sinf(a), ux = -rx * sinf(a), uy = -ry * cosf(a), ul = sqrtf(ux * ux + uy * uy);
    const float tx = ux / ul, ty = uy / ul;
    const P2 head[] = {{hx + tx * 13, hy + ty * 13}, {hx - tx * 5 - ty * 10, hy - ty * 5 + tx * 10}, {hx - tx * 5 + ty * 10, hy - ty * 5 - tx * 10}};
    fill(head, 3, CHALK);
    for (int i = 0; i < 3; i++) stroke(head[i].x, head[i].y, head[(i + 1) % 3].x, head[(i + 1) % 3].y, CHALK, 1.4f, 0.5f);
    return;
  }
  // slowing down takes the engine pointing ahead: to the right is the way it flies
  const bool backwards = (t > LOI - 900 && t < LOI_END + 120) || (t > at(80, 5, 0) && t < at(80, 13, 0));
  const float deg = backwards ? 180 : 0, k = two ? (cabin_only ? 13.5f : 12) : 17, y = moon ? 176 : 190;
  const float mid = two ? (cabin_only ? 0.2f : 1.5f) : -1.9f;
  if (moon) horizon(262, MOON);
  const Pose q = pose(240, y, k, deg, mid);
  if (two) eagle(on_nose(q), !cabin_only, true, false, false);
  columbia(q, on, true, 0, small);
}
// Eagle leaves Columbia, turns once to be looked at, and they part.
inline void shot_undock(double t) {
  const double d = t - UNDOCKED, e = std::max(0.0, t - LEFT_COLUMBIA);
  horizon(266, MOON);
  const float k = 10, gap = 9 * ease(d / 280) + (float) (e * 0.35);
  const Pose q = pose(150 - (float) e * 1.6f, 178, k, 0);
  eagle(on_nose(q, gap, 360 * ease((d - 420) / 300)), true, true, false);
  columbia(q, false, true, 0, burning(t, THRUSTERS));
  lively = lively || d < 740 || (e > 0 && e < 120);
  if (d > 60) tag(q.x - 10, 232, "Columbia");
  if (d > 60) tag(on_nose(q, gap).x, 232, "Eagle");
}
inline void shot_eagle(double t) {  // alone over the Moon, before the landing
  horizon(262, MOON);
  const bool slowing = t > at(101, 30, 0);  // its engine faces the way it flies
  eagle(pose(240, 186, 11.5f, slowing ? 180 : 90, 3.4f), true, true, burning(t, DESCENT_ENGINE));
}
// On the surface. The crew walk about while they are outside; the flag stands from when it was planted.
inline void shot_surface(double t) {
  const float k = 13.5f, ground = 268;
  horizon(ground, MOON, 1500);
  const double up = t - LIFTOFF2;
  const float rise = up > 0 ? (float) (0.85 * up * up) : 0;
  const Pose q = pose(196, ground - 2, k, 90);
  eagle(q, true, false, false);
  eagle(pose(196, ground - 2 - rise * k, k, 90), false, true, up > 0), lively = lively || up > 0;
  if (t >= FLAG_UP) flag(338, ground + 2, ease((up - 0.8) / 1.2));
  const auto walk = [&](double from, double to, float x, float range, int seed) {
    if (t < from || t >= to) return;
    lively = true;
    const double u = t / 7 + seed * 2.1;                        // stands for a while, then a few hops
    const float a = (float) (fmod(seed * 0.37 + floor(u) * 0.618, 1.0)), b = (float) (fmod(seed * 0.37 + (floor(u) + 1) * 0.618, 1.0));
    const float go = ease((u - floor(u) - 0.55) / 0.4), px = x + range * (a + (b - a) * go);
    const bool moves = go > 0 && go < 1;
    const float hop = moves ? fabsf(sinf(go * 9.4f)) : 0;
    astronaut(px, ground - 1 + (px - 240) * (px - 240) / 3000 - hop * 5, 26, hop, b < a);
  };
  walk(at(109, 24, 15), at(111, 37, 32), 270, 150, 1);          // Armstrong
  walk(at(109, 43, 16), at(111, 29, 39), 360, 80, 2);           // Aldrin
}
// Eagle's upper half climbing, then hunting for Columbia.
inline void shot_ascent(double t) {
  const bool on = burning(t, ASCENT_ENGINE);
  horizon(262, MOON);
  eagle(pose(240, 172, 19, on ? std::max(12.0f, 90 - (float) (t - LIFTOFF2 - 8) * 1.1f) : 20, 4.9f), false, true, on, false, burning(t, THRUSTERS));
}
inline void shot_meet(double t) {
  horizon(266, MOON);
  const float gap = t < STATION ? 5 + 9 * (1 - ease((t - at(127, 44, 0)) / 480)) : 5 * (1 - ease((t - at(128, 0, 0)) / 178));
  const float k = 13;
  const Pose q = pose(168, 178, k, 0);
  Pose e = on_nose(q, gap);
  eagle(e, false, true, false, false, t > at(127, 46, 9) && t < at(127, 46, 38));
  columbia(q, false);
  tag(150, 212, "Columbia"), tag(e.x, 212, "Eagle");
  lively = lively || gap > 0.01f;
}
inline void shot_let_go(double t) {  // Eagle is left in orbit
  const double d = t - EAGLE_GONE;
  horizon(262, MOON);
  const Pose q = pose(220, 176, 13.5f, 0);
  eagle(on_nose(q, (float) (d * 0.1 + d * d * 0.0008)), false, true, false);
  columbia(q, false), lively = true;
}
// Home: the service module goes, the heat shield comes first, then the parachutes.
inline void chute(float x, float y, float r, float fx, float fy) {
  P2 a{};
  for (int i = 0; i <= 12; i++) {
    const float w = (180 - i * 15) / DEG;
    const P2 b{x + r * cosf(w), y - r * 0.62f * sinf(w)};
    if (i) stroke(a.x, a.y, b.x, b.y, FIRE, 2.4f);
    a = b;
  }
  stroke(x - r, y, x + r, y, FIRE, 2);
  stroke(x - r, y, fx, fy, FIRE, 1.8f, 0.6f), stroke(x + r, y, fx, fy, FIRE, 1.8f, 0.6f);
}
inline void waves(float y, float move) {
  for (int row = 0; row < 3; row++) {
    Dashes d{row ? 26.0f - row * 6 : 1e6f, row ? 30.0f + row * 14 : 1, EARTH, row ? 1.8f : 2.6f, 0.8f};
    for (int x = -6; x <= 486; x += 8)
      d.to(x, y + row * 9 + (3.2f - row * 0.8f) * sinf(x * (0.03f + row * 0.012f) + move * (row & 1 ? -1.3f : 1)));
  }
}
inline void shot_home(double t) {
  const float k = 15;
  if (t < SM_GONE + 240) {
    const float d = (float) std::max(0.0, t - SM_GONE);
    const Pose q = pose(262, 190, k, 0);
    Pose s = q.moved(-(d * 0.12f + d * d * 0.0015f), 0);
    nozzle(s, -4.6f, -7.2f, 0.5f, 1.35f, 0, false, 0), box(s, -4.6f, 0, RC, RC);
    columbia(q, false, false), lively = d > 0;
  } else if (t < ENTRY - 10) {
    columbia(pose(240, 190, 20, 155 * ease((t - SM_GONE - 240) / 200), 1.3f), false, false), lively = t < SM_GONE + 440;
  } else if (t < DROGUES) {
    const double d = t - ENTRY;
    const float heat = ease(d / 40) * (1 - ease((d - 330) / 90)), turn = 155 - 65 * ease((d - 330) / 120);
    const Pose q = pose(262, 200, 17, turn, 1.0f);
    for (int i = -4; i <= 4 && heat > 0.02f; i++) {             // the air it has heated streams round it
      const float y = i * 0.58f, from = -0.55f - 0.05f * i * i * 0 + 0.045f * i * i, n = (4 + 5 * flicker(i + 20)) * heat;
      const P2 a = q.at(from, y * 1.05f), b = q.at(from + 1.8f, y * 1.45f), c = q.at(from + 1.8f + n, y * 1.55f);
      if (abs(i) >= 3) stroke(a.x, a.y, b.x, b.y, FIRE, 2.2f), stroke(b.x, b.y, c.x, c.y, FIRE, 2.2f);
    }
    if (heat > 0.02f) {
      P2 a{};
      for (int i = -6; i <= 6; i++) {
        const P2 b = q.at(-0.75f - 0.12f * flicker(i + 40) + 0.018f * i * i, i * 0.37f);
        if (i > -6) stroke(a.x, a.y, b.x, b.y, FIRE, 3);
        a = b;
      }
      lively = true;
    }
    columbia(q, false, false);
  } else if (t < SPLASH) {
    const float sway = 5 * sinf((float) t * 0.9f), below = t > SPLASH - 24 ? 24 * (1 - ease((t - SPLASH + 24) / 24)) : 40;
    const float y = 250, x = 240 + sway;
    if (below < 30) waves(268 + below, (float) t * 2);
    const Pose q = pose(x, y, 8.5f, 90);
    const P2 nose = q.at(3.4f, 0);
    if (t < MAINS) chute(nose.x - 22 + sway, 158, 15, nose.x, nose.y), chute(nose.x + 22 + sway, 154, 15, nose.x, nose.y);
    else {
      const float o = 0.35f + 0.65f * ease((t - MAINS) / 9);
      chute(nose.x - 74 * o + sway, 146, 37 * o, nose.x, nose.y), chute(nose.x + 74 * o + sway, 146, 37 * o, nose.x, nose.y);
      chute(nose.x + sway, 138, 40 * o, nose.x, nose.y);
    }
    columbia(q, false, false), lively = true;
  } else {
    const float bob = 3 * sinf((float) t * 1.1f), tip = 4 * sinf((float) t * 0.7f);
    const bool over = t < UPRIGHT;                              // it went in and turned over, and righted itself on three floats
    const Pose q = pose(240, 222 + bob, 17, (over ? 250 : 90) + tip, 1.4f);
    if (!over) {
      const P2 n = q.at(3.5f, 0);
      for (int i = -1; i <= 1; i++) ring(n.x + i * 21, n.y - (i ? 6 : 13), 11.5f, CHALK, 2.2f);
      if (t >= COLLAR) {
        const P2 a = q.at(0.55f, -2.5f), b = q.at(0.55f, 2.5f);
        stroke(a.x, a.y, b.x, b.y, MOON, 7, 0.6f);
      }
    }
    columbia(q, false, false), waves(240, (float) t * 1.6f), lively = true;
  }
}

// Eagle coming down. Far up, its path is drawn against its height, each mark ten times the one below; from 600 feet it is
// seen close to, with the height drawn shorter than it was.
inline float pitch_down(double t) {  // where its roof points: back along the way at first, straight up at the end
  static const struct { double t; float deg; } P[] = {{at(102, 33, 5), 180}, {at(102, 39, 31), 162}, {at(102, 41, 32), 146},
                                                      {at(102, 41, 48), 124}, {at(102, 42, 50), 110}, {at(102, 43, 25), 96}, {at(102, 43, 50), 90}};
  for (int i = 1; i < 7; i++)
    if (t < P[i].t) return P[i - 1].deg + (P[i].deg - P[i - 1].deg) * (float) std::max(0.0, (t - P[i - 1].t) / (P[i].t - P[i - 1].t));
  return 90;
}
static const double CLOSE_UP = at(102, 43, 11);
inline float path_y(float feet) { return 266 - 146 * log10f((feet + 12) / 12) / log10f(50012 / 12.0f); }
inline void shot_landing(double t) {
  const bool on = burning(t, DESCENT_ENGINE);
  if (t < CLOSE_UP) {
    const double a = DESCENT[0].t - 20;
    const auto across = [&](double u) { return 96 + 330 * (float) ((u - a) / (CLOSE_UP - a)); };
    stroke(0, 268, 480, 268, MOON, 3);
    static const int MARKS[] = {100, 1000, 10000, 50000};
    for (int m : MARKS) {
      char s[16];
      if (m >= 1000) snprintf(s, sizeof(s), "%d,000", m / 1000); else snprintf(s, sizeof(s), "%d ft", m);
      const float y = path_y(m);
      write(SMALL, 66, (int) y - 12, s, DIM, 2), stroke(72, y, 84, y, DIM, 1.4f, 0);
    }
    stroke(84, path_y(50000), 84, 266, DIM, 1.4f, 0);
    Dashes d{9, 6, CHALK, 2.4f, 0.8f};
    for (double u = a; u < t; u += 5) d.to(across(u), path_y(eagle_feet(u)));
    const float x = across(std::max(a, t)), y = path_y(eagle_feet(t));
    Pose q = pose(x, y, 6, pitch_down(t), 3.4f);
    fill(std::initializer_list<P2>{{x - 22, y - 24}, {x + 22, y - 24}, {x + 22, y + 24}, {x - 22, y + 24}}.begin(), 4, CLEAR);
    eagle(q, true, true, on);
    return;
  }
  const float ground = 270, k = 10.5f, feet = eagle_feet(t), y = ground - 2 - 78 * sqrtf(feet / 600);
  horizon(ground, MOON, 1500);
  if (on && feet < 80)
    for (int i = 0; i < 8; i++) {                               // dust, blown out flat along the ground
      const float side = i & 1 ? 1 : -1, a = 14 + 90 * flicker(i * 3 + 60), l = 10 + 26 * flicker(i * 5 + 80), up = 2 + 6 * flicker(i * 7);
      stroke(240 + side * (a + 20), ground - up, 240 + side * (a + 20 + l), ground - up - 2, MOON, 1.4f, 0.4f);
    }
  eagle(pose(240, y, k, pitch_down(t), 0), true, true, on);
}

// ---- which shot ------------------------------------------------------------------------------------------------------------------------
// tilt: how steeply the ship climbs over the ground, in degrees; day: the Sun is up below.
inline void ship_scene(double t, float tilt, bool day) {
  lively = false, clip0 = TOP, clip1 = LOW;
  if (t < 11) shot_pad(t, t < 0.6 ? 0 : (float) (1.05 * (t - 0.6) * (t - 0.6)));  // it was slow to leave the pad
  else if (t < INSERTION) shot_climb(t, std::max(tilt, 26 * (float) (1 - t / INSERTION)));
  else if (t < APART) {                                         // round the Earth, and off to the Moon
    if (t < TLI_END + 600) horizon(264, day ? EARTH : DIM, 1000, !day);
    const Pose q = pose(240, 180, 330 / 41.0f, 0, 82.5f, 1.2f);
    saturn(q, S4 | NOSE, t);
  } else if (t < EJECTED + 160) shot_fetch(t);
  else if (t < UNDOCKED) shot_cruise(t, true, false);
  else if (t < LEFT_COLUMBIA + 120) shot_undock(t);
  else if (t < DESCENT[0].t - 20) shot_eagle(t);
  else if (t < TOUCHDOWN + 25) shot_landing(t);
  else if (t < LIFTOFF2 + 5) shot_surface(t);
  else if (t < at(127, 44, 0)) shot_ascent(t);
  else if (t < DOCKED2) shot_meet(t);
  else if (t < EAGLE_GONE) shot_cruise(t, true, true);
  else if (t < EAGLE_GONE + 150) shot_let_go(t);
  else if (t < SM_GONE) shot_cruise(t, false, false);
  else shot_home(t);
  clip0 = 0, clip1 = H;
}

// ---- the title --------------------------------------------------------------------------------------------------------------------------
// APOLLO 11 in letters of two lines each, drawn on from left to right. much: how much of it is drawn, 0 to 1.
inline void draw_title(float cy, float much) {
  const float h = 56, w = 8, top = cy - h / 2, low = cy + h / 2, r = h / 2;
  float x = 69;
  const float edge = 40 + 420 * much;  // nothing is drawn to the right of this yet
  const auto line = [&](float x0, float y0, float x1, float y1) {
    if (x0 > x1) std::swap(x0, x1), std::swap(y0, y1);
    if (x0 >= edge) return;
    if (x1 > edge) y1 = y0 + (y1 - y0) * (edge - x0) / std::max(0.01f, x1 - x0), x1 = edge;
    stroke(x0, y0, x1, y1, CHALK, 1.7f, 0.8f);
  };
  const auto curve = [&](float cx, float yy, float rr, float a0, float a1) {
    for (int i = 0; i < 24; i++) {
      const float a = (a0 + (a1 - a0) * i / 24) / DEG, b = (a0 + (a1 - a0) * (i + 1) / 24) / DEG;
      line(cx + rr * cosf(a), yy - rr * sinf(a), cx + rr * cosf(b), yy - rr * sinf(b));
    }
  };
  const auto upright = [&](float at_x) { line(at_x, top, at_x, low), line(at_x + w, top, at_x + w, low); };
  const auto o = [&]() { curve(x + r, cy, r, 180, -180), curve(x + r, cy, r - w, 180, -180), x += 2 * r + 9; };
  const auto l = [&]() { upright(x), line(x + w, low - w, x + 29, low - w), line(x, low, x + 29, low), x += 36; };
  // A
  const float lean = 23;
  line(x, low, x + lean, top), line(x + w, low, x + lean + 2, top + 10), line(x + lean, top, x + 2 * lean, low), line(x + lean + 2, top + 10, x + 2 * lean - w, low);
  x += 2 * lean + 9;
  // P
  upright(x), line(x, top, x + 15, top), line(x + w, top + w, x + 15, top + w), line(x + w, top + 32, x + 15, top + 32), line(x + w, top + 32 - w, x + 15, top + 32 - w);
  curve(x + 15, top + 16, 16, 90, -90), curve(x + 15, top + 16, 16 - w, 90, -90);
  x += 38;
  o(), l(), l(), o();
  x += 16;
  upright(x), upright(x + 20);
}

}  // namespace apollo11
