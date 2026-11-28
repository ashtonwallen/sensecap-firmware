// Intersection: a four-way crossing from above. Signals cycle; cars, vans, buses, trucks, taxis,
// a police car, motorbikes and bikes come from all four ways and go straight or turn, queue at red,
// and left turns wait for a gap. People cross on all four crosswalks with the walk signal; those
// meeting head-on each step to their right, so the crowds sort themselves into lanes.
// Busier at rush hour and lunch, quiet at night with headlights and lit windows.
// Tap: someone presses the crossing button, and the next walk is a long one.
#pragma once

namespace diorama {
namespace cross {
static const float C = 80, U0 = 100, LO = 4.5f, L1 = U0 - 9, S_STOP = U0 - 17.5f;
static const float ARC_R = 1.5708f * 4.5f, ARC_L = 1.5708f * 13.5f;
static const int NV = 44, NPED = 110;
static const int FX[4] = {0, 1, 0, -1}, FY[4] = {-1, 0, 1, 0};  // forward: north-, east-, south-, westbound
static const int RX[4] = {1, 0, -1, 0}, RY[4] = {0, 1, 0, -1};  // right of forward

enum Kind { SEDAN, HATCH, SUV, PICKUP, VAN, BUS, BOX, TAXI, POLICE, MOTO, BIKE, NKIND };
struct KindInfo { uint8_t len, wid; float vmax, acc; uint8_t weight; };
static const KindInfo KINDS[NKIND] = {
    {8, 4, 0.95f, 0.030f, 26}, {7, 4, 0.95f, 0.032f, 12}, {8, 4, 0.9f, 0.028f, 18}, {9, 4, 0.9f, 0.026f, 10},
    {8, 4, 0.85f, 0.024f, 6},  {15, 5, 0.7f, 0.015f, 3},  {12, 5, 0.75f, 0.016f, 4}, {8, 4, 0.95f, 0.032f, 5},
    {8, 4, 1.0f, 0.034f, 1},   {4, 1, 1.05f, 0.045f, 4},  {3, 1, 0.45f, 0.020f, 5}};

struct Veh { float s, v, vo; uint8_t d, m, kind, live, brake; uint16_t col, stuck; };
struct Pt { float x, y, hx, hy; };
struct Ped {
  float x, y, vx, vy, tx, ty, speed, lat;
  int8_t state, leg, corner, from, hops;
  uint8_t live;
  uint16_t shirt, hair;
};
enum { P_WALK, P_WAIT, P_CROSS, P_LEAVE };

inline Veh veh[NV];
inline Pt vfront[NV], vmid[NV], vrear[NV];
inline Ped ped[NPED];
inline uint16_t *bg = nullptr;
inline int phase = 0, phase_t = 0, green_len = 300;
inline bool long_walk = false, long_now = false;
static const int NWIN = 90;
inline uint8_t win_x[NWIN], win_y[NWIN], win_on[NWIN];
inline int nwin = 0;
inline bool busy[4];  // someone on each crosswalk

static const float CORNER[4][2] = {{67.5f, 67.5f}, {92.5f, 67.5f}, {92.5f, 92.5f}, {67.5f, 92.5f}};  // NW NE SE SW
static const float ENDS[4][2][2] = {{{67.5f, -3}, {-3, 67.5f}},
                                    {{92.5f, -3}, {163, 67.5f}},
                                    {{163, 92.5f}, {92.5f, 163}},
                                    {{67.5f, 163}, {-3, 92.5f}}};
static const int LAMP[4][2] = {{63, 63}, {97, 63}, {97, 97}, {63, 97}};

inline float path_len(int m) { return L1 + (m == 0 ? 18 : (m == 1 ? ARC_R : ARC_L)) + (U0 - 9); }
inline int exit_leg(int d, int m) { return m == 0 ? (d + 2) % 4 : (m == 1 ? (d + 3) % 4 : (d + 1) % 4); }

inline Pt path_pos(int d, int m, float s, float vo) {
  float u, v, hu = 1, hv = 0;
  if (s < L1) u = -U0 + s, v = LO;
  else {
    float a = s - L1;
    if (m == 0) u = -9 + a, v = LO;
    else if (m == 1) {
      if (a < ARC_R) {
        float th = a / 4.5f;
        u = -9 + 4.5f * sinf(th), v = 9 - 4.5f * cosf(th), hu = cosf(th), hv = sinf(th);
      } else u = -4.5f, v = 9 + (a - ARC_R), hu = 0, hv = 1;
    } else {
      if (a < ARC_L) {
        float th = a / 13.5f;
        u = -9 + 13.5f * sinf(th), v = -9 + 13.5f * cosf(th), hu = cosf(th), hv = -sinf(th);
      } else u = 4.5f, v = -9 - (a - ARC_L), hu = 0, hv = -1;
    }
  }
  u += -hv * vo, v += hu * vo;  // offset to the right of the heading
  return {C + FX[d] * u + RX[d] * v, C + FY[d] * u + RY[d] * v, FX[d] * hu + RX[d] * hv, FY[d] * hu + RY[d] * hv};
}

inline bool dark() {
  float rise, set, h = local_hours();
  sun_times(rise, set);
  return h < rise - 0.3f || h > set + 0.3f;
}
inline float traffic_rate() {  // vehicles per second per approach
  float h = local_hours();
  if (h < 5.5f) return 0.02f;
  if (h < 6.5f) return 0.06f;
  if (h < 7) return 0.1f;
  if (h < 9.5f) return 0.17f;  // morning rush
  if (h < 11.5f) return 0.1f;
  if (h < 13.5f) return 0.14f;  // lunch
  if (h < 15.5f) return 0.1f;
  if (h < 18.5f) return 0.18f;  // evening rush
  if (h < 21) return 0.08f;
  return 0.045f;
}
inline float ped_rate() {  // people per second, all corners
  float h = local_hours();
  if (h < 6) return 0.05f;
  if (h < 7) return 0.3f;
  if (h < 9.5f) return 1.0f;
  if (h < 11.5f) return 0.8f;
  if (h < 13.5f) return 1.3f;
  if (h < 16) return 0.9f;
  if (h < 18.5f) return 1.1f;
  if (h < 22) return 0.5f;
  return 0.12f;
}

// signals: 0 NS green, 1 NS yellow, 2 all red, 3 EW green, 4 EW yellow, 5 all red
inline int light(int d) {  // 0 red, 1 yellow, 2 green
  int p = (d == 0 || d == 2) ? phase : (phase + 3) % 6;
  return p == 0 ? 2 : (p == 1 ? 1 : 0);
}
inline int walk(int leg) {  // 0 don't walk, 1 walk, 2 flashing; legs 1 and 3 cross with north-south traffic
  int p = (leg == 1 || leg == 3) ? phase : (phase + 3) % 6;
  if (p != 0) return 0;
  return phase_t < green_len - 130 ? 1 : 2;
}

inline void build_bg() {
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  nwin = 0;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      bool vroad = x >= 71 && x <= 89, hroad = y >= 71 && y <= 89;
      bool vwalk = (x >= 65 && x <= 70) || (x >= 90 && x <= 95), hwalk = (y >= 65 && y <= 70) || (y >= 90 && y <= 95);
      uint16_t c = rgb(110, 108, 104);
      uint32_t r = rnd();
      if (vroad || hroad) {
        c = (r % 7 == 0) ? rgb(78, 80, 86) : ((r % 7 == 1) ? rgb(58, 60, 66) : rgb(68, 70, 76));
      } else if (vwalk || hwalk) {
        c = (r % 9 == 0) ? rgb(176, 174, 166) : rgb(192, 190, 182);
        if ((vwalk && !hwalk && y % 6 == 0) || (hwalk && !vwalk && x % 6 == 0)) c = rgb(162, 160, 152);  // joints
        if (x == 70 || x == 90 || y == 70 || y == 90) c = rgb(150, 148, 142);                          // kerb
      }
      bg[y * W + x] = c;
    }
  auto roof = [](int x0, int y0, int x1, int y1, uint16_t base) {
    for (int y = y0; y <= y1; y++)
      for (int x = x0; x <= x1; x++) {
        uint16_t c = base;
        if (x == x0 || y == y0 || x == x1 || y == y1) c = mix(base, rgb(255, 255, 255), 0.25f);  // parapet
        else if (x == x0 + 1 || y == y1 - 1) c = mix(base, rgb(0, 0, 0), 0.2f);                  // its shadow
        else if (((x * 7 + y * 3) % 23) == 0) c = mix(base, rgb(0, 0, 0), 0.1f);
        bg[y * W + x] = c;
      }
    for (int k = 0; k < 2; k++) {  // rooftop units
      int ux = x0 + 3 + (int) (rnd() % std::max(1, x1 - x0 - 7)), uy = y0 + 3 + (int) (rnd() % std::max(1, y1 - y0 - 7));
      for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++) bg[(uy + j) * W + ux + i] = (i + j) % 2 ? rgb(170, 172, 176) : rgb(140, 142, 148);
    }
    for (int k = 0; k < 9 && nwin < NWIN; k++) {  // skylights, lit at night
      int wx = x0 + 3 + (int) (rnd() % std::max(1, x1 - x0 - 5)), wy = y0 + 3 + (int) (rnd() % std::max(1, y1 - y0 - 5));
      win_x[nwin] = wx, win_y[nwin] = wy, win_on[nwin] = rnd() % 3 != 0, nwin++;
      bg[wy * W + wx] = rgb(70, 86, 100);
    }
  };
  auto tree = [](int cx, int cy, int r) {
    for (int j = -r; j <= r; j++)
      for (int i = -r; i <= r; i++)
        if (i * i + j * j <= r * r && cx + i >= 0 && cx + i < W && cy + j >= 0)
          bg[(cy + j) * W + cx + i] = (i < 0 && j < 0) ? rgb(74, 128, 54) : ((i + j) & 1 ? rgb(40, 92, 40) : rgb(48, 102, 44));
  };
  roof(2, 2, 40, 30, rgb(126, 92, 74)), roof(44, 2, 61, 30, rgb(96, 100, 110)), roof(2, 34, 61, 62, rgb(150, 146, 140));
  for (int y = 0; y < 64; y++)  // a pocket park on the north-east corner
    for (int x = 96; x < W; x++) bg[y * W + x] = (rnd() % 5 == 0) ? rgb(84, 130, 58) : rgb(98, 146, 66);
  for (int x = 98; x < W; x++) bg[40 * W + x] = bg[41 * W + x] = rgb(200, 190, 162);
  for (int y = 0; y < 40; y++) bg[y * W + 126] = bg[y * W + 127] = rgb(200, 190, 162);
  tree(108, 14, 6), tree(146, 18, 7), tree(112, 54, 5), tree(142, 54, 6), tree(156, 4, 4);
  roof(98, 98, 128, 157, rgb(112, 118, 128)), roof(131, 98, 157, 126, rgb(160, 120, 90)), roof(131, 129, 157, 157, rgb(136, 130, 120));
  roof(2, 98, 30, 157, rgb(170, 164, 150)), roof(33, 98, 62, 125, rgb(90, 96, 104)), roof(33, 128, 62, 157, rgb(132, 96, 80));
  uint16_t yel = rgb(226, 190, 60), wht = rgb(236, 236, 230);
  for (int k = 0; k < H; k++)
    if (k < 63 || k > 97) bg[k * W + 79] = bg[k * W + 81] = bg[79 * W + k] = bg[81 * W + k] = yel;
  for (int i = 0; i < 9; i++) {  // stop lines across the incoming lanes
    bg[97 * W + 81 + i] = wht, bg[63 * W + 71 + i] = wht;
    bg[(81 + i) * W + 63] = wht, bg[(71 + i) * W + 97] = wht;
  }
  for (int a = 71; a <= 89; a += 2)  // zebras
    for (int b = 0; b < 6; b++) bg[(65 + b) * W + a] = bg[(90 + b) * W + a] = bg[a * W + 65 + b] = bg[a * W + 90 + b] = rgb(232, 232, 226);
  for (auto &l : LAMP) bg[l[1] * W + l[0]] = rgb(56, 56, 60);
}

inline void step();
inline void init() {
  if (!bg) build_bg();
  for (auto &v : veh) v.live = 0;
  for (auto &p : ped) p.live = 0;
  phase = 0, phase_t = 0, green_len = 300, long_walk = long_now = false;
  for (int k = 0; k < 900; k++) step();  // start with the street already going
}

inline void tap(int x, int y) {
  (void) x, (void) y;
  long_walk = true;
}

inline void spawn_vehicle(int d) {
  for (auto &v : veh)
    if (v.live && v.d == d && v.s < KINDS[v.kind].len + 4) return;  // no room at the edge yet
  bool nightish = dark();
  for (auto &v : veh) {
    if (v.live) continue;
    int total = 0;
    for (int k = 0; k < NKIND; k++) total += (k == BIKE && nightish) ? 1 : KINDS[k].weight;
    int r = rnd() % total, k = 0;
    for (; k < NKIND - 1; k++) {
      int w = (k == BIKE && nightish) ? 1 : KINDS[k].weight;
      if (r < w) break;
      r -= w;
    }
    v.kind = k, v.d = d, v.s = 0, v.v = KINDS[k].vmax * 0.8f, v.live = 1, v.brake = 0, v.stuck = 0;
    int t = rnd() % 10;
    v.m = t < 6 ? 0 : (t < 8 ? 1 : 2), v.vo = 0;
    if (k == BIKE) v.m = t < 7 ? 0 : 1, v.vo = 2.6f;  // bikes keep to the right edge of the lane
    static const uint16_t paint[16] = {rgb(200, 30, 36),   rgb(30, 60, 140),  rgb(220, 220, 224), rgb(30, 30, 34),
                                       rgb(150, 154, 160), rgb(90, 110, 70),  rgb(30, 110, 150),  rgb(140, 20, 40),
                                       rgb(240, 240, 236), rgb(80, 84, 92),   rgb(200, 120, 40),  rgb(60, 40, 90),
                                       rgb(170, 180, 190), rgb(20, 60, 50),   rgb(120, 160, 60),  rgb(110, 70, 50)};
    v.col = paint[rnd() % 16];
    if (k == TAXI) v.col = rgb(246, 196, 30);
    if (k == BUS) v.col = rgb(30, 90, 170);
    if (k == POLICE) v.col = rgb(24, 24, 30);
    return;
  }
}

inline void set_leave(Ped &p) {
  int e = rnd() % 2;
  bool along_x = ENDS[p.corner][e][0] < 0 || ENDS[p.corner][e][0] > W;
  p.state = P_LEAVE, p.leg = -1;
  p.tx = ENDS[p.corner][e][0] + (along_x ? 0 : p.lat), p.ty = ENDS[p.corner][e][1] + (along_x ? p.lat : 0);
}

inline void spawn_ped() {
  for (auto &p : ped) {
    if (p.live) continue;
    int c = rnd() % 4, e = rnd() % 2;
    p = {};
    p.live = 1, p.corner = c, p.from = -1, p.hops = 1 + (rnd() % 3 == 0), p.state = P_WALK, p.leg = -1;
    p.lat = frange(-1.6f, 1.6f), p.speed = frange(0.28f, 0.45f);
    bool along_x = ENDS[c][e][0] < 0 || ENDS[c][e][0] > W;  // arriving along an east-west sidewalk
    float f = frand() * 0.8f;  // out of a door somewhere along the block
    p.x = ENDS[c][e][0] + (CORNER[c][0] - ENDS[c][e][0]) * f + (along_x ? 0 : p.lat);
    p.y = ENDS[c][e][1] + (CORNER[c][1] - ENDS[c][e][1]) * f + (along_x ? p.lat : 0);
    p.tx = CORNER[c][0] + p.lat, p.ty = CORNER[c][1] + p.lat;
    static const uint16_t shirts[10] = {rgb(220, 60, 50), rgb(40, 90, 180), rgb(240, 240, 236), rgb(30, 30, 30),   rgb(60, 150, 80),
                                        rgb(240, 180, 40), rgb(150, 60, 150), rgb(120, 120, 130), rgb(250, 130, 160), rgb(60, 170, 190)};
    static const uint16_t hairs[5] = {rgb(30, 22, 16), rgb(80, 50, 30), rgb(200, 170, 110), rgb(150, 150, 150), rgb(20, 20, 20)};
    p.shirt = shirts[rnd() % 10], p.hair = hairs[rnd() % 5];
    return;
  }
}

inline void plan_crossing(Ped &p) {  // at a corner: pick a crosswalk (not the one just crossed), line up at its kerb
  int c = p.corner, to = (c + 1) % 4;
  if (rnd() % 2) to = (c + 3) % 4;
  if (to == p.from) to = (c + 1) % 4 == to ? (c + 3) % 4 : (c + 1) % 4;
  int edge = to == (c + 1) % 4 ? c : to;  // the crosswalk between corners edge and edge+1
  p.leg = (edge + 2) % 4;
  float ux = (CORNER[to][0] - CORNER[c][0]) / 25, uy = (CORNER[to][1] - CORNER[c][1]) / 25;
  p.tx = CORNER[c][0] + ux * 2.5f - uy * p.lat, p.ty = CORNER[c][1] + uy * 2.5f + ux * p.lat;
  p.from = c, p.corner = to, p.state = P_WAIT;
}

inline void step() {
  // signals
  phase_t++;
  int len = phase % 3 == 0 ? green_len : (phase % 3 == 1 ? 60 : 30);
  if (phase_t >= len) {
    phase = (phase + 1) % 6, phase_t = 0;
    if (phase % 3 == 0) {
      float r = traffic_rate();
      green_len = r > 0.15f ? 380 : (r > 0.07f ? 300 : 240);
      long_now = long_walk, long_walk = false;
      if (long_now) green_len += 240;
    }
  }
  // arrivals
  float vr = traffic_rate() / 20;
  for (int d = 0; d < 4; d++)
    if (frand() < vr) spawn_vehicle(d);
  if (frand() < ped_rate() / 20) spawn_ped();
  for (auto &b : busy) b = false;
  for (auto &p : ped)
    if (p.live && p.state == P_CROSS) busy[p.leg] = true;
  // where everyone is
  for (int i = 0; i < NV; i++) {
    Veh &v = veh[i];
    if (!v.live) continue;
    int L = KINDS[v.kind].len;
    vfront[i] = path_pos(v.d, v.m, v.s, v.vo);
    vmid[i] = path_pos(v.d, v.m, v.s - L * 0.5f, v.vo);
    vrear[i] = path_pos(v.d, v.m, v.s - L + 1, v.vo);
  }
  // vehicles
  for (int i = 0; i < NV; i++) {
    Veh &v = veh[i];
    if (!v.live) continue;
    const KindInfo &k = KINDS[v.kind];
    float limit = 1e9f;
    int lt = light(v.d);
    if (v.s <= S_STOP + 0.5f) {
      bool stop = lt == 0 || (lt == 1 && S_STOP - v.s > v.v * v.v / 0.16f + 1);
      if (!stop && !busy[v.d] && v.s > S_STOP - 12) {  // don't block the box: is there room on the far side?
        Pt e = path_pos(v.d, v.m, L1 + (v.m == 0 ? 18 : (v.m == 1 ? ARC_R : ARC_L)) + k.len + 1, 0);
        for (int j = 0; j < NV && !stop; j++) {
          if (j == i || !veh[j].live || veh[j].v > 0.3f) continue;
          const Pt *pts[3] = {&vfront[j], &vmid[j], &vrear[j]};
          for (auto *p : pts)
            if (fabsf(p->x - e.x) < 3.5f && fabsf(p->y - e.y) < 3.5f) stop = true;
        }
      }
      if (stop || busy[v.d]) limit = S_STOP;
    }
    float wait_at = v.m == 2 ? L1 + 2 : L1;
    if (v.s <= wait_at + 0.5f) {
      if (busy[exit_leg(v.d, v.m)]) limit = std::min(limit, wait_at);
      if (v.m == 2 && lt == 2) {  // left turn: wait for a gap in the oncoming traffic
        int od = (v.d + 2) % 4;
        for (auto &o : veh)
          if (o.live && o.d == od && o.m != 2 && o.v > 0.12f && o.s > L1 - 38 && o.s < L1 + 14) {
            limit = std::min(limit, wait_at);
            break;
          }
      }
    }
    bool in_box = v.s > S_STOP + 1;
    if (v.stuck < (in_box ? 120 : 700)) {  // the nearest thing ahead (a long jam in the box breaks itself)
      float hx = vfront[i].hx, hy = vfront[i].hy, fx = vfront[i].x, fy = vfront[i].y, gap = 1e9f;
      for (int j = 0; j < NV; j++) {
        if (j == i || !veh[j].live) continue;
        // once committed to the box, only traffic going the same way matters (the signals keep the rest apart)
        if (in_box && vfront[j].hx * hx + vfront[j].hy * hy < 0.5f && vrear[j].hx * hx + vrear[j].hy * hy < 0.5f) continue;
        float lim = (k.wid + KINDS[veh[j].kind].wid) * 0.45f + 0.4f;
        const Pt *pts[3] = {&vfront[j], &vmid[j], &vrear[j]};
        for (auto *p : pts) {
          float dx = p->x - fx, dy = p->y - fy, along = dx * hx + dy * hy;
          if (along <= 0.2f || along > 26) continue;
          if (fabsf(dx * hy - dy * hx) < lim) gap = std::min(gap, along);
        }
      }
      if (gap < 1e8f) limit = std::min(limit, v.s + gap - 2.0f);
    }
    float vmax = k.vmax;
    if (v.m == 1 && v.s > L1 - 16 && v.s < L1 + ARC_R + 2) vmax = std::min(vmax, 0.42f);
    if (v.m == 2 && v.s > L1 - 16 && v.s < L1 + ARC_L + 2) vmax = std::min(vmax, 0.6f);
    float room = limit - v.s - 0.3f, vdes = room <= 0 ? 0 : std::min(vmax, sqrtf(2 * 0.09f * room));
    if (vdes < v.v) v.brake = v.v - vdes > 0.01f, v.v = std::max(vdes, v.v - 0.2f);
    else v.brake = 0, v.v = std::min(vdes, v.v + k.acc);
    v.stuck = (v.v < 0.02f && (lt == 2 || in_box)) ? v.stuck + 1 : 0;
    v.s += v.v;
    if (v.s - k.len > path_len(v.m)) v.live = 0;
  }
  // people
  for (auto &p : ped) {
    if (!p.live) continue;
    float dx = p.tx - p.x, dy = p.ty - p.y, d = sqrtf(dx * dx + dy * dy) + 1e-3f;
    if (p.state == P_WAIT) {
      if (d > 0.6f) p.vx = dx / d * 0.25f, p.vy = dy / d * 0.25f;  // shuffle up to the kerb
      else p.vx = p.vy = 0;
      if (walk(p.leg) == 1 && d < 3) {  // off to the far kerb, keeping their place across the zebra
        float ux = (CORNER[p.corner][0] - CORNER[p.from][0]) / 25, uy = (CORNER[p.corner][1] - CORNER[p.from][1]) / 25;
        p.tx = CORNER[p.corner][0] - ux * 2.5f - uy * p.lat, p.ty = CORNER[p.corner][1] - uy * 2.5f + ux * p.lat;
        p.state = P_CROSS;
      }
    } else {
      float sp = p.speed * (p.state == P_CROSS && walk(p.leg) != 1 ? 1.5f : 1);  // hurry on the flashing hand
      float hx = dx / d, hy = dy / d;
      float fx = (hx * sp - p.vx) * 0.2f, fy = (hy * sp - p.vy) * 0.2f;
      for (auto &q : ped) {
        if (&q == &p || !q.live) continue;
        float ox = q.x - p.x, oy = q.y - p.y;
        if (fabsf(ox) > 6 || fabsf(oy) > 6) continue;
        float o2 = ox * ox + oy * oy;
        if (o2 < 2.6f * 2.6f && o2 > 1e-4f) {
          float od = sqrtf(o2);
          fx -= ox / od * (2.6f - od) * 0.12f, fy -= oy / od * (2.6f - od) * 0.12f;
        }
        float ahead = ox * hx + oy * hy, side = ox * hy - oy * hx;
        if (ahead > 0 && ahead < 6 && fabsf(side) < 2.2f) {
          float qa = q.vx * hx + q.vy * hy;
          if (qa < -0.05f) fx += -hy * 0.05f, fy += hx * 0.05f;  // coming the other way: step to my right
          else {                                                   // going my way: fall in behind them
            float pa = p.vx * hx + p.vy * hy;
            if (ahead < 3 && pa > qa) fx -= hx * (pa - qa) * 0.3f, fy -= hy * (pa - qa) * 0.3f;
          }
        }
      }
      p.vx += fx, p.vy += fy;
      float v = sqrtf(p.vx * p.vx + p.vy * p.vy), vm = sp * 1.3f;
      if (v > vm) p.vx *= vm / v, p.vy *= vm / v;
      bool there = d < 1.2f;
      if (p.state == P_CROSS) {  // over once past the far kerb, however crowded it is there
        float ux = (CORNER[p.corner][0] - CORNER[p.from][0]) / 25, uy = (CORNER[p.corner][1] - CORNER[p.from][1]) / 25;
        there = (p.x - CORNER[p.from][0]) * ux + (p.y - CORNER[p.from][1]) * uy > 22.0f;
      }
      if (there) {
        if (p.state == P_LEAVE) p.live = 0;
        else if (p.state == P_CROSS && --p.hops <= 0) set_leave(p);
        else plan_crossing(p);
      }
    }
    p.x += p.vx, p.y += p.vy;
    if (p.state == P_CROSS) {  // keep to the zebra
      float band = (p.leg == 1 || p.leg == 2) ? 67.5f : 92.5f;
      if (p.leg == 0 || p.leg == 2) p.y = std::clamp(p.y, band - 2.4f, band + 2.4f);
      else p.x = std::clamp(p.x, band - 2.4f, band + 2.4f);
    }
  }
}

inline void draw_vehicle(int i, bool night) {
  Veh &v = veh[i];
  const KindInfo &k = KINDS[v.kind];
  // One rigid body, posed at the middle of the vehicle and filled pixel by pixel, so it keeps its
  // shape through a turn instead of bending along the curve.
  float half = (k.len - 1) * 0.5f, wh = (k.wid - 1) * 0.5f;
  Pt p = path_pos(v.d, v.m, v.s - half, v.vo);
  int reach_px = (int) (half + wh) + 2, cx = (int) floorf(p.x + 0.5f), cy = (int) floorf(p.y + 0.5f);
  for (int yy = cy - reach_px; yy <= cy + reach_px; yy++) {
    for (int xx = cx - reach_px; xx <= cx + reach_px; xx++) {
      float ddx = xx - p.x, ddy = yy - p.y;
      int li = (int) floorf(half - (ddx * p.hx + ddy * p.hy) + 0.5f);
      int w = (int) floorf(wh + (-ddx * p.hy + ddy * p.hx) + 0.5f);
      if (li < 0 || li >= k.len || w < 0 || w >= k.wid) continue;
      uint16_t c = v.col;
      bool edge = w == 0 || w == k.wid - 1, inner = !edge && li > 2 && li < k.len - 2;
      switch (v.kind) {
        case BUS:
          if (li == 1) c = rgb(40, 50, 60);
          else if (edge && li > 2 && li < k.len - 1 && li % 2) c = rgb(150, 190, 220);
          else if (!edge) c = rgb(236, 236, 232);
          break;
        case BOX:
          if (li < 4) c = (li == 1) ? rgb(40, 50, 60) : v.col;
          else c = (edge || li == 4) ? rgb(196, 196, 192) : rgb(240, 240, 236);
          break;
        case PICKUP:
          if (li == 2) c = rgb(40, 50, 60);
          else if (li >= 5) c = (edge || li == k.len - 1) ? v.col : mix(v.col, rgb(0, 0, 0), 0.45f);
          break;
        case VAN:
          if (li == 1) c = rgb(40, 50, 62);
          else if (inner) c = mix(v.col, rgb(255, 255, 255), 0.18f);
          break;
        case MOTO: c = li == 1 ? rgb(60, 60, 70) : (li == 2 ? rgb(200, 60, 40) : rgb(30, 30, 34)); break;
        case BIKE: c = li == 1 ? rgb(60, 140, 200) : rgb(40, 40, 44); break;
        default:
          if (li == 2) c = rgb(40, 50, 62);                   // windscreen
          else if (li == k.len - 2) c = rgb(50, 60, 72);      // rear window
          else if (inner) c = mix(v.col, rgb(255, 255, 255), v.kind == SUV ? 0.04f : 0.14f);  // roof
          if (v.kind == POLICE && edge && li >= 3 && li <= k.len - 3) c = rgb(240, 240, 240);
          if (v.kind == POLICE && li == 4 && !edge) c = (frame_no / 4 + w) & 1 ? rgb(230, 30, 30) : rgb(30, 70, 240);
          if (v.kind == TAXI && li == 4 && !edge) c = rgb(250, 250, 220);
          break;
      }
      if (v.kind != BIKE && edge) {
        if (li == k.len - 1 && (v.brake || night)) c = v.brake ? rgb(255, 40, 30) : rgb(170, 30, 30);
        if (li == 0 && night) c = rgb(255, 250, 210);
      }
      put(xx, yy, c);
    }
  }
  if (night) {  // headlights on the road ahead
    Pt f = vfront[i];
    int reach = v.kind == BIKE ? 3 : 7;
    for (int q = 2; q <= reach; q++) {
      int g = 60 - q * 7, spread = q / 4 + 1;
      for (int w = -1; w <= 1; w++)
        add_light((int) (f.x + f.hx * q - f.hy * w * spread + 0.5f), (int) (f.y + f.hy * q + f.hx * w * spread + 0.5f), g, g, g * 3 / 4);
    }
  }
}

inline void draw() {
  memcpy(px, bg, W * H * 2);
  bool night = dark();
  for (int k = 0; k < nwin; k++) {
    if (night && rnd() % 6000 == 0) win_on[k] ^= 1;
    if (night && win_on[k]) put(win_x[k], win_y[k], rgb(255, 214, 120));
  }
  if (night)  // street lights
    for (auto &l : LAMP)
      for (int j = -9; j <= 9; j++)
        for (int i = -9; i <= 9; i++) {
          int d2 = i * i + j * j;
          if (d2 <= 81) {
            int g = 46 - d2 * 46 / 81;
            add_light(l[0] + i, l[1] + j, g, g * 4 / 5, g / 2);
          }
        }
  for (int i = 0; i < NV; i++)
    if (veh[i].live) draw_vehicle(i, night);
  for (auto &p : ped) {
    if (!p.live) continue;
    int x = (int) (p.x + 0.5f), y = (int) (p.y + 0.5f);
    put(x, y, p.shirt), put(x, y - 1, p.hair);
    if (fabsf(p.vx) + fabsf(p.vy) > 0.08f && ((frame_no / 4 + x) & 1))  // a stride
      put(x + (fabsf(p.vx) > fabsf(p.vy) ? (p.vx > 0 ? -1 : 1) : 0), y + 1, rgb(40, 40, 60));
  }
  static const int head[4][2] = {{97, 99}, {61, 97}, {62, 61}, {98, 62}};  // each approach's signal, near right
  for (int d = 0; d < 4; d++) {
    int l = light(d), x = head[d][0], y = head[d][1];
    put(x + 1, y, rgb(20, 20, 20));
    put(x, y, l == 0 ? rgb(255, 40, 30) : (l == 1 ? rgb(255, 190, 0) : rgb(40, 255, 110)));
  }
  static const int wk[4][2][2] = {{{69, 97}, {91, 97}}, {{63, 69}, {63, 91}}, {{69, 63}, {91, 63}}, {{97, 69}, {97, 91}}};
  for (int leg = 0; leg < 4; leg++) {  // walk signals: white figure, orange hand, flashing hand
    int w = walk(leg);
    uint16_t c = w == 1 ? rgb(250, 250, 250) : ((w == 2 && (frame_no / 8) & 1) ? rgb(70, 50, 40) : rgb(255, 120, 30));
    for (auto &e : wk[leg]) put(e[0], e[1], c);
  }
}
}  // namespace cross
}  // namespace diorama
