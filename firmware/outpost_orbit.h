// Outpost, location 2: Cairn Station, in orbit of a banded gas giant. Included by outpost.h.
// The porthole shows the planet with its bands turning at their own rates, a great storm, two moons that cross
// with their shadows, a ring shadow that wanders, and the day side waxing and waning over each 96 minute orbit;
// the station's slow roll makes the whole view precess. Shuttles come and go on a three hour timetable.
#pragma once

namespace outpost {
namespace orbit {

static const Pal PAL = {px::hex(0x070B12), px::hex(0x0E1622), px::hex(0x1D3145), px::hex(0x5A7D94),
                        px::hex(0xD8EEF6), px::hex(0x5FD6E6), px::hex(0x1F5A68), px::hex(0xF0A040)};
static const double ORBIT = 5760.0, SLOT = 10800.0;
static const int TW = 256, TH = 128;
inline uint16_t *tex = nullptr;
inline int16_t AS[257];    // u/halfwidth -1..1 -> longitude in texels (8.8)
inline uint8_t NZ[257];    // u^2+v^2 -> depth 0..255
inline float IHW[TH];      // 1 / half width of each latitude row
inline int16_t RATE[TH];   // band drift, texels per 1000 s

inline bool prep() {
  if (!tex) tex = (uint16_t *) heap_caps_malloc(TW * TH * 2, MALLOC_CAP_SPIRAM);
  if (!tex) return false;
  static const RGB BAND[] = {{120, 150, 158}, {176, 160, 150}, {232, 216, 184}, {196, 150, 104}, {236, 222, 196}, {170, 104, 66},
                             {222, 196, 156}, {150, 122, 130}, {230, 212, 180}, {188, 136, 92}, {214, 200, 176}, {128, 152, 160}};
  static const float EDGE[] = {-1.0f, -0.86f, -0.66f, -0.47f, -0.33f, -0.14f, 0.07f, 0.24f, 0.41f, 0.58f, 0.74f, 0.88f, 1.01f};
  static int done = 0;  // the cloud map is painted 16 rows a frame so no single frame is long
  int stop = std::min(TH, done + 16);
  for (int y = done; y < stop; y++) {
    float v = (y + 0.5f) / TH * 2 - 1;
    IHW[y] = 1.0f / sqrtf(std::max(0.004f, 1 - v * v));
    int band = 0;
    while (band < 11 && v >= EDGE[band + 1]) band++;
    RATE[y] = (int16_t) (70 + ((band & 1) ? 46 : -38) + (int) (hf(band, 7) * 30));
    for (int x = 0; x < TW; x++) {
      // wavy band edges and streaks; everything wraps at 256
      float wob = 0.035f * sinf(x * TAU / TW * 5 + y * 0.31f) + 0.02f * sinf(x * TAU / TW * 11 + y * 0.9f);
      float vv = v + wob;
      int b = 0;
      while (b < 11 && vv >= EDGE[b + 1]) b++;
      float into = (vv - EDGE[b]) / (EDGE[b + 1] - EDGE[b]);
      RGB c = BAND[b];
      if (into > 0.82f && b < 11) c = mix3(c, BAND[b + 1], (into - 0.82f) / 0.36f);
      else if (into < 0.18f && b > 0) c = mix3(BAND[b - 1], c, 0.5f + into / 0.36f);
      float streak = 0.5f + 0.5f * sinf(x * TAU / TW * (3 + b % 4) + sinf(y * 0.7f) * 3 + b * 1.7f);
      float fine = (hf(x / 3 + (uint32_t) y * 977, 13) - 0.5f) * 0.05f;
      float k = 0.90f + 0.12f * streak + fine;
      // the great storm: a pale oval with a darker rim in the wide southern belt
      float sx = (x - 150) / 15.0f, sy = (v - 0.325f) / 0.068f, sd = sx * sx + sy * sy;
      if (sd < 1.6f) {
        RGB eye = {240, 214, 186}, rim = {150, 78, 52};
        float sw = 0.5f + 0.5f * sinf(atan2f(sy, sx) * 2 + sd * 5);
        RGB s = sd < 0.75f ? mix3(eye, rim, sd * 0.5f + sw * 0.2f) : rim;
        c = mix3(c, s, clampf((1.6f - sd) * 2.2f, 0, 1));
      }
      tex[y * TW + x] = rgbi((int) (c.r * k), (int) (c.g * k), (int) (c.b * k));
    }
  }
  done = stop;
  if (done < TH) return false;
  for (int i = 0; i <= 256; i++) {
    float s = i / 128.0f - 1;
    AS[i] = (int16_t) (asinf(clampf(s, -1, 1)) / PI * 128 * 256);
    NZ[i] = (uint8_t) (255 * sqrtf(std::max(0.0f, 1 - i / 256.0f)));
  }
  return true;
}

// ---- timetable ---------------------------------------------------------------------------------------
static const char *const SHIP[] = {"FINCH", "HERON", "LARK", "PETREL"};
struct Visit {
  double arr0, dock, dep0, dep1;
  int ship, bay;
  float brg_in, brg_out;
};
inline Visit visit(double slot) {
  uint32_t s = (uint32_t) (int64_t) slot;
  Visit v;
  v.arr0 = E0 + slot * SLOT + 300 + hf(s, 1) * 2400;
  v.dock = v.arr0 + 1080;
  v.dep0 = v.dock + 3000 + hf(s, 2) * 2400;
  v.dep1 = v.dep0 + 720;
  v.ship = (s % 8 == 5) ? 3 : (int) (h2(s, 3) % 3);
  v.bay = 1 + (int) (h2(s, 4) % 3);
  v.brg_in = hf(s, 5) * TAU, v.brg_out = v.brg_in + 1.6f + hf(s, 6) * 2.4f;
  return v;
}
inline double slot_of(double t) { return floor((t - E0) / SLOT); }
inline float orbit_phase(double t) { return fract(t / ORBIT); }
inline bool eclipse(float op) { return op > 0.65f && op < 0.85f; }
inline float battery(float op) { return op > 0.65f && op < 0.85f ? 100 - (op - 0.65f) * 130 : (op >= 0.85f ? 74 + (op - 0.85f) * 58 : std::min(100.0f, 82.7f + op * 58)); }
// Where the sun stands as seen from the port, over one orbit: full face, a crescent closing in from the left, the
// night side while the station is in the planet's shadow (0.65 to 0.85), then a crescent opening on the right.
inline float sun_angle(float op) {
  static const float X[] = {0, 0.6f, 0.65f, 0.85f, 0.9f, 1.0f}, Y[] = {-0.9f, 1.9f, 2.6f, 3.7f, 4.4f, 5.383f};
  for (int i = 0; i < 5; i++)
    if (op <= X[i + 1]) return lerp(Y[i], Y[i + 1], (op - X[i]) / (X[i + 1] - X[i]));
  return Y[5];
}
inline float rad_sim(double t) {
  float op = orbit_phase(t);
  return 0.38f + 0.5f * trap(op, 0.28f, 0.36f, 0.42f, 0.52f) + 0.05f * wander(t, 500, 21);  // a belt crossing each orbit
}
inline float dir_angle(const char *d) {
  static const char *const D[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  for (int i = 0; i < 8; i++)
    if (!strcmp(d, D[i])) return i * PI / 4;
  return 0;
}

// ---- the porthole ------------------------------------------------------------------------------------
inline void view(float cx, float cy, float pr) {
  double t = N.t;
  int x0 = (int) (cx - pr), y0 = (int) (cy - pr), d = (int) (2 * pr) + 1;
  clip({x0, y0, d, d});
  crect(x0, y0, d, d, px::hex(0x02040A));
  float roll = fract(t / 540.0) * TAU;                       // the station turns once in nine minutes
  float ox = cosf(roll) * pr * 0.10f, oy = sinf(roll) * pr * 0.07f;
  float tilt = 0.36f + 0.05f * sinf(roll + 1.0f);
  for (uint32_t i = 0; i < 46; i++) {
    float m = hf(i, 33);
    m = 0.25f + 0.75f * m * m;
    splat(x0 + hf(i, 31) * d + ox * 0.6f, y0 + hf(i, 32) * d + oy * 0.6f, (int) (m * 220), (int) (m * 225), (int) (m * 255));
  }
  float Rp = pr * 1.62f, pcx = cx + pr * 0.52f + ox, pcy = cy + pr * 0.80f + oy, inv = 1 / Rp;
  float ct = cosf(tilt), st = sinf(tilt);
  float op = orbit_phase(t), phi = sun_angle(op);
  float Lx = -sinf(phi), Lz = cosf(phi);
  float ring_v = 0.10f * sinf(fract(t / 21600.0) * TAU) - 0.02f;
  // the rings, edge on: a thin line either side of the globe
  for (float a = 1.22f; a < 2.1f; a += 0.006f) {
    int k = a < 1.5f ? 14 : (a < 1.56f ? 3 : (a < 1.9f ? 10 : 5));
    for (int sgn = -1; sgn <= 1; sgn += 2) cmix((int) (pcx + sgn * a * Rp * ct), (int) (pcy + sgn * a * Rp * st), px::hex(0xC8B89A), k);
  }
  double tk = fmod(t, 256000.0) / 1000.0;  // every band's drift wraps cleanly at 256000 s
  static int32_t off[TH];
  for (int y = 0; y < TH; y++) off[y] = (int32_t) (tk * RATE[y] * 256.0);
  for (int y = std::max(ky0, (int) (pcy - Rp)); y < ky1; y++) {
    float dy = y + 0.5f - cy, qq = pr * pr - dy * dy;
    if (qq <= 0) continue;
    int hw = (int) sqrtf(qq);
    int xa = std::max(kx0, (int) cx - hw), xb = std::min(kx1 - 1, (int) cx + hw);
    float py = (y - pcy) * inv;
    uint16_t *row = px::buf + y * W;
    for (int x = xa; x <= xb; x++) {
      float pxn = (x - pcx) * inv;
      float u = pxn * ct + py * st, v = -pxn * st + py * ct;
      float q = u * u + v * v;
      if (q >= 1) continue;
      int lat = (int) ((v + 1) * (TH / 2));
      int ai = (int) ((u * IHW[lat] + 1) * 128);
      ai = ai < 0 ? 0 : (ai > 256 ? 256 : ai);
      int32_t li = AS[ai] + off[lat];
      const uint16_t *tr = tex + lat * TW;
      uint16_t c = blend(tr[(li >> 8) & 255], tr[((li >> 8) + 1) & 255], (li & 255) >> 3);
      float nz = NZ[(int) (q * 256)] * (1 / 255.0f);
      float lam = u * Lx + nz * Lz;
      int k = 3 + (int) (29 * clampf(lam * 1.5f + 0.08f, 0, 1));
      float rs = fabsf(v - ring_v);
      if (rs < 0.035f) k = k * (rs < 0.02f ? 18 : 25) >> 5;  // the rings' shadow
      c = dimc(c, k);
      if (q > 0.88f && lam > 0) c = blend(c, px::hex(0xBCD6E6), (int) ((q - 0.88f) * 8.3f * lam * 14));
      else if (q > 0.955f && Lz < 0) c = blend(c, px::hex(0xFFB37A), (int) ((q - 0.955f) * 22 * -Lz * 22));  // sunlight through the air at the limb
      row[x] = c;
    }
  }
  // moons: in front for half of each round, with a shadow on the cloud tops
  static const float MOON_T[2] = {2820, 11400}, MOON_A[2] = {1.18f, 1.75f}, MOON_R[2] = {0.030f, 0.021f};
  for (int m = 0; m < 2; m++) {
    float a = fract(t / MOON_T[m] + m * 0.37f) * TAU, mu = cosf(a) * MOON_A[m], front = sinf(a);
    if (front < 0 && fabsf(mu) < 1) continue;  // behind the planet
    float mv = 0.05f - m * 0.22f;
    float mx = pcx + (mu * ct - mv * st) * Rp, my = pcy + (mu * st + mv * ct) * Rp, mr = std::max(1.5f, MOON_R[m] * Rp);
    if (front > 0 && mu * mu + mv * mv < 0.9f) {
      float su = mu - Lx * 0.16f, sx = pcx + (su * ct - mv * st) * Rp, sy = pcy + (su * st + mv * ct) * Rp;
      for (int j = (int) -mr; j <= (int) mr; j++)
        for (int i = (int) (-mr * 1.3f); i <= (int) (mr * 1.3f); i++)
          if (i * i / 1.7f + j * j <= mr * mr) cmix((int) sx + i, (int) sy + j, 0x0000, 22);
    }
    int r = (int) lroundf(mr);
    uint16_t mc = m ? px::hex(0xB9B2A6) : px::hex(0xD9C9A8);
    cdisc((int) mx, (int) my, r, dimc(mc, 9));
    for (int j = -r; j <= r; j++)
      for (int i = -r; i <= r; i++)
        if (i * i + j * j <= r * r + r / 2 && i * Lx * 3 + r * 0.4f < Lz * r - j * 0.2f) cput((int) mx + i, (int) my + j, mc);
  }
  // a shuttle passing the port on its way in
  Visit vs = visit(slot_of(t));
  float u = (float) ((t - vs.arr0) / 1080.0);
  if (u > 0.35f && u < 0.6f) {
    float w = (u - 0.35f) * 4, sx = cx - pr - 12 + w * (2 * pr + 24), sy = cy - pr * 0.45f + w * pr * 0.2f;
    int ix = (int) sx, iy = (int) sy;
    crect(ix, iy, 9, 3, px::hex(0xB8C0C8)), crect(ix + 2, iy - 1, 4, 1, px::hex(0xDDE4EA)), crect(ix - 2, iy + 1, 2, 1, px::hex(0x7C848C));
    splat(sx + 9.5f, sy + 1, 255, 70, 60);
  }
  unclip();
  mask_circle({x0 - 1, y0 - 1, d + 2, d + 2}, cx, cy, pr, P.bg);
  // the frame: a machined ring with a lit upper edge and eight bolts
  int n = (int) (pr * 9);
  for (int i = 0; i < n; i++) {
    float a = i * TAU / n, s = sinf(a), c = cosf(a);
    for (int k = 0; k < 6; k++) {
      uint16_t col = k == 0 ? 0x0000 : (k == 5 ? (s < -0.2f ? px::hex(0x4A6278) : px::hex(0x16222E)) : (k == 1 ? px::hex(0x16222E) : px::hex(0x24364A)));
      px::put((int) lroundf(cx + c * (pr + k)), (int) lroundf(cy + s * (pr + k)), col);
    }
  }
  for (int k = 0; k < 8; k++) {
    float a = k * TAU / 8 + 0.39f;
    int bx = (int) lroundf(cx + cosf(a) * (pr + 3)), by = (int) lroundf(cy + sinf(a) * (pr + 3));
    px::put(bx, by, px::hex(0x6F8AA0)), px::put(bx + 1, by + 1, 0x0000);
  }
  // glass: a soft highlight arc on the upper left
  for (float a = 3.5f; a < 4.3f; a += 0.01f) px::put((int) (cx + cosf(a) * (pr - 4)), (int) (cy + sinf(a) * (pr - 4)), blend(px::get((int) (cx + cosf(a) * (pr - 4)), (int) (cy + sinf(a) * (pr - 4))), 0xFFFF, 4));
}

// ---- docking scope -----------------------------------------------------------------------------------
inline const char *traffic(double t, Visit &v, int &state) {  // 0 none, 1 inbound, 2 docked, 3 outbound
  v = visit(slot_of(t));
  if (t >= v.arr0 && t < v.dock) {
    state = 1;
    return F("%s IN %.1f KM", SHIP[v.ship], 12 * (1 - (t - v.arr0) / 1080.0));
  }
  if (t >= v.dock && t < v.dep0) {
    state = 2;
    return F("%s AT BAY %d", SHIP[v.ship], v.bay);
  }
  if (t >= v.dep0 && t < v.dep1) {
    state = 3;
    return F("%s OUT %.1f KM", SHIP[v.ship], 12 * (t - v.dep0) / 720.0);
  }
  state = 0;
  return "NO TRAFFIC";
}
inline void dock_scope(int cx, int cy, int r) {
  Blip b[6];
  int n = 0;
  Visit v;
  int state;
  traffic(N.t, v, state);
  if (state == 1) b[n++] = {v.brg_in, (float) (1 - (N.t - v.arr0) / 1080.0), P.text, 2};
  if (state == 3) b[n++] = {v.brg_out, (float) ((N.t - v.dep0) / 720.0), P.text, 2};
  for (uint32_t i = 0; i < 2; i++)  // slow co-orbiting objects
    b[n++] = {fract(N.t / (2600.0 + i * 1900) + i * 0.4) * TAU, 0.62f + 0.25f * i, P.dim, 1};
  float until, frac;
  bool contact = pass_live(until, frac) && until < 1800;
  if (contact) {
    float a0 = dir_angle(L.pd1), a1 = dir_angle(L.pd2);
    float x = lerp(sinf(a0), sinf(a1), frac), y = lerp(cosf(a0), cosf(a1), frac);  // straight across, edge to edge
    if (until > 0) x = sinf(a0), y = cosf(a0);
    b[n++] = {atan2f(x, y), clampf(sqrtf(x * x + y * y), 0.05f, 1) * (until > 0 ? 0.97f : 0.9f), P.warn, 3};
  }
  scope(cx, cy, r, 9, b, n, P.acc);
  px::rect(cx - 2, cy, 5, 1, P.text), px::rect(cx, cy - 2, 1, 5, P.text);  // the station
  if (state == 1 || state == 3) {
    float a = state == 1 ? v.brg_in : v.brg_out;
    for (int k = 3; k < r - 2; k += 3) px::put(cx + (int) (sinf(a) * k), cy - (int) (cosf(a) * k), P.acc2);
  }
}
// One line under the scope: the real contact when there is one, else the traffic.
inline void scope_line(int x, int y, int x_max) {
  float until, frac;
  if (pass_live(until, frac) && until < 5400) {
    pip(x, y + 2, true, P.warn);
    if (until > 0) fit(x + 6, y, F("CONTACT %s %s", L.pd1, countdown(until)), P.warn, x_max);
    else fit(x + 6, y, F("CONTACT OVERHEAD %.0f*", L.pel), P.warn, x_max);
    return;
  }
  Visit v;
  int state;
  const char *s = traffic(N.t, v, state);
  fit(x, y, s, state ? P.text : P.dim, x_max);
}
inline const char *next_move(double t) {
  Visit v = visit(slot_of(t));
  if (t < v.arr0) return F("NEXT %s ARR %s", SHIP[v.ship], dur((float) (v.dock - t)));
  if (t < v.dep0) return F("%s DEP %s", SHIP[v.ship], dur((float) (v.dep0 - t)));
  Visit w = visit(slot_of(t) + 1);
  return F("NEXT %s ARR %s", SHIP[w.ship], dur((float) (w.dock - t)));
}

// ---- panel -------------------------------------------------------------------------------------------
static const char *const CREW[] = {"OKAFOR", "REYES", "TANAKA", "MORROW", "ABARA", "VOSS"};
static const char *const ROLE[] = {"CDR", "ENG", "SCI", "PLT", "MED", "ENG"};
inline bool day_watch() { return N.lh >= N.rise && N.lh < N.set; }
inline const char *crew_state(int i) {
  bool dw = day_watch(), mine = (i < 3) == dw;
  if (mine) return "ON";
  float len = dw ? N.set - N.rise : 24 - (N.set - N.rise);
  float into = dw ? N.lh - N.rise : (N.lh >= N.set ? N.lh - N.set : N.lh + 24 - N.set);
  float f = into / std::max(1.0f, len);
  return f > 0.25f && f < 0.8f ? "REST" : "OFF";
}
inline void box(int x, int y, int w, const char *title) {
  px::hline(x, y, w, P.line), px::rect(x, y, 2, 4, P.acc2), px::rect(x + w - 2, y, 2, 4, P.acc2);
  tiny(x + 5, y + 3, title, P.dim);
}
inline void header() {
  txt(4, 2, "CAIRN STATION", P.text);
  tiny(88, 4, F("ORBIT %d", (int) fmod(floor(N.t / ORBIT), 100000.0)), P.dim);
  bool lk = live();
  tiny(170, 4, "LINK", P.dim), pip(188, 5, lk, P.acc);
  txt_r(W - 4, 2, F("%02d:%02d", N.hh, N.mm), P.acc);
  px::hline(0, 11, W, P.acc2);
}
inline void crew_panel(int x, int y, int w, bool roles) {
  bool real = live() && L.has_sun;
  box(x, y, w, day_watch() ? "DAY WATCH" : "NIGHT WATCH");
  pip(x + 5 + (day_watch() ? 36 : 44) + 2, y + 4, real, P.acc);
  for (int i = 0; i < 6; i++) {
    const char *s = crew_state(i);
    int yy = y + 12 + i * 10;
    bool on = s[1] == 'N';
    lamp(x + 2, yy + 1, on, P.acc);
    txt(x + 10, yy, CREW[i], on ? P.text : P.dim);
    if (roles) tiny(x + 52, yy + 2, ROLE[i], P.dim);
    tiny_r(x + w - 1, yy + 2, s, on ? P.acc : P.dim);
  }
  float ch = day_watch() ? N.set : N.rise;
  tiny(x + 2, y + 74, "CHANGE", P.dim), tiny_r(x + w - 1, y + 74, F("%02d:%02d", (int) ch, (int) (ch * 60) % 60), P.text);
}

inline void draw(int lay) {
  P = PAL;
  px::fill(P.bg);
  header();
  bool lk = live();
  float op = orbit_phase(N.t);
  bool ecl = eclipse(op);
  gauge(0, ecl ? 0 : 52 * trap(op + (op < 0.75f ? 1 : 0), 0.85f, 0.88f, 1.62f, 1.65f), 0.03f);
  float load = gauge(1, lk ? 16 + L.cpu * 0.42f : 31 + 4 * wander(N.t, 700, 22));
  float batt = gauge(2, battery(op));
  bool kl = kp_live();
  float rad = gauge(3, kl ? 0.30f + L.kp * 0.13f + 0.03f * wander(N.t, 300, 21) : rad_sim(N.t));
  gauge(4, lk && L.temp > 0 ? L.temp : 41 + load * 0.3f);
  float tank = gauge(5, lk ? L.mem : 58 + 4 * wander(N.t, 3000, 23));
  float stores = gauge(6, lk ? L.disk : 71 - 6 * fract(N.t / (5 * 86400.0)));
  if (lay == 1) {
    view(120, 112, 93);
    lamp(4, 16, !ecl, P.acc), tiny(12, 16, ecl ? "SHADOW" : "SUNLIT", P.dim);
    tiny_r(W - 4, 16, F("BATT %.0f%%", shown(2)), P.dim);
    tiny(4, 198, "RAD", P.dim), pip(18, 199, kl, P.acc), tiny(4, 205, F("%.2f", shown(3)), P.text);
    tiny_r(W - 4, 198, "LOAD", P.dim), pip(W - 26, 199, lk, P.acc), tiny_r(W - 4, 205, F("%.0f KW", shown(1)), P.text);
    px::hline(4, 215, W - 8, P.line);
    scope_line(4, 219, 150);
    tiny_r(W - 4, 221, next_move(N.t), P.dim);
    if (lg_n) txt(4, 230, hhmm(lg[lg_n - 1].t), P.dim), fit(38, 230, lg[lg_n - 1].s, P.text, W - 4);
    return;
  }
  if (lay == 2) {
    // movements board
    box(3, 15, 150, "MOVEMENTS");
    int row = 0;
    double s0 = slot_of(N.t);
    for (int k = 0; k < 4 && row < 7; k++) {
      Visit v = visit(s0 + k);
      for (int e = 0; e < 2 && row < 7; e++) {
        double te = e ? v.dep0 : v.dock;
        if (te < N.t) continue;
        int yy = 26 + row * 10;
        tiny(5, yy + 2, e ? "DEP" : "ARR", e ? P.dim : P.acc);
        txt(20, yy, hhmm(te), row == 0 ? P.text : P.dim);
        txt(56, yy, SHIP[v.ship], row == 0 ? P.text : P.dim);
        tiny_r(151, yy + 2, F("BAY %d", v.bay), P.dim);
        row++;
      }
    }
    dock_scope(197, 54, 37);
    scope_line(4, 98, W - 3);
    // this orbit: sun and shadow
    box(3, 109, 234, "THIS ORBIT");
    int x0 = 60, w = 172;
    px::rect(x0, 114, w, 5, P.acc2);
    px::rect(x0 + (int) (0.65f * w), 114, (int) (0.2f * w), 5, P.line);
    px::rect(x0 + (int) (0.28f * w), 120, (int) (0.24f * w), 1, P.warn);
    px::rect(x0 + (int) (op * w), 112, 1, 9, P.text);
    tiny(x0 + (int) (0.67f * w), 122, "SHADOW", P.dim), tiny(x0 + (int) (0.30f * w), 122, "BELT", P.dim);
    tiny(5, 121, dur((1 - op) * (float) ORBIT), P.text);
    box(3, 131, 234, "STATION LOG");
    draw_log(5, 142, 10, 235, P.text, P.dim, P.acc2);
    return;
  }
  view(61, 71, 52);
  box(124, 15, 113, "APPROACH SCOPE");
  dock_scope(180, 64, 39);
  scope_line(124, 109, W - 3);
  tiny(124, 120, next_move(N.t), P.dim);
  // power
  box(3, 131, 76, "POWER");
  int dcx = 24, dcy = 163;
  px::disc(dcx, dcy, 16, blend(P.bg, 0x0000, 10)), cring(dcx, dcy, 16, P.line);
  arc_ticks(dcx, dcy, 13, 0, 360, 12, 2, P.line);
  float aa = op * 360;
  needle(dcx, dcy, -12, 12, aa + 90, ecl ? P.dim : P.acc);  // the array, edge on, turning to face the sun
  needle(dcx, dcy, 14, 16, aa, ecl ? P.dim : P.warn);
  tiny_c(dcx, 183, F("ARRAY %03d", (int) aa), P.dim);
  ladder(48, 143, 8, 8, 4, batt / 100, batt < 78 ? P.warn : P.acc);
  tiny(60, 143, "BATT", P.dim), tiny(60, 151, F("%.0f%%", shown(2)), P.text);
  tiny(60, 163, "SUN", P.dim), tiny(60, 171, F("%.0fKW", shown(0)), P.text);
  tiny(5, 193, "LOAD", P.dim), pip(23, 194, lk, P.acc), tiny_r(77, 193, F("%.0f KW", shown(1)), P.text);
  bar_h(5, 201, 72, 5, load / 60, P.acc, 12);
  // radiation and thermal
  box(83, 131, 76, "RADIATION");
  pip(125, 135, kl, P.acc);
  static float rv[70];
  for (int i = 0; i < 70; i++) rv[i] = ((kl ? L.kp * 0.13f - 0.08f : 0) + rad_sim(N.t - (69 - i) * 82.0)) / 1.3f;
  grid(86, 142, 70, 22, 4, 2, P.line);
  plot(86, 142, 70, 22, rv, rad > 0.75f ? P.warn : P.acc, true);
  txt(86, 167, F("%.2f", shown(3)), P.text), tiny(112, 169, "USV/H", P.dim);
  if (kl) tiny_r(157, 169, F("KP %.0f", L.kp), P.acc);
  tiny(86, 180, "CORE LOOP", P.dim), pip(124, 181, lk && L.temp > 0, P.acc), tiny_r(157, 180, F("%.0f*C", shown(4)), P.text);
  tiny(86, 189, "TANK", P.dim), pip(104, 190, lk, P.acc), bar_h(110, 189, 28, 5, tank / 100, P.acc), tiny_r(157, 189, F("%.0f%%", shown(5)), P.text);
  tiny(86, 198, "STORES", P.dim), pip(112, 199, lk, P.acc), bar_h(118, 198, 20, 5, stores / 100, P.acc), tiny_r(157, 198, F("%.0f%%", shown(6)), P.text);
  crew_panel(163, 131, 74, false);
  px::hline(3, 217, W - 6, P.line);
  draw_log(4, 221, 2, W - 4, P.text, P.dim, P.acc2);
}

// ---- log ---------------------------------------------------------------------------------------------
inline void gather() {
  double s0 = slot_of(lg_now);
  for (int k = 0; k < 3; k++) {
    Visit v = visit(s0 - k);
    ev(v.arr0, "%s ON APPROACH FOR BAY %d", SHIP[v.ship], v.bay);
    ev(v.dock, "%s HARD DOCK BAY %d", SHIP[v.ship], v.bay);
    ev(v.dock + 600, v.ship == 3 ? "PROPELLANT TRANSFER BEGUN" : "HATCH OPEN - CARGO AND MAIL");
    ev(v.dep0, "%s UNDOCKED", SHIP[v.ship]);
    ev(v.dep1, "%s CLEAR OF APPROACH ZONE", SHIP[v.ship]);
  }
  double o0 = floor(lg_now / ORBIT);
  for (int k = 0; k < 4; k++) {
    ev((o0 - k + 0.65) * ORBIT, "SHADOW ENTRY - ON BATTERY");
    ev((o0 - k + 0.85) * ORBIT, "SUNRISE - ARRAYS TRACKING");
    ev((o0 - k + 0.30) * ORBIT, "BELT CROSSING - DOSIMETERS UP");
  }
  double midnight = floor((lg_now + tz_off) / 86400.0) * 86400.0 - tz_off;
  for (int d = 0; d < 2; d++) {
    ev(midnight - d * 86400.0 + N.rise * 3600.0, "DAY WATCH - OKAFOR ON DECK");
    ev(midnight - d * 86400.0 + N.set * 3600.0, "NIGHT WATCH - MORROW ON DECK");
  }
  static const char *const R[] = {"SCRUBBER BED SWAPPED", "ATTITUDE HOLD NOMINAL", "DOSIMETERS READ", "AIRLOCK 2 SEAL CHECK",
                                  "WHEEL DESATURATION DONE", "WATER RECLAIM CYCLE", "COMMS PASS COMPLETE", "RADIATOR LOOP BLED"};
  double si = floor(lg_now / 2700.0);
  for (int i = 0; i < 20; i++, si -= 1) {
    double ts = (si + 0.15 + 0.7 * hf((uint32_t) (int64_t) si, 5)) * 2700.0;
    if (ts > lg_now) continue;
    if (!log_want(ts)) break;
    ev(ts, "%s", R[h2((uint32_t) (int64_t) si, 6) % 8]);
  }
  if (live() && L.has_pass && lg_now >= L.p0) ev(L.p0, "CONTACT ACQUIRED BEARING %s", L.pd1);
  if (live() && L.has_pass && lg_now >= L.p1) ev(L.p1, "CONTACT LOST BEARING %s", L.pd2);
  log_chat(1, "DOWNLINK", "UPLINK");
}

}  // namespace orbit
}  // namespace outpost
