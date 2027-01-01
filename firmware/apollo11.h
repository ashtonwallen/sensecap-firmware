// Apollo 11: the whole mission, second by second. The mission clock runs from a start time kept across restarts, so the
// flight goes on while the screen is off, and begins again when it ends. On the clock hang the words (NASA's typed
// transcripts), the photographs, the flight plan and the place of the ship between Earth and Moon.
//
// Everything is in the firmware (apollo11/apollo11.bin, built by companion/tools/apollo11_pack.py); no PC is needed.
// Touch: tap = the next view; swipe = earlier and later photographs; drag = scroll the plan and the log; hold = menu.
//
// Two tasks draw: `player` on core 0 works out each frame and `helper` on core 1 takes half of the pixels. The main loop
// only keeps the choices. See apollo11_core.h for the data and apollo11_draw.h for the drawing.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "apollo11_core.h"
#include "apollo11_draw.h"
#include "esphome/core/preferences.h"
#ifdef ESP_PLATFORM
#include <sys/time.h>
#endif

namespace apollo11 {

// ---- the mission clock and the choices ------------------------------------------------------------------------------
enum View : uint8_t { AUTO, PHOTO, WINDOW, MAP, PLANS, LOG, DESCENDING };
static const char *const VIEW_NAMES[] = {"Automatic", "Photographs", "Window", "Map", "Flight plan", "Transcript"};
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
  want_save = true;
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
  if (t_now >= END || t_now < START) set_time(t_now);
  else if (u && pace != 1) zero = u - (int64_t) (t_now * 1000);
}

// ---- what is being said ------------------------------------------------------------------------------------------------
static constexpr float SPEAKING = 14.5f, LINGER = 9;  // characters a second; seconds the last words stay up
static const int LEFT = 16, RIGHT = 464, WORDS_TOP = 290, WORDS_END = 434, LINE = 30, NAME = 24;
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
static const uint8_t SIDE_INK[] = {CREW, HOUSTON, PRESS, SHIPS};

// ---- small text helpers ---------------------------------------------------------------------------------------------------
inline void stamp(char *out, size_t n, double t, bool seconds = true) {  // 109:24:48, with a minus before liftoff
  const int32_t a = (int32_t) floor(t), s = a < 0 ? -a : a;
  if (seconds) snprintf(out, n, "%s%d:%02d:%02d", a < 0 ? "-" : "", (int) (s / 3600), (int) (s / 60 % 60), (int) (s % 60));
  else snprintf(out, n, "%s%d:%02d", a < 0 ? "-" : "", (int) (s / 3600), (int) (s / 60 % 60));
}
inline void commas(char *out, size_t n, float v, const char *unit) {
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
inline bool filler(const char *s) { return !strncmp(s, "Coasting", 8) || !strcmp(s, "Lunar orbit"); }

// ---- which view -----------------------------------------------------------------------------------------------------------
inline View view = PHOTO;
inline uint32_t hand_until = 0;      // a view or photograph picked by hand stays until then
inline View hand_view = PHOTO;
inline int browse = -1;              // photograph picked by swiping, or -1 for the latest
inline bool menu = false;
inline uint32_t now_ms = 0;
inline float scroll = 0;
inline int photo_on = -1;            // the one in the scene
inline bool fresh = true;            // the view has just been opened: draw all of it
inline Now now;

inline int latest_photo() { return std::max(0, latest(PHOTOS, t_now)); }
inline bool near_earth() { return t_now < TLI_END || t_now >= ENTRY || now.earth_mi < 2500; }
inline bool descending() { return t_now >= DESCENT[0].t - 20 && t_now < DESCENT[count(DESCENT) - 1].t + 25; }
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
  if (descending()) return DESCENDING;
  const double age = t_now - PHOTOS[latest_photo()].t;
  if (t_now < INSERTION || (age >= 0 && age < 75) || (t_now > 394500 && t_now < 403200) || t_now >= SPLASH) return PHOTO;
  const int c = (int) (now_ms / 1000 % 300);  // five minutes: the window, the map, then the last photograph
  if (near_earth()) return c < 240 ? MAP : PHOTO;
  if (c < 180) return round_moon(t_now) && dark_below() ? MAP : WINDOW;
  return c < 250 ? MAP : PHOTO;
}

// ---- scenes ----------------------------------------------------------------------------------------------------------------
static const int SCENE_TOP = 62, MID_Y = 170, MID_R = 96;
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
  photo_on = i;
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
inline void name_at(float x, float y, const char *s, int c, int align = 0) {
  const int w = width(LABEL, s);
  const int a = align == 1 ? w / 2 : align == 2 ? w : 0;
  const int at = std::max(6 + a, std::min(474 - w + a, (int) x));
  for (int i = 0; i < 4; i++) write(LABEL, at + (i == 0) - (i == 1), (int) y + (i == 2) - (i == 3), s, CLEAR, align);  // a dark edge
  write(LABEL, at, (int) y, s, c, align);
}
inline void sky_dot(float x, float y, float r, uint32_t c) {
  dot_at(x, y, r + 1.6f, 0x000000, 0.7f);
  dot_at(x, y, r, c);
}

// Earth and Moon as they stood in the windows, both at the same scale.
inline void draw_window() {
  const V3 to_earth = now.r * -1.0f, to_moon = now.sky.moon - now.r;
  const float ea = asinf(std::min(0.98f, R_EARTH / len(to_earth))), ma = asinf(std::min(0.98f, R_MOON / len(to_moon)));
  const float per = std::min(60.0f, MID_R / (std::max(ea, ma) * DEG)), lens = per * DEG;
  const float er = lens * tanf(ea), mr = lens * tanf(ma), gap = std::min(120.0f, (440 - 2 * er - 2 * mr) / 3);
  const float ex = 240 - (er + mr + gap) / 1 + er, mx = 240 + (er + mr + gap) - mr;
  const Axes ax = earth_axes(now.sky);
  aim(discs[0], false, into(ax, now.r), into(ax, now.sky.sun), lens, ex, MID_Y);
  aim(discs[1], true, into(now.sky.moon_axes, to_moon * -1.0f), into(now.sky.moon_axes, now.sky.sun), lens, mx, MID_Y);
  draw_discs(0, WORDS_TOP);
  char s[40];
  wipe(106, WORDS_TOP);
  const float y = MID_Y + std::max(er, mr) + 6;
  snprintf(s, sizeof(s), "Earth %.1f\xb0", ea * 2 * DEG), name_at(ex, std::min(y, 265.0f), s, GREY, 1);
  snprintf(s, sizeof(s), "Moon %.1f\xb0", ma * 2 * DEG), name_at(mx, std::min(y, 265.0f), s, GREY, 1);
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

// The way there and back, in a frame that turns with the Moon: Earth on the left, Moon on the right, to scale.
struct Spot { int32_t t; float x, y; };
inline Spot *track = nullptr;
inline int ntrack = 0, home_from = 0;
static constexpr float MAP_X = 46, MAP_W = 388, MAP_Y = 178;
inline void on_map(double t, const Sky &s, V3 r, float &x, float &y) {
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
      Spot &p = track[ntrack++];
      p.t = (int32_t) t;
      on_map(t, s, r, p.x, p.y);
      const float speed = len(v), near = std::min(len(r), len(r - s.moon));
      t += std::max(40.0f, std::min(1500.0f, near * 0.08f / std::max(0.5f, speed)));
    }
  };
  leg(TLI, LOI), home_from = ntrack, leg(TEI_END, ENTRY);
}
inline float ship_x, ship_y;
inline void draw_path() {
  clear_scene(0, WORDS_TOP);
  wipe(106, WORDS_TOP);
  const float miles = len(now.sky.moon) / MILE;
  thin(MAP_X, MAP_Y, MAP_X + MAP_W, MAP_Y, 0x566070, 0.45f, 1);
  for (int i = 1; i * 50000 < miles - 15000; i++) {
    const float x = MAP_X + MAP_W * i * 50000 / miles;
    thin(x, MAP_Y - 4, x, MAP_Y + 4, 0x8A94A2, 0.8f, 1);
    if (i % 2) continue;
    char s[24];
    commas(s, sizeof(s), i * 50000, " mi");
    write(SMALL, (int) x, (int) MAP_Y + 8, s, DIM, 1);
  }
  for (int pass = 0; pass < 2; pass++)
    for (int i = 1; i < ntrack; i++) {
      if (i == home_from) continue;
      const bool flown = track[i].t <= t_now, mine = (i < home_from) == (t_now < TEI);
      if (flown != (pass == 1)) continue;
      thin(track[i - 1].x, track[i - 1].y, track[i].x, track[i].y, flown ? 0xFFD891 : 0x7C8AA0, flown ? (mine ? 0.95f : 0.35f) : 0.5f, flown && mine ? 2.0f : 1.2f);
    }
  on_map(t_now, now.sky, now.r, ship_x, ship_y);
  // both bodies at their true size on this scale, lit from where the Sun was
  const V3 ex = unit(now.sky.moon), ez = unit(cross(now.sky.moon, now.sky.moon_v)), ey = cross(ez, ex), sun = now.sky.sun;
  for (int b = 0; b < 2; b++) {
    const float r = std::max(2.2f, (b ? R_MOON : R_EARTH) / len(now.sky.moon) * MAP_W), cx = b ? MAP_X + MAP_W : MAP_X;
    for (int y = (int) (MAP_Y - r - 1); y <= (int) (MAP_Y + r + 1); y++)
      for (int x = (int) (cx - r - 1); x <= (int) (cx + r + 1); x++) {
        const float dx = x + 0.5f - cx, dy = y + 0.5f - MAP_Y, q = sqrtf(dx * dx + dy * dy);
        if (q > r + 0.5f) continue;
        const float z = sqrtf(std::max(0.0f, r * r - q * q)), l = std::max(0.2f, std::min(1.0f, 0.2f + 1.2f * (dx * dot(ex, sun) - dy * dot(ey, sun) + z * dot(ez, sun)) / r));
        const uint32_t c = b ? 0xD8D4CC : 0x6FA8F0;
        blend(x, y, (uint32_t) ((c >> 16) * l) << 16 | (uint32_t) ((c >> 8 & 255) * l) << 8 | (uint32_t) ((c & 255) * l), r - q + 0.5f);
      }
  }
  sky_dot(ship_x, ship_y, 3.6f, 0xFFFFFF);
  name_at(MAP_X, MAP_Y + 30, "Earth", GREY, 1);
  name_at(MAP_X + MAP_W, MAP_Y + 30, "Moon", GREY, 1);
  const bool left = ship_x > 330;
  name_at(ship_x + (left ? -10 : 10), ship_y < MAP_Y + 3 ? ship_y - 30 : ship_y + 8, "Apollo 11", WHITE, left ? 2 : 0);
}

// The globe below, near the Earth: seen from above the ship, with the way it has come.
inline void draw_earth_orbit() {
  const Axes ax = earth_axes(now.sky);
  const V3 at = into(ax, now.r), sub = unit(at);
  const float far_ = R_EARTH * 7;
  discs[1].on = false;
  const V3 from = unit(V3{sub.x, sub.y, sub.z * 0.5f}) * far_;
  aim(discs[0], false, from, into(ax, now.sky.sun), 0, 240, MID_Y + 6);
  discs[0].lens = 102 * sqrtf(far_ * far_ - R_EARTH * R_EARTH) / R_EARTH, discs[0].edge = 102;
  draw_discs(0, WORDS_TOP);
  wipe(106, WORDS_TOP);
  float x0 = 0, y0 = 0, x, y;
  bool was = false;
  const double first = std::max(0.0, std::min(t_now, (double) SPLASH) - 5200);
  for (double t = first; t <= std::min(t_now, (double) SPLASH); t += 40) {
    const Sky s = sky_at(t);
    V3 r, v;
    place(t, s, r, v);
    const bool is = seen(discs[0], into(earth_axes(s), r), x, y);
    if (is && was) thin(x0, y0, x, y, 0xFFD891, 0.25f + 0.7f * (float) ((t - first) / 5200), 1.8f);
    x0 = x, y0 = y, was = is;
  }
  if (seen(discs[0], at, x, y)) {
    if (was) thin(x0, y0, x, y, 0xFFD891, 0.95f, 1.8f);
    sky_dot(x, y, 4, 0xFFFFFF), name_at(x + 10, y - 28, "Apollo 11", WHITE);
  }
}

// The Moon as the Earth saw it, with Columbia going round.
inline void draw_moon_orbit() {
  discs[0].on = false;
  const V3 home = into(now.sky.moon_axes, now.sky.moon * -1.0f);
  aim(discs[1], true, home, into(now.sky.moon_axes, now.sky.sun), 0, 240, MID_Y + 6);
  const float d = discs[1].far_;
  discs[1].lens = 100 * sqrtf(d * d - R_MOON * R_MOON) / R_MOON, discs[1].edge = 100;
  draw_discs(0, WORDS_TOP);
  wipe(106, WORDS_TOP);
  float x0 = 0, y0 = 0, x, y;
  bool was = false;
  for (int i = -60; i <= 60; i++) {
    const Turn a = over_moon(t_now + i * 59.5);
    const bool is = seen(discs[1], ball(a.lat, a.lon) * (R_MOON + a.alt), x, y);
    if (is && was) thin(x0, y0, x, y, i <= 0 ? 0xFFD891 : 0x9AA6B8, i <= 0 ? 0.9f : 0.5f, 1.6f);
    x0 = x, y0 = y, was = is;
  }
  const bool down = on_moon(t_now), two = t_now >= 360720 && t_now < 460980;
  seen(discs[1], ball(0.674f, 23.473f) * R_MOON, x, y);
  sky_dot(x, y, 3.2f, 0x7FE08A);
  name_at(x + 2, y + 8, down ? "Eagle" : "Landing site", GREEN, 1);
  if (seen(discs[1], ball(now.turn.lat, now.turn.lon) * (R_MOON + now.turn.alt), x, y)) {
    sky_dot(x, y, 4, 0xFFFFFF), name_at(x, y - 32, two ? "Columbia" : "Apollo 11", WHITE, 1);
  } else {
    name_at(240, MID_Y + 84, two ? "Columbia is behind the Moon" : "Apollo 11 is behind the Moon", GREY, 1);
  }
}

// Eagle's height on the way down. Each step on the scale is ten times the one below.
inline float descent_y(float feet) { return 272 - 170 * log10f((feet + 12) / 12) / log10f(50012 / 12.0f); }
inline void draw_descent() {
  const int a = DESCENT[0].t - 20, b = DESCENT[count(DESCENT) - 1].t + 25;
  auto px_ = [&](double t) { return 92 + 372 * (float) ((t - a) / (b - a)); };
  clear_scene(0, WORDS_TOP);
  wipe(64, WORDS_TOP);
  for (int y = 273; y < WORDS_TOP; y++)
    for (int x = 0; x < W; x++) scene[y * W + x] = dither(x, y, 78 - (y - 273) * 2, 76 - (y - 273) * 2, 72 - (y - 273) * 2);
  static const int MARKS[] = {100, 1000, 10000, 50000};
  for (int m : MARKS) {
    char s[24];
    commas(s, sizeof(s), m, " ft");
    write(SMALL, 84, (int) descent_y(m) - 11, s, DIM, 2);
    thin(92, descent_y(m), 464, descent_y(m), 0x566070, 0.5f, 1);
  }
  const double end = std::min(t_now, (double) DESCENT[count(DESCENT) - 1].t);
  float x0 = 0, y0 = 0;
  for (double t = DESCENT[0].t; t <= end + 3.99; t += 4) {
    const double u = std::min(t, end);
    const float x = px_(u), y = descent_y(eagle_feet(u));
    if (t > DESCENT[0].t) thin(x0, y0, x, y, 0xFFD891, 0.95f, 2.2f);
    x0 = x, y0 = y;
  }
  if (t_now >= DESCENT[0].t) sky_dot(x0, y0, 4.5f, 0xFFFFFF);
  char s[40];
  if (t_now >= DESCENT[count(DESCENT) - 1].t) {
    write(NUM, 110, 236, "Eagle is on the Moon", GREEN);
  } else {  // the curve leaves this corner empty
    write(LABEL, 110, 186, "Eagle", GREEN);
    commas(s, sizeof(s), eagle_feet(t_now), "");
    const int w = write(BIG, 108, 200, s, WHITE, 0, -1, true);
    write(NUM, 108 + w + 8, 225, "ft", WHITE);
  }
}

// Radio on the map: dots at the speed of light along the line between the Earth and the ship.
inline int spark_y0 = 0, spark_y1 = 0;
inline void radio() {
  touch_rows(spark_y0, spark_y1);
  nsparks = 0, spark_y0 = spark_y1 = 0;
  if (view != MAP || menu || near_earth() || round_moon(t_now) || hidden(t_now)) return;
  const float trip = len(now.r) / 299792.0f, s = now_ms % 100000 * 0.001f, every = 0.6f;
  const bool up = speech.side == 1, talk = speech.side == 0 || up;
  for (int i = 0; i < 20 && nsparks < 24; i++) {
    const float age = fmodf(s, every) + i * every;
    if (age > trip) break;
    const float f = up ? age / trip : 1 - age / trip;
    Spark &p = sparks[nsparks++];
    p = {MAP_X + (ship_x - MAP_X) * f, MAP_Y + (ship_y - MAP_Y) * f, talk ? 7.0f : 4.5f, 255, 196, 102, talk ? 1.0f : 0.5f};
    if (up) p.red = 120, p.green = 190, p.blue = 255;
    if (!talk) p.red = p.green = 190, p.blue = 200;
  }
  const float a = std::min(MAP_Y, ship_y) - 8, b = std::max(MAP_Y, ship_y) + 8;
  spark_y0 = (int) a, spark_y1 = (int) b + 1;
  touch_rows(spark_y0, spark_y1);
}

// ---- lettering on the scene -----------------------------------------------------------------------------------------------
inline char top_was[200], low_was[120];
inline int words_was = -99, page_was = -1, words_top = WORDS_END;
inline char quiet_was[120];

inline void draw_top() {
  char clock[20], date[40], key[200], cap[64] = "", cap2[64] = "";
  stamp(clock, sizeof(clock), t_now);
  const int p = latest(PLAN, t_now);
  const char *what = p < 0 ? "" : PLAN[p].name;
  // Houston's own clock: liftoff was at 8:32 in the morning there, on Wednesday 16 July
  const int32_t local = (int32_t) floor(t_now) + 16 * 86400 + 8 * 3600 + 32 * 60;
  const int h = local / 3600 % 24;
  snprintf(date, sizeof(date), "%d July 1969, %d:%02d %s", (int) (local / 86400), h % 12 ? h % 12 : 12, (int) (local / 60 % 60), h < 12 ? "am" : "pm");
  if (view == PHOTO && photo_on >= 0) {
    const Photo &f = PHOTOS[photo_on];
    char s[20];
    stamp(s, sizeof(s), f.t, abs(f.t) < 3600);
    snprintf(cap, sizeof(cap), "%s", f.caption);
    if (browse >= 0) snprintf(cap2, sizeof(cap2), "%s%s, %d of %d", f.about ? "about " : "", s, photo_on + 1, latest_photo() + 1);
    else snprintf(cap2, sizeof(cap2), "%s%s", f.about ? "about " : "", s);
  }
  snprintf(key, sizeof(key), "%d%s%s%s%s", view, clock, date, cap, cap2);
  if (!fresh && !strcmp(key, top_was)) return;
  strcpy(top_was, key);
  const int end = view == PHOTO ? 106 : SCENE_TOP;
  wipe(0, end);
  write(BIG, LEFT - 2, 0, clock, WHITE, 0, -1, true);
  write(width(LABEL, what) < 236 ? LABEL : SMALL, RIGHT, 9, what, GOLD, 2);
  write(SMALL, RIGHT, 35, date, GREY, 2);
  if (cap[0]) {
    write(LABEL, LEFT, 60, cap, WHITE);
    write(SMALL, LEFT, 84, cap2, WHITE);
  }
}
inline void draw_numbers() {
  char a[24], b[24], c[24], key[120];
  commas(a, sizeof(a), now.earth_mi, " mi"), commas(b, sizeof(b), now.moon_mi, " mi"), commas(c, sizeof(c), now.mph, " mph");
  snprintf(key, sizeof(key), "%s%s%s", a, b, c);
  if (!fresh && !strcmp(key, low_was)) return;
  strcpy(low_was, key);
  wipe(WORDS_END, H);
  ink_rect(LEFT, WORDS_END + 3, RIGHT - LEFT, 1, RULE);
  const char *const name[] = {"Earth", "Moon", "Speed"}, *const value[] = {a, b, c};
  static const int X[] = {16, 180, 338};
  for (int i = 0; i < 3; i++) {
    write(SMALL, X[i], WORDS_END + 2, name[i], DIM);
    write(NUM, X[i], WORDS_END + 18, value[i], WHITE, 0, -1, true);
  }
}
inline void draw_quiet() {
  char left[48] = "", right[40] = "", head[40] = "", key[120];
  if (const Span *s = hidden(t_now)) {
    strcpy(head, no_radio(t_now) ? "No radio" : "Columbia"), strcpy(left, "Behind the Moon"), ahead(right, sizeof(right), s->to - t_now, "back in ");
  } else {
    int p = latest(PLAN, t_now) + 1;
    while (p < count(PLAN) && filler(PLAN[p].name)) p++;
    if (p < count(PLAN)) strcpy(head, "Next"), snprintf(left, sizeof(left), "%s", PLAN[p].name), ahead(right, sizeof(right), PLAN[p].t - t_now, "in ");
  }
  const char *fast = pace > 1 ? "Skipping the silence" : "";
  snprintf(key, sizeof(key), "%s%s%s%s", head, left, right, fast);
  if (!fresh && words_was == -1 && !strcmp(key, quiet_was)) return;
  strcpy(quiet_was, key), words_was = -1;
  wipe(WORDS_TOP, WORDS_END);
  words_top = head[0] ? 386 : WORDS_END;
  write(SMALL, LEFT, 382, head, DIM);
  write(SMALL, RIGHT, 382, fast, GOLD, 2);
  write(BODY, LEFT, 400, left, WHITE);
  write(BODY, RIGHT, 400, right, GREY, 2);
}
inline void draw_words() {
  if (speech.quiet || speech.call < 0) {
    draw_quiet();
    return;
  }
  const Call c = words.get(speech.call);
  static Line lines[130];
  const int n = wrap(BODY, c.text, c.len, RIGHT - LEFT, lines, 130);
  static const int PAGE = 4;
  const int pages = (n + PAGE - 1) / PAGE, page = std::min(pages - 1, (int) (speech.part * n / PAGE));
  if (!fresh && words_was == speech.call && page_was == page) return;
  words_was = speech.call, page_was = page;
  wipe(WORDS_TOP, WORDS_END);
  const int from = page * PAGE, many = std::min(PAGE, n - from);
  int y = WORDS_END - 4 - many * LINE;
  for (int i = 0; i < many; i++)
    write(BODY, LEFT, y + i * LINE, c.text + lines[from + i].from, WHITE, 0, lines[from + i].to - lines[from + i].from);
  y -= NAME;
  write(LABEL, LEFT, y, VOICES[c.voice].name, SIDE_INK[VOICES[c.voice].side]);
  if (speech.before >= 0 && many <= 3 && pages == 1) {  // what it answers, when there is room
    const Call b = words.get(speech.before);
    Line bl[4];
    const int m = wrap(BODY, b.text, b.len, RIGHT - LEFT, bl, 4), top = y - m * LINE - NAME - 2;
    if (top >= WORDS_TOP) {
      for (int i = 0; i < m; i++) write(BODY, LEFT, top + NAME + i * LINE, b.text + bl[i].from, DIM, 0, bl[i].to - bl[i].from);
      write(LABEL, LEFT, top, VOICES[b.voice].name, DIM);
      y = top;
    }
  }
  words_top = y;
}
// How much of the scene shows on each row: less behind the lettering.
inline void set_shade() {
  const bool list = menu || view == PLANS || view == LOG;
  for (int y = 0; y < H; y++) {
    float k = 1;
    if (!list) {
      const float solid = view == PHOTO ? 92 : 30, gone = view == PHOTO ? 150 : 76;  // the caption needs the darker top
      if (y < gone) k = 0.36f + 0.64f * std::max(0.0f, (y - solid) / (gone - solid));
      const float a = words_top - 34;
      if (y > a) k = std::min(k, 1 - 0.76f * std::min(1.0f, (y - a) / 52));
    }
    const uint8_t v = (uint8_t) (128 * k);
    if (v != shade[y]) shade[y] = v, dirty[y] = 1;
  }
}

// ---- lists --------------------------------------------------------------------------------------------------------------------
inline char list_was[40];
inline void draw_plan() {
  static const int ROW = 33, TOP = 68, ROWS = 11;
  const int cur = std::max(0, latest(PLAN, t_now)), n = count(PLAN);
  const int first = std::max(0, std::min(n - ROWS, cur - 2 + (int) lroundf(-scroll / ROW)));
  char key[40], s[24];
  snprintf(key, sizeof(key), "p%d %d %d", first, cur, (int) (t_now / 20));
  if (!fresh && !strcmp(key, list_was)) return;
  strcpy(list_was, key);
  wipe(SCENE_TOP, WORDS_END), clear_scene(SCENE_TOP, WORDS_END);
  for (int i = 0; i < ROWS && first + i < n; i++) {
    const int k = first + i, y = TOP + i * ROW;
    if (k == cur) {
      const double end = k + 1 < n ? PLAN[k + 1].t : END;
      panel(8, y - 1, 464, ROW - 2, INK_RGB[PANEL]);
      panel(8, y - 1, (int) (464 * std::min(1.0, (t_now - PLAN[k].t) / (end - PLAN[k].t))), ROW - 2, INK_RGB[BAR]);
    }
    stamp(s, sizeof(s), PLAN[k].t, false);
    write(LABEL, 84, y + 3, s, k == cur ? GOLD : DIM, 2, -1, true);
    write(BODY, 100, y, PLAN[k].name, k < cur ? DIM : k == cur ? WHITE : GREY);
  }
}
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
  wipe(SCENE_TOP, WORDS_END);
  static Line lines[130];
  for (int y = WORDS_END - 4; i >= 0 && y > SCENE_TOP + NAME; i = seek(i - 1, -1)) {
    const Call c = words.get(i);
    const int n = wrap(BODY, c.text, c.len, RIGHT - LEFT, lines, 130);
    const int room = (y - SCENE_TOP - NAME - 6) / LINE;
    if (n > room && y < WORDS_END - 4) break;
    const int from = std::max(0, n - room);
    y -= (n - from) * LINE;
    for (int k = from; k < n; k++) write(BODY, LEFT, y + (k - from) * LINE, c.text + lines[k].from, WHITE, 0, lines[k].to - lines[k].from);
    y -= NAME;
    write(LABEL, LEFT, y, VOICES[c.voice].name, SIDE_INK[VOICES[c.voice].side]);
    stamp(s, sizeof(s), c.t);
    write(SMALL, RIGHT, y + 3, s, DIM, 2);
    y -= 8;
  }
}

// ---- the menu -----------------------------------------------------------------------------------------------------------------
static const int MENU_Y = 58, CELL_H = 42, SET_Y = 322, SET_H = 50;
inline void draw_menu() {
  wipe(0, H);
  write(NUM, LEFT, 14, "Go to", WHITE);
  write(NUM, RIGHT, 14, "Close", GOLD, 2);
  const int here = latest(MOMENTS, t_now + 1);
  for (int i = 0; i < count(MOMENTS); i++) {
    const int x = i % 2 ? 244 : 8, y = MENU_Y + i / 2 * CELL_H;
    panel(x, y, 228, CELL_H - 4, INK_RGB[i == here ? BAR : PANEL]);
    write(LABEL, x + 12, y + 7, MOMENTS[i].name, WHITE);
  }
  const char *const name[] = {"View", "Silences", "Public Affairs commentary"};
  const char *const value[] = {VIEW_NAMES[view_choice], skip ? "Skip" : "Play in full", no_press ? "Hide" : "Show"};
  for (int i = 0; i < 3; i++) {
    const int y = SET_Y + i * SET_H;
    ink_rect(LEFT, y, RIGHT - LEFT, 1, RULE);
    write(BODY, LEFT, y + 9, name[i], GREY);
    write(BODY, RIGHT, y + 9, value[i], GOLD, 2);
  }
}
inline void menu_tap(int x, int y) {
  if (y >= MENU_Y && y < MENU_Y + (count(MOMENTS) + 1) / 2 * CELL_H) {
    const int i = (y - MENU_Y) / CELL_H * 2 + (x >= 240);
    if (i < count(MOMENTS)) set_time(MOMENTS[i].t), hand_until = now_ms, menu = false;
  } else if (y >= SET_Y) {
    const int i = (y - SET_Y) / SET_H;
    if (i == 0) view_choice = (view_choice + 1) % 6, hand_until = now_ms;
    if (i == 1) skip ^= 1;
    if (i == 2) no_press ^= 1;
    want_save = true;
  } else {
    menu = false;
  }
  fresh = true;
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
  if (menu) {
    if (e == px::TAP) menu_tap(px::event_x, px::event_y);
    return;
  }
  if (e == px::HOLD) {
    menu = fresh = true;
  } else if (e == px::TAP) {
    static const View NEXT[] = {PHOTO, WINDOW, MAP, PLANS, LOG, PHOTO, WINDOW};
    hand_view = NEXT[view];
    if (hand_view == WINDOW && near_earth()) hand_view = MAP;  // too close for a window view
    hand_until = now_ms + 180000, browse = -1, scroll = 0;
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
  run_clock(dt);
  hands();
  now = now_at(t_now);
  listen();
  choose_pace();
  View v = pick_view();
  if (v == WINDOW && near_earth()) v = MAP;
  static bool was_menu = false;
  static int kind_was = -1;
  const int kind = v == MAP || v == WINDOW ? (near_earth() ? 0 : round_moon(t_now) ? 1 : 2) : 3;
  if (v != view || menu != was_menu || kind != kind_was) fresh = true, view = v;
  was_menu = menu, kind_was = kind;
  if (fresh) wipe(0, H), words_was = -99, over_ground = false, drawn_at = -1e9;
  if ((view != PHOTO || menu) && fresh) photo_on = -1, clear_scene(0, H);
  const int steps = pace > 8 ? 3 : 1;
  if (maps_open && round_moon(t_now) && (menu || v != WINDOW)) ground_ready(now, false, steps);  // for when the window comes up
  if (menu) {
    if (fresh) draw_menu();
  } else {
    // the globes take longest to draw, so while silences are skipped they wait: a second from the window, a quarter in orbit
    const bool moved = fabs(t_now - drawn_at) > (view == WINDOW ? std::max(4.0, (double) pace) : kind == 2 ? 4.0 : std::max(2.0, pace * 0.25));
    if (view == PHOTO) show_photo(browse >= 0 ? browse : latest_photo());
    else if (view == PLANS) draw_plan();
    else if (view == LOG) draw_log();
    else if (view == WINDOW && kind == 1) {
      ground_ready(now, true, steps);
      if (fabs(t_now - drawn_at) > 0.2) draw_sky(), drawn_at = t_now;
      over_ground = true;
      touch_rows(ground.shape().top, H);
    } else if (moved || (view == DESCENDING && t_now - drawn_at > 0.25)) {
      drawn_at = t_now;
      if (view == DESCENDING) draw_descent();
      else if (view == WINDOW) draw_window();
      else if (kind == 0) draw_earth_orbit();
      else if (kind == 1) draw_moon_orbit();
      else draw_path();
    }
    draw_top();
    draw_numbers();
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
  show_photo(latest_photo());
  frame_of(esphome::millis());
  maps_begin();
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
    view_choice = v.view % 6, skip = v.skip & 1, no_press = v.quiet_press & 1;
  }
  now_ms = esphome::millis();
  now = now_at(t_now);
#ifdef ESP_PLATFORM
  heap_caps_free(px::buf), heap_caps_free(px::prev);  // rows go straight to the panel
  px::buf = px::prev = nullptr;
  xTaskCreatePinnedToCore(helper_task, "apollo2", 4096, nullptr, 2, &helper, 1);
  xTaskCreatePinnedToCore(player_task, "apollo", 8192, nullptr, 1, &player, 0);
#else
  show_photo(latest_photo());  // the same order as on the board
  frame_of(esphome::millis());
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
