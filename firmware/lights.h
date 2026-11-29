// Lights: a chart of Casco Bay and its approaches where every lighthouse and lit buoy flashes its real light
// characteristic, colour and period, phase-locked to the clock (the same second always looks the same).
// Each aid's on/off sequence is baked into lights_map.h by companion/sensecap/lights.py --make-map from
// OpenSeaMap seamark tags (after the USCG Light List). Lamps ease on and off; big lights throw a loom across
// the water out to their nominal range, shortened by the real visibility; sectored lights show their sectors.
// By day (real sun) the chart is a paper chart with daymarks and the lights are off, unless visibility is low;
// in fog the fog signals ring on screen at their real periods. Tidal flats cover and uncover with the tide.
// Strip: the selected light, its characteristic spelled out, height, range, fog signal, year first lit, a
// timeline of its pattern with a moving now-marker, visibility and tide.
// Touch: tap a light to select it; swipe sideways for PORTLAND HARBOR / CASCO BAY / COAST; swipe up for the
// IDENTIFY list (lights in range of the selected one, by bearing, flashing); swipe down to go back.
// The chart needs nothing from the PC: time comes from SNTP. The PC companion adds, through set_lights:
//   clock unix utc_offset | wx visibility_m source | tide feet trend next_kind next_unix
//   b s | sh lat_e5 lon_e5 cog sog length | e s
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include "seakit.h"

#include "lights_map.h"

namespace lights {

static_assert(px::W == 480 && px::SCALE == 1, "lights.h must be included before pixels.h");

using sea::DEG;
using sea::MAP_H;
using sea::MAP_Y;
using sea::STRIP_Y;

static const int NA = sizeof(AIDS) / sizeof(AIDS[0]), NPLACE = sizeof(PLACES) / sizeof(PLACES[0]);
static const int GW = 120, GH = 90, MAXLOOM = 24, MAXSHIP = 24, ROWS = 13;
static const float SUN_LAT = 43.65f, SUN_LON = -70.2f;
static const uint8_t RGB[4][3] = {{255, 232, 180}, {255, 58, 44}, {50, 255, 130}, {255, 196, 40}};  // W R G Y
static const uint8_t BAYER[4][4] = {{0, 4, 1, 5}, {6, 2, 7, 3}, {1, 5, 0, 4}, {7, 3, 6, 2}};

struct Loom { int aid, x0, y0, w, h; uint8_t *a; };  // a: 6 bits strength, 2 bits fixed sector colour (0 = the lamp's)
struct Ship { float lat, lon, cog, sog; int len; uint32_t at; };

inline uint16_t *bg = nullptr, *lb = nullptr;
inline uint8_t *mask = nullptr, *pool = nullptr, *lit = nullptr, *lcol = nullptr;
inline int16_t *ax = nullptr, *ay = nullptr;
inline Loom looms[MAXLOOM];
inline Ship ships[MAXSHIP], ships_in[MAXSHIP];
inline int nloom = 0, nships = 0, nships_in = 0;
inline int view = 1, mode = 0, sel = 0, vantage = 0;
inline bool ready = false, want_start = false, pc_seen = false;
inline int build_y = -1, bg_key = -1, loom_key = -1;
inline float vis_m = -1, tide_ft = NAN;
inline char trend = 'S', next_kind = 0, vis_src[8] = "";
inline uint32_t next_at = 0, rx_ms = 0;
inline int tz_off = -5 * 3600;
inline float dl = 0, lamps = 1;   // daylight 0..1; how far the lamps are on
inline uint16_t C_PANEL, C_RULE, C_TXT, C_DIM, C_FAINT, C_NAME, C_PLACE, C_LAND, C_EDGE, C_FLAT, C_BAND[6];

inline float vis_nm() { return vis_m < 0 ? 10.0f : vis_m / 1852.0f; }
inline float vis_k() { return sea::clampf(vis_nm() / 10.0f, 0.06f, 1.0f); }
inline bool foggy() { return vis_m >= 0 && vis_nm() < 2.0f; }
inline void proj(int v, int32_t lat, int32_t lon, float &x, float &y) {
  const Chart &c = CHARTS[v];
  x = 240 + (lon * 1e-5f - c.lon) * 60 * cosf(c.lat * DEG) * c.ppn;
  y = MAP_Y + MAP_H / 2 - (lat * 1e-5f - c.lat) * 60 * c.ppn;
}
inline bool on_map(float x, float y, float pad = 0) { return x >= -pad && x < 480 + pad && y >= MAP_Y - pad && y < STRIP_Y + pad; }
inline bool major(const Aid &a) { return a.shape == 0 && a.range >= 80; }

// ---- the lamp: how bright (0..1) an aid is at this millisecond, and in which colour ----------------------
inline float level(const Aid &a, uint64_t ms, uint8_t &col) {
  col = a.col;
  if (a.period == 0 || a.n == 0) return 1;
  int t = (int) (ms % a.period);
  float best = 0;
  for (int i = 0; i < a.n; i++) {
    const Flash &f = FLASHES[a.first + i];
    int dt = t - f.at;
    if (dt < 0) dt += a.period;
    float rise = a.rot ? 240 : 70, fall = a.rot ? 300 : 170;  // a rotating beam swells and fades; a lamp is quicker
    if (f.lit <= 320 && !a.rot) rise = 45, fall = 110;
    float peak = 1 - expf(-f.lit / rise), v;
    if (dt <= f.lit) v = 1 - expf(-dt / rise);
    else v = peak * expf(-(dt - f.lit) / fall);
    if (a.rot) v /= peak;
    if (v > best) best = v, col = f.col;
  }
  return best;
}

// ---- background: chart, daymarks, names ---------------------------------------------------------------
inline void colours() {
  C_PANEL = px::hex(0x070B11), C_RULE = px::hex(0x1C2A38), C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x9AAABB);
  C_FAINT = px::hex(0x5C6E84);
  static const uint32_t NIGHT[6] = {0x0D2431, 0x0B1F2C, 0x091A26, 0x071520, 0x05101A, 0x040C14};
  static const uint32_t DAY[6] = {0x79A9C4, 0x8DB8CF, 0xA2C6D8, 0xB5D2E0, 0xC6DDE7, 0xD3E5EC};
  for (int i = 0; i < 6; i++) C_BAND[i] = px::mix(px::hex(NIGHT[i]), px::hex(DAY[i]), dl);
  C_LAND = px::mix(px::hex(0x06080A), px::hex(0xC2B585), dl);
  C_EDGE = px::mix(px::hex(0x26343F), px::hex(0x75693F), dl);
  C_NAME = px::mix(px::hex(0xC8D2DC), px::hex(0x1C2228), dl);
  C_PLACE = px::mix(px::hex(0x3F4E5C), px::hex(0x8A7F58), dl);
  float e = std::isnan(tide_ft) ? 0.5f : sea::smooth((5.5f - tide_ft) / 5.0f);  // flats: bare at low water
  C_FLAT = px::mix(C_BAND[0], px::mix(px::hex(0x161D17), px::hex(0xA7B58A), dl), e);
}
inline int band(int d) { return d < 3 ? 0 : d < 10 ? 1 : d < 20 ? 2 : d < 40 ? 3 : d < 70 ? 4 : 5; }

inline void load_view() {
  memset(mask, 0, 480 * MAP_H);
  sea::unrle(CHARTS[view].land, mask, 1);
  sea::unrle(CHARTS[view].flat, mask, 2);
  for (int i = 0; i < NA; i++) {
    float x, y;
    proj(view, AIDS[i].lat, AIDS[i].lon, x, y);
    ax[i] = (int16_t) sea::clampf(x, -30000, 30000), ay[i] = (int16_t) sea::clampf(y, -30000, 30000);
  }
}

inline void build_rows(int y0, int y1) {
  const uint8_t *D = CHARTS[view].depth;
  for (int y = y0; y < y1; y++) {
    uint16_t *row = bg + (MAP_Y + y) * 480;
    const uint8_t *m = mask + y * 480;
    int gy = std::min(GH - 2, y / 4), fy = y - gy * 4;
    for (int x = 0; x < 480; x++) {
      if (m[x] & 1) {
        bool edge = (x > 0 && !(m[x - 1] & 1)) || (x < 479 && !(m[x + 1] & 1)) || (y > 0 && !(m[x - 480] & 1)) ||
                    (y < MAP_H - 1 && !(m[x + 480] & 1));
        row[x] = edge ? C_EDGE : C_LAND;
      } else if (m[x] & 2) {
        row[x] = C_FLAT;
      } else {
        int gx = std::min(GW - 2, x / 4), fx = x - gx * 4;
        const uint8_t *q = D + gy * GW + gx;
        int d = (q[0] * (4 - fx) * (4 - fy) + q[1] * fx * (4 - fy) + q[GW] * (4 - fx) * fy + q[GW + 1] * fx * fy) >> 4;
        row[x] = C_BAND[band(d)];
      }
    }
  }
}

// What each aid looks like with its light off: a tower, or a buoy in its own colours.
inline void daymark(const Aid &a, int x, int y) {
  uint16_t dark = px::mix(px::hex(0x1B242C), px::hex(0x1A1A1A), dl);
  auto day = [&](uint32_t c, float night_k) { return px::mix(px::mix(C_BAND[2], px::hex(c), night_k), px::hex(c), dl); };
  switch (a.shape) {
    case 0: {
      uint16_t body = day(0xF4F1E6, 0.30f);
      int h = major(a) ? 9 : 7;
      px::rect(x - 2, y - h + 3, 5, h, dark);
      px::rect(x - 1, y - h + 4, 3, h - 2, body);
      px::rect(x - 2, y - h + 1, 5, 2, dark);
      px::rect(x - 3, y + 3, 7, 1, dark);
      break;
    }
    case 1: sea::tri(x - 3.5f, y + 3, x + 3.5f, y + 3, x, y - 4, day(0xD8362B, 0.35f)); break;
    case 2: px::rect(x - 2, y - 3, 5, 6, day(0x1F9A52, 0.35f)); break;
    case 3: px::disc(x, y, 3, day(0xE9E6DC, 0.25f)), px::rect(x, y - 3, 1, 7, day(0xD8362B, 0.4f)); break;
    case 5: px::disc(x, y, 2, day(0xE8B91E, 0.35f)); break;
    case 6: px::disc(x, y, 3, dark), px::rect(x - 3, y, 7, 1, day(0xD8362B, 0.4f)); break;
    default: px::rect(x, y - 4, 1, 8, dark), px::rect(x - 1, y - 5, 3, 3, day(a.col == 1 ? 0xD8362B : a.col == 2 ? 0x1F9A52 : 0xE9E6DC, 0.3f));
  }
}

struct Box {
  int x, y, w, h;
  bool hits(const Box &o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
};

inline void finish_bg() {
  uint16_t *save = px::buf;
  px::buf = bg;
  static Box taken[64];
  int nt = 0;
  auto place = [&](int x, int y, const char *s, uint16_t c, bool around) {
    int w = sea::tw(s, 2) + 4, h = 18;
    Box cand[5] = {{x + 8, y - 8, w, h}, {x - 8 - w, y - 8, w, h}, {x - w / 2, y - 26, w, h}, {x - w / 2, y + 9, w, h},
                   {x - w / 2, y - 8, w, h}};
    for (int k = around ? 0 : 4; k < (around ? 4 : 5); k++) {
      Box &b = cand[k];
      if (b.x < 2 || b.y < MAP_Y + 2 || b.x + b.w > 478 || b.y + b.h > STRIP_Y - 2) continue;
      bool clash = false;
      for (int i = 0; i < nt && !clash; i++) clash = b.hits(taken[i]);
      if (clash) continue;
      if (nt < 64) taken[nt++] = b;
      px::text(b.x + 2, b.y + 2, s, c, 2);
      return;
    }
  };
  taken[nt++] = {330, STRIP_Y - 24, 150, 24};  // the scale bar
  for (int i = NA - 1; i >= 0; i--)
    if (on_map(ax[i], ay[i], 6)) daymark(AIDS[i], ax[i], ay[i]);
  auto named = [&](int i) {
    const Aid &a = AIDS[i];
    return a.shape == 0 && a.year && on_map(ax[i], ay[i]) && a.range >= (view == 2 ? 110 : view == 1 ? 90 : 0);
  };
  for (int i = 0; i < NA && nt < 40; i++)
    if (named(i)) taken[nt++] = {ax[i] - 6, ay[i] - 8, 13, 14};
  for (int i = 0; i < NA; i++) {  // lighthouse names: the table has the named ones first
    const Aid &a = AIDS[i];
    if (!named(i)) continue;
    char b[28];
    snprintf(b, sizeof b, "%s", a.name);
    char *cut = strstr(b, " LIGHT");
    if (!cut) cut = strstr(b, " LT");
    if (cut) *cut = 0;
    place(ax[i], ay[i], b, C_NAME, true);
  }
  for (int i = 0; i < NPLACE; i++) {
    if (!(PLACES[i].views & (1 << view))) continue;
    float x, y;
    proj(view, PLACES[i].lat, PLACES[i].lon, x, y);
    if (on_map(x, y)) place((int) x, (int) y, PLACES[i].name, C_PLACE, false);
  }
  // scale bar, bottom right of the chart
  float nm = view == 0 ? 0.5f : view == 1 ? 2 : 5;
  int w = (int) (nm * CHARTS[view].ppn);
  char b[12];
  snprintf(b, sizeof b, view == 0 ? "0.5 NM" : "%d NM", (int) nm);
  int x1 = 470 - sea::tw(b, 2) - 6;
  px::rect(x1 - w, STRIP_Y - 10, w, 2, C_NAME), px::rect(x1 - w, STRIP_Y - 14, 1, 6, C_NAME), px::rect(x1, STRIP_Y - 14, 1, 6, C_NAME);
  px::text(x1 + 6, STRIP_Y - 17, b, C_NAME, 2);
  px::rect(0, 0, 480, MAP_Y, C_PANEL), px::rect(0, STRIP_Y, 480, 480 - STRIP_Y, C_PANEL);
  px::hline(0, MAP_Y - 1, 480, C_RULE), px::hline(0, STRIP_Y, 480, C_RULE);
  px::buf = save;
}

// ---- looms: where each big light's glow falls on the water, worked out once per view and visibility ----
inline void build_looms() {
  nloom = 0;
  float vk = vis_k(), ppn = CHARTS[view].ppn;
  for (int i = 0; i < NA && nloom < MAXLOOM; i++) {
    const Aid &a = AIDS[i];
    if (a.range < 80) continue;
    float R = a.range * 0.1f * vk * ppn / 4;  // in cells
    float cx = ax[i] / 4.0f, cy = (ay[i] - MAP_Y) / 4.0f;
    int x0 = std::max(0, (int) (cx - R)), x1 = std::min(GW - 1, (int) (cx + R));
    int y0 = std::max(0, (int) (cy - R)), y1 = std::min(GH - 1, (int) (cy + R));
    if (x0 > x1 || y0 > y1 || R < 2) continue;
    Loom &l = looms[nloom];
    l.aid = i, l.x0 = x0, l.y0 = y0, l.w = x1 - x0 + 1, l.h = y1 - y0 + 1, l.a = pool + nloom * GW * GH;
    float gain = 14 + 14 * std::min(1.0f, 60.0f / R);  // a wide loom is spread thin
    for (int y = y0; y <= y1; y++)
      for (int x = x0; x <= x1; x++) {
        float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = sqrtf(dx * dx + dy * dy) / R;
        uint8_t v = 0;
        if (d < 1) {
          float f = (1 - d) * (1 - d);
          int s = (int) (gain * f + 30 * expf(-d * R * 0.35f));
          int col = 0;
          if (a.nsec) {
            float brg = atan2f(-dx, dy) / DEG;  // bearing of the light from this water
            if (brg < 0) brg += 360;
            for (int k = 0; k < a.nsec; k++) {
              const Sector &sc = SECTORS[a.sec0 + k];
              float span = fmodf(sc.to - sc.from + 360, 360), off = fmodf(brg - sc.from + 360, 360);
              if (off <= span && sc.col) col = sc.col;
            }
          }
          v = (uint8_t) (std::min(63, s) | col << 6);
        }
        l.a[(y - y0) * l.w + (x - x0)] = v;
      }
    nloom++;
  }
}

inline void draw_looms(float on) {
  memset(lb, 0, GW * GH * 3 * 2);
  bool any = false;
  for (int k = 0; k < nloom; k++) {
    const Loom &l = looms[k];
    int b = (int) (lit[l.aid] * on);
    if (b < 6) continue;
    any = true;
    const uint8_t *dyn = RGB[lcol[l.aid]];
    for (int y = 0; y < l.h; y++) {
      const uint8_t *s = l.a + y * l.w;
      uint16_t *d = lb + ((l.y0 + y) * GW + l.x0) * 3;
      for (int x = 0; x < l.w; x++, d += 3) {
        int v = (s[x] & 63) * b;  // up to 16065
        if (!v) continue;
        const uint8_t *c = s[x] >> 6 ? RGB[s[x] >> 6] : dyn;
        d[0] += (v * c[0]) >> 14, d[1] += (v * c[1]) >> 14, d[2] += (v * c[2]) >> 14;
      }
    }
  }
  if (!any) return;
  for (int gy = 0; gy < GH; gy++)
    for (int gx = 0; gx < GW; gx++) {
      const uint16_t *c = lb + (gy * GW + gx) * 3;
      if (!(c[0] | c[1] | c[2])) continue;
      int r8 = std::min(248, c[0] * 10 >> 4), g8 = std::min(504, c[1] * 10 >> 3), b8 = std::min(248, c[2] * 10 >> 4);
      for (int j = 0; j < 4; j++) {
        int y = gy * 4 + j;
        if (y >= MAP_H) break;
        uint16_t *row = px::buf + (MAP_Y + y) * 480 + gx * 4;
        const uint8_t *m = mask + y * 480 + gx * 4;
        for (int i = 0; i < 4; i++) {
          if (m[i] & 1) continue;
          int t = BAYER[j][i];
          uint16_t p = row[i];
          int r = (p >> 11) + ((r8 + t) >> 3), g = ((p >> 5) & 63) + ((g8 + t) >> 3), b = (p & 31) + ((b8 + t) >> 3);
          row[i] = (uint16_t) (std::min(31, r) << 11 | std::min(63, g) << 5 | std::min(31, b));
        }
      }
    }
}

inline void ring_add(int cx, int cy, int r, int v) {
  int x = r, y = 0, err = 1 - r;
  auto p = [&](int px_, int py_) {
    if (py_ >= MAP_Y && py_ < STRIP_Y) px::add_light(px_, py_, v, v, v);
  };
  while (x >= y) {
    p(cx + x, cy + y), p(cx + y, cy + x), p(cx - y, cy + x), p(cx - x, cy + y);
    p(cx - x, cy - y), p(cx - y, cy - x), p(cx + y, cy - x), p(cx + x, cy - y);
    y++;
    if (err < 0) err += 2 * y + 1;
    else x--, err += 2 * (y - x) + 1;
  }
}

inline void draw_lamps(uint64_t ms, float on) {
  float vk = 0.45f + 0.55f * vis_k();
  for (int i = NA - 1; i >= 0; i--) {
    const Aid &a = AIDS[i];
    bool in = on_map(ax[i], ay[i], 12);
    bool loom = a.range >= 80;
    if (!in && !loom) {
      lit[i] = 0;
      continue;
    }
    uint8_t col;
    float b = level(a, ms, col);
    lit[i] = (uint8_t) (b * 255), lcol[i] = col;
    if (!in || on < 0.02f) continue;
    const uint8_t *c = RGB[col];
    float r = a.shape == 0 ? (major(a) ? 13 : 8) : 5.5f + a.range * 0.02f;
    if (view == 0) r *= 1.25f;
    float k = b * on * vk;
    sea::glow(ax[i], ay[i], r, c[0], c[1], c[2], k);
    if (k > 0.25f) {
      uint16_t core = px::mix(px::rgb(c[0], c[1], c[2]), 0xFFFF, 0.55f);
      if (a.shape == 0) px::rect(ax[i] - 1, ay[i] - 1, 3, 3, core);
      else px::rect(ax[i], ay[i] - 1, 1, 3, core), px::rect(ax[i] - 1, ay[i], 3, 1, core);
    }
  }
}

// Fog signals, seen not heard: a ring leaves the horn at every blast; bells and whistles ring with the swell.
inline void draw_fog(uint64_t ms) {
  for (int i = 0; i < NA; i++) {
    const Aid &a = AIDS[i];
    if (!a.fog || !on_map(ax[i], ay[i])) continue;
    uint32_t per = a.fog == 1 ? std::max(5, (int) a.fog_s) * 1000u : 4200u + sea::hash32(i) % 2600u;
    uint32_t t = (uint32_t) ((ms + sea::hash32(i * 7 + 1) % per) % per);
    float life = a.fog == 1 ? 4000 : 2000;
    if (t > life) continue;
    float f = t / life;
    int r = (int) ((a.fog == 1 ? 34 : 16) * (0.15f + 0.85f * f));
    int v = (int) ((a.fog == 1 ? 150 : 90) * (1 - f) * (1 - f));
    ring_add(ax[i], ay[i], r, v);
    if (a.fog == 1) ring_add(ax[i], ay[i], r + 1, v / 2);
  }
}

inline void draw_ships(float on) {
  uint32_t now = esphome::millis();
  for (int i = 0; i < nships; i++) {
    const Ship &s = ships[i];
    float dt = std::min(240.0f, (now - s.at) / 1000.0f), d = s.sog > 0.5f ? s.sog * dt / 3600 / 60 : 0;
    float hx = sinf(s.cog * DEG), hy = -cosf(s.cog * DEG), x, y;
    proj(view, (int32_t) ((s.lat + cosf(s.cog * DEG) * d) * 1e5f),
         (int32_t) ((s.lon + sinf(s.cog * DEG) * d / cosf(s.lat * DEG)) * 1e5f), x, y);
    if (!on_map(x, y, -4)) continue;
    if (on < 0.5f) {
      sea::arrow(x, y, hx, hy, s.len > 100 ? 10 : 7, s.len > 100 ? 3 : 2.2f, px::hex(0x30363C), px::hex(0xE6E2D2));
    } else {  // running lights: red to port, green to starboard, a white masthead light
      px::add_light((int) (x - hy * 2 + hx), (int) (y + hx * 2 + hy), 0, 110, 50);
      px::add_light((int) (x + hy * 2 + hx), (int) (y - hx * 2 + hy), 130, 20, 14);
      px::add_light((int) x, (int) y, 120, 112, 90);
      if (s.len > 100) px::add_light((int) (x - hx * 3), (int) (y - hy * 3), 110, 104, 84);
    }
  }
}

// ---- top line and strip ---------------------------------------------------------------------------
inline void draw_top() {
  char b[16];
  sea::txt(8, 6, CHARTS[view].name, C_TXT, 2);
  const char *st = foggy() ? "FOG" : dl > 0.85f ? "DAY" : dl < 0.1f ? "NIGHT" : "TWILIGHT";
  sea::txt_c(300, 6, st, foggy() ? px::hex(0xFFB547) : C_DIM, 2);
  sea::hhmm(sea::now_s(), tz_off, b, sizeof b);
  sea::txt_r(472, 6, b, C_TXT, 2);
}

inline void draw_timeline(const Aid &a, uint64_t ms, int y) {
  int x0 = 12, w = 456;
  px::rect(x0, y, w, 9, px::hex(0x121A24));
  uint16_t on = px::rgb(RGB[a.col][0], RGB[a.col][1], RGB[a.col][2]);
  if (a.period == 0 || a.n == 0) {
    px::rect(x0, y + 1, w, 7, on);
    return;
  }
  int reps = a.period < 3000 ? (6000 + a.period - 1) / a.period : 1, span = a.period * reps;
  for (int r = 0; r < reps; r++)
    for (int i = 0; i < a.n; i++) {
      const Flash &f = FLASHES[a.first + i];
      int fx = x0 + (int) ((int64_t) (r * a.period + f.at) * w / span), fw = std::max(2, (int) ((int64_t) f.lit * w / span));
      px::rect(fx, y + 1, std::min(fw, x0 + w - fx), 7, px::rgb(RGB[f.col][0], RGB[f.col][1], RGB[f.col][2]));
    }
  int nx = x0 + (int) ((ms % span) * w / span);
  px::rect(nx, y - 3, 2, 15, 0xFFFF);
}

inline void conditions(char *b, size_t n) {
  if (!pc_seen) {
    snprintf(b, n, "WAITING FOR PC");
    return;
  }
  char v[20] = "VIS --", t[28] = "TIDE --";
  if (vis_m >= 0) {
    float mi = vis_m / 1609.344f;
    if (mi < 3) snprintf(v, sizeof v, "VIS %.1f MI", mi);
    else snprintf(v, sizeof v, "VIS %d MI", (int) std::min(10.0f, mi + 0.5f));
  }
  bool nxt = next_kind && next_at;
  if (!std::isnan(tide_ft) && nxt) snprintf(t, sizeof t, "TIDE %.1f FT", tide_ft);
  else if (!std::isnan(tide_ft)) snprintf(t, sizeof t, "TIDE %.1f FT %s", tide_ft, trend == 'R' ? "RISING" : trend == 'F' ? "FALLING" : "SLACK");
  else if (next_kind) snprintf(t, sizeof t, "TIDE");
  char h[8] = "";
  if (nxt) sea::hhmm(next_at, tz_off, h, sizeof h);
  snprintf(b, n, "%s   %s%s%s", v, t, *h ? (next_kind == 'H' ? "   HIGH " : "   LOW ") : "", h);
}

inline void draw_strip(uint64_t ms) {
  const Aid &a = AIDS[sel];
  uint16_t c = px::mix(px::rgb(RGB[a.col][0], RGB[a.col][1], RGB[a.col][2]), 0xFFFF, 0.35f);
  char b[64];
  int cw = sea::tw(a.chr, 2);
  sea::txt(12, 390, a.name, c, 2, 468 - cw - 24);
  sea::txt_r(468, 390, a.chr, C_TXT, 2);
  sea::txt(12, 409, a.said, C_TXT, 2, 456);
  int n = 0;
  b[0] = 0;
  if (a.height) n += snprintf(b + n, sizeof b - n, "%d FT   ", a.height);
  if (a.range) n += snprintf(b + n, sizeof b - n, "%d MI   ", (a.range + 5) / 10);
  static const char *FOG[5] = {"", "HORN", "BELL", "WHISTLE", "GONG"};
  if (a.fog && a.fog_s) n += snprintf(b + n, sizeof b - n, "%s %dS   ", FOG[a.fog], a.fog_s);
  else if (a.fog) n += snprintf(b + n, sizeof b - n, "%s   ", FOG[a.fog]);
  if (a.year) n += snprintf(b + n, sizeof b - n, "LIT %d", a.year);
  sea::txt(12, 428, b, C_DIM, 2, 456);
  draw_timeline(a, ms, 449);
  conditions(b, sizeof b);
  sea::txt(12, 463, b, pc_seen ? C_DIM : C_FAINT, 2, 456);
}

// ---- identify: the lights in range of the vantage, by bearing, as a navigator would pick them out ----
struct Seen { int16_t aid, brg; float nm; };
inline Seen seen[ROWS];
inline int nseen = 0;

inline void find_seen() {
  const Aid &v = AIDS[vantage];
  float k = cosf(v.lat * 1e-5f * DEG), vk = vis_k();
  float score[ROWS];
  nseen = 0;
  for (int i = 0; i < NA; i++) {
    if (i == vantage) continue;
    const Aid &a = AIDS[i];
    float dx = (a.lon - v.lon) * 1e-5f * 60 * k, dy = (a.lat - v.lat) * 1e-5f * 60, d = hypotf(dx, dy);
    float reach = std::max(1.0f, a.range * 0.1f) * vk;
    if (d > reach || d < 0.02f) continue;
    float sc = reach - d + (a.shape == 0 ? 4 : 0);
    int at = nseen;
    if (nseen == ROWS) {
      at = 0;
      for (int j = 1; j < ROWS; j++)
        if (score[j] < score[at]) at = j;
      if (score[at] >= sc) continue;
    } else nseen++;
    float brg = atan2f(dx, dy) / DEG;
    if (brg < 0) brg += 360;
    seen[at] = {(int16_t) i, (int16_t) (brg + 0.5f), d}, score[at] = sc;
  }
  std::sort(seen, seen + nseen, [](const Seen &a, const Seen &b) { return a.brg < b.brg; });
}

inline void draw_identify(uint64_t ms, float on) {
  px::rect(0, MAP_Y, 480, 480 - MAP_Y, C_PANEL);
  char b[48];
  snprintf(b, sizeof b, "FROM %s", AIDS[vantage].name);
  sea::txt(12, 34, b, C_TXT, 2, 456);
  sea::txt(12, 56, "BRG", C_FAINT, 2), sea::txt(84, 56, "LIGHT", C_FAINT, 2), sea::txt_r(468, 56, "NM", C_FAINT, 2);
  px::hline(12, 74, 456, C_RULE);
  find_seen();
  for (int r = 0; r < nseen; r++) {
    const Aid &a = AIDS[seen[r].aid];
    int y = 80 + r * 27;
    uint8_t col;
    float lv = level(a, ms, col);
    const uint8_t *c = RGB[col];
    sea::ring(66, y + 7, 6, px::hex(0x2A3644));
    if (lv > 0.03f) sea::glow(66.5f, y + 7.5f, 9, c[0], c[1], c[2], lv);
    snprintf(b, sizeof b, "%03d*", seen[r].brg % 360);
    sea::txt(12, y, b, C_TXT, 2);
    int cw = sea::tw(a.chr, 2);
    char nm[32];
    snprintf(nm, sizeof nm, "%s", a.name);
    if (char *cut = strstr(nm, " LIGHT")) *cut = 0;
    sea::txt(84, y, nm, seen[r].aid == sel ? 0xFFFF : C_DIM, 2, 400 - 84 - cw - 14);
    sea::txt_r(400, y, a.chr, px::mix(px::rgb(c[0], c[1], c[2]), 0xFFFF, 0.4f), 2);
    snprintf(b, sizeof b, "%.1f", seen[r].nm);
    sea::txt_r(468, y, b, C_TXT, 2);
  }
  if (!nseen) sea::txt_c(240, 220, "NO LIGHTS IN RANGE", C_FAINT, 2);
  conditions(b, sizeof b);
  sea::txt(12, 463, b, pc_seen ? C_DIM : C_FAINT, 2, 456);
  px::hline(12, 452, 456, C_RULE);
  (void) on;
}

// ---- data from the PC -----------------------------------------------------------------------------
inline void update(const std::string &data) {
  if (!ready) return;
  sea::each_line(data, [](std::string *f, int n) {
    if (f[0] == "clock" && n >= 3) {
      sea::set_epoch(strtoul(f[1].c_str(), nullptr, 10)), tz_off = atoi(f[2].c_str());
    } else if (f[0] == "wx" && n >= 3) {
      vis_m = strtof(f[1].c_str(), nullptr), snprintf(vis_src, sizeof vis_src, "%s", f[2].c_str());
    } else if (f[0] == "tide" && n >= 5) {
      tide_ft = f[1].empty() ? NAN : strtof(f[1].c_str(), nullptr);
      trend = f[2].empty() ? 'S' : f[2][0], next_kind = f[3].empty() ? 0 : f[3][0];
      next_at = strtoul(f[4].c_str(), nullptr, 10);
    } else if (f[0] == "b") {
      nships_in = 0;
    } else if (f[0] == "sh" && n >= 6 && nships_in < MAXSHIP) {
      Ship &s = ships_in[nships_in++];
      s.lat = atoi(f[1].c_str()) * 1e-5f, s.lon = atoi(f[2].c_str()) * 1e-5f;
      s.cog = strtof(f[3].c_str(), nullptr), s.sog = strtof(f[4].c_str(), nullptr), s.len = atoi(f[5].c_str());
      s.at = esphome::millis();
    } else if (f[0] == "e") {
      memcpy(ships, ships_in, sizeof ships), nships = nships_in;
    }
  });
  pc_seen = true, rx_ms = esphome::millis();
}

inline void set_time(bool valid, uint32_t unix, int offset_s) {
  if (!valid) return;
  sea::set_epoch(unix);
  if (!pc_seen) tz_off = offset_s;
}

// ---- touch ----------------------------------------------------------------------------------------
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  int x = px::event_x, y = px::event_y;
  if (mode == 1) {
    if (e == px::SWIPE_DOWN) mode = 0;
    else if (e == px::TAP && y >= 78 && (y - 78) / 27 < nseen) sel = vantage = seen[(y - 78) / 27].aid;
    return;
  }
  if (e == px::SWIPE_LEFT) view = (view + 1) % 3;
  else if (e == px::SWIPE_RIGHT) view = (view + 2) % 3;
  else if (e == px::SWIPE_UP) mode = 1, vantage = sel;
  else if (e == px::TAP && y >= MAP_Y && y < STRIP_Y) {
    int best = 32 * 32, hit = -1;
    for (int i = 0; i < NA; i++) {
      int d = (ax[i] - x) * (ax[i] - x) + (ay[i] - y) * (ay[i] - y);
      if (AIDS[i].shape == 0) d = d * 2 / 3;  // lighthouses are easier to hit than the buoys around them
      if (d < best) best = d, hit = i;
    }
    if (hit >= 0) sel = hit;
  }
}

// ---- entry points ---------------------------------------------------------------------------------
inline void init() { want_start = true; }

inline bool start() {
  bool ok = sea::take(bg, 480 * 480 * 2);
  ok = sea::take(mask, 480 * MAP_H) && ok, ok = sea::take(lb, GW * GH * 3 * 2) && ok;
  ok = sea::take(pool, (size_t) MAXLOOM * GW * GH) && ok;
  ok = sea::take(lit, NA) && ok, ok = sea::take(lcol, NA) && ok;
  ok = sea::take(ax, NA * 2) && ok, ok = sea::take(ay, NA * 2) && ok;
  for (int i = 0; i < NA; i++)
    if (!strncmp(AIDS[i].name, "PORTLAND HEAD", 13)) sel = vantage = i;
  return ok;
}

inline void frame() {
  if (!ready) {
    if (!want_start || !px::buf || esphome::millis() < 1500) return;
    ready = start();
    if (!ready) {
      px::fill(0);
      px::text_center(240, 232, "LIGHTS", px::hex(0x9AAABB), 2);
      px::present();
      return;
    }
  }
  uint32_t now = esphome::millis();
  uint64_t ms = sea::now_ms();
  handle_touch();
  if (rx_ms && now - rx_ms > 1800000) nships = 0, vis_m = -1, tide_ft = NAN, next_kind = 0;  // PC gone half an hour
  // the real sun: by day the lamps are off unless it is thick
  float elev = sea::epoch ? sea::sun_elev(sea::now_s(), SUN_LAT, SUN_LON) : -30;
  dl = sea::daylight(elev);
  float thick = vis_m < 0 ? 0 : sea::clampf(3.0f - vis_nm(), 0, 1);
  lamps = std::max(1 - sea::smooth(dl * 1.6f), thick);
  int dq = (int) (dl * 16 + 0.5f), tq = std::isnan(tide_ft) ? 15 : (int) sea::clampf(tide_ft + 2, 0, 14);
  int key = view | dq << 4 | tq << 10;
  if (key != bg_key) {
    if ((key & 15) != (bg_key & 15) || bg_key < 0) load_view(), loom_key = -1;
    bg_key = key, build_y = 0;
    dl = dq / 16.0f;
    colours();
  }
  if (build_y >= 0) {  // a few rows a frame, so a new chart wipes in instead of stalling
    int y1 = std::min(MAP_H, build_y + (bg_key >= 0 && build_y == 0 && now < 4000 ? MAP_H : 90));
    build_rows(build_y, y1);
    build_y = y1;
    if (build_y >= MAP_H) finish_bg(), build_y = -1;
  }
  int lk = view | (int) (vis_k() * 40) << 4;
  if (lk != loom_key && build_y < 0) build_looms(), loom_key = lk;
  if (mode == 1) {
    draw_identify(ms, lamps);
  } else {
    memcpy(px::buf, bg, 480 * 480 * 2);
    draw_lamps(ms, lamps);
    if (lamps > 0.02f) draw_looms(lamps);
    if (foggy()) draw_fog(ms);
    draw_ships(lamps);
    if (on_map(ax[sel], ay[sel], -2)) sea::ring(ax[sel], ay[sel], 15, px::mix(C_BAND[1], 0xFFFF, 0.45f));
    px::rect(0, 0, 480, MAP_Y - 1, C_PANEL), px::rect(0, STRIP_Y + 1, 480, 479 - STRIP_Y, C_PANEL);
    draw_strip(ms);
  }
  px::rect(0, 0, 480, MAP_Y - 1, C_PANEL);
  draw_top();
  px::present();
}

}  // namespace lights
