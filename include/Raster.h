/******************************************************************************
 * mayara_pi - smooth-edged shapes drawn straight into a pixel buffer.
 *
 * The radar picture is already a CPU-built buffer; the things drawn over it
 * (guard zones, their handles, VRM/EBL markers) used to need a
 * wxGraphicsContext for translucency and smooth edges. Not every wx has one:
 * OpenCPN's Android build uses wxQt with wxUSE_GRAPHICS_CONTEXT off, and GDI on
 * Windows draws plain wxDC shapes with hard, stepped edges. Drawing them here
 * instead gives every platform the same picture, with no toolkit involved, so
 * it can be unit-tested like the rest of the renderer.
 *
 * Each shape is described by its signed distance from a pixel centre (negative
 * inside); a pixel's coverage is that distance clamped to one pixel, which
 * gives about one pixel of anti-aliasing on every edge. Strokes are centred on
 * the outline, as a wx pen is.
 *
 * Coordinates are pixels, x right and y down; angles are radians measured the
 * same way, from +x towards +y (so they increase clockwise on screen).
 *****************************************************************************/
#ifndef MAYARA_RASTER_H_
#define MAYARA_RASTER_H_

#include <cstdint>
#include <vector>

#include "Rgba.h"

namespace raster {

// A buffer to draw into: 3 channels (RGB, opaque) or 4 (RGBA, straight alpha).
struct Surface {
  uint8_t* px = nullptr;
  int w = 0, h = 0;
  int channels = 3;
  // The plugin builds as C++11, where the defaults above stop Surface{...}
  // from being aggregate initialisation; say it out loud.
  Surface() = default;
  Surface(uint8_t* px_, int w_, int h_, int channels_)
      : px(px_), w(w_), h(h_), channels(channels_) {}
};

enum class Kind : uint8_t {
  kSector,  // ring sector: r0..r1 between angles a0 and a1, or all round
  kCircle,  // centre (x0, y0), radius r1
  kLine,    // (x0, y0) to (x1, y1), optionally dashed
  kBox,     // corners (x0, y0) and (x1, y1)
};

struct Op {
  Kind kind = Kind::kCircle;
  bool stroke = false;  // outline of `width` pixels, otherwise filled
  bool whole = false;   // kSector: all round, a0/a1 ignored
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  double r0 = 0, r1 = 0;
  double a0 = 0, a1 = 0;  // kSector: from a0 clockwise to a1
  double width = 1;
  double dash = 0, gap = 0;  // kLine: dash and gap lengths; 0 = solid
  Rgba colour;

  bool operator==(const Op& o) const;
  bool operator!=(const Op& o) const { return !(*this == o); }
};

using Ops = std::vector<Op>;

// Builders, so call sites read as what they draw.
Op Sector(double cx, double cy, double r_in, double r_out, double a0,
          double a1, bool whole, Rgba colour);
Op SectorOutline(double cx, double cy, double r_in, double r_out, double a0,
                 double a1, bool whole, double width, Rgba colour);
Op Disc(double cx, double cy, double r, Rgba colour);
Op Ring(double cx, double cy, double r, double width, Rgba colour);
Op Line(double x0, double y0, double x1, double y1, double width, Rgba colour,
        double dash = 0, double gap = 0);
Op Box(double x0, double y0, double x1, double y1, Rgba colour);
Op BoxOutline(double x0, double y0, double x1, double y1, double width,
              Rgba colour);

// Blend one shape, or a list in order, over the surface. Pixels outside the
// surface are skipped, so shapes may run off the edge.
void Draw(const Surface& s, const Op& op);
void Draw(const Surface& s, const Ops& ops);

// The shape's coverage of the pixel whose top-left corner is (x, y), 0..1.
// Exposed for tests.
double Coverage(const Op& op, int x, int y);

}  // namespace raster

#endif  // MAYARA_RASTER_H_
