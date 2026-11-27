// Ticker: one headline at a time, big and readable, with a crawl of the rest along the bottom.
// The PC companion sends headlines through the API action set_news, one per line, tab-separated:
//   urgency  outlet  age_text  headline
// urgency is "normal", "developing" or "breaking". A line "src<TAB>text" names where they came from.
#pragma once

#include <string>
#include <vector>

#include "esphome/core/hal.h"
#include "lvgl.h"

namespace ticker {

static const uint32_t BG = 0x101318, INK = 0xF4F1EA, DIM = 0x9AA0AE, FAINT = 0x596070, RULE = 0x262B36,
                      DEV = 0xF2B35B, BRK = 0xFF6B5E, CALM = 0x7FB7E8;
static const uint32_t DWELL_MS = 14000;

struct Story {
  std::string urgency, outlet, age, headline;
};

inline std::vector<Story> stories;
inline std::string source;
inline int current = 0;
inline uint32_t shown_ms = 0, received_ms = 0;
inline bool dirty = true;

inline lv_obj_t *clock_l, *src_l, *tag_l, *head_l, *meta_l, *crawl_l, *strip, *dots;
inline const lv_font_t *f_head, *f_mid, *f_small;

inline lv_obj_t *box(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  return o;
}

inline lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, uint32_t color, int x, int y, int w) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_pos(l, x, y);
  if (w) lv_obj_set_width(l, w);
  lv_label_set_text(l, "");
  return l;
}

inline uint32_t urgency_color(const std::string &u) {
  if (u == "breaking") return BRK;
  if (u == "developing") return DEV;
  return CALM;
}

inline void next_story(lv_event_t *e) {
  if (stories.empty()) return;
  current = (current + 1) % stories.size();
  shown_ms = esphome::millis();
  dirty = true;
}

inline void build(const lv_font_t *head, const lv_font_t *mid, const lv_font_t *small) {
  f_head = head; f_mid = mid; f_small = small;
  lv_obj_t *scr = lv_screen_active();
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(scr, lv_color_hex(BG), 0);
  lv_obj_add_flag(scr, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(scr, next_story, LV_EVENT_CLICKED, nullptr);

  strip = box(scr);
  lv_obj_set_pos(strip, 0, 0);
  lv_obj_set_size(strip, 480, 6);
  lv_obj_set_style_bg_opa(strip, LV_OPA_COVER, 0);

  src_l = text(scr, f_small, FAINT, 24, 22, 300);
  clock_l = text(scr, f_mid, DIM, 330, 18, 126);
  lv_obj_set_style_text_align(clock_l, LV_TEXT_ALIGN_RIGHT, 0);

  tag_l = text(scr, f_small, DEV, 24, 74, 432);
  head_l = text(scr, f_head, INK, 24, 102, 432);
  lv_label_set_long_mode(head_l, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_style_text_line_space(head_l, 4, 0);
  meta_l = text(scr, f_small, DIM, 24, 352, 432);

  dots = text(scr, f_small, FAINT, 24, 382, 432);

  lv_obj_t *rule = box(scr);
  lv_obj_set_pos(rule, 0, 418);
  lv_obj_set_size(rule, 480, 1);
  lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(rule, lv_color_hex(RULE), 0);
  crawl_l = text(scr, f_mid, DIM, 0, 432, 480);
  lv_label_set_long_mode(crawl_l, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
  lv_obj_set_style_anim_duration(crawl_l, lv_anim_speed(30), 0);  // pixels per second
}

inline void update(const std::string &data) {
  std::string keep = current < (int) stories.size() ? stories[current].headline : "";
  stories.clear();
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    std::vector<std::string> f;
    size_t s = 0;
    while (true) {
      size_t t = line.find('\t', s);
      f.push_back(line.substr(s, t == std::string::npos ? std::string::npos : t - s));
      if (t == std::string::npos) break;
      s = t + 1;
    }
    if (f.size() == 2 && f[0] == "src") source = f[1];
    else if (f.size() >= 4) stories.push_back({f[0], f[1], f[2], f[3]});
  }
  current = 0;
  for (size_t i = 0; i < stories.size(); i++)
    if (stories[i].headline == keep) current = i;  // stay on the story being read
  received_ms = esphome::millis();
  dirty = true;

  std::string crawl;
  for (size_t i = 0; i < stories.size(); i++) {
    if (i) crawl += "     \xC2\xB7     ";
    crawl += stories[i].headline;
  }
  lv_label_set_text(crawl_l, crawl.empty() ? " " : crawl.c_str());
}

inline void render() {
  dirty = false;
  if (stories.empty()) {
    lv_label_set_text(tag_l, "");
    lv_label_set_text(head_l, "Waiting for headlines from the PC...");
    lv_label_set_text(meta_l, "");
    lv_label_set_text(dots, "");
    lv_obj_set_style_bg_color(strip, lv_color_hex(FAINT), 0);
    return;
  }
  const Story &s = stories[current];
  uint32_t c = urgency_color(s.urgency);
  lv_obj_set_style_bg_color(strip, lv_color_hex(c), 0);
  lv_label_set_text(tag_l, s.urgency == "normal" ? "" : (s.urgency == "breaking" ? "BREAKING" : "DEVELOPING"));
  lv_obj_set_style_text_color(tag_l, lv_color_hex(c), 0);
  lv_label_set_text(head_l, s.headline.c_str());
  std::string meta = s.outlet;
  if (!s.age.empty()) meta += (meta.empty() ? "" : "  \xC2\xB7  ") + s.age;
  lv_label_set_text(meta_l, meta.c_str());
  std::string d = std::to_string(current + 1) + " / " + std::to_string(stories.size());
  lv_label_set_text(dots, d.c_str());
  lv_label_set_text(src_l, source.c_str());
}

inline void tick() {
  uint32_t now = esphome::millis();
  if (!stories.empty() && now - shown_ms > DWELL_MS) {
    current = (current + 1) % stories.size();
    shown_ms = now;
    dirty = true;
  }
  if (dirty) render();
}

inline void second(bool valid, int h, int m) {
  char b[12] = "--:--";
  if (valid) snprintf(b, sizeof b, "%d:%02d", h % 12 == 0 ? 12 : h % 12, m);
  lv_label_set_text(clock_l, b);
  if (received_ms && esphome::millis() - received_ms > 600000 && source.find("offline") == std::string::npos)
    lv_label_set_text(src_l, "PC companion is offline");
}

}  // namespace ticker
