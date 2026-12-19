#include "UI/Icons.hpp"
#include "Compat.hpp"

#include "bsml/shared/Helpers/utilities.hpp"

#include "System/IntPtr.hpp"
#include "UnityEngine/HideFlags.hpp"
#include "UnityEngine/Texture2D.hpp"
#include "UnityEngine/TextureFormat.hpp"
#include "UnityEngine/TextureWrapMode.hpp"
#include "UnityEngine/Rect.hpp"
#include "UnityEngine/SpriteMeshType.hpp"
#include "UnityEngine/Vector2.hpp"
#include "UnityEngine/Vector4.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace StandaloneStreamChat::UI::Icons {
    namespace {
        constexpr unsigned char LockPng[] = {
#include "embedded/icon-lock.png.inc"
        };
        constexpr unsigned char UnlockPng[] = {
#include "embedded/icon-unlock.png.inc"
        };
        constexpr unsigned char MoveFreePng[] = {
#include "embedded/icon-move-free.png.inc"
        };
        constexpr unsigned char MoveXPng[] = {
#include "embedded/icon-move-x.png.inc"
        };
        constexpr unsigned char MoveYPng[] = {
#include "embedded/icon-move-y.png.inc"
        };
        constexpr unsigned char MoveZPng[] = {
#include "embedded/icon-move-z.png.inc"
        };
        constexpr unsigned char TwitchPng[] = {
#include "embedded/icon-twitch.png.inc"
        };
        constexpr unsigned char YouTubePng[] = {
#include "embedded/icon-youtube.png.inc"
        };
        constexpr unsigned char KickPng[] = {
#include "embedded/kick-icon.png.inc"
        };
        constexpr unsigned char BroadcasterIconPng[] = {
#include "embedded/icon-broadcaster.png.inc"
        };
        constexpr unsigned char ModeratorIconPng[] = {
#include "embedded/icon-moderator.png.inc"
        };
        constexpr unsigned char AcceptPng[] = {
#include "embedded/accept.png.inc"
        };
        constexpr unsigned char DenyPng[] = {
#include "embedded/deny.png.inc"
        };
        constexpr unsigned char RequestsPng[] = {
#include "embedded/icon-requests.png.inc"
        };
        constexpr unsigned char RequestsUnreadPng[] = {
#include "embedded/icon-requests-notification.png.inc"
        };
        constexpr unsigned char ChatPng[] = {
#include "embedded/icon-chat.png.inc"
        };

        UnityEngine::Sprite* Load(std::span<unsigned char const> png) {
            ArrayW<uint8_t> bytes(png.size());
            std::copy(png.begin(), png.end(), bytes.begin());
            auto sprite = BSML::Utilities::LoadSpriteRaw(bytes);
            sprite->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
            sprite->get_texture()->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
            return sprite;
        }

        // The GC doesn't scan the mod's memory, so it could free plain pointers kept
        // in statics. Every slot is allocated and never destroyed: the loader unloads
        // the mod after il2cpp has shut down, when freeing the handles would crash.
        using SpriteSlot = SafeUnityPtr<UnityEngine::Sprite*>;

        // Reloads if Unity destroyed the cached sprite anyway.
        UnityEngine::Sprite* Cached(SpriteSlot& slot, std::span<unsigned char const> png) {
            if (!slot)
                slot = Load(png);
            return slot.ptr();
        }

        // A white `size`-square texture whose alpha at each pixel centre is
        // `coverage(x, y)` (y up), clamped to 0..1.
        template <typename Coverage>
        UnityEngine::Texture2D* DrawTexture(int size, Coverage coverage) {
            std::vector<uint8_t> pixels(static_cast<size_t>(size) * size * 4, 255);
            for (int y = 0; y < size; y++) {
                for (int x = 0; x < size; x++) {
                    float alpha = std::clamp(coverage(x + 0.5f, y + 0.5f), 0.0f, 1.0f);
                    pixels[(static_cast<size_t>(y) * size + x) * 4 + 3] = static_cast<uint8_t>(alpha * 255.0f + 0.5f);
                }
            }
            auto texture = UnityEngine::Texture2D::New_ctor(size, size, UnityEngine::TextureFormat::RGBA32, false);
            texture->set_wrapMode(UnityEngine::TextureWrapMode::Clamp);
            texture->LoadRawTextureData(System::IntPtr(pixels.data()), static_cast<int>(pixels.size()));
            texture->Apply(false, true);
            texture->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
            return texture;
        }

        // A rounded square to slice, so only its corners keep their shape.
        constexpr int Corner = 32;
        constexpr int RoundedSize = Corner * 2 + 2;

        // How far a pixel is inside the rounded square's edge.
        float RoundedDepth(float x, float y) {
            float dx = std::max({Corner - x, 0.0f, x - (RoundedSize - Corner)});
            float dy = std::max({Corner - y, 0.0f, y - (RoundedSize - Corner)});
            return Corner - std::hypot(dx, dy);
        }

        // The corner's on-screen size comes from the sprite's pixels-per-unit: a sliced border
        // of Corner px spans Corner / (ppu / reference) units, so ppu = Corner * reference / radius.
        UnityEngine::Sprite* SliceRounded(UnityEngine::Texture2D* texture, float radius, float referencePixelsPerUnit) {
            auto sprite = UnityEngine::Sprite::Create(texture, UnityEngine::Rect(0.0f, 0.0f, RoundedSize, RoundedSize), UnityEngine::Vector2(0.5f, 0.5f),
                                                      Corner * referencePixelsPerUnit / radius, 0, UnityEngine::SpriteMeshType::FullRect,
                                                      UnityEngine::Vector4(Corner, Corner, Corner, Corner)).ptr();
            sprite->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
            return sprite;
        }

        template <typename Coverage>
        UnityEngine::Sprite* Draw(int size, Coverage coverage) {
            auto sprite = BSML::Utilities::LoadSpriteFromTexture(DrawTexture(size, coverage));
            sprite->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
            return sprite;
        }
    }

    UnityEngine::Sprite* Lock() {
        static auto& sprite = *new SpriteSlot;
        return Cached(sprite, LockPng);
    }

    UnityEngine::Sprite* Unlock() {
        static auto& sprite = *new SpriteSlot;
        return Cached(sprite, UnlockPng);
    }

    UnityEngine::Sprite* Move(int mode) {
        static auto* sprites = new SpriteSlot[4];
        static constexpr std::span<unsigned char const> pngs[4] = {MoveFreePng, MoveXPng, MoveYPng, MoveZPng};
        mode = std::clamp(mode, 0, 3);
        return Cached(sprites[mode], pngs[mode]);
    }

    UnityEngine::Sprite* Accept() {
        static auto& sprite = *new SpriteSlot;
        return Cached(sprite, AcceptPng);
    }

    UnityEngine::Sprite* Deny() {
        static auto& sprite = *new SpriteSlot;
        return Cached(sprite, DenyPng);
    }

    UnityEngine::Sprite* Requests(bool unread) {
        static auto& sprite = *new SpriteSlot;
        static auto& unreadSprite = *new SpriteSlot;
        return unread ? Cached(unreadSprite, RequestsUnreadPng) : Cached(sprite, RequestsPng);
    }

    UnityEngine::Sprite* ChatMode() {
        static auto& sprite = *new SpriteSlot;
        return Cached(sprite, ChatPng);
    }

    // The progress ring: 64 px, outer radius 29, inner 21.
    UnityEngine::Sprite* Ring() {
        static auto& sprite = *new SpriteSlot;
        if (!sprite) {
            sprite = Draw(64, [](float x, float y) {
                float distance = std::hypot(x - 32.0f, y - 32.0f);
                return std::min(29.0f - distance, distance - 21.0f);
            });
        }
        return sprite.ptr();
    }

    UnityEngine::Sprite* ArrowUp() {
        static auto& sprite = *new SpriteSlot;
        if (!sprite) {
            // A triangle pointing up; coverage is the distance inside its
            // nearest edge, which antialiases the outline.
            sprite = Draw(64, [](float x, float y) {
                constexpr float apexY = 52.0f, baseY = 14.0f, halfBase = 22.0f;
                float slopeLength = std::hypot(halfBase, apexY - baseY);
                float left = ((x - (32.0f - halfBase)) * (apexY - baseY) - (y - baseY) * halfBase) / slopeLength;
                float right = (((32.0f + halfBase) - x) * (apexY - baseY) - (y - baseY) * halfBase) / slopeLength;
                return std::min({y - baseY, left, right}) + 0.5f;
            });
        }
        return sprite.ptr();
    }

    UnityEngine::Sprite* RoundedPanel(float radius, float referencePixelsPerUnit) {
        if (radius <= 0.0f || referencePixelsPerUnit <= 0.0f)
            return nullptr;
        static auto& texture = *new SafeUnityPtr<UnityEngine::Texture2D*>;
        static auto& sprites = *new std::map<std::pair<int, int>, SpriteSlot>;  // by (radius, reference) in hundredths
        if (!texture) {
            sprites.clear();
            texture = DrawTexture(RoundedSize, [](float x, float y) { return RoundedDepth(x, y) + 0.5f; });
        }
        auto& sprite = sprites[{static_cast<int>(std::lround(radius * 100.0f)), static_cast<int>(std::lround(referencePixelsPerUnit * 100.0f))}];
        if (!sprite)
            sprite = SliceRounded(texture.ptr(), radius, referencePixelsPerUnit);
        return sprite.ptr();
    }

    UnityEngine::Sprite* WindowBorder() {
        static auto& sprite = *new SpriteSlot;
        if (!sprite) {
            // In canvas units. BSML's window has corners of about 1 and a soft edge of about 0.1,
            // so the outline starts just inside the window to leave no gap.
            constexpr float Radius = 1.0f + WindowBorderOutset;
            constexpr float Width = WindowBorderOutset + 0.15f;
            constexpr float WidthPixels = Width * Corner / Radius;
            constexpr float MenuPixelsPerUnit = 10.0f;  // of the game's menu canvases
            auto texture = DrawTexture(RoundedSize, [](float x, float y) {
                float depth = RoundedDepth(x, y);
                return std::min(depth, WidthPixels - depth) + 0.5f;
            });
            sprite = SliceRounded(texture, Radius, MenuPixelsPerUnit);
        }
        return sprite.ptr();
    }

    UnityEngine::Sprite* Platform(Chat::ChatPlatform platform) {
        static auto& twitch = *new SpriteSlot;
        static auto& youTube = *new SpriteSlot;
        static auto& kick = *new SpriteSlot;
        switch (platform) {
            case Chat::ChatPlatform::Twitch:
                return Cached(twitch, TwitchPng);
            case Chat::ChatPlatform::YouTube:
                return Cached(youTube, YouTubePng);
            case Chat::ChatPlatform::Kick:
                return Cached(kick, KickPng);
            case Chat::ChatPlatform::System:
                break;
        }
        return nullptr;
    }

    std::span<unsigned char const> PlatformPng(Chat::ChatPlatform platform) {
        switch (platform) {
            case Chat::ChatPlatform::Twitch:
                return TwitchPng;
            case Chat::ChatPlatform::YouTube:
                return YouTubePng;
            case Chat::ChatPlatform::Kick:
                return KickPng;
            case Chat::ChatPlatform::System:
                break;
        }
        return {};
    }

    std::span<unsigned char const> BroadcasterPng() { return BroadcasterIconPng; }
    std::span<unsigned char const> ModeratorPng() { return ModeratorIconPng; }
}
