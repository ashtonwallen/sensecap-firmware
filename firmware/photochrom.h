// Photochrom: hand-coloured photochrom prints of places from the 1890s to the 1910s, from the Library of Congress's
// Photochrom Print Collection (Detroit Publishing Co. and Photoglob Co., Zurich), in groups by region: Maine and
// New England first, then the rest of the United States, Canada, and Europe, North Africa and the Holy Land.
// Each print fills nearly the whole screen with its place and year on the strip; the card has the full Library of
// Congress title, place, date, publisher and LoC number.
// Touch: swipe left/right for the next print in the group, tap for the caption card (tap again to close), hold a
// finger still for the picker's groups page, swipe up for the current group's prints (tap one to go there, swipe
// sideways for pages, down to close). SHUFFLE on the groups page shows a random print every 60, 30 or 15 s (tap it
// to step; swipe left for another now, right for the last one). Everything is drawn by picture.h; data comes from
// companion/sensecap/photochrom.py through set_photochrom.
#pragma once

#define PIC_CACHE 4      // the print on screen, its two neighbours, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 220  // captions for up to 220 prints (about 190 KB PSRAM, taken on the first line)
#define PIC_MAXGROUP 24  // more than 14 groups: the groups page spills onto a second page, SHUFFLE after the last
#define PIC_SHUFFLE      // SHUFFLE on the groups page: a random print every 60, 30 or 15 s
#define PIC_UNIT "PRINT"
#include "picture.h"

namespace photochrom {

inline void init() { pic::init("PHOTOCHROM", 0x9407C401u); }  // shuffle setting uses key + 1
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace photochrom
