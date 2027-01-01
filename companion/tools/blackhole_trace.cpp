// Light paths round a spinning black hole (the Kerr metric, in units where G M / c^2 = 1), for blackhole_pack.py.
//
//   blackhole_trace SPIN CAMERA_R CAMERA_THETA < points > hits
// Points: pairs of float64, the tangents of the angle right and up from the line to the hole. For each, 16 float64:
// three crossings of the plane z = 0 (r, phi, the light's p_r / E there, time ahead of arrival; r = 0 for none), then
// lambda = L_z / E, and where the ray ends: 1 and the direction (theta, phi) at infinity, or 0 in the hole.
//
// Rays run backwards from a camera that doesn't turn with the sky (a zero angular momentum observer, Bardeen, Press
// and Teukolsky 1972). The equations are Carter's, in Mino time, as second-order ones for u = 1 / r and mu =
// cos(theta): these have no square roots, so turning points need no care, and u stays small where r^4 would swamp the
// rounding. Fourth-order Runge-Kutta, with steps that follow the curve.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

static double a, a2;

struct State {
  double u, vu, mu, vmu, phi, t;
};
struct Ray {
  double lam, q;  // L_z / E and Carter's constant / E^2
  void slope(const State &s, State &d) const {
    const double u = s.u, u2 = u * u, mu = s.mu, k = q + (lam - a) * (lam - a), c = a2 - a * lam;
    const double p = 1 + c * u2, D = 1 - 2 * u + a2 * u2, s2 = 1 - mu * mu;   // both over r^2
    d.u = s.vu, d.mu = s.vmu;
    d.vu = 2 * c * u * p - k * (u - 3 * u2 + 2 * a2 * u2 * u);    // half the slope of U(u) = p^2 - D k u^2
    d.vmu = (a2 - q - lam * lam) * mu - 2 * a2 * mu * mu * mu;    // half the slope of M(mu)
    d.phi = a * p / D - a + lam / s2;
    d.t = (1 / u2 + a2) * p / D + a * (lam - a * s2);
  }
};
static State add(const State &s, const State &d, double h) {
  return {s.u + h * d.u, s.vu + h * d.vu, s.mu + h * d.mu, s.vmu + h * d.vmu, s.phi + h * d.phi, s.t + h * d.t};
}
static State step(const Ray &ray, const State &s, double h) {
  State k1, k2, k3, k4;
  ray.slope(s, k1);
  ray.slope(add(s, k1, h / 2), k2);
  ray.slope(add(s, k2, h / 2), k3);
  ray.slope(add(s, k3, h), k4);
  State o = s;
  const double w = h / 6;
  o.u += w * (k1.u + 2 * k2.u + 2 * k3.u + k4.u), o.vu += w * (k1.vu + 2 * k2.vu + 2 * k3.vu + k4.vu);
  o.mu += w * (k1.mu + 2 * k2.mu + 2 * k3.mu + k4.mu), o.vmu += w * (k1.vmu + 2 * k2.vmu + 2 * k3.vmu + k4.vmu);
  o.phi += w * (k1.phi + 2 * k2.phi + 2 * k3.phi + k4.phi), o.t += w * (k1.t + 2 * k2.t + 2 * k3.t + k4.t);
  return o;
}

int main(int argc, char **argv) {
  if (argc < 4) return 1;
#ifdef _WIN32
  _setmode(_fileno(stdin), _O_BINARY), _setmode(_fileno(stdout), _O_BINARY);
#endif
  a = atof(argv[1]), a2 = a * a;
  const double r0 = atof(argv[2]), th = atof(argv[3]), c = cos(th), s = sin(th);
  const double D = r0 * r0 - 2 * r0 + a2, S = r0 * r0 + a2 * c * c;
  const double A = (r0 * r0 + a2) * (r0 * r0 + a2) - a2 * D * s * s;
  const double lapse = sqrt(D * S / A), drag = 2 * a * r0 / A, ring = sqrt(A / S) * s, horizon = 1 + sqrt(1 - a2);
  std::vector<double> in;
  double buf[1024];
  for (size_t n; (n = fread(buf, 8, 1024, stdin)) > 0;) in.insert(in.end(), buf, buf + n);
  std::vector<double> out(in.size() / 2 * 16, 0.0);
  for (size_t i = 0; i < in.size() / 2; i++) {
    double *o = &out[i * 16];
    // The light arrives along -n, with n = (right, up, towards the hole) as the camera sees it.
    const double x = in[2 * i], y = in[2 * i + 1], f = 1 / sqrt(1 + x * x + y * y);
    const double pr = f, pth = y * f, pph = -x * f;   // up is towards smaller theta; right is towards larger phi
    const double L = ring * pph, E = lapse + drag * L;
    Ray ray;
    ray.lam = L / E;
    const double pt2 = S * pth * pth / (E * E);
    ray.q = pt2 + c * c * (ray.lam * ray.lam / (s * s) - a2);
    State z{1 / r0, -pr * sqrt(D * S) / E / (r0 * r0), c, -s * pth * sqrt(S) / E, 0, 0};
    o[12] = ray.lam;
    int hits = 0;
    for (int n = 0; n < 6000; n++) {
      State d;
      ray.slope(z, d);
      double h = 0.02 * (z.u + 0.02) / (fabs(z.vu) + 1e-9);
      h = fmin(h, 0.02 / (fabs(d.phi) + 1e-9)), h = fmin(h, 0.02 / (sqrt(fabs(ray.q) + ray.lam * ray.lam) + 1));
      State w = step(ray, z, -h);
      if (hits < 3 && ((z.mu > 0) != (w.mu > 0))) {
        double lo = 0, hi = h;                         // where in this step it goes through the plane
        State m = w;
        for (int k = 0; k < 24; k++) {
          const double at = 0.5 * (lo + hi);
          m = step(ray, z, -at);
          ((m.mu > 0) == (z.mu > 0) ? lo : hi) = at;
        }
        o[hits * 4] = 1 / m.u, o[hits * 4 + 1] = m.phi, o[hits * 4 + 3] = -m.t;
        o[hits * 4 + 2] = -m.vu / (1 - 2 * m.u + a2 * m.u * m.u);
        hits++;
      }
      z = w;
      if (!(z.u < 0.9995 / horizon)) break;            // (also leaves on a NaN)
      if (z.u < 2e-4 && z.vu > 0) {
        o[13] = 1, o[14] = acos(fmax(-1, fmin(1, z.mu))), o[15] = z.phi;
        break;
      }
    }
  }
  fwrite(out.data(), 8, out.size(), stdout);
  return 0;
}
