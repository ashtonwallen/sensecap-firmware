// Migration: nocturnal bird migration over Cumberland County, Maine and the Northeast, estimated from NEXRAD.
// Night map (land, coast, county/state lines, towns; drawn on the PC, flow.h) with the birds as drifting
// streams heading the way the radar says, thicker and warmer the more are aloft. Panel: the count
// ("412,000 BIRDS ALOFT"), heading, speed and height, the curve through the night with a mark for now, and a
// season line that cuts between facts (peak dates, species likely moving, last big night, what winters here).
// Quiet nights and daytime replay the last big night as dim streams, marked REPLAY in amber.
// Touch: tap = next view (county, Maine, Northeast); swipe left/right = next/previous season line.
// Full 480x480 through pixels.h (no LVGL). Data: companion/sensecap/migration.py through the set_migration
// action (tab-separated lines: base, places, view, field, meta, night, replay, ctx, info; see migration.py).
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#define FLOW_MAP_H 330
#define FLOW_PARTICLES 1800
#include "pixels.h"
#include "flow.h"

namespace migration {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "migration.h must be included before pixels.h");

static const int MAP_H = flow::MAP_H, NCTX = 8, BINS = 48;
static const uint32_t CTX_MS = 7000;
static const uint32_t LIVE[8] = {0x27507A, 0x2F6FA8, 0x3D9BD1, 0x62C6E0, 0x9BE0D0, 0xE9E2A0, 0xFFC56B, 0xFFF3D6};
static const uint32_t GHOST[8] = {0x243446, 0x2A3F55, 0x314B63, 0x3B5870, 0x48667C, 0x5A7486, 0x6E8290, 0x84929C};

inline uint16_t C_TXT, C_DIM, C_FAINT, C_PANEL, C_RULE, C_SHADOW, C_NONE, C_AMBER, C_WARM, C_NOW;
inline flow::Field fields[flow::NV];
inline std::string view_name[flow::NV], head[flow::NV], line2[flow::NV];
inline char mode[flow::NV] = {'-', '-', '-'};
inline int level[flow::NV] = {0, 0, 0};
inline std::string night_label = "TONIGHT", night_peak, replay, status = "WAITING", clock_txt;
inline uint8_t bins[BINS];
inline int night_now = -1, nticks = 0, tick_bin[12];
inline char tick_txt[12][4];
inline std::string ctx_label[NCTX], ctx_text[NCTX];
inline int nctx = 0, ctx_at = 0;
inline int view = 0, shown_view = -1;
inline char shown_mode = 0;
inline uint32_t ctx_ms = 0, rx_ms = 0;

inline int tw(const std::string &s, int sc) { return s.empty() ? 0 : px::text_width(s.c_str(), sc); }
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc) { px::text(x, y, s.c_str(), c, sc); }
inline void txt_sh(int x, int y, const std::string &s, uint16_t c, int sc) {
  px::text(x + 1, y + 1, s.c_str(), C_SHADOW, sc);
  px::text(x, y, s.c_str(), c, sc);
}
inline std::string fit(const std::string &s, int sc, int width) {
  int n = width / (6 * sc);
  return (int) s.size() <= n ? s : s.substr(0, n);
}
inline bool ghost(char m) { return m == 'R' || m == 'D'; }

// ---- data from the PC ---------------------------------------------------------------------------
inline void update(const std::string &data) {
  std::string f[7];
  size_t p = 0;
  while (p < data.size()) {
    size_t end = data.find('\n', p);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(p, end - p);
    p = end + 1;
    int n = px::split(line, f, 7);
    int a = n > 1 ? atoi(f[1].c_str()) : 0;
    bool vok = a >= 0 && a < flow::NV;
    if (n >= 4 && f[0] == "base") {
      flow::take_base(a, atoi(f[2].c_str()), f[3]);
      if (a == view && flow::cls_ok[a]) shown_view = -1;
    } else if (n >= 3 && f[0] == "places") {
      flow::take_places(a, f[2]);
      if (a == view) shown_view = -1;
    } else if (n >= 3 && f[0] == "view" && vok) {
      view_name[a] = f[2];
    } else if (n >= 3 && f[0] == "field" && vok) {
      flow::take_field(fields[a], f[2]);
    } else if (n >= 6 && f[0] == "meta" && vok) {
      mode[a] = f[2].empty() ? '-' : f[2][0];
      head[a] = f[3], line2[a] = f[4];
      level[a] = std::max(0, std::min(7, atoi(f[5].c_str())));
    } else if (n >= 4 && f[0] == "night") {
      night_label = f[1];
      for (int i = 0; i < BINS; i++)
        bins[i] = (int) f[2].size() >= i * 2 + 2 ? flow::hexv(f[2][i * 2]) * 16 + flow::hexv(f[2][i * 2 + 1]) : 0;
      night_now = atoi(f[3].c_str());
      nticks = 0;
      if (n >= 5) {
        const char *s = f[4].c_str();
        while (*s && nticks < 12) {
          int b = 0, h = 0;
          if (sscanf(s, "%d:%d", &b, &h) == 2) {
            tick_bin[nticks] = b;
            snprintf(tick_txt[nticks], 4, "%d", h % 100);
            nticks++;
          }
          s = strchr(s, ',');
          if (!s) break;
          s++;
        }
      }
      night_peak = n >= 6 ? f[5] : "";
    } else if (f[0] == "replay") {
      replay = n >= 2 ? f[1] : "";
    } else if (n >= 3 && f[0] == "ctx" && f[1] == "n") {
      nctx = std::max(0, std::min(NCTX, atoi(f[2].c_str())));
      if (ctx_at >= nctx) ctx_at = 0;
    } else if (n >= 4 && f[0] == "ctx" && a >= 0 && a < NCTX) {
      ctx_label[a] = f[2], ctx_text[a] = f[3];
    } else if (n >= 2 && f[0] == "info") {
      status = f[1];
      clock_txt = n >= 3 ? f[2] : "";
    }
  }
  rx_ms = esphome::millis();
}

// ---- drawing ------------------------------------------------------------------------------------
inline void draw_top() {
  txt_sh(8, 8, view_name[view].empty() ? status : view_name[view], C_TXT, 2);
  std::string r;
  uint16_t c = C_DIM;
  if (status == "NO DATA" || status == "NO RADAR") r = status, c = C_NONE;
  else if (ghost(mode[view]) && !replay.empty()) r = "REPLAY " + replay, c = C_AMBER;
  else r = clock_txt;
  txt_sh(px::W - 8 - tw(r, 2), 8, r, c, 2);
}

inline void draw_panel(uint32_t now) {
  const int y0 = MAP_H;
  px::rect(0, y0, px::W, px::H - y0, C_PANEL);
  px::hline(0, y0, px::W, C_RULE);
  bool live = mode[view] == 'L';
  if (head[view].empty()) txt(12, y0 + 9, "WAITING FOR PC", C_DIM, 3);
  else txt(12, y0 + 9, fit(head[view], 3, px::W - 24), live ? C_WARM : C_TXT, 3);
  txt(12, y0 + 36, fit(line2[view], 2, px::W - 24), C_DIM, 2);

  // the night: sunset at the left edge, sunrise at the right
  const int cx = 12, cw = 456, cy = y0 + 58, ch = 44;
  px::hline(cx, cy + ch, cw, C_RULE);
  for (int i = 0; i < BINS; i++) {
    int x = cx + i * cw / BINS, w = (i + 1) * cw / BINS - i * cw / BINS - 1;
    int h = bins[i] * (ch - 10) / 255;
    if (bins[i] && h < 2) h = 2;
    if (h) px::rect(x, cy + ch - h, w, h, px::hex(LIVE[std::min(7, 1 + bins[i] / 40)]));
    else px::rect(x, cy + ch - 1, w, 1, C_FAINT);
  }
  if (night_now >= 0 && night_now < BINS) {
    int x = cx + night_now * cw / BINS + cw / BINS / 2;
    px::vline(x, cy + 9, ch - 9, C_NOW);
  }
  px::text(cx, cy, night_label.c_str(), C_FAINT, 1);
  px::text(cx + cw - px::text_width(night_peak.c_str(), 1), cy, night_peak.c_str(), C_DIM, 1);
  for (int i = 0; i < nticks; i++) {
    int x = cx + tick_bin[i] * cw / BINS;
    if (x < cx + 4 || x > cx + cw - 12) continue;
    px::vline(x, cy + ch + 1, 3, C_FAINT);
    px::text(x - px::text_width(tick_txt[i], 1) / 2, cy + ch + 6, tick_txt[i], C_FAINT, 1);
  }

  if (nctx) {
    if (now - ctx_ms > CTX_MS) ctx_at = (ctx_at + 1) % nctx, ctx_ms = now;
    int k = ctx_at % nctx;
    px::text(12, y0 + 121, ctx_label[k].c_str(), C_FAINT, 1);
    // which of the lines is showing
    for (int i = 0; i < nctx; i++) px::rect(px::W - 12 - (nctx - i) * 7, y0 + 123, 5, 2, i == k ? C_DIM : C_RULE);
    txt(12, y0 + 132, fit(ctx_text[k], 2, px::W - 24), C_TXT, 2);
  }
}

// ---- touch ----------------------------------------------------------------------------------
inline void handle_touch(uint32_t now) {
  px::Event e = px::poll();
  if (e == px::TAP) view = (view + 1) % flow::NV;
  else if (e == px::SWIPE_LEFT && nctx) ctx_at = (ctx_at + 1) % nctx, ctx_ms = now;
  else if (e == px::SWIPE_RIGHT && nctx) ctx_at = (ctx_at + nctx - 1) % nctx, ctx_ms = now;
}

// ---- entry points ---------------------------------------------------------------------------------
inline void init() {
  C_TXT = px::hex(0xE6ECF2), C_DIM = px::hex(0x8A9BB0), C_FAINT = px::hex(0x50627A);
  C_PANEL = px::hex(0x0A131D), C_RULE = px::hex(0x1F3042), C_SHADOW = px::hex(0x02060A);
  C_NONE = px::hex(0xFF6B5E), C_AMBER = px::hex(0xFFB547), C_WARM = px::hex(0xFFE9B8), C_NOW = px::hex(0xFFFFFF);
  static const uint32_t NIGHT[7] = {0x040A14, 0x101922, 0x447A72, 0x274B60, 0x34485E, 0x566A82, 0x1F2C38};
  for (int i = 0; i < 7; i++) flow::COL[i] = NIGHT[i];
  flow::C_LABEL = 0x7B8CA2;
  flow::init();
  flow::set_ramp(LIVE, 1.3f);
  flow::decay = 2;
  memset(bins, 0, sizeof bins);
}

inline void frame() {
  if (!flow::base) return;
  uint32_t now = esphome::millis();
  handle_touch(now);
  if (rx_ms && now - rx_ms > 45 * 60000u) status = "NO DATA";
  if (view != shown_view) {
    flow::compose_base(view);
    flow::clear_trails();
    shown_view = view;
    shown_mode = 0;
  }
  char m = mode[view];
  if (m != shown_mode) {
    flow::set_ramp(ghost(m) ? GHOST : LIVE, 1.3f);
    shown_mode = m;
    flow::full = true;
  }
  int active = flow::NP * level[view] / 7;
  if (ghost(m)) active = active * 2 / 3;
  flow::step(fields[view], active, [](const flow::Sample &s, const flow::Particle &p, float &dx, float &dy, int &c) {
    float sp = sqrtf(s.u * s.u + s.v * s.v);
    if (sp < 1.0f) return false;
    if (p.age == 0 && (int) (px::rnd() & 255) > (int) s.a + 40) return false;  // fewer where it is thin
    float k = (0.45f + sp * 0.018f) / sp;
    float j = ((int) p.phase - 128) * 0.0012f;                                // each bird a little off the mean
    dx = (s.u - s.v * j) * k, dy = -(s.v + s.u * j) * k;
    c = (int) s.a / 32 + (p.phase & 1);
    if (c > 7) c = 7;
    return true;
  });
  flow::render();
  draw_top();
  draw_panel(now);
  px::present();
}

}  // namespace migration
