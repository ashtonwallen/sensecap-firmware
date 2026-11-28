// Six equal marbles on a newly cut downhill course. Gravity, pin contacts,
// banked bends and the other marbles determine their finish order.
#pragma once
#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"
#include "esphome/core/preferences.h"
#include <cstdio>

namespace marbleleague {
static_assert(px::W == 240 && px::SCALE == 2);
constexpr uint32_t KEY = 0x4d4c4701;
constexpr int N = 6, GATE = 41, FINISH = 193, Y0 = 32, Y1 = 204;
constexpr float RAD = 3.2f, DT = .025f;
constexpr const char *NAMES[N] = {"EMBER", "COBALT", "JADE", "AMBER", "PEARL", "VIOLET"};
constexpr uint32_t COLORS[N] = {0xed795d, 0x648fe4, 0x59ae91, 0xecc455, 0xe4e7d2, 0xc897df};
constexpr int POINTS[N] = {10, 7, 5, 3, 2, 1};
enum Phase : uint8_t { GRID, RACING, PODIUM };
struct Marble {
  float x, y, vx, vy;
  uint32_t finish;
};
struct League {
  uint32_t key, seed, cup, ticks, elapsed, cup_time[N], championships[N];
  Marble runner[N];
  uint8_t heat, phase, place[N], completed, points[N], golds[N], previous[N], last_champ, offset;
  uint32_t previous_time[N];
};
struct Pin {
  float x, y, r;
};
struct Course {
  float center[Y1 + 2], half[Y1 + 2];
  Pin pins[15];
  int count;
  uint16_t pixels[240 * 240];
};
inline League s{};
inline Course *course = nullptr;
inline esphome::ESPPreferenceObject pref;
inline uint32_t saved = 0;
inline int view = 0;
inline uint32_t random(uint32_t &n) {
  n ^= n << 13;
  n ^= n >> 17;
  n ^= n << 5;
  return n;
}
inline float spread(uint32_t &seed, float low, float high) {
  return low + (high - low) * ((random(seed) & 65535) / 65536.f);
}
inline int row(float y) { return std::clamp(int(y + .5f), Y0, Y1); }
struct Biome {
  uint32_t ground, high, shade, rock, face, light, leaf, needle;
};
constexpr Biome LAND[] = {{0x405653, 0x89958d, 0x384b48, 0x6f7c7a, 0x525f61, 0xb3b8a7, 0x526c63, 0x668271},
                          {0x785442, 0xac825f, 0x654a3a, 0x9c7155, 0x785541, 0xbd9370, 0x6d775a, 0x919471},
                          {0x304b43, 0x61765a, 0x293e36, 0x687266, 0x515c52, 0x8e9881, 0x39584b, 0x587660}};
inline uint32_t landscape_hash(int x, int y, uint32_t salt) {
  uint32_t n = uint32_t(x) * 0x9e3779b1u + uint32_t(y) * 0x85ebca77u + salt;
  n ^= n >> 16;
  n *= 0x7feb352du;
  return n ^ (n >> 15);
}
inline float height_at(int x, int y, int scale, uint32_t salt) {
  int ix = x / scale, iy = y / scale;
  float u = float(x % scale) / scale, v = float(y % scale) / scale;
  u = u * u * (3 - 2 * u);
  v = v * v * (3 - 2 * v);
  float a = float(landscape_hash(ix, iy, salt) & 255), b = float(landscape_hash(ix + 1, iy, salt) & 255);
  float c = float(landscape_hash(ix, iy + 1, salt) & 255), d = float(landscape_hash(ix + 1, iy + 1, salt) & 255);
  return ((a + (b - a) * u) * (1 - v) + (c + (d - c) * u) * v) / 255.f;
}
inline void outcrop(int x, int y, int size, const Biome &b) {
  for (int j = -size / 2; j <= size / 2 + 1; j++) {
    int span = std::max(1, size - abs(j) * 2 / 3), ridge = -size / 3 + j / 2;
    px::hline(x - span + 2, y + j + 2, span * 2, px::hex(b.shade));
    px::hline(x - span, y + j, span * 2, px::hex(j < -size / 4 ? b.light : b.rock));
    px::hline(x + ridge, y + j, span - ridge, px::hex(b.face));
  }
  px::hline(x - size / 2, y - size / 2, size, px::hex(b.light));
}
inline void pine(int x, int y, int size, const Biome &b) {
  px::line(x, y, x + size, y + 2, px::hex(b.shade));
  px::vline(x, y - 2, 4, px::hex(b.face));
  for (int j = 0; j < size; j++) {
    int half = (j * 4 / size) + (j * 3 / size > 0 && j * 3 % size < size / 2 ? -1 : 0);
    half = std::max(0, half);
    px::hline(x - half, y - size + j, 2 * half + 1, px::hex(b.leaf));
    px::hline(x - half, y - size + j, half + 1, px::hex(b.needle));
  }
}
inline void landscape() {
  uint32_t decor = s.seed ^ 0xa3d94821u;
  if (!decor)
    decor = 1;
  const int biome = random(decor) % 3;
  const Biome &b = LAND[biome];
  uint16_t shades[16];
  for (int i = 0; i < 16; i++)
    shades[i] = px::mix(px::hex(b.ground), px::hex(b.high), i / 17.f);
  const float winding = spread(decor, 0, 6.f);
  const bool east = (random(decor) & 1) != 0;
  for (int y = Y0; y <= Y1; y++) {
    const int water = int(28 + 13 * sinf(y * .033f + winding) + 7 * sinf(y * .067f + winding));
    for (int x = 0; x < 240; x++) {
      float hill = .77f * height_at(x, y, 31, s.seed) + .23f * height_at(x, y, 12, s.seed ^ 0x9129);
      int ripple = landscape_hash(x, y, decor) % 9;
      int tone = std::clamp(int(hill * 13) + (ripple == 0 ? 1 : 0), 0, 15);
      // Broken contour shelves on the canyon and a high snow line in the alpine course.
      if (biome == 1 && int(hill * 49) % 7 == 0 && ripple > 1)
        tone = std::max(0, tone - 3);
      uint16_t ink = shades[tone];
      if (biome == 0 && hill > .72f)
        ink = px::mix(px::hex(b.high), px::hex(0xc3c9bc), std::min(.85f, (hill - .71f) * 3));
      int bank = abs((east ? 239 - x : x) - water);
      if (biome != 1 && bank <= 3) {
        ink = bank == 3 ? px::hex(0x798b76)
                        : px::hex(ripple == 2 && y % 4 == 0 ? 0x819d97
                                  : bank < 2                ? 0x486d72
                                                            : 0x628380);
      }
      px::put(x, y, ink);
    }
  }
  for (int i = 0; i < 125; i++) {
    int x = int(spread(decor, 5, 234)), y = int(spread(decor, Y0 + 9, Y1 - 4));
    int ry = row(y);
    if (std::abs(x - course->center[ry]) < course->half[ry] - 8)
      continue;
    float patch = height_at(x, y, 26, s.seed ^ 0xd319u);
    if (biome == 2 && patch > .38f)
      pine(x, y, 4 + random(decor) % 6, b);
    else if (biome == 0 && patch > .66f)
      pine(x, y, 4 + random(decor) % 5, b);
    else if (i % 4 == 0)
      outcrop(x, y, 2 + random(decor) % (biome == 1 ? 6 : 4), b);
    else if (i % 3 == 0) {
      px::hline(x, y, 3, px::hex(b.leaf));
      px::put(x + 1, y - 1, px::hex(b.needle));
    }
  }
}
inline void generate() {
  uint32_t seed = s.seed;
  const float a = spread(seed, 12, 32), b = spread(seed, 7, 21), w = spread(seed, 1.4f, 2.5f);
  const float phase = spread(seed, 0, 6.28f), turn = spread(seed, 0, 6.28f), narrow = spread(seed, 34, 39);
  for (int y = 0; y <= Y1 + 1; y++) {
    const float t = std::clamp((y - GATE) / float(FINISH - GATE), 0.f, 1.f);
    const float entry = std::min(1.f, t * 5);
    course->center[y] = 120 + entry * (a * sinf(6.283f * t * w + phase) + b * sinf(5.4f * t + turn));
    course->half[y] = 52 + entry * ((narrow - 52) + 11 * (.5f + .5f * cosf(13.3f * t + phase)));
    if (y) {
      course->center[y] =
          std::clamp(course->center[y], course->center[y - 1] - .68f, course->center[y - 1] + .68f);
      course->half[y] = std::clamp(course->half[y], course->half[y - 1] - .22f, course->half[y - 1] + .22f);
    }
  }
  course->count = 0;
  for (int n = 0; n < 5; n++) {
    int y = 62 + 26 * n + int(spread(seed, -3, 3));
    const float half = course->half[y], center = course->center[y], shift = spread(seed, -.05f, .05f);
    for (int k = 0; k < 2; k++) {
      float off = (k ? .40f : -.40f) + shift;
      course->pins[course->count++] = {center + off * half, float(y + int(spread(seed, -3, 3))),
                                       spread(seed, 2.9f, 4.6f)};
    }
    if (n == 1 || n == 3)
      course->pins[course->count++] = {course->center[y + 10] + spread(seed, -3, 3), float(y + 10), 3.4f};
  }
  // Bake the fixed course into PSRAM. Only the athletes and gate change between frames.
  auto *front = px::buf;
  px::buf = course->pixels;
  px::fill(px::hex(0x1b2930));
  landscape();
  for (int y = Y0; y <= Y1; y++) {
    int lo = int(course->center[y] - course->half[y]), hi = int(course->center[y] + course->half[y]);
    px::hline(lo - 5, y, hi - lo + 14, px::hex(0x111d23));
    px::hline(lo - 4, y, hi - lo + 9, px::hex(0x52676f));
    px::hline(lo - 1, y, hi - lo + 3, px::hex(0xb6c2b3));
    px::hline(lo + 1, y, hi - lo - 1, px::hex(0x627d81));
    px::hline(lo + 3, y, hi - lo - 5, px::hex(y % 13 == 0 ? 0x779398 : 0x708c90));
    if (y % 16 == 0) {
      px::hline(lo - 8, y, 4, px::hex(0x809599));
      px::hline(hi + 5, y, 4, px::hex(0x809599));
    }
    if (y % 6 < 3)
      px::put(int(course->center[y]), y, px::hex(0x8ca3a1));
    for (int x = lo + 6 + (y % 7); x < hi - 3; x += 13)
      px::put(x, y, px::hex(0x6a8588));
  }
  int left = int(course->center[FINISH] - course->half[FINISH]) + 2,
      right = int(course->center[FINISH] + course->half[FINISH]) - 1;
  for (int x = left; x < right; x += 3)
    for (int j = 0; j < 2; j++)
      px::rect(x, FINISH + j * 3, std::min(3, right - x), 3,
               px::hex(((x - left) / 3 + j) % 2 ? 0x36494d : 0xe3ddc8));
  px::buf = front;
}
// The track's pin deck retracts uniformly after half a minute to release jams.
inline float pin_height() { return std::clamp((32500.f - s.elapsed) / 2500.f, 0.f, 1.f); }
inline void grid() {
  generate();
  s.phase = GRID;
  s.ticks = 0;
  s.elapsed = 0;
  s.completed = 0;
  for (int i = 0; i < N; i++) {
    int slot = (i + s.offset + s.heat) % N;
    s.runner[i] = {120.f + (slot - 2.5f) * 15.f, GATE - 1.f, 0, 0, 0};
  }
}
inline bool better(int a, int b) {
  if (s.points[a] != s.points[b])
    return s.points[a] > s.points[b];
  if (s.golds[a] != s.golds[b])
    return s.golds[a] > s.golds[b];
  return s.cup_time[a] < s.cup_time[b];
}
inline void award() {
  for (int i = 0; i < N; i++) {
    int team = s.place[i];
    s.points[team] += POINTS[i];
    s.cup_time[team] += s.runner[team].finish;
    s.previous[i] = team;
    s.previous_time[i] = s.runner[team].finish;
  }
  s.golds[s.place[0]]++;
  if (s.heat == 5) {
    int winner = 0;
    for (int i = 1; i < N; i++)
      if (better(i, winner))
        winner = i;
    s.last_champ = winner;
    s.championships[winner]++;
  }
  s.phase = PODIUM;
  s.ticks = 0;
}
inline void next_heat() {
  if (s.heat == 5) {
    s.heat = 0;
    s.cup++;
    s.offset = px::irange(0, N - 1);
    memset(s.points, 0, sizeof(s.points));
    memset(s.golds, 0, sizeof(s.golds));
    memset(s.cup_time, 0, sizeof(s.cup_time));
  } else
    s.heat++;
  random(s.seed);
  grid();
}
inline void reflect(Marble &m, float nx, float ny, float depth, float restitution) {
  m.x += nx * depth;
  m.y += ny * depth;
  float v = m.vx * nx + m.vy * ny;
  if (v < 0) {
    m.vx -= (1 + restitution) * v * nx;
    m.vy -= (1 + restitution) * v * ny;
  }
}
inline void banks(Marble &m) {
  int y = std::clamp(int(m.y), Y0, Y1);
  float fraction = std::clamp(m.y - y, 0.f, 1.f);
  for (int side : {-1, 1}) {
    float edge = course->center[y] + side * course->half[y];
    float slope = course->center[y + 1] + side * course->half[y + 1] - edge;
    edge += fraction * slope;
    float scale = 1 / std::sqrt(1 + slope * slope), nx = -side * scale, ny = side * slope * scale;
    float penetration = RAD - (m.x - edge) * nx;
    if (penetration > 0)
      reflect(m, nx, ny, penetration, .34f);
  }
}
inline void move(Marble &m) {
  int y = row(m.y);
  // The cross-slope guides the pack through bends; each runner samples the same surface.
  const float cross = (course->center[y] - m.x) * .18f + 4.5f * sinf(.06f * m.y + float(s.seed % 43)) +
                      3.0f * sinf(float(s.elapsed % 6000) * .0010472f);
  m.vx += (cross - .38f * m.vx) * DT;
  m.vy += (16.f - .60f * m.vy) * DT;
  m.x += m.vx * DT;
  m.y += m.vy * DT;
  banks(m);
  float height = pin_height();
  if (height < .01f)
    return;
  for (int i = 0; i < course->count; i++) {
    auto &p = course->pins[i];
    float dx = m.x - p.x, dy = m.y - p.y, dist = std::sqrt(dx * dx + dy * dy);
    float reach = (p.r + RAD) * height;
    if (dist >= reach || dist < .001f)
      continue;
    reflect(m, dx / dist, dy / dist, reach - dist, .53f);
  }
}
inline void bump(Marble &a, Marble &b) {
  float dx = b.x - a.x, dy = b.y - a.y, d = std::sqrt(dx * dx + dy * dy);
  if (d >= 2 * RAD || d < .001f)
    return;
  float nx = dx / d, ny = dy / d, press = (2 * RAD - d) * .5f;
  a.x -= press * nx;
  a.y -= press * ny;
  b.x += press * nx;
  b.y += press * ny;
  float hit = (a.vx - b.vx) * nx + (a.vy - b.vy) * ny;
  if (hit > 0) {
    float k = .86f * hit;
    a.vx -= k * nx;
    a.vy -= k * ny;
    b.vx += k * nx;
    b.vy += k * ny;
  }
}
inline void race_step() {
  float previous[N];
  int crossing[N], count = 0;
  for (int i = 0; i < N; i++) {
    previous[i] = s.runner[i].y;
    if (!s.runner[i].finish)
      move(s.runner[i]);
  }
  for (int i = 0; i < N; i++)
    for (int j = i + 1; j < N; j++)
      if (!s.runner[i].finish && !s.runner[j].finish)
        bump(s.runner[i], s.runner[j]);
  for (int i = 0; i < N; i++) {
    auto &m = s.runner[i];
    if (m.finish || m.y < FINISH)
      continue;
    float fraction = std::clamp((FINISH - previous[i]) / std::max(.0001f, m.y - previous[i]), 0.f, 1.f);
    m.finish = s.elapsed + uint32_t(std::lround(25 * fraction));
    crossing[count++] = i;
  }
  std::sort(crossing, crossing + count, [](int a, int b) { return s.runner[a].finish < s.runner[b].finish; });
  for (int i = 0; i < count; i++)
    s.place[s.completed++] = crossing[i];
  s.elapsed += 25;
  if (s.completed == N)
    award();
}
inline void tick() {
  s.ticks++;
  if (s.phase == GRID) {
    if (s.ticks >= 64) {
      s.phase = RACING;
      s.ticks = 0;
    }
    return;
  }
  if (s.phase == PODIUM) {
    if (s.ticks >= 120)
      next_heat();
    return;
  }
  for (int k = 0; k < 2 && s.phase == RACING; k++)
    race_step();
  // A physical jam can void a heat. Replay the heat on a fresh course with the same grid and no points.
  if (s.phase == RACING && s.elapsed > 120000) {
    random(s.seed);
    grid();
  }
}
inline void marble(int x, int y, int team, int r) {
  auto c = px::hex(COLORS[team]);
  px::disc(x + 1, y + 2, r, px::hex(0x364b51));
  px::disc(x, y, r, px::half(c));
  px::disc(x, y - 1, r - 1, c);
  if (team % 3 == 0)
    px::line(x - 2, y + 1, x + 2, y - 1, px::mix(c, 0xffff, .4f));
  if (team % 3 == 1)
    px::hline(x - 2, y + 1, 4, px::mix(c, 0xffff, .35f));
  px::put(x - 1, y - 2, px::hex(0xf4f3dd));
}
inline void format_time(char *b, size_t n, uint32_t ms) {
  snprintf(b, n, "%lu.%02lu", (unsigned long)(ms / 1000), (unsigned long)((ms / 10) % 100));
}
inline void draw() {
  auto white = px::hex(0xe3e7d9), muted = px::hex(0xb0beb9), gold = px::hex(0xf1c365);
  char b[36];
  int order[N];
  for (int i = 0; i < N; i++)
    order[i] = i;
  if (view == 0) {
    memcpy(px::buf, course->pixels, sizeof(course->pixels));
    for (int n = 0; n < course->count; n++) {
      auto &p = course->pins[n];
      int x = p.x, y = p.y, r = std::lround(p.r * pin_height());
      if (r <= 0) {
        px::put(x, y, px::hex(0x4d656a));
        continue;
      }
      px::disc(x + 1, y + 2, r + 1, px::hex(0x485d61));
      px::disc(x, y, r, px::hex(0x364b52));
      px::disc(x, y - 1, r - 1, px::hex(0xb5c7bf));
      px::put(x - 1, y - 2, px::hex(0xe0e6d7));
    }
    int lead = 0;
    for (int i = 0; i < N; i++) {
      auto &m = s.runner[i];
      if (s.completed)
        lead = s.place[0];
      else if (m.y > s.runner[lead].y)
        lead = i;
      if (!m.finish)
        marble(std::lround(m.x), std::lround(m.y), i, 4);
    }
    if (s.phase == GRID) {
      int left = course->center[GATE] - course->half[GATE], width = 2 * course->half[GATE];
      px::hline(left, GATE + RAD + 1, width, gold);
      snprintf(b, sizeof(b), "GATE %lu", (unsigned long)(1 + (63 - s.ticks) / 20));
    } else
      snprintf(b, sizeof(b), "%s %s", NAMES[lead], s.phase == PODIUM ? "WINS" : "LEADS");
    px::text(7, 11, b, white, 1);
    snprintf(b, sizeof(b), "HEAT %d/6", s.heat + 1);
    px::text(232 - px::text_width(b), 11, b, gold);
    px::hline(6, 213, 228, px::hex(0x4a6267));
    if (s.phase == PODIUM && s.heat == 5) {
      snprintf(b, sizeof(b), "CUP WINNER  %s", NAMES[s.last_champ]);
      px::text(7, 223, b, gold);
    } else if (s.completed) {
      px::text(7, 223, "FINISH", muted);
      for (int i = 0; i < s.completed; i++)
        marble(57 + i * 18, 227, s.place[i], 4);
    } else {
      px::text(7, 223, "TIME", muted);
      format_time(b, sizeof(b), s.elapsed);
      px::text(43, 223, b, white);
    }
    return;
  }
  px::fill(px::hex(0x1b2930));
  px::text(8, 11, view == 1 ? "STANDINGS" : "LAST HEAT", white, 2);
  snprintf(b, sizeof(b), "CUP %lu", (unsigned long)s.cup);
  px::text(232 - px::text_width(b), 14, b, muted);
  px::hline(8, 36, 224, px::hex(0x4a6267));
  if (view == 2 && !s.previous_time[0]) {
    px::text(8, 56, "AWAITING FINISH", muted);
    return;
  }
  if (view == 1)
    std::sort(order, order + N, [](int a, int b) { return better(a, b) || (!better(b, a) && a < b); });
  px::text(145, 45, view == 1 ? "GOLD" : "TIME", muted);
  if (view == 1)
    px::text(202, 45, "PTS", muted);
  for (int place = 0; place < N; place++) {
    int team = view == 1 ? order[place] : s.previous[place], y = 68 + place * 25;
    snprintf(b, sizeof(b), "%d", place + 1);
    px::text(8, y, b, muted);
    marble(31, y + 3, team, 5);
    px::text(45, y, NAMES[team], white);
    if (view == 1) {
      snprintf(b, sizeof(b), "%d", s.golds[team]);
      px::text(153, y, b, muted);
      snprintf(b, sizeof(b), "%d", s.points[team]);
      px::text(219 - px::text_width(b), y, b, gold);
    } else {
      format_time(b, sizeof(b), s.previous_time[place]);
      px::text(145, y, b, gold);
    }
  }
  px::hline(8, 218, 224, px::hex(0x4a6267));
  if (s.last_champ < N) {
    snprintf(b, sizeof(b), "LAST CUP  %s", NAMES[s.last_champ]);
    px::text(8, 227, b, muted);
  }
}
inline void init() {
  course = (Course *)heap_caps_malloc(sizeof(Course), MALLOC_CAP_SPIRAM);
  if (!course)
    return;
  pref = esphome::global_preferences->make_preference<League>(KEY);
  if (!pref.load(&s) || s.key != KEY || !s.seed || s.heat >= 6 || s.phase > PODIUM || s.completed > N) {
    s = {};
    s.key = KEY;
    s.cup = 1;
    s.seed = px::rnd() | 1;
    s.last_champ = 255;
    s.offset = px::irange(0, N - 1);
    grid();
  } else
    generate();
  saved = esphome::millis();
}
inline void frame() {
  if (!course)
    return;
  auto e = px::poll();
  if (e == px::TAP || e == px::SWIPE_LEFT)
    view = (view + 1) % 3;
  else if (e == px::SWIPE_RIGHT)
    view = (view + 2) % 3;
  tick();
  draw();
  px::present();
  uint32_t now = esphome::millis();
  if (now - saved >= 300000) {
    pref.save(&s);
    saved = now;
  }
}
} // namespace marbleleague
