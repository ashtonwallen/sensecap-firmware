// Museum: public-domain paintings from the Met, the Art Institute of Chicago and the Rijksmuseum, one at a time.
// The painting on screen changes at the interval chosen on the settings page (20 minutes unless changed); the
// others stay until they have been on screen that long.
// Touch: swipe left/right for the next picture, tap for the caption card (tap again to close), swipe up for
// the list (tap a row to go there, swipe down to close), hold a finger still for the settings page: how often the
// painting changes (30 S, 1, 5, 20 or 30 MIN, 1, 3 or 12 H, 1 DAY), kept across restarts. Tap one to choose it;
// CLOSE, a swipe down or a tap outside the cells goes back. Everything else is drawn by picture.h; data comes from
// companion/sensecap/museum.py through set_museum. report() adds " i<seconds>" to picture.h's report so the PC
// knows the interval.
#pragma once

#define PIC_CACHE 6
#include "picture.h"

namespace museum {

static const int NIV = 9, IV_DEFAULT = 3;
static const uint32_t IV_SECS[NIV] = {30, 60, 300, 1200, 1800, 3600, 10800, 43200, 86400};
static const char *const IV_NAME[NIV] = {"30 S", "1 MIN", "5 MIN", "20 MIN", "30 MIN", "1 H", "3 H", "12 H", "1 DAY"};
static const uint32_t KEY = 0x3A5E0101u;  // the picture on screen uses the key (picture.h); the interval key + 2

inline int iv = IV_DEFAULT;
inline bool settings = false, set_dirty = false;
inline esphome::ESPPreferenceObject iv_pref;

inline uint32_t interval_s() { return IV_SECS[iv]; }

// The settings page, in the picker's style: a heading, the intervals in two columns from the second row, CLOSE.
inline void cell_of(int k, int &x, int &y) { x = (k % 2) * 240 + 3, y = (1 + k / 2) * 60 + 3; }

inline void draw_settings() {
  uint16_t txt = px::rgb(230, 230, 224), dim = px::rgb(150, 156, 168), faint = px::rgb(110, 116, 128);
  px::rect(0, 0, 480, 480, px::rgb(16, 18, 22));
  px::text(19, 23, "CHANGE INTERVAL", dim, 2);
  for (int k = 0; k < NIV; k++) {
    int x, y;
    cell_of(k, x, y);
    pic::cell_frame(x, y, k == iv);
    px::rect(x + 6, y + 6, 6, 42, k == iv ? txt : faint);
    px::text(x + 22, y + 17, IV_NAME[k], k == iv ? txt : dim, 3);
  }
  pic::cell_frame(3, 7 * 60 + 3, false);
  px::text(19, 7 * 60 + 23, "CLOSE", px::rgb(170, 176, 188), 2);
}

inline void close_settings() {
  settings = false;
  pic::dirty = true;
}

inline void settings_tap(int x, int y) {
  int r = y / 60, c = std::min(1, x / 240), k = (r - 1) * 2 + c;
  if (r >= 1 && r <= 5 && k >= 0 && k < NIV) {
    if (k != iv) {
      iv = k;
      uint8_t v = (uint8_t) iv;
      iv_pref.save(&v);
    }
    set_dirty = true;
    return;
  }
  close_settings();  // CLOSE, the heading or an empty cell
}

inline void init() {
  pic::init("MUSEUM", KEY);
  iv_pref = esphome::global_preferences->make_preference<uint8_t>(KEY + 2, true);
  uint8_t v = IV_DEFAULT;
  if (iv_pref.load(&v) && v < NIV) iv = v;
}

inline void frame() {
  px::Event e = px::poll();
  if (settings) {
    if (e == px::TAP) settings_tap(px::event_x, px::event_y);
    else if (e == px::SWIPE_DOWN || e == px::HOLD) close_settings();
    if (!settings) {
      pic::frame();
      return;
    }
    if (set_dirty) {
      set_dirty = false;
      draw_settings();
      px::present();
    }
    return;
  }
  if (e == px::HOLD) {
    settings = true, set_dirty = false;
    pic::view = 0;
    draw_settings();
    px::present();
    return;
  }
  px::pending = e;  // every other gesture is picture.h's, as before
  pic::frame();
}

inline void update(const std::string &data) { pic::update(data); }

// picture.h's report plus the interval: "cur cN ... i<seconds>".
inline std::string report() { return pic::report() + " i" + std::to_string(interval_s()); }

}  // namespace museum
