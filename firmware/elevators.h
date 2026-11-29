// Elevators: four lifts share hall calls in an eight-storey office building through a real-clock workday.
// Swipe between the building in cutaway, a trace of every car's floor over the last few minutes, today's riders
// hour by hour, and the floors. Tap a car or a floor in the building, an hour, or a floor row for its card.
// It is a simulation: tenants, riders and waits are invented; the hour of day comes from the clock.
// Drawn at 160x160 (3x) through pixels.h. State and today's tallies are kept in preferences every 5 minutes.
#pragma once
#include <cstdio>
#include "pixels.h"
#include "esphome/core/preferences.h"

namespace elevators {
constexpr int FLOORS = 8, CARS = 4, PEOPLE = 28, CAPACITY = 5, PITCH = 16, NV = 4, TRACE = 138, DESKS = 60;
constexpr uint32_t MAGIC = 0x454c5602;
enum RiderState : uint8_t { FREE, WAITING, RIDING, LEAVING };
enum { V_BUILDING, V_TRACE, V_HOURS, V_FLOORS };
struct Rider {
  uint8_t state, origin, destination, car, coat, walk;
  uint16_t wait;
};
struct Lift {
  int16_t height;  // half pixels above the lobby
  uint8_t target, doors, run, pad;
};
struct Tally {
  uint32_t trips, floors, doors;
};
struct Building {
  uint32_t magic, delivered, ticks;
  Lift lifts[CARS];
  Rider people[PEOPLE];
  int16_t yday;
  uint16_t up[24], down[24], longest[24];
  uint32_t wait_sum[24];
  uint16_t arrivals[FLOORS], inside[FLOORS];
  uint32_t floor_wait[FLOORS];
  Tally car[CARS];
};
inline Building building{};
inline esphome::ESPPreferenceObject pref;
inline int local_hour = -1, local_minute = 0, view = V_BUILDING, sel_car = -1, sel_floor = -1, sel_hour = -1;
inline int until_arrival = 15, trace_n = 0, trace_head = 0, trace_tick = 0;
inline uint32_t last_save = 0;
inline uint8_t *trace = nullptr;  // TRACE x CARS heights, plus a doors-open bit per car, lazily in PSRAM
inline bool ready = false;

inline const uint16_t C_INK = px::hex(0xe3e9ea), C_DIM = px::hex(0x9fb0b4), C_FAINT = px::hex(0x5c6e74);
inline const uint16_t C_BG = px::hex(0x121e25), C_PANEL = px::hex(0x1b2a32), C_RULE = px::hex(0x2c3e46);
inline const uint16_t C_AMBER = px::hex(0xeab766), C_MINT = px::hex(0x7fd6b6), C_SEL = px::hex(0xfff0c4);
inline const uint16_t CAR_C[CARS] = {px::hex(0xeab766), px::hex(0x7fd6b6), px::hex(0x8cb8ef), px::hex(0xe48e8e)};
inline const char *const TENANT[FLOORS] = {"LOBBY", "CANTEEN", "INSURANCE", "ARCHITECTS",
                                           "LAW FIRM", "SOFTWARE", "DESIGN", "BOARDROOM"};

inline int shaft(int c) { return 14 + 16 * c; }
inline int floor_y(int f) { return 149 - PITCH * f; }  // the slab a floor stands on
inline int height_of(int f) { return 2 * PITCH * f; }
inline int hour() { return local_hour >= 0 ? local_hour : (8 + building.ticks / 36000) % 24; }
inline uint32_t hash(uint32_t a, uint32_t b) {
  uint32_t n = a * 374761393u + b * 668265263u;
  n = (n ^ (n >> 13)) * 1274126177u;
  return n ^ (n >> 16);
}
inline void reset_day(int yday) {
  building.yday = yday;
  memset(building.up, 0, sizeof building.up), memset(building.down, 0, sizeof building.down);
  memset(building.longest, 0, sizeof building.longest), memset(building.wait_sum, 0, sizeof building.wait_sum);
  memset(building.arrivals, 0, sizeof building.arrivals), memset(building.floor_wait, 0, sizeof building.floor_wait);
  memset(building.car, 0, sizeof building.car);
}
inline void set_time(int h, int m, int yday) {
  if (h < 0 || h > 23) return;
  local_hour = h, local_minute = m;
  if (ready && yday >= 0 && yday != building.yday) reset_day(yday);
}
inline void set_hour(int h) { set_time(h, 0, -1); }

enum Traffic { MORNING, LUNCH_OUT, LUNCH_IN, EVENING, NORMAL, NIGHT };
inline Traffic traffic() {
  const int h = hour();
  if (h < 7 || h >= 20) return NIGHT;
  if (h <= 9) return MORNING;
  if (h == 12) return LUNCH_OUT;
  if (h == 13) return LUNCH_IN;
  if (h >= 16) return EVENING;
  return NORMAL;
}
inline int load(int c, int state) {
  int total = 0;
  for (const auto &p : building.people) if (p.state == state && p.car == c) total++;
  return total;
}
inline int choose_car(int origin, int destination) {
  int best = 0, lowest = 100000;
  for (int c = 0; c < CARS; c++) {
    const Lift &l = building.lifts[c];
    const int approach = height_of(origin) - l.height;
    const int travel = height_of(l.target) - l.height;
    int score = abs(approach) + load(c, WAITING) * 27 + load(c, RIDING) * 9;
    if (travel && (travel * approach < 0 || travel * (destination - origin) < 0)) score += 78;
    if (load(c, RIDING) == CAPACITY) score += 80;
    if (score < lowest) best = c, lowest = score;
  }
  return best;
}
// a floor that still has people on it, chosen in proportion to how many; -1 when the offices are empty
inline int occupied_floor() {
  int total = 0;
  for (int f = 1; f < FLOORS; f++) total += building.inside[f];
  if (!total) return -1;
  int k = px::irange(0, total - 1);
  for (int f = 1; f < FLOORS; f++)
    if ((k -= building.inside[f]) < 0) return f;
  return -1;
}
inline void arrival() {
  for (auto &p : building.people) {
    if (p.state != FREE) continue;
    int from = px::irange(0, FLOORS - 1);
    int to = (from + px::irange(1, FLOORS - 1)) % FLOORS;
    const Traffic period = traffic();
    if (period == NIGHT || period == EVENING) {
      // the building empties: people go home from wherever they still are
      // a few leave at four, most by six or seven
      const int h = hour();
      const float home = h == 16 ? .12f : h == 17 ? .25f : h == 18 ? .5f : .9f;
      const int f = occupied_floor();
      if (f > 0 && px::frand() < home) from = f, to = 0;
      else if (period == NIGHT && px::frand() < .7f) return;  // a quiet night
    } else if (px::frand() < .82f) {
      switch (period) {
        case MORNING: from = 0, to = px::irange(2, FLOORS - 1); break;
        // Level two has the canteen, and the lobby serves the street.
        case LUNCH_OUT: from = px::irange(2, FLOORS - 1), to = px::irange(0, 1); break;
        case LUNCH_IN: from = px::irange(0, 1), to = px::irange(2, FLOORS - 1); break;
        default: break;
      }
    }
    // people walk to the lifts from their desk, or in through the street door
    p = {WAITING, uint8_t(from), uint8_t(to), uint8_t(choose_car(from, to)), uint8_t(px::irange(0, 4)),
         uint8_t(px::irange(30, 90)), 0};
    return;
  }
}
inline void exchange(int c) {
  const int floor = building.lifts[c].target;
  int occupied = load(c, RIDING), moved = 0;
  for (auto &p : building.people)
    if (p.car == c && p.state == RIDING && p.destination == floor) {
      p.state = LEAVING, p.walk = 0, occupied--, moved++;
      building.delivered++;
      if (floor && building.inside[floor] < DESKS) building.inside[floor]++;
    }
  for (auto &p : building.people)
    if (p.car == c && p.state == WAITING && p.walk == 0 && p.origin == floor && occupied < CAPACITY) {
      p.state = RIDING, occupied++, moved++;
      const int h = hour(), secs = p.wait / 10;
      (p.destination > p.origin ? building.up[h] : building.down[h])++;
      building.wait_sum[h] += secs;
      building.longest[h] = std::max<int>(building.longest[h], secs);
      building.arrivals[floor]++;
      building.floor_wait[floor] += secs;
      if (building.inside[floor]) building.inside[floor]--;
    }
  if (moved) building.car[c].trips++;
}
inline bool dispatch(int c) {
  Lift &l = building.lifts[c];
  const int occupied = load(c, RIDING);
  int best = -1, lowest = 100000;
  for (const auto &p : building.people) {
    if (p.car != c) continue;
    const bool aboard = p.state == RIDING;
    if (!aboard && (p.state != WAITING || occupied == CAPACITY)) continue;
    const int floor = aboard ? p.destination : p.origin;
    int score = abs(height_of(floor) - l.height);
    if (!aboard) score += 24;
    score -= std::min<int>(p.wait / 3, 250);
    if (score < lowest) lowest = score, best = floor;
  }
  if (best < 0) return false;
  l.target = best;
  l.run = 0;
  return true;
}
inline void tick() {
  building.ticks++;
  if (--until_arrival <= 0) {
    arrival();
    const Traffic period = traffic();
    if (period == NIGHT) until_arrival = px::irange(100, 170);
    else if (period == NORMAL) until_arrival = px::irange(50, 95);
    else until_arrival = px::irange(22, 54);
  }
  for (auto &p : building.people) {
    if (p.state == WAITING) {
      if (p.walk) p.walk--;
      else if (p.wait < 65535) p.wait++;
    } else if (p.state == RIDING) {
      if (p.wait < 65535) p.wait++;
    } else if (p.state == LEAVING && ++p.walk >= 90) p.state = FREE;
  }
  for (int c = 0; c < CARS; c++) {
    Lift &l = building.lifts[c];
    if (l.doors) {
      if (l.doors == 14) exchange(c);
      l.doors--;
      continue;
    }
    if (l.height == height_of(l.target) && !dispatch(c)) continue;
    const int distance = height_of(l.target) - l.height;
    // ease away from a landing and into the next one
    const int step = (abs(distance) <= 6 || l.run < 4) ? 1 : 2;
    l.height += std::clamp(distance, -step, step);
    if (l.run < 255) l.run++;
    if (l.height % (2 * PITCH) == 0) building.car[c].floors++;
    if (l.height == height_of(l.target)) l.doors = 20, building.car[c].doors++;
  }
  // the trace keeps a sample every two seconds
  if (trace && ++trace_tick >= 20) {
    trace_tick = 0;
    uint8_t *row = trace + trace_head * (CARS + 1);
    row[CARS] = 0;
    for (int c = 0; c < CARS; c++) {
      row[c] = (uint8_t) std::clamp<int>(building.lifts[c].height, 0, 255);
      if (building.lifts[c].doors) row[CARS] |= 1 << c;
    }
    trace_head = (trace_head + 1) % TRACE;
    if (trace_n < TRACE) trace_n++;
  }
}
inline bool valid() {
  if (building.magic != MAGIC) return false;
  for (const auto &l : building.lifts)
    if (l.height < 0 || l.height > height_of(FLOORS - 1) || l.target >= FLOORS || l.doors > 20) return false;
  for (const auto &p : building.people)
    if (p.state > LEAVING || p.origin >= FLOORS || p.destination >= FLOORS || p.car >= CARS || p.coat >= 5) return false;
  return true;
}
inline void init() {
  pref = esphome::global_preferences->make_preference<Building>(MAGIC);
  if (!pref.load(&building) || !valid()) {
    building = {};
    building.magic = MAGIC, building.yday = -1;
    for (int c = 0; c < CARS; c++) building.lifts[c].target = c * 2, building.lifts[c].height = height_of(c * 2);
    for (int f = 2; f < FLOORS; f++) building.inside[f] = 6 + f;
    for (int n = 0; n < 6; n++) arrival();
  }
  last_save = esphome::millis();
  ready = true;
}

// ---- drawing ------------------------------------------------------------------------------------------------
inline int text_r(int xr, int y, const char *s, uint16_t c, int sc = 1) {
  int x = xr - px::text_width(s, sc);
  px::text(x, y, s, c, sc);
  return x;
}
inline void header(const char *title) {
  px::rect(0, 0, 160, 10, px::hex(0x0b1419));
  px::text(2, 2, title, C_INK);
  for (int i = 0; i < NV; i++) px::rect(80 - NV * 3 + i * 6 + 1, 4, 2, 2, i == view ? C_INK : C_FAINT);
  char b[12];
  static const char *const periods[] = {"MORNING", "LUNCH", "LUNCH", "EVENING", "OFFICE", "NIGHT"};
  if (local_hour >= 0) snprintf(b, sizeof b, "%02d:%02d", local_hour, local_minute);
  else snprintf(b, sizeof b, "%s", periods[traffic()]);
  text_r(158, 2, b, C_DIM);
}
inline const uint16_t SKIN[] = {px::hex(0xe1b28b), px::hex(0xc08a64), px::hex(0x8d5a3c), px::hex(0xf0c9a5), px::hex(0xa8724e)};
inline const uint16_t COAT[] = {px::hex(0xf1b668), px::hex(0x86c8c5), px::hex(0xde8270), px::hex(0xb9c983), px::hex(0xc3a4d6)};
inline void person(int x, int feet, uint8_t coat, int step = -1, int skin = 0) {
  px::put(x, feet - 6, px::hex(0x3a2a22));                // hair
  px::put(x, feet - 5, SKIN[skin % 5]);
  px::rect(x - 1, feet - 4, 3, 3, COAT[coat % 5]);
  px::put(x + 1, feet - 4, px::mix(COAT[coat % 5], 0, 0.3f));  // shade on the far side
  const uint16_t leg = px::hex(0x3b4650);
  if (step < 0 || step % 2 == 0) px::put(x - 1, feet - 1, leg), px::put(x + 1, feet - 1, leg);
  else px::put(x, feet - 1, leg);
}
inline void seated(int x, int feet, int seed) {
  px::put(x, feet - 5, px::hex(0x3a2a22));
  px::put(x, feet - 4, SKIN[seed % 5]);
  px::rect(x - 1, feet - 3, 2, 2, COAT[(seed / 5) % 5]);
}
// the sky in the outside windows from the clock: night, dawn and dusk, and day
inline uint16_t sky_now(float k) {
  float t = hour() + local_minute / 60.f;
  uint16_t night = px::hex(0x0d1830), dusk = px::hex(0xd88a5c), day = px::hex(0x8ec2e6);
  uint16_t c;
  if (t < 6 || t >= 19.5f) c = night;
  else if (t < 7) c = px::mix(night, dusk, t - 6);
  else if (t < 8) c = px::mix(dusk, day, t - 7);
  else if (t < 17.5f) c = day;
  else if (t < 18.5f) c = px::mix(day, dusk, t - 17.5f);
  else c = px::mix(dusk, night, t - 18.5f);
  return px::mix(c, px::hex(0xffffff), k);
}
inline bool lights_on(int f) {
  int h = hour();
  return (h >= 7 && h < 19) || building.inside[f] > 0 || f == 0;
}
inline void draw_floor(int f) {
  const int y = floor_y(f), top = y - 15;
  const bool lit = lights_on(f);
  static const uint32_t walls[FLOORS] = {0x4b5452, 0x51493f, 0x3f4b52, 0x47504a, 0x4c4650, 0x3d4a50, 0x4a4b44, 0x3f4650};
  uint16_t wall = px::hex(walls[f]);
  if (!lit) wall = px::mix(wall, px::hex(0x16202a), 0.6f);
  for (int j = 0; j < 15; j++) px::hline(78, top + j, 74, px::mix(wall, px::hex(0x10181e), j < 3 ? 0.25f - j * 0.08f : (j - 3) / 40.f));
  px::hline(78, top, 74, px::mix(wall, 0, 0.4f));  // ceiling
  // outside window at the far end
  px::rect(152, top + 2, 7, 10, px::hex(0x26343b));
  px::rect(153, top + 3, 5, 8, sky_now(0));
  px::put(154, top + 4, sky_now(0.35f));
  if (lit)  // ceiling lamps and their pools of light
    for (int x = 86; x < 150; x += 20) {
      px::hline(x, top + 1, 3, px::hex(0xfff1cc));
      for (int j = 2; j < 14; j++)
        for (int i = -4; i <= 6; i++) {
          int a = (14 - j) * (6 - abs(i - 1)) / 3;
          if (a > 0) px::add_light(x + i, top + j, a, a * 9 / 10, a * 7 / 10);
        }
    }
  const uint16_t wood = px::hex(0x8a6a4a), dark = px::hex(0x2a3034), screen = lit ? px::hex(0xbfe4ff) : px::hex(0x2a3a48);
  if (f == 0) {
    for (int x = 78; x < 152; x += 4) px::put(x + (x / 4 % 2) * 2, y - 1, px::mix(wall, 0, 0.25f));  // tiles
    px::rect(100, y - 6, 16, 5, wood), px::hline(100, y - 6, 16, px::hex(0xb08a62));       // reception desk
    if (hour() >= 7 && hour() < 19) seated(108, y - 5, 3);
    px::rect(92, y - 5, 3, 4, px::hex(0x6a5848)), px::rect(91, y - 9, 5, 4, px::hex(0x4e8a5a));  // plant
    px::rect(140, top + 2, 12, 13, px::hex(0x2c3a40));                                     // street door
    px::rect(141, top + 3, 10, 12, sky_now(0.15f));
    bool passing = false;
    for (const auto &p : building.people)
      passing |= (p.state == LEAVING && p.destination == 0 && p.walk > 60) || (p.state == WAITING && p.origin == 0 && p.walk > 40);
    static int turn = 0;
    if (passing && building.ticks % 6 == 0) turn = (turn + 1) % 4;
    px::vline(146 + (turn - 1), top + 3, 12, px::hex(0x9aa8ac)), px::vline(144 + turn, top + 3, 12, px::hex(0x6a787c));
  } else if (f == 1) {
    px::rect(136, y - 8, 14, 7, px::hex(0x6c5a4a)), px::hline(136, y - 8, 14, px::hex(0x9a8268));  // counter
    px::rect(139, y - 11, 3, 3, px::hex(0x2c2c2c)), px::put(140, y - 12, px::hex(0xc0c0c0));        // coffee
    int h = hour(), diners = (h == 12 || h == 13) ? 6 : (h >= 8 && h < 17) ? 2 : 0;
    for (int t = 0; t < 3; t++) {
      int x = 90 + t * 15;
      px::hline(x, y - 5, 8, wood), px::vline(x + 4, y - 4, 4, dark);
      if (t * 2 < diners) seated(x + 1, y - 1, t * 7 + 1);
      if (t * 2 + 1 < diners) seated(x + 7, y - 1, t * 7 + 4);
    }
  } else if (f == FLOORS - 1) {
    px::hline(92, y - 5, 44, wood), px::hline(92, y - 4, 44, px::mix(wood, 0, 0.3f));
    px::vline(96, y - 3, 3, dark), px::vline(131, y - 3, 3, dark);
    int h = hour();
    bool meeting = h == 10 || h == 15;
    for (int i = 0; i < 5; i++) {
      px::rect(94 + i * 9, y - 7, 2, 3, px::hex(0x30363a));
      if (meeting) seated(96 + i * 9, y - 4, i + 2);
    }
    px::rect(140, top + 3, 9, 6, lit ? px::hex(0xdfe6e8) : px::hex(0x3a4448));  // whiteboard
  } else {
    const int occupied = (building.inside[f] * 4 + DESKS - 1) / DESKS;
    for (int d = 0; d < 4; d++) {
      int x = 86 + d * 15 + (f % 2) * 3;
      px::hline(x, y - 5, 9, wood), px::vline(x + 1, y - 4, 4, dark), px::vline(x + 7, y - 4, 4, dark);
      px::rect(x + 3, y - 8, 4, 3, dark);
      px::rect(x + 4, y - 8, 2, 2, d < occupied ? screen : px::hex(0x2a3a48));
      if (d < occupied) seated(x + 4, y - 1, f * 5 + d);
    }
    px::rect(146, y - 4, 3, 3, px::hex(0x6a5848)), px::rect(145, y - 8, 5, 4, px::hex(0x5a9466));
  }
  px::hline(10, y, 150, px::hex(0x5d6b70));  // slab
  px::hline(78, y + 1, 74, px::hex(0x2a3236));
}
inline void draw_building() {
  px::fill(C_BG);
  // machine room with a traction sheave over every shaft
  px::rect(10, 10, 150, 12, px::hex(0x1c262c));
  px::hline(10, 21, 150, px::hex(0x5d6b70));
  for (int c = 0; c < CARS; c++) {
    const int x = shaft(c) + 6;
    px::rect(x - 5, 17, 5, 4, px::hex(0x3c4a50));  // motor
    float a = building.lifts[c].height * 0.18f;
    px::disc(x + 2, 15, 3, px::hex(0x6c7a80));
    px::put(x + 2, 15, px::hex(0x2a3236));
    px::put(x + 2 + (int) lroundf(cosf(a) * 2), 15 + (int) lroundf(sinf(a) * 2), px::hex(0xd8e0e2));
  }
  px::rect(86, 13, 18, 7, px::hex(0x2a363c));  // control cabinet
  for (int i = 0; i < 4; i++) px::put(88 + i * 4, 15, (building.lifts[i].doors ? C_MINT : C_AMBER));
  for (int i = 0; i < 3; i++) px::rect(112 + i * 14, 14, 10, 6, px::hex(0x26323a)), px::hline(113 + i * 14, 16, 8, px::hex(0x34424a));
  px::rect(156, 12, 3, 9, px::hex(0x3c4a50));  // vent stack
  for (int f = 0; f < FLOORS; f++) {
    draw_floor(f);
    const int y = floor_y(f);
    char num[3];
    snprintf(num, sizeof num, "%d", f + 1);
    px::text(1, y - 11, f ? num : "L", C_DIM);
    bool up = false, down = false;
    for (const auto &p : building.people)
      if (p.state == WAITING && p.origin == f && p.walk == 0) (p.destination > f ? up : down) = true;
    // hall call lamps
    px::put(8, y - 11, up ? C_AMBER : C_FAINT), px::hline(7, y - 10, 3, up ? C_AMBER : C_FAINT);
    px::hline(7, y - 6, 3, down ? C_AMBER : C_FAINT), px::put(8, y - 5, down ? C_AMBER : C_FAINT);
    int queued = 0;
    for (int i = 0; i < PEOPLE; i++) {
      const auto &p = building.people[i];
      if (p.state == WAITING && p.origin == f) {
        if (p.walk) {
          int x = 82 + std::min(queued, 8) * 4 + p.walk;
          if (x < 150) person(x, y, p.coat, p.walk / 3, i);
        } else {
          if (queued < 14) person(81 + queued * 4, y, p.coat, -1, i);
          queued++;
        }
      }
      if (p.state == LEAVING && p.destination == f) {
        int x = 80 + p.walk * 3 / 4;
        if (x < 150) person(x, y, p.coat, p.walk / 3, i);
      }
    }
  }
  for (int c = 0; c < CARS; c++) {
    const Lift &l = building.lifts[c];
    const int x = shaft(c), y = floor_y(0) - l.height / 2;
    px::rect(x - 3, 22, 15, 127, px::hex(0x0e171c));
    px::vline(x - 3, 22, 127, px::hex(0x3c4a50)), px::vline(x + 11, 22, 127, px::hex(0x3c4a50));
    for (int f = 0; f < FLOORS; f++) px::hline(x - 2, floor_y(f), 13, px::hex(0x3c4a50));
    for (int f = 0; f < FLOORS; f++) {  // landing door frames
      int fy = floor_y(f);
      px::rect(x - 1, fy - 13, 11, 13, px::hex(0x131e25));
      px::vline(x - 2, fy - 14, 14, px::hex(0x34444c)), px::vline(x + 10, fy - 14, 14, px::hex(0x34444c));
      px::hline(x - 2, fy - 14, 13, px::hex(0x34444c));
    }
    const int cw = floor_y(0) - (height_of(FLOORS - 1) - l.height) / 2;  // counterweight goes the other way
    px::vline(x + 9, 22, cw - 32, px::hex(0x6c7a80));
    px::rect(x + 8, cw - 12, 3, 9, px::hex(0x59656a));
    px::vline(x + 4, 22, y - 35, px::hex(0x8a989c));
    // the car: a lit box with sliding doors
    px::rect(x - 1, y - 14, 11, 14, px::hex(0xb5c5bf));
    px::hline(x - 1, y - 14, 11, px::hex(0xdfe8e4));
    px::rect(x, y - 13, 9, 12, px::hex(0xf2e2b2));
    const int aperture = l.doors ? std::min(4, std::min<int>(20 - l.doors, l.doors)) : 0;
    int n = 0;
    for (int i = 0; i < PEOPLE; i++) {
      const auto &p = building.people[i];
      if (p.car == c && p.state == RIDING && n < 3) person(x + 2 + n * 3, y - 1, p.coat, -1, i), n++;
    }
    px::rect(x, y - 12, 4 - aperture, 11, px::hex(0x8aa6a8));
    px::rect(x + 5 + aperture, y - 12, 4 - aperture, 11, px::hex(0x6e8e94));
    if (!aperture) px::vline(x + 4, y - 12, 11, px::hex(0x50686e));
    const int dir = height_of(l.target) - l.height;
    if (dir > 0) px::put(x + 4, y - 15, C_MINT);
    else if (dir < 0) px::put(x + 4, y - 15, C_AMBER);
    if (sel_car == c) {
      px::rect(x - 2, y - 15, 13, 1, C_SEL), px::rect(x - 2, y, 13, 1, C_SEL);
      px::vline(x - 2, y - 15, 16, C_SEL), px::vline(x + 10, y - 15, 16, C_SEL);
    }
  }
  if (sel_floor >= 0) {
    int y = floor_y(sel_floor);
    px::hline(78, y - 15, 74, C_SEL), px::hline(78, y, 74, C_SEL);
  }
  // street
  px::rect(0, 150, 160, 2, px::hex(0x2c3438));
  px::rect(0, 152, 160, 8, px::hex(0x0b1419));
  int waiting = 0, longest = 0;
  for (const auto &p : building.people)
    if (p.state == WAITING && !p.walk) waiting++, longest = std::max<int>(longest, p.wait);
  char b[32];
  snprintf(b, sizeof b, "QUEUE %d  WAIT %dS", waiting, longest / 10);
  px::text(2, 153, b, C_DIM);
  static const char *const periods[] = {"MORNING", "LUNCH", "LUNCH", "EVENING", "WORKDAY", "NIGHT"};
  text_r(158, 153, periods[traffic()], C_FAINT);
  header("ELEVATORS");
}
inline void card_box(int y0, int h) {
  px::rect(0, y0, 160, h, C_PANEL);
  px::hline(0, y0, 160, C_SEL), px::hline(0, y0 + h - 1, 160, C_RULE);
}
inline void car_card() {
  const int c = sel_car;
  const Lift &l = building.lifts[c];
  char b[32];
  const int Y = floor_y(0) - l.height / 2 > 86 ? 22 : 92;
  card_box(Y, 58);
  snprintf(b, sizeof b, "CAR %c", 'A' + c);
  px::text(4, Y + 4, b, CAR_C[c], 2);
  const int f = (l.height + PITCH) / (2 * PITCH), dir = height_of(l.target) - l.height;
  snprintf(b, sizeof b, "%s %s", f ? "FLOOR" : "LOBBY", f ? std::to_string(f + 1).c_str() : "");
  text_r(156, Y + 4, b, C_INK);
  text_r(156, Y + 12, l.doors ? "DOORS OPEN" : dir > 0 ? "GOING UP" : dir < 0 ? "GOING DOWN" : "IDLE", C_DIM);
  snprintf(b, sizeof b, "RIDERS %d OF %d", load(c, RIDING), CAPACITY);
  px::text(4, Y + 22, b, C_INK);
  snprintf(b, sizeof b, "STOPS TODAY %u", (unsigned) building.car[c].trips);
  px::text(4, Y + 32, b, C_DIM);
  snprintf(b, sizeof b, "FLOORS PASSED %u", (unsigned) building.car[c].floors);
  px::text(4, Y + 41, b, C_DIM);
  snprintf(b, sizeof b, "CALLS WAITING %d", load(c, WAITING));
  px::text(4, Y + 50 - 1, b, C_DIM);
}
inline void floor_card(int f, int Y) {
  char b[32];
  card_box(Y, 50);
  snprintf(b, sizeof b, "%s", f ? std::to_string(f + 1).c_str() : "L");
  px::text(4, Y + 4, b, C_INK, 2);
  px::text(20, Y + 8, TENANT[f], C_INK);
  int waiting = 0, longest = 0;
  for (const auto &p : building.people)
    if (p.state == WAITING && p.origin == f && !p.walk) waiting++, longest = std::max<int>(longest, p.wait / 10);
  snprintf(b, sizeof b, "WAITING %d  LONGEST %dS", waiting, longest);
  px::text(4, Y + 21, b, waiting ? C_AMBER : C_DIM);
  if (f) snprintf(b, sizeof b, "PEOPLE ON THE FLOOR %d", building.inside[f]);
  else snprintf(b, sizeof b, "STREET DOOR, NO DESKS");
  px::text(4, Y + 31, b, C_DIM);
  const int n = building.arrivals[f];
  snprintf(b, sizeof b, "BOARDED TODAY %d  AVG %dS", n, n ? (int) (building.floor_wait[f] / n) : 0);
  px::text(4, Y + 40, b, C_DIM);
}

// ---- trace view: where every car has been ------------------------------------------------------------------
constexpr int TX = 14, TY0 = 142, TYS = 16;  // floor f sits at TY0 - f*TYS
inline void view_trace() {
  px::fill(C_BG);
  header("TRACE");
  for (int f = 0; f < FLOORS; f++) {
    int y = TY0 - f * TYS;
    px::hline(TX, y, TRACE, C_RULE);
    char num[3];
    snprintf(num, sizeof num, "%d", f + 1);
    px::text(4, y - 3, f ? num : "L", C_DIM);
    bool call = false;
    for (const auto &p : building.people) call |= p.state == WAITING && p.origin == f && !p.walk;
    if (call) px::rect(TX + TRACE + 2, y - 1, 3, 3, C_AMBER);
  }
  for (int m = 0; m <= 4; m++) {  // a tick a minute, newest on the right
    int x = TX + TRACE - 1 - m * 30;
    for (int y = TY0 - (FLOORS - 1) * TYS; y <= TY0; y += 4) px::put(x, y, C_RULE);
  }
  if (trace)
    for (int o = 0; o < CARS; o++) {
      const int c = sel_car >= 0 ? (sel_car + 1 + o) % CARS : o;  // the chosen car is drawn last, on top
      const uint16_t col = sel_car < 0 ? px::mix(CAR_C[c], C_BG, 0.3f) : c == sel_car ? CAR_C[c] : px::mix(CAR_C[c], C_BG, 0.75f);
      int px0 = -1, py0 = 0;
      for (int k = 0; k < trace_n; k++) {
        int idx = (trace_head - trace_n + k + TRACE) % TRACE;
        const uint8_t *row = trace + idx * (CARS + 1);
        int x = TX + TRACE - trace_n + k, y = TY0 - row[c] * TYS / (2 * PITCH);
        if (px0 >= 0) px::line(px0, py0, x, y, col);
        if (row[CARS] & (1 << c)) px::rect(x, y - 1, 1, 3, col);
        px0 = x, py0 = y;
      }
    }
  for (int c = 0; c < CARS; c++) {
    int y = TY0 - building.lifts[c].height * TYS / (2 * PITCH);
    px::rect(TX + TRACE - 1, y - 1, 3, 3, CAR_C[c]);
  }
  px::rect(0, 148, 160, 12, px::hex(0x0b1419));
  px::text(2, 151, "4 MIN", C_FAINT);
  for (int c = 0; c < CARS; c++) {
    char n[2] = {char('A' + c), 0};
    if (c == sel_car) px::rect(76 + c * 20, 149, 16, 11, C_RULE);
    px::rect(80 + c * 20, 153, 4, 3, CAR_C[c]);
    px::text(86 + c * 20, 151, n, c == sel_car ? C_INK : C_DIM);
  }
}

// ---- hours view: today's riders ------------------------------------------------------------------------------
constexpr int HX = 9, HB = 6, HTOP = 22, HBOT = 98, WBOT = 136;
inline void view_hours() {
  px::fill(C_BG);
  header("TODAY");
  int peak = 10;
  for (int h = 0; h < 24; h++) peak = std::max(peak, building.up[h] + building.down[h]);
  int wpeak = 10;
  for (int h = 0; h < 24; h++) {
    int n = building.up[h] + building.down[h];
    if (n) wpeak = std::max<int>(wpeak, building.wait_sum[h] / n);
  }
  char b[32];
  snprintf(b, sizeof b, "PEAK %d", peak);
  px::text(HX, 13, "RIDERS AN HOUR", C_DIM);
  text_r(156, 13, b, C_FAINT);
  for (int h = 0; h < 24; h++) {
    int x = HX + h * HB, up = building.up[h], dn = building.down[h];
    int hu = up * (HBOT - HTOP) / peak, hd = dn * (HBOT - HTOP) / peak;
    px::rect(x, HTOP, HB - 1, HBOT - HTOP, h == hour() ? C_PANEL : px::hex(0x16232a));
    px::rect(x, HBOT - hu, HB - 1, hu, C_MINT);
    px::rect(x, HBOT - hu - hd, HB - 1, hd, C_AMBER);
    if (h == sel_hour) px::rect(x, HTOP - 2, HB - 1, 1, C_SEL), px::rect(x, HBOT + 1, HB - 1, 1, C_SEL);
    int n = up + dn;
    if (n) {
      int w = building.wait_sum[h] / n, hw = w * 18 / wpeak;
      px::rect(x, WBOT - hw, HB - 1, std::max(1, hw), px::hex(0x8cb8ef));
    }
  }
  px::hline(HX, HBOT, 24 * HB - 1, C_RULE);
  px::hline(HX, WBOT, 24 * HB - 1, C_RULE);
  for (int h = 0; h < 24; h += 6) {
    snprintf(b, sizeof b, "%02d", h);
    px::text(HX + h * HB, HBOT + 3, b, C_FAINT);
  }
  snprintf(b, sizeof b, "PEAK %dS", wpeak);
  px::text(HX, 110, "AVERAGE WAIT", C_DIM);
  text_r(156, 110, b, C_FAINT);
  px::rect(0, 139, 160, 21, px::hex(0x0b1419));
  if (sel_hour >= 0) {
    const int h = sel_hour, n = building.up[h] + building.down[h];
    snprintf(b, sizeof b, "%02d:00  UP %d  DOWN %d", h, building.up[h], building.down[h]);
    px::text(2, 142, b, C_INK);
    snprintf(b, sizeof b, "AVG WAIT %dS  LONGEST %dS", n ? (int) (building.wait_sum[h] / n) : 0, building.longest[h]);
    px::text(2, 152, b, C_DIM);
  } else {
    int total = 0;
    uint32_t waits = 0;
    for (int h = 0; h < 24; h++) total += building.up[h] + building.down[h], waits += building.wait_sum[h];
    snprintf(b, sizeof b, "%d RIDERS TODAY", total);
    px::text(2, 142, b, C_INK);
    snprintf(b, sizeof b, "AVG WAIT %dS", total ? (int) (waits / total) : 0);
    px::text(2, 152, b, C_DIM);
    px::rect(100, 154, 4, 4, C_MINT), px::text(106, 152, "UP", C_DIM);
    px::rect(124, 154, 4, 4, C_AMBER), px::text(130, 152, "DOWN", C_DIM);
  }
}

// ---- floors view ---------------------------------------------------------------------------------------------
constexpr int FY = 24, FH = 16;
inline void view_floors() {
  px::fill(C_BG);
  header("FLOORS");
  px::text(2, 13, "FLOOR", C_FAINT);
  text_r(92, 13, "IN", C_FAINT);
  text_r(126, 13, "TRIPS", C_FAINT);
  text_r(158, 13, "WAIT", C_FAINT);
  for (int r = 0; r < FLOORS; r++) {
    const int f = FLOORS - 1 - r, y = FY + r * FH;
    if (f == sel_floor) px::rect(0, y - 3, 160, FH - 2, C_RULE);
    else if (r % 2) px::rect(0, y - 3, 160, FH - 2, px::hex(0x16232a));
    char b[16];
    snprintf(b, sizeof b, "%s", f ? std::to_string(f + 1).c_str() : "L");
    px::text(2, y + 1, b, C_INK);
    px::text(12, y + 1, TENANT[f], C_DIM);
    int waiting = 0;
    for (const auto &p : building.people) waiting += p.state == WAITING && p.origin == f && !p.walk;
    if (waiting) person(75, y + 8, (uint8_t) f, -1, f);
    snprintf(b, sizeof b, f ? "%d" : "-", building.inside[f]);
    text_r(92, y + 1, b, C_INK);
    snprintf(b, sizeof b, "%d", building.arrivals[f]);
    text_r(126, y + 1, b, C_DIM);
    const int n = building.arrivals[f];
    snprintf(b, sizeof b, "%dS", n ? (int) (building.floor_wait[f] / n) : 0);
    text_r(158, y + 1, b, C_DIM);
  }
  px::rect(0, 152, 160, 8, px::hex(0x0b1419));
  px::text(2, 153, "SIMULATED OFFICE", C_FAINT);
}

// ---- touch and frame ----------------------------------------------------------------------------------------
inline void touch(px::Event e) {
  if (e == px::NONE || e == px::HOLD) return;
  int x = px::event_x, y = px::event_y;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    view = (view + (e == px::SWIPE_LEFT ? 1 : NV - 1)) % NV;
    sel_car = sel_floor = sel_hour = -1;
    if (view == V_TRACE) sel_car = 0;  // one car stands out; tap the key for another
    return;
  }
  if (e != px::TAP) return;
  if (view == V_BUILDING) {
    if (sel_car >= 0 || sel_floor >= 0) { sel_car = sel_floor = -1; return; }
    if (x >= 10 && x < 76 && y >= 22 && y < 150) sel_car = std::clamp((x - 11) / 16, 0, CARS - 1);
    else if (x >= 76 && y >= 22 && y < 150) sel_floor = std::clamp((149 - y) / PITCH, 0, FLOORS - 1);
  } else if (view == V_TRACE) {
    int c = (x - 76) / 20;
    if (y >= 146 && x >= 76 && c < CARS) sel_car = c;
    else {  // tap near a car's marker on the right, or anywhere else to clear
      int best = -1, dist = 9;
      for (int k = 0; k < CARS; k++) {
        int d = abs(y - (TY0 - building.lifts[k].height * TYS / (2 * PITCH)));
        if (x > TX + TRACE - 30 && d < dist) best = k, dist = d;
      }
      if (best >= 0) sel_car = best;
    }
  } else if (view == V_HOURS) {
    int h = (x - HX) / HB;
    sel_hour = (x >= HX && h < 24 && y < 139 && h != sel_hour) ? h : -1;
  } else if (view == V_FLOORS) {
    int r = (y - FY + 3) / FH;
    int f = FLOORS - 1 - r;
    sel_floor = (y >= FY - 3 && r < FLOORS && f != sel_floor) ? f : -1;
  }
}
inline void frame() {
  if (!px::buf) return;
  if (!trace) {
    trace = (uint8_t *) heap_caps_calloc(TRACE * (CARS + 1), 1, MALLOC_CAP_SPIRAM);
  }
  touch(px::poll());
  tick();
  switch (view) {
    case V_BUILDING:
      draw_building();
      if (sel_car >= 0) car_card();
      else if (sel_floor >= 0) floor_card(sel_floor, sel_floor >= 4 ? 100 : 22);
      break;
    case V_TRACE: view_trace(); break;
    case V_HOURS: view_hours(); break;
    default:
      view_floors();
      if (sel_floor >= 0) floor_card(sel_floor, sel_floor >= 4 ? 100 : 22);
      break;
  }
  px::present();
  const uint32_t now = esphome::millis();
  if (now - last_save >= 300000 && pref.save(&building)) last_save = now;
}
}  // namespace elevators
