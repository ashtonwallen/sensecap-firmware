// Mars Postcards: the newest raw pictures from NASA's Perseverance and Curiosity rovers, grouped by camera
// (Mastcam-Z, Navcam, Hazcams, SuperCam, WATSON; Mastcam, Navcam, Hazcams, ChemCam, MAHLI), plus a map of where
// each rover is, one at a time on nearly the full screen with sol, Mars local time and when it was taken.
// Touch: swipe left/right for the next picture in the group, tap for the caption card (tap again to close), hold
// a finger still for the picker's groups page, swipe up for the current group's pictures (tap one to go there,
// swipe sideways for pages, down to close). SHUFFLE on the groups page shows a random picture every 60, 30 or
// 15 s (tap it to step; swipe left for another now, right for the last one). Everything is drawn by picture.h;
// data comes from companion/sensecap/marspostcards.py through set_marspostcards.
#pragma once

#define PIC_CACHE 4     // the picture on screen, its two neighbours, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 48  // captions for up to 48 pictures (40 used; about 40 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE     // SHUFFLE on the groups page: a random picture every 60, 30 or 15 s
#include "picture.h"

namespace marspostcards {

inline void init() { pic::init("MARS POSTCARDS", 0x4A250C01u); }
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace marspostcards
