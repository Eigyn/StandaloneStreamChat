#pragma once

#include "custom-types/shared/macros.hpp"
#include "bsml/shared/macros.hpp"
#include "bsml/shared/BSML/Components/CustomListTableData.hpp"

#include "HMUI/TableView.hpp"
#include "HMUI/ViewController.hpp"
#include "System/Collections/Generic/List_1.hpp"
#include "UnityEngine/MonoBehaviour.hpp"

// Binding target for TextureBsml, the Panel Texture window. Like
// SettingsHost, each property reads and writes the config directly.
DECLARE_CLASS_CODEGEN(StandaloneStreamChat, TextureHost, UnityEngine::MonoBehaviour) {
    DECLARE_INSTANCE_FIELD(BSML::CustomListTableData*, textureList);
    // The Fit choices, in PanelTexture::Fit order. Filled before parsing.
    DECLARE_INSTANCE_FIELD(ListW<System::Object*>, fitOptions);
    DECLARE_BSML_PROPERTY(StringW, textureFit);
    DECLARE_BSML_PROPERTY(float, textureSize);
    DECLARE_BSML_PROPERTY(float, textureOpacity);
    DECLARE_INSTANCE_METHOD(void, textureSelected, HMUI::TableView* table, int index);
    DECLARE_INSTANCE_METHOD(void, refreshTextures);
    DECLARE_INSTANCE_METHOD(void, Update);

   public:
    /// Adds the host to `view` and builds the window's controls on it.
    static TextureHost* Create(HMUI::ViewController* view);
    /// The open window's host, if there is one.
    static TextureHost* Current();
    /// Fills the list and selects the configured texture.
    void Populate();
    /// Has every control show the config's values again.
    void ReceiveValues();
};
