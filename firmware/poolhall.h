// A local race to five. The shot planner chooses an aim point, then the balls
// alone decide the first contact, rails, pocketed balls and next turn.
#pragma once
#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"
#include "esphome/core/preferences.h"
#include <cstdio>

namespace poolhall {
static_assert(px::W == 240 && px::SCALE == 2);
constexpr float L = 13, R = 227, T = 45, B = 152, MID = 120, BALL_RADIUS = 2.45f;
constexpr float PX[6] = {L, MID, R, R, MID, L}, PY[6] = {T, T, T, B, B, B};
constexpr uint32_t KEY = 0x504F4C01;
enum Stage : uint8_t { AIM, ROLL, RACK_END };
enum Intent : uint8_t { BREAK, CUT, SAFETY, KICK };
enum Result : uint8_t { POT, MISS, FOUL, SCRATCH, RACK_WIN };
struct Ball {
  float x, y, vx, vy;
  bool up;
};
struct Record {
  uint8_t player, target, result, count;
};
struct Match {
  uint32_t key, racks, wins[2], shots[2], pots[2], fouls[2];
  Ball balls[10];
  Record events[8];
  float aimx, aimy, power;
  uint16_t frames, mask, rails;
  uint8_t player, score[2], stage, intent, target, first, logsize;
  bool hand, after_rail;
};
inline Match s{};
inline esphome::ESPPreferenceObject pref;
inline uint32_t saved = 0;
constexpr int ART_TOP = 32, ART_ROWS = 134;
inline uint16_t *table_art = nullptr;
inline bool sheet = false;
constexpr const char *NAMES[2] = {"VALE", "ROWAN"};
constexpr uint32_t PIGMENT[10] = {0xf9f0cf, 0xf1c24a, 0x487cc1, 0xd75348, 0x9668ae,
                                  0xe58946, 0x4b986d, 0xae6661, 0x353940, 0xeac150};
inline float len(float x, float y) { return std::sqrt(x * x + y * y); }
inline int lowest() {
  for (int i = 1; i <= 9; i++)
    if (s.balls[i].up)
      return i;
  return 9;
}
inline bool clear(float x, float y, int skip) {
  for (int i = 1; i <= 9; i++)
    if (i != skip && s.balls[i].up && len(x - s.balls[i].x, y - s.balls[i].y) < 2 * BALL_RADIUS + .12f)
      return false;
  return true;
}
inline bool lane(float ax, float ay, float bx, float by, int skip) {
  float dx = bx - ax, dy = by - ay, ss = dx * dx + dy * dy;
  if (ss < .01f)
    return false;
  for (int i = 1; i <= 9; i++) {
    const Ball &p = s.balls[i];
    if (!p.up || i == skip)
      continue;
    float t = std::clamp(((p.x - ax) * dx + (p.y - ay) * dy) / ss, 0.f, 1.f);
    if (len(p.x - ax - t * dx, p.y - ay - t * dy) < 2 * BALL_RADIUS + .12f)
      return false;
  }
  return true;
}
inline void set_aim(float dx, float dy, float speed, Intent intent) {
  float d = std::max(.001f, len(dx, dy));
  s.aimx = dx / d;
  s.aimy = dy / d;
  s.power = speed;
  s.intent = intent;
}
inline bool choose_cut() {
  Ball &cue = s.balls[0], &obj = s.balls[s.target];
  float best = -999;
  for (int p = 0; p < 6; p++) {
    float dx = PX[p] - obj.x, dy = PY[p] - obj.y, d = len(dx, dy);
    if (d < .1f)
      continue;
    float gx = obj.x - 2 * BALL_RADIUS * dx / d, gy = obj.y - 2 * BALL_RADIUS * dy / d;
    if (gx < L + BALL_RADIUS || gx > R - BALL_RADIUS || gy < T + BALL_RADIUS || gy > B - BALL_RADIUS)
      continue;
    if (!lane(obj.x, obj.y, PX[p], PY[p], s.target))
      continue;
    float cx = cue.x, cy = cue.y;
    if (s.hand) {
      cx = gx - std::min(31.f, d * .45f + 12) * dx / d;
      cy = gy - std::min(31.f, d * .45f + 12) * dy / d;
      if (cx < L + BALL_RADIUS || cx > R - BALL_RADIUS || cy < T + BALL_RADIUS || cy > B - BALL_RADIUS ||
          !clear(cx, cy, 0))
        continue;
    }
    const float reach = len(gx - cx, gy - cy);
    if (reach < .01f || !lane(cx, cy, gx, gy, s.target))
      continue;
    float cosine = ((gx - cx) * dx + (gy - cy) * dy) / (reach * d);
    if (cosine < (s.player == 0 ? .27f : .35f))
      continue;
    float merit = 90 * cosine - .19f * reach - .23f * d;
    if (merit <= best)
      continue;
    best = merit;
    set_aim(gx - cx, gy - cy, std::min(175.f, (18.f + std::sqrt(37.f * d)) / cosine + std::sqrt(8.f * reach)),
            CUT);
    if (s.hand) {
      cue.x = cx;
      cue.y = cy;
    }
  }
  return best > -999;
}
inline void plan() {
  s.target = lowest();
  s.stage = AIM;
  s.frames = 0;
  s.first = 0;
  s.mask = 0;
  s.rails = 0;
  s.after_rail = false;
  if (choose_cut()) {
    s.hand = false;
    return;
  }
  Ball &cue = s.balls[0], &obj = s.balls[s.target];
  if (s.hand) {
    for (int a = 0; a < 36; a++) {
      float ang = a * .174533f, x = obj.x + 14 * std::cos(ang), y = obj.y + 14 * std::sin(ang);
      if (x > L + BALL_RADIUS && x < R - BALL_RADIUS && y > T + BALL_RADIUS && y < B - BALL_RADIUS &&
          clear(x, y, 0) && lane(x, y, obj.x, obj.y, s.target)) {
        cue.x = x;
        cue.y = y;
        break;
      }
    }
  }
  s.hand = false;
  if (!lane(cue.x, cue.y, obj.x, obj.y, s.target)) {
    float best = 10000;
    for (int wall = 0; wall < 4; wall++) {
      bool vertical = wall < 2;
      float rail = wall == 0   ? L + BALL_RADIUS
                   : wall == 1 ? R - BALL_RADIUS
                   : wall == 2 ? T + BALL_RADIUS
                               : B - BALL_RADIUS;
      float mx = vertical ? 2 * rail - obj.x : obj.x, my = vertical ? obj.y : 2 * rail - obj.y;
      float delta = vertical ? mx - cue.x : my - cue.y;
      if (fabsf(delta) < .01f)
        continue;
      float t = (rail - (vertical ? cue.x : cue.y)) / delta;
      float x = cue.x + t * (mx - cue.x), y = cue.y + t * (my - cue.y), dist = len(mx - cue.x, my - cue.y);
      if (t <= 0 || t >= 1 || x < L + BALL_RADIUS - .01f || x > R - BALL_RADIUS + .01f ||
          y < T + BALL_RADIUS - .01f || y > B - BALL_RADIUS + .01f || dist >= best)
        continue;
      if (lane(cue.x, cue.y, x, y, s.target) && lane(x, y, obj.x, obj.y, s.target)) {
        best = dist;
        set_aim(x - cue.x, y - cue.y, 135.f, KICK);
      }
    }
    if (best < 10000)
      return;
  }
  set_aim(obj.x - cue.x, obj.y - cue.y, std::min(133.f, 70.f + .3f * len(obj.x - cue.x, obj.y - cue.y)), SAFETY);
}
inline void new_rack() {
  for (auto &b : s.balls)
    b = {};
  int order[9] = {1, 2, 3, 4, 9, 5, 6, 7, 8};
  const int slots[7] = {1, 2, 3, 5, 6, 7, 8};
  for (int n = 6; n > 0; n--)
    std::swap(order[slots[n]], order[slots[px::irange(0, n)]]);
  int pos = 0;
  for (int col = 0; col < 5; col++) {
    int size = 3 - abs(2 - col);
    for (int row = 0; row < size; row++) {
      s.balls[order[pos++]] = {170 + col * 1.733f * BALL_RADIUS,
                               (T + B) * .5f + (2 * row - size + 1) * BALL_RADIUS, 0, 0, true};
    }
  }
  s.balls[0] = {66, px::frange(74, 123), 0, 0, true};
  s.player = s.racks % 2;
  s.target = 1;
  s.frames = 0;
  s.stage = AIM;
  s.hand = false;
  s.mask = s.rails = 0;
  s.first = 0;
  s.after_rail = false;
  set_aim(s.balls[1].x - s.balls[0].x, s.balls[1].y - s.balls[0].y, 291, BREAK);
}
inline void strike() {
  const float error = px::frange(-1.f, 1.f) * (s.intent == BREAK ? .009f : s.player ? .007f : .011f);
  s.balls[0].vx = s.power * (s.aimx - error * s.aimy);
  s.balls[0].vy = s.power * (s.aimy + error * s.aimx);
  s.stage = ROLL;
  s.frames = 0;
  s.shots[s.player]++;
}
inline void step(float dt) {
  for (int i = 0; i < 10; i++) {
    Ball &b = s.balls[i];
    if (!b.up)
      continue;
    float speed = len(b.vx, b.vy);
    if (speed < .01f)
      continue;
    b.x += b.vx * dt;
    b.y += b.vy * dt;
    for (int k = 0; k < 6; k++)
      if (len(b.x - PX[k], b.y - PY[k]) < 5.4f) {
        b.up = false;
        b.vx = b.vy = 0;
        s.mask |= 1u << i;
        break;
      }
    if (!b.up)
      continue;
    bool rail = false;
    if ((b.x < L + BALL_RADIUS && b.vx < 0) || (b.x > R - BALL_RADIUS && b.vx > 0)) {
      b.x = std::clamp(b.x, L + BALL_RADIUS, R - BALL_RADIUS);
      b.vx *= -.81f;
      rail = true;
    }
    if ((b.y < T + BALL_RADIUS && b.vy < 0) || (b.y > B - BALL_RADIUS && b.vy > 0)) {
      b.y = std::clamp(b.y, T + BALL_RADIUS, B - BALL_RADIUS);
      b.vy *= -.81f;
      rail = true;
    }
    if (rail && s.first) {
      s.after_rail = true;
      if (i)
        s.rails |= 1u << i;
    }
    float factor = std::max(0.f, 1.f - 18.f * dt / speed);
    b.vx *= factor;
    b.vy *= factor;
    if (factor == 0 || len(b.vx, b.vy) < .3f)
      b.vx = b.vy = 0;
  }
  for (int i = 0; i < 10; i++)
    for (int j = i + 1; j < 10; j++) {
      Ball &a = s.balls[i], &b = s.balls[j];
      if (!a.up || !b.up)
        continue;
      float dx = b.x - a.x, dy = b.y - a.y, d = len(dx, dy);
      if (d >= 2 * BALL_RADIUS || d < .001f)
        continue;
      float nx = dx / d, ny = dy / d, adjust = (2 * BALL_RADIUS - d) * .5f;
      a.x -= nx * adjust;
      a.y -= ny * adjust;
      b.x += nx * adjust;
      b.y += ny * adjust;
      float approach = (a.vx - b.vx) * nx + (a.vy - b.vy) * ny;
      if (approach <= 0)
        continue;
      if (i == 0 && !s.first)
        s.first = j;
      float impulse = .975f * approach;
      a.vx -= impulse * nx;
      a.vy -= impulse * ny;
      b.vx += impulse * nx;
      b.vy += impulse * ny;
    }
}
inline void spot(int id, float x) {
  for (int n = 0; n < 900; n++) {
    float bx = L + 8 + fmodf(x - L - 8 + (n % 90) * 6, R - L - 16),
          by = (T + B) * .5f + (n / 90 % 2 ? -1 : 1) * ((n / 90 + 1) / 2) * 6;
    if (clear(bx, by, id)) {
      s.balls[id] = {bx, by, 0, 0, true};
      return;
    }
  }
}
inline void finish() {
  int count = __builtin_popcount(unsigned(s.mask & 0x3fe));
  bool scratch = s.mask & 1,
       legal = s.first == s.target && !scratch &&
               (count || (s.intent == BREAK ? __builtin_popcount(unsigned(s.rails)) >= 4 : s.after_rail));
  bool won = legal && (s.mask & (1u << 9));
  uint8_t result = won ? RACK_WIN : scratch ? SCRATCH : !legal ? FOUL : count ? POT : MISS;
  for (int i = 7; i > 0; i--)
    s.events[i] = s.events[i - 1];
  s.events[0] = {s.player, s.target, result, uint8_t(count)};
  s.logsize = std::min<int>(8, s.logsize + 1);
  s.pots[s.player] += count;
  if (won) {
    s.score[s.player]++;
    s.racks++;
    if (s.score[s.player] == 5)
      s.wins[s.player]++;
    s.stage = RACK_END;
    s.frames = 0;
    return;
  }
  if (!legal) {
    s.fouls[s.player]++;
    s.hand = true;
    if (!s.balls[9].up)
      spot(9, 170);
    if (scratch)
      spot(0, 66);
  }
  if (!legal || !count)
    s.player ^= 1;
  plan();
}
inline void tick() {
  s.frames++;
  if (s.stage == AIM) {
    if (s.frames >= 40)
      strike();
    return;
  }
  if (s.stage == RACK_END) {
    if (s.frames >= 90) {
      if (s.score[0] == 5 || s.score[1] == 5)
        s.score[0] = s.score[1] = 0;
      new_rack();
    }
    return;
  }
  for (int k = 0; k < 6; k++)
    step(1.f / 120);
  for (const auto &b : s.balls)
    if (b.up && (b.vx != 0 || b.vy != 0))
      return;
  finish();
}
inline void ball(int x, int y, int id, int radius) {
  px::disc(x + 1, y + 1, radius, px::hex(0x173d39));
  px::disc(x, y, radius, px::hex(PIGMENT[id]));
  if (id == 9) {
    px::hline(x - radius + 1, y - 1, 2 * radius - 1, px::hex(0xffeab9));
    px::hline(x - radius + 1, y + 1, 2 * radius - 1, px::hex(0xffeab9));
  }
  px::put(x - 1, y - 1, px::hex(0xfff1ce));
}
inline void static_table(bool texture) {
  px::rect(0, ART_TOP, 240, ART_ROWS, px::hex(0x192b29));
  px::rect(5, 39, 231, 124, px::hex(0x11201f));
  px::rect(6, 37, 228, 124, px::hex(0x4b3028));
  px::rect(4, 39, 232, 120, px::hex(0x794a35));
  px::rect(6, 36, 228, 125, px::hex(0x906044));
  if (texture)
    for (int y = 37; y < 160; y++)
      for (int x = 5; x < 235; x++) {
        if (x > 9 && x < 231 && y > 41 && y < 156)
          continue;
        const bool horizontal = y < 43 || y > 154;
        const int along = horizontal ? x : y, across = horizontal ? y : x;
        int grain = int(4.5f * sinf(across * 2.8f + 1.6f * sinf(along * .07f) + along * .032f));
        int bevel = (y < 39 || x < 7) ? 15 : (y > 157 || x > 232) ? -14 : 0;
        px::put(x, y, px::rgb(134 + grain * 2 + bevel, 86 + grain + bevel, 60 + grain + bevel));
      }
  px::rect(9, 41, 222, 115, px::hex(0x1f5149));
  px::rect(L, T, R - L + 1, B - T + 1, px::hex(0x347d6d));
  if (texture)
    for (int y = T; y <= B; y++)
      for (int x = L; x <= R; x++) {
        float dx = (x - 116) / 114.f, dy = (y - 87) / 68.f;
        const int lamp = int(11.f * (1.f - std::min(1.35f, dx * dx + .54f * dy * dy)));
        const int weave = ((x * 13 + y * 7 + (x * y) % 5) % 11) < 3 ? 1 : -1;
        px::put(x, y, px::rgb(43 + lamp + weave, 108 + lamp + weave, 92 + lamp + weave));
      }
  px::hline(18, 42, 97, px::hex(0x568675));
  px::hline(126, 42, 96, px::hex(0x568675));
  px::hline(18, 154, 97, px::hex(0x376355));
  px::hline(126, 154, 96, px::hex(0x376355));
  px::vline(10, 51, 95, px::hex(0x598774));
  px::vline(229, 51, 95, px::hex(0x34564b));
  for (int i = 1; i < 8; i++)
    if (i != 4) {
      int x = L + (R - L) * i / 8;
      for (int y : {39, 158}) {
        px::hline(x - 1, y, 3, px::hex(0xd6b889));
        px::put(x, y - 1, px::hex(0xead2a8));
      }
    }
  for (int y = 1; y < 4; y++) {
    int by = T + (B - T) * y / 4;
    px::vline(7, by - 1, 3, px::hex(0xe0c594));
    px::vline(232, by - 1, 3, px::hex(0xe0c594));
  }
  for (int k = 0; k < 6; k++) {
    int x = PX[k], y = PY[k];
    px::disc(x, y, 6, px::hex(0xad8d5e));
    px::disc(x, y, 5, px::hex(0x26352c));
    px::disc(x, y + (y == T ? -1 : 1), 4, px::hex(0x121d1b));
    px::hline(x - 2, y - 5, 4, px::hex(0xcbb686));
  }
}
inline void table() {
  if (table_art)
    memcpy(px::buf + ART_TOP * 240, table_art, 240 * ART_ROWS * 2);
  else
    static_table(false);
  if (s.stage == AIM) {
    const auto &b = s.balls[0];
    float back = 6 + std::sin(float(s.frames) * .35f) * 2;
    px::line(b.x - s.aimx * back, b.y - s.aimy * back, b.x - s.aimx * (back + 19), b.y - s.aimy * (back + 19),
             px::hex(0xcda66b));
    px::put(b.x - s.aimx * back, b.y - s.aimy * back, px::hex(0x92dae0));
  }
  for (int i = 9; i >= 0; i--)
    if (s.balls[i].up)
      ball(std::lround(s.balls[i].x), std::lround(s.balls[i].y), i, 3);
}
constexpr const char *RESULTS[] = {"POT", "MISS", "FOUL", "SCRATCH", "RACK"};
inline void draw() {
  const auto ivory = px::hex(0xeee6d5), muted = px::hex(0xa8b8aa), gold = px::hex(0xe8bd75);
  px::fill(px::hex(0x192b29));
  char text[48];
  px::text(7, 5, NAMES[0], ivory, 2);
  px::text(233 - px::text_width(NAMES[1], 2), 5, NAMES[1], ivory, 2);
  snprintf(text, sizeof(text), "%d - %d", s.score[0], s.score[1]);
  px::text_center(120, 5, text, gold, 2);
  px::hline(s.player ? 174 : 7, 22, s.player ? 58 : 46, gold);
  if (sheet) {
    px::text(7, 36, "MATCHES", muted);
    snprintf(text, sizeof(text), "%lu - %lu", (unsigned long)s.wins[0], (unsigned long)s.wins[1]);
    px::text(80, 36, text, ivory);
    px::text(7, 50, "FOULS", muted);
    snprintf(text, sizeof(text), "%lu - %lu", (unsigned long)s.fouls[0], (unsigned long)s.fouls[1]);
    px::text(80, 50, text, ivory);
    px::hline(7, 69, 226, px::hex(0x466054));
    px::text(7, 78, "RECENT SHOTS", gold);
    for (int i = 0; i < s.logsize; i++) {
      const auto &e = s.events[i];
      int y = 96 + i * 15;
      px::text(7, y, NAMES[e.player], ivory);
      snprintf(text, sizeof(text), "ON %d", e.target);
      px::text(76, y, text, muted);
      px::text(140, y, RESULTS[e.result], ivory);
    }
    return;
  }
  table();
  if (s.stage == RACK_END)
    snprintf(text, sizeof(text), "%s WINS %s", NAMES[s.player], s.score[s.player] == 5 ? "MATCH" : "RACK");
  else {
    static const char *const action[] = {"BREAK", "CUT", "SAFETY", "KICK"};
    if (s.intent == BREAK)
      snprintf(text, sizeof(text), "BREAK");
    else
      snprintf(text, sizeof(text), "%s ON %d", action[s.intent], s.target);
  }
  px::text(8, 172, text, ivory, 2);
  px::text(8, 198, "TABLE", muted);
  for (int i = 1; i <= 9; i++) {
    int x = 57 + (i - 1) * 20;
    if (s.balls[i].up) {
      ball(x, 201, i, 6);
      char num[] = {char('0' + i), 0};
      px::text(x - 2, 198, num, i == 8 ? ivory : px::hex(0x202627));
    } else
      px::hline(x - 2, 201, 5, px::hex(0x51635b));
  }
  px::hline(7, 216, 226, px::hex(0x466054));
  px::text(8, 225, "RACE TO 5", muted);
  if (s.logsize) {
    const auto &e = s.events[0];
    snprintf(text, sizeof(text), "%s  %s", NAMES[e.player], RESULTS[e.result]);
    px::text(232 - px::text_width(text), 225, text, muted);
  }
}
inline void init() {
  if (!table_art)
    table_art = (uint16_t *)heap_caps_malloc(240 * ART_ROWS * 2, MALLOC_CAP_SPIRAM);
  if (table_art) {
    static_table(true);
    memcpy(table_art, px::buf + ART_TOP * 240, 240 * ART_ROWS * 2);
  }
  pref = esphome::global_preferences->make_preference<Match>(KEY);
  if (!pref.load(&s) || s.key != KEY || s.player > 1 || s.stage > RACK_END || s.target > 9 || s.logsize > 8) {
    s = {};
    s.key = KEY;
    new_rack();
  }
  saved = esphome::millis();
}
inline void frame() {
  auto e = px::poll();
  if (e == px::TAP || e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT)
    sheet = !sheet;
  tick();
  draw();
  px::present();
  uint32_t now = esphome::millis();
  if (now - saved >= 300000) {
    pref.save(&s);
    saved = now;
  }
}
} // namespace poolhall
