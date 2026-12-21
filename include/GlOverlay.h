/******************************************************************************
 * mayara_pi - draws the chart overlay's strips with OpenGL.
 *
 * OpenCPN on Android draws with OpenGL ES 2: no fixed-function pipeline, so
 * no glColor, no client-state arrays without a shader, no matrices to inherit.
 * This draws through two small shaders of its own (one plain colour, one a
 * texture tinted by a colour) with a pixel-space projection built from the
 * canvas size, the way OpenCPN's piDC does it for plugins.
 *
 * Desktop OpenGL 2.0 and later runs the very same shaders, so the Android path
 * is exercised wherever the plugin runs. Only a desktop stuck at OpenGL 1.x
 * (software rendering, an old remote desktop) falls back to fixed-function
 * vertex arrays, drawing the same vertices.
 *****************************************************************************/
#ifndef MAYARA_GL_OVERLAY_H_
#define MAYARA_GL_OVERLAY_H_

#include <cstdint>
#include <memory>

#include "OverlayGeometry.h"
#include "Rgba.h"

class GlOverlay {
 public:
  GlOverlay();
  ~GlOverlay();
  GlOverlay(const GlOverlay&) = delete;
  GlOverlay& operator=(const GlOverlay&) = delete;

  // Start drawing over a canvas `width` x `height` pixels, in the same pixel
  // space GetCanvasPixLL() returns. Blending is on until End(). False when
  // nothing can be drawn (no usable OpenGL); then do not call End().
  bool Begin(int width, int height);
  // Put back the GL state Begin() and the draws changed.
  void End();

  // A texture, tinted by (r, g, b, a) in 0..1, over a triangle strip.
  void TexturedStrip(unsigned int texture, const OverlayStrip& strip, float r,
                     float g, float b, float a);
  // A plain colour over a triangle strip, or along a line strip (1 px).
  void FillStrip(const OverlayStrip& strip, const Rgba& colour);
  void LineStrip(const OverlayStrip& strip, const Rgba& colour);

  // Whether drawing goes through the shaders (false: the 1.x fallback). Valid
  // after a successful Begin().
  bool UsingShaders() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> m;
};

#endif  // MAYARA_GL_OVERLAY_H_
