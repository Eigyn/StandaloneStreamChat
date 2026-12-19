#pragma once

#include <cstddef>
#include <cstdint>

namespace bstts {

// The floating panel's icons, drawn in code as one small atlas. This needs no asset files
// or image decoding, and it satisfies the "one icon atlas, no text meshes" render budget.
// States use different shapes as well as colors, so they read without relying on color.
enum class PanelIcon : std::uint8_t {
  Play,
  Pause,
  Speaker,
  SpeakerMuted,
  Skip,
  StateSpeaking,
  StatePaused,
  StateMuted,
  StateWaiting,
  StateIdle,
  Grip,
  Settings,
  PanelBackground,  // A rounded rectangle, used as a sliced sprite behind everything else.
  Count_,
};

// The pixels at each edge of PanelBackground that must not stretch when it is sliced.
inline constexpr int kPanelBackgroundBorder = 10;

inline constexpr int kPanelIconSize = 32;
// From one icon to the next. Without the empty gap, smoothing would draw a line of the
// neighboring icon along an icon's edge.
inline constexpr int kPanelIconStride = kPanelIconSize + 2;
inline constexpr int kPanelIconCount = static_cast<int>(PanelIcon::Count_);
inline constexpr int kPanelAtlasWidth = kPanelIconStride * kPanelIconCount;
inline constexpr int kPanelAtlasHeight = kPanelIconSize;
inline constexpr std::size_t kPanelAtlasBytes =
    static_cast<std::size_t>(kPanelAtlasWidth) * kPanelAtlasHeight * 4;

// Fills out with RGBA32 pixels, white shapes on a transparent background, in Unity's
// bottom-up row order. out must hold kPanelAtlasBytes.
void drawPanelIconAtlas(std::uint8_t* out) noexcept;

}  // namespace bstts
