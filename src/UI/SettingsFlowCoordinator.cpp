#include "UI/SettingsFlowCoordinator.hpp"
#include "UI/ChatPanel.hpp"
#include "UI/Settings.hpp"
#include "UI/SettingsBsml.hpp"
#include "UI/TextureHost.hpp"
#include "UI/VoiceHost.hpp"
#include "logging.hpp"

#include "bsml/shared/BSML/MainThreadScheduler.hpp"
#include "bsml/shared/Helpers/creation.hpp"
#include "bsml/shared/BSML/Components/Settings/ToggleSetting.hpp"
#include "bsml/shared/BSML/Components/Tab.hpp"
#include "bsml/shared/BSML/Components/TabSelector.hpp"
#include "custom-types/shared/delegate.hpp"

#include "HMUI/SegmentedControl.hpp"
#include "HMUI/TextSegmentedControl.hpp"
#include "System/Action_2.hpp"
#include "UnityEngine/GameObject.hpp"

#include <functional>
#include <string>

DEFINE_TYPE(StandaloneStreamChat, SettingsViewController);
DEFINE_TYPE(StandaloneStreamChat, PanelViewController);
DEFINE_TYPE(StandaloneStreamChat, TextureViewController);
DEFINE_TYPE(StandaloneStreamChat, PositionsViewController);
DEFINE_TYPE(StandaloneStreamChat, VoiceViewController);
DEFINE_TYPE(StandaloneStreamChat, SettingsFlowCoordinator);

namespace {
    UnityW<StandaloneStreamChat::SettingsFlowCoordinator> current;
    UnityW<BSML::Tab> ttsTab;  // found once the settings view is built
    constexpr auto Title = "StandaloneStreamChat";
}

namespace StandaloneStreamChat {
    void SettingsViewController::DidActivate(bool firstActivation, bool, bool) {
        if (!firstActivation)
            return;
        UI::BuildSettingsView(this, UI::SettingsBsml);

        for (auto tab : GetComponentsInChildren<BSML::Tab*>(true)) {
            if (static_cast<std::string>(tab->tabName) == "TTS")
                ttsTab = tab;
        }
        auto selector = GetComponentInChildren<BSML::TabSelector*>(true);
        if (!ttsTab || !selector || !selector->textSegmentedControl) {
            WARNING("Settings: no TTS tab found; the Voice window stays hidden");
            return;
        }
        // BSML subscribed first, so its tab switch has happened by the time this runs.
        std::function<void(UnityW<HMUI::SegmentedControl>, int32_t)> onSelect = [](UnityW<HMUI::SegmentedControl>, int32_t) {
            if (current)
                current->ShowVoiceWindow();
        };
        selector->textSegmentedControl->add_didSelectCellEvent(
            custom_types::MakeDelegate<System::Action_2<UnityW<HMUI::SegmentedControl>, int32_t>*>(onSelect));
    }

    void PanelViewController::DidActivate(bool firstActivation, bool, bool) {
        if (firstActivation)
            UI::BuildSettingsView(this, UI::PanelBsml);
    }

    void TextureViewController::DidActivate(bool firstActivation, bool, bool) {
        if (firstActivation)
            TextureHost::Create(this);
        else if (auto host = GetComponent<TextureHost*>())
            host->ReceiveValues();
    }

    // A screen hides its old window only when the fade-out ends, and the next screen
    // change cancels that fade, leaving the window active: unseen but still clickable.
    // So a side window hides at once; showing it again turns it back on.
    void TextureViewController::DidDeactivate(bool, bool) { DeactivateGameObject(); }

    void PositionsViewController::DidActivate(bool firstActivation, bool, bool) {
        if (firstActivation) {
            UI::BuildSettingsView(this, UI::PositionsBsml);
        } else {
            // A drag in the pause menu may have turned Separate Playing Position on since.
            for (auto toggle : GetComponentsInChildren<BSML::ToggleSetting*>(true))
                toggle->ReceiveValue();
        }
        ChatPanel::SetPositioning(true);
    }

    void PositionsViewController::DidDeactivate(bool, bool) { ChatPanel::SetPositioning(false); }

    void VoiceViewController::DidActivate(bool firstActivation, bool, bool) {
        if (firstActivation)
            VoiceHost::Create(this);
        else if (auto host = GetComponent<VoiceHost*>())
            host->Populate();
    }

    void VoiceViewController::DidDeactivate(bool, bool) { DeactivateGameObject(); }  // as for the texture window

    void SettingsFlowCoordinator::DidActivate(bool firstActivation, bool, bool) {
        current = this;
        if (!firstActivation) {
            // Reopening brings back only the screens given at first activation, so the
            // Voice window is gone even with its tab still open. Put it back once they settle.
            _voiceShown = false;
            UnityW<SettingsFlowCoordinator> self = this;
            BSML::MainThreadScheduler::ScheduleUntil([self]() mutable { return !self || !self->get_isActivated() || !self->get_isInTransition(); },
                                                     [self]() mutable {
                                                         if (self && self->get_isActivated())
                                                             self->ShowVoiceWindow();
                                                     });
            return;
        }
        SetTitle(Title, HMUI::ViewController_AnimationType::None);
        set_showBackButton(true);
        _settingsView = BSML::Helpers::CreateViewController<SettingsViewController*>();
        _panelView = BSML::Helpers::CreateViewController<PanelViewController*>();
        _textureView = BSML::Helpers::CreateViewController<TextureViewController*>();
        _positionsView = BSML::Helpers::CreateViewController<PositionsViewController*>();
        _voiceView = BSML::Helpers::CreateViewController<VoiceViewController*>();
        ProvideInitialViewControllers(_settingsView, nullptr, nullptr, nullptr, nullptr);
    }

    void SettingsFlowCoordinator::ShowVoiceWindow() {
        // The tab stays selected across visits, so this is also right on reopening.
        bool open = ttsTab && ttsTab->get_gameObject()->get_activeSelf();
        if (open == _voiceShown)
            return;
        _voiceShown = open;
        SetRightScreenViewController(open ? _voiceView : nullptr, HMUI::ViewController_AnimationType::In);
    }

    void SettingsFlowCoordinator::TopViewControllerWillChange(HMUI::ViewController* oldView, HMUI::ViewController* newView,
                                                               HMUI::ViewController_AnimationType animation) {
        if (newView == _panelView || oldView == _panelView)
            SetRightScreenViewController(newView == _panelView ? _textureView : nullptr, animation);
    }

    void SettingsFlowCoordinator::BackButtonWasPressed(HMUI::ViewController* topViewController) {
        if (topViewController != _settingsView) {
            SetTitle(Title, HMUI::ViewController_AnimationType::In);
            DismissViewController(topViewController, HMUI::ViewController_AnimationDirection::Horizontal, nullptr, false);
        } else if (auto parent = _parentFlowCoordinator) {
            parent->DismissFlowCoordinator(this, HMUI::ViewController_AnimationDirection::Horizontal, nullptr, false);
        }
    }

    void SettingsFlowCoordinator::OpenPage(bool positions) {
        if (!current || current->get_topViewController().ptr() != current->_settingsView)
            return;
        current->SetTitle(positions ? "Positions" : "Panel", HMUI::ViewController_AnimationType::In);
        current->PresentViewController(positions ? current->_positionsView : current->_panelView, nullptr,
                                       HMUI::ViewController_AnimationDirection::Horizontal, false);
    }
}
