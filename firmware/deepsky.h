// Deep Sky: NASA's Astronomy Picture of the Day, the Sun right now (SDO), the newest Mars rover photo and
// the whole Earth from DSCOVR/EPIC, one at a time on nearly the full screen.
// Touch: swipe left/right for the next picture, tap for the caption card (tap again to close), swipe up for
// the list (tap a row to go there, swipe down to close). Everything is drawn by picture.h; data comes from
// companion/sensecap/deepsky.py through set_deepsky.
#pragma once

#define PIC_CACHE 4
#include "picture.h"

namespace deepsky {

inline void init() { pic::init("DEEP SKY", 0xDE5C1001u); }
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace deepsky
