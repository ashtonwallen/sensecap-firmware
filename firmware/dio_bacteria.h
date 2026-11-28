// Bacteria: a petri dish of agar seen from above. A few single cells grow into colonies, each
// cell only spreading into an empty neighbour, faster where the agar still has food; food soaks
// slowly through the agar, so starved edges split into branches. Some kinds grow round and
// smooth, some branch, some swarm out in rings, and some (the chalky ones) leak a poison that
// clears a halo around them and kills what touches it. When the dish is full or starved, fresh
// agar is poured and re-seeded. Tap: a drop of antibiotic; resistant mutants may grow back in.
#pragma once

namespace diorama {
namespace bact {
static const int CX = 80, CY = 84, R = 70, NCOL = 16;
enum { ROUND, BRANCH, SWARM, MAKER };
struct Colony { uint16_t col, col2; uint8_t kind, resist; int16_t ox, oy; float rate; };
struct State {
  Colony col[NCOL];
  int ncol, cells, cells_was, dish_cells, phase, phase_t, last_birth, row, drop_t, drop_x, drop_y, pour_x, seeds_left;
};
inline State *S = nullptr;
inline uint8_t *own = nullptr, *nut = nullptr, *inh = nullptr, *drug = nullptr, *mask = nullptr;
inline uint16_t *canvas = nullptr, *bench = nullptr;
enum { GROW, OLD, POUR, SEED };

inline bool in_dish(int x, int y) { return mask[y * W + x]; }

inline uint16_t agar_col(int i) {  // amber agar, darker where eaten out, clear where poisoned
  int x = i % W, y = i / W;
  uint32_t hsh = (x * 2654435761u) ^ (y * 40503u * 977u);
  float shade = 1 - 0.04f * ((hsh >> 13) % 3);
  uint16_t a = mix(rgb(196, 160, 96), rgb(150, 116, 66), (255 - nut[i]) / 255.0f * 0.7f);
  if (drug[i] > 30) a = mix(a, rgb(104, 100, 96), std::min(1.0f, drug[i] / 100.0f) * 0.75f);
  else if (inh[i] > 40) a = mix(a, rgb(112, 100, 82), std::min(1.0f, (inh[i] - 40) / 50.0f) * 0.7f);
  return mix(a, rgb(0, 0, 0), 1 - shade);
}

inline void build() {
  own = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  nut = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  inh = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  drug = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  mask = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
  canvas = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  bench = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      float d = hypotf(x - CX + 0.5f, y - CY + 0.5f);
      uint16_t c = mix(rgb(40, 46, 56), rgb(24, 28, 36), y / (float) H);  // the bench
      if (((x * 31 + y * 17) ^ (x * y)) % 23 == 0) c = mix(c, rgb(60, 66, 78), 0.5f);
      if (hypotf(x - CX - 4, y - CY - 5) < R + 4) c = mix(c, rgb(10, 12, 16), 0.6f);  // the dish's shadow
      if (d < R + 3) c = mix(rgb(170, 190, 200), rgb(90, 110, 124), std::min(1.0f, fabsf(d - R - 1) / 2));  // glass rim
      float a = atan2f(y - CY, x - CX);
      if (d >= R + 1 && d < R + 3 && a > -2.6f && a < -1.6f) c = rgb(230, 240, 246);  // a highlight on the lid
      bench[y * W + x] = c;
      mask[y * W + x] = d < R;
    }
}

inline void set_cell_col(int i) {
  if (!mask[i]) return;
  if (own[i]) {
    const Colony &c = S->col[own[i] - 1];
    int x = i % W, y = i / W;
    float d = hypotf(x - c.ox, y - c.oy);
    uint16_t v;
    if (c.kind == SWARM) v = mix(c.col, c.col2, 0.5f + 0.5f * sinf(d * 0.55f));  // swarming rings
    else if (c.kind == MAKER) v = mix(c.col2, c.col, std::min(1.0f, d / 9));      // spores darken the old middle
    else v = mix(c.col, c.col2, 0.25f + 0.2f * sinf(d * 0.9f));
    if ((x * 7 + y * 3) % 5 == 0) v = mix(v, rgb(255, 255, 255), 0.12f);  // a sheen
    canvas[i] = v;
  } else canvas[i] = agar_col(i);
}

inline void fresh_column(int x) {
  for (int y = 0; y < H; y++) {
    int i = y * W + x;
    own[i] = 0, nut[i] = 220 + ((x * 7 + y * 13) % 36), inh[i] = drug[i] = 0;
    canvas[i] = mask[i] ? agar_col(i) : bench[i];
  }
}

inline void seed_one() {
  if (S->ncol >= NCOL) return;
  const uint16_t ROUNDC[][2] = {{rgb(244, 204, 90), rgb(214, 160, 50)}, {rgb(246, 242, 228), rgb(214, 208, 192)},
                                 {rgb(206, 56, 56), rgb(150, 30, 44)}, {rgb(250, 236, 186), rgb(222, 200, 150)}};
  const uint16_t SWARMC[][2] = {{rgb(240, 196, 164), rgb(196, 146, 124)}, {rgb(232, 224, 206), rgb(184, 166, 146)}};
  const uint16_t MAKERC[][2] = {{rgb(184, 196, 226), rgb(104, 116, 160)}, {rgb(206, 186, 216), rgb(126, 96, 150)},
                                {rgb(160, 210, 206), rgb(76, 124, 132)}};
  for (int k = 0; k < 40; k++) {
    float a = frand() * 6.2832f, r = sqrtf(frand()) * (R - 10);
    int x = CX + (int) (cosf(a) * r), y = CY + (int) (sinf(a) * r), i = y * W + x;
    if (!mask[i] || own[i]) continue;
    Colony &c = S->col[S->ncol];
    int kind = S->ncol == 0 ? MAKER : (S->ncol == 1 ? BRANCH : (int) (rnd() % 4));
    c.kind = kind, c.resist = 0, c.ox = x, c.oy = y;
    const uint16_t *p = kind == SWARM ? SWARMC[rnd() % 2] : (kind == MAKER ? MAKERC[rnd() % 3] : ROUNDC[rnd() % 4]);
    c.col = p[0], c.col2 = p[1];
    if (kind == BRANCH) c.col = rgb(236, 230, 206), c.col2 = rgb(200, 192, 166);
    c.rate = kind == ROUND ? frange(0.5f, 0.8f) : (kind == BRANCH ? 1.0f : (kind == SWARM ? 0.9f : 0.3f));
    S->ncol++;
    own[i] = S->ncol, S->cells++, set_cell_col(i);
    return;
  }
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    build();
  }
  memset(S, 0, sizeof(State));
  for (int x = 0; x < W; x++) fresh_column(x);
  for (int i = 0; i < W * H; i++) S->dish_cells += mask[i];
  memcpy(canvas, bench, W * H * 2);
  for (int i = 0; i < W * H; i++)
    if (mask[i]) canvas[i] = agar_col(i);
  int n = 4 + rnd() % 3;
  for (int k = 0; k < n; k++) seed_one();
  // start part grown, so there is something to see straight away
  S->phase = GROW;
}

inline void tap(int x, int y) {
  if (x < 0 || y < 0 || x >= W || y >= H || !mask[y * W + x]) return;
  S->drop_t = 24, S->drop_x = x, S->drop_y = y;
}

inline void apply_drug(int x0, int y0) {
  for (int y = y0 - 12; y <= y0 + 12; y++)
    for (int x = x0 - 12; x <= x0 + 12; x++) {
      if (x < 0 || y < 0 || x >= W || y >= H) continue;
      int i = y * W + x;
      float d = hypotf(x - x0, y - y0);
      if (!mask[i] || d > 12) continue;
      drug[i] = std::max<int>(drug[i], (int) (255 - d * 8));
      if (d < 7 && own[i] && !S->col[own[i] - 1].resist) own[i] = 0, S->cells--;
      set_cell_col(i);
    }
}

inline void grow_tick() {
  int born = 0;
  bool swarm_on = (frame_no / 160) % 3 == 0;  // swarmers race out, then stop to build up
  for (int k = 0; k < 280; k++) {
    int x = CX - R + (int) (rnd() % (2 * R)), y = CY - R + (int) (rnd() % (2 * R)), i = y * W + x;
    if (!mask[i] || own[i]) continue;
    int n = 0, pick = 0;
    static const int dx[] = {1, -1, 0, 0, 1, 1, -1, -1}, dy[] = {0, 0, 1, -1, 1, -1, 1, -1};
    for (int q = 0; q < 8; q++) {
      int o = own[(y + dy[q]) * W + x + dx[q]];
      if (o) {
        n++;
        if (pick == 0 || rnd() % n == 0) pick = o;
      }
    }
    if (!n) continue;
    Colony &c = S->col[pick - 1];
    float food = nut[i] / 255.0f, p = c.rate * food;
    int n4 = (own[i - 1] == pick) + (own[i + 1] == pick) + (own[i - W] == pick) + (own[i + W] == pick);
    if (c.kind == BRANCH) p = (n4 >= 1 && n <= 3) ? food * food * 0.9f : 0.004f;  // only the tips grow: fingers
    else if (c.kind == SWARM) p = swarm_on ? 0.9f * food : 0.05f * food;
    else if (c.kind == ROUND) p *= 0.4f + 0.15f * n;
    else p *= 0.5f + 0.1f * n;
    bool blocked = (drug[i] > 30 && !c.resist) || (inh[i] > 40 && c.kind != MAKER && !c.resist);
    if (blocked) {
      if (rnd() % 900 == 0 && S->ncol < NCOL) {  // a resistant mutant: same kind, a different look
        Colony &m = S->col[S->ncol];
        m = c, m.resist = 1, m.ox = x, m.oy = y, m.rate = c.rate * 0.8f + 0.1f;
        m.col = mix(c.col, rgb(250, 120, 60), 0.45f), m.col2 = mix(c.col2, rgb(200, 70, 40), 0.45f);
        S->ncol++;
        own[i] = S->ncol, S->cells++, born++, set_cell_col(i);
      }
      continue;
    }
    if (frand() < p) {
      own[i] = pick, S->cells++, born++;
      nut[i] = nut[i] * 2 / 5;
      set_cell_col(i);
    }
  }
  if (born) S->last_birth = frame_no;
}

inline void diffuse_rows(int y0, int n) {  // food soaks back in, poison spreads, the drug fades
  for (int y = std::max(y0, CY - R); y < std::min(y0 + n, CY + R); y++)
    for (int x = CX - R; x < CX + R; x++) {
      int i = y * W + x;
      if (!mask[i]) continue;
      auto nb = [&](uint8_t *g, int j) { return mask[j] ? g[j] : g[i]; };
      int sn = nb(nut, i - 1) + nb(nut, i + 1) + nb(nut, i - W) + nb(nut, i + W);
      int si = nb(inh, i - 1) + nb(inh, i + 1) + nb(inh, i - W) + nb(inh, i + W);
      int sd = nb(drug, i - 1) + nb(drug, i + 1) + nb(drug, i - W) + nb(drug, i + W);
      uint16_t old = canvas[i];
      int nv = (nut[i] * 4 + sn + 4) / 8;
      int iv = (inh[i] * 4 + si + 4) / 8;
      int dv = (drug[i] * 4 + sd) / 8;
      if (own[i]) {
        Colony &c = S->col[own[i] - 1];
        if (nv > 80) nv -= (nv - 80 + 15) / 16;  // the colony eats down to what keeps it alive
        if (c.kind == MAKER && !c.resist) iv = std::min(255, iv + 40);
        else if (iv > 150 && !c.resist && rnd() % 40 == 0) own[i] = 0, S->cells--;  // killed at the border
      }
      if (iv > 0 && (frame_no / 4 + x + y) % 5 == 0) iv--;
      if (dv > 0 && (frame_no / 4 + x) % 3 == 0) dv--;
      nut[i] = nv, inh[i] = iv, drug[i] = dv;
      if (!own[i]) {
        canvas[i] = agar_col(i);
      } else if (old == 0) set_cell_col(i);
    }
}

inline void step() {
  S->phase_t++;
  if (S->drop_t > 0 && --S->drop_t == 0) apply_drug(S->drop_x, S->drop_y);
  if (S->phase == GROW) {
    if (frame_no % 4 == 0) grow_tick();
    diffuse_rows(S->row, 6);
    S->row = (S->row + 6) % H;
    float full = S->cells / (float) S->dish_cells;
    bool stalled = false;
    if (S->phase_t % 3600 == 0) stalled = S->cells - S->cells_was < S->dish_cells / 100, S->cells_was = S->cells;
    if (full > 0.8f || stalled || S->phase_t > 36000) S->phase = OLD, S->phase_t = 0;
  } else if (S->phase == OLD) {
    diffuse_rows(S->row, 6);
    S->row = (S->row + 6) % H;
    if (S->phase_t > 400) S->phase = POUR, S->phase_t = 0, S->pour_x = CX - R - 2;
  } else if (S->phase == POUR) {  // fresh agar flows in from the left
    for (int k = 0; k < 2; k++)
      if (S->pour_x < CX + R + 2) fresh_column(S->pour_x++);
    if (S->pour_x >= CX + R + 2) {
      S->phase = SEED, S->phase_t = 0, S->ncol = 0, S->cells = 0, S->seeds_left = 4 + rnd() % 3;
      for (int x = 0; x < W; x++)
        for (int y = 0; y < H; y++) canvas[y * W + x] = mask[y * W + x] ? agar_col(y * W + x) : bench[y * W + x];
    }
  } else if (S->phase == SEED) {
    if (S->phase_t % 30 == 0 && S->seeds_left > 0) seed_one(), S->seeds_left--;
    if (S->seeds_left == 0) S->phase = GROW, S->phase_t = 0, S->last_birth = frame_no, S->cells_was = 0;
  }
}

inline void draw() {
  memcpy(px, canvas, W * H * 2);
  if (S->phase == POUR) {  // the pouring edge
    int x = S->pour_x;
    for (int y = CY - R; y < CY + R; y++)
      if (x >= 0 && x < W && mask[y * W + x]) put(x, y, rgb(236, 210, 150)), put(x - 1, y, rgb(220, 186, 120));
  }
  if (S->drop_t > 0) {  // the drop falling from the pipette, and the tip
    int y = S->drop_y - S->drop_t * 2, x = S->drop_x;
    rect(x - 1, y - 1, 3, 3, rgb(200, 230, 246)), put(x, y - 1, rgb(255, 255, 255));
    for (int k = 4; k < 30; k++) put(x, y - k - (24 - S->drop_t), rgb(220, 226, 232)), put(x + 1, y - k - (24 - S->drop_t), rgb(170, 176, 184));
  }
}
}  // namespace bact
}  // namespace diorama
