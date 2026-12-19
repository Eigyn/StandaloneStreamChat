#include "Speech/ControlBar.hpp"

#include <cmath>
#include <cstring>
#include <functional>
#include <vector>

#include "Config.hpp"
#include "HMUI/ImageView.hpp"
#include "UI/Settings.hpp"
#include "UI/SettingsBsml.hpp"
#include "UnityEngine/Color.hpp"
#include "UnityEngine/EventSystems/BaseInputModule.hpp"
#include "UnityEngine/EventSystems/EventSystem.hpp"
#include "UnityEngine/FilterMode.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/HideFlags.hpp"
#include "UnityEngine/Rect.hpp"
#include "UnityEngine/SpriteMeshType.hpp"
#include "UnityEngine/TextureFormat.hpp"
#include "UnityEngine/Transform.hpp"
#include "UnityEngine/UI/CanvasScaler.hpp"
#include "UnityEngine/UI/Image.hpp"
#include "UnityEngine/Vector2.hpp"
#include "UnityEngine/Vector4.hpp"
#include "VRUIControls/VRInputModule.hpp"
#include "VRUIControls/VRPointer.hpp"
#include "bsml/shared/BSML-Lite/Creation/Image.hpp"
#include "bsml/shared/BSML-Lite/Creation/Misc.hpp"
#include "bsml/shared/BSML/Components/ClickableImage.hpp"
#include "bsml/shared/BSML/FloatingScreen/FloatingScreen.hpp"
#include "bsml/shared/Helpers/getters.hpp"
#include "logging.hpp"

DEFINE_TYPE(StandaloneStreamChat, SpeechBarGrabSurface);

namespace StandaloneStreamChat::Speech {
    namespace {
        using bstts::Indicator;
        using bstts::PanelIcon;
        using UnityEngine::Color;
        using UnityEngine::Quaternion;
        using UnityEngine::Vector2;
        using UnityEngine::Vector3;

        // Canvas units. Scaled so the bar measures about 23 x 4 cm: the 16 x 4 cm planned for
        // BSTTS, plus the grip and the settings button.
        constexpr float kPanelWidth = 58.0f;
        constexpr float kPanelHeight = 10.0f;
        constexpr float kWorldScale = 0.004f;
        constexpr float kIconSize = 8.0f;
        constexpr float kGripSize = 6.0f;

        // Centers along the bar: margin 1, grip 6, then five 8-wide icons with gaps of 2.
        constexpr float kGripX = -25.0f;
        constexpr float kPlayPauseX = -16.0f;
        constexpr float kMuteX = -6.0f;
        constexpr float kSkipX = 4.0f;
        constexpr float kIndicatorX = 14.0f;
        constexpr float kSettingsX = 24.0f;

        // The quick settings screen, about 40 x 23 cm: UI::QuickSpeechBsml's six rows of 72 x 7,
        // plus a margin. Its scale is larger than the bar's so that its text stays readable.
        constexpr float kQuickWidth = 80.0f;
        constexpr float kQuickHeight = 46.0f;
        constexpr float kQuickWorldScale = 0.005f;
        constexpr float kQuickCurveRadius = 150.0f;  // Slight: its edges come about 3 cm forward.
        constexpr float kQuickGapMeters = 0.01f;

        constexpr float kSpritePixelsPerUnit = 100.0f;
        constexpr float kCornerRadiusPixels = 8.0f;
        constexpr float kCornerRadiusUnits = 2.0f;

        Color const kBackgroundColor{0.0f, 0.0f, 0.0f, 0.6f};
        Color const kGripMovable{1.0f, 1.0f, 1.0f, 0.55f};
        Color const kGripLocked{1.0f, 1.0f, 1.0f, 0.15f};
        Color const kButtonColor{1.0f, 1.0f, 1.0f, 0.9f};
        Color const kButtonHover{0.45f, 0.85f, 1.0f, 1.0f};
        Color const kButtonDisabled{1.0f, 1.0f, 1.0f, 0.25f};

        ControlBar* gBar = nullptr;

        Color indicatorColor(Indicator indicator) noexcept {
            switch (indicator) {
                case Indicator::Speaking:
                    return {0.3f, 1.0f, 0.5f, 1.0f};
                case Indicator::Paused:
                    return {1.0f, 0.85f, 0.3f, 1.0f};
                case Indicator::Muted:
                    return {1.0f, 0.4f, 0.35f, 1.0f};
                case Indicator::Waiting:
                    return {0.75f, 0.6f, 1.0f, 1.0f};
                case Indicator::Idle:
                    break;
            }
            return {1.0f, 1.0f, 1.0f, 0.5f};
        }

        PanelIcon indicatorIcon(Indicator indicator) noexcept {
            switch (indicator) {
                case Indicator::Speaking:
                    return PanelIcon::StateSpeaking;
                case Indicator::Paused:
                    return PanelIcon::StatePaused;
                case Indicator::Muted:
                    return PanelIcon::StateMuted;
                case Indicator::Waiting:
                    return PanelIcon::StateWaiting;
                case Indicator::Idle:
                    break;
            }
            return PanelIcon::StateIdle;
        }

        float normalizedAngle(float degrees) noexcept {
            float const wrapped = std::fmod(degrees, 360.0f);
            if (wrapped > 180.0f)
                return wrapped - 360.0f;
            if (wrapped < -180.0f)
                return wrapped + 360.0f;
            return wrapped;
        }

        // Every image shares this material and the one atlas, so they can batch into few draw calls.
        // The stock material also mostly ignores vertex color, which the tints here depend on.
        void useSharedMaterial(HMUI::ImageView* image) { image->set_material(BSML::Helpers::GetUINoGlowMat()); }

        // A non-interactive image. Presses pass through it to the background beneath.
        HMUI::ImageView* makeImage(UnityEngine::Transform* parent, UnityEngine::Sprite* sprite, float x, float size) {
            auto* image = BSML::Lite::CreateImage(parent, sprite, Vector2{x, 0.0f}, Vector2{size, size});
            useSharedMaterial(image);
            image->set_raycastTarget(false);
            return image;
        }

        // The rounded rectangle behind a screen. Create it first, so it draws behind the rest.
        HMUI::ImageView* makeBackground(UnityEngine::Transform* parent, UnityEngine::Sprite* sprite, Vector2 size) {
            auto* background = BSML::Lite::CreateImage(parent, sprite, Vector2{0.0f, 0.0f}, size);
            useSharedMaterial(background);
            background->set_type(UnityEngine::UI::Image::Type::Sliced);
            // Sets how large the sprite's corners appear, whatever the canvas's own scale is.
            auto scaler = background->GetComponentInParent<UnityEngine::UI::CanvasScaler*>();
            float const referencePixelsPerUnit = scaler ? scaler->get_referencePixelsPerUnit() : 100.0f;
            background->set_pixelsPerUnitMultiplier((kCornerRadiusPixels / kCornerRadiusUnits) / (kSpritePixelsPerUnit / referencePixelsPerUnit));
            background->set_color(kBackgroundColor);
            return background;
        }

        // A screen centered `up` meters above the middle of the bar, in the bar's own plane.
        BSML::FloatingScreen* makeScreen(UnityEngine::Transform* parent, Vector2 size, float worldScale, float up, float curveRadius) {
            // Neither BSML's backdrop nor its grab handle is used. The backdrop lives on the screen
            // object above the buttons, where a grab handler would take their presses, and its 3D
            // handle never received pointer hits (see ChatPanel's dragging).
            auto* screen = BSML::Lite::CreateFloatingScreen(size, Vector3{0.0f, up, 0.0f}, Vector3{0.0f, 0.0f, 0.0f}, curveRadius,
                                                            /*hasBackground=*/false, /*createHandle=*/false);
            auto transform = screen->get_transform();
            transform->set_localScale(Vector3{worldScale, worldScale, worldScale});
            transform->SetParent(parent, /*worldPositionStays=*/false);
            return screen;
        }

        BSML::ClickableImage* makeButton(UnityEngine::Transform* parent, UnityEngine::Sprite* sprite, float x, std::function<void()> onClick) {
            auto* image = BSML::Lite::CreateClickableImage(parent, sprite, std::move(onClick), Vector2{x, 0.0f}, Vector2{kIconSize, kIconSize});
            useSharedMaterial(image);
            image->set_defaultColor(kButtonColor);
            image->set_highlightColor(kButtonHover);
            return image;
        }
    }

    ControlBar* ControlBar::instance() noexcept { return gBar; }

    UnityEngine::Sprite* ControlBar::sprite(PanelIcon icon) const { return sprites_[static_cast<std::size_t>(icon)].ptr(); }

    void ControlBar::create(bstts::SpeechService& service, Settings const& settings) {
        gBar = this;

        std::vector<std::uint8_t> pixels(bstts::kPanelAtlasBytes);
        bstts::drawPanelIconAtlas(pixels.data());

        auto* texture = UnityEngine::Texture2D::New_ctor(bstts::kPanelAtlasWidth, bstts::kPanelAtlasHeight, UnityEngine::TextureFormat::RGBA32, false);
        auto raw = ArrayW<uint8_t>(static_cast<il2cpp_array_size_t>(bstts::kPanelAtlasBytes));
        std::memcpy(raw.begin(), pixels.data(), bstts::kPanelAtlasBytes);
        texture->LoadRawTextureData(raw);
        // Bilinear softens the hard edges of the pixel shapes at this small size. Passing
        // makeNoLongerReadable to Apply then frees the CPU copy of the pixels.
        texture->set_filterMode(UnityEngine::FilterMode::Bilinear);
        texture->Apply(false, true);
        // Without this, the game's scene-change asset cleanup would destroy whichever of the
        // play/pause sprites happens not to be on screen at that moment.
        texture->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
        atlas_ = texture;

        for (int cell = 0; cell < bstts::kPanelIconCount; ++cell) {
            UnityEngine::Rect const rect(static_cast<float>(cell * bstts::kPanelIconStride), 0.0f, static_cast<float>(bstts::kPanelIconSize),
                                         static_cast<float>(bstts::kPanelIconSize));
            float const border = cell == static_cast<int>(PanelIcon::PanelBackground) ? static_cast<float>(bstts::kPanelBackgroundBorder) : 0.0f;
            // FullRect avoids the cost of generating a tight outline mesh for each sprite.
            auto created = UnityEngine::Sprite::Create(texture, rect, Vector2{0.5f, 0.5f}, kSpritePixelsPerUnit, 0u, UnityEngine::SpriteMeshType::FullRect,
                                                       UnityEngine::Vector4{border, border, border, border});
            created->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
            sprites_[static_cast<std::size_t>(cell)] = created.ptr();
        }

        // The screens are siblings under a plain object. Inside the bar's own screen, the bar's
        // mask would clip the quick settings away.
        root_ = UnityEngine::GameObject::New_ctor("StandaloneStreamChat_SpeechBar");
        UnityEngine::Object::DontDestroyOnLoad(root_);
        transform_ = root_->get_transform().ptr();
        PanelPose const& pose = settings.panelPose;
        transform_->SetPositionAndRotation(Vector3{pose.x, pose.y, pose.z}, Quaternion::Euler(pose.pitch, pose.yaw, 0.0f));

        Vector2 const barSize{kPanelWidth, kPanelHeight};
        UnityEngine::Transform* bar = makeScreen(transform_, barSize, kWorldScale, 0.0f, 0.0f)->get_transform().ptr();
        background_ = makeBackground(bar, sprite(PanelIcon::PanelBackground), barSize);
        background_->get_gameObject()->AddComponent<StandaloneStreamChat::SpeechBarGrabSurface*>();

        grip_ = makeImage(bar, sprite(PanelIcon::Grip), kGripX, kGripSize);

        // Button callbacks use only SpeechService's non-blocking control surface.
        bstts::SpeechService* controls = &service;
        playPause_ = makeButton(bar, sprite(PanelIcon::Pause), kPlayPauseX, [controls] {
            INFO("Speech bar click: play/pause, in song: {}", controls->isInSong());
            controls->toggleUserPaused();
        });
        mute_ = makeButton(bar, sprite(PanelIcon::Speaker), kMuteX, [controls] {
            INFO("Speech bar click: mute, in song: {}", controls->isInSong());
            controls->toggleMuted();
        });
        skip_ = makeButton(bar, sprite(PanelIcon::Skip), kSkipX, [controls] {
            INFO("Speech bar click: skip, in song: {}", controls->isInSong());
            controls->skip();
        });
        indicator_ = makeImage(bar, sprite(PanelIcon::StateIdle), kIndicatorX, kIconSize);
        makeButton(bar, sprite(PanelIcon::Settings), kSettingsX, [this] { showQuickSettings(!quickSettings_->get_activeSelf()); });

        // Built now rather than on the first press, which may come in the pause menu: BSML copies
        // its controls from the game's menus.
        Vector2 const quickSize{kQuickWidth, kQuickHeight};
        float const up = kPanelHeight / 2.0f * kWorldScale + kQuickGapMeters + kQuickHeight / 2.0f * kQuickWorldScale;
        auto* quick = makeScreen(transform_, quickSize, kQuickWorldScale, up, kQuickCurveRadius);
        makeBackground(quick->get_transform(), sprite(PanelIcon::PanelBackground), quickSize);
        UI::BuildSettingsView(quick, UI::QuickSpeechBsml);
        quickSettings_ = quick->get_gameObject();
        quickSettings_->SetActive(false);

        bool const visible = settings.enabled && settings.showBar;
        root_->SetActive(visible);
        INFO("Speech bar created, visible={}", visible);
    }

    void ControlBar::refresh(Indicator indicator, bool paused, bool muted, bool canSkip) {
        if (root_ == nullptr)
            return;

        if (shownPaused_ != paused) {
            shownPaused_ = paused;
            playPause_->set_sprite(sprite(paused ? PanelIcon::Play : PanelIcon::Pause));
        }
        if (shownMuted_ != muted) {
            shownMuted_ = muted;
            mute_->set_sprite(sprite(muted ? PanelIcon::SpeakerMuted : PanelIcon::Speaker));
        }
        if (shownCanSkip_ != canSkip) {
            shownCanSkip_ = canSkip;
            skip_->set_defaultColor(canSkip ? kButtonColor : kButtonDisabled);
            skip_->set_highlightColor(canSkip ? kButtonHover : kButtonDisabled);
            skip_->UpdateHighlight();
        }
        if (shownIndicator_ != indicator) {
            shownIndicator_ = indicator;
            indicator_->set_sprite(sprite(indicatorIcon(indicator)));
            indicator_->set_color(indicatorColor(indicator));
        }
    }

    void ControlBar::setMovable(bool movable) {
        if (root_ == nullptr || shownMovable_ == movable)
            return;
        shownMovable_ = movable;
        if (!movable)
            endGrab();
        // While locked, the pointer passes through the background instead of grabbing it.
        background_->set_raycastTarget(movable);
        grip_->set_color(movable ? kGripMovable : kGripLocked);
    }

    void ControlBar::setVisible(bool visible) {
        if (root_ == nullptr)
            return;
        if (!visible) {
            endGrab();
            showQuickSettings(false);
        }
        root_->SetActive(visible);
    }

    void ControlBar::showQuickSettings(bool show) {
        if (quickSettings_ != nullptr && quickSettings_->get_activeSelf() != show)
            quickSettings_->SetActive(show);
    }

    void ControlBar::saveCurrentPose() {
        Vector3 const position = transform_->get_position();
        Vector3 const euler = transform_->get_eulerAngles();
        GetConfig().speech.panelPose = PanelPose{position.x, position.y, position.z, normalizedAngle(euler.x), normalizedAngle(euler.y)};
        SaveConfig();
        INFO("Speech bar moved to {:.2f}, {:.2f}, {:.2f}", position.x, position.y, position.z);
    }

    void ControlBar::resetPosition() {
        if (root_ == nullptr)
            return;
        endGrab();
        PanelPose const pose;
        transform_->SetPositionAndRotation(Vector3{pose.x, pose.y, pose.z}, Quaternion::Euler(pose.pitch, pose.yaw, 0.0f));
        saveCurrentPose();
    }

    void ControlBar::beginGrab() {
        if (shownMovable_ != true)
            return;
        auto eventSystem = UnityEngine::EventSystems::EventSystem::get_current();
        if (!eventSystem)
            return;
        auto* input = TryCast<VRUIControls::VRInputModule>(eventSystem->get_currentInputModule());
        if (!input)
            return;
        auto pointer = input->_vrPointer;
        if (!pointer)
            return;
        auto controller = pointer->_lastSelectedVrController;
        if (!controller)
            return;
        auto anchor = controller->_viewAnchorTransform;
        if (!anchor)
            return;

        grabController_ = controller.ptr();
        grabLocalPosition_ = anchor->InverseTransformPoint(transform_->get_position());
        grabLocalRotation_ = Quaternion::op_Multiply(Quaternion::Inverse(anchor->get_rotation()), transform_->get_rotation());
        grabbing_ = true;
    }

    void ControlBar::endGrab() {
        if (!grabbing_)
            return;
        grabbing_ = false;
        grabController_.clear();
        // Only on release, and only from menus, because moving is locked during songs.
        saveCurrentPose();
    }

    void ControlBar::followGrab(float deltaSeconds) {
        if (!grabController_) {
            endGrab();  // The controller went away mid-drag, as in a scene change.
            return;
        }
        auto* controller = grabController_.ptr();
        auto anchor = controller->_viewAnchorTransform;
        if (!anchor) {
            endGrab();
            return;
        }

        // The thumbstick pushes the bar away or pulls it closer.
        grabLocalPosition_ =
            Vector3::op_Subtraction(grabLocalPosition_, Vector3::op_Multiply(Vector3::get_forward(), -controller->get_thumbstick().y * deltaSeconds));
        Vector3 const targetPosition = anchor->TransformPoint(grabLocalPosition_);
        Quaternion const targetRotation = Quaternion::op_Multiply(anchor->get_rotation(), grabLocalRotation_);

        // Eases toward the target, and removes roll so that twisting a wrist cannot tilt the icons.
        Quaternion rotation = Quaternion::Lerp(transform_->get_rotation(), targetRotation, 5.0f * deltaSeconds);
        Vector3 const euler = rotation.get_eulerAngles();
        transform_->SetPositionAndRotation(Vector3::Lerp(transform_->get_position(), targetPosition, 10.0f * deltaSeconds),
                                           Quaternion::Euler(euler.x, euler.y, 0.0f));
    }

}  // namespace StandaloneStreamChat::Speech

void StandaloneStreamChat::SpeechBarGrabSurface::OnPointerDown(UnityEngine::EventSystems::PointerEventData*) {
    if (auto* bar = StandaloneStreamChat::Speech::ControlBar::instance())
        bar->beginGrab();
}

void StandaloneStreamChat::SpeechBarGrabSurface::OnPointerUp(UnityEngine::EventSystems::PointerEventData*) {
    if (auto* bar = StandaloneStreamChat::Speech::ControlBar::instance())
        bar->endGrab();
}
