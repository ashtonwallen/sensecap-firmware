// Apollo 11: the whole mission, second by second, in the style of the film Apollo 11 (Todd Douglas Miller, 2019): spaced
// capitals and wide square figures on black, and chalk-line animation of the ships. The mission clock runs from a start time kept across restarts, so the
// flight goes on while the screen is off, and begins again when it ends. On the clock hang the words (NASA's typed
// transcripts), the photographs, the flight plan and the place of the ship between Earth and Moon.
//
// Everything is in the firmware (apollo11/apollo11.bin, built by companion/tools/apollo11_pack.py); no PC is needed.
// Touch: tap = the next view; swipe = earlier and later photographs; drag = scroll the plan and the log; hold = menu.
//
// Two tasks draw: `player` on core 0 works out each frame and `helper` on core 1 takes half of the pixels. The main loop
// only keeps the choices. See apollo11_core.h for the data, apollo11_draw.h for the drawing and apollo11_ship.h for the
// ships.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "apollo11_core.h"
#include "apollo11_draw.h"
#include "apollo11_ship.h"
#include "esphome/core/preferences.h"
#ifdef ESP_PLATFORM
#include <sys/time.h>
#endif

namespace apollo11 {

// ---- the mission clock and the choices ------------------------------------------------------------------------------
enum View : uint8_t { AUTO, PHOTO, WINDOW, MAP, PLANS, LOG, SHIP };
static const char *const VIEW_NAMES[] = {"Automatic", "Photographs", "Window", "Map", "Flight plan", "Transcript", "Spacecraft"};
static const View NEXT[] = {PHOTO, SHIP, MAP, PLANS, LOG, PHOTO, WINDOW};  // what a tap goes to from each
static const double LENGTH = END - START;
struct Save {
  uint32_t magic;
  int32_t last;          // mission time when last saved, for a start without network time
  int64_t zero;          // Unix time of mission time 0, in milliseconds; 0 when not known yet
  uint8_t view, skip, quiet_press, spare;
};
static const uint32_t MAGIC = 0xA9011006u;
inline esphome::ESPPreferenceObject pref;
inline double t_now = FIRST;
inline int64_t zero = 0;
inline uint8_t view_choice = AUTO, skip = 0, no_press = 0;
inline volatile bool want_save = false;
inline bool clock_set = false;
inline float pace = 1;
inline uint32_t now_ms = 0;
enum Card : uint8_t { TITLE, DATE };
inline Card card = TITLE;             // a black card, as between the scenes of the film
inline uint32_t card_from = 0, card_until = 0;
inline const char *card_line = "";
inline void show_card(Card c, int ms, const char *line = "") { card = c, card_from = now_ms, card_until = now_ms + ms, card_line = line; }
inline bool carded() { return (int32_t) (card_until - now_ms) > 0; }

#ifndef ESP_PLATFORM
inline int64_t pc_unix = 0;  // the tests set this; the preview leaves it at 0
#endif
inline int64_t unix_ms() {  // 0 until the network has given the time
#ifdef ESP_PLATFORM
  timeval tv;
  gettimeofday(&tv, nullptr);
  return tv.tv_sec > 1700000000 ? (int64_t) tv.tv_sec * 1000 + tv.tv_usec / 1000 : 0;
#else
  return pc_unix ? pc_unix + esphome::millis() : 0;
#endif
}
inline double in_loop(double t) {
  t = fmod(t - START, LENGTH);
  return START + (t < 0 ? t + LENGTH : t);
}
inline void set_time(double t) {
  t_now = in_loop(t);
  const int64_t u = unix_ms();
  zero = u ? u - (int64_t) (t_now * 1000) : 0;
  want_save = true, card_until = now_ms;
}
inline void run_clock(float dt) {
  const int64_t u = unix_ms();
  t_now += dt * pace;
  if (u && !clock_set) {  // the network's time has come: take up the mission where it would be by now
    clock_set = true;
    if (zero) t_now = in_loop((u - zero) / 1000.0);
    else set_time(t_now);
  } else if (u && pace == 1) {
    const double right = in_loop((u - zero) / 1000.0);
    if (fabs(right - t_now) > 0.4 && fabs(right - t_now) < LENGTH / 2) t_now = right;  // millis drifts a little
  }
  if (t_now >= END || t_now < START) set_time(t_now), show_card(TITLE, 5000);
  else if (u && pace != 1) zero = u - (int64_t) (t_now * 1000);
}

// ---- what is being said ------------------------------------------------------------------------------------------------
static constexpr float SPEAKING = 14.5f, LINGER = 9;  // characters a second; seconds the last words stay up
static const int LEFT = 16, RIGHT = 464, HEAD_END = 95, WORDS_TOP = 290, LINE = 31, NAME = 28;
inline bool shown(const Call &c) { return !(no_press && VOICES[c.voice].side == 2); }
inline int seek(int i, int step) {  // from i, the nearest call in that direction that is shown
  while (i >= 0 && i < words.calls && !shown(words.get(i))) i += step;
  return i >= 0 && i < words.calls ? i : -1;
}
struct Speech {
  int call = -1, before = -1, side = -1;  // side: who is speaking right now, -1 nobody
  bool quiet = true;
  float part = 0;        // how far through the words
  double next = 1e9;     // when the next call begins
};
inline Speech speech;
inline void listen() {
  Speech s;
  const int i = words.at(t_now);
  s.call = i < 0 ? -1 : seek(i, -1);
  const int n = seek(i + 1, 1);
  if (n >= 0) s.next = words.get(n).t;
  if (s.call >= 0) {
    const Call c = words.get(s.call);
    const float need = c.len / SPEAKING + 1.2f, has = (float) std::min((double) need, std::max(1.0, s.next - c.t)), at = (float) (t_now - c.t);
    s.part = std::min(0.999f, at / has), s.quiet = at > need + LINGER;
    if (at < has) s.side = VOICES[c.voice].side;
    const int b = seek(s.call - 1, -1);
    if (b >= 0 && c.t - words.get(b).t < 20) s.before = b;
  }
  speech = s;
}
static const uint8_t SIDE_INK[] = {MOON, EARTH, GREY, GREY};

// ---- small text helpers ---------------------------------------------------------------------------------------------------
inline void stamp(char *out, size_t n, double t, bool seconds = true) {  // 109:24:48, with a minus before liftoff
  const int32_t a = (int32_t) floor(t), s = a < 0 ? -a : a;
  if (seconds) snprintf(out, n, "%s%d:%02d:%02d", a < 0 ? "-" : "", (int) (s / 3600), (int) (s / 60 % 60), (int) (s % 60));
  else snprintf(out, n, "%s%d:%02d", a < 0 ? "-" : "", (int) (s / 3600), (int) (s / 60 % 60));
}
inline void commas(char *out, size_t n, float v, const char *unit = "") {
  const int x = (int) lroundf(v);
  if (x >= 1000000) snprintf(out, n, "%d,%03d,%03d%s", x / 1000000, x / 1000 % 1000, x % 1000, unit);
  else if (x >= 1000) snprintf(out, n, "%d,%03d%s", x / 1000, x % 1000, unit);
  else snprintf(out, n, "%d%s", x, unit);
}
inline void ahead(char *out, size_t n, double s, const char *lead) {  // "in 2 h 41 min"
  const int m = (int) (s / 60 + 0.5);
  if (s < 60) snprintf(out, n, "%s%d s", lead, (int) s);
  else if (m < 60) snprintf(out, n, "%s%d min", lead, m);
  else snprintf(out, n, m % 60 ? "%s%d h %d min" : "%s%d h", lead, m / 60, m % 60);
}
// Houston's own calendar and clock: liftoff was at 8:32 in the morning there, on Wednesday 16 July.
inline int32_t houston(double t) { return (int32_t) floor(t) + 16 * 86400 + 8 * 3600 + 32 * 60; }
inline void date_of(char *out, size_t n, double t, bool clock) {
  const int32_t s = houston(t);
  const int h = s / 3600 % 24, k = snprintf(out, n, "July %d, 1969", (int) (s / 86400));
  if (clock) snprintf(out + k, n - k, "   %d:%02d %s", h % 12 ? h % 12 : 12, (int) (s / 60 % 60), h < 12 ? "AM" : "PM");
}
inline bool filler(const char *s) { return !strncmp(s, "Coasting", 8) || !strcmp(s, "Lunar orbit"); }
// Writes with the letters standing on y.
inline int put(Face f, int x, int y, const char *s, int c, int align = 1, int n = -1, bool even = false) {
  return write(f, x, y - type(f).ascent, s, c, align, n, even);
}
inline void upper(char *s) {
  for (; *s; s++)
    if (*s >= 'a' && *s <= 'z') *s -= 32;
}

// ---- which view -----------------------------------------------------------------------------------------------------------
inline View view = PHOTO;
inline uint32_t hand_until = 0;      // a view or photograph picked by hand stays until then
inline View hand_view = PHOTO;
inline int browse = -1;              // photograph picked by swiping, or -1 for the latest
inline bool menu = false;
inline float scroll = 0;
inline int photo_on = -1;            // the one in the scene
inline uint32_t photo_at = 0;        // when it came up
inline bool fresh = true;            // the view has just been opened: draw all of it
inline volatile bool again = false;  // the same, asked for from the main loop
inline Now now;

inline int latest_photo() { return std::max(0, latest(PHOTOS, t_now)); }
inline bool near_earth() { return t_now < TLI_END || t_now >= ENTRY || now.earth_mi < 2500; }
inline bool descending() { return t_now >= DESCENT[0].t - 20 && t_now < TOUCHDOWN + 25; }
inline bool dark_below() {  // nothing to see from the window: no sun on the ground ahead, and no Earth in the sky
  const V3 sun = into(now.sky.moon_axes, now.sky.sun), home = unit(into(now.sky.moon_axes, now.sky.moon * -1.0f));
  const V3 below = ball(0, now.turn.lon - 8);
  return dot(below, sun) < 0.02f && dot(below, home) < 0.1f;
}
inline View pick_view() {
  if (!maps_open) return PHOTO;  // the first picture after a start comes before the maps
  if ((int32_t) (hand_until - now_ms) > 0) return hand_view;
  browse = -1;
  if (view_choice != AUTO) return (View) view_choice;
  if (descending()) return SHIP;
  const double age = t_now - PHOTOS[latest_photo()].t;
  if (age >= 0 && age < 75) return eventful(t_now) && age > 25 ? SHIP : PHOTO;
  if (eventful(t_now)) return SHIP;
  const int c = (int) (now_ms / 1000 % 300);  // five minutes, each view in its turn
  if (t_now < 0 || (t_now > 394500 && t_now < 403200)) return c < 220 ? PHOTO : SHIP;
  if (t_now >= SPLASH) return c < 220 || t_now > 706860 ? PHOTO : SHIP;
  if (near_earth()) return c < 90 ? WINDOW : c < 160 ? SHIP : c < 240 ? MAP : PHOTO;
  if (round_moon(t_now)) return c < 150 ? (dark_below() ? MAP : WINDOW) : c < 205 ? SHIP : c < 255 ? MAP : PHOTO;
  return c < 90 ? WINDOW : c < 170 ? SHIP : c < 250 ? MAP : PHOTO;
}
// The distances and the speed are Columbia's, so they stay away from drawings of Eagle on its own.
inline bool numbered() { return view == WINDOW || view == MAP || (view == SHIP && !(t_now >= DESCENT[0].t - 20 && t_now < DOCKED2)); }
inline int words_end() { return numbered() ? 430 : 470; }

// ---- scenes ----------------------------------------------------------------------------------------------------------------
static const int MID_Y = 186, MID_R = 88;
inline double drawn_at = -1e9;
inline void clear_scene(int y0, int y1) {
  memset(scene + y0 * W, 0, (size_t) (y1 - y0) * W * 2);
  touch_rows(y0, y1);
}
inline void show_photo(int i) {
  static Picture photo;
  if (photo_on == i) return;
  open_jpeg(photo, P_PHOTO + i, W, H, [](int y, const uint8_t *p) {
    uint16_t *o = scene + y * W;
    for (int x = 0; x < W; x++) o[x] = dither(x, y, p[x * 3], p[x * 3 + 1], p[x * 3 + 2]);
  });
  photo_on = i, photo_at = now_ms;
  touch_rows(0, H);
}
// A place in a body's own axes, on the screen. False when the body is in the way.
inline bool seen(const Disc &d, V3 p, float &x, float &y) {
  const V3 q = p + d.ahead * d.far_;
  const float z = dot(q, d.ahead);
  x = d.x + d.lens * dot(q, d.right) / z, y = d.y + d.lens * dot(q, d.down) / z;
  const float ex = x - d.x, ey = y - d.y;
  return z < d.far_ - d.radius * d.radius / d.far_ || ex * ex + ey * ey > d.edge * d.edge;
}
// A name near something, kept on the screen and in the rows for drawings. Lines make way for it.
inline void name_at(float x, float y, const char *s, int c, int align = 1) {
  const int w = width(SMALL, s), a = align == 1 ? w / 2 : align == 2 ? w : 0;
  const int at = std::max(8, std::min(472 - w, (int) x - a)), base = std::max(TOP + 14, std::min(LOW - 4, (int) y));
  ink_rect(at - 4, base - 14, w + 8, 17, CLEAR);
  put(SMALL, at, base, s, c, 0);
}
inline void mark(float x, float y, int c = WHITE, float wide = 9) { stroke(x, y, x, y, CLEAR, wide + 5, 0), stroke(x, y, x, y, c, wide); }

// Earth and Moon as they stood in the windows, both at the same scale.
inline void draw_window() {
  const V3 to_earth = now.r * -1.0f, to_moon = now.sky.moon - now.r;
  const float ea = asinf(std::min(0.98f, R_EARTH / len(to_earth))), ma = asinf(std::min(0.98f, R_MOON / len(to_moon)));
  const float per = std::min(60.0f, MID_R / (std::max(ea, ma) * DEG)), lens = per * DEG;
  const float er = lens * tanf(ea), mr = lens * tanf(ma), gap = std::min(120.0f, (440 - 2 * er - 2 * mr) / 3);
  const float ex = 240 - (er + mr + gap) + er, mx = 240 + (er + mr + gap) - mr;
  const Axes ax = earth_axes(now.sky);
  aim(discs[0], false, into(ax, now.r), into(ax, now.sky.sun), lens, ex, MID_Y);
  aim(discs[1], true, into(now.sky.moon_axes, to_moon * -1.0f), into(now.sky.moon_axes, now.sky.sun), lens, mx, MID_Y);
  draw_discs(0, WORDS_TOP);
  char s[40];
  wipe(HEAD_END, WORDS_TOP);
  const float y = MID_Y + std::max(er, mr) + 22;
  snprintf(s, sizeof(s), "Earth %.1f\xb0", ea * 2 * DEG), name_at(ex, y, s, GREY);
  snprintf(s, sizeof(s), "Moon %.1f\xb0", ma * 2 * DEG), name_at(mx, y, s, GREY);
}

// The sky over the ground: stars where they were, and the Earth when it is up.
inline void draw_sky() {
  const V3 up = unit(now.r - now.sky.moon), v = now.v - now.sky.moon_v, on = unit(v - up * dot(v, up)), side = cross(on, up);
  const float s = sinf(LOOK_DOWN), c = cosf(LOOK_DOWN);
  const int end = std::min(H, ground.shape().top + 62);
  clear_scene(0, end);
  auto put = [&](V3 d, float &x, float &y) {
    const float a = dot(d, on), b = dot(d, up), fwd = a * c - b * s;
    if (fwd < 0.1f) return false;
    x = 240 + LENS * dot(d, side) / fwd, y = 240 - LENS * (a * s + b * c) / fwd;
    return x > -40 && x < W + 40 && y > -40 && y < end + 40;
  };
  const uint8_t *p = part(P_STARS);
  const int n = *(const uint32_t *) p;
  const int16_t *q = (const int16_t *) (p + 4);
  float x, y;
  for (int i = 0; i < n; i++, q += 4)
    if (put({q[0] / 32000.0f, q[1] / 32000.0f, q[2] / 32000.0f}, x, y)) {
      const float m = q[3] / 10.0f;
      dot_at(x, y, std::max(0.6f, 1.9f - m * 0.3f), 0xE8EEFF, std::min(1.0f, 1.25f - m * 0.15f));
    }
  const V3 home = now.r * -1.0f;
  if (put(unit(home), x, y)) {
    const Axes ax = earth_axes(now.sky);
    Disc d;
    aim(d, false, into(ax, now.r), into(ax, now.sky.sun), LENS, x, y);
    // north on the screen is not up here: turn the camera to how Columbia saw it
    const V3 a = unit(home), r = unit(side - a * dot(side, a)), dn = cross(a, r);
    d.right = into(ax, r), d.down = into(ax, dn);
    for (int j = std::max(0, (int) (y - d.edge - 2)); j < std::min(end, (int) (y + d.edge + 3)); j++) disc_row(d, j, scene + j * W);
  }
}

// The globe below, near the Earth: seen from above the ship, with the way it has come.
inline void draw_globe() {
  const Axes ax = earth_axes(now.sky);
  const V3 at = into(ax, now.r), sub = unit(at);
  const float far_ = R_EARTH * 7;
  discs[1].on = false;
  const V3 from = unit(V3{sub.x, sub.y, sub.z * 0.5f}) * far_;
  aim(discs[0], false, from, into(ax, now.sky.sun), 0, 240, 191);
  discs[0].lens = 92 * sqrtf(far_ * far_ - R_EARTH * R_EARTH) / R_EARTH, discs[0].edge = 92;
  draw_discs(0, WORDS_TOP);
  wipe(HEAD_END, WORDS_TOP);
  clip0 = TOP, clip1 = LOW;
  float x, y;
  const double last = std::min(t_now, (double) SPLASH), first = std::max(0.0, last - 5200);
  Dashes d{10, 7, WHITE, 2.4f, 0};
  for (double t = first; t < last + 40; t += 40) {
    const double u = std::min(t, last);
    const Sky s = sky_at(u);
    V3 r, v;
    place(u, s, r, v);
    if (seen(discs[0], into(earth_axes(s), r), x, y)) d.to(x, y);
    else d.begun = false;
  }
  if (seen(discs[0], at, x, y)) mark(x, y), name_at(x, y - 14, "Apollo 11", WHITE);
  clip0 = 0, clip1 = H;
}

// The way there and back, in a frame that turns with the Moon: Earth on the left, Moon on the right. Distances are to scale
// from ring to ring; the two bodies are drawn larger.
struct Spot { int32_t t; float x, y; };
inline Spot *track = nullptr;
inline int ntrack = 0, home_from = 0;
static constexpr float EARTH_X = 62, MOON_X = 428, MAP_Y = 186, EARTH_R = 31, MOON_R = 13, EARTH_RING = 42, MOON_RING = 22;
static constexpr float MAP_X = EARTH_X + EARTH_RING, MAP_W = MOON_X - MOON_RING - MAP_X;
inline void on_map(const Sky &s, V3 r, float &x, float &y) {
  const float d = len(s.moon);
  const V3 ex = s.moon * (1 / d), ez = unit(cross(s.moon, s.moon_v)), ey = cross(ez, ex);
  x = MAP_X + MAP_W * dot(r, ex) / d, y = MAP_Y - MAP_W * dot(r, ey) / d;
}
inline void plot_track() {
  track = (Spot *) slow_alloc(700 * sizeof(Spot));
  auto leg = [](double a, double b) {
    for (double t = a; t < b && ntrack < 700;) {
      const Sky s = sky_at(t);
      V3 r, v;
      place(t, s, r, v);
      const float speed = len(v), near = std::min(len(r), len(r - s.moon));
      if (near > 9000) {
        Spot &p = track[ntrack++];
        p.t = (int32_t) t;
        on_map(s, r, p.x, p.y);
      }
      t += std::max(40.0f, std::min(1500.0f, near * 0.08f / std::max(0.5f, speed)));
    }
  };
  leg(TLI, LOI), home_from = ntrack, leg(TEI_END, ENTRY);
}
inline float ship_x, ship_y;
inline void draw_path() {
  wipe(HEAD_END, WORDS_TOP);
  clip0 = TOP, clip1 = LOW;
  const float miles = len(now.sky.moon) / MILE;
  for (int i = 1; i * 50000 < miles - 15000; i++) {
    const float x = MAP_X + MAP_W * i * 50000 / miles;
    stroke(x, MAP_Y - 4, x, MAP_Y + 4, DIM, 1.4f, 0);
    if (i % 2) continue;
    char s[24];
    commas(s, sizeof(s), i * 50000, " mi");
    put(SMALL, (int) x, 282, s, DIM);
    stroke(x, MAP_Y + 9, x, 262, RULE, 1, 0);
  }
  stroke(MAP_X + 6, MAP_Y, MAP_X + MAP_W - 6, MAP_Y, RULE, 1.2f, 0);
  on_map(now.sky, now.r, ship_x, ship_y);
  const bool out = t_now < TEI;
  for (int pass = 0; pass < 2; pass++) {  // the way still to go in dots, then the way flown
    Dashes d = pass ? Dashes{12, 8, CHALK, 2.8f, 1} : Dashes{1.5f, 7, DIM, 1.8f, 0};
    for (int i = 0; i < ntrack; i++) {
      if (i == home_from) d.begun = false;
      const bool mine = (i < home_from) == out, flown = track[i].t <= t_now;
      if (pass ? flown && mine : !(flown && mine)) d.to(track[i].x, track[i].y);
    }
    if (pass) d.to(ship_x, ship_y);
  }
  const V3 ex = unit(now.sky.moon), ez = unit(cross(now.sky.moon, now.sky.moon_v)), ey = cross(ez, ex), sun = now.sky.sun;
  const V3 lit{dot(ex, sun), dot(ey, sun), dot(ez, sun)};
  for (int b = 0; b < 2; b++) {
    const float x = b ? MOON_X : EARTH_X, r = b ? MOON_RING : EARTH_RING;
    half_lit(x, MAP_Y, b ? MOON_R : EARTH_R, lit, b ? MOON : EARTH);
    Dashes d{5, 5, CHALK, 1.8f, 0.5f};
    for (int a = 0; a <= 360; a += 10) d.to(x + r * cosf(a / DEG), MAP_Y - r * sinf(a / DEG));
    put(SMALL, (int) x, (int) (MAP_Y + r + 20), b ? "Moon" : "Earth", b ? MOON : EARTH);
  }
  // its name goes outside the curve: behind it while it draws away from the straight line, ahead of it after that
  const float side = out ? -1 : 1;
  float nx, ny;
  const Sky soon = sky_at(t_now + 1800);
  V3 r, v;
  place(t_now + 1800, soon, r, v), on_map(soon, r, nx, ny);
  const bool left = ((ny - ship_y) * side > 0) == out;
  if (ship_x < 190) name_at(112, MAP_Y + (out ? -58 : 66), "Apollo 11", WHITE, 0);
  else if (ship_x > 350) name_at(472, MAP_Y + (out ? -58 : 66), "Apollo 11", WHITE, 2);
  else name_at(ship_x + (left ? -10 : 10), ship_y + (out ? -8 : 20), "Apollo 11", WHITE, left ? 2 : 0);
  mark(ship_x, ship_y);
  clip0 = 0, clip1 = H;
}

// An orbit seen from above it, with the height drawn larger than it was. The day side is where the Sun was.
static constexpr float ORB_X = 240, ORB_Y = 192, ORB_R = 60, ORB_UP = 17;
inline void on_orbit(float a, float up, float &x, float &y) {
  x = ORB_X + (ORB_R + up) * cosf(a), y = ORB_Y - (ORB_R + up) * sinf(a);
}
inline void orbit_ring() {
  Dashes d{1.5f, 7, DIM, 1.8f, 0};
  float x, y;
  for (int i = 0; i <= 72; i++) on_orbit(i * 5 / DEG, ORB_UP, x, y), d.to(x, y);
}
inline void orbit_name(float a, const char *s, int c, float r = 32, float lift = 0) {
  float x, y;
  on_orbit(a, r, x, y);
  name_at(x, y + 5 - lift, s, c, cosf(a) > 0.35f ? 0 : cosf(a) < -0.35f ? 2 : 1);
}
inline void draw_earth_orbit() {
  wipe(HEAD_END, WORDS_TOP);
  clip0 = TOP, clip1 = LOW;
  const bool out = t_now < LOI;
  const double ref = out ? TLI - 100 : ENTRY - 300;  // the plane they flew in
  V3 r, v;
  const Sky s0 = sky_at(ref);
  place(ref, s0, r, v);
  const V3 n = unit(cross(r, v)), sun = now.sky.sun, ex = unit(sun - n * dot(sun, n)) * -1.0f, ey = cross(n, ex);
  half_lit(ORB_X, ORB_Y, ORB_R, {dot(sun, ex), dot(sun, ey), dot(sun, n)}, EARTH);
  if (t_now < TLI_END) orbit_ring();
  float x = 0, y = 0, a = 0;
  const auto spot = [&](double t) {
    place(t, sky_at(t), r, v);
    const float km = std::max(0.0f, len(r) - R_EARTH);
    a = atan2f(dot(r, ey), dot(r, ex));
    on_orbit(a, ORB_UP * std::min(1.0f, km / 185) + std::max(0.0f, km - 185) * 0.0045f, x, y);
    return km < 4300;
  };
  Dashes d{10, 7, CHALK, 2.8f, 1};
  const double last = std::min(t_now, (double) SPLASH), first = out ? std::max(0.0, last - 4900) : ENTRY - 1500;
  for (double t = first; t < last + 30; t += 30)
    if (spot(std::min(t, last))) d.to(x, y);
  spot(t_now), mark(x, y);
  orbit_name(a, "Apollo 11", WHITE);
  put(SMALL, 16, 110, "Day", EARTH, 0), put(SMALL, 464, 110, "Night", DIM, 2);
  clip0 = 0, clip1 = H;
}
inline void draw_moon_orbit() {
  wipe(HEAD_END, WORDS_TOP);
  clip0 = TOP, clip1 = LOW;
  // from above the Moon's north pole, with the Earth off to the left
  const V3 sun = into(now.sky.moon_axes, now.sky.sun);
  half_lit(ORB_X, ORB_Y, ORB_R, {-sun.x, -sun.y, sun.z}, MOON);
  orbit_ring();
  for (int i = -1; i <= 1; i += 2) {  // behind these lines the Moon hides the ship from the Earth
    Dashes d{3, 7, DIM, 1.6f, 0};
    d.to(ORB_X, ORB_Y + i * ORB_R), d.to(470, ORB_Y + i * ORB_R);
  }
  put(SMALL, 470, (int) ORB_Y + 5, "No radio", DIM, 2);
  stroke(16, ORB_Y, 40, ORB_Y, EARTH, 2, 0.5f), stroke(16, ORB_Y, 24, ORB_Y - 6, EARTH, 2, 0.5f), stroke(16, ORB_Y, 24, ORB_Y + 6, EARTH, 2, 0.5f);
  put(SMALL, 50, (int) ORB_Y + 5, "Earth", EARTH, 0);
  const auto angle = [](float lon) { return (lon + 180) / DEG; };
  Dashes d{10, 7, CHALK, 2.8f, 1};
  float x, y;
  for (int i = -50; i <= 0; i++) on_orbit(angle(over_moon(t_now + i * 60).lon), ORB_UP, x, y), d.to(x, y);
  mark(x, y);
  const bool down = on_moon(t_now), two = t_now >= UNDOCKED && t_now < DOCKED2;
  const float site = angle(23.473f), here = angle(now.turn.lon);
  float sx, sy;
  on_orbit(site, 0, sx, sy), mark(sx, sy, WHITE, down ? 7 : 5);
  orbit_name(site, down ? "Eagle" : "Landing site", down ? WHITE : GREY);
  orbit_name(here, two ? "Columbia" : "Apollo 11", WHITE, 32, cosf(here - site) > 0.9f ? 20 : 0);
  clip0 = 0, clip1 = H;
}

// The drawings of the ship, twelve a second as in a film drawn on twos, with what its engine is doing.
inline void minutes(char *out, size_t n, const char *lead, double s) { snprintf(out, n, "%s%d:%02d", lead, (int) s / 60, (int) s % 60); }
inline void draw_ship() {
  wipe(HEAD_END, WORDS_TOP);
  const V3 up = unit(now.r), v = now.v - cross({0, 0, (float) EARTH_TURN}, now.r);
  const float tilt = len(v) > 0.01f ? asinf(std::max(-1.0f, std::min(1.0f, dot(unit(v), up)))) * DEG : 90;
  ship_scene(t_now, tilt, dot(up, now.sky.sun) > 0);
  char s[40];
  if (descending()) {
    const float feet = eagle_feet(t_now), rate = (eagle_feet(t_now - 4) - eagle_feet(t_now + 4)) / 8;
    const bool close = t_now >= CLOSE_UP;  // from far off the path runs along the top and down the right: the figures go below
    if (t_now < TOUCHDOWN) {
      commas(s, sizeof(s), feet);
      const int x = close ? 436 : 96 + width(CLOCK, s, -1, true), y = close ? 146 : 224;
      put(CLOCK, x, y, s, WHITE, 2, -1, true), put(SMALL, x + 6, y, "ft", WHITE, 0);
      snprintf(s, sizeof(s), "Down %d ft/s", (int) lroundf(rate));
      if (t_now > DESCENT[0].t + 30 && rate > 0.4f) put(SMALL, close ? 464 : 98, y + 23, s, GREY, close ? 2 : 0);
    }
    if (const char *code = alarm_at(t_now)) snprintf(s, sizeof(s), "Program alarm %s", code), put(SQUARE, 98, 172, s, FIRE, 0);
    return;
  }
  const int row = t_now >= 11 && t_now < INSERTION ? 284 : 112;  // the rocket climbs into the corner above
  if (const Burn *b = burning(t_now)) {
    minutes(s, sizeof(s), b->engine == THRUSTERS ? "Thrusters off in " : "Engine off in ", b->off - t_now + 1);
    put(SMALL, 464, row, s, FIRE, 2);
  } else if (const Burn *n = next_burn(t_now); n && n->on - t_now < 90) {
    minutes(s, sizeof(s), n->engine == THRUSTERS ? "Thrusters on in " : "Engine on in ", n->on - t_now + 1);
    put(SMALL, 464, row, s, GREY, 2);
  } else if (rolling(t_now)) {
    put(SMALL, 464, 112, "Slow roll", DIM, 2);
  }
}

// Radio on the map: dots at the speed of light along the line between the Earth and the ship.
inline int spark_y0 = 0, spark_y1 = 0;
inline void radio() {
  touch_rows(spark_y0, spark_y1);
  nsparks = 0, spark_y0 = spark_y1 = 0;
  if (view != MAP || menu || carded() || near_earth() || round_moon(t_now) || hidden(t_now)) return;
  const float trip = len(now.r) / 299792.0f, s = now_ms % 100000 * 0.001f, every = 0.6f;
  const bool up = speech.side == 1, talk = speech.side == 0 || up;
  for (int i = 0; i < 20 && nsparks < 24; i++) {
    const float age = fmodf(s, every) + i * every;
    if (age > trip) break;
    const float f = up ? age / trip : 1 - age / trip;
    Spark &p = sparks[nsparks++];
    p = {MAP_X + (ship_x - MAP_X) * f, MAP_Y + (ship_y - MAP_Y) * f, talk ? 7.0f : 4.5f, 240, 204, 122, talk ? 1.0f : 0.5f};
    if (up) p.red = 143, p.green = 220, p.blue = 226;
    if (!talk) p.red = p.green = p.blue = 190;
  }
  const float a = std::min(MAP_Y, ship_y) - 8, b = std::max(MAP_Y, ship_y) + 8;
  spark_y0 = (int) a, spark_y1 = (int) b + 1;
  touch_rows(spark_y0, spark_y1);
}

// ---- lettering -----------------------------------------------------------------------------------------------------------------
inline char top_was[200], low_was[120];
inline int words_was = -99, page_was = -1, words_top = 470;
inline char quiet_was[120];

// The mission clock, what is going on (or what the photograph shows), and the date and time in Houston.
inline void draw_top() {
  char clock[20], date[48], key[200], what[64];
  stamp(clock, sizeof(clock), t_now);
  const int p = latest(PLAN, t_now);
  snprintf(what, sizeof(what), "%s", p < 0 ? "" : PLAN[p].name);
  date_of(date, sizeof(date), t_now, true);
  if (view == PHOTO && photo_on >= 0) {
    const Photo &f = PHOTOS[photo_on];
    snprintf(what, sizeof(what), "%s", f.caption);
    if (browse >= 0 || fabs(t_now - f.t) > 1800) {  // an older one: when it was taken
      char s[20];
      stamp(s, sizeof(s), abs(f.t), abs(f.t) < 3600);
      const int k = snprintf(date, sizeof(date), "Taken %s %s%s", f.about ? "about" : "at", s, f.t < 0 ? " before liftoff" : "");
      if (browse >= 0) snprintf(date + k, sizeof(date) - k, "   %d of %d", photo_on + 1, latest_photo() + 1);
    }
  }
  snprintf(key, sizeof(key), "%d%s%s%s", view, clock, date, what);
  if (!fresh && !strcmp(key, top_was)) return;
  strcpy(top_was, key);
  wipe(0, HEAD_END);
  put(CLOCK, 240, 44, clock, WHITE, 1, -1, true);
  put(width(CAPTION, what) < 456 ? CAPTION : SMALL, 240, 69, what, WHITE);
  put(width(SQUARE, date) < 456 ? SQUARE : SMALL, 240, 89, date, GREY);
}
inline void draw_numbers() {
  char v[3][24], key[120];
  commas(v[0], 24, now.earth_mi), commas(v[1], 24, now.moon_mi), commas(v[2], 24, now.mph);
  snprintf(key, sizeof(key), "%s/%s/%s", v[0], v[1], v[2]);
  if (!fresh && !strcmp(key, low_was)) return;
  strcpy(low_was, key);
  wipe(434, H);
  static const char *const NAMES[] = {"From Earth", "From Moon", "Speed"}, *const UNITS[] = {"mi", "mi", "mph"};
  static const int X[] = {86, 240, 394};
  for (int i = 0; i < 3; i++) {
    const int w = width(NUM, v[i], -1, true), u = width(SMALL, UNITS[i]), x = X[i] - (w + 6 + u) / 2;
    put(NUM, x, 455, v[i], WHITE, 0, -1, true), put(SMALL, x + w + 6, 455, UNITS[i], GREY, 0);
    put(SMALL, X[i], 474, NAMES[i], DIM);
  }
}
inline void draw_quiet() {
  char left[48] = "", right[40] = "", key[140];
  const char *head = "";
  if (const Span *s = hidden(t_now)) {
    head = no_radio(t_now) ? "No radio" : "Columbia", strcpy(left, "Behind the Moon"), ahead(right, sizeof(right), s->to - t_now, "back in ");
  } else {
    int p = latest(PLAN, t_now) + 1;
    while (p < count(PLAN) && filler(PLAN[p].name)) p++;
    if (p < count(PLAN)) head = "Next", snprintf(left, sizeof(left), "%s", PLAN[p].name), ahead(right, sizeof(right), PLAN[p].t - t_now, "in ");
  }
  if (pace > 1) head = "Skipping the silence";
  snprintf(key, sizeof(key), "%s%s%s", head, left, right);
  if (!fresh && words_was == -1 && !strcmp(key, quiet_was)) return;
  strcpy(quiet_was, key), words_was = -1;
  const int end = words_end();
  wipe(WORDS_TOP, end + 4);
  const int y = numbered() ? 372 : end - 30;
  words_top = left[0] ? y - 46 : end;
  if (left[0] || pace > 1) put(SMALL, 240, y - 25, head, view == PHOTO ? GREY : DIM);
  put(CAPTION, 240, y, left, WHITE), put(SMALL, 240, y + 23, right, GREY);
}
// Like subtitles: in the middle at the bottom, with the speaker's name over them.
inline void draw_words() {
  if (speech.quiet || speech.call < 0) {
    draw_quiet();
    return;
  }
  const Call c = words.get(speech.call);
  static Line lines[130];
  const int n = wrap(BODY, c.text, c.len, 444, lines, 130);
  static const int PAGE = 4;
  const int pages = (n + PAGE - 1) / PAGE, page = std::min(pages - 1, (int) (speech.part * n / PAGE));
  if (!fresh && words_was == speech.call && page_was == page) return;
  words_was = speech.call, page_was = page;
  const int end = words_end();
  wipe(WORDS_TOP, end + 4);
  const int from = page * PAGE, many = std::min(PAGE, n - from);
  int y = end - 7 - (many - 1) * LINE;
  const auto say = [](const Call &k, const Line *l, int n_, int at, int name, int text) {
    for (int i = 0; i < n_; i++) put(BODY, 240, at + i * LINE, k.text + l[i].from, text, 1, l[i].to - l[i].from);
    put(SMALL, 240, at - NAME, VOICES[k.voice].name, name);
  };
  say(c, lines + from, many, y, SIDE_INK[VOICES[c.voice].side], WHITE);
  if (speech.before >= 0 && pages == 1) {  // what it answers, when there is room
    const Call b = words.get(speech.before);
    Line bl[4];
    const int m = wrap(BODY, b.text, b.len, 444, bl, 4), top = y - NAME - 29 - (m - 1) * LINE;
    const Ink pale = view == PHOTO ? GREY : DIM;
    if (m < 4 && top - NAME - 14 >= WORDS_TOP) say(b, bl, m, top, pale, pale), y = top;
  }
  words_top = y - NAME - 16;
}
// How much of the scene shows on each row: none behind drawings, less behind lettering, and a photograph comes up from black.
inline void set_shade() {
  const bool black = menu || carded() || (view != PHOTO && view != WINDOW);
  const float up = view == PHOTO ? std::min(1.0f, (now_ms - photo_at) / 360.0f) : 1;
  for (int y = 0; y < H; y++) {
    float k = black ? 0 : up;
    if (!black) {
      if (view == PHOTO) k *= 0.42f + 0.58f * std::max(0.0f, std::min(1.0f, (y - 74) / 60.0f));
      const float a = words_top - 22;
      if (y > a) k *= 1 - 0.68f * std::min(1.0f, (y - a) / 46);
    }
    const uint8_t v = (uint8_t) (128 * k);
    if (v != shade[y]) shade[y] = v, dirty[y] = 1;
  }
}

// ---- lists --------------------------------------------------------------------------------------------------------------------
// Typed along a line with marks, like the flight plan they carried. The bar is how far they are into what is going on.
inline char list_was[40];
inline void draw_plan() {
  static const int ROW = 34, FROM = 116, ROWS = 11, BAR_X = 108;
  const int cur = std::max(0, latest(PLAN, t_now)), n = count(PLAN);
  const int first = std::max(0, std::min(n - ROWS, cur - 2 + (int) lroundf(-scroll / ROW)));
  char key[40], s[48];
  snprintf(key, sizeof(key), "p%d %d %d", first, cur, (int) (t_now / 20));
  if (!fresh && !strcmp(key, list_was)) return;
  strcpy(list_was, key);
  wipe(HEAD_END, H);
  clip0 = HEAD_END + 4;
  stroke(BAR_X, 100, BAR_X, 482, GREY, 1.6f, 0);
  for (int i = -1; i < ROWS * 5; i++) {
    const float y = FROM + i * ROW / 5.0f;
    stroke(BAR_X, y, BAR_X + (i % 5 ? 5 : 11), y, GREY, 1.4f, 0);
  }
  for (int i = 0; i < ROWS && first + i < n; i++) {
    const int k = first + i, y = FROM + i * ROW;
    if (k == cur) {
      const double end = k + 1 < n ? PLAN[k + 1].t : END;
      ink_rect(BAR_X - 6, y, 6, std::max(2, (int) (ROW * std::min(1.0, (t_now - PLAN[k].t) / (end - PLAN[k].t)))), MOON);
    }
    stamp(s, sizeof(s), PLAN[k].t, false);
    put(TYPED, 92, y + 6, s, k == cur ? MOON : DIM, 2);
    snprintf(s, sizeof(s), "%s", PLAN[k].name), upper(s);
    put(TYPED, 128, y + 6, s, k < cur ? DIM : k == cur ? WHITE : GREY, 0);
  }
  clip0 = 0;
}
// The transcript as it was typed up: days, hours, minutes and seconds, who, and the words.
inline void draw_log() {
  const int step = (int) lroundf(scroll / 34);
  int i = std::max(0, words.at(t_now));
  for (int k = 0; k < step; k++) {
    const int b = seek(i - 1, -1);
    if (b < 0) break;
    i = b;
  }
  i = std::max(0, seek(i, -1));
  char key[40], s[24];
  snprintf(key, sizeof(key), "l%d", i);
  if (!fresh && !strcmp(key, list_was)) return;
  strcpy(list_was, key);
  wipe(HEAD_END, H);
  static Line lines[130];
  static const int STEP = 22, ROOF = 100;
  for (int y = 472; i >= 0 && y > ROOF + 2 * STEP; i = seek(i - 1, -1)) {
    const Call c = words.get(i);
    const int n = wrap(TYPED, c.text, c.len, 452, lines, 130), room = (y - ROOF) / STEP - 1;
    if (n > room && y < 472) break;
    const int from = std::max(0, n - room);
    for (int k = from; k < n; k++) put(TYPED, 14, y - (n - 1 - k) * STEP, c.text + lines[k].from, WHITE, 0, lines[k].to - lines[k].from);
    y -= (n - from) * STEP;
    const int32_t a = abs(c.t);
    snprintf(s, sizeof(s), "%s%02d %02d %02d %02d", c.t < 0 ? "-" : "", (int) (a / 86400), (int) (a / 3600 % 24), (int) (a / 60 % 60), (int) (a % 60));
    const int w = put(TYPED, 14, y, s, DIM, 0);
    put(TYPED, 14 + w + 18, y, VOICES[c.voice].name, SIDE_INK[VOICES[c.voice].side], 0);
    y -= STEP + 10;
  }
}

// ---- the menu -----------------------------------------------------------------------------------------------------------------
static const int MENU_Y = 58, CELL_H = 42, SET_Y = 322, SET_H = 50;
inline void draw_menu() {
  wipe(0, H);
  put(CAPTION, LEFT, 36, "Go to", WHITE, 0), put(CAPTION, RIGHT, 36, "Close", MOON, 2);
  const int here = latest(MOMENTS, t_now + 1);
  for (int i = 0; i < count(MOMENTS); i++) {
    const int x = i % 2 ? 240 : LEFT, y = MENU_Y + i / 2 * CELL_H;
    ink_rect(x, y, i % 2 ? RIGHT - 240 : 204, 1, RULE);
    put(SMALL, x, y + 27, MOMENTS[i].name, i == here ? MOON : WHITE, 0);
  }
  const char *const name[] = {"View", "Silences", "Public Affairs commentary"};
  const char *const value[] = {VIEW_NAMES[view_choice], skip ? "Skip" : "Play in full", no_press ? "Hide" : "Show"};
  for (int i = 0; i < 3; i++) {
    const int y = SET_Y + i * SET_H;
    ink_rect(LEFT, y, RIGHT - LEFT, 1, GREY);
    put(SMALL, LEFT, y + 31, name[i], GREY, 0), put(SMALL, RIGHT, y + 31, value[i], MOON, 2);
  }
}
inline void menu_tap(int x, int y) {
  if (y >= MENU_Y && y < MENU_Y + (count(MOMENTS) + 1) / 2 * CELL_H) {
    const int i = (y - MENU_Y) / CELL_H * 2 + (x >= 240);
    if (i < count(MOMENTS)) set_time(MOMENTS[i].t), hand_until = now_ms, menu = false, show_card(DATE, 2600, MOMENTS[i].name);
  } else if (y >= SET_Y) {
    const int i = (y - SET_Y) / SET_H;
    if (i == 0) view_choice = view_choice == LOG ? AUTO : NEXT[view_choice], hand_until = now_ms;
    if (i == 1) skip ^= 1;
    if (i == 2) no_press ^= 1;
    want_save = true;
  } else {
    menu = false;
  }
  fresh = true;
}

// ---- the black cards ------------------------------------------------------------------------------------------------------------
inline void draw_card() {
  static uint32_t was = 0;
  const float age = (now_ms - card_from) * 0.001f;
  if (card == TITLE) {
    if (!fresh && age > 1.5f) return;
    wipe(0, H), draw_title(226, std::min(1.0f, age / 0.9f));
    if (age > 0.9f) put(SQUARE, 240, 292, "July 16-24, 1969", WHITE);
    return;
  }
  if (!fresh && was == card_from) return;
  was = card_from;
  char s[40];
  date_of(s, sizeof(s), t_now, false);
  wipe(0, H);
  put(SQUARE, 240, 236, s, WHITE), put(SMALL, 240, 262, card_line, GREY);
}

// ---- one frame ----------------------------------------------------------------------------------------------------------------
inline bool was_pressing = false;
inline int last_touch_y = 0;
inline void hands() {
  const px::Event e = px::poll();
  const bool list = view == PLANS || view == LOG;
  if (px::pressing()) {
    if (was_pressing && list && !menu) {
      scroll = view == LOG ? std::max(0.0f, scroll + (px::touch.y - last_touch_y)) : scroll + (px::touch.y - last_touch_y);
      if (px::touch.y != last_touch_y) hand_until = now_ms + 180000, hand_view = view;
    }
    last_touch_y = px::touch.y;
  }
  was_pressing = px::pressing();
  if (e == px::NONE) return;
  if (carded()) card_until = now_ms, fresh = true;
  if (menu) {
    if (e == px::TAP) menu_tap(px::event_x, px::event_y);
    return;
  }
  if (e == px::HOLD) {
    menu = fresh = true;
  } else if (e == px::TAP) {
    hand_view = NEXT[view], hand_until = now_ms + 180000, browse = -1, scroll = 0;
  } else if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    const int last = latest_photo(), at = view == PHOTO && photo_on >= 0 ? photo_on : last;
    browse = view == PHOTO ? std::max(0, std::min(last, at + (e == px::SWIPE_LEFT ? 1 : -1))) : last;
    hand_view = PHOTO, hand_until = now_ms + 120000;
  }
}
// Runs fast through silences, and is back at the mission's own pace a few seconds before the next words or photograph.
inline void choose_pace() {
  double next = speech.next;
  const int p = latest(PHOTOS, t_now) + 1;
  if (p < count(PHOTOS)) next = std::min(next, (double) PHOTOS[p].t);
  const double room = next - 4 - t_now;
  const float want = skip && speech.quiet && !menu && room > 6 ? (float) std::min(60.0, room) : 1;
  pace += (want - pace) * (want > pace ? 0.04f : 0.5f);
  if (fabsf(want - pace) < 0.3f) pace = want;
}
inline void frame_of(uint32_t ms) {
  const float dt = std::min(1.0f, (ms - now_ms) * 0.001f);
  now_ms = ms;
  const int day = houston(t_now) / 86400;
  run_clock(dt);
  hands();
  now = now_at(t_now);
  listen();
  choose_pace();
  if (houston(t_now) / 86400 == day + 1 && speech.side < 0 && !menu && !carded()) show_card(DATE, 2600);  // midnight in Houston
  const View v = pick_view();
  static bool was_menu = false, was_card = false;
  static int kind_was = -1;
  const int kind = v == MAP || v == WINDOW ? (near_earth() ? 0 : round_moon(t_now) ? 1 : 2) : v == SHIP ? 4 + numbered() : 3;
  if (v != view || menu != was_menu || kind != kind_was || carded() != was_card) fresh = true, view = v;
  if (again) again = false, fresh = true;
  was_menu = menu, kind_was = kind, was_card = carded();
  if (fresh) wipe(0, H), words_was = -99, over_ground = false, drawn_at = -1e9;
  if ((view != PHOTO || menu || carded()) && fresh) photo_on = -1, clear_scene(0, H);
  const int steps = pace > 8 ? 3 : 1;
  if (maps_open && round_moon(t_now) && (menu || v != WINDOW)) ground_ready(now, false, steps);  // for when the window comes up
  if (carded()) {
    draw_card();
  } else if (menu) {
    if (fresh) draw_menu();
  } else {
    // the globes take longest to draw, so while silences are skipped they wait: a second from the window, a quarter in orbit
    const bool moved = fabs(t_now - drawn_at) > (view == WINDOW && kind == 2 ? std::max(4.0, (double) pace) : kind == 2 ? 4.0 : std::max(2.0, pace * 0.25));
    if (view == PHOTO) show_photo(browse >= 0 ? browse : latest_photo());
    else if (view == PLANS) draw_plan();
    else if (view == LOG) draw_log();
    else if (view == SHIP) {
      const uint32_t k = now_ms / 83;
      if (fresh || (k != cel && (lively || pace > 1 || fabs(t_now - drawn_at) >= 0.5))) cel = k, drawn_at = t_now, draw_ship();
    } else if (view == WINDOW && kind == 1) {
      ground_ready(now, true, steps);
      if (fabs(t_now - drawn_at) > 0.2) draw_sky(), drawn_at = t_now;
      over_ground = true;
      touch_rows(ground.shape().top, H);
    } else if (moved) {
      drawn_at = t_now;
      if (view == WINDOW) kind ? draw_window() : draw_globe();
      else if (kind == 0) draw_earth_orbit();
      else if (kind == 1) draw_moon_orbit();
      else draw_path();
    }
    draw_top();
    if (numbered()) draw_numbers();
    if (view != PLANS && view != LOG) draw_words();
  }
  set_shade();
  radio();
  paint();
  fresh = false;
}

// ---- running ------------------------------------------------------------------------------------------------------------------
#ifdef ESP_PLATFORM
inline uint32_t frames = 0, busy_us = 0, worst_us = 0;
inline void player_task(void *) {
  while (now_ms - card_from < 1100) frame_of(esphome::millis()), vTaskDelay(pdMS_TO_TICKS(10));  // the title writes itself
  maps_begin();                                                                                   // and stands while these open
  plot_track();
  ESP_LOGI("apollo11", "maps open %u ms after the start, %u KB PSRAM free", (unsigned) esphome::millis(), (unsigned) (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
  for (;;) {
    const uint32_t a = esphome::micros();
    frame_of(esphome::millis());
    const uint32_t used = esphome::micros() - a;
    frames++, busy_us += used, worst_us = std::max(worst_us, used);
    vTaskDelay(pdMS_TO_TICKS(used < 32000 ? std::max<uint32_t>(2, 33 - used / 1000) : 2));
  }
}
#endif
inline void init() {
  words.begin(), flight.begin();
  draw_begin();
  pref = esphome::global_preferences->make_preference<Save>(MAGIC);
  Save v{};
  if (pref.load(&v) && v.magic == MAGIC) {
    t_now = in_loop(v.last), zero = v.zero;
    view_choice = v.view % 7, skip = v.skip & 1, no_press = v.quiet_press & 1;
  }
  now_ms = esphome::millis();
  show_card(TITLE, 2800);
  now = now_at(t_now);
#ifdef ESP_PLATFORM
  heap_caps_free(px::buf), heap_caps_free(px::prev);  // rows go straight to the panel
  px::buf = px::prev = nullptr;
  xTaskCreatePinnedToCore(helper_task, "apollo2", 4096, nullptr, 2, &helper, 1);
  xTaskCreatePinnedToCore(player_task, "apollo", 8192, nullptr, 1, &player, 0);
#else
  frame_of(esphome::millis());  // the same order as on the board
  maps_begin();
  plot_track();
#endif
}
// From the main loop: keeps the choices, and says how it is running.
inline void frame() {
#ifndef ESP_PLATFORM
  frame_of(esphome::millis());
#endif
  static uint32_t saved = 0, said = 0;
  const uint32_t ms = esphome::millis();
  // skipping silences moves the start of the mission: keep it after five minutes' worth, or an hour's while it is under way
  static int64_t kept = zero;
  const int64_t moved = zero > kept ? zero - kept : kept - zero;
  if (want_save || ms - saved > 600000 || moved > (pace == 1 ? 300000 : 3600000)) {
    want_save = false, saved = ms, kept = zero;
    const Save v{MAGIC, (int32_t) t_now, zero, view_choice, skip, no_press, 0};
    pref.save(&v);
  }
#ifdef ESP_PLATFORM
  if (ms - said > 20000) {
    const float s = (ms - said) * 0.001f;
    const uint32_t n = std::max<uint32_t>(1, frames);
    char at[20];
    stamp(at, sizeof(at), t_now);
    ESP_LOGI("apollo11", "%.1f fps, %u ms a frame, longest %u ms, view %d at %s, %u KB internal free (least %u), %u KB PSRAM free%s", frames / s,
             (unsigned) (busy_us / n / 1000), (unsigned) (worst_us / 1000), view, at, (unsigned) (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned) (heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024), (unsigned) (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             words.broken ? ", a block of words did not open" : "");
    said = ms, frames = busy_us = worst_us = 0;
  }
#endif
}

#ifndef ESP_PLATFORM
// For the preview tool and the tests: "T <seconds>" goes to a moment, "V <n>" opens a view, "S <0|1>" skips silences.
inline void update(const std::string &m) {
  const double x = atof(m.c_str() + 1);
  if (m[0] == 'T') set_time(x), hand_until = 0, fresh = true;
  if (m[0] == 'V') hand_view = (View) (int) x, hand_until = x ? now_ms + 3600000 : 0, scroll = 0;
  if (m[0] == 'S') skip = x > 0;
}
inline std::string report() {
  char s[400];
  char at[20];
  stamp(at, sizeof(at), t_now);
  snprintf(s, sizeof(s), "t=%.2f at=%s view=%d photo=%d menu=%d pace=%.0f call=%d quiet=%d earth=%.0f moon=%.0f mph=%.0f choice=%d skip=%d press=%d broken=%d browse=%d radio=%d",
           t_now, at, view, photo_on, menu, pace, speech.call, speech.quiet, now.earth_mi, now.moon_mi, now.mph, view_choice, skip, !no_press, words.broken, browse, !no_radio(t_now));
  return s;
}
#endif

}  // namespace apollo11
#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
