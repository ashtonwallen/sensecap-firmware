// Snowman: seven small animals in scarves come out of a cabin, pat a snowball together and roll it round the
// clearing. It grows with the fresh snow under it, so it takes more of them to push. The mouse rides on top, now and
// then somebody gets stuck to the ball and goes round with it. Two teams roll the other two balls, they lift and
// throw them up, fetch sticks, coal, a scarf, a carrot and a hat, and stand on each other to reach the head.
// Then they dance, go in at dusk, and at night the snowman hops up the hill to the ones built before.
// Everything here runs on its own clock, three to four minutes a round. The last five snowmen are kept.
// Tap: throws a snowball there. Whoever it hits falls over, and somebody throws one back at the glass.
#pragma once

namespace diorama {
namespace snowman {
static const float FK = 0.6f;  // depth along the ground is drawn at 0.6
static const int GY0 = 100, NC = 7, NBIG = 5, NROW = 5, NPUFF = 70, NFLAKE = 64, DOORX = 28, DOORY = 109;
enum { BEAR, BUNNY, FOX, PENGUIN, CAT, MOUSE, CHICK };
enum Act : uint8_t { IDLE, GO, WAIT, HOP, TAKE, PLACE, LEAP, ENTER, FLOP, DIZZY, ANGEL, THROW, PAT,
                     PUSH, RIDE, STUCK, HOLD, STACK, DANCE, BLIND, WAVE };
enum { E_OPEN, E_HAPPY, E_STRAIN, E_SHUT, E_DIZZY };
enum { A_DOWN, A_FWD, A_UP };
enum { I_NONE, I_STICK, I_COAL, I_SCARF, I_CARROT, I_HAT };
enum { P_ARML = 1, P_ARMR = 2, P_BTN1 = 4, P_BTN2 = 8, P_BTN3 = 16, P_SCARF = 32, P_NOSE = 64, P_EYEL = 128,
       P_EYER = 256, P_MOUTH = 512, P_HAT = 1024, P_ALL = 2047 };
enum { B_OFF, B_PAT, B_ROLL, B_HOME, B_DONE, B_HELD, B_AIR, B_HEAD, B_SET };
enum { MORNING, ROLL1, ROLL2, LIFT2, LIFT3, DRESS, FACE, PARTY, BEDTIME, NIGHT };

struct Task { uint8_t act; float x, y, z; int16_t n, arg; };
struct Critter {
  float x, y, z, sx, sy, sz, ang, sq, walk, lean;
  Task now, q[6];
  int16_t t, blink, expr_t, sq_t;
  uint8_t act, qn, expr, arms, item;
  int8_t dir;
  bool back, inside;
};
struct Ball {
  float x, y, z, vx, vy, vz, r, goal, ux, uy, wx, wy, hx, hy, R[9], phi;
  int team[NBIG], nteam, t, stuck, alone;
  int8_t stuck_dir;
  uint8_t st;
  bool side, gag, slip;
};
struct Man {
  float r[3], R[3][9];
  uint8_t built, hat, scarf;
  int parts;
};
struct Small { Man m; float x, y, s; int hop; float fx, fy, tx, ty, fs, ts; bool on; };
struct Puff { float x, y, vx, vy; int16_t life; uint8_t kind; };  // kind 0 snow, 1 heart, 2 star, 3 sweat
struct Flake { float x, y, v, w; };
struct Shot { float x0, y0, x1, y1, r0, r1; int t, n; bool on, glass; };
struct Splat { int x, y, t; uint32_t seed; bool on; };

inline Critter cr[NC];
inline Ball ball[3];
inline Man man;
inline Small row[NROW + 1];
inline Puff puffs[NPUFF];
inline Flake flakes[NFLAKE];
inline Shot shots[4];
inline Splat splats[3];
inline uint8_t phase, lift_t;
inline int pt, round_no = 0, leader = 0, lift_n, man_sq, hat_wig, face_t;
inline float mx = 84, my = 133, tod = 3, tod_to = 3, sway = 0, look_x = 0;
inline float hatx, haty, hatz, hvx, hvz;
inline bool hat_fly = false, ready = false, cabin_lit = true, missed = false, waving = false;
inline uint16_t *bg = nullptr, *base = nullptr;
inline uint8_t *pack = nullptr;  // trodden snow, 0 fresh to 255, from row GY0 down
inline uint16_t LR[32], LG[64], LB[32], sky[GY0];
inline float lut_tod = -1;
static const uint16_t SKYKEY = 1, KEY = 0xF81F;

// ---- light: every colour goes through a table for the time of day ------------------------------------------------
inline uint16_t T(uint16_t c) { return LR[c >> 11] | LG[(c >> 5) & 63] | LB[c & 31]; }
inline void dot(int x, int y, uint16_t c) { put(x, y, T(c)); }
inline void box(int x, int y, int w, int h, uint16_t c) { rect(x, y, w, h, T(c)); }
inline void soft(int x, int y, uint16_t c, float a) { blend(x, y, T(c), a); }
inline void set_light() {  // tod: 0 day, 1 low sun, 2 dusk, 3 night
  if (fabsf(lut_tod - tod) < 0.012f) return;
  lut_tod = tod;
  static const float M[4][3] = {{1, 1, 1}, {1.0f, 0.89f, 0.83f}, {0.66f, 0.6f, 0.8f}, {0.36f, 0.45f, 0.7f}};
  static const uint8_t TOP[4][3] = {{142, 190, 230}, {112, 140, 198}, {52, 52, 108}, {10, 14, 42}};
  static const uint8_t LOW[4][3] = {{226, 238, 248}, {255, 204, 150}, {214, 126, 140}, {44, 60, 112}};
  int a = std::min(2, (int) tod);
  float f = tod - a, m[3];
  for (int k = 0; k < 3; k++) m[k] = M[a][k] + (M[a + 1][k] - M[a][k]) * f;
  for (int i = 0; i < 32; i++) LR[i] = (uint16_t) ((int) (i * m[0] + 0.5f) << 11), LB[i] = (uint16_t) (i * m[2] + 0.5f);
  for (int i = 0; i < 64; i++) LG[i] = (uint16_t) ((int) (i * m[1] + 0.5f) << 5);
  for (int y = 0; y < GY0; y++) {
    float t = std::min(1.0f, y / 84.0f), c[3];
    for (int k = 0; k < 3; k++) {
      float p = TOP[a][k] + (TOP[a + 1][k] - TOP[a][k]) * f, q = LOW[a][k] + (LOW[a + 1][k] - LOW[a][k]) * f;
      c[k] = p + (q - p) * t * t;
    }
    sky[y] = rgb((uint8_t) c[0], (uint8_t) c[1], (uint8_t) c[2]);
  }
}

// ---- the clearing ------------------------------------------------------------------------------------------------
inline float ease(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3 - 2 * t); }
inline float ground_top(int x) { return 97 - 11 * ease((x - 62) / 62.0f) + 0.8f * sinf(x * 0.13f); }
inline uint32_t hash2(int x, int y) {
  uint32_t h = (uint32_t) x * 374761393u + (uint32_t) y * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
inline uint8_t packed(int x, int y) { return x < 0 || x >= W || y < GY0 || y >= H ? 0 : pack[(y - GY0) * W + x]; }
inline void gpaint(int x, int y) {  // one pixel of snow from how trodden it is
  if (x < 0 || x >= W || y < GY0 || y >= H) return;
  int p = packed(x, y), up = packed(x, y - 1), dn = packed(x, y + 1);
  uint16_t c = base[(y - GY0) * W + x];
  if (p) c = mix(c, rgb(178, 198, 230), p / 255.0f);
  if (up > p + 26) c = mix(c, rgb(255, 255, 255), 0.75f);        // the near lip of a groove catches the light
  else if (dn > p + 26) c = mix(c, rgb(150, 174, 214), 0.45f);   // the far lip is in shade
  bg[y * W + x] = c;
}
inline void press(float fx, float fy, int amt) {
  int x = (int) roundf(fx), y = (int) roundf(fy);
  if (x < 0 || x >= W || y < GY0 + 5 || y >= H) return;
  uint8_t &p = pack[(y - GY0) * W + x];
  if (amt <= p) return;
  p = (uint8_t) std::min(255, amt);
  gpaint(x, y), gpaint(x, y - 1), gpaint(x, y + 1);
}
inline void press_oval(float cx, float cy, float rx, float ry, int amt) {
  for (int y = (int) -ry - 1; y <= ry + 1; y++)
    for (int x = (int) -rx - 1; x <= rx + 1; x++) {
      float d = x * x / (rx * rx) + y * y / (ry * ry);
      if (d <= 1) press(cx + x, cy + y, (int) (amt * (1 - 0.35f * d)));
    }
}
inline void snow_over(int n) {  // fresh snow fills the tracks, a few pixels at a time
  for (int i = 0; i < n; i++) {
    int x = rnd() % W, y = GY0 + rnd() % (H - GY0);
    uint8_t &p = pack[(y - GY0) * W + x];
    if (!p) continue;
    p = p > 9 ? p - 9 : 0;
    gpaint(x, y), gpaint(x, y - 1), gpaint(x, y + 1);
  }
}

inline void bput(int x, int y, uint16_t c) { if (x >= 0 && y >= 0 && x < W && y < H) bg[y * W + x] = c; }
inline void bbox(int x, int y, int w, int h, uint16_t c) {
  for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) bput(i, j, c);
}
inline void pine(int cx, int by, int h, float far) {
  uint16_t dark = mix(rgb(34, 78, 70), rgb(170, 194, 214), far), lit = mix(rgb(58, 112, 90), rgb(186, 206, 222), far);
  uint16_t snow = mix(rgb(244, 248, 255), rgb(214, 226, 240), far), shade = mix(rgb(186, 204, 232), rgb(196, 210, 230), far);
  bbox(cx - 1, by - 3, h > 24 ? 3 : 2, 4, mix(rgb(96, 66, 50), rgb(170, 190, 210), far));
  int tiers = h > 26 ? 4 : 3, th = (h - 3) / tiers;
  for (int k = tiers - 1; k >= 0; k--) {
    int top = by - h + k * th, hh = th + (k < tiers - 1 ? 3 : 1);
    float w1 = h * 0.17f + k * h * 0.075f;
    for (int r = 0; r < hh; r++) {
      float w = (k ? 1.5f : 0.2f) + (w1 - (k ? 1.5f : 0.2f)) * r / (hh - 1);
      for (int x = (int) -w; x <= (int) w; x++) {
        uint16_t c = x < -w * 0.2f ? lit : dark;
        float cover = hh * (0.42f + 0.16f * sinf(x * 1.3f + k * 2 + cx));
        if (r < cover) c = x > w * 0.35f ? shade : snow;
        if (r == hh - 1 && ((x + cx) & 1)) continue;
        bput(cx + x, top + r, c);
      }
    }
  }
}
inline void make_bg() {
  for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) bg[y * W + x] = SKYKEY;
  // a far range: each peak lit from the left, with rock showing through on the steep faces
  static const int16_t PK[8][3] = {{-6, 46, 70}, {20, 38, 62}, {45, 50, 80}, {70, 34, 58}, {98, 44, 70}, {122, 31, 60}, {148, 43, 66}, {170, 38, 70}};
  for (int x = 0; x < W; x++) {
    for (int y = 28; y < H; y++) {
      int who = -1;
      float most = 0;
      for (int i = 0; i < 8; i++) {
        float jag = 1.6f * sinf(x * 0.9f + i) + 1.2f * sinf(x * 0.37f + i * 2), in = (y - PK[i][1]) - fabsf((float) (x - PK[i][0])) * PK[i][2] * 0.0125f - jag * 0.5f;
        if (in > most) most = in, who = i;
      }
      if (who < 0) continue;
      float dx = x - PK[who][0], ridge = 2.5f * sinf(y * 0.55f + who) + 1.5f * sinf(y * 0.23f);
      bool shade = dx > ridge, rock = most > 2 && sinf((x + y * (shade ? -0.9f : 0.9f)) * 0.62f + who * 2) > 0.55f + 0.5f * sinf(y * 0.5f + x * 0.11f);
      uint16_t c = shade ? rgb(178, 198, 230) : rgb(240, 245, 254);
      if (rock) c = shade ? rgb(140, 160, 200) : rgb(182, 198, 226);
      bput(x, y, mix(c, rgb(206, 220, 241), std::clamp((y - 40) / 36.0f, 0.0f, 0.9f)));
    }
    float b = 77 - 4 * sinf(x * 0.033f + 2) - 2 * sinf(x * 0.09f);
    for (int y = (int) b; y < H; y++) bput(x, y, rgb(204, 218, 239));
  }
  for (int i = 0; i < 34; i++) {  // the far wood
    uint32_t h = hash2(i, 77);
    int x = (int) (i * 5 + h % 4) - 3;
    pine(x, (int) ground_top(std::clamp(x, 0, W - 1)) + 1 - (int) (h >> 5) % 3, 13 + (h >> 9) % 8, 0.62f - 0.1f * ((h >> 14) % 3));
  }
  for (int x = 0; x < W; x++)
    for (int y = (int) ground_top(x); y < H; y++) {  // the snow
      float d = y - ground_top(x), roll = sinf(x * 0.045f + y * 0.09f) + 0.6f * sinf(x * 0.09f - y * 0.05f);
      uint16_t c = mix(rgb(222, 232, 248), rgb(240, 245, 253), std::min(1.0f, d / 26));
      c = mix(c, rgb(216, 227, 246), std::clamp(0.25f + roll * 0.25f, 0.0f, 0.6f));
      if (d < 1.2f) c = rgb(250, 252, 255);
      uint32_t h = hash2(x, y);
      if (h % 47 == 0) c = rgb(255, 255, 255);
      else if (h % 61 == 0) c = rgb(212, 224, 244);
      bput(x, y, c);
    }
  pine(-1, 104, 46, 0), pine(55, 100, 24, 0.18f), pine(68, 101, 38, 0), pine(83, 97, 19, 0.3f), pine(159, 96, 40, 0.05f);
  // the cabin: logs, a snowy roof, two windows and a door
  for (int y = 80; y < 108; y++)
    for (int x = 7; x < 50; x++) {
      int k = (y - 80) % 4;
      bput(x, y, k == 3 ? rgb(92, 58, 42) : k == 0 ? rgb(178, 122, 82) : rgb(152, 100, 66));
    }
  for (int y = 80; y < 108; y += 4)
    for (int e = 0; e < 2; e++) bbox(e ? 48 : 6, y, 3, 3, rgb(206, 158, 110)), bput(e ? 49 : 7, y + 1, rgb(140, 92, 62));
  bbox(37, 50, 7, 14, rgb(150, 96, 86)), bbox(36, 48, 9, 3, rgb(246, 250, 255));
  for (int y = 52; y < 64; y += 3) bbox(37, y, 7, 1, rgb(118, 74, 68));
  for (int y = 59; y < 82; y++) {  // the roof, thick with snow
    int k = y - 59, l = 12 - (int) (k * 0.45f), r = 45 + (int) (k * 0.45f);
    if (k < 2) l += 2 - k, r -= 2 - k;
    for (int x = l; x <= r; x++) {
      uint16_t c = k > 18 ? rgb(176, 196, 228) : mix(rgb(252, 254, 255), rgb(220, 231, 248), k / 22.0f);
      if (k > 3 && k < 18 && hash2(x, y) % 37 == 0) c = rgb(208, 222, 244);
      bput(x, y, c);
    }
  }
  for (int x = 3; x < 55; x++)
    for (int i = 0, n = (hash2(x, 5) % 5 < 2) ? 1 + hash2(x, 6) % 3 : 0; i < n; i++) bput(x, 82 + i, rgb(206, 226, 250));
  for (int s = 0; s < 2; s++) {
    int x = s ? 38 : 11;
    bbox(x - 1, 87, 9, 11, rgb(98, 62, 44)), bbox(x, 88, 7, 8, rgb(150, 186, 212));
    bbox(x + 3, 88, 1, 8, rgb(98, 62, 44)), bbox(x, 91, 7, 1, rgb(98, 62, 44)), bbox(x - 1, 96, 9, 2, rgb(246, 250, 255));
  }
  bbox(22, 88, 13, 20, rgb(98, 62, 44)), bbox(23, 89, 11, 19, rgb(196, 74, 62));
  bbox(28, 89, 1, 19, rgb(160, 54, 48)), bbox(31, 99, 1, 2, rgb(250, 214, 110));
  for (int a = 0; a < 24; a++) bput(28 + (int) roundf(3 * cosf(a * 0.26f)), 93 + (int) roundf(3 * sinf(a * 0.26f)), a % 5 ? rgb(60, 130, 80) : rgb(250, 90, 80));
  bbox(19, 108, 19, 2, rgb(206, 220, 242));
  for (int y = GY0; y < H; y++) memcpy(base + (y - GY0) * W, bg + y * W, W * 2);
}

// ---- the animals: drawn into a small canvas facing right, then put on the screen turned, flipped or squashed ------
static const int CW = 32, CH = 40, CX = 15, FOOT = 36;
inline uint16_t cv[CW * CH];
inline void cput(int x, int y, uint16_t c) { if (x >= 0 && y >= 0 && x < CW && y < CH) cv[y * CW + x] = c; }
inline void cbox(int x, int y, int w, int h, uint16_t c) { for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) cput(i, j, c); }
inline void cblob(float cx, float cy, float rx, float ry, uint16_t c) {
  for (int y = (int) (cy - ry); y <= cy + ry; y++)
    for (int x = (int) (cx - rx); x <= cx + rx; x++) {
      float a = (x - cx) / rx, b = (y - cy) / ry;
      if (a * a + b * b <= 1) cput(x, y, c);
    }
}
struct Head { const char *const *px; uint8_t w, h, e1, e2, ey; };
// o outline, m fur, s shade, l light, p pink, k nose, b beak
static const char *const H_BEAR[] = {"..oo.....oo..", ".ommo...ommo.", ".ompooooopmo.", ".oommmmmmmoo.", ".ommmmmmmmmo.",
                                     "ommmmmmmmmmmo", "ommmmmmmmmmmo", "ommmmmmmmmmmo", "ommmmmlkkllmo", "ommmmmllllmmo",
                                     ".osmmmmmmmso.", "..ooooooooo.."};
static const char *const H_BUNNY[] = {"...oo...oo...", "..omoo.ommo..", "..ompo.ompo..", "..ompo.ompo..", "..ompo.ompo..",
                                      "..omoooommo..", "..ommmmmmoo..", ".ommmmmmmmmo.", "ommmmmmmmmmmo", "ommmmmmmmmmmo",
                                      "ommmmmmmmmmmo", "ommmmmmppmmmo", "ommmmmllllmmo", ".osmmmmmmmso.", "..ooooooooo.."};
static const char *const H_FOX[] = {".o.........o.", ".oo.......oo.", ".omo.....omo.", ".ompoooooomo.", ".ommmmmmmmmo.",
                                    "ommmmmmmmmmmo", "ommmmmmmmmmmo", "olmmmmmmmmmlo", "ollmmmllllmlo", ".ollllllkklo.",
                                    ".oolllllllo..", "...ooooooo..."};
static const char *const H_PENGUIN[] = {"....ooooo....", "..oommmmmoo..", ".ommmmmmmmmo.", ".ommllmmllmo.", "ommlllllllllo",
                                        "ommlllllllllo", "ommlllllllllo", "ommllllbbbllo", "omsmllllbbllo", ".osmmlllllmo.",
                                        "..ooooooooo.."};
static const char *const H_CAT[] = {".oo.......oo.", ".omo.....omo.", ".ompooooopmo.", ".ommmsmsmmmo.", ".ommmsmsmmmo.",
                                    "ommmmmmmmmmmo", "ommmmmmmmmmmo", "osmmmmmmmmmso", "ommmmmlpplmmo", "osmmmmllllmso",
                                    ".osmmmmmmmso.", "..ooooooooo.."};
static const char *const H_MOUSE[] = {".oo...oo.", "ommo.ommo", "opmoooopo", ".ommmmmo.", "ommmmmmmo", "ommmmmmmo",
                                      "ommmmmmpo", ".osmmmso.", "..ooooo.."};
static const char *const H_CHICK[] = {"...oo....", "..ommoo..", ".ommmmmo.", "ommmmmmmo", "ommmmmmmo", "ommmmmbbb",
                                      ".osmmmbo.", "..ooooo.."};
static const Head HEADS[NC] = {{H_BEAR, 13, 12, 4, 9, 6}, {H_BUNNY, 13, 15, 4, 9, 9}, {H_FOX, 13, 12, 4, 9, 6},
                               {H_PENGUIN, 13, 11, 4, 9, 5}, {H_CAT, 13, 12, 4, 9, 6}, {H_MOUSE, 9, 9, 3, 6, 4},
                               {H_CHICK, 9, 8, 3, 6, 3}};
struct Fur { uint16_t m, o, s, l, p, scarf, scarf2; };
static const Fur FUR[NC] = {
    {rgb(178, 122, 82), rgb(96, 60, 44), rgb(150, 98, 64), rgb(240, 214, 178), rgb(232, 166, 142), rgb(222, 58, 56), rgb(250, 226, 214)},
    {rgb(246, 226, 214), rgb(160, 118, 116), rgb(222, 194, 186), rgb(255, 248, 244), rgb(250, 160, 172), rgb(40, 168, 164), rgb(206, 244, 236)},
    {rgb(242, 142, 62), rgb(140, 66, 38), rgb(212, 112, 46), rgb(255, 244, 230), rgb(250, 190, 160), rgb(66, 124, 220), rgb(220, 234, 255)},
    {rgb(66, 82, 128), rgb(28, 34, 62), rgb(48, 60, 98), rgb(252, 252, 255), rgb(250, 190, 190), rgb(248, 200, 62), rgb(255, 240, 190)},
    {rgb(156, 164, 184), rgb(80, 84, 108), rgb(122, 128, 152), rgb(244, 246, 250), rgb(246, 160, 170), rgb(154, 92, 204), rgb(236, 218, 250)},
    {rgb(206, 196, 204), rgb(112, 98, 114), rgb(180, 168, 180), rgb(240, 234, 240), rgb(250, 168, 184), rgb(240, 88, 122), rgb(255, 222, 230)},
    {rgb(255, 224, 98), rgb(188, 128, 38), rgb(240, 196, 70), rgb(255, 244, 190), rgb(252, 150, 110), rgb(74, 184, 116), rgb(222, 250, 226)}};
static const uint16_t BEAK = rgb(248, 156, 48), EYE = rgb(34, 26, 34), BLUSH = rgb(250, 150, 150);

inline void eye(int x, int y, int expr, bool left, bool small) {
  if (expr == E_OPEN) {
    cbox(x, y, small ? 1 : 2, 2, EYE);
    if (!small) cput(x, y, rgb(255, 255, 255));
  } else if (expr == E_SHUT) {
    cbox(x, y + 1, small ? 1 : 2, 1, EYE);
  } else if (small) {
    cput(x, y + (expr == E_HAPPY ? 0 : 1), EYE);
    if (expr == E_HAPPY) cput(x - 1, y + 1, EYE);
  } else if (expr == E_HAPPY) {
    cput(x - 1 + !left, y + 1, EYE), cput(x + !left, y, EYE), cput(x + 1 + !left, y + 1, EYE);
  } else if (expr == E_STRAIN) {
    int a = left ? x : x + 1, b = left ? x + 1 : x;
    cput(a, y - 1, EYE), cput(b, y, EYE), cput(a, y + 1, EYE);
  } else {
    cput(x - 1 + !left, y - 1, EYE), cput(x + 1 + !left, y - 1, EYE), cput(x + !left, y, EYE);
    cput(x - 1 + !left, y + 1, EYE), cput(x + 1 + !left, y + 1, EYE);
  }
}
inline void compose(int k, const Critter &c) {
  const Fur &f = FUR[k];
  const Head &h = HEADS[k];
  bool big = k < NBIG;
  for (auto &p : cv) p = KEY;
  int stride = ((int) floorf(c.walk)) & 3, lean = (int) roundf(c.lean);
  bool moving = c.act == GO || c.act == PUSH || c.act == RIDE || c.act == HOLD || c.act == DANCE || c.act == BLIND;
  int breathe = !moving && ((frame_no + k * 17) / 14) % 2;
  int hb = (big ? 28 : 32) + (lean > 1 ? 1 : 0) + breathe, hx = CX - h.w / 2 + lean;  // the head's last row, first column
  uint16_t foot = k == PENGUIN || k == CHICK ? BEAK : f.o;
  // tail
  if (k == FOX) {
    int w = (frame_no / 8) % 2;
    cblob(CX - 7, 30 - w, 4, 3.2f, f.o), cblob(CX - 7, 30 - w, 3, 2.2f, f.m), cblob(CX - 10, 29 - w, 1.5f, 1.5f, f.l);
  } else if (k == CAT) {
    int w = (int) roundf(1.4f * sinf(frame_no * 0.12f));
    for (int i = 0; i < 6; i++) cbox(CX - 7 - (i > 2), 32 - i, 2, 1, i & 1 ? f.s : f.m), cput(CX - 8 - (i > 2) + (i > 4 ? w : 0), 32 - i, f.o);
  } else if (k == BUNNY) {
    cblob(CX - 6, 32, 2.2f, 2.2f, f.o), cblob(CX - 6, 32, 1.2f, 1.2f, f.l);
  } else if (k == MOUSE) {
    for (int i = 0; i < 5; i++) cput(CX - 4 - i, 34 - (i > 2) - (int) (frame_no / 10 + i) % 2, f.p);
  }
  // feet
  int lf = moving && stride == 1, rf = moving && stride == 3, sh = moving ? (stride == 1 ? 1 : stride == 3 ? -1 : 0) : 0;
  if (big) cbox(CX - 4 + sh, FOOT - 1 - lf, 3, 2, foot), cbox(CX + 2 - sh, FOOT - 1 - rf, 3, 2, foot);
  else cbox(CX - 2 + sh, FOOT - lf, 2, 1, foot), cbox(CX + 1 - sh, FOOT - rf, 2, 1, foot);
  // raised arms go behind the head
  if (c.arms == A_UP) {
    int a = big ? 7 : 5, top = big ? 20 : 27, w = c.act == WAVE || c.act == DANCE || c.act == HOP ? (frame_no / 5) % 2 : 0;
    for (int s = -1; s <= 1; s += 2) {
      cbox(CX + s * a - (s < 0 ? 1 : 0) + lean, top + (s > 0 ? w : 0), 2, big ? 9 : 5, f.o);
      cbox(CX + s * a - (s < 0 ? 0 : 0) + lean, top + 1 + (s > 0 ? w : 0), 1, big ? 8 : 4, f.m);
    }
  }
  // body
  if (big) {
    cblob(CX, 30.5f, 5.6f, 5, f.o), cblob(CX, 30.5f, 4.6f, 4, f.m);
    if (!c.back) cblob(CX + 1, 32, 2.6f, 2.6f, f.l);
    cbox(CX - 4 + lean / 2, 28, 9, 2, f.scarf), cput(CX - 2 + lean / 2, 29, f.scarf2), cput(CX + 2 + lean / 2, 29, f.scarf2);
    int fl = (frame_no / 6 + k) % 3 - 1;
    if (moving) cbox(CX - 8, 29, 4, 2, f.scarf), cput(CX - 9, 29 + fl, f.scarf), cput(CX - 8, 30, f.scarf2);
    else cbox(CX - 4, 30, 2, 4, f.scarf), cbox(CX - 4, 33, 2, 1, f.scarf2);
  } else {
    cblob(CX, 33, 3.7f, 3.2f, f.o), cblob(CX, 33, 2.7f, 2.2f, f.m);
    cbox(CX - 2, 32, 5, 1, f.scarf), cbox(CX - (moving ? 5 : 3), 32, 2, moving ? 1 : 3, f.scarf);
  }
  // head
  for (int r = 0; r < h.h; r++)
    for (int i = 0; i < h.w; i++) {
      char q = h.px[r][i];
      if (q == '.') continue;
      uint16_t col = q == 'o' ? f.o : q == 'm' ? f.m : q == 's' ? f.s : q == 'l' ? f.l : q == 'p' ? f.p : q == 'k' ? EYE : BEAK;
      if (c.back && r > 3 && q != 'o' && q != 's') col = f.m;
      cput(hx + i, hb - h.h + 1 + r, col);
    }
  int hy = hb - h.h + 1;
  if (!c.back) {
    int e = c.expr == E_OPEN && c.blink < 3 ? (int) E_SHUT : c.expr;
    eye(hx + h.e1, hy + h.ey, e, true, !big), eye(hx + h.e2, hy + h.ey, e, false, !big);
    if (big) cbox(hx + h.e1 - 2, hy + h.ey + 2, 2, 1, BLUSH), cbox(hx + h.e2 + 1, hy + h.ey + 2, 2, 1, BLUSH);
    else if (k == CHICK) cput(hx + 2, hy + h.ey + 2, BLUSH);
  }
  if (k == PENGUIN || k == CHICK) {  // woolly hats
    int w = big ? 9 : 5, x = CX - w / 2 + lean, y = hy - (big ? 1 : 0);
    uint16_t a = k == PENGUIN ? rgb(226, 66, 74) : rgb(74, 150, 226);
    cbox(x + 1, y - 1, w - 2, big ? 3 : 2, a), cbox(x, y + 1, w, big ? 2 : 1, rgb(252, 244, 236));
    cbox(CX - 1 + lean, y - (big ? 4 : 3), big ? 3 : 2, big ? 3 : 2, rgb(252, 244, 236));
  }
  if (c.arms == A_FWD) {
    int y = big ? 28 + (frame_no / 6 + k) % 2 : 32;
    cbox(CX + 3 + lean, y, big ? 5 : 3, 2, f.m), cbox(CX + 3 + lean, y + 2, big ? 5 : 3, 1, f.o), cbox(CX + (big ? 8 : 6) + lean, y, 1, 2, f.o);
  } else if (c.arms == A_DOWN) {
    if (big) cbox(CX - 5, 30, 1, 3, f.o), cbox(CX + 5, 30, 1, 3, f.o), cbox(CX + 4, 30, 1, 3, f.m), cbox(CX + 4, 33, 1, 1, f.o);
  }
}
// ang turns it clockwise about canvas row `pivot`; sq squeezes it towards that row.
inline void stamp(float sx, float sy, int dir, float ang, float sq, int pivot) {
  int ix = (int) roundf(sx), iy = (int) roundf(sy);
  if (ang == 0 && sq == 1) {
    for (int y = 0; y < CH; y++)
      for (int x = 0; x < CW; x++)
        if (cv[y * CW + x] != KEY) dot(ix + (x - CX) * dir, iy + y - FOOT, cv[y * CW + x]);
    return;
  }
  float c = cosf(ang), s = sinf(ang);
  iy += pivot - FOOT;
  for (int v = -34; v <= 34; v++)
    for (int u = -34; u <= 34; u++) {
      float lx = (c * u + s * v) * dir, ly = (-s * u + c * v) / sq;
      int x = CX + (int) roundf(lx), y = pivot + (int) roundf(ly);
      if (x >= 0 && y >= 0 && x < CW && y < CH && cv[y * CW + x] != KEY) dot(ix + u, iy + v, cv[y * CW + x]);
    }
}
inline void shadow(float x, float y, float rx, float a) {
  float ry = std::max(1.2f, rx * 0.36f);
  for (int v = (int) -ry; v <= ry; v++)
    for (int u = (int) -rx; u <= rx; u++)
      if (u * u / (rx * rx) + v * v / (ry * ry) <= 1) soft((int) roundf(x) + u, (int) roundf(y) + v, rgb(128, 152, 204), a);
}

// ---- snow: balls and snowmen -------------------------------------------------------------------------------------
inline void orient(float *R) { for (int i = 0; i < 9; i++) R[i] = i % 4 == 0; }
inline void spin(float *R, float ax, float az) {  // roll: about x (towards us), then about the view axis (sideways)
  float cx = cosf(ax), sx = sinf(ax), cz = cosf(az), sz = sinf(az);
  for (int j = 0; j < 3; j++) {
    float a = R[j], b = R[3 + j], c = R[6 + j];
    float b1 = cx * b - sx * c, c1 = sx * b + cx * c;
    R[j] = cz * a - sz * b1, R[3 + j] = sz * a + cz * b1, R[6 + j] = c1;
  }
  float n = sqrtf(R[0] * R[0] + R[1] * R[1] + R[2] * R[2]);  // keep it a rotation
  for (int j = 0; j < 3; j++) R[j] /= n;
  float d = R[0] * R[3] + R[1] * R[4] + R[2] * R[5];
  for (int j = 0; j < 3; j++) R[3 + j] -= d * R[j];
  n = sqrtf(R[3] * R[3] + R[4] * R[4] + R[5] * R[5]);
  for (int j = 0; j < 3; j++) R[3 + j] /= n;
  R[6] = R[1] * R[5] - R[2] * R[4], R[7] = R[2] * R[3] - R[0] * R[5], R[8] = R[0] * R[4] - R[1] * R[3];
}
inline void orb(float cx, float cy, float r, const float *R, float q = 1) {
  float ry = r * q, rx = r * (2 - q);
  for (int y = (int) ceilf(cy - ry); y <= cy + ry; y++)
    for (int x = (int) ceilf(cx - rx); x <= cx + rx; x++) {
      float nx = (x - cx) / rx, ny = (cy - y) / ry, d2 = nx * nx + ny * ny;
      if (d2 > 1) continue;
      float nz = sqrtf(1 - d2), l = 0.5f + 0.5f * (-0.5f * nx + 0.66f * ny + 0.56f * nz);
      if (r > 4) {
        int a = (int) ((R[0] * nx + R[3] * ny + R[6] * nz + 1) * 3.7f), b = (int) ((R[1] * nx + R[4] * ny + R[7] * nz + 1) * 3.7f),
            c = (int) ((R[2] * nx + R[5] * ny + R[8] * nz + 1) * 3.7f);
        l += ((int) (hash2(a + 11 * c, b) & 15) - 8) * 0.006f;
      }
      l = ease((l - 0.12f) * 1.25f);
      uint16_t col = mix(rgb(150, 176, 222), rgb(254, 255, 255), l);
      float edge = sqrtf(d2) * r;
      if (edge > r - 1.1f) col = mix(col, rgb(126, 152, 204), ny > 0.2f ? 0.45f : 0.7f);
      dot(x, y, col);
    }
  // leaves, needles and bits of grass it has picked up; they show it turning
  static const float SP[12][3] = {{0.6f, 0.5f, 0.62f}, {-0.7f, 0.3f, 0.65f}, {0.1f, -0.8f, 0.59f}, {-0.3f, -0.4f, -0.87f}, {0.9f, -0.2f, -0.39f}, {-0.5f, 0.85f, -0.17f},
                                  {0.35f, 0.1f, -0.93f}, {-0.95f, -0.25f, 0.18f}, {0.2f, 0.95f, 0.24f}, {0.65f, -0.7f, 0.3f}, {-0.15f, 0.15f, 0.98f}, {-0.6f, -0.75f, 0.28f}};
  static const uint16_t SC[4] = {rgb(190, 110, 60), rgb(96, 136, 96), rgb(140, 166, 210), rgb(140, 166, 210)};
  for (int i = 0; i < 12 && i < (int) (r * 0.9f) - 1; i++) {
    const float *s = SP[i];
    float x = R[0] * s[0] + R[1] * s[1] + R[2] * s[2], y = R[3] * s[0] + R[4] * s[1] + R[5] * s[2], z = R[6] * s[0] + R[7] * s[1] + R[8] * s[2];
    if (z < 0.2f) continue;
    int px_ = (int) roundf(cx + x * rx * 0.97f), py_ = (int) roundf(cy - y * ry * 0.97f);
    dot(px_, py_, SC[i % 4]);
    if (i % 4 != 1) dot(px_ + 1, py_, SC[i % 4]);
    if (i % 4 == 0 && r > 9) dot(px_, py_ + 1, SC[0]);
  }
}
inline void line(float x0, float y0, float x1, float y1, uint16_t c) {
  int n = (int) std::max(fabsf(x1 - x0), fabsf(y1 - y0)) + 1;
  for (int i = 0; i <= n; i++) dot((int) roundf(x0 + (x1 - x0) * i / n), (int) roundf(y0 + (y1 - y0) * i / n), c);
}
static const uint16_t WOOL[6] = {rgb(222, 58, 56), rgb(40, 150, 110), rgb(66, 124, 220), rgb(246, 176, 48), rgb(154, 92, 204), rgb(240, 110, 150)};
inline void hat(float x, float y, float s, int kind, int wool) {  // y is the brim
  auto B = [&](float a, float b, float w, float h, uint16_t c) {
    box((int) roundf(x + a * s), (int) roundf(y + b * s), std::max(1, (int) roundf(w * s)), std::max(1, (int) roundf(h * s)), c);
  };
  if (kind == 0) {  // top hat
    B(-5, -10, 10, 10, rgb(52, 50, 66)), B(-5, -10, 2, 8, rgb(88, 86, 108)), B(-5, -3, 10, 2, WOOL[wool]), B(-8, -1, 16, 2, rgb(44, 42, 56));
  } else if (kind == 1) {  // woolly hat
    B(-6, -4, 12, 4, WOOL[wool]), B(-5, -6, 10, 2, WOOL[wool]), B(-3, -7, 6, 1, WOOL[wool]);
    B(-7, -1, 14, 2, rgb(252, 244, 236)), B(-2, -10, 4, 3, rgb(252, 244, 236));
  } else if (kind == 2) {  // bucket
    B(-5, -8, 10, 2, rgb(150, 164, 186)), B(-6, -6, 12, 4, rgb(126, 142, 168)), B(-7, -2, 14, 2, rgb(168, 182, 204)), B(-4, -7, 2, 5, rgb(190, 202, 220));
  } else {  // straw hat
    B(-5, -6, 10, 6, rgb(240, 204, 116)), B(-4, -7, 8, 1, rgb(240, 204, 116)), B(-5, -3, 10, 2, WOOL[wool]), B(-9, -1, 18, 2, rgb(226, 184, 92));
  }
}
struct Centres { float y1, x2, y2, x3, y3, top; };
inline Centres centres(const Man &m, float x, float y, float s, float q, float lean) {
  Centres c;
  c.y1 = y - m.r[0] * 0.9f * s * q;
  c.x2 = x + lean, c.y2 = c.y1 - (m.r[0] + m.r[1]) * 0.8f * s * q;
  c.x3 = x + lean * 2, c.y3 = c.y2 - (m.r[1] + m.r[2]) * 0.8f * s * q;
  c.top = m.built >= 3 ? c.y3 - m.r[2] * s : m.built == 2 ? c.y2 - m.r[1] * s : c.y1 - m.r[0] * s;
  return c;
}
inline void draw_man(const Man &m, float x, float y, float s, float q, float lean, int look, int eyes, float wave) {
  if (!m.built) return;
  Centres c = centres(m, x, y, s, q, lean);
  const uint16_t wood = rgb(112, 76, 54), coal = rgb(40, 40, 54);
  orb(x, c.y1, m.r[0] * s, m.R[0], q);
  if (m.built > 1) orb(c.x2, c.y2, m.r[1] * s, m.R[1], q);
  for (int k = -1; k <= 1; k += 2) {
    if (!(m.parts & (k < 0 ? P_ARML : P_ARMR))) continue;
    float ax = c.x2 + k * m.r[1] * 0.8f * s, ay = c.y2 - 2 * s, up = k < 0 ? 7 : 7 + wave * 5;
    float bx = ax + k * (12 - (k > 0 ? wave * 3 : 0)) * s, by = ay - up * s;
    line(ax, ay, bx, by, wood);
    if (s > 0.7f) line(ax, ay + 1, (ax + bx) / 2, (ay + by) / 2 + 1, wood), line(bx - k * 4, by + 3, bx - k * 3, by - 1, wood);
    line(bx - k * 3 * s, by + 2 * s, bx + k * 1 * s, by + 2 * s, wood), line(bx, by, bx + k * 1 * s, by - 3 * s, wood);
  }
  int bs = s > 0.7f ? 2 : 1;
  for (int k = 0; k < 3; k++)
    if (m.parts & (P_BTN1 << k)) box((int) roundf(c.x2 - bs / 2.0f), (int) roundf(c.y2 + (5 - k * 4.5f) * s), bs, bs, coal);
  if (m.built > 2) orb(c.x3, c.y3, m.r[2] * s, m.R[2], q);
  if (m.parts & P_SCARF) {
    float nx = (c.x2 + c.x3) / 2, ny = c.y3 + m.r[2] * 0.72f * s, hw = m.r[2] * 0.86f * s;
    int h = std::max(1, (int) roundf(3 * s));
    for (int i = (int) -hw; i <= (int) hw; i++) {
      int dy = (int) roundf(1.6f * s * (1 - (i * i) / (hw * hw + 0.1f)));
      box((int) roundf(nx) + i, (int) ny + dy, 1, h, (i & 3) == 0 && s > 0.7f ? rgb(255, 248, 240) : WOOL[m.scarf]);
    }
    box((int) roundf(nx + hw * 0.35f), (int) ny + h, std::max(1, (int) roundf(4 * s)), (int) roundf(8 * s), WOOL[m.scarf]);
    if (s > 0.7f) box((int) roundf(nx + hw * 0.35f), (int) ny + h + 6, 4, 1, rgb(255, 248, 240));
  }
  float fx = c.x3 + look * 1.5f * s, fy = c.y3;
  for (int k = -1; k <= 1; k += 2)
    if (m.parts & (k < 0 ? P_EYEL : P_EYER)) {
      int ex = (int) roundf(fx + k * 3.4f * s - bs / 2.0f), ey = (int) roundf(fy - 3 * s);
      if (eyes == 1) box(ex, ey + bs - 1, bs, 1, coal);
      else {
        box(ex, ey, bs, bs + (s > 0.7f), coal);
        if (s > 0.7f) dot(ex, ey, rgb(210, 220, 240));
      }
    }
  if (m.parts & P_MOUTH)
    for (int k = -2; k <= 2; k++) {
      if (s < 0.7f && (k & 1)) continue;
      dot((int) roundf(fx + k * 1.7f * s), (int) roundf(fy + (5.2f - 0.5f * k * k) * s), coal);
    }
  if (m.parts & P_NOSE) {
    int n = (int) roundf(7 * s), d = look < 0 ? -1 : 1;
    for (int i = 0; i < n; i++) {
      dot((int) roundf(fx) + d * i, (int) roundf(fy), rgb(250, 140, 44));
      if (i < n * 0.6f && s > 0.7f) dot((int) roundf(fx) + d * i, (int) roundf(fy) + 1, rgb(224, 104, 30));
    }
  }
  if (m.parts & P_HAT) hat(c.x3 + (&m == &man && hat_wig ? sinf(hat_wig * 1.3f) * 1.5f : 0), c.y3 - m.r[2] * 0.66f * s, s, m.hat, (m.scarf + 2) % 6);
}

// ---- particles ---------------------------------------------------------------------------------------------------
inline void puff(float x, float y, int n, int kind = 0, float sp = 1) {
  for (auto &p : puffs) {
    if (n <= 0) return;
    if (p.life > 0) continue;
    float a = frange(0, 6.28f);
    p = {x + frange(-2, 2), y + frange(-1, 1), cosf(a) * frange(0.2f, 1.1f) * sp, -fabsf(sinf(a)) * frange(0.3f, 1.3f) * sp, (int16_t) (10 + rnd() % 12), (uint8_t) kind};
    if (kind == 1) p.vx *= 0.3f, p.vy = -0.45f, p.life = 34;
    if (kind == 2) p.life = 16;
    n--;
  }
}
inline void step_puffs() {
  for (auto &p : puffs) {
    if (p.life <= 0) continue;
    p.life--, p.x += p.vx, p.y += p.vy;
    if (p.kind == 0 || p.kind == 3) p.vy += 0.09f;
    if (p.kind == 1) p.vx = 0.3f * sinf(p.life * 0.3f);
  }
  float heavy = phase == NIGHT ? 1.7f : 1;
  for (auto &f : flakes) {
    f.y += f.v * heavy, f.w += 0.04f, f.x += 0.22f * sinf(f.w) - 0.1f * heavy;
    if (f.y > H) f.y = -2, f.x = frange(0, W + 10);
    if (f.x < -2) f.x += W + 2;
  }
  for (auto &s : splats) if (s.on && ++s.t > 84) s.on = false;
}

// ---- what each animal does ---------------------------------------------------------------------------------------
inline void begin(Critter &c, const Task &k) {
  c.now = k, c.act = k.act, c.t = 0, c.sx = c.x, c.sy = c.y, c.sz = c.z;
  c.back = false, c.ang = 0;
  if (k.act != PUSH && k.act != RIDE) c.lean = 0;
}
inline void act(Critter &c, uint8_t a, int n = 0, float x = 0, float y = 0, float z = 0, int arg = 0) { begin(c, {a, x, y, z, (int16_t) n, (int16_t) arg}); }
inline void then(Critter &c, uint8_t a, int n = 0, float x = 0, float y = 0, float z = 0, int arg = 0) {
  if (c.qn < 6) c.q[c.qn++] = {a, x, y, z, (int16_t) n, (int16_t) arg};
}
inline void go(Critter &c, float x, float y) { then(c, GO, 0, x, y); }
inline void drop(Critter &c) { c.qn = 0, c.arms = A_DOWN, c.item = I_NONE, c.z = 0, c.ang = 0, c.sq = 1, c.act = IDLE, c.t = 0, c.back = false; }
inline void mood(Critter &c, int e, int n) { c.expr = e, c.expr_t = n; }
inline bool idle(const Critter &c) { return c.act == IDLE && !c.qn && !c.inside; }
__attribute__((always_inline)) inline bool breakable(const Critter &c) { return c.act == IDLE || c.act == GO || c.act == WAIT || c.act == HOP || c.act == PUSH || c.act == DANCE || c.act == WAVE; }
inline void interrupt(Critter &c, const Task &k) {  // do this first, then carry on
  bool queued = c.act == GO || c.act == WAIT || c.act == HOP || c.act == WAVE;
  if (queued && c.qn < 6) {
    for (int i = c.qn; i > 0; i--) c.q[i] = c.q[i - 1];
    c.q[0] = c.now, c.qn++;
  }
  begin(c, k);
}
inline bool walk_to(Critter &c, float tx, float ty, float sp, bool steer = true) {  // true once there
  float dx = tx - c.x, dy = (ty - c.y) / FK, d = sqrtf(dx * dx + dy * dy);
  if (d <= sp) {
    c.x = tx, c.y = ty;
    return true;
  }
  float ux = dx / d, uy = dy / d;
  if (steer) {  // round the snowman and the balls, along the tangent, and not through each other
    auto round = [&](float ox, float oy, float rad) {
      float ex = ox - c.x, ey = (oy - c.y) / FK, e = sqrtf(ex * ex + ey * ey) + 0.01f;
      float gx = tx - ox, gy = (ty - oy) / FK;
      rad = std::min(rad, sqrtf(gx * gx + gy * gy) - 0.5f);
      float off = ex * uy - ey * ux;  // how far to one side of the centre this line passes
      if (rad < 3 || ex * ux + ey * uy <= 0 || e > d + rad || fabsf(off) >= rad) return;
      float a = atan2f(ey, ex) + (off > 0 ? 1 : -1) * (e > rad ? asinf(rad / e) : 1.5708f + (rad - e) * 0.2f);
      ux = cosf(a), uy = sinf(a);
    };
    for (auto &b : ball) if (b.st >= B_ROLL && b.st <= B_DONE) round(b.x, b.y, b.r + 5);
    if (man.built) round(mx, my, man.r[0] + 6);
    if (d > 10 && c.t < 200)
      for (auto &o : cr)
        if (&o != &c && !o.inside && o.z < 4) {
          float ex = c.x - o.x, ey = (c.y - o.y) / FK, e2 = ex * ex + ey * ey;
          if (e2 < 80 && e2 > 0.01f) ux += ex / e2, uy += ey / e2;
        }
    float n = sqrtf(ux * ux + uy * uy) + 0.01f;
    ux /= n, uy /= n;
  }
  c.x += ux * sp, c.y += uy * sp * FK;
  c.y = std::clamp(c.y, 106.0f, 174.0f);
  if (fabsf(ux) > 0.25f) c.dir = ux > 0 ? 1 : -1;
  c.back = uy < -0.85f;
  float w0 = c.walk;
  c.walk += 0.32f * sp / 0.8f;
  c.z = fabsf(sinf(c.walk * 1.5708f)) * 1.6f;
  if (floorf(w0 / 2) != floorf(c.walk / 2)) press(c.x + (((int) c.walk / 2) & 1 ? 2 : -2), c.y, 120);
  return false;
}
inline void shoot(float x0, float y0, float x1, float y1, float r0, float r1, int n, bool glass) {
  for (auto &s : shots)
    if (!s.on) {
      s = {x0, y0, x1, y1, r0, r1, 0, n, true, glass};
      return;
    }
}
inline void set_part(int p) {
  man.parts |= p;
  Centres c = centres(man, mx, my, 1, 1, 0);
  float x = mx, y = c.y3;
  if (p & (P_BTN1 | P_BTN2 | P_BTN3)) y = c.y2;
  if (p == P_ARML) x = mx - man.r[1] - 3, y = c.y2 - 4;
  if (p == P_ARMR) x = mx + man.r[1] + 3, y = c.y2 - 4;
  puff(x, y, 5, 2);
  man_sq = 5;
}
inline void step_critter(int k) {
  Critter &c = cr[k];
  if (c.expr_t > 0 && --c.expr_t == 0) c.expr = E_OPEN;
  if (--c.blink < 0) c.blink = 30 + rnd() % 90;
  if (c.sq_t > 0 && --c.sq_t == 0) c.sq = 1;
  if (c.act == IDLE && c.qn) {
    Task n = c.q[0];
    for (int i = 1; i < c.qn; i++) c.q[i - 1] = c.q[i];
    c.qn--;
    begin(c, n);
  }
  c.t++;
  float f = c.now.n > 0 ? (float) c.t / c.now.n : 1;
  switch (c.act) {
    case IDLE:
      c.z = 0, c.arms = c.item ? A_UP : A_DOWN;
      if (!c.inside && rnd() % 90 == 0) c.dir = -c.dir;
      if (!c.inside && rnd() % 160 == 0) act(c, HOP, 1);
      break;
    case GO:
      c.arms = c.item ? A_UP : A_DOWN;
      if (walk_to(c, c.now.x, c.now.y, k < NBIG ? 1.05f : 0.95f) || c.t > 420) c.act = IDLE, c.z = 0;
      break;
    case WAIT:
      c.z = 0;
      if (c.t >= c.now.n) c.act = IDLE;
      break;
    case HOP: {
      int p = c.t % 11;
      c.z = 5.5f * sinf(p / 11.0f * 3.1416f);
      c.arms = A_UP;
      if (c.expr == E_OPEN) mood(c, E_HAPPY, 12);
      if (c.t >= c.now.n * 11) c.act = IDLE, c.z = 0;
      break;
    }
    case WAVE:
      c.arms = A_UP, mood(c, E_HAPPY, 3);
      if (c.t >= c.now.n) c.act = IDLE;
      break;
    case TAKE:
      c.sq = c.t < 5 ? 0.85f : 1;
      if (c.t >= 8) c.item = c.now.arg, c.act = IDLE, c.sq = 1;
      break;
    case PLACE: {  // a jump of height z; at the top the part is on
      c.z = c.now.z * sinf(std::min(1.0f, f) * 3.1416f), c.arms = A_UP;
      c.dir = mx > c.x + 2 ? 1 : mx < c.x - 2 ? -1 : c.dir;
      if (c.t == c.now.n / 2) {
        set_part(c.now.arg);
        if (!(c.now.arg & (P_BTN1 | P_BTN2))) c.item = I_NONE;
      }
      if (f >= 1) c.act = IDLE, c.z = 0, puff(c.x, c.y, 3), mood(c, E_HAPPY, 20);
      break;
    }
    case LEAP: {
      float h = std::max(c.sz, c.now.z) + 9, g = std::min(1.0f, f);
      c.x = c.sx + (c.now.x - c.sx) * g, c.y = c.sy + (c.now.y - c.sy) * g;
      c.z = c.sz + (c.now.z - c.sz) * g + 4 * (h - (c.sz + c.now.z) / 2) * g * (1 - g);
      c.arms = A_UP;
      if (fabsf(c.now.x - c.sx) > 2) c.dir = c.now.x > c.sx ? 1 : -1;
      if (c.now.arg == 1) c.ang = -c.dir * 6.2832f * g;  // a somersault
      if (f >= 1) {
        c.ang = 0, c.act = c.now.z > 1 ? STACK : IDLE, c.z = c.now.z, c.t = 0;
        c.sq = 0.8f, c.sq_t = 4;
        if (c.now.z < 1) puff(c.x, c.y, 6);
      }
      break;
    }
    case ENTER:
      c.inside = true;
      if (c.t >= c.now.n && c.now.n >= 0) {
        c.inside = false, c.item = c.now.arg, c.act = IDLE;
        c.x = DOORX + frange(-2, 2), c.y = DOORY;
      }
      break;
    case FLOP: {  // face down in the snow, then up again and a shake
      int lie = c.now.n;
      c.z = 0;
      if (c.t <= 7) c.ang = c.dir * 1.5708f * c.t / 7.0f, c.arms = A_UP;
      if (c.t == 7) puff(c.x + c.dir * 8, c.y, 10), press_oval(c.x + c.dir * 10, c.y, 9, 3, 170), mood(c, E_STRAIN, lie);
      if (c.t > lie) c.ang = c.dir * 1.5708f * std::max(0.0f, 1 - (c.t - lie) / 6.0f), c.arms = A_DOWN;
      if (c.t > lie + 6 && (c.t & 1)) c.dir = -c.dir, puff(c.x, c.y - 14, 1);
      if (c.t > lie + 16) c.act = IDLE, c.ang = 0, c.dir = -c.dir;
      break;
    }
    case ANGEL:  // on its back, flapping
      c.z = 0, c.ang = c.t < 7 ? -c.dir * 1.5708f * c.t / 7 : -c.dir * 1.5708f, c.arms = (c.t / 6) & 1 ? A_UP : A_DOWN, mood(c, E_HAPPY, 3);
      if (c.t == 8) puff(c.x, c.y, 8);
      if (c.t > 10) press_oval(c.x - c.dir * 9, c.y - 1, 11, 4, 120 + c.t);
      if (c.t > c.now.n) c.act = IDLE, c.ang = 0, act(c, HOP, 2);
      break;
    case DIZZY:
      c.z = 0, mood(c, E_DIZZY, 3), c.lean = 2 * sinf(c.t * 0.25f), c.arms = A_DOWN;
      c.x += 0.35f * sinf(c.t * 0.12f);
      if (c.t >= c.now.n) c.act = IDLE, c.lean = 0;
      break;
    case THROW:  // at the glass, from wherever it is
      c.z = 0, c.arms = A_UP, mood(c, E_HAPPY, 14);
      if (c.t == 12) shoot(c.x, c.y - 22, frange(34, 126), frange(34, 110), 2, 11, 11, true), c.z = 3;
      if (c.t > 22) c.act = IDLE;
      break;
    case PAT:
      c.arms = A_FWD, c.lean = 2, c.sq = (c.t / 5) & 1 ? 0.88f : 1;
      break;
    default: break;  // the rest are moved by whoever set them
  }
}

// ---- rolling -----------------------------------------------------------------------------------------------------
inline void new_ball(int i, float x, float y, float goal, float hx, float hy) {
  Ball &b = ball[i];
  b = Ball();
  b.st = B_PAT, b.x = x, b.y = y, b.r = 1, b.goal = goal, b.hx = hx, b.hy = hy, b.ux = x < 80 ? 1 : -1, b.uy = 0;
  b.stuck = -1, b.side = x < 80, orient(b.R);
}
inline void waypoint(int i) {
  Ball &b = ball[i];
  if (i == 0) b.wx = b.side ? frange(122, 134) : frange(26, 40), b.wy = frange(117, 151);
  if (i == 1) b.wx = b.side ? frange(118, 132) : frange(26, 40), b.wy = frange(149, 155);   // in front of the first ball
  if (i == 2) b.wx = b.side ? frange(118, 132) : frange(48, 58), b.wy = frange(112, 117);   // behind it
  b.side = !b.side;
}
inline void slot(const Ball &b, int i, int n, float &x, float &y) {  // where pusher i of n stands
  float lat = (i - (n - 1) / 2.0f) * 8.5f, R = b.r * 0.92f + 6.5f, back = sqrtf(std::max(R * R - lat * lat, R * R * 0.3f));
  x = b.x - b.ux * back - b.uy * lat, y = b.y + (-b.uy * back + b.ux * lat) * FK;
}
inline void follow(Critter &c, float x, float y, float sp) {
  if (walk_to(c, x, y, sp, fabsf(x - c.x) > 10)) c.z = 0;
}
inline void free_stuck(Ball &b) {
  if (b.stuck < 0) return;
  Critter &c = cr[b.stuck];
  c.sq = 1, c.ang = 0, c.y = b.y, c.z = 6;
  act(c, LEAP, 16, std::clamp(c.x - b.stuck_dir * 16.0f, 8.0f, 152.0f), b.y + 2, 0, 1);
  then(c, DIZZY, 46);
  puff(c.x, c.y - 8, 10);
  b.stuck = -1;
}
inline void roll(int i) {
  Ball &b = ball[i];
  b.t++;
  if (b.st == B_PAT) {  // the first of the team pats a little one together
    Critter &c = cr[b.team[0]];
    if (c.act != PAT) {
      if (idle(c)) {
        if (fabsf(c.x - (b.x - b.ux * 8)) + fabsf(c.y - b.y) < 2) act(c, PAT), c.dir = b.ux > 0 ? 1 : -1, b.t = 0;
        else go(c, b.x - b.ux * 8, b.y);
      }
      return;
    }
    b.r = 1 + 2 * std::min(1.0f, b.t / 34.0f);
    if (b.t % 10 == 5) puff(b.x, b.y - 2, 2);
    if (b.t > 40) b.st = B_ROLL, c.sq = 1, c.act = IDLE, waypoint(i);
    return;
  }
  if (b.st != B_ROLL && b.st != B_HOME) return;
  int want = std::min(b.nteam, b.r < 5 ? 1 : b.r < 7.5f ? 2 : b.r < 11 ? 3 : 4), here = 0, n = 0;
  for (int k = 0; k < want; k++) if (b.team[k] != b.stuck) n++;
  for (int k = 0, s = 0; k < want; k++) {
    if (b.team[k] == b.stuck) continue;
    Critter &c = cr[b.team[k]];
    if (idle(c)) act(c, PUSH);
    if (c.act == PUSH) {
      float x, y;
      slot(b, s, n, x, y);
      float d = fabsf(x - c.x) + fabsf(y - c.y) / FK;
      follow(c, x, y, d > 14 ? 1.5f : 1.15f);
      if (d < 7) {
        here++;
        c.dir = fabsf(b.ux) > 0.2f ? (b.ux > 0 ? 1 : -1) : c.dir, c.back = b.uy < -0.85f;
        c.arms = A_FWD, c.lean = b.r < 6 ? 3 : 2, c.walk += 0.1f;
        mood(c, b.r > 9 && (b.t / 20 + k) % 3 ? E_STRAIN : E_OPEN, 4);
        if (b.r > 11 && rnd() % 60 == 0) puff(c.x + c.dir * 2, c.y - 18, 1, 3);
      } else c.arms = A_DOWN, c.lean = 0;
      if (b.st == B_ROLL && b.r > 7 && b.stuck < 0 && !b.slip && rnd() % 260 == 0) b.slip = true, act(c, FLOP, 26);
    }
    s++;
  }
  float v = (0.95f - b.r * 0.022f) * std::min(1.0f, (float) here / std::max(1, n - (b.stuck >= 0))) * (0.72f + 0.28f * sinf(b.t * 0.32f));
  b.alone = here ? 0 : b.alone + 1;
  if (!here && b.alone < 100) return;
  if (!here) v = 0.35f;  // never let it stand about for long
  if (b.st == B_ROLL && b.r >= b.goal && (i != 2 || b.x > mx + 16)) b.st = B_HOME, b.wx = b.hx, b.wy = b.hy, free_stuck(b);
  float dx = b.wx - b.x, dy = (b.wy - b.y) / FK, d = sqrtf(dx * dx + dy * dy);
  if (d < (b.st == B_HOME ? 1.2f : 5)) {
    if (b.st == B_HOME) {
      b.x = b.hx, b.y = b.hy, b.st = B_DONE;
      puff(b.x - b.r * 0.6f, b.y, 7), puff(b.x + b.r * 0.6f, b.y, 7);
      for (int k = 0; k < b.nteam; k++) if (cr[b.team[k]].act == PUSH) drop(cr[b.team[k]]), act(cr[b.team[k]], HOP, 2);
      return;
    }
    waypoint(i);
    return;
  }
  float want_a = atan2f(dy, dx), a = atan2f(b.uy, b.ux), da = remainderf(want_a - a, 6.2832f), lim = b.st == B_HOME && d < 20 ? 0.3f : 0.075f;
  a += std::clamp(da, -lim, lim);
  b.ux = cosf(a), b.uy = sinf(a);
  if (b.st == B_HOME) v = std::min(v, d);
  float fresh = 1 - packed((int) (b.x + b.ux * b.r * 0.6f), (int) (b.y + b.uy * b.r * 0.4f)) / 255.0f;
  b.x += b.ux * v, b.y += b.uy * v * FK;
  spin(b.R, b.uy * v / b.r, -b.ux * v / b.r);
  press_oval(b.x, b.y, std::max(1.5f, b.r * 0.55f), std::max(1.0f, b.r * 0.3f), 200);
  if (b.r < b.goal) b.r = std::min(b.goal + 0.01f, b.r + v * (0.014f + 0.024f * fresh));
  if (b.stuck < 0 && !b.gag && i == 0 && b.st == B_ROLL && b.r > 9.5f && here > 2 && fabsf(dx) > b.r * 6.6f && fabsf(b.ux) > 0.9f) {
    b.stuck = b.team[1 + rnd() % 2], b.gag = true, b.phi = 0, b.stuck_dir = b.ux > 0 ? 1 : -1;
    act(cr[b.stuck], STUCK);
    puff(cr[b.stuck].x, cr[b.stuck].y - 8, 6);
  }
  if (b.stuck >= 0) {  // round it goes: up the back, over the top, down the front and under
    Critter &c = cr[b.stuck];
    b.phi += v / b.r;
    float s = sinf(b.phi), px_ = -cosf(b.phi) * b.stuck_dir, under = ease((-s - 0.35f) / 0.55f);
    c.arms = A_UP, mood(c, b.phi > 3.2f ? E_DIZZY : E_STRAIN, 3);
    c.dir = b.stuck_dir, c.sq = 1 - 0.8f * under, c.ang = atan2f(px_, s);
    c.x = b.x + px_ * (b.r - 1), c.y = b.y + (s < 0.2f && b.phi > 3 ? -0.2f : 0.2f), c.z = b.r + s * (b.r - 1);
    if (under > 0.9f) press_oval(b.x, b.y, b.r * 0.7f, b.r * 0.35f, 255);
    if (b.phi > 6.2f) free_stuck(b);
  }
}
inline void ride(Critter &c, Ball &b) {  // log-rolling on top of it
  if (b.st != B_ROLL && b.st != B_HOME) {
    if (c.act == RIDE) act(c, LEAP, 14, std::clamp(b.x + 22.0f * (b.x < 80 ? 1 : -1), 10.0f, 150.0f), b.y + 5, 0), then(c, HOP, 2);
    return;
  }
  if (c.act == RIDE) {
    c.x = b.x, c.y = b.y + 0.3f, c.z = 2 * b.r - 1.5f, c.walk += 0.3f, c.dir = b.ux > 0 ? -1 : 1, c.back = false;
    c.arms = (b.t / 40) % 3 == 0 ? A_UP : A_DOWN, c.lean = sinf(b.t * 0.2f);
    if (b.stuck >= 0) {  // over whoever is coming round
      float u = (b.phi - 1.5708f) / 0.8f;
      if (fabsf(u) < 1) c.z += 22 * (1 - u * u), mood(c, E_STRAIN, 3), c.arms = A_UP;
    }
  } else if (idle(c) && b.r > 7) {
    if (fabsf(c.x - b.x) < b.r + 16 && fabsf(c.y - b.y) < 16) act(c, LEAP, 14, b.x + b.ux * 6, b.y + 0.3f, 2 * b.r - 1.5f);
    else go(c, b.x + b.ux * (b.r + 8), b.y + 6);
  } else if (c.act == STACK) act(c, RIDE);
  else if (c.act == GO && b.r > 7 && fabsf(c.x - b.x) < b.r + 12 && fabsf(c.y - b.y) < 12) c.qn = 0, c.act = IDLE;
}
inline void tag_along(Critter &c, Ball &b, float gap) {  // waddles after it
  if (!idle(c) && c.act != DANCE) return;
  float x = std::clamp(b.x - b.ux * (b.r + gap), 8.0f, 152.0f), y = std::clamp(b.y - b.uy * (b.r + gap) * FK + 3, 110.0f, 156.0f);
  float d = fabsf(x - c.x) + fabsf(y - c.y);
  if (c.act != DANCE && d > 9) act(c, DANCE);
  if (c.act == DANCE) {
    c.arms = (frame_no / 30) % 3 == 0 ? A_UP : A_DOWN;
    if (walk_to(c, x, y, d > 26 ? 1.1f : 0.7f) || d < 3) c.act = IDLE, c.z = 0;
  }
}
inline void play(int k) {  // nothing to push yet
  Critter &c = cr[k];
  if (!idle(c) || rnd() % 40) return;
  float ox = ball[0].st == B_OFF ? mx : ball[0].x;
  int r = rnd() % 5;
  if (r == 0) act(c, ANGEL, 64);
  else if (r == 1) act(c, HOP, 2), c.dir = ox > c.x ? 1 : -1;
  else if (r == 2) c.dir = ox > c.x ? 1 : -1, act(c, WAVE, 24);
  else go(c, std::clamp(c.x + frange(-26, 26), 14.0f, 146.0f), std::clamp(c.y + frange(-9, 9), 114.0f, 152.0f));
}

// ---- lifting -----------------------------------------------------------------------------------------------------
inline void carriers(Ball &b, bool under, bool walking) {
  for (int k = 0; k < b.nteam; k++) {
    Critter &c = cr[b.team[k]];
    if (c.act != HOLD) continue;
    float o = b.nteam == 1 ? 0 : (k / (float) (b.nteam - 1) * 2 - 1);
    float x = b.x + o * (under ? b.r * 0.85f : b.r + 5), y = b.y + (k & 1 ? 2.5f : -2.0f);
    c.x += std::clamp(x - c.x, -1.5f, 1.5f), c.y += std::clamp(y - c.y, -1.0f, 1.0f);
    c.arms = under ? A_UP : A_FWD, c.lean = 0, c.z = 0;
    if (!under) c.dir = b.x > c.x ? 1 : -1;
    if (walking) c.walk += 0.3f, c.dir = mx > c.x ? 1 : -1;
  }
}
inline float seat(int i) {  // how high the bottom of ball i sits on the ones below
  Man m = man;
  m.r[i] = ball[i].r, m.built = i + 1;
  Centres c = centres(m, mx, my, 1, 1, 0);
  return my - (i == 1 ? c.y2 : c.y3) - ball[i].r;
}
inline bool lift(int i) {  // true when it is on
  Ball &b = ball[i];
  float side = b.hx < mx ? -1 : 1, tx = mx + side * (man.r[0] + b.r + 5), ty = my + 3;
  lift_n++;
  if (lift_t == 0) {  // gather round
    int near = 0;
    for (int k = 0; k < b.nteam; k++) {
      Critter &c = cr[b.team[k]];
      float o = k / (float) (b.nteam - 1) * 2 - 1, x = b.x + o * (b.r + 5), y = b.y + (k & 1 ? 2.5f : -2.0f);
      if (idle(c)) {
        if (fabsf(c.x - x) + fabsf(c.y - y) < 3) act(c, HOLD);
        else go(c, x, y);
      }
      near += c.act == HOLD;
    }
    if (near == b.nteam || lift_n > 220) {
      for (int k = 0; k < b.nteam; k++) if (cr[b.team[k]].act != HOLD) drop(cr[b.team[k]]), act(cr[b.team[k]], HOLD);
      lift_t = 1, lift_n = 0, b.st = B_HELD;
    }
  } else if (lift_t == 1) {  // it won't budge, and then it does
    carriers(b, false, false);
    for (int k = 0; k < b.nteam; k++) mood(cr[b.team[k]], E_STRAIN, 3), cr[b.team[k]].sq = (lift_n / 4) & 1 ? 0.88f : 1;
    b.z = (lift_n / 2) & 1;
    if (lift_n > 30) lift_t = 2, lift_n = 0;
  } else if (lift_t == 2) {
    for (int k = 0; k < b.nteam; k++) cr[b.team[k]].sq = 1;
    carriers(b, lift_n > 5, false);
    b.z = 19 * ease(lift_n / 16.0f);
    if (lift_n > 20) lift_t = 3, lift_n = 0;
  } else if (lift_t == 3) {  // carry it over, wobbling
    float dx = tx - b.x, dy = ty - b.y;
    b.x += std::clamp(dx, -0.55f, 0.55f), b.y += std::clamp(dy, -0.3f, 0.3f);
    b.z = 19 + sinf(lift_n * 0.3f);
    carriers(b, true, true);
    if (fabsf(dx) + fabsf(dy) < 0.5f) lift_t = 4, lift_n = 0;
  } else if (lift_t == 4) {  // one, two, three
    carriers(b, true, false);
    float p = fabsf(sinf(lift_n * 0.21f));
    b.z = 19 - 4 * p;
    for (int k = 0; k < b.nteam; k++) cr[b.team[k]].sq = p > 0.6f ? 0.85f : 1, mood(cr[b.team[k]], E_OPEN, 3);
    if (lift_n > 44) {
      for (int k = 0; k < b.nteam; k++) cr[b.team[k]].sq = 1;
      bool miss = i == 2 && !missed && rnd() % 5 < 3;
      missed = missed || miss;
      float n = miss ? 26 : 22, g = 0.3f, z1 = miss ? 15 : seat(i);
      Critter &v = cr[b.team[1]];
      b.vx = ((miss ? v.x : mx) - b.x) / n, b.vy = ((miss ? v.y + 0.2f : my + 0.2f) - b.y) / n, b.vz = (z1 - b.z) / n + 0.5f * g * n;
      b.st = B_AIR, b.goal = z1, b.t = miss ? 1 : 0, lift_t = 5, lift_n = 0;
    }
  } else if (lift_t == 5) {  // in the air
    b.x += b.vx, b.y += b.vy, b.vz -= 0.3f, b.z += b.vz;
    spin(b.R, 0, -b.vx / b.r);
    for (int k = 0; k < b.nteam; k++) cr[b.team[k]].z = lift_n < 7 ? 3 * sinf(lift_n * 0.45f) : 0;
    if (b.vz < 0 && b.z <= b.goal) {
      if (b.t) {  // on somebody's head
        b.st = B_HEAD, lift_t = 6, lift_n = 0;
        puff(b.x, b.y - 20, 12);
        for (int k = 0; k < b.nteam; k++) if (k != 1) drop(cr[b.team[k]]), act(cr[b.team[k]], HOP, 7);
        act(cr[b.team[1]], BLIND);
      } else {
        b.st = B_SET, man.r[i] = b.r, man.built = i + 1, man_sq = 12;
        memcpy(man.R[i], b.R, sizeof b.R);
        puff(mx, my - b.z, 14), puff(mx - 14, my, 5), puff(mx + 14, my, 5);
        for (auto &c : cr) if (c.act == HOLD || idle(c)) drop(c), act(c, HOP, 2 + rnd() % 2);
        return true;
      }
    }
  } else if (lift_t == 6) {  // walks about with a ball for a head
    Critter &c = cr[b.team[1]];
    c.arms = A_FWD, c.walk += 0.3f, c.z = fabsf(sinf(c.walk * 1.57f));
    float a = lift_n * 0.09f;
    c.x = std::clamp(c.x + 0.9f * cosf(a) * side, 10.0f, 150.0f), c.y = std::clamp(c.y + 0.35f * sinf(a), 128.0f, 150.0f), c.dir = cosf(a) * side > 0 ? 1 : -1;
    b.x = c.x + c.dir, b.y = c.y + 0.2f, b.z = c.z + 6 + (lift_n > 76 ? (lift_n & 2) * 1.5f : 0);
    if (lift_n > 92) {  // pop, and try again
      puff(b.x, b.y - 18, 12);
      b.z = 8, b.st = B_HELD, lift_t = 2, lift_n = 6;
      for (int k = 0; k < b.nteam; k++) drop(cr[b.team[k]]), act(cr[b.team[k]], HOLD);
    }
  }
  return false;
}

// ---- the round ---------------------------------------------------------------------------------------------------
inline void enter(uint8_t p) { phase = p, pt = 0, lift_t = 0, lift_n = 0; }
inline void team(int i, std::initializer_list<int> who) { ball[i].nteam = 0; for (int k : who) ball[i].team[ball[i].nteam++] = k; }
inline void tidy() { for (auto &c : cr) if (c.act >= PUSH && c.act != STUCK) drop(c); }
inline void watch(float x, bool cheer) {  // the ones with nothing to do
  for (auto &c : cr)
    if (idle(c) && rnd() % 50 == 0) {
      c.dir = x > c.x ? 1 : -1;
      if (cheer) act(c, rnd() % 2 ? HOP : WAVE, rnd() % 2 ? 1 : 2);
      if (c.act == WAVE) c.now.n = 20;
    }
}
inline void stand_clear() {  // off the spots where work is about to happen
  for (int k = 0; k < NC; k++) if (idle(cr[k]) && fabsf(cr[k].x - mx) < 26 && cr[k].y > my - 4) go(cr[k], cr[k].x < mx ? mx - 42 : mx + 42, cr[k].y + 4);
}
inline void hop_small(Small &s, float x, float y, float sc, int n) {
  s.fx = s.x, s.fy = s.y, s.fs = s.s, s.tx = x, s.ty = y, s.ts = sc, s.hop = n * 13;
}
inline void row_spot(int i, float &x, float &y) { x = 97 + i * 13, y = 97.5f - (i % 2) * 2.5f - i * 0.5f; }

inline void director() {
  pt++;
  switch (phase) {
    case MORNING: {
      tod_to = 0;
      if (pt == 1) {
        for (int k = 0; k < NC; k++) {
          drop(cr[k]), cr[k].inside = true;
          act(cr[k], ENTER, 70 + k * 17 + (k == CHICK ? 30 : 0), 0, 0, 0, I_NONE);
          go(cr[k], 52 + (k * 31) % 88, 118 + (k * 13) % 32);
          if (k != leader) then(cr[k], HOP, 1);
        }
        man = Man();
        man.hat = (round_no + rnd() % 2) % 4, man.scarf = rnd() % 6;
        mx = frange(78, 90), my = 133, missed = false, hat_fly = false, waving = false;
        for (auto &b : ball) b = Ball(), b.stuck = -1;
      }
      for (int k = 0; k < NC; k++) if (k != leader) play(k);
      if (pt > 150 && idle(cr[leader])) {
        float sx = round_no & 1 ? 122 : 46;
        new_ball(0, sx, 144, frange(16, 17.5f), mx, my);
        team(0, {leader, (leader + 1) % NBIG, (leader + 2) % NBIG, (leader + 3) % NBIG, (leader + 4) % NBIG});
        enter(ROLL1);
      }
      break;
    }
    case ROLL1: {
      Ball &b = ball[0];
      roll(0);
      for (int k = 0; k < NBIG; k++) play(k);
      ride(cr[MOUSE], b);
      tag_along(cr[CHICK], b, 24);
      if (b.st == B_DONE || pt > 3600) {
        b.st = B_SET, man.r[0] = b.r, man.built = 1, man_sq = 12;
        b.x = mx, b.y = my;
        memcpy(man.R[0], b.R, sizeof b.R);
        bool way = rnd() & 1;
        new_ball(1, way ? 36 : 128, 151, frange(11.5f, 12.5f), mx - 37, my + 9);
        new_ball(2, way ? 124 : 54, 115, frange(8.6f, 9.3f), mx + 36, my + 3);
        int a = leader;
        team(1, {(a + 1) % NBIG, (a + 2) % NBIG, (a + 3) % NBIG}), team(2, {(a + 4) % NBIG, a});
        enter(ROLL2);
      }
      break;
    }
    case ROLL2:
      roll(1), roll(2);
      for (int k = 0; k < NBIG; k++) play(k);
      ride(cr[MOUSE], ball[1]);
      tag_along(cr[CHICK], ball[2].st < B_DONE ? ball[2] : ball[1], 20);
      if ((ball[1].st == B_DONE && ball[2].st == B_DONE) || pt > 3000) {
        tidy();
        for (int i = 1; i < 3; i++) ball[i].st = B_DONE, ball[i].x = ball[i].hx, ball[i].y = ball[i].hy, ball[i].r = std::max(ball[i].r, 8.5f);
        int a = leader;
        team(1, {(a + 1) % NBIG, (a + 2) % NBIG, (a + 3) % NBIG, a}), team(2, {(a + 4) % NBIG, a, (a + 1) % NBIG});
        enter(LIFT2);
      }
      break;
    case LIFT2:
      if (pt > 20 && lift(1)) enter(LIFT3);
      watch(mx, true);
      break;
    case LIFT3:
      if (pt > 30 && lift(2)) enter(DRESS);
      watch(mx, true);
      break;
    case DRESS: {
      if (pt == 1) tidy(), stand_clear();
      if (pt == 34) {
        for (auto &c : cr) c.qn = 0;
        Critter &p = cr[PENGUIN], &q = cr[CAT], &b = cr[BUNNY], &d = cr[CHICK];
        go(p, -9, 124), then(p, TAKE, 0, 0, 0, 0, I_STICK), go(p, mx - man.r[0] - 7, my + 2), then(p, PLACE, 18, 0, 0, 15, P_ARML), then(p, HOP, 1), go(p, mx - 46, my + 10);
        go(q, 169, 122), then(q, TAKE, 0, 0, 0, 0, I_STICK), go(q, mx + man.r[0] + 7, my + 2), then(q, PLACE, 18, 0, 0, 15, P_ARMR), then(q, HOP, 1), go(q, mx + 46, my + 10);
        go(d, DOORX, DOORY), then(d, ENTER, 24, 0, 0, 0, I_COAL), go(d, mx + 1, my + 8), then(d, PLACE, 16, 0, 0, 14, P_BTN1), then(d, PLACE, 18, 0, 0, 18, P_BTN2), then(d, PLACE, 20, 0, 0, 23, P_BTN3);
        go(b, DOORX, DOORY), then(b, ENTER, 60, 0, 0, 0, I_SCARF), go(b, mx - 20, my + 9), then(b, WAIT, 30), then(b, PLACE, 22, 0, 0, 26, P_SCARF), then(b, HOP, 1);
        go(cr[BEAR], mx - 34, my + 14), go(cr[FOX], mx + 32, my + 14), go(cr[MOUSE], mx + 20, my + 17);
      }
      if (pt > 40) watch(mx, true);
      int need = P_ARML | P_ARMR | P_BTN1 | P_BTN2 | P_BTN3 | P_SCARF;
      bool quiet = true;
      for (auto &c : cr) quiet = quiet && !c.qn && c.act != PLACE && c.act != GO && !c.inside;
      if (pt > 40 && (((man.parts & need) == need && quiet) || pt > 1100)) {
        man.parts |= need;
        for (auto &c : cr) c.inside = false, drop(c);
        enter(FACE);
      }
      break;
    }
    case FACE: {  // one on top of the other, up to the head
      float bx = mx - 12, by = my + 10;
      static const int UP[3] = {BEAR, FOX, BUNNY};
      if (pt == 1) {
        go(cr[BEAR], bx, by), go(cr[FOX], bx - 17, by + 2), go(cr[BUNNY], bx - 31, by + 1);
        go(cr[MOUSE], DOORX, DOORY), then(cr[MOUSE], ENTER, 10, 0, 0, 0, I_CARROT), go(cr[MOUSE], bx - 15, by + 4);
        go(cr[CHICK], DOORX, DOORY), then(cr[CHICK], ENTER, 40, 0, 0, 0, I_HAT), go(cr[CHICK], mx + 27, my + 11);
        go(cr[PENGUIN], mx + 44, my + 5), go(cr[CAT], mx + 52, my + 15);
        lift_t = 0, face_t = 0;
      }
      float sw = sinf(pt * 0.11f);
      auto at = [&](int k) { return bx + sw * k * 0.9f; };
      if (lift_t == 0 && idle(cr[BEAR]) && pt > 10) act(cr[BEAR], STACK), lift_t = 1;
      for (int k = 1; k < 3; k++)
        if (lift_t == k && idle(cr[UP[k]])) {
          Critter &c = cr[UP[k]];
          if (fabsf(c.x - (bx - 17)) > 4) go(c, bx - 17, by + 2);
          else act(c, LEAP, 15, at(k), by + 0.1f * k, 18.0f * k), lift_t = k + 1;
        }
      if (lift_t == 3 && idle(cr[MOUSE]) && cr[MOUSE].item == I_CARROT && cr[BUNNY].act == STACK) act(cr[MOUSE], LEAP, 20, at(3), by + 0.3f, 56), lift_t = 4;
      if (lift_t >= 1 && lift_t < 9)
        for (int k = 0; k < 3; k++) {
          Critter &c = cr[UP[k]];
          if (c.act != STACK) continue;
          c.x = at(k), c.y = by + 0.1f * k, c.z = 18.0f * k, c.dir = 1, c.arms = k < 2 || lift_t > 4 ? A_UP : A_DOWN, c.lean = sw > 0.3f ? 1 : sw < -0.3f ? -1 : 0;
          mood(c, k == 0 ? E_STRAIN : (pt / 30) % 3 ? E_OPEN : E_SHUT, 3);
        }
      Critter &m = cr[MOUSE], &d = cr[CHICK];
      Centres c = centres(man, mx, my, 1, 1, 0);
      float top = my + 1 - c.top;
      if (lift_t == 4 && m.act == STACK) {
        m.x = at(3), m.dir = 1, face_t++, m.arms = A_UP;
        if (face_t > 14) act(m, LEAP, 14, mx, my + 0.5f, top), lift_t = 5, face_t = 0;
      }
      if (lift_t == 5 && m.act == STACK) {
        face_t++;
        m.x = mx, m.y = my + 0.5f, m.z = top, m.dir = (face_t / 9) & 1 ? 1 : -1, m.arms = A_UP;
        if (face_t == 10) set_part(P_EYEL);
        if (face_t == 20) set_part(P_EYER);
        if (face_t == 34) set_part(P_NOSE), m.item = I_NONE;
        if (face_t == 46) set_part(P_MOUTH);
        if (face_t > 60 && idle(d) && d.item == I_HAT) {
          hatx = d.x, haty = my + 0.6f, hatz = 20, d.item = I_NONE, act(d, HOP, 1);
          hvx = (mx - hatx) / 26, hvz = (top - 2 - hatz) / 26 + 0.13f * 26, hat_fly = true, lift_t = 6, face_t = 0;
        }
      }
      if (lift_t == 6) {
        hatx += hvx, hatz += hvz, hvz -= 0.26f, face_t++;
        m.x = mx, m.z = top, m.arms = A_UP;
        if (face_t >= 26) {  // down over the hat's new owner and the mouse
          hat_fly = false, set_part(P_HAT), m.inside = true, lift_t = 7, face_t = 0;
          puff(mx, my - top, 10, 2);
        }
      }
      if (lift_t == 7) {
        hat_wig = face_t > 14 && face_t < 44 ? face_t : 0;
        if (++face_t > 50) {
          m.inside = false, m.x = mx, m.y = my + 0.5f, m.z = top, act(m, LEAP, 20, mx + 22, my + 12, 0, 1), then(m, HOP, 2);
          lift_t = 8, face_t = 0, hat_wig = 0;
        }
      }
      if (lift_t == 8 && ++face_t > 16) {  // and the tower comes down
        act(cr[BUNNY], LEAP, 16, bx - 18, by + 5, 0, 1), act(cr[FOX], LEAP, 12, bx + 16, by + 6, 0), drop(cr[BEAR]), act(cr[BEAR], FLOP, 18);
        lift_t = 9, face_t = 0;
      }
      if (lift_t < 9) watch(mx, true);
      if ((lift_t == 9 && ++face_t > 60) || pt > 1300) {
        man.parts = P_ALL, hat_fly = false, hat_wig = 0;
        for (auto &k : cr) k.inside = false, drop(k);
        enter(PARTY);
      }
      break;
    }
    case PARTY:  // round and round the snowman
      if (pt > 120) tod_to = 1;
      sway = 1.3f * sinf(pt * 0.19f) * std::min(1.0f, pt / 40.0f);
      for (int k = 0; k < NC; k++) {
        Critter &c = cr[k];
        if (idle(c) || c.act == HOP || c.act == WAVE) act(c, DANCE);
        if (c.act != DANCE) continue;
        float a = pt * 0.022f + k * 6.2832f / NC, x = mx + 35 * cosf(a), y = my + 3 + 16 * sinf(a);
        float dx = x - c.x, dy = y - c.y;
        if (fabsf(dx) + fabsf(dy) > 5) {
          walk_to(c, x, y, 1.6f);
        } else {
          c.x = x, c.y = y, c.z = 5 * fabsf(sinf(pt * 0.16f + k * 1.57f)), c.walk += 0.2f, c.dir = sinf(a) > 0 ? -1 : 1, c.back = false;
          c.arms = A_UP, mood(c, E_HAPPY, 3);
        }
      }
      if (pt % 22 == 0) puff(mx + (rnd() & 1 ? 1 : -1) * frange(15, 34), my - frange(24, 62), 1, 1);
      if (pt > 330) sway = 0, enter(BEDTIME);
      break;
    case BEDTIME: {
      tod_to = pt < 100 ? 1.6f : 2.3f;
      static const int OUT[NC] = {FOX, CAT, BUNNY, MOUSE, PENGUIN, BEAR, CHICK};
      for (int i = 0; i < NC; i++)
        if (pt == 4 + i * 26) {
          Critter &c = cr[OUT[i]];
          drop(c);
          if (i == NC - 1) c.dir = 1, then(c, WAVE, 40);
          go(c, DOORX, DOORY);
          if (i == NC - 1) then(c, WAIT, 8), then(c, WAVE, 44);
          then(c, ENTER, -1);
        } else if (pt < 4 + i * 26 && idle(cr[OUT[i]]) && rnd() % 40 == 0) act(cr[OUT[i]], WAVE, 20);
      waving = pt > 190 && pt < 420;
      bool all = true;
      for (auto &c : cr) all = all && c.inside;
      if ((all && pt > 200) || pt > 900) {
        for (auto &c : cr) c.inside = true, c.qn = 0, act(c, ENTER, -1);
        waving = false;
        enter(NIGHT);
      }
      break;
    }
    case NIGHT: {  // when nobody is looking
      tod_to = 3;
      cabin_lit = pt < 110;
      look_x = pt > 140 && pt < 158 ? -1 : pt > 166 && pt < 184 ? 1 : 0;
      if (pt == 196) {
        int n = 0;
        while (n < NROW && row[n].on) n++;
        if (n == NROW) {  // full: everyone moves up one and the oldest goes over the hill
          hop_small(row[NROW - 1], 172, 84, 0.3f, 3);
          for (int i = NROW - 2; i >= 0; i--) {
            float x, y;
            row_spot(i + 1, x, y), hop_small(row[i], x, y, 0.38f, 2);
          }
        }
      }
      if (pt == 250) {
        int n = 0;
        if (row[NROW - 1].on && row[NROW - 1].x > 160) {
          for (int i = NROW - 1; i > 0; i--) row[i] = row[i - 1];
          n = 0;
        } else {
          while (n < NROW - 1 && row[n].on) n++;
          for (int i = n; i > 0; i--) row[i] = row[i - 1];
          for (int i = 1; i <= n; i++) {
            float x, y;
            row_spot(i, x, y), hop_small(row[i], x, y, 0.38f, 1);
          }
        }
        float x, y;
        Small &s = row[0];
        s.m = man, s.on = true, s.x = mx, s.y = my, s.s = 1, man.built = 0, man.parts = 0;
        row_spot(0, x, y), hop_small(s, x, y, 0.38f, 9);
      }
      if (pt == 410) for (int i = 1; i < NROW; i++) if (row[i].on) hop_small(row[i], row[i].x, row[i].y, 0.38f, 2);
      if (pt > 500) {
        round_no++, leader = (leader + 2) % NBIG, look_x = 0;
        enter(MORNING);
      }
      break;
    }
  }
}

inline void step_small() {  // the finished ones, hopping 13 frames at a time
  for (auto &s : row) {
    if (!s.on || s.hop < 0) continue;
    if (s.hop == 0) {
      s.x = s.tx, s.y = s.ty, s.s = s.ts, s.hop = -1;
      puff(s.x, s.y, 2);
      continue;
    }
    if (s.hop % 13 == 0) {
      s.fx = s.x, s.fy = s.y, s.fs = s.s;
      puff(s.x, s.y, s.s > 0.6f ? 8 : 2), press_oval(s.x, s.y, 12 * s.s, 4 * s.s, 190);
    }
    float g = (13 - (s.hop - 1) % 13) / 13.0f / ((s.hop + 12) / 13);  // of the way left, in this hop
    s.x = s.fx + (s.tx - s.fx) * g, s.y = s.fy + (s.ty - s.fy) * g, s.s = s.fs + (s.ts - s.fs) * g;
    s.hop--;
  }
}

inline void hit(float x, float y) {  // a snowball from the glass has landed
  puff(x, y, 12);
  Critter *who = nullptr;
  for (auto &c : cr)
    if (!c.inside && fabsf(c.x - x) < 9 && y > c.y - c.z - 24 && y < c.y - c.z + 4 && (!who || c.y > who->y)) who = &c;
  if (who) {
    if (breakable(*who)) interrupt(*who, {FLOP, 0, 0, 0, 22, 0});
    else mood(*who, E_STRAIN, 16);
  } else if (y > GY0 + 6) press_oval(x, y, 4, 2, 190);
  if (phase == NIGHT && man.built) man_sq = 8;
  int best = -1;
  for (int k = 0; k < NC; k++)
    if (&cr[k] != who && !cr[k].inside && breakable(cr[k]) && (best < 0 || fabsf(cr[k].x - x) < fabsf(cr[best].x - x))) best = k;
  if (best >= 0) interrupt(cr[best], {THROW, 0, 0, 0, 0, 0});
}
inline void tap(int x, int y) { shoot(x < 80 ? 50 : 110, 168, x, y, 8, 3, 10, false); }

inline void init() {
  if (!bg) {
    bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    base = (uint16_t *) heap_caps_malloc(W * (H - GY0) * 2, MALLOC_CAP_SPIRAM);
    pack = (uint8_t *) heap_caps_malloc(W * (H - GY0), MALLOC_CAP_SPIRAM);
  }
  if (ready) return;  // carries on where it was
  ready = true;
  memset(pack, 0, W * (H - GY0));
  make_bg();
  for (auto &f : flakes) f = {frange(0, W), frange(0, H), frange(0.35f, 0.95f), frange(0, 6)};
  for (auto &p : puffs) p.life = 0;
  for (auto &s : shots) s.on = false;
  for (auto &s : splats) s.on = false;
  for (auto &s : row) s.on = false, s.hop = -1;
  for (int k = 0; k < NC; k++) cr[k] = Critter(), cr[k].inside = true, cr[k].dir = 1, cr[k].sq = 1, cr[k].blink = 20 + k * 9;
  leader = rnd() % NBIG;
  tod = 1.2f;
  enter(MORNING);
  pt = 0;
}

inline void step() {
  tod += std::clamp(tod_to - tod, -0.02f, 0.02f);
  if (phase != NIGHT) cabin_lit = tod > 1.1f;
  director();
  for (int k = 0; k < NC; k++) step_critter(k);
  step_small();
  step_puffs();
  if (man_sq > 0) man_sq--;
  snow_over(phase == NIGHT ? 700 : 34);
  for (auto &s : shots) {
    if (!s.on || ++s.t < s.n) continue;
    s.on = false;
    if (!s.glass) hit(s.x1, s.y1);
    else
      for (auto &p : splats)
        if (!p.on) {
          p = {(int) s.x1, (int) s.y1, 0, rnd(), true};
          break;
        }
  }
}

// ---- drawing -----------------------------------------------------------------------------------------------------
inline void draw_item(const Critter &c, int k) {
  if (!c.item) return;
  int x = (int) roundf(c.x), y = (int) roundf(c.y - c.z) - (k < NBIG ? 21 : 13) - (k == BUNNY ? 3 : 0);
  if (c.item == I_STICK) line(x - 8, y + 1, x + 8, y - 1, rgb(112, 76, 54)), line(x + 4, y, x + 7, y - 4, rgb(112, 76, 54)), line(x + 3, y, x + 6, y + 2, rgb(112, 76, 54));
  if (c.item == I_COAL) box(x - 3, y - 1, 2, 2, rgb(40, 40, 54)), box(x + 2, y - 1, 2, 2, rgb(40, 40, 54)), box(x - 1, y - 3, 2, 2, rgb(56, 56, 72));
  if (c.item == I_SCARF) box(x - 7, y - 1, 14, 3, WOOL[man.scarf]), box(x - 7, y + 1, 3, 4, WOOL[man.scarf]), box(x + 5, y + 1, 3, 5, WOOL[man.scarf]);
  if (c.item == I_CARROT) {
    for (int i = 0; i < 7; i++) box(x - 3 + i, y - 1 + (i > 4), 1, i < 3 ? 3 : i < 5 ? 2 : 1, rgb(250, 140, 44));
    box(x - 5, y - 1, 2, 1, rgb(90, 180, 90)), box(x - 5, y + 1, 2, 1, rgb(90, 180, 90));
  }
  if (c.item == I_HAT) hat(x, y, 1, man.hat, (man.scarf + 2) % 6);
}
inline void draw_critter(int k) {
  Critter &c = cr[k];
  compose(k, c);
  if (c.act == STUCK) stamp(c.x, c.y - c.z, c.dir, c.ang, c.sq, FOOT);
  else if (c.act == FLOP || c.act == ANGEL) stamp(c.x, c.y, c.dir, c.ang, 1, FOOT - 2);
  else if (c.ang != 0) stamp(c.x, c.y - c.z, c.dir, c.ang, 1, FOOT - 9);
  else stamp(c.x, c.y - c.z, c.dir, 0, c.sq, FOOT);
  draw_item(c, k);
  if (c.act == DIZZY)
    for (int i = 0; i < 3; i++) {
      float a = frame_no * 0.2f + i * 2.1f;
      int x = (int) (c.x + 8 * cosf(a)), y = (int) (c.y - (k < NBIG ? 24 : 15) + 2.5f * sinf(a));
      dot(x, y, rgb(255, 214, 70)), dot(x - 1, y, rgb(255, 236, 150)), dot(x + 1, y, rgb(255, 236, 150)), dot(x, y - 1, rgb(255, 236, 150)), dot(x, y + 1, rgb(255, 236, 150));
    }
}
inline void glow(int cx, int cy, int r, int lr, int lg, int lb) {
  for (int y = -r; y <= r; y++)
    for (int x = -r; x <= r; x++) {
      float d = sqrtf((float) (x * x + y * y)) / r;
      if (d < 1) d = (1 - d) * (1 - d), add_light(cx + x, cy + y, (int) (lr * d), (int) (lg * d), (int) (lb * d));
    }
}
inline void draw_lights() {
  float on = std::clamp((tod - 0.7f) / 1.0f, 0.0f, 1.0f);
  bool open = false;  // the door stands open while somebody is at it
  for (auto &c : cr)
    if ((!c.inside && fabsf(c.x - DOORX) < 9 && c.y < DOORY + 5) || (c.act == ENTER && c.now.n > 0 && c.now.n - c.t < 9)) open = true;
  if (open) {
    rect(23, 89, 11, 19, on > 0.2f ? rgb(255, 206, 120) : T(rgb(120, 78, 54)));
    rect(23, 89, 2, 19, T(rgb(150, 54, 48)));
  }
  if (on > 0.02f) {
    if (cabin_lit) {
      for (int s = 0; s < 2; s++)
        for (int y = 88; y < 96; y++)
          for (int x = s ? 38 : 11; x < (s ? 45 : 18); x++)
            if (bg[y * W + x] == rgb(150, 186, 212)) px[y * W + x] = mix(px[y * W + x], rgb(255, 214, 122), on);
      for (int s = 0; s < 2; s++) glow(s ? 41 : 14, 94, 22, (int) (110 * on), (int) (72 * on), (int) (20 * on));
      if (open) glow(28, 108, 24, (int) (130 * on), (int) (84 * on), (int) (26 * on));
    }
    static const uint8_t COL[5][3] = {{255, 70, 60}, {255, 200, 60}, {80, 220, 110}, {90, 150, 255}, {255, 120, 210}};
    for (int i = 0; i < 20; i++) {  // lights on the tall pine and along the eaves
      int x, y;
      if (i < 11) y = 67 + i * 3, x = 68 + (int) ((1.5f + i * 0.72f) * sinf(i * 2.2f));
      else x = 4 + (i - 11) * 6, y = 81 + (i & 1);
      const uint8_t *c = COL[i % 5];
      float a = on * (((frame_no / 22 + i * 3) % 5) ? 1 : 0.35f);
      blend(x, y, rgb(c[0], c[1], c[2]), a), glow(x, y, 4, (int) (c[0] * 0.3f * a), (int) (c[1] * 0.3f * a), (int) (c[2] * 0.3f * a));
    }
  }
  float smoke = frame_no * 0.03f;  // the chimney
  for (int i = 0; i < 7; i++) {
    float u = fmodf(i / 7.0f + smoke * 0.16f, 1), x = 40 + u * 9 + 2 * sinf(smoke + i * 2), y = 46 - u * 26, r = 1 + u * 3.5f;
    for (int b = (int) -r; b <= r; b++)
      for (int a = (int) -r; a <= r; a++)
        if (a * a + b * b <= r * r) soft((int) x + a, (int) y + b, rgb(244, 246, 250), 0.5f * (1 - u));
  }
}
inline void draw() {
  set_light();
  for (int y = 0; y < H; y++) {
    const uint16_t *s = bg + y * W;
    uint16_t *o = px + y * W, k = y < GY0 ? sky[y] : 0;
    for (int x = 0; x < W; x++) o[x] = s[x] == SKYKEY ? k : T(s[x]);
  }
  if (tod > 1.5f) {  // stars and the Moon
    float a = std::min(1.0f, (tod - 1.5f) / 1.2f);
    for (int i = 0; i < 46; i++) {
      uint32_t h = hash2(i, 9);
      int x = h % W, y = (h >> 9) % 50;
      if (bg[y * W + x] == SKYKEY) blend(x, y, rgb(255, 250, 230), a * (((frame_no / 9 + i * 7) % 31) ? 0.35f + (h >> 20) % 5 * 0.14f : 0.15f));
    }
    for (int y = -7; y <= 7; y++)
      for (int x = -7; x <= 7; x++) {
        float d = sqrtf((float) (x * x + y * y)), e = sqrtf((x - 3.5f) * (x - 3.5f) + (y + 2) * (y + 2));
        if (d < 6.6f && e > 5.6f && bg[(20 + y) * W + 126 + x] == SKYKEY) blend(126 + x, 20 + y, rgb(255, 246, 206), a);
      }
    glow(124, 21, 20, (int) (26 * a), (int) (26 * a), (int) (30 * a));
  }
  for (int i = NROW - 1; i >= 0; i--) {  // the earlier ones up the hill
    const Small &s = row[i];
    if (!s.on || s.y > 112) continue;
    float z = s.hop > 0 ? 7 * (0.35f + 0.65f * s.s) * sinf((s.hop % 13) / 13.0f * 3.1416f) : 0;
    shadow(s.x, s.y, 16 * s.s, 0.3f);
    draw_man(s.m, s.x, s.y - z, s.s, 1, 0, 0, ((frame_no + i * 37) % 150) < 4, 0);
  }
  // everything in the clearing, back to front
  struct Item { float y; int8_t kind, i; } it[16];
  int n = 0;
  auto add = [&](float y, int kind, int i) {
    int j = n++;
    while (j > 0 && it[j - 1].y > y) it[j] = it[j - 1], j--;
    it[j] = {y, (int8_t) kind, (int8_t) i};
  };
  for (int k = 0; k < NC; k++) if (!cr[k].inside) add(cr[k].y, 0, k);
  for (int k = 0; k < 3; k++) if (ball[k].st != B_OFF && ball[k].st != B_SET) add(ball[k].y, 1, k);
  if (man.built) add(my, 2, 0);
  if (hat_fly) add(haty, 3, 0);
  for (int i = 0; i < NROW; i++) if (row[i].on && row[i].y > 112) add(row[i].y, 4, i);
  for (int k = 0; k < NC; k++)
    if (!cr[k].inside && cr[k].act != STUCK && cr[k].act != RIDE) shadow(cr[k].x, cr[k].y, (k < NBIG ? 6.5f : 4.5f) * (1 - std::min(0.5f, cr[k].z * 0.01f)), 0.34f);
  for (auto &b : ball) if (b.st != B_OFF && b.st != B_SET) shadow(b.x + b.r * 0.15f, b.y, b.r * 1.02f, 0.36f);
  if (man.built) shadow(mx + 3, my, man.r[0] * 1.15f, 0.36f);
  for (int k = 0; k < n; k++) {
    int i = it[k].i;
    if (it[k].kind == 0) draw_critter(i);
    if (it[k].kind == 1) {
      const Ball &b = ball[i];
      float up = b.stuck >= 0 ? 3 * ease((-sinf(b.phi) - 0.5f) * 2) : 0;
      orb(b.x, b.y - b.z - b.r * 0.95f - up, b.r, b.R);
      if (b.st == B_HEAD) {  // eyes behind the snow
        int d = cr[b.team[1]].dir, ex = (int) (b.x + d * 2), ey = (int) (b.y - b.z - b.r);
        box(ex - 3, ey, 2, 2, EYE), box(ex + 3, ey, 2, 2, EYE);
      }
    }
    if (it[k].kind == 2) {
      float q = man_sq > 0 ? 1 - 0.1f * sinf(man_sq / 12.0f * 3.1416f) : 1;
      bool blink = (frame_no % 130) < 4;
      draw_man(man, mx, my, 1, q, sway, (int) look_x, blink, phase == PARTY || waving ? 0.5f + 0.5f * sinf(frame_no * 0.3f) : 0);
    }
    if (it[k].kind == 3) hat(hatx, my - hatz, 1, man.hat, (man.scarf + 2) % 6);
    if (it[k].kind == 4) {
      const Small &s = row[i];
      float z = 11 * sinf((s.hop % 13) / 13.0f * 3.1416f);
      shadow(s.x, s.y, 18 * s.s, 0.3f);
      draw_man(s.m, s.x, s.y - z, s.s, s.hop % 13 < 2 || s.hop % 13 > 11 ? 0.92f : 1, 0, 1, 0, 0);
    }
  }
  draw_lights();
  static const uint8_t HEART[5] = {10, 31, 31, 14, 4};
  for (auto &p : puffs) {
    if (p.life <= 0) continue;
    int x = (int) roundf(p.x), y = (int) roundf(p.y);
    if (p.kind == 0) dot(x, y, rgb(255, 255, 255)), dot(x + 1, y, rgb(226, 236, 252)), (p.life > 8 ? dot(x, y + 1, rgb(206, 220, 244)) : void());
    if (p.kind == 1) for (int r = 0; r < 5; r++) for (int q = 0; q < 5; q++) if (HEART[r] & (16 >> q)) put(x + q - 2, y + r, q == 1 && r == 1 ? rgb(255, 190, 200) : rgb(250, 84, 112));
    if (p.kind == 2) put(x, y, rgb(255, 224, 110)), blend(x - 1, y, rgb(255, 240, 190), 0.6f), blend(x + 1, y, rgb(255, 240, 190), 0.6f), blend(x, y - 1, rgb(255, 240, 190), 0.6f), blend(x, y + 1, rgb(255, 240, 190), 0.6f);
    if (p.kind == 3) dot(x, y, rgb(110, 180, 250)), dot(x, y + 1, rgb(160, 210, 255));
  }
  for (auto &f : flakes) {
    int x = (int) f.x, y = (int) f.y;
    blend(x, y, rgb(255, 255, 255), f.v > 0.7f ? 0.95f : 0.6f);
    if (f.v > 0.8f) blend(x, y + 1, rgb(255, 255, 255), 0.5f);
  }
  for (auto &s : shots) {
    if (!s.on) continue;
    float g = s.t / (float) s.n, r = s.r0 + (s.r1 - s.r0) * g, x = s.x0 + (s.x1 - s.x0) * g, y = s.y0 + (s.y1 - s.y0) * g - 26 * g * (1 - g);
    float I[9];
    orient(I), orb(x, y, r, I);
  }
  for (auto &s : splats) {  // on the glass: a blob with drips that slides off
    if (!s.on) continue;
    float slide = s.t > 40 ? (s.t - 40) * (s.t - 40) * 0.035f : 0, r0 = s.t < 3 ? 7 + s.t * 2 : 13 - (s.t > 40 ? (s.t - 40) * 0.12f : 0);
    for (int y = -18; y < 20; y++)
      for (int x = -18; x <= 18; x++) {
        float a = atan2f(y, x), d = sqrtf((float) (x * x + y * y)), r = r0 * (0.8f + 0.13f * sinf(a * 5 + s.seed % 7) + 0.1f * sinf(a * 3 + s.seed % 11));
        if (d < r) dot(s.x + x, (int) (s.y + y + slide), d > r - 1.5f ? rgb(196, 212, 240) : x + y < -4 ? rgb(255, 255, 255) : rgb(238, 244, 254));
      }
    for (int k = 0; k < 3; k++) {
      int x = s.x - 7 + k * 7 + (s.seed >> (k * 3)) % 3, len = std::min(22, s.t * (k + 2) / 6);
      box(x, (int) (s.y + 7 + slide), 2, len, rgb(238, 244, 254)), box(x, (int) (s.y + 7 + slide) + len, 2, 1, rgb(196, 212, 240));
    }
  }
}
}  // namespace snowman
}  // namespace diorama
