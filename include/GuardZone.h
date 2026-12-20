/******************************************************************************
 * mayara_pi - where a guard zone is on screen, and how it looks.
 *
 * The same zone is drawn in the radar window and on the chart (OpenGL and
 * plain), and each used to work out its shape for itself. One definition keeps
 * them in step: a zone that sits at a different place or colour in two views
 * reads as two different things.
 *****************************************************************************/
#ifndef MAYARA_GUARD_ZONE_H_
#define MAYARA_GUARD_ZONE_H_

#include "RadarControls.h"
#include "Raster.h"
#include "Rgba.h"

// The control ids of the two zones, in zone order.
extern const char* const kGuardZoneIds[2];

// Styling from the mayara web GUI (web/gui/ppi.js #drawGuardZone): a hairline
// over a barely-there fill, green for zone 1 and blue for zone 2.
struct GuardZoneStyle {
  Rgba fill;    // GUI: rgba(..., 0.25)
  Rgba stroke;  // GUI: rgba(..., 0.6)
};
extern const GuardZoneStyle kGuardZoneStyles[2];

// A zone in screen terms: radii in pixels, screen angles in radians (from +x
// towards +y). Unless `whole`, the zone runs clockwise from a0 to a1, and
// a1 > a0.
struct ZoneRing {
  double r_in = 0, r_out = 0;
  double a0 = 0, a1 = 0;
  bool whole = false;
};

// The ring of zone `v`, or false when there is nothing to draw (off, empty, or
// under two pixels). `bow_screen_rad` is the screen angle the bow points at,
// `px_per_m` the scale. Zone angles are bow-relative radians; equal start and
// end angles mean all round, as in the GUI.
bool GuardZoneRing(const ControlValue& v, double bow_screen_rad,
                   double px_per_m, ZoneRing* out);

// The fill and outline of a zone, centred on (cx, cy), appended to `ops`.
void AddGuardZoneOps(const ZoneRing& z, double cx, double cy,
                     const GuardZoneStyle& style, raster::Ops* ops);

#endif  // MAYARA_GUARD_ZONE_H_
