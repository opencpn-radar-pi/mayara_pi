/******************************************************************************
 * mayara_pi tests - a guard zone's edges (src/GuardZone.cpp).
 *****************************************************************************/
#include <doctest/doctest.h>

#include "GuardZone.h"

TEST_SUITE("GuardZone") {
  TEST_CASE("a zone that is deep enough stays as it is") {
    double s = 200, e = 500;
    KeepZoneDepth(s, e, 4000, true);
    CHECK(s == doctest::Approx(200));
    CHECK(e == doctest::Approx(500));
  }

  TEST_CASE("the inner edge stops short of the outer one") {
    double s = 480, e = 500;
    KeepZoneDepth(s, e, 4000, true);
    CHECK(s == doctest::Approx(450));
    CHECK(e == doctest::Approx(500));
  }

  TEST_CASE("the outer edge stays beyond the inner one") {
    double s = 200, e = 220;
    KeepZoneDepth(s, e, 4000, false);
    CHECK(s == doctest::Approx(200));
    CHECK(e == doctest::Approx(250));
  }

  TEST_CASE("a zone too thin from the start gets its depth") {
    double s = 0, e = 25;
    KeepZoneDepth(s, e, 4000, true);
    CHECK(s == doctest::Approx(0));
    CHECK(e == doctest::Approx(50));
  }

  TEST_CASE("neither edge goes past the furthest a zone may reach") {
    double s = 4250, e = 4300;
    KeepZoneDepth(s, e, 4000, false);
    CHECK(e == doctest::Approx(4000));
    CHECK(s == doctest::Approx(3950));
    s = 3990;
    e = 4000;
    KeepZoneDepth(s, e, 4000, true);
    CHECK(s == doctest::Approx(3950));
    CHECK(e == doctest::Approx(4000));
  }

  TEST_CASE("the inner edge is never inside the boat") {
    double s = -30, e = 300;
    KeepZoneDepth(s, e, 4000, true);
    CHECK(s == doctest::Approx(0));
  }

  TEST_CASE("without a known maximum only the depth counts") {
    double s = 9000, e = 9010;
    KeepZoneDepth(s, e, 0, false);
    CHECK(s == doctest::Approx(9000));
    CHECK(e == doctest::Approx(9050));
  }
}
