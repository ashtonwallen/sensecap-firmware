// Diner: a cutaway of an all-night diner under a neon sign. Parties of one to four walk in, wait
// by the door when it's full, take a booth or the counter stools, read the menu and order; the
// tickets go up on the rail, the cooks work the flat-top and the fryer and set the plates in the
// pass, the servers run them out, top up coffee, ring up the bill and bus the tables, and the
// dishwasher keeps the plates coming. Breakfast, lunch and dinner rushes and a late-night crowd
// by the real clock; it never closes and there's always someone in. Tap: a new party walks in.
#pragma once

namespace diorama {
namespace diner {
static const int FY = 142, NBOOTH = 3, NSTOOL = 4, NTABLE = NBOOTH + NSTOOL;
static const int NPARTY = 12, NPAT = 32, NSRV = 3, NCOOK = 2, NTICKET = 10, NPASS = 5, NGRILL = 4, NFRY = 2;
static const int REG_X = 80, POT_X = 90, PASS_X = 104, DOOR_K = 110, CART_X = 114, SINK_X = 146, FRIDGE_X = 152;
static const int STOOL_X[NSTOOL] = {86, 92, 98, 104};
inline int booth_x(int k) { return 15 + k * 21; }
struct Look { uint16_t skin, hair, top, legs, hat; uint8_t kid, bald; };
enum { P_NONE, P_IN, P_WAIT, P_SEAT, P_MENU, P_ORDER, P_FOOD, P_EAT, P_DONE, P_PAY, P_OUT };
struct Party {
  uint8_t n, state, table, server, cash, plates, coffee_due;
  int16_t t, wait;
  uint8_t food[4];
};
struct Pat { float x, tx; uint8_t live, party, seat, sat; Look look; };
enum { S_OFF, S_IDLE, S_TAKE, S_HANG, S_RUN, S_CASH, S_BUS, S_DROP, S_POT, S_POUR, S_LEAVE, C_WORK };
struct Staff { float x, tx; int16_t t; uint8_t on, job, a, b, carry, dir; Look look; };
struct Ticket { uint8_t live, party, n, cook, placed, plated, pies; uint8_t food[4]; };
struct Spot { int8_t ticket; uint8_t food; int16_t t; };
enum { F_BURGER, F_EGGS, F_PANCAKE, F_FRIES, F_PIE };
struct Car { float x; int8_t dir; uint16_t col; uint8_t live; };
struct State {
  Party party[NPARTY];
  Pat pat[NPAT];
  Staff srv[NSRV], cook[NCOOK], dish;
  Ticket tk[NTICKET];
  Spot grill[NGRILL], fry[NFRY];
  int8_t pass[NPASS];     // party whose plate is in each slot, -1 empty
  uint8_t pass_food[NPASS];
  uint8_t dirty[NTABLE], table_party[NTABLE], bus_claim[NTABLE];
  int clean, cart, sink, wq[4];
  Car car[3];
  float spawn_acc;
  int empty_t, key, served, pie;
};
inline State *S = nullptr;
inline uint16_t *bg = nullptr;

inline float hours() { return local_hours(); }
inline bool dark() {
  float r, s, h = hours();
  sun_times(r, s);
  return h < r - 0.3f || h > s + 0.3f;
}
inline float parties_per_min(float h) {
  if (h < 2) return 0.7f;     // after the bars
  if (h < 5) return 0.3f;     // truckers and night owls
  if (h < 7) return 0.5f;
  if (h < 9.5f) return 1.2f;  // breakfast
  if (h < 11.5f) return 0.6f;
  if (h < 13.5f) return 1.2f;  // lunch
  if (h < 17) return 0.55f;
  if (h < 19.5f) return 1.1f;  // dinner
  if (h < 22) return 0.6f;
  return 0.85f;  // late night
}

// ---- looks and the little people
inline Look random_look() {
  static const uint16_t skins[6] = {rgb(244, 206, 176), rgb(214, 164, 124), rgb(176, 124, 84), rgb(124, 84, 54), rgb(250, 216, 190), rgb(196, 146, 100)};
  static const uint16_t tops[14] = {rgb(200, 50, 50),  rgb(40, 90, 170),  rgb(60, 140, 80),  rgb(230, 180, 40),  rgb(150, 70, 150),
                                    rgb(30, 30, 34),   rgb(230, 230, 226), rgb(200, 110, 60), rgb(90, 160, 190),  rgb(120, 90, 60),
                                    rgb(240, 130, 160), rgb(110, 116, 126), rgb(60, 60, 120), rgb(170, 40, 60)};
  static const uint16_t hairs[7] = {rgb(30, 22, 16), rgb(90, 56, 30), rgb(214, 180, 100), rgb(170, 170, 170), rgb(16, 16, 16), rgb(170, 74, 30), rgb(230, 230, 230)};
  static const uint16_t legs[6] = {rgb(40, 56, 100), rgb(30, 30, 34), rgb(120, 96, 70), rgb(70, 76, 86), rgb(60, 84, 130), rgb(90, 60, 50)};
  Look l;
  l.skin = skins[rnd() % 6], l.top = tops[rnd() % 14], l.hair = hairs[rnd() % 7], l.legs = legs[rnd() % 6];
  l.hat = rnd() % 6 == 0 ? tops[rnd() % 14] : 0, l.kid = rnd() % 10 == 0, l.bald = !l.hat && rnd() % 12 == 0;
  return l;
}
inline void person(int x, int fy, const Look &L, int dir, bool moving, int ph) {
  int legs = L.kid ? 3 : 5, torso = L.kid ? 4 : 5;
  bool stride = moving && ((ph >> 2) & 1);
  for (int r = 0; r < legs; r++) {
    uint16_t c = r == 0 ? rgb(30, 26, 24) : L.legs;
    put(x - 1 - (stride ? 1 : 0), fy - r, c), put(x + 1, fy - r, c);
  }
  int ty = fy - legs;
  for (int r = 0; r < torso; r++) rect(x - 1, ty - r, 3, 1, L.top);
  for (int r = 1; r < torso - 1; r++) put(x - 2, ty - r, r == 1 ? L.skin : L.top), put(x + 2, ty - r, r == 1 ? L.skin : L.top);
  int hy = ty - torso;
  rect(x - 1, hy - 2, 3, 3, L.skin);
  put(x + dir, hy - 1, rgb(40, 30, 30));  // eye
  if (L.hat) rect(x - 1, hy - 3, 3, 1, L.hat), put(x + dir * 2, hy - 2, L.hat);
  else if (!L.bald) rect(x - 1, hy - 3, 3, 1, L.hair), put(x - dir, hy - 2, L.hair), put(x - dir, hy - 1, L.hair);
}
inline void seated(int x, int seat_y, const Look &L, int dir, bool back_view) {  // rows above the seat only
  int torso = L.kid ? 4 : 5;
  for (int r = 1; r <= torso; r++) rect(x - 1, seat_y - r, 3, 1, L.top);
  put(x + dir * 2, seat_y - 2, L.skin), put(x + dir * 2, seat_y - 3, L.top);  // an arm on the table
  int hy = seat_y - torso - 1;
  rect(x - 1, hy - 2, 3, 3, back_view ? L.hair : L.skin);
  if (back_view && L.bald) rect(x - 1, hy - 2, 3, 3, L.skin);
  if (!back_view) put(x + dir, hy - 1, rgb(40, 30, 30));
  if (L.hat) rect(x - 1, hy - 3, 3, 1, L.hat);
  else if (!L.bald) {
    rect(x - 1, hy - 3, 3, 1, L.hair);
    if (!back_view) put(x - dir, hy - 2, L.hair), put(x - dir, hy - 1, L.hair);
  }
}

// ---- seats: booths take up to four, stools one each
inline void seat_pos(int table, int i, int &x, int &y, int &dir, bool &back) {
  if (table < NBOOTH) {
    int b = booth_x(table);
    static const int DX[4] = {4, 16, 2, 18}, DY[4] = {0, 0, -2, -2}, DD[4] = {1, -1, 1, -1};
    x = b + DX[i], y = 136 + DY[i], dir = DD[i], back = false;
  } else {
    x = STOOL_X[table - NBOOTH], y = 135, dir = 1, back = true;
  }
}
inline int table_x(int t) { return t < NBOOTH ? booth_x(t) + 10 : STOOL_X[t - NBOOTH]; }

// ---- background
inline int sky_bucket() {
  float r, s, h = hours();
  sun_times(r, s);
  if (h < r - 0.6f || h > s + 0.6f) return 0;
  if (h < r + 0.5f) return 1;
  if (h > s - 0.7f) return 3;
  return 2;
}
static const int WY0 = 70, WY1 = 112;
inline bool in_window(int x, int y) { return y > WY0 && y < WY1 && x > 14 && x < 78 && x != 35 && x != 57; }
inline void build_bg(int sky) {
  bool night = sky == 0;
  static const uint16_t TOP[4] = {rgb(8, 12, 32), rgb(70, 60, 110), rgb(100, 160, 220), rgb(80, 70, 130)};
  static const uint16_t LOW[4] = {rgb(26, 30, 60), rgb(240, 150, 110), rgb(180, 216, 240), rgb(250, 140, 90)};
  auto R = [](int x, int y, int w, int h, uint16_t c) {
    for (int j = y; j < y + h; j++)
      for (int i = x; i < x + w; i++)
        if (i >= 0 && j >= 0 && i < W && j < H) bg[j * W + i] = c;
  };
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint16_t c;
      if (y < 30) {
        c = mix(TOP[sky], LOW[sky], y / 30.0f);
        if (night && ((uint32_t) (x * 2654435761u) ^ (uint32_t) (y * 40503u * 977u)) % 131 == 0) c = rgb(220, 220, 240);
      } else if (y < 46) {  // the barrel roof, steel bands
        int band = (y - 30) / 3;
        c = (band % 2) ? rgb(176, 180, 188) : rgb(204, 208, 214);
        if (y == 45) c = rgb(120, 124, 132);
        if (night) c = mix(c, rgb(30, 30, 60), 0.5f);
      } else if (y < 50) {
        c = (y == 47 || y == 48) ? rgb(200, 40, 50) : rgb(240, 240, 236);  // trim stripe
      } else if (y <= FY) {
        if (x < 108) {  // dining room: cream upper wall, teal checks below
          c = rgb(236, 222, 190);
          if (y >= 118) c = ((x / 3 + y / 3) % 2) ? rgb(60, 160, 160) : rgb(230, 236, 230);
          if (y == 117) c = rgb(200, 40, 50);
        } else if (x < 112) {
          c = rgb(170, 172, 178);  // the wall between
        } else {  // kitchen: white tile
          c = ((x % 5 == 0) || (y % 5 == 0)) ? rgb(196, 200, 204) : rgb(232, 236, 238);
        }
        if (y < 54) c = mix(c, rgb(120, 110, 100), 0.25f);  // cornice shadow
      } else if (y < 151) {
        c = (((x / 4) + (y / 4)) % 2) ? rgb(30, 30, 34) : rgb(236, 236, 230);  // checker floor
      } else {
        c = (x % 12 == 0 || y == 155) ? rgb(70, 60, 60) : rgb(110, 90, 84);  // brick plinth
        if (night) c = mix(c, rgb(20, 20, 40), 0.5f);
      }
      bg[y * W + x] = c;
    }
  // windows on the street
  static const uint16_t FAC[4] = {rgb(150, 110, 90), rgb(170, 160, 140), rgb(120, 120, 130), rgb(160, 96, 80)};
  for (int y = WY0; y <= WY1; y++)
    for (int x = 14; x <= 78; x++) {
      uint16_t c = mix(TOP[sky], LOW[sky], (y - WY0) / 40.0f);
      int blk = (x + 2) / 10, bx = (x + 2) % 10, top = 80 + (blk * 7) % 11;
      if (y >= top && y < 103 && bx > 0) {  // buildings across the street
        c = FAC[blk % 4];
        if (night) c = mix(c, rgb(20, 20, 40), 0.75f);
        if (y == top) c = mix(c, rgb(40, 40, 40), 0.4f);
        if (bx % 3 == 2 && (y - top) % 4 == 2) c = night ? (((x * 7 + y * 3 + blk) % 4) ? rgb(250, 210, 120) : rgb(30, 30, 50)) : rgb(110, 140, 170);
      }
      if (y >= 103) c = night ? rgb(40, 40, 50) : rgb(100, 100, 104);  // the street
      if (y == 103) c = night ? rgb(70, 70, 80) : rgb(170, 170, 166);  // far kerb
      if (y == 108 && x % 6 < 3) c = rgb(220, 200, 80);
      if (x == 35 || x == 57 || x == 14 || x == 78 || y == WY0 || y == WY1) c = rgb(200, 204, 210);
      bg[y * W + x] = c;
    }
  // a board over the window
  R(14, 53, 65, 13, rgb(70, 46, 34)), R(15, 54, 63, 11, rgb(34, 60, 50));
  {
    const char *t = "PIE COFFEE";
    for (int i = 0; t[i]; i++) {
      const uint8_t *g = glyph(t[i]);
      for (int r = 0; r < 7; r++)
        for (int k = 0; k < 5; k++)
          if (g[r] & (16 >> k)) bg[(56 + r) * W + 17 + i * 6 + k] = rgb(240, 230, 200);
    }
  }
  if (night)  // a street lamp outside
    for (int y = 78; y < 112; y++)
      for (int x = 40; x < 56; x++) {
        if (!in_window(x, y)) continue;
        float d = fabsf(x - 47.5f) / 8.0f;
        if (d < 1) bg[y * W + x] = mix(bg[y * W + x], rgb(255, 220, 150), 0.35f * (1 - d) * (y - 78) / 34.0f);
      }
  // the neon sign on the roof: frame, posts, letters (lit in draw)
  R(40, 4, 80, 22, rgb(40, 30, 40)), R(41, 5, 78, 20, rgb(60, 44, 60));
  R(50, 26, 2, 4, rgb(80, 80, 90)), R(108, 26, 2, 4, rgb(80, 80, 90));
  // door, jukebox
  R(0, 124, 5, 19, rgb(150, 154, 160)), R(1, 126, 3, 14, night ? rgb(30, 40, 60) : rgb(150, 190, 220));
  R(6, 125, 8, 18, rgb(120, 40, 40)), R(7, 127, 6, 6, rgb(250, 200, 120));
  R(7, 124, 6, 1, rgb(220, 160, 60)), R(8, 123, 4, 1, rgb(220, 160, 60));
  // booths
  for (int k = 0; k < NBOOTH; k++) {
    int b = booth_x(k);
    uint16_t vin = rgb(190, 40, 50), vdk = rgb(140, 24, 36);
    R(b, 126, 2, 11, vin), R(b, 136, 5, 3, vin), R(b, 139, 5, 1, vdk), R(b + 1, 140, 1, 3, rgb(80, 80, 86));
    R(b + 19, 126, 2, 11, vin), R(b + 16, 136, 5, 3, vin), R(b + 16, 139, 5, 1, vdk), R(b + 19, 140, 1, 3, rgb(80, 80, 86));
    R(b + 6, 133, 9, 2, rgb(230, 230, 236)), R(b + 6, 135, 9, 1, rgb(160, 164, 170));  // table
    R(b + 9, 136, 3, 7, rgb(150, 154, 160));
    R(b + 9, 128, 3, 1, rgb(120, 120, 120));  // napkin holder... and a sugar jar
    R(b + 10, 130, 1, 3, rgb(200, 200, 210));
  }
  // pendant lamps
  for (int k = 0; k < NBOOTH; k++) {
    int lx = booth_x(k) + 10;
    R(lx, 66, 1, 1, rgb(60, 60, 60)), R(lx - 2, 67, 5, 2, rgb(200, 40, 50)), bg[69 * W + lx] = rgb(255, 240, 200);
    for (int y = 70; y < 136; y++)
      for (int x = lx - 14; x <= lx + 14; x++) {
        float d = fabsf((float) (x - lx)) / (1 + (y - 69) * 0.2f);
        if (d >= 1 || x < 0 || x >= W) continue;
        bg[y * W + x] = mix(bg[y * W + x], rgb(255, 240, 200), 0.12f * (1 - d));
      }
  }
  // clock on the wall
  for (int a = 0; a < 64; a++) {
    float t = a / 64.0f * 6.2832f;
    bg[(int) (78 + 6.5f * sinf(t)) * W + (int) (94 + 6.5f * cosf(t))] = rgb(40, 40, 40);
  }
  for (int y = 72; y <= 84; y++)
    for (int x = 88; x <= 100; x++)
      if ((x - 94) * (x - 94) + (y - 78) * (y - 78) < 36) bg[y * W + x] = rgb(250, 250, 246);
  // coffee station on the back bar, the pass, the ticket rail, the kitchen door
  R(82, 121, 20, 2, rgb(120, 80, 50));
  R(84, 117, 3, 4, rgb(80, 50, 30)), R(84, 116, 3, 1, rgb(240, 120, 30)), R(89, 117, 3, 4, rgb(80, 50, 30)), R(89, 116, 3, 1, rgb(60, 160, 60));
  for (int k = 0; k < 3; k++) R(95 + k * 2, 119, 1, 2, rgb(240, 240, 240));
  for (int y = 104; y < 122; y++)  // the pass: a hole through to the kitchen
    for (int x = 100; x < 117; x++) bg[y * W + x] = mix(bg[y * W + x], rgb(90, 70, 60), 0.15f);
  R(99, 103, 19, 1, rgb(150, 154, 160)), R(99, 104, 1, 18, rgb(150, 154, 160)), R(117, 104, 1, 18, rgb(150, 154, 160));
  R(100, 104, 17, 1, rgb(110, 110, 120));  // ticket rail
  R(101, 110, 15, 2, rgb(80, 80, 86));     // heat lamp
  for (int y = 112; y < 122; y++)
    for (int x = 100; x < 117; x++) bg[y * W + x] = mix(bg[y * W + x], rgb(255, 120, 60), 0.2f);
  R(98, 122, 21, 2, rgb(180, 184, 190));
  R(108, 126, 4, 17, rgb(190, 194, 200)), R(109, 129, 2, 3, rgb(120, 180, 220));  // swinging door
  // kitchen: hood, flat-top, fryer, sink, fridge
  R(136, 96, 14, 1, rgb(120, 90, 60)), R(137, 92, 4, 4, rgb(90, 90, 96)), R(142, 93, 5, 3, rgb(180, 120, 70)), R(147, 90, 2, 6, rgb(200, 60, 40));  // a shelf of pots
  R(120, 106, 18, 8, rgb(170, 174, 180)), R(122, 114, 14, 2, rgb(130, 134, 140)), R(127, 50, 4, 56, rgb(150, 154, 160));
  R(115, 132, 21, 2, rgb(50, 50, 54)), R(115, 134, 21, 9, rgb(160, 164, 170)), R(117, 136, 4, 2, rgb(60, 60, 60)), R(130, 136, 4, 2, rgb(60, 60, 60));
  R(137, 130, 7, 13, rgb(170, 174, 180)), R(138, 130, 5, 2, rgb(200, 160, 60));
  R(145, 131, 6, 12, rgb(190, 194, 200)), R(146, 131, 4, 2, rgb(110, 150, 190));
  R(151, 98, 9, 45, rgb(220, 224, 230)), R(151, 118, 9, 1, rgb(160, 164, 170)), R(152, 104, 1, 8, rgb(120, 120, 120)), R(152, 122, 1, 8, rgb(120, 120, 120));
  R(112, 136, 5, 1, rgb(120, 120, 130)), R(112, 137, 1, 5, rgb(120, 120, 130)), R(116, 137, 1, 5, rgb(120, 120, 130));  // dish cart
  // counter (redrawn over the staff in draw)
  R(78, 133, 30, 2, rgb(220, 60, 60)), R(78, 135, 30, 8, rgb(200, 204, 210));
  for (int x = 80; x < 106; x += 4) R(x, 137, 2, 5, rgb(170, 174, 180));
  R(79, 128, 5, 5, rgb(60, 60, 66)), R(80, 129, 3, 1, rgb(120, 220, 140));  // register
}

// ---- spawning
inline int free_table(int n) {
  if (n == 1)
    for (int s = 0; s < NSTOOL; s++)
      if (!S->table_party[NBOOTH + s] && !S->dirty[NBOOTH + s]) return NBOOTH + s;
  if (n == 2)
    for (int s = 0; s + 1 < NSTOOL; s++)
      if (!S->table_party[NBOOTH + s] && !S->dirty[NBOOTH + s] && !S->table_party[NBOOTH + s + 1] && !S->dirty[NBOOTH + s + 1] && rnd() % 2)
        return NBOOTH + s;
  for (int k = 0; k < NBOOTH; k++)
    if (!S->table_party[k] && !S->dirty[k]) return k;
  return -1;
}
inline int waiting_parties() {
  int n = 0;
  for (auto &p : S->party) n += p.state == P_WAIT || p.state == P_IN;
  return n;
}
inline void new_party() {
  if (waiting_parties() >= 3) return;
  for (int i = 0; i < NPARTY; i++) {
    Party &p = S->party[i];
    if (p.state != P_NONE) continue;
    int r = rnd() % 100, n = r < 40 ? 1 : (r < 75 ? 2 : (r < 88 ? 3 : 4));
    float h = hours();
    if ((h < 5 || h >= 23) && n > 2 && rnd() % 2) n = 1;
    int have = 0;
    for (auto &q : S->pat) have += !q.live;
    if (have < n) return;
    p = {};
    p.n = n, p.state = P_IN, p.table = 255, p.server = 255;
    for (int k = 0; k < n; k++) p.food[k] = rnd() % 5;
    int m = 0;
    for (auto &q : S->pat)
      if (!q.live && m < n) {
        q = {};
        q.live = 1, q.party = i, q.seat = m, q.x = -6 - m * 6, q.tx = 10 + (waiting_parties() - 1) * 2 - m * 3, q.look = random_look();
        m++;
      }
    return;
  }
}

// ---- staff
inline Look server_look(int i) {
  Look l = random_look();
  static const uint16_t AP[3] = {rgb(240, 130, 170), rgb(60, 170, 170), rgb(250, 200, 60)};
  l.top = AP[i % 3], l.legs = rgb(30, 30, 34), l.hat = 0, l.kid = 0, l.bald = 0;
  return l;
}
inline Look cook_look() {
  Look l = random_look();
  l.top = rgb(244, 244, 240), l.legs = rgb(70, 70, 80), l.hat = rgb(250, 250, 250), l.kid = 0;
  return l;
}
inline bool walk(Staff &s, float sp) {
  float d = s.tx - s.x;
  if (fabsf(d) <= sp) {
    s.x = s.tx;
    return true;
  }
  s.dir = d > 0;
  s.x += d > 0 ? sp : -sp;
  return false;
}
inline void seated_party_pos(int pi, float &x) { x = table_x(S->party[pi].table); }

inline void server_pick(Staff &s, int me) {
  // 1. plates waiting in the pass
  for (int k = 0; k < NPASS; k++) {
    int pi = S->pass[k];
    if (pi < 0) continue;
    bool taken = false;
    for (auto &o : S->srv) taken |= o.on && o.job == S_RUN && o.a == pi;
    if (taken) continue;
    s.job = S_RUN, s.a = pi, s.b = 0, s.tx = PASS_X, s.carry = 0;
    return;
  }
  // 2. someone waiting at the register
  for (int i = 0; i < NPARTY; i++) {
    Party &p = S->party[i];
    if (p.state == P_PAY && p.cash == 0) {
      p.cash = 1, s.job = S_CASH, s.a = i, s.t = 0, s.tx = REG_X + 1;
      return;
    }
  }
  // 3. an order to take
  for (int i = 0; i < NPARTY; i++) {
    Party &p = S->party[i];
    if (p.state == P_ORDER && p.server == 255) {
      p.server = me, s.job = S_TAKE, s.a = i, s.t = 0, s.tx = table_x(p.table);
      return;
    }
  }
  // 4. a table to clear
  for (int t = 0; t < NTABLE; t++)
    if (S->dirty[t] && !S->bus_claim[t]) {
      S->bus_claim[t] = 1, s.job = S_BUS, s.a = t, s.t = 0, s.tx = table_x(t);
      return;
    }
  // 5. coffee
  for (int i = 0; i < NPARTY; i++) {
    Party &p = S->party[i];
    if ((p.state == P_EAT || p.state == P_FOOD) && p.coffee_due == 1) {
      p.coffee_due = 2, s.job = S_POT, s.a = i, s.t = 0, s.tx = POT_X;
      return;
    }
  }
  s.job = S_IDLE, s.t = 60 + rnd() % 120, s.tx = me == 0 ? REG_X + 4 : (me == 1 ? POT_X + 4 : 100);
}

inline void server_step(Staff &s, int me) {
  const float sp = 0.55f;
  bool at = walk(s, sp);
  switch (s.job) {
    case S_IDLE:
      if (--s.t <= 0 || at) server_pick(s, me);
      break;
    case S_LEAVE:
      if (at) s.on = 0, s.job = S_OFF;
      break;
    case S_TAKE: {
      if (!at) break;
      Party &p = S->party[s.a];
      if (p.state != P_ORDER) {
        s.job = S_IDLE;
        break;
      }
      if (++s.t > 110) {  // order written, to the rail with it
        for (int k = 0; k < NTICKET; k++)
          if (!S->tk[k].live) {
            Ticket &t = S->tk[k];
            t = {};
            t.live = 2, t.party = s.a, t.n = p.n, t.cook = 255;  // 2: still in the server's hand
            for (int j = 0; j < 4; j++) t.food[j] = p.food[j];
            s.b = k;
            break;
          }
        p.state = P_FOOD, p.server = 255, p.t = 0, p.coffee_due = 1;
        s.job = S_HANG, s.tx = PASS_X - 2, s.carry = 1;
      }
      break;
    }
    case S_HANG:
      if (at) {
        if (S->tk[s.b].live == 2) S->tk[s.b].live = 1;
        s.carry = 0, s.job = S_IDLE, s.t = 10;
      }
      break;
    case S_RUN: {
      Party &p = S->party[s.a];
      if (s.b == 0) {  // pick up this party's plates, two hands
        if (!at) break;
        int got = 0;
        for (int k = 0; k < NPASS && got < 2; k++)
          if (S->pass[k] == s.a) S->pass[k] = -1, got++, s.carry = 1 + got;
        if (!got) {
          s.job = S_IDLE;
          break;
        }
        s.t = got, s.b = 1, s.tx = table_x(p.table);
      } else if (at) {
        p.plates += s.t, s.carry = 0, s.job = S_IDLE, s.t = 20;
        if (p.plates >= p.n && p.state == P_FOOD) p.state = P_EAT, p.t = 4200 + rnd() % 3600;
      }
      break;
    }
    case S_CASH:
      if (!at) break;
      if (++s.t > 120) {
        Party &p = S->party[s.a];
        p.state = P_OUT, S->served++;
        for (auto &q : S->pat)
          if (q.live && q.party == s.a) q.tx = -10 - q.seat * 4, q.sat = 0;
        s.job = S_IDLE, s.t = 10;
      }
      break;
    case S_BUS:
      if (!at) break;
      if (++s.t > 90) s.job = S_DROP, s.tx = DOOR_K, s.carry = 4, s.b = S->dirty[s.a], S->dirty[s.a] = 0, S->bus_claim[s.a] = 0;
      break;
    case S_DROP:
      if (at) S->cart += s.b, s.carry = 0, s.job = S_IDLE, s.t = 10;
      break;
    case S_POT:
      if (at) s.carry = 5, s.job = S_POUR, s.tx = table_x(S->party[s.a].table), s.t = 0;
      break;
    case S_POUR: {
      if (!at) break;
      Party &p = S->party[s.a];
      if (++s.t > 50 || (p.state != P_EAT && p.state != P_FOOD)) {
        p.coffee_due = 0, p.wait = 900 + rnd() % 1500;  // the next refill
        s.carry = 0, s.job = S_IDLE, s.t = 10, s.tx = POT_X;
      }
      break;
    }
  }
}

// ---- kitchen
inline uint16_t food_col(int f, float done) {
  static const uint16_t RAW[5] = {rgb(200, 90, 90), rgb(250, 250, 240), rgb(240, 220, 160), rgb(240, 230, 170), rgb(200, 120, 80)};
  static const uint16_t DONE[5] = {rgb(110, 60, 40), rgb(250, 220, 80), rgb(200, 140, 60), rgb(230, 180, 60), rgb(200, 120, 80)};
  return mix(RAW[f], DONE[f], std::min(1.0f, done));
}
inline void cook_step(Staff &c, int me) {
  const float sp = 0.5f;
  bool at = walk(c, sp);
  switch (c.job) {
    case S_LEAVE:
      if (at) c.on = 0, c.job = S_OFF;
      return;
    case S_IDLE: {  // the oldest ticket on the rail nobody has
      if (c.a != 255 && S->tk[c.a].live && S->tk[c.a].cook == me) {
        c.job = C_WORK;
        return;
      }
      for (int k = 0; k < NTICKET; k++) {
        Ticket &t = S->tk[k];
        if (t.live == 1 && t.cook == 255) {
          t.cook = me, c.a = k, c.job = C_WORK, c.b = 0, c.tx = FRIDGE_X - 2, c.t = 0;
          return;
        }
      }
      if (at) c.tx = 116 + me * 12 + (frame_no / 400 % 2) * 3;
      return;
    }
    case C_WORK: {  // the fridge, then the flat-top and the fryer
      Ticket &t = S->tk[c.a];
      if (c.b == 0) {
        if (!at) return;
        if (++c.t > 40) c.b = 1, c.tx = 120 + me * 8, c.carry = 6;
        return;
      }
      if (c.b == 1) {
        if (!at) return;
        for (int j = t.placed; j < t.n; j++) {  // put what fits on
          Spot *sp_ = t.food[j] == F_FRIES ? S->fry : S->grill;
          int nsp = t.food[j] == F_FRIES ? NFRY : NGRILL, found = -1;
          if (t.food[j] == F_PIE) {
            t.placed++, t.pies++;
            continue;
          }
          for (int k = 0; k < nsp; k++)
            if (sp_[k].ticket < 0) found = k;
          if (found < 0) break;
          sp_[found] = {(int8_t) c.a, t.food[j], 0};
          t.placed++;
        }
        c.carry = 0;
        bool mine = t.pies > 0;  // something to cook or plate already? then get on with it
        for (auto &g : S->grill) mine |= g.ticket == c.a;
        for (auto &g : S->fry) mine |= g.ticket == c.a;
        if (t.placed >= t.n || mine) c.b = 2, c.t = 0;
        return;
      }
      if (c.b == 2) {  // cooking: flip, watch, move between the grill and the fryer
        bool ready = true, any = false;
        for (auto &g : S->grill)
          if (g.ticket == c.a) any = true, ready &= g.t > 700;
        for (auto &f : S->fry)
          if (f.ticket == c.a) any = true, ready &= f.t > 600;
        if (++c.t % 160 == 0) c.tx = 118 + rnd() % 22;
        if (!any || ready) c.b = 3, c.tx = 113;
        return;
      }
      if (c.b == 3) {  // plate it up into the pass
        if (!at) return;
        if (++c.t % 30) return;
        int slot = -1;
        for (int k = 0; k < NPASS; k++)
          if (S->pass[k] < 0) slot = k;
        if (slot < 0 || S->clean <= 0) return;  // wait for room or plates
        int f = -1;
        for (auto &g : S->grill)
          if (g.ticket == c.a && f < 0) f = g.food, g.ticket = -1;
        if (f < 0)
          for (auto &g : S->fry)
            if (g.ticket == c.a && f < 0) f = g.food, g.ticket = -1;
        if (f < 0 && t.pies > 0) f = F_PIE, t.pies--;  // pie from the case
        if (f < 0) {
          if (t.placed < t.n) c.b = 1, c.tx = 120 + me * 8;  // the rest of the order goes on
          return;
        }
        S->clean--, S->pass[slot] = t.party, S->pass_food[slot] = f, t.plated++;
        if (t.plated >= t.n) t.live = 0, c.job = S_IDLE, c.a = 255;
        return;
      }
      return;
    }
  }
}
inline void dish_step(Staff &d) {
  bool at = walk(d, 0.45f);
  if (d.job == 0) {  // wait at the sink, fetch the cart when there's something on it
    if (S->sink > 0 && at) {
      if (++d.t % 40 == 0) S->sink--, S->clean++;
      return;
    }
    if (S->cart > 0) d.job = 1, d.tx = CART_X + 1;
    else d.tx = SINK_X;
  } else if (at) {
    if (d.job == 1) S->sink += S->cart, S->cart = 0, d.carry = 4, d.job = 2, d.tx = SINK_X;
    else d.carry = 0, d.job = 0;
  }
}

inline void staff_count(int &ns, int &nc) {
  float h = hours();
  bool rush = (h >= 7 && h < 9.5f) || (h >= 11.5f && h < 13.5f) || (h >= 17 && h < 19.5f);
  ns = rush ? 3 : 2, nc = (h >= 1 && h < 6) ? 1 : 2;
}

inline void step() {
  float h = hours();
  int ns, nc;
  staff_count(ns, nc);
  for (int i = 0; i < NSRV; i++) {
    Staff &s = S->srv[i];
    if (i < ns && !s.on) s = {}, s.on = 1, s.x = DOOR_K + 4, s.tx = 100, s.job = S_IDLE, s.look = server_look(i), s.a = 255;
    if (i >= ns && s.on && s.job == S_IDLE && !s.carry) s.job = S_LEAVE, s.tx = 130;
  }
  for (int i = 0; i < NCOOK; i++) {
    Staff &c = S->cook[i];
    if (i < nc && !c.on) c = {}, c.on = 1, c.x = 165, c.tx = 130, c.job = S_IDLE, c.look = cook_look(), c.a = 255;
    if (i >= nc && c.on && c.job == S_IDLE && c.a == 255) c.job = S_LEAVE, c.tx = 165;
  }
  // arrivals, and never an empty room
  S->spawn_acc += parties_per_min(h) / 1200.0f;
  if (S->spawn_acc >= 1) S->spawn_acc -= 1 + frand() * 0.3f, new_party();
  int inside = 0;
  for (auto &q : S->pat) inside += q.live;
  if (inside == 0 && ++S->empty_t > 120) S->empty_t = 0, new_party();
  // parties
  for (int i = 0; i < NPARTY; i++) {
    Party &p = S->party[i];
    if (p.state == P_NONE) continue;
    if (p.state != P_EAT) p.t++;
    switch (p.state) {
      case P_IN:
      case P_WAIT: {
        int t = free_table(p.n);
        if (t >= 0) {
          p.table = t, p.state = P_SEAT;
          for (int k = 0; k < p.n; k++) S->table_party[t < NBOOTH ? t : t + k] = i + 1;
          for (auto &q : S->pat)
            if (q.live && q.party == i) {
              int x, y, d;
              bool b;
              if (t < NBOOTH) seat_pos(t, q.seat, x, y, d, b);
              else seat_pos(t + q.seat, 0, x, y, d, b);
              q.tx = x;
            }
        } else {
          p.state = P_WAIT;
          if (++p.wait > 4000) {  // gave up
            p.state = P_OUT;
            for (auto &q : S->pat)
              if (q.live && q.party == i) q.tx = -10 - q.seat * 4;
          }
        }
        break;
      }
      case P_SEAT: {
        bool all = true;
        for (auto &q : S->pat)
          if (q.live && q.party == i) {
            if (fabsf(q.x - q.tx) < 0.01f) q.sat = 1;
            all &= q.sat;
          }
        if (all) p.state = P_MENU, p.t = 0;
        break;
      }
      case P_MENU:
        if (p.t > 300 + p.n * 60) p.state = P_ORDER, p.t = 0;
        break;
      case P_FOOD:
      case P_EAT:
        if (p.coffee_due == 0 && --p.wait <= 0) p.coffee_due = 1;
        if (p.state == P_EAT && p.t > 0 && --p.t <= 0) p.state = P_DONE, p.t = 0;
        break;
      case P_DONE:  // up from the table to the register
        if (p.t > 120) {
          p.state = P_PAY, p.cash = 0;
          int nt = p.table < NBOOTH ? 1 : p.n;
          for (int k = 0; k < nt; k++) S->table_party[p.table + k] = 0, S->dirty[p.table + k] = p.table < NBOOTH ? p.n : 1;
          for (auto &q : S->pat)
            if (q.live && q.party == i) q.sat = 0, q.tx = REG_X - 2 + q.seat * 4;
        }
        break;
      case P_PAY:
        if (p.t > 6000) p.state = P_OUT;  // nobody came: leave the money on the counter
        break;
      case P_OUT: {
        bool any = false;
        for (auto &q : S->pat)
          if (q.live && q.party == i) {
            if (q.tx > -8) q.tx = -10 - q.seat * 4;
            if (q.x <= -8) q.live = 0;
            else any = true;
          }
        if (!any) p.state = P_NONE;
        break;
      }
    }
  }
  for (auto &q : S->pat) {
    if (!q.live || q.sat) continue;
    float d = q.tx - q.x, sp = q.look.kid ? 0.5f : 0.42f;
    q.x += fabsf(d) <= sp ? d : (d > 0 ? sp : -sp);
  }
  for (int i = 0; i < NSRV; i++)
    if (S->srv[i].on) server_step(S->srv[i], i);
  for (int i = 0; i < NCOOK; i++)
    if (S->cook[i].on) cook_step(S->cook[i], i);
  dish_step(S->dish);
  for (auto &g : S->grill)
    if (g.ticket >= 0 && g.t < 30000) g.t++;
  for (auto &f : S->fry)
    if (f.ticket >= 0 && f.t < 30000) f.t++;
  // cars going by outside
  for (auto &c : S->car) {
    if (!c.live) {
      if (rnd() % (dark() ? 900 : 300) == 0) {
        static const uint16_t P[6] = {rgb(200, 40, 40), rgb(40, 80, 160), rgb(230, 230, 230), rgb(40, 40, 40), rgb(230, 190, 40), rgb(60, 130, 90)};
        c.live = 1, c.dir = rnd() % 2 ? 1 : -1, c.x = c.dir > 0 ? -20 : 180, c.col = P[rnd() % 6];
      }
      continue;
    }
    c.x += c.dir * 0.8f;
    if (c.x < -30 || c.x > 190) c.live = 0;
  }
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  }
  memset(S, 0, sizeof(State));
  for (auto &g : S->grill) g.ticket = -1;
  for (auto &f : S->fry) f.ticket = -1;
  for (int k = 0; k < NPASS; k++) S->pass[k] = -1;
  S->clean = 24, S->key = -1, S->pie = 6;
  S->dish = {}, S->dish.on = 1, S->dish.x = SINK_X, S->dish.tx = SINK_X;
  S->dish.look = random_look(), S->dish.look.top = rgb(130, 130, 140), S->dish.look.hat = 0, S->dish.look.kid = 0;
  int ns, nc;
  staff_count(ns, nc);
  for (int i = 0; i < ns; i++) S->srv[i] = {}, S->srv[i].on = 1, S->srv[i].x = S->srv[i].tx = 60 + i * 20, S->srv[i].look = server_look(i), S->srv[i].a = 255, S->srv[i].job = S_IDLE;
  for (int i = 0; i < nc; i++) S->cook[i] = {}, S->cook[i].on = 1, S->cook[i].x = S->cook[i].tx = 118 + i * 12, S->cook[i].look = cook_look(), S->cook[i].a = 255, S->cook[i].job = S_IDLE;
  // a few in already: run the room on for a while
  int seed = 2 + (int) (parties_per_min(hours()) * 4);
  for (int k = 0; k < seed; k++) new_party();
  for (int k = 0; k < 2400; k++) frame_no++, step();
}

inline void tap(int x, int y) {
  (void) x, (void) y;
  new_party();
}

// ---- drawing
inline void draw_plate(int x, int y, int f, float left) {
  rect(x, y, 3, 1, rgb(250, 250, 250));
  if (left > 0) {
    uint16_t c = food_col(f, 1);
    put(x + 1, y - 1, c);
    if (left > 0.5f) put(x, y - 1, c), put(x + 2, y - 1, f == F_EGGS ? rgb(250, 250, 240) : c);
  }
}
inline void draw_staff(const Staff &s, bool behind_counter) {
  int x = (int) (s.x + 0.5f), d = s.dir ? 1 : -1;
  bool moving = fabsf(s.tx - s.x) > 0.01f;
  int fy = behind_counter && x >= 79 && x < 108 ? FY - 5 : FY;  // up on the duckboard behind the counter
  person(x, fy, s.look, d, moving, (int) frame_no + x * 2);
  {
    int hx = x + d * 3, hy = fy - 9;
    switch (s.carry) {
      case 1: rect(hx, hy - 1, 2, 3, rgb(250, 250, 250)); break;  // a ticket
      case 2: case 3: rect(hx - 1, hy, 4, 1, rgb(250, 250, 250)), put(hx, hy - 1, rgb(200, 140, 60)); if (s.carry == 3) rect(x - d * 3 - 1, hy, 4, 1, rgb(250, 250, 250)); break;
      case 4: rect(hx - 1, hy - 1, 4, 3, rgb(120, 120, 130)); break;  // bus tub
      case 5: rect(hx, hy - 2, 2, 3, rgb(80, 50, 30)), put(hx, hy - 3, rgb(240, 120, 30)); break;  // coffee pot
      case 6: rect(hx - 1, hy - 1, 3, 2, rgb(200, 90, 90)); break;
    }
  }
}

inline void draw() {
  int sky = sky_bucket();
  if (sky != S->key) S->key = sky, build_bg(sky);
  memcpy(px, bg, W * H * 2);
  bool night = sky == 0;
  // cars through the windows, then the mullions over them
  for (auto &c : S->car) {
    if (!c.live) continue;
    for (int y = 105; y < 110; y++)
      for (int x = 0; x < 14; x++) {
        int X = (int) c.x + x;
        if (!in_window(X, y)) continue;
        uint16_t col = c.col;
        if (y == 105 && (x < 3 || x > 10)) continue;
        if (y == 106 && x > 3 && x < 10) col = night ? rgb(30, 30, 40) : rgb(150, 190, 220);
        if (y == 109 && (x == 2 || x == 3 || x == 10 || x == 11)) col = rgb(20, 20, 20);
        px[y * W + X] = col;
      }
    if (night) {
      int fx = c.dir > 0 ? (int) c.x + 14 : (int) c.x - 1;
      if (in_window(fx, 107)) px[107 * W + fx] = rgb(255, 250, 200);
    }
  }
  // the neon: DINER, double size, with a glow and now and then a stutter
  {
    const char *t = "DINER";
    bool stutter = (frame_no % 997) < 12 && (frame_no / 3) % 2;
    uint16_t on = rgb(255, 80, 160), glow = night ? rgb(140, 40, 100) : rgb(110, 60, 90);
    for (int i = 0; t[i]; i++) {
      const uint8_t *g = glyph(t[i]);
      bool dim = stutter && i == 3;
      for (int r = 0; r < 7; r++)
        for (int k = 0; k < 5; k++)
          if (g[r] & (16 >> k)) {
            int x = 51 + i * 12 + k * 2, y = 8 + r * 2;
            if (!dim) {
              for (int gy = -1; gy <= 2; gy++)
                for (int gx = -1; gx <= 2; gx++)
                  if (px[(y + gy) * W + x + gx] == bg[(y + gy) * W + x + gx]) px[(y + gy) * W + x + gx] = mix(px[(y + gy) * W + x + gx], glow, 0.5f);
            }
            rect(x, y, 2, 2, dim ? rgb(90, 50, 70) : on);
          }
    }
    // a coffee cup in teal
    uint16_t teal = rgb(60, 230, 220);
    rect(111, 15, 6, 1, teal), rect(111, 16, 1, 4, teal), rect(116, 16, 1, 4, teal), rect(112, 20, 4, 1, teal), rect(110, 21, 8, 1, teal);
    put(117, 16, teal), put(118, 17, teal), put(117, 18, teal);
    int st = (frame_no / 15) % 3;
    put(112 + (st == 1), 12 - (st == 2), teal), put(114 - (st == 1), 11 + (st == 2), teal);

  }
  // wall clock hands, from the real time
  {
    float h = hours();
    float am = (h - floorf(h)) * 6.2832f, ah = fmodf(h, 12.0f) / 12.0f * 6.2832f;
    for (int k = 1; k <= 5; k++) put(94 + (int) roundf(k * sinf(am)), 78 - (int) roundf(k * cosf(am)), rgb(30, 30, 30));
    for (int k = 1; k <= 3; k++) put(94 + (int) roundf(k * sinf(ah)), 78 - (int) roundf(k * cosf(ah)), rgb(200, 40, 40));
  }
  // jukebox lights
  for (int k = 0; k < 6; k++) put(7 + k, 133 + (k % 2), (k + frame_no / 6) % 3 == 0 ? rgb(255, 230, 120) : ((k + frame_no / 6) % 3 == 1 ? rgb(120, 220, 255) : rgb(255, 100, 160)));
  // tickets on the rail
  int nt = 0;
  for (auto &t : S->tk)
    if (t.live == 1 && nt < 6) {
      int x = 101 + nt * 3;
      rect(x, 105, 2, 4, t.cook == 255 ? rgb(250, 250, 250) : rgb(250, 240, 200)), put(x, 105, rgb(220, 50, 50));
      nt++;
    }
  // the flat-top and the fryer
  for (int k = 0; k < NGRILL; k++) {
    Spot &g = S->grill[k];
    if (g.ticket < 0) continue;
    int x = 117 + k * 5;
    rect(x, 131, 3, 1, food_col(g.food, g.t / 700.0f));
    if (g.t > 330 && g.t < 360) put(x + 1, 130, food_col(g.food, g.t / 700.0f));  // the flip
    if ((frame_no + k * 7) % 24 < 3) put(x + 1, 129 - (int) ((frame_no + k * 7) % 24), rgb(220, 220, 220));  // steam
  }
  for (int k = 0; k < NFRY; k++)
    if (S->fry[k].ticket >= 0) {
      rect(138 + k * 3, 129, 2, 1, rgb(120, 120, 120));
      if ((frame_no + k) % 6 < 2) put(138 + k * 3 + (frame_no % 2), 129, rgb(250, 230, 150));  // bubbling
    }
  // the dish cart, clean plates, the sink
  for (int k = 0; k < std::min(S->cart, 5); k++) rect(112, 135 - k, 4, 1, rgb(220, 220, 214));
  for (int k = 0; k < std::min(S->clean / 3, 8); k++) rect(139, 128 - k, 4, 1, k % 2 ? rgb(226, 226, 222) : rgb(250, 250, 250));
  if (S->sink > 0 && frame_no % 20 < 4) put(147 + (frame_no / 20) % 3, 129, rgb(230, 230, 240));
  // plates in the pass
  for (int k = 0; k < NPASS; k++)
    if (S->pass[k] >= 0) draw_plate(101 + k * 3, 121, S->pass_food[k], 1);
  // the kitchen crew
  for (auto &c : S->cook)
    if (c.on) draw_staff(c, false);
  draw_staff(S->dish, false);
  // booths: the back seats, food on the tables, then the front seats
  for (int pass = 0; pass < 2; pass++)
    for (auto &q : S->pat) {
      if (!q.live || !q.sat) continue;
      Party &p = S->party[q.party];
      if (p.table >= NBOOTH) continue;
      int x, y, d;
      bool b;
      seat_pos(p.table, q.seat, x, y, d, b);
      if ((y < 136) != (pass == 0)) continue;
      seated(x, y, q.look, d, false);
    }
  for (int i = 0; i < NPARTY; i++) {
    Party &p = S->party[i];
    if (p.table >= NBOOTH || (p.state != P_EAT && p.state != P_FOOD && p.state != P_DONE)) continue;
    int b = booth_x(p.table);
    float left = p.state == P_EAT ? std::min(1.0f, p.t / 4200.0f) : (p.state == P_DONE ? 0 : 1);
    for (int k = 0; k < std::min((int) p.plates, 4); k++) draw_plate(b + 6 + (k % 2) * 6, 132 - (k / 2), p.food[k], left);
    put(b + 10, 132, rgb(240, 240, 240)), put(b + 10, 131, rgb(110, 70, 40));  // coffee
  }
  // dirty tables
  for (int t = 0; t < NBOOTH; t++)
    if (S->dirty[t])
      for (int k = 0; k < std::min((int) S->dirty[t], 3); k++) rect(booth_x(t) + 7 + k * 3, 132, 2, 1, rgb(210, 210, 200));
  // servers, the counter over them where they stand behind it
  for (auto &s : S->srv)
    if (s.on) draw_staff(s, true);
  for (int y = 133; y < 143; y++) memcpy(px + y * W + 78, bg + y * W + 78, 30 * 2);
  for (int t = NBOOTH; t < NTABLE; t++) {
    if (S->dirty[t]) rect(STOOL_X[t - NBOOTH] + 1, 132, 3, 1, rgb(210, 210, 200));
  }
  for (int s = 0; s < NSTOOL; s++) {
    int x = STOOL_X[s];
    rect(x - 2, 135, 5, 2, rgb(200, 40, 50)), rect(x, 137, 1, 5, rgb(170, 174, 180)), rect(x - 1, 142, 3, 1, rgb(120, 120, 126));
  }
  // counter customers, from behind
  for (auto &q : S->pat) {
    if (!q.live || !q.sat) continue;
    Party &p = S->party[q.party];
    if (p.table < NBOOTH) continue;
    int x = STOOL_X[p.table - NBOOTH + q.seat];
    if (p.plates > q.seat && (p.state == P_EAT || p.state == P_FOOD))
      draw_plate(x + 1, 132, p.food[q.seat], p.state == P_EAT ? std::min(1.0f, p.t / 4200.0f) : 1);
    seated(x, 135, q.look, 1, true);
    rect(x - 1, 136, 1, 3, q.look.legs), rect(x + 1, 136, 1, 3, q.look.legs);
  }
  // pie case on the counter
  rect(70 + 33, 128, 5, 5, rgb(190, 220, 230));
  for (int k = 0; k < 3; k++) put(104 + k, 131, rgb(230, 170, 80));
  // people on their feet: arriving, waiting, paying, going
  for (auto &q : S->pat) {
    if (!q.live || q.sat) continue;
    int x = (int) (q.x + 0.5f);
    bool moving = fabsf(q.tx - q.x) > 0.01f;
    person(x, FY, q.look, moving ? (q.tx > q.x ? 1 : -1) : 1, moving, (int) frame_no + x * 3);
  }
}
}  // namespace diner
}  // namespace diorama
