// Salt marsh from above, on the real Portland tide: creeks wind through the grass, and the water
// creeps up the mud banks and over the low marsh and back out twice a day. Fiddler crabs come out
// of their burrows on the exposed mud, the males waving their big claw, and dive back in when the
// water or a heron comes; mud snails crawl in gangs and leave trails that the next tide wipes.
// Fish run up into the flooded grass on the rising tide and drop back into the creeks on the
// falling one. Herons and an egret wade the shallows and strike; black ducks paddle the creek.
// Tap: a heron flies over and lands there.
#pragma once

namespace diorama {
namespace marsh {
static const int NCRAB = 36, NBUR = 90, NSN = 46, NFISH = 22, NBIRD = 3, NDUCK = 3, NTUFT = 170, UP = 14;
enum { STAND, WALK, STRIKE, FLY, EAT };
enum : uint8_t { TRAIL = 1, PELLET = 2, HOLE = 4 };
struct Crab { float x, y; int16_t b, t; uint8_t out, male, wave; };
struct Snail { float x, y, a; };
struct Fish { float x, y, vx, vy; uint8_t live; };
struct Bird { float x, y, tx, ty, fx, fy; int16_t t; uint8_t state, kind; };
struct Duck { float x, y, vx, vy; int16_t dive; };
struct State {
  Crab cr[NCRAB];
  int16_t bur[NBUR][2];
  int nbur;
  Snail sn[NSN];
  Fish fi[NFISH];
  Bird bd[NBIRD];
  Duck dk[NDUCK];
  int16_t tuft[NTUFT][2];
  int level, built_level, row, key, built_key;  // water level in 1/40 m above chart datum + 40
  float level_f, last_level;
};
inline State *S = nullptr;
inline uint8_t *ht = nullptr, *mark = nullptr;  // height in 1/40 m (+40), and trails, pellets, burrows
inline uint16_t *canvas = nullptr;

inline float metres(int v) { return v / 40.0f - 1; }
inline int hv(float m) { return std::clamp((int) lroundf((m + 1) * 40), 0, 255); }
inline int H_at(int x, int y) { return (x < 0 || y < 0 || x >= W || y >= H) ? 255 : ht[y * W + x]; }
inline float depth(float x, float y) { return (S->level - H_at((int) x, (int) y)) / 40.0f; }  // metres of water
inline bool dark_now() {
  float lh = local_hours(), r, s;
  sun_times(r, s);
  return lh < r - 0.3f || lh > s + 0.4f;
}

// Creeks: a main channel in from the sea on the right, branches off it, twigs off those.
inline void carve(uint8_t *dist, float x, float y, float a, float w, int len, int depth_left) {
  for (int k = 0; k < len; k++) {
    a += frange(-0.25f, 0.25f) + 0.04f * sinf(k * 0.15f);
    x += cosf(a), y += sinf(a);
    if (x < 2 || x > W - 2 || y < UP + 4 || y > H - 3) return;
    int r = (int) ceilf(w);
    for (int j = -r; j <= r; j++)
      for (int i = -r; i <= r; i++) {
        int xx = (int) x + i, yy = (int) y + j;
        if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
        float d = sqrtf(i * i + j * j) / (w + 0.01f);
        if (d <= 1) {
          int bed = (int) (40 * (1 - d) * (0.6f + w * 0.35f));  // deeper in the middle and in wide creeks
          dist[yy * W + xx] = 0, ht[yy * W + xx] = std::min<int>(ht[yy * W + xx], hv(0.7f) - bed);
        }
      }
    if (depth_left > 0 && k > 6 && rnd() % (depth_left == 2 ? 14 : 18) == 0)
      carve(dist, x, y, a + (rnd() % 2 ? 1 : -1) * frange(0.7f, 1.4f), w * 0.55f, (int) (len * frange(0.25f, 0.45f)), depth_left - 1);
    w = std::max(0.6f, w - 0.012f);
  }
}

inline void build_land() {
  ht = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  mark = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  canvas = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  uint8_t *dist = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  memset(mark, 0, W * H);
  memset(dist, 255, W * H);
  memset(ht, 255, W * H);
  uint32_t keep = rng_state;
  rng_state = 0x5A17;
  carve(dist, W - 3, 108, 3.3f, 4.5f, 175, 2);
  carve(dist, W - 3, 46, 3.0f, 3.0f, 120, 2);
  carve(dist, 58, H - 4, -1.5f, 2.4f, 80, 1);
  // chamfer distance from the creeks, to slope the banks
  for (int pass = 0; pass < 2; pass++)
    for (int k = 0; k < W * H; k++) {
      int i = pass ? W * H - 1 - k : k, x = i % W, y = i / W, d = dist[i];
      int s = pass ? -1 : 1;
      if (x - s >= 0 && x - s < W) d = std::min(d, dist[i - s] + 2);
      if (y - s >= 0 && y - s < H) d = std::min(d, dist[i - s * W] + 2);
      if (x - s >= 0 && x - s < W && y - s >= 0 && y - s < H) d = std::min(d, dist[i - s * W - s] + 3);
      if (x + s >= 0 && x + s < W && y - s >= 0 && y - s < H) d = std::min(d, dist[i - s * W + s] + 3);
      dist[i] = std::min(d, 255);
    }
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int i = y * W + x;
      float n = 0.08f * sinf(x * 0.21f + y * 0.05f) + 0.06f * sinf(y * 0.33f - x * 0.12f) + 0.05f * ((rnd() % 100) / 100.0f);
      if (dist[i] == 0) continue;  // creek bed, already carved
      float d = dist[i] / 2.0f, m;
      if (d < 7) m = 0.7f + d * 0.27f;  // mud bank
      else if (d < 15) m = 2.6f + (d - 7) * 0.07f;  // low marsh
      else m = 3.16f + std::min(0.45f, (d - 15) * 0.02f);  // high marsh
      float pan = sinf(x * 0.11f + 1.3f) * sinf(y * 0.13f + 0.4f);
      pan += 0.35f * sinf(x * 0.37f + y * 0.29f) * sinf(y * 0.23f - x * 0.17f);
      if (d > 18 && pan > 0.95f) m = 3.05f;  // a salt pan
      if (y < UP + (int) (3 * sinf(x * 0.08f))) m = 5.5f;  // the upland edge
      ht[i] = hv(m + n);
    }
  heap_caps_free(dist);
  rng_state = keep;
}

inline uint16_t ground(int x, int y, bool dark) {
  int i = y * W + x, h = ht[i];
  float m = metres(h), d = (S->level - h) / 40.0f;
  uint32_t r = (x * 73856093u) ^ (y * 19349663u);
  r ^= r >> 13;
  bool winter = month >= 11 || month <= 3, fall = month == 10;
  uint16_t c;
  if (m > 5) {  // upland: pines over a dry grass edge
    c = (r % 5) ? rgb(28, 56, 34) : rgb(40, 74, 44);
    if ((r >> 4) % 7 == 0) c = rgb(18, 40, 26);
  } else if (m > 3.1f) {  // high marsh: fine salt-meadow hay in cowlicks
    c = winter ? rgb(176, 152, 104) : (fall ? rgb(170, 150, 80) : rgb(130, 150, 70));
    if (((x + (y >> 1) + (r & 3)) & 3) == 0) c = mix(c, rgb(90, 90, 50), 0.35f);
    if (r % 11 == 0) c = mix(c, rgb(230, 210, 150), 0.3f);
  } else if (m > 2.55f) {  // low marsh: tall cordgrass
    c = winter ? rgb(150, 124, 84) : (fall ? rgb(150, 136, 66) : rgb(74, 124, 54));
    if (((y + (r & 1)) % 3) == 0) c = mix(c, rgb(30, 50, 26), 0.35f);
  } else {  // mud, shinier the wetter it is
    c = mix(rgb(96, 80, 62), rgb(66, 56, 46), std::clamp((2.5f - m) / 1.5f, 0.0f, 1.0f));
    if (d > -0.4f && r % 9 == 0) c = mix(c, rgb(170, 170, 160), 0.35f);
    if (mark[i] & HOLE) c = rgb(30, 24, 20);
    else if (mark[i] & PELLET) c = mix(c, rgb(150, 130, 100), 0.6f);
    else if (mark[i] & TRAIL) c = mix(c, rgb(46, 38, 32), 0.5f);
  }
  if (d > 0) {  // water over it
    float t = std::min(1.0f, d / 1.4f);
    uint16_t w = mix(rgb(78, 96, 92), rgb(34, 58, 78), t);
    c = mix(c, w, std::min(1.0f, 0.55f + d * 1.2f));
    if (r % 37 == 0) c = mix(c, rgb(150, 170, 180), 0.25f);
  }
  if (dark) {
    int rr, gg, bb;
    unpack(c, rr, gg, bb);
    c = rgb(rr * 0.28f, gg * 0.3f, bb * 0.42f + 6);
  }
  return c;
}

inline void rebuild_rows(int n) {  // a few rows a frame, so a tide change never spikes
  bool dark = S->key & 1;
  for (int k = 0; k < n && S->row < H; k++, S->row++) {
    int y = S->row;
    for (int x = 0; x < W; x++) {
      int i = y * W + x;
      if (S->level > ht[i]) mark[i] &= HOLE;  // the tide wipes trails and pellets
      canvas[i] = ground(x, y, dark);
    }
  }
}
inline void repaint(int x, int y) {  // one pixel changed by an animal
  if (x >= 0 && y >= 0 && x < W && y < H) canvas[y * W + x] = ground(x, y, S->key & 1);
}

inline float tide_level() { return (float) tidepool::tide_m(utc_now()); }

inline void spot_for(Bird &b, float lo, float hi) {  // somewhere to wade: water of the right depth
  for (int k = 0; k < 80; k++) {
    float x = frange(8, W - 8), y = frange(UP + 8, H - 8), d = depth(x, y);
    if (d > lo && d < hi) {
      b.tx = x, b.ty = y;
      return;
    }
  }
  b.tx = frange(20, W - 20), b.ty = frange(UP + 20, H - 20);
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    memset(S, 0, sizeof(State));
    build_land();
  }
  memset(S->cr, 0, sizeof(S->cr));
  S->level_f = S->last_level = tide_level();
  S->level = hv(S->level_f);
  // burrows on the upper mud, where fiddlers live
  S->nbur = 0;
  for (int k = 0; k < 4000 && S->nbur < NBUR - 20; k++) {
    int x = rnd() % W, y = UP + rnd() % (H - UP);
    float m = metres(ht[y * W + x]);
    if (m > 1.6f && m < 2.6f) S->bur[S->nbur][0] = x, S->bur[S->nbur][1] = y, mark[y * W + x] |= HOLE, S->nbur++;
  }
  if (!S->nbur) S->bur[0][0] = W / 2, S->bur[0][1] = H / 2, S->nbur = 1;
  for (int i = 0; i < NCRAB; i++) {
    Crab &c = S->cr[i];
    c.b = rnd() % S->nbur, c.x = S->bur[c.b][0], c.y = S->bur[c.b][1], c.male = rnd() % 2, c.t = rnd() % 200;
  }
  for (auto &s : S->sn)
    for (int k = 0; k < 200; k++) {
      int x = rnd() % W, y = UP + rnd() % (H - UP);
      float m = metres(ht[y * W + x]);
      if (m > 0.5f && m < 2.0f) {
        s = {(float) x, (float) y, frand() * 6.28f};
        break;
      }
    }
  for (auto &f : S->fi) f = {W - 4.0f - rnd() % 30, 100.0f + frange(-3, 3), 0, 0, 1};
  for (int i = 0; i < NBIRD; i++) {
    Bird &b = S->bd[i];
    b.kind = i == 2, b.state = STAND, b.t = rnd() % 200;
    spot_for(b, 0.03f, 0.3f);
    b.x = b.tx, b.y = b.ty, b.fx = -1, b.fy = 0;
  }
  for (auto &d : S->dk) d = {W - 20.0f - rnd() % 30, 104.0f, 0, 0, 0};
  int n = 0;
  for (int k = 0; k < 6000 && n < NTUFT; k++) {
    int x = rnd() % W, y = UP + 2 + rnd() % (H - UP - 2);
    float m = metres(ht[y * W + x]);
    if (m > 2.6f && m < 3.6f) S->tuft[n][0] = x, S->tuft[n][1] = y, n++;
  }
  S->key = dark_now(), S->built_key = -1, S->row = 0;
  S->built_level = S->level;
  rebuild_rows(H);
  S->built_key = S->key;
}

inline void tap(int x, int y) {
  Bird &b = S->bd[0];
  b.tx = x, b.ty = y, b.state = FLY, b.t = 0;
}

inline void fly_to(Bird &b, float lo, float hi) {
  spot_for(b, lo, hi);
  b.state = FLY;
}

inline void step() {
  // the tide, and repainting as it moves
  if (frame_no % 20 == 0) {
    float l = tide_level();
    S->last_level = S->level_f, S->level_f = l;
    int lv = hv(l);
    if (lv != S->level && S->row >= H) S->level = lv, S->row = 0;
  }
  int key = dark_now();
  if (key != S->key && S->row >= H) S->key = key, S->row = 0;
  if (S->row < H) rebuild_rows(10);
  bool dark = S->key & 1;
  bool rising = S->level_f > S->last_level;
  // fiddler crabs: out on dry mud by day, in when wet or a heron is near
  for (auto &c : S->cr) {
    int bx = S->bur[c.b][0], by = S->bur[c.b][1];
    bool safe = !dark && depth(bx, by) < -0.02f;
    for (auto &b : S->bd)
      if (b.state != FLY && fabsf(b.x - bx) + fabsf(b.y - by) < 16) safe = false;
    c.t++;
    if (!c.out) {
      if (safe && rnd() % 120 == 0) {
        c.out = 1, c.x = bx, c.y = by;
        if (rnd() % 3 == 0)  // bring up a load of mud from the burrow
          for (int k = 0; k < 3; k++) {
            int px_ = bx + rnd() % 5 - 2, py_ = by + rnd() % 5 - 2;
            if (px_ >= 0 && py_ >= 0 && px_ < W && py_ < H && !(mark[py_ * W + px_] & HOLE)) mark[py_ * W + px_] |= PELLET, repaint(px_, py_);
          }
      }
      continue;
    }
    if (!safe) {  // scuttle home
      float dx = bx - c.x, dy = by - c.y, d = hypotf(dx, dy);
      if (d < 1) c.out = 0;
      else c.x += dx / d * 0.9f, c.y += dy / d * 0.9f;
      continue;
    }
    if (rnd() % 8 == 0) {
      float nx = c.x + frange(-1, 1), ny = c.y + frange(-0.6f, 0.6f);
      if (hypotf(nx - bx, ny - by) < 7 && depth(nx, ny) < 0) c.x = nx, c.y = ny;
    }
    if (c.male) c.wave = ((c.t / 6) % 5 < 2) && ((c.t / 120) % 3 != 0);
    if (c.male && rnd() % 9000 == 0 && S->nbur < NBUR) {  // dig a new burrow a little way off
      int nx = (int) c.x + rnd() % 9 - 4, ny = (int) c.y + rnd() % 9 - 4;
      if (nx >= 0 && ny >= 0 && nx < W && ny < H && depth(nx, ny) < -0.05f && metres(ht[ny * W + nx]) < 2.7f) {
        S->bur[S->nbur][0] = nx, S->bur[S->nbur][1] = ny, mark[ny * W + nx] |= HOLE, repaint(nx, ny);
        c.b = S->nbur++;
      }
    }
  }
  // mud snails: crawl toward each other, leave trails on the mud
  if (frame_no % 3 == 0)
    for (auto &s : S->sn) {
      float d = depth(s.x, s.y);
      if (dark && d < 0) continue;
      float cx = 0, cy = 0;
      int n = 0;
      for (auto &o : S->sn)
        if (&o != &s && fabsf(o.x - s.x) < 14 && fabsf(o.y - s.y) < 14) cx += o.x, cy += o.y, n++;
      float want = n ? atan2f(cy / n - s.y, cx / n - s.x) : s.a;
      float da = remainderf(want - s.a, 6.2832f);
      s.a += da * 0.05f + frange(-0.3f, 0.3f);
      if (n > 3 && rnd() % 3) continue;  // a gang stays put to feed
      float nx = s.x + cosf(s.a) * 0.35f, ny = s.y + sinf(s.a) * 0.35f, m = metres(H_at((int) nx, (int) ny));
      if (m < 0.4f || m > 2.4f) {
        s.a += 2.5f;
        continue;
      }
      int ox = (int) s.x, oy = (int) s.y;
      s.x = nx, s.y = ny;
      if (d < 0 && ((int) nx != ox || (int) ny != oy) && !(mark[oy * W + ox] & HOLE)) mark[oy * W + ox] |= TRAIL, repaint(ox, oy);
    }
  // fish: up into the grass on the rising tide, back to the creeks on the falling one
  for (auto &f : S->fi) {
    if (!f.live) {
      if (rnd() % 400 == 0) f = {W - 2.0f, 100.0f + frange(-3, 3), -0.4f, 0, 1};
      continue;
    }
    float d = depth(f.x, f.y);
    if (d < 0.05f) {  // stranded: wriggle to deeper water
      int bx = (int) f.x, by = (int) f.y, best = H_at(bx, by);
      for (int j = -2; j <= 2; j++)
        for (int i = -2; i <= 2; i++)
          if (H_at(bx + i, by + j) < best) best = H_at(bx + i, by + j), f.vx = i * 0.3f, f.vy = j * 0.3f;
    } else {
      f.vx += frange(-0.08f, 0.08f), f.vy += frange(-0.08f, 0.08f);
      float sp = hypotf(f.vx, f.vy);
      if (sp > 0.5f) f.vx *= 0.5f / sp, f.vy *= 0.5f / sp;
    }
    float nx = f.x + f.vx, ny = f.y + f.vy, nd = depth(nx, ny);
    bool ok = nd > 0.06f && (rising ? true : nd >= d - 0.02f);  // ebbing: only go deeper or level
    if (rising && nd < d && rnd() % 2) ok = nd > 0.06f;
    if (ok || d < 0.05f) f.x = std::clamp(nx, 1.0f, W - 2.0f), f.y = std::clamp(ny, (float) UP, H - 2.0f);
    else f.vx = -f.vx, f.vy = -f.vy;
  }
  // herons and the egret
  for (auto &b : S->bd) {
    b.t++;
    float d = depth(b.x, b.y);
    switch (b.state) {
      case FLY: {
        float dx = b.tx - b.x, dy = b.ty - b.y, dd = hypotf(dx, dy);
        if (dd < 1.2f) b.state = STAND, b.t = 0;
        else b.x += dx / dd * 1.1f, b.y += dy / dd * 1.1f, b.fx = dx / dd, b.fy = dy / dd;
        break;
      }
      case STAND:
      case WALK:
        if (dark) break;  // roosting
        if ((d < 0.0f || d > 0.4f) && b.t > 100) {  // the tide has left it high and dry, or too deep
          fly_to(b, 0.03f, 0.3f);
          break;
        }
        for (auto &f : S->fi)
          if (f.live && fabsf(f.x - b.x) < 6 && fabsf(f.y - b.y) < 6 && rnd() % 12 == 0) {
            b.state = STRIKE, b.t = 0, b.fx = f.x - b.x, b.fy = f.y - b.y;
            float n = hypotf(b.fx, b.fy) + 0.01f;
            b.fx /= n, b.fy /= n;
            if (rnd() % 5 < 2) f.live = 0;
            break;
          }
        if (b.state == STAND && b.t > 200 && rnd() % 150 == 0) {  // stalk a few steps
          b.state = WALK, b.t = 0;
          float a = frand() * 6.28f;
          b.tx = b.x + cosf(a) * 8, b.ty = b.y + sinf(a) * 8;
        }
        if (b.state == WALK) {
          float dx = b.tx - b.x, dy = b.ty - b.y, dd = hypotf(dx, dy), nd = depth(b.x + dx / (dd + 0.01f), b.y + dy / (dd + 0.01f));
          if (dd < 0.5f || nd > 0.45f || b.t > 300) b.state = STAND, b.t = 0;
          else if (b.t % 6 == 0) b.x += dx / dd * 0.6f, b.y += dy / dd * 0.6f, b.fx = dx / dd, b.fy = dy / dd;
        }
        if (b.t > 4000 && rnd() % 2000 == 0) fly_to(b, 0.03f, 0.3f);  // fished out here
        break;
      case STRIKE:
        if (b.t > 14) b.state = EAT, b.t = 0;
        break;
      case EAT:
        if (b.t > 40) b.state = STAND, b.t = 0;
        break;
    }
  }
  // black ducks on the creek
  for (auto &k : S->dk) {
    if (k.dive > 0) {
      k.dive--;
      continue;
    }
    k.vx += frange(-0.02f, 0.02f), k.vy += frange(-0.02f, 0.02f);
    k.vx *= 0.97f, k.vy *= 0.97f;
    float nx = k.x + k.vx, ny = k.y + k.vy;
    if (depth(nx, ny) > 0.15f) k.x = nx, k.y = ny;
    else {
      k.vx = -k.vx, k.vy = -k.vy;
      if (depth(k.x, k.y) < 0.1f) {  // find the creek again
        for (int t = 0; t < 40; t++) {
          float x = frange(4, W - 4), y = frange(UP + 4, H - 4);
          if (depth(x, y) > 0.4f) {
            k.x = x, k.y = y;
            break;
          }
        }
      }
    }
    if (!dark && rnd() % 1200 == 0) k.dive = 40 + rnd() % 40;
  }
}

inline void draw_bird(const Bird &b, bool dark) {
  uint16_t body = b.kind ? rgb(240, 240, 236) : rgb(110, 126, 146), dk = b.kind ? rgb(200, 200, 196) : rgb(70, 82, 100);
  uint16_t bill = b.kind ? rgb(240, 200, 40) : rgb(220, 180, 70);
  if (dark) body = mix(body, rgb(10, 12, 24), 0.6f), dk = mix(dk, rgb(10, 12, 24), 0.6f), bill = mix(bill, rgb(10, 12, 24), 0.6f);
  int x = (int) b.x, y = (int) b.y;
  float fx = b.fx, fy = b.fy;
  if (b.state == FLY) {  // shadow below, broad wings
    for (int i = -1; i <= 1; i++) blend(x + i + 3, y + 5, rgb(0, 0, 0), 0.3f);
    float wx = -fy, wy = fx, flap = sinf(frame_no * 0.5f) * 1.5f;
    for (int k = -7; k <= 7; k++) put(x + (int) (wx * k), y + (int) (wy * k + fabsf(k) * 0.15f * flap), abs(k) > 5 ? dk : body), put(x + (int) (wx * k - fx), y + (int) (wy * k - fy), body);
    for (int k = 1; k <= 3; k++) put(x + (int) (fx * k), y + (int) (fy * k), body);
    put(x + (int) (fx * 4), y + (int) (fy * 4), bill);
    for (int k = 1; k <= 3; k++) put(x - (int) (fx * k), y - (int) (fy * k), dk);
    return;
  }
  blend(x + 1, y + 1, rgb(0, 0, 0), 0.25f), blend(x + 2, y + 1, rgb(0, 0, 0), 0.25f);  // shadow
  rect(x - 1, y - 1, 3, 3, body), put(x, y + 1, dk);
  put(x - (int) roundf(fx * 2), y - (int) roundf(fy * 2), dk), put(x - (int) roundf(fx * 3), y - (int) roundf(fy * 3), dk);
  int reach = b.state == STRIKE ? 7 : 4;  // the neck shoots out on a strike
  for (int k = 1; k <= reach; k++) put(x + (int) roundf(fx * k), y + (int) roundf(fy * k) - 1, k == reach ? (b.kind ? body : dk) : body);
  put(x + (int) roundf(fx * (reach + 1)), y + (int) roundf(fy * (reach + 1)) - 1, bill);
  if (b.state == STRIKE && b.t < 6) {  // the splash
    int sx = x + (int) roundf(fx * 6), sy = y + (int) roundf(fy * 6);
    put(sx - 1, sy, rgb(200, 220, 230)), put(sx + 1, sy, rgb(200, 220, 230)), put(sx, sy + 1, rgb(200, 220, 230));
  }
  if (b.state == EAT && b.t < 25) put(x + (int) roundf(fx * 4), y + (int) roundf(fy * 4) - 1, rgb(200, 210, 200));  // the fish going down
}

inline void draw() {
  memcpy(px, canvas, W * H * 2);
  bool dark = S->key & 1;
  // the grass sways in the wind, where it is out of the water
  float gust = 0.5f + 0.5f * sinf(frame_no * 0.011f);
  for (int i = 0; i < NTUFT; i++) {
    int x = S->tuft[i][0], y = S->tuft[i][1];
    float dd = depth(x, y);
    if (dd > 0.25f) continue;
    float s = sinf(frame_no * 0.09f - x * 0.12f + y * 0.03f) * gust;
    int lean = s > 0.35f ? 1 : (s < -0.35f ? -1 : 0);
    uint16_t c = metres(ht[y * W + x]) > 3.1f ? rgb(200, 180, 120) : rgb(120, 150, 70);
    if (month >= 11 || month <= 3) c = rgb(196, 170, 120);
    if (dark) c = mix(c, rgb(8, 10, 22), 0.7f);
    put(x, y, c), put(x + lean, y - 1, c);
    if (dd < 0) put(x + lean * 2, y - 2, mix(c, rgb(255, 255, 230), 0.25f));
  }
  // fish: dark shapes under the water
  for (auto &f : S->fi)
    if (f.live) {
      float d = depth(f.x, f.y);
      if (d <= 0) continue;
      float a = std::clamp(0.5f - d * 0.2f, 0.15f, 0.5f);
      int x = (int) f.x, y = (int) f.y, ex = f.vx > 0 ? -1 : 1;
      blend(x, y, rgb(20, 30, 30), a), blend(x + ex, y, rgb(20, 30, 30), a * 0.7f);
      if (!dark && frame_no % 40 < 2 && d < 0.3f) put(x, y, rgb(190, 200, 200));  // a flash of side
    }
  for (auto &s : S->sn) {
    int x = (int) s.x, y = (int) s.y;
    put(x, y, dark ? rgb(14, 12, 14) : rgb(40, 34, 32));
  }
  for (auto &c : S->cr) {
    if (!c.out) continue;
    int x = (int) c.x, y = (int) c.y;
    uint16_t sh = dark ? rgb(30, 24, 20) : rgb(110, 84, 60), claw = dark ? rgb(60, 56, 40) : rgb(236, 220, 170);
    put(x, y, sh), put(x + 1, y, sh);
    put(x - 1, y + 1, sh), put(x + 2, y + 1, sh);  // legs
    if (c.male) put(c.wave ? x + 2 : x + 2, c.wave ? y - 1 : y, claw), c.wave ? put(x + 2, y - 2, claw) : (void) 0;
  }
  for (auto &k : S->dk) {
    if (k.dive > 0) {
      if (k.dive > 30) put((int) k.x, (int) k.y, rgb(150, 170, 180));  // rings where it went under
      continue;
    }
    int x = (int) k.x, y = (int) k.y, f = k.vx >= 0 ? 1 : -1;
    uint16_t c = dark ? rgb(16, 16, 20) : rgb(54, 44, 36), hd = dark ? rgb(20, 20, 24) : rgb(80, 66, 52);
    put(x, y, c), put(x - f, y, c), put(x - 2 * f, y, c), put(x + f, y - 1, hd), put(x + 2 * f, y - 1, dark ? rgb(30, 30, 20) : rgb(190, 170, 70));
    if (!dark) blend(x - 3 * f, y, rgb(170, 190, 200), 0.4f);  // the wake
  }
  for (auto &b : S->bd) draw_bird(b, dark);
}
}  // namespace marsh
}  // namespace diorama
