// NOAA Photo Library: photographs from NOAA's public-domain photo archive (its Flickr stream as copied to Wikimedia
// Commons), one at a time, in groups: old survey ships, survey crews and their instruments, storms and weather, sea
// life, the Arctic and Antarctic, and lighthouses. The strip has the photograph's title and its date (or place);
// the card has NOAA's caption, the place, date, photographer, NOAA's image number and the credit line. The
// photograph on screen moves on to the next one by itself every 10 minutes.
// Touch: swipe left/right for the next photograph in the group, tap for the caption card (tap again to close), hold
// a finger still for the picker's groups page, swipe up for the current group's photographs (tap one to go there,
// swipe sideways for pages, down to close). SHUFFLE on the groups page shows a random photograph every 60, 30 or
// 15 s instead. Everything is drawn by picture.h; data comes from companion/sensecap/noaaphotos.py through
// set_noaaphotos.
#pragma once

#define PIC_CACHE 4      // the photo on screen, the next one, its group neighbour, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 96   // captions for up to 96 photographs (about 80 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE      // SHUFFLE on the groups page: a random photograph every 60, 30 or 15 s
#define PIC_UNIT "PHOTO"
#include "picture.h"

namespace noaaphotos {

static const uint32_t STEP_S = 10 * 60;
inline int last_cur = -1;
inline uint32_t since = 0;

inline void init() { pic::init("NOAA PHOTO LIBRARY", 0x40AA9071u); }  // shuffle setting uses key + 1
inline void update(const std::string &data) { pic::update(data); }

// The next known photograph in list order (across groups), or -1.
inline int next_photo() {
  if (!pic::slots) return -1;
  for (int d = 1; d < pic::count; d++) {
    int j = (pic::cur + d) % pic::count;
    if (pic::slots[j].known) return j;
  }
  return -1;
}

// Moves on when the time is up and the next photograph has arrived (or a minute later without it). Not while shuffling
// (that has its own pace) or while the card or picker is open.
inline void advance() {
  uint32_t now = esphome::millis();
  if (pic::cur != last_cur || pic::view != 0 || pic::shuffle || !pic::pc_seen) {
    last_cur = pic::cur, since = now;
    return;
  }
  uint32_t t = now - since, ms = STEP_S * 1000u;
  if (t < ms) return;
  int j = next_photo();
  if (j < 0) { since = now; return; }
  if (pic::entry_for(j) >= 0 || t >= ms + 60000u) pic::go(j);
}

inline void frame() {
  pic::frame();
  advance();
}

}  // namespace noaaphotos
