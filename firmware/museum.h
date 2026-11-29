// Museum: public-domain paintings from the Met, the Art Institute of Chicago and the Rijksmuseum, one at a time.
// The painting on screen changes every 20 minutes; the others stay until they have been on screen that long.
// Touch: swipe left/right for the next picture, tap for the caption card (tap again to close), swipe up for
// the list (tap a row to go there, swipe down to close). Everything is drawn by picture.h; data comes from
// companion/sensecap/museum.py through set_museum.
#pragma once

#define PIC_CACHE 6
#include "picture.h"

namespace museum {

inline void init() { pic::init("MUSEUM", 0x3A5E0101u); }
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace museum
