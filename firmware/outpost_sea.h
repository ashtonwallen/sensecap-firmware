// Outpost, location 4: Habitat Stillwater, on the seabed at 312 m. Included by outpost.h.
// The viewport shows marine snow carried by the tidal current, light shafts by day and bioluminescence at night
// (by the real sunrise and sunset), fish schools, now and then something large, the manipulator arm taking a
// sample. The submersible Piper leaves on a 16 hour cycle: out for about nine hours, back, then on charge.
#pragma once

namespace outpost {
namespace sea {

static const Pal PAL = {px::hex(0x050D0E), px::hex(0x0A1B1C), px::hex(0x17393A), px::hex(0x4F8C82),
                        px::hex(0xD4F3E8), px::hex(0x58E6A6), px::hex(0x1B5E48), px::hex(0xFFB454)};
static const double TIDE = 44712.0, DIVE = 16 * 3600.0, BIG = 9000.0;
inline int8_t BED[232];
inline bool made = false;
inline bool prep() {
  if (made) return true;
  for (int x = 0; x < 232; x++) BED[x] = (int8_t) (11 + 5 * vnoise(x / 26.0, 1) + 3 * vnoise(x / 9.0, 2) + 5 * smooth(150, 232, x));
  made = true;
  return true;
}
inline float tide(double t) { return 1.4f * sinf(fract(t / TIDE) * TAU) + 0.3f * sinf(fract(t / 43200.0) * TAU + 1.0f); }
inline float current(double t) { return cosf(fract(t / TIDE) * TAU); }  // -1 ebb .. 1 flood
struct Dive {
  int n, state;  // 0 pre-dive, 1 outbound, 2 on survey, 3 returning, 4 docked on charge
  float h, range, depth, brg, batt;
};
static const char *const DSTATE[] = {"PRE-DIVE CHECKS", "OUTBOUND", "ON SURVEY", "RETURNING", "DOCKED - ON CHARGE"};
inline Dive dive_at(double t) {
  Dive d;
  double x = (t - E0) / DIVE, fl = floor(x);
  d.n = (int) fl, d.h = (float) (x - fl) * 16;
  float far = 1.6f + 1.6f * hf((uint32_t) d.n, 11);
  d.brg = hf((uint32_t) d.n, 12) * TAU + 0.5f * wander(t, 2400, 13);
  if (d.h < 0.3f) d.state = 0, d.range = 0;
  else if (d.h < 1.2f) d.state = 1, d.range = far * (d.h - 0.3f) / 0.9f;
  else if (d.h < 8.5f) d.state = 2, d.range = far * (0.82f + 0.18f * wander(t, 1800, 14));
  else if (d.h < 9.5f) d.state = 3, d.range = far * 0.9f * (9.5f - d.h);
  else d.state = 4, d.range = 0;
  d.depth = 312 + d.range * (40 + 30 * hf((uint32_t) d.n, 15));
  d.batt = d.h < 0.3f ? 100 : (d.h < 9.5f ? 100 - (d.h - 0.3f) * 7.6f : std::min(100.0f, 30 + (d.h - 9.5f) * 13));
  return d;
}
// The large visitor: most 2.5 hour slots have one; it takes two and a half minutes to cross the viewport.
inline bool big_at(double t, float &u, float &sonar_rng) {
  double slot = floor(t / BIG);
  uint32_t s = (uint32_t) (int64_t) slot;
  if (hf(s, 21) > 0.7f) return false;
  double mid = (slot + 0.3 + 0.4 * hf(s, 22)) * BIG;
  u = (float) ((t - mid) / 150.0);                              // -0.5..0.5 while in the viewport
  sonar_rng = clampf(fabsf((float) (t - mid)) / 900.0f, 0.12f, 1);  // closes for 15 minutes, opens for 15
  return fabs(t - mid) < 900;
}
inline float co2(double t) { return 0.30f + 0.22f * fract((t - E0) / 21600.0); }  // climbs until the canister is swapped

// ---- the viewport ------------------------------------------------------------------------------------
inline void fish(float x, float y, int dir, uint16_t c, uint16_t c2) {
  int ix = (int) x, iy = (int) y;
  cput(ix, iy, c), cput(ix + dir, iy, c), cput(ix + 2 * dir, iy, c2), cput(ix - dir, iy - 1, c2), cput(ix - dir, iy + 1, c2);
}
inline void seg_line(float x0, float y0, float x1, float y1, uint16_t c, uint16_t hi) {
  for (int k = -1; k <= 0; k++) cline((int) x0, (int) y0 + k, (int) x1, (int) y1 + k, k < 0 ? hi : c);
}
inline void window(R r) {
  clip(r);
  double t = N.t;
  float day = N.day, vs = r.h / 96.0f;
  RGB top = mix3({3, 15, 25}, {12, 60, 74}, day), bot = mix3({1, 5, 10}, {3, 17, 26}, day);
  for (int y = r.y; y < r.y + r.h; y++) {
    float f = (y - r.y) / (float) r.h;
    grad_row(r.x, y, r.w, mix3(top, bot, sqrtf(f)));
  }
  // light shafts from the surface by day
  if (day > 0.03f) {
    for (uint32_t i = 0; i < 4; i++) {
      float cx = r.x + r.w * (0.12f + 0.25f * i) + 14 * wander(t, 90, 31 + i), wdt = (7 + 4 * hf(i, 32)) * vs;
      float in = day * (0.55f + 0.45f * wander(t, 60, 35 + i));
      for (int j = 0; j < r.h; j++) {
        float fy = j / (float) r.h, xc = cx + j * 0.45f, w = wdt * (0.6f + fy * 0.9f), a = in * (1 - fy) * sqrtf(1 - fy);
        if (a < 0.03f) break;
        for (int x = (int) (xc - w); x <= (int) (xc + w); x++) {
          float k = (1 - fabsf(x - xc) / w) * a;
          cadd(x, r.y + j, (int) (9 * k), (int) (26 * k), (int) (34 * k));
        }
      }
    }
  }
  // something large, far off: a long dark shape with flukes, barely there
  float bu, brng;
  if (big_at(t, bu, brng) && fabsf(bu) < 0.62f) {
    int dir = h2((uint32_t) (int64_t) floor(t / BIG), 23) & 1 ? 1 : -1;
    float bx = r.x + r.w * (0.5f + dir * bu * 1.5f), by = r.y + r.h * 0.34f + 4 * sinf(bu * 5);
    uint16_t bc = c16(mix3(mix3(top, bot, 0.5f), {0, 0, 0}, 0.55f));
    float len = 52 * vs;
    for (int i = (int) -len; i <= (int) len; i++) {  // blunt head, long taper to the tail stock
      float q = i / len * dir, hh;
      if (q > 0.55f) hh = sqrtf(std::max(0.0f, 1 - (q - 0.55f) * (q - 0.55f) / 0.2025f));
      else hh = 0.14f + 0.86f * smooth(-1.0f, 0.1f, q);
      float up = 6.5f * vs * hh, dn = 4.5f * vs * hh * (q > 0.2f ? 1.15f : 1);
      crect((int) bx + i, (int) (by - up), 1, (int) (up + dn) + 1, bc);
    }
    for (int k = 0; k < (int) (11 * vs); k++) {  // flukes
      int x = (int) (bx - dir * (len - 2 + k));
      crect(x, (int) (by - 1 - k * 0.9f), 1, 2 + (int) (k * 0.5f), bc), crect(x, (int) (by + k * 0.45f), 1, 2 + (int) (k * 0.45f), bc);
    }
    for (int k = 0; k < (int) (12 * vs); k++)  // flipper, swept back
      crect((int) (bx + dir * (len * 0.38f - k)), (int) (by + 3 * vs + k * 0.6f), 2, std::max(1, (int) (4 * vs - k * 0.3f)), bc);
  }
  // seabed with the habitat's lamp pooling on it
  uint16_t bed = c16(mix3({3, 9, 10}, {8, 26, 28}, day * 0.6f + 0.25f)), bed2 = c16(mix3({5, 14, 14}, {14, 40, 40}, day * 0.6f + 0.25f));
  for (int x = r.x; x < r.x + r.w; x++) {
    int i = (x - r.x) * 231 / (r.w - 1), y = r.y + r.h - (int) (BED[i] * vs);
    crect(x, y, 1, r.y + r.h - y, bed), cput(x, y, bed2);
    if (h2(i, 41) % 23 == 0) {  // tube worms and stalks
      int hgt = 3 + h2(i, 42) % (int) (7 * vs);
      crect(x, y - hgt, 1, hgt, bed2), cput(x, y - hgt - 1, c16(mix3({60, 30, 30}, {170, 70, 60}, 0.3f + 0.5f * day)));
    }
  }
  glow(r.x + r.w * 0.22f, r.y + r.h - 6 * vs, 30 * vs, 26, 34, 22);
  // manipulator arm: parked folded, or reaching down for a sample
  {
    double slot = floor(t / 1200.0);
    float u = fract(t / 1200.0) * 5, act = hf((uint32_t) (int64_t) slot, 51) < 0.22f ? trap(u, 0, 1.6f, 3.0f, 4.6f) : 0;
    float grip = act > 0.98f ? smooth(1.7f, 2.2f, u) : (u > 3 ? 1.0f : 0.0f) * (act > 0 ? 1 : 0);
    float bx = r.x + r.w - 2, by = r.y + r.h * 0.5f, l1 = 30 * vs, l2 = 26 * vs;
    float a1 = lerp(2.2f, 2.75f, act), a2 = lerp(0.6f, 1.75f, act);  // shoulder and elbow angles
    float ex = bx + cosf(a1) * l1, ey = by + sinf(a1) * l1 * 0.9f, hx = ex + cosf(a2) * l2, hy = ey + sinf(a2) * l2;
    uint16_t st = px::hex(0x3E5456), hi = px::hex(0x6E8C8A), dk = px::hex(0x1A2628);
    seg_line(bx, by, ex, ey, st, hi), seg_line(ex, ey, hx, hy, st, hi);
    cdisc((int) ex, (int) ey, 2, dk), cdisc((int) bx, (int) by, 3, dk);
    float open = 3.0f - 2.2f * grip;
    cline((int) hx, (int) hy, (int) (hx - open), (int) (hy + 5), hi), cline((int) hx, (int) hy, (int) (hx + open), (int) (hy + 5), hi);
    if (grip > 0.5f && act > 0.02f) crect((int) hx - 1, (int) hy + 4, 2, 2, P.warn);  // the sample
  }
  // Piper leaving or coming home
  Dive dv = dive_at(t);
  float near = dv.state == 1 ? (dv.h - 0.3f) * 10 : (dv.state == 3 ? (9.5f - dv.h) * 10 : -1);  // 0..1 over six minutes
  if (near >= 0 && near < 1) {
    float sc = 1 - near * 0.55f;
    float sx = r.x + r.w * (0.30f + 0.62f * near), sy = r.y + r.h * (0.62f - 0.28f * near);
    int w = (int) (22 * vs * sc), hgt = (int) (8 * vs * sc), ix = (int) sx, iy = (int) sy, dir = dv.state == 1 ? 1 : -1;
    uint16_t hull = c16(mix3({150, 120, 40}, {214, 176, 60}, 0.4f + 0.6f * day)), dk = px::hex(0x2A3436);
    for (int j = 0; j < hgt; j++) {
      float q = (j + 0.5f) / hgt * 2 - 1;
      int hw = (int) (w / 2 * sqrtf(1 - q * q * 0.8f));
      crect(ix - hw, iy + j, 2 * hw, 1, hull);
    }
    crect(ix - w / 6, iy - hgt / 3, w / 3, hgt / 3 + 1, dk), crect(ix - dir * (w / 2 + 2), iy + hgt / 3, 3, hgt / 3 + 1, dk);
    glow(sx + dir * (w / 2 + 6), sy + hgt * 0.5f, 10 * sc * vs, 110, 120, 90);
    splat(sx + dir * (w / 2.0f), sy + hgt * 0.5f, 255, 250, 210);
  }
  // fish school: about every other five minute slot, crossing in a minute and a half
  {
    double slot = floor(t / 300.0);
    uint32_t s = (uint32_t) (int64_t) slot;
    float u = fract(t / 300.0) / 0.32f;
    if (hf(s, 61) < 0.55f && u < 1) {
      int dir = h2(s, 62) & 1 ? 1 : -1;
      float cx = r.x + r.w * (dir > 0 ? -0.15f + 1.3f * u : 1.15f - 1.3f * u), cy = r.y + r.h * (0.25f + 0.4f * hf(s, 63)) + 5 * sinf(u * 6);
      uint16_t fc = c16(mix3({40, 70, 80}, {150, 200, 205}, 0.3f + 0.7f * day)), ft = c16(mix3({24, 44, 52}, {90, 140, 150}, 0.3f + 0.7f * day));
      for (uint32_t i = 0; i < 16; i++) {
        float ox = (hf(i, 64) - 0.5f) * 44 * vs + 2 * sinf((float) fmod(t, 100.0) * 0.7f + i), oy = (hf(i, 65) - 0.5f) * 20 * vs + 1.5f * sinf((float) fmod(t, 100.0) * 0.9f + i * 2);
        fish(cx + ox, cy + oy, dir, fc, ft);
      }
    }
  }
  // bioluminescence at night: slow soft pulses, a few at a time
  if (day < 0.7f) {
    float night = 1 - day / 0.7f;
    for (uint32_t i = 0; i < 16; i++) {
      double ph = t / (11.0 + i * 1.3) + i * 0.37;
      uint32_t s = (uint32_t) (int64_t) floor(ph) * 16 + i;
      float u = fract(ph), a = sinf(u * PI);
      a = a * a * night * (0.4f + 0.6f * hf(s, 73));
      float x = r.x + hf(s, 71) * r.w, y = r.y + hf(s, 72) * (r.h - 14 * vs) - u * 4;
      glow(x, y, 4.5f + 3 * hf(s, 74), (int) (22 * a), (int) (120 * a), (int) (104 * a));
      splat(x, y, (int) (90 * a), (int) (255 * a), (int) (220 * a));
    }
  }
  // marine snow, carried by the tide
  double carry = sin(fmod(t / TIDE, 1.0) * 6.283185307) * (TIDE / 6.283185307) * 0.9;
  for (uint32_t i = 0; i < 76; i++) {
    float vy = 0.5f + 1.3f * hf(i, 81), z = 0.35f + 0.65f * hf(i, 82);
    float y = fract(t * vy / (r.h + 8.0) + hf(i, 83)) * (r.h + 8) - 4;
    float x = fract((carry * z + hf(i, 84) * 1000.0) / (r.w + 8.0)) * (r.w + 8) - 4 + 1.5f * sinf(y * 0.11f + i);
    int m = (int) ((36 + 80 * z * z) * (0.55f + 0.45f * day));
    splat(r.x + x, r.y + y, m * 3 / 4, m, m);
  }
  unclip();
}
// A heavy bolted frame with round corners.
inline void port(R r, int rad) {
  R o = {r.x - 6, r.y - 6, r.w + 12, r.h + 12};
  uint16_t steel = px::hex(0x1C3336), hi = px::hex(0x3F6A68), lo = px::hex(0x0A1516);
  px::rect(o.x, o.y, o.w, o.h, steel);
  mask_round(o, rad + 4, P.bg);
  px::hline(o.x + rad, o.y, o.w - 2 * rad, hi), px::hline(o.x + rad, o.y + o.h - 1, o.w - 2 * rad, lo);
  window(r);
  mask_round(r, rad, steel);
  for (int x = r.x + rad - 4; x <= r.x + r.w - rad + 4; x += (r.w - 2 * rad + 8) / ((r.w - 2 * rad + 8) / 22)) {
    px::rect(x, r.y - 4, 2, 2, hi), px::put(x + 1, r.y - 3, lo);
    px::rect(x, r.y + r.h + 2, 2, 2, hi), px::put(x + 1, r.y + r.h + 3, lo);
  }
  for (int y = r.y + rad - 2; y <= r.y + r.h - rad + 2; y += std::max(8, (r.h - 2 * rad + 4) / std::max(1, (r.h - 2 * rad + 4) / 22))) {
    px::rect(r.x - 4, y, 2, 2, hi), px::put(r.x - 3, y + 1, lo);
    px::rect(r.x + r.w + 2, y, 2, 2, hi), px::put(r.x + r.w + 3, y + 1, lo);
  }
  px::hline(r.x + rad, r.y - 1, r.w - 2 * rad, lo), px::hline(r.x + rad, r.y + r.h, r.w - 2 * rad, hi);
  clip(r);
  for (int j = 0; j < r.h / 2; j++) crect_mix(r.x + rad + 6 + (r.h / 2 - j) / 2, r.y + 3 + j, 6, 1, 0xFFFF, 1);
  unclip();
}

// ---- sonar -------------------------------------------------------------------------------------------
inline void sonar(int cx, int cy, int r) {
  Blip b[8];
  int n = 0;
  double t = N.t;
  Dive d = dive_at(t);
  if (d.state >= 1 && d.state <= 3) b[n++] = {d.brg, clampf(d.range / 3.4f, 0.06f, 0.97f), P.text, 2};
  b[n++] = {0.9f, 0.55f, P.acc2, 2}, b[n++] = {4.1f, 0.8f, P.acc2, 2}, b[n++] = {2.6f, 0.33f, P.acc2, 1};  // rock, wreck, mooring
  float bu, brng;
  if (big_at(t, bu, brng)) b[n++] = {1.2f + hf((uint32_t) (int64_t) floor(t / BIG), 24) * 4 + bu * 0.1f, brng, P.warn, 2};
  float until, frac;
  if (pass_live(until, frac) && until < 1800) {
    float a0 = orbit::dir_angle(L.pd1), a1 = orbit::dir_angle(L.pd2);
    float x = until > 0 ? sinf(a0) : lerp(sinf(a0), sinf(a1), frac), y = until > 0 ? cosf(a0) : lerp(cosf(a0), cosf(a1), frac);
    b[n++] = {atan2f(x, y), clampf(sqrtf(x * x + y * y), 0.05f, 1) * 0.95f, P.warn, 3};
  }
  scope(cx, cy, r, 10, b, n, P.acc);
  // the ping itself: a ring that opens out once per sweep and fades
  float u = fract(t / 10.0);
  if (u < 0.6f) {
    int rr = (int) (u / 0.6f * (r - 1)), k = (int) (10 * (1 - u / 0.6f));
    for (int i = 0; i < rr * 6 + 8; i++) {
      float a = i * TAU / (rr * 6 + 8);
      px::put(cx + (int) lroundf(cosf(a) * rr), cy + (int) lroundf(sinf(a) * rr), blend(px::get(cx + (int) lroundf(cosf(a) * rr), cy + (int) lroundf(sinf(a) * rr)), P.acc, k));
    }
  }
}
// The line under the scope, and a small second one: the real contact when there is one.
inline void sonar_line(int x, int y, int x_max) {
  float until, frac, bu, brng;
  if (pass_live(until, frac) && until < 5400) {
    fit(x, y, until > 0 ? F("CONTACT %s", L.pd1) : "CONTACT UP", P.warn, x_max);
    pip(x, y + 11, true, P.warn), tiny(x + 6, y + 10, until > 0 ? countdown(until) : F("ELEV %.0f*", L.pel), P.warn);
    return;
  }
  Dive d = dive_at(N.t);
  if (big_at(N.t, bu, brng)) fit(x, y, F("LARGE %.0f M", brng * 900), P.warn, x_max);
  else if (d.state >= 1 && d.state <= 3) fit(x, y, F("PIPER %.1fKM", d.range), P.text, x_max);
  else fit(x, y, "NO CONTACTS", P.dim, x_max);
  tiny(x, y + 10, "PING 10 S", P.dim);
}

// ---- panel -------------------------------------------------------------------------------------------
inline void box(int x, int y, int w, int h, const char *title) {  // corner brackets
  uint16_t c = P.line;
  px::hline(x, y, 5, c), px::vline(x, y, 5, c), px::hline(x + w - 5, y, 5, c), px::vline(x + w - 1, y, 5, c);
  px::hline(x, y + h - 1, 5, c), px::vline(x, y + h - 5, 5, c), px::hline(x + w - 5, y + h - 1, 5, c), px::vline(x + w - 1, y + h - 5, 5, c);
  tiny(x + 8, y - 2, title, P.dim);
}
inline void header() {
  txt(4, 2, "HABITAT STILLWATER", P.text);
  tiny(170, 4, "LINK", P.dim), pip(188, 5, live(), P.acc);
  txt_r(W - 4, 2, F("%02d:%02d", N.hh, N.mm), P.acc);
  for (int x = 0; x < W; x += 2) px::put(x, 11, P.dim);
}
inline void tide_strip(int x, int y, int w, int h) {
  static float tv[232];
  for (int i = 0; i < w; i++) tv[i] = 0.5f + tide(N.t + (i - w / 2) * (86400.0 / w)) / 3.8f;
  px::hline(x, y + h / 2, w, P.line);
  plot(x, y, w, h, tv, P.acc2);
  px::vline(x + w / 2, y, h, P.dim);
  int yy = y + h - 1 - (int) lroundf(clampf(tv[w / 2], 0, 1) * (h - 1));
  px::rect(x + w / 2 - 1, yy - 1, 3, 3, P.acc);
}
inline int sea_state(float kt) { return kt < 4 ? 1 : (kt < 11 ? 2 : (kt < 17 ? 3 : (kt < 22 ? 4 : (kt < 28 ? 5 : 6)))); }

inline void draw(int lay) {
  P = PAL;
  px::fill(P.bg);
  header();
  bool lk = live(), wl = wx_live();
  double t = N.t;
  Dive d = dive_at(t);
  float td = tide(t), depth = gauge(0, 312.0f + td, 0.02f);
  float o2 = gauge(1, 20.8f + 0.1f * wander(t, 2100, 91)), c2 = gauge(2, co2(t));
  float teth = gauge(3, lk ? 6 + L.cpu * 0.3f : 14 + 2.5f * wander(t, 900, 92));
  gauge(4, lk && L.temp > 0 ? L.temp : 31 + teth * 0.5f);
  float water = gauge(5, lk ? L.mem : 62 + 6 * wander(t, 5000, 93)), stores = gauge(6, lk ? L.disk : 77 - 9 * fract(t / (6 * 86400.0)));
  float wind = gauge(7, wl ? L.wwind / 1.852f : 9 + 6 * wander(t, 4000, 94));
  float pb = gauge(8, d.batt);
  float cur = current(t);
  if (lay == 1) {
    port({9, 21, 222, 174}, 26);
    txt(4, 207, F("%.1f M", shown(0)), P.acc);
    tiny(52, 209, F("TIDE %+.1f M %s", td, cur > 0 ? "FLOOD" : "EBB"), P.dim);
    tiny_r(W - 4, 209, F("PIPER %s", d.state == 4 || d.state == 0 ? "DOCKED" : DSTATE[d.state]), P.dim);
    px::hline(4, 217, W - 8, P.line);
    tiny(4, 220, F("O2 %.1f%%  CO2 %.2f%%  TETHER %.1f KW", shown(1), shown(2), shown(3)), P.dim);
    if (pass_live(wind, water) && wind < 5400) tiny_r(W - 4, 220, wind > 0 ? F("CONTACT %s %s", L.pd1, countdown(wind)) : "CONTACT UP", P.warn);
    if (lg_n) txt(4, 230, hhmm(lg[lg_n - 1].t), P.dim), fit(38, 230, lg[lg_n - 1].s, P.text, W - 4);
    return;
  }
  if (lay == 2) {
    box(3, 17, 118, 112, "SONAR");
    sonar(62, 66, 44);
    sonar_line(8, 113, 118);
    box(124, 17, 113, 112, "DSV PIPER");
    fit(129, 24, DSTATE[d.state], P.acc, 234);
    tiny(129, 37, "RANGE KM", P.dim), txt(129, 44, F("%.2f", d.range), P.text);
    tiny(184, 37, "DEPTH M", P.dim), txt(184, 44, F("%.0f", d.depth), P.text);
    tiny(129, 57, "BATTERY", P.dim), bar_h(129, 64, 70, 6, pb / 100, pb < 40 ? P.warn : P.acc, 10), tiny(203, 65, F("%.0f%%", shown(8)), P.text);
    float nxt = d.state == 4 ? (16.3f - d.h) : (d.state == 0 ? 0.3f - d.h : 9.5f - d.h);
    tiny(129, 76, d.state == 4 || d.state == 0 ? "NEXT DIVE" : "BACK IN", P.dim), txt(129, 83, dur(nxt * 3600), P.text);
    tiny(129, 96, "TIDE 24 H", P.dim), tiny_r(234, 96, F("%+.1f M", td), P.text);
    tide_strip(129, 104, 105, 20);
    box(3, 134, 234, 104, "HABITAT LOG");
    draw_log(7, 142, 10, 234, P.text, P.dim, P.acc2);
    return;
  }
  port({9, 21, 146, 92}, 18);
  box(164, 17, 73, 100, "SONAR");
  sonar(200, 59, 33);
  sonar_line(166, 98, 236);
  // depth
  box(3, 124, 76, 54, "DEPTH");
  const char *ds = F("%.1f", shown(0));
  seg(8, 131, ds, 8, 15, 2, P.text);
  tiny(66, 141, "M", P.dim);
  tiny(8, 151, F("%.1f BAR", 1 + shown(0) * 0.1005f), P.dim);
  tiny(8, 160, "WATER", P.dim), pip(30, 161, lk, P.acc), bar_h(36, 160, 24, 5, water / 100, P.acc), tiny_r(76, 160, F("%.0f%%", shown(5)), P.text);
  tiny(8, 168, "STORE", P.dim), pip(30, 169, lk, P.acc), bar_h(36, 168, 24, 5, stores / 100, P.acc), tiny_r(76, 168, F("%.0f%%", shown(6)), P.text);
  // atmosphere
  box(82, 124, 76, 54, "ATMOSPHERE");
  bar_v(87, 131, 7, 34, (o2 - 19) / 3, P.acc, 0), bar_v(98, 131, 7, 34, c2 / 0.7f, c2 > 0.48f ? P.warn : P.acc2, 0);
  tiny(87, 168, "O2", P.dim), tiny(97, 168, "CO2", P.dim);
  tiny(112, 131, "OXYGEN", P.dim), txt(112, 138, F("%.1f%%", shown(1)), P.text);
  tiny(112, 149, "CO2", P.dim), txt(112, 156, F("%.2f%%", shown(2)), P.text);
  tiny(112, 168, F("SCRUB %.0f%%", fract((t - E0) / 21600.0) * 100), P.dim);
  // power
  box(161, 124, 76, 54, "POWER");
  tiny(166, 131, "TETHER KW", P.dim), pip(204, 132, lk, P.acc);
  const char *ts = F("%.1f", shown(3));
  seg(166, 139, ts, 7, 13, 2, P.text);
  bar_h(166, 156, 66, 5, teth / 40, P.acc, 11);
  tiny(166, 164, "THERM", P.dim), pip(188, 165, lk && L.temp > 0, P.acc), tiny_r(233, 164, F("%.0f*C", shown(4)), P.text);
  tiny(166, 171, "PIPER BATT", P.dim), tiny_r(233, 171, F("%.0f%%", shown(8)), P.text);
  // tide and surface
  box(3, 184, 154, 24, "TIDE AND CURRENT");
  tide_strip(8, 189, 90, 16);
  tiny(103, 189, F("%+.1f M", td), P.text), tiny(103, 196, cur > 0 ? "FLOOD" : "EBB", P.acc), tiny(127, 196, F("%.1f KT", fabsf(cur) * 0.9f), P.dim);
  box(161, 184, 76, 24, "SURFACE");
  pip(198, 183, wl, P.acc);
  tiny(166, 189, F("WIND %.0f KT", shown(7)), P.text), tiny(166, 197, F("SEA STATE %d", sea_state(wind)), P.dim);
  draw_log(4, 212, 3, W - 4, P.text, P.dim, P.acc2);
}

// ---- log ---------------------------------------------------------------------------------------------
inline void gather() {
  double t = lg_now;
  for (int k = 0; k < 2; k++) {
    double d0 = (floor((t - E0) / DIVE) - k) * DIVE + E0;
    int n = (int) fmod(floor((d0 - E0) / DIVE), 1000.0);
    ev(d0, "PIPER PRE-DIVE CHECKS, DIVE %d", n);
    ev(d0 + 0.3 * 3600, "PIPER AWAY FROM THE MOON POOL");
    ev(d0 + 1.2 * 3600, "PIPER ON STATION - SURVEY BEGUN");
    ev(d0 + 4.5 * 3600, "PIPER: TRANSECT 2 COMPLETE");
    ev(d0 + 8.5 * 3600, "PIPER HOMEBOUND");
    ev(d0 + 9.5 * 3600, "PIPER DOCKED - ON CHARGE");
    ev(d0 + 10.2 * 3600, "DIVE %d SAMPLES TO WET LAB", n);
  }
  double n0 = floor(t / TIDE);
  for (int k = 0; k < 3; k++) {
    ev((n0 - k + 0.25) * TIDE, "HIGH WATER - SLACK, EBB NEXT");
    ev((n0 - k + 0.75) * TIDE, "LOW WATER - SLACK, FLOOD NEXT");
  }
  for (int k = 0; k < 3; k++) {
    ev((floor((t - E0) / 21600.0) - k) * 21600.0 + E0, "SCRUBBER CANISTER SWAPPED");
    double slot = floor(t / BIG) - k;
    uint32_t s = (uint32_t) (int64_t) slot;
    if (hf(s, 21) <= 0.7f) {
      double mid = (slot + 0.3 + 0.4 * hf(s, 22)) * BIG;
      ev(mid - 900, "SONAR: LARGE CONTACT CLOSING");
      ev(mid + 60, "LARGE ANIMAL PASSED THE VIEWPORT");
    }
  }
  for (int k = 0; k < 12; k++) {
    double slot = floor(t / 1200.0) - k;
    if (hf((uint32_t) (int64_t) slot, 51) < 0.22f) ev(slot * 1200.0 + 3.2 / 5 * 1200.0, "ARM: SEDIMENT SAMPLE STOWED");
  }
  double midnight = floor((t + tz_off) / 86400.0) * 86400.0 - tz_off;
  for (int dd = 0; dd < 2; dd++) {
    ev(midnight - dd * 86400.0 + N.rise * 3600.0, "SURFACE SUNRISE - DAY LAMPS");
    ev(midnight - dd * 86400.0 + N.set * 3600.0, "SURFACE DARK - LAMPS LOW");
  }
  static const char *const R[] = {"HULL VALVES CHECKED", "VIEWPORT SEALS OK", "HYDROPHONE LOG SAVED", "MOON POOL CALM",
                                  "DEHUMIDIFIER CYCLE", "GALLEY WATER TOPPED", "TETHER TENSION NORMAL", "BILGE DRY"};
  double si = floor(t / 3300.0);
  for (int i = 0; i < 20; i++, si -= 1) {
    double ts = (si + 0.15 + 0.7 * hf((uint32_t) (int64_t) si, 5)) * 3300.0;
    if (ts > lg_now) continue;
    if (!log_want(ts)) break;
    ev(ts, "%s", R[h2((uint32_t) (int64_t) si, 6) % 8]);
  }
  log_chat(3, "BUOY DOWNLINK", "BUOY UPLINK");
}

}  // namespace sea
}  // namespace outpost
