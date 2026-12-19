#include "UI/VoiceHost.hpp"
#include "UI/Settings.hpp"
#include "UI/SettingsBsml.hpp"
#include "Speech/Speech.hpp"
#include "Speech/Voices.hpp"
#include "Config.hpp"

#include "bsml/shared/BSML.hpp"
#include "bsml/shared/Helpers/getters.hpp"

#include "HMUI/ScrollView.hpp"
#include "UnityEngine/GameObject.hpp"

DEFINE_TYPE(StandaloneStreamChat, VoiceHost);

namespace StandaloneStreamChat {
    VoiceHost* VoiceHost::Create(HMUI::ViewController* view) {
        auto host = view->get_gameObject()->AddComponent<VoiceHost*>();
        BSML::parse_and_construct(UI::VoiceBsml, view->get_transform(), host);
        // As in TextureHost: the list's scroll view needs this to read the thumbstick.
        auto platformHelper = BSML::Helpers::GetIVRPlatformHelper();
        for (auto scrollView : view->GetComponentsInChildren<HMUI::ScrollView*>(true)) {
            if (!scrollView->_platformHelper)
                scrollView->_platformHelper = platformHelper;
        }
        UI::AddWindowBorders(view);
        host->Populate();
        return host;
    }

    void VoiceHost::Populate() {
        if (!voiceList || !voiceList->tableView)
            return;
        auto data = voiceList->data;
        data.clear();
        for (auto const& voice : Speech::kVoices)
            data.push_back(BSML::CustomCellInfo::construct(voice.label, voice.impact, nullptr));
        auto table = voiceList->tableView;
        table->ReloadData();
        table->SelectCellWithIdx(GetConfig().speech.voice, false);
    }

    void VoiceHost::voiceSelected(HMUI::TableView*, int index) {
        if (index < 0 || static_cast<size_t>(index) >= Speech::kVoices.size() || GetConfig().speech.voice == index)
            return;
        GetConfig().speech.voice = index;
        SaveConfig();
        Speech::ApplySettings();
        Speech::TestSpeech();  // a sample in the new voice, when TTS is on
    }
}
