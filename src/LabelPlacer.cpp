/******************************************************************************
 * mayara_pi - where the PPI's target labels go (see LabelPlacer.h).
 *****************************************************************************/
#include "LabelPlacer.h"

#include <algorithm>
#include <numeric>

std::vector<LabelPlacement> PlaceLabels(const std::vector<LabelRequest>& reqs,
                                        int gap, int marker_r) {
  std::vector<LabelPlacement> out(reqs.size());

  std::vector<LabelBox> markers;
  markers.reserve(reqs.size());
  for (const LabelRequest& r : reqs)
    markers.push_back(r.marker.w > 0 && r.marker.h > 0
                          ? r.marker
                          : LabelBox{r.ax - marker_r, r.ay - marker_r,
                                     2 * marker_r, 2 * marker_r});

  std::vector<size_t> order(reqs.size());
  std::iota(order.begin(), order.end(), size_t{0});
  std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
    return reqs[a].priority < reqs[b].priority;
  });

  std::vector<LabelBox> taken;
  taken.reserve(reqs.size());
  for (size_t i : order) {
    const LabelRequest& r = reqs[i];
    if (r.w <= 0 || r.h <= 0) continue;
    // Below right first, where a reader looks; then above right, then the
    // left side. Beside the ship's own marker, however far it reaches.
    const LabelBox& own = markers[i];
    const int right = std::max(r.ax + gap, own.x + own.w);
    const int left = std::min(r.ax - gap, own.x) - r.w;
    const LabelBox spots[4] = {
        {right, r.ay + gap / 2, r.w, r.h},
        {right, r.ay - gap / 2 - r.h, r.w, r.h},
        {left, r.ay + gap / 2, r.w, r.h},
        {left, r.ay - gap / 2 - r.h, r.w, r.h},
    };
    for (const LabelBox& s : spots) {
      auto hits = [&s](const LabelBox& b) { return s.Overlaps(b); };
      if (std::any_of(taken.begin(), taken.end(), hits) ||
          std::any_of(markers.begin(), markers.end(), hits))
        continue;
      taken.push_back(s);
      out[i] = {true, s.x, s.y};
      break;
    }
  }
  return out;
}
