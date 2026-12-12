// Digital Evolution: self-replicating programs evolving on the ESP32 itself (no companion).
// The world and its virtual CPU are in evolution_core.h; this file draws it and handles touch.
//
// Main view: the world as a coloured map (one square per organism), live numbers, and a strip of the
// species over time along the bottom.  Four colourings: LINEAGE (related genotypes in similar hues),
// TASKS (the hardest logic task each organism does), LENGTH (genome length) and PARASITES.
// Touch: tap an organism for its card (genome listing, parent, age, offspring); swipe left / right for
// the next / previous colouring; swipe up for the full species-over-time page, down to come back;
// hold for the settings page (mutation rate, world size, speed, ancestor, new world).
// Settings are kept across restarts, and so is the dominant genome: after a restart the world grows
// again from it, so the lineage carries on.
//
// On the ESP32 the simulation runs in its own task on core 0, so the display (core 1) stays smooth.
#pragma once
#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "esphome/core/preferences.h"
#include "esp_random.h"

inline void *evo_calloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  if (p) memset(p, 0, n);
  return p;
}
// Small arrays read all the time (genotype colours, hash buckets) go in internal RAM when there is room.
inline void *evo_calloc_fast(size_t n) {
#ifdef ESP_PLATFORM
  void *p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (p) {
    memset(p, 0, n);
    return p;
  }
#endif
  return evo_calloc(n);
}
#define EVO_ALLOC(n) evo_calloc(n)
#define EVO_ALLOC_FAST(n) evo_calloc_fast(n)
#include "evolution_core.h"

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esphome/core/log.h"
#endif

namespace evolution {
using namespace px;

// ---- layout -------------------------------------------------------------------------------------------
static const int MAP_Y = 34, MAP_H = 360, STAT_Y = 397, RIB_Y = 444, RIB_H = 36;
static const int SIZES[3][3] = {{60, 45, 8}, {80, 60, 6}, {120, 90, 4}};  // w, h, pixels per cell
static const char *const SIZE_NAMES[3] = {"SMALL", "NORMAL", "LARGE"};
static const char *const MUT_NAMES[3] = {"LOW", "NORMAL", "HIGH"};
static const char *const MUT_PCT[3] = {"0.25%", "0.75%", "2%"};
static const char *const SPEED_NAMES[3] = {"SLOW", "NORMAL", "FULL"};
static const int SPEED_UPS[3] = {4, 20, 0};  // updates a second, 0 = as fast as it goes
static const char *const ANC_NAMES[2] = {"SHORT 19", "LONG 50"};
enum View { LINEAGE, TASKS, LENGTH, PARASITES, NVIEW };
static const char *const VIEW_NAMES[NVIEW] = {"LINEAGE", "TASKS", "LENGTH", "PARASITES"};
enum Page { MAIN, CARD, HISTORY, MENU };

// ---- colours ---------------------------------------------------------------------------------------------
inline uint16_t hue_col[256], hue_dark[256];
inline uint16_t len_col[evo::MAXLEN + 1];
static const uint32_t TASK_HEX[evo::NTASK] = {0x4c6ef5, 0x15aabf, 0x40c057, 0x94d82d, 0xfcc419,
                                              0xff922b, 0xf03e3e, 0xe64980, 0xcc5de8};
inline uint16_t task_col[evo::NTASK];
inline uint16_t C_BG, C_EMPTY, C_TEXT, C_DIM, C_LABEL, C_PANEL, C_NOTASK, C_HOST, C_PARA;

inline uint16_t hsv(float h, float s, float v) {
  h = fmodf(h, 1.0f) * 6.0f;
  int i = (int) h;
  float f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
  float r, g, b;
  switch (i % 6) {
    case 0: r = v, g = t, b = p; break;
    case 1: r = q, g = v, b = p; break;
    case 2: r = p, g = v, b = t; break;
    case 3: r = p, g = q, b = v; break;
    case 4: r = t, g = p, b = v; break;
    default: r = v, g = p, b = q; break;
  }
  return rgb((uint8_t) (r * 255), (uint8_t) (g * 255), (uint8_t) (b * 255));
}
inline void build_colours() {
  for (int i = 0; i < 256; i++) {
    float h = i / 256.0f;
    // a little less saturated in the blues, which read darker on the panel
    float v = 0.95f - 0.12f * expf(-powf((h - 0.66f) / 0.08f, 2));
    hue_col[i] = hsv(h, 0.72f, v);
    hue_dark[i] = hsv(h, 0.85f, v * 0.45f);
  }
  for (int l = 0; l <= evo::MAXLEN; l++) {
    float t = std::min(1.0f, std::max(0.0f, (logf((float) std::max(l, 8)) - logf(8)) / (logf(120) - logf(8))));
    uint16_t a = hex(0xffe066), b = hex(0xf76707), c = hex(0x7048e8), d = hex(0x1c3d8f);
    len_col[l] = t < 0.33f ? mix(a, b, t / 0.33f) : t < 0.66f ? mix(b, c, (t - 0.33f) / 0.33f)
                                                    : mix(c, d, (t - 0.66f) / 0.34f);
  }
  for (int k = 0; k < evo::NTASK; k++) task_col[k] = hex(TASK_HEX[k]);
  C_BG = hex(0x0b0e14), C_EMPTY = hex(0x10141c), C_TEXT = hex(0xeef1f5), C_DIM = hex(0x7d8696);
  C_LABEL = hex(0x8a93a3), C_PANEL = hex(0x161b25), C_NOTASK = hex(0x2c323e);
  C_HOST = hex(0x3d6475), C_PARA = hex(0xff6b3d);
}
inline uint16_t event_col(int kind) {
  static const uint32_t K[5] = {0xdfe4ea, 0xff8f5a, 0x69db7c, 0xff6b6b, 0x66d9e8};
  return hex(K[kind % 5]);
}

// ---- settings and the saved lineage ------------------------------------------------------------------------
struct Settings {
  uint32_t magic;
  uint8_t mut, size, speed, view, anc, pad[3];
};
struct Lineage {
  uint32_t magic, update;
  uint8_t len, pad[3];
  uint8_t g[evo::MAXLEN];
};
static const uint32_t MAGIC = 0xE70C0001u, LMAGIC = 0xE70C1001u;
inline esphome::ESPPreferenceObject pref, lpref;
inline int mut = 1, wsize = 1, speed = 2, view = LINEAGE, anc = 1;
inline bool lineage_saved = false;
inline char saved_name[8] = "";

inline void save_settings() {
  Settings s{};
  s.magic = MAGIC, s.mut = mut, s.size = wsize, s.speed = speed, s.view = view, s.anc = anc;
  pref.save(&s);
}
inline void load_settings() {
  Settings s{};
  if (!pref.load(&s) || s.magic != MAGIC) return;
  mut = s.mut % 3, wsize = s.size % 3, speed = s.speed % 3, view = s.view % NVIEW, anc = s.anc % 2;
}

// ---- simulation driver -----------------------------------------------------------------------------------
// Requests from the UI, carried out by the simulation between updates.
enum Req { R_NONE, R_ANCESTOR, R_RESIZE, R_LINEAGE };
inline volatile int req = R_NONE;
inline volatile int req_mut = -1;
inline uint8_t lineage_g[evo::MAXLEN];
inline int lineage_len = 0;
inline uint32_t lineage_update = 0;
inline volatile uint32_t ips = 0;  // instructions a second
inline uint32_t last_stats_ms = 0, ips_ms = 0, last_save_ms = 0;
inline uint64_t ips_exec = 0;

// The genome of the most common genotype (from one of its organisms), or 0.
inline int dominant_genome(uint8_t *out) {
  uint16_t top = evo::W.st.top;
  if (top == evo::NIL) return 0;
  for (int i = 0; i < evo::W.n; i++) {
    const evo::Cpu &c = evo::W.cpu[i];
    if (c.len && c.gid == top) {
      memcpy(out, evo::mem_of(i), c.len);
      return c.len;
    }
  }
  return 0;
}
inline void new_world(const uint8_t *g, int len, uint32_t start_update) {
  evo::reset(SIZES[wsize][0], SIZES[wsize][1], g, len, start_update);
  evo::compute_stats();
}
inline void service() {
  if (req_mut >= 0) evo::set_mutation(req_mut), req_mut = -1;
  int r = req;
  if (r == R_NONE) return;
  req = R_NONE;
  uint8_t g[evo::MAXLEN];
  if (r == R_ANCESTOR) {
    int n = evo::ancestor(anc, g);
    new_world(g, n, 0);
    evo::add_event("NEW WORLD", 0);
  } else if (r == R_RESIZE) {
    int n = dominant_genome(g);
    uint32_t u = evo::W.update;
    if (!n) n = evo::ancestor(anc, g), u = 0;
    new_world(g, n, u);
    evo::add_event("NEW SIZE", 0);
  } else if (r == R_LINEAGE) {
    new_world(lineage_g, lineage_len, lineage_update);
    evo::add_event("RESUMED", 0);
  }
}
// One update plus the bookkeeping that goes with it.
inline void one_update() {
  if (!evo::step()) {
    uint8_t g[evo::MAXLEN];
    int n = evo::ancestor(anc, g);
    uint32_t u = evo::W.update;
    new_world(g, n, u);
    evo::add_event("EXTINCTION", 3);
  }
  uint32_t now = esphome::millis();
  if (now - last_stats_ms >= 500) {
    last_stats_ms = now;
    evo::compute_stats();
  }
}
inline void save_lineage() {
  Lineage L{};
  int n = dominant_genome(L.g);
  if (n < evo::MINLEN || evo::W.st.pop < 100) return;
  L.magic = LMAGIC, L.update = evo::W.update, L.len = (uint8_t) n;
  lpref.save(&L);
  lineage_saved = true;
  evo::gt_name(saved_name, n, evo::W.gt[evo::W.st.top].name);
}

#ifdef ESP_PLATFORM
inline void sim_task(void *) {
  uint32_t next_due = esphome::micros();
  for (;;) {
    service();
    uint32_t t0 = esphome::micros();
    int ups = SPEED_UPS[speed];
    while (esphome::micros() - t0 < 200000) {
      if (ups) {
        if ((int32_t) (esphome::micros() - next_due) < 0) break;
        next_due += 1000000u / ups;
        if ((int32_t) (esphome::micros() - next_due) > 1000000) next_due = esphome::micros();
      }
      one_update();
    }
    // Higher-priority tasks on core 0 (Wi-Fi, network) preempt this one anyway; the short pause lets
    // the idle task run now and then. The idle watchdog isn't enabled in this build.
    vTaskDelay(ups ? pdMS_TO_TICKS(10) : 1);
  }
}
#endif

// ---- UI state -----------------------------------------------------------------------------------------------
inline Page page = MAIN;
inline uint32_t page_ms = 0;
inline bool resize_pending = false;
// card: a snapshot of one organism
struct Card {
  evo::Cpu c;
  evo::Cold o;
  uint8_t g[evo::MAXLEN];
  int cell;
  uint16_t gid;
  evo::Genotype G;
};
inline Card card;
inline uint32_t shown_events = 0;

// ---- drawing helpers ---------------------------------------------------------------------------------------
// Text with a dim label followed by a bright value; returns the x after it.
inline int kv(int x, int y, const char *label, const char *value, uint16_t vc = 0, int scale = 2) {
  if (label && *label) {
    text(x, y, label, C_LABEL, scale);
    x += text_width(label, scale) + 6 * scale;
  }
  text(x, y, value, vc ? vc : C_TEXT, scale);
  return x + text_width(value, scale) + 12 * scale;
}
inline void fmt_int(char *out, size_t n, uint32_t v) {
  if (v >= 10000000) snprintf(out, n, "%uM", (unsigned) (v / 1000000));
  else snprintf(out, n, "%u", (unsigned) v);
}
inline uint16_t cell_colour(const evo::Cpu &c, uint8_t gv) {
  switch (view) {
    case TASKS: {
      int t = evo::best_task(c.tasks_prev);
      return t < 0 ? C_NOTASK : task_col[t];
    }
    case LENGTH: return len_col[c.len];
    case PARASITES: return (gv & 0x80) ? C_PARA : C_HOST;
    default: return hue_col[(gv & 0x7F) << 1];
  }
}

// The map is drawn incrementally: only squares whose colour changed are painted, and only the panel
// rows they touch are sent (present_main), so the display core reads and writes as little PSRAM as
// possible and leaves the memory bus to the simulation.
inline uint16_t *cell_key = nullptr;  // what each square shows; the lowest bit is the parasite dot
inline bool map_dirty[evo::MAXH];
inline bool map_full = true;  // repaint every square (after a page, view or size change)
inline bool map_full_ribbon = true;
inline int drawn_w = 0;
inline void draw_map() {
  const int cs = SIZES[wsize][2], w = evo::W.w, h = evo::W.h;
  if (w != SIZES[wsize][0]) {  // a resize is on its way
    rect(0, MAP_Y, 480, MAP_H, C_EMPTY);
    for (int y = 0; y < evo::MAXH; y++) map_dirty[y] = y * cs < MAP_H;
    map_full = true;
    return;
  }
  if (w != drawn_w) drawn_w = w, map_full = true;
  const int dot = 2, d0 = (cs - dot) / 2;
  const uint16_t empty_key = C_EMPTY & ~1;
  for (int y = 0; y < h; y++) {
    bool changed = false;
    for (int x = 0; x < w; x++) {
      const int i = y * w + x;
      const evo::Cpu &c = evo::W.cpu[i];
      uint16_t col = C_EMPTY, key = empty_key;
      bool para = false;
      if (c.len) {
        uint8_t gv = evo::W.gview[c.gid];
        col = cell_colour(c, gv);
        para = view != PARASITES && (gv & 0x80);
        key = (uint16_t) ((col & ~1) | (para ? 1 : 0));
      }
      if (!map_full && cell_key[i] == key) continue;
      cell_key[i] = key;
      changed = true;
      int px0 = x * cs, py0 = MAP_Y + y * cs;
      rect(px0, py0, cs, cs, col);
      if (para) rect(px0 + d0, py0 + d0, dot, dot, half(half(col)));
    }
    map_dirty[y] = changed;
  }
  map_full = false;
}
// Sends rows y0..y1-1 of the frame to the panel in one call.
inline void push_rows(int y0, int y1) {
  static uint16_t band[480 * 8];
  while (y0 < y1) {
    int n = std::min(8, y1 - y0);
    const uint16_t *src = buf + y0 * 480;
    for (int k = 0; k < n * 480; k++) band[k] = (uint16_t) ((src[k] >> 8) | (src[k] << 8));
    panel->draw_pixels_at(0, y0, 480, n, (const uint8_t *) band, esphome::display::COLOR_BITNESS_565, true);
    y0 += n;
  }
}
// Rows outside the map: compared with what the panel shows, as px::present does.
inline void present_rows_compared(int y0, int y1) {
  for (int y = y0; y < y1; y++) {
    const uint16_t *row = buf + y * 480;
    if (memcmp(row, prev + y * 480, 960) == 0) continue;
    memcpy(prev + y * 480, row, 960);
    push_rows(y, y + 1);
  }
}
inline void present_main(bool ribbon) {
  present_rows_compared(0, MAP_Y);
  const int cs = SIZES[wsize][2];
  for (int y = 0; y < evo::MAXH && y * cs < MAP_H; y++) {
    if (!map_dirty[y]) continue;
    int y1 = y;
    while (y1 + 1 < evo::MAXH && (y1 + 1) * cs < MAP_H && map_dirty[y1 + 1]) y1++;
    push_rows(MAP_Y + y * cs, MAP_Y + (y1 + 1) * cs);
    y = y1;
  }
  present_rows_compared(MAP_Y + MAP_H, ribbon ? 480 : RIB_Y);
}
inline uint16_t mull_colour(uint8_t v) {
  if (!v) return C_EMPTY;
  int hue = ((v & 0x7F) - 1) * 256 / 127;
  return (v & 0x80) ? hue_dark[hue] : hue_col[hue];
}
// The species history in a band: one column per sample while it first fills the width, then (once
// it has been halved to make room) stretched across the whole width.
inline bool history_stretched() { return evo::W.m_interval > 8; }
inline int history_x(int col) {
  const int n = evo::W.mcols;
  return history_stretched() && n ? col * 480 / n : col;
}
inline void draw_history(int y0, int hgt) {
  const int n = evo::W.mcols;
  const bool stretch = history_stretched();
  for (int x = 0; x < 480; x++) {
    int ci = stretch ? x * n / 480 : x;
    if (ci >= n) {
      for (int y = 0; y < hgt; y++) buf[(y0 + y) * 480 + x] = C_EMPTY;
      continue;
    }
    const uint8_t *col = evo::W.mull + ci * evo::MROWS;
    for (int y = 0; y < hgt; y++) buf[(y0 + y) * 480 + x] = mull_colour(col[y * evo::MROWS / hgt]);
  }
}
inline const evo::Event *latest_event(uint32_t within_ms) {
  static uint32_t seen = 0, seen_ms = 0;
  if (evo::W.nev != seen) seen = evo::W.nev, seen_ms = esphome::millis();
  if (!seen || esphome::millis() - seen_ms > within_ms) return nullptr;
  return &evo::W.ev[(seen - 1) % 16];
}

inline void draw_header() {
  rect(0, 0, 480, MAP_Y, C_BG);
  const evo::Event *e = latest_event(8000);
  char t[40];
  if (e) {
    text(10, 10, e->text, event_col(e->kind), 2);
  } else {
    char u[16];
    fmt_int(u, sizeof u, evo::W.update);
    kv(10, 10, "UPDATE", u);
  }
  const char *vn = VIEW_NAMES[view];
  text(470 - text_width(vn, 2), 10, vn, C_DIM, 2);
  (void) t;
}
inline void draw_stats() {
  rect(0, MAP_Y + MAP_H, 480, RIB_Y - MAP_Y - MAP_H, C_BG);
  const evo::Stats &s = evo::W.st;
  char a[16], b[16], c[16];
  snprintf(a, sizeof a, "%d", s.pop);
  snprintf(b, sizeof b, "%d", s.types);
  snprintf(c, sizeof c, "%u", (unsigned) s.mean_gen);
  int x = kv(10, STAT_Y, "POP", a);
  x = kv(x, STAT_Y, "TYPES", b);
  kv(x, STAT_Y, "GEN", c);
  int y2 = STAT_Y + 23;
  if (view == TASKS) {
    int x2 = 10;
    for (int k = 0; k < evo::NTASK; k++) {
      bool on = s.tasks_now & (1 << k);
      text(x2, y2, evo::TASK_NAMES[k], on ? task_col[k] : C_NOTASK, 2);
      x2 += text_width(evo::TASK_NAMES[k], 2) + 12;
    }
    return;
  }
  if (view == PARASITES) {
    snprintf(a, sizeof a, "%d", s.parasites);
    snprintf(b, sizeof b, "%d%%", s.pop ? s.parasites * 100 / s.pop : 0);
    int x2 = kv(10, y2, "PARASITES", a, C_PARA);
    kv(x2, y2, "", b, C_PARA);
    return;
  }
  if (s.top != evo::NIL && s.pop) {
    char nm[8];
    evo::gt_name(nm, s.top_len, evo::W.gt[s.top].name);
    snprintf(a, sizeof a, "%d%%", s.top_count * 100 / s.pop);
    int x2 = kv(10, y2, "TOP", nm, view == LENGTH ? len_col[s.top_len] : hue_col[evo::W.gt[s.top].hue]);
    x2 = kv(x2 - 12, y2, "", a);
    int nt = __builtin_popcount(s.tasks_now);
    snprintf(b, sizeof b, "%d", nt);
    x2 = kv(x2, y2, "TASKS", b);
    kv(x2, y2, "MUT", MUT_PCT[mut]);
  }
}
// Returns whether the ribbon was redrawn (it changes only with a new history sample).
inline bool draw_main() {
  static int last_cols = -1;
  static uint32_t last_interval = 0;
  draw_header();
  draw_map();
  draw_stats();
  bool ribbon = map_full_ribbon || evo::W.mcols != last_cols || evo::W.m_interval != last_interval;
  if (ribbon) {
    last_cols = evo::W.mcols, last_interval = evo::W.m_interval, map_full_ribbon = false;
    draw_history(RIB_Y, RIB_H);
  }
  return ribbon;
}

// Full page: the species history, event marks and the latest events.
inline void draw_history_page() {
  fill(C_BG);
  text(10, 10, "SPECIES OVER TIME", C_TEXT, 2);
  char u[16];
  fmt_int(u, sizeof u, evo::W.update);
  text(470 - text_width(u, 2), 10, u, C_DIM, 2);
  const int y0 = 40, hgt = 2 * evo::MROWS;  // 360
  draw_history(y0, hgt);
  const int n = evo::W.mcols;
  // event marks: a coloured tick above the band at the sample nearest the event
  for (uint32_t k = evo::W.nev > 16 ? evo::W.nev - 16 : 0; k < evo::W.nev; k++) {
    const evo::Event &e = evo::W.ev[k % 16];
    if (!n || e.update < evo::W.mull_update[0]) continue;
    int ci = 0;
    while (ci + 1 < n && evo::W.mull_update[ci + 1] <= e.update) ci++;
    int x = history_x(ci);
    rect(x - 1, y0 - 7, 3, 7, event_col(e.kind));
  }
  // the latest three events, newest first
  int y = y0 + hgt + 10;
  for (int i = 0; i < 3 && i < (int) evo::W.nev; i++) {
    const evo::Event &e = evo::W.ev[(evo::W.nev - 1 - i) % 16];
    char t[16];
    fmt_int(t, sizeof t, e.update);
    text(10, y, t, C_DIM, 2);
    text(110, y, e.text, event_col(e.kind), 2);
    y += 24;
  }
  if (!evo::W.nev) text(10, y, "NO EVENTS", C_DIM, 2);
}

inline uint16_t op_colour(uint8_t op) {
  switch (op) {
    case evo::NOP_A: return hex(0x74a7ff);
    case evo::NOP_B: return hex(0x8fd16a);
    case evo::NOP_C: return hex(0xe8b25c);
    case evo::H_ALLOC: case evo::H_DIVIDE: case evo::H_COPY: case evo::H_SEARCH: case evo::MOV_HEAD:
    case evo::IF_LABEL: return hex(0xf4f6fa);
    case evo::IO: return hex(0xff7eb6);
    case evo::NAND: case evo::ADD: case evo::SUB: return hex(0xd0a8ff);
    default: return hex(0x9aa3b2);
  }
}
inline void open_card(int cell) {
  const evo::Cpu &c = evo::W.cpu[cell];
  if (!c.len) return;
  card.c = c;
  card.o = evo::W.cold[cell];
  card.cell = cell;
  memcpy(card.g, evo::mem_of(cell), c.len);
  card.gid = c.gid;
  card.G = evo::W.gt[c.gid];
  page = CARD, page_ms = esphome::millis();
}
// The next or previous genotype by abundance, shown through one of its organisms.
inline void card_step(int dir) {
  // gather genotypes and their counts, rank them
  static uint16_t ids[64];
  int n = 0;
  for (int g = 0; g < evo::NG && n < 64; g++)
    if (evo::W.gt[g].used && evo::W.gt[g].count >= 2) ids[n++] = (uint16_t) g;
  if (!n) return;
  std::sort(ids, ids + n, [](uint16_t a, uint16_t b) { return evo::W.gt[a].count > evo::W.gt[b].count; });
  int at = -1;
  for (int k = 0; k < n; k++)
    if (ids[k] == card.gid) at = k;
  int k = at < 0 ? 0 : (at + dir + n) % n;
  for (int i = 0; i < evo::W.n; i++)
    if (evo::W.cpu[i].len && evo::W.cpu[i].gid == ids[k]) {
      open_card(i);
      return;
    }
}
inline void draw_card() {
  fill(C_BG);
  const evo::Cpu &c = card.c;
  const evo::Genotype &G = card.G;
  char nm[8], t[48], a[16], b[16];
  evo::gt_name(nm, c.len, G.name);
  text(12, 10, nm, hue_col[G.hue], 3);
  if (G.parasite) text(468 - text_width("PARASITE", 2), 13, "PARASITE", C_PARA, 2);
  int y = 46;
  snprintf(a, sizeof a, "%d", c.len);
  const evo::Genotype &now = evo::W.gt[card.gid];
  snprintf(b, sizeof b, "%d", (now.used && now.hash == G.hash) ? now.count : 0);
  int x = kv(12, y, "LENGTH", a);
  kv(x, y, "ALIVE", b);
  y += 24;
  if (G.parent_len) {
    evo::gt_name(t, G.parent_len, G.parent_name);
    kv(12, y, "PARENT", t);
  } else kv(12, y, "PARENT", "NONE");
  y += 24;
  snprintf(a, sizeof a, "%u", (unsigned) (evo::W.update - c.birth));
  snprintf(b, sizeof b, "%u", (unsigned) card.o.offspring);
  x = kv(12, y, "AGE", a);
  kv(x, y, "OFFSPRING", b);
  y += 24;
  snprintf(a, sizeof a, "%u", (unsigned) card.o.generation);
  snprintf(b, sizeof b, "%u", (unsigned) G.born);
  x = kv(12, y, "GENERATION", a);
  kv(x, y, "FIRST SEEN", b);
  y += 24;
  text(12, y, "TASKS", C_LABEL, 2);
  int tx = 12 + text_width("TASKS", 2) + 12;
  uint16_t tasks = c.tasks_prev | G.tasks;
  if (!tasks) text(tx, y, "NONE", C_DIM, 2);
  for (int k = 0; k < evo::NTASK; k++)
    if (tasks & (1 << k)) {
      text(tx, y, evo::TASK_NAMES[k], task_col[k], 2);
      tx += text_width(evo::TASK_NAMES[k], 2) + 12;
    }
  y += 30;
  rect(12, y - 6, 456, 1, hex(0x2a303c));
  // the genome
  const int n = c.len;
  if (n <= 52) {
    const int rows = 13;
    for (int i = 0; i < n; i++) {
      int cx = 12 + (i / rows) * 118, cy = y + (i % rows) * 23;
      snprintf(t, sizeof t, "%2d", i);
      text(cx, cy, t, hex(0x4a5262), 2);
      text(cx + 30, cy, evo::OP_NAMES[card.g[i]], op_colour(card.g[i]), 2);
    }
  } else {
    const int rows = 26;
    for (int i = 0; i < n; i++) {
      int cx = 12 + (i / rows) * 78, cy = y + (i % rows) * 12;
      snprintf(t, sizeof t, "%3d", i);
      text(cx, cy, t, hex(0x4a5262), 1);
      text(cx + 21, cy, evo::OP_NAMES[card.g[i]], op_colour(card.g[i]), 1);
    }
  }
}

// ---- settings page ----------------------------------------------------------------------------------------------
static const int MROW_Y = 64, MROW_H = 54, MROW_GAP = 62, NMROW = 5;
inline void draw_menu() {
  fill(C_BG);
  text_center(240, 16, "DIGITAL EVOLUTION", C_TEXT, 3);
  const char *labels[NMROW] = {"MUTATION", "WORLD", "SPEED", "ANCESTOR", "NEW WORLD"};
  const char *values[NMROW] = {MUT_NAMES[mut], SIZE_NAMES[wsize], SPEED_NAMES[speed], ANC_NAMES[anc], ""};
  for (int i = 0; i < NMROW; i++) {
    int y = MROW_Y + i * MROW_GAP;
    bool button = i == NMROW - 1;
    rect(24, y, 432, MROW_H, button ? hex(0x1d2a22) : C_PANEL);
    rect(24, y, 6, MROW_H, button ? hex(0x51cf66) : hex(0x4c6ef5));
    if (button) {
      text_center(240, y + 17, labels[i], hex(0x8ce99a), 3);
      continue;
    }
    text(46, y + 20, labels[i], C_LABEL, 2);
    text(440 - text_width(values[i], 3), y + 17, values[i], C_TEXT, 3);
  }
  char t[48], a[16];
  int y = MROW_Y + NMROW * MROW_GAP + 8;
  snprintf(t, sizeof t, "%.1fM/S", ips / 1e6);
  fmt_int(a, sizeof a, evo::W.update);
  int x = kv(24, y, "UPDATE", a);
  kv(x, y, "RATE", t);
  y += 24;
  snprintf(t, sizeof t, "%dX%d", SIZES[wsize][0], SIZES[wsize][1]);
  x = kv(24, y, "GRID", t);
  if (lineage_saved) kv(x, y, "SAVED", saved_name);
}

// ---- touch ----------------------------------------------------------------------------------------------------
inline void request_world(int r) {
#ifdef ESP_PLATFORM
  req = r;
#else
  req = r;
  service();
#endif
}
inline void close_menu() {
  page = MAIN;
  if (resize_pending) resize_pending = false, request_world(R_RESIZE);
}
inline void handle_touch() {
  Event e = poll();
  if (e == NONE) return;
  if (page == MENU) {
    if (e == TAP) {
      int i = (event_y - MROW_Y) / MROW_GAP;
      if (event_y < MROW_Y || i >= NMROW || event_y - MROW_Y - i * MROW_GAP > MROW_H) {
        close_menu();
        return;
      }
      switch (i) {
        case 0: mut = (mut + 1) % 3, req_mut = mut; break;
        case 1: wsize = (wsize + 1) % 3, resize_pending = true; break;
        case 2: speed = (speed + 1) % 3; break;
        case 3: anc = (anc + 1) % 2; break;
        case 4: {
          resize_pending = false;
          Lineage none{};  // a new world starts its own lineage: forget the saved one
          lpref.save(&none);
          lineage_saved = false;
          request_world(R_ANCESTOR);
          page = MAIN;
          break;
        }
      }
      save_settings();
    } else close_menu();
    return;
  }
  if (e == HOLD) {
    page = MENU, page_ms = esphome::millis();
    return;
  }
  if (page == CARD) {
    if (e == SWIPE_LEFT) card_step(1);
    else if (e == SWIPE_RIGHT) card_step(-1);
    else page = MAIN;
    return;
  }
  if (page == HISTORY) {
    if (e == SWIPE_DOWN || e == TAP) page = MAIN;
    return;
  }
  switch (e) {
    case TAP: {
      if (event_y >= RIB_Y) {
        page = HISTORY;
        break;
      }
      int cs = SIZES[wsize][2];
      if (event_y < MAP_Y || event_y >= MAP_Y + MAP_H || evo::W.w != SIZES[wsize][0]) break;
      int cx = event_x / cs, cy = (event_y - MAP_Y) / cs;
      // the organism under the finger, or the nearest one around it
      int best = -1;
      for (int r = 0; r <= 2 && best < 0; r++)
        for (int dy = -r; dy <= r && best < 0; dy++)
          for (int dx = -r; dx <= r && best < 0; dx++) {
            int x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0 || x >= evo::W.w || y >= evo::W.h) continue;
            if (evo::W.cpu[y * evo::W.w + x].len) best = y * evo::W.w + x;
          }
      if (best >= 0) open_card(best);
      break;
    }
    case SWIPE_LEFT: view = (view + 1) % NVIEW, save_settings(); break;
    case SWIPE_RIGHT: view = (view + NVIEW - 1) % NVIEW, save_settings(); break;
    case SWIPE_UP: page = HISTORY; break;
    default: break;
  }
}

// ---- main loop -------------------------------------------------------------------------------------------------
inline int pc_updates_per_frame = 1;
inline void frame() {
  handle_touch();
#ifndef ESP_PLATFORM
  service();
  for (int i = 0; i < pc_updates_per_frame; i++) one_update();
#endif
  uint32_t now = esphome::millis();
  if (now - ips_ms >= 2000) {
    uint64_t ex = evo::W.executed;
    ips = (uint32_t) ((ex >= ips_exec ? ex - ips_exec : ex) * 1000 / (now - ips_ms));
    ips_exec = ex, ips_ms = now;
#ifdef ESP_PLATFORM
    static uint32_t log_ms = 0;
    if (now - log_ms > 60000) {
      log_ms = now;
      ESP_LOGI("evolution", "update %u pop %d types %d ips %u", (unsigned) evo::W.update, evo::W.st.pop,
               evo::W.st.types, (unsigned) ips);
    }
#endif
  }
  if (now - last_save_ms > 20u * 60u * 1000u) last_save_ms = now, save_lineage();
  if ((page == CARD || page == HISTORY || page == MENU) && now - page_ms > 120000 && !pressing()) page = MAIN;
  // On a page change the map rows of `prev` no longer say what the panel shows: other pages are sent
  // with px::present (which compares against prev), the main page with present_main.
  static Page last_page = MAIN;
  static int last_view = -1;
  if (page != last_page) {
    if (page == MAIN) map_full = map_full_ribbon = true;
    else memset(prev + MAP_Y * 480, 0xA5, MAP_H * 480 * 2);
    last_page = page;
  }
  if (view != last_view) map_full = true, last_view = view;
  switch (page) {
    case CARD: draw_card(); present(); break;
    case HISTORY: draw_history_page(); present(); break;
    case MENU: draw_menu(); present(); break;
    default: {
      bool ribbon = draw_main();
      present_main(ribbon);
      break;
    }
  }
}

// PC previews only: "advance N" runs N updates at once, "seed N" reseeds the random numbers.
inline void update(const std::string &msg) {
  if (msg.rfind("advance ", 0) == 0) {
    long n = atol(msg.c_str() + 8);
    for (long i = 0; i < n; i++) {
      if (!evo::step()) {
        uint8_t g[evo::MAXLEN];
        new_world(g, evo::ancestor(anc, g), evo::W.update);
        evo::add_event("EXTINCTION", 3);
      }
      if (i % 50 == 0) evo::compute_stats();
    }
    evo::compute_stats();
  } else if (msg.rfind("seed ", 0) == 0) {
    evo::W.rng = (uint32_t) atol(msg.c_str() + 5) * 2654435761u | 1u;
  } else if (msg.rfind("ancestor ", 0) == 0) {
    anc = atoi(msg.c_str() + 9) % 2;
    request_world(R_ANCESTOR);
  } else if (msg.rfind("size ", 0) == 0) {
    wsize = atoi(msg.c_str() + 5) % 3;
    request_world(R_RESIZE);
  }
}
inline std::string report() {
  char t[160];
  snprintf(t, sizeof t, "update %u pop %d types %d top_len %d parasites %d tasks %x mean_len %.1f",
           (unsigned) evo::W.update, evo::W.st.pop, evo::W.st.types, evo::W.st.top_len, evo::W.st.parasites,
           evo::W.st.tasks_now, evo::W.st.mean_len);
  return t;
}

inline void init() {
  build_colours();
  cell_key = (uint16_t *) evo_calloc(evo::MAXN * 2);
  pref = esphome::global_preferences->make_preference<Settings>(MAGIC, true);
  lpref = esphome::global_preferences->make_preference<Lineage>(LMAGIC, true);
  load_settings();
  evo::W.rng = esp_random() | 1u;
  evo::set_mutation(mut);
  Lineage L{};
  if (lpref.load(&L) && L.magic == LMAGIC && L.len >= evo::MINLEN && L.len <= evo::MAXLEN) {
    memcpy(lineage_g, L.g, L.len);
    lineage_len = L.len, lineage_update = L.update;
    lineage_saved = true;
    snprintf(saved_name, sizeof saved_name, "LEN %d", L.len);
    req = R_LINEAGE;
  } else {
    req = R_ANCESTOR;
  }
  service();
  last_save_ms = esphome::millis();
  ips_ms = esphome::millis();
#ifdef ESP_PLATFORM
  xTaskCreatePinnedToCore(sim_task, "evolution", 8192, nullptr, 1, nullptr, 0);
#endif
}

}  // namespace evolution
