// Old Newspapers: front pages from this date 100 years ago (Library of Congress, Chronicling America), Maine and
// New England papers first. Each paper comes as three pictures: the whole page, the top around the lead
// headline, and the start of the lead story at a readable size.
// Touch: swipe left/right for the next picture, tap for the caption card (tap again to close), swipe up for
// the list (tap a row to go there, swipe down to close). Everything is drawn by picture.h; data comes from
// companion/sensecap/newspapers.py through set_newspapers.
#pragma once

#define PIC_CACHE 6
#include "picture.h"

namespace newspapers {

inline void init() { pic::init("OLD NEWSPAPERS", 0x01D9E101u); }
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace newspapers
