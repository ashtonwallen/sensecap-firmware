// Open Cameras: about 180 public still-image webcams in 20 groups (Maine, the White Mountains, Vermont, national
// parks, the Cascades, the Oregon coast, California, Utah, the Rockies, volcanoes, Alaska, Canada, Norway,
// Finland, New Zealand, ocean buoys, Antarctica), one at a time on nearly the full screen, with each image's real
// age and STALE when a camera has stopped updating.
// Touch: swipe left/right for the next camera in the group, tap for the caption card (tap again to close),
// hold a finger still for the picker's groups page, swipe up for the current group's cameras (tap one to go
// there, swipe sideways for pages, down to close). SHUFFLE on the groups page shows a random camera every 60, 30
// or 15 s (tap it to step; swipe left for another now, right for the last one). Everything is drawn by picture.h; data comes from
// companion/sensecap/opencams.py through set_opencams.
#pragma once

#define PIC_CACHE 4     // the camera on screen, its two neighbours, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 220  // captions for up to 220 cameras (about 190 KB PSRAM, taken on the first line)
#define PIC_MAXGROUP 24  // 20 groups now: the groups page spills onto a second page, SHUFFLE after the last group
#define PIC_SHUFFLE     // SHUFFLE on the groups page: a random camera every 60, 30 or 15 s
#include "picture.h"

namespace opencams {

inline void init() { pic::init("OPEN CAMERAS", 0x0CA51001u); }
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace opencams
