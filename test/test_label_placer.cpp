/******************************************************************************
 * mayara_pi tests - PPI target labels that don't pile up (src/LabelPlacer.cpp).
 *****************************************************************************/
#include <doctest/doctest.h>

#include "LabelPlacer.h"

TEST_SUITE("LabelPlacer") {

TEST_CASE("LabelPlacer: a lone ship's label goes below right of it") {
  const auto p = PlaceLabels({{100, 100, 40, 10, 0}}, 8, 5);
  REQUIRE(p.size() == 1);
  CHECK(p[0].placed);
  CHECK(p[0].x == 108);
  CHECK(p[0].y == 104);
}

TEST_CASE("LabelPlacer: placed labels never overlap each other or a marker") {
  // A harbour: twenty ships a few pixels apart.
  std::vector<LabelRequest> reqs;
  for (int i = 0; i < 20; ++i)
    reqs.push_back({100 + (i % 5) * 6, 100 + (i / 5) * 6, 40, 10,
                    static_cast<double>(i)});
  const auto p = PlaceLabels(reqs, 8, 5);
  REQUIRE(p.size() == reqs.size());
  std::vector<LabelBox> boxes;
  for (size_t i = 0; i < p.size(); ++i)
    if (p[i].placed) boxes.push_back({p[i].x, p[i].y, reqs[i].w, reqs[i].h});
  CHECK(!boxes.empty());
  CHECK(boxes.size() < reqs.size());  // not all of them fit
  for (size_t a = 0; a < boxes.size(); ++a) {
    for (size_t b = a + 1; b < boxes.size(); ++b)
      CHECK_FALSE(boxes[a].Overlaps(boxes[b]));
    for (const LabelRequest& r : reqs)
      CHECK_FALSE(boxes[a].Overlaps({r.ax - 5, r.ay - 5, 10, 10}));
  }
}

TEST_CASE("LabelPlacer: the more important label wins the contested spot") {
  // Two ships side by side with only room for one label between and around
  // them; the second is listed first but matters more.
  const std::vector<LabelRequest> reqs = {{100, 100, 200, 10, 5},
                                          {104, 100, 200, 10, 1}};
  const auto p = PlaceLabels(reqs, 8, 5);
  CHECK(p[1].placed);
  CHECK(p[1].x == 112);
  CHECK(p[1].y == 104);
  // The other one moved to a free side instead of on top.
  if (p[0].placed)
    CHECK_FALSE(LabelBox({p[0].x, p[0].y, 200, 10})
                    .Overlaps({p[1].x, p[1].y, 200, 10}));
}

TEST_CASE("LabelPlacer: an empty label takes no room") {
  const auto p = PlaceLabels({{100, 100, 0, 0, 0}, {100, 130, 40, 10, 1}}, 8, 5);
  CHECK_FALSE(p[0].placed);
  CHECK(p[1].placed);
}

TEST_CASE("LabelPlacer: a label clears its ship's long marker") {
  // The kite's nose reaches 11 px right and 7 px down of the centre: the
  // label goes past it rather than over it, still below right.
  LabelRequest r{100, 100, 40, 10, 0};
  r.marker = {95, 92, 17, 16};  // x 95..111, y 92..107
  const auto p = PlaceLabels({r}, 8, 5);
  REQUIRE(p[0].placed);
  CHECK(p[0].x == 112);
  CHECK(p[0].y == 104);
  CHECK_FALSE(LabelBox({p[0].x, p[0].y, 40, 10}).Overlaps(r.marker));
}

}  // TEST_SUITE
