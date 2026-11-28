// Ski slope: one run seen from the bottom, a chairlift up the right side. Skiers and boarders
// queue, ride up, and come down each on their own line, leaving tracks in the snow. Where they
// turn they scrape snow off and push it into a pile just below, and they like to turn on a
// bump, so moguls grow where the traffic turns most. Fresh snow now and then covers it all.
// The lift runs 9 to 4, busier at weekends and holidays (real date); at night the slope empties
// and a groomer with its lights on smooths it back to corduroy, row by row.
// Tap: someone wipes out there (skis and poles everywhere), then picks it all up.
#pragma once

namespace diorama {
namespace ski {
static const int NSK = 40, NCH = 16, TOPY = 22, BOTY = 140;
static const float BX = 142, BY = 144, TX = 108, TY = 18;  // lift stations
enum { OFF, QUEUE, LIFT, SKI, FALLEN, GATHER, TOLODGE };
struct Skier {
  float x, y, vx, vy, x0, w;
  int16_t t; uint8_t state, board, dir, chair;
  uint16_t jacket, pants, hat;
  float gx[4], gy[4], gvx[4], gvy[4]; uint8_t got;
};
struct Chair { float u; int8_t who[2]; };
struct State {
  Skier sk[NSK];
  Chair ch[NCH];
  int8_t queue[NSK];
  int nq, snow_t, groom_row, groom_dir, groom_on, dark_was, closing;
  float gx, gy, snow_level;
};
inline State *S = nullptr;
inline uint8_t *track = nullptr, *mog = nullptr, *cord = nullptr;
inline uint16_t *bg_day = nullptr, *bg_night = nullptr, *canvas = nullptr;

inline float xl(float y) { return 72 - (y - TOPY) * 0.42f; }
inline float xr(float y) { return 96 + (y - TOPY) * 0.2f; }
inline bool on_run(int x, int y) { return y >= TOPY && y < 156 && x > xl(y) && x < xr(y); }
inline float scale(float y) { return 0.35f + 0.65f * y / H; }

inline bool dark_now() {
  float lh = local_hours(), r, s;
  sun_times(r, s);
  return lh < r - 0.4f || lh > s + 0.4f;
}
inline int dow_local() {  // 0 Sunday .. 6 Saturday
  long days = (long) floor((utc_now() + tz_min * 60.0) / 86400.0);
  return (int) (((days + 4) % 7 + 7) % 7);
}
inline bool busy_day() {
  int d = dow_local();
  if (d == 0 || d == 6) return true;
  long days = (long) floor((utc_now() + tz_min * 60.0) / 86400.0);
  long z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;  // civil date, for the holidays
  long doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  long doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
  int md = (int) (doy - (153 * mp + 2) / 5 + 1), mo = (int) (mp < 10 ? mp + 3 : mp - 9);
  return (mo == 12 && md >= 20) || (mo == 1 && md <= 2) || (mo == 2 && md >= 14 && md <= 22) || (mo == 11 && md >= 26 && md <= 29);
}
inline bool lift_open() {
  float lh = local_hours();
  return lh >= 9 && lh < 16;
}

inline void lift_pos(float u, bool up, float &x, float &y) {
  x = BX + (TX - BX) * u + (up ? 0 : 4 * scale(BY + (TY - BY) * u));
  y = BY + (TY - BY) * u;
}

inline void build_bg(uint16_t *bg, bool dark) {
  uint32_t seed = 777;
  auto R = [&]() { seed = seed * 1103515245u + 12345u; return seed >> 16; };
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      float ridge = 12 + 6 * sinf(x * 0.04f + 1) + 3 * sinf(x * 0.11f) - std::max(0.0f, 14 - fabsf(x - 84) * 0.5f);
      uint16_t c;
      if (y < ridge) c = dark ? mix(rgb(4, 8, 24), rgb(16, 26, 56), y / ridge) : mix(rgb(90, 150, 220), rgb(180, 214, 240), y / ridge);
      else c = dark ? rgb(54, 62, 96) : rgb(232, 238, 248);  // snow under the trees
      if (dark && y < ridge && (R() & 127) == 0) c = rgb(220, 220, 236);
      bg[y * W + x] = c;
    }
  // the summit rock and snowfields
  for (int y = 0; y < 30; y++)
    for (int x = 60; x < 112; x++) {
      float ridge = 12 + 6 * sinf(x * 0.04f + 1) + 3 * sinf(x * 0.11f) - std::max(0.0f, 14 - fabsf(x - 84) * 0.5f);
      if (y >= ridge && y < ridge + 3 && (x + y) % 5 < 2) bg[y * W + x] = dark ? rgb(40, 44, 60) : rgb(120, 120, 130);
    }
  // forest either side of the run, smaller trees further up
  for (int k = 0; k < 520; k++) {
    float y = 14 + (R() % 1000) / 1000.0f * 146, x = (R() % 1000) / 1000.0f * W;
    if (x > xl(y) - 2 && x < xr(y) + 2) continue;
    float lx, ly;
    float u = (BY - y) / (BY - TY);  // keep the lift line clear
    if (u > -0.1f && u < 1.05f) {
      lift_pos(std::clamp(u, 0.0f, 1.0f), true, lx, ly);
      if (fabsf(x - lx) < 6 * scale(y) + 2) continue;
    }
    if (y > 128 && x < 46) continue;  // the lodge
    float s = scale(y);
    int h = (int) (3 + 9 * s), w = (int) (1 + 3 * s);
    uint16_t g1 = dark ? rgb(14, 30, 30) : rgb(30, 76, 56), g2 = dark ? rgb(8, 20, 22) : rgb(20, 56, 42);
    uint16_t sn = dark ? rgb(80, 90, 124) : rgb(236, 242, 250);
    for (int j = 0; j < h; j++) {
      int ww = std::min(w, j * w / std::max(1, h - 2) + (j > 0));
      for (int i = -ww; i <= ww; i++) {
        int px_ = (int) x + i, py_ = (int) y - h + j;
        if (px_ < 0 || px_ >= W || py_ < 0) continue;
        bg[py_ * W + px_] = (j % 3 == 0 && i < 0) ? sn : (i > 0 ? g2 : g1);
      }
    }
    if ((int) y < H) bg[(int) y * W + (int) x] = dark ? rgb(30, 20, 20) : rgb(80, 60, 40);
  }
  // the lodge, bottom left: timber walls, a snowy gable roof, windows lit at night
  for (int y = 124; y < 160; y++)
    for (int x = 0; x < 46; x++) {
      int over = (y - 124) * 2 - abs(x - 22);
      if (over < 0) continue;
      uint16_t c;
      if (y < 141) c = over < 2 ? (dark ? rgb(60, 50, 60) : rgb(120, 110, 110)) : (dark ? rgb(130, 140, 176) : rgb(246, 248, 252));
      else if (y == 141) c = dark ? rgb(30, 20, 16) : rgb(70, 46, 30);
      else c = (y % 3 == 0) ? (dark ? rgb(40, 26, 20) : rgb(110, 70, 44)) : (dark ? rgb(54, 36, 26) : rgb(140, 92, 56));
      bg[y * W + x] = c;
    }
  for (int k = 0; k < 4; k++)
    for (int j = 0; j < 4; j++)
      for (int i = 0; i < 5; i++) bg[(146 + j) * W + 4 + k * 10 + i] = dark ? ((i + j) % 4 ? rgb(255, 210, 120) : rgb(230, 170, 90)) : rgb(70, 90, 110);
  // lift: towers, cables, base and top huts
  for (int k = 0; k <= 7; k++) {
    float x, y;
    lift_pos(k / 7.0f, true, x, y);
    int h = (int) (4 + 8 * scale(y));
    for (int j = 0; j < h; j++) bg[std::min(H - 1, (int) y + j) * W + (int) x + 2] = dark ? rgb(70, 74, 90) : rgb(90, 96, 110);
    bg[(int) y * W + (int) x] = bg[(int) y * W + (int) x + 4] = dark ? rgb(70, 74, 90) : rgb(90, 96, 110);
  }
  for (int k = 0; k <= 400; k++)
    for (int up = 0; up < 2; up++) {
      float x, y;
      lift_pos(k / 400.0f, up, x, y);
      bg[(int) y * W + (int) x] = dark ? rgb(40, 40, 50) : rgb(50, 50, 60);
    }
  auto hut = [&](int x0, int y0, int w, int h) {
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w; i++) {
        uint16_t c = j < 2 ? (dark ? rgb(120, 130, 160) : rgb(240, 244, 250)) : (dark ? rgb(80, 40, 36) : rgb(170, 60, 50));
        if (j == h / 2 && i % 3 == 1) c = dark ? rgb(255, 210, 120) : rgb(80, 100, 120);
        if (x0 + i < W && y0 + j < H) bg[(y0 + j) * W + x0 + i] = c;
      }
  };
  hut(144, 140, 14, 10), hut(108, 12, 8, 6);
}

inline uint16_t snow_col(int i, bool dark) {
  int x = i % W, y = i / W;
  uint16_t c = dark ? rgb(150, 164, 206) : rgb(248, 250, 255);
  if (cord[i] && track[i] < 60) c = (y % 2) ? (dark ? rgb(136, 150, 194) : rgb(232, 238, 250)) : c;
  c = mix(c, dark ? rgb(110, 122, 170) : rgb(196, 208, 228), track[i] / 400.0f);
  int g = (int) mog[i] - (int) mog[std::max(0, i - 2 * W - 1)];
  if (g) c = mix(c, g > 0 ? (dark ? rgb(180, 190, 230) : rgb(255, 255, 255)) : (dark ? rgb(70, 80, 130) : rgb(150, 166, 200)), std::min(0.75f, fabsf(g) * 0.12f));
  if (!track[i] && ((x * 2654435761u ^ y * 40503u) >> 7) % 97 == 0) c = dark ? rgb(220, 226, 250) : rgb(200, 224, 255);  // sparkle
  if (x <= xl(y) + 1 || x >= xr(y) - 1) c = mix(c, dark ? rgb(60, 70, 100) : rgb(200, 210, 226), 0.4f);  // the run's edge
  return c;
}
inline void touch_cell(int x, int y) {
  if (x < 0 || y < 0 || x >= W - 1 || y >= H - 1) return;
  int i = y * W + x;
  if (on_run(x, y)) canvas[i] = snow_col(i, S->dark_was);
  if (on_run(x + 1, y + 1)) canvas[i + W + 1] = snow_col(i + W + 1, S->dark_was);
}
inline void repaint() {
  memcpy(canvas, S->dark_was ? bg_night : bg_day, W * H * 2);
  for (int y = TOPY; y < 156; y++)
    for (int x = 0; x < W; x++)
      if (on_run(x, y)) canvas[y * W + x] = snow_col(y * W + x, S->dark_was);
}

inline void colours(Skier &s) {
  static const uint16_t J[] = {0xF800, 0x001F, 0xFFE0, 0x07E0, 0xF81F, 0xFD20, 0x07FF, 0x8010, 0xFFFF, 0x2104, 0xFB2C, 0x4C9F};
  s.jacket = J[rnd() % 12], s.pants = rnd() % 2 ? rgb(30, 30, 40) : J[rnd() % 12], s.hat = J[rnd() % 12];
  s.board = rnd() % 4 == 0;
}

inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    track = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
    mog = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
    cord = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
    bg_day = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    bg_night = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    canvas = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    build_bg(bg_day, false), build_bg(bg_night, true);
    memset(track, 0, W * H), memset(mog, 30, W * H), memset(cord, 1, W * H);
  }
  memset(S, 0, sizeof(State));
  for (int i = 0; i < NCH; i++) S->ch[i] = {i / (float) NCH, {-1, -1}};
  for (auto &s : S->sk) s.state = OFF, colours(s);
  S->dark_was = dark_now(), S->groom_on = 0, S->gx = 150, S->gy = 152;
  repaint();
}

inline void fall(Skier &s) {
  s.state = FALLEN, s.t = 90 + rnd() % 60, s.got = 0;
  for (int k = 0; k < 4; k++) {  // yard sale
    float a = frange(-2.6f, -0.5f) + (rnd() % 2 ? 0 : 3.1416f) * 0, sp = frange(0.4f, 1.3f);
    s.gx[k] = s.x, s.gy[k] = s.y, s.gvx[k] = cosf(a) * sp * (rnd() % 2 ? 1 : -1) + s.vx * 0.5f, s.gvy[k] = fabsf(sinf(a)) * sp * 0.6f + s.vy * 0.6f;
  }
}

inline void tap(int x, int y) {
  Skier *best = nullptr;
  float bd = 18;
  for (auto &s : S->sk)
    if (s.state == SKI) {
      float d = hypotf(s.x - x, s.y - y);
      if (d < bd) bd = d, best = &s;
    }
  if (!best && on_run(x, y))
    for (auto &s : S->sk)
      if (s.state == OFF) {
        best = &s, s.x = x, s.y = y, s.vx = 0, s.vy = 0.4f, s.x0 = x, s.w = 8;
        break;
      }
  if (best) fall(*best);
}

inline void start_run(Skier &s) {
  s.state = SKI, s.x = TX - 6 + frange(-3, 3), s.y = TY + 6, s.vy = 0.15f, s.vx = frange(-0.2f, 0.2f);
  s.x0 = frange(xl(60) + 8, xr(60) - 8), s.w = s.board ? frange(6, 12) : frange(3, 9), s.dir = rnd() % 2;
}

inline void ski_step(Skier &s) {
  float sc = scale(s.y);
  // follow the chosen line, swinging from side to side
  float lx = s.x0 + (s.y - 60) * (s.x0 - 80) * 0.004f;
  float side = s.dir ? 1.0f : -1.0f;
  float lat = (s.board ? 0.5f : 0.6f) * sc;
  s.vx += (side * lat - s.vx) * (s.board ? 0.05f : 0.09f);
  bool turn = (side > 0 && s.x > lx + s.w * sc) || (side < 0 && s.x < lx - s.w * sc);
  int ix = (int) s.x, iy = (int) s.y;
  if (!turn && fabsf(s.x - lx) > s.w * sc * 0.4f && iy > 30 && iy < H - 2) {  // a bump right here: turn on it
    int m = mog[iy * W + ix];
    if (m > 36 && mog[(iy + 2) * W + ix] < m && rnd() % 3 == 0) turn = true;
  }
  if (turn) {
    s.dir ^= 1;
    if (iy > 30 && iy < H - 6 && on_run(ix, iy)) {  // scrape here, pile it up in a heap just below
      for (int j = -2; j <= 2; j++)
        for (int k = -3; k <= 3; k++) {
          int r2 = k * k + j * j * 2;
          if (r2 > 9) continue;
          int x = ix + k - (int) side, y = iy + 3 + j, i = y * W + x;
          if (!on_run(x, y)) continue;
          if (mog[i] < 60) mog[i] += 1;
          touch_cell(x, y);
          x = ix + k, y = iy + j - 1, i = y * W + x;  // scraped out of the turn
          if (!on_run(x, y)) continue;
          if (mog[i] > 0) mog[i] -= 1;
          touch_cell(x, y);
        }
    }
  }
  float edge_l = xl(s.y) + 3, edge_r = xr(s.y) - 3;
  if (s.x < edge_l) s.vx += 0.05f;
  if (s.x > edge_r) s.vx -= 0.05f;
  float down = (s.board ? 0.4f : 0.48f) * sc * (1 - 0.5f * fabsf(s.vx) / (lat + 0.01f));
  s.vy += (down - s.vy) * 0.05f;
  s.x += s.vx, s.y += s.vy;
  // tracks in the snow
  for (int k = 0; k < (s.board ? 2 : 1) + 1; k += s.board ? 1 : 2) {
    int x = (int) s.x + k - (s.board ? 0 : 0), y = (int) s.y;
    if (on_run(x, y)) {
      int i = y * W + x;
      if (track[i] < 230) track[i] += 26, touch_cell(x, y);
      cord[i] = 0;
    }
  }
}

inline void step() {
  bool dark = dark_now();
  if (dark != (bool) S->dark_was) S->dark_was = dark, repaint();
  bool open = lift_open();
  float lh = local_hours();
  int want = !open ? 0 : (busy_day() ? 34 : 14);
  if (lh < 9.7f) want = want * (lh - 9) / 0.7f;  // a slow start
  int active = 0;
  for (auto &s : S->sk) active += s.state != OFF;
  // arrivals from the lodge join the queue
  if (open && active < want && rnd() % 40 == 0)
    for (auto &s : S->sk)
      if (s.state == OFF) {
        colours(s);
        s.state = QUEUE, s.x = 40, s.y = 150, S->queue[S->nq++] = &s - S->sk;
        break;
      }
  // the lift turns while it is open, or until it is empty
  bool anyone = false;
  for (auto &c : S->ch) anyone = anyone || c.who[0] >= 0 || c.who[1] >= 0;
  if (open || anyone) {
    for (auto &c : S->ch) {
      c.u += 0.0011f;
      if (c.u >= 1) {  // off at the top
        c.u -= 1;
        for (int k = 0; k < 2; k++)
          if (c.who[k] >= 0) start_run(S->sk[c.who[k]]), c.who[k] = -1;
        if (open && S->nq > 0)  // and the next ones on at the bottom
          for (int k = 0; k < 2 && S->nq > 0; k++) {
            int i = S->queue[0];
            memmove(S->queue, S->queue + 1, --S->nq);
            c.who[k] = i, S->sk[i].state = LIFT;
          }
      }
    }
  }
  // fresh snow every few hours: falls for a while and slowly covers the tracks
  if (S->snow_t > 0) {
    S->snow_t--;
    for (int k = 0; k < 120; k++) {
      int x = rnd() % W, y = TOPY + rnd() % (156 - TOPY), i = y * W + x;
      if (!on_run(x, y)) continue;
      bool ch = false;
      if (track[i]) track[i] = track[i] * 7 / 8, ch = true;
      if (mog[i] != 30 && rnd() % 3 == 0) mog[i] += mog[i] > 30 ? -1 : 1, ch = true;
      if (ch) touch_cell(x, y);
    }
  } else if (rnd() % 30000 == 0) S->snow_t = 2400 + rnd() % 4000;
  // skiers
  for (auto &s : S->sk) {
    switch (s.state) {
      case QUEUE: {
        int pos = 0;
        for (int k = 0; k < S->nq; k++)
          if (S->queue[k] == &s - S->sk) pos = k;
        float tx = BX - 8 - pos * 3, ty = 150 + (pos % 2);
        s.x += (tx - s.x) * 0.04f, s.y += (ty - s.y) * 0.04f;
        if (!open) {  // closed: back to the lodge
          s.state = TOLODGE;
          for (int k = 0; k < S->nq; k++)
            if (S->queue[k] == &s - S->sk) memmove(S->queue + k, S->queue + k + 1, S->nq - k - 1), S->nq--;
        }
        break;
      }
      case SKI:
        ski_step(s);
        if (s.y > BOTY + 6) {
          if (open && rnd() % 5) {
            s.state = QUEUE, S->queue[S->nq++] = &s - S->sk;
          } else s.state = TOLODGE;
        }
        break;
      case FALLEN:
        for (int k = 0; k < 4; k++) {
          s.gx[k] += s.gvx[k], s.gy[k] += s.gvy[k];
          s.gvx[k] *= 0.9f, s.gvy[k] *= 0.9f;
        }
        s.vx *= 0.85f, s.vy *= 0.85f, s.x += s.vx, s.y += s.vy;
        if (--s.t <= 0) s.state = GATHER;
        break;
      case GATHER: {  // side-step about picking up each thing
        int k = 0;
        while (k < 4 && (s.got >> k & 1)) k++;
        if (k == 4) {
          s.state = SKI, s.vy = 0.05f, s.x0 = s.x;
          break;
        }
        float dx = s.gx[k] - s.x, dy = s.gy[k] - s.y, d = hypotf(dx, dy);
        if (d < 1) s.got |= 1 << k;
        else s.x += dx / d * 0.12f, s.y += dy / d * 0.12f;
        break;
      }
      case TOLODGE: {
        float dx = 30 - s.x, dy = 152 - s.y, d = hypotf(dx, dy);
        if (d < 2) s.state = OFF;
        else s.x += dx / d * 0.5f, s.y += dy / d * 0.5f;
        break;
      }
      default:
        break;
    }
  }
  // the groomer: out after dark once the slope is empty, back and forth from the top down
  float gh = lh;
  bool groom_time = dark && (gh > 20 || gh < 5);
  if (!S->groom_on && groom_time && active == 0) S->groom_on = 1, S->groom_row = TOPY + 2, S->groom_dir = 1, S->gx = xr(BOTY) - 4, S->gy = 150;
  if (S->groom_on == 1) {  // climbing to the top
    float dx = xl(TOPY + 2) + 4 - S->gx, dy = TOPY + 2 - S->gy, d = hypotf(dx, dy);
    if (d < 1) S->groom_on = 2, S->gx = xl(S->groom_row) + 3;
    else S->gx += dx / d * 0.25f, S->gy += dy / d * 0.25f;
  } else if (S->groom_on == 2) {
    float sc = scale(S->gy);
    S->gx += S->groom_dir * 0.3f * sc + 0.0f, S->gy = S->groom_row;
    int w = (int) (7 * sc) + 1;
    for (int j = -2; j <= (int) (3 * sc) + 1; j++)
      for (int i = -w / 2; i <= w / 2; i++) {
        int x = (int) S->gx + i, y = (int) S->gy + j;
        if (!on_run(x, y)) continue;
        int k = y * W + x;
        if (track[k] || mog[k] != 30 || !cord[k]) track[k] = 0, mog[k] = 30, cord[k] = 1, touch_cell(x, y), touch_cell(x - 1, y - 1);
      }
    if ((S->groom_dir > 0 && S->gx > xr(S->gy) - 3) || (S->groom_dir < 0 && S->gx < xl(S->gy) + 3)) {
      S->groom_dir = -S->groom_dir, S->groom_row += std::max(2, (int) (5 * scale(S->gy)));
      if (S->groom_row > 154) S->groom_on = 3;
    }
  } else if (S->groom_on == 3) {  // parked by the base hut
    float dx = 136 - S->gx, dy = 154 - S->gy, d = hypotf(dx, dy);
    if (d > 1) S->gx += dx / d * 0.3f, S->gy += dy / d * 0.3f;
    if (!groom_time) S->groom_on = 0;
  }
}

inline void draw_person(const Skier &s) {
  int x = (int) s.x, y = (int) s.y;
  float sc = scale(s.y);
  int h = sc > 0.75f ? 4 : (sc > 0.5f ? 3 : 2);
  uint16_t ski = rgb(30, 30, 40);
  if (s.state == FALLEN || (s.state == GATHER && s.got != 15 && (frame_no / 8) % 4 == 0)) {  // down in the snow
    put(x - 1, y, s.jacket), put(x, y, s.jacket), put(x + 1, y, s.pants), put(x - 2, y, s.hat);
    put(x, y - 1, rgb(250, 250, 255)), put(x + 2, y + 1, rgb(250, 250, 255));  // spray
    return;
  }
  if (s.state == SKI) {
    int lean = s.vx > 0.15f ? 1 : (s.vx < -0.15f ? -1 : 0);
    if (s.board) for (int k = -2; k <= 2; k++) put(x + k, y, s.hat);
    else put(x - 1, y, ski), put(x + 1, y, ski), put(x - 1 + lean, y - 1 + (h < 3), ski);
    if (!s.board && h >= 3) put(x - 2, y - 2, rgb(120, 120, 130)), put(x + 2, y - 2, rgb(120, 120, 130));  // poles
    for (int j = 1; j < h; j++) put(x + (j > h / 2 ? lean : 0), y - j, j < h / 2 + 1 ? s.pants : s.jacket);
    put(x + lean, y - h, s.hat);
    if (fabsf(s.vx) > 0.25f && h >= 3) put(x - (s.vx > 0 ? 2 : -2), y, rgb(255, 255, 255));  // spray off the edges
    return;
  }
  for (int j = 0; j < h; j++) put(x, y - j, j < h / 2 ? s.pants : s.jacket);
  put(x, y - h, s.hat);
}

inline void draw() {
  bool dark = S->dark_was;
  memcpy(px, canvas, W * H * 2);
  // gear scattered about after a fall
  for (auto &s : S->sk)
    if (s.state == FALLEN || s.state == GATHER)
      for (int k = 0; k < 4; k++) {
        if (s.got >> k & 1) continue;
        int x = (int) s.gx[k], y = (int) s.gy[k];
        if (k < 2) put(x, y, s.board ? s.hat : rgb(200, 40, 40)), put(x + 1, y + (k ? 1 : 0), s.board ? s.hat : rgb(200, 40, 40)), put(x + 2, y + (k ? 1 : 0), rgb(30, 30, 40));
        else put(x, y, rgb(140, 140, 150)), put(x, y - 1, rgb(140, 140, 150));
      }
  // chairs and riders
  for (auto &c : S->ch) {
    float x, y;
    lift_pos(c.u, true, x, y);
    int ix = (int) x, iy = (int) y;
    put(ix, iy + 1, rgb(60, 60, 70)), put(ix, iy + 2, rgb(60, 60, 70)), put(ix - 1, iy + 3, rgb(60, 60, 70)), put(ix + 1, iy + 3, rgb(60, 60, 70));
    for (int k = 0; k < 2; k++)
      if (c.who[k] >= 0) {
        const Skier &s = S->sk[c.who[k]];
        put(ix - 1 + 2 * k, iy + 2, s.jacket), put(ix - 1 + 2 * k, iy + 1, s.hat);
      }
    lift_pos(1 - c.u, false, x, y);  // the empty ones coming back down
    put((int) x, (int) y + 1, rgb(60, 60, 70)), put((int) x, (int) y + 2, rgb(80, 80, 90));
  }
  // people, back to front
  static uint8_t ord[NSK];
  int n = 0;
  for (int i = 0; i < NSK; i++)
    if (S->sk[i].state != OFF && S->sk[i].state != LIFT) ord[n++] = i;
  for (int i = 1; i < n; i++) {
    uint8_t k = ord[i];
    int j = i - 1;
    while (j >= 0 && S->sk[ord[j]].y > S->sk[k].y) ord[j + 1] = ord[j], j--;
    ord[j + 1] = k;
  }
  for (int i = 0; i < n; i++) draw_person(S->sk[ord[i]]);
  // the groomer
  if (S->groom_on) {
    float sc = scale(S->gy);
    int x = (int) S->gx, y = (int) S->gy, w = (int) (7 * sc) + 1, h = (int) (4 * sc) + 2;
    if (S->groom_on == 2 && dark)  // headlights on the snow ahead
      for (int j = -3; j <= 3; j++)
        for (int i = 2; i < 14; i++) {
          if (abs(j) > i / 3 + 1) continue;
          int lx = x + S->groom_dir * (w / 2 + i), ly = y + j;
          add_light(lx, ly, 60 - i * 3, 56 - i * 3, 40 - i * 3);
        }
    rect(x - w / 2, y - h + 1, w, h, rgb(200, 40, 30));
    rect(x - w / 2 + 1, y - h - 1, w / 2, 2, rgb(60, 70, 90));  // cab
    put(x - w / 2 + 1, y - h - 1, rgb(150, 200, 230));
    for (int i = -w / 2 - 1; i <= w / 2 + 1; i++) put(x + i, y + 1, rgb(40, 40, 44));  // tracks
    if ((frame_no / 6) % 2) put(x, y - h - 2, rgb(255, 180, 40));  // beacon
    if (dark) put(x + S->groom_dir * (w / 2 + 1), y - 1, rgb(255, 250, 220));
  }
  // falling snow
  if (S->snow_t > 0)
    for (int k = 0; k < 70; k++) {
      uint32_t h = k * 2654435761u;
      int x = (int) ((h % W) + sinf(frame_no * 0.03f + k) * 3), y = (int) ((h >> 8) % H + frame_no * (0.5f + (k % 3) * 0.3f)) % H;
      put(x, y, dark ? rgb(190, 196, 220) : rgb(255, 255, 255));
    }
}
}  // namespace ski
}  // namespace diorama
