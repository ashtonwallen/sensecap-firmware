// Seasons: research cameras of the PhenoCam Network (phenocam.nau.edu) at forests, grasslands, deserts, Alaska,
// farms and vineyards, in groups with New England first. Each site plays its past year as a
// timelapse: one midday picture per week, oldest first, with the site's name, the frame's date and a greenness
// curve that fills in as the year plays on the strip. At the end of the year the last frame stays for 5 s, then
// the next site in the group comes up (a random site when SHUFFLE is on).
// Touch: swipe left/right for the next or previous site, tap to pause with the card (place, vegetation, elevation,
// the frame's date and season, credit; tap again to go on), hold a finger still for the picker's groups page with
// SHUFFLE and SPEED (FAST 0.4 s, NORMAL 0.8 s, SLOW 1.6 s a frame, kept across restarts), swipe up for the
// current group's sites.
//
// Frames arrive as baseline JPEGs (about 30 to 40 KB, 480 x 448 at most) and stay in PSRAM, up to POOL bytes:
// the site on screen and the next one. Each is decoded when shown with the TJpgDec decoder in the ESP32-S3's ROM,
// with a 4x4 ordered dither down to RGB565. picture.h supplies the groups, captions, picker, card text and touch
// helpers; its own picture buffers are never used. Data comes from companion/sensecap/seasons.py through
// set_seasons. Lines besides picture.h's (n, m, g, cb, c, clock):
//   y   slot  yid  n                                  a site's year follows (frames already held are kept by id)
//   yf  slot  k  id  date_unix  gcc(0..254, 255 none)  season
//   ye  slot                                          end of the list
//   j   slot  k  id  offset  total, then '\n' and the payload (bytes packed 3 to 4 characters as picture.h)
#pragma once

#define PIC_CACHE 2      // picture.h's own picture buffers: never used here (taken only when a "p" chunk arrives)
#define PIC_MAXSLOT 64   // captions for up to 64 sites (about 55 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE      // the SHUFFLE cell on the groups page (drawn and handled here as on/off)
#include "picture.h"

extern "C" {
#include "esp32s3/rom/tjpgd.h"
}

namespace seasons {

static const int MAXF = 56, NYEAR = 3, NSPEED = 3;
static const uint32_t POOL = 4200u * 1024u;  // bytes of JPEG frames held at most
static const uint32_t HOLD_MS = 5000, WAIT_MS = 15000;
static const uint16_t SPEED_MS[NSPEED] = {400, 800, 1600};
static const char *const SPEED_NAME[NSPEED] = {"FAST", "NORMAL", "SLOW"};
static const int SP_L = 288, SP_W = 96, SP_T = 453, SP_H = 22;  // the greenness curve on the strip

struct Frame {
  uint32_t id = 0, total = 0, got = 0, date = 0;
  uint8_t *data = nullptr;
  bool done = false;
  uint8_t gcc = 255;
  char season[40] = "";
};
struct Year {
  int slot = -1, n = 0;
  uint32_t yid = 0, used = 0;
  Frame f[MAXF];
};

inline Year *years = nullptr;    // NYEAR records, PSRAM
inline Frame *old = nullptr;     // frames of a year whose new list is arriving (kept by id), PSRAM
inline int old_n = 0, building = -1;
inline uint32_t pool_used = 0, use_tick = 0;
inline uint16_t *area = nullptr;  // the decoded frame (480 x 448), PSRAM, taken on the first frame
inline bool area_ok = false, dirty = true;
inline int play_slot = -2, fidx = -1, next_slot = -1, speed = 1, last_progress = -1;
inline bool holding = false;
inline uint32_t acc = 0, last_ms = 0, decode_ms = 0;
inline esphome::ESPPreferenceObject speed_pref;
inline uint8_t work[3600] __attribute__((aligned(4)));  // TJpgDec workspace

// ---- frame store -------------------------------------------------------------------------------------
inline void free_frame(Frame &f) {
  if (f.data) heap_caps_free(f.data), pool_used -= f.total;
  f.data = nullptr, f.done = false, f.got = 0, f.total = 0;
}
inline Year *find(int slot) {
  if (!years || slot < 0) return nullptr;
  for (int i = 0; i < NYEAR; i++)
    if (years[i].slot == slot) return &years[i];
  return nullptr;
}
inline void finish_old() {
  for (int i = 0; i < old_n; i++) free_frame(old[i]);
  old_n = 0, building = -1;
}
// A record for slot: its own, else a free one, else the least recently used one not on screen and not next.
inline Year *take_year(int slot) {
  Year *y = find(slot);
  if (y) return y;
  Year *best = nullptr;
  for (int i = 0; i < NYEAR; i++) {
    Year &c = years[i];
    if (c.slot < 0) return &c;
    if (c.slot == pic::cur || c.slot == next_slot) continue;
    if (!best || c.used < best->used) best = &c;
  }
  if (!best) best = &years[0];
  for (int k = 0; k < best->n; k++) free_frame(best->f[k]);
  best->slot = -1, best->n = 0, best->yid = 0;
  return best;
}
// Frees frames of years other than keep until need more bytes fit: others first, then the next site's from its end.
inline bool make_room(uint32_t need, const Year *keep) {
  for (int pass = 0; pass < 2 && pool_used + need > POOL; pass++)
    for (int i = 0; i < NYEAR && pool_used + need > POOL; i++) {
      Year &c = years[i];
      if (&c == keep || c.slot < 0 || c.slot == pic::cur) continue;
      if (pass == 0 && c.slot == next_slot) continue;
      for (int k = c.n - 1; k >= 0 && pool_used + need > POOL; k--) free_frame(c.f[k]);
    }
  return pool_used + need <= POOL;
}

inline void year_begin(int slot, uint32_t yid, int n) {
  finish_old();
  if (!years || slot < 0 || slot >= pic::MAXSLOT) return;
  Year *y = find(slot);
  if (y && y->yid == yid) return;  // already held
  if (y && slot == pic::cur && y->yid) fidx = -1, area_ok = false, holding = false, acc = 0, dirty = true;
  y = take_year(slot);
  for (int k = 0; k < y->n; k++) old[k] = y->f[k], y->f[k] = Frame();
  old_n = y->n;
  y->slot = slot, y->yid = yid, y->n = std::max(0, std::min(MAXF, n)), y->used = ++use_tick;
  building = (int) (y - years);
}
inline void year_frame(int slot, int k, uint32_t id, uint32_t date, int gcc, const std::string &season) {
  if (building < 0 || years[building].slot != slot || k < 0 || k >= years[building].n) return;
  Frame &f = years[building].f[k];
  free_frame(f);
  f.id = id, f.date = date, f.gcc = (uint8_t) std::max(0, std::min(255, gcc));
  snprintf(f.season, sizeof f.season, "%s", season.c_str());
  for (int i = 0; i < old_n; i++)
    if (old[i].id == id && old[i].data) {  // held already: keep its bytes
      f.data = old[i].data, f.total = old[i].total, f.got = old[i].got, f.done = old[i].done;
      old[i].data = nullptr;
      break;
    }
}

inline void chunk(const std::string &head, const char *payload, size_t plen) {
  std::string fl[6];
  if (px::split(head, fl, 6) < 6 || !years) return;
  int slot = atoi(fl[1].c_str()), k = atoi(fl[2].c_str());
  uint32_t id = pic::parse_hex(fl[3]), off = strtoul(fl[4].c_str(), nullptr, 10);
  uint32_t total = strtoul(fl[5].c_str(), nullptr, 10);
  Year *y = find(slot);
  if (!y || k < 0 || k >= y->n || total == 0 || total > 200000) return;
  Frame &f = y->f[k];
  if (f.id != id || f.done) return;
  if (off == 0) {
    if (f.data && f.total != total) free_frame(f);
    if (!f.data) {
      if (!make_room(total, y)) return;  // full of the site on screen: the PC tries again later
      if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < total + 65536) return;
      f.data = (uint8_t *) heap_caps_malloc(total, MALLOC_CAP_SPIRAM);
      if (!f.data) return;
      pool_used += total;
    }
    f.total = total, f.got = 0;
  } else if (!f.data || off != f.got) {
    return;  // out of order: the PC sends the frame again
  }
  for (size_t i = 0; i + 3 < plen && f.got < f.total; i += 4) {
    uint32_t v = ((uint32_t) (payload[i] - 48) << 18) | ((uint32_t) (payload[i + 1] - 48) << 12) |
                 ((uint32_t) (payload[i + 2] - 48) << 6) | (uint32_t) (payload[i + 3] - 48);
    for (int b = 0; b < 3 && f.got < f.total; b++) f.data[f.got++] = (uint8_t) (v >> (16 - 8 * b));
  }
  if (f.got >= f.total) f.done = true;
}

// ---- JPEG decoding -----------------------------------------------------------------------------------
struct Src {
  const uint8_t *p;
  uint32_t n, pos;
  int ox, oy;
};
static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

inline UINT jpeg_in(JDEC *jd, BYTE *buf, UINT len) {
  Src *s = (Src *) jd->device;
  uint32_t r = std::min<uint32_t>(len, s->n - s->pos);
  if (buf) memcpy(buf, s->p + s->pos, r);
  s->pos += r;
  return r;
}
inline UINT jpeg_out(JDEC *jd, void *bitmap, JRECT *rect) {
  Src *s = (Src *) jd->device;
  const uint8_t *c = (const uint8_t *) bitmap;
  for (int y = rect->top; y <= rect->bottom; y++) {
    int Y = y + s->oy;
    for (int x = rect->left; x <= rect->right; x++, c += 3) {
      int X = x + s->ox;
      if (Y < 0 || Y >= pic::AREA_H || X < 0 || X >= 480) continue;
      int t = BAYER[Y & 3][X & 3];
      int r = std::min(255, c[0] + (t >> 1)), g = std::min(255, c[1] + (t >> 2)), b = std::min(255, c[2] + (t >> 1));
      area[Y * 480 + X] = (uint16_t) (((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    }
  }
  return 1;
}
inline bool decode(const Frame &f) {
  if (!area) area = (uint16_t *) heap_caps_malloc(480 * pic::AREA_H * 2, MALLOC_CAP_SPIRAM);
  if (!area || !f.done || !f.data) return false;
  uint32_t t0 = esphome::micros();
  Src s{f.data, f.total, 0, 0, 0};
  JDEC jd;
  if (jd_prepare(&jd, jpeg_in, work, sizeof work, &s) != JDR_OK) return false;
  s.ox = std::max(0, (480 - (int) jd.width) / 2), s.oy = std::max(0, (pic::AREA_H - (int) jd.height) / 2);
  for (int i = 0; i < 480 * pic::AREA_H; i++) area[i] = pic::C_BG;
  bool ok = jd_decomp(&jd, jpeg_out, 0) == JDR_OK;
  decode_ms = (esphome::micros() - t0 + 500) / 1000;
  return ok;
}

// ---- playback ----------------------------------------------------------------------------------------
inline int step_ms() { return SPEED_MS[std::max(0, std::min(NSPEED - 1, speed))]; }

inline void show(Year *y, int k) {
  fidx = k, acc = 0;
  area_ok = decode(y->f[k]);
  y->used = ++use_tick;
  dirty = true;
}

inline void pick_next() {
  if (pic::shuffle) {
    if (pic::sh_next < 0 || pic::sh_next == pic::cur) pic::sh_next = pic::shuffle_pick();
    next_slot = pic::sh_next;
  } else {
    next_slot = pic::step_from(pic::cur, 1);
  }
  if (next_slot == pic::cur) next_slot = -1;
}

// The end of the year: on to the next site without saving it as the one to come back to (no flash writes).
inline void advance() {
  int to = next_slot;
  if (to < 0) {  // the only site: play it again
    fidx = -1, holding = false, acc = 0;
    return;
  }
  if (pic::shuffle) {
    pic::sh_prev = pic::cur;
    if (to < pic::MAXSLOT) pic::sh_seen[to] = 1;
  }
  pic::cur = to;
  if (pic::shuffle) pic::sh_next = pic::shuffle_pick();
  pic::dirty = true;
}

inline void tick() {
  uint32_t now = esphome::millis(), d = std::min<uint32_t>(now - last_ms, 1000);
  last_ms = now;
  if (pic::cur != play_slot) {
    play_slot = pic::cur, fidx = -1, area_ok = false, holding = false, acc = 0, dirty = true;
  }
  pick_next();
  Year *y = find(pic::cur);
  if (!y || y->n == 0) return;
  if (fidx < 0) {
    int got = 0;
    for (int k = 0; k < y->n; k++) got += y->f[k].done;
    if (got != last_progress) last_progress = got, dirty = true;
    acc += d;
    if (y->f[0].done) {
      show(y, 0);
    } else if (acc > WAIT_MS) {
      for (int k = 1; k < y->n; k++)
        if (y->f[k].done) { show(y, k); break; }
    }
    return;
  }
  if (pic::view != 0) return;  // paused while the card or the picker is open
  acc += d;
  if (!holding) {
    if (acc < (uint32_t) step_ms()) return;
    int k = fidx + 1;
    if (k >= y->n) {
      holding = true, acc = 0;
      return;
    }
    if (y->f[k].done) {
      show(y, k);
    } else if (acc >= (uint32_t) step_ms() + WAIT_MS) {  // a frame that doesn't come: skip ahead
      for (; k < y->n && !y->f[k].done; k++) {}
      if (k < y->n) show(y, k);
      else holding = true, acc = 0;
    }
    return;
  }
  if (acc < HOLD_MS) return;
  Year *ny = find(next_slot);
  bool ready = next_slot < 0 || (ny && ny->n && ny->f[0].done);
  if (ready || acc >= HOLD_MS + 20000) advance();
}

// ---- drawing -----------------------------------------------------------------------------------------
inline void day_str(uint32_t unix, char *b, size_t n, bool year) {  // "MAR 12" or "MAR 12 2026"
  char full[24];
  pic::date_str(unix, full, sizeof full);
  if (year) { snprintf(b, n, "%s", full); return; }
  char *sp = strrchr(full, ' ');
  if (sp) *sp = 0;
  snprintf(b, n, "%s", full);
}

inline void draw_curve(const Year *y) {
  uint16_t fill = px::rgb(34, 72, 40), line = px::rgb(126, 214, 112), ahead = px::rgb(52, 62, 58);
  uint16_t dot = px::rgb(240, 244, 220), tick = px::rgb(84, 94, 90);
  int n = y->n, known = 0;
  for (int k = 0; k < n; k++) known += y->f[k].gcc != 255;
  int cur_x = SP_L + (n > 1 ? std::max(0, fidx) * (SP_W - 1) / (n - 1) : 0), bot = SP_T + SP_H - 1;
  for (int k = 1; k < n; k++) {  // month starts as ticks under the curve
    char a[24], b[24];
    pic::date_str(y->f[k - 1].date, a, sizeof a), pic::date_str(y->f[k].date, b, sizeof b);
    if (strncmp(a, b, 3)) px::rect(SP_L + k * (SP_W - 1) / (n - 1), bot + 2, 1, 2, tick);
  }
  if (n < 2 || known * 2 < n) {  // no greenness to show: a line through the year with a marker
    px::hline(SP_L, SP_T + SP_H / 2, SP_W, ahead);
    if (fidx >= 0) px::hline(SP_L, SP_T + SP_H / 2, cur_x - SP_L + 1, line), px::rect(cur_x - 1, SP_T + 4, 3, SP_H - 8, dot);
    return;
  }
  int prev = -1;
  for (int x = 0; x < SP_W; x++) {  // the value at each column, from the nearest known frames on either side
    float pos = (float) x * (n - 1) / (SP_W - 1);
    int a = (int) pos, b = std::min(n - 1, a + 1);
    while (a > 0 && y->f[a].gcc == 255) a--;
    while (b < n - 1 && y->f[b].gcc == 255) b++;
    int ga = y->f[a].gcc, gb = y->f[b].gcc;
    if (ga == 255) ga = gb;
    if (gb == 255) gb = ga;
    float t = b > a ? (pos - a) / (b - a) : 0, g = ga + (gb - ga) * std::max(0.0f, std::min(1.0f, t));
    int yy = bot - (int) (g * (SP_H - 1) / 254.0f + 0.5f);
    int X = SP_L + x;
    if (fidx >= 0 && X <= cur_x) {
      px::rect(X, yy, 1, bot - yy + 1, fill);
      px::rect(X, std::min(yy, prev < 0 ? yy : prev), 1, std::abs(yy - (prev < 0 ? yy : prev)) + 2, line);
    } else {
      px::rect(X, std::min(yy, prev < 0 ? yy : prev), 1, std::abs(yy - (prev < 0 ? yy : prev)) + 1, ahead);
    }
    prev = yy;
  }
  if (fidx >= 0) {
    int g = y->f[fidx].gcc;
    if (g != 255) {
      int yy = bot - g * (SP_H - 1) / 254;
      px::rect(cur_x - 1, yy - 1, 3, 3, dot);
    }
  }
}

inline void draw_strip() {
  px::rect(0, pic::STRIP_Y, 480, 32, pic::C_STRIP);
  px::hline(0, pic::STRIP_Y, 480, pic::C_RULE);
  const Year *y = find(pic::cur);
  char right[24] = "";
  if (y && fidx >= 0) day_str(y->f[fidx].date, right, sizeof right, false);
  if (right[0]) px::text(468 - px::text_width(right, 2), pic::STRIP_Y + 10, right, pic::C_TXT, 2);
  if (y && y->n) draw_curve(y);
  bool known = pic::slots && pic::cur < pic::count && pic::slots[pic::cur].known;
  pic::text_fit(12, pic::STRIP_Y + 10, known ? pic::slots[pic::cur].name : pic::title, pic::C_TXT, 2, SP_L - 12 - 12);
}

inline void draw_placeholder() {
  px::rect(0, 0, 480, pic::AREA_H, pic::C_BG);
  if (!pic::pc_seen) {
    px::text_center(240, pic::AREA_H / 2 - 10, "WAITING FOR PC", pic::C_FAINT, 3);
    return;
  }
  if (pic::view == 1) return;
  const Year *y = find(pic::cur);
  char b[40];
  px::text_center(240, pic::AREA_H / 2 - 22, "LOADING THE YEAR", pic::C_FAINT, 3);
  if (y && y->n) {
    int got = 0;
    for (int k = 0; k < y->n; k++) got += y->f[k].done;
    snprintf(b, sizeof b, "%d OF %d WEEKS", got, y->n);
    px::text_center(240, pic::AREA_H / 2 + 12, b, pic::C_FAINT, 2);
  }
}

// picture.h's card with two rows filled in here: A, the frame's date, and Z, the season there then.
inline void draw_card() {
  if (!pic::slots || pic::cur >= pic::count) return;
  const pic::Slot &s = pic::slots[pic::cur];
  const Year *y = find(pic::cur);
  const Frame *f = (y && fidx >= 0) ? &y->f[fidx] : nullptr;
  int hgt = 20;
  for (int i = 0; i < s.nl; i++) hgt += pic::line_h(s.kind[i]);
  if (!s.nl) hgt += 20;
  hgt = std::min(hgt, pic::AREA_H);
  int y0 = pic::AREA_H - hgt;
  px::rect(0, y0, 480, hgt, pic::C_CARD);
  px::hline(0, y0, 480, pic::C_RULE);
  int yy = y0 + 12;
  if (!s.nl) px::text(16, yy, s.known ? s.name : "NO CAPTION YET", pic::C_DIM, 2);
  for (int i = 0; i < s.nl && yy < pic::AREA_H - 14; i++) {
    char k = s.kind[i], b[48];
    if (k == 'T') {
      pic::text_fit(16, yy, s.line[i], pic::C_TXT, 3, 448);
    } else if (k == 'A') {
      char d[24];
      if (f) day_str(f->date, d, sizeof d, true), snprintf(b, sizeof b, "MIDDAY, %s", d);
      else snprintf(b, sizeof b, "LOADING");
      pic::text_fit(16, yy, b, pic::C_TXT, 2, 448);
    } else if (k == 'Z') {
      pic::text_fit(16, yy, f ? f->season : "", pic::C_TXT, 2, 448);
    } else {
      uint16_t c = k == 'S' ? pic::C_DIM : (k == 'C' ? pic::C_FAINT : pic::C_TXT);
      pic::text_fit(16, yy, s.line[i], c, 2, 448);
    }
    yy += pic::line_h(k);
  }
}

// The groups page's last two cells, drawn over picture.h's: SHUFFLE (on or off) and SPEED.
inline bool cell_xy(int k, int &x, int &y) {
  if (k / 14 != pic::pk_page) return false;
  int r = (k % 14) / 2, c = k % 2;
  x = c * 240 + 3, y = r * 60 + 3;
  return true;
}
inline void draw_cells() {
  if (pic::pk_level != 0) return;
  uint16_t txt = px::rgb(230, 230, 224), dim = px::rgb(150, 156, 168), faint = px::rgb(110, 116, 128);
  int x, y;
  char b[24];
  if (cell_xy(pic::ngroups, x, y)) {
    pic::cell_frame(x, y, pic::shuffle);
    px::rect(x + 6, y + 6, 6, 42, pic::shuffle ? txt : faint);
    pic::text_fit(x + 20, y + 10, "SHUFFLE", txt, 2, 204);
    pic::text_fit(x + 20, y + 32, pic::shuffle ? "RANDOM SITES" : "OFF", dim, 2, 204);
  }
  if (cell_xy(pic::ngroups + 1, x, y)) {
    pic::cell_frame(x, y, false);
    px::rect(x + 6, y + 6, 6, 42, faint);
    pic::text_fit(x + 20, y + 10, "SPEED", txt, 2, 204);
    snprintf(b, sizeof b, "%s, %d.%d S", SPEED_NAME[speed], SPEED_MS[speed] / 1000, SPEED_MS[speed] / 100 % 10);
    pic::text_fit(x + 20, y + 32, b, dim, 2, 204);
  }
}

inline void picker_tap(int tx, int ty) {
  int r = ty / 60, c = std::min(1, tx / 240), k = pic::pk_page * 14 + r * 2 + c;
  if (pic::pk_level == 0 && r < 7 && k == pic::ngroups) {
    pic::sh_secs = 60;
    pic::shuffle_set(!pic::shuffle);  // saves it; the next site is chosen again
    pic::dirty = true;
    return;
  }
  if (pic::pk_level == 0 && r < 7 && k == pic::ngroups + 1) {
    speed = (speed + 1) % NSPEED;
    uint8_t v = (uint8_t) speed;
    speed_pref.save(&v);
    pic::dirty = true;
    return;
  }
  pic::picker_tap(tx, ty);
}

inline void compose() {
  if (pic::view == 3) {
    pic::draw_picker();
    draw_cells();
    return;
  }
  if (area_ok && fidx >= 0) memcpy(px::buf, area, 480 * pic::AREA_H * 2);
  else draw_placeholder();
  if (pic::view == 1) draw_card();
  draw_strip();
}

// ---- data from the PC --------------------------------------------------------------------------------
inline void line(const std::string &ln) {
  if (ln.size() > 2 && ln[0] == 'y') {
    std::string f[8];
    int n = px::split(ln, f, 8);
    if (f[0] == "y" && n >= 4) year_begin(atoi(f[1].c_str()), pic::parse_hex(f[2]), atoi(f[3].c_str()));
    else if (f[0] == "yf" && n >= 7)
      year_frame(atoi(f[1].c_str()), atoi(f[2].c_str()), pic::parse_hex(f[3]), strtoul(f[4].c_str(), nullptr, 10),
                 atoi(f[5].c_str()), f[6]);
    else if (f[0] == "ye") finish_old();
    return;
  }
  pic::line(ln);
}

inline void update(const std::string &data) {
  if (!pic::pc_seen) dirty = true;
  pic::pc_seen = true;
  if (data.size() > 2 && data[0] == 'j' && data[1] == '\t') {
    size_t nl = data.find('\n');
    if (nl != std::string::npos) chunk(data.substr(0, nl), data.data() + nl + 1, data.size() - nl - 1);
    return;
  }
  size_t s = 0;
  while (s < data.size()) {
    size_t e = data.find('\n', s);
    if (e == std::string::npos) e = data.size();
    if (e > s) line(data.substr(s, e - s));
    s = e + 1;
  }
  dirty = true;  // a name or caption may have changed
}

// What the screen shows and holds, for the PC: "cur f<frame> n<next> d<decode ms> k<free KB> [p]
// s<slot>:<yid>:<frames held, one bit each, hex> ...".
inline std::string report() {
  char b[320];
  uint32_t mine = 0;
  for (int i = 0; years && i < NYEAR; i++)
    if (years[i].slot >= 0 && (years[i].slot == pic::cur || years[i].slot == next_slot))
      for (int k = 0; k < years[i].n; k++) mine += years[i].f[k].data ? years[i].f[k].total : 0;
  int n = snprintf(b, sizeof b, "%d f%d n%d d%u k%u%s", pic::cur, std::max(0, fidx), next_slot, (unsigned) decode_ms,
                   (unsigned) ((POOL - std::min(POOL, mine)) / 1024), pic::view == 1 ? " p" : "");
  for (int i = 0; years && i < NYEAR && n < (int) sizeof b - 40; i++) {
    const Year &y = years[i];
    if (y.slot < 0 || !y.yid) continue;
    n += snprintf(b + n, sizeof b - n, " s%d:%08x:", y.slot, (unsigned) y.yid);
    for (int k = 0; k < y.n && n < (int) sizeof b - 2; k += 4) {
      int v = 0;
      for (int j = 0; j < 4; j++) v = v << 1 | (k + j < y.n && y.f[k + j].done);
      b[n++] = "0123456789abcdef"[v];
    }
    b[n] = 0;
  }
  return std::string(b);
}

// ---- lifecycle ---------------------------------------------------------------------------------------
inline void init() {
  pic::init("SEASONS", 0x5EA50101u);  // the site on screen uses the key, SHUFFLE key + 1
  speed_pref = esphome::global_preferences->make_preference<uint8_t>(0x5EA50101u + 2, true);
  uint8_t v = 1;
  if (speed_pref.load(&v) && v < NSPEED) speed = v;
  years = (Year *) heap_caps_malloc(sizeof(Year) * NYEAR, MALLOC_CAP_SPIRAM);
  old = (Frame *) heap_caps_malloc(sizeof(Frame) * MAXF, MALLOC_CAP_SPIRAM);
  if (years) for (int i = 0; i < NYEAR; i++) new (&years[i]) Year();
  if (old) for (int i = 0; i < MAXF; i++) new (&old[i]) Frame();
  if (!years || !old) years = nullptr;
  last_ms = esphome::millis();
}

inline void frame() {
  switch (px::poll()) {
    case px::TAP:
      if (pic::view == 3) picker_tap(px::event_x, px::event_y);
      else pic::view = pic::view == 1 ? 0 : 1, dirty = true;
      break;
    case px::SWIPE_LEFT:
      if (pic::view == 3) pic::pk_page = (pic::pk_page + 1) % pic::picker_pages(), dirty = true;
      else if (pic::shuffle) pic::shuffle_go(pic::sh_next >= 0 ? pic::sh_next : pic::shuffle_pick());
      else pic::view = 0, pic::go(pic::step_from(pic::cur, 1));
      break;
    case px::SWIPE_RIGHT:
      if (pic::view == 3) pic::pk_page = (pic::pk_page + pic::picker_pages() - 1) % pic::picker_pages(), dirty = true;
      else if (pic::shuffle && pic::sh_prev >= 0) pic::shuffle_go(pic::sh_prev);
      else pic::view = 0, pic::go(pic::step_from(pic::cur, -1));
      break;
    case px::SWIPE_UP:
      if (pic::view != 3 && pic::ngroups) pic::picker_open(1);
      break;
    case px::HOLD:
      if (pic::view != 3 && pic::ngroups) pic::picker_open(0);
      break;
    case px::SWIPE_DOWN:
      if (pic::view != 0) pic::view = 0, dirty = true;
      break;
    default:
      break;
  }
  tick();
  if (dirty || pic::dirty) {
    dirty = pic::dirty = false;
    compose();
    px::present();
  }
}

}  // namespace seasons
