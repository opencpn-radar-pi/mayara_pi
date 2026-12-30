/******************************************************************************
 * mayara_pi tests - OpenCPN's navigation and AIS passed on to the local
 * mayara-server (src/NavForwarder.cpp).
 *****************************************************************************/
#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "NavForwarder.h"

using mayara::AisForwarder;
using mayara::AisReport;
using mayara::OwnShipFix;
using mayara::OwnShipForwarder;
using nlohmann::json;

namespace {

const double kNaN = std::numeric_limits<double>::quiet_NaN();

OwnShipFix Fix() { return {53.17, 5.41, 245.0, 5.0, 1.5, 250.0, 1798500000}; }

OwnShipFix NoFix() { return {53.17, 5.41, kNaN, kNaN, kNaN, kNaN, 0}; }

// path -> value of the delta's values; a missing path is absent.
std::map<std::string, json> Values(const std::string& delta) {
  std::map<std::string, json> out;
  const json parsed = json::parse(delta);
  for (const auto& v : parsed["updates"][0]["values"])
    out[v["path"].get<std::string>()] = v["value"];
  return out;
}

// A delta the server accepted.
std::string Sent(OwnShipForwarder& f, const OwnShipFix& fix, bool with_heading,
                 int64_t now_ms) {
  std::string d = f.Delta(fix, with_heading, now_ms);
  f.Commit();
  return d;
}

std::vector<std::string> Sent(AisForwarder& f,
                              const std::vector<AisReport>& reports,
                              int64_t now_ms) {
  auto out = f.Deltas(reports, now_ms);
  f.Commit();
  return out;
}

AisReport Ship(int mmsi, int cls = 0) {
  return {mmsi, cls, 53.18, 5.40, 90.0, 6.0, 91.0, "WADDENZEE@@@@  "};
}

}  // namespace

TEST_SUITE("NavForwarder") {

TEST_CASE("NavForwarder: a fix goes out as Signal K, in SI units") {
  OwnShipForwarder f;
  const std::string d = f.Delta(Fix(), true, 0);
  CHECK(json::parse(d)["context"] == "vessels.self");
  auto v = Values(d);
  CHECK(v["navigation.position"]["latitude"] == 53.17);
  CHECK(v["navigation.position"]["longitude"] == 5.41);
  CHECK(v["navigation.headingTrue"].get<double>() ==
        doctest::Approx(250.0 * M_PI / 180.0));
  CHECK(v["navigation.courseOverGroundTrue"].get<double>() ==
        doctest::Approx(245.0 * M_PI / 180.0));
  CHECK(v["navigation.speedOverGround"].get<double>() ==
        doctest::Approx(5.0 * 1852.0 / 3600.0));
  CHECK(v["navigation.magneticVariation"].get<double>() ==
        doctest::Approx(1.5 * M_PI / 180.0));
}

TEST_CASE("NavForwarder: without a GNSS fix the last position is not sent") {
  OwnShipForwarder f;
  CHECK(f.Delta(NoFix(), true, 0).empty());
}

TEST_CASE("NavForwarder: a lost fix is withdrawn once, then nothing") {
  const int64_t later = OwnShipForwarder::kWithdrawAfterMs;
  OwnShipForwarder f;
  Sent(f, Fix(), true, 0);
  auto v = Values(f.Delta(NoFix(), true, later));
  CHECK(v.at("navigation.position").is_null());
  CHECK(v.at("navigation.headingTrue").is_null());
  CHECK(v.at("navigation.speedOverGround").is_null());
  f.Commit();
  CHECK(f.Delta(NoFix(), true, later + 1000).empty());
}

TEST_CASE("NavForwarder: a fix that wobbles for a moment is not withdrawn") {
  OwnShipForwarder f;
  Sent(f, Fix(), true, 0);
  CHECK(Sent(f, NoFix(), true, 1000).empty());
  CHECK(Sent(f, NoFix(), true, 2000).empty());
  CHECK(Values(Sent(f, Fix(), true, 2500)).count("navigation.position") == 1);
  CHECK(f.Delta(NoFix(), true, 2500 + OwnShipForwarder::kWithdrawAfterMs - 1)
            .empty());
}

TEST_CASE("NavForwarder: a withdrawal that could not be sent is offered again") {
  const int64_t later = OwnShipForwarder::kWithdrawAfterMs;
  OwnShipForwarder f;
  Sent(f, Fix(), true, 0);
  CHECK_FALSE(f.Delta(NoFix(), true, later).empty());  // not sent: no Commit()
  auto v = Values(f.Delta(NoFix(), true, later + 1000));
  CHECK(v.at("navigation.position").is_null());
}

TEST_CASE("NavForwarder: a fix that could not be sent still counts as had") {
  OwnShipForwarder f;
  Sent(f, Fix(), true, 0);
  CHECK_FALSE(f.Delta(Fix(), true, 2000).empty());  // not sent: no Commit()
  const int64_t gone = 2000 + OwnShipForwarder::kWithdrawAfterMs;
  CHECK(Sent(f, NoFix(), true, gone - 1).empty());
  CHECK(Values(Sent(f, NoFix(), true, gone)).at("navigation.position").is_null());
}

TEST_CASE("NavForwarder: the radar's own heading is not sent back") {
  OwnShipForwarder f;
  CHECK(Values(f.Delta(Fix(), false, 0)).count("navigation.headingTrue") == 0);

  OwnShipForwarder g;
  Sent(g, Fix(), true, 0);
  CHECK(Values(g.Delta(Fix(), false, OwnShipForwarder::kWithdrawAfterMs))
            .at("navigation.headingTrue")
            .is_null());
}

TEST_CASE("NavForwarder: an AIS vessel goes out under its own context") {
  AisForwarder f;
  const auto out = f.Deltas({Ship(244123456)}, 0);
  REQUIRE(out.size() == 1);
  CHECK(json::parse(out[0])["context"] == "vessels.urn:mrn:imo:mmsi:244123456");
  auto v = Values(out[0]);
  CHECK(v["navigation.position"]["latitude"] == 53.18);
  CHECK(v[""]["name"] == "WADDENZEE");
  CHECK(v["navigation.speedOverGround"].get<double>() ==
        doctest::Approx(6.0 * 1852.0 / 3600.0));
}

TEST_CASE("NavForwarder: unavailable AIS values are left out") {
  AisReport r = Ship(244123456);
  r.cog = 360.0;
  r.sog = 102.3;
  r.hdg = 511.0;
  r.name = "@@@@@@@@";
  AisForwarder f;
  auto v = Values(f.Deltas({r}, 0).at(0));
  CHECK(v.size() == 1);
  CHECK(v.count("navigation.position") == 1);
}

TEST_CASE("NavForwarder: radar targets are not passed on as AIS") {
  AisForwarder f;
  CHECK(f.Deltas({Ship(1, 7)}, 0).empty());          // ARPA
  CHECK(f.Deltas({Ship(244123456, 6)}, 0).size() == 1);  // SART
}

TEST_CASE("NavForwarder: an unchanged vessel is resent only to keep it alive") {
  AisForwarder f;
  Sent(f, {Ship(244123456)}, 0);
  CHECK(Sent(f, {Ship(244123456)}, 1000).empty());
  CHECK(f.Deltas({Ship(244123456)}, AisForwarder::kResendMs).size() == 1);

  AisReport moved = Ship(244123456);
  moved.lat += 0.001;
  CHECK(f.Deltas({moved}, AisForwarder::kResendMs + 1000).size() == 1);
}

TEST_CASE("NavForwarder: a vessel that comes back is sent at once") {
  AisForwarder f;
  Sent(f, {Ship(244123456)}, 0);
  Sent(f, {}, 1000);
  CHECK(f.Deltas({Ship(244123456)}, 2000).size() == 1);
}

TEST_CASE("NavForwarder: AIS that could not be sent is offered again") {
  AisForwarder f;
  CHECK(f.Deltas({Ship(244123456)}, 0).size() == 1);  // not sent: no Commit()
  CHECK(f.Deltas({Ship(244123456)}, 1000).size() == 1);
}

TEST_CASE("NavForwarder: only a server that takes navigation is sent any") {
  CHECK_FALSE(mayara::ServerTakesParentNav(""));
  CHECK_FALSE(mayara::ServerTakesParentNav("3.20.0"));
  CHECK(mayara::ServerTakesParentNav("3.21.0"));
  CHECK(mayara::ServerTakesParentNav("v3.21.1"));
  CHECK(mayara::ServerTakesParentNav("4.0.0"));
}

}  // TEST_SUITE
