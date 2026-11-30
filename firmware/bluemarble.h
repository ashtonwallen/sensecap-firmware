// Blue Marble: the whole Earth and big views of it from space. NASA's EPIC camera on DSCOVR (the latest day's
// frames of the sunlit Earth, in time order, natural and enhanced color), NOAA's GOES-East and GOES-West full
// disks and regional views, and Japan's Himawari-9 full disk and three regions, one at a time on nearly the
// full screen.
// Touch: swipe left/right for the next picture in the group (in an EPIC group that turns the Earth), tap for
// the caption card (tap again to close), hold a finger still for the picker's groups page, swipe up for the
// current group's pictures (tap one to go there, swipe sideways for pages, down to close). SHUFFLE on the groups
// page shows a random picture every 60, 30 or 15 s (tap it to step; swipe left for another now, right for the
// last one). Everything is drawn by picture.h; data comes from companion/sensecap/bluemarble.py through
// set_bluemarble.
#pragma once

#define PIC_CACHE 4     // the picture on screen, its two neighbours, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 48  // captions for up to 48 pictures (43 used; about 40 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE     // SHUFFLE on the groups page: a random picture every 60, 30 or 15 s
#include "picture.h"

namespace bluemarble {

inline void init() { pic::init("BLUE MARBLE", 0xB1E3A201u); }
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace bluemarble
