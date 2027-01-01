// The screen while another firmware is being installed, for the firmwares that keep their pictures in flash
// (CONFIG_SPIRAM_RODATA: n). In those the panel can't be given its picture while flash is written, and it repeats the last
// few rows it had down the whole screen. So nothing else is drawn, and the picture is one whose rows are all alike: a bar
// as tall as the screen that grows from the left. installing.yaml calls this.
#pragma once

#include "pixels.h"

namespace px {

inline volatile bool installing = false;  // a firmware's own drawing checks this before it sends anything to the panel

inline void install_bar(float percent) {
  static uint16_t row[480];
  if (!installing) installing = true, esphome::delay(20);  // what the drawing tasks were sending has arrived by then
  const int w = std::min(480, std::max(4, (int) (percent * 4.8f)));
  for (int x = 0; x < 480; x++) row[x] = x < w ? 0x8A52 : 0;  // dark grey, with its bytes swapped as the panel wants them
  for (int y = 0; y < 480; y++)
    panel->draw_pixels_at(0, y, 480, 1, (const uint8_t *) row, esphome::display::COLOR_BITNESS_565, true);
  esphome::delay(40);  // two refreshes, so the rows that get repeated are these
}

}  // namespace px
