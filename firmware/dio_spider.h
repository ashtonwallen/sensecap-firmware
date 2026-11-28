// Spider: an orb weaver builds her web from nothing and sits at the hub. She starts on the twig,
// drops to the first corner, then walks the plants from corner to corner with a drag line paying
// out behind her; at each corner she pulls it taut into a frame line. Then radii, then the sticky
// spiral from the outside in. Every thread appears only behind her. Insects blunder in; she runs out, wraps them
// and carries them home. Wind, rain and struggling prey break strands and she mends them; dew
// beads it at dawn. Each evening, or when it is wrecked, she takes the web down and builds anew.
// Tap: flick the web there and break what you hit.
#pragma once

namespace diorama {
namespace spider {
static const int NV = 5, MAXR = 30, MAXN = 440, NBUG = 5, NRAIN = 40;
struct Bug { float x, y, vx, vy; int8_t kind, state; int16_t t; };  // state: 0 none, 1 flying, 2 stuck, 3 wrapped, 4 carried, 5 eaten
enum { S_OK = 1, S_BROKEN = 2 };
enum Job { BRIDGE, FRAME, RAD_OUT, RAD_BACK, SPIRAL, REST, TO_BUG, WRAP, CARRY, EAT, MEND_GO, MEND_LAY, MEND_BACK, TEAR_SPIRAL, TEAR_RADII };

inline uint16_t *bg_day = nullptr, *bg_night = nullptr;
inline float vx_[NV], vy_[NV];   // frame corners
inline float ax_[NV], ay_[NV];   // where each corner is tied to the plants
inline uint8_t frame_ok[NV];     // frame edge k: corner k to corner k+1
inline uint8_t anchor_ok[NV];    // corner k tied to the plants
inline float wp[8][2];           // the way she is walking now, her drag line paying out from wp[0]
inline int nwp = 0, wpi = 0;
inline float tp[8][2];           // the last line, being pulled taut
inline int ntp = 0, tight_k = -1;
inline float tight_t = 0;
inline float hx = 80, hy = 74;   // hub
inline int nr = 0;
inline float ra[MAXR], rcos[MAXR], rsin[MAXR], rlen[MAXR];
inline uint8_t rad_ok[MAXR];
inline int nn = 0;               // spiral nodes planned
inline uint8_t node_ri[MAXN];
inline float node_f[MAXN];
inline uint8_t seg[MAXN], dew[MAXN];
inline int built = 0;            // spiral nodes laid so far
inline float sx = 30, sy = 32, tx = 30, ty = 32, lay_x = -1, lay_y = -1;  // spider, target, start of the thread she is laying
inline int job = BRIDGE, job_i = 0, job_t = 0, prey = -1, eat_t = 0;
inline Bug bug[NBUG];
inline float wind = 0, sway_x = 0, sway_y = 0, flick = 0;
inline int rain_t = 0;
inline float rain_x[NRAIN], rain_y[NRAIN];
inline double web_done_at = 0;

inline bool dark() {
  float rise, set, h = local_hours();
  sun_times(rise, set);
  return h < rise - 0.4f || h > set + 0.4f;
}

inline void make_bg(uint16_t *bg, bool night) {
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      // soft out-of-focus garden behind the web
      float a = sinf(x * 0.045f + 1.3f) * sinf(y * 0.05f) + 0.6f * sinf(x * 0.11f - y * 0.07f + 2);
      uint16_t c = night ? mix(rgb(10, 18, 30), rgb(22, 36, 44), 0.5f + a * 0.3f) : mix(rgb(70, 112, 60), rgb(150, 178, 110), 0.5f + a * 0.3f);
      bg[y * W + x] = c;
    }
  uint32_t seed = 99;
  auto r = [&seed]() { seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5; return seed; };
  for (int k = 0; k < 14; k++) {  // bokeh
    int cx = r() % W, cy = r() % H, rr = 4 + r() % 9;
    uint16_t c = night ? rgb(40, 52, 70) : (k % 3 ? rgb(196, 214, 150) : rgb(236, 230, 180));
    for (int j = -rr; j <= rr; j++)
      for (int i = -rr; i <= rr; i++)
        if (i * i + j * j <= rr * rr && cx + i >= 0 && cx + i < W && cy + j >= 0 && cy + j < H)
          bg[(cy + j) * W + cx + i] = mix(bg[(cy + j) * W + cx + i], c, night ? 0.25f : 0.22f);
  }
  uint16_t bark = night ? rgb(30, 24, 20) : rgb(92, 68, 44), barkd = night ? rgb(20, 16, 14) : rgb(64, 46, 30);
  for (int x = 0; x < W; x++) {  // the branch across the top
    int y0 = 14 - x * 8 / 160;
    for (int j = 0; j < 5; j++) bg[(y0 + j) * W + x] = j == 0 ? mix(bark, rgb(255, 255, 255), 0.15f) : (j == 4 ? barkd : bark);
  }
  uint16_t stem = night ? rgb(20, 40, 24) : rgb(70, 120, 50), steml = night ? rgb(28, 50, 30) : rgb(100, 150, 70);
  for (int y = 12; y < H; y++) {  // plant stems at the sides, up to the branch
    int xl = 10 + (H - y) / 30, xr = 148 - (H - y) / 26;
    for (int i = 0; i < 3; i++) bg[y * W + xl + i] = i == 0 ? steml : stem, bg[y * W + xr + i] = i == 0 ? steml : stem;
  }
  for (int k = 0; k <= 40; k++) {  // stalks from the stems to the leaf
    float t = k / 40.0f;
    int x1 = (int) (148 + (104 - 148) * t), y1 = (int) (159 - 6 * sinf(t * 3.1416f) - 6 * t);
    int x2 = (int) (12 + (72 - 12) * t), y2 = (int) (159 - 6 * sinf(t * 3.1416f) - 6 * t);
    for (int j = 0; j < 2; j++) bg[std::min(H - 1, y1 + j) * W + x1] = j ? stem : steml, bg[std::min(H - 1, y2 + j) * W + x2] = j ? stem : steml;
  }
  for (int j = -7; j <= 7; j++)  // a leaf below
    for (int i = -16; i <= 16; i++)
      if (i * i / 256.0f + j * j / 49.0f <= 1 && 152 + j < H) bg[(152 + j) * W + 88 + i] = (j == 0 || abs(i) == abs(j * 2)) ? steml : stem;
}

inline Bug *new_bug() {
  for (auto &b : bug)
    if (b.state == 0) return &b;
  return nullptr;
}

inline float edge_r(float c, float s) {  // distance from the hub to the frame along a direction
  float best = 200;
  for (int k = 0; k < NV; k++) {
    float x1 = vx_[k] - hx, y1 = vy_[k] - hy, x2 = vx_[(k + 1) % NV] - hx, y2 = vy_[(k + 1) % NV] - hy;
    float ex = x2 - x1, ey = y2 - y1, den = c * ey - s * ex;
    if (fabsf(den) < 1e-5f) continue;
    float t = (x1 * ey - y1 * ex) / den, u = (x1 * s - y1 * c) / den;
    if (t > 0 && u >= 0 && u <= 1) best = std::min(best, t);
  }
  return best;
}

inline void plan_frame() {
  static const float base[NV][2] = {{26, 34}, {134, 28}, {140, 86}, {86, 138}, {22, 98}};
  static const float tie[NV][2] = {{26, 15}, {134, 9}, {148, 86}, {88, 147}, {12, 98}};
  for (int k = 0; k < NV; k++) {
    vx_[k] = base[k][0] + frange(-4, 4), vy_[k] = base[k][1] + frange(-4, 4);
    ax_[k] = tie[k][0], ay_[k] = tie[k][1];
    frame_ok[k] = 0, anchor_ok[k] = 0;
  }
  tight_k = -1;
}

inline void plan_web() {  // radii and the spiral, inside the existing frame
  hx = 80 + frange(-6, 6), hy = 76 + frange(-6, 4);
  nr = 24 + rnd() % 6;
  float off = frand() * 6.28f;
  for (int i = 0; i < nr; i++) {
    ra[i] = off + i * 6.2832f / nr + frange(-0.06f, 0.06f);
    rcos[i] = cosf(ra[i]), rsin[i] = sinf(ra[i]);
    rlen[i] = edge_r(rcos[i], rsin[i]);
    rad_ok[i] = 0;
  }
  int revs = 11 + rnd() % 3;
  nn = std::min(MAXN, revs * nr);
  for (int k = 0; k < nn; k++) {
    node_ri[k] = k % nr;
    node_f[k] = 0.9f - 0.72f * k / nn;  // outside in, following the shape of the frame
    seg[k] = 0, dew[k] = 0;
  }
  built = 0;
}

inline void node_xy(int k, float &x, float &y) {
  int i = node_ri[k];
  float r = rlen[i] * node_f[k];
  x = hx + rcos[i] * r, y = hy + rsin[i] * r;
}

inline float stem_l(float y) { return 11 + (H - y) / 30; }
inline float stem_r(float y) { return 149 - (H - y) / 26; }

// The walk for frame line k (corner k to corner k+1), over the twig, stems and leaf; k = -1 is
// the first drop from the twig to corner 0.
inline void start_edge(int k) {
  auto P = [](int i, float x, float y) { wp[i][0] = x, wp[i][1] = y; };
  int n = 0;
  if (k < 0) P(n++, ax_[0], ay_[0]), P(n++, vx_[0], vy_[0]);
  else {
    int a = k, b = (k + 1) % NV;
    P(n++, vx_[a], vy_[a]), P(n++, ax_[a], ay_[a]);
    if (k == 1) P(n++, stem_r(12), 12);                                  // along the twig, down the stem
    if (k == 2) P(n++, stem_r(156), 156), P(n++, 104, 153);             // down the stem, along the stalk
    if (k == 3) P(n++, 72, 152), P(n++, 13, 157);                        // along the leaf and the stalk
    if (k == 4) P(n++, stem_l(16), 16);                                  // up the stem to the twig
    P(n++, ax_[b], ay_[b]), P(n++, vx_[b], vy_[b]);
  }
  nwp = n, wpi = 1, job_i = k;
  tx = wp[1][0], ty = wp[1][1], lay_x = -1;
}

inline void settle_taut() {
  if (tight_k >= 0) frame_ok[tight_k] = S_OK, tight_k = -1;
}

inline void path_arrive() {
  if (wpi + 1 < nwp) {
    wpi++;
    tx = wp[wpi][0], ty = wp[wpi][1];
    return;
  }
  int k = job_i;
  if (k < 0) {
    anchor_ok[0] = 1, job = BRIDGE;
    start_edge(0);
    return;
  }
  settle_taut();
  anchor_ok[(k + 1) % NV] = 1;
  ntp = nwp - 1;  // everything up to the far tie point gets pulled into one straight line
  for (int i = 0; i < ntp; i++) tp[i][0] = wp[i][0], tp[i][1] = wp[i][1];
  tight_k = k, tight_t = 0;
  if (k + 1 < NV) {
    job = FRAME;
    start_edge(k + 1);
  } else {
    plan_web();
    job = RAD_BACK, job_i = 0, nwp = 0;
    tx = hx, ty = hy, lay_x = sx, lay_y = sy;  // the line down to the hub
  }
}

inline void go(float x, float y, bool lay) {
  tx = x, ty = y;
  if (lay) lay_x = sx, lay_y = sy;
  else lay_x = -1;
}

inline void init() {
  if (!bg_day) {
    bg_day = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    bg_night = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    make_bg(bg_day, false), make_bg(bg_night, true);
  }
  plan_frame();
  nr = nn = built = 0;
  sx = ax_[0], sy = ay_[0];
  job = BRIDGE, job_t = 0, prey = -1;
  start_edge(-1);
  for (auto &b : bug) b.state = 0;
  rain_t = 0, flick = 0;
}

inline void tear_down() {  // eat the spiral from the hub outward, then the radii
  job = TEAR_SPIRAL, job_i = built - 1;
  go(hx, hy, false);
}

inline void tap(int x, int y) {
  flick = 3;
  for (int k = 0; k + 1 < built; k++) {
    float x0, y0, x1, y1;
    node_xy(k, x0, y0), node_xy(k + 1, x1, y1);
    if (fabsf((x0 + x1) / 2 - x) < 5 && fabsf((y0 + y1) / 2 - y) < 5) seg[k] = S_BROKEN;
  }
  for (int i = 0; i < nr; i++)
    if (rad_ok[i])
      for (float r = 8; r < rlen[i]; r += 3)
        if (fabsf(hx + rcos[i] * r - x) < 2.5f && fabsf(hy + rsin[i] * r - y) < 2.5f) rad_ok[i] = S_BROKEN;
  for (auto &b : bug)
    if (b.state == 2 && fabsf(b.x - x) < 5 && fabsf(b.y - y) < 5) b.state = 1, b.vy = -0.8f;  // shaken free
}

inline int broken_count() {
  int n = 0;
  for (int k = 0; k + 1 < built; k++) n += seg[k] == S_BROKEN;
  for (int i = 0; i < nr; i++) n += (rad_ok[i] == S_BROKEN) * 4;
  return n;
}

inline bool on_web(float x, float y, int &k_hit) {  // is there a sticky strand right here?
  float dx = x - hx, dy = y - hy, r = sqrtf(dx * dx + dy * dy);
  if (r < 8 || built < 2) return false;
  float a = atan2f(dy, dx), base = a - ra[0];
  while (base < 0) base += 6.2832f;
  while (base >= 6.2832f) base -= 6.2832f;
  int s0 = (int) (base / (6.2832f / nr)) % nr;
  for (int q = 0; q < 2; q++) {  // only the strands in this sector (and the one before, for the jitter)
    int i = (s0 + nr - q) % nr, j = (i + 1) % nr;
    float da = a - ra[i], span = ra[j] - ra[i];
    while (da < 0) da += 6.2832f;
    while (da >= 6.2832f) da -= 6.2832f;
    while (span <= 0) span += 6.2832f;
    if (da > span) continue;
    float t = da / span;
    for (int k = i; k + 1 < built; k += nr) {
      if (seg[k] != S_OK) continue;
      float rs = rlen[i] * node_f[k] * (1 - t) + rlen[j] * node_f[k + 1] * t;
      if (fabsf(r - rs) < 1.3f) {
        k_hit = k;
        return true;
      }
    }
  }
  return false;
}

inline void arrive() {  // the spider reached her target: what next
  lay_x = -1;
  switch (job) {
    case BRIDGE:
    case FRAME:
      path_arrive();
      return;
    case RAD_OUT:  // out along a new radius, laying it
      rad_ok[job_i] = S_OK;
      job = RAD_BACK;
      go(hx, hy, false);
      return;
    case RAD_BACK: {
      int next = -1;
      for (int i = 0; i < nr; i++) {  // alternate sides, as they do
        int c = (i % 2) ? (job_i + nr / 2 + i / 2) % nr : (job_i + 1 + i / 2) % nr;
        if (!rad_ok[c]) {
          next = c;
          break;
        }
      }
      if (next < 0) {
        job = SPIRAL, job_i = 0;
        float x, y;
        node_xy(0, x, y);
        go(x, y, false);
      } else job = RAD_OUT, job_i = next, go(hx + rcos[next] * rlen[next], hy + rsin[next] * rlen[next], true);
      return;
    }
    case SPIRAL:
      if (job_i > 0) seg[job_i - 1] = S_OK;
      built = job_i + 1;
      if (job_i + 1 < nn) {
        job_i++;
        float x, y;
        node_xy(job_i, x, y);
        go(x, y, true);
      } else {
        job = REST, web_done_at = utc_now();
        go(hx, hy, false);
      }
      return;
    case TO_BUG:
      job = WRAP, job_t = 0;
      return;
    case CARRY:
      job = EAT, eat_t = 600;
      return;
    case MEND_GO: {
      float x, y;
      node_xy(job_i + 1, x, y);
      job = MEND_LAY;
      go(x, y, true);
      return;
    }
    case MEND_LAY:
      seg[job_i] = S_OK;
      job = MEND_BACK;
      go(hx, hy, false);
      return;
    case MEND_BACK: job = REST; return;
    case TEAR_SPIRAL:
      while (job_i >= 0 && !seg[job_i]) job_i--;
      if (job_i >= 0) {
        seg[job_i] = 0, built = job_i + 1;
        float x, y;
        node_xy(job_i, x, y);
        job_i--;
        go(x, y, false);
      } else {
        built = 0, job = TEAR_RADII, job_i = 0;
        go(hx, hy, false);
      }
      return;
    case TEAR_RADII:
      while (job_i < nr && !rad_ok[job_i]) job_i++;
      if (job_i < nr) {
        if (fabsf(sx - hx) < 1 && fabsf(sy - hy) < 1) go(hx + rcos[job_i] * rlen[job_i], hy + rsin[job_i] * rlen[job_i], false);
        else rad_ok[job_i] = 0, job_i++, go(hx, hy, false);
      } else {  // keep the frame, spin a fresh web inside it
        for (int k = 0; k < NV; k++) frame_ok[k] = S_OK, anchor_ok[k] = 1;
        plan_web();
        job = RAD_BACK, job_i = 0;
        go(hx, hy, false);
      }
      return;
    default: return;
  }
}

inline void step() {
  float t = frame_no * 0.02f;
  bool night = dark();
  // weather
  wind = std::max(0.0f, 0.35f * sinf(t * 0.05f) + 0.25f * sinf(t * 0.17f + 1) + 0.1f);
  if (rnd() % 2000 == 0) flick = std::max(flick, 1.5f + frand());  // a gust
  flick *= 0.97f;
  float sw = (wind + flick) * 1.2f;
  sway_x = sinf(t * 1.3f) * sw + sinf(t * 3.1f) * flick * 0.6f, sway_y = cosf(t * 0.9f) * sw * 0.4f;
  if (flick > 1.2f && built > 2 && rnd() % 80 == 0) seg[rnd() % (built - 1)] = S_BROKEN;  // gusts snap strands
  if (rain_t > 0) rain_t--;
  else if (rnd() % 40000 == 0) {
    rain_t = 2400 + rnd() % 3600;
    for (int k = 0; k < NRAIN; k++) rain_x[k] = frange(0, W), rain_y[k] = frange(0, H);
  }
  if (rain_t)
    for (int k = 0; k < NRAIN; k++) {
      rain_y[k] += 3.5f, rain_x[k] += 0.4f;
      int kh;
      if (on_web(rain_x[k], rain_y[k], kh)) {
        if (rnd() % 900 == 0) seg[kh] = S_BROKEN;
        else dew[kh] = 255;
      }
      if (rain_y[k] > H) rain_y[k] = -2, rain_x[k] = frange(-10, W);
    }
  // dew at dawn, gone by mid-morning
  float rise, set, h = local_hours();
  sun_times(rise, set);
  if (h > rise - 1.2f && h < rise + 0.5f && built > 2 && rnd() % 6 == 0) dew[rnd() % (built - 1)] = 255;
  if (frame_no % 8 == 0)
    for (int k = 0; k < built; k++)
      if (dew[k] && (h > rise + 1.5f || h < rise - 1.2f) && !rain_t) dew[k]--;
  // the evening rebuild, or when it is in tatters
  bool resting = job == REST;
  if (resting && built > 20) {
    bool evening = h > set + 0.8f && h < set + 3 && utc_now() - web_done_at > 4 * 3600;
    if (evening || broken_count() > built * 0.35f) tear_down();
  }
  // insects
  if (!night || rnd() % 3 == 0)
    if (rnd() % 1500 == 0)
      if (Bug *b = new_bug()) {
        bool left = rnd() % 2;
        *b = {left ? -3.0f : W + 3.0f, frange(30, 140), left ? frange(0.4f, 1.0f) : -frange(0.4f, 1.0f), frange(-0.3f, 0.3f),
              (int8_t) (night ? 1 : rnd() % 3), 1, 0};
      }
  for (int n = 0; n < NBUG; n++) {
    Bug &b = bug[n];
    if (b.state == 1) {
      b.vx += frange(-0.08f, 0.08f), b.vy += frange(-0.1f, 0.1f);
      b.vy *= 0.95f;
      b.x += b.vx, b.y += b.vy;
      int kh;
      if (on_web(b.x, b.y, kh) && rnd() % 3 == 0) b.state = 2, b.t = 0;
      if (b.x < -6 || b.x > W + 6 || b.y < -6 || b.y > H + 6) b.state = 0;
    } else if (b.state == 2) {
      b.t++;
      int kh;
      if (b.t % 40 == 0 && on_web(b.x, b.y, kh) && rnd() % 12 == 0) {  // struggling tears the strand
        seg[kh] = S_BROKEN;
        if (b.kind == 1 && rnd() % 2) b.state = 1, b.vy = -0.6f;  // a moth gets away
      }
      if (b.t > 4000) b.state = 0;
    }
  }
  // the spider
  if (job == REST) {
    if (prey < 0)
      for (int n = 0; n < NBUG; n++)
        if (bug[n].state == 2) {
          prey = n, job = TO_BUG;
          go(bug[n].x, bug[n].y, false);
          break;
        }
    if (job == REST && built > 2 && rnd() % 40 == 0) {  // mend a broken strand
      int cands = 0, pick = -1;
      for (int k = 0; k + 1 < built; k++)
        if (seg[k] == S_BROKEN && rnd() % (++cands) == 0) pick = k;
      if (pick >= 0) {
        float x, y;
        node_xy(pick, x, y);
        job = MEND_GO, job_i = pick;
        go(x, y, false);
      }
      for (int i = 0; i < nr && job == REST; i++)
        if (rad_ok[i] == S_BROKEN) job = RAD_OUT, job_i = i, go(hx + rcos[i] * rlen[i], hy + rsin[i] * rlen[i], true);
    }
  }
  if (job == TO_BUG && prey >= 0 && bug[prey].state != 2) job = REST, prey = -1, go(hx, hy, false);
  if (job == TO_BUG && prey >= 0) tx = bug[prey].x, ty = bug[prey].y;
  if (job == WRAP) {
    job_t++;
    float a = job_t * 0.25f;
    sx = bug[prey].x + cosf(a) * 2, sy = bug[prey].y + sinf(a) * 2;
    if (job_t > 160) bug[prey].state = 3, job = CARRY, go(hx, hy, false);
  } else if (job == EAT) {
    if (--eat_t <= 0) bug[prey].state = 0, prey = -1, job = REST;
  } else if (job != REST || fabsf(sx - tx) + fabsf(sy - ty) > 0.5f) {
    float dx = tx - sx, dy = ty - sy, d = sqrtf(dx * dx + dy * dy);
    float sp = (lay_x >= 0 || job == BRIDGE || job == FRAME ? 0.55f : 0.9f) * (job == TO_BUG ? 2.2f : 1) * (job == TEAR_SPIRAL || job == TEAR_RADII ? 1.4f : 1);
    if (d <= sp) {
      sx = tx, sy = ty;
      arrive();
    } else sx += dx / d * sp, sy += dy / d * sp;
  }
  if (tight_k >= 0 && (tight_t += 0.025f) >= 1) settle_taut();  // the slack line drawing straight
  if (job == CARRY && prey >= 0) bug[prey].x = sx, bug[prey].y = sy + 2, bug[prey].state = 4;
  if (job == EAT && prey >= 0) bug[prey].x = hx, bug[prey].y = hy + 2;
}

// drawing: everything sways with the hub, the frame stays put
inline void sway(float x, float y, int &ox, int &oy) {
  float d = sqrtf((x - hx) * (x - hx) + (y - hy) * (y - hy)), w = std::max(0.0f, 1 - d / 62);
  ox = (int) (x + sway_x * w + 0.5f), oy = (int) (y + sway_y * w + 0.5f);
}
inline void silk_px(int x, int y, uint16_t c) {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  uint16_t &p = px[y * W + x];
  p = ((p & 0xF7DE) >> 1) + ((c & 0xF7DE) >> 1);
}
inline void line(float x0, float y0, float x1, float y1, uint16_t c, bool sw) {
  int ax, ay, bx, by;
  if (sw) sway(x0, y0, ax, ay), sway(x1, y1, bx, by);
  else ax = (int) (x0 + 0.5f), ay = (int) (y0 + 0.5f), bx = (int) (x1 + 0.5f), by = (int) (y1 + 0.5f);
  int dx = abs(bx - ax), dy = -abs(by - ay), sx_ = ax < bx ? 1 : -1, sy_ = ay < by ? 1 : -1, err = dx + dy;
  for (int n = 0; n < 400; n++) {
    silk_px(ax, ay, c);
    if (ax == bx && ay == by) break;
    int e2 = 2 * err;
    if (e2 >= dy) err += dy, ax += sx_;
    if (e2 <= dx) err += dx, ay += sy_;
  }
}

inline void draw_bug(const Bug &b, bool night) {
  int x = (int) b.x, y = (int) b.y;
  if (b.state >= 3) {  // a silk parcel
    put(x, y, rgb(236, 236, 228)), put(x, y + 1, rgb(214, 214, 206)), put(x + 1, y, rgb(222, 222, 214));
    return;
  }
  int f = b.state == 2 ? (b.t / 3) & 1 : (frame_no / 2) & 1;
  if (b.kind == 0) {  // fly
    put(x, y, rgb(30, 30, 34)), put(x + 1, y, rgb(30, 30, 34));
    put(x, y - 1, f ? rgb(200, 210, 220) : rgb(150, 160, 170));
  } else if (b.kind == 1) {  // moth
    uint16_t c = night ? rgb(200, 190, 160) : rgb(170, 150, 110);
    put(x, y, c), put(x + 1, y, c), put(x - 1, y - f, c), put(x + 2, y - f, c);
  } else put(x, y, night ? rgb(210, 210, 190) : rgb(50, 46, 40));  // gnat
}

inline void draw_spider() {
  int x, y;
  sway(sx, sy, x, y);
  uint16_t ab = rgb(150, 92, 40), dk = rgb(60, 36, 20), leg = rgb(90, 60, 34);
  bool at_hub = job == REST || job == EAT;  // head down at the hub
  int dir = at_hub ? 1 : -1;
  for (int k = -1; k <= 1; k += 2) {  // legs
    put(x + k * 2, y - 1, leg), put(x + k * 3, y - 2, leg), put(x + k * 2, y + 1, leg), put(x + k * 3, y + 2, leg);
    put(x + k * 2, y, leg), put(x + k * 3, y + (frame_no / 6 % 2), leg);
  }
  rect(x - 1, y - dir * 1 - (dir > 0 ? 2 : 0), 3, 3, ab);  // abdomen above when head down
  put(x, y - dir * 2, rgb(240, 230, 210)), put(x - 1, y - dir * 2, dk);
  put(x, y, dk), put(x, y + dir, dk);  // head
}

inline void draw() {
  bool night = dark();
  memcpy(px, night ? bg_night : bg_day, W * H * 2);
  uint16_t silk = night ? rgb(150, 160, 176) : rgb(244, 246, 250), anchor = night ? rgb(120, 128, 140) : rgb(220, 224, 230);
  // bridge, anchor threads and frame
  for (int k = 0; k < NV; k++) {
    if (anchor_ok[k]) line(vx_[k], vy_[k], ax_[k], ay_[k], anchor, false);
    if (frame_ok[k]) line(vx_[k], vy_[k], vx_[(k + 1) % NV], vy_[(k + 1) % NV], silk, false);
  }
  if (tight_k >= 0) {  // the slack line being pulled taut toward the straight one
    int b = (tight_k + 1) % NV;
    float len[8], tot = 0;
    len[0] = 0;
    for (int i = 1; i < ntp; i++) tot += hypotf(tp[i][0] - tp[i - 1][0], tp[i][1] - tp[i - 1][1]), len[i] = tot;
    float e = tight_t * tight_t * (3 - 2 * tight_t), px0 = tp[0][0], py0 = tp[0][1];
    for (int i = 1; i <= ntp; i++) {
      float qx, qy;
      if (i == ntp) qx = vx_[b], qy = vy_[b];
      else {
        float f = len[i] / (tot + 1e-3f), cx = vx_[tight_k] + (vx_[b] - vx_[tight_k]) * f, cy = vy_[tight_k] + (vy_[b] - vy_[tight_k]) * f;
        qx = tp[i][0] + (cx - tp[i][0]) * e, qy = tp[i][1] + (cy - tp[i][1]) * e;
      }
      line(px0, py0, qx, qy, silk, false);
      px0 = qx, py0 = qy;
    }
  }
  if (job == BRIDGE || job == FRAME)  // her drag line, paying out behind her
    for (int i = 0; i < wpi; i++) line(wp[i][0], wp[i][1], i + 1 < wpi ? wp[i + 1][0] : sx, i + 1 < wpi ? wp[i + 1][1] : sy, i == 0 && job_i < 0 ? anchor : silk, false);
  for (int i = 0; i < nr; i++)
    if (rad_ok[i] == S_OK) line(hx, hy, hx + rcos[i] * rlen[i], hy + rsin[i] * rlen[i], silk, true);
  for (int k = 0; k + 1 < built; k++) {
    if (seg[k] != S_OK) continue;
    float x0, y0, x1, y1;
    node_xy(k, x0, y0), node_xy(k + 1, x1, y1);
    line(x0, y0, x1, y1, silk, true);
  }
  if (lay_x >= 0) line(lay_x, lay_y, sx, sy, silk, true);  // the thread she is laying now
  // dew and raindrops on the silk: beads that catch the light
  float rise, set, h = local_hours();
  sun_times(rise, set);
  bool sunlit = h > rise - 0.3f && h < rise + 2;
  for (int k = 0; k + 1 < built; k++) {
    if (!dew[k] || seg[k] != S_OK) continue;
    float x0, y0, x1, y1;
    node_xy(k, x0, y0), node_xy(k + 1, x1, y1);
    for (int q = 1; q <= 2; q++) {
      int x, y;
      sway(x0 + (x1 - x0) * q / 3, y0 + (y1 - y0) * q / 3, x, y);
      put(x, y, rgb(230, 244, 255));
      if (sunlit && ((frame_no / 5 + k * 7 + q) % 23) == 0) add_light(x, y - 1, 120, 120, 100), add_light(x - 1, y, 80, 80, 60), add_light(x + 1, y, 80, 80, 60);
    }
  }
  for (auto &b : bug)
    if (b.state) {
      if (b.state == 2) {
        int x, y;
        sway(b.x, b.y, x, y);
        Bug c = b;
        c.x = x + ((b.t / 2) % 3 == 0 ? 1 : 0), c.y = y;
        draw_bug(c, night);
      } else draw_bug(b, night);
    }
  draw_spider();
  if (rain_t)
    for (int k = 0; k < NRAIN; k++) {
      int x = (int) rain_x[k], y = (int) rain_y[k];
      silk_px(x, y, rgb(200, 214, 230)), silk_px(x, y - 1, rgb(200, 214, 230)), silk_px(x, y - 2, rgb(170, 184, 200));
    }
}
}  // namespace spider
}  // namespace diorama
