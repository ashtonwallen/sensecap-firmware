// Construction: a building lot from the side. An excavator digs the pit into dump trucks, mixer
// trucks pour the foundation, and the tower crane lifts columns, beams, concrete, panels and glass
// off the delivery trucks while crews in hard hats work each floor, ride the hoist and weld; floors
// go up one by one, the scaffold follows, the windows go in, the scaffold comes down and the
// building stands finished, lit at night. After a while a high-reach machine takes it down floor
// by floor, the hole is filled, and a different building starts. Progress follows the real clock:
// work happens 7 to 5, a building takes about five working hours, and the site stays where it got
// to while the scene isn't on screen. At night the site is quiet: work lights and a guard.
// Tap: the crane lifts the next load now.
#pragma once

namespace diorama {
namespace site {
static const int GY = 128, FH = 10, BX0 = 52, NBAY = 8, BX1 = BX0 + NBAY * 8, PIT_D = 16;
static const int MAST_X = 30, JIB_Y = 14, HOOK_TOP = 30, HOIST_X = 46;
static const int NWK = 12, NTRK = 3, NPART = 48, MAXTASK = 128;
enum { K_DIG, K_FOUND, K_FRAME, K_SLAB, K_ENCLOSE, K_ROOF, K_SCAF, K_CLEAN, K_STAND, K_DEMO, K_FILL };
static const float WEIGHT[] = {1.0f, 1.4f, 1.0f, 1.2f, 1.0f, 1.5f, 0.8f, 1.5f, 0, 1.0f, 1.0f};
static const int UNITS[] = {2, 1, 2, 3, 2, 1, 1, 1, 0, 6, 1};  // lifts, scoops of trucks, pours or chomps per task
struct Task { uint8_t kind, floor, part; };
struct Style { uint16_t wall, trim, glass, frame; uint8_t nf, win, storefront, roof, brick; };
enum { TR_NONE, TR_DUMP, TR_MIXER, TR_FLAT };
struct Truck { float x, tx; uint8_t kind, state, load; int16_t t; };  // state 0 arriving 1 parked 2 leaving
struct Worker {
  float x, y, tx;
  int16_t t;
  uint8_t on, level, want_level, role, riding, dir, act;
  uint16_t hat, vest, skin;
};
struct Part { float x, y, vx, vy; int16_t t; uint16_t c; };
enum { C_IDLE, C_TO_PICK, C_DOWN, C_RIG, C_UP, C_TO_DROP, C_DOWN2, C_UNRIG, C_UP2 };
struct State {
  Task plan[MAXTASK];
  int nplan, nbuild, idx, cycle;  // idx: tasks finished; tasks before nbuild are the build
  int units_done;                 // within the current task
  Style sty;
  // building, worked out from idx
  float pit, found;
  uint8_t frame[8], slab[8], wall[8], demo_bays[9];
  int scaf, roof, finished, demo_floors, trees;
  int lit_seed;
  // crane
  float trolley, hook, ttx;
  int cstate, ct, load, bonus;  // load: 0 none 1 columns 2 beams 3 bucket 4 panel 5 glass 6 unit 7 pallet
  float pick_x, pick_y, drop_x, drop_y;
  // excavator / demolisher
  float ex_tx, ex_ty, ex_bx, ex_by;
  int ex_state, ex_t, ex_on, ex_scoops;
  float pile;  // rubble beside the building
  Truck trk[NTRK];
  Worker wk[NWK], guard;
  Part part[NPART];
  float hoist_y;
  int hoist_caller;
  int key, pour_t, timed_t;
  bool working, started;
};
inline State *S = nullptr;
inline uint16_t *bg = nullptr;

inline float hours() { return local_hours(); }
inline bool dark() {
  float r, s, h = hours();
  sun_times(r, s);
  return h < r - 0.3f || h > s + 0.3f;
}
inline bool work_time() {
  float h = hours();
  return h >= 7 && h < 17;
}
// Seconds of working time since the epoch: 7 to 5 every day.
inline double work_seconds() {
  double loc = utc_now() + tz_min * 60.0;
  double days = floor(loc / 86400.0), sec = loc - days * 86400.0;
  return days * 36000.0 + std::clamp(sec - 7 * 3600.0, 0.0, 36000.0);
}
static const double BUILD_S = 5.0 * 3600, STAND_S = 3.0 * 3600, DEMO_S = 1.2 * 3600, CYCLE_S = BUILD_S + STAND_S + DEMO_S;

inline uint32_t hash(uint32_t x) {
  x ^= x >> 16, x *= 0x7feb352d, x ^= x >> 15, x *= 0x846ca68b, x ^= x >> 16;
  return x;
}

// ---- the plan for one building
inline void add(int kind, int floor, int part) {
  if (S->nplan < MAXTASK) S->plan[S->nplan++] = {(uint8_t) kind, (uint8_t) floor, (uint8_t) part};
}
inline void make_plan(int cycle) {
  uint32_t h = hash(cycle * 7919 + 17);
  Style &s = S->sty;
  static const uint16_t WALLS[6] = {rgb(170, 80, 60), rgb(196, 190, 176), rgb(120, 130, 140), rgb(220, 200, 160), rgb(90, 110, 100), rgb(160, 120, 90)};
  static const uint16_t TRIM[6] = {rgb(230, 220, 200), rgb(120, 116, 110), rgb(60, 64, 70), rgb(150, 110, 70), rgb(230, 230, 220), rgb(90, 70, 50)};
  static const uint16_t GLASS[4] = {rgb(110, 160, 200), rgb(80, 130, 150), rgb(140, 180, 190), rgb(70, 100, 140)};
  int w = h % 6;
  s.wall = WALLS[w], s.trim = TRIM[(h >> 3) % 6], s.glass = GLASS[(h >> 6) % 4];
  s.frame = (h >> 9) % 2 ? rgb(170, 70, 50) : rgb(150, 150, 150);
  s.nf = 5 + (h >> 11) % 4, s.win = 3 + (h >> 13) % 3, s.storefront = (h >> 15) % 2, s.roof = (h >> 16) % 3;
  s.brick = w == 0 || w == 5;
  S->nplan = 0;
  for (int k = 0; k < 4; k++) add(K_DIG, 0, k);
  for (int k = 0; k < 2; k++) add(K_FOUND, 0, k);
  for (int f = 0; f < s.nf; f++) {
    for (int k = 0; k < 4; k++) add(K_FRAME, f, k);
    for (int k = 0; k < 2; k++) add(K_SLAB, f, k);
    if (f >= 2)  // the walls follow two floors behind the frame
      for (int k = 0; k < 2; k++) add(K_ENCLOSE, f - 2, k);
  }
  for (int f = std::max(0, s.nf - 2); f < s.nf; f++)
    for (int k = 0; k < 2; k++) add(K_ENCLOSE, f, k);
  add(K_ROOF, 0, 0);
  for (int f = s.nf - 1; f >= 0; f -= 2) add(K_SCAF, f, 0);
  add(K_CLEAN, 0, 0);
  S->nbuild = S->nplan;
  add(K_STAND, 0, 0);
  for (int f = s.nf - 1; f >= 0; f--)
    for (int k = 0; k < 2; k++) add(K_DEMO, f, k);
  for (int k = 0; k < 3; k++) add(K_FILL, 0, k);
}

// ---- the building as it stands after idx tasks
inline void derive() {
  Style &s = S->sty;
  S->pit = S->found = 0;
  memset(S->frame, 0, 8), memset(S->slab, 0, 8), memset(S->wall, 0, 8), memset(S->demo_bays, 0, 9);
  S->scaf = 0, S->roof = 0, S->finished = 0, S->demo_floors = 0, S->trees = 0;
  int fill = 0;
  for (int i = 0; i < S->idx && i < S->nplan; i++) {
    Task &t = S->plan[i];
    switch (t.kind) {
      case K_DIG: S->pit += 0.25f; break;
      case K_FOUND: S->found += 0.5f; break;
      case K_FRAME: S->frame[t.floor] += 2, S->scaf = std::max(S->scaf, (int) t.floor + 1); break;
      case K_SLAB: S->slab[t.floor] += 4; break;
      case K_ENCLOSE: S->wall[t.floor] += 4; break;
      case K_ROOF: S->roof = 1; break;
      case K_SCAF: S->scaf = std::max(0, (int) t.floor - 1); break;
      case K_CLEAN: S->finished = 1, S->scaf = 0, S->trees = 1; break;
      case K_DEMO:
        S->finished = 0, S->trees = 0, S->roof = 0;
        if (t.part == 0) S->demo_bays[t.floor] = 4;
        else S->demo_bays[t.floor] = 8, S->demo_floors++;
        break;
      case K_FILL: fill++; break;
    }
  }
  if (fill) S->found = 0, S->pit = 1 - fill / 3.0f;  // foundations broken out, the hole filled back in
  (void) s;
}
inline int floors_standing() { return S->sty.nf - S->demo_floors; }
inline float task_weight(const Task &t) { return WEIGHT[t.kind]; }

// Where the clock says the work should have got to.
inline void target(int &cycle, int &idx) {
  double w = work_seconds();
  cycle = (int) floor(w / CYCLE_S);
  double p = w - cycle * CYCLE_S;
  if (cycle != S->cycle) return;  // caller rebuilds the plan first
  float tot = 0, demo_tot = 0;
  for (int i = 0; i < S->nbuild; i++) tot += task_weight(S->plan[i]);
  for (int i = S->nbuild + 1; i < S->nplan; i++) demo_tot += task_weight(S->plan[i]);
  if (p < BUILD_S) {
    float want = (float) (p / BUILD_S) * tot, acc = 0;
    idx = 0;
    while (idx < S->nbuild && acc + task_weight(S->plan[idx]) <= want) acc += task_weight(S->plan[idx++]);
  } else if (p < BUILD_S + STAND_S) {
    idx = S->nbuild;
  } else {
    float want = (float) ((p - BUILD_S - STAND_S) / DEMO_S) * demo_tot, acc = 0;
    idx = S->nbuild + 1;
    while (idx < S->nplan && acc + task_weight(S->plan[idx]) <= want) acc += task_weight(S->plan[idx++]);
  }
}

// ---- background: sky, town, ground, the building as it stands, the crane
inline int sky_bucket() {
  float r, s, h = hours();
  sun_times(r, s);
  if (h < r - 0.6f || h > s + 0.6f) return 0;
  if (h < r + 0.5f) return 1;
  if (h > s - 0.7f) return 3;
  return 2;
}
inline void build_bg() {
  int sky = sky_bucket();
  bool night = sky == 0;
  Style &s = S->sty;
  static const uint16_t TOP[4] = {rgb(10, 14, 34), rgb(80, 70, 120), rgb(96, 156, 214), rgb(90, 80, 140)};
  static const uint16_t LOW[4] = {rgb(30, 36, 66), rgb(240, 160, 110), rgb(176, 214, 236), rgb(250, 150, 90)};
  auto R = [](int x, int y, int w, int h, uint16_t c) {
    for (int j = y; j < y + h; j++)
      for (int i = x; i < x + w; i++)
        if (i >= 0 && j >= 0 && i < W && j < H) bg[j * W + i] = c;
  };
  for (int y = 0; y < GY; y++)
    for (int x = 0; x < W; x++) {
      uint16_t c = mix(TOP[sky], LOW[sky], y / (float) GY);
      if (night && hash(x * 131 + y * 977) % 160 == 0) c = rgb(210, 210, 230);
      bg[y * W + x] = c;
    }
  // the town behind
  for (int x = 0; x < W; x++) {
    uint32_t hb = hash(x / 9 + 1234);
    int top = GY - 18 - hb % 30;
    uint16_t c = night ? rgb(24, 26, 44) : mix(LOW[sky], rgb(90, 100, 120), 0.5f);
    for (int y = top; y < GY; y++) {
      uint16_t cc = c;
      if (x % 9 != 0 && (x % 3 == 1) && (y - top) % 4 == 2 && y < GY - 2) {
        bool lit = hash(x * 7 + y * 31 + S->lit_seed) % 3 == 0;
        cc = night ? (lit ? rgb(240, 210, 120) : rgb(34, 36, 56)) : mix(c, rgb(200, 220, 240), 0.3f);
      }
      bg[y * W + x] = cc;
    }
  }
  // ground: soil in section
  for (int y = GY; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint32_t r = hash(x * 3 + y * 1013);
      uint16_t c = y < GY + 2 ? rgb(110, 100, 70) : (y < GY + 10 ? rgb(130, 96, 60) : rgb(110, 80, 52));
      if (r % 23 == 0) c = rgb(150, 140, 130);
      if (r % 31 == 1) c = mix(c, rgb(0, 0, 0), 0.25f);
      if (night) c = mix(c, rgb(20, 20, 40), 0.55f);
      bg[y * W + x] = c;
    }
  // the pit and what's poured in it
  int depth = (int) (S->pit * PIT_D), fd = (int) (S->found * PIT_D);
  for (int y = GY; y < GY + depth; y++)
    for (int x = BX0 - 2 + (y - GY) / 3; x < BX1 + 2 - (y - GY) / 3; x++) {
      bool poured = y >= GY + depth - fd;
      uint16_t c = poured ? rgb(150, 150, 146) : (night ? rgb(30, 30, 50) : mix(TOP[sky], LOW[sky], 0.7f));
      if (!poured && y == GY + depth - 1) c = night ? rgb(50, 40, 34) : rgb(96, 70, 46);
      bg[y * W + x] = c;
    }
  // the building
  int nf = floors_standing();
  for (int f = 0; f < s.nf; f++) {
    if (S->demo_bays[f] >= NBAY) continue;
    int top = GY - (f + 1) * FH;
    int cut = NBAY - S->demo_bays[f];  // bays left on a floor being taken down
    for (int b = 0; b < NBAY && b < cut; b++) {
      int x0 = BX0 + b * 8;
      bool col = b < S->frame[f] || (b == S->frame[f] && b > 0);
      bool sl = b < S->slab[f], wl = b < S->wall[f];
      if (wl) {
        for (int y = top + 2; y < top + FH; y++)
          for (int x = x0; x < x0 + 8; x++) {
            uint16_t c = s.wall;
            if (s.brick && ((y % 3 == 0) || ((x + (y / 3) * 4) % 8 == 0))) c = mix(s.wall, rgb(60, 40, 30), 0.25f);
            int ww = s.win, wx0 = x0 + (8 - ww) / 2;
            bool shop = f == 0 && s.storefront;
            bool win = shop ? (x >= x0 + 1 && x < x0 + 7 && y >= top + 3) : (x >= wx0 && x < wx0 + ww && y >= top + 4 && y < top + 8);
            if (win) {
              bool lit = night && hash(f * 17 + b * 131 + S->lit_seed) % 3 != 0;
              c = lit ? rgb(250, 214, 130) : (night ? rgb(30, 36, 56) : s.glass);
              if (!night && (x - wx0 + y) % 5 == 0) c = mix(c, rgb(255, 255, 255), 0.35f);  // a glint
              if (shop && y == top + 3) c = s.trim;
            }
            bg[y * W + x] = c;
          }
      } else if (col) {  // open frame: see through to the sky
        R(x0, top + 2, 1, FH - 2, s.frame);
        if (b == NBAY - 1 && S->frame[f] >= NBAY) R(x0 + 7, top + 2, 1, FH - 2, s.frame);
        R(x0, top + 2, 8, 1, s.frame);
      }
      if (sl) R(x0, top, 8, 2, rgb(150, 150, 146)), R(x0, top + 1, 8, 1, rgb(126, 126, 122));
      else if (col) R(x0, top, 8, 1, s.frame);
      if (wl && f == s.nf - 1 && sl) R(x0, top - 1, 8, 1, s.trim);  // parapet
      if (wl) R(x0, top + 2, 8, 1, s.trim);
    }
  }
  if (S->roof && nf == s.nf) {
    int top = GY - s.nf * FH;
    if (s.roof == 0) R(BX0 + 40, top - 6, 12, 5, rgb(170, 174, 180)), R(BX0 + 42, top - 5, 3, 2, rgb(90, 90, 96));
    if (s.roof == 1) R(BX0 + 12, top - 9, 7, 7, rgb(130, 90, 60)), R(BX0 + 13, top - 2, 1, 2, rgb(60, 60, 60)), R(BX0 + 17, top - 2, 1, 2, rgb(60, 60, 60));
    if (s.roof == 2) R(BX0 + 6, top - 5, 20, 4, rgb(120, 124, 130)), R(BX0 + 30, top - 3, 4, 2, rgb(200, 60, 40));
  }
  // scaffold up the right face, a hoist up the left
  if (S->scaf > 0 && !S->finished) {
    int top = GY - S->scaf * FH - 4;
    for (int y = top; y < GY; y++) {
      bg[y * W + BX1 + 1] = rgb(150, 150, 160), bg[y * W + BX1 + 6] = rgb(150, 150, 160);
      if ((y - GY) % FH == 0) R(BX1 + 1, y, 6, 1, rgb(170, 130, 70));
      if ((y + (y / FH) * 3) % 10 == 0) R(BX1 + 2, y, 4, 1, rgb(130, 130, 140));
    }
    for (int y = top; y < GY; y++) bg[y * W + HOIST_X] = rgb(120, 120, 130), bg[y * W + HOIST_X + 1] = rgb(100, 100, 110);
  }
  // trees after it is done
  if (S->trees)
    for (int tx : {BX0 - 8, BX1 + 10}) {
      R(tx, GY - 6, 1, 6, rgb(90, 60, 40));
      for (int j = -5; j <= 0; j++)
        for (int i = -3; i <= 3; i++)
          if (i * i + (j + 3) * (j + 3) < 10) bg[(GY - 8 + j) * W + tx + i] = night ? rgb(20, 50, 30) : rgb(60, 130, 60);
    }
  // site office and a light at its door
  R(2, GY - 12, 22, 12, night ? rgb(120, 130, 150) : rgb(220, 224, 230));
  R(2, GY - 12, 22, 1, rgb(90, 96, 110));
  R(6, GY - 9, 6, 4, night ? rgb(250, 214, 130) : rgb(110, 150, 190));
  R(16, GY - 9, 4, 9, rgb(90, 96, 110));
  // the crane: mast, base, jib and counter-jib, cab, ties
  uint16_t yel = night ? rgb(150, 130, 40) : rgb(240, 200, 40), ydk = night ? rgb(110, 90, 30) : rgb(190, 150, 20);
  for (int y = JIB_Y; y < GY; y++) {
    bg[y * W + MAST_X] = yel, bg[y * W + MAST_X + 3] = yel;
    int k = (y - JIB_Y) % 6;
    bg[y * W + MAST_X + (k < 3 ? 1 + k / 2 : 2 - (k - 3) / 2)] = ydk;
  }
  R(MAST_X - 3, GY - 3, 10, 3, rgb(120, 120, 120));
  for (int x = 6; x < 157; x++) {
    bg[JIB_Y * W + x] = yel, bg[(JIB_Y + 2) * W + x] = yel;
    if (x % 4 == 0) bg[(JIB_Y + 1) * W + x] = ydk;
  }
  R(8, JIB_Y + 3, 10, 6, rgb(110, 110, 116));                          // counterweights
  R(MAST_X - 1, 4, 6, JIB_Y - 4, rgb(0, 0, 0)), R(MAST_X, 4, 4, JIB_Y - 4, yel);  // apex
  R(MAST_X + 4, JIB_Y + 3, 5, 5, night ? rgb(250, 214, 130) : rgb(60, 70, 80));    // cab
  R(MAST_X + 4, JIB_Y + 3, 5, 1, yel);
  for (int x = MAST_X + 4; x < 157; x++) {  // tie to the jib tip
    int y = 4 + (int) ((x - MAST_X - 4) * (JIB_Y - 4) / (float) (156 - MAST_X - 4));
    bg[y * W + x] = rgb(70, 70, 70);
  }
  for (int x = 6; x < MAST_X; x++) {
    int y = 4 + (int) ((MAST_X - x) * (JIB_Y - 4) / (float) (MAST_X - 6));
    bg[y * W + x] = rgb(70, 70, 70);
  }
  // work lights at night while the building isn't finished
  if (night && !S->finished)
    for (int lx : {40, 128}) {
      R(lx, GY - 22, 1, 22, rgb(60, 60, 64)), R(lx - 2, GY - 23, 5, 2, rgb(255, 250, 220));
      for (int y = GY - 22; y < H; y++)
        for (int x = lx - 40; x < lx + 40; x++) {
          if (x < 0 || x >= W) continue;
          float d = sqrtf((float) ((x - lx) * (x - lx)) + (y - GY + 4) * (y - GY + 4) * 3.0f) / 44.0f;
          if (d >= 1) continue;
          uint16_t &p = bg[y * W + x];
          p = mix(p, rgb(255, 240, 200), 0.28f * (1 - d) * (1 - d));
        }
    }
}

// ---- workers
inline void spawn_crew() {
  static const uint16_t HATS[4] = {rgb(250, 210, 30), rgb(250, 250, 250), rgb(250, 130, 30), rgb(40, 110, 220)};
  static const uint16_t VESTS[3] = {rgb(250, 120, 20), rgb(190, 240, 40), rgb(250, 200, 40)};
  static const uint16_t SKIN[5] = {rgb(240, 200, 170), rgb(210, 160, 120), rgb(170, 120, 80), rgb(120, 80, 50), rgb(250, 214, 186)};
  for (int i = 0; i < NWK; i++) {
    Worker &w = S->wk[i];
    if (w.on) continue;
    w = {};
    w.on = 1, w.x = 14 + frange(-4, 4), w.y = GY, w.tx = w.x, w.level = 0, w.want_level = 0;
    w.role = i < 2 ? 1 : (i == 2 ? 2 : 0);  // riggers, a spotter, the rest on the floors
    w.hat = i == 2 ? HATS[1] : HATS[rnd() % 4], w.vest = VESTS[rnd() % 3], w.skin = SKIN[rnd() % 5];
    w.t = rnd() % 200;
  }
}
inline float level_y(int lv) { return lv == 0 ? GY : GY - lv * FH; }
inline int work_level() {  // where the floor crew should be for the current task
  if (S->idx >= S->nplan) return 0;
  Task &t = S->plan[S->idx];
  switch (t.kind) {
    case K_FRAME: return t.floor;
    case K_SLAB: return t.floor + 1;
    case K_ENCLOSE: return t.floor;
    case K_ROOF: return S->sty.nf;
    case K_SCAF: return std::max(0, (int) t.floor - 1);
    default: return 0;
  }
}
inline void worker_step(Worker &w, bool home) {
  const float sp = 0.35f;
  if (home) w.want_level = 0;
  if (w.riding) {  // in the hoist
    float ty = level_y(w.want_level);
    S->hoist_y += (ty > S->hoist_y ? 1 : -1) * std::min(0.4f, fabsf(ty - S->hoist_y));
    w.y = S->hoist_y;
    if (fabsf(ty - S->hoist_y) < 0.01f) w.riding = 0, w.level = w.want_level, w.y = ty, w.tx = BX0 + 4 + frange(0, 56);
    return;
  }
  if (w.level != w.want_level) {  // walk to the hoist, wait for the car
    w.tx = HOIST_X - 2;
    if (fabsf(w.x - w.tx) < 0.5f) {
      bool busy = false;
      for (auto &o : S->wk) busy |= o.on && o.riding;
      int me = (int) (&w - S->wk), c = S->hoist_caller;
      if (c < 0 || c >= NWK || !S->wk[c].on || S->wk[c].riding || S->wk[c].level == S->wk[c].want_level) S->hoist_caller = c = me;
      if (!busy && c == me) {  // one call at a time
        S->hoist_y += (level_y(w.level) > S->hoist_y ? 1 : -1) * std::min(0.6f, fabsf(level_y(w.level) - S->hoist_y));
        if (fabsf(S->hoist_y - level_y(w.level)) < 0.01f) w.riding = 1;
      }
    }
  } else if (home) {
    w.tx = 12;
    if (fabsf(w.x - 12) < 0.5f) w.on = 0;
  } else if (--w.t <= 0) {  // pick something to do on this level
    w.t = 120 + rnd() % 400;
    w.act = rnd() % 3;
    float lo = w.level == 0 ? 6 : BX0 + 2, hi = w.level == 0 ? 150 : BX1 - 2;
    if (w.role == 1 && w.level == 0) lo = S->pick_x - 8, hi = S->pick_x + 8;
    if (w.role == 2 && w.level == 0) lo = 118, hi = 124;
    w.tx = frange(lo, hi);
  }
  if (S->cstate == C_RIG && w.role == 1 && w.level == 0) w.tx = S->pick_x + (&w == &S->wk[0] ? -3 : 3);
  if (S->cstate == C_UNRIG && w.role == 0 && w.level == w.want_level && (&w - S->wk) % 3 == 0) w.tx = S->drop_x + ((&w - S->wk) % 2 ? -3 : 3);
  float d = w.tx - w.x;
  if (fabsf(d) > sp) w.x += d > 0 ? sp : -sp, w.dir = d > 0;
  else w.x = w.tx;
  w.y = level_y(w.level);
  if (w.level == 0 && w.x > BX0 - 1 && w.x < BX1 + 1 && S->pit > S->found) w.y = GY + (int) (S->pit * PIT_D) - (int) (S->found * PIT_D);  // down in the pit
}

// ---- crane
inline void start_lift(int load, float px0, float py0, float dx, float dy) {
  S->load = load, S->pick_x = px0, S->pick_y = py0, S->drop_x = dx, S->drop_y = dy;
  S->cstate = C_TO_PICK, S->ct = 0;
}
inline bool crane_step() {  // true when a lift has just been set down
  const float TS = 0.5f, HS = 0.4f;
  auto mv = [](float &v, float to, float s) {
    if (fabsf(to - v) <= s) {
      v = to;
      return true;
    }
    v += to > v ? s : -s;
    return false;
  };
  switch (S->cstate) {
    case C_IDLE: mv(S->hook, HOOK_TOP, HS); break;
    case C_TO_PICK:
      if (mv(S->hook, HOOK_TOP, HS) && mv(S->trolley, S->pick_x, TS)) S->cstate = C_DOWN;
      break;
    case C_DOWN:
      if (mv(S->hook, S->pick_y - 10, HS)) S->cstate = C_RIG, S->ct = 0;
      break;
    case C_RIG:
      if (++S->ct > 70) S->cstate = C_UP, S->ct = 0;
      break;
    case C_UP: {
      float clear = std::min((float) HOOK_TOP, GY - floors_standing() * FH - 22.0f);
      if (mv(S->hook, std::max(20.0f, clear), HS)) S->cstate = C_TO_DROP;
      break;
    }
    case C_TO_DROP:
      if (mv(S->trolley, S->drop_x, TS)) S->cstate = C_DOWN2;
      break;
    case C_DOWN2:
      if (mv(S->hook, S->drop_y - 10, HS)) S->cstate = C_UNRIG, S->ct = 0;
      break;
    case C_UNRIG:
      if (++S->ct > (S->load == 3 ? 160 : 80)) {
        S->cstate = C_UP2;
        int l = S->load;
        S->load = 0;
        if (l == 3)  // concrete out of the bucket
          for (int k = 0; k < 10; k++)
            for (auto &p : S->part)
              if (p.t <= 0) {
                p = {S->drop_x + frange(-4, 4), S->drop_y - 1, frange(-0.3f, 0.3f), -frange(0, 0.3f), 30, rgb(160, 160, 156)};
                break;
              }
        return true;
      }
      break;
    case C_UP2:
      if (mv(S->hook, HOOK_TOP, HS)) S->cstate = C_IDLE;
      break;
  }
  return false;
}

// ---- trucks
inline Truck *truck(int kind) {
  for (auto &t : S->trk)
    if (t.kind == kind && t.state < 2) return &t;
  return nullptr;
}
inline Truck *call_truck(int kind) {
  if (Truck *t = truck(kind)) return t;
  for (auto &t : S->trk)
    if (t.kind == TR_NONE) {
      t = {};
      t.kind = kind, t.x = 176, t.tx = kind == TR_MIXER ? 124 : (kind == TR_DUMP ? 142 : 134), t.state = 0;
      t.load = kind == TR_FLAT ? 4 : (kind == TR_DUMP ? 0 : 1);
      return &t;
    }
  return nullptr;
}
inline void dismiss(int kind) {
  for (auto &t : S->trk)
    if (t.kind == kind && t.state < 2) t.state = 2, t.tx = 190;
}
inline bool parked(Truck *t) { return t && t->state == 1; }

// ---- excavator arm
inline void arm_target(float tx, float ty) { S->ex_tx = tx, S->ex_ty = ty; }
inline void arm_move() {
  float d = 0.6f;
  S->ex_bx += std::clamp(S->ex_tx - S->ex_bx, -d, d), S->ex_by += std::clamp(S->ex_ty - S->ex_by, -d, d);
}
inline bool arm_there() { return fabsf(S->ex_tx - S->ex_bx) < 0.7f && fabsf(S->ex_ty - S->ex_by) < 0.7f; }
inline void spray(float x, float y, uint16_t c, int n, float up) {
  for (int k = 0; k < n; k++)
    for (auto &p : S->part)
      if (p.t <= 0) {
        p = {x + frange(-2, 2), y, frange(-0.4f, 0.4f), -frange(0, up), (int16_t) (25 + rnd() % 20), c};
        break;
      }
}

// ---- the current task: returns true when one unit of it is done
inline bool do_task(Task &t, bool go) {
  int nf = S->sty.nf;
  switch (t.kind) {
    case K_DIG:
    case K_FILL: {
      S->ex_on = 1;
      Truck *tr = call_truck(TR_DUMP);
      if (!parked(tr)) {
        arm_target(110, GY - 10);
        return false;
      }
      if (t.kind == K_FILL) {  // the truck tips its load in
        if (++S->ex_t == 1) tr->load = 4;
        if (S->ex_t % 50 == 0 && tr->load > 0) tr->load--, spray(118, GY - 2, rgb(130, 96, 60), 6, 0.5f);
        arm_target(100 - (S->ex_t % 200) / 6.0f, GY - 3);
        if (tr->load == 0 && S->ex_t > 260) {
          S->ex_t = 0, dismiss(TR_DUMP);
          return true;
        }
        return false;
      }
      // scoop in the pit, swing, dump into the truck
      float dep = GY + S->pit * PIT_D + 4;
      switch (S->ex_state) {
        case 0: arm_target(frange(84, 112), dep), S->ex_state = 1; break;
        case 1:
          arm_move();
          if (arm_there()) S->ex_state = 2, S->ex_t = 0;
          break;
        case 2:
          if (++S->ex_t > 30) spray(S->ex_bx, S->ex_by, rgb(130, 96, 60), 2, 0.6f), arm_target(154, GY - 16), S->ex_state = 3;
          break;
        case 3:
          arm_move();
          if (arm_there()) S->ex_state = 4, S->ex_t = 0;
          break;
        case 4:
          if (S->ex_t == 0) spray(154, GY - 14, rgb(130, 96, 60), 6, 0.2f);
          if (++S->ex_t > 30) {
            S->ex_state = 0;
            if (++tr->load >= 4) {
              dismiss(TR_DUMP);
              return true;
            }
          }
          break;
      }
      return false;
    }
    case K_FOUND: {
      Truck *tr = call_truck(TR_MIXER);
      if (!parked(tr)) return false;
      if (++S->pour_t % 6 == 0) spray(BX1 - 2, GY - 2, rgb(160, 160, 156), 1, 0.1f);
      if (S->pour_t > 1600) {
        S->pour_t = 0, dismiss(TR_MIXER);
        return true;
      }
      return false;
    }
    case K_FRAME:
    case K_ENCLOSE:
    case K_ROOF: {
      Truck *tr = call_truck(TR_FLAT);
      if (S->cstate == C_IDLE && !parked(tr)) return false;
      if (S->cstate == C_IDLE && go) {
        int load = t.kind == K_FRAME ? 1 + (S->units_done % 2) : (t.kind == K_ROOF ? 6 : 4 + (S->units_done % 2));
        float bay = t.part * 2 + (t.kind == K_ENCLOSE ? (S->units_done % 2) * 2 : S->units_done % 2);
        if (t.kind == K_ENCLOSE) bay = t.part * 4 + S->units_done * 2 + 1;
        float dx = BX0 + bay * 8 + 4;
        float dy = t.kind == K_ROOF ? GY - nf * FH : (t.kind == K_FRAME ? level_y(t.floor) : level_y(t.floor + 1));
        if (t.kind == K_ENCLOSE) dx = BX1 + 10, dy = level_y(t.floor + 1);  // panels go to the scaffold side
        if (t.kind == K_ROOF) dx = BX0 + 24;
        start_lift(load, 144, GY - 4, dx, dy);
      }
      if (crane_step()) {
        if (tr && tr->load > 0) tr->load--;
        if (S->units_done + 1 >= UNITS[t.kind]) dismiss(TR_FLAT);
        return true;
      }
      return false;
    }
    case K_SLAB: {
      Truck *tr = call_truck(TR_MIXER);
      if (S->cstate == C_IDLE && !parked(tr)) return false;
      if (S->cstate == C_IDLE && go) start_lift(3, 120, GY - 1, BX0 + t.part * 32 + 6 + S->units_done * 10, level_y(t.floor + 1));
      if (crane_step()) {
        if (S->units_done + 1 >= UNITS[t.kind] && t.part == 1) dismiss(TR_MIXER);
        return true;
      }
      return false;
    }
    case K_SCAF:
    case K_CLEAN:
      if (++S->timed_t > (t.kind == K_SCAF ? 1400 : 1800)) {
        S->timed_t = 0;
        return true;
      }
      if (t.kind == K_CLEAN && S->timed_t % 40 == 0) spray(frange(BX0, BX1), GY - 1, rgb(160, 150, 130), 2, 0.3f);
      return false;
    case K_DEMO: {  // chomp a bay from the top floor
      S->ex_on = 2;
      int f = t.floor, b = NBAY - 1 - (t.part * 4 + (S->units_done * 4) / UNITS[K_DEMO]);
      float bx = BX0 + b * 8 + 4, by = GY - f * FH - 6;
      switch (S->ex_state) {
        case 0: arm_target(bx, by), S->ex_state = 1; break;
        case 1:
          arm_move();
          if (arm_there()) S->ex_state = 2, S->ex_t = 0;
          break;
        case 2:
          if (++S->ex_t % 20 == 0) spray(bx, by, mix(S->sty.wall, rgb(150, 150, 150), 0.5f), 4, 0.5f), spray(bx, by, rgb(200, 196, 186), 2, 0.8f);
          if (S->ex_t > 140) {
            S->ex_state = 0, S->pile = std::min(12.0f, S->pile + 1);
            return true;
          }
          break;
      }
      return false;
    }
  }
  return true;
}

inline void apply_jump(int idx) {  // skip ahead without the animation
  S->idx = std::clamp(idx, 0, S->nplan);
  S->units_done = 0, S->cstate = C_IDLE, S->load = 0, S->ex_state = 0, S->ex_t = 0, S->pour_t = 0, S->timed_t = 0, S->started = 0;
  for (auto &t : S->trk) t.kind = TR_NONE;
  derive();
  S->key = -1;
}

inline void sync_clock(bool jump_any) {
  int cyc = (int) floor(work_seconds() / CYCLE_S), idx = 0;
  if (cyc != S->cycle) {
    S->cycle = cyc, make_plan(cyc);
    S->lit_seed = hash(cyc) % 1000;
    target(cyc, idx);
    apply_jump(idx);
    return;
  }
  target(cyc, idx);
  if (jump_any ? idx != S->idx : idx > S->idx + 3) apply_jump(idx);
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    memset(S, 0, sizeof(State));
    S->cycle = -1;
  }
  S->trolley = 90, S->hook = HOOK_TOP, S->hoist_y = GY, S->ex_bx = 110, S->ex_by = GY - 10;
  for (auto &w : S->wk) w.on = 0;
  for (auto &p : S->part) p.t = 0;
  S->guard = {}, S->guard.on = 1, S->guard.x = 20, S->guard.tx = 140;
  sync_clock(true);
  if (work_time() && S->idx < S->nbuild) spawn_crew();
  for (auto &w : S->wk)
    if (w.on) w.level = w.want_level = work_level(), w.y = level_y(w.level), w.x = w.level ? frange(BX0 + 4, BX1 - 4) : w.x;
}

inline void tap(int x, int y) {
  (void) x, (void) y;
  if (S->cstate != C_IDLE) return;
  Task *t = S->idx < S->nplan ? &S->plan[S->idx] : nullptr;
  bool lift_task = t && (t->kind == K_FRAME || t->kind == K_ENCLOSE || t->kind == K_ROOF || t->kind == K_SLAB);
  if (lift_task) {
    Truck *tr = call_truck(t->kind == K_SLAB ? TR_MIXER : TR_FLAT);
    if (tr && tr->state == 0) tr->x = tr->tx, tr->state = 1;  // the truck was just round the corner
    S->bonus = 2;  // go now, don't wait for the schedule
  } else {
    // something off the pallets to the top of whatever is standing
    int nf = floors_standing();
    float top = nf > 0 && S->found >= 1 ? GY - nf * FH : GY;
    start_lift(7, 130, GY, BX0 + 8 + (rnd() % 6) * 8, top);
    S->bonus = 1;
  }
}

inline void step() {
  if (frame_no % 100 == 0) sync_clock(false);
  Task &cur = S->plan[std::min(S->idx, S->nplan - 1)];
  bool wt = work_time() && S->idx < S->nplan && cur.kind != K_STAND;
  int on = 0;
  for (auto &w : S->wk) on += w.on;
  if (wt && on == 0 && hours() < 16.5f) spawn_crew();
  // is the work ahead of the clock? then the crew waits for it
  int cyc, want = S->idx;
  target(cyc, want);
  if (S->idx < S->nplan && cur.kind == K_STAND && want > S->idx) S->idx++, derive(), S->key = -1;  // time to take it down
  bool may_go = want > S->idx || S->bonus == 2;
  S->working = wt && on > 0;
  if (S->bonus == 1) {  // a lift just for show
    if (crane_step()) S->bonus = 0;
  } else if (S->working && (S->started || may_go)) {
    Task &t = S->plan[S->idx];
    S->started = 1;
    if (do_task(t, true)) {
      S->units_done++;
      if (S->bonus == 2) S->bonus = 0;
      if (S->units_done >= UNITS[t.kind]) S->units_done = 0, S->idx++, S->started = 0, derive();
      S->key = -1;
    }
  } else {
    crane_step();
    if (!S->working) dismiss(TR_FLAT), dismiss(TR_MIXER), dismiss(TR_DUMP);
  }
  if (S->ex_on && S->ex_state == 0 && !S->working) arm_target(118, GY - 8), arm_move();
  // the machine shows only while there's digging, filling or demolition to do
  if (S->idx < S->nplan) {
    int k = S->plan[S->idx].kind;
    S->ex_on = (k == K_DIG || k == K_FILL) ? 1 : (k == K_DEMO ? 2 : 0);
  } else S->ex_on = 0;
  // rubble hauled away during demolition
  if (S->pile > 6 && S->working) {
    Truck *tr = call_truck(TR_DUMP);
    if (parked(tr) && frame_no % 30 == 0) {
      S->pile -= 0.5f, tr->load = std::min(4, tr->load + 1);
      if (S->pile <= 1) dismiss(TR_DUMP);
    }
  }
  // trucks
  for (auto &t : S->trk) {
    if (t.kind == TR_NONE) continue;
    float d = t.tx - t.x;
    t.x += std::clamp(d, -0.6f, 0.6f);
    if (t.state == 0 && fabsf(d) < 0.01f) t.state = 1;
    if (t.state == 2 && t.x > 180) t.kind = TR_NONE;
  }
  // people
  bool home = !wt || hours() >= 16.9f;
  int wl = work_level();
  for (auto &w : S->wk) {
    if (!w.on) continue;
    if (w.role == 0 && !home) w.want_level = std::min(wl, floors_standing());
    worker_step(w, home);
  }
  if (dark() || !work_time()) {  // the night guard does the rounds
    Worker &g = S->guard;
    if (fabsf(g.tx - g.x) < 0.5f) g.tx = g.tx < 80 ? 150 : 6, g.t = 200;
    if (g.t > 0) g.t--;
    else g.x += g.tx > g.x ? 0.22f : -0.22f, g.dir = g.tx > g.x;
  }
  for (auto &p : S->part)
    if (p.t > 0) p.t--, p.x += p.vx, p.y += p.vy, p.vy += 0.06f;
}

// ---- drawing
inline void draw_worker(const Worker &w, int ph) {
  int x = (int) (w.x + 0.5f), y = (int) (w.y + 0.5f) - 1;
  bool moving = fabsf(w.tx - w.x) > 0.01f;
  int step = moving && ((ph >> 2) & 1);
  put(x - 1 + step, y, rgb(50, 50, 60)), put(x + 1, y, rgb(50, 50, 60));
  put(x - 1, y - 1, rgb(60, 70, 110)), put(x + 1, y - 1, rgb(60, 70, 110));
  rect(x - 1, y - 5, 3, 4, w.vest);
  put(x, y - 4, rgb(220, 220, 220));  // a reflective stripe
  rect(x - 1, y - 7, 3, 2, w.skin);
  rect(x - 1, y - 8, 3, 1, w.hat), put(w.dir ? x + 2 : x - 2, y - 8, w.hat);
  if (!moving && w.act == 1 && (ph / 6) % 2) put(w.dir ? x + 2 : x - 2, y - 4 - (ph / 3) % 2, rgb(150, 150, 160));  // hammering
}
inline void draw_load(int load, int x, int y) {  // y = bottom of the load
  switch (load) {
    case 1: for (int k = 0; k < 3; k++) rect(x - 1 + k * 2 - 2, y - 9, 1, 9, S->sty.frame); break;
    case 2: rect(x - 8, y - 2, 16, 2, S->sty.frame), rect(x - 8, y - 4, 16, 1, S->sty.frame); break;
    case 3: rect(x - 2, y - 5, 5, 4, rgb(110, 110, 116)), rect(x - 1, y - 1, 3, 1, rgb(110, 110, 116)), rect(x - 2, y - 5, 5, 1, rgb(160, 160, 156)); break;
    case 4: rect(x - 4, y - 7, 8, 7, S->sty.wall), rect(x - 2, y - 5, 4, 3, S->sty.glass); break;
    case 5: rect(x - 4, y - 6, 8, 6, mix(S->sty.glass, rgb(255, 255, 255), 0.3f)), rect(x - 4, y - 6, 8, 1, rgb(80, 80, 80)); break;
    case 6: rect(x - 5, y - 5, 10, 5, rgb(170, 174, 180)), rect(x - 3, y - 4, 3, 2, rgb(90, 90, 96)); break;
    case 7: rect(x - 3, y - 4, 6, 3, rgb(200, 160, 100)), rect(x - 3, y - 1, 6, 1, rgb(150, 110, 60)); break;
  }
}
inline void draw_truck(const Truck &t, bool night) {
  int x = (int) t.x;  // cab on the left (they drive in facing left)
  int y = GY - 1;
  uint16_t cab = t.kind == TR_DUMP ? rgb(220, 120, 30) : (t.kind == TR_MIXER ? rgb(230, 230, 226) : rgb(40, 90, 160));
  rect(x, y - 8, 6, 6, cab), rect(x + 1, y - 7, 3, 2, night ? rgb(60, 70, 90) : rgb(150, 190, 220));
  rect(x, y - 2, 26, 1, rgb(50, 50, 54));
  for (int wx : {x + 3, x + 16, x + 22}) rect(wx - 1, y - 1, 3, 2, rgb(30, 30, 30)), put(wx, y - 1, rgb(120, 120, 120));
  if (night) put(x - 1, y - 4, rgb(255, 250, 210)), add_light(x - 3, y - 2, 60, 55, 30), add_light(x - 5, y - 1, 40, 36, 20);
  if (t.kind == TR_DUMP) {
    rect(x + 7, y - 8, 19, 6, rgb(200, 100, 30)), rect(x + 8, y - 7, 17, 1, rgb(160, 80, 20));
    for (int k = 0; k < t.load; k++) rect(x + 9 + k * 4, y - 10, 4, 2, rgb(130, 96, 60));
  } else if (t.kind == TR_MIXER) {
    for (int k = 0; k < 16; k++) {
      int hgt = 7 - abs(k - 8) / 3;
      uint16_t c = ((k + frame_no / 4) % 5 < 2) ? rgb(200, 60, 40) : rgb(220, 220, 216);
      rect(x + 8 + k, y - 3 - hgt, 1, hgt, c);
    }
    rect(x - 4, y - 4, 4, 1, rgb(120, 120, 120));  // chute
  } else {
    rect(x + 7, y - 3, 19, 1, rgb(90, 80, 70));
    for (int k = 0; k < t.load; k++) rect(x + 9 + (k % 2) * 8, y - 5 - (k / 2) * 2, 7, 2, k % 2 ? S->sty.wall : S->sty.frame);
  }
}
inline void draw_machine(bool night) {
  bool demo = S->ex_on == 2;
  float L1 = demo ? 48 : 30, L2 = demo ? 46 : 28;
  float bx = demo ? 126 : 122, by = GY - 9;
  uint16_t body = demo ? rgb(240, 140, 30) : rgb(240, 200, 40), arm = demo ? rgb(220, 120, 20) : rgb(220, 180, 30);
  if (night) body = mix(body, rgb(20, 20, 40), 0.5f), arm = mix(arm, rgb(20, 20, 40), 0.5f);
  rect((int) bx - 4, GY - 3, 18, 3, rgb(50, 50, 54));  // tracks
  for (int k = 0; k < 6; k++) put((int) bx - 3 + k * 3, GY - 2, rgb(90, 90, 96));
  rect((int) bx - 3, GY - 9, 16, 6, body), rect((int) bx + 6, GY - 13, 6, 5, body), rect((int) bx + 7, GY - 12, 4, 3, night ? rgb(250, 214, 130) : rgb(120, 160, 200));
  // two-link arm to the bucket
  float tx = S->ex_bx - bx, ty = S->ex_by - by, d = std::min(sqrtf(tx * tx + ty * ty), L1 + L2 - 0.5f);
  d = std::max(d, fabsf(L1 - L2) + 1);
  float a = atan2f(ty, tx), c = (L1 * L1 + d * d - L2 * L2) / (2 * L1 * d);
  float e = a + acosf(std::clamp(c, -1.0f, 1.0f)) * (tx < 0 ? 1 : -1);
  float ex = bx + L1 * cosf(e), ey = by + L1 * sinf(e);
  float ux = S->ex_bx, uy = S->ex_by;
  if (sqrtf(tx * tx + ty * ty) > L1 + L2 - 0.5f) {
    float k = (L1 + L2 - 0.5f) / sqrtf(tx * tx + ty * ty);
    ux = bx + tx * k, uy = by + ty * k;
  }
  auto line = [&](float x0, float y0, float x1, float y1, uint16_t col, int w) {
    int n = (int) (fmaxf(fabsf(x1 - x0), fabsf(y1 - y0)) * 1.5f) + 1;
    for (int i = 0; i <= n; i++) {
      float f = i / (float) n;
      int x = (int) (x0 + (x1 - x0) * f), y = (int) (y0 + (y1 - y0) * f);
      rect(x, y, w, w, col);
    }
  };
  line(bx, by, ex, ey, arm, 2), line(ex, ey, ux, uy, arm, demo ? 1 : 2);
  if (demo) rect((int) ux - 2, (int) uy - 1, 4, 3, rgb(60, 60, 66)), put((int) ux + ((frame_no / 6) % 2 ? 2 : 1), (int) uy + 2, rgb(60, 60, 66));
  else rect((int) ux - 1, (int) uy - 1, 4, 3, rgb(70, 70, 76));
}

inline void draw() {
  int sky = sky_bucket();
  if (S->key != sky) S->key = sky, build_bg();
  memcpy(px, bg, W * H * 2);
  bool night = sky == 0;
  // rubble pile
  for (int i = 0; i < (int) S->pile * 3; i++) {
    int x = BX1 + 4 + (int) (hash(i * 13) % 14), y = GY - 1 - (int) (hash(i * 7 + 3) % (1 + (int) S->pile / 2));
    put(x, y, hash(i) % 2 ? mix(S->sty.wall, rgb(120, 120, 120), 0.5f) : rgb(140, 136, 128));
  }
  if (S->bonus == 1 && S->cstate <= C_RIG) draw_load(7, 130, GY);  // a pallet waiting by the gate
  // hoist car
  if (S->scaf > 0 && !S->finished) {
    int hy = (int) S->hoist_y;
    rect(HOIST_X - 5, hy - 9, 5, 9, rgb(80, 120, 160)), rect(HOIST_X - 4, hy - 8, 3, 5, night ? rgb(250, 214, 130) : rgb(150, 190, 220));
  }
  for (auto &t : S->trk)
    if (t.kind != TR_NONE) draw_truck(t, night);
  if (S->ex_on) draw_machine(night);
  // crane trolley, cable, hook and load
  {
    int tx = (int) S->trolley, hy = (int) S->hook;
    rect(tx - 2, JIB_Y + 2, 5, 2, rgb(60, 60, 66));
    for (int y = JIB_Y + 4; y < hy; y++) put(tx, y, rgb(40, 40, 40));
    rect(tx - 1, hy, 3, 2, rgb(200, 40, 30));
    if (S->load) draw_load(S->load, tx, hy + 10);
    if (S->cstate == C_RIG || S->cstate == C_UNRIG)  // slings
      for (int k = 2; k < 5; k++) put(tx - k / 2, hy + k, rgb(60, 60, 60)), put(tx + k / 2, hy + k, rgb(60, 60, 60));
  }
  // red light on the crane top, blinking
  if ((frame_no / 20) % 2) put(MAST_X + 1, 3, rgb(255, 40, 30)), put(MAST_X + 2, 3, rgb(255, 40, 30)), put(156, JIB_Y - 1, rgb(255, 40, 30));
  // people
  for (auto &w : S->wk)
    if (w.on) draw_worker(w, (int) frame_no + (int) (w.x * 3));
  // welding sparks on the frame floors
  if (S->working && S->idx < S->nplan && S->plan[S->idx].kind == K_FRAME && frame_no % 4 == 0) {
    int f = S->plan[S->idx].floor;
    float x = BX0 + 4 + (frame_no / 80 % 8) * 8, y = level_y(f) - 6;
    spray(x, y, rgb(255, 240, 160), 1, 0.6f);
    add_light((int) x, (int) y, 80, 70, 40);
  }
  if (night || !work_time()) {  // the guard and the torch
    Worker &g = S->guard;
    Worker gg = g;
    gg.hat = rgb(30, 30, 60), gg.vest = rgb(40, 50, 90), gg.skin = rgb(210, 160, 120);
    draw_worker(gg, (int) frame_no);
    if (night)
      for (int k = 3; k < 14; k++)
        for (int j = -k / 3; j <= k / 3; j++) add_light((int) g.x + (g.dir ? k : -k), GY - 3 + j, 30 - k * 2, 28 - k * 2, 18 - k);
  }
  for (auto &p : S->part)
    if (p.t > 0) put((int) p.x, (int) p.y, p.c);
}
}  // namespace site
}  // namespace diorama
