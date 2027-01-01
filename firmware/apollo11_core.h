// Apollo 11: what the board knows. Opens the parts of apollo11.bin: the words, the flight path, the Moon and the Sun,
// and the pictures. No drawing here; apollo11_draw.h does that.
#pragma once
#include "pixels.h"
#include "apollo11_data.h"
#include <cstdio>
#include <cstdlib>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_jpeg_common.h"
#include "esp_jpeg_dec.h"
#include "esp_heap_caps.h"
#include "esphome/core/log.h"
// Inner loops run from IRAM and at -O2: code in flash is read through a cache the display shares.
#define A11_HOT IRAM_ATTR __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize("O2")
#else
#include "esphome/core/log.h"
#define A11_HOT inline
#endif

#ifdef _WIN32
__asm__(".section .rdata,\"dr\"\n.balign 4\n.globl apollo11_bin\napollo11_bin:\n.incbin \"apollo11/apollo11.bin\"\n.text\n");
#else
__asm__(".section .rodata.apollo11_bin,\"a\"\n.balign 4\n.globl apollo11_bin\napollo11_bin:\n"
        ".incbin \"../src/apollo11/apollo11.bin\"\n"
        ".previous\n");
#endif
extern "C" const uint8_t apollo11_bin[];

namespace apollo11 {
using px::H;
using px::W;

template <class T, int N> constexpr int count(const T (&)[N]) { return N; }
inline const uint8_t *part(int i) { return apollo11_bin + PARTS[i].at; }

inline void *slow_alloc(size_t n) {
#ifdef ESP_PLATFORM
  void *p = heap_caps_aligned_alloc(64, (n + 63) & ~63, MALLOC_CAP_SPIRAM);
#else
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
#endif
  if (p) memset(p, 0, n);
  return p;
}
inline void *fast_alloc(size_t n) {
#ifdef ESP_PLATFORM
  void *p = heap_caps_aligned_alloc(16, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (p) {
    memset(p, 0, n);
    return p;
  }
#endif
  return slow_alloc(n);
}

// ---- deflate --------------------------------------------------------------------------------------------------------
// The words are packed with plain deflate (RFC 1951). Small and slow is fine: a block is opened every few minutes.
struct Inflate {
  const uint8_t *in, *end;
  uint8_t *out;
  int n = 0, cap;
  uint32_t hold = 0;
  int held = 0;
  struct Codes { uint16_t count[16], symbol[288]; };

  int bits(int k) {
    while (held < k) hold |= (uint32_t) (in < end ? *in++ : 0) << held, held += 8;
    const int v = hold & ((1u << k) - 1);
    hold >>= k, held -= k;
    return v;
  }
  static void build(Codes &c, const uint8_t *len, int n) {
    memset(c.count, 0, sizeof(c.count));
    for (int i = 0; i < n; i++) c.count[len[i]]++;
    uint16_t at[16] = {};
    for (int i = 1; i < 15; i++) at[i + 1] = at[i] + c.count[i];
    for (int i = 0; i < n; i++)
      if (len[i]) c.symbol[at[len[i]]++] = i;
    c.count[0] = 0;
  }
  int symbol(const Codes &c) {
    int code = 0, first = 0, index = 0;
    for (int k = 1; k < 16; k++) {
      code |= bits(1);
      const int m = c.count[k];
      if (code - m < first) return c.symbol[index + code - first];
      index += m, first = (first + m) << 1, code <<= 1;
    }
    return -1;
  }
  bool run() {
    static const uint16_t LEN[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t LEN_X[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t DIST[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t DIST_X[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static const uint8_t ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    static Codes lit, dist;  // too big for a task's stack
    for (int last = 0; !last;) {
      last = bits(1);
      const int kind = bits(2);
      uint8_t len[320] = {};
      if (kind == 1) {
        for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        build(lit, len, 288);
        memset(len, 5, 30);
        build(dist, len, 30);
      } else if (kind == 2) {
        const int nl = bits(5) + 257, nd = bits(5) + 1, nc = bits(4) + 4;
        for (int i = 0; i < nc; i++) len[ORDER[i]] = bits(3);
        build(lit, len, 19);
        memset(len, 0, sizeof(len));
        for (int i = 0; i < nl + nd;) {
          const int s = symbol(lit);
          if (s < 0) return false;
          if (s < 16) {
            len[i++] = s;
            continue;
          }
          const int v = s == 16 && i ? len[i - 1] : 0;
          int k = s == 16 ? 3 + bits(2) : s == 17 ? 3 + bits(3) : 11 + bits(7);
          while (k-- && i < nl + nd) len[i++] = v;
        }
        build(dist, len + nl, nd);
        build(lit, len, nl);
      } else {
        return false;  // zlib never stores text of this kind unpacked
      }
      for (int s; (s = symbol(lit)) != 256;) {
        if (s < 0 || n >= cap) return false;
        if (s < 256) {
          out[n++] = s;
          continue;
        }
        if ((s -= 257) >= 29) return false;
        int k = LEN[s] + bits(LEN_X[s]);
        const int d = symbol(dist);
        if (d < 0 || d >= 30) return false;
        const int back = DIST[d] + bits(DIST_X[d]);
        if (back > n || n + k > cap) return false;
        for (; k--; n++) out[n] = out[n - back];
      }
    }
    return true;
  }
};

// ---- the words ------------------------------------------------------------------------------------------------------
struct Call {
  int32_t t;
  uint8_t voice, flags;  // flags 1: the time is worked out, not stated
  uint16_t len;
  const char *text;      // not ended by a zero; stays good until two other blocks have been opened
};
struct Block {
  int32_t t;
  uint32_t at;
  uint16_t packed, size, calls, first;
};
struct Words {
  int blocks = 0, calls = 0;
  const Block *index = nullptr;
  const uint8_t *body = nullptr;
  struct Open { int block = -1; uint8_t *data = nullptr; uint32_t used = 0; } open[3];
  uint32_t uses = 0;
  bool broken = false;

  void begin() {
    const uint8_t *p = part(P_WORDS);
    blocks = ((const uint32_t *) p)[0], calls = ((const uint32_t *) p)[1];
    index = (const Block *) (p + 8), body = p + 8 + blocks * sizeof(Block);
    for (Open &o : open) o.data = (uint8_t *) slow_alloc(33000);
  }
  const uint8_t *data(int b) {
    Open *o = &open[0];
    for (Open &k : open) {
      if (k.block == b) {
        k.used = ++uses;
        return k.data;
      }
      if (k.used < o->used) o = &k;
    }
    Inflate z;
    z.in = body + index[b].at, z.end = z.in + index[b].packed, z.out = o->data, z.cap = 33000;
    if (!z.run() || z.n != index[b].size) broken = true, memset(o->data, 0, 33000);
    o->block = b, o->used = ++uses;
    return o->data;
  }
  Call get(int i) {
    i = std::max(0, std::min(calls - 1, i));
    int a = 0, b = blocks - 1;
    while (a < b) {
      const int m = (a + b + 1) / 2;
      if (index[m].first <= i) a = m; else b = m - 1;
    }
    struct Row { int32_t t; uint8_t voice, flags; uint16_t len; };
    const Row *r = (const Row *) data(a);
    const char *s = (const char *) (r + index[a].calls);
    const int k = i - index[a].first;
    for (int j = 0; j < k; j++) s += r[j].len;
    return {r[k].t, r[k].voice, r[k].flags, r[k].len, s};
  }
  // The last call that began by t, or -1.
  int at(double t) {
    int a = -1, b = blocks - 1;
    while (a < b) {
      const int m = (a + b + 1) / 2;
      if (index[m].t <= t) a = m; else b = m - 1;
    }
    if (a < 0) return -1;
    struct Row { int32_t t; uint8_t voice, flags; uint16_t len; };
    const Row *r = (const Row *) data(a);
    int lo = 0, hi = index[a].calls - 1;
    while (lo < hi) {
      const int m = (lo + hi + 1) / 2;
      if (r[m].t <= t) lo = m; else hi = m - 1;
    }
    return index[a].first + lo;
  }
};
inline Words words;

// ---- vectors --------------------------------------------------------------------------------------------------------
struct V3 { float x, y, z; };
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float len(V3 a) { return sqrtf(dot(a, a)); }
inline V3 unit(V3 a) { return a * (1 / std::max(1e-9f, len(a))); }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline V3 turn_z(V3 a, float w) { return {a.x * cosf(w) - a.y * sinf(w), a.x * sinf(w) + a.y * cosf(w), a.z}; }
struct Axes { V3 x, y, z; };  // rows: a body's own axes seen in the sky's
inline V3 into(const Axes &m, V3 v) { return {dot(m.x, v), dot(m.y, v), dot(m.z, v)}; }
inline V3 out_of(const Axes &m, V3 v) { return m.x * v.x + m.y * v.y + m.z * v.z; }

// ---- the flight -----------------------------------------------------------------------------------------------------
// Everything is in kilometres from the Earth's centre, z to the north pole, x and y fixed among the stars.
static constexpr float R_EARTH = 6371.0f, R_MOON = 1737.4f, DEG = 57.29578f, MILE = 1.609344f;
static const int32_t INSERTION = 709, TLI = 9856, TLI_END = 10203, LOI = 272990, LOI_END = 273348, TEI = 487422,
                     TEI_END = 487573, ENTRY = 702186, SPLASH = 703115;
static const int32_t TO_MOON = 221998, FROM_MOON = 533243;  // where Houston began and stopped measuring speed from the Moon

struct Knot { float t; V3 r, v; };
struct Turn { float lon, lat, alt; };
struct SkyRow { V3 moon, moon_v, sun; float m[9]; };
struct Flight {
  int nk = 0, no = 0, ns = 0;
  const Knot *k = nullptr;
  const Turn *o = nullptr;
  const SkyRow *s = nullptr;
  float o0 = 0, od = 1, s0 = 0, sd = 1;
  void begin() {
    const uint8_t *p = part(P_PATH);
    nk = *(const uint32_t *) p, k = (const Knot *) (p + 4);
    p = part(P_ORBIT), no = *(const uint32_t *) p, o0 = ((const float *) p)[1], od = ((const float *) p)[2], o = (const Turn *) (p + 12);
    p = part(P_SKY), ns = *(const uint32_t *) p, s0 = ((const float *) p)[1], sd = ((const float *) p)[2], s = (const SkyRow *) (p + 12);
  }
};
inline Flight flight;

inline void curve(float x, float h, V3 a, V3 va, V3 b, V3 vb, V3 &r, V3 &v) {
  const float y = 1 - x;
  r = a * ((1 + 2 * x) * y * y) + va * (x * y * y * h) + b * (x * x * (3 - 2 * x)) + vb * (x * x * (x - 1) * h);
  v = (b - a) * (6 * x * y / h) + va * (y * (1 - 3 * x)) + vb * (x * (3 * x - 2));
}
struct Sky { V3 moon, moon_v, sun; Axes moon_axes; float greenwich; };
inline Sky sky_at(double t) {
  const float q = std::max(0.0f, std::min(flight.ns - 1.001f, (float) ((t - flight.s0) / flight.sd)));
  const int i = (int) q;
  const float x = q - i;
  const SkyRow &a = flight.s[i], &b = flight.s[i + 1];
  Sky s;
  curve(x, flight.sd, a.moon, a.moon_v, b.moon, b.moon_v, s.moon, s.moon_v);
  s.sun = unit(a.sun * (1 - x) + b.sun * x);
  auto col = [&](int c) { return unit(V3{a.m[c], a.m[c + 3], a.m[c + 6]} * (1 - x) + V3{b.m[c], b.m[c + 3], b.m[c + 6]} * x); };
  s.moon_axes = {col(0), col(1), col(2)};
  s.greenwich = (float) fmod(GREENWICH + EARTH_TURN * t, 6.283185307179586);
  return s;
}
inline Axes earth_axes(const Sky &s) {
  const float c = cosf(s.greenwich), n = sinf(s.greenwich);
  return {{c, n, 0}, {-n, c, 0}, {0, 0, 1}};
}
inline bool round_moon(double t) { return t >= LOI_END && t < TEI; }

// Longitude under Columbia (it keeps falling as the turns go by), latitude and height.
inline Turn over_moon(double t) {
  const float q = std::max(0.0f, std::min(flight.no - 1.001f, (float) ((t - flight.o0) / flight.od)));
  const int i = (int) q;
  const float x = q - i;
  const Turn &a = flight.o[i], &b = flight.o[i + 1];
  return {a.lon + (b.lon - a.lon) * x, a.lat + (b.lat - a.lat) * x, a.alt + (b.alt - a.alt) * x};
}
inline V3 ball(float lat, float lon) {
  lat /= DEG, lon /= DEG;
  return {cosf(lat) * cosf(lon), cosf(lat) * sinf(lon), sinf(lat)};
}
// Where Apollo 11 was (Columbia, when there were two ships), and how fast.
inline void place(double t, const Sky &s, V3 &r, V3 &v) {
  if (round_moon(t)) {
    const Turn a = over_moon(t), b = over_moon(t + 20);
    const V3 p = ball(a.lat, a.lon) * (R_MOON + a.alt), q = ball(b.lat, b.lon) * (R_MOON + b.alt);
    r = s.moon + out_of(s.moon_axes, p);
    v = s.moon_v + out_of(s.moon_axes, q - p) * (1 / 20.0f);
    return;
  }
  const Knot *k = flight.k;
  if (t <= 0.01 || t >= k[flight.nk - 1].t) {  // on the pad, or in the sea: carried round by the Earth
    const Knot &e = t <= 0.01 ? k[0] : k[flight.nk - 1];
    r = turn_z(e.r, (float) (EARTH_TURN * (t - e.t)));
    v = cross({0, 0, (float) EARTH_TURN}, r);
    return;
  }
  int a = 0, b = flight.nk - 2;
  while (a < b) {
    const int m = (a + b + 1) / 2;
    if (k[m].t <= t) a = m; else b = m - 1;
  }
  const float h = std::max(0.001f, k[a + 1].t - k[a].t);
  curve(std::min(1.0f, (float) (t - k[a].t) / h), h, k[a].r, k[a].v, k[a + 1].r, k[a + 1].v, r, v);
}

struct Now {  // the flight at one moment, worked out once a frame
  double t = 0;
  Sky sky;
  V3 r, v;
  Turn turn;                        // when round_moon
  float earth_mi, moon_mi, mph;     // heights above the ground, and speed as Houston gave it: see the guide
};
inline Now now_at(double t) {
  Now n;
  n.t = t, n.sky = sky_at(t);
  place(t, n.sky, n.r, n.v);
  n.turn = round_moon(t) ? over_moon(t) : Turn{0, 0, 0};
  const float far_ = len(n.r), z = n.r.z / far_;  // the Earth is 21 km thinner through the poles
  n.earth_mi = t <= 0 || t >= SPLASH ? 0 : std::max(0.0f, far_ - 6378.1f * (1 - z * z / 298.3f)) / MILE;
  n.moon_mi = (round_moon(t) ? n.turn.alt : std::max(0.0f, len(n.r - n.sky.moon) - R_MOON)) / MILE;
  V3 v = n.v;
  if (t < INSERTION || t >= ENTRY) v = v - cross({0, 0, (float) EARTH_TURN}, n.r);  // against the ground below
  else if (t >= TO_MOON && t < FROM_MOON) v = v - n.sky.moon_v;
  n.mph = len(v) * 3600 / MILE;
  if (t <= 0 || t >= SPLASH) n.mph = 0;
  return n;
}

inline const Span *hidden(double t) {
  for (const Span &s : HIDDEN)
    if (t >= s.from && t < s.to) return &s;
  return nullptr;
}
template <class T, int N> inline int latest(const T (&list)[N], double t) {  // the last entry whose time has come, or -1
  int a = -1;
  for (int i = 0; i < N && list[i].t <= t; i++) a = i;
  return a;
}

inline bool on_moon(double t) { return t >= 369940 && t < 447721; }  // Eagle
// Nobody can be heard. While Eagle stands on the Moon it has Houston in view, wherever Columbia is.
inline bool no_radio(double t) { return hidden(t) && !on_moon(t); }

inline float eagle_feet(double t) {
  const int i = latest(DESCENT, t), n = count(DESCENT);
  if (i < 0) return DESCENT[0].feet;
  if (i >= n - 1) return 0;
  return DESCENT[i].feet + (DESCENT[i + 1].feet - DESCENT[i].feet) * (float) (t - DESCENT[i].t) / (DESCENT[i + 1].t - DESCENT[i].t);
}

// ---- pictures -------------------------------------------------------------------------------------------------------
// Opens a JPEG one block of rows at a time and hands the rows over, 24 bits a pixel. On the PC the preview tool opens
// them beforehand.
#ifdef ESP_PLATFORM
struct Picture {
  jpeg_dec_handle_t dec = nullptr;
  jpeg_dec_io_t io{};
  uint8_t *out = nullptr;
  size_t room = 0;
  int part_no = 0, w = 0, h = 0, y = 0, step = 0;
  void close() {
    if (dec) jpeg_dec_close(dec);
    if (out) heap_caps_free(out);
    dec = nullptr, out = nullptr, room = 0;
  }
  bool begin(int i, int wide, int high) {
    if (dec && y < h) jpeg_dec_close(dec), dec = nullptr;  // the last one was left half open
    part_no = i, w = wide, h = high, y = h;
    if (!dec) {
      jpeg_dec_config_t c = DEFAULT_JPEG_DEC_CONFIG();
      c.block_enable = true;
      if (jpeg_dec_open(&c, &dec) != JPEG_ERR_OK) return dec = nullptr, false;
    }
    const size_t need = w * 16 * 3;
    if (need > room) {
      if (out) heap_caps_free(out);
      out = (uint8_t *) (w > 480 ? slow_alloc(need) : fast_alloc(need)), room = out ? need : 0;
    }
    io = {};
    io.inbuf = (uint8_t *) part(i), io.inbuf_len = PARTS[i].size, io.outbuf = out;
    jpeg_dec_header_info_t info{};
    int n = 0;
    const bool ok = out && jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK && info.width == w && info.height == h &&
                    jpeg_dec_get_process_count(dec, &n) == JPEG_ERR_OK && n > 0 && h / n <= 16;
    if (ok) y = 0, step = h / n;
    else ESP_LOGW("apollo11", "picture %d did not open", i);
    return ok;
  }
  template <class F> bool next(F row) {  // false when there are no more rows
    if (y >= h) return false;
    if (jpeg_dec_process(dec, &io) != JPEG_ERR_OK) return ESP_LOGW("apollo11", "picture %d broke off", part_no), jpeg_dec_close(dec), dec = nullptr, y = h, false;
    for (int k = 0; k < step; k++) row(y + k, (const uint8_t *) out + k * w * 3);
    y += step;
    return true;
  }
};
#else
struct Picture {
  FILE *f = nullptr;
  std::string line;
  int w = 0, h = 0, y = 0;
  void close() {
    if (f) fclose(f);
    f = nullptr;
  }
  bool begin(int i, int wide, int high) {
    close();
    const char *dir = getenv("APOLLO11_RAW");
    f = fopen((std::string(dir ? dir : ".") + "/" + std::to_string(i) + ".rgb").c_str(), "rb");
    w = wide, h = high, y = 0, line.assign(w * 3, 0);
    return f != nullptr;
  }
  template <class F> bool next(F row) {
    if (!f || y >= h) return close(), false;
    for (int k = 0; k < 16 && fread(&line[0], 1, w * 3, f) == (size_t) w * 3; k++) row(y + k, (const uint8_t *) line.data());
    y += 16;
    return true;
  }
};
#endif
template <class F> inline bool open_jpeg(Picture &p, int i, int w, int h, F row) {  // all of it at once
  if (!p.begin(i, w, h)) return false;
  while (p.next(row)) {}
  return true;
}
static const uint8_t BAYER[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};  // hides the steps of 16-bit colour
inline uint16_t dither(int x, int y, int r, int g, int b) {
  const int d = BAYER[(y & 3) * 4 + (x & 3)];
  r = std::min(255, r + (d >> 1)), g = std::min(255, g + (d >> 2)), b = std::min(255, b + (d >> 1));
  return (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3;
}

}  // namespace apollo11
