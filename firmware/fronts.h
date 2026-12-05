// Fronts: the real 10 m wind as particle streams coloured by the air temperature they carry, so cold and warm
// fronts show as colour edges sweeping across the map. Same 16 regions as Wind. Steps now, +3, +6, +9, +12,
// +18, +24 h. Screen and touch: flowfw.h. Data: companion/sensecap/fronts.py through the set_fronts action;
// field bytes per node: east and north wind in mph (+128), temperature in F + 60.
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#define FLOW_MAP_H 420
#define FLOW_PARTICLES 2600
#define FLOW_NV 16
#define FFW_NS 7
#include "pixels.h"
#include "flow.h"
#include "flowfw.h"

namespace fronts {

static const float BREAK[7] = {5, 20, 32, 45, 58, 70, 82};  // F
static const uint32_t RAMP[8] = {0xC59BFF, 0x6F7DFF, 0x3FAEFF, 0x3FE0C8, 0x8FE35A, 0xF4DA4A, 0xFF9838, 0xFF4B55};

inline bool style(const flow::Sample &s, const flow::Particle &p, float &dx, float &dy, int &c) {
  float sp = sqrtf(s.u * s.u + s.v * s.v), t = s.a - 60;
  c = 0;
  while (c < 7 && t >= BREAK[c]) c++;
  if (sp < 0.5f) {
    dx = dy = 0;
    return true;
  }
  float k = ffw::k_of(sp);
  dx = s.u * k, dy = -s.v * k;
  return true;
}

inline void init() {
  ffw::cfg.ramp = RAMP;
  ffw::cfg.gamma = 1.3f;
  ffw::cfg.marks[2] = "20";
  ffw::cfg.marks[4] = "45";
  ffw::cfg.marks[6] = "70";
  ffw::cfg.unit = "*F";
  ffw::cfg.style = style;
  ffw::cfg.pref_key = 0x46524E54u;
  ffw::make_k(0.20f, 1.0f, 0.7f);  // Wind's speeds
  ffw::init();
}

}  // namespace fronts
