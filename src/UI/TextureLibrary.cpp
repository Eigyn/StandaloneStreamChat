#include "UI/TextureLibrary.hpp"
#include "Compat.hpp"
#include "logging.hpp"
#include "UI/RichText.hpp"

#include "scotland2/shared/modloader.h"

#include "System/IntPtr.hpp"
#include "UnityEngine/Color32.hpp"
#include "UnityEngine/HideFlags.hpp"
#include "UnityEngine/ImageConversion.hpp"
#include "UnityEngine/Rect.hpp"
#include "UnityEngine/SpriteMeshType.hpp"
#include "UnityEngine/Texture2D.hpp"
#include "UnityEngine/TextureFormat.hpp"
#include "UnityEngine/TextureWrapMode.hpp"
#include "UnityEngine/Vector2.hpp"
#include "UnityEngine/Vector4.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <span>
#include <string_view>

namespace {
    struct BuiltInTexture {
        std::string_view stem;
        std::span<unsigned char const> png;
    };

    // BuiltInTextures: every PNG in assets/textures (cmake/EmbedAssets.cmake).
#include "embedded/textures.inc"
}

namespace StandaloneStreamChat::UI::TextureLibrary {
    namespace {
        using PanelTexture::Image;

        constexpr std::string_view BuiltInPrefix = "builtin:";
        constexpr std::string_view CustomPrefix = "custom:";
        using PanelTexture::MaxSide;
        // Drawn over the dark swatch so faint, light art shows in the list.
        constexpr int ThumbnailSize = 128;
        constexpr std::array<uint8_t, 3> ThumbnailBackdrop = {24, 20, 32};

        // A texture and the sprite over it, remade when the size changes. The GC
        // doesn't scan the mod's memory, so it could free plain pointers held here.
        struct Uploaded {
            SafeUnityPtr<UnityEngine::Texture2D*> texture;
            SafeUnityPtr<UnityEngine::Sprite*> sprite;

            UnityEngine::Sprite* Sprite() { return sprite ? sprite.ptr() : nullptr; }
            void Destroy() {
                if (sprite)
                    UnityEngine::Object::Destroy(sprite.ptr());
                if (texture)
                    UnityEngine::Object::Destroy(texture.ptr());
                sprite.clear();
                texture.clear();
            }
        };

        struct Thumb {
            Uploaded image;
            bool failed = false;
        };

        // What the panel shows now.
        struct Panel {
            std::string id;
            std::optional<Image> source;  // nullopt once it failed to load
            std::optional<PanelTexture::Layout> layout;  // what `image` was composed for
            Uploaded image;

            // Keeps the texture objects; the next PanelSprite loads into them.
            void Forget() {
                id.clear();
                source.reset();
                layout.reset();
            }
        };

        std::vector<Entry> entries;
        bool scanned = false;
        // Never destroyed: the loader unloads the mod after il2cpp has shut down,
        // when freeing the handles in them would crash.
        auto& thumbnails = *new std::map<std::string, Thumb>;
        auto& panel = *new Panel;

        // Unity's PNG decoder, into plain pixels.
        std::optional<Image> Decode(std::span<unsigned char const> png, std::string const& id) {
            auto size = PanelTexture::PngSize(png);
            if (!size) {
                WARNING("Texture {} is not a PNG", id);
                return std::nullopt;
            }
            if (size->first > MaxSide || size->second > MaxSide) {
                WARNING("Texture {} is {}x{}; the largest allowed is {}x{}", id, size->first, size->second, MaxSide, MaxSide);
                return std::nullopt;
            }
            ArrayW<uint8_t> data(png.size());
            std::copy(png.begin(), png.end(), data.begin());
            auto decode = UnityEngine::Texture2D::New_ctor(2, 2, UnityEngine::TextureFormat::RGBA32, false);
            std::optional<Image> image;
            if (UnityEngine::ImageConversion::LoadImage(decode, data) &&
                decode->get_width() == size->first && decode->get_height() == size->second) {
                int width = decode->get_width(), height = decode->get_height();
                auto pixels = decode->GetPixels32();
                static_assert(sizeof(UnityEngine::Color32) == 4);
                size_t count = static_cast<size_t>(width) * height;
                if (pixels && pixels.size() >= count) {
                    auto bytes = reinterpret_cast<uint8_t const*>(pixels.begin());
                    image = Image{width, height, std::vector<uint8_t>(bytes, bytes + count * 4)};
                }
            }
            UnityEngine::Object::Destroy(decode);
            if (!image)
                WARNING("Texture {} could not be decoded", id);
            return image;
        }

        std::optional<Image> Load(std::string const& id) {
            if (id.starts_with(BuiltInPrefix)) {
                auto stem = std::string_view(id).substr(BuiltInPrefix.size());
                for (auto const& texture : BuiltInTextures) {
                    if (texture.stem == stem)
                        return Decode(texture.png, id);
                }
                WARNING("Texture {} is not built in", id);
                return std::nullopt;
            }
            if (id.starts_with(CustomPrefix)) {
                auto bytes = PanelTexture::ReadCustom(CustomFolder(), id.substr(CustomPrefix.size()));
                if (!bytes.empty())
                    return Decode(bytes, id);
                WARNING("Cannot read panel texture {} (expected a PNG up to 16 MiB)", id);
                return std::nullopt;
            }
            WARNING("Texture {} is not a built-in or custom texture", id);
            return std::nullopt;
        }

        UnityEngine::Sprite* Upload(Image const& image, Uploaded& into) {
            if (image.Empty())
                return nullptr;
            if (!into.texture || into.texture->get_width() != image.width || into.texture->get_height() != image.height) {
                into.Destroy();
                into.texture = UnityEngine::Texture2D::New_ctor(image.width, image.height, UnityEngine::TextureFormat::RGBA32, false);
                into.texture->set_wrapMode(UnityEngine::TextureWrapMode::Clamp);
                into.texture->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
            }
            // Kept readable, so the next layout can be written into the same texture.
            into.texture->LoadRawTextureData(System::IntPtr(const_cast<uint8_t*>(image.rgba.data())), static_cast<int>(image.rgba.size()));
            into.texture->Apply(false, false);
            if (!into.sprite) {
                auto sprite = UnityEngine::Sprite::Create(into.texture.ptr(), UnityEngine::Rect(0.0f, 0.0f, image.width, image.height),
                                                          UnityEngine::Vector2(0.5f, 0.5f), 100.0f, 0, UnityEngine::SpriteMeshType::FullRect,
                                                          UnityEngine::Vector4(0.0f, 0.0f, 0.0f, 0.0f));
                if (!sprite)
                    return nullptr;
                into.sprite = sprite.ptr();
                into.sprite->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
            }
            return into.Sprite();
        }

        void Scan() {
            scanned = true;
            entries.clear();
            // One size of each ships (512x512), so the size stays out of the label.
            for (auto const& texture : BuiltInTextures)
                entries.push_back({std::string(BuiltInPrefix) + std::string(texture.stem), PanelTexture::DisplayName(texture.stem), "Built in"});

            auto folder = CustomFolder();
            std::error_code ec;
            EnsureFolder();
            auto names = PanelTexture::CustomNames(folder, ec);
            if (ec)
                WARNING("Could not list custom textures in {}: {}", folder.string(), ec.message());
            for (auto const& name : names)
                entries.push_back({std::string(CustomPrefix) + name, Escape(std::filesystem::path(name).stem().string()), "Your PNG"});
            INFO("Panel textures: {} built in, {} in {}", BuiltInTextures.size(), names.size(), folder.string());
        }
    }

    std::vector<Entry> const& Entries() {
        if (!scanned)
            Scan();
        return entries;
    }

    void Rescan() {
        for (auto& [id, thumb] : thumbnails)
            thumb.image.Destroy();
        thumbnails.clear();
        panel.Forget();
        Scan();
    }

    // ModData, where players already put songs and mod files, not the game's
    // Android/data folder (get_external_dir), which needs extra access to reach.
    std::filesystem::path CustomFolder() {
        return std::filesystem::path("/sdcard/ModData") / modloader::get_application_id() / "Mods" / MOD_ID / "Textures";
    }

    void EnsureFolder() {
        std::error_code ec;
        auto folder = CustomFolder();
        std::filesystem::create_directories(folder, ec);
        if (ec)
            WARNING("Could not create {}: {}", folder.string(), ec.message());
    }

    bool PreviewReady(std::string const& id) {
        auto it = thumbnails.find(id);
        return it != thumbnails.end() && (it->second.failed || (it->second.image.sprite && it->second.image.texture));
    }

    UnityEngine::Sprite* Thumbnail(std::string const& id) {
        auto& thumb = thumbnails[id];
        if ((thumb.image.sprite && thumb.image.texture) || thumb.failed)
            return thumb.image.Sprite();
        std::optional<Image> decoded;
        if (panel.id != id)
            decoded = Load(id);
        auto const& source = panel.id == id ? panel.source : decoded;
        auto sprite = source ? Upload(PanelTexture::Thumbnail(*source, ThumbnailSize, ThumbnailBackdrop), thumb.image) : nullptr;
        thumb.failed = !sprite;
        return sprite;
    }

    UnityEngine::Sprite* PanelSprite(std::string const& id, PanelTexture::Layout const& layout) {
        if (id.empty()) {
            panel.image.Destroy();
            panel.Forget();
            return nullptr;
        }
        if (id != panel.id) {
            panel.id = id;
            panel.source.reset();
            panel.source = Load(id);
            panel.layout.reset();
            if (panel.source)
                INFO("Panel texture {} ({}x{})", id, panel.source->width, panel.source->height);
        }
        if (!panel.source) {
            panel.image.Destroy();
            return nullptr;
        }
        if (panel.layout != layout || !panel.image.sprite || !panel.image.texture) {
            if (!Upload(PanelTexture::Compose(*panel.source, layout), panel.image))
                return nullptr;
            panel.layout = layout;
        }
        return panel.image.Sprite();
    }
}
