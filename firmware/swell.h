// Swell: the real ocean waves as short curved crest lines moving with the waves over a set of sea regions (North
// Atlantic, Gulf of Maine, New England, Hatteras, the Caribbean, California, Hawaii, North Pacific). Each crest
// lies across the direction of travel and comes in a train of three; spacing and pace grow with the period,
// length and colour with the height (blue under 1 ft through green and yellow to red and violet over 18 ft).
// Direction and period are the primary swell's where it is at least half the sea, otherwise the whole sea's.
// Steps now, +6, +12, +24, +48 h. Screen and touch: flowfw.h. Data: companion/sensecap/swell.py through the
// set_swell action; field bytes per node: east and north of the travel direction times period x 6 (+128), wave
// height in 0.1 m.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#define FLOW_MAP_H 420
#define FLOW_PARTICLES 350
#define FLOW_NV 16
#define FFW_NS 5
#include "pixels.h"
#include "flow.h"
#include "flowfw.h"

namespace swell {

static const float BREAK[7] = {1, 2, 3, 5, 8, 12, 18};  // feet
static const uint32_t RAMP[8] = {0x3A6EA8, 0x35A9D6, 0x3FD9B4, 0x9BE35A, 0xF4DA4A, 0xFF9838, 0xFF4B55, 0xF58CFF};
static const int TRAIN = 3;
inline float PACE = 0.045f;  // pixels a frame per second of period

// One crest: a line across the travel direction (ux, uy), bowed back at its ends.
inline void crest(float cx, float cy, float ux, float uy, float hl, int b, int c) {
  int n = (int) hl;
  for (int t = -n; t <= n; t++) {
    float e = (float) t / (hl + 1), bow = 0.25f * hl * e * e;
    float x = cx - uy * t - ux * bow, y = cy + ux * t - uy * bow;
    if (!ffw::wet(x, y)) continue;
    int bt = (int) (b * (1 - e * e));
    if (bt < 2) continue;
    flow::mark((int) x, (int) y, (uint8_t) ((c & 7) << 5 | bt));
  }
}

inline void step(const flow::Field &f) {
  if (!f.ok) return;
  for (int n = 0; n < flow::NP; n++) {
    flow::Particle &p = flow::parts[n];
    if (p.age >= p.life) {
      p.x = px::frand() * flow::W, p.y = px::frand() * ffw::MAP_H;
      p.age = 0;
      uint32_t r = px::rnd();
      p.life = 70 + r % 120;
      p.bright = (r & 3) == 0 ? 31 : (r & 3) == 1 ? 26 : 21;
      p.phase = r >> 8;
      if (!ffw::wet(p.x, p.y)) p.life = 2 + (r >> 16) % 10, p.age = p.life;  // try elsewhere soon
      continue;
    }
    flow::Sample s = flow::sample(f, p.x, p.y);
    float m = sqrtf(s.u * s.u + s.v * s.v);
    if (m < 6 || s.a < 1 || !ffw::wet(p.x, p.y)) {
      p.age = p.life;
      continue;
    }
    float period = m / 6, ux = s.u / m, uy = -s.v / m, feet = s.a * 0.328f;
    int c = 0;
    while (c < 7 && feet >= BREAK[c]) c++;
    float gap = 8 + 1.5f * period, hl = 8 + std::min(16.0f, feet * 1.2f);
    int b = p.bright;
    if (p.age < 8) b = b * (p.age + 1) / 9;
    int left = p.life - p.age;
    if (left < 12) b = b * left / 12;
    for (int k = 0; k < TRAIN; k++)
      crest(p.x - ux * gap * k, p.y - uy * gap * k, ux, uy, hl - k * 1.5f, b * (TRAIN + 1 - k) / (TRAIN + 1), c);
    p.x += ux * PACE * period, p.y += uy * PACE * period;
    p.age++;
    if (p.x < -2 || p.y < -2 || p.x >= flow::W + 2 || p.y >= ffw::MAP_H + 2) p.age = p.life;
  }
}

inline void init() {
  ffw::cfg.ramp = RAMP;
  ffw::cfg.gamma = 1.2f;
  ffw::cfg.decay = 5;
  ffw::cfg.marks[1] = "1";
  ffw::cfg.marks[3] = "3";
  ffw::cfg.marks[5] = "8";
  ffw::cfg.marks[7] = "18";
  ffw::cfg.unit = "FT";
  ffw::cfg.custom_step = step;
  ffw::cfg.pref_key = 0x5357454Cu;
  ffw::init();
}

}  // namespace swell
