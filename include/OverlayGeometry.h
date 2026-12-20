/******************************************************************************
 * mayara_pi - the shapes of the chart overlay, as vertices in canvas pixels.
 *
 * OpenGL ES 2 (OpenCPN on Android) has no matrix stack and no glBegin, so
 * nothing here leans on either: every vertex is worked out on the CPU, already
 * placed, rotated and scaled, ready for one draw call of a triangle or line
 * strip. Desktop OpenGL draws the same arrays, so what runs on a tablet is
 * what was looked at on a laptop.
 *
 * Free of wx and of GL, so the arithmetic is unit tested.
 *****************************************************************************/
#ifndef MAYARA_OVERLAY_GEOMETRY_H_
#define MAYARA_OVERLAY_GEOMETRY_H_

#include <vector>

#include "GuardZone.h"

// A vertex in canvas pixels (y down) with its texture coordinate; u and v are
// unused for untextured shapes.
struct OverlayVertex {
  float x, y, u, v;
};
using OverlayStrip = std::vector<OverlayVertex>;

// The echo disc of one radar as a triangle strip, textured with the square
// disc image (u, v in 0..1). Centred on (cx, cy) with radius `radius_px`,
// turned `rot_deg` clockwise on screen (heading plus chart rotation).
// inner_frac > 0 leaves a hole of that fraction of the radius, where a
// shorter-range radar is drawn instead; 0 draws the whole square.
OverlayStrip EchoDiscStrip(double cx, double cy, double radius_px,
                           double rot_deg, double inner_frac);

// A guard zone around (cx, cy): its fill as a triangle strip, and its inner
// and outer edges as line strips.
struct ZoneShape {
  OverlayStrip fill;
  OverlayStrip inner_edge;
  OverlayStrip outer_edge;
};
ZoneShape GuardZoneShape(const ZoneRing& z, double cx, double cy);

#endif  // MAYARA_OVERLAY_GEOMETRY_H_
