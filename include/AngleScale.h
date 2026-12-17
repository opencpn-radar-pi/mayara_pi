/******************************************************************************
 * mayara_pi - an angle control's range, in degrees.
 *
 * The server sends every angle in radians: guard zones, no-transmit sectors,
 * the bearing alignment. People think in degrees, so every angle the panel
 * shows or takes is converted here, once, with the control's own range and
 * step carried across.
 *
 * Also the arithmetic of the big vertical slider an angle field opens: a
 * fraction of the track (0 at the bottom, 1 at the top) to a snapped angle,
 * and back. wx-free, so it is unit-tested.
 *****************************************************************************/
#ifndef MAYARA_ANGLE_SCALE_H_
#define MAYARA_ANGLE_SCALE_H_

struct AngleScale {
  double lo = -180.0;  // degrees, at the bottom of the slider
  double hi = 180.0;   // degrees, at the top
  double step = 1.0;   // degrees

  // From a control's schema, which is in radians. Missing bounds mean a full
  // turn either side of zero, a missing or silly step one degree.
  static AngleScale FromRadians(bool has_min, double min_rad, bool has_max,
                                double max_rad, bool has_step, double step_rad);

  // `deg` rounded to a whole number of steps from `lo`, within lo..hi.
  double Snap(double deg) const;
  // `deg` brought into lo..hi by whole turns where it can be (a server that
  // sends 350 degrees to a -180..180 control means -10), then snapped.
  double Wrap(double deg) const;
  // The snapped angle at fraction `f` of the track, 0 = lo, 1 = hi.
  double FromFraction(double f) const;
  // Where `deg` sits on the track, 0..1.
  double ToFraction(double deg) const;
  // Decimals needed to show a value on this scale: 0 for whole degrees, 1 for
  // tenths, 2 below that.
  int Decimals() const;
};

double DegreesFromRadians(double rad);
double RadiansFromDegrees(double deg);

#endif  // MAYARA_ANGLE_SCALE_H_
