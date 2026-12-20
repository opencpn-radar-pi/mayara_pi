/******************************************************************************
 * mayara_pi tests - the chart overlay's vertices (src/OverlayGeometry.cpp).
 *
 * These replaced a glTranslate/glRotate/glScale stack that OpenGL ES 2 does
 * not have, so the placement the stack used to do is pinned down here.
 *****************************************************************************/
#include <doctest/doctest.h>

#include <cmath>

#include "OverlayGeometry.h"

namespace {

const double kPi = 3.14159265358979323846;

double Dist(const OverlayVertex& v, double x, double y) {
  return std::hypot(v.x - x, v.y - y);
}

}  // namespace

TEST_SUITE("OverlayGeometry") {
  TEST_CASE("an unrotated disc is the square around its centre") {
    const OverlayStrip s = EchoDiscStrip(100, 50, 20, 0, 0);
    REQUIRE(s.size() == 4);
    // Strip order: top-left, top-right, bottom-left, bottom-right (y down).
    CHECK(Dist(s[0], 80, 30) < 1e-4);
    CHECK(Dist(s[1], 120, 30) < 1e-4);
    CHECK(Dist(s[2], 80, 70) < 1e-4);
    CHECK(Dist(s[3], 120, 70) < 1e-4);
    // The texture is laid on as-is: image corner to square corner.
    CHECK(s[0].u == doctest::Approx(0));
    CHECK(s[0].v == doctest::Approx(0));
    CHECK(s[3].u == doctest::Approx(1));
    CHECK(s[3].v == doctest::Approx(1));
  }

  TEST_CASE("rotation turns clockwise on screen, as glRotatef did") {
    // 90 degrees: the image's right-hand side (+x) ends up below the centre.
    const OverlayStrip s = EchoDiscStrip(0, 0, 10, 90, 0);
    REQUIRE(s.size() == 4);
    // (1,-1), the image's top-right corner, goes to (10, 10).
    CHECK(Dist(s[1], 10, 10) < 1e-4);
    // (-1,-1), its top-left, goes to (10, -10).
    CHECK(Dist(s[0], 10, -10) < 1e-4);
    // Texture coordinates travel with the corner, not with the screen.
    CHECK(s[1].u == doctest::Approx(1));
    CHECK(s[1].v == doctest::Approx(0));
  }

  TEST_CASE("an annulus keeps the shorter radar's disc clear") {
    const OverlayStrip s = EchoDiscStrip(200, 100, 50, 33, 0.4);
    REQUIRE(s.size() == 2 * 97);
    for (size_t i = 0; i < s.size(); ++i) {
      const double r = Dist(s[i], 200, 100);
      CHECK(r == doctest::Approx(i % 2 == 0 ? 20.0 : 50.0).epsilon(1e-4));
      // Texture radius matches the vertex radius, whatever the rotation.
      const double tr = std::hypot(s[i].u - 0.5, s[i].v - 0.5) * 2;
      CHECK(tr == doctest::Approx(i % 2 == 0 ? 0.4 : 1.0).epsilon(1e-4));
    }
    // Closed: the last pair repeats the first.
    CHECK(Dist(s.back(), s[1].x, s[1].y) < 1e-3);
  }

  TEST_CASE("an inner fraction of 1 or more still leaves a sliver") {
    const OverlayStrip s = EchoDiscStrip(0, 0, 100, 0, 1.5);
    REQUIRE_FALSE(s.empty());
    CHECK(Dist(s[0], 0, 0) == doctest::Approx(99.9).epsilon(1e-4));
  }

  TEST_CASE("a guard zone's fill and edges follow its ring") {
    ZoneRing z;
    z.r_in = 30;
    z.r_out = 80;
    z.a0 = -kPi / 2;  // straight up
    z.a1 = 0;         // to the right
    const ZoneShape s = GuardZoneShape(z, 10, 20);
    // A quarter turn: max(8, 1.57 * 24) = 37 segments.
    REQUIRE(s.inner_edge.size() == 38);
    REQUIRE(s.outer_edge.size() == 38);
    REQUIRE(s.fill.size() == 2 * 38);
    CHECK(Dist(s.inner_edge.front(), 10, -10) < 1e-3);
    CHECK(Dist(s.outer_edge.front(), 10, -60) < 1e-3);
    CHECK(Dist(s.inner_edge.back(), 40, 20) < 1e-3);
    CHECK(Dist(s.outer_edge.back(), 90, 20) < 1e-3);
    for (size_t i = 0; i < s.inner_edge.size(); ++i) {
      CHECK(Dist(s.fill[2 * i], s.inner_edge[i].x, s.inner_edge[i].y) < 1e-6);
      CHECK(Dist(s.fill[2 * i + 1], s.outer_edge[i].x, s.outer_edge[i].y) <
            1e-6);
    }
  }

  TEST_CASE("a narrow zone still gets eight segments") {
    ZoneRing z;
    z.r_in = 10;
    z.r_out = 20;
    z.a0 = 0;
    z.a1 = 0.05;
    CHECK(GuardZoneShape(z, 0, 0).outer_edge.size() == 9);
  }

  TEST_CASE("an all-round zone closes on itself") {
    ZoneRing z;
    z.r_in = 10;
    z.r_out = 20;
    z.a0 = 1.0;
    z.a1 = 1.0 + 2 * kPi;
    z.whole = true;
    const ZoneShape s = GuardZoneShape(z, 0, 0);
    CHECK(Dist(s.outer_edge.back(), s.outer_edge.front().x,
               s.outer_edge.front().y) < 1e-3);
  }
}
