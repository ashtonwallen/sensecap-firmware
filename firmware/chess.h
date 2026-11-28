// Chess: Lichess TV on the desk. The board is big pixel-art pieces, with the last move, check,
// clocks, material and a result banner. Between live games or offline it replays historical games.
// An arrow over the board shows the last move (origin centre to destination centre, knights as an L).
// A LIVE / REPLAY tag above the channel name says whether the game is being played right now.
//
// The PC companion (companion/sensecap/chess.py) sends the whole state through the API action
// set_chess, one tab-separated line per item:
//   label    channel_key  heading  sub              ("blitz", "BLITZ", "Lichess TV")
//            channel_key "classics" = a replayed historical game, anything else = a live game
//   players  wname  wtitle  wsub  bname  btitle  bsub   (sub = rating or year, may be empty)
//   flip     0|1                                    (1 = black at the bottom)
//   pos      fen_board  last_move_uci|-  move_text  check_square|-
//   clock    white_s|-  black_s|-  w|b  running(0|1)
//   result   score  reason                         (empty score = game on)
//   note     text
// Tap the board: next channel. The choice is published as the text sensor "Channel", which the
// companion follows.
#pragma once

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "esphome/core/hal.h"
#include "lvgl.h"

namespace chess {

static const uint32_t BG = 0x16151A, BAR = 0x1E1D24, INK = 0xF2EFE8, DIM = 0xA3A1AB, FAINT = 0x66646E,
                      LIGHT = 0xEAD9B8, DARK = 0xB08763, LM_LIGHT = 0xD6D27A, LM_DARK = 0xB4A845,
                      CHECK = 0xE0574A, TITLE = 0xE8A33D, CLOCK_ON = 0xEDEBE4, CLOCK_OFF = 0x2A2932,
                      LOW = 0xD9493C, ARROW = 0x1F7A2E, LIVE_C = 0x6FCF7F;
static const int ARROW_W = 12, ARROW_HEAD_L = 22, ARROW_HEAD_W = 15, ARROW_OPA = 150;
static const int SQ = 48, BX = 0, BY = 48, SIDE_X = 384;

struct Channel {
  const char *key, *name;
};
static const Channel CHANNELS[] = {{"best", "Top rated"}, {"bullet", "Bullet"},   {"blitz", "Blitz"},
                                   {"rapid", "Rapid"},    {"classical", "Classical"}, {"chess960", "Chess960"},
                                   {"bot", "Bot"},        {"classics", "Classics"}};
static const int N_CHANNELS = sizeof(CHANNELS) / sizeof(CHANNELS[0]);

struct Fonts {
  const lv_font_t *name, *sub, *clock, *move, *big, *coord;
};
// Piece images: index "PNBRQKpnbrqk" (white upper, black lower). Small ones have no king.
struct Images {
  const void *big[12];
  const void *small[12];
};

inline Fonts F;
inline Images IMG;
inline int chan = 0;
inline bool chan_dirty = true;  // publish the channel (boot and taps)

inline char board[64];  // index 0 = a8, 63 = h1 (FEN order); '.' = empty
inline bool flipped = false;
inline int lm_from = -1, lm_to = -1, check_sq = -1;
inline int game_kind = 0;  // 0 unknown, 1 live, 2 replay
inline std::string move_text, label_head, label_sub, note, score, reason;
inline std::string names[2], titles[2], subs[2];  // 0 white, 1 black
inline float clock_s[2] = {-1, -1};
inline int turn = 0;  // 0 white, 1 black
inline bool running = false;
inline uint32_t clock_ms = 0, received_ms = 0;
inline bool dirty = true, waiting = true;

// widgets
inline lv_obj_t *squares[64], *pieces[64];  // by display position (row * 8 + col, top-left first)
inline lv_obj_t *coords_file[8], *coords_rank[8];
inline lv_obj_t *board_obj, *banner, *banner_score, *banner_reason;
struct Bar {
  lv_obj_t *title, *name, *sub, *clock_box, *clock_l, *plus;
  lv_obj_t *mat[9];
};
inline Bar bars[2];  // 0 top, 1 bottom
inline lv_obj_t *head_l, *move_l, *sub_l, *note_l, *kind_l, *arrow_obj;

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

inline lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, uint32_t color, int x, int y, int w = 0,
                      lv_text_align_t align = LV_TEXT_ALIGN_LEFT) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_pos(l, x, y);
  if (w) {
    lv_obj_set_width(l, w);
    lv_obj_set_style_text_align(l, align, 0);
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

inline int piece_index(char c) {
  static const char *order = "PNBRQKpnbrqk";
  for (int i = 0; i < 12; i++)
    if (order[i] == c) return i;
  return -1;
}

inline int square_index(const std::string &s) {  // "e4" -> FEN index
  if (s.size() < 2 || s[0] < 'a' || s[0] > 'h' || s[1] < '1' || s[1] > '8') return -1;
  return (7 - (s[1] - '1')) * 8 + (s[0] - 'a');
}

inline void set_fen(const std::string &fen) {
  int i = 0;
  for (char c : fen) {
    if (c == ' ' || i >= 64) break;
    if (c == '/') continue;
    if (c >= '1' && c <= '8') {
      for (int k = 0; k < c - '0' && i < 64; k++) board[i++] = '.';
    } else if (piece_index(c) >= 0) {
      board[i++] = c;
    }
  }
  while (i < 64) board[i++] = '.';
}

inline void next_channel(lv_event_t *e) {
  chan = (chan + 1) % N_CHANNELS;
  chan_dirty = true;
  label_head = CHANNELS[chan].name;
  label_sub = "";
  note = "Switching...";
  game_kind = 0;
  dirty = true;
}

// Display position of a FEN index.
inline int display_pos(int fen_i) { return flipped ? 63 - fen_i : fen_i; }

// Last-move arrow, drawn over the pieces and blended so they stay readable. The parts never
// overlap, so the blend is even along the whole arrow.
inline void arrow_line(lv_layer_t *layer, float x1, float y1, float x2, float y2) {
  lv_draw_line_dsc_t d;
  lv_draw_line_dsc_init(&d);
  d.color = lv_color_hex(ARROW);
  d.opa = ARROW_OPA;
  d.width = ARROW_W;
  d.p1.x = x1, d.p1.y = y1, d.p2.x = x2, d.p2.y = y2;
  lv_draw_line(layer, &d);
}

inline void draw_arrow(lv_event_t *e) {
  if (lm_from < 0 || lm_to < 0 || lm_from == lm_to) return;
  int from = lm_from, to = lm_to;
  // Castling sent as "king takes rook" leaves the target square empty: point at where the king went.
  if (board[to] == '.' && from / 8 == to / 8) to = (to / 8) * 8 + (to % 8 > from % 8 ? 6 : 2);
  if (from == to) return;
  lv_layer_t *layer = lv_event_get_layer(e);
  lv_area_t a;
  lv_obj_get_coords((lv_obj_t *) lv_event_get_target(e), &a);
  int pf = display_pos(from), pt = display_pos(to);
  float ax = a.x1 + (pf % 8) * SQ + SQ / 2, ay = a.y1 + (pf / 8) * SQ + SQ / 2;
  float bx = a.x1 + (pt % 8) * SQ + SQ / 2, by = a.y1 + (pt / 8) * SQ + SQ / 2;
  int dc = abs(pt % 8 - pf % 8), dr = abs(pt / 8 - pf / 8);
  float ux, uy;  // direction of the last leg
  if ((dc == 1 && dr == 2) || (dc == 2 && dr == 1)) {
    // knight: the long leg first, then turn
    float cx = dr == 2 ? ax : bx, cy = dr == 2 ? by : ay;
    float lx = cx > ax ? 1 : cx < ax ? -1 : 0, ly = cy > ay ? 1 : cy < ay ? -1 : 0;
    ux = bx > cx ? 1 : bx < cx ? -1 : 0, uy = by > cy ? 1 : by < cy ? -1 : 0;
    float h = ARROW_W / 2.0f;
    arrow_line(layer, ax, ay, cx + lx * h, cy + ly * h);
    arrow_line(layer, cx + ux * h, cy + uy * h, bx - ux * ARROW_HEAD_L, by - uy * ARROW_HEAD_L);
  } else {
    float len = sqrtf((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
    ux = (bx - ax) / len, uy = (by - ay) / len;
    arrow_line(layer, ax, ay, bx - ux * ARROW_HEAD_L, by - uy * ARROW_HEAD_L);
  }
  lv_draw_triangle_dsc_t t;
  lv_draw_triangle_dsc_init(&t);
  t.color = lv_color_hex(ARROW);
  t.opa = ARROW_OPA;
  float hx = bx - ux * ARROW_HEAD_L, hy = by - uy * ARROW_HEAD_L;
  t.p[0].x = bx, t.p[0].y = by;
  t.p[1].x = hx - uy * ARROW_HEAD_W, t.p[1].y = hy + ux * ARROW_HEAD_W;
  t.p[2].x = hx + uy * ARROW_HEAD_W, t.p[2].y = hy - ux * ARROW_HEAD_W;
  lv_draw_triangle(layer, &t);
}

inline void build_bar(Bar &b, int y) {
  lv_obj_t *scr = lv_screen_active();
  box(scr, 0, y, 480, 48, BAR);
  b.title = text(scr, F.name, TITLE, 12, y + 11);
  b.name = text(scr, F.name, INK, 12, y + 11);
  b.sub = text(scr, F.sub, DIM, 12, y + 16);
  b.clock_box = box(scr, 360, y + 5, 112, 38, CLOCK_OFF);
  lv_obj_set_style_radius(b.clock_box, 6, 0);
  b.clock_l = text(b.clock_box, F.clock, DIM, 0, 2, 112, LV_TEXT_ALIGN_CENTER);
}

inline void build(Fonts fonts, Images images) {
  F = fonts;
  IMG = images;
  set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR");
  label_head = CHANNELS[chan].name;
  note = "Waiting for the PC";

  lv_obj_t *scr = lv_screen_active();
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(scr, lv_color_hex(BG), 0);

  build_bar(bars[0], 0);
  build_bar(bars[1], 432);

  board_obj = box(scr, BX, BY, SQ * 8, SQ * 8, BG);
  lv_obj_add_flag(board_obj, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(board_obj, next_channel, LV_EVENT_CLICKED, nullptr);
  for (int p = 0; p < 64; p++) {
    int r = p / 8, c = p % 8;
    squares[p] = box(board_obj, c * SQ, r * SQ, SQ, SQ, (r + c) % 2 ? DARK : LIGHT);
    pieces[p] = lv_image_create(board_obj);
    lv_obj_remove_flag(pieces[p], LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(pieces[p], c * SQ, r * SQ);
    show(pieces[p], false);
  }
  arrow_obj = lv_obj_create(board_obj);  // above the pieces, below the coordinates and the banner
  lv_obj_remove_style_all(arrow_obj);
  lv_obj_remove_flag(arrow_obj, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(arrow_obj, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_pos(arrow_obj, 0, 0);
  lv_obj_set_size(arrow_obj, SQ * 8, SQ * 8);
  lv_obj_add_event_cb(arrow_obj, draw_arrow, LV_EVENT_DRAW_MAIN, nullptr);
  for (int i = 0; i < 8; i++) {
    coords_file[i] = text(board_obj, F.coord, LIGHT, i * SQ + SQ - 9, 7 * SQ + SQ - 15);
    coords_rank[i] = text(board_obj, F.coord, LIGHT, 2, i * SQ + 1);
  }

  banner = box(board_obj, 42, 130, 300, 124, BG);
  lv_obj_set_style_bg_opa(banner, 235, 0);
  lv_obj_set_style_radius(banner, 12, 0);
  lv_obj_set_style_border_width(banner, 2, 0);
  lv_obj_set_style_border_color(banner, lv_color_hex(TITLE), 0);
  banner_score = text(banner, F.big, INK, 0, 10, 300, LV_TEXT_ALIGN_CENTER);
  banner_reason = text(banner, F.sub, DIM, 10, 76, 280, LV_TEXT_ALIGN_CENTER);
  lv_label_set_long_mode(banner_reason, LV_LABEL_LONG_MODE_WRAP);
  show(banner, false);

  // side column
  for (int b = 0; b < 2; b++) {
    for (int i = 0; i < 9; i++) {
      bars[b].mat[i] = lv_image_create(scr);
      lv_obj_remove_flag(bars[b].mat[i], LV_OBJ_FLAG_CLICKABLE);
      show(bars[b].mat[i], false);
    }
    bars[b].plus = text(scr, F.sub, DIM, SIDE_X + 8, 0, 80);
  }
  kind_l = text(scr, F.sub, DIM, SIDE_X + 6, 162, 88);
  head_l = text(scr, F.sub, DIM, SIDE_X + 6, 182, 88);
  lv_label_set_long_mode(head_l, LV_LABEL_LONG_MODE_DOTS);
  move_l = text(scr, F.move, INK, SIDE_X + 6, 202, 90);
  lv_label_set_long_mode(move_l, LV_LABEL_LONG_MODE_CLIP);
  sub_l = text(scr, F.sub, FAINT, SIDE_X + 6, 238, 88);
  lv_label_set_long_mode(sub_l, LV_LABEL_LONG_MODE_WRAP);
  note_l = text(scr, F.sub, TITLE, SIDE_X + 6, 0, 88);
  lv_label_set_long_mode(note_l, LV_LABEL_LONG_MODE_WRAP);
}

inline std::string clock_text(float s) {
  if (s < 0) return "";
  char b[16];
  if (s >= 3600) {
    int t = (int) s;
    snprintf(b, sizeof b, "%d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60);
  } else if (s < 10) {
    int tenths = (int) (s * 10);
    snprintf(b, sizeof b, "0:%02d.%d", tenths / 10, tenths % 10);
  } else {
    int t = (int) s;
    snprintf(b, sizeof b, "%d:%02d", t / 60, t % 60);
  }
  return b;
}

inline float clock_now(int side) {
  float s = clock_s[side];
  if (s < 0) return s;
  if (running && side == turn && score.empty()) s -= (esphome::millis() - clock_ms) / 1000.0f;
  return s < 0 ? 0 : s;
}

inline void render_clocks() {
  for (int b = 0; b < 2; b++) {
    int side = (b == 1) != flipped ? 0 : 1;  // bottom is white unless flipped
    float s = clock_now(side);
    Bar &bar = bars[b];
    show(bar.clock_box, s >= 0);
    if (s < 0) continue;
    bool active = running && side == turn && score.empty();
    uint32_t bg = !active ? CLOCK_OFF : (s < 10 ? LOW : CLOCK_ON);
    lv_obj_set_style_bg_color(bar.clock_box, lv_color_hex(bg), 0);
    lv_obj_set_style_text_color(bar.clock_l, lv_color_hex(!active ? DIM : (s < 10 ? INK : BG)), 0);
    set_text(bar.clock_l, clock_text(s));
  }
}

// Material difference, Lichess style: each side lists the opponent pieces it is up, plus points.
inline void render_material() {
  static const char kinds[] = "qrbnp";
  static const int value[] = {9, 5, 3, 3, 1};
  int count[2][5] = {};
  for (int i = 0; i < 64; i++) {
    char c = board[i];
    for (int k = 0; k < 5; k++) {
      if (c == kinds[k] - 32) count[0][k]++;
      if (c == kinds[k]) count[1][k]++;
    }
  }
  int points = 0;
  for (int k = 0; k < 5; k++) points += value[k] * (count[0][k] - count[1][k]);
  for (int b = 0; b < 2; b++) {
    int side = (b == 1) != flipped ? 0 : 1;
    int other = 1 - side;
    Bar &bar = bars[b];
    int n = 0;
    for (int k = 0; k < 5; k++) {
      int up = count[side][k] - count[other][k];
      // show the opponent's piece (what was taken)
      char pc = side == 0 ? kinds[k] : (char) (kinds[k] - 32);
      for (int j = 0; j < up && n < 9; j++, n++) lv_image_set_src(bar.mat[n], IMG.small[piece_index(pc)]);
    }
    int lead = side == 0 ? points : -points;
    int rows = (n + 2) / 3;
    for (int i = 0; i < 9; i++) {
      show(bar.mat[i], i < n);
      if (i >= n) continue;
      int r = i / 3, c = i % 3;
      int y = b == 0 ? 54 + r * 30 : 432 - 34 - (rows - 1 - r) * 30;
      lv_obj_set_pos(bar.mat[i], SIDE_X + 2 + c * 30, y);
    }
    set_text(bar.plus, lead > 0 ? "+" + std::to_string(lead) : "");
    int py = b == 0 ? 56 + rows * 30 : (rows ? 398 - (rows - 1) * 30 - 22 : 404);
    lv_obj_set_pos(bar.plus, SIDE_X + 8, py);
  }
}

inline void render_players() {
  for (int b = 0; b < 2; b++) {
    int side = (b == 1) != flipped ? 0 : 1;
    Bar &bar = bars[b];
    set_text(bar.title, titles[side]);
    set_text(bar.name, names[side].empty() ? (side == 0 ? "White" : "Black") : names[side]);
    set_text(bar.sub, subs[side]);
    lv_obj_update_layout(bar.title);
    int x = 12;
    if (!titles[side].empty()) x += lv_obj_get_width(bar.title) + 8;
    lv_obj_set_x(bar.name, x);
    lv_obj_update_layout(bar.name);
    x += lv_obj_get_width(bar.name) + 10;
    lv_obj_set_x(bar.sub, x);
  }
}

inline void render() {
  dirty = false;
  for (int i = 0; i < 64; i++) {
    int p = display_pos(i);
    int r = p / 8, c = p % 8;
    bool light = (r + c) % 2 == 0;
    uint32_t col = light ? LIGHT : DARK;
    if (i == lm_from || i == lm_to) col = light ? LM_LIGHT : LM_DARK;
    if (i == check_sq) col = CHECK;
    lv_obj_set_style_bg_color(squares[p], lv_color_hex(col), 0);
    int k = piece_index(board[i]);
    if (k >= 0) lv_image_set_src(pieces[p], IMG.big[k]);
    show(pieces[p], k >= 0);
  }
  for (int i = 0; i < 8; i++) {
    char f[2] = {(char) (flipped ? 'h' - i : 'a' + i), 0};
    char r[2] = {(char) (flipped ? '1' + i : '8' - i), 0};
    lv_label_set_text(coords_file[i], f);
    lv_label_set_text(coords_rank[i], r);
    // the coordinate takes the colour of the other square shade
    lv_obj_set_style_text_color(coords_file[i], lv_color_hex(i % 2 == 1 ? DARK : LIGHT), 0);
    lv_obj_set_style_text_color(coords_rank[i], lv_color_hex(i % 2 == 0 ? DARK : LIGHT), 0);
  }
  lv_obj_invalidate(arrow_obj);
  render_players();
  render_material();
  render_clocks();

  set_text(kind_l, game_kind == 1 ? "LIVE" : game_kind == 2 ? "REPLAY" : "");
  lv_obj_set_style_text_color(kind_l, lv_color_hex(game_kind == 1 ? LIVE_C : TITLE), 0);

  set_text(head_l, label_head);
  set_text(move_l, move_text);
  set_text(sub_l, label_sub);
  set_text(note_l, note);
  lv_obj_update_layout(sub_l);
  lv_obj_set_y(note_l, 238 + (label_sub.empty() ? 0 : lv_obj_get_height(sub_l) + 8));

  show(banner, !score.empty());
  set_text(banner_score, score);
  set_text(banner_reason, reason);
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
  bool had_note = false;
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::vector<std::string> f = split(data.substr(pos, end - pos));
    pos = end + 1;
    const std::string &k = f[0];
    size_t n = f.size();
    if (k == "label" && n >= 4) {
      game_kind = f[1] == "classics" ? 2 : 1;
      label_head = f[2];
      label_sub = f[3];
    } else if (k == "players" && n >= 7) {
      names[0] = f[1], titles[0] = f[2], subs[0] = f[3];
      names[1] = f[4], titles[1] = f[5], subs[1] = f[6];
    } else if (k == "flip" && n >= 2) {
      flipped = f[1] == "1";
    } else if (k == "pos" && n >= 5) {
      set_fen(f[1]);
      lm_from = f[2].size() >= 4 ? square_index(f[2].substr(0, 2)) : -1;
      lm_to = f[2].size() >= 4 ? square_index(f[2].substr(2, 2)) : -1;
      move_text = f[3];
      check_sq = square_index(f[4]);
    } else if (k == "clock" && n >= 5) {
      clock_s[0] = f[1] == "-" ? -1 : atof(f[1].c_str());
      clock_s[1] = f[2] == "-" ? -1 : atof(f[2].c_str());
      turn = f[3] == "b" ? 1 : 0;
      running = f[4] == "1";
      clock_ms = esphome::millis();
    } else if (k == "result" && n >= 3) {
      score = f[1];
      reason = f[2];
    } else if (k == "note" && n >= 2) {
      note = f[1];
      had_note = true;
    }
  }
  if (!had_note) note.clear();
  received_ms = esphome::millis();
  waiting = false;
  dirty = true;
}

// Every 100 ms.
inline void tick() {
  if (dirty) render();
  else render_clocks();
}

// Every second.
inline void second() {
  if (!waiting && received_ms && esphome::millis() - received_ms > 180000 && note != "PC companion is offline") {
    note = "PC companion is offline";
    game_kind = 0;
    running = false;
    dirty = true;
  }
}

}  // namespace chess
