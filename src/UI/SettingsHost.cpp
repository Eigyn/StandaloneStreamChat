#include "UI/SettingsHost.hpp"
#include "UI/ChatPanel.hpp"
#include "UI/HexColor.hpp"
#include "UI/SettingsFlowCoordinator.hpp"
#include "UI/TextureHost.hpp"
#include "Chat/ChatFilter.hpp"
#include "Chat/ChatManager.hpp"
#include "Requests/SongRequestManager.hpp"
#include "Speech/Speech.hpp"
#include "Compat.hpp"
#include "Config.hpp"

#include "bsml/shared/BSML/MainThreadScheduler.hpp"
#include "bsml/shared/BSML/Components/Settings/ColorSetting.hpp"
#include "bsml/shared/BSML/Components/Settings/SliderSetting.hpp"
#include "bsml/shared/BSML/Components/Settings/ToggleSetting.hpp"

#include "HMUI/ScrollView.hpp"
#include "HMUI/VerticalScrollIndicator.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/RectTransform.hpp"
#include "UnityEngine/Transform.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <list>

DEFINE_TYPE(StandaloneStreamChat, SettingsHost);

namespace {
    using namespace StandaloneStreamChat;
    using Chat::ChatPlatform;

    std::array<int, 4> channelEditGenerations{};
    int saveGeneration = 0;
    int applyGeneration = 0;

    std::string Trim(std::string value) {
        auto notSpace = [](unsigned char c) { return !std::isspace(c); };
        value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
        value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
        return value;
    }

    // BSML hangs the list's scrollbar off the list's right edge. Move it onto
    // the filter window instead, along its whole right edge, so the list can
    // stay centered under the window's title.
    void PinScrollbarToWindow(BSML::CustomListTableData* list) {
        auto scrollView = list->tableView->get_scrollView();
        if (!scrollView || !scrollView->_verticalScrollIndicator)
            return;
        auto bar = scrollView->_verticalScrollIndicator->get_transform()->get_parent()->GetComponent<UnityEngine::RectTransform*>();
        if (!bar)
            return;
        bar->SetParent(list->get_transform()->get_parent(), false);
        bar->set_anchorMin({1.0f, 0.0f});
        bar->set_anchorMax({1.0f, 1.0f});
        bar->set_offsetMin({-9.0f, 2.0f});
        bar->set_offsetMax({-1.0f, -2.0f});
    }

    // Sliders report every step while dragged; write the file once they settle.
    void ScheduleSave() {
        int current = ++saveGeneration;
        BSML::MainThreadScheduler::ScheduleAfterTime(0.5f, [current] {
            if (current == saveGeneration)
                SaveConfig();
        });
    }

    // Reconnects once the value settles, in case the field reports keystrokes.
    void SetChannel(ChatPlatform platform, std::string Config::*channel, StringW value) {
        auto trimmed = Trim(static_cast<std::string>(value));
        if (GetConfig().*channel == trimmed)
            return;
        GetConfig().*channel = std::move(trimmed);
        auto& generation = channelEditGenerations[static_cast<size_t>(platform)];
        int current = ++generation;
        BSML::MainThreadScheduler::ScheduleAfterTime(1.0f, [platform, &generation, current] {
            if (current != generation)
                return;
            SaveConfig();
            Chat::ChatManager::Instance().RestartPlatform(platform, true);
        });
    }

    void SetEnabled(ChatPlatform platform, bool Config::*enabled, bool value) {
        if (GetConfig().*enabled == value)
            return;
        GetConfig().*enabled = value;
        SaveConfig();
        Chat::ChatManager::Instance().RestartPlatform(platform, false);
    }

    template <typename T, typename V>
    void SetAppearance(T Config::*field, V value) {
        if (GetConfig().*field == value)
            return;
        GetConfig().*field = value;
        ScheduleSave();
        ++applyGeneration;
        ChatPanel::ApplyConfig();
    }

    // For sliders that refit every message or redraw the panel texture. That
    // takes several frames on a headset, so wait until the slider pauses.
    void SetLayout(float Config::*field, float value) {
        if (GetConfig().*field == value)
            return;
        GetConfig().*field = value;
        ScheduleSave();
        int current = ++applyGeneration;
        BSML::MainThreadScheduler::ScheduleAfterTime(0.1f, [current] {
            if (current == applyGeneration)
                ChatPanel::ApplyConfig();
        });
    }

    // Request limits; the request threads read them as they need them.
    template <typename T, typename V>
    void SetLimit(T Config::*field, V value) {
        GetConfig().*field = value;
        ScheduleSave();
    }

    // The views with TTS controls: the TTS tab and the speech bar's quick settings. Never
    // destroyed, as the game is already going away when that would happen. A list, because
    // beatsaber-hook 6 (1.40.8) handles cannot be assigned.
    std::list<SafeUnityPtr<SettingsHost*>>& SpeechViews() {
        static auto& views = *new std::list<SafeUnityPtr<SettingsHost*>>();
        return views;
    }

    bool receivingSpeech = false;

    template <typename T>
    void SetSpeech(SettingsHost* source, T Speech::Settings::*field, T value) {
        // A control catching up with the other view reports its value again, rounded to its steps.
        if (receivingSpeech)
            return;
        GetConfig().speech.*field = value;
        ScheduleSave();
        Speech::ApplySettings();
        for (auto& view : SpeechViews()) {
            if (view && view.ptr() != source)
                view.ptr()->ReceiveSpeech();
        }
    }

    std::vector<std::string>& FilterEntries(bool words) { return words ? GetConfig().filterWords : GetConfig().filterUsers; }
    // What the Filters tab shows for an entry. Viewers of the stream can see that tab too.
    std::string FilterLabel(bool words, std::string const& entry) { return words && GetConfig().hideFilteredWords ? "******" : entry; }
    bool& FilterAllows(bool words) { return words ? GetConfig().filterWordsAllow : GetConfig().filterUsersAllow; }

    // Also takes what's already in the feed out if it's now filtered.
    void FiltersChanged() {
        ApplyFilterConfig();
        Chat::ChatManager::Instance().ApplyFilters();
        SaveConfig();
    }
}

namespace StandaloneStreamChat {
    StringW SettingsHost::get_twitchChannel() { return GetConfig().twitchChannel; }
    void SettingsHost::set_twitchChannel(StringW value) { SetChannel(ChatPlatform::Twitch, &Config::twitchChannel, value); }
    bool SettingsHost::get_enableTwitch() { return GetConfig().enableTwitch; }
    void SettingsHost::set_enableTwitch(bool value) { SetEnabled(ChatPlatform::Twitch, &Config::enableTwitch, value); }

    StringW SettingsHost::get_youTubeChannel() { return GetConfig().youTubeChannel; }
    void SettingsHost::set_youTubeChannel(StringW value) { SetChannel(ChatPlatform::YouTube, &Config::youTubeChannel, value); }
    bool SettingsHost::get_enableYouTube() { return GetConfig().enableYouTube; }
    void SettingsHost::set_enableYouTube(bool value) { SetEnabled(ChatPlatform::YouTube, &Config::enableYouTube, value); }

    StringW SettingsHost::get_kickChannel() { return GetConfig().kickChannel; }
    void SettingsHost::set_kickChannel(StringW value) { SetChannel(ChatPlatform::Kick, &Config::kickChannel, value); }
    bool SettingsHost::get_enableKick() { return GetConfig().enableKick; }
    void SettingsHost::set_enableKick(bool value) { SetEnabled(ChatPlatform::Kick, &Config::enableKick, value); }

    float SettingsHost::get_curveAmount() { return GetConfig().curveAmount; }
    void SettingsHost::set_curveAmount(float value) { SetLayout(&Config::curveAmount, value); }
    // Below 0 (set in the file) only until the panel first appears, which is
    // before the settings can be opened.
    float SettingsHost::get_cornerRadius() { return std::max(0.0f, GetConfig().cornerRadius); }
    void SettingsHost::set_cornerRadius(float value) { SetLayout(&Config::cornerRadius, value); }
    float SettingsHost::get_panelWidth() { return GetConfig().panelWidth; }
    void SettingsHost::set_panelWidth(float value) { SetLayout(&Config::panelWidth, value); }
    float SettingsHost::get_panelHeight() { return GetConfig().panelHeight; }
    void SettingsHost::set_panelHeight(float value) { SetLayout(&Config::panelHeight, value); }
    UnityEngine::Color SettingsHost::get_backgroundColor() {
        return UI::ColorFromHex(GetConfig().backgroundColor, UnityEngine::Color(0.0f, 0.0f, 0.0f, 1.0f));
    }
    void SettingsHost::set_backgroundColor(UnityEngine::Color value) { SetAppearance(&Config::backgroundColor, UI::HexFromColor(value)); }
    float SettingsHost::get_fontSize() { return GetConfig().fontSize; }
    void SettingsHost::set_fontSize(float value) { SetLayout(&Config::fontSize, value); }
    float SettingsHost::get_viewerCountSize() { return GetConfig().viewerCountSize; }
    void SettingsHost::set_viewerCountSize(float value) { SetAppearance(&Config::viewerCountSize, value); }
    float SettingsHost::get_backgroundOpacity() { return GetConfig().backgroundOpacity; }
    void SettingsHost::set_backgroundOpacity(float value) { SetAppearance(&Config::backgroundOpacity, value); }
    float SettingsHost::get_highlightOpacity() { return GetConfig().highlightOpacity; }
    void SettingsHost::set_highlightOpacity(float value) { SetAppearance(&Config::highlightOpacity, value); }

    // The values a fresh config starts with, for the Appearance tab's settings only.
    void SettingsHost::resetAppearance() {
        Config const defaults{};
        auto& config = GetConfig();
        config.curveAmount = defaults.curveAmount;
        config.cornerRadius = defaults.cornerRadius;
        config.panelWidth = defaults.panelWidth;
        config.panelHeight = defaults.panelHeight;
        config.backgroundColor = defaults.backgroundColor;
        config.fontSize = defaults.fontSize;
        config.viewerCountSize = defaults.viewerCountSize;
        config.backgroundOpacity = defaults.backgroundOpacity;
        config.panelTexture.clear();
        config.panelTextureFit = defaults.panelTextureFit;
        config.panelTextureSize = defaults.panelTextureSize;
        config.panelTextureOpacity = defaults.panelTextureOpacity;
        config.highlightOpacity = defaults.highlightOpacity;
        SaveConfig();
        ChatPanel::ApplyConfig();
        // Each control shows its own copy of its value; have them all read the config again.
        if (auto texture = TextureHost::Current())
            texture->ReceiveValues();
        for (auto slider : get_gameObject()->GetComponentsInChildren<BSML::SliderSetting*>(true))
            slider->ReceiveValue();
        for (auto color : get_gameObject()->GetComponentsInChildren<BSML::ColorSetting*>(true))
            color->ReceiveValue();
    }

    void SettingsHost::openPanel() { SettingsFlowCoordinator::OpenPage(false); }
    void SettingsHost::openPositions() { SettingsFlowCoordinator::OpenPage(true); }

    bool SettingsHost::get_separatePlayingPosition() { return GetConfig().separatePlayingPosition; }
    void SettingsHost::set_separatePlayingPosition(bool value) {
        GetConfig().separatePlayingPosition = value;
        SaveConfig();
    }
    void SettingsHost::captureMenuPosition() { ChatPanel::CapturePosition(false); }
    void SettingsHost::capturePlayingPosition() {
        ChatPanel::CapturePosition(true);
        // That turned Separate Playing Position on.
        for (auto toggle : get_gameObject()->GetComponentsInChildren<BSML::ToggleSetting*>(true))
            toggle->ReceiveValue();
    }
    void SettingsHost::clearPositions() {
        auto& config = GetConfig();
        config.playingPositionX = DefaultPositionX;
        config.playingPositionY = DefaultPositionY;
        config.playingPositionZ = DefaultPositionZ;
        config.playingRotationX = DefaultRotationX;
        config.playingRotationY = DefaultRotationY;
        config.separatePlayingPosition = false;
        // Recenter resets the menu pose, saves both poses, and moves the panel.
        ChatPanel::Recenter();
        for (auto toggle : get_gameObject()->GetComponentsInChildren<BSML::ToggleSetting*>(true))
            toggle->ReceiveValue();
    }

    bool SettingsHost::get_enableSongRequests() { return GetConfig().enableSongRequests; }
    void SettingsHost::set_enableSongRequests(bool value) {
        GetConfig().enableSongRequests = value;
        SaveConfig();
    }
    bool SettingsHost::get_allowDuplicates() { return GetConfig().allowDuplicates; }
    void SettingsHost::set_allowDuplicates(bool value) {
        GetConfig().allowDuplicates = value;
        SaveConfig();
    }
    bool SettingsHost::get_persistRequestQueue() { return GetConfig().persistRequestQueue; }
    void SettingsHost::set_persistRequestQueue(bool value) {
        GetConfig().persistRequestQueue = value;
        SaveConfig();
        Requests::SongRequestManager::Instance().PersistSettingChanged();
    }
    int SettingsHost::get_requestCooldown() { return GetConfig().perUserCooldownSeconds; }
    void SettingsHost::set_requestCooldown(int value) { SetLimit(&Config::perUserCooldownSeconds, value); }
    int SettingsHost::get_maxQueueSize() { return GetConfig().maxQueueSize; }
    void SettingsHost::set_maxQueueSize(int value) { SetLimit(&Config::maxQueueSize, value); }
    int SettingsHost::get_maxPerViewer() { return GetConfig().maxRequestsPerUser; }
    void SettingsHost::set_maxPerViewer(int value) { SetLimit(&Config::maxRequestsPerUser, value); }
    int SettingsHost::get_minRating() { return GetConfig().minRatingPercent; }
    void SettingsHost::set_minRating(int value) { SetLimit(&Config::minRatingPercent, value); }
    int SettingsHost::get_maxLength() { return GetConfig().maxLengthMinutes; }
    void SettingsHost::set_maxLength(int value) { SetLimit(&Config::maxLengthMinutes, value); }
    float SettingsHost::get_maxNps() { return GetConfig().maxNps; }
    void SettingsHost::set_maxNps(float value) { SetLimit(&Config::maxNps, value); }

    // The list setting finds the current choice among its options, so hand back the option object itself.
    StringW SettingsHost::get_whoCanRequest() {
        auto who = static_cast<size_t>(std::clamp(GetConfig().whoCanRequest.Get(), 0, static_cast<int>(WhoCanRequestNames.size()) - 1));
        if (whoCanRequestOptions && who < whoCanRequestOptions.size())
            return StringW(reinterpret_cast<Il2CppString*>(whoCanRequestOptions[who]));
        return StringW(WhoCanRequestNames[who]);
    }
    void SettingsHost::set_whoCanRequest(StringW value) {
        auto found = std::find(WhoCanRequestNames.begin(), WhoCanRequestNames.end(), static_cast<std::string>(value));
        if (found == WhoCanRequestNames.end())
            return;
        GetConfig().whoCanRequest = static_cast<int>(found - WhoCanRequestNames.begin());
        SaveConfig();
    }

    bool SettingsHost::get_hideCommands() { return GetConfig().hideCommands; }
    void SettingsHost::set_hideCommands(bool value) {
        GetConfig().hideCommands = value;
        FiltersChanged();
    }
    bool SettingsHost::get_hideFilteredWords() { return GetConfig().hideFilteredWords; }
    void SettingsHost::set_hideFilteredWords(bool value) {
        GetConfig().hideFilteredWords = value;
        SaveConfig();
        RefreshFilterWindow(true);
    }

    void SettingsHost::SetUpFilters() {
        if (!userFilterList || !wordFilterList)
            return;
        if (filterKeyboard) {
            UnityW<SettingsHost> self = this;
            filterKeyboard->onEnter = [self](StringW text) mutable {
                if (self)
                    self->AddFilterEntry(text);
            };
        }
        PinScrollbarToWindow(userFilterList);
        PinScrollbarToWindow(wordFilterList);
        RefreshFilterWindow(false);
        RefreshFilterWindow(true);
    }

    void SettingsHost::RefreshFilterWindow(bool words) {
        auto list = words ? wordFilterList : userFilterList;
        if (!list || !list->tableView)
            return;
        auto data = list->data;
        data.clear();
        for (auto const& entry : FilterEntries(words))
            data.push_back(BSML::CustomCellInfo::construct(StringW(FilterLabel(words, entry))));
        list->tableView->ReloadData();
        list->tableView->ClearSelection();
        (words ? _selectedWord : _selectedUser) = -1;
        if (auto button = words ? wordModeButton : userModeButton) {
            if (auto label = button->GetComponentInChildren<TMPro::TextMeshProUGUI*>())
                label->set_text(FilterAllows(words) ? "Allowlist" : "Blocklist");
        }
    }

    void SettingsHost::userSelected(HMUI::TableView*, int index) { _selectedUser = index; }
    void SettingsHost::wordSelected(HMUI::TableView*, int index) { _selectedWord = index; }

    void SettingsHost::addUser() { OpenKeyboard(false); }
    void SettingsHost::addWord() { OpenKeyboard(true); }
    void SettingsHost::OpenKeyboard(bool words) {
        _filterWords = words;
        if (filterKeyboard && filterKeyboard->modalView)
            filterKeyboard->modalView->Show();
    }

    // One entry per Add, commas and all.
    void SettingsHost::AddFilterEntry(StringW text) {
        auto entry = Chat::NormalizeFilterEntry(static_cast<std::string>(text), _filterWords);
        auto& entries = FilterEntries(_filterWords);
        if (entry.empty() || std::find(entries.begin(), entries.end(), entry) != entries.end())
            return;
        entries.push_back(std::move(entry));
        FiltersChanged();
        RefreshFilterWindow(_filterWords);
    }

    void SettingsHost::toggleUserMode() { ToggleFilterMode(false); }
    void SettingsHost::toggleWordMode() { ToggleFilterMode(true); }
    void SettingsHost::ToggleFilterMode(bool words) {
        FilterAllows(words) = !FilterAllows(words);
        FiltersChanged();
        RefreshFilterWindow(words);
    }

    void SettingsHost::removeUser() { OpenRemove(false); }
    void SettingsHost::removeWord() { OpenRemove(true); }
    void SettingsHost::OpenRemove(bool words) {
        if (!removeModal)
            return;
        _filterWords = words;
        auto const& entries = FilterEntries(words);
        int selected = words ? _selectedWord : _selectedUser;
        bool picked = selected >= 0 && static_cast<size_t>(selected) < entries.size();
        if (removeText)
            removeText->set_text(picked ? "Remove \"" + FilterLabel(words, entries[selected]) + "\"?"
                                 : entries.empty() ? std::string("This list is empty.")
                                                   : std::string("Pick an entry in the list first, or remove them all."));
        if (removeSelectedButton)
            removeSelectedButton->set_interactable(picked);
        removeModal->Show();
    }

    void SettingsHost::removeSelected() {
        auto& entries = FilterEntries(_filterWords);
        int selected = _filterWords ? _selectedWord : _selectedUser;
        if (selected >= 0 && static_cast<size_t>(selected) < entries.size()) {
            entries.erase(entries.begin() + selected);
            FiltersChanged();
            RefreshFilterWindow(_filterWords);
        }
        removeModal->Hide();
    }

    void SettingsHost::removeAll() {
        FilterEntries(_filterWords).clear();
        FiltersChanged();
        RefreshFilterWindow(_filterWords);
        removeModal->Hide();
    }

    void SettingsHost::cancelRemove() { removeModal->Hide(); }

    void SettingsHost::SetUpSpeech() {
        if (!ttsControls)
            return;
        auto& views = SpeechViews();
        std::erase_if(views, [](auto& view) { return !view; });  // from before a soft restart
        views.emplace_back(this);
    }

    void SettingsHost::ReceiveSpeech() {
        receivingSpeech = true;
        for (auto toggle : ttsControls->GetComponentsInChildren<BSML::ToggleSetting*>(true))
            toggle->ReceiveValue();
        for (auto slider : ttsControls->GetComponentsInChildren<BSML::SliderSetting*>(true)) {
            slider->ReceiveValue();
            // A slider ignores a move back to the last value set on it, which is now out of date.
            slider->lastValue = -std::numeric_limits<float>::infinity();
        }
        receivingSpeech = false;
    }

    bool SettingsHost::get_enableTts() { return GetConfig().speech.enabled; }
    void SettingsHost::set_enableTts(bool value) {
        GetConfig().speech.enabled = value;
        SaveConfig();
        Speech::SetEnabled(value);
    }
    bool SettingsHost::get_ttsShowBar() { return GetConfig().speech.showBar; }
    void SettingsHost::set_ttsShowBar(bool value) { SetSpeech(this, &Speech::Settings::showBar, value); }
    float SettingsHost::get_ttsVolume() { return GetConfig().speech.volume; }
    void SettingsHost::set_ttsVolume(float value) { SetSpeech(this, &Speech::Settings::volume, value); }
    int SettingsHost::get_ttsDuckMusic() { return GetConfig().speech.duckMusicPercent; }
    void SettingsHost::set_ttsDuckMusic(int value) { SetSpeech(this, &Speech::Settings::duckMusicPercent, value); }
    float SettingsHost::get_ttsRate() { return GetConfig().speech.rate; }
    void SettingsHost::set_ttsRate(float value) { SetSpeech(this, &Speech::Settings::rate, value); }
    bool SettingsHost::get_ttsSpeakName() { return GetConfig().speech.speakName; }
    void SettingsHost::set_ttsSpeakName(bool value) { SetSpeech(this, &Speech::Settings::speakName, value); }
    bool SettingsHost::get_ttsSpeakPlatform() { return GetConfig().speech.speakPlatform; }
    void SettingsHost::set_ttsSpeakPlatform(bool value) { SetSpeech(this, &Speech::Settings::speakPlatform, value); }
    bool SettingsHost::get_ttsPrefixOnly() { return GetConfig().speech.prefixOnly; }
    void SettingsHost::set_ttsPrefixOnly(bool value) { SetSpeech(this, &Speech::Settings::prefixOnly, value); }
    int SettingsHost::get_ttsCooldown() { return GetConfig().speech.userCooldownSeconds; }
    void SettingsHost::set_ttsCooldown(int value) { SetSpeech(this, &Speech::Settings::userCooldownSeconds, value); }
    int SettingsHost::get_ttsMaxChars() { return GetConfig().speech.maxChars; }
    void SettingsHost::set_ttsMaxChars(int value) { SetSpeech(this, &Speech::Settings::maxChars, value); }
    bool SettingsHost::get_ttsPauseWithGame() { return GetConfig().speech.pauseWithGame; }
    void SettingsHost::set_ttsPauseWithGame(bool value) { SetSpeech(this, &Speech::Settings::pauseWithGame, value); }
    bool SettingsHost::get_ttsBetweenSongsOnly() { return GetConfig().speech.betweenSongsOnly; }
    void SettingsHost::set_ttsBetweenSongsOnly(bool value) { SetSpeech(this, &Speech::Settings::betweenSongsOnly, value); }
    bool SettingsHost::get_ttsProtectiveMode() { return GetConfig().speech.protectiveMode; }
    void SettingsHost::set_ttsProtectiveMode(bool value) { SetSpeech(this, &Speech::Settings::protectiveMode, value); }
    void SettingsHost::testSpeech() { Speech::TestSpeech(); }
    void SettingsHost::resetSpeechBar() { Speech::ResetBarPosition(); }

    bool SettingsHost::get_showWindow() { return GetConfig().showPanel; }
    void SettingsHost::set_showWindow(bool value) { SetAppearance(&Config::showPanel, value); }
    bool SettingsHost::get_highlightMessages() { return GetConfig().highlightMessages; }
    void SettingsHost::set_highlightMessages(bool value) { SetAppearance(&Config::highlightMessages, value); }
    bool SettingsHost::get_emojiImages() { return GetConfig().emojiImages; }
    void SettingsHost::set_emojiImages(bool value) { SetAppearance(&Config::emojiImages, value); }
    bool SettingsHost::get_animatedEmotes() { return GetConfig().animatedEmotes; }
    void SettingsHost::set_animatedEmotes(bool value) { SetAppearance(&Config::animatedEmotes, value); }
    bool SettingsHost::get_platformIcons() { return GetConfig().showPlatformIcons; }
    void SettingsHost::set_platformIcons(bool value) { SetAppearance(&Config::showPlatformIcons, value); }
    bool SettingsHost::get_showViewerCounts() { return GetConfig().showViewerCounts; }
    void SettingsHost::set_showViewerCounts(bool value) { SetAppearance(&Config::showViewerCounts, value); }
    bool SettingsHost::get_showSystem() { return GetConfig().showSystemMessages; }
    void SettingsHost::set_showSystem(bool value) {
        GetConfig().showSystemMessages = value;
        SaveConfig();
    }

    void SettingsHost::recenterWindow() { ChatPanel::Recenter(); }
}
