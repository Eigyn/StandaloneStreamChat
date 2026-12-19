#include <cstring>
#include <vector>

#include "bstts/panel_icons.hpp"
#include "test_harness.hpp"

using namespace bstts;

namespace {

// Copies one icon cell out of the atlas.
std::vector<std::uint8_t> cellOf(const std::vector<std::uint8_t>& atlas, int cell) {
  std::vector<std::uint8_t> out;
  out.reserve(kPanelIconSize * kPanelIconSize * 4);
  for (int y = 0; y < kPanelIconSize; ++y) {
    const std::size_t offset = 4 * (static_cast<std::size_t>(y) * kPanelAtlasWidth + cell * kPanelIconStride);
    out.insert(out.end(), atlas.begin() + static_cast<std::ptrdiff_t>(offset),
               atlas.begin() + static_cast<std::ptrdiff_t>(offset + kPanelIconSize * 4));
  }
  return out;
}

std::vector<std::uint8_t> drawn() {
  std::vector<std::uint8_t> atlas(kPanelAtlasBytes);
  drawPanelIconAtlas(atlas.data());
  return atlas;
}

}  // namespace

TEST(icons_background_is_a_rounded_rectangle_that_can_be_sliced) {
  const auto pixels = cellOf(drawn(), static_cast<int>(PanelIcon::PanelBackground));
  const auto alphaAt = [&](int x, int y) {
    return int{pixels[4 * (static_cast<std::size_t>(y) * kPanelIconSize + x) + 3]};
  };
  const int last = kPanelIconSize - 1;
  // Each corner is cut away.
  CHECK_EQ(alphaAt(0, 0), 0);
  CHECK_EQ(alphaAt(last, 0), 0);
  CHECK_EQ(alphaAt(0, last), 0);
  CHECK_EQ(alphaAt(last, last), 0);
  // Each edge reaches the boundary, away from the corners.
  CHECK_EQ(alphaAt(16, 0), 255);
  CHECK_EQ(alphaAt(16, last), 255);
  CHECK_EQ(alphaAt(0, 16), 255);
  CHECK_EQ(alphaAt(last, 16), 255);
  // Slicing stretches only the middle, so it must be solid and the border must cover the arcs.
  for (int y = kPanelBackgroundBorder; y <= last - kPanelBackgroundBorder; ++y) {
    for (int x = kPanelBackgroundBorder; x <= last - kPanelBackgroundBorder; ++x) {
      CHECK_EQ(alphaAt(x, y), 255);
    }
  }
  CHECK_EQ(alphaAt(kPanelBackgroundBorder, 0), 255);
  CHECK_EQ(alphaAt(0, kPanelBackgroundBorder), 255);
}

TEST(icons_every_cell_has_a_shape_with_a_clear_margin_of_empty_space) {
  const auto atlas = drawn();
  for (int cell = 0; cell < kPanelIconCount; ++cell) {
    if (cell == static_cast<int>(PanelIcon::PanelBackground)) continue;  // Fills its cell.
    const auto pixels = cellOf(atlas, cell);
    std::size_t opaque = 0;
    for (std::size_t i = 3; i < pixels.size(); i += 4) {
      CHECK(pixels[i] == 0 || pixels[i] == 255);
      if (pixels[i] == 255) ++opaque;
    }
    const std::size_t total = kPanelIconSize * kPanelIconSize;
    CHECK(opaque > total / 10);
    CHECK(opaque < total * 9 / 10);
  }
}

TEST(icons_do_not_show_at_the_edge_of_their_neighbors) {
  const auto atlas = drawn();
  for (int cell = 1; cell < kPanelIconCount; ++cell) {
    for (int y = 0; y < kPanelAtlasHeight; ++y) {
      const int previousEnd = (cell - 1) * kPanelIconStride + kPanelIconSize;
      CHECK_EQ(int{atlas[4 * (static_cast<std::size_t>(y) * kPanelAtlasWidth + previousEnd) + 3]}, 0);
    }
  }
}

TEST(icons_are_all_distinct_shapes) {
  const auto atlas = drawn();
  for (int a = 0; a < kPanelIconCount; ++a) {
    for (int b = a + 1; b < kPanelIconCount; ++b) CHECK(cellOf(atlas, a) != cellOf(atlas, b));
  }
}

