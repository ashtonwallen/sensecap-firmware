// Tugboats: a container port from above. Ships (container ship, tanker, bulk carrier, car
// carrier) come in through the breakwater; tugs go out, push them sideways onto a free berth,
// and later pull them off, turn them round and see them out. Gantry cranes lift boxes off a
// container ship onto the quay and load others back on; yard tractors stack them in coloured
// rows, lorries come through the gate to fetch and deliver. Deck, quay and tug lights at night.
// Tap: a ship sounds its horn and the free tugs hurry over to it.
#pragma once

namespace diorama {
namespace tug {
static const int QY = 56, LANE = 104, NSH = 2, NTUG = 4, NCR = 4, NVEH = 6, YC = 20, YR = 4;
static const int BERTH_X[2] = {46, 118};
enum { BOX, TANK, BULK, CARS };
enum { GONE, IN, WAIT, PUSH, MOORED, CALL, PULL, TURN, OUT };
struct Ship {
  float x, y, h, v, wd, len;
  uint8_t type, state, berth, horn; int16_t t;
  int16_t unload, load;
  uint16_t slot[48]; uint8_t cols, rows;
  uint16_t hull;
};
struct Tug { float x, y, h, v; int8_t ship, spot; int16_t standby; float wx[6], wy[6]; uint8_t wi; };
struct Crane { float x, tx, ty, ty_goal; uint16_t carry; uint8_t phase, slot; uint16_t buf[2]; uint8_t nbuf; };
struct Veh { float x, y; uint8_t job, step, ext; uint16_t carry; int16_t tx, ty, cr; };
struct State {
  Ship sh[NSH];
  Tug tg[NTUG];
  Crane cr[NCR];
  Veh vh[NVEH];
  uint8_t stack[YC * YR]; uint16_t scol[YC * YR][4];
  int next_ship, dark_was;
};
inline State *S = nullptr;
inline uint16_t *bg_day = nullptr, *bg_night = nullptr;

static const uint16_t BOXC[] = {0xC0E0, 0x2A9F, 0x0480, 0xFC00, 0x8C51, 0xE8A4, 0x3B5F, 0xFFE0, 0xA145, 0x7BEF};

inline bool dark_now() {
  float lh = local_hours(), r, s;
  sun_times(r, s);
  return lh < r - 0.3f || lh > s + 0.3f;
}

inline int yard_x(int c) { return 8 + c * 7 + (c / 5) * 2; }
inline int yard_y(int r) { return 14 + r * 7; }

inline void build_bg(uint16_t *bg, bool dark) {
  uint32_t seed = 99;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      seed = seed * 1103515245u + 12345u;
      uint16_t c;
      if (y < QY) {  // concrete, with painted lanes
        c = dark ? rgb(40, 42, 48) : rgb(170, 168, 160);
        if ((seed >> 16) % 7 == 0) c = mix(c, rgb(0, 0, 0), 0.06f);
        if (y >= 3 && y <= 9) c = dark ? rgb(30, 30, 34) : rgb(84, 84, 88);  // the road to the gate
        if (y == 6 && x % 6 < 3) c = dark ? rgb(120, 110, 60) : rgb(240, 220, 120);
        if (y == 42 || y == 52) c = dark ? rgb(60, 60, 64) : rgb(110, 110, 114);  // crane rails
        if (y >= QY - 2) c = dark ? rgb(70, 66, 60) : rgb(200, 196, 186);           // quay edge
        if (y == QY - 1 && x % 9 == 4) c = rgb(30, 30, 30);                          // bollards
      } else {
        float d = y - QY;
        c = dark ? mix(rgb(14, 26, 52), rgb(8, 16, 36), d / 100) : mix(rgb(52, 120, 140), rgb(34, 90, 120), d / 100);
        if ((seed >> 16) % 29 == 0) c = mix(c, dark ? rgb(40, 60, 100) : rgb(110, 170, 190), 0.4f);
      }
      // breakwater with a light at the end, and the tug pier
      if (y >= 136 && y <= 140 && x < 100) c = ((x + y) % 3) ? (dark ? rgb(60, 60, 64) : rgb(130, 126, 120)) : (dark ? rgb(44, 44, 48) : rgb(100, 98, 94));
      if (x >= 6 && x <= 9 && y >= QY && y < 120) c = dark ? rgb(60, 50, 40) : rgb(120, 96, 70);
      bg[y * W + x] = c;
    }
  for (int j = -1; j <= 1; j++)
    for (int i = -1; i <= 1; i++) bg[(138 + j) * W + 100 + i] = rgb(220, 60, 50);
  // yard slots painted on the ground
  for (int r = 0; r < YR; r++)
    for (int c = 0; c < YC; c++) {
      int x0 = yard_x(c), y0 = yard_y(r);
      for (int i = -1; i <= 6; i++) bg[(y0 - 1) * W + x0 + i] = bg[(y0 + 3) * W + x0 + i] = dark ? rgb(70, 70, 60) : rgb(220, 214, 180);
    }
  if (dark)  // pools of light under the quay lamps
    for (int k = 0; k < 6; k++) {
      int lx = 14 + k * 27, ly = 47;
      for (int j = -12; j <= 12; j++)
        for (int i = -14; i <= 14; i++) {
          float d = sqrtf(i * i + j * j * 1.4f);
          if (d > 14 || ly + j < 0 || ly + j >= H || lx + i < 0 || lx + i >= W) continue;
          uint16_t &p = bg[(ly + j) * W + lx + i];
          int r, g, b;
          unpack(p, r, g, b);
          float a = (1 - d / 14) * 0.5f;
          p = rgb(std::min(255, (int) (r + 120 * a)), std::min(255, (int) (g + 100 * a)), std::min(255, (int) (b + 50 * a)));
        }
      bg[ly * W + lx] = rgb(255, 240, 200);
    }
}

inline void new_ship(Ship &s, int berth) {
  s = {};
  int t = rnd() % 10;
  s.type = t < 6 ? BOX : (t < 8 ? TANK : (t < 9 ? BULK : CARS));
  s.len = s.type == BOX ? 60 : (s.type == TANK ? 54 : (s.type == BULK ? 52 : 46));
  s.wd = s.type == CARS ? 12 : 11;
  s.x = W + s.len / 2 + 4, s.y = LANE, s.h = 3.1416f, s.v = 0.5f, s.state = IN, s.berth = berth;
  static const uint16_t HULL[] = {0x0010, 0x8000, 0x2104, 0x0200, 0x4208};
  s.hull = s.type == CARS ? rgb(230, 230, 236) : HULL[rnd() % 5];
  if (s.type == BOX) {
    s.cols = (int) (s.len - 18) / 4, s.rows = 3;
    for (int i = 0; i < s.cols * s.rows; i++) s.slot[i] = rnd() % 5 ? BOXC[rnd() % 10] : 0;
    s.unload = 10 + rnd() % 10, s.load = 8 + rnd() % 10;
  } else s.t = 2400 + rnd() % 2400;  // pumping, grabbing or driving off: just time alongside
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    bg_day = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    bg_night = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    build_bg(bg_day, false), build_bg(bg_night, true);
  }
  memset(S, 0, sizeof(State));
  for (int i = 0; i < YC * YR; i++) {
    S->stack[i] = rnd() % 5;
    for (int k = 0; k < 4; k++) S->scol[i][k] = BOXC[rnd() % 10];
  }
  for (int i = 0; i < NTUG; i++) {
    Tug &t = S->tg[i];
    t.x = 13 + (i % 2) * 7, t.y = 70 + i * 11, t.h = 1.5708f, t.ship = -1;
    for (int k = 0; k < 6; k++) t.wx[k] = t.x, t.wy[k] = t.y;
  }
  for (int i = 0; i < NCR; i++) { float cx = BERTH_X[i / 2] - 14 + (i % 2) * 28; S->cr[i] = {cx, cx, 48, 48, 0, 0, 0, {0, 0}, 0}; }
  for (int i = 0; i < NVEH; i++) S->vh[i] = {(float) (20 + i * 20), 46, 0, 0, (uint8_t) (i >= 4), 0, 0, 0, -1};
  // one ship already in, part way through its stay
  new_ship(S->sh[0], 0);
  Ship &s = S->sh[0];
  s.x = BERTH_X[0], s.y = QY + s.wd / 2 + 1, s.v = 0, s.state = MOORED;
  S->next_ship = 300;
  S->dark_was = dark_now();
}

// local ship coordinates (u along, bow +; v across) to the world
inline void to_world(const Ship &s, float u, float v, float &x, float &y) {
  float c = cosf(s.h), sn = sinf(s.h);
  x = s.x + u * c - v * sn, y = s.y + u * sn + v * c;
}

inline void tap(int x, int y) {
  int best = -1;
  float bd = 1e9f;
  for (int i = 0; i < NSH; i++)
    if (S->sh[i].state != GONE) {
      float d = hypotf(S->sh[i].x - x, S->sh[i].y - y);
      if (d < bd) bd = d, best = i;
    }
  if (best < 0) return;
  S->sh[best].horn = 60;
  for (auto &t : S->tg)
    if (t.ship < 0) t.standby = 400, t.spot = (int8_t) best;
}

inline void tug_spot(const Ship &s, int k, float &x, float &y) {  // stations round a ship
  float u = (k == 0 ? 1 : -1) * s.len * 0.32f, v = s.wd / 2 + 3;
  if (s.state == TURN) {  // push opposite ends opposite ways
    to_world(s, u, (k == 0 ? 1 : -1) * v, x, y);
    return;
  }
  float x2, y2;
  to_world(s, u, v, x, y);
  to_world(s, u, -v, x2, y2);
  if (y2 > y) x = x2, y = y2;  // always on the seaward side
  if (s.state == PULL) y += 7;  // lines out, pulling her off
}

inline bool basin_busy(int except) {  // one ship manoeuvring at a time
  for (int i = 0; i < NSH; i++) {
    int st = S->sh[i].state;
    if (i != except && st != GONE && st != MOORED && st != CALL) return true;
  }
  return false;
}

inline void ship_step(int i) {
  Ship &s = S->sh[i];
  int on = 0;
  for (auto &t : S->tg)
    if (t.ship == i) {
      float x, y;
      tug_spot(s, t.spot, x, y);
      if (hypotf(t.x - x, t.y - y) < 3) on++;
    }
  float bx = BERTH_X[s.berth], by = QY + s.wd / 2 + 1;
  switch (s.state) {
    case IN: {  // in through the gap, slowing to stop off the berth
      float d = s.x - bx;
      s.v = std::clamp(d * 0.01f, 0.05f, 0.5f);
      s.x -= s.v;
      if (d < 0.5f) s.state = WAIT, s.v = 0;
      break;
    }
    case WAIT:
      if (on >= 2) s.state = PUSH;
      break;
    case PUSH:
      if (on >= 2) s.y -= 0.06f;
      if (s.y <= by) s.y = by, s.state = MOORED, s.t = s.type == BOX ? 0 : s.t;
      break;
    case MOORED:
      if (s.type == BOX) {
        if (s.unload <= 0 && s.load <= 0) s.state = CALL;
      } else if (--s.t <= 0) s.state = CALL;
      break;
    case CALL:
      if (on >= 2 && !basin_busy(i)) s.state = PULL;
      break;
    case PULL:
      if (on >= 1) s.y += 0.06f;
      if (s.y >= LANE) s.state = TURN;
      break;
    case TURN:
      if (on >= 2) s.h -= 0.0035f;
      if (s.h <= 0) s.h = 0, s.state = OUT, s.v = 0.05f;
      break;
    case OUT:
      s.v = std::min(0.5f, s.v + 0.003f);
      s.x += s.v;
      if (s.x > W + s.len) s.state = GONE;
      break;
  }
  if (s.horn > 0) s.horn--;
}

inline void tug_step(Tug &t, int idx) {
  float tx = 13 + (idx % 2) * 7, ty = 70 + idx * 11, sp = 0.5f;
  if (t.ship >= 0) {
    Ship &s = S->sh[t.ship];
    bool need = s.state == WAIT || s.state == PUSH || s.state == CALL || s.state == PULL || s.state == TURN || (s.state == IN && s.x < BERTH_X[s.berth] + 40);
    if (!need) t.ship = -1;
    else tug_spot(s, t.spot, tx, ty), sp = 0.9f;
  } else if (t.standby > 0 && S->sh[t.spot].state != GONE) {  // answering a horn: alongside, nosing about
    t.standby--;
    Ship &s = S->sh[t.spot];
    float a = frame_no * 0.01f + idx * 1.6f;
    to_world(s, cosf(a) * s.len * 0.4f, (s.wd / 2 + 4) * (idx % 2 ? 1 : -1), tx, ty);
    if (ty < QY + 3) ty = QY + 3 + idx * 2;
    sp = 1.1f;
  }
  float dx = tx - t.x, dy = ty - t.y, d = hypotf(dx, dy);
  float want = d > 1 ? atan2f(dy, dx) : t.h;
  float da = atan2f(sinf(want - t.h), cosf(want - t.h));
  if (d > 1) t.h += std::clamp(da, -0.12f, 0.12f);
  float v = std::min(sp, d * 0.08f) * (fabsf(da) < 1.2f ? 1 : 0.3f);
  t.v += (v - t.v) * 0.1f;
  t.x += cosf(t.h) * t.v, t.y += sinf(t.h) * t.v;
  t.y = std::max(t.y, (float) QY + 2);
  if (frame_no % 4 == 0) t.wi = (t.wi + 1) % 6, t.wx[t.wi] = t.x - cosf(t.h) * 3, t.wy[t.wi] = t.y - sinf(t.h) * 3;
}

inline void slot_world(const Ship &s, int k, float &x, float &y) {
  int c = k % s.cols, r = k / s.cols;
  to_world(s, -s.len / 2 + 10 + c * 4 + 2, -s.wd / 2 + 1.5f + r * 3 + 1, x, y);
}

inline int yard_pick(bool fullest) {
  int best = -1, bv = fullest ? 0 : 5;
  for (int k = 0; k < 6; k++) {
    int i = rnd() % (YC * YR);
    if (fullest ? S->stack[i] > bv : S->stack[i] < bv) bv = S->stack[i], best = i;
  }
  if (fullest ? bv == 0 : bv >= 4) return -1;
  return best;
}

inline void crane_step(Crane &c, int idx) {
  Ship *s = nullptr;
  for (auto &o : S->sh)
    if (o.state == MOORED && o.type == BOX && o.berth == idx / 2) s = &o;
  c.ty += std::clamp(c.ty_goal - c.ty, -0.5f, 0.5f);
  float dx = c.tx - c.x;
  c.x += std::clamp(dx, -0.3f, 0.3f);
  bool there = fabsf(dx) < 0.3f && fabsf(c.ty_goal - c.ty) < 0.3f;
  if (!s) {
    c.phase = 0, c.ty_goal = 46;
    return;
  }
  int half = idx % 2;
  switch (c.phase) {
    case 0: {  // choose: a box off, or a box on
      if (s->unload > 0 && c.nbuf < 2) {
        for (int k = 0; k < 12; k++) {
          int q = rnd() % (s->cols * s->rows);
          if (s->slot[q] && ((q % s->cols) < s->cols / 2) == (half == 1)) {
            float x, y;
            slot_world(*s, q, x, y);
            c.slot = q, c.tx = x, c.ty_goal = y, c.phase = 1, s->unload--;
            break;
          }
        }
      } else if (s->unload <= 0 && s->load > 0 && c.nbuf > 0) {
        for (int k = 0; k < 12; k++) {
          int q = rnd() % (s->cols * s->rows);
          if (!s->slot[q] && ((q % s->cols) < s->cols / 2) == (half == 1)) {
            float x, y;
            slot_world(*s, q, x, y);
            c.carry = c.buf[--c.nbuf], c.slot = q, c.tx = x, c.ty_goal = 48, c.phase = 3, s->load--;
            break;
          }
        }
      }
      break;
    }
    case 1:  // over the box: lift it, back to the quay
      if (there) c.carry = s->slot[c.slot], s->slot[c.slot] = 0, c.ty_goal = 48, c.phase = 2;
      break;
    case 2:
      if (there) c.buf[c.nbuf++] = c.carry, c.carry = 0, c.phase = 0;
      break;
    case 3: {  // out over the ship with it
      if (fabsf(c.ty - 48) < 0.5f && c.ty_goal == 48) {
        float x, y;
        slot_world(*s, c.slot, x, y);
        c.ty_goal = y;
      } else if (there) s->slot[c.slot] = c.carry, c.carry = 0, c.ty_goal = 46, c.phase = 0;
      break;
    }
  }
}

inline bool move_to(Veh &v, float tx, float ty, float sp) {  // along the apron road, then up a lane
  float lane_y = 46;
  if (fabsf(v.x - tx) > 0.6f) {
    if (fabsf(v.y - lane_y) > 0.6f && fabsf(v.y - 6) > 0.6f) {
      v.y += v.y < lane_y ? sp : -sp;  // back out to a road first
      return false;
    }
    v.x += std::clamp(tx - v.x, -sp, sp);
    return false;
  }
  if (fabsf(v.y - ty) > 0.6f) {
    v.y += std::clamp(ty - v.y, -sp, sp);
    return false;
  }
  return true;
}

inline void veh_step(Veh &v, int idx) {
  if (v.ext) {  // lorries from the gate: fetch a box or drop one
    switch (v.step) {
      case 0:
        if (rnd() % 300) break;
        v.x = -6, v.y = 6, v.cr = rnd() % 2;
        v.tx = v.cr ? yard_pick(true) : yard_pick(false);
        if (v.tx < 0) break;
        v.carry = v.cr ? 0 : BOXC[rnd() % 10], v.step = 1;
        break;
      case 1: {
        int c = v.tx % YC, r = v.tx / YC;
        float lx = yard_x(c) - 2, ly = yard_y(r) + 1;
        if (fabsf(v.x - lx) > 0.6f) {
          if (fabsf(v.y - 6) > 0.6f) v.y += 6 > v.y ? 0.4f : -0.4f;
          else v.x += std::clamp(lx - v.x, -0.5f, 0.5f);
        } else if (fabsf(v.y - ly) > 0.6f) v.y += std::clamp(ly - v.y, -0.4f, 0.4f);
        else {
          uint8_t &h = S->stack[v.tx];
          if (v.cr && h > 0) v.carry = S->scol[v.tx][--h];
          else if (!v.cr && h < 4) S->scol[v.tx][h++] = v.carry, v.carry = 0;
          v.step = 2;
        }
        break;
      }
      case 2:
        if (fabsf(v.y - 6) > 0.6f) v.y += 6 > v.y ? 0.4f : -0.4f;
        else if ((v.x -= 0.5f) < -8) v.step = 0, v.carry = 0;
        break;
    }
    return;
  }
  // yard tractors: quay to stack and back
  Ship *s = nullptr;
  for (auto &o : S->sh)
    if (o.state == MOORED && o.type == BOX) s = &o;
  switch (v.step) {
    case 0: {
      v.cr = -1;
      for (int k = 0; k < NCR; k++) {
        Crane &c = S->cr[(k + idx) % NCR];
        Ship *cs = nullptr;
        for (auto &o : S->sh)
          if (o.state == MOORED && o.type == BOX && o.berth == ((k + idx) % NCR) / 2) cs = &o;
        if (c.nbuf > 0 && (!cs || cs->unload > 0 || c.nbuf == 2 || cs->load < c.nbuf)) {
          v.cr = (k + idx) % NCR, v.step = 1;
        } else if (cs && cs->unload <= 0 && cs->load > c.nbuf && c.nbuf < 2) {
          int y = yard_pick(true);
          if (y >= 0) v.tx = y, v.cr = (k + idx) % NCR, v.step = 4;
        }
        if (v.step) break;
      }
      if (!v.step) move_to(v, 20 + idx * 24, 46, 0.4f);
      (void) s;
      break;
    }
    case 1:  // to the crane, take the box it set down
      if (move_to(v, S->cr[v.cr].x, 46, 0.5f)) {
        Crane &c = S->cr[v.cr];
        if (c.nbuf > 0) {
          v.carry = c.buf[--c.nbuf];
          v.tx = yard_pick(false), v.step = v.tx >= 0 ? 2 : 0;
          if (v.tx < 0) c.buf[c.nbuf++] = v.carry, v.carry = 0;
        } else v.step = 0;
      }
      break;
    case 2:
      if (move_to(v, yard_x(v.tx % YC) - 2, yard_y(v.tx / YC) + 1, 0.5f)) {
        uint8_t &h = S->stack[v.tx];
        if (h < 4) S->scol[v.tx][h++] = v.carry, v.carry = 0;
        v.step = 0;
      }
      break;
    case 4:  // fetch one from the yard for loading
      if (move_to(v, yard_x(v.tx % YC) - 2, yard_y(v.tx / YC) + 1, 0.5f)) {
        uint8_t &h = S->stack[v.tx];
        if (h > 0) v.carry = S->scol[v.tx][--h], v.step = 5;
        else v.step = 0;
      }
      break;
    case 5:
      if (move_to(v, S->cr[v.cr].x, 46, 0.5f)) {
        Crane &c = S->cr[v.cr];
        if (c.nbuf < 2) c.buf[c.nbuf++] = v.carry, v.carry = 0, v.step = 0;
      }
      break;
  }
}

inline void step() {
  S->dark_was = dark_now();
  // a new arrival when a berth is free
  if (--S->next_ship <= 0) {
    S->next_ship = 600 + rnd() % 1800;
    for (int b = 0; b < 2; b++) {
      bool busy = false;
      for (auto &s : S->sh) busy = busy || (s.state != GONE && s.berth == b && s.state != OUT);
      int free_i = -1;
      for (int i = 0; i < NSH; i++)
        if (S->sh[i].state == GONE) free_i = i;
      if (!busy && free_i >= 0 && !basin_busy(-1)) {
        new_ship(S->sh[free_i], b);
        break;
      }
    }
  }
  for (int i = 0; i < NSH; i++)
    if (S->sh[i].state != GONE) ship_step(i);
  // tugs pick up work: two to each ship that needs them
  for (int i = 0; i < NSH; i++) {
    Ship &s = S->sh[i];
    bool need = (s.state == IN && s.x < BERTH_X[s.berth] + 60) || s.state == WAIT || s.state == PUSH || s.state == CALL || s.state == PULL || s.state == TURN;
    if (!need) continue;
    int have = 0;
    for (auto &t : S->tg) have += t.ship == i;
    for (int k = 0; k < NTUG && have < 2; k++) {
      Tug &t = S->tg[k];
      if (t.ship >= 0) continue;
      bool spot0 = false;
      for (auto &o : S->tg) spot0 = spot0 || (o.ship == i && o.spot == 0);
      t.ship = i, t.spot = spot0 ? 1 : 0, t.standby = 0, have++;
    }
  }
  for (int i = 0; i < NTUG; i++) tug_step(S->tg[i], i);
  for (int i = 0; i < NCR; i++) crane_step(S->cr[i], i);
  for (int i = 0; i < NVEH; i++) veh_step(S->vh[i], i);
}

inline void draw_ship(const Ship &s, bool dark) {
  int r = (int) (s.len / 2 + 2);
  float c = cosf(s.h), sn = sinf(s.h);
  uint16_t deck = s.type == TANK ? rgb(150, 70, 50) : (s.type == BULK ? rgb(110, 104, 90) : (s.type == CARS ? rgb(220, 222, 228) : rgb(90, 96, 100)));
  if (dark) deck = mix(deck, rgb(20, 24, 40), 0.5f);
  uint16_t hull = dark ? mix(s.hull, rgb(20, 24, 40), 0.5f) : s.hull;
  for (int y = (int) s.y - r; y <= (int) s.y + r; y++)
    for (int x = (int) s.x - r; x <= (int) s.x + r; x++) {
      float dx = x + 0.5f - s.x, dy = y + 0.5f - s.y;
      float u = dx * c + dy * sn, v = -dx * sn + dy * c;
      float half = s.wd / 2 * std::min(1.0f, (s.len / 2 - u) / (s.wd * 0.9f));
      if (u < -s.len / 2 || u > s.len / 2 || fabsf(v) > half) continue;
      uint16_t col = deck;
      if (fabsf(v) > half - 1 || u < -s.len / 2 + 1) col = hull;
      else if (u > -s.len / 2 + 2 && u < -s.len / 2 + 8) {  // the bridge
        col = dark ? rgb(150, 150, 160) : rgb(240, 240, 244);
        if (u > -s.len / 2 + 6) col = dark ? rgb(60, 60, 70) : rgb(140, 140, 150);
      } else if (s.type == BOX) {
        float uu = u + s.len / 2 - 10, vv = v + s.wd / 2 - 1.5f;
        int ci = (int) floorf(uu / 4), ri = (int) floorf(vv / 3);
        if (ci >= 0 && ci < s.cols && ri >= 0 && ri < s.rows && uu - ci * 4 < 3.6f && vv - ri * 3 < 2.6f && s.slot[ri * s.cols + ci]) {
          col = s.slot[ri * s.cols + ci];
          if (dark) col = mix(col, rgb(20, 24, 40), 0.45f);
        }
      } else if (s.type == TANK && fabsf(v) < 0.8f) col = dark ? rgb(80, 80, 80) : rgb(200, 200, 190);
      else if (s.type == BULK && ((int) (u + 100) % 7) < 4 && fabsf(v) < half - 2) col = dark ? rgb(30, 30, 30) : rgb(60, 56, 50);
      else if (s.type == CARS && ((int) (u + 100) % 5) == 0) col = dark ? rgb(120, 120, 130) : rgb(190, 192, 200);
      px[y * W + x] = col;
    }
  if (dark)  // deck lights
    for (int k = 0; k < 4; k++) {
      float x, y;
      to_world(s, -s.len / 2 + 4 + k * s.len / 4, 0, x, y);
      put((int) x, (int) y, rgb(255, 230, 160));
    }
  if (s.horn > 0) {  // the horn: rings from the funnel
    float x, y;
    to_world(s, -s.len / 2 + 5, 0, x, y);
    int rr = (60 - s.horn) / 3 + 3;
    for (int a = 0; a < 24; a++) {
      float t = a * 0.2618f;
      if ((a + s.horn / 4) % 3) put((int) (x + cosf(t) * rr), (int) (y + sinf(t) * rr * 0.8f), dark ? rgb(200, 210, 240) : rgb(255, 255, 255));
    }
  }
}

inline void draw() {
  bool dark = S->dark_was;
  memcpy(px, dark ? bg_night : bg_day, W * H * 2);
  // yard stacks: taller is lighter, with a shadow
  for (int i = 0; i < YC * YR; i++) {
    int h = S->stack[i];
    if (!h) continue;
    int x = yard_x(i % YC), y = yard_y(i / YC);
    uint16_t c = S->scol[i][h - 1];
    c = mix(c, rgb(255, 255, 255), (h - 1) * 0.08f);
    if (dark) c = mix(c, rgb(20, 24, 40), 0.45f);
    for (int k = 0; k < h - 1; k++) put(x + 6, y + 1 + k / 2, rgb(30, 30, 34)), put(x + 1 + k, y + 3, rgb(30, 30, 34));
    rect(x, y, 6, 3, c);
    put(x, y, mix(c, rgb(0, 0, 0), 0.3f)), put(x + 3, y + 1, mix(c, rgb(0, 0, 0), 0.2f));
  }
  // wakes, ships, tugs
  for (auto &t : S->tg)
    if (t.v > 0.2f)
      for (int k = 0; k < 6; k++) put((int) t.wx[k], (int) t.wy[k], dark ? rgb(90, 110, 150) : rgb(220, 240, 244));
  for (auto &s : S->sh)
    if (s.state != GONE) {
      if (s.v > 0.1f)
        for (int k = 4; k < 22; k += 2) {
          float x, y;
          to_world(s, -s.len / 2 - k, (k / 3) * ((k / 2) % 2 ? 1 : -1), x, y);
          put((int) x, (int) y, dark ? rgb(80, 100, 140) : rgb(220, 240, 244));
        }
      draw_ship(s, dark);
    }
  for (int i = 0; i < NTUG; i++) {
    Tug &t = S->tg[i];
    float c = cosf(t.h), sn = sinf(t.h);
    // filled pixel by pixel from the hull's own shape, so it stays solid at every heading
    int tcx = (int) floorf(t.x + 0.5f), tcy = (int) floorf(t.y + 0.5f);
    for (int yy = tcy - 5; yy <= tcy + 5; yy++)
      for (int xx = tcx - 5; xx <= tcx + 5; xx++) {
        float ddx = xx - t.x, ddy = yy - t.y;
        int u = (int) floorf(ddx * c + ddy * sn + 0.5f), v = (int) floorf(-ddx * sn + ddy * c + 0.5f);
        if (u < -3 || u > 3 || v < -1 || v > 1) continue;
        uint16_t col = (u == 3 || (abs(v) == 1 && u == -3)) ? rgb(30, 30, 30) : rgb(200, 50, 40);
        if (u >= -1 && u <= 0 && v == 0) col = rgb(240, 240, 240);
        if (u == 3 && v != 0) continue;
        if (dark) col = mix(col, rgb(20, 24, 40), 0.4f);
        put(xx, yy, col);
      }
    if (t.ship >= 0) {  // a line to the ship when pulling
      const Ship &s = S->sh[t.ship];
      if (s.state == PULL) {
        float x, y;
        to_world(s, (t.spot ? -1 : 1) * s.len * 0.32f, 0, x, y);
        for (int k = 1; k < 8; k++) put((int) (t.x + (x - t.x) * k / 8), (int) (t.y + (y - t.y) * k / 8), rgb(230, 220, 190));
      }
    }
    if (dark) put((int) (t.x - sn * 2), (int) (t.y + c * 2), rgb(60, 255, 80)), put((int) (t.x + sn * 2), (int) (t.y - c * 2), rgb(255, 50, 50)), put((int) t.x, (int) t.y, rgb(255, 255, 220));
  }
  // vehicles
  for (auto &v : S->vh) {
    if (v.ext && v.step == 0) continue;
    int x = (int) v.x, y = (int) v.y;
    uint16_t cab = v.ext ? rgb(40, 90, 200) : rgb(250, 200, 40);
    rect(x - 2, y - 1, 5, 2, rgb(50, 50, 56));
    put(x + 3, y - 1, cab), put(x + 3, y, cab);
    if (v.carry) rect(x - 2, y - 1, 5, 2, dark ? mix(v.carry, rgb(20, 24, 40), 0.45f) : v.carry);
    if (dark) put(x + 4, y, rgb(255, 250, 200));
  }
  // cranes: legs on the rails, a boom out over the water, a trolley and its box
  for (auto &c : S->cr) {
    int x = (int) c.x;
    uint16_t fr = dark ? rgb(140, 110, 40) : rgb(230, 170, 40), fr2 = dark ? rgb(100, 70, 30) : rgb(180, 110, 30);
    for (int y = 40; y <= 54; y++) put(x - 4, y, fr2), put(x + 4, y, fr2);
    for (int i = -4; i <= 4; i++) put(x + i, 41, fr), put(x + i, 53, fr);
    for (int y = 34; y <= 74; y++) put(x, y, (y % 4) ? fr : fr2);
    put(x - 1, 34, fr), put(x + 1, 34, fr);
    int ty = (int) c.ty;
    rect(x - 2, ty - 1, 5, 3, rgb(60, 60, 70));
    if (c.carry) rect(x - 1, ty, 3, 2, dark ? mix(c.carry, rgb(20, 24, 40), 0.4f) : c.carry);
    for (int k = 0; k < c.nbuf; k++) rect(x - 7 + k * 11, 47, 3, 2, dark ? mix(c.buf[k], rgb(20, 24, 40), 0.4f) : c.buf[k]);
    if (dark) put(x, 34, rgb(255, 80, 60));
  }
  if (dark && (frame_no / 30) % 2) put(100, 138, rgb(255, 120, 100)), put(101, 137, rgb(255, 200, 180));
}
}  // namespace tug
}  // namespace diorama
