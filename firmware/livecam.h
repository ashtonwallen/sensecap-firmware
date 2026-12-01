// Live Cams: live video from public cameras (aquariums, bird feeders, waterholes, volcanoes, space, Maine), as
// JPEG frames from the PC at 15 a second.
// The PC (companion/sensecap/livecam.py) pulls the camera's live stream, crops it square and sends JPEG frames on a
// steady clock. This side decodes them with Espressif's esp_new_jpeg (SIMD on the S3, about 35 ms for 480 x 480).
// Two tasks overlap the work: one on core 0 decodes a frame into one of two screen buffers while one on core 1
// pushes the other to the panel (about 33 ms), so a frame takes about as long as the slower of the two.
// A full-size frame is decoded as RGB565 straight into a screen buffer; a smaller one is decoded as RGB888 and
// scaled up (2x, 3x) with ordered dithering.
// Touch: tap = next camera in the group (in shuffle: another random one); swipe left/right = next/previous group;
// hold = the picker: SHUFFLE and the groups on the left, the shuffle choices or the group's cameras on the right
// (a column longer than 8 pages with MORE); tap a camera to show it, anywhere else to close. Shuffle moves to a
// random camera every 2, 5 or 15 minutes, and skips one the PC says is offline. With DAYLIGHT ONLY (a toggle under
// the shuffle choices, on at first) it also skips cameras where the PC says it is night, and moves off one when night
// falls there. The camera and the shuffle settings are remembered across restarts; the camera is reported to the PC, which switches streams. Pictures still in flight
// from the old camera are dropped.
// Messages to the set_livecam action:
//   "f<TAB>seq<TAB>offset<TAB>total<TAB>cam\n<payload>"   a piece of frame `seq` of camera `cam`, bytes
//                                                    packed 3 to 4 characters (+48)
//   "l<TAB>group|name<TAB>group|name..."             the camera list, in order
//   "c<TAB>text"                                     caption line along the bottom ("" for none)
//   "s<TAB>text"                                     status under the camera's name while it loads ("OFFLINE")
//   "u<TAB>n"                                        shuffle setting (0 off, 1-3: every 2, 5, 15 min), as the picker
//   "w<TAB>cam"                                      choose a camera, as a tap would
//   "n<TAB>0101..."                                  a digit per camera: 1 where it is night there now
//   "y<TAB>n"                                        daylight only for shuffle (1 on, 0 off), as the picker
//   "o<TAB>dither"                                   "1": decode full-size frames as RGB888 and dither them too
// View text sensor: "v<camera> x<next shuffle camera, -1 when off> s<seq on screen> n<frames shown> d<decode ms> p<push ms> b<bad frames> i<ms idle
// before the last frame arrived> c<ms between the last two frames> y<daylight only> l<cameras in the list> h<free internal
// RAM, KB> m<its largest free block, KB> q<free PSRAM, KB>".
#pragma once

#define PX_W 480
#define PX_H 480
#define PX_SCALE 1
#include "pixels.h"
#include "esp_jpeg_dec.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include <string_view>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

namespace live {

static_assert(px::W == 480 && px::H == 480 && px::SCALE == 1, "livecam.h must be included before pixels.h");
static const uint32_t MAX_FRAME = 200000;

// receiving (main loop): rx[fill] is being filled; a complete frame is handed to the decoder as job_*
inline uint8_t *rx[2] = {nullptr, nullptr};
inline int fill = 0;
inline uint32_t rx_seq = 0, rx_total = 0, rx_got = 0;
inline uint8_t *job_data = nullptr;
inline uint32_t job_seq = 0, job_len = 0;
inline int job_cam = 0;
// decoding (core 0) into fb[back], then queued for pushing (core 1); slot_free counts buffers not waiting or pushing
inline uint16_t *fb[2] = {nullptr, nullptr};
inline int fb_w[2] = {0, 0}, fb_h[2] = {0, 0};
inline int back = 0;
struct Ready {
  uint16_t *buf;
  uint32_t seq;
  int cam;  // -1: the picker or loading screen in `ui`
};
inline QueueHandle_t ready_q = nullptr;
inline uint8_t *rgb = nullptr;  // RGB888 decode buffer for frames that are scaled or dithered (16-byte aligned)
inline SemaphoreHandle_t job_sem = nullptr, decoder_free = nullptr, slot_free = nullptr;

inline volatile uint32_t shown_seq = 0, shown = 0, bad = 0, decode_ms = 0, push_ms = 0;
inline volatile uint32_t done_us = 0, idle_ms = 0, cycle_ms = 0;
inline volatile bool dither_full = false;
inline char caption[40] = "";

// cameras and menus (main loop)
static const int MAX_CAMS = 255, PK_ROWS = 8, PK_Y = 44, PK_H = 54, PK_GX = 8, PK_GW = 168, PK_CX = 184, PK_CW = 288;
inline std::string cam_group[MAX_CAMS], cam_name[MAX_CAMS];
inline int ncams = 0;
inline volatile int want = 0;        // the camera chosen on screen
inline volatile int shown_cam = -1;  // the camera of the frame on screen
inline volatile bool picking = false, tuning = true;
inline bool ui_dirty = true;
inline int pick_item = 0, lpage = 0, rpage = 0;  // picker: entry chosen on the left (0 = SHUFFLE), pages shown
inline int shuffle = 0;                           // index into SHUFFLE_MIN (0 = off)
inline uint32_t switched_ms = 0;
inline int shuffle_pick = -1;
inline esphome::ESPPreferenceObject shuffle_pref;
inline bool dark[MAX_CAMS] = {};   // night at the camera now (from the PC)
inline bool daylight = true;       // shuffle skips dark cameras
inline esphome::ESPPreferenceObject daylight_pref;
inline std::string status = "WAITING FOR PC";
inline uint16_t *ui = nullptr;  // picker / loading screen, pushed through the same queue as frames
inline volatile bool ui_busy = false;
inline SemaphoreHandle_t px_lock = nullptr;  // px::text draws into px::buf: one drawer at a time
inline esphome::ESPPreferenceObject cam_pref;
inline uint16_t C_TXT, C_DIM, C_PANEL, C_BAR, C_RULE, C_STEP;

static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

// Width and height from the frame's SOF marker.
inline bool jpeg_size(const uint8_t *p, uint32_t n, int &w, int &h) {
  uint32_t i = 2;
  while (i + 9 < n) {
    if (p[i] != 0xFF) return false;
    uint8_t m = p[i + 1];
    uint32_t len = (p[i + 2] << 8) | p[i + 3];
    if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
      h = (p[i + 5] << 8) | p[i + 6], w = (p[i + 7] << 8) | p[i + 8];
      return true;
    }
    i += 2 + len;
  }
  return false;
}

inline uint16_t be565(int t, int R, int G, int B) {
  int r = std::min(255, R + (t >> 1)), g = std::min(255, G + (t >> 2)), b = std::min(255, B + (t >> 1));
  uint16_t v = (uint16_t) (((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
  return (uint16_t) ((v >> 8) | (v << 8));
}

// RGB888 frame (w x h) to a screen buffer: each pixel a k x k dithered block, already in the panel's byte order.
inline void blit(uint16_t *dst, int w, int h, int k, int ox, int oy) {
  const uint8_t *c = rgb;
  for (int y = 0; y < h; y++) {
    for (int dy = 0; dy < k; dy++) {
      int Y = oy + y * k + dy;
      if (Y < 0 || Y >= px::H) continue;
      const uint8_t *bay = BAYER[Y & 3];
      uint16_t *row = dst + Y * px::W;
      const uint8_t *s = c;
      for (int x = 0; x < w; x++, s += 3) {
        int X0 = ox + x * k;
        for (int dx = 0; dx < k; dx++) {
          int X = X0 + dx;
          if (X >= 0 && X < px::W) row[X] = be565(bay[X & 3], s[0], s[1], s[2]);
        }
      }
    }
    c += w * 3;
  }
}

// Text drawn with pixels.h is in native byte order: swap the rows it touched.
inline void swap_rows(uint16_t *b, int y0, int y1) {
  for (int i = y0 * px::W; i < y1 * px::W; i++) b[i] = (uint16_t) ((b[i] >> 8) | (b[i] << 8));
}

inline void draw_caption(uint16_t *b) {
  char text[40];
  memcpy(text, caption, sizeof text);
  text[39] = 0;
  if (!text[0]) return;
  int y0 = px::H - 26;
  for (int j = y0; j < px::H; j++)
    for (int i = 0; i < px::W; i++) {
      uint16_t v = b[j * px::W + i];
      b[j * px::W + i] = px::quarter((uint16_t) ((v >> 8) | (v << 8)));
    }
  xSemaphoreTake(px_lock, portMAX_DELAY);
  uint16_t *save = px::buf;
  px::buf = b;
  px::text(10, y0 + 7, text, px::hex(0xE8EEF4), 2);
  px::buf = save;
  xSemaphoreGive(px_lock);
  swap_rows(b, y0, px::H);
}

inline bool decode(const uint8_t *data, uint32_t len, jpeg_pixel_format_t fmt, uint8_t *out) {
  jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
  cfg.output_type = fmt;
  jpeg_dec_handle_t dec = nullptr;
  if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) return false;
  jpeg_dec_io_t io{};
  io.inbuf = (uint8_t *) data, io.inbuf_len = (int) len;
  jpeg_dec_header_info_t info{};
  bool ok = jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK;
  if (ok) io.outbuf = out, ok = jpeg_dec_process(dec, &io) == JPEG_ERR_OK;
  jpeg_dec_close(dec);
  return ok;
}

// Decodes one frame into fb[back]; false when it is not a usable JPEG.
inline bool render(const uint8_t *data, uint32_t len) {
  int w = 0, h = 0;
  if (!jpeg_size(data, len, w, h) || w <= 0 || h <= 0 || w > px::W || h > px::H) return false;
  int k = std::max(1, std::min(4, std::min(px::W / w, px::H / h)));
  int ox = (px::W - w * k) / 2, oy = (px::H - h * k) / 2;
  uint16_t *dst = fb[back];
  if (fb_w[back] != w || fb_h[back] != h) memset(dst, 0, px::W * px::H * 2), fb_w[back] = w, fb_h[back] = h;
  bool ok;
  if (w == px::W && h == px::H && !dither_full) {
    ok = decode(data, len, JPEG_PIXEL_FORMAT_RGB565_BE, (uint8_t *) dst);
  } else {
    ok = decode(data, len, JPEG_PIXEL_FORMAT_RGB888, rgb);
    if (ok) blit(dst, w, h, k, ox, oy);
  }
  if (ok) draw_caption(dst);
  return ok;
}

inline void decoder_task(void *) {
  for (;;) {
    xSemaphoreTake(job_sem, portMAX_DELAY);
    const uint8_t *data = job_data;
    uint32_t len = job_len, seq = job_seq;
    int cam = job_cam;
    xSemaphoreTake(slot_free, portMAX_DELAY);  // fb[back] is no longer being pushed
    uint32_t t0 = esphome::micros();
    bool ok = render(data, len);
    decode_ms = (esphome::micros() - t0 + 500) / 1000;
    xSemaphoreGive(decoder_free);  // the receive buffer can be reused
    if (!ok) {
      bad++;
      xSemaphoreGive(slot_free);
      continue;
    }
    Ready r{fb[back], seq, cam};
    back ^= 1;
    xQueueSend(ready_q, &r, portMAX_DELAY);
  }
}

inline void push(const uint16_t *b) {
  uint32_t t0 = esphome::micros();
  px::panel->draw_pixels_at(0, 0, px::W, px::H, (const uint8_t *) b, esphome::display::COLOR_BITNESS_565, true);
  push_ms = (esphome::micros() - t0 + 500) / 1000;
}

inline void pusher_task(void *) {
  for (;;) {
    Ready r;
    xQueueReceive(ready_q, &r, portMAX_DELAY);
    if (r.cam < 0) {
      push(r.buf);
      ui_busy = false;
      continue;
    }
    if (picking || r.cam != want) {  // the picker is up, or a picture from the camera before
      xSemaphoreGive(slot_free);
      continue;
    }
    push(r.buf);
    shown_seq = r.seq, shown++, shown_cam = r.cam, tuning = false;
    uint32_t now = esphome::micros();
    cycle_ms = (now - done_us + 500) / 1000, done_us = now;
    xSemaphoreGive(slot_free);
  }
}

inline void chunk(const std::string &head, const char *payload, size_t plen) {
  std::string f[5];
  int nf = px::split(head, f, 5);
  if (nf < 4 || !rx[0]) return;
  int cam = nf >= 5 ? atoi(f[4].c_str()) : (int) want;
  if (cam != want) return;  // still in flight from the camera before
  uint32_t seq = strtoul(f[1].c_str(), nullptr, 10), off = strtoul(f[2].c_str(), nullptr, 10);
  uint32_t total = strtoul(f[3].c_str(), nullptr, 10);
  if (total == 0 || total > MAX_FRAME) return;
  if (off == 0) {
    rx_seq = seq, rx_total = total, rx_got = 0;
  } else if (seq != rx_seq || off != rx_got) {
    return;  // a piece of a frame we are not building: the PC moves on to the next frame
  }
  uint8_t *dst = rx[fill];
  for (size_t i = 0; i + 3 < plen && rx_got < rx_total; i += 4) {
    uint32_t v = ((uint32_t) (payload[i] - 48) << 18) | ((uint32_t) (payload[i + 1] - 48) << 12) |
                 ((uint32_t) (payload[i + 2] - 48) << 6) | (uint32_t) (payload[i + 3] - 48);
    for (int b = 0; b < 3 && rx_got < rx_total; b++) dst[rx_got++] = (uint8_t) (v >> (16 - 8 * b));
  }
  if (rx_got < rx_total) return;
  xSemaphoreTake(decoder_free, portMAX_DELAY);  // at most one frame decoding; the PC keeps the rest in flight
  job_data = dst, job_len = rx_total, job_seq = rx_seq, job_cam = cam;
  fill ^= 1;
  rx_got = 0, rx_total = 0;
  xSemaphoreGive(job_sem);
}

// ---- cameras, loading screen and picker (main loop) ------------------------------------------------
inline std::string fit(const std::string &s, int sc, int width) {
  std::string t = s;
  while (!t.empty() && px::text_width(t.c_str(), sc) > width) t.pop_back();
  return t;
}
inline void txt(int x, int y, const std::string &s, uint16_t c, int sc) { px::text(x, y, s.c_str(), c, sc); }

inline std::vector<std::string> groups() {
  std::vector<std::string> g;
  for (int i = 0; i < ncams; i++)
    if (g.empty() || g.back() != cam_group[i]) g.push_back(cam_group[i]);
  return g;
}
inline std::vector<int> cams_in(const std::string &g) {
  std::vector<int> v;
  for (int i = 0; i < ncams; i++)
    if (cam_group[i] == g) v.push_back(i);
  return v;
}
inline int group_of(int cam) {
  auto g = groups();
  for (int i = 0; i < (int) g.size(); i++)
    if (cam >= 0 && cam < ncams && g[i] == cam_group[cam]) return i;
  return 0;
}

// Draws into `ui` and queues it for the panel after any frames already waiting.
template<typename F> inline void show_ui(F draw) {
  while (ui_busy) vTaskDelay(1);
  xSemaphoreTake(px_lock, portMAX_DELAY);
  uint16_t *save = px::buf;
  px::buf = ui;
  draw();
  px::buf = save;
  xSemaphoreGive(px_lock);
  swap_rows(ui, 0, px::H);
  ui_busy = true;
  Ready r{ui, 0, -1};
  xQueueSend(ready_q, &r, portMAX_DELAY);
}

inline void draw_loading() {
  show_ui([] {
    px::rect(0, 0, px::W, px::H, 0);
    bool known = want < ncams;
    if (known) {
      std::string g = (shuffle ? "SHUFFLE  " : "") + cam_group[want], n = fit(cam_name[want], 3, px::W - 24);
      txt(px::W / 2 - px::text_width(g.c_str(), 2) / 2, 186, g, C_DIM, 2);
      txt(px::W / 2 - px::text_width(n.c_str(), 3) / 2, 214, n, C_TXT, 3);
    }
    std::string st = status.empty() ? std::string("LOADING") : status;
    txt(px::W / 2 - px::text_width(st.c_str(), 2) / 2, known ? 262 : 233, st, st == "OFFLINE" ? C_STEP : C_DIM, 2);
  });
}

// Picker columns page when they hold more than PK_ROWS entries: the last row is MORE.
inline int per_page(int n) { return n > PK_ROWS ? PK_ROWS - 1 : PK_ROWS; }
inline int pages(int n) { return (n + per_page(n) - 1) / per_page(n); }
// The entry at row r of a column of n on page p: an index, -2 for MORE, -1 for nothing.
inline int at_row(int n, int p, int r) {
  if (n > PK_ROWS && r == PK_ROWS - 1) return -2;
  int i = p * per_page(n) + r;
  return r < per_page(n) && i < n ? i : -1;
}

static const int SHUFFLE_MIN[] = {0, 2, 5, 15};  // shuffle choices, minutes (0 = off)
static const int NSHUF = 4;
inline std::string shuffle_label(int i) { return i == 0 ? std::string("OFF") : "EVERY " + std::to_string(SHUFFLE_MIN[i]) + " MIN"; }

// Left column: SHUFFLE, then the groups. Right column: shuffle choices, or the group's cameras.
inline int left_count() { return 1 + (int) groups().size(); }
inline std::vector<std::string> right_items(std::vector<int> *cams = nullptr) {
  std::vector<std::string> v;
  if (pick_item == 0) {
    for (int i = 0; i < NSHUF; i++) v.push_back(shuffle_label(i));
    v.push_back("DAYLIGHT ONLY");  // row NSHUF: a toggle
    return v;
  }
  auto g = groups();
  if (pick_item - 1 >= (int) g.size()) return v;
  auto c = cams_in(g[pick_item - 1]);
  for (int i : c) v.push_back(cam_name[i]);
  if (cams) *cams = c;
  return v;
}

inline void button(int x, int y, int w, const std::string &label, bool on, bool more) {
  px::rect(x, y, w, PK_H - 6, on ? C_RULE : C_BAR);
  if (on) px::rect(x, y, 4, PK_H - 6, C_STEP);
  txt(x + 14, y + (PK_H - 6) / 2 - 7, fit(label, 2, w - 20), more ? C_STEP : on ? C_TXT : C_DIM, 2);
}

inline void draw_picker() {
  show_ui([] {
    px::rect(0, 0, px::W, px::H, C_PANEL);
    txt(PK_GX + 4, 14, "LIVE CAMS", C_DIM, 2);
    auto g = groups();
    int nl = left_count();
    for (int r = 0; r < PK_ROWS; r++) {
      int i = at_row(nl, lpage, r);
      if (i == -1) continue;
      std::string label = i == -2 ? "MORE " + std::to_string(lpage + 1) + "/" + std::to_string(pages(nl))
                                  : i == 0 ? std::string("SHUFFLE") : g[i - 1];
      button(PK_GX, PK_Y + r * PK_H, PK_GW, label, i == pick_item, i == -2);
    }
    std::vector<int> cams;
    auto items = right_items(&cams);
    int nr = (int) items.size();
    for (int r = 0; r < PK_ROWS; r++) {
      int i = at_row(nr, rpage, r);
      if (i == -1) continue;
      bool on = i >= 0 && (pick_item == 0 ? (i == NSHUF ? daylight : i == shuffle) : !shuffle && cams[i] == want);
      std::string label = i == -2 ? "MORE " + std::to_string(rpage + 1) + "/" + std::to_string(pages(nr)) : items[i];
      button(PK_CX, PK_Y + r * PK_H, PK_CW, label, on, i == -2);
    }
  });
}

inline void set_cam(int c) {
  if (c < 0 || c >= ncams) return;
  switched_ms = esphome::millis();
  if (c != want) {
    want = c;
    uint8_t b = (uint8_t) c;
    cam_pref.save(&b);
    status = "";
    tuning = true;
  }
  ui_dirty = true;
}

inline void set_shuffle(int s) {
  shuffle = std::max(0, std::min(NSHUF - 1, s));
  uint8_t b = (uint8_t) shuffle;
  shuffle_pref.save(&b);
}

// The next shuffle camera is drawn ahead and reported ("x<cam>"), so the PC can look its stream up early.
// In daylight-only, only cameras where it is day count (all of them if none is).
inline void draw_shuffle_pick() {
  if (ncams < 2) return;
  int lit = 0;
  for (int i = 0; i < ncams; i++) lit += i != want && !dark[i];
  bool skip = daylight && lit > 0;
  int n = skip ? lit : ncams - 1;
  int k = (int) (esp_random() % (uint32_t) n);
  for (int i = 0; i < ncams; i++) {
    if (i == want || (skip && dark[i])) continue;
    if (k-- == 0) {
      shuffle_pick = i;
      return;
    }
  }
}

inline void set_daylight(bool on) {
  daylight = on;
  uint8_t b = on;
  daylight_pref.save(&b);
  if (shuffle_pick >= 0 && shuffle_pick < ncams && daylight && dark[shuffle_pick]) draw_shuffle_pick();
}

inline void set_dark(const std::string &bits) {
  for (int i = 0; i < MAX_CAMS; i++) dark[i] = i < (int) bits.size() && bits[i] == '1';
  if (shuffle_pick >= 0 && shuffle_pick < ncams && daylight && dark[shuffle_pick]) draw_shuffle_pick();
}
inline void shuffle_next() {
  if (ncams < 2) return;
  if (shuffle_pick < 0 || shuffle_pick >= ncams || shuffle_pick == want) draw_shuffle_pick();
  set_cam(shuffle_pick);
  draw_shuffle_pick();
}

inline void set_list(const std::string &body) {
  int n = 0;
  size_t s = 0;
  while (n < MAX_CAMS && s <= body.size()) {
    size_t t = body.find('\t', s);
    std::string item = body.substr(s, t == std::string::npos ? std::string::npos : t - s);
    size_t bar = item.find('|');
    if (bar != std::string::npos) cam_group[n] = item.substr(0, bar), cam_name[n] = item.substr(bar + 1), n++;
    if (t == std::string::npos) break;
    s = t + 1;
  }
  ncams = n;
  if (want >= ncams) want = 0;
  if (status == "WAITING FOR PC") status = "";
  if (shuffle) draw_shuffle_pick();
  ui_dirty = true;
}

inline void open_picker() {
  picking = true;
  pick_item = shuffle ? 0 : group_of(want) + 1;
  lpage = pick_item / per_page(left_count());
  rpage = 0;
  if (!shuffle) {
    std::vector<int> cams;
    int nr = (int) right_items(&cams).size();
    for (int i = 0; i < (int) cams.size(); i++)
      if (cams[i] == want) rpage = i / per_page(nr);
  } else {
    rpage = 0;
  }
  ui_dirty = true;
}

inline void picker_tap(int x, int y) {
  int r = (y - PK_Y) / PK_H;
  bool row = y >= PK_Y && r < PK_ROWS;
  if (row && x >= PK_GX && x < PK_GX + PK_GW) {
    int i = at_row(left_count(), lpage, r);
    if (i == -2) lpage = (lpage + 1) % pages(left_count());
    else if (i >= 0) pick_item = i, rpage = 0;
    if (i != -1) {
      ui_dirty = true;
      return;
    }
  } else if (row && x >= PK_CX) {
    std::vector<int> cams;
    int nr = (int) right_items(&cams).size();
    int i = at_row(nr, rpage, r);
    if (i == -2) {
      rpage = (rpage + 1) % pages(nr);
      ui_dirty = true;
      return;
    }
    if (i == NSHUF && pick_item == 0) {  // DAYLIGHT ONLY: toggle, the picker stays open
      set_daylight(!daylight);
      ui_dirty = true;
      return;
    }
    if (i >= 0 && pick_item == 0) {
      set_shuffle(i);
      if (shuffle) shuffle_next();
    } else if (i >= 0) {
      set_shuffle(0);
      set_cam(cams[i]);
    }
  }
  picking = false, ui_dirty = true;
}

inline void handle_touch() {
  px::Event e = px::poll();
  if (e == px::NONE || ncams == 0) return;
  if (picking) {
    if (e == px::TAP) picker_tap(px::event_x, px::event_y);
    else if (e != px::HOLD) picking = false, ui_dirty = true;
    return;
  }
  auto g = groups();
  int gi = group_of(want);
  if (e == px::HOLD) {
    open_picker();
  } else if (e == px::TAP) {
    if (shuffle) {
      shuffle_next();
      return;
    }
    auto c = cams_in(g[gi]);
    for (int i = 0; i < (int) c.size(); i++)
      if (c[i] == want) {
        set_cam(c[(i + 1) % c.size()]);
        break;
      }
  } else if (e == px::SWIPE_LEFT || e == px::SWIPE_RIGHT) {
    set_shuffle(0);
    int ng = (gi + (e == px::SWIPE_LEFT ? 1 : (int) g.size() - 1)) % (int) g.size();
    set_cam(cams_in(g[ng])[0]);
  }
}

// Every 20 ms from the main loop: touch, shuffle, and the picker or loading screen when it changed.
inline void frame() {
  handle_touch();
  uint32_t now = esphome::millis();
  if (shuffle && !picking && ncams > 1) {
    bool due = now - switched_ms > (uint32_t) SHUFFLE_MIN[shuffle] * 60000u;
    bool dead = tuning && status == "OFFLINE" && now - switched_ms > 4000;  // skip cameras that are down
    bool night = daylight && dark[want] && now - switched_ms > 10000;      // night fell there (or never lit)
    if (due || dead || night) shuffle_next();
  }
  if (!ui_dirty) return;
  ui_dirty = false;
  if (picking) draw_picker();
  else if (tuning) draw_loading();
}

// The message is read in place (the API's own buffer): a 24 KB copy per frame piece, 30 a second, fragmented the
// heap until an allocation failed after about 90 minutes.
inline void update(std::string_view data) {
  if (done_us && data.size() > 2 && data[0] == 'f' && rx_got == 0)  // the start of a frame
    idle_ms = (esphome::micros() - done_us + 500) / 1000;
  size_t nl = data.find('\n');
  if (data.size() > 2 && data[0] == 'f' && data[1] == '\t' && nl != std::string_view::npos) {
    chunk(std::string(data.substr(0, nl)), data.data() + nl + 1, data.size() - nl - 1);
  } else if (data.size() >= 2 && data[0] == 'c' && data[1] == '\t') {
    size_t n = std::min<size_t>(data.size() - 2, sizeof caption - 1);
    memcpy(caption, data.data() + 2, n);
    caption[n] = 0;
  } else if (data.size() >= 3 && data[0] == 'o' && data[1] == '\t') {
    dither_full = data[2] == '1';
  } else if (data.size() >= 3 && data[0] == 'u' && data[1] == '\t') {
    set_shuffle(atoi(std::string(data.substr(2, 8)).c_str()));
    if (shuffle) shuffle_next();
  } else if (data.size() >= 2 && data[0] == 'n' && data[1] == '\t') {
    set_dark(std::string(data.substr(2)));
  } else if (data.size() >= 3 && data[0] == 'y' && data[1] == '\t') {
    set_daylight(data[2] == '1');
    ui_dirty = true;
  } else if (data.size() >= 3 && data[0] == 'w' && data[1] == '\t') {
    set_cam(atoi(std::string(data.substr(2, 8)).c_str()));
  } else if (data.size() >= 2 && data[0] == 'l' && data[1] == '\t') {
    set_list(std::string(data.substr(2)));
  } else if (data.size() >= 2 && data[0] == 's' && data[1] == '\t') {
    std::string st(data.substr(2, 38));
    if (st != status) status = st, ui_dirty = true;
    if (!st.empty() && !tuning) tuning = true, ui_dirty = true;
  }
}

inline std::string report() {
  char b[160];
  snprintf(b, sizeof b, "v%d x%d s%u n%u d%u p%u b%u i%u c%u y%d l%d h%u m%u q%u", (int) want, shuffle ? shuffle_pick : -1, (unsigned) shown_seq, (unsigned) shown,
           (unsigned) decode_ms, (unsigned) push_ms, (unsigned) bad, (unsigned) idle_ms, (unsigned) cycle_ms, (int) daylight, ncams,
           (unsigned) (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned) (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned) (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
  return b;
}

inline void init() {
  for (auto &r : rx) r = (uint8_t *) heap_caps_malloc(MAX_FRAME, MALLOC_CAP_SPIRAM);
  // the decoder writes straight into the screen buffers, which it needs 16-byte aligned; pixels.h's are unused
  heap_caps_free(px::buf), heap_caps_free(px::prev), px::prev = nullptr;
  for (auto &b : fb) b = (uint16_t *) heap_caps_aligned_alloc(16, px::W * px::H * 2, MALLOC_CAP_SPIRAM);
  rgb = (uint8_t *) heap_caps_aligned_alloc(16, px::W * px::H * 3, MALLOC_CAP_SPIRAM);
  ui = (uint16_t *) heap_caps_malloc(px::W * px::H * 2, MALLOC_CAP_SPIRAM);
  px::buf = fb[0];
  memset(fb[0], 0, px::W * px::H * 2);
  memset(fb[1], 0, px::W * px::H * 2);
  C_TXT = px::hex(0xEEF2F6), C_DIM = px::hex(0x8A9BB0), C_PANEL = px::hex(0x0D1925), C_RULE = px::hex(0x233649);
  C_BAR = px::hex(0x1B2D40), C_STEP = px::hex(0xFFB547);
  cam_pref = esphome::global_preferences->make_preference<uint8_t>(0x4C495643u, true);
  uint8_t b;
  if (cam_pref.load(&b) && b < MAX_CAMS) want = b;
  shuffle_pref = esphome::global_preferences->make_preference<uint8_t>(0x4C495653u, true);
  if (shuffle_pref.load(&b) && b < 4) shuffle = b;
  daylight_pref = esphome::global_preferences->make_preference<uint8_t>(0x4C495644u, true);
  if (daylight_pref.load(&b)) daylight = b != 0;
  px_lock = xSemaphoreCreateMutex();
  job_sem = xSemaphoreCreateBinary();
  ready_q = xQueueCreate(2, sizeof(Ready));
  decoder_free = xSemaphoreCreateBinary();
  slot_free = xSemaphoreCreateCounting(2, 2);  // both buffers free: the panel keeps its own copy of what it shows
  xSemaphoreGive(decoder_free);
  xTaskCreatePinnedToCore(decoder_task, "jpeg", 8192, nullptr, 5, nullptr, 0);
  xTaskCreatePinnedToCore(pusher_task, "push", 4096, nullptr, 1, nullptr, 1);  // loop priority: it shares core 1 with receiving
}

}  // namespace live
