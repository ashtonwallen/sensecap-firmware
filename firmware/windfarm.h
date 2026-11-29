// Wind Farm: offshore wind off southern New England from a still camera looking along a row of turbines.
// The turbines face the real wind at hub height and turn at a speed taken from it (still below cut-in,
// feathered and parked above cut-out or in icing); red aviation lights blink together at night; the sea is the
// real sea state as slow swell; fog takes the far turbines at the real visibility; the vessels heard on AIS in
// the lease are drawn by type beside the turbines. The big number is the farm's ESTIMATED output (a generic
// power curve on the real wind: no farm publishes its generation live), next to ISO New England's real figure
// for all wind on the grid.
// Touch: tap or swipe sideways for the next farm; swipe up for the lease plan (every charted turbine, the
// vessels, power running ashore along the export cable), up again for 48 hours of wind, output and waves;
// swipe down to go back.
// Full 480x480 through pixels.h (no LVGL). Data from companion/sensecap/windfarm.py through set_windfarm:
//   clock unix | f farm hub_ms from gust rpm mw cap cf homes air vis_km cloud state utc_off
//   sea farm hs period from water source age_min | iso wind_mw age_min | win farm words
//   fc farm first_unix "wind_dm:percent:hs_dm,..." | b v farm | v mmsi lat lon sog cog kind len age name words | e v
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include "seakit.h"

#include "seascene.h"

#include "windfarm_map.h"

namespace windfarm {

static_assert(px::W == 480 && px::SCALE == 1, "windfarm.h must be included before pixels.h");

using sea::DEG;
using sea::MAP_H;
using sea::MAP_Y;
using sea::STRIP_Y;

static const int NFARM = sizeof(FARMS) / sizeof(FARMS[0]);
static const int MAXV = 24, MAXT = 44, NSLOT = 6;
static const float SLOT_X[NSLOT] = {-75, 420, -420, 55, -1100, 520}, SLOT_Z[NSLOT] = {540, 1250, 1900, 3300, 3600, 4300};

struct Vessel {
  uint32_t mmsi, fix_ms;
  char name[21], words[21], kind;
  uint8_t used;
  int16_t len, gen;
  float lat, lon, sog, cog;
};

inline Vessel *ves = nullptr;
inline uint16_t *bg = nullptr;
inline uint8_t *mask = nullptr;
inline int place = 0, view = 0;  // farm on screen; 0 scene, 1 plan, 2 forecast
inline int data_place = -1, in_place = -1, sea_place = -1, fc_place = -1, win_place = -1;
inline int16_t gen = 0;
inline bool ready = false, want_start = false, pc_seen = false;
inline int bg_key = -1;
inline uint32_t rx_ms = 0, last_ms = 0;
inline float wind = 0, wind_from = 270, gust = 0, rpm = 0, mw = 0, cap = 0, air = 99, vis_km = 30, cloud = 0.2f;
inline int cf = 0, homes = 0, state = 1, tz_off = 0;
inline float hs = 0, period = 0, wave_from = -1, water = 99, sea_age = 0, iso_mw = -1, iso_age = 0;
inline char sea_src[10], win_words[30];
inline int16_t fc[48][3];
inline int fc_n = 0;
inline uint32_t fc_t0 = 0;
inline float rot = 0, rpm_now = 0, step_rad = 0;
inline float tX[MAXT], tZ[MAXT];
inline int nt = 0, layout_for = -1, n_ves = 0;
inline int lbl_x = -1, lbl_y = 0;
struct Label { int x, y; const char *s; };
inline Label lbl[2];
inline int n_lbl = 0;
inline bool dark_ink = false;
inline scn::Cam cam;
inline scn::Env env;
inline uint16_t C_PANEL, C_RULE, C_TXT, C_DIM, C_FAINT, C_AMBER, C_GREEN, C_SHADOW;

inline bool have() { return pc_seen && data_place == place; }
inline uint16_t kind_colour(char k) {
  switch (k) {
    case 'J': return px::hex(0xFF8A3C);
    case 'L': return px::hex(0xC58CFF);
    case 'S': return px::hex(0x58C2FF);
    case 'C': return px::hex(0xFFD23A);
    case 'G': return px::hex(0x46E2CF);
    default: return px::hex(0xA9B8AE);
  }
}
static const char *const COMPASS[16] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
inline const char *compass(float deg) { return COMPASS[((int) (deg / 22.5f + 0.5f)) & 15]; }

// ---- the scene -----------------------------------------------------------------------------------------
inline void layout() {  // where the turbines stand in front of the camera, far to near
  const Farm &f = FARMS[place];
  nt = 0;
  if (f.nturb <= 6) {
    for (int k = f.nturb - 1; k >= 0; k--) tX[nt] = 150, tZ[nt++] = 700 + 830.0f * k;
  } else {
    for (int k = 9; k >= 0; k--)
      for (int j = -2; j <= 3 && nt < MAXT; j++) {
        float X = 150 - 1852.0f * j, Z = 700 + 1852.0f * k;
        if (fabsf(X * cam.foc / Z) < 262) tX[nt] = X, tZ[nt++] = Z;
      }
  }
  layout_for = place;
}

inline void quad(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy, uint16_t c) {
  sea::tri(ax, ay, bx, by, cx, cy, c), sea::tri(ax, ay, cx, cy, dx, dy, c);
}

inline void blade(float hx, float hy, float th, float R, float squash, float chord, uint16_t c) {
  float dx = sinf(th) * squash, dy = -cosf(th), n = hypotf(dx, dy);
  if (R < 7) {
    px::line((int) hx, (int) hy, (int) (hx + dx * R), (int) (hy + dy * R), c);
    return;
  }
  float nx = -dy / std::max(0.2f, n), ny = dx / std::max(0.2f, n);
  float w0 = std::max(0.6f, chord * 0.28f), w1 = std::max(0.8f, chord * 0.5f), w2 = std::max(0.45f, chord * 0.13f);
  float ax = hx + dx * R * 0.03f, ay = hy + dy * R * 0.03f, bx = hx + dx * R * 0.24f, by = hy + dy * R * 0.24f;
  float tx = hx + dx * R, ty = hy + dy * R;
  quad(ax - nx * w0, ay - ny * w0, ax + nx * w0, ay + ny * w0, bx + nx * w1, by + ny * w1, bx - nx * w1, by - ny * w1, c);
  quad(bx - nx * w1, by - ny * w1, bx + nx * w1, by + ny * w1, tx + nx * w2, ty + ny * w2, tx - nx * w2, ty - ny * w2, c);
}

inline void turbine(float X, float Z, int idx, uint32_t now) {
  const Farm &f = FARMS[place];
  float fk = scn::fog_at(env, Z);
  if (fk > 0.985f) return;
  float s = cam.foc / Z, R = f.rotor_m * 0.5f * s, dl = env.dl;
  float bx = 240 + X * s, by = cam.hz + cam.h * s, hy = cam.hz - (f.hub_m - cam.h) * s;
  auto F = [&](uint16_t c) { return px::mix(c, scn::c_fog, fk); };
  uint16_t body = F(px::mix(px::hex(0x3A4654), px::hex(0xECEFF1), dl)), shade = F(px::mix(px::hex(0x2A3440), px::hex(0xB4BEC7), dl));
  uint16_t tp = F(px::mix(px::hex(0x2A2410), px::hex(0xE9B92A), dl));
  float rel = (wind_from - f.cam) * DEG, sr = sinf(rel), cr = cosf(rel);
  float hx = bx + 6.5f * s * sr, th = rot + idx * 2.3999f;
  bool parked = state >= 2;
  if (parked) th = 1.0472f + idx * 2.0944f;  // feathered, one blade up
  float chord = (parked ? 1.8f : 5.6f) * s;
  uint16_t blade_c = cr > 0 ? shade : body;  // looking at the back of the rotor, or its face
  auto rotor = [&]() {
    if (!parked && R >= 7 && step_rad * R > 5.0f) {  // fast enough to stutter at this frame rate: a soft trailing blade
      for (int b = 0; b < 3; b++) {
        float g = th - step_rad * 0.55f + b * 2.0944f;
        int mx = (int) (hx + sinf(g) * cr * R * 0.6f), my = (int) (hy - cosf(g) * R * 0.6f);
        blade(hx, hy, g, R, cr, chord, px::mix(px::get(mx, my), blade_c, 0.32f));
      }
    }
    for (int b = 0; b < 3; b++) blade(hx, hy, th + b * 2.0944f, R, cr, chord, blade_c);
  };
  if (cr > 0) rotor();
  float wb = std::max(0.6f, 3.4f * s), wt = std::max(0.5f, 2.2f * s), ty = by - 19 * s;
  if (s * 7 < 1.6f) {
    px::line((int) bx, (int) by, (int) bx, (int) hy, body);
  } else {
    quad(bx - wb, ty, bx + wb, ty, bx + wt, hy, bx - wt, hy, body);
    quad(bx + wb * 0.25f, ty, bx + wb, ty, bx + wt, hy, bx + wt * 0.25f, hy, shade);
    px::rect((int) (bx - wb * 1.15f), (int) ty, (int) (wb * 2.3f) + 1, (int) (by - ty) + 1, tp);
    px::rect((int) (bx - wb * 1.9f), (int) ty, (int) (wb * 3.8f) + 1, std::max(1, (int) (1.2f * s)), F(px::mix(px::hex(0x1C1808), px::hex(0xB98E18), dl)));
  }
  float nh = std::max(1.0f, 4.6f * s), x0 = bx - 12 * s * sr, x1 = hx, pad = 4.5f * s * fabsf(cr);
  if (x0 > x1) std::swap(x0, x1);
  px::rect((int) (x0 - pad), (int) (hy - nh), (int) (x1 - x0 + 2 * pad) + 1, (int) (nh * 2) + 1, shade);
  px::rect((int) (x0 - pad), (int) (hy - nh), (int) (x1 - x0 + 2 * pad) + 1, std::max(1, (int) nh), body);
  if (cr <= 0) rotor();
  if (R >= 7) px::disc((int) hx, (int) hy, std::max(1, (int) (2.6f * s)), body);
  if (dl < 0.45f) {  // aviation lights: every turbine together, a soft flash every two seconds
    float u = (float) (sea::now_ms() % 2000) / 2000.0f, on = sea::smooth(u * 6) * sea::smooth((0.55f - u) * 5);
    float k = (1 - dl / 0.45f) * (0.25f + 0.75f * on) * (1 - fk);
    sea::glow(bx, hy - nh - 1, sea::clampf(5 * s + 2.5f, 2.5f, 9), 255, 40, 30, k);
    if (s * 7 >= 1.6f) sea::glow(bx, ty, sea::clampf(3 * s + 1.5f, 1.5f, 5), 255, 190, 60, (1 - dl / 0.45f) * 0.7f * (1 - fk));
  }
}

inline void substation(float X, float Z) {
  float fk = scn::fog_at(env, Z), s = cam.foc / Z, dl = env.dl;
  if (fk > 0.985f) return;
  auto F = [&](uint16_t c) { return px::mix(c, scn::c_fog, fk); };
  float cx = 240 + X * s, wl = cam.hz + cam.h * s;
  auto box = [&](float x0, float h0, float x1, float h1, uint16_t c) {
    int xa = (int) (cx + x0 * s), xb = (int) (cx + x1 * s), ya = (int) (cam.hz - (h1 - cam.h) * s), yb = (int) (cam.hz - (h0 - cam.h) * s);
    px::rect(xa, ya, std::max(1, xb - xa), std::max(1, yb - ya), F(c));
  };
  uint16_t leg = px::mix(px::hex(0x2A2410), px::hex(0xE2B226), dl), deck = px::mix(px::hex(0x141A22), px::hex(0xC9D0D6), dl);
  uint16_t dark = px::mix(px::hex(0x0E1218), px::hex(0x8F9AA5), dl);
  for (int k = 0; k < 4; k++) box(-22 + k * 14.0f, 0, -20 + k * 14.0f, 18, leg);
  px::line((int) (cx - 22 * s), (int) wl, (int) (cx - 6 * s), (int) (cam.hz - (18 - cam.h) * s), F(leg));
  px::line((int) (cx + 22 * s), (int) wl, (int) (cx + 6 * s), (int) (cam.hz - (18 - cam.h) * s), F(leg));
  box(-26, 18, 26, 21, dark), box(-25, 21, 25, 38, deck), box(-25, 29, 25, 30, dark), box(-25, 38, -6, 44, deck);
  box(8, 38, 30, 39.5f, dark), box(18, 39.5f, 19, 50, dark);  // helideck, mast
  if (dl < 0.45f) {
    float k = 1 - dl / 0.45f;
    sea::glow(cx + 18.5f * s, cam.hz - (50 - cam.h) * s, 5, 255, 40, 30, k * (1 - fk));
    for (int i = 0; i < 4; i++) sea::glow(cx + (-20 + i * 13) * s, cam.hz - (33 - cam.h) * s, 3, 255, 220, 150, k * 0.8f * (1 - fk));
  }
}

// A vessel side-on, by what it is. x is its middle, the waterline follows from Z; lengths in metres.
inline void vessel(const Vessel &v, float X, float Z, uint32_t now, bool label) {
  float fk = scn::fog_at(env, Z), s = cam.foc / Z, dl = env.dl;
  if (fk > 0.985f) return;
  static const int DEF_LEN[] = {130, 120, 82, 26, 24, 30};
  static const char ORDER[] = "JLSCGO";
  const char *at = strchr(ORDER, v.kind);
  int ki = at ? (int) (at - ORDER) : 5;
  float L = v.len > 8 ? sea::clampf(v.len, 12, 230) : DEF_LEN[ki];
  float bob = sinf(now / 2300.0f + v.mmsi % 7) * sea::clampf(env.hs * 0.25f, 0.05f, 0.8f) * (L < 40 ? 1.0f : 0.35f);
  float cx = 240 + X * s, wl = cam.hz + (cam.h - bob) * s;
  int dir = (v.mmsi & 1) ? 1 : -1;  // which way it points is not known from here
  auto F = [&](uint32_t day, uint32_t night) { return px::mix(px::mix(px::hex(night), px::hex(day), dl), scn::c_fog, fk); };
  auto box = [&](float u0, float h0, float u1, float h1, uint16_t c) {  // u along the hull 0 stern .. L bow
    float xa = cx + dir * (u0 - L / 2) * s, xb = cx + dir * (u1 - L / 2) * s;
    if (xa > xb) std::swap(xa, xb);
    int ya = (int) lroundf(wl - h1 * s), yb = (int) lroundf(wl - h0 * s);
    px::rect((int) lroundf(xa), ya, std::max(1, (int) lroundf(xb - xa)), std::max(1, yb - ya), c);
  };
  auto ln = [&](float u0, float h0, float u1, float h1, uint16_t c) {
    px::line((int) (cx + dir * (u0 - L / 2) * s), (int) (wl - h0 * s), (int) (cx + dir * (u1 - L / 2) * s), (int) (wl - h1 * s), c);
  };
  auto hull = [&](float fb, uint16_t c, uint16_t boot) {  // freeboard fb, raked bow
    box(0, 0, L - fb * 1.2f, fb, c);
    float xb = cx + dir * (L / 2 - fb * 1.2f) * s, xt = cx + dir * (L / 2) * s;
    sea::tri(xb, wl, xb, wl - fb * s, xt, wl - fb * s, c);
    box(0, 0, L - fb * 1.2f, std::min(fb * 0.25f, 1.2f), boot);
  };
  uint16_t white = F(0xECEFF1, 0x1B222B), grey = F(0x8E99A4, 0x10151B), glass = F(0x24384A, 0x4A4530);
  uint16_t boot = F(0x7A1E18, 0x0C0F13);
  float top = 8;
  switch (v.kind) {
    case 'J': {  // jack-up: the hull stands clear of the sea on its legs, crane boom over the side
      uint16_t legc = F(0xD9DEE2, 0x1A2028), hc = F(0x23527A, 0x0D141C), crane = F(0xE8B92A, 0x2A2410);
      for (int k = 0; k < 2; k++) box(L * (0.12f + 0.7f * k), -2, L * (0.12f + 0.7f * k) + 5, 78, legc);
      box(0, 11, L, 21, hc), box(0, 11, L, 12.5f, boot), box(L * 0.72f, 21, L * 0.92f, 36, white), box(L * 0.74f, 31, L * 0.90f, 33, glass);
      box(L * 0.30f, 21, L * 0.36f, 40, crane);
      for (int k = -1; k <= 1; k++) ln(L * 0.33f, 40 + k * 0.8f, L * 0.02f, 112 + k * 0.8f, crane);
      ln(L * 0.02f, 112, L * 0.02f, 60, grey), box(L * 0.42f, 21, L * 0.66f, 26, grey);
      top = 112;
      break;
    }
    case 'L': {  // cable layer: carousel amidships, chute over the stern
      hull(8, F(0x1F4B73, 0x0D141C), boot);
      box(L * 0.70f, 8, L * 0.90f, 22, white), box(L * 0.72f, 18, L * 0.89f, 20, glass), box(L * 0.78f, 22, L * 0.80f, 30, grey);
      box(L * 0.30f, 8, L * 0.58f, 17, F(0xD98A2B, 0x241A0C)), box(L * 0.28f, 16, L * 0.60f, 17.5f, grey);
      ln(L * 0.30f, 17, 0, 10, grey), ln(0, 10, -4, 2, grey), box(L * 0.10f, 8, L * 0.13f, 20, grey), ln(L * 0.115f, 20, L * 0.24f, 14, grey);
      top = 30;
      break;
    }
    case 'S': {  // service operation vessel: accommodation forward, walk-to-work gangway tower
      hull(7, F(0x1C3F6E, 0x0D141C), boot);
      box(L * 0.52f, 7, L * 0.90f, 19, white), box(L * 0.58f, 19, L * 0.86f, 23, white), box(L * 0.60f, 20, L * 0.85f, 22, glass);
      for (int k = 0; k < 3; k++) box(L * 0.54f, 9.5f + k * 3, L * 0.89f, 10.4f + k * 3, glass);
      box(L * 0.70f, 23, L * 0.715f, 31, grey), box(L * 0.30f, 7, L * 0.35f, 25, F(0xE8B92A, 0x2A2410));
      ln(L * 0.325f, 25, L * 0.10f, 21, F(0xE8B92A, 0x2A2410)), box(L * 0.05f, 7, L * 0.25f, 9, grey);
      top = 31;
      break;
    }
    case 'C': {  // crew transfer catamaran
      hull(2.6f, F(0xE9C52C, 0x231F0C), F(0x1A1D21, 0x08090B));
      box(L * 0.42f, 2.6f, L * 0.80f, 6.2f, white), box(L * 0.52f, 4.4f, L * 0.80f, 5.6f, glass), box(L * 0.60f, 6.2f, L * 0.62f, 9.5f, grey);
      top = 9.5f;
      break;
    }
    case 'G': {  // guard or fishing boat: wheelhouse forward, gallows aft
      hull(3.2f, F(0x1E6A52, 0x0B1512), boot);
      box(L * 0.55f, 3.2f, L * 0.80f, 7.5f, white), box(L * 0.60f, 5.6f, L * 0.80f, 6.8f, glass), box(L * 0.66f, 7.5f, L * 0.675f, 13, grey);
      ln(L * 0.06f, 3.2f, L * 0.14f, 10, grey), ln(L * 0.22f, 3.2f, L * 0.14f, 10, grey), ln(L * 0.14f, 10, L * 0.66f, 12, grey);
      top = 13;
      break;
    }
    default: {
      float fb = L > 90 ? 9 : 4;
      hull(fb, F(0x3A434C, 0x0C1014), boot);
      box(L * 0.08f, fb, L * 0.22f, fb + 11, white), box(L * 0.09f, fb + 8, L * 0.22f, fb + 9.6f, glass), box(L * 0.13f, fb + 11, L * 0.17f, fb + 15, grey);
      top = fb + 15;
    }
  }
  if (dl < 0.45f) {
    float k = (1 - dl / 0.45f) * (1 - fk);
    sea::glow(cx + dir * L * 0.2f * s, wl - top * 0.8f * s, 4, 255, 230, 170, k);
    sea::glow(cx - dir * L * 0.3f * s, wl - top * 0.35f * s, 3, 255, 225, 160, k * 0.8f);
  }
  if (label && fk < 0.8f && n_lbl < 2) {
    int w = sea::tw(v.name, 1);
    lbl[n_lbl].x = std::max(4, std::min(476 - w, (int) cx - w / 2)), lbl[n_lbl].y = std::max(MAP_Y + 96, (int) (wl - top * s) - 12);
    lbl[n_lbl++].s = v.name;
  }
}

// The backdrop is one colour per row plus a few stars, so each frame repaints rows from this small table in
// internal RAM instead of copying the 340 KB background out of external RAM (that copy alone took 27 ms).
inline uint16_t row_col[480];
inline uint16_t star_xy[256][2], star_c[256];
inline int n_star = 0;
inline uint8_t swell_rows[480];
inline void learn_backdrop() {
  n_star = 0;
  for (int y = MAP_Y; y < MAP_Y + MAP_H; y++) {
    const uint16_t *r = bg + y * 480;
    uint16_t c = r[0] == r[1] || r[0] == r[2] ? r[0] : r[1];
    row_col[y] = c;
    for (int x = 0; x < 480; x++)
      if (r[x] != c && n_star < 256) star_xy[n_star][0] = x, star_xy[n_star][1] = y, star_c[n_star++] = r[x];
  }
}
inline void fill_row(int y) {
  uint32_t v = row_col[y] | (uint32_t) row_col[y] << 16, *d = (uint32_t *) (px::buf + y * 480);
  for (int i = 0; i < 240; i++) d[i] = v;
}
// Sky rows now; sea rows get only their first pixel (the swell's base colour) until the swell has run.
inline void restore_sky(bool sea_too) {
  for (int y = MAP_Y; y <= cam.hz && y < MAP_Y + MAP_H; y++) fill_row(y);
  for (int y = cam.hz + 1; y < MAP_Y + MAP_H && sea_too; y++) px::buf[y * 480] = row_col[y];
  for (int i = 0; i < n_star; i++)
    if (star_xy[i][1] <= cam.hz) px::buf[star_xy[i][1] * 480 + star_xy[i][0]] = star_c[i];
}
inline void restore_sea() {
  for (int y = cam.hz + 1; y < MAP_Y + MAP_H; y++)
    if (!swell_rows[y]) fill_row(y);
  for (int i = 0; i < n_star; i++)
    if (star_xy[i][1] > cam.hz && !swell_rows[star_xy[i][1]]) px::buf[star_xy[i][1] * 480 + star_xy[i][0]] = star_c[i];
}

// sea = false: a sky-only frame. The water is left as the last full frame drew it, and only rows down to the
// horizon are sent, so the rotors (which never reach below the horizon) move twice as often as the swell.
inline void draw_scene(uint32_t now, bool sea) {
  if (sea) {
    memset(swell_rows, 0, sizeof swell_rows);
    scn::swell(cam, env, now, swell_rows);
    restore_sea();
    scn::surface(cam, env, now);
  }
  if (layout_for != place) layout();
  int order[NSLOT], nv = 0;  // the vessels to show, most interesting first (the PC sorts them)
  for (int i = 0; i < MAXV && nv < NSLOT; i++)
    if (ves[i].used) order[nv++] = i;
  bool sub_done = FARMS[place].nsub == 0;
  n_lbl = 0;
  static const uint8_t FAR_FIRST[NSLOT] = {5, 4, 3, 2, 1, 0};
  for (int t = 0; t <= nt; t++) {  // far to near: turbines, with the substation and vessels slotted in by distance
    float z = t < nt ? tZ[t] : 0;
    for (int q = 0; q < NSLOT; q++) {
      int slot = FAR_FIRST[q];
      if (slot < nv && SLOT_Z[slot] >= z && (t == 0 || SLOT_Z[slot] < tZ[t - 1])) vessel(ves[order[slot]], SLOT_X[slot], SLOT_Z[slot], now, slot < 2);
    }
    if (!sub_done && 950 >= z) substation(-330, 950), sub_done = true;
    if (t < nt) turbine(tX[t], tZ[t], t, now);
  }
  // the estimate, large in the sky
  char b[48];
  int r_, g_, b_;
  px::unpack(scn::c_top, r_, g_, b_);
  dark_ink = r_ * 3 + g_ * 6 + b_ > 1500;  // a pale overcast or foggy sky: dark lettering reads better
  uint16_t ink = dark_ink ? px::hex(0x0B1622) : px::hex(0xF2F5F8);
  uint16_t sh = dark_ink ? px::mix(scn::c_top, 0xFFFF, 0.5f) : px::mix(scn::c_top, 0x0000, 0.55f);
  for (int i = 0; i < n_lbl; i++) sea::txt_sh(lbl[i].x, lbl[i].y, lbl[i].s, ink, sh, 1);
  if (have()) {
    snprintf(b, sizeof b, "%d MW", (int) lroundf(mw));
    int w = sea::tw(b, 5);
    sea::txt_sh(14, MAP_Y + 12, b, ink, sh, 5);
    sea::txt_sh(22 + w, MAP_Y + 12, "EST", dark_ink ? px::hex(0x8A4B00) : px::hex(0xFFC857), sh, 2);
    snprintf(b, sizeof b, "OF %d MW", (int) cap);
    sea::txt_sh(22 + w, MAP_Y + 33, b, ink, sh, 2);
    if (homes > 0) {
      snprintf(b, sizeof b, "ABOUT %d,%03d HOMES", homes / 1000, homes % 1000);
      sea::txt_sh(14, MAP_Y + 58, b, ink, sh, 2);
    }
  }
}

// ---- the plan ------------------------------------------------------------------------------------------
inline void proj(float lat, float lon, float &x, float &y) {
  const Farm &f = FARMS[place];
  x = 240 + (lon - f.lon) * 60 * cosf(f.lat * DEG) * f.ppn;
  y = MAP_Y + MAP_H / 2 - (lat - f.lat) * 60 * f.ppn;
}

inline void build_plan() {
  const Farm &f = FARMS[place];
  uint16_t water = px::hex(0x071523), land = px::hex(0x1D2830), edge = px::hex(0x4A6072);
  memset(mask, 0, 480 * MAP_H);
  sea::unrle(f.land, mask, 1);
  for (int y = 0; y < MAP_H; y++) {
    const uint8_t *m = mask + y * 480;
    uint16_t *row = bg + (MAP_Y + y) * 480;
    for (int x = 0; x < 480; x++) {
      bool e = m[x] && ((x > 0 && !m[x - 1]) || (x < 479 && !m[x + 1]) || (y > 0 && !m[x - 480]) || (y < MAP_H - 1 && !m[x + 480]));
      row[x] = e ? edge : m[x] ? land : water;
    }
  }
  uint16_t *save = px::buf;
  px::buf = bg;
  lbl_x = -1;
  uint16_t cab = px::hex(0x5A4A1E);
  const int16_t *p = f.cable;
  for (int c = 0; c < f.ncable; c++) {
    int n = *p++;
    for (int k = 0; k + 1 < n; k++) {
      int x0 = p[k * 2], y0 = p[k * 2 + 1] + MAP_Y, x1 = p[k * 2 + 2], y1 = p[k * 2 + 3] + MAP_Y;
      if ((x0 < -50 && x1 < -50) || (x0 > 530 && x1 > 530)) continue;
      px::line(x0, y0, x1, y1, cab);
    }
    p += n * 2;
  }
  px::rect(0, 0, 480, MAP_Y, C_PANEL), px::rect(0, STRIP_Y, 480, 480 - STRIP_Y, C_PANEL);
  int bar = f.ppn * 5 <= 160 ? 5 : 1, len = (int) (f.ppn * bar);
  char b[16];
  snprintf(b, sizeof b, "%d NM", bar);
  px::rect(12, STRIP_Y - 12, len, 2, C_DIM), px::rect(12, STRIP_Y - 16, 1, 6, C_DIM), px::rect(12 + len, STRIP_Y - 16, 1, 6, C_DIM);
  px::text(18 + len, STRIP_Y - 18, b, C_DIM, 1);
  px::buf = save;
}

// Power running ashore: dashes that travel along the export cable, faster with more output.
inline void draw_cables(uint32_t now) {
  const Farm &f = FARMS[place];
  if (!f.ncable) return;
  float frac = have() && cap > 0 ? mw / cap : 0, sx, sy;
  proj(f.c_lat, f.c_lon, sx, sy);
  uint16_t hot = px::mix(px::hex(0x8A6A1E), px::hex(0xFFE27A), sea::clampf(frac * 1.4f, 0, 1));
  float shift = fmodf(now / 1000.0f * (5 + 26 * frac), 22.0f);
  const int16_t *p = f.cable;
  float best = -1;
  for (int c = 0; c < f.ncable; c++) {
    int n = *p++;
    float da = hypotf(p[0] - sx, p[1] + MAP_Y - sy), db = hypotf(p[n * 2 - 2] - sx, p[n * 2 - 1] + MAP_Y - sy);
    bool rev = da > db;  // run from the end nearer the turbines to the far end
    float dist = 0;
    for (int k = 0; k + 1 < n; k++) {
      int i0 = rev ? n - 1 - k : k, i1 = rev ? n - 2 - k : k + 1;
      float x0 = p[i0 * 2], y0 = p[i0 * 2 + 1] + MAP_Y, x1 = p[i1 * 2], y1 = p[i1 * 2 + 1] + MAP_Y, seg = hypotf(x1 - x0, y1 - y0);
      int steps = std::max(1, (int) seg);
      for (int t = 0; t < steps; t++) {
        float x = x0 + (x1 - x0) * t / steps, y = y0 + (y1 - y0) * t / steps, d = dist + seg * t / steps;
        if (x < 0 || x >= 480 || y < MAP_Y || y >= STRIP_Y) continue;
        if (frac > 0.005f && fmodf(d - shift + 2200, 22.0f) < 7) px::put((int) x, (int) y, hot), px::put((int) x + 1, (int) y, hot);
        if (d > best && x > 60 && x < 330 && y > MAP_Y + 20 && y < STRIP_Y - 30) best = d, lbl_x = (int) x, lbl_y = (int) y;
      }
      dist += seg;
    }
    p += n * 2;
  }
}

inline void draw_plan(uint32_t now) {
  const Farm &f = FARMS[place];
  char b[56];
  draw_cables(now);
  if (lbl_x >= 0) {
    snprintf(b, sizeof b, "TO %s", f.landfall);
    int w = sea::tw(b, 1);
    sea::txt_sh(std::max(4, std::min(476 - w, lbl_x + 8)), lbl_y - 3, b, px::hex(0xFFD98A), C_SHADOW, 1);
  }
  bool turning = have() && state == 0;
  uint16_t on = px::hex(0xE8EEF2), off = px::hex(0x6F7C88);
  float r = sea::clampf(f.ppn * 0.33f, 2.5f, 6);
  for (int i = 0; i < f.nturb; i++) {
    int x = f.turb[i * 2], y = f.turb[i * 2 + 1] + MAP_Y;
    if (x < 3 || x > 476 || y < MAP_Y + 3 || y > STRIP_Y - 4) continue;
    float th = (turning ? rot : 0.5f) + i * 0.9f;
    for (int k = 0; k < 3; k++)
      px::line(x, y, x + (int) lroundf(sinf(th + k * 2.0944f) * r), y - (int) lroundf(cosf(th + k * 2.0944f) * r), turning ? on : off);
    px::put(x, y, px::hex(0xFFC857));
  }
  for (int i = 0; i < f.nsub; i++) {
    int x = f.subs[i * 2], y = f.subs[i * 2 + 1] + MAP_Y;
    px::rect(x - 3, y - 3, 7, 7, px::hex(0xFFC857)), px::rect(x - 1, y - 1, 3, 3, C_SHADOW);
  }
  int named = 0;
  for (int i = 0; i < MAXV; i++) {
    Vessel &v = ves[i];
    if (!v.used) continue;
    float x, y;
    proj(v.lat, v.lon, x, y);
    if (x < 4 || x > 475 || y < MAP_Y + 4 || y > STRIP_Y - 5) continue;
    uint16_t c = kind_colour(v.kind);
    if (v.sog >= 0.5f) sea::arrow(x, y, sinf(v.cog * DEG), -cosf(v.cog * DEG), 11, 3.6f, c, C_SHADOW);
    else px::rect((int) x - 2, (int) y - 2, 5, 5, c), px::rect((int) x - 1, (int) y - 1, 3, 3, C_SHADOW);
    if (named++ < 7) {
      int w = sea::tw(v.name, 1);
      sea::txt_sh(std::max(2, std::min(478 - w, (int) x + 8)), (int) y - 3, v.name, c, C_SHADOW, 1);
    }
  }
  // which way the wind blows across the lease
  if (have()) {
    float a = (wind_from + 180) * DEG;
    sea::arrow(448, MAP_Y + 30, sinf(a), -cosf(a), 26, 7, px::hex(0x8FD3FF), C_SHADOW);
    sea::txt_c(448, MAP_Y + 50, "WIND", C_DIM, 1);
  }
  px::rect(0, 0, 480, MAP_Y - 1, C_PANEL), px::rect(0, STRIP_Y + 1, 480, 479 - STRIP_Y, C_PANEL);
  snprintf(b, sizeof b, "%d TURBINE POSITIONS CHARTED", f.nturb);
  sea::txt(12, 391, b, C_TXT, 2);
  sea::txt(12, 411, f.model, C_DIM, 2, 300);
  sea::txt_r(468, 411, "MAP: OPENSTREETMAP", C_FAINT, 1);
  px::hline(12, 431, 456, C_RULE);
  if (!pc_seen) {
    sea::txt_c(240, 446, "WAITING FOR PC", C_FAINT, 2);
  } else if (have()) {
    snprintf(b, sizeof b, "ASHORE EST %d MW", (int) lroundf(mw));
    sea::txt(12, 438, b, C_TXT, 2);
    snprintf(b, sizeof b, "TODAY SO FAR %d%%", cf);
    sea::txt_r(468, 438, b, C_DIM, 2);
    snprintf(b, sizeof b, n_ves == 1 ? "%d VESSEL" : "%d VESSELS", n_ves);
    sea::txt(12, 459, b, C_DIM, 2);
    if (f.ncable) {
      snprintf(b, sizeof b, "CABLE TO %s", f.landfall);
      sea::txt_r(468, 459, b, C_DIM, 2);
    }
  }
}

// ---- 48 hours ------------------------------------------------------------------------------------------
inline void draw_forecast() {
  char b[48];
  px::rect(0, MAP_Y, 480, 480 - MAP_Y, C_PANEL);
  bool ok = pc_seen && fc_place == place && fc_n > 1;
  const int X0 = 44, PW = 9;  // 48 hours, 9 px each
  struct Panel { int y, h; const char *title; float top; };
  float wtop = 28, htop = 3;
  for (int i = 0; i < fc_n && ok; i++) wtop = std::max(wtop, fc[i][0] / 10.0f + 2), htop = std::max(htop, fc[i][2] / 10.0f + 0.5f);
  const Panel P[3] = {{50, 96, "WIND AT HUB HEIGHT  M/S", wtop}, {176, 76, "OUTPUT  EST  % OF CAPACITY", 100}, {282, 76, "WAVES  M", htop}};
  for (int k = 0; k < 3; k++) {
    sea::txt(12, P[k].y - 14, P[k].title, k == 1 ? px::hex(0xFFC857) : C_DIM, 1);
    px::hline(X0, P[k].y + P[k].h, PW * 48, C_RULE);
    snprintf(b, sizeof b, "%d", (int) P[k].top);
    sea::txt_r(X0 - 6, P[k].y, b, C_FAINT, 1), sea::txt_r(X0 - 6, P[k].y + P[k].h - 7, "0", C_FAINT, 1);
  }
  auto ypos = [&](int k, float v) { return P[k].y + P[k].h - (int) (sea::clampf(v / P[k].top, 0, 1) * P[k].h); };
  static const float RULES[2] = {3, 25};
  for (float r : RULES) sea::dashed(X0, ypos(0, r), X0 + PW * 48, ypos(0, r), C_FAINT, 3, 4);
  sea::txt(X0 + PW * 48 - 46, ypos(0, 3) - 9, "CUT-IN", C_FAINT, 1), sea::txt(X0 + PW * 48 - 52, ypos(0, 25) + 3, "CUT-OUT", C_FAINT, 1);
  if (!ok) {
    sea::txt_c(240, 200, pc_seen ? "NO FORECAST YET" : "WAITING FOR PC", C_FAINT, 3);
  } else {
    for (int i = 0; i < fc_n; i++) {
      int x = X0 + i * PW;
      uint32_t t = fc_t0 + i * 3600u;
      int hour = (int) (((int64_t) t + tz_off) % 86400 / 3600);
      if (hour == 0) px::vline(x, 40, 322, C_RULE);
      if (i == 0) {
        sea::txt(x - 8, 364, "NOW", C_TXT, 1);
      } else if (hour % 6 == 0 && i > 2) {
        snprintf(b, sizeof b, "%02d", hour);
        sea::txt_c(x + 1, 364, b, hour == 0 ? C_DIM : C_FAINT, 1);
      }
      int pct = fc[i][1], yo = ypos(1, pct);
      px::rect(x + 1, yo, PW - 2, P[1].y + P[1].h - yo, px::mix(px::hex(0x3A2C10), px::hex(0xFFC857), 0.35f + 0.65f * pct / 100.0f));
      if (fc[i][2] >= 0) {
        int yw = ypos(2, fc[i][2] / 10.0f);
        px::rect(x + 1, yw, PW - 2, P[2].y + P[2].h - yw, fc[i][2] < 15 ? C_GREEN : px::hex(0x3F6E96));
      }
      if (i + 1 < fc_n) sea::thick(x + PW / 2, ypos(0, fc[i][0] / 10.0f), x + PW + PW / 2, ypos(0, fc[i + 1][0] / 10.0f), px::hex(0x8FD3FF), 2);
    }
    px::vline(X0, 44, 318, C_DIM);
  }
  sea::dashed(X0, ypos(2, 1.5f), X0 + PW * 48, ypos(2, 1.5f), C_TXT, 3, 4);
  sea::txt_r(X0 + PW * 48, P[2].y - 14, "DASHED: 1.5 M WORK LIMIT", C_GREEN, 1);
  px::hline(0, STRIP_Y, 480, C_RULE);
  sea::txt(12, 392, "WORK WINDOW  WAVES UNDER 1.5 M", C_FAINT, 2);
  if (pc_seen && win_place == place) sea::txt(12, 414, win_words, C_GREEN, 3, 456);
  if (have()) {
    snprintf(b, sizeof b, "TODAY EST %d%% OF CAPACITY", cf);
    sea::txt(12, 448, b, C_DIM, 2);
  }
  sea::txt_r(468, 466, "MODEL: OPEN-METEO", C_FAINT, 1);
}

// ---- top line and strip --------------------------------------------------------------------------------
inline void draw_top() {
  const Farm &f = FARMS[place];
  char b[24];
  px::rect(0, 0, 480, MAP_Y - 1, C_PANEL), px::hline(0, MAP_Y - 1, 480, C_RULE);
  sea::txt(8, 6, f.name, C_TXT, 2, 330);
  sea::hhmm(sea::now_s(), tz_off, b, sizeof b);
  if (!have()) snprintf(b, sizeof b, "--:--");
  sea::txt_r(454, 6, b, C_TXT, 2);
  if (env.dl > 0.5f) px::disc(466, 12, 5, px::hex(0xFFD75A));
  else px::disc(466, 12, 5, px::hex(0xC9D4E4)), px::disc(469, 10, 4, C_PANEL);
}

inline int strip_key = -1;
inline void draw_strip() {
  char b[64];
  px::rect(0, STRIP_Y, 480, 480 - STRIP_Y, C_PANEL), px::hline(0, STRIP_Y, 480, C_RULE);
  if (!pc_seen) {
    sea::txt_c(240, 424, "WAITING FOR PC", C_FAINT, 3);
    return;
  }
  if (!have()) return;
  snprintf(b, sizeof b, "WIND %.1f M/S %s", wind, compass(wind_from));
  int w = sea::txt(12, 391, b, C_TXT, 2);
  static const char *const WHY[] = {"", "STILL: LIGHT WIND", "PARKED: HIGH WIND", "PARKED: ICING EST"};
  if (state == 0) snprintf(b, sizeof b, "ROTOR EST %.1f RPM", rpm);
  else snprintf(b, sizeof b, "%s", WHY[state & 3]);
  sea::txt_r(468, 391, b, state == 0 ? C_TXT : C_AMBER, 2);
  int rw = sea::tw(b, 2);
  snprintf(b, sizeof b, "AT %d M", (int) FARMS[place].hub_m);
  if (22 + w + sea::tw(b, 1) + 10 < 468 - rw) sea::txt(22 + w, 397, b, C_FAINT, 1);
  if (iso_mw >= 0) {
    snprintf(b, sizeof b, "ALL NEW ENGLAND WIND NOW: %d MW", (int) lroundf(iso_mw));
    sea::txt(12, 413, b, px::hex(0x8FD3FF), 2, 456);
  } else {
    sea::txt(12, 413, FARMS[place].model, C_DIM, 2, 456);
  }
  px::hline(12, 433, 456, C_RULE);
  if (sea_place == place) {
    if (period >= 1) snprintf(b, sizeof b, "SEA %.1f M  %d S", hs, (int) period);
    else snprintf(b, sizeof b, "SEA %.1f M", hs);
    w = sea::txt(12, 440, b, C_TXT, 2);
    snprintf(b, sizeof b, strcmp(sea_src, "MODEL") ? "BUOY %s" : "%s", sea_src);
    sea::txt(22 + w, 446, b, C_FAINT, 1);
  }
  snprintf(b, sizeof b, n_ves == 1 ? "%d VESSEL" : "%d VESSELS", n_ves);
  sea::txt_r(468, 440, b, n_ves ? C_TXT : C_DIM, 2);
  if (win_place == place) {
    snprintf(b, sizeof b, "WORK WINDOW %s", win_words);
    sea::txt(12, 460, b, C_GREEN, 2, 456);
  }
}

// ---- data from the PC ------------------------------------------------------------------------------------
inline void take_vessel(std::string *f, int n) {
  if (n < 11 || in_place != place) return;
  uint32_t mmsi = strtoul(f[1].c_str(), nullptr, 10);
  int at = -1, free_ = -1;
  for (int i = 0; i < MAXV; i++) {
    if (ves[i].used && ves[i].mmsi == mmsi) at = i;
    if (!ves[i].used && free_ < 0) free_ = i;
  }
  if (at < 0) at = free_;
  if (at < 0) return;
  Vessel &v = ves[at];
  if (!v.used) memset(&v, 0, sizeof v);
  v.used = 1, v.mmsi = mmsi, v.gen = gen;
  v.lat = atoi(f[2].c_str()) * 1e-5f, v.lon = atoi(f[3].c_str()) * 1e-5f;
  v.sog = strtof(f[4].c_str(), nullptr), v.cog = strtof(f[5].c_str(), nullptr);
  v.kind = f[6].empty() ? 'O' : f[6][0], v.len = atoi(f[7].c_str());
  v.fix_ms = esphome::millis() - (uint32_t) (sea::clampf(strtof(f[8].c_str(), nullptr), 0, 3600) * 1000);
  sea::put_str(v.name, sizeof v.name, f[9]), sea::put_str(v.words, sizeof v.words, f[10]);
}

inline void update(const std::string &data) {
  if (!ready) return;
  sea::each_line(data, [](std::string *f, int n) {
    if (f[0] == "clock" && n >= 2) {
      sea::set_epoch(strtoul(f[1].c_str(), nullptr, 10));
    } else if (f[0] == "f" && n >= 15) {
      data_place = atoi(f[1].c_str());
      wind = strtof(f[2].c_str(), nullptr), wind_from = strtof(f[3].c_str(), nullptr), gust = strtof(f[4].c_str(), nullptr);
      rpm = strtof(f[5].c_str(), nullptr), mw = strtof(f[6].c_str(), nullptr), cap = strtof(f[7].c_str(), nullptr);
      cf = atoi(f[8].c_str()), homes = atoi(f[9].c_str()), air = strtof(f[10].c_str(), nullptr);
      vis_km = strtof(f[11].c_str(), nullptr), cloud = strtof(f[12].c_str(), nullptr) / 100.0f;
      state = atoi(f[13].c_str()), tz_off = atoi(f[14].c_str());
      iso_mw = -1;
    } else if (f[0] == "sea" && n >= 8) {
      sea_place = atoi(f[1].c_str());
      hs = strtof(f[2].c_str(), nullptr), period = strtof(f[3].c_str(), nullptr), wave_from = strtof(f[4].c_str(), nullptr);
      water = strtof(f[5].c_str(), nullptr), sea::put_str(sea_src, sizeof sea_src, f[6]), sea_age = strtof(f[7].c_str(), nullptr);
    } else if (f[0] == "iso" && n >= 3) {
      iso_mw = strtof(f[1].c_str(), nullptr), iso_age = strtof(f[2].c_str(), nullptr);
    } else if (f[0] == "win" && n >= 3) {
      win_place = atoi(f[1].c_str()), sea::put_str(win_words, sizeof win_words, f[2]);
    } else if (f[0] == "fc" && n >= 4) {
      fc_place = atoi(f[1].c_str()), fc_t0 = strtoul(f[2].c_str(), nullptr, 10), fc_n = 0;
      for (const char *s = f[3].c_str(); s && *s && fc_n < 48; fc_n++) {
        const char *a = strchr(s, ':'), *c = a ? strchr(a + 1, ':') : nullptr;
        fc[fc_n][0] = atoi(s), fc[fc_n][1] = a ? atoi(a + 1) : 0, fc[fc_n][2] = c ? atoi(c + 1) : -1;
        s = strchr(s, ',');
        if (s) s++;
      }
    } else if (f[0] == "b" && n >= 3) {
      in_place = atoi(f[2].c_str()), gen++;
    } else if (f[0] == "v") {
      take_vessel(f, n);
    } else if (f[0] == "e") {
      n_ves = 0;
      for (int i = 0; i < MAXV && in_place == place; i++) {
        if (ves[i].used && ves[i].gen != gen) ves[i].used = 0;
        n_ves += ves[i].used;
      }
      in_place = -1;
    }
  });
  pc_seen = true, rx_ms = esphome::millis();
}

// ---- touch -------------------------------------------------------------------------------------------------
inline void go(int p) {
  place = (p + NFARM) % NFARM;
  for (int i = 0; i < MAXV; i++) ves[i].used = 0;  // the PC sends the new farm within seconds
  n_ves = 0;
}

inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  if (e == px::SWIPE_UP) view = std::min(2, view + 1);
  else if (e == px::SWIPE_DOWN) view = std::max(0, view - 1);
  else if (e == px::SWIPE_LEFT || (e == px::TAP && view == 0)) go(place + 1);
  else if (e == px::SWIPE_RIGHT) go(place - 1);
}

// Send changed rows to the panel. Each row is read once: byte-swapped two pixels at a time into internal RAM
// while a hash of it is taken, and pushed only if the hash differs from last time. This replaces px::present(),
// which compares against and copies a second full frame in slow external RAM on every row.
inline void present_fast(int y_end, bool strip_too) {
  static uint32_t row_hash[480];
  static bool primed = false;
  alignas(4) static uint16_t strip[480];
  if (!primed) y_end = 480, strip_too = true;
  for (int y = 0; y < 480; y++) {
    if (y >= y_end && (y < STRIP_Y || !strip_too)) continue;
    const uint32_t *src = (const uint32_t *) (px::buf + y * 480);
    uint32_t *dst = (uint32_t *) strip, h = 2166136261u;
    for (int x = 0; x < 240; x++) {
      uint32_t v = src[x];
      h = (h ^ v) * 16777619u;
      dst[x] = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
    }
    if (primed && h == row_hash[y]) continue;
    row_hash[y] = h;
    px::panel->draw_pixels_at(0, y, 480, 1, (const uint8_t *) strip, esphome::display::COLOR_BITNESS_565, true);
  }
  primed = true;
}

// ---- entry points --------------------------------------------------------------------------------------------
inline void init() { want_start = true; }

inline void frame() {
  if (!ready) {
    if (!want_start || !px::buf || esphome::millis() < 1500) return;
    bool ok = sea::take(bg, 480 * 480 * 2);
    ok = sea::take(mask, 480 * MAP_H) && ok, ok = sea::take(ves, sizeof(Vessel) * MAXV) && ok;
    ready = ok;
    C_PANEL = px::hex(0x070B11), C_RULE = px::hex(0x1C2A38), C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x9AAABB);
    C_FAINT = px::hex(0x5C6E84), C_AMBER = px::hex(0xFFB547), C_GREEN = px::hex(0x6FE0A0), C_SHADOW = px::hex(0x02050A);
    if (!ready) {
      px::fill(0);
      px::text_center(240, 232, "WIND FARM", px::hex(0x9AAABB), 2);
      px::present();
      return;
    }
  }
  uint32_t now = esphome::millis();
  float dt = sea::clampf((now - last_ms) / 1000.0f, 0, 0.5f);
  last_ms = now;
  handle_touch();
  static int was_view = -1;
  bool entered = was_view != view;
  was_view = view;
  if (rx_ms && now - rx_ms > 900000) {  // the PC has been gone a quarter of an hour: nothing shown is true any more
    for (int i = 0; i < MAXV; i++) ves[i].used = 0;
    data_place = sea_place = fc_place = win_place = -1, n_ves = 0, iso_mw = -1;
  }
  const Farm &f = FARMS[place];
  bool live = have();
  float target = live && state == 0 ? rpm : 0;
  rpm_now += (target - rpm_now) * sea::clampf(dt * 0.5f, 0, 1);  // spin up and run down over a few seconds
  step_rad = rpm_now * 0.10472f * dt;
  rot = fmodf(rot + step_rad, 6.2831853f);
  env.dl = sea::epoch ? sea::daylight(sea::sun_elev(sea::now_s(), f.c_lat, f.c_lon)) : 1;
  env.cloud = live ? cloud : 0.2f, env.vis_km = live ? vis_km : 30, env.wind = live ? wind * 0.78f : 4;
  bool swell_known = pc_seen && sea_place == place;
  env.hs = swell_known ? hs : 0.5f, env.period = swell_known && period >= 2 ? period : 7;
  env.wave_rel = ((swell_known && wave_from >= 0 ? wave_from : live ? wind_from : 250) + 180 - f.cam) * DEG;
  int dq = (int) (env.dl * 16 + 0.5f), cq = (int) (env.cloud * 5 + 0.5f), vq = (int) (logf(sea::clampf(env.vis_km, 0.3f, 30)) * 3 + 4);
  int key = place | view << 4 | dq << 6 | cq << 11 | vq << 14;
  if (view != 0) key = place | view << 4;
  bool full = true, strip_new = view != 0, bg_new = key != bg_key;
  if (key != bg_key) {
    bg_key = key;
    if (view == 0) env.dl = dq / 16.0f, scn::backdrop(bg, cam, env), learn_backdrop(), strip_key = -1;
    else if (view == 1) build_plan();
  }
  if (view == 0) {
    static uint32_t fno = 0;
    full = (++fno & 1) || entered || bg_new;
    restore_sky(full);
    scn::palette(env);
    draw_scene(now, full);
    // The strip changes at most once a second; nothing else draws there, so it stays in the buffer between.
    int sk = place ^ (int) (rx_ms * 31) ^ (int) (now / 1000) << 8 ^ (entered ? 0x55AA : 0);
    if (sk != strip_key) strip_key = sk, draw_strip(), strip_new = true;
  } else if (view == 1) {
    memcpy(px::buf, bg, 480 * 480 * 2);
    draw_plan(now);
  } else {
    static int drawn_key = -1;  // a still page: drawn when something changes, and once a second for the clock
    int k = place ^ (int) (rx_ms * 31) ^ (int) (now / 1000) << 8;
    if (k == drawn_key && !entered) return;
    drawn_key = k;
    draw_forecast();
  }
  draw_top();
  present_fast(full ? STRIP_Y : cam.hz + 1, strip_new);
}

}  // namespace windfarm
