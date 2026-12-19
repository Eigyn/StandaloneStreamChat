#include "UI/TextureHost.hpp"
#include "UI/ChatPanel.hpp"
#include "UI/PanelTexture.hpp"
#include "UI/Settings.hpp"
#include "UI/SettingsBsml.hpp"
#include "UI/TextureLibrary.hpp"
#include "Config.hpp"

#include "bsml/shared/BSML.hpp"
#include "bsml/shared/BSML/MainThreadScheduler.hpp"
#include "bsml/shared/BSML/Components/Settings/ListSetting.hpp"
#include "bsml/shared/BSML/Components/Settings/SliderSetting.hpp"

#include "bsml/shared/Helpers/getters.hpp"

#include "HMUI/ScrollView.hpp"
#include "UnityEngine/GameObject.hpp"

#include <algorithm>
#include <string>
#include <type_traits>

DEFINE_TYPE(StandaloneStreamChat, TextureHost);

namespace {
    using namespace StandaloneStreamChat;
    using UI::PanelTexture::FitNames;

    UnityW<TextureHost> current;
    int saveGeneration = 0;
    int previewGeneration = 0;

    // Sliders report every step while dragged; write the file once they settle.
    void ScheduleSave() {
        int generation = ++saveGeneration;
        BSML::MainThreadScheduler::ScheduleAfterTime(0.5f, [generation] {
            if (generation == saveGeneration)
                SaveConfig();
        });
    }

    template <typename T>
    void SetTexture(T Config::*field, T value) {
        if (GetConfig().*field == value)
            return;
        GetConfig().*field = value;
        ScheduleSave();
        // Composing a panel can touch millions of pixels for a large PNG.
        // Coalesce slider steps while dragging. Discrete fit changes are immediate.
        int generation = ++previewGeneration;
        if constexpr (std::is_same_v<T, float>) {
            BSML::MainThreadScheduler::ScheduleAfterTime(0.1f, [generation] {
                if (generation == previewGeneration)
                    ChatPanel::ApplyTexture();
            });
        } else {
            ChatPanel::ApplyTexture();
        }
    }

    void ShowPreview(BSML::CustomCellInfo* cell, std::string const& id) {
        cell->icon = UI::TextureLibrary::Thumbnail(id);
        if (!cell->icon)
            cell->subText = "Cannot load PNG";
    }
}

namespace StandaloneStreamChat {
    TextureHost* TextureHost::Create(HMUI::ViewController* view) {
        auto host = view->get_gameObject()->AddComponent<TextureHost*>();
        host->fitOptions = ListW<System::Object*>::New();
        for (auto name : FitNames)
            host->fitOptions.push_back(static_cast<System::Object*>(StringW(name).convert()));
        BSML::parse_and_construct(UI::TextureBsml, view->get_transform(), host);
        // The list's scroll view reads the thumbstick through this; without
        // it, pointing at the list threw every frame and the stick did nothing.
        auto platformHelper = BSML::Helpers::GetIVRPlatformHelper();
        for (auto scrollView : view->GetComponentsInChildren<HMUI::ScrollView*>(true)) {
            if (!scrollView->_platformHelper)
                scrollView->_platformHelper = platformHelper;
        }
        UI::AddWindowBorders(view);
        current = host;
        host->Populate();
        return host;
    }

    TextureHost* TextureHost::Current() { return current ? current.ptr() : nullptr; }

    void TextureHost::Populate() {
        if (!textureList || !textureList->tableView)
            return;
        auto const& entries = UI::TextureLibrary::Entries();
        auto data = textureList->data;
        data.clear();
        data.push_back(BSML::CustomCellInfo::construct("None", "No texture", nullptr));
        for (auto const& entry : entries) {
            auto cell = BSML::CustomCellInfo::construct(StringW(std::string_view(entry.name)), StringW(std::string_view(entry.detail)), nullptr);
            if (UI::TextureLibrary::PreviewReady(entry.id))
                ShowPreview(cell, entry.id);
            data.push_back(cell);
        }
        auto table = textureList->tableView;
        table->ReloadData();
        auto const& selected = GetConfig().panelTexture;
        auto found = std::find_if(entries.begin(), entries.end(), [&selected](auto const& entry) { return entry.id == selected; });
        int index = found == entries.end() ? 0 : static_cast<int>(found - entries.begin()) + 1;
        if (index == 0 && !selected.empty()) {
            table->ClearSelection();
            data[0]->subText = "Saved texture missing";
            table->RefreshCellsContent();
        } else {
            table->SelectCellWithIdx(index, false);
        }
        table->ScrollToCellWithIdx(index, HMUI::TableView_ScrollPositionType::Center, false);
    }

    void TextureHost::Update() {
        if (!textureList || !textureList->tableView)
            return;
        auto table = textureList->tableView;
        auto const& entries = UI::TextureLibrary::Entries();
        auto data = textureList->data;
        if (data.size() != entries.size() + 1)
            return;
        // Unity defers texture destruction. Load only visible previews, at most
        // one per frame. Row zero is None and never has a preview.
        int last = std::min(table->GetMaxVisibleIdx(), static_cast<int>(entries.size()));
        for (int row = std::max(1, table->GetMinVisibleIdx()); row <= last; ++row) {
            auto const& id = entries[row - 1].id;
            if (UI::TextureLibrary::PreviewReady(id))
                continue;
            ShowPreview(data[row], id);
            table->RefreshCellsContent();
            break;
        }
    }

    void TextureHost::ReceiveValues() {
        for (auto slider : get_gameObject()->GetComponentsInChildren<BSML::SliderSetting*>(true))
            slider->ReceiveValue();
        for (auto list : get_gameObject()->GetComponentsInChildren<BSML::ListSetting*>(true))
            list->ReceiveValue();
        Populate();
    }

    void TextureHost::textureSelected(HMUI::TableView*, int index) {
        auto const& entries = UI::TextureLibrary::Entries();
        if (index < 0 || static_cast<size_t>(index) > entries.size())
            return;
        std::string id = index > 0 ? entries[index - 1].id : "";
        if (!id.empty() && !UI::TextureLibrary::PreviewReady(id)) {
            ShowPreview(textureList->data[index], id);
            textureList->tableView->RefreshCellsContent();
        }
        if (!id.empty() && !textureList->data[index]->icon) {
            // Keep the previous working choice if a file is unreadable.
            auto previous = std::find_if(entries.begin(), entries.end(), [](auto const& e) { return e.id == GetConfig().panelTexture; });
            if (previous == entries.end() && !GetConfig().panelTexture.empty())
                textureList->tableView->ClearSelection();
            else
                textureList->tableView->SelectCellWithIdx(previous == entries.end() ? 0 : static_cast<int>(previous - entries.begin()) + 1, false);
            return;
        }
        if (GetConfig().panelTexture == id)
            return;
        GetConfig().panelTexture = std::move(id);
        textureList->data[0]->subText = "No texture";
        textureList->tableView->RefreshCellsContent();
        SaveConfig();
        ChatPanel::ApplyTexture();
    }

    void TextureHost::refreshTextures() {
        UI::TextureLibrary::Rescan();
        Populate();
        ChatPanel::ApplyTexture();
    }

    // The list setting finds the current choice among its options, so hand
    // back the option object itself.
    StringW TextureHost::get_textureFit() {
        auto fit = static_cast<size_t>(UI::PanelTexture::FitFrom(GetConfig().panelTextureFit));
        if (fitOptions && fit < fitOptions.size())
            return StringW(reinterpret_cast<Il2CppString*>(fitOptions[fit]));
        return StringW(FitNames[fit]);
    }
    void TextureHost::set_textureFit(StringW value) {
        auto name = static_cast<std::string>(value);
        auto found = std::find(FitNames.begin(), FitNames.end(), name);
        if (found != FitNames.end())
            SetTexture(&Config::panelTextureFit, static_cast<int>(found - FitNames.begin()));
    }
    float TextureHost::get_textureSize() { return GetConfig().panelTextureSize; }
    void TextureHost::set_textureSize(float value) { SetTexture(&Config::panelTextureSize, value); }
    float TextureHost::get_textureOpacity() { return GetConfig().panelTextureOpacity; }
    void TextureHost::set_textureOpacity(float value) { SetTexture(&Config::panelTextureOpacity, value); }
}
