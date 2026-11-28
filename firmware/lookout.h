// Fire Lookout: the view from a fire tower's cab across forested ridgelines, drawn from live fire and air data.
// Still camera behind the cab window: a bearing scale along the top beam, the Osborne fire finder on the sill,
// six ridgelines running out to the horizon. On a clean day every ridge is crisp; as fine smoke (PM2.5) rises the
// ridges haze out from the farthest in, the sky goes tan and the sun turns orange, then red. A wildfire within
// range puts a smoke column on the horizon at its true bearing, sized by its uncontained acres and its distance,
// leaning with the real wind and glowing at night; the bearing and distance are called out beside it. A dry
// thunderstorm puts a cell on the horizon with a strike now and then. Real sun, moon, stars and cloud; snow on
// the ridges, the shutter dropped and the finder under its cover when the season is closed.
// Regions: Maine North Woods, Sierra Nevada, Northern Rockies, Quebec boreal, and the most active fire right now.
// Strip: air quality and visual range, fire danger and wind, the nearest fire (bearing, distance, acres,
// containment), fires burning nationally.
// Touch: tap or swipe sideways for the next / previous region; swipe up for the region's map of fires and smoke;
// swipe up again for the largest fires; swipe down goes back one view.
// Drawn at 240x240, shown at 2x (vista.h, pixels.h; no LVGL). Data from companion/sensecap/lookout.py through the
// set_lookout action, tab-separated lines:
//   sky  unix_time moon_phase us_fires us_acres canada_fires
//   big  rank name state acres contained_pct
//   rg   id name kind lat lon heading sun_el sun_az moon_el moon_az month temp_c rh wind_ms gust_ms wdir cloud
//        wcode vis_km pm25 aqi smoke_aloft danger danger_src fwi rain_days snow_cm closed lightning fires_in_range
//        weather_text
//   fr   id k name state bearing dist_km acres contained_pct lat lon      (after its rg line, nearest first)
//   sm   id cols rows digits                                               (smoke density 0-3 over the map view)
#pragma once

#include "vista.h"

#pragma GCC push_options
#pragma GCC optimize("O2")

namespace lookout {
using namespace vista;
using vista::lerp;   // esphome has a lerp of its own

#include "lookout_map.h"

// ---- constants and state ---------------------------------------------------------------------------------
static const int HZ = 92, NL = 6, WX0 = 4, WX1 = 235, WY0 = 11, SILL = 176;
static const float PPD = 3.0f;   // pixels per degree of bearing
static const int SLICES = 19, SMC = 24;
static const float MAP_SPAN = 3.4f;   // degrees of latitude from the centre to the map edge

struct Fire {
  std::string name, state;
  float brg = 0, dist = 0, acres = 0, cont = NAN, lat = 0, lon = 0;
};
struct Region {
  std::string id, name, text;
  char kind = 'M', dsrc = 'E';
  float lat = 0, lon = 0, head = 250, sun_el = NAN, sun_az = NAN, moon_el = NAN, moon_az = NAN, temp = NAN, rh = NAN,
        wind = NAN, gust = NAN, wdir = NAN, cloud = NAN, wcode = NAN, vis = NAN, pm = NAN, aqi = NAN, aloft = 0,
        fwi = NAN, rain_days = NAN, snow = NAN;
  int month = 7, danger = -1, in_range = 0, lightning = 0;   // lightning: 1 thunderstorm, 2 dry
  bool closed = false;
  std::vector<Fire> fires;
  uint8_t smoke[SMC * SMC];
  uint32_t rx = 0;
  Region() { memset(smoke, 0, sizeof smoke); }
};
struct Big {
  std::string name, state;
  float acres = 0, cont = NAN;
};
inline std::vector<Region> regions;
inline Big bigs[10];
inline int n_big = 0;
inline std::string sel_id = "maine";
inline float us_fires = NAN, us_acres = NAN, ca_fires = NAN;
inline uint32_t rx_ms = 0, last_ms = 0, frame_no = 0;
inline bool clock_ok = false;
inline int clock_h = 0, clock_m = 0, view = 0;   // 0 the window, 1 map, 2 largest fires

struct Style {
  float km[NL], base[NL], amp[NL], freq[NL];
  int ridged;              // how many of the farthest layers are sharp crests
  uint32_t near_c, far_c, rock, fall;
  float rockline;          // pixels above the horizon where rock shows through (0 = never)
  bool lakes;
  char tree;               // S spruce, P pine, B boreal spire
};
// A mountain that belongs to the place: layer, bearing, half-width (degrees), height (pixels), flat-topped.
struct Bump {
  char kind;
  int layer;
  float az, w, h;
  bool flat;
};
static const Bump BUMPS[] = {
    {'M', 1, 38, 9, 15, true}, {'M', 2, 252, 7, 11, false}, {'M', 0, 205, 8, 9, false},
    {'S', 0, 82, 5, 13, false}, {'S', 2, 58, 4, 12, true}, {'R', 0, 72, 4, 17, false}, {'R', 1, 40, 7, 12, false},
    {'A', 1, 48, 10, 10, true},
};
struct Lake {
  int16_t x, y, rx, ry, layer;
};
static const Style STYLES[] = {
    // Maine North Woods: rounded hills, ponds in the valleys, spruce and fir with hardwood ridges
    {{55, 32, 18, 10, 5, 2}, {-6, 3, 13, 25, 40, 60}, {12, 11, 11, 12, 12, 8}, {0.045f, 0.06f, 0.08f, 0.10f, 0.12f, 0.08f},
     0, 0x2C5634, 0x3E6A48, 0x8A8E90, 0xC8742C, 0, true, 'S'},
    // Sierra Nevada: a high granite crest, domes, pine and fir
    {{62, 36, 20, 10, 5, 2}, {-26, -8, 7, 22, 38, 60}, {22, 16, 13, 12, 12, 8}, {0.06f, 0.07f, 0.08f, 0.10f, 0.12f, 0.08f},
     2, 0x2F5230, 0x4C6A44, 0xA8A49C, 0xC8A040, 12, false, 'P'},
    // Northern Rockies: big peaks with rock bands, deep timbered valleys
    {{70, 40, 22, 11, 5, 2}, {-30, -13, 4, 20, 38, 60}, {28, 21, 16, 14, 12, 8}, {0.05f, 0.06f, 0.08f, 0.10f, 0.12f, 0.08f},
     3, 0x24482E, 0x3A5E44, 0x8C8880, 0xD2A632, 16, false, 'S'},
    // Quebec boreal: a low horizon, lakes without number, black spruce
    {{50, 30, 16, 8, 4, 1.5f}, {-1, 4, 10, 19, 33, 56}, {3, 4, 6, 7, 9, 7}, {0.05f, 0.07f, 0.09f, 0.11f, 0.13f, 0.09f},
     0, 0x23412E, 0x355540, 0x80847C, 0xC8A83A, 0, true, 'B'},
    // the most active fire: dry western hills
    {{60, 35, 19, 10, 5, 2}, {-14, -2, 9, 22, 38, 60}, {16, 13, 12, 11, 11, 8}, {0.05f, 0.065f, 0.08f, 0.10f, 0.12f, 0.08f},
     1, 0x3A5230, 0x6A6E44, 0x9A8E78, 0xB89A4A, 0, false, 'P'},
};

struct Look {
  Light L;
  char kind = 'M';
  const Style *st = &STYLES[0];
  int seed = 1, month = 7, precip = 0;
  float head = 250, vis = 150, smoke = 0, aloft = 0, snow = 0, cover = 0.2f, wind = 3, cross = 0.3f, redden = 0;
  bool closed = false, lightning = false;
  int hzr = 200, hzg = 210, hzb = 225;   // haze colour
};
inline Look look;
inline uint16_t *scene = nullptr, *back = nullptr, *mapbg = nullptr;
inline int16_t crest[NL][W], clipy[NL][W], fore[W];
inline Lake lakes[8];
inline int n_lakes = 0;
inline int part = 0;
inline bool restart = true, map_dirty = true;
inline float t_s = 0, cloud_x = 0;
inline bool ready = false, built = false;   // buffers allocated; a whole scene drawn
inline bool ensure();

struct Column {
  float x, h, cross, act, brg, dist;
  int layer;
};
inline Column cols[3];
inline int n_cols = 0;

inline Region *selected() {
  for (auto &r : regions)
    if (r.id == sel_id) return &r;
  return regions.empty() ? nullptr : &regions[0];
}
inline int sel_index() {
  for (size_t i = 0; i < regions.size(); i++)
    if (regions[i].id == sel_id) return (int) i;
  return 0;
}
inline float rel_brg(float brg) {
  float rel = brg - look.head;
  while (rel > 180) rel -= 360;
  while (rel < -180) rel += 360;
  return rel;
}

// ---- look from the readings ----------------------------------------------------------------------------------
inline void update_look() {
  Region *p = selected();
  Look &K = look;
  Light &L = K.L;
  K.kind = p ? p->kind : 'M';
  K.st = &STYLES[K.kind == 'S' ? 1 : K.kind == 'R' ? 2 : K.kind == 'Q' ? 3 : K.kind == 'A' ? 4 : 0];
  K.seed = K.kind == 'A' && p ? 500 + (int) (fabsf(p->lat * 37 + p->lon * 11)) % 400 : K.kind * 7;
  K.head = p ? p->head : 250;
  L.sun_el = p ? nz(p->sun_el, 30) : 30, L.sun_az = p ? nz(p->sun_az, 200) : 200;
  L.moon_el = p ? nz(p->moon_el, -20) : -20, L.moon_az = p ? nz(p->moon_az, 0) : 0;
  if (!p) clock_sun(L, clock_ok, clock_h, clock_m);
  K.month = p ? p->month : 7;
  K.cover = L.cover = p ? clampf(nz(p->cloud, 20) / 100, 0, 1) : 0.2f;
  float pm = p ? nz(p->pm, 4) : 4;
  K.smoke = smooth(12, 130, pm);
  K.aloft = p ? clampf(p->aloft / 3.0f, 0, 1) : 0;
  K.vis = clampf(p ? nz(p->vis, 150) : 150, 0.3f, 260);
  K.redden = clampf(smooth(20, 150, pm) + K.aloft * 0.3f, 0, 1);
  float cm = p ? nz(p->snow, 0) : 0;
  K.snow = clampf(cm / 12.0f, 0, 1);
  K.closed = p && p->closed;
  K.lightning = p && p->lightning > 0;
  int code = p ? (int) nz(p->wcode, 0) : 0;
  bool snowing = (code >= 71 && code <= 77) || code == 85 || code == 86;
  bool rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82) || code >= 95;
  K.precip = snowing ? 2 : rain ? 1 : 0;
  K.wind = p ? nz(p->wind, 3) : 3;
  float wdir = p ? nz(p->wdir, 270) : 270;
  K.cross = -sinf((wdir - K.head) * DEG) * clampf(K.wind / 9.0f, 0.12f, 1.3f);   // smoke leans downwind
  set_light(L);
  // smoke dims and warms the light
  L.lg *= 1 - 0.10f * K.smoke, L.lb *= 1 - 0.26f * K.smoke;
  float fl = 0.9f * L.l + 0.05f;
  float cr = lerp(L.hr, 206 * fl, 0.35f), cg = lerp(L.hg, 216 * fl, 0.35f), cb = lerp(L.hb, 230 * fl, 0.35f);
  float s = clampf(K.smoke + K.aloft * 0.2f, 0, 1);
  K.hzr = (int) lerp(cr, 190 * fl, s), K.hzg = (int) lerp(cg, 158 * fl, s), K.hzb = (int) lerp(cb, 122 * fl, s);
}
inline float hazef(float km) { return clampf(1 - expf(-3.0f * km / look.vis), 0, 0.985f); }

// ---- ridgelines -----------------------------------------------------------------------------------------------
inline float ridge_shape(float az, int i) {
  const Style &S = *look.st;
  float n = fbm1(az * S.freq[i] + i * 31.7f, look.seed + i * 101, 4);
  if (i < S.ridged) {
    float r = 1 - fabsf(2 * fbm1(az * S.freq[i] * 0.9f + 9.1f, look.seed + i * 211, 3) - 1);   // sharp crests
    n = 0.55f * n + 0.45f * r * sqrtf(r);
  }
  n = clampf(0.5f + (n - 0.5f) * 2.3f, 0, 1);
  float bump = 0;
  for (const Bump &b : BUMPS) {
    if (b.kind != look.kind || b.layer != i) continue;
    float d = az - b.az;
    while (d > 180) d -= 360;
    while (d < -180) d += 360;
    d /= b.w;
    bump += b.h / S.amp[i] * 0.5f * expf(b.flat ? -d * d * d * d : -d * d);
  }
  return n + bump;
}
inline void set_crests() {
  const Style &S = *look.st;
  for (int x = 0; x < W; x++) {
    float az = look.head + (x - W / 2) / PPD;
    for (int i = 0; i < NL; i++) {
      float y = HZ + S.base[i] - S.amp[i] * (ridge_shape(az, i) - 0.45f) * 2;
      if (i >= 3) y -= (float) (hash2(x, i + look.seed) % (i == 3 ? 2 : 3));   // a rough tree line
      crest[i][x] = (int16_t) y;
    }
    for (int i = NL - 2; i >= 0; i--) crest[i][x] = std::min<int16_t>(crest[i][x], crest[i + 1][x] - 3);   // every ridge shows
  }
  // ponds and lakes on the valley floors, each just behind the next ridge
  n_lakes = 0;
  if (S.lakes)
    for (int k = 0; k < (look.kind == 'Q' ? 8 : 5); k++) {
      int layer = 1 + k % 3, bx = 0, band = 0;
      for (int c = 0; c < 6; c++) {
        int x = 14 + (int) (hash2(k * 7 + c, look.seed + 61) % (W - 28));
        int gap = crest[layer + 1][x] - crest[layer][x];
        if (gap > band) band = gap, bx = x;
      }
      if (band < 5) continue;
      Lake &l = lakes[n_lakes++];
      l.layer = layer, l.x = bx, l.ry = std::max(1, std::min(3, band / 4)), l.rx = l.ry * (5 + (int) (hash2(k, look.seed + 62) % 7));
      l.y = crest[layer + 1][bx] - l.ry - 1;
    }
  // the near timber: treetops against the view, thicker toward the window posts
  for (int x = 0; x < W; x++) fore[x] = crest[NL - 1][x];
  int n_trees = 26;
  for (int t = 0; t < n_trees; t++) {
    float u = hashf(t, look.seed + 5);
    float side = hashf(t, look.seed + 6) < 0.5f ? -1.0f : 1.0f;
    int cx = (int) (W / 2 + side * (118 - u * u * 92));
    int ht = 14 + (int) (hashf(t, look.seed + 7) * (look.st->tree == 'B' ? 24 : 34) * (0.45f + 0.55f * (1 - u)));
    int foot = crest[NL - 1][std::max(0, std::min(W - 1, cx))] + 4;
    float spread = look.st->tree == 'B' ? 0.13f : look.st->tree == 'P' ? 0.26f : 0.20f;
    for (int dy = 0; dy < ht; dy++) {
      int half = look.st->tree == 'P' ? (int) (std::min(dy * 0.55f, 4.5f + dy * 0.05f) - (dy % 5 == 4 ? 2 : 0))
                                      : (int) (dy * spread + (dy % 4 == 3 ? 1 : 0) - (dy % 4 == 0 ? 1 : 0));
      if (dy > ht - 4 && look.st->tree == 'P') half = 0;
      half = std::max(0, half);
      for (int i = -half; i <= half; i++) {
        int x = cx + i;
        if (x >= 0 && x < W) fore[x] = std::min<int16_t>(fore[x], foot - ht + dy);
      }
    }
  }
  for (int i = 0; i < NL; i++)
    for (int x = 0; x < W; x++) {
      int m = std::min<int>(fore[x], SILL);
      for (int j = i + 1; j < NL; j++) m = std::min<int>(m, crest[j][x]);
      clipy[i][x] = (int16_t) m;
    }
  // smoke columns: fires in range and in the field of view, nearest first
  n_cols = 0;
  Region *p = selected();
  if (!p) return;
  for (auto &f : p->fires) {
    if (n_cols >= 3) break;
    float cont = nz(f.cont, 0);
    float rel = rel_brg(f.brg);
    if (cont >= 100 || f.dist > 200 || fabsf(rel) > 37) continue;
    float act = f.acres * (1 - cont / 100);
    float plume_km = clampf(0.35f + 0.9f * log10f(1 + act / 50), 0.3f, 6.0f);
    Column &c = cols[n_cols++];
    c.x = W / 2 + rel * PPD, c.brg = f.brg, c.dist = f.dist, c.act = act;
    c.h = clampf(atanf(plume_km / std::max(3.0f, f.dist)) / DEG * PPD * 4, 7, 78);
    c.cross = look.cross;
    c.layer = 0;
    for (int i = 0; i < NL; i++)
      if (S.km[i] >= f.dist) c.layer = i;
  }
}

struct LayerCol {
  float r, g, b, f;
};
inline LayerCol lay[NL];
inline float cloud_cov(int x, int y) {
  float n = fbm2((x + cloud_x) * 0.022f, y * 0.055f, 41, 3);
  float thr = 1.02f - look.cover * 0.72f;
  return smooth(thr - 0.08f, thr + 0.10f, n + 0.12f * (float) (HZ - y) / HZ);
}
inline void far_rows(int ya, int yb) {
  const Style &S = *look.st;
  const Light &L = look.L;
  if (ya == 0) {
    for (int i = 0; i < NL; i++) {
      float t = (float) i / (NL - 1);
      uint32_t a = S.far_c, b = S.near_c;
      float r = lerp((a >> 16) & 255, (b >> 16) & 255, t), g = lerp((a >> 8) & 255, (b >> 8) & 255, t), bl = lerp(a & 255, b & 255, t);
      if (i == NL - 1) r *= 0.72f, g *= 0.72f, bl *= 0.72f;
      float sn = look.snow * (i == NL - 1 ? 0.55f : 0.78f);
      r = lerp(r, 232, sn), g = lerp(g, 238, sn), bl = lerp(bl, 246, sn);
      lay[i] = {r * L.lr, g * L.lg, bl * L.lb, hazef(S.km[i])};
    }
  }
  float s = clampf(look.smoke + look.aloft * 0.25f, 0, 1);
  float fl = 0.9f * L.l + 0.05f;
  float sun_side = rel_brg(L.sun_az) < 0 ? -1.0f : 1.0f;
  bool fall = look.month == 10 || look.month == 9;
  float fall_k = look.month == 10 ? 0.44f : 0.22f;
  float rr, rg, rb;
  lit_rgb(L, S.rock, 1, rr, rg, rb);
  float wr = lerp(L.hr, L.zr, 0.35f) * 0.9f, wg = lerp(L.hg, L.zg, 0.35f) * 0.92f, wb = lerp(L.hb, L.zb, 0.35f);   // water
  for (int y = ya; y < yb; y++) {
    for (int x = 0; x < W; x++) {
      int i = NL - 1;
      while (i >= 0 && crest[i][x] > y) i--;
      if (i < 0) {   // sky
        float t = clampf((float) (y - WY0) / (HZ + 6 - WY0), 0, 1);
        t = t * t * (3 - 2 * t);
        float r = lerp(L.zr, L.hr, t), g = lerp(L.zg, L.hg, t), b = lerp(L.zb, L.hb, t);
        float st = s * (0.55f + 0.45f * t);
        r = lerp(r, 196 * fl, st), g = lerp(g, 164 * fl, st), b = lerp(b, 126 * fl, st);
        float c = look.cover > 0.04f ? cloud_cov(x, y) : 0;
        if (c > 0.01f) {
          float shade = 0.80f + 0.2f * noise2((x + cloud_x) * 0.05f, y * 0.11f, 7) - 0.16f * look.cover;
          float cr = lerp(238, 250, L.warm) * fl * shade, cg = lerp(240, 206, L.warm) * fl * shade, cb = lerp(244, 186, L.warm) * fl * shade;
          cr = lerp(cr, 190 * fl, s * 0.6f), cg = lerp(cg, 160 * fl, s * 0.6f), cb = lerp(cb, 130 * fl, s * 0.6f);
          r = lerp(r, cr, c * 0.9f), g = lerp(g, cg, c * 0.9f), b = lerp(b, cb, c * 0.9f);
        }
        if (look.precip == 1 && c > 0.3f && ((x + y * 2) % 7 == 0)) r *= 0.9f, g *= 0.9f, b *= 0.92f;
        static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
        float dz = (BAYER[y & 3][x & 3] - 7.5f) / 16;   // dither: the sky's gradient would band in 16-bit colour
        px::buf[y * W + x] = rgbi((int) (r + dz * 8), (int) (g + dz * 4), (int) (b + dz * 8));
        continue;
      }
      int depth = y - crest[i][x];
      const LayerCol &c = lay[i];
      float r = c.r, g = c.g, b = c.b;
      // rock and old snow on the high crests
      if (S.rockline > 0 && i < S.ridged && look.snow < 0.5f) {
        float up = (HZ - S.rockline) - y + 5 * noise1(x * 0.3f, 3 + i);
        if (up > 0) {
          float k = clampf(up / 6, 0, 1);
          r = lerp(r, rr, k), g = lerp(g, rg, k), b = lerp(b, rb, k);
          bool cold = look.month <= 6 || look.month >= 11;
          if (up > (cold ? 3 : 12) && noise2(x * 0.35f, y * 0.5f, 23 + i) > (cold ? 0.38f : 0.63f))
            r = 236 * L.lr, g = 240 * L.lg, b = 246 * L.lb;
        }
      }
      if (fall && look.snow < 0.3f && i >= 1) {   // hardwood, larch or aspen turning
        float n = noise2(x * 0.16f + i * 7, y * 0.34f, 57 + i);
        if (n > 1 - fall_k) {
          float fr, fg, fb;
          lit_rgb(L, S.fall, 1, fr, fg, fb);
          float k = clampf((n - (1 - fall_k)) * 4, 0, 0.62f);
          r = lerp(r, fr, k), g = lerp(g, fg, k), b = lerp(b, fb, k);
        }
      }
      // light on the slope facing the sun, timber texture on the nearer ridges
      float k = 1;
      if (depth < 7 && x > 1 && x < W - 2) {
        int slope = crest[i][x + 2] - crest[i][x - 2];
        k += clampf(slope * sun_side * 0.03f, -0.09f, 0.09f) * (1 - L.dark) * (1 - look.cover * 0.7f) * (1 - depth / 7.0f);
      }
      if (i >= 2) {   // stands of timber, coarse on the far ridges and finer close in
        float stand = noise2(x * (0.10f + i * 0.03f) + i * 9, y * (0.30f + i * 0.05f), 33 + i);
        if (look.snow > 0.3f) k *= lerp(1.0f, i >= 4 ? 0.70f : 0.88f, smooth(0.48f, 0.70f, stand) * look.snow * (i >= 3));
        else k *= 1 - (i == 2 ? 0.06f : 0.10f) * smooth(0.40f, 0.62f, stand);
        if (i >= 4 && (hash2(x, y * 3 + i) & 7) == 0) k *= 0.90f;
      }
      float f = c.f;
      if (i < NL - 1) f += (1 - f) * clampf((y - (HZ + S.base[i] - S.amp[i] * 0.4f)) / 34.0f, 0, 1) * 0.36f;   // mist in the valleys
      for (int q = 0; q < n_lakes; q++) {
        const Lake &l = lakes[q];
        if (l.layer != i || abs(x - l.x) > l.rx || abs(y - l.y) > l.ry) continue;
        float ex = (float) (x - l.x) / l.rx, ey = (float) (y - l.y) / (l.ry + 0.5f);
        if (ex * ex + ey * ey > 1) continue;
        if (look.snow > 0.4f) r = 236 * L.lr, g = 240 * L.lg, b = 248 * L.lb;   // frozen and snowed over
        else r = wr, g = wg, b = wb;
        k = 1;
      }
      px::buf[y * W + x] = rgbi((int) lerp(r * k, look.hzr, f), (int) lerp(g * k, look.hzg, f), (int) lerp(b * k, look.hzb, f));
    }
  }
}

// ---- the cab: timber in front, window frame, bearing scale, fire finder ---------------------------------------
inline void finish_scene() {
  const Light &L = look.L;
  uint16_t *save = px::buf;
  px::buf = back;
  // sun, moon, stars (behind everything: only drawn into the sky)
  int sx, sy;
  if (!L.night) {
    if (L.sun_el > -3 && sky_xy(L.sun_el, L.sun_az, look.head, 172, HZ, sx, sy)) {
      int lim = SH;
      if (sx >= 0 && sx < W) lim = crest[0][sx];
      draw_sun(L, sx, sy, look.redden, lim);
    }
  } else {
    draw_stars(L, HZ, 1 - clampf(look.smoke + look.aloft * 0.4f, 0, 0.9f));
  }
  if (L.moon_el > 0 && sky_xy(L.moon_el, L.moon_az, look.head, 172, HZ, sx, sy)) {
    int lim = SH;
    if (sx >= 0 && sx < W) lim = crest[0][sx];
    draw_moon(L, sx, sy, look.redden, lim);
  }
  // a dry storm cell on the horizon
  if (look.lightning) {
    float fl = 0.9f * L.l + 0.05f;
    int cx = 186, top = 30, base = crest[0][cx] - 12;
    for (int k = 0; k < 32; k++) {   // an anvil over a tower over a flat, dark base
      float x, y, rad, tone;
      if (k < 12) x = cx - 31 + k * 5.6f, y = top + 2 * hashf(k, 91), rad = 6.5f, tone = 1.0f;
      else if (k < 22) x = cx + (hashf(k, 91) - 0.5f) * 24, y = lerp(top + 4, base - 4, (k - 12) / 9.0f), rad = 9, tone = lerp(0.95f, 0.55f, (k - 12) / 9.0f);
      else x = cx - 24 + (k - 22) * 5.3f, y = base - 2, rad = 6, tone = 0.42f;
      puff(x, y, rad, (int) (236 * fl * tone), (int) (234 * fl * tone), (int) (240 * fl * tone), 0.9f);
    }
    for (int x = cx - 30; x < cx + 30; x++)
      for (int y = base; y < crest[0][std::max(0, std::min(W - 1, x))]; y++)
        if ((x * 3 + y) % 5 == 0) blend(x, y, (int) (120 * fl), (int) (124 * fl), (int) (136 * fl), 70);   // virga
  }
  // the near trees
  float hz_f = lay[NL - 1].f;
  for (int x = 0; x < W; x++)
    for (int y = std::max<int>(0, fore[x]); y < crest[NL - 1][x] + 4 && y < SILL; y++) {
      uint32_t h = hash2(x * 5, y);
      float k = 0.42f + 0.16f * ((h & 3) == 0);
      float r = ((look.st->near_c >> 16) & 255) * L.lr * k, g = ((look.st->near_c >> 8) & 255) * L.lg * k, b = (look.st->near_c & 255) * L.lb * k;
      bool top = y == fore[x] || (y - fore[x]) % 4 == 0;
      if (look.snow > 0.25f && top && (h & 8)) r = 232 * L.lr, g = 238 * L.lg, b = 246 * L.lb;
      back[y * W + x] = rgbi((int) lerp(r, look.hzr, hz_f * 0.5f), (int) lerp(g, look.hzg, hz_f * 0.5f), (int) lerp(b, look.hzb, hz_f * 0.5f));
    }
  // window frame
  float wl = 0.30f + 0.5f * L.l;
  uint16_t wood = rgbi((int) (64 * wl), (int) (50 * wl), (int) (38 * wl)), wood_d = rgbi((int) (40 * wl), (int) (31 * wl), (int) (24 * wl)),
           wood_l = rgbi((int) (92 * wl), (int) (74 * wl), (int) (56 * wl));
  px::rect(0, 0, W, WY0, wood_d);
  px::rect(0, 0, WX0, SH, wood), px::rect(WX1 + 1, 0, W - WX1 - 1, SH, wood);
  px::vline(WX0 - 1, WY0, SILL - WY0, wood_d), px::vline(WX1 + 1, WY0, SILL - WY0, wood_d);
  px::rect(0, SILL, W, SH - SILL, wood);
  px::hline(0, SILL, W, wood_l);
  px::hline(0, SILL + 5, W, wood_d);
  // bearing scale on the top beam
  uint16_t tick = px::hex(0xB8A888), card = px::hex(0xFFC860);
  int a0 = (int) floorf(look.head - 40), a1 = (int) ceilf(look.head + 40);
  for (int a = a0; a <= a1; a++) {
    int x = (int) lroundf(W / 2 + (a - look.head) * PPD);
    if (x < WX0 + 1 || x > WX1 - 1) continue;
    int deg = ((a % 360) + 360) % 360;
    if (deg % 5 == 0) px::vline(x, WY0 - (deg % 10 == 0 ? 3 : 2), deg % 10 == 0 ? 3 : 2, tick);
    if (deg % 45 == 0) {
      const char *nm = compass((float) deg);
      int w = tiny_width(nm);
      if (x - w / 2 > WX0 + 1 && x + w / 2 < WX1 - 1) tiny(x - w / 2, 1, nm, card);
    } else if (deg % 20 == 0) {
      char b[6];
      snprintf(b, sizeof b, "%d", deg);
      int w = tiny_width(b);
      if (x - w / 2 > WX0 + 1 && x + w / 2 < WX1 - 1) tiny(x - w / 2, 1, b, tick);
    }
  }
  if (look.closed) {
    // the shutter, dropped part way; frost in the corners; snow on the sill
    for (int y = WY0; y < WY0 + 20; y++)
      for (int x = WX0; x <= WX1; x++) back[y * W + x] = (y - WY0) % 7 == 6 ? wood_d : ((x + (y - WY0) / 7 * 31) % 47 == 0 ? wood_d : wood);
    px::hline(WX0, WY0 + 20, WX1 - WX0 + 1, px::hex(0x0A0806));
    for (int k = 0; k < 420; k++) {
      int cx = hash2(k, 5) % 2 ? WX0 : WX1, cy = hash2(k, 6) % 2 ? WY0 + 21 : SILL - 1;
      float r = hashf(k, 7) * hashf(k, 8) * 30, a = hashf(k, 9) * PI / 2;
      int x = cx + (int) (cosf(a) * r) * (cx == WX0 ? 1 : -1), y = cy + (int) (sinf(a) * r) * (cy < 100 ? 1 : -1);
      blend(x, y, (int) (236 * wl + 40), (int) (242 * wl + 40), 255, 120);
    }
    px::rect(WX0, SILL - 2, WX1 - WX0 + 1, 3, lit(L, 0xECF0F8));
    // the fire finder under its canvas cover
    for (int i = -24; i <= 24; i++) {
      int hgt = (int) (15 * sqrtf(std::max(0.0f, 1 - (i * i) / 600.0f)) + 2);
      px::vline(W / 2 + i, SILL + 6 - hgt, hgt, i < -8 ? rgbi((int) (118 * wl), (int) (112 * wl), (int) (96 * wl)) : rgbi((int) (96 * wl), (int) (92 * wl), (int) (80 * wl)));
    }
  } else {
    // Osborne fire finder: the map table seen across the sill, its ring, the alidade and the two sights
    uint16_t brass = rgbi((int) (168 * wl), (int) (136 * wl), (int) (70 * wl)), iron = rgbi((int) (30 * wl), (int) (30 * wl), (int) (32 * wl)),
             paper = rgbi((int) (150 * wl), (int) (146 * wl), (int) (118 * wl)), ink = rgbi((int) (96 * wl), (int) (112 * wl), (int) (84 * wl));
    int fx = W / 2, fy = SILL - 6;
    for (int j = -7; j <= 7; j++)
      for (int i = -35; i <= 35; i++) {
        float d = (i * i) / (34.0f * 34.0f) + (j * j) / (6.0f * 6.0f);
        if (d > 1.12f) continue;
        uint16_t c = d > 0.86f ? iron : d > 0.70f ? brass : ((hash2(i / 3, j / 2) & 3) == 0 ? ink : paper);
        px::put(fx + i, fy + j, c);
      }
    px::rect(fx - 3, fy + 7, 7, 6, iron);
    px::line(fx - 31, fy + 1, fx + 31, fy - 1, iron);                                   // the alidade
    px::rect(fx - 33, fy - 11, 2, 13, iron), px::put(fx - 33, fy - 8, brass);            // rear sight with its peep
    px::rect(fx + 30, fy - 16, 1, 16, iron), px::rect(fx + 34, fy - 16, 1, 16, iron);   // front sight: a frame
    px::hline(fx + 30, fy - 16, 5, iron);
    px::vline(fx + 32, fy - 15, 14, brass);                                               // and its hair
    if (L.night) {   // the lookout's lamp
      px::rect(28, SILL - 8, 5, 8, iron);
      px::rect(29, SILL - 6, 3, 4, px::hex(0xFFD070));
    }
  }
  px::buf = save;
}
inline void scene_step() {
  if (restart) part = 0, restart = false;
  if (part == 0) set_crests();
  uint16_t *save = px::buf;
  px::buf = back;
  if (part < SLICES) far_rows(part * SH / SLICES, (part + 1) * SH / SLICES);
  px::buf = save;
  if (part == SLICES) {
    finish_scene();
    std::swap(scene, back);
    built = true;
  }
  part = (part + 1) % (SLICES + 1);
}
inline void build_now() {
  if (!ready) return;
  restart = false, part = 0;
  for (int i = 0; i < SLICES + 1; i++) scene_step();
}

// ---- what moves: smoke columns, a strike, snow, a raven ------------------------------------------------------------
inline void cpuff(float cx, float cy, float rad, int r, int g, int b, float alpha, const int16_t *clip) {
  int x0 = std::max(WX0, (int) (cx - rad)), x1 = std::min(WX1, (int) (cx + rad) + 1);
  int y0 = std::max(WY0 + (look.closed ? 21 : 0), (int) (cy - rad)), y1 = (int) (cy + rad) + 1;
  float inv = 1.0f / (rad * rad);
  for (int x = x0; x <= x1; x++) {
    int lim = std::min<int>(y1, clip[x] - 1);
    for (int y = y0; y <= lim; y++) {
      float d = ((x - cx) * (x - cx) + (y - cy) * (y - cy)) * inv;
      if (d >= 1) continue;
      float k = 1 - d;
      blend(x, y, r, g, b, (int) (alpha * 256 * k * (2 - k)));
    }
  }
}
inline void draw_columns() {
  const Light &L = look.L;
  static const int NP = 26;
  float phase = t_s * 0.022f * NP;
  int id0 = (int) floorf(phase);
  float s0 = phase - id0;
  for (int ci = n_cols - 1; ci >= 0; ci--) {
    const Column &c = cols[ci];
    int xi = std::max(0, std::min(W - 1, (int) c.x));
    float base = crest[c.layer][xi] + 2;
    const int16_t *clip = clipy[c.layer];
    float pyro = smooth(300, 20000, c.act);   // big fires run darker at the base
    if (L.dark > 0.3f) cpuff(c.x, base - 1, 6 + c.h * 0.16f, 255, 120, 30, 0.75f * L.dark, clip);
    for (int k = NP - 1; k >= 0; k--) {
      float s = (k + s0) / NP;
      int id = id0 - k;
      float rise = 1 - (1 - s) * (1 - s);
      float y = base - c.h * rise;
      float x = c.x + c.cross * c.h * 1.1f * s * s + sinf(s * 7 + id * 1.7f) * c.h * 0.035f + (hashf(id, ci + 3) - 0.5f) * c.h * 0.10f * s;
      float rad = std::max(1.6f, c.h * (0.06f + 0.24f * s) * (0.85f + 0.3f * hashf(id, ci + 9)));
      float a = std::min(1.0f, s * 9) * (1 - smooth(0.62f, 1.0f, s)) * 0.80f;
      float tone = hashf(id, ci + 13) * 0.14f;
      float r = lerp(lerp(150, 96, pyro), 222, s) * (1 - tone), g = lerp(lerp(138, 82, pyro), 218, s) * (1 - tone), b = lerp(lerp(126, 72, pyro), 214, s) * (1 - tone);
      r *= L.lr, g *= L.lg, b *= L.lb;
      if (L.dark > 0.3f) {   // lit from below by the fire
        float u = (1 - s) * (1 - s) * (1 - s) * L.dark;
        r += 210 * u, g += 86 * u, b += 20 * u;
      }
      r = lerp(r, look.hzr, hazef(c.dist) * 0.55f), g = lerp(g, look.hzg, hazef(c.dist) * 0.55f), b = lerp(b, look.hzb, hazef(c.dist) * 0.55f);
      cpuff(x, y, rad, (int) r, (int) g, (int) b, a, clip);
    }
  }
  if (n_cols && !look.closed) {   // the call: bearing and distance beside the nearest smoke
    const Column &c = cols[0];
    char b[32];
    snprintf(b, sizeof b, "SMOKE %d* %d MI", ((int) lroundf(c.brg) % 360 + 360) % 360, (int) lroundf(c.dist / 1.609f));
    int w = px::text_width(b);
    int xi = std::max(0, std::min(W - 1, (int) c.x));
    int top = (int) (crest[c.layer][xi] - c.h) - 14;
    int ty = std::max(WY0 + 4, std::min(top, HZ - 30));
    int cx = std::max(WX0 + 5 + w / 2, std::min(WX1 - 5 - w / 2, (int) (c.x + c.cross * c.h * 0.5f)));
    px::label(cx, ty, b, px::hex(0xFFD9A0));
  }
}
struct Flake {
  float x, y, sp;
};
inline Flake flakes[60];
inline float strike_t = 6, strike_age = 9;
inline int strike_seed = 1;
inline float bird_t = 20;
inline void weather(float dt) {
  const Light &L = look.L;
  if (look.lightning) {
    strike_t -= dt, strike_age += dt;
    if (strike_t <= 0) strike_t = px::frange(8, 17), strike_age = 0, strike_seed = px::rnd() & 0xFFFF;
    if (strike_age < 0.9f) {
      int a = (int) (256 * (strike_age < 0.25f ? 1.0f : 1 - (strike_age - 0.25f) / 0.65f));
      int x = 186 + (strike_seed % 30) - 15, y = 58;
      int end = crest[0][std::max(0, std::min(W - 1, x))];
      for (; y < end; y++) {
        x += (int) (hash2(y, strike_seed) % 3) - 1;
        blend(x, y, 255, 250, 235, a);
      }
    }
  }
  if (look.precip == 2) {
    for (auto &f : flakes) {
      if (f.sp <= 0) f.x = px::frange(WX0, WX1), f.y = px::frange(WY0, SILL), f.sp = px::frange(7, 13);
      f.y += f.sp * dt, f.x += look.cross * 9 * dt;
      if (f.y >= SILL - 1) f.y = WY0 + (look.closed ? 21 : 0), f.x = px::frange(WX0, WX1);
      if (f.x < WX0) f.x += WX1 - WX0;
      if (f.x > WX1) f.x -= WX1 - WX0;
      if (f.y > WY0 + (look.closed ? 21 : 0)) blend((int) f.x, (int) f.y, 240, 244, 250, (int) (200 * (0.4f + 0.6f * L.l)));
    }
  }
  // a raven on the wind, now and then
  if (!L.night && look.precip == 0) {
    bird_t -= dt;
    if (bird_t < -60) bird_t = px::frange(25, 60);
    if (bird_t <= 0) {
      float u = -bird_t;   // seconds into the pass
      int x = WX0 + (int) (u * 4.2f), y = 44 + (int) (sinf(u * 0.35f) * 9);
      if (x < WX1 - 3 && y > WY0 + (look.closed ? 22 : 1)) {
        uint16_t c = px::hex(0x14161A);
        int flap = ((int) (u * 0.8f)) & 1;
        px::put(x, y, c), px::put(x - 1, y - flap, c), px::put(x + 1, y - flap, c), px::put(x - 2, y - 1 + flap, c), px::put(x + 2, y - 1 + flap, c);
      }
    }
  }
}

// ---- the strip ----------------------------------------------------------------------------------------------------
static const char *const DANGER[] = {"LOW", "MODERATE", "HIGH", "VERY HIGH", "EXTREME"};
static const uint32_t DANGER_C[] = {0x5CC46A, 0x6AA8E8, 0xF2D24A, 0xF59A3A, 0xF0584A};
inline const char *aqi_word(float aqi) {
  return aqi <= 50 ? "GOOD" : aqi <= 100 ? "MODERATE" : aqi <= 150 ? "USG" : aqi <= 200 ? "UNHEALTHY" : aqi <= 300 ? "VERY UNHEALTHY" : "HAZARDOUS";
}
inline uint16_t aqi_colour(float aqi) {
  return px::hex(aqi <= 50 ? 0x5CC46A : aqi <= 100 ? 0xF2D24A : aqi <= 150 ? 0xF59A3A : aqi <= 200 ? 0xF0584A : aqi <= 300 ? 0xB06AD0 : 0xB04A60);
}
inline void fire_text(const Fire &f, char *b, size_t n, bool with_brg) {
  char ac[16], ct[12] = "";
  commas((long) lroundf(f.acres), ac, sizeof ac);
  if (!std::isnan(f.cont)) snprintf(ct, sizeof ct, " %d%%", (int) lroundf(f.cont));
  if (with_brg) snprintf(b, n, "%d* %d MI %s AC%s", ((int) lroundf(f.brg) % 360 + 360) % 360, (int) lroundf(f.dist / 1.609f), ac, ct);
  else snprintf(b, n, "%s AC%s", ac, ct);
}
inline void draw_strip(Region *p) {
  int right = strip_begin(clock_ok, clock_h, clock_m);
  uint16_t white = px::hex(C_WHITE), dim = px::hex(C_DIM), faint = px::hex(C_FAINT);
  char b[72];
  int y = SH + 4;
  if (!p) {
    px::text(3, y, rx_ms ? "NO DATA" : "WAITING FOR PC", dim);
    return;
  }
  int x = fit(3, y, p->name.c_str(), white, right - 4);
  if (p->closed) fit_right(x + 8, y, "SEASON CLOSED", px::hex(0x9FC4E8), right - 4);
  y += 10;
  // air: AQI, PM2.5 and how far the eye carries
  if (!std::isnan(p->aqi)) {
    snprintf(b, sizeof b, "AQI %d %s", (int) lroundf(p->aqi), aqi_word(p->aqi));
    x = fit(3, y, b, aqi_colour(p->aqi), 150);
  }
  if (!std::isnan(p->vis)) {
    float mi = p->vis / 1.609f;
    if (mi < 3) snprintf(b, sizeof b, "VIS %.1f MI EST", mi);
    else snprintf(b, sizeof b, "VIS %d MI EST", (int) lroundf(std::min(150.0f, mi)));
    fit_right(x + 8, y, b, dim);
  }
  y += 9;
  // fire danger and wind
  x = 3;
  if (p->danger >= 0 && p->danger <= 4) {
    snprintf(b, sizeof b, "DANGER %s %s", DANGER[p->danger], p->dsrc == 'F' ? "FWI" : "EST");
    x = fit(3, y, b, px::hex(DANGER_C[p->danger]), 150);
  }
  if (!std::isnan(p->wind)) {
    int w = (int) lroundf(p->wind * MPH), g = (int) lroundf(nz(p->gust, p->wind) * MPH);
    if (g > w + 4) snprintf(b, sizeof b, "%s %d G%d MPH", std::isnan(p->wdir) ? "" : compass(p->wdir), w, g);
    else snprintf(b, sizeof b, "WIND %s %d MPH", std::isnan(p->wdir) ? "" : compass(p->wdir), w);
    fit_right(x + 8, y, b, dim);
  }
  y += 9;
  // the nearest fire
  if (!p->fires.empty() && p->fires[0].dist <= 240) {
    const Fire &f = p->fires[0];
    fire_text(f, b, sizeof b, true);
    int w = px::text_width(b);
    px::text(W - 3 - w, y, b, px::hex(0xFFB878));
    fit(3, y, f.name.c_str(), px::hex(0xFFD9A0), W - 3 - w - 6);
  } else {
    px::text(3, y, "NO FIRE WITHIN 150 MI", dim);
    if (p->lightning) fit_right(140, y, p->lightning == 2 ? "DRY LIGHTNING" : "THUNDERSTORM", px::hex(0xF2D24A));
    else if (!std::isnan(p->rain_days) && !p->closed) {
      snprintf(b, sizeof b, "RAIN %dD AGO", (int) p->rain_days);
      fit_right(140, y, p->rain_days < 1 ? "RAIN TODAY" : b, faint);
    }
  }
  y += 9;
  // burning nationally
  if (!std::isnan(us_fires)) {
    char ac[16];
    commas((long) nz(us_acres, 0), ac, sizeof ac);
    snprintf(b, sizeof b, "US %d FIRES %s AC", (int) us_fires, ac);
    x = fit(3, y, b, dim, 180);
    if (!std::isnan(ca_fires)) {
      snprintf(b, sizeof b, "CANADA %d", (int) ca_fires);
      fit_right(x + 8, y, b, faint);
    }
  }
}

// ---- map of fires and smoke ----------------------------------------------------------------------------------------
inline MapView map_view(const Region &r) {
  MapView v;
  v.lon0 = r.lon, v.lat0 = r.lat, v.ppd = (H - 34) / (2 * MAP_SPAN);
  v.cx = W / 2, v.cy = 12 + (H - 34) / 2, v.x0 = 0, v.y0 = 12, v.x1 = W - 1, v.y1 = H - 23;
  return v;
}
inline uint16_t fire_colour(const Fire &f) {
  float c = nz(f.cont, 0);
  return px::hex(c >= 90 ? 0xC8B070 : c >= 50 ? 0xF2B84A : 0xFF6A3A);
}
inline void build_map() {
  Region *p = selected();
  if (!mapbg) mapbg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  if (!mapbg) return;
  uint16_t *save = px::buf;
  px::buf = mapbg;
  px::fill(px::hex(0x08131F));
  if (p) {
    MapView v = map_view(*p);
    // smoke first: a stipple that thickens with density
    float span_lon = MAP_SPAN * (W / 2.0f) / ((H - 34) / 2.0f) / cosf(p->lat * DEG);
    for (int y = v.y0; y <= v.y1; y++)
      for (int x = 0; x < W; x++) {
        float lon = p->lon + (x - v.cx) / v.kx(), lat = p->lat - (y - v.cy) / v.ppd;
        int gx = (int) ((lon - (p->lon - span_lon)) / (2 * span_lon) * SMC), gy = (int) (((p->lat + MAP_SPAN) - lat) / (2 * MAP_SPAN) * SMC);
        if (gx < 0 || gy < 0 || gx >= SMC || gy >= SMC) continue;
        int d = p->smoke[gy * SMC + gx];
        if (!d) continue;
        bool on = d == 1 ? ((x + y) % 4 == 0 && (x - y) % 2 == 0) : d == 2 ? ((x + y) % 2 == 0) : true;
        if (on) mapbg[y * W + x] = px::hex(d == 3 ? 0x5A4A3C : 0x54483E);
      }
    int nruns = sizeof(LOOKOUT_RUNS) / sizeof(LOOKOUT_RUNS[0]) / 3;
    draw_runs(v, LOOKOUT_PTS, LOOKOUT_RUNS, nruns, 1, px::hex(0x2C4A60));
    draw_runs(v, LOOKOUT_PTS, LOOKOUT_RUNS, nruns, 0, px::hex(0x4F8A78));
  }
  px::buf = save;
  map_dirty = false;
}
inline void draw_map() {
  if (map_dirty) build_map();
  if (mapbg) memcpy(px::buf, mapbg, W * H * 2);
  else px::fill(px::hex(0x08131F));
  Region *p = selected();
  uint16_t white = px::hex(C_WHITE), dim = px::hex(0x8A9BB0), faint = px::hex(C_FAINT);
  px::rect(0, 0, W, 12, px::hex(0x0D1925));
  px::text(3, 2, "FIRES AND SMOKE", dim);
  px::rect(0, H - 22, W, 22, px::hex(0x0D1925));
  px::hline(0, H - 22, W, px::hex(0x233649));
  if (!p) return;
  fit_right(100, 2, p->name.c_str(), faint);
  MapView v = map_view(*p);
  // 100 mile ring and the way the window faces
  for (int a = 0; a < 120; a += 2) {
    float an = a * TWO_PI / 120, rr = 160.9f / 111.2f * v.ppd;
    int x = v.cx + (int) (sinf(an) * rr), y = v.cy - (int) (cosf(an) * rr);
    if (y > v.y0 && y < v.y1) px::put(x, y, px::hex(0x3A5870));
  }
  for (float da : {-40.0f, 40.0f})
    for (int k = 4; k < 26; k += 2)
      px::put(v.cx + (int) (sinf((p->head + da) * DEG) * k), v.cy - (int) (cosf((p->head + da) * DEG) * k), px::hex(0x6A7A8C));
  int shown = 0;
  for (int k = (int) p->fires.size() - 1; k >= 0; k--) {
    const Fire &f = p->fires[k];
    float fx, fy;
    v.xy(f.lon, f.lat, fx, fy);
    int x = (int) fx, y = (int) fy, r = f.acres >= 50000 ? 4 : f.acres >= 5000 ? 3 : f.acres >= 500 ? 2 : 1;
    if (x < 2 || x > W - 3 || y < v.y0 + 2 || y > v.y1 - 2) continue;
    shown++;
    px::disc(x, y, r + 1, px::hex(0x1A0A06));
    px::disc(x, y, r, fire_colour(f));
    if (k == 0) {
      for (int a = 0; a < 20; a++) px::put((int) (x + cosf(a * 0.314f) * (r + 4.5f)), (int) (y + sinf(a * 0.314f) * (r + 4.5f)), white);
      int w = px::text_width(f.name.c_str());
      if (w < 150) {
        int tx = std::max(2, std::min(W - 2 - w, x - w / 2)), ty = y - r - 14 > v.y0 ? y - r - 14 : y + r + 7;
        px::text(tx + 1, ty + 1, f.name.c_str(), px::hex(0x02060A)), px::text(tx, ty, f.name.c_str(), px::hex(0xFFD9A0));
      }
    }
  }
  for (int j = 0; j < 5; j++) px::hline(v.cx - j / 2, v.cy - 3 + j, 1 + (j / 2) * 2, white);   // the tower
  px::vline(v.cx, v.cy + 2, 3, white);
  char b[64];
  snprintf(b, sizeof b, "%d FIRES ON MAP", shown);
  px::text(3, H - 19, b, white);
  fit_right(120, H - 19, "RING 100 MI", faint);
  px::text(3, H - 9, "SMOKE", dim);
  static const char *const DN[] = {"LIGHT", "MEDIUM", "HEAVY"};
  int x = 40;
  for (int d = 1; d <= 3; d++) {
    for (int j = 0; j < 7; j++)
      for (int i = 0; i < 9; i++) {
        bool on = d == 1 ? ((i + j) % 4 == 0 && (i - j) % 2 == 0) : d == 2 ? ((i + j) % 2 == 0) : true;
        if (on) px::put(x + i, H - 9 + j, px::hex(d == 3 ? 0x8A705A : 0x80705E));
      }
    px::text(x + 12, H - 9, DN[d - 1], faint);
    x += 12 + px::text_width(DN[d - 1]) + 8;
  }
}

// ---- the largest fires --------------------------------------------------------------------------------------------------
inline void draw_list() {
  px::fill(px::hex(0x08131F));
  uint16_t white = px::hex(C_WHITE), dim = px::hex(0x8A9BB0), faint = px::hex(C_FAINT);
  px::text(3, 3, "LARGEST FIRES", dim);
  px::text(W - 3 - px::text_width("ACRES  CONT"), 3, "ACRES  CONT", faint);
  px::hline(0, 13, W, px::hex(0x233649));
  char b[48], ac[16];
  if (!n_big) px::text(3, 22, rx_ms ? "NONE REPORTED" : "WAITING FOR PC", dim);
  for (int i = 0; i < n_big; i++) {
    int y = 18 + i * 19;
    const Big &g = bigs[i];
    float c = nz(g.cont, 0);
    uint16_t fc = px::hex(c >= 90 ? 0xC8B070 : c >= 50 ? 0xF2B84A : 0xFF6A3A);
    px::rect(3, y, 2, 15, fc);
    if (std::isnan(g.cont)) snprintf(b, sizeof b, "--");
    else snprintf(b, sizeof b, "%d%%", (int) lroundf(g.cont));
    px::text(W - 3 - px::text_width(b), y, b, fc);
    commas((long) lroundf(g.acres), ac, sizeof ac);
    px::text(W - 36 - px::text_width(ac), y, ac, white);
    fit(9, y, g.name.c_str(), white, W - 36 - px::text_width(ac) - 6);
    px::text(9, y + 8, g.state.c_str(), faint);
    int bw = (int) (clampf(c / 100, 0, 1) * 150);   // containment bar
    px::rect(60, y + 10, 150, 2, px::hex(0x1A2A3A));
    px::rect(60, y + 10, bw, 2, fc);
  }
  px::rect(0, H - 22, W, 22, px::hex(0x0D1925));
  px::hline(0, H - 22, W, px::hex(0x233649));
  if (!std::isnan(us_fires)) {
    commas((long) nz(us_acres, 0), ac, sizeof ac);
    snprintf(b, sizeof b, "US %d FIRES OVER 100 AC", (int) us_fires);
    px::text(3, H - 19, b, white);
    snprintf(b, sizeof b, "%s AC BURNING OR HELD", ac);
    px::text(3, H - 9, b, dim);
  }
}

// ---- data from the PC ------------------------------------------------------------------------------------------
inline Region *find(const std::string &id) {
  for (auto &r : regions)
    if (r.id == id) return &r;
  return nullptr;
}
inline void select_changed() {
  update_look();
  for (auto &f : flakes) f.sp = 0;
  map_dirty = true;
  build_now();
}
inline void update(const std::string &data) {
  if (!ensure()) return;
  size_t pos = 0;
  static std::string f[36];
  bool got = false, sel_hit = false;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string::npos) end = data.size();
    std::string line = data.substr(pos, end - pos);
    pos = end + 1;
    int n = px::split(line, f, 36);
    if (n >= 6 && f[0] == "sky") {
      look.L.phase = nz(fnum(f[2]), 0.5f), us_fires = fnum(f[3]), us_acres = fnum(f[4]), ca_fires = fnum(f[5]);
      n_big = 0;
      got = true;
    } else if (n >= 6 && f[0] == "big") {
      int k = atoi(f[1].c_str());
      if (k >= 0 && k < 10) {
        bigs[k].name = f[2], bigs[k].state = f[3], bigs[k].acres = nz(fnum(f[4]), 0), bigs[k].cont = fnum(f[5]);
        n_big = std::max(n_big, k + 1);
      }
    } else if (n >= 31 && f[0] == "rg") {
      Region *p = find(f[1]);
      if (!p) {
        if (regions.size() >= 6) continue;
        regions.emplace_back();
        p = &regions.back();
        p->id = f[1];
      }
      p->name = f[2], p->kind = f[3].empty() ? 'M' : f[3][0];
      p->lat = fnum(f[4]), p->lon = fnum(f[5]), p->head = nz(fnum(f[6]), 250), p->sun_el = fnum(f[7]), p->sun_az = fnum(f[8]);
      p->moon_el = fnum(f[9]), p->moon_az = fnum(f[10]), p->month = atoi(f[11].c_str()), p->temp = fnum(f[12]);
      p->rh = fnum(f[13]), p->wind = fnum(f[14]), p->gust = fnum(f[15]), p->wdir = fnum(f[16]), p->cloud = fnum(f[17]);
      p->wcode = fnum(f[18]), p->vis = fnum(f[19]), p->pm = fnum(f[20]), p->aqi = fnum(f[21]), p->aloft = nz(fnum(f[22]), 0);
      p->danger = f[23].empty() ? -1 : atoi(f[23].c_str()), p->dsrc = f[24].empty() ? 'E' : f[24][0], p->fwi = fnum(f[25]);
      p->rain_days = fnum(f[26]), p->snow = fnum(f[27]), p->closed = f[28] == "1", p->lightning = atoi(f[29].c_str());
      p->in_range = atoi(f[30].c_str()), p->text = n > 31 ? f[31] : "";
      p->fires.clear();
      p->rx = esphome::millis();
      got = true;
      if (p->id == sel_id || regions.size() == 1) sel_hit = true;
    } else if (n >= 11 && f[0] == "fr") {
      Region *p = find(f[1]);
      if (p && p->fires.size() < 12) {
        Fire x;
        x.name = f[3], x.state = f[4], x.brg = nz(fnum(f[5]), 0), x.dist = nz(fnum(f[6]), 999), x.acres = nz(fnum(f[7]), 0);
        x.cont = fnum(f[8]), x.lat = nz(fnum(f[9]), 0), x.lon = nz(fnum(f[10]), 0);
        p->fires.push_back(x);
      }
    } else if (n >= 5 && f[0] == "sm") {
      Region *p = find(f[1]);
      if (p)
        for (int i = 0; i < SMC * SMC; i++) p->smoke[i] = i < (int) f[4].size() ? (uint8_t) std::max(0, std::min(3, f[4][i] - '0')) : 0;
    }
  }
  if (!got) return;
  bool first = rx_ms == 0;
  rx_ms = esphome::millis();
  if (first || sel_hit) {
    float head = look.head;
    char kd = look.kind;
    bool cl = look.closed;
    update_look();
    map_dirty = true;
    if (first || head != look.head || kd != look.kind || cl != look.closed) built = false;   // rebuilt over the next frames, a slice each
    restart = true;
  }
}
inline void set_time(bool valid, int h, int m) { clock_ok = valid, clock_h = h, clock_m = m; }

inline void select_step(int d) {
  if (regions.empty()) return;
  int n = (int) regions.size();
  sel_id = regions[(sel_index() + d + n) % n].id;
  select_changed();
}
inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || e == px::HOLD) return;
  if (e == px::SWIPE_UP) view = std::min(2, view + 1);
  else if (e == px::SWIPE_DOWN) view = std::max(0, view - 1);
  else if (e == px::TAP || e == px::SWIPE_LEFT) select_step(1);
  else if (e == px::SWIPE_RIGHT) select_step(-1);
}

// ---- entry points ------------------------------------------------------------------------------------------------
// Nothing is allocated at boot. The scene buffers come from PSRAM the first time a frame is drawn or data
// arrives, and every pointer is checked: with no memory the firmware idles instead of crashing.
inline void init() {}
inline bool ensure() {
  if (ready) return true;
  if (!px::buf || !px::prev) return false;
  auto ps = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); };
  if (!scene) scene = (uint16_t *) ps(W * SH * 2);
  if (!back) back = (uint16_t *) ps(W * SH * 2);
  if (!scene || !back) return false;
  memset(scene, 0, W * SH * 2);
  memset(back, 0, W * SH * 2);
  ready = true;
  update_look();
  restart = true, built = false;
  last_ms = esphome::millis();
  return true;
}
inline Stat stat;
inline void frame() {
  if (!ensure()) return;
  uint32_t t0 = esphome::micros();
  uint32_t now = esphome::millis();
  float dt = clampf((now - last_ms) / 1000.0f, 0.0f, 0.25f);
  last_ms = now;
  frame_no++;
  t_s += dt;
  handle_touch();
  if (rx_ms && now - rx_ms > 3 * 3600000u) regions.clear(), rx_ms = 0, n_big = 0, us_fires = NAN, select_changed();
  if (view == 1) {
    draw_map();
  } else if (view == 2) {
    draw_list();
  } else {
    if (part == 0 && frame_no % 5 == 0) update_look();
    cloud_x += dt * (0.25f + look.wind * 0.05f) * (look.cross >= 0 ? -1 : 1);   // a few pixels a minute
    if (frame_no % 3 == 0 || restart || !built) scene_step();
    memcpy(px::buf, scene, W * SH * 2);
    if (built) draw_columns(), weather(dt);
    draw_strip(selected());
  }
  px::present();
  stat.add("lookout", esphome::micros() - t0, now);
}

}  // namespace lookout

#pragma GCC pop_options
