// Snail wall: an old stone garden wall with ivy, hostas and lettuce. Snails come out when it is
// wet or dark, crawl off to a leaf, eat holes in it (the leaves grow back) and leave slime trails
// that glint and take minutes to dry; when it dries out they go back into the crevices. Rain
// (spells come and go, more often at night) brings them all out and the wall gleams. Two that
// meet may mate; eggs laid in the soil hatch into tiny snails. Now and then a song thrush drops
// in, takes an exposed snail to its stone and cracks it; the broken shells pile up round the
// stone. Tap: a shower of drops right there.
#pragma once

namespace diorama {
namespace snail {
static const int WALL_Y0 = 24, WALL_Y1 = 128, NSN = 18, NL = 34, NCR = 12, NEGG = 3, NFR = 48, NRAIN = 80;
static const int ANVIL_X = 124, ANVIL_Y = 142;
enum { HIDE, CRAWL, EAT, MATE, LAY, CARRIED, DEAD };
struct Snail { float x, y, h, size; int16_t t, target; uint8_t state, pat, mated, crev; };
struct Leaf { int16_t x, y; uint8_t kind, shade; uint64_t eaten; };
struct Clutch { int16_t x, y, t; uint8_t n; };
struct State {
  Snail sn[NSN];
  Leaf lf[NL];
  int16_t crev[NCR][2];
  Clutch egg[NEGG];
  int16_t frag[NFR][2]; uint8_t fragc[NFR]; int nfrag;
  float rain[NRAIN][2];
  float wet; int bg_row, key_full; int rain_t, dry_t, shower_t, shower_x, key, nleaf;
  float tx, ty; int thrush, thrush_t, thrush_prey, bash;
};
inline State *S = nullptr;
inline uint16_t *base = nullptr, *bg = nullptr;
inline uint8_t *spec = nullptr, *slime = nullptr;

inline bool dark_now() {
  float lh = local_hours(), r, s;
  sun_times(r, s);
  return lh < r - 0.3f || lh > s + 0.3f;
}

inline void build_base() {
  base = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  spec = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  slime = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  memset(slime, 0, W * H), memset(spec, 0, W * H);
  uint32_t seed = 31337;
  auto R = [&]() { seed = seed * 1103515245u + 12345u; return seed >> 16; };
  // stones in courses: each course its own height, stones of random widths
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) base[y * W + x] = rgb(70, 66, 60);  // mortar
  int y = WALL_Y0 + 5;
  while (y < WALL_Y1) {
    int h = 7 + R() % 5, x = -(int) (R() % 10);
    while (x < W) {
      int w = 10 + R() % 16;
      static const uint16_t ST[] = {0x8C71, 0x9CD3, 0xA4F1, 0x7BCF, 0xAD34, 0x9449};
      uint16_t c = ST[R() % 6];
      for (int j = 1; j < h - 1 && y + j < WALL_Y1; j++)
        for (int i = 1; i < w - 1; i++) {
          int xx = x + i, yy = y + j;
          if (xx < 0 || xx >= W) continue;
          bool corner = (i == 1 || i == w - 2) && (j == 1 || j == h - 2);
          if (corner) continue;
          uint16_t cc = c;
          uint32_t r = R();
          if (r % 7 == 0) cc = mix(cc, rgb(40, 40, 40), 0.15f);
          if (r % 11 == 0) cc = mix(cc, rgb(220, 220, 200), 0.15f);
          if (j == 1) cc = mix(cc, rgb(255, 255, 240), 0.18f);
          if (j == h - 2) cc = mix(cc, rgb(0, 0, 0), 0.2f);
          if (r % 53 == 0) cc = rgb(170, 180, 90);  // lichen
          base[yy * W + xx] = cc;
          spec[yy * W + xx] = (j == 1 || (r % 9 == 0)) ? 255 : 90;
        }
      x += w;
    }
    y += h;
  }
  for (int yy = WALL_Y0; yy < WALL_Y0 + 5; yy++)  // coping along the top
    for (int x = 0; x < W; x++) base[yy * W + x] = (x % 22 == 0) ? rgb(60, 56, 52) : (yy == WALL_Y0 ? rgb(190, 184, 170) : rgb(150, 144, 132)), spec[yy * W + x] = yy == WALL_Y0 ? 255 : 120;
  for (int yy = WALL_Y1; yy < H; yy++)  // soil and grass
    for (int x = 0; x < W; x++) {
      uint32_t r = R();
      uint16_t c = r % 5 == 0 ? rgb(70, 50, 34) : (r % 5 == 1 ? rgb(96, 70, 48) : rgb(84, 60, 40));
      if (yy < WALL_Y1 + 4 && r % 3) c = rgb(60, 110, 50);
      if (r % 31 == 0) c = rgb(140, 130, 120);
      base[yy * W + x] = c;
    }
  // the thrush's anvil: a flat stone on the ground
  for (int j = -3; j <= 2; j++)
    for (int i = -9; i <= 9; i++)
      if (i * i / 81.0f + j * j / 9.0f <= 1) base[(ANVIL_Y + j) * W + ANVIL_X + i] = j < 0 ? rgb(170, 166, 156) : rgb(120, 116, 110), spec[(ANVIL_Y + j) * W + ANVIL_X + i] = j < 0 ? 200 : 60;
}

inline void make_bg() {  // sky and wall for the time and the wetness
  bool dark = dark_now();
  int wq = (int) (S->wet * 4 + 0.5f);
  int key = dark * 8 + wq;
  if (key != S->key) S->key = key, S->bg_row = 0;  // repaint, a band of rows a frame
  if (S->bg_row >= H) return;
  int y0 = S->bg_row, y1 = S->key_full ? std::min(H, y0 + 40) : H;
  S->bg_row = y1, S->key_full = 1;
  float w = wq / 4.0f;
  for (int y = y0; y < y1; y++)
    for (int x = 0; x < W; x++) {
      int i = y * W + x;
      uint16_t c;
      if (y < WALL_Y0) {
        c = dark ? mix(rgb(6, 10, 26), rgb(20, 28, 52), y / (float) WALL_Y0) : mix(rgb(120, 170, 220), rgb(190, 214, 230), y / (float) WALL_Y0);
        float hedge = 12 + 3 * sinf(x * 0.2f) + 2 * sinf(x * 0.47f);
        if (y > hedge) c = dark ? rgb(10, 22, 16) : (((x * 7 + y * 3) % 5) ? rgb(50, 100, 50) : rgb(36, 80, 40));
        if (dark && y < hedge && ((x * 2654435761u ^ y * 40503u) >> 9) % 89 == 0) c = rgb(200, 200, 220);
        if (dark && hypotf(x - 30, y - 7) < 3) c = rgb(230, 230, 210);  // moon
      } else {
        c = base[i];
        c = mix(c, rgb(30, 30, 34), w * 0.35f);  // wet stone goes darker...
        if (spec[i] > 100 && w > 0) c = mix(c, rgb(230, 236, 244), w * spec[i] / 255.0f * 0.45f);  // ...and shines
        if (dark) c = mix(c, rgb(16, 22, 44), 0.55f);
      }
      bg[i] = c;
    }
}

inline void place_leaves() {
  int n = 0;
  auto add = [&](int x, int y, int k) {
    if (n < NL) S->lf[n++] = {(int16_t) x, (int16_t) y, (uint8_t) k, (uint8_t) (rnd() % 3), 0};
  };
  for (int k = 0; k < 14; k++) add(62 + (int) (rnd() % 32), 34 + k * 6 + (int) (rnd() % 4), 0);  // ivy up the wall
  for (int k = 0; k < 7; k++) add(8 + k * 7, 124 + (k % 2) * 5 - (k % 3) * 3, 1);                   // hostas
  for (int k = 0; k < 6; k++) add(96 + k * 9, 130 + (k % 2) * 4, 2);                                // lettuces
  for (int k = 0; k < 7; k++) add(140 + (int) (rnd() % 18), 60 + k * 9, 0);                        // more ivy
  S->nleaf = n;
}

inline bool leaf_px(const Leaf &l, int i, int j) {  // the shape inside an 8x8 box
  float u = (i - 3.5f) / 4, v = (j - 3.5f) / 4;
  if (l.kind == 0) return u * u + v * v < 0.8f || (fabsf(u) < 0.5f && v < -0.3f && v > -0.95f && fabsf(u) > 0.1f);  // ivy: lobed
  if (l.kind == 1) return u * u * 0.6f + v * v * 1.6f < 0.9f;  // hosta: long oval
  return u * u + v * v < 0.95f;
}

inline void spawn_snail(Snail &s, float x, float y, float size) {
  s = {};
  s.x = x, s.y = y, s.h = frand() * 6.2832f, s.size = size, s.state = CRAWL, s.target = -1, s.pat = rnd() % 4, s.t = 0;
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    build_base();
  }
  memset(S, 0, sizeof(State));
  memset(slime, 0, W * H);
  S->key = -1;
  place_leaves();
  for (int k = 0; k < NCR; k++) {  // crevices: gaps in the mortar
    int x, y;
    do x = 6 + rnd() % (W - 12), y = WALL_Y0 + 8 + rnd() % (WALL_Y1 - WALL_Y0 - 14);
    while (base[y * W + x] != rgb(70, 66, 60));
    S->crev[k][0] = x, S->crev[k][1] = y;
  }
  bool out = dark_now();
  for (int i = 0; i < 11; i++) {
    Snail &s = S->sn[i];
    int c = rnd() % NCR;
    spawn_snail(s, S->crev[c][0], S->crev[c][1], frange(0.6f, 1.0f));
    s.crev = c, s.state = out ? CRAWL : HIDE;
  }
  for (int i = 8; i < 11; i++) spawn_snail(S->sn[i], frange(10, 50), WALL_Y1 + frange(0, 8), frange(0.6f, 1.0f)), S->sn[i].crev = rnd() % NCR;  // under the hostas
  for (int i = 11; i < NSN; i++) S->sn[i].state = DEAD;
  S->wet = out ? 0.3f : 0.05f, S->dry_t = 600 + rnd() % 3000, S->thrush_t = 2000 + rnd() % 3000;
  for (auto &r : S->rain) r[0] = frange(0, W), r[1] = frange(0, H);
  make_bg();
}

inline void tap(int x, int) {
  S->shower_t = 140, S->shower_x = x;
  S->wet = std::min(1.0f, S->wet + 0.12f);
  for (auto &s : S->sn)
    if (s.state == HIDE && fabsf(s.x - x) < 40) s.state = CRAWL, s.t = 0;
}

inline bool active_weather(const Snail &s) {  // damp enough to be out; the soil under the plants always is
  if (s.y > WALL_Y1 - 3 && (s.x < 60 || s.x > 90)) return true;
  return S->wet > 0.25f || (dark_now() && S->wet > 0.08f) || (S->shower_t > 0 && fabsf(s.x - S->shower_x) < 40);
}

inline void snail_step(Snail &s, int idx) {
  if (s.state == DEAD || s.state == CARRIED) return;
  if (s.state == HIDE) {
    if (active_weather(s) && rnd() % 200 == 0) s.state = CRAWL, s.t = 0;
    return;
  }
  if (s.size < 1) s.size = std::min(1.0f, s.size + 0.00004f);
  float sp = 0.045f * (0.6f + 0.4f * s.size) * (S->wet > 0.5f ? 1.3f : 1.0f);
  float gx = -1, gy = -1;
  if (!active_weather(s)) {  // drying out: back to its crevice
    gx = S->crev[s.crev][0], gy = S->crev[s.crev][1];
    if (hypotf(gx - s.x, gy - s.y) < 1.2f) {
      s.state = HIDE, s.x = gx, s.y = gy;
      return;
    }
  } else if (s.state == MATE) {
    if (--s.t <= 0) {
      s.state = CRAWL, s.mated = 1, s.t = 0;
      if (idx % 2) s.state = LAY, s.t = 0;  // one of the pair goes down to lay
    }
    return;
  } else if (s.state == LAY) {
    gx = s.x, gy = WALL_Y1 + 10;
    if (s.y >= WALL_Y1 + 8) {
      if (++s.t > 400) {
        for (auto &e : S->egg)
          if (!e.n) {
            e = {(int16_t) s.x, (int16_t) (s.y + 2), 0, (uint8_t) (3 + rnd() % 4)};
            break;
          }
        s.state = CRAWL, s.t = 0;
      }
      return;
    }
  } else if (s.state == EAT) {
    Leaf &l = S->lf[s.target];
    if (++s.t % 110 == 0) {  // a bite: the nearest uneaten bit of leaf
      int best = -1;
      float bd = 99;
      for (int b = 0; b < 64; b++)
        if (!(l.eaten >> b & 1) && leaf_px(l, b % 8, b / 8)) {
          float d = hypotf(l.x - 4 + b % 8 - s.x, l.y - 4 + b / 8 - s.y);
          if (d < bd) bd = d, best = b;
        }
      if (best < 0 || bd > 4) s.state = CRAWL, s.target = -1, s.t = 0;
      else {
        l.eaten |= 1ull << best;
        s.x += (l.x - 4 + best % 8 - s.x) * 0.3f, s.y += (l.y - 4 + best / 8 - s.y) * 0.3f;
      }
    }
    if (s.t > 900) s.state = CRAWL, s.target = -1, s.t = 0;
    return;
  } else {  // crawling: to a leaf, or wandering; meet another and maybe mate
    s.t++;
    if (s.target < 0 && rnd() % 300 == 0) {
      float bd = 1e9f;
      for (int k = 0; k < S->nleaf; k++) {
        float d = hypotf(S->lf[k].x - s.x, S->lf[k].y - s.y) + frange(0, 30);
        if (d < bd) bd = d, s.target = k;
      }
    }
    if (s.target >= 0) {
      Leaf &l = S->lf[s.target];
      gx = l.x, gy = l.y;
      if (hypotf(l.x - s.x, l.y - s.y) < 3.5f) s.state = EAT, s.t = 0;
    }
    if (!s.mated && s.size > 0.85f && rnd() % 20 == 0)
      for (int k = 0; k < NSN; k++) {
        Snail &o = S->sn[k];
        if (&o == &s || o.state != CRAWL || o.mated || o.size < 0.85f) continue;
        if (fabsf(o.x - s.x) < 3 && fabsf(o.y - s.y) < 3 && rnd() % 40 == 0) {
          s.state = o.state = MATE, s.t = o.t = 1200 + rnd() % 800;
          break;
        }
      }
    if (s.mated && rnd() % 20000 == 0) s.mated = 0;
  }
  if (gx >= 0) {
    float want = atan2f(gy - s.y, gx - s.x), da = atan2f(sinf(want - s.h), cosf(want - s.h));
    s.h += std::clamp(da, -0.03f, 0.03f);
  }
  s.h += frange(-0.04f, 0.04f);
  s.x += cosf(s.h) * sp, s.y += sinf(s.h) * sp;
  if (s.x < 3 || s.x > W - 4) s.h = 3.1416f - s.h, s.x = std::clamp(s.x, 3.0f, W - 4.0f);
  if (s.y < WALL_Y0 + 2 || s.y > H - 4) s.h = -s.h, s.y = std::clamp(s.y, WALL_Y0 + 2.0f, H - 4.0f);
  int i = (int) s.y * W + (int) s.x;
  slime[i] = 255;
}

inline void step() {
  bool dark = dark_now();
  // weather: rain spells come and go, more often at night; the wall dries slowly after
  if (S->rain_t > 0) {
    S->rain_t--;
    S->wet = std::min(1.0f, S->wet + 0.0015f);
  } else {
    S->wet = std::max(dark ? 0.12f : 0.0f, S->wet - 0.00018f);
    if (--S->dry_t <= 0) {
      if (rnd() % (dark ? 2 : 4) == 0) S->rain_t = 1800 + rnd() % 6000;
      S->dry_t = 3000 + rnd() % 9000;
    }
  }
  if (S->shower_t > 0) S->shower_t--;
  make_bg();
  for (int i = 0; i < NSN; i++) snail_step(S->sn[i], i);
  // slime dries, slowly
  if (frame_no % 14 == 0)
    for (int i = WALL_Y0 * W; i < W * H; i++)
      if (slime[i]) slime[i]--;
  // leaves grow back
  if (frame_no % 10 == 0) {
    Leaf &l = S->lf[rnd() % S->nleaf];
    if (l.eaten) {
      int b = rnd() % 64;
      for (int k = 0; k < 64 && !(l.eaten >> b & 1); k++) b = (b + 1) % 64;
      l.eaten &= ~(1ull << b);
    }
  }
  // eggs hatch
  for (auto &e : S->egg)
    if (e.n && ++e.t > 6000) {
      for (int k = 0; k < e.n; k++)
        for (auto &s : S->sn)
          if (s.state == DEAD) {
            spawn_snail(s, e.x + frange(-3, 3), e.y - 2, 0.3f), s.crev = rnd() % NCR;
            break;
          }
      e.n = 0;
    }
  // rain
  if (S->rain_t > 0 || S->shower_t > 0)
    for (auto &r : S->rain) {
      r[1] += 3.2f, r[0] -= 0.4f;
      if (r[1] > H) {
        r[1] = frange(-20, 0);
        r[0] = S->rain_t > 0 ? frange(0, W + 20) : S->shower_x + frange(-18, 18);
      }
    }
  // the thrush
  if (S->thrush == 0) {
    if (!dark && S->rain_t == 0 && --S->thrush_t <= 0) {
      S->thrush = 1, S->tx = -6, S->ty = 60, S->thrush_prey = -1;
      float bd = 1e9f;
      for (int k = 0; k < NSN; k++) {
        Snail &s = S->sn[k];
        if (s.state == CRAWL || s.state == EAT || s.state == LAY) {
          float d = s.y < 60 ? 500 : 0;
          if (d + frand() * 100 < bd) bd = d + frand() * 100, S->thrush_prey = k;
        }
      }
    }
  } else if (S->thrush == 1) {  // flying in, then hopping to the snail
    float gx = ANVIL_X - 20, gy = ANVIL_Y;
    if (S->thrush_prey >= 0) {
      Snail &s = S->sn[S->thrush_prey];
      if (s.state == HIDE || s.state == DEAD) S->thrush_prey = -1;
      else gx = s.x, gy = s.y;
    }
    float dx = gx - S->tx, dy = gy - S->ty, d = hypotf(dx, dy);
    float sp = S->tx < 10 ? 1.5f : ((frame_no / 6) % 3 ? 0.6f : 0);  // hop, hop, pause
    if (d < 2) {
      if (S->thrush_prey >= 0) S->sn[S->thrush_prey].state = CARRIED, S->thrush = 2;
      else S->thrush = 4, S->thrush_t = 200;
    } else S->tx += dx / d * std::min(sp, d), S->ty += dy / d * std::min(sp, d);
  } else if (S->thrush == 2) {  // to the stone with it
    float dx = ANVIL_X - 3 - S->tx, dy = ANVIL_Y - 4 - S->ty, d = hypotf(dx, dy);
    if (d < 1.5f) S->thrush = 3, S->bash = 0;
    else S->tx += dx / d * 0.9f, S->ty += dy / d * 0.9f;
    Snail &s = S->sn[S->thrush_prey];
    s.x = S->tx + 3, s.y = S->ty + 1;
  } else if (S->thrush == 3) {  // whack, whack, whack
    S->bash++;
    if (S->bash > 260) {
      Snail &s = S->sn[S->thrush_prey];
      s.state = DEAD;
      for (int k = 0; k < 3; k++) {
        int i = S->nfrag % NFR;
        S->frag[i][0] = ANVIL_X + (int) frange(-12, 12), S->frag[i][1] = ANVIL_Y + (int) frange(-1, 4), S->fragc[i] = s.pat;
        S->nfrag++;
      }
      S->thrush = 4, S->thrush_t = 300;
    }
  } else if (S->thrush == 4) {  // a look round, then off
    if (--S->thrush_t <= 0) {
      S->tx += 1.6f, S->ty -= 0.8f;
      if (S->tx > W + 8 || S->ty < -8) S->thrush = 0, S->thrush_t = 3000 + rnd() % 5000;
    }
  }
  // keep a few snails about: one creeps out of the plants now and then
  int alive = 0;
  for (auto &s : S->sn) alive += s.state != DEAD;
  if (alive < 6 && rnd() % 1500 == 0)
    for (auto &s : S->sn)
      if (s.state == DEAD) {
        spawn_snail(s, frange(10, 50), 126, frange(0.6f, 0.9f)), s.crev = rnd() % NCR;
        break;
      }
}

inline uint16_t shell_col(int pat, float a, float r, bool dark) {
  uint16_t c;
  switch (pat) {
    case 0: c = ((int) (a * 1.6f + r * 1.3f) % 2) ? rgb(150, 100, 50) : rgb(110, 70, 36); break;   // garden snail
    case 1: c = (fmodf(r + a * 0.4f, 2.4f) < 0.7f) ? rgb(60, 40, 30) : rgb(236, 210, 80); break;  // banded yellow
    case 2: c = (fmodf(r + a * 0.4f, 2.6f) < 0.6f) ? rgb(90, 50, 50) : rgb(240, 200, 196); break; // pink banded
    default: c = (r < 1.2f) ? rgb(200, 170, 120) : rgb(160, 120, 70);                              // pale
  }
  return dark ? mix(c, rgb(16, 22, 44), 0.45f) : c;
}

inline void draw_snail(const Snail &s, bool dark) {
  int x = (int) s.x, y = (int) s.y;
  float r = 2.6f * s.size + 0.6f, c = cosf(s.h), sn = sinf(s.h);
  if (s.state == HIDE) {  // just the lip of the shell in the crack
    put(x, y, shell_col(s.pat, 0, 1.5f, dark)), put(x + 1, y, rgb(20, 18, 16));
    return;
  }
  uint16_t body = dark ? rgb(70, 66, 70) : rgb(150, 140, 128), body2 = dark ? rgb(50, 46, 50) : rgb(110, 100, 92);
  if (s.state != CARRIED) {
    int len = (int) (5 * s.size + 1);
    for (int k = -len; k <= len; k++) put((int) (s.x + c * k), (int) (s.y + sn * k), k > len - 2 ? body : body2);
    float hx = s.x + c * (len + 1), hy = s.y + sn * (len + 1);
    if (s.size > 0.5f) {  // eyestalks
      put((int) (hx - sn), (int) (hy + c * 0) - 1, body), put((int) (hx + c), (int) (hy - 1 + sn), body);
      put((int) (hx + c), (int) (hy - 2 + sn), rgb(30, 30, 30));
    }
  }
  float sx = s.x - c * 0.8f, sy = s.y - sn * 0.8f - r * 0.6f;
  for (int j = -(int) r - 1; j <= (int) r + 1; j++)
    for (int i = -(int) r - 1; i <= (int) r + 1; i++) {
      float d = hypotf(i, j);
      if (d > r) continue;
      uint16_t col = shell_col(s.pat, atan2f(j, i) + 3.1416f, d, dark);
      if (i + j < -r * 0.6f && S->wet > 0.3f) col = mix(col, rgb(255, 255, 255), 0.35f);  // wet gleam
      put((int) sx + i, (int) sy + j, col);
    }
}

inline void draw() {
  bool dark = dark_now();
  memcpy(px, bg, W * H * 2);
  // slime trails, glinting
  uint16_t silver = dark ? rgb(120, 130, 160) : rgb(220, 226, 236);
  for (int y = WALL_Y0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint8_t v = slime[y * W + x];
      if (!v) continue;
      float a = v / 255.0f * 0.32f;
      if (((x * 7 + y * 13 + frame_no / 12) % 23) == 0) a = std::min(1.0f, a * 2.2f);  // glints
      px[y * W + x] = mix(px[y * W + x], silver, a);
    }
  // broken shells round the anvil, eggs in the soil
  for (int k = 0; k < std::min(S->nfrag, NFR); k++) {
    put(S->frag[k][0], S->frag[k][1], shell_col(S->fragc[k], k, 1.5f, dark));
    put(S->frag[k][0] + 1, S->frag[k][1], shell_col(S->fragc[k], k + 1, 0.5f, dark));
  }
  for (auto &e : S->egg)
    for (int k = 0; k < e.n; k++) put(e.x + k % 3 - 1, e.y + k / 3, dark ? rgb(150, 150, 150) : rgb(244, 240, 226));
  // leaves, with their holes
  for (int k = 0; k < S->nleaf; k++) {
    const Leaf &l = S->lf[k];
    static const uint16_t G[3][3] = {{0x2B64, 0x3BE6, 0x1AA3}, {0x5D0A, 0x6D8C, 0x4C89}, {0x86CC, 0x9F4E, 0x6E0A}};
    for (int j = 0; j < 8; j++)
      for (int i = 0; i < 8; i++) {
        if (!leaf_px(l, i, j) || (l.eaten >> (j * 8 + i) & 1)) continue;
        uint16_t c = G[l.kind][(i == 3 || i == 4) && j > 1 ? 2 : ((i + j + l.shade) % 3 == 0)];
        if (S->wet > 0.4f && (i + j) % 5 == 0) c = mix(c, rgb(255, 255, 255), 0.3f);
        if (dark) c = mix(c, rgb(16, 22, 44), 0.5f);
        put(l.x - 4 + i, l.y - 4 + j, c);
      }
  }
  for (auto &s : S->sn)
    if (s.state != DEAD) draw_snail(s, dark);
  // the thrush: brown back, speckled cream breast
  if (S->thrush) {
    int x = (int) S->tx, y = (int) S->ty;
    int dip = S->thrush == 3 && (S->bash / 8) % 2 ? 2 : 0;  // swinging the snail down on the stone
    uint16_t back = rgb(130, 96, 60), breast = rgb(236, 216, 170), spot = rgb(90, 60, 40);
    rect(x - 3, y - 3, 5, 4, back);
    rect(x - 2, y - 2, 4, 3, breast), put(x - 1, y - 1, spot), put(x + 1, y, spot), put(x, y - 2, spot);
    put(x - 4, y - 3, back), put(x - 5, y - 4, back);  // tail
    put(x + 2, y - 4 + dip, back), put(x + 3, y - 4 + dip, back), put(x + 4, y - 4 + dip, rgb(70, 60, 40));  // head, beak
    put(x + 2, y - 5 + dip, rgb(20, 20, 20));
    put(x - 1, y + 1, rgb(160, 120, 90)), put(x + 1, y + 1, rgb(160, 120, 90));  // legs
    if (S->thrush == 3 && S->bash % 16 == 8) put(x + 5, y - 2, rgb(255, 255, 255)), put(x + 6, y - 3, rgb(255, 255, 255));  // crack
  }
  // rain
  if (S->rain_t > 0 || S->shower_t > 0) {
    uint16_t rc = dark ? rgb(110, 120, 160) : rgb(200, 214, 236);
    int n = S->rain_t > 0 ? NRAIN : 30;
    for (int k = 0; k < n; k++) {
      int x = (int) S->rain[k][0], y = (int) S->rain[k][1];
      put(x, y, rc), put(x, y - 1, rc), put(x + 1, y - 3, mix(rc, rgb(0, 0, 0), 0.3f));
      if (y > WALL_Y1 + 2 && y < WALL_Y1 + 6) put(x - 1, y, rc), put(x + 1, y, rc);  // splash
    }
  }
}
}  // namespace snail
}  // namespace diorama
