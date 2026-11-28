// Idle adventure: a party of four delves a procedurally generated dungeon in real time.
//   Side-view rooms, one at a time: the party walks in, searches, fights, loots and walks on.
//   Fights are turn by turn (step forward, swing or cast, damage numbers). Heroes level up,
//   buy potions and gear in town, camp once a night (after 22:00 by the real clock: a 45 second
//   montage of watches and campfire talk, then a new day) and go deeper.
//   Every fifth floor ends in a boss. Each hero has a class and a temperament: the coward
//   sometimes flees a fight, the greedy one pockets loot, rivals argue, friends look out for
//   each other. Fallen heroes are gone for good: a cairn, a stone in the town graveyard, then a
//   recruit joins from town. Everything is written to a journal.
// Touch: tap during a fight drops a potion on the most hurt member (2 minute cooldown);
//   swipe up = journal (left/right pages), swipe down = party and fallen (left/right), tap closes.
// Party, floor, gold, journal tail and graveyard are saved to flash (at most every 5 minutes).
#pragma once

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "pixels.h"
#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"

namespace adv {
using namespace px;

// ---- layout and pacing (20 frames a second) ------------------------------------------------
static const int STRIP = 10, WALL_B = 96, FEET = 113, SCENE_B = 123;
static const int TURN_LEN = 20, IMPACT = 8;
static const float WALK = 1.0f;
// Frames. A room is a few seconds of walking plus LOOK_MIN..LOOK_MIN+LOOK_VAR of searching.
static const int LOOK_MIN = 140, LOOK_VAR = 110, EMPTY_MIN = 110, EMPTY_VAR = 50;
static const int CAMP_LEN = 900, INN_LEN = 300;
static const uint32_t HELP_COOLDOWN_MS = 120000;

// ---- classes and temperaments ----------------------------------------------------------------
enum Cls : uint8_t { FIGHTER, ROGUE, MAGE, CLERIC, RANGER, NCLS };
static const char *const CLS_NAME[NCLS] = {"FIGHTER", "ROGUE", "MAGE", "CLERIC", "RANGER"};
static const uint32_t CLS_COL[NCLS] = {0xc0403a, 0x4e4a66, 0x4658d0, 0xe6e0d2, 0x3f8a46};
static const int CLS_FRONT[NCLS] = {0, 1, 3, 2, 3};
static const int HP0[NCLS] = {30, 22, 16, 22, 20}, HPL[NCLS] = {8, 6, 5, 6, 5};
static const float AT0[NCLS] = {6, 7, 8, 4, 6}, ATL[NCLS] = {2.0f, 2.3f, 2.6f, 1.4f, 2.2f};
static const int DEF0[NCLS] = {3, 1, 0, 2, 1};
static const int MAX_TIER = 6;
static const char *const WPN_NOUN[NCLS] = {"SWORD", "DAGGER", "STAFF", "MACE", "BOW"};
static const char *const TIER_NAME[MAX_TIER + 1] = {"", "IRON", "STEEL", "RUNE", "MOON", "SUN", "STAR"};

enum Trait : uint8_t { BRAVE, COWARD, GREEDY, KIND, GRUMPY, VAIN, CHEERY, GLOOMY, NTRAIT };
static const char *const TRAIT_NAME[NTRAIT] = {"BRAVE", "COWARDLY", "GREEDY", "KIND",
                                               "GRUMPY", "VAIN", "CHEERFUL", "GLOOMY"};

static const char *const NAMES[] = {"BRAM", "IVY",  "TOLLY", "MAREN", "OSK",  "PELL", "WREN", "DOV",
                                    "ISA",  "KIT",  "NELL",  "ROOK",  "SABLE", "TAM", "ULLA", "VOSS",
                                    "ADA",  "BENNO", "CORA", "DREW",  "EDDA", "FENN", "GUS",  "HILDE",
                                    "JORY", "KESS", "LIO",   "MOSS",  "NIM",  "ODA",  "PIP",  "QUILL",
                                    "RHEA", "SOREN", "UNA",  "VEX",   "WILLA", "YARA", "ZED", "BIRCH",
                                    "COBB", "DELLA", "FARO", "GRETA", "HOB",  "INGE", "LARK", "MUNGO"};
static const int NNAMES = sizeof(NAMES) / sizeof(NAMES[0]);
static const uint32_t HAIR[6] = {0x2a1a10, 0x6a3a1a, 0xc08a3a, 0xe0d0a0, 0xa02a1a, 0x8a8a90};
static const uint32_t SKIN[4] = {0xf0c8a0, 0xd8a070, 0xa06a40, 0x6a4028};

// ---- monsters --------------------------------------------------------------------------------
enum Shape : uint8_t { SH_RAT, SH_SLIME, SH_BAT, SH_BIPED, SH_SKEL, SH_HOUND, SH_SPIDER, SH_SHROOM,
                       SH_BEETLE, SH_FLAME, SH_GOLEM, SH_WRAITH, SH_EYE, SH_BLOB, SH_IMP, NSHAPE };
struct MonType {
  const char *name;
  uint8_t shape;
  uint32_t a, b, c, e;
  float hpm, atkm;
  uint8_t ranged, flies;
};
static const MonType MT[20] = {
    {"RAT", SH_RAT, 0x8a7a6a, 0x4a3a2e, 0xd8a0a0, 0xff3030, 0.6f, 0.8f, 0, 0},
    {"SLIME", SH_SLIME, 0x5cc04c, 0x2e7426, 0xb8f0a8, 0x103010, 0.9f, 0.7f, 0, 0},
    {"BAT", SH_BAT, 0x5a4062, 0x2c1e36, 0x9a7ab0, 0xffd040, 0.5f, 0.9f, 0, 1},
    {"GOBLIN", SH_BIPED, 0x6a9a40, 0x34521e, 0x8a5a34, 0xffe040, 0.9f, 1.0f, 0, 0},
    {"SKELETON", SH_SKEL, 0xe2dac4, 0x3a362e, 0x8a8270, 0xff4020, 1.0f, 1.0f, 0, 0},
    {"GHOUL", SH_BIPED, 0x8a9a80, 0x3e4a3c, 0x4a3a46, 0xff2020, 1.2f, 1.1f, 0, 0},
    {"WISP", SH_FLAME, 0x80e0ff, 0x3080c0, 0xffffff, 0x203060, 0.6f, 1.2f, 1, 1},
    {"HOUND", SH_HOUND, 0xd8d0b8, 0x5a5448, 0x3a3630, 0xff3020, 0.9f, 1.2f, 0, 0},
    {"SPIDER", SH_SPIDER, 0x4a3452, 0x1a1020, 0x8a5a9a, 0xff3060, 0.9f, 1.1f, 0, 0},
    {"SHROOM", SH_SHROOM, 0xd05040, 0xf0e0c8, 0xffffff, 0x302020, 1.1f, 0.8f, 1, 0},
    {"BEETLE", SH_BEETLE, 0x2a6a6a, 0x103838, 0x70d0c0, 0xffd040, 1.4f, 0.8f, 0, 0},
    {"TROLL", SH_BIPED, 0x6a7a5a, 0x34402a, 0x7a5a3a, 0xffe060, 1.6f, 1.2f, 0, 0},
    {"IMP", SH_IMP, 0xd04030, 0x6a1a14, 0xffa040, 0xffff80, 0.7f, 1.2f, 1, 1},
    {"GOLEM", SH_GOLEM, 0x7a6a60, 0x3e3430, 0xff8030, 0xffc040, 1.8f, 0.9f, 0, 0},
    {"CULTIST", SH_BIPED, 0xd0b090, 0x3a1018, 0x7a2034, 0xff4040, 1.0f, 1.2f, 1, 0},
    {"EMBER", SH_FLAME, 0xff8020, 0xc03010, 0xffe080, 0x401000, 0.7f, 1.3f, 1, 1},
    {"WRAITH", SH_WRAITH, 0x46607a, 0x1a2a38, 0x90c0e0, 0x80ffff, 1.0f, 1.3f, 0, 1},
    {"EYE", SH_EYE, 0xe8d8d0, 0x8a3040, 0x40a0ff, 0x101010, 0.9f, 1.2f, 1, 1},
    {"HORROR", SH_BLOB, 0x5e3e70, 0x2a1a38, 0x9a70b0, 0xf0ff60, 1.5f, 1.2f, 0, 0},
    {"SHADE", SH_WRAITH, 0x34344a, 0x101018, 0x7a7a96, 0xff40ff, 1.0f, 1.4f, 0, 1},
};
static const char *const BOSS_NAME[5] = {"RAT KING", "BONE LORD", "BROOD MOTHER", "FORGE TYRANT", "HOLLOW KING"};
static const uint8_t BOSS_TYPE[5] = {0, 4, 8, 13, 16};
static const char *const THEME_NAME[5] = {"CELLARS", "CRYPT", "CAVERNS", "FORGE", "DEEP"};
static const char *const LOOT[] = {"A RUBY", "AN OLD COIN", "A SILVER CUP", "A JADE IDOL", "A GOLD RING",
                                   "A LUMP OF AMBER", "A PEARL", "A CROWN SHARD", "A BONE FLUTE", "A GLASS EYE"};

// Sprite rows (facing left, toward the party). a main, b dark, c light, e eye, w white.
static const char *const SP_RAT[] = {"...cc.......", "..baab......", ".baaaaaab...", "eaaaaaaaab..",
                                     "waaaaaaaab..", ".aaaaaaab.bb", "..b.b..b...b"};
static const char *const SP_SLIME[] = {"....cc....", "...caac...", "..caaaaa..", ".caeaaeaa.",
                                       ".aaaaaaaa.", "aaaaaaaaab", "abaaaaaabb", ".bbbbbbbb."};
static const char *const SP_BAT[] = {"b...........b", "bb..c...c..bb", "bab.aaaaa.bab", "baaaaeaeaaaab",
                                     ".baaaaaaaaab.", "..bb.awa.bb..", "......a......"};
static const char *const SP_BIPED[] = {"..bbb....", ".baaab...", ".eaeab...", ".aaaab...", "..aab....",
                                       ".ccccc...", "ccccccc..", "acccccca.", "a.ccccc.a", "a.cbbbc..",
                                       "..cc.cc..", "..bb.bb..", "..bb.bb..", ".bbb.bbb."};
static const char *const SP_SKEL[] = {"..aaa....", ".aaaaa...", ".abaeb...", "..aaa....", "...a.....",
                                      ".aaaaa...", "a.a.a.a..", "a.aaa.a..", "a.a.a.a..", "...a.....",
                                      "..aaa....", "..a.a....", "..a.a....", ".aa.aa..."};
static const char *const SP_HOUND[] = {".b..........", "bab.........", "aeaa......b.", "waaaaaaaaab.",
                                       ".aaaaaaaaaa.", "..aaaaaaaa..", "..a.a..a.a..", "..b.b..b.b.."};
static const char *const SP_SPIDER[] = {"....bbbbb....", "...baaaaab...", "b.baaaaaaab.b", ".beaeaaaaaab.",
                                        "b.baaaaaaab.b", ".b.b.b.b.b.b.", "b.b.b...b.b.b", "b...b...b...b"};
static const char *const SP_SHROOM[] = {"...aaaa...", ".aaawaaaa.", "aawaaaawaa", "aaaaaaaaaa", "..bbbbbb..",
                                        "...ebeb...", "...bbbb...", "...bbbb...", "..bbbbbb..", "..b....b.."};
static const char *const SP_BEETLE[] = {"....cccc....", "..caaaaaac..", ".caaaaaaaac.", "eaaaaaaaaaab",
                                        "baaaaaaaaaab", ".bbbbbbbbbb.", ".b.b.b..b.b.", "b..b.b..b..b"};
static const char *const SP_FLAME[] = {"...c....", "..cc....", "..cac...", ".caac.c.", ".caaacc.",
                                       "caeaeaac", "caaaaaac", ".caaaac.", "..bccb..", "...bb..."};
static const char *const SP_GOLEM[] = {"...bbbbb....", "..baaaaab...", "..aeaaeab...", "..aaccaab...",
                                       "bbbaaaaabbb.", "aaabaaaabaaa", "aaaaacaaaaaa", "aa.aacaaa.aa",
                                       "aa.aaaaaa.aa", "cc.aaaaaa.cc", "...aab.aa...", "...aab.aa...",
                                       "..baab.aab..", "..bbbb.bbbb."};
static const char *const SP_WRAITH[] = {"...bbbb...", "..baaaab..", ".baeaeab..", ".baaaaab..", "..baaab...",
                                        ".aaaaaaa..", "aaaaaaaaa.", "caaaaaaaac", "c.aaaaaa.c", "..aaaaaa..",
                                        "..aaaaaaa.", "...aaaaaa.", "...a.aa.a.", "....a..a.."};
static const char *const SP_EYE[] = {"...bbbb...", "..baaaab..", ".baaaaaab.", "baacccaaab", "baceecaaab",
                                     "baacccaaab", ".baaaaaab.", "..baaaab..", "...bbbb...", "....bb...."};
static const char *const SP_BLOB[] = {"...bbbbbb...", "..baaaaaab..", ".baeaaaeaab.", ".baaaaaaaab.",
                                      ".baawwwwaab.", "baaaaaaaaaab", "baaaaaaaaaab", "caacaacaacaa",
                                      "c.c.ca.c.ca.", "c.c..c.c..c.", ".c...c..c..."};
static const char *const SP_IMP[] = {"b.....b..", "bb...bb..", ".baaab...", ".eaeaa...", ".aaaaa...",
                                     "c.aaa.c..", "ccaaaacc.", "c.aaaa.c.", "..a..a...", "..a..a.b.",
                                     ".bb.bb..b"};
struct SpriteDef {
  const char *const *rows;
  int n;
};
static const SpriteDef SPR[NSHAPE] = {{SP_RAT, 7},    {SP_SLIME, 8},  {SP_BAT, 7},    {SP_BIPED, 14}, {SP_SKEL, 14},
                                      {SP_HOUND, 8},  {SP_SPIDER, 8}, {SP_SHROOM, 10}, {SP_BEETLE, 8}, {SP_FLAME, 10},
                                      {SP_GOLEM, 14}, {SP_WRAITH, 14}, {SP_EYE, 10},  {SP_BLOB, 11},  {SP_IMP, 11}};

// ---- saved state ---------------------------------------------------------------------------
struct HeroRec {
  char name[8];
  uint8_t alive, cls, trait, lvl, wpn, arm, hair, skin;
  int16_t hp;
  uint16_t kills, joined_day, stash;
  uint32_t xp;
  int8_t rel[4];
};
struct Grave {
  char name[8];
  uint8_t cls, lvl, trait, pad;
  uint16_t floor, day;
  char foe[14];
};
struct JEntry {
  uint16_t day;
  uint8_t floor, pad;
  char t[52];
};
static const int NJ = 20, NG = 12;
struct Save {
  uint32_t magic;
  uint16_t version, floor, max_floor, room, nrooms, day;
  uint8_t in_town, potions, bosses, pad;
  uint32_t gold, fallen, jtotal;
  HeroRec h[4];
  Grave g[NG];
  JEntry j[NJ];
};
static const uint32_t MAGIC = 0x41445631u;  // "ADV1"
static const uint16_t VERSION = 1;

// ---- runtime ----------------------------------------------------------------------------------
enum Pose : uint8_t { P_STAND, P_WALK, P_ATTACK, P_CAST, P_DOWN, P_SLEEP, P_SIT, P_KNEEL, P_RUN, P_DRINK };
struct Hero {
  HeroRec r;
  float x, tx;
  int face;
  Pose pose;
  int flash, lunge, icon, icon_t, rage;
  bool down, fled, in_fight;
};
struct Mon {
  uint8_t type, alive;
  bool boss;
  int hp, maxhp, atk, def, lvl;
  float x;
  int flash, lunge, fade;
};
struct Float {
  float x, y;
  char s[8];
  uint16_t c;
  int life;
};
struct Part {
  float x, y, vx, vy;
  uint16_t c;
  int life;
};
struct Proj {
  float x0, y0, x1, y1;
  int kind, t, dur;  // kind 0 arrow, 1 bolt, 2 fire, 3 heal sparkle
  uint16_t c;
  bool live;
};
enum State : uint8_t { ST_TOWN, ST_WALKIN, ST_LOOK, ST_FIGHT, ST_AFTER, ST_MOURN, ST_WALKOUT, ST_RETREAT, ST_CAMP };
enum Room : uint8_t { R_EMPTY, R_FIGHT, R_CHEST, R_TRAP, R_SHRINE, R_BANTER, R_STAIRS, R_BOSS };
enum TK : uint8_t { TK_MELEE, TK_SHOOT, TK_SPELL, TK_AOE, TK_HEAL, TK_POTION, TK_FLEE, TK_M_MELEE, TK_M_SHOOT, TK_M_SLAM };
struct Turn {
  int actor, target, t;
  TK kind;
  int dmg;
  bool crit, live;
};

inline Hero hero[4];
inline Mon mon[4];
inline int nmon = 0;
inline Float floats[14];
inline Part parts[32];
inline Proj proj;
inline Turn turn;
inline int order[8], norder = 0, opos = 0;

inline uint16_t floor_no = 1, max_floor = 1, room_no = 0, nrooms = 7, day = 1;
inline uint32_t gold = 40, fallen = 0, jtotal = 0;
inline uint8_t potions = 2, bosses = 0;
inline Grave graves[NG];
inline JEntry journal[NJ];

inline State st = ST_TOWN;
inline int st_t = 0, st_len = 0;
inline Room room_kind = R_EMPTY;
inline uint32_t room_seed = 1;
inline int town_phase = 0, look_phase = 0, banter_a = -1, banter_b = -1;
inline bool chest_open = false, trap_sprung = false, shrine_used = false, want_town = false, wipe = false;
inline int chest_x = 112, trap_x = 0;
inline int pending_memorial = -1;  // graveyard slot to honour in town
inline float cairn_x = -1;
inline int recruit = -1;           // hero slot walking in from the right
inline char boss_name[20] = "";
inline int last_hurt_foe = 0;

inline int hour = 12, minute = 0, second = 0;
inline bool clock_ok = false;
inline uint32_t frame_no = 0, last_save = 0, help_ready_at = 0, newest_at = 0;
inline bool dirty = false;
inline int camp_banter_at = -1;
inline bool slept = false;  // tonight's camp or inn stay is done; cleared by day
inline uint16_t *bg = nullptr;
inline int bg_kind = -1;  // what bg holds: 0 room, 1 town day, 2 town night, 3 camp
inline int torch_x[3], ntorch = 0, torch_y = 58;
inline int ntorch_next = 0, torch_next[3];
inline uint16_t *bg_next = nullptr;
inline int build_stage = -1, build_want = -1;
inline int overlay = 0, page = 0;
inline uint32_t overlay_until = 0;
inline esphome::ESPPreferenceObject pref;

// ---- helpers -----------------------------------------------------------------------------------
inline uint32_t hash(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352d;
  x ^= x >> 15;
  x *= 0x846ca68b;
  x ^= x >> 16;
  return x;
}
inline uint16_t shade(uint16_t c, int k) {  // k 0..256 (up to ~400 brightens, clamped)
  int r = ((c >> 11) & 31) * k >> 8, g = ((c >> 5) & 63) * k >> 8, b = (c & 31) * k >> 8;
  return (std::min(r, 31) << 11) | (std::min(g, 63) << 5) | std::min(b, 31);
}
inline int theme() { return ((floor_no - 1) / 5) % 5; }
inline int cycle() { return (floor_no - 1) / 25; }
inline bool night() { return clock_ok && (hour >= 22 || hour < 7); }
inline int maxhp(const HeroRec &r) { return HP0[r.cls] + HPL[r.cls] * r.lvl + r.arm * 5; }
inline int attack(const HeroRec &r) { return (int) (AT0[r.cls] + ATL[r.cls] * r.lvl) + r.wpn * 3; }
inline int defence(const HeroRec &r) { return DEF0[r.cls] + r.arm * 2 + r.lvl / 3; }
inline uint32_t xp_need(int lvl) { return 30 + lvl * 16 + lvl * lvl * 3; }
inline float hpf(const Hero &h) { return h.r.hp / (float) maxhp(h.r); }
inline bool active(const Hero &h) { return h.r.alive && !h.down && !h.fled; }
inline int alive_count() {
  int n = 0;
  for (auto &h : hero) n += h.r.alive;
  return n;
}
inline int find_trait(int t) {
  for (int i = 0; i < 4; i++)
    if (hero[i].r.alive && hero[i].r.trait == t) return i;
  return -1;
}
inline int find_cls(int c) {
  for (int i = 0; i < 4; i++)
    if (hero[i].r.alive && hero[i].r.cls == c) return i;
  return -1;
}
inline int other_alive(int not_i) {
  int c[4], n = 0;
  for (int i = 0; i < 4; i++)
    if (i != not_i && hero[i].r.alive) c[n++] = i;
  return n ? c[rnd() % n] : -1;
}
inline void relate(int a, int b, int d) {
  if (a < 0 || b < 0 || a == b) return;
  hero[a].r.rel[b] = std::clamp(hero[a].r.rel[b] + d, -100, 100);
  hero[b].r.rel[a] = std::clamp(hero[b].r.rel[a] + d, -100, 100);
}
inline int rival_of(int i) {
  int best = -1, v = -30;
  for (int j = 0; j < 4; j++)
    if (j != i && hero[j].r.alive && hero[i].r.rel[j] < v) v = hero[i].r.rel[j], best = j;
  return best;
}
inline int friend_of(int i) {
  int best = -1, v = 30;
  for (int j = 0; j < 4; j++)
    if (j != i && hero[j].r.alive && hero[i].r.rel[j] > v) v = hero[i].r.rel[j], best = j;
  return best;
}
inline const char *N(int i) { return hero[i].r.name; }

inline void jlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
inline void jlog(const char *fmt, ...) {
  char t[sizeof(JEntry::t)];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(t, sizeof t, fmt, ap);
  va_end(ap);
  for (char *p = t; *p; p++)
    if (*p >= 'a' && *p <= 'z') *p -= 32;
  if (jtotal && strcmp(journal[(jtotal - 1) % NJ].t, t) == 0) return;  // no repeats
  JEntry &e = journal[jtotal % NJ];
  memcpy(e.t, t, sizeof t);
  e.day = day;
  e.floor = std::min<int>(floor_no, 255);
  jtotal++;
  newest_at = esphome::millis();
  dirty = true;
}

inline void float_text(float x, float y, const char *s, uint16_t c) {
  for (auto &f : floats)
    if (f.life <= 0) {
      f.x = x, f.y = y, f.c = c, f.life = 34;
      snprintf(f.s, sizeof f.s, "%s", s);
      return;
    }
}
inline void burst(float x, float y, uint16_t c, int n, float sp = 1.2f) {
  for (auto &p : parts) {
    if (n <= 0) break;
    if (p.life > 0) continue;
    float a = frange(3.4f, 6.0f);
    p = {x, y, cosf(a) * frange(0.3f, sp), sinf(a) * frange(0.6f, sp * 1.4f), c, irange(16, 30)};
    n--;
  }
}
inline void set_icon(int i, int icon, int frames = 60) { hero[i].icon = icon, hero[i].icon_t = frames; }

// ---- heroes ------------------------------------------------------------------------------------
inline bool name_used(const char *n) {
  for (auto &h : hero)
    if (h.r.alive && strcmp(h.r.name, n) == 0) return true;
  for (auto &g : graves)
    if (strcmp(g.name, n) == 0) return true;
  return false;
}
inline void make_hero(int slot, int cls, int trait, int lvl) {
  HeroRec &r = hero[slot].r;
  memset(&r, 0, sizeof r);
  const char *n = NAMES[rnd() % NNAMES];
  for (int k = 0; k < 20 && name_used(n); k++) n = NAMES[rnd() % NNAMES];
  snprintf(r.name, sizeof r.name, "%s", n);
  r.alive = 1;
  r.cls = cls;
  r.trait = trait;
  r.lvl = std::max(1, lvl);
  r.hair = rnd() % 6;
  r.skin = rnd() % 4;
  r.wpn = std::min(MAX_TIER, (lvl - 1) / 5);
  r.arm = std::min(MAX_TIER, (lvl - 1) / 6);
  r.hp = maxhp(r);
  r.joined_day = day;
  for (int j = 0; j < 4; j++) {
    r.rel[j] = 0;
    if (j != slot && hero[j].r.alive) relate(slot, j, irange(-8, 12));
  }
  Hero &h = hero[slot];
  h.down = h.fled = false;
  h.flash = h.lunge = h.icon_t = h.rage = 0;
  h.face = 1;
  h.pose = P_STAND;
}
inline void new_party(int lvl) {
  for (auto &h : hero) h.r.alive = 0;
  int cls[4] = {FIGHTER, ROGUE, MAGE, CLERIC};
  if (rnd() % 2) cls[2] = RANGER;
  if (rnd() % 3 == 0) cls[1] = RANGER, cls[2] = MAGE;
  int tr[4] = {BRAVE, GREEDY, COWARD, KIND};
  int extra[4] = {GRUMPY, VAIN, CHEERY, GLOOMY};
  tr[0] = rnd() % 2 ? BRAVE : extra[rnd() % 4];
  tr[3] = rnd() % 2 ? KIND : extra[rnd() % 4];
  // shuffle which classes get the coward and the greedy streak
  for (int k = 3; k > 0; k--) std::swap(tr[k], tr[rnd() % (k + 1)]);
  for (int i = 0; i < 4; i++) make_hero(i, cls[i], tr[i], lvl);
  // one old grudge and one old friendship
  int a = rnd() % 4, b = (a + 1 + rnd() % 3) % 4;
  relate(a, b, -45);
  int c = (b + 1) % 4 == a ? (b + 2) % 4 : (b + 1) % 4, d = (c + 1) % 4;
  if (d == a || d == b) d = (d + 1) % 4;
  if (d == a || d == b) d = (d + 1) % 4;
  relate(c, d, 45);
}
inline void place_formation(float base, bool walking_in) {
  int idx[4], n = 0;
  for (int i = 0; i < 4; i++)
    if (hero[i].r.alive && !hero[i].fled) idx[n++] = i;
  std::sort(idx, idx + n, [](int a, int b) { return CLS_FRONT[hero[a].r.cls] < CLS_FRONT[hero[b].r.cls]; });
  for (int k = 0; k < n; k++) {
    Hero &h = hero[idx[k]];
    h.tx = base - k * 15;
    if (walking_in) h.x = -12 - k * 15;
    h.face = 1;
  }
}

// ---- persistence ----------------------------------------------------------------------------------
inline void save_now() {
  static Save s;
  memset(&s, 0, sizeof s);
  s.magic = MAGIC;
  s.version = VERSION;
  s.floor = floor_no, s.max_floor = max_floor, s.room = room_no, s.nrooms = nrooms, s.day = day;
  s.in_town = st == ST_TOWN || st == ST_RETREAT;
  s.potions = potions, s.bosses = bosses;
  s.gold = gold, s.fallen = fallen, s.jtotal = jtotal;
  for (int i = 0; i < 4; i++) {
    s.h[i] = hero[i].r;
    if (s.h[i].hp < 1) s.h[i].hp = 1;
  }
  memcpy(s.g, graves, sizeof graves);
  memcpy(s.j, journal, sizeof journal);
  pref.save(&s);
  last_save = esphome::millis();
  dirty = false;
}
inline bool load() {
  static Save s;
  if (!pref.load(&s) || s.magic != MAGIC || s.version != VERSION) return false;
  int n = 0;
  for (int i = 0; i < 4; i++) {
    HeroRec &r = s.h[i];
    r.name[7] = 0;
    if (r.alive && (r.cls >= NCLS || r.trait >= NTRAIT || r.lvl == 0 || r.lvl > 99 || r.hair > 5 || r.skin > 3 ||
                    r.wpn > MAX_TIER || r.arm > MAX_TIER))
      r.alive = 0;
    n += r.alive;
  }
  if (n == 0 || s.floor == 0) return false;
  for (int i = 0; i < 4; i++) {
    hero[i].r = s.h[i];
    hero[i].r.hp = std::clamp<int>(hero[i].r.hp, 1, maxhp(hero[i].r));
  }
  floor_no = s.floor, max_floor = std::max(s.max_floor, s.floor), room_no = s.room, nrooms = std::clamp<int>(s.nrooms, 4, 12);
  day = std::max<uint16_t>(1, s.day);
  potions = s.potions, bosses = s.bosses, gold = s.gold, fallen = s.fallen, jtotal = s.jtotal;
  memcpy(graves, s.g, sizeof graves);
  memcpy(journal, s.j, sizeof journal);
  for (auto &g : graves) g.name[7] = 0, g.foe[13] = 0;
  for (auto &e : journal) e.t[51] = 0;
  st = s.in_town ? ST_TOWN : ST_WALKIN;
  return true;
}

// ---- backgrounds (drawn into buf with px:: helpers, then copied to bg) ---------------------------
struct Theme {
  uint32_t wall, mortar, floor, accent;
  bool rock;
};
static const Theme THEMES[5] = {{0x6e5c4c, 0x3a3028, 0x4a3e34, 0x5a7a3a, false},
                                {0x5c6272, 0x2e323c, 0x3c404c, 0xd8d0b0, false},
                                {0x5a4a68, 0x2e2438, 0x3a3044, 0x60e0c0, true},
                                {0x5e3428, 0x2a1410, 0x3a2420, 0xff7a24, false},
                                {0x24404a, 0x0e1c22, 0x182a30, 0x80f0ff, true}};
inline uint16_t tcol(uint32_t c) {
  uint16_t v = hex(c);
  if (cycle() > 0) v = mix(v, hex(0x301830), std::min(0.5f, cycle() * 0.18f));
  return v;
}
inline void noise_fill(int x, int y, int w, int h, uint16_t c, int var, uint32_t seed) {
  for (int j = y; j < y + h; j++)
    for (int i = x; i < x + w; i++) {
      uint32_t r = hash(seed + i * 73 + j * 9151);
      put(i, j, shade(c, 256 - var + (int) (r % (2 * var))));
    }
}
inline void glow(int cx, int cy, int r, int add_r, int add_g, int add_b) {
  for (int j = cy - r; j <= cy + r; j++)
    for (int i = cx - r; i <= cx + r; i++) {
      float d = sqrtf((float) ((i - cx) * (i - cx) + (j - cy) * (j - cy))) / r;
      if (d >= 1) continue;
      float k = (1 - d) * (1 - d);
      add_light(i, j, add_r * k, add_g * k, add_b * k);
    }
}
inline void draw_stairs_down(int x) {
  rect(x, 66, 30, 30, hex(0x08060a));
  for (int k = 0; k < 5; k++) {
    uint16_t c = shade(tcol(THEMES[theme()].floor), 200 - k * 34);
    rect(x + k * 3, 74 + k * 5, 30 - k * 3, 2, c);
  }
  rect(x - 2, 64, 34, 2, tcol(THEMES[theme()].mortar));
  rect(x - 2, 64, 2, 32, tcol(THEMES[theme()].mortar));
  rect(x + 30, 64, 2, 32, tcol(THEMES[theme()].mortar));
}
// Built in stages, one per frame, into bg_next (see ensure_bg). Returns true when finished.
inline bool build_room(bool camp, int stage) {
  const Theme &T = THEMES[theme()];
  uint32_t s = room_seed;
  uint16_t wall = tcol(T.wall), mortar = tcol(T.mortar), fl = tcol(T.floor), acc = tcol(T.accent);
  if (stage == 0) rect(0, STRIP, W, SCENE_B - STRIP, 0);
  // wall
  int wy0 = STRIP + (WALL_B - STRIP) * stage / 3, wy1 = STRIP + (WALL_B - STRIP) * (stage + 1) / 3;
  if (stage <= 2 && T.rock) {
    for (int y = wy0; y < wy1; y++)
      for (int x = 0; x < W; x++) {
        float n = sinf(x * 0.21f + (s % 7)) * 0.5f + sinf(y * 0.33f + x * 0.07f) * 0.5f;
        uint32_t r = hash(s + x * 31 + y * 977);
        int k = 210 + (int) (n * 30) + (int) (r % 30);
        if (((x * 7 + y * 3 + (s & 15)) % 23) == 0 && r % 3 == 0) k = 140;
        put(x, y, shade(wall, k));
      }
  } else if (stage <= 2) {
    for (int y = wy0; y < wy1; y++) {
      int row = (y - STRIP) / 7, off = row & 1 ? 7 : 0;
      for (int x = 0; x < W; x++) {
        int bx = (x + off) / 14;
        bool m = (y - STRIP) % 7 == 6 || (x + off) % 14 == 13;
        uint32_t r = hash(s + bx * 131 + row * 7919);
        uint16_t c = m ? mortar : shade(wall, 220 + (int) (r % 50) + ((x + off) % 14 == 0 ? 20 : 0));
        if (!m && (hash(r + x * 3 + y * 5) % 41) == 0) c = shade(c, 170);
        put(x, y, c);
      }
    }
  }
  if (stage <= 1) return false;
  if (stage == 2) {
    // ceiling shadow
    for (int y = STRIP; y < STRIP + 10; y++)
      for (int x = 0; x < W; x++) buf[y * W + x] = shade(buf[y * W + x], 120 + (y - STRIP) * 13);
    return false;
  }
  if (stage == 3) {
  // floor with perspective seams
  for (int y = WALL_B; y < SCENE_B; y++) {
    float d = (y - WALL_B + 2) / (float) (SCENE_B - WALL_B);
    for (int x = 0; x < W; x++) {
      uint32_t r = hash(s * 7 + x * 13 + y * 1009);
      uint16_t c = shade(fl, 150 + (int) (d * 90) + (int) (r % 18));
      float u = (x - 80) / (0.5f + d) + 400;
      if ((int) u % 22 == 0 || (y - WALL_B) == 0 || y == WALL_B + 6 || y == WALL_B + 14) c = shade(fl, 110 + d * 40);
      put(x, y, c);
    }
  }
  hline(0, WALL_B, W, shade(mortar, 160));
  // doorways
  for (int side = 0; side < 2; side++) {
    int x = side ? W - 16 : 0;
    rect(x, 64, 16, WALL_B - 64, hex(0x0a080c));
    rect(side ? x - 2 : x + 16, 60, 2, WALL_B - 60, mortar);
    hline(x, 62, 16, mortar);
    hline(x, 61, 16, shade(wall, 300));
  }
  return false;
  }
  if (stage == 4) {
  // decorations
  int dec = hash(s) % 6;
  int dx = 30 + hash(s + 5) % 90;
  switch (dec) {
    case 0:  // banner
      rect(dx, 20, 12, 22, shade(acc, 160));
      rect(dx + 3, 26, 6, 6, shade(acc, 300));
      for (int k = 0; k < 6; k++) put(dx + k * 2, 42 + (k & 1), shade(acc, 160));
      hline(dx - 1, 19, 14, hex(0x2a2018));
      break;
    case 1:  // chains
      for (int c = 0; c < 2; c++)
        for (int y = STRIP; y < 44 + c * 8; y += 2) put(dx + c * 9, y, hex(0x6a6a70)), put(dx + c * 9 + (y & 2 ? 1 : -1), y + 1, hex(0x4a4a50));
      break;
    case 2:  // cobweb corner
      for (int side = 0; side < 2; side++) {
        int cx = side ? W - 1 : 0, sx = side ? -1 : 1;
        for (int k = 0; k < 4; k++) line(cx, STRIP, cx + sx * (22 - k * 6), STRIP + k * 7, hex(0x9a9aa4));
        for (int ring = 6; ring <= 18; ring += 6)
          for (int a = 0; a <= 12; a++) {
            float t = a / 12.0f * 1.5708f;
            put(cx + sx * (int) (cosf(t) * ring * 1.1f), STRIP + (int) (sinf(t) * ring), hex(0x8a8a94));
          }
      }
      break;
    case 3:  // grate with a sliver of light
      rect(dx, 24, 16, 12, hex(0x101014));
      for (int k = 0; k < 4; k++) vline(dx + 2 + k * 4, 24, 12, hex(0x5a5a60));
      glow(dx + 8, 30, 14, 20, 24, 30);
      break;
    case 4:  // cracks and growth
      for (int k = 0; k < 3; k++) {
        int x0 = 20 + hash(s + k) % 120, y0 = 20 + hash(s + k * 3) % 50;
        for (int t = 0; t < 14; t++) put(x0 + t / 2 + (hash(s + t + k) % 3) - 1, y0 + t, shade(mortar, 120));
      }
      for (int x = 0; x < W; x++)
        if (hash(s + x * 17) % 3 == 0) vline(x, WALL_B - 1 - hash(x + s) % 4, 1 + hash(x + s) % 4, shade(acc, 180));
      break;
    default:  // pillars
      for (int c = 0; c < 2; c++) {
        int x = 40 + c * 70;
        for (int y = STRIP; y < WALL_B; y++)
          for (int i = 0; i < 9; i++) put(x + i, y, shade(wall, 170 + i * 14 - (i > 6 ? 70 : 0)));
        rect(x - 2, WALL_B - 4, 13, 4, shade(wall, 150));
        rect(x - 2, STRIP + 8, 13, 3, shade(wall, 150));
      }
  }
  // theme extras
  int th = theme();
  if (th == 1)
    for (int k = 0; k < 4; k++) {
      int x = 20 + hash(s + k * 11) % 120;
      disc(x, WALL_B + 4 + k % 3 * 4, 1, hex(0xd8d0b0)), put(x + 2, WALL_B + 5 + k % 3 * 4, hex(0xd8d0b0));
    }
  if (th == 2)
    for (int k = 0; k < 6; k++) {
      int x = 10 + hash(s + k * 7) % 140, l = 3 + hash(s + k) % 9;
      for (int y = 0; y < l; y++) hline(x + y / 3, STRIP + y, std::max(1, 4 - y / 3 * 2 + 1), shade(wall, 150));
      put(x + 2, WALL_B + 2 + k % 3, acc), put(x + 3, WALL_B + 1 + k % 3, acc), glow(x + 2, WALL_B + 2, 6, 0, 30, 24);
    }
  if (th == 3)
    for (int k = 0; k < 3; k++) {
      int x = 20 + hash(s + k * 13) % 120;
      for (int t = 0; t < 22; t++) put(x + t, WALL_B + 6 + (int) (sinf(t * 0.6f + k) * 2) + k * 4, acc);
      glow(x + 11, WALL_B + 8 + k * 4, 16, 50, 16, 0);
    }
  if (th == 4)
    for (int k = 0; k < 5; k++) {
      int x = 22 + hash(s + k * 19) % 116, y = 28 + hash(s + k) % 36;
      const uint8_t *g = glyph('A' + hash(s + k * 3) % 26), *g2 = glyph('A' + hash(s + k * 5) % 26);
      for (int r = 0; r < 7; r++)
        for (int c = 0; c < 5; c++)
          if ((g[6 - r] & (1 << c)) && ((g2[r] & (16 >> c)) || r % 3 == 0)) put(x + c, y + r, shade(acc, 90));
      glow(x + 2, y + 3, 8, 0, 18, 22);
    }
  if (room_kind == R_STAIRS || room_kind == R_BOSS) draw_stairs_down(112);
  return false;
  }
  if (stage == 5) {
  // torches with baked warm light
  ntorch_next = 0;
  int tx0 = 26 + hash(s + 1) % 14;
  for (int x = tx0; x < W - 20 && ntorch_next < 3; x += 52 + hash(s + x) % 12) {
    if ((room_kind == R_STAIRS || room_kind == R_BOSS) && x > 104 && x < 146) continue;
    torch_next[ntorch_next++] = x;
    glow(x, torch_y - 2, 34, 70, 40, 6);
    rect(x - 1, torch_y + 2, 3, 6, hex(0x3a2a1c));
    hline(x - 2, torch_y + 1, 5, hex(0x5a4a3a));
  }
  return !camp;
  }
  if (camp) {
    glow(80, FEET - 4, 50, 80, 44, 8);
    for (int k = 0; k < 5; k++) {
      float a = k * 1.256f;
      disc(80 + (int) (cosf(a) * 7), FEET + (int) (sinf(a) * 2), 1, hex(0x6a6a70));
    }
    // bedrolls
    rect(40, FEET - 1, 20, 3, hex(0x6a3a2a));
    rect(100, FEET - 1, 20, 3, hex(0x3a5a6a));
  }
  return true;
}
inline bool build_town(bool dark, int stage) {
  if (stage == 0) {
  rect(0, STRIP, W, SCENE_B - STRIP, 0);
  // sky by hour
  float h = hour + minute / 60.0f;
  uint16_t top, low;
  if (dark) top = hex(0x0a0c20), low = hex(0x1c2040);
  else if (h < 8 || h > 19) top = hex(0x384878), low = hex(0xe89060);
  else top = hex(0x5a9ae0), low = hex(0xb8d8f0);
  for (int y = STRIP; y < 70; y++) hline(0, y, W, mix(top, low, (y - STRIP) / 60.0f));
  if (dark)
    for (int k = 0; k < 30; k++) put(hash(k * 7) % W, STRIP + hash(k * 13) % 50, k % 4 ? hex(0x8890b0) : hex(0xffffff));
  else
    for (int k = 0; k < 3; k++) {
      int cx = 20 + k * 55 + hash(day + k) % 20, cy = 20 + k % 2 * 8;
      for (int i = -10; i <= 10; i++) hline(cx - 10 + abs(i) / 3, cy + (i > 0 ? 1 : 0), 20, hex(0xf4f6fa));
    }
  // far hills
  for (int x = 0; x < W; x++) {
    int y = 58 + (int) (sinf(x * 0.05f) * 4 + sinf(x * 0.13f + 1) * 2);
    vline(x, y, 70 - y, dark ? hex(0x1a2a24) : hex(0x5a8a5a));
  }
  return false;
  }
  if (stage == 1) {
  // houses: dungeon gate (left), inn, shop, graveyard (right)
  uint16_t stone = dark ? hex(0x3a3640) : hex(0x8a8478);
  rect(0, 48, 22, WALL_B - 48, stone);
  rect(4, 64, 14, WALL_B - 64, hex(0x0a080c));
  for (int k = 0; k < 4; k++) rect(k * 6, 44, 4, 4, stone);
  struct Hs {
    int x, w, h;
    uint32_t wall, roof;
    const char *sign;
  } hs[2] = {{30, 46, 40, 0xc8a878, 0x7a3a2a, "INN"}, {82, 36, 34, 0xa8b8c0, 0x3a4a6a, "SHOP"}};
  for (auto &hh : hs) {
    int y0 = WALL_B - hh.h;
    uint16_t wl = dark ? shade(hex(hh.wall), 90) : hex(hh.wall), rf = dark ? shade(hex(hh.roof), 100) : hex(hh.roof);
    rect(hh.x, y0, hh.w, hh.h, wl);
    for (int k = 0; k < 10; k++) hline(hh.x - 3 + k, y0 - 1 - k, hh.w + 6 - 2 * k, rf);
    int dx = hh.x + hh.w / 2 - 4;
    rect(dx, WALL_B - 14, 8, 14, dark ? hex(0x20140c) : hex(0x5a3a22));
    for (int wx = hh.x + 4; wx < hh.x + hh.w - 6; wx += hh.w - 14) {
      rect(wx, y0 + 6, 6, 6, dark ? hex(0xffc860) : hex(0x3a4a5a));
      if (dark) glow(wx + 3, y0 + 9, 12, 60, 40, 0);
    }
    rect(hh.x + hh.w / 2 - text_width(hh.sign) / 2 - 2, y0 + 15, text_width(hh.sign) + 4, 9, hex(0x3a2a1a));
    text(hh.x + hh.w / 2 - text_width(hh.sign) / 2, y0 + 16, hh.sign, hex(0xf0d890));
  }
  // graveyard
  uint16_t fence = dark ? hex(0x2a2a2a) : hex(0x4a4038);
  for (int x = 122; x < W; x += 3) vline(x, WALL_B - 8, 8, fence);
  hline(122, WALL_B - 6, W - 122, fence);
  int ng = std::min<int>(fallen, NG);
  for (int k = 0; k < std::min(ng, 6); k++) {
    int x = 125 + (k % 3) * 11, y = WALL_B - 10 - (k / 3) * 10;
    uint16_t c = dark ? hex(0x5a5a64) : hex(0xa8a8b0);
    rect(x, y - 6, 7, 9, c);
    hline(x + 1, y - 7, 5, c);
    vline(x + 3, y - 5, 4, shade(c, 160)), hline(x + 2, y - 4, 3, shade(c, 160));
  }
  return false;
  }
  // road
  for (int y = WALL_B; y < SCENE_B; y++)
    for (int x = 0; x < W; x++) {
      uint32_t r = hash(x * 13 + y * 1009);
      uint16_t c = dark ? hex(0x2a2a30) : hex(0x9a8a6a);
      put(x, y, shade(c, 200 + (int) (r % 40) + (y - WALL_B) * 2));
    }
  ntorch_next = 0;
  if (dark) torch_next[ntorch_next++] = 26, glow(26, torch_y - 2, 30, 70, 40, 6), rect(25, torch_y + 2, 3, 8, hex(0x3a2a1c));
  return true;
}
// One build stage per frame into bg_next; the finished picture is swapped in, so a frame never
// pays for a whole background.
inline void ensure_bg() {
  int want = st == ST_TOWN ? (night() ? 2 : 1) : st == ST_CAMP ? 3 : 0;
  static int built_hour = -1;
  if (build_stage < 0) {
    if (want == bg_kind && !(want == 1 && built_hour != hour)) return;
    build_stage = 0, build_want = want;
  }
  if (want != build_want) build_stage = 0, build_want = want;  // changed its mind mid-build
  uint16_t *save = buf;
  buf = bg_next;
  bool done = build_want == 0 || build_want == 3 ? build_room(build_want == 3, build_stage)
                                                 : build_town(build_want == 2, build_stage);
  buf = save;
  build_stage++;
  if (!done) return;
  std::swap(bg, bg_next);
  ntorch = ntorch_next;
  memcpy(torch_x, torch_next, sizeof torch_x);
  bg_kind = build_want;
  build_stage = -1;
  built_hour = hour;
}
inline void rebuild_bg() {
  bg_kind = -1;
  build_stage = -1;
}

// ---- sprites ---------------------------------------------------------------------------------------
inline void sprite2(int x, int y, const SpriteDef &sd, const uint16_t *cols, int sc, bool white, int clip_y = 999) {
  for (int j = 0; j < sd.n; j++) {
    const char *row = sd.rows[j];
    for (int i = 0; row[i]; i++) {
      char ch = row[i];
      int k = ch == 'a' ? 0 : ch == 'b' ? 1 : ch == 'c' ? 2 : ch == 'e' ? 3 : ch == 'w' ? 4 : -1;
      if (k < 0) continue;
      if (y + j * sc >= clip_y) continue;
      rect(x + i * sc, y + j * sc, sc, sc, white ? 0xFFFF : cols[k]);
    }
  }
}
inline int sprite_w(const SpriteDef &sd) { return strlen(sd.rows[0]); }
inline void draw_mon(Mon &m) {
  if (!m.alive && m.fade <= 0) return;
  const MonType &T = MT[m.type];
  const SpriteDef &sd = SPR[T.shape];
  int sc = m.boss ? 2 : 1;
  uint16_t cols[5] = {hex(T.a), hex(T.b), hex(T.c), hex(T.e), hex(0xf8f8f0)};
  if (m.boss) cols[0] = mix(cols[0], hex(0xff4060), 0.25f);
  if (!m.alive) {  // fading out: sink and darken
    for (auto &c : cols) c = shade(c, 40 + m.fade * 6);
  }
  int w = sprite_w(sd) * sc, h = sd.n * sc;
  int bob = T.flies ? (int) (sinf(frame_no * 0.15f + m.x) * 2) - 8 : ((frame_no / 10 + (int) m.x) % 2);
  int x = (int) m.x - w / 2 - m.lunge, y = FEET - h + bob + (m.alive ? 0 : (30 - m.fade) / 3);
  // shadow
  for (int i = -w / 2 + 1; i < w / 2; i++) put((int) m.x + i, FEET + 1, shade(get((int) m.x + i, FEET + 1), 150));
  sprite2(x, y, sd, cols, sc, m.flash > 0 && (m.flash / 2) % 2 == 0, m.alive ? 999 : FEET + 1);
  if (m.boss && m.alive)  // crown
    for (int k = 0; k < 5; k++) vline(x + w / 2 - 5 + k * 2, y - 3 + (k & 1), 3 - (k & 1), hex(0xffd040));
  if (m.alive && m.hp < m.maxhp) {
    int bw = std::max(8, w - 2);
    hline((int) m.x - bw / 2, y - 4, bw, hex(0x401010));
    hline((int) m.x - bw / 2, y - 4, std::max(1, bw * m.hp / m.maxhp), hex(0xe04040));
  }
}

// Hero: 9 px wide, 15 tall, feet at (x, y). Drawn procedurally per class.
inline void draw_hero(const Hero &h, int x, int y) {
  const HeroRec &r = h.r;
  bool wh = h.flash > 0 && (h.flash / 2) % 2 == 0;
  auto C = [&](uint32_t c) { return wh ? (uint16_t) 0xFFFF : hex(c); };
  uint16_t skin = C(SKIN[r.skin]), hair = C(HAIR[r.hair]), tun = C(CLS_COL[r.cls]);
  uint16_t dark = wh ? 0xFFFF : shade(hex(CLS_COL[r.cls]), 150), boot = C(0x34261c), metal = C(0xb8bcc8), wood = C(0x7a5430);
  int f = h.face;
  auto P = [&](int dx, int dy, uint16_t c) { put(x + f * dx, y - 15 + dy, c); };
  auto R = [&](int dx0, int dx1, int dy0, int dy1, uint16_t c) {
    for (int j = dy0; j <= dy1; j++)
      for (int i = dx0; i <= dx1; i++) P(i, j, c);
  };
  if (h.pose == P_DOWN || h.pose == P_SLEEP) {  // lying on the floor, head to the left
    int yy = y - 2;
    for (int i = -6; i <= 6; i++) put(x + i, yy + 2, shade(get(x + i, yy + 2), 150));
    for (int i = -3; i <= 4; i++) put(x + i, yy, tun), put(x + i, yy + 1, tun);
    put(x + 5, yy + 1, boot), put(x + 6, yy + 1, boot), put(x + 5, yy, boot), put(x + 6, yy, boot);
    for (int i = -7; i <= -4; i++) put(x + i, yy - 1, skin), put(x + i, yy, skin), put(x + i, yy + 1, skin);
    put(x - 7, yy - 1, hair), put(x - 6, yy - 1, hair), put(x - 7, yy, hair);
    if (h.pose == P_DOWN) put(x - 5, yy, hex(0x200000)), put(x - 6, yy + 1, wh ? 0xFFFF : hex(0xc02020));
    return;
  }
  int bob = (h.pose == P_STAND && (frame_no / 12 + (int) h.x) % 4 == 0) ? 1 : 0;
  bool walking = h.pose == P_WALK || h.pose == P_RUN;
  int leg = walking ? (frame_no / (h.pose == P_RUN ? 2 : 4)) % 4 : 0;
  int sit = h.pose == P_SIT || h.pose == P_KNEEL ? 3 : 0;
  // shadow
  for (int i = -4; i <= 4; i++) put(x + i, y + 1, shade(get(x + i, y + 1), 150));
  // legs
  if (sit) {
    R(-2, 3, 13, 14, boot);
  } else {
    int a = leg == 1 ? -1 : leg == 3 ? 1 : 0;
    R(-2 + a, -1 + a, 12, 14, boot);
    R(1 - a, 2 - a, 12, 14, boot);
  }
  y += sit;
  if (bob) y += 1;
  // torso (mages and clerics wear robes to the knee)
  bool robe = r.cls == MAGE || r.cls == CLERIC;
  R(-3, 3, 7, robe && !sit ? 12 : 11, tun);
  R(-3, 3, 10, 10, robe ? C(0xd0a040) : C(0x5a3a1e));
  if (r.cls == CLERIC) R(0, 0, 7, 9, C(0xd0a040));
  R(-4, -4, 7, 10, dark), R(4, 4, 7, 9, dark);
  P(4, 10, skin), P(-4, 11, skin);
  // head
  R(-2, 2, 2, 6, skin);
  R(-2, 2, 1, 1, hair), R(-3, -2, 2, 4, hair);
  P(1, 4, C(0x1a1010)), P(2, 4, C(0x1a1010));
  if (r.trait == GLOOMY || h.r.hp < maxhp(r) / 4) P(1, 3, hair);
  switch (r.cls) {
    case FIGHTER:
      R(-3, 2, 0, 2, metal), R(-3, -3, 3, 5, metal), P(2, 3, metal), P(-1, -1, C(0xd04040)), P(0, -1, C(0xd04040));
      break;
    case MAGE:
      R(-4, 4, 1, 1, tun);
      R(-2, 2, 0, 0, tun), R(-1, 1, -1, -1, tun), R(-1, 0, -2, -2, tun), P(-2, -3, tun), P(-3, -4, tun);
      P(0, -1, C(0xffd040));
      break;
    case CLERIC: R(-3, 2, 0, 1, tun), R(-3, -3, 2, 6, tun), P(0, 0, C(0xd0a040)); break;
    case ROGUE: R(-3, 2, 0, 2, dark), R(-3, -3, 3, 6, dark), R(-1, 2, 5, 5, dark); break;
    case RANGER:
      R(-3, 2, 0, 1, tun), R(-3, -3, 2, 5, tun), P(-4, -1, C(0xe04030)), P(-5, -2, C(0xe04030)), P(-3, 0, C(0xe04030));
      break;
  }
  // weapon
  bool atk = h.pose == P_ATTACK, cast = h.pose == P_CAST;
  switch (r.cls) {
    case FIGHTER: {
      uint16_t bl = r.wpn >= 2 ? C(0xa0e0ff) : metal;
      if (atk) R(5, 11, 9, 9, bl), P(4, 8, wood), P(4, 10, wood);
      else R(5, 5, 2, 9, bl), R(4, 6, 10, 10, wood);
      R(-6, -4, 7, 12, C(r.arm >= 2 ? 0xd0a040 : 0x8a5a3a)), P(-5, 9, C(0xd04040));
      break;
    }
    case ROGUE:
      if (atk) R(5, 8, 9, 9, metal);
      else R(5, 5, 7, 10, metal);
      break;
    case MAGE: {
      int top = cast ? -3 : 0;
      R(5, 5, top + 1, 14, wood);
      uint16_t orb = r.wpn >= 2 ? C(0xff7030) : C(0x60c0ff);
      R(4, 6, top - 1, top, orb);
      if (cast) P(5, top - 2, 0xFFFF);
      break;
    }
    case CLERIC:
      if (atk) R(5, 9, 9, 9, wood), R(9, 10, 8, 10, metal);
      else R(5, 5, 6, 11, wood), R(4, 6, 4, 5, metal);
      break;
    case RANGER: {
      int bx = atk ? 6 : 5;
      for (int k = 0; k < 9; k++) P(bx + (k > 1 && k < 7 ? 1 : 0) + (k > 2 && k < 6 ? 1 : 0), 4 + k, wood);
      R(bx, bx, 4, 12, C(0xe0e0d0));
      if (atk) R(bx - 3, bx + 2, 8, 8, C(0xc0a070));
      break;
    }
  }
  if (h.pose == P_DRINK) R(3, 4, 4, 6, C(0xff4a6a));
}

// ---- rooms ------------------------------------------------------------------------------------------
inline bool ambush = false;
inline void spawn_monsters(bool boss) {
  int th = theme();
  nmon = 0;
  ambush = false;
  int f = floor_no;
  if (boss) {
    Mon &m = mon[0];
    m.type = BOSS_TYPE[th];
    m.boss = true;
    m.lvl = f;
    snprintf(boss_name, sizeof boss_name, "%s%s", cycle() ? "ELDER " : "", BOSS_NAME[th]);
    nmon = 1;
    // a boss brings one minion
    if (f >= 10) {
      Mon &n = mon[1];
      n = {};
      n.type = th * 4 + rnd() % 4;
      n.boss = false;
      n.lvl = f;
      nmon = 2;
    }
  } else {
    int n = 1 + rnd() % 3 + (f > 6 && rnd() % 3 == 0 ? 1 : 0);
    ambush = f >= 3 && rnd() % 100 < 9;  // a nastier pack that strikes first
    if (ambush) n = 3 + rnd() % 2;
    int pick = th * 4 + rnd() % 4;
    for (int k = 0; k < n; k++) {
      mon[k] = {};
      mon[k].type = rnd() % 3 ? pick : th * 4 + rnd() % 4;
      mon[k].lvl = f + (ambush ? 3 : 0);
    }
    nmon = n;
  }
  for (int k = 0; k < nmon; k++) {
    Mon &m = mon[k];
    const MonType &T = MT[m.type];
    int lf = m.lvl;
    float hp = (8 + 7.0f * lf + 0.02f * lf * lf) * T.hpm, at = (3 + 1.2f * lf) * T.atkm;
    if (m.boss) hp *= 4.0f, at *= 1.4f;
    m.hp = m.maxhp = std::max(3, (int) hp);
    m.atk = std::max(1, (int) at);
    m.def = f / 3;
    m.alive = 1;
    m.flash = m.lunge = 0;
    m.fade = 30;
  }
  if (boss) {
    mon[0].x = 124;
    if (nmon > 1) mon[1].x = 96;
  } else
    for (int k = 0; k < nmon; k++) mon[k].x = 98 + k * 16 + (nmon < 3 ? 8 : 0);
}
inline void new_room() {
  room_seed = rnd();
  chest_open = trap_sprung = shrine_used = false;
  banter_a = banter_b = -1;
  nmon = 0;
  look_phase = 0;
  bool last = room_no + 1 >= nrooms;
  if (last) room_kind = floor_no % 5 == 0 ? R_BOSS : R_STAIRS;
  else {
    int r = rnd() % 100;
    room_kind = r < 46 ? R_FIGHT : r < 58 ? R_CHEST : r < 66 ? R_TRAP : r < 73 ? R_SHRINE : r < 88 ? R_BANTER : R_EMPTY;
    if (room_no == 0 && room_kind == R_TRAP) room_kind = R_EMPTY;
  }
  rebuild_bg();
  for (auto &h : hero) h.fled = h.down = false, h.pose = P_WALK;
  place_formation(64, true);
}
inline void enter(State s, int len = 0) {
  st = s;
  st_t = 0;
  st_len = len;
}

// ---- fighting -----------------------------------------------------------------------------------------
inline void build_order(bool foes_first = false) {
  norder = 0;
  int hs[4], nh = 0, ms[4], nm = 0;
  for (int i = 0; i < 4; i++)
    if (active(hero[i])) hs[nh++] = i;
  for (int k = 0; k < nmon; k++)
    if (mon[k].alive) ms[nm++] = 4 + k;
  for (int k = nh - 1; k > 0; k--) std::swap(hs[k], hs[rnd() % (k + 1)]);
  for (int k = nm - 1; k > 0; k--) std::swap(ms[k], ms[rnd() % (k + 1)]);
  int a = 0, b = 0;
  bool heroes_first = !foes_first && rnd() % 3 != 0;
  while (a < nh || b < nm) {
    if ((heroes_first || b >= nm) && a < nh) order[norder++] = hs[a++];
    if (b < nm) order[norder++] = ms[b++];
    if (!heroes_first && a < nh) order[norder++] = hs[a++];
  }
  opos = 0;
}
inline int front_mon() {
  int best = -1;
  for (int k = 0; k < nmon; k++)
    if (mon[k].alive && (best < 0 || mon[k].x < mon[best].x)) best = k;
  return best;
}
inline int weakest_mon() {
  int best = -1;
  for (int k = 0; k < nmon; k++)
    if (mon[k].alive && (best < 0 || mon[k].hp < mon[best].hp)) best = k;
  return best;
}
inline int most_hurt(bool include_down, float below = 2.0f, int skip = -1) {
  int best = -1;
  float bf = below;
  for (int i = 0; i < 4; i++) {
    Hero &h = hero[i];
    if (!h.r.alive || h.fled || i == skip || (h.down && !include_down)) continue;
    float f = h.down ? -1 : hpf(h);
    if (f < bf) bf = f, best = i;
  }
  return best;
}
inline int pick_hero_target() {
  int w[4], tot = 0;
  for (int i = 0; i < 4; i++) {
    Hero &h = hero[i];
    w[i] = 0;
    if (!active(h)) continue;
    w[i] = h.r.cls == FIGHTER ? 6 : CLS_FRONT[h.r.cls] >= 3 ? 2 : 3;
    if (h.r.trait == BRAVE) w[i] += 2;
    tot += w[i];
  }
  if (!tot) return -1;
  int r = rnd() % tot;
  for (int i = 0; i < 4; i++) {
    if (r < w[i]) return i;
    r -= w[i];
  }
  return -1;
}
inline int roll_dmg(int atk, int def) { return std::max(1, (int) (atk * frange(0.8f, 1.2f)) - def / 2); }

inline void next_turn() {
  turn.live = false;
  for (int guard = 0; guard < 20; guard++) {
    if (opos >= norder) build_order();
    if (norder == 0) return;
    int a = order[opos++];
    if (a < 4 && !active(hero[a])) continue;
    if (a >= 4 && !mon[a - 4].alive) continue;
    turn = {};
    turn.actor = a;
    turn.live = true;
    if (a < 4) {
      Hero &h = hero[a];
      HeroRec &r = h.r;
      int ally = most_hurt(true, 0.55f, -1);
      if (r.trait == COWARD && hpf(h) < 0.4f && rnd() % 100 < 45) {
        turn.kind = TK_FLEE;
      } else if (hpf(h) < 0.3f && potions > 0) {
        turn.kind = TK_POTION, turn.target = a;
      } else if (r.trait == KIND && potions > 0 && (ally = most_hurt(true, 0.3f, a)) >= 0) {
        turn.kind = TK_POTION, turn.target = ally;
      } else if (r.cls == CLERIC && (ally = most_hurt(true, 0.55f)) >= 0) {
        turn.kind = TK_HEAL, turn.target = ally;
        turn.dmg = 8 + (int) (r.lvl * 3.2f) + r.wpn * 3;
      } else {
        int t = r.cls == ROGUE ? weakest_mon() : front_mon();
        if (r.cls == RANGER || r.cls == MAGE) t = rnd() % 2 ? weakest_mon() : front_mon();
        turn.target = t;
        int atk = attack(r) * (h.rage > 0 ? 3 : 2) / 2;
        int crit = r.cls == ROGUE ? 30 : r.cls == RANGER ? 15 : 6;
        turn.crit = (int) (rnd() % 100) < crit;
        turn.dmg = roll_dmg(atk, mon[t].def) * (turn.crit ? 2 : 1);
        turn.kind = r.cls == MAGE ? (rnd() % 100 < 40 && nmon > 1 ? TK_AOE : TK_SPELL) : r.cls == RANGER ? TK_SHOOT : TK_MELEE;
        if (turn.kind == TK_AOE) turn.dmg = std::max(1, turn.dmg * 3 / 5);
      }
    } else {
      Mon &m = mon[a - 4];
      turn.target = pick_hero_target();
      if (turn.target < 0) return;
      const MonType &T = MT[m.type];
      if (m.boss && rnd() % 100 < 20) {
        turn.kind = TK_M_SLAM;
        turn.dmg = m.atk * 3 / 5;
      } else {
        turn.kind = T.ranged ? TK_M_SHOOT : TK_M_MELEE;
        turn.dmg = roll_dmg(m.atk, defence(hero[turn.target].r));
      }
    }
    return;
  }
}
inline void hurt_hero(int i, int dmg, int foe_type) {
  Hero &h = hero[i];
  if (!active(h)) return;
  h.r.hp -= dmg;
  h.flash = 10;
  char s[8];
  snprintf(s, sizeof s, "%d", dmg);
  float_text(h.x - 3, FEET - 22, s, hex(0xff5040));
  last_hurt_foe = foe_type;
  if (h.r.hp <= 0) {
    h.r.hp = 0;
    h.down = true;
    h.pose = P_DOWN;
    int fr = friend_of(i);
    if (fr >= 0 && active(hero[fr]) && hero[fr].rage == 0) {
      hero[fr].rage = 6;
      set_icon(fr, 2, 80);
      jlog("%s FALLS. %s FIGHTS ON IN A FURY.", N(i), N(fr));
    }
    int rv = rival_of(i);
    if (rv >= 0 && active(hero[rv]) && rnd() % 3 == 0) set_icon(rv, 3, 60);
  }
}
inline void heal_hero(int i, int amt) {
  Hero &h = hero[i];
  if (!h.r.alive) return;
  if (h.down) h.down = false, h.pose = P_STAND, h.r.hp = 0;
  h.r.hp = std::min(maxhp(h.r), h.r.hp + amt);
  char s[8];
  snprintf(s, sizeof s, "+%d", amt);
  float_text(h.x - 4, FEET - 22, s, hex(0x60f070));
  burst(h.x, FEET - 8, hex(0x80ff90), 6, 0.6f);
}
inline void hurt_mon(int k, int dmg, int by, bool crit) {
  Mon &m = mon[k];
  if (!m.alive) return;
  m.hp -= dmg;
  m.flash = 10;
  char s[8];
  snprintf(s, sizeof s, crit ? "%d!" : "%d", dmg);
  float_text(m.x - 4, FEET - (m.boss ? 40 : 24), s, crit ? hex(0xffe040) : 0xFFFF);
  if (m.hp <= 0) {
    m.hp = 0;
    m.alive = 0;
    m.fade = 30;
    burst(m.x, FEET - 6, hex(MT[m.type].a), 8);
    if (by >= 0) {
      hero[by].r.kills++;
      if (m.boss) jlog("%s SLAYS THE %s!", N(by), boss_name);
    }
  }
}
inline void apply_turn() {
  int a = turn.actor;
  switch (turn.kind) {
    case TK_MELEE:
    case TK_SHOOT:
    case TK_SPELL:
      if (mon[turn.target].alive) hurt_mon(turn.target, turn.dmg, a, turn.crit);
      else if (front_mon() >= 0) hurt_mon(front_mon(), turn.dmg, a, turn.crit);
      if (hero[a].rage > 0) hero[a].rage--;
      break;
    case TK_AOE:
      for (int k = 0; k < nmon; k++)
        if (mon[k].alive) hurt_mon(k, std::max(1, turn.dmg - mon[k].def / 2), a, false), burst(mon[k].x, FEET - 8, hex(0xff8030), 5);
      break;
    case TK_HEAL: {
      int t = turn.target;
      bool was_down = hero[t].down;
      heal_hero(t, turn.dmg);
      if (was_down) {
        relate(a, t, 6);
        if (hero[t].r.rel[a] < -20) {
          relate(a, t, 20);
          jlog("%s RAISES %s. OLD GRUDGES SOFTEN.", N(a), N(t));
        }
      }
      break;
    }
    case TK_POTION: {
      if (potions == 0) break;
      potions--;
      int t = turn.target;
      heal_hero(t, maxhp(hero[t].r) / 2);
      if (t != a) {
        relate(a, t, 8);
        set_icon(t, 1, 60);
        if (rnd() % 3 == 0) jlog("%s GIVES %s THE LAST GOOD POTION.", N(a), N(t));
      }
      break;
    }
    case TK_FLEE: {
      Hero &h = hero[a];
      h.fled = true;
      h.pose = P_RUN;
      h.face = -1;
      h.tx = -30;
      int w = other_alive(a);
      relate(a, w, -10);
      for (int j = 0; j < 4; j++)
        if (j != a) hero[j].r.rel[a] = std::max(-100, hero[j].r.rel[a] - 4);
      jlog("%s TURNS AND RUNS!", N(a));
      break;
    }
    case TK_M_MELEE:
    case TK_M_SHOOT:
      hurt_hero(turn.target, turn.dmg, mon[a - 4].type);
      break;
    case TK_M_SLAM:
      for (int i = 0; i < 4; i++)
        if (active(hero[i])) hurt_hero(i, roll_dmg(turn.dmg, defence(hero[i].r)), mon[a - 4].type);
      burst(mon[a - 4].x - 20, FEET, hex(0xa09080), 10);
      break;
  }
}
inline void start_fight(bool boss) {
  spawn_monsters(boss);
  for (auto &h : hero) h.in_fight = h.r.alive, h.rage = 0;
  build_order(ambush);
  next_turn();
  enter(ST_FIGHT);
  if (boss) jlog("THE %s BARS THE STAIRS.", boss_name);
  if (ambush) jlog("AMBUSH! %d %sS FALL ON THE BAND.", nmon, MT[mon[0].type].name);
}
inline bool party_beaten() {
  for (auto &h : hero)
    if (active(h)) return false;
  return true;
}
inline bool foes_beaten() {
  for (int k = 0; k < nmon; k++)
    if (mon[k].alive) return false;
  return true;
}
inline void level_check(int i) {
  HeroRec &r = hero[i].r;
  while (r.xp >= xp_need(r.lvl) && r.lvl < 99) {
    r.xp -= xp_need(r.lvl);
    r.lvl++;
    r.hp = std::min(maxhp(r), r.hp + HPL[r.cls] + 4);
    float_text(hero[i].x - 7, FEET - 30, "LV UP", hex(0xffe060));
    if (r.lvl % 5 == 0 || rnd() % 3 == 0) jlog("%s REACHES LEVEL %d.", N(i), r.lvl);
  }
}
inline void pocket(int amount, const char *what) {
  int g = find_trait(GREEDY);
  if (g < 0 || hero[g].down || rnd() % 100 >= 35) {
    gold += amount;
    return;
  }
  int take = std::max(1, amount * irange(20, 45) / 100);
  gold += amount - take;
  hero[g].r.stash += take;
  int w = other_alive(g);
  if (w >= 0 && rnd() % 100 < 25) {
    relate(g, w, -14);
    set_icon(w, 3, 70);
    jlog("%s CATCHES %s POCKETING %s.", N(w), N(g), what);
  } else if (rnd() % 4 == 0) {
    jlog("%s QUIETLY POCKETS %d GOLD.", N(g), take);
  }
}

inline void town_arrive();
// After a fight: rewards, the fallen, and whether to head home.
inline void resolve_fight() {
  bool won = foes_beaten();
  int present = 0;
  for (auto &h : hero)
    if (h.r.alive && h.in_fight && !h.fled && !h.down) present++;
  if (won) {
    uint32_t xp = 0, g = 0;
    bool boss = false;
    for (int k = 0; k < nmon; k++) {
      xp += (3 + 2 * mon[k].lvl) * (mon[k].boss ? 6 : 1);
      g += (2 + 1.5f * mon[k].lvl) * (mon[k].boss ? 8 : 1) * frange(0.6f, 1.4f);
      boss |= mon[k].boss;
    }
    for (int i = 0; i < 4; i++) {
      Hero &h = hero[i];
      if (!h.r.alive || h.fled || !h.in_fight) continue;
      h.r.xp += xp / std::max(1, present) / (h.down ? 2 : 1);
      level_check(i);
    }
    char what[12];
    snprintf(what, sizeof what, "%u GOLD", (unsigned) g);
    pocket(g, what);
    char s[10];
    snprintf(s, sizeof s, "+%uG", (unsigned) g);
    float_text(112, FEET - 30, s, hex(0xffd040));
    burst(112, FEET - 6, hex(0xffd040), 10, 1.4f);
    if (boss) {
      bosses++;
      want_town = true;
      floor_no++;
      room_no = 0;
      if (floor_no > max_floor) max_floor = floor_no;
      if (rnd() % 2) potions = std::min(9, potions + 1);
    } else if (nmon >= 3 && rnd() % 5 == 0) {
      int best = 0;
      for (int i = 1; i < 4; i++)
        if (hero[i].r.alive && hero[i].r.kills > hero[best].r.kills) best = i;
      if (hero[best].r.alive) jlog("%s CLEARS A ROOM OF %sS.", N(best), MT[mon[0].type].name);
    }
  }
  // the downed: get up, or not
  bool cleric_up = false;
  int cl = find_cls(CLERIC);
  if (cl >= 0 && active(hero[cl])) cleric_up = true;
  wipe = !won;
  int died = 0;
  for (int i = 0; i < 4; i++) {
    Hero &h = hero[i];
    if (!h.r.alive || !h.down) continue;
    int p = wipe ? 30 : cleric_up ? 22 : 38;
    if (h.r.lvl <= 2 && floor_no <= 2) p /= 2;
    if ((int) (rnd() % 100) < p) {
      Grave &g = graves[fallen % NG];
      memset(&g, 0, sizeof g);
      memcpy(g.name, h.r.name, 8);
      g.cls = h.r.cls, g.lvl = h.r.lvl, g.trait = h.r.trait, g.floor = floor_no, g.day = day;
      snprintf(g.foe, sizeof g.foe, "%s", MT[last_hurt_foe].name);
      pending_memorial = fallen % NG;
      fallen++;
      h.r.alive = 0;
      died++;
      cairn_x = h.x;
      jlog("%s THE %s FALLS ON FLOOR %d.", N(i), CLS_NAME[h.r.cls], floor_no);
      int fr = friend_of(i);
      if (fr >= 0) jlog("%s WEEPS FOR %s.", N(fr), N(i));
      int c = find_trait(COWARD);
      if (c >= 0 && hero[c].fled) {
        for (int j = 0; j < 4; j++)
          if (j != c) relate(c, j, -12);
        jlog("%s RAN WHILE %s DIED.", N(c), N(i));
      }
    } else {
      h.down = false;
      h.r.hp = std::max(1, maxhp(h.r) / 8);
      h.pose = P_STAND;
      if (rnd() % 2) jlog("%s STAGGERS BACK UP.", N(i));
    }
  }
  if (alive_count() == 0) {
    jlog("THE WHOLE BAND IS LOST ON FLOOR %d.", floor_no);
    int lv = 1;
    for (int k = 0; k < std::min<int>(fallen, 4); k++) lv += graves[(fallen - 1 - k) % NG].lvl;
    lv = std::max(1, lv * 2 / 3 / 4);
    floor_no = std::max(1, std::min<int>(lv + 1, ((floor_no - 1) / 5) * 5 + 1 - 5));
    new_party(lv);
    potions = 3;
    gold = std::max<uint32_t>(gold / 2, 30);
    want_town = false;
    jlog("A NEW BAND GATHERS IN TOWN.");
    town_arrive();
    return;
  }
  for (auto &h : hero)
    if (h.fled && h.r.alive) {
      h.fled = false, h.pose = P_WALK, h.face = 1;
      if (rnd() % 2) jlog("%s SLINKS BACK IN.", h.r.name);
    }
  if (died || wipe) want_town = true;
  float tot = 0, mx = 0;
  for (auto &h : hero)
    if (h.r.alive) tot += h.r.hp, mx += maxhp(h.r);
  if (mx > 0 && tot / mx < 0.35f && potions == 0) {
    want_town = true;
    jlog("BATTERED AND OUT OF POTIONS, THE BAND TURNS BACK.");
  }
  if (wipe && alive_count()) jlog("THE SURVIVORS DRAG THEMSELVES OUT.");
  if (died) enter(ST_MOURN, 220);
  else enter(ST_AFTER, 40);
}

// ---- small story beats ------------------------------------------------------------------------------
static const char *const TOPICS[] = {"THE MAP", "WHO LEADS", "THE LAST POTION", "SNORING", "THE GOLD SPLIT",
                                     "THE WAY DOWN", "A STOLEN SAUSAGE", "WHO SCOUTS NEXT"};
inline void banter() {
  int a = -1, b = -1, roll = rnd() % 100;
  if (roll < 30)
    for (int i = 0; i < 4 && a < 0; i++)
      if (hero[i].r.alive && rival_of(i) >= 0 && rnd() % 2) a = i, b = rival_of(i);
  if (a >= 0 && hero[a].r.rel[b] < -70 && rnd() % 4 == 0) {
    relate(a, b, 45);
    set_icon(a, 1), set_icon(b, 1);
    jlog("%s AND %s FINALLY SHAKE HANDS.", N(a), N(b));
    return;
  }
  if (a >= 0) {
    relate(a, b, -5);
    set_icon(a, 3), set_icon(b, 3);
    banter_a = a, banter_b = b;
    if (rnd() % 4 == 0 && hero[a].r.rel[b] < -70) jlog("%s AND %s BRAWL OVER %s.", N(a), N(b), TOPICS[rnd() % 8]);
    else jlog("%s AND %s ARGUE ABOUT %s.", N(a), N(b), TOPICS[rnd() % 8]);
    return;
  }
  if (roll >= 30 && roll < 55)
    for (int i = 0; i < 4 && a < 0; i++)
      if (hero[i].r.alive && friend_of(i) >= 0 && rnd() % 2) a = i, b = friend_of(i);
  if (a >= 0) {
    relate(a, b, 3);
    set_icon(a, 1), set_icon(b, 1);
    banter_a = a, banter_b = b;
    static const char *const F[] = {"%s SHARES BREAD WITH %s.", "%s AND %s LAUGH AT AN OLD JOKE.", "%s MENDS A BOOT FOR %s.",
                                    "%s TEACHES %s A SONG.", "%s WATCHES %s'S BACK."};
    jlog(F[rnd() % 5], N(a), N(b));
    return;
  }
  a = other_alive(-1);
  if (a < 0) return;
  b = other_alive(a);
  set_icon(a, 4);
  switch (hero[a].r.trait) {
    case BRAVE: jlog("%s SCOUTS AHEAD ALONE.", N(a)); break;
    case COWARD: jlog("%s JUMPS AT A SHADOW.", N(a)); break;
    case GREEDY:
      hero[a].r.stash += 3 + floor_no;
      jlog("%s PRIES A GEM OUT OF THE WALL.", N(a));
      break;
    case KIND:
      if (b >= 0) relate(a, b, 6), jlog("%s BANDAGES %s'S SCRAPES.", N(a), N(b)), heal_hero(b, maxhp(hero[b].r) / 6);
      break;
    case GRUMPY:
      if (b >= 0) relate(a, b, -4);
      jlog("%s COMPLAINS ABOUT THE DAMP.", N(a));
      break;
    case VAIN: jlog("%s ADMIRES THEIR REFLECTION IN A PUDDLE.", N(a)); break;
    case CHEERY:
      for (int j = 0; j < 4; j++)
        if (j != a && hero[j].r.alive) relate(a, j, 2);
      jlog("%s HUMS AND EVERYONE FEELS BETTER.", N(a));
      break;
    case GLOOMY: jlog("%s SAYS THEY ARE ALL DOOMED.", N(a)); break;
  }
  if (b >= 0 && rnd() % 4 == 0) {
    relate(a, b, 5);
    jlog("%s AND %s SWAP STORIES OF HOME.", N(a), N(b));
  }
}
inline void camp_beat() {
  int a = other_alive(-1);
  if (a < 0) return;
  int b = other_alive(a);
  int r = rival_of(a);
  if (r >= 0 && rnd() % 2) {
    static const char *const RV[] = {"%s AND %s SLEEP BACK TO BACK, NOT SPEAKING.", "%s MUTTERS ABOUT %s BY THE FIRE.",
                                     "%s MOVES A BEDROLL AWAY FROM %s.", "%s AND %s BICKER HALF THE NIGHT."};
    jlog(RV[rnd() % 4], N(a), N(r));
    if (rnd() % 3 == 0) {
      relate(a, r, 10);
      jlog("BY MORNING %s AND %s ARE TALKING AGAIN.", N(a), N(r));
    }
    return;
  }
  static const char *const C1[] = {"%s TELLS A GHOST STORY.", "%s CAN'T SLEEP.", "%s TALKS IN THEIR SLEEP.",
                                   "%s COUNTS THE COINS TWICE.", "%s SHARPENS A BLADE BY THE FIRE."};
  static const char *const C2[] = {"%s AND %s TAKE THE WATCH TOGETHER.", "%s STEALS %s'S BLANKET.",
                                   "%s SNORES. %s THROWS A BOOT."};
  if (b >= 0 && rnd() % 2) {
    int k = rnd() % 3;
    relate(a, b, k == 0 ? 6 : -3);
    jlog(C2[k], N(a), N(b));
  } else {
    jlog(C1[rnd() % 5], N(a));
  }
}

// ---- town ------------------------------------------------------------------------------------------
inline void town_arrive() {
  enter(ST_TOWN);
  nmon = 0;
  proj.live = false;
  town_phase = 0;
  recruit = -1;
  rebuild_bg();
  int idx = 0;
  for (auto &h : hero)
    if (h.r.alive) {
      h.x = 10 - idx * 14, h.tx = 82 - idx * 14, h.pose = P_WALK, h.face = 1, h.down = h.fled = false;
      idx++;
    }
}
inline void town_shop() {
  int heal_cost = 6 * floor_no;
  for (auto &h : hero)
    if (h.r.alive) h.r.hp = maxhp(h.r);
  gold -= std::min<uint32_t>(gold, heal_cost);
  int pc = 8 + floor_no;
  int bought = 0;
  while (potions < 4 && gold >= (uint32_t) pc) gold -= pc, potions++, bought++;
  if (bought) jlog("THE BAND BUYS %d POTION%s.", bought, bought > 1 ? "S" : "");
  // one gear upgrade per visit, for whoever has the worst
  for (int pass = 0; pass < 2; pass++) {
    int best = -1, tier = 9;
    bool arm = pass == 1;
    for (int i = 0; i < 4; i++) {
      HeroRec &r = hero[i].r;
      int t = arm ? r.arm : r.wpn;
      if (r.alive && t < MAX_TIER && t < tier) tier = t, best = i;
    }
    if (best < 0) continue;
    uint32_t cost = 60 * (tier + 1) * (tier + 1);
    if (gold < cost + 20) continue;
    gold -= cost;
    HeroRec &r = hero[best].r;
    if (arm) r.arm++, jlog("%s BUYS BETTER ARMOR.", r.name);
    else r.wpn++, jlog("%s BUYS A %s %s.", r.name, TIER_NAME[r.wpn], WPN_NOUN[r.cls]);
    if (r.trait == VAIN) jlog("%s WILL NOT STOP SHOWING IT OFF.", r.name);
  }
  if (gold > 3000 && rnd() % 2) {
    uint32_t spent = gold / 3;
    gold -= spent;
    static const char *const P[] = {"THE BAND THROWS A FEAST AT THE INN.", "THE BAND PAYS FOR A NEW TOWN WELL.",
                                    "THE BAND BUYS A ROUND FOR THE WHOLE TOWN.", "THE BAND HIRES A BARD TO SING OF THEM."};
    jlog("%s", P[rnd() % 4]);
  }
  // the greedy one spends the stash
  int g = find_trait(GREEDY);
  if (g >= 0 && hero[g].r.stash > 30) {
    HeroRec &r = hero[g].r;
    uint32_t cost = 40 * (r.wpn + 1) * (r.wpn + 1);
    if (r.wpn < MAX_TIER && r.stash >= cost) {
      r.stash -= cost;
      r.wpn++;
      jlog("%s SOMEHOW AFFORDS A %s %s.", r.name, TIER_NAME[r.wpn], WPN_NOUN[r.cls]);
    } else if (rnd() % 2) {
      jlog("%s LOSES %d GOLD AT DICE.", r.name, r.stash / 2);
      r.stash /= 2;
    }
  }
}
inline void town_recruit() {
  int slot = -1;
  for (int i = 0; i < 4; i++)
    if (!hero[i].r.alive) slot = i;
  if (slot < 0) return;
  int lv = 0, n = 0, have[NCLS] = {};
  for (auto &h : hero)
    if (h.r.alive) lv += h.r.lvl, n++, have[h.r.cls]++;
  lv = n ? std::max(1, lv / n - 1) : 1;
  int cls = rnd() % NCLS;
  for (int k = 0; k < 6 && have[cls]; k++) cls = rnd() % NCLS;
  if (!have[FIGHTER] && rnd() % 2) cls = FIGHTER;
  if (!have[CLERIC] && rnd() % 2) cls = CLERIC;
  int tr = rnd() % NTRAIT;
  if (find_trait(COWARD) < 0 && rnd() % 3 == 0) tr = COWARD;
  if (find_trait(GREEDY) < 0 && rnd() % 3 == 0) tr = GREEDY;
  make_hero(slot, cls, tr, lv);
  Hero &h = hero[slot];
  h.x = W + 10, h.tx = 40 + slot * 14, h.face = -1, h.pose = P_WALK;
  recruit = slot;
  jlog("%s, A %s %s, JOINS THE BAND.", h.r.name, TRAIT_NAME[tr], CLS_NAME[cls]);
}

// ---- state machine --------------------------------------------------------------------------------
inline bool move_heroes(float speed) {
  bool all = true;
  for (auto &h : hero) {
    if (!h.r.alive || h.down || h.pose == P_SLEEP || h.pose == P_SIT) continue;
    float d = h.tx - h.x;
    if (fabsf(d) > 0.5f) {
      float sp = h.pose == P_RUN ? speed * 3 : speed;
      h.x += std::clamp(d, -sp, sp);
      h.face = d > 0 ? 1 : -1;
      if (h.pose == P_STAND) h.pose = P_WALK;
      all = false;
    } else if (h.pose == P_WALK) {
      h.pose = P_STAND;
    }
  }
  return all;
}
inline void go_camp() {
  enter(ST_CAMP);
  rebuild_bg();
  int k = 0;
  for (int i = 0; i < 4; i++) {
    Hero &h = hero[i];
    if (!h.r.alive) continue;
    h.down = h.fled = false;
    static const int SX[4] = {48, 110, 64, 96};
    h.x = h.tx = SX[k];
    h.pose = k == 0 ? P_SIT : P_SLEEP;
    h.face = h.x < 80 ? 1 : -1;
    k++;
  }
  camp_banter_at = 100 + rnd() % 100;
  jlog("CAMP ON FLOOR %d.", floor_no);
}
inline void leave_room() {
  // called when the party has walked out of a room
  if (want_town) {
    want_town = false;
    town_arrive();
    return;
  }
  int lv = 0, n = 0;
  for (auto &h : hero)
    if (h.r.alive) lv += h.r.lvl, n++;
  bool ready = n && lv >= n * (floor_no - 1);
  if (room_kind == R_STAIRS && !ready) {
    room_no = 0;
    nrooms = std::min(10, 5 + floor_no / 6 + (int) (rnd() % 3));
    if (rnd() % 3 == 0) jlog("NOT READY TO GO DOWN, THE BAND TRAINS ON FLOOR %d.", floor_no);
  } else if (room_kind == R_STAIRS || room_kind == R_BOSS) {
    floor_no++;
    room_no = 0;
    nrooms = std::min(10, 5 + floor_no / 6 + (int) (rnd() % 3));
    if (floor_no > max_floor) {
      max_floor = floor_no;
      if (floor_no % 5 == 1) jlog("THE BAND REACHES THE %s.", THEME_NAME[theme()]);
      else jlog("THE BAND DESCENDS TO FLOOR %d.", floor_no);
    }
  } else {
    room_no++;
  }
  if (night() && !slept) {
    new_room();
    go_camp();
    return;
  }
  new_room();
  enter(ST_WALKIN);
}
inline void update_town() {
  st_t++;
  move_heroes(WALK);
  if (night() && !slept && town_phase < 9) {
    town_phase = 9;  // sleep at the inn
    for (auto &h : hero) h.tx = 50, h.pose = P_WALK;
    jlog("THE BAND SLEEPS AT THE INN.");
    st_t = 0;
  }
  switch (town_phase) {
    case 0:  // walking into town
      if (st_t > 80) {
        town_shop();
        town_phase = 1, st_t = 0;
        // a few heroes wander to the shop door and back
        for (int i = 0; i < 4; i++)
          if (hero[i].r.alive && rnd() % 2) hero[i].tx = 96 + i * 2;
      }
      break;
    case 1:  // shopping
      if (st_t == 110)
        for (int i = 0; i < 4; i++)
          if (hero[i].r.alive) hero[i].tx = 30 + i * 16;
      if (st_t > 190) {
        town_phase = pending_memorial >= 0 ? 2 : 3;
        st_t = 0;
        if (town_phase == 2)
          for (int i = 0; i < 4; i++)
            if (hero[i].r.alive) hero[i].tx = 112 - i * 13;
      }
      break;
    case 2:  // memorial at the graveyard
      if (st_t == 70)
        for (auto &h : hero)
          if (h.r.alive) h.pose = P_KNEEL, h.face = 1;
      if (st_t > 260) {
        for (auto &h : hero)
          if (h.r.alive && h.pose == P_KNEEL) h.pose = P_STAND;
        pending_memorial = -1;
        town_phase = 3, st_t = 0;
      }
      break;
    case 3:  // recruits
      if (alive_count() < 4) {
        if (recruit < 0 || (fabsf(hero[recruit].x - hero[recruit].tx) < 1 && st_t > 110)) {
          recruit = -1;
          town_recruit();
          st_t = 0;
        }
      } else if (st_t > 110) {
        recruit = -1;
        town_phase = 4, st_t = 0;
        for (auto &h : hero)
          if (h.r.alive) h.tx = 10, h.pose = P_WALK;
      }
      break;
    case 4:  // to the dungeon gate
      if (st_t > 100) {
        int lv = 0, n = 0;
        for (auto &h : hero)
          if (h.r.alive) lv += h.r.lvl, n++;
        int start = std::max(1, lv / std::max(1, n) + 1);
        if (start < floor_no) {
          floor_no = start;
          jlog("THE BAND STARTS BACK ON FLOOR %d TO TRAIN.", floor_no);
        }
        if (floor_no == max_floor || rnd() % 2) jlog("THE BAND SETS OUT FOR FLOOR %d.", floor_no);
        room_no = 0;
        nrooms = std::min(10, 5 + floor_no / 6 + (int) (rnd() % 3));
        new_room();
        enter(ST_WALKIN);
      }
      break;
    case 9:  // asleep at the inn
      if (st_t > 70)
        for (auto &h : hero) h.pose = P_SLEEP, h.x = -40;  // inside
      if (st_t > INN_LEN || !night()) {
        slept = true;
        day++;
        jlog("DAY %d. THE BAND WAKES AT THE INN.", day);
        for (auto &h : hero)
          if (h.r.alive) h.r.hp = maxhp(h.r);
        town_phase = 3, st_t = 0;
        int idx = 0;
        for (auto &h : hero)
          if (h.r.alive) h.x = 50, h.tx = 30 + idx * 16, h.pose = P_WALK, idx++;
      }
      break;
  }
}
inline void update() {
  frame_no++;
  for (auto &h : hero) {
    if (h.flash > 0) h.flash--;
    if (h.icon_t > 0) h.icon_t--;
    if (h.lunge > 0) h.lunge = std::max(0, h.lunge - 1);
  }
  for (int k = 0; k < nmon; k++) {
    if (mon[k].flash > 0) mon[k].flash--;
    if (!mon[k].alive && mon[k].fade > 0) mon[k].fade--;
  }
  for (auto &f : floats)
    if (f.life > 0) f.life--, f.y -= 0.35f;
  for (auto &p : parts)
    if (p.life > 0) p.life--, p.x += p.vx, p.y += p.vy, p.vy += 0.12f, p.y = std::min(p.y, (float) FEET);
  if (proj.live && ++proj.t >= proj.dur) proj.live = false;

  if (!night()) slept = false;
  switch (st) {
    case ST_TOWN: update_town(); break;
    case ST_WALKIN:
      st_t++;
      if (move_heroes(WALK)) {
        enter(ST_LOOK, LOOK_MIN + rnd() % LOOK_VAR);
        if (room_kind == R_FIGHT || room_kind == R_BOSS) st_len = 50;
        if (room_kind == R_EMPTY) st_len = EMPTY_MIN + rnd() % EMPTY_VAR;
      }
      break;
    case ST_LOOK: {
      st_t++;
      move_heroes(WALK * 0.6f);
      if (room_kind == R_FIGHT && st_t == 20) start_fight(false);
      else if (room_kind == R_BOSS && st_t == 30) start_fight(true);
      else if (room_kind == R_CHEST) {
        int g = find_trait(GREEDY);
        int who = g >= 0 ? g : find_cls(ROGUE) >= 0 ? find_cls(ROGUE) : other_alive(-1);
        if (st_t == 16 && who >= 0) hero[who].tx = chest_x - 10;
        if (st_t == 70 && !chest_open) {
          chest_open = true;
          int g2 = (8 + 4 * floor_no) * frange(0.6f, 1.6f);
          const char *what = LOOT[rnd() % 10];
          burst(chest_x, FEET - 8, hex(0xffd040), 12, 1.5f);
          char s[10];
          snprintf(s, sizeof s, "+%dG", g2);
          float_text(chest_x - 8, FEET - 26, s, hex(0xffd040));
          if (rnd() % 3 == 0) {
            potions = std::min(9, potions + 1);
            jlog("A CHEST: %d GOLD AND A POTION.", g2);
          } else if (who >= 0 && rnd() % 2) {
            jlog("%s OPENS A CHEST: %s.", N(who), what);
          }
          pocket(g2, what);
        }
        if (st_t == 120) place_formation(64, false);
      } else if (room_kind == R_TRAP && st_t == 45) {
        int v = other_alive(-1), rg = find_cls(ROGUE);
        if (rg >= 0 && rnd() % 100 < 55) {
          jlog("%s DISARMS A TRAP.", N(rg));
          set_icon(rg, 4);
        } else if (v >= 0) {
          trap_sprung = true, trap_x = (int) hero[v].x;
          int d = std::max(1, maxhp(hero[v].r) * irange(10, 25) / 100);
          hero[v].r.hp = std::max(1, hero[v].r.hp - d);
          hero[v].flash = 12;
          char s[8];
          snprintf(s, sizeof s, "%d", d);
          float_text(hero[v].x - 3, FEET - 22, s, hex(0xff5040));
          if (rnd() % 2) jlog("%s STEPS ON A SPIKE TRAP.", N(v));
        }
      } else if (room_kind == R_SHRINE && st_t == 60) {
        shrine_used = true;
        for (int i = 0; i < 4; i++)
          if (hero[i].r.alive) heal_hero(i, maxhp(hero[i].r) * 3 / 10);
        int gl = find_trait(GLOOMY);
        if (gl >= 0 && rnd() % 2) jlog("A SHRINE. %s REFUSES TO PRAY.", N(gl));
        else if (rnd() % 2) jlog("THE BAND RESTS AT A SHRINE.");
      } else if ((room_kind == R_BANTER || room_kind == R_EMPTY) && st_t == 36) {
        if (room_kind == R_BANTER || rnd() % 3 == 0) banter();
        if (banter_a >= 0 && banter_b >= 0) {
          Hero &A = hero[banter_a], &B = hero[banter_b];
          float mid = (A.x + B.x) / 2;
          A.tx = mid - 6, B.tx = mid + 6;
        }
      } else if (banter_a >= 0 && st_t > 50 && st_t < st_len - 40) {
        Hero &A = hero[banter_a], &B = hero[banter_b];
        if (fabsf(A.x - A.tx) < 1 && fabsf(B.x - B.tx) < 1) A.face = B.x > A.x ? 1 : -1, B.face = -A.face;
      } else if (room_kind == R_EMPTY && st_t == 56 && rnd() % 2) {
        int w = other_alive(-1);
        if (w >= 0) hero[w].tx = 30 + rnd() % 100, set_icon(w, 4, 80);
      }
      if (st_t >= st_len && st != ST_FIGHT) {
        for (auto &h : hero)
          if (h.r.alive) h.tx = W + 30 + h.x - 64, h.pose = P_WALK;
        enter(ST_WALKOUT);
      }
      break;
    }
    case ST_FIGHT: {
      st_t++;
      move_heroes(WALK);
      if (!turn.live) {
        if (foes_beaten() || party_beaten()) {
          resolve_fight();
          break;
        }
        next_turn();
        if (!turn.live) {
          resolve_fight();
          break;
        }
      }
      turn.t++;
      int a = turn.actor;
      bool hero_turn = a < 4;
      float ax = hero_turn ? hero[a].x : mon[a - 4].x;
      if (turn.t == 1) {
        if (hero_turn) {
          Hero &h = hero[a];
          h.pose = turn.kind == TK_SPELL || turn.kind == TK_AOE || turn.kind == TK_HEAL ? P_CAST
                   : turn.kind == TK_POTION                                           ? P_DRINK
                                                                                      : P_STAND;
        }
        float tx = 0;
        if (turn.kind == TK_SHOOT || turn.kind == TK_SPELL) tx = mon[std::max(0, turn.target)].x;
        else if (turn.kind == TK_M_SHOOT) tx = hero[turn.target].x;
        if (turn.kind == TK_SHOOT || turn.kind == TK_SPELL || turn.kind == TK_M_SHOOT) {
          bool flies = !hero_turn && MT[mon[a - 4].type].flies;
          proj = {ax, (float) FEET - (flies ? 14 : 8), tx, (float) FEET - 8, turn.kind == TK_SHOOT ? 0 : turn.kind == TK_SPELL ? 2 : 1,
                  0, IMPACT, turn.kind == TK_M_SHOOT ? hex(MT[mon[a - 4].type].c) : hex(0xff9030), true};
        }
      }
      if (turn.t < IMPACT) {
        if (turn.kind == TK_MELEE && hero_turn) hero[a].lunge = std::min(turn.t * 2, 14), hero[a].pose = turn.t > 5 ? P_ATTACK : P_STAND;
        if (turn.kind == TK_M_MELEE || turn.kind == TK_M_SLAM) mon[a - 4].lunge = std::min(turn.t * 2, 14);
      }
      if (turn.t == IMPACT) apply_turn();
      if (turn.t > IMPACT + 4) {
        if (hero_turn && hero[a].lunge == 0 && !hero[a].down && !hero[a].fled) hero[a].pose = P_STAND;
        if (!hero_turn) mon[a - 4].lunge = std::max(0, mon[a - 4].lunge - 2);
      }
      if (turn.t >= TURN_LEN) {
        if (hero_turn && !hero[a].down && !hero[a].fled) hero[a].pose = P_STAND;
        turn.live = false;
      }
      break;
    }
    case ST_AFTER: {
      st_t++;
      bool arrived = move_heroes(WALK);
      if (st_t == 10) place_formation(64, false);
      if (st_t == 12)
        for (auto &h : hero)
          if (h.r.alive && h.x < 0) h.pose = P_WALK;
      if (st_t >= st_len && arrived) {
        if (want_town) {
          for (auto &h : hero)
            if (h.r.alive) h.tx = -30 - (64 - h.tx), h.pose = P_WALK;
          enter(ST_RETREAT);
        } else {
          enter(ST_LOOK, 50);
          room_kind = room_kind == R_BOSS ? R_STAIRS : R_EMPTY;
        }
      }
      break;
    }
    case ST_MOURN:
      st_t++;
      move_heroes(WALK);
      if (st_t == 40)
        for (auto &h : hero)
          if (h.r.alive) h.pose = P_KNEEL, h.face = h.x < cairn_x ? 1 : -1;
      if (st_t >= st_len) {
        for (auto &h : hero)
          if (h.r.alive) h.pose = P_WALK, h.tx = -40 + h.x * 0.2f;
        enter(ST_RETREAT);
      }
      break;
    case ST_WALKOUT:
      st_t++;
      if (move_heroes(WALK) || st_t > 800) leave_room();
      break;
    case ST_RETREAT:
      st_t++;
      if (move_heroes(WALK) || st_t > 800) {
        want_town = false;
        cairn_x = -1;
        town_arrive();
      }
      break;
    case ST_CAMP:
      st_t++;
      if (st_t % 20 == 0)
        for (auto &h : hero)
          if (h.r.alive) h.r.hp = std::min(maxhp(h.r), h.r.hp + std::max(1, maxhp(h.r) / 40));
      if (st_t == camp_banter_at) {
        camp_beat();
        camp_banter_at = st_t + 240 + rnd() % 120;  // a few beats a night
      }
      if (st_t % 220 == 0) {  // change the watch
        int sitter = -1;
        for (int i = 0; i < 4; i++)
          if (hero[i].r.alive && hero[i].pose == P_SIT) sitter = i;
        int nx = sitter;
        for (int k = 1; k <= 4; k++) {
          int c = ((sitter < 0 ? 0 : sitter) + k) % 4;
          if (hero[c].r.alive) {
            nx = c;
            break;
          }
        }
        if (sitter >= 0) hero[sitter].pose = P_SLEEP;
        if (nx >= 0) hero[nx].pose = P_SIT;
      }
      if (st_t >= CAMP_LEN || !night()) {
        slept = true;
        day++;
        for (auto &h : hero)
          if (h.r.alive) h.r.hp = maxhp(h.r), h.pose = P_STAND;
        jlog("DAY %d. THE BAND BREAKS CAMP.", day);
        for (auto &h : hero)
          for (auto &v : h.r.rel) v = v > 3 ? v - 3 : v < -3 ? v + 3 : v;
        rebuild_bg();
        place_formation(64, false);
        enter(ST_LOOK, 80);
      }
      break;
  }
  uint32_t now = esphome::millis();
  if (dirty && now - last_save > 300000) save_now();
}

// ---- drawing --------------------------------------------------------------------------------------
inline void draw_icon(int x, int y, int icon) {
  switch (icon) {
    case 1: text(x - 2, y, "#", hex(0xff5a7a)); break;  // heart
    case 2: text(x - 2, y, "!", hex(0xff4030)); break;  // fury
    case 3:                                             // cross mark
      line(x - 2, y + 1, x + 2, y + 5, hex(0xff5030)), line(x + 2, y + 1, x - 2, y + 5, hex(0xff5030));
      break;
    case 4: text(x - 2, y, "?", hex(0xf0f0f0)); break;
  }
}
inline void draw_torches() {
  for (int k = 0; k < ntorch; k++) {
    int x = torch_x[k], y = torch_y;
    uint32_t r = hash(frame_no / 3 + k * 77);
    int h = 3 + r % 3;
    for (int j = 0; j < h; j++) {
      uint16_t c = j < 1 ? hex(0xfff0a0) : j < 3 ? hex(0xffa030) : hex(0xe04010);
      hline(x - (j < 2 ? 1 : 0) + ((r >> (j + 3)) & 1) * (j > 1 ? 1 : 0), y - j, j < 2 ? 3 : 1, c);
    }
  }
}
inline void draw_scene() {
  memcpy(buf, bg, W * H * 2);
  if (st != ST_TOWN) draw_torches();
  // room props
  if (st != ST_TOWN && st != ST_CAMP) {
    if (room_kind == R_CHEST) {
      int x = chest_x;
      rect(x - 6, FEET - 7, 12, 7, hex(0x7a4a20));
      hline(x - 6, FEET - 4, 12, hex(0xd0a040));
      if (chest_open) rect(x - 6, FEET - 11, 12, 3, hex(0x5a3414)), rect(x - 5, FEET - 8, 10, 2, hex(0xffd040));
      else rect(x - 6, FEET - 9, 12, 3, hex(0x8a5a28)), put(x, FEET - 6, hex(0xffe080));
    }
    if (room_kind == R_SHRINE) {
      int x = 118;
      rect(x - 7, FEET - 6, 14, 6, hex(0x8a8a90));
      rect(x - 3, FEET - 20, 6, 14, hex(0xa0a0a8));
      disc(x, FEET - 23, 3, hex(0xc0c0c8));
      if (!shrine_used || (frame_no / 10) % 2) put(x, FEET - 23, hex(0x80f0ff)), put(x + 1, FEET - 23, hex(0x80f0ff));
    }
    if (room_kind == R_TRAP && trap_sprung)
      for (int k = -2; k <= 2; k++) vline(trap_x + k * 3, FEET - 4, 4, hex(0xc0c0c8));
    if (cairn_x >= 0 && (st == ST_MOURN || st == ST_RETREAT)) {
      int x = (int) cairn_x;
      for (int j = 0; j < 4; j++) hline(x - 5 + j, FEET - j * 2, 10 - j * 2, hex(0x8a8a8a)), hline(x - 4 + j, FEET - j * 2 - 1, 8 - j * 2, hex(0x9a9aa0));
    }
  }
  if (st == ST_CAMP) {  // fire
    for (int k = 0; k < 9; k++) {
      uint32_t r = hash(frame_no / 2 + k * 31);
      int x = 78 + k % 5, h = 2 + r % 7 - abs(k % 5 - 2);
      for (int j = 0; j < h; j++) put(x, FEET - 1 - j, j < h / 3 ? hex(0xffe080) : j < h * 2 / 3 ? hex(0xff9020) : hex(0xd03010));
    }
    rect(75, FEET, 11, 2, hex(0x5a3a1a));
  }
  if (st == ST_TOWN && pending_memorial >= 0 && town_phase >= 1 && town_phase <= 2) {
    // a fresh stone with the name on it
    const Grave &g = graves[pending_memorial];
    int w = std::max(text_width(g.name) + 6, 26), x = W - 3 - w;
    rect(x, WALL_B - 22, w, 24, hex(0xb8b8c0));
    hline(x + 1, WALL_B - 23, w - 2, hex(0xb8b8c0));
    text(x + 3, WALL_B - 18, g.name, hex(0x3a3a44));
    char lv[8];
    snprintf(lv, sizeof lv, "LV%d", g.lvl);
    text(x + w / 2 - text_width(lv) / 2, WALL_B - 9, lv, hex(0x5a5a64));
  }
  // monsters
  for (int k = 0; k < nmon; k++) draw_mon(mon[k]);
  // heroes (fighters drawn last so they overlap the back row)
  for (int pass = 3; pass >= 0; pass--)
    for (int i = 0; i < 4; i++) {
      Hero &h = hero[i];
      if (!h.r.alive || CLS_FRONT[h.r.cls] != pass) continue;
      if (h.x < -12 || h.x > W + 12) continue;
      draw_hero(h, (int) h.x + h.lunge * h.face, FEET);
      if (h.icon_t > 0) draw_icon((int) h.x, FEET - 26, h.icon);
      if (h.pose == P_SLEEP && st == ST_CAMP) {
        int ph = (frame_no / 6 + i * 9) % 40;
        text((int) h.x - 4 + ph / 8, FEET - 10 - ph / 3, "Z", shade(hex(0xd0d8ff), 255 - ph * 5));
      }
    }
  if (st == ST_TOWN && town_phase == 9 && st_t > 200) {
    int ph = (frame_no / 6) % 40;
    text(44 + ph / 8, 50 - ph / 3, "Z", hex(0xd0d8ff));
  }
  // projectile
  if (proj.live) {
    float t = proj.t / (float) proj.dur;
    float x = proj.x0 + (proj.x1 - proj.x0) * t, y = proj.y0 + (proj.y1 - proj.y0) * t - sinf(t * 3.14f) * 6;
    if (proj.kind == 0) hline((int) x - 3, (int) y, 5, hex(0xe0d0b0)), put((int) x + 2, (int) y, hex(0xffffff));
    else disc((int) x, (int) y, proj.kind == 2 ? 2 : 1, proj.c), put((int) x, (int) y, 0xFFFF);
  }
  if (st == ST_FIGHT && turn.live && turn.kind == TK_AOE && turn.t > 4 && turn.t < IMPACT + 6)
    for (int k = 0; k < nmon; k++)
      if (mon[k].alive || mon[k].fade > 20) glow((int) mon[k].x, FEET - 8, 10, 120, 50, 0);
  if (st == ST_FIGHT && turn.live && turn.kind == TK_HEAL && turn.t > 4 && turn.t < IMPACT + 4)
    glow((int) hero[turn.target].x, FEET - 8, 9, 30, 90, 40);
  if (st == ST_FIGHT && turn.live && turn.kind == TK_M_SLAM && turn.t > IMPACT - 2 && turn.t < IMPACT + 3)
    for (int x = 0; x < 90; x += 3) put(x, FEET + 1 + (x / 3) % 2, hex(0xd0c0a0));
  for (auto &p : parts)
    if (p.life > 0) put((int) p.x, (int) p.y, p.c);
  for (auto &f : floats)
    if (f.life > 0) {
      text((int) f.x + 1, (int) f.y + 1, f.s, 0);
      text((int) f.x, (int) f.y, f.s, f.c);
    }
  if (st == ST_FIGHT && mon[0].boss && mon[0].alive) label(W / 2, STRIP + 4, boss_name, hex(0xffd0a0));
}
inline void draw_strip() {
  rect(0, 0, W, STRIP, hex(0x14101a));
  hline(0, STRIP - 1, W, hex(0x3a3040));
  char s[16];
  snprintf(s, sizeof s, "FL%d", floor_no);
  text(2, 1, s, hex(0xc8c0d8));
  snprintf(s, sizeof s, "%uG", (unsigned) std::min<uint32_t>(gold, 99999));
  text(29, 1, s, hex(0xffd040));
  // potions
  int px0 = 68;
  rect(px0, 3, 3, 5, hex(0xff4a6a)), put(px0 + 1, 2, hex(0xc0c0c0));
  snprintf(s, sizeof s, "%d", potions);
  text(px0 + 5, 1, s, hex(0xf0b0c0));
  // helping-hand flask: lit when ready
  bool ready = esphome::millis() >= help_ready_at;
  uint16_t hc = ready ? hex(0x80f0ff) : hex(0x3a4a50);
  rect(82, 3, 3, 5, hc), put(83, 2, hc), put(82, 2, ready ? hex(0xffffff) : hc);
  // party bars
  for (int i = 0; i < 4; i++) {
    int x = 89 + i * 18;
    Hero &h = hero[i];
    if (!h.r.alive) {
      hline(x, 4, 16, hex(0x2a2430));
      continue;
    }
    rect(x, 2, 2, 5, hex(CLS_COL[h.r.cls]));
    int w = 12 * std::max(0, (int) h.r.hp) / maxhp(h.r);
    rect(x + 3, 3, 12, 3, hex(0x3a1a1a));
    uint16_t c = h.down ? hex(0x602020) : h.fled ? hex(0x808080) : hpf(h) < 0.3f ? hex(0xff5030) : hex(0x60e060);
    if (w > 0) rect(x + 3, 3, w, 3, c);
  }
}
// Wrap s into lines of at most `cols` characters on word boundaries.
inline int wrap(const char *s, char out[][28], int maxl, int cols = 26) {
  int n = 0;
  const char *p = s;
  while (*p && n < maxl) {
    while (*p == ' ') p++;
    int len = strlen(p);
    if (len <= cols) {
      snprintf(out[n++], 28, "%s", p);
      break;
    }
    int cut = cols;
    while (cut > 0 && p[cut] != ' ') cut--;
    if (cut == 0) cut = cols;
    memcpy(out[n], p, cut);
    out[n][cut] = 0;
    n++;
    p += cut;
  }
  return n;
}
inline void draw_log() {
  rect(0, SCENE_B, W, H - SCENE_B, hex(0x1c1620));
  hline(0, SCENE_B, W, hex(0x3a3040));
  if (jtotal == 0) return;
  char lines[4][28];
  int y = SCENE_B + 3;
  const JEntry &e = journal[(jtotal - 1) % NJ];
  bool fresh = esphome::millis() - newest_at < 8000;
  int n = wrap(e.t, lines, 3);
  for (int k = 0; k < n; k++, y += 9) text(2, y, lines[k], fresh ? hex(0xfff0c8) : hex(0xd8ccb0));
  if (jtotal >= 2 && n < 3) {
    const JEntry &e2 = journal[(jtotal - 2) % NJ];
    int n2 = wrap(e2.t, lines, 3 - n);
    for (int k = 0; k < n2 && y < H - 8; k++, y += 9) text(2, y, lines[k], hex(0x7a6e80));
  }
}
inline void draw_overlay() {
  fill(hex(0x16121c));
  char s[48], lines[3][28];
  if (overlay == 1) {
    const int PER = 4;
    int n = std::min<int>(jtotal, NJ), pages = std::max(1, (n + PER - 1) / PER);
    page = std::clamp(page, 0, pages - 1);
    snprintf(s, sizeof s, "%d/%d", page + 1, pages);
    text(2, 2, "JOURNAL", hex(0xffd890));
    text(W - text_width(s) - 2, 2, s, hex(0x8a7e90));
    hline(0, 11, W, hex(0x3a3040));
    int y = 15;
    for (int k = page * PER; k < std::min(n, page * PER + PER); k++) {
      const JEntry &e = journal[(jtotal - 1 - k) % NJ];
      snprintf(s, sizeof s, "DAY %u  FL %u", e.day, e.floor);
      text(2, y, s, hex(0x7a6e80));
      y += 8;
      int nl = wrap(e.t, lines, 3);
      for (int l = 0; l < nl; l++, y += 8) text(2, y, lines[l], hex(0xe8dcc0));
      y += 4;
    }
  } else if (overlay == 2) {
    text(2, 2, "PARTY", hex(0xffd890));
    snprintf(s, sizeof s, "DAY %u", day);
    text(W - text_width(s) - 2, 2, s, hex(0x8a7e90));
    hline(0, 11, W, hex(0x3a3040));
    int y = 15;
    for (int i = 0; i < 4; i++) {
      Hero &h = hero[i];
      if (!h.r.alive) continue;
      rect(2, y, 3, 7, hex(CLS_COL[h.r.cls]));
      snprintf(s, sizeof s, "%s %s LV%d", h.r.name, CLS_NAME[h.r.cls], h.r.lvl);
      text(8, y, s, hex(0xf0e4c8));
      y += 9;
      snprintf(s, sizeof s, "%s  HP %d/%d", TRAIT_NAME[h.r.trait], h.r.hp, maxhp(h.r));
      text(8, y, s, hex(0xb0a8b8));
      y += 9;
      int rv = rival_of(i), fr = friend_of(i);
      s[0] = 0;
      if (fr >= 0) snprintf(s, sizeof s, "FRIEND %s", N(fr));
      if (rv >= 0) snprintf(s + strlen(s), sizeof s - strlen(s), "%sRIVAL %s", fr >= 0 ? "  " : "", N(rv));
      if (!s[0]) snprintf(s, sizeof s, "KILLS %u", h.r.kills);
      text(8, y, s, hex(0x8a8098));
      y += 12;
    }
  } else {
    text(2, 2, "FALLEN", hex(0xffd890));
    snprintf(s, sizeof s, "%u", (unsigned) fallen);
    text(W - text_width(s) - 2, 2, s, hex(0x8a7e90));
    hline(0, 11, W, hex(0x3a3040));
    int n = std::min<int>(fallen, NG), y = 15;
    if (n == 0) text(2, y, "NONE", hex(0x8a8098));
    for (int k = 0; k < n; k++) {
      const Grave &g = graves[(fallen - 1 - k) % NG];
      snprintf(s, sizeof s, "%s %s LV%d", g.name, CLS_NAME[g.cls], g.lvl);
      text(2, y, s, hex(0xe0d8c8));
      snprintf(s, sizeof s, "FL%d", g.floor);
      text(W - text_width(s) - 2, y, s, hex(0x8a8098));
      y += 12;
    }
  }
}
inline void draw() {
  if (overlay) {
    draw_overlay();
    return;
  }
  ensure_bg();
  draw_scene();
  draw_strip();
  draw_log();
}

// ---- entry points ---------------------------------------------------------------------------------
inline void set_time(int h, int m, int s) {
  hour = h, minute = m, second = s;
  clock_ok = true;
}
inline void drop_helper_potion() {
  uint32_t now = esphome::millis();
  if (st != ST_FIGHT || now < help_ready_at) return;
  int t = most_hurt(true);
  if (t < 0) return;
  help_ready_at = now + HELP_COOLDOWN_MS;
  heal_hero(t, maxhp(hero[t].r) * 2 / 5);
  burst(hero[t].x, FEET - 20, hex(0x80f0ff), 10, 0.8f);
  float_text(hero[t].x - 2, FEET - 34, "#", hex(0x80f0ff));
}
inline void init() {
  pref = esphome::global_preferences->make_preference<Save>(0xAD7E1001u);
  bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  bg_next = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
  memset(bg, 0, W * H * 2);
  memset(graves, 0, sizeof graves);
  memset(journal, 0, sizeof journal);
  if (!load()) {
    new_party(1);
    floor_no = max_floor = 1;
    gold = 40, potions = 2, day = 1;
    jlog("FOUR STRANGERS MEET AT THE INN.");
    int c = find_trait(COWARD), g = find_trait(GREEDY);
    if (c >= 0) jlog("%s THE %s LOOKS NERVOUS.", N(c), CLS_NAME[hero[c].r.cls]);
    if (g >= 0) jlog("%s THE %s ASKS ABOUT THE PAY.", N(g), CLS_NAME[hero[g].r.cls]);
    st = ST_TOWN;
    save_now();
  }
  if (st == ST_TOWN) town_arrive();
  else {
    new_room();
    enter(ST_WALKIN);
  }
  last_save = esphome::millis();
}
inline void frame() {
  uint32_t now = esphome::millis();
  switch (poll()) {
    case TAP:
      if (overlay) overlay = 0;
      else drop_helper_potion();
      break;
    case SWIPE_UP: overlay = 1, page = 0, overlay_until = now + 45000; break;
    case SWIPE_DOWN: overlay = overlay == 2 || overlay == 3 ? 0 : 2, page = 0, overlay_until = now + 45000; break;
    case SWIPE_LEFT:
      if (overlay == 1) page++;
      else if (overlay >= 2) overlay = overlay == 2 ? 3 : 2;
      overlay_until = now + 45000;
      break;
    case SWIPE_RIGHT:
      if (overlay == 1) page = std::max(0, page - 1);
      else if (overlay >= 2) overlay = overlay == 2 ? 3 : 2;
      overlay_until = now + 45000;
      break;
    default: break;
  }
  if (overlay && (int32_t) (now - overlay_until) > 0) overlay = 0;
  update();
  draw();
  present();
}

}  // namespace adv
