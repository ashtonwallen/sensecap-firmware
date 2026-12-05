// Shared by the picture firmwares (deepsky.h, opencams.h, newspapers.h, museum.h): one picture
// at a time, nearly full screen, received from the PC in chunks and presented once.
//
// Layout: the picture area is 480 x 448 at the top, a 32 px label strip below it (name on the left, date or
// image age on the right). Tap for the caption card (anchored above the strip, the picture stays visible
// over it); swipe left/right for the next or previous picture; swipe up for the list of pictures (tap a
// row to go there, swipe down to close).
//
// Groups (optional, "g" lines; firmwares whose PC side sends none behave as above): swipes step through the
// group on screen only, and the list is replaced by a picker like Diorama's. Hold a finger still for 0.7 s
// for the groups page; swipe up for the current group's pictures. Two columns of 60 px cells, seven rows a
// page, a colour stripe per group, the current one outlined; the bottom row is CLOSE (or GROUPS) and PAGE n.
// Tap a group to open it, a picture to go there; swipe sideways for pages, down to close. Drawn once.
//
// Shuffle (optional, #define PIC_SHUFFLE before including): a SHUFFLE cell after the groups; each tap steps
// OFF, 60 S, 30 S, 15 S (the picker stays open to show it). While on, a random picture comes up at that pace (not stale ones while others
// are fresh, none twice until all have been shown). The next one is chosen ahead and reported to the PC, so
// it is usually loaded before the switch. Swipe left for the next one now, right for the previous one;
// tapping a picture in the picker turns it off. Paused while the card or picker is open. Kept across restarts.
//
// The PC (companion/sensecap/picrelay.py) does all the image work: crop, fit, linear-light resize, dither
// to RGB565. The device only copies rows. Lines arriving through the set_<name> action, tab separated:
//   clock  unix                                   the PC's clock (used until SNTP has the time)
//   n      count  title                           how many pictures, and the firmware's title
//   m      slot  name  place  taken_unix  stale_after_s  style   (style D = date on the strip, A = age,
//                                                                 P = the place text, e.g. a date before 1970)
//   cb     slot                                   caption card for slot follows (clears the old one)
//   c      slot  kind  text                       kind T title, S sub line, B body, C credit, A age line
//   g      index  first_slot  count  rrggbb  name     a group of consecutive slots (optional)
//   p      slot  id_hex  x  y  w  h  offset  total      then '\n' and the payload: one picture chunk
// A chunk message carries only that header line and the payload. Payload: the picture's RGB565 words
// (little-endian, row-major, w*h of them) packed 3 bytes to 4 characters, each character 48 + 6 bits.
//
// Memory: picture buffers (430 KB each, PSRAM) are taken the first time a picture arrives, never at boot.
// Up to PIC_CACHE pictures are kept so swiping back and forth is instant; the oldest one not on screen is
// reused. The device publishes what it has (report()) so the PC sends only what is missing.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include "esphome/core/preferences.h"
#include "esp_random.h"

#ifndef PIC_CACHE
#define PIC_CACHE 6
#endif
#ifndef PIC_MAXSLOT
#define PIC_MAXSLOT 16  // captions are kept for this many pictures (about 850 bytes each, PSRAM)
#endif
#ifndef PIC_MAXGROUP
#define PIC_MAXGROUP 14  // groups the picker can list (seven rows of two a page; more spill onto further pages)
#endif
#ifndef PIC_UNIT
#define PIC_UNIT "CAMERA"  // what the picker's group cells count ("12 CAMERAS"); a firmware may name its own
#endif

namespace pic {

static_assert(px::W == 480 && px::SCALE == 1, "picture.h must be included before pixels.h");

static const int AREA_H = 448, STRIP_Y = 448, MAXSLOT = PIC_MAXSLOT, MAXLINE = 18, NCACHE = PIC_CACHE;
static const int LIST_TOP = 36, LIST_ROW = 29, MAXGROUP = PIC_MAXGROUP;
static_assert(NCACHE >= 2 && NCACHE <= 10, "PIC_CACHE must be 2..10");
static_assert(MAXSLOT >= 1 && MAXSLOT <= 255, "PIC_MAXSLOT must be 1..255");
static_assert(MAXGROUP >= 1 && MAXGROUP <= 64, "PIC_MAXGROUP must be 1..64");

struct Group {
  char name[21];
  uint16_t colour;
  int first, count;
};
inline Group groups[MAXGROUP];
inline int ngroups = 0;
inline int pk_level = 0, pk_group = 0, pk_page = 0;  // picker: 0 groups page, 1 a group's pictures

struct Slot {
  char name[27], place[31];
  uint32_t taken, stale_after;
  char style;
  bool known;
  int nl;
  char kind[MAXLINE];
  char line[MAXLINE][42];
};

struct Entry {
  int slot = -1;
  uint32_t id = 0, got = 0, total = 0, used = 0;
  int16_t x = 0, y = 0, w = 0, h = 0;
  bool done = false;
  uint16_t *data = nullptr;
};

inline Slot *slots = nullptr;  // PSRAM, taken on the first line from the PC
inline Entry cache[NCACHE];
inline char title[25] = "PICTURES";
inline int count = 0, cur = 0, view = 0;  // view: 0 picture, 1 card, 2 list, 3 picker
inline bool pc_seen = false, dirty = true, strip_dirty = false;
inline int shown_entry = -1, load_pct = -1;
inline uint32_t epoch = 0, epoch_at = 0, use_tick = 0, last_tick = 0;
inline char strip_shown[64] = "";
inline esphome::ESPPreferenceObject pref;
inline uint32_t pref_key = 0;
#ifdef PIC_SHUFFLE
static const bool HAS_SHUFFLE = true;
#else
static const bool HAS_SHUFFLE = false;
#endif
inline bool shuffle = false;
inline int sh_secs = 60;  // 60, 30 or 15 while on
inline int sh_next = -1, sh_prev = -1;
inline uint32_t sh_at = 0;
inline uint8_t sh_seen[MAXSLOT];
inline esphome::ESPPreferenceObject sh_pref;

// ---- colours ----------------------------------------------------------------------------------------
inline uint16_t C_BG, C_STRIP, C_RULE, C_TXT, C_DIM, C_FAINT, C_AMBER, C_CARD, C_SEL;
inline void colours() {
  C_BG = px::hex(0x05070A), C_STRIP = px::hex(0x07090D), C_RULE = px::hex(0x1A222C);
  C_TXT = px::hex(0xE8EDF2), C_DIM = px::hex(0x9AA6B4), C_FAINT = px::hex(0x5A6676);
  C_AMBER = px::hex(0xFFB547), C_CARD = px::hex(0x0B0F15), C_SEL = px::hex(0x16202C);
}

// ---- clock -------------------------------------------------------------------------------------------
inline void set_time(uint32_t unix) {
  if (unix < 1600000000u) return;
  epoch = unix, epoch_at = esphome::millis();
}
inline uint32_t now_s() { return epoch ? epoch + (esphome::millis() - epoch_at) / 1000 : 0; }

static const char *const MONTHS[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                                     "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
inline void date_str(uint32_t unix, char *b, size_t n) {  // UTC calendar date, "NOV 28 2026"
  int64_t z = unix / 86400 + 719468;
  int64_t era = z / 146097, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t y = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
  int d = (int) (doy - (153 * mp + 2) / 5 + 1), m = (int) (mp < 10 ? mp + 3 : mp - 9);
  if (m <= 2) y++;
  snprintf(b, n, "%s %d %d", MONTHS[m - 1], d, (int) y);
}
// "12 MIN", "3 H", "4 DAYS", "16 MONTHS"; empty when unknown.
inline void age_str(uint32_t taken, char *b, size_t n) {
  uint32_t now = now_s();
  if (!taken || !now) { snprintf(b, n, "%s", ""); return; }
  int64_t s = (int64_t) now - taken;
  if (s < 0) s = 0;
  if (s < 90) snprintf(b, n, "1 MIN");
  else if (s < 90 * 60) snprintf(b, n, "%d MIN", (int) ((s + 30) / 60));
  else if (s < 48 * 3600) snprintf(b, n, "%d H", (int) ((s + 1800) / 3600));
  else if (s < 60 * 86400) snprintf(b, n, "%d DAYS", (int) (s / 86400));
  else snprintf(b, n, "%d MONTHS", (int) (s / (30 * 86400)));
}
inline bool stale(const Slot &s) {
  uint32_t now = now_s();
  return s.stale_after && s.taken && now && now > s.taken + s.stale_after;
}

// ---- memory ------------------------------------------------------------------------------------------
inline bool ensure_slots() {
  if (slots) return true;
  slots = (Slot *) heap_caps_malloc(sizeof(Slot) * MAXSLOT, MALLOC_CAP_SPIRAM);
  if (!slots) return false;
  memset(slots, 0, sizeof(Slot) * MAXSLOT);
  return true;
}
inline int entry_for(int slot) {  // the finished picture for a slot, or -1
  int best = -1;
  for (int i = 0; i < NCACHE; i++)
    if (cache[i].slot == slot && cache[i].done && (best < 0 || cache[i].used > cache[best].used)) best = i;
  return best;
}
inline int receiving_for(int slot) {
  for (int i = 0; i < NCACHE; i++)
    if (cache[i].slot == slot && !cache[i].done && cache[i].total) return i;
  return -1;
}

// ---- drawing -----------------------------------------------------------------------------------------
// Sends rows y0..y1-1 that changed (px::present checks all 480; this keeps strip-only updates cheap).
inline void present_rows(int y0, int y1) {
  static uint16_t row_out[480];
  for (int y = std::max(0, y0); y < std::min(480, y1); y++) {
    const uint16_t *row = px::buf + y * 480;
    if (memcmp(row, px::prev + y * 480, 960) == 0) continue;
    memcpy(px::prev + y * 480, row, 960);
    for (int x = 0; x < 480; x++) row_out[x] = (uint16_t) ((row[x] >> 8) | (row[x] << 8));
    px::panel->draw_pixels_at(0, y, 480, 1, (const uint8_t *) row_out, esphome::display::COLOR_BITNESS_565, true);
  }
}

// One line of text cut to max_px wide (never wrapped, never overlapping what is beside it).
inline int text_fit(int x, int y, const char *s, uint16_t c, int sc, int max_px) {
  char b[64];
  int n = 0, room = (max_px + sc) / (6 * sc);
  for (; s[n] && n < room && n < 63; n++) b[n] = s[n];
  b[n] = 0;
  px::text(x, y, b, c, sc);
  return n ? px::text_width(b, sc) : 0;
}

inline void strip_text(char *right, size_t n, bool &is_stale) {
  is_stale = false;
  right[0] = 0;
  if (!slots || cur >= count || !slots[cur].known) return;
  const Slot &s = slots[cur];
  char a[24];
  if (s.style == 'P') {
    snprintf(right, n, "%.18s", s.place);  // kept short so the name keeps room
  } else if (s.style == 'D' && s.taken) {
    date_str(s.taken, right, n);
  } else {
    age_str(s.taken, a, sizeof a);
    snprintf(right, n, "%s", a[0] ? a : "AGE UNKNOWN");
    if (a[0]) snprintf(right, n, "%s OLD", a);
  }
  is_stale = stale(s);
}

inline void draw_strip() {
  px::rect(0, STRIP_Y, 480, 32, C_STRIP);
  px::hline(0, STRIP_Y, 480, C_RULE);
  char right[40];
  bool st;
  strip_text(right, sizeof right, st);
  int rw = right[0] ? px::text_width(right, 2) : 0;
  int x = 468 - rw;
  if (right[0]) px::text(x, STRIP_Y + 10, right, C_DIM, 2);
  if (st) {
    int sw = px::text_width("STALE", 2);
    x -= sw + 14;
    px::text(x, STRIP_Y + 10, "STALE", C_AMBER, 2);
  }
  if (shuffle) {
    int sw = px::text_width("SHUFFLE", 2);
    x -= sw + 14;
    px::text(x, STRIP_Y + 10, "SHUFFLE", C_FAINT, 2);
  }
  const char *name = (slots && cur < count && slots[cur].known) ? slots[cur].name : title;
  text_fit(12, STRIP_Y + 10, name, C_TXT, 2, x - 12 - 18);
  snprintf(strip_shown, sizeof strip_shown, "%d|%s|%d%d", cur, right, st, shuffle);
}

inline void draw_placeholder() {
  px::rect(0, 0, 480, AREA_H, C_BG);
  if (!pc_seen) {
    px::text_center(240, AREA_H / 2 - 10, "WAITING FOR PC", C_FAINT, 3);
    return;
  }
  if (view == 1) return;  // the card covers it and names the picture
  const char *name = (slots && cur < count && slots[cur].known) ? slots[cur].name : "PICTURE";
  char b[40];
  int r = receiving_for(cur);
  if (r >= 0 && cache[r].total) snprintf(b, sizeof b, "LOADING %d%%", (int) (100ull * cache[r].got / cache[r].total) / 10 * 10);
  else snprintf(b, sizeof b, "LOADING");
  px::text_center(240, AREA_H / 2 - 22, b, C_FAINT, 3);
  px::text_center(240, AREA_H / 2 + 12, name, C_FAINT, 2);
}

inline void draw_picture(int e) {
  const Entry &en = cache[e];
  px::rect(0, 0, 480, AREA_H, C_BG);
  for (int j = 0; j < en.h; j++) {
    int y = en.y + j;
    if (y < 0 || y >= AREA_H) continue;
    memcpy(px::buf + y * 480 + en.x, en.data + j * en.w, en.w * 2);
  }
}

inline int line_h(char k) { return k == 'T' ? 28 : 20; }

inline void draw_card() {
  if (!slots || cur >= count) return;
  const Slot &s = slots[cur];
  int hgt = 20;
  for (int i = 0; i < s.nl; i++) hgt += line_h(s.kind[i]);
  if (!s.nl) hgt += 20;
  hgt = std::min(hgt, AREA_H);
  int y0 = AREA_H - hgt;
  px::rect(0, y0, 480, hgt, C_CARD);
  px::hline(0, y0, 480, C_RULE);
  int y = y0 + 12;
  if (!s.nl) px::text(16, y, s.known ? s.name : "NO CAPTION YET", C_DIM, 2);
  for (int i = 0; i < s.nl && y < AREA_H - 14; i++) {
    char k = s.kind[i];
    if (k == 'T') {
      text_fit(16, y, s.line[i], C_TXT, 3, 448);
    } else if (k == 'A') {  // image age, kept current by the device
      char a[24], b[48];
      age_str(s.taken, a, sizeof a);
      if (s.style == 'P') snprintf(b, sizeof b, "%s", s.place);
      else if (s.style == 'D' && s.taken) { date_str(s.taken, a, sizeof a); snprintf(b, sizeof b, "%s", a); }
      else snprintf(b, sizeof b, a[0] ? "IMAGE %s OLD" : "IMAGE AGE UNKNOWN", a);
      int w = text_fit(16, y, b, C_DIM, 2, 448);
      if (stale(s)) px::text(16 + w + 16, y, "STALE", C_AMBER, 2);
    } else {
      uint16_t c = k == 'S' ? C_DIM : (k == 'C' ? C_FAINT : C_TXT);
      text_fit(16, y, s.line[i], c, 2, 448);
    }
    y += line_h(k);
  }
}

inline void draw_list() {
  px::rect(0, 0, 480, AREA_H, C_BG);
  px::text(16, 12, title, C_DIM, 2);
  px::hline(0, LIST_TOP - 4, 480, C_RULE);
  int rows = std::min(count, (AREA_H - LIST_TOP) / LIST_ROW);
  for (int i = 0; i < rows; i++) {
    int y = LIST_TOP + i * LIST_ROW;
    if (i == cur) px::rect(0, y, 480, LIST_ROW - 1, C_SEL);
    if (!slots || !slots[i].known) continue;
    const Slot &s = slots[i];
    char a[24], b[40];
    if (s.style == 'P') snprintf(b, sizeof b, "%.18s", s.place);
    else if (s.style == 'D' && s.taken) date_str(s.taken, b, sizeof b);
    else { age_str(s.taken, a, sizeof a); snprintf(b, sizeof b, "%s", a[0] ? a : "-"); }
    bool st = stale(s);
    if (st) snprintf(b, sizeof b, "STALE");
    int rw = px::text_width(b, 2);
    px::text(468 - rw, y + 7, b, st ? C_AMBER : C_FAINT, 2);
    int has = entry_for(i) >= 0;
    px::rect(8, y + 12, 3, 3, has ? C_DIM : C_RULE);
    text_fit(20, y + 7, s.name, i == cur ? C_TXT : C_DIM, 2, 468 - rw - 20 - 16);
  }
}

// ---- groups and the picker ---------------------------------------------------------------------------
inline void go(int slot);
inline int group_of(int slot) {
  for (int g = 0; g < ngroups; g++)
    if (slot >= groups[g].first && slot < groups[g].first + groups[g].count) return g;
  return -1;
}
// The pictures of group g that have captions (the ones that can be shown), in order; returns how many.
inline int group_items(int g, int *out) {
  int n = 0;
  if (g < 0 || g >= ngroups || !slots) return 0;
  for (int i = groups[g].first; i < groups[g].first + groups[g].count && i < count; i++)
    if (slots[i].known) out[n++] = i;
  return n;
}
inline int picker_len() {
  static int items[MAXSLOT];
  return pk_level == 0 ? ngroups + HAS_SHUFFLE : group_items(pk_group, items);
}
inline int picker_pages() { return std::max(1, (picker_len() + 13) / 14); }

inline void cell_frame(int x, int y, bool on) {
  px::rect(x, y, 234, 54, on ? px::rgb(62, 68, 80) : px::rgb(32, 35, 41));
  if (on) {
    uint16_t o = px::rgb(235, 235, 225);
    px::rect(x, y, 234, 3, o), px::rect(x, y + 51, 234, 3, o);
    px::rect(x, y, 3, 54, o), px::rect(x + 231, y, 3, 54, o);
  }
}

inline void draw_picker() {
  static int items[MAXSLOT];
  uint16_t txt = px::rgb(230, 230, 224), dim = px::rgb(150, 156, 168), faint = px::rgb(110, 116, 128);
  px::rect(0, 0, 480, 480, px::rgb(16, 18, 22));
  int n = pk_level == 0 ? ngroups + HAS_SHUFFLE : group_items(pk_group, items), pages = std::max(1, (n + 13) / 14);
  for (int r = 0; r < 8; r++)
    for (int c = 0; c < 2; c++) {
      int x = c * 240 + 3, y = r * 60 + 3, k = pk_page * 14 + r * 2 + c;
      if (r == 7) {  // CLOSE / GROUPS and PAGE n
        const char *t = c == 0 ? (pk_level ? "GROUPS" : "CLOSE") : "";
        char pg[12];
        if (c == 1 && pages > 1) snprintf(pg, sizeof pg, "PAGE %d", (pk_page + 1) % pages + 1), t = pg;
        else if (c == 1 && pk_level) t = "CLOSE";
        cell_frame(x, y, false);
        if (t[0]) px::text(x + 16, y + 20, t, px::rgb(170, 176, 188), 2);
        continue;
      }
      if (k >= n) continue;
      if (pk_level == 0 && k == ngroups) {  // the SHUFFLE cell
        cell_frame(x, y, shuffle);
        px::rect(x + 6, y + 6, 6, 42, shuffle ? txt : faint);
        text_fit(x + 20, y + 10, "SHUFFLE", txt, 2, 204);
        char b[24];
        if (shuffle) snprintf(b, sizeof b, "EVERY %d S", sh_secs);
        else snprintf(b, sizeof b, "OFF");
        text_fit(x + 20, y + 32, b, dim, 2, 204);
      } else if (pk_level == 0) {
        const Group &g = groups[k];
        cell_frame(x, y, k == group_of(cur));
        px::rect(x + 6, y + 6, 6, 42, g.colour);
        text_fit(x + 20, y + 10, g.name, txt, 2, 204);
        int shown = group_items(k, items);
        char b[24];
        if (shown == 0) snprintf(b, sizeof b, "LOADING");
        else snprintf(b, sizeof b, shown == 1 ? "%d " PIC_UNIT : "%d " PIC_UNIT "S", shown);
        text_fit(x + 20, y + 32, b, dim, 2, 204);
      } else {
        int i = items[k];
        const Slot &s = slots[i];
        cell_frame(x, y, i == cur);
        px::rect(x + 6, y + 6, 6, 42, groups[pk_group].colour);
        char top[27], sub[27] = "";  // "PLACE, VIEW": the place on top, the view below
        snprintf(top, sizeof top, "%s", s.name);
        char *comma = strchr(top, ',');
        if (comma) {
          *comma = 0;
          const char *v = comma + 1;
          while (*v == ' ') v++;
          snprintf(sub, sizeof sub, "%s", v);
        }
        char a[24];
        bool st = stale(s);
        if (st) snprintf(a, sizeof a, "STALE");
        else if (s.style == 'D' && s.taken) date_str(s.taken, a, sizeof a);
        else age_str(s.taken, a, sizeof a);
        // The age goes on the second line, or on the first when only that one has room; else the view is cut.
        int aw = a[0] ? px::text_width(a, 2) + 12 : 0;
        bool age_top = aw && px::text_width(sub, 2) + aw > 204 && px::text_width(top, 2) + aw <= 204;
        if (a[0]) px::text(x + 236 - aw, age_top ? y + 10 : y + 32, a, st ? C_AMBER : faint, 2);
        text_fit(x + 20, y + 10, top, txt, 2, 204 - (age_top ? aw : 0));
        text_fit(x + 20, y + 32, sub, dim, 2, 204 - (age_top ? 0 : aw));
      }
    }
}

inline void picker_open(int level) {
  int g = group_of(cur);
  pk_level = level, pk_group = g < 0 ? 0 : g;
  if (level == 0) {
    pk_page = pk_group / 14;
  } else {
    static int items[MAXSLOT];
    int n = group_items(pk_group, items), at = 0;
    for (int k = 0; k < n; k++)
      if (items[k] == cur) at = k;
    pk_page = at / 14;
  }
  view = 3, dirty = true;
}

// ---- shuffle -----------------------------------------------------------------------------------------
inline void shuffle_save() {
  if (!pref_key || !HAS_SHUFFLE) return;
  uint8_t v = shuffle ? (uint8_t) sh_secs : 0;
  sh_pref.save(&v);
}
// A random known picture other than the one on screen and not shown yet this round; fresh ones before
// stale ones. Starts a new round when every one has been shown. -1 when there is nothing else to show.
inline int shuffle_pick() {
  if (!slots || count < 2) return -1;
  static int cand[MAXSLOT];
  for (int round = 0; round < 2; round++) {
    for (int fresh = 1; fresh >= 0; fresh--) {
      int n = 0;
      for (int i = 0; i < count && i < MAXSLOT; i++)
        if (slots[i].known && i != cur && !sh_seen[i] && (!fresh || !stale(slots[i]))) cand[n++] = i;
      if (n) return cand[px::rnd() % (uint32_t) n];
    }
    memset(sh_seen, 0, sizeof sh_seen);
    if (cur >= 0 && cur < MAXSLOT) sh_seen[cur] = 1;
  }
  return -1;
}
inline void shuffle_go(int slot) {
  if (slot < 0) return;
  sh_prev = cur;
  view = 0;
  go(slot);
  if (cur < MAXSLOT) sh_seen[cur] = 1;
  sh_next = shuffle_pick();
  sh_at = esphome::millis();
}
inline void shuffle_set(bool on) {
  bool was = shuffle;
  shuffle = on;
  if (on && was) {  // only the pace changed
    shuffle_save();
    dirty = true;
    return;
  }
  memset(sh_seen, 0, sizeof sh_seen);
  sh_prev = -1;
  if (on) {
    if (cur < MAXSLOT) sh_seen[cur] = 1;
    sh_next = shuffle_pick();
    sh_at = esphome::millis();
  } else {
    sh_next = -1;
  }
  shuffle_save();
  dirty = true;
}
// Called every frame: switch when the time is up and the next picture has arrived (or after a further
// half period without it, so a camera that never loads doesn't stop the shuffle).
inline void shuffle_tick() {
  if (!shuffle || view != 0) {
    if (shuffle && view != 0) sh_at = esphome::millis();  // paused while the card or picker is open
    return;
  }
  if (sh_next < 0 || sh_next >= count || !slots || !slots[sh_next].known) {
    sh_next = shuffle_pick();
    if (sh_next < 0) return;
  }
  uint32_t t = esphome::millis() - sh_at, ms = (uint32_t) sh_secs * 1000u;
  if (t >= ms && (entry_for(sh_next) >= 0 || t >= ms + std::max<uint32_t>(ms / 2, 15000u))) shuffle_go(sh_next);
}

inline void picker_tap(int x, int y) {
  static int items[MAXSLOT];
  int r = y / 60, c = std::min(1, x / 240), pages = picker_pages();
  if (r >= 7) {
    if (c == 0 && pk_level) pk_level = 0, pk_page = pk_group / 14;
    else if (c == 1 && pages > 1) pk_page = (pk_page + 1) % pages;
    else if (c == 0 || pk_level) view = 0;
    dirty = true;
    return;
  }
  int k = pk_page * 14 + r * 2 + c;
  if (pk_level == 0 && HAS_SHUFFLE && k == ngroups) {  // OFF -> 60 -> 30 -> 15 -> OFF
    if (!shuffle) sh_secs = 60, shuffle_set(true);
    else if (sh_secs > 15) sh_secs /= 2, shuffle_set(true);
    else shuffle_set(false);
    return;
  }
  if (pk_level == 0) {
    if (k < ngroups && group_items(k, items) > 0) {
      pk_level = 1, pk_group = k, pk_page = 0;
      for (int j = 0, n = group_items(k, items); j < n; j++)
        if (items[j] == cur) pk_page = j / 14;
      dirty = true;
    }
  } else if (k < group_items(pk_group, items)) {
    view = 0;
    if (shuffle) shuffle_set(false);
    if (items[k] != cur) go(items[k]);
    dirty = true;
  }
}

// Next or previous picture: inside the group on screen when there are groups (skipping ones not known yet).
inline int step_from(int from, int dir) {
  int g = group_of(from);
  if (g < 0 || !slots) return from + dir;
  int first = groups[g].first, n = std::min(groups[g].count, count - first);
  for (int d = 1; d < n; d++) {
    int j = first + (((from - first + dir * d) % n) + n) % n;
    if (slots[j].known) return j;
  }
  return from;
}

inline void compose() {
  if (view == 3) {
    draw_picker();
    return;
  }
  if (view == 2) {
    draw_list();
  } else {
    int e = entry_for(cur);
    if (e >= 0 && cache[e].data) {
      draw_picture(e);
      cache[e].used = ++use_tick;
    } else {
      draw_placeholder();
    }
    shown_entry = e;
    if (view == 1) draw_card();
  }
  draw_strip();
}

// ---- data from the PC --------------------------------------------------------------------------------
inline void save_cur() {
  if (!pref_key) return;
  uint8_t v = (uint8_t) cur;
  pref.save(&v);
}

inline void go(int slot) {
  if (count <= 0) return;
  cur = ((slot % count) + count) % count;
  load_pct = -1;
  dirty = true;
  save_cur();
}

inline uint32_t parse_hex(const std::string &s) { return (uint32_t) strtoul(s.c_str(), nullptr, 16); }

inline int pick_entry(int slot, uint32_t id) {
  int r = receiving_for(slot);
  if (r >= 0) return r;
  int shown = (slot == cur) ? entry_for(slot) : -1;
  int best = -1;
  for (int i = 0; i < NCACHE; i++) {  // a free one, else this slot's old one (when not on screen), else the oldest
    if (i == shown || (cache[i].slot == cur && entry_for(cur) == i)) continue;
    if (cache[i].slot < 0) return i;
    if (cache[i].slot == slot) return i;
    if (best < 0 || cache[i].used < cache[best].used) best = i;
  }
  return best;
}

inline void chunk(const std::string &head, const char *payload, size_t plen) {
  std::string f[9];
  if (px::split(head, f, 9) < 9) return;
  int slot = atoi(f[1].c_str());
  if (slot < 0 || slot >= MAXSLOT) return;
  uint32_t id = parse_hex(f[2]), off = strtoul(f[7].c_str(), nullptr, 10), total = strtoul(f[8].c_str(), nullptr, 10);
  int x = atoi(f[3].c_str()), y = atoi(f[4].c_str()), w = atoi(f[5].c_str()), h = atoi(f[6].c_str());
  if (w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > 480 || y + h > AREA_H || total != (uint32_t) w * h * 2) return;
  int e = -1;
  if (off == 0) {
    e = pick_entry(slot, id);
    if (e < 0) return;
    Entry &en = cache[e];
    if (!en.data) en.data = (uint16_t *) heap_caps_malloc(480 * AREA_H * 2, MALLOC_CAP_SPIRAM);
    if (!en.data) { en.slot = -1; return; }  // no memory now: drop it, the PC sends it again later
    if (e == shown_entry) shown_entry = -1;
    en.slot = slot, en.id = id, en.got = 0, en.total = total, en.done = false;
    en.x = x, en.y = y, en.w = w, en.h = h, en.used = ++use_tick;
  } else {
    for (int i = 0; i < NCACHE; i++)
      if (cache[i].slot == slot && !cache[i].done && cache[i].id == id && cache[i].got == off) e = i;
    if (e < 0) return;  // out of order or unknown: ignore; the PC resends after the next report
  }
  Entry &en = cache[e];
  uint8_t *dst = (uint8_t *) en.data;
  for (size_t i = 0; i + 3 < plen && en.got < en.total; i += 4) {
    uint32_t v = ((uint32_t) (payload[i] - 48) << 18) | ((uint32_t) (payload[i + 1] - 48) << 12) |
                 ((uint32_t) (payload[i + 2] - 48) << 6) | (uint32_t) (payload[i + 3] - 48);
    for (int k = 0; k < 3 && en.got < en.total; k++) dst[en.got++] = (uint8_t) (v >> (16 - 8 * k));
  }
  if (en.got >= en.total) {
    en.done = true;
    for (int i = 0; i < NCACHE; i++)  // drop this slot's older picture
      if (i != e && cache[i].slot == slot) cache[i].slot = -1, cache[i].done = false, cache[i].total = 0;
    if (slot == cur) dirty = true;
  } else if (slot == cur && entry_for(cur) < 0) {
    int pct = (int) (100ull * en.got / en.total) / 10;
    if (pct != load_pct) load_pct = pct, dirty = true;
  }
}

inline void line(const std::string &ln) {
  std::string f[8];
  int n = px::split(ln, f, 8);
  if (n < 2) return;
  if (f[0] == "clock") {
    if (!epoch) set_time(strtoul(f[1].c_str(), nullptr, 10));
    return;
  }
  if (!ensure_slots()) return;
  if (f[0] == "n" && n >= 3) {
    int c = std::max(0, std::min(MAXSLOT, atoi(f[1].c_str())));
    snprintf(title, sizeof title, "%s", f[2].c_str());
    if (c != count) {
      count = c;
      if (cur >= count) cur = 0;
      dirty = true;
    }
  } else if (f[0] == "m" && n >= 7) {
    int i = atoi(f[1].c_str());
    if (i < 0 || i >= MAXSLOT) return;
    Slot &s = slots[i];
    snprintf(s.name, sizeof s.name, "%s", f[2].c_str());
    snprintf(s.place, sizeof s.place, "%s", f[3].c_str());
    s.taken = strtoul(f[4].c_str(), nullptr, 10);
    s.stale_after = strtoul(f[5].c_str(), nullptr, 10);
    s.style = f[6].empty() ? 'A' : f[6][0];
    if (!s.known && (i == cur || view == 2 || view == 3)) dirty = true;
    s.known = true;
    if (view == 2 || (view == 1 && i == cur)) dirty = true;
    if (view == 3 && pk_level == 1 && group_of(i) == pk_group) dirty = true;
  } else if (f[0] == "g" && n >= 6) {  // index first count rrggbb name
    int g = atoi(f[1].c_str());
    if (g < 0 || g >= MAXGROUP) return;
    Group &G = groups[g];
    snprintf(G.name, sizeof G.name, "%s", f[5].c_str());
    G.first = std::max(0, atoi(f[2].c_str()));
    G.count = std::max(0, std::min(MAXSLOT - G.first, atoi(f[3].c_str())));
    G.colour = px::hex(parse_hex(f[4]));
    if (g >= ngroups) ngroups = g + 1, dirty = dirty || view == 3;
  } else if (f[0] == "cb") {
    int i = atoi(f[1].c_str());
    if (i >= 0 && i < MAXSLOT) slots[i].nl = 0;
  } else if (f[0] == "c" && n >= 4) {
    int i = atoi(f[1].c_str());
    if (i < 0 || i >= MAXSLOT || slots[i].nl >= MAXLINE) return;
    Slot &s = slots[i];
    s.kind[s.nl] = f[2].empty() ? 'B' : f[2][0];
    snprintf(s.line[s.nl], sizeof s.line[0], "%s", f[3].c_str());
    s.nl++;
    if (view == 1 && i == cur) dirty = true;
  }
}

inline void update(const std::string &data) {
  pc_seen = true;
  if (data.size() > 2 && data[0] == 'p' && data[1] == '\t') {
    size_t nl = data.find('\n');
    if (nl == std::string::npos) return;
    chunk(data.substr(0, nl), data.data() + nl + 1, data.size() - nl - 1);
    return;
  }
  size_t s = 0;
  while (s < data.size()) {
    size_t e = data.find('\n', s);
    if (e == std::string::npos) e = data.size();
    if (e > s) line(data.substr(s, e - s));
    s = e + 1;
  }
  if (!dirty && view != 2 && !strip_dirty) strip_dirty = true;  // a name or age may have changed
}

// What the device has, for the PC: "cur cCACHE slot:id ..." (only finished pictures).
inline std::string report() {
  char b[200];
  int n = snprintf(b, sizeof b, "%d c%d", cur, NCACHE);
  if (shuffle && sh_next >= 0) n += snprintf(b + n, sizeof b - n, " n%d", sh_next);
  for (int i = 0; i < NCACHE && n < (int) sizeof b - 16; i++)
    if (cache[i].slot >= 0 && cache[i].done) n += snprintf(b + n, sizeof b - n, " %d:%08x", cache[i].slot, (unsigned) cache[i].id);
  return std::string(b);
}

// ---- lifecycle ---------------------------------------------------------------------------------------
inline void init(const char *name, uint32_t key) {
  colours();
  snprintf(title, sizeof title, "%s", name);
  pref_key = key;
  if (key) {
    pref = esphome::global_preferences->make_preference<uint8_t>(key, true);
    uint8_t v = 0;
    if (pref.load(&v)) cur = v;
    if (HAS_SHUFFLE) {
      sh_pref = esphome::global_preferences->make_preference<uint8_t>(key + 1, true);
      uint8_t s = 0;
      if (sh_pref.load(&s) && s) shuffle = true, sh_secs = s == 15 || s == 30 ? s : 60;
      px::rng_state = esp_random() | 1;
    }
  }
  dirty = true;
}

inline void frame() {
  switch (px::poll()) {
    case px::TAP:
      if (view == 3) {
        picker_tap(px::event_x, px::event_y);
        break;
      }
      if (view == 2) {
        int i = (px::event_y - LIST_TOP) / LIST_ROW;
        if (px::event_y >= LIST_TOP && i >= 0 && i < count) go(i);
        view = 0;
      } else {
        view = view == 1 ? 0 : 1;
      }
      dirty = true;
      break;
    case px::SWIPE_LEFT:
      if (view == 3) pk_page = (pk_page + 1) % picker_pages(), dirty = true;
      else if (view != 2 && shuffle) shuffle_go(sh_next >= 0 ? sh_next : shuffle_pick());
      else if (view != 2) { view = 0; go(step_from(cur, 1)); }
      break;
    case px::SWIPE_RIGHT:
      if (view == 3) pk_page = (pk_page + picker_pages() - 1) % picker_pages(), dirty = true;
      else if (view != 2 && shuffle && sh_prev >= 0) shuffle_go(sh_prev);
      else if (view != 2) { view = 0; go(step_from(cur, -1)); }
      break;
    case px::SWIPE_UP:
      if (view != 2 && view != 3 && ngroups) picker_open(1);
      else if (view != 2 && view != 3 && count > 1) view = 2, dirty = true;
      break;
    case px::HOLD:
      if (view != 3 && ngroups) picker_open(0);
      break;
    case px::SWIPE_DOWN:
      if (view != 0) view = 0, dirty = true;
      break;
    default:
      break;
  }
  shuffle_tick();
  if (dirty) {
    dirty = strip_dirty = false;
    compose();
    px::present();
    last_tick = esphome::millis();
    return;
  }
  // Idle: once a second, redraw the strip (or the list or card ages) only when their text changed.
  if (esphome::millis() - last_tick < 1000 && !strip_dirty) return;
  last_tick = esphome::millis();
  strip_dirty = false;
  char right[40], key[64];
  bool st;
  strip_text(right, sizeof right, st);
  snprintf(key, sizeof key, "%d|%s|%d%d", cur, right, st, shuffle);
  if (strcmp(key, strip_shown) == 0) return;
  if (view != 0) { dirty = true; return; }  // card or list shows ages too: redraw all of it
  draw_strip();
  present_rows(STRIP_Y, 480);
}

}  // namespace pic
