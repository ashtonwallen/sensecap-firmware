// Engine Room: the PC's live stats as a ship's engine room cutaway.
// Upper deck: main engine (CPU, one piston per core group pumping at its load), engineer, memory tank,
// chalkboard with the top processes. Lower deck: ventilator (GPU fan), brass temperature gauges, signal
// lamps (network up/down), stoker and coal, boiler (GPU: fire grows with load, shell glows with heat).
// Below the deck: cargo holds, one per disk. The crew work harder as load climbs, wipe their brows when
// hot, nap on a crate when idle and panic briefly on spikes.
// Touch: tap a machine for its exact numbers (tap again to close); swipe left/right for the gauges page.
// 240x240 at 2x through pixels.h (no LVGL). companion/sensecap/engine.py sends tab-separated lines
// through the set_engine action every 1.5 s:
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

namespace engine {

static_assert(px::W == 240 && px::SCALE == 2, "engine.h must be included before pixels.h");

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
inline float phase[8], fan_a = 0, shown_cpu = 0, shown_gpu = 0, shown_mem = 0;
inline int page = 0, sel = -1;  // sel: 0 engine 1 boiler 2 tank 3 lamps 4 fan 5 gauges 6 board 10+ hold
inline uint32_t sel_ms = 0;
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0;

static const uint16_t K_BG = 0x10A3, K_WALL = 0x1905, K_RIVET = 0x2987, K_DECK = 0x5269, K_IRON = 0x4A8A,
                      K_IRON_L = 0x7BF0, K_IRON_D = 0x2946, K_BRASS = 0xCD06, K_BRASS_D = 0x8B43, K_TXT = 0xF79C,
                      K_DIM = 0x8C92, K_RED = 0xE2A6, K_GREEN = 0x5E8B, K_AMBER = 0xFD40, K_WATER = 0x34DB,
                      K_SKIN = 0xEDB2, K_COAL = 0x18C3, K_CHALK = 0xDEFB, K_BOARD = 0x1A66, K_WOOD = 0x8A84;

inline void fmt(char *b, size_t n, float v) {  // 3 significant figures at most, no trailing noise
  if (v >= 100) snprintf(b, n, "%.0f", v);
  else snprintf(b, n, "%.1f", v);
}
inline std::string rate(float kbit) {
  char b[16];
  if (kbit >= 1000) snprintf(b, sizeof b, "%.1fM", kbit / 1000);
  else snprintf(b, sizeof b, "%.0fK", kbit);
  return b;
}
inline uint16_t heat(float t) {  // 30 C cool iron .. 85 C glowing
  float k = std::min(1.0f, std::max(0.0f, (t - 35) / 50));
  return k < 0.5f ? px::mix(K_IRON, px::hex(0xB0502A), k * 2) : px::mix(px::hex(0xB0502A), px::hex(0xFF9A30), k * 2 - 1);
}
inline void frame_box(int x, int y, int w, int h, uint16_t c) {
  px::hline(x, y, w, c), px::hline(x, y + h - 1, w, c), px::vline(x, y, h, c), px::vline(x + w - 1, y, h, c);
}

// ---- crew -----------------------------------------------------------------------------------------
enum Pose { WORK, WIPE, NAP, PANIC };
inline Pose pose_for(float load, float temp) {
  uint32_t now = esphome::millis();
  if (panic_ms && now - panic_ms < 3500) return PANIC;
  if (idle_ms && now - idle_ms > 20000) return NAP;
  if (temp > 74 && (now / 2600) % 3 == 0) return WIPE;
  return WORK;
}
// feet at (x, y); tool: 0 shovel, 1 oil can. rate 0..1 sets how fast they work.
inline void person(int x, int y, Pose p, float rate, uint16_t shirt, int tool, bool face_right) {
  int ox = x, oy = y;  // drawn at 1.5x: unit offsets from the feet are stretched
  auto R = [&](int ax, int ay, int w, int h, uint16_t c) {
    int x0 = ox + (ax - ox) * 3 / 2, y0 = oy + ((ay - oy) * 3 - 1) / 2;
    px::rect(x0, y0, ox + (ax + w - ox) * 3 / 2 - x0, oy + ((ay + h - oy) * 3 - 1) / 2 - y0, c);
  };
  auto P = [&](int ax, int ay, uint16_t c) { R(ax, ay, 1, 1, c); };
  auto V = [&](int ax, int ay, int h, uint16_t c) { R(ax, ay, 1, h, c); };
  auto L = [&](int x0, int y0, int x1, int y1, uint16_t c) {
    int n = std::max(abs(x1 - x0), abs(y1 - y0));
    for (int i = 0; i <= n; i++) P(x0 + (n ? (x1 - x0) * i / n : 0), y0 + (n ? (y1 - y0) * i / n : 0), c);
  };
  uint32_t now = esphome::millis();
  int d = face_right ? 1 : -1;
  if (p == NAP) {  // lying on a crate, cap over the face
    R(x - 6, y - 6, 13, 6, K_WOOD), R(x - 6, y - 1, 13, 1, px::half(K_WOOD));
    R(x - 5, y - 9, 8, 3, shirt), R(x + 3, y - 9, 3, 3, px::hex(0x39424E));
    R(x - 8, y - 9, 3, 3, K_SKIN), R(x - 8, y - 10, 4, 1, px::hex(0x2B3A55));
    int k = (now / 700) % 3;
    px::text(x - 14 - k, y - 26 - k * 2, "Z", K_DIM);
    return;
  }
  int ph = (int) (now * (0.004f + rate * 0.012f));
  int step = ph & 1, bob = 0;
  if (p == PANIC) x += ((now / 120) % 4 < 2 ? 2 : -2), ox = x, bob = (now / 120) & 1;
  uint16_t trouser = px::hex(0x39424E);
  R(x - 2, y - 4, 2, 4, trouser), R(x + 1, y - 4, 2, 4, trouser);
  if (p == PANIC || (p == WORK && step)) P(x - 3, y - 1, trouser), P(x + 3, y - 1, trouser);
  R(x - 2, y - 9 - bob, 5, 5, shirt);
  R(x - 1, y - 12 - bob, 3, 3, K_SKIN);
  R(x - 2, y - 13 - bob, 5, 1, px::hex(0x2B3A55)), P(x + 2 * d, y - 12 - bob, px::hex(0x2B3A55));
  if (p == PANIC) {
    V(x - 3, y - 13, 5, K_SKIN), V(x + 3, y - 13, 5, K_SKIN);
    px::text(x - 2, y - 30, "!", K_RED);
  } else if (p == WIPE) {
    L(x + 3 * d, y - 8, x + 2 * d, y - 12, K_SKIN);
    P(x - 3 * d, y - 7, K_SKIN), P(x + 3 * d, y - 14 + (now / 200) % 2, K_WATER);
  } else if (tool == 0) {  // shovel swing
    int a = ph % 4;
    int hx = x + (3 + (a == 1 || a == 2 ? 3 : 0)) * d, hy = y - 6 - (a == 2 ? 3 : 0);
    L(x + 2 * d, y - 7, hx, hy, K_SKIN);
    L(hx, hy, hx + 3 * d, hy + (a == 2 ? -1 : 1), K_WOOD);
    R(hx + (d > 0 ? 3 : -5), hy + (a == 2 ? -2 : 0), 3, 2, a == 1 || a == 2 ? K_COAL : K_IRON_L);
  } else {  // oil can
    int a = ph % 2;
    L(x + 2 * d, y - 7, x + 5 * d, y - 8 - a, K_SKIN);
    R(x + (d > 0 ? 5 : -7), y - 10 - a, 3, 3, K_BRASS), P(x + 8 * d, y - 10 - a, K_BRASS);
  }
}

// ---- machines -------------------------------------------------------------------------------------
inline void dial(int cx, int cy, int r, float frac, const char *cap, const char *val, uint16_t needle) {
  px::disc(cx, cy, r, K_BRASS_D), px::disc(cx, cy, r - 1, K_BRASS), px::disc(cx, cy, r - 3, px::hex(0xEFE6CC));
  for (int i = 0; i <= 6; i++) {
    float a = (-210 + i * 40) * 0.0174533f;
    px::put(cx + (int) lroundf(cosf(a) * (r - 4)), cy + (int) lroundf(sinf(a) * (r - 4)), i >= 5 ? K_RED : K_IRON_D);
  }
  float a = (-210 + 240 * std::min(1.0f, std::max(0.0f, frac))) * 0.0174533f;
  px::line(cx, cy, cx + (int) lroundf(cosf(a) * (r - 5)), cy + (int) lroundf(sinf(a) * (r - 5)), needle);
  px::put(cx, cy, K_IRON_D);
  if (cap) px::text_center(cx, cy + r + 2, cap, K_DIM);
  if (val) px::text_center(cx, cy + r + 11, val, K_TXT);
}

inline void draw_engine(float dt) {
  char b[24];
  snprintf(b, sizeof b, "CPU %d%%", (int) lroundf(shown_cpu));
  px::text(6, 15, b, K_TXT, 2);
  int n = std::max(1, S.ngrp), pitch = 96 / n, cw = std::min(10, pitch - 3);
  px::rect(4, 100, 102, 6, K_IRON_D), px::rect(4, 106, 102, 12, K_IRON);  // crankcase and bed
  px::hline(4, 106, 102, K_IRON_L);
  for (int i = 8; i < 104; i += 12) px::put(i, 112, K_RIVET);
  for (int i = 0; i < n; i++) {
    float load = S.grp[i] / 100.0f;
    phase[i] += dt * (1.2f + load * 13.0f);
    if (phase[i] > 6.2832f) phase[i] -= 6.2832f;
    int x = 8 + i * pitch + (pitch - cw) / 2;
    float s = sinf(phase[i]);
    int top = 46 + (int) lroundf((1 - s) * 7 * (0.25f + 0.75f * load));
    px::rect(x - 1, 34, cw + 2, 40, K_IRON_D);  // cylinder
    px::rect(x, 36, cw, 37, px::hex(0x0B0E12));
    int fill = (int) (36 * load);  // load shown as a column of pressure behind the piston
    px::rect(x, 73 - fill, cw, fill, px::mix(px::hex(0x1E3A2E), load > 0.85f ? K_RED : K_AMBER, load));
    px::rect(x, top, cw, 6, K_IRON_L), px::hline(x, top + 2, cw, K_IRON_D);  // piston head
    px::vline(x + cw / 2, top + 6, 100 - top - 6 + (int) (cosf(phase[i]) * 2), K_BRASS);  // rod
    px::disc(x + cw / 2 + (int) lroundf(cosf(phase[i]) * 2), 102, 2, K_BRASS_D);
    px::rect(x - 1, 32, cw + 2, 3, K_BRASS), px::put(x + cw / 2, 31, K_BRASS);
    if (load > 0.6f && sinf(phase[i]) > 0.8f) px::put(x + cw / 2, 29 - (int) (px::rnd() % 3), K_DIM);  // puff
  }
}

inline void draw_tank() {
  int x = 128, y = 18, w = 18, h = 86;
  px::rect(x - 1, y - 2, w + 2, 2, K_BRASS), px::rect(x - 1, y + h, w + 2, 3, K_BRASS_D);
  px::rect(x, y, w, h, px::hex(0x0E1A22));
  int lv = (int) (h * shown_mem / 100);
  uint16_t wc = shown_mem > 90 ? K_RED : shown_mem > 75 ? K_AMBER : K_WATER;
  px::rect(x, y + h - lv, w, lv, wc);
  int wob = (esphome::millis() / 300) % 4;
  for (int i = 0; i < w; i += 4) px::put(x + (i + wob) % w, y + h - lv, K_TXT);
  for (int j = 0; j <= 4; j++) px::hline(x + w - 4, y + h - 1 - j * (h - 1) / 4, 4, K_IRON_L);
  px::vline(x, y, h, K_IRON_L), px::vline(x + w - 1, y, h, K_IRON_D);
  char b[12];
  snprintf(b, sizeof b, "%d%%", (int) lroundf(shown_mem));
  px::text_center(x + w / 2, y + h / 2 - 3, b, K_TXT);
  px::text_center(x + w / 2, 108, "MEM", K_DIM);
}

inline void draw_board() {
  int x = 152, y = 16, w = 84, h = 44;
  px::rect(x, y, w, h, K_WOOD), px::rect(x + 2, y + 2, w - 4, h - 4, K_BOARD);
  px::text(x + 5, y + 5, "TOP", px::half(K_CHALK));
  for (int i = 0; i < S.nproc; i++) {
    char b[8];
    snprintf(b, sizeof b, "%d%%", (int) lroundf(S.proc[i].cpu));
    std::string nm = S.proc[i].name.substr(0, 9);
    px::text(x + 5, y + 14 + i * 9, nm.c_str(), K_CHALK);
    px::text(x + w - 5 - px::text_width(b), y + 14 + i * 9, b, K_CHALK);
  }
  // pipes from the board wall down to the lower deck
  px::rect(152, 62, 84, 2, K_BRASS_D);
  char b[20];
  snprintf(b, sizeof b, "UP %dD %dH", (int) (S.uptime / 24), (int) fmodf(S.uptime, 24));
  px::text(154, 70, b, K_DIM);
  if (S.mhz > 0) {
    snprintf(b, sizeof b, "%.1f GHZ", S.mhz / 1000);
    px::text(154, 80, b, K_DIM);
  }
}

inline void draw_fan(float dt) {
  int cx = 22, cy = 152, r = 14;
  float sp = S.gpu_fan >= 0 ? S.gpu_fan / 100 : std::min(1.0f, shown_cpu / 100 + 0.15f);
  fan_a += dt * (0.6f + sp * 16);
  px::disc(cx, cy, r + 2, K_IRON_D), px::disc(cx, cy, r, px::hex(0x0B0E12));
  for (int k = 0; k < 3; k++) {
    float a = fan_a + k * 2.0944f;
    for (int t = 3; t <= r - 1; t++)
      for (int w = -1; w <= 1; w++)
        px::put(cx + (int) lroundf(cosf(a + w * 0.16f) * t), cy + (int) lroundf(sinf(a + w * 0.16f) * t), K_IRON_L);
  }
  px::disc(cx, cy, 2, K_BRASS);
  px::rect(cx - 3, cy + r + 2, 6, 196 - cy - r - 2, K_IRON);
  char b[12];
  if (S.gpu_fan >= 0) snprintf(b, sizeof b, "FAN %d%%", (int) S.gpu_fan);
  else snprintf(b, sizeof b, "FAN");
  px::text_center(cx + 2, 124, b, K_DIM);
}

inline void draw_gauges() {
  char b[12];
  if (S.cpu_temp > 0) snprintf(b, sizeof b, "%d*", (int) lroundf(S.cpu_temp));
  else snprintf(b, sizeof b, "%d%%", (int) lroundf(shown_cpu));
  dial(56, 142, 12, S.cpu_temp > 0 ? (S.cpu_temp - 20) / 80 : shown_cpu / 100, S.cpu_temp > 0 ? "CPU" : "CPU", b, K_RED);
  if (S.has_gpu) {
    snprintf(b, sizeof b, "%d*", (int) lroundf(S.gpu_temp));
    dial(88, 142, 12, (S.gpu_temp - 20) / 80, "GPU", b, K_RED);
  }
}

inline void draw_lamps() {
  uint32_t now = esphome::millis();
  int x = 116;
  px::rect(x + 6, 128, 2, 68, K_IRON), px::rect(x, 126, 14, 30, K_IRON_D);
  for (int k = 0; k < 2; k++) {
    float kb = k ? S.down : S.up;
    float lv = kb <= 1 ? 0 : std::min(1.0f, log10f(kb) / 5.0f);  // 100 Mbit = full
    uint32_t per = (uint32_t) (900 - lv * 820);
    bool on = lv > 0.05f && ((now + k * 137) % per) < per / 2;
    uint16_t c = k ? K_GREEN : K_AMBER;
    px::disc(x + 7, 133 + k * 15, 4, on ? c : px::quarter(c));
    if (on) px::put(x + 6, 132 + k * 15, K_TXT);
  }
  px::text(x - 2, 160, "UP", K_DIM), px::text(x - 2, 169, rate(S.up).c_str(), K_AMBER);
  px::text(x - 2, 179, "DN", K_DIM), px::text(x - 2, 188, rate(S.down).c_str(), K_GREEN);
}

inline void draw_boiler() {
  uint32_t now = esphome::millis();
  int x = 174, y = 122, w = 60, h = 74;
  uint16_t shell = S.has_gpu ? heat(S.gpu_temp) : K_IRON;
  px::rect(x, y + 8, w, h - 8, shell);
  for (int i = 0; i < 8; i++) px::hline(x + i, y + 7 - i, w - 2 * i, i < 2 ? px::mix(shell, K_TXT, 0.2f) : shell);
  px::rect(x + w / 2 - 4, 100, 8, y - 100, K_IRON_D);  // funnel up through the deck
  px::vline(x, y + 8, h - 8, px::mix(shell, K_TXT, 0.25f)), px::vline(x + w - 1, y + 8, h - 8, px::half(shell));
  for (int j = y + 14; j < y + h; j += 14) px::hline(x, j, w, px::half(shell));
  for (int i = x + 4; i < x + w; i += 8) px::put(i, y + 12, K_RIVET), px::put(i, y + h - 4, K_RIVET);
  // firebox
  int fx = x + 6, fy = y + 44, fw = 26, fh = 22;
  px::rect(fx - 1, fy - 1, fw + 2, fh + 2, K_IRON_D), px::rect(fx, fy, fw, fh, px::hex(0x1A0A06));
  float g = S.has_gpu ? shown_gpu / 100 : shown_cpu / 100;
  for (int i = 0; i < fw; i++) {
    int fl = 2 + (int) ((fh - 3) * g * (0.55f + 0.45f * sinf(now * 0.012f + i * 1.3f) * sinf(now * 0.007f + i * 0.7f)));
    fl = std::max(1, std::min(fh, fl));
    for (int j = 0; j < fl; j++)
      px::put(fx + i, fy + fh - 1 - j, j < fl / 3 ? px::hex(0xFFE27A) : j < 2 * fl / 3 ? px::hex(0xFF9A30) : px::hex(0xD8431C));
  }
  char b[20];
  snprintf(b, sizeof b, "GPU %d%%", (int) lroundf(shown_gpu));
  if (!S.has_gpu) snprintf(b, sizeof b, "NO GPU");
  px::rect(x + 3, y + 13, 54, 29, px::hex(0x14171C)), frame_box(x + 3, y + 13, 54, 29, K_BRASS_D);
  px::text(x + 6, y + 16, b, K_TXT, 1);
  if (S.has_gpu) {
    snprintf(b, sizeof b, "%d*C", (int) lroundf(S.gpu_temp));
    px::text(x + 6, y + 26, b, S.gpu_temp > 80 ? K_RED : K_TXT, 2);
    int vr = S.vram_tot > 0 ? (int) (20 * S.vram / S.vram_tot) : 0;  // sight glass = video memory
    px::rect(x + 42, y + 44, 8, 22, K_IRON_D), px::rect(x + 44, y + 45 + 20 - vr, 4, vr, K_WATER);
    
  }
  for (int k = 0; k < 4; k++) {  // steam off the funnel top
    int t = (now / 90 + k * 23) % 60;
    if (t < 20 + (int) (g * 40)) px::disc(x + w / 2 + (int) (sinf(t * 0.3f + k) * 3), 98 - t / 3, 1 + t / 20, px::mix(K_DIM, K_WALL, t / 60.0f));
  }
  for (int i = 0; i < 10; i++) px::rect(150 + i * 2, 196 - (i < 5 ? i : 9 - i) - 1, 2, (i < 5 ? i : 9 - i) + 1, K_COAL);  // coal
}

inline void draw_holds() {
  int n = std::max(1, S.ndisk), w = 240 / n;
  px::rect(0, 199, 240, 41, px::hex(0x0C1016));
  for (int i = 0; i < S.ndisk; i++) {
    const Disk &d = S.disk[i];
    int x = i * w;
    frame_box(x, 199, w, 41, K_IRON);
    int inner = w - 8, rows = 3, per = inner / 7, total = per * rows, full = (int) lroundf(total * d.pct / 100);
    for (int k = 0; k < full; k++) {
      int cx = x + 4 + (k % per) * 7, cy = 233 - (k / per) * 7;
      uint16_t c = (k * 7 + i * 3) % 5 == 0 ? px::hex(0x6E7B8A) : (k + i) % 3 ? K_WOOD : px::hex(0xA9742E);
      px::rect(cx, cy, 6, 6, c), frame_box(cx, cy, 6, 6, px::half(c));
    }
    char b[16];
    snprintf(b, sizeof b, "%c %d%%", d.letter, (int) lroundf(d.pct));
    px::rect(x + 3, 201, px::text_width(b, 1) + 4, 11, px::hex(0x0C1016));
    px::text(x + 5, 203, b, d.pct > 90 ? K_RED : K_TXT);
  }
}

inline void draw_header(const char *title) {
  px::rect(0, 0, 240, 11, px::hex(0x080A0D));
  px::text(4, 2, title, K_BRASS);
  char b[8];
  if (rx_ms == 0 || esphome::millis() - rx_ms > 15000) px::text(240 - 4 - px::text_width("NO DATA"), 2, "NO DATA", K_RED);
  else if (clock_ok) {
    snprintf(b, sizeof b, "%d:%02d", clock_h, clock_m);
    px::text(240 - 4 - px::text_width(b), 2, b, K_DIM);
  }
}

inline void card_lines(std::string &a, std::string &b, std::string &c) {
  char t[48];
  if (sel == 0) {
    snprintf(t, sizeof t, "CPU %.0f%%  %d CORES %d THREADS", S.cpu, S.cores, S.threads), a = t;
    std::string g = "GROUPS";
    for (int i = 0; i < S.ngrp; i++) snprintf(t, sizeof t, " %d", (int) lroundf(S.grp[i])), g += t;
    b = g;
    if (S.cpu_temp > 0) snprintf(t, sizeof t, "%.2f GHZ  %.0f*C", S.mhz / 1000, S.cpu_temp);
    else snprintf(t, sizeof t, "%.2f GHZ", S.mhz / 1000);
    c = t;
  } else if (sel == 1 || sel == 4 || sel == 5) {
    if (!S.has_gpu) { a = "NO GPU FOUND"; return; }
    a = S.gpu_name.substr(0, 38);
    snprintf(t, sizeof t, "LOAD %.0f%%  %.0f*C  VRAM %.1f/%.0f GB", S.gpu, S.gpu_temp, S.vram / 1024, S.vram_tot / 1024), b = t;
    std::string s;
    if (S.gpu_fan >= 0) snprintf(t, sizeof t, "FAN %.0f%%  ", S.gpu_fan), s += t;
    if (S.gpu_w >= 0) snprintf(t, sizeof t, "%.0f W  ", S.gpu_w), s += t;
    if (S.cpu_temp > 0) snprintf(t, sizeof t, "CPU %.0f*C", S.cpu_temp), s += t;
    c = s;
  } else if (sel == 2) {
    snprintf(t, sizeof t, "MEMORY %.0f%%", S.mem), a = t;
    snprintf(t, sizeof t, "%.1f OF %.1f GB USED", S.mem_used, S.mem_tot), b = t;
    snprintf(t, sizeof t, "%.1f GB FREE", S.mem_tot - S.mem_used), c = t;
  } else if (sel == 3) {
    a = "NETWORK";
    snprintf(t, sizeof t, "UP %sBIT/S", rate(S.up).c_str()), b = t;
    snprintf(t, sizeof t, "DOWN %sBIT/S", rate(S.down).c_str()), c = t;
  } else if (sel == 6) {
    std::string *o[3] = {&a, &b, &c};
    for (int i = 0; i < S.nproc; i++) {
      snprintf(t, sizeof t, "%s  %.0f%%  %.0f MB", S.proc[i].name.substr(0, 20).c_str(), S.proc[i].cpu, S.proc[i].mem);
      *o[i] = t;
    }
  } else if (sel >= 10 && sel - 10 < S.ndisk) {
    const Disk &d = S.disk[sel - 10];
    snprintf(t, sizeof t, "DISK %c  %.0f%% FULL", d.letter, d.pct), a = t;
    snprintf(t, sizeof t, "%.0f GB FREE OF %.0f GB", d.free_gb, d.total_gb), b = t;
  }
}

inline void draw_card() {
  std::string a, b, c;
  card_lines(a, b, c);
  px::rect(0, 199, 240, 41, px::hex(0x080A0D)), frame_box(0, 199, 240, 41, K_BRASS);
  px::text(6, 204, a.c_str(), K_BRASS), px::text(6, 216, b.c_str(), K_TXT), px::text(6, 228, c.c_str(), K_TXT);
}

inline void spark(int x, int y, int w, int h, const float *v, float top, uint16_t c, const char *name, const char *val) {
  px::rect(x, y, w, h, px::hex(0x0B0E12)), frame_box(x, y, w, h, K_IRON_D);
  px::hline(x + 1, y + h / 2, w - 2, px::hex(0x1B2027));
  int n = std::min(hn, HIST), py = -1;
  for (int i = 0; i < n; i++) {
    int sx = x + w - 2 - (n - 1 - i) * (w - 3) / (HIST - 1);
    int sy = y + h - 2 - (int) ((h - 4) * std::min(1.0f, v[i] / top));
    if (py >= 0) px::line(sx, sy, sx, py, c);
    px::put(sx, sy, c), py = sy;
  }
  px::text(x + 3, y + 3, name, K_DIM);
  px::text(x + w - 3 - px::text_width(val), y + 3, val, K_TXT);
}

inline void draw_page2() {
  px::fill(K_BG);
  draw_header("GAUGES");
  char b[24];
  snprintf(b, sizeof b, "%d%%", (int) lroundf(S.cpu));
  dial(42, 46, 26, S.cpu / 100, "CPU", b, K_RED);
  snprintf(b, sizeof b, "%d%%", (int) lroundf(S.gpu));
  dial(120, 46, 26, S.gpu / 100, "GPU", S.has_gpu ? b : "-", K_RED);
  snprintf(b, sizeof b, "%d%%", (int) lroundf(S.mem));
  dial(198, 46, 26, S.mem / 100, "MEM", b, K_RED);
  snprintf(b, sizeof b, "%d%%", (int) lroundf(S.cpu));
  spark(6, 98, 228, 30, h_cpu, 100, K_AMBER, "CPU", b);
  if (S.has_gpu) snprintf(b, sizeof b, "%d%% %d*C", (int) lroundf(S.gpu), (int) lroundf(S.gpu_temp));
  else snprintf(b, sizeof b, "-");
  spark(6, 131, 228, 30, h_gpu, 100, K_RED, "GPU", b);
  snprintf(b, sizeof b, "%.1f/%.0f GB", S.mem_used, S.mem_tot);
  spark(6, 164, 228, 30, h_mem, 100, K_WATER, "MEM", b);
  float top = 100;
  for (int i = 0; i < std::min(hn, HIST); i++) top = std::max(top, h_net[i]);
  std::string nv = "UP " + rate(S.up) + " DN " + rate(S.down);
  spark(6, 197, 228, 30, h_net, top, K_GREEN, "NET", nv.c_str());
  std::string dl;
  for (int i = 0; i < S.ndisk; i++) {
    snprintf(b, sizeof b, "%s%c %d%%", i ? "  " : "", S.disk[i].letter, (int) lroundf(S.disk[i].pct));
    dl += b;
  }
  px::text_center(120, 231, dl.c_str(), K_DIM);
}

inline void draw_room(float dt) {
  px::fill(K_WALL);
  for (int y = 20; y < 196; y += 22)
    for (int x = 10 + (y / 22 % 2) * 11; x < 240; x += 22) px::put(x, y, K_RIVET);
  px::rect(0, 0, 2, 240, K_IRON_D), px::rect(238, 0, 2, 240, K_IRON_D);
  draw_header("ENGINE ROOM");
  draw_board();
  draw_boiler();  // its funnel passes behind the upper deck
  px::rect(0, 118, 174, 3, K_DECK), px::hline(0, 118, 174, K_IRON_L);  // upper deck grating
  for (int x = 2; x < 174; x += 4) px::put(x, 120, K_IRON_D);
  px::rect(0, 196, 240, 3, K_DECK), px::hline(0, 196, 240, K_IRON_L);
  draw_engine(dt);
  draw_tank();
  draw_fan(dt);
  draw_gauges();
  draw_lamps();
  float hot = std::max(S.cpu_temp, S.has_gpu ? S.gpu_temp : 0.0f);
  Pose p = pose_for(S.cpu, hot);
  float walk = sinf(esphome::millis() * 0.0005f) * 4;
  if (p == NAP) person(116, 118, NAP, 0, px::hex(0x3F6FA8), 1, false);
  else person(115 + (int) walk, 118, p, S.cpu / 100, px::hex(0x3F6FA8), 1, false);
  float g = S.has_gpu ? S.gpu : S.cpu;
  Pose q = p == NAP && g > 12 ? WORK : p;
  if (q == NAP) person(158, 196, NAP, 0, px::hex(0xA8473F), 0, true);
  else person(164, 196, q, g / 100, px::hex(0xA8473F), 0, true);
  if (sel >= 0) draw_card();
  else draw_holds();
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
  rx_ms = now;
  if (hn >= HIST) {
    memmove(h_cpu, h_cpu + 1, sizeof(float) * (HIST - 1)), memmove(h_gpu, h_gpu + 1, sizeof(float) * (HIST - 1));
    memmove(h_mem, h_mem + 1, sizeof(float) * (HIST - 1)), memmove(h_net, h_net + 1, sizeof(float) * (HIST - 1));
    hn = HIST - 1;
  }
  h_cpu[hn] = n.cpu, h_gpu[hn] = n.gpu, h_mem[hn] = n.mem, h_net[hn] = (n.up + n.down) / 1000, hn++;
}

inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

inline int hit(int x, int y) {
  if (y >= 199) return S.ndisk ? 10 + std::min(S.ndisk - 1, x * S.ndisk / 240) : -1;
  if (y < 12) return -1;
  if (y < 120) return x < 110 ? 0 : x < 150 ? 2 : y < 64 ? 6 : 1;
  return x < 42 ? 4 : x < 108 ? 5 : x < 140 ? 3 : 1;
}

inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE) return;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) page ^= 1, sel = -1;
  else if (e == px::TAP && page == 0) {
    int h = hit(px::event_x, px::event_y);
    sel = (sel >= 0 && (h == sel || px::event_y >= 199)) ? -1 : h;
    sel_ms = esphome::millis();
  } else if (e == px::TAP) page = 0;
}

inline void init() {
  for (int i = 0; i < 8; i++) phase[i] = i * 0.8f;
}

inline void frame() {
  static uint32_t last = 0;
  uint32_t now = esphome::millis();
  float dt = last ? std::min(0.3f, (now - last) / 1000.0f) : 0.08f;
  last = now;
  handle_touch();
  if (sel >= 0 && now - sel_ms > 45000) sel = -1;
  float k = std::min(1.0f, dt * 4);
  shown_cpu += (S.cpu - shown_cpu) * k, shown_gpu += (S.gpu - shown_gpu) * k, shown_mem += (S.mem - shown_mem) * k;
  if (page == 0) draw_room(dt);
  else draw_page2();
  px::present();
}

}  // namespace engine
