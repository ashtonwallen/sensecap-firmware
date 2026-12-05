// Deep Sea: still images from NOAA Ocean Exploration's recent expeditions, most of them frames from ROV dives, in
// groups by what they show: fish, other animals, corals and sponges, vents and geology, and shipwrecks. Each picture
// fills the width of the screen with its subject on the strip and the expedition or dive beside it; the card has
// the expedition, dive, dates, depth when NOAA gives it, NOAA's caption and the credit line.
// Touch: swipe left/right for the next picture in the group, tap for the caption card (tap again to close), hold a
// finger still for the picker's groups page, swipe up for the current group's pictures (tap one to go there, swipe
// sideways for pages, down to close). SHUFFLE on the groups page shows a random picture every 60, 30 or 15 s (tap it
// to step; swipe left for another now, right for the last one). Everything is drawn by picture.h; data comes from
// companion/sensecap/deepsea.py through set_deepsea.
#pragma once

#define PIC_CACHE 4      // the picture on screen, its two neighbours, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 64   // captions for up to 64 pictures (about 55 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE      // SHUFFLE on the groups page: a random picture every 60, 30 or 15 s
#define PIC_UNIT "PICTURE"
#include "picture.h"

namespace deepsea {

inline void init() { pic::init("DEEP SEA", 0xDEE95EA1u); }  // shuffle setting uses key + 1
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace deepsea
