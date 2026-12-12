// Night sky over Portland, Maine (a city-level point, 43.66 N 70.26 W), worked out from the real clock: 742 stars
// of the Yale Bright Star Catalogue in their real places with faint constellation lines, the Sun, the Moon with its
// real phase, and Mercury, Venus, Mars, Jupiter and Saturn from low-precision orbital elements (good to a fraction
// of a degree). The sky fades through dusk and dawn and is plain blue by day; the faintest stars drop out in
// twilight and moonlight and near the horizon. Meteors: a few sporadic ones an hour, more from the radiant of an
// active shower (Quadrantids, Lyrids, Eta Aquariids, Perseids, Draconids, Orionids, Leonids, Geminids, Ursids),
// strongest on its peak night. A plane now and then. Trees and a few houses along the bottom, lit in the evening.
// The view is a still 110-degree look from the horizon up to the zenith. Tap: turn to the next point (S, W, N, E).
#pragma once
#include "dio_nightsky_stars.h"

namespace diorama {
namespace nightsky {
static const float LAT = 43.66f, LON = -70.26f, D2R = 0.0174533f, R2D = 57.29578f;
static const float ALT0 = 25, HALF = 55;  // the view's centre height and half width, degrees
static const int NMET = 6, NPL = 5, NTREE = 150, NHOUSE = 7, NWIN = 18;
enum { MERCURY, VENUS, MARS, JUPITER, SATURN };
struct Meteor { float x, y, vx, vy; int16_t life, max; uint8_t on, col; float br; };
struct Plane { float x, y, vx, trail; int16_t t; uint8_t on; };
struct Tree { float az, w, h; uint8_t pine; };
struct House { float az, w, h, roof; };
struct Win { float az, alt; uint8_t house; float bed; };
struct State {
  int facing, recalc;
  float az0, sun_alt, sun_az, moon_alt, moon_az, moon_elong, moon_frac, moon_dist, limit, dayf, rate_sp, rate_sh;
  float rad_alt, rad_az;  // the strongest active shower's radiant
  float pl_alt[NPL], pl_az[NPL], pl_mag[NPL], lst;
  float st_alt[NSTAR], st_az[NSTAR], sx[NSTAR], sy[NSTAR];
  uint8_t vis[NSTAR];
  Meteor m[NMET];
  Plane plane;
  int plane_wait;
  Tree tree[NTREE];
  House house[NHOUSE];
  Win win[NWIN];
};
inline State *S = nullptr;
inline float *t_sin = nullptr, *t_cos = nullptr, *t_az = nullptr;  // per pixel: altitude sine and cosine, azimuth
inline uint8_t *mask = nullptr;  // per pixel: 0 sky, 1 tree, 2 house, 3 ground, 4+k window k
inline uint16_t *bg = nullptr;
inline float star_ra[NSTAR], star_sd[NSTAR], star_cd[NSTAR];
inline float KS = 74, CY = 101, SA0 = 0, CA0 = 1;

inline float rev(double x) { x = fmod(x, 360.0); return (float) (x < 0 ? x + 360 : x); }
inline float sind(float a) { return sinf(a * D2R); }
inline float cosd(float a) { return cosf(a * D2R); }
inline float smooth(float a, float b, float x) {
  float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3 - 2 * t);
}

// ---- where things are ---------------------------------------------------------------------------------------
inline double jd_now() { return utc_now() / 86400.0 + 2440587.5; }
inline float lst_deg(double jd) { return rev(280.46061837 + 360.98564736629 * (jd - 2451545.0) + LON); }
inline void to_altaz(float ra, float dec, float lst, float &alt, float &az) {
  float H = (lst - ra) * D2R, sd = sind(dec), cd = cosd(dec);
  float sa = sinf(LAT * D2R) * sd + cosf(LAT * D2R) * cd * cosf(H);
  alt = asinf(std::clamp(sa, -1.0f, 1.0f)) * R2D;
  az = atan2f(-cd * sinf(H), sd * cosf(LAT * D2R) - cd * cosf(H) * sinf(LAT * D2R)) * R2D;
  if (az < 0) az += 360;
}
inline float refract(float alt) {  // the air lifts things near the horizon (Saemundsson, degrees)
  if (alt < -1.5f) return alt;
  return alt + 1.02f / tanf((alt + 10.3f / (alt + 5.11f)) * D2R) / 60.0f;
}
inline void ecl_to_eq(float lon, float lat, float ecl, float &ra, float &dec) {
  float x = cosd(lon) * cosd(lat), y = sind(lon) * cosd(lat), z = sind(lat);
  float ye = y * cosd(ecl) - z * sind(ecl), ze = y * sind(ecl) + z * cosd(ecl);
  ra = rev(atan2f(ye, x) * R2D), dec = atan2f(ze, sqrtf(x * x + ye * ye)) * R2D;
}
// Orbital elements after Paul Schlyter's "How to compute planetary positions" (d: days from 2000 Jan 0.0 UT).
inline void kepler(float M, float e, float &E) {
  E = M + e * R2D * sind(M) * (1 + e * cosd(M));
  for (int k = 0; k < 6; k++) E = E - (E - e * R2D * sind(E) - M) / (1 - e * cosd(E));
}
inline void orbit(double N, double i, double w, double a, double e, double M, float &x, float &y, float &z) {
  float Mr = rev(M), E;
  kepler(Mr, (float) e, E);
  float xv = a * (cosd(E) - e), yv = a * sqrtf(1 - e * e) * sind(E);
  float v = atan2f(yv, xv) * R2D, r = sqrtf(xv * xv + yv * yv), vw = v + rev(w), n = rev(N);
  x = r * (cosd(n) * cosd(vw) - sind(n) * sind(vw) * cosd(i));
  y = r * (sind(n) * cosd(vw) + cosd(n) * sind(vw) * cosd(i));
  z = r * sind(vw) * sind(i);
}
inline void compute_bodies() {
  double jd = jd_now(), d = jd - 2451543.5;
  float lst = lst_deg(jd), ecl = 23.4393f - 3.563e-7f * d;
  // the Sun
  double ws = 282.9404 + 4.70935e-5 * d, Ms = 356.0470 + 0.9856002585 * d;
  float es = 0.016709f - 1.151e-9f * d, E;
  kepler(rev(Ms), es, E);
  float xv = cosd(E) - es, yv = sqrtf(1 - es * es) * sind(E);
  float sun_lon = rev(atan2f(yv, xv) * R2D + ws), rs = sqrtf(xv * xv + yv * yv);
  float xs = rs * cosd(sun_lon), ys = rs * sind(sun_lon), ra, dec;
  ecl_to_eq(sun_lon, 0, ecl, ra, dec);
  to_altaz(ra, dec, lst, S->sun_alt, S->sun_az);
  S->sun_alt = refract(S->sun_alt);
  // the Moon, with the larger perturbations and the parallax of a point on the Earth's surface
  double Nm = 125.1228 - 0.0529538083 * d, wm = 318.0634 + 0.1643573223 * d, Mm = 115.3654 + 13.0649929509 * d;
  float x, y, z;
  orbit(Nm, 5.1454, wm, 60.2666, 0.054900, Mm, x, y, z);
  float lon = atan2f(y, x) * R2D, lat = atan2f(z, sqrtf(x * x + y * y)) * R2D, r = sqrtf(x * x + y * y + z * z);
  float Ls = rev(Ms + ws), Lm = rev(Nm + wm + Mm), D = rev(Lm - Ls), F = rev(Lm - Nm), mm = rev(Mm), ms = rev(Ms);
  lon += -1.274f * sind(mm - 2 * D) + 0.658f * sind(2 * D) - 0.186f * sind(ms) - 0.059f * sind(2 * mm - 2 * D) -
         0.057f * sind(mm - 2 * D + ms) + 0.053f * sind(mm + 2 * D) + 0.046f * sind(2 * D - ms) + 0.041f * sind(mm - ms) -
         0.035f * sind(D) - 0.031f * sind(mm + ms) - 0.015f * sind(2 * F - 2 * D) + 0.011f * sind(mm - 4 * D);
  lat += -0.173f * sind(F - 2 * D) - 0.055f * sind(mm - F - 2 * D) - 0.046f * sind(mm + F - 2 * D) + 0.033f * sind(F + 2 * D) +
         0.017f * sind(2 * mm + F);
  r += -0.58f * cosd(mm - 2 * D) - 0.46f * cosd(2 * D);
  ecl_to_eq(rev(lon), lat, ecl, ra, dec);
  to_altaz(ra, dec, lst, S->moon_alt, S->moon_az);
  S->moon_alt = refract(S->moon_alt - asinf(cosd(S->moon_alt) / r) * R2D);
  S->moon_elong = acosf(std::clamp(cosd(sun_lon - lon) * cosd(lat), -1.0f, 1.0f)) * R2D;
  S->moon_frac = (1 - cosd(S->moon_elong)) / 2, S->moon_dist = r;
  // the planets
  static const double EL[NPL][12] = {
      {48.3313, 3.24587e-5, 7.0047, 5.00e-8, 29.1241, 1.01444e-5, 0.387098, 0.205635, 5.59e-10, 168.6562, 4.0923344368, -0.36},
      {76.6799, 2.46590e-5, 3.3946, 2.75e-8, 54.8910, 1.38374e-5, 0.723330, 0.006773, -1.302e-9, 48.0052, 1.6021302244, -4.34},
      {49.5574, 2.11081e-5, 1.8497, -1.78e-8, 286.5016, 2.92961e-5, 1.523688, 0.093405, 2.516e-9, 18.6021, 0.5240207766, -1.51},
      {100.4542, 2.76854e-5, 1.3030, -1.557e-7, 273.8777, 1.64505e-5, 5.20256, 0.048498, 4.469e-9, 19.8950, 0.0830853001, -9.25},
      {113.6634, 2.38980e-5, 2.4886, -1.081e-7, 339.3939, 2.97661e-5, 9.55475, 0.055546, -9.499e-9, 316.9670, 0.0334442282, -9.0}};
  float Mj = rev(EL[JUPITER][9] + EL[JUPITER][10] * d), Msa = rev(EL[SATURN][9] + EL[SATURN][10] * d);
  for (int p = 0; p < NPL; p++) {
    const double *q = EL[p];
    orbit(q[0] + q[1] * d, q[2] + q[3] * d, q[4] + q[5] * d, q[6], q[7] + q[8] * d, q[9] + q[10] * d, x, y, z);
    float rh = sqrtf(x * x + y * y + z * z);
    if (p == JUPITER || p == SATURN) {  // the great inequality and friends
      float hl = atan2f(y, x) * R2D, hb = asinf(z / rh) * R2D;
      if (p == JUPITER)
        hl += -0.332f * sind(2 * Mj - 5 * Msa - 67.6f) - 0.056f * sind(2 * Mj - 2 * Msa + 21) + 0.042f * sind(3 * Mj - 5 * Msa + 21) -
              0.036f * sind(Mj - 2 * Msa) + 0.022f * cosd(Mj - Msa) + 0.023f * sind(2 * Mj - 3 * Msa + 52) - 0.016f * sind(Mj - 5 * Msa - 69);
      else {
        hl += 0.812f * sind(2 * Mj - 5 * Msa - 67.6f) - 0.229f * cosd(2 * Mj - 4 * Msa - 2) + 0.119f * sind(Mj - 2 * Msa - 3) +
              0.046f * sind(2 * Mj - 6 * Msa - 69) + 0.014f * sind(Mj - 3 * Msa + 32);
        hb += -0.020f * cosd(2 * Mj - 4 * Msa - 2) + 0.018f * sind(2 * Mj - 6 * Msa - 49);
      }
      x = rh * cosd(hl) * cosd(hb), y = rh * sind(hl) * cosd(hb), z = rh * sind(hb);
    }
    float xg = x + xs, yg = y + ys, zg = z, R = sqrtf(xg * xg + yg * yg + zg * zg);
    float glon = atan2f(yg, xg) * R2D, glat = asinf(zg / R) * R2D;
    ecl_to_eq(rev(glon), glat, ecl, ra, dec);
    to_altaz(ra, dec, lst, S->pl_alt[p], S->pl_az[p]);
    S->pl_alt[p] = refract(S->pl_alt[p]);
    float fv = acosf(std::clamp((rh * rh + R * R - rs * rs) / (2 * rh * R), -1.0f, 1.0f)) * R2D;
    static const float FV[NPL] = {0.027f, 0.013f, 0.016f, 0.005f, 0.0f};
    S->pl_mag[p] = (float) q[11] + 5 * log10f(rh * R) + FV[p] * fv;
  }
  S->lst = lst;
}

// the stars, turned to the sky for the current sidereal time
inline void compute_stars() {
  float sl = sinf(LAT * D2R), cl = cosf(LAT * D2R);
  for (int i = 0; i < NSTAR; i++) {
    float H = (S->lst - star_ra[i]) * D2R, ch = cosf(H);
    float sa = sl * star_sd[i] + cl * star_cd[i] * ch;
    float alt = asinf(std::clamp(sa, -1.0f, 1.0f)) * R2D;
    S->st_alt[i] = alt < -2 ? -90 : refract(alt);
    if (alt < -2) continue;
    float az = atan2f(-star_cd[i] * sinf(H), star_sd[i] * cl - star_cd[i] * ch * sl) * R2D;
    S->st_az[i] = az < 0 ? az + 360 : az;
  }
}
inline void precess_catalogue() {  // J2000 to now, the usual first-order formula
  float t = (float) ((jd_now() - 2451545.0) / 365.25);
  for (int i = 0; i < NSTAR; i++) {
    float ra = STARS[i].ra, dec = STARS[i].dec;
    float r2 = ra + (0.012812f + 0.005567f * sind(ra) * tanf(std::clamp(dec, -89.0f, 89.0f) * D2R)) * t;
    float d2 = dec + 0.005567f * cosd(ra) * t;
    star_ra[i] = r2, star_sd[i] = sind(d2), star_cd[i] = cosd(d2);
  }
}

// ---- the view -----------------------------------------------------------------------------------------------
inline bool project(float alt, float az, float &x, float &y) {  // stereographic, centred on (az0, ALT0)
  float sa = sind(alt), ca = cosd(alt), dl = (az - S->az0) * D2R, cdl = cosf(dl);
  float cc = SA0 * sa + CA0 * ca * cdl;
  if (cc < -0.2f) return false;
  float k = 2 / (1 + cc);
  x = 80 + KS * k * ca * sinf(dl);
  y = CY - KS * k * (CA0 * sa - SA0 * ca * cdl);
  return x > -20 && x < W + 20 && y > -20 && y < H + 20;
}
inline void place_stars() {
  for (int i = 0; i < NSTAR; i++) {
    S->vis[i] = 0;
    if (S->st_alt[i] < -1) continue;
    float x, y;
    if (project(S->st_alt[i], S->st_az[i], x, y)) S->sx[i] = x, S->sy[i] = y, S->vis[i] = 1;
  }
}
inline float wrap180(float a) {
  a = fmodf(a, 360);
  if (a > 180) a -= 360;
  if (a < -180) a += 360;
  return a;
}

// ---- the treeline and houses, fixed in azimuth so they stay put when the view turns ----------------------------
inline float ground_h(float az) { return 0.7f + 0.5f * sind(az * 3 + 40) + 0.3f * sind(az * 7 + 10) + 0.15f * sind(az * 17); }
inline void make_world() {
  uint32_t keep = rng_state;
  rng_state = 0x51C7A9u;
  for (int k = 0; k < NHOUSE; k++) {  // houses across the road, most of them to the south and west
    static const float AZ[NHOUSE] = {146, 194, 236, 268, 304, 40, 108};
    House &h = S->house[k];
    h = {AZ[k] + frange(-3, 3), frange(9, 13), frange(3.4f, 4.6f), frange(4.0f, 5.5f)};
  }
  int nw = 0;
  for (int k = 0; k < NHOUSE && nw < NWIN; k++) {
    House &h = S->house[k];
    int n = 2 + (rnd() % 2);
    for (int j = 0; j < n && nw < NWIN; j++) {
      float f = (j + 0.5f) / n - 0.5f;
      S->win[nw++] = {h.az + f * h.w * 0.7f, ground_h(h.az) + h.h * frange(0.35f, 0.5f), (uint8_t) k, frange(20.5f, 24.8f)};
    }
  }
  for (int k = nw; k < NWIN; k++) S->win[k].house = 255;
  for (int k = 0; k < NTREE; k++) {
    Tree &t = S->tree[k];
    float az;
    for (int tries = 0;; tries++) {  // keep the trees off the houses' faces (they can stand behind the roofs)
      az = frange(0, 360);
      bool ok = true;
      for (auto &h : S->house)
        if (fabsf(wrap180(az - h.az)) < h.w * 0.5f + 1) ok = false;
      if (ok || tries > 8) break;
    }
    bool pine = rnd() % 10 < 6;
    // taller to the north and east, lower over the houses to the south so the sky shows
    float tall = 0.7f + 0.3f * (0.5f + 0.5f * cosd(az));
    t = {az, pine ? frange(1.6f, 3.0f) : frange(2.6f, 4.6f), (pine ? frange(7, 18) : frange(6, 13)) * tall, (uint8_t) pine};
  }
  rng_state = keep;
}
// what is at altitude alt, azimuth az: 0 sky, 1 tree, 2 house, 3 ground, 4+k window k
inline uint8_t world_at(float alt, float az, int x, int y) {
  float g = ground_h(az);
  if (alt < g) return 3;
  for (int k = 0; k < NHOUSE; k++) {
    const House &h = S->house[k];
    float d = fabsf(wrap180(az - h.az)) / (h.w * 0.5f);
    if (d > 1.08f) continue;
    float top = ground_h(h.az) + h.h;
    if (d <= 1 && alt < top) {
      for (int j = 0; j < NWIN; j++) {
        const Win &w = S->win[j];
        if (w.house == k && fabsf(wrap180(az - w.az)) < 0.9f && fabsf(alt - w.alt) < 0.75f) return 4 + j;
      }
      return 2;
    }
    if (alt < top + h.roof * (1.08f - d)) return 2;  // the gable, with eaves
    float cx = wrap180(az - h.az) - h.w * 0.22f;  // a chimney
    if (cx > 0 && cx < 0.7f && alt < top + h.roof * 0.9f) return 2;
  }
  float scrub = g + 0.9f + 0.6f * sind(az * 11 + 3) * sind(az * 5) + 0.4f * sind(az * 29);  // brush along the field edge
  if (alt < scrub) return 1;
  uint32_t hsh = (x * 73856093u) ^ (y * 19349663u);
  hsh ^= hsh >> 13;
  bool bare = month >= 11 || month <= 4;
  for (int k = 0; k < NTREE; k++) {
    const Tree &t = S->tree[k];
    float da = fabsf(wrap180(az - t.az));
    if (da > t.w + 0.2f) continue;
    float base = ground_h(t.az), rel = (alt - base) / t.h;
    if (rel < 0 || rel > 1) continue;
    if (t.pine) {  // tiers of branches narrowing to a spike
      float tier = rel * 6 - floorf(rel * 6);
      float half = t.w * (1 - rel) * (0.55f + 0.45f * (1 - tier));
      if (rel < 0.1f) half = t.w * 0.12f;
      if (da < half) return 1;
    } else {  // a maple: trunk, and a round crown that is only twigs in winter
      if (rel < 0.45f && da < t.w * 0.1f) return 1;
      float cy = 0.62f, ry = 0.38f, e = (da / t.w) * (da / t.w) + ((rel - cy) / ry) * ((rel - cy) / ry);
      if (e < 1) {
        if (!bare) return 1;
        if (e < 0.25f ? hsh % 3 != 0 : hsh % 3 == 0) return 1;
        if (da < t.w * 0.08f && rel < 0.85f) return 1;
      }
    }
  }
  return 0;
}

inline void set_view() {
  static const float AZ0[4] = {180, 270, 0, 90};
  S->az0 = AZ0[S->facing & 3];
  SA0 = sind(ALT0), CA0 = cosd(ALT0);
  float k = 2 / (1 + CA0 * cosd(HALF));
  KS = 80 / (k * sind(HALF));
  CY = 134 - KS * 2 * tanf(ALT0 * 0.5f * D2R);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {  // the inverse projection, once per view
      float u = (x + 0.5f - 80) / KS, v = (CY - y - 0.5f) / KS, rho = sqrtf(u * u + v * v);
      float c = 2 * atanf(rho / 2), sc = sinf(c), cc = cosf(c);
      float sa = rho < 1e-6f ? SA0 : cc * SA0 + v * sc * CA0 / rho;
      float az = S->az0 + atan2f(u * sc, rho * CA0 * cc - v * SA0 * sc) * R2D;
      az = fmodf(az + 720, 360);
      int i = y * W + x;
      t_sin[i] = sa, t_cos[i] = sqrtf(std::max(0.0f, 1 - sa * sa)), t_az[i] = az;
      mask[i] = world_at(asinf(sa) * R2D, az, x, y);
    }
}

// ---- the sky's colour ---------------------------------------------------------------------------------------
inline void build_sky() {
  float sa = S->sun_alt, D = smooth(-16, 3, sa), Dn = 1 - D;
  float ssa = sind(sa), sca = cosd(sa), msa = sind(S->moon_alt), mca = cosd(S->moon_alt);
  float tw = smooth(-15, -4, sa) * (1 - smooth(3, 12, sa));  // dusk and dawn colours
  float mf = S->moon_frac * smooth(-1, 12, S->moon_alt) * (1 - smooth(-6, 0, sa));
  S->dayf = D;
  float lh = local_hours();
  bool winter = month == 12 || month <= 3;
  for (int i = 0; i < W * H; i++) {
    float h = 1 - std::max(0.0f, t_sin[i]), h3 = h * h * h;
    uint8_t m = mask[i];
    if (m == 0) {
      float cosA = t_sin[i] * ssa + t_cos[i] * sca * cosd(t_az[i] - S->sun_az);
      float r = 2 + 12 * h3, g = 4 + 14 * h3, b = 14 + 22 * h3;  // night
      r += 20 * h3 * h3, g += 14 * h3 * h3, b += 10 * h3 * h3;  // the town's glow low down
      float dr = 38 + 112 * h3, dg = 98 + 92 * h3, db = 196 + 32 * h3;  // day
      r = r * Dn + dr * D, g = g * Dn + dg * D, b = b * Dn + db * D;
      if (tw > 0) {
        float sun = expf((cosA - 1) * 2.5f), low = h3 * h;
        r += tw * (230 * sun * low + 70 * (1 - sun) * h3), g += tw * (110 * sun * low + 30 * (1 - sun) * h3);
        b += tw * (30 * sun * low + 60 * (1 - sun) * h3);
      }
      if (sa > -1) {  // the Sun's glare
        float sun = expf((cosA - 1) * 60);
        r += 120 * sun, g += 110 * sun, b += 80 * sun;
      }
      if (mf > 0) {
        float cosM = t_sin[i] * msa + t_cos[i] * mca * cosd(t_az[i] - S->moon_az);
        float halo = expf((cosM - 1) * 300) * 40 + expf((cosM - 1) * 30) * 10;
        r += mf * (6 + halo), g += mf * (9 + halo), b += mf * (20 + halo * 1.1f);
      }
      static const int8_t BAYER[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
      float dth = (BAYER[(i & 3) + ((i / W) & 3) * 4] - 7.5f) * 0.55f;  // ordered dither against banding
      bg[i] = rgb(std::clamp(r + dth, 0.0f, 255.0f), std::clamp(g + dth * 0.5f, 0.0f, 255.0f), std::clamp(b + dth, 0.0f, 255.0f));
    } else {
      int x = i % W, y = i / W;
      uint32_t hs = (x * 2654435761u) ^ (y * 40503u);
      hs ^= hs >> 15;
      uint16_t c;
      if (m == 3) {  // the ground: a field, snowy in winter, lit a little by the Moon
        float near = std::clamp((y - 120) / 40.0f, 0.0f, 1.0f);
        float lit = (0.05f + 0.95f * D + 0.22f * mf) * (0.8f + 0.25f * near);
        int base = winter ? 170 : 70, n = (hs % 9) - 4;
        if (winter && ((x * 7 + y * 13) % 23 == 0 || (hs % 41) == 0)) n -= 18;  // stubble through the snow
        c = winter ? rgb(std::min(255.0f, (base + n) * lit), std::min(255.0f, (base + 4 + n) * lit), std::min(255.0f, (base + 16 + n) * lit + 6))
                   : rgb((60 + n) * lit + 3, (72 + n) * lit + 4, (44 + n) * lit + 8);
      } else if (m == 1) {
        c = mix(rgb(5, 7, 12), rgb(30, 52, 38), D);
      } else if (m == 2) {
        c = mix(rgb(8, 8, 14), rgb(70, 64, 66), D);
      } else {
        const Win &w = S->win[m - 4];
        float bed = w.bed;
        bool lit = D < 0.6f && ((lh > 15 && lh < bed) || (bed > 24 && lh < bed - 24) || (lh > 6.0f + (m % 3) * 0.4f && lh < 8));
        c = lit ? rgb(236, 180, 96) : mix(rgb(10, 10, 16), rgb(70, 80, 96), D);
      }
      bg[i] = c;
    }
  }
}

// ---- meteors ------------------------------------------------------------------------------------------------
struct Shower { float ra, dec, zhr; uint8_t mon, day; float width; };
static const Shower SHOWERS[] = {
    {230, 49, 110, 1, 3, 0.6f},   // Quadrantids
    {271, 34, 18, 4, 22, 1.0f},   // Lyrids
    {338, -1, 50, 5, 6, 3.0f},    // Eta Aquariids
    {48, 58, 100, 8, 12, 2.5f},   // Perseids
    {262, 54, 10, 10, 8, 0.7f},   // Draconids
    {95, 16, 20, 10, 21, 2.5f},   // Orionids
    {152, 22, 15, 11, 17, 1.2f},  // Leonids
    {112, 33, 150, 12, 14, 1.0f}, // Geminids
    {217, 76, 10, 12, 22, 0.8f},  // Ursids
};
inline void meteor_rates() {
  double loc = utc_now() + tz_min * 60.0, days = floor(loc / 86400.0);
  long z = (long) days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;  // civil date
  long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy0 = doe - (365 * yoe + yoe / 4 - yoe / 100);
  long mp = (5 * doy0 + 2) / 153;
  int dd = (int) (doy0 - (153 * mp + 2) / 5 + 1), mo = (int) (mp < 10 ? mp + 3 : mp - 9);
  static const int CUM[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
  float doy = CUM[mo - 1] + dd - 1 + (float) (loc / 86400.0 - days);  // day of the year, Jan 1 = 0
  float dark = smooth(-15, -10, -S->sun_alt) * (1 - 0.5f * S->moon_frac * smooth(0, 10, S->moon_alt));
  float best = 0;
  S->rate_sh = 0;
  for (auto &s : SHOWERS) {
    float d = doy - (CUM[s.mon - 1] + s.day - 1 + 0.25f);
    if (d > 182) d -= 365.24f;
    if (d < -182) d += 365.24f;
    float act = s.zhr * expf(-fabsf(d) / s.width);
    float alt, az;
    to_altaz(s.ra, s.dec, S->lst, alt, az);
    float r = act * std::max(0.0f, sind(alt)) * 0.2f * dark;
    if (r > best) best = r, S->rad_alt = alt, S->rad_az = az;
  }
  S->rate_sh = best;
  S->rate_sp = 9 * dark;  // sporadic meteors an hour in the view
}
inline int meteor_count = 0;
inline void spawn_meteor(bool shower) {
  Meteor *m = nullptr;
  for (auto &q : S->m)
    if (!q.on) m = &q;
  if (!m) return;
  for (int tries = 0; tries < 20; tries++) {
    int x = 8 + rnd() % (W - 16), y = 4 + rnd() % 100;
    int i = y * W + x;
    if (mask[i] || t_sin[i] < 0.2f) continue;
    float alt = asinf(t_sin[i]) * R2D, az = t_az[i], dx, dy;
    if (shower) {  // along the great circle away from the radiant
      float rx, ry, ra = S->rad_alt, rz = S->rad_az;
      float px = cosd(alt) * sind(az), py = cosd(alt) * cosd(az), pz = sind(alt);
      float qx = cosd(ra) * sind(rz), qy = cosd(ra) * cosd(rz), qz = sind(ra);
      float ex = px + 0.05f * (px - qx), ey = py + 0.05f * (py - qy), ez = pz + 0.05f * (pz - qz);
      float n = sqrtf(ex * ex + ey * ey + ez * ez);
      float a2 = asinf(ez / n) * R2D, z2 = atan2f(ex, ey) * R2D;
      if (!project(a2, z2, rx, ry)) continue;
      dx = rx - x, dy = ry - y;
    } else {
      float a = frange(0.3f, 2.85f);  // mostly downward
      dx = cosf(a) * (rnd() % 2 ? 1 : -1), dy = sinf(a) * 0.8f;
    }
    float n = sqrtf(dx * dx + dy * dy);
    if (n < 1e-3f) continue;
    float sp = frange(2.6f, 4.6f);
    int life = 8 + rnd() % 10;
    bool fire = rnd() % 25 == 0;
    meteor_count++;
    *m = {(float) x, (float) y, dx / n * sp, dy / n * sp, (int16_t) life, (int16_t) life, 1, (uint8_t) (fire ? 1 : 0),
          fire ? 1.6f : frange(0.45f, 1.0f)};
    return;
  }
}

// ---- running ------------------------------------------------------------------------------------------------
inline void refresh() {
  compute_bodies();
  compute_stars();
  place_stars();
  meteor_rates();
  build_sky();
}
inline void init() {
  if (!S) {
    S = (State *) heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    memset(S, 0, sizeof(State));
    t_sin = (float *) heap_caps_malloc(W * H * 4, MALLOC_CAP_SPIRAM);
    t_cos = (float *) heap_caps_malloc(W * H * 4, MALLOC_CAP_SPIRAM);
    t_az = (float *) heap_caps_malloc(W * H * 4, MALLOC_CAP_SPIRAM);
    mask = (uint8_t *) heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
    bg = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    make_world();
    S->plane_wait = 1200;
  }
  for (auto &m : S->m) m.on = 0;
  S->plane.on = 0;
  precess_catalogue();
  compute_bodies();
  set_view();
  refresh();
  S->recalc = 40;
}
inline void tap(int x, int y) {
  (void) x, (void) y;
  S->facing = (S->facing + 1) & 3;
  for (auto &m : S->m) m.on = 0;
  S->plane.on = 0;
  set_view();
  refresh();
}
inline void step() {
  if (--S->recalc <= 0) refresh(), S->recalc = 40;  // every two seconds
  float p = (S->rate_sp + S->rate_sh) / 72000.0f;
  if (frand() < p) spawn_meteor(frand() * (S->rate_sp + S->rate_sh) < S->rate_sh);
  for (auto &m : S->m) {
    if (!m.on) continue;
    m.x += m.vx, m.y += m.vy;
    if (--m.life <= 0) m.on = 0;
  }
  Plane &pl = S->plane;
  if (pl.on) {
    pl.x += pl.vx, pl.t++;
    if (pl.x < -60 || pl.x > W + 60) pl.on = 0, S->plane_wait = 6000 + rnd() % 12000;
  } else if (--S->plane_wait <= 0) {
    bool right = rnd() % 2;
    pl = {right ? -4.0f : W + 4.0f, frange(18, 80), (right ? 1 : -1) * frange(0.12f, 0.22f), 0, 0, 1};
  }
}

// ---- drawing ------------------------------------------------------------------------------------------------
inline void star_rgb(int bv10, float v, int &r, int &g, int &b) {
  float t = std::clamp((bv10 + 3) / 18.0f, 0.0f, 1.0f);  // blue-white to orange
  r = (int) ((170 + 85 * std::min(1.0f, t * 1.6f)) * v);
  g = (int) ((190 + 50 * (1 - fabsf(t - 0.35f) * 1.6f)) * v);
  b = (int) ((255 - 150 * t) * v);
}
inline void glow(int x, int y, int r, int g, int b, float spread) {
  add_light(x, y, r, g, b);
  int r2 = r * spread, g2 = g * spread, b2 = b * spread;
  if (spread <= 0.02f) return;
  if (!mask[std::clamp(y, 0, H - 1) * W + std::clamp(x + 1, 0, W - 1)]) add_light(x + 1, y, r2, g2, b2);
  if (!mask[std::clamp(y, 0, H - 1) * W + std::clamp(x - 1, 0, W - 1)]) add_light(x - 1, y, r2, g2, b2);
  if (!mask[std::clamp(y + 1, 0, H - 1) * W + std::clamp(x, 0, W - 1)]) add_light(x, y + 1, r2, g2, b2);
  if (!mask[std::clamp(y - 1, 0, H - 1) * W + std::clamp(x, 0, W - 1)]) add_light(x, y - 1, r2, g2, b2);
}
inline bool open_sky(int x, int y) { return x >= 0 && y >= 0 && x < W && y < H && mask[y * W + x] == 0; }
inline float limit_mag() {
  float L = std::min(4.4f, -4.5f + (2 - S->sun_alt) * 0.75f);
  return L - 0.9f * S->moon_frac * smooth(-1, 12, S->moon_alt);
}
inline void line(float x0, float y0, float x1, float y1, int r, int g, int b) {
  float dx = x1 - x0, dy = y1 - y0, n = std::max(fabsf(dx), fabsf(dy));
  if (n < 5 || n > 90) return;
  for (int k = 2; k <= n - 2; k++) {  // a gap at each star
    int x = (int) (x0 + dx * k / n), y = (int) (y0 + dy * k / n);
    if (open_sky(x, y)) add_light(x, y, r, g, b);
  }
}
inline void draw_moon(float x, float y) {
  int R = 4;
  // the bright limb faces the Sun: find which way the Sun is on screen from a point a little toward it
  float ma = S->moon_alt, mz = S->moon_az, sa = S->sun_alt, sz = S->sun_az;
  float ox = cosd(ma) * sind(mz), oy = cosd(ma) * cosd(mz), oz = sind(ma);
  float qx = cosd(sa) * sind(sz), qy = cosd(sa) * cosd(sz), qz = sind(sa);
  float ex = ox + 0.03f * (qx - ox), ey = oy + 0.03f * (qy - oy), ez = oz + 0.03f * (qz - oz), n = sqrtf(ex * ex + ey * ey + ez * ez);
  float tx, ty, ux = 1, uy = 0;
  if (project(asinf(ez / n) * R2D, atan2f(ex, ey) * R2D, tx, ty)) {
    float l = sqrtf((tx - x) * (tx - x) + (ty - y) * (ty - y));
    if (l > 1e-4f) ux = (tx - x) / l, uy = (ty - y) / l;
  }
  float ce = cosd(S->moon_elong), day = S->dayf;
  static const int8_t MARIA[][3] = {{-1, -2, 1}, {1, -1, 1}, {0, 1, 2}, {-2, 0, 1}, {2, 2, 1}};
  for (int j = -R; j <= R; j++)
    for (int i = -R; i <= R; i++) {
      float d2 = i * i + j * j;
      if (d2 > R * R + 1) continue;
      int X = (int) x + i, Y = (int) y + j;
      if (!open_sky(X, Y)) continue;
      float u = i * ux + j * uy, v = -i * uy + j * ux, edge = sqrtf(std::max(0.0f, R * R + 1 - v * v));
      bool lit = u > edge * ce;
      float shade = 1;
      for (auto &mm : MARIA)
        if ((i - mm[0]) * (i - mm[0]) + (j - mm[1]) * (j - mm[1]) <= mm[2]) shade = 0.78f;
      if (d2 > R * R - 2) shade *= 0.88f;
      if (lit) {
        uint16_t c = rgb(246 * shade, 242 * shade, 222 * shade);
        px[Y * W + X] = day > 0.5f ? mix(px[Y * W + X], c, 0.75f) : c;
      } else if (day < 0.3f)
        add_light(X, Y, 10, 12, 18);  // earthshine
    }
}
inline void draw() {
  memcpy(px, bg, W * H * 2);
  float L = limit_mag(), dark = smooth(2.0f, 3.8f, L);
  // constellation lines, faint, only once it is properly dark
  if (dark > 0.02f)
    for (int k = 0; k < NLINE; k++) {
      int a = LINES[k][0], b = LINES[k][1];
      if (!S->vis[a] || !S->vis[b]) continue;
      line(S->sx[a], S->sy[a], S->sx[b], S->sy[b], 9 * dark, 13 * dark, 27 * dark);
    }
  // stars, fainter near the horizon, twinkling more there
  for (int i = 0; i < NSTAR; i++) {
    if (!S->vis[i]) continue;
    int x = (int) S->sx[i], y = (int) S->sy[i];
    if (!open_sky(x, y)) continue;
    float alt = S->st_alt[i], airmass = 1 / (sind(std::max(alt, 0.5f)) + 0.02f);
    float m = STARS[i].mag10 / 10.0f + 0.22f * (airmass - 1);
    float v = (L - m + 0.6f) / 3.0f;
    if (v <= 0) continue;
    uint32_t hs = (uint32_t) i * 2654435761u ^ ((frame_no >> 1) * 40503u);
    hs ^= hs >> 13;
    float tw = 1 - std::min(0.6f, 0.08f * airmass) * ((hs & 255) / 255.0f);
    v = std::min(1.0f, v) * tw;
    int r, g, b;
    star_rgb(STARS[i].bv10, v, r, g, b);
    float spread = m < 0.5f ? 0.45f : (m < 1.6f ? 0.22f : (m < 2.3f ? 0.08f : 0));
    glow(x, y, r, g, b, spread);
    if (m < 0.2f)  // the brightest few: a faint wider halo
      for (int k = 0; k < 4; k++) {
        int X = x + (k & 1 ? 1 : -1), Y = y + (k & 2 ? 1 : -1);
        if (open_sky(X, Y)) add_light(X, Y, r / 6, g / 6, b / 6);
      }
  }
  // planets: steady points
  static const uint8_t PC[NPL][3] = {{220, 205, 180}, {255, 252, 236}, {255, 150, 100}, {252, 238, 210}, {240, 220, 160}};
  for (int p = 0; p < NPL; p++) {
    float x, y;
    if (S->pl_alt[p] < 0 || !project(S->pl_alt[p], S->pl_az[p], x, y)) continue;
    int X = (int) x, Y = (int) y;
    if (!open_sky(X, Y)) continue;
    float m = S->pl_mag[p], v = std::min(1.2f, (L - m + 0.6f) / 3.0f);
    if (v <= 0) continue;
    v = std::min(1.0f, v);
    glow(X, Y, PC[p][0] * v, PC[p][1] * v, PC[p][2] * v, m < -3 ? 0.5f : (m < -1 ? 0.3f : (m < 1 ? 0.12f : 0)));
  }
  // the Sun
  float x, y;
  if (S->sun_alt > -1 && project(S->sun_alt, S->sun_az, x, y)) {
    for (int j = -3; j <= 3; j++)
      for (int i = -3; i <= 3; i++)
        if (i * i + j * j <= 10 && open_sky((int) x + i, (int) y + j)) put((int) x + i, (int) y + j, rgb(255, 250, 225));
  }
  if (S->moon_alt > -1 && project(S->moon_alt, S->moon_az, x, y)) draw_moon(x, y);
  // meteors: a head and a fading trail
  for (auto &m : S->m) {
    if (!m.on) continue;
    float f = m.life / (float) m.max, a = std::min(1.0f, 0.4f + (1 - f) * 3) * m.br;  // flares up, then fades
    float sp = sqrtf(m.vx * m.vx + m.vy * m.vy), ux = m.vx / sp, uy = m.vy / sp;
    int len = 20, age = m.max - m.life;
    for (int k = 0; k < len && k < (age + 1) * sp; k++) {  // the train is only as long as the path so far
      int X = (int) (m.x - ux * k), Y = (int) (m.y - uy * k);
      if (!open_sky(X, Y)) continue;
      float t = a * (1 - k / (float) len) * (1 - k / (float) len);
      if (m.col) add_light(X, Y, 190 * t, 255 * t, 200 * t);
      else add_light(X, Y, 255 * t, 250 * t, 255 * t);
      if (k == 0 && m.br > 0.8f) add_light(X + 1, Y, 120 * t, 120 * t, 120 * t), add_light(X, Y + 1, 120 * t, 120 * t, 120 * t);
    }
  }
  // a plane: lights at night, a contrail by day
  Plane &pl = S->plane;
  if (pl.on) {
    int X = (int) pl.x, Y = (int) pl.y;
    if (S->dayf > 0.5f) {
      for (int k = 2; k < 70; k++) {
        int tx = X - (int) (k * (pl.vx > 0 ? 1 : -1));
        if (open_sky(tx, Y + (k > 30))) blend(tx, Y + (k > 30), rgb(255, 255, 255), 0.6f * (1 - k / 70.0f));
      }
      if (open_sky(X, Y)) put(X, Y, rgb(200, 205, 215));
    } else {
      if (open_sky(X, Y)) add_light(X, Y, 200, 200, 190);
      if ((pl.t / 12) % 2 == 0 && open_sky(X - 1, Y)) add_light(X - 1, Y, 220, 40, 40);
      if (pl.t % 26 < 2 && open_sky(X + 1, Y)) add_light(X + 1, Y, 255, 255, 255);
    }
  }
  // compass points along the bottom
  static const char *PT[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  for (int k = 0; k < 8; k++) {
    float d = wrap180(k * 45 - S->az0);
    if (fabsf(d) > HALF - 3) continue;
    if (!project(0, k * 45, x, y)) continue;
    int w = (int) strlen(PT[k]) * 6 - 1;
    uint16_t c = S->dayf > 0.5f ? rgb(40, 44, 50) : rgb(70, 76, 96);
    text((int) x - w / 2, H - 9, PT[k], c);
  }
}
}  // namespace nightsky
}  // namespace diorama
