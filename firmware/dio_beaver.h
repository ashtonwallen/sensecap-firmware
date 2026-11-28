// Beaver dam: a stream valley seen from above at a slant. Beavers fell trees (they topple, the
// stumps stay, suckers grow back), cut the trunks into sticks and drag them, with mud from the
// bottom, to the dam. They always work the lowest point of the crest, where the water spills, so
// the dam rises evenly, the pond backs up the valley and drowns the low trees, and a lodge goes
// up in the middle of it. Spring floods (more often March to May, by the real month) breach the
// dam and they mend it. Busiest at dusk and through the night. Tap: drop a log in the water there.
#pragma once

namespace diorama {
namespace beaver {
static const int DY = 114, NT = 22, NB = 5, NLOG = 6;
static const float MAXH = 5.6f;  // tallest dam, above the stream bed
enum { SAPLING, TREE, TOPPLING, LOG, STUMP, SNAG, NONE };
enum { REST, TO_TREE, CHEW, TO_LOG, CARRY, TO_MUD, DIVE, PLACE, HOME, INSIDE };
struct Tree { float x, y, size, fall_a, chew; int16_t t, sticks; uint8_t state, pine, wet; };
struct Beaver { float x, y, vx, vy, tx, ty; int16_t t; uint8_t job, load, kit, target_tree, out; int8_t parent; };
struct Float { float x, y; int16_t t; uint8_t on; };
struct State {
  Tree tree[NT];
  Beaver bv[NB];
  Float logs[NLOG];
  float crest[W];  // dam crest height along x (0 where there is no dam)
  float L, Lq, flood, lodge_x, lodge_y, lodge;
  int dam_x0, dam_x1, spill_x, flood_t, rebuild, dark_was, season;
  bool dirty;
};
inline State *S = nullptr;
inline float *hgt = nullptr;      // terrain height
inline uint8_t *pond = nullptr;   // 1 where the pond is
inline uint16_t *ground = nullptr, *canvas = nullptr;

inline float cx_at(float y) { return 80 + 14 * sinf(y * 0.035f) + 6 * sinf(y * 0.09f + 1); }
inline float base_at(float y) { return 10 + (160 - y) * 0.06f; }
inline float H_(int x, int y) { return hgt[std::clamp(y, 0, H - 1) * W + std::clamp(x, 0, W - 1)]; }
inline bool wet(int x, int y) {
  if (x < 0 || y < 0 || x >= W || y >= H) return false;
  if (pond[y * W + x]) return true;
  return fabsf(x - cx_at(y)) < 1.6f + (S->flood > 0 && y > DY ? S->flood * 2.5f : 0);
}

inline bool dark_now() {
  float lh = local_hours(), r, s;
  sun_times(r, s);
  return lh < r - 0.3f || lh > s + 0.4f;
}
inline int season() { return month == 12 || month <= 3 ? 0 : (month <= 5 ? 1 : (month <= 8 ? 2 : 3)); }

inline void build_ground() {
  hgt = (float *) heap_caps_malloc(W * H * 4, MALLOC_CAP_SPIRAM);
  pond = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  ground = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  canvas = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      float d = fabsf(x - cx_at(y));
      hgt[y * W + x] = base_at(y) + 0.004f * d * d + 0.06f * d + 0.25f * sinf(x * 0.31f) * sinf(y * 0.27f) * std::min(1.0f, d / 6);
    }
}

// Terrain colour: meadow, banks and slopes, lit from the upper left; season and night tint it.
inline void paint_ground(bool dark) {
  int se = season();
  uint16_t g1 = se == 0 ? rgb(120, 116, 80) : (se == 3 ? rgb(130, 128, 64) : rgb(84, 140, 64));
  uint16_t g2 = se == 0 ? rgb(100, 96, 66) : (se == 3 ? rgb(112, 112, 56) : rgb(70, 120, 54));
  uint32_t seed = 12345;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      seed = seed * 1103515245u + 12345u;
      float h = H_(x, y), sh = (H_(x - 1, y - 1) - H_(x + 1, y + 1)) * 0.6f;
      float d = fabsf(x - cx_at(y));
      uint16_t c = ((seed >> 16) & 7) < 3 ? g2 : g1;
      if (d < 4.5f) c = mix(rgb(104, 84, 58), c, (d - 1.6f) / 3);  // muddy banks
      if (((seed >> 20) & 255) == 0) c = rgb(140, 136, 130);         // a stone
      if (((seed >> 20) & 255) == 1 && se >= 1 && se <= 2) c = rgb(236, 220, 90);  // buttercups
      c = mix(c, sh > 0 ? rgb(230, 240, 200) : rgb(20, 36, 30), std::min(0.22f, fabsf(sh)));
      c = mix(c, rgb(40, 60, 40), std::clamp((h - 14) * 0.03f, 0.0f, 0.25f));
      if (dark) c = mix(c, rgb(16, 24, 46), 0.6f);
      float hz = 9 + 3 * sinf(x * 0.05f) + 2 * sinf(x * 0.13f + 2);  // far hills and the sky over the valley head
      if (y < hz + 4) c = dark ? mix(rgb(14, 26, 30), rgb(8, 16, 20), (seed >> 18) & 1) : mix(rgb(40, 80, 60), rgb(30, 64, 50), (seed >> 18) & 1);
      if (y < hz) {
        c = dark ? mix(rgb(6, 10, 30), rgb(20, 30, 64), y / hz) : mix(rgb(120, 170, 220), rgb(190, 220, 236), y / hz);
        if (dark && ((seed >> 12) & 63) == 0) c = rgb(210, 210, 230);
      }
      ground[y * W + x] = c;
    }
}

inline float crest_top(int x) { return std::max(S->crest[x], H_(x, DY)); }

inline void fill_pond() {  // everything upstream of the dam lower than the water, joined to it
  static int16_t *q = nullptr;
  if (!q) q = (int16_t *) heap_caps_malloc(W * H * 2 * 2, MALLOC_CAP_SPIRAM);
  memset(pond, 0, W * H);
  int head = 0, tail = 0;
  for (int x = S->dam_x0; x <= S->dam_x1; x++)
    if (H_(x, DY - 1) < S->L) pond[(DY - 1) * W + x] = 1, q[tail * 2] = x, q[tail * 2 + 1] = DY - 1, tail++;
  while (head < tail) {
    int x = q[head * 2], y = q[head * 2 + 1];
    head++;
    static const int dx[] = {1, -1, 0, 0}, dy[] = {0, 0, -1, 1};
    for (int k = 0; k < 4; k++) {
      int nx = x + dx[k], ny = y + dy[k];
      if (nx < 0 || nx >= W || ny < 0 || ny >= DY) continue;
      if (pond[ny * W + nx] || hgt[ny * W + nx] >= S->L) continue;
      pond[ny * W + nx] = 1, q[tail * 2] = nx, q[tail * 2 + 1] = ny, tail++;
    }
  }
}

inline void compose() {  // ground + water + dam + lodge, redrawn only when one of them changes
  bool dark = S->dark_was;
  memcpy(canvas, ground, W * H * 2);
  uint16_t shallow = dark ? rgb(40, 66, 104) : rgb(80, 150, 170), deep = dark ? rgb(14, 28, 60) : rgb(30, 76, 110);
  uint16_t brown = rgb(140, 110, 70);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int i = y * W + x;
      if (pond[i]) {
        float depth = S->L - hgt[i];
        canvas[i] = mix(shallow, deep, std::min(1.0f, depth / 4.5f));
        if (depth < 0.35f) canvas[i] = mix(canvas[i], ground[i], 0.4f);
      } else if (wet(x, y)) {
        canvas[i] = S->flood > 0.2f && y > DY ? mix(shallow, brown, 0.6f) : shallow;
      }
    }
  // the dam: a bank of sticks and mud, thicker where it is taller
  for (int x = S->dam_x0; x <= S->dam_x1; x++) {
    float h = S->crest[x] - H_(x, DY);
    if (h <= 0.05f) continue;
    int th = 2 + (int) (h * 1.1f);
    for (int k = -th / 2 - 1; k <= th / 2 + 1; k++) {
      int y = DY + k;
      uint32_t r = (x * 7919 + y * 104729) >> 3;
      uint16_t c = (r % 5 == 0) ? rgb(70, 50, 34) : ((r % 5 == 1) ? rgb(150, 118, 80) : rgb(110, 84, 56));
      if (k == -th / 2 - 1) c = rgb(96, 76, 52);  // mud plastered on the upstream face
      if (dark) c = mix(c, rgb(16, 24, 46), 0.5f);
      if (y >= 0 && y < H) canvas[y * W + x] = c;
    }
  }
  if (S->lodge > 0.5f) {  // the lodge: a heap of sticks with mud on top
    float r = 2.5f + sqrtf(S->lodge) * 1.1f;
    int lx = (int) S->lodge_x, ly = (int) S->lodge_y;
    for (int j = -(int) r - 1; j <= (int) r; j++)
      for (int i = -(int) r - 1; i <= (int) r + 1; i++) {
        float e = (i * i) / (r * r) + (j * j) / (r * r * 0.75f);
        if (e > 1) continue;
        uint32_t h = ((lx + i) * 2654435761u) ^ ((ly + j) * 40503u);
        uint16_t c = (h >> 9) % 3 == 0 ? rgb(70, 52, 36) : ((h >> 9) % 3 == 1 ? rgb(146, 116, 82) : rgb(112, 86, 60));
        if (e < 0.25f) c = rgb(104, 86, 62);  // mud cap
        c = mix(c, (i + j) < 0 ? rgb(210, 190, 150) : rgb(30, 20, 14), 0.2f * fabsf(i + j) / r);
        if (dark) c = mix(c, rgb(16, 24, 46), 0.5f);
        int px_ = lx + i, py_ = ly + j;
        if (px_ >= 0 && py_ >= 0 && px_ < W && py_ < H) canvas[py_ * W + px_] = c;
      }
  }
  S->dirty = false;
}

inline void recalc_spill() {
  float lo = 1e9f;
  int lx = S->dam_x0;
  for (int x = S->dam_x0; x <= S->dam_x1; x++) {
    float t = crest_top(x) + 0.0001f * fabsf(x - cx_at(DY));  // ties: nearer the old channel
    if (t < lo) lo = t, lx = x;
  }
  S->spill_x = lx;
}

inline void add_dam(int x, float amt) {  // material on the crest, spread a little either side
  for (int k = -2; k <= 2; k++) {
    int i = std::clamp(x + k, S->dam_x0, S->dam_x1);
    float m = amt * (k == 0 ? 0.5f : (abs(k) == 1 ? 0.2f : 0.05f));
    if (S->crest[i] < H_(i, DY)) S->crest[i] = H_(i, DY);
    S->crest[i] = std::min(S->crest[i] + m, base_at(DY) + MAXH);
  }
  recalc_spill(), S->dirty = true;
}

inline void place_tree(Tree &t, bool sapling) {
  for (int k = 0; k < 40; k++) {
    float x = frange(6, W - 6), y = frange(20, H - 6);
    float d = fabsf(x - cx_at(y));
    if (d < 6 || (y > DY - 3 && y < DY + 5) || hgt[(int) y * W + (int) x] < S->L + 0.3f) continue;
    bool clash = false;
    for (auto &o : S->tree)
      if (&o != &t && o.state != NONE && fabsf(o.x - x) < 6 && fabsf(o.y - y) < 5) clash = true;
    if (clash) continue;
    t = {x, y, sapling ? 0.2f : frange(0.7f, 1.0f), 0, 0, 0, 0, (uint8_t) (sapling ? SAPLING : TREE), (uint8_t) (d > 34 && rnd() % 2), 0};
    return;
  }
  t.state = NONE;
}

inline void pick_lodge() {  // the deepest water a little way up from the dam
  float best = 0.9f;
  for (int y = DY - 40; y < DY - 12; y += 2)
    for (int x = 8; x < W - 8; x += 2)
      if (pond[y * W + x] && S->L - hgt[y * W + x] > best) best = S->L - hgt[y * W + x], S->lodge_x = x, S->lodge_y = y;
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    build_ground();
  }
  memset(S, 0, sizeof(State));
  // the dam spans the valley floor; it starts part built
  S->dam_x0 = W, S->dam_x1 = 0;
  for (int x = 0; x < W; x++)
    if (H_(x, DY) < base_at(DY) + MAXH) S->dam_x0 = std::min(S->dam_x0, x), S->dam_x1 = std::max(S->dam_x1, x);
  float start = frange(2.6f, 4.2f);
  for (int x = S->dam_x0; x <= S->dam_x1; x++)
    S->crest[x] = std::max(H_(x, DY), base_at(DY) + start - 0.25f * fabsf(sinf(x * 0.7f)) - (fabsf(x - cx_at(DY)) < 3 ? 0.4f : 0));
  recalc_spill();
  S->L = crest_top(S->spill_x) - 0.05f, S->Lq = -1;
  S->L = crest_top(S->spill_x) - 0.05f;
  fill_pond();
  S->lodge_x = cx_at(DY - 20), S->lodge_y = DY - 20, S->lodge = frange(4, 14);
  pick_lodge();
  for (auto &t : S->tree) place_tree(t, rnd() % 4 == 0);
  for (int i = 0; i < 4; i++) {  // a few stumps from earlier work
    Tree &t = S->tree[i];
    if (t.state == TREE && !t.pine) t.state = STUMP, t.t = rnd() % 6000;
  }
  for (int i = 0; i < NB; i++) {
    Beaver &b = S->bv[i];
    b.x = S->lodge_x, b.y = S->lodge_y, b.kit = i >= 3, b.parent = b.kit ? (int8_t) (i - 3) : -1;
    b.job = INSIDE, b.t = 50 + rnd() % 600, b.out = 0;
  }
  S->dark_was = dark_now(), S->season = season();
  paint_ground(S->dark_was);
  fill_pond(), compose();
}

inline void tap(int x, int y) {
  for (auto &l : S->logs)
    if (!l.on) {
      l = {(float) x, (float) y, 0, 1};
      if (!wet(x, y)) l.x = cx_at(y);  // dropped on the bank: rolls in
      return;
    }
}

inline Tree *nearest_tree(float x, float y, uint8_t state) {
  Tree *best = nullptr;
  float bd = 1e9f;
  for (auto &t : S->tree) {
    if (t.state != state || t.pine) continue;
    if (state == TREE && t.size < 0.6f) continue;
    float d = hypotf(t.x - x, t.y - y);
    if (state == TREE) d += 2 * fabsf(t.x - cx_at(t.y));  // closest to the water first
    if (d < bd) bd = d, best = &t;
  }
  return best;
}

inline void go(Beaver &b, float x, float y) { b.tx = x, b.ty = y; }

inline void choose_job(Beaver &b) {
  bool busy_time = S->dark_was || hour >= 17 || hour < 8;
  if (b.kit) {  // kits tag along after a parent, or play in the water
    Beaver &p = S->bv[b.parent];
    if (p.job == INSIDE) b.job = HOME, go(b, S->lodge_x, S->lodge_y);
    else b.job = REST, b.t = 40 + rnd() % 80, go(b, p.x + frange(-6, 6), p.y + frange(-6, 6));
    return;
  }
  if (!busy_time && rnd() % 5 < 2) {  // daytime: often asleep in the lodge
    b.job = HOME, go(b, S->lodge_x, S->lodge_y);
    return;
  }
  bool dam_low = crest_top(S->spill_x) < base_at(DY) + MAXH - 0.05f;
  if (!dam_low && S->lodge >= 40 && rnd() % 2) {
    b.job = REST, b.t = 200 + rnd() % 400, go(b, b.x + frange(-10, 10), b.y + frange(-10, 10));
    return;
  }
  if (rnd() % 10 < 3) {  // mud from the bottom by the dam
    b.job = TO_MUD, go(b, S->spill_x + frange(-3, 3), DY - 4 - frange(0, 4));
    return;
  }
  Tree *lg = nearest_tree(b.x, b.y, LOG);
  if (lg) b.job = TO_LOG, b.target_tree = lg - S->tree, go(b, lg->x, lg->y);
  else {
    Tree *t = nearest_tree(b.x, b.y, TREE);
    if (!t) b.job = REST, b.t = 300;
    else b.job = TO_TREE, b.target_tree = t - S->tree, go(b, t->x + (t->x > cx_at(t->y) ? -2 : 2), t->y + 1);
  }
}

inline void deliver(Beaver &b) {  // where this load goes: the lowest point of the dam, or the lodge
  bool lodge = S->lodge < 40 && pond[(int) S->lodge_y * W + (int) S->lodge_x] && (rnd() % 10 < 3 || crest_top(S->spill_x) >= base_at(DY) + MAXH - 0.05f);
  if (lodge) go(b, S->lodge_x + frange(-2, 2), S->lodge_y + frange(-2, 2)), b.load |= 8;
  else go(b, S->spill_x, DY - 2);
  b.job = PLACE;
}

inline void step() {
  // the season and the light set the ground colour
  bool dark = dark_now();
  if (dark != (bool) S->dark_was || season() != S->season) {
    S->dark_was = dark, S->season = season();
    paint_ground(dark), S->dirty = true;
  }
  // spring floods: a surge of water that tears out the lowest part of the dam
  int per = (month >= 3 && month <= 5) ? 20000 : 90000;
  if (S->flood_t == 0 && rnd() % per == 0) S->flood_t = 900;
  float target = crest_top(S->spill_x);
  if (S->flood_t > 0) {
    S->flood_t--;
    S->flood = std::min(1.0f, S->flood + 0.01f);
    if (S->flood_t == 500) {  // the breach
      int c = S->spill_x, w = 3 + rnd() % 4;
      for (int x = c - w; x <= c + w; x++)
        if (x >= S->dam_x0 && x <= S->dam_x1) S->crest[x] = std::max(H_(x, DY), S->crest[x] - (2.4f - 0.2f * abs(x - c)));
      recalc_spill(), S->dirty = true;
      for (auto &b : S->bv)  // everyone out to the dam
        if (!b.kit && b.job == INSIDE) b.t = std::min<int>(b.t, 60 + rnd() % 200);
    }
    target += S->flood * 0.5f;
  } else S->flood = std::max(0.0f, S->flood - 0.004f);
  // leaks: the crest slowly settles where the water runs over it
  if (rnd() % 900 == 0) {
    int x = S->spill_x + (int) (rnd() % 3) - 1;
    if (x >= S->dam_x0 && x <= S->dam_x1 && S->crest[x] > H_(x, DY) + 0.1f) S->crest[x] -= 0.08f, recalc_spill();
  }
  target = crest_top(S->spill_x) + (S->flood_t > 0 ? S->flood * 0.5f : 0);
  if (S->L < target) S->L = std::min(target, S->L + 0.0015f);
  else S->L = std::max(target, S->L - 0.006f);
  float q = floorf(S->L * 20) / 20;
  if (q != S->Lq) {
    S->Lq = q, fill_pond(), S->dirty = true;
    if (S->lodge < 1) pick_lodge();
  }
  if (S->flood > 0 && frame_no % 40 == 0) S->dirty = true;
  // trees: grow, drown, fall, sprout again from the stumps
  int ntree = 0;
  for (auto &t : S->tree) {
    if (t.state == NONE) continue;
    ntree++;
    t.t++;
    bool drowned = pond[(int) t.y * W + (int) t.x] && S->L - H_((int) t.x, (int) t.y) > 0.3f;
    if (drowned && (t.state == TREE || t.state == SAPLING)) {
      if (++t.wet > 200) t.state = SNAG, t.t = 0;
      if (t.state == SAPLING && t.wet > 100) t.state = NONE;
    } else if (frame_no % 8 == 0 && t.wet) t.wet--;
    if (t.state == SAPLING && t.t % 40 == 0 && (t.size += 0.004f) >= 0.7f) t.state = TREE;
    if (t.state == TOPPLING && (t.fall_a += 0.06f) >= 1.0f) t.state = LOG, t.sticks = 4 + (int) (t.size * 4);
    if (t.state == STUMP && t.t > 9000 && rnd() % 600 == 0) {  // suckers come up beside the stump
      float x = t.x, y = t.y;
      place_tree(t, true);
      if (t.state == SAPLING && rnd() % 2) t.x = std::clamp(x + frange(-5, 5), 4.0f, W - 5.0f), t.y = y + frange(-3, 3);
    }
    if (t.state == SNAG && t.t > 30000 && rnd() % 1000 == 0) t.state = NONE;
  }
  if (ntree < NT && rnd() % 1500 == 0)
    for (auto &t : S->tree)
      if (t.state == NONE) {
        place_tree(t, true);
        break;
      }
  // floating logs drift down the stream to the dam, or over it
  for (auto &l : S->logs) {
    if (!l.on) continue;
    l.t++;
    if (pond[(int) l.y * W + (int) l.x]) {
      float dx = S->spill_x - l.x, dy = DY - 2 - l.y, d = hypotf(dx, dy) + 0.01f;
      l.x += dx / d * 0.08f, l.y += dy / d * 0.08f;
      if (d < 2) add_dam(S->spill_x, 0.5f), l.on = 0;  // jammed in the gap: the beavers' work done for them
    } else {
      l.y += 0.35f + S->flood * 0.5f, l.x += (cx_at(l.y) - l.x) * 0.1f;
      if (l.y >= DY - 1 && l.y < DY + 1 && crest_top((int) l.x) > S->L - 0.1f && S->flood < 0.3f) add_dam((int) l.x, 0.5f), l.on = 0;
      if (l.y > H + 4) l.on = 0;
    }
  }
  // beavers
  for (int i = 0; i < NB; i++) {
    Beaver &b = S->bv[i];
    if (b.job == INSIDE) {
      if (--b.t <= 0) {
        bool busy_time = S->dark_was || hour >= 17 || hour < 8 || S->flood_t > 0;
        if (busy_time || rnd() % 3 == 0) b.out = 1, b.x = S->lodge_x + frange(-2, 2), b.y = S->lodge_y + 4, choose_job(b);
        else b.t = 400 + rnd() % 1600;
      }
      continue;
    }
    float dx = b.tx - b.x, dy = b.ty - b.y, d = hypotf(dx, dy);
    bool swim = wet((int) b.x, (int) b.y);
    float sp = (swim ? 0.38f : 0.22f) * (b.kit ? 1.1f : 1.0f);
    if (b.job == CHEW || b.job == DIVE || (b.job == REST && d < 1.5f)) sp = 0;
    if (d > 0.8f && sp > 0) {
      b.vx += (dx / d * sp - b.vx) * 0.15f, b.vy += (dy / d * sp - b.vy) * 0.15f;
      b.x += b.vx, b.y += b.vy;
      continue;
    }
    b.vx *= 0.5f, b.vy *= 0.5f;
    switch (b.job) {
      case REST:
        if (--b.t <= 0) choose_job(b);
        break;
      case HOME:
        b.job = INSIDE, b.t = 400 + rnd() % 1600, b.out = 0;
        break;
      case TO_TREE: {
        Tree &t = S->tree[b.target_tree];
        if (t.state != TREE) choose_job(b);
        else b.job = CHEW, b.t = 0;
        break;
      }
      case CHEW: {
        Tree &t = S->tree[b.target_tree];
        if (t.state != TREE) {
          choose_job(b);
          break;
        }
        t.chew += 0.0025f;
        if (t.chew >= 1) {  // timber: it goes over toward the water
          t.state = TOPPLING, t.fall_a = 0, t.t = 0;
          b.x -= (t.x > cx_at(t.y) ? 3 : -3);
          for (auto &o : S->bv)  // the crash sends them all to the water for a moment
            if (o.job != INSIDE && !wet((int) o.x, (int) o.y) && &o != &b) o.job = REST, o.t = 100, go(o, cx_at(o.y), o.y);
          choose_job(b);
        }
        break;
      }
      case TO_LOG: {
        Tree &t = S->tree[b.target_tree];
        if (t.state != LOG) {
          choose_job(b);
          break;
        }
        if (++b.t < 60) break;  // gnawing off a length
        b.t = 0, b.load = 1;
        if (--t.sticks <= 0) t.state = STUMP, t.t = 0;
        deliver(b);
        break;
      }
      case TO_MUD:
        b.job = DIVE, b.t = 70 + rnd() % 60;
        break;
      case DIVE:
        if (--b.t <= 0) b.load = 2, deliver(b);
        break;
      case PLACE:
        if (b.load & 8) S->lodge += (b.load & 1) ? 0.6f : 0.35f, S->dirty = true;
        else add_dam(S->spill_x, (b.load & 1) ? 0.45f : 0.3f);
        b.load = 0;
        if (rnd() % 4 == 0) b.job = REST, b.t = 60 + rnd() % 200;  // a breather on the dam
        else choose_job(b);
        break;
      default:
        choose_job(b);
    }
  }
  if (S->dirty) compose();
}

inline void draw_tree(const Tree &t, bool dark) {
  int x = (int) t.x, y = (int) t.y, se = season();
  uint16_t bark = t.pine ? rgb(90, 64, 44) : rgb(196, 196, 184), bark2 = rgb(80, 80, 76);
  uint16_t leaf = t.pine ? rgb(36, 84, 56) : (se == 0 ? 0 : (se == 1 ? rgb(150, 206, 90) : (se == 2 ? rgb(70, 150, 60) : (month == 11 ? 0 : rgb(236, 190, 60)))));
  uint16_t leaf2 = t.pine ? rgb(24, 60, 42) : (se == 3 ? rgb(214, 140, 40) : rgb(50, 120, 48));
  if (dark) bark = mix(bark, rgb(16, 24, 46), 0.5f), bark2 = mix(bark2, rgb(16, 24, 46), 0.5f), leaf = leaf ? mix(leaf, rgb(16, 24, 46), 0.55f) : 0, leaf2 = mix(leaf2, rgb(16, 24, 46), 0.55f);
  int h = (int) (6 + 12 * t.size);
  if (t.state == STUMP) {
    put(x, y, bark), put(x + 1, y, bark), put(x, y - 1, rgb(220, 190, 130)), put(x + 1, y - 1, rgb(200, 170, 110));
    return;
  }
  if (t.state == SNAG) {  // drowned: grey and bare, standing in the water
    uint16_t g = dark ? rgb(50, 54, 60) : rgb(150, 150, 146);
    for (int k = 0; k < h; k++) put(x, y - k, g);
    put(x - 1, y - h + 3, g), put(x - 2, y - h + 2, g), put(x + 1, y - h + 5, g), put(x + 2, y - h + 4, g);
    put(x - 1, y + 1, rgb(160, 200, 220)), put(x + 1, y + 1, rgb(160, 200, 220));  // ripples at the foot
    return;
  }
  if (t.state == TOPPLING || t.state == LOG) {  // trunk swinging down toward the water
    float dir = t.x > cx_at(t.y) ? -1 : 1, a = (t.state == LOG ? 1.0f : t.fall_a * t.fall_a) * 1.45f;
    int len = t.state == LOG ? std::max(2, (int) (h * t.sticks / (4 + t.size * 4))) : h;
    float ux = sinf(a) * dir, uy = -cosf(a);
    for (int k = 0; k < len; k++) put(x + (int) (ux * k), y + (int) (uy * k * 0.7f), k % 4 == 1 ? bark2 : bark);
    if (t.state == LOG) {
      put(x, y, rgb(220, 190, 130));  // the chewed end
      if (len > h / 2 && leaf) for (int k = 0; k < 7; k++) put(x + (int) (ux * (len - 2)) + (int) (k % 3) - 1, y + (int) (uy * (len - 2) * 0.7f) + k / 3 - 1, k & 1 ? leaf : leaf2);
    } else if (leaf) {
      int cx = x + (int) (ux * h), cy = y + (int) (uy * h * 0.7f);
      for (int j = -2; j <= 2; j++)
        for (int i = -2; i <= 2; i++)
          if (i * i + j * j <= 5) put(cx + i, cy + j, (i + j) & 1 ? leaf : leaf2);
    }
    return;
  }
  put(x, y + 1, dark ? rgb(10, 16, 24) : rgb(40, 60, 36)), put(x + 1, y + 1, dark ? rgb(10, 16, 24) : rgb(40, 60, 36));  // shadow
  for (int k = 0; k < h; k++) {
    uint16_t c = (k % 3 == 2 && !t.pine) ? bark2 : bark;
    if (t.chew > 0 && k == 1) c = rgb(230, 200, 140);  // the gnawed waist
    put(x, y - k, c);
    if (t.chew > 0.5f && k == 1) continue;
    if (k < h / 3) put(x + 1, y - k, c);
  }
  if (t.chew > 0) put(x - 1, y, rgb(226, 196, 130)), put(x + 2, y + 1, rgb(226, 196, 130));  // chips
  int r = 2 + (int) (t.size * 3);
  if (t.pine) {
    for (int j = 0; j < h; j++) {
      int w = std::min(r, 1 + j / 3);
      for (int i = -w; i <= w; i++) put(x + i, y - h + j + 2, (i + j) % 3 ? leaf : leaf2);
    }
  } else if (leaf) {
    int cy = y - h - r / 2 + 2;
    for (int j = -r; j <= r; j++)
      for (int i = -r; i <= r; i++)
        if (i * i + j * j * 1.4f <= r * r && ((x * 3 + i * 7 + j * 13) % 11) != 0) put(x + i, cy + j, (i - j) > 1 ? leaf2 : leaf);
  } else {  // bare: twigs
    int cy = y - h;
    for (int k = 0; k < r; k++) put(x - k / 2 - 1, cy - k + 1, bark2), put(x + k / 2 + 1, cy - k + 2, bark2);
    put(x, cy - r, bark2);
  }
}

inline void draw() {
  bool dark = S->dark_was;
  memcpy(px, canvas, W * H * 2);
  // water running over the lowest point of the dam, and the stream sparkling below
  int sx = S->spill_x;
  if (S->L >= crest_top(sx) - 0.02f) {
    int w = 1 + (int) (S->flood * 3);
    for (int k = 0; k < 4 + w; k++)
      for (int i = -w; i <= w; i++) {
        uint16_t c = ((k + frame_no / 2 + i) % 3) ? rgb(220, 240, 250) : rgb(150, 200, 220);
        if (dark) c = mix(c, rgb(20, 30, 60), 0.5f);
        put(sx + i, DY + 1 + k, c);
      }
  }
  for (int k = 0; k < 6; k++) {  // glints carried down the stream
    int y = (int) ((frame_no * 0.7f + k * 27)) % H;
    int x = (int) cx_at(y) + (k % 3) - 1;
    if (wet(x, y) && !pond[y * W + x]) put(x, y, dark ? rgb(90, 110, 150) : rgb(210, 240, 250));
  }
  if (!dark) {
    for (int k = 0; k < 5; k++) {  // a few sun glints on the pond
      uint32_t h = (k * 2654435761u + (frame_no / 25) * 40503u);
      int x = h % W, y = (h >> 8) % DY;
      if (pond[y * W + x]) put(x, y, rgb(200, 230, 240));
    }
  } else {
    for (int k = 0; k < 4; k++) {  // moonlight on the water
      int x = (int) S->lodge_x - 14 + k * 3, y = (int) S->lodge_y - 12 + ((frame_no / 30 + k) % 3);
      if (pond[std::clamp(y, 0, H - 1) * W + std::clamp(x, 0, W - 1)]) put(x, y, rgb(140, 150, 170));
    }
  }
  for (auto &l : S->logs)
    if (l.on) {
      for (int k = -3; k <= 3; k++) put((int) l.x + k, (int) l.y, k == -3 || k == 3 ? rgb(220, 190, 130) : rgb(120, 90, 60));
      put((int) l.x + 4, (int) l.y + 1, rgb(160, 200, 220));
    }
  // trees back to front
  for (int row = 0; row < H; row += 8)
    for (auto &t : S->tree)
      if (t.state != NONE && (int) t.y >= row && (int) t.y < row + 8) draw_tree(t, dark);
  // beavers
  uint16_t fur = dark ? rgb(128, 92, 64) : rgb(120, 78, 44), fur2 = dark ? rgb(96, 70, 50) : rgb(90, 58, 32);
  uint16_t tail = dark ? rgb(40, 34, 34) : rgb(54, 44, 40);
  for (auto &b : S->bv) {
    if (b.job == INSIDE || b.job == DIVE) {
      if (b.job == DIVE && (frame_no / 6) % 4 == 0) put((int) b.x, (int) b.y, rgb(200, 230, 240));  // bubbles where it went down
      continue;
    }
    int x = (int) b.x, y = (int) b.y;
    int fx = fabsf(b.vx) >= fabsf(b.vy) ? (b.vx >= 0 ? 1 : -1) : 0, fy = fx ? 0 : (b.vy >= 0 ? 1 : -1);
    if (fabsf(b.vx) + fabsf(b.vy) < 0.03f) fx = (b.tx >= b.x) ? 1 : -1, fy = 0;
    bool swim = wet(x, y);
    if (swim) {  // head and back above water, a V of ripples behind
      put(x, y, fur), put(x - fx, y - fy, fur2), put(x + fx, y + fy, fur);
      put(x + 2 * fx, y + 2 * fy, rgb(20, 14, 10));
      if (fabsf(b.vx) + fabsf(b.vy) > 0.1f) {
        uint16_t rip = dark ? rgb(70, 90, 130) : rgb(180, 220, 230);
        for (int k = 2; k < 6; k++) put(x - fx * k + fy * (k / 2), y - fy * k + fx * (k / 2), rip), put(x - fx * k - fy * (k / 2), y - fy * k - fx * (k / 2), rip);
      }
    } else {
      int big = b.kit ? 0 : 1;
      if (fx) {
        rect(x - 1 - big, y - 1, 3 + big * 2 - 1, 2 + big, fur);
        put(x + fx * (1 + big), y - 1, fur2), put(x + fx * (2 + big), y - 1 + big, rgb(20, 14, 10));
        put(x - fx * (2 + big), y, tail), put(x - fx * (3 + big), y, tail), put(x - fx * (3 + big), y + big, tail);
      } else {
        rect(x - big, y - 1 - big, 2 + big, 3 + big, fur);
        put(x, y + fy * (2 + big), fur2);
        put(x, y - fy * (3 + big), tail), put(x, y - fy * (4 + big), tail);
      }
    }
    if (b.load & 1) {  // a stick in its teeth
      uint16_t st = dark ? rgb(110, 100, 80) : rgb(200, 186, 150);
      for (int k = -3; k <= 3; k++) put(x + 2 * fx + (fy ? k : 0), y + 2 * fy + (fx ? k / 2 : 0) - 1, st);
    } else if (b.load & 2) put(x + 2 * fx, y + 2 * fy + 1, rgb(60, 46, 34));  // mud under the chin
    if (b.job == CHEW && (frame_no / 3) % 2) put(x + 2 * fx, y - 2, rgb(236, 210, 150));  // chips flying
  }
}
}  // namespace beaver
}  // namespace diorama
