// Desk: clock, weather, next event, today's list, agent strip, focus timer, door camera.
// The PC companion sends everything as text through the API action set_desk, one line per
// item, tab-separated. First field is the line type:
//   wx     icon  temp  text  hi  lo  is_day
//   next   title  start_epoch  when_text
//   item   done  title  time  overdue
//   agent  src  name  state
//   note   text                 (shown when the dashboard can't be reached, for example)
//   cam    text                 (why the camera can't be shown, empty when it can)
#pragma once

#include <cmath>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "esphome/core/hal.h"
#include "esphome/components/image/image.h"
#include "lvgl.h"

namespace desk {

static const int MAX_ITEMS = 4, MAX_AGENTS = 4;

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
  bool done = false, overdue = false;
  std::string title, time;
};
struct AgentRow {
  std::string src, name, state;
};

inline std::vector<Item> items;
inline std::vector<AgentRow> agent_rows;
inline std::string next_title, next_when, note_text, cam_text;
inline long next_start = 0;
inline uint32_t received_ms = 0;
inline bool have_data = false;
inline long now_epoch = 0;
inline int hour = 12;

// focus timer
inline uint32_t timer_end_ms = 0, timer_total_ms = 0;
inline bool timer_rang = false;
// camera
inline bool cam_open = false, cam_request = false;
inline uint32_t cam_opened_ms = 0;
inline uint32_t touched_ms = 0;

// ---- widgets -------------------------------------------------------------------
inline lv_obj_t *clock_l, *date_l, *wx_icon, *wx_temp, *wx_text;
inline lv_obj_t *next_icon, *next_title_l, *next_when_l;
inline lv_obj_t *item_icon[MAX_ITEMS], *item_text[MAX_ITEMS], *item_time[MAX_ITEMS];
inline lv_obj_t *today_head, *agents_head, *agent_dot[MAX_AGENTS], *agent_text[MAX_AGENTS];
inline lv_obj_t *buttons_row, *timer_row, *timer_left, *timer_fill, *timer_stop;
inline lv_obj_t *ring_overlay, *ring_text, *ring_sub;
inline lv_obj_t *cam_overlay, *cam_img_w, *cam_msg, *cam_title;

// ---- helpers -------------------------------------------------------------------
inline lv_obj_t *box(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  return o;
}

inline lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, uint32_t color, int x, int y, int w = 0,
                      lv_text_align_t align = LV_TEXT_ALIGN_LEFT) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_style_text_align(l, align, 0);
  if (w) {
    lv_obj_set_width(l, w);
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
  if (state == "oops") return "hit an error";
  if (state == "done") return "done";
  if (state == "unread") return "unread";
  if (state == "quiet") return "quiet";
  return "ready";
}

// ---- actions -----------------------------------------------------------------------
inline void start_timer(int minutes) {
  timer_total_ms = minutes * 60000u;
  timer_end_ms = esphome::millis() + timer_total_ms;
  timer_rang = false;
}

inline void stop_timer() {
  timer_end_ms = 0;
  timer_rang = false;
}

inline void timer_clicked(lv_event_t *e) { start_timer((int) (intptr_t) lv_event_get_user_data(e)); }
inline void stop_clicked(lv_event_t *e) { stop_timer(); }
inline void ring_clicked(lv_event_t *e) { stop_timer(); }

inline void camera_clicked(lv_event_t *e) {
  cam_open = true;
  cam_request = true;
  cam_opened_ms = esphome::millis();
  lv_image_set_src(cam_img_w, (const void *) nullptr);
  set_text(cam_msg, "Asking the camera...");
  show(cam_msg, true);
  show(cam_overlay, true);
}

inline void camera_close(lv_event_t *e) {
  cam_open = false;
  show(cam_overlay, false);
}

inline void screen_pressed(lv_event_t *e) { touched_ms = esphome::millis(); }

// Called from YAML when the online image finishes or fails.
inline void camera_ready(esphome::image::Image *img) {
  if (!cam_open) return;
  lv_image_set_src(cam_img_w, img->get_lv_image_dsc());
  show(cam_msg, false);
}

inline void camera_failed() {
  if (!cam_open) return;
  set_text(cam_msg, cam_text.empty() ? std::string("Camera didn't answer") : cam_text);
  show(cam_msg, true);
}

// ---- building ------------------------------------------------------------------------
inline lv_obj_t *pill(lv_obj_t *parent, int x, int w, const char *icon, const char *label, lv_event_cb_t cb,
                      void *data) {
  lv_obj_t *b = box(parent);
  lv_obj_set_pos(b, x, 0);
  lv_obj_set_size(b, w, 56);
  lv_obj_set_style_radius(b, 16, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(PANEL), 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(LINE), LV_STATE_PRESSED);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
  // icon and label side by side, centred as a pair
  lv_obj_t *i = text(b, F.icon_small, ACCENT, 0, 0);
  lv_label_set_text(i, icon);
  lv_obj_t *t = text(b, F.mid, INK, 0, 0);
  lv_label_set_text(t, label);
  int x0 = w / 2 - (strlen(label) > 2 ? 44 : 32);
  lv_obj_set_pos(i, x0, (56 - lv_font_get_line_height(F.icon_small)) / 2);
  lv_obj_set_pos(t, x0 + 32, (56 - lv_font_get_line_height(F.mid)) / 2);
  return b;
}

inline void build(Fonts fonts) {
  F = fonts;
  lv_obj_t *scr = lv_screen_active();
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(scr, lv_color_hex(BG), 0);
  lv_obj_add_event_cb(scr, screen_pressed, LV_EVENT_PRESSED, nullptr);

  // clock and weather
  clock_l = text(scr, F.clock, INK, 20, 6);
  date_l = text(scr, F.small, DIM, 24, 92);
  wx_icon = text(scr, F.icon, ACCENT, 300, 14);
  wx_temp = text(scr, F.big, INK, 356, 18, 104, LV_TEXT_ALIGN_RIGHT);
  wx_text = text(scr, F.small, DIM, 220, 70, 240, LV_TEXT_ALIGN_RIGHT);

  lv_obj_t *rule = box(scr);
  lv_obj_set_pos(rule, 20, 126);
  lv_obj_set_size(rule, 440, 1);
  lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(rule, lv_color_hex(LINE), 0);

  // next event
  next_icon = text(scr, F.icon_small, ACCENT, 20, 140);
  lv_label_set_text(next_icon, I_EVENT);
  next_title_l = text(scr, F.mid, INK, 56, 138, 404);
  next_when_l = text(scr, F.small, DIM, 56, 170, 404);

  // today
  today_head = text(scr, F.small, FAINT, 20, 204);
  lv_label_set_text(today_head, "TODAY");
  for (int i = 0; i < MAX_ITEMS; i++) {
    int y = 228 + i * 30;
    item_icon[i] = text(scr, F.icon_small, DIM, 20, y);
    item_text[i] = text(scr, F.small, INK, 52, y + 2, 330);
    item_time[i] = text(scr, F.small, DIM, 380, y + 2, 80, LV_TEXT_ALIGN_RIGHT);
  }

  // agents
  agents_head = text(scr, F.small, FAINT, 20, 350);
  lv_label_set_text(agents_head, "AGENTS");
  for (int i = 0; i < MAX_AGENTS; i++) {
    int x = 20 + (i % 2) * 222, y = 372 + (i / 2) * 22;
    agent_dot[i] = box(scr);
    lv_obj_set_pos(agent_dot[i], x, y + 7);
    lv_obj_set_size(agent_dot[i], 8, 8);
    lv_obj_set_style_radius(agent_dot[i], 4, 0);
    lv_obj_set_style_bg_opa(agent_dot[i], LV_OPA_COVER, 0);
    agent_text[i] = text(scr, F.small, INK, x + 14, y, 200);
  }

  // buttons
  buttons_row = box(scr);
  lv_obj_set_pos(buttons_row, 20, 414);
  lv_obj_set_size(buttons_row, 440, 56);
  pill(buttons_row, 0, 100, I_TIMER, "5", timer_clicked, (void *) 5);
  pill(buttons_row, 110, 100, I_TIMER, "25", timer_clicked, (void *) 25);
  pill(buttons_row, 220, 100, I_TIMER, "50", timer_clicked, (void *) 50);
  pill(buttons_row, 330, 110, I_CAMERA, "Door", camera_clicked, nullptr);

  // running timer
  timer_row = box(scr);
  lv_obj_set_pos(timer_row, 20, 414);
  lv_obj_set_size(timer_row, 440, 56);
  lv_obj_set_style_radius(timer_row, 16, 0);
  lv_obj_set_style_bg_opa(timer_row, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(timer_row, lv_color_hex(PANEL), 0);
  lv_obj_set_style_clip_corner(timer_row, true, 0);
  timer_fill = box(timer_row);
  lv_obj_set_pos(timer_fill, 0, 0);
  lv_obj_set_size(timer_fill, 0, 56);
  lv_obj_set_style_bg_opa(timer_fill, LV_OPA_40, 0);
  lv_obj_set_style_bg_color(timer_fill, lv_color_hex(ACCENT), 0);
  lv_obj_t *ti = text(timer_row, F.icon_small, ACCENT, 16, 13);
  lv_label_set_text(ti, I_TIMER);
  timer_left = text(timer_row, F.mid, INK, 52, 12);
  timer_stop = box(timer_row);
  lv_obj_set_pos(timer_stop, 330, 0);
  lv_obj_set_size(timer_stop, 110, 56);
  lv_obj_add_flag(timer_stop, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(timer_stop, stop_clicked, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *st = text(timer_stop, F.mid, DIM, 0, 12, 110, LV_TEXT_ALIGN_CENTER);
  lv_label_set_text(st, "Stop");
  show(timer_row, false);

  // timer finished
  ring_overlay = box(scr);
  lv_obj_set_size(ring_overlay, 480, 480);
  lv_obj_set_style_bg_opa(ring_overlay, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(ring_overlay, lv_color_hex(ACCENT), 0);
  lv_obj_add_flag(ring_overlay, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(ring_overlay, ring_clicked, LV_EVENT_CLICKED, nullptr);
  ring_text = text(ring_overlay, F.big, BG, 0, 190, 480, LV_TEXT_ALIGN_CENTER);
  lv_label_set_text(ring_text, "Time's up");
  ring_sub = text(ring_overlay, F.small, BG, 0, 240, 480, LV_TEXT_ALIGN_CENTER);
  lv_label_set_text(ring_sub, "tap to dismiss");
  show(ring_overlay, false);

  // camera
  cam_overlay = box(scr);
  lv_obj_set_size(cam_overlay, 480, 480);
  lv_obj_set_style_bg_opa(cam_overlay, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(cam_overlay, lv_color_hex(0x000000), 0);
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
  lv_obj_t *hint = text(cam_overlay, F.small, FAINT, 0, 440, 480, LV_TEXT_ALIGN_CENTER);
  lv_label_set_text(hint, "tap to close");
  show(cam_overlay, false);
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
  next_title.clear();
  next_when.clear();
  note_text.clear();
  cam_text.clear();
  next_start = 0;
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    auto f = split(data.substr(pos, end - pos));
    pos = end + 1;
    const std::string &k = f[0];
    if (k == "wx" && f.size() >= 7) {
      bool day = f[6] == "1";
      set_text(wx_icon, weather_icon(f[1], day));
      set_text(wx_temp, f[2] + "\xC2\xB0");
      set_text(wx_text, f[3] + "  " + f[4] + "\xC2\xB0 / " + f[5] + "\xC2\xB0");
    } else if (k == "next" && f.size() >= 4) {
      next_title = f[1];
      next_start = atol(f[2].c_str());
      next_when = f[3];
    } else if (k == "item" && f.size() >= 5 && (int) items.size() < MAX_ITEMS) {
      items.push_back({f[1] == "1", f[4] == "1", f[2], f[3]});
    } else if (k == "agent" && f.size() >= 4 && (int) agent_rows.size() < MAX_AGENTS) {
      agent_rows.push_back({f[1], f[2], f[3]});
    } else if (k == "note" && f.size() >= 2) {
      note_text = f[1];
    } else if (k == "cam" && f.size() >= 2) {
      cam_text = f[1];
    }
  }
  have_data = true;
  received_ms = esphome::millis();
}

inline void layout() {
  // next event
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

  // today
  show(today_head, !items.empty());
  for (int i = 0; i < MAX_ITEMS; i++) {
    bool on = i < (int) items.size();
    show(item_icon[i], on);
    show(item_text[i], on);
    show(item_time[i], on);
    if (!on) continue;
    const Item &it = items[i];
    set_text(item_icon[i], it.done ? I_DONE : I_TODO);
    lv_obj_set_style_text_color(item_icon[i], lv_color_hex(it.done ? GOOD : (it.overdue ? ACCENT : DIM)), 0);
    set_text(item_text[i], it.title);
    lv_obj_set_style_text_color(item_text[i], lv_color_hex(it.done ? FAINT : INK), 0);
    set_text(item_time[i], it.time);
    lv_obj_set_style_text_color(item_time[i], lv_color_hex(it.overdue && !it.done ? ACCENT : DIM), 0);
  }

  // agents
  bool any = !agent_rows.empty();
  set_text(agents_head, any ? "AGENTS" : "AGENTS  \xC2\xB7  none running");
  for (int i = 0; i < MAX_AGENTS; i++) {
    bool on = i < (int) agent_rows.size();
    show(agent_dot[i], on);
    show(agent_text[i], on);
    if (!on) continue;
    const AgentRow &a = agent_rows[i];
    lv_obj_set_style_bg_color(agent_dot[i], lv_color_hex(agent_color(a.state)), 0);
    set_text(agent_text[i], a.name + "  " + agent_word(a.state));
    lv_obj_set_style_text_color(agent_text[i], lv_color_hex(a.state == "waiting" ? ACCENT : INK), 0);
  }
}

// Every 200 ms: timer and camera timeout.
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
    int w = (int) (440.0f * (1.0f - (float) left / timer_total_ms));
    lv_obj_set_width(timer_fill, w);
  }
  if (timer_rang) {
    // slow pulse between two warm colours
    bool phase = (now / 700) % 2;
    lv_obj_set_style_bg_color(ring_overlay, lv_color_hex(phase ? ACCENT : 0xE8935A), 0);
    if ((int32_t) (now - timer_end_ms) > 10 * 60000) stop_timer();  // give up after ten minutes
  }
  if (cam_open && now - cam_opened_ms > 60000) camera_close(nullptr);
}

// Every second, from YAML with the SNTP time.
inline void second(bool valid, int h, int m, long epoch, const char *date) {
  if (valid) {
    char b[8];
    int h12 = h % 12 == 0 ? 12 : h % 12;
    snprintf(b, sizeof b, "%d:%02d", h12, m);
    set_text(clock_l, b);
    set_text(date_l, date);
    hour = h;
    now_epoch = epoch;
  } else {
    set_text(clock_l, "--:--");
  }
  if (esphome::millis() - received_ms > 300000 && have_data) note_text = "PC companion is offline";
  layout();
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
