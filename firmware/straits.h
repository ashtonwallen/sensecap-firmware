// Straits: the world's shipping choke points, live from AIS. One dark chart per strait (OpenStreetMap coast,
// traffic separation lanes from OpenSeaMap where they are mapped), every ship an arrow along its course with a
// short trail, coloured by type and sized by length, gliding between position reports.
// Top line: strait, ships in view, local time there (sun or moon by the real sun at the strait).
// Strip: transits per hour each way across the dotted gate line, tankers in view, the biggest ship (type,
// length, flag from its MMSI, destination) and the fastest. Where the volunteer AIS receivers do not reach,
// the chart says SPARSE AIS instead of looking empty.
// Touch: tap a ship for its card (tap again to close); swipe sideways for the next strait; swipe up for the
// 24 hour transit chart, up again for the world map with every strait's ship count (tap a row to go there);
// swipe down to go back.
// Full 480x480 through pixels.h (no LVGL). Data from companion/sensecap/straits.py through set_straits:
//   clock unix | st strait count sparse a_per_h b_per_h tankers utc_offset
//   big name words length flag dest | fast name words knots
//   w count x8 sparse_flags sampled_unix | h strait 24 x "a:b" or "-"
//   b s strait | s mmsi lat_e5 lon_e5 sog cog kind length age name flag beam draught dest eta words | e s
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"

#include "seakit.h"

#include "straits_map.h"

namespace straits {

static_assert(px::W == 480 && px::SCALE == 1, "straits.h must be included before pixels.h");

using sea::DEG;
using sea::MAP_H;
using sea::MAP_Y;
using sea::STRIP_Y;

static const int NSTR = sizeof(STRAITS) / sizeof(STRAITS[0]);
static const int MAXS = 160, TRAIL = 8, CARD_Y = 262;

struct Ship {
  uint32_t mmsi;
  char name[21], flag[15], dest[21], eta[13], words[17], kind;
  uint8_t used, nt;
  int16_t len, beam, gen, sx, sy;
  float lat, lon, sog, cog, draught, ox, oy;
  float tx[TRAIL], ty[TRAIL];  // where it has been, degrees
  uint32_t fix_ms, upd_ms;
};

inline Ship *ships = nullptr;
inline uint16_t *bg = nullptr;
inline uint8_t *mask = nullptr;
inline int place = 1, view = 0;  // strait on screen; 0 chart, 1 transit chart, 2 world
inline int data_place = -1, in_place = -1;
inline int16_t gen = 0;
inline bool ready = false, want_start = false, pc_seen = false;
inline int bg_key = -1, sel = -1;
inline uint32_t rx_ms = 0, sel_ms = 0;
inline int n_view = 0, sparse = 0, per_a = 0, per_b = 0, tankers = 0, tz_off = 0;
inline char big_name[21], big_words[17], big_flag[15], big_dest[21], fast_name[21], fast_words[17];
inline int big_len = 0;
inline float fast_kn = 0;
inline int w_count[8], w_sparse[8], hist[24][2], hist_place = -1;
inline uint32_t w_at = 0;
inline float dl = 0;
inline uint16_t C_PANEL, C_RULE, C_TXT, C_DIM, C_FAINT, C_WATER, C_LAND, C_EDGE, C_TSS, C_ZONE, C_GATE, C_AMBER, C_SHADOW;

inline uint16_t kind_colour(char k) {
  switch (k) {
    case 'T': return px::hex(0xFF5A4A);
    case 'C': return px::hex(0x58C2FF);
    case 'P': return px::hex(0xFFD23A);
    case 'G': return px::hex(0xFF9640);
    case 'H': return px::hex(0x46E2CF);
    case 'N': return px::hex(0xB78CFF);
    default: return px::hex(0xA9B8AE);
  }
}
static const char KINDS[] = "TCPGHNO";
static const char *const KIND_WORDS[] = {"TANKER", "CARGO", "PASSENGER", "TUG", "FISHING", "NAVAL", "OTHER"};

inline void proj(float lat, float lon, float &x, float &y) {
  const Strait &s = STRAITS[place];
  x = 240 + (lon - s.lon) * 60 * cosf(s.lat * DEG) * s.ppn;
  y = MAP_Y + MAP_H / 2 - (lat - s.lat) * 60 * s.ppn;
}
inline bool on_map(float x, float y, float pad = 0) { return x >= -pad && x < 480 + pad && y >= MAP_Y - pad && y < STRIP_Y + pad; }

// ---- background --------------------------------------------------------------------------------------
inline void colours() {
  C_PANEL = px::hex(0x070B11), C_RULE = px::hex(0x1C2A38), C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x9AAABB);
  C_FAINT = px::hex(0x5C6E84), C_AMBER = px::hex(0xFFB547), C_SHADOW = px::hex(0x02050A);
  C_WATER = px::mix(px::hex(0x050A12), px::hex(0x0C2236), dl);
  C_LAND = px::mix(px::hex(0x10151B), px::hex(0x25323A), dl);
  C_EDGE = px::mix(px::hex(0x33485A), px::hex(0x5E7C90), dl);
  C_ZONE = px::mix(C_WATER, px::hex(0xC050B0), 0.20f);
  C_TSS = px::mix(C_WATER, px::hex(0xD060C0), 0.55f);
  C_GATE = px::mix(C_WATER, px::hex(0xDDE6EE), 0.30f);
}

inline void fill_poly(const int16_t *p, int n, uint16_t c) {  // even-odd scanline fill, chart pixels
  int y0 = MAP_H, y1 = 0;
  for (int i = 0; i < n; i++) y0 = std::min(y0, (int) p[i * 2 + 1]), y1 = std::max(y1, (int) p[i * 2 + 1]);
  for (int y = std::max(0, y0); y <= std::min(MAP_H - 1, y1); y++) {
    int xs[24], k = 0;
    for (int i = 0; i < n - 1 && k < 24; i++) {
      int ya = p[i * 2 + 1], yb = p[i * 2 + 3];
      if ((ya <= y) == (yb <= y)) continue;
      xs[k++] = p[i * 2] + (p[i * 2 + 2] - p[i * 2]) * (y - ya) / (yb - ya);
    }
    std::sort(xs, xs + k);
    for (int i = 0; i + 1 < k; i += 2)
      for (int x = std::max(0, xs[i]); x <= std::min(479, xs[i + 1]); x++)
        if (!(mask[y * 480 + x] & 1)) px::buf[(MAP_Y + y) * 480 + x] = c;
  }
}

inline void build_bg() {
  const Strait &s = STRAITS[place];
  uint16_t *save = px::buf;
  px::buf = bg;
  px::fill(C_PANEL);
  if (view == 2) {
    memset(mask, 0, 480 * MAP_H);
    sea::unrle(WORLD, mask, 1);
    for (int y = 0; y < MAP_H; y++)
      for (int x = 0; x < 480; x++)
        if (y >= 50 && y < 250) bg[(MAP_Y + y) * 480 + x] = mask[y * 480 + x] ? px::hex(0x1B2731) : px::hex(0x060B13);
  } else {
    memset(mask, 0, 480 * MAP_H);
    sea::unrle(s.land, mask, 1);
    px::rect(0, MAP_Y, 480, MAP_H, C_WATER);
    for (int i = 0; i < s.ntss;) {  // separation zones first, under everything
      int kind = s.tss[i], n = s.tss[i + 1];
      if (kind == 1) fill_poly(s.tss + i + 2, n, C_ZONE);
      i += 2 + n * 2;
    }
    for (int y = 0; y < MAP_H; y++) {
      const uint8_t *m = mask + y * 480;
      uint16_t *row = bg + (MAP_Y + y) * 480;
      for (int x = 0; x < 480; x++) {
        if (!m[x]) continue;
        bool edge = (x > 0 && !m[x - 1]) || (x < 479 && !m[x + 1]) || (y > 0 && !m[x - 480]) || (y < MAP_H - 1 && !m[x + 480]);
        row[x] = edge ? C_EDGE : C_LAND;
      }
    }
    auto water_put = [&](int x, int y, uint16_t c) {
      if (x >= 0 && x < 480 && y >= 0 && y < MAP_H && !mask[y * 480 + x]) bg[(MAP_Y + y) * 480 + x] = c;
    };
    for (int i = 0; i < s.ntss;) {
      int kind = s.tss[i], n = s.tss[i + 1];
      const int16_t *p = s.tss + i + 2;
      for (int k = 0; k + 1 < n; k++) {
        int x0 = p[k * 2], y0 = p[k * 2 + 1], x1 = p[k * 2 + 2], y1 = p[k * 2 + 3];
        int len = std::max(1, (int) hypotf(x1 - x0, y1 - y0));
        for (int t = 0; t <= len; t++)
          if (kind == 1 || (t + k * 3) % 7 < 4) water_put(x0 + (x1 - x0) * t / len, y0 + (y1 - y0) * t / len, C_TSS);
      }
      i += 2 + n * 2;
    }
    float ax, ay, bx, by;  // the gate line transits are counted across
    proj(s.ga_lat, s.ga_lon, ax, ay), proj(s.gb_lat, s.gb_lon, bx, by);
    int len = std::max(1, (int) hypotf(bx - ax, by - ay));
    for (int t = 0; t <= len; t += 5) water_put((int) (ax + (bx - ax) * t / len), (int) (ay + (by - ay) * t / len) - MAP_Y, C_GATE);
  }
  px::rect(0, 0, 480, MAP_Y, C_PANEL), px::rect(0, STRIP_Y, 480, 480 - STRIP_Y, C_PANEL);
  px::hline(0, MAP_Y - 1, 480, C_RULE), px::hline(0, STRIP_Y, 480, C_RULE);
  px::buf = save;
}

// ---- ships ---------------------------------------------------------------------------------------------
inline void now_pos(const Ship &p, uint32_t now, float &lat, float &lon) {
  float dt = sea::clampf((int32_t) (now - p.fix_ms) / 1000.0f, 0, 360);  // reports can be minutes apart
  float d = p.sog > 0.5f ? p.sog * dt / 3600.0f / 60.0f : 0;
  lat = p.lat + cosf(p.cog * DEG) * d;
  lon = p.lon + sinf(p.cog * DEG) * d / cosf(p.lat * DEG);
}

inline void draw_ships(uint32_t now) {
  for (int pass = 0; pass < 3; pass++)  // trails, the ships at rest, then the ships under way on top
    for (int i = MAXS - 1; i >= 0; i--) {
      Ship &p = ships[i];
      if (!p.used) continue;
      uint16_t c = kind_colour(p.kind);
      if (pass == 0) {
        float lat, lon, x, y;
        now_pos(p, now, lat, lon);
        proj(lat, lon, x, y);
        float g = expf(-(float) (now - p.upd_ms) / 1500.0f);
        x += p.ox * g, y += p.oy * g;
        p.sx = (int16_t) x, p.sy = (int16_t) y;
        if (p.sog < 0.5f || !on_map(x, y, 20)) continue;
        float qx = x, qy = y;
        for (int k = p.nt - 1; k >= 0; k--) {
          float tx, ty;
          proj(p.tx[k], p.ty[k], tx, ty);
          if (fabsf(tx - qx) + fabsf(ty - qy) < 400 && on_map(tx, ty, 0) && on_map(qx, qy, 0))
            px::line((int) qx, (int) qy, (int) tx, (int) ty, px::mix(C_WATER, c, 0.12f + 0.38f * (k + 1) / p.nt));
          qx = tx, qy = ty;
        }
        continue;
      }
      if (!on_map(p.sx, p.sy, -3)) continue;
      bool moving = p.sog >= 0.5f;
      if ((pass == 2) != moving) continue;
      float L = sea::clampf(7 + p.len / 36.0f, 8, 17);
      if (!moving) {
        int r = p.len >= 150 ? 2 : 1;
        px::rect(p.sx - r, p.sy - r, r * 2 + 1, r * 2 + 1, px::mix(C_WATER, c, 0.62f));
      } else {
        sea::arrow(p.sx, p.sy, sinf(p.cog * DEG), -cosf(p.cog * DEG), L, L * 0.34f, c, C_SHADOW);
      }
      if (i == sel) sea::ring(p.sx, p.sy, 14, 0xFFFF), sea::ring(p.sx, p.sy, 15, 0xFFFF);
    }
}

// ---- top line, strip, card -------------------------------------------------------------------------------
inline void draw_top() {
  const Strait &s = STRAITS[place];
  char b[24];
  if (view == 2) sea::txt(8, 6, "STRAITS", C_TXT, 2);
  else sea::txt(8, 6, s.name, C_TXT, 2, 230);
  if (view == 2) {
    if (w_at && sea::now_s() >= w_at) {
      snprintf(b, sizeof b, "SAMPLE %d MIN AGO", (int) ((sea::now_s() - w_at) / 60));
      sea::txt_r(472, 6, b, C_DIM, 2);
    }
    return;
  }
  if (pc_seen && data_place == place) {
    snprintf(b, sizeof b, n_view == 1 ? "%d SHIP" : "%d SHIPS", n_view);
    sea::txt_r(372, 6, b, C_DIM, 2);
  }
  sea::hhmm(sea::now_s(), tz_off, b, sizeof b);
  if (!pc_seen || data_place != place) snprintf(b, sizeof b, "--:--");
  sea::txt_r(454, 6, b, C_TXT, 2);
  if (dl > 0.5f) px::disc(466, 12, 5, px::hex(0xFFD75A));  // sun up there, or the moon
  else px::disc(466, 12, 5, px::hex(0xC9D4E4)), px::disc(469, 10, 4, C_PANEL);
}

inline void draw_strip() {
  const Strait &s = STRAITS[place];
  char b[64];
  if (!pc_seen) {
    sea::txt_c(240, 424, "WAITING FOR PC", C_FAINT, 3);
    return;
  }
  if (data_place != place) return;
  int x = 12;
  snprintf(b, sizeof b, "%s %d/H", s.da, per_a);
  x += sea::txt(x, 391, b, C_TXT, 2) + 28;
  snprintf(b, sizeof b, "%s %d/H", s.db, per_b);
  sea::txt(x, 391, b, C_TXT, 2);
  snprintf(b, sizeof b, "TANKERS %d", tankers);
  sea::txt_r(468, 391, b, kind_colour('T'), 2);
  px::hline(12, 410, 456, C_RULE);
  sea::txt(12, 416, "BIGGEST", C_FAINT, 2);
  sea::txt(12, 458, "FASTEST", C_FAINT, 2);
  if (big_len) {
    snprintf(b, sizeof b, "%d M", big_len);
    int w = sea::tw(b, 2);
    sea::txt(108, 416, big_name, C_TXT, 2, 468 - 108 - w - 12);
    sea::txt_r(468, 416, b, C_TXT, 2);
    snprintf(b, sizeof b, "%s  %s%s%s", big_words, big_flag, *big_dest ? "  > " : "", big_dest);
    sea::txt(108, 436, b, C_DIM, 2, 360);
  }
  if (fast_kn > 0) {
    snprintf(b, sizeof b, "%.1f KN", fast_kn);
    int w = sea::tw(b, 2);
    sea::txt(108, 458, fast_name, C_TXT, 2, 468 - 108 - w - 12);
    sea::txt_r(468, 458, b, C_TXT, 2);
  }
}

inline void draw_card(const Ship &p) {
  uint16_t c = kind_colour(p.kind);
  char b[64];
  px::rect(0, CARD_Y, 480, 480 - CARD_Y, C_PANEL);
  px::rect(0, CARD_Y, 480, 4, c);
  sea::txt(14, CARD_Y + 14, p.name, c, sea::tw(p.name, 4) <= 452 ? 4 : 3, 452);
  snprintf(b, sizeof b, "%s  %s", p.words, p.flag);
  sea::txt(14, CARD_Y + 52, b, C_TXT, 2, 452);
  if (p.len && p.beam) snprintf(b, sizeof b, "LENGTH %d M   BEAM %d M", p.len, p.beam);
  else if (p.len) snprintf(b, sizeof b, "LENGTH %d M", p.len);
  else snprintf(b, sizeof b, "LENGTH -");
  sea::txt(14, CARD_Y + 78, b, C_DIM, 2, 452);
  if (p.draught > 0) snprintf(b, sizeof b, "DRAUGHT %.1f M", p.draught);
  else snprintf(b, sizeof b, "DRAUGHT -");
  sea::txt(14, CARD_Y + 100, b, C_DIM, 2, 452);
  if (p.sog >= 0.5f) snprintf(b, sizeof b, "%.1f KN", p.sog);
  else snprintf(b, sizeof b, "STOPPED");
  sea::txt(14, CARD_Y + 128, b, C_TXT, 3);
  snprintf(b, sizeof b, "%03d*", ((int) p.cog) % 360);
  sea::txt_r(466, CARD_Y + 128, b, C_TXT, 3);
  sea::txt(14, CARD_Y + 164, "TO", C_FAINT, 2);
  sea::txt(62, CARD_Y + 164, *p.dest ? p.dest : "-", C_TXT, 2, 400);
  sea::txt(14, CARD_Y + 188, "ETA", C_FAINT, 2);
  snprintf(b, sizeof b, *p.eta ? "%s UTC" : "-", p.eta);
  sea::txt(62, CARD_Y + 188, b, C_TXT, 2, 400);
}

// ---- 24 hour transit chart ---------------------------------------------------------------------------------
inline void draw_history() {
  const Strait &s = STRAITS[place];
  char b[48];
  px::rect(0, MAP_Y, 480, 480 - MAP_Y, C_PANEL);
  sea::txt(12, 36, "TRANSITS PER HOUR", C_TXT, 2);
  sea::txt_r(468, 36, "24 H", C_DIM, 2);
  uint16_t ca = px::hex(0x58C2FF), cb = px::hex(0xFFB547);
  int mid = 190, top = 0, ta = 0, tb = 0, heard = 0;
  bool have = hist_place == place && pc_seen;
  for (int h = 0; h < 24 && have; h++)
    if (hist[h][0] >= 0) top = std::max({top, hist[h][0], hist[h][1]}), ta += hist[h][0], tb += hist[h][1], heard++;
  top = std::max(top, 4);
  px::hline(24, mid, 432, C_RULE);
  uint32_t now = sea::now_s();
  int hour_now = now ? (int) (((int64_t) now + tz_off) % 86400 / 3600) : -1;
  for (int h = 0; h < 24; h++) {
    int x = 24 + h * 18;
    if (!have || hist[h][0] < 0) {
      px::rect(x + 7, mid - 1, 3, 3, C_FAINT);  // an hour nobody listened
    } else {
      int ha = hist[h][0] * 100 / top, hb = hist[h][1] * 100 / top;
      px::rect(x + 2, mid - ha, 14, ha, ca), px::rect(x + 2, mid + 1, 14, hb, cb);
    }
    if (hour_now >= 0 && (hour_now - 23 + h + 48) % 6 == 0) {
      snprintf(b, sizeof b, "%02d", (hour_now - 23 + h + 48) % 24);
      sea::txt_c(x + 9, 300, b, C_FAINT, 2);
    }
  }
  snprintf(b, sizeof b, "%d", top);
  sea::txt(4, mid - 104, b, C_FAINT, 1), sea::txt(4, mid + 96, b, C_FAINT, 1);
  snprintf(b, sizeof b, "%s %d", s.da, ta);
  px::rect(12, 328, 12, 12, ca), sea::txt(32, 327, b, C_TXT, 2);
  snprintf(b, sizeof b, "%s %d", s.db, tb);
  px::rect(180, 328, 12, 12, cb), sea::txt(200, 327, b, C_TXT, 2);
  snprintf(b, sizeof b, "%d H HEARD", heard);
  sea::txt_r(468, 327, b, C_DIM, 2);
  if (!pc_seen) sea::txt_c(240, 180, "WAITING FOR PC", C_FAINT, 3);
  px::hline(12, 356, 456, C_RULE);
  for (int k = 0; k < 7; k++) {  // what the colours on the chart mean
    int x = 12 + (k % 3) * 156, y = 366 + (k / 3) * 25;
    sea::arrow(x + 6, y + 7, 0.8f, -0.6f, 12, 4, kind_colour(KINDS[k]), C_SHADOW);
    sea::txt(x + 20, y, KIND_WORDS[k], C_DIM, 2, 130);
  }
  sea::txt(12, 450, "DOTTED LINE   TRANSIT GATE", C_FAINT, 2, 456);
}

// ---- world ---------------------------------------------------------------------------------------------------
inline void draw_world() {
  char b[32];
  for (int i = 0; i < NSTR; i++) {
    const Strait &s = STRAITS[i];
    int x = (int) ((s.lon + 180) * 480 / 360), y = MAP_Y + 55 + (int) ((85 - s.lat) * 480 / 360);
    uint16_t c = !pc_seen ? C_FAINT : w_sparse[i] ? C_AMBER : px::hex(0x7CF0B0);
    px::disc(x, y, 3, c), sea::ring(x, y, 6, px::mix(C_PANEL, c, 0.5f));
    int rx = 12 + (i % 2) * 236, ry = 292 + (i / 2) * 44;
    px::rect(rx, ry, 4, 34, i == place ? C_TXT : c);
    sea::txt(rx + 12, ry, s.name, C_TXT, 2, 216);
    if (!pc_seen) snprintf(b, sizeof b, "-");
    else if (w_sparse[i]) snprintf(b, sizeof b, "%d  SPARSE AIS", w_count[i]);
    else snprintf(b, sizeof b, w_count[i] == 1 ? "%d SHIP" : "%d SHIPS", w_count[i]);
    sea::txt(rx + 12, ry + 19, b, w_sparse[i] ? C_AMBER : C_DIM, 2, 216);
  }
  if (!pc_seen) sea::txt_c(240, 150, "WAITING FOR PC", C_FAINT, 3);
}

// ---- data from the PC ------------------------------------------------------------------------------------
inline void take_ship(std::string *f, int n) {
  if (n < 16 || in_place != place) return;  // rows for a chart no longer on screen are dropped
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
  float olat = 0, olon = 0;
  if (had) now_pos(p, now, olat, olon);
  else memset(&p, 0, sizeof p);
  p.used = 1, p.mmsi = mmsi, p.gen = gen;
  float lat = atoi(f[2].c_str()) * 1e-5f, lon = atoi(f[3].c_str()) * 1e-5f, age = strtof(f[8].c_str(), nullptr);
  bool fresh = !had || lat != p.lat || lon != p.lon;
  p.sog = strtof(f[4].c_str(), nullptr), p.cog = strtof(f[5].c_str(), nullptr);
  p.kind = f[6].empty() ? 'O' : f[6][0], p.len = atoi(f[7].c_str());
  if (fresh) p.lat = lat, p.lon = lon, p.fix_ms = now - (uint32_t) (sea::clampf(age, 0, 900) * 1000);
  sea::put_str(p.name, sizeof p.name, f[9]), sea::put_str(p.flag, sizeof p.flag, f[10]);
  p.beam = atoi(f[11].c_str()), p.draught = strtof(f[12].c_str(), nullptr);
  sea::put_str(p.dest, sizeof p.dest, f[13]), sea::put_str(p.eta, sizeof p.eta, f[14]);
  sea::put_str(p.words, sizeof p.words, f[15]);
  if (had && fresh && in_place == place) {  // glide from where it was drawn to where it now is
    float nlat, nlon, ax, ay, bx, by;
    now_pos(p, now, nlat, nlon);
    proj(olat, olon, ax, ay), proj(nlat, nlon, bx, by);
    float g = expf(-(float) (now - p.upd_ms) / 1500.0f);
    p.ox = ax + p.ox * g - bx, p.oy = ay + p.oy * g - by;
    if (hypotf(p.ox, p.oy) > 40) p.ox = p.oy = 0;
    p.upd_ms = now;
  }
  if (fresh && (p.nt == 0 || fabsf(p.lat - p.tx[p.nt - 1]) + fabsf(p.lon - p.ty[p.nt - 1]) > 0.25f / STRAITS[place].ppn / 60 * 8)) {
    if (p.nt == TRAIL) {
      for (int i = 1; i < TRAIL; i++) p.tx[i - 1] = p.tx[i], p.ty[i - 1] = p.ty[i];
      p.nt--;
    }
    p.tx[p.nt] = p.lat, p.ty[p.nt] = p.lon, p.nt++;
  }
}

inline void update(const std::string &data) {
  if (!ready) return;
  sea::each_line(data, [](std::string *f, int n) {
    if (f[0] == "clock" && n >= 2) {
      sea::set_epoch(strtoul(f[1].c_str(), nullptr, 10));
    } else if (f[0] == "st" && n >= 8) {
      data_place = atoi(f[1].c_str());
      n_view = atoi(f[2].c_str()), sparse = atoi(f[3].c_str()), per_a = atoi(f[4].c_str()), per_b = atoi(f[5].c_str());
      tankers = atoi(f[6].c_str()), tz_off = atoi(f[7].c_str());
      big_len = 0, fast_kn = 0;
    } else if (f[0] == "big" && n >= 6) {
      sea::put_str(big_name, sizeof big_name, f[1]), sea::put_str(big_words, sizeof big_words, f[2]);
      big_len = atoi(f[3].c_str());
      sea::put_str(big_flag, sizeof big_flag, f[4]), sea::put_str(big_dest, sizeof big_dest, f[5]);
    } else if (f[0] == "fast" && n >= 4) {
      sea::put_str(fast_name, sizeof fast_name, f[1]), sea::put_str(fast_words, sizeof fast_words, f[2]);
      fast_kn = strtof(f[3].c_str(), nullptr);
    } else if (f[0] == "w" && n >= 11) {
      for (int i = 0; i < 8; i++) w_count[i] = atoi(f[1 + i].c_str()), w_sparse[i] = f[9].size() > (size_t) i && f[9][i] == '1';
      w_at = strtoul(f[10].c_str(), nullptr, 10);
    } else if (f[0] == "h" && n >= 26) {
      hist_place = atoi(f[1].c_str());
      for (int h = 0; h < 24; h++) {
        const std::string &v = f[2 + h];
        size_t c = v.find(':');
        if (c == std::string::npos) hist[h][0] = hist[h][1] = -1;
        else hist[h][0] = atoi(v.c_str()), hist[h][1] = atoi(v.c_str() + c + 1);
      }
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

// ---- touch -------------------------------------------------------------------------------------------------
inline void go(int p) {
  place = (p + NSTR) % NSTR, sel = -1;
  for (int i = 0; i < MAXS; i++) ships[i].used = 0;  // the PC sends the new strait within seconds
}

inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  int x = px::event_x, y = px::event_y;
  if (e == px::SWIPE_UP) view = std::min(2, view + 1), sel = -1;
  else if (e == px::SWIPE_DOWN) view = std::max(0, view - 1), sel = -1;
  else if (e == px::SWIPE_LEFT && view < 2) go(place + 1);
  else if (e == px::SWIPE_RIGHT && view < 2) go(place - 1);
  else if (e == px::TAP && view == 2 && y >= 288 && y < 464) {
    go(std::min(NSTR - 1, (y - 288) / 44 * 2 + (x >= 240 ? 1 : 0))), view = 0;
  } else if (e == px::TAP && view == 0) {
    if (sel >= 0 && y >= CARD_Y) {
      sel = -1;
      return;
    }
    int best = 28 * 28, hit = -1;
    for (int i = 0; i < MAXS; i++) {
      if (!ships[i].used) continue;
      int d = (ships[i].sx - x) * (ships[i].sx - x) + (ships[i].sy - y) * (ships[i].sy - y);
      if (ships[i].sog >= 0.5f) d = d * 2 / 3;
      if (d < best) best = d, hit = i;
    }
    sel = hit, sel_ms = esphome::millis();
  }
}

// ---- entry points --------------------------------------------------------------------------------------------
inline void init() { want_start = true; }

inline void frame() {
  if (!ready) {
    if (!want_start || !px::buf || esphome::millis() < 1500) return;
    bool ok = sea::take(bg, 480 * 480 * 2);
    ok = sea::take(mask, 480 * MAP_H) && ok, ok = sea::take(ships, sizeof(Ship) * MAXS) && ok;
    ready = ok;
    if (!ready) {
      px::fill(0);
      px::text_center(240, 232, "STRAITS", px::hex(0x9AAABB), 2);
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
  const Strait &s = STRAITS[place];
  float elev = sea::epoch ? sea::sun_elev(sea::now_s(), s.lat, s.lon) : -30;
  dl = sea::daylight(elev);
  int dq = (int) (dl * 8 + 0.5f), key = place | view << 4 | dq << 8;
  if (key != bg_key) {
    bg_key = key, dl = dq / 8.0f;
    colours();
    build_bg();
  }
  memcpy(px::buf, bg, 480 * 480 * 2);
  if (view == 0) {
    draw_ships(now);
    if (pc_seen && data_place == place && sparse) {
      sea::txt_c(240, MAP_Y + 12, "SPARSE AIS", C_AMBER, 3);
      sea::txt_c(240, MAP_Y + 42, "FEW SHORE RECEIVERS", C_DIM, 2);
    }
    px::rect(0, 0, 480, MAP_Y - 1, C_PANEL), px::rect(0, STRIP_Y + 1, 480, 479 - STRIP_Y, C_PANEL);
    if (sel >= 0) draw_card(ships[sel]);
    else draw_strip();
  } else if (view == 1) {
    draw_history();
  } else {
    draw_world();
  }
  draw_top();
  px::present();
}

}  // namespace straits
