// Airport: an apron from above, four gates along the terminal. Planes of three sizes in several
// liveries land on the runway at the bottom, taxi in and park; the jet bridge swings out and the
// passengers file off. Belt loaders, baggage tugs with their cart trains, fuel trucks and catering
// trucks come out from the left and work each turnaround, then the passengers board, the bridge
// pulls back, a pushback tug turns the plane onto the taxilane and it taxis out and takes off.
// Morning and evening banks follow the real clock; late at night it goes quiet, the last arrivals
// park until morning and the apron lights are on. Tap: the nearest plane gets its pushback now.
#pragma once

namespace diorama {
namespace apron {
static const int NG = 4, NPL = 8, NVH = 26, NPAX = 48;
static const int GX[NG] = {22, 60, 100, 138};
static const int NOSE_Y = 34, ROAD_E = 86, ROAD_W = 90, LANE_Y = 104, RWY_Y = 152, LINK_W = 12, LINK_E = 150;
struct Kind { uint8_t len, span, fw, chord; };
static const Kind KINDS[3] = {{16, 16, 2, 4}, {22, 22, 3, 5}, {30, 30, 4, 7}};
struct Livery { uint16_t body, tail, wing; };
enum { P_NONE, P_LAND, P_TAXI_IN, P_PARKED, P_PUSH, P_PIVOT, P_START, P_TAXI_OUT, P_HOLD, P_LINEUP, P_ROLL };
struct Plane {
  float x, y, hx, hy, v;  // centre, heading (unit), speed
  float wx[5], wy[5];
  uint8_t nw, wi, kind, state, stand, liv;
  int16_t t;
};
enum { V_BELT, V_TUG, V_FUEL, V_CATER, V_PUSH };
enum { VG_GO, VG_WORK, VG_BACK };
struct Veh {
  float x, y;
  float wx[4], wy[4];
  uint8_t nw, wi, kind, stand, phase, dir, live, bags, outbound;
  int16_t t;
};
enum { T_NONE, T_INBOUND, T_PARKED, T_SERVICE, T_WAIT, T_BOARD, T_CLOSE, T_PUSHREADY, T_PUSHING, T_LEAVING };
struct Stand {
  uint8_t turn, plane, rush;
  float bridge;     // 0 stowed .. 1 at the door
  int8_t bridge_to;  // where it is heading
  int16_t t, pax_off, pax_on, bags_in, bags_out;
  uint8_t fuel_done, cater_done, unload_done, load_done, belt_called, tug_called, fuel_called, cater_called, push_called, tug2_called;
  double dep_at;  // utc seconds: ready to go
};
struct Pax { float x, y; int8_t stand, dir; uint8_t live, leg; uint16_t col; };
struct State {
  Plane pl[NPL];
  Veh vh[NVH];
  Stand st[NG];
  Pax pax[NPAX];
  int rwy;  // plane using the runway, -1 free
  float arr_acc;
  int key, arrivals, departures;
};
inline State *S = nullptr;
inline uint16_t *bg = nullptr;

static const Livery LIV[8] = {
    {rgb(240, 240, 236), rgb(200, 30, 40), rgb(200, 204, 210)},  {rgb(240, 240, 236), rgb(20, 50, 120), rgb(196, 200, 208)},
    {rgb(236, 238, 240), rgb(0, 140, 150), rgb(190, 196, 204)},  {rgb(120, 170, 220), rgb(250, 200, 40), rgb(170, 190, 210)},
    {rgb(244, 244, 240), rgb(240, 120, 20), rgb(200, 200, 204)}, {rgb(200, 204, 210), rgb(30, 110, 60), rgb(170, 176, 184)},
    {rgb(250, 250, 250), rgb(110, 40, 140), rgb(204, 204, 214)}, {rgb(30, 50, 90), rgb(230, 230, 240), rgb(150, 160, 180)}};

inline float hours() { return local_hours(); }
inline bool dark() {
  float r, s, h = hours();
  sun_times(r, s);
  return h < r - 0.3f || h > s + 0.3f;
}
inline float arrivals_per_hour(float h) {
  if (h < 0.5f) return 4;
  if (h < 5.5f) return 0;
  if (h < 6) return 4;
  if (h < 9) return 21;  // morning bank
  if (h < 11) return 13;
  if (h < 15) return 12;
  if (h < 16) return 15;
  if (h < 20) return 21;  // evening bank
  if (h < 22.5f) return 12;
  return 5;
}
inline bool night_hold(float h) { return h >= 22.0f || h < 5.0f; }

// ---- background
inline void build_bg(bool night) {
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint32_t r = (x * 2654435761u) ^ (y * 40503u);
      r ^= r >> 13;
      uint16_t c;
      if (y < 20) {  // terminal roof
        c = (r % 11 == 0) ? rgb(170, 172, 176) : rgb(184, 186, 190);
        if (y % 6 == 2 && x % 20 > 3 && x % 20 < 16) c = night ? rgb(250, 220, 140) : rgb(120, 150, 180);  // skylights
        if (y == 0 || y == 19) c = rgb(140, 142, 148);
      } else if (y < 23) {  // glass front
        c = night ? ((x % 4) ? rgb(255, 214, 130) : rgb(90, 80, 70)) : ((x % 4) ? rgb(90, 130, 170) : rgb(60, 70, 84));
      } else if (y < 82) {  // stands: concrete slabs
        c = (r % 9 == 0) ? rgb(150, 150, 146) : rgb(162, 162, 158);
        if (x % 20 == 0 || (y - 23) % 20 == 0) c = rgb(140, 140, 136);
      } else if (y < 94) {  // service road
        c = (r % 7 == 0) ? rgb(96, 98, 104) : rgb(104, 106, 112);
        if (y == 82 || y == 93) c = rgb(230, 230, 226);
        if (y == 88 && (x / 4) % 2 == 0) c = rgb(220, 220, 216);
      } else if (y < 115) {  // taxilane
        c = (r % 8 == 0) ? rgb(120, 120, 120) : rgb(130, 130, 130);
        if (y == LANE_Y && (x > LINK_W - 1 && x < LINK_E + 1)) c = rgb(240, 200, 40);
      } else if (y < 144) {  // grass
        c = (r % 5 == 0) ? rgb(70, 120, 60) : ((r % 5 == 1) ? rgb(84, 136, 70) : rgb(78, 128, 64));
      } else {  // runway
        c = (r % 9 == 0) ? rgb(70, 72, 78) : rgb(78, 80, 86);
        if (y == 145 || y == 159) c = rgb(220, 220, 220);
        if (y == RWY_Y && (x / 8) % 2 == 0) c = rgb(230, 230, 230);
        if (x < 8 && y > 146 && y < 158 && y % 2 == 0) c = rgb(236, 236, 236);  // threshold bars
      }
      if (night) {  // late light: everything a little bluer, lit pools near the masts below
        int rr, gg, bb;
        unpack(c, rr, gg, bb);
        if (y >= 23) c = rgb(rr * 0.42f, gg * 0.46f, bb * 0.62f);
      }
      bg[y * W + x] = c;
    }
  auto R = [](int x, int y, int w, int h, uint16_t c) {
    for (int j = y; j < y + h; j++)
      for (int i = x; i < x + w; i++)
        if (i >= 0 && j >= 0 && i < W && j < H) bg[j * W + i] = c;
  };
  uint16_t tw = night ? rgb(60, 60, 60) : rgb(130, 130, 130);
  // taxiway links between the taxilane and the runway
  for (int lx : {LINK_W, LINK_E}) {
    R(lx - 7, 112, 15, 33, night ? rgb(54, 56, 60) : tw);
    R(lx, 104, 1, 42, rgb(240, 200, 40));
  }
  for (int y = 140; y < 143; y++) R(LINK_W - 7, y, 15, 1, (y % 2) ? rgb(240, 200, 40) : rgb(130, 110, 40));  // hold-short line
  // stand lead-in lines and stop bars, gate numbers
  for (int g = 0; g < NG; g++) {
    R(GX[g], NOSE_Y - 2, 1, LANE_Y - NOSE_Y + 2, night ? rgb(150, 124, 30) : rgb(240, 200, 40));
    R(GX[g] - 3, NOSE_Y - 3, 7, 1, night ? rgb(150, 124, 30) : rgb(240, 200, 40));
    R(GX[g] - 4, 3, 9, 11, rgb(50, 56, 70));  // gate number plate
    const uint8_t *gl = glyph((char) ('1' + g));
    for (int r = 0; r < 7; r++)
      for (int k = 0; k < 5; k++)
        if (gl[r] & (16 >> k)) bg[(5 + r) * W + GX[g] - 2 + k] = night ? rgb(255, 220, 120) : rgb(250, 250, 250);
    // the fixed walkway out of the terminal and the rotunda
    R(GX[g] - 17, 23, 3, NOSE_Y - 23 + 1, rgb(110, 114, 122));
    R(GX[g] - 18, NOSE_Y + 1, 5, 5, rgb(80, 84, 92));
  }
  // apron light masts and their pools
  static const int MAST[4] = {6, 41, 80, 119};
  for (int m : MAST) {
    if (night)
      for (int y = 23; y < 116; y++)
        for (int x = m - 30; x <= m + 30; x++) {
          if (x < 0 || x >= W) continue;
          float d = sqrtf((x - m) * (x - m) * 1.0f + (y - 84) * (y - 84) * 1.6f) / 34.0f;
          if (d >= 1) continue;
          uint16_t &p = bg[y * W + x];
          int rr, gg, bb;
          unpack(p, rr, gg, bb);
          float a = (1 - d) * (1 - d) * 0.9f;
          p = rgb(std::min(255, (int) (rr + a * 120)), std::min(255, (int) (gg + a * 100)), std::min(255, (int) (bb + a * 60)));
        }
    R(m - 1, 83, 3, 3, rgb(70, 70, 76));
    if (night) put(m, 84, rgb(255, 250, 220)), bg[84 * W + m] = rgb(255, 250, 220);
  }
  // edge lights
  for (int x = 2; x < W; x += 8) {
    bg[113 * W + x] = night ? rgb(60, 120, 255) : rgb(60, 80, 120);
    bg[144 * W + x] = night ? rgb(255, 250, 220) : rgb(200, 200, 200);
  }
  for (int y = 116; y < 142; y += 5) bg[y * W + LINK_W - 8] = bg[y * W + LINK_E + 8] = night ? rgb(60, 120, 255) : rgb(60, 80, 120);
  // signs and a windsock on the grass
  for (int k = 0; k < 2; k++) {
    int sx = k ? 132 : 26, sy = 117;
    R(sx, sy, 9, 5, rgb(30, 30, 30)), R(sx + 1, sy + 1, 3, 3, rgb(250, 210, 40)), R(sx + 5, sy + 1, 3, 3, rgb(250, 210, 40));
  }
  R(80, 124, 1, 8, rgb(120, 120, 120));
  for (int i = 0; i < 6; i++) R(81 + i, 124, 1, 2, i % 2 ? rgb(250, 250, 250) : rgb(250, 110, 20));
  // depot hut at the left end of the service road
  R(0, 76, 8, 6, night ? rgb(120, 100, 70) : rgb(150, 120, 80));
  if (night) R(2, 78, 3, 2, rgb(255, 220, 130));
}

// ---- planes
inline int door_x(int g, int kind) { return GX[g] - KINDS[kind].fw / 2 - 2; }
inline float stand_cy(int kind) { return NOSE_Y + KINDS[kind].len * 0.5f; }
inline void set_path(Plane &p, std::initializer_list<std::pair<float, float>> pts) {
  p.nw = 0, p.wi = 0;
  for (auto &q : pts)
    if (p.nw < 5) p.wx[p.nw] = q.first, p.wy[p.nw] = q.second, p.nw++;
}
inline void steer(Plane &p, float dx, float dy, float k) {
  float hx = p.hx + (dx - p.hx) * k, hy = p.hy + (dy - p.hy) * k, n = sqrtf(hx * hx + hy * hy);
  if (n > 1e-3f) p.hx = hx / n, p.hy = hy / n;
}
inline bool blocked(const Plane &a, float mx, float my) {  // something ahead along the way it is moving
  for (int j = 0; j < NPL; j++) {
    const Plane &b = S->pl[j];
    if (&b == &a || b.state == P_NONE || b.state == P_PARKED || b.state == P_LAND || b.state == P_ROLL) continue;
    float dx = b.x - a.x, dy = b.y - a.y, d = sqrtf(dx * dx + dy * dy);
    float need = (KINDS[a.kind].len + KINDS[b.kind].len) * 0.5f + 8;
    if (d < need && dx * mx + dy * my > 0.55f * d) return true;
  }
  return false;
}
inline bool follow(Plane &p, float sp) {  // along the waypoints; true at the end
  if (p.wi >= p.nw) return true;
  float dx = p.wx[p.wi] - p.x, dy = p.wy[p.wi] - p.y, d = sqrtf(dx * dx + dy * dy);
  if (d < 0.01f) {
    p.wi++;
    return p.wi >= p.nw;
  }
  float ux = dx / d, uy = dy / d;
  if (blocked(p, ux, uy)) {
    p.v = 0;
    return false;
  }
  p.v = std::min(sp, p.v + 0.01f);
  float s = std::min(p.v, d);
  p.x += ux * s, p.y += uy * s;
  steer(p, ux, uy, 0.12f);
  if (s >= d) p.wi++;
  return p.wi >= p.nw;
}

inline bool stand_free_for_push(int g) {
  for (auto &p : S->pl) {
    if (p.state == P_NONE || p.state == P_PARKED || p.state == P_LAND) continue;
    if (p.state == P_TAXI_IN || p.state == P_TAXI_OUT || p.state == P_PUSH || p.state == P_PIVOT || p.state == P_START) {
      if (p.y > 60 && p.y < 120 && p.x > GX[g] - 40 && p.x < W + 20) return false;  // on the lane near here or coming
      if (p.state == P_TAXI_IN && p.x > LINK_E - 10) return false;
    }
  }
  return true;
}

// ---- ground vehicles
inline int spot(int g, int kind, int vk, float &sx, float &sy) {  // where each vehicle works, and which way it faces
  const Kind &k = KINDS[S->pl[S->st[g].plane].kind];
  (void) kind;
  int gx = GX[g];
  switch (vk) {
    case V_BELT: sx = gx + k.fw / 2 + 2, sy = NOSE_Y + k.len * 0.28f + 3; return 0;
    case V_TUG: sx = gx + k.fw / 2 + 8, sy = NOSE_Y + k.len * 0.28f + 2; return 0;
    case V_FUEL: sx = gx + k.span * 0.32f + 4, sy = NOSE_Y + k.len * 0.62f + 4; return 0;
    case V_CATER: sx = gx + k.fw / 2 + 3, sy = NOSE_Y + k.len * 0.82f; return 3;
    default: sx = gx, sy = NOSE_Y - 4; return 2;
  }
}
inline int call(int g, int vk, bool outbound) {
  for (int i = 0; i < NVH; i++) {
    Veh &v = S->vh[i];
    if (v.live) continue;
    v = {};
    v.live = 1, v.kind = vk, v.stand = g, v.phase = VG_GO, v.x = -10, v.y = ROAD_E, v.dir = 1, v.outbound = outbound;
    v.bags = (vk == V_TUG && outbound) ? 12 : 0;
    float sx, sy;
    spot(g, 0, vk, sx, sy);
    v.nw = 0, v.wi = 0;
    if (vk == V_PUSH) {  // round the left of the plane to its nose
      float lx = GX[g] - 20;
      v.wx[0] = lx, v.wy[0] = ROAD_E, v.wx[1] = lx, v.wy[1] = sy, v.wx[2] = sx, v.wy[2] = sy, v.nw = 3;
    } else {
      v.wx[0] = sx, v.wy[0] = ROAD_E, v.wx[1] = sx, v.wy[1] = sy, v.nw = 2;
    }
    return i;
  }
  return -1;
}
inline void send_back(Veh &v) {
  v.phase = VG_BACK, v.wi = 0, v.nw = 0;
  if (v.kind == V_PUSH) {
    float lx = v.x - 18;
    v.wx[0] = v.x, v.wy[0] = v.y + 6, v.wx[1] = lx, v.wy[1] = v.y + 6, v.wx[2] = lx, v.wy[2] = ROAD_W, v.wx[3] = -12, v.wy[3] = ROAD_W, v.nw = 4;
  } else v.wx[0] = v.x, v.wy[0] = ROAD_W, v.wx[1] = -12, v.wy[1] = ROAD_W, v.nw = 2;
}
inline bool drive(Veh &v, float sp) {
  if (v.wi >= v.nw) return true;
  float dx = v.wx[v.wi] - v.x, dy = v.wy[v.wi] - v.y;
  if (fabsf(dx) < 0.01f && fabsf(dy) < 0.01f) {
    v.wi++;
    return v.wi >= v.nw;
  }
  // straight lines only: x first if the waypoint is level, else y
  if (fabsf(dy) > 0.01f && fabsf(dx) < 0.01f) {
    v.dir = dy < 0 ? 0 : 2;
    v.y += std::clamp(dy, -sp, sp);
  } else {
    v.dir = dx > 0 ? 1 : 3;
    v.x += std::clamp(dx, -sp, sp);
    if (fabsf(dy) > 0.01f && fabsf(dx) < sp) v.y += std::clamp(dy, -sp, sp);
  }
  return false;
}
inline int count_at(int g, int vk) {
  int n = 0;
  for (auto &v : S->vh) n += v.live && v.stand == g && v.kind == vk && v.phase != VG_BACK;
  return n;
}
inline Veh *find(int g, int vk) {
  for (auto &v : S->vh)
    if (v.live && v.stand == g && v.kind == vk && v.phase != VG_BACK) return &v;
  return nullptr;
}

inline void pax_spawn(int g, int dir) {
  for (auto &p : S->pax)
    if (!p.live) {
      static const uint16_t C[8] = {rgb(220, 60, 60), rgb(60, 100, 200), rgb(240, 240, 240), rgb(40, 40, 40),
                                    rgb(240, 190, 50), rgb(70, 160, 90),  rgb(200, 120, 200), rgb(120, 200, 230)};
      p.live = 1, p.stand = g, p.dir = dir, p.col = C[rnd() % 8], p.leg = 0;
      if (dir > 0) p.x = door_x(g, S->pl[S->st[g].plane].kind), p.y = NOSE_Y + 4;  // off the plane
      else p.x = GX[g] - 16, p.y = 23;                                              // out of the terminal
      return;
    }
}

// ---- the turnaround at each stand
inline double now() { return utc_now(); }
inline void stand_step(int g) {
  Stand &s = S->st[g];
  if (s.turn == T_NONE || s.turn == T_INBOUND) return;
  Plane &p = S->pl[s.plane];
  // the bridge moves toward where it should be
  float target = s.bridge_to;
  if (fabsf(s.bridge - target) > 0.001f) s.bridge += s.bridge > target ? -0.012f : 0.012f;
  if (fabsf(s.bridge - target) < 0.012f) s.bridge = target;
  bool at_door = s.bridge >= 1;
  s.t++;
  switch (s.turn) {
    case T_PARKED:  // engines spool down, chocks in, the bridge comes out
      if (s.t > 80) s.bridge_to = 1;
      if (at_door) s.turn = T_SERVICE, s.t = 0;
      break;
    case T_SERVICE: {
      if (s.t % 30 == 0 && s.pax_off > 0) pax_spawn(g, 1), s.pax_off--;
      if (s.t == 30 && !s.belt_called) s.belt_called = call(g, V_BELT, false) >= 0;
      if (s.t == 70 && !s.tug_called) s.tug_called = call(g, V_TUG, false) >= 0;
      if (s.t == 160 && !s.fuel_called && p.kind > 0) s.fuel_called = call(g, V_FUEL, false) >= 0;
      if (s.t == 160 && p.kind == 0) s.fuel_done = 1;
      if (s.t == 260 && !s.cater_called) s.cater_called = call(g, V_CATER, false) >= 0;
      if (s.t > 300 && !s.cater_called) s.cater_called = call(g, V_CATER, false) >= 0;  // none free earlier
      if (s.t > 200 && !s.fuel_called && !s.fuel_done) s.fuel_called = call(g, V_FUEL, false) >= 0;
      if (s.t > 100 && !s.tug_called) s.tug_called = call(g, V_TUG, false) >= 0;
      if (s.t > 60 && !s.belt_called) s.belt_called = call(g, V_BELT, false) >= 0;
      bool done = s.pax_off <= 0 && s.unload_done && s.fuel_done && s.cater_done && s.t > 1800;
      if (done || s.rush) s.turn = T_WAIT, s.t = 0;
      break;
    }
    case T_WAIT: {  // cleaning, then wait for the departure time; overnight, the bridge comes back
      bool ready = (s.t > 2000 && now() >= s.dep_at) || s.rush;  // the cabin is cleaned first
      if (!ready && s.t > 2400) {
        s.bridge_to = 0;
        if (Veh *b = find(g, V_BELT)) send_back(*b);
        s.belt_called = 0;
      }
      if (ready) {
        s.bridge_to = 1;
        if (at_door) s.turn = T_BOARD, s.t = 0, s.tug2_called = 0;
      }
      break;
    }
    case T_BOARD: {
      if (!s.rush) {
        if (s.t % 40 == 0 && s.pax_on > 0) pax_spawn(g, -1), s.pax_on--;
        if (!s.belt_called) s.belt_called = call(g, V_BELT, false) >= 0;
        if (!s.tug2_called && s.t > 60) s.tug2_called = call(g, V_TUG, true) >= 0;
      }
      bool walking = false;
      for (auto &q : S->pax) walking |= q.live && q.stand == g;
      if ((s.pax_on <= 0 && s.load_done && !walking && s.t > 400) || s.rush) {
        s.turn = T_CLOSE, s.t = 0, s.bridge_to = 0;
        for (auto &v : S->vh)
          if (v.live && v.stand == g && v.kind != V_PUSH && v.phase != VG_BACK) send_back(v);
      }
      break;
    }
    case T_CLOSE:
      if (s.bridge <= 0 && s.t > 60) {
        if (!s.push_called) s.push_called = call(g, V_PUSH, false) >= 0;
        if (s.push_called) s.turn = T_PUSHREADY, s.t = 0;
      }
      break;
    case T_PUSHREADY: {
      Veh *tug = find(g, V_PUSH);
      if (tug && tug->phase == VG_WORK && tug->t > 40 && stand_free_for_push(g)) {
        s.turn = T_PUSHING, s.t = 0;
        p.state = P_PUSH, p.v = 0;
      }
      if (!tug && s.t > 200) s.push_called = 0, s.turn = T_CLOSE;  // try again
      break;
    }
    default: break;
  }
}

inline void plane_step(int i) {
  Plane &p = S->pl[i];
  float h = hours();
  switch (p.state) {
    case P_LAND: {  // roll out along the runway, slow, turn off at the far link
      float stop_x = LINK_E - 6;
      if (p.x < stop_x) {
        float rem = stop_x - p.x;
        p.v = std::max(0.45f, std::min(p.v, 0.03f * rem + 0.3f));
        p.x += p.v;
      } else {
        p.state = P_TAXI_IN, p.v = 0.4f;
        int g = p.stand;
        set_path(p, {{(float) LINK_E, (float) RWY_Y - 2}, {(float) LINK_E, (float) LANE_Y}, {(float) GX[g], (float) LANE_Y},
                     {(float) GX[g], stand_cy(p.kind)}});
      }
      break;
    }
    case P_TAXI_IN:
      if (S->rwy == i && p.y < 138) S->rwy = -1;
      if (follow(p, 0.38f)) {
        p.state = P_PARKED, p.v = 0, p.hx = 0, p.hy = -1;
        Stand &s = S->st[p.stand];
        s.turn = T_PARKED, s.t = 0;
      }
      break;
    case P_PARKED: break;
    case P_PUSH: {  // backed straight out to the taxilane by the tug
      p.v = std::min(0.16f, p.v + 0.004f);
      p.y += p.v;
      if (p.y >= LANE_Y) p.y = LANE_Y, p.state = P_PIVOT, p.t = 0;
      break;
    }
    case P_PIVOT: {  // the tug swings the nose round to face west
      float a = std::min(1.0f, ++p.t / 150.0f) * 1.5708f;
      p.hx = -sinf(a), p.hy = -cosf(a);
      if (p.t >= 150) {
        p.state = P_START, p.t = 0;
        Stand &s = S->st[p.stand];
        if (Veh *tug = find(p.stand, V_PUSH)) send_back(*tug);
        s.turn = T_LEAVING;
      }
      break;
    }
    case P_START:  // engines start, the tug clears
      if (++p.t > 160) {
        p.state = P_TAXI_OUT, p.v = 0;
        set_path(p, {{(float) LINK_W, (float) LANE_Y}, {(float) LINK_W, 132}});
        Stand &s = S->st[p.stand];
        s.turn = T_NONE, s.rush = 0;
        S->departures++;
      }
      break;
    case P_TAXI_OUT:
      if (follow(p, 0.38f)) p.state = P_HOLD, p.t = 0;
      break;
    case P_HOLD:
      p.t++;
      if (S->rwy < 0 && p.t > 60) {
        S->rwy = i, p.state = P_LINEUP, p.t = 0;
        set_path(p, {{(float) LINK_W, (float) RWY_Y}});
        p.v = 0.3f;
      }
      break;
    case P_LINEUP:
      if (p.wi < p.nw) {
        follow(p, 0.3f);
      } else {
        steer(p, 1, 0, 0.05f);
        if (p.hx > 0.995f) p.hx = 1, p.hy = 0, p.state = P_ROLL, p.v = 0.1f;
      }
      break;
    case P_ROLL:
      p.v = std::min(3.2f, p.v + 0.018f);
      p.x += p.v;
      if (p.x > W + 40) p.state = P_NONE, S->rwy = -1;
      break;
  }
  (void) h;
}

inline void veh_step(Veh &v) {
  Stand &s = S->st[v.stand];
  float sp = v.kind == V_PUSH ? 0.45f : 0.6f;
  if (v.phase == VG_GO) {
    if (s.turn == T_NONE || s.turn == T_LEAVING || s.turn == T_INBOUND) {  // the plane has gone
      send_back(v);
      return;
    }
    if (drive(v, sp)) v.phase = VG_WORK, v.t = 0;
    if (v.kind == V_CATER || v.kind == V_PUSH) v.dir = v.phase == VG_WORK ? (v.kind == V_PUSH ? 2 : 3) : v.dir;
    return;
  }
  if (v.phase == VG_BACK) {
    if (drive(v, sp) || v.x < -11) v.live = 0;
    return;
  }
  // at work
  v.t++;
  if (v.kind == V_CATER) v.dir = 3;
  if (v.kind == V_BELT || v.kind == V_FUEL || v.kind == V_TUG) v.dir = 0;
  switch (v.kind) {
    case V_TUG:
      if (!v.outbound) {
        if (v.t % 80 == 0 && v.bags < 12) v.bags++, s.bags_in--;
        if (v.bags >= 12 || s.bags_in <= 0) s.unload_done = 1, send_back(v);
      } else {
        if (v.t % 80 == 0 && v.bags > 0) v.bags--, s.bags_out--;
        if (v.bags == 0) s.load_done = 1, send_back(v);
      }
      break;
    case V_FUEL:
      if (v.t > 4800) s.fuel_done = 1, send_back(v);
      break;
    case V_CATER:
      if (v.t > 4000) s.cater_done = 1, send_back(v);
      break;
    case V_PUSH: {
      Plane &p = S->pl[s.plane];
      if (s.turn == T_PUSHING || p.state == P_PUSH || p.state == P_PIVOT) {  // stuck to the nose
        float L = KINDS[p.kind].len * 0.5f + 3;
        v.x = p.x + p.hx * L, v.y = p.y + p.hy * L;
        v.dir = fabsf(p.hx) > fabsf(p.hy) ? (p.hx > 0 ? 3 : 1) : (p.hy < 0 ? 2 : 0);
      }
      break;
    }
  }
}

// ---- arrivals
inline void new_arrival(bool force_now) {
  if (S->rwy >= 0 && !force_now) return;
  int free_st[NG], nf = 0;
  for (int g = 0; g < NG; g++)
    if (S->st[g].turn == T_NONE) free_st[nf++] = g;
  if (!nf) return;
  for (int i = 0; i < NPL; i++) {
    Plane &p = S->pl[i];
    if (p.state != P_NONE) continue;
    int g = free_st[rnd() % nf];
    p = {};
    int r = rnd() % 10;
    p.kind = r < 3 ? 0 : (r < 8 ? 1 : 2);
    p.liv = rnd() % 8;
    p.state = P_LAND, p.x = -40, p.y = RWY_Y, p.hx = 1, p.hy = 0, p.v = 2.2f, p.stand = g;
    S->rwy = i;
    Stand &s = S->st[g];
    s = {};
    s.turn = T_INBOUND, s.plane = i;
    int seats = p.kind == 0 ? 20 : (p.kind == 1 ? 36 : 52);
    s.pax_off = seats * frange(0.6f, 1.0f), s.pax_on = seats * frange(0.6f, 1.0f);
    s.bags_in = 12, s.bags_out = 12;
    float h = hours();
    s.dep_at = 0;  // by day it goes as soon as it is turned round
    if (night_hold(h)) {  // parks for the night: leaves in the morning bank
      float wait = frange(5.6f, 7.2f) - h;
      if (wait < 0) wait += 24;
      s.dep_at = now() + wait * 3600.0;
    }
    S->arrivals++;
    return;
  }
}

inline void step() {
  float h = hours();
  S->arr_acc += arrivals_per_hour(h) / 3600.0f / 20.0f;
  if (S->arr_acc >= 1 && S->rwy < 0) {
    S->arr_acc -= 1;
    new_arrival(false);
    S->arr_acc = std::min(S->arr_acc, 1.0f);
  }
  for (int i = 0; i < NPL; i++)
    if (S->pl[i].state != P_NONE) plane_step(i);
  for (int g = 0; g < NG; g++) stand_step(g);
  for (auto &v : S->vh)
    if (v.live) veh_step(v);
  for (auto &q : S->pax) {  // along the bridge, then up the walkway
    if (!q.live) continue;
    int g = q.stand, rx = GX[g] - 16;
    Stand &s = S->st[g];
    float by = NOSE_Y + 4;
    if (q.dir > 0) {
      if (q.leg == 0) {
        q.x -= 0.3f;
        if (q.x <= rx) q.x = rx, q.leg = 1;
      } else {
        q.y -= 0.3f;
        if (q.y <= 23) q.live = 0;
      }
    } else {
      if (q.leg == 0) {
        q.y += 0.3f;
        if (q.y >= by) q.y = by, q.leg = 1;
      } else {
        q.x += 0.3f;
        if (q.x >= door_x(g, S->pl[s.plane].kind)) q.live = 0;
      }
    }
    if (s.bridge < 0.98f && q.leg == (q.dir > 0 ? 0 : 1)) q.live = 0;
  }
}

// ---- seeding: start with the gates already working at this time of day
inline void park_now(int g, int turn) {
  for (int i = 0; i < NPL; i++) {
    Plane &p = S->pl[i];
    if (p.state != P_NONE) continue;
    p = {};
    int r = rnd() % 10;
    p.kind = r < 3 ? 0 : (r < 8 ? 1 : 2), p.liv = rnd() % 8;
    p.state = P_PARKED, p.x = GX[g], p.y = stand_cy(p.kind), p.hx = 0, p.hy = -1, p.stand = g;
    Stand &s = S->st[g];
    s = {};
    s.plane = i, s.turn = turn, s.bags_in = 12, s.bags_out = 12;
    int seats = p.kind == 0 ? 20 : (p.kind == 1 ? 36 : 52);
    s.pax_off = turn == T_SERVICE ? seats / 2 : 0, s.pax_on = seats * frange(0.6f, 1.0f);
    s.t = 0;
    float h = hours();
    if (turn == T_WAIT) {
      s.unload_done = s.fuel_done = s.cater_done = 1;
      s.bridge = 0, s.bridge_to = 0, s.t = 1000;
      float wait = frange(5.6f, 7.2f) - h;
      if (wait < 0) wait += 24;
      s.dep_at = night_hold(h) ? now() + wait * 3600.0 : 0;
    } else {
      s.bridge = 1, s.bridge_to = 1;
      s.dep_at = 0;
    }
    return;
  }
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  }
  memset(S, 0, sizeof(State));
  S->rwy = -1, S->key = -1;
  float h = hours();
  float busy = arrivals_per_hour(h);
  for (int g = 0; g < NG; g++) {
    if (night_hold(h)) {
      if (rnd() % 3) park_now(g, T_WAIT);
    } else if (frand() < busy / 14.0f + 0.2f) {
      park_now(g, rnd() % 2 ? T_SERVICE : T_WAIT);
    }
  }
  for (int k = 0; k < 400; k++) frame_no++, step();
}

inline void tap(int x, int y) {
  int best = -1;
  float bd = 1e9f;
  for (int g = 0; g < NG; g++) {
    Stand &s = S->st[g];
    if (s.turn < T_PARKED || s.turn > T_PUSHREADY) continue;
    Plane &p = S->pl[s.plane];
    float d = (p.x - x) * (p.x - x) + (p.y - y) * (p.y - y);
    if (d < bd) bd = d, best = g;
  }
  if (best < 0) return;
  Stand &s = S->st[best];
  s.rush = 1, s.pax_off = 0, s.pax_on = 0, s.unload_done = s.load_done = s.fuel_done = s.cater_done = 1;
  if (s.turn == T_PARKED || s.turn == T_SERVICE || s.turn == T_WAIT || s.turn == T_BOARD) {
    s.turn = T_CLOSE, s.t = 0, s.bridge_to = 0;
    for (auto &v : S->vh)
      if (v.live && v.stand == best && v.kind != V_PUSH && v.phase != VG_BACK) send_back(v);
    for (auto &q : S->pax)
      if (q.stand == best) q.live = 0;
  }
}

// ---- drawing
inline void plot(float fx, float fy, uint16_t c, bool shadow) {
  int ix = (int) floorf(fx + 0.5f), iy = (int) floorf(fy + 0.5f);
  if (shadow) ix += 3, iy += 3;
  if (ix < 0 || iy < 0 || ix >= W || iy >= H) return;
  px[iy * W + ix] = shadow ? mix(bg[iy * W + ix], rgb(0, 0, 0), 0.4f) : c;
}
inline void draw_plane(const Plane &p, bool shadow, bool night) {
  const Kind &k = KINDS[p.kind];
  const Livery &L = LIV[p.liv];
  float hx = p.hx, hy = p.hy, qx = -hy, qy = hx;  // q: to the right of the heading
  float nx = p.x + hx * k.len * 0.5f, ny = p.y + hy * k.len * 0.5f;
  float half = k.span * 0.5f;
  // wings
  float rx = nx - hx * k.len * 0.42f, ry = ny - hy * k.len * 0.42f;
  for (int side = -1; side <= 1; side += 2)
    for (float s = 0; s <= half; s += 0.5f) {
      float a = s / half, cx = rx + qx * side * s - hx * s * 0.42f, cy = ry + qy * side * s - hy * s * 0.42f;
      float chord = k.chord * (1 - a) + 1.2f * a;
      for (float c = 0; c <= chord; c += 0.5f) plot(cx - hx * c, cy - hy * c, L.wing, shadow);
    }
  // tailplane
  float tx = nx - hx * (k.len - 2.5f), ty = ny - hy * (k.len - 2.5f), th = k.span * 0.2f;
  for (int side = -1; side <= 1; side += 2)
    for (float s = 0; s <= th; s += 0.5f)
      for (float c = 0; c <= 1.5f * (1 - s / th) + 0.5f; c += 0.5f)
        plot(tx + qx * side * s - hx * (s * 0.4f + c), ty + qy * side * s - hy * (s * 0.4f + c), L.wing, shadow);
  // fuselage
  float w0 = k.fw * 0.5f;
  for (float t = 0; t <= k.len; t += 0.5f) {
    float w = w0;
    if (t < 2.5f) w = w0 * (0.35f + 0.65f * t / 2.5f);
    if (t > k.len - 5) w = w0 * std::max(0.3f, (k.len - t) / 5);
    for (float o = -w; o <= w; o += 0.5f) {
      uint16_t c = L.body;
      if (t > 0.8f && t < 1.8f && fabsf(o) < w * 0.8f && !shadow) c = rgb(40, 50, 70);  // cockpit
      plot(nx - hx * t + qx * o, ny - hy * t + qy * o, c, shadow);
    }
  }
  if (shadow) return;
  // tail fin, seen from above: a stripe of the livery down the back
  for (float t = k.len - 6; t <= k.len; t += 0.5f) plot(nx - hx * t, ny - hy * t, L.tail, false);
  // engines
  for (int side = -1; side <= 1; side += 2) {
    float s = half * 0.36f, ex = rx + qx * side * s - hx * (s * 0.42f - 2), ey = ry + qy * side * s - hy * (s * 0.42f - 2);
    plot(ex, ey, rgb(70, 74, 84), false), plot(ex - hx, ey - hy, rgb(90, 94, 104), false);
    if (p.kind == 2) {
      float s2 = half * 0.7f, e2x = rx + qx * side * s2 - hx * (s2 * 0.42f - 1.5f), e2y = ry + qy * side * s2 - hy * (s2 * 0.42f - 1.5f);
      plot(e2x, e2y, rgb(70, 74, 84), false);
    }
  }
  // lights
  bool running = p.state != P_PARKED;
  float lx = rx + qx * -half - hx * half * 0.42f, ly = ry + qy * -half - hy * half * 0.42f;
  float gx = rx + qx * half - hx * half * 0.42f, gy = ry + qy * half - hy * half * 0.42f;
  if (running) plot(lx, ly, rgb(255, 40, 40), false), plot(gx, gy, rgb(40, 255, 80), false);
  if (running && (frame_no / 10) % 3 == 0) plot(p.x, p.y, rgb(255, 30, 30), false);  // beacon
  if ((p.state == P_ROLL || p.state == P_LAND) && frame_no % 16 < 2) plot(lx, ly, rgb(255, 255, 255), false), plot(gx, gy, rgb(255, 255, 255), false);
  if (night && running && p.state != P_PUSH && p.state != P_PIVOT)  // taxi light on the ground ahead
    for (int d = 2; d < 9; d++) {
      int ix = (int) (nx + hx * d), iy = (int) (ny + hy * d);
      add_light(ix, iy, 40 - d * 4, 38 - d * 4, 30 - d * 3);
    }
}

inline void draw_veh(const Veh &v, bool night) {
  int x = (int) floorf(v.x + 0.5f), y = (int) floorf(v.y + 0.5f);
  bool vert = v.dir == 0 || v.dir == 2;
  int fx = v.dir == 1 ? 1 : (v.dir == 3 ? -1 : 0), fy = v.dir == 0 ? -1 : (v.dir == 2 ? 1 : 0);  // forward
  auto box = [&](int along0, int along1, int w, uint16_t c) {  // a block from along0 to along1 (forward positive)
    for (int a = along0; a <= along1; a++)
      for (int o = -(w / 2); o < w - w / 2; o++) put(x + fx * a + (vert ? o : 0), y + fy * a + (vert ? 0 : o), c);
  };
  switch (v.kind) {
    case V_BELT:
      box(-2, 2, 3, rgb(230, 190, 40)), box(3, 6, 2, rgb(50, 50, 54)), box(0, 0, 3, rgb(40, 40, 44));
      break;
    case V_TUG: {
      box(0, 2, 3, rgb(70, 110, 170)), box(1, 1, 1, rgb(30, 30, 40));
      static const uint16_t BAG[5] = {rgb(200, 60, 60), rgb(40, 40, 40), rgb(60, 90, 180), rgb(220, 180, 60), rgb(90, 150, 90)};
      for (int c = 0; c < 3; c++) {
        int a0 = -2 - c * 5;
        box(a0 - 3, a0, 3, rgb(150, 150, 156));
        int n = std::clamp((int) v.bags - c * 4, 0, 4);
        for (int b = 0; b < n; b++) {
          int a = a0 - (b % 2) * 2 - 1, o = (b / 2) ? 1 : -1;
          put(x + fx * a + (vert ? o : 0), y + fy * a + (vert ? 0 : o), BAG[(c * 4 + b) % 5]);
        }
      }
      break;
    }
    case V_FUEL:
      box(-6, 2, 4, rgb(230, 230, 226)), box(-5, 0, 2, rgb(200, 50, 40)), box(2, 3, 4, rgb(60, 60, 70));
      break;
    case V_CATER: {
      bool up = v.phase == VG_WORK && v.t > 60 && v.t < 3950;
      box(2, 4, 4, rgb(40, 80, 160));
      box(-5, 1, up ? 4 : 5, up ? rgb(250, 250, 250) : rgb(226, 226, 222));
      break;
    }
    case V_PUSH:
      box(-2, 2, 5, rgb(240, 200, 30)), box(0, 1, 3, rgb(40, 40, 44));
      break;
  }
  if (night && v.phase != VG_WORK) add_light(x + fx * 5, y + fy * 5, 30, 30, 20);
  if ((frame_no / 8 + v.kind) % 4 == 0) put(x, y, rgb(255, 160, 30));  // amber beacon
}

inline void draw() {
  bool night = dark();
  if ((int) night != S->key) S->key = night, build_bg(night);
  memcpy(px, bg, W * H * 2);
  // jet bridges
  for (int g = 0; g < NG; g++) {
    Stand &s = S->st[g];
    int rx = GX[g] - 16, y = NOSE_Y + 3;
    int dx = (s.turn != T_NONE && s.turn != T_INBOUND) ? door_x(g, S->pl[s.plane].kind) : GX[g] - 4;
    int len = (int) (s.bridge * (dx - rx));
    int len_stow = 4;
    int L = std::max(len, len_stow);
    rect(rx, y, L + 1, 3, rgb(150, 154, 162)), rect(rx, y, L + 1, 1, rgb(120, 124, 132));
    rect(rx + L - 1, y - 1, 2, 5, rgb(90, 94, 102));  // the cab
    rect(rx - 1, y - 1, 3, 4, rgb(80, 84, 92));
    if (night) put(rx + L / 2, y + 1, rgb(255, 230, 160));
  }
  // passengers in the bridges
  for (auto &q : S->pax)
    if (q.live) put((int) q.x, (int) (q.y + 0.5f), q.col);
  // ground vehicles under the planes, planes and their shadows
  for (auto &v : S->vh)
    if (v.live) draw_veh(v, night);
  for (auto &p : S->pl)
    if (p.state != P_NONE) draw_plane(p, true, night);
  for (auto &p : S->pl)
    if (p.state != P_NONE) draw_plane(p, false, night);
  // the pushback tug stays on top of the nose it is pushing
  for (auto &v : S->vh)
    if (v.live && v.kind == V_PUSH) draw_veh(v, night);
  // working details: hose, belt bags, chocks
  for (int g = 0; g < NG; g++) {
    Stand &s = S->st[g];
    if (s.turn < T_PARKED || s.turn > T_PUSHREADY) continue;
    Plane &p = S->pl[s.plane];
    put(GX[g], NOSE_Y + 3, rgb(255, 120, 0));  // chocks at the nose gear
    for (auto &v : S->vh) {
      if (!v.live || v.stand != g || v.phase != VG_WORK) continue;
      if (v.kind == V_FUEL) {  // hose to the wing
        int x0 = (int) v.x, y0 = (int) v.y - 3, x1 = GX[g] + (int) (KINDS[p.kind].span * 0.22f);
        for (int x = std::min(x0, x1); x <= std::max(x0, x1); x++) put(x, y0, rgb(30, 30, 30));
      }
      if (v.kind == V_TUG) {  // a bag riding the belt
        Veh *b = find(g, V_BELT);
        if (b && b->phase == VG_WORK) {
          int ph = v.t % 80, n = 6;
          int a = v.outbound ? ph * n / 80 : n - 1 - ph * n / 80;
          put((int) b->x, (int) b->y - 1 - a, rgb(200, 60, 60));
        }
      }
    }
  }
}
}  // namespace apron
}  // namespace diorama
