#include "UI/PanelTexture.hpp"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstring>
#include <fstream>
#include <utf8.h>

namespace StandaloneStreamChat::UI::PanelTexture {
    namespace {
        // One mip level, premultiplied so filtering doesn't pull the colour
        // of transparent pixels into the edges of what's drawn.
        struct Level {
            int width = 0;
            int height = 0;
            std::vector<uint8_t> rgba;
        };

        using Texel = std::array<float, 4>;  // premultiplied, 0..255

        std::vector<Level> MipChain(Image const& source) {
            std::vector<Level> levels;
            Level base{source.width, source.height, {}};
            base.rgba.assign(source.rgba.begin(), source.rgba.begin() + static_cast<ptrdiff_t>(source.width) * source.height * 4);
            for (size_t i = 0; i < base.rgba.size(); i += 4) {
                unsigned alpha = base.rgba[i + 3];
                for (size_t c = 0; c < 3; c++)
                    base.rgba[i + c] = static_cast<uint8_t>((base.rgba[i + c] * alpha + 127) / 255);
            }
            levels.push_back(std::move(base));
            while (levels.back().width > 1 || levels.back().height > 1) {
                Level next;
                {
                    Level const& above = levels.back();
                    next.width = std::max(1, above.width / 2);
                    next.height = std::max(1, above.height / 2);
                    next.rgba.resize(static_cast<size_t>(next.width) * next.height * 4);
                    // Include the last row/column of odd-sized images in the last box.
                    for (int y = 0; y < next.height; y++) {
                        int bottom = y * 2, top = y + 1 == next.height ? above.height : bottom + 2;
                        for (int x = 0; x < next.width; x++) {
                            int left = x * 2, right = x + 1 == next.width ? above.width : left + 2;
                            unsigned count = (right - left) * (top - bottom);
                            unsigned sum[4]{};
                            for (int sy = bottom; sy < top; ++sy) {
                                for (int sx = left; sx < right; ++sx) {
                                    auto pixel = &above.rgba[(static_cast<size_t>(sy) * above.width + sx) * 4];
                                    for (int c = 0; c < 4; ++c)
                                        sum[c] += pixel[c];
                                }
                            }
                            for (int c = 0; c < 4; ++c)
                                next.rgba[(static_cast<size_t>(y) * next.width + x) * 4 + c] = static_cast<uint8_t>((sum[c] + count / 2) / count);
                        }
                    }
                }
                levels.push_back(std::move(next));
            }
            return levels;
        }

        // The level whose pixels are about one output pixel across.
        Level const& LevelFor(std::vector<Level> const& levels, float sourcePerOutput) {
            int index = sourcePerOutput > 1.0f ? static_cast<int>(std::floor(std::log2(sourcePerOutput))) : 0;
            return levels[std::clamp(index, 0, static_cast<int>(levels.size()) - 1)];
        }

        // Bilinear, at (x, y) in `level` pixels (texel centres at +0.5).
        Texel Sample(Level const& level, float x, float y, bool wrap) {
            float fx = x - 0.5f, fy = y - 0.5f;
            int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
            float tx = fx - x0, ty = fy - y0;
            auto texel = [&](int px, int py) {
                if (wrap) {
                    px %= level.width;
                    py %= level.height;
                    if (px < 0)
                        px += level.width;
                    if (py < 0)
                        py += level.height;
                } else {
                    px = std::clamp(px, 0, level.width - 1);
                    py = std::clamp(py, 0, level.height - 1);
                }
                return &level.rgba[(static_cast<size_t>(py) * level.width + px) * 4];
            };
            auto a = texel(x0, y0), b = texel(x0 + 1, y0), c = texel(x0, y0 + 1), d = texel(x0 + 1, y0 + 1);
            Texel out;
            for (int i = 0; i < 4; i++) {
                float bottom = a[i] + (b[i] - a[i]) * tx;
                float top = c[i] + (d[i] - c[i]) * tx;
                out[i] = bottom + (top - bottom) * ty;
            }
            return out;
        }

        // Where a panel point falls in the texture along one axis, in source
        // pixels, and how many source pixels one output pixel spans there.
        struct Mapped {
            float at;
            float span;
        };

        Mapped MapAxis(float u, float panel, float source, Fit fit, float whole, float pixelsPerUnit) {
            switch (fit) {
                case Fit::Tile: {
                    float offset = u - panel * 0.5f + whole * 0.5f;  // one tile centred on the panel
                    float local = offset - std::floor(offset / whole) * whole;
                    return {local / whole * source, source / (whole * pixelsPerUnit)};
                }
                case Fit::Frame: {
                    float border = std::min(whole / 3.0f, panel * 0.5f);
                    float sourceBorder = source / 3.0f;
                    float borderSpan = sourceBorder / (border * pixelsPerUnit);
                    if (u < border)
                        return {u / border * sourceBorder, borderSpan};
                    if (u >= panel - border)
                        return {source - (panel - u) / border * sourceBorder, borderSpan};
                    float middle = panel - 2.0f * border;
                    return {sourceBorder + (u - border) / middle * (source - 2.0f * sourceBorder), (source - 2.0f * sourceBorder) / (middle * pixelsPerUnit)};
                }
                case Fit::Stretch:
                    break;
            }
            return {u / panel * source, source / (panel * pixelsPerUnit)};
        }

        // How much of the pixel centred at (x, y) is inside a w x h rectangle
        // with corners of radius r; the same shape Icons::RoundedPanel draws.
        float Coverage(float x, float y, float w, float h, float r) {
            if (r <= 0.0f)
                return 1.0f;
            float dx = std::max({r - x, 0.0f, x - (w - r)});
            float dy = std::max({r - y, 0.0f, y - (h - r)});
            return std::clamp(r - std::hypot(dx, dy) + 0.5f, 0.0f, 1.0f);
        }

        void Store(Image& image, int x, int y, Texel const& texel, float coverage, float strength = 1.0f) {
            auto pixel = &image.rgba[(static_cast<size_t>(y) * image.width + x) * 4];
            float alpha = texel[3];
            if (alpha <= 0.0f || coverage <= 0.0f) {
                std::fill(pixel, pixel + 4, 0);
                return;
            }
            for (int c = 0; c < 3; c++)
                pixel[c] = static_cast<uint8_t>(std::clamp(texel[c] * 255.0f / alpha, 0.0f, 255.0f) + 0.5f);
            pixel[3] = static_cast<uint8_t>(std::min(alpha * strength, 255.0f) * coverage + 0.5f);
        }
    }

    Fit FitFrom(int value) {
        switch (value) {
            case static_cast<int>(Fit::Tile):
                return Fit::Tile;
            case static_cast<int>(Fit::Frame):
                return Fit::Frame;
            default:
                return Fit::Stretch;
        }
    }

    float PixelsPerUnit(float width, float height) {
        float longest = std::max({width, height, 1.0f});
        return std::min(MaxPixelsPerUnit, static_cast<float>(MaxComposeSide) / longest);
    }

    Image Compose(Image const& source, Layout const& layout) {
        if (source.Empty() || !(layout.width > 0.0f) || !(layout.height > 0.0f) || !std::isfinite(layout.width) ||
            !std::isfinite(layout.height) || !std::isfinite(layout.size) || !std::isfinite(layout.strength))
            return {};
        float pixelsPerUnit = PixelsPerUnit(layout.width, layout.height);
        int width = std::max(1, static_cast<int>(std::lround(layout.width * pixelsPerUnit)));
        int height = std::max(1, static_cast<int>(std::lround(layout.height * pixelsPerUnit)));
        auto levels = MipChain(source);
        float wholeWidth = std::max(1.0f, layout.size);
        // Scale an oversized frame uniformly instead of collapsing the middle slice.
        if (layout.fit == Fit::Frame)
            wholeWidth = std::min({wholeWidth, layout.width, layout.height * source.width / source.height});
        float wholeHeight = wholeWidth * source.height / source.width;
        float radius = std::min(std::max(0.0f, layout.cornerRadius) * pixelsPerUnit, std::min(width, height) * 0.5f);
        float strength = std::max(0.0f, layout.strength);
        bool wrap = layout.fit == Fit::Tile;

        Image out{width, height, std::vector<uint8_t>(static_cast<size_t>(width) * height * 4)};
        std::vector<Mapped> columns(width);
        for (int x = 0; x < width; ++x)
            columns[x] = MapAxis((x + 0.5f) * layout.width / width, layout.width, static_cast<float>(source.width), layout.fit, wholeWidth, pixelsPerUnit);
        for (int y = 0; y < height; y++) {
            auto row = MapAxis((y + 0.5f) * layout.height / height, layout.height, static_cast<float>(source.height), layout.fit, wholeHeight, pixelsPerUnit);
            for (int x = 0; x < width; x++) {
                auto column = columns[x];
                auto const& level = LevelFor(levels, std::max(column.span, row.span));
                auto texel = Sample(level, column.at * level.width / source.width, row.at * level.height / source.height, wrap);
                Store(out, x, y, texel, Coverage(x + 0.5f, y + 0.5f, static_cast<float>(width), static_cast<float>(height), radius), strength);
            }
        }
        return out;
    }

    Image Thumbnail(Image const& source, int size, std::optional<std::array<uint8_t, 3>> backdrop) {
        if (source.Empty() || size <= 0)
            return {};
        float scale = static_cast<float>(size) / std::max(source.width, source.height);
        int width = std::clamp(static_cast<int>(std::lround(source.width * scale)), 1, size);
        int height = std::clamp(static_cast<int>(std::lround(source.height * scale)), 1, size);
        int left = (size - width) / 2, bottom = (size - height) / 2;
        auto levels = MipChain(source);
        auto const& level = LevelFor(levels, 1.0f / scale);
        Image out{size, size, std::vector<uint8_t>(static_cast<size_t>(size) * size * 4)};
        if (backdrop) {
            for (size_t i = 0; i < out.rgba.size(); i += 4) {
                std::copy(backdrop->begin(), backdrop->end(), out.rgba.begin() + i);
                out.rgba[i + 3] = 255;
            }
        }
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
                float sx = (x + 0.5f) / scale, sy = (y + 0.5f) / scale;
                auto texel = Sample(level, sx * level.width / source.width, sy * level.height / source.height, false);
                if (!backdrop) {
                    Store(out, left + x, bottom + y, texel, 1.0f);
                    continue;
                }
                // Premultiplied texel over the opaque backdrop.
                auto pixel = &out.rgba[(static_cast<size_t>(bottom + y) * size + left + x) * 4];
                float keep = 1.0f - texel[3] / 255.0f;
                for (int c = 0; c < 3; c++)
                    pixel[c] = static_cast<uint8_t>(std::clamp(texel[c] + (*backdrop)[c] * keep, 0.0f, 255.0f) + 0.5f);
            }
        }
        return out;
    }

    std::optional<std::pair<int, int>> PngSize(std::span<unsigned char const> bytes) {
        static constexpr unsigned char Signature[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
        if (bytes.size() < 24 || !std::equal(std::begin(Signature), std::end(Signature), bytes.begin()) || std::memcmp(bytes.data() + 8, "\x00\x00\x00\x0dIHDR", 8) != 0)
            return std::nullopt;
        auto bigEndian = [&](size_t at) {
            return (static_cast<uint32_t>(bytes[at]) << 24) | (static_cast<uint32_t>(bytes[at + 1]) << 16) | (static_cast<uint32_t>(bytes[at + 2]) << 8) |
                   static_cast<uint32_t>(bytes[at + 3]);
        };
        uint32_t width = bigEndian(16), height = bigEndian(20);
        if (width == 0 || height == 0 || width > INT_MAX || height > INT_MAX)
            return std::nullopt;
        return std::pair{static_cast<int>(width), static_cast<int>(height)};
    }

    std::string DisplayName(std::string_view stem) {
        std::string name;
        bool wordStart = true;
        for (char c : stem) {
            if (c == '-' || c == '_' || c == ' ') {
                if (!name.empty() && name.back() != ' ')
                    name += ' ';
                wordStart = true;
                continue;
            }
            name += wordStart ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
            wordStart = false;
        }
        while (!name.empty() && name.back() == ' ')
            name.pop_back();
        return name;
    }

    namespace {
        bool RegularPng(std::filesystem::path const& path) {
            auto extension = path.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return std::tolower(c); });
            std::error_code ec;
            return extension == ".png" && std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec));
        }

        bool ByName(std::string const& a, std::string const& b) {
            auto different = std::mismatch(a.begin(), a.end(), b.begin(), b.end(),
                                           [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
            if (different.first == a.end() || different.second == b.end())
                return a.size() == b.size() ? a < b : a.size() < b.size();
            return std::tolower(static_cast<unsigned char>(*different.first)) < std::tolower(static_cast<unsigned char>(*different.second));
        }
    }

    std::vector<std::string> CustomNames(std::filesystem::path const& folder, std::error_code& error) {
        std::vector<std::string> names;
        for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
            if (!RegularPng(it->path()))
                continue;
            auto name = it->path().filename().string();
            if (!utf8::is_valid(name.begin(), name.end()) || name.find('\\') != name.npos)
                continue;
            // Bound the list even when the folder contains thousands of files.
            auto at = std::lower_bound(names.begin(), names.end(), name, ByName);
            if (names.size() < MaxCustom || at != names.end()) {
                names.insert(at, std::move(name));
                if (names.size() > MaxCustom)
                    names.pop_back();
            }
        }
        return names;
    }

    std::vector<unsigned char> ReadCustom(std::filesystem::path const& folder, std::string const& name) {
        if (name.empty() || name.find_first_of("/\\") != name.npos || name.find('\0') != name.npos)
            return {};
        auto path = folder / name;
        if (!RegularPng(path))
            return {};
        std::error_code ec;
        auto size = std::filesystem::file_size(path, ec);
        if (ec || size < 24 || size > MaxFileBytes)
            return {};
        std::ifstream file(path, std::ios::binary);
        if (!file)
            return {};
        std::vector<unsigned char> bytes(static_cast<size_t>(size));
        if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)))
            return {};
        return bytes;
    }
}
