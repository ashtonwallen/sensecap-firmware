// Storm Flow: the real 10 m wind as particle streams carrying the precipitation, so a snow or rain band shows as
// bright, dense streams sweeping across the map while the dry air around it stays a sparse dim drift. Snow goes
// from icy blue to white, rain from green through yellow to red like radar, mix and freezing rain pink. Steps now,
// +1, +2, +4, +6, +9, +12 h. Screen and touch: flowfw.h. Data: companion/sensecap/stormflow.py through the
// set_stormflow action; field bytes per node: east and north wind in mph (+128), precipitation class 0..7.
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

namespace stormflow {

// 0 dry; 1-3 snow (under 0.3, 0.3-1, over 1 in/h); 4-6 rain (under 0.1, 0.1-0.3, over 0.3 in/h); 7 mix or ice
static const uint32_t RAMP[8] = {0x34404E, 0x5E9EEC, 0xC4E2FF, 0xFFFFFF, 0x3FCF6A, 0xF4DA4A, 0xFF4B55, 0xE07CFF};

inline bool style(const flow::Sample &s, const flow::Particle &p, float &dx, float &dy, int &c) {
  // the class at one of the four nodes around, so snow beside rain does not blend into a third colour
  c = ffw::cur ? ffw::pick_a(*ffw::cur, p.x, p.y, p.phase) & 7 : 0;
  // three in four particles only fly where something falls: the band is dense, dry air a sparse drift
  if (c == 0 && p.phase % 4) return false;
  float sp = sqrtf(s.u * s.u + s.v * s.v);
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
  ffw::cfg.gamma = 1.2f;
  ffw::cfg.marks[1] = "SNOW";
  ffw::cfg.marks[4] = "RAIN";
  ffw::cfg.marks[7] = "MIX";
  ffw::cfg.unit = "";
  ffw::cfg.style = style;
  ffw::cfg.pref_key = 0x53544F52u;
  ffw::make_k(0.20f, 1.0f, 0.7f);  // Wind's speeds
  ffw::init();
}

}  // namespace stormflow
