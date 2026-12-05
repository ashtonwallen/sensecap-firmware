// Jet Stream: the real wind near 250 hPa (about 34,000 ft) as particle streams over wide regions (North
// America, the North Atlantic and Pacific, East Asia, Europe), coloured by speed up to 180 mph and more. Steps
// now, +3, +6, +12, +24 h. Screen and touch: flowfw.h. Data: companion/sensecap/jetstream.py through the
// set_jetstream action; field bytes per node: east and north speed in 2 mph steps (+128), speed in 2 mph steps.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#define FLOW_MAP_H 420
#define FLOW_PARTICLES 2600
#define FLOW_NV 16
#define FFW_NS 5
#include "pixels.h"
#include "flow.h"
#include "flowfw.h"

namespace jetstream {

static const float UNIT = 2.0f;  // mph per field step
static const float BREAK[7] = {50, 70, 90, 110, 130, 150, 180};  // mph
static const uint32_t RAMP[8] = {0x34506E, 0x3A6EA8, 0x35A9D6, 0x3FD9B4, 0x9BE35A, 0xF4DA4A, 0xFF7A3D, 0xF58CFF};

inline bool style(const flow::Sample &s, const flow::Particle &p, float &dx, float &dy, int &c) {
  float spu = sqrtf(s.u * s.u + s.v * s.v), sp = spu * UNIT;
  c = 0;
  while (c < 7 && sp >= BREAK[c]) c++;
  if (sp < 3) {
    dx = dy = 0;
    return true;
  }
  float k = ffw::k_of(spu);
  dx = s.u * k, dy = -s.v * k;
  return true;
}

inline void init() {
  ffw::cfg.ramp = RAMP;
  ffw::cfg.gamma = 1.35f;
  ffw::cfg.marks[2] = "70";
  ffw::cfg.marks[4] = "110";
  ffw::cfg.marks[6] = "150";
  ffw::cfg.unit = "MPH";
  ffw::cfg.style = style;
  ffw::cfg.pref_key = 0x4A455453u;
  ffw::make_k(0.09f, UNIT, 0.7f);  // 50 mph: 1.4 px a frame; 150 mph: 3 px
  ffw::init();
}

}  // namespace jetstream
