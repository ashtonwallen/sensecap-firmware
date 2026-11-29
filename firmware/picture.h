// Shared by the picture firmwares (deepsky.h, opencams.h, newspapers.h, museum.h): one picture
// at a time, nearly full screen, received from the PC in chunks and presented once.
//
// Layout: the picture area is 480 x 448 at the top, a 32 px label strip below it (name on the left, date or
// image age on the right). Tap for the caption card (anchored above the strip, the picture stays visible
// over it); swipe left/right for the next or previous picture; swipe up for the list of pictures (tap a
// row to go there, swipe down to close).
//
// The PC (companion/sensecap/picrelay.py) does all the image work: crop, fit, linear-light resize, dither
// to RGB565. The device only copies rows. Lines arriving through the set_<name> action, tab separated:
//   clock  unix                                   the PC's clock (used until SNTP has the time)
//   n      count  title                           how many pictures, and the firmware's title
//   m      slot  name  place  taken_unix  stale_after_s  style   (style D = date on the strip, A = age,
//                                                                 P = the place text, e.g. a date before 1970)
//   cb     slot                                   caption card for slot follows (clears the old one)
//   c      slot  kind  text                       kind T title, S sub line, B body, C credit, A age line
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

#ifndef PIC_CACHE
#define PIC_CACHE 6
#endif

namespace pic {

static_assert(px::W == 480 && px::SCALE == 1, "picture.h must be included before pixels.h");

static const int AREA_H = 448, STRIP_Y = 448, MAXSLOT = 16, MAXLINE = 18, NCACHE = PIC_CACHE;
static const int LIST_TOP = 36, LIST_ROW = 29;
static_assert(NCACHE >= 2 && NCACHE <= 10, "PIC_CACHE must be 2..10");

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
inline int count = 0, cur = 0, view = 0;  // view: 0 picture, 1 card, 2 list
inline bool pc_seen = false, dirty = true, strip_dirty = false;
inline int shown_entry = -1, load_pct = -1;
inline uint32_t epoch = 0, epoch_at = 0, use_tick = 0, last_tick = 0;
inline char strip_shown[64] = "";
inline esphome::ESPPreferenceObject pref;
inline uint32_t pref_key = 0;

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
  const char *name = (slots && cur < count && slots[cur].known) ? slots[cur].name : title;
  text_fit(12, STRIP_Y + 10, name, C_TXT, 2, x - 12 - 18);
  snprintf(strip_shown, sizeof strip_shown, "%d|%s|%d", cur, right, st);
}

inline void draw_placeholder() {
  px::rect(0, 0, 480, AREA_H, C_BG);
  if (!pc_seen) {
    px::text_center(240, AREA_H / 2 - 10, "WAITING FOR PC", C_FAINT, 3);
    return;
  }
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

inline void compose() {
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
    if (!s.known && (i == cur || view == 2)) dirty = true;
    s.known = true;
    if (view == 2 || (view == 1 && i == cur)) dirty = true;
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
  }
  dirty = true;
}

inline void frame() {
  switch (px::poll()) {
    case px::TAP:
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
      if (view != 2) { view = 0; go(cur + 1); }
      break;
    case px::SWIPE_RIGHT:
      if (view != 2) { view = 0; go(cur - 1); }
      break;
    case px::SWIPE_UP:
      if (view != 2 && count > 1) view = 2, dirty = true;
      break;
    case px::SWIPE_DOWN:
      if (view != 0) view = 0, dirty = true;
      break;
    default:
      break;
  }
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
  snprintf(key, sizeof key, "%d|%s|%d", cur, right, st);
  if (strcmp(key, strip_shown) == 0) return;
  if (view != 0) { dirty = true; return; }  // card or list shows ages too: redraw all of it
  draw_strip();
  present_rows(STRIP_Y, 480);
}

}  // namespace pic
