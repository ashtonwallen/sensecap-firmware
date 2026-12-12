// Digital Evolution core: an Avida-style world of self-replicating programs, with Tierra-style parasites.
// No ESPHome or display code here, so the same file compiles on the PC (tests, previews) and the ESP32.
//
// The world is a torus grid; each cell holds at most one organism: a genome of up to MAXLEN instructions
// from a 26-instruction set (Avida's heads-based set) plus a small virtual CPU (three registers, two
// stacks, four heads). An organism allocates space, copies itself instruction by instruction (each copy
// may be mistaken), and divides; the offspring goes to an empty neighbouring cell, or else replaces the
// oldest neighbour. Divides may also insert or delete an instruction.
//
// Templates are runs of nop-A/B/C; h-search looks for the complement of the template that follows it.
// When the complement isn't in the organism's own genome, the search goes on into the eight neighbours'
// genomes, and the instruction pointer may then run the neighbour's code (with the organism's own
// registers and read/write heads, so the neighbour's copy loop copies the visitor). Organisms that
// reproduce through a neighbour's code are parasites, as in Tom Ray's Tierra.
//
// Logic tasks on three inputs (NOT, NAND, AND, ORN, OR, ANDN, NOR, XOR, EQU, as in Avida) double the
// organism's merit 1 to 5 times; CPU time per update is shared out in proportion to merit.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifndef EVO_ALLOC
#define EVO_ALLOC(n) calloc(1, (n))  // big arrays (PSRAM on the ESP32)
#endif
#ifndef EVO_ALLOC_FAST
#define EVO_ALLOC_FAST(n) calloc(1, (n))  // small, often-read arrays (internal RAM on the ESP32)
#endif

// Speed on the ESP32: ESPHome builds with -Os and runs code from PSRAM through a cache shared with the
// display core, so the interpreter is compiled -O2 and kept in internal IRAM.
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define EVO_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#define EVO_HOT
#endif

namespace evo {

enum : uint8_t {
  NOP_A, NOP_B, NOP_C, IF_N_EQU, IF_LESS, IF_LABEL, MOV_HEAD, JMP_HEAD, GET_HEAD, SET_FLOW, SHIFT_R, SHIFT_L,
  INC, DEC, PUSH, POP, SWAP_STK, SWAP, ADD, SUB, NAND, IO, H_ALLOC, H_DIVIDE, H_COPY, H_SEARCH, NUM_OPS
};
static const char *const OP_NAMES[NUM_OPS] = {
    "NOP-A", "NOP-B", "NOP-C", "IFNEQU", "IFLESS", "IFLABL", "MOVHD", "JMPHD", "GETHD", "SETFLW", "SHR", "SHL", "INC",
    "DEC", "PUSH", "POP", "SWPSTK", "SWAP", "ADD", "SUB", "NAND", "IO", "ALLOC", "DIVIDE", "COPY", "SEARCH"};

static const int MAXLEN = 120, MINLEN = 8, MEMMAX = 240, MAXLABEL = 6, STK = 6, AGE_LIMIT = 20;
static const int MAXW = 120, MAXH = 90, MAXN = MAXW * MAXH;
static const int SLICE = 30;  // instructions per organism per update, on average
static const int NG = 16384;
static const uint16_t NIL = 0xFFFF;
static const int NTASK = 9;
static const char *const TASK_NAMES[NTASK] = {"NOT", "NAND", "AND", "ORN", "OR", "ANDN", "NOR", "XOR", "EQU"};
static const uint8_t TASK_BONUS[NTASK] = {1, 1, 2, 2, 3, 3, 4, 4, 5};  // merit doubles this many times
static const int MCOLS = 480, MROWS = 180;  // species-over-time history

// ---- ancestors ------------------------------------------------------------------------------------
// SHORT (19): allocate, find the end, put the write head there, find the copy loop, copy until the end
// template has been copied, divide.  LONG (50): the same with 31 nop-C of padding, Avida-style, so there
// is room to lose and room for new code.
static const uint8_t ANC_SHORT[] = {H_ALLOC,  H_SEARCH, NOP_C,    NOP_A, MOV_HEAD, NOP_C, H_SEARCH,
                                    NOP_B,    NOP_B,    NOP_C,    NOP_C, H_COPY,   IF_LABEL, NOP_C,
                                    NOP_A,    H_DIVIDE, MOV_HEAD, NOP_A, NOP_B};
inline int ancestor(int which, uint8_t *out) {
  if (which == 0) {
    memcpy(out, ANC_SHORT, sizeof ANC_SHORT);
    return sizeof ANC_SHORT;
  }
  int n = 0;
  for (int i = 0; i < 6; i++) out[n++] = ANC_SHORT[i];
  for (int i = 0; i < 31; i++) out[n++] = NOP_C;
  for (int i = 6; i < (int) sizeof ANC_SHORT; i++) out[n++] = ANC_SHORT[i];
  return n;  // 50
}

// ---- organisms --------------------------------------------------------------------------------------
// What the interpreter touches on every instruction: 64 bytes, two cache lines. The first line holds
// what the scheduler, the display and birth placement read for every cell, so they touch one line each.
struct alignas(32) Cpu {
  // line 0
  uint8_t len, memlen;  // genome length (0 = empty cell), memory incl. space for the child
  uint8_t copied, in_ptr;
  uint16_t gid, tasks_prev;
  uint16_t tasks_now;
  uint8_t nhist, hpos;
  float credit, merit;  // merit = 2^reward of the last gestation
  uint32_t executed, birth;
  uint8_t foreign, pad0[3];  // foreign: ran a neighbour's code this gestation
  // line 1
  int32_t reg[3];
  uint8_t ip, flow, rd, wr;    // positions; ip and flow may be in a neighbour's genome
  int16_t ip_cell, flow_cell;  // -1 = own memory, else the neighbour's cell index
  uint8_t hist[8];  // the last instructions copied, most recent at hist[(hpos - 1) & 7]; nhist <= 8 of them
  float reward;     // builds up in this gestation
};
static_assert(sizeof(Cpu) == 64, "Cpu should fill two 32-byte cache lines");
// The rest of an organism, used now and then.
struct Cold {
  int32_t stk[2][STK];
  uint8_t sp[2], active, pad;
  uint32_t in[3];
  uint32_t generation;
  uint16_t offspring, pad1;
};

struct Genotype {
  uint64_t hash;
  uint16_t next;  // hash chain
  uint16_t count, peak;
  uint8_t len, hue, parasite, used;
  uint16_t name, parent_name;
  uint8_t parent_len, divided;
  uint16_t tasks, parent_tasks;
  uint32_t born, births;
};

struct Event {
  uint32_t update;
  char text[28];
  uint8_t kind;  // 0 info, 1 parasite, 2 task, 3 extinction, 4 dominant
};

struct Stats {
  uint32_t update = 0;
  int pop = 0, types = 0, parasites = 0;
  uint16_t top = NIL;
  int top_count = 0, top_len = 0;
  float mean_len = 0, mean_gen = 0;
  int task_orgs[NTASK] = {};
  uint16_t tasks_seen = 0;  // tasks established at some point
  uint16_t tasks_now = 0;   // tasks currently established
};

struct World {
  int w = 80, h = 60, n = 4800;
  Cpu *cpu = nullptr;
  Cold *cold = nullptr;
  uint8_t *mem = nullptr;
  uint8_t *gview = nullptr;  // per genotype, for drawing: hue >> 1, top bit set for parasites
  Genotype *gt = nullptr;
  uint16_t *bucket = nullptr;  // 4096 hash buckets
  uint16_t free_head = NIL;
  uint16_t *name_ctr = nullptr;  // per length
  uint32_t rng = 0x12345678u;
  uint32_t update = 0;
  uint32_t copy_mut = 0, ins_mut = 0, del_mut = 0;  // probabilities as fractions of 2^32
  bool resources = true;
  float regrow = 0.01f;
  float *res = nullptr;     // per cell, per task: supply 0..1
  uint32_t *res_t = nullptr;  // update the cell's supply was last brought up to date
  float *keep = nullptr;      // keep[dt] = exp(-regrow * dt), dt <= 2000
  float keep_for = -1;
  uint64_t executed = 0, births = 0;
  int types = 0;
  Stats st;
  // events
  Event ev[16];
  uint32_t nev = 0;
  bool parasites_on = false;
  uint16_t last_dominant_name = 0;
  uint8_t last_dominant_len = 0;
  // species over time
  uint8_t *mull = nullptr;  // MCOLS columns of MROWS
  uint32_t mull_update[MCOLS];
  int mcols = 0;
  uint32_t m_interval = 8, m_next = 0;
  int mull_hist_cnt[128][2];
};

inline World W;

inline uint32_t rnd() {
  uint32_t &s = W.rng;
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return s;
}
inline uint32_t rnd_n(uint32_t n) { return (uint32_t) (((uint64_t) rnd() * n) >> 32); }
inline uint8_t *mem_of(int i) { return W.mem + (size_t) i * MEMMAX; }

// ---- genotypes ------------------------------------------------------------------------------------------
// Two independent 32-bit hashes (FNV-1a and a multiply-rotate), cheap on a 32-bit CPU.
inline uint64_t ghash(const uint8_t *g, int len) {
  uint32_t a = 2166136261u ^ (uint32_t) len, b = 0x9E3779B9u + (uint32_t) len;
  for (int i = 0; i < len; i++) {
    a = (a ^ g[i]) * 16777619u;
    b = (b + g[i] + 1) * 0x85EBCA77u;
    b = (b << 13) | (b >> 19);
  }
  return ((uint64_t) a << 32) | b;
}
inline void gt_view(uint16_t g) {
  const Genotype &G = W.gt[g];
  W.gview[g] = (uint8_t) ((G.hue >> 1) | (G.parasite ? 0x80 : 0));
}
inline void gt_reset() {
  for (int i = 0; i < 4096; i++) W.bucket[i] = NIL;
  for (int i = 0; i < NG; i++) W.gt[i].used = 0, W.gt[i].next = (uint16_t) (i + 1 < NG ? i + 1 : NIL);
  W.free_head = 0;
  memset(W.name_ctr, 0, (MAXLEN + 1) * 2);
  W.types = 0;
}
inline uint16_t gt_find(uint64_t h) {
  for (uint16_t g = W.bucket[h & 4095]; g != NIL; g = W.gt[g].next)
    if (W.gt[g].hash == h) return g;
  return NIL;
}
inline uint16_t gt_new(uint64_t h, int len, uint16_t parent) {
  if (W.free_head == NIL) return parent;  // table full: count it with its parent
  uint16_t g = W.free_head;
  Genotype &G = W.gt[g];
  W.free_head = G.next;
  memset(&G, 0, sizeof G);
  G.hash = h, G.len = (uint8_t) len, G.used = 1, G.born = W.update;
  G.name = W.name_ctr[len]++;
  if (parent != NIL) {
    const Genotype &P = W.gt[parent];
    int d = len != P.len ? 3 + (int) rnd_n(5) : 1 + (int) rnd_n(3);
    G.hue = (uint8_t) (P.hue + ((rnd() & 1) ? d : -d));
    G.parent_name = P.name, G.parent_len = P.len, G.parent_tasks = P.tasks;
  } else {
    G.hue = (uint8_t) rnd(), G.parent_len = 0;
  }
  G.next = W.bucket[h & 4095];
  W.bucket[h & 4095] = g;
  W.types++;
  gt_view(g);
  return g;
}
inline void gt_dec(uint16_t g) {
  Genotype &G = W.gt[g];
  if (!G.used || !G.count) return;
  if (--G.count) return;
  // unlink and free
  uint16_t *p = &W.bucket[G.hash & 4095];
  while (*p != NIL && *p != g) p = &W.gt[*p].next;
  if (*p == g) *p = G.next;
  G.used = 0;
  G.next = W.free_head;
  W.free_head = g;
  W.types--;
}
// "017-AAB": length and a three-letter serial, as Avida names genotypes.
inline void gt_name(char *out, int len, uint16_t name) {
  uint16_t k = name % 17576;
  snprintf(out, 8, "%03d-%c%c%c", len, 'A' + k / 676, 'A' + k / 26 % 26, 'A' + k % 26);
}

// ---- tasks -----------------------------------------------------------------------------------------------
inline uint16_t check_tasks(uint32_t v, const uint32_t *in) {
  uint16_t t = 0;
  for (int a = 0; a < 3; a++)
    if (v == ~in[a]) t |= 1;
  for (int a = 0; a < 3; a++)
    for (int b = 0; b < 3; b++) {
      if (a == b) continue;
      uint32_t x = in[a], y = in[b];
      if (v == ~(x & y)) t |= 2;
      if (v == (x & y)) t |= 4;
      if (v == (x | ~y)) t |= 8;
      if (v == (x | y)) t |= 16;
      if (v == (x & ~y)) t |= 32;
      if (v == ~(x | y)) t |= 64;
      if (v == (x ^ y)) t |= 128;
      if (v == ~(x ^ y)) t |= 256;
    }
  return t;
}
inline int best_task(uint16_t t) {
  for (int k = NTASK - 1; k >= 0; k--)
    if (t & (1 << k)) return k;
  return -1;
}

// ---- births and deaths --------------------------------------------------------------------------------------
inline void cpu_reset(Cpu &c) {
  memset(c.reg, 0, sizeof c.reg);
  c.ip = c.flow = c.rd = c.wr = 0;
  c.ip_cell = c.flow_cell = -1;
  c.copied = c.nhist = c.hpos = 0;
  c.foreign = 0;
  c.tasks_now = 0;
  c.reward = 0;
}
inline void cold_reset(Cold &o) {
  memset(o.stk, 0, sizeof o.stk);
  o.sp[0] = o.sp[1] = o.active = 0;
}
inline void kill(int i) {
  Cpu &c = W.cpu[i];
  if (!c.len) return;
  gt_dec(c.gid);
  c.len = c.memlen = 0;
}
EVO_HOT void place(int i, const uint8_t *g, int len, uint16_t parent_gid, float merit, uint16_t tasks,
                  uint32_t generation) {
  kill(i);
  Cpu &c = W.cpu[i];
  Cold &o = W.cold[i];
  cpu_reset(c);
  cold_reset(o);
  memcpy(mem_of(i), g, len);
  c.len = c.memlen = (uint8_t) len;
  c.in_ptr = 0;
  o.in[0] = 0x0F000000u | (rnd() & 0xFFFFFF);
  o.in[1] = 0x33000000u | (rnd() & 0xFFFFFF);
  o.in[2] = 0x55000000u | (rnd() & 0xFFFFFF);
  c.merit = merit, c.tasks_prev = tasks;
  o.offspring = 0, o.generation = generation;
  c.credit = 0, c.executed = 0, c.birth = W.update;
  uint64_t h = ghash(g, len);
  uint16_t gid = gt_find(h);
  if (gid == NIL) gid = gt_new(h, len, parent_gid);
  c.gid = gid;
  Genotype &G = W.gt[gid];
  G.count++, G.births++;
  if (G.count > G.peak) G.peak = G.count;
  W.births++;
}
// The eight neighbours of cell i on the torus, in the order NW N NE W E SW S SE.
inline void neighbours(int i, int *nb) {
  const int w = W.w, h = W.h;
  int y = i / w, x = i - y * w;
  int xl = x ? x - 1 : w - 1, xr = x + 1 < w ? x + 1 : 0;
  int ru = (y ? y - 1 : h - 1) * w, rc = y * w, rd = (y + 1 < h ? y + 1 : 0) * w;
  nb[0] = ru + xl, nb[1] = ru + x, nb[2] = ru + xr, nb[3] = rc + xl;
  nb[4] = rc + xr, nb[5] = rd + xl, nb[6] = rd + x, nb[7] = rd + xr;
}
inline int birth_cell(int parent) {
  int empty[8], ne = 0, oldest = -1, nb[8];
  uint32_t oldest_birth = 0xFFFFFFFFu;
  neighbours(parent, nb);
  for (int k = 0; k < 8; k++) {
    int j = nb[k];
    const Cpu &c = W.cpu[j];
    if (!c.len) empty[ne++] = j;
    else if (c.birth < oldest_birth || (c.birth == oldest_birth && (rnd() & 1))) oldest_birth = c.birth, oldest = j;
  }
  return ne ? empty[rnd_n(ne)] : oldest;
}

// ---- the virtual CPU -------------------------------------------------------------------------------------------
// Finds the template want[0..k) (the complement of the label being searched for) in genome g[0..glen),
// starting at `from`. Returns the position just after the match, or -1.
EVO_HOT int find_template(const uint8_t *g, int glen, int from, const uint8_t *want, int k) {
  if (k > glen) return -1;
  const uint8_t w0 = want[0];
  int s = from;
  for (int n = 0; n < glen; n++, s = s + 1 == glen ? 0 : s + 1) {
    if (g[s] != w0) continue;
    int j = 1, q = s + 1 == glen ? 0 : s + 1;
    for (; j < k; j++, q = q + 1 == glen ? 0 : q + 1)
      if (g[q] != want[j]) break;
    if (j == k) return s + k;
  }
  return -1;
}

EVO_HOT void divide(int i);

// Credit for newly done tasks. With resources on, each task draws on its own supply in the organism's
// cell (it takes half of what is there, and the reward scales with what it took); the supply grows back
// towards full with a time constant of 1/REGROW updates.
static const float TAKE = 0.5f;
inline void regrow(int i) {
  uint32_t dt = W.update - W.res_t[i];
  if (!dt) return;
  W.res_t[i] = W.update;
  if (W.keep_for != W.regrow) {  // the same values expf gives, worked out once
    for (int d = 0; d <= 2000; d++) W.keep[d] = expf(-W.regrow * (float) d);
    W.keep_for = W.regrow;
  }
  float keep = dt > 2000 ? 0.0f : W.keep[dt];
  float *r = W.res + (size_t) i * NTASK;
  for (int k = 0; k < NTASK; k++) r[k] = 1.0f - (1.0f - r[k]) * keep;
}
inline void reward(int i, Cpu &c, uint16_t t) {
  c.tasks_now |= t;
  if (!W.resources) {
    for (int k = 0; k < NTASK; k++)
      if (t & (1 << k)) c.reward += TASK_BONUS[k];
    return;
  }
  regrow(i);
  float *r = W.res + (size_t) i * NTASK;
  for (int k = 0; k < NTASK; k++)
    if (t & (1 << k)) {
      float take = r[k] * TAKE;
      r[k] -= take;
      c.reward += TASK_BONUS[k] * take / TAKE;
    }
}

// Runs one instruction of organism i. Written without divisions: positions wrap by comparison.
EVO_HOT void exec(int i) {
  Cpu &c = W.cpu[i];
  c.executed++;
  uint8_t *m = mem_of(i);
  // the code the IP runs: the organism's own memory, or a neighbour's genome
  const uint8_t *code = m;
  int clen = c.memlen;
  if (c.ip_cell >= 0) {
    const Cpu &h = W.cpu[c.ip_cell];
    if (h.len) {
      code = mem_of(c.ip_cell), clen = h.len;
      c.foreign = 1;
    } else {
      c.ip_cell = -1, c.ip = 0;  // the host is gone: back home
    }
  }
  int ip = c.ip;
  if (ip >= clen) ip %= clen;
  const uint8_t op = code[ip];
  int nx = ip + 1 == clen ? 0 : ip + 1;
  const uint8_t nop = code[nx];
  const bool mod = nop < 3;
  static const uint8_t NEXT3[3] = {1, 2, 0};
  // default register BX (1), default head IP (0); a following nop picks another and is skipped
  auto reg_arg = [&](int def) -> int {
    if (mod) {
      ip = nx;
      return nop;
    }
    return def;
  };
  // reads the label after the instruction and returns its complement
  auto read_label = [&](uint8_t *want) -> int {
    int k = 0, q = nx;
    while (k < MAXLABEL && code[q] < 3) {
      want[k++] = NEXT3[code[q]];
      ip = q;
      q = q + 1 == clen ? 0 : q + 1;
    }
    return k;
  };
  bool skip = false;
  switch (op) {
    case NOP_A: case NOP_B: case NOP_C: break;
    case IF_N_EQU: {
      int r = reg_arg(1);
      skip = !(c.reg[r] != c.reg[NEXT3[r]]);
      break;
    }
    case IF_LESS: {
      int r = reg_arg(1);
      skip = !(c.reg[r] < c.reg[NEXT3[r]]);
      break;
    }
    case IF_LABEL: {
      uint8_t want[MAXLABEL];
      int k = read_label(want);
      bool ok = k <= c.nhist;
      for (int j = 0; ok && j < k; j++) ok = c.hist[(c.hpos - k + j) & 7] == want[j];
      skip = !ok;
      break;
    }
    case MOV_HEAD: {
      int hd = reg_arg(0);
      if (hd == 0) {
        c.ip = c.flow, c.ip_cell = c.flow_cell;
        return;
      }
      int pos = c.flow < c.memlen ? c.flow : c.flow % c.memlen;
      if (hd == 1) c.rd = (uint8_t) pos;
      else c.wr = (uint8_t) pos;
      break;
    }
    case JMP_HEAD: {
      int hd = reg_arg(0);
      int32_t d = c.reg[2];
      if (hd == 0) {
        int64_t q = ((int64_t) ip + d) % clen;
        if (q < 0) q += clen;
        ip = (int) q;
      } else {
        int64_t q = ((int64_t) (hd == 1 ? c.rd : c.wr) + d) % c.memlen;
        if (q < 0) q += c.memlen;
        (hd == 1 ? c.rd : c.wr) = (uint8_t) q;
      }
      break;
    }
    case GET_HEAD: {
      int hd = reg_arg(0);
      c.reg[2] = hd == 0 ? c.ip : hd == 1 ? c.rd : c.wr;
      break;
    }
    case SET_FLOW: {
      int r = reg_arg(2);
      int64_t q = c.reg[r] % c.memlen;
      if (q < 0) q += c.memlen;
      c.flow = (uint8_t) q, c.flow_cell = -1;
      break;
    }
    case SHIFT_R: { int r = reg_arg(1); c.reg[r] = (int32_t) ((uint32_t) c.reg[r] >> 1); break; }
    case SHIFT_L: { int r = reg_arg(1); c.reg[r] = (int32_t) ((uint32_t) c.reg[r] << 1); break; }
    case INC: { int r = reg_arg(1); c.reg[r]++; break; }
    case DEC: { int r = reg_arg(1); c.reg[r]--; break; }
    case PUSH: {
      int r = reg_arg(1);
      Cold &o = W.cold[i];
      uint8_t &sp = o.sp[o.active];
      if (sp < STK) o.stk[o.active][sp++] = c.reg[r];
      else {
        memmove(o.stk[o.active], o.stk[o.active] + 1, (STK - 1) * 4);
        o.stk[o.active][STK - 1] = c.reg[r];
      }
      break;
    }
    case POP: {
      int r = reg_arg(1);
      Cold &o = W.cold[i];
      uint8_t &sp = o.sp[o.active];
      c.reg[r] = sp ? o.stk[o.active][--sp] : 0;
      break;
    }
    case SWAP_STK: W.cold[i].active ^= 1; break;
    case SWAP: {
      int r = reg_arg(1), o = NEXT3[r];
      std::swap(c.reg[r], c.reg[o]);
      break;
    }
    case ADD: { int r = reg_arg(1); c.reg[r] = c.reg[1] + c.reg[2]; break; }
    case SUB: { int r = reg_arg(1); c.reg[r] = c.reg[1] - c.reg[2]; break; }
    case NAND: { int r = reg_arg(1); c.reg[r] = ~(c.reg[1] & c.reg[2]); break; }
    case IO: {
      int r = reg_arg(1);
      const uint32_t *in = W.cold[i].in;
      uint16_t t = check_tasks((uint32_t) c.reg[r], in) & ~c.tasks_now;
      if (t) reward(i, c, t);
      c.reg[r] = (int32_t) in[c.in_ptr];
      c.in_ptr = NEXT3[c.in_ptr];
      break;
    }
    case H_ALLOC: {
      if (c.memlen != c.len) break;  // already allocated
      int extra = std::min(MAXLEN, 2 * (int) c.len);
      if (c.len + extra > MEMMAX) extra = MEMMAX - c.len;
      memset(m + c.len, NOP_A, extra);
      c.memlen = (uint8_t) (c.len + extra);
      c.reg[0] = c.len;
      break;
    }
    case H_DIVIDE: {
      c.ip = (uint8_t) nx;
      divide(i);
      return;
    }
    case H_COPY: {
      uint8_t v = m[c.rd];
      if (W.copy_mut && rnd() < W.copy_mut) v = (uint8_t) rnd_n(NUM_OPS);
      m[c.wr] = v;
      c.hist[c.hpos & 7] = v;
      c.hpos++;
      if (c.nhist < 8) c.nhist++;
      if (c.copied < 255) c.copied++;
      c.rd = (uint8_t) (c.rd + 1 == c.memlen ? 0 : c.rd + 1);
      c.wr = (uint8_t) (c.wr + 1 == c.memlen ? 0 : c.wr + 1);
      break;
    }
    case H_SEARCH: {
      uint8_t want[MAXLABEL];
      int k = read_label(want);
      int after = ip + 1 == clen ? 0 : ip + 1;
      if (k == 0) {  // no template: nothing to find (jumps need templates, as in Tierra)
        c.reg[1] = c.reg[2] = 0;
        break;
      }
      // search the genome the IP is in, then the organism's own, then the neighbours'
      int glen = c.ip_cell >= 0 ? clen : c.len;
      int from = after < glen ? after : after % glen;
      int at = find_template(code, glen, from, want, k);
      int cell = c.ip_cell;
      if (at < 0 && c.ip_cell >= 0) {
        at = find_template(m, c.len, 0, want, k);
        cell = -1;
      }
      if (at < 0) {
        int nb[8];
        neighbours(i, nb);
        int k0 = (int) rnd_n(8);
        for (int t = 0; t < 8 && at < 0; t++) {
          int j = nb[(k0 + t) & 7];
          const Cpu &h = W.cpu[j];
          if (!h.len || j == i) continue;
          at = find_template(mem_of(j), h.len, 0, want, k);
          if (at >= 0) cell = j;
        }
      }
      if (at < 0) {
        c.flow = (uint8_t) after, c.flow_cell = c.ip_cell;
        c.reg[1] = c.reg[2] = 0;
        break;
      }
      c.flow_cell = (int16_t) cell;
      int flen = cell < 0 ? c.memlen : W.cpu[cell].len;
      c.flow = (uint8_t) (at < flen ? at : at % flen);
      c.reg[1] = cell == c.ip_cell ? (at - k - from + glen) % glen : 0;
      c.reg[2] = k;
      break;
    }
  }
  if (skip) ip = ip + 1 == clen ? 0 : ip + 1;
  c.ip = (uint8_t) (ip + 1 == clen ? 0 : ip + 1);
}

EVO_HOT void divide(int i) {
  Cpu &c = W.cpu[i];
  if (c.memlen == c.len) return;  // nothing allocated
  int start = c.rd, end = c.wr;
  int clen = end - start, plen = start;
  if (clen < MINLEN || clen > MAXLEN || plen < MINLEN || plen > MAXLEN) return;
  if (c.copied * 10 < clen * 7) return;
  if (clen > 2 * plen || 2 * clen < plen) return;
  uint8_t child[MAXLEN + 1];
  uint8_t *m = mem_of(i);
  memcpy(child, m + start, clen);
  if (W.ins_mut && rnd() < W.ins_mut && clen < MAXLEN) {
    int at = (int) rnd_n(clen + 1);
    memmove(child + at + 1, child + at, clen - at);
    child[at] = (uint8_t) rnd_n(NUM_OPS);
    clen++;
  }
  if (W.del_mut && rnd() < W.del_mut && clen > MINLEN) {
    int at = (int) rnd_n(clen);
    memmove(child + at, child + at + 1, clen - at - 1);
    clen--;
  }
  // merit from the tasks done in this gestation
  float e = std::min(c.reward, 24.0f);
  float merit = exp2f(e);
  uint16_t tasks = c.tasks_now;
  uint16_t pgid = c.gid;
  Genotype &PG = W.gt[pgid];
  if (c.foreign) PG.parasite = 1;
  if (!PG.divided) {
    PG.divided = 1;
    // a lineage that gains a task (or turns parasite) gets a clearly new colour, so its sweep shows
    if ((tasks & ~PG.parent_tasks) && PG.parent_len) PG.hue = (uint8_t) (PG.hue + 40 + rnd_n(60));
  }
  gt_view(pgid);
  PG.tasks |= tasks;
  Cold &o = W.cold[i];
  uint32_t gen = o.generation + 1;
  o.offspring++;
  c.merit = merit;
  c.tasks_prev = tasks;
  // the child first, while the parent's genotype is still counted
  int j = birth_cell(i);
  if (j >= 0) place(j, child, clen, pgid, merit, tasks, gen);
  // the parent keeps [0, start)
  if (plen != c.len) {
    uint64_t h = ghash(m, plen);
    uint16_t g = gt_find(h);
    if (g == NIL) g = gt_new(h, plen, pgid);
    W.gt[g].count++;
    if (W.gt[g].count > W.gt[g].peak) W.gt[g].peak = W.gt[g].count;
    gt_dec(pgid);
    c.gid = g;
  }
  c.len = c.memlen = (uint8_t) plen;
  cpu_reset(c);
  cold_reset(o);
}

// ---- world ----------------------------------------------------------------------------------------------
inline void set_mutation(int level) {  // 0 low, 1 normal, 2 high
  static const double COPY[3] = {0.0025, 0.0075, 0.02}, INDEL[3] = {0.02, 0.05, 0.1};
  level = std::max(0, std::min(2, level));
  W.copy_mut = (uint32_t) (COPY[level] * 4294967296.0);
  W.ins_mut = W.del_mut = (uint32_t) (INDEL[level] * 4294967296.0);
}
inline void alloc_world() {
  if (W.cpu) return;
  W.cpu = (Cpu *) EVO_ALLOC(sizeof(Cpu) * MAXN + 32);
  W.cpu = (Cpu *) (((uintptr_t) W.cpu + 31) & ~(uintptr_t) 31);  // whole cache lines
  W.cold = (Cold *) EVO_ALLOC(sizeof(Cold) * MAXN);
  W.gview = (uint8_t *) EVO_ALLOC_FAST(NG);
  W.mem = (uint8_t *) EVO_ALLOC((size_t) MEMMAX * MAXN);
  W.gt = (Genotype *) EVO_ALLOC(sizeof(Genotype) * NG);
  W.bucket = (uint16_t *) EVO_ALLOC_FAST(4096 * 2);
  W.name_ctr = (uint16_t *) EVO_ALLOC_FAST((MAXLEN + 1) * 2);
  W.mull = (uint8_t *) EVO_ALLOC(MCOLS * MROWS);
  W.res = (float *) EVO_ALLOC(sizeof(float) * NTASK * MAXN);
  W.res_t = (uint32_t *) EVO_ALLOC(4 * MAXN);
  W.keep = (float *) EVO_ALLOC(4 * 2001);
}
inline void add_event(const char *text, int kind);
// A fresh world of w x h with one organism of genome g in the middle.
inline void reset(int w, int h, const uint8_t *g, int len, uint32_t start_update = 0) {
  alloc_world();
  W.w = std::min(w, MAXW), W.h = std::min(h, MAXH), W.n = W.w * W.h;
  for (int i = 0; i < MAXN; i++) W.cpu[i].len = W.cpu[i].memlen = 0, W.res_t[i] = start_update;
  for (int i = 0; i < MAXN * NTASK; i++) W.res[i] = 1.0f;
  gt_reset();
  W.update = start_update;
  W.executed = W.births = 0;
  W.st = Stats();
  W.st.update = start_update;
  W.parasites_on = false;
  W.last_dominant_name = 0xFFFF, W.last_dominant_len = 0;
  W.mcols = 0, W.m_interval = 8, W.m_next = start_update;
  memset(W.mull, 0, MCOLS * MROWS);
  int c = (W.h / 2) * W.w + W.w / 2;
  place(c, g, len, NIL, 1.0f, 0, 0);
}

// ---- statistics, events and the species history ----------------------------------------------------------------
inline void add_event(const char *text, int kind) {
  Event &e = W.ev[W.nev % 16];
  e.update = W.update, e.kind = (uint8_t) kind;
  snprintf(e.text, sizeof e.text, "%s", text);
  W.nev++;
}

inline void mull_sample() {
  auto &cnt = W.mull_hist_cnt;
  memset(cnt, 0, sizeof cnt);
  int pop = 0;
  for (int i = 0; i < W.n; i++) {
    const Cpu &c = W.cpu[i];
    if (!c.len) continue;
    const uint8_t v = W.gview[c.gid];
    cnt[(v & 0x7F) * 127 / 128][v >> 7]++;
    pop++;
  }
  if (W.mcols == MCOLS) {  // full: keep every other column and sample half as often
    for (int k = 0; k < MCOLS / 2; k++) {
      memcpy(W.mull + k * MROWS, W.mull + (2 * k + 1) * MROWS, MROWS);
      W.mull_update[k] = W.mull_update[2 * k + 1];
    }
    W.mcols = MCOLS / 2;
    W.m_interval *= 2;
  }
  uint8_t *col = W.mull + W.mcols * MROWS;
  W.mull_update[W.mcols] = W.update;
  // rows from the bottom up, filled in hue order; the empty part of the world stays on top
  int row = 0, acc = 0;
  memset(col, 0, MROWS);
  for (int b = 0; b < 127; b++)
    for (int p = 0; p < 2; p++) {
      int n = cnt[b][p];
      if (!n) continue;
      acc += n;
      int to = (int) ((int64_t) acc * MROWS / W.n);
      for (; row < to && row < MROWS; row++) col[MROWS - 1 - row] = (uint8_t) ((1 + b) | (p ? 0x80 : 0));
    }
  W.mcols++;
}

inline void compute_stats() {
  Stats &s = W.st;
  s.update = W.update;
  int pop = 0, par = 0;
  int64_t len_sum = 0, gen_sum = 0;
  int tc[NTASK] = {};
  for (int i = 0; i < W.n; i++) {
    const Cpu &c = W.cpu[i];
    if (!c.len) continue;
    pop++;
    len_sum += c.len, gen_sum += W.cold[i].generation;
    if (W.gview[c.gid] & 0x80) par++;
    if (c.tasks_prev)
      for (int k = 0; k < NTASK; k++)
        if (c.tasks_prev & (1 << k)) tc[k]++;
  }
  uint16_t top = NIL;
  int topc = 0;
  for (int g = 0; g < NG; g++)
    if (W.gt[g].used && W.gt[g].count > topc) topc = W.gt[g].count, top = (uint16_t) g;
  s.pop = pop, s.parasites = par, s.types = W.types;
  s.top = top, s.top_count = topc, s.top_len = top != NIL ? W.gt[top].len : 0;
  s.mean_len = pop ? (float) len_sum / pop : 0;
  s.mean_gen = pop ? (float) gen_sum / pop : 0;
  memcpy(s.task_orgs, tc, sizeof tc);
  char t[32];
  // tasks: established at 1% of the population (at least 3 organisms); lost at none
  int need = std::max(3, pop / 100);
  for (int k = 0; k < NTASK; k++) {
    uint16_t b = 1 << k;
    if (!(s.tasks_now & b) && tc[k] >= need) {
      s.tasks_now |= b;
      if (!(s.tasks_seen & b)) snprintf(t, sizeof t, "NEW TASK: %s", TASK_NAMES[k]), add_event(t, 2);
      else snprintf(t, sizeof t, "TASK BACK: %s", TASK_NAMES[k]), add_event(t, 2);
      s.tasks_seen |= b;
    } else if ((s.tasks_now & b) && tc[k] == 0) {
      s.tasks_now &= ~b;
      snprintf(t, sizeof t, "TASK LOST: %s", TASK_NAMES[k]), add_event(t, 0);
    }
  }
  // parasites: over 5% after being under 1%, gone under 0.5%
  if (pop > 50) {
    if (!W.parasites_on && par * 20 > pop) W.parasites_on = true, add_event("PARASITES", 1);
    else if (W.parasites_on && par * 200 < pop) W.parasites_on = false, add_event("PARASITES GONE", 1);
  }
  // a new genotype holding a third of the world
  if (top != NIL && topc * 3 > pop && pop > 50) {
    const Genotype &G = W.gt[top];
    if (G.name != W.last_dominant_name || G.len != W.last_dominant_len) {
      W.last_dominant_name = G.name, W.last_dominant_len = G.len;
      char nm[8];
      gt_name(nm, G.len, G.name);
      snprintf(t, sizeof t, "DOMINANT %s", nm);
      add_event(t, 4);
    }
  }
}

// One update: every organism gets on average SLICE instructions, in proportion to its merit.
// Returns false when the world is empty (the caller reseeds it).
EVO_HOT bool step() {
  double total = 0;
  int alive = 0;
  for (int i = 0; i < W.n; i++)
    if (W.cpu[i].len) total += W.cpu[i].merit, alive++;
  if (!alive) return false;
  float scale = (float) (SLICE * alive / total);
  int start = (int) rnd_n(W.n), stride = 7919 % W.n;
  for (int k = 0, i = start; k < W.n; k++, i += stride) {
    if (i >= W.n) i -= W.n;
    Cpu &c = W.cpu[i];
    if (!c.len) continue;
    c.credit += scale * c.merit;
    int steps = (int) c.credit;
    c.credit -= steps;
    for (int s = 0; s < steps; s++) {
      exec(i);
      if (c.executed > (uint32_t) AGE_LIMIT * c.len) {
        kill(i);
        break;
      }
    }
    W.executed += steps;
  }
  W.update++;
  if (W.update >= W.m_next) {
    mull_sample();
    W.m_next = W.update + W.m_interval;
  }
  return true;
}

}  // namespace evo

#ifdef ESP_PLATFORM
#pragma GCC pop_options
#endif
