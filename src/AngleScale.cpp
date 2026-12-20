/******************************************************************************
 * mayara_pi - an angle control's range, in degrees.
 *****************************************************************************/
#include "AngleScale.h"

#include <cmath>

namespace {
constexpr double kPi = 3.14159265358979323846;

double Clamp(double v, double lo, double hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}
}  // namespace

double DegreesFromRadians(double rad) { return rad * 180.0 / kPi; }
double RadiansFromDegrees(double deg) { return deg * kPi / 180.0; }

AngleScale AngleScale::FromRadians(bool has_min, double min_rad, bool has_max,
                                   double max_rad, bool has_step,
                                   double step_rad) {
  AngleScale s;
  if (has_min && std::isfinite(min_rad)) s.lo = DegreesFromRadians(min_rad);
  if (has_max && std::isfinite(max_rad)) s.hi = DegreesFromRadians(max_rad);
  if (!(s.hi > s.lo)) {
    s.lo = -180.0;
    s.hi = 180.0;
  }
  // Rounded to a millionth: pi from a double comes back as 180.00000000000003,
  // which would otherwise print and snap as a hair over 180.
  s.lo = std::round(s.lo * 1e6) / 1e6;
  s.hi = std::round(s.hi * 1e6) / 1e6;
  if (has_step && std::isfinite(step_rad) && step_rad > 0) {
    const double d = std::round(DegreesFromRadians(step_rad) * 1e6) / 1e6;
    if (d > 0 && d <= s.hi - s.lo) s.step = d;
  }
  return s;
}

double AngleScale::Snap(double deg) const {
  if (!std::isfinite(deg)) return Clamp(0.0, lo, hi);
  const double st = step > 0 ? step : 1.0;
  const double n = std::round((Clamp(deg, lo, hi) - lo) / st);
  // Rounding to the step can land a step past hi on a range that is not a
  // whole number of steps; clamp again, and clean the float noise off.
  const double v = Clamp(lo + n * st, lo, hi);
  return std::round(v * 1e6) / 1e6;
}

double AngleScale::Wrap(double deg) const {
  if (!std::isfinite(deg)) return Snap(0.0);
  // Already in range: keep it as it came. On -180..180 both ends are the same
  // direction, and wrapping would turn a server's +180 into -180.
  if (deg >= lo && deg <= hi) return Snap(deg);
  if (hi - lo >= 360.0 - 1e-9) {
    // Bring it into [lo, lo + 360) with one bounded step, whatever its size.
    double d = std::fmod(deg - lo, 360.0);
    if (d < 0) d += 360.0;
    deg = lo + d;
  }
  return Snap(deg);
}

double AngleScale::FromFraction(double f) const {
  if (!std::isfinite(f)) f = 0;
  return Snap(lo + Clamp(f, 0.0, 1.0) * (hi - lo));
}

double AngleScale::ToFraction(double deg) const {
  if (!(hi > lo) || !std::isfinite(deg)) return 0;
  return Clamp((deg - lo) / (hi - lo), 0.0, 1.0);
}

int AngleScale::Decimals() const {
  const double st = step > 0 ? step : 1.0;
  if (std::fabs(st - std::round(st)) < 1e-6) return 0;
  if (std::fabs(st * 10 - std::round(st * 10)) < 1e-6) return 1;
  return 2;
}
