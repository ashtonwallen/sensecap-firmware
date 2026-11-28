// Outpost, location 1: the bridge of the freighter MV Lantern Road. Included by outpost.h.
// A voyage of 8 real days per leg: departure (2 h), cruise, an asteroid field about half way (10 to 13 h),
// a course correction burn (30 min), a hail from a passing ship (36 min), approach (17 h), docking (30 min),
// a day in port, then the next procedurally named station. All of it is a function of the clock.
#pragma once

namespace outpost {

// Window frame with depth: a dark recess, a lit top edge and a shadowed bottom edge.
inline void bezel(R r, uint16_t hi, uint16_t mid, uint16_t lo) {
  px::rect(r.x - 3, r.y - 3, r.w + 6, 3, mid), px::rect(r.x - 3, r.y + r.h, r.w + 6, 3, mid);
  px::rect(r.x - 3, r.y, 3, r.h, mid), px::rect(r.x + r.w, r.y, 3, r.h, mid);
  px::hline(r.x - 3, r.y - 3, r.w + 6, hi), px::vline(r.x - 3, r.y - 3, r.h + 6, hi);
  px::hline(r.x - 3, r.y + r.h + 2, r.w + 6, lo), px::vline(r.x + r.w + 2, r.y - 3, r.h + 6, lo);
  px::hline(r.x - 1, r.y - 1, r.w + 2, lo), px::vline(r.x - 1, r.y - 1, r.h + 2, lo);
  px::hline(r.x - 1, r.y + r.h, r.w + 2, hi), px::vline(r.x + r.w, r.y - 1, r.h + 2, hi);
}
// Faint diagonal sheen on the glass.
inline void sheen(R r, int at, int k = 2) {
  clip(r);
  for (int j = 0; j < r.h; j++) {
    int x = r.x + at + (r.h - j) / 2;
    crect_mix(x, r.y + j, 9, 1, 0xFFFF, k), crect_mix(x + 14, r.y + j, 3, 1, 0xFFFF, k);
  }
  unclip();
}

namespace bridge {

static const Pal PAL = {px::hex(0x0C0A07), px::hex(0x17130D), px::hex(0x3B2F1E), px::hex(0x94733F),
                        px::hex(0xF3DDB0), px::hex(0xFFB03A), px::hex(0x7A5318), px::hex(0xE5593A)};
static const double LEG = 8 * 86400.0;
enum Phase { DEPART, CRUISE, FIELD, BURN, HAIL, APPROACH, DOCK, PORT };
static const char *const PHASE[] = {"DEPARTURE", "CRUISE", "ASTEROID FIELD", "COURSE BURN", "HAIL", "APPROACH", "DOCKING", "IN PORT"};

struct Voy {
  int k;
  float h, f0, f1, burn, hail, p, vel, dist, vmax;
  double pd;
  int phase;
};
inline Voy voy_at(double t) {
  Voy v;
  double x = (t - E0) / LEG, fl = floor(x);
  v.k = (int) fl;
  double hd = (x - fl) * 192.0;
  v.h = (float) hd;
  uint32_t k = (uint32_t) v.k;
  v.f0 = 84 + hf(k, 11) * 10, v.f1 = v.f0 + 10 + hf(k, 12) * 3;
  v.burn = v.f1 + 14 + hf(k, 13) * 8, v.hail = v.burn + 6 + hf(k, 14) * 10;
  v.dist = 120 + hf(k, 15) * 360;                        // million km
  v.vmax = v.dist * 1e6f / (167.4f * 3600 * 0.96f);      // km/s on the cruise
  if (v.h < 2) v.phase = DEPART;
  else if (v.h >= 168) v.phase = PORT;
  else if (v.h >= 167.5f) v.phase = DOCK;
  else if (v.h >= 150) v.phase = APPROACH;
  else if (v.h >= v.f0 && v.h < v.f1) v.phase = FIELD;
  else if (v.h >= v.burn && v.h < v.burn + 0.5f) v.phase = BURN;
  else if (v.h >= v.hail && v.h < v.hail + 0.6f) v.phase = HAIL;
  else v.phase = CRUISE;
  // Distance run: gentle start and stop (4% of the trip each), steady in between.
  double q = (hd - 0.3) / (167.7 - 0.3), a = 0.04;
  q = q < 0 ? 0 : (q > 1 ? 1 : q);
  if (q < a) v.pd = q * q / (2 * a * (1 - a)), v.vel = (float) (q / a);
  else if (q > 1 - a) v.pd = 1 - (1 - q) * (1 - q) / (2 * a * (1 - a)), v.vel = (float) ((1 - q) / a);
  else v.pd = (q - a / 2) / (1 - a), v.vel = 1;
  v.p = (float) v.pd;
  return v;
}
inline const char *station(int n) {
  static const char *const A[] = {"VES", "TAR", "KOR", "AN", "MER", "HAL", "OS", "IL", "BRY", "CAS", "DUN", "EL", "FEN",
                                  "GAR", "LOR", "NAV", "ORR", "PEL", "QUIL", "RHO", "SOL", "THA", "UL", "VAN", "WREN", "YAR"};
  static const char *const B[] = {"PER", "N", "OLYN", "SELM", "IDA", "CYON", "TRA", "LEN", "A", "IS", "ARD", "OW", "ETH", "IUM", "AX", "ORA"};
  static const char *const S[] = {" HOLD", " GATE", " STN", " REACH", " DEPOT", " YARD", " RELAY", " HIGH"};
  uint32_t h = h2((uint32_t) n, 77);
  if ((h >> 20) % 9 == 0) return F("PORT %s%s", A[h % 26], B[(h >> 8) % 16]);
  return F("%s%s%s", A[h % 26], B[(h >> 8) % 16], S[(h >> 14) % 8]);
}
inline const char *ship_name(int k) {
  static const char *const A[] = {"CASIDA", "TERN", "OLWEN", "BRIAR", "MARLOW", "SABLE", "ISOLDE", "CORRIE", "PELHAM", "WICK"};
  static const char *const B[] = {"STAR", "TRADER", "ROSE", "RUN", "LIGHT", "VENTURE"};
  uint32_t h = h2((uint32_t) k, 91);
  return F("MV %s %s", A[h % 10], B[(h >> 8) % 6]);
}
// Small strikes while in the field: eight a leg; each knocks the shield down for a while and scuffs the hull.
inline float impact_t(const Voy &v, int i) { return v.f0 + (v.f1 - v.f0) * (i + 0.15f + 0.7f * hf((uint32_t) v.k * 16 + i, 31)) / 8; }
inline float shield(const Voy &v) {
  if (v.h < v.f0 - 0.2f || v.h > v.f1 + 0.2f) return -1;  // standby
  float s = 100;
  for (int i = 0; i < 8; i++) {
    float dt = (v.h - impact_t(v, i)) * 3600;
    if (dt > 0) s -= (8 + 10 * hf((uint32_t) v.k * 16 + i, 32)) * expf(-dt / 900);
  }
  return clampf(s, 0, 100);
}
inline float hull(const Voy &v) {
  float d = 0;
  for (int i = 0; i < 8; i++)
    if (v.h > impact_t(v, i)) d += 0.05f + 0.1f * hf((uint32_t) v.k * 16 + i, 33);
  if (v.h > 170) d *= 1 - smooth(170, 186, v.h);  // made good in port
  return 100 - 0.4f - d;
}
inline float cargo_of(int k) { return 55 + 40 * hf((uint32_t) k, 41); }
inline float cargo(const Voy &v) {
  if (v.h < 168.5f) return cargo_of(v.k);
  if (v.h < 179) return lerp(cargo_of(v.k), 8, smooth(168.5f, 179, v.h));
  return lerp(8, cargo_of(v.k + 1), smooth(180, 191, v.h));
}
inline float reactor_sim(const Voy &v, double t) {
  float r = 58 + 5 * wander(t, 1300, 3);
  if (v.phase == PORT) r = 17 + 2 * wander(t, 900, 3);
  r += 26 * trap(v.h, 0.2f, 0.5f, 6.5f, 7.2f);                      // getting under way
  r += 24 * trap(v.h, 160.5f, 161, 167.2f, 167.6f);                 // slowing for the station
  r += 22 * trap(v.h, v.burn, v.burn + 0.05f, v.burn + 0.45f, v.burn + 0.5f);
  if (v.phase == FIELD) r += 9;                                     // shields
  return clampf(r, 5, 100);
}

// ---- nav plot ---------------------------------------------------------------------------------------
inline void st_xy(int n, R r, float &x, float &y) {
  static const float COL[4] = {0.10f, 0.74f, 0.30f, 0.56f};  // neighbours on the route are never close on the chart
  float fx = COL[n & 3] + 0.14f * hf((uint32_t) n, 21);
  x = r.x + fx * r.w, y = r.y + (0.2f + 0.6f * hf((uint32_t) n, 22)) * r.h;
}
inline void route_xy(int k, R r, float q, float &x, float &y) {
  float ax, ay, bx, by;
  st_xy(k, r, ax, ay), st_xy(k + 1, r, bx, by);
  float mx = (ax + bx) / 2, my = (ay + by) / 2 + (hf((uint32_t) k, 23) - 0.5f) * r.h * 0.5f;
  my = clampf(my, r.y + 6.0f, r.y + r.h - 7.0f);
  float u = 1 - q;
  x = u * u * ax + 2 * u * q * mx + q * q * bx, y = u * u * ay + 2 * u * q * my + q * q * by;
}
inline void node(int n, int other, R r, bool big, uint16_t c, uint16_t tc) {
  float x, y, ox, oy;
  st_xy(n, r, x, y), st_xy(other, r, ox, oy);
  int ix = (int) x, iy = (int) y;
  px::rect(ix - 2, iy - 2, 5, 5, c), px::rect(ix - 1, iy - 1, 3, 3, P.bg);
  const char *s = station(n);
  int w = big ? px::text_width(s) : tiny_w(s);
  int tx = clampi(ix - w / 2, r.x + 2, r.x + r.w - w - 2);
  bool up = y < oy ? iy - (big ? 12 : 9) > r.y : iy + (big ? 13 : 10) >= r.y + r.h;  // on the side away from the route
  int ty = up ? iy - (big ? 12 : 9) : iy + 5;
  if (big) txt(tx, ty, s, tc);
  else tiny(tx, ty, s, tc);
}
inline void nav_plot(R r, const Voy &v, bool big) {
  for (int i = 0; i < (big ? 26 : 9); i++)  // chart stars
    px::put(r.x + 2 + (int) (hf(i, 51) * (r.w - 4)), r.y + 2 + (int) (hf(i, 52) * (r.h - 4)), i % 4 == 0 ? P.dim : P.line);
  grid(r.x, r.y, r.w, r.h, big ? 8 : 4, big ? 4 : 3, blend(P.bg, P.line, 14));
  float x, y;
  if (big)
    for (int i = 0; i <= 60; i += 2) route_xy(v.k - 1, r, i / 60.0f, x, y), px::put((int) x, (int) y, P.line);
  int n = big ? 110 : 60;
  for (int i = 0; i <= n; i++) {
    float q = i / (float) n;
    route_xy(v.k, r, q, x, y);
    if (q <= v.p) px::put((int) x, (int) y, P.acc);
    else if (i % 3 == 0) px::put((int) x, (int) y, P.dim);
  }
  float qa = (v.f0 - 0.3f) / 167.4f, qb = (v.f1 - 0.3f) / 167.4f;  // the field, drawn as scattered rock
  for (int i = 0; i < (big ? 22 : 10); i++) {
    route_xy(v.k, r, lerp(qa, qb, hf(i, 53 + v.k)), x, y);
    int rx = (int) (x + (hf(i, 54 + v.k) - 0.5f) * (big ? 22 : 12)), ry = (int) (y + (hf(i, 55 + v.k) - 0.5f) * (big ? 18 : 10));
    if (rx > r.x && rx < r.x + r.w - 1 && ry > r.y && ry < r.y + r.h - 1) px::put(rx, ry, P.acc2);
  }
  node(v.k, v.k + 1, r, big, P.dim, P.dim), node(v.k + 1, v.k, r, big, P.text, P.text);
  route_xy(v.k, r, v.p, x, y);
  int ix = (int) lroundf(x), iy = (int) lroundf(y);
  px::rect(ix - 1, iy - 3, 3, 7, P.bg), px::rect(ix - 3, iy - 1, 7, 3, P.bg);
  px::rect(ix, iy - 2, 1, 5, P.acc), px::rect(ix - 2, iy, 5, 1, P.acc), px::rect(ix - 1, iy - 1, 3, 3, P.acc);
}

// ---- the forward window -----------------------------------------------------------------------------
inline uint8_t *neb = nullptr;  // soft cloud, 64 x 40
static const int NBW = 64, NBH = 40;
inline bool prep() {
  if (!neb) neb = (uint8_t *) heap_caps_malloc(NBW * NBH, MALLOC_CAP_SPIRAM);
  if (!neb) return false;
  for (int y = 0; y < NBH; y++)
    for (int x = 0; x < NBW; x++) {
      float u = (x - NBW / 2) / (NBW / 2.0f), w = (y - NBH / 2) / (NBH / 2.0f);
      float n = 0.5f + 0.5f * vnoise(x / 9.0, 61 + y / 7) * 0.5f + 0.25f * vnoise(x / 4.0 + y / 5.0, 62) + 0.3f * vnoise(y / 8.0 + x / 16.0, 63);
      float fall = clampf(1 - (u * u + w * w), 0, 1);
      neb[y * NBW + x] = (uint8_t) clampf(255 * n * fall * fall, 0, 255);
    }
  return true;
}
inline void planet(float cx, float cy, float rp, RGB base, RGB band) {
  int y0 = std::max(ky0, (int) (cy - rp)), y1 = std::min(ky1 - 1, (int) (cy + rp));
  float inv = 1 / rp;
  for (int y = y0; y <= y1; y++) {
    float ny = (y - cy) * inv, q = 1 - ny * ny;
    if (q <= 0) continue;
    float hw = sqrtf(q) * rp;
    int x0 = std::max(kx0, (int) (cx - hw)), x1 = std::min(kx1 - 1, (int) (cx + hw));
    float bn = 0.5f + 0.5f * vnoise(ny * 5.0 + 9, 71);
    RGB c = mix3(base, band, bn);
    for (int x = x0; x <= x1; x++) {
      float nx = (x - cx) * inv, nz = sqrtf(std::max(0.0f, q - nx * nx));
      float lam = -0.62f * nx - 0.42f * ny + 0.66f * nz;
      float s = 0.05f + 0.95f * clampf(lam * 1.25f, 0, 1);
      if (nz < 0.25f) s += 0.18f * (0.25f - nz) * 4 * clampf(lam + 0.4f, 0, 1);  // thin air at the limb
      px::buf[y * W + x] = rgbi((int) (c.r * s), (int) (c.g * s), (int) (c.b * s));
    }
  }
}
inline void rock(float x, float y, float rad, uint32_t seed) {
  uint16_t lit = px::hex(0x8C8072), mid = px::hex(0x5A5148), dark = px::hex(0x2A2622);
  int r = (int) rad;
  if (r < 1) {
    splat(x, y, 90, 84, 76);
    return;
  }
  int ix = (int) x, iy = (int) y;
  cdisc(ix + 1, iy + 1, r, dark);
  cdisc(ix, iy, r, mid);
  if (r >= 2) {
    cdisc(ix + (int) ((hf(seed, 1) - 0.5f) * r), iy + (int) (hf(seed, 2) * r * 0.6f), r * 2 / 3, mid);
    cdisc(ix - r / 3, iy - r / 3, r / 2, lit);
    if (r >= 4) cdisc(ix + r / 3, iy + r / 4, r / 5, dark);
  }
}
inline void ellipse(float cx, float cy, float rx, float ry, uint16_t c, float a0 = 0, float a1 = TAU) {
  int n = (int) (rx * 5) + 16;
  for (int i = 0; i <= n; i++) {
    float a = a0 + (a1 - a0) * i / n;
    cput((int) lroundf(cx + cosf(a) * rx), (int) lroundf(cy + sinf(a) * ry), c);
  }
}
// The station: a turning ring on a hub, seen a little from above. s is its size on screen (1 when docked).
inline void station_view(R r, float s, double t, bool port) {
  float cx = r.x + r.w * 0.40f, cy = r.y + r.h * 0.36f, rx = r.w * 0.30f * s, ry = rx * 0.30f;
  uint16_t st = px::hex(0x6E6A62), sd = px::hex(0x34322E), sl = px::hex(0xA9A294);
  float th = fract(t / 180.0) * TAU;  // one turn in three minutes
  if (rx < 3) {
    splat(cx, cy, 200, 190, 170);
    return;
  }
  for (int k = 0; k < 4; k++) {  // far half of the ring and its spokes first
    float a = th + k * PI / 2;
    if (sinf(a) < 0) cline((int) cx, (int) cy, (int) (cx + cosf(a) * rx), (int) (cy + sinf(a) * ry), sd);
  }
  for (float d = 0; d < 6 * s; d += 0.7f) ellipse(cx, cy - d, rx, ry, sd, PI, TAU);
  int hub = std::max(1, (int) (5 * s));
  crect((int) cx - hub, (int) (cy - 3 * s - hub), 2 * hub + 1, (int) (hub * 2 + 3 * s), st);
  crect((int) cx - hub, (int) (cy - 3 * s - hub), 2, (int) (hub * 2 + 3 * s), sl);
  crect((int) cx - 1, (int) (cy + hub), 3, (int) (r.y + r.h - cy), sd);  // the spine down to our berth
  crect((int) cx - 1, (int) (cy + hub), 1, (int) (r.y + r.h - cy), st);
  for (int k = 0; k < 4; k++) {
    float a = th + k * PI / 2;
    if (sinf(a) >= 0) cline((int) cx, (int) cy, (int) (cx + cosf(a) * rx), (int) (cy + sinf(a) * ry), st);
  }
  for (float d = 0; d < 6 * s; d += 0.7f) ellipse(cx, cy - d, rx, ry, d < 0.8f ? sd : (d > 5 * s ? sl : st), 0, PI);
  if (s > 0.5f)
    for (int k = 0; k < 16; k++) {  // lit ports on the near side, turning with the ring
      float a = th + k * TAU / 16;
      if (sinf(a) > 0.15f) splat(cx + cosf(a) * rx, cy + sinf(a) * ry - 2.8f * s, 255, 196, 110);
    }
  if (!port) return;
  // Cargo gantry: two trolleys work between the ship (left) and the bay (right), one container at a time.
  int gy = r.y + r.h - 26, gx0 = r.x + 10, gx1 = r.x + r.w - 12;
  crect(gx0, gy, gx1 - gx0, 2, st), crect(gx0, gy + 2, gx1 - gx0, 1, sd);
  for (int x = gx0; x < gx1; x += 12) crect(x, gy - 4, 1, 4, sd);
  crect(gx1 - 34, gy + 3, 34, 23, px::hex(0x1C1B19)), crect(gx1 - 34, gy + 3, 34, 1, st);  // the bay
  for (int k = 0; k < 3; k++) crect(gx1 - 31 + k * 10, gy + 17, 8, 6, k == 1 ? P.acc2 : px::hex(0x4A5560));
  crect(gx0 - 6, gy + 14, 60, 12, px::hex(0x23211E)), crect(gx0 - 6, gy + 14, 60, 1, sl);     // our hull below
  for (int k = 0; k < 2; k++) {
    float u = fract(t / 260.0 + k * 0.5);                        // out, lower, back, lower
    float pos = u < 0.4f ? smooth(0, 0.4f, u) : (u < 0.5f ? 1 : (u < 0.9f ? 1 - smooth(0.5f, 0.9f, u) : 0));
    float drop = u < 0.4f ? 0 : (u < 0.5f ? sinf((u - 0.4f) * 10 * PI) : (u < 0.9f ? 0 : sinf((u - 0.9f) * 10 * PI)));
    bool loaded = (u < 0.45f) != (fract((t - E0) / LEG) * 192 > 179.5);  // unloading first, loading later
    float x = lerp(gx0 + 22, gx1 - 20, pos);
    int ix = (int) lroundf(x), len = 4 + (int) lroundf(drop * 8);
    crect(ix - 3, gy - 2, 7, 3, sl);
    crect(ix, gy + 3, 1, len, st);
    if (loaded || drop > 0.05f) crect(ix - 4, gy + 3 + len, 9, 6, k ? px::hex(0x4A5560) : P.acc2), crect(ix - 4, gy + 3 + len, 9, 1, sl);
    else crect(ix - 2, gy + 3 + len, 5, 1, sl);
  }
}
inline void window(R r, const Voy &v) {
  clip(r);
  crect(r.x, r.y, r.w, r.h, px::hex(0x04060B));
  double t = N.t;
  float vx = r.x + r.w * 0.5f, vy = r.y + r.h * 0.46f;
  if (v.phase == BURN) vx += sinf((v.h - v.burn) * 2 * PI) * sinf((v.h - v.burn) * 2 * PI) * 30;  // the bow swings and returns
  float reach = sqrtf((float) (r.w * r.w + r.h * r.h)) * 0.56f;
  double run = (v.k + v.pd) * 604800.0;  // seconds of cruising so far: stars only move while we do
  bool docked = v.phase == PORT || v.phase == DOCK;
  // A nebula now and then, far off and slow.
  int slot = (int) floor(run / 32400.0);
  if (!docked && hf((uint32_t) slot, 81) < 0.6f) {
    float u = fract(run / 32400.0), a = hf((uint32_t) slot, 82) * TAU, d = 16 + u * reach * 0.8f;
    float al = trap(u, 0, 0.2f, 0.8f, 1.0f);
    int nx = (int) (vx + cosf(a) * d * 1.2f) - NBW, ny = (int) (vy + sinf(a) * d * 0.6f) - NBH;
    int hue = h2((uint32_t) slot, 83) % 3;
    int cr = hue == 0 ? 60 : (hue == 1 ? 20 : 46), cg = hue == 0 ? 30 : (hue == 1 ? 46 : 26), cb = hue == 0 ? 52 : (hue == 1 ? 64 : 70);
    int k = (int) (al * 256);
    for (int j = 0; j < NBH * 2; j++) {
      int y = ny + j;
      if (y < ky0 || y >= ky1) continue;
      for (int i = 0; i < NBW * 2; i++) {
        int m = neb[(j >> 1) * NBW + (i >> 1)];
        if (m < 10) continue;
        m = m * k >> 8;
        cadd(nx + i, y, cr * m >> 8, cg * m >> 8, cb * m >> 8);
      }
    }
  }
  // Stars streaming slowly out from the point we are heading for.
  for (uint32_t i = 0; i < 150; i++) {
    float per = 300 + hf(i, 2) * 600, ph = fract(run / per + hf(i, 3));
    float d = reach * (0.03f + ph * sqrtf(ph)), a = hf(i, 1) * TAU;
    float m = hf(i, 4);
    m = (0.40f + 0.60f * m * m * m) * smooth(0, 0.3f, ph);
    int tint = h2(i, 5) % 5;
    splat(vx + cosf(a) * d, vy + sinf(a) * d * 0.8f, (int) (m * (tint == 0 ? 255 : 215)), (int) (m * 222), (int) (m * (tint == 1 ? 255 : 205)));
  }
  RGB base = {150 + 80 * hf((uint32_t) v.k, 91), 120 + 60 * hf((uint32_t) v.k, 92), 90 + 110 * hf((uint32_t) v.k, 93)};
  RGB band = {base.r * 0.6f, base.g * 0.7f, base.b * 0.8f};
  if (docked) {
    planet(r.x + r.w * 0.92f, r.y + r.h * 1.35f, r.w * 0.62f, base, band);
    float s = v.phase == PORT ? 1 : 0.12f + 0.88f * powf((v.h - 167.5f) * 2, 2.2f);
    station_view(r, s, t, v.phase == PORT);
  } else if (v.phase == APPROACH) {
    float u = (v.h - 150) / 17.5f, rp = 1.2f + r.h * 0.62f * powf(u, 2.4f);
    planet(vx + rp * 0.9f, vy + rp * 0.55f, rp, base, band);
    splat(vx, vy, 150 + (int) (100 * u), 140 + (int) (90 * u), 120 + (int) (60 * u));  // the station, still a point
  } else if (v.h > 20) {
    splat(vx, vy, 150, 140, 120);  // where we are going: one steady light dead ahead
  }
  if (v.phase == FIELD || (v.h > v.f0 - 0.3f && v.h < v.f1 + 0.3f)) {
    float dens = trap(v.h, v.f0 - 0.3f, v.f0 + 0.8f, v.f1 - 0.8f, v.f1 + 0.3f);
    for (uint32_t i = 0; i < 16; i++) {
      if (hf(i, 101) > dens) continue;
      float per = 60 + hf(i, 102) * 70, x = (float) fmod(t / per + hf(i, 103), 1.0), a = hf(i + (uint32_t) floor(t / per + hf(i, 103)) * 31, 104) * TAU;
      float d = 5 * powf(reach / 4, x);
      rock(vx + cosf(a) * d, vy + sinf(a) * d * 0.75f, (0.3f + hf(i, 105)) * 8 * x * x, i);
    }
  }
  if (v.phase != PORT && v.phase != DOCK) {
    // our own bow below the glass: dark plating, a mast, steady running lights
    int bw = r.w * 3 / 10, bh = r.h / 7 + 2, bx = r.x + r.w / 2, by = r.y + r.h;
    uint16_t hull = px::hex(0x15161A), edge = px::hex(0x34363E);
    for (int j = 0; j < bh; j++) {
      int hw = bw * (j + 3) / (bh + 3);
      crect(bx - hw, by - bh + j, 2 * hw, 1, hull), cput(bx - hw, by - bh + j, edge), cput(bx + hw - 1, by - bh + j, edge);
    }
    crect(bx - bw * 3 / (bh + 3), by - bh, 2 * (bw * 3 / (bh + 3)), 1, edge);
    crect(bx, by - bh - 5, 1, 5, edge);
    splat(bx + 0.5f, by - bh - 5.5f, 255, 170, 60);
    splat(bx - bw * 0.55f, by - bh * 0.45f, 230, 50, 44), splat(bx + bw * 0.55f, by - bh * 0.45f, 60, 220, 110);
    float fire = trap(v.h, v.burn, v.burn + 0.04f, v.burn + 0.46f, v.burn + 0.5f) + trap(v.h, 0.25f, 0.5f, 6.5f, 7.2f) * 0.6f + trap(v.h, 160.5f, 161, 167.2f, 167.6f) * 0.6f;
    if (fire > 0.02f) {  // thrusters lighting the plating while a burn is on
      glow(bx - bw * 0.8f, by - 1, 16, (int) (120 * fire), (int) (80 * fire), (int) (30 * fire));
      glow(bx + bw * 0.8f, by - 1, 16, (int) (120 * fire), (int) (80 * fire), (int) (30 * fire));
    }
  }
  if (v.phase == HAIL) {  // another ship going the other way, well off to one side
    float u = (v.h - v.hail) / 0.6f;
    int x = r.x + r.w + 10 - (int) (u * (r.w + 50)), y = r.y + r.h * 3 / 10;
    uint16_t hc = px::hex(0x5B5A60), hl = px::hex(0x9A98A0);
    crect(x, y, 26, 5, hc), crect(x, y, 26, 1, hl), crect(x + 4, y - 3, 9, 3, hc), crect(x - 4, y + 1, 4, 3, hc);
    crect(x + 15, y + 5, 9, 3, px::hex(0x3F3E44));
    splat(x + 0.5f, y + 2, 255, 60, 50), splat(x + 12, y - 3.5f, 90, 255, 120);
    glow(x + 28, y + 2.5f, 5, 90, 130, 220);
  }
  unclip();
}

// ---- panel ------------------------------------------------------------------------------------------
inline void header(const Voy &v) {
  px::rect(0, 0, W, 11, P.panel), px::hline(0, 11, W, P.line);
  px::rect(3, 2, 3, 7, P.acc);
  txt(9, 2, "MV LANTERN ROAD", P.text);
  tiny(104, 4, "BRIDGE", P.dim);
  bool lk = live();
  tiny(136, 4, "COMMS", P.dim), pip(158, 5, lk, P.acc);
  float act = gauge(20, lk ? net_frac() : 0.12f + 0.08f * wander(N.t, 400, 7), 0.03f);
  for (int k = 0; k < 6; k++) px::rect(164 + k * 3, 4, 2, 5, k < (int) lroundf(act * 6) ? P.acc : P.line);
  txt_r(W - 3, 2, F("%02d:%02d", N.hh, N.mm), P.acc);
}
inline void frame_window(R r) {
  bezel(r, px::hex(0x5A4A32), P.panel, 0x0000);
  for (int j = 0; j < 9; j++) px::rect(r.x, r.y + j, 9 - j, 1, P.panel), px::rect(r.x + r.w - 9 + j, r.y + j, 9 - j, 1, P.panel);  // cut top corners
  for (int s = 0; s < 2; s++) {  // two struts, leaning out
    for (int j = 0; j < r.h; j++) {
      int x = s ? r.x + r.w * 2 / 3 + j * 10 / r.h : r.x + r.w / 3 - j * 10 / r.h;
      px::rect(x - 1, r.y + j, 3, 1, P.panel), px::put(x - 1, r.y + j, px::hex(0x4A3C28));
    }
  }
  sheen(r, r.w / 8);
}
inline void box(int x, int y, int w, int h, const char *title) {
  px::rect(x, y, w, 1, P.line), px::rect(x, y + h - 1, w, 1, P.line), px::rect(x, y, 1, h, P.line), px::rect(x + w - 1, y, 1, h, P.line);
  px::put(x, y, P.bg), px::put(x + w - 1, y, P.bg), px::put(x, y + h - 1, P.bg), px::put(x + w - 1, y + h - 1, P.bg);
  int tw = tiny_w(title);
  px::rect(x + 4, y - 2, tw + 4, 5, P.bg), tiny(x + 6, y - 2, title, P.dim);
}
inline void row(int x, int y, int w, const char *label, const char *value, float f, bool real, bool is_real, uint16_t c) {
  tiny(x, y, label, P.dim);
  if (real) pip(x + tiny_w(label) + 3, y + 1, is_real, P.acc);
  tiny_r(x + w, y, value, P.text);
  bar_h(x, y + 7, w, 5, f, c, 8);
}
inline const char *goal(const Voy &v) { return v.phase == PORT ? station(v.k + 2) : station(v.k + 1); }
inline float eta_s(const Voy &v) { return v.phase == PORT ? (192 - v.h) * 3600 : (167.75f - v.h) * 3600; }

inline void draw(int lay) {
  P = PAL;
  px::fill(P.bg);
  Voy v = voy_at(N.t);
  header(v);
  bool lk = live();
  float rct = gauge(0, lk ? 18 + L.cpu * 0.82f : reactor_sim(v, N.t));
  float thm = gauge(1, lk && L.temp > 0 ? L.temp : 34 + rct * 0.42f);
  float cool = gauge(2, lk ? L.mem : 63 + 5 * wander(N.t, 2400, 8));
  float cgo = gauge(3, lk ? L.disk : cargo(v));
  float hl = gauge(4, hull(v)), lf = gauge(5, 98.6f + 0.9f * wander(N.t, 3000, 9));
  float sh = shield(v);
  float shg = gauge(6, sh < 0 ? 0 : sh);
  float vel = gauge(7, v.vel * v.vmax);
  if (lay == 1) {
    R r = {5, 16, 230, 184};
    window(r, v), frame_window(r);
    txt(4, 207, PHASE[v.phase], P.acc);
    int x = 4 + px::text_width(PHASE[v.phase]) + 8;
    fit(x, 207, F("%s %s", v.phase == PORT ? "NEXT" : ">", goal(v)), P.text, 194);
    txt_r(W - 4, 207, dur(eta_s(v)), P.text);
    tiny(4, 219, F("RCT %.0f%%", shown(0)), P.dim), tiny(54, 219, F("HULL %.1f", shown(4)), P.dim);
    tiny(108, 219, F("CARGO %.0f%%", shown(3)), P.dim), tiny_r(W - 4, 219, F("VEL %.0f KM/S", shown(7)), P.dim);
    px::hline(4, 226, W - 8, P.line);
    if (lg_n) txt(4, 230, hhmm(lg[lg_n - 1].t), P.dim), fit(38, 230, lg[lg_n - 1].s, P.text, W - 4);
    return;
  }
  if (lay == 2) {
    R r = {5, 20, 230, 86};
    box(3, 17, 234, 92, "ROUTE");
    nav_plot(r, v, true);
    // The leg as a strip: eight days, with what happens when.
    int x0 = 6, y0 = 129, w = 228;
    auto hx = [&](float h) { return x0 + (int) (h * w / 192); };
    tiny(4, 113, F("LEG %d  DAY %d OF 8", v.k % 1000, (int) (v.h / 24) + 1), P.dim);
    tiny_r(W - 4, 113, F("%s %s", v.phase == PORT ? "DEPART" : "ARRIVE", dur(eta_s(v))), P.text);
    px::rect(x0, y0 + 2, w, 5, P.line);
    px::rect(hx(0), y0 + 2, hx(2) - hx(0), 5, P.acc2), px::rect(hx(v.f0), y0 + 2, hx(v.f1) - hx(v.f0), 5, P.dim);
    px::rect(hx(v.burn), y0, 2, 9, P.acc2), px::rect(hx(v.hail), y0, 2, 9, P.acc2);
    px::rect(hx(150), y0 + 2, hx(168) - hx(150), 5, P.acc2), px::rect(hx(168), y0 + 2, x0 + w - hx(168), 5, P.panel);
    for (int d = 1; d < 8; d++) px::vline(hx(d * 24), y0 + 7, 2, P.dim);
    px::rect(hx(0), y0 + 3, std::max(1, hx(v.h) - hx(0)), 3, P.acc);
    px::rect(hx(v.h), y0 - 1, 1, 11, P.text);
    tiny(hx(v.f0), y0 + 11, "FIELD", P.dim), tiny_r(hx(v.burn) + 3, y0 - 7, "BURN", P.dim), tiny(hx(v.hail) - 1, y0 - 7, "HAIL", P.dim);
    tiny(x0, y0 + 11, "DEP", P.dim), tiny(hx(150) + 2, y0 + 11, "APPR", P.dim), tiny(hx(168) + 2, y0 + 11, "PORT", P.dim);
    box(3, 149, 234, 89, "SHIP'S LOG");
    draw_log(7, 154, 9, 233, P.text, P.dim, P.acc2);
    return;
  }
  R r = {5, 16, 230, 100};
  window(r, v), frame_window(r);
  // Nav plot
  box(3, 124, 96, 80, "NAV");
  nav_plot({5, 128, 92, 62}, v, false);
  tiny(7, 196, v.phase == PORT ? "DEP" : "ETA", P.dim), tiny(23, 196, dur(eta_s(v)), P.text);
  tiny_r(95, 196, F("%.0f MKM", (1 - v.p) * v.dist), P.dim);
  // Reactor
  box(102, 124, 66, 80, "REACTOR");
  pip(140, 123, lk, P.acc);
  arc(135, 164, 27, 4, -130, 130, rct / 100, rct > 92 ? P.warn : P.acc, P.line);
  arc_ticks(135, 164, 29, -130, 130, 10, 1, P.dim);
  const char *rs = F("%.0f", shown(0));
  seg(135 - seg_w(rs, 9, 2) / 2, 154, rs, 9, 15, 2, P.text);
  tiny_c(135, 173, "% OUTPUT", P.dim);
  tiny(106, 195, "THERMAL", P.dim), pip(136, 196, lk && L.temp > 0, P.acc);
  tiny_r(165, 195, F("%.0f*C", shown(1)), P.text);
  // Ship state
  int x = 172, w = 64;
  row(x, 122, w, "HULL", F("%.1f", shown(4)), (hl - 95) / 5, false, false, P.acc);
  row(x, 138, w, "LIFE SUP", F("%.1f", shown(5)), (lf - 90) / 10, false, false, P.acc);
  row(x, 154, w, "CARGO", F("%.0f%%", shown(3)), cgo / 100, true, lk, P.acc);
  row(x, 170, w, "COOLANT", F("%.0f%%", shown(2)), cool / 100, true, lk, P.acc);
  row(x, 186, w, "SHIELD", sh < 0 ? "STBY" : F("%.0f%%", shown(6)), shg / 100, false, false, sh >= 0 && sh < 70 ? P.warn : P.acc);
  px::hline(3, 207, W - 6, P.line);
  draw_log(4, 211, 3, W - 4, P.text, P.dim, P.acc2);
}

// ---- log --------------------------------------------------------------------------------------------
inline void leg_events(int k) {
  double t0 = E0 + k * LEG;
  Voy v = voy_at(t0 + 60);
  auto at = [&](float h) { return t0 + h * 3600.0; };
  ev(at(0.02f), "DEPARTED %s", station(k));
  ev(at(0.6f), "CLEAR OF TRAFFIC LANE");
  ev(at(7.2f), "CRUISE SPEED %.0f KM/S", v.vmax);
  ev(at(v.f0 - 0.25f), "ASTEROID FIELD AHEAD, SHIELDS UP");
  for (int i = 0; i < 8; i++) ev(at(impact_t(v, i)), "STRIKE ON SHIELD, SECTOR %d", 1 + (int) (h2((uint32_t) k * 16 + i, 34) % 8));
  ev(at(v.f1 + 0.05f), "FIELD CLEARED");
  ev(at(v.f1 + 0.25f), "SHIELDS TO STANDBY");
  ev(at(v.burn), "COURSE CORRECTION BURN");
  ev(at(v.burn + 0.5f), "BURN COMPLETE - ON TRACK");
  ev(at(v.hail), "HAIL FROM %s", ship_name(k));
  ev(at(v.hail + 0.08f), "REPLIED: %s BOUND", station(k + 1));
  ev(at(v.hail + 0.5f), "%s: FAIR TRAVELS", ship_name(k) + 3);
  ev(at(150), "ON APPROACH TO %s", station(k + 1));
  ev(at(161), "SLOWING FOR TRAFFIC CONTROL");
  ev(at(167.4f), "DOCKING CLEARANCE GRANTED");
  ev(at(168), "HARD DOCK %s", station(k + 1));
  ev(at(168.5f), "CARGO UNLOAD BEGUN");
  ev(at(179.2f), "HOLD EMPTY - HULL INSPECTION");
  ev(at(180), "LOADING FOR %s", station(k + 2));
  ev(at(191.2f), "MANIFEST SIGNED - PRE-DEPARTURE");
}
inline void gather() {
  int k = (int) floor((lg_now - E0) / LEG);
  leg_events(k), leg_events(k - 1);
  static const char *const SEA[] = {"REACTOR NOMINAL", "LIFE SUPPORT CHECK OK", "HULL SCAN CLEAR", "CARGO LASHINGS CHECKED",
                                    "NAV FIX CONFIRMED", "COOLANT LOOP BALANCED", "WATCH RELIEVED", "LONG RANGE SCAN CLEAR",
                                    "TRIM ADJUSTED", "BEACON FIX CONFIRMED"};
  static const char *const DOCKED[] = {"CARGO ARM 1 CYCLE", "CARGO ARM 2 CYCLE", "BUNKERING", "SHORE POWER STEADY", "PALLET COUNT TALLIED", "WATCH RELIEVED"};
  double si = floor(lg_now / 1800.0);
  for (int i = 0; i < 30; i++, si -= 1) {
    double ts = (si + 0.2 + 0.6 * hf((uint32_t) (int64_t) si, 5)) * 1800.0;
    if (ts > lg_now) continue;
    if (!log_want(ts)) break;
    uint32_t h = h2((uint32_t) (int64_t) si, 6);
    ev(ts, "%s", voy_at(ts).phase == PORT ? DOCKED[h % 6] : SEA[h % 10]);
  }
  log_chat(0, "RELAY TRAFFIC IN", "RELAY TRAFFIC OUT");
}

}  // namespace bridge
}  // namespace outpost
