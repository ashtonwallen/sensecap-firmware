// Snowflakes: Wilson A. Bentley's photomicrographs of single snow crystals (Jericho, Vermont), from the Smithsonian
// Institution Archives, one at a time on black, in groups by the Smithsonian's names for the crystal kinds.
// The flake on screen moves on to the next one by itself every 15 minutes, or every 3 minutes while it is snowing in
// Portland, Maine (the PC puts the line SNOWING IN PORTLAND on the cards then; this file reads it there).
// Touch: swipe left/right for the next flake in the group, tap for the caption card (tap again to close), hold a
// finger still for the picker's groups page, swipe up for the current group's flakes (tap one to go there, swipe
// sideways for pages, down to close). SHUFFLE on the groups page shows a random flake every 60, 30 or 15 s instead.
// Everything is drawn by picture.h; data comes from companion/sensecap/snowflakes.py through set_snowflakes.
#pragma once

#define PIC_CACHE 4      // the flake on screen, the next one, its group neighbour, and one arriving (about 1.7 MB PSRAM)
#define PIC_MAXSLOT 64   // captions for up to 64 flakes (about 55 KB PSRAM, taken on the first line)
#define PIC_SHUFFLE      // SHUFFLE on the groups page: a random flake every 60, 30 or 15 s
#define PIC_UNIT "FLAKE"
#include "picture.h"

namespace snowflakes {

static const uint32_t CALM_S = 15 * 60, SNOW_S = 3 * 60;
inline int last_cur = -1;
inline uint32_t since = 0;

inline void init() { pic::init("SNOWFLAKES", 0x5F10C401u); }  // shuffle setting uses key + 1
inline void update(const std::string &data) { pic::update(data); }

// The PC adds this card line to every flake while it snows in Portland.
inline bool snowing() {
  if (!pic::slots || pic::cur < 0 || pic::cur >= pic::count) return false;
  const pic::Slot &s = pic::slots[pic::cur];
  for (int i = 0; i < s.nl; i++)
    if (s.kind[i] == 'S' && strcmp(s.line[i], "SNOWING IN PORTLAND") == 0) return true;
  return false;
}

// The next known flake in list order (across groups), or -1.
inline int next_flake() {
  if (!pic::slots) return -1;
  for (int d = 1; d < pic::count; d++) {
    int j = (pic::cur + d) % pic::count;
    if (pic::slots[j].known) return j;
  }
  return -1;
}

// Moves on when the time is up and the next picture has arrived (or a minute later without it). Not while
// shuffling (that has its own pace) or while the card or picker is open.
inline void advance() {
  uint32_t now = esphome::millis();
  if (pic::cur != last_cur || pic::view != 0 || pic::shuffle || !pic::pc_seen) {
    last_cur = pic::cur, since = now;
    return;
  }
  uint32_t t = now - since, ms = (snowing() ? SNOW_S : CALM_S) * 1000u;
  if (t < ms) return;
  int j = next_flake();
  if (j < 0) { since = now; return; }
  if (pic::entry_for(j) >= 0 || t >= ms + 60000u) pic::go(j);
}

inline void frame() {
  pic::frame();
  advance();
}

}  // namespace snowflakes
