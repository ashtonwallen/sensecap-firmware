// Trail Cam: wildlife pictures from research camera traps, out of the open archives on LILA BC, shown like a trail
// camera's feed with the animal's name and the camera's own clock time on the strip. First group RECENT: camera-trap
// pictures posted to iNaturalist in the last few days (Maine and New England first), with their real age on the
// strip and the observer and licence on the card. Then groups by place: Maine, New
// Hampshire, Vermont, Massachusetts and the Connecticut River valley, the Pacific Northwest, California, the
// Serengeti, South Africa, Kenya, Colombia and New Zealand. The PC picks pictures taken near the time of day it is
// now, so evenings show dusk and nights show infrared shots, with a new set every two hours.
// Touch: swipe left/right for the next picture in the group, tap for the caption card (tap again to close), hold a
// finger still for the picker's groups page, swipe up for the current group's pictures (tap one to go there, swipe
// sideways for pages, down to close). SHUFFLE on the groups page mixes all groups, a random picture every 60, 30 or
// 15 s. Everything is drawn by picture.h; data comes from companion/sensecap/trailcam.py through set_trailcam.
#pragma once

#define PIC_CACHE 4     // the picture on screen, its two neighbours, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 96  // captions for up to 96 pictures (90 used; about 82 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE     // SHUFFLE on the groups page: a random picture every 60, 30 or 15 s
#include "picture.h"

namespace trailcam {

inline void init() { pic::init("TRAIL CAM", 0x7A11CA01u); }  // shuffle setting uses key + 1
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace trailcam
