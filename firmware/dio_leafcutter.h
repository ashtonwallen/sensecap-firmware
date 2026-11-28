// Leafcutter ants: a patch of jungle floor from above, the nest below in cross-section.
// Foragers wander out, find plants, cut green pieces and carry them home, laying a scent trail
// as they go; others follow the scent, so trails grow where the leaves are good and fade where
// they run out. The leaves go down to the fungus garden, which grows; waste goes to its own chamber.
// Small minims ride on some of the leaves. Tap: drop a fresh pile of leaves there.
#pragma once

namespace diorama {
namespace leafcut {
static const int FLOOR = 100, GW = 80, GH = 50, NA = 110, NSRC = 9, MAXLEAF = 180;
static const float NX = 80, NY = 91;  // nest entrance
enum { OUT, CUT, HOME, LOST, DOWN, UP, GARDEN };
struct Ant { float x, y, a; int8_t state, minim; int16_t t; float path; };
struct Src { float x, y, r; int16_t leaf, cap; uint8_t pile, bites; uint8_t ox[MAXLEAF], oy[MAXLEAF]; };

inline Ant ant[NA];
inline Src src[NSRC];
inline float *trail = nullptr;  // scent per 2x2 cell (in PSRAM)
inline uint16_t *litter = nullptr, *cleared = nullptr, *under = nullptr;
inline float fungus = 0.35f, waste = 0.1f;
inline int16_t fung_order[1200], waste_order[400];
inline int nfung = 0, nwaste = 0;
inline uint16_t fung_px[1200], waste_px[400];

// underground paths (cross-section): entrance shaft down to the garden, garden to the dump
static const float DOWN_P[][2] = {{80, 100}, {79, 108}, {74, 115}, {66, 121}, {58, 127}};
static const float DUMP_P[][2] = {{66, 132}, {84, 138}, {102, 141}, {118, 142}};
static const int NDOWN = 5, NDUMP = 4;
static const float GCX = 52, GCY = 130, GRX = 24, GRY = 12;  // fungus chamber
static const float WCX = 126, WCY = 142, WRX = 14, WRY = 9;  // waste chamber

inline void path_at(const float (*p)[2], int n, float t, float &x, float &y) {  // t in 0..1 along the polyline
  float f = std::clamp(t, 0.0f, 0.999f) * (n - 1);
  int i = (int) f;
  float u = f - i;
  x = p[i][0] + (p[i + 1][0] - p[i][0]) * u, y = p[i][1] + (p[i + 1][1] - p[i][1]) * u;
}

inline void add_src(float x, float y, float r, int cap, bool pile) {
  int k = -1;
  for (int i = 0; i < NSRC; i++)
    if (src[i].cap == 0) {
      k = i;
      break;
    }
  if (k < 0) {  // replace the emptiest pile
    int best = 1 << 30;
    for (int i = 0; i < NSRC; i++)
      if (src[i].pile && src[i].leaf < best) best = src[i].leaf, k = i;
    if (k < 0) return;
  }
  Src &s = src[k];
  s.x = x, s.y = y, s.r = r, s.cap = std::min(cap, MAXLEAF), s.leaf = s.cap, s.pile = pile, s.bites = 0;
  for (int i = 0; i < s.cap; i++) {  // where each leaf sits, scattered over the plant
    float a = frand() * 6.2832f, d = sqrtf(frand()) * r;
    s.ox[i] = (uint8_t) (int) (cosf(a) * d + 64), s.oy[i] = (uint8_t) (int) (sinf(a) * d * 0.9f + 64);
  }
}

inline void build() {
  litter = (uint16_t *) heap_caps_malloc(W * FLOOR * 2, MALLOC_CAP_SPIRAM);
  cleared = (uint16_t *) heap_caps_malloc(W * FLOOR * 2, MALLOC_CAP_SPIRAM);
  under = (uint16_t *) heap_caps_malloc(W * (H - FLOOR) * 2, MALLOC_CAP_SPIRAM);
  for (int y = 0; y < FLOOR; y++)
    for (int x = 0; x < W; x++) {
      uint32_t r = rnd() % 16;
      uint16_t c = r < 5 ? rgb(118, 92, 60) : (r < 9 ? rgb(134, 104, 66) : (r < 11 ? rgb(96, 76, 50) : (r < 13 ? rgb(152, 122, 74) : rgb(104, 112, 60))));
      if (((x * 13 + y * 7) % 47) == 0) c = rgb(150, 112, 60);  // a dry leaf edge
      litter[y * W + x] = c;
      uint32_t q = rnd() % 5;
      cleared[y * W + x] = q == 0 ? rgb(150, 112, 74) : (q == 1 ? rgb(128, 96, 62) : rgb(140, 104, 68));
    }
  for (int k = 0; k < 18; k++) {  // fallen dead leaves in the litter
    int cx = rnd() % W, cy = rnd() % (FLOOR - 6), lr = 3 + rnd() % 3;
    uint16_t c = (k % 2) ? rgb(150, 110, 50) : rgb(120, 76, 40);
    for (int j = -lr; j <= lr; j++)
      for (int i = -lr * 2; i <= lr * 2; i++)
        if (i * i + 4 * j * j <= 4 * lr * lr && cx + i >= 0 && cx + i < W && cy + j >= 0 && cy + j < FLOOR)
          litter[(cy + j) * W + cx + i] = (j == 0) ? mix(c, rgb(60, 40, 20), 0.4f) : c;
  }
  for (int j = -7; j <= 7; j++)  // the excavated mound round the entrance
    for (int i = -10; i <= 10; i++) {
      float e = i * i / 100.0f + j * j / 49.0f;
      int x = (int) NX + i, y = (int) NY + j;
      if (e <= 1 && y < FLOOR) litter[y * W + x] = cleared[y * W + x] = e < 0.12f ? rgb(30, 18, 12) : ((rnd() % 3) ? rgb(176, 120, 70) : rgb(150, 98, 58));
    }
  int H2 = H - FLOOR;
  for (int y = 0; y < H2; y++)
    for (int x = 0; x < W; x++) {
      uint32_t r = rnd() % 11;
      uint16_t c = mix(rgb(140, 86, 50), rgb(96, 58, 34), y / (float) H2);
      if (r == 0) c = mix(c, rgb(0, 0, 0), 0.2f);
      if (r == 1) c = mix(c, rgb(220, 180, 130), 0.15f);
      if (y < 2) c = rgb(60, 92, 40);  // roots and litter at the top of the section
      under[y * W + x] = c;
    }
  auto dig = [H2](float x, float y, float rx, float ry) {
    for (int j = (int) -ry; j <= (int) ry; j++)
      for (int i = (int) -rx; i <= (int) rx; i++)
        if (i * i / (rx * rx) + j * j / (ry * ry) <= 1) {
          int px_ = (int) x + i, py = (int) y + j - FLOOR;
          if (px_ >= 0 && px_ < W && py >= 2 && py < H2) under[py * W + px_] = rgb(44, 26, 16);
        }
  };
  for (int k = 0; k + 1 < NDOWN; k++)
    for (float t = 0; t <= 1; t += 0.1f) dig(DOWN_P[k][0] + (DOWN_P[k + 1][0] - DOWN_P[k][0]) * t, DOWN_P[k][1] + (DOWN_P[k + 1][1] - DOWN_P[k][1]) * t, 1.6f, 1.6f);
  for (int k = 0; k + 1 < NDUMP; k++)
    for (float t = 0; t <= 1; t += 0.1f) dig(DUMP_P[k][0] + (DUMP_P[k + 1][0] - DUMP_P[k][0]) * t, DUMP_P[k][1] + (DUMP_P[k + 1][1] - DUMP_P[k][1]) * t, 1.4f, 1.4f);
  for (float t = 0; t <= 1; t += 0.05f) dig(80 + t * 2, 100 + t * 2, 1.6f, 1.6f);  // top of the shaft
  dig(GCX, GCY, GRX, GRY), dig(WCX, WCY, WRX, WRY);
  // fill orders: the garden grows from the floor of its chamber up, ragged; same for the dump
  nfung = nwaste = 0;
  for (int y = (int) (GCY + GRY); y >= (int) (GCY - GRY); y--)
    for (int x = (int) (GCX - GRX); x <= (int) (GCX + GRX); x++) {
      float e = (x - GCX) * (x - GCX) / (GRX * GRX) + (y - GCY) * (y - GCY) / (GRY * GRY);
      if (e <= 0.86f && nfung < 1200) {
        fung_order[nfung] = (int16_t) ((y - FLOOR) * W + x);
        uint32_t r = rnd() % 7;
        fung_px[nfung++] = r == 0 ? rgb(250, 250, 242) : (r < 3 ? rgb(214, 212, 196) : (r == 3 ? rgb(176, 170, 150) : rgb(232, 230, 216)));
      }
    }
  for (int k = 0; k < nfung; k++) {  // ragged top: jitter neighbours
    int j = std::min(nfung - 1, k + (int) (rnd() % 30));
    std::swap(fung_order[k], fung_order[j]), std::swap(fung_px[k], fung_px[j]);
  }
  for (int y = (int) (WCY + WRY); y >= (int) (WCY - WRY); y--)
    for (int x = (int) (WCX - WRX); x <= (int) (WCX + WRX); x++) {
      float e = (x - WCX) * (x - WCX) / (WRX * WRX) + (y - WCY) * (y - WCY) / (WRY * WRY);
      if (e <= 0.86f && nwaste < 400) {
        waste_order[nwaste] = (int16_t) ((y - FLOOR) * W + x);
        uint32_t r = rnd() % 4;
        waste_px[nwaste++] = r == 0 ? rgb(70, 66, 56) : (r == 1 ? rgb(110, 98, 80) : rgb(92, 84, 68));
      }
    }
}

inline void spawn_out(Ant &a) {
  a.x = NX + frange(-1, 1), a.y = NY + frange(-1, 1), a.a = frange(-3.1f, 0.2f), a.state = OUT, a.t = 0, a.minim = 0;
}

inline void step();
inline void init() {
  if (!litter) build(), trail = (float *) heap_caps_malloc(GW * GH * sizeof(float), MALLOC_CAP_SPIRAM);
  for (int i = 0; i < GW * GH; i++) trail[i] = 0;
  for (auto &s : src) s.cap = 0;
  add_src(26, 24, 15, 180, false);   // a big shrub
  add_src(134, 30, 12, 150, false);  // a sapling
  add_src(140, 78, 7, 70, false);
  add_src(22, 76, 8, 80, false);
  for (int i = 0; i < NA; i++) {
    Ant &a = ant[i];
    if (i < 8) a.state = GARDEN, a.x = GCX + frange(-12, 12), a.y = GCY + frange(0, 6), a.t = 0, a.path = 0, a.minim = 0;
    else spawn_out(a), a.t = -(int) (rnd() % 1500);  // still inside, coming out over the first minute
  }
  fungus = 0.35f, waste = 0.1f;
  for (int k = 0; k < 600; k++) step();
}

inline void tap(int x, int y) {
  if (y < FLOOR - 4) add_src(x, y, 5, 70, true);
}

inline float smell(float x, float y) {
  int cx = (int) x >> 1, cy = (int) y >> 1;
  if (cx < 0 || cy < 0 || cx >= GW || cy >= GH) return -1;
  return trail[cy * GW + cx];
}
inline void lay(float x, float y, float amt) {
  int cx = (int) x >> 1, cy = (int) y >> 1;
  if (cx >= 0 && cy >= 0 && cx < GW && cy < GH) trail[cy * GW + cx] = std::min(8.0f, trail[cy * GW + cx] + amt);
}

inline void step() {
  if (frame_no % 4 == 0)
    for (int i = 0; i < GW * GH; i++) trail[i] *= 0.9988f;  // the scent fades over a few minutes
  for (auto &s : src)  // plants put out new leaves, slowly; piles do not
    if (s.cap && !s.pile && s.leaf < s.cap && rnd() % 160 == 0) s.leaf++;
  fungus = std::max(0.05f, fungus * 0.99998f);  // eaten by the colony; leaves keep it growing
  waste *= 0.999994f;  // settles and compacts
  for (auto &a : ant) {
    switch (a.state) {
      case OUT:
      case HOME:
      case LOST: {
        if (a.t < 0) {  // not out yet
          a.t++;
          a.x = -50;
          if (a.t == 0) spawn_out(a);
          break;
        }
        a.t++;
        bool home = a.state != OUT;
        float hx = NX - a.x, hy = NY - a.y, hd = sqrtf(hx * hx + hy * hy) + 0.01f;
        // sniff ahead, a little left and a little right; also feel the way home (path integration)
        float best = -1e9f, ba = a.a;
        for (int k = -1; k <= 1; k++) {
          float aa = a.a + k * 0.55f, sx = a.x + cosf(aa) * 4, sy = a.y + sinf(aa) * 4;
          float s = smell(sx, sy);
          if (s < 0) continue;
          float toward = (cosf(aa) * hx + sinf(aa) * hy) / hd;
          float score = s * (home ? 0.8f : 1.2f) + (home ? 2.2f : -0.25f) * toward + frange(0, 0.35f);
          if (score > best) best = score, ba = aa;
        }
        a.a += (ba - a.a) * 0.35f + frange(-0.12f, 0.12f) * (smell(a.x, a.y) > 0.5f ? 0.4f : 1.5f);
        float sp = a.state == HOME ? 0.33f : 0.48f;
        a.x += cosf(a.a) * sp, a.y += sinf(a.a) * sp;
        if (a.x < 1 || a.x > W - 2) a.a = 3.1416f - a.a, a.x = std::clamp(a.x, 1.0f, W - 2.0f);
        if (a.y < 1 || a.y > FLOOR - 3) a.a = -a.a, a.y = std::clamp(a.y, 1.0f, FLOOR - 3.0f);
        if (a.state == HOME) lay(a.x, a.y, 0.6f);
        else if (a.state == OUT && smell(a.x, a.y) > 0.3f) lay(a.x, a.y, 0.05f);  // keeping the trail fresh
        if (home && hd < 2.5f) {  // in at the entrance
          if (a.state == HOME) a.state = DOWN, a.path = 0;
          else spawn_out(a), a.t = -(int) (rnd() % 200);
        }
        if (a.state == OUT) {
          if (a.t > 2200) a.state = LOST;  // found nothing: go home
          for (auto &s : src)
            if (s.cap && s.leaf > 0 && fabsf(a.x - s.x) < s.r && fabsf(a.y - s.y) < s.r * 0.9f) {
              a.state = CUT, a.t = 60 + rnd() % 90;
              if (++s.bites >= (s.pile ? 3 : 5)) s.bites = 0, s.leaf--;  // several pieces to a leaf
              break;
            }
        }
        break;
      }
      case CUT:
        if (--a.t <= 0) a.state = HOME, a.t = 0, a.minim = rnd() % 4 == 0, a.a += 3.1416f;
        break;
      case DOWN:
        a.path += 0.012f;
        path_at(DOWN_P, NDOWN, a.path, a.x, a.y);
        if (a.path >= 1) {
          fungus = std::min(1.0f, fungus + 0.0012f);
          waste = std::min(1.0f, waste + 0.0004f);
          a.state = UP;
        }
        break;
      case UP:
        a.path -= 0.016f;
        path_at(DOWN_P, NDOWN, a.path, a.x, a.y);
        if (a.path <= 0) spawn_out(a), a.t = -(int) (rnd() % 120);
        break;
      case GARDEN:  // tend the garden; now and then take rubbish to the dump
        a.t++;
        if (a.path > 0) {
          a.path += a.minim ? -0.01f : 0.01f;
          if (a.path >= 1) a.minim = 1;
          if (a.path <= 0) a.path = 0, a.minim = 0;
          path_at(DUMP_P, NDUMP, std::max(0.0f, a.path), a.x, a.y);
        } else {
          if (a.t % 4 == 0) a.x += frange(-0.6f, 0.6f), a.y += frange(-0.4f, 0.4f);
          a.x = std::clamp(a.x, GCX - GRX + 4, GCX + GRX - 4);
          a.y = std::clamp(a.y, GCY - GRY * fungus + 2, GCY + GRY - 3);
          if (rnd() % 3000 == 0) a.path = 0.01f, a.minim = 0;
        }
        break;
    }
  }
}

inline void draw() {
  // the floor: cleared trail where the scent is strong
  for (int y = 0; y < FLOOR; y++) {
    const float *row = trail + (y >> 1) * GW;
    for (int x = 0; x < W; x++) {
      float s = row[x >> 1];
      int i = y * W + x;
      px[i] = s > 1.6f ? cleared[i] : (s > 0.5f ? (uint16_t) (((litter[i] & 0xF7DE) >> 1) + ((cleared[i] & 0xF7DE) >> 1)) : litter[i]);
    }
  }
  memcpy(px + FLOOR * W, under, W * (H - FLOOR) * 2);
  int nf = (int) (fungus * nfung), nw = (int) (waste * nwaste);
  for (int k = 0; k < nf; k++) px[FLOOR * W + fung_order[k]] = fung_px[k];
  for (int k = 0; k < nw; k++) px[FLOOR * W + waste_order[k]] = waste_px[k];
  // plants and piles
  for (auto &s : src) {
    if (!s.cap) continue;
    if (!s.pile) {  // stem in the middle
      put((int) s.x, (int) s.y, rgb(80, 56, 30)), put((int) s.x + 1, (int) s.y, rgb(80, 56, 30));
    }
    for (int i = 0; i < s.leaf; i++) {
      int x = (int) s.x + s.ox[i] - 64, y = (int) s.y + s.oy[i] - 64;
      uint16_t c = (i % 3 == 0) ? rgb(70, 150, 60) : ((i % 3 == 1) ? rgb(50, 124, 46) : rgb(96, 170, 70));
      if (s.pile) c = (i % 2) ? rgb(120, 180, 70) : rgb(70, 140, 50);
      put(x, y, c), put(x + 1, y, c);
      if (!s.pile) put(x, y + 1, mix(c, rgb(0, 0, 0), 0.25f));
    }
  }
  // ants
  uint16_t body = rgb(150, 44, 18), dark_ = rgb(60, 18, 8), leafc = rgb(110, 200, 70), leafd = rgb(70, 160, 50);
  for (auto &a : ant) {
    if (a.state <= LOST && a.t < 0) continue;
    int x = (int) a.x, y = (int) a.y;
    if (a.state == DOWN || a.state == UP || a.state == GARDEN) {
      put(x, y, body), put(x + 1, y, dark_);
      if (a.state == DOWN) put(x, y - 1, leafc), put(x + 1, y - 1, leafd);
      if (a.state == GARDEN && a.path > 0 && !a.minim) put(x, y - 1, rgb(110, 98, 80));
      continue;
    }
    int dx = (int) roundf(cosf(a.a)), dy = (int) roundf(sinf(a.a));
    put(x, y, body), put(x - dx, y - dy, dark_);
    if (a.state == CUT) put(x + dx, y + dy, (frame_no / 3) & 1 ? leafc : body);
    if (a.state == HOME) {  // the leaf held up like a flag
      put(x, y - 1, leafc), put(x + 1, y - 1, leafd), put(x, y - 2, leafc), put(x + 1, y - 2, leafc);
      if (a.minim) put(x + 1, y - 2, dark_);
    }
  }
  rect(0, FLOOR - 1, W, 1, rgb(54, 40, 26));  // where the cut-away begins
}
}  // namespace leafcut
}  // namespace diorama
