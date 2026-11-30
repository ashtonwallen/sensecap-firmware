// Seasons: research cameras of the PhenoCam Network (phenocam.nau.edu) pointed at forests, grasslands, deserts,
// tundra, crops and wetlands, in eight groups: Maine and New England first, then eastern forests, western
// mountains, grassland and prairie, deserts, tundra and the Arctic, crops and wetlands, and the rest of the world.
// Each camera shows its latest daylight picture; some also have a PC-composed picture of the past year (one midday
// picture per month in a 3 x 4 grid over that year's greenness curve) right after it in the group.
// Touch: swipe left/right for the next picture in the group, tap for the caption card (tap again to close), hold a
// finger still for the picker's groups page, swipe up for the current group's pictures (tap one to go there, swipe
// sideways for pages, down to close). SHUFFLE on the groups page shows a random picture every 60, 30 or 15 s.
// Everything is drawn by picture.h; data comes from companion/sensecap/seasons.py through set_seasons.
#pragma once

#define PIC_CACHE 4      // the picture on screen, its two neighbours, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 100  // captions for up to 100 pictures (87 used; about 85 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE      // SHUFFLE on the groups page: a random picture every 60, 30 or 15 s
#include "picture.h"

namespace seasons {

inline void init() { pic::init("SEASONS", 0x5EA50101u); }
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace seasons
