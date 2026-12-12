// Street Walk: Mapillary street-level image sequences played as a slow walk, ride or drive, one still frame every
// four seconds (cuts only), with a small route map in the picture's top right corner (drawn by the PC) and a band
// below the picture: the road (large), the town and the date the frame was taken, then the contributor's
// Mapillary name and MAPILLARY CC BY-SA.
// Places: RANDOM and eighteen fixed ones (PLACES below, in the same order as PLACES in
// companion/sensecap/streetwalk.py). The place is kept across restarts and reported to the PC, which finds the
// sequences, picks the frames and paces them.
// Touch: tap to skip a stretch ahead, swipe left for the next sequence, right for the one before, hold a finger
// still for the place page (tap a place; CLOSE, a swipe down or another hold goes back).
// Pictures arrive through picture.h's protocol (6 slots used as a ring, 480 x 384 at the top); the PC adds
// "go<TAB>slot" to show one. report() adds " p<place> t<taps> f<next swipes> b<back swipes>" (counts mod 256) to
// picture.h's report. Data comes from companion/sensecap/streetwalk.py through set_streetwalk.
#pragma once

#define PIC_CACHE 4     // the frame on screen, the next one, one arriving and a spare (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 6   // the ring of slots the PC fills in turn
#include "picture.h"

namespace streetwalk {

static const int NPLACE = 19, RANDOM = 0;
static const char *const PLACES[NPLACE] = {
    "RANDOM",           "MAINE COAST",       "ACADIA LOOP ROAD", "PORTLAND OLD PORT", "MOOSEHEAD LAKE",
    "BOSTON",           "MANHATTAN",         "ROUTE 66",         "BIG SUR",           "BLUE RIDGE PARKWAY",
    "ICELAND RING ROAD", "SCOTTISH HIGHLANDS", "SWISS ALPS PASS", "AMSTERDAM CANALS",  "PARIS",
    "TOKYO",            "KYOTO",             "NORWAY FJORDS",    "NZ SOUTH ISLAND"};
// Stripe colours: RANDOM, Maine, the rest of North America, Europe, Japan, New Zealand.
static const uint32_t PLACE_COLOUR[NPLACE] = {
    0xFFB547, 0x3FB5A8, 0x3FB5A8, 0x3FB5A8, 0x3FB5A8, 0x5B8DEF, 0x5B8DEF, 0x5B8DEF, 0x5B8DEF, 0x5B8DEF,
    0x7BC96F, 0x7BC96F, 0x7BC96F, 0x7BC96F, 0x7BC96F, 0xE0607E, 0xE0607E, 0x7BC96F, 0xA98BE0};

static const int PIC_H = 384, BAND_Y = 384, ROW_H = 48;
static const uint32_t KEY = 0x5717A1C0u, SWITCH_MS = 90000;

inline int place = RANDOM;
inline bool menu = false, dirty = true, switching = false;
inline uint32_t switch_at = 0;
inline uint8_t taps = 0, nexts = 0, backs = 0;
inline esphome::ESPPreferenceObject place_pref;

// ---- drawing -----------------------------------------------------------------------------------------
// The card line of kind 'C' (the contributor's name) of the slot on screen, or "".
inline const char *contributor(const pic::Slot &s) {
  for (int i = 0; i < s.nl; i++)
    if (s.kind[i] == 'C') return s.line[i];
  return "";
}

inline void draw_band() {
  using namespace pic;
  px::rect(0, BAND_Y, 480, 480 - BAND_Y, C_STRIP);
  px::hline(0, BAND_Y, 480, C_RULE);
  bool known = slots && cur < count && slots[cur].known && !switching;
  if (!known) {
    text_fit(14, BAND_Y + 12, PLACES[place], C_TXT, 3, 452);
    return;
  }
  const Slot &s = slots[cur];
  text_fit(14, BAND_Y + 12, s.name[0] ? s.name : PLACES[place], C_TXT, 3, 452);
  char d[24] = "";
  if (s.taken) date_str(s.taken, d, sizeof d);
  int dw = d[0] ? px::text_width(d, 2) : 0;
  if (d[0]) px::text(466 - dw, BAND_Y + 44, d, C_DIM, 2);
  text_fit(14, BAND_Y + 44, s.place, C_DIM, 2, 452 - dw - 16);
  static const char *const LIC = "MAPILLARY CC BY-SA";
  int lw = px::text_width(LIC, 2);
  px::text(466 - lw, BAND_Y + 70, LIC, C_FAINT, 2);
  text_fit(14, BAND_Y + 70, contributor(s), C_DIM, 2, 452 - lw - 16);
}

inline void draw_waiting(const char *top) {
  using namespace pic;
  px::rect(0, 0, 480, BAND_Y, C_BG);
  px::text_center(240, PIC_H / 2 - 10, top, C_FAINT, 3);  // the band below names the place
}

inline void cell_of(int k, int &x, int &y) { x = (k % 2) * 240 + 3, y = (k / 2) * ROW_H + 3; }

inline void draw_menu() {
  uint16_t txt = px::rgb(230, 230, 224), dim = px::rgb(150, 156, 168), on = px::rgb(235, 235, 225);
  px::rect(0, 0, 480, 480, px::rgb(16, 18, 22));
  for (int k = 0; k <= NPLACE; k++) {
    int x, y;
    cell_of(k, x, y);
    bool sel = k == place;
    px::rect(x, y, 234, ROW_H - 6, sel ? px::rgb(62, 68, 80) : px::rgb(32, 35, 41));
    if (sel) {
      px::rect(x, y, 234, 3, on), px::rect(x, y + ROW_H - 9, 234, 3, on);
      px::rect(x, y, 3, ROW_H - 6, on), px::rect(x + 231, y, 3, ROW_H - 6, on);
    }
    if (k == NPLACE) {
      px::text(x + 16, y + 14, "CLOSE", px::rgb(170, 176, 188), 2);
      continue;
    }
    px::rect(x + 6, y + 6, 4, ROW_H - 18, px::hex(PLACE_COLOUR[k]));
    pic::text_fit(x + 16, y + 14, PLACES[k], sel ? txt : dim, 2, 214);  // 18 characters
  }
}

inline void compose() {
  if (menu) {
    draw_menu();
    return;
  }
  int e = switching ? -1 : pic::entry_for(pic::cur);
  if (!pic::pc_seen) draw_waiting("WAITING FOR PC");
  else if (e >= 0 && pic::cache[e].data) {
    pic::draw_picture(e);
    pic::cache[e].used = ++pic::use_tick;
  } else {
    draw_waiting("LOADING");
  }
  draw_band();
}

// ---- touch -------------------------------------------------------------------------------------------
inline void set_switching() {
  switching = true, switch_at = esphome::millis(), dirty = true;
}

inline void menu_tap(int x, int y) {
  int k = std::min(NPLACE, (y / ROW_H) * 2 + std::min(1, x / 240));
  menu = false, dirty = true;
  if (k >= NPLACE || k == place) return;  // CLOSE, or the place already playing
  place = k;
  uint8_t v = (uint8_t) place;
  place_pref.save(&v);
  set_switching();
}

inline void touch(px::Event e) {
  if (menu) {
    if (e == px::TAP) menu_tap(px::event_x, px::event_y);
    else if (e == px::SWIPE_DOWN || e == px::HOLD) menu = false, dirty = true;
    return;
  }
  switch (e) {
    case px::TAP: taps++; break;
    case px::SWIPE_LEFT: nexts++, set_switching(); break;
    case px::SWIPE_RIGHT: backs++, set_switching(); break;
    case px::HOLD: menu = true, dirty = true; break;
    default: break;
  }
}

// ---- lifecycle ---------------------------------------------------------------------------------------
inline void init() {
  pic::init("STREET WALK", 0);  // no key: the PC moves the ring every few seconds, nothing to remember there
  place_pref = esphome::global_preferences->make_preference<uint8_t>(KEY, true);
  uint8_t v = RANDOM;
  if (place_pref.load(&v) && v < NPLACE) place = v;
  dirty = true;
}

inline void frame() {
  touch(px::poll());
  if (switching && esphome::millis() - switch_at > SWITCH_MS) switching = false, dirty = true;
  if (pic::dirty) pic::dirty = false, dirty = true;  // a picture finished, a caption or the count changed
  if (!dirty) return;
  dirty = false;
  compose();
  px::present();
}

// The PC's lines go to picture.h; "go<TAB>slot" shows that slot.
inline void update(const std::string &data) {
  pic::update(data);
  if (data.size() > 2 && data[0] == 'p' && data[1] == '\t') return;  // a picture chunk
  size_t s = 0;
  while (s < data.size()) {
    size_t e = data.find('\n', s);
    if (e == std::string::npos) e = data.size();
    if (e - s > 3 && data.compare(s, 3, "go\t") == 0) {
      int slot = atoi(data.c_str() + s + 3);
      if (slot >= 0 && slot < pic::count) pic::cur = slot, switching = false, dirty = true;
    }
    s = e + 1;
  }
}

// picture.h's report plus the place and the touch counters: "cur cN slot:id ... pP tT fF bB".
inline std::string report() {
  char b[32];
  snprintf(b, sizeof b, " p%d t%d f%d b%d", place, taps, nexts, backs);
  return pic::report() + b;
}

}  // namespace streetwalk
