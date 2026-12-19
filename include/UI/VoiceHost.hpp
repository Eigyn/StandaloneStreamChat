#pragma once

#include "custom-types/shared/macros.hpp"
#include "bsml/shared/macros.hpp"
#include "bsml/shared/BSML/Components/CustomListTableData.hpp"

#include "HMUI/TableView.hpp"
#include "HMUI/ViewController.hpp"
#include "UnityEngine/MonoBehaviour.hpp"

// Binding target for VoiceBsml, the Voice window beside the TTS tab.
DECLARE_CLASS_CODEGEN(StandaloneStreamChat, VoiceHost, UnityEngine::MonoBehaviour) {
    DECLARE_INSTANCE_FIELD(BSML::CustomListTableData*, voiceList);
    DECLARE_INSTANCE_METHOD(void, voiceSelected, HMUI::TableView* table, int index);

   public:
    /// Adds the host to `view` and builds the window's controls on it.
    static VoiceHost* Create(HMUI::ViewController* view);
    /// Fills the list and selects the configured voice.
    void Populate();
};
