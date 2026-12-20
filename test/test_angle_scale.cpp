/******************************************************************************
 * mayara_pi tests - angle ranges in degrees (src/AngleScale.cpp).
 *
 * The server sends angles in radians; AngleScale turns a control's schema into
 * a degree range and does the arithmetic of the vertical angle slider.
 *****************************************************************************/
#include <doctest/doctest.h>

#include <cmath>
#include <limits>

#include "AngleScale.h"

namespace {
const double kPi = 3.14159265358979323846;
}

TEST_SUITE("AngleScale") {

TEST_CASE("AngleScale: the schema's radians come out as clean degrees") {
  // The Furuno's bearing alignment: -pi..pi in 0.1 degree steps.
  const AngleScale s =
      AngleScale::FromRadians(true, -kPi, true, kPi, true, kPi / 1800.0);
  CHECK(s.lo == -180.0);
  CHECK(s.hi == 180.0);
  CHECK(s.step == doctest::Approx(0.1));
  CHECK(s.Decimals() == 1);

  const AngleScale whole =
      AngleScale::FromRadians(true, -kPi, true, kPi, true, kPi / 180.0);
  CHECK(whole.step == 1.0);
  CHECK(whole.Decimals() == 0);
}

TEST_CASE("AngleScale: missing or nonsensical schema values fall back") {
  const AngleScale none = AngleScale::FromRadians(false, 0, false, 0, false, 0);
  CHECK(none.lo == -180.0);
  CHECK(none.hi == 180.0);
  CHECK(none.step == 1.0);

  const double nan = std::numeric_limits<double>::quiet_NaN();
  const AngleScale bad =
      AngleScale::FromRadians(true, 1.0, true, -1.0, true, nan);  // hi < lo
  CHECK(bad.lo == -180.0);
  CHECK(bad.hi == 180.0);
  CHECK(bad.step == 1.0);

  const AngleScale neg =
      AngleScale::FromRadians(true, -kPi, true, kPi, true, -0.1);
  CHECK(neg.step == 1.0);
  const AngleScale huge =
      AngleScale::FromRadians(true, -kPi, true, kPi, true, 100.0);
  CHECK(huge.step == 1.0);  // a step wider than the range is ignored

  const AngleScale full =
      AngleScale::FromRadians(true, 0, true, 2 * kPi, false, 0);
  CHECK(full.lo == 0.0);
  CHECK(full.hi == 360.0);
}

TEST_CASE("AngleScale: Snap rounds to steps and stays in range") {
  AngleScale s;  // -180..180, step 1
  CHECK(s.Snap(47.4) == 47.0);
  CHECK(s.Snap(47.6) == 48.0);
  CHECK(s.Snap(-47.6) == -48.0);
  CHECK(s.Snap(500.0) == 180.0);
  CHECK(s.Snap(-500.0) == -180.0);
  CHECK(s.Snap(std::nan("")) == 0.0);

  AngleScale tenth;
  tenth.step = 0.1;
  CHECK(tenth.Snap(12.34) == doctest::Approx(12.3));
  // No float noise: 0.1 * n prints as what it is.
  CHECK(tenth.Snap(0.3) == 0.3);

  // A range that is not a whole number of steps never overshoots hi.
  AngleScale odd;
  odd.lo = 0;
  odd.hi = 10;
  odd.step = 3;
  CHECK(odd.Snap(9.9) <= 10.0);
}

TEST_CASE("AngleScale: Wrap brings any direction into a full-turn range") {
  AngleScale s;  // -180..180
  CHECK(s.Wrap(350.0) == -10.0);
  CHECK(s.Wrap(180.0) == 180.0);  // in range: an end stays the end it is
  CHECK(s.Wrap(-180.0) == -180.0);
  CHECK(s.Wrap(-190.0) == 170.0);
  CHECK(s.Wrap(720.0 + 45.0) == 45.0);
  CHECK(s.Wrap(-1e9) >= -180.0);
  CHECK(s.Wrap(1e300) >= -180.0);  // bounded, however absurd
  CHECK(s.Wrap(1e300) <= 180.0);
  CHECK(s.Wrap(std::numeric_limits<double>::infinity()) == 0.0);

  AngleScale zero_up;
  zero_up.lo = 0;
  zero_up.hi = 360;
  CHECK(zero_up.Wrap(-10.0) == 350.0);

  // Less than a full turn: no wrapping, just a clamp.
  AngleScale half;
  half.lo = -90;
  half.hi = 90;
  CHECK(half.Wrap(170.0) == 90.0);
}

TEST_CASE("AngleScale: the slider track maps both ways") {
  AngleScale s;
  CHECK(s.FromFraction(0.0) == -180.0);
  CHECK(s.FromFraction(1.0) == 180.0);
  CHECK(s.FromFraction(0.5) == 0.0);
  CHECK(s.FromFraction(-3.0) == -180.0);
  CHECK(s.FromFraction(7.0) == 180.0);
  CHECK(s.FromFraction(std::nan("")) == -180.0);
  CHECK(s.ToFraction(0.0) == 0.5);
  CHECK(s.ToFraction(90.0) == 0.75);
  CHECK(s.ToFraction(1000.0) == 1.0);
  CHECK(s.ToFraction(std::nan("")) == 0.0);
  for (double d = -180; d <= 180; d += 15)
    CHECK(s.FromFraction(s.ToFraction(d)) == d);
}

TEST_CASE("AngleScale: degrees and radians convert both ways") {
  CHECK(DegreesFromRadians(kPi) == doctest::Approx(180.0));
  CHECK(RadiansFromDegrees(90.0) == doctest::Approx(kPi / 2));
  CHECK(DegreesFromRadians(RadiansFromDegrees(47.0)) == doctest::Approx(47.0));
}

}  // TEST_SUITE("AngleScale")
