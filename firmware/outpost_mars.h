// Outpost, location 3: Tiller Basin outpost, Mars. Included by outpost.h.
// The window follows the real time of day as the sol: butterscotch sky, a small sun, a blue glow at sunset, stars.
// Every nine days a dust storm builds over 8 hours, sits for a day and clears over 10 (solar falls, the batteries
// drain and recover). The rover Wren makes an 8 day survey traverse and comes back with samples, a supply lander
// sets down every 12 days and leaves two days later, and the greenhouse crop takes 24 days.
#pragma once

namespace outpost {
namespace mars {

static const Pal PAL = {px::hex(0x130B08), px::hex(0x22150F), px::hex(0x4A3020), px::hex(0xA87656),
                        px::hex(0xF6E6D4), px::hex(0xF0714A), px::hex(0x7A3420), px::hex(0xFFC857)};
static const int PW = 232;
inline float RIM[PW], D1[PW], D2[PW];
inline bool made = false;
inline bool prep() {
  if (made) return true;
  for (int x = 0; x < PW; x++) {
    float r = 9 + 5 * vnoise(x / 34.0, 1) + 3 * vnoise(x / 11.0, 2) + 1.5f * vnoise(x / 4.0, 3);
    r += 7 * smooth(120, 150, x) * (1 - smooth(176, 215, x));                         // a mesa on the rim
    RIM[x] = clampf(r, 2, 26);
    D1[x] = 7 + 5 * sinf(x / 38.0f + 1.0f) + 2.5f * vnoise(x / 26.0, 4);      // middle dunes: below the horizon
    D2[x] = 24 + 8 * sinf(x / 47.0f + 4.2f) + 3 * vnoise(x / 30.0, 5);     // near dunes
  }
  made = true;
  return true;
}

// ---- the long arcs -----------------------------------------------------------------------------------
static const double STORM = 9 * 86400.0, ROVER = 8 * 86400.0, LANDER = 12 * 86400.0, CROP = 24 * 86400.0;
inline float storm_h(double t) { return fract((t - E0 + 2.3 * 86400.0) / STORM) * 216; }  // hours into the 9 day cycle
inline float storm_f(double t) { return trap(storm_h(t), 0, 8, 32, 42); }
inline float tau(double t) { return 0.42f + 0.06f * wander(t, 9000, 31) + 4.1f * storm_f(t); }
inline const char *sky_state(double t) {
  float h = storm_h(t);
  return h < 8 ? "DUST STORM BUILDING" : (h < 32 ? "DUST STORM" : (h < 42 ? "STORM CLEARING" : "CLEAR SKY"));
}
inline float solar_kw(double t) { return 14.5f * clampf(N.sun * 1.25f, 0, 1) * expf(-0.36f * (tau(t) - 0.42f)); }
inline float battery(double t) {
  float h = storm_h(t), deficit = smooth(4, 30, h) * (1 - smooth(36, 96, h));
  float night = 24 - (N.set - N.rise), g;
  if (N.lh >= N.rise && N.lh < N.set) g = 1 - smooth(0, 5, N.lh - N.rise);
  else g = (N.lh >= N.set ? N.lh - N.set : N.lh + 24 - N.set) / night;
  return clampf(100 - 46 * deficit - 28 * g * (1 - 0.4f * deficit), 12, 100);
}
struct Rover {
  int cyc, state;  // 0 checkout, 1 outbound, 2 sampling, 3 returning, 4 in bay
  float u, f, range_km;
  int samples;
};
static const char *const RSTATE[] = {"IN BAY - CHECKOUT", "OUTBOUND", "AT SITE - SAMPLING", "RETURNING", "IN BAY - SAMPLES TO LAB"};
inline Rover rover_at(double t) {
  Rover r;
  double x = (t - E0) / ROVER, fl = floor(x);
  r.cyc = (int) fl, r.u = (float) (x - fl) * 8;
  float reach = 18 + 16 * hf((uint32_t) r.cyc, 41);
  if (r.u < 0.25f) r.state = 0, r.f = 0;
  else if (r.u < 3.0f) r.state = 1, r.f = (r.u - 0.25f) / 2.75f;
  else if (r.u < 3.6f) r.state = 2, r.f = 1;
  else if (r.u < 6.4f) r.state = 3, r.f = 1 - (r.u - 3.6f) / 2.8f;
  else r.state = 4, r.f = 0;
  r.range_km = r.f * reach;
  r.samples = r.state == 0 ? 0 : (r.state == 1 ? (int) (r.f * 4) * 2 : (r.state == 2 ? 6 + (int) ((r.u - 3.0f) / 0.6f * 6) : 12));
  return r;
}
inline void rover_xy(int cyc, float f, R m, float &x, float &y) {  // the hab is at the left third of the map
  float hx = m.x + m.w * 0.24f, hy = m.y + m.h * 0.55f, a0 = (hf((uint32_t) cyc, 42) - 0.5f) * 1.5f;
  float px0 = hx, py0 = hy, seg = f * 4;
  for (int k = 1; k <= 4; k++) {
    float a = a0 + (hf((uint32_t) cyc * 8 + k, 43) - 0.5f) * 1.1f, rr = k / 4.0f;
    float wx = hx + cosf(a) * rr * m.w * 0.70f, wy = hy + sinf(a) * rr * m.h * 0.42f;
    if (seg <= k) {
      float q = seg - (k - 1);
      x = lerp(px0, wx, q), y = lerp(py0, wy, q);
      return;
    }
    px0 = wx, py0 = wy;
  }
  x = px0, y = py0;
}
inline float lander_d(double t) { return fract((t - E0 + 5.1 * 86400.0) / LANDER) * 12; }  // days into the 12 day cycle
inline float crop(double t, int &n) {
  double x = (t - E0) / CROP, fl = floor(x);
  n = (int) fl;
  return (float) (x - fl);
}
static const char *const CROPS[] = {"LETTUCE", "RADISH", "DWARF WHEAT", "SOY", "KALE"};

// ---- the window --------------------------------------------------------------------------------------
inline void window(R r) {
  clip(r);
  double t = N.t;
  float sf = storm_f(t), e = N.sun, day = smooth(-0.15f, 0.3f, e), low = 1 - smooth(0.02f, 0.45f, fabsf(e));
  float vs = r.h / 100.0f;
  int hz = r.y + (int) (r.h * 0.56f);
  RGB top = mix3({8, 8, 16}, {186, 138, 110}, day), bot = mix3({34, 22, 26}, {232, 190, 150}, day);
  RGB dust_day = {168, 110, 70}, dust = mix3({30, 19, 14}, dust_day, day);
  top = mix3(top, {96, 84, 104}, low * day * 0.6f), bot = mix3(bot, {150, 140, 156}, low * 0.55f * smooth(-0.3f, 0.0f, e));
  top = mix3(top, dust, sf * 0.9f), bot = mix3(bot, dust, sf * 0.8f);
  float light = 0.21f + 0.79f * day * (1 - 0.45f * sf);
  RGB haze = bot;
  auto lit = [&](RGB c, float k) { return c16(mix3({c.r * k * light, c.g * k * light, c.b * k * light * (day < 0.3f ? 1.25f : 1)}, haze, 0)); };
  RGB rimc = mix3({146, 96, 78}, haze, 0.45f + 0.55f * smooth(0.15f, 0.7f, sf));
  rimc = {rimc.r * (0.3f + 0.7f * light), rimc.g * (0.3f + 0.7f * light), rimc.b * (0.3f + 0.7f * light)};
  if (day < 0.5f) rimc = mix3({22, 15, 17}, rimc, day * 2);
  float mid_h = sf * 0.55f;
  RGB mA = mix3({190, 112, 66}, haze, mid_h * 0.9f), mB = mix3({128, 70, 44}, haze, mid_h * 0.9f);
  uint16_t plain16 = c16(mix3(rimc, {mA.r * light, mA.g * light, mA.b * light}, 0.55f));
  uint16_t rim16 = c16(rimc), m_lit = lit(mA, 1), m_sh = lit(mB, 1), n_lit = lit(mix3({168, 92, 50}, dust, sf * 0.4f), 1),
           n_sh = lit(mix3({98, 50, 30}, dust, sf * 0.4f), 1), n_rip = lit(mix3({140, 74, 40}, dust, sf * 0.4f), 1);
  // sun
  float sx = r.x + r.w * (0.08f + 0.84f * clampf((N.lh - N.rise) / (N.set - N.rise), 0, 1)), sy = hz - 6 * vs - e * r.h * 0.46f;
  bool sun_left = sx < r.x + r.w / 2;
  for (int y = r.y; y < r.y + r.h; y++) {
    float f = clampf((y - r.y) / (float) (hz - r.y), 0, 1);
    RGB sc = mix3(top, bot, f * f);
    int da = (y & 1) ? 3 : -3, db = (y & 1) ? -1 : 1;
    uint16_t sky0 = rgbi((int) sc.r + da, (int) (sc.g + da * 0.5f), (int) sc.b + da), sky1 = rgbi((int) sc.r + db, (int) (sc.g + db * 0.5f), (int) sc.b + db);
    uint16_t *row = px::buf + y * W;
    for (int x = r.x; x < r.x + r.w; x++) {
      int i = (x - r.x) * (PW - 1) / (r.w - 1);
      int yr = hz - (int) (RIM[i] * vs), y1 = hz + (int) (D1[i] * vs) - (int) (6 * vs), y2 = hz + (int) (D2[i] * vs);
      if (y >= y2) {  // slopes facing the sun are lighter; the difference fades down the face
        int s = clampi(16 + (int) ((D2[i < PW - 6 ? i + 6 : i] - D2[i > 5 ? i - 6 : i]) * (sun_left ? 4.5f : -4.5f)), 0, 32);
        uint16_t c = blend(n_sh, n_lit, s + (16 - s) * std::min(16, (y - y2) / 2) / 16);
        row[x] = ((y - y2) % 7 == 5) ? blend(c, n_rip, 10) : c;
      } else if (y >= y1) {
        int s = clampi(16 + (int) ((D1[i < PW - 6 ? i + 6 : i] - D1[i > 5 ? i - 6 : i]) * (sun_left ? 5.0f : -5.0f)), 0, 32);
        row[x] = blend(m_sh, m_lit, s + (16 - s) * std::min(16, y - y1) / 16);
      } else if (y >= hz) row[x] = plain16;
      else if (y >= yr) row[x] = rim16;
      else row[x] = (x & 1) ? sky1 : sky0;
    }
  }
  // stars and the sun go behind the land: draw them only into sky pixels by clipping above the rim line
  R skyclip = {r.x, r.y, r.w, hz - r.y - (int) (27 * vs)};
  if (day < 0.6f && sf < 0.6f) {
    clip(skyclip);
    for (uint32_t i = 0; i < 44; i++) {
      float m = (0.4f + 0.6f * hf(i, 53)) * (1 - day / 0.6f) * (1 - sf / 0.6f);
      splat(r.x + hf(i, 51) * r.w, r.y + hf(i, 52) * skyclip.h, (int) (m * 230), (int) (m * 220), (int) (m * 210));
    }
  }
  clip({r.x, r.y, r.w, hz - r.y});
  if (e > -0.25f) {
    float vis = (1 - 0.8f * sf) * smooth(-0.25f, -0.02f, e);
    glow(sx, sy, 30 * vs, (int) (30 * vis * low), (int) (56 * vis * low), (int) (110 * vis * low));  // blue around a low sun
    glow(sx, sy, 9 * vs, (int) (120 * vis), (int) (110 * vis), (int) (100 * vis));
    if (e > 0) cdisc((int) sx, (int) sy, 1, c16(mix3(dust, {255, 250, 240}, vis)));
    // repaint the rim over the glow where the sun is behind it
    for (int x = std::max(r.x, (int) (sx - 31 * vs)); x < std::min(r.x + r.w, (int) (sx + 31 * vs)); x++) {
      int i = (x - r.x) * (PW - 1) / (r.w - 1);
      for (int y = hz - (int) (RIM[i] * vs); y < hz; y++) cput(x, y, rim16);
    }
  }
  clip(r);
  // the outpost's own things: solar panels on the near ground, a mast with a beacon
  int gx = r.x + r.w - (int) (64 * vs), gy = hz + (int) (30 * vs);
  for (int k = 0; k < 3; k++) {
    int x = gx + k * (int) (17 * vs), y = gy + k * 2;
    uint16_t pc = c16(mix3(mix3({14, 18, 30}, {40, 56, 92}, day), dust, sf * 0.7f));
    crect(x, y, (int) (13 * vs), 3, pc), crect(x, y, (int) (13 * vs), 1, c16(mix3({40, 44, 56}, {150, 170, 200}, day * (1 - sf))));
    crect(x + (int) (6 * vs), y + 3, 1, 4, px::hex(0x2A1C16));
  }
  int mx = r.x + (int) (22 * vs);
  crect(mx, hz - (int) (4 * vs), 1, (int) (34 * vs), px::hex(0x2A1C16)), crect(mx - 2, hz - (int) (4 * vs) + 3, 5, 1, px::hex(0x2A1C16));
  float br = 0.5f + 0.5f * sinf(fract(t / 6.0) * TAU);
  glow(mx + 0.5f, hz - 4 * vs, 3.5f, (int) (200 * br), (int) (60 * br), (int) (40 * br));
  // rover leaving or coming home
  Rover rv = rover_at(t);
  float near = rv.state == 1 ? rv.f * 2.75f * 24 * 2 : (rv.state == 3 ? rv.f * 2.8f * 24 * 2 : -1);  // half hours from home
  if (near >= 0 && near < 1) {
    int x = r.x + (int) (r.w * (0.30f + 0.45f * near)), y = hz + (int) ((16 - 9 * near) * vs);
    uint16_t body = lit({210, 210, 200}, 1);
    crect(x, y, 6, 2, body), crect(x + 1, y - 2, 3, 2, body), crect(x, y + 2, 2, 1, 0x0000), crect(x + 4, y + 2, 2, 1, 0x0000);
    if (day < 0.5f) splat(x + (rv.state == 1 ? 6.5f : -0.5f), y + 0.5f, 255, 240, 190);
  }
  // supply lander: comes down on a plume, sits on the plain for two days, goes back up
  float ld = lander_d(t);
  int lx = r.x + (int) (r.w * 0.62f), ly = hz + (int) (6 * vs);
  float dsec = ld * 86400, asec = (ld - 2.0f) * 86400;
  if (dsec < 240) {
    float u = dsec / 240, y = lerp(r.y + 4, ly - 4, 1 - (1 - u) * (1 - u));
    glow(lx + 1, y + 5, 5, 200, 150, 80), crect(lx, (int) y, 3, 4, px::hex(0xE8E4DC));
  } else if (ld < 2.0f) {
    crect(lx, ly - 4, 3, 4, lit({225, 220, 210}, 1)), crect(lx - 1, ly, 1, 2, 0x0000), crect(lx + 3, ly, 1, 2, 0x0000);
  } else if (asec < 150) {
    float u = asec / 150, y = lerp(ly - 4, r.y - 6, u * u);
    glow(lx + 1, y + 5, 5, 200, 150, 80), crect(lx, (int) y, 3, 4, px::hex(0xE8E4DC));
  }
  // dust devil: by day in clear weather, one at a time, wandering across the middle distance
  int slot = (int) fmod(floor(t / 600.0), 1e6);
  if (e > 0.25f && sf < 0.1f && hf((uint32_t) slot, 61) < 0.45f) {
    float u = fract(t / 600.0), al = trap(u, 0.05f, 0.2f, 0.75f, 0.92f);
    float bx = r.x + r.w * (0.15f + 0.6f * hf((uint32_t) slot, 62)) + (hf((uint32_t) slot, 63) - 0.5f) * 90 * u, by = hz + 9 * vs;
    uint16_t dc = c16(mix3(bot, {214, 170, 130}, 0.5f));
    for (int j = 0; j < (int) (26 * vs); j++) {
      float w = 1 + j * 0.12f, sway = sinf(j * 0.35f + (float) fmod(t, 1000.0) * 0.8f) * (0.6f + j * 0.05f);
      crect_mix((int) (bx + sway - w), (int) by - j, (int) (2 * w) + 1, 1, dc, (int) (al * (11 - j * 7 / (26 * vs))));
    }
  }
  // blowing dust in a storm
  if (sf > 0.02f) {
    for (uint32_t i = 0; i < 46; i++) {
      float sp = 3 + 5 * hf(i, 71), x = fract((t * sp) / (r.w + 40.0) + hf(i, 72)) * (r.w + 40) - 20, y = hf(i, 73) * r.h;
      int a = (int) (sf * (10 + 14 * hf(i, 74)));
      splat(r.x + x, r.y + y + sinf(x * 0.05f + i) * 3, a * 3, a * 2, a);
      splat(r.x + x - 1.5f, r.y + y + sinf(x * 0.05f + i) * 3, a * 2, a, a / 2);
    }
  }
  unclip();
}
inline void frame_window(R r) {
  mask_round(r, 7, P.panel);
  bezel(r, px::hex(0x6A4630), P.panel, 0x0000);
  for (int k = 0; k < 4; k++) px::rect(k & 1 ? r.x + r.w + 4 : r.x - 7, k & 2 ? r.y + r.h + 1 : r.y - 4, 3, 3, P.line);
  sheen(r, r.w * 5 / 8, 1);
}

// ---- panel -------------------------------------------------------------------------------------------
inline void tile(int x, int y, int w, int h, const char *title) {
  px::rect(x, y, w, h, P.panel);
  px::put(x, y, P.bg), px::put(x + w - 1, y, P.bg), px::put(x, y + h - 1, P.bg), px::put(x + w - 1, y + h - 1, P.bg);
  px::rect(x + 3, y + 3, 2, 5, P.acc);
  tiny(x + 7, y + 3, title, P.dim);
}
inline void header() {
  px::rect(0, 0, W, 12, P.panel);
  txt(5, 3, "TILLER BASIN", P.text);
  int sol = (int) fmod(floor((N.t + tz_off - E0) / 86400.0), 10000.0);
  tiny(82, 5, F("SOL %d", sol), P.dim);
  tiny(170, 5, "LINK", P.dim), pip(188, 6, live(), P.acc);
  txt_r(W - 5, 3, F("%02d:%02d", N.hh, N.mm), P.acc);
}
inline void rover_map(R m, const Rover &rv, bool big) {
  px::rect(m.x, m.y, m.w, m.h, blend(P.bg, 0x0000, 8));
  for (int j = 2; j < m.h - 1; j += 3)  // contour-like dots
    for (int i = 1; i < m.w - 1; i += 2) {
      float n = vnoise((m.x * 0 + i) * (big ? 0.05 : 0.11) + 7, 81 + (int) (j * (big ? 0.2f : 0.45f)));
      if (fabsf(n) < 0.06f) px::put(m.x + i, m.y + j, P.line);
    }
  float x, y, hx, hy;
  rover_xy(rv.cyc, 0, m, hx, hy);
  for (int i = 1; i <= 48; i++) {
    float f = i / 48.0f;
    rover_xy(rv.cyc, f, m, x, y);
    bool done = rv.state >= 2 || f <= rv.f;
    if (done || i % 2 == 0) px::put((int) x, (int) y, done ? P.acc2 : P.dim);
  }
  for (int k = 1; k <= 4; k++) {
    rover_xy(rv.cyc, k / 4.0f, m, x, y);
    px::rect((int) x - 1, (int) y - 1, 3, 3, (rv.state >= 2 || rv.f >= k / 4.0f) ? P.acc : P.dim), px::put((int) x, (int) y, P.bg);
    if (big) tiny((int) x + 3, (int) y - 6, F("S%d", k), P.dim);
  }
  px::rect((int) hx - 2, (int) hy - 2, 5, 5, P.text), px::rect((int) hx - 1, (int) hy - 1, 3, 3, P.bg);
  if (big) tiny((int) hx - 5, (int) hy + 5, "HAB", P.dim);
  rover_xy(rv.cyc, rv.f, m, x, y);
  if (rv.state >= 1 && rv.state <= 3) px::rect((int) x - 1, (int) y - 1, 3, 3, P.warn);
}
inline void plants(int x, int y, int n, float g, bool lamp_on) {
  px::rect(x, y, n * 8 + 1, 2, lamp_on ? px::hex(0xD98AE0) : P.line);  // grow light
  px::rect(x, y + 22, n * 8 + 1, 3, P.line);
  uint16_t leaf = px::hex(0x74C45E), stem = px::hex(0x3F8A3C);
  for (int k = 0; k < n; k++) {
    int px0 = x + 4 + k * 8, hgt = (int) lroundf(clampf(g * (0.85f + 0.3f * hf(k, 91)), 0.04f, 1) * 17);
    px::rect(px0, y + 22 - hgt, 1, hgt, stem);
    for (int j = 3; j <= hgt; j += 3) {
      int w = j > hgt - 3 ? 1 : 2;
      px::rect(px0 - w, y + 22 - j, w, 1, leaf), px::rect(px0 + 1, y + 22 - j - 1, w, 1, leaf);
    }
    if (hgt > 14) px::rect(px0 - 1, y + 22 - hgt - 1, 3, 2, leaf);
  }
}
inline void field(int x, int y, const char *label, const char *value, bool real, bool is_real) {
  tiny(x, y, label, P.dim);
  if (real) pip(x + tiny_w(label) + 2, y + 1, is_real, P.acc);
  txt(x, y + 8, value, P.text);
}

inline void draw(int lay) {
  P = PAL;
  px::fill(P.bg);
  header();
  bool lk = live(), wl = wx_live();
  double t = N.t;
  Rover rv = rover_at(t);
  int crop_n;
  float cg = crop(t, crop_n);
  float sol_kw = gauge(0, solar_kw(t)), batt = gauge(1, battery(t));
  float pres = gauge(2, 70.3f + 0.25f * wander(t, 2600, 32)), o2 = gauge(3, 20.9f + 0.12f * wander(t, 1900, 33));
  float gen = gauge(4, lk ? 2.5f + L.cpu * 0.075f : 6.2f + 0.6f * wander(t, 800, 34));
  gauge(5, lk && L.temp > 0 ? L.temp : 44 + gen * 1.6f);
  gauge(6, lk ? L.mem : 66 - 9 * fract(t / (3 * 86400.0)) + 1.0f * wander(t, 4000, 35));
  gauge(7, lk ? L.disk : 81 - 30 * fract((float) lander_d(t) / 12));
  gauge(8, wl ? L.wt : -58 + 34 * clampf(N.sun, -0.3f, 1) + 3 * wander(t, 1500, 36));
  gauge(9, wl ? L.wwind / 3.6f : 4 + 3 * wander(t, 1100, 37) + 16 * storm_f(t));
  gauge(10, tau(t));
  if (lay == 1) {
    R r = {7, 19, 226, 180};
    px::rect(2, 14, 236, 190, P.panel);
    window(r), frame_window(r);
    txt(5, 208, sky_state(t), storm_f(t) > 0.05f ? P.warn : P.text);
    txt_r(W - 5, 208, F("SOL %d", (int) fmod(floor((t + tz_off - E0) / 86400.0), 10000.0)), P.dim);
    tiny(5, 220, F("SOLAR %.1f KW", shown(0)), P.dim), tiny(70, 220, F("BATT %.0f%%", shown(1)), P.dim);
    tiny(118, 220, F("TAU %.2f", shown(10)), P.dim), tiny_r(W - 5, 220, F("ROVER %s", rv.state == 1 ? "OUT" : (rv.state == 3 ? "RETURNING" : (rv.state == 2 ? "AT SITE" : "IN BAY"))), P.dim);
    if (lg_n) txt(5, 230, hhmm(lg[lg_n - 1].t), P.dim), fit(39, 230, lg[lg_n - 1].s, P.text, W - 5);
    return;
  }
  if (lay == 2) {
    tile(3, 15, 150, 106, "SURVEY TRAVERSE");
    rover_map({6, 25, 144, 93}, rv, true);
    tile(156, 15, 81, 106, "ROVER WREN");
    fit(160, 27, rv.state == 1 ? "OUTBOUND" : (rv.state == 2 ? "SAMPLING" : (rv.state == 3 ? "RETURNING" : "IN BAY")), P.acc, 234);
    field(160, 39, "RANGE KM", F("%.1f", rv.range_km), false, false), field(202, 39, "SAMPLES", F("%d", rv.samples), false, false);
    float back = rv.state == 4 || rv.state == 0 ? 0 : (6.4f - rv.u) * 86400;
    field(160, 59, back > 0 ? "HOME IN" : "NEXT OUT", dur(back > 0 ? back : (rv.state == 4 ? (8.25f - rv.u) : (0.25f - rv.u)) * 86400), false, false);
    float sh = storm_h(t);
    field(160, 79, sh < 42 ? "STORM ENDS" : "NEXT STORM", dur((sh < 42 ? 42 - sh : 216 - sh) * 3600), false, false);
    float ld = lander_d(t);
    field(160, 99, ld < 2 ? "LANDER UP" : "LANDER DUE", dur((ld < 2 ? 2 - ld : 12 - ld) * 86400), false, false);
    tile(3, 124, 234, 114, "OUTPOST LOG");
    draw_log(7, 135, 11, 234, P.text, P.dim, P.acc2);
    return;
  }
  R r = {7, 19, 226, 98};
  px::rect(2, 14, 236, 108, P.panel);
  window(r), frame_window(r);
  // power
  tile(3, 125, 56, 56, "POWER");
  px::text(7, 136, F("%.1f", shown(0)), P.text, 2);
  tiny(7, 153, "KW SOLAR", P.dim);
  tiny(7, 163, "BATT", P.dim), tiny_r(55, 163, F("%.0f%%", shown(1)), P.text);
  bar_h(7, 171, 48, 6, batt / 100, batt < 45 ? P.warn : P.acc, 8);
  (void) sol_kw;
  // habitat air
  tile(62, 125, 56, 56, "HABITAT");
  tiny(66, 136, "PRESS KPA", P.dim), txt(66, 143, F("%.1f", shown(2)), P.text), bar_h(92, 144, 22, 5, (pres - 68) / 4, P.acc);
  tiny(66, 156, "OXYGEN %", P.dim), txt(66, 163, F("%.1f", shown(3)), P.text), bar_h(92, 164, 22, 5, (o2 - 19.5f) / 2.5f, P.acc);
  tiny(66, 174, "SCRUB OK", P.dim), lamp(109, 173, true, P.acc);
  // greenhouse
  tile(121, 125, 56, 56, "GREENHOUSE");
  plants(125, 135, 6, cg, N.lh > 6 && N.lh < 22);
  tiny(125, 164, CROPS[((crop_n % 5) + 5) % 5], P.text);
  tiny(125, 172, F("DAY %d/24", (int) (cg * 24) + 1), P.dim), tiny_r(174, 172, F("%.0f%%", cg * 100), P.acc);
  // rover
  tile(180, 125, 57, 56, "ROVER");
  rover_map({183, 134, 51, 34}, rv, false);
  tiny(183, 172, rv.state == 1 ? "OUT" : (rv.state == 2 ? "SITE" : (rv.state == 3 ? "BACK" : "BAY")), P.acc), tiny_r(234, 172, F("%.1fKM", rv.range_km), P.text);
  // external conditions and services
  tile(3, 184, 234, 22, "");
  px::rect(6, 187, 2, 5, P.panel);
  static const int FX[7] = {7, 40, 77, 113, 146, 180, 209};
  field(FX[0], 187, "EXT *C", F("%.0f", shown(8)), true, wl);
  field(FX[1], 187, "WIND M/S", F("%.1f", shown(9)), false, false), pip(FX[1] + 31, 188, wl, P.acc);
  field(FX[2], 187, "DUST TAU", F("%.2f", shown(10)), false, false);
  field(FX[3], 187, "GEN KW", F("%.1f", shown(4)), true, lk);
  field(FX[4], 187, "THERM C", F("%.0f", shown(5)), false, false), pip(FX[4] + 29, 188, lk && L.temp > 0, P.acc);
  field(FX[5], 187, "WATER", F("%.0f%%", shown(6)), true, lk);
  field(FX[6], 187, "STORE", F("%.0f%%", shown(7)), true, lk);
  draw_log(5, 211, 3, W - 5, P.text, P.dim, P.acc2);
}

// ---- log ---------------------------------------------------------------------------------------------
inline void gather() {
  double t = lg_now;
  for (int k = 0; k < 2; k++) {
    double s0 = (floor((t - E0 + 2.3 * 86400.0) / STORM) - k) * STORM + E0 - 2.3 * 86400.0;
    ev(s0, "DUST RISING IN THE WEST");
    ev(s0 + 4 * 3600, "STORM WATCH - ARRAYS STOWED");
    ev(s0 + 8 * 3600, "STORM OVERHEAD - BATTERY PLAN");
    ev(s0 + 20 * 3600, "LOAD SHED: LAB AND WORKSHOP OFF");
    ev(s0 + 32 * 3600, "STORM EASING - TAU FALLING");
    ev(s0 + 42 * 3600, "SKY CLEAR - PANEL SWEEP DUE");
    ev(s0 + 47 * 3600, "PANELS SWEPT - CHARGING NORMAL");
    double r0 = (floor((t - E0) / ROVER) - k) * ROVER + E0;
    ev(r0 + 0.25 * 86400, "ROVER WREN DEPARTED ON SURVEY");
    for (int s = 1; s <= 3; s++) ev(r0 + (0.25 + 2.75 * s / 4) * 86400, "WREN AT SITE %d - 2 CORES TAKEN", s);
    ev(r0 + 3.0 * 86400, "WREN AT FAR SITE - SAMPLING");
    ev(r0 + 3.6 * 86400, "WREN HOMEBOUND WITH 12 SAMPLES");
    ev(r0 + 6.4 * 86400, "WREN IN BAY - SAMPLES TO LAB");
    ev(r0 + 7.2 * 86400, "WREN CHARGED - WHEELS INSPECTED");
    double l0 = (floor((t - E0 + 5.1 * 86400.0) / LANDER) - k) * LANDER + E0 - 5.1 * 86400.0;
    ev(l0 - 1800, "SUPPLY LANDER ON DESCENT TRACK");
    ev(l0 + 240, "SUPPLY LANDER DOWN - PAD 2");
    ev(l0 + 4 * 3600, "UNLOADING: STORES AND SPARES");
    ev(l0 + 2.0 * 86400, "SUPPLY LANDER LIFTED OFF");
    double c0 = (floor((t - E0) / CROP) - k) * CROP + E0;
    ev(c0, "GREENHOUSE: NEW CROP SOWN");
    ev(c0 + 12 * 86400.0, "GREENHOUSE: CROP AT HALF HEIGHT");
    ev(c0 + CROP - 3600, "GREENHOUSE: HARVEST");
  }
  double midnight = floor((t + tz_off) / 86400.0) * 86400.0 - tz_off;
  for (int d = 0; d < 2; d++) {
    ev(midnight - d * 86400.0 + N.rise * 3600.0, "SUNRISE - ARRAYS TRACKING");
    ev(midnight - d * 86400.0 + N.set * 3600.0, "SUNSET - HEATERS ON");
  }
  static const char *const R[] = {"AIRLOCK CYCLE COMPLETE", "WATER RECLAIM CYCLE", "PRESSURE CHECK OK", "SCRUBBER BED SWAPPED",
                                  "GREENHOUSE MISTED", "WEATHER MAST READ", "COMMS WINDOW CLOSED", "SUIT CHECK LOGGED"};
  double si = floor(t / 3000.0);
  for (int i = 0; i < 20; i++, si -= 1) {
    double ts = (si + 0.15 + 0.7 * hf((uint32_t) (int64_t) si, 5)) * 3000.0;
    if (ts > lg_now) continue;
    if (!log_want(ts)) break;
    ev(ts, "%s", R[h2((uint32_t) (int64_t) si, 6) % 8]);
  }
  log_chat(2, "RELAY DOWNLINK", "RELAY UPLINK");
}

}  // namespace mars
}  // namespace outpost
