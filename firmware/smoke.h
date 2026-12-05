// Smoke and Dust: the real 10 m wind as particle streams coloured by the smoke and dust in the air (CAMS
// forecast), so a wildfire plume or Saharan dust reads as a moving haze. Clean air is dim slate; fine particles
// (PM2.5) go from grey haze through yellow and orange to red; dust from sand to brown. Steps now, +6, +12, +24,
// +48 h. Screen and touch: flowfw.h. Data: companion/sensecap/smoke.py through the set_smoke action; field
// bytes per node: east and north wind in mph (+128), colour class 0..7.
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

namespace smoke {

// 0 clean, 1-4 PM2.5 (9, 20, 35, 55 ug/m3), 5-7 dust (20, 100, 300 ug/m3)
static const uint32_t RAMP[8] = {0x3C4C60, 0x9AA8B8, 0xEAD27C, 0xFF9838, 0xFF4B55, 0xD6C29A, 0xC09050, 0xA0683A};

inline bool style(const flow::Sample &s, const flow::Particle &p, float &dx, float &dy, int &c) {
  // the class at one of the four nodes around, so smoke beside dust does not blend into a third colour
  c = ffw::cur ? ffw::pick_a(*ffw::cur, p.x, p.y, p.phase) & 7 : 0;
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
  ffw::cfg.marks[1] = "9";
  ffw::cfg.marks[2] = "20";
  ffw::cfg.marks[3] = "35";
  ffw::cfg.marks[4] = "55";
  ffw::cfg.marks[6] = "DUST";
  ffw::cfg.unit = "";
  ffw::cfg.style = style;
  ffw::cfg.pref_key = 0x534D4B45u;
  ffw::make_k(0.20f, 1.0f, 0.7f);
  ffw::init();
}

}  // namespace smoke
