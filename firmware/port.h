// Container Port: a big container port from above, drawn from real AIS. The quays, basins and terminal areas
// are OpenStreetMap's; every ship is a real one, drawn to scale from its AIS length and beam (never narrower
// than 4 pixels) with container stacks coloured by a hash of its name. A ship that is alongside (stopped in the
// terminal chart, not "at anchor") gets gantry cranes on its quay side that work for as long as it stays:
// trolleys run out over the ship and back, boxes hang under them, trucks shuttle on the apron and the yard
// stacks behind fill a little. Tankers get a tanker's deck and no cranes. Ships waiting offshore are drawn in
// the anchorage inset with their count; arrivals and departures move under way with the real tugs around them.
// Day and night follow the real sun at the port; at night the terminals are floodlit.
// Top line: port, ships alongside / at anchor / under way, local time. Strip: latest arrival and departure,
// the biggest ship in port with a TEU estimate from its length (EST), the longest wait at anchor.
// Touch: tap a ship for its card (tap again to close); swipe sideways for the next port; swipe up for berth
// occupancy over 48 hours and the list of ships in port; swipe down to go back.
// Full 480x480 through pixels.h (no LVGL). Data from companion/sensecap/port.py through set_port:
//   clock unix | pt port alongside anchored under_way utc_offset
//   arr name unix | dep name unix | big name length teu | wait name since_unix | h port <96 chars>
//   b s port | s mmsi lat_e5 lon_e5 heading sog kind length beam state since arrived name flag dest | e s
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include "seakit.h"

#include "port_map.h"

namespace port {

static_assert(px::W == 480 && px::SCALE == 1, "port.h must be included before pixels.h");

using sea::DEG;
using sea::MAP_H;
using sea::MAP_Y;
using sea::STRIP_Y;

static const int NPORT = sizeof(PORTS) / sizeof(PORTS[0]), NTERM = sizeof(TERMINALS) / sizeof(TERMINALS[0]);
static const int MAXS = 120, CARD_Y = 262, INSET_W = 162, INSET_H = 84;
static const uint32_t BOXES[8] = {0x2F74B5, 0xB5482F, 0x2F9460, 0xDB8A2C, 0xC9CED4, 0x7E302B, 0x244A80, 0xD9BC3A};

struct Ship {
  uint32_t mmsi, since, arrived, fix_ms, upd_ms;
  char name[21], flag[15], dest[21], kind, state;
  uint8_t used;
  int16_t len, beam, gen, sx, sy;
  float lat, lon, hdg, sog, ox, oy;
};

inline Ship *ships = nullptr;
inline uint16_t *bg = nullptr;
inline uint8_t *mask = nullptr;  // bit 0 land, bit 1 terminal
inline int place = 0, view = 0;  // port on screen; 0 chart, 1 berth chart and list
inline int data_place = -1, in_place = -1, bg_key = -1, build_y = -1, sel = -1;
inline int16_t gen = 0;
inline bool ready = false, want_start = false, pc_seen = false;
inline uint32_t rx_ms = 0, sel_ms = 0;
inline int n_along = 0, n_anchor = 0, n_way = 0, tz_off = 0, big_len = 0, big_teu = 0, hist_place = -1;
inline char arr_name[21], dep_name[21], big_name[21], wait_name[21], hist[97];
inline uint32_t arr_at = 0, dep_at = 0, wait_since = 0;
inline float dl = 0, yard_level = 0.6f;
inline uint16_t C_PANEL, C_RULE, C_TXT, C_DIM, C_FAINT, C_WATER, C_LAND, C_APRON, C_QUAY, C_ROAD, C_NAME, C_SHADOW, C_AMBER,
    C_CRANE;

inline float mpp() { return 1852.0f / PORTS[place].ppn; }
inline void proj(float lat, float lon, float &x, float &y) {
  const Port &s = PORTS[place];
  x = 240 + (lon - s.lon) * 60 * cosf(s.lat * DEG) * s.ppn;
  y = MAP_Y + MAP_H / 2 - (lat - s.lat) * 60 * s.ppn;
}
inline bool on_map(float x, float y, float pad = 0) { return x >= -pad && x < 480 + pad && y >= MAP_Y - pad && y < STRIP_Y + pad; }
inline bool land_at(int x, int y) {
  y -= MAP_Y;
  return x >= 0 && x < 480 && y >= 0 && y < MAP_H && (mask[y * 480 + x] & 1);
}
inline uint16_t lit(uint32_t rgb, float night_k = 0.42f) {  // a painted surface: by day, or under the floodlights
  uint16_t c = px::hex(rgb);
  return px::mix(px::mix(0, c, night_k), c, dl);
}

// ---- background: water, quays, apron, yard stacks ----------------------------------------------------------
inline void colours() {
  C_PANEL = px::hex(0x070B11), C_RULE = px::hex(0x1C2A38), C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x9AAABB);
  C_FAINT = px::hex(0x5C6E84), C_AMBER = px::hex(0xFFB547), C_SHADOW = px::hex(0x02050A);
  C_WATER = px::mix(px::hex(0x040A12), px::hex(0x1C4A5E), dl);
  C_LAND = px::mix(px::hex(0x12171B), px::hex(0x46523F), dl);
  C_APRON = px::mix(px::hex(0x4B4337), px::hex(0x8E9197), dl);
  C_ROAD = px::mix(px::hex(0x3A342B), px::hex(0x74777D), dl);
  C_QUAY = px::mix(px::hex(0xA2977F), px::hex(0xDCDCD4), dl);
  C_NAME = px::mix(px::hex(0xD5DBE2), px::hex(0xF6F8FA), dl);
  C_CRANE = px::mix(px::hex(0xB9C2CF), px::hex(0xF2F5F8), dl);
}

inline void build_rows(int y0, int y1) {
  float a = PORTS[place].yard_deg * DEG, ca = cosf(a), sa = sinf(a);
  int lvl = (int) (yard_level * 255);
  for (int y = y0; y < y1; y++) {
    const uint8_t *m = mask + y * 480;
    uint16_t *row = bg + (MAP_Y + y) * 480;
    for (int x = 0; x < 480; x++) {
      if (!(m[x] & 1)) {
        row[x] = C_WATER;
        continue;
      }
      bool edge = (x > 0 && !(m[x - 1] & 1)) || (x < 479 && !(m[x + 1] & 1)) || (y > 0 && !(m[x - 480] & 1)) ||
                  (y < MAP_H - 1 && !(m[x + 480] & 1));
      if (edge) {
        row[x] = (m[x] & 2) ? C_QUAY : px::mix(C_LAND, C_QUAY, 0.35f);
        continue;
      }
      if (!(m[x] & 2)) {
        row[x] = C_LAND;
        continue;
      }
      // the yard starts a few pixels back from the quay, leaving the apron clear for the cranes
      bool yard = x >= 7 && x < 473 && y >= 7 && y < MAP_H - 7 && (m[x - 7] & m[x + 7] & m[x - 7 * 480] & m[x + 7 * 480] & 1) &&
                  (m[x - 5 - 5 * 480] & m[x + 5 - 5 * 480] & m[x - 5 + 5 * 480] & m[x + 5 + 5 * 480] & 1);
      uint16_t c = C_APRON;
      if (yard) {
        float u = x * ca + y * sa, v = -x * sa + y * ca;
        int cu = (int) floorf(u / 8), cv = (int) floorf(v / 4);
        float fu = u - cu * 8, fv = v - cv * 4;
        uint32_t h = sea::hash32((uint32_t) (cu * 7919 + cv * 104729 + place * 31));
        bool lane = (cv % 7 + 7) % 7 == 0 || (cu % 9 + 9) % 9 == 0;
        if (lane) c = C_ROAD;
        else if (fu < 6.6f && fv < 2.8f && (int) (h & 255) < lvl) {
          float tier = 0.72f + 0.09f * ((h >> 12) & 3);
          c = px::mix(0, lit(BOXES[(h >> 8) & 7], 0.58f), tier);
        }
      }
      row[x] = c;
    }
  }
}

inline void finish_bg() {
  const Port &s = PORTS[place];
  uint16_t *save = px::buf;
  px::buf = bg;
  for (int i = 0; i < s.nquay;) {  // piers and quay walls as OpenStreetMap draws them
    int n = s.quay[i];
    const int16_t *p = s.quay + i + 1;
    for (int k = 0; k + 1 < n; k++)
      if (on_map(p[k * 2], p[k * 2 + 1] + MAP_Y, 40) || on_map(p[k * 2 + 2], p[k * 2 + 3] + MAP_Y, 40))
        px::line(p[k * 2], p[k * 2 + 1] + MAP_Y, p[k * 2 + 2], p[k * 2 + 3] + MAP_Y, C_QUAY);
    i += 1 + n * 2;
  }
  if (dl < 0.6f) {  // floodlight masts over the terminals
    float k = (1 - dl / 0.6f) * 0.3f;
    for (int y = 14; y < MAP_H; y += 30)
      for (int x = 14 + (y / 30 % 2) * 15; x < 480; x += 30)
        if (mask[y * 480 + x] & 2) {
          sea::glow(x, MAP_Y + y, 13, 255, 196, 120, k);
          px::put(x, MAP_Y + y, px::hex(0xFFE9C0));
        }
  }
  for (int i = 0; i < NTERM; i++) {
    if (TERMINALS[i].port != place) continue;
    float x, y;
    proj(TERMINALS[i].lat, TERMINALS[i].lon, x, y);
    int w = sea::tw(TERMINALS[i].name, 2);
    int lx = (int) sea::clampf(x - w / 2, 4, 476 - w), ly = (int) sea::clampf(y - 7, MAP_Y + 4, STRIP_Y - 20);
    sea::darken(lx - 3, ly - 3, w + 6, 20);
    px::text(lx, ly, TERMINALS[i].name, C_NAME, 2);
  }
  // scale bar: 500 m
  int w = (int) (500 / mpp());
  int x1 = 470 - sea::tw("500 M", 2) - 6;
  bool left = s.inset_x > 200 && s.inset_y > 200;  // keep clear of the anchorage inset
  if (left) x1 = 12 + w;
  px::rect(x1 - w, STRIP_Y - 10, w, 2, C_NAME), px::rect(x1 - w, STRIP_Y - 14, 1, 6, C_NAME), px::rect(x1, STRIP_Y - 14, 1, 6, C_NAME);
  sea::txt_sh(x1 + 6, STRIP_Y - 17, "500 M", C_NAME, C_SHADOW, 2);
  px::rect(0, 0, 480, MAP_Y, C_PANEL), px::rect(0, STRIP_Y, 480, 480 - STRIP_Y, C_PANEL);
  px::hline(0, MAP_Y - 1, 480, C_RULE), px::hline(0, STRIP_Y, 480, C_RULE);
  px::buf = save;
}

// ---- ships -----------------------------------------------------------------------------------------------------
// A hull seen from above, centred on (cx, cy), heading (hx, hy), L by B pixels.
inline void hull(float cx, float cy, float hx, float hy, float L, float B, const Ship &p) {
  float hl = L / 2, hb = B / 2, nx = -hy, ny = hx;
  uint32_t seed = sea::hash_str(p.name) ^ p.mmsi;
  static const uint32_t HULLS[5] = {0x1B2A44, 0x16181C, 0x6E1F1C, 0x1F4A3A, 0x2A4E78};
  uint16_t hc = lit(HULLS[seed % 5], 0.55f), house = lit(0xF2F4F6, 0.7f);
  int r = (int) (hl + 2);
  int x0 = std::max(0, (int) (cx - r)), x1 = std::min(479, (int) (cx + r)), y0 = std::max(MAP_Y, (int) (cy - r)),
      y1 = std::min(STRIP_Y - 1, (int) (cy + r));
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float dx = x + 0.5f - cx, dy = y + 0.5f - cy, u = dx * hx + dy * hy, v = dx * nx + dy * ny;
      if (u < -hl || u > hl) continue;
      float lim = hb;
      if (u > hl - 2 * hb) lim = hb * (hl - u) / (2 * hb) + 0.35f;  // the bow comes to a point
      if (fabsf(v) > lim) continue;
      uint16_t c = hc;
      bool deck = fabsf(v) < lim - 0.75f && u > -hl + 1 && u < hl - 2.2f * hb;
      if (deck) {
        float fu = u + hl;
        if (p.kind == 'C') {
          float hs = L * 0.26f;  // the accommodation block, about a quarter of the way from the stern
          if (fu > hs && fu < hs + 2.4f) c = house;
          else {
            int bay = (int) (fu / 2.0f), rowi = (int) floorf(v * 0.8f + 8);
            c = lit(BOXES[sea::hash32(seed + bay * 31 + rowi * 7) & 7], 0.5f);
          }
        } else if (p.kind == 'T') {
          c = fu < 3.2f ? house : fabsf(v) < 0.6f ? lit(0xD6C7A8, 0.5f) : lit(0x9A4634, 0.5f);
        } else if (p.kind == 'P') {
          c = fabsf(v) < 0.7f ? lit(0x3D6FB0, 0.6f) : house;
        } else {
          c = fu < 3.0f ? house : lit(0x8C959D, 0.5f);
        }
      }
      px::buf[y * 480 + x] = c;
    }
  if (dl < 0.5f && L > 9) {  // deck lights
    float fu = (p.kind == 'C' ? L * 0.26f + 1 : 1.8f) - hl;
    px::add_light((int) (cx + hx * fu), (int) (cy + hy * fu), 150, 130, 80);
  }
}

inline void now_pos(const Ship &p, uint32_t now, float &x, float &y) {
  float dt = sea::clampf((int32_t) (now - p.fix_ms) / 1000.0f, 0, 240);
  float d = p.sog > 0.5f && p.state != 'A' && p.state != 'N' ? p.sog * dt / 3600.0f / 60.0f : 0;
  proj(p.lat + cosf(p.hdg * DEG) * d, p.lon + sinf(p.hdg * DEG) * d / cosf(p.lat * DEG), x, y);
  float g = expf(-(float) (now - p.upd_ms) / 1500.0f);
  x += p.ox * g, y += p.oy * g;
}

// The gantry cranes over a ship alongside, the boxes they carry and the trucks on the apron below them.
inline void work_ship(const Ship &p, float cx, float cy, float hx, float hy, float L, float B, uint32_t now) {
  float nx = -hy, ny = hx, hb = B / 2;
  int side = 0;
  for (int d = 2; d <= 9 && !side; d++) {
    if (land_at((int) (cx + nx * (hb + d)), (int) (cy + ny * (hb + d)))) side = 1;
    else if (land_at((int) (cx - nx * (hb + d)), (int) (cy - ny * (hb + d)))) side = -1;
  }
  if (!side) return;
  uint32_t seed = sea::hash32(p.mmsi);
  int n = std::max(2, std::min(6, p.len / 80));
  for (int k = 0; k < n; k++) {
    float u = L * (-0.14f + 0.56f * k / (n - 1));
    float bx = cx + hx * u + nx * side * (hb + 6), by = cy + hy * u + ny * side * (hb + 6);  // landward legs
    float tx = cx + hx * u - nx * side * (hb + 1.5f), ty = cy + hy * u - ny * side * (hb + 1.5f);  // boom tip
    uint32_t h = sea::hash32(seed + k * 977);
    px::line((int) bx, (int) by, (int) tx, (int) ty, C_CRANE);
    px::rect((int) bx - 1, (int) by - 1, 2, 2, px::mix(C_CRANE, 0, 0.35f));
    float qx = cx + hx * u + nx * side * (hb + 2.5f), qy = cy + hy * u + ny * side * (hb + 2.5f);  // seaward legs
    px::put((int) qx, (int) qy, px::mix(C_CRANE, 0, 0.35f));
    uint32_t per = 36000 + h % 26000, slot = (now + h) / 300000;
    bool idle = sea::hash32(slot * 31 + h) % 5 == 0;  // now and then a crane waits for its next box
    float ph = idle ? 0.95f : ((now + h % per) % per) / (float) per, s;
    bool load = (h >> 8) & 1, has_box;
    // trolley: out over the ship, a pause to hoist, back to the quay, a pause to set down
    if (ph < 0.35f) s = sea::smooth(ph / 0.35f), has_box = load;
    else if (ph < 0.5f) s = 1, has_box = load ? ph < 0.42f : ph > 0.42f;
    else if (ph < 0.85f) s = 1 - sea::smooth((ph - 0.5f) / 0.35f), has_box = !load;
    else s = 0, has_box = load ? ph > 0.93f : ph < 0.93f;
    float ax = bx + (qx - bx) * 0.5f, ay = by + (qy - by) * 0.5f;  // set-down point on the apron
    float sx = ax + (cx + hx * u - ax) * s, sy = ay + (cy + hy * u - ay) * s;
    if (has_box && !idle) px::rect((int) sx - 1, (int) sy - 1, 2, 2, lit(BOXES[(h + (now + h % per) / per) & 7], 0.7f));
    px::put((int) sx, (int) sy, 0xFFFF);
    if (dl < 0.5f) px::add_light((int) tx, (int) ty, 120, 100, 60), px::add_light((int) bx, (int) by, 120, 100, 60);
  }
  for (int k = 0; k < 3; k++) {  // trucks and straddle carriers running under the cranes
    uint32_t h = sea::hash32(seed + 5000 + k);
    uint32_t per = 22000 + h % 16000;
    float ph = ((now + h % per) % per) / (float) per, tri = ph < 0.5f ? ph * 2 : 2 - ph * 2;
    float u = L * (-0.42f + 0.84f * tri), off = hb + 4.2f + (k & 1);
    int x = (int) (cx + hx * u + nx * side * off), y = (int) (cy + hy * u + ny * side * off);
    if (land_at(x, y)) px::put(x, y, dl > 0.5f ? px::hex(0xF2C230) : px::hex(0xFFF3C8));
  }
}

inline void draw_inset(uint32_t now) {
  const Port &s = PORTS[place];
  int x0 = s.inset_x, y0 = MAP_Y + s.inset_y;
  for (int j = y0; j < y0 + INSET_H; j++)
    for (int i = x0; i < x0 + INSET_W; i++) px::buf[j * 480 + i] = px::mix(px::buf[j * 480 + i], px::mix(C_PANEL, C_WATER, 0.5f), 0.86f);
  px::hline(x0, y0, INSET_W, C_RULE), px::hline(x0, y0 + INSET_H - 1, INSET_W, C_RULE);
  px::vline(x0, y0, INSET_H, C_RULE), px::vline(x0 + INSET_W - 1, y0, INSET_H, C_RULE);
  char b[24];
  int n = 0, shown = 0;
  for (int i = 0; i < MAXS; i++)
    if (ships[i].used && ships[i].state == 'N') n++;
  if (pc_seen && data_place == place) snprintf(b, sizeof b, "%d AT ANCHOR", n);
  else snprintf(b, sizeof b, "ANCHORAGE");
  sea::txt(x0 + 8, y0 + 6, b, C_TXT, 2, INSET_W - 12);
  // longest wait first
  static uint8_t picked[MAXS];
  memset(picked, 0, MAXS);
  for (int i = 0; i < MAXS; i++)
    if (ships[i].state == 'N') ships[i].sx = -1000;
  for (int slot = 0; slot < 10; slot++) {
    int best = -1;
    for (int i = 0; i < MAXS; i++) {
      const Ship &q = ships[i];
      if (!q.used || q.state != 'N' || picked[i]) continue;
      if (best < 0 || (q.since ? q.since : 0xFFFFFFFFu) < (ships[best].since ? ships[best].since : 0xFFFFFFFFu)) best = i;
    }
    if (best < 0) break;
    picked[best] = 1;
    Ship &p = ships[best];
    float L = sea::clampf(p.len / 400.0f * 24, 9, 24);
    int cx = x0 + 20 + (slot % 5) * 30, cy = y0 + 38 + (slot / 5) * 24;
    float sw = sinf(now / 9000.0f + slot) * 0.12f;  // riding to the anchor
    hull(cx, cy, cosf(sw), sinf(sw), L, 4.4f, p);
    p.sx = cx, p.sy = cy;
    if (best == sel) sea::ring(cx, cy, 13, 0xFFFF);
    shown++;
  }
  if (n > shown) {
    snprintf(b, sizeof b, "+%d", n - shown);
    sea::txt_r(x0 + INSET_W - 6, y0 + INSET_H - 12, b, C_DIM, 1);
  }
}

inline void draw_ships(uint32_t now) {
  float k = 1.0f / mpp();
  for (int pass = 0; pass < 3; pass++)  // small craft, then ships alongside, then ships under way
    for (int i = 0; i < MAXS; i++) {
      Ship &p = ships[i];
      if (!p.used || p.state == 'N') continue;
      if (pass != (p.state == 'M' ? 0 : p.state == 'A' ? 1 : 2)) continue;
      float x, y, hx = sinf(p.hdg * DEG), hy = -cosf(p.hdg * DEG);
      now_pos(p, now, x, y);
      p.sx = (int16_t) x, p.sy = (int16_t) y;
      if (!on_map(x, y, 30)) continue;
      float L = std::max(5.0f, p.len * k), B = std::max(p.state == 'M' ? 2.4f : 4.0f, p.beam * k);
      if (p.state == 'M') {
        if (p.kind == 'G') L = std::max(L, 7.0f), B = 3.2f;
        else if (L < 6) {
          px::rect((int) x - 1, (int) y - 1, 2, 2, lit(0xC8D0D8, 0.6f));
          continue;
        }
      }
      if (p.sog > 1.0f && p.state != 'A') {  // wake
        int n = (int) sea::clampf(p.sog * 1.6f, 3, 22);
        for (int j = 1; j <= n; j++) {
          int wx = (int) (x - hx * (L / 2 + j)), wy = (int) (y - hy * (L / 2 + j));
          if (wy >= MAP_Y && wy < STRIP_Y && wx >= 0 && wx < 480 && !land_at(wx, wy))
            px::buf[wy * 480 + wx] = px::mix(px::buf[wy * 480 + wx], px::hex(0xDCEBF2), 0.42f * (1 - (float) j / n));
        }
      }
      if (p.state == 'M' && p.kind == 'G') {
        sea::tri(x + hx * L / 2, y + hy * L / 2, x - hx * L / 2 - hy * B / 2, y - hy * L / 2 + hx * B / 2, x - hx * L / 2 + hy * B / 2,
                 y - hy * L / 2 - hx * B / 2, lit(0xFF9640, 0.7f));
      } else {
        hull(x, y, hx, hy, L, B, p);
      }
      if (p.state == 'A' && p.kind == 'C') work_ship(p, x, y, hx, hy, L, B, now);
      if (i == sel) sea::ring((int) x, (int) y, (int) (L / 2 + 6), 0xFFFF);
    }
}

// ---- top line, strip, card ---------------------------------------------------------------------------------------
inline void when(uint32_t unix, char *b, size_t n) {  // local time, or how long ago when it was not today
  uint32_t now = sea::now_s();
  if (!unix) snprintf(b, n, "-");
  else if (now > unix && now - unix > 20 * 3600) snprintf(b, n, "%d D AGO", (int) ((now - unix + 43200) / 86400));
  else sea::hhmm(unix, tz_off, b, n);
}
inline void lasted(uint32_t since, char *b, size_t n) {
  uint32_t now = sea::now_s();
  int m = since && now > since ? (int) ((now - since) / 60) : 0;
  if (!since) snprintf(b, n, "-");
  else if (m < 120) snprintf(b, n, "%d MIN", m);
  else if (m < 72 * 60) snprintf(b, n, "%d H", m / 60);
  else snprintf(b, n, "%d DAYS", m / 1440);
}

inline void draw_top() {
  char b[24];
  int x = sea::txt(8, 6, PORTS[place].name, C_TXT, 2, 160) + 22;
  bool have = pc_seen && data_place == place;
  if (have) {
    static const char *L[3] = {"ALONGSIDE", "AT ANCHOR", "UNDER WAY"};
    int v[3] = {n_along, n_anchor, n_way};
    for (int i = 0; i < 3; i++) {
      snprintf(b, sizeof b, "%d", v[i]);
      x += sea::txt(x, 6, b, C_TXT, 2) + 4;
      x += sea::txt(x, 12, L[i], C_DIM, 1) + 10;
    }
  }
  sea::hhmm(have ? sea::now_s() : 0, tz_off, b, sizeof b);
  sea::txt_r(472, 6, b, C_TXT, 2);
}

inline void draw_strip() {
  char b[48];
  if (!pc_seen) {
    sea::txt_c(240, 424, "WAITING FOR PC", C_FAINT, 3);
    return;
  }
  if (data_place != place) return;
  static const char *L[4] = {"ARRIVED", "SAILED", "BIGGEST", "WAITING"};
  for (int i = 0; i < 4; i++) sea::txt(12, 391 + i * 22, L[i], C_FAINT, 2);
  auto row = [&](int i, const char *name, const char *right) {
    int w = sea::tw(right, 2);
    sea::txt(108, 391 + i * 22, *name ? name : "-", C_TXT, 2, 468 - 108 - w - 12);
    sea::txt_r(468, 391 + i * 22, right, C_DIM, 2);
  };
  when(arr_at, b, sizeof b);
  row(0, arr_name, arr_at ? b : "");
  when(dep_at, b, sizeof b);
  row(1, dep_name, dep_at ? b : "");
  if (big_teu) snprintf(b, sizeof b, "%d M  EST %d TEU", big_len, big_teu);
  else snprintf(b, sizeof b, big_len ? "%d M" : "", big_len);
  row(2, big_name, b);
  lasted(wait_since, b, sizeof b);
  row(3, wait_name, wait_since ? b : "");
}

inline const char *kind_word(char k) {
  return k == 'C' ? "CARGO" : k == 'T' ? "TANKER" : k == 'P' ? "PASSENGER" : k == 'G' ? "TUG" : k == 'H' ? "FISHING" : k == 'N' ? "NAVAL" : "VESSEL";
}

inline void draw_card(const Ship &p) {
  uint16_t c = px::hex(BOXES[(sea::hash_str(p.name) ^ p.mmsi) & 7]);
  char b[64], t[16];
  px::rect(0, CARD_Y, 480, 480 - CARD_Y, C_PANEL);
  px::rect(0, CARD_Y, 480, 4, c);
  sea::txt(14, CARD_Y + 14, p.name, C_TXT, sea::tw(p.name, 4) <= 452 ? 4 : 3, 452);
  snprintf(b, sizeof b, "%s  %s", kind_word(p.kind), p.flag);
  sea::txt(14, CARD_Y + 52, b, C_DIM, 2, 452);
  if (p.len && p.beam) snprintf(b, sizeof b, "LENGTH %d M   BEAM %d M", p.len, p.beam);
  else if (p.len) snprintf(b, sizeof b, "LENGTH %d M", p.len);
  else snprintf(b, sizeof b, "LENGTH -");
  sea::txt(14, CARD_Y + 76, b, C_DIM, 2, 452);
  lasted(p.since, t, sizeof t);
  if (p.state == 'A') snprintf(b, sizeof b, "ALONGSIDE %s", p.since ? t : "");
  else if (p.state == 'N') snprintf(b, sizeof b, "AT ANCHOR %s", p.since ? t : "");
  else snprintf(b, sizeof b, "UNDER WAY %.1f KN", p.sog);
  sea::txt(14, CARD_Y + 104, b, C_TXT, 3, 452);
  sea::txt(14, CARD_Y + 142, "ARRIVED", C_FAINT, 2);
  when(p.arrived, t, sizeof t);
  sea::txt(110, CARD_Y + 142, p.arrived ? t : "BEFORE WATCH BEGAN", C_TXT, 2, 356);
  sea::txt(14, CARD_Y + 166, "TO", C_FAINT, 2);
  sea::txt(110, CARD_Y + 166, *p.dest ? p.dest : "-", C_TXT, 2, 356);
  int teu = p.kind == 'C' && p.len >= 90 ? (int) (0.00032f * p.len * p.len * p.len / 100 + 0.5f) * 100 : 0;
  if (teu) {
    sea::txt(14, CARD_Y + 190, "EST", C_FAINT, 2);
    snprintf(b, sizeof b, "%d TEU", teu);
    sea::txt(110, CARD_Y + 190, b, C_TXT, 2);
  }
}

// ---- berth occupancy and the ships in port ------------------------------------------------------------------------
inline void draw_berths() {
  char b[48], t[16];
  px::rect(0, MAP_Y, 480, 480 - MAP_Y, C_PANEL);
  sea::txt(12, 36, "SHIPS ALONGSIDE", C_TXT, 2);
  sea::txt_r(468, 36, "48 H", C_DIM, 2);
  bool have = pc_seen && hist_place == place;
  int top = 4;
  for (int i = 0; i < 96 && have; i++)
    if (hist[i] != '-') top = std::max(top, hist[i] <= '9' ? hist[i] - '0' : hist[i] - 'a' + 10);
  int base = 150;
  px::hline(24, base, 432, C_RULE);
  for (int i = 0; i < 96; i++) {
    int x = 36 + i * 4 + (i >= 48 ? 24 : 0) - 12;
    if (!have || hist[i] == '-' || !hist[i]) {
      if (i % 2 == 0) px::put(x + 1, base - 2, C_FAINT);  // not heard
      continue;
    }
    int v = hist[i] <= '9' ? hist[i] - '0' : hist[i] - 'a' + 10, h = v * 84 / top;
    px::rect(x, base - h, 3, h, px::hex(0x58C2FF));
  }
  snprintf(b, sizeof b, "%d", top);
  sea::txt(4, base - 88, b, C_FAINT, 1);
  sea::txt(24, base + 6, "48 H AGO", C_FAINT, 1), sea::txt_c(252, base + 6, "24 H", C_FAINT, 1), sea::txt_r(456, base + 6, "NOW", C_FAINT, 1);
  px::hline(12, 176, 456, C_RULE);
  if (!pc_seen) {
    sea::txt_c(240, 300, "WAITING FOR PC", C_FAINT, 3);
    return;
  }
  int r = 0;
  for (int st = 0; st < 3 && r < 11; st++)
    for (int i = 0; i < MAXS && r < 11; i++) {
      const Ship &p = ships[i];
      if (!p.used || p.state != "AUN"[st]) continue;
      int y = 186 + r * 26;
      px::rect(12, y + 1, 4, 13, st == 0 ? px::hex(0x58C2FF) : st == 1 ? px::hex(0x7CF0B0) : C_AMBER);
      lasted(p.since, t, sizeof t);
      if (st == 1) snprintf(b, sizeof b, "%.0f KN", p.sog);
      else snprintf(b, sizeof b, "%s %s", st == 0 ? "ALONGSIDE" : "ANCHOR", p.since ? t : "");
      int w = sea::tw(b, 2);
      sea::txt_r(468, y, b, C_DIM, 2);
      snprintf(t, sizeof t, "%d M", p.len);
      sea::txt_r(468 - 190, y, p.len ? t : "", C_DIM, 2);
      sea::txt(24, y, p.name, C_TXT, 2, 468 - 190 - 72 - 24);
      (void) w;
      r++;
    }
  if (!r) sea::txt_c(240, 300, data_place == place ? "NO SHIPS HEARD" : "", C_FAINT, 2);
}

// ---- data from the PC ---------------------------------------------------------------------------------------------
inline void take_ship(std::string *f, int n) {
  if (n < 15 || in_place != place) return;  // rows for a chart no longer on screen are dropped
  uint32_t mmsi = strtoul(f[1].c_str(), nullptr, 10), now = esphome::millis();
  int at = -1, free_ = -1;
  for (int i = 0; i < MAXS; i++) {
    if (ships[i].used && ships[i].mmsi == mmsi) at = i;
    if (!ships[i].used && free_ < 0) free_ = i;
  }
  bool had = at >= 0;
  if (!had) at = free_;
  if (at < 0) return;
  Ship &p = ships[at];
  float ox = 0, oy = 0;
  if (had) now_pos(p, now, ox, oy);
  else memset(&p, 0, sizeof p);
  float lat = atoi(f[2].c_str()) * 1e-5f, lon = atoi(f[3].c_str()) * 1e-5f;
  bool fresh = !had || lat != p.lat || lon != p.lon;
  p.used = 1, p.mmsi = mmsi, p.gen = gen;
  p.hdg = strtof(f[4].c_str(), nullptr), p.sog = strtof(f[5].c_str(), nullptr);
  p.kind = f[6].empty() ? 'O' : f[6][0], p.len = atoi(f[7].c_str()), p.beam = atoi(f[8].c_str());
  p.state = f[9].empty() ? 'M' : f[9][0];
  p.since = strtoul(f[10].c_str(), nullptr, 10), p.arrived = strtoul(f[11].c_str(), nullptr, 10);
  sea::put_str(p.name, sizeof p.name, f[12]), sea::put_str(p.flag, sizeof p.flag, f[13]), sea::put_str(p.dest, sizeof p.dest, f[14]);
  if (fresh) {
    p.lat = lat, p.lon = lon, p.fix_ms = now, p.upd_ms = now, p.ox = p.oy = 0;
    if (had && in_place == place) {
      float nx, ny;
      now_pos(p, now, nx, ny);
      p.ox = ox - nx, p.oy = oy - ny;
      if (hypotf(p.ox, p.oy) > 40) p.ox = p.oy = 0;
    }
  }
}

inline void update(const std::string &data) {
  if (!ready) return;
  sea::each_line(data, [](std::string *f, int n) {
    if (f[0] == "clock" && n >= 2) {
      sea::set_epoch(strtoul(f[1].c_str(), nullptr, 10));
    } else if (f[0] == "pt" && n >= 6) {
      data_place = atoi(f[1].c_str());
      n_along = atoi(f[2].c_str()), n_anchor = atoi(f[3].c_str()), n_way = atoi(f[4].c_str()), tz_off = atoi(f[5].c_str());
      arr_at = dep_at = wait_since = 0, big_len = big_teu = 0;
      arr_name[0] = dep_name[0] = big_name[0] = wait_name[0] = 0;
    } else if (f[0] == "arr" && n >= 3) {
      sea::put_str(arr_name, sizeof arr_name, f[1]), arr_at = strtoul(f[2].c_str(), nullptr, 10);
    } else if (f[0] == "dep" && n >= 3) {
      sea::put_str(dep_name, sizeof dep_name, f[1]), dep_at = strtoul(f[2].c_str(), nullptr, 10);
    } else if (f[0] == "big" && n >= 4) {
      sea::put_str(big_name, sizeof big_name, f[1]), big_len = atoi(f[2].c_str()), big_teu = atoi(f[3].c_str());
    } else if (f[0] == "wait" && n >= 3) {
      sea::put_str(wait_name, sizeof wait_name, f[1]), wait_since = strtoul(f[2].c_str(), nullptr, 10);
    } else if (f[0] == "h" && n >= 3) {
      hist_place = atoi(f[1].c_str());
      sea::put_str(hist, sizeof hist, f[2]);
    } else if (f[0] == "b" && n >= 3) {
      in_place = atoi(f[2].c_str()), gen++;
    } else if (f[0] == "s") {
      take_ship(f, n);
    } else if (f[0] == "e") {
      for (int i = 0; i < MAXS && in_place == place; i++)
        if (ships[i].used && ships[i].gen != gen) {
          ships[i].used = 0;
          if (sel == i) sel = -1;
        }
      in_place = -1;
    }
  });
  pc_seen = true, rx_ms = esphome::millis();
}

// ---- touch ---------------------------------------------------------------------------------------------------------
inline void go(int p) {
  place = (p + NPORT) % NPORT, sel = -1;
  for (int i = 0; i < MAXS; i++) ships[i].used = 0;  // the PC sends the new port within seconds
}

inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  int x = px::event_x, y = px::event_y;
  if (e == px::SWIPE_UP) view = 1, sel = -1;
  else if (e == px::SWIPE_DOWN) view = 0, sel = -1;
  else if (e == px::SWIPE_LEFT) go(place + 1);
  else if (e == px::SWIPE_RIGHT) go(place - 1);
  else if (e == px::TAP && view == 0) {
    if (sel >= 0 && y >= CARD_Y) {
      sel = -1;
      return;
    }
    int best = 26 * 26, hit = -1;
    for (int i = 0; i < MAXS; i++) {
      if (!ships[i].used || ships[i].state == 'M') continue;
      int d = (ships[i].sx - x) * (ships[i].sx - x) + (ships[i].sy - y) * (ships[i].sy - y);
      if (d < best) best = d, hit = i;
    }
    sel = hit, sel_ms = esphome::millis();
  }
}

// ---- entry points --------------------------------------------------------------------------------------------------
inline void init() { want_start = true; }

inline void frame() {
  if (!ready) {
    if (!want_start || !px::buf || esphome::millis() < 1500) return;
    bool ok = sea::take(bg, 480 * 480 * 2);
    ok = sea::take(mask, 480 * MAP_H) && ok, ok = sea::take(ships, sizeof(Ship) * MAXS) && ok;
    ready = ok;
    if (!ready) {
      px::fill(0);
      px::text_center(240, 232, "CONTAINER PORT", px::hex(0x9AAABB), 2);
      px::present();
      return;
    }
  }
  uint32_t now = esphome::millis();
  handle_touch();
  if (sel >= 0 && (!ships[sel].used || now - sel_ms > 90000)) sel = -1;
  if (rx_ms && now - rx_ms > 900000) {  // the PC has been gone a quarter of an hour: nothing shown is true any more
    for (int i = 0; i < MAXS; i++) ships[i].used = 0;
    data_place = -1;
  }
  const Port &s = PORTS[place];
  float elev = sea::epoch ? sea::sun_elev(sea::now_s(), s.lat, s.lon) : -30;
  dl = sea::daylight(elev);
  // the yard fills a little with every ship being worked, and breathes slowly through the day
  int along = 0;
  for (int i = 0; i < MAXS; i++) along += ships[i].used && ships[i].state == 'A' && ships[i].kind == 'C';
  float lvl = 0.5f + 0.2f * std::min(1.0f, along / 6.0f) + 0.06f * sinf(sea::now_s() / 1400.0f);
  int dq = (int) (dl * 8 + 0.5f), key = place | dq << 4 | (int) (lvl * 16) << 8;
  if (key != bg_key && build_y < 0) {
    if ((key & 15) != (bg_key & 15) || bg_key < 0) {
      memset(mask, 0, 480 * MAP_H);
      sea::unrle(s.land, mask, 1), sea::unrle(s.term, mask, 2);
    }
    bg_key = key, build_y = 0, yard_level = (int) (lvl * 16) / 16.0f, dl = dq / 8.0f;
    colours();
  } else {
    dl = (bg_key >> 4 & 15) / 8.0f;
  }
  if (build_y >= 0) {  // a few rows a frame, so a new chart wipes in instead of stalling
    int y1 = std::min(MAP_H, build_y + 72);
    build_rows(build_y, y1);
    build_y = y1;
    if (build_y >= MAP_H) finish_bg(), build_y = -1;
  }
  if (view == 0) {
    memcpy(px::buf, bg, 480 * 480 * 2);
    draw_ships(now);
    draw_inset(now);
    px::rect(0, 0, 480, MAP_Y - 1, C_PANEL), px::rect(0, STRIP_Y + 1, 480, 479 - STRIP_Y, C_PANEL);
    if (sel >= 0) draw_card(ships[sel]);
    else draw_strip();
  } else {
    px::rect(0, 0, 480, MAP_Y, C_PANEL);
    draw_berths();
  }
  draw_top();
  px::present();
}

}  // namespace port
