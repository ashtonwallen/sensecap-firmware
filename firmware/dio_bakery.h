// Bakery: a two-storey cutaway. Upstairs the kitchen: bakers carry flour to the mixer, take the
// dough to the bench, divide and shape it onto trays, fill the proof racks, load and unload the
// three deck ovens (they glow when open), and set the trays to cool, then send them down the lift.
// Downstairs the shop: the lift fills the tray rack, the counter staff stock the shelves, and
// customers queue, are served at two tills and go. The night crew starts late in the evening and
// the van takes the early trays for the cafes; the shop opens around half past six, the shelves
// empty over the morning, the afternoon crew bakes smaller batches, and it all closes in the
// evening. Tap: a fresh tray comes out of the oven right away.
#pragma once

namespace diorama {
namespace bakery {
static const int FY1 = 76, FB = 139, FF = 148;  // feet rows: kitchen floor, behind the counter, in front of it
enum { BAG, LOAF, CROI, ROLL, NPROD };
static const int CAP[NPROD] = {14, 14, 7, 7};
static const int BAKE_T[NPROD] = {5200, 6400, 4600, 4200};
static const int PROOF_T = 7000, COOL_T = 2000, MIX_T = 1500, MAXT = 12, PER_TRAY = 4;
static const int UNIT = 3;  // each piece on a shelf stands for three sold
enum { L_NONE, L_BENCH, L_PROOF, L_DECK, L_COOL, L_LIFT, L_DOWN, L_HELD };
struct Tray { uint8_t prod, n, loc, slot, claimed; int16_t t; };  // t counts up: proof, bake or cool
struct Look { uint16_t skin, hair, top, legs, hat; uint8_t kid; };
// bakers' jobs
enum { B_OFF, B_IDLE, B_SACK, B_DOUGH, B_SHAPE, B_TOPROOF, B_LOAD, B_UNLOAD, B_TOLIFT, B_LEAVE, B_WIPE };
// shop staff jobs
enum { S_OFF, S_IDLE, S_FETCH, S_GIVE, S_STOCK, S_CLEAR, S_LEAVE, V_IN, V_OUT };
// customers
enum { C_NONE, C_ENTER, C_QUEUE, C_TILL, C_WAIT, C_PAY, C_LEAVE };
struct Worker {
  float x, tx;
  int16_t t, tray, a, b;  // a, b: job arguments
  uint8_t job, step, carry, dir, on;
  Look look;
};
struct Cust {
  float x, tx;
  int16_t t, wait;
  uint8_t state, spot, till, want, got, bag, pref;
  Look look;
};
static const int NBK = 5, NSV = 3, NCU = 14, NPASS = 6, NPUFF = 10;
struct Puff { float x, y; int16_t t; };
struct State {
  Tray tray[MAXT];
  Worker bk[NBK], sv[NSV], driver;
  Cust cu[NCU];
  Worker pass[NPASS];  // people walking by on the pavement (x, dir, look)
  Puff puff[NPUFF];
  int stock[NPROD];
  int mixer_flour, mixer_t, mixer_prod, mixer_trays, mixer_claim;  // mixer_t: -1 empty, 0.. running, MIX_T done
  int bench_dough, bench_prod, bench_tray, shape_claim[2];
  int deck_open[3];
  float lift_y;
  int lift_state, lift_tray, lift_t;
  int queue[6];  // customer index per queue spot, -1 free
  int till_cust[2];
  int van_x, van_state, van_t, van_trips;
  int extra_t, key, sales, clear_t;
  float spawn_acc;
  int pending;
};
inline State *S = nullptr;
inline uint16_t *bg = nullptr;

inline float hours() { return local_hours(); }
inline int spr(int p);  // pieces shown on a shelf
inline int capu(int p) { return CAP[p] * UNIT; }
inline bool dark() {
  float r, s, h = hours();
  sun_times(r, s);
  return h < r - 0.3f || h > s + 0.3f;
}
inline int want_bakers(float h) {
  int n = 0;
  if (h >= 22.5f || h < 7) n = 4;
  else if (h < 10) n = 2;
  else if (h >= 12 && h < 15.5f) n = 2;
  else if (h >= 18 && h < 19) n = 1;  // clean-down
  if (S->extra_t > 0) n = std::max(n, 2);
  return n;
}
inline int want_servers(float h) {
  if (h < 5.75f || h >= 18.5f) return 0;
  return ((h >= 7 && h < 9.5f) || (h >= 11.5f && h < 13)) ? 3 : 2;
}
inline bool shop_open(float h) { return h >= 6.5f && h < 18; }
inline bool shop_lit(float h) { return h >= 5.6f && h < 18.6f; }
inline bool kitchen_lit(float h) { return want_bakers(h) > 0 || S->extra_t > 0; }

// ---- palette and little sprites
inline uint16_t piece_col(const Tray &t) {
  static const uint16_t done[NPROD] = {rgb(206, 140, 58), rgb(168, 98, 44), rgb(228, 164, 62), rgb(198, 128, 58)};
  uint16_t raw = rgb(236, 224, 190);
  if (t.loc == L_BENCH || t.loc == L_PROOF) return raw;
  if (t.loc == L_DECK) return mix(raw, done[t.prod], std::min(1.0f, t.t / (float) BAKE_T[t.prod]));
  if (t.loc == L_HELD && t.t == 0) return raw;
  return done[t.prod];
}
inline void draw_tray(int x, int y, const Tray &t, bool tall) {  // x left, y = tray line; 11 px wide
  rect(x, y, 11, 1, rgb(120, 124, 130));
  uint16_t c = piece_col(t);
  bool big = tall || t.loc != L_PROOF || t.t > PROOF_T / 2;
  for (int i = 0; i < t.n && i < PER_TRAY; i++) {
    int px0 = x + 1 + i * 3;
    if (t.prod == BAG) rect(px0 - 1 + (i > 0), y - 1, 2, 1, c), put(px0 + 1, y - 1, c);
    else put(px0, y - 1, c), put(px0 + 1, y - 1, c);
    if (big) put(px0, y - 2, mix(c, rgb(255, 255, 255), 0.15f)), put(px0 + 1, y - 2, c);
  }
}
inline void person(int x, int fy, const Look &L, int dir, bool moving, int ph) {
  int legs = L.kid ? 2 : 3, torso = L.kid ? 3 : 4;
  int stride = moving && ((ph >> 2) & 1);
  for (int r = 0; r < legs; r++) {
    int y = fy - r;
    put(x - 1 + (stride && r == 0 ? 1 : 0), y, L.legs);
    put(x + 1 - (stride && r == 0 && dir < 0 ? 0 : 0), y, L.legs);
  }
  int ty = fy - legs;
  for (int r = 0; r < torso; r++) rect(x - 1, ty - r, 3, 1, L.top);
  int hy = ty - torso;
  rect(x - 1, hy - 1, 3, 2, L.skin);
  put(x - dir, hy - 1, L.hair);  // back of the head
  rect(x - 1, hy - 2, 3, 1, L.hat ? L.hat : L.hair);
  if (L.hat == rgb(248, 248, 244)) rect(x - 1, hy - 4, 3, 2, L.hat);  // a baker's toque
}
inline Look baker_look() {
  static const uint16_t skins[5] = {rgb(240, 200, 170), rgb(210, 160, 120), rgb(170, 120, 80), rgb(120, 80, 50), rgb(250, 214, 186)};
  Look l;
  l.skin = skins[rnd() % 5], l.hair = rgb(60, 40, 30), l.top = rgb(244, 244, 240), l.legs = rgb(80, 84, 96);
  l.hat = rgb(248, 248, 244), l.kid = 0;
  return l;
}
inline Look shop_look(int i) {
  static const uint16_t aprons[3] = {rgb(150, 40, 50), rgb(40, 110, 80), rgb(60, 70, 140)};
  Look l = baker_look();
  l.top = aprons[i % 3], l.hat = 0;
  static const uint16_t hairs[4] = {rgb(40, 28, 20), rgb(120, 70, 30), rgb(210, 180, 110), rgb(20, 20, 24)};
  l.hair = hairs[rnd() % 4];
  return l;
}
inline Look random_look() {
  static const uint16_t skins[5] = {rgb(240, 200, 170), rgb(210, 160, 120), rgb(170, 120, 80), rgb(120, 80, 50), rgb(250, 214, 186)};
  static const uint16_t tops[12] = {rgb(200, 50, 50),  rgb(40, 90, 170),  rgb(60, 140, 80),  rgb(230, 180, 40),
                                    rgb(150, 70, 150), rgb(30, 30, 34),   rgb(230, 230, 226), rgb(200, 110, 60),
                                    rgb(90, 160, 190), rgb(120, 90, 60),  rgb(240, 130, 160), rgb(110, 116, 126)};
  static const uint16_t hairs[6] = {rgb(30, 22, 16), rgb(90, 56, 30), rgb(210, 176, 100), rgb(160, 160, 160), rgb(20, 20, 20), rgb(160, 70, 30)};
  static const uint16_t legs[5] = {rgb(40, 50, 90), rgb(30, 30, 34), rgb(110, 90, 70), rgb(70, 76, 86), rgb(60, 80, 120)};
  Look l;
  l.skin = skins[rnd() % 5], l.top = tops[rnd() % 12], l.hair = hairs[rnd() % 6], l.legs = legs[rnd() % 5];
  l.hat = rnd() % 7 == 0 ? tops[rnd() % 12] : 0, l.kid = rnd() % 9 == 0;
  return l;
}

// ---- geometry
static const int LIFT_X0 = 4, LIFT_X1 = 14;
static const int COOL_X = 17, OVEN_X = 30, PROOF_X = 64, BENCH_X0 = 89, BENCH_X1 = 122, MIX_X = 124;
static const int ST_LIFT = 17, ST_COOL = 22, ST_OVEN = 46, ST_BENCH_TRAY = 96, ST_SHAPE[2] = {104, 113}, ST_DOUGH = 121,
                 ST_MIX = 133, ST_SACK = 146, ST_DOOR = 166;
inline int proof_x(int s) { return PROOF_X + (s / 6) * 12; }
inline int proof_y(int s) { return 26 + (s % 6) * 8; }
inline int cool_y(int s) { return 26 + s * 8; }
inline int deck_y(int d) { return 24 + d * 14; }
inline int down_y(int s) { return 92 + s * 4; }
static const int SHELF_Y[NPROD] = {101, 113, 125, 125};
inline int shelf_x(int p, int k) {
  if (p == BAG || p == LOAF) return 33 + k * 6;
  return (p == CROI ? 33 : 75) + k * 6;
}
static const int TILL_X[2] = {54, 90}, QX0 = 118, QDX = 7;

// ---- background, rebuilt only when the light changes
inline uint16_t shade(uint16_t c, int mode) {  // 0 lit, 1 lights off by day, 2 lights off at night
  if (mode == 1) return mix(mix(c, rgb(150, 150, 160), 0.3f), rgb(0, 0, 0), 0.22f);
  if (mode == 2) return mix(c, rgb(26, 30, 54), 0.74f);
  return c;
}
inline void build_bg(int sky, int kmode, int smode) {
  const bool klit = true, slit = true;  // drawn lit, then shaded below
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint16_t c;
      if (y < 12) {  // sky over the roof
        static const uint16_t top[4] = {rgb(14, 18, 40), rgb(70, 60, 110), rgb(110, 170, 220), rgb(200, 120, 90)};
        static const uint16_t low[4] = {rgb(30, 34, 64), rgb(230, 140, 100), rgb(170, 210, 236), rgb(240, 170, 110)};
        c = mix(top[sky], low[sky], y / 12.0f);
        if (sky == 0 && (x * 37 + y * 101) % 97 == 0) c = rgb(220, 220, 240);
      } else if (y < 16) {
        c = (y == 12) ? rgb(120, 70, 50) : rgb(150, 86, 60);  // cornice
        if (y == 15) c = rgb(90, 52, 40);
      } else if (y <= FY1) {  // kitchen wall: white tiles
        bool grout = (x % 6 == 0) || (y % 5 == 0);
        c = klit ? (grout ? rgb(196, 192, 182) : rgb(226, 222, 210)) : (grout ? rgb(46, 50, 66) : rgb(56, 60, 78));
        if (y > 66) c = klit ? rgb(150, 140, 128) : rgb(40, 42, 56);  // skirting
      } else if (y < 82) {  // floor slab
        c = (y == 77) ? rgb(110, 80, 56) : rgb(70, 54, 44);
      } else if (y <= 128) {  // shop wall
        c = slit ? rgb(232, 210, 170) : rgb(52, 50, 68);
        if (y > 116 && slit) c = rgb(196, 150, 110);
        if (y > 116 && !slit) c = rgb(44, 40, 56);
      } else if (y < 150) {  // shop floor, black and white tiles
        bool chk = ((x / 4) + (y / 3)) % 2;
        c = slit ? (chk ? rgb(230, 226, 216) : rgb(60, 60, 66)) : (chk ? rgb(70, 72, 90) : rgb(30, 30, 40));
        if (y < 142) c = slit ? rgb(176, 160, 140) : rgb(48, 46, 58);
      } else if (y < 152) c = rgb(150, 150, 146);  // kerb
      else c = (x % 10 == 0 || y == 155) ? rgb(116, 116, 114) : rgb(132, 132, 128);  // pavement
      bg[y * W + x] = c;
    }
  // kitchen window over the bench
  for (int y = 20; y < 44; y++)
    for (int x = 92; x < 120; x++) {
      static const uint16_t sk[4] = {rgb(20, 26, 54), rgb(200, 130, 110), rgb(140, 196, 232), rgb(236, 150, 100)};
      uint16_t c = mix(sk[sky], rgb(255, 255, 255), (44 - y) / 80.0f);
      if (sky == 0 && (x * 13 + y * 7) % 41 == 0) c = rgb(230, 230, 250);
      if (x == 92 || x == 119 || y == 20 || y == 43 || x == 105 || y == 31) c = rgb(120, 96, 70);
      bg[y * W + x] = c;
    }
  // sign on the parapet
  {
    const char *t = "BAKERY";
    int x0 = 62;
    for (int i = 0; t[i]; i++) {
      const uint8_t *g = glyph(t[i]);
      for (int r = 0; r < 7; r++)
        for (int k = 0; k < 5; k++)
          if (g[r] & (16 >> k)) {
            int yy = 3 + r, xx = x0 + i * 6 + k;
            bg[yy * W + xx] = (sky == 0 || sky == 1) ? rgb(255, 210, 120) : rgb(120, 60, 40);
          }
    }
  }
  auto R = [](int x, int y, int w, int hh, uint16_t c) {
    for (int j = y; j < y + hh; j++)
      for (int i = x; i < x + w; i++)
        if (i >= 0 && j >= 0 && i < W && j < H) bg[j * W + i] = c;
  };
  uint16_t steel = klit ? rgb(176, 180, 186) : rgb(80, 84, 98), dsteel = klit ? rgb(120, 124, 132) : rgb(58, 60, 74);
  uint16_t wood = klit ? rgb(176, 130, 80) : rgb(70, 56, 52);
  // lift shaft, through both floors
  R(LIFT_X0 - 1, 16, LIFT_X1 - LIFT_X0 + 3, 128, rgb(64, 60, 58));
  R(LIFT_X0, 16, LIFT_X1 - LIFT_X0 + 1, 128, klit || slit ? rgb(92, 86, 80) : rgb(44, 42, 50));
  for (int y = 18; y < 142; y += 6) R(LIFT_X0, y, LIFT_X1 - LIFT_X0 + 1, 1, rgb(70, 66, 62));
  R(LIFT_X0 - 1, 77, LIFT_X1 - LIFT_X0 + 3, 5, rgb(70, 54, 44));
  // cooling rack
  R(COOL_X, 22, 1, 55, dsteel), R(COOL_X + 10, 22, 1, 55, dsteel);
  for (int s = 0; s < 6; s++) R(COOL_X, cool_y(s) + 1, 11, 1, dsteel);
  // deck oven
  R(OVEN_X, 18, 32, 4, dsteel), R(OVEN_X + 20, 12, 4, 6, rgb(90, 90, 96));  // hood and flue
  for (int d = 0; d < 3; d++) {
    int y = deck_y(d);
    R(OVEN_X, y, 32, 13, steel);
    R(OVEN_X, y + 12, 32, 1, dsteel);
    R(OVEN_X + 2, y + 2, 28, 9, dsteel);  // door frame
    R(OVEN_X + 3, y + 3, 26, 7, klit ? rgb(150, 154, 160) : rgb(70, 72, 86));
    R(OVEN_X + 9, y + 5, 14, 3, rgb(40, 30, 28));  // window
    put(OVEN_X + 15, y + 1, rgb(50, 50, 56)), put(OVEN_X + 16, y + 1, rgb(50, 50, 56));  // handle
  }
  R(OVEN_X + 1, 66, 30, 10, dsteel);
  R(OVEN_X + 2, 76, 2, 1, rgb(30, 30, 30)), R(OVEN_X + 28, 76, 2, 1, rgb(30, 30, 30));
  for (int i = 0; i < 3; i++) R(OVEN_X + 6 + i * 6, 69, 3, 2, rgb(70, 220, 90));  // dials
  // proof racks
  for (int r = 0; r < 2; r++) {
    int x = PROOF_X + r * 12;
    R(x, 20, 1, 55, dsteel), R(x + 10, 20, 1, 55, dsteel);
    for (int s = 0; s < 6; s++) R(x, proof_y(r * 6 + s) + 1, 11, 1, dsteel);
    put(x, 76, rgb(30, 30, 30)), put(x + 10, 76, rgb(30, 30, 30));
  }
  // bench
  R(BENCH_X0, 60, BENCH_X1 - BENCH_X0 + 1, 3, wood);
  R(BENCH_X0, 63, BENCH_X1 - BENCH_X0 + 1, 1, klit ? rgb(130, 90, 56) : rgb(50, 40, 40));
  R(BENCH_X0 + 1, 64, 2, 13, dsteel), R(BENCH_X1 - 2, 64, 2, 13, dsteel);
  R(BENCH_X0 + 3, 71, BENCH_X1 - BENCH_X0 - 5, 1, dsteel);
  for (int k = 0; k < 3; k++) R(BENCH_X0 + 6 + k * 9, 68, 6, 3, klit ? rgb(230, 222, 200) : rgb(80, 80, 90));  // flour tubs
  // mixer
  R(MIX_X + 2, 66, 14, 11, steel), R(MIX_X + 12, 34, 4, 32, steel), R(MIX_X + 5, 34, 11, 4, steel);
  R(MIX_X + 1, 48, 12, 1, dsteel);
  R(MIX_X + 7, 38, 1, 10, dsteel);  // the hook
  R(MIX_X + 14, 60, 1, 1, rgb(220, 60, 40));
  // flour sacks
  for (int k = 0; k < 5; k++) {
    int x = 141 + (k % 3) * 4 - (k >= 3 ? -2 : 0), y = 70 - (k / 3) * 6;
    R(x, y, 5, 6, klit ? rgb(232, 224, 200) : rgb(90, 90, 100));
    R(x + 1, y + 2, 3, 1, klit ? rgb(170, 60, 50) : rgb(70, 50, 60));
  }
  R(153, 50, 7, 27, klit ? rgb(120, 86, 60) : rgb(56, 46, 50));  // back door
  // shop: shelves, tray rack, counter, door, sign
  uint16_t swood = slit ? rgb(150, 100, 60) : rgb(62, 52, 58);
  R(30, 90, 86, 2, swood);
  for (int p = 0; p < 3; p++) R(30, SHELF_Y[p] + 1, 86, 2, swood);
  R(30, 90, 2, 38, swood), R(114, 90, 2, 38, swood), R(72, SHELF_Y[2] - 9, 1, 10, swood);
  R(COOL_X, 88, 1, 52, rgb(100, 104, 112)), R(COOL_X + 10, 88, 1, 52, rgb(100, 104, 112));
  for (int s = 0; s < MAXT; s++) R(COOL_X, down_y(s) + 1, 11, 1, rgb(100, 104, 112));
  R(0, 116, 4, 34, slit ? rgb(120, 80, 50) : rgb(50, 40, 44));    // way out
  R(154, 116, 6, 34, slit ? rgb(120, 80, 50) : rgb(50, 40, 44));  // way in
  R(155, 120, 4, 10, rgb(170, 200, 220));
  // counter
  R(36, 135, 78, 2, rgb(110, 70, 40));
  R(37, 137, 76, 6, rgb(186, 136, 84));
  for (int x = 40; x < 112; x += 8) R(x, 138, 6, 4, rgb(170, 120, 72));
  for (int t = 0; t < 2; t++) R(TILL_X[t] - 3, 129, 7, 6, rgb(60, 60, 66)), R(TILL_X[t] - 2, 130, 5, 2, rgb(120, 200, 140));
  // lights off: shade each floor (not the window or the street)
  for (int y = 16; y < 150; y++)
    for (int x = 0; x < W; x++) {
      int m = y <= FY1 ? kmode : (y >= 82 ? smode : 0);
      if (!m || (x >= 92 && x < 120 && y >= 20 && y < 44)) continue;
      bg[y * W + x] = shade(bg[y * W + x], m);
    }
  // lamps
  int lamps[3][3] = {{46, 16, kmode == 0}, {108, 16, kmode == 0}, {72, 82, smode == 0}};
  for (auto &l : lamps) {
    R(l[0], l[1], 1, 4, rgb(40, 40, 40)), R(l[0] - 2, l[1] + 4, 5, 2, rgb(50, 50, 54));
    if (!l[2]) continue;
    R(l[0] - 1, l[1] + 6, 3, 1, rgb(255, 230, 160));
    for (int y = l[1] + 7; y < l[1] + 50 && y < H; y++)
      for (int x = l[0] - 18; x <= l[0] + 18; x++) {
        if (x < 0 || x >= W) continue;
        float d = fabsf((float) (x - l[0])) / (1.0f + (y - l[1]) * 0.6f);
        if (d > 1) continue;
        uint16_t &p = bg[y * W + x];
        p = mix(p, rgb(255, 236, 190), 0.10f * (1 - d));
      }
  }
  // street lamp at night
  if (sky == 0 || sky == 1) {
    for (int y = 152; y < H; y++)
      for (int x = 120; x < 160; x++) {
        float d = fabsf((float) (x - 140)) / 20.0f;
        if (d < 1) bg[y * W + x] = mix(bg[y * W + x], rgb(255, 210, 140), 0.3f * (1 - d));
      }
  }
}

inline int sky_bucket() {
  float r, s, h = hours();
  sun_times(r, s);
  if (h < r - 0.6f || h > s + 0.6f) return 0;
  if (h < r + 0.5f) return 1;
  if (h > s - 0.6f) return 3;
  return 2;
}

// ---- trays
inline int new_tray(int prod, int loc, int slot) {
  for (int i = 0; i < MAXT; i++)
    if (S->tray[i].loc == L_NONE) {
      S->tray[i] = {(uint8_t) prod, 0, (uint8_t) loc, (uint8_t) slot, 0, 0};
      return i;
    }
  return -1;
}
inline int trays_used() {
  int n = 0;
  for (auto &t : S->tray) n += t.loc != L_NONE;
  return n;
}
inline int free_slot(int loc, int n) {
  for (int s = 0; s < n; s++) {
    bool used = false;
    for (auto &t : S->tray)
      if (t.loc == loc && t.slot == s) used = true;
    if (loc == L_DECK && S->deck_open[s] > 0) used = true;
    for (auto &b : S->bk)  // reserved by someone carrying a tray there
      if (b.on && (b.carry == 3 || b.job == B_LOAD) && b.a == loc && b.b == s) used = true;
    if (!used) return s;
  }
  return -1;
}
inline int tray_at(int loc, int slot) {
  for (int i = 0; i < MAXT; i++)
    if (S->tray[i].loc == loc && S->tray[i].slot == slot) return i;
  return -1;
}

// What to bake next: whichever product is furthest short of its shelf.
inline int pick_product() {
  float best = 1e9f;
  int bp = rnd() % NPROD;
  for (int p = 0; p < NPROD; p++) {
    int have = S->stock[p];
    for (auto &t : S->tray)
      if (t.loc != L_NONE && t.prod == p) have += PER_TRAY * UNIT;
    if (S->mixer_t >= 0 && S->mixer_prod == p) have += S->mixer_trays * PER_TRAY * UNIT;
    float f = have / (float) capu(p) + frand() * 0.3f;
    if (f < best) best = f, bp = p;
  }
  return bp;
}
inline bool should_mix() {
  float h = hours();
  int on = 0;
  for (auto &b : S->bk) on += b.on && b.job != B_LEAVE;
  if (!on || want_bakers(h) == 0) return false;
  if ((h >= 9 && h < 12) || (h >= 15 && h < 22.5f)) return false;  // the crews wind down before they go
  int ntr = (h >= 12 && h < 16) ? 2 : 3;
  if (trays_used() + ntr > MAXT - 1) return false;
  if (S->mixer_t >= 0 || S->bench_dough > 0) return false;
  if (h >= 22 || h < 4.5f) return true;  // the van takes these
  int units = trays_used() * PER_TRAY * UNIT, full = 0;
  for (int p = 0; p < NPROD; p++) units += S->stock[p], full += capu(p);
  return units < (h >= 12 ? full / 2 : full + 4 * PER_TRAY * UNIT);
}

// ---- kitchen
inline void go(Worker &w, float tx) { w.tx = tx; }
inline bool arrived(Worker &w, float sp) {
  float d = w.tx - w.x;
  if (fabsf(d) <= sp) {
    w.x = w.tx;
    return true;
  }
  w.dir = d > 0 ? 1 : 255;
  w.x += d > 0 ? sp : -sp;
  return false;
}
inline int sdir(const Worker &w) { return w.dir == 1 ? 1 : -1; }

inline void baker_pick(Worker &b) {
  float h = hours();
  // 1. take baked trays out
  for (int d = 0; d < 3; d++) {
    int i = tray_at(L_DECK, d);
    if (i >= 0 && !S->tray[i].claimed && S->tray[i].t >= BAKE_T[S->tray[i].prod] && free_slot(L_COOL, 6) >= 0) {
      S->tray[i].claimed = 1, b.job = B_UNLOAD, b.tray = i, b.step = 0, go(b, ST_OVEN);
      return;
    }
  }
  // 2. cooled trays to the lift
  if (S->lift_state == 0 && S->lift_tray < 0) {
    bool someone = false;
    for (auto &o : S->bk) someone |= o.on && o.job == B_TOLIFT;
    if (!someone)
      for (int s = 0; s < 6; s++) {
        int i = tray_at(L_COOL, s);
        if (i >= 0 && !S->tray[i].claimed && S->tray[i].t >= COOL_T) {
          S->tray[i].claimed = 1, b.job = B_TOLIFT, b.tray = i, b.step = 0, go(b, ST_COOL);
          return;
        }
      }
  }
  // 3. proofed trays into a free deck
  int deck = free_slot(L_DECK, 3);
  if (deck >= 0) {
    int best = -1;
    for (int i = 0; i < MAXT; i++) {
      Tray &t = S->tray[i];
      if (t.loc == L_PROOF && !t.claimed && t.t >= PROOF_T && (best < 0 || t.t > S->tray[best].t)) best = i;
    }
    if (best >= 0) {
      S->tray[best].claimed = 1, b.job = B_LOAD, b.tray = best, b.a = L_DECK, b.b = deck, b.step = 0;
      go(b, proof_x(S->tray[best].slot) + 5);
      return;
    }
  }
  // 4. full bench tray to the proof rack
  if (S->bench_tray >= 0) {
    Tray &t = S->tray[S->bench_tray];
    bool done = t.n >= PER_TRAY || (S->bench_dough == 0 && t.n > 0 && S->shape_claim[0] < 0 && S->shape_claim[1] < 0);
    if (done && !t.claimed) {
      int s = free_slot(L_PROOF, 12);
      if (s >= 0) {
        t.claimed = 1, b.job = B_TOPROOF, b.tray = S->bench_tray, b.step = 0, go(b, ST_BENCH_TRAY);
        return;
      }
    }
  }
  // 5. shape
  if (S->bench_dough > 0)
    for (int k = 0; k < 2; k++)
      if (S->shape_claim[k] < 0) {
        S->shape_claim[k] = (int) (&b - S->bk), b.job = B_SHAPE, b.a = k, b.step = 0, b.t = 0, go(b, ST_SHAPE[k]);
        return;
      }
  // 6. dough out of the mixer
  if (S->mixer_t >= MIX_T && S->bench_dough == 0 && S->mixer_claim < 0) {
    S->mixer_claim = (int) (&b - S->bk), b.job = B_DOUGH, b.step = 0, go(b, ST_MIX - 4);
    return;
  }
  // 7. flour to the mixer
  if (S->mixer_t < 0 && S->mixer_claim < 0 && (S->mixer_flour > 0 || should_mix())) {
    if (S->mixer_flour == 0) S->mixer_prod = pick_product(), S->mixer_trays = (h >= 12 && h < 16) ? 1 + rnd() % 2 : 3;  // smaller batches in the afternoon
    S->mixer_claim = (int) (&b - S->bk), b.job = B_SACK, b.step = 0, go(b, ST_SACK);
    return;
  }
  // nothing pressing: wipe the bench or stand about
  b.job = B_WIPE, b.t = 100 + rnd() % 300, go(b, frange(BENCH_X0 + 4, BENCH_X1 - 4));
  if (rnd() % 3 == 0) go(b, frange(ST_COOL, ST_SACK));
}

inline void baker_step(Worker &b) {
  const float sp = 0.45f;
  bool at = arrived(b, sp);
  int self = (int) (&b - S->bk);
  switch (b.job) {
    case B_IDLE: baker_pick(b); break;
    case B_WIPE:
      if (at && --b.t <= 0) b.job = B_IDLE;
      break;
    case B_LEAVE:
      if (at) b.on = 0, b.job = B_OFF;
      break;
    case B_SACK:
      if (!at) break;
      if (b.step == 0) b.carry = 1, b.step = 1, go(b, ST_MIX), b.t = 20;
      else if (--b.t <= 0) {
        b.carry = 0, S->mixer_flour++, S->mixer_claim = -1, b.job = B_IDLE;
        if (S->mixer_flour >= 2) S->mixer_flour = 0, S->mixer_t = 0;  // two sacks: start mixing
      }
      break;
    case B_DOUGH:
      if (!at) break;
      if (b.step == 0) b.t = 40, b.step = 1;
      else if (b.step == 1 && --b.t <= 0) b.carry = 2, b.step = 2, go(b, ST_DOUGH), S->mixer_t = -1;
      else if (b.step == 2) {
        b.carry = 0, S->bench_dough = S->mixer_trays * PER_TRAY, S->bench_prod = S->mixer_prod;
        S->mixer_claim = -1, b.job = B_IDLE;
      }
      break;
    case B_SHAPE:
      if (!at) break;
      if (S->bench_dough <= 0) {
        S->shape_claim[b.a] = -1, b.job = B_IDLE;
        break;
      }
      if (S->bench_tray < 0) S->bench_tray = new_tray(S->bench_prod, L_BENCH, 0);
      if (S->bench_tray < 0 || S->tray[S->bench_tray].n >= PER_TRAY || S->tray[S->bench_tray].claimed) {
        if (S->bench_tray >= 0 && S->tray[S->bench_tray].n >= PER_TRAY) S->shape_claim[b.a] = -1, b.job = B_IDLE;
        break;
      }
      b.dir = 255;
      if (++b.t >= 200) {
        b.t = 0, S->bench_dough--, S->tray[S->bench_tray].n++;
        if (S->bench_dough <= 0 || S->tray[S->bench_tray].n >= PER_TRAY) S->shape_claim[b.a] = -1, b.job = B_IDLE;
      }
      break;
    case B_TOPROOF:
      if (!at) break;
      if (b.step == 0) {
        int s = free_slot(L_PROOF, 12);
        if (s < 0) break;
        Tray &t = S->tray[b.tray];
        t.loc = L_HELD, t.t = 0, b.carry = 3, b.a = L_PROOF, b.b = s, b.step = 1, go(b, proof_x(s) + 5);
        if (S->bench_tray == b.tray) S->bench_tray = -1;
      } else {
        Tray &t = S->tray[b.tray];
        t.loc = L_PROOF, t.slot = b.b, t.t = 0, t.claimed = 0, b.carry = 0, b.job = B_IDLE;
      }
      break;
    case B_LOAD:
      if (!at) break;
      if (b.step == 0) {
        Tray &t = S->tray[b.tray];
        t.loc = L_HELD, t.t = 0, b.carry = 3, b.step = 1, go(b, ST_OVEN);
      } else if (b.step == 1) {
        S->deck_open[b.b] = 40, b.t = 30, b.step = 2;
      } else if (b.step == 2) {
        S->deck_open[b.b] = 40;
        if (--b.t <= 0) {
          Tray &t = S->tray[b.tray];
          t.loc = L_DECK, t.slot = b.b, t.t = 0, t.claimed = 0, b.carry = 0, b.job = B_IDLE;
          for (auto &p : S->puff)
            if (p.t <= 0) {
              p = {(float) OVEN_X + 16, (float) deck_y(b.b), 60};
              break;
            }
        }
      }
      break;
    case B_UNLOAD: {
      if (!at) break;
      Tray &t = S->tray[b.tray];
      if (b.step == 0) S->deck_open[t.slot] = 40, b.t = 30, b.step = 1;
      else if (b.step == 1) {
        S->deck_open[t.slot] = 40;
        if (--b.t <= 0) {
          int s = free_slot(L_COOL, 6);
          if (s < 0) break;
          t.loc = L_HELD, t.t = 1, b.carry = 3, b.a = L_COOL, b.b = s, b.step = 2, go(b, ST_COOL);
        }
      } else {
        t.loc = L_COOL, t.slot = b.b, t.t = 0, t.claimed = 0, b.carry = 0, b.job = B_IDLE;
      }
      break;
    }
    case B_TOLIFT: {
      if (!at) break;
      Tray &t = S->tray[b.tray];
      if (b.step == 0) t.loc = L_HELD, t.t = 1, b.carry = 3, b.a = L_LIFT, b.b = 0, b.step = 1, go(b, ST_LIFT);
      else if (S->lift_state == 0 && S->lift_tray < 0) {
        t.loc = L_LIFT, t.slot = 0, t.claimed = 0, S->lift_tray = b.tray, S->lift_t = 40;
        b.carry = 0, b.job = B_IDLE;
      }
      break;
    }
  }
  (void) self;
}

// ---- shop
inline int spr(int p) { return (S->stock[p] + UNIT - 1) / UNIT; }
inline int item_wanted(Cust &c) {  // what this customer takes next, or -1 if nothing is left
  if (S->stock[c.pref] > 0) return c.pref;
  for (int k = 0; k < NPROD; k++)
    if (S->stock[(c.pref + k) % NPROD] > 0) return (c.pref + k) % NPROD;
  return -1;
}

inline void server_step(Worker &s, int i) {
  const float sp = 0.5f;
  bool at = arrived(s, sp);
  float h = hours();
  switch (s.job) {
    case S_LEAVE:
      if (at) s.on = 0, s.job = S_OFF;
      return;
    case S_IDLE: {
      int ci = i < 2 ? S->till_cust[i] : -1;
      if (ci >= 0 && S->cu[ci].state == C_WAIT) {
        int p = item_wanted(S->cu[ci]);
        if (p < 0) {  // nothing (more) left: pay for what they have, or go without
          Cust &c = S->cu[ci];
          if (c.got > 0) c.state = C_PAY, c.t = 50;
          else c.state = C_LEAVE, c.tx = -8;
          S->till_cust[i] = -1;
          return;
        }
        s.job = S_FETCH, s.a = p, s.b = ci, go(s, shelf_x(p, std::max(0, spr(p) - 1)) + 2);
        return;
      }
      int total = 0;
      for (int p = 0; p < NPROD; p++) total += S->stock[p];
      bool may_stock = i == 2 || ci < 0 || total < 6 * UNIT;
      if (may_stock) {
        for (int k = 0; k < MAXT; k++) {
          Tray &t = S->tray[k];
          if (t.loc == L_DOWN && !t.claimed && S->stock[t.prod] + t.n * UNIT <= capu(t.prod)) {
            t.claimed = 1, s.job = S_STOCK, s.tray = k, s.step = 0, go(s, ST_COOL);
            return;
          }
        }
      }
      if (h >= 18 && h < 18.5f && total > 0 && i == 0) {  // closing: box up what's left
        s.job = S_CLEAR, s.t = 0;
        for (int p = 0; p < NPROD; p++)
          if (S->stock[p] > 0) go(s, shelf_x(p, spr(p) - 1) + 2);
        return;
      }
      go(s, i < 2 ? TILL_X[i] : 30 + 20 * (frame_no / 700 % 4));
      return;
    }
    case S_FETCH:
      if (!at) return;
      if (S->stock[s.a] <= 0) {
        s.job = S_IDLE;
        return;
      }
      S->stock[s.a]--, s.carry = 4 + s.a, s.job = S_GIVE, go(s, TILL_X[i]);
      return;
    case S_GIVE: {
      if (!at) return;
      Cust &c = S->cu[s.b];
      s.carry = 0;
      c.got++, c.bag = 1, S->sales++;
      if (c.got >= c.want || item_wanted(c) < 0) c.state = C_PAY, c.t = 50, S->till_cust[i] = -1;
      s.job = S_IDLE;
      return;
    }
    case S_STOCK: {
      if (!at) return;
      Tray &t = S->tray[s.tray];
      if (s.step == 0) {
        t.loc = L_HELD, s.carry = 3, s.step = 1, go(s, shelf_x(t.prod, std::min(CAP[t.prod] - 1, spr(t.prod))) + 2);
        s.t = 0;
      } else if (++s.t > 25) {
        s.t = 0;
        if (t.n > 0 && S->stock[t.prod] < capu(t.prod)) t.n--, S->stock[t.prod] = std::min(capu(t.prod), S->stock[t.prod] + UNIT);
        else {
          t.loc = L_NONE, s.carry = 0, s.job = S_IDLE;
          return;
        }
        go(s, shelf_x(t.prod, std::min(CAP[t.prod] - 1, spr(t.prod))) + 2);
      }
      return;
    }
    case S_CLEAR:
      if (!at) return;
      if (++s.t > 20) {
        s.t = 0;
        int p = -1;
        for (int q = 0; q < NPROD; q++)
          if (S->stock[q] > 0) p = q;
        if (p < 0) {
          s.job = S_IDLE;
          return;
        }
        S->stock[p] = std::max(0, S->stock[p] - UNIT), s.carry = 8;
        go(s, shelf_x(p, std::max(0, spr(p) - 1)) + 2);
      }
      return;
  }
}

inline void customers_step() {
  float h = hours();
  if (shop_open(h)) {
    float rate;  // people per second, arriving in ones and little bunches
    if (h < 7) rate = 0.02f;
    else if (h < 9.5f) rate = 0.035f;
    else if (h < 11.5f) rate = 0.02f;
    else if (h < 13.5f) rate = 0.03f;
    else if (h < 16) rate = 0.012f;
    else rate = 0.018f;
    S->spawn_acc += rate / 20.0f / 1.6f;
    if (S->spawn_acc > 1) S->spawn_acc -= 1 + frand() * 0.5f, S->pending += rnd() % 10 < 7 ? 1 : 2 + rnd() % 3;
  }
  if (S->pending > 0 && frame_no % 24 == 0) {
    int spot = -1;
    for (int k = 0; k < 6; k++)
      if (S->queue[k] < 0) {
        spot = k;
        break;
      }
    S->pending--;
    if (spot >= 0)
      for (int i = 0; i < NCU; i++)
        if (S->cu[i].state == C_NONE) {
          Cust &c = S->cu[i];
          c = {};
          c.state = C_ENTER, c.x = 166, c.spot = spot, c.tx = QX0 + spot * QDX, c.look = random_look();
          c.want = 1 + (rnd() % 4 == 0), c.pref = rnd() % NPROD;
          if (rnd() % 3 == 0) c.pref = BAG;
          S->queue[spot] = i;
          break;
        }
  }
  // the front of the queue goes to a free till with someone behind it
  if (S->queue[0] >= 0 && S->cu[S->queue[0]].state == C_QUEUE && S->cu[S->queue[0]].x <= QX0 + 0.5f)
    for (int t = 0; t < 2; t++)
      if (S->till_cust[t] < 0 && S->sv[t].on && S->sv[t].job != S_LEAVE) {
        Cust &c = S->cu[S->queue[0]];
        c.state = C_TILL, c.till = t, c.tx = TILL_X[t];
        S->till_cust[t] = S->queue[0];
        for (int k = 0; k < 5; k++) S->queue[k] = S->queue[k + 1];
        S->queue[5] = -1;
        for (int k = 0; k < 6; k++)
          if (S->queue[k] >= 0) S->cu[S->queue[k]].spot = k, S->cu[S->queue[k]].tx = QX0 + k * QDX;
        break;
      }
  for (int i = 0; i < NCU; i++) {
    Cust &c = S->cu[i];
    if (c.state == C_NONE) continue;
    float d = c.tx - c.x, sp = c.look.kid ? 0.5f : 0.42f;
    bool at = fabsf(d) <= sp;
    if (at) c.x = c.tx;
    else c.x += d > 0 ? sp : -sp;
    switch (c.state) {
      case C_ENTER:
        if (at) c.state = C_QUEUE;
        break;
      case C_QUEUE:
        if (++c.wait > 9000 || !shop_open(h - 0.1f)) {  // tired of waiting, or closing
          for (int k = 0; k < 6; k++)
            if (S->queue[k] == i) {
              for (int j = k; j < 5; j++) S->queue[j] = S->queue[j + 1];
              S->queue[5] = -1;
            }
          for (int k = 0; k < 6; k++)
            if (S->queue[k] >= 0) S->cu[S->queue[k]].spot = k, S->cu[S->queue[k]].tx = QX0 + k * QDX;
          c.state = C_LEAVE, c.tx = 166;
        }
        break;
      case C_TILL:
        if (at) c.state = C_WAIT, c.t = 0;
        break;
      case C_WAIT:
        if (++c.t > 2400 || !S->sv[c.till].on) {  // nobody serving: give up
          if (S->till_cust[c.till] == i) S->till_cust[c.till] = -1;
          c.state = C_LEAVE, c.tx = -8;
        }
        break;
      case C_PAY:
        if (--c.t <= 0) c.state = C_LEAVE, c.tx = -8;
        break;
      case C_LEAVE:
        if (at) c.state = C_NONE;
        break;
    }
  }
}

// ---- staff coming and going
inline void staff() {
  float h = hours();
  int wb = want_bakers(h), nb = 0;
  for (auto &b : S->bk) nb += b.on && b.job != B_LEAVE;
  if (nb < wb)
    for (auto &b : S->bk)
      if (!b.on) {
        b = {};
        b.on = 1, b.x = ST_DOOR, b.tx = ST_DOOR - 10, b.job = B_IDLE, b.look = baker_look(), b.dir = 255, b.tray = -1;
        break;
      }
  bool busy = S->mixer_t >= 0 || S->mixer_flour > 0 || S->bench_dough > 0;
  for (auto &t : S->tray) busy |= t.loc == L_BENCH || t.loc == L_PROOF || t.loc == L_DECK || t.loc == L_COOL || t.loc == L_LIFT;
  if (nb > wb && !(busy && nb <= std::max(1, wb)))
    for (auto &b : S->bk)
      if (b.on && b.carry == 0 && (b.job == B_IDLE || b.job == B_WIPE)) {
        b.job = B_LEAVE, go(b, ST_DOOR);
        break;
      }
  int ws = want_servers(h);
  for (int i = 0; i < NSV; i++) {
    Worker &s = S->sv[i];
    bool want = i < ws;
    if (want && !s.on) {
      s = {};
      s.on = 1, s.x = 0, s.tx = 10, s.job = S_IDLE, s.look = shop_look(i), s.tray = -1;
    }
    if (!want && s.on && s.job == S_IDLE && s.carry == 0 && (i >= 2 || S->till_cust[i] < 0)) s.job = S_LEAVE, go(s, -6);
  }
}

inline void van_step() {
  float h = hours();
  Worker &d = S->driver;
  int down = 0;
  for (auto &t : S->tray) down += t.loc == L_DOWN;
  switch (S->van_state) {
    case 0:  // away
      if ((h >= 22.5f || h < 4.5f) && down >= 3 && --S->van_t <= 0) S->van_state = 1, S->van_x = -40;
      break;
    case 1:  // pulling up
      S->van_x += 1;
      if (S->van_x >= 4) {
        S->van_state = 2, S->van_trips = 0;
        d = {};
        d.on = 1, d.x = 2, d.tx = ST_COOL, d.job = V_IN, d.look = random_look(), d.look.top = rgb(60, 90, 60), d.look.kid = 0;
      }
      break;
    case 2:  // loading
      if (!d.on) {
        S->van_state = 3;
        break;
      }
      if (arrived(d, 0.5f)) {
        if (d.job == V_IN) {
          int k = -1;
          for (int i = 0; i < MAXT; i++)
            if (S->tray[i].loc == L_DOWN && !S->tray[i].claimed) k = i;
          if (k < 0 || S->van_trips >= 6) d.job = V_OUT, go(d, 2), d.carry = 0, d.tray = -1;
          else S->tray[k].loc = L_HELD, d.tray = k, d.carry = 3, d.job = V_OUT, go(d, 2);
        } else {
          if (d.tray < 0) d.on = 0;
          else S->tray[d.tray].loc = L_NONE, d.tray = -1, d.carry = 0, S->van_trips++, d.job = V_IN, go(d, ST_COOL);
        }
      }
      break;
    case 3:  // driving off
      S->van_x += 1;
      if (S->van_x > 170) S->van_state = 0, S->van_t = 3000 + rnd() % 4000;
      break;
  }
}

inline void lift_step() {
  const float TOP = FY1, BOT = FB;
  switch (S->lift_state) {
    case 0:
      if (S->lift_tray >= 0 && --S->lift_t <= 0) S->lift_state = 1;
      break;
    case 1:
      S->lift_y += 0.4f;
      if (S->lift_y >= BOT) S->lift_y = BOT, S->lift_state = 2, S->lift_t = 40;
      break;
    case 2:
      if (--S->lift_t > 0) break;
      if (S->lift_tray >= 0) {
        int s = free_slot(L_DOWN, MAXT);
        if (s < 0) break;
        Tray &t = S->tray[S->lift_tray];
        t.loc = L_DOWN, t.slot = s, t.claimed = 0, S->lift_tray = -1;
      }
      S->lift_state = 3;
      break;
    case 3:
      S->lift_y -= 0.4f;
      if (S->lift_y <= TOP) S->lift_y = TOP, S->lift_state = 0;
      break;
  }
}

inline void step() {
  float h = hours();
  if (S->extra_t > 0) S->extra_t--;
  staff();
  for (auto &b : S->bk)
    if (b.on) baker_step(b);
  for (int i = 0; i < NSV; i++)
    if (S->sv[i].on) server_step(S->sv[i], i);
  customers_step();
  lift_step();
  van_step();
  if (S->mixer_t >= 0 && S->mixer_t < MIX_T) S->mixer_t++;
  for (auto &t : S->tray) {
    if (t.loc == L_PROOF && t.t < 30000) t.t++;
    if (t.loc == L_DECK && t.t < 30000) t.t++;
    if (t.loc == L_COOL && t.t < 30000) t.t++;
  }
  for (int d = 0; d < 3; d++)
    if (S->deck_open[d] > 0) S->deck_open[d]--;
  bool baking = false;
  for (auto &t : S->tray) baking |= t.loc == L_DECK;
  if (baking && frame_no % 30 == 0)
    for (auto &p : S->puff)
      if (p.t <= 0) {
        p = {(float) OVEN_X + 21, 11, 120};
        break;
      }
  for (auto &p : S->puff)
    if (p.t > 0) p.t--, p.y -= 0.08f, p.x += 0.05f;
  // passers-by on the pavement
  for (auto &p : S->pass) {
    if (!p.on) {
      if (rnd() % (dark() ? 3000 : 600) == 0) {
        p = {};
        p.on = 1, p.dir = rnd() % 2 ? 1 : 255, p.x = p.dir == 1 ? -4 : 164, p.look = random_look(), p.t = 0;
      }
      continue;
    }
    p.x += (p.dir == 1 ? 1 : -1) * 0.4f;
    if (p.x < -6 || p.x > 166) p.on = 0;
  }
  (void) h;
}

inline void seed_for_hour() {  // start with things already going at this time of day
  float h = hours();
  for (int p = 0; p < NPROD; p++) {
    float f = 0;
    if (h >= 6 && h < 9) f = 0.9f;
    else if (h >= 9 && h < 12) f = 0.55f;
    else if (h >= 12 && h < 15) f = 0.3f;
    else if (h >= 15 && h < 18) f = 0.45f;
    S->stock[p] = (int) (capu(p) * f * frange(0.6f, 1.0f));
  }
  bool kitchen = want_bakers(h) >= 2;
  if (kitchen) {  // trays part way through
    for (int k = 0; k < 4; k++) {
      int i = new_tray(rnd() % NPROD, L_PROOF, k * 2 + (rnd() % 2));
      if (i >= 0) S->tray[i].n = PER_TRAY, S->tray[i].t = rnd() % PROOF_T;
    }
    for (int d = 0; d < 2; d++) {
      int i = new_tray(rnd() % NPROD, L_DECK, d);
      if (i >= 0) S->tray[i].n = PER_TRAY, S->tray[i].t = rnd() % 1500;
    }
    int i = new_tray(rnd() % NPROD, L_COOL, 2);
    if (i >= 0) S->tray[i].n = PER_TRAY, S->tray[i].t = 300;
    S->mixer_t = 200, S->mixer_prod = pick_product(), S->mixer_trays = 2;
  }
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  }
  memset(S, 0, sizeof(State));
  for (auto &t : S->tray) t.loc = L_NONE;
  S->mixer_t = -1, S->mixer_claim = -1, S->bench_tray = -1, S->shape_claim[0] = S->shape_claim[1] = -1;
  S->lift_y = FY1, S->lift_tray = -1;
  for (int k = 0; k < 6; k++) S->queue[k] = -1;
  S->till_cust[0] = S->till_cust[1] = -1;
  S->van_t = 600, S->key = -1;
  seed_for_hour();
  for (int k = 0; k < 600; k++) frame_no++, step();  // staff in place, a queue forming
}

inline void tap(int x, int y) {
  (void) x, (void) y;
  S->extra_t = std::max(S->extra_t, 2400);
  for (int d = 0; d < 3; d++) {  // something in the oven: it's ready now
    int i = tray_at(L_DECK, d);
    if (i >= 0 && S->tray[i].t < BAKE_T[S->tray[i].prod]) {
      S->tray[i].t = BAKE_T[S->tray[i].prod];
      return;
    }
  }
  int d = free_slot(L_DECK, 3);  // or a tray that was in there all along
  if (d >= 0 && trays_used() < MAXT - 1) {
    int i = new_tray(rnd() % NPROD, L_DECK, d);
    if (i >= 0) S->tray[i].n = PER_TRAY, S->tray[i].t = BAKE_T[S->tray[i].prod];
  }
}

// ---- drawing
inline void draw_item(int x, int y, int p) {  // shelf items, y = shelf surface
  static const uint16_t c0[NPROD] = {rgb(212, 150, 70), rgb(170, 100, 46), rgb(232, 170, 70), rgb(204, 136, 64)};
  uint16_t c = c0[p], hi = mix(c, rgb(255, 240, 200), 0.35f), lo = mix(c, rgb(60, 30, 10), 0.3f);
  switch (p) {
    case BAG:
      rect(x + 1, y - 9, 2, 9, c), put(x + 1, y - 9, hi), put(x + 2, y - 6, lo), put(x + 1, y - 3, lo);
      break;
    case LOAF:
      rect(x, y - 3, 5, 3, c), rect(x + 1, y - 4, 3, 1, hi), put(x + 2, y - 2, lo);
      break;
    case CROI:
      rect(x, y - 2, 5, 2, c), put(x + 2, y - 3, hi), put(x, y - 1, lo), put(x + 4, y - 1, lo);
      break;
    default:
      rect(x + 1, y - 3, 3, 3, c), put(x + 2, y - 3, hi);
      break;
  }
}

inline void draw_worker(const Worker &w, int fy) {
  bool moving = fabsf(w.tx - w.x) > 0.01f;
  int x = (int) (w.x + 0.5f), d = sdir(w);
  person(x, fy, w.look, d, moving, (int) frame_no + x);
  int hx = x + d * 2, hy = fy - 6;
  switch (w.carry) {
    case 1: rect(hx - 1 + (d > 0 ? 0 : -2), hy - 4, 4, 5, rgb(232, 224, 200)), put(hx + (d > 0 ? 1 : -1), hy - 2, rgb(170, 60, 50)); break;
    case 2: rect(hx - (d > 0 ? 0 : 3), hy - 2, 4, 3, rgb(240, 230, 200)); break;
    case 3:
      if (w.tray >= 0) draw_tray(d > 0 ? hx : hx - 10, hy, S->tray[w.tray], true);
      break;
    case 4: case 5: case 6: case 7: draw_item(hx - 2, hy + 1, w.carry - 4); break;
    case 8: rect(hx - 1, hy - 3, 4, 4, rgb(170, 130, 80)); break;
  }
}

inline void draw() {
  float h = hours();
  int sky = sky_bucket(), off = sky == 0 || sky == 1 ? 2 : 1;
  int km = kitchen_lit(h) ? 0 : off, sm = shop_lit(h) ? 0 : off;
  int key = sky * 9 + km * 3 + sm;
  if (key != S->key) S->key = key, build_bg(sky, km, sm);
  memcpy(px, bg, W * H * 2);
  bool klit = km == 0;
  // chimney smoke
  for (auto &p : S->puff)
    if (p.t > 0) {
      uint16_t c = mix(rgb(150, 150, 156), bg[std::clamp((int) p.y, 0, H - 1) * W + std::clamp((int) p.x, 0, W - 1)], 1 - p.t / 120.0f);
      rect((int) p.x, (int) p.y, 2 + (120 - p.t) / 50, 2, c);
    }
  // mixer bowl and its dough
  {
    int bx = MIX_X + 2, by = 50;
    uint16_t bowl = klit ? rgb(196, 200, 206) : rgb(90, 94, 108);
    rect(bx, by, 12, 2, bowl), rect(bx + 1, by + 2, 10, 8, bowl), rect(bx + 2, by + 10, 8, 2, bowl);
    if (S->mixer_t >= 0 || S->mixer_flour > 0) {
      int lvl = S->mixer_t >= 0 ? 6 : 3;
      rect(bx + 2, by + 9 - lvl, 8, lvl, rgb(238, 226, 192));
      if (S->mixer_t >= 0 && S->mixer_t < MIX_T) {
        int ph = (frame_no / 3) % 8;
        put(bx + 2 + ph, by + 5, rgb(210, 196, 160)), put(bx + 2 + (ph + 4) % 8, by + 7, rgb(210, 196, 160));
        put(MIX_X + 14, 60, (frame_no / 10) % 2 ? rgb(80, 255, 90) : rgb(30, 120, 40));
      }
    }
  }
  // dough on the bench and the tray being filled
  if (S->bench_dough > 0) {
    int w = 3 + S->bench_dough / 2;
    rect(BENCH_X1 - 2 - w, 58, w, 2, rgb(238, 228, 196)), rect(BENCH_X1 - 1 - w, 57, w - 2, 1, rgb(246, 238, 212));
  }
  rect(104, 59, 5, 1, rgb(240, 236, 226));  // a scatter of flour
  if (S->bench_tray >= 0 && S->tray[S->bench_tray].loc == L_BENCH) draw_tray(BENCH_X0 + 2, 59, S->tray[S->bench_tray], false);
  // racks, decks, lift
  for (int i = 0; i < MAXT; i++) {
    Tray &t = S->tray[i];
    if (t.loc == L_PROOF) draw_tray(proof_x(t.slot), proof_y(t.slot), t, false);
    else if (t.loc == L_COOL) draw_tray(COOL_X, cool_y(t.slot), t, true);
    else if (t.loc == L_DOWN) draw_tray(COOL_X, down_y(t.slot), t, true);
  }
  for (int d = 0; d < 3; d++) {
    int y = deck_y(d), i = tray_at(L_DECK, d);
    if (S->deck_open[d] > 0) {  // door down: the glow
      for (int yy = y + 2; yy < y + 11; yy++)
        for (int xx = OVEN_X + 2; xx < OVEN_X + 30; xx++) {
          float f = 1 - fabsf((float) (xx - (OVEN_X + 16))) / 16.0f;
          put(xx, yy, mix(rgb(150, 40, 10), rgb(255, 190, 80), f * (1 - fabsf((float) (yy - y - 6)) / 6.0f)));
        }
      rect(OVEN_X + 2, y + 11, 28, 1, rgb(110, 114, 120));
      if (i >= 0) draw_tray(OVEN_X + 10, y + 9, S->tray[i], true);
      for (int k = 0; k < 18; k++) add_light(OVEN_X + 4 + (int) (rnd() % 26), y + 13 + (int) (rnd() % 16), 36, 18, 0);
    } else if (i >= 0) {
      rect(OVEN_X + 9, y + 5, 14, 3, rgb(150, 60, 20));
      Tray &t = S->tray[i];
      uint16_t c = piece_col(t);
      for (int k = 0; k < t.n; k++) put(OVEN_X + 11 + k * 3, y + 6, c), put(OVEN_X + 12 + k * 3, y + 6, c);
    }
    if (i >= 0) put(OVEN_X + 27, y + 4, S->tray[i].t >= BAKE_T[S->tray[i].prod] ? rgb(255, 60, 40) : rgb(255, 180, 40));
  }
  {
    int ly = (int) S->lift_y;
    rect(LIFT_X0, ly - 10, LIFT_X1 - LIFT_X0 + 1, 11, rgb(130, 120, 108));
    rect(LIFT_X0 + 1, ly - 9, LIFT_X1 - LIFT_X0 - 1, 9, rgb(70, 64, 60));
    rect(LIFT_X0 + 5, ly - 16, 1, 6, rgb(40, 40, 40));
    if (S->lift_tray >= 0) draw_tray(LIFT_X0, ly - 2, S->tray[S->lift_tray], true);
  }
  // shelves
  for (int p = 0; p < NPROD; p++)
    for (int k = 0; k < spr(p); k++) draw_item(shelf_x(p, k), SHELF_Y[p], p);
  // the open sign
  if (shop_open(h)) {
    rect(124, 99, 27, 11, rgb(40, 20, 30));
    text(126, 101, "OPEN", (frame_no / 40) % 23 ? rgb(255, 70, 110) : rgb(150, 40, 70));
  }
  // people: kitchen
  for (auto &b : S->bk)
    if (b.on) draw_worker(b, FY1);
  // shop staff behind the counter, then the counter front over their legs
  for (auto &s : S->sv)
    if (s.on) draw_worker(s, FB);
  if (S->driver.on) draw_worker(S->driver, FB);
  {
    for (int y = 135; y < 143; y++) memcpy(px + y * W + 36, bg + y * W + 36, 78 * 2);  // the counter, from the background
    for (int t = 0; t < 2; t++)
      for (int y = 129; y < 135; y++) memcpy(px + y * W + TILL_X[t] - 3, bg + y * W + TILL_X[t] - 3, 7 * 2);
  }
  // customers in front
  for (auto &c : S->cu) {
    if (c.state == C_NONE) continue;
    int x = (int) (c.x + 0.5f);
    bool moving = fabsf(c.tx - c.x) > 0.01f;
    int d = moving ? (c.tx > c.x ? 1 : -1) : -1;
    person(x, FF, c.look, d, moving, (int) frame_no + x * 3);
    if (c.bag) rect(x + (d > 0 ? 2 : -3), FF - 5, 2, 3, rgb(236, 220, 180));
    if (c.state == C_PAY && (c.t / 8) % 2) put(x - 2, FF - 7, rgb(255, 220, 60));
  }
  // pavement: passers-by and the van
  for (auto &p : S->pass)
    if (p.on) person((int) p.x, 158, p.look, p.dir == 1 ? 1 : -1, true, (int) frame_no + (int) p.x);
  if (S->van_state) {
    int vx = S->van_x;
    rect(vx, 148, 30, 9, rgb(236, 236, 232)), rect(vx + 23, 149, 6, 3, rgb(120, 170, 210));
    rect(vx + 2, 152, 18, 2, rgb(200, 120, 50));
    rect(vx + 4, 157, 5, 3, rgb(30, 30, 30)), rect(vx + 21, 157, 5, 3, rgb(30, 30, 30));
    put(vx + 29, 154, dark() ? rgb(255, 250, 200) : rgb(220, 200, 150));
  }
}
}  // namespace bakery
}  // namespace diorama
