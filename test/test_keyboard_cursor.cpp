/******************************************************************************
 * mayara_pi tests - the keyboard cursor (src/KeyboardCursor.cpp).
 *****************************************************************************/
#include <doctest/doctest.h>

#include <cmath>

#include "KeyboardCursor.h"

namespace {

CursorShip Ship(double lat, double lon, double heading) {
  CursorShip s;
  s.has_position = true;
  s.lat = lat;
  s.lon = lon;
  s.has_heading = true;
  s.heading_deg = heading;
  return s;
}

}  // namespace

TEST_SUITE("KeyboardCursor") {
  TEST_CASE("going somewhere and looking back agree") {
    double lat = 0, lon = 0;
    GeoDestination(52.0, 4.0, 60.0, 1852.0, lat, lon);
    double brg = 0, dist = 0;
    GeoBearingDistance(52.0, 4.0, lat, lon, brg, dist);
    CHECK(brg == doctest::Approx(60.0).epsilon(1e-6));
    CHECK(dist == doctest::Approx(1852.0).epsilon(1e-6));
  }

  TEST_CASE("the cursor stays on its echo when the boat turns") {
    GroundCursor c(30.0, 1000.0, Ship(52.0, 4.0, 0.0));
    double rel = 0, dist = 0;
    c.From(Ship(52.0, 4.0, 20.0), rel, dist);
    CHECK(rel == doctest::Approx(10.0).epsilon(1e-6));
    CHECK(dist == doctest::Approx(1000.0).epsilon(1e-6));
  }

  TEST_CASE("the cursor stays on the ground when the boat moves") {
    // Put it 1000 m dead ahead, then sail 400 m straight at it
    GroundCursor c(0.0, 1000.0, Ship(52.0, 4.0, 0.0));
    double lat = 0, lon = 0;
    GeoDestination(52.0, 4.0, 0.0, 400.0, lat, lon);
    double rel = 0, dist = 0;
    c.From(Ship(lat, lon, 0.0), rel, dist);
    CHECK(std::fabs(rel) < 1e-3);
    CHECK(dist == doctest::Approx(600.0).epsilon(1e-4));
  }

  TEST_CASE("without a heading it is held relative to the bow") {
    CursorShip none;
    GroundCursor c(45.0, 500.0, none);
    double rel = 0, dist = 0;
    c.From(none, rel, dist);
    CHECK(rel == doctest::Approx(45.0));
    CHECK(dist == doctest::Approx(500.0));
  }

  TEST_CASE("it holds on to the ground once a heading arrives") {
    CursorShip none;
    GroundCursor c(45.0, 500.0, none);
    double rel = 0, dist = 0;
    c.From(Ship(52.0, 4.0, 10.0), rel, dist);  // anchors at 55 T
    c.From(Ship(52.0, 4.0, 25.0), rel, dist);
    CHECK(rel == doctest::Approx(30.0).epsilon(1e-6));
  }

  TEST_CASE("with only a heading it keeps its true bearing") {
    CursorShip s;
    s.has_heading = true;
    s.heading_deg = 0;
    GroundCursor c(90.0, 300.0, s);
    s.heading_deg = 90;
    double rel = 0, dist = 0;
    c.From(s, rel, dist);
    CHECK(std::fabs(rel) < 1e-9);
    CHECK(dist == doctest::Approx(300.0));
  }

  TEST_CASE("one press is one small step") {
    KeyMover m;
    const KeyMover::Step s = m.Press(Arrow::kRight, 1000);
    CHECK(s.x == doctest::Approx(3));
    CHECK(s.y == doctest::Approx(0));
    // Before the hold delay nothing more happens
    const KeyMover::Step a = m.Advance(1200);
    CHECK(a.x == doctest::Approx(0));
    m.Release(Arrow::kRight);
    CHECK_FALSE(m.Moving());
  }

  TEST_CASE("the system's repeat of a held key adds no steps") {
    KeyMover m;
    m.Press(Arrow::kUp, 0);
    const KeyMover::Step again = m.Press(Arrow::kUp, 30);
    CHECK(again.y == doctest::Approx(0));
    CHECK(m.IsHeld(Arrow::kUp));
  }

  TEST_CASE("holding a key moves faster the longer it is held") {
    KeyMover m;
    m.Press(Arrow::kDown, 0);
    m.Advance(250);
    const double first = m.Advance(350).y;   // 0.1 s just after the delay
    m.Advance(1250);
    const double later = m.Advance(1350).y;  // 0.1 s a second later
    CHECK(first > 0);
    CHECK(later > first);
    // Never faster than the top speed: 600 px/s is 60 px in 0.1 s
    m.Advance(10000);
    CHECK(m.Advance(10100).y == doctest::Approx(60.0));
  }

  TEST_CASE("two keys move diagonally") {
    KeyMover m;
    m.Press(Arrow::kLeft, 0);
    m.Press(Arrow::kUp, 0);
    const KeyMover::Step s = m.Advance(1000);
    CHECK(s.x < 0);
    CHECK(s.y < 0);
    CHECK(s.x == doctest::Approx(s.y));
  }
}
