#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Lays a PNG out over the chat panel. Plain C++ (no Unity), so the native
// tests can check it; TextureLibrary turns the result into a sprite.
namespace StandaloneStreamChat::UI::PanelTexture {
    /// How a texture covers the panel.
    enum class Fit {
        Stretch = 0,  // the whole texture, stretched to the panel
        Tile = 1,     // repeated at Size, centred on the panel
        Frame = 2,    // corners kept at Size / 3, edges and middle stretched
    };
    inline constexpr std::array<std::string_view, 3> FitNames = {"Stretch", "Tile", "Frame"};
    /// The Fit for a saved value; anything unknown is Stretch.
    Fit FitFrom(int value);

    /// RGBA, straight alpha, bottom row first (Unity's order).
    struct Image {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> rgba;
        bool Empty() const { return width <= 0 || height <= 0 || rgba.size() < static_cast<size_t>(width) * height * 4; }
    };

    struct Layout {
        float width = 0.0f;  // the panel, in panel units
        float height = 0.0f;
        float cornerRadius = 0.0f;  // the backdrop's rounding, cut out of the texture too
        Fit fit = Fit::Stretch;
        float size = 0.0f;  // how wide one whole texture draws, for Tile and Frame
        float strength = 1.0f;  // alpha multiplier baked in, so faint art can be made more solid
        bool operator==(Layout const&) const = default;
    };

    /// Composed at up to this many pixels per panel unit, and never more than
    /// MaxComposeSide pixels on the longest side.
    inline constexpr float MaxPixelsPerUnit = 6.0f;
    inline constexpr int MaxComposeSide = 768;
    float PixelsPerUnit(float width, float height);

    /// The texture laid out over a panel of `layout`, at PixelsPerUnit, with
    /// the panel's rounded corners cut out. Empty if either input is.
    Image Compose(Image const& source, Layout const& layout);

    /// `source` fitted into a `size` square, centred, aspect kept; over an
    /// opaque `backdrop` colour if given, else over transparency.
    Image Thumbnail(Image const& source, int size, std::optional<std::array<uint8_t, 3>> backdrop = std::nullopt);

    /// Width and height from a PNG's header; nothing if it isn't a PNG.
    std::optional<std::pair<int, int>> PngSize(std::span<unsigned char const> bytes);

    std::string DisplayName(std::string_view stem);

    inline constexpr int MaxSide = 2048;
    inline constexpr std::uintmax_t MaxFileBytes = 16u << 20;
    inline constexpr size_t MaxCustom = 64;
    /// Only regular PNG files directly in the player's Textures directory.
    std::vector<std::string> CustomNames(std::filesystem::path const& folder, std::error_code& error);
    std::vector<unsigned char> ReadCustom(std::filesystem::path const& folder, std::string const& name);
}
