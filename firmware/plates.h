// Natural History Plates: hand-coloured plates of birds, butterflies and moths, shells, fungi, fish and flowers from
// books scanned by the Biodiversity Heritage Library (BHL's public-domain plates, as copied to Wikimedia Commons), one
// page at a time on dark cloth, in groups by subject. The strip has the plate's subject and the book's year; the card
// has the scientific name, plate number, book, year, illustrator (or author), other names on the plate and the
// credit line. The plate on screen moves on to the next one by itself every 10 minutes.
// Touch: swipe left/right for the next plate in the group, tap for the caption card (tap again to close), hold a
// finger still for the picker's groups page, swipe up for the current group's plates (tap one to go there, swipe
// sideways for pages, down to close). SHUFFLE on the groups page shows a random plate every 60, 30 or 15 s instead.
// Everything is drawn by picture.h; data comes from companion/sensecap/plates.py through set_plates.
#pragma once

#define PIC_CACHE 4      // the plate on screen, the next one, its group neighbour, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 96   // captions for up to 96 plates (about 80 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE      // SHUFFLE on the groups page: a random plate every 60, 30 or 15 s
#define PIC_UNIT "PLATE"
#include "picture.h"

namespace plates {

static const uint32_t STEP_S = 10 * 60;
inline int last_cur = -1;
inline uint32_t since = 0;

inline void init() { pic::init("NATURAL HISTORY PLATES", 0x91A7E5B3u); }  // shuffle setting uses key + 1
inline void update(const std::string &data) { pic::update(data); }

// The next known plate in list order (across groups), or -1.
inline int next_plate() {
  if (!pic::slots) return -1;
  for (int d = 1; d < pic::count; d++) {
    int j = (pic::cur + d) % pic::count;
    if (pic::slots[j].known) return j;
  }
  return -1;
}

// Moves on when the time is up and the next plate has arrived (or a minute later without it). Not while shuffling
// (that has its own pace) or while the card or picker is open.
inline void advance() {
  uint32_t now = esphome::millis();
  if (pic::cur != last_cur || pic::view != 0 || pic::shuffle || !pic::pc_seen) {
    last_cur = pic::cur, since = now;
    return;
  }
  uint32_t t = now - since, ms = STEP_S * 1000u;
  if (t < ms) return;
  int j = next_plate();
  if (j < 0) { since = now; return; }
  if (pic::entry_for(j) >= 0 || t >= ms + 60000u) pic::go(j);
}

inline void frame() {
  pic::frame();
  advance();
}

}  // namespace plates
