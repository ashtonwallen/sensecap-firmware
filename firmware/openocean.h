// Open Ocean: NOAA BuoyCAM pictures from buoys far out at sea, in groups by ocean (New England, the Mid-Atlantic,
// the Southeast coast, the open Atlantic, the Gulf of Mexico, the Caribbean, California, the Pacific Northwest, the
// Gulf of Alaska, the Bering Sea, Hawaii), each with that buoy's waves, wind, temperatures and pressure, plus two
// PC-drawn maps of every camera buoy colored by wave height. The cameras work in daylight only, so at night most
// pictures are hours old and marked STALE after 20 hours.
// Touch: swipe left/right for the next buoy in the group, tap for the caption card (tap again to close), hold a
// finger still for the picker's groups page, swipe up for the current group's buoys (tap one to go there, swipe
// sideways for pages, down to close). SHUFFLE on the groups page shows a random buoy every 60, 30 or 15 s, fresh
// pictures before stale ones. Everything is drawn by picture.h; data comes from companion/sensecap/openocean.py
// through set_openocean.
#pragma once

#define PIC_CACHE 4      // the picture on screen, its two neighbours, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 112  // captions for up to 112 pictures (85 used; about 95 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE      // SHUFFLE on the groups page: a random picture every 60, 30 or 15 s
#include "picture.h"

namespace openocean {

inline void init() { pic::init("OPEN OCEAN", 0x0CEA0B01u); }
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace openocean
