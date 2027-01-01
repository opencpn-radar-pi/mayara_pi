/******************************************************************************
 * mayara_pi - the keyboard cursor of a radar picture (see KeyboardCursor.h).
 *****************************************************************************/
#include "KeyboardCursor.h"

#include <algorithm>
#include <cmath>

namespace {

const double kPi = 3.14159265358979323846;
const double kEarthRadiusM = 6371000.0;

double Rad(double deg) { return deg * kPi / 180.0; }
double Deg(double rad) { return rad * 180.0 / kPi; }

double Positive(double deg) {
  deg = std::fmod(deg, 360.0);
  return deg < 0 ? deg + 360.0 : deg;
}

// One press of an arrow key, in pixels
const double kPressStep = 3;
// How long a key is held before it moves by itself, so that a single press
// stays a single step
const double kHoldDelayMs = 250;
// Movement while held: pixels per second at first, what each further second
// adds, and the most it gets to
const double kHoldStartSpeed = 60;
const double kHoldAcceleration = 250;
const double kHoldMaxSpeed = 600;

KeyMover::Step Direction(Arrow key) {
  switch (key) {
    case Arrow::kUp:
      return {0, -1};
    case Arrow::kDown:
      return {0, 1};
    case Arrow::kLeft:
      return {-1, 0};
    case Arrow::kRight:
      return {1, 0};
  }
  return {};
}

}  // namespace

void GeoDestination(double lat, double lon, double bearing_deg,
                    double distance_m, double& to_lat, double& to_lon) {
  const double lat1 = Rad(lat), brg = Rad(bearing_deg);
  const double a = distance_m / kEarthRadiusM;
  const double lat2 = std::asin(std::sin(lat1) * std::cos(a) +
                                std::cos(lat1) * std::sin(a) * std::cos(brg));
  const double dlon =
      std::atan2(std::sin(brg) * std::sin(a) * std::cos(lat1),
                 std::cos(a) - std::sin(lat1) * std::sin(lat2));
  to_lat = Deg(lat2);
  to_lon = lon + Deg(dlon);
}

void GeoBearingDistance(double from_lat, double from_lon, double to_lat,
                        double to_lon, double& bearing_deg,
                        double& distance_m) {
  const double lat1 = Rad(from_lat), lat2 = Rad(to_lat);
  const double dlat = Rad(to_lat - from_lat), dlon = Rad(to_lon - from_lon);
  const double h = std::sin(dlat / 2) * std::sin(dlat / 2) +
                   std::cos(lat1) * std::cos(lat2) * std::sin(dlon / 2) *
                       std::sin(dlon / 2);
  distance_m = 2 * kEarthRadiusM * std::atan2(std::sqrt(h), std::sqrt(1 - h));
  const double y = std::sin(dlon) * std::cos(lat2);
  const double x = std::cos(lat1) * std::sin(lat2) -
                   std::sin(lat1) * std::cos(lat2) * std::cos(dlon);
  bearing_deg = Positive(Deg(std::atan2(y, x)));
}

GroundCursor::GroundCursor(double relative_deg, double distance_m,
                           const CursorShip& ship)
    : m_relative_deg(relative_deg), m_distance_m(distance_m) {
  Anchor(ship);
}

void GroundCursor::From(const CursorShip& ship, double& relative_deg,
                        double& distance_m) {
  if (ship.has_heading) {
    if (m_has_position && ship.has_position) {
      GeoBearingDistance(ship.lat, ship.lon, m_lat, m_lon, m_true_deg,
                         m_distance_m);
      m_has_true = true;
    }
    if (m_has_true) m_relative_deg = m_true_deg - ship.heading_deg;
  }
  Anchor(ship);
  relative_deg = m_relative_deg;
  distance_m = m_distance_m;
}

// Hold on to the ground as soon as the boat's data allow it
void GroundCursor::Anchor(const CursorShip& ship) {
  if (!ship.has_heading) return;
  if (!m_has_true) {
    m_true_deg = Positive(m_relative_deg + ship.heading_deg);
    m_has_true = true;
  }
  if (!ship.has_position || m_has_position) return;
  GeoDestination(ship.lat, ship.lon, m_true_deg, m_distance_m, m_lat, m_lon);
  m_has_position = true;
}

KeyMover::Step KeyMover::Press(Arrow key, double now_ms) {
  if (IsHeld(key)) return {};
  if (m_held.empty()) m_last = now_ms;
  m_held[key] = now_ms;
  const Step d = Direction(key);
  return {d.x * kPressStep, d.y * kPressStep};
}

KeyMover::Step KeyMover::Advance(double now_ms) {
  Step step;
  for (const auto& held : m_held) {
    const double start = held.second + kHoldDelayMs;
    const double from = std::max(m_last, start);
    if (now_ms <= from) continue;
    const double secs = (now_ms - start) / 1000.0;
    const double speed =
        std::min(kHoldStartSpeed + kHoldAcceleration * secs, kHoldMaxSpeed);
    const double pixels = speed * (now_ms - from) / 1000.0;
    const Step d = Direction(held.first);
    step.x += d.x * pixels;
    step.y += d.y * pixels;
  }
  m_last = now_ms;
  return step;
}
