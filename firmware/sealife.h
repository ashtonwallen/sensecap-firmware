// Sharks and Whales: a sea chart of the Northwest Atlantic with recently sighted whales, sharks, dolphins,
// seals, turtles and sunfish swimming at their last known spots.
// Chart: depth shading (NOAA ETOPO, baked into sealife_map.h), tinted by today's sea surface temperature
// (cold violet-blue to warm green), banks and ledges named, Portland marked. On it: animated species sprites
// (crowded ones collapse to dots), dotted tracks for photo-identified whales seen more than once, a pulsing
// ring on anything seen in the last 36 hours, right whale slow zones (amber) and seasonal areas (brown),
// acoustic listening stations. Strip: the nearest and newest animals, slow zones and the season, in turn.
// Touch: tap an animal, zone or station for its card (tap to close); swipe left/right for
// Casco Bay / Gulf of Maine / East Coast; swipe up for the list of who is closest to Portland (tap a row to
// find it on the chart, swipe down to go back).
// Full 480x480 through pixels.h (no LVGL). companion/sensecap/sealife.py sends tab-separated lines through
// the set_sealife action in several parts; see that file for the formats and the data sources.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "sealife_map.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace sealife {

static_assert(px::W == 480 && px::SCALE == 1, "sealife.h must be included before pixels.h");

static const int MAP_Y = 24, MAP_H = 408, STRIP_Y = MAP_Y + MAP_H, MAXA = 64, MAXZ = 20, MAXE = 14;
static const float HOME_LAT = 43.66f, HOME_LON = -70.25f, DEG = 0.017453293f;
struct View { const char *name; float lat0, lon0, k; const uint8_t *map; };
static const View VIEWS[3] = {{"CASCO BAY", 43.50f, -69.95f, 314.0f, MAP0}, {"GULF OF MAINE", 42.80f, -68.00f, 72.9f, MAP1},
                              {"EAST COAST", 37.00f, -68.00f, 15.7f, MAP2}};
struct Place { const char *name; float lat, lon; uint8_t views; };  // views: bit per chart
static const Place PLACES[] = {
    {"CASCO BAY", 43.70f, -70.03f, 1}, {"JEFFREYS LEDGE", 43.08f, -70.02f, 1}, {"JEFFREYS LEDGE", 42.95f, -69.62f, 2}, {"PLATTS BANK", 43.17f, -69.62f, 1},
    {"MONHEGAN", 43.72f, -69.32f, 1}, {"PENOBSCOT BAY", 44.08f, -68.95f, 1}, {"SACO BAY", 43.45f, -70.30f, 1},
    {"STELLWAGEN BANK", 42.37f, -69.45f, 2}, {"CASHES LEDGE", 42.72f, -68.60f, 2}, {"GEORGES BANK", 41.30f, -67.50f, 2},
    {"BAY OF FUNDY", 44.95f, -66.20f, 2}, {"BROWNS BANK", 42.60f, -66.00f, 2}, {"NANTUCKET SHOALS", 40.85f, -69.60f, 2},
    {"GULF OF MAINE", 43.35f, -67.80f, 2}, {"GULF OF MAINE", 42.40f, -67.00f, 4},
    {"SCOTIAN SHELF", 43.80f, -62.00f, 4}, {"GRAND BANKS", 45.50f, -52.50f, 4}, {"CAPE HATTERAS", 35.00f, -74.60f, 4},
    {"BERMUDA", 32.00f, -64.80f, 4}, {"GULF STREAM", 37.20f, -69.50f, 4}, {"SARGASSO SEA", 28.50f, -65.00f, 4},
    {"GULF OF ST LAWRENCE", 48.20f, -61.50f, 4}, {"BLAKE PLATEAU", 30.50f, -78.50f, 4}};

struct Animal {
  char kind, name[24], sp[28], day[8], place[32], credit[26];
  float lat, lon, mi, track[8][2];
  int age_h, count, ntrack, brg;
};
struct Zone { char kind, name[30], until[8]; int n; float pt[16][2]; };
struct Ear { char name[10]; float lat, lon; bool heard; int age_h; };
struct Set {
  Animal an[MAXA];
  Zone zone[MAXZ];
  Ear ear[MAXE];
  int na, nz, ne;
  char date[10], season[64];
  int home_sst;  // -99 unknown
  uint8_t sst[60 * 80];
  int sx, sy;
  float slat0, slon0, sstep;
};
inline Set *live = nullptr, *stage = nullptr;
inline uint16_t *bg = nullptr;
inline uint8_t *cls = nullptr;
inline int view = 1, build_row = MAP_H, build_cur = 0, expect_part = 1;
inline int page = 0;                     // 0 chart, 1 list
inline int sel_kind = 0, sel = -1;       // 1 animal, 2 zone, 3 station
inline uint32_t sel_ms = 0, rx_ms = 0;
inline uint8_t by_dist[MAXA];
inline int16_t scr_x[MAXA], scr_y[MAXA];
inline bool scr_dot[MAXA];

static const uint16_t K_TXT = 0xF7BE, K_DIM = 0x8CB4, K_PANEL = 0x0843, K_RULE = 0x2A2B, K_AMBER = 0xFD80,
                      K_NEW = 0xFFE0, K_LAND = 0x31C6, K_COAST = 0x8D10, K_TRACK = 0xDEFB;

// ---- sprites: head to the right; the left three columns are the tail and flick up and down ----------
struct Sprite { char kind; const char *label; uint32_t body, belly, extra; int h; const char *rows[8]; };
static const Sprite SPRITES[] = {
    {'W', "HUMPBACK", 0x5A6C82, 0xE8EEF2, 0xE8EEF2, 7, {"......bbbbbb....", "b...bbbbbbbbbb..", "bb.bbbbbbbbbbeb.", ".bbbbbbbwwwwwww.", "bb..bbwwwwww....", "b.....xx........", ".......xx......."}},
    {'R', "RIGHT WHALE", 0x30353F, 0xE8EEF2, 0xF2F2E0, 6, {"......bbbbbbb...", "b...bbbbbbbxbxb.", "bb.bbbbbbbbbbbbb", ".bbbbbbbbbbebxxb", "bb..bbbbbbbbbbb.", "b......bb......."}},
    {'F', "WHALE", 0x6C7A88, 0xE8EEF2, 0, 4, {".....b............", "b...bbbbbbbbbbb...", "bbbbbbbbbbbbbbbeb.", "b...bbwwwwwwwwww.."}},
    {'C', "SPERM WHALE", 0x7A7F88, 0xC8CED4, 0, 5, {"....bbbbbbbbbbb.", "b..bbbbbbbbbbbbb", "bbbbbbbbbbbbbebb", "b..bbbbbbbbbbbb.", ".......b...ww..."}},
    {'O', "ORCA", 0x1C1F26, 0xF4F6F8, 0, 7, {".......b........", "......bb........", "b...bbbbbbbb....", "bb.bbbbbbbbwwb..", ".bbbbbbbbbbbbeb.", "bb..bbwwwwwww...", "b......b........"}},
    {'D', "DOLPHIN", 0x8FA0B0, 0xE8EEF2, 0, 4, {".....b......", "b..bbbbbb...", "bbbbbbbbbeb.", "b...wwwww.bb"}},
    {'K', "WHITE SHARK", 0x8894A0, 0xF4F6F8, 0, 7, {"b.......b.........", "bb.....bbb........", ".bb.bbbbbbbbbbb...", "..bbbbbbbbbbbbbeb.", ".bb.bbwwwwwwwwwww.", "bb.....wwwwwww....", "b........b........"}},
    {'B', "BASKING SHARK", 0x857C68, 0xF0E8D8, 0, 6, {"b......b.........", "bb....bbb........", ".bbbbbbbbbbbbbb..", ".bbbbbbbbbbbbeww.", "bb...bbbbbbbbwww.", "b.....b.....bb..."}},
    {'S', "SHARK", 0x7C8E9E, 0xE8EEF2, 0, 6, {"b......b........", "bb....bbb.......", ".bbbbbbbbbbbbb..", ".bbbbbbbbbbbbeb.", "bb...wwwwwwww...", "b.....b........."}},
    {'M', "SUNFISH", 0xC4CAD0, 0xE8EEF2, 0, 8, {"....b....", "...bb....", ".bbbbbb..", "bbbbbbeb.", "bbbbbbbb.", ".bbbbbb..", "...bb....", "....b...."}},
    {'T', "SEA TURTLE", 0x9A7436, 0xE8EEF2, 0x8FB866, 5, {"....bbbb....", "..bbbbbbbb.x", "xbbbbbbbbxex", "..bbbbbbbb..", ".xx.....xx.."}},
    {'P', "SEAL", 0xB0A492, 0xE8EEF2, 0, 4, {"..........bbb.", "...bbbbb.bbebb", "bbbbbbbbbbbbb.", "b.bbbbbbbbb..."}},
};
inline const Sprite &sprite_for(char kind) {
  for (const Sprite &s : SPRITES)
    if (s.kind == kind) return s;
  return SPRITES[8];
}
// centred on (cx, cy); sc pixels per cell; halo draws a pale outline so dark animals show on deep water
inline void blit(const Sprite &s, int cx, int cy, bool flip, int frame, int sc, bool halo = true) {
  int w = strlen(s.rows[0]), x0 = cx - w * sc / 2, y0 = cy - s.h * sc / 2;
  uint16_t cb = px::hex(s.body), cw = px::hex(s.belly), cx2 = px::hex(s.extra), ch = px::hex(0x0A1622);
  for (int pass = halo ? 0 : 1; pass < 2; pass++)
    for (int j = 0; j < s.h; j++)
      for (int i = 0; i < w; i++) {
        char c = s.rows[j][i];
        if (c == '.') continue;
        int dy = (i < 3 && frame) ? -1 : 0;
        int x = x0 + (flip ? w - 1 - i : i) * sc, y = y0 + (j + dy) * sc;
        if (pass == 0) px::rect(x - 1, y - 1, sc + 2, sc + 2, ch);
        else px::rect(x, y, sc, sc, c == 'b' ? cb : c == 'w' ? cw : c == 'x' ? cx2 : 0x0000);
      }
}

// ---- helpers ------------------------------------------------------------------------------------------
inline void proj(float lat, float lon, int &x, int &y) {
  const View &v = VIEWS[view];
  x = 240 + (int) lroundf((lon - v.lon0) * v.k * cosf(v.lat0 * DEG));
  y = MAP_Y + MAP_H / 2 - (int) lroundf((lat - v.lat0) * v.k);
}
inline bool on_map(int x, int y, int m = 0) { return x >= m && x < 480 - m && y >= MAP_Y + m && y < STRIP_Y - m; }
inline void copy(char *dst, size_t n, const std::string &s) { snprintf(dst, n, "%s", s.c_str()); }
inline const char *compass(int brg) {
  static const char *const N[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  return N[((brg + 22) % 360) / 45];
}
inline std::string ago(int h) {
  char b[16];
  if (h < 48) snprintf(b, sizeof b, "%d H", h);
  else snprintf(b, sizeof b, "%d D", h / 24);
  return b;
}
inline std::string fit(std::string s, size_t n) { return s.size() <= n ? s : s.substr(0, n); }
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc = 2) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_sh(int x, int y, const char *s, uint16_t c) {
  px::text(x + 1, y + 1, s, 0x0000), px::text(x, y, s, c);
}
inline void ring(int cx, int cy, int r, uint16_t c) {
  int x = r, y = 0, e = 1 - r;
  while (x >= y) {
    px::put(cx + x, cy + y, c), px::put(cx - x, cy + y, c), px::put(cx + x, cy - y, c), px::put(cx - x, cy - y, c);
    px::put(cx + y, cy + x, c), px::put(cx - y, cy + x, c), px::put(cx + y, cy - x, c), px::put(cx - y, cy - x, c);
    y++;
    if (e < 0) e += 2 * y + 1;
    else x--, e += 2 * (y - x) + 1;
  }
}
inline void seg(int x0, int y0, int x1, int y1, uint16_t c, int dash) {  // clipped to the chart, optional dashes
  if ((x0 < 0 && x1 < 0) || (x0 >= 480 && x1 >= 480) || (y0 < MAP_Y && y1 < MAP_Y) || (y0 >= STRIP_Y && y1 >= STRIP_Y)) return;
  int n = std::max(abs(x1 - x0), abs(y1 - y0));
  if (n > 4000) return;
  for (int i = 0; i <= n; i++) {
    if (dash && (i / dash) % 2) continue;
    int x = x0 + (n ? (x1 - x0) * i / n : 0), y = y0 + (n ? (y1 - y0) * i / n : 0);
    if (on_map(x, y)) px::buf[y * 480 + x] = c;
  }
}

// ---- chart background: decoded a few rows per frame so a zoom never stalls the screen ------------------
inline uint16_t sst_tint(float t) {
  static const float T[5] = {-2, 8, 16, 24, 30};
  static const uint32_t C[5] = {0x4A38A8, 0x1F5FB0, 0x1E9090, 0x58A850, 0xB89A38};
  if (t <= T[0]) return px::hex(C[0]);
  for (int i = 1; i < 5; i++)
    if (t <= T[i]) return px::mix(px::hex(C[i - 1]), px::hex(C[i]), (t - T[i - 1]) / (T[i] - T[i - 1]));
  return px::hex(C[4]);
}
inline void build_rows(int rows) {
  static const uint32_t DEPTH[9] = {0, 0x2F7393, 0x296889, 0x245D7F, 0x1F5274, 0x194665, 0x143B57, 0x10314A, 0x0C283E};
  const View &v = VIEWS[view];
  float kx = v.k * cosf(v.lat0 * DEG);
  for (; build_row < MAP_H && rows > 0; build_row++, rows--) {
    uint16_t *out = bg + build_row * 480;
    uint8_t *c = cls + build_row * 480;
    for (int x = 0; x < 480;) {
      uint8_t k = v.map[build_cur], n = v.map[build_cur + 1];
      build_cur += 2;
      for (int i = 0; i < n && x < 480; i++) c[x++] = k;
    }
    float lat = v.lat0 + (MAP_H / 2 - build_row - 0.5f) / v.k;
    float fy = live->sx ? (lat - live->slat0) / live->sstep : -1;
    int y0 = (int) floorf(fy);
    float ty = fy - y0;
    bool rows_ok = live->sx && y0 >= 0 && y0 < live->sy - 1;
    float fx0 = live->sx ? (v.lon0 + (0.5f - 240) / kx - live->slon0) / live->sstep : 0, dfx = live->sx ? 1 / (kx * live->sstep) : 0;
    for (int x = 0; x < 480; x++) {
      if (c[x] == 0) {
        bool edge = (x > 0 && c[x - 1]) || (build_row > 0 && c[x - 480]);
        out[x] = edge ? K_COAST : K_LAND;
        continue;
      }
      uint16_t col = px::hex(DEPTH[std::min<int>(8, c[x])]);
      if (rows_ok) {
        float fx = fx0 + x * dfx;
        int x0 = (int) floorf(fx);
        if (x0 >= 0 && x0 < live->sx - 1) {
          float tx = fx - x0, sum = 0, wsum = 0;
          const uint8_t *g = live->sst + y0 * 80 + x0;
          float w4[4] = {(1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty};
          uint8_t v4[4] = {g[0], g[1], g[80], g[81]};
          for (int q = 0; q < 4; q++)
            if (v4[q] != 255) sum += w4[q] * v4[q], wsum += w4[q];
          if (wsum > 0.01f) col = px::mix(col, sst_tint(sum / wsum / 2 - 2), 0.32f);
        }
      }
      out[x] = col;
      if (x > 0 && c[x - 1] == 0) out[x - 1] = K_COAST;
      if (build_row > 0 && c[x - 480] == 0) out[x - 480] = K_COAST;
    }
  }
}
inline void rebuild() { build_row = 0, build_cur = 0; }

// ---- chart --------------------------------------------------------------------------------------------
inline void draw_zone(const Zone &z, bool hot) {
  uint16_t c = z.kind == 'D' ? K_AMBER : px::hex(0xB07848);
  if (hot) c = 0xFFFF;
  int px0 = 0, py0 = 0, minx = 9999, maxx = -9999, miny = 9999, maxy = -9999;
  for (int i = 0; i < z.n; i++) {
    int x, y;
    proj(z.pt[i][0], z.pt[i][1], x, y);
    if (i) seg(px0, py0, x, y, c, z.kind == 'D' ? 4 : 2);
    px0 = x, py0 = y;
    minx = std::min(minx, x), maxx = std::max(maxx, x), miny = std::min(miny, y), maxy = std::max(maxy, y);
  }
  if (z.kind == 'D' && maxx - minx > 60 && on_map((minx + maxx) / 2, miny + 4, 30))
    txt_sh((minx + maxx) / 2 - px::text_width("SLOW ZONE") / 2, miny + 4, "SLOW ZONE", c);
}
inline bool in_zone(const Zone &z, int tx, int ty) {
  bool in = false;
  for (int i = 0, j = z.n - 1; i < z.n; j = i++) {
    int xi, yi, xj, yj;
    proj(z.pt[i][0], z.pt[i][1], xi, yi), proj(z.pt[j][0], z.pt[j][1], xj, yj);
    if ((yi > ty) != (yj > ty) && tx < (float) (xj - xi) * (ty - yi) / (float) (yj - yi) + xi) in = !in;
  }
  return in;
}

inline void draw_chart(uint32_t now) {
  memcpy(px::buf + MAP_Y * 480, bg, 480 * MAP_H * 2);
  for (const Place &p : PLACES) {
    if (!(p.views & (1 << view))) continue;
    int x, y;
    proj(p.lat, p.lon, x, y);
    int w = px::text_width(p.name);
    if (on_map(x - w / 2, y, 2) && on_map(x + w / 2, y + 8, 2)) px::text(x - w / 2, y, p.name, px::hex(0x7FA8C0));
  }
  for (int i = 0; i < live->nz; i++) draw_zone(live->zone[i], sel_kind == 2 && sel == i);
  for (int i = 0; i < live->ne; i++) {  // listening stations: a small buoy; arcs when right whales were heard
    const Ear &e = live->ear[i];
    int x, y;
    proj(e.lat, e.lon, x, y);
    if (!on_map(x, y, 8)) continue;
    uint16_t c = e.heard ? K_NEW : px::hex(0xC8D4DC);
    px::rect(x - 2, y - 2, 5, 5, 0x0000), px::rect(x - 1, y - 1, 3, 3, c), px::vline(x, y - 6, 4, c);
    if (e.heard || (sel_kind == 3 && sel == i)) ring(x, y, 6 + (now / 300) % 6, c);
  }
  // tracks under the animals
  for (int i = 0; i < live->na; i++) {
    const Animal &a = live->an[i];
    if (!a.ntrack || (view == 2 && !(sel_kind == 1 && sel == i))) continue;
    int x0, y0, x, y;
    proj(a.track[0][0], a.track[0][1], x0, y0);
    for (int k = 1; k <= a.ntrack; k++) {
      if (k < a.ntrack) proj(a.track[k][0], a.track[k][1], x, y);
      else proj(a.lat, a.lon, x, y);
      seg(x0, y0, x, y, sel_kind == 1 && sel == i ? 0xFFFF : px::hex(0x6F9CB4), sel_kind == 1 && sel == i ? 3 : 2);
      if (on_map(x0, y0, 2)) px::rect(x0 - 1, y0 - 1, 3, 3, px::hex(0x9FC0D4));
      x0 = x, y0 = y;
    }
  }
  // animals: least important first so the best stay on top; crowded ones become dots
  int placed = 0;
  static int16_t bx[MAXA], by[MAXA];
  for (int i = 0; i < live->na; i++) {
    int x, y;
    proj(live->an[i].lat, live->an[i].lon, x, y);
    scr_x[i] = x, scr_y[i] = y, scr_dot[i] = false;
    if (!on_map(x, y, 4)) {
      scr_x[i] = -999;
      continue;
    }
    bool is_sel = sel_kind == 1 && sel == i;
    for (int k = 0; k < placed && !is_sel; k++)
      if (abs(bx[k] - x) < 34 && abs(by[k] - y) < 18) scr_dot[i] = true;
    if (!scr_dot[i] && placed < MAXA) bx[placed] = x, by[placed++] = y;
  }
  int labels = 0;
  static int16_t lx0[12], ly0[12], lx1[12];
  for (int i = live->na - 1; i >= 0; i--) {
    if (scr_x[i] == -999) continue;
    const Animal &a = live->an[i];
    const Sprite &s = sprite_for(a.kind);
    int x = scr_x[i], y = scr_y[i];
    if (scr_dot[i]) {
      px::rect(x - 2, y - 2, 5, 5, px::hex(0x0A1622)), px::rect(x - 1, y - 1, 3, 3, px::hex(s.body));
      continue;
    }
    float ph = now * 0.0006f + i * 1.7f;
    int sx = x + (int) lroundf(sinf(ph) * 5), sy = y + (int) lroundf(sinf(now * 0.002f + i) * 1.5f);
    if (a.age_h < 36) {
      int r = 14 + (now / 90 + i * 5) % 14;
      ring(x, y, r, K_NEW), ring(x, y, r + 1, px::hex(0x806000));
    }
    blit(s, sx, sy, cosf(ph) < 0, (now / 450 + i) % 2, 2);
    if (sel_kind == 1 && sel == i) ring(x, y, 24, 0xFFFF), ring(x, y, 25, 0xFFFF);
  }
  for (int i = 0; i < live->na && labels < 10; i++) {  // names for the best few that have room
    if (scr_x[i] == -999 || scr_dot[i]) continue;
    const Animal &a = live->an[i];
    const char *t = a.name[0] ? a.name : sprite_for(a.kind).label;
    int w = px::text_width(t), x0 = scr_x[i] - w / 2, y0 = scr_y[i] + 12;
    if (!on_map(x0, y0, 2) || !on_map(x0 + w, y0 + 8, 2)) continue;
    bool clash = false;
    for (int k = 0; k < labels; k++)
      if (x0 < lx1[k] + 4 && x0 + w > lx0[k] - 4 && abs(y0 - ly0[k]) < 10) clash = true;
    if (clash) continue;
    lx0[labels] = x0, lx1[labels] = x0 + w, ly0[labels++] = y0;
    txt_sh(x0, y0, t, a.age_h < 36 ? K_NEW : K_TXT);
  }
  int hx, hy;
  proj(HOME_LAT, HOME_LON, hx, hy);
  if (on_map(hx, hy, 6)) {
    px::rect(hx - 3, hy - 3, 7, 7, 0x0000), px::rect(hx - 2, hy - 2, 5, 5, px::hex(0xFF5040)), px::rect(hx - 1, hy - 1, 3, 3, 0xFFFF);
    txt_sh(hx - px::text_width("PORTLAND") - 6, hy - 3, "PORTLAND", K_TXT);
  }
}

// ---- text panels --------------------------------------------------------------------------------------
inline std::string headline(const Animal &a, size_t room = 39) {
  char b[40];
  snprintf(b, sizeof b, " - %d MI %s - %s", (int) lroundf(a.mi), compass(a.brg), ago(a.age_h).c_str());
  std::string tail = b;
  std::string head = a.name[0] ? std::string(a.name) + " - " + sprite_for(a.kind).label : std::string(a.sp);
  if (a.count > 1 && !a.name[0]) head += " X" + std::to_string(a.count);
  if (head.size() + tail.size() + 4 <= room) tail += " AGO";
  if (head.size() + tail.size() > room) {  // cut at a word, never mid-word
    head = fit(head, room - tail.size() + 1);
    size_t sp = head.rfind(' ');
    if (sp != std::string::npos) head = head.substr(0, sp);
  }
  while (!head.empty() && (head.back() == ' ' || head.back() == '-')) head.pop_back();
  return head + tail;
}

inline void draw_top() {
  px::rect(0, 0, 480, MAP_Y, K_PANEL), px::hline(0, MAP_Y - 1, 480, K_RULE);
  txt(8, 5, page ? "CLOSEST TO PORTLAND" : "SHARKS AND WHALES", px::hex(0x7FD6E8));
  const char *r = page ? "" : VIEWS[view].name;
  if (!rx_ms) r = "WAITING";
  txt(472 - px::text_width(r, 2), 5, r, rx_ms ? K_TXT : K_DIM);
}

inline void draw_strip(uint32_t now) {
  px::rect(0, STRIP_Y, 480, 480 - STRIP_Y, K_PANEL), px::hline(0, STRIP_Y, 480, K_RULE);
  // rotation: newest sightings, the six nearest, slow zones, the season
  int n_new = 0, newest[4];
  for (int i = 0; i < live->na && n_new < 4; i++)
    if (live->an[i].age_h < 36) newest[n_new++] = i;
  int n_near = std::min(6, live->na), n_zone = 0;
  for (int i = 0; i < live->nz; i++) n_zone += live->zone[i].kind == 'D';
  int total = n_new + n_near + std::min(n_zone, 4) + 1;
  int slot = (now / 6000) % total;
  std::string s;
  uint16_t c = K_TXT;
  if (slot < n_new) s = "NEW " + headline(live->an[newest[slot]], 35), c = K_NEW;
  else if (slot < n_new + n_near) s = headline(live->an[by_dist[slot - n_new]]);
  else if (slot < total - 1) {
    int want = slot - n_new - n_near;
    for (int i = 0; i < live->nz; i++)
      if (live->zone[i].kind == 'D' && want-- == 0) s = fit(std::string("SLOW ZONE ") + live->zone[i].name + " TO " + live->zone[i].until, 39);
    c = K_AMBER;
  } else s = fit(live->season, 39);
  if (!rx_ms) s = "WAITING FOR THE PC";
  else if (s.empty()) s = "NO SIGHTINGS";
  txt(8, STRIP_Y + 7, s, c);
  char b[64];
  int n = snprintf(b, sizeof b, "%s  %d ANIMALS  %d ZONES", live->date, live->na, n_zone);
  if (live->home_sst > -90) snprintf(b + n, sizeof b - n, "  SEA %d*C", live->home_sst);
  txt(8, STRIP_Y + 28, fit(b, 39), K_DIM);
}

inline void draw_card() {
  std::string l[6];
  char b[64];
  int ay = 0;
  if (sel_kind == 1 && sel < live->na) {
    const Animal &a = live->an[sel];
    ay = scr_y[sel];
    l[0] = a.name[0] ? a.name : a.sp;
    l[1] = a.name[0] ? std::string(a.sp) : std::string(sprite_for(a.kind).label);
    if (a.count > 1 && !a.name[0]) l[1] += "  " + std::to_string(a.count) + " SIGHTINGS";
    snprintf(b, sizeof b, "SEEN %s - %s AGO", a.day, ago(a.age_h).c_str()), l[2] = b;
    snprintf(b, sizeof b, "%d MI %s OF PORTLAND", (int) lroundf(a.mi), compass(a.brg)), l[3] = b;
    if (a.ntrack) {
      float d = 0, la = a.lat, lo = a.lon;
      for (int k = a.ntrack - 1; k >= 0; k--) {
        float dy = (a.track[k][0] - la) * 69.0f, dx = (a.track[k][1] - lo) * 69.0f * cosf(la * DEG);
        d += sqrtf(dx * dx + dy * dy), la = a.track[k][0], lo = a.track[k][1];
      }
      snprintf(b, sizeof b, "TRACK %d SIGHTINGS %d MI", a.count, (int) lroundf(d)), l[4] = b;
    } else l[4] = a.place;
    l[5] = a.credit;
  } else if (sel_kind == 2 && sel < live->nz) {
    const Zone &z = live->zone[sel];
    l[0] = z.name;
    l[1] = z.kind == 'D' ? "RIGHT WHALE SLOW ZONE" : "SEASONAL MANAGEMENT AREA";
    l[2] = z.kind == 'D' ? std::string("UNTIL ") + z.until : "IN SEASON NOW";
    l[3] = z.kind == 'D' ? "RIGHT WHALES DETECTED HERE" : "10 KNOT LIMIT FOR SHIPS 65 FT UP";
    l[4] = z.kind == 'D' ? "SHIPS ASKED TO KEEP TO 10 KNOTS" : "";
    l[5] = "NOAA FISHERIES";
  } else if (sel_kind == 3 && sel < live->ne) {
    const Ear &e = live->ear[sel];
    l[0] = std::string("STATION ") + e.name;
    l[1] = "ACOUSTIC LISTENING POINT";
    l[2] = e.heard ? "RIGHT WHALES HEARD" : "NO RIGHT WHALES HEARD";
    l[3] = "CHECKED " + ago(e.age_h) + " AGO";
    l[5] = "NOAA FISHERIES AND WHOI";
  } else {
    sel_kind = 0;
    return;
  }
  int y = ay > 270 ? MAP_Y : 480 - 156;  // keep the animal itself in view
  px::rect(0, y, 480, 156, px::hex(0x06101A)), px::hline(0, y, 480, px::hex(0x7FD6E8)), px::hline(0, y + 155, 480, px::hex(0x7FD6E8));
  int sc = l[0].size() > 26 ? 2 : 3;
  txt(10, y + 9, fit(l[0], 39), sel_kind == 2 ? K_AMBER : K_TXT, sc);
  for (int i = 1; i < 6; i++) txt(10, y + 40 + (i - 1) * 23, fit(l[i], 38), i == 5 ? K_DIM : i == 1 ? px::hex(0x7FD6E8) : K_TXT);
  if (sel_kind == 1) blit(sprite_for(live->an[sel].kind), 424, y + 100, false, (esphome::millis() / 450) % 2, 4);
}

static const int ROW_COUNT = 11, ROW_PX = 37;
inline void draw_list() {
  px::rect(0, MAP_Y, 480, STRIP_Y - MAP_Y, px::hex(0x07131E));
  uint32_t now = esphome::millis();
  for (int r = 0; r < ROW_COUNT && r < live->na; r++) {
    const Animal &a = live->an[by_dist[r]];
    int y = MAP_Y + 1 + r * ROW_PX;
    px::hline(0, y + ROW_PX - 1, 480, K_RULE);
    blit(sprite_for(a.kind), 28, y + ROW_PX / 2, false, (now / 450 + r) % 2, 2);
    txt(60, y + 11, fit(a.name[0] ? a.name : a.sp, 17), a.age_h < 36 ? K_NEW : K_TXT);
    char b[24];
    snprintf(b, sizeof b, "%d MI %s", (int) lroundf(a.mi), compass(a.brg));
    txt(396 - px::text_width(b, 2), y + 11, b, K_TXT);
    std::string ag = ago(a.age_h);
    txt(472 - px::text_width(ag.c_str(), 2), y + 11, ag, K_DIM);
  }
}

// ---- data from the PC ---------------------------------------------------------------------------------
inline int pairs(const std::string &s, float out[][2], int max) {
  int n = 0;
  size_t p = 0;
  while (p < s.size() && n < max) {
    size_t e = s.find(';', p);
    if (e == std::string::npos) e = s.size();
    size_t c = s.find(',', p);
    if (c != std::string::npos && c < e) out[n][0] = atof(s.c_str() + p), out[n][1] = atof(s.c_str() + c + 1), n++;
    p = e + 1;
  }
  return n;
}

inline void commit() {
  bool sst_new = stage->sx != live->sx || memcmp(stage->sst, live->sst, sizeof stage->sst) != 0;
  std::string keep_name;  // keep the open card on the same animal if it is still there
  if (sel_kind == 1 && sel < live->na) keep_name = std::string(live->an[sel].name) + "|" + live->an[sel].sp + "|" + live->an[sel].day;
  std::swap(live, stage);
  for (int i = 0; i < live->na; i++) {
    Animal &a = live->an[i];
    float la1 = HOME_LAT * DEG, la2 = a.lat * DEG, dl = (a.lon - HOME_LON) * DEG;
    float h = powf(sinf((la2 - la1) / 2), 2) + cosf(la1) * cosf(la2) * powf(sinf(dl / 2), 2);
    a.mi = 3958.8f * 2 * asinf(sqrtf(h));
    float br = atan2f(sinf(dl) * cosf(la2), cosf(la1) * sinf(la2) - sinf(la1) * cosf(la2) * cosf(dl)) / DEG;
    a.brg = ((int) lroundf(br) + 360) % 360;
    by_dist[i] = i;
  }
  for (int i = 0; i < live->na; i++)
    for (int j = i + 1; j < live->na; j++)
      if (live->an[by_dist[j]].mi < live->an[by_dist[i]].mi) std::swap(by_dist[i], by_dist[j]);
  if (sel_kind == 1) {
    int found = -1;
    for (int i = 0; i < live->na; i++)
      if (keep_name == std::string(live->an[i].name) + "|" + live->an[i].sp + "|" + live->an[i].day) found = i;
    if (found < 0) sel_kind = 0;
    sel = found;
  } else sel_kind = 0;
  if (sst_new) rebuild();
  rx_ms = esphome::millis();
}

inline void update(const std::string &data) {
  if (!stage) return;
  size_t pos = 0;
  std::string f[13];
  int part = 0, parts = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int k = px::split(data.substr(pos, end - pos), f, 13);
    pos = end + 1;
    if (f[0] == "part" && k >= 3) {
      part = atoi(f[1].c_str()), parts = atoi(f[2].c_str());
      if (part == 1) {
        stage->na = stage->nz = stage->ne = 0, stage->sx = stage->sy = 0, stage->home_sst = -99;
        stage->date[0] = stage->season[0] = 0;
        memset(stage->sst, 255, sizeof stage->sst);
        expect_part = 1;
      }
      if (part != expect_part) {
        expect_part = 1;  // a part went missing: wait for the next full set
        return;
      }
      expect_part = part + 1;
    } else if (!part) return;
    else if (f[0] == "meta" && k >= 4) {
      copy(stage->date, sizeof stage->date, f[1]), copy(stage->season, sizeof stage->season, f[2]);
      stage->home_sst = f[3].empty() ? -99 : atoi(f[3].c_str());
    } else if (f[0] == "an" && k >= 12 && stage->na < MAXA) {
      Animal &a = stage->an[stage->na++];
      a.kind = f[1].empty() ? 'S' : f[1][0];
      copy(a.name, sizeof a.name, f[2]), copy(a.sp, sizeof a.sp, f[3]), copy(a.day, sizeof a.day, f[7]);
      copy(a.place, sizeof a.place, f[8]), copy(a.credit, sizeof a.credit, f[9]);
      a.lat = atof(f[4].c_str()), a.lon = atof(f[5].c_str()), a.age_h = atoi(f[6].c_str()), a.count = atoi(f[10].c_str());
      a.ntrack = pairs(f[11], a.track, 8);
    } else if (f[0] == "zone" && k >= 5 && stage->nz < MAXZ) {
      Zone &z = stage->zone[stage->nz++];
      z.kind = f[1].empty() ? 'D' : f[1][0];
      copy(z.name, sizeof z.name, f[2]), copy(z.until, sizeof z.until, f[3]);
      z.n = pairs(f[4], z.pt, 16);
    } else if (f[0] == "ear" && k >= 6 && stage->ne < MAXE) {
      Ear &e = stage->ear[stage->ne++];
      copy(e.name, sizeof e.name, f[1]);
      e.lat = atof(f[2].c_str()), e.lon = atof(f[3].c_str()), e.heard = f[4] == "1", e.age_h = atoi(f[5].c_str());
    } else if (f[0] == "sst" && k >= 7) {
      float lat0 = atof(f[1].c_str()), step = atof(f[3].c_str());
      int nx = std::min(80, atoi(f[4].c_str()));
      if (!stage->sx) stage->slat0 = lat0, stage->slon0 = atof(f[2].c_str()), stage->sstep = step, stage->sx = nx;
      if (step <= 0) continue;
      int row = (int) lroundf((lat0 - stage->slat0) / step);
      size_t p = 0;
      while (p < f[6].size() && row >= 0 && row < 60) {
        size_t e = f[6].find(';', p);
        if (e == std::string::npos) e = f[6].size();
        for (int x = 0; x < nx && p + x < e; x++) {
          char ch = f[6][p + x];
          stage->sst[row * 80 + x] = ch == '~' ? 255 : (uint8_t) (ch - 48);
        }
        row++, p = e + 1;
        stage->sy = std::max(stage->sy, row);
      }
    }
  }
  if (part && part == parts) commit(), expect_part = 1;
}

// ---- touch and entry points ---------------------------------------------------------------------------
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE) return;
  int tx = px::event_x, ty = px::event_y;
  if (page == 1) {
    if (e == px::SWIPE_DOWN || e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) page = 0;
    else if (e == px::TAP && ty >= MAP_Y && ty < STRIP_Y) {
      int r = (ty - MAP_Y) / ROW_PX;
      if (r < live->na && r < ROW_COUNT) {
        const Animal &a = live->an[by_dist[r]];
        sel_kind = 1, sel = by_dist[r], sel_ms = esphome::millis(), page = 0;
        for (int v = 0; v < 3; v++) {  // the closest chart that shows it
          int keep = view, x, y;
          view = v;
          proj(a.lat, a.lon, x, y);
          bool ok = on_map(x, y, 24);
          view = keep;
          if (ok) {
            if (v != view) view = v, rebuild();
            break;
          }
        }
      }
    }
    return;
  }
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    view = (view + (e == px::SWIPE_LEFT ? 1 : 2)) % 3, sel_kind = 0;
    rebuild();
  } else if (e == px::SWIPE_UP) page = 1, sel_kind = 0;
  else if (e == px::TAP) {
    if (sel_kind) {
      sel_kind = 0;
      return;
    }
    int best = -1, bd = 30 * 30;
    for (int i = 0; i < live->na; i++) {
      if (scr_x[i] == -999) continue;
      int d = (scr_x[i] - tx) * (scr_x[i] - tx) + (scr_y[i] - ty) * (scr_y[i] - ty);
      if (scr_dot[i]) d += 60;  // sprites win ties with the dots beside them
      if (d < bd) bd = d, best = i;
    }
    if (best >= 0) sel_kind = 1, sel = best;
    for (int i = 0; i < live->ne && !sel_kind; i++) {
      int x, y;
      proj(live->ear[i].lat, live->ear[i].lon, x, y);
      if (abs(x - tx) < 16 && abs(y - ty) < 16) sel_kind = 3, sel = i;
    }
    for (int i = 0; i < live->nz && !sel_kind; i++)
      if (live->zone[i].kind == 'D' && in_zone(live->zone[i], tx, ty)) sel_kind = 2, sel = i;
    for (int i = 0; i < live->nz && !sel_kind; i++)
      if (in_zone(live->zone[i], tx, ty)) sel_kind = 2, sel = i;
    sel_ms = esphome::millis();
  }
}

inline void init() {
  live = (Set *) heap_caps_malloc(sizeof(Set), MALLOC_CAP_SPIRAM);
  stage = (Set *) heap_caps_malloc(sizeof(Set), MALLOC_CAP_SPIRAM);
  bg = (uint16_t *) heap_caps_malloc(480 * MAP_H * 2, MALLOC_CAP_SPIRAM);
  cls = (uint8_t *) heap_caps_malloc(480 * MAP_H, MALLOC_CAP_SPIRAM);
  if (!live || !stage || !bg || !cls) return;
  memset(live, 0, sizeof(Set)), memset(stage, 0, sizeof(Set));
  live->home_sst = -99;
  memset(bg, 0, 480 * MAP_H * 2);
  rebuild();
}

inline void frame() {
  if (!live || !stage || !bg || !cls) return;
  uint32_t now = esphome::millis();
  handle_touch();
  if (sel_kind && now - sel_ms > 60000) sel_kind = 0;
  if (build_row < MAP_H) build_rows(34);
  if (page == 0) {
    draw_chart(now);
    draw_strip(now);
    if (sel_kind) draw_card();
  } else {
    draw_list();
    draw_strip(now);
  }
  draw_top();
  px::present();
}

}  // namespace sealife
