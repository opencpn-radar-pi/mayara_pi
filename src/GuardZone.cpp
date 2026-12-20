/******************************************************************************
 * mayara_pi - where a guard zone is on screen, and how it looks.
 *****************************************************************************/
#include "GuardZone.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr double kTwoPi = 6.28318530717958647692;

Rgba C(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  Rgba c;
  c.r = r;
  c.g = g;
  c.b = b;
  c.a = a;
  return c;
}
}  // namespace

const char* const kGuardZoneIds[2] = {"guardZone1", "guardZone2"};

const GuardZoneStyle kGuardZoneStyles[2] = {
    {C(144, 238, 144, 64), C(0, 128, 0, 153)},
    {C(173, 216, 230, 64), C(0, 0, 255, 153)},
};

bool GuardZoneRing(const ControlValue& v, double bow_screen_rad,
                   double px_per_m, ZoneRing* out) {
  if (!out || !v.has_enabled || !v.enabled) return false;
  // Values come from the server unchecked; anything not finite has no shape.
  if (!std::isfinite(v.value) || !std::isfinite(v.endValue) ||
      !std::isfinite(v.startDistance) || !std::isfinite(v.endDistance) ||
      !std::isfinite(bow_screen_rad) || !std::isfinite(px_per_m))
    return false;
  if (v.endDistance <= v.startDistance) return false;
  ZoneRing z;
  z.r_in = std::max(0.0, v.startDistance) * px_per_m;
  z.r_out = v.endDistance * px_per_m;
  // A distance near the top of the double range can overflow to infinity.
  if (!(z.r_out >= 2) || !std::isfinite(z.r_out)) return false;
  // The sweep is worked out from the zone's own angles, before the screen
  // rotation is added: added first, rounding can turn a full turn into a
  // sliver. Each angle is brought within a turn first, so the work is bounded
  // however large they are and their difference cannot overflow.
  const double start = std::fmod(v.value, kTwoPi);
  double sweep = std::fmod(std::fmod(v.endValue, kTwoPi) - start, kTwoPi);
  if (sweep < 0) sweep += kTwoPi;
  // Equal angles (or a whole number of turns apart) mean all round, as in
  // the GUI.
  z.whole = sweep < 0.001 || sweep > kTwoPi - 0.001;
  z.a0 = bow_screen_rad + start;
  z.a1 = z.a0 + (z.whole ? kTwoPi : sweep);
  *out = z;
  return true;
}

void AddGuardZoneOps(const ZoneRing& z, double cx, double cy,
                     const GuardZoneStyle& style, raster::Ops* ops) {
  if (!ops) return;
  ops->push_back(
      raster::Sector(cx, cy, z.r_in, z.r_out, z.a0, z.a1, z.whole, style.fill));
  ops->push_back(raster::SectorOutline(cx, cy, z.r_in, z.r_out, z.a0, z.a1,
                                       z.whole, 1.0, style.stroke));
}
