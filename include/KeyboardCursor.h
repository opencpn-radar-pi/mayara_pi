/******************************************************************************
 * mayara_pi - the keyboard cursor of a radar picture, free of wx so it can be
 * unit tested.
 *
 * GroundCursor keeps the spot the cursor was put on fixed on the ground while
 * the boat moves and turns. KeyMover turns arrow keys held down into steps in
 * pixels: one press is one small step, holding a key moves smoothly and
 * faster the longer it is held. Both follow the web GUI of mayara-server
 * (web/gui/ground-cursor.js and web/gui/keyboard.js), so the two feel alike.
 *****************************************************************************/
#ifndef MAYARA_KEYBOARD_CURSOR_H_
#define MAYARA_KEYBOARD_CURSOR_H_

#include <map>

// The lat/lon (degrees) reached from a lat/lon by going `distance_m` metres
// in the direction `bearing_deg` (true).
void GeoDestination(double lat, double lon, double bearing_deg,
                    double distance_m, double& to_lat, double& to_lon);

// True bearing (degrees, [0, 360)) and distance (metres) from one lat/lon to
// another; the inverse of GeoDestination.
void GeoBearingDistance(double from_lat, double from_lon, double to_lat,
                        double to_lon, double& bearing_deg,
                        double& distance_m);

// Own ship as the cursor needs it. Either half may be missing.
struct CursorShip {
  bool has_position = false;
  double lat = 0, lon = 0;
  bool has_heading = false;
  double heading_deg = 0;  // true
};

// A spot that stays put on the ground. It is held as well as the boat's data
// allow: as a lat/lon with a position and a heading, as a true bearing and
// distance with only a heading, and otherwise relative to the bow.
class GroundCursor {
 public:
  GroundCursor() = default;
  GroundCursor(double relative_deg, double distance_m, const CursorShip& ship);

  // Bearing relative to the bow (degrees) and distance (metres) from `ship`.
  void From(const CursorShip& ship, double& relative_deg, double& distance_m);

 private:
  void Anchor(const CursorShip& ship);

  double m_relative_deg = 0;
  double m_distance_m = 0;
  bool m_has_true = false;
  double m_true_deg = 0;
  bool m_has_position = false;
  double m_lat = 0, m_lon = 0;
};

// Which way an arrow key moves, on screen.
enum class Arrow { kUp, kDown, kLeft, kRight };

// The arrow keys held down, turned into steps in pixels. Times in
// milliseconds, from any clock that only goes forward.
class KeyMover {
 public:
  struct Step {
    Step(double x_ = 0, double y_ = 0) : x(x_), y(y_) {}
    double x, y;
  };

  // A key went down. Returns the step of that single press; a key already
  // held (the system's auto-repeat) gives no step, as holding moves by itself.
  Step Press(Arrow key, double now_ms);
  void Release(Arrow key) { m_held.erase(key); }
  void ReleaseAll() { m_held.clear(); }
  bool IsHeld(Arrow key) const { return m_held.count(key) > 0; }
  bool Moving() const { return !m_held.empty(); }

  // The movement of the held keys since the last call.
  Step Advance(double now_ms);

 private:
  std::map<Arrow, double> m_held;  // key -> time it went down
  double m_last = 0;
};

#endif  // MAYARA_KEYBOARD_CURSOR_H_
