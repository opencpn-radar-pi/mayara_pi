/******************************************************************************
 * mayara_pi - shared radar image state.
 *
 * Holds the polar spoke raster and the legend colour map, written by the
 * network thread and read by the UI thread. Deliberately free of wx and JSON so
 * it can be unit-tested and reused by the (later) GL overlay.
 *
 * Rendering is CPU-only but cheap: the polar->cartesian trig is precomputed
 * once into a lookup table, and the cartesian "disc" (bow-up, straight alpha)
 * is rebuilt only when new spokes arrive. Every display surface (PPI window, GL
 * overlay, wxDC overlay) blits/scales/rotates that one cached disc.
 *****************************************************************************/
#ifndef MAYARA_RADAR_STATE_H_
#define MAYARA_RADAR_STATE_H_

#include <cstdint>
#include <mutex>
#include <vector>

#include "RadarPalette.h"
#include "Rgba.h"

// One server-tracked ARPA/MARPA target (the server owns tracking; the plugin
// only renders what it streams). Position is polar from the radar: bearing is
// true, distance in metres. Motion/danger are optional.
struct RadarTarget {
  enum Status { kAcquiring = 0, kTracking = 1, kLost = 2 };
  uint64_t id = 0;
  int status = kAcquiring;
  double bearing_deg = 0.0;   // true bearing from radar
  double distance_m = 0.0;
  bool has_motion = false;
  double course_deg = 0.0;    // true COG
  double speed_kn = 0.0;
  bool has_danger = false;
  double cpa_m = 0.0;
  double tcpa_s = 0.0;
  bool is_dangerous = false;
  bool manual = false;        // acquisition == "manual"
};

// Which legend index means what, straight from the server's legend block. The
// palette needs this to know which entries are echo strength, which are trail
// history and which are the two Doppler colours.
struct LegendLayout {
  int pixel_colors = 0;      // echo ramp is [1, pixel_colors)
  int static_background = -1;
  int doppler_approaching = -1;
  int doppler_receding = -1;
  int history_start = -1;    // trail ramp is [history_start, legend size)
};

// How to draw a radar that reports more angles than it sends spokes for, e.g. a
// Furuno DRS4D-NXT: 8192 angles, but under 900 spokes a revolution. The values
// are those of the server's `spokeProcessing` control, which picks the method.
enum class SpokeProcessing {
  kClean = 0,   // only the angles received; skipped ones stay as they were
  kFill = 1,    // repeat each spoke back over the angles skipped before it
  kReduce = 2,  // as many rows as the radar really sends spokes
  kSmooth = 3,  // kReduce, plus strengthening solid echoes and dropping specks
};

class RadarState {
 public:
  // Set geometry + legend (byte value -> colour). Clears the raster and
  // rebuilds the polar->cartesian lookup table.
  void Configure(int spokes_per_rev, int max_spoke_len, std::vector<Rgba> legend);

  // Write one spoke (network thread). `angle` in [0, spokes_per_rev); `data` is
  // one legend-index byte per range cell.
  void WriteSpoke(uint32_t angle, const uint8_t* data, size_t len,
                  uint32_t range_meters);

  // Does this radar skip angles? If not, a missing angle is a lost spoke, and
  // keeping the last sweep there beats painting a neighbour across it.
  void SetSparseSpokes(bool sparse);
  // A real change erases the picture: the rows no longer mean the same.
  void SetSpokeProcessing(SpokeProcessing mode);
  // Rows the circle is divided into: the reported spokes, or fewer once
  // kReduce/kSmooth have counted what the radar really sends.
  int RowCount() const;

  // Copy the current radar disc (fixed square, bow-up, straight RGBA) into dst
  // (sized DiscSize()^2 * 4). Rebuilds it only if spokes changed. Returns the
  // disc edge length, or 0 if no data yet.
  int CopyDisc(std::vector<uint8_t>& dst);
  int DiscSize() const { return disc_size_; }

  // Render a PPI into an RGB buffer (w*h*3), pre-blended over black, by scaling
  // the cached (bow-up) disc. `zoom` > 1 magnifies about the centre so the inner
  // 1/zoom of the spoke range fills the square (the rest spills past the edge as
  // overzoom). `rot_deg` rotates the picture clockwise (0 = bow up, for
  // north-up/course-up). `off_x`/`off_y` move the sweep origin away from the
  // window centre in pixels, for the off-centre ("look around") view.
  // Returns true if radar data is present.
  bool RenderPPI(uint8_t* rgb, int w, int h, double zoom = 1.0,
                 double rot_deg = 0.0, double off_x = 0.0, double off_y = 0.0);

  // The same walk as RenderPPI, but straight RGBA for compositing over a
  // chart: no black background to blend against, and an optional transparent
  // hole in the middle so a shorter-range radar occludes this one there.
  // `size` is the diameter in pixels; the radar's range fills size/2.
  // `generation` (optional) returns the generation these pixels were rendered
  // from, read under the same lock: a caller that asks afterwards can be handed
  // a newer one than it drew, and would then cache a stale image against it.
  bool RenderOverlayRGBA(uint8_t* rgba, int size, double rot_deg,
                         double inner_frac, uint64_t* generation = nullptr);

  // Radar position stamped into the spoke data (best-effort). Used to place the
  // chart overlay when OpenCPN has no own-ship fix of its own.
  void SetPosition(double lat, double lon);
  bool Position(double& lat, double& lon) const;

  // Heading derived from a spoke's true bearing vs. bow-relative angle
  // (heading = bearing - angle). Used to orient the overlay when OpenCPN has no
  // true heading of its own.
  void SetHeadingFromBearing(uint32_t angle, uint32_t bearing);
  bool Heading(double& degrees) const;
  int64_t HeadingAgeMs() const;  // -1 when there has never been one

  // Drop all echoes (e.g. when the radar goes to Standby) so the picture is
  // erased until the next sweep repopulates it.
  void Clear();

  // Echo brightness scale (1.0 = full; lower dims the PPI at dusk/night).
  void SetIntensity(float f);

  // What the legend's indices mean, and the palette to paint them with. The
  // server legend is kept as it arrived, so switching back to "from the
  // server" costs nothing and every palette change starts from the same place.
  void SetLegendLayout(const LegendLayout& layout);
  void SetPalette(const RadarPalette& palette);

  // Legend intensity-band boundaries (from the server legend: lowReturn /
  // mediumReturn / strongReturn indices), used by the display threshold.
  void SetLegendBands(int low, int medium, int strong);
  // Display echo threshold: 0 = show all returns, 1 = hide weak (below the
  // medium band), 2 = only strong. Doppler/history colours are never hidden.
  void SetThreshold(int level);
  int Threshold() const;

  uint32_t RangeMeters() const;
  uint64_t Generation() const;
  bool Configured() const;

 private:
  void BuildLut();      // fills lut_ for disc_size_ (trig, once per Configure)
  void EnsureDisc();    // rebuilds disc_ if generation changed (LUT walk)
  int RowOf(uint32_t angle) const;
  void CountSpoke(uint32_t angle);  // counts spokes per revolution
  void SetRows(int rows);           // re-divides the circle, keeps the picture
  void WriteRow(int row, const uint8_t* data, size_t len);
  void SmoothRow(int row, const uint8_t* data);  // filters a row just written
  void ResetSweep();                // forget where the sweep was

  mutable std::mutex m_;
  int spokes_ = 0;
  int maxlen_ = 0;
  int rows_ = 0;                     // rows in raster_, at most spokes_
  std::vector<uint8_t> raster_;      // rows_ * maxlen_ legend indices
  std::vector<uint16_t> spoke_len_;  // valid cells per row
  SpokeProcessing processing_ = SpokeProcessing::kClean;
  bool sparse_ = false;
  int64_t last_angle_ = -1;   // last spoke drawn, -1 after a range change
  int sweeps_ = 0;            // revolutions since the picture was last erased
  int64_t count_angle_ = -1;  // last spoke counted
  int count_ = 0;             // distinct angles so far this revolution
  int last_count_ = 0;        // and in the revolution before; 0 = none yet
  bool count_whole_ = false;  // counting started at the start of a revolution
  bool counted_ = false;      // the last whole revolution about filled rows_
  std::vector<Rgba> legend_;      // in use: the server's, or re-coloured
  std::vector<Rgba> legend_src_;  // exactly as the server sent it
  LegendLayout layout_;
  void RebuildLegend();  // legend_ = legend_src_ through the current palette
  RadarPalette palette_;
  bool has_palette_ = false;
  uint32_t range_ = 0;
  uint64_t generation_ = 0;
  bool has_data_ = false;
  double radar_lat_ = 0.0;
  double radar_lon_ = 0.0;
  bool has_pos_ = false;
  double heading_deg_ = 0.0;
  bool has_heading_ = false;
  int64_t heading_ms_ = 0;
  float intensity_ = 1.0f;
  int band_medium_ = 0;     // legend index where the medium return starts
  int band_strong_ = 0;     // legend index where the strong return starts
  int threshold_level_ = 0; // 0 all, 1 hide weak, 2 only strong

  // Cartesian render cache.
  int disc_size_ = 0;
  std::vector<uint32_t> lut_;   // disc_size_^2: (row<<16)|rnorm16, ~0u=outside
  std::vector<uint8_t> disc_;   // disc_size_^2 * 4 RGBA, bow-up, straight alpha
  uint64_t disc_gen_ = ~0ull;   // generation the disc was last built for
};

#endif  // MAYARA_RADAR_STATE_H_
