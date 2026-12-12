// Field Guide: research-grade iNaturalist observations photographed this week in one place, with the species, the
// place the observer gave, the date observed and the observer's credit. 22 places, from Portland, Maine to the whole
// world; inside a place, groups by kind: ALL, BIRDS, PLANTS, FUNGI, INSECTS, MAMMALS, HERPS and SEA LIFE. When a kind
// has too few this week the PC widens it to the past month (then the past year) and the card says so.
// Touch: swipe left/right for the next photo in the group, tap for the caption card (tap again to close), hold a
// finger still for the PLACE page (tap a place to go there; KINDS opens the groups page; swipe sideways for the
// second page; CLOSE, a swipe down or another hold goes back), swipe up for the current group's photos (GROUPS at
// the bottom left of that page lists the kinds, with SHUFFLE). The photo on screen moves on to the next one in its
// group every 10 minutes. The place is kept across restarts.
// Everything but the PLACE page is drawn by picture.h; data comes from companion/sensecap/fieldguide.py through
// set_fieldguide. The PC tags each slot's m line with "P<place>" in its place field (not shown with style D); this
// file hides the slots of other places from picture.h (their known flag), parks the photos held for other places
// (their cache entry's slot + PARK, so picture.h doesn't draw them; they come back without a resend when that place
// is chosen again) and hides the kinds that have nothing to show, so a place change never mixes old and new photos.
// report() is picture.h's with parked photos under their own slot (so the PC doesn't send them again) and
// " p<place>" so the PC knows which place to send.
#pragma once

#define PIC_CACHE 4      // the photo on screen, its two neighbours, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 72   // captions for up to 72 photos (68 used; about 61 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE      // SHUFFLE on the groups page: a random photo every 60, 30 or 15 s
#define PIC_UNIT "PHOTO"
#include "picture.h"

namespace fieldguide {

// The same list and order as PLACES in companion/sensecap/fieldguide.py (tests/test_fieldguide.py checks).
static const int NPLACE = 22, PER_PAGE = 12;
static const char *const PLACE_NAME[NPLACE] = {
    "PORTLAND",     "MAINE",       "ACADIA",      "MOOSEHEAD LAKE", "BOSTON",        "NEW YORK CITY",
    "CAPE COD",     "GREAT SMOKIES", "YELLOWSTONE", "EVERGLADES",   "HAWAII",        "COSTA RICA",
    "GALAPAGOS",    "AMAZON",      "BORNEO",      "MADAGASCAR",     "SOUTH AFRICA",  "QUEENSLAND",
    "NEW ZEALAND",  "UNITED KINGDOM", "JAPAN",    "WHOLE WORLD"};
static const char *const PLACE_REGION[NPLACE] = {
    "CASCO BAY, MAINE", "WHOLE STATE",   "MT DESERT ISLAND", "MAINE NORTH WOODS", "SUFFOLK COUNTY",
    "FIVE BOROUGHS",    "BARNSTABLE COUNTY", "NATIONAL PARK", "NATIONAL PARK",   "NATIONAL PARK",
    "ALL ISLANDS",      "WHOLE COUNTRY", "ECUADOR",          "ECUADOR + PERU",    "WHOLE ISLAND",
    "WHOLE ISLAND",     "WHOLE COUNTRY", "BARRIER REEF",     "WHOLE COUNTRY",     "WHOLE COUNTRY",
    "WHOLE COUNTRY",    "EVERYWHERE"};
// Stripe colours: Maine green, the rest of the US blue, the tropics amber, the far south and Asia rose.
static const uint32_t PLACE_COLOUR[NPLACE] = {
    0x7CB860, 0x7CB860, 0x7CB860, 0x7CB860, 0x6FA8DC, 0x6FA8DC, 0x6FA8DC, 0x6FA8DC, 0x6FA8DC, 0x6FA8DC, 0x6FA8DC,
    0xE0A848, 0xE0A848, 0xE0A848, 0xE0A848, 0xE0A848, 0xD08090, 0xD08090, 0xD08090, 0xA898D8, 0xA898D8, 0xE8E0C8};

static const uint32_t KEY = 0xF1E1D601u;  // picture.h keeps the photo on screen at KEY, shuffle at KEY + 1
static const uint32_t ADVANCE_S = 10 * 60;

inline int sel = 0;                       // the place on screen
inline bool menu = false, menu_dirty = false;
inline int menu_page = 0;
inline esphome::ESPPreferenceObject place_pref;
inline bool had[PIC_MAXSLOT];             // a caption has arrived for the slot (for some place)
inline pic::Group kinds[PIC_MAXGROUP];    // every group the PC sent; picture.h gets the ones with photos
inline int nkinds = 0;
inline int last_cur = -1;
inline uint32_t since = 0;
static const int PARK = 1000;             // a parked cache entry's slot is its own slot + PARK
inline int ent_slot[PIC_CACHE], ent_place[PIC_CACHE];
inline uint32_t ent_id[PIC_CACHE];

inline int pages() { return (NPLACE + PER_PAGE - 1) / PER_PAGE; }

// "P07" -> 7; -1 when the slot carries no tag.
inline int tag_of(const pic::Slot &s) {
  return (s.place[0] == 'P' && s.place[1] >= '0' && s.place[1] <= '9') ? atoi(s.place + 1) : -1;
}

// picture.h sees only the selected place's slots (known) and the kinds that have at least one of them (all kinds
// while nothing has arrived yet, so the groups page shows LOADING).
inline void sync() {
  if (!pic::slots) return;
  bool changed = false;
  for (int i = 0; i < PIC_MAXSLOT; i++) {
    pic::Slot &s = pic::slots[i];
    if (s.known) had[i] = true;
    bool vis = had[i] && i < pic::count && tag_of(s) == sel;
    if (vis != s.known) s.known = vis, changed = true;
  }
  int n = 0;
  for (int g = 0; g < nkinds; g++) {
    bool any = false;
    for (int i = kinds[g].first; i < kinds[g].first + kinds[g].count && i < PIC_MAXSLOT; i++)
      if (pic::slots[i].known) { any = true; break; }
    if (any) pic::groups[n++] = kinds[g];
  }
  if (n == 0) {
    for (int g = 0; g < nkinds; g++) pic::groups[g] = kinds[g];
    n = nkinds;
  }
  if (n != pic::ngroups) changed = true;
  pic::ngroups = n;
  // Photos: the place a finished photo belongs to is its slot's place when it arrived (the PC sends a slot's
  // caption before its photo). Only the selected place's photos stay where picture.h finds them.
  for (int e = 0; e < PIC_CACHE; e++) {
    pic::Entry &en = pic::cache[e];
    if (en.slot < 0 || !en.done) continue;
    int real = en.slot >= PARK ? en.slot - PARK : en.slot;
    if (real >= PIC_MAXSLOT) { en.slot = -1, en.done = false, en.total = 0; continue; }
    if (en.id != ent_id[e] || real != ent_slot[e]) {
      ent_id[e] = en.id, ent_slot[e] = real, ent_place[e] = tag_of(pic::slots[real]);
    }
    int want = (ent_place[e] == sel && pic::slots[real].known) ? real : real + PARK;
    if (want != en.slot) {
      en.slot = want;
      if (real == pic::cur) changed = true;
    }
  }
  // Two photos for one slot (an old one brought back): keep the newer one, park the other.
  for (int e = 0; e < PIC_CACHE; e++)
    for (int f = 0; f < PIC_CACHE; f++)
      if (e != f && pic::cache[e].done && pic::cache[f].done && pic::cache[e].slot >= 0 &&
          pic::cache[e].slot < PARK && pic::cache[e].slot == pic::cache[f].slot && pic::cache[e].used < pic::cache[f].used)
        pic::cache[e].slot += PARK;
  snprintf(pic::title, sizeof pic::title, "%s", PLACE_NAME[sel]);
  if (changed) pic::dirty = true;
}

// ---- the PLACE page, in the picker's style ------------------------------------------------------------------------
inline void cell_of(int k, int &x, int &y) { x = (k % 2) * 240 + 3, y = (1 + k / 2) * 60 + 3; }

inline void draw_menu() {
  uint16_t txt = px::rgb(230, 230, 224), dim = px::rgb(150, 156, 168), btn = px::rgb(170, 176, 188);
  px::rect(0, 0, 480, 480, px::rgb(16, 18, 22));
  px::text(19, 23, "PLACE", dim, 2);
  pic::cell_frame(243, 3, false);
  px::text(259, 23, "KINDS", btn, 2);
  for (int k = 0; k < PER_PAGE; k++) {
    int p = menu_page * PER_PAGE + k;
    if (p >= NPLACE) break;
    int x, y;
    cell_of(k, x, y);
    pic::cell_frame(x, y, p == sel);
    px::rect(x + 6, y + 6, 6, 42, px::hex(PLACE_COLOUR[p]));
    pic::text_fit(x + 20, y + 10, PLACE_NAME[p], txt, 2, 204);
    pic::text_fit(x + 20, y + 32, PLACE_REGION[p], dim, 2, 204);
  }
  pic::cell_frame(3, 7 * 60 + 3, false);
  px::text(19, 7 * 60 + 23, "CLOSE", btn, 2);
  if (pages() > 1) {
    char b[12];
    snprintf(b, sizeof b, "PAGE %d", (menu_page + 1) % pages() + 1);
    pic::cell_frame(243, 7 * 60 + 3, false);
    px::text(259, 7 * 60 + 23, b, btn, 2);
  }
}

inline void open_menu() {
  menu = true, menu_page = sel / PER_PAGE;
  pic::view = 0;
  draw_menu();
  px::present();
}

inline void close_menu() {
  menu = false;
  pic::dirty = true;
}

inline void choose_place(int p) {
  close_menu();
  if (p == sel) return;
  sel = p;
  uint8_t v = (uint8_t) sel;
  place_pref.save(&v);
  if (pic::shuffle) pic::shuffle_set(false);
  sync();
  pic::go(0);  // the first photo of ALL (LOADING until the PC sends it)
}

inline void menu_tap(int x, int y) {
  int r = y / 60, c = std::min(1, x / 240);
  if (r == 0) {
    if (c == 1) {  // KINDS: picture.h's groups page
      menu = false;
      pic::picker_open(0);
    }
    return;
  }
  if (r >= 7) {
    if (c == 1 && pages() > 1) menu_page = (menu_page + 1) % pages(), menu_dirty = true;
    else close_menu();
    return;
  }
  int p = menu_page * PER_PAGE + (r - 1) * 2 + c;
  if (p < NPLACE) choose_place(p);
}

// ---- moving on by itself ---------------------------------------------------------------------------------------------
// The next photo in the group after ADVANCE_S, once it has arrived (or a minute later without it). Not while
// shuffling (that has its own pace) or while the card or picker is open.
inline void advance() {
  uint32_t now = esphome::millis();
  if (pic::cur != last_cur || pic::view != 0 || pic::shuffle || !pic::pc_seen) {
    last_cur = pic::cur, since = now;
    return;
  }
  uint32_t t = now - since, ms = ADVANCE_S * 1000u;
  if (t < ms) return;
  int j = pic::step_from(pic::cur, 1);
  if (j == pic::cur) { since = now; return; }
  if (pic::entry_for(j) >= 0 || t >= ms + 60000u) pic::go(j);
}

// ---- lifecycle ---------------------------------------------------------------------------------------------------------
inline void init() {
  for (int e = 0; e < PIC_CACHE; e++) ent_slot[e] = -1, ent_place[e] = -1, ent_id[e] = 0;
  pic::init("FIELD GUIDE", KEY);
  place_pref = esphome::global_preferences->make_preference<uint8_t>(KEY + 2, true);
  uint8_t v = 0;
  if (place_pref.load(&v) && v < NPLACE) sel = v;
  snprintf(pic::title, sizeof pic::title, "%s", PLACE_NAME[sel]);
}

inline void update(const std::string &data) {
  // picture.h writes "g" lines by index: give it the PC's whole list back first, keep what it makes of it.
  if (nkinds) {
    for (int g = 0; g < nkinds; g++) pic::groups[g] = kinds[g];
    pic::ngroups = nkinds;
  }
  pic::update(data);
  nkinds = pic::ngroups;
  for (int g = 0; g < nkinds; g++) kinds[g] = pic::groups[g];
  sync();
}

inline void frame() {
  px::Event e = px::poll();
  if (menu) {
    if (e == px::TAP) menu_tap(px::event_x, px::event_y);
    else if (e == px::SWIPE_LEFT) menu_page = (menu_page + 1) % pages(), menu_dirty = true;
    else if (e == px::SWIPE_RIGHT) menu_page = (menu_page + pages() - 1) % pages(), menu_dirty = true;
    else if (e == px::SWIPE_DOWN || e == px::HOLD) close_menu();
    if (!menu) {
      pic::frame();
      return;
    }
    if (menu_dirty) {
      menu_dirty = false;
      draw_menu();
      px::present();
    }
    return;
  }
  if (e == px::HOLD) {
    open_menu();
    return;
  }
  px::pending = e;  // every other gesture is picture.h's
  pic::frame();
  advance();
}

// picture.h's report, with parked photos under their own slot, plus the place: "cur cN [nNEXT] slot:id ... p<place>".
// One photo per slot: the one shown, else the newest parked one.
inline std::string report() {
  char b[220];
  int n = snprintf(b, sizeof b, "%d c%d", pic::cur, PIC_CACHE);
  if (pic::shuffle && pic::sh_next >= 0) n += snprintf(b + n, sizeof b - n, " n%d", pic::sh_next);
  for (int e = 0; e < PIC_CACHE && n < (int) sizeof b - 24; e++) {
    const pic::Entry &en = pic::cache[e];
    if (en.slot < 0 || !en.done) continue;
    int real = en.slot >= PARK ? en.slot - PARK : en.slot;
    bool best = true;
    for (int f = 0; f < PIC_CACHE; f++) {
      const pic::Entry &o = pic::cache[f];
      if (f == e || o.slot < 0 || !o.done || (o.slot >= PARK ? o.slot - PARK : o.slot) != real) continue;
      bool o_shown = o.slot < PARK, e_shown = en.slot < PARK;
      if (o_shown != e_shown ? o_shown : (o.used > en.used || (o.used == en.used && f < e))) best = false;
    }
    if (best) n += snprintf(b + n, sizeof b - n, " %d:%08x", real, (unsigned) en.id);
  }
  snprintf(b + n, sizeof b - n, " p%d", sel);
  return std::string(b);
}

}  // namespace fieldguide
