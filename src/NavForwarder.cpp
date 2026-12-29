/******************************************************************************
 * mayara_pi - pass OpenCPN's own-ship navigation and AIS on to the local
 * mayara-server. See NavForwarder.h.
 *****************************************************************************/
#include "NavForwarder.h"

#include <cmath>
#include <cstdio>
#include <tuple>

#include <nlohmann/json.hpp>

using nlohmann::json;

namespace mayara {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMsPerKnot = 1852.0 / 3600.0;
// AIS "not available" values, as OpenCPN passes them through.
constexpr double kAisNoCourse = 360.0;
constexpr double kAisNoSpeed = 102.3;

double Rad(double deg) { return deg * kPi / 180.0; }

bool IsAngle(double deg) { return !std::isnan(deg) && deg >= 0.0 && deg < 360.0; }

json Update(json values) {
  return json{{"updates", json::array({json{{"values", std::move(values)}}})}};
}

// AIS pads names with '@' and spaces to their fixed length.
std::string TrimName(const std::string& name) {
  const size_t end = name.find_last_not_of("@ ");
  return end == std::string::npos ? std::string() : name.substr(0, end + 1);
}

std::string AisContext(int mmsi) {
  char buf[48];
  std::snprintf(buf, sizeof(buf), "vessels.urn:mrn:imo:mmsi:%09d", mmsi);
  return buf;
}

bool SameReport(const AisReport& a, const AisReport& b) {
  return std::tie(a.lat, a.lon, a.cog, a.sog, a.hdg, a.name) ==
         std::tie(b.lat, b.lon, b.cog, b.sog, b.hdg, b.name);
}

}  // namespace

std::string OwnShipForwarder::Delta(const OwnShipFix& fix, bool with_heading,
                                    int64_t now_ms) {
  json values = json::array();
  m_next = m_sent;
  // A value while there is one, a single null once it has been gone a while,
  // then quiet.
  auto put = [&](const char* path, bool have, json value) {
    bool& sent_value = m_next[path];
    if (have) {
      values.push_back({{"path", path}, {"value", std::move(value)}});
      sent_value = true;
      m_had_ms[path] = now_ms;
    } else if (sent_value && now_ms - m_had_ms[path] >= kWithdrawAfterMs) {
      values.push_back({{"path", path}, {"value", nullptr}});
      sent_value = false;
    }
  };
  const bool have_pos = fix.fix_time != 0 && !std::isnan(fix.lat) &&
                        !std::isnan(fix.lon) &&
                        (fix.lat != 0.0 || fix.lon != 0.0);
  put("navigation.position", have_pos,
      {{"latitude", fix.lat}, {"longitude", fix.lon}});
  put("navigation.courseOverGroundTrue", have_pos && IsAngle(fix.cog),
      Rad(fix.cog));
  put("navigation.speedOverGround", have_pos && !std::isnan(fix.sog),
      fix.sog * kMsPerKnot);
  put("navigation.magneticVariation", !std::isnan(fix.var), Rad(fix.var));
  put("navigation.headingTrue", with_heading && IsAngle(fix.hdt),
      Rad(fix.hdt));
  if (values.empty()) return std::string();
  json delta = Update(std::move(values));
  delta["context"] = "vessels.self";
  return delta.dump();
}

bool IsForwardedAisClass(int cls) {
  // OpenCPN's ais_transponder_class: class A, class B, AtoN, base station,
  // and (6) SART. Left out: GpsGate buddies, DSC, ARPA (radar targets, ours
  // among them), APRS, meteo and buoys.
  return cls == 0 || cls == 1 || cls == 2 || cls == 3 || cls == 6;
}

std::vector<std::string> AisForwarder::Deltas(
    const std::vector<AisReport>& reports, int64_t now_ms) {
  std::vector<std::string> out;
  std::map<int, Sent> listed;
  for (const AisReport& r : reports) {
    if (!IsForwardedAisClass(r.cls) || r.mmsi <= 0 || std::isnan(r.lat) ||
        std::isnan(r.lon))
      continue;
    auto it = m_sent.find(r.mmsi);
    const bool due = it == m_sent.end() || !SameReport(it->second.report, r) ||
                     now_ms - it->second.at_ms >= kResendMs;
    if (!due) {
      listed[r.mmsi] = it->second;
      continue;
    }
    json values = json::array();
    values.push_back({{"path", "navigation.position"},
                      {"value", {{"latitude", r.lat}, {"longitude", r.lon}}}});
    if (r.cog >= 0.0 && r.cog < kAisNoCourse)
      values.push_back(
          {{"path", "navigation.courseOverGroundTrue"}, {"value", Rad(r.cog)}});
    if (r.sog >= 0.0 && r.sog < kAisNoSpeed)
      values.push_back({{"path", "navigation.speedOverGround"},
                        {"value", r.sog * kMsPerKnot}});
    if (r.hdg >= 0.0 && r.hdg < kAisNoCourse)
      values.push_back(
          {{"path", "navigation.headingTrue"}, {"value", Rad(r.hdg)}});
    const std::string name = TrimName(r.name);
    if (!name.empty())
      values.push_back({{"path", ""}, {"value", {{"name", name}}}});
    json delta = Update(std::move(values));
    delta["context"] = AisContext(r.mmsi);
    out.push_back(delta.dump());
    listed[r.mmsi] = Sent{r, now_ms};
  }
  m_next = std::move(listed);
  return out;
}

bool ServerTakesParentNav(const std::string& version) {
  int major = 0, minor = 0;
  const char* s = version.c_str();
  if (*s == 'v') ++s;
  if (std::sscanf(s, "%d.%d", &major, &minor) != 2) return false;
  // The first release with navigation from a --parent client.
  return major > 3 || (major == 3 && minor >= 21);
}

}  // namespace mayara
