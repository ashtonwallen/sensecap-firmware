// Herbarium: pressed-plant specimen sheets collected in Maine before 1911, from herbaria that publish them on GBIF
// (CC0 or CC BY), one sheet at a time laid on cream paper, in groups by kind of plant: wildflowers, orchids and
// lilies, trees and shrubs, ferns and clubmosses, grasses and sedges, mosses, and seaweeds. The strip has the plant's
// common name and the date it was collected; the card has the scientific name, family, date, place, collector,
// herbarium, the label's habitat notes and the credit line. The sheet on screen moves on to the next one by itself
// every 10 minutes.
// Touch: swipe left/right for the next sheet in the group, tap for the caption card (tap again to close), hold a
// finger still for the picker's groups page, swipe up for the current group's sheets (tap one to go there, swipe
// sideways for pages, down to close). SHUFFLE on the groups page shows a random sheet every 60, 30 or 15 s instead.
// Everything is drawn by picture.h; data comes from companion/sensecap/herbarium.py through set_herbarium.
#pragma once

#define PIC_CACHE 4      // the sheet on screen, the next one, its group neighbour, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 96   // captions for up to 96 sheets (about 80 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE      // SHUFFLE on the groups page: a random sheet every 60, 30 or 15 s
#define PIC_UNIT "SHEET"
#include "picture.h"

namespace herbarium {

static const uint32_t STEP_S = 10 * 60;
inline int last_cur = -1;
inline uint32_t since = 0;

inline void init() { pic::init("HERBARIUM", 0x4E5B0A11u); }  // shuffle setting uses key + 1
inline void update(const std::string &data) { pic::update(data); }

// The next known sheet in list order (across groups), or -1.
inline int next_sheet() {
  if (!pic::slots) return -1;
  for (int d = 1; d < pic::count; d++) {
    int j = (pic::cur + d) % pic::count;
    if (pic::slots[j].known) return j;
  }
  return -1;
}

// Moves on when the time is up and the next sheet has arrived (or a minute later without it). Not while shuffling
// (that has its own pace) or while the card or picker is open.
inline void advance() {
  uint32_t now = esphome::millis();
  if (pic::cur != last_cur || pic::view != 0 || pic::shuffle || !pic::pc_seen) {
    last_cur = pic::cur, since = now;
    return;
  }
  uint32_t t = now - since, ms = STEP_S * 1000u;
  if (t < ms) return;
  int j = next_sheet();
  if (j < 0) { since = now; return; }
  if (pic::entry_for(j) >= 0 || t >= ms + 60000u) pic::go(j);
}

inline void frame() {
  pic::frame();
  advance();
}

}  // namespace herbarium
