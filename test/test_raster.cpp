/******************************************************************************
 * mayara_pi tests - shapes drawn into a pixel buffer (src/Raster.cpp) and the
 * guard zone geometry shared by every view (src/GuardZone.cpp).
 *
 * These replace drawing through a wxGraphicsContext, which is checked only by
 * eye; here the angles, the holes, the dashes and the blending are pinned
 * down pixel by pixel.
 *****************************************************************************/
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "GuardZone.h"
#include "Raster.h"
#include "Rgba.h"

namespace {

constexpr double kPi = 3.14159265358979323846;

Rgba C(int r, int g, int b, int a = 255) {
  Rgba c;
  c.r = static_cast<uint8_t>(r);
  c.g = static_cast<uint8_t>(g);
  c.b = static_cast<uint8_t>(b);
  c.a = static_cast<uint8_t>(a);
  return c;
}

struct Canvas {
  int w, h, ch;
  std::vector<uint8_t> px;
  Canvas(int w_, int h_, int ch_)
      : w(w_), h(h_), ch(ch_), px(static_cast<size_t>(w_) * h_ * ch_, 0) {}
  raster::Surface S() { return raster::Surface{px.data(), w, h, ch}; }
  const uint8_t* At(int x, int y) const {
    return &px[(static_cast<size_t>(y) * w + x) * ch];
  }
  int R(int x, int y) const { return At(x, y)[0]; }
  int A(int x, int y) const { return At(x, y)[3]; }
};

}  // namespace

TEST_CASE("a filled disc covers its middle, not its outside, and blends its edge") {
  Canvas c(40, 40, 3);
  raster::Draw(c.S(), raster::Disc(20, 20, 10, C(255, 0, 0)));
  CHECK(c.R(20, 20) == 255);
  CHECK(c.R(25, 25) == 255);
  CHECK(c.R(0, 0) == 0);
  CHECK(c.R(35, 20) == 0);
  // The pixel straddling the edge on the x axis is partly covered.
  const int edge = c.R(29, 20);  // centre 29.5 vs radius edge at 30
  CHECK(edge > 64);
  CHECK(edge < 255);
}

TEST_CASE("a ring strokes its circumference and leaves the middle empty") {
  Canvas c(40, 40, 3);
  raster::Draw(c.S(), raster::Ring(20, 20, 10, 2, C(255, 0, 0)));
  CHECK(c.R(29, 20) == 255);  // on the circle: 29.5 is within 1 px of 30
  CHECK(c.R(20, 10) == 255);
  CHECK(c.R(20, 20) == 0);
  CHECK(c.R(25, 20) == 0);
  CHECK(c.R(35, 20) == 0);
}

TEST_CASE("a sector runs clockwise on screen from its start angle") {
  // 0 to pi/2 is from +x to +y, which on screen (y down) is the lower right.
  Canvas c(40, 40, 3);
  raster::Draw(c.S(), raster::Sector(20, 20, 0, 15, 0, kPi / 2, false,
                                     C(255, 0, 0)));
  CHECK(c.R(26, 26) == 255);  // lower right
  CHECK(c.R(26, 13) == 0);    // upper right
  CHECK(c.R(13, 26) == 0);    // lower left
  CHECK(c.R(13, 13) == 0);    // upper left, the opposite wedge
}

TEST_CASE("a sector wider than half a turn covers all but the rest") {
  Canvas c(40, 40, 3);
  raster::Draw(c.S(), raster::Sector(20, 20, 0, 15, 0, 1.5 * kPi, false,
                                     C(255, 0, 0)));
  CHECK(c.R(26, 26) == 255);
  CHECK(c.R(13, 26) == 255);
  CHECK(c.R(13, 13) == 255);
  CHECK(c.R(26, 13) == 0);  // only the upper right is left out
}

TEST_CASE("a sector may cross the zero angle") {
  // From -pi/4 (up-right) clockwise to +pi/4 (down-right): the right wedge.
  Canvas c(40, 40, 3);
  raster::Draw(c.S(), raster::Sector(20, 20, 0, 15, -kPi / 4, kPi / 4, false,
                                     C(255, 0, 0)));
  CHECK(c.R(30, 20) == 255);
  CHECK(c.R(10, 20) == 0);
  CHECK(c.R(20, 30) == 0);
  CHECK(c.R(20, 10) == 0);
}

TEST_CASE("a whole ring sector has a hole the size of its inner radius") {
  Canvas c(40, 40, 3);
  raster::Draw(c.S(), raster::Sector(20, 20, 5, 15, 0, 0, true, C(255, 0, 0)));
  CHECK(c.R(20, 20) == 0);    // the hole
  CHECK(c.R(30, 20) == 255);  // the ring, right
  CHECK(c.R(9, 20) == 255);   // the ring, left
  CHECK(c.R(20, 9) == 255);   // the ring, top
  CHECK(c.R(38, 20) == 0);    // outside
}

TEST_CASE("a sector outline strokes the edges, not the inside") {
  Canvas c(60, 60, 3);
  raster::Draw(c.S(), raster::SectorOutline(30, 30, 10, 25, 0, kPi / 2, false,
                                            1, C(255, 0, 0)));
  CHECK(c.R(42, 40) == 0);   // inside the sector, clear of all four edges
  CHECK(c.R(47, 30) > 100);  // on the straight edge along +x
  CHECK(c.R(30, 47) > 100);  // on the straight edge along +y
  CHECK(c.R(30, 30) == 0);   // the centre, inside the hole
}

TEST_CASE("a solid line covers its length, a dashed one leaves gaps") {
  Canvas solid(40, 5, 3), dashed(40, 5, 3);
  raster::Draw(solid.S(), raster::Line(0, 2.5, 40, 2.5, 2, C(255, 0, 0)));
  raster::Draw(dashed.S(),
               raster::Line(0, 2.5, 40, 2.5, 2, C(255, 0, 0), 4, 4));
  for (int x = 1; x < 39; ++x) CHECK(solid.R(x, 2) == 255);
  CHECK(solid.R(20, 0) == 0);  // only two pixels thick
  // Dash 0..4, gap 4..8, dash 8..12 ...
  CHECK(dashed.R(1, 2) == 255);
  CHECK(dashed.R(2, 2) == 255);
  CHECK(dashed.R(5, 2) == 0);
  CHECK(dashed.R(6, 2) == 0);
  CHECK(dashed.R(9, 2) == 255);
  CHECK(dashed.R(13, 2) == 0);
}

TEST_CASE("a box fills its corners' rectangle, its outline only the edges") {
  Canvas fill(30, 30, 3), outline(30, 30, 3);
  raster::Draw(fill.S(), raster::Box(5, 5, 25, 15, C(255, 0, 0)));
  raster::Draw(outline.S(), raster::BoxOutline(5, 5, 25, 15, 1, C(255, 0, 0)));
  CHECK(fill.R(15, 10) == 255);
  CHECK(fill.R(15, 20) == 0);
  CHECK(fill.R(2, 10) == 0);
  CHECK(outline.R(15, 10) == 0);
  CHECK(outline.R(15, 5) > 100);   // top edge
  CHECK(outline.R(25, 10) > 100);  // right edge
}

TEST_CASE("translucent colour mixes with the opaque picture underneath") {
  Canvas c(10, 10, 3);
  for (size_t i = 0; i < c.px.size(); i += 3) c.px[i + 2] = 200;  // blue
  raster::Draw(c.S(), raster::Box(0, 0, 10, 10, C(255, 0, 0, 128)));
  const uint8_t* p = c.At(5, 5);
  CHECK(p[0] == doctest::Approx(128).epsilon(0.02));
  CHECK(p[1] == 0);
  CHECK(p[2] == doctest::Approx(100).epsilon(0.02));
}

TEST_CASE("on a transparent buffer a shape keeps its colour and its alpha") {
  Canvas c(10, 10, 4);
  raster::Draw(c.S(), raster::Box(0, 0, 10, 10, C(0, 128, 0, 153)));
  const uint8_t* p = c.At(5, 5);
  CHECK(p[0] == 0);
  CHECK(p[1] == 128);  // not darkened by the empty pixel underneath
  CHECK(p[3] == 153);
  // A second layer over the first: alpha accumulates, colour moves towards
  // the new one.
  raster::Draw(c.S(), raster::Box(0, 0, 10, 10, C(255, 0, 0, 153)));
  CHECK(c.A(5, 5) > 153);
  CHECK(c.R(5, 5) > 128);
}

TEST_CASE("shapes past the edge of the buffer are clipped, not written") {
  Canvas c(10, 10, 4);
  raster::Draw(c.S(), raster::Disc(-50, -50, 20, C(255, 0, 0)));
  raster::Draw(c.S(), raster::Disc(5, 5, 1000, C(255, 0, 0)));
  raster::Draw(c.S(), raster::Line(-100, 5, 100, 5, 3, C(255, 0, 0)));
  const double nan = std::numeric_limits<double>::quiet_NaN();
  raster::Draw(c.S(), raster::Disc(nan, 5, 3, C(0, 255, 0)));
  CHECK(c.R(5, 5) == 255);
  CHECK(c.At(5, 5)[1] == 0);  // the NaN disc drew nothing
}

TEST_CASE("ops compare equal only when they would draw the same") {
  const raster::Op a = raster::Disc(1, 2, 3, C(1, 2, 3, 4));
  CHECK(a == raster::Disc(1, 2, 3, C(1, 2, 3, 4)));
  CHECK(a != raster::Disc(1, 2, 3, C(1, 2, 3, 5)));
  CHECK(a != raster::Ring(1, 2, 3, 1, C(1, 2, 3, 4)));
}

TEST_CASE("a guard zone is drawn only when it is on and has depth") {
  ControlValue v;
  v.has_enabled = true;
  v.enabled = true;
  v.value = 0;
  v.endValue = 1;
  v.startDistance = 100;
  v.endDistance = 500;
  ZoneRing z;
  CHECK(GuardZoneRing(v, 0, 0.1, &z));
  CHECK(z.r_in == doctest::Approx(10));
  CHECK(z.r_out == doctest::Approx(50));

  ControlValue off = v;
  off.enabled = false;
  CHECK_FALSE(GuardZoneRing(off, 0, 0.1, &z));
  ControlValue flat = v;
  flat.endDistance = flat.startDistance;
  CHECK_FALSE(GuardZoneRing(flat, 0, 0.1, &z));
  CHECK_FALSE(GuardZoneRing(v, 0, 0.001, &z));  // 0.5 px: too small to see
}

TEST_CASE("a guard zone at the ends of the double range is drawn or skipped") {
  ControlValue v;
  v.has_enabled = v.enabled = true;
  v.startDistance = 100;
  v.endDistance = 500;
  // Angles whose difference alone would overflow to infinity.
  v.value = -1e308;
  v.endValue = 1e308;
  ZoneRing z;
  REQUIRE(GuardZoneRing(v, 0, 0.1, &z));
  CHECK(std::isfinite(z.a0));
  CHECK(std::isfinite(z.a1));
  CHECK(z.a1 >= z.a0);
  CHECK(z.a1 - z.a0 <= 2 * kPi + 1e-9);
  // A distance whose radius overflows has no shape.
  v.value = 0;
  v.endValue = 1;
  v.endDistance = 1e308;
  CHECK_FALSE(GuardZoneRing(v, 0, 1e10, &z));
}

TEST_CASE("a guard zone's angles turn with the bow and always run forward") {
  ControlValue v;
  v.has_enabled = v.enabled = true;
  v.startDistance = 0;
  v.endDistance = 1000;
  // From 30 degrees to port round to 30 degrees to starboard, across the bow.
  v.value = -kPi / 6;
  v.endValue = kPi / 6;
  ZoneRing z;
  const double bow = -kPi / 2;  // bow straight up on screen
  REQUIRE(GuardZoneRing(v, bow, 0.1, &z));
  CHECK_FALSE(z.whole);
  CHECK(z.a0 == doctest::Approx(bow - kPi / 6));
  CHECK(z.a1 == doctest::Approx(bow + kPi / 6));

  // From starboard round the stern to port: the end is "before" the start.
  v.value = kPi / 6;
  v.endValue = -kPi / 6;
  REQUIRE(GuardZoneRing(v, bow, 0.1, &z));
  CHECK(z.a1 > z.a0);
  CHECK(z.a1 - z.a0 == doctest::Approx(2 * kPi - kPi / 3));

  // Equal angles mean all round.
  v.endValue = v.value;
  REQUIRE(GuardZoneRing(v, bow, 0.1, &z));
  CHECK(z.whole);
  CHECK(z.a1 - z.a0 == doctest::Approx(2 * kPi));
}

TEST_CASE("a guard zone drawn ahead of the bow tints that sector only") {
  ControlValue v;
  v.has_enabled = v.enabled = true;
  v.startDistance = 0;
  v.endDistance = 150;
  v.value = -kPi / 6;
  v.endValue = kPi / 6;
  ZoneRing z;
  REQUIRE(GuardZoneRing(v, -kPi / 2, 0.1, &z));
  raster::Ops ops;
  AddGuardZoneOps(z, 20, 20, kGuardZoneStyles[0], &ops);
  CHECK(ops.size() == 2);
  Canvas c(40, 40, 3);
  raster::Draw(c.S(), ops);
  CHECK(c.At(20, 12)[1] > 0);   // ahead: tinted green
  CHECK(c.At(20, 28)[1] == 0);  // astern: untouched
  CHECK(c.At(28, 20)[1] == 0);  // abeam: untouched
}

TEST_CASE("a guard zone with absurd angles is still placed in bounded time") {
  ControlValue v;
  v.has_enabled = v.enabled = true;
  v.startDistance = 100;
  v.endDistance = 500;
  v.value = 0;
  v.endValue = 1e20;  // finite, but a1 - 2*pi == a1 at this size
  ZoneRing z;
  REQUIRE(GuardZoneRing(v, 0, 0.1, &z));
  CHECK(z.a1 > z.a0);
  CHECK(z.a1 - z.a0 <= 2 * kPi + 1e-9);
  CHECK(std::fabs(z.a0) < 2 * kPi);
}

TEST_CASE("a guard zone that is not finite is not drawn") {
  ControlValue v;
  v.has_enabled = v.enabled = true;
  v.startDistance = 100;
  v.endDistance = 500;
  v.endValue = 1;
  ZoneRing z;
  const double inf = std::numeric_limits<double>::infinity();
  const double nan = std::numeric_limits<double>::quiet_NaN();
  ControlValue a = v;
  a.endValue = nan;
  CHECK_FALSE(GuardZoneRing(a, 0, 0.1, &z));
  ControlValue b = v;
  b.endDistance = inf;
  CHECK_FALSE(GuardZoneRing(b, 0, 0.1, &z));
  CHECK_FALSE(GuardZoneRing(v, inf, 0.1, &z));
}

TEST_CASE("a full-turn guard zone stays whole at every heading") {
  ControlValue v;
  v.has_enabled = v.enabled = true;
  v.startDistance = 100;
  v.endDistance = 500;
  v.value = 0;
  v.endValue = 2 * kPi;  // entered as 0..360 degrees
  for (int tenth = 0; tenth < 3600; ++tenth) {
    const double heading = tenth / 10.0;
    const double bow = heading * kPi / 180.0 - kPi / 2;
    ZoneRing z;
    REQUIRE(GuardZoneRing(v, bow, 0.1, &z));
    CHECK(z.whole);
    CHECK(z.a1 - z.a0 == doctest::Approx(2 * kPi));
  }
}

TEST_CASE("a zone far larger than the picture covers it without overflow") {
  ControlValue v;
  v.has_enabled = v.enabled = true;
  v.startDistance = 0;
  v.endDistance = 1e9;  // 3e9 px at 3 px/m: past what an int can hold
  v.value = v.endValue = 0;
  ZoneRing z;
  REQUIRE(GuardZoneRing(v, 0, 3, &z));
  raster::Ops ops;
  AddGuardZoneOps(z, 20, 20, kGuardZoneStyles[0], &ops);
  Canvas c(40, 40, 3);
  raster::Draw(c.S(), ops);
  CHECK(c.At(0, 0)[1] > 0);
  CHECK(c.At(39, 39)[1] > 0);
}
