#pragma once

#include <array>
#include <optional>

#include "Compat.hpp"
#include "GlobalNamespace/VRController.hpp"
#include "Speech/SettingsData.hpp"
#include "UnityEngine/EventSystems/IEventSystemHandler.hpp"
#include "UnityEngine/EventSystems/IPointerDownHandler.hpp"
#include "UnityEngine/EventSystems/IPointerUpHandler.hpp"
#include "UnityEngine/EventSystems/PointerEventData.hpp"
#include "UnityEngine/MonoBehaviour.hpp"
#include "UnityEngine/Object.hpp"
#include "UnityEngine/Quaternion.hpp"
#include "UnityEngine/Sprite.hpp"
#include "UnityEngine/Texture2D.hpp"
#include "UnityEngine/Vector3.hpp"
#include "bstts/panel_icons.hpp"
#include "bstts/speech_service.hpp"
#include "custom-types/shared/macros.hpp"

namespace UnityEngine {
    class GameObject;
    class Transform;
}

namespace HMUI {
    class ImageView;
}

namespace BSML {
    class ClickableImage;
}

// Sits on the bar's background image and starts a drag when it is pressed.
//
// This must stay on the background, not on the screen above the buttons. A press bubbles up
// to the first parent with a pointer-down handler, and the game's input module then treats
// that parent as the pressed object. ClickableImage has no pointer-down handler of its own,
// so a handler on a parent would take its presses and its clicks would stop working. The
// background is a sibling of the buttons, so their presses never reach this.
DECLARE_CLASS_CODEGEN_INTERFACES(StandaloneStreamChat, SpeechBarGrabSurface, UnityEngine::MonoBehaviour,
                                 UnityEngine::EventSystems::IPointerDownHandler*,
                                 UnityEngine::EventSystems::IPointerUpHandler*,
                                 UnityEngine::EventSystems::IEventSystemHandler*) {
    DECLARE_OVERRIDE_METHOD_MATCH(void, OnPointerDown, &::UnityEngine::EventSystems::IPointerDownHandler::OnPointerDown,
                                  UnityEngine::EventSystems::PointerEventData* eventData);
    DECLARE_OVERRIDE_METHOD_MATCH(void, OnPointerUp, &::UnityEngine::EventSystems::IPointerUpHandler::OnPointerUp,
                                  UnityEngine::EventSystems::PointerEventData* eventData);
    DECLARE_DEFAULT_CTOR();
};

namespace StandaloneStreamChat::Speech {

    // The speech control bar: a grip, play/pause, mute, skip, a speech-state indicator and a
    // settings button on a rounded background, with the quick settings on their own curved screen
    // above it. Built once in a menu and reused across songs. Its visuals only change when the
    // state they show changes. The game hides its laser pointers during play, so its buttons work
    // in menus and the pause menu, but not mid-song.
    //
    // One instance exists per process.
    class ControlBar {
       public:
        static ControlBar* instance() noexcept;

        // Main thread, in a menu. Throws if a required binding is unavailable.
        void create(bstts::SpeechService& service, Settings const& settings);

        // Main thread, at a low rate.
        void refresh(bstts::Indicator indicator, bool paused, bool muted, bool canSkip);

        // Moving is allowed only in menus, so a stray press during a song cannot move the bar,
        // and saving its position never touches the disk during gameplay.
        void setMovable(bool movable);
        // Hiding the bar also closes the quick settings.
        void setVisible(bool visible);
        void showQuickSettings(bool show);

        void resetPosition();

        bool isGrabbing() const noexcept { return grabbing_; }
        // Main thread, every frame while isGrabbing() is true.
        void followGrab(float deltaSeconds);

        // Called by SpeechBarGrabSurface.
        void beginGrab();
        void endGrab();

       private:
        UnityEngine::Sprite* sprite(bstts::PanelIcon icon) const;
        void saveCurrentPose();

        SafeUnityPtr<UnityEngine::Texture2D*> atlas_;
        std::array<SafeUnityPtr<UnityEngine::Sprite*>, bstts::kPanelIconCount> sprites_;
        // Holds both screens, so they move, hide and survive scene changes together.
        UnityEngine::GameObject* root_ = nullptr;
        UnityEngine::Transform* transform_ = nullptr;
        UnityEngine::GameObject* quickSettings_ = nullptr;
        HMUI::ImageView* background_ = nullptr;
        HMUI::ImageView* grip_ = nullptr;
        BSML::ClickableImage* playPause_ = nullptr;
        BSML::ClickableImage* mute_ = nullptr;
        BSML::ClickableImage* skip_ = nullptr;
        HMUI::ImageView* indicator_ = nullptr;

        std::optional<bstts::Indicator> shownIndicator_;
        std::optional<bool> shownPaused_;
        std::optional<bool> shownMuted_;
        std::optional<bool> shownCanSkip_;
        std::optional<bool> shownMovable_;

        // While dragging: the controller, and the bar's pose relative to it.
        bool grabbing_ = false;
        SafeUnityPtr<GlobalNamespace::VRController*> grabController_;
        UnityEngine::Vector3 grabLocalPosition_{};
        UnityEngine::Quaternion grabLocalRotation_{};
    };

}  // namespace StandaloneStreamChat::Speech
