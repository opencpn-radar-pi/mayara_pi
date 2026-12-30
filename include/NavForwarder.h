/******************************************************************************
 * mayara_pi - pass OpenCPN's own-ship navigation and AIS on to the
 * mayara-server this plugin runs itself.
 *
 * mayara-server, started with --parent, takes Signal K deltas from us on its
 * stream and uses them only while it has no navigation source of its own, so a
 * boat whose GPS or AIS reaches only OpenCPN (a USB receiver, say) still gets a
 * radar picture that is placed and oriented. Free of wx and the OpenCPN API, so
 * it is unit tested; the plugin feeds it what OpenCPN reports.
 *****************************************************************************/
#ifndef MAYARA_NAV_FORWARDER_H_
#define MAYARA_NAV_FORWARDER_H_

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace mayara {

// OpenCPN's position fix, in its own units: degrees, knots. NaN where OpenCPN
// has no value. fix_time is 0 while OpenCPN has no GNSS fix: it then keeps
// reporting the last position it had, which must not be passed on as current.
struct OwnShipFix {
  double lat;
  double lon;
  double cog;  // degrees true
  double sog;  // knots
  double var;  // magnetic variation, degrees east
  double hdt;  // heading, degrees true
  int64_t fix_time;
};

// Builds the own-ship deltas. A value goes out while OpenCPN has it; once it
// has been gone kWithdrawAfterMs, one null says so and then nothing more: a
// server running its own emulator would otherwise have that boat's position
// cleared every second. The wait rides out OpenCPN's fix wobbling for a few
// seconds while a connection comes (back) up; a real loss takes OpenCPN's own
// watchdog some ten seconds to declare anyway.
class OwnShipForwarder {
 public:
  static constexpr int64_t kWithdrawAfterMs = 3000;

  // The delta to send for this fix, or "" when there is nothing to say.
  // Without with_heading the heading is left out, and withdrawn if sent before:
  // OpenCPN's heading is then the radar's own, which this plugin feeds it.
  // Nothing counts as sent until Commit(): a delta that could not be sent is
  // offered again, withdrawals included.
  std::string Delta(const OwnShipFix& fix, bool with_heading, int64_t now_ms);
  void Commit() { m_sent = m_next; }

 private:
  // By path: whether a value (not a null) was the last thing sent...
  std::map<std::string, bool> m_sent;
  std::map<std::string, bool> m_next;  // m_sent once the last Delta() is sent
  // ...and when OpenCPN last had one, sent or not.
  std::map<std::string, int64_t> m_had_ms;
};

// One AIS target as OpenCPN reports it, in its own units.
struct AisReport {
  int mmsi;
  int cls;           // OpenCPN's AIS class: 0 A, 1 B, 2 AtoN, 3 base, 6 SART...
  double lat;
  double lon;
  double cog;        // degrees true; 360 or more: not available
  double sog;        // knots; 102.3 or more: not available
  double hdg;        // degrees true; 360 or more: not available
  std::string name;  // as OpenCPN has it, '@' padding included
};

// Whether a target of OpenCPN's class `cls` is a real AIS station. The radar
// targets this plugin hands OpenCPN come back as class ARPA, and must not be
// returned to the server that tracked them as if they were vessels.
bool IsForwardedAisClass(int cls);

// Builds the AIS deltas: a target when it is new or has changed, and again
// every kResendMs so the server does not time out a vessel lying still. A
// target OpenCPN no longer lists is not mentioned again; the server times it
// out on its own.
class AisForwarder {
 public:
  static constexpr int64_t kResendMs = 30000;

  // As OwnShipForwarder::Delta(): nothing counts as sent until Commit().
  std::vector<std::string> Deltas(const std::vector<AisReport>& reports,
                                  int64_t now_ms);
  void Commit() { m_sent = m_next; }

 private:
  struct Sent {
    AisReport report;
    int64_t at_ms;
  };
  std::map<int, Sent> m_sent;
  std::map<int, Sent> m_next;
};

// Whether a mayara-server of this version ("3.21.0", "v3.21.0") takes
// navigation from us. Older ones answer each delta with an error.
bool ServerTakesParentNav(const std::string& version);

}  // namespace mayara

#endif  // MAYARA_NAV_FORWARDER_H_
