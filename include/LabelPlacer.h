/******************************************************************************
 * mayara_pi - where the PPI's target labels go, so they don't pile up.
 *
 * In a harbour the AIS targets sit a few pixels apart and every label drawn
 * beside its ship lands on its neighbours' until none can be read. Labels are
 * placed one at a time, most important first; each tries a few spots around
 * its ship and takes the first that overlaps neither a label already placed
 * nor any ship's marker. One that finds no room is left out: an unlabelled
 * ship is better than an unreadable heap of labels.
 *
 * Free of wx, so it is unit tested.
 *****************************************************************************/
#ifndef MAYARA_LABEL_PLACER_H_
#define MAYARA_LABEL_PLACER_H_

#include <vector>

struct LabelBox {
  int x = 0, y = 0, w = 0, h = 0;  // top-left and size, in pixels
  bool Overlaps(const LabelBox& o) const {
    return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h;
  }
};

struct LabelRequest {
  int ax = 0, ay = 0;  // the ship's marker centre
  int w = 0, h = 0;    // the label's size
  // Lower goes first: it gets the better spot, and is the last to be dropped.
  double priority = 0;
  // What the marker covers, when it reaches further than marker_r: a ship's
  // marker is long along its course. Empty takes the marker_r square.
  LabelBox marker;
};

struct LabelPlacement {
  bool placed = false;
  int x = 0, y = 0;  // top-left, when placed
};

// One placement per request, in the same order. `gap` is the clearance
// between a marker's centre and its label, at least, and always clear of the
// marker itself; `marker_r` is the half-size of the square a marker without
// its own box is taken to occupy.
std::vector<LabelPlacement> PlaceLabels(const std::vector<LabelRequest>& reqs,
                                        int gap, int marker_r);

#endif  // MAYARA_LABEL_PLACER_H_
