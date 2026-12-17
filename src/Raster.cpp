/******************************************************************************
 * mayara_pi - smooth-edged shapes drawn straight into a pixel buffer.
 *****************************************************************************/
#include "Raster.h"

#include <algorithm>
#include <cmath>

namespace raster {
namespace {

constexpr double kTwoPi = 6.28318530717958647692;

double Clamp01(double v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

// The sweep from a0 clockwise to a1, in (0, 2*pi].
double Sweep(double a0, double a1) {
  double s = std::fmod(a1 - a0, kTwoPi);
  if (s <= 0) s += kTwoPi;
  return s;
}

// Signed distance from (px, py) to a ring sector, negative inside.
double SectorDistance(const Op& op, double px, double py) {
  const double dx = px - op.x0, dy = py - op.y0;
  const double d = std::sqrt(dx * dx + dy * dy);
  double sd = op.r0 > 0 ? std::max(op.r0 - d, d - op.r1) : d - op.r1;
  if (op.whole) return sd;
  const double sweep = Sweep(op.a0, op.a1);
  if (sweep >= kTwoPi - 1e-9) return sd;
  // Each straight edge is a line through the centre; inside lies on the side
  // the sweep turns towards. A sweep up to half a turn is where both
  // half-planes agree, a larger one is where either holds.
  const double side0 = -(dx * -std::sin(op.a0) + dy * std::cos(op.a0));
  const double side1 = dx * -std::sin(op.a1) + dy * std::cos(op.a1);
  const double ang = sweep <= kTwoPi / 2 ? std::max(side0, side1)
                                         : std::min(side0, side1);
  return std::max(sd, ang);
}

double CircleDistance(const Op& op, double px, double py) {
  return std::hypot(px - op.x0, py - op.y0) - op.r1;
}

double BoxDistance(const Op& op, double px, double py) {
  const double cx = (op.x0 + op.x1) / 2, cy = (op.y0 + op.y1) / 2;
  const double hw = std::fabs(op.x1 - op.x0) / 2,
               hh = std::fabs(op.y1 - op.y0) / 2;
  return std::max(std::fabs(px - cx) - hw, std::fabs(py - cy) - hh);
}

// A line is always a stroke: its coverage is the distance from the segment,
// limited along its length by the dash pattern.
double LineCoverage(const Op& op, double px, double py) {
  const double vx = op.x1 - op.x0, vy = op.y1 - op.y0;
  const double len = std::sqrt(vx * vx + vy * vy);
  const double wx = px - op.x0, wy = py - op.y0;
  if (len < 1e-9)
    return Clamp01(0.5 - (std::hypot(wx, wy) - op.width / 2));
  const double ux = vx / len, uy = vy / len;
  const double t = wx * ux + wy * uy;  // along the line
  const double tc = std::max(0.0, std::min(len, t));
  const double across = std::hypot(px - (op.x0 + ux * tc), py - (op.y0 + uy * tc));
  double cov = Clamp01(0.5 - (across - op.width / 2));
  if (op.dash > 0 && op.gap > 0 && cov > 0) {
    const double period = op.dash + op.gap;
    const double tt = std::fmod(std::max(0.0, t), period);
    // Distance outside the current dash, negative inside it.
    const double along = tt <= op.dash
                             ? -std::min(tt, op.dash - tt)
                             : std::min(tt - op.dash, period - tt);
    cov = std::min(cov, Clamp01(0.5 - along));
  }
  return cov;
}

double Distance(const Op& op, double px, double py) {
  switch (op.kind) {
    case Kind::kSector: return SectorDistance(op, px, py);
    case Kind::kCircle: return CircleDistance(op, px, py);
    case Kind::kBox: return BoxDistance(op, px, py);
    case Kind::kLine: break;
  }
  return 1e9;
}

void Blend(uint8_t* p, int channels, const Rgba& c, double a) {
  if (a <= 0) return;
  if (channels == 3) {
    p[0] = static_cast<uint8_t>(p[0] + (c.r - p[0]) * a + 0.5);
    p[1] = static_cast<uint8_t>(p[1] + (c.g - p[1]) * a + 0.5);
    p[2] = static_cast<uint8_t>(p[2] + (c.b - p[2]) * a + 0.5);
    return;
  }
  // Straight (not premultiplied) alpha: "source over" on both.
  const double da = p[3] / 255.0;
  const double oa = a + da * (1 - a);
  if (oa <= 0) return;
  const double keep = da * (1 - a);
  p[0] = static_cast<uint8_t>((c.r * a + p[0] * keep) / oa + 0.5);
  p[1] = static_cast<uint8_t>((c.g * a + p[1] * keep) / oa + 0.5);
  p[2] = static_cast<uint8_t>((c.b * a + p[2] * keep) / oa + 0.5);
  p[3] = static_cast<uint8_t>(oa * 255 + 0.5);
}

}  // namespace

bool Op::operator==(const Op& o) const {
  return kind == o.kind && stroke == o.stroke && whole == o.whole &&
         x0 == o.x0 && y0 == o.y0 && x1 == o.x1 && y1 == o.y1 && r0 == o.r0 &&
         r1 == o.r1 && a0 == o.a0 && a1 == o.a1 && width == o.width &&
         dash == o.dash && gap == o.gap && colour.r == o.colour.r &&
         colour.g == o.colour.g && colour.b == o.colour.b &&
         colour.a == o.colour.a;
}

Op Sector(double cx, double cy, double r_in, double r_out, double a0,
          double a1, bool whole, Rgba colour) {
  Op op;
  op.kind = Kind::kSector;
  op.x0 = cx;
  op.y0 = cy;
  op.r0 = r_in;
  op.r1 = r_out;
  op.a0 = a0;
  op.a1 = a1;
  op.whole = whole;
  op.colour = colour;
  return op;
}

Op SectorOutline(double cx, double cy, double r_in, double r_out, double a0,
                 double a1, bool whole, double width, Rgba colour) {
  Op op = Sector(cx, cy, r_in, r_out, a0, a1, whole, colour);
  op.stroke = true;
  op.width = width;
  return op;
}

Op Disc(double cx, double cy, double r, Rgba colour) {
  Op op;
  op.kind = Kind::kCircle;
  op.x0 = cx;
  op.y0 = cy;
  op.r1 = r;
  op.colour = colour;
  return op;
}

Op Ring(double cx, double cy, double r, double width, Rgba colour) {
  Op op = Disc(cx, cy, r, colour);
  op.stroke = true;
  op.width = width;
  return op;
}

Op Line(double x0, double y0, double x1, double y1, double width, Rgba colour,
        double dash, double gap) {
  Op op;
  op.kind = Kind::kLine;
  op.stroke = true;
  op.x0 = x0;
  op.y0 = y0;
  op.x1 = x1;
  op.y1 = y1;
  op.width = width;
  op.dash = dash;
  op.gap = gap;
  op.colour = colour;
  return op;
}

Op Box(double x0, double y0, double x1, double y1, Rgba colour) {
  Op op;
  op.kind = Kind::kBox;
  op.x0 = x0;
  op.y0 = y0;
  op.x1 = x1;
  op.y1 = y1;
  op.colour = colour;
  return op;
}

Op BoxOutline(double x0, double y0, double x1, double y1, double width,
              Rgba colour) {
  Op op = Box(x0, y0, x1, y1, colour);
  op.stroke = true;
  op.width = width;
  return op;
}

double Coverage(const Op& op, int x, int y) {
  const double px = x + 0.5, py = y + 0.5;
  if (op.kind == Kind::kLine) return LineCoverage(op, px, py);
  double sd = Distance(op, px, py);
  if (op.stroke) sd = std::fabs(sd) - op.width / 2;
  return Clamp01(0.5 - sd);
}

void Draw(const Surface& s, const Op& op) {
  if (!s.px || s.w <= 0 || s.h <= 0 || op.colour.a == 0) return;
  if (s.channels != 3 && s.channels != 4) return;
  // Only the pixels the shape can reach.
  const double pad = (op.stroke ? op.width / 2 : 0) + 1;
  double x0, y0, x1, y1;
  switch (op.kind) {
    case Kind::kSector:
    case Kind::kCircle:
      x0 = op.x0 - op.r1 - pad;
      x1 = op.x0 + op.r1 + pad;
      y0 = op.y0 - op.r1 - pad;
      y1 = op.y0 + op.r1 + pad;
      break;
    case Kind::kLine:
    case Kind::kBox:
    default:
      x0 = std::min(op.x0, op.x1) - pad;
      x1 = std::max(op.x0, op.x1) + pad;
      y0 = std::min(op.y0, op.y1) - pad;
      y1 = std::max(op.y0, op.y1) + pad;
      break;
  }
  if (!(x1 >= 0 && y1 >= 0 && x0 < s.w && y0 < s.h)) return;  // also NaN
  // Clip in floating point first: a shape far larger than the surface (a zone
  // millions of metres out) has bounds no int can hold.
  const int ix0 = static_cast<int>(std::floor(std::max(x0, 0.0)));
  const int iy0 = static_cast<int>(std::floor(std::max(y0, 0.0)));
  const int ix1 = static_cast<int>(std::ceil(std::min(x1, s.w - 1.0)));
  const int iy1 = static_cast<int>(std::ceil(std::min(y1, s.h - 1.0)));
  const double alpha = op.colour.a / 255.0;
  for (int y = iy0; y <= iy1; ++y) {
    uint8_t* row = s.px + (static_cast<size_t>(y) * s.w) * s.channels;
    for (int x = ix0; x <= ix1; ++x) {
      const double cov = Coverage(op, x, y);
      if (cov > 0) Blend(row + static_cast<size_t>(x) * s.channels, s.channels,
                         op.colour, cov * alpha);
    }
  }
}

void Draw(const Surface& s, const Ops& ops) {
  for (const Op& op : ops) Draw(s, op);
}

}  // namespace raster
