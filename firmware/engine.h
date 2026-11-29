// Engine Room: the PC's live stats as a cutaway of a steamship's engine room.
// Left: Scotch boiler (GPU: fire and firelight follow load, the shell glows with temperature, gauge glass =
// video memory, brass dial = temperature) with its forced-draught fan (GPU fan) and a stoker.
// Centre: triple-expansion main engine (CPU: the crankshaft turns with total load, each cylinder's stroke
// follows its core group, glands leak steam when pushed, cylinder heads glow only when pegged), an engineer
// with an oil can, the chalkboard with the top processes. Right: header tank with a sight tube (memory),
// signal lamps (network sent / received), engine-order telegraph (overall load). Below the plates: cargo
// holds, one per disk, crates stacked by how full it is. The porthole shows day or night outside.
// The crew work harder as load climbs, wipe their brows when hot, nap when idle and panic briefly on spikes.
// With no PC data the ship lies at anchor: fires banked, crew asleep.
// Touch: tap a machine for its exact numbers on the strip (tap again to close); swipe left/right for the
// brass gauges page.
// 240x240 at 2x through pixels.h (no LVGL). The static room is baked once into PSRAM (lazily, over the first
// few frames) and lit by two lamps; each frame copies it and draws only the moving parts.
// companion/sensecap/engine.py sends tab-separated lines through the set_engine action every 1.5 s:
//   cpu   total%  temp_c(-1 unknown)  mhz  cores  threads  load1 load2 ... (up to 8 core groups)
//   gpu   util%  temp_c  mem_used_mb  mem_total_mb  fan%(-1)  watts(-1)  name
//   mem   pct  used_gb  total_gb
//   disk  letter  pct  free_gb  total_gb          (up to 4)
//   net   up_kbit  down_kbit
//   proc  name  cpu%  mem_mb                      (up to 3)
//   up    uptime_hours
#pragma once

#define PX_W 240
#define PX_H 240
#define PX_SCALE 2
#include "pixels.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#pragma GCC push_options
#pragma GCC optimize("O2")

namespace engine {

static_assert(px::W == 240 && px::SCALE == 2, "engine.h must be included before pixels.h");

static const int W = 240, SH = 206, FLOOR = 150, HOLD_Y = 157, HOLD_B = 203;
static const int HIST = 96;
struct Disk { char letter = 0; float pct = 0, free_gb = 0, total_gb = 0; };
struct Proc { std::string name; float cpu = 0, mem = 0; };
struct State {
  float cpu = 0, cpu_temp = -1, mhz = 0, grp[8] = {0};
  int ngrp = 0, cores = 0, threads = 0;
  bool has_gpu = false;
  float gpu = 0, gpu_temp = 0, vram = 0, vram_tot = 0, gpu_fan = -1, gpu_w = -1;
  std::string gpu_name;
  float mem = 0, mem_used = 0, mem_tot = 0;
  Disk disk[4];
  int ndisk = 0;
  float up = 0, down = 0, uptime = 0;
  Proc proc[3];
  int nproc = 0;
};
inline State S;
inline float h_cpu[HIST], h_gpu[HIST], h_mem[HIST], h_net[HIST];
inline int hn = 0;
inline uint32_t rx_ms = 0, panic_ms = 0, idle_ms = 0;
inline int page = 0, sel = -1;  // sel: 0 engine 1 boiler 2 tank 3 lamps 4 fan 6 board 7 telegraph 10+ hold
inline uint32_t sel_ms = 0;
inline bool clock_ok = false;
inline int clock_h = 12, clock_m = 0;

// eased values the picture follows
inline float e_cpu = 0, e_gpu = 0, e_mem = 0, e_vram = 0, e_fan = 0, e_gt = 30, e_ct = 30, e_up = 0, e_dn = 0, e_ord = 0;
inline float e_cyl[4] = {0, 0, 0, 0}, crank = 0, fan_a = 0, t_s = 0;
inline uint16_t *bg = nullptr, *bg2 = nullptr;
inline uint8_t *lmap = nullptr, *fmap = nullptr;
inline int stage = 0;  // 0 not started, 1..5 baking, 6 ready, -1 no memory
inline bool bg2_ok = false;

// ---- colour and shading ---------------------------------------------------------------------------
struct Ramp { uint32_t c[5]; };  // darkest .. highlight
static const Ramp R_IRON = {{0x14181C, 0x2A3238, 0x47525A, 0x6E7B84, 0xA9B4BA}},
                  R_WALL = {{0x1C272B, 0x2B3B41, 0x3A4F55, 0x4C6368, 0x688084}},
                  R_GREEN = {{0x0C241D, 0x154233, 0x1F5E48, 0x358262, 0x7CBC96}},
                  R_BRASS = {{0x4A2E10, 0x8A5A1C, 0xC08A2A, 0xE6BC52, 0xFFF0A8}},
                  R_COPPER = {{0x4A1E12, 0x8A3E22, 0xB8623A, 0xE09060, 0xFFD0A8}},
                  R_STEEL = {{0x3A444C, 0x6A7880, 0x9AA8B0, 0xCCD6DA, 0xFFFFFF}},
                  R_LAG = {{0x48463C, 0x6C6A5C, 0x8E8C7A, 0xAEAA94, 0xCCC8B0}},
                  R_WOOD = {{0x3A2414, 0x664226, 0x946438, 0xBC8A4C, 0xE2B672}},
                  R_MAHOG = {{0x280F0A, 0x451C12, 0x66301E, 0x86462A, 0xA8643E}},
                  R_RED = {{0x4A0E0E, 0x8A1C18, 0xC03024, 0xE85A40, 0xFFA080}},
                  R_BLACK = {{0x101216, 0x22272E, 0x3A424C, 0x5C6772, 0x929EAA}};
static const uint16_t K_STRIP = 0x0862, K_TXT = 0xEF5B, K_DIM = 0x7C51, K_AMBER = 0xFD86, K_RED = 0xEB07;

inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline uint32_t hash2(int a, int b) {
  uint32_t h = (uint32_t) a * 374761393u + (uint32_t) b * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
inline float hashf(int a, int b) { return (hash2(a, b) & 0xFFFF) / 65536.0f; }
// A ramp colour for brightness v (0..1); neighbouring steps meet in a narrow checker band.
inline uint16_t rp(const Ramp &r, float v, int x, int y) {
  if (v <= 0) return px::hex(r.c[0]);
  if (v >= 1) return px::hex(r.c[4]);
  float f = v * 4;
  int i = (int) f;
  float fr = f - i;
  if (fr > 0.43f && (fr > 0.57f || ((x ^ y) & 1))) i++;
  return px::hex(r.c[i]);
}
inline uint16_t dim75(uint16_t c) { return ((c >> 1) & 0x7BEF) + ((c >> 2) & 0x39E7); }
// Room light: cool ambient plus the warm lamps (w from the light map).
inline uint16_t shade(uint16_t c, int w, int amb) {
  int r, g, b;
  px::unpack(c, r, g, b);
  r = (r * (amb * 150 + w * 300)) >> 16, g = (g * (amb * 172 + w * 224)) >> 16, b = (b * (amb * 215 + w * 130)) >> 16;
  return px::rgb(std::min(255, r), std::min(255, g), std::min(255, b));
}
inline int amb_at(int y) { return y < HOLD_Y ? 215 : 175; }
inline uint16_t lit(uint16_t c, int x, int y) {
  if (!lmap || x < 0 || y < 0 || x >= W || y >= SH) return c;
  return shade(c, lmap[y * W + x], amb_at(y));
}
inline void dput(int x, int y, uint32_t hex) { px::put(x, y, lit(px::hex(hex), x, y)); }
inline void drect(int x, int y, int w, int h, uint32_t hex) {
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) dput(x + i, y + j, hex);
}
inline void glow(int cx, int cy, int rad, int r, int g, int b) {
  for (int j = -rad; j <= rad; j++)
    for (int i = -rad; i <= rad; i++) {
      int d2 = i * i + j * j;
      if (d2 > rad * rad) continue;
      float k = 1 - sqrtf((float) d2) / rad;
      k *= k;
      px::add_light(cx + i, cy + j, (int) (r * k), (int) (g * k), (int) (b * k));
    }
}

// ---- shaded primitives (drawn in daylight colours; the bake lights them afterwards) ------------------
inline float prof(float u) { return 0.95f - fabsf(u - 0.3f) * 1.5f + (u > 0.85f ? 0.1f : 0.0f); }
inline void vpipe(int x, int y, int w, int h, const Ramp &r, float k = 1) {  // round, axis vertical
  for (int i = 0; i < w; i++) {
    float v = prof((i + 0.5f) / w) * k;
    for (int j = 0; j < h; j++) px::put(x + i, y + j, rp(r, v, x + i, y + j));
  }
}
inline void hpipe(int x, int y, int w, int h, const Ramp &r, float k = 1) {  // round, axis horizontal
  for (int j = 0; j < h; j++) {
    float v = prof((j + 0.5f) / h) * k;
    for (int i = 0; i < w; i++) px::put(x + i, y + j, rp(r, v, x + i, y + j));
  }
}
inline void slab(int x, int y, int w, int h, const Ramp &r, float v, bool bevel = true) {  // flat plate
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) {
      float q = v + (hashf(x + i, y + j) - 0.5f) * 0.05f;
      if (bevel) {
        if (j == 0 || i == 0) q += 0.22f;
        else if (j == h - 1 || i == w - 1) q -= 0.2f;
      }
      px::put(x + i, y + j, rp(r, q, x + i, y + j));
    }
}
inline void rivet(int x, int y, const Ramp &r) { px::put(x, y, px::hex(r.c[3])), px::put(x, y + 1, px::hex(r.c[0])); }
inline void shadow(int x, int y, int w, int h) {
  for (int j = std::max(0, y); j < std::min(SH, y + h); j++)
    for (int i = std::max(0, x); i < std::min(W, x + w); i++) px::buf[j * W + i] = dim75(px::buf[j * W + i]);
}
// A round face seen square on, lit from the upper left, with a rolled rim.
inline void face(int cx, int cy, int rad, const Ramp &r, float v0, float rim) {
  for (int j = -rad; j <= rad; j++)
    for (int i = -rad; i <= rad; i++) {
      float d = sqrtf((float) (i * i + j * j));
      if (d > rad + 0.3f) continue;
      float v = v0 - (i + j) * (0.22f / rad) + (hashf(cx + i, cy + j) - 0.5f) * 0.05f;
      if (d > rad - rim) v += -(i + j) / (d + 0.01f) * 0.3f + 0.06f;
      else if (d > rad - rim - 1) v -= 0.14f;
      px::put(cx + i, cy + j, rp(r, v, cx + i, cy + j));
    }
}

// 3x5 lettering for brass plates and tags
static const uint16_t T35[26] = {025755, 065656, 034443, 065556, 074647, 074644, 034553, 055755, 072227,
                                 011152, 055655, 044447, 057755, 065555, 025552, 065644, 025563, 065655,
                                 034216, 072222, 055557, 055552, 055775, 055255, 055222, 071247};
static const uint16_t D35[10] = {075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717};
inline int tiny(int x, int y, const char *s, uint16_t c, bool lightit = false) {
  for (; *s; s++, x += 4) {
    char ch = *s >= 'a' && *s <= 'z' ? *s - 32 : *s;
    uint16_t g = ch >= 'A' && ch <= 'Z' ? T35[ch - 'A'] : ch >= '0' && ch <= '9' ? D35[ch - '0'] : ch == '%' ? 051245 : 0;
    for (int r = 0; r < 5; r++)
      for (int k = 0; k < 3; k++)
        if ((g >> ((4 - r) * 3)) & (4 >> k)) px::put(x + k, y + r, lightit ? lit(c, x + k, y + r) : c);
  }
  return x;
}
inline void plate(int x, int y, const char *s) {  // small engraved brass plate
  int w = (int) strlen(s) * 4 + 3;
  px::rect(x, y, w, 9, px::hex(R_BRASS.c[1])), px::rect(x, y, w, 1, px::hex(R_BRASS.c[2])), px::rect(x + 1, y + 1, w - 2, 7, px::hex(0x16120E));
  tiny(x + 2, y + 2, s, px::hex(0xB08A3A));
}

// A dial body: brass bezel, cream face, ticks with a red top end. The needle is drawn each frame.
inline void dial_body(int cx, int cy, int r, int bez, int ticks) {
  for (int j = -r; j <= r; j++)
    for (int i = -r; i <= r; i++) {
      float d = sqrtf((float) (i * i + j * j));
      if (d > r + 0.3f) continue;
      if (d > r - bez) px::put(cx + i, cy + j, rp(R_BRASS, 0.55f - (i + j) / (d + 0.01f) * 0.36f, cx + i, cy + j));
      else {
        bool in_shadow = d > r - bez - 1.6f && i + j < 0;   // the bezel shades the top-left of the face
        px::put(cx + i, cy + j, px::hex(in_shadow ? 0xB8AE90 : (i + j > r / 2 ? 0xDDD3B4 : 0xF0E8CE)));
      }
    }
  for (int i = 0; i <= ticks; i++) {
    float a = (-210 + i * 240.0f / ticks) * 0.0174533f;
    uint16_t c = px::hex(i * 5 >= ticks * 4 ? 0xB02A20 : 0x3A3A36);
    int rr = r - bez - 2;
    px::put(cx + (int) lroundf(cosf(a) * rr), cy + (int) lroundf(sinf(a) * rr), c);
    if (r > 14) px::put(cx + (int) lroundf(cosf(a) * (rr - 1)), cy + (int) lroundf(sinf(a) * (rr - 1)), c);
  }
}
inline void needle(int cx, int cy, int len, float frac, bool room) {
  float a = (-210 + 240 * clampf(frac, 0, 1)) * 0.0174533f;
  int tx = cx + (int) lroundf(cosf(a) * len), ty = cy + (int) lroundf(sinf(a) * len);
  uint16_t c = px::hex(0x16202C), hub = px::hex(0xC08A2A);
  if (room) c = lit(c, cx, cy), hub = lit(hub, cx, cy);
  else px::line(cx + 1, cy + 2, tx + 1, ty + 2, px::hex(0xC9BFA0)), px::line(cx, cy + 1, tx, ty + 1, c);
  px::line(cx, cy, tx, ty, c);
  if (room) px::put(cx, cy, hub);
  else px::disc(cx, cy, 2, hub), px::put(cx - 1, cy - 1, px::hex(0xFFF0A8));
}

// ---- layout ---------------------------------------------------------------------------------------
static const int BX = 42, BY = 106, BRAD = 38;                    // boiler front
static const int DOOR_X[2] = {24, 49}, DOOR_Y = 127;            // furnace openings, 12 x 12
static const int CX[4] = {128, 147, 166, 185}, HW[4] = {5, 6, 7, 7};  // cylinders
static const int COLS[5] = {117, 136, 155, 174, 193};           // engine columns (3 wide)
static const float CPHASE[4] = {0, 2.0944f, 4.1888f, 1.0472f};
static const int SHAFT_Y = 140, ROD_L = 32;
static const int FAN_X = 74, FAN_Y = 26, PORT_X = 102, PORT_Y = 26;
static const int LAMP_A[2] = {94, 62}, LAMP_B[2] = {218, 59}, LAMP_C[2] = {23, 60};
static const int TG_X = 218, TG_Y = 117;                        // telegraph head
static const int GD_X = 42, GD_Y = 112, CD_X = 109, CD_Y = 70;  // boiler and engine dials

inline bool arch(int i, int j) { return j >= 2 || (j == 1 && i >= 1 && i <= 10) || (j == 0 && i >= 3 && i <= 8); }

// ---- baking the static room ---------------------------------------------------------------------------
inline void bake_wall() {
  for (int y = 0; y < SH; y++)
    for (int x = 0; x < W; x++) {
      uint32_t h = hash2(x, y);
      float n = ((h & 15) - 7.5f) * 0.006f;
      uint16_t c;
      if (y < 7) c = rp(R_IRON, (y == 6 ? 0.42f : y == 0 ? 0.1f : 0.24f) + n, x, y);  // deckhead beam
      else if (y < FLOOR) {
        int row = (y - 7) / 34, sy = (y - 7) % 34, sx = (x + row * 19) % 52;
        float v = 0.5f + n - (y > 120 ? 0.1f : 0) - std::max(0, y - 132) * 0.006f;
        v += (hashf(x / 9 + row * 7, y / 13) - 0.5f) * 0.07f;                  // uneven paint
        if (sy == 0 || sx == 0) v -= 0.26f;                                    // plate seams
        else if (sy == 1 || sx == 1) v += 0.13f;
        if ((sy == 3 && x % 4 == 1) || (sx == 3 && sy % 4 == 2)) v += 0.2f;    // rivet rows
        if ((sy == 4 && x % 4 == 1) || (sx == 4 && sy % 4 == 2)) v -= 0.16f;
        c = rp(R_WALL, v, x, y);
        if (sy > 4 && sy < 5 + (int) (hash2(x, row) % 23) && hash2(x, row + 50) % 13 == 0 && x % 4 == 1)
          c = px::mix(c, px::hex(0x6A3A22), 0.45f);                            // rust weeping from a rivet
      } else if (y < HOLD_Y) {
        bool grate = x >= 78 && x < 116;
        if (y == FLOOR) c = rp(R_IRON, 0.78f, x, y);
        else if (y < FLOOR + 3) c = grate ? px::hex(x % 3 ? 0x0E1114 : 0x47525A) : rp(R_IRON, ((x + y) & 1 ? 0.55f : 0.42f) + n, x, y);
        else c = rp(R_IRON, (y == HOLD_Y - 1 ? 0.4f : 0.16f) + n + (x % 8 == 3 && y == FLOOR + 4 ? 0.3f : 0), x, y);
      } else if (y < HOLD_B) {
        float v = 0.3f + n - (y - HOLD_Y) * 0.002f + (hashf(x / 11, y / 9) - 0.5f) * 0.08f;
        int fx = x % 20;
        if (fx == 6) v += 0.2f;
        else if (fx == 7 || fx == 8) v -= 0.14f;                               // frames
        if (y == 178) v += 0.16f;
        else if (y == 179 || y == 180) v -= 0.12f;                             // stringer
        if (y - HOLD_Y < 3) v -= 0.16f;
        c = rp(R_WALL, v, x, y);
      } else c = y == HOLD_B ? rp(R_IRON, 0.5f + n, x, y) : px::hex((h % 23) == 0 ? 0x2A4650 : 0x0A1216);  // bilge
      px::put(x, y, c);
    }
  for (int x = 14; x < W; x += 30) {  // hull frames with their shadows
    for (int y = 7; y < FLOOR; y++) {
      px::put(x, y, rp(R_WALL, 0.86f, x, y)), px::put(x + 1, y, rp(R_WALL, 0.62f, x, y)), px::put(x + 2, y, rp(R_WALL, 0.2f, x, y));
      px::buf[y * W + x + 3] = dim75(px::buf[y * W + x + 3]);
    }
    for (int k = 0; k < 4; k++) px::rect(x + 3, 7 + k, 4 - k, 1, px::hex(R_IRON.c[1]));  // beam knees
  }
  for (int y = 0; y < SH; y++) {  // the cut edges of the hull
    px::put(0, y, px::hex(0x08090B)), px::put(1, y, px::hex(y % 6 ? 0x1E2328 : 0x3A424C)), px::put(2, y, px::hex(0x5C6772));
    px::put(239, y, px::hex(0x08090B)), px::put(238, y, px::hex(y % 6 ? 0x1E2328 : 0x3A424C)), px::put(237, y, px::hex(0x14181C));
  }
}

inline void bake_left() {
  // ladder to the deck hatch
  px::rect(4, 0, 12, 6, px::hex(0x06080A));
  for (int y = 3; y < 96; y++) {
    px::put(5, y, rp(R_IRON, 0.7f, 5, y)), px::put(13, y, rp(R_IRON, 0.45f, 13, y));
    if (y % 6 == 2) px::rect(6, y, 7, 1, px::hex(R_IRON.c[3])), px::rect(6, y + 1, 7, 1, px::hex(R_WALL.c[0]));
  }
  // tool rack
  slab(17, 33, 13, 2, R_WOOD, 0.55f);
  for (int k = 0; k < 3; k++) {
    int x = 19 + k * 4, len = 9 - k * 2;
    px::rect(x, 35, 1, len, px::hex(R_STEEL.c[2])), px::rect(x - 1, 35 + len, 3, 2, px::hex(R_STEEL.c[1])), px::put(x, 36 + len, px::hex(R_WALL.c[1]));
    px::buf[(37 + len) * W + x + 2] = dim75(px::buf[(37 + len) * W + x + 2]);
  }
  // shadows on the wall
  for (int j = -BRAD; j <= BRAD; j++)
    for (int i = -BRAD; i <= BRAD; i++)
      if (i * i + j * j <= BRAD * BRAD) shadow(BX + 5 + i, BY + 3 + j, 1, 1);
  shadow(53, 7, 5, 56), shadow(86, 18, 3, 20);
  // uptake and funnel
  for (int y = 50; y < 70; y++) {
    int half = 10 + (y - 50) * 12 / 16;
    half = std::min(22, half);
    for (int i = -half; i <= half; i++) px::put(BX + i, y, rp(R_BLACK, prof((i + half + 0.5f) / (2 * half + 1)) * 0.9f, BX + i, y));
  }
  vpipe(32, 7, 21, 44, R_BLACK, 0.9f);
  for (int y = 16; y < 50; y += 15) hpipe(31, y, 23, 2, R_IRON, 0.8f);
  // forced-draught fan: trunk from the deck, casing, duct into the uptake
  vpipe(69, 7, 11, 9, R_IRON, 0.85f);
  slab(52, 22, 13, 9, R_IRON, 0.38f);
  face(FAN_X, FAN_Y, 11, R_IRON, 0.45f, 2.2f);
  px::disc(FAN_X, FAN_Y, 8, px::hex(0x0B0E12));
  for (int k = 0; k < 8; k++) rivet(FAN_X + (int) lroundf(cosf(k * 0.785f + 0.39f) * 10), FAN_Y + (int) lroundf(sinf(k * 0.785f + 0.39f) * 10), R_IRON);
  plate(82, 36, "FAN");
  // saddles
  slab(11, 134, 18, 16, R_IRON, 0.3f), slab(56, 134, 18, 16, R_IRON, 0.3f);
  // boiler front
  face(BX, BY, BRAD, R_BLACK, 0.5f, 3.0f);
  for (int k = 0; k < 40; k++) {
    float a = k * 0.15708f;
    rivet(BX + (int) lroundf(cosf(a) * 33), BY + (int) lroundf(sinf(a) * 33), R_BLACK);
  }
  for (int d = 0; d < 2; d++) {  // smokebox doors with hinge straps
    int x = d ? 44 : 18;
    slab(x, 79, 23, 21, R_BLACK, 0.56f);
    px::rect(x + 1, 80, 21, 1, px::hex(R_BLACK.c[4]));
    for (int k = 0; k < 2; k++) {
      int y = 84 + k * 10;
      px::rect(d ? x + 8 : x, y, 15, 1, px::hex(R_IRON.c[3])), px::rect(d ? x + 8 : x, y + 1, 15, 1, px::hex(R_BLACK.c[0]));
    }
    px::rect(d ? x + 2 : x + 19, 88, 2, 4, px::hex(R_BRASS.c[3])), px::put(d ? x + 3 : x + 20, 91, px::hex(R_BRASS.c[1]));
  }
  for (int d = 0; d < 2; d++) {  // furnace mouths: cast frame, dark throat (the fire is drawn live)
    int x = DOOR_X[d];
    for (int j = -2; j < 14; j++)
      for (int i = -2; i < 14; i++) {
        bool in = i >= 0 && i < 12 && j >= 0 && j < 12 && arch(i, j);
        bool fr = !in && ((j >= 2 && i >= -2 && i < 14) || (j >= 0 && i >= 0 && i < 12) || (j == -1 && i >= 2 && i <= 9) || (j == 1 && i >= -1 && i <= 12));
        if (in) px::put(x + i, DOOR_Y + j, px::hex(0x120604));
        else if (fr && j < 13) px::put(x + i, DOOR_Y + j, rp(R_IRON, 0.62f - (i + j) * 0.022f, x + i, DOOR_Y + j));
      }
    px::rect(x + 1, DOOR_Y + 14, 10, 2, px::hex(0x0A0606));  // ash pit
  }
  dial_body(GD_X, GD_Y, 7, 2, 6);
  plate(9, 106, "GPU");
  // gauge glass (video memory)
  slab(67, 96, 5, 3, R_BRASS, 0.6f), slab(67, 119, 5, 3, R_BRASS, 0.5f);
  px::rect(68, 99, 3, 20, px::hex(0x0E1A20));
  // main steam: stop valve on the shell, lagged pipe over to the engine
  slab(58, 68, 7, 5, R_BRASS, 0.55f);
  vpipe(59, 50, 5, 18, R_LAG);
  hpipe(59, 46, 70, 5, R_LAG);
  vpipe(125, 46, 5, 7, R_LAG);
  for (int x = 70; x < 126; x += 11) px::rect(x, 46, 1, 5, px::hex(R_LAG.c[0]));
  for (int y = 55; y < 68; y += 6) px::rect(59, y, 5, 1, px::hex(R_LAG.c[0]));
  shadow(64, 51, 62, 2);
  slab(84, 45, 5, 7, R_BRASS, 0.5f);  // line valve and its handwheel
  px::rect(86, 40, 1, 5, px::hex(R_STEEL.c[2]));
  hpipe(82, 38, 9, 2, R_RED);
  px::rect(63, 62, 1, 6, px::hex(R_STEEL.c[2])), hpipe(60, 60, 7, 2, R_RED);
  // porthole
  face(PORT_X, PORT_Y, 9, R_BRASS, 0.55f, 2.6f);
  px::disc(PORT_X, PORT_Y, 6, px::hex(0x0A1420));
  for (int k = 0; k < 6; k++) px::put(PORT_X + (int) lroundf(cosf(k * 1.047f) * 8), PORT_Y + (int) lroundf(sinf(k * 1.047f) * 8), px::hex(R_BRASS.c[1]));
  // coal bunker door and the heap on the plates
  for (int j = 0; j < 26; j++)
    for (int i = 0; i < 24; i++)
      if (j > 4 || abs(i * 2 - 23) < 14 + j * 3) px::put(91 + i, 124 + j, px::hex(i < 2 || j < 2 || i > 21 ? R_IRON.c[2] : 0x07090B));
  for (int x = 79; x < 116; x++) {
    float hgt = 13.0f * expf(-(x - 99) * (x - 99) / 150.0f) + 1.5f * hashf(x, 5);
    for (int y = FLOOR - 1; y >= FLOOR - (int) hgt; y--) {
      uint32_t h = hash2(x, y);
      px::put(x, y, px::hex((h % 9) == 0 ? 0x5A6470 : (h % 4) == 0 ? 0x23282E : 0x121519));
    }
  }
  // lamp bracket A
  px::rect(LAMP_A[0] - 3, LAMP_A[1] - 5, 7, 2, px::hex(R_IRON.c[2])), px::rect(LAMP_A[0], LAMP_A[1] - 8, 1, 3, px::hex(R_IRON.c[2]));
}

inline void bake_right() {
  // chalkboard
  shadow(124, 11, 77, 35);
  slab(121, 8, 77, 35, R_WOOD, 0.5f);
  for (int y = 10; y < 39; y++)
    for (int x = 123; x < 196; x++) {
      float sm = hashf(x / 7, y / 5) * 0.5f + hashf(x / 3 + 40, y / 2) * 0.3f;
      px::put(x, y, px::mix(px::hex(0x1E3028), px::hex(0x40544A), sm * 0.6f));
    }
  px::rect(123, 10, 73, 1, px::hex(0x121C18)), px::rect(123, 10, 1, 29, px::hex(0x121C18));
  px::rect(122, 39, 75, 1, px::hex(R_WOOD.c[4])), px::rect(122, 40, 75, 2, px::hex(R_WOOD.c[2]));
  px::rect(130, 38, 3, 1, px::hex(0xF0ECDC)), px::rect(183, 37, 6, 2, px::hex(0x8A7A5A)), px::rect(183, 37, 6, 1, px::hex(0xB8A27A));
  // engine: shadow, cylinders, valve chests, entablature, guides, columns, bedplate
  shadow(121, 56, 84, 94);
  for (int i = 0; i < 4; i++) {
    int c = CX[i], hw = HW[i], w = hw * 2 + 1;
    vpipe(c - hw, 56, w, 30, R_GREEN);
    for (int x = c - hw + 2; x < c + hw; x += 3) shadow(x, 56, 1, 30);       // lagging strips
    for (int k = 0; k < w; k++) {
      float v = prof((k + 0.5f) / w);
      px::put(c - hw + k, 59, rp(R_BRASS, v, c - hw + k, 59)), px::put(c - hw + k, 60, rp(R_BRASS, v - 0.3f, c - hw + k, 60));
      px::put(c - hw + k, 81, rp(R_BRASS, v, c - hw + k, 81)), px::put(c - hw + k, 82, rp(R_BRASS, v - 0.3f, c - hw + k, 82));
    }
    vpipe(c - hw - 1, 53, w + 2, 3, R_IRON), vpipe(c - hw - 1, 86, w + 2, 3, R_IRON);
    px::rect(c - hw - 1, 53, w + 2, 1, px::hex(R_IRON.c[4]));
    px::rect(c - 1, 50, 3, 3, px::hex(R_BRASS.c[2])), px::put(c - 1, 50, px::hex(R_BRASS.c[4]));
    if (i < 3) {
      int x0 = c + hw + 1, x1 = CX[i + 1] - HW[i + 1] - 1;
      slab(x0, 62, x1 - x0, 20, R_GREEN, 0.22f);
    }
    px::rect(c - 4, 92, 1, 27, px::hex(R_IRON.c[2])), px::rect(c + 4, 92, 1, 27, px::hex(R_IRON.c[1]));
    px::rect(c - 4, 119, 9, 1, px::hex(R_IRON.c[1]));
  }
  plate(159, 66, "CPU");
  hpipe(116, 89, 81, 3, R_IRON);
  px::rect(114, 134, 94, 12, px::hex(0x080A0C));  // crank pits
  for (int k = 0; k < 5; k++) {
    int x = COLS[k];
    vpipe(x, 92, 3, 41, R_GREEN);
    px::rect(x, 93, 3, 1, px::hex(R_BRASS.c[3])), px::rect(x, 130, 3, 1, px::hex(R_BRASS.c[2]));
    slab(x - 2, 134, 7, 12, R_GREEN, 0.36f);
    slab(x - 2, 132, 7, 2, R_BRASS, 0.6f, false);
  }
  slab(113, 146, 96, 4, R_IRON, 0.36f);
  for (int x = 116; x < 208; x += 6) px::put(x, 148, px::hex(R_IRON.c[4]));
  slab(204, 135, 5, 11, R_GREEN, 0.36f);
  // engine dial on a bracket off the first column
  px::rect(CD_X + 5, CD_Y, 4, 1, px::hex(R_IRON.c[2])), px::rect(CD_X, CD_Y + 6, 1, 4, px::hex(R_IRON.c[2]));
  shadow(CD_X - 4, CD_Y - 3, 12, 12);
  dial_body(CD_X, CD_Y, 6, 2, 6);
  // header tank on brackets, sight tube
  shadow(212, 15, 28, 42);
  slab(208, 14, 29, 37, R_IRON, 0.5f);
  px::rect(209, 12, 27, 1, px::hex(R_IRON.c[2])), px::rect(208, 13, 29, 1, px::hex(R_IRON.c[4]));
  for (int b = 0; b < 2; b++) {
    int y = b ? 43 : 19;
    for (int x = 208; x < 237; x++) px::put(x, y, rp(R_BRASS, 0.8f - (x - 208) * 0.012f, x, y)), px::put(x, y + 1, rp(R_BRASS, 0.42f - (x - 208) * 0.008f, x, y + 1));
  }
  for (int y = 23; y < 42; y += 4) rivet(210, y, R_IRON), rivet(234, y, R_IRON);
  plate(215, 27, "MEM");
  px::rect(222, 10, 7, 3, px::hex(0xD08838)), px::rect(223, 9, 5, 1, px::hex(0xE8A450)), px::rect(221, 9, 2, 2, px::hex(0xD08838));  // the ship's cat
  px::put(221, 8, px::hex(0xD08838)), px::put(229, 12, px::hex(0x9A5E24)), px::put(230, 12, px::hex(0x9A5E24)), px::put(225, 11, px::hex(0x9A5E24));
  for (int k = 0; k < 6; k++) px::rect(210, 51 + k, 6 - k, 1, px::hex(R_IRON.c[k ? 1 : 3])), px::rect(229 + k, 51 + k, 6 - k, 1, px::hex(R_IRON.c[k ? 1 : 3]));
  slab(202, 15, 6, 3, R_BRASS, 0.62f), slab(202, 46, 6, 3, R_BRASS, 0.5f);
  px::rect(203, 18, 3, 28, px::hex(0x0E1A20));
  // feed pipe down to the plates
  vpipe(228, 57, 3, 93, R_COPPER);
  slab(227, 100, 5, 5, R_BRASS, 0.5f), hpipe(224, 98, 11, 2, R_RED);
  for (int y = 70; y < 150; y += 22) px::rect(228, y, 3, 1, px::hex(R_COPPER.c[0]));
  // signal lamp panel
  shadow(208, 72, 21, 22);
  slab(205, 69, 21, 21, R_BRASS, 0.34f);
  slab(207, 71, 17, 17, R_BLACK, 0.3f);
  for (int k = 0; k < 2; k++) px::disc(211 + k * 9, 76, 3, px::hex(R_BRASS.c[2])), px::disc(211 + k * 9, 76, 2, px::hex(0x101010));
  for (int k = 0; k < 3; k++) px::rect(211 - k, 82 + k, 1 + 2 * k, 1, px::hex(0xB08A3A)), px::rect(218 + k, 82 + k, 5 - 2 * k, 1, px::hex(0xB08A3A));  // sent, received
  // lamp bracket B
  px::rect(LAMP_B[0], LAMP_B[1] - 8, 1, 4, px::hex(R_IRON.c[2])), px::rect(LAMP_B[0] - 3, LAMP_B[1] - 5, 7, 2, px::hex(R_IRON.c[2]));
  // telegraph pedestal and head
  shadow(TG_X - 1, 128, 6, 22);
  vpipe(TG_X - 2, 126, 5, 21, R_BRASS);
  slab(TG_X - 5, 146, 11, 4, R_BRASS, 0.5f);
  px::rect(TG_X - 3, 135, 7, 1, px::hex(R_BRASS.c[4])), px::rect(TG_X - 3, 136, 7, 1, px::hex(R_BRASS.c[0]));
  face(TG_X, TG_Y, 10, R_BRASS, 0.55f, 2.4f);
  for (int j = -7; j <= 7; j++)
    for (int i = -7; i <= 7; i++)
      if (i * i + j * j <= 53) {
        float a = atan2f((float) j, (float) i);
        int sect = (int) floorf((a + 3.4034f) / 0.6981f);   // five 40-degree orders over the top
        bool top = a < -0.26f || a > 3.4f;
        float fa = (a + 3.4034f) / 0.6981f;
        bool div = fa - floorf(fa) < 0.16f && i * i + j * j > 8;
        px::put(TG_X + i, TG_Y + j, px::hex(!top ? 0x22262A : div ? 0x3A3A36 : sect == 4 ? 0xE8B8A0 : 0xF0E8CE));
      }
}

inline void bake_light(int y0, int y1) {
  auto fall = [](float dx, float dy, float r) { return 1.0f / (1.0f + (dx * dx + dy * dy) / (r * r)); };
  for (int y = y0; y < y1; y++)
    for (int x = 0; x < W; x++) {
      float a = fall(x - LAMP_A[0], (y - LAMP_A[1]) * 1.1f, 38), b = fall(x - LAMP_B[0], (y - LAMP_B[1]) * 1.1f, 34);
      a += 0.55f * fall(x - LAMP_C[0], y - LAMP_C[1], 26);
      if (y < 7) a *= 0.4f, b *= 0.4f;
      float w = a + b;
      if (y >= HOLD_Y) w = w * 0.15f + fall(x - 97, y - 156, 13) * 0.45f + 0.75f * (fall(x - 42, y - 164, 24) + fall(x - 204, y - 164, 24));   // light falls through the grating
      int wi = (int) (clampf(w, 0, 1) * 255);
      lmap[y * W + x] = wi;
      float f = 0;
      if (y < HOLD_Y && x < 150) {
        f = fall(x - 55, y - 134, 15) + 0.4f * fall(x - 30, y - 134, 10);
        if (y < 100) f *= clampf((y - 76) / 24.0f, 0, 1);
        if (y >= FLOOR) f *= 1.3f;
      }
      fmap[y * W + x] = (int) (clampf(f, 0, 1) * 255);
      bg[y * W + x] = shade(bg[y * W + x], wi, amb_at(y));
    }
}

inline void bake_lamps() {
  for (int k = 0; k < 5; k++) {
    int x = k == 0 ? LAMP_A[0] : k == 1 ? LAMP_B[0] : k == 2 ? LAMP_C[0] : k == 3 ? 42 : 204, y = k == 0 ? LAMP_A[1] : k == 1 ? LAMP_B[1] : k == 2 ? LAMP_C[1] : 163;
    if (k >= 2) px::rect(x - 3, y - 5, 7, 2, px::hex(0x2A3238)), px::rect(x, y - (k == 2 ? 8 : 6), 1, 3, px::hex(0x2A3238));
    glow(x, y, k < 2 ? 13 : 9, 120, 84, 36);
    px::rect(x - 1, y - 3, 3, 5, px::hex(0xFFE9A8)), px::rect(x - 2, y - 2, 5, 3, px::hex(0xFFE9A8));
    px::put(x, y - 1, px::hex(0xFFFFFF));
    px::rect(x - 2, y + 2, 5, 1, px::hex(0x6A4A1C)), px::put(x - 2, y, px::hex(0x8A6A2C)), px::put(x + 2, y, px::hex(0x8A6A2C));
  }
}

inline bool bake_step() {  // one slice per frame; true when the room is ready
  if (stage == 0) {
    bg = (uint16_t *) heap_caps_malloc(W * 240 * 2, MALLOC_CAP_SPIRAM);
    lmap = (uint8_t *) heap_caps_malloc(W * SH, MALLOC_CAP_SPIRAM);
    fmap = (uint8_t *) heap_caps_malloc(W * SH, MALLOC_CAP_SPIRAM);
    stage = (bg && lmap && fmap) ? 1 : -1;
    return false;
  }
  if (stage < 0) return false;
  uint16_t *save = px::buf;
  px::buf = bg;
  if (stage == 1) bake_wall();
  else if (stage == 2) bake_left();
  else if (stage == 3) bake_right();
  else if (stage == 4) bake_light(0, 104);
  else if (stage == 5) bake_light(104, SH), bake_lamps();
  px::buf = save;
  return ++stage >= 6;
}

// ---- crew -----------------------------------------------------------------------------------------
// 12 px wide; uppers are 10 rows, legs 7. Keys: k dark, s skin, d skin shade, c cap, C cap shade, t top,
// T top shade, p trousers, P trouser shade, r neckerchief, b brass, w rag.
static const char *const E_STAND[] = {"....ccc.....", "...ccccc....", "...CCCCCkk..", "...kssss....", "...ksskd....",
                                      "....sssd....", "...ttttt....", "..ttttttT...", "..tttttTT...", "..ttttsTT..."};
static const char *const E_CAN[] = {"....ccc.....", "...ccccc....", "...CCCCCkk..", "...kssss....", "...ksskd....",
                                    "....sssd....", "...ttttt....", "..ttttttT...", "..tttttTtsb.", "..tttttT.bbb"};
static const char *const E_OIL1[] = {"....ccc.....", "...ccccc....", "...CCCCCkk..", "...kssss....", "...ksskd..b.",
                                     "....sssd.bb.", "...tttttts..", "..ttttttT...", "..tttttTT...", "..tttttTT..."};
static const char *const E_OIL2[] = {"....ccc.....", "...ccccc....", "...CCCCCkk..", "...kssss....", "...ksskd....",
                                     "....sssd.bbb", "...ttttttsb.", "..ttttttT...", "..tttttTT...", "..tttttTT..."};
static const char *const E_WIPE1[] = {"....ccc.....", "...ccccc....", "...CCCCCkk..", "...ksssww...", "...ksskds...",
                                      "....sssdt...", "...tttttt...", "..ttttttT...", "..tttttTT...", "..tttttTT..."};
static const char *const E_WIPE2[] = {"....ccc.....", "...ccccc....", "...CCCCCkk..", "...kssssww..", "...ksskdst..",
                                      "....sssd.t..", "...tttttt...", "..ttttttT...", "..tttttTT...", "..tttttTT..."};
static const char *const E_PANIC1[] = {".s..ccc..s..", ".t.ccccc.t..", ".t.CCCCCkt..", ".ttkssss.t..", "..tksskdtt..",
                                       "..ttsssdt...", "...ttttt....", "...tttttT...", "...ttttTT...", "...ttttTT..."};
static const char *const E_PANIC2[] = {"s...ccc...s.", ".t.ccccc.t..", ".t.CCCCCkt..", "..tkssss.t..", "..tksskdt...",
                                       "...tsssdt...", "...ttttt....", "...tttttT...", "...ttttTT...", "...ttttTT..."};
static const char *const L_STAND[] = {"...ppppP....", "...ppppP....", "...pp.pP....", "...pp.pP....", "...pp.pP....",
                                      "...kk.kk....", "...kkk.kkk.."};
static const char *const L_STEP[] = {"...ppppP....", "...pppppP...", "..ppp.ppP...", "..pp...pP...", ".pp....ppP..",
                                     ".kk.....kk..", ".kkk....kkk."};
static const char *const L_STEP2[] = {"...ppppP....", "...PppppP...", "..PPp.ppp...", "..PP...pp...", ".PP....ppp..",
                                      ".kk.....kk..", ".kkk....kkk."};
static const char *const L_PASS[] = {"...ppppP....", "...ppppP....", "....pppP....", "....ppP.....", "...kppP.....",
                                     "...k.kk.....", ".....kkk...."};
static const char *const L_BRACE[] = {"...ppppP....", "...ppppP....", "..ppp.ppP...", "..pp...pP...", "..pp...pP...",
                                      "..kk...kk...", ".kkk...kkk.."};
static const char *const E_NAP[] = {"...ccc......", "..ccccc.....", "..CCCCCkk...", "..ksssd.....", "..ktttt.....", "..ttttT.....",
                                    "..ttsstT....", "..ttttTpp...", "..pppppppPkk", "..PPPPPPPPkk"};
static const char *const K_HOLD[] = {"....ccc.....", "...cccccC...", "...kssss....", "...ksskd....", "....sssd....",
                                     "....rrr.....", "...ttttt....", "..sttttTs...", "..sdttTTdss.", "...tttTT...."};
static const char *const K_LEAN[] = {"....ccc.....", "...cccccC...", "...kssss....", "...ksskd....", "....sssd....",
                                     "....rrr.....", "...ttttss...", "..stttTTs...", "..sdttTT....", "...tttTT...."};
static const char *const K_WIPE1[] = {"....ccc.....", "...cccccC...", "...kssssd...", "...ksskds...", "....sssds...",
                                      "....rrr.s...", "...ttttts...", "..sttttT....", "..sdttTT....", "...tttTT...."};
static const char *const K_WIPE2[] = {"....ccc.....", "...cccccC...", "...ksssdd...", "...ksskd.s..", "....sssd.s..",
                                      "....rrr.s...", "...ttttts...", "..sttttT....", "..sdttTT....", "...tttTT...."};
static const char *const K_PANIC1[] = {".s..ccc..s..", ".s.cccccCs..", ".s.kssss.s..", "..sksskds...", "..s.sssds...",
                                       "...srrrs....", "...ttttt....", "...ttttT....", "...tttTT....", "...tttTT...."};
static const char *const K_PANIC2[] = {"s...ccc...s.", ".s.cccccCs..", ".s.kssss.s..", "..sksskds...", "....sssd....",
                                       "...srrrs....", "...ttttt....", "...ttttT....", "...tttTT....", "...tttTT...."};
static const char *const K_SCOOP[] = {"............", "............", "......ccc...", ".....cccccC.", ".....kssss..", ".....ksskd..",
                                      "....ttrsss..", "...tttttTs..", "..ttttTTTss.", "..tttTT..ss.", "..ppppP.....", "...pppP.....",
                                      "..ppp.ppP...", "..pp...pP...", "..pp...pP...", "..kk...kk...", ".kkk...kkk.."};
static const char *const K_THROW[] = {"............", ".....ccc....", "....cccccC..", "....kssss...", "....ksskd...", ".....sssd...",
                                      "....trrtsss.", "...tttttTsss", "...ttttTT...", "...tttTT....", "...ppppP....", "..pppppP....",
                                      "..pp..ppP...", ".pp....pP...", ".pp....ppP..", ".kk.....kk..", "kkk.....kkk."};
static const char *const K_NAP[] = {"..cccc......", ".cccccCC....", "..kcccC.....", "..kssd......", "..srrt......", "..sttT......",
                                    "..sdssT.....", "..tttTTpp...", "..pppppppPkk", "..PPPPPPPPkk"};
static const char KEYS[] = "ksdcCtTpPrbw";
static const uint32_t PAL_E[12] = {0x1A1410, 0xE8B890, 0xB8805C, 0xE8E4D8, 0xA8A498, 0x5088C8, 0x3460A0,
                                   0x4474B0, 0x2C5084, 0xC03024, 0xE6BC52, 0xEDE6D0};
static const uint32_t PAL_K[12] = {0x1A1410, 0xD8A47C, 0xA8744C, 0x6A5238, 0x463424, 0xD8D2BE, 0xA09880,
                                   0x7A7468, 0x504C44, 0xC03024, 0xE6BC52, 0xEDE6D0};

enum Pose { WORK, WIPE, NAP, PANIC };
inline bool live() { return rx_ms && esphome::millis() - rx_ms < 15000; }
inline Pose pose_for(float temp) {
  uint32_t now = esphome::millis();
  if (!live()) return NAP;
  if (panic_ms && now - panic_ms < 3500) return PANIC;
  if (idle_ms && now - idle_ms > 20000) return NAP;
  if (temp > 74 && (now / 2600) % 3 == 0) return WIPE;
  return WORK;
}
inline void spr(int x, int y, const char *const *rows, int n, const uint32_t *pal, bool flip, int lx, int ly) {
  uint16_t cols[12];
  int w = lmap ? std::max<int>(lmap[ly * W + lx], 120) : 255;
  for (int i = 0; i < 12; i++) cols[i] = shade(px::hex(pal[i]), w, 215);
  px::sprite(x, y, rows, n, KEYS, cols, flip);
}
inline void zzz(int x, int y) {
  for (int k = 0; k < 2; k++) {
    float ph = fmodf(t_s * 0.22f + k * 0.5f, 1.0f);
    int zx = x + (int) (ph * 5) + (int) lroundf(sinf(ph * 6.28f)), zy = y - (int) (ph * 12);
    tiny(zx, zy, "Z", px::mix(px::hex(0x9AB0C0), px::get(zx, zy), ph * 0.8f));
  }
}

struct Stoker { float ph = 0; bool door_open = false; };
struct Engineer { float x = 204, wait = 6, step = 0; int goal = 2; bool right = true; };
inline Stoker stk;
inline Engineer eng;
static const int STATION[3] = {136, 174, 204};

inline void draw_stoker(float dt, Pose p, float g) {
  const int fx = 74, x0 = fx - 5, y0 = FLOOR - 17, lx = fx, ly = FLOOR - 8;
  stk.door_open = false;
  if (p == NAP) {
    spr(70, FLOOR - 10, K_NAP, 10, PAL_K, true, lx, ly);
    for (int k = 0; k < 13; k++) dput(66 - k / 3, FLOOR - 13 + k, k > 10 ? 0x6E7B84 : 0x7A5030);  // shovel propped up
    zzz(72, FLOOR - 17);
    return;
  }
  auto shovel = [&](bool flip, int hx, int hy, int bx, int by, bool loaded) {
    auto X = [&](int c) { return flip ? x0 + 11 - c : x0 + c; };
    int n = std::max(abs(bx - hx), abs(by - hy));
    for (int i = 0; i <= n; i++) dput(X(hx + (bx - hx) * i / n), y0 + hy + (by - hy) * i / n, 0x8A5C34);
    int px0 = std::min(X(bx), X(bx + 2));
    drect(px0, y0 + by, 3, 2, 0x6E7B84), dput(px0, y0 + by, 0xA9B4BA);
    if (loaded) drect(px0, y0 + by - 1, 3, 1, 0x15181C), dput(px0 + 1, y0 + by - 2, 0x23282E);
  };
  stk.door_open = g >= 0.1f;
  if (p == PANIC) {
    int f = (int) (t_s * 5) & 1;
    spr(x0, y0 - f, f ? K_PANIC2 : K_PANIC1, 10, PAL_K, true, lx, ly), spr(x0, y0 + 10, f ? L_STAND : L_BRACE, 7, PAL_K, true, lx, ly);
    for (int k = 0; k < 11; k++) dput(82 + k, FLOOR - 1, k > 8 ? 0x6E7B84 : 0x8A5C34);  // dropped shovel
    px::text(fx - 2, y0 - 10, "!", K_RED);
    return;
  }
  if (p == WIPE) {
    int f = (int) (t_s * 2.5f) & 1;
    spr(x0, y0, f ? K_WIPE2 : K_WIPE1, 10, PAL_K, true, lx, ly), spr(x0, y0 + 10, L_BRACE, 7, PAL_K, true, lx, ly);
    for (int k = 0; k < 12; k++) dput(x0 + 1, y0 + 5 + k, k > 9 ? 0x6E7B84 : 0x8A5C34);
    return;
  }
  if (g < 0.1f) {  // nothing to feed: lean on the shovel and watch the fire
    spr(x0, y0, K_LEAN, 10, PAL_K, true, lx, ly), spr(x0, y0 + 10, L_STAND, 7, PAL_K, true, lx, ly);
    for (int k = 0; k < 11; k++) dput(x0 + 3, y0 + 6 + k, k > 8 ? 0x6E7B84 : 0x8A5C34);
    return;
  }
  stk.door_open = true;
  stk.ph += dt / (3.2f - 1.9f * g) * 6;
  if (stk.ph >= 6) stk.ph -= 6;
  int f = (int) stk.ph;
  float sub = stk.ph - f;
  bool flip = f >= 2 && f <= 4;
  if (f == 0) {
    spr(x0, y0, K_SCOOP, 17, PAL_K, false, lx, ly), shovel(false, 7, 8, 13, 14, false);
  } else if (f == 3) {
    spr(x0, y0, K_THROW, 17, PAL_K, true, lx, ly), shovel(true, 8, 7, 15, 6, false);
    for (int k = 0; k < 3; k++) dput(x0 - 6 - k * 3 - (int) (sub * 5), y0 + 5 - k + (int) (sub * 3), k ? 0x23282E : 0x121519);
  } else {
    spr(x0, y0, K_HOLD, 10, PAL_K, flip, lx, ly), spr(x0, y0 + 10, L_BRACE, 7, PAL_K, flip, lx, ly);
    if (f == 4 || f == 5) shovel(flip, 6, 10, 12, 5, false);
    else shovel(flip, 5, 9, 13, 8, true);
  }
}

inline void draw_engineer(float dt, Pose p, float load) {
  int ly = FLOOR - 8;
  if (p == NAP) eng.goal = 2;
  else if (p == PANIC) {
    eng.wait -= dt * 6;
    if (eng.wait <= 0) eng.goal = (eng.goal + 1 + (px::rnd() & 1)) % 3, eng.wait = 5;
  } else {
    eng.wait -= dt;
    if (eng.wait <= 0) eng.goal = (eng.goal + 1) % 3, eng.wait = 18 - 11 * load + px::frange(0, 4);
  }
  float gx = STATION[eng.goal], d = gx - eng.x, speed = p == PANIC ? 26 : 7 + 12 * load;
  bool moving = fabsf(d) > 0.7f;
  if (moving) eng.x += (d > 0 ? 1 : -1) * std::min(fabsf(d), speed * dt), eng.right = d > 0, eng.step += dt * speed * 0.42f;
  int fx = (int) lroundf(eng.x), x0 = fx - 5, y0 = FLOOR - 17;
  if (p == NAP && !moving) {  // sits against the telegraph pedestal
    spr(203, FLOOR - 10, E_NAP, 10, PAL_E, true, fx, ly);
    zzz(207, FLOOR - 17);
    return;
  }
  bool flip = !eng.right;
  int st = (int) eng.step & 3;
  const char *const *legs = !moving ? L_STAND : st == 0 ? L_STEP : st == 2 ? L_STEP2 : L_PASS;
  int bob = moving && (st & 1) ? -1 : 0;
  const char *const *up = E_CAN;
  if (p == PANIC) {
    up = ((int) (t_s * 5) & 1) ? E_PANIC2 : E_PANIC1;
    if (!moving) legs = ((int) (t_s * 5) & 1) ? L_STAND : L_BRACE;
    px::text(fx - 2, y0 - 10, "!", K_RED);
  } else if (!moving) {
    if (p == WIPE) up = ((int) (t_s * 2.5f) & 1) ? E_WIPE2 : E_WIPE1, flip = false;
    else if (eng.goal < 2) up = ((int) (t_s * (0.8f + load * 1.6f)) & 1) ? E_OIL2 : E_OIL1, flip = false;
    else up = E_STAND, flip = false;
  }
  spr(x0, y0 + bob, up, 10, PAL_E, flip, fx, ly), spr(x0, y0 + 10, legs, 7, PAL_E, flip, fx, ly);
}

// ---- moving machinery -----------------------------------------------------------------------------
inline void draw_porthole() {
  float hr = clock_ok ? clock_h + clock_m / 60.0f : 12.0f;
  float day = clampf((hr - 5.5f) / 1.5f, 0, 1) * clampf((19.5f - hr) / 1.5f, 0, 1);
  float tw = clampf(1 - fabsf(hr - 6.3f) / 1.2f, 0, 1) + clampf(1 - fabsf(hr - 18.7f) / 1.2f, 0, 1);
  int roll = (int) lroundf(sinf(t_s * 0.5f) * 1.2f);
  for (int j = -6; j <= 6; j++)
    for (int i = -6; i <= 6; i++) {
      if (i * i + j * j > 38) continue;
      float v = (j + 6) / 12.0f;
      uint16_t top = px::mix(px::hex(0x050814), px::hex(0x3C86D4), day), bot = px::mix(px::hex(0x0E1830), px::hex(0xA6D0F0), day);
      bot = px::mix(bot, px::hex(0xF29A52), tw * 0.85f), top = px::mix(top, px::hex(0x6A5A9A), tw * 0.5f);
      uint16_t c = px::mix(top, bot, clampf(v * 1.6f, 0, 1));
      if (j > 2 + roll) {
        c = px::mix(px::mix(px::hex(0x060C18), px::hex(0x1E5E8C), day), px::hex(0x8A5A5A), tw * 0.4f);
        if (((i * 3 + j * 5 + (int) (t_s * 1.5f)) % 7) == 0) c = px::mix(c, bot, 0.5f);
      } else if (day < 0.3f && hash2(i + 9, j + 9) % 11 == 0) c = px::hex(0xD8E0F0);
      px::put(PORT_X + i, PORT_Y + j, c);
    }
  if (day < 0.3f) px::disc(PORT_X + 2, PORT_Y - 3, 1, px::hex(0xF4F0DC));
  else if (tw < 0.5f) px::put(PORT_X - 2, PORT_Y - 3, px::hex(0xFFFFFF)), px::put(PORT_X - 1, PORT_Y - 3, px::hex(0xF0F6FF)), px::put(PORT_X - 2, PORT_Y - 2, px::hex(0xE0ECFA));
  px::add_light(PORT_X - 4, PORT_Y - 3, 50, 50, 50), px::add_light(PORT_X - 3, PORT_Y - 4, 50, 50, 50);
}

inline void draw_fan(float dt) {
  fan_a += dt * (e_fan > 0.02f ? 0.7f + 2.4f * e_fan : 0);
  if (fan_a > 6.2832f) fan_a -= 6.2832f;
  if (e_fan > 0.45f)
    for (int j = -7; j <= 7; j++)
      for (int i = -7; i <= 7; i++)
        if (i * i + j * j <= 52 && ((i + j) & 1)) dput(FAN_X + i, FAN_Y + j, 0x2A3238);  // blur at speed
  for (int k = 0; k < 3; k++)
    for (int t = 2; t <= 7; t++)
      for (int w = -2; w <= 2; w++) {
        float a = fan_a + k * 2.0944f + w * 0.13f;
        dput(FAN_X + (int) lroundf(cosf(a) * t), FAN_Y + (int) lroundf(sinf(a) * t), w == -2 ? 0xA9B4BA : w == 2 ? 0x2A3238 : 0x6E7B84);
      }
  px::disc(FAN_X, FAN_Y, 1, lit(px::hex(0xC08A2A), FAN_X, FAN_Y));
  dput(FAN_X, FAN_Y, 0xFFF0A8);
}

inline void chalk(int x, int y, const char *s, int max_chars) {
  for (int i = 0; s[i] && i < max_chars; i++) {
    const uint8_t *g = px::glyph(s[i]);
    for (int r = 0; r < 7; r++)
      for (int k = 0; k < 5; k++)
        if (g[r] & (16 >> k)) {
          int xx = x + i * 6 + k + (r < 3 ? 1 : 0), yy = y + r;   // a slight slant
          uint32_t h = hash2(xx * 3 + i, yy);
          px::put(xx, yy, px::mix(px::get(xx, yy), lit(px::hex(0xE8E8DC), xx, yy), (h % 5) == 0 ? 0.45f : 0.9f));
        }
  }
}
inline void draw_board() {
  if (!live()) return;
  for (int i = 0; i < S.nproc; i++) {
    char b[8];
    snprintf(b, sizeof b, "%d", (int) lroundf(S.proc[i].cpu));
    int n = (int) strlen(b);
    chalk(125, 12 + i * 9, S.proc[i].name.c_str(), 10 - n);
    chalk(194 - n * 6, 12 + i * 9, b, 3);
  }
}

inline void draw_instruments() {
  // gauge glass, sight tube
  int vr = (int) lroundf(clampf(e_vram, 0, 1) * 18), mr = (int) lroundf(clampf(e_mem / 100, 0, 1) * 26);
  for (int k = 0; k < vr; k++) dput(68, 118 - k, 0x8AD8F0), dput(69, 118 - k, 0x3E9CC8), dput(70, 118 - k, 0x2A7AA8);
  for (int k = 0; k < mr; k++) dput(203, 45 - k, 0x8AD8F0), dput(204, 45 - k, 0x3E9CC8), dput(205, 45 - k, 0x2A7AA8);
  dput(206, 45 - 23, 0xC03024);  // nine-tenths mark
  needle(GD_X, GD_Y, 4, (e_gt - 30) / 60, true);
  needle(CD_X, CD_Y, 3, S.cpu_temp > 0 ? (e_ct - 30) / 60 : e_cpu / 100, true);
  // signal lamps: steady, brighter with traffic, a slow breath
  for (int k = 0; k < 2; k++) {
    float lv = (k ? e_dn : e_up) * (0.85f + 0.15f * sinf(t_s * 1.1f + k * 2));
    int x = 211 + k * 9, y = 76;
    uint16_t on = px::hex(k ? 0x7CF08A : 0xFFC050), off = px::hex(k ? 0x12301A : 0x3A2408);
    px::disc(x, y, 2, px::mix(off, on, lv));
    if (lv > 0.05f) px::put(x - 1, y - 1, px::mix(off, px::hex(0xFFFFFF), lv)), glow(x, y, 6, k ? 20 * lv : 70 * lv, 60 * lv, k ? 26 * lv : 10 * lv);
  }
  // telegraph handle
  float a = (-160 + e_ord * 28) * 0.0174533f;
  int hx = TG_X + (int) lroundf(cosf(a) * 12), hy = TG_Y + (int) lroundf(sinf(a) * 12);
  px::line(TG_X, TG_Y, hx, hy, lit(px::hex(0x8A5A1C), TG_X, TG_Y));
  px::line(TG_X, TG_Y, TG_X + (int) lroundf(cosf(a) * 7), TG_Y + (int) lroundf(sinf(a) * 7), lit(px::hex(0xC03024), TG_X, TG_Y));
  px::disc(hx, hy, 1, lit(px::hex(0xE6BC52), hx, hy)), px::put(hx, hy - 1, lit(px::hex(0xFFF0A8), hx, hy));
  px::disc(TG_X, TG_Y, 1, lit(px::hex(0xC08A2A), TG_X, TG_Y));
}

inline void draw_engine(float dt) {
  crank += dt * (live() ? 0.5f + 7.0f * e_cpu / 100 : 0);
  if (crank > 6.2832f) crank -= 6.2832f;
  for (int x = 114; x < 208; x++) dput(x, SHAFT_Y - 1, 0x9AA8B0), dput(x, SHAFT_Y, 0x6A7880), dput(x, SHAFT_Y + 1, 0x3A444C);
  for (int k = 0; k < 5; k++) drect(COLS[k] - 2, 138, 7, 5, 0x154233), drect(COLS[k] - 2, 138, 7, 1, 0x358262);  // bearings in front
  for (int i = 0; i < 4; i++) {
    float th = crank + CPHASE[i], r = 1.5f + 4.5f * e_cyl[i];
    int c = CX[i], pin = SHAFT_Y - (int) lroundf(r * cosf(th)), ch = pin - ROD_L;
    bool front = sinf(th) > 0;
    for (int y = 92; y < ch - 2; y++) dput(c, y, 0xCCD6DA), dput(c + 1, y, 0x6A7880);          // piston rod
    drect(c - 3, ch - 2, 7, 1, 0xE6BC52), drect(c - 3, ch - 1, 7, 2, 0xC08A2A), drect(c - 3, ch + 1, 7, 1, 0x8A5A1C);  // crosshead
    dput(c - 3, ch - 2, 0xFFF0A8);
    for (int y = ch + 2; y < pin - 2; y++) dput(c - 1, y, 0xCCD6DA), dput(c, y, 0x9AA8B0), dput(c + 1, y, 0x4A565E);   // connecting rod
    int y0 = std::min(pin, SHAFT_Y), hgt = abs(pin - SHAFT_Y) + 1;                                // crank webs
    drect(c - 5, y0 - 1, 2, hgt + 2, front ? 0x6E7B84 : 0x2A3238), drect(c + 4, y0 - 1, 2, hgt + 2, front ? 0x47525A : 0x1C2228);
    if (front) drect(c - 5, y0 - 1, 1, hgt + 2, 0xA9B4BA);
    drect(c - 3, pin - 2, 7, 5, 0xC08A2A), drect(c - 3, pin - 2, 7, 1, 0xE6BC52), drect(c - 3, pin, 7, 1, 0x4A2E10);   // big end
    drect(c - 3, pin + 2, 7, 1, 0x8A5A1C);
  }
  // barring wheel on the shaft end: its teeth roll past
  for (int y = 127; y < FLOOR; y++) {
    float u = (y - 127 + 0.5f) / 26.0f;
    for (int x = 198; x < 204; x++) dput(x, y, R_IRON.c[(int) clampf(prof(u) * 4.2f, 0, 4)]);
    dput(198, y, 0xC03024);
  }
  for (int k = 0; k < 12; k++) {
    float a = crank + k * 0.5236f;
    int y = SHAFT_Y + (int) lroundf(sinf(a) * 13);
    if (cosf(a) > 0.1f && y < FLOOR && y >= 127) drect(199, y, 5, 1, 0x14181C);
  }
}

inline void crate(int x, int y, int kind, int lx, int ly) {  // 8 wide, 7 tall, standing on y + 7
  auto c = [&](uint32_t h) { return lit(px::hex(h), lx, ly); };
  if (kind == 4) {  // barrel
    static const uint32_t B[6] = {0x7A5030, 0xC89860, 0xA07040, 0x7A5030, 0x543420, 0x2E1C10};
    for (int i = 0; i < 6; i++) px::rect(x + 1 + i, y + (i == 0 || i == 5 ? 1 : 0), 1, i == 0 || i == 5 ? 5 : 7, c(B[i]));
    px::rect(x + 1, y + 1, 6, 1, c(0x47525A)), px::rect(x + 1, y + 5, 6, 1, c(0x47525A));
  } else if (kind == 5) {  // sacks
    px::rect(x, y + 3, 8, 4, c(0xA8946A)), px::rect(x + 1, y + 2, 6, 1, c(0xC8B48A)), px::rect(x, y + 6, 8, 1, c(0x6A5A3C));
    px::rect(x + 4, y + 3, 1, 3, c(0x6A5A3C)), px::rect(x + 1, y + 3, 2, 1, c(0xD8C89C));
  } else if (kind == 6) {  // steel drum
    static const uint32_t B[6] = {0x47525A, 0xA9B4BA, 0x6E7B84, 0x47525A, 0x2A3238, 0x14181C};
    for (int i = 0; i < 6; i++) px::rect(x + 1 + i, y, 1, 7, c(B[i]));
    px::rect(x + 1, y + 2, 6, 1, c(0x2A3238)), px::rect(x + 1, y + 4, 6, 1, c(0x2A3238)), px::rect(x + 1, y, 6, 1, c(0x8A1C18));
  } else {
    const Ramp &r = kind == 3 ? R_MAHOG : kind == 7 ? R_GREEN : R_WOOD;
    px::rect(x, y, 8, 7, c(r.c[2]));
    px::rect(x, y, 8, 1, c(r.c[4])), px::rect(x, y, 1, 7, c(r.c[3])), px::rect(x + 7, y, 1, 7, c(r.c[0])), px::rect(x, y + 6, 8, 1, c(r.c[0]));
    if (kind == 1) px::rect(x + 1, y + 3, 6, 1, c(r.c[1]));
    else if (kind == 2) px::rect(x + 3, y + 1, 1, 5, c(r.c[1])), px::rect(x + 4, y + 1, 1, 5, c(r.c[3]));
    else for (int k = 1; k < 6; k++) px::put(x + k + 1 - (k > 3), y + k, c(r.c[1]));
  }
}
inline void draw_holds() {
  int n = std::max(1, S.ndisk);
  for (int i = 0; i < n; i++) {
    int x0 = i * W / n, x1 = (i + 1) * W / n;
    if (i > 0)
      for (int y = HOLD_Y; y < HOLD_B; y++) {
        dput(x0 - 1, y, 0x6E7B84), dput(x0, y, 0x47525A), dput(x0 + 1, y, 0x14181C);
        if (y % 5 == 0) dput(x0, y, 0xA9B4BA);
      }
    if (i >= S.ndisk) continue;
    const Disk &d = S.disk[i];
    int cols = (x1 - x0 - 8) / 9, cap = cols * 5, full = (int) lroundf(cap * clampf(d.pct, 0, 100) / 100);
    int left = x0 + 5 + ((x1 - x0 - 8) - cols * 9) / 2;
    for (int k = 0; k < full; k++) {
      int col = k % cols, row = k / cols;
      uint32_t h = hash2(i * 31 + col, row * 7 + 3);
      int kind = (h >> 3) % 13;
      kind = kind > 7 ? kind - 8 : kind;
      if (kind == 5 && row > 0) kind = 1;
      crate(left + col * 9, HOLD_B - 7 - row * 7, kind, left + col * 9, HOLD_B - 20);
    }
    char b[12];
    snprintf(b, sizeof b, "%c %d%%", d.letter, (int) lroundf(d.pct));
    int w = (int) strlen(b) * 4 + 3;
    px::rect(x0 + 5, HOLD_Y + 2, w, 9, px::hex(0x10181C)), px::rect(x0 + 5, HOLD_Y + 2, w, 1, px::hex(0x2A3A40));
    tiny(x0 + 7, HOLD_Y + 4, b, px::hex(d.pct > 90 ? 0xE85A40 : 0xD8CFA8));
  }
}

inline void draw_fire(float lvl) {
  for (int d = 0; d < 2; d++) {
    int x = DOOR_X[d];
    bool open = d == 1 && stk.door_open;
    float f = lvl * (d ? 1.0f : 0.85f);
    for (int j = 0; j < 12; j++)
      for (int i = 0; i < 12; i++) {
        if (!arch(i, j)) continue;
        float n = 0.5f + 0.27f * sinf(t_s * 2.3f + i * 0.9f + d * 2) + 0.23f * sinf(t_s * 1.5f - i * 0.6f + d);
        float hgt = (1.6f + 10 * f) * (0.55f + 0.45f * n), fb = 11 - j + (((i ^ j) & 1) ? 0.45f : 0.0f);
        uint32_t c = fb < hgt * 0.34f ? 0xFFF0A0 : fb < hgt * 0.68f ? 0xFFA030 : fb < hgt ? 0xD8431C : fb < hgt + 2 ? 0x6A1A0A : 0x220A06;
        px::put(x + i, DOOR_Y + j, px::hex(c));
      }
    if (open) {  // the door swung back on its hinges
      for (int j = 1; j < 12; j++) px::put(x + 12, DOOR_Y + j, px::hex(0xC87840)), px::put(x + 13, DOOR_Y + j, px::hex(0x5A3A2A));
    } else {
      uint16_t slot = px::mix(px::hex(0x5A1608), px::hex(0xFFB040), clampf(0.25f + f, 0, 1));
      for (int j = 0; j < 12; j++)
        for (int i = 0; i < 12; i++)
          if (arch(i, j)) {
            bool s = j >= 5 && j <= 8 && (i == 2 || i == 5 || i == 8);
            uint16_t c = s ? slot : lit(rp(R_IRON, 0.46f - (i + j) * 0.02f + (j == 0 || i == 0 ? 0.2f : 0), x + i, DOOR_Y + j), x + i, DOOR_Y + j);
            px::put(x + i, DOOR_Y + j, c);
          }
      px::rect(x + 10, DOOR_Y + 5, 2, 2, lit(px::hex(0xC08A2A), x, DOOR_Y));
    }
  }
}
inline void firelight(float lvl) {
  int a = (int) (clampf(lvl, 0, 1) * 256);
  for (int y = 80; y < HOLD_Y; y++) {
    const uint8_t *f = fmap + y * W;
    uint16_t *row = px::buf + y * W;
    for (int x = 0; x < 150; x++) {
      if (f[x] < 5) continue;
      int k = (f[x] * a) >> 8, r, g, b;
      px::unpack(row[x], r, g, b);
      r += ((r + 34) * k * 3) >> 9, g += ((g + 16) * k) >> 9, b -= (b * k) >> 10;
      row[x] = px::rgb(std::min(255, r), std::min(255, g), b);
    }
  }
}
inline void heat_tint(float gk, float ck) {  // a hot shell, and cylinder heads only when the engine is pegged
  if (gk > 0.02f)
    for (int j = -BRAD; j <= BRAD; j++)
      for (int i = -BRAD; i <= BRAD; i++) {
        int d2 = i * i + j * j;
        if (d2 > BRAD * BRAD) continue;
        float k = gk * (0.35f + 0.65f * clampf((j + 20) / 50.0f, 0, 1));
        px::add_light(BX + i, BY + j, (int) (62 * k), (int) (12 * k), 0);
      }
  if (ck > 0.02f)
    for (int i = 0; i < 4; i++)
      for (int y = 53; y < 89; y++)
        for (int x = CX[i] - HW[i] - 1; x <= CX[i] + HW[i] + 1; x++) {
          float k = ck * (1 - (y - 53) / 60.0f);
          int r, g, b;
          px::unpack(px::buf[y * W + x], r, g, b);
          px::buf[y * W + x] = px::rgb(std::min(255, r + (int) (70 * k)), (int) (g * (1 - 0.4f * k)), (int) (b * (1 - 0.6f * k)));
        }
}

struct Puff { float x, y, age, life; };
inline Puff puffs[12];
inline void steam(float dt) {
  auto spawn = [&](float x, float y) {
    for (auto &p : puffs)
      if (p.life <= 0) { p = {x, y, 0, px::frange(2.2f, 3.4f)}; return; }
  };
  static float acc = 0;
  acc += dt;
  if (acc > 0.5f && live()) {
    acc = 0;
    for (int i = 0; i < 4; i++)
      if (e_cyl[i] > 0.8f && px::frand() < 0.5f) spawn(CX[i] + (px::rnd() & 1 ? 3 : -3), 90);
    if (e_gpu > 85 && px::frand() < 0.6f) spawn(61, 66);
  }
  for (auto &p : puffs) {
    if (p.life <= 0) continue;
    p.age += dt, p.y -= dt * 5, p.x += sinf(p.age * 1.4f + p.y) * dt * 2;
    float k = p.age / p.life;
    if (k >= 1) { p.life = 0; continue; }
    int rad = 1 + (int) (k * 3), cx = (int) p.x, cy = (int) p.y;
    for (int j = -rad; j <= rad; j++)
      for (int i = -rad; i <= rad; i++)
        if (i * i + j * j <= rad * rad && ((cx + i + cy + j) & 1) == 0 && cy + j > 7)
          px::put(cx + i, cy + j, px::mix(px::get(cx + i, cy + j), px::hex(0xC8D4D8), 0.5f * (1 - k)));
  }
}

// ---- strip, card, selection -----------------------------------------------------------------------
inline std::string rate(float kbit) {
  char b[16];
  if (kbit >= 1000) snprintf(b, sizeof b, "%.1fM", kbit / 1000);
  else snprintf(b, sizeof b, "%.0fK", kbit);
  return b;
}
static const char *const ORDERS[6] = {"AT ANCHOR", "STAND BY", "DEAD SLOW", "SLOW AHEAD", "HALF AHEAD", "FULL AHEAD"};
inline int order_level() {
  if (!live()) return 0;
  float l = std::max(S.cpu, S.has_gpu ? S.gpu : 0.0f);
  return l < 5 ? 1 : l < 15 ? 2 : l < 35 ? 3 : l < 65 ? 4 : 5;
}
inline int seg(int x, int y, const char *lab, const char *val, uint16_t vc = K_TXT) {
  px::text(x, y, lab, K_DIM);
  x += px::text_width(lab) + 6;
  px::text(x, y, val, vc);
  return x + px::text_width(val) + 12;
}
inline void right_text(int y, const char *s, uint16_t c) { px::text(W - 4 - px::text_width(s), y, s, c); }
inline void uptime_str(char *b, size_t n) { snprintf(b, n, "%dD %dH", (int) (S.uptime / 24), (int) fmodf(S.uptime, 24)); }

inline void card_lines(std::string &a, std::string &b, std::string &c) {
  char t[56];
  if (sel == 0) {
    snprintf(t, sizeof t, "CPU %.0f%%  %d CORES %d THREADS", S.cpu, S.cores, S.threads), a = t;
    std::string g = "GROUPS";
    for (int i = 0; i < S.ngrp; i++) snprintf(t, sizeof t, " %d", (int) lroundf(S.grp[i])), g += t;
    b = g;
    if (S.cpu_temp > 0) snprintf(t, sizeof t, "%.2f GHZ  %.0f*C", S.mhz / 1000, S.cpu_temp);
    else snprintf(t, sizeof t, "%.2f GHZ", S.mhz / 1000);
    c = t;
  } else if (sel == 1 || sel == 4) {
    if (!S.has_gpu) { a = "NO GPU FOUND"; return; }
    a = S.gpu_name.substr(0, 38);
    snprintf(t, sizeof t, "LOAD %.0f%%  %.0f*C  VRAM %.1f/%.0f GB", S.gpu, S.gpu_temp, S.vram / 1024, S.vram_tot / 1024), b = t;
    std::string s;
    if (S.gpu_fan >= 0) snprintf(t, sizeof t, "FAN %.0f%%  ", S.gpu_fan), s += t;
    if (S.gpu_w >= 0) snprintf(t, sizeof t, "%.0f W", S.gpu_w), s += t;
    c = s;
  } else if (sel == 2) {
    snprintf(t, sizeof t, "MEMORY %.0f%%", S.mem), a = t;
    snprintf(t, sizeof t, "%.1f OF %.1f GB USED", S.mem_used, S.mem_tot), b = t;
    snprintf(t, sizeof t, "%.1f GB FREE", S.mem_tot - S.mem_used), c = t;
  } else if (sel == 3) {
    a = "NETWORK";
    snprintf(t, sizeof t, "SENT %sBIT/S", rate(S.up).c_str()), b = t;
    snprintf(t, sizeof t, "RECEIVED %sBIT/S", rate(S.down).c_str()), c = t;
  } else if (sel == 6) {
    std::string *o[3] = {&a, &b, &c};
    for (int i = 0; i < S.nproc; i++) {
      snprintf(t, sizeof t, "%s  %.0f%%  %.0f MB", S.proc[i].name.substr(0, 20).c_str(), S.proc[i].cpu, S.proc[i].mem);
      *o[i] = t;
    }
  } else if (sel == 7) {
    a = std::string("ORDER ") + ORDERS[order_level()];
    char u[16];
    uptime_str(u, sizeof u);
    snprintf(t, sizeof t, "RUNNING %s", u), b = t;
    snprintf(t, sizeof t, "CPU %.0f%%  GPU %.0f%%  MEMORY %.0f%%", S.cpu, S.gpu, S.mem), c = t;
  } else if (sel >= 10 && sel - 10 < S.ndisk) {
    const Disk &d = S.disk[sel - 10];
    snprintf(t, sizeof t, "DISK %c  %.0f%% FULL", d.letter, d.pct), a = t;
    snprintf(t, sizeof t, "%.0f GB FREE OF %.0f GB", d.free_gb, d.total_gb), b = t;
  }
}

inline void draw_strip() {
  px::rect(0, SH, W, 240 - SH, K_STRIP);
  px::rect(0, SH, W, 1, px::hex(0x5A4418));
  int y1 = SH + 4, y2 = SH + 14, y3 = SH + 24;
  char b[40];
  if (sel >= 0 && live()) {
    std::string a, l2, l3;
    card_lines(a, l2, l3);
    px::text(4, y1, a.c_str(), K_AMBER), px::text(4, y2, l2.c_str(), K_TXT), px::text(4, y3, l3.c_str(), K_TXT);
    return;
  }
  bool on = live();
  px::text(4, y1, ORDERS[order_level()], K_AMBER);
  if (!on) {
    right_text(y1, "WAITING FOR PC", K_DIM);
    px::text(4, y2, "FIRES BANKED", K_DIM);
    return;
  }
  uptime_str(b, sizeof b);
  seg(84, y1, "UPTIME", b, K_DIM);
  if (clock_ok) snprintf(b, sizeof b, "%d:%02d", clock_h, clock_m), right_text(y1, b, K_DIM);
  int x = 4;
  if (S.cpu_temp > 0) snprintf(b, sizeof b, "%d%% %d*C", (int) lroundf(S.cpu), (int) lroundf(S.cpu_temp));
  else snprintf(b, sizeof b, "%d%%", (int) lroundf(S.cpu));
  x = seg(x, y2, "CPU", b);
  if (S.has_gpu) {
    snprintf(b, sizeof b, "%d%% %d*C", (int) lroundf(S.gpu), (int) lroundf(S.gpu_temp));
    x = seg(x, y2, "GPU", b, S.gpu_temp > 82 ? K_RED : K_TXT);
  }
  snprintf(b, sizeof b, "%d%%", (int) lroundf(S.mem));
  seg(x, y2, "MEM", b, S.mem > 90 ? K_RED : K_TXT);
  x = seg(4, y3, "SENT", rate(S.up).c_str());
  seg(x, y3, "RECV", rate(S.down).c_str());
  if (S.gpu_fan >= 0) {
    snprintf(b, sizeof b, "%d%%", (int) lroundf(S.gpu_fan));
    int w = px::text_width(b);
    px::text(W - 4 - w, y3, b, K_TXT), px::text(W - 4 - w - 6 - px::text_width("FAN"), y3, "FAN", K_DIM);
  }
}

inline void sel_rect(int &x, int &y, int &w, int &h) {
  static const int R[8][4] = {{112, 48, 98, 103}, {2, 48, 84, 103}, {200, 9, 39, 49}, {203, 67, 25, 25},
                              {60, 12, 28, 28}, {0, 0, 0, 0}, {119, 6, 81, 39}, {205, 104, 27, 47}};
  if (sel >= 10) {
    int n = std::max(1, S.ndisk);
    x = (sel - 10) * W / n + 2, y = HOLD_Y + 1, w = W / n - 4, h = HOLD_B - HOLD_Y;
  } else x = R[sel][0], y = R[sel][1], w = R[sel][2], h = R[sel][3];
}
inline void draw_sel() {
  if (sel < 0 || sel == 5 || !live()) return;
  int x, y, w, h;
  sel_rect(x, y, w, h);
  for (int k = 0; k < 4; k++) {
    int cx = k & 1 ? x + w - 1 : x, cy = k & 2 ? y + h - 1 : y, sx = k & 1 ? -1 : 1, sy = k & 2 ? -1 : 1;
    for (int i = 0; i < 5; i++) px::put(cx + sx * i, cy, K_AMBER), px::put(cx, cy + sy * i, K_AMBER);
  }
}

// ---- pages ----------------------------------------------------------------------------------------
inline void draw_room(float dt) {
  if (stage < 6) {
    if (!bake_step()) {  // the room is still being built (or there is no memory for it)
      px::fill(K_STRIP);
      px::text_center(W / 2, 100, "ENGINE ROOM", px::hex(0x8A6A2C));
      draw_strip();
      return;
    }
  }
  memcpy(px::buf, bg, W * SH * 2);
  float g = (S.has_gpu ? e_gpu : e_cpu) / 100, hot = std::max(S.cpu_temp, S.has_gpu ? S.gpu_temp : 0.0f);
  Pose p = pose_for(hot);
  Pose q = p == NAP && live() && g > 0.12f ? WORK : p;
  float fire = (0.1f + 0.9f * g) * (0.93f + 0.07f * sinf(t_s * 1.9f));
  draw_porthole();
  draw_fan(dt);
  draw_board();
  draw_instruments();
  draw_engine(dt);
  draw_holds();
  draw_stoker(dt, q, g);
  draw_engineer(dt, p, e_cpu / 100);
  firelight(fire * (stk.door_open ? 1.0f : 0.5f));
  heat_tint(clampf((e_gt - 62) / 24, 0, 1), clampf((e_cpu - 94) / 5, 0, 1));
  draw_fire(fire);
  steam(dt);
  draw_sel();
  draw_strip();
}

static const int DIAL_X[3] = {42, 120, 198}, DIAL_Y = 46, REC_Y0 = 98, REC_H = 27, REC_STEP = 30, PAPER_X = 64, PAPER_W = 168;
inline void bake_panel() {
  for (int y = 0; y < 240; y++)
    for (int x = 0; x < W; x++) {
      float gr = 0.5f + 0.5f * sinf(y * 1.3f + 3.0f * sinf(x * 0.035f + y * 0.21f));
      float v = 0.36f + 0.2f * gr + (hashf(x / 3, y) - 0.5f) * 0.1f - (x + y) * 0.0005f;
      px::put(x, y, rp(R_MAHOG, v, x, y));
    }
  slab(0, 0, W, 2, R_BRASS, 0.55f, false), slab(0, 220, W, 2, R_BRASS, 0.5f, false);
  static const char *const NAMES[3] = {"CPU", "GPU", "MEM"};
  for (int k = 0; k < 3; k++) {
    int cx = DIAL_X[k];
    for (int j = -30; j <= 30; j++)
      for (int i = -30; i <= 30; i++)
        if (i * i + j * j <= 900) shadow(cx + 3 + i, DIAL_Y + 4 + j, 1, 1);
    dial_body(cx, DIAL_Y, 30, 5, 20);
    px::text_center(cx, DIAL_Y + 9, NAMES[k], px::hex(0x5A5244));
    shadow(cx - 21, 82, 46, 13);
    slab(cx - 23, 80, 46, 13, R_BRASS, 0.55f);
    px::rect(cx - 21, 82, 42, 9, px::hex(0x10140F));
  }
  static const char *const RN[4] = {"CPU", "GPU", "MEM", "NET"};
  for (int k = 0; k < 4; k++) {
    int y = REC_Y0 + k * REC_STEP;
    shadow(8, y + 3, 228, REC_H);
    slab(5, y, 230, REC_H, R_BRASS, 0.55f);
    px::rect(7, y + 2, 54, REC_H - 4, px::hex(0x10140F));
    px::text(11, y + 5, RN[k], px::hex(0x9A7A3A));
    for (int j = 2; j < REC_H - 2; j++)
      for (int i = 0; i < PAPER_W; i++) {
        bool grid = (i % 14 == 13) || j == REC_H / 2;
        uint32_t c = j == 2 || i == 0 ? 0xB8AE90 : grid ? 0xD2C8A6 : 0xEDE4C8;
        px::put(PAPER_X + i, y + j, px::hex(c));
      }
  }
  px::rect(0, 222, W, 18, K_STRIP);
}

inline void draw_trace(int y, const float *v, float top, uint32_t ink) {
  int n = std::min(hn, HIST), py = -1;
  uint16_t c = px::hex(ink);
  for (int i = 0; i < n; i++) {
    int sx = PAPER_X + PAPER_W - 2 - (n - 1 - i) * (PAPER_W - 4) / (HIST - 1);
    int sy = y + REC_H - 4 - (int) ((REC_H - 8) * clampf(v[i] / top, 0, 1));
    if (py >= 0) px::line(sx - 1, py, sx, sy, c);
    else px::put(sx, sy, c);
    py = sy;
  }
}
inline void draw_page2() {
  if (!bg2) bg2 = (uint16_t *) heap_caps_malloc(W * 240 * 2, MALLOC_CAP_SPIRAM);
  if (!bg2) {
    px::fill(K_STRIP), px::text_center(W / 2, 100, "GAUGES", px::hex(0x8A6A2C));
    return;
  }
  if (!bg2_ok) {
    uint16_t *save = px::buf;
    px::buf = bg2, bake_panel(), px::buf = save, bg2_ok = true;
  }
  memcpy(px::buf, bg2, W * 240 * 2);
  bool on = live();
  char b[24];
  float fr[3] = {e_cpu / 100, e_gpu / 100, e_mem / 100};
  for (int k = 0; k < 3; k++) {
    needle(DIAL_X[k], DIAL_Y, 21, fr[k], false);
    if (!on || (k == 1 && !S.has_gpu)) snprintf(b, sizeof b, "-");
    else snprintf(b, sizeof b, "%d%%", (int) lroundf(k == 0 ? S.cpu : k == 1 ? S.gpu : S.mem));
    px::text_center(DIAL_X[k], 83, b, K_TXT);
  }
  static const uint32_t INK[4] = {0x1E3A6E, 0xA02A20, 0x1E6E5E, 0x3A2A1A};
  const float *series[4] = {h_cpu, h_gpu, h_mem, h_net};
  float top = 10;
  for (int i = 0; i < std::min(hn, HIST); i++) top = std::max(top, h_net[i]);
  for (int k = 0; k < 4; k++) {
    int y = REC_Y0 + k * REC_STEP;
    draw_trace(y, series[k], k == 3 ? top : 100, INK[k]);
    if (!on) continue;
    if (k == 0 && S.cpu_temp > 0) snprintf(b, sizeof b, "%d*C", (int) lroundf(S.cpu_temp));
    else if (k == 0) snprintf(b, sizeof b, "%.1f GHZ", S.mhz / 1000);
    else if (k == 1 && S.has_gpu) snprintf(b, sizeof b, "%d*C", (int) lroundf(S.gpu_temp));
    else if (k == 1) snprintf(b, sizeof b, "-");
    else if (k == 2) snprintf(b, sizeof b, "%.1f GB", S.mem_used);
    else snprintf(b, sizeof b, "%s", rate(S.up + S.down).c_str());
    px::text(11, y + 15, b, K_TXT);
  }
  if (!on) {
    px::text(4, 227, "WAITING FOR PC", K_DIM);
    return;
  }
  int x = 4;
  for (int i = 0; i < S.ndisk; i++) {
    char l[4] = {S.disk[i].letter, 0};
    snprintf(b, sizeof b, "%d%%", (int) lroundf(S.disk[i].pct));
    px::text(x, 227, l, K_DIM), px::text(x + 9, 227, b, S.disk[i].pct > 90 ? K_RED : K_TXT);
    x += 9 + px::text_width(b) + 10;
  }
  if (clock_ok && x < 200) snprintf(b, sizeof b, "%d:%02d", clock_h, clock_m), right_text(227, b, K_DIM);
}

// ---- data, touch, entry points --------------------------------------------------------------------
inline void update(const std::string &data) {
  State n;
  size_t pos = 0;
  std::string f[14];
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int k = px::split(data.substr(pos, end - pos), f, 14);
    pos = end + 1;
    auto num = [&](int i) { return i < k ? (float) atof(f[i].c_str()) : 0.0f; };
    if (f[0] == "cpu" && k >= 6) {
      n.cpu = num(1), n.cpu_temp = num(2), n.mhz = num(3), n.cores = (int) num(4), n.threads = (int) num(5);
      for (int i = 6; i < k && n.ngrp < 8; i++) n.grp[n.ngrp++] = num(i);
    } else if (f[0] == "gpu" && k >= 8) {
      n.has_gpu = true, n.gpu = num(1), n.gpu_temp = num(2), n.vram = num(3), n.vram_tot = num(4);
      n.gpu_fan = num(5), n.gpu_w = num(6), n.gpu_name = f[7];
    } else if (f[0] == "mem" && k >= 4) n.mem = num(1), n.mem_used = num(2), n.mem_tot = num(3);
    else if (f[0] == "disk" && k >= 5 && n.ndisk < 4) {
      Disk &d = n.disk[n.ndisk++];
      d.letter = f[1].empty() ? '?' : f[1][0], d.pct = num(2), d.free_gb = num(3), d.total_gb = num(4);
    } else if (f[0] == "net" && k >= 3) n.up = num(1), n.down = num(2);
    else if (f[0] == "proc" && k >= 4 && n.nproc < 3) {
      Proc &p = n.proc[n.nproc++];
      p.name = f[1], p.cpu = num(2), p.mem = num(3);
    } else if (f[0] == "up" && k >= 2) n.uptime = num(1);
  }
  uint32_t now = esphome::millis();
  if (rx_ms && (n.cpu - S.cpu > 40 || (n.has_gpu && n.gpu - S.gpu > 55))) panic_ms = now, idle_ms = 0;
  if (n.cpu < 10 && (!n.has_gpu || n.gpu < 12)) {
    if (!idle_ms) idle_ms = now;
  } else idle_ms = 0;
  S = n;
  rx_ms = now ? now : 1;
  if (hn >= HIST) {
    memmove(h_cpu, h_cpu + 1, sizeof(float) * (HIST - 1)), memmove(h_gpu, h_gpu + 1, sizeof(float) * (HIST - 1));
    memmove(h_mem, h_mem + 1, sizeof(float) * (HIST - 1)), memmove(h_net, h_net + 1, sizeof(float) * (HIST - 1));
    hn = HIST - 1;
  }
  h_cpu[hn] = n.cpu, h_gpu[hn] = n.gpu, h_mem[hn] = n.mem, h_net[hn] = (n.up + n.down) / 1000, hn++;
}

inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

inline int hit(int x, int y) {
  if (y >= SH) return -1;
  if (y >= FLOOR + 3) return S.ndisk ? 10 + std::min(S.ndisk - 1, x * S.ndisk / W) : -1;
  if (x < 88) return (x >= 60 && y < 42) ? 4 : 1;
  if (x < 114) return y < 46 ? 7 : y < 110 ? 0 : 1;
  if (x < 200) return y < 46 ? 6 : 0;
  return y < 62 ? 2 : y < 98 ? 3 : 7;
}

inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE) return;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) page ^= 1, sel = -1;
  else if (e == px::TAP && page == 0) {
    int h = hit(px::event_x, px::event_y);
    sel = (sel >= 0 && (h == sel || h < 0)) ? -1 : h;
    sel_ms = esphome::millis();
  } else if (e == px::TAP) page = 0;
}

inline void ease(float dt) {
  bool on = live();
  float k = std::min(1.0f, dt * 3), slow = std::min(1.0f, dt * 1.2f);
  auto to = [&](float &v, float target, float kk) { v += (target - v) * kk; };
  to(e_cpu, on ? S.cpu : 0, k), to(e_gpu, on ? S.gpu : 0, k), to(e_mem, on ? S.mem : 0, k);
  to(e_vram, on && S.vram_tot > 0 ? S.vram / S.vram_tot : 0, k);
  to(e_gt, on && S.has_gpu ? S.gpu_temp : 30, slow), to(e_ct, on && S.cpu_temp > 0 ? S.cpu_temp : 30, slow);
  to(e_fan, !on ? 0 : S.gpu_fan >= 0 ? S.gpu_fan / 100 : clampf(S.cpu / 100 + 0.1f, 0, 1), slow);
  auto lvl = [](float kb) { return kb <= 1 ? 0.0f : clampf(log10f(kb) / 5.0f, 0, 1); };  // 100 Mbit = full
  to(e_up, on ? lvl(S.up) : 0, slow), to(e_dn, on ? lvl(S.down) : 0, slow);
  to(e_ord, (float) order_level(), slow);
  int n = std::max(1, S.ngrp);
  for (int i = 0; i < 4; i++) {  // fold the core groups onto four cylinders
    int a = i * n / 4, b = std::max(a + 1, (i + 1) * n / 4);
    float mx = 0, sum = 0;
    for (int j = a; j < b && j < 8; j++) mx = std::max(mx, S.grp[j]), sum += S.grp[j];
    to(e_cyl[i], on ? (mx * 0.5f + sum / (b - a) * 0.5f) / 100 : 0, k);
  }
}

inline void init() {}

inline void frame() {
  static uint32_t last = 0;
  uint32_t now = esphome::millis();
  float dt = last ? std::min(0.3f, (now - last) / 1000.0f) : 0.08f;
  last = now;
  t_s += dt;
  handle_touch();
  if (sel >= 0 && now - sel_ms > 45000) sel = -1;
  ease(dt);
  if (page == 0) draw_room(dt);
  else draw_page2();
  px::present();
}

}  // namespace engine

#pragma GCC pop_options
