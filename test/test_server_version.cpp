/******************************************************************************
 * mayara_pi tests - mayara-server versions (src/ServerVersion.cpp).
 *****************************************************************************/
#include <doctest/doctest.h>

#include "ServerVersion.h"

TEST_CASE("VersionAtLeast compares release tags") {
  CHECK(VersionAtLeast("v3.22.0", 3, 22));
  CHECK(VersionAtLeast("3.22.0", 3, 22));
  CHECK(VersionAtLeast("v3.22.1", 3, 22));
  CHECK(VersionAtLeast("v3.23.0", 3, 22));
  CHECK(VersionAtLeast("v4.0.0", 3, 22));
  CHECK(VersionAtLeast("v3.22", 3, 22));
  CHECK_FALSE(VersionAtLeast("v3.21.1", 3, 22));
  CHECK_FALSE(VersionAtLeast("v3.9.0", 3, 22));
  CHECK_FALSE(VersionAtLeast("v2.99.99", 3, 22));
}

TEST_CASE("VersionAtLeast counts a pre-release as its release") {
  CHECK(VersionAtLeast("v3.22.0-beta.1", 3, 22));
  CHECK_FALSE(VersionAtLeast("v3.21.9-beta.1", 3, 22));
}

TEST_CASE("VersionAtLeast refuses what is not a version") {
  CHECK_FALSE(VersionAtLeast("", 3, 22));
  CHECK_FALSE(VersionAtLeast("v", 3, 22));
  CHECK_FALSE(VersionAtLeast("latest", 3, 22));
}
