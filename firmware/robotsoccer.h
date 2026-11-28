#pragma once
#include "feed_view.h"

namespace robotsoccer {
using feed_view::label;
// Each point is at half-metre resolution. Slot zero is the ball, followed
// by shirt numbers 1..11 for the left and then the right team.
struct Sample {
  uint8_t clock_low, clock_high, left, right, mode, xy[46];
  int cycle() const { return clock_low + clock_high * 256; }
};
static_assert(sizeof(Sample) == 51 && px::W == 240);
struct Match {
  Sample *samples = nullptr;
  int count = 0, received = 0;
  bool ready = false;
  std::string left, right, stage;
};
inline Match games[3];
inline int playing = -1, speed = 2, counted = 0, goal_at = -100;
inline bool territory = false;
inline uint32_t elapsed = 0, last = 0;
inline uint16_t heat[8][12]{}, thirds[3]{}, peak = 0;
inline std::string waiting = "WAITING FOR COMPANION";
inline const auto turf = px::hex(0x246640), stripe = px::hex(0x286d45), chalk = px::hex(0x9abda1);
inline const auto gold = px::hex(0xffbf53), sky = px::hex(0x82c9ff), paper = px::hex(0xffffe8);
inline const auto navy = px::hex(0x102322), soft = px::hex(0xabc4b4), edge = px::hex(0x3e5c50);

inline void start(int id) {
  playing = id;
  elapsed = 0;
  last = esphome::millis();
  counted = 0;
  goal_at = -100;
  std::memset(heat, 0, sizeof(heat));
  std::memset(thirds, 0, sizeof(thirds));
  peak = 0;
}
inline void next_game(int direction) {
  for (int step = 1; step <= 3; ++step) {
    int id = (playing + 3 + step * direction + 3) % 3;
    if (games[id].ready) {
      start(id);
      return;
    }
  }
}
inline int digit(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
inline void update(const std::string &data) {
  if (data.size() > 4200)
    return;
  feed_view::lines(data, [](std::string *f, int n) {
    if (n == 2 && f[0] == "STATUS") {
      waiting = f[1].substr(0, 34);
      return;
    }
    if (n < 2 || f[1].size() != 1 || f[1][0] < '0' || f[1][0] > '2')
      return;
    int id = f[1][0] - '0';
    Match &m = games[id];
    if (m.ready)
      return; // An API reconnect can re-offer the same immutable log.
    if (f[0] == "B" && n == 6) {
      int count = feed_view::num(f[5]);
      if (count < 2 || count > 4500)
        return;
      if (count != m.count || !m.samples) {
        heap_caps_free(m.samples);
        m.samples = static_cast<Sample *>(heap_caps_malloc(count * sizeof(Sample), MALLOC_CAP_SPIRAM));
      }
      m.received = 0;
      m.count = m.samples ? count : 0;
      if (!m.samples) {
        waiting = "REPLAY MEMORY UNAVAILABLE";
        return;
      }
      m.left = f[2].substr(0, 20);
      m.right = f[3].substr(0, 20);
      m.stage = f[4].substr(0, 17);
      waiting = "LOADING MATCH";
    } else if (f[0] == "D" && n == 4 && m.samples) {
      if (feed_view::num(f[2]) != m.received || f[3].empty() || f[3].size() % (2 * sizeof(Sample)))
        return;
      int length = static_cast<int>(f[3].size() / 2);
      if (length > (m.count - m.received) * int(sizeof(Sample)))
        return;
      auto *out = reinterpret_cast<uint8_t *>(m.samples + m.received);
      for (int i = 0; i < length; ++i) {
        int a = digit(f[3][2 * i]), b = digit(f[3][2 * i + 1]);
        if (a < 0 || b < 0)
          return;
        out[i] = uint8_t(16 * a + b);
      }
      m.received += length / sizeof(Sample);
    } else if (f[0] == "E" && n == 2 && m.count && m.received == m.count) {
      m.ready = true;
      if (playing < 0)
        start(id);
    }
  });
}

inline void outline(int x, int y, int w, int h, uint16_t color) {
  px::hline(x, y, w, color);
  px::hline(x, y + h - 1, w, color);
  px::vline(x, y, h, color);
  px::vline(x + w - 1, y, h, color);
}
inline void pitch() {
  px::rect(2, 45, 236, 155, turf);
  for (int i = 0; i < 10; i += 2)
    px::rect(15 + i * 21, 45, 21, 155, stripe);
  if (territory && peak) {
    for (int y = 0; y < 8; ++y)
      for (int x = 0; x < 12; ++x) {
        int count = heat[y][x];
        if (count) {
          int x0 = 15 + x * 210 / 12, x1 = 15 + (x + 1) * 210 / 12;
          float intensity = std::sqrt(float(count) / peak);
          px::rect(x0, 54 + y * 17, x1 - x0, 17, px::mix(turf, gold, intensity * 0.86f));
        }
      }
  }
  outline(15, 54, 211, 137, chalk);
  px::vline(120, 54, 137, chalk);
  int x = 18, y = 0, err = 1 - x;
  while (x >= y) {
    for (int sx : {-1, 1})
      for (int sy : {-1, 1}) {
        px::put(120 + sx * x, 122 + sy * y, chalk);
        px::put(120 + sx * y, 122 + sy * x, chalk);
      }
    ++y;
    if (err < 0)
      err += 2 * y + 1;
    else {
      --x;
      err += 2 * (y - x) + 1;
    }
  }
  px::put(120, 122, chalk);
  for (int side = 0; side < 2; ++side) {
    outline(side ? 192 : 15, 82, 34, 81, chalk);
    outline(side ? 214 : 15, 104, 12, 37, chalk);
    px::put(side ? 203 : 37, 122, chalk);
    int gx = side ? 226 : 7;
    for (int yy = 108; yy <= 136; yy += 4)
      px::hline(gx, yy, 8, edge);
    for (int xx = gx; xx < gx + 8; xx += 3)
      px::vline(xx, 108, 29, edge);
    outline(gx, 108, 8, 29, chalk);
  }
}

inline void count_sample(const Match &m, int idx) {
  const Sample &s = m.samples[idx];
  if (idx && (s.left != m.samples[idx - 1].left || s.right != m.samples[idx - 1].right))
    goal_at = idx;
  if ((s.mode & 31) != 1 || s.xy[0] == 255)
    return;
  int x = std::clamp((int(s.xy[0]) - 8) * 12 / 210, 0, 11);
  int y = std::clamp((int(s.xy[1]) - 7) * 8 / 136, 0, 7);
  ++thirds[x / 4];
  ++heat[y][x];
  peak = std::max(peak, heat[y][x]);
}
inline void markers(const Match &m, int idx, float blend) {
  const Sample &s = m.samples[idx], &next = m.samples[std::min(idx + 1, m.count - 1)];
  if (s.mode != next.mode || next.cycle() == s.cycle())
    blend = 0;
  for (int i = std::max(1, idx - 7); i <= idx; ++i) {
    const auto &a = m.samples[i - 1], &b = m.samples[i];
    if (a.xy[0] == 255 || b.xy[0] == 255 || (a.mode & 31) != 1 || a.mode != b.mode)
      continue;
    if (std::abs(a.xy[0] - b.xy[0]) + std::abs(a.xy[1] - b.xy[1]) < 32)
      px::line(7 + a.xy[0], 47 + a.xy[1], 7 + b.xy[0], 47 + b.xy[1],
               px::mix(turf, paper, 0.25f + 0.08f * (7 - idx + i)));
  }
  // Draw the ball last, including when it's directly under a player.
  for (int j = 1; j <= 23; ++j) {
    int i = j % 23, x = s.xy[i * 2], y = s.xy[i * 2 + 1];
    if (x == 255)
      continue;
    int dx = int(next.xy[2 * i]) - x, dy = int(next.xy[2 * i + 1]) - y;
    if (next.xy[2 * i] != 255 && std::abs(dx) + std::abs(dy) < 32) {
      x += std::lround(blend * dx);
      y += std::lround(blend * dy);
    }
    x += 7;
    y += 47;
    if (i == 0) {
      px::disc(x, y, 3, navy);
      px::disc(x, y, 2, paper);
      px::put(x, y, edge);
    } else {
      uint16_t color = i <= 11 ? gold : sky;
      if (i == 1 || i == 12) {
        px::rect(x - 3, y - 3, 7, 7, navy);
        px::rect(x - 2, y - 2, 5, 5, color);
      } else {
        px::disc(x, y, 3, navy);
        px::disc(x, y, 2, color);
      }
    }
  }
}

inline void controls() {
  px::hline(6, 222, 228, edge);
  label(9, 229, 43, "PITCH", territory ? soft : paper);
  label(60, 229, 96, "BALL TERRITORY", territory ? paper : soft);
  px::hline(territory ? 60 : 9, 238, territory ? 77 : 29, gold);
  label(209, 229, 25, std::to_string(speed) + "X", paper);
}
inline void frame() {
  if (!px::buf)
    return;
  auto event = px::poll();
  if (playing >= 0) {
    if (event == px::SWIPE_LEFT || event == px::SWIPE_RIGHT)
      next_game(event == px::SWIPE_LEFT ? 1 : -1);
    if (event == px::TAP && px::event_y >= 221) {
      if (px::event_x >= 184)
        speed = speed == 4 ? 1 : speed * 2;
      else
        territory = px::event_x >= 51;
    }
  }
  px::fill(navy);
  if (playing < 0) {
    label(9, 10, 220, "ROBOT SOCCER", paper, 2);
    label(9, 32, 222, "ROBOCUP 2D MATCH REPLAY", soft);
    pitch();
    label(9, 211, 222, waiting, soft);
    px::present();
    return;
  }
  uint32_t now = esphome::millis();
  elapsed += std::min<uint32_t>(now - last, 2000) * speed;
  last = now;
  if (elapsed >= uint32_t(games[playing].count - 1) * 200 + uint32_t(4500 * speed))
    next_game(1);
  Match &m = games[playing];
  int idx = std::min(int(elapsed / 200), m.count - 1);
  while (counted <= idx)
    count_sample(m, counted++);
  const Sample &s = m.samples[idx];
  label(7, 6, 178, "ROBOCUP 2023 / " + m.stage, soft);
  label(196, 6, 40, "REPLAY", soft);
  px::rect(6, 24, 3, 12, gold);
  px::rect(231, 24, 3, 12, sky);
  label(12, 27, 81, m.left, gold);
  int right_w = std::min(81, px::text_width(m.right.c_str()));
  label(228 - right_w, 27, right_w, m.right, sky);
  std::string score = std::to_string(s.left) + "-" + std::to_string(s.right);
  px::text_center(120, 20, score.c_str(), paper, score.size() <= 3 ? 2 : 1);
  pitch();
  markers(m, idx, float(elapsed % 200) / 200.f);
  int seconds = s.cycle() / 10;
  char clock[16];
  std::snprintf(clock, sizeof(clock), "%s %02d:%02d", s.cycle() > 3000 ? "2H" : "1H", seconds / 60, seconds % 60);
  label(7, 208, 62, clock, paper);
  static const char *const modes[] = {"SETUP",  "PLAY ON", "KICK OFF", "KICK IN", "FREE KICK", "GOAL KICK",
                                      "CORNER", "OFFSIDE", "FOUL",     "GOAL",    "FULL TIME", "STOPPAGE"};
  int phase = s.mode & 31;
  const char *mode = idx - goal_at < 13 ? "GOAL" : modes[std::min(phase, 11)];
  if (territory && (thirds[0] + thirds[1] + thirds[2]) && phase == 1 && idx - goal_at >= 13) {
    int total = thirds[0] + thirds[1] + thirds[2];
    int l = (100 * thirds[0] + total / 2) / total, r = (100 * thirds[2] + total / 2) / total;
    char distribution[32];
    std::snprintf(distribution, sizeof(distribution), "THIRDS %d/%d/%d%%", l, 100 - l - r, r);
    label(77, 208, 155, distribution, soft);
  } else {
    auto color = (s.mode >> 5) == 1 ? gold : (s.mode >> 5) == 2 ? sky : soft;
    label(89, 208, 141, mode, color);
  }
  controls();
  px::present();
}
} // namespace robotsoccer
