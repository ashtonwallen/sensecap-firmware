// Atlantic Crossing: the North Atlantic air bridge now. A map from New England to Western Europe (oblique
// stereographic, so great-circle tracks read as gentle arcs) with every airliner heard over the ocean as a small
// arrow with a short trail: amber eastbound, blue westbound. Volunteer receivers do not reach mid-ocean, so an
// aircraft heard on its way out is carried along its great circle and drawn hollow (EST) until it is heard
// again; nothing is drawn that was never heard. The jet stream (250 hPa wind) is a soft violet band with
// chevrons; the day's NAT tracks are lines with their letters, or two dashed TYPICAL corridors when the track
// message could not be read. Top line: aircraft over the ocean, east and west, local and Zulu time.
// Touch: swipe sideways for OCEAN / WESTERN GATEWAYS / EASTERN GATEWAYS / TIDE (24 h of east and west traffic).
// Tap an aircraft for its card, the strip for the aircraft it names, the card to close it.
// Full 480x480 through pixels.h (no LVGL). Data from companion/sensecap/atlantic.py through set_atlantic:
//   clock unix utc_offset feed_ok | b kind | e kind
//   p hex callsign airline type orig orig_name dest dest_name lat lon track gs alt est unseen_min water_min
//     eta_min eta_place tail_kt dir ocean
//   n kind hex title detail right | k letter dir kind lat,lon;... | w lat0 lon0 step nlat nlon | wr spd:from,...
//   h last_bin_unix bin_s | hr east,west;...
// Land: atlantic_map.h (written by `python -m sensecap.atlantic --make-map`).
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "esp_heap_caps.h"
#include "atlantic_map.h"

namespace atlantic {

static_assert(px::W == 480 && px::SCALE == 1, "atlantic.h must be included before pixels.h");

static const int TOP = 26, STRIP_Y = 384, CARD_Y = 262, MAP_H = STRIP_Y - TOP;
static const int MAXP = 420, TRAIL = 10, MAXN = 8, MAXK = 14, MAXKP = 12, WLAT = 8, WLON = 18, NBIN = 144;
static const int NPLACE = sizeof(PLACES) / sizeof(PLACES[0]);
static const float D2R = 0.01745329f;

inline uint16_t C_TXT, C_DIM, C_FAINT, C_PANEL, C_RULE, C_SHADOW, C_EAST, C_WEST, C_JET, C_GRID, C_RED;
inline uint16_t C_SEA[16], C_LAND[16], C_COAST[16];

struct Plane {
  char hex[7], cs[9], airline[21], type[5], oc[5], on[15], dc[5], dn[15], place[14];
  uint8_t used, est, east, ocean, has_water, has_eta, has_tail, nt;
  int16_t gs, unseen, water, eta, tail, gen, sx, sy;
  int32_t alt;
  float lat, lon, trk;          // last fix from the PC (already carried to its send time)
  float x, y, ex, ey, hx, hy;   // shown on the projection plane; what is left of the last correction; heading
  float tx[TRAIL], ty[TRAIL];
  uint32_t fix_ms, trail_ms;
};
struct Note { char kind[28], hex[7], title[30], detail[34], right[24]; };
struct Track { char letter[3]; uint8_t east, typical, n; float lat[MAXKP], lon[MAXKP]; };

inline Plane *planes = nullptr;
inline Note *notes = nullptr, *notes_in = nullptr;
inline Track *tracks = nullptr, *tracks_in = nullptr;
inline uint8_t *wspd = nullptr;        // [WLAT][WLON] knots / 2
inline int16_t *wdir = nullptr, *tide = nullptr;   // tide: [NBIN][2]
inline uint16_t *bg = nullptr;
inline int n_notes = 0, n_notes_in = 0, n_tracks = 0, n_tracks_in = 0, w_row = 0;
inline float w_lat0 = 35, w_lon0 = -75, w_step = 5;
inline int w_nlat = 0, w_nlon = 0;
inline bool ready = false, want_start = false, bg_dirty = true, feed_ok = true;
inline int view = 0, sel = -1, note_plane = -1;
inline char cur_kind = 0;
inline int16_t pgen = 0;
inline uint32_t epoch = 0, clock_ms = 0, rx_ms = 0, tide_end = 0;
inline int tz = 0;
static const char *const VIEW_NAME[4] = {"OCEAN", "WESTERN GATEWAYS", "EASTERN GATEWAYS", "TIDE"};

// ---- helpers ----------------------------------------------------------------------------------------
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline uint32_t now_s() { return epoch ? epoch + (esphome::millis() - clock_ms) / 1000 : 0; }
inline void stereo(float lat, float lon, float &x, float &y) {
  float la = lat * D2R, dl = lon * D2R - ST_LAM0, s0 = sinf(ST_PHI0), c0 = cosf(ST_PHI0), cl = cosf(la), sl = sinf(la), cd = cosf(dl);
  float k = 2 / (1 + s0 * sl + c0 * cl * cd);
  x = k * cl * sinf(dl), y = k * (c0 * sl - s0 * cl * cd);
}
inline void unstereo(float x, float y, float &lat, float &lon) {
  float rho = hypotf(x, y);
  if (rho < 1e-6f) { lat = ST_PHI0 / D2R, lon = ST_LAM0 / D2R; return; }
  float c = 2 * atanf(rho / 2), sc = sinf(c), cc = cosf(c);
  lat = asinf(clampf(cc * sinf(ST_PHI0) + y * sc * cosf(ST_PHI0) / rho, -1, 1)) / D2R;
  lon = (ST_LAM0 + atan2f(x * sc, rho * cosf(ST_PHI0) * cc - y * sinf(ST_PHI0) * sc)) / D2R;
}
inline void proj(float x, float y, float &sx, float &sy) {
  const MapView &m = MAPVIEW[view < 3 ? view : 0];
  sx = m.ox + x * m.k, sy = m.oy - y * m.k;
}
inline void geo(float lat, float lon, float &sx, float &sy) {
  float x, y;
  stereo(lat, lon, x, y), proj(x, y, sx, sy);
}
inline void tri(float ax, float ay, float bx, float by, float cx, float cy, uint16_t c) {
  int x0 = std::max(0, (int) floorf(std::min({ax, bx, cx}))), x1 = std::min(px::W - 1, (int) ceilf(std::max({ax, bx, cx})));
  int y0 = std::max(TOP, (int) floorf(std::min({ay, by, cy}))), y1 = std::min(px::H - 1, (int) ceilf(std::max({ay, by, cy})));
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float qx = x + 0.5f, qy = y + 0.5f;
      float w0 = (bx - ax) * (qy - ay) - (by - ay) * (qx - ax);
      float w1 = (cx - bx) * (qy - by) - (cy - by) * (qx - bx);
      float w2 = (ax - cx) * (qy - cy) - (ay - cy) * (qx - cx);
      if ((w0 >= 0 && w1 >= 0 && w2 >= 0) || (w0 <= 0 && w1 <= 0 && w2 <= 0)) px::buf[y * px::W + x] = c;
    }
}
inline void ring(int cx, int cy, int r, uint16_t c) {
  for (int a = 0; a < 64; a++) px::put(cx + lroundf(cosf(a * 0.09817f) * r), cy + lroundf(sinf(a * 0.09817f) * r), c);
}
inline void darken(int x, int y, int w, int h) {
  int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(px::W, x + w), y1 = std::min(px::H, y + h);
  for (int j = y0; j < y1; j++)
    for (int i = x0; i < x1; i++) px::buf[j * px::W + i] = px::quarter(px::buf[j * px::W + i]);
}
inline void seg(float x0, float y0, float x1, float y1, uint16_t c, int dash = 0) {
  if (std::max(y0, y1) < TOP || std::min(y0, y1) >= STRIP_Y || std::max(x0, x1) < 0 || std::min(x0, x1) > 479) return;
  if (fabsf(x0) > 3000 || fabsf(x1) > 3000 || fabsf(y0) > 3000 || fabsf(y1) > 3000) return;
  if (!dash) {
    px::line((int) x0, (int) y0, (int) x1, (int) y1, c);
    return;
  }
  float len = hypotf(x1 - x0, y1 - y0);
  for (float d = 0; d < len; d += 1)
    if (((int) d / dash) % 2 == 0) {
      int x = (int) (x0 + (x1 - x0) * d / len), y = (int) (y0 + (y1 - y0) * d / len);
      if (y >= TOP && y < STRIP_Y) px::put(x, y, c);
    }
}
// one line of text that never runs past max_px: cut with "..." when too long
inline int txt(int x, int y, const char *s, uint16_t c, int sc, int max_px = 480) {
  char b[80];
  int room = std::max(0, std::min(max_px, 480 - x)) / (6 * sc), n = (int) strlen(s);
  if (n > room) {
    if (room < 4) return 0;
    snprintf(b, sizeof b, "%.*s...", std::min(room - 3, 70), s);
    s = b;
  }
  px::text(x, y, s, c, sc);
  return (int) strlen(s) * 6 * sc;
}
inline void txt_r(int xr, int y, const char *s, uint16_t c, int sc) { px::text(xr - px::text_width(s, sc), y, s, c, sc); }
inline void txt_sh(int x, int y, const char *s, uint16_t c, int sc) {
  px::text(x + 1, y + 1, s, C_SHADOW, sc);
  px::text(x, y, s, c, sc);
}
inline void put_str(char *dst, size_t cap, const std::string &s) {
  size_t n = std::min(cap - 1, s.size());
  memcpy(dst, s.data(), n);
  dst[n] = 0;
}
inline int find_plane(const char *hex) {
  if (!hex[0]) return -1;
  for (int i = 0; i < MAXP; i++)
    if (planes[i].used && !strcmp(planes[i].hex, hex)) return i;
  return -1;
}
inline void span(int minutes, char *b, size_t n) {
  if (minutes < 60) snprintf(b, n, "%d MIN", minutes);
  else snprintf(b, n, "%d H %02d M", minutes / 60, minutes % 60);
}

// ---- data from the PC -------------------------------------------------------------------------------------
// Where an aircraft is drawn now: its fix carried on at its ground speed, plus the fading rest of the last correction.
inline void place(Plane &p, uint32_t now) {
  uint32_t age = std::min<uint32_t>(now - p.fix_ms, 300000);
  float d = p.gs * (age / 3.6e6f) / 60.0f, t = p.trk * D2R;
  float lat = p.lat + d * cosf(t), lon = p.lon + d * sinf(t) / std::max(0.2f, cosf(p.lat * D2R));
  float x, y, k = expf(-(float) (now - p.fix_ms) / 8000.0f);
  stereo(lat, lon, x, y);
  p.x = x + p.ex * k, p.y = y + p.ey * k;
}

inline void take_plane(std::string *f, int n) {
  if (n < 22) return;
  int slot = -1, spare = -1;
  for (int i = 0; i < MAXP; i++) {
    if (planes[i].used && f[1] == planes[i].hex) { slot = i; break; }
    if (!planes[i].used && spare < 0) spare = i;
  }
  bool fresh = slot < 0;
  if (fresh) slot = spare;
  if (slot < 0) return;
  Plane &p = planes[slot];
  uint32_t now = esphome::millis();
  float ox = 0, oy = 0;
  if (fresh) {
    memset(&p, 0, sizeof p);
    p.used = 1;
    put_str(p.hex, sizeof p.hex, f[1]);
  } else {
    place(p, now);
    ox = p.x, oy = p.y;
  }
  put_str(p.cs, sizeof p.cs, f[2]), put_str(p.airline, sizeof p.airline, f[3]), put_str(p.type, sizeof p.type, f[4]);
  put_str(p.oc, sizeof p.oc, f[5]), put_str(p.on, sizeof p.on, f[6]), put_str(p.dc, sizeof p.dc, f[7]), put_str(p.dn, sizeof p.dn, f[8]);
  p.lat = strtof(f[9].c_str(), nullptr), p.lon = strtof(f[10].c_str(), nullptr), p.trk = strtof(f[11].c_str(), nullptr);
  p.gs = atoi(f[12].c_str()), p.alt = atoi(f[13].c_str()), p.est = f[14] == "1", p.unseen = atoi(f[15].c_str());
  p.has_water = !f[16].empty(), p.water = atoi(f[16].c_str()), p.has_eta = !f[17].empty(), p.eta = atoi(f[17].c_str());
  put_str(p.place, sizeof p.place, f[18]);
  p.has_tail = !f[19].empty(), p.tail = atoi(f[19].c_str()), p.east = f[20] != "W", p.ocean = f[21] == "1", p.gen = pgen;
  p.fix_ms = now, p.ex = p.ey = 0;
  float x, y, ax, ay, t = p.trk * D2R;
  stereo(p.lat, p.lon, x, y);
  stereo(p.lat + 0.3f * cosf(t), p.lon + 0.3f * sinf(t) / std::max(0.2f, cosf(p.lat * D2R)), ax, ay);
  float l = hypotf(ax - x, ay - y);
  if (l > 0) p.hx = (ax - x) / l, p.hy = (ay - y) / l;
  if (fresh) p.x = x, p.y = y, p.trail_ms = now;
  else if (hypotf(ox - x, oy - y) < 0.02f) p.ex = ox - x, p.ey = oy - y;   // glide the correction away
  else p.nt = 0;                                                               // too far to be the same path
}

inline void take_track(std::string *f, int n) {
  if (n < 5 || n_tracks_in >= MAXK) return;
  Track &k = tracks_in[n_tracks_in++];
  put_str(k.letter, sizeof k.letter, f[1]);
  k.east = f[2] != "W", k.typical = f[3] != "TODAY", k.n = 0;
  size_t p = 0;
  while (p < f[4].size() && k.n < MAXKP) {
    size_t e = f[4].find(';', p);
    if (e == std::string::npos) e = f[4].size();
    std::string one = f[4].substr(p, e - p);
    size_t c = one.find(',');
    if (c != std::string::npos) k.lat[k.n] = strtof(one.c_str(), nullptr), k.lon[k.n] = strtof(one.c_str() + c + 1, nullptr), k.n++;
    p = e + 1;
  }
}

inline void update(const std::string &data) {
  if (!ready) return;
  std::string f[24];
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    int n = px::split(data.substr(pos, end - pos), f, 24);
    pos = end + 1;
    if (f[0] == "clock" && n >= 3) {
      epoch = strtoul(f[1].c_str(), nullptr, 10), tz = atoi(f[2].c_str()), clock_ms = esphome::millis();
      feed_ok = n < 4 || f[3] != "0";
    } else if (f[0] == "b" && n >= 2 && !f[1].empty()) {
      cur_kind = f[1][0];
      if (cur_kind == 'p') pgen++;
      if (cur_kind == 'n') n_notes_in = 0;
      if (cur_kind == 'k') n_tracks_in = 0;
      if (cur_kind == 'w') w_row = 0;
    } else if (f[0] == "e" && n >= 2 && !f[1].empty() && f[1][0] == cur_kind) {
      if (cur_kind == 'p') {
        for (int i = 0; i < MAXP; i++)
          if (planes[i].used && planes[i].gen != pgen) {
            planes[i].used = 0;
            if (sel == i) sel = -1;
          }
        rx_ms = esphome::millis();
      } else if (cur_kind == 'n') std::swap(notes, notes_in), n_notes = n_notes_in;
      else if (cur_kind == 'k') std::swap(tracks, tracks_in), n_tracks = n_tracks_in, bg_dirty = true;
      else if (cur_kind == 'w') bg_dirty = true;
      cur_kind = 0;
    } else if (f[0] == "p" && cur_kind == 'p') take_plane(f, n);
    else if (f[0] == "k" && cur_kind == 'k') take_track(f, n);
    else if (f[0] == "n" && cur_kind == 'n' && n >= 6 && n_notes_in < MAXN) {
      Note &q = notes_in[n_notes_in++];
      put_str(q.kind, sizeof q.kind, f[1]), put_str(q.hex, sizeof q.hex, f[2]), put_str(q.title, sizeof q.title, f[3]);
      put_str(q.detail, sizeof q.detail, f[4]), put_str(q.right, sizeof q.right, f[5]);
    } else if (f[0] == "w" && cur_kind == 'w' && n >= 6) {
      w_lat0 = strtof(f[1].c_str(), nullptr), w_lon0 = strtof(f[2].c_str(), nullptr), w_step = std::max(1.0f, strtof(f[3].c_str(), nullptr));
      w_nlat = std::min(WLAT, atoi(f[4].c_str())), w_nlon = std::min(WLON, atoi(f[5].c_str()));
    } else if (f[0] == "wr" && cur_kind == 'w' && n >= 2 && w_row < w_nlat) {
      const char *s = f[1].c_str();
      for (int j = 0; j < w_nlon && *s; j++) {
        char *e;
        wspd[w_row * WLON + j] = (uint8_t) clampf(strtof(s, &e) / 2, 0, 255);
        wdir[w_row * WLON + j] = *e == ':' ? (int16_t) strtol(e + 1, &e, 10) : 0;
        s = *e == ',' ? e + 1 : e;
      }
      w_row++;
    } else if (f[0] == "h" && cur_kind == 'h' && n >= 2) tide_end = strtoul(f[1].c_str(), nullptr, 10);
    else if (f[0] == "hr" && cur_kind == 'h' && n >= 2) {
      const char *s = f[1].c_str();
      for (int i = 0; i < NBIN; i++) {
        char *e;
        tide[i * 2] = *s ? (int16_t) strtol(s, &e, 10) : -1;
        if (*s) s = *e == ',' ? e + 1 : e;
        tide[i * 2 + 1] = *s ? (int16_t) strtol(s, &e, 10) : -1;
        if (*s) s = *e == ';' ? e + 1 : e;
      }
    }
  }
}

// wind speed (kt) at a place, from the grid
inline float wind_at(float lat, float lon) {
  if (w_nlat < 2 || w_nlon < 2) return 0;
  float fi = clampf((lat - w_lat0) / w_step, 0, w_nlat - 1.001f), fj = clampf((lon - w_lon0) / w_step, 0, w_nlon - 1.001f);
  int i = (int) fi, j = (int) fj;
  fi -= i, fj -= j;
  auto at = [](int a, int b) { return (float) wspd[a * WLON + b] * 2; };
  return (at(i, j) * (1 - fj) + at(i, j + 1) * fj) * (1 - fi) + (at(i + 1, j) * (1 - fj) + at(i + 1, j + 1) * fj) * fi;
}

// ---- background: sea and land, jet stream, graticule, tracks, places -------------------------------------------
struct Box {
  int x, y, w, h;
  bool hits(const Box &o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
};
inline Box map_boxes[64];
inline int n_map_boxes = 0;

inline void build_bg() {
  bg_dirty = false;
  const MapView &m = MAPVIEW[view];
  const uint8_t *land = LAND[view];
  uint16_t *save = px::buf;
  px::buf = bg;
  static float jet[24][32];   // 0..15 on a 16 px grid: how strong the 250 hPa wind is there
  for (int gy = 0; gy < 24; gy++)
    for (int gx = 0; gx < 32; gx++) {
      float lat, lon;
      unstereo((gx * 16 - m.ox) / m.k, (m.oy - (TOP + gy * 16)) / m.k, lat, lon);
      jet[gy][gx] = clampf((wind_at(lat, lon) - 60) / 80, 0, 1) * 15;
    }
  static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  auto is_land = [&](int x, int y) {
    if (x < 0 || x > 479 || y < TOP || y >= STRIP_Y) return false;
    return (bool) ((land[(y - TOP) * 60 + (x >> 3)] >> (x & 7)) & 1);
  };
  for (int y = TOP; y < STRIP_Y; y++) {
    int gy = (y - TOP) >> 4;
    float fy = ((y - TOP) & 15) / 16.0f;
    for (int x = 0; x < 480; x++) {
      int gx = x >> 4;
      float fx = (x & 15) / 16.0f;
      float d = (jet[gy][gx] * (1 - fx) + jet[gy][gx + 1] * fx) * (1 - fy) + (jet[gy + 1][gx] * (1 - fx) + jet[gy + 1][gx + 1] * fx) * fy;
      int lv = std::min(15, (int) (d + bayer[y & 3][x & 3] / 16.0f));
      bool l = is_land(x, y);
      bool edge = l && !(is_land(x - 1, y) && is_land(x + 1, y) && is_land(x, y - 1) && is_land(x, y + 1));
      bg[y * 480 + x] = edge ? C_COAST[lv] : l ? C_LAND[lv] : C_SEA[lv];
    }
  }
  // graticule every ten degrees, dotted
  for (int lat = 30; lat <= 70; lat += 10)
    for (float lon = -90; lon < 20; lon += 0.25f) {
      float sx, sy;
      geo(lat, lon, sx, sy);
      if (sy >= TOP && sy < STRIP_Y && ((int) (lon * 4) & 1)) px::put((int) sx, (int) sy, C_GRID);
    }
  for (int lon = -80; lon <= 10; lon += 10)
    for (float lat = 25; lat < 75; lat += 0.125f) {
      float sx, sy;
      geo(lat, lon, sx, sy);
      if (sy >= TOP && sy < STRIP_Y && ((int) (lat * 8) & 1)) px::put((int) sx, (int) sy, C_GRID);
    }
  n_map_boxes = 0;
  // jet stream chevrons where the wind is strong, pointing downwind
  float best = 0, blat = 0, blon = 0;
  for (int i = 0; i < w_nlat; i++)
    for (int j = 0; j < w_nlon; j++) {
      float spd = wspd[i * WLON + j] * 2, lat = w_lat0 + i * w_step, lon = w_lon0 + j * w_step;
      if (spd > best) best = spd, blat = lat, blon = lon;
      if (spd < 80) continue;
      float to = (wdir[i * WLON + j] + 180) * D2R, sx, sy, ax, ay;
      geo(lat, lon, sx, sy), geo(lat + 0.5f * cosf(to), lon + 0.5f * sinf(to) / cosf(lat * D2R), ax, ay);
      float l = hypotf(ax - sx, ay - sy);
      if (l <= 0 || sy < TOP + 8 || sy > STRIP_Y - 24 || sx < 8 || sx > 472) continue;
      float hx = (ax - sx) / l, hy = (ay - sy) / l, len = spd >= 120 ? 7 : 5;
      for (int o = 0; o < 2; o++) {
        float bx = sx - hx * o * 4, by = sy - hy * o * 4;
        px::line((int) bx, (int) by, (int) (bx - hx * len - hy * len * 0.7f), (int) (by - hy * len + hx * len * 0.7f), C_JET);
        px::line((int) bx, (int) by, (int) (bx - hx * len + hy * len * 0.7f), (int) (by - hy * len - hx * len * 0.7f), C_JET);
      }
    }
  // oceanic control boundary at 30 west (Gander | Shanwick), on the whole-ocean map
  if (view == 0) {
    float lx = 0, ly = 0;
    for (int lat = 45; lat <= 61; lat++) {
      float sx, sy;
      geo(lat, -30, sx, sy);
      if (lat > 45) seg(lx, ly, sx, sy, C_FAINT, 3);
      lx = sx, ly = sy;
    }
    float sx, sy;
    geo(46.2f, -30, sx, sy);
    txt_r((int) sx - 6, (int) sy, "GANDER", C_FAINT, 1);
    px::text((int) sx + 7, (int) sy, "SHANWICK", C_FAINT, 1);
  }
  // tracks: today's NAT tracks with their letters, or the typical corridors, dashed
  for (int i = 0; i < n_tracks; i++) {
    const Track &k = tracks[i];
    uint16_t c = px::mix(C_SEA[0], k.east ? C_EAST : C_WEST, k.typical ? 0.38f : 0.5f);
    float lx = 0, ly = 0, mx = 0, my = 0;
    for (int j = 0; j < k.n - 1; j++)
      for (int s = 0; s <= 6; s++) {
        float sx, sy, t = s / 6.0f;
        geo(k.lat[j] + (k.lat[j + 1] - k.lat[j]) * t, k.lon[j] + (k.lon[j + 1] - k.lon[j]) * t, sx, sy);
        if (j || s) seg(lx, ly, sx, sy, c, k.typical ? 5 : 0);
        lx = sx, ly = sy;
        if (j == (k.n - 1) / 2 && s == 3) mx = sx, my = sy;
      }
    char b[24];
    if (k.typical) snprintf(b, sizeof b, "TYPICAL %s", k.east ? "EASTBOUND" : "WESTBOUND");
    else snprintf(b, sizeof b, "%s", k.letter);
    int w = px::text_width(b, 1);
    float ex, ey;
    geo(k.lat[k.east ? 0 : k.n - 1], k.lon[k.east ? 0 : k.n - 1], ex, ey);   // letters at the western end
    int bx = k.typical ? (int) mx - w / 2 : (int) ex - w - 5, by = k.typical ? (int) my - 12 : (int) ey - 3;
    if (bx > 2 && bx + w < 478 && by > TOP + 2 && by < STRIP_Y - 26) {
      txt_sh(bx, by, b, px::mix(C_SEA[0], k.east ? C_EAST : C_WEST, 0.75f), 1);
      if (n_map_boxes < 60) map_boxes[n_map_boxes++] = {bx - 1, by - 1, w + 2, 9};
    }
  }
  if (best >= 80 && view == 0) {
    char b[24];
    float sx, sy;
    geo(blat, blon, sx, sy);
    snprintf(b, sizeof b, "JET STREAM %d KT", (int) best);
    int w = px::text_width(b, 1), bx = (int) clampf(sx - w / 2, 4, 474 - w), by = (int) clampf(sy + 10, TOP + 4, STRIP_Y - 30);
    txt_sh(bx, by, b, C_JET, 1);
    map_boxes[n_map_boxes++] = {bx - 1, by - 1, w + 2, 9};
  }
  // places
  for (int i = 0; i < NPLACE && n_map_boxes < 60; i++) {
    if (!((PLACES[i].where >> view) & 1)) continue;
    float fx, fy;
    geo(PLACES[i].lat, PLACES[i].lon, fx, fy);
    int sx = (int) fx, sy = (int) fy;
    if (sx < 4 || sx > 476 || sy < TOP + 4 || sy > STRIP_Y - 20) continue;
    px::disc(sx, sy, 2, C_SHADOW), px::disc(sx, sy, 1, C_DIM);
    int w = px::text_width(PLACES[i].name, 1) + 2, h = 9, g = 5;
    Box cand[4] = {{sx + g, sy - 4, w, h}, {sx - g - w, sy - 4, w, h}, {sx - w / 2, sy + g, w, h}, {sx - w / 2, sy - g - h, w, h}};
    for (auto &b : cand) {
      if (b.x < 2 || b.y < TOP + 2 || b.x + b.w > 478 || b.y + b.h > STRIP_Y - 16) continue;
      bool clash = false;
      for (int k = 0; k < n_map_boxes && !clash; k++) clash = b.hits(map_boxes[k]);
      if (clash) continue;
      map_boxes[n_map_boxes++] = b;
      txt_sh(b.x + 1, b.y + 1, PLACES[i].name, C_DIM, 1);
      break;
    }
  }
  // bottom edge of the map: view name, and what the marks mean
  darken(0, STRIP_Y - 15, 480, 15);
  px::text(8, STRIP_Y - 11, VIEW_NAME[view], C_DIM, 1);
  int x = 472;
  x -= px::text_width("ESTIMATED", 1), px::text(x, STRIP_Y - 11, "ESTIMATED", C_FAINT, 1);
  px::rect(x - 10, STRIP_Y - 11, 7, 7, C_DIM), px::rect(x - 9, STRIP_Y - 10, 5, 5, C_SEA[0]), x -= 22;
  x -= px::text_width("WESTBOUND", 1), px::text(x, STRIP_Y - 11, "WESTBOUND", C_FAINT, 1), px::rect(x - 10, STRIP_Y - 11, 7, 7, C_WEST), x -= 22;
  x -= px::text_width("EASTBOUND", 1), px::text(x, STRIP_Y - 11, "EASTBOUND", C_FAINT, 1), px::rect(x - 10, STRIP_Y - 11, 7, 7, C_EAST);
  px::buf = save;
}

// ---- aircraft ---------------------------------------------------------------------------------------------------
inline void draw_arrow(float sx, float sy, float hx, float hy, float L, float Wd, uint16_t c, uint16_t edge) {
  float fx = hx, fy = -hy, rx = hy, ry = hx;  // screen forward and right (screen y points down)
  for (int pass = 0; pass < 2; pass++) {
    float l = L + (pass ? 0 : 1.3f), w = Wd + (pass ? 0 : 1.3f);
    uint16_t col = pass ? c : edge;
    tri(sx + fx * l, sy + fy * l, sx - fx * l + rx * w, sy - fy * l + ry * w, sx - fx * l * 0.45f, sy - fy * l * 0.45f, col);
    tri(sx + fx * l, sy + fy * l, sx - fx * l - rx * w, sy - fy * l - ry * w, sx - fx * l * 0.45f, sy - fy * l * 0.45f, col);
  }
}

inline void draw_planes(uint32_t now) {
  bool stale = rx_ms && now - rx_ms > 300000;
  float L = view ? 6.5f : 4.6f, Wd = view ? 4.4f : 3.2f;
  for (int i = 0; i < MAXP; i++) {
    Plane &p = planes[i];
    if (!p.used) continue;
    if (!stale) place(p, now);
    if (now - p.trail_ms > 90000) {
      p.trail_ms = now;
      if (p.nt == TRAIL) memmove(p.tx, p.tx + 1, sizeof(float) * (TRAIL - 1)), memmove(p.ty, p.ty + 1, sizeof(float) * (TRAIL - 1)), p.nt--;
      p.tx[p.nt] = p.x, p.ty[p.nt] = p.y, p.nt++;
    }
    float sx, sy;
    proj(p.x, p.y, sx, sy);
    bool on = sx > -6 && sx < 486 && sy > TOP + 3 && sy < STRIP_Y - 16;
    p.sx = on ? (int16_t) sx : -999, p.sy = on ? (int16_t) sy : -999;
    if (!on) continue;
    uint16_t hue = p.east ? C_EAST : C_WEST;
    float lx = 0, ly = 0;
    for (int k = 0; k <= p.nt; k++) {
      float qx, qy;
      if (k < p.nt) proj(p.tx[k], p.ty[k], qx, qy);
      else qx = sx, qy = sy;
      if (k > 0 && fabsf(qx - lx) + fabsf(qy - ly) < 120)
        seg(lx, ly, qx, qy, px::mix(C_SEA[0], hue, (p.est ? 0.18f : 0.25f) + (p.est ? 0.2f : 0.45f) * k / (p.nt + 1)), p.est ? 2 : 0);
      lx = qx, ly = qy;
    }
  }
  for (int pass = 0; pass < 3; pass++)   // estimates underneath, heard aircraft above, the chosen one last
    for (int i = 0; i < MAXP; i++) {
      Plane &p = planes[i];
      if (!p.used || p.sx == -999) continue;
      if ((i == sel) != (pass == 2) || (i != sel && (p.est ? 0 : 1) != pass)) continue;
      float sx, sy;
      proj(p.x, p.y, sx, sy);
      uint16_t hue = p.east ? C_EAST : C_WEST;
      if (stale) hue = px::mix(C_SEA[0], hue, 0.5f);
      if (i == sel) ring(p.sx, p.sy, 13, C_TXT), ring(p.sx, p.sy, 14, C_TXT);
      else if (i == note_plane && sel < 0) ring(p.sx, p.sy, 11, C_DIM);
      if (p.est) draw_arrow(sx, sy, p.hx, p.hy, L - 0.8f, Wd - 0.8f, C_SEA[1], px::mix(C_SEA[0], hue, 0.8f));
      else draw_arrow(sx, sy, p.hx, p.hy, L, Wd, hue, C_SHADOW);
    }
  // callsigns: all that fit on the gateway maps; only the chosen ones on the whole ocean
  static Box taken[160];
  int nt = n_map_boxes;
  memcpy(taken, map_boxes, sizeof(Box) * nt);
  for (int i = 0; i < MAXP && nt < 110; i++)
    if (planes[i].used && planes[i].sx != -999) taken[nt++] = {planes[i].sx - 6, planes[i].sy - 6, 13, 13};
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < MAXP && nt < 158; i++) {
      Plane &p = planes[i];
      bool chosen = i == sel || (i == note_plane && sel < 0);
      if (!p.used || p.sx == -999 || chosen != (pass == 0) || (!chosen && (view == 0 || p.est))) continue;
      char b[20];
      snprintf(b, sizeof b, p.est ? "%s EST" : "%s", p.cs);
      int w = px::text_width(b, 1) + 6, h = 11;
      Box cand[4] = {{p.sx + 9, p.sy - 5, w, h}, {p.sx - 9 - w, p.sy - 5, w, h}, {p.sx - w / 2, p.sy - 19, w, h}, {p.sx - w / 2, p.sy + 9, w, h}};
      for (auto &bx : cand) {
        if (bx.x < 0 || bx.y < TOP || bx.x + bx.w > 480 || bx.y + bx.h > STRIP_Y - 15) continue;
        bool clash = false;
        for (int k = 0; k < nt && !clash; k++) clash = bx.hits(taken[k]) && !(taken[k].x == p.sx - 6 && taken[k].y == p.sy - 6);
        if (clash) continue;
        taken[nt++] = bx;
        darken(bx.x, bx.y, bx.w, bx.h);
        px::text(bx.x + 3, bx.y + 2, b, px::mix(p.east ? C_EAST : C_WEST, C_TXT, chosen ? 0.6f : 0.25f), 1);
        break;
      }
    }
}

// ---- top line -------------------------------------------------------------------------------------------------
inline void draw_top(uint32_t now) {
  px::rect(0, 0, 480, TOP, C_PANEL);
  px::hline(0, TOP - 1, 480, C_RULE);
  char b[40];
  int xr = 474, x = 8;
  if (epoch) {
    uint32_t t = now_s(), local = t + tz;
    snprintf(b, sizeof b, "%02d%02dZ", (int) (t / 3600 % 24), (int) (t / 60 % 60));
    txt_r(xr, 6, b, C_FAINT, 2), xr -= px::text_width(b, 2) + 12;
    int h = (local / 3600) % 24, m = (local / 60) % 60;
    snprintf(b, sizeof b, "%d:%02d", h % 12 == 0 ? 12 : h % 12, m);
    txt_r(xr, 6, b, C_DIM, 2), xr -= px::text_width(b, 2) + 12;
  }
  if (!rx_ms) {
    px::text(x, 6, "WAITING FOR PC", C_DIM, 2);
    return;
  }
  if (now - rx_ms > 300000 || !feed_ok) {
    px::text(x, 6, "NO DATA", C_RED, 2);
    return;
  }
  int e = 0, w = 0;
  for (int i = 0; i < MAXP; i++)
    if (planes[i].used && planes[i].ocean) (planes[i].east ? e : w)++;
  snprintf(b, sizeof b, "%d", e + w);
  px::text(x, 6, b, C_TXT, 2), x += px::text_width(b, 2) + 8;
  px::text(x, 6, "OVER OCEAN", C_DIM, 2), x += 10 * 12 + 14;
  snprintf(b, sizeof b, "%d>", e);
  if (x + px::text_width(b, 2) < xr) px::text(x, 6, b, C_EAST, 2), x += px::text_width(b, 2) + 12;
  snprintf(b, sizeof b, "<%d", w);
  if (x + px::text_width(b, 2) < xr) px::text(x, 6, b, C_WEST, 2);
}

// ---- bottom strip: one notable aircraft at a time ------------------------------------------------------------------
inline void draw_strip(uint32_t now) {
  px::rect(0, STRIP_Y, 480, 480 - STRIP_Y, C_PANEL);
  px::hline(0, STRIP_Y, 480, C_RULE);
  note_plane = -1;
  if (!n_notes) {
    if (rx_ms) px::text(10, STRIP_Y + 34, "NO AIRCRAFT HEARD", C_FAINT, 2);
    return;
  }
  int k = (now / 7000) % n_notes;
  const Note &q = notes[k];
  note_plane = find_plane(q.hex);
  px::text(10, STRIP_Y + 8, q.kind, C_FAINT, 1);
  for (int i = 0; i < n_notes; i++) px::rect(470 - (n_notes - i) * 9, STRIP_Y + 9, 5, 5, i == k ? C_DIM : C_RULE);
  uint16_t c = note_plane >= 0 ? px::mix(planes[note_plane].east ? C_EAST : C_WEST, C_TXT, 0.3f) : C_TXT;
  txt(10, STRIP_Y + 24, q.title, c, 3, 462);
  int w = txt(10, STRIP_Y + 60, q.right, C_TXT, 2, 462);
  if (w && 10 + w + 20 < 440) txt(10 + w + 20, STRIP_Y + 60, q.detail, C_DIM, 2, 470 - (10 + w + 20));
}

// ---- card -------------------------------------------------------------------------------------------------------
inline void draw_card(const Plane &p) {
  char b[64], c[32];
  uint16_t hue = p.east ? C_EAST : C_WEST;
  px::rect(0, CARD_Y, 480, 480 - CARD_Y, C_PANEL);
  px::hline(0, CARD_Y, 480, C_RULE);
  px::rect(0, CARD_Y + 1, 480, 3, hue);
  int rw = p.type[0] ? px::text_width(p.type, 2) + 14 : 0;
  txt(10, CARD_Y + 14, p.cs, C_TXT, 3, 220);
  if (rw) txt_r(470, CARD_Y + 20, p.type, C_DIM, 2);
  txt_r(470 - rw, CARD_Y + 20, p.east ? "EASTBOUND" : "WESTBOUND", hue, 2);
  int y = CARD_Y + 48;
  txt(10, y, p.airline[0] ? p.airline : "AIRLINE NOT KNOWN", p.airline[0] ? C_TXT : C_FAINT, 2, 460), y += 26;
  if (p.on[0] && p.dn[0]) {
    snprintf(b, sizeof b, "%s > %s", p.on, p.dn);
    snprintf(c, sizeof c, "%s-%s", p.oc, p.dc);
    int w = txt(10, y, b, C_TXT, 2, 360);
    if (10 + w + 12 + px::text_width(c, 1) < 470) txt_r(470, y + 4, c, C_FAINT, 1);
  } else txt(10, y, "ROUTE NOT KNOWN", C_FAINT, 2);
  y += 26;
  snprintf(b, sizeof b, "FL%03d   %d KT", (int) (p.alt / 100), p.gs);
  int w = txt(10, y, b, C_DIM, 2, 300);
  if (p.has_tail && abs(p.tail) >= 10) {
    snprintf(b, sizeof b, "%s %d KT", p.tail > 0 ? "TAILWIND" : "HEADWIND", abs(p.tail));
    txt_r(470, y, b, p.tail > 0 ? C_JET : C_DIM, 2);
  }
  y += 26;
  if (p.has_water && p.ocean) {
    span(p.water, c, sizeof c);
    snprintf(b, sizeof b, "OVER WATER %s", c);
    txt(10, y, b, C_DIM, 2, 460);
  } else txt(10, y, p.ocean ? "OVER WATER" : "OVER LAND", C_DIM, 2);
  y += 26;
  if (p.has_eta && p.place[0]) {
    span(p.eta, c, sizeof c);
    snprintf(b, sizeof b, "%s IN %s", p.place, c);
    txt(10, y, b, C_TXT, 2, 460);
  }
  y += 28;
  if (p.est) {
    span(p.unseen, c, sizeof c);
    snprintf(b, sizeof b, "ESTIMATED POSITION   LAST HEARD %s AGO", c);
    txt(10, y, b, px::hex(0xD9A441), 1, 460);
  } else txt(10, y, "POSITION HEARD BY A RECEIVER", C_FAINT, 1, 460);
}

// ---- tide: 24 hours of east and west traffic -------------------------------------------------------------------
inline void draw_tide() {
  px::rect(0, TOP, 480, 480 - TOP, C_SEA[0]);
  px::text(10, TOP + 12, "OVER THE OCEAN, LAST 24 HOURS", C_DIM, 2);
  const int X0 = 24, BW = 3, MID = 262, HALF = 150;
  int peak = 10, have = 0, pe = -1, pw = -1;
  for (int i = 0; i < NBIN; i++) {
    if (tide[i * 2] < 0) continue;
    have++;
    peak = std::max(peak, (int) std::max(tide[i * 2], tide[i * 2 + 1]));
    if (pe < 0 || tide[i * 2] > tide[pe * 2]) pe = i;
    if (pw < 0 || tide[i * 2 + 1] > tide[pw * 2 + 1]) pw = i;
  }
  for (int g = 1; g <= 2; g++) {   // faint rules at half and full scale
    px::hline(X0, MID - HALF * g / 2, NBIN * BW, C_RULE), px::hline(X0, MID + HALF * g / 2, NBIN * BW, C_RULE);
    char b[8];
    snprintf(b, sizeof b, "%d", peak * g / 2);
    txt_r(X0 - 3, MID - HALF * g / 2 - 3, b, C_FAINT, 1), txt_r(X0 - 3, MID + HALF * g / 2 - 3, b, C_FAINT, 1);
  }
  for (int i = 0; i < NBIN; i++) {
    if (tide[i * 2] < 0) continue;
    int e = tide[i * 2] * HALF / peak, w = tide[i * 2 + 1] * HALF / peak;
    px::rect(X0 + i * BW, MID - e, BW, e, C_EAST), px::rect(X0 + i * BW, MID + 1, BW, w, C_WEST);
  }
  px::hline(X0, MID, NBIN * BW, C_DIM);
  px::text(X0 + 4, MID - HALF - 14, "EASTBOUND", C_EAST, 1), px::text(X0 + 4, MID + HALF + 8, "WESTBOUND", C_WEST, 1);
  if (tide_end) {   // hour marks in Zulu, every three hours
    for (int i = 0; i < NBIN; i++) {
      uint32_t t = tide_end - (uint32_t) (NBIN - i) * 600;
      if (t % 10800 >= 600) continue;
      char b[8];
      snprintf(b, sizeof b, "%02dZ", (int) (t / 3600 % 24));
      px::vline(X0 + i * BW, MID + HALF + 20, 5, C_FAINT);
      if (X0 + i * BW + 20 < 476) px::text(X0 + i * BW - 8, MID + HALF + 28, b, C_FAINT, 1);
    }
    txt_r(X0 + NBIN * BW, MID + HALF + 42, "NOW", C_DIM, 1);
  }
  char b[64];
  if (!have) px::text(10, TOP + 40, rx_ms ? "NO HISTORY YET" : "WAITING FOR PC", C_FAINT, 2);
  else if (have < NBIN - 6) {
    snprintf(b, sizeof b, "HISTORY %d H %02d M OF 24 H", have / 6, have % 6 * 10);
    px::text(10, TOP + 40, b, C_FAINT, 2);
  } else if (pe >= 0 && pw >= 0) {
    uint32_t te = tide_end - (uint32_t) (NBIN - pe) * 600, tw = tide_end - (uint32_t) (NBIN - pw) * 600;
    snprintf(b, sizeof b, "PEAKS  EAST %02d%02dZ  WEST %02d%02dZ", (int) (te / 3600 % 24), (int) (te / 60 % 60), (int) (tw / 3600 % 24), (int) (tw / 60 % 60));
    px::text(10, TOP + 40, b, C_FAINT, 2);
  }
}

// ---- touch ----------------------------------------------------------------------------------------------------
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    view = (view + (e == px::SWIPE_LEFT ? 1 : 3)) % 4;
    sel = -1, bg_dirty = true;
    return;
  }
  if (e != px::TAP) return;
  int x = px::event_x, y = px::event_y;
  if (sel >= 0 && y >= CARD_Y) {
    sel = -1;
    return;
  }
  sel = -1;
  if (view == 3) return;
  if (y >= STRIP_Y) {
    sel = note_plane;
    return;
  }
  int best = 26 * 26;
  for (int i = 0; i < MAXP; i++) {
    if (!planes[i].used || planes[i].sx == -999) continue;
    int d = (planes[i].sx - x) * (planes[i].sx - x) + (planes[i].sy - y) * (planes[i].sy - y);
    if (d < best) best = d, sel = i;
  }
}

// ---- entry points -----------------------------------------------------------------------------------------------
// Nothing big is allocated at boot: the first frames take the PSRAM blocks, and a failed attempt is tried again.
inline void init() { want_start = true; }
template <typename T> inline bool take(T *&p, size_t n) {
  if (!p) {
    p = (T *) heap_caps_malloc(n * sizeof(T), MALLOC_CAP_SPIRAM);
    if (p) memset(p, 0, n * sizeof(T));
  }
  return p != nullptr;
}
inline bool start() {
  bool ok = take(planes, MAXP);
  ok = take(notes, MAXN) && ok, ok = take(notes_in, MAXN) && ok, ok = take(tracks, MAXK) && ok, ok = take(tracks_in, MAXK) && ok;
  ok = take(wspd, WLAT * WLON) && ok, ok = take(wdir, WLAT * WLON) && ok, ok = take(tide, NBIN * 2) && ok, ok = take(bg, 480 * 480) && ok;
  if (!ok) return false;
  for (int i = 0; i < NBIN * 2; i++) tide[i] = -1;
  C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x9AAABB), C_FAINT = px::hex(0x5C6E84), C_PANEL = px::hex(0x0D1722);
  C_RULE = px::hex(0x233649), C_SHADOW = px::hex(0x02050A), C_EAST = px::hex(0xFFC24D), C_WEST = px::hex(0x58C8FF);
  C_JET = px::hex(0xA58CFF), C_GRID = px::hex(0x1A2C40), C_RED = px::hex(0xFF5A4E);
  for (int i = 0; i < 16; i++) {
    float k = i / 15.0f;
    C_SEA[i] = px::mix(px::hex(0x060D18), px::hex(0x2A2468), k * 0.85f);     // the jet stream tints sea and land violet
    C_LAND[i] = px::mix(px::hex(0x1A2632), px::hex(0x383070), k * 0.7f);
    C_COAST[i] = px::mix(px::hex(0x446079), px::hex(0x5A5596), k * 0.6f);
  }
  return true;
}

inline void frame() {
  if (!ready) {
    if (!want_start || !px::buf || esphome::millis() < 1500) return;
    ready = start();
    if (!ready) {
      px::fill(0x0000);
      px::text_center(240, 100, "ATLANTIC CROSSING", px::hex(0x9AAABB), 2);
      px::present();
      return;
    }
  }
  uint32_t now = esphome::millis();
  handle_touch();
  if (rx_ms && now - rx_ms > 1200000) {  // the PC has been gone twenty minutes: nothing shown is true any more
    for (int i = 0; i < MAXP; i++) planes[i].used = 0;
    n_notes = 0, sel = -1;
  }
  if (view == 3) draw_tide();
  else {
    if (bg_dirty) build_bg();
    memcpy(px::buf + TOP * 480, bg + TOP * 480, MAP_H * 480 * 2);
    draw_planes(now);
  }
  draw_top(now);
  if (sel >= 0 && planes[sel].used) draw_card(planes[sel]);
  else if (view < 3) draw_strip(now);
  px::present();
}

}  // namespace atlantic
