/******************************************************************************
 * mayara_pi - shared radar image state (LUT-cached CPU renderer).
 *****************************************************************************/
#include "RadarState.h"

#include <chrono>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {
constexpr uint32_t kOutside = 0xFFFFFFFFu;
constexpr int kDiscSize = 1024;  // cartesian cache edge (radius 512)
// A step of this part of a revolution or more is not a radar skipping angles
// but a lost sector, a step back or a restart: one spoke must not cover it.
constexpr int kMaxGapDivisor = 32;
}  // namespace

void RadarState::Configure(int spokes_per_rev, int max_spoke_len,
                           std::vector<Rgba> legend) {
  std::lock_guard<std::mutex> lock(m_);
  spokes_ = spokes_per_rev;
  maxlen_ = max_spoke_len;
  legend_src_ = std::move(legend);
  legend_ = legend_src_;
  RebuildLegend();
  rows_ = spokes_;
  raster_.assign(static_cast<size_t>(rows_) * maxlen_, 0);
  spoke_len_.assign(rows_, 0);
  ResetSweep();
  count_angle_ = -1;
  last_count_ = 0;
  count_whole_ = false;
  counted_ = false;
  range_ = 0;
  has_data_ = false;
  ++generation_;

  disc_size_ = (spokes_ > 0) ? kDiscSize : 0;
  disc_.assign(static_cast<size_t>(disc_size_) * disc_size_ * 4, 0);
  disc_gen_ = ~0ull;
  BuildLut();
}

void RadarState::BuildLut() {
  if (disc_size_ <= 0 || spokes_ <= 0) {
    lut_.clear();
    return;
  }
  lut_.assign(static_cast<size_t>(disc_size_) * disc_size_, kOutside);
  const double c = disc_size_ / 2.0;
  const double radius = disc_size_ / 2.0 - 1.0;
  const double rows_per_2pi = rows_ / (2.0 * M_PI);
  for (int y = 0; y < disc_size_; ++y) {
    const double dy = y - c;
    for (int x = 0; x < disc_size_; ++x) {
      const double dx = x - c;
      const double dist = std::sqrt(dx * dx + dy * dy);
      if (dist > radius) continue;
      double a = std::atan2(dx, -dy);  // bow up, clockwise
      if (a < 0) a += 2.0 * M_PI;
      int row = static_cast<int>(a * rows_per_2pi);
      if (row >= rows_) row -= rows_;
      const uint32_t rnorm =
          static_cast<uint32_t>(dist / radius * 65535.0) & 0xFFFF;
      lut_[static_cast<size_t>(y) * disc_size_ + x] =
          (static_cast<uint32_t>(row) << 16) | rnorm;
    }
  }
}

void RadarState::WriteSpoke(uint32_t angle, const uint8_t* data, size_t len,
                            uint32_t range_meters) {
  std::lock_guard<std::mutex> lock(m_);
  if (spokes_ <= 0 || maxlen_ <= 0) return;
  // Compared unsigned: angle is the server's 32-bit value, and as an int an
  // angle of 2^31 or more is negative and would pass, giving a negative row.
  if (angle >= static_cast<uint32_t>(spokes_)) return;
  if (len > static_cast<size_t>(maxlen_)) len = maxlen_;

  // On a range change the old echoes are at the wrong distance until re-swept,
  // so drop them and let the new sweep repopulate.
  if (has_data_ && range_meters != range_) {
    std::fill(spoke_len_.begin(), spoke_len_.end(), 0);
    ResetSweep();
  }

  if (last_angle_ >= 0 && angle + spokes_ / 2 < last_angle_) ++sweeps_;
  const bool reduce = sparse_ && (processing_ == SpokeProcessing::kReduce ||
                                  processing_ == SpokeProcessing::kSmooth);
  if (reduce) CountSpoke(angle);  // may change rows_, so before RowOf()

  const int row = RowOf(angle);
  int first = row;
  // Repeat this spoke over the angles the radar skipped to get here. Reduced
  // rows need it too: the steps are uneven (4 to 14 angles on a DRS4D-NXT), so
  // even with one row per spoke some rows are passed over each revolution.
  if (sparse_ && processing_ != SpokeProcessing::kClean && last_angle_ >= 0) {
    const int64_t step = (angle + spokes_ - last_angle_) % spokes_;
    const int last = RowOf(static_cast<uint32_t>(last_angle_));
    if (step > 1 && step * kMaxGapDivisor < spokes_ && last != row)
      first = (last + 1) % rows_;
  }
  const int n = (row - first + rows_) % rows_ + 1;
  for (int i = 0; i < n; ++i) WriteRow((first + i) % rows_, data, len);
  // Drawn as it arrives while there are no neighbours to judge an echo by: in
  // the first sweep, and until the spokes are counted, as neighbouring rows
  // are then mostly copies of one spoke and every echo would look solid.
  if (processing_ == SpokeProcessing::kSmooth && sweeps_ > 0 &&
      (counted_ || !sparse_))
    for (int i = 0; i < n; ++i) SmoothRow((first + i) % rows_, data);
  last_angle_ = angle;
  range_ = range_meters;
  has_data_ = true;
  ++generation_;
}

int RadarState::RowOf(uint32_t angle) const {
  return static_cast<int>(static_cast<int64_t>(angle) * rows_ / spokes_);
}

void RadarState::WriteRow(int row, const uint8_t* data, size_t len) {
  uint8_t* cells = &raster_[static_cast<size_t>(row) * maxlen_];
  std::memcpy(cells, data, len);
  if (len < static_cast<size_t>(maxlen_))
    std::memset(cells + len, 0, maxlen_ - len);
  spoke_len_[row] = static_cast<uint16_t>(len);
}

void RadarState::ResetSweep() {
  last_angle_ = -1;
  sweeps_ = 0;
}

// Count the distinct angles in each revolution (some radars send an angle
// twice), and re-divide the circle when two revolutions in a row agree that the
// rows are more than 10% off. One revolution proves nothing: it may have lost
// spokes. The count is watched for good, as it can change with the range.
void RadarState::CountSpoke(uint32_t angle) {
  if (count_angle_ >= 0 && angle + spokes_ / 2 < count_angle_) {
    if (count_whole_) {
      const bool agree =
          last_count_ > 0 && std::abs(count_ - last_count_) * 20 <= count_;
      const int rows = std::min(std::max(count_, last_count_), spokes_);
      if (agree && std::abs(rows - rows_) * 10 > rows_) SetRows(rows);
      // With far fewer spokes than rows, many rows are copies of a neighbour.
      counted_ = (rows_ - count_) * 10 <= rows_;
      last_count_ = count_;
    }
    count_whole_ = true;
    count_ = 0;
  }
  if (angle != count_angle_) ++count_;
  count_angle_ = angle;
}

void RadarState::SetRows(int rows) {
  if (rows <= 0 || rows == rows_) return;
  std::vector<uint8_t> raster(static_cast<size_t>(rows) * maxlen_);
  std::vector<uint16_t> lens(rows);
  for (int r = 0; r < rows; ++r) {
    const int from =
        static_cast<int>((2 * static_cast<int64_t>(r) + 1) * rows_ / (2 * rows));
    std::memcpy(&raster[static_cast<size_t>(r) * maxlen_],
                &raster_[static_cast<size_t>(from) * maxlen_], maxlen_);
    lens[r] = spoke_len_[from];
  }
  raster_.swap(raster);
  spoke_len_.swap(lens);
  rows_ = rows;
  BuildLut();
}

// The web GUI's Smooth filter: strengthen an echo its neighbours share, weaken
// or drop one that stands alone. It looks at neighbouring rows, which is only
// meaningful once every row holds a spoke, hence on top of the reduced rows.
// Only echo strengths are changed: Doppler and trail indices are categories.
// Judges the data received, not what is in the row: when one spoke covers
// several rows, filtering the row before has already strengthened this one.
void RadarState::SmoothRow(int row, const uint8_t* data) {
  const int special = layout_.pixel_colors;  // first index that is no strength
  const int medium = band_medium_, strong = band_strong_;
  if (special <= 1 || medium <= 0 || strong <= medium || rows_ < 9) return;

  uint8_t* cells[9];  // rows -4..+4, cells[4] being this one
  for (int d = -4; d <= 4; ++d) {
    const int r = (row + d + rows_) % rows_;
    cells[d + 4] = &raster_[static_cast<size_t>(r) * maxlen_];
    // Erasing only marks a row empty; its old echoes must not count here.
    if (spoke_len_[r] == 0) std::memset(cells[d + 4], 0, maxlen_);
  }
  // A moving target is a solid echo; the trail one left behind is not.
  auto strength = [&](uint8_t v) -> int {
    if (v < special) return v;
    return layout_.history_start > 0 && v >= layout_.history_start ? 0
                                                                   : strong;
  };
  auto scale = [&](int v, int percent) {
    return static_cast<uint8_t>(std::min(special - 1, v * percent / 100));
  };

  for (int i = 0; i < spoke_len_[row]; ++i) {
    const int v = data[i];
    if (v <= 1 || v >= special) continue;
    int wide_sum = 0, wide_max = 0, narrow_sum = 0, narrow_max = 0;
    for (int n = 0; n < 9; ++n) {
      if (n == 4) continue;
      const int s = strength(cells[n][i]);
      wide_sum += s;
      wide_max = std::max(wide_max, s);
      if (n >= 2 && n <= 6) {
        narrow_sum += s;
        narrow_max = std::max(narrow_max, s);
      }
    }

    uint8_t& out = cells[4][i];
    out = static_cast<uint8_t>(v);
    if (v > strong) {
      if (wide_sum > 3 * strong) {  // part of something solid
        out = scale(v, 135);
        for (int n : {2, 3, 5, 6}) {
          const int s = cells[n][i];
          if (s > medium && s < special)
            cells[n][i] = scale(s, n == 3 || n == 5 ? 115 : 110);
        }
      } else {
        out = scale(v, wide_max > medium ? 120 : 80);
      }
    } else if (v > medium) {
      if (narrow_sum > 3 * medium)
        out = scale(v, 120);
      else if (narrow_max <= 2 * medium)
        out = scale(v, 40);
    } else if (narrow_sum <= 3 * medium) {
      out = narrow_max > strong ? scale(v, 50) : 0;
    }
  }
}

void RadarState::SetSparseSpokes(bool sparse) {
  std::lock_guard<std::mutex> lock(m_);
  sparse_ = sparse;
}

void RadarState::SetSpokeProcessing(SpokeProcessing mode) {
  std::lock_guard<std::mutex> lock(m_);
  // The server repeats control values, so an unchanged one must cost nothing.
  if (mode == processing_) return;
  processing_ = mode;
  std::fill(spoke_len_.begin(), spoke_len_.end(), 0);
  SetRows(spokes_);
  ResetSweep();
  count_angle_ = -1;
  last_count_ = 0;
  count_whole_ = false;
  counted_ = false;
  has_data_ = false;
  ++generation_;
}

int RadarState::RowCount() const {
  std::lock_guard<std::mutex> lock(m_);
  return rows_;
}

// Rebuild the cartesian disc from the polar raster via the LUT. No trig; only
// runs when new spokes have arrived. Caller must hold m_.
void RadarState::EnsureDisc() {
  if (disc_gen_ == generation_ || disc_size_ <= 0) return;
  const int legend_n = static_cast<int>(legend_.size());
  // Display threshold: hide normal returns below the chosen band. The floor
  // never exceeds the strong-return index, so Doppler/history colours (higher
  // indices) always pass through.
  const int floor_idx = threshold_level_ == 1   ? band_medium_
                        : threshold_level_ == 2 ? band_strong_
                                                : 0;
  for (size_t i = 0; i < lut_.size(); ++i) {
    uint8_t* d = &disc_[i * 4];
    const uint32_t e = lut_[i];
    if (e == kOutside) {
      d[3] = 0;
      continue;
    }
    const int row = static_cast<int>(e >> 16);
    const uint32_t rnorm = e & 0xFFFF;
    const int len = spoke_len_[row];
    if (len <= 0) {
      d[3] = 0;
      continue;
    }
    const int cell = static_cast<int>((static_cast<uint64_t>(rnorm) * len) >> 16);
    if (cell >= len) {
      d[3] = 0;
      continue;
    }
    const uint8_t idx = raster_[static_cast<size_t>(row) * maxlen_ + cell];
    if (idx == 0 || idx >= legend_n) {
      d[3] = 0;
      continue;
    }
    if (floor_idx > 0 && idx < floor_idx) {  // below the display threshold
      d[3] = 0;
      continue;
    }
    const Rgba& c = legend_[idx];
    d[0] = c.r;
    d[1] = c.g;
    d[2] = c.b;
    d[3] = c.a;
  }
  disc_gen_ = generation_;
}

int RadarState::CopyDisc(std::vector<uint8_t>& dst) {
  std::lock_guard<std::mutex> lock(m_);
  if (!has_data_ || disc_size_ <= 0) return 0;
  EnsureDisc();
  dst = disc_;
  return disc_size_;
}

bool RadarState::RenderPPI(uint8_t* rgb, int w, int h, double zoom,
                          double rot_deg, double off_x, double off_y) {
  std::lock_guard<std::mutex> lock(m_);
  std::memset(rgb, 0, static_cast<size_t>(w) * h * 3);
  if (!has_data_ || disc_size_ <= 0) return false;
  EnsureDisc();

  // Nearest-neighbour sample the cached (bow-up) disc over the WHOLE w*h
  // rectangle (not clamped to a centred square), so the picture fills the
  // window and the overzoom shows in the corners. The scale keeps the reported
  // range at min(w,h)/2, so the range rings stay circular. `zoom` magnifies
  // about the sweep origin; `rot_deg` rotates the picture clockwise; the origin
  // itself sits at the window centre plus (off_x, off_y).
  const int refside = std::min(w, h);
  if (refside <= 0) return true;
  if (zoom <= 0.0) zoom = 1.0;
  const double dcenter = disc_size_ / 2.0;
  const double step = (static_cast<double>(disc_size_) / refside) / zoom;
  const double th = rot_deg * 3.14159265358979323846 / 180.0;
  const double cs = std::cos(th), sn = std::sin(th);
  const double ocx = w / 2.0 + off_x, ocy = h / 2.0 + off_y;
  for (int y = 0; y < h; ++y) {
    const double fy = (y - ocy) * step;
    uint8_t* orow = rgb + static_cast<size_t>(y) * w * 3;
    for (int x = 0; x < w; ++x) {
      const double fx = (x - ocx) * step;
      const int sx = static_cast<int>(dcenter + fx * cs + fy * sn);
      const int sy = static_cast<int>(dcenter - fx * sn + fy * cs);
      if (sx < 0 || sx >= disc_size_ || sy < 0 || sy >= disc_size_) continue;
      const uint8_t* s =
          &disc_[(static_cast<size_t>(sy) * disc_size_ + sx) * 4];
      const uint8_t a = s[3];
      if (a) {
        const float f = a * intensity_ / 255.0f;
        orow[x * 3 + 0] = static_cast<uint8_t>(s[0] * f);
        orow[x * 3 + 1] = static_cast<uint8_t>(s[1] * f);
        orow[x * 3 + 2] = static_cast<uint8_t>(s[2] * f);
      }
    }
  }
  return true;
}

void RadarState::SetIntensity(float f) {
  std::lock_guard<std::mutex> lock(m_);
  intensity_ = f;
}

void RadarState::SetLegendLayout(const LegendLayout& layout) {
  std::lock_guard<std::mutex> lock(m_);
  layout_ = layout;
  RebuildLegend();
  ++generation_;
}

void RadarState::SetPalette(const RadarPalette& palette) {
  std::lock_guard<std::mutex> lock(m_);
  palette_ = palette;
  has_palette_ = true;
  RebuildLegend();
  ++generation_;
}

namespace {

Rgba Mix(const Rgba& a, const Rgba& b, double t) {
  if (t < 0) t = 0;
  if (t > 1) t = 1;
  Rgba c;
  c.r = static_cast<uint8_t>(a.r + (b.r - a.r) * t + 0.5);
  c.g = static_cast<uint8_t>(a.g + (b.g - a.g) * t + 0.5);
  c.b = static_cast<uint8_t>(a.b + (b.b - a.b) * t + 0.5);
  c.a = static_cast<uint8_t>(a.a + (b.a - a.a) * t + 0.5);
  return c;
}

}  // namespace

// Re-colour the server's legend in place, entry by entry, keeping its length
// and its meaning. Anything the layout does not account for is left as the
// server sent it: a legend that grows a new kind of entry then shows through
// unaltered rather than coming out wrong.
void RadarState::RebuildLegend() {
  legend_ = legend_src_;
  if (!has_palette_ || palette_.from_server || legend_src_.empty()) return;

  const int n = static_cast<int>(legend_src_.size());
  const int ramp_end = layout_.pixel_colors > 1 ? layout_.pixel_colors : 0;
  for (int i = 1; i < ramp_end && i < n; ++i) {
    // Index 0 is "no echo" and stays transparent whatever the palette says.
    const double t = ramp_end > 2 ? static_cast<double>(i - 1) / (ramp_end - 2)
                                  : 1.0;
    legend_[i] = t < 0.5 ? Mix(palette_.weak, palette_.medium, t * 2.0)
                         : Mix(palette_.medium, palette_.strong, t * 2.0 - 1.0);
  }
  auto at = [&](int idx, const Rgba& c) {
    if (idx >= 0 && idx < n) legend_[idx] = c;
  };
  at(layout_.static_background, palette_.background);
  at(layout_.doppler_approaching, palette_.doppler_approaching);
  at(layout_.doppler_receding, palette_.doppler_receding);

  if (layout_.history_start > 0 && layout_.history_start < n) {
    const int last = n - 1;
    const int span = last - layout_.history_start;
    for (int i = layout_.history_start; i <= last; ++i)
      legend_[i] = Mix(palette_.trail_start, palette_.trail_end,
                       span > 0 ? static_cast<double>(i - layout_.history_start) / span
                                : 0.0);
  }
}

void RadarState::SetLegendBands(int low, int medium, int strong) {
  std::lock_guard<std::mutex> lock(m_);
  (void)low;
  band_medium_ = medium;
  band_strong_ = strong;
  disc_gen_ = ~0ull;  // re-map colours next EnsureDisc
}

void RadarState::SetThreshold(int level) {
  std::lock_guard<std::mutex> lock(m_);
  if (level < 0) level = 0;
  if (level > 2) level = 2;
  if (level == threshold_level_) return;
  threshold_level_ = level;
  disc_gen_ = ~0ull;  // force the disc to re-map with the new floor
}

int RadarState::Threshold() const {
  std::lock_guard<std::mutex> lock(m_);
  return threshold_level_;
}

void RadarState::Clear() {
  std::lock_guard<std::mutex> lock(m_);
  std::fill(spoke_len_.begin(), spoke_len_.end(), 0);
  ResetSweep();
  has_data_ = false;
  ++generation_;  // forces disc/PPI to rebuild empty
}

bool RadarState::RenderOverlayRGBA(uint8_t* rgba, int size, double rot_deg,
                                   double inner_frac, uint64_t* generation) {
  std::lock_guard<std::mutex> lock(m_);
  if (generation) *generation = generation_;
  // Guard first: a negative size wraps the length and the memset would run off
  // into whatever follows.
  if (size <= 0) return false;
  std::memset(rgba, 0, static_cast<size_t>(size) * size * 4);
  if (!has_data_ || disc_size_ <= 0) return false;
  EnsureDisc();

  const double dcenter = disc_size_ / 2.0;
  const double step = static_cast<double>(disc_size_) / size;
  const double th = rot_deg * 3.14159265358979323846 / 180.0;
  const double cs = std::cos(th), sn = std::sin(th);
  const double oc = size / 2.0;
  // Squared radii in destination pixels: outside the disc there is nothing to
  // sample, inside the hole a shorter-range radar is drawing instead.
  const double r_out2 = oc * oc;
  const double r_in = inner_frac > 0 ? inner_frac * oc : -1.0;
  const double r_in2 = r_in * r_in;

  for (int y = 0; y < size; ++y) {
    const double fy = y - oc;
    uint8_t* orow = rgba + static_cast<size_t>(y) * size * 4;
    for (int x = 0; x < size; ++x) {
      const double fx = x - oc;
      const double d2 = fx * fx + fy * fy;
      if (d2 > r_out2) continue;
      if (r_in > 0 && d2 < r_in2) continue;
      const int sx = static_cast<int>(dcenter + (fx * cs + fy * sn) * step);
      const int sy = static_cast<int>(dcenter + (-fx * sn + fy * cs) * step);
      if (sx < 0 || sx >= disc_size_ || sy < 0 || sy >= disc_size_) continue;
      const uint8_t* s =
          &disc_[(static_cast<size_t>(sy) * disc_size_ + sx) * 4];
      if (!s[3]) continue;
      orow[x * 4 + 0] = static_cast<uint8_t>(s[0] * intensity_);
      orow[x * 4 + 1] = static_cast<uint8_t>(s[1] * intensity_);
      orow[x * 4 + 2] = static_cast<uint8_t>(s[2] * intensity_);
      orow[x * 4 + 3] = s[3];
    }
  }
  return true;
}


void RadarState::SetPosition(double lat, double lon) {
  std::lock_guard<std::mutex> lock(m_);
  radar_lat_ = lat;
  radar_lon_ = lon;
  has_pos_ = true;
}

bool RadarState::Position(double& lat, double& lon) const {
  std::lock_guard<std::mutex> lock(m_);
  if (!has_pos_) return false;
  lat = radar_lat_;
  lon = radar_lon_;
  return true;
}

void RadarState::SetHeadingFromBearing(uint32_t angle, uint32_t bearing) {
  std::lock_guard<std::mutex> lock(m_);
  if (spokes_ <= 0) return;
  int diff = static_cast<int>(bearing) - static_cast<int>(angle);
  diff %= spokes_;
  if (diff < 0) diff += spokes_;
  heading_deg_ = diff * 360.0 / spokes_;
  has_heading_ = true;
  heading_ms_ = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count();
}

// How long ago that heading arrived. A radar that has stopped transmitting
// keeps its last heading for ever otherwise, and a stale heading pointing the
// picture the wrong way is worse than no heading at all.
int64_t RadarState::HeadingAgeMs() const {
  std::lock_guard<std::mutex> lock(m_);
  if (!has_heading_) return -1;
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  return now - heading_ms_;
}

bool RadarState::Heading(double& degrees) const {
  std::lock_guard<std::mutex> lock(m_);
  if (!has_heading_) return false;
  degrees = heading_deg_;
  return true;
}

uint32_t RadarState::RangeMeters() const {
  std::lock_guard<std::mutex> lock(m_);
  return range_;
}

uint64_t RadarState::Generation() const {
  std::lock_guard<std::mutex> lock(m_);
  return generation_;
}

bool RadarState::Configured() const {
  std::lock_guard<std::mutex> lock(m_);
  return spokes_ > 0 && maxlen_ > 0;
}
