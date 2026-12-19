#include "bstts/panel_icons.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bstts {
namespace {

// Draws within one icon cell, using top-down coordinates that are easier to think in.
class Canvas {
 public:
  Canvas(std::uint8_t* atlas, int cell) noexcept : atlas_(atlas), originX_(cell * kPanelIconStride) {}

  void pixel(int x, int y) noexcept {
    if (x < 0 || y < 0 || x >= kPanelIconSize || y >= kPanelIconSize) return;
    const int row = kPanelIconSize - 1 - y;
    std::uint8_t* p = atlas_ + 4 * (static_cast<std::size_t>(row) * kPanelAtlasWidth + originX_ + x);
    p[0] = p[1] = p[2] = p[3] = 255;
  }

  void rect(int x0, int y0, int x1, int y1) noexcept {
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) pixel(x, y);
    }
  }

  void triangle(float ax, float ay, float bx, float by, float cx, float cy) noexcept {
    const auto edge = [](float px, float py, float qx, float qy, float rx, float ry) {
      return (qx - px) * (ry - py) - (qy - py) * (rx - px);
    };
    for (int y = 0; y < kPanelIconSize; ++y) {
      for (int x = 0; x < kPanelIconSize; ++x) {
        const float px = static_cast<float>(x) + 0.5f;
        const float py = static_cast<float>(y) + 0.5f;
        const float e0 = edge(ax, ay, bx, by, px, py);
        const float e1 = edge(bx, by, cx, cy, px, py);
        const float e2 = edge(cx, cy, ax, ay, px, py);
        if ((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0)) pixel(x, y);
      }
    }
  }

  void ring(float cx, float cy, float outer, float inner) noexcept {
    for (int y = 0; y < kPanelIconSize; ++y) {
      for (int x = 0; x < kPanelIconSize; ++x) {
        const float dx = static_cast<float>(x) + 0.5f - cx;
        const float dy = static_cast<float>(y) + 0.5f - cy;
        const float distance = std::sqrt(dx * dx + dy * dy);
        if (distance <= outer && distance >= inner) pixel(x, y);
      }
    }
  }

  void roundedRect(float radius) noexcept {
    const float size = static_cast<float>(kPanelIconSize);
    for (int y = 0; y < kPanelIconSize; ++y) {
      for (int x = 0; x < kPanelIconSize; ++x) {
        const float px = static_cast<float>(x) + 0.5f;
        const float py = static_cast<float>(y) + 0.5f;
        // Distance past the inner rectangle whose corners are the arc centers.
        const float dx = std::max({radius - px, px - (size - radius), 0.0f});
        const float dy = std::max({radius - py, py - (size - radius), 0.0f});
        if (dx * dx + dy * dy <= radius * radius) pixel(x, y);
      }
    }
  }

  void line(float ax, float ay, float bx, float by, float halfWidth) noexcept {
    const float dx = bx - ax;
    const float dy = by - ay;
    const float lengthSquared = dx * dx + dy * dy;
    for (int y = 0; y < kPanelIconSize; ++y) {
      for (int x = 0; x < kPanelIconSize; ++x) {
        const float px = static_cast<float>(x) + 0.5f - ax;
        const float py = static_cast<float>(y) + 0.5f - ay;
        const float t = std::clamp((px * dx + py * dy) / lengthSquared, 0.0f, 1.0f);
        const float ex = px - t * dx;
        const float ey = py - t * dy;
        if (ex * ex + ey * ey <= halfWidth * halfWidth) pixel(x, y);
      }
    }
  }

 private:
  std::uint8_t* atlas_;
  int originX_;
};

void drawSpeakerBody(Canvas& c) noexcept {
  c.rect(4, 12, 9, 19);
  c.triangle(9.0f, 12.0f, 17.0f, 5.0f, 17.0f, 27.0f);
  c.triangle(9.0f, 12.0f, 9.0f, 20.0f, 17.0f, 27.0f);
}

void drawIcon(Canvas& c, PanelIcon icon) noexcept {
  switch (icon) {
    case PanelIcon::Play:
      c.triangle(9.0f, 5.0f, 9.0f, 27.0f, 26.0f, 16.0f);
      break;
    case PanelIcon::Pause:
      c.rect(8, 6, 13, 25);
      c.rect(18, 6, 23, 25);
      break;
    case PanelIcon::Speaker:
      drawSpeakerBody(c);
      c.rect(20, 12, 21, 19);
      c.rect(24, 9, 25, 22);
      c.rect(28, 6, 29, 25);
      break;
    case PanelIcon::SpeakerMuted:
      drawSpeakerBody(c);
      c.line(20.0f, 11.0f, 29.0f, 21.0f, 1.3f);
      c.line(29.0f, 11.0f, 20.0f, 21.0f, 1.3f);
      break;
    case PanelIcon::Skip:
      c.triangle(5.0f, 5.0f, 5.0f, 27.0f, 20.0f, 16.0f);
      c.rect(22, 5, 26, 26);
      break;
    case PanelIcon::StateSpeaking:
      c.ring(16.0f, 16.0f, 12.0f, 0.0f);
      break;
    case PanelIcon::StatePaused:
      c.ring(16.0f, 16.0f, 12.0f, 9.5f);
      c.rect(12, 10, 14, 21);
      c.rect(17, 10, 19, 21);
      break;
    case PanelIcon::StateMuted:
      c.line(6.0f, 6.0f, 26.0f, 26.0f, 2.2f);
      c.line(26.0f, 6.0f, 6.0f, 26.0f, 2.2f);
      break;
    case PanelIcon::StateWaiting:
      c.triangle(7.0f, 5.0f, 25.0f, 5.0f, 16.0f, 16.0f);
      c.triangle(7.0f, 27.0f, 25.0f, 27.0f, 16.0f, 16.0f);
      break;
    case PanelIcon::StateIdle:
      c.ring(16.0f, 16.0f, 12.0f, 9.5f);
      break;
    case PanelIcon::Grip:
      for (const int y : {5, 14, 23}) {
        c.rect(9, y, 13, y + 4);
        c.rect(18, y, 22, y + 4);
      }
      break;
    case PanelIcon::Settings: {
      // A gear: a ring with eight teeth.
      c.ring(16.0f, 16.0f, 9.5f, 4.5f);
      constexpr float kToothStep = 3.14159265f / 4.0f;
      for (int tooth = 0; tooth < 8; ++tooth) {
        const float dx = std::cos(static_cast<float>(tooth) * kToothStep);
        const float dy = std::sin(static_cast<float>(tooth) * kToothStep);
        c.line(16.0f + dx * 8.0f, 16.0f + dy * 8.0f, 16.0f + dx * 13.0f, 16.0f + dy * 13.0f, 2.0f);
      }
      break;
    }
    case PanelIcon::PanelBackground:
      c.roundedRect(8.0f);
      break;
    case PanelIcon::Count_:
      break;
  }
}

}  // namespace

void drawPanelIconAtlas(std::uint8_t* out) noexcept {
  std::memset(out, 0, kPanelAtlasBytes);
  for (int cell = 0; cell < kPanelIconCount; ++cell) {
    Canvas canvas(out, cell);
    drawIcon(canvas, static_cast<PanelIcon>(cell));
  }
}

}  // namespace bstts
