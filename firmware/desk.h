// Desk: read-only pages, swiped left/right.
//   Main      clock, weather, next event, today (tasks + upkeep), agent summary, Focus + Door buttons
//   Services  PC load bars and service dots
//   Week      seven days of weather and events
//   Agents    every Claude/Codex session and its state
//   Markets   index and watchlist moves
// The PC companion sends everything as text through the API action set_desk, one line per item,
// tab-separated, first field the line type:
//   wx     icon  temp  text  hi  lo  is_day
//   next   title  start_epoch  when_text
//   item   done  title  time  overdue           (tasks)
//   upkeep name  when  overdue                   (upkeep due soon)
//   agent  src  name  state
//   bar    label  percent  value_text            (Services: PC load)
//   svc    name  status(ok|warn|down|unknown)
//   svcnote text
//   day    label  icon  hi  lo  pop  event1  event2
//   mstat  label
//   idx    name  price  change_pct
//   watch  symbol  price  change_pct
//   note   text                 (shown when the dashboard can't be reached, for example)
//   cam    text                 (why the camera can't be shown, empty when it can)
// Nothing on the screen writes back anywhere; Focus is an on-screen countdown only.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "esphome/core/hal.h"
#include "esphome/components/image/image.h"
#include "lvgl.h"

namespace desk {

static const int MAX_ITEMS = 5, MAX_AGENTS = 10, MAX_BARS = 6, MAX_SVC = 10, MAX_DAYS = 7, MAX_CELLS = 6;
static const int PAGES = 5;
enum { P_MAIN = 0, P_SERVICES, P_WEEK, P_AGENTS, P_MARKETS };
static const char *const PAGE_TITLES[PAGES] = {"", "Services", "Week", "Agents", "Markets"};

struct Fonts {
  const lv_font_t *clock, *big, *mid, *small, *icon, *icon_small;
};
inline Fonts F;

// ---- colours -----------------------------------------------------------------
static const uint32_t BG = 0x14161C, PANEL = 0x1D2029, LINE = 0x2A2E3A, INK = 0xF2EEE6, DIM = 0x9A9FAE,
                      FAINT = 0x5D6272, ACCENT = 0xF2B35B, GOOD = 0x8FD18A, BAD = 0xFF8A80, COOL = 0x8FC8FF;

// ---- icons (Material Design Icons) ------------------------------------------
#define I_SUN "\U000F0599"
#define I_PARTLY "\U000F0595"
#define I_CLOUD "\U000F0590"
#define I_RAIN "\U000F0597"
#define I_POUR "\U000F0596"
#define I_SNOW "\U000F0598"
#define I_FOG "\U000F0591"
#define I_STORM "\U000F0593"
#define I_NIGHT "\U000F0594"
#define I_NIGHT_PARTLY "\U000F0F31"
#define I_TIMER "\U000F051B"
#define I_CAMERA "\U000F0100"
#define I_DONE "\U000F0133"
#define I_TODO "\U000F0130"
#define I_EVENT "\U000F00F0"
#define I_WRENCH "\U000F0AD6"

inline const char *weather_icon(const std::string &name, bool day) {
  if (name == "clear") return day ? I_SUN : I_NIGHT;
  if (name == "partly") return day ? I_PARTLY : I_NIGHT_PARTLY;
  if (name == "fog") return I_FOG;
  if (name == "drizzle") return I_RAIN;
  if (name == "rain") return I_POUR;
  if (name == "snow") return I_SNOW;
  if (name == "storm") return I_STORM;
  return I_CLOUD;
}

// ---- state -------------------------------------------------------------------
struct Item {
  bool done = false, overdue = false, upkeep = false;
  std::string title, time;
};
struct AgentRow {
  std::string src, name, state;
};
struct Bar {
  std::string label, value;
  int pct = 0;
};
struct Svc {
  std::string name, status;
};
struct Day {
  std::string label, icon, hi, lo, pop, ev1, ev2;
};
struct Cell {
  std::string name, price;
  float pct = 0;
};

inline std::vector<Item> items;
inline std::vector<AgentRow> agent_rows;
inline std::vector<Bar> bars;
inline std::vector<Svc> svcs;
inline std::vector<Day> days;
inline std::vector<Cell> idx_cells, watch_cells;
inline std::string next_title, next_when, note_text, cam_text, svc_note, market_status;
inline long next_start = 0;
inline uint32_t received_ms = 0;
inline bool have_data = false;
inline long now_epoch = 0;
inline int hour = 12;
inline int page = P_MAIN;

// focus timer
inline uint32_t timer_end_ms = 0, timer_total_ms = 0;
inline bool timer_rang = false;
// camera
inline bool cam_open = false, cam_request = false;
inline uint32_t cam_opened_ms = 0;
inline uint32_t touched_ms = 0;
// swipe (from the touchscreen triggers in YAML)
inline int swipe_x0 = -1, swipe_y0 = -1, swipe_x = 0, swipe_y = 0;

// ---- widgets -------------------------------------------------------------------
inline lv_obj_t *pages[PAGES], *page_dot[PAGES], *page_clock[PAGES];
// main
inline lv_obj_t *clock_l, *date_l, *wx_icon, *wx_temp, *wx_text;
inline lv_obj_t *next_icon, *next_title_l, *next_when_l;
inline lv_obj_t *item_icon[MAX_ITEMS], *item_text[MAX_ITEMS], *item_time[MAX_ITEMS];
inline lv_obj_t *today_head, *agent_sum;
inline lv_obj_t *buttons_row, *timer_row, *timer_left, *timer_fill, *timer_add, *timer_stop;
inline lv_obj_t *ring_overlay, *ring_text, *ring_sub;
inline lv_obj_t *cam_overlay, *cam_img_w, *cam_msg, *cam_title;
// services
inline lv_obj_t *bar_label[MAX_BARS], *bar_value[MAX_BARS], *bar_track[MAX_BARS], *bar_fill[MAX_BARS];
inline lv_obj_t *svc_head, *svc_dot[MAX_SVC], *svc_name[MAX_SVC], *svc_note_l;
// week
inline lv_obj_t *day_label[MAX_DAYS], *day_icon[MAX_DAYS], *day_temp[MAX_DAYS], *day_ev1[MAX_DAYS],
    *day_ev2[MAX_DAYS], *day_rule[MAX_DAYS];
// agents
inline lv_obj_t *ag_dot[MAX_AGENTS], *ag_name[MAX_AGENTS], *ag_state[MAX_AGENTS], *ag_empty;
// markets
inline lv_obj_t *mkt_status, *idx_head, *watch_head;
inline lv_obj_t *idx_name[MAX_CELLS], *idx_price[MAX_CELLS], *idx_pct[MAX_CELLS];
inline lv_obj_t *watch_name[MAX_CELLS], *watch_price[MAX_CELLS], *watch_pct[MAX_CELLS];
inline lv_obj_t *mkt_empty;

// ---- helpers -------------------------------------------------------------------
inline lv_obj_t *box(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  return o;
}

inline lv_obj_t *filled(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color, int radius = 0) {
  lv_obj_t *o = box(parent);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_radius(o, radius, 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  return o;
}

inline lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, uint32_t color, int x, int y, int w = 0,
                      lv_text_align_t align = LV_TEXT_ALIGN_LEFT) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_style_text_align(l, align, 0);
  if (w) {
    // one line, cut with "..." (dots only apply when the height is fixed)
    lv_obj_set_size(l, w, lv_font_get_line_height(font));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
  }
  lv_obj_set_pos(l, x, y);
  lv_label_set_text(l, "");
  return l;
}

inline void set_text(lv_obj_t *l, const std::string &s) {
  const char *cur = lv_label_get_text(l);
  if (cur == nullptr || s != cur) lv_label_set_text(l, s.c_str());
}

inline void set_color(lv_obj_t *l, uint32_t c) { lv_obj_set_style_text_color(l, lv_color_hex(c), 0); }

inline void show(lv_obj_t *o, bool on) {
  if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

inline std::string mmss(uint32_t ms) {
  uint32_t s = (ms + 999) / 1000;
  char b[16];
  snprintf(b, sizeof b, "%u:%02u", (unsigned) (s / 60), (unsigned) (s % 60));
  return b;
}

inline std::string until(long secs) {
  char b[32];
  if (secs <= 0) return "now";
  if (secs < 3600) snprintf(b, sizeof b, "in %ld min", (secs + 59) / 60);
  else if (secs < 86400) snprintf(b, sizeof b, "in %ldh %02ldm", secs / 3600, secs / 60 % 60);
  else snprintf(b, sizeof b, "in %ld days", secs / 86400);
  return b;
}

inline std::string pct_text(float p) {
  char b[16];
  snprintf(b, sizeof b, "%+.2f%%", p);
  return b;
}

inline uint32_t agent_color(const std::string &state) {
  if (state == "waiting") return ACCENT;
  if (state == "working") return COOL;
  if (state == "oops") return BAD;
  if (state == "done" || state == "unread") return GOOD;
  return FAINT;
}

inline const char *agent_word(const std::string &state) {
  if (state == "waiting") return "needs you";
  if (state == "working") return "working";
  if (state == "oops") return "error";
  if (state == "done") return "done";
  if (state == "unread") return "unread";
  if (state == "quiet") return "quiet";
  return "ready";
}

inline uint32_t svc_color(const std::string &s) {
  if (s == "ok") return GOOD;
  if (s == "warn") return ACCENT;
  if (s == "down") return BAD;
  return FAINT;
}

// ---- pages ---------------------------------------------------------------------------
inline void go(int p) {
  page = (p + PAGES) % PAGES;
  for (int i = 0; i < PAGES; i++) {
    show(pages[i], i == page);
    lv_obj_set_style_bg_color(page_dot[i], lv_color_hex(i == page ? INK : FAINT), 0);
  }
}

inline void touch_down(int x, int y) {
  swipe_x0 = swipe_x = x;
  swipe_y0 = swipe_y = y;
  touched_ms = esphome::millis();
}
inline void touch_move(int x, int y) { swipe_x = x, swipe_y = y; }
inline void touch_up() {
  if (swipe_x0 < 0) return;
  int dx = swipe_x - swipe_x0, dy = swipe_y - swipe_y0;
  swipe_x0 = -1;
  if (cam_open || timer_rang) return;
  if (abs(dx) > 90 && abs(dx) > 2 * abs(dy)) go(page + (dx < 0 ? 1 : -1));
}

// ---- actions -----------------------------------------------------------------------
inline void stop_timer() {
  timer_end_ms = 0;
  timer_rang = false;
}

inline void focus_clicked(lv_event_t *e) {
  timer_total_ms = 25 * 60000u;
  timer_end_ms = esphome::millis() + timer_total_ms;
  timer_rang = false;
}
inline void add_clicked(lv_event_t *e) {
  if (timer_end_ms == 0) return;
  timer_end_ms += 5 * 60000u;
  timer_total_ms += 5 * 60000u;
}
inline void stop_clicked(lv_event_t *e) { stop_timer(); }
inline void ring_clicked(lv_event_t *e) { stop_timer(); }

inline void camera_clicked(lv_event_t *e) {
  cam_open = true;
  cam_request = true;
  cam_opened_ms = esphome::millis();
  lv_image_set_src(cam_img_w, (const void *) nullptr);
  set_text(cam_msg, "Loading...");
  show(cam_msg, true);
  show(cam_overlay, true);
}

inline void camera_close(lv_event_t *e) {
  cam_open = false;
  show(cam_overlay, false);
}

// Called from YAML when the online image finishes or fails.
inline void camera_ready(esphome::image::Image *img) {
  if (!cam_open) return;
  lv_image_set_src(cam_img_w, img->get_lv_image_dsc());
  show(cam_msg, false);
}

inline void camera_failed() {
  if (!cam_open) return;
  set_text(cam_msg, cam_text.empty() ? std::string("Camera unavailable") : cam_text);
  show(cam_msg, true);
}

// ---- building ------------------------------------------------------------------------
inline lv_obj_t *pill(lv_obj_t *parent, int x, int w, const char *icon, const char *label, lv_event_cb_t cb) {
  lv_obj_t *b = box(parent);
  lv_obj_set_pos(b, x, 0);
  lv_obj_set_size(b, w, 56);
  lv_obj_set_style_radius(b, 16, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(PANEL), 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(LINE), LV_STATE_PRESSED);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *i = text(b, F.icon_small, ACCENT, 0, 0);
  lv_label_set_text(i, icon);
  lv_obj_t *t = text(b, F.mid, INK, 0, 0);
  lv_label_set_text(t, label);
  lv_point_t sz;
  lv_text_get_size(&sz, label, F.mid, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  int x0 = (w - (32 + sz.x)) / 2;
  lv_obj_set_pos(i, x0, (56 - lv_font_get_line_height(F.icon_small)) / 2);
  lv_obj_set_pos(t, x0 + 32, (56 - lv_font_get_line_height(F.mid)) / 2);
  return b;
}

inline lv_obj_t *head(lv_obj_t *parent, const char *s, int x, int y) {
  lv_obj_t *l = text(parent, F.small, FAINT, x, y);
  lv_label_set_text(l, s);
  return l;
}

inline void build_main(lv_obj_t *pg) {
  clock_l = text(pg, F.clock, INK, 20, 6);
  date_l = text(pg, F.small, DIM, 24, 92);
  wx_icon = text(pg, F.icon, ACCENT, 300, 14);
  wx_temp = text(pg, F.big, INK, 356, 18, 104, LV_TEXT_ALIGN_RIGHT);
  wx_text = text(pg, F.small, DIM, 220, 70, 240, LV_TEXT_ALIGN_RIGHT);
  filled(pg, 20, 126, 440, 1, LINE);

  next_icon = text(pg, F.icon_small, ACCENT, 20, 140);
  lv_label_set_text(next_icon, I_EVENT);
  next_title_l = text(pg, F.mid, INK, 56, 138, 404);
  next_when_l = text(pg, F.small, DIM, 56, 170, 404);

  today_head = head(pg, "TODAY", 20, 202);
  for (int i = 0; i < MAX_ITEMS; i++) {
    int y = 224 + i * 28;
    item_icon[i] = text(pg, F.icon_small, DIM, 20, y - 2);
    item_text[i] = text(pg, F.small, INK, 52, y + 1, 320);
    item_time[i] = text(pg, F.small, DIM, 372, y + 1, 88, LV_TEXT_ALIGN_RIGHT);
  }
  agent_sum = text(pg, F.small, DIM, 20, 370, 440);

  buttons_row = box(pg);
  lv_obj_set_pos(buttons_row, 20, 404);
  lv_obj_set_size(buttons_row, 440, 56);
  pill(buttons_row, 0, 270, I_TIMER, "Focus", focus_clicked);
  pill(buttons_row, 280, 160, I_CAMERA, "Door", camera_clicked);

  timer_row = filled(pg, 20, 404, 440, 56, PANEL, 16);
  lv_obj_set_style_clip_corner(timer_row, true, 0);
  timer_fill = filled(timer_row, 0, 0, 0, 56, ACCENT);
  lv_obj_set_style_bg_opa(timer_fill, LV_OPA_40, 0);
  lv_obj_t *ti = text(timer_row, F.icon_small, ACCENT, 16, 13);
  lv_label_set_text(ti, I_TIMER);
  timer_left = text(timer_row, F.mid, INK, 52, 12);
  timer_add = box(timer_row);
  lv_obj_set_pos(timer_add, 220, 0);
  lv_obj_set_size(timer_add, 110, 56);
  lv_obj_add_flag(timer_add, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(timer_add, add_clicked, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *at = text(timer_add, F.mid, INK, 0, 12, 110, LV_TEXT_ALIGN_CENTER);
  lv_label_set_text(at, "+5");
  timer_stop = box(timer_row);
  lv_obj_set_pos(timer_stop, 330, 0);
  lv_obj_set_size(timer_stop, 110, 56);
  lv_obj_add_flag(timer_stop, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(timer_stop, stop_clicked, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *st = text(timer_stop, F.mid, DIM, 0, 12, 110, LV_TEXT_ALIGN_CENTER);
  lv_label_set_text(st, "Stop");
  show(timer_row, false);
}

inline void build_services(lv_obj_t *pg) {
  head(pg, "PC", 20, 58);
  for (int i = 0; i < MAX_BARS; i++) {
    int x = 20 + (i % 2) * 228, y = 82 + (i / 2) * 52;
    bar_label[i] = text(pg, F.small, INK, x, y, 120);
    bar_value[i] = text(pg, F.small, DIM, x + 100, y, 112, LV_TEXT_ALIGN_RIGHT);
    bar_track[i] = filled(pg, x, y + 26, 212, 10, LINE, 5);
    bar_fill[i] = filled(bar_track[i], 0, 0, 0, 10, COOL, 5);
  }
  svc_head = head(pg, "SERVICES", 20, 246);
  for (int i = 0; i < MAX_SVC; i++) {
    int x = 20 + (i % 2) * 228, y = 270 + (i / 2) * 30;
    svc_dot[i] = filled(pg, x, y + 6, 10, 10, FAINT, 5);
    svc_name[i] = text(pg, F.small, INK, x + 18, y, 194);
  }
  svc_note_l = text(pg, F.small, FAINT, 20, 424, 440);
  lv_label_set_long_mode(svc_note_l, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_height(svc_note_l, LV_SIZE_CONTENT);
}

inline void build_week(lv_obj_t *pg) {
  for (int i = 0; i < MAX_DAYS; i++) {
    int y = 56 + i * 58;
    day_rule[i] = filled(pg, 20, y, 440, 1, LINE);
    day_label[i] = text(pg, F.mid, INK, 20, y + 14, 84);
    day_icon[i] = text(pg, F.icon_small, ACCENT, 104, y + 13);
    day_temp[i] = text(pg, F.small, DIM, 136, y + 17, 84);
    day_ev1[i] = text(pg, F.small, INK, 222, y + 6, 238);
    day_ev2[i] = text(pg, F.small, DIM, 222, y + 30, 238);
  }
}

inline void build_agents(lv_obj_t *pg) {
  for (int i = 0; i < MAX_AGENTS; i++) {
    int y = 60 + i * 40;
    ag_dot[i] = filled(pg, 20, y + 9, 12, 12, FAINT, 6);
    ag_name[i] = text(pg, F.mid, INK, 44, y, 300);
    ag_state[i] = text(pg, F.small, DIM, 344, y + 4, 116, LV_TEXT_ALIGN_RIGHT);
  }
  ag_empty = text(pg, F.mid, DIM, 20, 200, 440, LV_TEXT_ALIGN_CENTER);
  lv_label_set_text(ag_empty, "No sessions");
}

inline void build_markets(lv_obj_t *pg) {
  mkt_status = text(pg, F.small, DIM, 200, 20, 170, LV_TEXT_ALIGN_RIGHT);
  idx_head = head(pg, "INDEXES", 20, 58);
  watch_head = head(pg, "WATCHLIST", 20, 240);
  for (int i = 0; i < MAX_CELLS; i++) {
    int x = 20 + (i % 2) * 228, y = 82 + (i / 2) * 52;
    idx_name[i] = text(pg, F.small, INK, x, y, 212);
    idx_price[i] = text(pg, F.small, DIM, x, y + 22, 120);
    idx_pct[i] = text(pg, F.small, GOOD, x + 112, y + 22, 100, LV_TEXT_ALIGN_RIGHT);
    y += 182;
    watch_name[i] = text(pg, F.small, INK, x, y, 212);
    watch_price[i] = text(pg, F.small, DIM, x, y + 22, 120);
    watch_pct[i] = text(pg, F.small, GOOD, x + 112, y + 22, 100, LV_TEXT_ALIGN_RIGHT);
  }
  mkt_empty = text(pg, F.mid, DIM, 20, 200, 440, LV_TEXT_ALIGN_CENTER);
  lv_label_set_text(mkt_empty, "No market data");
}

inline void build(Fonts fonts) {
  F = fonts;
  lv_obj_t *scr = lv_screen_active();
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(scr, lv_color_hex(BG), 0);

  for (int i = 0; i < PAGES; i++) {
    pages[i] = box(scr);
    lv_obj_set_size(pages[i], 480, 480);
    if (i != P_MAIN) {
      lv_obj_t *t = text(pages[i], F.mid, INK, 20, 14);
      lv_label_set_text(t, PAGE_TITLES[i]);
      page_clock[i] = text(pages[i], F.small, DIM, 380, 20, 80, LV_TEXT_ALIGN_RIGHT);
    } else {
      page_clock[i] = nullptr;
    }
  }
  build_main(pages[P_MAIN]);
  build_services(pages[P_SERVICES]);
  build_week(pages[P_WEEK]);
  build_agents(pages[P_AGENTS]);
  build_markets(pages[P_MARKETS]);

  for (int i = 0; i < PAGES; i++) page_dot[i] = filled(scr, 240 - PAGES * 8 + i * 16 + 4, 468, 8, 8, FAINT, 4);

  // timer finished
  ring_overlay = filled(scr, 0, 0, 480, 480, ACCENT);
  lv_obj_add_flag(ring_overlay, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(ring_overlay, ring_clicked, LV_EVENT_CLICKED, nullptr);
  ring_text = text(ring_overlay, F.big, BG, 0, 190, 480, LV_TEXT_ALIGN_CENTER);
  lv_label_set_text(ring_text, "Time's up");
  ring_sub = text(ring_overlay, F.small, BG, 0, 240, 480, LV_TEXT_ALIGN_CENTER);
  lv_label_set_text(ring_sub, "tap to dismiss");
  show(ring_overlay, false);

  // camera
  cam_overlay = filled(scr, 0, 0, 480, 480, 0x000000);
  lv_obj_add_flag(cam_overlay, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(cam_overlay, camera_close, LV_EVENT_CLICKED, nullptr);
  cam_img_w = lv_image_create(cam_overlay);
  lv_obj_set_pos(cam_img_w, 0, 60);
  lv_obj_set_size(cam_img_w, 480, 360);
  lv_obj_remove_flag(cam_img_w, LV_OBJ_FLAG_CLICKABLE);
  cam_title = text(cam_overlay, F.mid, INK, 20, 16);
  lv_label_set_text(cam_title, "Door camera");
  cam_msg = text(cam_overlay, F.small, DIM, 20, 228, 440, LV_TEXT_ALIGN_CENTER);
  lv_label_set_long_mode(cam_msg, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_height(cam_msg, LV_SIZE_CONTENT);
  lv_obj_t *hint = text(cam_overlay, F.small, FAINT, 0, 440, 480, LV_TEXT_ALIGN_CENTER);
  lv_label_set_text(hint, "tap to close");
  show(cam_overlay, false);

  go(P_MAIN);
}

// ---- data ---------------------------------------------------------------------------
inline std::vector<std::string> split(const std::string &line) {
  std::vector<std::string> f;
  size_t s = 0;
  while (true) {
    size_t t = line.find('\t', s);
    f.push_back(line.substr(s, t == std::string::npos ? std::string::npos : t - s));
    if (t == std::string::npos) break;
    s = t + 1;
  }
  return f;
}

inline void update(const std::string &data) {
  items.clear();
  agent_rows.clear();
  bars.clear();
  svcs.clear();
  days.clear();
  idx_cells.clear();
  watch_cells.clear();
  next_title.clear();
  next_when.clear();
  note_text.clear();
  cam_text.clear();
  svc_note.clear();
  market_status.clear();
  next_start = 0;
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    auto f = split(data.substr(pos, end - pos));
    pos = end + 1;
    const std::string &k = f[0];
    size_t n = f.size();
    if (k == "wx" && n >= 7) {
      bool day = f[6] == "1";
      set_text(wx_icon, weather_icon(f[1], day));
      set_text(wx_temp, f[2] + "\xC2\xB0");
      set_text(wx_text, f[3] + "  " + f[4] + "\xC2\xB0 / " + f[5] + "\xC2\xB0");
    } else if (k == "next" && n >= 4) {
      next_title = f[1];
      next_start = atol(f[2].c_str());
      next_when = f[3];
    } else if (k == "item" && n >= 5 && (int) items.size() < MAX_ITEMS) {
      items.push_back({f[1] == "1", f[4] == "1", false, f[2], f[3]});
    } else if (k == "upkeep" && n >= 4 && (int) items.size() < MAX_ITEMS) {
      items.push_back({false, f[3] == "1", true, f[1], f[2]});
    } else if (k == "agent" && n >= 4 && (int) agent_rows.size() < MAX_AGENTS) {
      agent_rows.push_back({f[1], f[2], f[3]});
    } else if (k == "bar" && n >= 4 && (int) bars.size() < MAX_BARS) {
      bars.push_back({f[1], f[3], atoi(f[2].c_str())});
    } else if (k == "svc" && n >= 3 && (int) svcs.size() < MAX_SVC) {
      svcs.push_back({f[1], f[2]});
    } else if (k == "svcnote" && n >= 2) {
      svc_note = f[1];
    } else if (k == "day" && n >= 8 && (int) days.size() < MAX_DAYS) {
      days.push_back({f[1], f[2], f[3], f[4], f[5], f[6], f[7]});
    } else if (k == "mstat" && n >= 2) {
      market_status = f[1];
    } else if (k == "idx" && n >= 4 && (int) idx_cells.size() < MAX_CELLS) {
      idx_cells.push_back({f[1], f[2], (float) atof(f[3].c_str())});
    } else if (k == "watch" && n >= 4 && (int) watch_cells.size() < MAX_CELLS) {
      watch_cells.push_back({f[1], f[2], (float) atof(f[3].c_str())});
    } else if (k == "note" && n >= 2) {
      note_text = f[1];
    } else if (k == "cam" && n >= 2) {
      cam_text = f[1];
    }
  }
  have_data = true;
  received_ms = esphome::millis();
}

inline void layout_main() {
  if (!have_data) {
    set_text(next_title_l, "Waiting for the PC...");
    set_text(next_when_l, "");
  } else if (!next_title.empty()) {
    set_text(next_title_l, next_title);
    std::string w = next_when;
    if (next_start > 0 && now_epoch > 0) w = until(next_start - now_epoch) + "  \xC2\xB7  " + next_when;
    set_text(next_when_l, w);
  } else {
    set_text(next_title_l, note_text.empty() ? std::string("Nothing else on the calendar") : note_text);
    set_text(next_when_l, "");
  }

  show(today_head, !items.empty());
  for (int i = 0; i < MAX_ITEMS; i++) {
    bool on = i < (int) items.size();
    show(item_icon[i], on);
    show(item_text[i], on);
    show(item_time[i], on);
    if (!on) continue;
    const Item &it = items[i];
    set_text(item_icon[i], it.upkeep ? I_WRENCH : (it.done ? I_DONE : I_TODO));
    set_color(item_icon[i], it.done ? GOOD : (it.overdue ? ACCENT : DIM));
    set_text(item_text[i], it.title);
    set_color(item_text[i], it.done ? FAINT : INK);
    set_text(item_time[i], it.time);
    set_color(item_time[i], it.overdue && !it.done ? ACCENT : DIM);
  }

  int waiting = 0, working = 0, unread = 0;
  std::string first_waiting;
  for (auto &a : agent_rows) {
    if (a.state == "waiting") {
      if (!waiting++) first_waiting = a.name;
    } else if (a.state == "working") working++;
    else if (a.state == "unread" || a.state == "done") unread++;
  }
  std::string s = "AGENTS  ";
  if (agent_rows.empty()) s += "\xC2\xB7  none";
  if (waiting) s += "\xC2\xB7  " + std::to_string(waiting) + " needs you  ";
  if (working) s += "\xC2\xB7  " + std::to_string(working) + " working  ";
  if (unread) s += "\xC2\xB7  " + std::to_string(unread) + " unread";
  set_text(agent_sum, s);
  set_color(agent_sum, waiting ? ACCENT : DIM);
}

inline void layout_services() {
  for (int i = 0; i < MAX_BARS; i++) {
    bool on = i < (int) bars.size();
    show(bar_label[i], on);
    show(bar_value[i], on);
    show(bar_track[i], on);
    if (!on) continue;
    int p = std::max(0, std::min(100, bars[i].pct));
    set_text(bar_label[i], bars[i].label);
    set_text(bar_value[i], bars[i].value);
    lv_obj_set_width(bar_fill[i], 212 * p / 100);
    lv_obj_set_style_bg_color(bar_fill[i], lv_color_hex(p >= 90 ? BAD : (p >= 75 ? ACCENT : COOL)), 0);
  }
  show(svc_head, !svcs.empty());
  for (int i = 0; i < MAX_SVC; i++) {
    bool on = i < (int) svcs.size();
    show(svc_dot[i], on);
    show(svc_name[i], on);
    if (!on) continue;
    lv_obj_set_style_bg_color(svc_dot[i], lv_color_hex(svc_color(svcs[i].status)), 0);
    set_text(svc_name[i], svcs[i].name);
    set_color(svc_name[i], svcs[i].status == "down" ? BAD : INK);
  }
  set_text(svc_note_l, svc_note);
}

inline void layout_week() {
  for (int i = 0; i < MAX_DAYS; i++) {
    bool on = i < (int) days.size();
    for (lv_obj_t *o : {day_rule[i], day_label[i], day_icon[i], day_temp[i], day_ev1[i], day_ev2[i]}) show(o, on);
    if (!on) continue;
    const Day &d = days[i];
    set_text(day_label[i], d.label);
    set_text(day_icon[i], weather_icon(d.icon, true));
    std::string t = d.hi + "\xC2\xB0 / " + d.lo + "\xC2\xB0";
    set_text(day_temp[i], t);
    set_text(day_ev1[i], d.ev1.empty() ? (d.pop.empty() ? std::string("") : d.pop) : d.ev1);
    set_color(day_ev1[i], d.ev1.empty() ? FAINT : INK);
    set_text(day_ev2[i], d.ev1.empty() ? std::string("") : d.ev2);
  }
}

inline void layout_agents() {
  show(ag_empty, agent_rows.empty());
  for (int i = 0; i < MAX_AGENTS; i++) {
    bool on = i < (int) agent_rows.size();
    show(ag_dot[i], on);
    show(ag_name[i], on);
    show(ag_state[i], on);
    if (!on) continue;
    const AgentRow &a = agent_rows[i];
    lv_obj_set_style_bg_color(ag_dot[i], lv_color_hex(agent_color(a.state)), 0);
    set_text(ag_name[i], a.name);
    set_text(ag_state[i], std::string(a.src == "codex" ? "Codex \xC2\xB7 " : "") + agent_word(a.state));
    set_color(ag_state[i], a.state == "waiting" ? ACCENT : DIM);
  }
}

inline void layout_cells(std::vector<Cell> &cells, lv_obj_t **name, lv_obj_t **price, lv_obj_t **pct) {
  for (int i = 0; i < MAX_CELLS; i++) {
    bool on = i < (int) cells.size();
    show(name[i], on);
    show(price[i], on);
    show(pct[i], on);
    if (!on) continue;
    set_text(name[i], cells[i].name);
    set_text(price[i], cells[i].price);
    set_text(pct[i], pct_text(cells[i].pct));
    set_color(pct[i], cells[i].pct >= 0 ? GOOD : BAD);
  }
}

inline void layout_markets() {
  set_text(mkt_status, market_status);
  bool any = !idx_cells.empty() || !watch_cells.empty();
  show(mkt_empty, !any);
  show(idx_head, !idx_cells.empty());
  show(watch_head, !watch_cells.empty());
  layout_cells(idx_cells, idx_name, idx_price, idx_pct);
  layout_cells(watch_cells, watch_name, watch_price, watch_pct);
}

inline void layout() {
  layout_main();
  layout_services();
  layout_week();
  layout_agents();
  layout_markets();
}

// Every 200 ms: timer, camera timeout, back to Main when idle.
inline void tick() {
  uint32_t now = esphome::millis();
  bool running = timer_end_ms != 0 && !timer_rang;
  if (running && (int32_t) (now - timer_end_ms) >= 0) {
    timer_rang = true;
    running = false;
  }
  show(buttons_row, timer_end_ms == 0);
  show(timer_row, running);
  show(ring_overlay, timer_rang);
  if (running) {
    uint32_t left = timer_end_ms - now;
    set_text(timer_left, mmss(left));
    lv_obj_set_width(timer_fill, (int) (440.0f * (1.0f - (float) left / timer_total_ms)));
  }
  if (timer_rang) {
    bool phase = (now / 700) % 2;
    lv_obj_set_style_bg_color(ring_overlay, lv_color_hex(phase ? ACCENT : 0xE8935A), 0);
    if ((int32_t) (now - timer_end_ms) > 10 * 60000) stop_timer();  // give up after ten minutes
  }
  if (cam_open && now - cam_opened_ms > 60000) camera_close(nullptr);
  if (page != P_MAIN && now - touched_ms > 180000) go(P_MAIN);
}

// Every second, from YAML with the SNTP time.
inline void second(bool valid, int h, int m, long epoch, const char *date) {
  char b[8] = "--:--";
  if (valid) {
    int h12 = h % 12 == 0 ? 12 : h % 12;
    snprintf(b, sizeof b, "%d:%02d", h12, m);
    set_text(date_l, date);
    hour = h;
    now_epoch = epoch;
  }
  set_text(clock_l, b);
  for (int i = 0; i < PAGES; i++)
    if (page_clock[i]) set_text(page_clock[i], b);
  if (esphome::millis() - received_ms > 300000 && have_data) note_text = "PC companion offline";
  layout_main();
}

inline float brightness() {
  uint32_t now = esphome::millis();
  if (timer_rang || cam_open) return 1.0f;
  if (now - touched_ms < 30000 && touched_ms) return 0.8f;
  bool night = hour >= 22 || hour < 7;
  for (auto &a : agent_rows)
    if (a.state == "waiting") return night ? 0.5f : 0.8f;
  return night ? 0.08f : 0.6f;
}

}  // namespace desk
