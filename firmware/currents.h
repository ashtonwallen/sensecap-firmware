// Ocean Currents: the real surface ocean current, tides included, as particle streams over a set of sea regions
// (Gulf of Maine, Bay of Fundy, Cape Cod, the Gulf Stream and others). Particles stay on the water; colour is
// speed (slow blue through green and yellow to red). Steps every 2 hours through +12 h, so the tide can be seen
// turning. Screen and touch: flowfw.h. Data: companion/sensecap/currents.py through the set_currents action;
// field bytes per node: east and north speed in 0.05 mph steps (+128), speed in 0.05 mph steps.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#define FLOW_MAP_H 420
#define FLOW_PARTICLES 2600
#define FLOW_NV 32
#define FFW_NS 7
#include "pixels.h"
#include "flow.h"
#include "flowfw.h"

namespace currents {

static const float UNIT = 0.05f;  // mph per field step
static const float BREAK[7] = {0.2f, 0.4f, 0.7f, 1.0f, 1.5f, 2.2f, 3.0f};  // mph
static const uint32_t RAMP[8] = {0x2E5C8F, 0x3592C8, 0x3FC9D6, 0x3FD99A, 0x9BE35A, 0xF4DA4A, 0xFF9838, 0xFF4B55};

inline bool style(const flow::Sample &s, const flow::Particle &p, float &dx, float &dy, int &c) {
  float spu = sqrtf(s.u * s.u + s.v * s.v), sp = spu * UNIT;
  c = 0;
  while (c < 7 && sp >= BREAK[c]) c++;
  if (sp < 0.03f) {
    dx = dy = 0;
    return true;
  }
  float k = ffw::k_of(spu);
  dx = s.u * k, dy = -s.v * k;
  return true;
}

inline void init() {
  ffw::cfg.ramp = RAMP;
  ffw::cfg.gamma = 1.3f;
  ffw::cfg.marks[2] = ".4";
  ffw::cfg.marks[4] = "1";
  ffw::cfg.marks[6] = "2.2";
  ffw::cfg.unit = "MPH";
  ffw::cfg.style = style;
  ffw::cfg.sea_only = true;
  ffw::cfg.pref_key = 0x43555252u;
  ffw::make_k(1.0f, UNIT, 0.6f);  // 1 mph: 1 px a frame; 0.2 mph: 0.4 px
  ffw::init();
}

}  // namespace currents
