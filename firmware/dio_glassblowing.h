// Glassblowing studio: the gaffer gathers molten glass from the furnace on a blowpipe, rolls it on the
// marver, picks up colour from the frit tray, blows a bubble, and works it at the bench, going back to the
// glory hole whenever the glass cools too stiff. The glass glows white-yellow out of the fire, fades
// through orange and dull red, and shows its own colour once it is cool. The assistant takes each finished
// piece off the pipe and into the annealer, and later sets it on the shelves, which fill up over the
// session (vases, bowls, bottles, tumblers, floats; the oldest go to the shop when they are full). Now and
// then a piece cracks and shatters and the shards get swept up. The furnace burns day and night and lights
// the room; the crew works from nine to five, and a cat sleeps by the furnace.
// Tap: the furnace door is opened for a flare of heat, and the gaffer starts the next gather right away.
#pragma once

namespace diorama {
namespace glass {
static const int FY = 150, FLOOR = 132, SHELF_Y = 46, NSHELF = 3, NSLOT = 12, NSHARD = 48, NANN = 4;
static const int FURN_X = 22, FURN_Y = 134, GH_X = 137, GH_Y = 132, MARV_X = 52, BENCH_X = 88;
enum { VASE, BOWL, BOTTLE, TUMBLER, FLOAT, NKIND };
enum { G_OFF, G_TO_FURN, G_GATHER, G_TO_MARV, G_MARVER, G_TO_FRIT, G_FRIT, G_BLOW, G_TO_GH, G_REHEAT, G_TO_BENCH,
       G_SHAPE, G_BREAK, G_SHATTER, G_LEAVE };
enum { A_OFF, A_IDLE, A_TO_BENCH, A_CATCH, A_CARRY, A_LOAD, A_TO_ANN, A_TAKE, A_TO_SHELF, A_PLACE, A_TO_SWEEP, A_SWEEP,
       A_SHOP, A_LEAVE };
struct Piece { uint8_t kind, col, on, swirl; };
struct Work { uint8_t kind, col, swirl, on; float T, gob, form; };  // temperature 0..1, glass gathered, shaping
struct Ann { Piece p; int32_t t; uint8_t on; };
struct Shard { float x, y, vx, vy, T; uint8_t col, on, rest; };
struct Man { float x, tx; int16_t t; uint8_t state, dir; uint16_t skin, hair, top, legs; };
struct State {
  Man g, a;
  Work w;
  Piece shelf[NSHELF][NSLOT];
  Ann ann[NANN];
  Shard sh[NSHARD];
  int flare, pause, made, broken, cooled_wait, carry_shelf, carry_slot, reheats;
  Piece held;  // what the assistant carries
  uint8_t holding;
  float flick1, flick2;
};
inline State *S = nullptr;
inline uint16_t *base = nullptr;
inline uint8_t *lmap1 = nullptr, *lmap2 = nullptr;  // furnace and glory-hole light, 0..255

static const uint8_t GC[][3] = {{40, 80, 200}, {40, 160, 90}, {225, 150, 40}, {200, 40, 60}, {150, 70, 190},
                                {190, 214, 226}, {40, 170, 180}, {240, 200, 70}};
static const int NCOL = 8;

inline bool working() {
  float h = local_hours();
  return h >= 9 && h < 17;
}
inline float daylight() {
  float r, s, h = local_hours();
  sun_times(r, s);
  return std::clamp(std::min(h - r, s - h) / 0.8f + 0.5f, 0.0f, 1.0f);
}

// ---- shapes: radius (in px) at height u (0 base, 1 lip) and overall height ----------------------------------
inline float prof(int kind, float u, float &h) {
  switch (kind) {
    case VASE: h = 11; return u < 0.65f ? 1.6f + 1.6f * sinf(u / 0.65f * 2.6f) : (u < 0.9f ? 1.1f : 1.7f);
    case BOWL: h = 5; return 1.8f + 3.4f * sqrtf(u);
    case BOTTLE: h = 12; return u < 0.55f ? 2.4f : (u < 0.7f ? 2.4f - (u - 0.55f) * 9 : 0.9f);
    case TUMBLER: h = 7; return 2.0f + 0.6f * u;
    default: h = 6; { float v = 2 * u - 1; return 2.9f * sqrtf(std::max(0.0f, 1 - v * v)); }
  }
}
inline uint16_t glass_col(int col, float T, float shade) {
  const uint8_t *c = GC[col];
  int r = c[0] * shade, g = c[1] * shade, b = c[2] * shade;
  if (T > 0.2f) {  // incandescent: dull red, orange, yellow-white
    float t = std::clamp((T - 0.2f) / 0.8f, 0.0f, 1.0f), a = std::min(1.0f, (T - 0.2f) * 3.5f);
    int er = 160 + 95 * std::min(1.0f, t * 2), eg = (int) (20 + 220 * t * t), eb = (int) (10 + 150 * t * t * t);
    r = r + (er - r) * a, g = g + (eg - g) * a, b = b + (eb - b) * a;
  }
  return rgb(std::min(255, r), std::min(255, g), std::min(255, b));
}
// a piece upright on a shelf (or in the assistant's hands): base at (cx, by)
inline void draw_upright(int cx, int by, const Piece &p, float T, float light) {
  float h, r;
  prof(p.kind, 0, h);
  int hh = (int) h;
  for (int j = 0; j < hh; j++) {
    float u = (j + 0.5f) / hh;
    r = prof(p.kind, u, h);
    int ri = (int) (r + 0.5f);
    for (int i = -ri; i <= ri; i++) {
      float edge = fabsf(i) / (r + 0.5f);
      float shade = (0.55f + 0.45f * (1 - edge * edge)) * light;
      if (p.swirl && ((j + i + (p.kind * 3)) % 4 == 0)) shade *= 1.35f;
      uint16_t c = glass_col(p.col, T, shade);
      if (i == -ri + 1 && j > hh / 4 && j < hh - 1 && T < 0.2f) c = mix(c, rgb(255, 255, 255), 0.55f * light);  // a highlight
      put(cx + i, by - j, c);
    }
  }
}

// ---- the room: built once -------------------------------------------------------------------------------------
inline void build_base() {
  uint32_t seed = 31337;
  auto R = [&]() { seed = seed * 1103515245u + 12345u; return seed >> 16; };
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint16_t c;
      if (y < FLOOR) {  // brick wall
        int row = y / 4, off = (row % 2) * 4, bx = (x + off) % 8;
        bool mortar = (y % 4 == 3) || bx == 7;
        int n = (R() % 12);
        c = mortar ? rgb(70, 62, 56) : rgb(120 + n, 64 + n / 2, 48 + n / 3);
        if (!mortar && ((x + off) / 8 * 7 + row * 3) % 11 == 0) c = rgb(100 + n, 52, 40);
      } else {  // concrete floor, a little worn in front of the furnace
        int n = R() % 10;
        c = rgb(96 + n, 92 + n, 88 + n);
        if (y == FLOOR) c = rgb(60, 56, 54);
        if ((x * 3 + y * 7) % 29 == 0) c = rgb(78, 74, 72);
      }
      px[y * W + x] = c;
    }
  // the window
  rect(8, 14, 28, 28, rgb(54, 46, 40));
  // the furnace: a brick block with a steel frame, opening on its face
  for (int y = 92; y < FY + 1; y++)
    for (int x = 2; x < 40; x++) {
      int row = y / 3, bx = (x + (row % 2) * 3) % 6;
      bool mortar = (y % 3 == 2) || bx == 5;
      px[y * W + x] = mortar ? rgb(90, 80, 70) : rgb(176, 160, 132);
    }
  rect(2, 92, 38, 2, rgb(60, 62, 66)), rect(2, 92, 2, 59, rgb(60, 62, 66)), rect(38, 92, 2, 59, rgb(60, 62, 66));
  rect(10, 80, 6, 12, rgb(70, 72, 76)), rect(9, 78, 8, 2, rgb(50, 52, 56));  // the flue
  for (int j = -10; j <= 10; j++)
    for (int i = -10; i <= 10; i++) {
      int d2 = i * i + j * j;
      if (d2 <= 100 && d2 > 49) px[(FURN_Y + j) * W + FURN_X + i] = d2 > 81 ? rgb(70, 72, 78) : rgb(40, 30, 26);
    }
  // the glory hole: a steel drum on legs, opening toward the room
  for (int y = 116; y < 146; y++)
    for (int x = 126; x < 158; x++) {
      float d = (y - 131) / 15.0f;
      px[y * W + x] = mix(rgb(70, 74, 80), rgb(150, 156, 164), 1 - d * d);
    }
  rect(130, 146, 2, 5, rgb(50, 52, 56)), rect(152, 146, 2, 5, rgb(50, 52, 56));
  for (int j = -8; j <= 8; j++)
    for (int i = -8; i <= 8; i++) {
      int d2 = i * i + j * j;
      if (d2 <= 64 && d2 > 36) px[(GH_Y + j) * W + GH_X + i] = rgb(46, 40, 38);
    }
  // the annealer on the back wall
  rect(98, 98, 26, 34, rgb(84, 88, 94)), rect(100, 100, 22, 30, rgb(110, 114, 120)), rect(101, 112, 20, 1, rgb(80, 82, 88));
  rect(118, 104, 2, 6, rgb(40, 40, 44));  // handle
  rect(103, 102, 3, 2, rgb(40, 200, 60));  // the controller light
  // the marver: a steel table
  rect(MARV_X - 8, 142, 16, 2, rgb(190, 196, 204)), rect(MARV_X - 7, 144, 2, 7, rgb(60, 62, 66)), rect(MARV_X + 5, 144, 2, 7, rgb(60, 62, 66));
  // the frit tray
  for (int k = 0; k < 4; k++) rect(40 + k * 3, 146, 3, 2, rgb(GC[k * 2][0], GC[k * 2][1], GC[k * 2][2]));
  rect(40, 148, 12, 3, rgb(70, 64, 58));
  // the bench: seat, long rails, and a bucket of water
  rect(BENCH_X - 4, 142, 16, 2, rgb(120, 84, 52)), rect(BENCH_X - 16, 138, 30, 1, rgb(70, 72, 78));
  rect(BENCH_X - 16, 139, 1, 12, rgb(70, 72, 78)), rect(BENCH_X + 12, 139, 1, 12, rgb(70, 72, 78)), rect(BENCH_X - 2, 144, 2, 7, rgb(90, 64, 40)), rect(BENCH_X + 8, 144, 2, 7, rgb(90, 64, 40));
  rect(BENCH_X + 16, 144, 6, 7, rgb(110, 110, 120)), rect(BENCH_X + 16, 144, 6, 1, rgb(60, 90, 120));
  // shelves: three planks on brackets
  for (int s = 0; s < NSHELF; s++) {
    int y = SHELF_Y + s * 20;
    rect(58, y, 98, 2, rgb(150, 110, 70)), rect(58, y + 2, 98, 1, rgb(90, 64, 40));
    for (int k = 0; k < 3; k++) rect(62 + k * 44, y + 3, 1, 3, rgb(60, 60, 64));
  }
  // a pipe rack by the furnace
  for (int k = 0; k < 4; k++) rect(42 + k * 2, 112, 1, 20, rgb(150, 154, 160));
  rect(41, 112, 9, 1, rgb(60, 60, 64));
  memcpy(base, px, W * H * 2);
  // light maps
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      float d1 = sqrtf((x - FURN_X) * (x - FURN_X) + (y - FURN_Y) * (y - FURN_Y) * 1.2f);
      float d2 = sqrtf((x - GH_X) * (x - GH_X) + (y - GH_Y) * (y - GH_Y) * 1.2f);
      lmap1[y * W + x] = (uint8_t) (255 * std::min(1.0f, 26.0f / (d1 + 14)));
      lmap2[y * W + x] = (uint8_t) (255 * std::min(1.0f, 14.0f / (d2 + 12)));
    }
}

// ---- people ---------------------------------------------------------------------------------------------
inline void man(const Man &m, int fy, int dir, bool moving, bool seated, int arms) {
  // arms: 0 down/holding forward, 1 up (reaching a shelf), 2 to the mouth (blowing)
  int stride = moving && ((m.t >> 2) & 1);
  int legs = seated ? 2 : 4;
  for (int r = 0; r < legs; r++) put((int) m.x - 1 + (stride && r < 2), fy - r, m.legs), put((int) m.x + 1 - (stride && r < 2), fy - r, m.legs);
  if (seated) rect((int) m.x - 1 + dir, fy - 2, 3, 1, m.legs);
  int ty = fy - legs;
  for (int r = 0; r < 5; r++) rect((int) m.x - 1, ty - r, 3, 1, m.top);
  int hy = ty - 5;
  rect((int) m.x - 1, hy - 2, 3, 3, m.skin);
  rect((int) m.x - 1, hy - 3, 3, 1, m.hair), put((int) m.x - dir, hy - 2, m.hair);
  int sx = (int) m.x + dir * 2, sy = ty - 3;
  if (arms == 1) put((int) m.x + dir, ty - 5, m.top), put((int) m.x + dir, ty - 6, m.top), put((int) m.x + dir, ty - 7, m.skin);
  else if (arms == 2) put(sx, ty - 4, m.top), put(sx, hy - 1, m.skin);
  else put(sx, sy, m.top), put(sx + dir, sy + 1, m.skin);
}
inline void walk(Man &m, float tx, float sp) {
  float d = tx - m.x;
  if (fabsf(d) <= sp) m.x = tx;
  else m.x += d > 0 ? sp : -sp, m.dir = d > 0 ? 1 : 2;
}
inline int mdir(const Man &m) { return m.dir == 1 ? 1 : -1; }
inline bool at(const Man &m, float x) { return fabsf(m.x - x) < 0.3f; }

// ---- the work ------------------------------------------------------------------------------------------
inline void new_piece() {
  Work &w = S->w;
  w.kind = rnd() % NKIND, w.col = rnd() % NCOL, w.swirl = rnd() % 4 == 0, w.on = 1, w.T = 1, w.gob = 0, w.form = 0;
  S->reheats = 0;
}
inline void shatter(float x, float y) {
  Work &w = S->w;
  for (int k = 0; k < 22; k++) {
    for (auto &s : S->sh)
      if (!s.on) {
        float a = frange(-3.0f, 0.1f), v = frange(0.4f, 1.6f);
        s = {x + frange(-2, 2), y + frange(-2, 2), cosf(a) * v, sinf(a) * v - 0.4f, w.T, w.col, 1, 0};
        break;
      }
  }
  w.on = 0;
  S->broken++;
}
inline int free_slot(int &s, int &k) {
  for (s = 0; s < NSHELF; s++)
    for (k = 0; k < NSLOT; k++)
      if (!S->shelf[s][k].on) return 1;
  return 0;
}
inline float pipe_end_x() {  // where the gaffer's pipe ends, for the current state
  const Man &g = S->g;
  switch (g.state) {
    case G_GATHER: return FURN_X + 4;
    case G_MARVER: return MARV_X + 2 * sinf(g.t * 0.15f);
    case G_FRIT: return 46;
    case G_REHEAT: return GH_X - 3;
    case G_SHAPE: case G_BREAK: return BENCH_X - 20 + sinf(g.t * 0.2f);
    case G_BLOW: return g.x - 9;
    default: return g.x + mdir(g) * 16;
  }
}
inline float pipe_end_y() {
  const Man &g = S->g;
  switch (g.state) {
    case G_GATHER: return FURN_Y;
    case G_MARVER: return 139;
    case G_FRIT: return 144;
    case G_REHEAT: return GH_Y;
    case G_SHAPE: case G_BREAK: return 137;
    case G_BLOW: return FY - 2;
    default: return 140;
  }
}

inline void step_gaffer() {
  Man &g = S->g;
  Work &w = S->w;
  g.t++;
  bool on = working();
  switch (g.state) {
    case G_OFF:
      if (on && rnd() % 200 == 0) g.state = G_TO_FURN, g.x = -4, g.t = 0;
      break;
    case G_TO_FURN:
      walk(g, 47, 0.5f);
      if (at(g, 47)) {
        g.dir = 2;
        if (!on) g.state = G_LEAVE;
        else if (g.t > S->pause || S->flare) g.state = G_GATHER, g.t = 0, new_piece();
      }
      break;
    case G_GATHER:  // turning the pipe in the melt, the gob grows
      w.gob = std::min(1.0f, w.gob + 0.004f), w.T = 1;
      if (g.t > 260) g.state = G_TO_MARV, g.t = 0, S->pause = 900 + rnd() % 3000;  // a breather before the next one
      break;
    case G_TO_MARV:
      walk(g, MARV_X + 16, 0.5f), g.dir = at(g, MARV_X + 16) ? 2 : g.dir;
      if (at(g, MARV_X + 16)) g.dir = 2, g.state = G_MARVER, g.t = 0;
      break;
    case G_MARVER:
      if (g.t > 180) g.state = G_TO_FRIT, g.t = 0;
      break;
    case G_TO_FRIT:
      walk(g, 60, 0.4f);
      if (at(g, 60)) g.dir = 2, g.state = G_FRIT, g.t = 0;
      break;
    case G_FRIT:
      if (g.t > 40) g.state = G_BLOW, g.t = 0, g.x = 66, g.dir = 1;
      break;
    case G_BLOW:  // a first bubble
      if (g.t % 40 < 12) w.form = std::min(0.35f, w.form + 0.012f);
      if (g.t > 240 || (w.T < 0.4f && g.t % 40 == 20)) g.state = G_TO_GH, g.t = 0;
      break;
    case G_TO_GH:
      walk(g, GH_X - 20, 0.55f);
      if (at(g, GH_X - 20)) g.dir = 1, g.state = G_REHEAT, g.t = 0;
      break;
    case G_REHEAT:
      w.T = std::min(1.0f, w.T + 0.01f);
      if (g.t > 90 && w.T > 0.95f) g.state = G_TO_BENCH, g.t = 0, S->reheats++;
      break;
    case G_TO_BENCH:
      walk(g, BENCH_X + 2, 0.55f);
      if (at(g, BENCH_X + 2)) g.dir = 2, g.state = G_SHAPE, g.t = 0;
      break;
    case G_SHAPE:  // rolling the pipe on the rails and working it with the jacks
      w.form = std::min(1.0f, w.form + 0.0011f);
      if (g.t == 60 && rnd() % 22 == 0) {  // a crack: it goes
        shatter(pipe_end_x() - 3, pipe_end_y());
        g.state = G_SHATTER, g.t = 0;
        break;
      }
      if (w.form >= 1 && S->reheats >= 3) g.state = G_BREAK, g.t = 0;
      else if (w.T < 0.45f) g.state = G_TO_GH, g.t = 0;
      break;
    case G_BREAK:  // the assistant takes it off the pipe
      if (S->a.state == A_CATCH && S->a.t > 20) {
        S->held = {w.kind, w.col, 1, w.swirl}, S->holding = 1, w.on = 0;
        S->a.state = A_CARRY, S->a.t = 0;
        g.state = G_TO_FURN, g.t = 0;
      }
      break;
    case G_SHATTER:
      if (g.t > 80) g.state = G_TO_FURN, g.t = 0;
      break;
    case G_LEAVE:
      walk(g, -6, 0.5f);
      if (g.x <= -5) g.state = G_OFF;
      break;
  }
  if (g.state != G_GATHER && g.state != G_REHEAT && w.on) w.T = std::max(0.0f, w.T - (g.state == G_MARVER ? 0.0016f : 0.0011f));
}
inline void step_assistant() {
  Man &a = S->a;
  a.t++;
  bool on = working();
  switch (a.state) {
    case A_OFF:
      if (on && rnd() % 260 == 0) a.state = A_IDLE, a.x = -4, a.t = 0;
      break;
    case A_IDLE: {
      walk(a, 106, 0.5f);
      if (!at(a, 106)) break;
      a.dir = 2;
      if ((S->g.state == G_SHAPE && S->w.form > 0.9f && S->reheats >= 3) || S->g.state == G_BREAK) {
        a.state = A_TO_BENCH;
        break;
      }
      bool shards = false;
      for (auto &s : S->sh) shards |= s.on && s.rest && s.T < 0.1f;
      if (shards && a.t > 100) {
        a.state = A_TO_SWEEP, a.t = 0;
        break;
      }
      for (auto &n : S->ann)
        if (n.on && n.t > 3600 && a.t > 60) {  // three minutes in the annealer: out it comes
          a.state = A_TAKE, a.t = 0;
          break;
        }
      if (!on && S->g.state == G_OFF) a.state = A_LEAVE;
      break;
    }
    case A_TO_BENCH:
      walk(a, BENCH_X - 26, 0.6f);
      if (at(a, BENCH_X - 26)) a.dir = 1, a.state = A_CATCH, a.t = 0;
      break;
    case A_CATCH:
      if (S->g.state != G_BREAK && S->g.state != G_SHAPE) a.state = A_IDLE;  // it broke
      break;
    case A_CARRY:
      walk(a, 110, 0.4f);
      if (at(a, 110)) a.dir = 1, a.state = A_LOAD, a.t = 0;
      break;
    case A_LOAD:
      if (a.t == 15) {
        for (auto &n : S->ann)
          if (!n.on) {
            n = {S->held, 0, 1};
            break;
          }
        S->holding = 0;
      }
      if (a.t > 30) a.state = A_IDLE, a.t = 0;
      break;
    case A_TAKE:
      if (a.t == 15) {
        for (auto &n : S->ann)
          if (n.on && n.t > 3600) {
            S->held = n.p, S->holding = 1, n.on = 0;
            break;
          }
        int s, k;
        if (!free_slot(s, k)) {  // the shelves are full: the oldest row goes to the shop
          for (int j = 0; j < NSHELF - 1; j++) memcpy(S->shelf[j], S->shelf[j + 1], sizeof S->shelf[j]);
          memset(S->shelf[NSHELF - 1], 0, sizeof S->shelf[0]);
          free_slot(s, k);
        }
        S->carry_shelf = s, S->carry_slot = k;
      }
      if (a.t > 30) a.state = A_TO_SHELF, a.t = 0;
      break;
    case A_TO_SHELF: {
      float x = 63 + S->carry_slot * 8 - 3;
      walk(a, x, 0.45f);
      if (at(a, x)) a.state = A_PLACE, a.t = 0;
      break;
    }
    case A_PLACE: {  // up the rolling ladder, set it down, and back down
      int climb = FY - (SHELF_Y + S->carry_shelf * 20 + 12);
      if (a.t == climb + 16) S->shelf[S->carry_shelf][S->carry_slot] = S->held, S->holding = 0, S->made++;
      if (a.t > 2 * climb + 34) a.state = A_IDLE, a.t = 0;
      break;
    }
    case A_TO_SWEEP: {
      float sx = -1;
      for (auto &s : S->sh)
        if (s.on && s.rest && s.T < 0.1f) {
          sx = s.x;
          break;
        }
      if (sx < 0) {
        a.state = A_IDLE;
        break;
      }
      walk(a, sx + 4, 0.5f);
      if (at(a, sx + 4)) a.dir = 2, a.state = A_SWEEP, a.t = 0;
      break;
    }
    case A_SWEEP:
      if (a.t % 10 == 0)
        for (auto &s : S->sh)
          if (s.on && s.rest && fabsf(s.x - a.x) < 9 && s.T < 0.1f) {
            s.on = 0;
            break;
          }
      if (a.t > 120) a.state = A_TO_SWEEP, a.t = 0;
      break;
    case A_LEAVE:
      walk(a, -6, 0.5f);
      if (a.x <= -5) a.state = A_OFF;
      if (on) a.state = A_IDLE;
      break;
  }
}

inline void init() {
  if (!S) {  // the shelves stay filled for the session
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    memset(S, 0, sizeof(State));
    base = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    lmap1 = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
    lmap2 = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
    build_base();
    S->g = {working() ? 47.0f : -6, 0, 0, (uint8_t) (working() ? G_TO_FURN : G_OFF), 2, rgb(220, 180, 150), rgb(70, 50, 30), rgb(60, 70, 90), rgb(50, 50, 60)};
    S->a = {working() ? 106.0f : -6, 0, 0, (uint8_t) (working() ? A_IDLE : A_OFF), 2, rgb(170, 120, 80), rgb(30, 24, 22), rgb(150, 60, 50), rgb(60, 60, 70)};
    // a few pieces already made, so the shelves don't start bare
    for (int k = 0; k < 5; k++) S->shelf[0][k * 2 + 1] = {(uint8_t) (rnd() % NKIND), (uint8_t) (rnd() % NCOL), 1, (uint8_t) (rnd() % 4 == 0)};
  }
}
inline void tap(int x, int y) {
  (void) x, (void) y;
  S->flare = 50;
}
inline void step() {
  step_gaffer();
  step_assistant();
  for (auto &n : S->ann)
    if (n.on) n.t++;
  for (auto &s : S->sh) {
    if (!s.on) continue;
    s.T = std::max(0.0f, s.T - 0.004f);
    if (s.rest) continue;
    s.vy += 0.09f, s.x += s.vx, s.y += s.vy;
    if (s.y >= FY) {
      s.y = FY, s.vy *= -0.3f, s.vx *= 0.5f;
      if (fabsf(s.vy) < 0.3f) s.rest = 1, s.y = FY - (rnd() % 3);
    }
    if (s.x < 1 || s.x > W - 2) s.vx = -s.vx;
  }
  if (S->flare > 0) S->flare--;
  S->flick1 = 0.85f + 0.1f * sinf(frame_no * 0.31f) + 0.05f * frand();
  S->flick2 = 0.8f + 0.12f * sinf(frame_no * 0.47f + 1) + 0.08f * frand();
}

// ---- drawing --------------------------------------------------------------------------------------------
inline void draw_work(float ex, float ey, int dirx) {  // the glass on the end of the pipe, its axis along the pipe
  Work &w = S->w;
  if (!w.on) return;
  float h, R0 = 1 + 2.2f * w.gob;  // a gob first, a bubble, then the shape
  prof(w.kind, 0, h);
  float len = R0 * 2 + (h - R0 * 2) * w.form;
  for (int j = 0; j < (int) len + 1; j++) {
    float u = 1 - (j + 0.5f) / (len + 1);  // the lip is at the pipe
    float v = 2 * (j + 0.5f) / (len + 1) - 1, sph = R0 * sqrtf(std::max(0.0f, 1 - v * v));
    float r = sph + (prof(w.kind, u, h) - sph) * w.form;
    int ri = (int) (r + 0.5f);
    for (int i = -ri; i <= ri; i++) {
      float e = fabsf(i) / (r + 0.5f), shade = 0.6f + 0.4f * (1 - e * e);
      Piece p = {w.kind, w.col, 1, w.swirl};
      if (p.swirl && (j + i) % 4 == 0) shade *= 1.3f;
      put((int) ex + dirx * j, (int) ey + i, glass_col(w.col, w.T * (0.9f + 0.1f * (1 - e)), shade));
    }
  }
  if (w.T > 0.3f) {  // its heat lights what is around it
    int g = (int) (w.T * 60);
    for (int j = -6; j <= 6; j++)
      for (int i = -6; i <= 6; i++) {
        float d = i * i + j * j;
        if (d < 36 && d > 4) add_light((int) ex + dirx * 2 + i, (int) ey + j, g * (1 - d / 36), g * 0.45f * (1 - d / 36), 0);
      }
  }
}
inline void draw_pipe(float hx, float hy, float ex, float ey) {
  float dx = ex - hx, dy = ey - hy, n = std::max(fabsf(dx), fabsf(dy));
  for (int k = 0; k <= n; k++) {
    int x = (int) (hx + dx * k / n), y = (int) (hy + dy * k / n);
    uint16_t c = (k + (frame_no >> 1)) % 4 == 0 ? rgb(110, 114, 120) : rgb(170, 176, 184);  // turning
    if (k > n - 3) c = rgb(120, 70, 50);  // the hot end
    put(x, y, c);
  }
}
inline void light_pass() {
  float day = daylight();
  float f1 = S->flick1 * (1 + S->flare * 0.02f), f2 = S->flick2 * (S->g.state == G_OFF ? 0.6f : 1.0f);
  float amb = 0.22f + 0.16f * day;
  for (int i = 0; i < W * H; i++) {
    int r, g, b;
    unpack(px[i], r, g, b);
    float l1 = lmap1[i] / 255.0f * f1, l2 = lmap2[i] / 255.0f * f2;
    float lr = amb + 1.1f * l1 + 0.8f * l2, lg = amb * 1.02f + 0.62f * l1 + 0.45f * l2, lb = amb * 1.1f + 0.3f * l1 + 0.22f * l2;
    px[i] = rgb(std::min(255.0f, r * lr), std::min(255.0f, g * lg), std::min(255.0f, b * lb));
  }
}
inline void draw_opening(int cx, int cy, int r, float f, bool flare) {
  for (int j = -r; j <= r; j++)
    for (int i = -r; i <= r; i++) {
      float d = sqrtf(i * i + j * j) / r;
      if (d > 1) continue;
      float t = (1 - d * 0.6f) * f * (flare ? 1.2f : 1.0f);
      uint32_t h = (i * 7 + j * 13 + (frame_no >> 1) * 5) & 15;
      put(cx + i, cy + j, rgb(std::min(255.0f, 255 * t), std::min(255.0f, (140 + h * 5) * t * t), std::min(255.0f, 50 * t * t * t + h * 2)));
    }
}
inline void draw() {
  memcpy(px, base, W * H * 2);
  float day = daylight();
  // the window: the sky outside
  uint16_t sky = mix(rgb(14, 18, 40), rgb(150, 190, 230), day);
  rect(10, 16, 11, 11, sky), rect(23, 16, 11, 11, sky), rect(10, 29, 11, 11, sky), rect(23, 29, 11, 11, sky);
  if (day < 0.3f) put(14, 19, rgb(220, 220, 230)), put(29, 32, rgb(200, 200, 220));
  // the shelves and their pieces
  for (int s = 0; s < NSHELF; s++)
    for (int k = 0; k < NSLOT; k++) {
      const Piece &p = S->shelf[s][k];
      if (p.on) draw_upright(63 + k * 8, SHELF_Y - 1 + s * 20, p, 0, 1.0f);
    }
  // annealer window glows a little while it holds hot glass
  bool ann = false;
  for (auto &n : S->ann) ann |= n.on;
  if (ann) rect(106, 116, 10, 4, rgb(120, 60, 30));
  // the cat by the furnace (asleep, curled up)
  rect(42, 148, 6, 3, rgb(60, 58, 56)), rect(41, 147, 3, 3, rgb(60, 58, 56)), put(41, 146, rgb(60, 58, 56)), put(43, 146, rgb(60, 58, 56));
  rect(47, 150, 3, 1, rgb(60, 58, 56));
  // shards on the floor
  for (auto &s : S->sh)
    if (s.on && s.T < 0.2f) put((int) s.x, (int) s.y, glass_col(s.col, 0, 1.2f));
  // people
  Man &g = S->g, &a = S->a;
  if (g.state != G_OFF) {
    bool moving = g.state == G_TO_FURN || g.state == G_TO_MARV || g.state == G_TO_GH || g.state == G_TO_BENCH || g.state == G_TO_FRIT || g.state == G_LEAVE;
    bool seated = g.state == G_SHAPE || g.state == G_BREAK;
    int fy = seated ? 143 : FY, d = mdir(g);
    man(g, fy, d, moving, seated, g.state == G_BLOW && g.t % 40 < 14 ? 2 : 0);
  }
  if (a.state != A_OFF) {
    bool moving = a.state == A_IDLE ? !at(a, 106) : (a.state == A_TO_BENCH || a.state == A_CARRY || a.state == A_TO_SHELF || a.state == A_TO_SWEEP || a.state == A_LEAVE);
    int afy = FY, arm = 0;
    if (a.state == A_PLACE) {  // the ladder, and how far up it the assistant is
      int climb = FY - (SHELF_Y + S->carry_shelf * 20 + 12), up = std::min((int) a.t, climb);
      if (a.t > climb + 18) up = std::max(0, climb - (a.t - climb - 18));
      afy = FY - up, arm = a.t > climb && a.t < climb + 18 ? 1 : 0;
      int lx = (int) a.x - 3;
      for (int y = SHELF_Y + S->carry_shelf * 20 - 2; y <= FY; y++) {
        put(lx, y, rgb(120, 90, 56)), put(lx + 5, y, rgb(120, 90, 56));
        if (y % 4 == 0) rect(lx, y, 6, 1, rgb(140, 104, 64));
      }
    }
    man(a, afy, mdir(a), moving, false, arm);
    if (a.state == A_SWEEP || a.state == A_TO_SWEEP) {  // the broom
      int d = mdir(a);
      for (int k = 0; k < 7; k++) put((int) a.x + d * (2 + k / 2), FY - 7 + k, rgb(150, 110, 60));
      rect((int) a.x + d * 5 - 1 + ((a.t / 5) % 2), FY, 3, 1, rgb(190, 160, 90));
    }
    if (a.state == A_CATCH) rect((int) a.x + 2, FY - 7, 4, 1, rgb(150, 110, 60));  // the paddle
  }
  light_pass();
  // the fires
  float f1 = S->flick1, f2 = S->flick2;
  draw_opening(FURN_X, FURN_Y, 7, f1, S->flare > 0);
  draw_opening(GH_X, GH_Y, 6, f2 * (g.state == G_OFF ? 0.7f : 1.0f), false);
  if (S->flare > 0)  // the door open: a wash of heat and light
    for (int j = -16; j <= 16; j++)
      for (int i = 0; i <= 26; i++) {
        float d = (i * i + j * j) / 700.0f;
        if (d < 1) add_light(FURN_X + 7 + i, FURN_Y + j, 90 * (1 - d) * S->flare / 50, 40 * (1 - d) * S->flare / 50, 0);
      }
  // the pipe and its glass (they glow, so after the lighting)
  if (g.state != G_OFF && g.state != G_LEAVE && g.state != G_SHATTER) {
    int d = mdir(g);
    float hx = g.x + d * 3, hy = (g.state == G_SHAPE || g.state == G_BREAK) ? 138 : FY - 8;
    if (g.state == G_BLOW) hx = g.x - 1, hy = FY - 11;  // at the mouth, the pipe hanging down
    float ex = pipe_end_x(), ey = pipe_end_y();
    if (g.state == G_SHAPE || g.state == G_BREAK) hx = BENCH_X + 8, hy = 138;
    draw_pipe(hx, hy, ex, ey);
    int dx = ex < hx ? -1 : 1;
    if (g.state == G_BLOW) dx = -1;
    if (g.state != G_GATHER && g.state != G_REHEAT) draw_work(ex, ey, dx);
    else if (S->w.on) draw_work(ex, ey, dx);  // in the fire: the glow shows over the opening
    if (g.state == G_SHAPE && S->w.on) {  // the jacks working the neck
      int jx = (int) ex + 1, k = (g.t / 8) % 2;
      put(jx, (int) ey - 3 + k, rgb(200, 200, 206)), put(jx, (int) ey + 3 - k, rgb(200, 200, 206));
      put(jx + 1, (int) ey - 3, rgb(160, 160, 166)), put(jx + 1, (int) ey + 3, rgb(160, 160, 166));
    }
  }
  if (S->holding) {  // in the assistant's paddle or gloves, still warm
    int d = mdir(a), hy = FY - 6;
    if (a.state == A_PLACE) {
      int climb = FY - (SHELF_Y + S->carry_shelf * 20 + 12);
      hy = FY - 6 - std::min((int) a.t, climb);
    }
    draw_upright((int) a.x + d * 3, hy, S->held, a.state == A_CARRY || a.state == A_LOAD ? 0.32f : 0.0f, 1.0f);
  }
  // hot shards still glowing
  for (auto &s : S->sh)
    if (s.on && s.T >= 0.2f) put((int) s.x, (int) s.y, glass_col(s.col, s.T, 1));
}
}  // namespace glass
}  // namespace diorama
