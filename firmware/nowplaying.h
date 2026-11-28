// Now Playing: what Spotify is playing, with the album art on a slowly spinning record.
// The PC companion (companion/sensecap/nowplaying.py) sends the whole state through the API action
// set_playing, one tab-separated line per item:
//   state   playing|paused|idle|setup
//   track   title  artist  album  track_id
//   time    progress_ms  duration_ms
//   next    text
//   device  type  name            (type is Spotify's: Computer, Smartphone, Speaker, TV, ...)
//   saved   0|1
//   art     token                 (changes when the cover at http://<pc>:47620/art.jpg changes; "-" = none)
//   color   RRGGBB                (record label)
//   note    text
// Tap the art: save the track to the library. The request is published as the text sensor "Save"
// ("<count> <track_id>"), which the companion follows.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "esphome/components/image/image.h"
#include "esphome/core/hal.h"
#include "lvgl.h"

namespace nowplaying {

static const uint32_t BG = 0x0E0E12, INK = 0xF3F1EC, DIM = 0xA9A7B2, FAINT = 0x6A6874, TRACK = 0x26252D,
                      GREEN = 0x1ED760, VINYL = 0x111114, GROOVE = 0x1F1F25, SHINE = 0xFFFFFF;
static const int ART_X = 20, ART_Y = 18, ART = 264, REC_CX = 318, REC_CY = 150, REC_R = 132;
static const float SPIN_DEG_PER_S = 30.0f;

// MDI glyphs
#define NP_HEART "\U000F02D1"
#define NP_HEART_OUTLINE "\U000F02D5"
#define NP_NEXT "\U000F04AD"
#define NP_NOTE "\U000F0387"

struct Fonts {
  const lv_font_t *title, *mid, *small, *icon, *big_icon;
};

inline Fonts F;
inline std::string state = "waiting", title, artist, album, track_id, next_text, dev_type, dev_name, note;
inline std::string art_token, shown_token;
inline bool saved = false, save_pending = false;
inline uint32_t progress_ms = 0, duration_ms = 0, progress_at = 0, received_ms = 0, pending_at = 0;
inline uint32_t label_color = 0x3A3A44;
inline bool dirty = true, art_request = false, art_ok = false;
inline int save_count = 0;
inline bool save_dirty = false;
inline float angle = 0;

inline lv_obj_t *record, *rec_label, *rec_dot, *shine[2];
inline lv_obj_t *art_w, *art_ph, *art_ph_icon, *heart_badge, *heart_l;
inline lv_obj_t *title_l, *artist_l, *album_l, *bar_bg, *bar_fg, *elapsed_l, *total_l, *mid_l;
inline lv_obj_t *next_icon, *next_l, *dev_icon, *dev_l;

inline lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  return o;
}

inline lv_obj_t *circle(lv_obj_t *parent, int cx, int cy, int r, uint32_t color) {
  lv_obj_t *o = box(parent, cx - r, cy - r, 2 * r, 2 * r, color);
  lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
  return o;
}

inline lv_obj_t *ring(lv_obj_t *parent, int cx, int cy, int r, uint32_t color) {
  lv_obj_t *o = circle(parent, cx, cy, r, color);
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(o, 1, 0);
  lv_obj_set_style_border_color(o, lv_color_hex(color), 0);
  return o;
}

inline lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, uint32_t color, int x, int y, int w = 0,
                      lv_text_align_t align = LV_TEXT_ALIGN_LEFT) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_pos(l, x, y);
  if (w) {
    lv_obj_set_width(l, w);
    lv_obj_set_style_text_align(l, align, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
  }
  lv_label_set_text(l, "");
  return l;
}

inline void show(lv_obj_t *o, bool on) {
  if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

inline void set_text(lv_obj_t *l, const std::string &s) {
  const char *cur = lv_label_get_text(l);
  if (cur && s == cur) return;
  lv_label_set_text(l, s.c_str());
}

inline bool has_track() { return (state == "playing" || state == "paused") && !track_id.empty(); }

inline void art_clicked(lv_event_t *e) {
  if (!has_track() || saved || save_pending) return;
  save_pending = true;
  pending_at = esphome::millis();
  save_count++;
  save_dirty = true;
  dirty = true;
}

inline std::string save_state() { return std::to_string(save_count) + " " + track_id; }

inline lv_obj_t *shine_arc(lv_obj_t *parent) {
  lv_obj_t *a = lv_arc_create(parent);
  int r = REC_R - 16;
  lv_obj_set_size(a, 2 * r, 2 * r);
  lv_obj_set_pos(a, REC_R - r, REC_R - r);
  lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
  lv_arc_set_bg_angles(a, 0, 34);
  lv_obj_set_style_arc_width(a, 52, LV_PART_MAIN);
  lv_obj_set_style_arc_color(a, lv_color_hex(SHINE), LV_PART_MAIN);
  lv_obj_set_style_arc_opa(a, 22, LV_PART_MAIN);
  lv_obj_set_style_arc_rounded(a, false, LV_PART_MAIN);
  lv_obj_set_style_arc_opa(a, LV_OPA_TRANSP, LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(a, LV_OPA_TRANSP, LV_PART_KNOB);
  lv_obj_set_style_pad_all(a, 0, LV_PART_KNOB);
  return a;
}

inline void build(Fonts fonts) {
  F = fonts;
  lv_obj_t *scr = lv_screen_active();
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(scr, lv_color_hex(BG), 0);

  // record
  record = circle(scr, REC_CX, REC_CY, REC_R, VINYL);
  lv_obj_set_style_border_width(record, 2, 0);
  lv_obj_set_style_border_color(record, lv_color_hex(0x2A2A31), 0);
  for (int r : {122, 112, 100, 88, 76, 64}) ring(record, REC_R, REC_R, r, GROOVE);
  shine[0] = shine_arc(record);
  shine[1] = shine_arc(record);
  rec_label = circle(record, REC_R, REC_R, 46, label_color);
  rec_dot = circle(record, REC_R + 30, REC_R, 5, 0x000000);
  lv_obj_set_style_bg_opa(rec_dot, 90, 0);
  circle(record, REC_R, REC_R, 5, BG);

  // art
  art_ph = box(scr, ART_X, ART_Y, ART, ART, 0x1C1B22);
  lv_obj_set_style_radius(art_ph, 4, 0);
  art_ph_icon = text(art_ph, F.big_icon, FAINT, 0, ART / 2 - 24, ART, LV_TEXT_ALIGN_CENTER);
  lv_label_set_text(art_ph_icon, NP_NOTE);
  art_w = lv_image_create(scr);
  lv_obj_set_pos(art_w, ART_X, ART_Y);
  lv_obj_set_size(art_w, ART, ART);
  lv_obj_remove_flag(art_w, LV_OBJ_FLAG_CLICKABLE);
  show(art_w, false);
  // tap target over the art (the image itself may be hidden)
  lv_obj_t *tap = box(scr, ART_X, ART_Y, ART, ART, 0);
  lv_obj_set_style_bg_opa(tap, LV_OPA_TRANSP, 0);
  lv_obj_add_flag(tap, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(tap, art_clicked, LV_EVENT_CLICKED, nullptr);

  heart_badge = circle(scr, ART_X + ART - 30, ART_Y + ART - 30, 22, 0x000000);
  lv_obj_set_style_bg_opa(heart_badge, 170, 0);
  heart_l = text(heart_badge, F.icon, GREEN, 0, 9, 44, LV_TEXT_ALIGN_CENTER);
  show(heart_badge, false);

  // text
  title_l = text(scr, F.title, INK, 20, 294, 440);
  artist_l = text(scr, F.mid, DIM, 20, 332, 440);
  album_l = text(scr, F.small, FAINT, 20, 361, 440);
  bar_bg = box(scr, 20, 392, 440, 6, TRACK);
  lv_obj_set_style_radius(bar_bg, 3, 0);
  bar_fg = box(scr, 20, 392, 0, 6, INK);
  lv_obj_set_style_radius(bar_fg, 3, 0);
  elapsed_l = text(scr, F.small, FAINT, 20, 404);
  total_l = text(scr, F.small, FAINT, 340, 404, 120, LV_TEXT_ALIGN_RIGHT);
  mid_l = text(scr, F.small, DIM, 120, 404, 240, LV_TEXT_ALIGN_CENTER);

  lv_obj_t *rule = box(scr, 20, 432, 440, 1, TRACK);
  (void) rule;
  next_icon = text(scr, F.icon, FAINT, 18, 444);
  lv_label_set_text(next_icon, NP_NEXT);
  next_l = text(scr, F.small, DIM, 46, 447, 238);
  dev_icon = text(scr, F.icon, FAINT, 298, 444);
  dev_l = text(scr, F.small, DIM, 326, 447, 134);
}

inline const char *device_glyph(const std::string &t) {
  if (t == "Smartphone") return "\U000F011C";
  if (t == "Computer") return "\U000F0322";
  if (t == "Speaker" || t == "AVR" || t == "STB" || t == "AudioDongle") return "\U000F04C3";
  if (t == "TV" || t == "CastVideo") return "\U000F0502";
  if (t == "Tablet") return "\U000F04F6";
  if (t == "Automobile") return "\U000F010B";
  if (t == "CastAudio") return "\U000F04C3";
  return "\U000F02CB";  // headphones
}

inline std::string mmss(uint32_t ms) {
  uint32_t s = ms / 1000;
  char b[16];
  if (s >= 3600) snprintf(b, sizeof b, "%u:%02u:%02u", (unsigned) (s / 3600), (unsigned) (s / 60 % 60), (unsigned) (s % 60));
  else snprintf(b, sizeof b, "%u:%02u", (unsigned) (s / 60), (unsigned) (s % 60));
  return b;
}

inline uint32_t progress_now() {
  uint32_t p = progress_ms;
  if (state == "playing") p += esphome::millis() - progress_at;
  return duration_ms && p > duration_ms ? duration_ms : p;
}

inline void render_progress() {
  bool on = has_track() && duration_ms > 0;
  show(bar_bg, on);
  show(bar_fg, on);
  if (!on) return;
  uint32_t p = progress_now();
  int w = (int) (440.0f * p / duration_ms);
  lv_obj_set_width(bar_fg, w < 0 ? 0 : (w > 440 ? 440 : w));
  set_text(elapsed_l, mmss(p));
  set_text(total_l, mmss(duration_ms));
}

inline void render() {
  dirty = false;
  bool track = has_track();
  bool idle = state == "idle";
  bool setup = state == "setup";
  bool waiting = state == "waiting";

  lv_obj_set_style_bg_color(rec_label, lv_color_hex(label_color), 0);

  bool art_shown = art_ok && (track || idle) && art_token != "-";
  show(art_w, art_shown);
  lv_obj_set_style_image_opa(art_w, idle ? 90 : LV_OPA_COVER, 0);
  show(art_ph_icon, !art_shown);

  if (waiting) {
    set_text(title_l, "Waiting for the PC");
    set_text(artist_l, "");
    set_text(album_l, "");
  } else if (setup) {
    set_text(title_l, "Spotify not set up");
    set_text(artist_l, "On the PC:");
    set_text(album_l, "python -m sensecap.nowplaying --login");
  } else if (idle && title.empty()) {
    set_text(title_l, "Nothing playing");
    set_text(artist_l, "");
    set_text(album_l, "");
  } else {
    set_text(title_l, title);
    set_text(artist_l, artist);
    set_text(album_l, album);
  }
  lv_obj_set_style_text_color(title_l, lv_color_hex(idle ? DIM : INK), 0);

  render_progress();
  show(elapsed_l, track && duration_ms > 0);
  show(total_l, track && duration_ms > 0);
  std::string mid;
  if (!note.empty()) mid = note;
  else if (state == "paused") mid = "Paused";
  else if (idle && !title.empty()) mid = "Last played";
  set_text(mid_l, mid);
  lv_obj_set_y(mid_l, track ? 404 : 396);

  show(heart_badge, track && (saved || save_pending));
  set_text(heart_l, saved ? NP_HEART : NP_HEART_OUTLINE);

  bool next_on = track && !next_text.empty();
  show(next_icon, next_on);
  set_text(next_l, next_on ? next_text : "");
  bool dev_on = track && !dev_name.empty();
  show(dev_icon, dev_on);
  if (dev_on) set_text(dev_icon, device_glyph(dev_type));
  set_text(dev_l, dev_on ? dev_name : "");
}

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
  std::string old_track = track_id;
  bool had_note = false;
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::vector<std::string> f = split(data.substr(pos, end - pos));
    pos = end + 1;
    const std::string &k = f[0];
    size_t n = f.size();
    if (k == "state" && n >= 2) state = f[1];
    else if (k == "track" && n >= 5) title = f[1], artist = f[2], album = f[3], track_id = f[4];
    else if (k == "time" && n >= 3) {
      progress_ms = strtoul(f[1].c_str(), nullptr, 10);
      duration_ms = strtoul(f[2].c_str(), nullptr, 10);
      progress_at = esphome::millis();
    } else if (k == "next" && n >= 2) next_text = f[1];
    else if (k == "device" && n >= 3) dev_type = f[1], dev_name = f[2];
    else if (k == "saved" && n >= 2) saved = f[1] == "1";
    else if (k == "art" && n >= 2) art_token = f[1];
    else if (k == "color" && n >= 2) label_color = strtoul(f[1].c_str(), nullptr, 16);
    else if (k == "note" && n >= 2) note = f[1], had_note = true;
  }
  if (!had_note) note.clear();
  if (track_id != old_track || saved) save_pending = false;
  if (art_token != shown_token && art_token != "-" && !art_token.empty()) art_request = true;
  received_ms = esphome::millis();
  dirty = true;
}

// Called from YAML when the online image finishes or fails.
inline void art_ready(esphome::image::Image *img) {
  lv_image_set_src(art_w, (const void *) nullptr);
  lv_image_set_src(art_w, img->get_lv_image_dsc());
  shown_token = art_token;
  art_ok = true;
  dirty = true;
}
inline void art_failed() {
  shown_token = art_token;  // don't retry the same cover in a loop
  art_ok = false;
  dirty = true;
}

// Every 100 ms.
inline void tick() {
  if (state == "playing") {
    angle += SPIN_DEG_PER_S * 0.1f;
    if (angle >= 360) angle -= 360;
    int a = (int) angle;
    lv_arc_set_rotation(shine[0], 300 + a);
    lv_arc_set_rotation(shine[1], 120 + a);
    float rad = angle * 3.14159265f / 180.0f;
    lv_obj_set_pos(rec_dot, REC_R + (int) lroundf(30 * cosf(rad)) - 5, REC_R + (int) lroundf(30 * sinf(rad)) - 5);
  }
  if (save_pending && esphome::millis() - pending_at > 15000) {
    save_pending = false;
    dirty = true;
  }
  if (dirty) render();
  else render_progress();
}

// Every second.
inline void second() {
  if (received_ms && esphome::millis() - received_ms > 120000 && note != "PC companion is offline") {
    note = "PC companion is offline";
    if (state == "playing") {
      progress_ms = progress_now();
      progress_at = esphome::millis();
      state = "paused";
    }
    dirty = true;
  }
}

}  // namespace nowplaying
