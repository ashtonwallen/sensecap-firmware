// Outpost, location 5: Skerry ice station, high Arctic. Included by outpost.h.
// A frosted four-pane window: blowing snow (the real wind when the PC is connected), a drift that builds against
// the sill over eight hours and is cleared, the weather mast, a hut, a far radio tower with its light. The sky
// follows the season by the real date: polar night with aurora (the real Kp when connected), midnight sun in
// summer, ordinary days in between. The ice core drill gains a metre every 48 minutes to 620 m (about three
// weeks), then the rig moves. The snowcat makes a four day run to the fuel depot and back.
#pragma once

namespace outpost {
namespace arctic {

static const Pal PAL = {px::hex(0x0A0D12), px::hex(0x131A24), px::hex(0x2B3848), px::hex(0x7489A2),
                        px::hex(0xE8F0F8), px::hex(0xE5484D), px::hex(0x6C2428), px::hex(0xFFC857)};
static const double CORE = 22 * 86400.0, CAT = 4 * 86400.0, DRIFT = 8 * 3600.0;
inline uint8_t *frost = nullptr;  // 64 x 64 crystal noise
inline bool prep() {
  if (!frost) frost = (uint8_t *) heap_caps_malloc(64 * 64, MALLOC_CAP_SPIRAM);
  if (!frost) return false;
  for (int y = 0; y < 64; y++)
    for (int x = 0; x < 64; x++) {
      float a = fabsf(sinf((x + y * 0.6f) * TAU / 16 + sinf(y * TAU / 32) * 2)), b = fabsf(sinf((x * 0.5f - y) * TAU / 16 + sinf(x * TAU / 64) * 3));
      float n = 0.45f * (1 - a) + 0.35f * (1 - b) + 0.3f * hf(x + y * 64, 3);
      frost[y * 64 + x] = (uint8_t) clampf(n * 230, 0, 255);
    }
  return true;
}

// ---- the long arcs -----------------------------------------------------------------------------------
struct Core {
  int hole;
  float days, depth, next_min;
  bool moving;
};
inline Core core_at(double t) {
  Core c;
  double x = (t - E0) / CORE, fl = floor(x);
  c.hole = (int) fmod(fl, 1000.0), c.days = (float) (x - fl) * 22;
  float m = c.days * 30;
  c.moving = m >= 620;
  c.depth = c.moving ? 620 : floorf(m);
  c.next_min = c.moving ? (22 - c.days) * 1440 : (1 - (m - floorf(m))) * 48;
  return c;
}
struct Cat {
  int n, state;  // 0 loading, 1 outbound, 2 at depot, 3 returning, 4 garaged
  float d, km;
};
static const char *const CSTATE[] = {"LOADING", "OUTBOUND", "AT DEPOT", "RETURNING", "GARAGED"};
inline Cat cat_at(double t) {
  Cat c;
  double x = (t - E0 + 1.3 * 86400.0) / CAT, fl = floor(x);
  c.n = (int) fmod(fl, 1000.0), c.d = (float) (x - fl) * 4;
  if (c.d < 0.1f) c.state = 0, c.km = 0;
  else if (c.d < 1.5f) c.state = 1, c.km = 86 * (c.d - 0.1f) / 1.4f;
  else if (c.d < 2.2f) c.state = 2, c.km = 86;
  else if (c.d < 3.6f) c.state = 3, c.km = 86 * (3.6f - c.d) / 1.4f;
  else c.state = 4, c.km = 0;
  return c;
}
inline float wind_sim(double t) { return clampf(22 + 16 * wander(t, 7200, 11) + 14 * wander(t, 40000, 12), 3, 70); }
inline float wind_now() { return wx_live() ? L.wwind : wind_sim(N.t); }
inline float kp_sim(double t) { return clampf(2.8f + 2.6f * wander(t, 10800, 13), 0, 8); }
inline float kp_now() { return kp_live() ? L.kp : kp_sim(N.t); }
inline float sky_light(int &season) {
  float noon = cosf((N.lh - 12) * TAU / 24);
  if (N.doy > 295 || N.doy < 50) {
    season = 0;
    return 0.2f * std::max(0.0f, noon) * std::max(0.0f, noon);
  }
  if (N.doy >= 110 && N.doy <= 235) {
    season = 1;
    return 0.78f + 0.22f * noon;
  }
  season = 2;
  return smooth(-0.15f, 0.3f, N.sun);
}
inline float fuel(double t) { return 88 - 52 * fract((t - E0) / (30 * 86400.0)); }
inline const char *compass8(float deg) {
  static const char *const D[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  return D[((int) ((deg + 22.5f) / 45) % 8 + 8) % 8];
}

// ---- the window --------------------------------------------------------------------------------------
inline void window(R r) {
  clip(r);
  double t = N.t;
  int season;
  float lt = sky_light(season), wind = wind_now(), vs = r.h / 100.0f;
  float blow = smooth(8, 55, wind), haze = smooth(30, 65, wind) * 0.75f;
  int hz = r.y + (int) (r.h * 0.60f);
  float noon = std::max(0.0f, cosf((N.lh - 12) * TAU / 24));
  RGB top = mix3({3, 6, 18}, {112, 164, 212}, lt), bot = mix3({9, 16, 34}, {216, 228, 238}, lt);
  if (season == 0) bot = mix3(bot, {70, 50, 64}, noon * noon * 0.7f);                         // noon twilight in the polar night
  if (season == 2) bot = mix3(bot, {236, 150, 96}, (1 - smooth(0.0f, 0.35f, fabsf(N.sun))) * 0.6f);
  RGB snow_c = mix3({20, 28, 46}, {226, 234, 244}, lt), fog = mix3(snow_c, bot, 0.5f);
  top = mix3(top, fog, haze), bot = mix3(bot, fog, haze);
  for (int y = r.y; y < hz; y++) {
    float f = (y - r.y) / (float) (hz - r.y);
    grad_row(r.x, y, r.w, mix3(top, bot, f * f));
  }
  clip({r.x, r.y, r.w, hz - r.y});
  if (lt < 0.3f) {
    float dark = (1 - lt / 0.3f) * (1 - haze);
    for (uint32_t i = 0; i < 54; i++) {
      float m = (0.3f + 0.7f * hf(i, 23)) * dark;
      splat(r.x + hf(i, 21) * r.w, r.y + hf(i, 22) * (hz - r.y - 4), (int) (m * 215), (int) (m * 225), (int) (m * 255));
    }
    // aurora: two slow curtains, as strong as Kp says
    float au = smooth(1.5f, 6.5f, kp_now()) * dark;
    if (au > 0.02f) {
      double ta = fmod(t, 100000.0);
      for (int cur = 0; cur < 2; cur++) {
        float amp = cur ? au * 0.55f : au;
        for (int x = r.x; x < r.x + r.w; x++) {
          float fx = (x - r.x) / vs;
          float in = amp * clampf(0.35f + 0.65f * vnoise(fx * 0.035 + ta * (0.021 + cur * 0.008) + cur * 40, 31 + cur) + 0.25f * vnoise(fx * 0.16 + ta * 0.05, 33 + cur), 0, 1);
          if (in < 0.03f) continue;
          float yb = r.y + (hz - r.y) * (0.52f + cur * 0.18f + 0.13f * sinf(fx * 0.021f + (float) (ta * 0.008) + cur * 2) + 0.05f * sinf(fx * 0.06f - (float) (ta * 0.013)));
          int len = (int) ((20 + 12 * vnoise(fx * 0.09 + ta * 0.03, 35 + cur)) * vs);
          for (int k = -2; k < len; k++) {
            float f = k < 0 ? 0.4f : (1 - k / (float) len), g = in * f * sqrtf(f);
            float mg = in * (k < 0 ? 0 : k / (float) len) * 0.45f;
            cadd(x, (int) yb - k, (int) (30 * g + 80 * mg), (int) (210 * g + 20 * mg), (int) (120 * g + 100 * mg));
          }
        }
      }
    }
  }
  // the sun: circling low all day in summer, an ordinary arc in spring and autumn
  if (season == 1 || (season == 2 && N.sun > -0.1f)) {
    float sx, sy;
    if (season == 1) sx = r.x + r.w * fract((N.lh + 6) / 24.0f), sy = hz - (7 + 9 * noon) * vs;
    else sx = r.x + r.w * (0.1f + 0.8f * clampf((N.lh - N.rise) / (N.set - N.rise), 0, 1)), sy = hz - 2 - N.sun * 22 * vs;
    float v = 1 - haze;
    glow(sx, sy, 22 * vs, (int) (90 * v), (int) (80 * v), (int) (50 * v));
    cdisc((int) sx, (int) sy, (int) (2 * vs), c16(mix3(fog, {255, 250, 232}, v)));
  }
  clip(r);
  // far ridge, then the plain with wind-cut lines
  RGB ridge = mix3(mix3({12, 18, 34}, {176, 192, 212}, lt), fog, haze);
  for (int x = r.x; x < r.x + r.w; x++) {
    float fx = (x - r.x) / vs;
    int h = (int) ((3 + 2.5f * vnoise(fx / 30.0, 41) + 1.5f * vnoise(fx / 9.0, 42) + 4 * smooth(20, 60, fx) * (1 - smooth(70, 120, fx))) * vs);
    crect(x, hz - h, 1, h, c16(ridge));
  }
  for (int y = hz; y < r.y + r.h; y++) {
    float f = (y - hz) / (float) (r.y + r.h - hz);
    grad_row(r.x, y, r.w, mix3(mix3(snow_c, fog, haze * (1 - f)), {snow_c.r * 0.8f, snow_c.g * 0.84f, snow_c.b * 0.9f}, f * 0.35f));
  }
  uint16_t cut = c16({snow_c.r * 0.74f, snow_c.g * 0.79f, snow_c.b * 0.88f});
  for (uint32_t i = 0; i < 22; i++) {
    float f = hf(i, 51);
    int y = hz + 3 + (int) (f * f * (r.h * 0.38f)), x = r.x + (int) (hf(i, 52) * r.w), w = 6 + (int) (f * 26);
    crect_mix(x, y, w, 1, cut, 16), crect_mix(x + 3, y + 1, w - 5, 1, cut, 8);
  }
  uint16_t dark = c16(mix3(mix3({4, 6, 12}, {58, 64, 76}, lt), fog, haze * 0.8f)), steel = c16(mix3(mix3({16, 20, 30}, {120, 128, 140}, lt), fog, haze * 0.5f));
  // radio tower, far right, with its red light breathing slowly
  int tx = r.x + (int) (r.w * 0.80f), th = (int) (26 * vs);
  crect(tx, hz - th, 1, th, dark);
  for (int k = 4; k < th; k += 5) cput(tx - 1, hz - k, dark), cput(tx + 1, hz - k - 2, dark);
  cline_mix(tx, hz - th + 3, tx - (int) (9 * vs), hz, dark, 12), cline_mix(tx, hz - th + 3, tx + (int) (9 * vs), hz, dark, 12);
  float br = 0.5f + 0.5f * sinf(fract(t / 5.0) * TAU);
  br = br * br * (1 - haze * 0.7f);
  glow(tx + 0.5f, hz - th - 0.5f, 4, (int) (230 * br), (int) (40 * br), (int) (36 * br));
  // a hut with a lit window, and the snowcat when it is near home
  int hx = r.x + (int) (r.w * 0.47f), hy = hz + (int) (3 * vs);
  crect(hx, hy - (int) (6 * vs), (int) (14 * vs), (int) (7 * vs), dark), crect(hx - 1, hy - (int) (7 * vs), (int) (14 * vs) + 2, 1, c16(snow_c));
  crect(hx + (int) (3 * vs), hy - (int) (4 * vs), (int) (3 * vs), (int) (2 * vs), px::hex(0xFFD27A));
  glow(hx + 4.5f * vs, hy - 3 * vs, 6 * vs, 40, 28, 8);
  Cat ct = cat_at(t);
  float near = ct.state == 1 ? (ct.d - 0.1f) * 48 : (ct.state == 3 ? (3.6f - ct.d) * 48 : -1);  // half hours from home
  if (near >= 0 && near < 1) {
    float sc = 1 - 0.6f * near;
    int x = hx + (int) ((18 + 60 * near) * vs), y = hy + (int) ((8 - 7 * near) * vs), w = (int) (11 * sc * vs), h = (int) (5 * sc * vs);
    int dir = ct.state == 1 ? 1 : -1;
    crect(x, y - h, w, h, P.acc), crect(x + (dir > 0 ? w / 2 : 0), y - h - h / 2, w / 2, h / 2 + 1, P.acc), crect(x - 1, y, w + 2, std::max(1, h / 3), dark);
    glow(x + (dir > 0 ? w + 4 : -4), y - h / 2, 7 * sc * vs, 90, 80, 50);
  }
  // weather mast, near left: pole, crossarm, vane swung to the wind
  int mx = r.x + (int) (r.w * 0.20f), mb = hz + (int) (24 * vs), mh = (int) (56 * vs);
  crect(mx, mb - mh, 2, mh, steel), crect(mx - (int) (7 * vs), mb - mh + 4, (int) (14 * vs) + 2, 1, steel);
  crect(mx - (int) (7 * vs), mb - mh + 1, 2, 3, steel), crect(mx + (int) (7 * vs), mb - mh + 1, 2, 3, steel);
  float va = ((wx_live() ? L.wdir : 290 + 30 * wander(t, 3000, 14)) + 4 * sinf((float) fmod(t, 600.0) * 0.5f) * blow) * PI / 180;
  int vx = (int) (cosf(va) * 6 * vs), vy = (int) (sinf(va) * 2 * vs);
  cline(mx, mb - mh - 3, mx + vx, mb - mh - 3 + vy, steel), crect(mx + vx - 1, mb - mh - 4 + vy, 2, 3, P.acc);
  crect(mx - 3, mb - 3, 8, 3, c16(snow_c));
  // blowing snow: more and faster with the wind, soft streaks
  int count = 12 + (int) (blow * 100);
  float lum = 0.55f + 0.45f * lt;
  for (uint32_t i = 0; i < (uint32_t) count; i++) {
    float z = 0.3f + 0.7f * hf(i, 61), sp = (2.5f + wind * 0.2f) * (0.5f + z);
    float x = fract(t * sp / (r.w + 30.0) + hf(i, 62)) * (r.w + 30) - 15;
    float y = r.y + hf(i, 63) * r.h + (x * 0.06f + 4 * sinf(x * 0.03f + i)) * (0.4f + blow);
    int m = (int) ((70 + 150 * z) * lum * (0.5f + 0.5f * blow));
    splat(r.x + x, y, m, m, m + m / 8), splat(r.x + x - 1.4f - blow * 2, y - 0.2f, m / 2, m / 2, m / 2), splat(r.x + x - 3 - blow * 4, y - 0.4f, m / 5, m / 5, m / 5);
  }
  if (haze > 0.02f) crect_mix(r.x, r.y, r.w, r.h, c16(fog), (int) (haze * 14));
  // the drift against the sill
  float du = fract((t - E0) / DRIFT), dh = (2 + 15 * du) * vs;
  uint16_t dw = c16(mix3({44, 56, 84}, {244, 248, 252}, 0.25f + 0.75f * lt)), ds = c16(mix3({28, 38, 62}, {196, 208, 226}, 0.25f + 0.75f * lt));
  for (int x = r.x; x < r.x + r.w; x++) {
    float fx = (x - r.x) / (float) r.w;
    int h = (int) (dh * (0.45f + 0.55f * fx * fx + 0.12f * sinf(fx * 9 + 1)));
    crect(x, r.y + r.h - h, 1, h, dw), cput(x, r.y + r.h - h, ds);
  }
  // frost creeping in from the edges of the glass
  float cold = clampf((6 - (wx_live() ? L.wt : -24)) / 26.0f, 0.35f, 1.25f);
  uint16_t fr = c16(mix3({70, 90, 130}, {236, 244, 252}, 0.3f + 0.7f * lt));
  int band = (int) (17 * cold * vs);
  for (int y = r.y; y < r.y + r.h; y++) {
    int dy = std::min(y - r.y, r.y + r.h - 1 - y);
    for (int x = r.x; x < r.x + r.w; x++) {
      int dx = std::min(x - r.x, r.x + r.w - 1 - x), d = std::min(dx, dy);
      if (d >= band) {
        if (dy >= band) x = r.x + r.w - 1 - band;  // skip the clear middle of the row
        continue;
      }
      int corner = std::max(0, band - dx) * std::max(0, band - dy) / std::max(1, band);
      int a = frost[(y & 63) * 64 + (x & 63)] * (band - d + corner) / band - 150;
      if (a > 0) px::buf[y * W + x] = blend(px::buf[y * W + x], fr, std::min(26, a >> 2));
    }
  }
  unclip();
}
inline void frame_window(R r) {
  bezel(r, px::hex(0x4A5A6E), P.panel, 0x0000);
  uint16_t fc = P.panel, hi = px::hex(0x3A4858);
  int mx = r.x + r.w / 2, my = r.y + r.h * 2 / 5;
  px::rect(mx - 1, r.y, 3, r.h, fc), px::vline(mx - 1, r.y, r.h, hi), px::rect(r.x, my - 1, r.w, 3, fc), px::hline(r.x, my - 1, r.w, hi);
  px::rect(r.x, my - 2, r.w / 2 - 2, 1, px::hex(0xC9D6E4)), px::rect(mx + 2, my - 2, r.w / 2 - 6, 1, px::hex(0xC9D6E4));  // snow on the bar
  sheen(r, r.w / 6, 1);
}

// ---- panel -------------------------------------------------------------------------------------------
inline void box(int x, int y, int w, const char *title) {
  px::hline(x, y, w, P.line), px::hline(x, y + 2, w, P.line);
  int tw = tiny_w(title);
  px::rect(x, y, tw + 4, 3, P.bg), tiny(x, y - 1, title, P.dim);
}
inline void header() {
  px::rect(0, 0, 3, 11, P.acc);
  txt(7, 2, "SKERRY ICE STATION", P.text);
  tiny(170, 4, "LINK", P.dim), pip(188, 5, live(), P.acc);
  txt_r(W - 4, 2, F("%02d:%02d", N.hh, N.mm), P.text);
  px::hline(0, 12, W, P.line);
}
// The core as a column: one row of pixels per `step` metres, newest at the bottom, banded like ice.
inline void core_column(int x, int y, int w, int h, float depth, float per_px) {
  px::rect(x - 1, y - 1, w + 2, h + 2, P.line);
  for (int j = 0; j < h; j++) {
    int m = (int) (depth - (h - 1 - j) * per_px);
    if (m < 0) {
      px::rect(x, y + j, w, 1, P.bg);
      continue;
    }
    uint32_t hh = h2((uint32_t) (m / (per_px < 1 ? 1 : (int) per_px)), 71);
    int k = 150 + (int) (hh % 70);
    uint16_t c = px::rgb(k - 30, k - 8, k + 20);
    if (hh % 17 == 0) c = px::hex(0x4A4642);                    // ash layer
    else if (hh % 9 == 0) c = px::rgb(k - 70, k - 40, k);       // clear ice
    px::rect(x, y + j, w, 1, c);
    if (m % 10 == 0 && (per_px >= 1 || j % 2 == 0)) px::rect(x + w + 2, y + j, 3, 1, P.dim);
  }
  px::rect(x, y, 1, h, blend(px::get(x, y), 0xFFFF, 6));
}
inline void cat_map(int x, int y, int w, const Cat &c) {
  px::hline(x, y + 6, w, P.line);
  for (int k = 0; k <= 8; k++) {
    int fx = x + k * (w - 1) / 8;
    px::vline(fx, y + 2, 4, k % 4 == 0 ? P.dim : P.line), px::rect(fx + 1, y + 2, 2, 2, c.km >= k * 86 / 8.0f && c.state ? P.acc2 : P.line);
  }
  tiny(x, y + 9, "STATION", P.dim), tiny_r(x + w, y + 9, "DEPOT 86 KM", P.dim);
  int cx = x + (int) (c.km / 86 * (w - 1));
  px::rect(cx - 2, y + 3, 5, 3, P.acc), px::rect(cx - 2, y + 6, 5, 1, P.text);
}

inline void draw(int lay) {
  P = PAL;
  px::fill(P.bg);
  header();
  bool lk = live(), wl = wx_live(), kl = kp_live();
  double t = N.t;
  Core co = core_at(t);
  Cat ct = cat_at(t);
  float temp = gauge(0, wl ? L.wt : -27 + 5 * wander(t, 9000, 81) - 3 * (1 - N.day));
  float wind = gauge(1, wind_now()), gust = gauge(2, wl ? L.wgust : wind_sim(t) * 1.45f);
  gauge(3, wl ? L.wpres : 998 + 9 * wander(t, 30000, 82));
  float gen = gauge(4, lk ? 6 + L.cpu * 0.34f : 17 + 3 * wander(t, 900, 83));
  gauge(5, lk && L.temp > 0 ? L.temp : 52 + gen * 0.5f);
  float tank = gauge(6, lk ? L.mem : 40 + 55 * (1 - fract(t / 43200.0))), store = gauge(7, lk ? L.disk : fuel(t));
  gauge(8, 19.6f + 0.5f * wander(t, 2400, 84));
  float kp = gauge(9, kp_now());
  float wdir = wl ? L.wdir : 290 + 30 * wander(t, 3000, 14);
  int season;
  float lt = sky_light(season);
  const char *sky = season == 0 ? "POLAR NIGHT" : (season == 1 ? "MIDNIGHT SUN" : (lt > 0.5f ? "DAY" : "NIGHT"));
  if (lay == 1) {
    R r = {8, 20, 224, 176};
    window(r), frame_window(r);
    px::text(4, 204, F("%.0f", shown(0)), P.text, 2), tiny(4 + px::text_width(F("%.0f", shown(0)), 2) + 2, 204, "*C", P.dim);
    pip(4 + px::text_width(F("%.0f", shown(0)), 2) + 13, 205, wl, P.acc);
    txt(56, 204, F("WIND %.0f KM/H %s", shown(1), compass8(wdir)), P.text);
    tiny(56, 214, F("%s  KP %.1f", sky, shown(9)), P.dim), pip(56 + tiny_w(F("%s  KP %.1f", sky, shown(9))) + 3, 215, kl, P.acc);
    tiny_r(W - 4, 214, F("CORE %.0f M", co.depth), P.dim);
    px::hline(4, 224, W - 8, P.line);
    if (lg_n) txt(4, 229, hhmm(lg[lg_n - 1].t), P.dim), fit(38, 229, lg[lg_n - 1].s, P.text, W - 4);
    return;
  }
  if (lay == 2) {
    box(3, 18, 234, F("ICE CORE - HOLE %d", co.hole));
    core_column(8, 26, 16, 96, co.depth, 3);
    px::text(36, 26, F("%.0f", co.depth), P.text, 2), tiny(36 + px::text_width(F("%.0f", co.depth), 2) + 3, 34, "M OF 620", P.dim);
    bar_h(36, 44, 96, 6, co.depth / 620, P.acc, 0);
    tiny(36, 55, co.moving ? "RIG MOVE - NEXT HOLE IN" : "NEXT METRE IN", P.dim), txt(36, 62, dur(co.next_min * 60), P.text);
    tiny(36, 75, "BOTTOM OF HOLE IN", P.dim), txt(36, 82, co.moving ? "DONE" : dur((620 - co.days * 30) * 48 * 60), P.text);
    tiny(36, 95, "DRILL", P.dim), lamp(58, 94, !co.moving, P.acc), tiny(66, 95, co.moving ? "STOWED" : "CUTTING", P.text);
    tiny(36, 104, F("ICE AGE ABOUT %d YR", (int) (co.depth * co.depth * 0.021f + co.depth * 9)), P.dim);
    tiny(36, 113, F("BOREHOLE %.1f*C", -31 + co.depth * 0.012f), P.dim);
    px::vline(140, 24, 100, P.line);
    tiny(146, 26, F("SNOWCAT RUN %d", ct.n), P.dim), txt(146, 34, CSTATE[ct.state], P.acc);
    cat_map(146, 46, 88, ct);
    tiny(146, 66, "ODOMETER", P.dim), txt(146, 73, F("KM %.0f", ct.km), P.text);
    float nx = ct.state == 4 ? 4.1f - ct.d : (ct.state == 0 ? 0.1f - ct.d : 3.6f - ct.d);
    tiny(146, 86, ct.state == 4 || ct.state == 0 ? "NEXT RUN" : "HOME IN", P.dim), txt(146, 93, dur(nx * 86400), P.text);
    tiny(146, 106, sky, P.dim), tiny(146, 114, F("KP %.1f", shown(9)), P.text), pip(146 + 30, 115, kl, P.acc);
    tiny_r(234, 114, kp > 4.5f ? "AURORA ACTIVE" : (kp > 2.5f ? "AURORA LIKELY" : "AURORA QUIET"), P.dim);
    box(3, 130, 234, "RADIO AND STATION LOG");
    draw_log(5, 138, 11, 235, P.text, P.dim, P.acc2);
    return;
  }
  // external conditions, left of the window
  box(3, 18, 74, "EXTERNAL");
  pip(41, 18, wl, P.acc);
  const char *ts = F("%.0f", shown(0));
  px::text(5, 26, ts, P.text, 2), tiny(5 + px::text_width(ts, 2) + 3, 26, "*C", P.dim);
  tiny(5, 45, "WIND KM/H", P.dim);
  txt(5, 52, F("%.0f", shown(1)), P.text), tiny(24, 54, F("G %.0f", shown(2)), P.dim);
  // wind rose
  int rx = 62, ry = 55;
  cring(rx, ry, 9, P.line);
  tiny(rx - 1, ry - 15, "N", P.dim);
  float wa = wdir * PI / 180;
  px::line(rx - (int) (sinf(wa) * 7), ry + (int) (cosf(wa) * 7), rx + (int) (sinf(wa) * 7), ry - (int) (cosf(wa) * 7), P.dim);
  px::rect(rx + (int) (sinf(wa) * 7) - 1, ry - (int) (cosf(wa) * 7) - 1, 3, 3, P.acc);
  tiny(5, 66, "FROM", P.dim), tiny(24, 66, compass8(wdir), P.text);
  tiny(5, 76, "BARO HPA", P.dim), txt(5, 83, F("%.0f", shown(3)), P.text);
  tiny(5, 96, "SKY", P.dim), tiny(5, 103, sky, P.text);
  tiny(5, 112, F("KP %.1f", shown(9)), P.text), pip(33, 113, kl, P.acc);
  (void) temp, (void) wind, (void) gust;
  R r = {86, 20, 146, 98};
  window(r), frame_window(r);
  // ice core
  box(3, 128, 62, "ICE CORE");
  core_column(6, 136, 10, 66, co.depth, 0.5f);
  px::text(24, 136, F("%.0f", co.depth), P.text, 2);
  tiny(24, 153, "M OF 620", P.dim);
  tiny(24, 163, co.moving ? "RIG MOVE" : "NEXT M", P.dim), tiny(24, 170, dur(co.next_min * 60), P.text);
  tiny(24, 180, F("HOLE %d", co.hole), P.dim);
  lamp(24, 190, !co.moving, P.acc), tiny(32, 191, co.moving ? "STOWED" : "CUTTING", P.dim);
  // generator: a needle dial
  box(69, 128, 76, "GENERATOR");
  pip(115, 128, lk, P.acc);
  int gx = 107, gy = 174;
  arc(gx, gy, 31, 2, -90, 90, 1, P.line, P.line);
  arc(gx, gy, 31, 2, 55, 90, 1, P.acc2, P.acc2);
  arc_ticks(gx, gy, 26, -90, 90, 8, 3, P.dim);
  needle(gx, gy, 4, 27, -90 + clampf(gen / 40, 0, 1) * 180, P.acc);
  px::disc(gx, gy, 3, P.line);
  tiny(gx - 34, gy + 3, "0", P.dim), tiny_r(gx + 35, gy + 3, "40", P.dim);
  txt_c(gx, 184, F("%.1f KW", shown(4)), P.text);
  tiny(72, 197, "HEAT LOOP", P.dim), pip(110, 198, lk && L.temp > 0, P.acc), tiny_r(144, 197, F("%.0f*C", shown(5)), P.text);
  // fuel and heat
  box(149, 128, 88, "FUEL AND HEAT");
  bar_v(152, 137, 9, 46, tank / 100, P.acc, 6), bar_v(165, 137, 9, 46, store / 100, store < 45 ? P.warn : P.acc, 6);
  tiny(151, 186, "DAY", P.dim), tiny(164, 186, "BULK", P.dim);
  pip(154, 194, lk, P.acc), pip(167, 194, lk, P.acc);
  tiny(181, 137, "DAY TANK", P.dim), txt(181, 144, F("%.0f%%", shown(6)), P.text);
  tiny(181, 155, "BULK FUEL", P.dim), txt(181, 162, F("%.0f%%", shown(7)), P.text);
  tiny(181, 173, "INDOOR", P.dim), txt(181, 180, F("%.1f*C", shown(8)), P.text);
  tiny(181, 192, F("CAT %s", CSTATE[ct.state]), ct.state == 4 || ct.state == 0 ? P.dim : P.acc);
  if (ct.state >= 1 && ct.state <= 3) tiny(181, 199, F("KM %.0f", ct.km), P.dim);
  px::hline(3, 207, W - 6, P.line);
  draw_log(4, 211, 3, W - 4, P.text, P.dim, P.acc2);
}

// ---- log ---------------------------------------------------------------------------------------------
inline void gather() {
  double t = lg_now;
  Core co = core_at(t);
  for (int k = 0; k < 2; k++) {
    double c0 = (floor((t - E0) / CORE) - k) * CORE + E0;
    ev(c0, "RIG ON NEW HOLE - DRILL CUTTING");
    ev(c0 + 620 * 2880.0, "620 M REACHED - CORE COMPLETE");
    ev(c0 + 620 * 2880.0 + 7200, "RIG MOVE BEGUN");
    double a0 = (floor((t - E0 + 1.3 * 86400.0) / CAT) - k) * CAT + E0 - 1.3 * 86400.0;
    ev(a0, "CAT 2 LOADING FUEL DRUMS");
    ev(a0 + 0.1 * 86400, "CAT 2 DEPARTED FOR DEPOT");
    ev(a0 + 0.8 * 86400, "RADIO: CAT 2 AT KM 43 FLAG");
    ev(a0 + 1.5 * 86400, "RADIO: CAT 2 AT DEPOT");
    ev(a0 + 2.2 * 86400, "CAT 2 HOMEBOUND");
    ev(a0 + 2.9 * 86400, "RADIO: CAT 2 AT KM 43 FLAG");
    ev(a0 + 3.6 * 86400, "CAT 2 GARAGED - TRACKS CHECKED");
    ev((floor((t - E0) / (30 * 86400.0)) - k) * 30 * 86400.0 + E0, "BULK FUEL RESUPPLIED");
  }
  if (!co.moving) {
    double c0 = floor((t - E0) / CORE) * CORE + E0;
    for (int m = (int) co.depth; m > (int) co.depth - 40 && m > 0; m--)
      if (m % 5 == 0) ev(c0 + m * 2880.0, m % 10 == 0 ? "CORE %d M BOXED AND LOGGED" : "CORE AT %d M", m);
  }
  double d0 = floor((t - E0) / DRIFT) * DRIFT + E0;
  for (int k = 0; k < 3; k++) ev(d0 - k * DRIFT, "WINDOW DRIFT CLEARED");
  double c3 = floor((t + tz_off) / 10800.0) * 10800.0 - tz_off;
  for (int k = 0; k < 4; k++) {
    double tc = c3 - k * 10800.0;
    uint32_t h = h2((uint32_t) (int64_t) (tc / 10800.0), 7);
    if (h % 7 == 0) ev(tc, "RADIO: NO REPLY, RETRY IN 10 MIN"), ev(tc + 600, "RADIO: FIELD CAMP ANSWERED");
    else ev(tc, "RADIO: FIELD CAMP %s", h % 3 ? "ALL WELL" : "REPORTS WIND");
  }
  static const char *const R[] = {"GENERATOR 1 HOURS LOGGED", "MAST INSTRUMENTS DE-ICED", "FUEL DIP TAKEN", "MET OBSERVATION SENT",
                                  "HEAT LOOP PRESSURE OK", "SNOW MELTER FILLED", "BEAR WATCH - NOTHING SEEN", "ANTENNA GUYS CHECKED"};
  double si = floor(t / 3400.0);
  for (int i = 0; i < 20; i++, si -= 1) {
    double ts = (si + 0.15 + 0.7 * hf((uint32_t) (int64_t) si, 5)) * 3400.0;
    if (ts > lg_now) continue;
    if (!log_want(ts)) break;
    ev(ts, "%s", R[h2((uint32_t) (int64_t) si, 6) % 8]);
  }
  log_chat(4, "SAT DOWNLINK", "SAT UPLINK");
}

}  // namespace arctic
}  // namespace outpost
