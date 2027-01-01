// Made by: python tools/blackhole_pack.py
// Where each part of blackhole/blackhole.bin starts, and the numbers it was made with.
#pragma once
#include <cstdint>
namespace blackhole {
static const uint32_t REST_U_AT = 0;
static const uint32_t REST_T_AT = 98816;
static const uint32_t REST_AWAY_AT = 197632;
static const uint32_t SEEN_AT_AT = 198656;
static const uint32_t RINGS_AT = 200704;
static const uint32_t PATTERN_AT = 208896;
static const uint32_t DOTS_AT = 307200;
static const uint32_t NOISE_AT = 311296;
static const uint32_t MILKY_AT = 313344;
static const uint32_t MILKY_TINT_AT = 575488;
static const uint32_t STARS_AT = 587776;
static const uint32_t PHOTO_M87_AT = 660544;
static const uint32_t PHOTO_SGRA_AT = 686144;
static const uint32_t EHT_COLOURS_AT = 711744;
static const uint32_t SHOT0_ROWS_AT = 711936;
static const uint32_t SHOT0_SPANS_AT = 713872;
static const uint32_t SHOT0_NODES_AT = 719760;
static const uint32_t SHOT0_RING_AT = 844560;
static const uint32_t SHOT0_SKY_AT = 858048;
static const uint32_t SHOT0_STARS_AT = 880384;
static const uint32_t SHOT1_ROWS_AT = 882192;
static const uint32_t SHOT1_SPANS_AT = 884128;
static const uint32_t SHOT1_NODES_AT = 891088;
static const uint32_t SHOT1_RING_AT = 1075872;
static const uint32_t SHOT1_SKY_AT = 1088544;
static const uint32_t SHOT1_STARS_AT = 1110880;
static const uint32_t SHOT2_ROWS_AT = 1112720;
static const uint32_t SHOT2_SPANS_AT = 1114656;
static const uint32_t SHOT2_NODES_AT = 1121968;
static const uint32_t SHOT2_RING_AT = 1342896;
static const uint32_t SHOT2_SKY_AT = 1354480;
static const uint32_t SHOT2_STARS_AT = 1376816;
static const uint32_t SHOT3_ROWS_AT = 1378896;
static const uint32_t SHOT3_SPANS_AT = 1380832;
static const uint32_t SHOT3_NODES_AT = 1388720;
static const uint32_t SHOT3_RING_AT = 1616448;
static const uint32_t SHOT3_STARS_AT = 1628928;
static const uint32_t SHOT4_ROWS_AT = 1628928;
static const uint32_t SHOT4_SPANS_AT = 1630864;
static const uint32_t SHOT4_NODES_AT = 1638672;
static const uint32_t SHOT4_RING_AT = 1856880;
static const uint32_t SHOT4_STARS_AT = 1869248;
static const float CAMERA = 40.0f, WARP_EPS = 0.01f, WARP_LOW = -6.255011f, WARP_STEP = 0.05409716f;
static const int NB = 256, NPSI = 193, NSTAR = 9096, PHOTO = 160;
static const float U_LOW = -0.05f, U_SPAN = 1.65f, T_SPAN = 256.0f;
static const float SKY_L = 20.0f, SKY_B = -10.0f, SKY_ROLL = 32.0f, MW_B = 45.0f;
struct DiskData {
  float spin, r_in, r_out;
};
static const DiskData DISKS[4] = {{0.0f, 6.0f, 17.0f}, {0.998f, 1.236971f, 13.0f}, {0.94f, 1.45f, 12.0f}, {0.94f, 1.45f, 12.0f}};
struct ShotData {
  uint8_t disk, tilt;
  float scale;
  int cx, cy, nodes, spans, rings, stars;
  uint32_t rows_at, spans_at, nodes_at, ring_at, sky_at, stars_at;
};
static const ShotData SHOTS[5] = {
    {1, 82, 800.0f, -14, 0, 15599, 735, 1686, 225, SHOT0_ROWS_AT, SHOT0_SPANS_AT, SHOT0_NODES_AT, SHOT0_RING_AT, SHOT0_SKY_AT, SHOT0_STARS_AT},
    {1, 62, 800.0f, -14, 0, 23097, 870, 1583, 230, SHOT1_ROWS_AT, SHOT1_SPANS_AT, SHOT1_NODES_AT, SHOT1_RING_AT, SHOT1_SKY_AT, SHOT1_STARS_AT},
    {1, 25, 720.0f, -6, 0, 27616, 913, 1448, 259, SHOT2_ROWS_AT, SHOT2_SPANS_AT, SHOT2_NODES_AT, SHOT2_RING_AT, SHOT2_SKY_AT, SHOT2_STARS_AT},
    {2, 163, 20000.0f, 0, 0, 28466, 986, 1559, 0, SHOT3_ROWS_AT, SHOT3_SPANS_AT, SHOT3_NODES_AT, SHOT3_RING_AT, 0, SHOT3_STARS_AT},
    {3, 150, 20000.0f, 0, 0, 27276, 976, 1546, 0, SHOT4_ROWS_AT, SHOT4_SPANS_AT, SHOT4_NODES_AT, SHOT4_RING_AT, 0, SHOT4_STARS_AT},
};
}  // namespace blackhole
