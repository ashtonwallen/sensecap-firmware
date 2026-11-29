// River Delta: distributaries compete for discharge on a gently sloping, erodible coastal plain. Floods scour new
// paths, slack water builds bars, and dry ground grows grass, scrub and then woodland. Swipe between the delta,
// today's change against yesterday's banks, a cross-section (swipe up or down to move it), and the delta's record.
// Tap the map for a card about that channel, island or patch of bay. It is a model: no real place, and its metres
// and hectares are model units (a cell is 100 m). Drawn at 160x160 (3x) through pixels.h. The bed and the banks are
// kept in preferences every 5 minutes, with a small daily record of land area.
#pragma once
#include <cstdio>
#include "pixels.h"
#include "esphome/core/preferences.h"

namespace delta {
constexpr int COLS = 64, ROWS = 57, COUNT = COLS * ROWS, MAP_H = 148, NV = 4, HIST = 120, DAYS = 30;
constexpr float SEA = 64.0f;
// Tuned on long runs so lobes build, get plugged, drown and rebuild instead of settling into one fan.
constexpr float DELTA_W0 = .6f, DELTA_W1 = .02f, DELTA_W2 = .6f;  // how widely water spreads over flat ground
constexpr float DELTA_LAT = .26f, DELTA_CAP2 = .0007f, DELTA_LEVEE = 1.5f, DELTA_BIG = 1.5f;
constexpr float DELTA_VEG_ROUGH = 1.5f, DELTA_VEG_HOLD = .6f;  // grown ground steers water and resists scour
constexpr float DELTA_SINK = .0005f, DELTA_SINK_TOP = 5.f, DELTA_WAVE = .005f;
constexpr int DELTA_SHELF = 6, DELTA_JAM_MIN = 20;
constexpr uint32_t MAGIC = 0x444c5402, REC_MAGIC = 0x444c5203;
constexpr int BANK_BYTES = (COUNT + 7) / 8, AGE_TICKS = 1200;
enum { V_MAP, V_CHANGE, V_SECTION, V_RECORD };
struct Snapshot {
  uint32_t magic, ticks;
  int32_t day;
  uint16_t elevation[COUNT];  // 1/256 bed-height units
  uint8_t previous_day, banks[BANK_BYTES], dated_banks[BANK_BYTES];
};
struct Record {  // a month of daily land area, kept separately so older saves still load
  uint32_t magic;
  int32_t first_day, last_day;
  uint32_t floods, jams;
  uint16_t land[DAYS];
};
struct Cell {
  float bed, water, sediment, split[3];
  uint8_t age;  // how long the ground has been dry, in minutes (caps at 255)
};
struct Fleck { int x, y; uint8_t phase; bool silt; };
inline Snapshot *snap = nullptr;
inline Cell *land = nullptr;
inline uint16_t *queue = nullptr;  // scratch for the island fill
inline Fleck flecks[63]{};
inline Record rec{};
inline esphome::ESPPreferenceObject pref, rec_pref;
inline bool clock_seen = false, booted = false, flooding = false;
inline uint32_t last_save = 0;
inline float discharge = 0;
inline int view = V_MAP, sec_row = 40, local_hour = -1, local_minute = 0, sel_x = -1, sel_y = -1, sec_col = -1;
inline uint8_t flow_hist[HIST], land_hist[HIST];
inline int flow_n = 0, land_n = 0;
inline uint16_t land_cells = 0;
inline uint32_t next_jam = 0;
inline int jams = 0, jam_x = -1, jam_y = -1;
inline void jam();

inline const uint16_t C_INK = px::hex(0xe6ede4), C_DIM = px::hex(0xa9c2b7), C_FAINT = px::hex(0x5f7a72);
inline const uint16_t C_BAR = px::hex(0x142a2c), C_PANEL = px::hex(0x1b3433), C_SEL = px::hex(0xffdd9c);
inline const uint16_t C_GAIN = px::hex(0xf0c66a), C_LOSS = px::hex(0xd8694a);

inline int idx(int x, int y) { return y * COLS + x; }
inline uint32_t hash(int x, int y) {
  uint32_t n = uint32_t(x) * 0x9e3779b1u + uint32_t(y) * 0x85ebca77u;
  n = (n ^ (n >> 16)) * 0x7feb352du;
  return n ^ (n >> 15);
}
inline float seed_bed(int x, int y) {
  const float center = 31 + 3.5f * sinf(y * .17f);
  const float shore = 25 + 14 * expf(-powf((x - 34) / 19.f, 2.f)) + 1.8f * sinf(x * .32f);
  float height = SEA + (shore - y) * 1.45f + 1.5f * sinf(x * .46f + y * .24f) + 1.4f * cosf(x * .15f - y * .53f);
  const float fan = std::max(0.f, float(y - 16));
  const float trunk = fabsf(x - center);
  const float left = fabsf(x - (center - .71f * fan));
  const float right = fabsf(x - (center + .58f * fan));
  const float channel = std::min(trunk, std::min(left, right));
  const float cut = std::clamp(1.f - channel / 3.9f, 0.f, 1.f) * std::clamp((45.f - y) / 9.f, 0.f, 1.f);
  return height - 17.f * cut;
}
inline bool dry(int i) { return land[i].bed >= SEA && land[i].water < .7f; }
inline void snapshot_banks(uint8_t *mask) {
  memset(mask, 0, BANK_BYTES);
  for (int i = 0; i < COUNT; i++) if (dry(i)) mask[i / 8] |= uint8_t(1u << (i % 8));
}
inline void set_clock(int h, int m) { if (h >= 0 && h < 24) local_hour = h, local_minute = m; }
inline void set_hour(int h) { set_clock(h, 0); }
inline void note_day(int day) {
  if (!rec.first_day) rec.first_day = day;
  if (day > rec.last_day) {
    // shift the month along by the days that passed, then record today's land
    int gap = rec.last_day ? std::min<long>(DAYS, (long) day - rec.last_day) : 0;
    if (gap > 0) {
      memmove(rec.land, rec.land + gap, (DAYS - gap) * sizeof(uint16_t));
      for (int i = DAYS - gap; i < DAYS; i++) rec.land[i] = 0;
    }
    rec.last_day = day;
  }
}
inline void set_day(int day) {
  if (!land || !snap || day <= 0) return;
  if (day != snap->day) {
    if (snap->day && day == snap->day + 1) {
      // Before SNTP on reboot the simulation can already have run for a while.
      // The dated mask is the last bank observation actually made yesterday.
      if (clock_seen) snapshot_banks(snap->banks);
      else memcpy(snap->banks, snap->dated_banks, BANK_BYTES);
      snap->previous_day = 1;
    } else if (snap->day) {
      snapshot_banks(snap->banks);
      snap->previous_day = 0;
    }
    snap->day = day;
    last_save = esphome::millis() - 300000u;
  }
  note_day(day);
  clock_seen = true;
}
// Water and its load travel to the next row. Lower exits capture more of
// the flow. High water spreads across saddles that are dry at base flow.
inline void route(bool evolve) {
  const float season = float(snap->ticks % 2400) / 2400.f;
  float rain = std::max(0.f, 1.f - fabsf(season - .5f) * 6.f);
  // one season in five brings a great flood that can break the banks
  if (hash(snap->ticks / 2400, 7) % 5 == 0) rain *= DELTA_BIG;
  if (evolve && snap->ticks % 2400 == 1200 && snap->ticks >= next_jam) {
    if (next_jam) jam();
    next_jam = snap->ticks + 2400u * px::irange(DELTA_JAM_MIN, DELTA_JAM_MIN * 2);
  }
  discharge = 15.f + 33.f * rain * rain;
  for (int i = 0; i < COUNT; i++) land[i].water = 0, land[i].sediment = 0;
  for (int x = 29; x <= 33; x++) {
    auto &c = land[x];
    c.water = discharge * (3 - abs(x - 31)) / 9.f;
    c.sediment = c.water * (.009f + .031f * rain);
  }
  for (int y = 0; y < ROWS - 1; y++)
    for (int x = 0; x < COLS; x++) {
      auto &c = land[idx(x, y)];
      if (c.water < .0008f) continue;
      float lowest = 1000, level[3];
      for (int d = 0; d < 3; d++) {
        const int nx = x + d - 1;
        if (nx < 0 || nx >= COLS) { level[d] = 1000; continue; }
        const Cell &n = land[idx(nx, y + 1)];
        // grown-over ground is rough: water prefers open channels
        level[d] = n.bed + (d == 1 ? 0.f : DELTA_LAT) + (n.bed >= SEA ? DELTA_VEG_ROUGH * n.age / 255.f : 0.f);
        lowest = std::min(lowest, level[d]);
      }
      const float width = DELTA_W0 + DELTA_W1 * c.water + DELTA_W2 * rain;
      float total = 0;
      for (int d = 0; d < 3; d++) {
        float fraction = std::max(0.f, 1.f - (level[d] - lowest) / width);
        c.split[d] = fraction * fraction;
        total += c.split[d];
      }
      const float underwater = std::clamp((SEA - c.bed) / 5.f, 0.f, 1.f);
      if (evolve && y >= 5) {
        const float drop = std::clamp(c.bed - lowest, 0.f, 4.f);
        const float capacity = c.water * (.001f + .0045f * drop + DELTA_CAP2 * c.water) * (1.f - .93f * underwater);
        // Deceleration deposits the load. Fast water can scour the bed and carry it farther.
        float change = std::clamp(.33f * (c.sediment - capacity), -.032f, .073f);
        if (change < 0) change *= 1.f - DELTA_VEG_HOLD * c.age / 255.f;  // roots hold the banks
        else if (c.water < .5f) change = std::min(c.sediment, change * DELTA_LEVEE);  // overbank silt builds levees
        change = std::clamp(change, 17.f - c.bed, 123.f - c.bed);
        c.bed += change;
        c.sediment -= change;
      }
      for (int d = 0; d < 3; d++) {
        c.split[d] /= total;
        if (!c.split[d]) continue;
        auto &dest = land[idx(x + d - 1, y + 1)];
        dest.water += c.water * (1.f - .22f * underwater) * c.split[d];
        dest.sediment += c.sediment * c.split[d];
      }
    }
}
// Slow forces between floods: old lobes settle and sink, and waves wear back the land that juts into the bay.
inline void reshape() {
  for (int y = 12; y < ROWS; y++)
    for (int x = 0; x < COLS; x++) {
      Cell &c = land[idx(x, y)];
      if (c.bed > SEA - 4.f && c.bed < SEA + DELTA_SINK_TOP) c.bed -= DELTA_SINK;  // low new ground settles; upland and deep bay stay
      if (y >= ROWS - DELTA_SHELF && c.bed > SEA - 10.f) c.bed -= .02f;  // past the shelf edge sediment falls away
      if (c.bed < SEA || c.bed > SEA + 3.f || x == 0 || x == COLS - 1 || y == ROWS - 1) continue;
      int sea = 0, dest = -1;
      const int nb[3] = {idx(x - 1, y), idx(x + 1, y), idx(x, y + 1)};
      for (int j : nb) if (land[j].bed < SEA - .5f) sea++, dest = j;
      if (!sea) continue;
      const float cut = DELTA_WAVE * sea * (1.f - .7f * c.age / 255.f);
      c.bed -= cut;
      land[dest].bed += cut * .8f;
    }
}
// Now and then a jam of sand and driftwood plugs the main channel; the next floods find another way to the sea.
inline void jam() {
  int coast = ROWS - 1;  // the first row where the main stream meets open water
  int x = 31;
  for (int y = 1; y < ROWS; y++) {
    int best = x;
    for (int k = -1; k <= 1; k++) {
      int nx = std::clamp(x + k, 0, COLS - 1);
      if (land[idx(nx, y)].water > land[idx(best, y)].water) best = nx;
    }
    x = best;
    if (land[idx(x, y)].bed < SEA) { coast = y; break; }
  }
  if (coast < 20) return;
  const int y0 = px::irange(14, coast - 4);
  x = 31;
  for (int y = 1; y <= y0; y++) {
    int best = x;
    for (int k = -1; k <= 1; k++) {
      int nx = std::clamp(x + k, 0, COLS - 1);
      if (land[idx(nx, y)].water > land[idx(best, y)].water) best = nx;
    }
    x = best;
  }
  for (int y = y0; y < y0 + 3; y++)
    for (int k = -1; k <= 1; k++) {
      const int nx = std::clamp(x + k, 1, COLS - 2);
      Cell &c = land[idx(nx, y)];
      const float banks = std::max(land[idx(nx - 1, y)].bed, land[idx(nx + 1, y)].bed);
      c.bed = std::max(c.bed, std::min(banks, SEA + 6.f) + 0.8f);
    }
  jams++, rec.jams++, jam_x = x, jam_y = y0;
}
inline void init() {
  // Big buffers wait for the first frame; this only opens the saved state.
  pref = esphome::global_preferences->make_preference<Snapshot>(MAGIC);
  rec_pref = esphome::global_preferences->make_preference<Record>(REC_MAGIC);
  if (!rec_pref.load(&rec) || rec.magic != REC_MAGIC) rec = {}, rec.magic = REC_MAGIC;
  booted = true;
}
inline bool ensure() {
  if (land && snap && queue) return true;
  if (!snap) snap = (Snapshot *) heap_caps_calloc(1, sizeof(Snapshot), MALLOC_CAP_SPIRAM);
  if (!land) land = (Cell *) heap_caps_calloc(COUNT, sizeof(Cell), MALLOC_CAP_SPIRAM);
  if (!queue) queue = (uint16_t *) heap_caps_calloc(COUNT, sizeof(uint16_t), MALLOC_CAP_SPIRAM);
  if (!land || !snap || !queue) return false;
  if (!booted) init();
  const bool restored = pref.load(snap) && snap->magic == MAGIC;
  if (!restored) memset(snap, 0, sizeof(*snap)), snap->magic = MAGIC;
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++) {
      int i = idx(x, y);
      land[i].bed = restored ? snap->elevation[i] / 256.f : seed_bed(x, y);
    }
  route(false);
  for (int i = 0; i < COUNT; i++) {  // older, higher ground starts out grown over
    float z = land[i].bed - SEA;
    land[i].age = dry(i) ? (uint8_t) std::clamp(z * 14.f, 0.f, 255.f) : 0;
  }
  if (!restored) snapshot_banks(snap->banks);
  clock_seen = false;
  for (auto &p : flecks) p.y = ROWS, p.phase = px::irange(0, 15);
  last_save = esphome::millis();
  return true;
}
inline void advect() {
  for (auto &p : flecks) {
    if (++p.phase % 3) continue;
    if (p.y >= ROWS - 1 || land[idx(p.x, p.y)].water < .08f) {
      p.x = 31 + px::irange(-1, 1), p.y = 0, p.silt = px::irange(0, 2) == 0;
    } else {
      auto &c = land[idx(p.x, p.y)];
      const float n = px::frand();
      p.x = std::clamp(p.x + (n < c.split[0] ? -1 : n < c.split[0] + c.split[1] ? 0 : 1), 0, COLS - 1);
      p.y++;
    }
  }
}

// ---- life on the delta: a skiff, a heron, gulls ------------------------------------------------------------
struct Boat { float x, y; int cx, cy, wait; };
inline Boat boat{31, 2, 31, 2, 200};
inline int heron_x = -1, heron_y = -1, heron_wait = 0;
inline float gull_x = -40;
inline int gull_y = 30, gull_wait = 300;
inline void life() {
  // the skiff drifts down the strongest channel, then starts again from the village landing
  if (boat.wait > 0) boat.wait--;
  else {
    float tx = boat.cx * 2.5f + 1.25f, ty = boat.cy * (float) MAP_H / ROWS + 1.3f;
    float dx = tx - boat.x, dy = ty - boat.y, d = sqrtf(dx * dx + dy * dy);
    if (d < 0.4f) {
      if (boat.cy >= ROWS - 2) boat = {31 * 2.5f, 2, 31, 1, 600};
      else {
        int best = boat.cx;
        float most = -1;
        for (int k = -1; k <= 1; k++) {
          int nx = boat.cx + k;
          if (nx < 0 || nx >= COLS) continue;
          float w = land[idx(nx, boat.cy + 1)].water + (land[idx(nx, boat.cy + 1)].bed < SEA ? 2.f : 0.f);
          if (w > most) most = w, best = nx;
        }
        boat.cx = best, boat.cy++;
      }
    } else boat.x += dx / d * 0.12f, boat.y += dy / d * 0.12f;
  }
  // the heron stands in shallow water at a bank, and moves on now and then
  if (--heron_wait <= 0 || (heron_x >= 0 && land[idx(heron_x, heron_y)].water > 1.2f)) {
    heron_wait = px::irange(800, 1600), heron_x = -1;
    for (int tries = 0; tries < 60; tries++) {
      int x = px::irange(4, COLS - 5), y = px::irange(14, ROWS - 4);
      const Cell &c = land[idx(x, y)];
      float z = c.bed - SEA;
      bool shallow = (z < 0 && z > -1.5f) || (z >= 0 && c.water > .05f && c.water < .5f);
      if (shallow && dry(idx(x - 1, y)) + dry(idx(x + 1, y)) + dry(idx(x, y - 1)) >= 1) { heron_x = x, heron_y = y; break; }
    }
  }
  // a few gulls cross the bay every few minutes
  if (gull_wait > 0) gull_wait--;
  else if ((gull_x += 0.35f) > 200) gull_x = -40, gull_y = px::irange(70, 130), gull_wait = px::irange(1200, 2400);
}

// ---- drawing ------------------------------------------------------------------------------------------------
inline float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
inline uint16_t shade(uint16_t c, float k) {  // k < 1 darkens, > 1 brightens
  int r, g, b;
  px::unpack(c, r, g, b);
  return px::rgb(std::min(255, (int) (r * k)), std::min(255, (int) (g * k)), std::min(255, (int) (b * k)));
}
inline int text_r(int xr, int y, const char *s, uint16_t c) {
  int x = xr - px::text_width(s);
  px::text(x, y, s, c);
  return x;
}
inline uint16_t tint(uint16_t c) {
  // warm at either end of the day, cool at night; the scene keeps its brightness
  if (local_hour < 0) return c;
  float t = local_hour + local_minute / 60.f;
  if (t >= 6 && t < 8) return px::mix(c, px::hex(0xf0b070), 0.18f * (1 - fabsf(t - 7)));
  if (t >= 16.5f && t < 18.5f) return px::mix(c, px::hex(0xf09a60), 0.22f * (1 - fabsf(t - 17.5f)));
  if (t >= 19 || t < 5.5f) return px::mix(c, px::hex(0x34507e), 0.3f);
  return c;
}
inline bool night() { return local_hour >= 0 && (local_hour >= 19 || local_hour < 6); }
constexpr float MARSH_TOP = 2.5f;  // below this height grown ground is marsh, above it scrub and then woodland
inline const char *ground_name(uint8_t age, float z) {
  return age < 10 ? "BARE SAND" : age < 60 ? "GRASS" : z < MARSH_TOP ? "MARSH" : age < 160 ? "SCRUB" : "WOODLAND";
}
// colour of one map pixel from interpolated cell values
inline uint16_t ground(float z, float w, float sed, float sh, float age, uint32_t n) {
  uint16_t c;
  const float noise = (n & 15) / 15.f;
  if (z < 0) {
    const float d = -z;
    c = px::mix(px::hex(0x74b5a6), px::hex(0x163f58), clampf(d / 20.f, 0, 1));
    if (sed > 0.002f) c = px::mix(c, px::hex(0x9d9064), clampf(sed * 18.f, 0, 0.5f) * clampf(1 - d / 9.f, 0, 1));  // silt plume
    if (d < 0.7f) c = px::mix(c, px::hex(0xe3ece2), (0.7f - d) * 0.9f);                // surf at the shore
    c = shade(c, 0.94f + 0.1f * sh);
  } else if (w > 0.14f) {
    const float flow = clampf(w / 5.f, 0, 1);
    c = px::mix(px::hex(0x7fae9c), px::hex(0x2c6979), flow);
    if (sed > 0.01f) c = px::mix(c, px::hex(0xa39469), clampf(sed * 6.f, 0, 0.35f));
    if (w < 0.35f) c = px::mix(c, px::hex(0xb4b08a), (0.35f - w) * 2.f);  // shallow edges over sand
  } else {
    if (age < 10) c = px::mix(px::hex(0xd8c58f), px::hex(0xc2b07c), noise * 0.6f);
    else if (age < 60) c = px::mix(px::hex(0xb8bd7c), px::hex(0x93ab68), clampf((age - 10) / 50.f, 0, 1));
    else if (z < MARSH_TOP) c = px::mix(px::hex(0x8aa66a), px::hex(0x6f9460), noise);  // low ground stays marsh
    else if (age < 160) c = px::mix(px::hex(0x86a462), px::hex(0x5f8a52), clampf((age - 60) / 100.f, 0, 1));
    else c = px::hex(0x4d7a4a);
    if (z < 1.2f) c = px::mix(c, px::hex(0xa99c74), (1.2f - z) * 0.45f);  // damp ground near the water
    c = px::mix(c, shade(c, 0.85f), noise * 0.3f);
    c = shade(c, 0.78f + 0.42f * sh);
  }
  return c;
}
inline float *zbuf = nullptr;  // per cell: height, water, sediment, light
inline void render_map(bool change) {
  if (!zbuf) zbuf = (float *) heap_caps_calloc(COUNT * 4, sizeof(float), MALLOC_CAP_SPIRAM);
  if (!zbuf) return;
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++) {
      const int i = idx(x, y);
      const Cell &c = land[i];
      float *o = zbuf + i * 4;
      o[0] = c.bed - SEA, o[1] = c.water, o[2] = c.sediment;
      // light from the upper left
      const float nw = land[idx(std::max(0, x - 1), std::max(0, y - 1))].bed;
      const float se = land[idx(std::min(COLS - 1, x + 1), std::min(ROWS - 1, y + 1))].bed;
      o[3] = clampf(0.5f + (nw - se) * -0.18f + 0.5f, 0, 1.4f) - 0.2f;
    }
  for (int py = 0; py < MAP_H; py++) {
    const float gy = (py + 0.5f) * ROWS / MAP_H - 0.5f;
    const int y0 = std::clamp((int) floorf(gy), 0, ROWS - 1), y1 = std::min(y0 + 1, ROWS - 1);
    const float fy = clampf(gy - y0, 0, 1);
    uint16_t *row = px::buf + py * 160;
    for (int pxx = 0; pxx < 160; pxx++) {
      const float gx = (pxx + 0.5f) * COLS / 160.f - 0.5f;
      const int x0 = std::clamp((int) floorf(gx), 0, COLS - 1), x1 = std::min(x0 + 1, COLS - 1);
      const float fx = clampf(gx - x0, 0, 1);
      const float *a = zbuf + idx(x0, y0) * 4, *b = zbuf + idx(x1, y0) * 4, *c = zbuf + idx(x0, y1) * 4, *d = zbuf + idx(x1, y1) * 4;
      float v[4];
      for (int k = 0; k < 4; k++) v[k] = (a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy;
      const int ci = idx(std::clamp((int) lroundf(gx), 0, COLS - 1), std::clamp((int) lroundf(gy), 0, ROWS - 1));
      uint16_t col = ground(v[0], v[1], v[2], v[3], land[ci].age, hash(pxx, py));
      if (change) {
        const bool was = snap->banks[ci / 8] & (1u << (ci % 8)), is = dry(ci);
        col = px::mix(col, px::hex(0x52605a), 0.6f);
        if (is && !was) col = C_GAIN;
        else if (!is && was) col = C_LOSS;
      }
      row[pxx] = col;
    }
  }
  if (change) return;
  // trees on old ground, each with a shadow to the lower right
  for (int y = 1; y < ROWS - 1; y++)
    for (int x = 0; x < COLS; x++) {
      const Cell &c = land[idx(x, y)];
      if (c.age < 110 || !dry(idx(x, y)) || c.bed - SEA < MARSH_TOP) continue;
      uint32_t h = hash(x * 7, y * 13);
      if ((h & 3) == 0 && c.age < 200) continue;
      int tx = (x * 160 + 80) / COLS + (int) (h % 3) - 1, ty = (y * MAP_H + 70) / ROWS + (int) ((h >> 4) % 3) - 1;
      uint16_t leaf = (h >> 8) & 1 ? px::hex(0x3f6e45) : px::hex(0x4f8250);
      px::put(tx + 1, ty + 1, shade(px::get(tx + 1, ty + 1), 0.7f)), px::put(tx + 2, ty + 1, shade(px::get(tx + 2, ty + 1), 0.75f));
      px::put(tx, ty - 1, leaf), px::put(tx - 1, ty, leaf), px::put(tx, ty, shade(leaf, 0.85f)), px::put(tx + 1, ty, leaf);
      px::put(tx, ty - 2, shade(leaf, 1.25f));
    }
}
inline void draw_life() {
  // stilt huts on the old ground upstream, lit in the evening
  static const int huts[][2] = {{10, 5}, {14, 3}, {50, 4}};
  for (auto &h : huts) {
    if (!dry(idx(h[0], h[1]))) continue;
    int x = (h[0] * 160) / COLS, y = (h[1] * MAP_H) / ROWS;
    px::rect(x, y, 6, 4, px::hex(0x8a6848));
    for (int j = 0; j < 3; j++) px::hline(x - 1 + j, y - 1 - j, 8 - 2 * j, px::hex(0x6b4a34));
    px::put(x + 1, y + 4, px::hex(0x4a3828)), px::put(x + 4, y + 4, px::hex(0x4a3828));
    px::rect(x + 2, y + 1, 2, 2, night() ? px::hex(0xffd88a) : px::hex(0x3a2c22));
    px::put(x + 7, y + 3, shade(px::get(x + 7, y + 3), 0.7f)), px::put(x + 7, y + 2, shade(px::get(x + 7, y + 2), 0.7f));
  }
  for (const auto &p : flecks)
    if (p.y < ROWS && land[idx(p.x, p.y)].bed > SEA - 3) px::put((p.x * 160 + 80) / COLS, (p.y * MAP_H + 72) / ROWS, px::hex(p.silt ? 0xe3c994 : 0xcfe6dc));
  if (heron_x >= 0) {
    int x = (heron_x * 160 + 80) / COLS, y = (heron_y * MAP_H + 72) / ROWS;
    px::vline(x, y - 1, 2, px::hex(0x4a4a44));
    px::rect(x - 1, y - 4, 3, 3, px::hex(0xb8bec0)), px::put(x + 1, y - 5, px::hex(0xb8bec0));
    px::put(x + 1, y - 6, px::hex(0xdfe4e4)), px::put(x + 2, y - 6, px::hex(0xe0b84a));
    px::put(x - 1, y - 3, px::hex(0x6e7a80));
    px::hline(x - 1, y + 1, 3, shade(px::get(x, y + 1), 0.8f));  // reflection ripple
  }
  {
    int x = (int) boat.x, y = (int) boat.y;
    px::hline(x - 2, y + 1, 5, shade(px::get(x, y + 1), 0.75f));
    px::hline(x - 2, y, 5, px::hex(0x7a5236)), px::hline(x - 1, y + 1, 3, px::hex(0x5a3a26));
    px::put(x, y - 1, px::hex(0xd9d2c0)), px::put(x, y - 2, px::hex(0x3a2c22));
  }
  if (gull_wait <= 0 && gull_x > -10) {
    for (int g = 0; g < 4; g++) {
      int x = (int) gull_x - g * 6 + (g & 1) * 2, y = gull_y + (g ? (g & 1 ? -3 : 3) * ((g + 1) / 2) : 0);
      bool up = ((int) (gull_x / 4) + g) % 3 == 0;
      uint16_t w = px::hex(0xf2f4f0);
      px::put(x, y, w), px::put(x - 1, y - (up ? 1 : 0), w), px::put(x + 1, y - (up ? 1 : 0), w);
      px::put(x + 3, y + 5, shade(px::get(x + 3, y + 5), 0.82f));  // shadow on the water
    }
  }
}
inline void footer(const char *left, const char *right) {
  px::rect(0, MAP_H, 160, 160 - MAP_H, C_BAR);
  px::text(3, MAP_H + 3, left, C_INK);
  text_r(157, MAP_H + 3, right, C_DIM);
  for (int i = 0; i < NV; i++) px::rect(80 - NV * 3 + i * 6 + 1, MAP_H + 5, 2, 2, i == view ? C_INK : C_FAINT);
}
inline const char *flow_name() { return discharge > 30 ? "FLOOD" : discharge > 16 ? "HIGH WATER" : "LOW WATER"; }
inline void tint_map() {
  for (int i = 0; i < 160 * MAP_H; i++) px::buf[i] = tint(px::buf[i]);
}
inline void card_box(int y0, int h) {
  px::rect(0, y0, 160, h, C_PANEL);
  px::hline(0, y0 == 0 ? y0 + h - 1 : y0, 160, C_SEL);
}
// the dry ground joined to a cell: its size, its oldest growth, its top, and whether it reaches the head
inline int island(int x0, int y0, int &oldest, float &top, bool &mainland) {
  static uint8_t seen[(COUNT + 7) / 8];
  memset(seen, 0, sizeof seen);
  int head = 0, tail = 0, start = idx(x0, y0);
  oldest = 0, top = -99, mainland = false;
  queue[tail++] = start, seen[start / 8] |= 1 << (start % 8);
  while (head < tail) {
    int i = queue[head++], x = i % COLS, y = i / COLS;
    oldest = std::max<int>(oldest, land[i].age), top = std::max(top, land[i].bed - SEA);
    if (y < 3) mainland = true;
    const int nb[4] = {x > 0 ? i - 1 : -1, x < COLS - 1 ? i + 1 : -1, y > 0 ? i - COLS : -1, y < ROWS - 1 ? i + COLS : -1};
    for (int j : nb)
      if (j >= 0 && !(seen[j / 8] & (1 << (j % 8))) && dry(j)) seen[j / 8] |= 1 << (j % 8), queue[tail++] = j;
  }
  return tail;
}
inline void map_card() {
  if (sel_x < 0) return;
  const int i = idx(sel_x, sel_y);
  const Cell &c = land[i];
  const int my = (sel_y * MAP_H) / ROWS, Y = my > 74 ? 0 : 104;
  char b[32];
  card_box(Y, 44);
  const float z = c.bed - SEA;
  if (z < 0) {
    px::text(4, Y + 5, z > -3 ? "SHALLOWS" : "BAY", C_INK);
    snprintf(b, sizeof b, "DEPTH %.1f M", std::max(0.1f, -z / 10.f));
    px::text(4, Y + 16, b, C_DIM);
    px::text(4, Y + 26, c.sediment > 0.004f ? "SILT FROM THE RIVER" : "CLEAR WATER", C_DIM);
  } else if (!dry(i)) {
    px::text(4, Y + 5, "CHANNEL", C_INK);
    snprintf(b, sizeof b, "CARRIES %d%% OF THE RIVER", (int) lroundf(std::min(100.f, c.water / discharge * 100)));
    px::text(4, Y + 16, b, C_DIM);
    snprintf(b, sizeof b, "BED %.1f M ABOVE THE SEA", z / 10.f);
    px::text(4, Y + 26, b, C_DIM);
  } else {
    int oldest;
    float top;
    bool mainland;
    int n = island(sel_x, sel_y, oldest, top, mainland);
    px::text(4, Y + 5, mainland ? "MAINLAND" : "ISLAND", C_INK);
    snprintf(b, sizeof b, "%d HA", n);
    text_r(156, Y + 5, b, C_INK);
    snprintf(b, sizeof b, "HERE %s", ground_name(c.age, z));
    px::text(4, Y + 16, b, C_DIM);
    snprintf(b, sizeof b, "HIGHEST %.1f M", top / 10.f);
    px::text(4, Y + 26, b, C_DIM);
  }
  px::text(4, Y + 35, "MODEL UNITS, 100 M CELLS", C_FAINT);
  const int sx = (sel_x * 160 + 80) / COLS;
  px::rect(sx - 2, my - 1, 5, 1, C_SEL), px::rect(sx - 2, my + 3, 5, 1, C_SEL);
  px::rect(sx - 2, my - 1, 1, 5, C_SEL), px::rect(sx + 2, my - 1, 1, 5, C_SEL);
}
inline void view_map() {
  render_map(false);
  draw_life();
  tint_map();
  map_card();
  char b[16];
  snprintf(b, sizeof b, "DAY %d", rec.first_day && snap->day ? snap->day - rec.first_day + 1 : 1);
  footer(flow_name(), b);
}
inline void view_change() {
  render_map(true);
  int gain = 0, loss = 0;
  for (int i = 0; i < COUNT; i++) {
    const bool was = snap->banks[i / 8] & (1u << (i % 8)), is = dry(i);
    gain += is && !was, loss += !is && was;
  }
  px::rect(0, 0, 160, 11, C_BAR);
  px::text(3, 2, snap->previous_day ? "SINCE YESTERDAY" : "SINCE THE FIRST BANKS", C_INK);
  char b[24];
  snprintf(b, sizeof b, "+%d HA", gain);
  px::rect(0, 125, 160, 23, C_BAR);
  px::rect(4, 129, 5, 5, C_GAIN);
  px::text(12, 128, "LAND BUILT", C_DIM);
  text_r(156, 128, b, C_GAIN);
  snprintf(b, sizeof b, "-%d HA", loss);
  px::rect(4, 139, 5, 5, C_LOSS);
  px::text(12, 138, "LAND WASHED AWAY", C_DIM);
  text_r(156, 138, b, C_LOSS);
  footer("CHANGE", "");
}
// ---- the cross-section -------------------------------------------------------------------------------------
constexpr int SY0 = 40, SBASE = 112;  // section drawing band; sea level sits at SBASE - 24
inline int sec_y(float z) { return (int) lroundf(SBASE - 24 - z * 2.2f); }
inline void view_section() {
  // strip of the map around the chosen row
  render_map(false);
  draw_life();
  const int r0 = std::clamp(sec_row - 6, 0, ROWS - 13), top = (r0 * MAP_H) / ROWS;
  if (top >= 11)
    for (int y = 0; y < 34; y++) memcpy(px::buf + (11 + y) * 160, px::buf + (top + y) * 160, 320);
  else
    for (int y = 33; y >= 0; y--) memmove(px::buf + (11 + y) * 160, px::buf + (top + y) * 160, 320);
  const int line_y = 11 + (sec_row * MAP_H) / ROWS - top + 1;
  px::rect(0, 0, 160, 11, C_BAR);
  px::text(3, 2, "SECTION", C_INK);
  char b[24];
  snprintf(b, sizeof b, "%.1f KM DOWNSTREAM", sec_row / 10.f);
  text_r(157, 2, b, C_DIM);
  px::rect(0, 45, 160, MAP_H - 45, px::hex(0x0e1c22));
  for (int x = 0; x < 160; x += 2) px::put(x, line_y, C_SEL);
  // sky and the section itself
  for (int y = 46; y < SBASE + 30; y++) px::hline(0, y, 160, px::mix(px::hex(0x9cc4d8), px::hex(0xd8e6e4), (y - 46) / 70.f));
  const int sea_y = sec_y(0);
  for (int x = 0; x < 160; x++) {
    const float gx = (x + 0.5f) * COLS / 160.f - 0.5f;
    const int c0 = std::clamp((int) floorf(gx), 0, COLS - 1), c1 = std::min(c0 + 1, COLS - 1);
    const float f = clampf(gx - c0, 0, 1);
    const Cell &a = land[idx(c0, sec_row)], &bb = land[idx(c1, sec_row)];
    const float z = (a.bed * (1 - f) + bb.bed * f) - SEA, w = a.water * (1 - f) + bb.water * f;
    const int by = std::clamp(sec_y(z), 46, MAP_H - 1);
    float surface = z < 0 ? 0 : (w > 0.14f ? z + std::min(2.5f, w * 0.6f) : z);
    const int sy = std::clamp(sec_y(surface), 46, MAP_H - 1);
    for (int y = sy; y < by; y++)
      px::put(x, y, px::mix(px::hex(0x5e9eb0), px::hex(0x1f5a70), clampf((y - sy) / 24.f, 0, 1)));
    if (sy < by) px::put(x, sy, px::hex(0xcfe6e8));
    for (int y = by; y < MAP_H; y++) {  // strata: bands of sand, silt and clay below the bed
      const float level = z - (y - by) / 2.2f;  // layers lie flat; channels cut through them
      const int band = (int) floorf((level + 60) / 3.f);
      static const uint32_t layers[] = {0xc9b282, 0xa89068, 0x8c7a5c, 0xb59c70, 0x7a6a52, 0x9a8462};
      uint16_t col = px::hex(layers[band % 6]);
      col = shade(col, 0.95f + ((hash(x / 3, band) & 7) / 60.f) - (y - by) * 0.006f);
      px::put(x, y, col);
    }
    px::put(x, by, z >= 0 && w <= 0.14f ? shade(ground(z, w, 0, 0.8f, land[idx(c0, sec_row)].age, 0), 1.0f) : px::hex(0x6a5a44));
    const Cell &cc = land[idx(std::clamp((int) lroundf(gx), 0, COLS - 1), sec_row)];
    if (z >= 0 && w <= 0.14f && cc.age >= 10) {  // grass, scrub and trees on top
      uint32_t h = hash(x, 91);
      int tall = cc.age < 60 ? 1 + (h & 1) : cc.age < 160 ? 2 + (h & 3) : ((x % 7) == 3 ? 9 : 0);
      if (cc.age >= 160 && tall) {
        px::vline(x, by - 5, 5, px::hex(0x5a4430));
        px::disc(x, by - 7, 3, px::hex(0x4a7a48)), px::put(x - 1, by - 9, px::hex(0x6a9a5c));
      } else px::vline(x, by - tall, tall, cc.age < 60 ? px::hex(0x9ab06a) : px::hex(0x6a9454));
    }
  }
  for (int x = 0; x < 160; x += 4) px::put(x, sea_y, px::hex(0x2a4a5a));
  px::text(3, sea_y - 9, "SEA LEVEL", px::hex(0x2a4a5a));
  if (sec_col >= 0) {
    const Cell &c = land[idx(sec_col, sec_row)];
    int x = (sec_col * 160 + 80) / COLS;
    for (int y = 46; y < MAP_H; y += 2) px::put(x, y, C_SEL);
    const float z = c.bed - SEA;
    snprintf(b, sizeof b, z < 0 ? "BED %.1f M BELOW SEA" : "GROUND %.1f M ABOVE SEA", fabsf(z) / 10.f);
    px::rect(0, 46, 160, 11, C_BAR);
    px::text(3, 48, b, C_INK);
  }
  footer("SECTION", "");
}
// ---- the record ---------------------------------------------------------------------------------------------
inline void chart(int x0, int y0, int w, int h, const uint8_t *v, int n, int cap, uint16_t col, int mark) {
  px::rect(x0, y0, w, h, px::hex(0x10201f));
  px::hline(x0, y0 + h, w, C_FAINT);
  if (mark >= 0) for (int x = x0; x < x0 + w; x += 3) px::put(x, y0 + h - mark * h / 255, C_FAINT);
  for (int k = 0; k < n; k++) {  // newest on the right
    int x = x0 + w - n + k;
    int y = y0 + h - v[cap - n + k] * h / 255;
    px::vline(x, y, y0 + h - y, px::mix(col, px::hex(0x10201f), 0.55f));
    px::put(x, y, col);
  }
}
inline void view_record() {
  px::fill(px::hex(0x0e1c1e));
  px::rect(0, 0, 160, 11, C_BAR);
  px::text(3, 2, "RECORD", C_INK);
  char b[32];
  snprintf(b, sizeof b, "DAY %d", rec.first_day && snap->day ? snap->day - rec.first_day + 1 : 1);
  text_r(157, 2, b, C_DIM);
  px::text(3, 15, "RIVER FLOW, LAST 6 MIN", C_DIM);
  chart(3, 24, 154, 22, flow_hist, flow_n, HIST, px::hex(0x7fbcd0), (int) (30 * 255 / 50));
  px::text(3, 51, "LAND, LAST 3 HOURS", C_DIM);
  chart(3, 60, 154, 22, land_hist, land_n, HIST, px::hex(0xc8b57a), -1);
  px::text(3, 87, "LAND EACH DAY", C_DIM);
  int hi = 1;
  for (int d = 0; d < DAYS; d++) hi = std::max<int>(hi, rec.land[d]);
  px::rect(3, 96, 154, 22, px::hex(0x10201f));
  for (int d = 0; d < DAYS; d++)
    if (rec.land[d]) {
      int h = std::max(1, rec.land[d] * 22 / hi);
      px::rect(4 + d * 5, 118 - h, 4, h, d == DAYS - 1 ? px::hex(0xe8d49a) : px::hex(0x8f8058));
    }
  snprintf(b, sizeof b, "LAND %d HA", land_cells);
  px::text(3, 124, b, C_INK);
  text_r(157, 124, flow_name(), discharge > 30 ? C_SEL : C_DIM);
  snprintf(b, sizeof b, "FLOODS %u", (unsigned) rec.floods);
  px::text(3, 135, b, C_DIM);
  snprintf(b, sizeof b, "CHANNEL JAMS %u", (unsigned) rec.jams);
  text_r(157, 135, b, C_DIM);
  footer("MODEL", "");
}

// ---- touch and frame ----------------------------------------------------------------------------------------
inline void touch(px::Event e) {
  if (e == px::NONE || e == px::HOLD) return;
  int x = px::event_x, y = px::event_y;
  if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    view = (view + (e == px::SWIPE_LEFT ? 1 : NV - 1)) % NV;
    sel_x = sel_y = sec_col = -1;
    return;
  }
  if (view == V_SECTION && (e == px::SWIPE_UP || e == px::SWIPE_DOWN)) {
    sec_row = std::clamp(sec_row + (e == px::SWIPE_UP ? 4 : -4), 4, ROWS - 3);
    return;
  }
  if (e != px::TAP) return;
  if (view == V_MAP) {
    if (sel_x >= 0) { sel_x = sel_y = -1; return; }
    if (y < MAP_H) sel_x = std::clamp(x * COLS / 160, 0, COLS - 1), sel_y = std::clamp(y * ROWS / MAP_H, 0, ROWS - 1);
  } else if (view == V_SECTION) {
    if (y >= 11 && y < 45) sec_row = std::clamp(sec_row - 6 + (y - 11) * ROWS / MAP_H, 4, ROWS - 3), sec_col = -1;
    else if (y >= 46 && y < MAP_H) {
      int c = std::clamp(x * COLS / 160, 0, COLS - 1);
      sec_col = c == sec_col ? -1 : c;
    }
  }
}
inline void frame() {
  if (!ensure()) return;
  touch(px::poll());
  snap->ticks++;
  const bool evolve = snap->ticks % 4 == 0;
  route(evolve);
  if (evolve) reshape();
  advect();
  life();
  // ground dries and grows over, three minutes at a time; water strips it bare
  if (snap->ticks % AGE_TICKS == 0) {
    land_cells = 0;
    for (int i = 0; i < COUNT; i++) {
      Cell &c = land[i];
      if (!dry(i) || c.water > .3f) c.age = 0;
      else if (c.age < 255) c.age++;
      land_cells += dry(i);
    }
  }
  if (snap->ticks % 20 == 0) {  // 3 s: flow
    memmove(flow_hist, flow_hist + 1, HIST - 1);
    flow_hist[HIST - 1] = (uint8_t) std::clamp(discharge * 255 / 50, 0.f, 255.f);
    flow_n = std::min(flow_n + 1, HIST);
  }
  if (snap->ticks % 600 == 0) {  // 90 s: land
    memmove(land_hist, land_hist + 1, HIST - 1);
    land_hist[HIST - 1] = (uint8_t) std::clamp(land_cells * 2 * 255 / COUNT, 0, 255);  // half the plain fills the chart
    land_n = std::min(land_n + 1, HIST);
    if (rec.last_day) rec.land[DAYS - 1] = land_cells;
  }
  const bool flood_now = discharge > 30;
  if (flood_now && !flooding) rec.floods++;
  flooding = flood_now;
  // draw every other frame: the river runs on, the picture moves calmly
  if (snap->ticks % 2 == 0) {
    switch (view) {
      case V_MAP: view_map(); break;
      case V_CHANGE: view_change(); break;
      case V_SECTION: view_section(); break;
      default: view_record(); break;
    }
    px::present();
  }
  uint32_t now = esphome::millis();
  if (now - last_save >= 300000) {
    for (int i = 0; i < COUNT; i++) snap->elevation[i] = uint16_t(std::clamp(land[i].bed * 256.f + .5f, 0.f, 65535.f));
    if (clock_seen) snapshot_banks(snap->dated_banks);
    pref.save(snap);
    rec_pref.save(&rec);
    last_save = now;
  }
}
}  // namespace delta
