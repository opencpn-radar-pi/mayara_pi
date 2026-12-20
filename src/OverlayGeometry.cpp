/******************************************************************************
 * mayara_pi - the shapes of the chart overlay, as vertices in canvas pixels.
 *****************************************************************************/
#include "OverlayGeometry.h"

#include <algorithm>
#include <cmath>

namespace {

const double kPi = 3.14159265358979323846;

// Place a point of the unit square (-1..1) on screen: scale by r, turn by the
// angle whose cosine and sine are given, move to the centre. The same
// translate-rotate-scale the old glTranslate/glRotate/glScale stack applied.
OverlayVertex Place(double x, double y, double cx, double cy, double r,
                    double c, double s) {
  OverlayVertex v;
  v.x = static_cast<float>(cx + r * (x * c - y * s));
  v.y = static_cast<float>(cy + r * (x * s + y * c));
  v.u = static_cast<float>(0.5 + 0.5 * x);
  v.v = static_cast<float>(0.5 + 0.5 * y);
  return v;
}

OverlayVertex At(double x, double y) {
  OverlayVertex v;
  v.x = static_cast<float>(x);
  v.y = static_cast<float>(y);
  v.u = 0.0f;
  v.v = 0.0f;
  return v;
}

}  // namespace

OverlayStrip EchoDiscStrip(double cx, double cy, double radius_px,
                           double rot_deg, double inner_frac) {
  const double rot = rot_deg * kPi / 180.0;
  const double c = std::cos(rot), s = std::sin(rot);
  OverlayStrip out;
  if (inner_frac <= 0.0) {
    // The whole square; the disc image is transparent outside its circle.
    out.reserve(4);
    out.push_back(Place(-1, -1, cx, cy, radius_px, c, s));
    out.push_back(Place(1, -1, cx, cy, radius_px, c, s));
    out.push_back(Place(-1, 1, cx, cy, radius_px, c, s));
    out.push_back(Place(1, 1, cx, cy, radius_px, c, s));
    return out;
  }
  // An annulus from inner_frac out to the rim, inner and outer point in turn.
  const int kSeg = 96;
  const double ri = std::min(0.999, inner_frac);
  out.reserve(2 * (kSeg + 1));
  for (int i = 0; i <= kSeg; ++i) {
    const double a = 2.0 * kPi * i / kSeg;
    const double ca = std::cos(a), sa = std::sin(a);
    out.push_back(Place(ri * ca, ri * sa, cx, cy, radius_px, c, s));
    out.push_back(Place(ca, sa, cx, cy, radius_px, c, s));
  }
  return out;
}

ZoneShape GuardZoneShape(const ZoneRing& z, double cx, double cy) {
  ZoneShape out;
  // About one segment per 2.4 degrees of arc, and never fewer than eight.
  const int seg = std::max(8, static_cast<int>((z.a1 - z.a0) * 24));
  out.fill.reserve(2 * (seg + 1));
  out.inner_edge.reserve(seg + 1);
  out.outer_edge.reserve(seg + 1);
  for (int i = 0; i <= seg; ++i) {
    const double a = z.a0 + (z.a1 - z.a0) * i / seg;
    const double c = std::cos(a), s = std::sin(a);
    const OverlayVertex in = At(cx + z.r_in * c, cy + z.r_in * s);
    const OverlayVertex o = At(cx + z.r_out * c, cy + z.r_out * s);
    out.fill.push_back(in);
    out.fill.push_back(o);
    out.inner_edge.push_back(in);
    out.outer_edge.push_back(o);
  }
  return out;
}
