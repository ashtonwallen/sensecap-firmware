// Fire Watch: wildfires in the United States and Canada as satellites see them. Three maps (the western US, the
// eastern US, Canada and Alaska) of every satellite heat detection in the last 24 hours with the active named
// fires over 100 acres, a Maine and New England map with up to two fires there, the twelve largest active fires
// and up to four fires discovered in the last 24 hours. Each fire's picture is the newest clear Landsat or
// Sentinel-2 view (or a VIIRS day) with the mapped perimeter, the last day's detections and a small GOES view of
// the wider area; its card has the size, containment, start date, detections and the wind and humidity there now.
// When there is nothing in a group the first picture says so; slots without a fire stay hidden.
// Touch: swipe left/right for the next picture in the group, tap for the caption card (tap again to close), hold
// a finger still for the picker's groups page, swipe up for the current group's pictures (tap one to go there,
// swipe sideways for pages, down to close). SHUFFLE on the groups page shows a random picture every 60, 30 or
// 15 s. Everything is drawn by picture.h; data comes from companion/sensecap/firewatch.py through set_firewatch.
#pragma once

#define PIC_CACHE 4      // the picture on screen, its two neighbours, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 32   // captions for up to 32 pictures (22 used; about 27 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE      // SHUFFLE on the groups page: a random picture every 60, 30 or 15 s
#include "picture.h"

namespace firewatch {

inline void init() { pic::init("FIRE WATCH", 0xF13EA701u); }  // shuffle setting uses key + 1
inline void frame() { pic::frame(); }
inline void update(const std::string &data) { pic::update(data); }

}  // namespace firewatch
