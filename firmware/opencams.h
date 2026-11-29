// Open Cameras: public still-image webcams (Maine DOT traffic cameras, national park cameras), one at a
// time on nearly the full screen, with each image's real age and STALE when a camera has stopped updating.
// Touch: swipe left/right for the next picture, tap for the caption card (tap again to close), swipe up for
// the list (tap a row to go there, swipe down to close). Everything is drawn by picture.h; data comes from
// companion/sensecap/opencams.py through set_opencams.
#pragma once

#define PIC_CACHE 6
#include "picture.h"

namespace opencams {

inline void init() { pic::init("OPEN CAMERAS", 0x0CA51001u); }
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace opencams
